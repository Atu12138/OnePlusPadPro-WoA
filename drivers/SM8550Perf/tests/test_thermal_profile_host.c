#include <assert.h>
#include <stdio.h>
#include "../src/sm8550_thermal_policy.h"
#include "../src/sm8550_perf_policy.h"

static void test_profile(uint32_t id, int32_t trip0, int32_t trip1, int32_t hyst) {
    const CPU_THERMAL_PROFILE *p = cpu_thermal_profile(id);
    assert(p->trip0_mc == trip0 && p->trip1_mc == trip1 && p->trip1_mc <= 105000);
    assert(p->hyst_mc == hyst);

    CPU_TZ_STATE st = {0};
    cpu_thermal_step(&st, id, trip0 - 1, 0, 12);
    assert(!st.trip0_active && !st.trip1_active && st.target0 == THERMAL_NO_TARGET);
    cpu_thermal_step(&st, id, trip0, 0, 12);
    assert(st.trip0_active && st.target0 == 1);
    cpu_thermal_step(&st, id, trip0 - hyst, 1, 12);
    assert(st.trip0_active && st.target0 == 1);
    cpu_thermal_step(&st, id, trip0 - hyst - 1, 1, 12);
    assert(!st.trip0_active && st.target0 == THERMAL_NO_TARGET);

    for (int32_t best = 1; best < 40; ++best) {
        cpu_thermal_step(&st, id, trip1 - 1, 0, best);
        assert(st.trip0_active && !st.trip1_active);
        for (int32_t cool = 0; cool <= best; ++cool) {
            cpu_thermal_step(&st, id, trip1, cool, best);
            assert(st.trip1_active && st.target1 == (cool < best ? cool + 1 : best));
        }
        cpu_thermal_step(&st, id, trip1 - hyst, best, best);
        assert(st.trip1_active && st.target1 == best);
        cpu_thermal_step(&st, id, trip1 - hyst - 1, best, best);
        assert(!st.trip1_active && st.trip0_active);
        assert(st.target1 == (best > 1 ? best - 1 : THERMAL_NO_TARGET));
    }
}

static void test_switch(void) {
    CPU_TZ_STATE st = {0};
    cpu_thermal_step(&st, 0, 98000, 0, 10);
    assert(st.trip1_active);
    /* Both temperatures lie inside the new hysteresis bands. */
    cpu_thermal_step(&st, 1, 98000, 1, 10);
    assert(st.trip0_active && !st.trip1_active && st.target1 == THERMAL_NO_TARGET);
    cpu_thermal_step(&st, 2, 98000, 2, 10);
    assert(!st.trip0_active && !st.trip1_active && st.target0 == THERMAL_NO_TARGET);
    cpu_thermal_step(&st, 0, 98000, 0, 10);
    assert(st.trip0_active && st.trip1_active && st.target1 == 1);
    cpu_thermal_step(&st, 2, 105000, 10, 10);
    assert(st.trip1_active && st.target1 == 10);
    cpu_thermal_step(&st, UINT32_MAX, 96000, 10, 10);
    assert(st.profile == 0 && st.trip1_active && st.target1 == 10);
}

static void test_bias(void) {
    CPU_TZ_STATE st = {0};
    /* Battery mode lowers Conservative trip0 90C -> 85C and trip1 95C -> 90C. */
    cpu_thermal_step_bias(&st, 0, 84000, 0, 10, -5000);
    assert(!st.trip0_active && !st.trip1_active);
    cpu_thermal_step_bias(&st, 0, 86000, 0, 10, -5000);
    assert(st.trip0_active && !st.trip1_active && st.target0 == 1);
    cpu_thermal_step_bias(&st, 0, 91000, 1, 10, -5000);
    assert(st.trip1_active && st.target1 == 2);
}

static void test_hysteresis_no_ping_pong(void) {
    /* All profiles expose a clean 3..4 C release hysteresis band. */
    for (uint32_t id = 0U; id <= 2U; ++id) {
        const CPU_THERMAL_PROFILE *p = cpu_thermal_profile(id);
        int32_t h = cpu_thermal_release_hyst_mc(id);
        assert(h >= 3000 && h <= 4000);
        assert(h == p->hyst_mc);
        int32_t trip0 = p->trip0_mc;

        /* Oscillate inside the release band below trip0: target must hold
         * steady (no step-down/step-up ping-pong). */
        CPU_TZ_STATE st = {0};
        cpu_thermal_step(&st, id, trip0 - 1, 0, 12);
        cpu_thermal_step(&st, id, trip0, 0, 12);
        assert(st.trip0_active && st.target0 == 1);
        for (int i = 0; i < 32; ++i) {
            int32_t temp = (i & 1) ? trip0 - h : trip0 - 1;
            cpu_thermal_step(&st, id, temp, 1, 12);
            assert(st.trip0_active && st.target0 == 1);
        }
        /* Only below trip0 - h does cooling release by one step. */
        cpu_thermal_step(&st, id, trip0 - h - 1, 1, 12);
        assert(!st.trip0_active && st.target0 == THERMAL_NO_TARGET);

        /* Higher cooling level (4) also holds throughout the band wobble. */
        int32_t t = stepwise_get_target_hyst(3, 12, 1, 1, 0, 1, 3, trip0, trip0);
        assert(t == 4);
        for (int i = 0; i < 32; ++i) {
            int32_t trend = (i & 1) ? -1 : 1;
            int32_t temp = (i & 1) ? trip0 - h : trip0 - 1;
            int32_t nxt = stepwise_get_target_hyst(4, 12, trend, 1, 0, 1, t, temp, trip0);
            assert(nxt == 4);
        }
        assert(stepwise_get_target_hyst(4, 12, -1, 0, 0, 1, 4, trip0 - h - 1, trip0) == 3);
        assert(stepwise_get_target_hyst(1, 12, -1, 0, 0, 1, 1, trip0 - h - 1, trip0) == THERMAL_NO_TARGET);
    }
}

static void test_profile_caps_monotonic(void) {
    /* ThermalProfile v2.5.0.0 ceilings preserved 100% across D0 L3 + all 4 CPU
     * domains: Profile 0 < Profile 1 < Profile 2 (uncapped). */
    static const uint32_t caps[2][5] = {
        { 1017600U, 1478400U, 1651200U, 1651200U, 1785600U },
        { 1555200U, 1958400U, 2265600U, 2649600U, 2457600U },
    };
    for (uint32_t d = 0U; d < 5U; ++d) {
        uint32_t c0 = perf_profile_domain_cap_khz(0U, d);
        uint32_t c1 = perf_profile_domain_cap_khz(1U, d);
        uint32_t c2 = perf_profile_domain_cap_khz(2U, d);
        assert(c0 == caps[0][d] && c1 == caps[1][d] && c2 == 0U);
        assert(c0 > 0U && c1 > c0);
    }
}

int main(void) {
    test_profile(0, 90000, 95000, 3000);
    test_profile(1, 95000, 100000, 3500);
    test_profile(2, 100000, 105000, 4000);
    test_profile(3, 90000, 95000, 3000);
    test_profile(UINT32_MAX, 90000, 95000, 3000);
    test_switch();
    test_bias();
    test_hysteresis_no_ping_pong();
    test_profile_caps_monotonic();
    puts("CPU thermal profiles passed");
    return 0;
}
