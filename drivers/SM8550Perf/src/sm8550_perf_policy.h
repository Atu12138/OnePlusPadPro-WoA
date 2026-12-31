#pragma once

/* SM8650 (OPD2404 / caihong) EPSS performance policy math.
 * Pure integer helpers shared by SM8550Perf.c and host unit tests. */

#include <stdint.h>

/* EPSS domains: D0=L3, D1=A520(0..1), D2=A720-L(5..6), D3=X4(7), D4=A720-H(2..4). */
#define PERF_DOMAIN_L3      0U
#define PERF_DOMAIN_A520    1U
#define PERF_DOMAIN_A720L   2U
#define PERF_DOMAIN_X4      3U
#define PERF_DOMAIN_A720H   4U

#define PERF_MAX_CPUS       8U

#define PERF_CEIL_AC_PCT          100U
#define PERF_DC_CEIL_PCT           85U
#define PERF_DC_PRIME_CEIL_PCT    100U
#define PERF_DC_SAVER_CEIL_PCT     70U
#define PERF_OFF_CEIL_PCT          10U
#define PERF_OFF_IDLE_FLOOR_IDX     0U

#define PERF_TICK_ACTIVE_MS        25U
#define PERF_TICK_OFF_BUSY_MS     250U
#define PERF_TICK_OFF_IDLE_MS     500U

#define PERF_WAKE_BOOST_MS       1200U
#define PERF_WAKE_BOOST_HOLD_MS   900U

/* Display-wake boost floor (% of top requestable OPP):
 * full 100% for 0.9 s, then linear decay to 0% across the final 0.3 s (1.2 s total). */
static inline uint32_t perf_wake_boost_floor_pct(uint32_t elapsed_ms) {
    if (elapsed_ms >= PERF_WAKE_BOOST_MS) return 0U;
    if (elapsed_ms < PERF_WAKE_BOOST_HOLD_MS) return 100U;
    const uint32_t ramp = PERF_WAKE_BOOST_MS - PERF_WAKE_BOOST_HOLD_MS;
    uint32_t rem = PERF_WAKE_BOOST_MS - elapsed_ms; /* 1..ramp */
    return (rem * 100U) / ramp;
}

/* Wake boost timers are disabled entirely while the display is off so the
 * strict idle-floor lock can never be lifted by a stale boost window. */
static inline uint32_t perf_wake_boost_floor_pct_gated(uint32_t elapsed_ms, int display_off) {
    if (display_off) return 0U;
    return perf_wake_boost_floor_pct(elapsed_ms);
}

/* Display-off / S0ix strict idle floor: all 5 EPSS domains (D0 L3 + 4 CPU
 * clusters) are pinned to their lowest safe OPP (LUT index 0). Percentage
 * ceilings and wake boost are bypassed while this lock is active. */
static inline int perf_display_off_idle_lock(int display_off) {
    return display_off ? 1 : 0;
}

static inline uint32_t perf_display_off_idle_idx(uint32_t domain) {
    (void)domain;
    return PERF_OFF_IDLE_FLOOR_IDX;
}

/* Steady per-domain ceiling before user ceiling and wake boost:
 * AC = 100%; DC = X4 100% (snappy foreground bursts) and A720/A520 85%;
 * DC saver = 70% all; display-off = reporting floor 10% (compute_domain_max_idx
 * enforces the strict LUT index-0 idle floor instead). */
static inline uint32_t perf_domain_steady_ceiling_pct(uint32_t domain, int on_battery,
                                                      int power_saver, int display_off) {
    if (display_off) return PERF_OFF_CEIL_PCT;
    if (!on_battery) return PERF_CEIL_AC_PCT;
    if (power_saver) return PERF_DC_SAVER_CEIL_PCT;
    return (domain == PERF_DOMAIN_X4) ? PERF_DC_PRIME_CEIL_PCT : PERF_DC_CEIL_PCT;
}

/* ThermalProfile whole-system frequency ceilings in kHz (0 = uncapped),
 * indexed by PERF_DOMAIN_* (D0 L3, D1 A520, D2 A720-L, D3 X4, D4 A720-H):
 *   Profile 0 静音省电: low-voltage sweet spot across ALL CPU clusters + L3
 *   Profile 1 性能均衡: daily balanced ceilings across ALL CPU clusters + L3
 *   Profile 2 增强狂暴: fully uncapped (full SM8650 max OPPs)
 * Values are upper bounds: compute_domain_max_idx() / vote_l3_from_clusters()
 * snap each ceiling down to the domain's real EPSS LUT OPP (never below min). */
static inline uint32_t perf_profile_domain_cap_khz(uint32_t profile, uint32_t domain) {
    static const uint32_t kProfileCaps[3][5] = {
        /* D0 L3      D1 A520    D2 A720-L  D3 X4      D4 A720-H */
        { 1017600U, 1478400U, 1651200U, 1651200U, 1785600U }, /* 0: 静音省电 */
        { 1555200U, 1958400U, 2265600U, 2649600U, 2457600U }, /* 1: 性能均衡 */
        {       0U,       0U,       0U,       0U,       0U }, /* 2: 增强狂暴 */
    };
    if (profile >= 3U) profile = 0U;
    if (domain >= 5U) return 0U;
    return kProfileCaps[profile][domain];
}

/* Highest legal EPSS LUT index whose kHz is <= cap_khz.
 * lut_khz[] is ascending; cap_khz == 0 means uncapped -> best.
 * Never returns below index 0 (domain min_khz). */
static inline uint32_t perf_cap_idx_ascending(const uint32_t *lut_khz, uint32_t count,
                                              uint32_t best, uint32_t cap_khz) {
    if (count == 0U) return 0U;
    if (best >= count) best = count - 1U;
    if (cap_khz == 0U) return best;
    uint32_t idx = 0U;
    for (uint32_t i = 0U; i <= best; i++) {
        if (lut_khz[i] <= cap_khz) idx = i;
        else break;
    }
    return idx;
}

/* Effective ceiling for one domain: steady mode + temporary wake boost floor,
 * multiplied by the user ceiling and clamped to at least 10%. Boost is
 * ignored while display_off (strict LUT index-0 idle floor). */
static inline uint32_t perf_effective_ceiling_pct(uint32_t domain, int on_battery, int power_saver,
                                                  int display_off, uint32_t boost_floor_pct,
                                                  uint32_t user_ceiling_pct) {
    uint32_t user = (user_ceiling_pct == 0U || user_ceiling_pct > 100U) ? 100U : user_ceiling_pct;
    uint32_t mode = perf_domain_steady_ceiling_pct(domain, on_battery, power_saver, display_off);
    uint32_t boost = display_off ? 0U : ((boost_floor_pct > 100U) ? 100U : boost_floor_pct);
    if (boost > mode) mode = boost;
    uint32_t pct = (mode * user) / 100U;
    if (pct < 10U) pct = 10U;
    return pct;
}

/* Display-off active-S0 worker cadence: 250 ms while any cluster is above idle,
 * 500 ms once all clusters have dropped to idle OPP. */
static inline uint32_t perf_off_tick_ms(int any_cluster_busy) {
    return any_cluster_busy ? PERF_TICK_OFF_BUSY_MS : PERF_TICK_OFF_IDLE_MS;
}

/* Early boot / CPU hot-add: only aggregate schedutil across all 8 CPUs.
 * Partial enumeration must hold ceiling instead of pinning unseen clusters to min. */
static inline int perf_topology_ready(uint32_t ncpu) {
    return ncpu >= PERF_MAX_CPUS ? 1 : 0;
}

static inline uint32_t perf_burst_blend_util(uint32_t raw_u, uint32_t burst_u) {
    uint32_t eff_u = raw_u;
    if (burst_u >= 75U) {
        if (burst_u > eff_u) eff_u = burst_u;
    } else if (burst_u < eff_u) {
        eff_u = burst_u;
    }
    return eff_u;
}

static inline uint32_t perf_schedutil_next_khz(uint32_t cur_khz, uint32_t max_khz,
                                               uint32_t cap_khz, uint32_t eff_u) {
    uint32_t next_khz = (uint32_t)(((uint64_t)cur_khz * (uint64_t)eff_u * 125ULL) / 10000ULL);
    if (eff_u >= 90U) {
        next_khz = cap_khz;
    } else if (eff_u >= 75U) {
        uint32_t step_up = (uint32_t)(((uint64_t)cur_khz * 175ULL) / 100ULL);
        uint32_t mid = max_khz / 2U;
        if (step_up < mid) step_up = mid;
        if (next_khz < step_up) next_khz = step_up;
    }
    if (next_khz > cap_khz) next_khz = cap_khz;
    return next_khz;
}

static inline uint32_t perf_ema_update(uint32_t ema_khz, uint32_t next_khz, uint32_t eff_u) {
    if (next_khz >= ema_khz) return next_khz;
    if (eff_u < 15U) return (ema_khz + next_khz) / 2U;
    return (uint32_t)(((uint64_t)ema_khz * 3ULL + (uint64_t)next_khz) / 4ULL);
}

/* Profile 0 (静音省电) trims upward aggressiveness (1.15x vs 1.25x util ramp,
 * saturation at >=95% vs >=90%, cap-relative step-up floor) and releases
 * faster on load drop. Profiles 1/2 keep the standard schedutil ramp. */
static inline uint32_t perf_schedutil_next_khz_profile(uint32_t profile, uint32_t cur_khz,
                                                       uint32_t max_khz, uint32_t cap_khz,
                                                       uint32_t eff_u) {
    if (profile >= 3U) profile = 0U;
    if (profile != 0U) return perf_schedutil_next_khz(cur_khz, max_khz, cap_khz, eff_u);
    uint32_t next_khz = (uint32_t)(((uint64_t)cur_khz * (uint64_t)eff_u * 115ULL) / 10000ULL);
    if (eff_u >= 95U) {
        next_khz = cap_khz;
    } else if (eff_u >= 80U) {
        uint32_t step_up = (uint32_t)(((uint64_t)cur_khz * 150ULL) / 100ULL);
        uint32_t mid = cap_khz / 2U;
        if (step_up < mid) step_up = mid;
        if (next_khz < step_up) next_khz = step_up;
    }
    if (next_khz > cap_khz) next_khz = cap_khz;
    return next_khz;
}

static inline uint32_t perf_ema_update_profile(uint32_t profile, uint32_t ema_khz,
                                               uint32_t next_khz, uint32_t eff_u) {
    if (profile >= 3U) profile = 0U;
    if (next_khz >= ema_khz) return next_khz;
    if (profile == 0U) {
        if (eff_u < 30U) return next_khz;
        return (uint32_t)(((uint64_t)ema_khz + (uint64_t)next_khz * 3ULL) / 4ULL);
    }
    return perf_ema_update(ema_khz, next_khz, eff_u);
}