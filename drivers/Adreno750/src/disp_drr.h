/*
 * disp_drr.h - v1.3.0.0/v1.3.1.1 pure-C DRR policy helpers shared by disp.c / ddi.c and host tests.
 *
 * Freestanding (no WDK/kernel headers) so the exact gating, MinimumVSyncFreq and
 * SetTimingsFromVidPn fast-path/full-commit decisions can be executed on the host.
 */
#pragma once

/* v1.3.1.1: dxgkrnl V1 target-mode-set AddMode sentinel (D3DDDI_RATIONAL {-1,-1}).
 * DXGK_VIDPNTARGETMODESET_INTERFACE_V1_IMPL::AddMode hard-bugchecks
 * DxgkBugCheck(0x113, 7, Adapter, 0xFFFFFFFFC0000005, 0) if MinimumVSyncFreq != {-1,-1};
 * pfnCreateNewModeInfo pre-fills this sentinel. Real MinimumVSyncFreq values are only
 * legal on the V2 interface (DXGK_VIDPN_INTERFACE_VERSION_V2 -> V2_IMPL::AddMode). */
#define A740_DRR_MIN_VSYNC_UNSPEC 0xFFFFFFFFu

typedef struct _A740_DRR_RATIO {
    unsigned int Numerator;
    unsigned int Denominator;
} A740_DRR_RATIO;

typedef enum _A740_DRR_ACTION {
    A740_DRR_ACTION_FULL_COMMIT = 0,
    A740_DRR_ACTION_DRR_FAST_PATH = 1
} A740_DRR_ACTION;

typedef struct _A740_DRR_DISPATCH_IN {
    int FromSetTimings;       /* 1 when invoked through DispSetTimingsFromVidPn */
    int CfgEnableDrr;         /* registry EnableDpu10Drr != 0 (default 0) */
    int SafeKmdod;            /* g_SafeDisplayPassthrough */
    int DrrReady;             /* DispDpu10DrrReady() */
    int PathCount;            /* DXGKARG_SETTIMINGSFROMVIDPN::PathCount */
    unsigned int TargetId;    /* sole path target id when PathCount == 1 */
    int PathActive;           /* Input.Active != 0 */
    int PathRemoved;          /* Input.VidPnPathUpdates == REMOVED */
    int HasTarget0;           /* functional VidPn pins target 0 */
    int HasTarget1;           /* functional VidPn pins target 1 */
    int Target0PathOff;       /* g_Tgt0PathOff */
    int RotationHoldActive;   /* g_RotationUntil != 0 */
    unsigned int TargetHz;    /* pinned target0 VSyncFreq (rounded Hz) */
    unsigned int MinHz;       /* pinned target0 MinimumVSyncFreq (rounded Hz) */
    unsigned int CurrentHwHz; /* g_HwPanelHz */
    unsigned int CurrentTargetHz; /* g_TargetHz */
    unsigned int ActiveSrcW;  /* pinned source width */
    unsigned int ActiveSrcH;  /* pinned source height */
    unsigned int CurrentSrcW; /* g_SrcWidth[0] */
    unsigned int CurrentSrcH; /* g_SrcHeight[0] */
    unsigned int TargetRot;   /* normalized pinned target0 rotation (1..4; 0=unpinned) */
    unsigned int CurrentRot;  /* normalized g_ActiveRotation (1..4) */
} A740_DRR_DISPATCH_IN;

/* VirtualRefreshRateSupport extension bit gate: requires opt-in cfg, non-KMDOD
 * and live DPU10 4-slice runtime readiness. */
static __inline int A740DrrCapsVrrEnabled(int CfgEnableDrr, int SafeKmdod, int DrrReady)
{
    return (CfgEnableDrr != 0 && SafeKmdod == 0 && DrrReady != 0) ? 1 : 0;
}

/* Compute MinimumVSyncFreq for a target mode.
 * DRR opt-in + ready: only exact {120,1} exposes the 60..120 Hz virtual range
 * ({60,1}); 60/90/144 Hz and DRR-disabled configs keep min == VSyncFreq. */
static __inline A740_DRR_RATIO A740DrrMinVSync(unsigned int VsyncNum, unsigned int VsyncDen,
                                               int CfgEnableDrr, int SafeKmdod, int DrrReady)
{
    A740_DRR_RATIO r;
    unsigned int den = (VsyncDen != 0u) ? VsyncDen : 1u;
    unsigned int hz = (VsyncNum + den / 2u) / den;

    r.Numerator = VsyncNum;
    r.Denominator = den;
    if (A740DrrCapsVrrEnabled(CfgEnableDrr, SafeKmdod, DrrReady) != 0 &&
        hz == 120u && VsyncNum == 120u && den == 1u) {
        r.Numerator = 60u;
        r.Denominator = 1u;
    }
    return r;
}

/* v1.3.1.1: value actually written to D3DKMDT_VIDPN_TARGET_MODE::MinimumVSyncFreq before
 * pfnAddMode. The OS creates target mode sets with V2 sub-interfaces only when the KMD
 * queried DXGK_VIDPN_INTERFACE_VERSION_V2; V1 target-mode-set AddMode requires the
 * untouched {-1,-1} sentinel and calls DxgkBugCheck(0x113, subtype 7, adapter,
 * 0xFFFFFFFFC0000005, 0) on any other value (live v1.3.1.0 boot crash). When DRR/VRR is
 * not exposed (EnableDpu10Drr=0 default, KMDOD, DPU10 not ready) or only V1 is available,
 * keep {-1,-1} so dxgkrnl treats MinimumVSyncFreq as unspecified (== VSyncFreq). */
static __inline A740_DRR_RATIO A740DrrTargetModeMinVSync(unsigned int VsyncNum, unsigned int VsyncDen,
                                                         int CfgEnableDrr, int SafeKmdod, int DrrReady,
                                                         int V2Interface)
{
    A740_DRR_RATIO r;
    if (V2Interface == 0 || A740DrrCapsVrrEnabled(CfgEnableDrr, SafeKmdod, DrrReady) == 0) {
        r.Numerator = A740_DRR_MIN_VSYNC_UNSPEC;
        r.Denominator = A740_DRR_MIN_VSYNC_UNSPEC;
        return r;
    }
    return A740DrrMinVSync(VsyncNum, VsyncDen, CfgEnableDrr, SafeKmdod, DrrReady);
}

/* v1.3.1.1: true when a pinned mode's MinimumVSyncFreq is dxgkrnl's uninitialized/unset
 * sentinel {-1,-1} (or {-2,-2}/zero); callers must then treat min VSync == VSyncFreq. */
static __inline int A740DrrMinVSyncUnspecified(unsigned int Num, unsigned int Den)
{
    if (Num == 0u || Den == 0u) {
        return 1;
    }
    if (Num == A740_DRR_MIN_VSYNC_UNSPEC && Den == A740_DRR_MIN_VSYNC_UNSPEC) {
        return 1;
    }
    if (Num == 0xFFFFFFFEu && Den == 0xFFFFFFFEu) {
        return 1;
    }
    return 0;
}

/* Decide whether DispSetTimingsFromVidPn may take the lightweight DRR
 * 60<->120 Hz fast path or must run the full shared commit core. */
static __inline A740_DRR_ACTION A740DrrDecideSetTimingsAction(const A740_DRR_DISPATCH_IN *In)
{
    if (In == (const A740_DRR_DISPATCH_IN *)0) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    if (In->FromSetTimings == 0) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    if (A740DrrCapsVrrEnabled(In->CfgEnableDrr, In->SafeKmdod, In->DrrReady) == 0) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    /* Only a target-0-only, active, non-removed single path can use fast path. */
    if (In->PathCount != 1 || In->TargetId != 0u || In->PathActive == 0 || In->PathRemoved != 0) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    if (In->HasTarget0 == 0 || In->HasTarget1 != 0 || In->Target0PathOff != 0) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    if (In->RotationHoldActive != 0) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    /* Resolution/source size and pinned rotation must be unchanged. */
    if (In->ActiveSrcW == 0u || In->ActiveSrcH == 0u ||
        In->ActiveSrcW != In->CurrentSrcW || In->ActiveSrcH != In->CurrentSrcH) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    if (In->TargetRot < 1u || In->TargetRot > 4u || In->TargetRot != In->CurrentRot) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    /* Native DRR pair only: 120 Hz mode (min 60) or 60 Hz mode (min 60). */
    if (In->MinHz != 60u) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    if (In->TargetHz != 60u && In->TargetHz != 120u) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    /* Current hardware panel timing must also be in the 60/120 DRR pair. */
    if (In->CurrentHwHz != 60u && In->CurrentHwHz != 120u) {
        return A740_DRR_ACTION_FULL_COMMIT;
    }
    return A740_DRR_ACTION_DRR_FAST_PATH;
}