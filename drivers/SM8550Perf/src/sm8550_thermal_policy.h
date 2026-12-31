#pragma once

#include <stdint.h>

#define THERMAL_NO_TARGET (-1)

/* Clean 3..4 C release hysteresis band between thermal step-down (cooling
 * increase / frequency drop) and step-up (cooling release / frequency rise)
 * thresholds. All profiles must stay inside this range so sustained
 * gaming/video workloads hold steady OPPs without clock ping-pong. */
#define CPU_THERMAL_RELEASE_HYST_MIN_MC 3000
#define CPU_THERMAL_RELEASE_HYST_MAX_MC 4000

typedef struct {
    int32_t trip0_mc;
    int32_t trip1_mc;
    int32_t hyst_mc;
} CPU_THERMAL_PROFILE;

typedef struct {
    int32_t prev_mc;
    uint8_t init;
    uint8_t trip0_active;
    uint8_t trip1_active;
    uint8_t profile;
    int32_t target0;
    int32_t target1;
    int32_t trip_bias_mc;
} CPU_TZ_STATE;

static inline uint32_t cpu_thermal_profile_id(uint32_t profile) {
    return profile <= 2U ? profile : 0U;
}

static inline const CPU_THERMAL_PROFILE *cpu_thermal_profile(uint32_t profile) {
    static const CPU_THERMAL_PROFILE profiles[] = {
        {  90000,  95000, 3000 }, /* Conservative: 3.0 C release hysteresis */
        {  95000, 100000, 3500 }, /* Balanced:     3.5 C release hysteresis */
        { 100000, 105000, 4000 }, /* Aggressive:   4.0 C release hysteresis */
    };
    return &profiles[cpu_thermal_profile_id(profile)];
}

/* Effective release hysteresis in mC, clamped to the clean 3..4 C band. */
static inline int32_t cpu_thermal_release_hyst_mc(uint32_t profile) {
    int32_t h = cpu_thermal_profile(profile)->hyst_mc;
    if (h < CPU_THERMAL_RELEASE_HYST_MIN_MC) h = CPU_THERMAL_RELEASE_HYST_MIN_MC;
    if (h > CPU_THERMAL_RELEASE_HYST_MAX_MC) h = CPU_THERMAL_RELEASE_HYST_MAX_MC;
    return h;
}

/* Mainline Linux drivers/thermal/gov_step_wise.c get_target_state() with smooth release
 * (steps down by -1 per interval below trip-hyst to prevent 84C<->95C sawtooth, and steps up
 * if pegged steady at trip1). */
static inline int32_t stepwise_get_target(int32_t cur_state, int32_t upper, int32_t trend,
                                          uint8_t throttle, uint8_t severe, uint8_t initialized,
                                          int32_t old_target) {
    if (!initialized) {
        if (throttle) {
            int32_t nxt = cur_state + 1;
            return (nxt > upper) ? upper : nxt;
        }
        return THERMAL_NO_TARGET;
    }
    if (throttle) {
        if (trend > 0 || (severe && trend == 0)) {
            int32_t nxt = cur_state + 1;
            return (nxt > upper) ? upper : nxt;
        }
        if (trend < 0) {
            /* Never relax severe trip1 mitigation until temp drops below trip1-hyst. */
            if (severe) {
                return (cur_state > 0) ? cur_state : 1;
            }
            int32_t lo = (upper > 0) ? 1 : 0;
            int32_t nxt = cur_state - 1;
            if (nxt < lo) nxt = lo;
            if (nxt > upper) nxt = upper;
            return nxt;
        }
    } else if (trend <= 0) {
        if (cur_state > 1) return cur_state - 1;
        return THERMAL_NO_TARGET;
    }
    return old_target;
}

/* Hysteresis-aware step_wise target with a clean 3..4 C release band:
 *   - cur >= trip_mc: mitigation steps up (frequency down) while temperature
 *     is rising, or pegged steady on a severe trip; otherwise hold.
 *   - trip_mc - hyst <= cur < trip_mc (trip_active stays set): hold the
 *     current cooling level steady. This is the release hysteresis band that
 *     stops adjacent-OPP ping-pong under sustained gaming/video load.
 *   - cur < trip_mc - hyst (trip_active clear): smoothly release cooling by
 *     one level per interval (frequency up). */
static inline int32_t stepwise_get_target_hyst(int32_t cur_state, int32_t upper, int32_t trend,
                                                uint8_t trip_active, uint8_t severe,
                                                uint8_t initialized, int32_t old_target,
                                                int32_t cur_mc, int32_t trip_mc) {
    if (!initialized) {
        return stepwise_get_target(cur_state, upper, trend, trip_active, severe, 0U, old_target);
    }
    if (cur_mc >= trip_mc) {
        if (trend > 0 || (severe && trend == 0)) {
            int32_t nxt = cur_state + 1;
            return (nxt > upper) ? upper : nxt;
        }
        return old_target;
    }
    if (trip_active) {
        if (old_target > 0) return old_target;
        return (cur_state > 0) ? cur_state : 1;
    }
    return stepwise_get_target(cur_state, upper, trend, 0U, 0U, 1U, old_target);
}

/* Per-zone profile tracking also covers sensors skipped due to invalid samples.
 * Recompute both targets on a change, retaining the cluster's current cooling
 * as the starting point for any trip still active at the new thresholds. */
static inline void cpu_thermal_step_bias(CPU_TZ_STATE *st, uint32_t profile, int32_t cur,
                                         int32_t cur_st, int32_t upper, int32_t trip_bias_mc) {
    profile = cpu_thermal_profile_id(profile);
    const CPU_THERMAL_PROFILE *p = cpu_thermal_profile(profile);
    int32_t hyst_mc = cpu_thermal_release_hyst_mc(profile);
    int32_t trip0_mc = p->trip0_mc + trip_bias_mc;
    int32_t trip1_mc = p->trip1_mc + trip_bias_mc;
    if (trip0_mc < 70000) trip0_mc = 70000;
    if (trip1_mc < trip0_mc + 3000) trip1_mc = trip0_mc + 3000;
    uint8_t initialized = st->init && st->profile == profile && st->trip_bias_mc == trip_bias_mc;
    int32_t trend = (cur > st->prev_mc) - (cur < st->prev_mc);
    st->trip0_active = cur >= trip0_mc - (initialized && st->trip0_active ? hyst_mc : 0);
    st->trip1_active = cur >= trip1_mc - (initialized && st->trip1_active ? hyst_mc : 0);
    st->target0 = stepwise_get_target_hyst(cur_st, upper, trend, st->trip0_active, 0,
                                           initialized, st->target0, cur, trip0_mc);
    st->target1 = stepwise_get_target_hyst(cur_st, upper, trend, st->trip1_active,
                                           st->trip1_active, initialized, st->target1, cur,
                                           trip1_mc);
    st->prev_mc = cur;
    st->profile = (uint8_t)profile;
    st->trip_bias_mc = trip_bias_mc;
    st->init = 1;
}

static inline void cpu_thermal_step(CPU_TZ_STATE *st, uint32_t profile, int32_t cur,
                                    int32_t cur_st, int32_t upper) {
    cpu_thermal_step_bias(st, profile, cur, cur_st, upper, 0);
}
