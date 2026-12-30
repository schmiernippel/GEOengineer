#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WsTxProtoInfactory = 0,
    WsTxProtoThermoproTx4,
    WsTxProtoNexusTh,
    WsTxProtoGtWt02,
    WsTxProtoGtWt03,
    WsTxProtoAcurite606tx,
    WsTxProtoAcurite609txc,
    WsTxProtoAcurite986,
    WsTxProtoBresser3ch,
    WsTxProtoLacrosseTx,
    WsTxProtoLacrosseTx141thbv2,
    WsTxProtoOregon2,
    WsTxProtoOregon3,
    WsTxProtoAcurite592txr,
    WsTxProtoAmbientWeather,
    WsTxProtoAuriolTh,
    WsTxProtoAuriolHg05124a,
    WsTxProtoOregonV1,
    WsTxProtoTx8300,
    WsTxProtoWendoxW6726,
    WsTxProtoAuriolAhfl,
    WsTxProtoKedsumTh,
    WsTxProtoEmose601x,
    WsTxProtoAcurite5n1,
    WsTxProtoVaunoEn8822c,
    WsTxProtoBl999,
    WsTxProtoSolightTe44,
    WsTxProtoXmartSwsS003,
    WsTxProtoNexusT,
    WsTxProtoCount = 29,
} WsTxProtocolId;

typedef struct {
    WsTxProtocolId protocol;
    uint32_t sensor_id;
    uint8_t channel;
    int16_t temp_c_x10;   /* Tenths of a degree C, e.g. 215 = 21.5 C (-9990..9990) */
    uint8_t humidity;     /* 0..100 % */
    bool battery_low;
    uint8_t button;       /* 0..2 */
    bool sub_type_hum;    /* LaCrosse_TX: true=0x0E Hum; Acurite 5n1: true=0x31 Wind/Dir/Rain */
    uint8_t wind_speed_raw; /* Acurite 5n1: 0..255 (raw*0.8278+1 km/h); EMOS: 0..255 (raw*0.295 m/s) */
    uint8_t wind_dir_idx;   /* 16-point compass index (0=N..15=NNW, 22.5 deg steps) */
    uint16_t rain_raw;      /* Acurite 5n1 0x31 rain counter in raw tips (0..16383, 0.254 mm/tip) */
    bool has_raw;         /* true = preserve untouched bits from raw_hi/raw_lo */
    uint64_t raw_hi;      /* Upper bits (>64 bits, e.g. EMOS E601x, TX8300, Oregon3) */
    uint64_t raw_lo;      /* Lower 64 bits */
} WsTxPacket;

typedef struct {
    WsTxProtocolId protocol;
    uint8_t bits;
    uint64_t data_hi;
    uint64_t data_lo;
    uint32_t frequency_hz;
    uint16_t te_short_us;
    uint16_t te_long_us;
} WsTxEncodedFrame;

const char* ws_tx_protocol_name(WsTxProtocolId id);
uint8_t ws_tx_protocol_bits(WsTxProtocolId id);
uint32_t ws_tx_protocol_id_max(WsTxProtocolId id);
uint8_t ws_tx_protocol_ch_min(WsTxProtocolId id);
uint8_t ws_tx_protocol_ch_max(WsTxProtocolId id);
bool ws_tx_protocol_has_temp(WsTxProtocolId id);
bool ws_tx_protocol_has_hum(WsTxProtocolId id);
bool ws_tx_protocol_has_ch(WsTxProtocolId id);
bool ws_tx_protocol_has_batt(WsTxProtocolId id);
uint8_t ws_tx_protocol_btn_max(WsTxProtocolId id);
bool ws_tx_protocol_has_wind(WsTxProtocolId id);
bool ws_tx_protocol_has_wind_dir(WsTxProtocolId id);
bool ws_tx_protocol_has_rain(WsTxProtocolId id);
bool ws_tx_protocol_has_msg_type(WsTxProtocolId id);

/** Encodes a measurement packet including automatic CRC/sum/parity recalculation. */
bool ws_tx_encode_packet(const WsTxPacket* pkt, WsTxEncodedFrame* out);

/** Formats the encoded frame as an exact uppercase hex string. */
void ws_tx_format_hex(const WsTxEncodedFrame* frame, char* buf, size_t buf_size);

/** Verifies checksum/CRC/parity of a frame according to RogueMaster 420 rules. */
bool ws_tx_check_frame(const WsTxEncodedFrame* frame);

/**
 * Builds the Sub-GHz pulse train (+HIGH / -LOW in microseconds) for Flipper RAW TX.
 * Returns the number of pulses written (0 on buffer overflow).
 */
size_t ws_tx_build_pulses(
    const WsTxEncodedFrame* frame,
    int32_t* out_pulses,
    size_t max_pulses,
    uint8_t repeats);

#ifdef __cplusplus
}
#endif
