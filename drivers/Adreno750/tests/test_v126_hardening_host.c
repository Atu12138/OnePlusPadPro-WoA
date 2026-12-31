/*
 * test_v126_hardening_host.c - Adreno750 v1.2.6.3 + v1.2.7.0 host regression checks
 *
 * Verifies the source-level invariants of the v1.2.6.x hardening changes and
 * the v1.2.7.0 WDDM 2.7 HDR10 / DRR gate changes:
 *   1. DPU10 4-plane MPO: CTL_LAYER_EXT4 offset 0xB8 fix, empty (0-plane)
 *      plan single-plane restore on vis=0 -> vis=1, EnableDpu10Mpo default 0.
 *   2. DPU10 HW DSPP Gamma: SetTargetGamma DDI wired through ddi.c -> disp.c,
 *      user ramp persistence across VidPn DEFAULT path updates.
 *   3. Devfreq: 32-bit XOCLK_0 busy sampling + counter self-heal + submit-rate
 *      903 MHz boost + rate-limited OPP transition logging (top always logged).
 *   4. Runtime IFPC: HwStopLockedEx keepalive ref cleanup (wasIfpcEnabled) and
 *      idle-drop hold release.
 *   5. Version 1.2.7.0 in INF / RC / ddi.c banner.
 *      v1.2.7.0: SetTargetAdjustedColorimetry2 + SetTargetAdjustedColorimetry
 *      registered in DriverEntry and implemented in disp.c (store SdrWhiteLevel,
 *      log target/fmtBitDepths/stdColorimetryFlags, STATUS_SUCCESS on NULL/zeroed);
 *      MPO3 pHDRMetaData HDR10 tracking logs only on change; DISPLAY_DRIVERCAPS_EXTENSION
 *      HDR bits stay zeroed by default (EnableDpu10Hdr default 0, cached at StartDevice)
 *      and are only set when EnableDpu10Hdr == 1 && !safeKMDOD && DispDpu10HdrReady().
 *      v1.2.7.0: EnableDpu10Drr DWORD (default 0) cached/logged at StartDevice;
 *      DRR strictly needs WDDM 2.9 headers (VirtualRefreshRateSupport) so WDDM 2.7
 *      stays unchanged (audit: /tmp/drr_wddm_audit.md).
 *   6. v1.2.6.2 IFPC P0/P1 audit fixes: HwGmuGxIsOn() fence+GDSC/clock wake gate
 *      at all 7 wake sites, ISR 2000us + GIC SPI mask/DPC restore, CX-alias
 *      RBBM_STATUS + DDR CP_RPTR shadow, HwKeepaliveRefUpdate <= DISPATCH_LEVEL
 *      SyncEx, HaltCpLocked/ProgramA740 OOB guards, 0x1F842/0x1F840 RMW.
 *
 * Build with: clang -fsanitize=address,undefined -Wall -Wextra -Werror \
 *             -I src tests/test_v126_hardening_host.c -o /tmp/test_v126_hardening_host
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static int g_fail = 0;

static char *dir_of_file(const char *file)
{
    char *out = (char *)malloc(strlen(file) + 2);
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
    size_t need = strlen(dir) + strlen(rel) + 16;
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

/* Replace C comments with spaces (preserve string literals). */
static char *strip_comments(const char *s)
{
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1u);
    if (!out) return NULL;
    size_t o = 0;
    int state = 0; /* 0 code, 1 line comment, 2 block comment, 3 string, 4 char */
    for (size_t i = 0; i < n; i++) {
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

/* Remove all ASCII whitespace so source checks are formatting-insensitive. */
static char *compact_ws(const char *s)
{
    size_t n = strlen(s), o = 0;
    char *out = (char *)malloc(n + 1u);
    if (!out) return NULL;
    for (size_t i = 0; i < n; i++) {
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
        fprintf(stderr, "FAIL: %s: forbidden token still present: %s\n", what, needle);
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
    if (!raw) return NULL;
    char *stripped = strip_comments(raw);
    free(raw);
    if (!stripped) return NULL;
    char *norm = compact_ws(stripped);
    free(stripped);
    return norm;
}

/* Extract the brace-delimited body of the function definition at normalized signature sig.
 * Skips forward declarations (signature followed by ';') and matches only signature '{'. */
static char *extract_body(const char *norm, const char *sig)
{
    size_t slen = strlen(sig);
    const char *p = norm;
    const char *b = NULL;
    while ((p = strstr(p, sig)) != NULL) {
        if (p[slen] == '{') {
            b = p + slen;
            break;
        }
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
    if (out == NULL) return NULL;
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
    expect_has(body, needle, what);
    free(body);
}

static void expect_body_not(const char *norm, const char *sig, const char *needle,
                            const char *what)
{
    char *body = extract_body(norm, sig);
    if (body == NULL) {
        fprintf(stderr, "FAIL: %s: function body not found: %s\n", what, sig);
        g_fail++;
        return;
    }
    expect_not(body, needle, what);
    free(body);
}

static void test_dpu10_mpo_hardening(void)
{
    char *disp = norm_file("src/disp.c");
    if (!disp) return;

    /* EXT4 offset fix: CTL_LAYER_EXT4(+0xB8) not +0xD0 */
    expect_has(disp, "MmioW32(g_MdpVa,g_ActiveCtlOff+0xB8u+m*4u,0u);",
               "disp.c CTL_LAYER_EXT4 offset");
    expect_not(disp, "0xD0u+m*4u", "disp.c stale EXT4 0xD0 offset");

    /* Empty (0-plane) DPU10 MPO restore helper + hooking in DispPanelScanoutLocked */
    expect_has(disp, "staticBOOLEANDispD10MpoRestoreSinglePlaneIfEmptyLocked(VOID)",
               "disp.c empty MPO restore helper");
    expect_min_count(disp, "DispD10MpoRestoreSinglePlaneIfEmptyLocked()", 2u,
                     "disp.c empty MPO restore helper call sites (pre + post commit)");
    expect_has(disp, "MmioW32(g_MdpVa,g_ActiveCtlOff+0x0FCu,DPU10_CTL_FETCH_VIG);",
               "disp.c restore CTL_FETCH_PIPE_ACTIVE=0xF0000");
    expect_has(disp, "DispWrite4SliceFlipLocked(fbPa,flagPa,pitch,flagPitch,srcFmt,unpack,isUbwc,TRUE,TRUE,DispD10PrimaryColorSpace(NULL));",
               "disp.c restore 4-slice single-plane write");
    expect_has(disp, "g_D10LastSpValid=TRUE;g_D10LastSpFbPa=FbPa;",
               "disp.c save last single-plane params in DispWrite4SliceFlipLocked");
    expect_has(disp, "g_D10LastSpSrcUnpack=IsUbwc?0x03010002u:SrcUnpack;",
               "disp.c save UBWC4 unpack");
    expect_has(disp, "InterlockedCompareExchange64(&g_RotationUntil,0,0)==0",
               "disp.c empty-MPO restore gated on rotation hold");
    expect_has(disp, "if(!g_ActiveMpoPlan.valid||!g_ActiveMpoPlan.d10||g_ActiveMpoPlan.pipe_count!=0u){returnFALSE;}",
               "disp.c empty-MPO restore plan guard");

    /* EnableDpu10Mpo remains registry-controlled, default 0 */
    expect_has(disp, "ULONGlen=0u,v=0u;", "disp.c EnableDpu10Mpo default 0");
    expect_has(disp, "RtlInitUnicodeString(&name,L\"EnableDpu10Mpo\");",
               "disp.c EnableDpu10Mpo registry name");
    expect_has(disp, "g_Dpu10MpoEnabled=(DispReadEnableDpu10Mpo()!=0u)?TRUE:FALSE;",
               "disp.c EnableDpu10Mpo runtime gate");

    /* Critical silicon rules intact: no split_en != 1 in detect_lost, no CTL_FLUSH bit31 */
    expect_not(disp, "split_en!=1", "disp.c CRITICAL: A740_D10_TOP_SPLIT_EN reads 0 on OPD2404");

    free(disp);
}

static void test_dpu10_gamma_hardening(void)
{
    char *disp = norm_file("src/disp.c");
    char *ddi  = norm_file("src/ddi.c");
    char *hdr  = norm_file("src/adreno740.h");
    if (!disp || !ddi || !hdr) { free(disp); free(ddi); free(hdr); return; }

    /* disp.c: SetTargetGamma entry + user-ramp persistence against VidPn DEFAULT */
    expect_has(disp, "NTSTATUSDispSetTargetGamma(constDXGKARG_SETTARGETGAMMA*A)",
               "disp.c DispSetTargetGamma definition");
    expect_has(disp, "disp:SetTargetGammatarget=%utype=%usize=%llu",
               "disp.c SetTargetGamma log");
    expect_has(disp, "returnDispApplyGammaRamp(ramp,TRUE);",
               "disp.c SetTargetGamma -> DispApplyGammaRamp");
    expect_has(disp, "staticBOOLEANDispGammaRampIsIdentity(constD3DDDI_GAMMA_RAMP_RGB256x3x16*Tbl)",
               "disp.c gamma identity detection");
    expect_has(disp, "g_TgtGammaUserActive=FALSE;", "disp.c user ramp reset");
    expect_has(disp, "g_TgtGammaUserActive=TRUE;", "disp.c user ramp activation");
    expect_min_count(disp, "g_TgtGammaUserActive&&", 2u,
                     "disp.c VidPn DEFAULT path preserves active user gamma ramp");
    expect_has(disp, "disp:GammaRampDPU10hwGC=%uuseGc=%upending=%ucpuLut=%utype=%lusize=%llu",
               "disp.c DPU10 gamma log includes type/size");

    /* adreno740.h declaration */
    expect_has(hdr, "NTSTATUSDispSetTargetGamma(constDXGKARG_SETTARGETGAMMA*A);",
               "adreno740.h DispSetTargetGamma declaration");

    /* ddi.c: TgSetTargetGamma wired into DRIVER_INITIALIZATION_DATA */
    expect_has(ddi, "staticNTSTATUSAPIENTRYTgSetTargetGamma(constHANDLEhAdapter,constDXGKARG_SETTARGETGAMMA*A)",
               "ddi.c TgSetTargetGamma");
    expect_has(ddi, "returnDispSetTargetGamma(A);", "ddi.c TgSetTargetGamma forwards");
    expect_has(ddi, "d.DxgkDdiSetTargetGamma=TgSetTargetGamma;",
               "ddi.c DriverEntry DxgkDdiSetTargetGamma assignment");

    free(disp); free(ddi); free(hdr);
}

static void test_dcvs_v126_hardening(void)
{
    char *hw = norm_file("src/hw.c");
    if (!hw) return;

    /* 32-bit XOCLK_0 low-only sampling + wrap-safe delta helpers */
    expect_has(hw, "ULONGlo=GmuDwR32Base(gmu,0x1F844u);",
               "hw.c HwReadGpuBusyCycles reads 32-bit low only");
    expect_not(hw, "0x1F845u", "hw.c stale 64-bit hi word read 0x1F845");
    expect_has(hw, "uint32_tdBusyTicks=A740DcvsBusyTicksDelta((uint32_t)g_DcvsLastBusy,curBusy);",
               "hw.c wrap-safe busy tick delta");
    expect_has(hw, "BOOLEANsubmitHeavy=(BOOLEAN)A740DcvsSubmitSustainedLoad(submitDelta,elapsedUs);",
               "hw.c submit-rate sustained load detection");
    expect_has(hw, "if(submitHeavy||busyUs*100ULL>elapsedUs*A740_DFSO_UPTHRESHOLD){desiredHz=g_Sm8650GpuOppHz[A740_GPU_TOP_OPP_IDX];}",
               "hw.c submitHeavy forces top 903 MHz OPP");

    /* Submit counter increment + counter self-heal */
    expect_has(hw, "InterlockedIncrement(&g_DcvsSubmitCount);",
               "hw.c HwDcvsOnSubmitFast submit counter");
    expect_has(hw, "(void)HwEnsureBusyCounterLocked();",
               "hw.c HwDcvsTickLocked arms busy counter");
    expect_has(hw, "GmuDwW32(0x23B0Eu,0xFF000000u);GmuDwW32(0x1F841u,(sel0&~0xFFu)|0x20u);GmuDwW32(0x1F840u,en|1u);",
               "hw.c HwEnsureBusyCounterLocked reference sequence");

    /* OPP transition logging: every transition, rate-limited, 903 MHz always captured */
    expect_has(hw, "staticVOIDHwDcvsLogOppLocked(LPCSTRTag,ULONGOldOpp,ULONGNewOpp,",
               "hw.c OPP transition logger");
    expect_has(hw, "if(!A740DcvsShouldLogOpp(OldOpp,NewOpp,allow))return;",
               "hw.c OPP log rate limiter/top capture");
    expect_min_count(hw, "HwDcvsLogOppLocked(", 3u,
                     "hw.c OPP logger calls (wake/idle/governor)");
    expect_not(hw, "g_DcvsVotes<=16u", "hw.c legacy sparse vote-only logging");
    expect_not(hw, "g_DcvsVotes%64u", "hw.c legacy modulo-64 logging");

    /* IFPC audit fixes */
    expect_has(hw, "BOOLEANwasIfpcEnabled=g_IfpcEnabled;",
               "hw.c HwStopLockedEx snapshots IFPC enable before clearing it");
    expect_has(hw, "if(wasIfpcEnabled&&g_Gmu!=NULL){",
               "hw.c HwStopLockedEx keepalive ref cleanup reachable");
    expect_has(hw, "LONGprevRef=InterlockedExchange(&g_KeepaliveRef,0);",
               "hw.c HwStopLockedEx resets keepalive refcount");
    expect_not(hw, "if(g_IfpcEnabled&&g_Gmu!=NULL&&InterlockedCompareExchange(&g_KeepaliveRef",
               "hw.c dead keepalive cleanup branch removed");
    expect_has(hw, "HwIfpcHoldReleaseLocked();HwDcvsLogOppLocked(\"idle\"",
               "hw.c idle drop releases IFPC keepalive hold");
    expect_has(hw, "if(g_IfpcEnabled&&g_HwReady&&g_OobReleased){BOOLEANwantHold=(busyUs*100ULL>=elapsedUs*35ULL);",
               "hw.c IFPC hold exact syntax preserved (test_a750_v124_host.c)");

    free(hw);
}

static void test_version_bump(void)
{
    char *inf = norm_file("Adreno750.inf");
    char *rc  = norm_file("src/adreno740.rc");
    char *ddi = norm_file("src/ddi.c");
    char *hdr = norm_file("src/adreno740.h");
    if (!inf || !rc || !ddi || !hdr) { free(inf); free(rc); free(ddi); free(hdr); return; }

    expect_has(inf, "DriverVer=12/31/2026,1.3.5.0", "Adreno750.inf DriverVer 1.3.5.0");
    expect_has(rc, "FILEVERSION1,3,5,0", "adreno740.rc FILEVERSION 1.3.5.0");
    expect_has(rc, "PRODUCTVERSION1,3,5,0", "adreno740.rc PRODUCTVERSION 1.3.5.0");
    expect_has(rc, "VALUE\"FileVersion\",\"1.3.5.0\\0\"", "adreno740.rc FileVersion string");
    expect_has(rc, "VALUE\"ProductVersion\",\"1.3.5.0\\0\"", "adreno740.rc ProductVersion string");
    expect_has(hdr, "#defineA740_KMD_VERSION_STR\"1.3.5.0\"",
               "adreno740.h A740_KMD_VERSION_STR 1.3.5.0");
    expect_not(inf, "1.3.2.0", "Adreno750.inf stale 1.3.2.0");
    expect_not(inf, "1.3.3.0", "Adreno750.inf stale 1.3.3.0");
    expect_not(rc, "1,3,2,0", "adreno740.rc stale 1.3.2.0");
    expect_not(rc, "1,3,3,0", "adreno740.rc stale 1.3.3.0");
    expect_not(rc, "1,2,8,0", "adreno740.rc stale 1.2.8.0");
    expect_has(ddi, "Adreno750WDDM2.7KMDv1.3.5.0", "ddi.c DriverEntry banner v1.3.5.0");
    expect_has(ddi, "Adreno750v1.3.5.0ready", "ddi.c StartDevice banner v1.3.5.0");
    expect_not(ddi, "WDDM2.7KMDv1.3.2.0", "ddi.c stale v1.3.2.0 DriverEntry banner");
    expect_not(ddi, "v1.3.2.0ready", "ddi.c stale v1.3.2.0 StartDevice banner");
    expect_not(ddi, "WDDM2.7KMDv1.3.3.0", "ddi.c stale v1.3.3.0 DriverEntry banner");
    expect_not(ddi, "v1.3.3.0ready", "ddi.c stale v1.3.3.0 StartDevice banner");
    expect_not(inf, "1.2.8.0", "Adreno750.inf stale 1.2.8.0");
    expect_not(ddi, "v1.2.8.0ready", "ddi.c stale v1.2.8.0 banner");

    free(inf); free(rc); free(ddi); free(hdr);
}

static void test_hdr10_v1263_guard(void)
{
    char *ddi  = norm_file("src/ddi.c");
    char *disp = norm_file("src/disp.c");
    char *mpo  = norm_file("src/disp_mpo.c");
    char *hw   = norm_file("src/hw.c");
    char *hdr  = norm_file("src/adreno740.h");
    if (!ddi || !disp || !mpo || !hw || !hdr) { free(ddi); free(disp); free(mpo); free(hw); free(hdr); return; }

    /* v1.2.7.0: DISPLAY_DRIVERCAPS_EXTENSION stays zeroed by default and only
     * advertises HDR10 bits when EnableDpu10Hdr == 1 (cached at StartDevice) &&
     * !g_SafeDisplayPassthrough && DispDpu10HdrReady(). */
    expect_has(ddi, "caseDXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION:{",
               "ddi.c display driver caps extension case");
    expect_body_has(ddi, "caseDXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION:",
                    "RtlZeroMemory(ext,Q->OutputDataSize);",
                    "ddi.c display driver caps extension zeroed");
    expect_body_has(ddi, "caseDXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION:",
                    "if(g_CfgEnableDpu10Hdr!=0u&&!g_SafeDisplayPassthrough&&DispDpu10HdrReady()){if((g_CfgEnableDpu10Hdr&1u)!=0u)ext->HdrARGB10ScanoutSupport=1;if((g_CfgEnableDpu10Hdr&2u)!=0u)ext->HdrFP16ScanoutSupport=1;if((g_CfgEnableDpu10Hdr&4u)!=0u)ext->Hdr10MetadataSupport=1;",
                    "ddi.c HDR extension bits fine-grained bitmask (1=ARGB10 2=FP16 4=HDR10Meta) gated by cfg != 0 + safeKMDOD + DPU10 ready");
    expect_body_has(ddi, "caseDXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION:",
                    "returnSTATUS_SUCCESS;",
                    "ddi.c display driver caps extension returns success");

    /* EnableDpu10Hdr / EnableDpu10Drr registry gates: cached at StartDevice, default 0 */
    expect_has(ddi, "staticULONGg_CfgEnableDpu10Hdr=0u;",
               "ddi.c EnableDpu10Hdr cached default 0 bitmask");
    expect_has(ddi, "staticBOOLEANg_CfgEnableDpu10Drr=FALSE;",
               "ddi.c EnableDpu10Drr cached default FALSE/0");
    expect_has(ddi, "staticULONGTgReadParametersDword(PCWSTRValueName)",
               "ddi.c registry DWORD reader helper");
    expect_has(ddi, "g_CfgEnableDpu10Hdr=TgReadParametersDword(L\"EnableDpu10Hdr\")&0x7u;",
               "ddi.c EnableDpu10Hdr read at StartDevice (bitmask & 0x7)");
    expect_has(ddi, "g_CfgEnableDpu10Drr=(TgReadParametersDword(L\"EnableDpu10Drr\")==1u)?TRUE:FALSE;",
               "ddi.c EnableDpu10Drr read at StartDevice (exact == 1)");
    expect_has(ddi, "StartDevice:cfgEnableDpu10Hdr=0x%x(1=ARGB102=FP164=HDR10Meta;default0=safe)EnableDpu10Drr=%u",
               "ddi.c StartDevice HDR bitmask/DRR cfg log");

    /* v1.2.7.0: complete WDDM 2.7 HDR10 colorimetry DDIs registered in DriverEntry */
    expect_has(ddi, "staticNTSTATUSAPIENTRYTgSetTargetAdjustedColorimetry2(constHANDLEhAdapter,DXGKARG_SETTARGETADJUSTEDCOLORIMETRY2*A)",
               "ddi.c TgSetTargetAdjustedColorimetry2 definition");
    expect_has(ddi, "returnDispSetTargetAdjustedColorimetry2(A);",
               "ddi.c TgSetTargetAdjustedColorimetry2 forwards to disp.c");
    expect_has(ddi, "d.DxgkDdiSetTargetAdjustedColorimetry2=TgSetTargetAdjustedColorimetry2;",
               "ddi.c DriverEntry DxgkDdiSetTargetAdjustedColorimetry2 assignment");
    expect_has(ddi, "staticNTSTATUSAPIENTRYTgSetTargetAdjustedColorimetry(constHANDLEhAdapter,D3DDDI_VIDEO_PRESENT_TARGET_IDTargetId,DXGK_COLORIMETRYAdjustedColorimetry)",
               "ddi.c TgSetTargetAdjustedColorimetry definition");
    expect_has(ddi, "returnDispSetTargetAdjustedColorimetry(TargetId,&AdjustedColorimetry);",
               "ddi.c TgSetTargetAdjustedColorimetry forwards to disp.c");
    expect_has(ddi, "d.DxgkDdiSetTargetAdjustedColorimetry=TgSetTargetAdjustedColorimetry;",
               "ddi.c DriverEntry DxgkDdiSetTargetAdjustedColorimetry assignment");
    expect_has(hdr, "NTSTATUSDispSetTargetAdjustedColorimetry2(constDXGKARG_SETTARGETADJUSTEDCOLORIMETRY2*A);",
               "adreno740.h DispSetTargetAdjustedColorimetry2 declaration");
    expect_has(hdr, "NTSTATUSDispSetTargetAdjustedColorimetry(D3DDDI_VIDEO_PRESENT_TARGET_IDTargetId,constDXGK_COLORIMETRY*AdjustedColorimetry);",
               "adreno740.h DispSetTargetAdjustedColorimetry declaration");

    /* disp.c: colorimetry2 stores SdrWhiteLevel, logs target/fmtBits/stdFlags,
     * returns STATUS_SUCCESS even for NULL / all-zeroed fields. */
    expect_has(disp, "NTSTATUSDispSetTargetAdjustedColorimetry2(constDXGKARG_SETTARGETADJUSTEDCOLORIMETRY2*A)",
               "disp.c DispSetTargetAdjustedColorimetry2 definition");
    expect_has(disp, "disp:SetTargetAdjustedColorimetry2target=%ufmtBitDepths=0x%xstdColorimetryFlags=0x%x(BT2020YCC=%uBT2020RGB=%uST2084=%u)sdrWhiteLevel=%u",
               "disp.c SetTargetAdjustedColorimetry2 log fields");
    expect_has(disp, "InterlockedExchange(&g_TgtSdrWhiteLevel[tgt],(LONG)sdrWhite);",
               "disp.c SdrWhiteLevel stored per target");
    expect_body_has(disp, "NTSTATUSDispSetTargetAdjustedColorimetry2(constDXGKARG_SETTARGETADJUSTEDCOLORIMETRY2*A)",
                    "if(A==NULL){returnSTATUS_SUCCESS;}",
                    "disp.c colorimetry2 NULL returns STATUS_SUCCESS (never crash)");
    expect_body_has(disp, "NTSTATUSDispSetTargetAdjustedColorimetry2(constDXGKARG_SETTARGETADJUSTEDCOLORIMETRY2*A)",
                    "returnSTATUS_SUCCESS;",
                    "disp.c colorimetry2 returns STATUS_SUCCESS");
    expect_has(disp, "NTSTATUSDispSetTargetAdjustedColorimetry(D3DDDI_VIDEO_PRESENT_TARGET_IDTargetId,constDXGK_COLORIMETRY*AdjustedColorimetry)",
               "disp.c DispSetTargetAdjustedColorimetry definition");
    expect_has(disp, "disp:SetTargetAdjustedColorimetrytarget=%ufmtBitDepths=0x%xstdColorimetryFlags=0x%x(BT2020YCC=%uBT2020RGB=%uST2084=%u)",
               "disp.c SetTargetAdjustedColorimetry log fields");
    expect_body_has(disp, "NTSTATUSDispSetTargetAdjustedColorimetry(D3DDDI_VIDEO_PRESENT_TARGET_IDTargetId,constDXGK_COLORIMETRY*AdjustedColorimetry)",
                    "if(AdjustedColorimetry==NULL){returnSTATUS_SUCCESS;}",
                    "disp.c colorimetry NULL returns STATUS_SUCCESS (never crash)");

    /* disp.c: MPO3 present path tracks pHDRMetaData (HDR10 ST 2086/CLL-FALL) on change */
    expect_has(disp, "staticVOIDDispTrackHdrMetadata(constDXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY3*A)",
               "disp.c DispTrackHdrMetadata helper");
    expect_has(disp, "if(A!=NULL&&A->pHDRMetaData!=NULL)",
               "disp.c pHDRMetaData NULL-safe check");
    expect_has(disp, "D3DDDI_HDR_METADATA_TYPE_HDR10",
               "disp.c HDR10 metadata type check");
    expect_has(disp, "D3DDDI_HDR_METADATA_HDR10",
               "disp.c HDR10 metadata payload struct");
    expect_has(disp, "disp:MPO3pHDRMetaData",
               "disp.c MPO3 pHDRMetaData change log");
    expect_has(disp, "g_LastHdr10MetaType=(LONG)newType;g_LastHdr10Meta=meta;",
               "disp.c HDR10 metadata cached for change-only logging");
    expect_body_has(disp, "NTSTATUSDispSetVidPnSourceAddressWithMultiPlaneOverlay3(DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY3*A)",
                    "DispTrackHdrMetadata(A);",
                    "disp.c MPO3 present calls DispTrackHdrMetadata");

    /* P1: EDID CTA-861 HDR Static Metadata Type 1 */
    expect_has(disp, "fullEdid[139]=0x01;", "disp.c HDR static metadata type 1");
    expect_has(disp, "fullEdid[130]=0x0F;", "disp.c CTA-861 DTD offset d=0x0F");
    expect_has(disp, "fullEdid[134]=0x80;", "disp.c CTA-861 Colorimetry BT2020RGB (0x80)");
    expect_not(disp, "fullEdid[134]=0x01;", "disp.c stale xvYCC601 colorimetry bit0");
    expect_has(disp, "fullEdid[255]=(UCHAR)((256u-(esum&0xFFu))&0xFFu);",
               "disp.c CTA-861 extension checksum recomputed");

    /* P1: single-plane DPU10 UCSC only for HDR/wide color spaces, SDR cs=0 bypass stays 0 */
    expect_has(mpo, "uint32_ta740_mpo_ucsc_op_mode_for_cs(uint32_tcs)",
               "disp_mpo.c single-plane UCSC helper");
    expect_has(mpo, "returnmpo_ucsc_op_mode(mpo_cs_to_transfer(cs));",
               "disp_mpo.c UCSC helper maps WDK color space");
    expect_has(disp, "a740_mpo_ucsc_op_mode_for_cs((uint32_t)ColorSpace)",
               "disp.c single-plane UCSC helper call");
    expect_min_count(disp, "MmioW32(g_MdpVa,p+0x700u,ucscMode);", 2u,
                     "disp.c UCSC op mode written in UBWC + linear single-plane paths");
    expect_has(disp, "returnA740_CS_RGB_FULL_G22_P709;",
               "disp.c single-plane default color space SDR (cs=0)");

    /* Devfreq log MHz + Celsius units */
    expect_has(hw, "g_Sm8650GpuOppHz[OldOpp]/1000000ULL",
               "hw.c OPP log old freq converted to MHz");
    expect_has(hw, "g_Sm8650GpuOppHz[NewOpp]/1000000ULL",
               "hw.c OPP log new freq converted to MHz");
    expect_has(hw, "Tgpu=%ldCcool=%luvotes=%lu",
               "hw.c OPP log temperature in Celsius");
    expect_has(hw, "PeakMc/1000L", "hw.c OPP log mC -> C conversion");
    expect_not(hw, "Tgpu=%ldmC", "hw.c stale millidegree suffix in OPP log");

    free(ddi); free(disp); free(mpo); free(hw); free(hdr);
}

static void test_ifpc_v1262_p0_p1_hardening(void)
{
    char *hw = norm_file("src/hw.c");
    if (!hw) return;

    /* EnableRuntimeIfpc remains registry-controlled, default 0 (safe unchanged boot) */
    expect_has(hw, "ULONGlen=0,v=0u;", "hw.c EnableRuntimeIfpc default 0");
    expect_has(hw, "staticBOOLEANg_RuntimeIfpcCfg=FALSE;", "hw.c IFPC cfg default FALSE");
    expect_has(hw, "#defineGMU_GFX_PWR_CLK_STATUS0x16340U",
               "hw.c GMU_GFX_PWR_CLK_STATUS byte offset 0x16340 (dword 0x1F8D0)");

    /* P0-1: single helper requires BOTH AHB fence open AND GDSC power + clock on */
    expect_body_has(hw, "staticBOOLEANHwGmuGxIsOn(VOID)", "0x23B10u",
                    "HwGmuGxIsOn checks GMU_AO_AHB_FENCE_CTRL 0x23B10");
    expect_body_has(hw, "staticBOOLEANHwGmuGxIsOn(VOID)", "GMU_GFX_PWR_CLK_STATUS",
                    "HwGmuGxIsOn checks GMU_GFX_PWR_CLK_STATUS");
    expect_body_has(hw, "staticBOOLEANHwGmuGxIsOn(VOID)", "&3u)==0u)",
                    "HwGmuGxIsOn requires GDSC_POWER_OFF|CLK_OFF bits[1:0]==0");
    expect_body_has(hw, "staticBOOLEANHwGmuGxIsOn(VOID)", "g_Gmu==NULL",
                    "HwGmuGxIsOn null-gmu fails closed");

    /* All 7 keepalive wake sites use HwGmuGxIsOn() and no fence-only poll remains */
    expect_body_has(hw, "staticBOOLEANHwKeepaliveEnter(ULONGTimeoutPolls)", "HwGmuGxIsOn()",
                    "P0-1 HwKeepaliveEnter uses HwGmuGxIsOn");
    expect_body_not(hw, "staticBOOLEANHwKeepaliveEnter(ULONGTimeoutPolls)", "GmuDwR32(0x23B10u)==",
                    "P0-1 HwKeepaliveEnter no fence-only gate");
    expect_body_has(hw, "staticBOOLEANHwKeepaliveVote(BOOLEANOn)", "HwGmuGxIsOn()",
                    "P0-1 HwKeepaliveVote uses HwGmuGxIsOn");
    expect_body_not(hw, "staticBOOLEANHwKeepaliveVote(BOOLEANOn)", "GmuDwR32(0x23B10u)==",
                    "P0-1 HwKeepaliveVote no fence-only gate");
    expect_body_has(hw, "staticBOOLEANHwPreemptKeepaliveDirql(BOOLEANOn)", "HwGmuGxIsOn()",
                    "P0-1 HwPreemptKeepaliveDirql uses HwGmuGxIsOn");
    expect_body_has(hw, "staticBOOLEANHwPreemptKeepaliveDirql(BOOLEANOn)", "t<2000u",
                    "P0-1 HwPreemptKeepaliveDirql 2000us wake budget");
    expect_body_not(hw, "staticBOOLEANHwPreemptKeepaliveDirql(BOOLEANOn)", "GmuDwR32(0x23B10u)==",
                    "P0-1 HwPreemptKeepaliveDirql no fence-only gate");
    expect_body_has(hw, "staticVOIDHwFencedWriteDirql(ULONGRegDw,ULONGVal,ULONGMask)",
                    "HwGmuGxIsOn()", "P0-1 HwFencedWriteDirql uses HwGmuGxIsOn");
    expect_body_has(hw, "staticVOIDHwFencedWriteDirql(ULONGRegDw,ULONGVal,ULONGMask)",
                    "i<8u", "P1-3 HwFencedWriteDirql retry cap 8");
    expect_body_not(hw, "staticVOIDHwFencedWriteDirql(ULONGRegDw,ULONGVal,ULONGMask)",
                    "i<64u", "P1-3 HwFencedWriteDirql stale 64x retry");
    expect_body_not(hw, "staticVOIDHwFencedWriteDirql(ULONGRegDw,ULONGVal,ULONGMask)",
                    "GmuDwR32(0x23B10u)==", "P0-1 HwFencedWriteDirql no fence-only gate");
    expect_body_has(hw, "staticVOIDHwStopLockedEx(BOOLEANPreserveUserAs)", "HwGmuGxIsOn()",
                    "P0-1 HwStopLockedEx uses HwGmuGxIsOn");
    expect_body_not(hw, "staticVOIDHwStopLockedEx(BOOLEANPreserveUserAs)", "GmuDwR32(0x23B10u)==",
                    "P0-1 HwStopLockedEx no fence-only gate");
    expect_body_has(hw, "VOIDHwHaltForCleanup(VOID)", "HwGmuGxIsOn()",
                    "P0-1 HwHaltForCleanup uses HwGmuGxIsOn");
    expect_body_not(hw, "VOIDHwHaltForCleanup(VOID)", "GmuDwR32(0x23B10u)==",
                    "P0-1 HwHaltForCleanup no fence-only gate");
    expect_body_has(hw, "staticVOIDHwPowerDownMaskIrq(VOID)", "HwGmuGxIsOn()",
                    "P0-1 HwPowerDownMaskIrq uses HwGmuGxIsOn");
    expect_body_not(hw, "staticVOIDHwPowerDownMaskIrq(VOID)", "GmuDwR32(0x23B10u)==",
                    "P0-1 HwPowerDownMaskIrq no fence-only gate");

    /* P0-2: ISR 2000us budget + GIC SPI mask/pending clear on timeout; DPC restore */
    expect_body_has(hw, "BOOLEANHwIsr(PBOOLEANQueueDpc)", "HwKeepaliveEnter(2000u)",
                    "P0-2 HwIsr 2000us wake budget");
    expect_body_has(hw, "BOOLEANHwIsr(PBOOLEANQueueDpc)", "0x0180u+reg,gmask",
                    "P0-2 HwIsr masks GIC SPI on wake timeout");
    expect_body_has(hw, "BOOLEANHwIsr(PBOOLEANQueueDpc)", "0x0280u+reg,gmask",
                    "P0-2 HwIsr clears GIC pending on wake timeout");
    expect_body_has(hw, "BOOLEANHwIsr(PBOOLEANQueueDpc)",
                    "InterlockedExchange(&g_SpiGpuHwDisabled,1);",
                    "P0-2 HwIsr marks SPI disabled for DPC restore");
    expect_body_has(hw, "BOOLEANHwIsr(PBOOLEANQueueDpc)", "InterlockedExchange(&g_FenceIrqArmed,0);",
                    "P0-2 HwIsr disarms fence IRQ state");
    expect_body_has(hw, "VOIDHwDpc(VOID)", "HwPowerUpRestoreIrq();",
                    "P0-2 HwDpc retries IFPC wake + restores IRQ");
    expect_body_has(hw, "staticVOIDHwPowerUpRestoreIrq(VOID)", "if(!keep){return;}",
                    "P0-2 HwPowerUpRestoreIrq keeps SPI masked while GX asleep");

    /* P0-3: CX-alias RBBM_STATUS helper + DDR shadow CP_RB_RPTR in HwWaitFenceEx */
    expect_body_has(hw, "staticULONGHwReadRbbmStatusSafe(VOID)", "GmuDwR32(0x23B0Cu)",
                    "P0-3 RBBM safe helper reads CX alias 0x23B0C");
    expect_body_has(hw, "staticULONGHwReadRbbmStatusSafe(VOID)", "(1u<<23)",
                    "P0-3 RBBM safe helper checks bit23 GPUBUSYIGNAHB");
    expect_body_has(hw, "staticULONGHwReadRbbmStatusSafe(VOID)", "return0x2u;",
                    "P0-3 RBBM safe helper busy/unknown result");
    expect_body_has(hw, "staticULONGHwReadRbbmStatusSafe(VOID)", "return0x1u;",
                    "P0-3 RBBM safe helper idle result bit0-only");
    expect_min_count(hw, "HwReadRbbmStatusSafe()", 7u,
                     "P0-3 all 7 RBBM_STATUS sites use safe helper");
    expect_body_not(hw, "BOOLEANHwWaitFenceEx(ULONGFence,ULONGTimeoutMs,BOOLEANWedgeOnTimeout)",
                    "KgslR32(0x0806u)", "P0-3 HwWaitFenceEx no bare GX CP_RB_RPTR read");
    {
        char *body = extract_body(hw,
            "BOOLEANHwWaitFenceEx(ULONGFence,ULONGTimeoutMs,BOOLEANWedgeOnTimeout)");
        if (body == NULL) {
            fprintf(stderr, "FAIL: HwWaitFenceEx body not found\n");
            g_fail++;
        } else {
            expect_min_count(body, "HwReadCpRptr(g_CurRing)", 2u,
                             "P0-3 HwWaitFenceEx uses DDR shadow rptr twice");
            free(body);
        }
    }

    /* P1-1: HwKeepaliveRefUpdate serializes via SyncEx at DISPATCH_LEVEL too */
    expect_body_has(hw, "staticVOIDHwKeepaliveRefUpdate(BOOLEANOn)",
                    "KeGetCurrentIrql()<=DISPATCH_LEVEL",
                    "P1-1 HwKeepaliveRefUpdate <= DISPATCH_LEVEL SyncEx guard");
    expect_body_not(hw, "staticVOIDHwKeepaliveRefUpdate(BOOLEANOn)",
                    "KeGetCurrentIrql()<DISPATCH_LEVEL",
                    "P1-1 HwKeepaliveRefUpdate stale < DISPATCH_LEVEL bypass");

    /* P1-2/P1-4: HaltCpLocked and ProgramA740 guarded when wake/OOB hold failed */
    expect_body_has(hw, "staticVOIDHwStopLockedEx(BOOLEANPreserveUserAs)",
                    "if(gxSafe){HaltCpLocked();}else{",
                    "P1-2 HwStopLockedEx skips HaltCpLocked on wake timeout");
    expect_body_has(hw, "VOIDHwHaltForCleanup(VOID)",
                    "if(gxSafe){HaltCpLocked();}else{",
                    "P1-2 HwHaltForCleanup skips HaltCpLocked on wake timeout");
    expect_body_has(hw, "staticBOOLEANHwStartLocked(VOID)",
                    "if(g_RuntimeIfpcCfg&&g_GmuReady&&g_IfpcNegotiated&&!g_OobHeld)",
                    "P1-4 HwStartLocked refuses start without OOB_GPU");
    expect_body_has(hw, "staticBOOLEANHwStartLocked(VOID)",
                    "if(g_IfpcEnabled&&g_Gmu!=NULL&&!g_OobHeld)",
                    "P1-4 ProgramA740 guarded by OOB_GPU held check");

    /* P1: 0x1F842/0x1F840 RMW instead of clobbering writes */
    expect_has(hw, "GmuDwW32(0x1F842u,(GmuDwR32(0x1F842u)&~0xFFu)|4u);",
               "RMW 0x1F842 selector");
    expect_has(hw, "GmuDwW32(0x1F840u,GmuDwR32(0x1F840u)|1u|(1u<<4));",
               "RMW 0x1F840 counter enable");

    /* P1-5: crash dump records IFPC gate registers */
    expect_body_has(hw, "staticVOIDHwDumpFaultStateLocked(PCSTRReason,ULONGErrStatus)",
                    "gmuPwrClk", "P1-5 crash dump captures GMU_GFX_PWR_CLK_STATUS");
    expect_body_has(hw, "staticVOIDHwDumpFaultStateLocked(PCSTRReason,ULONGErrStatus)",
                    "gmuCxBusy", "P1-5 crash dump captures CX busy status");

    free(hw);
}

static void test_v128_hdr_ifpc_fixes(void)
{
    char *ddi  = norm_file("src/ddi.c");
    char *disp = norm_file("src/disp.c");
    char *hw   = norm_file("src/hw.c");
    char *inf  = norm_file("Adreno750.inf");
    char *rc   = norm_file("src/adreno740.rc");
    if (!ddi || !disp || !hw || !inf || !rc) {
        free(ddi); free(disp); free(hw); free(inf); free(rc);
        return;
    }

    /* --- v1.2.8.0 HDR10: FP16 scRGB is 8bpp everywhere in standard allocation --- */
    expect_has(ddi, "staticULONGTgFormatBytesPerPixel(ULONGFormat)",
               "ddi.c TgFormatBytesPerPixel helper");
    expect_body_has(ddi, "staticULONGTgFormatBytesPerPixel(ULONGFormat)",
                    "if(Format==D3DDDIFMT_A16B16G16R16F)return8u;",
                    "FP16 A16B16G16R16F returns 8 bytes/pixel");
    expect_body_has(ddi, "staticULONGTgFormatBytesPerPixel(ULONGFormat)",
                    "return4u;", "all SDR/ARGB10 formats remain 4bpp");
    expect_has(ddi, "A->pCreateShadowSurfaceData->Pitch=d.width*TgFormatBytesPerPixel(d.format);",
               "shadow surface pitch uses format bpp (FP16 8bpp)");
    expect_has(ddi, "constULONGgdiBpp=TgFormatBytesPerPixel(d.format);",
               "GDI surface pitch uses format bpp");
    expect_has(ddi, "d.pitch=(d.width*gdiBpp+255u)&~255u;",
               "GDI texture aligned pitch uses format bpp");
    expect_has(ddi, "d.pitch=d.width*TgFormatBytesPerPixel(d.format);",
               "default/shared allocation pitch uses format bpp");

    /* --- v1.2.8.0 EnableDpu10Hdr fine-grained bitmask 0/1/3/7 --- */
    expect_has(ddi, "g_CfgEnableDpu10Hdr=TgReadParametersDword(L\"EnableDpu10Hdr\")&0x7u;",
               "EnableDpu10Hdr read as 3-bit mask (0/1/3/7 supported)");
    expect_has(ddi, "DispSetHdrCfgMask(g_CfgEnableDpu10Hdr);",
               "StartDevice forwards HDR mask to disp.c");
    expect_has(disp, "VOIDDispSetHdrCfgMask(ULONGMask){g_HdrCfgMask=Mask&0x7u;}",
               "disp.c DispSetHdrCfgMask masks to 0x7");
    expect_body_has(disp, "staticNTSTATUSAddSourceModes(constDXGK_VIDPN_INTERFACE*VidPnIf,D3DKMDT_HVIDPNVidPn,D3DDDI_VIDEO_PRESENT_SOURCE_IDSrcId,UINTTargetMask,D3DKMDT_VIDPN_PRESENT_PATH_ROTATIONPathRot,UINTFilterW,UINTFilterH)",
                    "if(!g_SafeDisplayPassthrough&&g_HdrCfgMask!=0u&&g_Dpu10SlicesVerified&&g_Dpu10HdrEnabled){",
                    "AddSourceModes HDR enumeration gated by cfg mask + DPU10 ready + not safeKMDOD");
    expect_body_has(disp, "staticNTSTATUSAddSourceModes(constDXGK_VIDPN_INTERFACE*VidPnIf,D3DKMDT_HVIDPNVidPn,D3DDDI_VIDEO_PRESENT_SOURCE_IDSrcId,UINTTargetMask,D3DKMDT_VIDPN_PRESENT_PATH_ROTATIONPathRot,UINTFilterW,UINTFilterH)",
                    "D3DDDIFMT_A2B10G10R10,D3DDDIFMT_A16B16G16R16F",
                    "AddSourceModes enumerates ARGB10 (bit0) + FP16 (bit1)");
    expect_body_has(disp, "staticNTSTATUSAddSourceModes(constDXGK_VIDPN_INTERFACE*VidPnIf,D3DKMDT_HVIDPNVidPn,D3DDDI_VIDEO_PRESENT_SOURCE_IDSrcId,UINTTargetMask,D3DKMDT_VIDPN_PRESENT_PATH_ROTATIONPathRot,UINTFilterW,UINTFilterH)",
                    "kHdrBit[2]={1u,2u};",
                    "AddSourceModes HDR bitmask uses bit0=ARGB10 bit1=FP16");
    expect_body_has(disp, "staticNTSTATUSAddSourceModes(constDXGK_VIDPN_INTERFACE*VidPnIf,D3DKMDT_HVIDPNVidPn,D3DDDI_VIDEO_PRESENT_SOURCE_IDSrcId,UINTTargetMask,D3DKMDT_VIDPN_PRESENT_PATH_ROTATIONPathRot,UINTFilterW,UINTFilterH)",
                    "kHdrBpp[2]={4u,8u};",
                    "AddSourceModes FP16 stride uses 8bpp (4bpp ARGB10)");
    expect_body_has(disp, "staticNTSTATUSAddSourceModes(constDXGK_VIDPN_INTERFACE*VidPnIf,D3DKMDT_HVIDPNVidPn,D3DDDI_VIDEO_PRESENT_SOURCE_IDSrcId,UINTTargetMask,D3DKMDT_VIDPN_PRESENT_PATH_ROTATIONPathRot,UINTFilterW,UINTFilterH)",
                    "hm->Format.Graphics.ColorBasis=D3DKMDT_CB_SCRGB;",
                    "AddSourceModes HDR modes use D3DKMDT_CB_SCRGB");
    expect_has(ddi, "staticULONGg_CfgEnableDpu10Hdr=0u;",
               "EnableDpu10Hdr default 0 = all HDR off");
    expect_has(ddi, "ext->HdrARGB10ScanoutSupport=1;", "bit0 HdrARGB10ScanoutSupport");
    expect_has(ddi, "ext->HdrFP16ScanoutSupport=1;", "bit1 HdrFP16ScanoutSupport");
    expect_has(ddi, "ext->Hdr10MetadataSupport=1;", "bit2 Hdr10MetadataSupport");

    /* --- v1.2.8.0 EDID CTA-861 fixes --- */
    expect_has(disp, "fullEdid[130]=0x0F;", "EDID CTA d=0x0F");
    expect_has(disp, "fullEdid[134]=0x80;", "EDID CTA BT2020RGB 0x80");
    expect_not(disp, "fullEdid[134]=0x01;", "EDID CTA stale 0x01 removed");

    /* --- v1.2.8.0 IFPC P0-1: post-ACK HwGmuGxIsOn 1000x10us inside HwOobHoldGpuLocked --- */
    {
        char *body = extract_body(hw, "staticBOOLEANHwOobHoldGpuLocked(VOID)");
        if (body == NULL) {
            fprintf(stderr, "FAIL: HwOobHoldGpuLocked body not found\n");
            g_fail++;
        } else {
            expect_has(body, "for(ULONGpoll=0u;poll<1000u;poll++)",
                       "HwOobHoldGpuLocked post-ACK 1000-poll awake loop");
            expect_has(body, "HwGmuGxIsOn()",
                       "HwOobHoldGpuLocked verifies GX awake via HwGmuGxIsOn");
            expect_has(body, "StallUs(10u)",
                       "HwOobHoldGpuLocked 10us poll interval (padA750OobGpuSet)");
            const char *ackClr = strstr(body, "GMU_G2H_INTR_CLEAR");
            const char *awakeLoop = strstr(body, "poll<1000u");
            if (ackClr == NULL || awakeLoop == NULL || awakeLoop < ackClr) {
                fprintf(stderr, "FAIL: HwOobHoldGpuLocked awake loop must run AFTER G2H ACK clear\n");
                g_fail++;
            }
            free(body);
        }
    }

    /* --- v1.2.8.0 IFPC P0-2: stage18 no premature g_OobHeld; flags cleared on failure --- */
    expect_not(hw, "W32(g_Gmu,GMU_H2G_SET,1u<<30);g_OobHeld=TRUE;",
               "stage18 premature g_OobHeld=TRUE removed");
    expect_min_count(hw, "HwIfpcResetOobFlags();", 6u,
                     "stage17/18/19 failure paths clear OOB/IFPC flags");
    expect_body_has(hw, "staticVOIDHwIfpcResetOobFlags(VOID)",
                    "g_OobHeld=FALSE;g_OobReleased=FALSE;g_IfpcNegotiated=FALSE;g_IfpcEnabled=FALSE;",
                    "HwIfpcResetOobFlags clears all four flags");
    expect_body_has(hw, "staticBOOLEANBootPowerAndGmuLocked(PUCHARfwBuf)",
                    "g_OobHeld=TRUE;g_OobReleased=FALSE;g_IfpcNegotiated=g_IfpcEnabled;",
                    "stage19 publishes OOB_GPU held + IFPC negotiated only after awake verify");
    expect_body_has(hw, "staticBOOLEANBootPowerAndGmuLocked(PUCHARfwBuf)",
                    "for(ULONGp=0u;p<1000u;p++){if(HwGmuGxIsOn()){awake=TRUE;break;}StallUs(10u);}",
                    "stage19 1000x10us HwGmuGxIsOn awake verification before g_OobHeld=TRUE");

    /* --- v1.2.8.0 IFPC P0-3: DisableCb0Locked never reads KGSL 0x0808 unless GX awake --- */
    expect_has(hw, "staticBOOLEANDisableCb0Locked(BOOLEANAllowKgslRead)",
               "DisableCb0Locked takes AllowKgslRead confirmation flag");
    expect_body_has(hw, "staticBOOLEANDisableCb0Locked(BOOLEANAllowKgslRead)",
                    "if(AllowKgslRead&&g_Kgsl!=NULL&&HwGmuGxIsOn()){if(KgslR32(0x0808u)!=0u)ok=FALSE;gxChecked=TRUE;}",
                    "KGSL 0x0808 read strictly gated by AllowKgslRead && HwGmuGxIsOn()");
    expect_body_has(hw, "staticBOOLEANDisableCb0Locked(BOOLEANAllowKgslRead)",
                    "if(!gxChecked)ok=FALSE;",
                    "DisableCb0Locked reports unsafe/retains pools when GX not confirmed awake");

    /* --- v1.2.8.0 IFPC P1: HfiSendWait status, wake budget, AO bit3, stage8 GBIF --- */
    expect_body_has(hw, "staticBOOLEANHfiSendWait(volatileULONG*hfiVa,ULONGseq,ULONGmsgId,constULONG*pay,ULONGwords,PCSTRlabel)",
                    "ULONGfwStatus=(rcnt>3u)?pkt[3]:0u;",
                    "HfiSendWait captures msgId=11 pkt[3] status");
    expect_body_has(hw, "staticBOOLEANHfiSendWait(volatileULONG*hfiVa,ULONGseq,ULONGmsgId,constULONG*pay,ULONGwords,PCSTRlabel)",
                    "if(pkt[2]!=0u||fwStatus!=0u)",
                    "HfiSendWait treats pkt[3]!=0 as FEATURE_IFPC rejection");
    expect_body_has(hw, "static__inlineULONGHwAoFatalStatus(ULONGAoSt)",
                    "(g_IfpcEnabled||g_IfpcNegotiated)",
                    "HwAoFatalStatus clears AO bit3 during stage17/18 when IFPC enabled or negotiated");
    expect_not(hw, "HwKeepaliveEnter(500u)",
               "all IFPC keepalive wake budgets unified to 2000us");
    expect_min_count(hw, "HwKeepaliveEnter(2000u)", 4u,
                     "4 x 2000us wake sites (HwIsr + HwArmFenceIrqSyncCb + HwPowerUpRestoreIrq + HwPowerDownMaskIrq)");
    expect_body_has(hw, "staticBOOLEANBootPowerAndGmuLocked(PUCHARfwBuf)",
                    "HwProgramGbifLocked(\"stage8\")",
                    "stage8 GBIF writes guarded by HwProgramGbifLocked");
    expect_body_has(hw, "staticBOOLEANBootPowerAndGmuLocked(PUCHARfwBuf)",
                    "if(gbifDeferred){if(HwProgramGbifLocked(\"stage19\")){gbifDeferred=FALSE;}",
                    "deferred GBIF programming retried after stage19 OOB+GX awake");
    expect_body_has(hw, "staticBOOLEANBootPowerAndGmuLocked(PUCHARfwBuf)",
                    "HwAoFatalStatus(R32(g_Gmu,GMU_AO_HOST_INTR_STATUS))!=0u)",
                    "stage17/18 AO fatal checks go through HwAoFatalStatus");
    expect_body_has(hw, "staticBOOLEANHwStartLocked(VOID)",
                    "if(g_IfpcEnabled&&g_Gmu!=NULL&&!HwGmuGxIsOn())",
                    "HwStartLocked refuses ProgramA740 if GX not awake");

    /* --- v1.3.5.0 version tokens --- */
    expect_has(inf, "DriverVer=12/31/2026,1.3.5.0", "INF v1.3.5.0");
    expect_has(rc, "FILEVERSION1,3,5,0", "RC FILEVERSION 1.3.5.0");
    expect_has(rc, "PRODUCTVERSION1,3,5,0", "RC PRODUCTVERSION 1.3.5.0");
    expect_has(rc, "VALUE\"FileVersion\",\"1.3.5.0\\0\"", "RC FileVersion v1.3.5.0");
    expect_has(rc, "VALUE\"ProductVersion\",\"1.3.5.0\\0\"", "RC ProductVersion v1.3.5.0");
    expect_has(ddi, "Adreno750WDDM2.7KMDv1.3.5.0", "ddi.c banner v1.3.5.0");
    expect_has(ddi, "Adreno750v1.3.5.0ready", "ddi.c start banner v1.3.5.0");
    expect_not(inf, "1.3.2.0", "INF stale v1.3.2.0");
    expect_not(inf, "1.3.3.0", "INF stale v1.3.3.0");
    expect_not(rc, "1,3,2,0", "RC stale 1.3.2.0");
    expect_not(rc, "1,3,3,0", "RC stale 1.3.3.0");

    free(ddi); free(disp); free(hw); free(inf); free(rc);
}


static void test_v131_perf_boost(void)
{
    char *inf  = norm_file("Adreno750.inf");
    char *hw   = norm_file("src/hw.c");
    char *msm  = norm_file("src/msm.c");
    char *ddi  = norm_file("src/ddi.c");
    char *hdr  = norm_file("src/adreno740.h");
    char *memh = norm_file("src/a740_memory.h");
    if (!inf || !hw || !msm || !ddi || !hdr || !memh) {
        free(inf); free(hw); free(msm); free(ddi); free(hdr); free(memh);
        return;
    }

    /* --- v1.3.5.0 version tokens (keeps live 0x113 V1 AddMode MinimumVSyncFreq fix) --- */
    expect_has(inf, "DriverVer=12/31/2026,1.3.5.0", "INF DriverVer v1.3.5.0");
    expect_has(ddi, "Adreno750WDDM2.7KMDv1.3.5.0", "ddi.c DriverEntry banner v1.3.5.0");
    expect_has(ddi, "Adreno750v1.3.5.0ready", "ddi.c StartDevice banner v1.3.5.0");
    expect_not(inf, "1.3.2.0", "INF stale 1.3.2.0");
    expect_not(inf, "1.3.0.0", "INF stale 1.3.0.0");
    expect_not(inf, "1.3.1.0", "INF stale 1.3.1.0");
    expect_not(inf, "1.3.1.1", "INF stale 1.3.1.1");
    expect_not(inf, "1.3.3.0", "INF stale 1.3.3.0");

    /* --- v1.3.1.1 QueryAdapterInfo NULL output pointer hardening --- */
    expect_has(ddi, "if(Q==NULL){returnSTATUS_INVALID_PARAMETER;}",
               "TgQueryAdapterInfo NULL Q guard");
    expect_has(ddi, "if(Q->pOutputData==NULL&&Q->OutputDataSize!=0u){returnSTATUS_INVALID_PARAMETER;}",
               "TgQueryAdapterInfo NULL output pointer guard");
    expect_has(ddi, "if(ext==NULL||Q->OutputDataSize<sizeof(*ext)){returnSTATUS_BUFFER_TOO_SMALL;}",
               "DISPLAY_DRIVERCAPS_EXTENSION NULL output guard");

    /* --- Wave 1A: persistent shader cache + Vulkan submit thread INF defaults --- */
    expect_has(inf, "HardwareInformation.qwMemorySize,0x000B0001,0x00,0x00,0x00,0xC0,0x01,0x00,0x00,0x00",
               "INF qwMemorySize = 7 GiB (0x1C0000000)");
    expect_not(inf, "HardwareInformation.qwMemorySize,0x000B0001,0x00,0x00,0x00,0x40,0x00,0x00,0x00,0x00",
               "INF stale 1 GiB qwMemorySize");
    expect_has(inf, "MESA_SHADER_CACHE_DIR\",0x00000000,\"C:\\ProgramData\\Adreno750\\ShaderCache\"",
               "INF MESA_SHADER_CACHE_DIR");
    expect_has(inf, "MESA_SHADER_CACHE_MAX_SIZE\",0x00000000,\"2G\"",
               "INF MESA_SHADER_CACHE_MAX_SIZE=2G");
    expect_has(inf, "MESA_GLSL_CACHE_DISABLE\",0x00000000,\"false\"",
               "INF MESA_GLSL_CACHE_DISABLE=false");
    expect_has(inf, "MESA_GLSL_CACHE_DIR\",0x00000000,\"C:\\ProgramData\\Adreno750\\ShaderCache\"",
               "INF MESA_GLSL_CACHE_DIR");
    expect_has(inf, "DXVK_STATE_CACHE_PATH\",0x00000000,\"C:\\ProgramData\\Adreno750\\ShaderCache\"",
               "INF DXVK_STATE_CACHE_PATH");
    expect_has(inf, "VKD3D_SHADER_CACHE_PATH\",0x00000000,\"C:\\ProgramData\\Adreno750\\ShaderCache\"",
               "INF VKD3D_SHADER_CACHE_PATH");
    /* Live-silicon regression guard: MESA_VK_ENABLE_SUBMIT_THREAD=1 in global Machine
     * Environment breaks DWM (scanout write blocked -> GEM_SUBMIT 0xc00000b5 flash loop). */
    expect_not(inf, "MESA_VK_ENABLE_SUBMIT_THREAD",
               "INF must NOT set global MESA_VK_ENABLE_SUBMIT_THREAD (breaks DWM)");
    /* Existing v1.3.0.0 video env vars stay untouched */
    expect_has(inf, "ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE", "INF video env preserved");
    expect_has(inf, "ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA", "INF AV1 env preserved");

    /* --- Wave 1A: single BO max allocation 512 MiB -> 1 GiB; 66 GB/s telemetry --- */
    expect_has(hdr, "#defineA740_MAX_BO_BYTES(1024ULL*1024ULL*1024ULL)",
               "adreno740.h 1 GiB BO ceiling");
    expect_has(msm, "A->size==0||A->size>A740_MAX_BO_BYTES", "msm.c GEM_CREATE 1 GiB cap");
    expect_has(msm, "Al->Size!=bo->Size||Al->Size<PAGE_SIZE||Al->Size>A740_MAX_BO_BYTES)",
               "msm.c attach/detach 1 GiB cap");
    expect_has(ddi, "if(prod>A740_MAX_BO_BYTES){", "ddi.c QuerySegment BO cap 1 GiB");
    expect_has(ddi, "if(al->Desc.size>A740_MAX_BO_BYTES)", "ddi.c CreateAllocation BO cap 1 GiB");
    expect_has(ddi, "if(sz64==0ULL||sz64>A740_MAX_BO_BYTES){", "ddi.c BuildPagingBuffer BO cap 1 GiB");
    expect_not(msm, "0x20000000ULL", "msm.c stale 512 MiB BO cap removed");
    expect_not(ddi, "0x20000000ULL", "ddi.c stale 512 MiB BO cap removed");
    expect_not(ddi, "0x20000000u)", "ddi.c stale 512 MiB BO cap (u) removed");
    expect_has(memh, "#defineA740_DDR_BUS_TOP_KBPS16500000ULL",
               "a740_memory.h live.dts DDR bus-max 16.5 GB/s");
    expect_has(memh, "#defineA740_DDR_PEAK_BYTES_PER_SEC(A740_DDR_BUS_TOP_KBPS*4ULL*1000ULL)",
               "a740_memory.h peak bandwidth 66 GB/s");
    expect_not(memh, "A740_DDR_MAX_HZ*(64ULL/8ULL)", "a740_memory.h stale 76.8 GB/s formula removed");

    /* --- Wave 1B: g_Sm8650GpuBwLvl matches live.dts qcom,bus-max + BCM failure logging --- */
    expect_has(hw, "g_Sm8650GpuBwLvl[A740_GPU_NUM_OPP_LEVELS]={1u,3u,3u,5u,5u,7u,7u,9u,9u,9u,9u,9u};",
               "hw.c g_Sm8650GpuBwLvl bus-max table");
    expect_not(hw, "{1u,1u,3u,5u,5u,5u,6u,7u,7u,7u,8u,9u}",
               "hw.c stale conservative BW table removed");
    expect_has(hw, "cmd-dbBCMSH0lookupfailed", "hw.c BCM SH0 lookup failure log");
    expect_has(hw, "cmd-dbBCMMC0lookupfailed", "hw.c BCM MC0 lookup failure log");
    expect_has(hw, "cmd-dbBCMACVlookupfailed", "hw.c BCM ACV lookup failure log");
    expect_has(hw, "cmd-dbBCMCN0lookupfailed", "hw.c BCM CN0 lookup failure log");

    /* --- Wave 2A: event-driven instant DCVS burst to 903 MHz (thermal-capped) --- */
    expect_has(hw, "HwDcvsOnSubmitFast(ring,Prio);", "hw.c submit passes ring+prio to DCVS hook");
    expect_body_has(hw, "staticVOIDHwDcvsOnSubmitFast(ULONGRing,ULONGPrio)",
                    "A740DcvsIsAppSubmit(Ring,Prio)",
                    "HwDcvsOnSubmitFast classifies app vs ring0 submit");
    expect_body_has(hw, "staticVOIDHwDcvsOnSubmitFast(ULONGRing,ULONGPrio)",
                    "A740DcvsShouldBurst(appSubmit,(int)inactive,curOpp,maxAllowedOpp)",
                    "HwDcvsOnSubmitFast instant burst decision");
    expect_body_has(hw, "staticVOIDHwDcvsOnSubmitFast(ULONGRing,ULONGPrio)",
                    "A740DcvsBurstEventAllowed(g_DcvsLastBurstQpc,now.QuadPart,freq.QuadPart)",
                    "HwDcvsOnSubmitFast 4 ms burst event rate limit");
    expect_body_has(hw, "staticVOIDHwDcvsOnSubmitFast(ULONGRing,ULONGPrio)",
                    "IO_KEYBOARD_INCREMENT",
                    "HwDcvsOnSubmitFast high-priority wake event");
    expect_body_has(hw, "staticVOIDHwDcvsApplyWakeBoostLocked(VOID)",
                    "ULONGtargetIdx=A740DcvsBurstTargetOppForProfile(maxAllowedOpp,profile);",
                    "HwDcvsApplyWakeBoostLocked bursts to profile+thermal-legal OPP");
    expect_body_has(hw, "staticVOIDHwDcvsApplyWakeBoostLocked(VOID)",
                    "g_BoostMinHz=g_Sm8650GpuOppHz[targetIdx];",
                    "HwDcvsApplyWakeBoostLocked 120 ms top-OPP floor");
    expect_body_has(hw, "staticVOIDHwDcvsApplyWakeBoostLocked(VOID)",
                    "wasInactive?\"DCVS_WAKE\":\"DCVS_BURST\"",
                    "HwDcvsApplyWakeBoostLocked distinguishes wake vs burst vote");
    expect_body_has(hw, "staticVOIDHwDcvsApplyWakeBoostLocked(VOID)",
                    "InterlockedExchange(&g_DcvsOppIdx,(LONG)targetIdx);",
                    "HwDcvsApplyWakeBoostLocked updates OPP state");
    expect_body_not(hw, "staticVOIDHwDcvsApplyWakeBoostLocked(VOID)",
                    "g_DcvsLastQpc=now.QuadPart;",
                    "HwDcvsApplyWakeBoostLocked no longer resets poll baseline");
    expect_not(hw, "A740DcvsWakeBoostMinHz", "hw.c stale 2x wake boost helper removed");
    expect_not(hw, "A740_DCVS_WAKE_BOOST_OPP_IDX", "hw.c stale 500 MHz wake floor removed");
    expect_body_has(hw, "staticBOOLEANHwDcvsTickLocked(VOID)",
                    "BOOLEANboostPending=(InterlockedExchange(&g_DcvsWakeBoostPending,0)!=0);",
                    "HwDcvsTickLocked consumes pending boost after thermal refresh");
    expect_body_has(hw, "staticBOOLEANHwDcvsTickLocked(VOID)",
                    "passiveActive=HwUpdateGpuThermalLocked(&peakMc);if(g_Sched.active_fstate!=0u){returnpassiveActive;}if(boostPending){HwDcvsApplyWakeBoostLocked();}",
                    "HwDcvsTickLocked thermal update precedes burst vote");
    expect_body_has(hw, "NTSTATUSHwSetPowerFState(UINTFState)",
                    "A740DcvsF0ResumeOpp(curOpp,maxAllowed,(g_Sched.active_fstate!=0u)?1:0)",
                    "HwSetPowerFState F1/F2->F0 resume uses max legal OPP");
    expect_body_has(hw, "NTSTATUSHwSetPowerFState(UINTFState)",
                    "InterlockedExchange(&g_DcvsOppIdx,(LONG)resumedOpp);",
                    "HwSetPowerFState F0 resume syncs DCVS OPP state");
    expect_body_has(hw, "NTSTATUSHwSetPowerFState(UINTFState)",
                    "g_BoostMinHz=g_Sm8650GpuOppHz[resumedOpp];",
                    "HwSetPowerFState F0 resume 120 ms boost floor");

    /* --- Wave 2B: low-risk hot-path submit overhead reduction --- */
    expect_body_has(hw, "staticBOOLEANHwSubmitFlushSyncCb(PVOIDContext)",
                    "if(g_ActiveRings<=1u){HwFencedWriteDirql(0x0807u,fc->NewWptr,1u);returnTRUE;}",
                    "HwSubmitFlushSyncCb single-ring fast exit");
    expect_body_has(hw, "staticBOOLEANHwSubmitFlushSyncCb(PVOIDContext)",
                    "ULONGhwRptr=HwReadCpRptr(r)&KGSL_RING_MASK;if(hwRptr==(fc->OldWptr&KGSL_RING_MASK)){",
                    "HwSubmitFlushSyncCb cached rptr idle compare");
    expect_body_not(hw, "staticBOOLEANHwSubmitFlushSyncCb(PVOIDContext)",
                    "KgslR32(0x0807u)", "HwSubmitFlushSyncCb no redundant wptr MMIO read");
    expect_body_not(hw, "staticBOOLEANHwSubmitFlushSyncCb(PVOIDContext)",
                    "0x0038u", "HwSubmitFlushSyncCb no RBBM_INT_0 health read in DIRQL");
    expect_body_not(hw, "staticBOOLEANHwSubmitFlushSyncCb(PVOIDContext)",
                    "g_IrqStuckPendingStreak", "HwSubmitFlushSyncCb no stuck-IRQ health state");
    expect_body_not(hw, "staticBOOLEANHwSubmitFlushSyncCb(PVOIDContext)",
                    "HwHealGicSpiDirql", "HwSubmitFlushSyncCb no GIC heal in DIRQL");
    expect_has(hw, "staticBOOLEANHwIrqHealthCheckSyncCb(PVOIDContext)",
               "hw.c relocated IRQ health check sync callback");
    expect_has(hw, "staticVOIDHwMaybeIrqHealthCheckPassive(ULONGSeq)",
               "hw.c passive throttled IRQ health check");
    expect_has(hw, "#defineA740_IRQ_HEALTH_INTERVAL_MS500u",
               "hw.c IRQ health check 500 ms throttle");
    expect_has(hw, "HwMaybeIrqHealthCheckPassive(seq);",
               "hw.c HwSubmitPrioEx invokes passive health check");
    expect_body_has(hw, "VOIDHwArmFenceIrq(VOID)",
                    "if(g_ActiveRings<=1u&&InterlockedCompareExchange(&g_FenceIrqArmed,0,0)!=0){return;}",
                    "HwArmFenceIrq single-ring already-armed fast exit");

    /* --- WDDM 2.9 ABI + default-zero experimental toggles intact --- */
    expect_has(ddi, "DXGKDDI_INTERFACE_VERSION_WDDM2_7", "ddi.c WDDM 2.7 interface restored");
    expect_not(ddi, "DXGKDDI_INTERFACE_VERSION_WDDM2_9", "ddi.c WDDM 2.9 interface removed");
    expect_has(ddi, "c->WDDMVersion=g_SafeDisplayPassthrough?DXGKDDI_WDDMv1_2:DXGKDDI_WDDMv2_7;",
               "ddi.c WDDM 2.7 DriverCaps restored");

    free(inf); free(hw); free(msm); free(ddi); free(hdr); free(memh);
}

/* v1.3.3.0 P0: Runtime IFPC GX MMIO guard for the DIRQL RBBM_INT_0 health check.
 * Audit #45 found HwIrqHealthCheckSyncCb() issuing raw KgslR32/KgslW32 on GX registers
 * (0x0038/0x0201/0x0823/0x0037) with no keepalive token after HwSubmitPrioEx released
 * its submit vote. This regression test asserts the exact enter/leave bracket and that
 * no early return between acquire and release can leak the keepalive refcount. */
static void test_v133_irq_health_ifpc_guard(void)
{
    char *hw = norm_file("src/hw.c");
    char *hdr = norm_file("src/adreno740.h");
    if (!hw || !hdr) { free(hw); free(hdr); return; }

    expect_has(hdr, "#defineA740_KMD_VERSION_STR\"1.3.5.0\"",
               "v1.3.5.0 adreno740.h A740_KMD_VERSION_STR");

    /* --- P0: HwIrqHealthCheckSyncCb holds HwKeepaliveEnter/Leave under g_IfpcEnabled --- */
    expect_body_has(hw, "staticBOOLEANHwIrqHealthCheckSyncCb(PVOIDContext)",
                    "BOOLEANifpcKeep=FALSE;",
                    "v1.3.3.0 HwIrqHealthCheckSyncCb declares ifpcKeep flag");
    expect_body_has(hw, "staticBOOLEANHwIrqHealthCheckSyncCb(PVOIDContext)",
                    "if(!GpuIoAllowed()||g_HwWedged||g_Kgsl==NULL){returnTRUE;}"
                    "if(g_IfpcEnabled){if(!HwKeepaliveEnter(2000u))returnTRUE;ifpcKeep=TRUE;}",
                    "v1.3.3.0 HwIrqHealthCheckSyncCb keepalive enter right after guard");
    expect_body_has(hw, "staticBOOLEANHwIrqHealthCheckSyncCb(PVOIDContext)",
                    "if(ifpcKeep)HwKeepaliveLeave();returnTRUE;",
                    "v1.3.3.0 HwIrqHealthCheckSyncCb releases keepalive before final return");
    expect_body_has(hw, "staticBOOLEANHwIrqHealthCheckSyncCb(PVOIDContext)",
                    "if(g_IfpcEnabled){if(!HwKeepaliveEnter(2000u))returnTRUE;ifpcKeep=TRUE;}"
                    "ULONGmask=KgslR32(0x0038u);",
                    "v1.3.3.0 HwIrqHealthCheckSyncCb guard precedes ALL GX MMIO");
    {
        char *body = extract_body(hw, "staticBOOLEANHwIrqHealthCheckSyncCb(PVOIDContext)");
        if (body == NULL) {
            fprintf(stderr, "FAIL: v1.3.3.0 HwIrqHealthCheckSyncCb body not found\n");
            g_fail++;
        } else {
            static const char acqLit[] =
                "if(g_IfpcEnabled){if(!HwKeepaliveEnter(2000u))returnTRUE;ifpcKeep=TRUE;}";
            const char *acq = strstr(body, acqLit);
            const char *acqHeld = strstr(body, "ifpcKeep=TRUE;");
            const char *rel = strstr(body, "if(ifpcKeep)HwKeepaliveLeave();returnTRUE;");
            if (acq == NULL || acqHeld == NULL || rel == NULL ||
                rel < acq || acqHeld < acq || acqHeld >= rel) {
                fprintf(stderr, "FAIL: v1.3.3.0 HwIrqHealthCheckSyncCb keepalive bracket missing\n");
                g_fail++;
            } else {
                const char *heldStart = acqHeld + strlen("ifpcKeep=TRUE;");
                size_t len = (size_t)(rel - heldStart);
                char *mid = (char *)malloc(len + 1u);
                if (mid == NULL) {
                    fprintf(stderr, "FAIL: v1.3.3.0 OOM\n");
                    g_fail++;
                } else {
                    memcpy(mid, heldStart, len);
                    mid[len] = '\0';
                    if (strstr(mid, "return") != NULL) {
                        fprintf(stderr, "FAIL: v1.3.3.0 HwIrqHealthCheckSyncCb early return while ifpcKeep held\n");
                        g_fail++;
                    }
                    if (count_substr(mid, "KgslR32(") < 2u || count_substr(mid, "KgslW32(") < 2u) {
                        fprintf(stderr, "FAIL: v1.3.3.0 HwIrqHealthCheckSyncCb GX MMIO outside keepalive bracket\n");
                        g_fail++;
                    }
                    free(mid);
                }
            }
            free(body);
        }
    }

    /* --- P0 belt-and-suspenders: passive GX vote wraps DIRQL sync callback --- */
    expect_body_has(hw, "staticVOIDHwMaybeIrqHealthCheckPassive(ULONGSeq)",
                    "BOOLEANhealthKeep=FALSE;if(g_IfpcEnabled){if(!HwKeepaliveVote(TRUE)){return;}healthKeep=TRUE;}",
                    "v1.3.3.0 HwMaybeIrqHealthCheckPassive votes GX awake before throttle slot");
    expect_body_has(hw, "staticVOIDHwMaybeIrqHealthCheckPassive(ULONGSeq)",
                    "if(healthKeep)(void)HwKeepaliveVote(FALSE);",
                    "v1.3.3.0 HwMaybeIrqHealthCheckPassive releases vote on lost CAS race");
    expect_body_has(hw, "staticVOIDHwMaybeIrqHealthCheckPassive(ULONGSeq)",
                    "if(healthKeep){(void)HwKeepaliveVote(FALSE);}",
                    "v1.3.3.0 HwMaybeIrqHealthCheckPassive releases vote after sync callback");
    {
        char *body = extract_body(hw, "staticVOIDHwMaybeIrqHealthCheckPassive(ULONGSeq)");
        if (body == NULL) {
            fprintf(stderr, "FAIL: v1.3.3.0 HwMaybeIrqHealthCheckPassive body not found\n");
            g_fail++;
        } else {
            const char *vote = strstr(body,
                "BOOLEANhealthKeep=FALSE;if(g_IfpcEnabled){if(!HwKeepaliveVote(TRUE)){return;}healthKeep=TRUE;}");
            const char *slot = strstr(body,
                "if(InterlockedCompareExchange64(&g_LastIrqHealthQpc,now.QuadPart,prev)!=prev)");
            const char *sync = strstr(body, "DxgkCbSynchronizeExecution(");
            const char *rel  = strstr(body, "if(healthKeep){(void)HwKeepaliveVote(FALSE);}");
            if (vote == NULL || slot == NULL || sync == NULL || rel == NULL ||
                !(vote < slot && slot < sync && sync < rel)) {
                fprintf(stderr, "FAIL: v1.3.3.0 HwMaybeIrqHealthCheckPassive vote/throttle/sync/leave ordering broken\n");
                g_fail++;
            }
            free(body);
        }
    }

    /* --- P1: submit path retries SPI 300 restore after successful IFPC wake --- */
    expect_has(hw,
               "if(g_IfpcEnabled&&InterlockedCompareExchange(&g_SpiGpuHwDisabled,0,0)!=0){HwPowerUpRestoreIrq();}",
               "v1.3.3.0 HwSubmitPrioEx retries masked GIC SPI 300 restore after IFPC wake");

    /* --- P1: caller-token DIRQL primitives fail closed if GX collapsed under IFPC --- */
    expect_body_has(hw, "staticVOIDHwArmFenceIrqDirql(VOID)",
                    "if(g_IfpcEnabled&&g_Gmu!=NULL&&!HwGmuGxIsOn()){return;}",
                    "v1.3.3.0 HwArmFenceIrqDirql GX-awake self-guard");
    expect_body_has(hw, "staticVOIDHwFencedWriteDirql(ULONGRegDw,ULONGVal,ULONGMask)",
                    "if(g_IfpcEnabled&&g_Gmu!=NULL&&!HwGmuGxIsOn())return;",
                    "v1.3.3.0 HwFencedWriteDirql GX-awake self-guard");
    expect_body_has(hw, "staticVOIDHwPreemptReconcileDirql(VOID)",
                    "if(g_IfpcEnabled&&g_Gmu!=NULL&&!HwGmuGxIsOn()){return;}",
                    "v1.3.3.0 HwPreemptReconcileDirql GX-awake self-guard");
    expect_body_has(hw, "staticVOIDHwPreemptIrqDirql(VOID)",
                    "if(g_IfpcEnabled&&g_Gmu!=NULL&&!HwGmuGxIsOn()){return;}",
                    "v1.3.3.0 HwPreemptIrqDirql GX-awake self-guard");

    /* EnableRuntimeIfpc stays default 0 (opt-in registry flag). */
    expect_has(hw, "staticBOOLEANg_RuntimeIfpcCfg=FALSE;",
               "v1.3.3.0 EnableRuntimeIfpc default stays 0");
    expect_has(hw, "if(g_IfpcEnabled){if(!HwKeepaliveEnter(2000u))returnTRUE;ifpcKeep=TRUE;}",
               "v1.3.3.0 HwIrqHealthCheckSyncCb guard only active when g_IfpcEnabled");

    free(hw); free(hdr);
}

int main(void)
{
    test_dpu10_mpo_hardening();
    test_dpu10_gamma_hardening();
    test_dcvs_v126_hardening();
    test_version_bump();
    test_hdr10_v1263_guard();
    test_ifpc_v1262_p0_p1_hardening();
    test_v128_hdr_ifpc_fixes();
    test_v131_perf_boost();
    test_v133_irq_health_ifpc_guard();
    if (g_fail == 0) {
        printf("ALL v1.2.6.3/v1.2.7.0/v1.2.8.0/v1.3.1.1/v1.3.2.0/v1.3.3.0 HARDENING HOST SOURCE CHECKS PASSED!\n");
        return 0;
    }
    fprintf(stderr, "%d v1.2.6.3/v1.2.7.0/v1.2.8.0/v1.3.1.1/v1.3.2.0/v1.3.3.0 HARDENING HOST CHECK(S) FAILED\n", g_fail);
    return 1;
}