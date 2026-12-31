/*
 * test_ae_awb_host.c - Host ASan+UBSan unit test for QcomCamera v5.1.0.0
 * pure-integer AE (50 Hz anti-banding) + temporally smoothed Grey-World AWB.
 *
 * Build & run:
 *   clang -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
 *     -fno-sanitize-recover=all -Idrivers/QcomCamera/src \
 *     drivers/QcomCamera/tests/test_ae_awb_host.c -o /tmp/test_ae_awb_host
 *   /tmp/test_ae_awb_host
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../src/cam_ae_awb.h"
#include "../src/camss_raw10_debayer.h"

static int g_checks = 0;
static int g_fails = 0;

#define CHECK(cond, fmt, ...) do { \
    g_checks++; \
    if (!(cond)) { \
        g_fails++; \
        fprintf(stderr, "FAIL %s:%d: " fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__); \
    } \
} while (0)

static void set_px_msb(uint8_t *row, uint32_t x, uint32_t msb)
{
    const uint32_t grp = x >> 2;
    const uint32_t idx = x & 3U;
    row[grp * 5U + idx] = (uint8_t)msb;
}

static uint32_t lin_to_msb(int lin)
{
    int msb = lin + 16;
    if (msb < 0) msb = 0;
    if (msb > 255) msb = 255;
    return (uint32_t)msb;
}

/* Fill uniform flat R/G/B linear post-black values (0..239) into packed RAW10. */
static void fill_flat_raw(uint8_t *raw, uint32_t w, uint32_t h, uint32_t stride,
                          CAM_BAYER_FMT fmt, int r_lin, int g_lin, int b_lin)
{
    const uint32_t r_msb = lin_to_msb(r_lin);
    const uint32_t g_msb = lin_to_msb(g_lin);
    const uint32_t b_msb = lin_to_msb(b_lin);
    memset(raw, 0, (size_t)stride * h);
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t)y * stride;
        for (uint32_t x = 0; x < w; x++) {
            const int odd_y = (int)(y & 1U);
            const int odd_x = (int)(x & 1U);
            uint32_t msb;
            if (fmt == CAM_BAYER_GRBG) {
                if (!odd_y && !odd_x) msb = g_msb;
                else if (!odd_y && odd_x) msb = r_msb;
                else if (odd_y && !odd_x) msb = b_msb;
                else msb = g_msb;
            } else { /* BGGR */
                if (!odd_y && !odd_x) msb = b_msb;
                else if (!odd_y && odd_x) msb = g_msb;
                else if (odd_y && !odd_x) msb = g_msb;
                else msb = r_msb;
            }
            set_px_msb(row, x, msb);
        }
    }
}

/* Fill concentric-ish zones: center 1/3 bright, mid ring medium, edges dark. */
static void fill_zone_raw(uint8_t *raw, uint32_t w, uint32_t h, uint32_t stride,
                          CAM_BAYER_FMT fmt, int center_lin, int edge_lin)
{
    (void)fmt;
    memset(raw, 0, (size_t)stride * h);
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t)y * stride;
        for (uint32_t x = 0; x < w; x++) {
            const int in_center = (x >= w / 3U && x < (w * 2U) / 3U &&
                                   y >= h / 3U && y < (h * 2U) / 3U);
            const int lin = in_center ? center_lin : edge_lin;
            const uint32_t msb = lin_to_msb(lin);
            set_px_msb(row, x, msb);
        }
    }
}

static void test_stats_and_center_weight(void)
{
    /* Realistic rear stride 2400 for 1920 wide: only 4 rows tall, padded stride. */
    const uint32_t w = 1920U, h = 4U, stride = 2400U;
    uint8_t *raw = (uint8_t *)calloc((size_t)stride * h, 1U);
    CHECK(raw != NULL, "alloc");
    if (!raw) return;

    fill_flat_raw(raw, w, h, stride, CAM_BAYER_BGGR, 60, 49, 40);
    CAM_AE_STATS st;
    cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_BGGR, &st);
    CHECK(st.samples == 32U * 18U, "samples=%u", st.samples);
    CHECK(st.weight_sum > 0U, "weight_sum=%u", st.weight_sum);
    CHECK(st.r_avg >= 58U && st.r_avg <= 62U, "r_avg=%u", st.r_avg);
    CHECK(st.g_avg >= 47U && st.g_avg <= 51U, "g_avg=%u", st.g_avg);
    CHECK(st.b_avg >= 38U && st.b_avg <= 42U, "b_avg=%u", st.b_avg);
    const uint32_t exp_lin = (77U * 60U + 150U * 49U + 29U * 40U) >> 8;
    CHECK(st.lin_avg + 1U >= exp_lin && st.lin_avg <= exp_lin + 1U,
          "lin_avg=%u exp=%u", st.lin_avg, exp_lin);
    CHECK(st.luma_avg <= 255U && st.luma_avg >= g_CamGammaLut[exp_lin],
          "luma_avg=%u", st.luma_avg);

    /* GRBG channel order check */
    fill_flat_raw(raw, w, h, stride, CAM_BAYER_GRBG, 80, 50, 30);
    cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_GRBG, &st);
    CHECK(st.r_avg >= 78U && st.r_avg <= 82U, "grbg r_avg=%u", st.r_avg);
    CHECK(st.g_avg >= 48U && st.g_avg <= 52U, "grbg g_avg=%u", st.g_avg);
    CHECK(st.b_avg >= 28U && st.b_avg <= 32U, "grbg b_avg=%u", st.b_avg);

    /* Center weighting: small 96x54 frame, center bright (200), edges dark (10). */
    const uint32_t sw = 96U, sh = 54U, sstride = (sw / 4U) * 5U;
    uint8_t *small = (uint8_t *)calloc((size_t)sstride * sh, 1U);
    CHECK(small != NULL, "alloc small");
    if (small) {
        fill_zone_raw(small, sw, sh, sstride, CAM_BAYER_BGGR, 200, 10);
        cam_ae_stats_compute(small, sw, sh, sstride, CAM_BAYER_BGGR, &st);
        /* Unweighted average would be ~32 (1/9 center); center-weighted should be
         * significantly higher (>48). */
        CHECK(st.lin_avg > 48U && st.lin_avg < 100U, "center-weighted lin_avg=%u", st.lin_avg);
        free(small);
    }

    /* Invalid parameters must safely zero stats (no ASan/UBSan issue). */
    st.weight_sum = 123U;
    cam_ae_stats_compute(NULL, w, h, stride, CAM_BAYER_BGGR, &st);
    CHECK(st.weight_sum == 0U && st.samples == 0U, "null stats not cleared");
    st.weight_sum = 123U;
    cam_ae_stats_compute(raw, 1922U, 4U, stride, CAM_BAYER_BGGR, &st);
    CHECK(st.weight_sum == 0U, "odd width not rejected");
    st.weight_sum = 123U;
    cam_ae_stats_compute(raw, w, h, 100U, CAM_BAYER_BGGR, &st);
    CHECK(st.weight_sum == 0U, "short stride not rejected");
    cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_BGGR, NULL);
    free(raw);
}

static void test_50hz_quantization(void)
{
    CAM_AE_AWB_STATE st;
    cam_ae_awb_init(&st, 1);
    CHECK(st.exp_lines == 2400U && st.gain_x64 == 256U, "rear init mismatch");
    CHECK(st.cfg.lines_per_10ms == 960U && st.cfg.max_exp_lines == 3000U, "rear cfg");

    uint32_t exp = 0U, gain = 0U;
    /* 15 ms equivalent @1x -> 10 ms (960 lines) @ 1.5x (96) */
    cam_ae_split_exposure(&st.cfg, 960U * 64U * 3U / 2U, &exp, &gain);
    CHECK(exp == 960U && gain == 96U, "15ms split exp=%u gain=%u", exp, gain);
    CHECK(exp % 960U == 0U, "banded exp not multiple");

    /* 20 ms @ 80 Q6 gain (1.25x) -> stays in the 20 ms band (1920 lines), gain=80 */
    cam_ae_split_exposure(&st.cfg, 1920U * 80U, &exp, &gain);
    CHECK(exp == 1920U && gain == 80U, "20ms split exp=%u gain=%u", exp, gain);
    CHECK(exp % 960U == 0U, "banded 20ms exp not multiple");

    /* 30 ms @ 4x -> 2880 (30 ms) @ 4x (256), capped below max 3000 */
    cam_ae_split_exposure(&st.cfg, 2880U * 256U, &exp, &gain);
    CHECK(exp == 2880U && gain == 256U, "30ms split exp=%u gain=%u", exp, gain);
    CHECK(exp % 960U == 0U, "banded 30ms exp not multiple");

    /* Very bright: g_total below 10 ms @1x -> fine line control, gain=1x */
    cam_ae_split_exposure(&st.cfg, 480U * 64U, &exp, &gain);
    CHECK(gain == 64U && exp == 480U, "fine bright exp=%u gain=%u", exp, gain);
    CHECK(exp < 960U && exp % 960U != 0U, "fine mode should not snap to 10 ms");

    /* Front config: 1000 lines/10ms, max 2200 -> max multiple 2000 (20 ms) */
    CAM_AE_AWB_STATE fst;
    cam_ae_awb_init(&fst, 0);
    CHECK(fst.exp_lines == 2000U && fst.gain_x64 == 256U, "front init mismatch");
    CHECK(fst.cfg.lines_per_10ms == 1000U && fst.cfg.max_exp_lines == 2200U, "front cfg");
    cam_ae_split_exposure(&fst.cfg, 1000U * 64U * 2U, &exp, &gain);
    CHECK(exp == 2000U && gain == 64U, "front 20ms exp=%u gain=%u", exp, gain);

    /* Fine continuous mode (anti_banding=0): exposure lengthens first, gain stays 1x */
    CAM_AE_CONFIG fine = st.cfg;
    fine.anti_banding = 0U;
    cam_ae_split_exposure(&fine, 2344U * 64U, &exp, &gain);
    CHECK(gain == 64U && exp == 2344U, "fine continuous exp=%u gain=%u", exp, gain);

    /* Exhaustive-ish invariants across the full equivalent exposure range */
    const uint32_t max_total = st.cfg.max_exp_lines * st.cfg.max_gain_x64;
    for (uint32_t g = 0U; g <= max_total; g += 997U) {
        cam_ae_split_exposure(&st.cfg, g, &exp, &gain);
        CHECK(exp >= st.cfg.min_exp_lines && exp <= st.cfg.max_exp_lines,
              "g=%u exp out of range %u", g, exp);
        CHECK(gain >= CAM_AE_GAIN_MIN_X64 && gain <= CAM_AE_GAIN_MAX_X64,
              "g=%u gain out of range %u", g, gain);
        if (exp > st.cfg.lines_per_10ms) {
            CHECK(exp % st.cfg.lines_per_10ms == 0U,
                  "g=%u exp=%u not 10ms multiple", g, exp);
        }
    }
}

/* Simulate closed-loop AE frames on a small 64x36 flat scene. */
static void simulate_ae_frames(CAM_AE_AWB_STATE *st, int is_rear, int r_lin, int g_lin, int b_lin,
                               uint32_t frames, uint32_t *out_luma, uint32_t *out_applies)
{
    const uint32_t w = 64U, h = 36U, stride = (w / 4U) * 5U;
    uint8_t *raw = (uint8_t *)calloc((size_t)stride * h, 1U);
    if (!raw) { g_fails++; return; }
    uint32_t applies = 0U;
    uint32_t luma = 0U;
    const uint32_t init_exp = is_rear ? CAM_AE_REAR_INIT_LINES : CAM_AE_FRONT_INIT_LINES;
    for (uint32_t f = 0; f < frames; f++) {
        const uint32_t rl = is_rear ? r_lin : (uint32_t)r_lin;
        /* scale color multiplicities identically to green reference */
        uint64_t g = (uint64_t)st->exp_lines * (uint64_t)st->gain_x64;
        uint64_t init_g = (uint64_t)init_exp * 256ULL;
        int cur_r = (int)(((uint64_t)rl * g + init_g / 2ULL) / init_g);
        int cur_g = (int)(((uint64_t)g_lin * g + init_g / 2ULL) / init_g);
        int cur_b = (int)(((uint64_t)b_lin * g + init_g / 2ULL) / init_g);
        if (cur_r > 239) cur_r = 239;
        if (cur_g > 239) cur_g = 239;
        if (cur_b > 239) cur_b = 239;
        fill_flat_raw(raw, w, h, stride, CAM_BAYER_BGGR, cur_r, cur_g, cur_b);
        CAM_AE_STATS stats;
        cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_BGGR, &stats);
        uint32_t ne = st->exp_lines, ng = st->gain_x64;
        applies += (uint32_t)cam_ae_awb_update(st, &stats, &ne, &ng);
        luma = stats.luma_avg;
    }
    free(raw);
    if (out_luma) *out_luma = luma;
    if (out_applies) *out_applies = applies;
}

static void check_deadband_locked(uint32_t luma, uint32_t target, uint32_t deadband, const char *name)
{
    CHECK(luma >= target - deadband && luma <= target + deadband,
          "%s final luma=%u outside deadband [%u..%u]", name, luma,
          target - deadband, target + deadband);
}

static void test_ae_convergence(void)
{
    /* 1. Already on target (initial 2400 lines * 4x, scene_ref 49) -> deadband lock,
     *    zero CCI writes across 30 frames (no brightness hunting). */
    CAM_AE_AWB_STATE st;
    cam_ae_awb_init(&st, 1);
    uint32_t luma = 0U, applies = 0U;
    simulate_ae_frames(&st, 1, 49, 49, 49, 30U, &luma, &applies);
    check_deadband_locked(luma, CAM_AE_TARGET_LUMA, CAM_AE_DEADBAND, "matched");
    CHECK(st.locked == 1U, "matched not locked");
    CHECK(applies == 0U && st.apply_count == 0U, "matched applies=%u count=%u", applies, st.apply_count);
    CHECK(st.exp_lines == 2400U && st.gain_x64 == 256U, "matched state changed");

    /* 2. Dark indoor scene: converges to 30 ms (2880 lines) + higher analog gain */
    cam_ae_awb_init(&st, 1);
    simulate_ae_frames(&st, 1, 12, 12, 12, 60U, &luma, &applies);
    check_deadband_locked(luma, CAM_AE_TARGET_LUMA, CAM_AE_DEADBAND, "dark");
    CHECK(st.locked == 1U, "dark not locked (luma=%u exp=%u gain=%u)", luma, st.exp_lines, st.gain_x64);
    CHECK(st.exp_lines == 2880U && st.exp_lines % 960U == 0U, "dark exp=%u", st.exp_lines);
    CHECK(st.gain_x64 > 256U && st.gain_x64 <= CAM_AE_GAIN_MAX_X64, "dark gain=%u", st.gain_x64);
    CHECK(applies > 0U && st.apply_count == applies, "dark applies");
    /* Stability: 40 more frames must not apply any changes */
    uint32_t prev_applies = st.apply_count;
    simulate_ae_frames(&st, 1, 12, 12, 12, 40U, &luma, &applies);
    CHECK(applies == 0U && st.apply_count == prev_applies,
          "dark hunting applies=%u total=%u", applies, st.apply_count);
    check_deadband_locked(luma, CAM_AE_TARGET_LUMA, CAM_AE_DEADBAND, "dark-stable");

    /* 3. Bright indoor 50 Hz scene: exposure snaps to 10 ms multiple (20 ms = 1920) */
    cam_ae_awb_init(&st, 1);
    simulate_ae_frames(&st, 1, 196, 196, 196, 60U, &luma, &applies);
    check_deadband_locked(luma, CAM_AE_TARGET_LUMA, CAM_AE_DEADBAND, "bright-indoor");
    CHECK(st.locked == 1U, "bright-indoor not locked");
    CHECK(st.exp_lines % 960U == 0U && st.exp_lines >= 960U && st.exp_lines <= 2880U,
          "bright-indoor exp=%u", st.exp_lines);
    CHECK(st.gain_x64 >= 64U && st.gain_x64 <= 1024U, "bright-indoor gain=%u", st.gain_x64);

    /* 4. Very bright outdoor: exposure falls below 10 ms into fine line control @1x */
    cam_ae_awb_init(&st, 1);
    simulate_ae_frames(&st, 1, 700, 700, 700, 90U, &luma, &applies);
    check_deadband_locked(luma, CAM_AE_TARGET_LUMA, CAM_AE_DEADBAND, "very-bright");
    CHECK(st.locked == 1U, "very-bright not locked");
    CHECK(st.gain_x64 == CAM_AE_GAIN_MIN_X64, "very-bright gain=%u", st.gain_x64);
    CHECK(st.exp_lines < 960U && st.exp_lines >= 16U, "very-bright exp=%u", st.exp_lines);

    /* 5. Ultra bright: clamps at min exposure (16 lines) + 1x gain */
    cam_ae_awb_init(&st, 1);
    simulate_ae_frames(&st, 1, 10000, 10000, 10000, 120U, &luma, &applies);
    CHECK(st.gain_x64 == CAM_AE_GAIN_MIN_X64, "ultra-bright gain=%u", st.gain_x64);
    CHECK(st.exp_lines >= 16U && st.exp_lines <= 120U, "ultra-bright exp=%u", st.exp_lines);

    /* 6. Ultra dark: clamps at max banded exposure (2880) + 16x gain */
    cam_ae_awb_init(&st, 1);
    simulate_ae_frames(&st, 1, 2, 2, 2, 120U, &luma, &applies);
    CHECK(st.exp_lines == 2880U, "ultra-dark exp=%u", st.exp_lines);
    CHECK(st.gain_x64 == CAM_AE_GAIN_MAX_X64, "ultra-dark gain=%u", st.gain_x64);
    CHECK(st.gain_x64 >= 64U && st.gain_x64 <= 1024U, "ultra-dark gain bounds");

    /* 7. Front SC820CS: 1000 lines/10ms, max 2000 banded, converges in deadband */
    cam_ae_awb_init(&st, 0);
    simulate_ae_frames(&st, 0, 196, 196, 196, 60U, &luma, &applies);
    check_deadband_locked(luma, CAM_AE_TARGET_LUMA, CAM_AE_DEADBAND, "front-bright");
    CHECK(st.locked == 1U, "front-bright not locked");
    CHECK(st.exp_lines % 1000U == 0U && st.exp_lines >= 1000U && st.exp_lines <= 2000U,
          "front-bright exp=%u", st.exp_lines);
}

static void test_awb_convergence(void)
{
    const uint32_t w = 64U, h = 36U, stride = (w / 4U) * 5U;
    uint8_t *raw = (uint8_t *)calloc((size_t)stride * h, 1U);
    CHECK(raw != NULL, "alloc awb");
    if (!raw) return;

    /* Warm/red cast: R=70, G=49, B=35 -> target gains R~179, B~358 */
    CAM_AE_AWB_STATE st;
    cam_ae_awb_init(&st, 1);
    CAM_AE_STATS stats;
    fill_flat_raw(raw, w, h, stride, CAM_BAYER_BGGR, 70, 49, 35);
    cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_BGGR, &stats);
    CHECK(stats.r_avg >= 68U && stats.r_avg <= 72U, "cast r=%u", stats.r_avg);
    for (uint32_t i = 0; i < 80U; i++) {
        fill_flat_raw(raw, w, h, stride, CAM_BAYER_BGGR, 70, 49, 35);
        cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_BGGR, &stats);
        uint32_t ne = st.exp_lines, ng = st.gain_x64;
        cam_ae_awb_update(&st, &stats, &ne, &ng);
    }
    const int exp_r = (49 << 8) / 70; /* 179 */
    const int exp_b = (49 << 8) / 35; /* 358 */
    CHECK(st.r_gain_q8 >= CAM_AWB_GAIN_MIN_Q8 && st.r_gain_q8 <= CAM_AWB_GAIN_MAX_Q8,
          "awb r bounds=%u", st.r_gain_q8);
    CHECK(st.b_gain_q8 >= CAM_AWB_GAIN_MIN_Q8 && st.b_gain_q8 <= CAM_AWB_GAIN_MAX_Q8,
          "awb b bounds=%u", st.b_gain_q8);
    CHECK(abs((int)st.r_gain_q8 - exp_r) <= 8, "awb r=%u exp=%d", st.r_gain_q8, exp_r);
    CHECK(abs((int)st.b_gain_q8 - exp_b) <= 8, "awb b=%u exp=%d", st.b_gain_q8, exp_b);
    /* Effective channel balance after gains */
    const int eff_r = (int)(((uint32_t)70 * st.r_gain_q8 + 128U) >> 8);
    const int eff_b = (int)(((uint32_t)35 * st.b_gain_q8 + 128U) >> 8);
    CHECK(abs(eff_r - 49) <= 3, "awb eff_r=%d", eff_r);
    CHECK(abs(eff_b - 49) <= 3, "awb eff_b=%d", eff_b);

    /* Extreme red cast: clamps at 0.65x R and 1.85x B */
    cam_ae_awb_init(&st, 1);
    for (uint32_t i = 0; i < 120U; i++) {
        fill_flat_raw(raw, w, h, stride, CAM_BAYER_BGGR, 239, 49, 10);
        cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_BGGR, &stats);
        uint32_t ne = st.exp_lines, ng = st.gain_x64;
        cam_ae_awb_update(&st, &stats, &ne, &ng);
    }
    CHECK(st.r_gain_q8 == CAM_AWB_GAIN_MIN_Q8, "extreme r clamp=%u", st.r_gain_q8);
    CHECK(st.b_gain_q8 == CAM_AWB_GAIN_MAX_Q8, "extreme b clamp=%u", st.b_gain_q8);

    /* Green cast: R=B=30, G=49 -> both gains rise to neutralize green */
    cam_ae_awb_init(&st, 1);
    for (uint32_t i = 0; i < 80U; i++) {
        fill_flat_raw(raw, w, h, stride, CAM_BAYER_BGGR, 30, 49, 30);
        cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_BGGR, &stats);
        uint32_t ne = st.exp_lines, ng = st.gain_x64;
        cam_ae_awb_update(&st, &stats, &ne, &ng);
    }
    const int exp_g = (49 << 8) / 30; /* 418 */
    CHECK(abs((int)st.r_gain_q8 - exp_g) <= 8, "green cast r=%u exp=%d", st.r_gain_q8, exp_g);
    CHECK(abs((int)st.b_gain_q8 - exp_g) <= 8, "green cast b=%u exp=%d", st.b_gain_q8, exp_g);

    /* Black frame must keep gains unchanged and avoid divide-by-zero */
    cam_ae_awb_init(&st, 1);
    fill_flat_raw(raw, w, h, stride, CAM_BAYER_BGGR, -20, -20, -20);
    cam_ae_stats_compute(raw, w, h, stride, CAM_BAYER_BGGR, &stats);
    uint32_t ne = st.exp_lines, ng = st.gain_x64;
    cam_ae_awb_update(&st, &stats, &ne, &ng);
    CHECK(st.r_gain_q8 == 256U && st.b_gain_q8 == 256U, "black frame changed WB");
    free(raw);
}

static void test_debayer_wb_end_to_end(void)
{
    const uint32_t rw = 320U, rh = 180U, rstride = (rw / 4U) * 5U;
    const uint32_t dw = 160U, dh = 90U;
    uint8_t *raw = (uint8_t *)calloc((size_t)rstride * rh, 1U);
    uint8_t *nv12 = (uint8_t *)calloc((size_t)dw * dh * 3U / 2U, 1U);
    CHECK(raw && nv12, "alloc debayer");
    if (!raw || !nv12) { free(raw); free(nv12); return; }

    /* Warm cast scene R=70 G=49 B=35; use converged WB gains from stats */
    fill_flat_raw(raw, rw, rh, rstride, CAM_BAYER_BGGR, 70, 49, 35);
    CAM_AE_STATS stats;
    cam_ae_stats_compute(raw, rw, rh, rstride, CAM_BAYER_BGGR, &stats);
    const uint32_t rg = cam_ae_clamp_u32((stats.g_avg << 8) / stats.r_avg,
                                         CAM_AWB_GAIN_MIN_Q8, CAM_AWB_GAIN_MAX_Q8);
    const uint32_t bg = cam_ae_clamp_u32((stats.g_avg << 8) / stats.b_avg,
                                         CAM_AWB_GAIN_MIN_Q8, CAM_AWB_GAIN_MAX_Q8);

    cam_debayer_raw10_to_nv12_wb(raw, rw, rh, rstride, CAM_BAYER_BGGR, 0,
                                 rg, bg, nv12, dw, dh);
    /* Check interior pixels Y ~120, U/V ~128 neutral */
    uint32_t sy = 0U, su = 0U, sv = 0U, n = 0U;
    const uint8_t *uv = nv12 + (size_t)dw * dh;
    for (uint32_t y = dh / 4U; y < dh * 3U / 4U; y += 2U) {
        for (uint32_t x = dw / 4U; x < dw * 3U / 4U; x += 2U) {
            sy += nv12[(size_t)y * dw + x];
            su += uv[(size_t)(y >> 1) * dw + x];
            sv += uv[(size_t)(y >> 1) * dw + x + 1U];
            n++;
        }
    }
    CHECK(n > 0U, "sample count");
    const int ay = (int)(sy / n), au = (int)(su / n), av = (int)(sv / n);
    CHECK(abs(ay - 120) <= 3, "debayer WB Y=%d", ay);
    CHECK(abs(au - 128) <= 3, "debayer WB U=%d", au);
    CHECK(abs(av - 128) <= 3, "debayer WB V=%d", av);

    /* Without WB correction the same frame must have a strong color cast */
    cam_debayer_raw10_to_nv12_wb(raw, rw, rh, rstride, CAM_BAYER_BGGR, 0,
                                 256U, 256U, nv12, dw, dh);
    su = 0U; sv = 0U; n = 0U;
    for (uint32_t y = dh / 4U; y < dh * 3U / 4U; y += 2U) {
        for (uint32_t x = dw / 4U; x < dw * 3U / 4U; x += 2U) {
            su += uv[(size_t)(y >> 1) * dw + x];
            sv += uv[(size_t)(y >> 1) * dw + x + 1U];
            n++;
        }
    }
    CHECK(abs((int)(sv / n) - 128) >= 10, "no-WB should show cast V=%d", (int)(sv / n));

    /* GRBG conversion order: flat neutral color yields neutral chroma */
    fill_flat_raw(raw, rw, rh, rstride, CAM_BAYER_GRBG, 49, 49, 49);
    cam_debayer_raw10_to_nv12(raw, rw, rh, rstride, CAM_BAYER_GRBG, 0, nv12, dw, dh);
    su = 0U; sv = 0U; n = 0U;
    for (uint32_t y = dh / 4U; y < dh * 3U / 4U; y += 2U) {
        for (uint32_t x = dw / 4U; x < dw * 3U / 4U; x += 2U) {
            su += uv[(size_t)(y >> 1) * dw + x];
            sv += uv[(size_t)(y >> 1) * dw + x + 1U];
            n++;
        }
    }
    CHECK(abs((int)(su / n) - 128) <= 2 && abs((int)(sv / n) - 128) <= 2,
          "GRBG neutral U=%d V=%d", (int)(su / n), (int)(sv / n));

    free(raw);
    free(nv12);
}

static void test_register_encoding(void)
{
    /* Exposure 19-bit encoding round-trip for all legal line counts */
    for (uint32_t exp = 16U; exp <= 4095U; exp++) {
        uint8_t hi = 0U, mid = 0U, lo = 0U;
        cam_ae_encode_exposure(exp, &hi, &mid, &lo);
        uint32_t back = ((uint32_t)hi << 11) | ((uint32_t)mid << 3) | ((uint32_t)(lo >> 5));
        CHECK(back == exp, "exp encode roundtrip %u -> %u", exp, back);
        CHECK((lo & 0x1FU) == 0U, "exposure low bits must be zero");
        if (g_fails > 20) break;
    }
    /* Analog gain encoding matches v5.0.7.0 SmartSens mapping exactly */
    const struct { uint32_t gx64; uint8_t coarse; uint8_t fine_min; } cases[] = {
        { 1U,    0x00U, 0x80U },
        { 64U,   0x00U, 0x80U },  /* 1x */
        { 128U,  0x08U, 0x80U },  /* 2x */
        { 256U,  0x09U, 0x80U },  /* 4x */
        { 512U,  0x0BU, 0x80U },  /* 8x */
        { 1024U, 0x0FU, 0x80U },  /* 16x */
        { 4096U, 0x0FU, 0x80U },  /* clamped 16x */
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t c = 0U, f = 0U;
        cam_ae_encode_gain(cases[i].gx64, &c, &f);
        CHECK(c == cases[i].coarse, "gain %u coarse=%02x exp=%02x",
              cases[i].gx64, c, cases[i].coarse);
        CHECK(f >= cases[i].fine_min && f <= 0xFFU, "gain %u fine=%u", cases[i].gx64, f);
    }
}

static void test_deterministic_fuzz(void)
{
    /* xorshift PRNG: exercise stats/controller/split with arbitrary raw bytes
     * under ASan+UBSan to guarantee zero OOB/overflow/UB. */
    uint32_t seed = 0x12345678U;
    CAM_AE_AWB_STATE st;
    cam_ae_awb_init(&st, 1);
    for (uint32_t iter = 0; iter < 1500U; iter++) {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        const uint32_t w = 8U + ((seed & 0x1FU) * 4U); /* 8..132, multiple of 4 */
        const uint32_t h = 4U + ((seed >> 8) & 0x3FU) * 2U; /* 4..130, even */
        const uint32_t stride = (w / 4U) * 5U + ((seed >> 16) & 0x07U);
        const size_t bytes = (size_t)stride * h;
        uint8_t *raw = (uint8_t *)malloc(bytes);
        if (!raw) { g_fails++; break; }
        uint32_t s2 = seed ^ 0xA5A5A5A5U;
        for (size_t k = 0; k < bytes; k++) {
            s2 ^= s2 << 13; s2 ^= s2 >> 17; s2 ^= s2 << 5;
            raw[k] = (uint8_t)(s2 & 0xFFU);
        }
        CAM_AE_STATS stats;
        cam_ae_stats_compute(raw, w, h, stride, (iter & 1U) ? CAM_BAYER_BGGR : CAM_BAYER_GRBG, &stats);
        CHECK(stats.weight_sum > 0U, "fuzz weight_sum=0");
        CHECK(stats.luma_avg <= 255U && stats.lin_avg <= 239U &&
              stats.r_avg <= 239U && stats.g_avg <= 239U && stats.b_avg <= 239U,
              "fuzz stats range y=%u lin=%u rgb=%u/%u/%u", stats.luma_avg, stats.lin_avg,
              stats.r_avg, stats.g_avg, stats.b_avg);
        uint32_t ne = st.exp_lines, ng = st.gain_x64;
        (void)cam_ae_awb_update(&st, &stats, &ne, &ng);
        CHECK(st.exp_lines >= st.cfg.min_exp_lines && st.exp_lines <= st.cfg.max_exp_lines,
              "fuzz exp=%u", st.exp_lines);
        CHECK(st.gain_x64 >= 64U && st.gain_x64 <= 1024U, "fuzz gain=%u", st.gain_x64);
        CHECK(st.r_gain_q8 >= CAM_AWB_GAIN_MIN_Q8 && st.r_gain_q8 <= CAM_AWB_GAIN_MAX_Q8,
              "fuzz wb r=%u", st.r_gain_q8);
        CHECK(st.b_gain_q8 >= CAM_AWB_GAIN_MIN_Q8 && st.b_gain_q8 <= CAM_AWB_GAIN_MAX_Q8,
              "fuzz wb b=%u", st.b_gain_q8);
        if (st.exp_lines > st.cfg.lines_per_10ms) {
            CHECK(st.exp_lines % st.cfg.lines_per_10ms == 0U,
                  "fuzz exp=%u not 10ms multiple", st.exp_lines);
        }
        free(raw);
        if (g_fails > 20) break;
    }

    /* Null / zero-weight stats safety */
    cam_ae_awb_update(NULL, NULL, NULL, NULL);
    CAM_AE_STATS zero;
    memset(&zero, 0, sizeof(zero));
    uint32_t ne = st.exp_lines, ng = st.gain_x64;
    int ch = cam_ae_awb_update(&st, &zero, &ne, &ng);
    CHECK(ch == 0 && ne == st.exp_lines && ng == st.gain_x64, "zero stats changed state");
}

int main(void)
{
    test_stats_and_center_weight();
    test_50hz_quantization();
    test_ae_convergence();
    test_awb_convergence();
    test_debayer_wb_end_to_end();
    test_register_encoding();
    test_deterministic_fuzz();

    printf("test_ae_awb_host: %d checks, %d failures -> %s\n",
           g_checks, g_fails, g_fails == 0 ? "PASS" : "FAIL");
    return g_fails == 0 ? 0 : 1;
}