/*
 * test_audio_dsp_host.c - Host C ASan+UBSan unit tests for CaihongAudioDsp.h
 *
 * Build/run:
 *   clang -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
 *       -fno-omit-frame-pointer -I../src test_audio_dsp_host.c -lm \
 *       -o /tmp/test_audio_dsp_host && /tmp/test_audio_dsp_host
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "CaihongAudioDsp.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK_TRUE(cond, msg) do { \
    g_checks++; \
    if (!(cond)) { \
        fprintf(stderr, "  [FAIL] %s (line %d)\n", (msg), __LINE__); \
        g_failures++; \
    } \
} while (0)

#define CHECK_EQ_I64(actual, expected, msg) do { \
    int64_t _a = (int64_t)(actual); \
    int64_t _e = (int64_t)(expected); \
    g_checks++; \
    if (_a != _e) { \
        fprintf(stderr, "  [FAIL] %s: got %lld, expected %lld (line %d)\n", \
                (msg), (long long)_a, (long long)_e, __LINE__); \
        g_failures++; \
    } \
} while (0)

static int32_t pack_sample(int32_t s) {
    return (int32_t)((uint32_t)s << 16);
}

static int32_t unpack_slot(int32_t slot) {
    uint32_t u = (uint32_t)slot >> 16;
    if (u >= 0x8000U) return (int32_t)u - 65536;
    return (int32_t)u;
}

static int32_t abs_i32(int32_t v) {
    return (v < 0) ? -v : v;
}

static int32_t lcg_s16(uint32_t *state) {
    *state = (*state) * 1664525U + 1013904223U;
    uint32_t v = (*state >> 16) & 0xFFFFU;
    return (v >= 0x8000U) ? (int32_t)v - 65536 : (int32_t)v;
}

static void make_steady(CaihongDsp *d, uint32_t eq, uint32_t swap) {
    caihong_dsp_reset(d);
    caihong_dsp_start_stream(d, eq, swap);
    int32_t slots[CAIHONG_DSP_TDM_CHANNELS];
    for (uint32_t i = 0; i < CAIHONG_DSP_RAMP_FRAMES; i++) {
        caihong_dsp_process_frame(d, 0, 0, slots);
    }
}

static void check_channel_groups(const int32_t slots[8], uint32_t swap,
                                 int32_t inL, int32_t inR, int line) {
    uint32_t eL = (uint32_t)pack_sample(inL);
    uint32_t eR = (uint32_t)pack_sample(inR);
    uint32_t expLeft  = (swap != 0U) ? eR : eL;
    uint32_t expRight = (swap != 0U) ? eL : eR;

    g_checks++;
    if ((uint32_t)slots[CAIHONG_DSP_TDM_SLOT_L0] != expLeft ||
        (uint32_t)slots[CAIHONG_DSP_TDM_SLOT_L1] != expLeft ||
        (uint32_t)slots[CAIHONG_DSP_TDM_SLOT_L2] != expLeft ||
        (uint32_t)slots[CAIHONG_DSP_TDM_SLOT_R0] != expRight ||
        (uint32_t)slots[CAIHONG_DSP_TDM_SLOT_R1] != expRight ||
        (uint32_t)slots[CAIHONG_DSP_TDM_SLOT_R2] != expRight ||
        slots[CAIHONG_DSP_TDM_SLOT_SILENT0] != 0 ||
        slots[CAIHONG_DSP_TDM_SLOT_SILENT1] != 0) {
        fprintf(stderr,
                "  [FAIL] TDM mapping mismatch swap=%u L=%d R=%d "
                "slots=[%u,%u,%u,%u,%u,%u,%u,%u] (line %d)\n",
                swap, inL, inR,
                (uint32_t)slots[0], (uint32_t)slots[1], (uint32_t)slots[2], (uint32_t)slots[3],
                (uint32_t)slots[4], (uint32_t)slots[5], (uint32_t)slots[6], (uint32_t)slots[7],
                line);
        g_failures++;
    }
}

/* 1. Bit-exact pass-through: EqPreset==0, steady envelope gain==32767, SwapLR 0/1 mapping */
static void test_bit_exact_passthrough_and_swap_mapping(void) {
    printf("[1] Bit-exact pass-through + SwapLR 6-channel TDM mapping\n");

    for (uint32_t swap = 0; swap <= 1U; swap++) {
        CaihongDsp d;
        make_steady(&d, 0U, swap);
        caihong_dsp_set_limiter(&d, 0U); /* test zero-cost bit-exact limiter bypass path */
        CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "steady phase");
        CHECK_EQ_I64(d.envQ15, CAIHONG_DSP_Q15_ONE, "steady env === 32767");

        /* Verify each of the 6 active AW88261 slots explicitly */
        int32_t slots[8];
        const int32_t L = 0x1234;   /* +4660 */
        const int32_t R = -0x2345;  /* -9029 */
        caihong_dsp_process_frame(&d, L, R, slots);

        uint32_t expL = (swap != 0U) ? (uint32_t)pack_sample(R) : (uint32_t)pack_sample(L);
        uint32_t expR = (swap != 0U) ? (uint32_t)pack_sample(L) : (uint32_t)pack_sample(R);

        /* AW88261 amp group per CaihongAw88261.c:
         * L group (SE4 bus0): slot 0 (0x34), slot 2 (0x35), slot 6 (0x37)
         * R group (SE7 bus1): slot 1 (0x34), slot 3 (0x35), slot 5 (0x37)
         * slots 4 & 7 silent */
        CHECK_EQ_I64((uint32_t)slots[0], expL, "swap slot 0 L0");
        CHECK_EQ_I64((uint32_t)slots[2], expL, "swap slot 2 L1");
        CHECK_EQ_I64((uint32_t)slots[6], expL, "swap slot 6 L2");
        CHECK_EQ_I64((uint32_t)slots[1], expR, "swap slot 1 R0");
        CHECK_EQ_I64((uint32_t)slots[3], expR, "swap slot 3 R1");
        CHECK_EQ_I64((uint32_t)slots[5], expR, "swap slot 5 R2");
        CHECK_EQ_I64(slots[4], 0, "swap slot 4 silent");
        CHECK_EQ_I64(slots[7], 0, "swap slot 7 silent");

        /* Exhaustive edge values + 48,000 pseudorandom frames: bit-exact pass-through */
        static const int32_t kEdge[] = {
            0, 1, -1, 2, -2, 28671, 28672, 28673, -28672, -28673,
            32000, -32000, 32766, 32767, -32767, -32768, 12345, -23456
        };
        uint32_t seedL = 0x12345678U + swap;
        uint32_t seedR = 0x9ABCDEF0U + swap * 7U;
        for (int n = 0; n < 48000; n++) {
            int32_t inL, inR;
            size_t edgeCount = sizeof(kEdge) / sizeof(kEdge[0]);
            if ((size_t)n < edgeCount) {
                inL = kEdge[n];
                inR = kEdge[edgeCount - 1U - (size_t)n];
            } else {
                inL = lcg_s16(&seedL);
                inR = lcg_s16(&seedR);
            }
            caihong_dsp_process_frame(&d, inL, inR, slots);
            check_channel_groups(slots, swap, inL, inR, __LINE__);
            if (g_failures > 20) return;
        }
        CHECK_EQ_I64(d.envQ15, CAIHONG_DSP_Q15_ONE, "pass-through env steady");
        CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "pass-through phase steady");
    }
}

/* 2. Stream start fade-in 0 -> 32767 over 512 samples, smooth max delta */
static void test_stream_start_fade_in(void) {
    printf("[2] Stream-start zero-pop fade-in (512 samples, 0 -> 32767)\n");

    CaihongDsp d;
    caihong_dsp_reset(&d);
    caihong_dsp_set_limiter(&d, 0U); /* mechanics of raw full-scale ramp with limiter bypassed */
    caihong_dsp_start_stream(&d, 0U, 0U);
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_IN_STREAM, "fade-in phase started");
    CHECK_EQ_I64(d.envQ15, 0, "fade-in starts at 0");

    const int32_t L = 32767, R = -32768;
    int32_t slots[8];
    int32_t prevL = 0, prevR = 0;
    int32_t maxDeltaL = 0, maxDeltaR = 0;

    for (uint32_t n = 0; n < CAIHONG_DSP_RAMP_FRAMES; n++) {
        caihong_dsp_process_frame(&d, L, R, slots);
        int32_t sL = unpack_slot(slots[0]);
        int32_t sR = unpack_slot(slots[1]);
        if (n == 0) {
            CHECK_EQ_I64(sL, 0, "startup sample 0 L == 0");
            CHECK_EQ_I64(sR, 0, "startup sample 0 R == 0");
        }
        if (n > 0) {
            int32_t dL = abs_i32(sL - prevL);
            int32_t dR = abs_i32(sR - prevR);
            if (dL > maxDeltaL) maxDeltaL = dL;
            if (dR > maxDeltaR) maxDeltaR = dR;
            CHECK_TRUE(sL >= prevL, "startup L monotonic rise");
            CHECK_TRUE(sR <= prevR, "startup R monotonic fall");
        }
        prevL = sL;
        prevR = sR;
        /* During the 512-sample ramp output must be strictly below full-scale */
        CHECK_TRUE(sL < L, "ramp sample below full-scale");
    }

    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "fade-in completes after 512 samples");
    CHECK_EQ_I64(d.envQ15, CAIHONG_DSP_Q15_ONE, "fade-in reaches 32767");

    caihong_dsp_process_frame(&d, L, R, slots);
    CHECK_EQ_I64(unpack_slot(slots[0]), L, "post-ramp sample exact L");
    CHECK_EQ_I64(unpack_slot(slots[1]), R, "post-ramp sample exact R");

    printf("    startup ramp max |delta|: L=%d R=%d (bound 80)\n", maxDeltaL, maxDeltaR);
    CHECK_TRUE(maxDeltaL > 0 && maxDeltaL <= 80, "startup L ramp max delta bounded <= 80");
    CHECK_TRUE(maxDeltaR > 0 && maxDeltaR <= 80, "startup R ramp max delta bounded <= 80");
}

/* 3. SwapLR flip: 256-sample fade-out -> swap trough -> 256-sample fade-in */
static void test_swap_flip_zero_pop(void) {
    printf("[3] SwapLR flip zero-pop transition (256 out + 256 in = 512 samples)\n");

    CaihongDsp d;
    make_steady(&d, 0U, 0U);
    caihong_dsp_set_limiter(&d, 0U); /* isolate swap-ramp mechanics from limiter */

    const int32_t L = 30000, R = -20000;
    int32_t slots[8];
    caihong_dsp_process_frame(&d, L, R, slots);
    CHECK_EQ_I64(unpack_slot(slots[0]), L, "pre-flip slot0 == L");
    CHECK_EQ_I64(unpack_slot(slots[1]), R, "pre-flip slot1 == R");

    int32_t prev0 = unpack_slot(slots[0]);
    int32_t prev1 = unpack_slot(slots[1]);
    int32_t maxDelta0 = 0, maxDelta1 = 0;

    caihong_dsp_set_targets(&d, 0U, 1U);
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_OUT_SWITCH, "swap flip started fade-out");

    for (uint32_t n = 0; n < 512U; n++) {
        caihong_dsp_process_frame(&d, L, R, slots);
        int32_t s0 = unpack_slot(slots[0]);
        int32_t s1 = unpack_slot(slots[1]);
        int32_t d0 = abs_i32(s0 - prev0);
        int32_t d1 = abs_i32(s1 - prev1);
        if (d0 > maxDelta0) maxDelta0 = d0;
        if (d1 > maxDelta1) maxDelta1 = d1;

        if (n == 255U) {
            /* After frame 255 the trough switches mapping and clears EQ state */
            CHECK_EQ_I64(d.activeSwap, 1U, "mapping switched at trough after 256 samples");
            CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_IN_SWITCH, "entered fade-in at trough");
            CHECK_EQ_I64(d.envQ15, 0, "trough env == 0");
        }
        if (n == 256U) {
            CHECK_EQ_I64(s0, 0, "trough sample slot0 == 0");
            CHECK_EQ_I64(s1, 0, "trough sample slot1 == 0");
        }
        prev0 = s0;
        prev1 = s1;
    }

    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "swap transition complete after 512 samples");
    CHECK_EQ_I64(d.envQ15, CAIHONG_DSP_Q15_ONE, "swap transition env restored 32767");
    CHECK_EQ_I64(d.activeSwap, 1U, "activeSwap == 1");

    caihong_dsp_process_frame(&d, L, R, slots);
    CHECK_EQ_I64(unpack_slot(slots[0]), R, "post-flip slot0 == R");
    CHECK_EQ_I64(unpack_slot(slots[1]), L, "post-flip slot1 == L");

    printf("    swap flip max |delta|: slot0=%d slot1=%d (bound 160)\n", maxDelta0, maxDelta1);
    CHECK_TRUE(maxDelta0 <= 160, "swap flip slot0 max delta <= 160 (no hard pop)");
    CHECK_TRUE(maxDelta1 <= 160, "swap flip slot1 max delta <= 160 (no hard pop)");
}

/* 4. EqPreset switch across all distinct pairs: fade trough clears filter delay lines, zero pop */
static void test_eq_switch_zero_pop_all_pairs(void) {
    printf("[4] EqPreset switch zero-pop transition + filter state reset (all 12 pairs)\n");

    const int32_t L = 30000, R = -30000;
    int32_t worstDelta = 0;

    for (uint32_t startEq = 0; startEq < 4U; startEq++) {
        for (uint32_t dstEq = 0; dstEq < 4U; dstEq++) {
            if (startEq == dstEq) continue;

            CaihongDsp d;
            make_steady(&d, startEq, 0U);
            caihong_dsp_set_limiter(&d, 0U); /* baseline EQ-switch mechanics */

            int32_t slots[8];
            /* Settle steady-state filter/limiter output on constant full-scale input */
            for (int i = 0; i < 4096; i++) {
                caihong_dsp_process_frame(&d, L, R, slots);
            }
            int32_t prev0 = unpack_slot(slots[0]);
            int32_t prev1 = unpack_slot(slots[1]);
            int32_t maxD0 = 0, maxD1 = 0;

            caihong_dsp_set_targets(&d, dstEq, 0U);
            CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_OUT_SWITCH, "eq switch started fade-out");

            for (uint32_t n = 0; n < 512U; n++) {
                caihong_dsp_process_frame(&d, L, R, slots);
                int32_t s0 = unpack_slot(slots[0]);
                int32_t s1 = unpack_slot(slots[1]);
                int32_t d0 = abs_i32(s0 - prev0);
                int32_t d1 = abs_i32(s1 - prev1);
                if (d0 > maxD0) maxD0 = d0;
                if (d1 > maxD1) maxD1 = d1;

                if (n == 255U) {
                    /* Trough after 256 fade-out samples: new preset adopted, delay lines zeroed */
                    CHECK_EQ_I64(d.activeEq, dstEq, "eq preset switched at trough");
                    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_IN_SWITCH, "eq fade-in phase");
                    CHECK_EQ_I64(d.lpL, 0, "lpL reset at trough");
                    CHECK_EQ_I64(d.lpR, 0, "lpR reset at trough");
                    CHECK_EQ_I64(d.hpL, 0, "hpL reset at trough");
                    CHECK_EQ_I64(d.hpR, 0, "hpR reset at trough");
                }
                if (n == 256U) {
                    CHECK_EQ_I64(s0, 0, "eq trough sample slot0 == 0");
                    CHECK_EQ_I64(s1, 0, "eq trough sample slot1 == 0");
                }
                prev0 = s0;
                prev1 = s1;
            }

            CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "eq transition complete after 512 samples");
            CHECK_EQ_I64(d.envQ15, CAIHONG_DSP_Q15_ONE, "eq transition env 32767");
            CHECK_EQ_I64(d.activeEq, dstEq, "eq active preset final");

            if (maxD0 > worstDelta) worstDelta = maxD0;
            if (maxD1 > worstDelta) worstDelta = maxD1;
            CHECK_TRUE(maxD0 <= 256, "eq switch slot0 max delta <= 256");
            CHECK_TRUE(maxD1 <= 256, "eq switch slot1 max delta <= 256");
        }
    }
    printf("    worst EqPreset-switch max |delta| across 12 pairs: %d (bound 256)\n", worstDelta);

    /* Full-scale 1 kHz sine + swap & EqPreset switch together: bound = natural slope + ramp */
    CaihongDsp d;
    make_steady(&d, 2U, 0U);
    caihong_dsp_set_limiter(&d, 0U);
    int32_t slots[8];
    int32_t prevL = 0, prevR = 0;
    int32_t maxDsine = 0;
    caihong_dsp_set_targets(&d, 3U, 1U);
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_OUT_SWITCH, "combined switch fade-out");
    for (uint32_t n = 0; n < 1024U; n++) {
        double ph = 2.0 * 3.14159265358979323846 * 1000.0 * (double)n / 48000.0;
        int32_t s = (int32_t)lrint(sin(ph) * 32767.0);
        caihong_dsp_process_frame(&d, s, -s, slots);
        int32_t s0 = unpack_slot(slots[0]);
        int32_t s1 = unpack_slot(slots[1]);
        if (n > 0) {
            int32_t dl = abs_i32(s0 - prevL);
            int32_t dr = abs_i32(s1 - prevR);
            if (dl > maxDsine) maxDsine = dl;
            if (dr > maxDsine) maxDsine = dr;
        }
        prevL = s0;
        prevR = s1;
        if (n == 255U) {
            CHECK_EQ_I64(d.activeEq, 3U, "combined switch preset at trough");
            CHECK_EQ_I64(d.activeSwap, 1U, "combined switch swap at trough");
            CHECK_EQ_I64(d.lpL, 0, "combined switch filter reset");
            CHECK_EQ_I64(d.hpL, 0, "combined switch filter reset");
        }
    }
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "combined switch complete");
    CHECK_EQ_I64(d.activeEq, 3U, "combined switch final eq");
    CHECK_EQ_I64(d.activeSwap, 1U, "combined switch final swap");
    printf("    1 kHz full-scale sine combined Eq+Swap switch max |delta|: %d (bound 5000)\n", maxDsine);
    CHECK_TRUE(maxDsine <= 5000, "sine combined switch max delta bounded <= 5000");
}

/* 5. Soft limiter direct properties */
static void test_soft_limiter_q15(void) {
    printf("[5] Q15 cubic soft-knee limiter (threshold 28672, bound [-32768, 32767])\n");

    int32_t prevY = caihong_dsp_soft_limit(-60000);
    CHECK_TRUE(prevY >= -32768 && prevY <= 32767, "limiter min bound");
    for (int32_t x = -59999; x <= 60000; x++) {
        int32_t y = caihong_dsp_soft_limit(x);
        CHECK_TRUE(y >= -32768 && y <= 32767, "limiter bound");
        CHECK_TRUE(y >= prevY, "limiter monotonic non-decreasing");
        if (x >= -(int32_t)CAIHONG_DSP_LIM_THRESH_Q15 &&
            x <= (int32_t)CAIHONG_DSP_LIM_THRESH_Q15) {
            CHECK_EQ_I64(y, x, "limiter linear below knee");
        }
        prevY = y;
        if (g_failures > 20) return;
    }
    CHECK_TRUE(caihong_dsp_soft_limit(28672) == 28672, "knee start linear");
    CHECK_TRUE(caihong_dsp_soft_limit(28673) == 28673, "knee first step continuous");
    CHECK_TRUE(caihong_dsp_soft_limit(32767) <= 32767 && caihong_dsp_soft_limit(32767) > 32000,
               "full-scale soft-compressed, not crushed");
    CHECK_TRUE(caihong_dsp_soft_limit(50000) == 32767, "over-full-scale clamps to 32767");
    CHECK_TRUE(caihong_dsp_soft_limit(-50000) == -32767, "negative over-full-scale clamps to -32767");
}

/* 6. 48,000-sample stability/overflow/UBSan sweep across all 4 EqPreset modes */
typedef enum {
    IN_SINE_100 = 0,
    IN_SINE_997,
    IN_IMPULSE,
    IN_DC_POS,
    IN_DC_NEG,
    IN_MAX_STEP
} InputKind;

static void generate_input(InputKind kind, int n, int32_t *outL, int32_t *outR) {
    int32_t v = 0;
    switch (kind) {
    case IN_SINE_100: {
        double ph = 2.0 * 3.14159265358979323846 * 100.0 * (double)n / 48000.0;
        v = (int32_t)lrint(sin(ph) * 32767.0);
        break;
    }
    case IN_SINE_997: {
        double ph = 2.0 * 3.14159265358979323846 * 997.0 * (double)n / 48000.0;
        v = (int32_t)lrint(sin(ph) * 32767.0);
        break;
    }
    case IN_IMPULSE:
        if (n == 0) v = 32767;
        else if (n == 100) v = -32768;
        else v = 0;
        break;
    case IN_DC_POS:
        v = 32767;
        break;
    case IN_DC_NEG:
        v = -32768;
        break;
    case IN_MAX_STEP:
        v = (n < 24000) ? -32768 : 32767;
        break;
    }
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    *outL = v;
    *outR = (kind == IN_SINE_100 || kind == IN_SINE_997) ? -v : v;
    if (*outR > 32767) *outR = 32767;
    if (*outR < -32768) *outR = -32768;
}

static void test_stability_all_modes_48000(void) {
    printf("[6] 48,000-sample stability sweep: 6 waveforms x 4 EqPreset modes\n");

    int32_t slots[8];
    int total_cases = 0;

    for (uint32_t eq = 0; eq < 4U; eq++) {
        for (int k = 0; k < 6; k++) {
            InputKind kind = (InputKind)k;
            CaihongDsp d;
            make_steady(&d, eq, 0U);

            int32_t maxAbsL = 0, maxAbsR = 0;
            int32_t tailMinL = 32767, tailMaxL = -32768;
            int32_t tailMinR = 32767, tailMaxR = -32768;

            for (int n = 0; n < 48000; n++) {
                int32_t inL, inR;
                generate_input(kind, n, &inL, &inR);
                caihong_dsp_process_frame(&d, inL, inR, slots);

                if (slots[CAIHONG_DSP_TDM_SLOT_SILENT0] != 0 ||
                    slots[CAIHONG_DSP_TDM_SLOT_SILENT1] != 0) {
                    CHECK_TRUE(0, "silent TDM slots must stay 0");
                }
                if (slots[0] != slots[2] || slots[0] != slots[6] ||
                    slots[1] != slots[3] || slots[1] != slots[5]) {
                    CHECK_TRUE(0, "active TDM slot groups must be identical");
                }
                int32_t outL = unpack_slot(slots[0]);
                int32_t outR = unpack_slot(slots[1]);
                if (outL < -32768 || outL > 32767 || outR < -32768 || outR > 32767) {
                    CHECK_TRUE(0, "output sample out of int16 bounds");
                }
                if (abs_i32(outL) > maxAbsL) maxAbsL = abs_i32(outL);
                if (abs_i32(outR) > maxAbsR) maxAbsR = abs_i32(outR);

                if (n >= 47000) {
                    if (outL < tailMinL) tailMinL = outL;
                    if (outL > tailMaxL) tailMaxL = outL;
                    if (outR < tailMinR) tailMinR = outR;
                    if (outR > tailMaxR) tailMaxR = outR;
                }
                if (g_failures > 20) return;
            }

            CHECK_EQ_I64(d.envQ15, CAIHONG_DSP_Q15_ONE, "post-sweep env steady");
            CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "post-sweep phase idle");

            if (kind == IN_IMPULSE) {
                CHECK_TRUE(tailMaxL <= 4 && tailMinL >= -4, "impulse tail decays near zero L");
                CHECK_TRUE(tailMaxR <= 4 && tailMinR >= -4, "impulse tail decays near zero R");
            } else if (kind == IN_DC_POS || kind == IN_DC_NEG || kind == IN_MAX_STEP) {
                /* After settling, output must be stationary (no limit-cycle instability) */
                CHECK_TRUE((tailMaxL - tailMinL) <= 4, "DC/step settled L");
                CHECK_TRUE((tailMaxR - tailMinR) <= 4, "DC/step settled R");
            }
            total_cases++;
            (void)maxAbsL;
            (void)maxAbsR;
        }
    }
    printf("    %d cases x 48,000 samples completed, all outputs bounded in [-32768, 32767]\n",
           total_cases);
}

/* 7. v1.2.9.0: peak limiter bit-transparency below knee + zero-cost bypass */
static void test_peak_limiter_transparency_and_bypass(void) {
    printf("[7] Peak limiter: bit-transparent below knee + bit-exact bypass\n");

    CaihongDsp d;
    caihong_dsp_reset(&d);
    CHECK_EQ_I64(d.limiterOn, 1U, "limiter default enabled after reset");
    caihong_dsp_set_limiter(&d, 0U);
    CHECK_EQ_I64(d.limiterOn, 0U, "set_limiter(0) bypass");
    caihong_dsp_set_limiter(&d, 1U);
    CHECK_EQ_I64(d.limiterOn, 1U, "set_limiter(1) enable");

    static const int32_t kBelow[] = {
        0, 1, -1, 128, -128, 4096, -4096, 12000, -12000, 20000, -20000,
        24575, -24575,
        (int32_t)CAIHONG_DSP_LIMITER_KNEE_Q15,
        -(int32_t)CAIHONG_DSP_LIMITER_KNEE_Q15
    };
    const size_t kBelowCnt = sizeof(kBelow) / sizeof(kBelow[0]);
    for (size_t i = 0; i < kBelowCnt; i++) {
        int32_t l = kBelow[i];
        int32_t r = kBelow[(i * 7U + 3U) % kBelowCnt];
        int32_t l0 = l, r0 = r;
        caihong_dsp_peak_limit(&l, &r);
        CHECK_EQ_I64(l, l0, "direct peak limit bit-exact L <= knee");
        CHECK_EQ_I64(r, r0, "direct peak limit bit-exact R <= knee");
    }

    /* Frame chain EqPreset==0 + steady envelope + limiter ON: bit-exact below knee */
    make_steady(&d, 0U, 0U);
    CHECK_EQ_I64(d.limiterOn, 1U, "make_steady keeps limiter enabled");
    int32_t slots[8];
    uint32_t seedL = 0xCAFEBABEU, seedR = 0x13579BDFU;
    for (int n = 0; n < 4800; n++) {
        int32_t inL, inR;
        if (n < 16) {
            int32_t v = (int32_t)(CAIHONG_DSP_LIMITER_KNEE_Q15 - (uint32_t)n * 97U);
            inL = (n & 1) ? -v : v;
            inR = (n & 2) ? v : -v;
        } else {
            seedL = seedL * 1664525U + 1013904223U;
            seedR = seedR * 1664525U + 1013904223U;
            inL = (int32_t)((seedL >> 16) % 49153U) - 24576;
            inR = (int32_t)((seedR >> 16) % 49153U) - 24576;
        }
        caihong_dsp_process_frame(&d, inL, inR, slots);
        check_channel_groups(slots, 0U, inL, inR, __LINE__);
        if (g_failures > 20) return;
    }

    /* Bypass: full int16 extremes pass bit-exact without limiter work */
    caihong_dsp_reset(&d);
    make_steady(&d, 0U, 0U);
    caihong_dsp_set_limiter(&d, 0U);
    static const int32_t kExtremes[][2] = {
        {32767, -32768}, {-32768, 32767}, {32767, 32767}, {-32768, -32768},
        {30000, -30000}, {-32767, 32766}
    };
    for (size_t i = 0; i < sizeof(kExtremes) / sizeof(kExtremes[0]); i++) {
        caihong_dsp_process_frame(&d, kExtremes[i][0], kExtremes[i][1], slots);
        check_channel_groups(slots, 0U, kExtremes[i][0], kExtremes[i][1], __LINE__);
    }
    caihong_dsp_start_stream(&d, 0U, 0U);
    CHECK_EQ_I64(d.limiterOn, 0U, "start_stream preserves limiter bypass");
    caihong_dsp_set_limiter(&d, 1U);
    caihong_dsp_start_stream(&d, 0U, 0U);
    CHECK_EQ_I64(d.limiterOn, 1U, "start_stream preserves limiter enabled");
}

/* 8. v1.2.9.0: Q15 soft-knee limiter compression curve + INT16_MIN/MAX overflow safety */
static void test_peak_limiter_soft_knee_and_overflow(void) {
    printf("[8] Peak limiter: smooth soft-knee compression + INT16_MIN/MAX overflow safety\n");

    /* Positive full int16 sweep: identity <= knee, monotonic, slope <= 1, never expands */
    int32_t prevOut = -1;
    for (int32_t x = 0; x <= 32767; x++) {
        int32_t l = x, r = 0;
        caihong_dsp_peak_limit(&l, &r);
        CHECK_TRUE(l >= 0 && l <= 32767, "limiter positive within int16 bounds");
        CHECK_EQ_I64(r, 0, "limiter keeps silent channel zero");
        if (x <= (int32_t)CAIHONG_DSP_LIMITER_KNEE_Q15) {
            CHECK_EQ_I64(l, x, "limiter identity at/below knee");
        } else {
            CHECK_TRUE(l <= x, "limiter never expands above knee");
            CHECK_TRUE(l >= (int32_t)CAIHONG_DSP_LIMITER_KNEE_Q15, "limiter stays above knee");
            int32_t step = l - prevOut;
            CHECK_TRUE(step >= 0 && step <= 1, "limiter smooth monotonic slope <= 1");
        }
        prevOut = l;
        if (g_failures > 20) return;
    }

    /* Negative int16 sweep: symmetric bounds, no -32768 wraparound */
    prevOut = 1;
    for (int32_t x = 0; x >= -32768; x--) {
        int32_t l = x, r = 0;
        caihong_dsp_peak_limit(&l, &r);
        CHECK_TRUE(l <= 0 && l >= -32768, "limiter negative within int16 bounds");
        if (x >= -(int32_t)CAIHONG_DSP_LIMITER_KNEE_Q15) {
            CHECK_EQ_I64(l, x, "limiter identity below negative knee");
        } else {
            CHECK_TRUE(l >= x, "limiter negative never expands above knee");
            int32_t step = prevOut - l;
            CHECK_TRUE(step >= 0 && step <= 1, "limiter negative smooth monotonic slope <= 1");
        }
        prevOut = l;
        if (g_failures > 20) return;
    }

    /* Exact knee / ceiling / INT16 extremes */
    int32_t l = 24576, r = 0;
    caihong_dsp_peak_limit(&l, &r);
    CHECK_EQ_I64(l, 24576, "knee exactly transparent");
    l = 32767; r = 0;
    caihong_dsp_peak_limit(&l, &r);
    CHECK_EQ_I64(l, 28672, "INT16_MAX soft-limited to 28672 (no wrap)");
    l = -32768; r = 0;
    caihong_dsp_peak_limit(&l, &r);
    CHECK_EQ_I64(l, -28672, "INT16_MIN soft-limited to -28672 (no wrap)");
    l = 30000; r = 0;
    caihong_dsp_peak_limit(&l, &r);
    CHECK_TRUE(l > 24576 && l < 30000, "30000 compressed smoothly above knee");

    /* Stereo-linked gain preserves L/R ratio and signs */
    int32_t sl = 30000, sr = 15000;
    caihong_dsp_peak_limit(&sl, &sr);
    CHECK_TRUE(sl > 0 && sl < 30000, "linked limiter reduces L");
    CHECK_TRUE(sr > 0 && sr < 15000, "linked limiter reduces R");
    CHECK_TRUE(sr > 0 && abs_i32(sl - 2 * sr) <= 2, "linked limiter preserves L/R ratio 2:1");
    int32_t nl = -30000, nr = 15000;
    caihong_dsp_peak_limit(&nl, &nr);
    CHECK_TRUE(nl < 0 && nr > 0, "linked limiter preserves signs");

    /* EQ/volume boost overdrive beyond int16 (up to int32 extremes) never wraps */
    static const int32_t kBoost[][2] = {
        {45000, 0}, {-45000, 0}, {65535, -65535}, {100000, -100000},
        {2147483647, -2147483647}, {-2147483647 - 1, 2147483647}
    };
    for (size_t i = 0; i < sizeof(kBoost) / sizeof(kBoost[0]); i++) {
        int32_t bl = kBoost[i][0], br = kBoost[i][1];
        caihong_dsp_peak_limit(&bl, &br);
        CHECK_TRUE(bl >= -32767 && bl <= 32767, "boost L bounded after limiter");
        CHECK_TRUE(br >= -32767 && br <= 32767, "boost R bounded after limiter");
        if (kBoost[i][0] > 0) CHECK_TRUE(bl > 24576, "large positive boost stays above knee");
        if (kBoost[i][0] < 0) CHECK_TRUE(bl < -24576, "large negative boost stays below negative knee");
        if (g_failures > 20) return;
    }

    /* Through the full frame chain with limiter active */
    CaihongDsp d;
    make_steady(&d, 0U, 0U);
    int32_t slots[8];
    caihong_dsp_process_frame(&d, 32767, -32768, slots);
    CHECK_EQ_I64(unpack_slot(slots[0]), 28671, "process INT16_MAX L linked -> 28671");
    CHECK_EQ_I64(unpack_slot(slots[1]), -28672, "process INT16_MIN R -> -28672");
    caihong_dsp_process_frame(&d, -32768, 32767, slots);
    CHECK_EQ_I64(unpack_slot(slots[0]), -28672, "process INT16_MIN L -> -28672");
    CHECK_EQ_I64(unpack_slot(slots[1]), 28671, "process INT16_MAX R linked -> 28671");
    CHECK_EQ_I64(slots[CAIHONG_DSP_TDM_SLOT_SILENT0], 0, "limiter silent slot 4 zero");
    CHECK_EQ_I64(slots[CAIHONG_DSP_TDM_SLOT_SILENT1], 0, "limiter silent slot 7 zero");

    caihong_dsp_process_frame(&d, 2147483647, -2147483647 - 1, slots);
    int32_t oL = unpack_slot(slots[0]), oR = unpack_slot(slots[1]);
    CHECK_TRUE(oL >= 0 && oL <= 32767, "process extreme positive L bounded");
    CHECK_TRUE(oR <= 0 && oR >= -32768, "process extreme negative R bounded");
}

/* 9. v1.2.9.0: limiter protects full-scale EQ-boosted content across all 4 presets */
static void test_peak_limiter_eq_boost_protection(void) {
    printf("[9] Peak limiter: EQ-boosted full-scale protection across all 4 presets\n");

    const double kPi = 3.14159265358979323846;
    int32_t slots[8];
    for (uint32_t eq = 0; eq < 4U; eq++) {
        CaihongDsp d;
        make_steady(&d, eq, 0U);
        CHECK_EQ_I64(d.limiterOn, 1U, "limiter active in EQ sweep");
        int32_t maxAbs = 0;
        for (int n = 0; n < 48000; n++) {
            double ph = 2.0 * kPi * (double)n / 48000.0;
            double v = sin(ph * 100.0) * 16000.0 + sin(ph * 997.0) * 16000.0;
            int32_t s = (int32_t)lrint(v);
            if (s > 32767) s = 32767;
            if (s < -32768) s = -32768;
            caihong_dsp_process_frame(&d, s, -s, slots);
            int32_t oL = unpack_slot(slots[0]);
            int32_t oR = unpack_slot(slots[1]);
            CHECK_TRUE(oL >= -32768 && oL <= 32767, "EQ limiter output L int16 bounds");
            CHECK_TRUE(oR >= -32768 && oR <= 32767, "EQ limiter output R int16 bounds");
            if (n >= 1024) {
                if (abs_i32(oL) > maxAbs) maxAbs = abs_i32(oL);
                if (abs_i32(oR) > maxAbs) maxAbs = abs_i32(oR);
            }
            if (g_failures > 20) return;
        }
        CHECK_TRUE(maxAbs <= 28672, "limiter caps post-EQ peaks <= 28672");
        CHECK_TRUE(maxAbs >= 20000, "limiter does not crush live audio");
        if (eq == 0U || eq == 2U) {
            printf("    EqPreset=%u full-scale composite max|y|=%d (<= 28672)\n", eq, maxAbs);
        }
    }

    /* EqPreset 2 (bass +3 dB) full-scale 100 Hz: bypass reaches old soft-limit ceiling 32767,
     * limiter ON pulls peaks back to <= 28672 */
    CaihongDsp d2;
    make_steady(&d2, 2U, 0U);
    for (int n = 0; n < 4096; n++) {
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 100.0 * (double)n / 48000.0) * 32767.0);
        caihong_dsp_process_frame(&d2, s, -s, slots);
    }
    caihong_dsp_set_limiter(&d2, 0U);
    int32_t maxOff = 0;
    for (int n = 4096; n < 4480; n++) {
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 100.0 * (double)n / 48000.0) * 32767.0);
        caihong_dsp_process_frame(&d2, s, -s, slots);
        int32_t o = unpack_slot(slots[0]);
        if (abs_i32(o) > maxOff) maxOff = abs_i32(o);
    }
    caihong_dsp_set_limiter(&d2, 1U);
    int32_t maxOn = 0;
    for (int n = 4480; n < 4864; n++) {
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 100.0 * (double)n / 48000.0) * 32767.0);
        caihong_dsp_process_frame(&d2, s, -s, slots);
        int32_t o = unpack_slot(slots[0]);
        if (abs_i32(o) > maxOn) maxOn = abs_i32(o);
    }
    printf("    EqPreset=2 100 Hz full-scale: max|y| bypass=%d -> limiter=%d\n", maxOff, maxOn);
    CHECK_TRUE(maxOff > 30000, "EQ2 bypass reaches hard ceiling 32767");
    CHECK_TRUE(maxOn <= 28672, "EQ2 limiter caps boosted peaks <= 28672");
    CHECK_TRUE(maxOn > 24576, "EQ2 limiter retains strong bass output");
}

/* RMS helper for DC-blocker measurements */
static double rms_i32(const int32_t *buf, int start, int count) {
    double acc = 0.0;
    for (int i = 0; i < count; i++) {
        double v = (double)buf[start + i];
        acc += v * v;
    }
    return sqrt(acc / (double)count);
}

/* 10. v1.2.9.0: dual-mic DC-blocker HPF (~80 Hz) */
static void test_mic_dc_blocker_hpf(void) {
    printf("[10] Mic DC-blocker (~80 Hz HPF): removes DC + 20 Hz rumble, passes 1 kHz speech\n");

    const double kPi = 3.14159265358979323846;
    CaihongDcBlock dc;
    caihong_dcblock_reset(&dc);
    CHECK_EQ_I64(dc.prevX[0], 0, "dcblock reset prevX L");
    CHECK_EQ_I64(dc.prevX[1], 0, "dcblock reset prevX R");
    CHECK_EQ_I64(dc.yQ30[0], 0, "dcblock reset y L");
    CHECK_EQ_I64(dc.yQ30[1], 0, "dcblock reset y R");

    /* DC offset removal: 8000 / -12000 step settles to zero */
    static int32_t bufL[4800], bufR[4800];
    for (int n = 0; n < 4800; n++) {
        int32_t l = 8000, r = -12000;
        caihong_dcblock_process(&dc, &l, &r);
        CHECK_TRUE(l >= -32768 && l <= 32767 && r >= -32768 && r <= 32767,
                   "DC-block output within int16 bounds");
        bufL[n] = l; bufR[n] = r;
        if (g_failures > 20) return;
    }
    CHECK_EQ_I64(bufL[0], 8000, "DC-block first sample L = x[0]");
    CHECK_EQ_I64(bufR[0], -12000, "DC-block first sample R = x[0]");
    int32_t maxResidualL = 0, maxResidualR = 0;
    for (int n = 2400; n < 4800; n++) {
        if (abs_i32(bufL[n]) > maxResidualL) maxResidualL = abs_i32(bufL[n]);
        if (abs_i32(bufR[n]) > maxResidualR) maxResidualR = abs_i32(bufR[n]);
    }
    CHECK_TRUE(maxResidualL <= 2, "DC offset removed L (residual <= 2 LSB)");
    CHECK_TRUE(maxResidualR <= 2, "DC offset removed R (residual <= 2 LSB)");

    /* 20 Hz rumble attenuation, both channels independent */
    caihong_dcblock_reset(&dc);
    const double ampL = 16000.0, ampR = 8000.0;
    static int32_t rumL[9600], rumR[9600];
    for (int n = 0; n < 9600; n++) {
        double ph = 2.0 * kPi * 20.0 * (double)n / 48000.0;
        int32_t l = (int32_t)lrint(sin(ph) * ampL);
        int32_t r = (int32_t)lrint(sin(ph) * ampR);
        caihong_dcblock_process(&dc, &l, &r);
        rumL[n] = l; rumR[n] = r;
    }
    double inRmsL = ampL / sqrt(2.0), inRmsR = ampR / sqrt(2.0);
    double ratio20L = rms_i32(rumL, 4800, 4800) / inRmsL;
    double ratio20R = rms_i32(rumR, 4800, 4800) / inRmsR;
    printf("    20 Hz rumble gain: L=%.3f R=%.3f (expect <= 0.30)\n", ratio20L, ratio20R);
    CHECK_TRUE(ratio20L <= 0.30, "20 Hz rumble attenuated >= 10.5 dB L");
    CHECK_TRUE(ratio20R <= 0.30, "20 Hz rumble attenuated >= 10.5 dB R");
    CHECK_TRUE(ratio20L >= 0.05 && ratio20R >= 0.05, "20 Hz still attenuated-passed (not muted)");

    /* 1 kHz speech passband: unity gain, clean, independent channels */
    caihong_dcblock_reset(&dc);
    static int32_t spL[5280], spR[5280];
    int32_t peakL = 0, peakR = 0;
    for (int n = 0; n < 5280; n++) {
        double ph = 2.0 * kPi * 1000.0 * (double)n / 48000.0;
        int32_t l = (int32_t)lrint(sin(ph) * 16000.0);
        int32_t r = (int32_t)lrint(sin(ph + 0.7) * 8000.0);
        caihong_dcblock_process(&dc, &l, &r);
        spL[n] = l; spR[n] = r;
        if (n >= 480) {
            if (abs_i32(l) > peakL) peakL = abs_i32(l);
            if (abs_i32(r) > peakR) peakR = abs_i32(r);
        }
    }
    double ratio1kL = rms_i32(spL, 480, 4800) / (16000.0 / sqrt(2.0));
    double ratio1kR = rms_i32(spR, 480, 4800) / (8000.0 / sqrt(2.0));
    printf("    1 kHz speech gain: L=%.4f R=%.4f (expect 0.98..1.02)\n", ratio1kL, ratio1kR);
    CHECK_TRUE(ratio1kL >= 0.98 && ratio1kL <= 1.02, "1 kHz passes cleanly L");
    CHECK_TRUE(ratio1kR >= 0.98 && ratio1kR <= 1.02, "1 kHz passes cleanly R");
    CHECK_TRUE(peakL >= 15500 && peakL <= 16500, "1 kHz peak preserved L");
    CHECK_TRUE(peakR >= 7700 && peakR <= 8300, "1 kHz peak preserved R");

    /* Full-scale step INT16_MAX -> INT16_MIN cannot wrap */
    caihong_dcblock_reset(&dc);
    int32_t l = 32767, r = 32767;
    caihong_dcblock_process(&dc, &l, &r);
    CHECK_TRUE(l > 30000 && r > 30000, "step positive first output");
    l = -32768; r = -32768;
    caihong_dcblock_process(&dc, &l, &r);
    CHECK_TRUE(l <= 0 && l >= -32768, "step negative clamped no wrap L");
    CHECK_TRUE(r <= 0 && r >= -32768, "step negative clamped no wrap R");
    CHECK_TRUE(l < -30000 && r < -30000, "step negative strong negative transient");

    /* Reset zeroes state */
    caihong_dcblock_reset(&dc);
    l = 0; r = 0;
    caihong_dcblock_process(&dc, &l, &r);
    CHECK_EQ_I64(l, 0, "reset leaves zero output L");
    CHECK_EQ_I64(r, 0, "reset leaves zero output R");
}

/* 11. v1.2.9.0: D3/S0ix stop fade-out (240 samples) + resume fade-in, state preserved */
static void test_stop_fade_out_and_resume(void) {
    printf("[11] Stop fade-out (240 samples): zero-pop to 0, preserves SwapLR/EQ/limiter, resume fade-in\n");

    const double kPi = 3.14159265358979323846;
    int32_t slots[8];

    /* A: SwapLR=1, Eq=0, limiter ON, 1 kHz sine below knee */
    CaihongDsp d;
    make_steady(&d, 0U, 1U);
    int32_t prev0 = 0, prev1 = 0;
    for (int n = 0; n < 200; n++) {
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 1000.0 * (double)n / 48000.0) * 24000.0);
        caihong_dsp_process_frame(&d, s, -s, slots);
        prev0 = unpack_slot(slots[0]);
        prev1 = unpack_slot(slots[1]);
    }
    caihong_dsp_stop_stream(&d);
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_OUT_STOP, "stop_stream enters FADE_OUT_STOP");
    CHECK_EQ_I64(d.envQ15, CAIHONG_DSP_Q15_ONE, "stop ramp starts from full envelope");
    CHECK_EQ_I64(d.activeEq, 0U, "stop preserves activeEq");
    CHECK_EQ_I64(d.targetEq, 0U, "stop preserves targetEq");
    CHECK_EQ_I64(d.activeSwap, 1U, "stop preserves activeSwap");
    CHECK_EQ_I64(d.targetSwap, 1U, "stop preserves targetSwap");
    CHECK_EQ_I64(d.limiterOn, 1U, "stop preserves limiter setting");

    int32_t prevEnv = d.envQ15;
    int32_t maxD0 = 0, maxD1 = 0;
    for (uint32_t n = 0; n < CAIHONG_DSP_STOP_FRAMES; n++) {
        int idx = 200 + (int)n;
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 1000.0 * (double)idx / 48000.0) * 24000.0);
        caihong_dsp_process_frame(&d, s, -s, slots);
        int32_t s0 = unpack_slot(slots[0]);
        int32_t s1 = unpack_slot(slots[1]);
        int32_t d0 = abs_i32(s0 - prev0), d1 = abs_i32(s1 - prev1);
        if (d0 > maxD0) maxD0 = d0;
        if (d1 > maxD1) maxD1 = d1;
        CHECK_TRUE(d.envQ15 <= prevEnv, "stop ramp envelope non-increasing");
        prevEnv = d.envQ15;
        prev0 = s0; prev1 = s1;
        if (g_failures > 20) return;
    }
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_STOPPED, "stop ramp completes in STOPPED");
    CHECK_EQ_I64(d.envQ15, 0, "stop ramp ends at env 0");
    CHECK_TRUE(abs_i32(prev0) <= 64 && abs_i32(prev1) <= 64, "last stop sample near zero");
    CHECK_TRUE(maxD0 <= 4500 && maxD1 <= 4500, "stop ramp max delta bounded (no pop)");
    printf("    stop ramp 1 kHz max |delta|: %d / %d (bound 4500), last |s|: %d / %d\n",
           maxD0, maxD1, abs_i32(prev0), abs_i32(prev1));
    CHECK_EQ_I64(d.activeSwap, 1U, "swap preserved after stop ramp");

    /* STOPPED outputs pure zero and ignores target churn */
    for (int n = 0; n < 64; n++) {
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 1000.0 * (double)(300 + n) / 48000.0) * 24000.0);
        caihong_dsp_process_frame(&d, s, -s, slots);
        for (int k = 0; k < 8; k++) CHECK_EQ_I64(slots[k], 0, "STOPPED outputs zero slots");
    }
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_STOPPED, "stays STOPPED while silent");
    caihong_dsp_stop_stream(&d);
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_STOPPED, "stop_stream idempotent when stopped");

    /* Resume: fade-in 0 -> 32767, same SwapLR preserved, zero-pop */
    caihong_dsp_start_stream(&d, d.targetEq, d.targetSwap);
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_IN_STREAM, "resume enters FADE_IN_STREAM");
    CHECK_EQ_I64(d.envQ15, 0, "resume starts from env 0");
    CHECK_EQ_I64(d.activeSwap, 1U, "resume keeps SwapLR=1");
    int32_t lastS0 = 0, lastS1 = 0;
    maxD0 = 0; maxD1 = 0;
    for (uint32_t n = 0; n < CAIHONG_DSP_RAMP_FRAMES; n++) {
        int idx = 400 + (int)n;
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 1000.0 * (double)idx / 48000.0) * 24000.0);
        caihong_dsp_process_frame(&d, s, -s, slots);
        int32_t s0 = unpack_slot(slots[0]);
        int32_t s1 = unpack_slot(slots[1]);
        int32_t d0 = abs_i32(s0 - lastS0), d1 = abs_i32(s1 - lastS1);
        if (d0 > maxD0) maxD0 = d0;
        if (d1 > maxD1) maxD1 = d1;
        lastS0 = s0; lastS1 = s1;
    }
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "resume fade-in completes");
    CHECK_EQ_I64(d.envQ15, CAIHONG_DSP_Q15_ONE, "resume env 32767");
    CHECK_TRUE(maxD0 <= 4500 && maxD1 <= 4500, "resume fade-in max delta bounded");
    int32_t postS = 12345;
    caihong_dsp_process_frame(&d, postS, -postS, slots);
    CHECK_EQ_I64(unpack_slot(slots[0]), -postS, "post-resume SwapLR slot0 == R");
    CHECK_EQ_I64(unpack_slot(slots[1]), postS, "post-resume SwapLR slot1 == L");

    /* B: EqPreset=2 + limiter ON preserved across stop and resume */
    make_steady(&d, 2U, 0U);
    for (int n = 0; n < 4096; n++) {
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 1000.0 * (double)n / 48000.0) * 12000.0);
        caihong_dsp_process_frame(&d, s, -s, slots);
    }
    CHECK_EQ_I64(d.activeEq, 2U, "Eq=2 active before stop");
    caihong_dsp_stop_stream(&d);
    CHECK_EQ_I64(d.activeEq, 2U, "stop preserves activeEq=2");
    CHECK_EQ_I64(d.targetEq, 2U, "stop preserves targetEq=2");
    prevEnv = d.envQ15;
    for (uint32_t n = 0; n < CAIHONG_DSP_STOP_FRAMES; n++) {
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 1000.0 * (double)(4096 + (int)n) / 48000.0) * 12000.0);
        caihong_dsp_process_frame(&d, s, -s, slots);
        CHECK_TRUE(d.envQ15 <= prevEnv, "Eq=2 stop envelope non-increasing");
        prevEnv = d.envQ15;
    }
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_STOPPED, "Eq=2 stop reaches STOPPED");
    CHECK_EQ_I64(d.envQ15, 0, "Eq=2 stop env 0");
    CHECK_EQ_I64(d.activeEq, 2U, "Eq=2 preserved after stop");
    CHECK_EQ_I64(d.limiterOn, 1U, "limiter preserved after Eq=2 stop");
    caihong_dsp_start_stream(&d, d.targetEq, d.activeSwap);
    CHECK_EQ_I64(d.activeEq, 2U, "resume keeps Eq=2 active");
    int32_t peakResume = 0;
    for (int n = 0; n < 2048; n++) {
        int32_t s = (int32_t)lrint(sin(2.0 * kPi * 1000.0 * (double)n / 48000.0) * 12000.0);
        caihong_dsp_process_frame(&d, s, -s, slots);
        int32_t s0 = unpack_slot(slots[0]);
        if (abs_i32(s0) > peakResume) peakResume = abs_i32(s0);
    }
    CHECK_TRUE(peakResume > 6000, "resume with Eq=2 produces live audio");
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_IDLE, "Eq=2 resume completes");

    /* C: stop during active fade-in starts ramp from current envelope (no jump) */
    caihong_dsp_reset(&d);
    caihong_dsp_start_stream(&d, 0U, 0U);
    int32_t last0 = 0;
    for (int n = 0; n < 100; n++) {
        caihong_dsp_process_frame(&d, 32767, 32767, slots);
        last0 = unpack_slot(slots[0]);
    }
    int32_t envMid = d.envQ15;
    CHECK_TRUE(envMid > 0 && envMid < CAIHONG_DSP_Q15_ONE, "mid-ramp envelope partial");
    caihong_dsp_stop_stream(&d);
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_FADE_OUT_STOP, "mid-fade stop enters FADE_OUT_STOP");
    CHECK_EQ_I64(d.fadeFromQ15, envMid, "mid-fade stop starts from current envelope");
    int32_t maxMid = 0;
    for (uint32_t n = 0; n < CAIHONG_DSP_STOP_FRAMES; n++) {
        caihong_dsp_process_frame(&d, 32767, 32767, slots);
        int32_t s0 = unpack_slot(slots[0]);
        int32_t dd = abs_i32(s0 - last0);
        if (dd > maxMid) maxMid = dd;
        last0 = s0;
    }
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_STOPPED, "mid-fade stop completes");
    CHECK_EQ_I64(d.envQ15, 0, "mid-fade stop ends 0");
    CHECK_TRUE(maxMid <= 500, "mid-fade stop max delta bounded");
    CHECK_EQ_I64(last0, 0, "mid-fade stop final sample zero");

    /* D: full-scale limiter-active stop ramp has no wraparound/overshoot */
    make_steady(&d, 0U, 0U);
    for (int n = 0; n < 32; n++) caihong_dsp_process_frame(&d, 32767, -32768, slots);
    last0 = unpack_slot(slots[0]);
    CHECK_EQ_I64(last0, 28671, "steady limited full-scale L 28671 (linked -32768 R)");
    caihong_dsp_stop_stream(&d);
    int32_t maxFull = 0;
    for (uint32_t n = 0; n < CAIHONG_DSP_STOP_FRAMES; n++) {
        caihong_dsp_process_frame(&d, 32767, -32768, slots);
        int32_t s0 = unpack_slot(slots[0]);
        int32_t s1 = unpack_slot(slots[1]);
        CHECK_TRUE(s0 >= 0 && s0 <= 32767 && s1 <= 0 && s1 >= -32768, "full-scale stop bounded");
        int32_t dd = abs_i32(s0 - last0);
        if (dd > maxFull) maxFull = dd;
        last0 = s0;
    }
    CHECK_EQ_I64(d.phase, CAIHONG_DSP_PHASE_STOPPED, "full-scale stop completes");
    CHECK_TRUE(maxFull <= 200, "full-scale stop max delta bounded <= 200");
    CHECK_TRUE(abs_i32(last0) <= 64, "full-scale stop final sample near zero");
    CHECK_EQ_I64(d.limiterOn, 1U, "limiter stays enabled after stop");
}

int main(void) {
    printf("=== CaihongAudioDsp host ASan+UBSan unit tests ===\n");
    test_bit_exact_passthrough_and_swap_mapping();
    test_stream_start_fade_in();
    test_swap_flip_zero_pop();
    test_eq_switch_zero_pop_all_pairs();
    test_soft_limiter_q15();
    test_stability_all_modes_48000();
    test_peak_limiter_transparency_and_bypass();
    test_peak_limiter_soft_knee_and_overflow();
    test_peak_limiter_eq_boost_protection();
    test_mic_dc_blocker_hpf();
    test_stop_fade_out_and_resume();

    printf("=== Result: %d checks, %d failure(s) ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}