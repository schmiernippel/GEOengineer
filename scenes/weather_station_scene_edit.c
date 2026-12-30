#include "../weather_station_app_i.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

#define WS_EDIT_TEMP_MIN_X10 (-9990)
#define WS_EDIT_TEMP_MAX_X10 (9990)
#define WS_EDIT_TEMP_STEP_X10 (5) /* 0.5 C per Left/Right click; press OK to type exact value */

static const char* const WS_COMPASS_LABELS[16] = {
    "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
    "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW",
};

static const uint16_t WS_COMPASS_DEG[16] = {
    0, 23, 45, 68, 90, 113, 135, 158, 180, 203, 225, 248, 270, 293, 315, 338,
};

#define WS_DEFAULT_FREQ_HZ  (433920000UL)
#define WS_MIN_FREQ_HZ      (281000000UL)
#define WS_MAX_FREQ_HZ      (928000000UL)
#define WS_MAX_INTERVAL_SEC (86400UL)

static const uint32_t WS_TX_FREQUENCIES[] = {
    300000000UL,
    303875000UL,
    310000000UL,
    315000000UL,
    318000000UL,
    390000000UL,
    418000000UL,
    433075000UL,
    433420000UL,
    433920000UL,
    434420000UL,
    434775000UL,
    438900000UL,
    868350000UL,
    915000000UL,
    925000000UL,
};
#define WS_TX_FREQ_COUNT (sizeof(WS_TX_FREQUENCIES) / sizeof(WS_TX_FREQUENCIES[0]))

static const uint32_t WS_TX_INTERVALS[] = {
    0UL,
    5UL,
    10UL,
    15UL,
    30UL,
    60UL,
    120UL,
    300UL,
    600UL,
    900UL,
    1800UL,
    3600UL,
};
#define WS_TX_INTERVAL_COUNT (sizeof(WS_TX_INTERVALS) / sizeof(WS_TX_INTERVALS[0]))

static uint32_t ws_clamp_interval_sec(uint32_t sec) {
    return (sec > WS_MAX_INTERVAL_SEC) ? WS_MAX_INTERVAL_SEC : sec;
}

static void ws_format_interval_sec(uint32_t sec, char* buf, size_t buf_size) {
    if(sec == 0) {
        snprintf(buf, buf_size, "Off");
    } else if((sec % 3600UL) == 0) {
        snprintf(buf, buf_size, "%lu h", (unsigned long)(sec / 3600UL));
    } else if(sec >= 3600UL) {
        uint32_t h = sec / 3600UL;
        uint32_t rem = sec % 3600UL;
        uint32_t m = rem / 60UL;
        uint32_t s = rem % 60UL;
        if(s == 0) {
            snprintf(buf, buf_size, "%luh %lum", (unsigned long)h, (unsigned long)m);
        } else {
            snprintf(
                buf, buf_size, "%luh %lum %lus", (unsigned long)h, (unsigned long)m, (unsigned long)s);
        }
    } else if((sec % 60UL) == 0) {
        snprintf(buf, buf_size, "%lu min", (unsigned long)(sec / 60UL));
    } else if(sec > 60UL) {
        snprintf(
            buf,
            buf_size,
            "%lum %lus",
            (unsigned long)(sec / 60UL),
            (unsigned long)(sec % 60UL));
    } else {
        snprintf(buf, buf_size, "%lu s", (unsigned long)sec);
    }
}

static uint32_t ws_clamp_or_default_freq(uint32_t hz) {
    if(hz < WS_MIN_FREQ_HZ || hz > WS_MAX_FREQ_HZ) return WS_DEFAULT_FREQ_HZ;
    return hz;
}

static void ws_format_freq_mhz(uint32_t hz, char* buf, size_t buf_size, bool with_unit) {
    uint32_t mhz = hz / 1000000UL;
    uint32_t rem = hz % 1000000UL;
    if((rem % 10000UL) == 0) {
        snprintf(
            buf,
            buf_size,
            "%lu.%02lu%s",
            (unsigned long)mhz,
            (unsigned long)(rem / 10000UL),
            with_unit ? " MHz" : "");
    } else {
        snprintf(
            buf,
            buf_size,
            "%lu.%03lu%s",
            (unsigned long)mhz,
            (unsigned long)(rem / 1000UL),
            with_unit ? " MHz" : "");
    }
}

/* Parses frequency in MHz (e.g. "433.92", "868,35", "303.875") or Hz (e.g. "433920000"). */
static bool ws_parse_freq_hz(const char* s, uint32_t* out) {
    if(!s || !out) return false;
    while(*s && isspace((unsigned char)*s)) s++;
    if(*s == '\0' || *s == '-') return false;

    uint32_t whole = 0;
    bool has_digit = false;
    while(*s >= '0' && *s <= '9') {
        has_digit = true;
        if(whole < 1000000000UL) whole = whole * 10UL + (uint32_t)(*s - '0');
        s++;
    }
    if(!has_digit) return false;

    uint32_t frac_hz = 0;
    if(*s == '.' || *s == ',') {
        s++;
        uint32_t place = 100000UL;
        while(*s >= '0' && *s <= '9' && place >= 1UL) {
            frac_hz += (uint32_t)(*s - '0') * place;
            place /= 10UL;
            s++;
        }
        uint32_t hz = whole * 1000000UL + frac_hz;
        if(hz < WS_MIN_FREQ_HZ || hz > WS_MAX_FREQ_HZ) return false;
        *out = hz;
        return true;
    }

    uint32_t hz = (whole >= 1000000UL) ? whole : (whole * 1000000UL);
    if(hz < WS_MIN_FREQ_HZ || hz > WS_MAX_FREQ_HZ) return false;
    *out = hz;
    return true;
}

static int16_t ws_clamp_temp_x10(int32_t v) {
    if(v < WS_EDIT_TEMP_MIN_X10) return WS_EDIT_TEMP_MIN_X10;
    if(v > WS_EDIT_TEMP_MAX_X10) return WS_EDIT_TEMP_MAX_X10;
    return (int16_t)v;
}

static uint32_t ws_clamp_id(WsTxProtocolId proto, uint32_t id) {
    uint32_t max_id = ws_tx_protocol_id_max(proto);
    return (id > max_id) ? max_id : id;
}

static uint8_t ws_clamp_ch(WsTxProtocolId proto, uint8_t ch) {
    uint8_t lo = ws_tx_protocol_ch_min(proto);
    uint8_t hi = ws_tx_protocol_ch_max(proto);
    if(ch < lo) return lo;
    if(ch > hi) return hi;
    return ch;
}

/* Parses signed temperature in C (accepts both '.' and ',' decimal separator). */
static bool ws_parse_temp_x10(const char* s, int16_t* out) {
    if(!s || !out) return false;
    while(*s && isspace((unsigned char)*s)) s++;
    if(*s == '\0') return false;

    bool neg = false;
    if(*s == '-') {
        neg = true;
        s++;
    } else if(*s == '+') {
        s++;
    }

    int32_t whole = 0;
    bool has_digit = false;
    while(*s >= '0' && *s <= '9') {
        has_digit = true;
        if(whole < 10000) whole = whole * 10 + (*s - '0');
        s++;
    }

    int32_t frac = 0;
    if(*s == '.' || *s == ',') {
        s++;
        if(*s >= '0' && *s <= '9') {
            has_digit = true;
            frac = (*s - '0');
            s++;
            if(*s >= '0' && *s <= '9' && *s >= '5') {
                frac += 1;
                if(frac == 10) {
                    frac = 0;
                    whole += 1;
                }
            }
        }
    }

    if(!has_digit) return false;
    int32_t val = whole * 10 + frac;
    *out = ws_clamp_temp_x10(neg ? -val : val);
    return true;
}

/* Parses decimal number by default (e.g. "124"), or hex with "0x" prefix (e.g. "0x7C"). */
static bool ws_parse_u32_val(const char* s, uint32_t max_val, uint32_t* out) {
    if(!s || !out) return false;
    while(*s && isspace((unsigned char)*s)) s++;
    if(*s == '\0' || *s == '-') return false;

    char* end = NULL;
    int base = (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10;
    unsigned long val = strtoul(s, &end, base);
    if(end == s) return false;
    *out = (val > max_val) ? max_val : (uint32_t)val;
    return true;
}

static void ws_sync_edit_labels(WeatherStationTxApp* app) {
    char tmp[32];
    WsTxProtocolId proto = app->packet.protocol;
    int16_t t_x10 = ws_clamp_temp_x10(app->packet.temp_c_x10);
    bool neg = (t_x10 < 0);
    int32_t abs_t = neg ? -(int32_t)t_x10 : (int32_t)t_x10;
    uint32_t id = ws_clamp_id(proto, app->packet.sensor_id);
    uint8_t ch = ws_clamp_ch(proto, app->packet.channel);
    uint8_t ch_min = ws_tx_protocol_ch_min(proto);

    app->packet.temp_c_x10 = t_x10;
    app->packet.sensor_id = id;
    app->packet.channel = ch;
    if(app->packet.humidity > 100U) app->packet.humidity = 100U;
    app->packet.wind_dir_idx &= 0x0FU;
    if(app->packet.rain_raw > 0x3FFFU) app->packet.rain_raw = 0x3FFFU;

    if(app->edit_protocol_item) {
        variable_item_set_current_value_text(
            app->edit_protocol_item, ws_tx_protocol_name(proto));
    }
    if(app->edit_msg_type_item) {
        const char* mt = "";
        if(proto == WsTxProtoAcurite5n1) {
            mt = app->packet.sub_type_hum ? "0x31 W/D/R" : "0x38 T/H/W";
        } else {
            mt = app->packet.sub_type_hum ? "0x0E Hum" : "0x00 Temp";
        }
        variable_item_set_current_value_text(app->edit_msg_type_item, mt);
        variable_item_set_current_value_index(
            app->edit_msg_type_item, app->packet.sub_type_hum ? 1 : 0);
    }
    if(app->edit_temp_item) {
        snprintf(
            tmp,
            sizeof(tmp),
            "%s%ld.%ld C",
            neg ? "-" : "",
            (long)(abs_t / 10),
            (long)(abs_t % 10));
        variable_item_set_current_value_text(app->edit_temp_item, tmp);
        variable_item_set_current_value_index(app->edit_temp_item, 1);
    }
    if(app->edit_hum_item) {
        snprintf(tmp, sizeof(tmp), "%u%%", (unsigned)app->packet.humidity);
        variable_item_set_current_value_text(app->edit_hum_item, tmp);
    }
    if(app->edit_wind_item) {
        uint32_t raw = app->packet.wind_speed_raw;
        if(proto == WsTxProtoAcurite5n1) {
            uint32_t kph_x10 = (raw == 0) ? 0UL : ((raw * 8278UL + 10000UL + 500UL) / 1000UL);
            snprintf(tmp, sizeof(tmp), "%lu.%lu km/h", (unsigned long)(kph_x10 / 10), (unsigned long)(kph_x10 % 10));
        } else {
            uint32_t ms_x10 = (raw * 295UL + 50UL) / 100UL;
            snprintf(tmp, sizeof(tmp), "%lu.%lu m/s", (unsigned long)(ms_x10 / 10), (unsigned long)(ms_x10 % 10));
        }
        variable_item_set_current_value_text(app->edit_wind_item, tmp);
        variable_item_set_current_value_index(app->edit_wind_item, 1);
    }
    if(app->edit_wind_dir_item) {
        uint8_t idx = (uint8_t)(app->packet.wind_dir_idx & 0x0FU);
        snprintf(tmp, sizeof(tmp), "%s %u", WS_COMPASS_LABELS[idx], (unsigned)WS_COMPASS_DEG[idx]);
        variable_item_set_current_value_text(app->edit_wind_dir_item, tmp);
        variable_item_set_current_value_index(app->edit_wind_dir_item, idx);
    }
    if(app->edit_rain_item) {
        uint32_t tips = app->packet.rain_raw;
        uint32_t mm_x10 = (tips * 254UL + 50UL) / 100UL;
        snprintf(tmp, sizeof(tmp), "%lu.%lu mm", (unsigned long)(mm_x10 / 10), (unsigned long)(mm_x10 % 10));
        variable_item_set_current_value_text(app->edit_rain_item, tmp);
        variable_item_set_current_value_index(app->edit_rain_item, 1);
    }
    if(app->edit_ch_item) {
        snprintf(tmp, sizeof(tmp), "CH %u", (unsigned)ch);
        variable_item_set_current_value_text(app->edit_ch_item, tmp);
        variable_item_set_current_value_index(app->edit_ch_item, (uint8_t)(ch - ch_min));
    }
    if(app->edit_id_item) {
        snprintf(tmp, sizeof(tmp), "%lu (0x%lX)", (unsigned long)id, (unsigned long)id);
        variable_item_set_current_value_text(app->edit_id_item, tmp);
        variable_item_set_current_value_index(app->edit_id_item, 1);
    }
    if(app->edit_batt_item) {
        variable_item_set_current_value_text(
            app->edit_batt_item, app->packet.battery_low ? "LOW" : "OK");
    }
    if(app->edit_btn_item) {
        snprintf(tmp, sizeof(tmp), "%u", (unsigned)app->packet.button);
        variable_item_set_current_value_text(app->edit_btn_item, tmp);
    }
    if(app->edit_freq_item) {
        app->frequency_hz = ws_clamp_or_default_freq(app->frequency_hz);
        ws_format_freq_mhz(app->frequency_hz, tmp, sizeof(tmp), true);
        variable_item_set_current_value_text(app->edit_freq_item, tmp);
        variable_item_set_current_value_index(app->edit_freq_item, 1);
    }
    if(app->edit_rep_item) {
        snprintf(tmp, sizeof(tmp), "%ux", (unsigned)app->repeats);
        variable_item_set_current_value_text(app->edit_rep_item, tmp);
    }
    if(app->edit_interval_item) {
        app->interval_sec = ws_clamp_interval_sec(app->interval_sec);
        ws_format_interval_sec(app->interval_sec, tmp, sizeof(tmp));
        variable_item_set_current_value_text(app->edit_interval_item, tmp);
        variable_item_set_current_value_index(app->edit_interval_item, 1);
    }
    if(app->edit_radio_item) {
        static const char* const RADIO_LABELS[3] = {"Auto", "Ext", "Int"};
        WsRadioMode m = (app->radio_mode > WsRadioInt) ? WsRadioAuto : app->radio_mode;
        app->radio_mode = m;
        variable_item_set_current_value_text(app->edit_radio_item, RADIO_LABELS[m]);
        variable_item_set_current_value_index(app->edit_radio_item, (uint8_t)m);
    }
}

static uint32_t ws_edit_text_input_prev_callback(void* context) {
    UNUSED(context);
    return WsTxViewEdit;
}

static void ws_edit_text_input_callback(void* context) {
    WeatherStationTxApp* app = context;
    if(app->edit_input_target == WsEditInputTemp) {
        int16_t parsed = 0;
        if(ws_parse_temp_x10(app->text_input_buf, &parsed)) {
            app->packet.temp_c_x10 = parsed;
        }
    } else if(app->edit_input_target == WsEditInputHumidity) {
        uint32_t hum = 0;
        if(ws_parse_u32_val(app->text_input_buf, 100U, &hum)) {
            app->packet.humidity = (uint8_t)hum;
            if(app->edit_hum_item) {
                variable_item_set_current_value_index(app->edit_hum_item, app->packet.humidity);
            }
        }
    } else if(app->edit_input_target == WsEditInputSensorId) {
        uint32_t max_id = ws_tx_protocol_id_max(app->packet.protocol);
        uint32_t parsed_id = 0;
        if(ws_parse_u32_val(app->text_input_buf, max_id, &parsed_id)) {
            app->packet.sensor_id = parsed_id;
        }
    } else if(app->edit_input_target == WsEditInputWind) {
        uint32_t raw = 0;
        if(ws_parse_u32_val(app->text_input_buf, 255U, &raw)) {
            app->packet.wind_speed_raw = (uint8_t)raw;
        }
    } else if(app->edit_input_target == WsEditInputRain) {
        uint32_t raw = 0;
        if(ws_parse_u32_val(app->text_input_buf, 0x3FFFU, &raw)) {
            app->packet.rain_raw = (uint16_t)raw;
        }
    } else if(app->edit_input_target == WsEditInputFreq) {
        uint32_t hz = 0;
        if(ws_parse_freq_hz(app->text_input_buf, &hz)) {
            app->frequency_hz = hz;
        }
    } else if(app->edit_input_target == WsEditInputInterval) {
        uint32_t sec = 0;
        if(ws_parse_u32_val(app->text_input_buf, WS_MAX_INTERVAL_SEC, &sec)) {
            app->interval_sec = sec;
        }
    }
    app->edit_input_target = WsEditInputNone;
    ws_sync_edit_labels(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, WsTxViewEdit);
}

static void ws_edit_open_text_input(
    WeatherStationTxApp* app,
    WsEditInputTarget target,
    const char* header,
    const char* initial_text) {
    if(!app || !app->view_dispatcher) return;
    if(!app->text_input) {
        app->text_input = text_input_alloc();
        if(!app->text_input) return;
        view_dispatcher_add_view(
            app->view_dispatcher, WsTxViewTextInput, text_input_get_view(app->text_input));
        app->text_input_owned = true;
    }
    app->edit_input_target = target;
    snprintf(app->text_input_buf, sizeof(app->text_input_buf), "%s", initial_text);
    text_input_reset(app->text_input);
    text_input_set_header_text(app->text_input, header);
    text_input_set_result_callback(
        app->text_input,
        ws_edit_text_input_callback,
        app,
        app->text_input_buf,
        sizeof(app->text_input_buf),
        true);
    view_set_previous_callback(
        text_input_get_view(app->text_input), ws_edit_text_input_prev_callback);
    view_dispatcher_switch_to_view(app->view_dispatcher, WsTxViewTextInput);
}

/* Never reset VariableItemList directly inside a VariableItem callback (use-after-free risk)!
 * Schedule WsEditEventRebuild via custom event instead. */
static void ws_edit_protocol_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    app->packet.protocol = (WsTxProtocolId)variable_item_get_current_value_index(item);
    app->packet.has_raw = false;
    app->packet.sub_type_hum = false;
    app->packet.button = 0;
    app->packet.sensor_id = ws_clamp_id(app->packet.protocol, app->packet.sensor_id);
    app->packet.channel = ws_clamp_ch(app->packet.protocol, app->packet.channel);
    app->edit_restore_idx = 0;
    view_dispatcher_send_custom_event(app->view_dispatcher, WsEditEventRebuild);
}

static void ws_edit_msg_type_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    app->packet.sub_type_hum = (variable_item_get_current_value_index(item) == 1);
    app->edit_restore_idx = (app->idx_msg_type >= 0) ? (uint8_t)app->idx_msg_type : 0;
    view_dispatcher_send_custom_event(app->view_dispatcher, WsEditEventRebuild);
}

/* Uses index 1 as neutral center so Left/Right works seamlessly across -999.0..+999.0 C */
static void ws_edit_temp_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    if(idx == 0) {
        app->packet.temp_c_x10 = ws_clamp_temp_x10(app->packet.temp_c_x10 - WS_EDIT_TEMP_STEP_X10);
    } else if(idx == 2) {
        app->packet.temp_c_x10 = ws_clamp_temp_x10(app->packet.temp_c_x10 + WS_EDIT_TEMP_STEP_X10);
    }
    ws_sync_edit_labels(app);
}

static void ws_edit_hum_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    app->packet.humidity = variable_item_get_current_value_index(item);
    ws_sync_edit_labels(app);
}

static void ws_edit_wind_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    if(idx == 0 && app->packet.wind_speed_raw > 0) {
        app->packet.wind_speed_raw--;
    } else if(idx == 2 && app->packet.wind_speed_raw < 255) {
        app->packet.wind_speed_raw++;
    }
    ws_sync_edit_labels(app);
}

static void ws_edit_wind_dir_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    app->packet.wind_dir_idx = (uint8_t)(variable_item_get_current_value_index(item) & 0x0FU);
    ws_sync_edit_labels(app);
}

static void ws_edit_rain_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    if(idx == 0 && app->packet.rain_raw > 0) {
        app->packet.rain_raw--;
    } else if(idx == 2 && app->packet.rain_raw < 0x3FFFU) {
        app->packet.rain_raw++;
    }
    ws_sync_edit_labels(app);
}

static void ws_edit_ch_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    uint8_t ch_min = ws_tx_protocol_ch_min(app->packet.protocol);
    app->packet.channel = ws_clamp_ch(
        app->packet.protocol, (uint8_t)(variable_item_get_current_value_index(item) + ch_min));
    ws_sync_edit_labels(app);
}

/* Uses index 1 as neutral center so Left/Right steps across full 0..id_max (up to 16-bit) */
static void ws_edit_id_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    uint32_t max_id = ws_tx_protocol_id_max(app->packet.protocol);
    uint8_t idx = variable_item_get_current_value_index(item);
    if(idx == 0) {
        app->packet.sensor_id = (app->packet.sensor_id == 0) ? max_id : (app->packet.sensor_id - 1U);
    } else if(idx == 2) {
        app->packet.sensor_id = (app->packet.sensor_id >= max_id) ? 0U : (app->packet.sensor_id + 1U);
    }
    ws_sync_edit_labels(app);
}

static void ws_edit_batt_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    app->packet.battery_low = (variable_item_get_current_value_index(item) == 1);
    ws_sync_edit_labels(app);
}

static void ws_edit_btn_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    app->packet.button = variable_item_get_current_value_index(item);
    ws_sync_edit_labels(app);
}

/* Uses index 1 as neutral center so Left/Right cycles all 16 Flipper frequencies while preserving custom MHz */
static void ws_edit_freq_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    uint32_t cur = ws_clamp_or_default_freq(app->frequency_hz);
    if(idx == 0) {
        uint32_t prev = WS_TX_FREQUENCIES[WS_TX_FREQ_COUNT - 1];
        for(size_t i = 0; i < WS_TX_FREQ_COUNT; i++) {
            if(WS_TX_FREQUENCIES[i] < cur) prev = WS_TX_FREQUENCIES[i];
            else break;
        }
        app->frequency_hz = prev;
    } else if(idx == 2) {
        uint32_t next = WS_TX_FREQUENCIES[0];
        for(size_t i = 0; i < WS_TX_FREQ_COUNT; i++) {
            if(WS_TX_FREQUENCIES[i] > cur) {
                next = WS_TX_FREQUENCIES[i];
                break;
            }
        }
        app->frequency_hz = next;
    }
    ws_sync_edit_labels(app);
}

static void ws_edit_rep_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    app->repeats = (uint8_t)(variable_item_get_current_value_index(item) + 1U);
    ws_sync_edit_labels(app);
}

/* Uses index 1 as neutral center so Left/Right cycles presets while preserving custom seconds */
static void ws_edit_interval_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    uint32_t cur = ws_clamp_interval_sec(app->interval_sec);
    if(idx == 0) {
        uint32_t prev = WS_TX_INTERVALS[WS_TX_INTERVAL_COUNT - 1];
        for(size_t i = 0; i < WS_TX_INTERVAL_COUNT; i++) {
            if(WS_TX_INTERVALS[i] < cur) prev = WS_TX_INTERVALS[i];
            else break;
        }
        app->interval_sec = prev;
    } else if(idx == 2) {
        uint32_t next = WS_TX_INTERVALS[0];
        for(size_t i = 0; i < WS_TX_INTERVAL_COUNT; i++) {
            if(WS_TX_INTERVALS[i] > cur) {
                next = WS_TX_INTERVALS[i];
                break;
            }
        }
        app->interval_sec = next;
    }
    ws_sync_edit_labels(app);
}

static void ws_edit_radio_changed(VariableItem* item) {
    WeatherStationTxApp* app = variable_item_get_context(item);
    uint8_t idx = variable_item_get_current_value_index(item);
    app->radio_mode = (idx <= (uint8_t)WsRadioInt) ? (WsRadioMode)idx : WsRadioAuto;
    ws_sync_edit_labels(app);
}

static void ws_edit_enter_callback(void* context, uint32_t index) {
    WeatherStationTxApp* app = context;
    char init_buf[24];
    int32_t idx = (int32_t)index;
    if(idx == app->idx_temp) {
        int16_t t_x10 = ws_clamp_temp_x10(app->packet.temp_c_x10);
        bool neg = (t_x10 < 0);
        int32_t abs_t = neg ? -(int32_t)t_x10 : (int32_t)t_x10;
        snprintf(
            init_buf,
            sizeof(init_buf),
            "%s%ld.%ld",
            neg ? "-" : "",
            (long)(abs_t / 10),
            (long)(abs_t % 10));
        ws_edit_open_text_input(app, WsEditInputTemp, "Temp C (-999..999)", init_buf);
    } else if(idx == app->idx_hum) {
        snprintf(init_buf, sizeof(init_buf), "%u", (unsigned)app->packet.humidity);
        ws_edit_open_text_input(app, WsEditInputHumidity, "Humidity (0..100%)", init_buf);
    } else if(idx == app->idx_wind) {
        snprintf(init_buf, sizeof(init_buf), "%u", (unsigned)app->packet.wind_speed_raw);
        ws_edit_open_text_input(app, WsEditInputWind, "Wind raw (0..255)", init_buf);
    } else if(idx == app->idx_rain) {
        snprintf(init_buf, sizeof(init_buf), "%u", (unsigned)app->packet.rain_raw);
        ws_edit_open_text_input(app, WsEditInputRain, "Rain tips (0..16383)", init_buf);
    } else if(idx == app->idx_id) {
        snprintf(init_buf, sizeof(init_buf), "%lu", (unsigned long)app->packet.sensor_id);
        ws_edit_open_text_input(app, WsEditInputSensorId, "ID (number or 0xHEX)", init_buf);
    } else if(idx == app->idx_freq) {
        ws_format_freq_mhz(ws_clamp_or_default_freq(app->frequency_hz), init_buf, sizeof(init_buf), false);
        ws_edit_open_text_input(app, WsEditInputFreq, "Freq MHz (e.g. 433.92)", init_buf);
    } else if(idx == app->idx_interval) {
        snprintf(init_buf, sizeof(init_buf), "%lu", (unsigned long)ws_clamp_interval_sec(app->interval_sec));
        ws_edit_open_text_input(app, WsEditInputInterval, "Interval sec (0=off)", init_buf);
    } else if(idx == app->idx_send) {
        scene_manager_next_scene(app->scene_manager, WsTxSceneSend);
    }
}

static void ws_edit_rebuild_list(WeatherStationTxApp* app) {
    WsTxProtocolId proto = app->packet.protocol;
    bool is_lacrosse = (proto == WsTxProtoLacrosseTx);
    bool is_a5n1 = (proto == WsTxProtoAcurite5n1);
    bool show_msg_type = ws_tx_protocol_has_msg_type(proto);
    bool show_temp = ws_tx_protocol_has_temp(proto) &&
                     !(is_lacrosse && app->packet.sub_type_hum) &&
                     !(is_a5n1 && app->packet.sub_type_hum);
    bool show_hum = ws_tx_protocol_has_hum(proto) &&
                    !(is_lacrosse && !app->packet.sub_type_hum) &&
                    !(is_a5n1 && app->packet.sub_type_hum);
    bool show_wind = ws_tx_protocol_has_wind(proto);
    bool show_wind_dir = ws_tx_protocol_has_wind_dir(proto) && (!is_a5n1 || app->packet.sub_type_hum);
    bool show_rain = ws_tx_protocol_has_rain(proto) && app->packet.sub_type_hum;
    bool show_ch = ws_tx_protocol_has_ch(proto);
    bool show_batt = ws_tx_protocol_has_batt(proto);
    uint8_t btn_max = ws_tx_protocol_btn_max(proto);

    app->edit_protocol_item = NULL;
    app->edit_msg_type_item = NULL;
    app->edit_temp_item = NULL;
    app->edit_hum_item = NULL;
    app->edit_wind_item = NULL;
    app->edit_wind_dir_item = NULL;
    app->edit_rain_item = NULL;
    app->edit_ch_item = NULL;
    app->edit_id_item = NULL;
    app->edit_batt_item = NULL;
    app->edit_btn_item = NULL;
    app->edit_freq_item = NULL;
    app->edit_rep_item = NULL;
    app->edit_interval_item = NULL;
    app->edit_radio_item = NULL;

    app->idx_msg_type = -1;
    app->idx_temp = -1;
    app->idx_hum = -1;
    app->idx_wind = -1;
    app->idx_wind_dir = -1;
    app->idx_rain = -1;
    app->idx_ch = -1;
    app->idx_id = -1;
    app->idx_batt = -1;
    app->idx_btn = -1;
    app->idx_freq = -1;
    app->idx_rep = -1;
    app->idx_interval = -1;
    app->idx_radio = -1;
    app->idx_send = -1;

    variable_item_list_reset(app->edit_list);
    int8_t row = 0;

    app->edit_protocol_item = variable_item_list_add(
        app->edit_list, "Protocol", WsTxProtoCount, ws_edit_protocol_changed, app);
    variable_item_set_current_value_index(app->edit_protocol_item, proto);
    row++;

    if(show_msg_type) {
        app->idx_msg_type = row++;
        app->edit_msg_type_item = variable_item_list_add(
            app->edit_list, "Msg Type", 2, ws_edit_msg_type_changed, app);
        variable_item_set_current_value_index(
            app->edit_msg_type_item, app->packet.sub_type_hum ? 1 : 0);
    }
    if(show_temp) {
        app->idx_temp = row++;
        app->edit_temp_item =
            variable_item_list_add(app->edit_list, "Temp", 3, ws_edit_temp_changed, app);
        variable_item_set_current_value_index(app->edit_temp_item, 1);
    }
    if(show_hum) {
        app->idx_hum = row++;
        app->edit_hum_item =
            variable_item_list_add(app->edit_list, "Humidity", 101, ws_edit_hum_changed, app);
        variable_item_set_current_value_index(app->edit_hum_item, app->packet.humidity);
    }
    if(show_wind) {
        app->idx_wind = row++;
        app->edit_wind_item =
            variable_item_list_add(app->edit_list, "Wind", 3, ws_edit_wind_changed, app);
        variable_item_set_current_value_index(app->edit_wind_item, 1);
    }
    if(show_wind_dir) {
        app->idx_wind_dir = row++;
        app->edit_wind_dir_item =
            variable_item_list_add(app->edit_list, "Wind Dir", 16, ws_edit_wind_dir_changed, app);
        variable_item_set_current_value_index(
            app->edit_wind_dir_item, (uint8_t)(app->packet.wind_dir_idx & 0x0FU));
    }
    if(show_rain) {
        app->idx_rain = row++;
        app->edit_rain_item =
            variable_item_list_add(app->edit_list, "Rain", 3, ws_edit_rain_changed, app);
        variable_item_set_current_value_index(app->edit_rain_item, 1);
    }
    if(show_ch) {
        uint8_t ch_count = (uint8_t)(ws_tx_protocol_ch_max(proto) -
                                     ws_tx_protocol_ch_min(proto) + 1U);
        app->idx_ch = row++;
        app->edit_ch_item =
            variable_item_list_add(app->edit_list, "Channel", ch_count, ws_edit_ch_changed, app);
    }

    app->idx_id = row++;
    app->edit_id_item =
        variable_item_list_add(app->edit_list, "Sensor ID", 3, ws_edit_id_changed, app);
    variable_item_set_current_value_index(app->edit_id_item, 1);

    if(show_batt) {
        app->idx_batt = row++;
        app->edit_batt_item =
            variable_item_list_add(app->edit_list, "Battery", 2, ws_edit_batt_changed, app);
        variable_item_set_current_value_index(app->edit_batt_item, app->packet.battery_low ? 1 : 0);
    }
    if(btn_max > 0) {
        if(app->packet.button > btn_max) app->packet.button = btn_max;
        app->idx_btn = row++;
        app->edit_btn_item = variable_item_list_add(
            app->edit_list, "Button", (uint8_t)(btn_max + 1U), ws_edit_btn_changed, app);
        variable_item_set_current_value_index(app->edit_btn_item, app->packet.button);
    }

    app->idx_freq = row++;
    app->edit_freq_item =
        variable_item_list_add(app->edit_list, "Frequency", 3, ws_edit_freq_changed, app);
    variable_item_set_current_value_index(app->edit_freq_item, 1);

    app->idx_rep = row++;
    app->edit_rep_item =
        variable_item_list_add(app->edit_list, "Repeats", 12, ws_edit_rep_changed, app);
    variable_item_set_current_value_index(app->edit_rep_item, (uint8_t)(app->repeats - 1U));

    app->idx_interval = row++;
    app->edit_interval_item =
        variable_item_list_add(app->edit_list, "Interval", 3, ws_edit_interval_changed, app);
    variable_item_set_current_value_index(app->edit_interval_item, 1);

    app->idx_radio = row++;
    app->edit_radio_item =
        variable_item_list_add(app->edit_list, "Radio", 3, ws_edit_radio_changed, app);
    variable_item_set_current_value_index(app->edit_radio_item, (uint8_t)app->radio_mode);

    app->idx_send = row++;
    variable_item_list_add(app->edit_list, ">> Send <<", 0, NULL, app);
    variable_item_list_set_enter_callback(app->edit_list, ws_edit_enter_callback, app);

    if(app->edit_restore_idx < (uint8_t)row) {
        variable_item_list_set_selected_item(app->edit_list, app->edit_restore_idx);
    }
    ws_sync_edit_labels(app);
}

void weather_station_scene_edit_on_enter(void* context) {
    WeatherStationTxApp* app = context;
    app->edit_input_target = WsEditInputNone;
    app->packet.temp_c_x10 = ws_clamp_temp_x10(app->packet.temp_c_x10);
    app->packet.sensor_id = ws_clamp_id(app->packet.protocol, app->packet.sensor_id);
    app->packet.channel = ws_clamp_ch(app->packet.protocol, app->packet.channel);
    if(app->packet.humidity > 100U) app->packet.humidity = 100U;
    app->frequency_hz = ws_clamp_or_default_freq(app->frequency_hz);
    if(app->repeats == 0 || app->repeats > 12) app->repeats = 8;
    app->interval_sec = ws_clamp_interval_sec(app->interval_sec);
    if(app->radio_mode > WsRadioInt) app->radio_mode = WsRadioAuto;
    app->edit_restore_idx = 0;

    ws_edit_rebuild_list(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, WsTxViewEdit);
}

bool weather_station_scene_edit_on_event(void* context, SceneManagerEvent event) {
    WeatherStationTxApp* app = context;
    if(event.type == SceneManagerEventTypeCustom && event.event == WsEditEventRebuild) {
        ws_edit_rebuild_list(app);
        return true;
    }
    return false;
}

void weather_station_scene_edit_on_exit(void* context) {
    WeatherStationTxApp* app = context;
    variable_item_list_reset(app->edit_list);
    if(app->text_input && app->text_input_owned) {
        view_dispatcher_remove_view(app->view_dispatcher, WsTxViewTextInput);
        text_input_free(app->text_input);
        app->text_input = NULL;
        app->text_input_owned = false;
    }
}
