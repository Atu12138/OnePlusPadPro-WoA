/*
 * test_backlight_curve_host.c - Host ASan+UBSan verification for the shared
 * OPD2404 CIE 1931 L* perceptually linear backlight LUT (CaihongBacklightCurve.h)
 * used by both QcomPower v2.6.5.0 and Adreno750 v1.3.5.0.
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/CaihongBacklightMap.h"
#include "../src/CaihongBacklightCurve.h"

typedef struct {
    uint16_t ktz;
    double   log10_nits;
} OpticalKnot;

/* OPD2404 CSOT-NT36532 factory optical knots (ktz_reg -> log10(nits)) */
static const OpticalKnot kFactoryKnots[] = {
    {  135, 0.3673559210260190 }, /* bl_lvl=2    ->   2.330 nits */
    {  850, 1.3758464427180268 }, /* bl_lvl=182  ->  23.760 nits */
    {  949, 1.5079907190024943 }, /* bl_lvl=271  ->  32.210 nits */
    { 1036, 1.6227319645269738 }, /* bl_lvl=361  ->  41.950 nits */
    { 1113, 1.7358383155966784 }, /* bl_lvl=451  ->  54.430 nits */
    { 1183, 1.8283375951636446 }, /* bl_lvl=541  ->  67.350 nits */
    { 1310, 1.9987822672896146 }, /* bl_lvl=720  ->  99.720 nits */
    { 1425, 2.1539977041948893 }, /* bl_lvl=900  -> 142.560 nits */
    { 1533, 2.2905020512141748 }, /* bl_lvl=1080 -> 195.210 nits */
    { 1634, 2.4263323057452591 }, /* bl_lvl=1259 -> 266.890 nits */
    { 1732, 2.5473439491666798 }, /* bl_lvl=1439 -> 352.650 nits */
    { 1826, 2.6706539249980915 }, /* bl_lvl=1618 -> 468.440 nits */
    { 1919, 2.7783133679538442 }, /* bl_lvl=1798 -> 600.224 nits */
};

static double ktz_to_nits_linear_log(uint16_t ktz) {
    const size_t n = sizeof(kFactoryKnots) / sizeof(kFactoryKnots[0]);
    if (ktz <= kFactoryKnots[0].ktz) return pow(10.0, kFactoryKnots[0].log10_nits);
    if (ktz >= kFactoryKnots[n - 1].ktz) return pow(10.0, kFactoryKnots[n - 1].log10_nits);
    for (size_t i = 0; i + 1 < n; i++) {
        if (ktz <= kFactoryKnots[i + 1].ktz) {
            double t = (double)(ktz - kFactoryKnots[i].ktz) /
                       (double)(kFactoryKnots[i + 1].ktz - kFactoryKnots[i].ktz);
            double lg = kFactoryKnots[i].log10_nits +
                        t * (kFactoryKnots[i + 1].log10_nits - kFactoryKnots[i].log10_nits);
            return pow(10.0, lg);
        }
    }
    return 600.224;
}

static double nits_to_Lstar(double nits) {
    double y = nits / 600.224;
    if (y <= 0.008856) return 903.3 * y;
    return 116.0 * cbrt(y) - 16.0;
}

static char *read_text(const char *path) {
    FILE *f = fopen(path, "rb");
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    assert(sz > 0);
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)sz + 1);
    assert(buf != NULL);
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    assert(rd == (size_t)sz);
    buf[sz] = '\0';
    return buf;
}

int main(void) {
    printf("=== OPD2404 CIE 1931 L* Backlight Curve Host Tests ===\n");

    /* 1. Boundary anchors */
    assert(caihong_bl_pct_to_level(0) == 2U);
    assert(kKtz8866BacklightMap[caihong_bl_pct_to_level(0)] == 135U);
    assert(caihong_bl_pct_to_level(100) == 1798U);
    assert(caihong_bl_pct_to_level(150) == 1798U);
    assert(kKtz8866BacklightMap[caihong_bl_pct_to_level(100)] == 1919U);
    printf("[PASS] 1. Boundary anchors (0%%=lvl 2/ktz 135/2.33 nit, 100%%=lvl 1798/ktz 1919/600.22 nit)\n");

    /* 2. Strict monotonicity of logical level AND KTZ8866 hardware DAC + exact bijection */
    for (uint32_t p = 0; p <= 100; p++) {
        uint32_t lvl = caihong_bl_pct_to_level(p);
        assert(lvl >= 2U && lvl <= 1798U);
        assert(caihong_bl_level_to_pct(lvl) == p);
        if (p > 0) {
            uint32_t prevLvl = caihong_bl_pct_to_level(p - 1);
            assert(lvl > prevLvl);
            assert(kKtz8866BacklightMap[lvl] > kKtz8866BacklightMap[prevLvl]);
        }
    }
    assert(caihong_bl_level_to_pct(0) == 0U);
    assert(caihong_bl_level_to_pct(1) == 0U);
    assert(caihong_bl_level_to_pct(2) == 0U);
    assert(caihong_bl_level_to_pct(2047) == 100U);
    printf("[PASS] 2. Strict monotonicity (logical + KTZ8866) and 101/101 exact round-trip bijection\n");

    /* 3. Perceptual CIE 1931 L* linearity across 0..100% */
    const double Lmin = nits_to_Lstar(2.330);
    const double Lmax = 100.0;
    double maxErr = 0.0, minStep = 999.0, maxStep = 0.0;
    double prevL = 0.0;
    for (uint32_t p = 0; p <= 100; p++) {
        uint16_t ktz = kKtz8866BacklightMap[caihong_bl_pct_to_level(p)];
        double L = nits_to_Lstar(ktz_to_nits_linear_log(ktz));
        double targetL = Lmin + (Lmax - Lmin) * ((double)p / 100.0);
        double err = fabs(L - targetL);
        if (err > maxErr) maxErr = err;
        if (p > 0) {
            double step = L - prevL;
            if (step < minStep) minStep = step;
            if (step > maxStep) maxStep = step;
        }
        prevL = L;
    }
    printf("       CIE L* stats: maxErr=%.3f L*, step range=[%.3f, %.3f] L* (ideal 0.965)\n",
           maxErr, minStep, maxStep);
    assert(maxErr < 0.35);
    assert(minStep >= 0.70 && maxStep <= 1.30);
    printf("[PASS] 3. CIE 1931 L* perceptual linearity verified across all 101 steps\n");

    /* 4. 16 keyboard steps uniform CIE L* spacing */
    assert(kCaihongBlSteps[0] == 2U);
    assert(kCaihongBlSteps[15] == 1798U);
    double kMin = 999.0, kMax = 0.0;
    for (size_t i = 1; i < 16; i++) {
        assert(kCaihongBlSteps[i] > kCaihongBlSteps[i - 1]);
        uint16_t k0 = kKtz8866BacklightMap[kCaihongBlSteps[i - 1]];
        uint16_t k1 = kKtz8866BacklightMap[kCaihongBlSteps[i]];
        assert(k1 > k0);
        double dL = nits_to_Lstar(ktz_to_nits_linear_log(k1)) -
                    nits_to_Lstar(ktz_to_nits_linear_log(k0));
        if (dL < kMin) kMin = dL;
        if (dL > kMax) kMax = dL;
    }
    printf("       Keyboard 16-step dL* range=[%.2f, %.2f] L* (ideal 6.43)\n", kMin, kMax);
    assert(kMin >= 5.90 && kMax <= 7.00);
    printf("[PASS] 4. 16 Pogo keyboard steps strictly monotonic and perceptually uniform\n");

    /* 5. Verify both QcomPower and Adreno750 share CaihongBacklightCurve.h */
    char *disp = read_text("../../Adreno750/src/disp.c");
    assert(strstr(disp, "CaihongBacklightCurve.h") != NULL);
    assert(strstr(disp, "#define g_PctToDbv kCaihongPctToLevel") != NULL);
    assert(strstr(disp, "100u,  119u,  139u") == NULL);
    free(disp);

    char *qbl = read_text("../src/CaihongBacklight.c");
    assert(strstr(qbl, "CaihongBacklightCurve.h") != NULL);
    assert(strstr(qbl, "caihong_bl_pct_to_level") != NULL);
    assert(strstr(qbl, "caihong_bl_level_to_pct") != NULL);
    free(qbl);
    printf("[PASS] 5. QcomPower and Adreno750 share single-source-of-truth CaihongBacklightCurve.h\n");

    printf("ALL BACKLIGHT CURVE HOST TESTS PASSED!\n");
    return 0;
}
