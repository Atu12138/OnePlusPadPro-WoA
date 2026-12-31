/*
 * cam_ae_awb.h - Pure-integer closed-loop Auto-Exposure (50 Hz anti-banding)
 * and temporally smoothed Grey-World Auto-White-Balance shared header for
 * QcomCamera v5.1.0.0 (SM8650 / OPD2404 SmartSens SC1320CS + SC820CS).
 *
 * Design:
 *   - Zero FP / zero WDK dependency: usable both in the freestanding ARM64
 *     Windows kernel driver and in host ASan+UBSan unit tests.
 *   - Center-weighted 32x18 stride-subsampled RAW10/Bayer frame statistics
 *     (<0.2 ms CPU): linear luma, gamma-LUT luma, and R/G/B averages.
 *   - AE target: balanced mid-tone luma ~120/255 with +/-12 deadband
 *     (g_CamGammaLut[49] == 120), damped exponential exposure smoothing
 *     (25% step toward ideal every 2 frames = 15 Hz).
 *   - 50 Hz anti-banding: when bright enough (>=10 ms), exposure lines are
 *     quantized to exact multiples of lines_per_10ms (10 ms / 20 ms / 30 ms)
 *     while sensor analog gain fills the continuous remainder; very bright
 *     scenes fall back smoothly to fine line control below 10 ms.
 *   - AWB: grey-world Q8 gains clamped to 0.65x..1.85x (166..474) with
 *     12.5%/frame temporal damping, applied during Bayer->NV12 conversion.
 */
#ifndef CAM_AE_AWB_H
#define CAM_AE_AWB_H

#include <stdint.h>
#include <stddef.h>

typedef enum _CAM_BAYER_FMT {
    CAM_BAYER_GRBG = 0, /* (0,0)=G (0,1)=R (1,0)=B (1,1)=G */
    CAM_BAYER_BGGR = 1, /* SmartSens SC1320CS/SC820CS: (0,0)=B (0,1)=G (1,0)=G (1,1)=R */
} CAM_BAYER_FMT;

/* sRGB-like gamma 2.2 LUT (identical to working PadCamera kGammaLut) */
static const uint8_t g_CamGammaLut[256] = {
      0,  21,  28,  34,  39,  43,  46,  50,  53,  56,  59,  61,  64,  66,  68,  70,
     72,  74,  76,  78,  80,  82,  84,  85,  87,  89,  90,  92,  93,  95,  96,  98,
     99, 100, 102, 103, 104, 106, 107, 108, 109, 111, 112, 113, 114, 115, 116, 118,
    119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134,
    135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 145, 146, 147, 148, 149,
    150, 151, 151, 152, 153, 154, 155, 156, 156, 157, 158, 159, 160, 160, 161, 162,
    163, 164, 164, 165, 166, 167, 167, 168, 169, 170, 170, 171, 172, 172, 173, 174,
    175, 175, 176, 177, 177, 178, 179, 179, 180, 181, 181, 182, 183, 183, 184, 185,
    185, 186, 187, 187, 188, 189, 189, 190, 191, 191, 192, 192, 193, 194, 194, 195,
    196, 196, 197, 197, 198, 199, 199, 200, 200, 201, 202, 202, 203, 203, 204, 205,
    205, 206, 206, 207, 207, 208, 209, 209, 210, 210, 211, 211, 212, 212, 213, 214,
    214, 215, 215, 216, 216, 217, 217, 218, 218, 219, 219, 220, 221, 221, 222, 222,
    223, 223, 224, 224, 225, 225, 226, 226, 227, 227, 228, 228, 229, 229, 230, 230,
    231, 231, 232, 232, 233, 233, 234, 234, 235, 235, 236, 236, 237, 237, 238, 238,
    239, 239, 240, 240, 241, 241, 242, 242, 243, 243, 244, 244, 245, 245, 245, 246,
    246, 247, 247, 248, 248, 249, 249, 250, 250, 251, 251, 252, 252, 253, 253, 255
};

/* ---- Pure integer helpers shared by stats, debayer, and AE/AWB ---- */
static inline uint8_t cam_clamp_u8(int32_t v) {
    return v < 0 ? 0U : (v > 255 ? 255U : (uint8_t)v);
}

static inline uint32_t cam_ae_clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* MSB byte of pixel x inside a packed MIPI RAW10 row (5 bytes per 4 pixels). */
static inline uint32_t cam_raw10_msb(const uint8_t *row, uint32_t x) {
    return row[(x >> 2) * 5U + (x & 3U)];
}

static inline int32_t cam_sub16(int32_t v) { return v > 16 ? v - 16 : 0; }

static inline int32_t cam_abs_i32(int32_t v) { return v < 0 ? -v : v; }

/* ---- AE / AWB tuning constants ---- */
#define CAM_AE_TARGET_LUMA          120U   /* balanced mid-tone luma /255 */
#define CAM_AE_TARGET_LIN           49U    /* g_CamGammaLut[49] == 120 */
#define CAM_AE_DEADBAND             12U    /* 108..132 luma deadband */
#define CAM_AE_GAIN_MIN_X64         64U    /* 1.0x minimum analog gain */
#define CAM_AE_GAIN_MAX_X64         1024U  /* 16.0x maximum analog gain */
#define CAM_AWB_UNITY_Q8            256U   /* 1.0x */
#define CAM_AWB_GAIN_MIN_Q8         166U   /* ~0.65x */
#define CAM_AWB_GAIN_MAX_Q8         474U   /* ~1.85x */

/* Sensor defaults: keep v5.0.7.0 hardware-proven static values as initial state. */
#define CAM_AE_REAR_INIT_LINES      2400U
#define CAM_AE_REAR_MAX_LINES       3000U  /* < VTS 3200 for SC1320CS 1920x1080 */
#define CAM_AE_REAR_MIN_LINES       16U
#define CAM_AE_REAR_LINES_PER_10MS  960U   /* ~10.4us/line at 30 fps VTS 3200 */
#define CAM_AE_FRONT_INIT_LINES     2000U
#define CAM_AE_FRONT_MAX_LINES      2200U  /* safe margin above proven 2000-line mode */
#define CAM_AE_FRONT_MIN_LINES      16U
#define CAM_AE_FRONT_LINES_PER_10MS 1000U  /* 10 ms half-period line count */

#define CAM_AE_STATS_COLS           32U
#define CAM_AE_STATS_ROWS           18U
#define CAM_AE_UPDATE_DIV           2U     /* AE update every 2 frames (15 Hz) */
#define CAM_AE_EXP_SMOOTH_DIV       4U     /* 25% exponential exposure step/update */
#define CAM_AWB_SMOOTH_DIV          8U     /* 12.5% WB gain step per frame */

typedef struct _CAM_AE_STATS {
    uint32_t luma_avg;    /* center-weighted gamma-LUT luma (0..255), target ~120 */
    uint32_t lin_avg;     /* center-weighted linear luma after black level (0..239) */
    uint32_t r_avg;       /* center-weighted R average after black level (0..239) */
    uint32_t g_avg;       /* center-weighted G average after black level (0..239) */
    uint32_t b_avg;       /* center-weighted B average after black level (0..239) */
    uint32_t samples;     /* sampled 2x2 quads (576 when valid) */
    uint32_t weight_sum;  /* total center weight (>0 when valid) */
} CAM_AE_STATS;

typedef struct _CAM_AE_CONFIG {
    uint32_t min_exp_lines;
    uint32_t max_exp_lines;
    uint32_t lines_per_10ms;  /* lines per 10 ms half-period (50 Hz anti-banding) */
    uint32_t min_gain_x64;
    uint32_t max_gain_x64;
    uint32_t target_luma;
    uint32_t target_lin;
    uint32_t deadband;
    uint32_t update_div;
    uint8_t  anti_banding;    /* 1 = 50 Hz 10 ms quantization, 0 = continuous fine */
} CAM_AE_CONFIG;

typedef struct _CAM_AE_AWB_STATE {
    CAM_AE_CONFIG cfg;
    uint32_t exp_lines;       /* active sensor exposure lines */
    uint32_t gain_x64;        /* active sensor analog gain (64 = 1.0x, 256 = 4.0x) */
    uint32_t r_gain_q8;       /* smoothed grey-world R gain (Q8, 256 = 1.0x) */
    uint32_t b_gain_q8;       /* smoothed grey-world B gain (Q8, 256 = 1.0x) */
    uint32_t luma_ema_q8;     /* temporally smoothed luma (Q8) */
    uint32_t frames_seen;
    uint32_t updates_done;
    uint32_t apply_count;
    uint8_t  locked;          /* 1 when luma EMA + instantaneous luma are in deadband */
    CAM_AE_STATS last_stats;
} CAM_AE_AWB_STATE;

/* ---- Subsampled 32x18 center-weighted RAW10/Bayer frame statistics ----
 * Center zones (relative to 32x18 grid): 4x weight in center ~1/3, 2x in mid,
 * 1x on edges. Pure integer, ~576 quads = 2304 byte reads (<0.2 ms CPU). */
static inline void cam_ae_stats_compute(const uint8_t *raw, uint32_t raw_w, uint32_t raw_h,
                                        uint32_t raw_stride, CAM_BAYER_FMT fmt,
                                        CAM_AE_STATS *out)
{
    if (!out) return;
    out->luma_avg = 0U;
    out->lin_avg = 0U;
    out->r_avg = 0U;
    out->g_avg = 0U;
    out->b_avg = 0U;
    out->samples = 0U;
    out->weight_sum = 0U;
    if (!raw || raw_w < 4U || raw_h < 4U || raw_w > 8192U || raw_h > 8192U ||
        (raw_w & 3U) || (raw_h & 1U) || raw_stride < (raw_w >> 2) * 5U) {
        return;
    }

    /* 4:3 sensor mode (Front SC820CS 3264x2448) -> center-crop 16:9 like debayer. */
    uint32_t src_y0 = 0U, crop_h = raw_h;
    if ((uint64_t)raw_w * 9ULL < (uint64_t)raw_h * 16ULL) {
        uint32_t ch = (raw_w * 9U / 16U) & ~1U;
        if (ch >= 4U && ch <= raw_h) {
            src_y0 = ((raw_h - ch) / 2U) & ~1U;
            crop_h = ch;
        }
    }

    uint32_t sw_r = 0U, sw_g = 0U, sw_b = 0U;
    uint32_t sw_ylin = 0U, sw_yg = 0U;
    uint32_t w_sum = 0U, n = 0U;

    for (uint32_t gy = 0; gy < CAM_AE_STATS_ROWS; gy++) {
        const uint32_t sy = (src_y0 + (gy * (crop_h - 2U)) / CAM_AE_STATS_ROWS) & ~1U;
        const uint8_t *p0 = raw + (size_t)sy * raw_stride;
        const uint8_t *p1 = p0 + raw_stride;
        const int32_t cy = cam_abs_i32((int32_t)(gy * 2U) - (int32_t)(CAM_AE_STATS_ROWS - 1U));
        for (uint32_t gx = 0; gx < CAM_AE_STATS_COLS; gx++) {
            const uint32_t sx = ((gx * (raw_w - 2U)) / CAM_AE_STATS_COLS) & ~1U;
            const int32_t a = (int32_t)cam_raw10_msb(p0, sx);
            const int32_t b = (int32_t)cam_raw10_msb(p0, sx + 1U);
            const int32_t c = (int32_t)cam_raw10_msb(p1, sx);
            const int32_t d = (int32_t)cam_raw10_msb(p1, sx + 1U);
            int32_t r, g, bl;
            if (fmt == CAM_BAYER_GRBG) {
                r = cam_sub16(b);
                g = cam_sub16((a + d) >> 1);
                bl = cam_sub16(c);
            } else {
                r = cam_sub16(d);
                g = cam_sub16((b + c) >> 1);
                bl = cam_sub16(a);
            }
            const uint32_t y_lin = (uint32_t)((77 * r + 150 * g + 29 * bl) >> 8);
            const uint32_t y_g = g_CamGammaLut[y_lin & 0xFFU];

            const int32_t cx = cam_abs_i32((int32_t)(gx * 2U) - (int32_t)(CAM_AE_STATS_COLS - 1U));
            uint32_t w = 1U;
            if (cx <= 10 && cy <= 5) w = 4U;
            else if (cx <= 21 && cy <= 11) w = 2U;

            sw_r += (uint32_t)r * w;
            sw_g += (uint32_t)g * w;
            sw_b += (uint32_t)bl * w;
            sw_ylin += y_lin * w;
            sw_yg += y_g * w;
            w_sum += w;
            n++;
        }
    }
    if (w_sum == 0U) return;

    out->r_avg = sw_r / w_sum;
    out->g_avg = sw_g / w_sum;
    out->b_avg = sw_b / w_sum;
    out->lin_avg = sw_ylin / w_sum;
    out->luma_avg = sw_yg / w_sum;
    out->samples = n;
    out->weight_sum = w_sum;
}

/* ---- Split equivalent total exposure (exp_lines * gain_x64) into sensor
 * exposure lines + analog gain, honoring 50 Hz 10 ms quantization. ---- */
static inline void cam_ae_split_exposure(const CAM_AE_CONFIG *cfg, uint32_t g_total,
                                         uint32_t *out_exp, uint32_t *out_gain)
{
    if (!cfg || !out_exp || !out_gain) return;
    uint32_t min_gain = cfg->min_gain_x64 ? cfg->min_gain_x64 : CAM_AE_GAIN_MIN_X64;
    uint32_t max_gain = (cfg->max_gain_x64 >= min_gain) ? cfg->max_gain_x64 : CAM_AE_GAIN_MAX_X64;
    uint32_t min_exp = cfg->min_exp_lines ? cfg->min_exp_lines : 1U;
    uint32_t max_exp = (cfg->max_exp_lines >= min_exp) ? cfg->max_exp_lines : min_exp;
    uint32_t exp_lines, gain_x64;

    if (cfg->anti_banding && cfg->lines_per_10ms >= min_exp) {
        const uint32_t step = cfg->lines_per_10ms;
        const uint64_t min_band_total = (uint64_t)step * (uint64_t)min_gain;
        const uint32_t max_mult = max_exp / step;
        if ((uint64_t)g_total < min_band_total || max_mult == 0U) {
            /* Very bright scene: smooth fine-line control below 10 ms at min gain. */
            gain_x64 = min_gain;
            exp_lines = (uint32_t)(((uint64_t)g_total + (gain_x64 / 2U)) / gain_x64);
            exp_lines = cam_ae_clamp_u32(exp_lines, min_exp, max_exp);
        } else {
            /* 50 Hz anti-banding: exposure is an exact multiple of 10 ms; analog
             * gain fills the continuous remainder within safe register bounds. */
            uint32_t mult = (uint32_t)((uint64_t)g_total / min_band_total);
            if (mult < 1U) mult = 1U;
            if (mult > max_mult) mult = max_mult;
            exp_lines = mult * step;
            gain_x64 = (uint32_t)(((uint64_t)g_total + (exp_lines / 2U)) / exp_lines);
            gain_x64 = cam_ae_clamp_u32(gain_x64, min_gain, max_gain);
        }
    } else {
        /* Continuous fine control: prefer minimum gain, lengthen exposure first. */
        const uint64_t max_exp_at_min_gain = (uint64_t)max_exp * (uint64_t)min_gain;
        if ((uint64_t)g_total <= max_exp_at_min_gain) {
            gain_x64 = min_gain;
            exp_lines = (uint32_t)(((uint64_t)g_total + (gain_x64 / 2U)) / gain_x64);
            exp_lines = cam_ae_clamp_u32(exp_lines, min_exp, max_exp);
        } else {
            exp_lines = max_exp;
            gain_x64 = (uint32_t)(((uint64_t)g_total + (exp_lines / 2U)) / exp_lines);
            gain_x64 = cam_ae_clamp_u32(gain_x64, min_gain, max_gain);
        }
    }
    *out_exp = exp_lines;
    *out_gain = gain_x64;
}

/* ---- SmartSens SC1320CS/SC820CS register encoding (exact v5.0.7.0 mapping) ---- */
static inline void cam_ae_encode_exposure(uint32_t exp_lines,
                                          uint8_t *b_hi, uint8_t *b_mid, uint8_t *b_lo)
{
    if (b_hi) *b_hi = (uint8_t)((exp_lines >> 11) & 0xFFU);
    if (b_mid) *b_mid = (uint8_t)((exp_lines >> 3) & 0xFFU);
    if (b_lo) *b_lo = (uint8_t)((exp_lines << 5) & 0xE0U);
}

static inline void cam_ae_encode_gain(uint32_t gain_x64, uint8_t *coarse, uint8_t *fine)
{
    uint32_t g10 = gain_x64 * 16U;
    if (g10 < 1024U) g10 = 1024U;
    if (g10 > 16384U) g10 = 16384U;
    uint8_t c = 0x00U;
    uint32_t div = 1024U;
    if (g10 >= 16384U)     { c = 0x0FU; div = 16384U; }
    else if (g10 >= 8192U) { c = 0x0BU; div = 8192U; }
    else if (g10 >= 4096U) { c = 0x09U; div = 4096U; }
    else if (g10 >= 2048U) { c = 0x08U; div = 2048U; }
    uint32_t f = (g10 << 7) / div;
    if (f < 0x80U) f = 0x80U;
    if (f > 0xFFU) f = 0xFFU;
    if (coarse) *coarse = c;
    if (fine) *fine = (uint8_t)f;
}

/* ---- Initialize closed-loop AE/AWB state for Rear SC1320CS or Front SC820CS ---- */
static inline void cam_ae_awb_init(CAM_AE_AWB_STATE *st, int is_rear)
{
    if (!st) return;
    st->cfg.min_exp_lines = is_rear ? CAM_AE_REAR_MIN_LINES : CAM_AE_FRONT_MIN_LINES;
    st->cfg.max_exp_lines = is_rear ? CAM_AE_REAR_MAX_LINES : CAM_AE_FRONT_MAX_LINES;
    st->cfg.lines_per_10ms = is_rear ? CAM_AE_REAR_LINES_PER_10MS : CAM_AE_FRONT_LINES_PER_10MS;
    st->cfg.min_gain_x64 = CAM_AE_GAIN_MIN_X64;
    st->cfg.max_gain_x64 = CAM_AE_GAIN_MAX_X64;
    st->cfg.target_luma = CAM_AE_TARGET_LUMA;
    st->cfg.target_lin = CAM_AE_TARGET_LIN;
    st->cfg.deadband = CAM_AE_DEADBAND;
    st->cfg.update_div = CAM_AE_UPDATE_DIV;
    st->cfg.anti_banding = 1U;

    st->exp_lines = is_rear ? CAM_AE_REAR_INIT_LINES : CAM_AE_FRONT_INIT_LINES;
    st->gain_x64 = 256U; /* 4.0x: preserves v5.0.7.0 hardware-proven initial exposure */
    st->r_gain_q8 = CAM_AWB_UNITY_Q8;
    st->b_gain_q8 = CAM_AWB_UNITY_Q8;
    st->luma_ema_q8 = CAM_AE_TARGET_LUMA << 8;
    st->frames_seen = 0U;
    st->updates_done = 0U;
    st->apply_count = 0U;
    st->locked = 0U;
    st->last_stats.luma_avg = 0U;
    st->last_stats.lin_avg = 0U;
    st->last_stats.r_avg = 0U;
    st->last_stats.g_avg = 0U;
    st->last_stats.b_avg = 0U;
    st->last_stats.samples = 0U;
    st->last_stats.weight_sum = 0U;
}

/* ---- Per-frame AE/AWB update. Returns 1 if sensor exposure/gain changed and
 * must be written via CCI; outputs always receive the latest exp/gain. ---- */
static inline int cam_ae_awb_update(CAM_AE_AWB_STATE *st, const CAM_AE_STATS *stats,
                                    uint32_t *out_exp_lines, uint32_t *out_gain_x64)
{
    if (!st) return 0;
    if (out_exp_lines) *out_exp_lines = st->exp_lines;
    if (out_gain_x64) *out_gain_x64 = st->gain_x64;
    if (!stats || stats->weight_sum == 0U || stats->samples == 0U) return 0;

    st->last_stats = *stats;
    st->frames_seen++;

    /* 1. Temporal luma EMA (Q8, alpha = 1/4 per frame) to reject sensor noise. */
    int32_t luma_now_q8 = (int32_t)(stats->luma_avg << 8);
    if (st->frames_seen == 1U) {
        st->luma_ema_q8 = (uint32_t)luma_now_q8;
    } else {
        int32_t delta = luma_now_q8 - (int32_t)st->luma_ema_q8;
        int32_t next = (int32_t)st->luma_ema_q8 + (delta / 4);
        if (next < 0) next = 0;
        if (next > (255 << 8)) next = 255 << 8;
        st->luma_ema_q8 = (uint32_t)next;
    }

    /* 2. Temporally damped grey-world AWB (Q8 gains, clamped 0.65x..1.85x). */
    if (stats->r_avg >= 4U && stats->g_avg >= 4U && stats->b_avg >= 4U) {
        uint32_t r_tgt = cam_ae_clamp_u32((stats->g_avg << 8) / stats->r_avg,
                                          CAM_AWB_GAIN_MIN_Q8, CAM_AWB_GAIN_MAX_Q8);
        uint32_t b_tgt = cam_ae_clamp_u32((stats->g_avg << 8) / stats->b_avg,
                                          CAM_AWB_GAIN_MIN_Q8, CAM_AWB_GAIN_MAX_Q8);
        int32_t dr = (int32_t)r_tgt - (int32_t)st->r_gain_q8;
        int32_t db = (int32_t)b_tgt - (int32_t)st->b_gain_q8;
        /* Ceiling-magnitude damping: 12.5% step per frame, reaches exact target/clamp
         * without truncation dead-zone or overshoot. */
        int32_t dr_step = (dr > 0) ? ((dr + (int32_t)(CAM_AWB_SMOOTH_DIV - 1U)) / (int32_t)CAM_AWB_SMOOTH_DIV)
                         : ((dr < 0) ? ((dr - (int32_t)(CAM_AWB_SMOOTH_DIV - 1U)) / (int32_t)CAM_AWB_SMOOTH_DIV) : 0);
        int32_t db_step = (db > 0) ? ((db + (int32_t)(CAM_AWB_SMOOTH_DIV - 1U)) / (int32_t)CAM_AWB_SMOOTH_DIV)
                         : ((db < 0) ? ((db - (int32_t)(CAM_AWB_SMOOTH_DIV - 1U)) / (int32_t)CAM_AWB_SMOOTH_DIV) : 0);
        int32_t rn = (int32_t)st->r_gain_q8 + dr_step;
        int32_t bn = (int32_t)st->b_gain_q8 + db_step;
        if (rn < (int32_t)CAM_AWB_GAIN_MIN_Q8) rn = (int32_t)CAM_AWB_GAIN_MIN_Q8;
        if (rn > (int32_t)CAM_AWB_GAIN_MAX_Q8) rn = (int32_t)CAM_AWB_GAIN_MAX_Q8;
        if (bn < (int32_t)CAM_AWB_GAIN_MIN_Q8) bn = (int32_t)CAM_AWB_GAIN_MIN_Q8;
        if (bn > (int32_t)CAM_AWB_GAIN_MAX_Q8) bn = (int32_t)CAM_AWB_GAIN_MAX_Q8;
        st->r_gain_q8 = (uint32_t)rn;
        st->b_gain_q8 = (uint32_t)bn;
    }

    /* 3. Exposure control runs every update_div frames (15 Hz at 30 fps). */
    uint32_t upd_div = st->cfg.update_div ? st->cfg.update_div : 1U;
    if (((st->frames_seen - 1U) % upd_div) != 0U) return 0;

    uint32_t target = st->cfg.target_luma;
    uint32_t deadband = st->cfg.deadband;
    uint32_t lo = (target > deadband) ? (target - deadband) : 0U;
    uint32_t hi = target + deadband;
    uint32_t y_ema = (st->luma_ema_q8 + 128U) >> 8;
    if (y_ema >= lo && y_ema <= hi &&
        stats->luma_avg + 4U >= lo && stats->luma_avg <= hi + 4U) {
        st->locked = 1U;
        return 0;
    }
    st->locked = 0U;

    uint32_t min_gain = st->cfg.min_gain_x64 ? st->cfg.min_gain_x64 : CAM_AE_GAIN_MIN_X64;
    uint32_t max_gain = (st->cfg.max_gain_x64 >= min_gain) ? st->cfg.max_gain_x64 : CAM_AE_GAIN_MAX_X64;
    uint32_t min_exp = st->cfg.min_exp_lines ? st->cfg.min_exp_lines : 1U;
    uint32_t max_exp = (st->cfg.max_exp_lines >= min_exp) ? st->cfg.max_exp_lines : min_exp;
    uint64_t g_min = (uint64_t)min_exp * (uint64_t)min_gain;
    uint64_t g_max = (uint64_t)max_exp * (uint64_t)max_gain;
    uint64_t g_cur = (uint64_t)st->exp_lines * (uint64_t)st->gain_x64;
    if (g_cur < g_min) g_cur = g_min;
    if (g_cur > g_max) g_cur = g_max;

    uint32_t lin_meas = stats->lin_avg;
    if (lin_meas < 1U) lin_meas = 1U;
    if (lin_meas > 235U) lin_meas = 235U;
    uint32_t target_lin = st->cfg.target_lin ? st->cfg.target_lin : CAM_AE_TARGET_LIN;
    uint32_t ratio_q8 = (uint32_t)(((uint64_t)target_lin << 8) / lin_meas);
    ratio_q8 = cam_ae_clamp_u32(ratio_q8, 32U, 4096U);

    uint64_t g_ideal = (g_cur * (uint64_t)ratio_q8) >> 8;
    if (g_ideal < g_min) g_ideal = g_min;
    if (g_ideal > g_max) g_ideal = g_max;

    int64_t diff = (int64_t)g_ideal - (int64_t)g_cur;
    int64_t step = diff / (int64_t)CAM_AE_EXP_SMOOTH_DIV;
    if (step == 0 && diff != 0) step = (diff > 0) ? 1 : -1;
    int64_t g_next_s = (int64_t)g_cur + step;
    if (g_next_s < (int64_t)g_min) g_next_s = (int64_t)g_min;
    if (g_next_s > (int64_t)g_max) g_next_s = (int64_t)g_max;

    uint32_t new_exp = st->exp_lines;
    uint32_t new_gain = st->gain_x64;
    cam_ae_split_exposure(&st->cfg, (uint32_t)g_next_s, &new_exp, &new_gain);
    new_exp = cam_ae_clamp_u32(new_exp, min_exp, max_exp);
    new_gain = cam_ae_clamp_u32(new_gain, min_gain, max_gain);

    st->updates_done++;
    if (out_exp_lines) *out_exp_lines = new_exp;
    if (out_gain_x64) *out_gain_x64 = new_gain;
    if (new_exp != st->exp_lines || new_gain != st->gain_x64) {
        st->exp_lines = new_exp;
        st->gain_x64 = new_gain;
        st->apply_count++;
        return 1;
    }
    return 0;
}

#endif /* CAM_AE_AWB_H */