/* SPDX-License-Identifier: Apache-2.0 */
/*
 * NvtTouchGate.h - Stylus-priority palm rejection state machine.
 *
 * The NT36532 digitizer pen subreport carries InRange (hover) and TipSwitch
 * state on every 120 Hz frame. While a stylus is active (in range or tip down)
 * finger HID reports must be suppressed so a resting palm never produces stray
 * touches; when the stylus leaves range the suppression is held for a short
 * hysteresis window (250 ms) so a lifting/re-settling palm is also rejected.
 *
 * Time is the ARM64 architectural counter (cntpct_el0) with ticks converted
 * from the counter frequency (cntfrq_el0, 19.2 MHz on OPD2404). Comparisons
 * are wrap-safe.
 */
#pragma once
#include <stdint.h>

#define NVT_STYLUS_FINGER_HOLD_MS  250U
#define NVT_STYLUS_TIMER_HZ_DEF    19200000ULL

struct nvt_stylus_gate {
    uint64_t hold_until_ticks; /* fingers suppressed while now < hold_until */
    uint64_t hold_ticks;       /* hysteresis window in counter ticks */
    uint8_t  active;           /* stylus was in range / tip down on last sample */
};

static inline uint64_t nvt_stylus_hold_ticks(uint64_t timer_hz) {
    if (timer_hz == 0ULL) timer_hz = NVT_STYLUS_TIMER_HZ_DEF;
    return (timer_hz * (uint64_t)NVT_STYLUS_FINGER_HOLD_MS + 999ULL) / 1000ULL;
}

static inline void nvt_stylus_gate_reset(struct nvt_stylus_gate *g, uint64_t timer_hz) {
    if (!g) return;
    g->hold_ticks = nvt_stylus_hold_ticks(timer_hz);
    g->hold_until_ticks = 0U;
    g->active = 0U;
}

/* Record an active stylus sample (InRange hover or TipSwitch down). Refreshes
 * the hysteresis deadline so suppression stays active for the whole stroke. */
static inline void nvt_stylus_gate_pen_active(struct nvt_stylus_gate *g, uint64_t now_ticks) {
    if (!g) return;
    g->active = 1U;
    g->hold_until_ticks = now_ticks + g->hold_ticks;
}

/* Record the stylus leaving range. Arms the hysteresis window once per active
 * stroke; repeated out-of-range/idle subreports must not extend suppression. */
static inline void nvt_stylus_gate_pen_release(struct nvt_stylus_gate *g, uint64_t now_ticks) {
    if (!g || !g->active) return;
    g->active = 0U;
    g->hold_until_ticks = now_ticks + g->hold_ticks;
}

static inline int nvt_stylus_gate_suppressed(const struct nvt_stylus_gate *g, uint64_t now_ticks) {
    if (!g) return 0;
    return (int64_t)(now_ticks - g->hold_until_ticks) < 0;
}

/* ==========================================================================
 * v2.8.6.0 daily touch polish (plain C, host-testable, no allocation).
 *
 * Coordinates are 0.1 panel px units (10 units = 1 physical panel px).
 *   - Micro-jitter tap stabilization: anchor the first reported coordinate of
 *     a fresh contact and hold it rock-steady while the finger stays within
 *     an adaptive touch-down deadzone (~3-4 px). Once the finger travels past
 *     the breakout radius (~6 px), release the lock once and pass raw 1:1
 *     coordinates with zero smoothing lag for the rest of the swipe/scroll.
 *   - Bezel-edge accidental palm rejection: reject wide/heavy or stationary
 *     grip contacts inside the outermost 2% left/right X margin (600 units
 *     = 5 mm on the 3000-unit-wide panel), while deliberate inward swipes,
 *     ordinary short taps and the separate stylus/pen path pass untouched.
 * ========================================================================== */

#define NVT_TAP_DEADZONE_MIN_UNITS   30   /* 3.0 panel px (small fingertip) */
#define NVT_TAP_DEADZONE_MAX_UNITS   40   /* 4.0 panel px (broad contact) */
#define NVT_TAP_DEADZONE_DEF_UNITS   35   /* 3.5 panel px (weight unknown) */
#define NVT_TAP_BREAKOUT_UNITS       60   /* 6.0 panel px: swipe/scroll breakout */
#define NVT_TAP_WEIGHT_LOW           16   /* weight <= 16 -> minimum deadzone */
#define NVT_TAP_WEIGHT_HIGH          80   /* weight >= 80 -> maximum deadzone */

struct nvt_tap_filter {
    int16_t anchor_x, anchor_y;
    uint8_t active;      /* anchored to a touch-down coordinate */
    uint8_t broken_out;  /* exceeded breakout: raw 1:1 passthrough */
};

static inline void nvt_tap_filter_reset(struct nvt_tap_filter *f) {
    if (!f) return;
    f->anchor_x = 0;
    f->anchor_y = 0;
    f->active = 0U;
    f->broken_out = 0U;
}

/* Adaptive deadzone radius in 0.1-px units for a contact weight/area sample
 * (0 = unknown/unreported -> default 3.5 px). Always within 3.0 .. 4.0 px. */
static inline int nvt_tap_deadzone_units(int weight) {
    if (weight <= 0) return NVT_TAP_DEADZONE_DEF_UNITS;
    if (weight <= NVT_TAP_WEIGHT_LOW) return NVT_TAP_DEADZONE_MIN_UNITS;
    if (weight >= NVT_TAP_WEIGHT_HIGH) return NVT_TAP_DEADZONE_MAX_UNITS;
    return NVT_TAP_DEADZONE_MIN_UNITS +
           (NVT_TAP_DEADZONE_MAX_UNITS - NVT_TAP_DEADZONE_MIN_UNITS) *
           (weight - NVT_TAP_WEIGHT_LOW) / (NVT_TAP_WEIGHT_HIGH - NVT_TAP_WEIGHT_LOW);
}

/* Breakout radius (~6 px), nudged by the adaptive deadzone: a broader contact
 * needs ~0.5 px more travel to start a drag, a tiny fingertip ~0.5 px less. */
static inline int nvt_tap_breakout_units(int weight) {
    return NVT_TAP_BREAKOUT_UNITS +
           (nvt_tap_deadzone_units(weight) - NVT_TAP_DEADZONE_DEF_UNITS);
}

/* Feed one sample for an active contact. *x / *y are in/out coordinates.
 * Returns 1 while the output stays locked to the touch-down anchor, 0 once
 * the contact broke out (or was already broken out) and raw coordinates are
 * passed through 1:1 with zero lag. */
static inline int nvt_tap_filter_apply(struct nvt_tap_filter *f, int weight, int *x, int *y) {
    if (!f || !x || !y) return 0;
    if (!f->active) {
        f->active = 1U;
        f->broken_out = 0U;
        f->anchor_x = (int16_t)*x;
        f->anchor_y = (int16_t)*y;
        return 1;
    }
    if (f->broken_out) return 0;
    const int dx = *x - (int)f->anchor_x;
    const int dy = *y - (int)f->anchor_y;
    const int adx = dx < 0 ? -dx : dx;
    const int ady = dy < 0 ? -dy : dy;
    const int breakout = nvt_tap_breakout_units(weight);
    if (adx * adx + ady * ady >= breakout * breakout) {
        f->broken_out = 1U;   /* deliberate swipe/scroll: raw from this frame on */
        return 0;
    }
    *x = (int)f->anchor_x;
    *y = (int)f->anchor_y;
    return 1;
}

#define NVT_BEZEL_X_MARGIN        600   /* outermost 2% of 30000-unit X axis = 5 mm */
#define NVT_BEZEL_AXIS_MAX        30000
#define NVT_BEZEL_WIDE_WEIGHT     48    /* wide/heavy grip contact threshold */
#define NVT_BEZEL_STILL_FRAMES    14    /* ~117 ms @ 120 Hz low-velocity dwell */
#define NVT_BEZEL_STILL_STEP      12    /* <= 1.2 px/frame counts as stationary */
#define NVT_BEZEL_INWARD_STEP     24    /* >= 2.4 px/frame inward proves a swipe */

struct nvt_bezel_gate {
    int16_t last_x, last_y;
    uint8_t active;      /* tracking initialized for this contact */
    uint8_t escaped;     /* inward swipe proven: never suppress again */
    uint8_t suppressed;  /* grip contact currently rejected */
    uint8_t still_frames;
};

static inline void nvt_bezel_gate_reset(struct nvt_bezel_gate *g) {
    if (!g) return;
    g->last_x = 0;
    g->last_y = 0;
    g->active = 0U;
    g->escaped = 0U;
    g->suppressed = 0U;
    g->still_frames = 0U;
}

static inline int nvt_bezel_in_margin(int x) {
    return x <= NVT_BEZEL_X_MARGIN ||
           x >= (NVT_BEZEL_AXIS_MAX - 1 - NVT_BEZEL_X_MARGIN);
}

/* Evaluate one finger contact sample (x along the 30000-unit long axis).
 * weight is the contact area/width proxy (0 = unreported). Returns 1 when
 * the contact must be rejected as an accidental bezel grip. */
static inline int nvt_bezel_gate_step(struct nvt_bezel_gate *g, int x, int y, int weight) {
    if (!g) return 0;
    if (!nvt_bezel_in_margin(x)) {
        /* Interior contact (or moved clear of the bezel margin): never reject. */
        g->active = 1U;
        g->last_x = (int16_t)x;
        g->last_y = (int16_t)y;
        if (g->suppressed) {
            g->suppressed = 0U;
            g->escaped = 1U;
        }
        return 0;
    }
    if (!g->active) {
        g->active = 1U;
        g->last_x = (int16_t)x;
        g->last_y = (int16_t)y;
        g->escaped = 0U;
        g->still_frames = 0U;
        g->suppressed = (weight >= NVT_BEZEL_WIDE_WEIGHT) ? 1U : 0U;
        return g->suppressed ? 1 : 0;
    }
    const int dx = x - (int)g->last_x;
    const int dy = y - (int)g->last_y;
    const int adx = dx < 0 ? -dx : dx;
    const int ady = dy < 0 ? -dy : dy;
    const int left_edge = (x <= NVT_BEZEL_X_MARGIN);
    const int inward_dx = left_edge ? dx : -dx;
    g->last_x = (int16_t)x;
    g->last_y = (int16_t)y;
    if (g->escaped) return 0;
    if (inward_dx >= NVT_BEZEL_INWARD_STEP) {
        /* Deliberate inward swipe: release immediately and never suppress. */
        g->escaped = 1U;
        g->suppressed = 0U;
        g->still_frames = 0U;
        return 0;
    }
    if (weight >= NVT_BEZEL_WIDE_WEIGHT) {
        g->suppressed = 1U;
        return 1;
    }
    if (adx + ady <= NVT_BEZEL_STILL_STEP) {
        if (g->still_frames < 255U) g->still_frames++;
    } else if (inward_dx <= 0) {
        /* Outward/tangential movement is not a swipe: restart dwell counter. */
        g->still_frames = 0U;
    }
    if (g->still_frames >= NVT_BEZEL_STILL_FRAMES) g->suppressed = 1U;
    return g->suppressed ? 1 : 0;
}