#pragma once
/*
 * CaihongAudioDsp.h - Pure-integer Q15/Q30 stereo DSP core for CaihongAudio
 * (OnePlus Pad Pro / OPD2404, 6x AW88261 + AudioReach Secondary TDM).
 *
 * Shared by the Windows ARM64 kernel driver (CaihongAudHw.c) and host
 * ASan+UBSan unit tests (tests/test_audio_dsp_host.c).
 *
 * Per-frame chain (pure integer only, zero floating-point instructions):
 *   post-volume L/R int32 sample (-32768..32767)
 *     -> optional 4-mode Q15 shelving EQ (EqPreset 1=Voice, 2=Media/Bass, 3=Night)
 *     -> optional cubic soft-knee saturating limiter (knee at 28672 ≈ -1.16 dBFS)
 *     -> v1.2.9.0: zero-latency stereo-linked Q15 soft-knee peak limiter
 *        (knee 24576 ≈ -2.50 dBFS, bit-transparent below knee, zero-cost bypass)
 *     -> zero-pop Q15 gain envelope (512-sample stream fade-in; 512-sample
 *        fade-out -> switch -> fade-in for SwapLR / EqPreset changes; 240-sample
 *        ramp-down to zero before D3/S0ix suspend stops audio DMA)
 *     -> 8-slot TDM pack with SwapLR 180° orientation mapping
 *        active AW88261 slots: 0/2/6 = Left (bus0), 1/3/5 = Right (bus1), 4/7 = 0
 *
 * v1.2.9.0 also provides a lightweight Q15 DC-blocking HPF (~80 Hz) for the
 * dual-mic capture path (used ahead of the capture soft noise gate).
 */
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAIHONG_DSP_RATE_HZ             48000U
#define CAIHONG_DSP_RAMP_FRAMES         512U   /* 10.67 ms @ 48 kHz: 0 -> 32767 fade-in */
#define CAIHONG_DSP_SWITCH_HALF_FRAMES  256U   /* 5.33 ms out + 5.33 ms in = 512 samples */
#define CAIHONG_DSP_STOP_FRAMES         240U   /* v1.2.9.0: 5 ms @ 48 kHz = 1 play chunk ramp-down to zero */
#define CAIHONG_DSP_Q15_ONE             32767
#define CAIHONG_DSP_Q15_FULL            32768U
#define CAIHONG_DSP_LIM_THRESH_Q15      28672U /* 7/8 full scale ≈ -1.16 dBFS (-1.2 dBFS) */

/* v1.2.9.0: zero-latency soft-knee peak limiter (stereo-linked, Q15)
 * Knee at 24576 = 0.75 full scale = -2.50 dBFS; ceiling 32767 (-0.0003 dBFS).
 * Below the knee the frame is returned untouched (no multiplies, bit-exact). */
#define CAIHONG_DSP_LIMITER_KNEE_Q15    24576U
#define CAIHONG_DSP_LIMITER_CEIL_Q15    32767

/* v1.2.9.0: dual-mic DC-blocker HPF pole ≈ 80 Hz @ 48 kHz: exp(-2*pi*80/48000) in Q15 */
#define CAIHONG_DSP_DCBLOCK_A_Q15       32427

/* 8-slot TDM layout: 6 active AW88261 channels + 2 silent slots */
#define CAIHONG_DSP_TDM_CHANNELS        8U
#define CAIHONG_DSP_TDM_SLOT_L0         0U
#define CAIHONG_DSP_TDM_SLOT_R0         1U
#define CAIHONG_DSP_TDM_SLOT_L1         2U
#define CAIHONG_DSP_TDM_SLOT_R1         3U
#define CAIHONG_DSP_TDM_SLOT_SILENT0    4U
#define CAIHONG_DSP_TDM_SLOT_R2         5U
#define CAIHONG_DSP_TDM_SLOT_L2         6U
#define CAIHONG_DSP_TDM_SLOT_SILENT1    7U

/* Q15 EQ coefficients (48 kHz, first-order shelving sections) */
#define CAIHONG_DSP_EQ_A_180_Q15        763    /* fc ≈ 180 Hz */
#define CAIHONG_DSP_EQ_A_2K_Q15         7548   /* fc ≈ 2 kHz  */
#define CAIHONG_DSP_EQ_A_3K_Q15         10642  /* fc ≈ 3 kHz  */
#define CAIHONG_DSP_EQ_A_4K_Q15         13357  /* fc ≈ 4 kHz  */
#define CAIHONG_DSP_EQ_P3DB_Q15         13518  /* +3.0 dB gain  (10^(3/20)-1) */
#define CAIHONG_DSP_EQ_P2DB_Q15         8484   /* +2.0 dB gain  */
#define CAIHONG_DSP_EQ_P15DB_Q15        6177   /* +1.5 dB gain  */
#define CAIHONG_DSP_EQ_M3DB_SCALE_Q15   23198  /* -3.0 dB scale (10^(-3/20)) */
#define CAIHONG_DSP_EQ_M2DB_CUT_Q15     6739   /* -2.0 dB high cut (1-10^(-2/20)) */

typedef enum {
    CAIHONG_DSP_PHASE_IDLE = 0U,
    CAIHONG_DSP_PHASE_FADE_IN_STREAM = 1U,
    CAIHONG_DSP_PHASE_FADE_OUT_SWITCH = 2U,
    CAIHONG_DSP_PHASE_FADE_IN_SWITCH = 3U,
    CAIHONG_DSP_PHASE_FADE_OUT_STOP = 4U,
    CAIHONG_DSP_PHASE_STOPPED = 5U
} CaihongDspPhase;

typedef struct {
    /* Dual-channel Q30 filter delay lines (Q15 sample << 15; cleared at stream start & switch trough).
     * Extra fractional bits eliminate Q15 quantization deadband so tails decay cleanly to zero. */
    int64_t  lpL, lpR;          /* 180 Hz low-shelf low-pass state */
    int64_t  hpL, hpR;          /* high-band separation low-pass state */

    uint32_t activeEq;          /* currently applied EqPreset (0..3) */
    uint32_t activeSwap;        /* currently applied SwapLR (0 or 1) */
    uint32_t targetEq;          /* latest requested EqPreset */
    uint32_t targetSwap;        /* latest requested SwapLR */
    uint32_t phase;             /* CaihongDspPhase */
    uint32_t fadePos;           /* samples elapsed in current fade phase */
    uint32_t fadeLen;           /* length of current fade phase in samples */
    uint32_t fadeStep;          /* Q15 envelope step per sample */
    int32_t  envQ15;            /* current envelope gain 0..32767 */
    int32_t  fadeFromQ15;       /* v1.2.9.0: envelope start level for FADE_OUT_STOP */
    uint32_t limiterOn;         /* v1.2.9.0: 1 = soft-knee peak limiter active, 0 = bit-exact bypass */
} CaihongDsp;

/* v1.2.9.0: lightweight Q15 DC-blocker state (one-pole HPF ≈ 80 Hz @ 48 kHz) */
typedef struct {
    int32_t prevX[2];           /* previous input sample per channel (Q15) */
    int64_t yQ30[2];            /* recursive output state per channel (Q30) */
} CaihongDcBlock;

/* Q15 multiply with nearest rounding (Q15 * Q15 -> Q30 >> 15) */
static inline int32_t caihong_dsp_mul_q15(int32_t x, int32_t c) {
    return (int32_t)(((int64_t)x * (int64_t)c + 16384LL) >> 15);
}

/* Q30 <-> Q15 and Q30 one-pole integrator step (x and coeff in Q15, state in Q30) */
static inline int32_t caihong_dsp_q30_to_q15(int64_t s) {
    return (int32_t)((s + 16384LL) >> 15);
}

static inline int64_t caihong_dsp_step_q30(int64_t state, int32_t xQ15, int32_t coeffQ15) {
    int64_t diff = (int64_t)xQ15 * 32768LL - state;
    return state + ((diff * (int64_t)coeffQ15 + 16384LL) >> 15);
}

/* Smooth cubic soft-knee limiter: linear below 28672, s(t)=t+t^2-t^3 knee to full scale */
static inline int32_t caihong_dsp_soft_limit(int32_t x) {
    int neg = (x < 0) ? 1 : 0;
    uint32_t p;
    if (neg) {
        p = (uint32_t)(-(x + 1)) + 1U; /* avoids signed overflow for INT32_MIN */
    } else {
        p = (uint32_t)x;
    }
    if (p <= CAIHONG_DSP_LIM_THRESH_Q15) return x;
    if (p > CAIHONG_DSP_Q15_FULL) p = CAIHONG_DSP_Q15_FULL;

    const uint32_t range = CAIHONG_DSP_Q15_FULL - CAIHONG_DSP_LIM_THRESH_Q15;
    uint32_t e  = p - CAIHONG_DSP_LIM_THRESH_Q15;
    uint32_t tQ = (e << 15) / range; /* 0..32768 */
    uint32_t t2 = (uint32_t)(((uint64_t)tQ * (uint64_t)tQ) >> 15);
    uint32_t t3 = (uint32_t)(((uint64_t)t2 * (uint64_t)tQ) >> 15);
    uint32_t sQ = tQ + t2 - t3;      /* slope 1 at t=0, slope 0 at t=1 */
    if (sQ > CAIHONG_DSP_Q15_FULL) sQ = CAIHONG_DSP_Q15_FULL;
    uint32_t y = CAIHONG_DSP_LIM_THRESH_Q15 +
                 (uint32_t)(((uint64_t)range * (uint64_t)sQ) >> 15);
    if (y > (uint32_t)CAIHONG_DSP_Q15_ONE) y = (uint32_t)CAIHONG_DSP_Q15_ONE;
    return neg ? -(int32_t)y : (int32_t)y;
}

/* v1.2.9.0: zero-latency soft-knee peak limiter (stereo-linked, pure integer Q15).
 * Transfer curve for magnitude p > knee K (24576 ≈ -2.5 dBFS):
 *   y(p) = K + R * d / (d + R),  d = p - K,  R = ceil - K = 8191
 * Slope is 1 at the knee (C1 continuous) and monotonically falls toward 0;
 * y(p) is always <= p and bounded below the 32767 ceiling, so INT16_MIN/MAX
 * and boosted EQ/volume samples (up to full int32 range) never wrap or clip.
 * A shared Q30 gain keeps the stereo image locked.
 * Bit-transparent below the knee and zero-cost when bypassed (limiterOn == 0). */
static inline void caihong_dsp_peak_limit(int32_t *pl, int32_t *pr) {
    if (!pl || !pr) return;
    int32_t l = *pl, r = *pr;
    uint64_t al = (l < 0) ? (uint64_t)(-(int64_t)l) : (uint64_t)l;
    uint64_t ar = (r < 0) ? (uint64_t)(-(int64_t)r) : (uint64_t)r;
    uint64_t peak = (al > ar) ? al : ar;
    if (peak <= (uint64_t)CAIHONG_DSP_LIMITER_KNEE_Q15) return; /* zero-cost, bit-exact */

    const uint64_t K = (uint64_t)CAIHONG_DSP_LIMITER_KNEE_Q15;
    const uint64_t R = (uint64_t)(CAIHONG_DSP_LIMITER_CEIL_Q15 - (int32_t)CAIHONG_DSP_LIMITER_KNEE_Q15);
    uint64_t d = peak - K;
    uint64_t y = K + (R * d + (d + R) / 2U) / (d + R);
    if (y > (uint64_t)CAIHONG_DSP_LIMITER_CEIL_Q15) y = (uint64_t)CAIHONG_DSP_LIMITER_CEIL_Q15;
    if (y >= peak) return; /* still transparent in the first LSBs of the knee */

    uint64_t gainQ30 = (y << 30) / peak; /* floor -> output can never exceed y */
    uint64_t la = (al * gainQ30 + (1ULL << 29)) >> 30;
    uint64_t ra = (ar * gainQ30 + (1ULL << 29)) >> 30;
    if (la > (uint64_t)CAIHONG_DSP_LIMITER_CEIL_Q15) la = (uint64_t)CAIHONG_DSP_LIMITER_CEIL_Q15;
    if (ra > (uint64_t)CAIHONG_DSP_LIMITER_CEIL_Q15) ra = (uint64_t)CAIHONG_DSP_LIMITER_CEIL_Q15;
    *pl = (l < 0) ? -(int32_t)la : (int32_t)la;
    *pr = (r < 0) ? -(int32_t)ra : (int32_t)ra;
}

/* v1.2.9.0: lightweight Q15 DC-blocker / rumble HPF (~80 Hz @ 48 kHz)
 * y[n] = x[n] - x[n-1] + a * y[n-1],  a ≈ 0.98959 in Q15, state kept in Q30.
 * Removes DC offset and sub-100 Hz rumble ahead of the capture soft noise gate;
 * output is clamped to int16 bounds so step transients can never wrap. */
static inline void caihong_dcblock_reset(CaihongDcBlock *dc) {
    if (!dc) return;
    dc->prevX[0] = 0; dc->prevX[1] = 0;
    dc->yQ30[0] = 0;  dc->yQ30[1] = 0;
}

static inline int32_t caihong_dcblock_step(CaihongDcBlock *dc, uint32_t ch, int32_t x) {
    int32_t x1 = dc->prevX[ch];
    dc->prevX[ch] = x;
    int64_t y = ((int64_t)x - (int64_t)x1) * 32768LL +
                ((dc->yQ30[ch] * (int64_t)CAIHONG_DSP_DCBLOCK_A_Q15 + 16384LL) >> 15);
    dc->yQ30[ch] = y;
    int64_t out = (y + 16384LL) >> 15;
    if (out > 32767) out = 32767;
    else if (out < -32768) out = -32768;
    return (int32_t)out;
}

static inline void caihong_dcblock_process(CaihongDcBlock *dc, int32_t *pl, int32_t *pr) {
    if (!dc || !pl || !pr) return;
    *pl = caihong_dcblock_step(dc, 0U, *pl);
    *pr = caihong_dcblock_step(dc, 1U, *pr);
}

static inline void caihong_dsp_clear_filters(CaihongDsp *dsp) {
    dsp->lpL = 0;
    dsp->lpR = 0;
    dsp->hpL = 0;
    dsp->hpR = 0;
}

/* 4-mode pure-integer Q15/Q30 EQ: 1=Voice, 2=Media/Bass, 3=Night (0 handled by bypass) */
static inline void caihong_dsp_apply_eq(CaihongDsp *dsp, uint32_t preset, int32_t *pl, int32_t *pr) {
    int32_t xl = *pl, xr = *pr;
    int64_t loLs = dsp->lpL, loRs = dsp->lpR;
    int64_t hiLs = dsp->hpL, hiRs = dsp->hpR;
    int32_t loL, loR, hiL, hiR, yl, yr;

    if (preset == 1U) {
        /* Voice: ~180 Hz gentle HPF + ~2 kHz +3 dB presence lift */
        loLs = caihong_dsp_step_q30(loLs, xl, CAIHONG_DSP_EQ_A_180_Q15);
        loRs = caihong_dsp_step_q30(loRs, xr, CAIHONG_DSP_EQ_A_180_Q15);
        hiLs = caihong_dsp_step_q30(hiLs, xl, CAIHONG_DSP_EQ_A_2K_Q15);
        hiRs = caihong_dsp_step_q30(hiRs, xr, CAIHONG_DSP_EQ_A_2K_Q15);
        loL = caihong_dsp_q30_to_q15(loLs); loR = caihong_dsp_q30_to_q15(loRs);
        hiL = caihong_dsp_q30_to_q15(hiLs); hiR = caihong_dsp_q30_to_q15(hiRs);
        yl = (xl - loL) + caihong_dsp_mul_q15(xl - hiL, CAIHONG_DSP_EQ_P3DB_Q15);
        yr = (xr - loR) + caihong_dsp_mul_q15(xr - hiR, CAIHONG_DSP_EQ_P3DB_Q15);
    } else if (preset == 2U) {
        /* Media/Bass: ~180 Hz +3 dB low shelf + ~4 kHz +1.5 dB high shelf */
        loLs = caihong_dsp_step_q30(loLs, xl, CAIHONG_DSP_EQ_A_180_Q15);
        loRs = caihong_dsp_step_q30(loRs, xr, CAIHONG_DSP_EQ_A_180_Q15);
        hiLs = caihong_dsp_step_q30(hiLs, xl, CAIHONG_DSP_EQ_A_4K_Q15);
        hiRs = caihong_dsp_step_q30(hiRs, xr, CAIHONG_DSP_EQ_A_4K_Q15);
        loL = caihong_dsp_q30_to_q15(loLs); loR = caihong_dsp_q30_to_q15(loRs);
        hiL = caihong_dsp_q30_to_q15(hiLs); hiR = caihong_dsp_q30_to_q15(hiRs);
        yl = xl + caihong_dsp_mul_q15(loL, CAIHONG_DSP_EQ_P3DB_Q15) +
                   caihong_dsp_mul_q15(xl - hiL, CAIHONG_DSP_EQ_P15DB_Q15);
        yr = xr + caihong_dsp_mul_q15(loR, CAIHONG_DSP_EQ_P3DB_Q15) +
                   caihong_dsp_mul_q15(xr - hiR, CAIHONG_DSP_EQ_P15DB_Q15);
    } else if (preset == 3U) {
        /* Night: -3 dB scale, ~180 Hz +2 dB low shelf, ~3 kHz -2 dB high cut */
        loLs = caihong_dsp_step_q30(loLs, xl, CAIHONG_DSP_EQ_A_180_Q15);
        loRs = caihong_dsp_step_q30(loRs, xr, CAIHONG_DSP_EQ_A_180_Q15);
        hiLs = caihong_dsp_step_q30(hiLs, xl, CAIHONG_DSP_EQ_A_3K_Q15);
        hiRs = caihong_dsp_step_q30(hiRs, xr, CAIHONG_DSP_EQ_A_3K_Q15);
        loL = caihong_dsp_q30_to_q15(loLs); loR = caihong_dsp_q30_to_q15(loRs);
        hiL = caihong_dsp_q30_to_q15(hiLs); hiR = caihong_dsp_q30_to_q15(hiRs);
        int32_t wl = xl + caihong_dsp_mul_q15(loL, CAIHONG_DSP_EQ_P2DB_Q15);
        int32_t wr = xr + caihong_dsp_mul_q15(loR, CAIHONG_DSP_EQ_P2DB_Q15);
        yl = caihong_dsp_mul_q15(wl, CAIHONG_DSP_EQ_M3DB_SCALE_Q15) -
             caihong_dsp_mul_q15(xl - hiL, CAIHONG_DSP_EQ_M2DB_CUT_Q15);
        yr = caihong_dsp_mul_q15(wr, CAIHONG_DSP_EQ_M3DB_SCALE_Q15) -
             caihong_dsp_mul_q15(xr - hiR, CAIHONG_DSP_EQ_M2DB_CUT_Q15);
    } else {
        return; /* 0 = bit-exact bypass */
    }

    dsp->lpL = loLs; dsp->lpR = loRs;
    dsp->hpL = hiLs; dsp->hpR = hiRs;
    *pl = yl;
    *pr = yr;
}

static inline void caihong_dsp_reset(CaihongDsp *dsp) {
    if (!dsp) return;
    caihong_dsp_clear_filters(dsp);
    dsp->activeEq   = 0U;
    dsp->activeSwap = 0U;
    dsp->targetEq   = 0U;
    dsp->targetSwap = 0U;
    dsp->phase      = (uint32_t)CAIHONG_DSP_PHASE_IDLE;
    dsp->fadePos    = 0U;
    dsp->fadeLen    = 0U;
    dsp->fadeStep   = 0U;
    dsp->envQ15     = CAIHONG_DSP_Q15_ONE;
    dsp->fadeFromQ15 = CAIHONG_DSP_Q15_ONE;
    dsp->limiterOn  = 1U; /* v1.2.9.0: anti-clip peak limiter on by default (0 = bit-exact bypass) */
}

/* v1.2.9.0: enable/disable the soft-knee peak limiter at runtime */
static inline void caihong_dsp_set_limiter(CaihongDsp *dsp, uint32_t enable) {
    if (!dsp) return;
    dsp->limiterOn = (enable != 0U) ? 1U : 0U;
}

/* Stream start/resume: zero filters, adopt targets at zero envelope, fade in 0 -> 32767 over 512 samples */
static inline void caihong_dsp_start_stream(CaihongDsp *dsp, uint32_t eqPreset, uint32_t swapLr) {
    if (!dsp) return;
    if (eqPreset > 3U) eqPreset = 0U;
    swapLr = (swapLr != 0U) ? 1U : 0U;

    caihong_dsp_clear_filters(dsp);
    dsp->activeEq   = eqPreset;
    dsp->activeSwap = swapLr;
    dsp->targetEq   = eqPreset;
    dsp->targetSwap = swapLr;
    dsp->phase      = (uint32_t)CAIHONG_DSP_PHASE_FADE_IN_STREAM;
    dsp->fadePos    = 0U;
    dsp->fadeLen    = CAIHONG_DSP_RAMP_FRAMES;
    dsp->fadeStep   = 64U; /* 512 * 64 = 32768, clamped to 32767 */
    dsp->envQ15     = 0;
}

/* v1.2.9.0: D3/S0ix suspend / stop: clean 240-sample (5 ms) ramp-down from the
 * current envelope to 0 before the pump drains and stops audio DMA. Preserves
 * active/target SwapLR & EqPreset, filter state and limiter setting so wake
 * resumes with the exact same configuration and zero speaker pops.
 * Idempotent while already ramping or stopped. */
static inline void caihong_dsp_stop_stream(CaihongDsp *dsp) {
    if (!dsp) return;
    if (dsp->phase == (uint32_t)CAIHONG_DSP_PHASE_FADE_OUT_STOP ||
        dsp->phase == (uint32_t)CAIHONG_DSP_PHASE_STOPPED) {
        return;
    }
    int32_t from = dsp->envQ15;
    if (from < 0) from = 0;
    if (from > CAIHONG_DSP_Q15_ONE) from = CAIHONG_DSP_Q15_ONE;
    dsp->fadeFromQ15 = from;
    dsp->fadePos     = 0U;
    dsp->fadeLen     = CAIHONG_DSP_STOP_FRAMES;
    uint32_t step    = (uint32_t)(((uint32_t)from + CAIHONG_DSP_STOP_FRAMES - 1U) / CAIHONG_DSP_STOP_FRAMES);
    dsp->fadeStep    = (step != 0U) ? step : 1U;
    dsp->phase       = (uint32_t)CAIHONG_DSP_PHASE_FADE_OUT_STOP;
}

/* Update runtime targets; if steady and target changed, arm 256+256-sample zero-pop transition */
static inline void caihong_dsp_set_targets(CaihongDsp *dsp, uint32_t eqPreset, uint32_t swapLr) {
    if (!dsp) return;
    if (eqPreset > 3U) eqPreset = 0U;
    swapLr = (swapLr != 0U) ? 1U : 0U;

    dsp->targetEq   = eqPreset;
    dsp->targetSwap = swapLr;
    if (dsp->phase == (uint32_t)CAIHONG_DSP_PHASE_IDLE &&
        (eqPreset != dsp->activeEq || swapLr != dsp->activeSwap)) {
        dsp->phase    = (uint32_t)CAIHONG_DSP_PHASE_FADE_OUT_SWITCH;
        dsp->fadePos  = 0U;
        dsp->fadeLen  = CAIHONG_DSP_SWITCH_HALF_FRAMES;
        dsp->fadeStep = 128U; /* 256 * 128 = 32768, clamped to 32767 */
        dsp->envQ15   = CAIHONG_DSP_Q15_ONE;
    }
}

static inline void caihong_dsp_begin_switch_fade_out(CaihongDsp *dsp) {
    dsp->phase    = (uint32_t)CAIHONG_DSP_PHASE_FADE_OUT_SWITCH;
    dsp->fadePos  = 0U;
    dsp->fadeLen  = CAIHONG_DSP_SWITCH_HALF_FRAMES;
    dsp->fadeStep = 128U;
    dsp->envQ15   = CAIHONG_DSP_Q15_ONE;
}

static inline void caihong_dsp_advance(CaihongDsp *dsp) {
    uint32_t phase = dsp->phase;

    if (phase == (uint32_t)CAIHONG_DSP_PHASE_IDLE) {
        if (dsp->targetEq != dsp->activeEq || dsp->targetSwap != dsp->activeSwap) {
            caihong_dsp_begin_switch_fade_out(dsp);
        }
        return;
    }

    if (phase == (uint32_t)CAIHONG_DSP_PHASE_STOPPED) {
        /* Silent until caihong_dsp_start_stream(); ignores target/config churn */
        return;
    }

    if (phase == (uint32_t)CAIHONG_DSP_PHASE_FADE_OUT_STOP) {
        dsp->fadePos++;
        if (dsp->fadePos >= dsp->fadeLen) {
            dsp->phase   = (uint32_t)CAIHONG_DSP_PHASE_STOPPED;
            dsp->fadePos = 0U;
            dsp->envQ15  = 0;
        } else {
            int32_t e = dsp->fadeFromQ15 - (int32_t)(dsp->fadePos * dsp->fadeStep);
            if (e < 0) e = 0;
            dsp->envQ15 = e;
        }
        return;
    }

    if (phase == (uint32_t)CAIHONG_DSP_PHASE_FADE_IN_STREAM) {
        dsp->fadePos++;
        if (dsp->fadePos >= dsp->fadeLen) {
            dsp->phase   = (uint32_t)CAIHONG_DSP_PHASE_IDLE;
            dsp->fadePos = 0U;
            dsp->envQ15  = CAIHONG_DSP_Q15_ONE;
            if (dsp->targetEq != dsp->activeEq || dsp->targetSwap != dsp->activeSwap) {
                caihong_dsp_begin_switch_fade_out(dsp);
            }
        } else {
            int32_t e = (int32_t)(dsp->fadePos * dsp->fadeStep);
            if (e > CAIHONG_DSP_Q15_ONE) e = CAIHONG_DSP_Q15_ONE;
            dsp->envQ15 = e;
        }
        return;
    }

    if (phase == (uint32_t)CAIHONG_DSP_PHASE_FADE_OUT_SWITCH) {
        dsp->fadePos++;
        if (dsp->fadePos >= dsp->fadeLen) {
            /* Fade trough: output was 0 on the prior step; switch mapping and reset EQ state */
            uint32_t nextEq   = dsp->targetEq;
            uint32_t nextSwap = dsp->targetSwap;
            if (nextEq != dsp->activeEq) {
                caihong_dsp_clear_filters(dsp);
            }
            dsp->activeEq   = nextEq;
            dsp->activeSwap = nextSwap;
            dsp->phase      = (uint32_t)CAIHONG_DSP_PHASE_FADE_IN_SWITCH;
            dsp->fadePos    = 0U;
            dsp->fadeLen    = CAIHONG_DSP_SWITCH_HALF_FRAMES;
            dsp->fadeStep   = 128U;
            dsp->envQ15     = 0;
        } else {
            int32_t e = CAIHONG_DSP_Q15_ONE - (int32_t)(dsp->fadePos * dsp->fadeStep);
            if (e < 0) e = 0;
            dsp->envQ15 = e;
        }
        return;
    }

    if (phase == (uint32_t)CAIHONG_DSP_PHASE_FADE_IN_SWITCH) {
        dsp->fadePos++;
        if (dsp->fadePos >= dsp->fadeLen) {
            dsp->phase   = (uint32_t)CAIHONG_DSP_PHASE_IDLE;
            dsp->fadePos = 0U;
            dsp->envQ15  = CAIHONG_DSP_Q15_ONE;
            if (dsp->targetEq != dsp->activeEq || dsp->targetSwap != dsp->activeSwap) {
                caihong_dsp_begin_switch_fade_out(dsp);
            }
        } else {
            int32_t e = (int32_t)(dsp->fadePos * dsp->fadeStep);
            if (e > CAIHONG_DSP_Q15_ONE) e = CAIHONG_DSP_Q15_ONE;
            dsp->envQ15 = e;
        }
    }
}

/* Process one stereo frame -> 8x int32 TDM slots (16-bit sample left-justified <<16). */
static inline void caihong_dsp_process_frame(
    CaihongDsp *dsp,
    int32_t     inL,
    int32_t     inR,
    int32_t    *outSlots
) {
    if (!dsp || !outSlots) return;

    int32_t env = dsp->envQ15;
    int32_t l = inL;
    int32_t r = inR;

    if (dsp->activeEq != 0U) {
        caihong_dsp_apply_eq(dsp, dsp->activeEq, &l, &r);
        l = caihong_dsp_soft_limit(l);
        r = caihong_dsp_soft_limit(r);
    }

    /* v1.2.9.0: anti-clip soft-knee peak limiter (knee -2.5 dBFS); skipped entirely when bypassed */
    if (dsp->limiterOn != 0U) {
        caihong_dsp_peak_limit(&l, &r);
    }

    if (env != CAIHONG_DSP_Q15_ONE) {
        if (env <= 0) {
            l = 0;
            r = 0;
        } else {
            l = caihong_dsp_mul_q15(l, env);
            r = caihong_dsp_mul_q15(r, env);
        }
    }

    uint32_t l32 = (uint32_t)l << 16;
    uint32_t r32 = (uint32_t)r << 16;
    if (dsp->activeSwap != 0U) {
        uint32_t tmp = l32;
        l32 = r32;
        r32 = tmp;
    }

    outSlots[CAIHONG_DSP_TDM_SLOT_L0]      = (int32_t)l32;
    outSlots[CAIHONG_DSP_TDM_SLOT_R0]      = (int32_t)r32;
    outSlots[CAIHONG_DSP_TDM_SLOT_L1]      = (int32_t)l32;
    outSlots[CAIHONG_DSP_TDM_SLOT_R1]      = (int32_t)r32;
    outSlots[CAIHONG_DSP_TDM_SLOT_SILENT0] = 0;
    outSlots[CAIHONG_DSP_TDM_SLOT_R2]      = (int32_t)r32;
    outSlots[CAIHONG_DSP_TDM_SLOT_L2]      = (int32_t)l32;
    outSlots[CAIHONG_DSP_TDM_SLOT_SILENT1] = 0;

    caihong_dsp_advance(dsp);
}

#ifdef __cplusplus
}
#endif