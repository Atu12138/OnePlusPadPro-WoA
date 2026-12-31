/*
 * test_v134_dcvs_profile_cap_host.c - Adreno750 v1.3.5.0 DCVS profile OPP cap tests
 *
 * Verifies:
 *   1. Profile 0 (quiet/power-save) max OPP = 4 (500 MHz), wake burst = 2 (366 MHz)
 *   2. Profile 1 (balanced)         max OPP = 8 (720 MHz), wake burst = 4 (500 MHz)
 *   3. Profile 2 (performance)      max OPP = 11 (903 MHz), wake burst = max allowed
 *   4. Thermal cooling interaction: effective cap = min(11 - cool_state, profile cap),
 *      and never exceeds the OPP table / 903 MHz ceiling.
 *   5. Source-level invariants: hw.c wires A740DcvsEffectiveMaxOpp() and
 *      A740DcvsBurstTargetOppForProfile() into HwDcvsOnSubmitFast(),
 *      HwDcvsApplyWakeBoostLocked(), HwDcvsTickLocked() and HwSetPowerFState();
 *      HwThermalProfileCallback wakes g_DcvsWakeEvent so profile changes enforce
 *      the new ceiling immediately.
 *   6. v1.3.5.0 version tokens; WDDM 2.7 (0xC004) and EnableRuntimeIfpc default 0
 *      stay untouched.
 *
 * Build with: clang -fsanitize=address,undefined -Wall -Wextra -Werror \
 *             -I src tests/test_v134_dcvs_profile_cap_host.c src/a740_sched.c \
 *             -o /tmp/test_v134_dcvs_profile_cap_host
 */
#include <assert.h>
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/a740_sched.h"

static int g_fail = 0;

static void check(int cond, const char *what)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", what);
        g_fail++;
    }
}

/* Exact SM8650 OPD2404 OPP table copy from hw.c g_Sm8650GpuOppHz[] */
static uint32_t opp_mhz(uint32_t opp_idx)
{
    static const uint32_t kOppMHz[A740_GPU_NUM_OPP_LEVELS] = {
        231u, 310u, 366u, 422u, 500u, 578u,
        629u, 680u, 720u, 770u, 834u, 903u
    };
    assert(opp_idx < A740_GPU_NUM_OPP_LEVELS);
    return kOppMHz[opp_idx];
}

static void test_profile_max_opp(void)
{
    assert(A740_GPU_NUM_OPP_LEVELS == 12u);
    assert(A740_GPU_TOP_OPP_IDX == 11u);

    /* Chosen OPP indices map to the requested MHz ceilings. */
    assert(A740DcvsProfileMaxOpp(0u) == A740_DCVS_PROFILE_QUIET_MAX_OPP);
    assert(A740DcvsProfileMaxOpp(0u) == 4u);
    assert(opp_mhz(A740DcvsProfileMaxOpp(0u)) == 500u);

    assert(A740DcvsProfileMaxOpp(1u) == A740_DCVS_PROFILE_BALANCED_MAX_OPP);
    assert(A740DcvsProfileMaxOpp(1u) == 8u);
    assert(opp_mhz(A740DcvsProfileMaxOpp(1u)) == 720u);

    assert(A740DcvsProfileMaxOpp(2u) == A740_DCVS_PROFILE_PERF_MAX_OPP);
    assert(A740DcvsProfileMaxOpp(2u) == A740_GPU_TOP_OPP_IDX);
    assert(A740DcvsProfileMaxOpp(2u) == 11u);
    assert(opp_mhz(A740DcvsProfileMaxOpp(2u)) == 903u);

    /* Monotonic 0 < 1 < 2 and never above the top OPP. */
    assert(A740DcvsProfileMaxOpp(0u) < A740DcvsProfileMaxOpp(1u));
    assert(A740DcvsProfileMaxOpp(1u) < A740DcvsProfileMaxOpp(2u));
    assert(A740DcvsProfileMaxOpp(0u) <= A740_GPU_TOP_OPP_IDX);
    assert(A740DcvsProfileMaxOpp(1u) <= A740_GPU_TOP_OPP_IDX);
    assert(A740DcvsProfileMaxOpp(2u) <= A740_GPU_TOP_OPP_IDX);

    /* Unknown profile normalizes to quiet Profile 0 (never unlocks 903 MHz). */
    assert(A740DcvsProfileMaxOpp(3u) == A740DcvsProfileMaxOpp(0u));
    assert(A740DcvsProfileMaxOpp(99u) == A740DcvsProfileMaxOpp(0u));
    assert(A740DcvsProfileMaxOpp(UINT32_MAX) == A740DcvsProfileMaxOpp(0u));

    puts("[PASS] test_profile_max_opp");
}

static void test_effective_max_opp_thermal_matrix(void)
{
    /* Full cool_state x profile matrix including out-of-range states. */
    for (uint32_t profile = 0u; profile <= 4u; ++profile) {
        uint32_t norm_profile = (profile <= 2u) ? profile : 0u;
        uint32_t profile_max = A740DcvsProfileMaxOpp(norm_profile);
        for (uint32_t cool = 0u; cool <= 16u; ++cool) {
            uint32_t thermal_max = (cool <= A740_GPU_TOP_OPP_IDX)
                ? (A740_GPU_TOP_OPP_IDX - cool) : 0u;
            uint32_t expected = (profile_max < thermal_max) ? profile_max : thermal_max;
            uint32_t got = A740DcvsEffectiveMaxOpp(cool, profile);
            if (got != expected) {
                fprintf(stderr, "FAIL: EffectiveMaxOpp(cool=%u, profile=%u)=%u want %u\n",
                        cool, profile, got, expected);
                g_fail++;
            }
            check(got <= A740_GPU_TOP_OPP_IDX, "EffectiveMaxOpp <= top OPP");
            check(got <= profile_max, "EffectiveMaxOpp <= profile cap");
            check(got <= thermal_max, "EffectiveMaxOpp <= thermal cap");
        }
    }

    /* Explicit spot checks for all three profiles. */
    assert(A740DcvsEffectiveMaxOpp(0u, 0u) == 4u);   /* 500 MHz */
    assert(A740DcvsEffectiveMaxOpp(7u, 0u) == 4u);   /* thermal cap 4 ties profile cap 4 */
    assert(A740DcvsEffectiveMaxOpp(8u, 0u) == 3u);   /* thermal cap 3 (422 MHz) wins */
    assert(A740DcvsEffectiveMaxOpp(11u, 0u) == 0u);  /* 231 MHz emergency floor */
    assert(A740DcvsEffectiveMaxOpp(12u, 0u) == 0u);

    assert(A740DcvsEffectiveMaxOpp(0u, 1u) == 8u);   /* 720 MHz */
    assert(A740DcvsEffectiveMaxOpp(3u, 1u) == 8u);   /* thermal cap 8 ties profile cap 8 */
    assert(A740DcvsEffectiveMaxOpp(4u, 1u) == 7u);   /* thermal cap 7 (680 MHz) wins */
    assert(A740DcvsEffectiveMaxOpp(11u, 1u) == 0u);

    assert(A740DcvsEffectiveMaxOpp(0u, 2u) == 11u);  /* 903 MHz uncapped profile */
    assert(A740DcvsEffectiveMaxOpp(1u, 2u) == 10u);
    assert(A740DcvsEffectiveMaxOpp(5u, 2u) == 6u);
    assert(A740DcvsEffectiveMaxOpp(11u, 2u) == 0u);
    assert(A740DcvsEffectiveMaxOpp(99u, 2u) == 0u);

    /* Switching profile 2 -> 0 at the same cool_state immediately lowers the ceiling. */
    assert(A740DcvsEffectiveMaxOpp(0u, 2u) == 11u);
    assert(A740DcvsEffectiveMaxOpp(0u, 0u) == 4u);

    puts("[PASS] test_effective_max_opp_thermal_matrix");
}

static void test_burst_target_opp_for_profile(void)
{
    /* Chosen wake-burst OPP indices map to the requested MHz. */
    assert(A740_DCVS_PROFILE_QUIET_BURST_OPP == 2u);
    assert(opp_mhz(A740_DCVS_PROFILE_QUIET_BURST_OPP) == 366u);
    assert(A740_DCVS_PROFILE_BALANCED_BURST_OPP == 4u);
    assert(opp_mhz(A740_DCVS_PROFILE_BALANCED_BURST_OPP) == 500u);

    /* Full max_allowed_opp x profile matrix. */
    for (uint32_t profile = 0u; profile <= 4u; ++profile) {
        uint32_t norm_profile = (profile <= 2u) ? profile : 0u;
        uint32_t burst = (norm_profile == 1u) ? A740_DCVS_PROFILE_BALANCED_BURST_OPP
                       : (norm_profile == 2u) ? A740_GPU_TOP_OPP_IDX
                       : A740_DCVS_PROFILE_QUIET_BURST_OPP;
        for (uint32_t max_allowed = 0u; max_allowed <= 14u; ++max_allowed) {
            uint32_t clamped_max = (max_allowed > A740_GPU_TOP_OPP_IDX)
                ? A740_GPU_TOP_OPP_IDX : max_allowed;
            uint32_t expected = (burst < clamped_max) ? burst : clamped_max;
            uint32_t got = A740DcvsBurstTargetOppForProfile(max_allowed, profile);
            if (got != expected) {
                fprintf(stderr,
                        "FAIL: BurstTargetOppForProfile(max=%u, profile=%u)=%u want %u\n",
                        max_allowed, profile, got, expected);
                g_fail++;
            }
            check(got <= A740_GPU_TOP_OPP_IDX, "burst target <= top OPP");
            check(got <= clamped_max, "burst target never exceeds max allowed");
        }
    }

    /* Explicit Profile 0 (quiet): wake burst 366 MHz, clamped to thermal max. */
    assert(A740DcvsBurstTargetOppForProfile(A740_GPU_TOP_OPP_IDX, 0u) == 2u);
    assert(A740DcvsBurstTargetOppForProfile(4u, 0u) == 2u);
    assert(A740DcvsBurstTargetOppForProfile(3u, 0u) == 2u);
    assert(A740DcvsBurstTargetOppForProfile(2u, 0u) == 2u);
    assert(A740DcvsBurstTargetOppForProfile(1u, 0u) == 1u);
    assert(A740DcvsBurstTargetOppForProfile(0u, 0u) == 0u);
    assert(A740DcvsBurstTargetOppForProfile(99u, 0u) == 2u);

    /* Explicit Profile 1 (balanced): wake burst 500 MHz, clamped to thermal max. */
    assert(A740DcvsBurstTargetOppForProfile(A740_GPU_TOP_OPP_IDX, 1u) == 4u);
    assert(A740DcvsBurstTargetOppForProfile(8u, 1u) == 4u);
    assert(A740DcvsBurstTargetOppForProfile(5u, 1u) == 4u);
    assert(A740DcvsBurstTargetOppForProfile(4u, 1u) == 4u);
    assert(A740DcvsBurstTargetOppForProfile(3u, 1u) == 3u);
    assert(A740DcvsBurstTargetOppForProfile(1u, 1u) == 1u);
    assert(A740DcvsBurstTargetOppForProfile(0u, 1u) == 0u);
    assert(A740DcvsBurstTargetOppForProfile(99u, 1u) == 4u);

    /* Explicit Profile 2 (performance): instant burst to max allowed (903 MHz at cool=0). */
    assert(A740DcvsBurstTargetOppForProfile(A740_GPU_TOP_OPP_IDX, 2u) == 11u);
    assert(A740DcvsBurstTargetOppForProfile(11u, 2u) == 11u);
    assert(A740DcvsBurstTargetOppForProfile(8u, 2u) == 8u);
    assert(A740DcvsBurstTargetOppForProfile(4u, 2u) == 4u);
    assert(A740DcvsBurstTargetOppForProfile(0u, 2u) == 0u);
    assert(A740DcvsBurstTargetOppForProfile(99u, 2u) == 11u);

    /* Unknown profile behaves like quiet Profile 0. */
    assert(A740DcvsBurstTargetOppForProfile(11u, 3u) == 2u);
    assert(A740DcvsBurstTargetOppForProfile(11u, UINT32_MAX) == 2u);

    puts("[PASS] test_burst_target_opp_for_profile");
}

static void test_profile_should_burst_and_f0_resume(void)
{
    /* Active app submit decisions use the profile+thermal effective ceiling. */
    uint32_t max_p0 = A740DcvsEffectiveMaxOpp(0u, 0u);
    assert(max_p0 == 4u);
    assert(A740DcvsShouldBurst(1, 0, 0u, max_p0) == 1);
    assert(A740DcvsShouldBurst(1, 0, 2u, max_p0) == 1);
    assert(A740DcvsShouldBurst(1, 0, 4u, max_p0) == 0); /* already at ceiling */
    assert(A740DcvsShouldBurst(1, 0, 8u, max_p0) == 0); /* never boost above ceiling */
    assert(A740DcvsShouldBurst(0, 0, 0u, max_p0) == 0); /* ring0 DWM active no burst */
    assert(A740DcvsShouldBurst(0, 1, 11u, max_p0) == 1);/* idle wake still signals */
    assert(A740DcvsShouldBurst(1, 1, 11u, max_p0) == 1);/* stale opposite wake */

    /* F1/F2 -> F0 resume uses the profile+thermal cap too. */
    assert(A740DcvsF0ResumeOpp(0u, A740DcvsEffectiveMaxOpp(0u, 0u), 1) == 4u);
    assert(A740DcvsF0ResumeOpp(0u, A740DcvsEffectiveMaxOpp(0u, 1u), 1) == 8u);
    assert(A740DcvsF0ResumeOpp(0u, A740DcvsEffectiveMaxOpp(0u, 2u), 1) == 11u);
    /* Hot GPU (cool=8) + quiet profile: thermal cap 3 (422 MHz) beats profile cap 4. */
    assert(A740DcvsEffectiveMaxOpp(8u, 0u) == 3u);
    assert(A740DcvsF0ResumeOpp(0u, A740DcvsEffectiveMaxOpp(8u, 0u), 1) == 3u);

    puts("[PASS] test_profile_should_burst_and_f0_resume");
}

static void test_profile_thermal_cooling_interaction(void)
{
    A740_GPU_THERMAL_STATE st;
    uint32_t cool = 0u;

    /* Profile 0 passive trip (95C, max cool 5): thermal cap 11-5=6 (629 MHz),
     * but profile quiet cap 4 (500 MHz) dominates for every cool 0..5. */
    A740GpuThermalReset(&st);
    assert(A740GpuThermalStepProfile(&st, 96000, 0u, 0u, &cool) == 1);
    assert(cool == 1u);
    assert(A740DcvsEffectiveMaxOpp(cool, 0u) == 4u);
    for (uint32_t i = 1u; i <= 6u; ++i) {
        A740GpuThermalStepProfile(&st, 96000 + (int32_t)(i * 500u), i * 100u, 0u, &cool);
        assert(cool <= A740GpuThermalGetProfile(0u)->trip0_max_cool);
        assert(A740DcvsEffectiveMaxOpp(cool, 0u) == 4u);
    }
    assert(cool == A740GpuThermalGetProfile(0u)->trip0_max_cool);
    assert(A740DcvsEffectiveMaxOpp(cool, 0u) == 4u);

    /* Profile 1 passive trip (90C, max cool 3): at cool=3 thermal cap 8 (720 MHz)
     * equals profile balanced cap 8 (720 MHz). */
    A740GpuThermalReset(&st);
    assert(A740GpuThermalStepProfile(&st, 92000, 0u, 1u, &cool) == 1);
    assert(cool == 1u);
    for (uint32_t i = 1u; i <= 3u; ++i) {
        A740GpuThermalStepProfile(&st, 92000 + (int32_t)(i * 500u), i * 100u, 1u, &cool);
    }
    assert(cool == 3u);
    assert(A740DcvsEffectiveMaxOpp(cool, 1u) == 8u);
    /* One extra cool step (trip1 hot) reduces below the balanced profile cap. */
    assert(A740DcvsEffectiveMaxOpp(4u, 1u) == 7u);
    assert(A740DcvsEffectiveMaxOpp(5u, 1u) == 6u);

    /* Profile 2 emergency hot trip (100C trip1 -> cool climbs to 11):
     * thermal cap progressively overrides the 903 MHz performance ceiling. */
    A740GpuThermalReset(&st);
    assert(A740GpuThermalStepProfile(&st, 106000, 0u, 2u, &cool) == 1);
    assert(cool >= 1u);
    uint32_t seen_thermal_below_perf = 0u;
    for (uint32_t i = 0u; i < 12u; ++i) {
        A740GpuThermalStepProfile(&st, 106000 + (int32_t)(i * 100u), (i + 1u) * 100u,
                                  2u, &cool);
        uint32_t eff = A740DcvsEffectiveMaxOpp(cool, 2u);
        assert(eff == (cool <= A740_GPU_TOP_OPP_IDX ? A740_GPU_TOP_OPP_IDX - cool : 0u));
        if (cool >= 7u) {
            seen_thermal_below_perf = 1u;
            /* Thermal cap is stricter than quiet profile cap once cool >= 7: both profiles
             * now follow the same thermal emergency ceiling. */
            assert(eff == A740DcvsEffectiveMaxOpp(cool, 0u));
        }
    }
    assert(seen_thermal_below_perf == 1u);
    assert(cool == A740_GPU_MAX_COOL_STATE);
    assert(A740DcvsEffectiveMaxOpp(cool, 2u) == 0u);

    puts("[PASS] test_profile_thermal_cooling_interaction");
}

/* ---------- source-level invariant helpers (same normalization as test_v126) ---------- */

static char *dir_of_file(const char *file)
{
    char *out = (char *)malloc(strlen(file) + 2u);
    if (!out) return NULL;
    strcpy(out, file);
    char *slash = strrchr(out, '/');
    if (slash) *slash = '\0';
    else strcpy(out, "tests");
    return out;
}

static char *load_rel(const char *rel)
{
    char *dir = dir_of_file(__FILE__);
    if (!dir) return NULL;
    size_t need = strlen(dir) + strlen(rel) + 16u;
    char *path = (char *)malloc(need);
    if (!path) { free(dir); return NULL; }
    snprintf(path, need, "%s/../%s", dir, rel);
    free(dir);
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "FAIL: cannot open %s\n", path);
        g_fail++;
        free(path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); free(path); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(f); free(path); return NULL; }
    size_t got = fread(buf, 1u, (size_t)sz, f);
    buf[got] = '\0';
    fclose(f);
    free(path);
    return buf;
}

static char *strip_comments(const char *s)
{
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1u);
    if (!out) return NULL;
    size_t o = 0u;
    int state = 0;
    for (size_t i = 0u; i < n; i++) {
        char c = s[i], d = (i + 1u < n) ? s[i + 1u] : '\0';
        if (state == 0) {
            if (c == '/' && d == '/') { state = 1; out[o++] = ' '; i++; }
            else if (c == '/' && d == '*') { state = 2; out[o++] = ' '; i++; }
            else if (c == '"') { state = 3; out[o++] = c; }
            else if (c == '\'') { state = 4; out[o++] = c; }
            else out[o++] = c;
        } else if (state == 1) {
            if (c == '\n') { state = 0; out[o++] = '\n'; }
            else out[o++] = ' ';
        } else if (state == 2) {
            if (c == '*' && d == '/') { state = 0; out[o++] = ' '; i++; }
            else out[o++] = '\n';
        } else if (state == 3) {
            out[o++] = c;
            if (c == '\\' && d != '\0') { out[o++] = d; i++; }
            else if (c == '"') state = 0;
        } else {
            out[o++] = c;
            if (c == '\\' && d != '\0') { out[o++] = d; i++; }
            else if (c == '\'') state = 0;
        }
    }
    out[o] = '\0';
    return out;
}

static char *compact_ws(const char *s)
{
    size_t n = strlen(s), o = 0u;
    char *out = (char *)malloc(n + 1u);
    if (!out) return NULL;
    for (size_t i = 0u; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isspace(c)) out[o++] = (char)c;
    }
    out[o] = '\0';
    return out;
}

static char *norm_file(const char *rel)
{
    char *raw = load_rel(rel);
    if (!raw) return NULL;
    char *stripped = strip_comments(raw);
    free(raw);
    if (!stripped) return NULL;
    char *norm = compact_ws(stripped);
    free(stripped);
    return norm;
}

static size_t count_substr(const char *hay, const char *needle)
{
    size_t c = 0u, nl = strlen(needle);
    const char *p = hay;
    while (nl > 0u && (p = strstr(p, needle)) != NULL) {
        c++;
        p += nl;
    }
    return c;
}

static char *extract_body(const char *norm, const char *sig)
{
    size_t slen = strlen(sig);
    const char *p = norm;
    const char *b = NULL;
    while ((p = strstr(p, sig)) != NULL) {
        if (p[slen] == '{') { b = p + slen; break; }
        p += slen;
    }
    if (b == NULL) return NULL;
    int depth = 0;
    const char *q = b;
    for (; *q != '\0'; q++) {
        if (*q == '{') depth++;
        else if (*q == '}') {
            depth--;
            if (depth == 0) break;
        }
    }
    if (depth != 0) return NULL;
    size_t len = (size_t)(q - b + 1);
    char *out = (char *)malloc(len + 1u);
    if (!out) return NULL;
    memcpy(out, b, len);
    out[len] = '\0';
    return out;
}

static void expect_body_has(const char *norm, const char *sig, const char *needle,
                            const char *what)
{
    char *body = extract_body(norm, sig);
    if (body == NULL) {
        fprintf(stderr, "FAIL: %s: function body not found: %s\n", what, sig);
        g_fail++;
        return;
    }
    if (strstr(body, needle) == NULL) {
        fprintf(stderr, "FAIL: %s: missing token: %s\n", what, needle);
        g_fail++;
    }
    free(body);
}

static void expect_has(const char *hay, const char *needle, const char *what)
{
    if (strstr(hay, needle) == NULL) {
        fprintf(stderr, "FAIL: %s: missing token: %s\n", what, needle);
        g_fail++;
    }
}

static void test_hw_wiring_source_checks(void)
{
    char *hw = norm_file("src/hw.c");
    if (!hw) return;

    /* Profile-aware ceiling wired into all DCVS paths. */
    expect_body_has(hw, "staticVOIDHwDcvsOnSubmitFast(ULONGRing,ULONGPrio)",
                    "A740DcvsEffectiveMaxOpp(g_GpuCoolState,profile)",
                    "HwDcvsOnSubmitFast uses profile+thermal effective max OPP");
    expect_body_has(hw, "staticVOIDHwDcvsOnSubmitFast(ULONGRing,ULONGPrio)",
                    "InterlockedCompareExchange(&g_GpuThermProfile,0,0)",
                    "HwDcvsOnSubmitFast reads live thermal profile");
    expect_body_has(hw, "staticVOIDHwDcvsOnSubmitFast(ULONGRing,ULONGPrio)",
                    "A740DcvsShouldBurst(appSubmit,(int)inactive,curOpp,maxAllowedOpp)",
                    "HwDcvsOnSubmitFast passes effective max to ShouldBurst");

    expect_body_has(hw, "staticVOIDHwDcvsApplyWakeBoostLocked(VOID)",
                    "A740DcvsEffectiveMaxOpp(g_GpuCoolState,profile)",
                    "HwDcvsApplyWakeBoostLocked uses profile+thermal effective max OPP");
    expect_body_has(hw, "staticVOIDHwDcvsApplyWakeBoostLocked(VOID)",
                    "A740DcvsBurstTargetOppForProfile(maxAllowedOpp,profile)",
                    "HwDcvsApplyWakeBoostLocked uses profile-aware wake burst target");
    expect_body_has(hw, "staticVOIDHwDcvsApplyWakeBoostLocked(VOID)",
                    "g_BoostMinHz=g_Sm8650GpuOppHz[targetIdx];",
                    "HwDcvsApplyWakeBoostLocked applies 120 ms burst floor");

    expect_body_has(hw, "staticBOOLEANHwDcvsTickLocked(VOID)",
                    "A740DcvsEffectiveMaxOpp(g_GpuCoolState,profile)",
                    "HwDcvsTickLocked enforces profile+thermal effective max OPP");
    expect_body_has(hw, "staticBOOLEANHwDcvsTickLocked(VOID)",
                    "if(curOpp>maxAllowedOpp){",
                    "HwDcvsTickLocked immediate ceiling enforcement present");
    expect_body_has(hw, "staticBOOLEANHwDcvsTickLocked(VOID)",
                    "\"DCVS_THERM\"",
                    "HwDcvsTickLocked votes ceiling drop through DCVS_THERM");

    /* F0 resume also respects the profile ceiling. */
    expect_body_has(hw, "NTSTATUSHwSetPowerFState(UINTFState)",
                    "A740DcvsEffectiveMaxOpp(g_GpuCoolState,profile)",
                    "HwSetPowerFState F0 resume uses profile+thermal effective max");

    /* Profile callback updates g_GpuThermProfile and wakes the DCVS worker so
     * switching performance -> quiet drops the clock on the next tick. */
    expect_body_has(hw, "staticVOIDNTAPIHwThermalProfileCallback(PVOIDContext,PVOIDArg1,PVOIDArg2)",
                    "InterlockedExchange(&g_GpuThermProfile,(LONG)profile)",
                    "HwThermalProfileCallback stores new profile");
    expect_body_has(hw, "staticVOIDNTAPIHwThermalProfileCallback(PVOIDContext,PVOIDArg1,PVOIDArg2)",
                    "KeSetEvent(&g_DcvsWakeEvent,IO_NO_INCREMENT,FALSE)",
                    "HwThermalProfileCallback wakes HwDcvsThread on profile change");

    /* No old cool-only maxAllowed formula remains in hw.c. */
    if (count_substr(hw,
            "maxAllowedOpp=(g_GpuCoolState<=A740_GPU_TOP_OPP_IDX)?(A740_GPU_TOP_OPP_IDX-g_GpuCoolState):0u;") != 0u ||
        count_substr(hw,
            "maxAllowed=(g_GpuCoolState<=A740_GPU_TOP_OPP_IDX)?(A740_GPU_TOP_OPP_IDX-g_GpuCoolState):0u;") != 0u) {
        fprintf(stderr, "FAIL: stale cool-only maxAllowed formula still present in hw.c\n");
        g_fail++;
    }

    /* Safety invariants: EnableRuntimeIfpc default 0 / HwReadEnableRuntimeIfpc default v=0. */
    expect_has(hw, "staticBOOLEANg_RuntimeIfpcCfg=FALSE;",
               "hw.c EnableRuntimeIfpc default stays 0");
    expect_has(hw, "g_RuntimeIfpcCfg=(HwReadEnableRuntimeIfpc()!=0u);",
               "hw.c EnableRuntimeIfpc still read from registry gate");
    expect_body_has(hw, "staticULONGHwReadEnableRuntimeIfpc(VOID)",
                    "ULONGlen=0,v=0u;",
                    "HwReadEnableRuntimeIfpc default v=0 (OFF)");

    free(hw);
    puts("[PASS] test_hw_wiring_source_checks");
}

static void test_version_and_wddm27_invariants(void)
{
    char *hdr = norm_file("src/adreno740.h");
    char *inf = norm_file("Adreno750.inf");
    char *rc  = norm_file("src/adreno740.rc");
    char *ddi = norm_file("src/ddi.c");
    if (!hdr || !inf || !rc || !ddi) { free(hdr); free(inf); free(rc); free(ddi); return; }

    expect_has(hdr, "#defineA740_KMD_VERSION_STR\"1.3.5.0\"",
               "adreno740.h version 1.3.5.0");
    expect_has(inf, "DriverVer=12/31/2026,1.3.5.0", "Adreno750.inf DriverVer 1.3.5.0");
    expect_has(rc, "FILEVERSION1,3,5,0", "adreno740.rc FILEVERSION 1.3.5.0");
    expect_has(rc, "PRODUCTVERSION1,3,5,0", "adreno740.rc PRODUCTVERSION 1.3.5.0");
    expect_has(rc, "VALUE\"FileVersion\",\"1.3.5.0\\0\"", "adreno740.rc FileVersion 1.3.5.0");
    expect_has(rc, "VALUE\"ProductVersion\",\"1.3.5.0\\0\"", "adreno740.rc ProductVersion 1.3.5.0");
    expect_has(ddi, "Adreno750WDDM2.7KMDv1.3.5.0", "ddi.c DriverEntry banner v1.3.5.0");
    expect_has(ddi, "Adreno750v1.3.5.0ready", "ddi.c StartDevice banner v1.3.5.0");

    /* WDDM 2.7 (0xC004) + proven CommitVidPn / MPO3 DDI surface untouched. */
    expect_has(hdr, "#defineDXGKDDI_INTERFACE_VERSIONDXGKDDI_INTERFACE_VERSION_WDDM2_7",
               "adreno740.h WDDM 2.7 interface version");
    expect_has(ddi, "DXGKDDI_INTERFACE_VERSION_WDDM2_7", "ddi.c WDDM 2.7 interface");
    if (strstr(ddi, "DXGKDDI_INTERFACE_VERSION_WDDM2_9") != NULL) {
        fprintf(stderr, "FAIL: ddi.c must not use WDDM 2.9 interface\n");
        g_fail++;
    }
    expect_has(ddi, "DxgkDdiCommitVidPn", "ddi.c CommitVidPn DDI preserved");
    expect_has(ddi, "DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay3",
               "ddi.c MPO3 DDI preserved");

    free(hdr); free(inf); free(rc); free(ddi);
    puts("[PASS] test_version_and_wddm27_invariants");
}

int main(void)
{
    test_profile_max_opp();
    test_effective_max_opp_thermal_matrix();
    test_burst_target_opp_for_profile();
    test_profile_should_burst_and_f0_resume();
    test_profile_thermal_cooling_interaction();
    test_hw_wiring_source_checks();
    test_version_and_wddm27_invariants();

    if (g_fail == 0) {
        printf("ALL v1.3.5.0 DCVS PROFILE CAP HOST TESTS PASSED!\n");
        return 0;
    }
    fprintf(stderr, "%d v1.3.5.0 DCVS PROFILE CAP HOST CHECK(S) FAILED\n", g_fail);
    return 1;
}
