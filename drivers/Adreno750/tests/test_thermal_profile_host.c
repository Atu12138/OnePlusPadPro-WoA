#include <assert.h>
#include <stdio.h>
#include "../src/a740_sched.h"

static void test_profile(uint32_t id, int32_t trip0, int32_t trip1, int32_t hyst, uint32_t cap)
{
    const A740_GPU_THERMAL_PROFILE *p = A740GpuThermalGetProfile(id);
    assert(p->trip0_mc == trip0 && p->trip1_mc == trip1 && p->trip1_mc <= 105000);
    assert(p->hyst_mc == hyst && p->trip0_max_cool == cap);

    A740_GPU_THERMAL_STATE st;
    uint32_t cool;
    A740GpuThermalReset(&st);
    assert(!A740GpuThermalStepProfile(&st, trip0 - 1, 0, id, &cool));
    assert(!st.trip0_active && cool == 0);
    for (uint32_t i = 0; i < 9; ++i) {
        assert(A740GpuThermalStepProfile(&st, trip0 + (int32_t)i * 500, (i + 1) * 100, id, &cool));
        assert(st.trip0_active && !st.trip1_active && cool == (i < cap ? i + 1 : cap));
    }
    A740GpuThermalStepProfile(&st, trip0 - hyst, 901, id, &cool);
    assert(st.trip0_active && cool == cap);
    A740GpuThermalStepProfile(&st, trip0 - hyst - 1, 902, id, &cool);
    assert(!st.trip0_active && cool == cap);

    A740GpuThermalReset(&st);
    A740GpuThermalStepProfile(&st, trip1 - 1, 0, id, &cool);
    assert(!st.trip1_active && cool == 1);
    A740GpuThermalStepProfile(&st, trip1, 99, id, &cool);
    assert(st.trip1_active && cool == 1);
    for (uint32_t i = 1; i <= 10; ++i) {
        A740GpuThermalStepProfile(&st, trip1, i * 100, id, &cool);
        assert(st.trip1_active && cool == i + 1);
    }
    assert(cool == A740_GPU_MAX_COOL_STATE && cool == 11);
    A740GpuThermalStepProfile(&st, trip1 - hyst, 1101, id, &cool);
    assert(st.trip1_active);
    A740GpuThermalStepProfile(&st, trip1 - hyst - 1, 1102, id, &cool);
    assert(!st.trip1_active && st.trip0_active);
}

static void test_switch(void)
{
    A740_GPU_THERMAL_STATE st;
    uint32_t cool;
    A740GpuThermalReset(&st);
    /* Ramp profile 2 (95/100 C) at 102 C -> trip1 active, cool steps 1..7 */
    for (unsigned i = 0; i < 7; ++i)
        A740GpuThermalStepProfile(&st, 102000, i * 100, 2, &cool);
    assert(cool == 7 && st.trip1_active);
    /* Switch to profile 1 (90/95 C) at 99 C -> trip1 still active, cool preserved */
    A740GpuThermalStepProfile(&st, 99000, 701, 1, &cool);
    assert(st.trip1_active && cool == 8); /* profile switch keeps trip1 active; one step (101 ms) -> +1 */
    /* Switch back to profile 2 at 99 C: exact trip re-eval -> trip0 only, clamps cool to 2 */
    A740GpuThermalStepProfile(&st, 99000, 702, 2, &cool);
    assert(st.trip0_active && !st.trip1_active && cool == 2);
    /* Default profile 0 (95/105 C) at 99 C -> trip0 only; cool 2 <= trip0_max_cool=5 preserved */
    A740GpuThermalStep(&st, 99000, 703, &cool);
    assert(st.profile == 0 && st.trip0_active && !st.trip1_active && cool == 2);
    /* Below trip0 hysteresis boundary (95-5=90 C) -> both trips clear and cool relaxes */
    A740GpuThermalStepProfile(&st, 89999, 803, 0, &cool);
    assert(!st.trip0_active && !st.trip1_active && cool == 1);
    A740GpuThermalStepProfile(&st, 89999, 903, 0, &cool);
    assert(cool == 0);
    /* Cold-to-hot switch into profile 2 at 99 C still takes just one step */
    A740GpuThermalReset(&st);
    A740GpuThermalStepProfile(&st, 99000, 0, 2, &cool);
    assert(st.trip0_active && !st.trip1_active && cool == 1);
    A740GpuThermalStepProfile(&st, 100000, 100, 2, &cool);
    assert(st.trip1_active && cool == 2);
    A740GpuThermalStepProfile(&st, 100000, 200, 2, &cool);
    assert(cool == 3);
}

int main(void)
{
    test_profile(0, 95000, 105000, 5000, 5);
    test_profile(1, 90000, 95000, 3000, 3);
    test_profile(2, 95000, 100000, 4000, 2);
    test_profile(3, 95000, 105000, 5000, 5);
    test_profile(UINT32_MAX, 95000, 105000, 5000, 5);
    test_switch();
    puts("GPU thermal profiles passed");
    return 0;
}
