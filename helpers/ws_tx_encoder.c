#include "ws_tx_encoder.h"

#include <stdio.h>
#include <string.h>

/* =========================================================================
 * Exact ports from RogueMaster 420 lib/subghz/blocks/math.c
 * ========================================================================= */

static uint64_t ws_reverse_key(uint64_t key, uint8_t bit_count) {
    uint64_t rev = 0;
    for(uint8_t i = 0; i < bit_count; i++) {
        rev = (rev << 1) | ((key >> i) & 1ULL);
    }
    return rev;
}

static uint8_t ws_reverse_nibble(uint8_t n) {
    n &= 0x0F;
    n = (uint8_t)(((n & 0x0C) >> 2) | ((n & 0x03) << 2));
    n = (uint8_t)(((n & 0x0A) >> 1) | ((n & 0x05) << 1));
    return n & 0x0F;
}

static uint8_t ws_crc4(const uint8_t* msg, size_t size, uint8_t poly, uint8_t init) {
    uint8_t rem = (uint8_t)(init << 4);
    uint8_t p = (uint8_t)(poly << 4);
    for(size_t i = 0; i < size; i++) {
        rem ^= msg[i];
        for(uint8_t b = 0; b < 8; b++) {
            rem = (rem & 0x80) ? (uint8_t)((rem << 1) ^ p) : (uint8_t)(rem << 1);
        }
    }
    return (uint8_t)((rem >> 4) & 0x0F);
}

static uint8_t ws_crc8(const uint8_t* msg, size_t size, uint8_t poly, uint8_t init) {
    uint8_t rem = init;
    for(size_t i = 0; i < size; i++) {
        rem ^= msg[i];
        for(uint8_t b = 0; b < 8; b++) {
            rem = (rem & 0x80) ? (uint8_t)((rem << 1) ^ poly) : (uint8_t)(rem << 1);
        }
    }
    return rem;
}

static uint8_t ws_lfsr_digest8(const uint8_t* msg, size_t size, uint8_t gen, uint8_t key) {
    uint8_t sum = 0;
    for(size_t b = 0; b < size; b++) {
        uint8_t data = msg[b];
        for(int i = 7; i >= 0; i--) {
            if((data >> i) & 1) sum ^= key;
            key = (key & 1) ? (uint8_t)((key >> 1) ^ gen) : (uint8_t)(key >> 1);
        }
    }
    return sum;
}

static uint8_t ws_lfsr_digest8_reflect(const uint8_t* msg, size_t size, uint8_t gen, uint8_t key) {
    uint8_t sum = 0;
    for(int b = (int)size - 1; b >= 0; b--) {
        uint8_t data = msg[b];
        for(uint8_t i = 0; i < 8; i++) {
            if((data >> i) & 1) sum ^= key;
            key = (key & 0x80) ? (uint8_t)((key << 1) ^ gen) : (uint8_t)(key << 1);
        }
    }
    return sum;
}

static uint8_t ws_add_bytes(const uint8_t* msg, size_t size) {
    uint32_t sum = 0;
    for(size_t i = 0; i < size; i++) sum += msg[i];
    return (uint8_t)sum;
}

static uint8_t ws_parity8(uint8_t byte) {
    byte ^= (uint8_t)(byte >> 4);
    byte &= 0x0F;
    return (uint8_t)((0x6996 >> byte) & 1);
}

static uint8_t ws_parity_bytes(const uint8_t* msg, size_t size) {
    uint8_t r = 0;
    for(size_t i = 0; i < size; i++) r ^= ws_parity8(msg[i]);
    return (uint8_t)(r & 1);
}

static uint8_t ws_with_even_parity(uint8_t low7) {
    uint8_t b = (uint8_t)(low7 & 0x7F);
    return ws_parity8(b) ? (uint8_t)(b | 0x80) : b;
}

static uint8_t ws_pop4(uint8_t n) {
    return (uint8_t)(((n >> 0) & 1U) + ((n >> 1) & 1U) + ((n >> 2) & 1U) + ((n >> 3) & 1U));
}

static int32_t ws_clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if(v < lo) return lo;
    if(v > hi) return hi;
    return v;
}

/* Exact rounding matching JavaScript Math.round() (round half toward +inf) */
static int32_t ws_c_x10_to_f_x10(int32_t c_x10) {
    /* f_x10 = c_x10 * 9 / 5 + 320 */
    int32_t num = c_x10 * 9;
    int32_t q;
    if(num >= 0) {
        q = (num + 2) / 5;
    } else {
        /* floor((num + 2.5)/5) = -((-num - 2) / 5) when matching JS Math.round */
        int32_t abs_n = -num;
        int32_t rem = abs_n % 5;
        q = -(abs_n / 5);
        if(rem >= 3) q -= 1;
    }
    return q + 320;
}

static uint16_t ws_to_sign_mag12(int16_t c_x10) {
    int32_t v = ws_clamp_i32(c_x10, -2048, 2047);
    if(v >= 0) return (uint16_t)(v & 0x7FF);
    return (uint16_t)(v & 0xFFF);
}

static uint16_t ws_to_int12(int16_t v) {
    return (uint16_t)(ws_clamp_i32(v, -2048, 2047) & 0xFFF);
}

static uint8_t ws_bcd_byte(int32_t v) {
    v = ws_clamp_i32(v, 0, 99);
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static uint8_t ws_gt_wt_03_crc(uint64_t data) {
    uint8_t msg[4] = {
        (uint8_t)(data >> 33),
        (uint8_t)(data >> 25),
        (uint8_t)(data >> 17),
        (uint8_t)(data >> 9),
    };
    uint8_t sum = 0;
    for(size_t k = 0; k < 4; k++) {
        uint16_t key = 0x3100;
        for(int i = 7; i >= 0; i--) {
            if((msg[k] >> i) & 1) sum ^= (uint8_t)(key & 0xFF);
            key >>= 1;
        }
    }
    return (uint8_t)(sum ^ 0x2D);
}

static uint8_t ws_auriol_hg05124a_crc(uint8_t folded) {
    uint8_t crc = (uint8_t)(0x53 ^ folded);
    for(uint8_t b = 0; b < 8; b++) {
        crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
    return crc;
}

static uint8_t ws_tx8300_crc(uint32_t pkg1) {
    uint16_t x = 0, y = 0;
    for(int i = 0; i < 32; i += 4) {
        x += (uint16_t)((pkg1 >> i) & 0x0F);
        y += (uint16_t)((pkg1 >> i) & 0x05);
    }
    return (uint8_t)(((~x & 0x0F) << 4) | (~y & 0x0F));
}

static uint16_t ws_oregon_encode_temp16(int16_t c_x10) {
    /* Sign bit 0x08 matches both Flipper (nibble != 0) and rtl_433 (0x01 adds +100 C!). */
    uint16_t neg = (c_x10 < 0) ? 8U : 0U;
    int32_t a = ws_clamp_i32((c_x10 < 0) ? -c_x10 : c_x10, 0, 999);
    uint16_t tens = (uint16_t)(a / 100);
    uint16_t ones = (uint16_t)((a % 100) / 10);
    uint16_t frac = (uint16_t)(a % 10);
    return (uint16_t)((frac << 12) | (ones << 8) | (tens << 4) | neg);
}

static uint8_t ws_oregon_encode_hum8(uint8_t hum) {
    int32_t h = ws_clamp_i32(hum, 0, 99);
    return (uint8_t)(((h % 10) << 4) | (h / 10));
}

static uint8_t ws_oregon_checksum(uint32_t fix, uint32_t var_no_sum, uint8_t shift_start) {
    uint8_t sum = (uint8_t)(fix & 0x0F);
    uint32_t v = var_no_sum >> shift_start;
    for(uint8_t i = 1; i < 8; i++) {
        fix >>= 4;
        sum = (uint8_t)(sum + (fix & 0x0F) + (v & 0x0F));
        v >>= 4;
    }
    return (uint8_t)(((sum >> 4) & 0x0F) | (sum << 4));
}

static uint8_t ws_solight_crc_byte(uint8_t id, uint8_t b1, uint8_t b2) {
    uint8_t msg[5] = {id, b1, b2, 0xF0, 0};
    for(uint16_t c = 0; c < 256; c++) {
        msg[4] = (uint8_t)c;
        if(ws_crc8(msg, 5, 0x31, 0x6C) == 0) return (uint8_t)c;
    }
    return 0;
}

static uint64_t ws_bit_mask(uint8_t bits) {
    if(bits >= 64) return ~0ULL;
    return (1ULL << bits) - 1ULL;
}

static uint8_t ws_frame_bit(const WsTxEncodedFrame* f, uint8_t msb_idx) {
    uint8_t bit_pos = (uint8_t)(f->bits - 1U - msb_idx);
    if(bit_pos < 64) return (uint8_t)((f->data_lo >> bit_pos) & 1ULL);
    return (uint8_t)((f->data_hi >> (bit_pos - 64)) & 1ULL);
}

static const char* const WS_PROTO_NAMES[WsTxProtoCount] = {
    "inFactory-TH", "ThermoPRO-TX4", "Nexus-TH", "GT-WT02", "GT-WT03",
    "Acurite-606TX", "Acurite-609TXC", "Acurite-986", "Bresser-3CH",
    "LaCrosse_TX", "TX141THBv2", "Oregon2", "Oregon3",
    "Acurite 592TXR", "Ambient_Weather", "Auriol HG06061", "Auriol HG02832",
    "Oregon-v1", "TX8300", "Wendox W6726", "Auriol AHFL", "Kedsum-TH",
    "EMOS E601x", "Acurite 5n1", "Vauno-EN8822C", "BL999", "Solight TE44",
    "Xmart SWS-S003", "Nexus-T",
};

static const uint8_t WS_PROTO_BITS[WsTxProtoCount] = {
    40, 37, 36, 37, 41, 32, 40, 40, 40, 44, 40, 64, 68,
    56, 48, 37, 40, 32, 72, 29, 42, 42, 120, 64, 42, 36, 36, 64, 36,
};

static const uint32_t WS_PROTO_ID_MAX[WsTxProtoCount] = {
    0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFFFU,
    0xFFU, 0x7FU, 0xFFU, 0xFFU, 0xFFU, 0x3FFFU, 0xFFU, 0x3FU,
    0xFFU, 0x3FU, 0x7FU, 0x1FU, 0xFFU, 0xFFU, 0xFFU, 0x3FFFU,
    0xFFU, 0xFFU, 0xFFU, 0xFFFFU, 0xFFU,
};

static const uint8_t WS_PROTO_CH_MIN[WsTxProtoCount] = {
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 0, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 0,
    1, 1, 1, 1, 1,
};

static const uint8_t WS_PROTO_CH_MAX[WsTxProtoCount] = {
    3, 3, 3, 3, 3, 1, 1, 2,
    3, 1, 3, 3, 10, 3, 8, 3,
    3, 4, 3, 1, 3, 3, 3, 3,
    3, 3, 3, 1, 3,
};

static const uint8_t WS_PROTO_HAS_TEMP[WsTxProtoCount] = {
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1,
};

static const uint8_t WS_PROTO_HAS_HUM[WsTxProtoCount] = {
    1, 1, 1, 1, 1, 0, 1, 0,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 0, 1, 0, 1, 1, 1, 1,
    1, 1, 0, 1, 0,
};

static const uint8_t WS_PROTO_HAS_CH[WsTxProtoCount] = {
    1, 1, 1, 1, 1, 0, 0, 1,
    1, 0, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 0, 1, 1, 1, 1,
    1, 1, 1, 0, 1,
};

static const uint8_t WS_PROTO_HAS_BATT[WsTxProtoCount] = {
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 0, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 0, 1,
};

static const uint8_t WS_PROTO_BTN_MAX[WsTxProtoCount] = {
    0, 1, 0, 1, 1, 0, 0, 0,
    1, 0, 1, 0, 0, 0, 0, 0,
    1, 0, 0, 0, 1, 0, 0, 0,
    0, 0, 0, 2, 0,
};

static const uint8_t WS_PROTO_ACURITE_COMPASS_TO_RAW[16] = {
    6, 14, 12, 8, 10, 11, 9, 13, 15, 7, 5, 1, 3, 2, 0, 4,
};

const char* ws_tx_protocol_name(WsTxProtocolId id) {
    if(id >= WsTxProtoCount) return "Unknown";
    return WS_PROTO_NAMES[id];
}

uint8_t ws_tx_protocol_bits(WsTxProtocolId id) {
    if(id >= WsTxProtoCount) return 0;
    return WS_PROTO_BITS[id];
}

uint32_t ws_tx_protocol_id_max(WsTxProtocolId id) {
    if(id >= WsTxProtoCount) return 0xFFU;
    return WS_PROTO_ID_MAX[id];
}

uint8_t ws_tx_protocol_ch_min(WsTxProtocolId id) {
    if(id >= WsTxProtoCount) return 1;
    return WS_PROTO_CH_MIN[id];
}

uint8_t ws_tx_protocol_ch_max(WsTxProtocolId id) {
    if(id >= WsTxProtoCount) return 3;
    return WS_PROTO_CH_MAX[id];
}

bool ws_tx_protocol_has_temp(WsTxProtocolId id) {
    return (id < WsTxProtoCount) && WS_PROTO_HAS_TEMP[id];
}

bool ws_tx_protocol_has_hum(WsTxProtocolId id) {
    return (id < WsTxProtoCount) && WS_PROTO_HAS_HUM[id];
}

bool ws_tx_protocol_has_ch(WsTxProtocolId id) {
    return (id < WsTxProtoCount) && WS_PROTO_HAS_CH[id];
}

bool ws_tx_protocol_has_batt(WsTxProtocolId id) {
    return (id < WsTxProtoCount) && WS_PROTO_HAS_BATT[id];
}

uint8_t ws_tx_protocol_btn_max(WsTxProtocolId id) {
    return (id < WsTxProtoCount) ? WS_PROTO_BTN_MAX[id] : 0U;
}

bool ws_tx_protocol_has_wind(WsTxProtocolId id) {
    return (id == WsTxProtoEmose601x || id == WsTxProtoAcurite5n1);
}

bool ws_tx_protocol_has_wind_dir(WsTxProtocolId id) {
    return (id == WsTxProtoEmose601x || id == WsTxProtoAcurite5n1);
}

bool ws_tx_protocol_has_rain(WsTxProtocolId id) {
    return (id == WsTxProtoAcurite5n1);
}

bool ws_tx_protocol_has_msg_type(WsTxProtocolId id) {
    return (id == WsTxProtoLacrosseTx || id == WsTxProtoAcurite5n1);
}

bool ws_tx_encode_packet(const WsTxPacket* pkt, WsTxEncodedFrame* out) {
    if(!pkt || !out || pkt->protocol >= WsTxProtoCount) return false;
    memset(out, 0, sizeof(*out));
    out->protocol = pkt->protocol;
    out->bits = WS_PROTO_BITS[pkt->protocol];
    out->frequency_hz = 433920000U;
    uint64_t base_lo = pkt->has_raw ? pkt->raw_lo : 0ULL;
    uint64_t base_hi = pkt->has_raw ? pkt->raw_hi : 0ULL;

    static const uint8_t acurite_ch_to_raw[4] = {1, 3, 2, 0};

    switch(pkt->protocol) {
    case WsTxProtoInfactory: {
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint8_t id = (uint8_t)(pkt->sensor_id & 0xFF);
        uint8_t ch = (uint8_t)ws_clamp_i32(pkt->channel, 0, 3);
        uint8_t batt = pkt->battery_low ? 1U : 0U;
        uint16_t tf10 = (uint16_t)ws_clamp_i32(ws_c_x10_to_f_x10(pkt->temp_c_x10) + 900, 0, 0xFFF);
        uint8_t hum_bcd = (pkt->humidity >= 100) ? 0xA0 : ws_bcd_byte(pkt->humidity);
        uint64_t d = ((uint64_t)id << 32) | (((base_lo >> 27) & 1ULL) << 27) |
                     ((uint64_t)batt << 26) | (((base_lo >> 24) & 3ULL) << 24) |
                     ((uint64_t)tf10 << 12) | ((uint64_t)hum_bcd << 4) |
                     (((base_lo >> 2) & 3ULL) << 2) | (ch & 3U);
        uint8_t msg[4] = {
            (uint8_t)(d >> 32),
            (uint8_t)(((d >> 24) & 0x0F) | ((d & 0x0F) << 4)),
            (uint8_t)(d >> 16),
            (uint8_t)(d >> 8),
        };
        uint8_t crc = (uint8_t)((ws_crc4(msg, 4, 0x13, 0) ^ ((d >> 4) & 0x0F)) & 0x0F);
        out->data_lo = d | ((uint64_t)crc << 28);
        return true;
    }

    case WsTxProtoThermoproTx4: {
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint8_t hdr = (((base_lo >> 33) & 0x0F) == 0x06) ? 0x06 : 0x09;
        uint8_t pad = (uint8_t)(base_lo & 1ULL);
        uint8_t ch = (uint8_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3);
        uint16_t tr = ws_to_sign_mag12(pkt->temp_c_x10);
        uint8_t hum = (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100);
        out->data_lo = ((uint64_t)hdr << 33) | ((uint64_t)(pkt->sensor_id & 0xFF) << 25) |
                       ((uint64_t)(pkt->battery_low ? 1U : 0U) << 24) |
                       ((uint64_t)(pkt->button ? 1U : 0U) << 23) | ((uint64_t)ch << 21) |
                       ((uint64_t)tr << 9) | ((uint64_t)hum << 1) | pad;
        return true;
    }

    case WsTxProtoNexusTh: {
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint8_t ch = (uint8_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3);
        uint16_t tr = ws_to_sign_mag12(pkt->temp_c_x10);
        uint8_t hum = (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100);
        out->data_lo = ((uint64_t)(pkt->sensor_id & 0xFF) << 28) |
                       ((uint64_t)(pkt->battery_low ? 0U : 1U) << 27) |
                       (((base_lo >> 26) & 1ULL) << 26) | ((uint64_t)ch << 24) |
                       ((uint64_t)tr << 12) | (0xFULL << 8) | hum;
        return true;
    }

    case WsTxProtoGtWt02: {
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint8_t ch = (uint8_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3);
        uint16_t tr = ws_to_sign_mag12(pkt->temp_c_x10);
        uint8_t hum = (uint8_t)ws_clamp_i32(pkt->humidity, 0, 127);
        uint64_t d = ((uint64_t)(pkt->sensor_id & 0xFF) << 29) |
                     ((uint64_t)(pkt->battery_low ? 1U : 0U) << 28) |
                     ((uint64_t)(pkt->button ? 1U : 0U) << 27) | ((uint64_t)ch << 25) |
                     ((uint64_t)tr << 13) | ((uint64_t)hum << 6);
        uint8_t sum = (uint8_t)((d >> 5) & 0x0E);
        uint64_t td = d >> 9;
        for(uint8_t i = 0; i < 7; i++) sum = (uint8_t)(sum + ((td >> (i * 4)) & 0x0F));
        out->data_lo = d | (sum & 0x3F);
        return true;
    }

    case WsTxProtoGtWt03: {
        out->te_short_us = 285;
        out->te_long_us = 570;
        uint8_t ch = (uint8_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3);
        uint16_t tr = ws_to_sign_mag12(pkt->temp_c_x10);
        uint8_t hum = (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100);
        uint64_t d = ((uint64_t)(pkt->sensor_id & 0xFF) << 33) | ((uint64_t)hum << 25) |
                     ((uint64_t)(pkt->battery_low ? 1U : 0U) << 24) |
                     ((uint64_t)(pkt->button ? 1U : 0U) << 23) | ((uint64_t)ch << 21) |
                     ((uint64_t)tr << 9) | (base_lo & 1ULL);
        out->data_lo = d | ((uint64_t)ws_gt_wt_03_crc(d) << 1);
        return true;
    }

    case WsTxProtoAcurite606tx: {
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint16_t tr = ws_to_sign_mag12(pkt->temp_c_x10);
        /* rtl_433 acurite_606_decode: battery_ok = (b[1] & 0x80) >> 7 (1=OK, 0=LOW) */
        uint8_t msg[3] = {
            (uint8_t)(pkt->sensor_id & 0xFF),
            (uint8_t)(((pkt->battery_low ? 0U : 1U) << 7) | (((base_lo >> 20) & 7ULL) << 4) | (tr >> 8)),
            (uint8_t)(tr & 0xFF),
        };
        uint8_t crc = ws_lfsr_digest8(msg, 3, 0x98, 0xF1);
        out->data_lo = ((uint64_t)msg[0] << 24) | ((uint64_t)msg[1] << 16) |
                       ((uint64_t)msg[2] << 8) | crc;
        return true;
    }

    case WsTxProtoAcurite609txc: {
        out->te_short_us = 500;
        out->te_long_us = 1000;
        uint16_t t12 = ws_to_int12(pkt->temp_c_x10);
        uint8_t msg[4] = {
            (uint8_t)(pkt->sensor_id & 0xFF),
            (uint8_t)(((pkt->battery_low ? 1U : 0U) << 7) | (((base_lo >> 28) & 7ULL) << 4) | (t12 >> 8)),
            (uint8_t)(t12 & 0xFF),
            (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100),
        };
        uint8_t crc = ws_add_bytes(msg, 4);
        out->data_lo = ((uint64_t)msg[0] << 32) | ((uint64_t)msg[1] << 24) |
                       ((uint64_t)msg[2] << 16) | ((uint64_t)msg[3] << 8) | crc;
        return true;
    }

    case WsTxProtoAcurite986: {
        out->te_short_us = 800;
        out->te_long_us = 1750;
        int32_t tf10 = ws_c_x10_to_f_x10(pkt->temp_c_x10);
        int32_t tf = (tf10 >= 0) ? ((tf10 + 5) / 10) : -((-tf10 + 4) / 10);
        tf = ws_clamp_i32(tf, -127, 127);
        uint8_t traw = (tf < 0) ? (uint8_t)(0x80 | ((-tf) & 0x7F)) : (uint8_t)(tf & 0x7F);
        uint8_t ch_idx = (uint8_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 1);
        /* Set 0x40 (Flipper & rtl_433 CH1 status&2) plus 0x20 for rtl_433 CH2 (status&4). */
        uint8_t batt_bits = pkt->battery_low ? (ch_idx == 1U ? 0x60U : 0x40U) : 0x00U;
        uint8_t msg[4] = {
            (uint8_t)ws_reverse_key(traw, 8),
            (uint8_t)ws_reverse_key((pkt->sensor_id >> 8) & 0xFF, 8),
            (uint8_t)ws_reverse_key(pkt->sensor_id & 0xFF, 8),
            (uint8_t)((ch_idx << 7) | batt_bits | ((base_lo >> 8) & 0x1F)),
        };
        uint8_t crc = ws_crc8(msg, 4, 0x07, 0x00);
        out->data_lo = ((uint64_t)msg[0] << 32) | ((uint64_t)msg[1] << 24) |
                       ((uint64_t)msg[2] << 16) | ((uint64_t)msg[3] << 8) | crc;
        return true;
    }

    case WsTxProtoBresser3ch: {
        out->te_short_us = 250;
        out->te_long_us = 500;
        uint16_t traw = (uint16_t)ws_clamp_i32(ws_c_x10_to_f_x10(pkt->temp_c_x10) + 900, 0, 0xFFF);
        uint8_t msg[4] = {
            (uint8_t)(pkt->sensor_id & 0xFF),
            (uint8_t)(((pkt->battery_low ? 1U : 0U) << 7) | ((pkt->button ? 1U : 0U) << 6) |
                      (ws_clamp_i32(pkt->channel, 0, 3) << 4) | (traw >> 8)),
            (uint8_t)(traw & 0xFF),
            (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100),
        };
        uint8_t crc = ws_add_bytes(msg, 4);
        out->data_lo = ((uint64_t)msg[0] << 32) | ((uint64_t)msg[1] << 24) |
                       ((uint64_t)msg[2] << 16) | ((uint64_t)msg[3] << 8) | crc;
        return true;
    }

    case WsTxProtoLacrosseTx: {
        out->te_short_us = 550;
        out->te_long_us = 1400;
        uint8_t is_hum = pkt->sub_type_hum ? 1U : 0U;
        uint8_t id7 = (uint8_t)(pkt->sensor_id & 0x7F);
        int32_t val = is_hum ? (ws_clamp_i32(pkt->humidity, 0, 99) * 10)
                             : ws_clamp_i32((int32_t)pkt->temp_c_x10 + 500, 0, 999);
        uint8_t d10 = (uint8_t)((val / 100) % 10);
        uint8_t d1 = (uint8_t)((val / 10) % 10);
        uint8_t d01 = (uint8_t)(val % 10);
        /* rtl_433 lacrossetx requires even parity over d10, d1, d01 in msg_nybbles[4] & 1 */
        uint8_t parity_bit = (uint8_t)((ws_pop4(d10) + ws_pop4(d1) + ws_pop4(d01)) & 1U);
        uint8_t nibs[9] = {
            0x0A, is_hum ? 0x0E : 0x00, (uint8_t)(id7 >> 3),
            (uint8_t)(((id7 & 7) << 1) | parity_bit),
            d10, d1, d01, d10, d1,
        };
        uint8_t crc = 0;
        uint64_t d = 0;
        for(uint8_t i = 0; i < 9; i++) {
            crc = (uint8_t)(crc + nibs[i]);
            d = (d << 4) | nibs[i];
        }
        out->data_lo = (d << 4) | (crc & 0x0F);
        return true;
    }

    case WsTxProtoLacrosseTx141thbv2: {
        out->te_short_us = 208;
        out->te_long_us = 417;
        uint16_t traw = (uint16_t)ws_clamp_i32((int32_t)pkt->temp_c_x10 + 500, 0, 0xFFF);
        uint8_t msg[4] = {
            (uint8_t)(pkt->sensor_id & 0xFF),
            (uint8_t)(((pkt->battery_low ? 1U : 0U) << 7) | ((pkt->button ? 1U : 0U) << 6) |
                      (ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3) << 4) | (traw >> 8)),
            (uint8_t)(traw & 0xFF),
            (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100),
        };
        uint8_t crc = ws_lfsr_digest8_reflect(msg, 4, 0x31, 0xF4);
        out->data_lo = ((uint64_t)msg[0] << 32) | ((uint64_t)msg[1] << 24) |
                       ((uint64_t)msg[2] << 16) | ((uint64_t)msg[3] << 8) | crc;
        return true;
    }

    case WsTxProtoOregon2: {
        out->te_short_us = 500;
        out->te_long_us = 1000;
        static const uint8_t ch_codes[3] = {1, 2, 4};
        uint8_t ch_code = ch_codes[ws_clamp_i32((int32_t)pkt->channel - 1, 0, 2)];
        uint32_t prev_fix = (uint32_t)(base_lo >> 32);
        uint32_t flags = (prev_fix & 0x0BU) | (pkt->battery_low ? 0x04U : 0U);
        uint32_t fix = (0x1D200000U) | ((uint32_t)ch_code << 12) |
                       ((uint32_t)(pkt->sensor_id & 0xFF) << 4) | flags;
        uint32_t var = ((uint32_t)ws_oregon_encode_temp16(pkt->temp_c_x10) << 8) |
                       ws_oregon_encode_hum8(pkt->humidity);
        uint8_t sum = ws_oregon_checksum(fix, var, 0);
        out->data_lo = ((uint64_t)fix << 32) | ((uint64_t)var << 8) | sum;
        return true;
    }

    case WsTxProtoOregon3: {
        out->te_short_us = 500;
        out->te_long_us = 1100;
        uint32_t prev_fix = (uint32_t)((base_hi << 28) | (base_lo >> 36));
        uint32_t flags = (prev_fix & 0x0BU) | (pkt->battery_low ? 0x04U : 0U);
        uint32_t ch = (uint32_t)ws_clamp_i32(pkt->channel, 0, 15);
        uint32_t fix = 0xF8240000U | (ch << 12) | ((uint32_t)(pkt->sensor_id & 0xFF) << 4) | flags;
        uint32_t var = ((uint32_t)ws_oregon_encode_temp16(pkt->temp_c_x10) << 12) |
                       ((uint32_t)ws_oregon_encode_hum8(pkt->humidity) << 4);
        uint8_t sum = ws_oregon_checksum(fix, var, 4);
        out->data_hi = (uint64_t)(fix >> 28);
        out->data_lo = ((uint64_t)fix << 36) | ((uint64_t)var << 8) | sum;
        return true;
    }

    case WsTxProtoAcurite592txr: {
        out->te_short_us = 220;
        out->te_long_us = 408;
        uint8_t ch_raw = acurite_ch_to_raw[ws_clamp_i32(pkt->channel, 0, 3)];
        uint16_t id = (uint16_t)(pkt->sensor_id & 0x3FFF);
        uint8_t old_b2 = (uint8_t)((base_lo >> 32) & 0x3F);
        uint16_t traw = (uint16_t)ws_clamp_i32((int32_t)pkt->temp_c_x10 + 1000, 0, 0xFFF);
        uint8_t msg[6] = {
            (uint8_t)((ch_raw << 6) | (id >> 8)),
            (uint8_t)(id & 0xFF),
            ws_with_even_parity((uint8_t)((pkt->battery_low ? 0 : 0x40) | (old_b2 ? old_b2 : 0x04))),
            ws_with_even_parity((uint8_t)ws_clamp_i32(pkt->humidity, 0, 100)),
            ws_with_even_parity((uint8_t)((traw >> 7) & 0x1F)),
            ws_with_even_parity((uint8_t)(traw & 0x7F)),
        };
        uint8_t crc = ws_add_bytes(msg, 6);
        out->data_lo = ((uint64_t)msg[0] << 48) | ((uint64_t)msg[1] << 40) |
                       ((uint64_t)msg[2] << 32) | ((uint64_t)msg[3] << 24) |
                       ((uint64_t)msg[4] << 16) | ((uint64_t)msg[5] << 8) | crc;
        return true;
    }

    case WsTxProtoAmbientWeather: {
        out->te_short_us = 500;
        out->te_long_us = 1000;
        uint8_t b0 = (uint8_t)((base_lo >> 40) & 0xFF);
        if(b0 == 0) b0 = 0x45;
        uint16_t tf10 = (uint16_t)ws_clamp_i32(ws_c_x10_to_f_x10(pkt->temp_c_x10) + 400, 0, 0xFFF);
        uint8_t msg[5] = {
            b0,
            (uint8_t)(pkt->sensor_id & 0xFF),
            (uint8_t)(((pkt->battery_low ? 1U : 0U) << 7) |
                      (ws_clamp_i32((int32_t)pkt->channel - 1, 0, 7) << 4) | (tf10 >> 8)),
            (uint8_t)(tf10 & 0xFF),
            (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100),
        };
        uint8_t crc = (uint8_t)(ws_lfsr_digest8(msg, 5, 0x98, 0x3E) ^ 0x64);
        out->data_lo = ((uint64_t)msg[0] << 40) | ((uint64_t)msg[1] << 32) |
                       ((uint64_t)msg[2] << 24) | ((uint64_t)msg[3] << 16) |
                       ((uint64_t)msg[4] << 8) | crc;
        return true;
    }

    case WsTxProtoAuriolTh: {
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint8_t ch = (uint8_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3);
        int32_t tenths = (int32_t)pkt->temp_c_x10;
        uint16_t tr11 = (tenths >= 0)
            ? (uint16_t)ws_clamp_i32(tenths, 0, 0x3FF)
            : (uint16_t)((0x800 - ws_clamp_i32(-tenths, 1, 0x400)) & 0x7FF);
        uint8_t hum = (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100);
        out->data_lo = ((uint64_t)(pkt->sensor_id & 0x3F) << 31) |
                       ((uint64_t)(pkt->battery_low ? 1U : 0U) << 30) |
                       (((base_lo >> 27) & 7ULL) << 27) | ((uint64_t)ch << 25) |
                       (((base_lo >> 24) & 1ULL) << 24) | ((uint64_t)tr11 << 13) |
                       (((base_lo >> 12) & 1ULL) << 12) |
                       (0xEULL << 8) | ((uint64_t)hum << 1) | (base_lo & 1ULL);
        return true;
    }

    case WsTxProtoAuriolHg05124a: {
        out->te_short_us = 252;
        out->te_long_us = 612;
        uint16_t t12 = ws_to_int12(pkt->temp_c_x10);
        uint8_t b0 = (uint8_t)(pkt->sensor_id & 0xFF);
        uint8_t b1 = (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100);
        uint8_t b2 = (uint8_t)(((pkt->battery_low ? 1U : 0U) << 7) |
                               ((pkt->button ? 1U : 0U) << 6) |
                               (ws_clamp_i32((int32_t)pkt->channel - 1, 0, 2) << 4) | (t12 >> 8));
        uint8_t b3 = (uint8_t)(t12 & 0xFF);
        uint8_t crc = ws_auriol_hg05124a_crc((uint8_t)(b0 ^ b1 ^ b2 ^ b3));
        out->data_lo = ((uint64_t)b0 << 32) | ((uint64_t)b1 << 24) |
                       ((uint64_t)b2 << 16) | ((uint64_t)b3 << 8) | crc;
        return true;
    }

    case WsTxProtoOregonV1: {
        out->te_short_us = 1465;
        out->te_long_us = 2930;
        uint8_t b0 = (uint8_t)((ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3) << 6) |
                               (pkt->sensor_id & 0x3F));
        int32_t abs10 = ws_clamp_i32((pkt->temp_c_x10 < 0) ? -pkt->temp_c_x10 : pkt->temp_c_x10, 0, 999);
        uint8_t b1 = (uint8_t)((((abs10 / 10) % 10) << 4) | (abs10 % 10));
        uint8_t b2 = (uint8_t)(((pkt->battery_low ? 1U : 0U) << 7) |
                               ((pkt->temp_c_x10 < 0 ? 1U : 0U) << 5) | ((abs10 / 100) % 10));
        uint16_t sum = (uint16_t)(b0 + b1 + b2);
        sum = (uint16_t)((sum & 0xFF) + ((sum >> 8) & 0xFF));
        uint64_t rev = (uint64_t)b0 | ((uint64_t)b1 << 8) | ((uint64_t)b2 << 16) |
                       ((uint64_t)(sum & 0xFF) << 24);
        out->data_lo = ws_reverse_key(rev, 32);
        return true;
    }

    case WsTxProtoTx8300: {
        out->te_short_us = 1940;
        out->te_long_us = 3880;
        uint8_t hum_bcd = ws_bcd_byte(pkt->humidity);
        int32_t abs10 = ws_clamp_i32((pkt->temp_c_x10 < 0) ? -pkt->temp_c_x10 : pkt->temp_c_x10, 0, 999);
        uint32_t pkg1 = ((uint32_t)hum_bcd << 24) |
                        ((uint32_t)(pkt->battery_low ? 1U : 0U) << 22) |
                        ((uint32_t)ws_clamp_i32(pkt->channel, 0, 3) << 20) |
                        ((uint32_t)(pkt->temp_c_x10 < 0 ? 1U : 0U) << 19) |
                        ((uint32_t)(pkt->sensor_id & 0x7F) << 12) |
                        ((uint32_t)(abs10 / 100) << 8) |
                        ((uint32_t)((abs10 / 10) % 10) << 4) |
                        (uint32_t)(abs10 % 10);
        uint32_t pkg2 = ~pkg1;
        uint8_t crc = ws_tx8300_crc(pkg1);
        out->data_hi = (uint64_t)(pkg1 >> 24);
        out->data_lo = ((uint64_t)pkg1 << 40) | ((uint64_t)pkg2 << 8) | crc;
        return true;
    }

    case WsTxProtoWendoxW6726: {
        out->te_short_us = 1955;
        out->te_long_us = 5865;
        uint8_t id = (uint8_t)((pkt->sensor_id & 0x1F) | 0x10);
        uint8_t sign = 1;
        uint16_t mag = 0;
        if(pkt->temp_c_x10 >= 12) {
            sign = 1;
            mag = (uint16_t)ws_clamp_i32((int32_t)pkt->temp_c_x10 - 12, 0, 0x1FF);
        } else if(pkt->temp_c_x10 >= 0) {
            sign = 0;
            mag = (uint16_t)((~(12 - pkt->temp_c_x10 - 1)) & 0x1FF);
        } else {
            sign = 0;
            int32_t neg = ws_clamp_i32(-pkt->temp_c_x10, 0, 500);
            mag = (uint16_t)((-(neg + 12)) & 0x1FF);
        }
        uint64_t d = ((uint64_t)id << 24) | ((uint64_t)sign << 23) | ((uint64_t)mag << 14) |
                     (((base_lo >> 7) & 0x7FULL) << 7) |
                     ((uint64_t)(pkt->battery_low ? 1U : 0U) << 6) |
                     (((base_lo >> 4) & 3ULL) << 4);
        uint8_t msg[4] = {
            (uint8_t)(d >> 28), (uint8_t)(d >> 20), (uint8_t)(d >> 12), (uint8_t)(d >> 4),
        };
        out->data_lo = d | ws_crc4(msg, 4, 0x9, 0xD);
        return true;
    }

    case WsTxProtoAuriolAhfl: {
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint8_t ch = (uint8_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3);
        uint16_t tr = ws_to_sign_mag12(pkt->temp_c_x10);
        uint8_t hum = (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100);
        uint64_t d = ((uint64_t)(pkt->sensor_id & 0xFF) << 34) |
                     ((uint64_t)(pkt->battery_low ? 1U : 0U) << 33) |
                     ((uint64_t)(pkt->button ? 1U : 0U) << 32) | ((uint64_t)ch << 30) |
                     ((uint64_t)tr << 18) | ((uint64_t)hum << 11) | (0x4ULL << 6);
        uint64_t payload = d >> 6;
        uint8_t sum = 0;
        for(uint8_t i = 0; i < 9; i++) sum = (uint8_t)(sum + ((payload >> (i * 4)) & 0x0F));
        out->data_lo = d | (sum & 0x3F);
        return true;
    }

    case WsTxProtoKedsumTh: {
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint16_t tf10 = (uint16_t)ws_clamp_i32(ws_c_x10_to_f_x10(pkt->temp_c_x10) + 900, 0, 0xFFF);
        uint8_t hum = (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100);
        uint16_t t_sw = (uint16_t)(((tf10 & 0x0F) << 8) | (tf10 & 0xF0) | ((tf10 >> 8) & 0x0F));
        uint8_t h_sw = (uint8_t)(((hum & 0x0F) << 4) | ((hum >> 4) & 0x0F));
        /* rtl_433 kedsum.c: battery 2 = 100% OK, 0 = bad (Flipper accepts any non-zero as OK). */
        uint64_t d = ((uint64_t)(pkt->sensor_id & 0xFF) << 32) |
                     ((uint64_t)(pkt->battery_low ? 0U : 2U) << 30) |
                     ((uint64_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3) << 28) |
                     ((uint64_t)t_sw << 16) | ((uint64_t)h_sw << 8);
        uint8_t msg[4] = {(uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        out->data_lo = d | (ws_crc4(msg, 4, 0x03, 0) & 0x0F);
        return true;
    }

    case WsTxProtoEmose601x: {
        out->te_short_us = 280;
        out->te_long_us = 796;
        /* b[4] upper 2 bits = 2 (0x80) selects EMOS-E6016 in rtl_433 so wind speed/direction are decoded. */
        uint8_t b4 = (uint8_t)(((base_hi >> 16) & 0x3FU) | 0x80U);
        uint64_t upper = (0xAAA583ULL << 32) |
                         ((uint64_t)(pkt->sensor_id & 0xFF) << 24) |
                         ((uint64_t)b4 << 16) |
                         (base_hi & 0x000000000000FFFFULL);
        uint64_t low = pkt->has_raw ? base_lo : 0x0000000000000000ULL;
        /* rtl_433 emos_e6016.c: channel = ((b[8] >> 4) & 0x3) + 1 */
        low = (low & ~(0x03ULL << 52)) | ((uint64_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 2) << 52);
        low = (low & ~(0xFFFULL << 40)) | ((uint64_t)ws_to_int12(pkt->temp_c_x10) << 40);
        low = (low & ~(0xFFULL << 32)) | ((uint64_t)ws_clamp_i32(pkt->humidity, 0, 100) << 32);
        /* rtl_433 emos_e6016.c: b[11] = wind speed raw (*0.295 m/s) */
        low = (low & ~(0xFFULL << 24)) | ((uint64_t)pkt->wind_speed_raw << 24);
        /* rtl_433 emos_e6016.c: b[12] = (wind_dir_idx << 4) | flags | (battery_ok << 2) */
        uint8_t b12 = (uint8_t)((low >> 16) & 0x0F);
        b12 = (uint8_t)((b12 & ~0x04U) | (pkt->battery_low ? 0x00U : 0x04U));
        b12 |= (uint8_t)((pkt->wind_dir_idx & 0x0FU) << 4);
        low = (low & ~(0xFFULL << 16)) | ((uint64_t)b12 << 16);
        uint8_t msg[13] = {
            (uint8_t)(upper >> 48), (uint8_t)(upper >> 40), (uint8_t)(upper >> 32),
            (uint8_t)(upper >> 24), (uint8_t)(upper >> 16), (uint8_t)(upper >> 8), (uint8_t)upper,
            (uint8_t)(low >> 56), (uint8_t)(low >> 48), (uint8_t)(low >> 40),
            (uint8_t)(low >> 32), (uint8_t)(low >> 24), (uint8_t)(low >> 16),
        };
        low = (low & ~0xFF00ULL) | ((uint64_t)ws_add_bytes(msg, 13) << 8);
        out->data_hi = upper;
        out->data_lo = low;
        return true;
    }

    case WsTxProtoAcurite5n1: {
        out->te_short_us = 220;
        out->te_long_us = 408;
        uint8_t ch_raw = acurite_ch_to_raw[ws_clamp_i32(pkt->channel, 0, 3)];
        uint16_t id = (uint16_t)(pkt->sensor_id & 0x3FFF);
        bool is_wind_rain = pkt->sub_type_hum;
        uint8_t msg_type = is_wind_rain ? 0x31U : 0x38U;
        uint8_t wind_raw = pkt->wind_speed_raw;
        uint8_t b3 = ws_with_even_parity((uint8_t)((wind_raw >> 3) & 0x1FU));
        uint8_t b4, b5, b6;
        if(is_wind_rain) {
            uint8_t dir_raw = WS_PROTO_ACURITE_COMPASS_TO_RAW[pkt->wind_dir_idx & 0x0FU];
            uint16_t rain_tips = (uint16_t)(pkt->rain_raw & 0x3FFFU);
            b4 = ws_with_even_parity((uint8_t)(((wind_raw & 0x07U) << 4) | (dir_raw & 0x0FU)));
            b5 = ws_with_even_parity((uint8_t)((rain_tips >> 7) & 0x7FU));
            b6 = ws_with_even_parity((uint8_t)(rain_tips & 0x7FU));
        } else {
            uint16_t tf10 = (uint16_t)ws_clamp_i32(ws_c_x10_to_f_x10(pkt->temp_c_x10) + 400, 0, 0x7FF);
            b4 = ws_with_even_parity((uint8_t)(((wind_raw & 0x07U) << 4) | ((tf10 >> 7) & 0x0FU)));
            b5 = ws_with_even_parity((uint8_t)(tf10 & 0x7FU));
            b6 = ws_with_even_parity((uint8_t)ws_clamp_i32(pkt->humidity, 0, 100));
        }
        uint8_t msg[7] = {
            (uint8_t)((ch_raw << 6) | (id >> 8)),
            (uint8_t)(id & 0xFF),
            ws_with_even_parity((uint8_t)((pkt->battery_low ? 0 : 0x40) | msg_type)),
            b3, b4, b5, b6,
        };
        uint8_t crc = ws_add_bytes(msg, 7);
        out->data_lo = ((uint64_t)msg[0] << 56) | ((uint64_t)msg[1] << 48) |
                       ((uint64_t)msg[2] << 40) | ((uint64_t)msg[3] << 32) |
                       ((uint64_t)msg[4] << 24) | ((uint64_t)msg[5] << 16) |
                       ((uint64_t)msg[6] << 8) | crc;
        return true;
    }

    case WsTxProtoVaunoEn8822c: {
        out->te_short_us = 500;
        out->te_long_us = 1940;
        /* rtl_433 vauno_en8822c.c: channel = ((b[1]&0x30)>>4) + 1; battery_low = (b[4]&0x10)>>4 = bit 6.
         * Set bit 33 as well so Flipper RogueMaster vauno_en8822c.c also reports battery_low. */
        uint64_t batt = pkt->battery_low ? 1ULL : 0ULL;
        uint64_t d = ((uint64_t)(pkt->sensor_id & 0xFF) << 34) |
                     (batt << 33) |
                     ((uint64_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3) << 30) |
                     ((uint64_t)ws_to_int12(pkt->temp_c_x10) << 18) |
                     ((uint64_t)ws_clamp_i32(pkt->humidity, 0, 100) << 11) |
                     (batt << 6);
        uint8_t sum = 0;
        for(uint8_t i = 6; i <= 38; i += 4) sum = (uint8_t)(sum + ((d >> i) & 0x0F));
        out->data_lo = d | (sum & 0x3F);
        return true;
    }

    case WsTxProtoBl999: {
        out->te_short_us = 500;
        out->te_long_us = 1850;
        uint8_t ch = (uint8_t)ws_clamp_i32(pkt->channel, 0, 3);
        uint8_t ch_bits = (uint8_t)(((ch & 1) << 1) | ((ch & 2) >> 1));
        uint16_t t12 = ws_to_int12((int16_t)ws_clamp_i32(pkt->temp_c_x10, -400, 500));
        uint8_t hum_b = (uint8_t)ws_clamp_i32(100 - ws_clamp_i32(pkt->humidity, 0, 100), 0, 100);
        uint8_t nib[9] = {
            (uint8_t)((pkt->sensor_id >> 4) & 0x0F),
            (uint8_t)((pkt->sensor_id & 0x0C) | ch_bits),
            pkt->battery_low ? 1U : 0U,
            (uint8_t)(t12 & 0x0F),
            (uint8_t)((t12 >> 4) & 0x0F),
            (uint8_t)((t12 >> 8) & 0x0F),
            (uint8_t)(hum_b & 0x0F),
            (uint8_t)((hum_b >> 4) & 0x0F),
            0,
        };
        uint8_t sum = 0;
        for(uint8_t i = 0; i < 8; i++) sum = (uint8_t)(sum + nib[i]);
        nib[8] = (uint8_t)(sum & 0x0F);
        uint64_t raw = 0;
        for(uint8_t i = 0; i < 9; i++) raw = (raw << 4) | ws_reverse_nibble(nib[i]);
        out->data_lo = raw;
        return true;
    }

    case WsTxProtoSolightTe44: {
        out->te_short_us = 490;
        out->te_long_us = 3000;
        uint16_t t12 = ws_to_int12(pkt->temp_c_x10);
        uint8_t id = (uint8_t)(pkt->sensor_id & 0xFF);
        uint8_t b1 = (uint8_t)(((pkt->battery_low ? 0U : 1U) << 7) |
                               (ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3) << 4) | (t12 >> 8));
        uint8_t b2 = (uint8_t)(t12 & 0xFF);
        uint8_t crc = ws_solight_crc_byte(id, b1, b2);
        out->data_lo = ((uint64_t)id << 28) | ((uint64_t)b1 << 20) |
                       ((uint64_t)b2 << 12) | (0xFULL << 8) | crc;
        return true;
    }

    case WsTxProtoXmartSwsS003: {
        out->te_short_us = 300;
        out->te_long_us = 700;
        int32_t t16 = ((int32_t)pkt->temp_c_x10 + 450) * 16;
        t16 = (t16 >= 0) ? ((t16 + 5) / 10) : -((-t16 + 4) / 10);
        t16 = ws_clamp_i32(t16, 0, 0xFFF);
        uint8_t msg[7] = {
            (pkt->button == 2) ? 0xA5 : 0x5A,
            (uint8_t)((pkt->sensor_id >> 8) & 0xFF),
            (uint8_t)(pkt->sensor_id & 0xFF),
            (uint8_t)(t16 & 0xFF),
            (uint8_t)(((base_lo >> 24) & 0xB0) | ((pkt->button == 1) ? 0x40 : 0) | ((t16 >> 8) & 0x0F)),
            (uint8_t)ws_clamp_i32(pkt->humidity, 0, 100),
            (uint8_t)((base_lo >> 8) & 0xFF),
        };
        uint8_t crc = ws_add_bytes(msg, 7);
        out->data_lo = ((uint64_t)msg[0] << 56) | ((uint64_t)msg[1] << 48) |
                       ((uint64_t)msg[2] << 40) | ((uint64_t)msg[3] << 32) |
                       ((uint64_t)msg[4] << 24) | ((uint64_t)msg[5] << 16) |
                       ((uint64_t)msg[6] << 8) | crc;
        return true;
    }

    case WsTxProtoNexusT: {
        /* rtl_433 nexus.c temperature-only variant: identical to Nexus-TH with humidity fixed to 0x00. */
        out->te_short_us = 500;
        out->te_long_us = 2000;
        uint8_t ch = (uint8_t)ws_clamp_i32((int32_t)pkt->channel - 1, 0, 3);
        uint16_t tr = ws_to_sign_mag12(pkt->temp_c_x10);
        out->data_lo = ((uint64_t)(pkt->sensor_id & 0xFF) << 28) |
                       ((uint64_t)(pkt->battery_low ? 0U : 1U) << 27) |
                       (((base_lo >> 26) & 1ULL) << 26) | ((uint64_t)ch << 24) |
                       ((uint64_t)tr << 12) | (0xFULL << 8);
        return true;
    }

    default:
        return false;
    }
}

void ws_tx_format_hex(const WsTxEncodedFrame* frame, char* buf, size_t buf_size) {
    if(!frame || !buf || buf_size == 0) return;
    size_t hex_len = (frame->bits + 3U) / 4U;
    if(buf_size <= hex_len) {
        buf[0] = '\0';
        return;
    }
    static const char HEX[] = "0123456789ABCDEF";
    for(size_t i = 0; i < hex_len; i++) {
        uint8_t shift = (uint8_t)((hex_len - 1U - i) * 4U);
        uint8_t nib;
        if(shift < 64) {
            nib = (uint8_t)((frame->data_lo >> shift) & 0x0FULL);
        } else {
            nib = (uint8_t)((frame->data_hi >> (shift - 64U)) & 0x0FULL);
        }
        buf[i] = HEX[nib];
    }
    buf[hex_len] = '\0';
}

bool ws_tx_check_frame(const WsTxEncodedFrame* f) {
    if(!f || f->protocol >= WsTxProtoCount) return false;
    uint64_t d = f->data_lo;
    switch(f->protocol) {
    case WsTxProtoInfactory: {
        uint8_t msg[4] = {(uint8_t)(d >> 32), (uint8_t)(((d >> 24) & 0x0F) | ((d & 0x0F) << 4)), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return ((ws_crc4(msg, 4, 0x13, 0) ^ ((d >> 4) & 0x0F)) & 0x0F) == ((d >> 28) & 0x0F);
    }
    case WsTxProtoThermoproTx4: {
        uint8_t t = (uint8_t)(d >> 33);
        return (t == 0x09 || t == 0x06);
    }
    case WsTxProtoNexusTh:
        return (((d >> 8) & 0x0F) == 0x0F) && ((d >> 4) != 0xFFFFFFFFULL);
    case WsTxProtoGtWt02: {
        uint8_t sum = (uint8_t)((d >> 5) & 0x0E);
        uint64_t td = d >> 9;
        for(uint8_t i = 0; i < 7; i++) sum = (uint8_t)(sum + ((td >> (i * 4)) & 0x0F));
        return d != 0 && (sum & 0x3F) == (d & 0x3F);
    }
    case WsTxProtoGtWt03:
        return ws_gt_wt_03_crc(d) == ((d >> 1) & 0xFF);
    case WsTxProtoAcurite606tx: {
        uint8_t msg[3] = {(uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return d != 0 && ws_lfsr_digest8(msg, 3, 0x98, 0xF1) == (d & 0xFF);
    }
    case WsTxProtoAcurite609txc: {
        uint8_t msg[4] = {(uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return d != 0 && ws_add_bytes(msg, 4) == (d & 0xFF);
    }
    case WsTxProtoAcurite986: {
        uint8_t msg[4] = {(uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return d != 0 && ws_crc8(msg, 4, 0x07, 0x00) == (d & 0xFF);
    }
    case WsTxProtoBresser3ch: {
        uint8_t msg[4] = {(uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return d != 0 && ws_add_bytes(msg, 4) == (d & 0xFF);
    }
    case WsTxProtoLacrosseTx: {
        uint8_t sum = 0;
        for(uint8_t i = 1; i <= 9; i++) sum = (uint8_t)(sum + ((d >> (i * 4)) & 0x0F));
        uint8_t id_nib_lo = (uint8_t)((d >> 24) & 0x0F);
        uint8_t d10 = (uint8_t)((d >> 20) & 0x0F);
        uint8_t d1 = (uint8_t)((d >> 16) & 0x0F);
        uint8_t d01 = (uint8_t)((d >> 12) & 0x0F);
        bool parity_ok = (((id_nib_lo & 1U) + ws_pop4(d10) + ws_pop4(d1) + ws_pop4(d01)) & 1U) == 0U;
        uint8_t mtype = (uint8_t)((d >> 32) & 0x0F);
        return ((d >> 36) & 0x0F) == 0x0A && (mtype == 0x00 || mtype == 0x0E) &&
               (sum & 0x0F) == (d & 0x0F) && parity_ok;
    }
    case WsTxProtoLacrosseTx141thbv2: {
        uint8_t msg[4] = {(uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return d != 0 && ws_lfsr_digest8_reflect(msg, 4, 0x31, 0xF4) == (d & 0xFF);
    }
    case WsTxProtoOregon2:
        return d != 0 && ws_oregon_checksum((uint32_t)(d >> 32), (uint32_t)((d >> 8) & 0xFFFFFFU), 0) == (d & 0xFF);
    case WsTxProtoOregon3: {
        uint32_t fix = (uint32_t)((f->data_hi << 28) | (d >> 36));
        return ws_oregon_checksum(fix, (uint32_t)((d >> 8) & 0xFFFFFFFU), 4) == (d & 0xFF);
    }
    case WsTxProtoAcurite592txr: {
        uint8_t msg[6] = {(uint8_t)(d >> 48), (uint8_t)(d >> 40), (uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return ws_add_bytes(msg, 6) == (d & 0xFF) && !ws_parity_bytes(&msg[2], 4);
    }
    case WsTxProtoAmbientWeather: {
        uint8_t msg[5] = {(uint8_t)(d >> 40), (uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return (ws_lfsr_digest8(msg, 5, 0x98, 0x3E) ^ 0x64) == (d & 0xFF);
    }
    case WsTxProtoAuriolTh:
        return (((d >> 8) & 0x0F) == 0x0E) && ((d >> 4) != 0xFFFFFFFFULL);
    case WsTxProtoAuriolHg05124a: {
        uint8_t b0 = (uint8_t)(d >> 32), b1 = (uint8_t)(d >> 24), b2 = (uint8_t)(d >> 16), b3 = (uint8_t)(d >> 8);
        return b1 <= 100 && ((b2 >> 4) & 3) <= 2 && ws_auriol_hg05124a_crc((uint8_t)(b0 ^ b1 ^ b2 ^ b3)) == (d & 0xFF);
    }
    case WsTxProtoOregonV1: {
        uint64_t r = ws_reverse_key(d, 32);
        uint16_t s = (uint16_t)((r & 0xFF) + ((r >> 8) & 0xFF) + ((r >> 16) & 0xFF));
        s = (uint16_t)((s & 0xFF) + ((s >> 8) & 0xFF));
        return d != 0 && s == ((r >> 24) & 0xFF);
    }
    case WsTxProtoTx8300: {
        uint32_t pkg1 = (uint32_t)((f->data_hi << 24) | (d >> 40));
        uint32_t pkg2 = (uint32_t)((d >> 8) & 0xFFFFFFFFU);
        return pkg2 != 0 && pkg1 == ~pkg2 && ws_tx8300_crc(pkg1) == (d & 0xFF);
    }
    case WsTxProtoWendoxW6726: {
        uint8_t msg[4] = {(uint8_t)(d >> 28), (uint8_t)(d >> 20), (uint8_t)(d >> 12), (uint8_t)(d >> 4)};
        return d != 0 && ws_crc4(msg, 4, 0x9, 0xD) == (d & 0x0F);
    }
    case WsTxProtoAuriolAhfl: {
        uint64_t payload = d >> 6;
        uint8_t sum = 0;
        for(uint8_t i = 0; i < 9; i++) sum = (uint8_t)(sum + ((payload >> (i * 4)) & 0x0F));
        return ((d >> 6) & 0x0F) == 0x04 && (sum & 0x3F) == (d & 0x3F);
    }
    case WsTxProtoKedsumTh: {
        uint8_t msg[4] = {(uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return ((ws_crc4(msg, 4, 0x03, 0) ^ ((d >> 4) & 0x0F)) & 0x0F) == (d & 0x0F);
    }
    case WsTxProtoEmose601x: {
        uint8_t msg[13] = {
            (uint8_t)(f->data_hi >> 48), (uint8_t)(f->data_hi >> 40), (uint8_t)(f->data_hi >> 32),
            (uint8_t)(f->data_hi >> 24), (uint8_t)(f->data_hi >> 16), (uint8_t)(f->data_hi >> 8), (uint8_t)f->data_hi,
            (uint8_t)(d >> 56), (uint8_t)(d >> 48), (uint8_t)(d >> 40),
            (uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16),
        };
        return ((f->data_hi >> 32) & 0xFFFFFFULL) == 0xAAA583ULL && ws_add_bytes(msg, 13) == ((d >> 8) & 0xFF);
    }
    case WsTxProtoAcurite5n1: {
        uint8_t msg[7] = {(uint8_t)(d >> 56), (uint8_t)(d >> 48), (uint8_t)(d >> 40), (uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        uint8_t mt = (uint8_t)(msg[2] & 0x3F);
        return (mt == 0x38 || mt == 0x31) && ws_add_bytes(msg, 7) == (d & 0xFF) && !ws_parity_bytes(&msg[2], 5);
    }
    case WsTxProtoVaunoEn8822c: {
        uint8_t sum = 0;
        for(uint8_t i = 6; i <= 38; i += 4) sum = (uint8_t)(sum + ((d >> i) & 0x0F));
        return sum != 0 && (sum & 0x3F) == (d & 0x3F);
    }
    case WsTxProtoBl999: {
        uint8_t sum = 0;
        for(uint8_t i = 0; i < 8; i++) sum = (uint8_t)(sum + ws_reverse_nibble((uint8_t)((d >> ((8 - i) * 4)) & 0x0F)));
        return (sum & 0x0F) == ws_reverse_nibble((uint8_t)(d & 0x0F));
    }
    case WsTxProtoSolightTe44: {
        uint8_t msg[5] = {(uint8_t)(d >> 28), (uint8_t)(d >> 20), (uint8_t)(d >> 12), 0xF0, (uint8_t)(d & 0xFF)};
        return d != 0 && ((d >> 8) & 0x0F) == 0x0F && ws_crc8(msg, 5, 0x31, 0x6C) == 0;
    }
    case WsTxProtoXmartSwsS003: {
        uint8_t m = (uint8_t)(d >> 56);
        uint8_t msg[7] = {(uint8_t)(d >> 56), (uint8_t)(d >> 48), (uint8_t)(d >> 40), (uint8_t)(d >> 32), (uint8_t)(d >> 24), (uint8_t)(d >> 16), (uint8_t)(d >> 8)};
        return (m == 0x5A || m == 0xA5) && ws_add_bytes(msg, 7) == (d & 0xFF);
    }
    case WsTxProtoNexusT:
        return (((d >> 8) & 0x0F) == 0x0F) && ((d & 0xFF) == 0x00) && ((d >> 4) != 0xFFFFFFFFULL);
    default:
        return false;
    }
}

static bool ws_push_pulse(int32_t* buf, size_t max, size_t* idx, int32_t val) {
    if(val == 0 || *idx >= max) return false;
    buf[(*idx)++] = val;
    return true;
}

/*
 * Normalized to the official Flipper Zero standard (RAW_Data & Async TX):
 * - ALWAYS starts positive (+HIGH)
 * - Strictly alternating (+HIGH, -LOW, +HIGH, -LOW, ...)
 * - No zero durations, no consecutive same-sign pulses
 * - ALWAYS ends negative (-LOW)
 */
static size_t ws_normalize_pulses(int32_t* buf, size_t count, size_t max_pulses) {
    size_t w = 0;
    for(size_t i = 0; i < count; i++) {
        int32_t v = buf[i];
        if(v == 0) continue;
        if(w > 0 && ((buf[w - 1] > 0) == (v > 0))) {
            buf[w - 1] += v;
        } else {
            buf[w++] = v;
        }
    }
    size_t start = 0;
    while(start < w && buf[start] < 0) start++;
    if(start > 0) {
        size_t nw = w - start;
        for(size_t i = 0; i < nw; i++) buf[i] = buf[start + i];
        w = nw;
    }
    if(w > 0 && buf[w - 1] > 0 && w < max_pulses) {
        buf[w++] = -2000;
    }
    return w;
}

static bool ws_push_manchester_bit(
    int32_t* out,
    size_t max_pulses,
    size_t* pos,
    uint8_t bit,
    int32_t te_short,
    bool invert_logic) {
    bool high_first = invert_logic ? (bit != 0) : (bit == 0);
    int32_t p1 = high_first ? te_short : -te_short;
    int32_t p2 = -p1;
    if(*pos > 0 && ((out[*pos - 1] > 0) == (p1 > 0))) {
        out[*pos - 1] += p1;
    } else if(!ws_push_pulse(out, max_pulses, pos, p1)) {
        return false;
    }
    return ws_push_pulse(out, max_pulses, pos, p2);
}

static bool ws_build_pwm(
    const WsTxEncodedFrame* f,
    int32_t* out,
    size_t max_pulses,
    size_t* pos,
    uint8_t repeats,
    int32_t pre_h,
    int32_t pre_l,
    uint8_t pre_count,
    int32_t sync_h,
    int32_t sync_l,
    int32_t h0,
    int32_t l0,
    int32_t h1,
    int32_t l1,
    int32_t stop_h,
    int32_t stop_l,
    int32_t final_stop_l) {
    /* Sync gap without its own preamble: start positive ONCE (+stop_h, -sync_l)
     * so repeated frames never create a double negative gap. */
    if(pre_count == 0 && sync_h == 0 && sync_l > 0) {
        int32_t sh = (stop_h > 0) ? stop_h : h0;
        if(!ws_push_pulse(out, max_pulses, pos, sh) ||
           !ws_push_pulse(out, max_pulses, pos, -sync_l)) {
            return false;
        }
    }
    for(uint8_t r = 0; r < repeats; r++) {
        for(uint8_t p = 0; p < pre_count; p++) {
            if(!ws_push_pulse(out, max_pulses, pos, pre_h) ||
               !ws_push_pulse(out, max_pulses, pos, -pre_l)) {
                return false;
            }
        }
        if(sync_h > 0) {
            if(!ws_push_pulse(out, max_pulses, pos, sync_h)) return false;
            if(sync_l > 0 && !ws_push_pulse(out, max_pulses, pos, -sync_l)) return false;
        }
        for(uint8_t i = 0; i < f->bits; i++) {
            uint8_t b = ws_frame_bit(f, i);
            if(!ws_push_pulse(out, max_pulses, pos, b ? h1 : h0) ||
               !ws_push_pulse(out, max_pulses, pos, -(b ? l1 : l0))) {
                return false;
            }
        }
        if(stop_h > 0 && !ws_push_pulse(out, max_pulses, pos, stop_h)) return false;
        int32_t gap = (r == repeats - 1 && final_stop_l > 0) ? final_stop_l : stop_l;
        if(gap > 0 && !ws_push_pulse(out, max_pulses, pos, -gap)) return false;
    }
    return true;
}

static uint64_t ws_reverse_nibbles(uint64_t val, uint8_t bit_count) {
    uint8_t num_nib = (uint8_t)((bit_count + 3U) / 4U);
    uint64_t out = 0;
    for(uint8_t i = 0; i < num_nib; i++) {
        uint8_t shift = (uint8_t)(i * 4U);
        uint8_t nib = (uint8_t)((val >> shift) & 0x0FULL);
        out |= ((uint64_t)ws_reverse_nibble(nib)) << shift;
    }
    return out;
}

size_t ws_tx_build_pulses(
    const WsTxEncodedFrame* f,
    int32_t* out,
    size_t max_pulses,
    uint8_t repeats) {
    if(!f || !out || max_pulses == 0 || repeats == 0) return 0;
    (void)ws_bit_mask;
    size_t pos = 0;
    bool ok = false;

    switch(f->protocol) {
    case WsTxProtoInfactory:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 1000, 1000, 4, 500, 8000, 500, 2000, 500, 4000, 500, 6500, 16000);
        break;
    case WsTxProtoThermoproTx4:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 9000, 500, 2000, 500, 4000, 500, 9000, 0);
        break;
    case WsTxProtoNexusTh:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 4000, 500, 1000, 500, 2000, 500, 4000, 0);
        break;
    case WsTxProtoGtWt02:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 9000, 500, 2000, 500, 4000, 500, 9000, 0);
        break;
    case WsTxProtoGtWt03:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 855, 855, 4, 0, 0, 285, 570, 570, 285, 0, 0, 2500);
        break;
    case WsTxProtoAcurite606tx:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 8500, 500, 2000, 500, 4000, 500, 8500, 0);
        break;
    case WsTxProtoAcurite609txc:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 8500, 500, 1000, 500, 2000, 500, 4000, 0);
        break;
    case WsTxProtoAcurite986:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 800, 1750, 4, 0, 0, 800, 520, 800, 880, 800, 2000, 4000);
        break;
    case WsTxProtoBresser3ch:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 750, 750, 4, 0, 0, 250, 500, 500, 250, 0, 0, 3000);
        break;
    case WsTxProtoLacrosseTx:
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            for(uint8_t i = 0; i < 44 && ok; i++) {
                uint8_t b = ws_frame_bit(f, i);
                ok = ws_push_pulse(out, max_pulses, &pos, b ? 550 : 1400) &&
                     ws_push_pulse(out, max_pulses, &pos, (i == 43) ? -9000 : -1000);
            }
        }
        break;
    case WsTxProtoLacrosseTx141thbv2:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 833, 833, 4, 0, 0, 208, 417, 417, 208, 0, 0, 3000);
        break;
    case WsTxProtoOregon2: {
        /* 16x '01' preamble + '10011001' sync yields b[1..2]=0xAA, pi=1 in rtl_433.
         * THGR228N is 68 bits: nibbles 0..13 data, nibble 14 = 0x0, nibbles 15..16 swapped sum. */
        static const uint8_t PRE[41] = {
            1,
            0,1,0,1,0,1,0,1, 0,1,0,1,0,1,0,1,
            0,1,0,1,0,1,0,1, 0,1,0,1,0,1,0,1,
            1,0,0,1,1,0,0,1
        };
        uint64_t wire_hi = ws_reverse_nibbles(f->data_lo >> 8, 56);
        uint8_t wire_cs = (uint8_t)ws_reverse_nibbles(f->data_lo & 0xFFULL, 8);
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            for(uint8_t i = 0; i < 41 && ok; i++) {
                ok = ws_push_manchester_bit(out, max_pulses, &pos, PRE[i], 500, true);
            }
            for(uint8_t i = 0; i < 68 && ok; i++) {
                uint8_t b = 0U;
                if(i < 56U) b = (uint8_t)((wire_hi >> (55U - i)) & 1ULL);
                else if(i >= 60U) b = (uint8_t)((wire_cs >> (67U - i)) & 1U);
                ok = ws_push_manchester_bit(out, max_pulses, &pos, b ? 0 : 1, 500, true) &&
                     ws_push_manchester_bit(out, max_pulses, &pos, b ? 1 : 0, 500, true);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, -8000);
        }
        break;
    }
    case WsTxProtoOregon3: {
        /* Sync nibble 0x5 ('0101') matches rtl_433 os_pattern[]={0x00,0x05} at os_pos=35. */
        static const uint8_t PRE[35] = {
            1,
            0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
            0,1,0,1
        };
        uint64_t wire_lo = ws_reverse_nibbles(f->data_lo, 64);
        uint8_t wire_hi = ws_reverse_nibble((uint8_t)(f->data_hi & 0x0FULL));
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            for(uint8_t i = 0; i < 35 && ok; i++) {
                ok = ws_push_manchester_bit(out, max_pulses, &pos, PRE[i], 500, true);
            }
            for(uint8_t i = 0; i < 68 && ok; i++) {
                uint8_t b = (i < 4)
                    ? (uint8_t)((wire_hi >> (3U - i)) & 1U)
                    : (uint8_t)((wire_lo >> (67U - i)) & 1ULL);
                ok = ws_push_manchester_bit(out, max_pulses, &pos, b, 500, true);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, -8000);
        }
        break;
    }
    case WsTxProtoAcurite592txr:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 620, 620, 4, 0, 0, 220, 408, 408, 220, 0, 2200, 0);
        break;
    case WsTxProtoAmbientWeather: {
        static const uint8_t PRE[13] = {1,0,0,0,0,0,0,0,0,0,0,0,1};
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            for(uint8_t i = 0; i < 13 && ok; i++) {
                ok = ws_push_manchester_bit(out, max_pulses, &pos, PRE[i], 500, true);
            }
            for(uint8_t i = 0; i < 48 && ok; i++) {
                ok = ws_push_manchester_bit(out, max_pulses, &pos, ws_frame_bit(f, i), 500, true);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, -5000);
        }
        break;
    }
    case WsTxProtoAuriolTh:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 4000, 500, 1000, 500, 2000, 500, 4000, 0);
        break;
    case WsTxProtoAuriolHg05124a:
        /* rtl_433 auriol_hg02832 checks bits_per_row[0]==1 && bits_per_row[1]==40. */
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            ok = ws_push_pulse(out, max_pulses, &pos, 612) &&
                 ws_push_pulse(out, max_pulses, &pos, -860) &&
                 ws_push_pulse(out, max_pulses, &pos, 860) &&
                 ws_push_pulse(out, max_pulses, &pos, -400);
            for(uint8_t i = 0; i < 40 && ok; i++) {
                uint8_t b = ws_frame_bit(f, i);
                ok = ws_push_pulse(out, max_pulses, &pos, b ? 612 : 252) &&
                     ws_push_pulse(out, max_pulses, &pos, -400);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, -63500);
        }
        break;
    case WsTxProtoOregonV1: {
        /* rtl_433 pulse_slicer_osv1: 11x(1465,-1465) + (1465,-4395) = EXACT 12 preamble pairs,
         * gap > reset_limit (14000 us -> use 15000 us), falling=1 / rising=0 after sync. */
        uint32_t d = (uint32_t)f->data_lo;
        uint8_t msb = (uint8_t)((d >> 31) & 1U);
        int32_t sync_low = msb ? -4500 : -6100;
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            for(uint8_t p = 0; p < 11 && ok; p++) {
                ok = ws_push_pulse(out, max_pulses, &pos, 1465) &&
                     ws_push_pulse(out, max_pulses, &pos, -1465);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, 1465) &&
                 ws_push_pulse(out, max_pulses, &pos, -4395) &&
                 ws_push_pulse(out, max_pulses, &pos, 5780) &&
                 ws_push_pulse(out, max_pulses, &pos, sync_low);
            if(!msb && ok) {
                ok = ws_push_pulse(out, max_pulses, &pos, 1465);
            }
            uint8_t start_i = msb ? 0U : 1U;
            for(uint8_t i = start_i; i < 32U && ok; i++) {
                uint8_t b = (uint8_t)((d >> (31U - i)) & 1U);
                int32_t p1 = b ? 1465 : -1465;
                int32_t p2 = -p1;
                if(pos > 0 && ((out[pos - 1] > 0) == (p1 > 0))) {
                    out[pos - 1] += p1;
                } else {
                    ok = ws_push_pulse(out, max_pulses, &pos, p1);
                }
                ok = ok && ws_push_pulse(out, max_pulses, &pos, p2);
            }
            if(ok) {
                if(pos > 0 && out[pos - 1] < 0) {
                    out[pos - 1] -= 15000;
                } else {
                    ok = ws_push_pulse(out, max_pulses, &pos, -15000);
                }
            }
        }
        break;
    }
    case WsTxProtoTx8300:
        /* rtl_433 ambientweather_tx8300 expects EXACT 74 PPM bits per row (2-bit repeat counter + 72 data bits). */
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            uint8_t pre0 = (uint8_t)((r >> 1) & 1U);
            uint8_t pre1 = (uint8_t)(r & 1U);
            ok = ws_push_pulse(out, max_pulses, &pos, 1940) &&
                 ws_push_pulse(out, max_pulses, &pos, pre0 ? -3880 : -1940) &&
                 ws_push_pulse(out, max_pulses, &pos, 1940) &&
                 ws_push_pulse(out, max_pulses, &pos, pre1 ? -3880 : -1940);
            for(uint8_t i = 0; i < 72 && ok; i++) {
                uint8_t b = ws_frame_bit(f, i);
                ok = ws_push_pulse(out, max_pulses, &pos, 1940) &&
                     ws_push_pulse(out, max_pulses, &pos, b ? -3880 : -1940);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, 1940) &&
                 ws_push_pulse(out, max_pulses, &pos, -12000);
        }
        break;
    case WsTxProtoWendoxW6726:
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            for(uint8_t p = 0; p < 6 && ok; p++) {
                ok = ws_push_pulse(out, max_pulses, &pos, 1955) &&
                     ws_push_pulse(out, max_pulses, &pos, -5865);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, 5865) &&
                 ws_push_pulse(out, max_pulses, &pos, -1955);
            for(uint8_t i = 1; i < 29 && ok; i++) {
                uint8_t b = ws_frame_bit(f, i);
                int32_t h = b ? 5865 : 1955;
                int32_t l = (i == 28) ? -10000 : (b ? -1955 : -5865);
                ok = ws_push_pulse(out, max_pulses, &pos, h) &&
                     ws_push_pulse(out, max_pulses, &pos, l);
            }
        }
        break;
    case WsTxProtoAuriolAhfl:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 8900, 500, 2000, 500, 4000, 500, 8900, 12000);
        break;
    case WsTxProtoKedsumTh:
        /* rtl_433 kedsum.c requires >= 5 leading empty sync rows (500,-8000) before >= 4 repeated 42-bit rows. */
        ok = true;
        for(uint8_t s = 0; s < 6 && ok; s++) {
            ok = ws_push_pulse(out, max_pulses, &pos, 500) &&
                 ws_push_pulse(out, max_pulses, &pos, -8000);
        }
        for(uint8_t r = 0; r < repeats && ok; r++) {
            for(uint8_t i = 0; i < 42 && ok; i++) {
                uint8_t b = ws_frame_bit(f, i);
                ok = ws_push_pulse(out, max_pulses, &pos, 500) &&
                     ws_push_pulse(out, max_pulses, &pos, b ? -4000 : -2000);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, 500) &&
                 ws_push_pulse(out, max_pulses, &pos, (r == repeats - 1) ? -12000 : -8000);
        }
        break;
    case WsTxProtoEmose601x:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 1836, 280, 280, 796, 796, 280, 0, 0, 4000);
        break;
    case WsTxProtoAcurite5n1:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 620, 620, 4, 0, 0, 220, 408, 408, 220, 0, 2200, 0);
        break;
    case WsTxProtoVaunoEn8822c:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 7760, 500, 1940, 500, 3880, 500, 7760, 0);
        break;
    case WsTxProtoBl999:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 9000, 500, 1850, 500, 3900, 500, 9000, 0);
        break;
    case WsTxProtoSolightTe44:
        /* Triple-compatible: Flipper solight_te44.c (36b + 490/-490), rtl_433 solight_te44.c (37b), rubicson.c (36..38b). */
        ok = ws_push_pulse(out, max_pulses, &pos, 490) &&
             ws_push_pulse(out, max_pulses, &pos, -4000);
        for(uint8_t r = 0; r < repeats && ok; r++) {
            for(uint8_t i = 0; i < 36 && ok; i++) {
                uint8_t b = ws_frame_bit(f, i);
                ok = ws_push_pulse(out, max_pulses, &pos, 490) &&
                     ws_push_pulse(out, max_pulses, &pos, b ? -1960 : -980);
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, 490) &&
                 ws_push_pulse(out, max_pulses, &pos, -490) &&
                 ws_push_pulse(out, max_pulses, &pos, 490) &&
                 ws_push_pulse(out, max_pulses, &pos, (r == repeats - 1) ? -8000 : -4000);
        }
        break;
    case WsTxProtoXmartSwsS003:
        /* RogueMaster xmart_sws_s003.c sends each byte LSB-first and reverses each byte on decode. */
        ok = true;
        for(uint8_t r = 0; r < repeats && ok; r++) {
            ok = ws_push_pulse(out, max_pulses, &pos, 4800);
            for(uint8_t byte_idx = 0; byte_idx < 8 && ok; byte_idx++) {
                uint8_t byte_val = (uint8_t)((f->data_lo >> (56U - byte_idx * 8U)) & 0xFFU);
                for(uint8_t bit = 0; bit < 8 && ok; bit++) {
                    uint8_t b = (uint8_t)((byte_val >> bit) & 1U);
                    ok = ws_push_pulse(out, max_pulses, &pos, b ? -300 : -700) &&
                         ws_push_pulse(out, max_pulses, &pos, b ? 700 : 300);
                }
            }
            ok = ok && ws_push_pulse(out, max_pulses, &pos, -3100);
        }
        break;
    case WsTxProtoNexusT:
        ok = ws_build_pwm(f, out, max_pulses, &pos, repeats, 0, 0, 0, 0, 4000, 500, 1000, 500, 2000, 500, 4000, 0);
        break;
    default:
        return 0;
    }

    if(!ok || pos == 0) return 0;
    return ws_normalize_pulses(out, pos, max_pulses);
}
