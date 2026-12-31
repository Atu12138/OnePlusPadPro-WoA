/*
 * camss_stream_sm8650.h - SM8650 (OnePlus Pad Pro / OPD2404) single-path MIPI CSI-2 streaming engine
 *   Rear  SC1320CS: CCI0 M1 @0x36, CSIPHY1 (settle 0x14) -> CSID_LITE0 -> VFE_LITE0 RDI0/WM0
 *   Front SC820CS : CCI0 M0 @0x10, CSIPHY4 (settle 0x28) -> CSID_LITE0 -> VFE_LITE0 RDI0/WM0
 * Both sensors share CSID_LITE0/VFE_LITE0 (0x0ACCB000 / 0x0ACCC000) and CSID_LITE0 GSIV 637,
 * so only ONE stream may be active at a time (enforced in QcomCamera.c + shared IRQ context).
 * Register sequences verified against working OPD2404 PadCamera.cpp and mainline sm8650.dtsi.
 * v5.1.0.0: closed-loop AE/AWB state (CAM_AE_AWB_STATE) initialized with the same
 * hardware-proven 2400/2000 lines + 4x initial values; frame worker updates it per frame.
 */
#ifndef CAMSS_STREAM_SM8650_H
#define CAMSS_STREAM_SM8650_H

#include "camss_hw_sm8650.h"
#include "camss_csiphy_sm8650_regs.h"
#include "camss_sensor_tables_sm8650.h"
#include "camss_raw10_debayer.h"

/* ---- SM8650 CSID-lite (if-lite v880, base 0x0ACCB000) ---- */
#define CSID780_HW_VERSION                0x0000U
#define CSID780_RST_CFG                   0x000CU
#define CSID780_RST_CMD                   0x0010U
#define CSID780_IRQ_CMD                   0x0014U
#define CSID780_RUP_AUP_CMD               0x0018U
#define CSID780_TOP_IRQ_STATUS            0x007CU
#define CSID780_TOP_IRQ_MASK              0x0080U
#define CSID780_TOP_IRQ_CLEAR             0x0084U
#define CSID780_BUF_DONE_IRQ_STATUS       0x008CU
#define CSID780_BUF_DONE_IRQ_MASK         0x0090U
#define CSID780_BUF_DONE_IRQ_CLEAR        0x0094U
#define CSID780_RX_IRQ_STATUS             0x009CU
#define CSID780_RX_IRQ_MASK               0x00A0U
#define CSID780_RX_IRQ_CLEAR              0x00A4U
#define CSID780_RDI0_IRQ_STATUS           0x00ECU
#define CSID780_RDI0_IRQ_MASK             0x00F0U
#define CSID780_RDI0_IRQ_CLEAR            0x00F4U
#define CSID780_RX_CFG0                   0x0200U
#define CSID780_RX_CFG1                   0x0204U
#define CSID780_RDI0_CFG0                 0x0500U
#define CSID780_RDI0_CTRL                 0x0504U
#define CSID780_RDI0_CFG1                 0x0510U
#define CSID780_RDI0_ERR_RECOVERY_CFG0    0x0514U
#define CSID780_RDI0_FORMAT_MEASURE_CFG0  0x0580U
#define CSID780_RDI0_IRQ_SUB_PAT          0x0548U
#define CSID780_RDI0_IRQ_SUB_PER          0x054CU
#define CSID780_LITE_BUF_DONE_RDI0        (1U << 1)
#define CSID780_RUP_AUP_RDI0              ((1U << 4) | (1U << 20))

/* ---- SM8650 VFE-lite0 (base 0x0ACCC000 = ife-lite0 + 0x1000) ---- */
#define VFE8650_CORE_CGC_OVD              0x0014U
#define VFE8650_AHB_CGC_OVD               0x0018U
#define VFE8650_TOP_IRQ_STATUS_0          0x001CU
#define VFE8650_TOP_IRQ_MASK_0            0x0024U
#define VFE8650_TOP_IRQ_CLEAR_0           0x002CU
#define VFE8650_TOP_IRQ_CLEAR_1           0x0030U
#define VFE8650_TOP_IRQ_GLOBAL_CLEAR      0x0038U
#define VFE8650_BUS_CGC_OVD               0x0208U
#define VFE8650_BUS_IRQ_MASK_0            0x0218U
#define VFE8650_BUS_IRQ_CLEAR             0x0220U
#define VFE8650_BUS_IRQ_STATUS            0x0228U
#define VFE8650_BUS_IRQ_GLOBAL_CLEAR      0x0230U
#define VFE8650_BUS_IRQ_MASK_1            0x0260U
#define VFE8650_BUS_WM0_CFG               0x0400U
#define VFE8650_BUS_WM0_IMAGE_ADDR        0x0404U
#define VFE8650_BUS_WM0_FRAME_INCR        0x0408U
#define VFE8650_BUS_WM0_IMAGE_CFG_0       0x040CU
#define VFE8650_BUS_WM0_IMAGE_CFG_1       0x0410U
#define VFE8650_BUS_WM0_IMAGE_CFG_2       0x0414U
#define VFE8650_BUS_WM0_PACKER_CFG        0x0418U
#define VFE8650_BUS_WM0_MMU_PREFETCH      0x0460U
#define VFE8650_BUS_WM0_ADDR_CFG          0x0470U
#define VFE8650_BUS_WM0_DEBUG_STATUS_CFG  0x0488U

/* OPD2404 capture modes exactly matching PadCamera opd2404_camera_stream_open():
 * Rear SC1320CS 1920x1080 stride 2400, Front SC820CS 3264x2448 stride 4080. */
#define CAM_REAR_RAW_W                    1920U
#define CAM_REAR_RAW_H                    1080U
#define CAM_REAR_RAW_STRIDE               2400U
#define CAM_REAR_RAW_BYTES                (CAM_REAR_RAW_STRIDE * CAM_REAR_RAW_H) /* 2,592,000 */

#define CAM_FRONT_RAW_W                   3264U
#define CAM_FRONT_RAW_H                   2448U
#define CAM_FRONT_RAW_STRIDE              4080U /* ALIGNUP(3264*5/4, 16) */
#define CAM_FRONT_RAW_BYTES               (CAM_FRONT_RAW_STRIDE * CAM_FRONT_RAW_H) /* 9,987,840 */

typedef BOOLEAN (*CAM_DELIVER_FN)(PKSPIN Pin);

struct _CAM_STREAM_HW;
/* Persistent post-START event tracing (PASSIVE only; callback lives in QcomCamera.c). */
typedef VOID (*CAM_TRACE_FN)(struct _CAM_STREAM_HW *Hw, const char *Ev,
                             uint32_t A, uint32_t B, uint32_t C);

typedef struct _CAM_STREAM_HW {
    uint32_t           cam_idx;       /* 0 = Rear SC1320CS, 1 = Front SC820CS */
    uint32_t           csiphy_id;     /* 1 = Rear, 4 = Front */
    uint32_t           raw_w;
    uint32_t           raw_h;
    uint32_t           raw_stride;
    uint32_t           raw_bytes;
    CAM_BAYER_FMT      bayer_fmt;     /* both SmartSens sensors are BGGR per OPD2404 ISP */
    BOOLEAN            mirror_x;      /* Front SC820CS selfie horizontal mirror */

    volatile uint8_t  *cci_va;
    volatile uint8_t  *csiphy_va;
    volatile uint8_t  *csid_va;
    volatile uint8_t  *vfe_va;

    PKINTERRUPT        irq_obj;
    KDPC               frame_dpc;
    PVOID              active_pin;    /* PKSPIN when streaming */
    KSPIN_LOCK         lock;
    /* ROOT-enumerated fallback: when no translated GIC resource exists (IoConnectInterrupt
     * returns 0xC000000D for raw GSIV), a PASSIVE system thread polls CSID_LITE0 status
     * every 1 ms and drives the same buffer-swap + DPC frame path as the ISR. */
    KEVENT             poll_stop_evt;
    volatile LONG      poll_thread_alive;
    volatile LONG      poll_mode;

    /* v5.0.4.0 PASSIVE frame worker: all 1.3 MB copy + RAW10->NV12 debayer runs here at
     * PASSIVE_LEVEL, NEVER inside the DISPATCH_LEVEL KS Process callback / DPC. */
    KEVENT             frame_evt;
    KEVENT             worker_stop_evt;
    volatile LONG      worker_alive;
    CAM_DELIVER_FN     deliver_fn;
    CAM_TRACE_FN       trace_fn;
    volatile uint32_t  log_poll1;
    volatile uint32_t  log_rx_irq;
    volatile uint32_t  log_rdi_done;
    volatile uint32_t  log_smmu;
    volatile uint32_t  log_worker_wake;
    volatile uint32_t  log_dev_enter;
    volatile uint32_t  log_dev_exit;

    uint8_t           *dma_va[2];
    uint64_t           dma_pa[2];
    uint32_t           dma_alloc_sz;
    BOOLEAN            dma_shared;

    EX_RUNDOWN_REF     readers;
    volatile LONG      streaming;
    volatile LONG      rst_done;
    volatile uint32_t  active_buf;
    volatile uint32_t  ready_buf;
    volatile uint32_t  hw_frames;
    volatile uint32_t  isr_count;
    volatile uint32_t  rx_irq_last;
    volatile uint32_t  rdi_irq_last;
    uint32_t           csid_ver;
    uint32_t           sensor_wr_ok;
    uint32_t           sensor_wr_err;

    /* v5.1.0.0 closed-loop AE/AWB state (owned by PASSIVE frame worker while streaming) */
    CAM_AE_AWB_STATE   ae_awb;
} CAM_STREAM_HW;

#define CAM_TRACE(hw, ev, a, b, c) do { \
    CAM_STREAM_HW *_h = (hw); \
    if (_h && _h->trace_fn) \
        _h->trace_fn(_h, (ev), (uint32_t)(a), (uint32_t)(b), (uint32_t)(c)); \
} while (0)

/* Shared IRQ context for CSID_LITE0 (GSIV 637) */
static CAM_STREAM_HW *volatile g_CamIrqActiveHw = NULL;
static volatile uint8_t *volatile g_CamIrqCsidVa = NULL;

static __attribute__((unused)) uint32_t cam_cci2_write_reg(volatile uint8_t *cci, uint32_t m, uint8_t addr7,
                                   uint16_t reg, uint16_t val, uint8_t nbytes) {
    (void)nbytes;
    return cam_cci2_write8(cci, m, addr7, reg, (uint8_t)(val & 0xFFU));
}

static uint32_t cam_cci2_write_table(volatile uint8_t *cci, uint32_t m, uint8_t addr7,
                                     const CAM_SENSOR_REG *tbl, uint32_t cnt, uint32_t *ok_cnt) {
    uint32_t first_err = 0U;
    uint32_t consec_err = 0U;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t err = cam_cci2_write8(cci, m, addr7, tbl[i].reg, (uint8_t)tbl[i].val);
        if (err == 0U) {
            if (ok_cnt) (*ok_cnt)++;
            consec_err = 0U;
        } else {
            if (first_err == 0U) first_err = err;
            err = cam_cci2_write8(cci, m, addr7, tbl[i].reg, (uint8_t)tbl[i].val);
            if (err == 0U) {
                if (ok_cnt) (*ok_cnt)++;
                consec_err = 0U;
            } else if (++consec_err >= 8U) {
                /* Hard cap: never grind 100+ x 2 x 50 ms when CCI/sensor is absent */
                break;
            }
        }
        if (tbl[i].reg == 0x0103U && tbl[i].val == 0x01U) cam_sleep_ms(6U);
        else if (tbl[i].delay_ms) cam_sleep_ms(tbl[i].delay_ms);
    }
    return first_err;
}

/* Exact OPD2404 SmartSens SC1320CS/SC820CS exposure + gain encoding */
static void cam_sm8650_apply_ae(volatile uint8_t *cci, uint32_t rear, uint32_t master,
                                uint8_t sid7, uint32_t exp_lines, uint32_t gain_x64) {
    uint8_t exp_hi = 0U, exp_mid = 0U, exp_lo = 0U;
    uint8_t gain_coarse = 0U, gain_fine = 0U;
    cam_ae_encode_exposure(exp_lines, &exp_hi, &exp_mid, &exp_lo);
    cam_ae_encode_gain(gain_x64, &gain_coarse, &gain_fine);
    (void)cam_cci2_write8(cci, master, sid7, 0x3E00U, exp_hi);
    (void)cam_cci2_write8(cci, master, sid7, 0x3E01U, exp_mid);
    (void)cam_cci2_write8(cci, master, sid7, 0x3E02U, exp_lo);
    (void)cam_cci2_write8(cci, master, sid7, rear ? 0x3E09U : 0x3E08U, gain_coarse);
    (void)cam_cci2_write8(cci, master, sid7, 0x3E07U, gain_fine);
}

/* ---- SM8650 CSIPHY v2.2.0 (cam_csiphy_core.c CAM_START_DEV order) ---- */
static void cam_csiphy8650_enable(volatile uint8_t *phy, uint8_t settle_cnt) {
    cam_wr32(phy, 0x1000U, 0x01U); /* reset_enter */
    KeStallExecutionProcessor(5U);
    cam_wr32(phy, 0x1014U, 0xD5U); /* 4 data lanes + clk lane enable */
    cam_wr32(phy, 0x1084U, 0x00U);
    cam_wr32(phy, 0x108CU, 0x00U);
    KeStallExecutionProcessor(2U);
    cam_wr32(phy, 0x101CU, 0x7AU);
    cam_wr32(phy, 0x1018U, 0x01U);

    uint32_t n = (uint32_t)(sizeof(g_CsiphySm8650Regs) / sizeof(g_CsiphySm8650Regs[0]));
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = g_CsiphySm8650Regs[i].val;
        if (g_CsiphySm8650Regs[i].type == 1U) v = settle_cnt;
        else if (g_CsiphySm8650Regs[i].type == 2U) v = 0U;
        cam_wr32(phy, g_CsiphySm8650Regs[i].addr, v);
        if (g_CsiphySm8650Regs[i].delay_us) KeStallExecutionProcessor(g_CsiphySm8650Regs[i].delay_us);
    }
    cam_wr32(phy, 0x1000U, 0x02U); /* release_from_reset_state (2PH D-PHY) */
    KeStallExecutionProcessor(5U);
}

static void cam_csiphy8650_disable(volatile uint8_t *phy) {
    cam_wr32(phy, 0x1014U, 0x00U);
    cam_wr32(phy, 0x1000U, 0x01U);
    KeStallExecutionProcessor(2U);
    cam_wr32(phy, 0x1018U, 0x00U);
}

static void cam_dcache_clean_inv(const void *addr, size_t len) {
    if (!addr || len == 0U) return;
    size_t line = 64U;
#if !defined(_MSC_VER) || defined(__clang__)
    uint64_t ctr = 0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    line = (size_t)4U << ((ctr >> 16) & 15U);
    if (line < 16U || line > 256U) line = 64U;
#endif
    uintptr_t p   = (uintptr_t)addr & ~(uintptr_t)(line - 1U);
    uintptr_t end = (uintptr_t)addr + len;
    for (; p < end; p += line) {
#if defined(_MSC_VER) && !defined(__clang__)
        __dc("civac", (void *)p);
#else
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
#endif
    }
    __dsb(_ARM64_BARRIER_SY);
}

/* Apps SMMU (0x15000000) bypass context bank for CAMSS IFE SID 0x800/0x820 (live.dts iommus <0x52 0x800 0x20>).
 * v5.0.4.0: rewritten to the hardware-PROVEN PadCamera setup (CBAR=0x10000 S1_TRANS_S2_BYPASS,
 * CBA2R.VA64=1, SCTLR=0, TWO exact-match SMRs for 0x800 and 0x820, read-back verification, and
 * fail-CLOSED on any conflicting/unknown SMR instead of trusting whatever Windows left there).
 * Returning FALSE aborts stream start before VFE DMA can ever run with a bad SMMU context. */
static BOOLEAN g_CamSmmuReady = FALSE;
static uint32_t g_CamSmmuCb = 0xFFFFFFFFU;
static uint32_t g_CamSmmuPages = 0U;
static uint32_t g_CamSmmuBank = 0U;
static BOOLEAN cam_smmu_ensure_bypass(CAM_CKPT_FN ckpt) {
    if (g_CamSmmuReady) return TRUE;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_APPS_SMMU;
    const SIZE_T smmuSz = 0x00100000U;
    volatile uint8_t *smmu = (volatile uint8_t *)MmMapIoSpaceEx(pa, smmuSz, PAGE_READWRITE | PAGE_NOCACHE);
    if (!smmu) { cam_ckpt_call(ckpt, "SMMU_ABORT_MAP", 0U, 0U); return FALSE; }

    uint32_t scr0  = cam_rd32(smmu, 0x000U);
    uint32_t scr1  = cam_rd32(smmu, 0x004U);
    uint32_t idr0  = cam_rd32(smmu, 0x020U);
    uint32_t idr1  = cam_rd32(smmu, 0x024U);
    uint32_t idr2  = cam_rd32(smmu, 0x028U);
    cam_ckpt_call(ckpt, "SMMU_IDR", idr0, (idr1 & 0xFFFF0000U) | (idr2 & 0xFFFFU));
    cam_ckpt_call(ckpt, "SMMU_SCR", scr0, scr1);
    if ((scr0 & 1U) != 0U) {
        /* ARM SMMUv2 sCR0.CLIENTPD (bit 0) == 1 means globally bypassed/disabled;
         * bit 0 == 0 means SMMU IS ACTIVE and MUST have SMRs/CB programmed! */
        g_CamSmmuReady = TRUE;
        g_CamSmmuCb = 0xFFFFFFFEU;
        cam_ckpt_call(ckpt, "SMMU_SKIP_DISABLED", scr0, 0U);
        MmUnmapIoSpace((VOID *)smmu, smmuSz);
        return TRUE;
    }
    const unsigned count = (idr0 & 0xFFU) > 128U ? 128U : (idr0 & 0xFFU);
    const unsigned banks = idr1 & 0xFFU;
    const unsigned pages = 1U << (((idr1 >> 28) & 7U) + 1U);
    if (!(idr0 & (1U << 30)) || !(idr2 & (1U << 12)) || (idr1 >> 31) ||
        !count || banks < 2U || banks > 128U || (pages + banks) * 4096U > smmuSz) {
        cam_ckpt_call(ckpt, "SMMU_ABORT_IDR_INVALID", idr0, idr1);
        MmUnmapIoSpace((VOID *)smmu, smmuSz);
        return FALSE;
    }

    BOOLEAN usedBank[128];
    for (unsigned i = 0; i < 128U; i++) usedBank[i] = FALSE;
    for (unsigned i = 0; i < count; i++) {
        const uint32_t smr = cam_rd32(smmu, 0x0800U + 4U * i);
        if (!(smr & 0x80000000U)) continue;
        const uint32_t s2cr = cam_rd32(smmu, 0x0C00U + 4U * i);
        if (((s2cr >> 16) & 3U) == 0U && (s2cr & 0xFFU) < banks) usedBank[s2cr & 0xFFU] = TRUE;
    }

    unsigned bank = banks;
    for (unsigned ub = 0; ub < banks; ub++) {
        if (usedBank[ub]) continue;
        const uint32_t cb = (pages + ub) * 4096U;
        const uint32_t sctlr = cam_rd32(smmu, cb);
        const uint32_t cbar  = cam_rd32(smmu, 0x1000U + 4U * ub);
        const uint32_t cba2r = cam_rd32(smmu, 0x1800U + 4U * ub);
        if (!(sctlr & 1U) && cbar == 0U && cba2r == 0U) { bank = ub; break; }
    }
    if (bank >= banks) {
        cam_ckpt_call(ckpt, "SMMU_ABORT_NO_FREE_CB", banks, count);
        MmUnmapIoSpace((VOID *)smmu, smmuSz);
        return FALSE;
    }

    const uint32_t cbOff = (pages + bank) * 4096U;
    cam_wr32(smmu, cbOff, 0U);
    cam_wr32(smmu, 0x1800U + 4U * bank, 1U);        /* CBA2R.VA64 = 1 */
    cam_wr32(smmu, 0x1000U + 4U * bank, 0x10000U);  /* CBAR.TYPE = S1_TRANS_S2_BYPASS */
    if (cam_rd32(smmu, cbOff) != 0U ||
        cam_rd32(smmu, 0x1800U + 4U * bank) != 1U ||
        cam_rd32(smmu, 0x1000U + 4U * bank) != 0x10000U) {
        cam_ckpt_call(ckpt, "SMMU_ABORT_CB_RB", bank, cam_rd32(smmu, 0x1000U + 4U * bank));
        MmUnmapIoSpace((VOID *)smmu, smmuSz);
        return FALSE;
    }

    static const uint16_t kCamSids[2] = { 0x800U, 0x820U };
    uint32_t sidMask = 0U;
    for (unsigned s = 0; s < 2U; s++) {
        const uint16_t sid = kCamSids[s];
        unsigned freeSlot = count;
        BOOLEAN reused = FALSE, conflict = FALSE;
        for (unsigned i = 0; i < count; i++) {
            const uint32_t smr = cam_rd32(smmu, 0x0800U + 4U * i);
            if (!(smr & 0x80000000U)) {
                if (freeSlot == count) freeSlot = i;
                continue;
            }
            const uint16_t existingId   = (uint16_t)(smr & 0x7FFFU);
            const uint16_t existingMask = (uint16_t)((smr >> 16) & 0x7FFFU);
            if ((existingId & ~existingMask) == (sid & ~existingMask)) {
                const uint32_t s2cr = cam_rd32(smmu, 0x0C00U + 4U * i);
                if ((((s2cr >> 16) & 3U) == 1U) || (s2cr == bank)) reused = TRUE;
                else conflict = TRUE;
                break;
            }
        }
        if (conflict || (!reused && freeSlot >= count)) {
            cam_ckpt_call(ckpt, conflict ? "SMMU_SMR_CONFLICT" : "SMMU_NO_FREE_SMR", sid, conflict ? 1U : 0U);
            continue;
        }
        if (!reused) {
            cam_wr32(smmu, 0x0C00U + 4U * freeSlot, bank);
            if (cam_rd32(smmu, 0x0C00U + 4U * freeSlot) != bank) {
                cam_ckpt_call(ckpt, "SMMU_S2CR_RB_FAIL", sid, freeSlot);
                continue;
            }
            cam_wr32(smmu, 0x0800U + 4U * freeSlot, 0x80000000U | sid);
            if (cam_rd32(smmu, 0x0800U + 4U * freeSlot) != (0x80000000U | sid)) {
                cam_ckpt_call(ckpt, "SMMU_SMR_RB_FAIL", sid, freeSlot);
                continue;
            }
        }
        sidMask |= (1U << s);
    }
    if (sidMask != 3U) {
        cam_ckpt_call(ckpt, "SMMU_ABORT_SID", sidMask, bank);
        MmUnmapIoSpace((VOID *)smmu, smmuSz);
        return FALSE;
    }

    /* Clear stale global/CB fault status exactly like PadCamera before DMA */
    KeMemoryBarrier();
    cam_wr32(smmu, 0x0048U, 0xFFFFFFFFU);           /* GFSR */
    cam_wr32(smmu, 0x0050U, 0xFFFFFFFFU);           /* GFSYNR0 */
    cam_wr32(smmu, 0x0054U, 0xFFFFFFFFU);           /* GFSYNR1 */
    cam_wr32(smmu, cbOff + 0x0058U, 0xFFFFFFFFU);   /* CB FSR */
    KeMemoryBarrier();

    g_CamSmmuCb = bank;
    g_CamSmmuPages = pages;
    g_CamSmmuBank = bank;
    g_CamSmmuReady = TRUE;
    cam_ckpt_call(ckpt, "SMMU_OK", (bank << 8) | sidMask, pages);
    MmUnmapIoSpace((VOID *)smmu, smmuSz);
    return TRUE;
}

/* v5.0.5.0: bounded PASSIVE snapshot of Apps-SMMU global + CB fault registers after
 * START, appended to the persistent stream log (proves whether VFE DMA ever faulted). */
static void cam_smmu_trace_faults(CAM_STREAM_HW *hw) {
    if (!hw || !hw->trace_fn || !g_CamSmmuReady || g_CamSmmuCb == 0xFFFFFFFEU) return;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_APPS_SMMU;
    const SIZE_T smmuSz = 0x00100000U;
    volatile uint8_t *m = (volatile uint8_t *)MmMapIoSpaceEx(pa, smmuSz, PAGE_READWRITE | PAGE_NOCACHE);
    if (!m) return;
    const uint32_t gfsr   = cam_rd32(m, 0x0048U);
    const uint32_t gfsyn1 = cam_rd32(m, 0x0054U);
    uint32_t cbfsr = 0U;
    const uint32_t cbOff = (g_CamSmmuPages + g_CamSmmuBank) * 4096U;
    if (cbOff + 0x005CU <= smmuSz) cbfsr = cam_rd32(m, cbOff + 0x0058U);
    MmUnmapIoSpace((VOID *)m, smmuSz);
    hw->trace_fn(hw, "SMMU_GFSR", gfsr, gfsyn1, cbfsr);
}

#define CAM_SHARED_DMA_BYTES \
    ((((CAM_REAR_RAW_BYTES > CAM_FRONT_RAW_BYTES) ? CAM_REAR_RAW_BYTES : CAM_FRONT_RAW_BYTES) + 4095U) & ~4095U)
static uint8_t      *g_CamSharedDmaVa[2] = { NULL, NULL };
static uint64_t      g_CamSharedDmaPa[2] = { 0ULL, 0ULL };
static uint32_t      g_CamSharedDmaSz    = 0U;
static volatile LONG g_CamSharedDmaOwner = 0;

static BOOLEAN cam_alloc_contig_pair(uint32_t sz, uint8_t *out_va[2], uint64_t out_pa[2]) {
    PHYSICAL_ADDRESS lo, hi, bd;
    lo.QuadPart = 0;
    /* v5.0.5.0: PadCamera binds VFE WM0 DMA to a 36-bit PA (IMAGE_ADDR = pa >> 8 + 8-bit
     * ADDR_CFG). Anything above 64 GiB would be silently truncated and corrupt low RAM. */
    hi.QuadPart = 0x0000000FFFFFC000LL;
    bd.QuadPart = 0;
    out_va[0] = out_va[1] = NULL;
    out_pa[0] = out_pa[1] = 0ULL;
    for (int i = 0; i < 2; i++) {
        PVOID va = MmAllocateContiguousMemorySpecifyCache(sz, lo, hi, bd, MmCached);
        if (!va) {
            if (i == 1 && out_va[0]) {
                MmFreeContiguousMemorySpecifyCache(out_va[0], sz, MmCached);
                out_va[0] = NULL; out_pa[0] = 0ULL;
            }
            return FALSE;
        }
        uint64_t pa = (uint64_t)MmGetPhysicalAddress(va).QuadPart;
        if (!pa || (pa & 0xFFULL) || pa + sz > 0x0000001000000000ULL) {
            MmFreeContiguousMemorySpecifyCache(va, sz, MmCached);
            if (i == 1 && out_va[0]) {
                MmFreeContiguousMemorySpecifyCache(out_va[0], sz, MmCached);
                out_va[0] = NULL; out_pa[0] = 0ULL;
            }
            return FALSE;
        }
        RtlZeroMemory(va, sz);
        cam_dcache_clean_inv(va, sz);
        out_va[i] = (uint8_t *)va;
        out_pa[i] = pa;
    }
    return TRUE;
}

static BOOLEAN cam_stream_prealloc_shared_dma(void) {
    if (g_CamSharedDmaVa[0] && g_CamSharedDmaVa[1]) return TRUE;
    if (cam_alloc_contig_pair(CAM_SHARED_DMA_BYTES, g_CamSharedDmaVa, g_CamSharedDmaPa)) {
        g_CamSharedDmaSz = CAM_SHARED_DMA_BYTES;
        return TRUE;
    }
    return FALSE;
}

static void cam_stream_free_all_dma(CAM_STREAM_HW streams[2]) {
    for (int s = 0; s < 2; s++) {
        if (!streams[s].dma_shared) {
            for (int i = 0; i < 2; i++) {
                if (streams[s].dma_va[i] && streams[s].dma_alloc_sz) {
                    MmFreeContiguousMemorySpecifyCache(streams[s].dma_va[i], streams[s].dma_alloc_sz, MmCached);
                }
            }
        }
        streams[s].dma_va[0] = streams[s].dma_va[1] = NULL;
        streams[s].dma_pa[0] = streams[s].dma_pa[1] = 0ULL;
        streams[s].dma_alloc_sz = 0U;
        streams[s].dma_shared = FALSE;
    }
    InterlockedExchange(&g_CamSharedDmaOwner, 0);
    for (int i = 0; i < 2; i++) {
        if (g_CamSharedDmaVa[i] && g_CamSharedDmaSz) {
            MmFreeContiguousMemorySpecifyCache(g_CamSharedDmaVa[i], g_CamSharedDmaSz, MmCached);
            g_CamSharedDmaVa[i] = NULL;
            g_CamSharedDmaPa[i] = 0ULL;
        }
    }
    g_CamSharedDmaSz = 0U;
}

static BOOLEAN cam_stream_alloc_dma(CAM_STREAM_HW *hw) {
    if (hw->dma_va[0] && hw->dma_va[1]) return TRUE;
    uint32_t sz = (hw->raw_bytes + 4095U) & ~4095U;
    LONG tag = (LONG)(hw->cam_idx + 1U);

    if (g_CamSharedDmaVa[0] && g_CamSharedDmaVa[1] && g_CamSharedDmaSz >= sz) {
        if (InterlockedCompareExchange(&g_CamSharedDmaOwner, tag, 0) == 0) {
            for (int i = 0; i < 2; i++) {
                RtlZeroMemory(g_CamSharedDmaVa[i], sz);
                cam_dcache_clean_inv(g_CamSharedDmaVa[i], sz);
                hw->dma_va[i] = g_CamSharedDmaVa[i];
                hw->dma_pa[i] = g_CamSharedDmaPa[i];
            }
            hw->dma_alloc_sz = g_CamSharedDmaSz;
            hw->dma_shared = TRUE;
            return TRUE;
        }
    }
    if (cam_alloc_contig_pair(sz, hw->dma_va, hw->dma_pa)) {
        hw->dma_alloc_sz = sz;
        hw->dma_shared = FALSE;
        return TRUE;
    }
    if (g_CamSharedDmaVa[0] && g_CamSharedDmaVa[1] && g_CamSharedDmaSz >= sz) {
        for (uint32_t t = 0; t < 25U; t++) {
            cam_sleep_ms(20U);
            if (InterlockedCompareExchange(&g_CamSharedDmaOwner, tag, 0) == 0) {
                for (int i = 0; i < 2; i++) {
                    RtlZeroMemory(g_CamSharedDmaVa[i], sz);
                    cam_dcache_clean_inv(g_CamSharedDmaVa[i], sz);
                    hw->dma_va[i] = g_CamSharedDmaVa[i];
                    hw->dma_pa[i] = g_CamSharedDmaPa[i];
                }
                hw->dma_alloc_sz = g_CamSharedDmaSz;
                hw->dma_shared = TRUE;
                return TRUE;
            }
        }
    }
    return FALSE;
}

static VOID CamPollThread(PVOID Context);
static VOID CamFrameWorkerThread(PVOID Context);
static BOOLEAN cam_quiesce_irq(PVOID context);

/* Abort a partially-started stream cleanly (used after any staged timeout / failed verify). */
static void cam_stream_abort_partial(CAM_STREAM_HW *hw, CAM_CKPT_FN log) {
    if (!hw) return;
    if (hw->vfe_va) cam_wr32(hw->vfe_va, VFE8650_BUS_WM0_CFG, 0U);
    if (hw->csid_va) {
        cam_wr32(hw->csid_va, CSID780_TOP_IRQ_MASK, 0xFFFFFFFFU);
        cam_wr32(hw->csid_va, CSID780_BUF_DONE_IRQ_MASK, 0xFFFFFFFFU);
        cam_wr32(hw->csid_va, CSID780_RX_IRQ_MASK, 0xFFFFFFFFU);
        cam_wr32(hw->csid_va, CSID780_RDI0_IRQ_MASK, 0xFFFFFFFFU);
        cam_wr32(hw->csid_va, CSID780_RDI0_CTRL, 0U);
        cam_wr32(hw->csid_va, CSID780_RDI0_CFG0, 0U);
    }
    if (hw->csiphy_va) cam_csiphy8650_disable(hw->csiphy_va);
    InterlockedExchange(&hw->streaming, 0);
    if (g_CamIrqActiveHw == hw) g_CamIrqActiveHw = NULL;
    g_CamIrqCsidVa = NULL;
    cam_ckpt_call(log, "START_ABORT_CLEAN", hw->cam_idx, 0U);
}

static BOOLEAN cam_stream_hw_start(CAM_STREAM_HW *hw, CAM_CKPT_FN log, CAM_DELIVER_FN deliver_fn) {
    /* v5.0.4.0: streaming is ALWAYS driven by the 1 ms PASSIVE CSID status poll thread.
     * GIC interrupts are intentionally NOT connected (no DIRQL storm / no mask-bit guessing);
     * all hardware poll loops below are capped and every stage is flushed to caihong_cam.log. */
    cam_ckpt_call(log, "ST_START_ENTER", hw ? hw->cam_idx : 0xFFFFU, hw ? hw->raw_bytes : 0U);
    if (!hw || !hw->cci_va || !hw->csiphy_va || !hw->csid_va || !hw->vfe_va) {
        cam_ckpt_call(log, "ST_ABORT_BAD_ARGS", hw ? hw->cam_idx : 0xFFFFU, 0U);
        return FALSE;
    }
    if (InterlockedCompareExchange(&hw->streaming, 1, 0) != 0) return FALSE;
    if (!deliver_fn) {
        cam_ckpt_call(log, "ST_ABORT_NO_DELIVER_FN", hw->cam_idx, 0U);
        InterlockedExchange(&hw->streaming, 0);
        return FALSE;
    }
    hw->deliver_fn = deliver_fn;

    cam_ckpt_call(log, "ST_DMA_ALLOC", hw->cam_idx, 0U);
    if (!cam_stream_alloc_dma(hw)) {
        cam_ckpt_call(log, "ST_ABORT_DMA", hw->cam_idx, 0U);
        InterlockedExchange(&hw->streaming, 0);
        return FALSE;
    }
    cam_ckpt_call(log, "ST_DMA_OK", (uint32_t)(hw->dma_pa[0] >> 32), (uint32_t)hw->dma_pa[0]);

    /* Fail-CLOSED: never let VFE DMA run unless CAMSS SID 0x800/0x820 is proven S1_TRANS_S2_BYPASS */
    cam_ckpt_call(log, "ST_SMMU_SETUP", 0U, 0U);
    if (!cam_smmu_ensure_bypass(log)) {
        cam_ckpt_call(log, "ST_ABORT_SMMU", 0U, 0U);
        InterlockedExchange(&hw->streaming, 0);
        return FALSE;
    }

    hw->active_buf    = 0U;
    hw->ready_buf     = 0U;
    hw->hw_frames     = 0U;
    hw->sensor_wr_ok  = 0U;
    hw->sensor_wr_err = 0U;
    /* v5.1.0.0: initialize closed-loop AE/AWB (same 2400/2000 lines + 4x as v5.0.7.0) */
    cam_ae_awb_init(&hw->ae_awb, (hw->cam_idx == 0U) ? 1 : 0);
    InterlockedExchange(&hw->rst_done, 0);
    hw->log_poll1 = 0U;
    hw->log_rx_irq = 0U;
    hw->log_rdi_done = 0U;
    hw->log_smmu = 0U;
    hw->log_worker_wake = 0U;
    hw->log_dev_enter = 0U;
    hw->log_dev_exit = 0U;
    g_CamIrqCsidVa = hw->csid_va;
    KeMemoryBarrier();
    g_CamIrqActiveHw = hw;

    /* 1. CSIPHY1 (Rear SC1320CS) or CSIPHY4 (Front SC820CS), 4-lane D-PHY v2.2.0 */
    const BOOLEAN rear = (hw->cam_idx == 0U);
    cam_ckpt_call(log, "ST_CSIPHY_ON", hw->csiphy_id, rear ? 0x14U : 0x28U);
    cam_csiphy8650_enable(hw->csiphy_va, rear ? 0x14U : 0x28U);
    cam_ckpt_call(log, "ST_CSIPHY_OK", hw->csiphy_id, 0U);

    /* 2. CSID-lite0 SW reset + RDI0/RX config (exact OPD2404 PadCamera sequence) */
    cam_ckpt_call(log, "ST_CSID_RESET", hw->csid_va ? 1U : 0U, 0U);
    volatile uint8_t *csid = hw->csid_va;
    hw->csid_ver = cam_rd32(csid, CSID780_HW_VERSION);
    cam_wr32(csid, CSID780_RX_CFG0, 0U);
    cam_wr32(csid, CSID780_RX_CFG1, 0U);
    cam_wr32(csid, CSID780_RST_CFG, (1U << 4) | 1U);
    cam_wr32(csid, CSID780_RST_CMD, 2U);
    BOOLEAN rstSeen = FALSE;
    for (uint32_t i = 0; i < 2000U; i++) {
        if (cam_rd32(csid, CSID780_TOP_IRQ_STATUS) & 1U) { rstSeen = TRUE; break; }
        KeStallExecutionProcessor(5U);
    }
    if (!rstSeen) cam_ckpt_call(log, "ST_CSID_RST_TIMEOUT", cam_rd32(csid, CSID780_TOP_IRQ_STATUS), 0U);
    else cam_ckpt_call(log, "ST_CSID_RST_DONE", hw->csid_ver, 0U);
    cam_wr32(csid, CSID780_TOP_IRQ_CLEAR, 0xFFFFFFFFU);
    cam_wr32(csid, CSID780_BUF_DONE_IRQ_CLEAR, 0xFFFFFFFFU);
    cam_wr32(csid, CSID780_RX_IRQ_CLEAR, 0xFFFFFFFFU);
    cam_wr32(csid, CSID780_RDI0_IRQ_CLEAR, 0xFFFFFFFFU);
    cam_wr32(csid, CSID780_IRQ_CMD, 1U);

    /* 3. CSID-lite0 RDI0 path: RAW10 DT=0x2B, VC=0, payload-only decode 0xF
     * (PadCamera order: RDI0 config first, then VFE WM0). */
    cam_ckpt_call(log, "ST_CSID_RDI", 0U, 0U);
    const uint32_t rdi0Cfg0 = (0U << 22) | (0x2BU << 16) | (0xFU << 12) |
                              (1U << 6) | (2U << 8) | (1U << 31);
    cam_wr32(csid, CSID780_RDI0_CFG0, rdi0Cfg0);
    cam_wr32(csid, CSID780_RDI0_CFG1, (1U << 3));
    cam_wr32(csid, CSID780_RDI0_ERR_RECOVERY_CFG0, 0x9U);
    cam_wr32(csid, CSID780_RDI0_FORMAT_MEASURE_CFG0, 0x3U);
    cam_wr32(csid, CSID780_RDI0_CTRL, 1U);

    /* 4. VFE-lite0 clock gating override + interrupt clear + WM0 line-based DMA */
    cam_ckpt_call(log, "ST_VFE_WM", (uint32_t)(hw->dma_pa[0] >> 8), hw->raw_bytes);
    volatile uint8_t *vfe = hw->vfe_va;
    cam_wr32(vfe, VFE8650_CORE_CGC_OVD, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_AHB_CGC_OVD, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_BUS_CGC_OVD, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_TOP_IRQ_CLEAR_0, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_TOP_IRQ_CLEAR_1, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_TOP_IRQ_GLOBAL_CLEAR, 1U);
    /* v5.0.5.0 ROOT CAUSE FIX: Qualcomm CAMSS IRQ_MASK bits are 1 = MASKED (disabled),
     * 0 = UNMASKED (enabled) - proven by PadCamera writing 0xffffffff to every mask.
     * v5.0.4 wrote 0 here, so the first CSI-2 frame asserted CSID/VFE level IRQs to the
     * GIC (SPI 605/606) with no ISR connected -> interrupt storm -> instant SoC black-lock. */
    cam_wr32(vfe, VFE8650_TOP_IRQ_MASK_0, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_BUS_IRQ_CLEAR, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_BUS_IRQ_GLOBAL_CLEAR, 1U);
    cam_wr32(vfe, VFE8650_BUS_IRQ_MASK_0, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_BUS_IRQ_MASK_1, 0xFFFFFFFFU);
    cam_wr32(vfe, VFE8650_BUS_WM0_IMAGE_ADDR, (uint32_t)(hw->dma_pa[0] >> 8));
    cam_wr32(vfe, VFE8650_BUS_WM0_ADDR_CFG,   (uint32_t)(hw->dma_pa[0] & 0xFFU));
    cam_wr32(vfe, VFE8650_BUS_WM0_FRAME_INCR, (uint32_t)(hw->raw_bytes >> 8));
    cam_wr32(vfe, VFE8650_BUS_WM0_IMAGE_CFG_0, (hw->raw_h << 16) | (hw->raw_stride / 16U));
    cam_wr32(vfe, VFE8650_BUS_WM0_IMAGE_CFG_1, 0U);
    cam_wr32(vfe, VFE8650_BUS_WM0_IMAGE_CFG_2, hw->raw_stride);
    cam_wr32(vfe, VFE8650_BUS_WM0_PACKER_CFG, 0U);
    cam_wr32(vfe, VFE8650_BUS_WM0_MMU_PREFETCH, 0U);
    cam_wr32(vfe, VFE8650_BUS_WM0_DEBUG_STATUS_CFG, 11U << 8);
    cam_wr32(vfe, VFE8650_BUS_WM0_CFG, 1U); /* line-based WM enable */
    cam_ckpt_call(log, "ST_VFE_WM_OK", cam_rd32(vfe, VFE8650_BUS_WM0_CFG), 0U);

    /* 5. Latch RUP/AUP + enable CSI2 RX (4-lane D-PHY, phy_sel = csiphy_id + 1) */
    cam_ckpt_call(log, "ST_CSID_RX", hw->csiphy_id, 0U);
    cam_wr32(csid, CSID780_TOP_IRQ_MASK, 0xFFFFFFFFU);
    cam_wr32(csid, CSID780_BUF_DONE_IRQ_MASK, 0xFFFFFFFFU);
    cam_wr32(csid, CSID780_RX_IRQ_MASK, 0xFFFFFFFFU);
    cam_wr32(csid, CSID780_RDI0_IRQ_MASK, 0xFFFFFFFFU);
    cam_wr32(csid, CSID780_RUP_AUP_CMD, 0x00100010U);

    const uint32_t rx_cfg0 = 3U | (0x3210U << 4) | ((hw->csiphy_id + 1U) << 20);
    cam_wr32(csid, CSID780_RX_CFG0, rx_cfg0);
    cam_wr32(csid, CSID780_RX_CFG1, (1U << 6) | (1U << 0));
    cam_wr32(csid, CSID780_RUP_AUP_CMD, 0x00100010U);
    cam_ckpt_call(log, "ST_CSID_RX_OK", cam_rd32(csid, CSID780_RX_CFG0), 0U);

    /* 6. Sensor init + mode + stream-on over CCI0 (Front M0@0x10 / Rear M1@0x36) */
    cam_ckpt_call(log, "ST_CCI_RESET", 0U, 0U);
    uint32_t cci_rst = cam_cci2_reset_init(hw->cci_va, 1U);
    if (cci_rst != 0U) {
        cam_ckpt_call(log, "ST_ABORT_CCI_RST", cci_rst, 0U);
        cam_stream_abort_partial(hw, log);
        return FALSE;
    }
    cam_ckpt_call(log, "ST_CCI_RESET_OK", 0U, 0U);

    uint32_t e3 = 0U;
    if (rear) {
        cam_ckpt_call(log, "ST_SENSOR_INIT_REAR", 0U, 0U);
        hw->sensor_wr_err = cam_cci2_write_table(
            hw->cci_va, SM8650_CAM_REAR_CCI_MASTER, SM8650_CAM_REAR_I2C_ADDR7,
            g_Sc1320csInitRegs, (uint32_t)(sizeof(g_Sc1320csInitRegs) / sizeof(g_Sc1320csInitRegs[0])),
            &hw->sensor_wr_ok);
        cam_ckpt_call(log, "ST_SENSOR_MODE_REAR", hw->sensor_wr_ok, hw->sensor_wr_err);
        uint32_t e2 = cam_cci2_write_table(
            hw->cci_va, SM8650_CAM_REAR_CCI_MASTER, SM8650_CAM_REAR_I2C_ADDR7,
            g_Sc1320csMode1920x1080Regs,
            (uint32_t)(sizeof(g_Sc1320csMode1920x1080Regs) / sizeof(g_Sc1320csMode1920x1080Regs[0])),
            &hw->sensor_wr_ok);
        if (hw->sensor_wr_err == 0U) hw->sensor_wr_err = e2;
        cam_sm8650_apply_ae(hw->cci_va, 1U, SM8650_CAM_REAR_CCI_MASTER,
                            SM8650_CAM_REAR_I2C_ADDR7, hw->ae_awb.exp_lines, hw->ae_awb.gain_x64);
        cam_ckpt_call(log, "ST_SENSOR_STREAM_ON", hw->sensor_wr_ok, hw->sensor_wr_err);
        e3 = cam_cci2_write_table(
            hw->cci_va, SM8650_CAM_REAR_CCI_MASTER, SM8650_CAM_REAR_I2C_ADDR7,
            g_Sc1320csStreamOnRegs,
            (uint32_t)(sizeof(g_Sc1320csStreamOnRegs) / sizeof(g_Sc1320csStreamOnRegs[0])),
            &hw->sensor_wr_ok);
        if (hw->sensor_wr_err == 0U) hw->sensor_wr_err = e3;
    } else {
        cam_ckpt_call(log, "ST_SENSOR_INIT_FRONT", 0U, 0U);
        hw->sensor_wr_err = cam_cci2_write_table(
            hw->cci_va, SM8650_CAM_FRONT_CCI_MASTER, SM8650_CAM_FRONT_I2C_ADDR7,
            g_Sc820csInitRegs, (uint32_t)(sizeof(g_Sc820csInitRegs) / sizeof(g_Sc820csInitRegs[0])),
            &hw->sensor_wr_ok);
        cam_ckpt_call(log, "ST_SENSOR_MODE_FRONT", hw->sensor_wr_ok, hw->sensor_wr_err);
        uint32_t e2 = cam_cci2_write_table(
            hw->cci_va, SM8650_CAM_FRONT_CCI_MASTER, SM8650_CAM_FRONT_I2C_ADDR7,
            g_Sc820csMode3264x2448Regs,
            (uint32_t)(sizeof(g_Sc820csMode3264x2448Regs) / sizeof(g_Sc820csMode3264x2448Regs[0])),
            &hw->sensor_wr_ok);
        if (hw->sensor_wr_err == 0U) hw->sensor_wr_err = e2;
        cam_sm8650_apply_ae(hw->cci_va, 0U, SM8650_CAM_FRONT_CCI_MASTER,
                            SM8650_CAM_FRONT_I2C_ADDR7, hw->ae_awb.exp_lines, hw->ae_awb.gain_x64);
        cam_ckpt_call(log, "ST_SENSOR_STREAM_ON", hw->sensor_wr_ok, hw->sensor_wr_err);
        e3 = cam_cci2_write_table(
            hw->cci_va, SM8650_CAM_FRONT_CCI_MASTER, SM8650_CAM_FRONT_I2C_ADDR7,
            g_Sc820csStreamOnRegs,
            (uint32_t)(sizeof(g_Sc820csStreamOnRegs) / sizeof(g_Sc820csStreamOnRegs[0])),
            &hw->sensor_wr_ok);
        if (hw->sensor_wr_err == 0U) hw->sensor_wr_err = e3;
    }
    cam_ckpt_call(log, "ST_SENSOR_DONE", hw->sensor_wr_ok, hw->sensor_wr_err);
    if (e3 != 0U) {
        cam_ckpt_call(log, "ST_ABORT_SENSOR_STREAMON", e3, hw->sensor_wr_ok);
        cam_stream_abort_partial(hw, log);
        return FALSE;
    }

    /* 7. PASSIVE frame worker: copy + debayer at PASSIVE, never in KS Process/DPC.
     * Events are initialized and worker started BEFORE the poll thread so no DPC/Process
     * can ever touch an uninitialized KEVENT. */
    /* v5.0.7.0: SynchronizationEvent auto-clears on each wait (no KeClearEvent import
     * needed in the minimal WDK), so the worker sleeps between frames instead of spinning. */
    KeInitializeEvent(&hw->frame_evt, SynchronizationEvent, FALSE);
    KeInitializeEvent(&hw->worker_stop_evt, NotificationEvent, FALSE);
    KeInitializeEvent(&hw->poll_stop_evt, NotificationEvent, FALSE);
    cam_ckpt_call(log, "ST_WORKER_START", 0U, 0U);
    {
        HANDLE hWorker = NULL;
        InterlockedExchange(&hw->worker_alive, 1);
        if (!NT_SUCCESS(PsCreateSystemThread(&hWorker, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                             CamFrameWorkerThread, hw))) {
            InterlockedExchange(&hw->worker_alive, 0);
            cam_ckpt_call(log, "ST_ABORT_WORKER_THREAD", 0U, 0U);
            cam_stream_abort_partial(hw, log);
            return FALSE;
        }
        ZwClose(hWorker);
    }

    /* 8. PASSIVE 1 ms CSID status poll thread (GIC IRQ intentionally disabled: irq_obj==NULL) */
    InterlockedExchange(&hw->poll_mode, 0);
    cam_ckpt_call(log, "ST_POLL_START", 0U, 0U);
    {
        HANDLE hPoll = NULL;
        InterlockedExchange(&hw->poll_thread_alive, 1);
        if (!NT_SUCCESS(PsCreateSystemThread(&hPoll, THREAD_ALL_ACCESS, NULL, NULL, NULL,
                                             CamPollThread, hw))) {
            InterlockedExchange(&hw->poll_thread_alive, 0);
            cam_ckpt_call(log, "ST_ABORT_POLL_THREAD", 0U, 0U);
            InterlockedExchange(&hw->streaming, 0);
            KeSetEvent(&hw->worker_stop_evt, IO_NO_INCREMENT, FALSE);
            KeSetEvent(&hw->frame_evt, IO_NO_INCREMENT, FALSE);
            for (uint32_t i = 0; i < 1000U &&
                 InterlockedCompareExchange(&hw->worker_alive, 0, 0) != 0; i++) {
                cam_sleep_ms(1U);
            }
            cam_stream_abort_partial(hw, log);
            return FALSE;
        }
        ZwClose(hPoll);
        InterlockedExchange(&hw->poll_mode, 1);
    }
    cam_ckpt_call(log, "ST_START_OK", hw->sensor_wr_ok, hw->sensor_wr_err);
    return TRUE;
}

/* Quiesce CSID/VFE IRQ sources at PASSIVE (polling only; no interrupt lock involved). */
static BOOLEAN cam_quiesce_irq(PVOID context) {
    CAM_STREAM_HW *hw = (CAM_STREAM_HW *)context;
    if (!hw) return FALSE;
    volatile uint8_t *csid = hw->csid_va;
    if (csid) {
        cam_wr32(csid, CSID780_BUF_DONE_IRQ_MASK, 0xFFFFFFFFU);
        cam_wr32(csid, CSID780_RDI0_IRQ_MASK, 0xFFFFFFFFU);
        cam_wr32(csid, CSID780_RX_IRQ_MASK, 0xFFFFFFFFU);
        cam_wr32(csid, CSID780_TOP_IRQ_MASK, 0xFFFFFFFFU);
        cam_wr32(csid, CSID780_BUF_DONE_IRQ_CLEAR, cam_rd32(csid, CSID780_BUF_DONE_IRQ_STATUS));
        cam_wr32(csid, CSID780_RDI0_IRQ_CLEAR, cam_rd32(csid, CSID780_RDI0_IRQ_STATUS));
        cam_wr32(csid, CSID780_RX_IRQ_CLEAR, cam_rd32(csid, CSID780_RX_IRQ_STATUS));
        cam_wr32(csid, CSID780_TOP_IRQ_CLEAR, cam_rd32(csid, CSID780_TOP_IRQ_STATUS));
        cam_wr32(csid, CSID780_IRQ_CMD, 1U);
        (void)cam_rd32(csid, CSID780_TOP_IRQ_MASK);
    }
    if (hw->vfe_va) {
        cam_wr32(hw->vfe_va, VFE8650_TOP_IRQ_MASK_0, 0xFFFFFFFFU);
        cam_wr32(hw->vfe_va, VFE8650_BUS_IRQ_MASK_0, 0xFFFFFFFFU);
        cam_wr32(hw->vfe_va, VFE8650_BUS_IRQ_MASK_1, 0xFFFFFFFFU);
        cam_wr32(hw->vfe_va, VFE8650_BUS_IRQ_CLEAR, 0xFFFFFFFFU);
        cam_wr32(hw->vfe_va, VFE8650_BUS_IRQ_GLOBAL_CLEAR, 1U);
    }
    InterlockedExchange(&hw->streaming, 0);
    if (g_CamIrqActiveHw == hw) g_CamIrqActiveHw = NULL;
    return TRUE;
}

static void cam_stream_hw_stop(CAM_STREAM_HW *hw, CAM_CKPT_FN log) {
    if (!hw || !hw->streaming) return;
    cam_ckpt_call(log, "STOP_ENTER", hw->cam_idx, hw->hw_frames);
    const BOOLEAN rear = (hw->cam_idx == 0U);
    if (hw->cci_va) {
        if (rear) {
            (void)cam_cci2_write_table(hw->cci_va, SM8650_CAM_REAR_CCI_MASTER, SM8650_CAM_REAR_I2C_ADDR7,
                                       g_Sc1320csStreamOffRegs,
                                       (uint32_t)(sizeof(g_Sc1320csStreamOffRegs) / sizeof(g_Sc1320csStreamOffRegs[0])),
                                       NULL);
        } else {
            (void)cam_cci2_write_table(hw->cci_va, SM8650_CAM_FRONT_CCI_MASTER, SM8650_CAM_FRONT_I2C_ADDR7,
                                       g_Sc820csStreamOffRegs,
                                       (uint32_t)(sizeof(g_Sc820csStreamOffRegs) / sizeof(g_Sc820csStreamOffRegs[0])),
                                       NULL);
        }
    }
    if (hw->vfe_va) cam_wr32(hw->vfe_va, VFE8650_BUS_WM0_CFG, 0U);

    /* Stop poll + PASSIVE worker threads FIRST (each bounded, no interrupt lock). */
    cam_ckpt_call(log, "STOP_THREADS", hw->poll_thread_alive, hw->worker_alive);
    InterlockedExchange(&hw->streaming, 0);
    KeSetEvent(&hw->poll_stop_evt, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&hw->worker_stop_evt, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&hw->frame_evt, IO_NO_INCREMENT, FALSE);
    for (uint32_t i = 0; i < 500U &&
         InterlockedCompareExchange(&hw->poll_thread_alive, 0, 0) != 0; i++) {
        cam_sleep_ms(1U);
    }
    for (uint32_t i = 0; i < 2000U &&
         InterlockedCompareExchange(&hw->worker_alive, 0, 0) != 0; i++) {
        cam_sleep_ms(1U);
    }
    cam_ckpt_call(log, "STOP_THREADS_DONE", hw->poll_thread_alive, hw->worker_alive);
    cam_quiesce_irq(hw);
    InterlockedExchange(&hw->poll_mode, 0);
    cam_ckpt_call(log, "STOP_RUNDOWN", 0U, 0U);
    ExWaitForRundownProtectionRelease(&hw->readers);
    if (hw->csid_va) {
        cam_wr32(hw->csid_va, CSID780_RDI0_CTRL, 0U);
        cam_wr32(hw->csid_va, CSID780_RDI0_CFG0, 0U);
    }
    if (hw->csiphy_va) cam_csiphy8650_disable(hw->csiphy_va);
    if (hw->dma_shared) {
        KeStallExecutionProcessor(200U);
        hw->dma_va[0] = hw->dma_va[1] = NULL;
        hw->dma_pa[0] = hw->dma_pa[1] = 0ULL;
        hw->dma_alloc_sz = 0U;
        hw->dma_shared = FALSE;
        InterlockedExchange(&g_CamSharedDmaOwner, 0);
    }
    ExReInitializeRundownProtection(&hw->readers);
    cam_ckpt_call(log, "STOP_DONE", 0U, 0U);
}

/* Core CSID/VFE frame servicing shared by the GIC ISR and the ROOT-mode polling thread. */
static BOOLEAN cam_csid_service(CAM_STREAM_HW *hw) {
    if (!hw || !hw->csid_va) return FALSE;
    volatile uint8_t *csid = hw->csid_va;
    uint32_t top = cam_rd32(csid, CSID780_TOP_IRQ_STATUS);
    if (top) cam_wr32(csid, CSID780_TOP_IRQ_CLEAR, top);

    uint32_t rx = cam_rd32(csid, CSID780_RX_IRQ_STATUS);
    if (rx) { cam_wr32(csid, CSID780_RX_IRQ_CLEAR, rx); hw->rx_irq_last = rx; }

    uint32_t bd = cam_rd32(csid, CSID780_BUF_DONE_IRQ_STATUS);
    if (bd) cam_wr32(csid, CSID780_BUF_DONE_IRQ_CLEAR, bd);

    uint32_t rdi = cam_rd32(csid, CSID780_RDI0_IRQ_STATUS);
    if (rdi) { cam_wr32(csid, CSID780_RDI0_IRQ_CLEAR, rdi); hw->rdi_irq_last = rdi; }

    uint32_t bus = 0U;
    if (hw->vfe_va) {
        bus = cam_rd32(hw->vfe_va, VFE8650_BUS_IRQ_STATUS);
        if (bus) {
            cam_wr32(hw->vfe_va, VFE8650_BUS_IRQ_CLEAR, bus);
            cam_wr32(hw->vfe_va, VFE8650_BUS_IRQ_GLOBAL_CLEAR, 1U);
        }
    }

    if ((top | rx | bd | rdi | bus) == 0U) return FALSE;
    if (top | rx | bd | rdi) cam_wr32(csid, CSID780_IRQ_CMD, 1U);
    hw->isr_count++;

    if (rx && !hw->log_rx_irq) {
        hw->log_rx_irq = 1U;
        CAM_TRACE(hw, "RX_IRQ", rx, top, rdi);
        if (!hw->log_smmu) {
            hw->log_smmu = 1U;
            cam_smmu_trace_faults(hw);
        }
    }

    if (top & 1U) InterlockedExchange(&hw->rst_done, 1);

    /* Frame completion: CSID BUF_DONE RDI0 (bit1) or VFE WM0 comp_grp_1 (bit1).
     * Do NOT trigger on RDI0 EOF alone: in fast ISR mode EOF and BUF_DONE are separate
     * status writes for the same frame and could otherwise double-swap a DMA slot. */
    const BOOLEAN eof = (bd & CSID780_LITE_BUF_DONE_RDI0) || (bus & 0x02U);
    if (eof && hw->streaming && hw->vfe_va) {
        if (!hw->log_rdi_done) {
            hw->log_rdi_done = 1U;
            CAM_TRACE(hw, "RDI_DONE", bd, rdi, bus);
        }
        uint32_t done_idx = hw->active_buf & 1U;
        uint32_t next_idx = done_idx ^ 1U;
        hw->ready_buf  = done_idx;
        hw->active_buf = next_idx;
        if (hw->dma_pa[next_idx]) {
            cam_wr32(hw->vfe_va, VFE8650_BUS_WM0_IMAGE_ADDR, (uint32_t)(hw->dma_pa[next_idx] >> 8));
            cam_wr32(hw->vfe_va, VFE8650_BUS_WM0_ADDR_CFG,   (uint32_t)(hw->dma_pa[next_idx] & 0xFFU));
            cam_wr32(csid, CSID780_RUP_AUP_CMD, 0x00100010U);
        }
        KeMemoryBarrier();
        hw->hw_frames++;
        KeInsertQueueDpc(&hw->frame_dpc, NULL, NULL);
    } else if ((rdi & 0x10U) && hw->streaming && hw->vfe_va) {
        /* SOF arrived without prior EOF: re-arm the current write slot. */
        uint32_t cur_idx = hw->active_buf & 1U;
        if (hw->dma_pa[cur_idx]) {
            cam_wr32(hw->vfe_va, VFE8650_BUS_WM0_IMAGE_ADDR, (uint32_t)(hw->dma_pa[cur_idx] >> 8));
            cam_wr32(hw->vfe_va, VFE8650_BUS_WM0_ADDR_CFG,   (uint32_t)(hw->dma_pa[cur_idx] & 0xFFU));
            cam_wr32(csid, CSID780_RUP_AUP_CMD, 0x00100010U);
        }
    }
    return TRUE;
}

/* Shared CSID_LITE0 ISR (ServiceContext == NULL, uses g_CamIrqActiveHw) */
static BOOLEAN CamCsidLiteIsr(PKINTERRUPT Interrupt, PVOID ServiceContext) {
    UNREFERENCED_PARAMETER(Interrupt);
    UNREFERENCED_PARAMETER(ServiceContext);

    CAM_STREAM_HW *hw = g_CamIrqActiveHw;
    if (!hw || !hw->csid_va || !hw->streaming) {
        volatile uint8_t *csid = g_CamIrqCsidVa;
        if (csid) {
            cam_wr32(csid, CSID780_BUF_DONE_IRQ_CLEAR, cam_rd32(csid, CSID780_BUF_DONE_IRQ_STATUS));
            cam_wr32(csid, CSID780_RDI0_IRQ_CLEAR, cam_rd32(csid, CSID780_RDI0_IRQ_STATUS));
            cam_wr32(csid, CSID780_RX_IRQ_CLEAR, cam_rd32(csid, CSID780_RX_IRQ_STATUS));
            cam_wr32(csid, CSID780_TOP_IRQ_CLEAR, cam_rd32(csid, CSID780_TOP_IRQ_STATUS));
            cam_wr32(csid, CSID780_IRQ_CMD, 1U);
            return TRUE;
        }
        return FALSE;
    }
    return cam_csid_service(hw);
}

/* PASSIVE frame delivery worker: performs the 1.3 MB snapshot copy + RAW10->NV12 debayer +
 * KS stream-pointer advance at PASSIVE_LEVEL so a slow frame can NEVER starve the system at
 * DISPATCH_LEVEL inside KSPIN_DISPATCH.Process / DPC. */
static VOID CamFrameWorkerThread(PVOID Context) {
    CAM_STREAM_HW *hw = (CAM_STREAM_HW *)Context;
    while (InterlockedCompareExchange(&hw->streaming, 0, 0) != 0) {
        LARGE_INTEGER to;
        to.QuadPart = -10000LL * 10; /* 10 ms bounded wait */
        (void)KeWaitForSingleObject(&hw->frame_evt, Executive, KernelMode, FALSE, &to);
        /* v5.0.7.0: frame_evt is a SynchronizationEvent -> auto-cleared by the wait above;
         * previously a NotificationEvent that was never cleared left this worker spinning
         * at 100% PASSIVE CPU after the first frame, starving the system/network. */
        if (InterlockedCompareExchange(&hw->streaming, 0, 0) == 0) break;
        if (!hw->log_worker_wake) {
            hw->log_worker_wake = 1U;
            CAM_TRACE(hw, "WORKER_WAKE", hw->hw_frames, 0U, 0U);
        }
        PKSPIN pin = (PKSPIN)InterlockedCompareExchangePointer(&hw->active_pin, NULL, NULL);
        if (!pin || !hw->deliver_fn) continue;
        if (ExAcquireRundownProtection(&hw->readers)) {
            BOOLEAN delivered = FALSE;
            if (InterlockedCompareExchange(&hw->streaming, 0, 0) != 0) {
                delivered = hw->deliver_fn(pin);
            }
            ExReleaseRundownProtection(&hw->readers);
            /* v5.0.5.0: never call KS APIs from this PASSIVE system thread; kick the
             * DISPATCH_LEVEL DPC which invokes KsPinAttemptProcessing in the normal DPC path. */
            if (delivered && InterlockedCompareExchange(&hw->streaming, 0, 0) != 0) {
                KeInsertQueueDpc(&hw->frame_dpc, NULL, NULL);
            }
        }
    }
    InterlockedExchange(&hw->worker_alive, 0);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Streaming frame service: 1 ms PASSIVE CSID status polling (GSIV 637 GIC IRQ intentionally not
 * connected: avoids DIRQL storms / spinlock deadlocks on SM8650 Windows). */
static VOID CamPollThread(PVOID Context) {
    CAM_STREAM_HW *hw = (CAM_STREAM_HW *)Context;
    if (!hw->log_poll1) {
        hw->log_poll1 = 1U;
        CAM_TRACE(hw, "POLL_1ST", (uint32_t)hw->streaming, hw->csid_ver, 0U);
    }
    while (InterlockedCompareExchange(&hw->streaming, 0, 0) != 0) {
        if (hw->streaming && hw->csid_va) {
            (void)cam_csid_service(hw);
        }
        LARGE_INTEGER to;
        to.QuadPart = -20000LL; /* 2 ms, matches hardware-proven PadCamera IOSleep(2) */
        (void)KeWaitForSingleObject(&hw->poll_stop_evt, Executive, KernelMode, FALSE, &to);
    }
    InterlockedExchange(&hw->poll_thread_alive, 0);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

#endif /* CAMSS_STREAM_SM8650_H */