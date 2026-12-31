/*
 * test_v130_wddm29_drr_host.c - Adreno750 v1.3.3.0 WDDM 2.7 restore + DRR policy host tests
 *
 * Executes the pure-C DRR / MinimumVSyncFreq helpers (src/disp_drr.h) AND verifies
 * the source-level invariants of the v1.3.2.0 WDDM 2.7 display DDI restore (kept in v1.3.3.0):
 *   1. DXGKDDI_INTERFACE_VERSION_WDDM2_7 (0xC004), d.Version = WDDM2_7,
 *      WDDMVersion = DXGKDDI_WDDMv2_7 (safeKMDOD remains WDDM 1.2).
 *   2. NO WDDM 2.9 DDI registration: DxgkDdiSetTimingsFromVidPn,
 *      SetFlipQueueLogBuffer, UpdateFlipQueueLog, CancelQueuedFlips,
 *      SetInterruptTargetPresentId are all absent; proven v1.2.8.0 surface
 *      (CommitVidPn + SetVidPnSourceAddressWithMultiPlaneOverlay3 + ControlInterrupt2/3)
 *      is intact.
 *   3. disp.c queries the V1 VidPn interface only and never touches the WDDM 2.9
 *      MinimumVSyncFreq field, so dxgkrnl's V1 AddMode {-1,-1} sentinel is preserved
 *      (live v1.3.1.0 0x113 bugcheck cannot recur).
 *   4. DispCommitVidPn mirrors proven v1.2.8.0: no SetTimings fast path/fallback,
 *      and g_FreezeInFb can never stay stuck (panel-off + expired-window clears).
 *   5. VirtualRefreshRateSupport is not exposed (WDDM 2.7 extension has no VRR field).
 *   6. Version tokens 1.3.3.0 / WDDM 2.7 in INF/RC/ddi.c banners.
 *   7. All Wave 1 + Wave 2 GPU performance boosts remain intact.
 *
 * Build with: clang -fsanitize=address,undefined -Wall -Wextra -Werror \
 *             -I src tests/test_v130_wddm29_drr_host.c -o /tmp/test_v130_wddm29_drr_host
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "../src/disp_drr.h"

static int g_fail = 0;

static char *dir_of_file(const char *file)
{
    char *out = (char *)malloc(strlen(file) + 2u);
    char *slash;
    if (!out) return NULL;
    strcpy(out, file);
    slash = strrchr(out, '/');
    if (slash) *slash = '\0';
    else strcpy(out, "tests");
    return out;
}

static char *load_rel(const char *rel)
{
    char *dir = dir_of_file(__FILE__);
    size_t need;
    char *path;
    FILE *f;
    long sz;
    char *buf;
    size_t got;

    if (!dir) return NULL;
    need = strlen(dir) + strlen(rel) + 16u;
    path = (char *)malloc(need);
    if (!path) { free(dir); return NULL; }
    snprintf(path, need, "%s/../%s", dir, rel);
    free(dir);
    f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "FAIL: cannot open %s\n", path);
        g_fail++;
        free(path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); free(path); return NULL; }
    buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(f); free(path); return NULL; }
    got = fread(buf, 1u, (size_t)sz, f);
    buf[got] = '\0';
    fclose(f);
    free(path);
    return buf;
}

static char *strip_comments(const char *s)
{
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1u);
    size_t o = 0u;
    int state = 0;
    if (!out) return NULL;
    for (size_t i = 0u; i < n; i++) {
        char c = s[i];
        char d = (i + 1u < n) ? s[i + 1u] : '\0';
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
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1u);
    size_t o = 0u;
    if (!out) return NULL;
    for (size_t i = 0u; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isspace(c)) out[o++] = (char)c;
    }
    out[o] = '\0';
    return out;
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

static void expect_has(const char *hay, const char *needle, const char *what)
{
    if (strstr(hay, needle) == NULL) {
        fprintf(stderr, "FAIL: %s: missing token: %s\n", what, needle);
        g_fail++;
    }
}

static void expect_not(const char *hay, const char *needle, const char *what)
{
    if (strstr(hay, needle) != NULL) {
        fprintf(stderr, "FAIL: %s: forbidden token present: %s\n", what, needle);
        g_fail++;
    }
}

static void expect_min_count(const char *hay, const char *needle, size_t minc, const char *what)
{
    size_t c = count_substr(hay, needle);
    if (c < minc) {
        fprintf(stderr, "FAIL: %s: token '%s' appeared %zu times, expected >= %zu\n",
                what, needle, c, minc);
        g_fail++;
    }
}

static char *norm_file(const char *rel)
{
    char *raw = load_rel(rel);
    char *stripped;
    char *norm;
    if (!raw) return NULL;
    stripped = strip_comments(raw);
    free(raw);
    if (!stripped) return NULL;
    norm = compact_ws(stripped);
    free(stripped);
    return norm;
}

static char *extract_body(const char *norm, const char *sig)
{
    size_t slen = strlen(sig);
    const char *p = norm;
    const char *b = NULL;
    int depth = 0;
    const char *q;
    size_t len;
    char *out;

    while ((p = strstr(p, sig)) != NULL) {
        if (p[slen] == '{') { b = p + slen; break; }
        p += slen;
    }
    if (b == NULL) return NULL;
    q = b;
    for (; *q != '\0'; q++) {
        if (*q == '{') depth++;
        else if (*q == '}') {
            depth--;
            if (depth == 0) break;
        }
    }
    if (depth != 0) return NULL;
    len = (size_t)(q - b + 1);
    out = (char *)malloc(len + 1u);
    if (out == NULL) return NULL;
    memcpy(out, b, len);
    out[len] = '\0';
    return out;
}

/* ------------------------------------------------------------------------- */
/* Part 1: executable DRR policy helper tests                                */
/* ------------------------------------------------------------------------- */

static void check_ratio(const char *name, A740_DRR_RATIO r, unsigned int n, unsigned int d)
{
    if (r.Numerator != n || r.Denominator != d) {
        fprintf(stderr, "FAIL: %s: got %u/%u, expected %u/%u\n",
                name, r.Numerator, r.Denominator, n, d);
        g_fail++;
    }
}

/* ------------------------------------------------------------------------- */
/* v1.3.1.1 regression: mock dxgkrnl 26100 target-mode-set AddMode contract   */
/* Reconstructed from the real v1.3.1.0 boot minidump (0x113 (7, Adapter,     */
/* 0xC0000005, 0)): V1 AddModeImpl branch 0x1403623a8 checks                  */
/* MinimumVSyncFreq == {0xFFFFFFFF,0xFFFFFFFF}, else calls                    */
/* DxgkBugCheck(0x113, subtype 7, Adapter, 0xFFFFFFFFC0000005, 0).             */
/* ------------------------------------------------------------------------- */

typedef struct _MOCK_TARGET_MODE {
    unsigned int MinNum, MinDen, VsNum, VsDen;
} MOCK_TARGET_MODE;

static int g_mock_bugchecks = 0;

/* Returns non-zero when the V1 AddMode bugcheck path would fire. */
static int MockV1AddMode(const MOCK_TARGET_MODE *m)
{
    if (m->MinNum != A740_DRR_MIN_VSYNC_UNSPEC || m->MinDen != A740_DRR_MIN_VSYNC_UNSPEC) {
        g_mock_bugchecks++;
        return 1;
    }
    return 0;
}

/* V2 AddMode accepts {-1,-1} when VRR is not supported; real min<=vsync when VRR on.
 * Returns 0 on success, 0x1E030A = STATUS_GRAPHICS_INVALID_FREQUENCY otherwise. */
static unsigned int MockV2AddMode(const MOCK_TARGET_MODE *m, int VrrSupported)
{
    if (m->MinNum == A740_DRR_MIN_VSYNC_UNSPEC && m->MinDen == A740_DRR_MIN_VSYNC_UNSPEC) {
        return VrrSupported ? 0x1E030Au : 0u;
    }
    if (!VrrSupported || m->MinDen == 0u || m->VsDen == 0u) {
        return 0x1E030Au;
    }
    if ((unsigned long long)m->VsNum * m->MinDen < (unsigned long long)m->VsDen * m->MinNum) {
        return 0x1E030Au;
    }
    return 0u;
}

static void fill_target_mode(MOCK_TARGET_MODE *m, unsigned int Hz, int UseV2,
                             int Cfg, int Safe, int Ready)
{
    A740_DRR_RATIO r = A740DrrTargetModeMinVSync(Hz, 1u, Cfg, Safe, Ready, UseV2);
    m->VsNum = Hz;
    m->VsDen = 1u;
    m->MinNum = r.Numerator;
    m->MinDen = r.Denominator;
}

static void test_v1311_target_mode_minsync_regression(void)
{
    static const unsigned int hz_list[4] = { 120u, 90u, 144u, 60u };
    MOCK_TARGET_MODE m;
    A740_DRR_RATIO r;

    /* 1. Exact live v1.3.1.0 crash scenario: DispEnumCofuncModality queried V1,
     *    EnableDpu10Drr=0 default, AddTargetModes kHz loop (120/90/144/60 Hz). */
    for (size_t i = 0u; i < 4u; i++) {
        fill_target_mode(&m, hz_list[i], 0, 0, 0, 1);
        r.Numerator = m.MinNum;
        r.Denominator = m.MinDen;
        check_ratio("v1.3.1.1 V1 default DRR=0 sentinel", r,
                    A740_DRR_MIN_VSYNC_UNSPEC, A740_DRR_MIN_VSYNC_UNSPEC);
        if (MockV1AddMode(&m) != 0) {
            fprintf(stderr, "FAIL: v1.3.1.1 V1 %uHz mock AddMode bugchecked\n", hz_list[i]);
            g_fail++;
        }
    }
    if (g_mock_bugchecks != 0) {
        fprintf(stderr, "FAIL: v1.3.1.1 V1 AddMode bugcheck count %d != 0\n", g_mock_bugchecks);
        g_fail++;
    }

    /* 2. Legacy v1.3.1.0 behavior ({120,1} on V1) MUST trigger the mock bugcheck:
     *    proves the mock reproduces 0x113 (7, Adapter, 0xC0000005, 0). */
    m.VsNum = 120u; m.VsDen = 1u; m.MinNum = 120u; m.MinDen = 1u;
    if (MockV1AddMode(&m) == 0 || g_mock_bugchecks != 1) {
        fprintf(stderr, "FAIL: v1.3.1.1 mock does not reproduce V1 AddMode bugcheck\n");
        g_fail++;
    }
    g_mock_bugchecks = 0;

    /* 3. V1 fallback + DRR enabled: still sentinel (non-sentinel would bugcheck). */
    fill_target_mode(&m, 120u, 0, 1, 0, 1);
    r.Numerator = m.MinNum; r.Denominator = m.MinDen;
    check_ratio("v1.3.1.1 V1+DRR=1 sentinel", r,
                A740_DRR_MIN_VSYNC_UNSPEC, A740_DRR_MIN_VSYNC_UNSPEC);
    if (MockV1AddMode(&m) != 0) {
        fprintf(stderr, "FAIL: v1.3.1.1 V1+DRR=1 mock AddMode bugchecked\n");
        g_fail++;
    }
    g_mock_bugchecks = 0;

    /* 4. V2 + default DRR=0: sentinel accepted by V2 AddMode (VRR cap not advertised). */
    fill_target_mode(&m, 120u, 1, 0, 0, 1);
    r.Numerator = m.MinNum; r.Denominator = m.MinDen;
    check_ratio("v1.3.1.1 V2 default DRR=0 sentinel", r,
                A740_DRR_MIN_VSYNC_UNSPEC, A740_DRR_MIN_VSYNC_UNSPEC);
    if (MockV2AddMode(&m, 0) != 0u) {
        fprintf(stderr, "FAIL: v1.3.1.1 V2 default sentinel rejected\n");
        g_fail++;
    }

    /* 5. V2 + DRR enabled + DPU10 ready: 120 Hz exposes {60,1}, 90 Hz keeps {90,1},
     *    both accepted by V2 AddMode with VirtualRefreshRateSupport=1. */
    fill_target_mode(&m, 120u, 1, 1, 0, 1);
    r.Numerator = m.MinNum; r.Denominator = m.MinDen;
    check_ratio("v1.3.1.1 V2+DRR 120Hz", r, 60u, 1u);
    if (MockV2AddMode(&m, 1) != 0u) {
        fprintf(stderr, "FAIL: v1.3.1.1 V2+DRR 120Hz {60,1} rejected\n");
        g_fail++;
    }
    fill_target_mode(&m, 90u, 1, 1, 0, 1);
    r.Numerator = m.MinNum; r.Denominator = m.MinDen;
    check_ratio("v1.3.1.1 V2+DRR 90Hz", r, 90u, 1u);
    if (MockV2AddMode(&m, 1) != 0u) {
        fprintf(stderr, "FAIL: v1.3.1.1 V2+DRR 90Hz {90,1} rejected\n");
        g_fail++;
    }

    /* 6. V2 + DRR enabled but DPU10 not ready or KMDOD safe: sentinel. */
    fill_target_mode(&m, 120u, 1, 1, 0, 0);
    r.Numerator = m.MinNum; r.Denominator = m.MinDen;
    check_ratio("v1.3.1.1 V2+DRR not-ready sentinel", r,
                A740_DRR_MIN_VSYNC_UNSPEC, A740_DRR_MIN_VSYNC_UNSPEC);
    if (MockV2AddMode(&m, 0) != 0u) {
        fprintf(stderr, "FAIL: v1.3.1.1 V2 not-ready sentinel rejected\n");
        g_fail++;
    }
    fill_target_mode(&m, 120u, 1, 1, 1, 1);
    r.Numerator = m.MinNum; r.Denominator = m.MinDen;
    check_ratio("v1.3.1.1 V2+DRR safeKMDOD sentinel", r,
                A740_DRR_MIN_VSYNC_UNSPEC, A740_DRR_MIN_VSYNC_UNSPEC);
    if (MockV2AddMode(&m, 0) != 0u) {
        fprintf(stderr, "FAIL: v1.3.1.1 V2 safeKMDOD sentinel rejected\n");
        g_fail++;
    }

    /* 7. Reading pinned modes: {-1,-1}/{-2,-2}/zero = unspecified (min == VSyncHz),
     *    real {60,1} must NOT be misread as sentinel. */
    if (!A740DrrMinVSyncUnspecified(0xFFFFFFFFu, 0xFFFFFFFFu) ||
        !A740DrrMinVSyncUnspecified(0xFFFFFFFEu, 0xFFFFFFFEu) ||
        !A740DrrMinVSyncUnspecified(0u, 0u) ||
        A740DrrMinVSyncUnspecified(60u, 1u) ||
        A740DrrMinVSyncUnspecified(120u, 1u)) {
        fprintf(stderr, "FAIL: v1.3.1.1 A740DrrMinVSyncUnspecified contract\n");
        g_fail++;
    }
}

static A740_DRR_DISPATCH_IN fast_base(void)
{
    A740_DRR_DISPATCH_IN in;
    memset(&in, 0, sizeof(in));
    in.FromSetTimings = 1;
    in.CfgEnableDrr = 1;
    in.SafeKmdod = 0;
    in.DrrReady = 1;
    in.PathCount = 1;
    in.TargetId = 0u;
    in.PathActive = 1;
    in.PathRemoved = 0;
    in.HasTarget0 = 1;
    in.HasTarget1 = 0;
    in.Target0PathOff = 0;
    in.RotationHoldActive = 0;
    in.TargetHz = 120u;
    in.MinHz = 60u;
    in.CurrentHwHz = 60u;
    in.CurrentTargetHz = 60u;
    in.ActiveSrcW = 3000u;
    in.ActiveSrcH = 2120u;
    in.CurrentSrcW = 3000u;
    in.CurrentSrcH = 2120u;
    in.TargetRot = 2u;
    in.CurrentRot = 2u;
    return in;
}

static void expect_action(const char *name, A740_DRR_DISPATCH_IN in, A740_DRR_ACTION want)
{
    A740_DRR_ACTION got = A740DrrDecideSetTimingsAction(&in);
    if (got != want) {
        fprintf(stderr, "FAIL: dispatch %s: got %d, expected %d\n", name, (int)got, (int)want);
        g_fail++;
    }
}

static void test_drr_policy_runtime(void)
{
    static const unsigned int hz_list[4] = { 60u, 90u, 120u, 144u };
    A740_DRR_DISPATCH_IN in;

    /* VirtualRefreshRateSupport extension gating: cfg=0 means OFF even when ready. */
    if (A740DrrCapsVrrEnabled(0, 0, 1) != 0) { fprintf(stderr, "FAIL: VRR cfg=0 must be 0\n"); g_fail++; }
    if (A740DrrCapsVrrEnabled(1, 0, 1) != 1) { fprintf(stderr, "FAIL: VRR cfg=1 ready must be 1\n"); g_fail++; }
    if (A740DrrCapsVrrEnabled(1, 1, 1) != 0) { fprintf(stderr, "FAIL: VRR safeKMDOD must be 0\n"); g_fail++; }
    if (A740DrrCapsVrrEnabled(1, 0, 0) != 0) { fprintf(stderr, "FAIL: VRR not-ready must be 0\n"); g_fail++; }
    if (A740DrrCapsVrrEnabled(0, 0, 0) != 0) { fprintf(stderr, "FAIL: VRR all-off must be 0\n"); g_fail++; }
    if (A740DrrCapsVrrEnabled(1, 1, 0) != 0) { fprintf(stderr, "FAIL: VRR safe not-ready must be 0\n"); g_fail++; }

    /* MinimumVSyncFreq for 60/90/120/144 Hz under EnableDpu10Drr=0 and 1. */
    for (size_t i = 0u; i < 4u; i++) {
        unsigned int hz = hz_list[i];
        A740_DRR_RATIO r0 = A740DrrMinVSync(hz, 1u, 0, 0, 1);
        A740_DRR_RATIO r1 = A740DrrMinVSync(hz, 1u, 1, 0, 1);
        A740_DRR_RATIO r_notready = A740DrrMinVSync(hz, 1u, 1, 0, 0);
        A740_DRR_RATIO r_safe = A740DrrMinVSync(hz, 1u, 1, 1, 1);

        check_ratio("minVSync drr=0", r0, hz, 1u);
        check_ratio("minVSync drr=1", r1, (hz == 120u) ? 60u : hz, 1u);
        check_ratio("minVSync drr=1 not-ready", r_notready, hz, 1u);
        check_ratio("minVSync drr=1 safe", r_safe, hz, 1u);
    }
    check_ratio("minVSync non-1 denominator unchanged",
                A740DrrMinVSync(120u, 2u, 1, 0, 1), 120u, 2u);

    /* SetTimingsFromVidPn fast-path vs full-commit dispatch. */
    if (A740DrrDecideSetTimingsAction((const A740_DRR_DISPATCH_IN *)0) != A740_DRR_ACTION_FULL_COMMIT) {
        fprintf(stderr, "FAIL: NULL dispatch must be full commit\n");
        g_fail++;
    }

    /* Fast path: 60->120, 120->60, 120->120, 60->60. */
    in = fast_base();
    expect_action("60->120 fast", in, A740_DRR_ACTION_DRR_FAST_PATH);
    in = fast_base();
    in.CurrentHwHz = 120u; in.CurrentTargetHz = 120u;
    in.TargetHz = 60u; in.MinHz = 60u;
    expect_action("120->60 fast", in, A740_DRR_ACTION_DRR_FAST_PATH);
    in = fast_base();
    in.CurrentHwHz = 120u; in.CurrentTargetHz = 120u;
    expect_action("120->120 fast no-op", in, A740_DRR_ACTION_DRR_FAST_PATH);
    in = fast_base();
    in.TargetHz = 60u; in.MinHz = 60u;
    expect_action("60->60 fast no-op", in, A740_DRR_ACTION_DRR_FAST_PATH);

    /* Full commit fallbacks. */
    in = fast_base(); in.FromSetTimings = 0;
    expect_action("not from SetTimings", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.CfgEnableDrr = 0;
    expect_action("EnableDpu10Drr=0", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.SafeKmdod = 1;
    expect_action("safe KMDOD", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.DrrReady = 0;
    expect_action("DPU10 not ready", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.PathCount = 2;
    expect_action("2 paths", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.TargetId = 1u;
    expect_action("target 1 path", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.PathActive = 0;
    expect_action("inactive path", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.PathRemoved = 1;
    expect_action("removed path", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.HasTarget0 = 0;
    expect_action("no target0", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.HasTarget1 = 1;
    expect_action("target1 pinned", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.Target0PathOff = 1;
    expect_action("target0 path off", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.RotationHoldActive = 1;
    expect_action("rotation hold active", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.ActiveSrcW = 3048u;
    expect_action("resolution changed width", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.ActiveSrcH = 2032u;
    expect_action("resolution changed height", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.ActiveSrcW = 0u;
    expect_action("zero active width", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.TargetRot = 3u;
    expect_action("rotation changed", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.TargetRot = 0u;
    expect_action("rotation unpinned", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.TargetHz = 90u; in.MinHz = 60u;
    expect_action("90Hz target full commit", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.TargetHz = 144u; in.MinHz = 60u;
    expect_action("144Hz target full commit", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.MinHz = 120u; /* 120Hz mode without DRR min 60 */
    expect_action("min=120 no DRR range", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.MinHz = 0u;
    expect_action("min=0 missing", in, A740_DRR_ACTION_FULL_COMMIT);
    in = fast_base(); in.CurrentHwHz = 144u;
    expect_action("current 144Hz -> 120Hz full commit", in, A740_DRR_ACTION_FULL_COMMIT);
}

/* ------------------------------------------------------------------------- */
/* Part 2: v1.3.2.0 WDDM 2.7 restore source-level invariants                  */
/* ------------------------------------------------------------------------- */

static void test_wddm27_restore_source_checks(void)
{
    char *hdr = norm_file("src/adreno740.h");
    char *drrh = norm_file("src/disp_drr.h");
    char *ddi = norm_file("src/ddi.c");
    char *disp = norm_file("src/disp.c");
    char *hw = norm_file("src/hw.c");
    char *inf = norm_file("Adreno750.inf");
    char *rc = norm_file("src/adreno740.rc");
    char *body;

    if (!hdr || !drrh || !ddi || !disp || !hw || !inf || !rc) {
        free(hdr); free(drrh); free(ddi); free(disp); free(hw); free(inf); free(rc);
        return;
    }

    /* 1. Interface version restored to WDDM 2.7 (exact v1.2.8.0 surface). */
    expect_has(hdr, "#defineDXGKDDI_INTERFACE_VERSIONDXGKDDI_INTERFACE_VERSION_WDDM2_7",
               "adreno740.h WDDM 2.7 interface restored");
    expect_not(hdr, "DXGKDDI_INTERFACE_VERSION_WDDM2_9",
               "adreno740.h WDDM 2.9 interface removed");
    expect_has(ddi, "_Static_assert(DXGKDDI_INTERFACE_VERSION==DXGKDDI_INTERFACE_VERSION_WDDM2_7,\"WDDM2.7DDIinterface\");",
               "ddi.c static assert WDDM 2.7 interface");
    expect_has(ddi, "_Static_assert(DXGKDDI_INTERFACE_VERSION==0xC004,\"WDDM2.7DDIvalue0xC004\");",
               "ddi.c static assert WDDM 2.7 0xC004");
    expect_not(ddi, "_Static_assert(DXGKDDI_INTERFACE_VERSION==0xE003",
               "ddi.c WDDM 2.9 0xE003 assert removed");
    expect_not(ddi, "DXGKQAITYPE_PHYSICAL_MEMORY_CAPS", "ddi.c WDDM 2.9 QA type 34 removed");
    expect_not(ddi, "DXGKQAITYPE_IOMMU_CAPS", "ddi.c WDDM 2.9 QA type 35 removed");
    expect_not(ddi, "DXGKQAITYPE_64BITONLYCAPS", "ddi.c WDDM 2.9 QA type 47 removed");
    expect_not(ddi, "DXGKQAITYPE_PAGINGPROCESSGPUVASIZE", "ddi.c WDDM 2.9 QA type 48 removed");

    expect_has(ddi, "d.Version=DXGKDDI_INTERFACE_VERSION_WDDM2_7;", "DriverEntry WDDM 2.7 version");
    expect_not(ddi, "d.Version=DXGKDDI_INTERFACE_VERSION_WDDM2_9;", "DriverEntry WDDM 2.9 removed");
    expect_has(ddi, "c->WDDMVersion=g_SafeDisplayPassthrough?DXGKDDI_WDDMv1_2:DXGKDDI_WDDMv2_7;",
               "DRIVERCAPS WDDM 2.7 / safe 1.2");
    expect_has(ddi, "wdc->WDDMVersion=g_SafeDisplayPassthrough?DXGKDDI_WDDMv1_2:DXGKDDI_WDDMv2_7;",
               "WDDMDEVICECAPS WDDM 2.7 / safe 1.2");
    expect_not(ddi, "DXGKDDI_WDDMv2_9", "ddi.c no WDDM 2.9 capability");
    expect_not(ddi, "MaxHwQueuedFlips", "ddi.c no WDDM 2.9 flip-queue caps");
    expect_not(ddi, "HwQueuedFlipCaps", "ddi.c no WDDM 2.9 flip-queue caps struct");

    /* v1.3.1.1 QueryAdapterInfo NULL pointer hardening stays intact. */
    expect_has(ddi, "if(Q==NULL){returnSTATUS_INVALID_PARAMETER;}", "TgQueryAdapterInfo NULL Q guard");
    expect_has(ddi, "if(Q->pOutputData==NULL&&Q->OutputDataSize!=0u){returnSTATUS_INVALID_PARAMETER;}",
               "TgQueryAdapterInfo NULL output guard");
    expect_has(ddi, "if(c==NULL||(SIZE_T)Q->OutputDataSize<sizeof(*c)){returnSTATUS_BUFFER_TOO_SMALL;}",
               "DRIVERCAPS full sizeof(*c) check preserved");
    expect_has(ddi, "if(ext==NULL||Q->OutputDataSize<sizeof(*ext)){returnSTATUS_BUFFER_TOO_SMALL;}",
               "DISPLAY_DRIVERCAPS_EXTENSION NULL guard preserved");

    /* 2. Proven WDDM 2.7 display DDI surface: no WDDM 2.9 DDIs registered. */
    expect_has(ddi, "d.DxgkDdiCommitVidPn=TgCommitVidPn;", "DriverEntry CommitVidPn");
    expect_has(ddi, "d.DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay3=TgSetVidPnSourceAddressWithMultiPlaneOverlay3;",
               "DriverEntry MPO3 SetVidPnSourceAddress");
    expect_has(ddi, "d.DxgkDdiControlInterrupt2=TgControlInterrupt2;", "DriverEntry ControlInterrupt2");
    expect_has(ddi, "d.DxgkDdiControlInterrupt3=TgControlInterrupt3;", "DriverEntry ControlInterrupt3");
    expect_not(ddi, "DxgkDdiSetTimingsFromVidPn", "ddi.c NO SetTimingsFromVidPn registration");
    expect_not(ddi, "TgSetTimingsFromVidPn", "ddi.c no SetTimingsFromVidPn stub");
    expect_not(ddi, "DxgkDdiSetFlipQueueLogBuffer", "ddi.c NO SetFlipQueueLogBuffer registration");
    expect_not(ddi, "TgSetFlipQueueLogBuffer", "ddi.c no SetFlipQueueLogBuffer stub");
    expect_not(ddi, "DxgkDdiUpdateFlipQueueLog", "ddi.c NO UpdateFlipQueueLog registration");
    expect_not(ddi, "TgUpdateFlipQueueLog", "ddi.c no UpdateFlipQueueLog stub");
    expect_not(ddi, "DxgkDdiCancelQueuedFlips", "ddi.c NO CancelQueuedFlips registration");
    expect_not(ddi, "TgCancelQueuedFlips", "ddi.c no CancelQueuedFlips stub");
    expect_not(ddi, "DxgkDdiSetInterruptTargetPresentId", "ddi.c NO SetInterruptTargetPresentId registration");
    expect_not(ddi, "TgSetInterruptTargetPresentId", "ddi.c no SetInterruptTargetPresentId stub");

    /* 3. disp.c: V1 VidPn interface only; never touch MinimumVSyncFreq sentinel. */
    expect_not(disp, "DispSetTimingsFromVidPn", "disp.c SetTimingsFromVidPn removed");
    expect_not(disp, "DispApplyDrrTiming", "disp.c DispApplyDrrTiming removed");
    expect_not(disp, "FillTargetModeMinVSync", "disp.c FillTargetModeMinVSync removed");
    expect_not(disp, "DispVidPnIfIsV2", "disp.c DispVidPnIfIsV2 removed");
    expect_not(disp, "DXGK_VIDPN_INTERFACE_VERSION_V2", "disp.c no WDDM 2.9 V2 VidPn interface");
    expect_has(disp, "returnDxgk->DxgkCbQueryVidPnInterface(VidPn,DXGK_VIDPN_INTERFACE_VERSION_V1,Out);",
               "disp.c queries V1 VidPn interface only");
    expect_not(disp, "MinimumVSyncFreq", "disp.c never touches WDDM 2.9 MinimumVSyncFreq (sentinel preserved)");
    expect_not(disp, "FromSetTimings", "disp.c no SetTimings commit plumbing");
    expect_not(disp, "VirtualRefreshRateSupport", "disp.c no VirtualRefreshRateSupport");
    expect_not(hdr, "DispSetTimingsFromVidPn", "adreno740.h DispSetTimingsFromVidPn decl removed");
    expect_not(hdr, "DispSetDrrEnabled", "adreno740.h DispSetDrrEnabled decl removed");
    expect_not(hdr, "DispDpu10DrrReady", "adreno740.h DispDpu10DrrReady decl removed");
    /* Pure-C 0x113 sentinel helpers remain for host validation. */
    expect_has(drrh, "#defineA740_DRR_MIN_VSYNC_UNSPEC0xFFFFFFFFu", "disp_drr.h V1 sentinel constant");
    expect_has(drrh, "A740DrrMinVSyncUnspecified(unsignedintNum,unsignedintDen)",
               "disp_drr.h sentinel classifier");

    /* 4. DispCommitVidPn mirrors proven v1.2.8.0 + g_FreezeInFb cannot stay stuck. */
    body = extract_body(disp, "NTSTATUSDispCommitVidPn(PDXGKRNL_INTERFACEDxgk,constDXGKARG_COMMITVIDPN*A)");
    if (!body) { fprintf(stderr, "FAIL: missing DispCommitVidPn body\n"); g_fail++; }
    else {
        expect_has(body, "returnDispCommitVidPnInternal(Dxgk,&p);",
                   "DispCommitVidPn delegates to internal core");
        expect_not(body, "FromSetTimings", "DispCommitVidPn params contain no SetTimings flag");
        free(body);
    }
    body = extract_body(disp, "staticNTSTATUSDispCommitVidPnInternal(PDXGKRNL_INTERFACEDxgk,constA740_DISP_COMMIT_PARAMS*P)");
    if (!body) { fprintf(stderr, "FAIL: missing DispCommitVidPnInternal body\n"); g_fail++; }
    else {
        expect_has(body, "if(hasTgt0&&(hz==60u||hz==90u||hz==120u||hz==144u)){",
                   "CommitVidPn DFPS refresh list intact");
        expect_has(body, "if(g_HwPanelHz!=hz){", "CommitVidPn DFPS switch path intact");
        expect_has(body, "InterlockedExchange(&g_FreezeInFb,1);", "CommitVidPn engages DFPS freeze");
        expect_has(body, "}elseif(InterlockedCompareExchange(&g_FreezeInFb,0,0)!=0){",
                   "CommitVidPn same-rate stale-freeze guard present");
        expect_has(body, "if(untilQpc==0||qNow.QuadPart>=untilQpc){InterlockedExchange(&g_FreezeInFb,0);g_ShadowDirty=TRUE;}",
                   "CommitVidPn clears expired DFPS freeze (never stuck)");
        expect_has(body, "InterlockedExchange(&g_FreezeInFb,0);InterlockedExchange64(&g_ModeSwitchUntilQpc,0);InterlockedExchange(&g_DfpsHoldLogCnt,0);",
                   "CommitVidPn panel-off clears DFPS freeze state");
        expect_has(body, "BOOLEANmatchTgt0=(hasTgt0&&((LONG)P->AffectedVidPnSourceId==tgt0Src||",
                   "CommitVidPn matchTgt0 restored to v1.2.8.0");
        expect_has(body, "BOOLEANmatchTgt1=(hasTgt1&&((LONG)P->AffectedVidPnSourceId==tgt1Src||",
                   "CommitVidPn matchTgt1 restored to v1.2.8.0");
        expect_has(body, "if(g_ScanCount>0u&&InterlockedCompareExchange(&g_FreezeInFb,0,0)!=0){",
                   "CommitVidPn keeps frozen desktop across DFPS switch");
        expect_has(body, "if(!hasTgt0||P->PathPoweredOff){", "CommitVidPn Target 0 path-off branch present");
        expect_has(body, "elseif(P->PathPowerTransition&&InterlockedCompareExchange(&g_Tgt0Visible,0,0)==0){",
                   "CommitVidPn power transition branch present");
        free(body);
    }
    expect_min_count(disp, "P->PathPoweredOff", 4u,
                     "CommitVidPnInternal keeps legacy P->PathPoweredOff branches");
    expect_has(disp, "LONGwasBlank=DispSetPanelBlank(0);g_ShadowDirty=TRUE;if(InterlockedCompareExchange(&g_FreezeInFb,0,0)!=0){",
               "DispSetVisibility(vis=1) clears expired DFPS freeze before kick");

    /* 5. VirtualRefreshRateSupport = 0: WDDM 2.7 extension has no VRR field at all. */
    expect_not(ddi, "VirtualRefreshRateSupport", "ddi.c no VirtualRefreshRateSupport (WDDM 2.7)");
    expect_has(ddi, "staticBOOLEANg_CfgEnableDpu10Drr=FALSE;", "EnableDpu10Drr default 0 retained");
    expect_has(ddi, "g_CfgEnableDpu10Drr=(TgReadParametersDword(L\"EnableDpu10Drr\")==1u)?TRUE:FALSE;",
               "EnableDpu10Drr config read retained");
    expect_not(disp, "g_DrrCfgEnabled", "disp.c unused DRR cfg state removed");

    /* 6. Version tokens 1.3.5.0 / WDDM 2.7. */
    expect_has(inf, "DriverVer=12/31/2026,1.3.5.0", "INF DriverVer 1.3.5.0");
    expect_has(inf, "WDDM2.7DriverDisk", "INF WDDM 2.7 Disk");
    expect_not(inf, "WDDM2.9", "INF stale WDDM 2.9 Disk removed");
    expect_not(inf, "1.2.8.0", "INF stale 1.2.8.0");
    expect_not(inf, "1.3.1.0", "INF stale 1.3.1.0");
    expect_not(inf, "1.3.1.1", "INF stale 1.3.1.1");
    expect_not(inf, "1.3.2.0", "INF stale 1.3.2.0");
    expect_not(inf, "1.3.3.0", "INF stale 1.3.3.0");
    expect_has(rc, "FILEVERSION1,3,5,0", "RC FILEVERSION 1.3.5.0");
    expect_has(rc, "PRODUCTVERSION1,3,5,0", "RC PRODUCTVERSION 1.3.5.0");
    expect_has(rc, "VALUE\"FileVersion\",\"1.3.5.0\\0\"", "RC FileVersion 1.3.5.0");
    expect_has(rc, "VALUE\"ProductVersion\",\"1.3.5.0\\0\"", "RC ProductVersion 1.3.5.0");
    expect_has(rc, "WDDM2.7Kernel-ModeDisplay&3DDriver\\0", "RC WDDM 2.7 description");
    expect_not(rc, "WDDM2.9", "RC stale WDDM 2.9 description removed");
    expect_not(rc, "1,3,1,1", "RC stale 1.3.1.1");
    expect_not(rc, "1,3,2,0", "RC stale 1.3.2.0");
    expect_not(rc, "1,3,3,0", "RC stale 1.3.3.0");
    expect_has(ddi, "Adreno750WDDM2.7KMDv1.3.5.0", "ddi.c DriverEntry banner 1.3.5.0");
    expect_has(ddi, "Adreno750v1.3.5.0ready", "ddi.c StartDevice banner 1.3.5.0");
    expect_not(ddi, "Adreno750WDDM2.9KMD", "ddi.c stale WDDM 2.9 banner removed");
    expect_not(ddi, "v1.3.1.1ready", "ddi.c stale v1.3.1.1 banner removed");
    expect_not(ddi, "v1.3.2.0ready", "ddi.c stale v1.3.2.0 banner removed");
    expect_not(ddi, "v1.3.3.0ready", "ddi.c stale v1.3.3.0 banner removed");

    /* 7. Wave 1 + Wave 2 GPU performance boosts stay 100% intact. */
    expect_has(inf, "HardwareInformation.qwMemorySize,0x000B0001,0x00,0x00,0x00,0xC0,0x01,0x00,0x00,0x00",
               "INF 7 GiB qwMemorySize intact");
    expect_has(inf, "MESA_SHADER_CACHE_DIR\",0x00000000,\"C:\\ProgramData\\Adreno750\\ShaderCache\"",
               "INF MESA_SHADER_CACHE_DIR intact");
    expect_has(inf, "MESA_SHADER_CACHE_MAX_SIZE\",0x00000000,\"2G\"",
               "INF MESA_SHADER_CACHE_MAX_SIZE=2G intact");
    expect_has(inf, "MESA_GLSL_CACHE_DISABLE\",0x00000000,\"false\"",
               "INF MESA_GLSL_CACHE_DISABLE=false intact");
    expect_has(inf, "MESA_GLSL_CACHE_DIR\",0x00000000,\"C:\\ProgramData\\Adreno750\\ShaderCache\"",
               "INF MESA_GLSL_CACHE_DIR intact");
    expect_has(inf, "DXVK_STATE_CACHE_PATH\",0x00000000,\"C:\\ProgramData\\Adreno750\\ShaderCache\"",
               "INF DXVK_STATE_CACHE_PATH intact");
    expect_has(inf, "VKD3D_SHADER_CACHE_PATH\",0x00000000,\"C:\\ProgramData\\Adreno750\\ShaderCache\"",
               "INF VKD3D_SHADER_CACHE_PATH intact");
    expect_not(inf, "MESA_VK_ENABLE_SUBMIT_THREAD",
               "INF must NOT set global MESA_VK_ENABLE_SUBMIT_THREAD");
    expect_has(hdr, "#defineA740_MAX_BO_BYTES(1024ULL*1024ULL*1024ULL)",
               "adreno740.h 1 GiB single BO limit intact");
    expect_has(hw, "g_Sm8650GpuBwLvl[A740_GPU_NUM_OPP_LEVELS]={1u,3u,3u,5u,5u,7u,7u,9u,9u,9u,9u,9u};",
               "hw.c bus-max BW table intact");
    expect_has(hw, "g_DcvsWakeBoostPending", "hw.c event-driven 903 MHz app-submit DCVS wake retained");
    expect_has(hw, "231000000u,310000000u,366000000u,422000000u,500000000u,578000000u,",
               "hw.c SM8650 OPP table (231..903 MHz) intact");
    expect_has(inf, "ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE", "INF video env preserved");
    expect_has(inf, "ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA", "INF AV1 env preserved");

    free(hdr); free(drrh); free(ddi); free(disp); free(hw); free(inf); free(rc);
}

int main(void)
{
    test_drr_policy_runtime();
    test_v1311_target_mode_minsync_regression();
    test_wddm27_restore_source_checks();
    if (g_fail == 0) {
        printf("ALL v1.3.3.0 WDDM 2.7 restore + DRR policy HOST TESTS PASSED!\n");
        return 0;
    }
    fprintf(stderr, "%d v1.3.3.0 WDDM 2.7 restore / DRR HOST CHECK(S) FAILED\n", g_fail);
    return 1;
}
