#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../src/sm8550_perf_policy.h"
#include "../src/sm8550_thermal_policy.h"

static void test_ceiling(void) {
    /* AC: all domains at full ceiling; user ceiling bounds it; minimum 10%. */
    for (uint32_t d = 0; d <= PERF_DOMAIN_A720H; ++d) {
        assert(perf_effective_ceiling_pct(d, 0, 0, 0, 0, 100) == 100U);
        assert(perf_effective_ceiling_pct(d, 0, 0, 0, 0, 80) == 80U);
        assert(perf_effective_ceiling_pct(d, 0, 0, 0, 0, 0) == 100U);   /* 0 = default 100 */
        assert(perf_effective_ceiling_pct(d, 0, 0, 0, 0, 999) == 100U); /* invalid = default 100 */
        assert(perf_effective_ceiling_pct(d, 0, 0, 0, 0, 1) == 10U);
    }

    /* DC: Cortex-X4 keeps full 100% short-burst headroom, A720/A520 stay 85%. */
    assert(perf_domain_steady_ceiling_pct(PERF_DOMAIN_X4, 1, 0, 0) == 100U);
    assert(perf_domain_steady_ceiling_pct(PERF_DOMAIN_A720H, 1, 0, 0) == 85U);
    assert(perf_domain_steady_ceiling_pct(PERF_DOMAIN_A720L, 1, 0, 0) == 85U);
    assert(perf_domain_steady_ceiling_pct(PERF_DOMAIN_A520, 1, 0, 0) == 85U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_X4, 1, 0, 0, 0, 100) == 100U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A720H, 1, 0, 0, 0, 100) == 85U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A720L, 1, 0, 0, 0, 100) == 85U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A520, 1, 0, 0, 0, 100) == 85U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_X4, 1, 0, 0, 0, 80) == 80U);

    /* DC saver keeps 70% across all clusters, including X4. */
    for (uint32_t d = 1; d <= PERF_DOMAIN_A720H; ++d) {
        assert(perf_effective_ceiling_pct(d, 1, 1, 0, 0, 100) == 70U);
        assert(perf_effective_ceiling_pct(d, 0, 1, 0, 0, 100) == 100U); /* saver only matters on DC */
    }

    /* Display-off reporting floor is 10%; the strict idle-floor LUT index-0 lock
     * is enforced in compute_domain_max_idx()/vote_l3_from_clusters(). */
    for (uint32_t d = 0; d <= PERF_DOMAIN_A720H; ++d) {
        assert(perf_effective_ceiling_pct(d, 0, 0, 1, 0, 100) == PERF_OFF_CEIL_PCT);
        assert(perf_effective_ceiling_pct(d, 1, 0, 1, 100, 100) == PERF_OFF_CEIL_PCT);
        assert(perf_effective_ceiling_pct(d, 1, 1, 1, 100, 100) == PERF_OFF_CEIL_PCT);
        assert(perf_effective_ceiling_pct(d, 0, 0, 1, 200, 50) == PERF_OFF_CEIL_PCT);
    }

    /* Wake boost raises only clusters below the boost floor, respecting user cap. */
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A720H, 1, 0, 0, 100, 100) == 100U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A720H, 1, 0, 0, 90, 100) == 90U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A720H, 1, 0, 0, 50, 100) == 85U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A520, 1, 1, 0, 100, 100) == 100U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A520, 1, 1, 0, 75, 100) == 75U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A720H, 1, 0, 0, 100, 80) == 80U);
    assert(perf_effective_ceiling_pct(PERF_DOMAIN_A720H, 1, 0, 0, 200, 100) == 100U);
}

static void test_display_off_idle_floor_policy(void) {
    assert(PERF_OFF_CEIL_PCT == 10U);
    assert(PERF_OFF_IDLE_FLOOR_IDX == 0U);
    assert(perf_display_off_idle_lock(0) == 0);
    assert(perf_display_off_idle_lock(1) == 1);
    assert(perf_display_off_idle_lock(42) == 1);
    for (uint32_t d = 0U; d <= PERF_DOMAIN_A720H; ++d) {
        assert(perf_display_off_idle_idx(d) == PERF_OFF_IDLE_FLOOR_IDX);
        assert(perf_display_off_idle_idx(d) == 0U);
    }
}

static void test_wake_boost_profile(void) {
    assert(PERF_WAKE_BOOST_MS == 1200U);
    assert(PERF_WAKE_BOOST_HOLD_MS == 900U);
    assert(PERF_WAKE_BOOST_HOLD_MS < PERF_WAKE_BOOST_MS);

    for (uint32_t ms = 0; ms < PERF_WAKE_BOOST_HOLD_MS; ++ms) {
        assert(perf_wake_boost_floor_pct(ms) == 100U);
    }
    assert(perf_wake_boost_floor_pct(PERF_WAKE_BOOST_HOLD_MS) == 100U);
    assert(perf_wake_boost_floor_pct(1050U) == 50U);
    assert(perf_wake_boost_floor_pct(1199U) == 0U);
    assert(perf_wake_boost_floor_pct(PERF_WAKE_BOOST_MS) == 0U);
    assert(perf_wake_boost_floor_pct(2000U) == 0U);
    assert(perf_wake_boost_floor_pct(UINT32_MAX) == 0U);

    /* Boost timers are completely disabled while display is off. */
    assert(perf_wake_boost_floor_pct_gated(0U, 1) == 0U);
    assert(perf_wake_boost_floor_pct_gated(100U, 1) == 0U);
    assert(perf_wake_boost_floor_pct_gated(0U, 0) == 100U);
    assert(perf_wake_boost_floor_pct_gated(1050U, 0) == 50U);
    assert(perf_wake_boost_floor_pct_gated(PERF_WAKE_BOOST_MS, 0) == 0U);

    /* Monotonic non-increasing taper with no out-of-range values. */
    uint32_t prev = 100U;
    for (uint32_t ms = 0; ms <= 2000U; ++ms) {
        uint32_t v = perf_wake_boost_floor_pct(ms);
        assert(v <= prev);
        assert(v <= 100U);
        prev = v;
    }
    assert(prev == 0U);
}

static void test_tick_cadence(void) {
    assert(PERF_TICK_ACTIVE_MS == 25U);
    assert(perf_off_tick_ms(1) == 250U);
    assert(perf_off_tick_ms(0) == 500U);
    assert(perf_off_tick_ms(0) > perf_off_tick_ms(1));
    assert(perf_off_tick_ms(1) > PERF_TICK_ACTIVE_MS);
    assert(perf_off_tick_ms(0) >= 250U && perf_off_tick_ms(0) <= 500U);
    assert(perf_off_tick_ms(1) >= 250U && perf_off_tick_ms(1) <= 500U);
}

static void test_topology_guard(void) {
    for (uint32_t ncpu = 0; ncpu < PERF_MAX_CPUS; ++ncpu) {
        assert(!perf_topology_ready(ncpu));
    }
    assert(perf_topology_ready(PERF_MAX_CPUS));
    assert(perf_topology_ready(PERF_MAX_CPUS + 1U));
    assert(perf_topology_ready(64U));
}

static void test_scaling_math(void) {
    /* 50% util at 1.0 GHz -> 625 MHz request (cur_khz * util * 1.25). */
    assert(perf_schedutil_next_khz(1000000U, 3187200U, 3187200U, 50U) == 625000U);
    assert(perf_schedutil_next_khz(1000000U, 3187200U, 3187200U, 0U) == 0U);

    /* >= 90% saturates immediately to the cap. */
    assert(perf_schedutil_next_khz(307200U, 3187200U, 3187200U, 90U) == 3187200U);
    assert(perf_schedutil_next_khz(307200U, 3187200U, 3187200U, 100U) == 3187200U);

    /* 75..89% takes max(cur*1.75, max/2), then clamps to cap. */
    assert(perf_schedutil_next_khz(307200U, 3187200U, 3187200U, 75U) == 1593600U);
    assert(perf_schedutil_next_khz(307200U, 3187200U, 1000000U, 75U) == 1000000U);
    assert(perf_schedutil_next_khz(2000000U, 3187200U, 3187200U, 80U) == 3187200U);
    assert(perf_schedutil_next_khz(1000000U, 3187200U, 3187200U, 74U) == 925000U);

    /* Cap always bounds next_khz, even on saturation. */
    assert(perf_schedutil_next_khz(1000000U, 3187200U, 2000000U, 95U) == 2000000U);

    /* Top LUT row must not overflow the 32-bit intermediate. */
    assert(perf_schedutil_next_khz(3302400U, 3302400U, 3302400U, 85U) == 3302400U);
}

static void test_burst_and_ema(void) {
    assert(perf_burst_blend_util(20U, 80U) == 80U);
    assert(perf_burst_blend_util(60U, 70U) == 60U); /* <75% burst never raises util */
    assert(perf_burst_blend_util(60U, 74U) == 60U);
    assert(perf_burst_blend_util(60U, 75U) == 75U);
    assert(perf_burst_blend_util(60U, 40U) == 40U);
    assert(perf_burst_blend_util(20U, 10U) == 10U);
    assert(perf_burst_blend_util(80U, 50U) == 50U);
    assert(perf_burst_blend_util(80U, 74U) == 74U);
    assert(perf_burst_blend_util(0U, 0U) == 0U);

    /* Instant upward attack; 2x fast release below 15%; smooth 3:1 decay otherwise. */
    assert(perf_ema_update(500000U, 1500000U, 10U) == 1500000U);
    assert(perf_ema_update(1000000U, 500000U, 0U) == 750000U);
    assert(perf_ema_update(1000000U, 500000U, 14U) == 750000U);
    assert(perf_ema_update(1000000U, 500000U, 15U) == 875000U);
    assert(perf_ema_update(1000000U, 500000U, 50U) == 875000U);
    assert(perf_ema_update(1000000U, 1000000U, 50U) == 1000000U);
}

static void test_thermal_policy(void) {
    assert(cpu_thermal_profile_id(0U) == 0U);
    assert(cpu_thermal_profile_id(1U) == 1U);
    assert(cpu_thermal_profile_id(2U) == 2U);
    assert(cpu_thermal_profile_id(3U) == 0U);
    assert(cpu_thermal_profile_id(UINT32_MAX) == 0U);

    const CPU_THERMAL_PROFILE *c = cpu_thermal_profile(0U);
    const CPU_THERMAL_PROFILE *b = cpu_thermal_profile(1U);
    const CPU_THERMAL_PROFILE *a = cpu_thermal_profile(2U);
    assert(c->trip0_mc == 90000 && c->trip1_mc == 95000 && c->hyst_mc == 3000);
    assert(b->trip0_mc == 95000 && b->trip1_mc == 100000 && b->hyst_mc == 3500);
    assert(a->trip0_mc == 100000 && a->trip1_mc == 105000 && a->hyst_mc == 4000);
    assert(CPU_THERMAL_RELEASE_HYST_MIN_MC == 3000);
    assert(CPU_THERMAL_RELEASE_HYST_MAX_MC == 4000);
    for (uint32_t p = 0U; p <= 2U; ++p) {
        int32_t h = cpu_thermal_release_hyst_mc(p);
        assert(h >= CPU_THERMAL_RELEASE_HYST_MIN_MC);
        assert(h <= CPU_THERMAL_RELEASE_HYST_MAX_MC);
        assert(h == cpu_thermal_profile(p)->hyst_mc);
    }

    CPU_TZ_STATE st = {0};
    cpu_thermal_step(&st, 0U, 89999, 0, 12);
    assert(!st.trip0_active && !st.trip1_active && st.target0 == THERMAL_NO_TARGET);
    cpu_thermal_step(&st, 0U, 90000, 0, 12);
    assert(st.trip0_active && !st.trip1_active && st.target0 == 1);
    cpu_thermal_step(&st, 0U, 88000, 1, 12); /* inside 3 C release hysteresis band */
    assert(st.trip0_active && st.target0 == 1);
    cpu_thermal_step(&st, 0U, 87000, 1, 12); /* release boundary still active */
    assert(st.trip0_active && st.target0 == 1);
    cpu_thermal_step(&st, 0U, 86999, 1, 12); /* below trip0 - hyst */
    assert(!st.trip0_active && st.target0 == THERMAL_NO_TARGET);

    cpu_thermal_step(&st, 0U, 95000, 0, 12);
    assert(st.trip1_active && st.target1 == 1);
    cpu_thermal_step(&st, 0U, 95000, 1, 12); /* severe trip steps up */
    assert(st.trip1_active && st.target1 == 2);
    cpu_thermal_step(&st, 0U, 92000, 2, 12); /* trip1 - hyst stays active, holds steady */
    assert(st.trip1_active && st.target1 == 2);
    cpu_thermal_step(&st, 0U, 91999, 2, 12); /* releases severe by one step */
    assert(!st.trip1_active && st.target1 == 1);

    /* Battery mode lowers trips by 5C; trips clamp at >= 70C / trip0+3C. */
    CPU_TZ_STATE bst = {0};
    cpu_thermal_step_bias(&bst, 0U, 84000, 0, 10, -5000);
    assert(!bst.trip0_active && !bst.trip1_active);
    cpu_thermal_step_bias(&bst, 0U, 86000, 0, 10, -5000);
    assert(bst.trip0_active && !bst.trip1_active && bst.target0 == 1);
    cpu_thermal_step_bias(&bst, 0U, 91000, 1, 10, -5000);
    assert(bst.trip1_active && bst.target1 == 2);

    CPU_TZ_STATE clamped = {0};
    cpu_thermal_step_bias(&clamped, 0U, 60000, 0, 10, -50000);
    assert(!clamped.trip0_active && !clamped.trip1_active);
    /* Profile switch keeps cooling state and re-applies active trips. */
    CPU_TZ_STATE sw = {0};
    cpu_thermal_step(&sw, 0U, 98000, 0, 10);
    assert(sw.trip1_active);
    cpu_thermal_step(&sw, 1U, 98000, 1, 10);
    assert(sw.trip0_active && !sw.trip1_active && sw.target1 == THERMAL_NO_TARGET);
}

static void test_thermal_release_hysteresis_no_ping_pong(void) {
    /* Cooling level established at trip0 then oscillating inside the 3 C
     * release band (87..90 C) must hold target0 steady: no clock ping-pong. */
    CPU_TZ_STATE st = {0};
    cpu_thermal_step(&st, 0U, 90000, 0, 12);
    assert(st.trip0_active && st.target0 == 1);
    for (int i = 0; i < 40; ++i) {
        int32_t temp = (i & 1) ? 88500 : 89500; /* both inside band, below trip0 */
        cpu_thermal_step(&st, 0U, temp, 1, 12);
        assert(st.trip0_active && st.target0 == 1 && st.target1 == THERMAL_NO_TARGET);
    }
    cpu_thermal_step(&st, 0U, 86999, 1, 12);
    assert(!st.trip0_active && st.target0 == THERMAL_NO_TARGET);

    /* Direct hysteresis helper: higher cooling levels hold across band wobble
     * and only step down once temperature drops below trip - hyst. */
    int32_t t = stepwise_get_target_hyst(3, 12, 1, 1, 0, 1, 3, 90000, 90000);
    assert(t == 4);
    for (int i = 0; i < 20; ++i) {
        int32_t trend = (i & 1) ? -1 : 1;
        int32_t temp = (i & 1) ? 87500 : 89500;
        int32_t nxt = stepwise_get_target_hyst(4, 12, trend, 1, 0, 1, t, temp, 90000);
        assert(nxt == t && nxt == 4);
    }
    assert(stepwise_get_target_hyst(4, 12, -1, 0, 0, 1, 4, 86999, 90000) == 3);
    assert(stepwise_get_target_hyst(1, 12, -1, 0, 0, 1, 1, 86999, 90000) == THERMAL_NO_TARGET);
    /* Clean 3..4 C separation between step-up (trip) and release thresholds. */
    for (uint32_t p = 0U; p <= 2U; ++p) {
        int32_t h = cpu_thermal_release_hyst_mc(p);
        int32_t trip0 = cpu_thermal_profile(p)->trip0_mc;
        CPU_TZ_STATE hs = {0};
        cpu_thermal_step(&hs, p, trip0 - 1, 0, 12);
        assert(!hs.trip0_active);
        cpu_thermal_step(&hs, p, trip0, 0, 12);
        assert(hs.trip0_active);
        cpu_thermal_step(&hs, p, trip0 - h, 1, 12);
        assert(hs.trip0_active);
        cpu_thermal_step(&hs, p, trip0 - h - 1, 1, 12);
        assert(!hs.trip0_active);
    }
}

static void test_profile_caps(void) {
    /* Exact per-profile ALL-DOMAIN ceilings (D0 L3, D1 A520, D2 A720-L, D3 X4, D4 A720-H). */
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_L3) == 1017600U);
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_A520) == 1478400U);
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_A720L) == 1651200U);
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_X4) == 1651200U);
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_A720H) == 1785600U);

    assert(perf_profile_domain_cap_khz(1U, PERF_DOMAIN_L3) == 1555200U);
    assert(perf_profile_domain_cap_khz(1U, PERF_DOMAIN_A520) == 1958400U);
    assert(perf_profile_domain_cap_khz(1U, PERF_DOMAIN_A720L) == 2265600U);
    assert(perf_profile_domain_cap_khz(1U, PERF_DOMAIN_X4) == 2649600U);
    assert(perf_profile_domain_cap_khz(1U, PERF_DOMAIN_A720H) == 2457600U);

    /* Strict monotonic Profile 0 < Profile 1 < Profile 2 (uncapped) across all 5 domains. */
    for (uint32_t d = 0U; d <= PERF_DOMAIN_A720H; ++d) {
        uint32_t c0 = perf_profile_domain_cap_khz(0U, d);
        uint32_t c1 = perf_profile_domain_cap_khz(1U, d);
        uint32_t c2 = perf_profile_domain_cap_khz(2U, d);
        assert(c0 > 0U && c1 > c0 && c2 == 0U);
        assert(perf_profile_domain_cap_khz(3U, d) == c0);
        assert(perf_profile_domain_cap_khz(UINT32_MAX, d) == c0);
    }
    assert(perf_profile_domain_cap_khz(0U, 5U) == 0U);

    /* Low-profile ceilings stay above known SM8650 domain minimum OPPs. */
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_L3) >= 307200U);
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_A520) >= 307200U);
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_A720L) >= 460800U);
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_X4) >= 480000U);
    assert(perf_profile_domain_cap_khz(0U, PERF_DOMAIN_A720H) >= 460800U);
}

static void test_cap_idx_snapping(void) {
    static const uint32_t lut[] = { 307200U, 1017600U, 1651200U, 3187200U };
    assert(perf_cap_idx_ascending(lut, 4U, 3U, 0U) == 3U);
    assert(perf_cap_idx_ascending(lut, 4U, 3U, 307200U) == 0U);
    assert(perf_cap_idx_ascending(lut, 4U, 3U, 1017600U) == 1U);
    assert(perf_cap_idx_ascending(lut, 4U, 3U, 1200000U) == 1U);
    assert(perf_cap_idx_ascending(lut, 4U, 3U, 2000000U) == 2U);
    assert(perf_cap_idx_ascending(lut, 4U, 3U, 3400000U) == 3U);
    /* Never below domain min_khz even when cap < min. */
    assert(perf_cap_idx_ascending(lut, 4U, 3U, 100000U) == 0U);
    assert(perf_cap_idx_ascending(lut, 4U, 2U, 3400000U) == 2U);
    assert(perf_cap_idx_ascending(lut, 4U, 99U, 3400000U) == 3U);
    assert(perf_cap_idx_ascending(lut, 0U, 3U, 3400000U) == 0U);
}

static void test_profile0_governor(void) {
    const uint32_t max_khz = 3302400U, cap_khz = 1651200U;
    assert(perf_schedutil_next_khz_profile(0U, 1000000U, max_khz, cap_khz, 50U) == 575000U);
    assert(perf_schedutil_next_khz_profile(2U, 1000000U, max_khz, cap_khz, 50U) == 625000U);
    assert(perf_schedutil_next_khz_profile(1U, 1000000U, max_khz, cap_khz, 50U) == 625000U);
    assert(perf_schedutil_next_khz_profile(0U, 1000000U, max_khz, cap_khz, 90U) < cap_khz);
    assert(perf_schedutil_next_khz_profile(2U, 1000000U, max_khz, cap_khz, 90U) == cap_khz);
    assert(perf_schedutil_next_khz_profile(0U, 1000000U, max_khz, cap_khz, 95U) == cap_khz);
    assert(perf_schedutil_next_khz_profile(0U, 307200U, max_khz, cap_khz, 80U) == 825600U);
    assert(perf_schedutil_next_khz_profile(0U, 2000000U, max_khz, cap_khz, 100U) == cap_khz);
    assert(perf_schedutil_next_khz_profile(5U, 1000000U, max_khz, cap_khz, 50U) == 575000U);

    /* Profile 0 releases EMA faster downward; profiles 1/2 keep 3:1 decay. */
    assert(perf_ema_update_profile(0U, 1000000U, 500000U, 50U) == 625000U);
    assert(perf_ema_update_profile(2U, 1000000U, 500000U, 50U) == 875000U);
    assert(perf_ema_update_profile(0U, 1000000U, 500000U, 20U) == 500000U);
    assert(perf_ema_update_profile(2U, 1000000U, 500000U, 20U) == 875000U);
    assert(perf_ema_update_profile(0U, 500000U, 900000U, 50U) == 900000U);
    assert(perf_ema_update_profile(1U, 1000000U, 500000U, 50U) == 875000U);
    /* Top-row EMA arithmetic must not overflow 32-bit. */
    assert(perf_ema_update(3302400U, 3000000U, 50U) == 3226800U);
    assert(perf_ema_update_profile(0U, 3302400U, 3000000U, 50U) == 3075600U);
}

int main(void) {
    test_ceiling();
    test_display_off_idle_floor_policy();
    test_profile_caps();
    test_cap_idx_snapping();
    test_profile0_governor();
    test_wake_boost_profile();
    test_tick_cadence();
    test_topology_guard();
    test_scaling_math();
    test_burst_and_ema();
    test_thermal_policy();
    test_thermal_release_hysteresis_no_ping_pong();
    puts("SM8650 Perf policy (ceilings/profile-caps/boost/tick/topology/scaling/thermal/display-off) passed");
    return 0;
}