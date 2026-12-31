/*
 * QcomCamera.c - SM8650 (OnePlus Pad Pro / OPD2404) Titan/CAMSS + CCI v2 + Windows AVStream
 * Front & Rear Real Hardware Camera Driver for Windows 11 ARM64.
 *
 * Exposes two standard Windows AVStream Camera Capture Filters (bound to ACPI\CAIH0009 or ROOT\QcomCamera):
 *   - Filter 0 (Ref "Rear"):  Rear  SmartSens SC1320CS 13MP (CCI0_M1@0x36, CSIPHY1 -> CSID_LITE0 -> VFE_LITE0, RST GPIO82, MCLK1 GPIO101)
 *   - Filter 1 (Ref "Front"): Front SmartSens SC820CS   8MP  (CCI0_M0@0x10, CSIPHY4 -> CSID_LITE0 -> VFE_LITE0, RST EGPIO7,  MCLK4 GPIO104)
 *
 * Both sensors share CSID_LITE0 / VFE_LITE0 and CSID_LITE0 GSIV 637, so this first port enforces a
 * single active streaming path (mutually exclusive Rear/Front).
 * v5.1.0.0: continuous smooth AE (50 Hz anti-banding) + temporally smoothed grey-world AWB + fast startup:
 *   - per-frame 32x18 center-weighted subsampled RAW10 stats (luma + R/G/B, <0.2 ms CPU)
 *     drive a pure-integer closed-loop AE controller targeting mid-tone luma ~120/255 with
 *     +/-12 deadband and 25% damped exponential smoothing (15 Hz updates, no brightness hunting);
 *   - 50 Hz anti-banding quantizes exposure lines to exact 10 ms multiples when bright enough
 *     (front 1000 lines/10ms, rear 960 lines/10ms), falling back smoothly to fine line control
 *     in very bright scenes, while sensor analog gain is smoothly bounded 1x..16x;
 *   - grey-world AWB computes clamped Q8 gains (0.65x..1.85x) with 12.5%/frame temporal damping
 *     and applies them during RAW10->NV12 conversion (green stays unity, skin tones neutral);
 *   - eliminated blocking FILE_WRITE_THROUGH per-substep disk flushes: stage/stream events are
 *     appended to an in-memory ring (64x192B) and flushed as one buffered write per boot probe /
 *     stream start / first frame / AE lock / stop / abort, so first-frame startup is never stalled;
 *   - both Rear SC1320CS and Front SC820CS keep identical device IDs, 1280x720 NV12 format,
 *     initial 2400/2000 lines + 4x exposure, and live dual-camera compatibility.
 *
 * v5.0.7.0: fixes garbled live image + system/network stall after first frames:
 *   - cam_debayer_raw10_to_nv12 fixed-point center-bias unsigned underflow made every sample
 *     index wrap to cell 32767 (out-of-bounds read -> noisy garbage); rewritten to the fast
 *     4-MSB-reads-per-pair PadCamera algorithm with sparse AE/AWB and NV12 output;
 *   - worker frame_evt (NotificationEvent) is now cleared after each wait (was spinning a
 *     full CPU core at PASSIVE after the first frame -> network/system sluggishness);
 *   - Front SC820CS streaming now uses PadCamera's proven 3264x2448 / stride 4080 mode
 *     (shared DMA slots grown to ~10 MiB) and RDI0-before-VFE-WM0 init order;
 *   - dcache maintenance uses runtime CTR_EL0 line size; delivery no longer drops every
 *     frame when hw_frames advances during the snapshot copy.
 *
 * v5.0.6.0: fixes the instant SoC black-lock RIGHT AFTER cam_stream_hw_start():
 *   - CAMSS/CSID/VFE IRQ masks were written as 0 (which UNMASKS every source; Qualcomm
 *     mask bits are 1 = masked). Once the first CSI-2 packets arrived, CSID SPIs asserted
 *     to the GIC with no ISR -> interrupt storm -> tablet hard-lock. All masks now 0xffffffff
 *     exactly like hardware-proven PadCamera (status still latches for 2 ms polling);
 *   - VFE WM0 DMA PA now strictly bounded to 36-bit (IMAGE_ADDR=pa>>8 + ADDR_CFG low 8);
 *   - KS APIs removed from the PASSIVE worker (delivery re-kicks frame_dpc -> DPC path);
 *   - every [CAM_STAGE] + POLL_1ST/RX_IRQ/RDI_DONE/WORKER_WAKE/DELIVER_ENTER/EXIT/SMMU_GFSR
 *     is FILE_WRITE_THROUGH appended to persistent caihong_cam_stream.log (caihong_cam.log
 *     is overwritten by every boot probe, which previously lost pre-crash stages).
 *
 * v5.0.4.0: fixes instant whole-tablet hard-lock when opening Camera App:
 *   - Never touch CSID/VFE/CSIPHY unless every CAMCC/GCC clock + TITAN GDSC is re-enabled &
 *     read-back verified live at stream start (cam_sm8650_stream_prepare, fail-closed abort);
 *   - Apps SMMU bypass rewritten to proven PadCamera CB/SMR setup with read-back verify, fault
 *     clear and fail-closed on conflicting SMR (never let VFE DMA run with unknown SMMU state);
 *   - GIC CSID IRQ removed (all CSID/VFE IRQ masks 0): pure 1 ms PASSIVE poll thread only;
 *   - frame copy/debayer moved from DISPATCH KS Process to dedicated PASSIVE worker thread;
 *   - every stream-start substep writes a synchronous FILE_WRITE_THROUGH stage line to
 *     C:\Users\Public\caihong_cam.log and every hardware poll loop has a hard timeout cap.
 * Hardware constants verified from OPD2404 live.dts/dmesg + mainline Linux sm8650/camcc-sm8650.
 */
#include <ntddk.h>
#include <ntstrsafe.h>
#include <windef.h>
#define INITGUID
#include <guiddef.h>
#include <ks.h>
#include <ksmedia.h>

#include "camss_core.h"
#include "camss_hw_sm8650.h"
#include "camss_stream_sm8650.h"

#define CAM_POOL_TAG        'MACQ'
#define CAM_WIDTH           1280U
#define CAM_HEIGHT          720U
#define CAM_FPS             30U
#define CAM_FRAME_INTERVAL  333333LL /* 30 fps in 100ns units */
#define CAM_NV12_SIZE       ((CAM_WIDTH * CAM_HEIGHT * 3U) / 2U)
#define CAM_BITRATE         ((ULONG)((ULONGLONG)CAM_NV12_SIZE * 8ULL * CAM_FPS))

/* Standard Camera Interface GUIDs */
DEFINE_GUID(CAM_KSCATEGORY_VIDEO_CAMERA,
    0xE5323777, 0xF976, 0x4F5B, 0x9B, 0x55, 0xB9, 0x46, 0x99, 0xC4, 0x6E, 0x44);

DEFINE_GUID(CAM_MEDIASUBTYPE_NV12,
    0x3231564E, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71);

DEFINE_GUID(CAM_REAR_FILTER_GUID,
    0x7A4B9011, 0x8550, 0x4C61, 0x81, 0x01, 0x53, 0x35, 0x4B, 0x4A, 0x4E, 0x31);
DEFINE_GUID(CAM_FRONT_FILTER_GUID,
    0x7A4B9012, 0x8550, 0x4C61, 0x81, 0x02, 0x4F, 0x56, 0x33, 0x32, 0x44, 0x34);

typedef struct _CAM_PIN_CTX {
    PKSPIN         Pin;
    BOOLEAN        IsFront;
    BOOLEAN        Running;
    ULONG          DeliveredFrames;
    uint8_t       *Snapshot;
    CAM_STREAM_HW *Hw;
} CAM_PIN_CTX;

static CAM_SM8650_BRINGUP g_CamBringup;
static CAM_STREAM_HW      g_CamStream[2]; /* 0 = Rear SC1320CS, 1 = Front SC820CS */
static NTSTATUS           g_CamIrqConnectSt[2] = { STATUS_NOT_FOUND, STATUS_NOT_FOUND };
static ULONG              g_CamIrqVec[2] = { 0, 0 };
/* v5.0.4.0: GIC CSID IRQ is intentionally NOT connected. On real hardware, enabling all
 * CSID/VFE IRQ masks + level-triggered GIC SPI 637 risks a DIRQL interrupt storm / spinlock
 * livelock that hard-locks the whole tablet as soon as CSI RX starts. The hardware-proven
 * PadCamera path is pure 1 ms PASSIVE status polling (zero interrupt exposure). */
#define CAM_ENABLE_GIC_IRQ 0
static const char        *g_CamIrqMode = "PASSIVE_POLL_2MS";
static KEVENT             g_CamHwReadyEvt;
static KMUTEX             g_CamPowerLock;
static LONG               g_CamHwReadyInit = 0;
static LONG               g_CamProbeStarted = 0;
static BOOLEAN            g_CamHwPowered = FALSE;
static LONG               g_CamActiveStreams = 0;
static LONG               g_CamStreamBusy = 0; /* shared CSID_LITE0: only one active stream */

/* v5.1.0.0: buffered (non-write-through) file append/overwrite. Previously every stage
 * opened/wrote/closed with FILE_WRITE_THROUGH, causing dozens of synchronous disk flushes
 * during boot probe and stream start that stalled first-frame startup. */
static VOID CamWriteFileStr(PCWSTR Path, PCSTR Text, BOOLEAN Append)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile = NULL;
    SIZE_T len = 0;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Path || !Text) return;
    if (!NT_SUCCESS(RtlStringCbLengthA(Text, 32768, &len)) || len == 0) return;

    RtlInitUnicodeString(&path, Path);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ACCESS_MASK access = Append ? (FILE_APPEND_DATA | SYNCHRONIZE) : (FILE_WRITE_DATA | SYNCHRONIZE);
    ULONG disp = Append ? FILE_OPEN_IF : FILE_OVERWRITE_IF;
    if (NT_SUCCESS(ZwCreateFile(&hFile, access, &oa, &iosb, NULL,
                                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                disp, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        LARGE_INTEGER off;
        off.QuadPart = 0;
        (VOID)ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)Text, (ULONG)len, Append ? NULL : &off, NULL);
        (VOID)ZwClose(hFile);
    }
}

/* v5.1.0.0: in-memory ring for stage/stream diagnostics. All hot-path logging is pure
 * memory copy (no disk I/O). The ring is flushed once per lifecycle milestone as a single
 * buffered write to caihong_cam_stream.log. */
#define CAM_LOG_RING_SLOTS  64U
#define CAM_LOG_LINE_LEN    192U
static CHAR              g_CamLogRing[CAM_LOG_RING_SLOTS][CAM_LOG_LINE_LEN];
static CHAR              g_CamLogFlushBuf[CAM_LOG_RING_SLOTS * CAM_LOG_LINE_LEN + 64U];
static LONG              g_CamLogHead = 0;
static KSPIN_LOCK        g_CamLogLock;
static KMUTEX            g_CamLogFlushLock;
static BOOLEAN           g_CamLogLockInit = FALSE;

static VOID CamLogRingAppend(PCSTR Line)
{
    if (!Line || KeGetCurrentIrql() != PASSIVE_LEVEL || !g_CamLogLockInit) return;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&g_CamLogLock);
    LONG idx = g_CamLogHead;
    CHAR *dst = g_CamLogRing[idx % (LONG)CAM_LOG_RING_SLOTS];
    ULONG n = 0;
    while (n + 1U < CAM_LOG_LINE_LEN && Line[n] != '\0') {
        dst[n] = Line[n];
        n++;
    }
    dst[n] = '\0';
    g_CamLogHead = idx + 1;
    KeReleaseSpinLock(&g_CamLogLock, oldIrql);
}

static VOID CamLogFlushStream(VOID)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !g_CamLogLockInit) return;
    KeWaitForSingleObject(&g_CamLogFlushLock, Executive, KernelMode, FALSE, NULL);
    ULONG len = 0;
    KIRQL oldIrql = KeAcquireSpinLockRaiseToDpc(&g_CamLogLock);
    LONG head = g_CamLogHead;
    LONG start = (head > (LONG)CAM_LOG_RING_SLOTS) ? (head - (LONG)CAM_LOG_RING_SLOTS) : 0;
    for (LONG i = start; i < head; i++) {
        const CHAR *src = g_CamLogRing[i % (LONG)CAM_LOG_RING_SLOTS];
        while (*src != '\0' && len + 1U < sizeof(g_CamLogFlushBuf)) {
            g_CamLogFlushBuf[len++] = *src++;
        }
    }
    g_CamLogFlushBuf[len] = '\0';
    g_CamLogHead = 0;
    KeReleaseSpinLock(&g_CamLogLock, oldIrql);
    if (len > 0U) {
        CamWriteFileStr(L"\\??\\C:\\Users\\Public\\caihong_cam_stream.log", g_CamLogFlushBuf, TRUE);
    }
    KeReleaseMutex(&g_CamLogFlushLock, FALSE);
}

static BOOLEAN CamLogTagIsError(PCSTR Line)
{
    static const char *const kErrTags[] = {
        "ABORT", "FAIL", "TIMEOUT", "ERR", "INVALID", "BAD_"
    };
    for (ULONG t = 0; t < SIZEOF_ARRAY(kErrTags); t++) {
        const char *tag = kErrTags[t];
        SIZE_T tlen = 0;
        while (tag[tlen] != '\0') tlen++;
        for (SIZE_T i = 0; Line[i] != '\0'; i++) {
            SIZE_T k = 0;
            while (k < tlen && Line[i + k] == tag[k]) k++;
            if (k == tlen) return TRUE;
        }
    }
    return FALSE;
}

/* Stage trace: append to memory ring only (no disk flush per substep). Only abort/fail
 * lines trigger an immediate buffered flush so crash diagnostics still reach disk. */
static VOID CamStageLog(const char *Tag, uint32_t A, uint32_t B)
{
    CHAR line[224];
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    if (NT_SUCCESS(RtlStringCbPrintfA(
            line, sizeof(line),
            "[CAM_STAGE] t=%llums tag=%s a=0x%08x b=0x%08x\r\n",
            KeQueryInterruptTime() / 10000ULL, Tag ? Tag : "?", A, B))) {
        CamLogRingAppend(line);
        if (CamLogTagIsError(line)) {
            CamLogFlushStream();
        }
    }
}

/* Post-START event trace: append to memory ring only; flushed at first frame / stop. */
static VOID CamStreamEvent(CAM_STREAM_HW *hw, const char *Ev, uint32_t A, uint32_t B, uint32_t C)
{
    CHAR line[288];
    if (!hw || KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    if (NT_SUCCESS(RtlStringCbPrintfA(
            line, sizeof(line),
            "[CAM_STREAM_EVT] ev=%s t=%llums cam=%u a=0x%08x b=0x%08x c=0x%08x frames=%u isr=%u rx=0x%08x rdi=0x%08x\r\n",
            Ev ? Ev : "?", KeQueryInterruptTime() / 10000ULL, hw->cam_idx, A, B, C,
            hw->hw_frames, hw->isr_count, hw->rx_irq_last, hw->rdi_irq_last))) {
        CamLogRingAppend(line);
    }
}

static VOID CamAppendCkpt(PCSTR Tag, uint32_t A, uint32_t B)
{
    CamStageLog(Tag ? Tag : "PROBE_CKPT", A, B);
}

static VOID CamLogStreamState(PCSTR Ev, CAM_STREAM_HW *hw)
{
    CHAR line[320];
    if (!hw) return;
    if (NT_SUCCESS(RtlStringCbPrintfA(
            line, sizeof(line),
            "[CAM_STREAM] %s cam=%u irq=%s/0x%x uptime_ms=%llu wr_ok=%u wr_err=0x%08x isr=%u hw_frames=%u rx_irq=0x%08x rdi_irq=0x%08x\r\n",
            Ev, hw->cam_idx, g_CamIrqMode, g_CamIrqVec[0], KeQueryInterruptTime() / 10000ULL,
            hw->sensor_wr_ok, hw->sensor_wr_err,
            hw->isr_count, hw->hw_frames, hw->rx_irq_last, hw->rdi_irq_last))) {
        CamLogRingAppend(line);
    }
}

/* AE/AWB diagnostic summary (ring append; flushed with first frame / lock / stop). */
static VOID CamLogAeAwb(const char *Ev, CAM_STREAM_HW *hw)
{
    CHAR line[288];
    if (!hw || KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    CAM_AE_AWB_STATE *st = &hw->ae_awb;
    if (NT_SUCCESS(RtlStringCbPrintfA(
            line, sizeof(line),
            "[CAM_AE_AWB] ev=%s cam=%u t=%llums frame=%u y=%u ema=%u lin=%u rgb=%u/%u/%u exp=%u gx64=%u wb=%u/%u upd=%u lock=%u\r\n",
            Ev ? Ev : "?", hw->cam_idx, KeQueryInterruptTime() / 10000ULL,
            st->frames_seen, st->last_stats.luma_avg, (st->luma_ema_q8 + 128U) >> 8,
            st->last_stats.lin_avg, st->last_stats.r_avg, st->last_stats.g_avg, st->last_stats.b_avg,
            st->exp_lines, st->gain_x64, st->r_gain_q8, st->b_gain_q8,
            st->apply_count, st->locked))) {
        CamLogRingAppend(line);
    }
}

static VOID CamUnmapStreamingMmio(VOID)
{
    for (int i = 0; i < 2; i++) {
        if (g_CamStream[i].cci_va)    { MmUnmapIoSpace((PVOID)g_CamStream[i].cci_va, SM8650_CAM_SZ_CCI); g_CamStream[i].cci_va = NULL; }
        if (g_CamStream[i].csiphy_va) { MmUnmapIoSpace((PVOID)g_CamStream[i].csiphy_va, 0x2000U); g_CamStream[i].csiphy_va = NULL; }
        if (g_CamStream[i].csid_va)   { MmUnmapIoSpace((PVOID)g_CamStream[i].csid_va, 0x1000U); g_CamStream[i].csid_va = NULL; }
        if (g_CamStream[i].vfe_va)    { MmUnmapIoSpace((PVOID)g_CamStream[i].vfe_va, 0x1800U); g_CamStream[i].vfe_va = NULL; }
    }
}

static VOID CamMapStreamingMmio(VOID);

static BOOLEAN CamPowerAcquire(VOID)
{
    CamStageLog("PWR_ACQUIRE_WAIT", g_CamActiveStreams, g_CamHwPowered);
    KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
    CamStageLog("PWR_ACQUIRE_LOCKED", g_CamActiveStreams, g_CamHwPowered);
    if (!g_CamHwPowered) {
        /* v5.0.4.0: re-vote rails + re-enable & VERIFY every GCC/CAMCC clock + GDSC + CPAS QCH.
         * Returns 0 if ANY stream clock is still gated -> abort stream start safely. */
        CamStageLog("PWR_PREPARE_BEGIN", g_CamBringup.camnoc_axi, g_CamBringup.cpas_ahb);
        if (cam_sm8650_stream_prepare(&g_CamBringup, CamStageLog)) {
            if (!g_CamStream[0].cci_va) {
                CamStageLog("PWR_MAP_MMIO", 0U, 0U);
                CamMapStreamingMmio();
            }
            g_CamHwPowered = TRUE;
            CamStageLog("PWR_READY", g_CamStream[0].cci_va ? 1U : 0U, g_CamStream[1].csiphy_va ? 1U : 0U);
        } else {
            CamStageLog("PWR_PREPARE_FAIL", g_CamBringup.camnoc_axi, g_CamBringup.cpas_ahb);
        }
    }
    if (g_CamHwPowered) {
        g_CamActiveStreams++;
    }
    BOOLEAN ok = g_CamHwPowered;
    KeReleaseMutex(&g_CamPowerLock, FALSE);
    return ok;
}

static VOID CamPowerRelease(VOID)
{
    CamStageLog("PWR_RELEASE", g_CamActiveStreams, g_CamHwPowered);
    KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
    if (g_CamActiveStreams > 0) {
        g_CamActiveStreams--;
    }
    if (g_CamActiveStreams == 0 && g_CamHwPowered) {
        CamStageLog("PWR_POWER_DOWN", 0U, 0U);
        cam_sm8650_power_down();
        g_CamHwPowered = FALSE;
    }
    KeReleaseMutex(&g_CamPowerLock, FALSE);
}

static VOID CamFrameDpc(PKDPC Dpc, PVOID DeferredContext, PVOID Arg1, PVOID Arg2)
{
    CAM_STREAM_HW *hw = (CAM_STREAM_HW *)DeferredContext;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    PKSPIN pin = hw ? (PKSPIN)InterlockedCompareExchangePointer(&hw->active_pin, NULL, NULL) : NULL;
    if (pin && hw->streaming) {
        KsPinAttemptProcessing(pin, TRUE);
    }
}

static VOID CamMapStreamingMmio(VOID)
{
    g_CamStream[0].trace_fn = CamStreamEvent;
    g_CamStream[1].trace_fn = CamStreamEvent;
    if (g_CamStream[0].cci_va || g_CamStream[1].cci_va) return;
    PHYSICAL_ADDRESS pa;
    /* Rear SC1320CS: CCI0 M1 + CSIPHY1 + CSID_LITE0 + VFE_LITE0 */
    g_CamStream[0].cam_idx    = 0U;
    g_CamStream[0].csiphy_id  = 1U;
    g_CamStream[0].raw_w      = CAM_REAR_RAW_W;
    g_CamStream[0].raw_h      = CAM_REAR_RAW_H;
    g_CamStream[0].raw_stride = CAM_REAR_RAW_STRIDE;
    g_CamStream[0].raw_bytes  = CAM_REAR_RAW_BYTES;
    g_CamStream[0].bayer_fmt  = CAM_BAYER_BGGR;
    g_CamStream[0].mirror_x   = FALSE;

    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CCI0;       g_CamStream[0].cci_va    = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CCI, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSIPHY1;    g_CamStream[0].csiphy_va = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x2000U, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSID_LITE0; g_CamStream[0].csid_va   = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x1000U, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_VFE_LITE0;  g_CamStream[0].vfe_va    = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x1800U, PAGE_READWRITE | PAGE_NOCACHE);

    /* Front SC820CS: CCI0 M0 + CSIPHY4 + shared CSID_LITE0 + VFE_LITE0 */
    g_CamStream[1].cam_idx    = 1U;
    g_CamStream[1].csiphy_id  = 4U;
    g_CamStream[1].raw_w      = CAM_FRONT_RAW_W;
    g_CamStream[1].raw_h      = CAM_FRONT_RAW_H;
    g_CamStream[1].raw_stride = CAM_FRONT_RAW_STRIDE;
    g_CamStream[1].raw_bytes  = CAM_FRONT_RAW_BYTES;
    g_CamStream[1].bayer_fmt  = CAM_BAYER_BGGR;
    g_CamStream[1].mirror_x   = TRUE; /* selfie horizontal mirror, matches OPD2404 reference */

    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CCI0;       g_CamStream[1].cci_va    = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CCI, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSIPHY4;    g_CamStream[1].csiphy_va = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x2000U, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSID_LITE0; g_CamStream[1].csid_va   = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x1000U, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_VFE_LITE0;  g_CamStream[1].vfe_va    = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x1800U, PAGE_READWRITE | PAGE_NOCACHE);
}

static VOID CamSavePgmPreview(PCWSTR Path, const uint8_t *nv12, uint32_t w, uint32_t h)
{
    /* Downsample 4x (320x180) grayscale Y plane to tiny 58 KB PGM for instant visual inspection */
    uint32_t pw = w / 4U, ph = h / 4U;
    uint32_t sz = 32U + pw * ph;
    uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz, CAM_POOL_TAG);
    if (!buf) return;
    CHAR hdr[32];
    SIZE_T hlen = 0;
    if (!NT_SUCCESS(RtlStringCbPrintfA(hdr, sizeof(hdr), "P5\n%u %u\n255\n", pw, ph)) ||
        !NT_SUCCESS(RtlStringCbLengthA(hdr, sizeof(hdr), &hlen))) {
        ExFreePoolWithTag(buf, CAM_POOL_TAG);
        return;
    }
    RtlCopyMemory(buf, hdr, hlen);
    uint8_t *dst = buf + hlen;
    for (uint32_t y = 0; y < ph; y++) {
        const uint8_t *src = nv12 + (size_t)(y * 4U) * w;
        for (uint32_t x = 0; x < pw; x++) {
            dst[y * pw + x] = src[x * 4U];
        }
    }
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE hFile = NULL;
    RtlInitUnicodeString(&path, Path);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_WRITE_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        LARGE_INTEGER off; off.QuadPart = 0;
        (VOID)ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, buf, (ULONG)(hlen + pw * ph), &off, NULL);
        (VOID)ZwClose(hFile);
    }
    ExFreePoolWithTag(buf, CAM_POOL_TAG);
}

static uint64_t CamFnv64(const uint8_t *p, uint32_t n)
{
    uint64_t h = 14695981039346656037ULL;
    for (uint32_t i = 0; i < n; i += 31U) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

static BOOLEAN CamDeliverFramePassive(PKSPIN Pin);

static __attribute__((unused)) VOID CamSelfTestOne(uint32_t idx)
{
    CAM_STREAM_HW *hw = &g_CamStream[idx];
    if (!cam_stream_hw_start(hw, CamStageLog, CamDeliverFramePassive)) {
        CamLogStreamState("SELFTEST_START_FAIL", hw);
        return;
    }
    CamLogStreamState("SELFTEST_START_OK", hw);

    uint8_t *nv12 = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, CAM_NV12_SIZE, CAM_POOL_TAG);
    uint64_t h1 = 0, h2 = 0;
    uint32_t y_mean = 0, y_min = 255, y_max = 0, got_f1 = 0, got_f2 = 0;
    uint32_t waited_ms = 0;

    while (waited_ms < 2500U && hw->hw_frames < 3U) {
        if (!got_f1 && hw->hw_frames >= 1U && hw->dma_va[hw->ready_buf & 1U]) {
            h1 = CamFnv64(hw->dma_va[hw->ready_buf & 1U], hw->raw_bytes);
            got_f1 = 1U;
        }
        cam_sleep_ms(50U);
        waited_ms += 50U;
    }
    if (hw->hw_frames >= 1U && hw->dma_va[hw->ready_buf & 1U]) {
        const uint8_t *raw = hw->dma_va[hw->ready_buf & 1U];
        h2 = CamFnv64(raw, hw->raw_bytes);
        got_f2 = 1U;
        if (nv12) {
            cam_debayer_raw10_to_nv12(raw, hw->raw_w, hw->raw_h, hw->raw_stride,
                                      hw->bayer_fmt, hw->mirror_x, nv12, CAM_WIDTH, CAM_HEIGHT);
            uint64_t sum = 0;
            uint32_t cnt = 0;
            for (uint32_t k = 0; k < CAM_WIDTH * CAM_HEIGHT; k += 16U) {
                uint8_t v = nv12[k];
                sum += v;
                if (v < y_min) y_min = v;
                if (v > y_max) y_max = v;
                cnt++;
            }
            if (cnt) y_mean = (uint32_t)(sum / cnt);
            CamSavePgmPreview(idx == 0U ? L"\\??\\C:\\Users\\Public\\caihong_rear_frame.pgm"
                                        : L"\\??\\C:\\Users\\Public\\caihong_front_frame.pgm",
                              nv12, CAM_WIDTH, CAM_HEIGHT);
        }
    }

    /* Read live CSID/VFE diagnostic registers before stopping */
    uint32_t csid_top = hw->csid_va ? cam_rd32(hw->csid_va, CSID780_TOP_IRQ_STATUS) : 0U;
    uint32_t csid_rx  = hw->csid_va ? cam_rd32(hw->csid_va, CSID780_RX_IRQ_STATUS) : 0U;
    uint32_t csid_bd  = hw->csid_va ? cam_rd32(hw->csid_va, CSID780_BUF_DONE_IRQ_STATUS) : 0U;
    uint32_t csid_rdi = hw->csid_va ? cam_rd32(hw->csid_va, CSID780_RDI0_IRQ_STATUS) : 0U;

    cam_stream_hw_stop(hw, CamStageLog);
    if (nv12) ExFreePoolWithTag(nv12, CAM_POOL_TAG);

    CHAR line[420];
    if (NT_SUCCESS(RtlStringCbPrintfA(
            line, sizeof(line),
            "[CAM_SELFTEST] cam=%u hw_frames=%u isr=%u waited=%ums Y_mean=%u min=%u max=%u delta=%u h1=%08x h2=%08x csid_st=(top=0x%x rx=0x%x bd=0x%x rdi=0x%x)\r\n",
            idx, hw->hw_frames, hw->isr_count, waited_ms, y_mean, y_min, y_max,
            (got_f1 && got_f2 && h1 != h2) ? 1U : 0U,
            (uint32_t)h1, (uint32_t)h2, csid_top, csid_rx, csid_bd, csid_rdi))) {
        CamWriteFileStr(L"\\??\\C:\\Users\\Public\\caihong_cam_stream.log", line, TRUE);
    }
    CamLogStreamState("SELFTEST_STOP", hw);
    CamLogFlushStream();
}

static VOID CamProbeHardware(VOID)
{
    CHAR logBuf[1900];

    RtlZeroMemory(&g_CamBringup, sizeof(g_CamBringup));
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;

    cam_sm8650_power_and_probe_ex(&g_CamBringup, CamAppendCkpt);

    if ((g_CamBringup.camnoc_axi & 0x80000001U) == 1U &&
        (g_CamBringup.cpas_ahb & 0x80000001U) == 1U) {
        CamMapStreamingMmio();
    }
    BOOLEAN sharedDmaOk = cam_stream_prealloc_shared_dma();

    BOOLEAN rearOk  = (g_CamBringup.rear_err == 0U && g_CamBringup.rear_id == SM8650_CAM_REAR_CHIP_ID);
    BOOLEAN frontOk = (g_CamBringup.front_err == 0U && g_CamBringup.front_id == SM8650_CAM_FRONT_CHIP_ID);

    (VOID)RtlStringCbPrintfA(
        logBuf, sizeof(logBuf),
        "=== WinQcomCamera v5.1.0.0 (SM8650 OPD2404 OnePlus Pad Pro Real HW MIPI CSI-2 AVStream) ===\r\n"
        "RPMH_MASK=0x%08x MXC_HLVL=%u MMCX_HLVL=%u MX_HLVL=%u\r\n"
        "GCC_BCR=0x%08x GCC_CAM_AHB=0x%08x GCC_CAM_XO=0x%08x GCC_HF_AXI=0x%08x GCC_SF_AXI=0x%08x\r\n"
        "TITAN_GDSC=0x%08x TITAN_CFG=0x%08x PLL0=0x%08x PLL2=0x%08x CCI_37M5=%u\r\n"
        "CPAS_AHB=0x%08x CAMNOC_AXI=0x%08x CCI0_CBCR=0x%08x MCLK1=0x%08x MCLK4=0x%08x\r\n"
        "STREAM_CLKS: CSID=0x%08x IFE_LITE=0x%08x CSIPHY1=0x%08x CSIPHY4=0x%08x\r\n"
        "CPAS_VER=0x%08x QCH(0x%x->0x%x) AON_SEL=(0x%x,0x%x)\r\n"
        "VERSIONS: CSID_LITE0=0x%08x VFE_LITE0=0x%08x\r\n"
        "IRQ_CONNECT: DISABLED_FOR_SAFETY(GSIV=0x%x)=0x%08x MODE=%s (pure 1ms PASSIVE poll, masks=0)\r\n"
        "SHARED_DMA: ok=%u sz=%u pa0=0x%llx pa1=0x%llx\r\n"
        "CCI0_VER=0x%08x rst_ok=%u (M0=Front SC820CS@0x10, M1=Rear SC1320CS@0x36)\r\n"
        "REAR_SC1320CS(CCI0_M1@0x36): probed=%u id=0x%04x err=0x%08x (exp=0xC658)\r\n"
        "FRONT_SC820CS(CCI0_M0@0x10): probed=%u id=0x%04x err=0x%08x (exp=0xD154)\r\n"
        "AVSTREAM_FILTERS: Rear(SC1320CS) + Front(SC820CS) REGISTERED (shared CSID_LITE0 single-path)\r\n",
        g_CamBringup.rpmh_mask, g_CamBringup.mxc_vlvl, g_CamBringup.mmcx_vlvl, g_CamBringup.mx_vlvl,
        g_CamBringup.gcc_bcr, g_CamBringup.gcc_ahb, g_CamBringup.gcc_xo,
        g_CamBringup.gcc_hf_axi, g_CamBringup.gcc_sf_axi,
        g_CamBringup.titan_gdscr, g_CamBringup.titan_cfg,
        g_CamBringup.pll0_mode, g_CamBringup.pll2_mode, g_CamBringup.cci_clk_37m5,
        g_CamBringup.cpas_ahb, g_CamBringup.camnoc_axi,
        g_CamBringup.cci0_cbcr, g_CamBringup.mclk1_cbcr, g_CamBringup.mclk4_cbcr,
        g_CamBringup.csid_cbcr, g_CamBringup.ife_lite_cbcr,
        g_CamBringup.csiphy1_cbcr, g_CamBringup.csiphy4_cbcr,
        g_CamBringup.cpas_ver, g_CamBringup.qch_before, g_CamBringup.qch_after,
        g_CamBringup.aon_sel0, g_CamBringup.aon_sel1,
        g_CamBringup.csid_lite0_ver, g_CamBringup.vfe_lite0_ver,
        g_CamIrqVec[0], (uint32_t)g_CamIrqConnectSt[0], g_CamIrqMode,
        sharedDmaOk ? 1u : 0u, g_CamSharedDmaSz,
        (unsigned long long)g_CamSharedDmaPa[0], (unsigned long long)g_CamSharedDmaPa[1],
        g_CamBringup.cci0_ver, g_CamBringup.cci0_rst_ok,
        rearOk ? 1u : 0u, g_CamBringup.rear_id, g_CamBringup.rear_err,
        frontOk ? 1u : 0u, g_CamBringup.front_id, g_CamBringup.front_err);
    CamWriteFileStr(L"\\??\\C:\\Users\\Public\\caihong_cam.log", logBuf, FALSE);
    CamWriteFileStr(L"\\??\\C:\\Users\\Public\\winsheng_cam.log", logBuf, FALSE);

    /* Put sensors into RESET_N LOW + gate MCLK1/MCLK4 while idle (CAMCC/GDSC/RPMh safe!) */
    KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
    if (g_CamActiveStreams == 0) {
        cam_sm8650_power_down();
        g_CamHwPowered = FALSE;
        CamWriteFileStr(L"\\??\\C:\\Users\\Public\\caihong_cam.log",
                        "CAM_IDLE_STATE: sensors=RESET_N_LOW mclk1/mclk4=OFF ldoi3=KEPT_ON (USB shared) rails=KEPT_VOTED\r\n", TRUE);
    } else {
        g_CamHwPowered = TRUE;
    }
    KeReleaseMutex(&g_CamPowerLock, FALSE);

    /* v5.1.0.0: single buffered flush of probe checkpoints to persistent stream log. */
    CamLogFlushStream();

    if (g_CamHwReadyInit) {
        KeSetEvent(&g_CamHwReadyEvt, IO_NO_INCREMENT, FALSE);
    }
}

/* ---- Windows AVStream Capture Pin (1280x720 NV12 Real Hardware MIPI CSI-2) ---- */

static BOOLEAN CamDeliverFramePassive(PKSPIN Pin);

static NTSTATUS CamPinCreate(PKSPIN Pin, PIRP Irp)
{
    CAM_PIN_CTX *ctx;
    PKSFILTER filter = KsPinGetParentFilter(Pin);
    BOOLEAN isFront = FALSE;

    CamStageLog("PIN_CREATE_ENTER", Pin ? 1U : 0U, 0U);

    UNREFERENCED_PARAMETER(Irp);
    if (filter && filter->Descriptor && filter->Descriptor->ReferenceGuid) {
        if (RtlCompareMemory(filter->Descriptor->ReferenceGuid, &CAM_FRONT_FILTER_GUID, sizeof(GUID)) == sizeof(GUID)) {
            isFront = TRUE;
        }
    }

    ctx = (CAM_PIN_CTX *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), CAM_POOL_TAG);
    if (!ctx) return STATUS_INSUFFICIENT_RESOURCES;
    ctx->Pin = Pin;
    ctx->IsFront = isFront;
    ctx->Running = FALSE;
    ctx->DeliveredFrames = 0;
    ctx->Hw = &g_CamStream[isFront ? 1 : 0];
    ctx->Snapshot = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED,
        isFront ? CAM_FRONT_RAW_BYTES : CAM_REAR_RAW_BYTES, CAM_POOL_TAG);
    if (!ctx->Snapshot) {
        ExFreePoolWithTag(ctx, CAM_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Pin->Context = ctx;
    CamStageLog("PIN_CREATE_OK", ctx->IsFront ? 1U : 0U, 4U);
    CamLogStreamState("PIN_CREATE", ctx->Hw);
    return STATUS_SUCCESS;
}

static NTSTATUS CamPinClose(PKSPIN Pin, PIRP Irp)
{
    CAM_PIN_CTX *ctx = (CAM_PIN_CTX *)Pin->Context;
    UNREFERENCED_PARAMETER(Irp);
    CamStageLog("PIN_CLOSE_ENTER", ctx ? 1U : 0U, 0U);
    if (ctx) {
        if (ctx->Running && ctx->Hw) {
            ctx->Running = FALSE;
            (void)InterlockedCompareExchangePointer(&ctx->Hw->active_pin, NULL, Pin);
            cam_stream_hw_stop(ctx->Hw, CamStageLog);
            KeFlushQueuedDpcs();
            CamLogAeAwb("FINAL", ctx->Hw);
            CamLogStreamState("CLOSE", ctx->Hw);
            CamLogFlushStream();
            CamPowerRelease();
        }
        ExFreePoolWithTag(ctx->Snapshot, CAM_POOL_TAG);
        ExFreePoolWithTag(ctx, CAM_POOL_TAG);
        Pin->Context = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS CamPinSetDeviceState(PKSPIN Pin, KSSTATE ToState, KSSTATE FromState)
{
    CAM_PIN_CTX *ctx = (CAM_PIN_CTX *)Pin->Context;
    if (!ctx || !ctx->Hw) return STATUS_SUCCESS;

    CamStageLog("PIN_STATE_ENTER",
                (ctx->IsFront ? 0x100U : 0U) | (uint32_t)FromState, (uint32_t)ToState);

    if (ToState == KSSTATE_RUN && !ctx->Running) {
        if (g_CamHwReadyInit) {
            LARGE_INTEGER to;
            to.QuadPart = -80000000LL; /* wait up to 8s for HW probe */
            if (KeWaitForSingleObject(&g_CamHwReadyEvt, Executive, KernelMode, FALSE, &to) != STATUS_SUCCESS) {
                CamStageLog("PIN_STATE_ABORT_HW_NOT_READY", 0U, 0U);
                return STATUS_DEVICE_NOT_READY;
            }
        }
        /* Both sensors share CSID_LITE0/VFE_LITE0: only one stream active at a time */
        if (InterlockedCompareExchange(&g_CamStreamBusy, 1, 0) != 0) {
            CamStageLog("PIN_STATE_ABORT_BUSY", ctx->IsFront ? 1U : 0U, 0U);
            return STATUS_DEVICE_BUSY;
        }
        CamStageLog("PIN_STATE_POWER_ACQ", ctx->IsFront ? 1U : 0U, 0U);
        if (!CamPowerAcquire()) {
            InterlockedExchange(&g_CamStreamBusy, 0);
            return STATUS_DEVICE_NOT_READY;
        }
        ctx->DeliveredFrames = 0;
        if (InterlockedCompareExchangePointer(&ctx->Hw->active_pin, Pin, NULL) != NULL) {
            CamPowerRelease();
            InterlockedExchange(&g_CamStreamBusy, 0);
            return STATUS_DEVICE_BUSY;
        }
        ctx->Running = TRUE;
        CamStageLog("PIN_STATE_START_BEGIN", ctx->IsFront ? 1U : 0U, 0U);
        BOOLEAN started = cam_stream_hw_start(ctx->Hw, CamStageLog, CamDeliverFramePassive);
        CamLogStreamState(started ? "START" : "START_FAIL", ctx->Hw);
        CamLogFlushStream();
        if (!started) {
            ctx->Running = FALSE;
            (void)InterlockedCompareExchangePointer(&ctx->Hw->active_pin, NULL, Pin);
            CamPowerRelease();
            InterlockedExchange(&g_CamStreamBusy, 0);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        CamStageLog("PIN_STATE_START_OK", ctx->IsFront ? 1U : 0U, (uint32_t)g_CamStreamBusy);
    } else if (ToState != KSSTATE_RUN && ctx->Running) {
        ctx->Running = FALSE;
        (void)InterlockedCompareExchangePointer(&ctx->Hw->active_pin, NULL, Pin);
        CamStageLog("PIN_STATE_STOP_BEGIN", (uint32_t)FromState, (uint32_t)ToState);
        cam_stream_hw_stop(ctx->Hw, CamStageLog);
        KeFlushQueuedDpcs();
        CamLogAeAwb("FINAL", ctx->Hw);
        CamLogStreamState("STOP", ctx->Hw);
        CamLogFlushStream();
        CamPowerRelease();
        InterlockedExchange(&g_CamStreamBusy, 0);
    }
    return STATUS_SUCCESS;
}

/* v5.0.4.0: runs on the PASSIVE frame worker thread ONLY. The heavy 1.3 MB dcache-clean +
 * snapshot copy + 1280x720 RAW10->NV12 software debayer is deliberately NOT executed in
 * KSPIN_DISPATCH.Process (DISPATCH_LEVEL), which can monopolize a CPU at DISPATCH and
 * starve the system the instant the first sensor frame arrives. */
static BOOLEAN CamDeliverFramePassive(PKSPIN Pin)
{
    CAM_PIN_CTX *ctx = Pin ? (CAM_PIN_CTX *)Pin->Context : NULL;
    PKSSTREAM_POINTER leading;

    if (!ctx || !ctx->Running || !ctx->Hw || !ctx->Hw->streaming) return FALSE;
    CAM_STREAM_HW *hw = ctx->Hw;

    uint32_t curHw = hw->hw_frames;
    if (curHw == 0U || curHw <= ctx->DeliveredFrames) {
        return FALSE;
    }

    KeMemoryBarrier();
    uint32_t ridx = hw->ready_buf & 1U;
    if (!hw->dma_va[ridx]) return FALSE;
    /* v5.0.7.0: skip only if this slot is already re-armed for DMA writing (tearing guard). */
    if (ridx == (hw->active_buf & 1U)) return FALSE;

    if (!hw->log_dev_enter) {
        hw->log_dev_enter = 1U;
        CamStreamEvent(hw, "DELIVER_ENTER", curHw, ridx, hw->hw_frames);
    }
    leading = KsPinGetLeadingEdgeStreamPointer(Pin, KSSTREAM_POINTER_STATE_LOCKED);
    if (!leading) return FALSE;

    if (leading->OffsetOut.Remaining >= CAM_NV12_SIZE && leading->OffsetOut.Data != NULL) {
        cam_dcache_clean_inv(hw->dma_va[ridx], hw->raw_bytes);
        /* Snapshot the completed slot; once copied, later frame completions cannot corrupt
         * our debayer source (v5.0.7.0 removed the curHw != hw_frames drop that discarded
         * every frame under CPU load). */
        RtlCopyMemory(ctx->Snapshot, hw->dma_va[ridx], hw->raw_bytes);
        KeMemoryBarrier();
        if (!hw->streaming) {
            KsStreamPointerUnlock(leading, FALSE);
            return FALSE;
        }
        /* v5.1.0.0: per-frame 32x18 center-weighted RAW10 stats + pure-integer AE/AWB.
         * Stats scan (~576 quads) and control math cost <0.2 ms CPU. Sensor exposure/gain
         * registers are written over CCI only when the quantized state actually changes
         * (15 Hz max while converging, zero writes once inside the +/-12 luma deadband). */
        CAM_AE_STATS aeStats;
        cam_ae_stats_compute(ctx->Snapshot, hw->raw_w, hw->raw_h, hw->raw_stride,
                             hw->bayer_fmt, &aeStats);
        uint32_t newExp = hw->ae_awb.exp_lines;
        uint32_t newGain = hw->ae_awb.gain_x64;
        uint32_t wasLocked = hw->ae_awb.locked;
        uint32_t aeChanged = (uint32_t)cam_ae_awb_update(&hw->ae_awb, &aeStats, &newExp, &newGain);
        if (aeChanged && hw->cci_va) {
            if (hw->cam_idx == 0U) {
                cam_sm8650_apply_ae(hw->cci_va, 1U, SM8650_CAM_REAR_CCI_MASTER,
                                    SM8650_CAM_REAR_I2C_ADDR7, newExp, newGain);
            } else {
                cam_sm8650_apply_ae(hw->cci_va, 0U, SM8650_CAM_FRONT_CCI_MASTER,
                                    SM8650_CAM_FRONT_I2C_ADDR7, newExp, newGain);
            }
        }
        BOOLEAN newlyLocked = (!wasLocked && hw->ae_awb.locked) ? TRUE : FALSE;
        cam_debayer_raw10_to_nv12_wb(
            ctx->Snapshot, hw->raw_w, hw->raw_h, hw->raw_stride,
            hw->bayer_fmt, hw->mirror_x,
            hw->ae_awb.r_gain_q8, hw->ae_awb.b_gain_q8,
            (uint8_t *)leading->OffsetOut.Data, CAM_WIDTH, CAM_HEIGHT);
        BOOLEAN first = (ctx->DeliveredFrames == 0U);
        ctx->DeliveredFrames = curHw;
        if (leading->StreamHeader != NULL) {
            PKSSTREAM_HEADER hdr = leading->StreamHeader;
            hdr->Duration = CAM_FRAME_INTERVAL;
            hdr->OptionsFlags = KSSTREAM_HEADER_OPTIONSF_SPLICEPOINT |
                                KSSTREAM_HEADER_OPTIONSF_DURATIONVALID;
            if (hdr->Size >= sizeof(KSSTREAM_HEADER) + sizeof(KS_FRAME_INFO)) {
                PKS_FRAME_INFO fi = (PKS_FRAME_INFO)(hdr + 1);
                fi->ExtendedHeaderSize = sizeof(KS_FRAME_INFO);
                fi->PictureNumber = (LONGLONG)curHw;
                fi->DropCount = 0;
                fi->dwFrameFlags = KS_VIDEO_FLAG_FRAME;
            }
        }
        /* NOTE: KsStreamPointerAdvanceOffsetsAndUnlock adds OutUsed to StreamHeader->DataUsed!
         * Do NOT pre-assign hdr->DataUsed = CAM_NV12_SIZE or DataUsed doubles (> FrameExtent)! */
        KsStreamPointerAdvanceOffsetsAndUnlock(leading, 0, CAM_NV12_SIZE, TRUE);
        if (!hw->log_dev_exit) {
            hw->log_dev_exit = 1U;
            CamStreamEvent(hw, "DELIVER_EXIT", curHw, CAM_NV12_SIZE, hw->hw_frames);
        }
        if (first) {
            CamStageLog("FIRST_FRAME_DELIVERED", curHw, hw->raw_bytes);
            CamLogAeAwb("FIRST", hw);
            CamLogStreamState("FIRST_MF_FRAME", hw);
            CamLogFlushStream();
        } else if (curHw == 4U) {
            CamLogStreamState("FOURTH_MF_FRAME", hw);
        } else if (newlyLocked) {
            CamLogAeAwb("LOCKED", hw);
            CamLogFlushStream();
        }
        return TRUE;
    }
    KsStreamPointerUnlock(leading, FALSE);
    return FALSE;
}

/* Called by KS at IRQL <= DISPATCH_LEVEL: O(1) event signal only, never blocks / copies. */
static NTSTATUS CamPinProcess(PKSPIN Pin)
{
    CAM_PIN_CTX *ctx = (CAM_PIN_CTX *)Pin->Context;
    CAM_STREAM_HW *hw = ctx ? ctx->Hw : NULL;
    if (!hw || !ctx->Running || !hw->streaming) return STATUS_PENDING;
    KeSetEvent(&hw->frame_evt, IO_NO_INCREMENT, FALSE);
    return STATUS_PENDING;
}

static NTSTATUS CamPinIntersect(PVOID Context, PIRP Irp, PKSP_PIN PinInstance,
                                PKSDATARANGE CallerDataRange, PKSDATARANGE DescriptorDataRange,
                                ULONG BufferSize, PVOID Data, PULONG DataSize)
{
    const KS_DATARANGE_VIDEO *caller = (const KS_DATARANGE_VIDEO *)CallerDataRange;
    const KS_DATARANGE_VIDEO *desc   = (const KS_DATARANGE_VIDEO *)DescriptorDataRange;
    ULONG fmtSize = sizeof(KS_DATAFORMAT_VIDEOINFOHEADER);

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(PinInstance);

    if (caller->DataRange.FormatSize < sizeof(KSDATARANGE)) return STATUS_NO_MATCH;
    *DataSize = fmtSize;
    if (BufferSize == 0) return STATUS_BUFFER_OVERFLOW;
    if (BufferSize < fmtSize) return STATUS_BUFFER_TOO_SMALL;

    KS_DATAFORMAT_VIDEOINFOHEADER *out = (KS_DATAFORMAT_VIDEOINFOHEADER *)Data;
    RtlZeroMemory(out, fmtSize);
    out->DataFormat = desc->DataRange;
    out->DataFormat.FormatSize = fmtSize;
    out->DataFormat.SampleSize = CAM_NV12_SIZE;
    out->VideoInfoHeader = desc->VideoInfoHeader;
    return STATUS_SUCCESS;
}

static const KS_DATARANGE_VIDEO g_CamFormatNV12 = {
    {
        sizeof(KS_DATARANGE_VIDEO),
        0,
        CAM_NV12_SIZE,
        0,
        STATICGUIDOF(KSDATAFORMAT_TYPE_VIDEO),
        { 0x3231564E, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } },
        STATICGUIDOF(KSDATAFORMAT_SPECIFIER_VIDEOINFO)
    },
    TRUE,
    TRUE,
    KS_VIDEOSTREAM_CAPTURE,
    0,
    {
        STATICGUIDOF(KSDATAFORMAT_SPECIFIER_VIDEOINFO),
        KS_AnalogVideo_None,
        { CAM_WIDTH, CAM_HEIGHT },
        { CAM_WIDTH, CAM_HEIGHT },
        { CAM_WIDTH, CAM_HEIGHT },
        1, 1,
        1, 1,
        { CAM_WIDTH, CAM_HEIGHT },
        { CAM_WIDTH, CAM_HEIGHT },
        1, 1,
        0, 0, 0, 0,
        CAM_FRAME_INTERVAL,
        CAM_FRAME_INTERVAL,
        CAM_BITRATE,
        CAM_BITRATE
    },
    {
        { 0, 0, CAM_WIDTH, CAM_HEIGHT },
        { 0, 0, CAM_WIDTH, CAM_HEIGHT },
        CAM_BITRATE,
        0,
        CAM_FRAME_INTERVAL,
        {
            sizeof(KS_BITMAPINFOHEADER),
            (LONG)CAM_WIDTH,
            (LONG)CAM_HEIGHT,
            1,
            12,
            0x3231564E,
            CAM_NV12_SIZE,
            0, 0, 0, 0
        }
    }
};

static const PKSDATARANGE g_CamPinFormats[] = {
    (PKSDATARANGE)&g_CamFormatNV12
};

static const KSPIN_DISPATCH g_CamPinDispatch = {
    CamPinCreate,
    CamPinClose,
    CamPinProcess,
    NULL,
    NULL,
    CamPinSetDeviceState,
    NULL,
    NULL,
    NULL,
    NULL
};

static DECLARE_SIMPLE_FRAMING_EX(
    g_CamPinFraming,
    STATICGUIDOF(KSMEMORY_TYPE_KERNEL_NONPAGED),
    KSALLOCATOR_REQUIREMENTF_SYSTEM_MEMORY | KSALLOCATOR_REQUIREMENTF_PREFERENCES_ONLY,
    4,
    0,
    CAM_NV12_SIZE,
    CAM_NV12_SIZE
);

static const KSPIN_DESCRIPTOR_EX g_CamPinDescriptors[] = {
    {
        &g_CamPinDispatch,
        NULL,
        {
            0, NULL,
            0, NULL,
            SIZEOF_ARRAY(g_CamPinFormats), g_CamPinFormats,
            KSPIN_DATAFLOW_OUT,
            KSPIN_COMMUNICATION_BOTH,
            &PINNAME_VIDEO_CAPTURE,
            &PINNAME_VIDEO_CAPTURE,
            { 0 }
        },
        KSPIN_FLAG_PROCESS_IN_RUN_STATE_ONLY | KSPIN_FLAG_ASYNCHRONOUS_PROCESSING,
        1, 1,
        &g_CamPinFraming,
        CamPinIntersect
    }
};

static const GUID g_CamFilterCategories[] = {
    { 0xE5323777, 0xF976, 0x4F5B, { 0x9B, 0x55, 0xB9, 0x46, 0x99, 0xC4, 0x6E, 0x44 } },
    STATICGUIDOF(KSCATEGORY_VIDEO),
    STATICGUIDOF(KSCATEGORY_CAPTURE)
};

static const KSFILTER_DESCRIPTOR g_RearFilterDesc = {
    NULL,
    NULL,
    KSFILTER_DESCRIPTOR_VERSION,
    0,
    &CAM_REAR_FILTER_GUID,
    DEFINE_KSFILTER_PIN_DESCRIPTORS(g_CamPinDescriptors),
    DEFINE_KSFILTER_CATEGORIES(g_CamFilterCategories),
    0, sizeof(KSNODE_DESCRIPTOR), NULL,
    0, NULL,
    NULL
};

static const KSFILTER_DESCRIPTOR g_FrontFilterDesc = {
    NULL,
    NULL,
    KSFILTER_DESCRIPTOR_VERSION,
    0,
    &CAM_FRONT_FILTER_GUID,
    DEFINE_KSFILTER_PIN_DESCRIPTORS(g_CamPinDescriptors),
    DEFINE_KSFILTER_CATEGORIES(g_CamFilterCategories),
    0, sizeof(KSNODE_DESCRIPTOR), NULL,
    0, NULL,
    NULL
};

static const PKSFILTER_DESCRIPTOR g_CamFilterDescs[] = {
    &g_RearFilterDesc,
    &g_FrontFilterDesc
};

static VOID CamProbeThread(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    /* Wait 4s after PnP start so filesystem & RPMh settle, then bring up both cameras */
    cam_sleep_ms(4000U);
    CamProbeHardware();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID CamConnectCsidIrqs(PCM_RESOURCE_LIST Translated)
{
    ULONG vec = SM8650_GSIV_CSID_LITE0;
    ULONG level = 0;
    KINTERRUPT_MODE mode = LevelSensitive;
    KAFFINITY affinity = 0;
    BOOLEAN shared = FALSE;

    ExInitializeRundownProtection(&g_CamStream[0].readers);
    ExInitializeRundownProtection(&g_CamStream[1].readers);
    KeInitializeSpinLock(&g_CamStream[0].lock);
    KeInitializeSpinLock(&g_CamStream[1].lock);
    KeInitializeDpc(&g_CamStream[0].frame_dpc, CamFrameDpc, &g_CamStream[0]);
    KeInitializeDpc(&g_CamStream[1].frame_dpc, CamFrameDpc, &g_CamStream[1]);

    /* Only connect a translated GIC interrupt descriptor (e.g. ACPI\CAIH0009).
     * ROOT\QcomCamera has NO translated resources: passing raw GSIV 637 with
     * Irql=0/Affinity=0 to IoConnectInterrupt returns STATUS_INVALID_PARAMETER
     * (0xC000000D). Instead leave irq_obj NULL so cam_stream_hw_start() activates
     * the 1 ms PASSIVE CSID_LITE0 polling thread (same frame-swap + DPC path). */
    BOOLEAN haveDesc = FALSE;
    if (Translated && Translated->Count > 0) {
        PCM_PARTIAL_RESOURCE_LIST prl = &Translated->List[0].PartialResourceList;
        for (ULONG i = 0; i < prl->Count; i++) {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR d = &prl->PartialDescriptors[i];
            if (d->Type != CmResourceTypeInterrupt) continue;
            vec = d->u.Interrupt.Vector;
            level = d->u.Interrupt.Level;
            affinity = d->u.Interrupt.Affinity;
            mode = (d->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive;
            shared = (d->ShareDisposition == CmResourceShareShared) ? TRUE : FALSE;
            haveDesc = (vec >= 32U && level >= 1U && level <= 15U);
            break;
        }
    }
    CamStageLog("IRQ_SETUP_DISABLED_SAFE", vec, level);
    g_CamIrqVec[0] = vec;
    NTSTATUS st = STATUS_NOT_SUPPORTED;
    if (CAM_ENABLE_GIC_IRQ && haveDesc) {
        st = IoConnectInterrupt(
            &g_CamStream[0].irq_obj,
            CamCsidLiteIsr,
            NULL,
            &g_CamStream[0].lock,
            vec,
            (KIRQL)level,
            (KIRQL)level,
            mode,
            shared,
            affinity,
            FALSE);
    }
    g_CamIrqConnectSt[0] = st;
    g_CamIrqConnectSt[1] = st;
    /* Always force polling mode: irq_obj stays NULL, PASSIVE 1 ms poll thread drives frames. */
    g_CamStream[0].irq_obj = NULL;
    g_CamStream[1].irq_obj = NULL;
    g_CamIrqMode = "PASSIVE_POLL_2MS";
    CamStageLog("IRQ_MODE_SELECTED", 1U, 0U);
}

static VOID CamDisconnectCsidIrqs(VOID)
{
    for (int i = 0; i < 2; i++) {
        if (g_CamStream[i].streaming) {
            g_CamStream[i].active_pin = NULL;
            cam_stream_hw_stop(&g_CamStream[i], CamStageLog);
        }
    }
    g_CamIrqActiveHw = NULL;
    if (g_CamStream[0].irq_obj) {
        IoDisconnectInterrupt(g_CamStream[0].irq_obj);
    }
    g_CamStream[0].irq_obj = NULL;
    g_CamStream[1].irq_obj = NULL;
    KeFlushQueuedDpcs();
    CamLogFlushStream();
}

static VOID CamDeviceStop(PKSDEVICE Device, PIRP Irp)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    CamDisconnectCsidIrqs();
    if (g_CamHwReadyInit) {
        KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
        if (g_CamHwPowered) {
            cam_sm8650_power_down();
            g_CamHwPowered = FALSE;
        }
        g_CamActiveStreams = 0;
        InterlockedExchange(&g_CamStreamBusy, 0);
        KeReleaseMutex(&g_CamPowerLock, FALSE);
    }
    CamUnmapStreamingMmio();
    cam_stream_free_all_dma(g_CamStream);
}

static VOID CamDeviceSetPower(PKSDEVICE Device, PIRP Irp, DEVICE_POWER_STATE To, DEVICE_POWER_STATE From)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(From);
    if (To != PowerDeviceD0 && g_CamHwReadyInit) {
        for (int i = 0; i < 2; i++) {
            if (g_CamStream[i].streaming) {
                cam_stream_hw_stop(&g_CamStream[i], CamStageLog);
            }
        }
        KeWaitForSingleObject(&g_CamPowerLock, Executive, KernelMode, FALSE, NULL);
        if (g_CamHwPowered) {
            cam_sm8650_power_down();
            g_CamHwPowered = FALSE;
        }
        KeReleaseMutex(&g_CamPowerLock, FALSE);
        CamLogFlushStream();
    }
}

static NTSTATUS CamDeviceStart(PKSDEVICE Device, PIRP Irp,
                               PCM_RESOURCE_LIST TranslatedResourceList,
                               PCM_RESOURCE_LIST UntranslatedResourceList)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(UntranslatedResourceList);

    if (InterlockedCompareExchange(&g_CamHwReadyInit, 1, 0) == 0) {
        KeInitializeEvent(&g_CamHwReadyEvt, NotificationEvent, FALSE);
        KeInitializeMutex(&g_CamPowerLock, 0U);
        KeInitializeSpinLock(&g_CamLogLock);
        KeInitializeMutex(&g_CamLogFlushLock, 0U);
        g_CamLogHead = 0;
        g_CamLogRing[0][0] = '\0';
        KeMemoryBarrier();
        g_CamLogLockInit = TRUE;
        RtlZeroMemory(g_CamStream, sizeof(g_CamStream));
    }

    CamConnectCsidIrqs(TranslatedResourceList);

    if (InterlockedCompareExchange(&g_CamProbeStarted, 1, 0) == 0) {
        HANDLE hThread = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, CamProbeThread, NULL))) {
            ZwClose(hThread);
        }
    }
    return STATUS_SUCCESS;
}

static const KSDEVICE_DISPATCH g_CamDeviceDispatch = {
    NULL,             /* Add */
    CamDeviceStart,   /* Start */
    NULL,             /* PostStart */
    NULL,             /* QueryStop */
    NULL,             /* CancelStop */
    CamDeviceStop,    /* Stop */
    NULL,             /* QueryRemove */
    NULL,             /* CancelRemove */
    CamDeviceStop,    /* Remove */
    NULL,             /* QueryCapabilities */
    CamDeviceStop,    /* SurpriseRemoval */
    NULL,             /* QueryPower */
    CamDeviceSetPower, /* SetPower */
    NULL              /* QueryInterface */
};

static const KSDEVICE_DESCRIPTOR g_CamDeviceDesc = {
    &g_CamDeviceDispatch,
    SIZEOF_ARRAY(g_CamFilterDescs),
    g_CamFilterDescs,
    KSDEVICE_DESCRIPTOR_VERSION,
    0
};

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    return KsInitializeDriver(DriverObject, RegistryPath, &g_CamDeviceDesc);
}
