/*
 * test_touch_polish.c - Host ASan+UBSan unit tests for NovatekTouch v2.8.6.0
 * pure-C daily touch polish state machines in ../src/NvtTouchGate.h:
 *   - adaptive touch-down tap deadzone (~3-4 px) stabilization
 *   - breakout-to-raw 1:1 drag with zero smoothing lag
 *   - left/right bezel accidental palm rejection (wide/stationary grip)
 *   - inward swipe escape, normal bezel tap passthrough, interior passthrough
 *
 * Build (macOS/Linux):
 *   clang -std=c11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
 *     -Wall -Wextra -Werror -Isrc tests/test_touch_polish.c -o test_touch_polish
 */
#include "../src/NvtTouchGate.h"
#include <stdio.h>

static int g_checks;
static int g_fails;
static int g_groups;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        g_fails++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define TEST_GROUP(fn) do { \
    g_groups++; \
    int before = g_fails; \
    fn(); \
    printf("%-58s %s\n", #fn, (g_fails == before) ? "PASS" : "FAIL"); \
} while (0)

static void test_tap_deadzone_bounds_and_adaptivity(void) {
    /* Unknown weight defaults to 3.5 px; negative is treated as unknown. */
    CHECK(nvt_tap_deadzone_units(0) == NVT_TAP_DEADZONE_DEF_UNITS);
    CHECK(nvt_tap_deadzone_units(-5) == NVT_TAP_DEADZONE_DEF_UNITS);
    /* Adaptive deadzone spans exactly 3.0 .. 4.0 physical panel px (30..40 units). */
    CHECK(nvt_tap_deadzone_units(1) == NVT_TAP_DEADZONE_MIN_UNITS);
    CHECK(nvt_tap_deadzone_units(NVT_TAP_WEIGHT_LOW) == NVT_TAP_DEADZONE_MIN_UNITS);
    CHECK(nvt_tap_deadzone_units(NVT_TAP_WEIGHT_HIGH) == NVT_TAP_DEADZONE_MAX_UNITS);
    CHECK(nvt_tap_deadzone_units(255) == NVT_TAP_DEADZONE_MAX_UNITS);
    CHECK(nvt_tap_deadzone_units(1000) == NVT_TAP_DEADZONE_MAX_UNITS);
    int prev = 0;
    for (int w = 1; w <= 120; w++) {
        int dz = nvt_tap_deadzone_units(w);
        CHECK(dz >= NVT_TAP_DEADZONE_MIN_UNITS && dz <= NVT_TAP_DEADZONE_MAX_UNITS);
        CHECK(dz >= prev);
        prev = dz;
    }
    /* Breakout stays around ~6 px and follows the adaptive deadzone. */
    CHECK(nvt_tap_breakout_units(0) == 60);
    CHECK(nvt_tap_breakout_units(NVT_TAP_WEIGHT_HIGH) == 65);
    CHECK(nvt_tap_breakout_units(8) == 55);
}

static void test_tap_filter_locks_deadzone_until_breakout(void) {
    struct nvt_tap_filter f;
    nvt_tap_filter_reset(&f);
    CHECK(f.active == 0U && f.broken_out == 0U);

    int x = 15000, y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    CHECK(x == 15000 && y == 10000);
    CHECK(f.active == 1U && f.broken_out == 0U);

    /* Small jitter inside the 3-4 px deadzone: anchor reported rock-steady. */
    x = 15030; y = 10020;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    CHECK(x == 15000 && y == 10000);

    /* Diagonal 56.6 units is still below the 60-unit (6 px) breakout. */
    x = 15040; y = 10040;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    CHECK(x == 15000 && y == 10000);

    /* 59 units locked; 60 units breaks out on the same frame. */
    x = 15059; y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    CHECK(x == 15000 && y == 10000);
    x = 15060; y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 0);
    CHECK(x == 15060 && y == 10000);
    CHECK(f.broken_out == 1U);

    /* Once broken out: raw 1:1 every frame, even tiny follow-up moves (zero lag). */
    x = 15180; y = 10035;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 0);
    CHECK(x == 15180 && y == 10035);
    x = 15185; y = 10035;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 0);
    CHECK(x == 15185 && y == 10035);
    /* Moving back inside the old deadzone does not re-lock. */
    x = 15005; y = 10002;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 0);
    CHECK(x == 15005 && y == 10002);

    /* Reset re-anchors at the new touch-down coordinate. */
    nvt_tap_filter_reset(&f);
    x = 8000; y = 6000;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    x = 8030; y = 6020;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    CHECK(x == 8000 && y == 6000);
}

static void test_tap_filter_adaptive_breakout_and_extremes(void) {
    struct nvt_tap_filter f;

    /* Broad/heavy contact (weight 80): dz=40 -> breakout 65. */
    nvt_tap_filter_reset(&f);
    int x = 15000, y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 80, &x, &y) == 1);
    x = 15064; y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 80, &x, &y) == 1);
    CHECK(x == 15000);
    x = 15065; y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 80, &x, &y) == 0);
    CHECK(x == 15065);

    /* Small fingertip (weight 8): dz=30 -> breakout 55. */
    nvt_tap_filter_reset(&f);
    x = 15000; y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 8, &x, &y) == 1);
    x = 15054; y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 8, &x, &y) == 1);
    CHECK(x == 15000);
    x = 15055; y = 10000;
    CHECK(nvt_tap_filter_apply(&f, 8, &x, &y) == 0);
    CHECK(x == 15055);

    /* Diagonal breakout uses Euclidean distance. */
    nvt_tap_filter_reset(&f);
    x = 12000; y = 8000;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    x = 12042; y = 8042; /* 59.4 units -> locked */
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    CHECK(x == 12000 && y == 8000);
    x = 12043; y = 8043; /* 60.8 units -> breakout */
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 0);
    CHECK(x == 12043 && y == 8043);

    /* Panel extremes fit int16 anchors without overflow and move raw after breakout. */
    nvt_tap_filter_reset(&f);
    x = 29999; y = 21199;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    CHECK(f.anchor_x == 29999 && f.anchor_y == 21199);
    x = 29000; y = 21190;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 0);
    CHECK(x == 29000 && y == 21190);

    nvt_tap_filter_reset(&f);
    x = 0; y = 0;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    x = 20; y = 15;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 1);
    CHECK(x == 0 && y == 0);
    x = 82; y = 0;
    CHECK(nvt_tap_filter_apply(&f, 0, &x, &y) == 0);
    CHECK(x == 82 && y == 0);

    /* NULL safety. */
    CHECK(nvt_tap_filter_apply(NULL, 0, &x, &y) == 0);
    nvt_tap_filter_reset(NULL);
}

static void test_bezel_margin_and_wide_grip(void) {
    /* Outermost 2% of the 30000-unit X axis: 0..600 and 29399..29999. */
    CHECK(nvt_bezel_in_margin(0) == 1);
    CHECK(nvt_bezel_in_margin(300) == 1);
    CHECK(nvt_bezel_in_margin(600) == 1);
    CHECK(nvt_bezel_in_margin(601) == 0);
    CHECK(nvt_bezel_in_margin(15000) == 0);
    CHECK(nvt_bezel_in_margin(29398) == 0);
    CHECK(nvt_bezel_in_margin(29399) == 1);
    CHECK(nvt_bezel_in_margin(29999) == 1);

    /* Wide/heavy grip on the left bezel rejected from the very first sample. */
    struct nvt_bezel_gate g;
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 300, 10000, NVT_BEZEL_WIDE_WEIGHT) == 1);
    CHECK(g.suppressed == 1U);
    CHECK(nvt_bezel_gate_step(&g, 302, 10000, NVT_BEZEL_WIDE_WEIGHT) == 1);
    CHECK(g.suppressed == 1U);

    /* Wide/heavy grip on the right bezel rejected as well. */
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 29750, 10000, 70) == 1);
    CHECK(g.suppressed == 1U);

    /* Just below the wide threshold is not rejected on contact. */
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 300, 10000, NVT_BEZEL_WIDE_WEIGHT - 1) == 0);
    CHECK(g.suppressed == 0U);

    /* Wide contacts away from the bezel margin always pass untouched. */
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 1500, 10000, 200) == 0);
    CHECK(nvt_bezel_gate_step(&g, 601, 10000, 200) == 0);
    CHECK(nvt_bezel_gate_step(&g, 29398, 10000, 200) == 0);
    CHECK(g.suppressed == 0U);
}

static void test_bezel_normal_tap_passes(void) {
    /* Ordinary short bezel tap (6 frames, small jitter) must never be rejected. */
    struct nvt_bezel_gate g;
    nvt_bezel_gate_reset(&g);
    for (int f = 0; f < 6; f++) {
        int x = 300 + f * 2;
        int y = 10000 + (f & 1);
        CHECK(nvt_bezel_gate_step(&g, x, y, 0) == 0);
        CHECK(g.suppressed == 0U);
    }
    /* Same on the right bezel. */
    nvt_bezel_gate_reset(&g);
    for (int f = 0; f < 6; f++) {
        CHECK(nvt_bezel_gate_step(&g, 29700 - f * 2, 9000, 0) == 0);
        CHECK(g.suppressed == 0U);
    }
    /* Outward/tangential motion (left edge moving away from screen center) is
     * not an inward swipe, and resets the stationary dwell counter. */
    nvt_bezel_gate_reset(&g);
    for (int f = 0; f < 30; f++) {
        int x = 590 - f * 20; /* outward at 2 px/frame, still inside margin */
        CHECK(nvt_bezel_gate_step(&g, x, 12000, 0) == 0);
        CHECK(g.suppressed == 0U);
        CHECK(g.escaped == 0U);
    }
}

static void test_bezel_stationary_grip_latches(void) {
    struct nvt_bezel_gate g;
    nvt_bezel_gate_reset(&g);
    /* Frame 1: fresh contact in left margin, weight unknown -> not yet rejected. */
    CHECK(nvt_bezel_gate_step(&g, 200, 10000, 0) == 0);
    CHECK(g.suppressed == 0U);

    /* Dwell below the latch threshold stays visible. */
    for (int f = 1; f < NVT_BEZEL_STILL_FRAMES; f++) {
        CHECK(nvt_bezel_gate_step(&g, 200, 10000, 0) == 0);
        CHECK(g.suppressed == 0U);
    }
    /* Reaching NVT_BEZEL_STILL_FRAMES low-velocity frames latches suppression. */
    CHECK(nvt_bezel_gate_step(&g, 200, 10000, 0) == 1);
    CHECK(g.suppressed == 1U);
    CHECK(g.still_frames == NVT_BEZEL_STILL_FRAMES);
    /* Resting grip stays rejected on subsequent frames. */
    CHECK(nvt_bezel_gate_step(&g, 201, 10000, 0) == 1);
    CHECK(g.suppressed == 1U);

    /* Reset clears all tracking state. */
    nvt_bezel_gate_reset(&g);
    CHECK(g.active == 0U && g.escaped == 0U && g.suppressed == 0U && g.still_frames == 0U);
    CHECK(nvt_bezel_gate_step(&g, 250, 10000, 0) == 0);
    CHECK(g.suppressed == 0U);

    /* One noisy frame (> STILL_STEP) restarts the dwell rather than latching. */
    for (int f = 0; f < 40; f++) {
        int x = (f & 1) ? 236 : 200; /* 36-unit tangential jiggle each frame */
        CHECK(nvt_bezel_gate_step(&g, x, 10000, 0) == 0);
        CHECK(g.suppressed == 0U);
    }
}

static void test_bezel_inward_swipe_escape(void) {
    struct nvt_bezel_gate g;

    /* Deliberate inward swipe from the left bezel escapes on the first clear
     * inward step and is never suppressed even if it pauses back in margin. */
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 200, 10000, 0) == 0);
    CHECK(nvt_bezel_gate_step(&g, 200 + NVT_BEZEL_INWARD_STEP, 10000, 0) == 0);
    CHECK(g.escaped == 1U);
    CHECK(g.suppressed == 0U);
    for (int f = 0; f < NVT_BEZEL_STILL_FRAMES + 10; f++) {
        CHECK(nvt_bezel_gate_step(&g, 300, 10000, 0) == 0);
        CHECK(g.suppressed == 0U);
    }

    /* Wide contact suppressed on contact frame still escapes when swiped inward. */
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 250, 15000, 80) == 1);
    CHECK(g.suppressed == 1U);
    CHECK(nvt_bezel_gate_step(&g, 500, 15000, 80) == 0);
    CHECK(g.suppressed == 0U && g.escaped == 1U);
    for (int f = 0; f < NVT_BEZEL_STILL_FRAMES + 10; f++) {
        CHECK(nvt_bezel_gate_step(&g, 500, 15000, 80) == 0);
        CHECK(g.suppressed == 0U);
    }

    /* Right bezel inward direction is decreasing X. */
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 29800, 10000, 0) == 0);
    CHECK(nvt_bezel_gate_step(&g, 29800 - NVT_BEZEL_INWARD_STEP, 10000, 0) == 0);
    CHECK(g.escaped == 1U);
    CHECK(g.suppressed == 0U);
    /* Moving outward on the right bezel does not trigger escape. */
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 29600, 10000, 0) == 0);
    CHECK(nvt_bezel_gate_step(&g, 29650, 10000, 0) == 0);
    CHECK(g.escaped == 0U);
    CHECK(g.suppressed == 0U);

    /* Crossing clear of the margin releases a suppressed grip contact. */
    nvt_bezel_gate_reset(&g);
    CHECK(nvt_bezel_gate_step(&g, 500, 10000, 80) == 1);
    CHECK(g.suppressed == 1U);
    CHECK(nvt_bezel_gate_step(&g, 700, 10000, 80) == 0);
    CHECK(g.suppressed == 0U && g.escaped == 1U);
    CHECK(nvt_bezel_gate_step(&g, 700, 10000, 80) == 0);

    /* NULL safety. */
    CHECK(nvt_bezel_gate_step(NULL, 200, 10000, 0) == 0);
    nvt_bezel_gate_reset(NULL);
}

int main(void) {
    TEST_GROUP(test_tap_deadzone_bounds_and_adaptivity);
    TEST_GROUP(test_tap_filter_locks_deadzone_until_breakout);
    TEST_GROUP(test_tap_filter_adaptive_breakout_and_extremes);
    TEST_GROUP(test_bezel_margin_and_wide_grip);
    TEST_GROUP(test_bezel_normal_tap_passes);
    TEST_GROUP(test_bezel_stationary_grip_latches);
    TEST_GROUP(test_bezel_inward_swipe_escape);

    printf("\n%d checks, %d groups, %d failures\n", g_checks, g_groups, g_fails);
    if (g_fails == 0) {
        printf("ALL NOVATEK TOUCH POLISH STATE-MACHINE HOST TESTS PASSED!\n");
        return 0;
    }
    printf("NOVATEK TOUCH POLISH STATE-MACHINE HOST TESTS FAILED!\n");
    return 1;
}
