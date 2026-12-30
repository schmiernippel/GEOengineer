#include "../weather_station_app_i.h"
#include <furi_hal_power.h>
#include <furi_hal_subghz.h>
#include <ctype.h>
#include <stdio.h>

/*
 * Uses the RogueMaster 420 / Flipper Zero SubGhzDevice API, supporting both the
 * internal CC1101 and external CC1101 modules (with automatic 5V OTG power handling
 * and [EXT]/[INT] display indicator on TX and countdown screens).
 */
static bool ws_tx_name_has_ext(const char* name) {
    if(!name) return false;
    for(const char* p = name; p[0] && p[1] && p[2]; p++) {
        if(tolower((unsigned char)p[0]) == 'e' && tolower((unsigned char)p[1]) == 'x' &&
           tolower((unsigned char)p[2]) == 't') {
            return true;
        }
    }
    return false;
}

static bool ws_tx_is_ext_device(const SubGhzDevice* dev) {
    if(!dev) return false;
    return ws_tx_name_has_ext(subghz_devices_get_name(dev));
}

static const SubGhzDevice* ws_tx_find_ext_device(void) {
    const SubGhzDevice* dev = subghz_devices_get_by_name("cc1101_ext");
    if(!dev) dev = subghz_devices_get_by_name("CC1101_Ext");
    return dev;
}

static const SubGhzDevice* ws_tx_find_int_device(void) {
    const SubGhzDevice* dev = subghz_devices_get_by_name("cc1101_int");
    if(!dev) dev = subghz_devices_get_by_name("CC1101_Int");
    return dev;
}

static void ws_tx_release_device(WeatherStationTxApp* app) {
    if(app->tx_dev_owned && app->tx_active_device) {
        subghz_devices_end(app->tx_active_device);
        app->tx_dev_owned = false;
    }
    app->tx_active_device = NULL;
    app->tx_is_ext = false;
    if(app->tx_otg_owned) {
        if(furi_hal_power_is_otg_enabled()) {
            furi_hal_power_disable_otg();
        }
        app->tx_otg_owned = false;
    }
}

static bool ws_tx_acquire_device(WeatherStationTxApp* app) {
    ws_tx_release_device(app);

    WsRadioMode mode = app->radio_mode;
    if(mode > WsRadioInt) mode = WsRadioAuto;

    /* Explicit internal mode */
    if(mode == WsRadioInt) {
        if(app->radio_device && !ws_tx_is_ext_device(app->radio_device)) {
            app->tx_active_device = app->radio_device;
            app->tx_is_ext = false;
            return true;
        }
        const SubGhzDevice* int_dev = ws_tx_find_int_device();
        if(int_dev) {
            subghz_devices_begin(int_dev);
            app->tx_active_device = int_dev;
            app->tx_dev_owned = true;
            app->tx_is_ext = false;
            return true;
        }
        if(app->radio_device) {
            app->tx_active_device = app->radio_device;
            app->tx_is_ext = ws_tx_is_ext_device(app->radio_device);
            return true;
        }
        return false;
    }

    /* Auto or Ext: if host app already gave us an initialized external CC1101, reuse it */
    if(app->radio_device && ws_tx_is_ext_device(app->radio_device)) {
        app->tx_active_device = app->radio_device;
        app->tx_is_ext = true;
        return true;
    }

    /* Otherwise power 5V OTG (if not already on and not charging) and probe external CC1101 */
    const SubGhzDevice* ext_dev = ws_tx_find_ext_device();
    if(ext_dev) {
        if(!furi_hal_power_is_otg_enabled() && !furi_hal_power_is_charging()) {
            (void)furi_hal_power_enable_otg();
            app->tx_otg_owned = true;
            furi_delay_ms(100);
        }
        bool connected = false;
        for(uint8_t attempt = 0; attempt < 3; attempt++) {
            if(subghz_devices_is_connect(ext_dev)) {
                connected = true;
                break;
            }
            furi_delay_ms(50);
        }
        if(connected) {
            subghz_devices_begin(ext_dev);
            app->tx_active_device = ext_dev;
            app->tx_dev_owned = true;
            app->tx_is_ext = true;
            return true;
        }
        /* External not responding: release OTG we turned on */
        if(app->tx_otg_owned) {
            if(furi_hal_power_is_otg_enabled()) {
                furi_hal_power_disable_otg();
            }
            app->tx_otg_owned = false;
        }
    }

    /* Strict Ext mode: never fall back silently to internal */
    if(mode == WsRadioExt) {
        return false;
    }

    /* Auto fallback to internal CC1101 */
    if(app->radio_device) {
        app->tx_active_device = app->radio_device;
        app->tx_is_ext = false;
        return true;
    }
    const SubGhzDevice* int_dev = ws_tx_find_int_device();
    if(int_dev) {
        subghz_devices_begin(int_dev);
        app->tx_active_device = int_dev;
        app->tx_dev_owned = true;
        app->tx_is_ext = false;
        return true;
    }
    return false;
}

static LevelDuration ws_tx_async_callback(void* context) {
    WeatherStationTxApp* app = context;
    if(!app->tx_active || app->pulse_index >= app->pulse_count) {
        return level_duration_reset();
    }
    int32_t raw = app->pulse_buf[app->pulse_index++];
    bool level = (raw >= 0);
    uint32_t duration = (uint32_t)(level ? raw : -raw);
    return level_duration_make(level, duration);
}

static void ws_tx_format_interval(uint32_t sec, char* buf, size_t buf_size) {
    if(sec == 0) {
        snprintf(buf, buf_size, "off");
    } else if((sec % 3600UL) == 0) {
        snprintf(buf, buf_size, "%luh", (unsigned long)(sec / 3600UL));
    } else if(sec >= 3600UL) {
        uint32_t h = sec / 3600UL;
        uint32_t rem = sec % 3600UL;
        uint32_t m = rem / 60UL;
        uint32_t s = rem % 60UL;
        if(s == 0) {
            snprintf(buf, buf_size, "%luh %lum", (unsigned long)h, (unsigned long)m);
        } else {
            snprintf(
                buf, buf_size, "%luh%02lum%02lus", (unsigned long)h, (unsigned long)m, (unsigned long)s);
        }
    } else if((sec % 60UL) == 0) {
        snprintf(buf, buf_size, "%lum", (unsigned long)(sec / 60UL));
    } else if(sec > 60UL) {
        snprintf(
            buf,
            buf_size,
            "%lum %lus",
            (unsigned long)(sec / 60UL),
            (unsigned long)(sec % 60UL));
    } else {
        snprintf(buf, buf_size, "%lus", (unsigned long)sec);
    }
}

static void ws_tx_render_status(WeatherStationTxApp* app) {
    widget_reset(app->tx_widget);
    widget_add_text_box_element(
        app->tx_widget, 2, 10, 124, 48, AlignCenter, AlignCenter, app->tx_status_buf, false);
}

static void ws_tx_stop_timer(WeatherStationTxApp* app) {
    if(app->tx_interval_timer) {
        furi_timer_stop(app->tx_interval_timer);
        furi_timer_free(app->tx_interval_timer);
        app->tx_interval_timer = NULL;
    }
}

static void ws_tx_stop_radio_ex(WeatherStationTxApp* app, bool wait_complete) {
    const SubGhzDevice* dev = app->tx_active_device;
    if(app->tx_active && dev) {
        if(wait_complete) {
            /* Wait until ongoing transmission completes cleanly (max ~2000 ms) */
            for(uint16_t i = 0; i < 200 && !subghz_devices_is_async_complete_tx(dev); i++) {
                furi_delay_ms(10);
            }
        }
        subghz_devices_stop_async_tx(dev);
        subghz_devices_idle(dev);
        subghz_devices_sleep(dev);
        furi_hal_power_suppress_charge_exit();
        app->tx_active = false;
    }
}

static void ws_tx_stop_radio(WeatherStationTxApp* app) {
    ws_tx_stop_radio_ex(app, true);
}

static void ws_tx_interval_timer_cb(void* context) {
    WeatherStationTxApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, WsTxEventIntervalTick);
}

static bool ws_tx_start_burst(WeatherStationTxApp* app, const char* hex_buf, uint32_t tx_freq) {
    const SubGhzDevice* dev = app->tx_active_device;
    const char* tag = app->tx_is_ext ? "EXT" : "INT";
    app->pulse_index = 0;
    subghz_devices_reset(dev);
    subghz_devices_idle(dev);
    subghz_devices_load_preset(dev, FuriHalSubGhzPresetOok650Async, NULL);
    uint32_t actual_freq = subghz_devices_set_frequency(dev, tx_freq);

    furi_hal_power_suppress_charge_enter();
    app->tx_active = true;
    notification_message(app->notifications, &sequence_blink_cyan_10);
    if(subghz_devices_start_async_tx(dev, ws_tx_async_callback, app)) {
        app->tx_burst_count++;
        if(app->interval_sec > 0) {
            char int_buf[20];
            ws_tx_format_interval(app->interval_sec, int_buf, sizeof(int_buf));
            snprintf(
                app->tx_status_buf,
                sizeof(app->tx_status_buf),
                "TX #%lu [%s] %s\n0x%s\nEvery %s @ %lu.%02lu MHz\nBack = stop",
                (unsigned long)app->tx_burst_count,
                tag,
                ws_tx_protocol_name(app->frame.protocol),
                hex_buf,
                int_buf,
                (unsigned long)(actual_freq / 1000000UL),
                (unsigned long)((actual_freq % 1000000UL) / 10000UL));
        } else {
            snprintf(
                app->tx_status_buf,
                sizeof(app->tx_status_buf),
                "TX [%s] %s\n0x%s\n%u rep. (%u edg.) @ %lu.%02lu MHz",
                tag,
                ws_tx_protocol_name(app->frame.protocol),
                hex_buf,
                app->repeats,
                (unsigned)app->pulse_count,
                (unsigned long)(actual_freq / 1000000UL),
                (unsigned long)((actual_freq % 1000000UL) / 10000UL));
        }
        ws_tx_render_status(app);
        return true;
    }

    app->tx_active = false;
    subghz_devices_idle(dev);
    subghz_devices_sleep(dev);
    furi_hal_power_suppress_charge_exit();
    snprintf(
        app->tx_status_buf,
        sizeof(app->tx_status_buf),
        "TX [%s] blocked/failed\n@ %lu.%02lu MHz\nCheck region/band",
        tag,
        (unsigned long)(tx_freq / 1000000UL),
        (unsigned long)((tx_freq % 1000000UL) / 10000UL));
    ws_tx_render_status(app);
    return false;
}

void weather_station_scene_tx_on_enter(void* context) {
    WeatherStationTxApp* app = context;
    ws_tx_stop_timer(app);
    if(app->repeats == 0) app->repeats = 8;
    if(app->interval_sec > 86400UL) app->interval_sec = 86400UL;
    ws_tx_encode_packet(&app->packet, &app->frame);
    uint32_t tx_freq = (app->frequency_hz >= 281000000UL && app->frequency_hz <= 928000000UL)
                           ? app->frequency_hz
                           : app->frame.frequency_hz;
    app->frame.frequency_hz = tx_freq;
    app->pulse_count =
        ws_tx_build_pulses(&app->frame, app->pulse_buf, WS_TX_MAX_PULSES, app->repeats);
    app->pulse_index = 0;
    app->tx_burst_count = 0;
    app->tx_last_countdown_sec = UINT32_MAX;

    char hex_buf[36];
    ws_tx_format_hex(&app->frame, hex_buf, sizeof(hex_buf));

    widget_reset(app->tx_widget);
    if(!ws_tx_acquire_device(app)) {
        snprintf(
            app->tx_status_buf,
            sizeof(app->tx_status_buf),
            "EXT CC1101 not found\nCheck wiring / 5V OTG\nBack = return");
        ws_tx_render_status(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, WsTxViewSend);
        return;
    }

    if(app->pulse_count < 2 || app->pulse_buf[0] <= 0 ||
       !subghz_devices_is_frequency_valid(app->tx_active_device, tx_freq)) {
        snprintf(
            app->tx_status_buf,
            sizeof(app->tx_status_buf),
            "Error [%s]:\ninvalid freq/buffer",
            app->tx_is_ext ? "EXT" : "INT");
        ws_tx_render_status(app);
        view_dispatcher_switch_to_view(app->view_dispatcher, WsTxViewSend);
        return;
    }

    if(ws_tx_start_burst(app, hex_buf, tx_freq) && app->interval_sec > 0) {
        app->tx_next_tick = furi_get_tick() + furi_ms_to_ticks(app->interval_sec * 1000UL);
        app->tx_interval_timer =
            furi_timer_alloc(ws_tx_interval_timer_cb, FuriTimerTypePeriodic, app);
        if(app->tx_interval_timer) {
            furi_timer_start(app->tx_interval_timer, furi_ms_to_ticks(250UL));
        }
    }

    view_dispatcher_switch_to_view(app->view_dispatcher, WsTxViewSend);
}

bool weather_station_scene_tx_on_event(void* context, SceneManagerEvent event) {
    WeatherStationTxApp* app = context;
    if(event.type != SceneManagerEventTypeCustom || event.event != WsTxEventIntervalTick) {
        return false;
    }
    if(app->interval_sec == 0 || !app->tx_active_device) {
        return true;
    }

    if(app->tx_active && subghz_devices_is_async_complete_tx(app->tx_active_device)) {
        ws_tx_stop_radio_ex(app, false);
        app->tx_last_countdown_sec = UINT32_MAX;
    }

    uint32_t now = furi_get_tick();
    bool due = ((int32_t)(now - app->tx_next_tick) >= 0);
    if(due) {
        app->tx_next_tick = now + furi_ms_to_ticks(app->interval_sec * 1000UL);
        if(!app->tx_active) {
            char hex_buf[36];
            ws_tx_format_hex(&app->frame, hex_buf, sizeof(hex_buf));
            if(!ws_tx_start_burst(app, hex_buf, app->frame.frequency_hz)) {
                ws_tx_stop_timer(app);
            }
            app->tx_last_countdown_sec = UINT32_MAX;
        }
    } else if(!app->tx_active) {
        uint32_t tick_freq = furi_kernel_get_tick_frequency();
        if(tick_freq == 0) tick_freq = 1000UL;
        uint32_t rem_ticks = (uint32_t)(app->tx_next_tick - now);
        uint32_t rem_s = (rem_ticks + tick_freq - 1UL) / tick_freq;
        if(rem_s != app->tx_last_countdown_sec) {
            app->tx_last_countdown_sec = rem_s;
            char hex_buf[36];
            char rem_buf[20];
            ws_tx_format_hex(&app->frame, hex_buf, sizeof(hex_buf));
            ws_tx_format_interval(rem_s, rem_buf, sizeof(rem_buf));
            snprintf(
                app->tx_status_buf,
                sizeof(app->tx_status_buf),
                "Idle (#%lu) [%s]\n%s 0x%s\nNext %s @ %lu.%02lu MHz\nBack = stop",
                (unsigned long)app->tx_burst_count,
                app->tx_is_ext ? "EXT" : "INT",
                ws_tx_protocol_name(app->frame.protocol),
                hex_buf,
                rem_buf,
                (unsigned long)(app->frame.frequency_hz / 1000000UL),
                (unsigned long)((app->frame.frequency_hz % 1000000UL) / 10000UL));
            ws_tx_render_status(app);
        }
    }
    return true;
}

void weather_station_scene_tx_on_exit(void* context) {
    WeatherStationTxApp* app = context;
    ws_tx_stop_timer(app);
    ws_tx_stop_radio(app);
    ws_tx_release_device(app);
}
