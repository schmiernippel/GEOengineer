#include "../helpers/ws_tx_encoder.h"
#include <stdio.h>
#include <stdlib.h>

static int run_case(const WsTxPacket* pkt, const char* label) {
    WsTxEncodedFrame frame;
    if(!ws_tx_encode_packet(pkt, &frame)) {
        fprintf(stderr, "FAIL encode: %s\n", label);
        return 1;
    }
    if(!ws_tx_check_frame(&frame)) {
        char h[36];
        ws_tx_format_hex(&frame, h, sizeof(h));
        fprintf(stderr, "FAIL check: %s (hex=%s)\n", label, h);
        return 1;
    }
    int32_t pulses[3072];
    size_t n = ws_tx_build_pulses(&frame, pulses, 3072, 3);
    if(n < 2 || pulses[0] <= 0 || pulses[n - 1] >= 0) {
        fprintf(stderr, "FAIL pulses bounds: %s (n=%zu, first=%ld, last=%ld)\n",
                label, n, n ? (long)pulses[0] : 0L, n ? (long)pulses[n - 1] : 0L);
        return 1;
    }
    for(size_t i = 1; i < n; i++) {
        if(pulses[i] == 0 || ((pulses[i] > 0) == (pulses[i - 1] > 0))) {
            fprintf(stderr, "FAIL pulses polarity: %s (idx=%zu, prev=%ld, cur=%ld)\n",
                    label, i, (long)pulses[i - 1], (long)pulses[i]);
            return 1;
        }
    }
    char h[36];
    ws_tx_format_hex(&frame, h, sizeof(h));
    printf("%s=%s (n=%zu,first=%ld,last=%ld)\n",
           ws_tx_protocol_name(pkt->protocol), h, n, (long)pulses[0], (long)pulses[n - 1]);
    return 0;
}

static int run_extreme_temp_check(const WsTxPacket* base_pkt) {
    const int16_t temps[2] = {-9990, 9990};
    int fails = 0;
    for(size_t t = 0; t < 2; t++) {
        WsTxPacket p = *base_pkt;
        p.temp_c_x10 = temps[t];
        WsTxEncodedFrame frame;
        if(!ws_tx_encode_packet(&p, &frame) || !ws_tx_check_frame(&frame)) {
            fprintf(stderr, "FAIL extreme temp %d: %s\n",
                    (int)temps[t], ws_tx_protocol_name(p.protocol));
            fails++;
        }
    }
    /* Also verify battery_low toggle keeps checksum valid (catches Oregon-v1 style bugs) */
    for(int b = 0; b <= 1; b++) {
        WsTxPacket p = *base_pkt;
        p.battery_low = (b == 1);
        WsTxEncodedFrame frame;
        if(!ws_tx_encode_packet(&p, &frame) || !ws_tx_check_frame(&frame)) {
            fprintf(stderr, "FAIL battery_low=%d: %s\n",
                    b, ws_tx_protocol_name(p.protocol));
            fails++;
        }
    }
    return fails;
}

int main(void) {
    const WsTxPacket cases[WsTxProtoCount] = {
        {WsTxProtoInfactory, 0x3A, 1, 215, 48, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoThermoproTx4, 0x4B, 1, 218, 52, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoNexusTh, 0x7C, 1, 224, 54, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoGtWt02, 0x52, 1, 196, 58, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoGtWt03, 0x19, 2, 182, 61, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoAcurite606tx, 0xA7, 1, 164, 0, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoAcurite609txc, 0x2D, 1, 205, 44, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoAcurite986, 0x3B42, 1, -180, 0, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoBresser3ch, 0x6F, 1, 210, 49, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoLacrosseTx, 0x24, 1, 213, 55, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoLacrosseTx141thbv2, 0x8E, 1, 221, 46, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoOregon2, 0xAB, 1, 214, 50, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoOregon3, 0x35, 1, 231, 47, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoAcurite592txr, 0x1234, 1, 220, 45, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoAmbientWeather, 0x91, 1, 211, 43, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoAuriolTh, 0x2A, 1, 203, 55, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoAuriolHg05124a, 0xD4, 1, 198, 53, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoOregonV1, 0x1A, 1, 187, 0, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoTx8300, 0x31, 1, 216, 48, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoWendoxW6726, 0x15, 1, 192, 0, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoAuriolAhfl, 0x44, 1, 208, 56, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoKedsumTh, 0x71, 1, 215, 48, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoEmose601x, 0x42, 1, 204, 51, false, 0, false, 0, 0, 0, true, 0x00AAA58342800000ULL, 0x0000CC3300049700ULL},
        {WsTxProtoAcurite5n1, 0x0B12, 1, 215, 50, false, 0, false, 12, 6, 25, false, 0, 0},
        {WsTxProtoVaunoEn8822c, 0x5C, 1, 217, 49, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoBl999, 0x35, 1, 220, 55, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoSolightTe44, 0x99, 1, 206, 0, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoXmartSwsS003, 0x1A2B, 1, 220, 50, false, 0, false, 0, 0, 0, false, 0, 0},
        {WsTxProtoNexusT, 0x7C, 1, 224, 0, false, 0, false, 0, 0, 0, false, 0, 0},
    };
    int fails = 0;
    for(size_t i = 0; i < WsTxProtoCount; i++) {
        fails += run_case(&cases[i], ws_tx_protocol_name(cases[i].protocol));
        fails += run_extreme_temp_check(&cases[i]);
    }
    /* Acurite 5n1 0x31 Wind/Dir/Rain frame */
    {
        WsTxPacket a5n1_wr = {WsTxProtoAcurite5n1, 0x0B12, 1, 0, 0, false, 0, true, 35, 10, 123, false, 0, 0};
        fails += run_case(&a5n1_wr, "Acurite 5n1 0x31");
    }
    /* EMOS E601x with wind, dir, and battery low */
    {
        WsTxPacket emos_w = {WsTxProtoEmose601x, 0x42, 1, 185, 60, true, 0, false, 24, 9, 0, true, 0x00AAA58342800000ULL, 0x0000CC3300049700ULL};
        fails += run_case(&emos_w, "EMOS E601x wind/dir/batt");
    }
    /* LaCrosse_TX parity sweep across 10 temperatures */
    for(int t = -250; t <= 425; t += 75) {
        WsTxPacket lc = {WsTxProtoLacrosseTx, 0x24, 1, (int16_t)t, 50, false, 0, false, 0, 0, 0, false, 0, 0};
        WsTxEncodedFrame f;
        if(!ws_tx_encode_packet(&lc, &f) || !ws_tx_check_frame(&f)) {
            fprintf(stderr, "FAIL LaCrosse_TX parity temp=%d\n", t);
            fails++;
        }
    }
    if(fails == 0) {
        fprintf(stderr, "PASS: all 29 protocols encoded and verified (incl. Nexus-T, Acurite 5n1 0x31/0x38, EMOS wind/dir/batt, LaCrosse parity).\n");
    }
    return fails ? 1 : 0;
}
