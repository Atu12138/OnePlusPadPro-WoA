/*
 * hw.c - Xiaomi Pad 6S Pro (sheng / SM8550) Adreno 750 Hardware Engine
 *
 * Ports the live-verified SM8550 Stage 2/5B/6A/6B/6C bring-up from adreno740probe.c v1.0.0.7
 * plus dynamic 3-level 4 KiB SMMU CB0 page tables, reusable GPU VA allocator, Ring0 IB1
 * submission, fence completion, hang diagnostics, and clean StopDevice teardown.
 */
#include "adreno740.h"
#include "a740_llcc.h"

/* Physical MMIO & carveout bases */
#define PA_GCC            0x00100000ULL
#define SZ_GCC            0x001F5000UL
#define PA_KGSL           0x03D00000ULL
#define SZ_KGSL           0x00040000UL
#define PA_RSCC           0x03D50000ULL
#define SZ_RSCC           0x00010000UL
#define PA_GMU_CORE       0x03D68000ULL /* SM8650 GMU_CX_BASE (OPD2404 / PadA750) */
#define SZ_GMU_CORE       0x00028000UL
#define PA_GPUCC          0x03D90000ULL
#define SZ_GPUCC          0x00009800UL
#define PA_CX_MISC        0x03D9E000ULL
#define SZ_CX_MISC        0x00002000UL
#define PA_KGSL_SMMU      0x03DA0000ULL
#define SZ_KGSL_SMMU      0x00040000UL
#define PA_GPU_QTB        0x03DE8000ULL
#define SZ_GPU_QTB        0x00001000UL
#define PA_GMU_PDC        0x0B280000ULL
#define SZ_GMU_PDC        0x00010000UL
#define PA_APPS_RSC_DRV2  0x17A20000ULL
#define SZ_APPS_RSC_DRV2  0x00002000UL
#define PA_CMD_DB         0x81C60000ULL
#define SZ_CMD_DB         0x00020000UL
#define PA_ZAP_REGION     0x9B09A000ULL /* SM8650 A750 stock ZAP reservation (OPD2404) */
#define SZ_ZAP_REGION     0x00002000UL
#define ZAP_LOAD_BASE     0x00001000ULL /* gen70900_zap.mbn PT_LOAD p_paddr=0x1000 -> PA_ZAP_REGION+0 */
#define ZAP_RELOCATED_BYTES 0x00001000ULL /* (p_vaddr+p_memsz aligned) - p_vaddr from stock ELF */
#define PA_TSENS2         0x0C22A000ULL /* SM8650 TSENS2 TM (SM8550 was 0x0C273000) */
#define SZ_TSENS2         0x00001000UL
#define PA_GICD           0x17100000ULL /* SM8550 GIC-600 Distributor (read-only telemetry) */
#define SZ_GICD           0x00008000UL  /* Covers GICD_CTLR..GICD_IROUTER[1019] (0x6000..0x7FD8) */
#define A740_GIC_INTID_GPU  0x14Cu      /* SM8650 GIC_SPI 300 -> INTID 332 (KGSL 0x12C) */
#define A740_GIC_INTID_MDSS 0x073u      /* GIC_SPI 83  -> INTID 115 */

/* Qualcomm Adreno SMMU-500 hardware PRR (Partially Resident Resource) registers
 * Verified against mainline Linux drivers/iommu/arm/arm-smmu/arm-smmu.h + arm-smmu-qcom.c */
#define ARM_SMMU_GFX_PRR_CFG_LADDR 0x6008U
#define ARM_SMMU_GFX_PRR_CFG_UADDR 0x600CU
#define ARM_SMMU_CB_ACTLR_PRR      (1u << 5)

/* GCC / GPUCC / GMU / RSCC / PDC / KGSL register offsets */
#define GCC_GPLL0_MODE             0x00000U /* LUCID_OLE MODE; bit31=PLL_LOCK_DET */
#define GCC_GPLL0_OPMODE           0x00004U
#define GCC_GPLL0_L_VAL            0x00010U
#define GCC_GPLL0_ALPHA_VAL        0x00014U
#define GCC_GPLL0_USER_CTL         0x00018U /* bit25=ENABLE_VOTE_RUN(FSM) */
#define GCC_APCS_CLK_BR_ENA_VOTE   0x52000U /* bit15=gpu_gpll0_clk_src, bit16=div */
#define GCC_APCS_GPLL_ENA_VOTE     0x52020U /* SM8650 gcc_gpll0 vote BIT(0); SM8550 was 0x52018 */
#define GCC_GPU_BCR                0x71000U
#define GCC_GPU_CFG_AHB_CBCR       0x71004U
#define GCC_GPU_MEMNOC_GFX_CBCR    0x71010U
#define GCC_GPU_SNOC_DVM_GFX_CBCR  0x71018U
#define GCC_DDRSS_GPU_AXI_CBCR     0x71154U

#define GPUCC_PLL0_BASE            0x0000U
#define GPUCC_PLL1_BASE            0x1000U
#define PLL_OFF_MODE               0x00U
#define PLL_OFF_OPMODE             0x04U
#define PLL_OFF_L_VAL              0x10U
#define PLL_OFF_ALPHA_VAL          0x14U
#define PLL_OFF_USER_CTL           0x18U
#define PLL_OFF_USER_CTL_U         0x1CU
#define PLL_OFF_CONFIG_CTL         0x20U
#define PLL_OFF_CONFIG_CTL_U       0x24U
#define PLL_OFF_CONFIG_CTL_U1      0x28U
#define PLL_OFF_TEST_CTL_U         0x30U
#define PLL_OFF_TEST_CTL_U1        0x34U
#define PLL_OFF_TEST_CTL_U2        0x38U

#define GPUCC_HLOS1_VOTE_SMMU_CBCR 0x7000U
#define GPUCC_XO_BCR               0x9000U
#define GPUCC_CXO_AON_CBCR         0x9004U
#define GPUCC_DEMET_CBCR           0x900CU
#define GPUCC_GX_BCR               0x9058U
#define GPUCC_GX_GDSCR             0x905CU
#define GPUCC_GX_CFG_GDSCR         0x9060U
#define GPUCC_CX_BCR               0x9104U
#define GPUCC_CX_GDSCR             0x9108U
#define GPUCC_AHB_CBCR             0x911CU
#define GPUCC_CRC_AHB_CBCR         0x9120U
#define GPUCC_CX_GMU_CBCR          0x913CU
#define GPUCC_CXO_CBCR             0x9144U
#define GPUCC_HUB_CX_INT_CBCR      0x9148U
#define GPUCC_CX_FF_CBCR           0x914CU
#define GPUCC_MEMNOC_GFX_CBCR      0x9150U
#define GPUCC_GMU_BCR             0x9314U
#define GPUCC_GMU_RCG_CMD          0x9318U
#define GPUCC_FAST_HUB_BCR         0x93E4U
#define GPUCC_HUB_AON_CBCR         0x93E8U
#define GPUCC_HUB_RCG_CMD          0x93ECU
#define GPUCC_FF_RCG_CMD           0x9474U
#define GPUCC_CX_GDSC_HW_CTRL      0x9168U

#define GMU_ITCM_OFF               0x05000U
#define GMU_DTCM_OFF               0x09000U
#define GMU_DTCM_VERSION_OFF       0x0CFF0U /* HFI 2.6.1 runtime @ DTCM+0xffc */
#define GMU_DTCM_MASK_OFF          0x0CFE0U /* mask @ DTCM+0xff8 */
#define GMU_ICACHE_CONFIG          0x15000U
#define GMU_DCACHE_CONFIG          0x15004U
#define GMU_SYS_BUS_CONFIG         0x1503CU
#define GMU_CM3_SYSRESET           0x16000U
#define GMU_CM3_BOOT_CONFIG        0x16004U
#define GMU_CM3_FW_BUSY            0x16068U
#define GMU_CM3_FW_INIT_RESULT     0x16070U
#define GMU_CM3_CFG                0x160B4U
#define GMU_ALWAYS_ON_CNT_L        0x16220U
#define GMU_ALWAYS_ON_CNT_H        0x16224U
#define GMU_GFX_PWR_CLK_STATUS     0x16340U
#define GMU_FAL_INTF               0x163C0U /* REG_GPU_GMU_CX_GMU_CX_FAL_INTF (0x1f8f0*4-0x68000) */
#define GMU_FALNEXT_INTF           0x163C4U /* REG_GPU_GMU_CX_GMU_CX_FALNEXT_INTF (0x1f8f1*4-0x68000) */
#define GMU_HFI_CTRL_STATUS        0x16600U
#define GMU_HFI_QTBL_INFO          0x16610U
#define GMU_HFI_QTBL_ADDR          0x16614U
#define GMU_HFI_INIT               0x16618U
#define GMU_G2H_INTR_CLEAR         0x16644U
#define GMU_G2H_INTR_INFO          0x16648U
#define GMU_G2H_INTR_MASK          0x1664CU
#define GMU_H2G_SET                0x16650U
#define GMU_GENERAL_0              0x16714U
#define GMU_GENERAL_7              0x16730U
#define GMU_GENERAL_8              0x16734U
#define GMU_GENERAL_9              0x16738U
#define GMU_GENERAL_10             0x1673CU
#define GMU_AO_HOST_INTR_CLR       0x26C10U
#define GMU_AO_HOST_INTR_STATUS    0x26C14U
#define GMU_GPU_AO_CX_BUSY_STATUS  0x26C30U /* GEN7_GPU_GMU_AO_GPU_CX_BUSY_STATUS (0x23b0c*4-0x68000) */
#define GMU_AO_HOST_INTR_MASK      0x26C18U
#define GMU_AO_AHB_FENCE_CTRL      0x26C40U
#define GMU_AO_AHB_FENCE_RANGE_0   0x26C44U
#define GMU_AO_AHB_FENCE_STATUS    0x26C4CU

#define CX_MISC_TCM_RET_CNTL       0x00E4U
#define RSCC_RSC_STATUS0_DRV0      0x0010U
#define RSCC_SEQ_BUSY_DRV0         0x0404U
#define RSCC_SEQ_MEM_0_DRV0        0x0600U
#define PDC_GPU_ENABLE_PDC         0x4500U
#define PDC_GPU_SEQ_START_ADDR     0x4520U

#define CB0_OFF                    0x20000U
#define CB1_OFF                    0x21000U
#define K_ATTR_PTE_NG              0x0000000000000800ULL /* ARM_LPAE_PTE_nG (ASID-tagged TTBR0 user PTEs) */
#define K_ATTR_SQE_RX              0x0000000000000EC3ULL /* RO+X NC OSH nG=1 */
#define K_ATTR_GPU_RW              0x0060000000000E43ULL /* RW+NX NC OSH nG=1 */
#define K_ATTR_GPU_RO              0x0060000000000EC3ULL /* RO+NX NC OSH nG=1 */
#define K_ATTR_GPU_RW_WB           0x0060000000000F47ULL /* RW+NX WBWA ISH nG=1 (MAIR1=0xFF) */
#define K_ATTR_GPU_RO_WB           0x0060000000000FC7ULL /* RO+NX WBWA ISH nG=1 (MAIR1=0xFF) */
#define K_ATTR_SQE_RX_GLOBAL       (K_ATTR_SQE_RX & ~K_ATTR_PTE_NG) /* TTBR1 global RO+X */
#define K_ATTR_GPU_RW_GLOBAL       (K_ATTR_GPU_RW & ~K_ATTR_PTE_NG) /* TTBR1 global RW+NX */

#define KGSL_RING_DWORDS           8192U
#define KGSL_RING_MASK             (KGSL_RING_DWORDS - 1U)
#define MEMPTRS_RING_DW            16U /* 64-byte stride per ring inside MEMPTRS page */
#define MEMPTRS_OFF_RPTR           0U  /* dword idx (+0x00) */
#define MEMPTRS_OFF_BV_RPTR        2U  /* (+0x08) */
#define MEMPTRS_OFF_FENCE_BR       4U  /* (+0x10) */
#define MEMPTRS_OFF_FENCE_BV       6U  /* (+0x18) */
#define MEMPTRS_OFF_TTBR0_LO       8U  /* (+0x20) [8]=TTBR0_LO [9]=TTBR0_HI [10]=CTX_SEQNO */
#define MEMPTRS_RING(r)            ((r) * MEMPTRS_RING_DW)

/* Hardware globals guarded by g_HwLock (lock order: g_HwLock -> g_DcvsLock -> g_TlbLock) */
static KMUTEX g_HwLock;
static BOOLEAN g_GmuReady = FALSE;
static KMUTEX g_DcvsLock; /* Dedicated GMU HFI DCVS/thermal mutex (mainline msm_gpu_devfreq df->lock) */
static KMUTEX g_TlbLock;
static BOOLEAN g_HwReady = FALSE;
/* Explicit D0/D3 + IRQ power-gating state (v1.2.3.0 power-state ordering audit #2/#6):
 *   g_DeviceD3 = 0 (D0, rails owned) / 1 (D3, OS removed GPU power -> no GPU/SMMU MMIO).
 *   g_SpiGpuHwDisabled = 1 while Hw masked RBBM_INT_0 and disabled GIC SPI 332 (F1/F2/D3).
 *   g_LastBusyCycles / g_LastPeakMc = cached last valid GMU/TSENS values for powered-down reads. */
static volatile LONG g_DeviceD3 = 0;
static volatile LONG g_SpiGpuHwDisabled = 0;
static volatile LONGLONG g_LastBusyCycles = 0;
static volatile LONG g_LastPeakMc = 20000;
/* v1.2.6.0: lock-free submit counter + baseline/log state for submit-rate boost & OPP logs */
static volatile LONG g_DcvsSubmitCount = 0;
static ULONG g_DcvsLastSubmits = 0;
static LONGLONG g_DcvsLastLogQpc = 0;
BOOLEAN g_ForceGmuProbeOnce = FALSE;
static BOOLEAN g_HwWedged = FALSE;
static BOOLEAN g_Cb0Active = FALSE;
static BOOLEAN g_Cb2Active = FALSE;
static BOOLEAN g_OobHeld = FALSE;
/* v1.2.4.0 Runtime IFPC (Inter-Frame Power Collapse) state.
 * STRICTLY gated by registry DWORD EnableRuntimeIfpc (read at HwStart/HwProbeGmu, default 0):
 *   0 = exact v1.2.3.0 behavior (FEATURE_IFPC skipped, OOB_GPU held for lifetime).
 *   1 = Runtime IFPC active only if GMU also accepts FEATURE_IFPC {9,1,0x1680}; OOB_GPU is
 *       released once idle so GMU can power-collapse GX between frames. */
static BOOLEAN g_RuntimeIfpcCfg = FALSE;    /* cached EnableRuntimeIfpc != 0 */
static BOOLEAN g_IfpcNegotiated = FALSE;    /* GMU accepted FEATURE_IFPC on this boot */
static BOOLEAN HwGmuGxIsOn(VOID);           /* v1.2.8.0: defined after global helpers */
static BOOLEAN g_OobReleased = FALSE;       /* TRUE after safe OOB_GPU release under IFPC */
static BOOLEAN g_IfpcHoldActive = FALSE;    /* DCVS load-based keepalive hold token held */
static ULONGLONG g_IfpcIdleUs = 0ULL;       /* idle accumulator before releasing hold (200 ms) */
static ULONG g_IfpcCollapseCount = 0u;      /* observed GMU XOCLK_4 counter increments */
static ULONG g_IfpcLastCollapseCnt = 0u;
static ULONG g_IfpcCollapseLogged = 0u;
static volatile LONG g_IfpcIsrDeferred = 0; /* ISR keepalive wake timeouts (deferred to DPC) */
static volatile LONG g_IfpcFenceErrCleared = 0; /* recoverable GMU AO FENCE_ERR clears */
static volatile LONG g_KeepaliveRef = 0;    /* refcounted GMU_PWR_COL_KEEPALIVE votes */
static BOOLEAN g_ZapLoaded = FALSE;
static BOOLEAN g_CpHalted = FALSE;
static BOOLEAN g_Cb0SafeFree = TRUE;
static BOOLEAN g_SplitPagetables = TRUE;
static volatile LONG g_QueueGeneration;
static ULONG g_ActiveRings = 1u; /* 4 when split TTBR1 + preempt records active, else 1 */
static BOOLEAN g_PreemptSelfTestFailed = FALSE;
static ULONGLONG g_KernVaBase = A740_TTBR1_BASE;
static ULONGLONG g_ActiveTtbr0Pa = 0ULL;
static USHORT g_ActiveAsid = 0u;
static ULONG g_FaultCount = 0;
static volatile LONG g_SuspendCount = 0;
static A740_FAULT_INFO g_LastFaultInfo;
/* The IRQ and CB0 FSR are both write-to-clear. Keep a confirmed translation
 * fault until the rings have been rebuilt, independently of the dump reader. */
static volatile LONG g_TranslationFault;
static struct { ULONGLONG Ttbr0; ULONG Pid, Fence; } g_Submitter[A740_ASID_TABLE_SIZE];
static ULONG g_RingWptr[A740_NR_RINGS];
static BOOLEAN g_RingRestoreWptr[A740_NR_RINGS];
static ULONG g_RingSubmittedFence[A740_NR_RINGS];
static ULONGLONG g_RingTtbr0Pa[A740_NR_RINGS];
static USHORT g_RingAsid[A740_NR_RINGS];
static ULONG g_RingCtxSeqno[A740_NR_RINGS];
static ULONG g_RingLastPreemptGen[A740_NR_RINGS];
#define A740_FENCE_RING_SLOTS 4096u
#define A740_FENCE_RING_MASK  (A740_FENCE_RING_SLOTS - 1u)
/* Publish the tag and ring atomically. A concurrent slot reuse must
 * never pair an old fence with a new ring's completion counter. */
static LONG64 g_FenceRingTab[A740_FENCE_RING_SLOTS];
static volatile ULONG g_CurRing = 0u;
static volatile ULONG g_NextRing = 0u;
static volatile ULONG g_CurRingEntryRptr = 0u;
static volatile ULONG g_CurRingEntryDone = 0u;
static volatile ULONG g_CurRingEntryMinDw = A740_PREEMPT_MIN_DW_SMMU;
static volatile BOOLEAN g_CurRingNeedProgress = FALSE;
static volatile LONG g_PreemptState = A740_PREEMPT_NONE;
static volatile LONGLONG g_PreemptTriggerQpc = 0;
static volatile LONG g_PreemptCount = 0;
static volatile LONG g_PreemptStopFixups = 0;
static volatile LONG g_PreemptBvDeferCount = 0;
static volatile LONG g_PreemptFaults = 0;
static volatile LONG g_ErrIrqCount = 0;
static volatile ULONG g_PendingErrStatus = 0u;
static ULONG g_NextFence = 3;
static volatile LONG g_LastSubmittedFence = 0;

static volatile UCHAR * g_CmdDb = NULL;
static volatile UCHAR * g_Rsc = NULL;
static volatile UCHAR * g_Gcc = NULL;
static volatile UCHAR * g_Gpucc = NULL;
static volatile UCHAR * g_CxMisc = NULL;
static volatile UCHAR * g_Rscc = NULL;
static volatile UCHAR * g_Pdc = NULL;
static volatile UCHAR * g_Smmu = NULL;
static volatile UCHAR * g_Gmu = NULL;
static volatile UCHAR * g_Kgsl = NULL;
static volatile UCHAR * g_Tsens2 = NULL;
static volatile UCHAR * g_Gicd = NULL;
static volatile UCHAR * g_Llcc0 = NULL;
static volatile UCHAR * g_LlccBcast = NULL;
static volatile UCHAR * g_LlccBcastAnd = NULL;
static BOOLEAN          g_LlccGpuActive = FALSE;
static BOOLEAN          g_LlccHtwActive = FALSE;

/* Persistent zero-filled 4 KiB PRR page (< 36-bit PA) for sparse NULL / unbacked tiles */
static PVOID            g_PrrPageVa = NULL;
static ULONGLONG        g_PrrPagePa = 0ULL;
static BOOLEAN          g_PrrHwActive = FALSE;

/* System GPU pools (<64 GB MmNonCached) */
static PVOID             g_GmuPoolVa = NULL;
static ULONGLONG         g_GmuPoolPa = 0;
static volatile ULONG *  g_SysPoolVa = NULL; /* 36 pages: 4x8 rings + memptrs + pwrup + scratch + postamble */
static ULONGLONG         g_SysPoolPa = 0;
static PVOID             g_SqePoolVa = NULL; /* 21 pages */
static ULONGLONG         g_SqePoolPa = 0;
static PVOID             g_AqePoolVa = NULL; /* 9 pages: gen70900_aqe.fw */
static ULONGLONG         g_AqePoolPa = 0;
static BOOLEAN           g_AqeLoaded = FALSE;
static volatile ULONG *  g_RingVa[A740_NR_RINGS];
static volatile ULONG *  g_MemptrsVa = NULL;
static volatile ULONG *  g_PwrupVa = NULL;
static volatile ULONG *  g_PostambleVa = NULL;
static ULONG             g_PostambleLen = 0u;
static volatile ULONG *  g_HfiVa = NULL;
static A740_CP_SMMU_INFO *g_PreemptSmmuVa = NULL;
static ULONGLONG         g_PreemptSmmuPa = 0;
static PMDL              g_PreemptRecMdl[A740_NR_RINGS];
static A740_PREEMPT_RECORD *g_PreemptRecVa[A740_NR_RINGS];
static A740_SCHED_STATE  g_Sched;
static ULONG             g_HfiSeq = 8u;
static BOOLEAN           g_IfpcEnabled = FALSE;
static volatile LONG     g_CurrentFState = 0;
static volatile LONGLONG g_CurrentFreqHz = (LONGLONG)A740_MAX_FREQ_HZ;

/* Power-state MMIO guards (v1.2.3.0 audit #2/#6):
 *   - g_DeviceD3 != 0: device is D3 (OS removed GPU/CX/GX power); no GPU/SMMU MMIO allowed.
 *   - g_Sched.active_fstate != 0: PoFx F1/F2 (F2 permits GX power-collapse); no GPU/SMMU MMIO.
 * HwD0Owned() is used by bring-up/teardown paths that run under g_HwLock while g_HwReady is
 * still FALSE (HwStartLocked / HwStopLockedEx). GpuIoAllowed()/SmmuIoAllowed() additionally
 * require g_HwReady so every runtime ISR/DPC/timer/DCVS/SMMU path is gated on D0 && F0. */
static __inline BOOLEAN HwD0Owned(VOID)
{
    return (InterlockedCompareExchange(&g_DeviceD3, 0, 0) == 0 &&
            g_Sched.active_fstate == 0u) ? TRUE : FALSE;
}

static __inline BOOLEAN GpuIoAllowed(VOID)
{
    return (g_HwReady && HwD0Owned()) ? TRUE : FALSE;
}

static __inline BOOLEAN SmmuIoAllowed(VOID)
{
    return (g_HwReady && g_Smmu != NULL && HwD0Owned()) ? TRUE : FALSE;
}
typedef struct _A740_FENCE_WAITER {
    LIST_ENTRY Link;
    KEVENT     Event;
    ULONG      TargetFence;
} A740_FENCE_WAITER;

static KSPIN_LOCK        g_FenceWaiterLock;
static LIST_ENTRY        g_FenceWaiterList;
static BOOLEAN           g_FenceEventInit = FALSE;
static KEVENT            g_DcvsStopEvent;
static KEVENT            g_DcvsWakeEvent;
static volatile LONG     g_DcvsWakeBoostPending = 0;
static BOOLEAN           g_DcvsStopInit = FALSE;
static PETHREAD          g_DcvsThread = NULL;
static volatile LONG     g_IrqCount = 0;
static volatile LONG     g_IsrEntries = 0;
static volatile LONG     g_FenceIrqCount = 0;
static volatile LONG     g_FenceWaiters = 0;
static volatile LONG     g_FenceIrqArmed = 0;
static volatile LONG     g_FenceIrqArmCount = 0;
static ULONG             g_LastCheckedIrqCount = 0;
static ULONG             g_IrqStuckPendingStreak = 0;
#define A740_IRQ_HEALTH_INTERVAL_MS 500u /* v1.3.1.0: passive-throttled RBBM health check */
static LONGLONG          g_LastIrqHealthQpc = 0;
static volatile ULONG    g_LastRbbmFault = 0;

#define GMU_ICACHE_PAGES   4095u /* IOVA 0x4000..0x01000000 (0xffc000): ICACHE code + .data + BSS */
#define GMU_TABLE_PAGES    13u   /* L1 + 2 L2 + 8 low L3 (16MB) + 2 high L3 */
#define GMU_DATA_PAGES     (GMU_ICACHE_PAGES + 4u + 4u + 4u + 7u) /* icache + dummy + log + hfi + debug */
#define GMU_POOL_PAGES     (GMU_TABLE_PAGES + GMU_DATA_PAGES)
#define GMU_DATA_POOL_OFF  ((SIZE_T)GMU_TABLE_PAGES * PAGE_SIZE)
#define GMU_LOG_POOL_OFF   (GMU_DATA_POOL_OFF + (SIZE_T)(GMU_ICACHE_PAGES + 4u) * PAGE_SIZE)
#define SYS_POOL_PAGES     36u /* 32 (4 rings) + 1 memptrs + 1 pwrup + 1 scratch + 1 postamble */
#define SQE_POOL_PAGES     21u
#define AQE_POOL_PAGES     9u  /* 36 KiB max for 33176-byte gen70900_aqe.fw (4-byte header skipped) */
#define PREEMPT_SMMU_PAGES A740_NR_RINGS
#define PREEMPT_REC_PAGES  (A740_PREEMPT_RECORD_SIZE / PAGE_SIZE) /* 1052 pages (4208 KiB) per ring */

/* Dynamic 3-level 4 KiB page tables for CB0:
 * - TTBR1 (Kernel global SQE/RING/MEMPTRS/PWRUP/SCRATCH/PREEMPT): 1 L1 + 1 L2 + 1 L3 = 12 KiB
 * - TTBR0 (Per-process isolated A740_AS): up to 64 GiB private VA per process, lazily allocated */
#define CB0_L1_SLOTS     64u
#define A740_AS_L1_SLOTS 64u

typedef struct _A740_L2_TABLE {
    volatile ULONGLONG *Va;
    ULONGLONG           Pa;
    volatile ULONGLONG *L3Va[512];
    ULONGLONG           L3Pa[512];
} A740_L2_TABLE;

/* Reusable GPU VA interval allocator */
typedef struct _VA_NODE {
    struct _VA_NODE *Next;
    ULONGLONG        Start;
    ULONGLONG        End;
} VA_NODE;

struct _A740_AS {
    volatile LONG        Refs;
    USHORT               Asid;
    BOOLEAN              OwnsAsid;
    UCHAR                Reserved0;
    ULONG                CtxSeqno;
    volatile ULONG       LastSubmitFence;
    volatile ULONG       LastRingFence[A740_NR_RINGS];
    PVOID                ProcessTag;
    KMUTEX               Lock;
    volatile ULONGLONG  *L1Va;
    ULONGLONG            L1Pa;
    A740_L2_TABLE       *L2[A740_AS_L1_SLOTS];
    VA_NODE             *VaFreeHead;
    ULONGLONG            MappedBytes;
    ULONGLONG            VaEnd;
};

/* Unified 16-bit SMMU CB0 ASID allocator: prefers 16..255 (primary pool) and overflows into 256..1279 */
#define A740_EXT_ASID_BASE  256u
#define A740_EXT_ASID_WORDS 16u /* 1024 extended 16-bit ASIDs (256..1279) */
static A740_ASID_POOL g_HwAsidPool;
static ULONGLONG      g_HwExtAsidBitmap[A740_EXT_ASID_WORDS];
static KSPIN_LOCK     g_HwAsidLock;
static BOOLEAN        g_HwAsidPoolInit = FALSE;
static volatile LONG  g_HwNextCtxSeqno = 0;

/* Kernel TTBR1 global page tables (SQE/RING/MEMPTRS/PWRUP/SCRATCH/PREEMPT at A740_TTBR1_BASE) */
static volatile ULONGLONG *g_Cb0KernL1Va = NULL;
static ULONGLONG           g_Cb0KernL1Pa = 0;
static A740_L2_TABLE      *g_Cb0KernL2 = NULL;

/* Default kernel/fallback TTBR0 address space (ASID 1) */
static A740_AS            *g_DefaultAs = NULL;

/* MMIO & timing helpers */
static __inline VOID DmbSy(VOID) { __dmb(_ARM64_BARRIER_SY); }
static __inline VOID DsbSy(VOID) { __dsb(_ARM64_BARRIER_SY); }

static __inline ULONG R32(volatile UCHAR * base, ULONG off)
{
    DmbSy();
    ULONG v = READ_REGISTER_ULONG((volatile ULONG *)(base + off));
    DmbSy();
    return v;
}

static __inline VOID W32(volatile UCHAR * base, ULONG off, ULONG v)
{
    DmbSy();
    WRITE_REGISTER_ULONG((volatile ULONG *)(base + off), v);
    DmbSy();
}

static __inline ULONGLONG R64(volatile UCHAR * base, ULONG off)
{
    DmbSy();
    ULONGLONG v = READ_REGISTER_ULONG64((volatile ULONG64 *)(base + off));
    DmbSy();
    return v;
}

static __inline VOID W64(volatile UCHAR * base, ULONG off, ULONGLONG v)
{
    DmbSy();
    WRITE_REGISTER_ULONG64((volatile ULONG64 *)(base + off), v);
    DmbSy();
}

static __inline ULONG KgslR32(ULONG dw) { return R32(g_Kgsl, dw * 4u); }
static __inline VOID  KgslW32(ULONG dw, ULONG v) { W32(g_Kgsl, dw * 4u, v); }
static __inline ULONG GmuDwR32Base(volatile UCHAR *gmu, ULONG dw) { return R32(gmu, (dw * 4u - 0x68000u)); }
static __inline ULONG GmuDwR32(ULONG dw) { return GmuDwR32Base(g_Gmu, dw); }
static __inline VOID  GmuDwW32(ULONG dw, ULONG v) { W32(g_Gmu, (dw * 4u - 0x68000u), v); }

/* v1.2.4.0: CP RPTR accessor for Runtime IFPC. With IFPC active, NEVER touch the
 * GX-domain CP_RB_RPTR register; read the CP's DDR shadow at memptrs[ring].rptr
 * (CP_RB_RPTR_ADDR points at MEMPTRS_RING(0)+MEMPTRS_OFF_RPTR). Default OFF keeps
 * the exact v1.2.3.0 KgslR32(0x0806) behavior for the current ring. */
static ULONG HwReadCpRptr(ULONG ring)
{
    if (!g_IfpcEnabled || g_MemptrsVa == NULL || ring >= A740_NR_RINGS) {
        return KgslR32(0x0806u) & KGSL_RING_MASK;
    }
    DmbSy();
    return g_MemptrsVa[MEMPTRS_RING(ring) + MEMPTRS_OFF_RPTR] & KGSL_RING_MASK;
}

/* v1.2.6.2 P0-3: Under Runtime IFPC never touch the GX-domain RBBM_STATUS (0x0210); read the
 * always-on CX-domain alias GMU_GPU_AO_CX_BUSY_STATUS (0x23B0C, bit23 GPUBUSYIGNAHB), matching
 * mainline gen7 hw_isidle() and padReadA750Cp(). Returns bit0-only (0x1) when idle so existing
 * "(status & ~1u) == 0" tests work unchanged; returns 0x2 when busy or unknown (dead GMU). */
static ULONG HwReadRbbmStatusSafe(VOID)
{
    if (g_IfpcEnabled && g_Gmu != NULL && g_OobReleased) {
        ULONG v = GmuDwR32(0x23B0Cu);
        if (v == 0xFFFFFFFFu || (v & (1u << 23)) != 0u) return 0x2u;
        return 0x1u;
    }
    return KgslR32(0x0210u);
}

static VOID SleepMs(ULONG ms)
{
    LARGE_INTEGER li;
    if (ms == 0) return;
    li.QuadPart = -((LONGLONG)ms * 10000LL);
    KeDelayExecutionThread(KernelMode, FALSE, &li);
}

static VOID StallUs(ULONG us)
{
    while (us > 1000u) {
        KeStallExecutionProcessor(1000u);
        us -= 1000u;
    }
    if (us > 0u) {
        KeStallExecutionProcessor(us);
    }
}

static BOOLEAN HwPaOutsideRam(ULONGLONG pa, ULONGLONG len)
{
    PPHYSICAL_MEMORY_RANGE ranges;
    BOOLEAN ok = TRUE;
    ULONG i;
    if (len == 0 || pa + len < pa) return FALSE;
    ranges = MmGetPhysicalMemoryRanges();
    if (ranges == NULL) return FALSE;
    for (i = 0;; i++) {
        LONGLONG base = ranges[i].BaseAddress.QuadPart;
        LONGLONG size = ranges[i].NumberOfBytes.QuadPart;
        if (base == 0 && size == 0) break;
        if (base >= 0 && size > 0 &&
            pa < (ULONGLONG)(base + size) && (ULONGLONG)base < pa + len) {
            ok = FALSE;
            break;
        }
    }
    ExFreePool(ranges);
    return ok;
}

static volatile UCHAR * MapIo(ULONGLONG pa, SIZE_T sz)
{
    PHYSICAL_ADDRESS a;
    a.QuadPart = (LONGLONG)pa;
    return (volatile UCHAR *)MmMapIoSpaceEx(a, sz, PAGE_READWRITE | PAGE_NOCACHE);
}

static VOID UnmapIo(volatile UCHAR **p, SIZE_T sz)
{
    if (*p != NULL) {
        MmUnmapIoSpace((PVOID)*p, sz);
        *p = NULL;
    }
}

static PVOID AllocContig36(SIZE_T bytes, PULONGLONG paOut)
{
    PHYSICAL_ADDRESS lo, hi, bound;
    PVOID va;
    ULONGLONG pa;

    lo.QuadPart = 0;
    hi.QuadPart = A740_SMMU_PA_LIMIT;
    bound.QuadPart = 0;
    va = MmAllocateContiguousMemorySpecifyCache(bytes, lo, hi, bound, MmNonCached);
    if (va == NULL) {
        return NULL;
    }
    pa = (ULONGLONG)MmGetPhysicalAddress(va).QuadPart;
    if ((pa & (PAGE_SIZE - 1)) != 0 || pa + bytes > (1ULL << 36)) {
        MmFreeContiguousMemorySpecifyCache(va, bytes, MmNonCached);
        return NULL;
    }
    RtlZeroMemory(va, bytes);
    *paOut = pa;
    return va;
}

/* Coherent WBWA cached <36-bit page-table allocator for SM8550 SMMU CB0 (TCR=0xB5193519 ISH WBWA).
 * Eliminates uncached DRAM page-table writes during BO map/unmap & VM_BIND; callers issue DmbSy()
 * before publishing PTEs or issuing TLBI. */
static PVOID AllocContig36Cached(SIZE_T bytes, PULONGLONG paOut)
{
    PHYSICAL_ADDRESS lo, hi, bound;
    PVOID va;
    ULONGLONG pa;

    lo.QuadPart = 0;
    hi.QuadPart = A740_SMMU_PA_LIMIT;
    bound.QuadPart = 0;
    va = MmAllocateContiguousMemorySpecifyCache(bytes, lo, hi, bound, MmCached);
    if (va == NULL) {
        return NULL;
    }
    pa = (ULONGLONG)MmGetPhysicalAddress(va).QuadPart;
    if ((pa & (PAGE_SIZE - 1)) != 0 || pa + bytes > (1ULL << 36)) {
        MmFreeContiguousMemorySpecifyCache(va, bytes, MmCached);
        return NULL;
    }
    RtlZeroMemory(va, bytes);
    *paOut = pa;
    return va;
}

static VOID FreeContig36Cached(PVOID va, SIZE_T bytes)
{
    if (va != NULL) {
        MmFreeContiguousMemorySpecifyCache(va, bytes, MmCached);
    }
}

/* PM4 helpers */
static ULONG Pm4Parity(ULONG v)
{
    return (0x9669u >> (0xFu & (v ^ (v >> 4) ^ (v >> 8) ^ (v >> 12) ^
            (v >> 16) ^ (v >> 20) ^ (v >> 24) ^ (v >> 28)))) & 1u;
}

static ULONG Pm4Type4(ULONG reg, ULONG cnt)
{
    return 0x40000000u | (cnt & 0x7Fu) | (Pm4Parity(cnt) << 7) |
           ((reg & 0x3FFFFu) << 8) | (Pm4Parity(reg) << 27);
}

static ULONG Pm4Type7(ULONG op, ULONG cnt)
{
    return 0x70000000u | (cnt & 0x7FFFu) | (Pm4Parity(cnt) << 15) |
           ((op & 0x7Fu) << 16) | (Pm4Parity(op) << 23);
}

/* SCM call with EBUSY/interrupted retry */
static BOOLEAN ScmCall64(ULONGLONG fid, ULONGLONG arginfo,
                         ULONGLONG a0, ULONGLONG a1, ULONGLONG a2, ULONGLONG a3,
                         PULONGLONG r0Out, PULONGLONG r1Out)
{
    ULONGLONG regs[8];
    ULONG busy = 0;

    regs[0] = fid; regs[1] = arginfo; regs[2] = a0; regs[3] = a1;
    regs[4] = a2;  regs[5] = a3;      regs[6] = 0;  regs[7] = 0;
    for (ULONG tries = 0; tries < 10000u; tries++) {
        A740SmcCall(regs);
        if (regs[0] == 1ULL) {
            regs[0] = 1ULL;
            continue;
        }
        if (regs[0] == (ULONGLONG)(LONGLONG)-12 && busy < 20u) {
            busy++;
            SleepMs(30u);
            regs[0] = fid; regs[1] = arginfo; regs[2] = a0; regs[3] = a1;
            regs[4] = a2;  regs[5] = a3;      regs[6] = 0;  regs[7] = 0;
            continue;
        }
        if (r0Out) *r0Out = regs[0];
        if (r1Out) *r1Out = regs[1];
        return TRUE;
    }
    if (r0Out) *r0Out = regs[0];
    if (r1Out) *r1Out = 0;
    return FALSE;
}

/* Firmware file reader */
static BOOLEAN ReadFwPair(PCWSTR p1, PCWSTR p2, PUCHAR buf, ULONG cap, PULONG outLen)
{
    PCWSTR paths[2] = { p1, p2 };
    for (ULONG idx = 0; idx < 2; idx++) {
        UNICODE_STRING u;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        HANDLE hf = NULL;
        ULONG total = 0;
        LARGE_INTEGER off;

        RtlInitUnicodeString(&u, paths[idx]);
        InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (!NT_SUCCESS(ZwCreateFile(&hf, FILE_GENERIC_READ, &oa, &iosb, NULL,
                                     FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
            continue;
        }
        off.QuadPart = 0;
        while (total < cap) {
            NTSTATUS st = ZwReadFile(hf, NULL, NULL, NULL, &iosb,
                                     buf + total, cap - total, &off, NULL);
            if (st == STATUS_END_OF_FILE || iosb.Information == 0) break;
            if (!NT_SUCCESS(st)) {
                total = 0;
                break;
            }
            total += (ULONG)iosb.Information;
            off.QuadPart = (LONGLONG)total;
        }
        ZwClose(hf);
        if (total >= 16u) {
            *outLen = total;
            return TRUE;
        }
    }
    return FALSE;
}

static __inline USHORT Le16(const UCHAR *p) { return (USHORT)(p[0] | ((USHORT)p[1] << 8)); }
static __inline ULONG  Le32(const UCHAR *p)
{
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

/* CMD_DB & RPMh helpers */
#define A750_ARC_MAX_WORDS 256u
typedef struct _CMD_DB_ARC {
    ULONG  Addr;
    USHORT Vlvls[A750_ARC_MAX_WORDS]; /* raw little-endian aux words incl. zero padding */
    ULONG  NumVlvls;                  /* logical non-padded entries for FindArcIdx */
    ULONG  Bytes;                     /* raw aux byte length (capped) */
} CMD_DB_ARC;

static BOOLEAN CmdDbLookupArc(PCSTR name, CMD_DB_ARC *out)
{
    RtlZeroMemory(out, sizeof(*out));
    if (g_CmdDb == NULL || g_CmdDb[4] != 0xDB || g_CmdDb[5] != 0x30 ||
        g_CmdDb[6] != 0x03 || g_CmdDb[7] != 0x0C) {
        return FALSE;
    }
    SIZE_T nlen = strlen(name);
    if (nlen > 8) nlen = 8;
    for (ULONG i = 0; i < 8u; i++) {
        const volatile UCHAR *r = g_CmdDb + 8u + 16u * i;
        USHORT slv = *(const volatile USHORT *)(r + 0);
        USHORT hOff = *(const volatile USHORT *)(r + 2);
        USHORT dOff = *(const volatile USHORT *)(r + 4);
        USHORT cnt = *(const volatile USHORT *)(r + 6);
        if (slv == 0) break;
        if (144u + hOff + 24u * cnt > SZ_CMD_DB) continue;
        const volatile UCHAR *e = g_CmdDb + 144u + hOff;
        for (ULONG j = 0; j < cnt; j++, e += 24u) {
            BOOLEAN m = TRUE;
            for (ULONG k = 0; k < 8u; k++) {
                UCHAR c = (k < nlen) ? (UCHAR)name[k] : 0;
                if (e[k] != c) { m = FALSE; break; }
            }
            if (m) {
                out->Addr = *(const volatile ULONG *)(e + 16);
                USHORT alen = *(const volatile USHORT *)(e + 20);
                USHORT aoff = *(const volatile USHORT *)(e + 22);
                ULONG absOff = 144u + dOff + aoff;
                if (alen >= 2 && absOff + alen <= SZ_CMD_DB) {
                    ULONG max16 = alen >> 1;
                    const volatile USHORT *aux = (const volatile USHORT *)(g_CmdDb + absOff);
                    ULONG copyN = max16 > A750_ARC_MAX_WORDS ? A750_ARC_MAX_WORDS : max16;
                    for (ULONG idx = 0; idx < copyN; idx++) {
                        out->Vlvls[idx] = aux[idx];
                    }
                    out->Bytes = copyN * 2u;
                    for (ULONG idx = 0; idx < copyN; idx++) {
                        if (idx > 0 && out->Vlvls[idx - 1] != 0 && aux[idx] == 0) break;
                        out->NumVlvls = idx + 1;
                    }
                }
                return TRUE;
            }
        }
    }
    return FALSE;
}

typedef struct {
    ULONG  Addr;
    ULONG  Unit;
    USHORT Width;
    UCHAR  Vcd;
} CMD_DB_BCM;

/* Mainline drivers/soc/qcom/cmd-db.c + a6xx_gmu.c struct bcm_db lookup */
static BOOLEAN CmdDbLookupBcm(PCSTR name, CMD_DB_BCM *out)
{
    RtlZeroMemory(out, sizeof(*out));
    if (g_CmdDb == NULL || g_CmdDb[4] != 0xDB || g_CmdDb[5] != 0x30 ||
        g_CmdDb[6] != 0x03 || g_CmdDb[7] != 0x0C) {
        return FALSE;
    }
    SIZE_T nlen = strlen(name);
    if (nlen > 8) nlen = 8;
    for (ULONG i = 0; i < 8u; i++) {
        const volatile UCHAR *r = g_CmdDb + 8u + 16u * i;
        USHORT slv = *(const volatile USHORT *)(r + 0);
        USHORT hOff = *(const volatile USHORT *)(r + 2);
        USHORT dOff = *(const volatile USHORT *)(r + 4);
        USHORT cnt = *(const volatile USHORT *)(r + 6);
        if (slv == 0) break;
        if (144u + hOff + 24u * cnt > SZ_CMD_DB) continue;
        const volatile UCHAR *e = g_CmdDb + 144u + hOff;
        for (ULONG j = 0; j < cnt; j++, e += 24u) {
            BOOLEAN m = TRUE;
            for (ULONG k = 0; k < 8u; k++) {
                UCHAR c = (k < nlen) ? (UCHAR)name[k] : 0;
                if (e[k] != c) { m = FALSE; break; }
            }
            if (m) {
                out->Addr = *(const volatile ULONG *)(e + 16);
                USHORT alen = *(const volatile USHORT *)(e + 20);
                USHORT aoff = *(const volatile USHORT *)(e + 22);
                ULONG absOff = 144u + dOff + aoff;
                if (alen >= 8u && absOff + 8u <= SZ_CMD_DB) {
                    const volatile UCHAR *aux = g_CmdDb + absOff;
                    out->Unit  = *(const volatile ULONG *)(aux + 0);
                    out->Width = *(const volatile USHORT *)(aux + 4);
                    out->Vcd   = *(const volatile UCHAR *)(aux + 6);
                }
                return TRUE;
            }
        }
    }
    return FALSE;
}

static ULONG FindArcIdx(const CMD_DB_ARC *arc, USHORT minVlvl)
{
    for (ULONG i = 0; i < arc->NumVlvls; i++) {
        if (arc->Vlvls[i] >= minVlvl) return i;
    }
    for (LONG i = (LONG)arc->NumVlvls - 1; i >= 0; i--) {
        if (arc->Vlvls[i] != 0) return (ULONG)i;
    }
    return 0;
}

#define RSC_TCS_OFF 0xD00U
static BOOLEAN WaitTcs(ULONG off, ULONG mask, ULONG want, ULONG maxMs)
{
    for (ULONG us = 0; us < 200u; us++) {
        if ((R32(g_Rsc, off) & mask) == want) return TRUE;
        KeStallExecutionProcessor(1u);
    }
    for (ULONG ms = 0; ms < maxMs; ms++) {
        SleepMs(1u);
        if ((R32(g_Rsc, off) & mask) == want) return TRUE;
    }
    return (R32(g_Rsc, off) & mask) == want;
}

/* APPS RSC DRV2 TCS0 proxy vote for CX/MX, byte-for-byte aligned with
 * PadA750RpmhObserve.inc padActivateA750Cx(): slot 0 belongs to the GPU; use
 * proxy voltage level 0x180 from live.dts, program two TCS commands
 * (msgid len8|RESP_REQ|WRITE), trigger AMC slot 0, verify both command
 * status RESP_COMPLETE bits, then clear trigger/AMC and restore slot state. */
static BOOLEAN A750RpmhActivateProxy(VOID)
{
    const ULONG tcs = RSC_TCS_OFF;
    CMD_DB_ARC cx, mx;
    ULONG drvId, cfg, cxIdx, mxIdx, irqEn, waitSave, ctl, cmdEn;
    ULONG cs0, cs1, irqEnd, stEnd;
    BOOLEAN done, ok;

    if (g_Rsc == NULL) return FALSE;
    RtlZeroMemory(&cx, sizeof(cx));
    RtlZeroMemory(&mx, sizeof(mx));
    drvId = R32(g_Rsc, 0x000u);
    cfg   = R32(g_Rsc, 0x00Cu);
    if (drvId != 0x00030200u || cfg != 0x800c8104u) {
        LogPrintSync("hw: stage1 RPMh RSC mismatch drv=%08x cfg=%08x\n", drvId, cfg);
        return FALSE;
    }
    if (!CmdDbLookupArc("cx.lvl", &cx) || cx.Addr == 0u ||
        !CmdDbLookupArc("mx.lvl", &mx) || mx.Addr == 0u) {
        LogPrintSync("hw: stage1 RPMh cmd-db missing cx=%08x mx=%08x\n", cx.Addr, mx.Addr);
        return FALSE;
    }
    cxIdx = FindArcIdx(&cx, 0x180u);
    mxIdx = FindArcIdx(&mx, 0x180u);

    /* Wait slot 0 idle, then clean any stale trigger/AMC/cmd_enable from ABL/old driver. */
    if (!WaitTcs(tcs + 0x28u, 1u, 1u, 20u)) {
        LogPrintSync("hw: stage1 RPMh TCS0 not idle status=%08x irq=%08x ctl=%08x\n",
                     R32(g_Rsc, tcs + 0x28u), R32(g_Rsc, tcs + 0x04u), R32(g_Rsc, tcs + 0x24u));
        return FALSE;
    }
    irqEn    = R32(g_Rsc, tcs + 0x00u);
    waitSave = R32(g_Rsc, tcs + 0x20u);
    ctl      = R32(g_Rsc, tcs + 0x24u);
    cmdEn    = R32(g_Rsc, tcs + 0x2Cu);
    if (ctl != 0u) {
        ULONG c = ctl & ~(1u << 24);
        W32(g_Rsc, tcs + 0x24u, c); (void)R32(g_Rsc, tcs + 0x24u);
        c &= ~(1u << 16);
        W32(g_Rsc, tcs + 0x24u, c); (void)R32(g_Rsc, tcs + 0x24u);
        StallUs(2u);
    }
    if (cmdEn != 0u) W32(g_Rsc, tcs + 0x2Cu, 0u);
    W32(g_Rsc, tcs + 0x20u, 0u);
    W32(g_Rsc, tcs + 0x08u, 1u); /* clear slot 0 irq_status */
    if ((irqEn & 1u) == 0u) {
        W32(g_Rsc, tcs + 0x00u, irqEn | 1u);
        irqEn |= 1u;
    }
    for (ULONG i = 0u; i < 200u; i++) {
        if ((R32(g_Rsc, tcs + 0x04u) & 1u) == 0u) break;
        StallUs(10u);
    }
    if ((R32(g_Rsc, tcs + 0x04u) & 1u) != 0u) {
        LogPrintSync("hw: stage1 RPMh TCS0 irq stuck status=%08x irq=%08x ctl=%08x\n",
                     R32(g_Rsc, tcs + 0x28u), R32(g_Rsc, tcs + 0x04u), R32(g_Rsc, tcs + 0x24u));
        return FALSE;
    }

    /* Two writes: cx.lvl = proxy index (0x180), mx.lvl = proxy index (0x180). */
    W32(g_Rsc, tcs + 0x34u, 0x00010108u);
    W32(g_Rsc, tcs + 0x38u, cx.Addr);
    W32(g_Rsc, tcs + 0x3Cu, cxIdx);
    W32(g_Rsc, tcs + 0x34u + 24u, 0x00010108u);
    W32(g_Rsc, tcs + 0x38u + 24u, mx.Addr);
    W32(g_Rsc, tcs + 0x3Cu + 24u, mxIdx);
    W32(g_Rsc, tcs + 0x20u, 0x3u); /* WAIT_FOR_CMPL cmd0|cmd1 */
    W32(g_Rsc, tcs + 0x2Cu, 0x3u); /* CMD_ENABLE cmd0|cmd1 */

    /* Hardware trigger sequence: clear trigger, clear AMC, enable AMC, trigger. */
    ctl = R32(g_Rsc, tcs + 0x24u);
    ctl &= ~(1u << 24); W32(g_Rsc, tcs + 0x24u, ctl); (void)R32(g_Rsc, tcs + 0x24u);
    ctl &= ~(1u << 16); W32(g_Rsc, tcs + 0x24u, ctl); (void)R32(g_Rsc, tcs + 0x24u);
    ctl = (1u << 16);   W32(g_Rsc, tcs + 0x24u, ctl); (void)R32(g_Rsc, tcs + 0x24u);
    ctl |= (1u << 24);  W32(g_Rsc, tcs + 0x24u, ctl);
    DsbSy();

    done = WaitTcs(tcs + 0x04u, 1u, 1u, 100u);
    if (done) (void)WaitTcs(tcs + 0x28u, 1u, 1u, 10u);
    cs0 = R32(g_Rsc, tcs + 0x40u);
    cs1 = R32(g_Rsc, tcs + 0x40u + 24u);
    irqEnd = R32(g_Rsc, tcs + 0x04u);
    stEnd = R32(g_Rsc, tcs + 0x28u);
    ok = done && stEnd == 1u &&
         (cs0 & 0x00010100u) == 0x00010100u && (cs1 & 0x00010100u) == 0x00010100u;
    LogPrintSync("hw: stage1 RPMh TCS0 vote cx=%x/%u mx=%x/%u drv=%08x cfg=%08x done=%u cs=%08x/%08x irq=%08x st=%08x ctl=%08x\n",
                 cx.Addr, cxIdx, mx.Addr, mxIdx, drvId, cfg, done ? 1u : 0u,
                 cs0, cs1, irqEnd, stEnd, R32(g_Rsc, tcs + 0x24u));

    /* PadA750RpmhObserve/qcom_rpmh_finish: clear trigger -> AMC mode, AMC off,
     * irq_clear, restore wait_for_cmpl ONLY. Keep cx/mx commands in slots 0/1 and
     * keep irq_enable bit0 set (do NOT restore stale ABL slots or mask irq). */
    W32(g_Rsc, tcs + 0x24u, 1u << 16); (void)R32(g_Rsc, tcs + 0x24u);
    W32(g_Rsc, tcs + 0x2Cu, 0u);
    W32(g_Rsc, tcs + 0x24u, 0u); (void)R32(g_Rsc, tcs + 0x24u);
    W32(g_Rsc, tcs + 0x20u, waitSave);
    W32(g_Rsc, tcs + 0x08u, 1u);
    DsbSy();
    return ok;
}

/* Clock / PLL / RCG / Poll helpers */
static BOOLEAN PollReg(volatile UCHAR * base, ULONG off, ULONG mask, ULONG exp, ULONG timeoutUs)
{
    for (ULONG t = 0; t <= timeoutUs; t += 5u) {
        ULONG v = R32(base, off);
        if (v == 0xFFFFFFFFu) return FALSE;
        if ((v & mask) == exp) return TRUE;
        StallUs(5u);
    }
    return FALSE;
}

static BOOLEAN PollBit0Clear(volatile UCHAR * base, ULONG off, ULONG maxUs)
{
    for (ULONG t = 0; t <= maxUs; t += 5u) {
        ULONG v = R32(base, off);
        if (v != 0xFFFFFFFFu && (v & 1u) == 0u) return TRUE;
        StallUs(5u);
    }
    return FALSE;
}

/* SM8650 CBCR liveness (Linux clk-branch.c / gcc-sm8650.c / gpucc-sm8650.c):
 * - bit31 CLK_OFF=0 means running.
 * - bit31 CLK_OFF=1 with bit1 HW_CTL=1 and bit0 CLK_ENABLE=1 is a
 *   hardware-gated branch; Linux clk_branch_in_hwcg_mode() skips the
 *   CLK_OFF halt poll entirely in this state.
 * - 0x71004 GCC_GPU_CFG_AHB_CBCR is a gcc_sm8650_critical_cbcrs entry:
 *   Linux only sets bit0 without polling CLK_OFF. On cold boot GPUCC CX
 *   GDSC is still off, so it reads 0x80000003; once CX is powered it reads
 *   0x00000003 (warm boot).
 * - 0x911C GPUCC_AHB_CBCR is BRANCH_HALT_DELAY upstream (no halt check). */
static BOOLEAN CbcrLive(ULONG v)
{
    if (v == 0xFFFFFFFFu) return FALSE;
    if ((v & 0x80000000u) == 0u) return TRUE;
    return (v & 3u) == 3u;
}

static BOOLEAN EnableBranch(volatile UCHAR * base, ULONG off, BOOLEAN allowHwcg, BOOLEAN delayOnly)
{
    ULONG v = R32(base, off);
    if (v == 0xFFFFFFFFu) return FALSE;
    if ((v & 1u) == 0u) W32(base, off, v | 1u);
    if (delayOnly) {
        StallUs(15u);
        return R32(base, off) != 0xFFFFFFFFu;
    }
    for (ULONG t = 0; t <= 500u; t += 5u) {
        v = R32(base, off);
        if (v == 0xFFFFFFFFu) return FALSE;
        /* SM8650 voted CBCRs (HUB_AON 0x93E8, AHB 0x911C, CXO_AON 0x9004):
         * hardware consumes the bit0 vote, so readback is normally 0x00000000.
         * CbcrLive also accepts HW_CTL hardware-gated branches whose CLK_OFF
         * remains 1 while the CX domain is idle/off (cold boot). */
        if (CbcrLive(v)) return TRUE;
        StallUs(5u);
    }
    return FALSE;
}

static BOOLEAN ProgramRcg(volatile UCHAR * base, ULONG cmdOff, ULONG cfgVal)
{
    ULONG cmd = R32(base, cmdOff), cfg, newCfg;
    BOOLEAN forced = FALSE, ok;
    if (cmd == 0xFFFFFFFFu) return FALSE;
    if ((cmd & 2u) == 0u) {
        W32(base, cmdOff, cmd | 2u);
        forced = TRUE;
    }
    if (!PollReg(base, cmdOff, 0x80000000u, 0u, 500u)) return FALSE;
    cfg = R32(base, cmdOff + 4u);
    newCfg = (cfg & ~0x0010371Fu) | cfgVal;
    if (newCfg != cfg) W32(base, cmdOff + 4u, newCfg);
    cmd = R32(base, cmdOff);
    W32(base, cmdOff, cmd | 1u);
    ok = PollReg(base, cmdOff, 1u, 0u, 500u);
    if (forced) {
        cmd = R32(base, cmdOff);
        W32(base, cmdOff, cmd & ~2u);
    }
    return ok;
}

static BOOLEAN ConfigLucidPll(ULONG pllOff, ULONG lVal, ULONG alphaVal, BOOLEAN lockRun)
{
    ULONG mode = R32(g_Gpucc, pllOff + PLL_OFF_MODE);
    ULONG op, curL, curA, user;
    if (mode == 0xFFFFFFFFu) return FALSE;
    if (lockRun) {
        op = R32(g_Gpucc, pllOff + PLL_OFF_OPMODE);
        curL = R32(g_Gpucc, pllOff + PLL_OFF_L_VAL);
        curA = R32(g_Gpucc, pllOff + PLL_OFF_ALPHA_VAL);
        user = R32(g_Gpucc, pllOff + PLL_OFF_USER_CTL);
        if ((mode & 0x80000005u) == 0x80000005u && op == 1u && (user & 1u) &&
            (curL & 0xFFFFu) == lVal && (curA & 0xFFFFu) == alphaVal) {
            return TRUE;
        }
        W32(g_Gpucc, pllOff + PLL_OFF_MODE, mode & ~1u);
    } else {
        W32(g_Gpucc, pllOff + PLL_OFF_MODE, 0u);
    }
    W32(g_Gpucc, pllOff + PLL_OFF_OPMODE, 0u);
    if (!lockRun) W32(g_Gpucc, pllOff + PLL_OFF_USER_CTL, 0u);
    StallUs(2u);

    W32(g_Gpucc, pllOff + PLL_OFF_L_VAL, 0x44440000u | lVal);
    W32(g_Gpucc, pllOff + PLL_OFF_ALPHA_VAL, alphaVal);
    W32(g_Gpucc, pllOff + PLL_OFF_CONFIG_CTL, 0x20485699u);
    W32(g_Gpucc, pllOff + PLL_OFF_CONFIG_CTL_U, 0x00182261u);
    W32(g_Gpucc, pllOff + PLL_OFF_CONFIG_CTL_U1, 0x82AA299Cu);
    W32(g_Gpucc, pllOff + PLL_OFF_USER_CTL_U, 0x00000005u);
    W32(g_Gpucc, pllOff + PLL_OFF_TEST_CTL_U, 0x00000003u);
    W32(g_Gpucc, pllOff + PLL_OFF_TEST_CTL_U1, 0x00009000u);
    W32(g_Gpucc, pllOff + PLL_OFF_TEST_CTL_U2, 0x00000034u);
    if (!lockRun) return TRUE;

    mode = R32(g_Gpucc, pllOff + PLL_OFF_MODE);
    W32(g_Gpucc, pllOff + PLL_OFF_MODE, mode | 4u);
    W32(g_Gpucc, pllOff + PLL_OFF_OPMODE, 1u);
    if (!PollReg(g_Gpucc, pllOff + PLL_OFF_MODE, 0x80000000u, 0x80000000u, 1500u)) return FALSE;
    user = R32(g_Gpucc, pllOff + PLL_OFF_USER_CTL);
    W32(g_Gpucc, pllOff + PLL_OFF_USER_CTL, user | 1u);
    mode = R32(g_Gpucc, pllOff + PLL_OFF_MODE);
    W32(g_Gpucc, pllOff + PLL_OFF_MODE, mode | 1u);
    return (R32(g_Gpucc, pllOff + PLL_OFF_MODE) & 0x80000005u) == 0x80000005u;
}

static VOID LogCxGateState(PCSTR why)
{
    if (g_Gcc == NULL || g_Gpucc == NULL) {
        LogPrint("hw: CX gate(%s) map null gcc=%p gpucc=%p\n", why, g_Gcc, g_Gpucc);
        return;
    }
    LogPrint("hw: CX gate(%s) GCC[71000]=%08x [71004]=%08x [71010]=%08x [71018]=%08x [71154]=%08x [52000]=%08x [52018]=%08x\n",
             why,
             R32(g_Gcc, GCC_GPU_BCR), R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR),
             R32(g_Gcc, GCC_GPU_MEMNOC_GFX_CBCR), R32(g_Gcc, GCC_GPU_SNOC_DVM_GFX_CBCR),
             R32(g_Gcc, GCC_DDRSS_GPU_AXI_CBCR), R32(g_Gcc, GCC_APCS_CLK_BR_ENA_VOTE),
             R32(g_Gcc, GCC_APCS_GPLL_ENA_VOTE));
    LogPrint("hw: CX gate(%s) GPUCC[9104]=%08x [9108]=%08x [9168]=%08x [911c]=%08x [7000]=%08x [93e8]=%08x [93ec]=%08x [93f0]=%08x [913c]=%08x [9144]=%08x [9004]=%08x [900c]=%08x [9318]=%08x [931c]=%08x [9314]=%08x [93e4]=%08x [9000]=%08x [1000]=%08x [1010]=%08x\n",
             why,
             R32(g_Gpucc, GPUCC_CX_BCR), R32(g_Gpucc, GPUCC_CX_GDSCR),
             R32(g_Gpucc, GPUCC_CX_GDSC_HW_CTRL), R32(g_Gpucc, GPUCC_AHB_CBCR),
             R32(g_Gpucc, GPUCC_HLOS1_VOTE_SMMU_CBCR), R32(g_Gpucc, GPUCC_HUB_AON_CBCR),
             R32(g_Gpucc, GPUCC_HUB_RCG_CMD), R32(g_Gpucc, GPUCC_HUB_RCG_CMD + 4u),
             R32(g_Gpucc, GPUCC_CX_GMU_CBCR), R32(g_Gpucc, GPUCC_CXO_CBCR),
             R32(g_Gpucc, GPUCC_CXO_AON_CBCR), R32(g_Gpucc, GPUCC_DEMET_CBCR),
             R32(g_Gpucc, GPUCC_GMU_RCG_CMD), R32(g_Gpucc, GPUCC_GMU_RCG_CMD + 4u),
             R32(g_Gpucc, GPUCC_GMU_BCR), R32(g_Gpucc, GPUCC_FAST_HUB_BCR),
             R32(g_Gpucc, GPUCC_XO_BCR),
             R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_MODE), R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_L_VAL));
}

static BOOLEAN CxAxiGateOpen(VOID)
{
    if (g_Gcc == NULL || g_Gpucc == NULL) { LogCxGateState("null"); return FALSE; }
    ULONG bcr = R32(g_Gcc, GCC_GPU_BCR);
    ULONG cfg = R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR);
    ULONG cxBcr = R32(g_Gpucc, GPUCC_CX_BCR);
    ULONG cxGds = R32(g_Gpucc, GPUCC_CX_GDSCR);
    ULONG cxHw  = R32(g_Gpucc, GPUCC_CX_GDSC_HW_CTRL);
    ULONG ahb   = R32(g_Gpucc, GPUCC_AHB_CBCR);
    ULONG hlos  = R32(g_Gpucc, GPUCC_HLOS1_VOTE_SMMU_CBCR);
    ULONG hub   = R32(g_Gpucc, GPUCC_HUB_AON_CBCR);
    ULONG cxo   = R32(g_Gpucc, GPUCC_CXO_CBCR);
    ULONG cxgmu = R32(g_Gpucc, GPUCC_CX_GMU_CBCR);
    BOOLEAN ok = TRUE;
    if ((bcr & 1u) != 0u) ok = FALSE;
    if ((cfg & 1u) == 0u || !CbcrLive(cfg)) ok = FALSE;
    if (cxBcr == 0xFFFFFFFFu || (cxBcr & 1u) != 0u) ok = FALSE;
    if ((cxGds & 0x80000001u) != 0x80000000u) ok = FALSE;
    if (cxHw == 0xFFFFFFFFu || (cxHw & 0x80000000u) == 0u) ok = FALSE;
    /* SM8650 voted branches: AHB (0x911C), HUB_AON (0x93E8) and CXO_AON
     * (0x9004) consume the bit0 vote and read back 0x00000000 when running.
     * 0x911C is BRANCH_HALT_DELAY and CXO_AON/VOTED branches may stay
     * HW-gated (HW_CTL=1); CbcrLive covers both running and HW-gated states. */
    if (!CbcrLive(ahb)) ok = FALSE;
    if (hlos == 0xFFFFFFFFu || (hlos & 1u) == 0u || !CbcrLive(hlos)) ok = FALSE;
    if (!CbcrLive(hub)) ok = FALSE;
    if (!CbcrLive(cxo)) ok = FALSE;
    if (cxgmu == 0xFFFFFFFFu || (cxgmu & 1u) == 0u || !CbcrLive(cxgmu)) ok = FALSE;
    if (!ok) LogCxGateState("FAIL");
    return ok;
}

static BOOLEAN GxAxiGateOpen(VOID)
{
    if (!CxAxiGateOpen()) return FALSE;
    ULONG gxBcr = R32(g_Gpucc, GPUCC_GX_BCR);
    ULONG gxGds = R32(g_Gpucc, GPUCC_GX_GDSCR);
    ULONG gxCfg = R32(g_Gpucc, GPUCC_GX_CFG_GDSCR);
    if (gxBcr == 0xFFFFFFFFu || (gxBcr & 1u) != 0) return FALSE;
    /* A750: GX is powered by GMU after OOB; GX_CFG_GDSCR bit16 reports GX power-up. */
    return ((gxCfg & (1u << 16)) != 0u) && ((gxGds & 0x80000000u) != 0u || (gxCfg & (1u << 16)) != 0u);
}

/* Per-address-space reusable GPU VA interval allocator (guarded by As->Lock) */
static VOID AsVaInitLocked(A740_AS *As, ULONGLONG VaEnd)
{
    while (As->VaFreeHead != NULL) {
        VA_NODE *n = As->VaFreeHead;
        As->VaFreeHead = n->Next;
        ExFreePoolWithTag(n, A740_POOL_TAG);
    }
    As->VaEnd = VaEnd;
    As->VaFreeHead = (VA_NODE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(VA_NODE), A740_POOL_TAG);
    if (As->VaFreeHead != NULL) {
        As->VaFreeHead->Next = NULL;
        As->VaFreeHead->Start = A740_VA_USER_START;
        As->VaFreeHead->End = VaEnd;
    }
}

static VOID AsVaDestroyLocked(A740_AS *As)
{
    while (As->VaFreeHead != NULL) {
        VA_NODE *n = As->VaFreeHead;
        As->VaFreeHead = n->Next;
        ExFreePoolWithTag(n, A740_POOL_TAG);
    }
}

static ULONGLONG AsVaAllocLocked(A740_AS *As, SIZE_T Bytes)
{
    ULONGLONG vaLimit = HwUserVaEnd();
    if (Bytes == 0 || (Bytes & (PAGE_SIZE - 1)) != 0) return 0;

    /* Pass 0: Prefer >= 512 MiB (0x20000000) so auto-allocated Gallium/WDDM BOs stay inside
     * proven L1 slot 0 [512 MiB..1 GiB) while keeping [0x02000000..0x20000000) (480 MiB) free
     * for Turnip bottom-up low-VA softpins; Pass 1 falls back to first-fit across [VA_START..vaLimit). */
    for (int pass = 0; pass < 2; pass++) {
        ULONGLONG minBase = (pass == 0) ? 0x20000000ULL : A740_VA_USER_START;
        VA_NODE **prev = &As->VaFreeHead;
        for (VA_NODE *cur = As->VaFreeHead; cur != NULL; prev = &cur->Next, cur = cur->Next) {
            ULONGLONG effEnd = (cur->End > vaLimit) ? vaLimit : cur->End;
            if (effEnd <= minBase || cur->Start >= effEnd) continue;
            ULONGLONG effStart = (cur->Start < minBase) ? minBase : cur->Start;
            ULONGLONG len = effEnd - effStart;
            ULONGLONG pad = (effStart == cur->Start && len >= (ULONGLONG)Bytes + 2ULL * PAGE_SIZE) ? PAGE_SIZE : 0ULL;
            ULONGLONG start = effStart + pad;
            if (len < pad + Bytes) continue;

            if (start > cur->Start) {
                VA_NODE *rem = NULL;
                if (start + Bytes < cur->End) {
                    rem = (VA_NODE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(VA_NODE), A740_POOL_TAG);
                    if (rem == NULL) return 0;
                    rem->Start = start + Bytes;
                    rem->End = cur->End;
                    rem->Next = cur->Next;
                    cur->Next = rem;
                }
                cur->End = start;
            } else if (start + Bytes == cur->End) {
                *prev = cur->Next;
                ExFreePoolWithTag(cur, A740_POOL_TAG);
            } else {
                cur->Start = start + Bytes;
            }
            return start;
        }
    }
    return 0;
}

static BOOLEAN AsVaReserveLocked(A740_AS *As, ULONGLONG Va, SIZE_T Bytes)
{
    VA_NODE **prev = &As->VaFreeHead;
    if (Bytes == 0 || (Va & (PAGE_SIZE - 1)) != 0 || (Bytes & (PAGE_SIZE - 1)) != 0) return FALSE;
    for (VA_NODE *cur = As->VaFreeHead; cur != NULL; prev = &cur->Next, cur = cur->Next) {
        if (Va >= cur->Start && Va + Bytes <= cur->End) {
            if (Va == cur->Start && Va + Bytes == cur->End) {
                *prev = cur->Next;
                ExFreePoolWithTag(cur, A740_POOL_TAG);
            } else if (Va == cur->Start) {
                cur->Start += Bytes;
            } else if (Va + Bytes == cur->End) {
                cur->End = Va;
            } else {
                VA_NODE *hi = (VA_NODE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(VA_NODE), A740_POOL_TAG);
                if (hi == NULL) return FALSE;
                hi->Start = Va + Bytes;
                hi->End = cur->End;
                hi->Next = cur->Next;
                cur->End = Va;
                cur->Next = hi;
            }
            return TRUE;
        }
    }
    return FALSE;
}

static VOID AsVaFreeLocked(A740_AS *As, ULONGLONG Va, SIZE_T Bytes)
{
    VA_NODE **prev = &As->VaFreeHead;
    VA_NODE *cur, *node;
    ULONGLONG end = Va + Bytes;

    if (Va == 0 || Bytes == 0) return;
    while (*prev != NULL && (*prev)->Start < Va) {
        prev = &(*prev)->Next;
    }
    if (prev != &As->VaFreeHead) {
        VA_NODE *pnode = CONTAINING_RECORD(prev, VA_NODE, Next);
        if (pnode->End == Va) {
            pnode->End = end;
            if (pnode->Next != NULL && pnode->End == pnode->Next->Start) {
                VA_NODE *nx = pnode->Next;
                pnode->End = nx->End;
                pnode->Next = nx->Next;
                ExFreePoolWithTag(nx, A740_POOL_TAG);
            }
            return;
        }
    }
    cur = *prev;
    if (cur != NULL && end == cur->Start) {
        cur->Start = Va;
        return;
    }
    node = (VA_NODE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(VA_NODE), A740_POOL_TAG);
    if (node != NULL) {
        node->Start = Va;
        node->End = end;
        node->Next = cur;
        *prev = node;
    }
}

/* Targeted SMMU CB0 TLB invalidation (mainline arm-smmu-qcom.c flush_walk_prefer_tlbiasid).
 * Guarded by g_TlbLock so per-process unmaps never contend with g_HwLock ring submissions. */
static VOID Cb0TlbInvalidateAsid(USHORT Asid)
{
    KeWaitForSingleObject(&g_TlbLock, Executive, KernelMode, FALSE, NULL);
    /* Skip SMMU CB TLBI MMIO when powered down (D3/F1/F2) or not ready; CB0 reprogram on resume invalidates TLB. */
    if (g_Cb0Active && SmmuIoAllowed()) {
        DmbSy();
        if (g_SplitPagetables && Asid != 0u) {
            W32(g_Smmu, CB0_OFF + 0x610u, (ULONG)Asid); /* ARM_SMMU_CB_S1_TLBIASID */
        } else {
            W32(g_Smmu, CB0_OFF + 0x618u, 0u);          /* CB0_TLBIALL */
        }
        W32(g_Smmu, CB0_OFF + 0x7F0u, 0xFFFFFFFFu);     /* CB0_TLBSYNC */
        (void)PollBit0Clear(g_Smmu, CB0_OFF + 0x7F4u, 1000u);
        DmbSy();
    }
    KeReleaseMutex(&g_TlbLock, FALSE);
}

static BOOLEAN AsUnmapRangeLocked(A740_AS *As, ULONGLONG Va, SIZE_T Pages, BOOLEAN FlushTlb);

static BOOLEAN AsMapRangeLockedEx(A740_AS *As, ULONGLONG Va, const PFN_NUMBER *Pfns, ULONGLONG ContigPa,
                                  SIZE_T Pages, ULONGLONG Attr, BOOLEAN FlushTlb, PBOOLEAN OutNeedFlush)
{
    BOOLEAN overwrote = FALSE;
    SIZE_T newlyMapped = 0;
    if (As == NULL || As->L1Va == NULL) return FALSE;
    for (SIZE_T p = 0; p < Pages; p++) {
        ULONGLONG cur = Va + (ULONGLONG)p * PAGE_SIZE;
        ULONGLONG pa = (Pfns != NULL) ? ((ULONGLONG)Pfns[p] << PAGE_SHIFT) : (ContigPa + (ULONGLONG)p * PAGE_SIZE);
        ULONG l1i = (ULONG)((cur >> 30) & 0x1FFu);
        ULONG l2i = (ULONG)((cur >> 21) & 0x1FFu);
        ULONG l3i = (ULONG)((cur >> 12) & 0x1FFu);

        if (l1i >= A740_AS_L1_SLOTS || pa + PAGE_SIZE > (1ULL << 36)) {
            if (p > 0) (void)AsUnmapRangeLocked(As, Va, p, TRUE);
            return FALSE;
        }
        A740_L2_TABLE *t2 = As->L2[l1i];
        if (t2 == NULL) {
            t2 = (A740_L2_TABLE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(A740_L2_TABLE), A740_POOL_TAG);
            if (t2 == NULL) {
                if (p > 0) (void)AsUnmapRangeLocked(As, Va, p, TRUE);
                return FALSE;
            }
            t2->Va = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &t2->Pa);
            if (t2->Va == NULL) {
                ExFreePoolWithTag(t2, A740_POOL_TAG);
                if (p > 0) (void)AsUnmapRangeLocked(As, Va, p, TRUE);
                return FALSE;
            }
            DmbSy();
            As->L1Va[l1i] = t2->Pa | 3ULL;
            As->L2[l1i] = t2;
        }
        if (t2->L3Va[l2i] == NULL) {
            ULONGLONG l3Pa = 0;
            volatile ULONGLONG *l3 = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &l3Pa);
            if (l3 == NULL) {
                if (p > 0) (void)AsUnmapRangeLocked(As, Va, p, TRUE);
                return FALSE;
            }
            DmbSy();
            t2->Va[l2i] = l3Pa | 3ULL;
            t2->L3Va[l2i] = l3;
            t2->L3Pa[l2i] = l3Pa;
        }
        if (t2->L3Va[l2i][l3i] != 0ULL) {
            overwrote = TRUE;
        } else {
            newlyMapped++;
        }
        t2->L3Va[l2i][l3i] = pa | Attr;
    }
    DmbSy(); /* ARMv8 SMMU never caches invalid PTEs (mainline io-pgtable-arm.c:612 wmb()) */
    if (OutNeedFlush != NULL && overwrote) {
        *OutNeedFlush = TRUE;
    }
    if (FlushTlb && overwrote) {
        Cb0TlbInvalidateAsid(As->Asid);
    }
    As->MappedBytes += (ULONGLONG)newlyMapped * PAGE_SIZE;
    return TRUE;
}

static BOOLEAN AsMapRangeLocked(A740_AS *As, ULONGLONG Va, const PFN_NUMBER *Pfns, ULONGLONG ContigPa,
                                SIZE_T Pages, ULONGLONG Attr)
{
    return AsMapRangeLockedEx(As, Va, Pfns, ContigPa, Pages, Attr, TRUE, NULL);
}

/* Map a single repeated physical page (e.g. hardware PRR zero page) across [Va, Va + Pages*4K) */
static BOOLEAN AsMapRepeatPageLockedEx(A740_AS *As, ULONGLONG Va, ULONGLONG SinglePa,
                                       SIZE_T Pages, ULONGLONG Attr, BOOLEAN FlushTlb, PBOOLEAN OutNeedFlush)
{
    BOOLEAN overwrote = FALSE;
    SIZE_T newlyMapped = 0;
    if (As == NULL || As->L1Va == NULL || SinglePa == 0ULL || SinglePa + PAGE_SIZE > (1ULL << 36)) {
        return FALSE;
    }
    for (SIZE_T p = 0; p < Pages; p++) {
        ULONGLONG cur = Va + (ULONGLONG)p * PAGE_SIZE;
        ULONG l1i = (ULONG)((cur >> 30) & 0x1FFu);
        ULONG l2i = (ULONG)((cur >> 21) & 0x1FFu);
        ULONG l3i = (ULONG)((cur >> 12) & 0x1FFu);

        if (l1i >= A740_AS_L1_SLOTS) {
            if (p > 0) (void)AsUnmapRangeLocked(As, Va, p, TRUE);
            return FALSE;
        }
        A740_L2_TABLE *t2 = As->L2[l1i];
        if (t2 == NULL) {
            t2 = (A740_L2_TABLE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(A740_L2_TABLE), A740_POOL_TAG);
            if (t2 == NULL) {
                if (p > 0) (void)AsUnmapRangeLocked(As, Va, p, TRUE);
                return FALSE;
            }
            t2->Va = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &t2->Pa);
            if (t2->Va == NULL) {
                ExFreePoolWithTag(t2, A740_POOL_TAG);
                if (p > 0) (void)AsUnmapRangeLocked(As, Va, p, TRUE);
                return FALSE;
            }
            DmbSy();
            As->L1Va[l1i] = t2->Pa | 3ULL;
            As->L2[l1i] = t2;
        }
        if (t2->L3Va[l2i] == NULL) {
            ULONGLONG l3Pa = 0;
            volatile ULONGLONG *l3 = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &l3Pa);
            if (l3 == NULL) {
                if (p > 0) (void)AsUnmapRangeLocked(As, Va, p, TRUE);
                return FALSE;
            }
            DmbSy();
            t2->Va[l2i] = l3Pa | 3ULL;
            t2->L3Va[l2i] = l3;
            t2->L3Pa[l2i] = l3Pa;
        }
        if (t2->L3Va[l2i][l3i] != 0ULL) {
            overwrote = TRUE;
        } else {
            newlyMapped++;
        }
        t2->L3Va[l2i][l3i] = SinglePa | Attr;
    }
    DmbSy();
    if (OutNeedFlush != NULL && overwrote) {
        *OutNeedFlush = TRUE;
    }
    if (FlushTlb && overwrote) {
        Cb0TlbInvalidateAsid(As->Asid);
    }
    As->MappedBytes += (ULONGLONG)newlyMapped * PAGE_SIZE;
    return TRUE;
}

static BOOLEAN AsUnmapRangeLocked(A740_AS *As, ULONGLONG Va, SIZE_T Pages, BOOLEAN FlushTlb)
{
    SIZE_T unmapped = 0;
    if (As == NULL) return FALSE;
    for (SIZE_T p = 0; p < Pages; p++) {
        ULONGLONG cur = Va + (ULONGLONG)p * PAGE_SIZE;
        ULONG l1i = (ULONG)((cur >> 30) & 0x1FFu);
        ULONG l2i = (ULONG)((cur >> 21) & 0x1FFu);
        ULONG l3i = (ULONG)((cur >> 12) & 0x1FFu);
        if (l1i < A740_AS_L1_SLOTS && As->L2[l1i] != NULL && As->L2[l1i]->L3Va[l2i] != NULL) {
            if (As->L2[l1i]->L3Va[l2i][l3i] != 0ULL) {
                As->L2[l1i]->L3Va[l2i][l3i] = 0ULL;
                unmapped++;
            }
        }
    }
    if (As->MappedBytes >= (ULONGLONG)unmapped * PAGE_SIZE) {
        As->MappedBytes -= (ULONGLONG)unmapped * PAGE_SIZE;
    } else {
        As->MappedBytes = 0ULL;
    }
    if (FlushTlb && unmapped > 0) {
        Cb0TlbInvalidateAsid(As->Asid);
    } else {
        DmbSy();
    }
    return (unmapped > 0) ? TRUE : FALSE;
}

static VOID AsFreeTables(A740_AS *As)
{
    if (As == NULL) return;
    for (ULONG i = 0; i < A740_AS_L1_SLOTS; i++) {
        A740_L2_TABLE *t2 = As->L2[i];
        if (t2 == NULL) continue;
        for (ULONG j = 0; j < 512u; j++) {
            if (t2->L3Va[j] != NULL) {
                FreeContig36Cached((PVOID)t2->L3Va[j], PAGE_SIZE);
            }
        }
        if (t2->Va != NULL) {
            FreeContig36Cached((PVOID)t2->Va, PAGE_SIZE);
        }
        ExFreePoolWithTag(t2, A740_POOL_TAG);
        As->L2[i] = NULL;
    }
    if (As->L1Va != NULL) {
        FreeContig36Cached((PVOID)As->L1Va, PAGE_SIZE);
        As->L1Va = NULL;
        As->L1Pa = 0ULL;
    }
}

USHORT HwAsidAlloc(VOID)
{
    USHORT asid = 0u;
    KIRQL oldIrql;

    if (!g_HwAsidPoolInit) {
        return 0u;
    }
    KeAcquireSpinLock(&g_HwAsidLock, &oldIrql);
    asid = A740AsidAlloc(&g_HwAsidPool);
    if (asid == 0u) {
        for (ULONG w = 0u; w < A740_EXT_ASID_WORDS; w++) {
            if (g_HwExtAsidBitmap[w] != ~0ULL) {
                for (ULONG b = 0u; b < 64u; b++) {
                    ULONGLONG mask = 1ULL << b;
                    if ((g_HwExtAsidBitmap[w] & mask) == 0ULL) {
                        g_HwExtAsidBitmap[w] |= mask;
                        asid = (USHORT)(A740_EXT_ASID_BASE + w * 64u + b);
                        break;
                    }
                }
                break;
            }
        }
    }
    KeReleaseSpinLock(&g_HwAsidLock, oldIrql);
    return asid;
}

VOID HwAsidFree(USHORT Asid)
{
    KIRQL oldIrql;

    if (!g_HwAsidPoolInit || Asid < A740_ASID_MIN) {
        return;
    }
    KeAcquireSpinLock(&g_HwAsidLock, &oldIrql);
    if (Asid <= A740_ASID_MAX) {
        A740AsidFree(&g_HwAsidPool, Asid);
    } else if (Asid >= A740_EXT_ASID_BASE &&
               Asid < (A740_EXT_ASID_BASE + A740_EXT_ASID_WORDS * 64u)) {
        ULONG idx = (ULONG)(Asid - A740_EXT_ASID_BASE);
        g_HwExtAsidBitmap[idx >> 6] &= ~(1ULL << (idx & 63u));
    }
    KeReleaseSpinLock(&g_HwAsidLock, oldIrql);
}

ULONG HwNextCtxSeqno(VOID)
{
    return (ULONG)InterlockedIncrement(&g_HwNextCtxSeqno);
}

A740_AS *HwAsCreate(USHORT Asid, ULONG CtxSeqno)
{
    A740_AS *as = (A740_AS *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(A740_AS), A740_POOL_TAG);
    if (as == NULL) return NULL;
    as->Refs = 1;
    as->Asid = (Asid != 0u) ? Asid : A740_ASID_KERNEL_CB0;
    as->OwnsAsid = FALSE;
    as->CtxSeqno = CtxSeqno;
    as->LastSubmitFence = 0u;
    for (ULONG r = 0; r < A740_NR_RINGS; r++) {
        as->LastRingFence[r] = 0u;
    }
    as->ProcessTag = NULL;
    KeInitializeMutex(&as->Lock, 0);
    as->L1Va = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &as->L1Pa);
    if (as->L1Va == NULL) {
        ExFreePoolWithTag(as, A740_POOL_TAG);
        return NULL;
    }
    /* Always initialize VA allocator for the full 64 GiB split-TTBR0 window so early
     * processes created before HwStart() still see the same VA ceiling as MSM_PARAM_VA_SIZE.
     * AsVaAllocLocked() and MSM_INFO_SET_IOVA enforce HwUserVaEnd() dynamically. */
    AsVaInitLocked(as, A740_VA_USER_END_SPLIT);
    return as;
}

A740_AS *HwAsCreateDevice(PVOID ProcessTag)
{
    USHORT asid = HwAsidAlloc();
    if (asid == 0u) {
        return NULL;
    }
    ULONG seq = HwNextCtxSeqno();
    A740_AS *as = HwAsCreate(asid, seq);
    if (as == NULL) {
        HwAsidFree(asid);
        return NULL;
    }
    as->OwnsAsid = TRUE;
    as->ProcessTag = ProcessTag;
    return as;
}

VOID HwAsAddRef(A740_AS *As)
{
    if (As != NULL) {
        InterlockedIncrement(&As->Refs);
    }
}

VOID HwAsRelease(A740_AS *As)
{
    if (As == NULL) return;
    if (InterlockedDecrement(&As->Refs) == 0) {
        USHORT asid = As->Asid;
        BOOLEAN ownsAsid = As->OwnsAsid;
        ULONGLONG l1Pa = As->L1Pa;
        if (g_HwReady && KeGetCurrentIrql() == PASSIVE_LEVEL) {
            for (ULONG r = 0; r < A740_NR_RINGS; r++) {
                ULONG rf = As->LastRingFence[r];
                if (rf != 0u && !HwIsFenceDonePublic(rf)) {
                    (void)HwWaitFence(rf, 2000u);
                }
            }
            ULONG lastFence = As->LastSubmitFence;
            if (lastFence != 0u && !HwIsFenceDonePublic(lastFence)) {
                (void)HwWaitFence(lastFence, 2000u);
            }
            /* Scrub any ring whose cached TTBR0/memptrs still references this dying AS
             * so a subsequent preemption can never load a freed L1 page table PA! */
            if (g_DefaultAs != NULL && As != g_DefaultAs) {
                KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
                if (g_HwReady && g_DefaultAs != NULL && g_MemptrsVa != NULL) {
                    ULONGLONG defTtbr0 = g_DefaultAs->L1Pa | ((ULONGLONG)g_DefaultAs->Asid << 48);
                    for (ULONG r = 0; r < A740_NR_RINGS; r++) {
                        ULONGLONG memTtbr0 = ((ULONGLONG)g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO + 1u] << 32) |
                                             (ULONGLONG)g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO];
                        ULONGLONG memPa = memTtbr0 & 0x0000FFFFFFFFFFFFULL;
                        USHORT memAsid = (USHORT)(memTtbr0 >> 48);
                        if (g_RingTtbr0Pa[r] == l1Pa || g_RingAsid[r] == asid ||
                            memPa == l1Pa || memAsid == asid) {
                            g_RingTtbr0Pa[r] = g_DefaultAs->L1Pa;
                            g_RingAsid[r] = g_DefaultAs->Asid;
                            g_RingCtxSeqno[r] = 0u;
                            g_RingLastPreemptGen[r] = 0xFFFFFFFFu;
                            g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO]      = (ULONG)(defTtbr0 & 0xFFFFFFFFULL);
                            g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO + 1u] = (ULONG)(defTtbr0 >> 32);
                            g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO + 2u] = 0u;
                        }
                    }
                    DmbSy();
                }
                KeReleaseMutex(&g_HwLock, FALSE);
            }
        }
        /* Ensure SMMU TLB drops all entries tagged with this ASID before freeing page tables */
        Cb0TlbInvalidateAsid(asid);
        AsVaDestroyLocked(As);
        AsFreeTables(As);
        if (ownsAsid && asid != 0u) {
            HwAsidFree(asid);
        }
        ExFreePoolWithTag(As, A740_POOL_TAG);
    }
}

A740_AS *HwDefaultAs(VOID)
{
    return g_DefaultAs;
}

static volatile LONG g_AsidLastFence[A740_ASID_TABLE_SIZE] = {0};

ULONGLONG HwAsTtbr0Pa(const A740_AS *As)   { return (As != NULL) ? As->L1Pa : 0ULL; }
USHORT    HwAsId(const A740_AS *As)        { return (As != NULL) ? As->Asid : 0u; }
PVOID     HwAsProcessTag(const A740_AS *As){ return (As != NULL) ? As->ProcessTag : NULL; }
ULONG     HwAsLastFence(const A740_AS *As) { return (As != NULL) ? As->LastSubmitFence : 0u; }
ULONG     HwAsLastRingFence(const A740_AS *As, ULONG Ring) { return (As != NULL && Ring < A740_NR_RINGS) ? As->LastRingFence[Ring] : 0u; }
ULONG     HwAsidLastFence(USHORT Asid)     { return (Asid < A740_ASID_TABLE_SIZE) ? (ULONG)InterlockedCompareExchange(&g_AsidLastFence[Asid], 0, 0) : 0u; }

/* Kernel TTBR1 global 3-level table mapper (L1 slot 0 only, covers SQE/RING/MEMPTRS/PWRUP/PREEMPT) */
static BOOLEAN KernTtbr1MapLocked(ULONGLONG Off, ULONGLONG ContigPa, SIZE_T Pages, ULONGLONG Attr)
{
    if (g_Cb0KernL1Va == NULL) return FALSE;
    for (SIZE_T p = 0; p < Pages; p++) {
        ULONGLONG cur = Off + (ULONGLONG)p * PAGE_SIZE;
        ULONGLONG pa = ContigPa + (ULONGLONG)p * PAGE_SIZE;
        ULONG l1i = (ULONG)((cur >> 30) & 0x1FFu);
        ULONG l2i = (ULONG)((cur >> 21) & 0x1FFu);
        ULONG l3i = (ULONG)((cur >> 12) & 0x1FFu);
        if (l1i != 0u || pa + PAGE_SIZE > (1ULL << 36)) return FALSE;
        if (g_Cb0KernL2 == NULL) {
            g_Cb0KernL2 = (A740_L2_TABLE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(A740_L2_TABLE), A740_POOL_TAG);
            if (g_Cb0KernL2 == NULL) return FALSE;
            g_Cb0KernL2->Va = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &g_Cb0KernL2->Pa);
            if (g_Cb0KernL2->Va == NULL) {
                ExFreePoolWithTag(g_Cb0KernL2, A740_POOL_TAG);
                g_Cb0KernL2 = NULL;
                return FALSE;
            }
            DmbSy();
            g_Cb0KernL1Va[0] = g_Cb0KernL2->Pa | 3ULL;
        }
        if (g_Cb0KernL2->L3Va[l2i] == NULL) {
            ULONGLONG l3Pa = 0;
            volatile ULONGLONG *l3 = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &l3Pa);
            if (l3 == NULL) return FALSE;
            DmbSy();
            g_Cb0KernL2->Va[l2i] = l3Pa | 3ULL;
            g_Cb0KernL2->L3Va[l2i] = l3;
            g_Cb0KernL2->L3Pa[l2i] = l3Pa;
        }
        g_Cb0KernL2->L3Va[l2i][l3i] = pa | Attr;
    }
    DmbSy();
    return TRUE;
}

static BOOLEAN KernTtbr1MapMdlLocked(ULONGLONG Off, PMDL Mdl, SIZE_T Pages, ULONGLONG Attr)
{
    PPFN_NUMBER pfns;
    if (g_Cb0KernL1Va == NULL || Mdl == NULL) return FALSE;
    pfns = MmGetMdlPfnArray(Mdl);
    for (SIZE_T p = 0; p < Pages; p++) {
        ULONGLONG cur = Off + (ULONGLONG)p * PAGE_SIZE;
        ULONGLONG pa = ((ULONGLONG)pfns[p]) << PAGE_SHIFT;
        ULONG l1i = (ULONG)((cur >> 30) & 0x1FFu);
        ULONG l2i = (ULONG)((cur >> 21) & 0x1FFu);
        ULONG l3i = (ULONG)((cur >> 12) & 0x1FFu);
        if (l1i != 0u || pa + PAGE_SIZE > (1ULL << 36)) return FALSE;
        if (g_Cb0KernL2 == NULL) {
            g_Cb0KernL2 = (A740_L2_TABLE *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(A740_L2_TABLE), A740_POOL_TAG);
            if (g_Cb0KernL2 == NULL) return FALSE;
            g_Cb0KernL2->Va = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &g_Cb0KernL2->Pa);
            if (g_Cb0KernL2->Va == NULL) {
                ExFreePoolWithTag(g_Cb0KernL2, A740_POOL_TAG);
                g_Cb0KernL2 = NULL;
                return FALSE;
            }
            DmbSy();
            g_Cb0KernL1Va[0] = g_Cb0KernL2->Pa | 3ULL;
        }
        if (g_Cb0KernL2->L3Va[l2i] == NULL) {
            ULONGLONG l3Pa = 0;
            volatile ULONGLONG *l3 = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &l3Pa);
            if (l3 == NULL) return FALSE;
            DmbSy();
            g_Cb0KernL2->Va[l2i] = l3Pa | 3ULL;
            g_Cb0KernL2->L3Va[l2i] = l3;
            g_Cb0KernL2->L3Pa[l2i] = l3Pa;
        }
        g_Cb0KernL2->L3Va[l2i][l3i] = pa | Attr;
    }
    DmbSy();
    return TRUE;
}

static VOID KernTtbr1FreeLocked(VOID)
{
    if (g_Cb0KernL2 != NULL) {
        for (ULONG j = 0; j < 512u; j++) {
            if (g_Cb0KernL2->L3Va[j] != NULL) {
                FreeContig36Cached((PVOID)g_Cb0KernL2->L3Va[j], PAGE_SIZE);
            }
        }
        if (g_Cb0KernL2->Va != NULL) {
            FreeContig36Cached((PVOID)g_Cb0KernL2->Va, PAGE_SIZE);
        }
        ExFreePoolWithTag(g_Cb0KernL2, A740_POOL_TAG);
        g_Cb0KernL2 = NULL;
    }
    if (g_Cb0KernL1Va != NULL) {
        FreeContig36Cached((PVOID)g_Cb0KernL1Va, PAGE_SIZE);
        g_Cb0KernL1Va = NULL;
        g_Cb0KernL1Pa = 0ULL;
    }
}

/* GMU HFI + RSCC + PDC boot (Stage 5B) */
typedef struct { ULONG Iova, Pages, Off; } GMU_EXT;
/* SM8650 OPD2404 A750 GMU address map (matches ShengGmu/Linux): full 16MB ICACHE
 * 0x4000..0x01000000 (code + boot-copied .data/BSS at 0x100000/0x200000/0x300000),
 * dummy 0x60000000, log 0x60004000, HFI 0x60008000, debug 0x60400000. */
static const GMU_EXT kGmuExtents[5] = {
    { 0x00004000u, GMU_ICACHE_PAGES, 0u },
    { 0x60000000u,  4u, GMU_ICACHE_PAGES },
    { 0x60004000u,  4u, GMU_ICACHE_PAGES + 4u },
    { 0x60008000u,  4u, GMU_ICACHE_PAGES + 8u },
    { 0x60400000u,  7u, GMU_ICACHE_PAGES + 12u },
};
#define GMU_HFI_IOVA     0x60008000u
#define GMU_LOG_IOVA     0x60004000u
#define GMU_HFI_TABLE_DWORDS 210u
#define GMU_HFI_RING_DWORD_OFF 212u

/* AO host interrupt fatal bits: WDOG(0) | FENCE_ERR(3, before OOB live) | HOST_AHB_BUS_ERROR(5). */
#define A750_AO_FATAL_MASK ((1u << 0) | (1u << 3) | (1u << 5))

static VOID A750FormatHfiErrText(const ULONG * pkt, ULONG rcnt, CHAR out[65])
{
    for (ULONG k = 0u; k < 64u; k++) {
        ULONG w = 2u + (k >> 2);
        UCHAR c = (w < rcnt) ? (UCHAR)((pkt[w] >> ((k & 3u) * 8u)) & 0xFFu) : 0u;
        if (c == 0u) {
            for (ULONG z = k; z < 64u; z++) out[z] = '.';
            break;
        }
        out[k] = (c >= 0x20u && c < 0x7Fu) ? (CHAR)c : '.';
    }
    out[64] = 0;
}

/* Drain GMU Debug Queue (q2): F2H_MSG_ERR(100) 64-byte ASCII assertion text,
 * F2H_MSG_DEBUG(101), F2H_MSG_LOG_BLOCK(102). Always clears G2H bit2 (DBGQ). */
static ULONG A750DrainGmuDebugQueue(PCSTR label, volatile ULONG * hfiVa)
{
    volatile ULONG *qh2, *d2;
    ULONG r, w, nmsg = 0u;

    if (g_Gmu == NULL || hfiVa == NULL) return 0u;
    qh2 = hfiVa + 30u; /* qh[2] = hfi table dword 30 */
    d2 = hfiVa + GMU_HFI_RING_DWORD_OFF + 2048u;
    DmbSy();
    r = qh2[10]; w = qh2[11];
    if (r >= 1024u || w >= 1024u) {
        LogPrintSync("hw: GMU q2 %s bad r/w r=%u w=%u\n", label, r, w);
        W32(g_Gmu, GMU_G2H_INTR_CLEAR, 1u << 2);
        return 0u;
    }
    for (ULONG guard = 0u; guard < 32u && r != w; guard++) {
        ULONG rhdr = d2[r], rcnt = (rhdr >> 8) & 0xFFu, rpad = (rcnt + 3u) & ~3u;
        ULONG avail = (w - r) & 1023u;
        ULONG pkt[32];
        if (rcnt < 1u || rcnt > 32u || rpad > avail || rpad == 0u) {
            LogPrintSync("hw: GMU q2 %s corrupt rhdr=%08x r=%u w=%u avail=%u\n", label, rhdr, r, w, avail);
            break;
        }
        for (ULONG i = 0u; i < rcnt; i++) pkt[i] = d2[(r + i) & 1023u];
        DmbSy();
        qh2[10] = (r + rpad) & 1023u;
        DmbSy();
        r = (r + rpad) & 1023u;
        {
            ULONG id = rhdr & 0xFFu, type = (rhdr >> 16) & 0xFu, seq = (rhdr >> 20) & 0xFFFu;
            if (id == 100u) {
                ULONG err = (rcnt > 1u) ? pkt[1] : 0u;
                CHAR text[65];
                A750FormatHfiErrText(pkt, rcnt, text);
                LogPrintSync("hw: GMU q2 %s F2H_MSG_ERR seq=%u hdr=%08x err=%08x code_hi=%04x code_lo=%04x text=\"%s\"\n",
                             label, seq, rhdr, err, (err >> 16) & 0xFFFFu, err & 0xFFFFu, text);
            } else if (id == 101u) {
                CHAR text[65];
                A750FormatHfiErrText(pkt, rcnt, text);
                LogPrintSync("hw: GMU q2 %s F2H_MSG_DEBUG seq=%u hdr=%08x a=%08x b=%08x raw=%08x/%08x/%08x ascii=\"%s\"\n",
                             label, seq, rhdr, rcnt > 1u ? pkt[1] : 0u, rcnt > 2u ? pkt[2] : 0u,
                             rcnt > 2u ? pkt[2] : 0u, rcnt > 3u ? pkt[3] : 0u, rcnt > 4u ? pkt[4] : 0u, text);
            } else if (id == 102u) {
                LogPrintSync("hw: GMU q2 %s F2H_MSG_LOG_BLOCK seq=%u hdr=%08x start=%u stop=%u w3=%08x\n",
                             label, seq, rhdr, rcnt > 1u ? pkt[1] : 0u, rcnt > 2u ? pkt[2] : 0u,
                             rcnt > 3u ? pkt[3] : 0u);
            } else {
                LogPrintSync("hw: GMU q2 %s msg seq=%u type=%x id=%u hdr=%08x cnt=%u w1..4=%08x/%08x/%08x/%08x\n",
                             label, seq, type, id, rhdr, rcnt,
                             rcnt > 1u ? pkt[1] : 0u, rcnt > 2u ? pkt[2] : 0u,
                             rcnt > 3u ? pkt[3] : 0u, rcnt > 4u ? pkt[4] : 0u);
            }
            nmsg++;
        }
    }
    W32(g_Gmu, GMU_G2H_INTR_CLEAR, 1u << 2);
    if (nmsg != 0u) LogPrintSync("hw: GMU q2 %s drained=%u r=%u w=%u\n", label, nmsg, qh2[10], qh2[11]);
    return nmsg;
}

/* Dump the 16 KiB GMU Log Buffer (IOVA 0x60004000) as readable ASCII lines. */
static VOID A750LogGmuLogText(PCSTR label)
{
    const volatile UCHAR *base;
    const ULONG total = 4u * PAGE_SIZE;
    ULONG nz = 0u, lines = 0u, llen = 0u, lstart = 0u;
    CHAR line[161];

    if (g_GmuPoolVa == NULL) {
        LogPrintSync("hw: GMU %s logbuf unavailable\n", label);
        return;
    }
    base = (const volatile UCHAR *)g_GmuPoolVa + GMU_LOG_POOL_OFF;
    for (ULONG i = 0u; i < total; i += 4u) {
        if (*(const volatile ULONG *)(base + i) != 0u) nz++;
    }
    LogPrintSync("hw: GMU %s logbuf nz_dwords=%u size=%u\n", label, nz, total);
    for (ULONG pos = 0u; pos <= total; pos++) {
        UCHAR c = (pos < total) ? base[pos] : 0u;
        BOOLEAN printable = (c >= 0x20u && c < 0x7Fu);
        if (printable) {
            if (llen == 0u) lstart = pos;
            line[llen++] = (CHAR)c;
            if (llen == 160u) {
                line[160] = 0;
                LogPrintSync("hw: GMU log[%04x]: %s\n", lstart, line);
                lines++; llen = 0u;
                if (lines >= 128u) { LogPrintSync("hw: GMU log truncated at 128 lines\n"); return; }
            }
        } else if (llen != 0u) {
            if (llen >= 3u) {
                line[llen] = 0;
                LogPrintSync("hw: GMU log[%04x]: %s\n", lstart, line);
                lines++;
                if (lines >= 128u) { LogPrintSync("hw: GMU log truncated at 128 lines\n"); return; }
            }
            llen = 0u;
        }
    }
    if (lines == 0u) {
        for (ULONG row = 0u; row < 2u; row++) {
            const volatile ULONG * p = (const volatile ULONG *)(base + 32u * row);
            LogPrintSync("hw: GMU %s logbuf hex[%02x..%02x]=%08x/%08x/%08x/%08x/%08x/%08x/%08x/%08x\n",
                         label, 32u * row, 32u * row + 31u,
                         p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
        }
    }
}

/* Dump the GMU fault/status registers that survive a CM3 exception or HFI NMI,
 * then drain q2 debug messages and the GMU Log Buffer text. */
static VOID A750LogGmuDiag(PCSTR label, ULONG seq, ULONG msgId, volatile ULONG * hfiVa)
{
    ULONG g2h = R32(g_Gmu, GMU_G2H_INTR_INFO); /* GMU_GMU2HOST_INTR_INFO */
    ULONG log0 = 0u, log1 = 0u, log2 = 0u, log3 = 0u;
    ULONG q2r = (hfiVa != NULL) ? hfiVa[40] : 0u, q2w = (hfiVa != NULL) ? hfiVa[41] : 0u;
    if (g_GmuPoolVa != NULL) {
        const volatile ULONG * log = (const volatile ULONG *)((const volatile UCHAR *)g_GmuPoolVa + GMU_LOG_POOL_OFF);
        log0 = log[0]; log1 = log[1]; log2 = log[2]; log3 = log[3];
    }
    LogPrintSync("hw: HFI %s DIAG seq=%u msg=%u GMU2HOST_INTR_INFO=%08x cm3fault=%u rst=%08x hfi=%08x ao=%08x "
                 "busy=%08x init=%08x fwbusy=%08x cm3cfg=%08x gfxclk=%08x fence=%08x/%08x q2=%u/%u "
                 "gen0..7=%08x/%08x/%08x/%08x/%08x/%08x/%08x/%08x log0..3=%08x/%08x/%08x/%08x\n",
                 label, seq, msgId, g2h, (g2h & (1u << 15)) ? 1u : 0u,
                 R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                 R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), R32(g_Gmu, GMU_GPU_AO_CX_BUSY_STATUS),
                 R32(g_Gmu, GMU_CM3_FW_INIT_RESULT), R32(g_Gmu, GMU_CM3_FW_BUSY),
                 R32(g_Gmu, GMU_CM3_CFG), R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS),
                 R32(g_Gmu, GMU_AO_AHB_FENCE_CTRL), R32(g_Gmu, GMU_AO_AHB_FENCE_STATUS),
                 q2r, q2w,
                 R32(g_Gmu, GMU_GENERAL_0), R32(g_Gmu, GMU_GENERAL_0 + 4u),
                 R32(g_Gmu, GMU_GENERAL_0 + 8u), R32(g_Gmu, GMU_GENERAL_0 + 12u),
                 R32(g_Gmu, GMU_GENERAL_0 + 16u), R32(g_Gmu, GMU_GENERAL_0 + 20u),
                 R32(g_Gmu, GMU_GENERAL_0 + 24u), R32(g_Gmu, GMU_GENERAL_0 + 28u),
                 log0, log1, log2, log3);
    (void)A750DrainGmuDebugQueue(label, hfiVa);
    A750LogGmuLogText(label);
}

/* v1.2.4.0: under released-OOB Runtime IFPC, GMU AO FENCE_ERR (bit3) is a recoverable
 * artifact of the GMU probing a powered-collapsed GX domain; clear it and let HFI continue.
 * WDOG_BITE (bit0) and HOST_AHB_BUS_ERROR (bit5) remain fatal. Default OFF hides this path. */
static __inline ULONG HwAoFatalStatus(ULONG AoSt)
{
    /* v1.2.8.0 P1: FENCE_ERR bit3 is recoverable whenever IFPC is enabled or negotiated,
     * including boot stages 17/18 before OOB_GPU is released (old gate required
     * g_OobReleased so early GMU fence errors aborted HwProbeGmu). */
    if (g_RuntimeIfpcCfg && (g_IfpcEnabled || g_IfpcNegotiated) && (AoSt & (1u << 3)) != 0u) {
        W32(g_Gmu, GMU_AO_HOST_INTR_CLR, 1u << 3);
        DmbSy();
        InterlockedIncrement(&g_IfpcFenceErrCleared);
        AoSt &= ~(1u << 3);
    }
    return AoSt & A750_AO_FATAL_MASK;
}

static BOOLEAN HfiSendWait(volatile ULONG * hfiVa, ULONG seq, ULONG msgId,
                           const ULONG * pay, ULONG words, PCSTR label)
{
    volatile ULONG *qh0 = hfiVa + 6u, *qh1 = hfiVa + 18u;
    /* A750 HFI ring data starts at dword 212 (not 1024 like SM8550): q0=+212, q1=+212+1024. */
    volatile ULONG *d0 = hfiVa + GMU_HFI_RING_DWORD_OFF;
    volatile ULONG *d1 = hfiVa + GMU_HFI_RING_DWORD_OFF + 1024u;
    ULONG r0, w0, count = words + 1u, padded = (count + 3u) & ~3u, hdr;

    /* padA750HfiExchange: healthy + clear stale G2H bit0 before sending; drain any q2 text. */
    {
        ULONG preG2h = R32(g_Gmu, GMU_G2H_INTR_INFO);
        if ((preG2h & (1u << 15)) != 0u ||
            (R32(g_Gmu, GMU_CM3_SYSRESET) & 1u) != 0u ||
            (R32(g_Gmu, GMU_HFI_CTRL_STATUS) & 1u) == 0u ||
            HwAoFatalStatus(R32(g_Gmu, GMU_AO_HOST_INTR_STATUS)) != 0u) {
            LogPrintSync("hw: HFI %s pre-send unhealthy rst=%x hfi=%x g2h=%x ao=%x\n", label,
                         R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS), preG2h,
                         R32(g_Gmu, GMU_AO_HOST_INTR_STATUS));
            A750LogGmuDiag(label, seq, msgId, hfiVa);
            return FALSE;
        }
        if (preG2h & (1u << 2)) (void)A750DrainGmuDebugQueue(label, hfiVa);
        if (preG2h & 1u) W32(g_Gmu, GMU_G2H_INTR_CLEAR, 1u);
    }

    DmbSy();
    r0 = qh0[10]; w0 = qh0[11];
    if (r0 >= 1024u || w0 >= 1024u || ((r0 - w0 - 1u) & 1023u) < padded) {
        LogPrintSync("hw: HFI %s bad q0 r=%u w=%u words=%u\n", label, r0, w0, words);
        return FALSE;
    }
    hdr = (seq << 20) | (count << 8) | (msgId & 0xFFu);
    d0[w0] = hdr;
    for (ULONG i = 0; i < words; i++) d0[(w0 + 1u + i) & 1023u] = pay[i];
    for (ULONG i = count; i < padded; i++) d0[(w0 + i) & 1023u] = 0xFAFAFAFAu;
    DmbSy();
    qh0[11] = (w0 + padded) & 1023u;
    DmbSy();
    W32(g_Gmu, GMU_H2G_SET, 1u);

    for (ULONG poll = 0; poll < 5000u; poll++) {
        ULONG intrNow;
        DmbSy();
        intrNow = R32(g_Gmu, GMU_G2H_INTR_INFO);
        /* HFI_IRQ_CM3_FAULT_MASK (G2H bit15): abort instead of spinning the full timeout. */
        if ((intrNow & (1u << 15)) != 0u) {
            LogPrintSync("hw: HFI %s CM3_FAULT g2h bit15 set (r0=%u w0=%u r1=%u w1=%u)\n",
                         label, qh0[10], qh0[11], qh1[10], qh1[11]);
            A750LogGmuDiag(label, seq, msgId, hfiVa);
            return FALSE;
        }
        /* HFI_IRQ_DBGQ_MASK (G2H bit2): GMU printed to q2; drain/print immediately and clear bit2. */
        if ((intrNow & (1u << 2)) != 0u) {
            (void)A750DrainGmuDebugQueue(label, hfiVa);
        }
        /* Note: GMU_CM3_FW_INIT_RESULT progresses 0x100 -> 0x700 -> 0x900 during CORE_START on A750;
         * only G2H bit15 (HFI_IRQ_CM3_FAULT_MASK) above indicates a real CM3 fault. */
        ULONG r1 = qh1[10], w1 = qh1[11];
        if (r1 >= 1024u || w1 >= 1024u) {
            LogPrintSync("hw: HFI %s bad q1 r=%u w=%u\n", label, r1, w1);
            return FALSE;
        }
        if (r1 == w1) {
            DmbSy();
            /* GMU typically ACKs in 20-80 us; fast-poll first 2 ms to minimize g_HwLock hold time */
            StallUs((poll < 100u) ? 20u : 200u);
            continue;
        }
        ULONG rhdr = d1[r1], rcnt = (rhdr >> 8) & 0xFFu, rpad = (rcnt + 3u) & ~3u;
        ULONG pkt[32];
        if (rcnt < 2u || rcnt > 32u || rpad > ((w1 - r1) & 1023u)) {
            LogPrintSync("hw: HFI %s corrupt rhdr=%08x r=%u w=%u\n", label, rhdr, r1, w1);
            return FALSE;
        }
        for (ULONG i = 0; i < rcnt; i++) pkt[i] = d1[(r1 + i) & 1023u];
        DmbSy();
        qh1[10] = (r1 + rpad) & 1023u;
        DmbSy();
        if ((rhdr & 0xFFu) == 100u) {
            ULONG err = rcnt > 1u ? pkt[1] : 0u;
            CHAR text[65];
            A750FormatHfiErrText(pkt, rcnt, text);
            LogPrintSync("hw: HFI %s firmware error hdr=%08x err=%08x code=%04x/%04x text=\"%s\"\n",
                         label, rhdr, err, (err >> 16) & 0xFFFFu, err & 0xFFFFu, text);
            A750LogGmuDiag(label, seq, msgId, hfiVa);
            return FALSE;
        }
        if (rcnt < 3u || ((rhdr >> 16) & 0xFu) != 1u ||
            ((pkt[1] ^ hdr) & ~(1u << 19)) != 0u) {
            /* Not our reply (debug/unsolicited): advance and keep polling. */
            continue;
        }
        if (msgId == 11u) {
            ULONG fwStatus = (rcnt > 3u) ? pkt[3] : 0u;
            LogPrintSync("hw: HFI %s feature ACK hdr=%08x result=%08x status=%08x\n", label, rhdr,
                         pkt[2], fwStatus);
            /* v1.2.8.0 P1: previously pkt[3] != 0 was only logged, so a GMU-rejected
             * FEATURE_IFPC with result=0/status!=GMU_SUCCESS was accepted as ifpcAccepted. */
            if (pkt[2] != 0u || fwStatus != 0u) {
                LogPrintSync("hw: HFI %s feature rejected result=0x%08x status=0x%08x (status!=GMU_SUCCESS)\n",
                             label, pkt[2], fwStatus);
                A750LogGmuDiag(label, seq, msgId, hfiVa);
                return FALSE;
            }
        }
        if (pkt[2] != 0u) {
            LogPrintSync("hw: HFI %s err=0x%08x status=0x%08x\n", label, pkt[2], rcnt > 3u ? pkt[3] : 0u);
            A750LogGmuDiag(label, seq, msgId, hfiVa);
            return FALSE;
        }
        {
            ULONG intr = R32(g_Gmu, GMU_G2H_INTR_INFO);
            if (intr & (1u << 2)) (void)A750DrainGmuDebugQueue(label, hfiVa);
            if (intr & 1u) W32(g_Gmu, GMU_G2H_INTR_CLEAR, 1u);
            if ((intr & (1u << 15)) != 0u ||
                (R32(g_Gmu, GMU_CM3_SYSRESET) & 1u) != 0u || (R32(g_Gmu, GMU_HFI_CTRL_STATUS) & 1u) == 0u ||
                HwAoFatalStatus(R32(g_Gmu, GMU_AO_HOST_INTR_STATUS)) != 0u) {
                LogPrintSync("hw: HFI %s post-reply unhealthy rst=%x hfi=%x ao=%x g2h=%x\n",
                             label, R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                             R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), R32(g_Gmu, GMU_G2H_INTR_INFO));
                A750LogGmuDiag(label, seq, msgId, hfiVa);
                return FALSE;
            }
        }
        return TRUE;
    }
    LogPrintSync("hw: HFI %s timeout r0=%u w0=%u r1=%u w1=%u hfi=%08x intr=%08x\n",
             label, qh0[10], qh0[11], qh1[10], qh1[11],
             R32(g_Gmu, GMU_HFI_CTRL_STATUS), R32(g_Gmu, GMU_G2H_INTR_INFO));
    A750LogGmuDiag(label, seq, msgId, hfiVa);
    return FALSE;
}

/* A750/SM8650 AOSS QMP -> AOP GPU ACD request ("{class: gpu, res: acd, val: 0|1}"). */
static BOOLEAN SendAossGpuAcd(BOOLEAN Enable)
{
    const ULONG kAossQmpBase = 0x0C300000u, kIpccBase = 0x00406000u;
    const ULONG kDescMagic = 0x00u, kDescVersion = 0x04u;
    const ULONG kDescUcoreLink = 0x0Cu, kDescUcoreLinkAck = 0x10u;
    const ULONG kDescUcoreCh = 0x14u, kDescUcoreChAck = 0x18u;
    const ULONG kDescMcoreLink = 0x24u, kDescMcoreLinkAck = 0x28u;
    const ULONG kDescMcoreCh = 0x2Cu, kDescMcoreChAck = 0x30u;
    const ULONG kDescMcoreSize = 0x34u, kDescMcoreOff = 0x38u;
    volatile UCHAR *qmp = MapIo(kAossQmpBase, 0x400u);
    volatile UCHAR *ipcc = MapIo(kIpccBase, 0x1000u);
    BOOLEAN ok = FALSE;

    if (qmp == NULL || ipcc == NULL) {
        LogPrint("hw: ACD AOSS QMP map failed\n");
        return FALSE;
    }
    if (R32(qmp, kDescMagic) != 0x4D41494Cu || R32(qmp, kDescVersion) != 1u) {
        LogPrint("hw: ACD AOSS QMP bad magic/version %08x/%08x\n",
                 R32(qmp, kDescMagic), R32(qmp, kDescVersion));
        return FALSE;
    }
    ULONG mboxSize = R32(qmp, kDescMcoreSize);
    ULONG mboxOff  = R32(qmp, kDescMcoreOff);
    if (mboxSize < 64u || mboxSize > 0x400u || mboxOff < 0x3Cu || (mboxOff & 3u) ||
        mboxOff + mboxSize > 0x400u) {
        LogPrint("hw: ACD AOSS QMP bad mbox off=%u size=%u\n", mboxOff, mboxSize);
        return FALSE;
    }
    BOOLEAN alreadyOpen =
        R32(qmp, kDescMcoreLink) == 0x0000FFFFu &&
        R32(qmp, kDescMcoreLinkAck) == 0x0000FFFFu &&
        R32(qmp, kDescMcoreCh) == 0x0000FFFFu &&
        R32(qmp, kDescUcoreCh) == 0x0000FFFFu &&
        R32(qmp, kDescMcoreChAck) == 0x0000FFFFu;
    if (!alreadyOpen) {
        W32(qmp, kDescUcoreLinkAck, R32(qmp, kDescUcoreLink));
        W32(qmp, kDescMcoreLink, 0x0000FFFFu);
        DsbSy(); W32(ipcc, 0x0Cu, 0u); DsbSy();
        BOOLEAN rdy = FALSE;
        for (ULONG i = 0; i < 200u; i++) {
            if (R32(qmp, kDescMcoreLinkAck) == 0x0000FFFFu) { rdy = TRUE; break; }
            SleepMs(1u);
        }
        if (!rdy) { LogPrint("hw: ACD QMP link timeout\n"); return FALSE; }
        W32(qmp, kDescMcoreCh, 0x0000FFFFu);
        DsbSy(); W32(ipcc, 0x0Cu, 0u); DsbSy();
        rdy = FALSE;
        for (ULONG i = 0; i < 200u; i++) {
            if (R32(qmp, kDescUcoreCh) == 0x0000FFFFu) { rdy = TRUE; break; }
            SleepMs(1u);
        }
        if (!rdy) { LogPrint("hw: ACD QMP ucore_ch timeout\n"); return FALSE; }
        W32(qmp, kDescUcoreChAck, 0x0000FFFFu);
        DsbSy(); W32(ipcc, 0x0Cu, 0u); DsbSy();
        rdy = FALSE;
        for (ULONG i = 0; i < 200u; i++) {
            if (R32(qmp, kDescMcoreChAck) == 0x0000FFFFu) { rdy = TRUE; break; }
            SleepMs(1u);
        }
        if (!rdy) { LogPrint("hw: ACD QMP mcore_ch_ack timeout\n"); return FALSE; }
    }
    for (ULONG i = 0; i < 50u && R32(qmp, mboxOff) != 0u; i++) SleepMs(1u);
    if (R32(qmp, mboxOff) != 0u) {
        LogPrint("hw: ACD QMP mbox busy\n");
        return FALSE;
    }
    UCHAR buf[96];
    RtlZeroMemory(buf, sizeof(buf));
    const char *msg = Enable ? "{class: gpu, res: acd, val: 1}" : "{class: gpu, res: acd, val: 0}";
    ULONG rawLen = (ULONG)strlen(msg);
    RtlCopyMemory(buf, msg, rawLen);
    ULONG msgLen = (mboxSize >= 100u) ? 96u : 32u;
    for (ULONG off = 0; off < msgLen; off += 4u) {
        ULONG word = (ULONG)buf[off] | ((ULONG)buf[off + 1u] << 8) |
                     ((ULONG)buf[off + 2u] << 16) | ((ULONG)buf[off + 3u] << 24);
        W32(qmp, mboxOff + 4u + off, word);
    }
    DsbSy();
    W32(qmp, mboxOff, msgLen);
    W32(ipcc, 0x0Cu, 0u);
    DsbSy();
    for (ULONG i = 0; i < 200u; i++) {
        if (R32(qmp, mboxOff) == 0u) { ok = TRUE; break; }
        SleepMs(1u);
    }
    if (!ok) {
        W32(qmp, mboxOff, 0u);
        DsbSy();
        LogPrint("hw: ACD QMP ack timeout (enable=%u)\n", Enable ? 1u : 0u);
    } else {
        LogPrint("hw: ACD AOSS QMP val=%u acked\n", Enable ? 1u : 0u);
    }
    return ok;
}

/* HFI 2.6.1 AdrenoHfiArcVotes: build packed (primary<<16 | secondary_index<<8 | primary_index). */
/* Vendor gen7 setup_volt_dependency_tbl(): trim zero padding, pick first primary vlvl
 * >= requested level (fail if none), then secondary index first with vlvl >= the
 * RESOLVED primary vlvl (clamp to last trimmed secondary entry). */
static BOOLEAN A750ArcVotes(const ULONG *Levels, ULONG Count, const CMD_DB_ARC *Primary,
                            const CMD_DB_ARC *Secondary, uint32_t *Votes)
{
    ULONG priN, secN;
    if (Levels == NULL || Votes == NULL || Primary == NULL || Secondary == NULL || Count == 0u) return FALSE;
    priN = Primary->Bytes >> 1;
    secN = Secondary->Bytes >> 1;
    while (priN > 1u && Primary->Vlvls[priN - 1u] == 0u) priN--;
    while (secN > 1u && Secondary->Vlvls[secN - 1u] == 0u) secN--;
    if (priN == 0u || secN == 0u) return FALSE;
    for (ULONG i = 0; i < Count; i++) {
        ULONG p = 0, sec = 0;
        USHORT resolved;
        while (p < priN && Primary->Vlvls[p] < Levels[i]) p++;
        if (p >= priN) return FALSE;
        resolved = Primary->Vlvls[p];
        for (ULONG j = 0; j < secN; j++) {
            if (Secondary->Vlvls[j] >= resolved || (j + 1u) == secN) { sec = j; break; }
        }
        Votes[i] = ((uint32_t)resolved << 16) |
                   ((uint32_t)(sec & 0xFFu) << 8) | (uint32_t)(p & 0xFFu);
    }
    return TRUE;
}

/* v1.1.0.0 staged bring-up gate:
 * HKLM\SYSTEM\CurrentControlSet\Services\Adreno750\Parameters\GmuStageMax (DWORD)
 *   0 = skip all GPU/GMU/SMMU MMIO, 1 = clocks/CX_AXI only, 2 = +SMMU identity,
 *   3 = +GMU FW/CM3/HFI_INIT, 4 = +HFI/OOB/GX, 5 = +ZAP/SQE/AQE (default). */
static ULONG HwReadGmuStageMax(VOID)
{
    UNICODE_STRING path, name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG len = 0, v = 5u;
    UCHAR buf[32];
    PKEY_VALUE_PARTIAL_INFORMATION pi = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Adreno750\\Parameters");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) {
        RtlInitUnicodeString(&name, L"GmuStageMax");
        if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, buf, sizeof(buf), &len)) &&
            pi->Type == REG_DWORD && pi->DataLength == sizeof(ULONG)) {
            RtlCopyMemory(&v, pi->Data, sizeof(v));
        }
        ZwClose(key);
    }
    if (v > 5u) v = 5u;
    return v;
}

/* v1.2.4.0 Runtime IFPC opt-in gate:
 * HKLM\SYSTEM\CurrentControlSet\Services\Adreno750\Parameters\EnableRuntimeIfpc (DWORD)
 *   0 / absent = OFF (default; exact v1.2.3.0 behavior: FEATURE_IFPC skipped, OOB_GPU held)
 *   1 = enable Runtime IFPC when GMU accepts FEATURE_IFPC {9,1,0x1680}. */
static ULONG HwReadEnableRuntimeIfpc(VOID)
{
    UNICODE_STRING path, name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG len = 0, v = 0u;
    UCHAR buf[32];
    PKEY_VALUE_PARTIAL_INFORMATION pi = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\Adreno750\\Parameters");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) {
        RtlInitUnicodeString(&name, L"EnableRuntimeIfpc");
        if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, buf, sizeof(buf), &len)) &&
            pi->Type == REG_DWORD && pi->DataLength == sizeof(ULONG)) {
            RtlCopyMemory(&v, pi->Data, sizeof(v));
        }
        ZwClose(key);
    }
    return (v != 0u) ? 1u : 0u;
}

/* v1.2.8.0 P1: GBIF QSB/HALT writes (KGSL 0x3C03..0x3C06/0x3C45) touch GX; only issue
 * them when GX is actually powered. UEFI handoff leaves GDSC/clock on (GDSCR bit31), and
 * after OOB_GPU GMU sets GX_CFG_GDSCR bit16. Otherwise defer to stage19. */
static BOOLEAN HwGxAccessibleRaw(VOID)
{
    if (g_Kgsl == NULL || g_Gpucc == NULL) return FALSE;
    ULONG cfg = R32(g_Gpucc, GPUCC_GX_CFG_GDSCR);
    ULONG gds = R32(g_Gpucc, GPUCC_GX_GDSCR);
    if (cfg == 0xFFFFFFFFu) return FALSE;
    if ((cfg & (1u << 16)) != 0u) return TRUE;
    if (gds != 0xFFFFFFFFu && (gds & 0x80000000u) != 0u) return TRUE;
    return FALSE;
}

static BOOLEAN HwProgramGbifLocked(PCSTR Phase)
{
    if (!HwGxAccessibleRaw()) {
        LogPrintSync("hw: GBIF QSB/HALT deferred (%s): GX not powered gx_cfg=%08x gx_gds=%08x\n",
                     Phase,
                     g_Gpucc ? R32(g_Gpucc, GPUCC_GX_CFG_GDSCR) : 0xFFFFFFFFu,
                     g_Gpucc ? R32(g_Gpucc, GPUCC_GX_GDSCR) : 0xFFFFFFFFu);
        return FALSE;
    }
    for (ULONG qi = 0u; qi < 4u; qi++) KgslW32(0x3C03u + qi, 0x00071620u);
    KgslW32(0x3C45u, 0u);
    DsbSy();
    (void)KgslR32(0x3C45u);
    (void)KgslR32(0x3C46u);
    LogPrintSync("hw: GBIF QSB/HALT programmed (%s): QSB=%08x/%08x/%08x/%08x GBIF_HALT=%08x ACK=%08x\n",
                 Phase,
                 KgslR32(0x3C03u), KgslR32(0x3C04u), KgslR32(0x3C05u), KgslR32(0x3C06u),
                 KgslR32(0x3C45u), KgslR32(0x3C46u));
    return TRUE;
}

/* v1.2.8.0 P0-2: clear all OOB/IFPC boot flags on any stage17/18/19 failure so a stale
 * g_OobHeld=TRUE can never bypass HwStartLocked's pre-ProgramA740 guards. */
static VOID HwIfpcResetOobFlags(VOID)
{
    g_OobHeld = FALSE;
    g_OobReleased = FALSE;
    g_IfpcNegotiated = FALSE;
    g_IfpcEnabled = FALSE;
}

static BOOLEAN BootPowerAndGmuLocked(PUCHAR fwBuf)
{
    ULONG fwLen = 0, br, cxGds, off = 0, fwMaskVal = 0, fwVer = 0;
    volatile ULONGLONG *ptL1, *ptL2Lo, *ptL2Hi;
    volatile UCHAR * dataVa;
    volatile ULONG * hfiVa;
    ULONG hfiMsg[160];
    BOOLEAN gbifDeferred = FALSE;

    ULONG stageMax = HwReadGmuStageMax();
    g_RuntimeIfpcCfg = (HwReadEnableRuntimeIfpc() != 0u);
    g_IfpcNegotiated = FALSE;
    g_OobHeld = FALSE;
    g_OobReleased = FALSE;
    LogPrintSync("hw: [gate] entry GmuStageMax=%u (0=skip,1=clk/CX_AXI,2=+SMMU,3=+GMU/CM3,4=+HFI/OOB/GX,5=+ZAP/SQE/AQE) EnableRuntimeIfpc=%u\n",
                 stageMax, g_RuntimeIfpcCfg ? 1u : 0u);
    if (stageMax == 0u) {
        LogPrintSync("hw: [gate] stage0 SKIP all GPU/GMU/SMMU MMIO (display/handoff safe path)\n");
        return FALSE;
    }
    /* v1.0.4.0 hard gate: never touch GPU MMIO from the KMDOD safe display-only path. */
    if (g_SafeDisplayPassthrough && !g_ForceGmuProbeOnce) {
        LogPrintSync("hw: BootPowerAndGmuLocked ABORTED in KMDOD safe mode (no GPU MMIO)\n");
        return FALSE;
    }
    LogPrintSync("hw: stage 0 BootPowerAndGmuLocked entry\n");
    LogPrintSync("hw: [gate] stage1 begin clocks/CX_AXI\n");

    g_CmdDb  = MapIo(PA_CMD_DB, SZ_CMD_DB);
    g_Rsc    = MapIo(PA_APPS_RSC_DRV2, SZ_APPS_RSC_DRV2);
    g_Gcc    = MapIo(PA_GCC, SZ_GCC);
    g_Gpucc  = MapIo(PA_GPUCC, SZ_GPUCC);
    if (!g_CmdDb || !g_Gcc || !g_Gpucc) {
        LogPrintSync("hw: map basic blocks failed cmdDb=%p gcc=%p gpucc=%p\n", g_CmdDb, g_Gcc, g_Gpucc);
        return FALSE;
    }

    {
        ULONG gccBcr = R32(g_Gcc, GCC_GPU_BCR);
        if (gccBcr == 0xFFFFFFFFu) {
            LogPrintSync("hw: stage1 GCC map invalid bcr=%08x cfg=%08x vote52000=%08x vote52020=%08x\n",
                         gccBcr, R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR),
                         R32(g_Gcc, GCC_APCS_CLK_BR_ENA_VOTE), R32(g_Gcc, GCC_APCS_GPLL_ENA_VOTE));
            return FALSE;
        }
        if ((gccBcr & 1u) != 0u) {
            LogPrintSync("hw: stage1 GCC_GPU_BCR asserted=%08x -> deassert bit0\n", gccBcr);
            W32(g_Gcc, GCC_GPU_BCR, gccBcr & ~1u);
            DsbSy();
            if (!PollReg(g_Gcc, GCC_GPU_BCR, 1u, 0u, 1000u)) {
                LogPrintSync("hw: stage1 GCC_GPU_BCR deassert timeout bcr=%08x cfg=%08x\n",
                             R32(g_Gcc, GCC_GPU_BCR), R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR));
                return FALSE;
            }
            LogPrintSync("hw: stage1 GCC_GPU_BCR deasserted bcr=%08x\n", R32(g_Gcc, GCC_GPU_BCR));
        }
    }

    if (g_Rsc != NULL) {
        /* PadA750RpmhObserve.inc: activate only cx.lvl + mx.lvl at proxy 0x180 on TCS0. */
        (void)A750RpmhActivateProxy();
        SleepMs(2u);
    }

    /* SM8650: gcc_gpll0 enable vote is 0x52020 BIT(0) (SM8550 was 0x52018).
     * On cold boot GPLL0/GPU branches are unvoted, so bring GPLL0 up and lock
     * before enabling GCC_GPU_CFG_AHB_CBCR (0x71004), otherwise CLK_OFF stays 1. */
    {
        ULONG gVote = R32(g_Gcc, GCC_APCS_GPLL_ENA_VOTE);
        ULONG gMode = R32(g_Gcc, GCC_GPLL0_MODE);
        ULONG gUser = R32(g_Gcc, GCC_GPLL0_USER_CTL);
        if (gVote == 0xFFFFFFFFu || gMode == 0xFFFFFFFFu || gUser == 0xFFFFFFFFu) {
            LogPrintSync("hw: stage1 GPLL0 map invalid mode=%08x op=%08x l=%08x alpha=%08x user=%08x vote52020=%08x vote52018=%08x\n",
                         gMode, R32(g_Gcc, GCC_GPLL0_OPMODE), R32(g_Gcc, GCC_GPLL0_L_VAL),
                         R32(g_Gcc, GCC_GPLL0_ALPHA_VAL), gUser, gVote, R32(g_Gcc, 0x52018u));
            return FALSE;
        }
        if ((gVote & 1u) == 0u) {
            W32(g_Gcc, GCC_APCS_GPLL_ENA_VOTE, gVote | 1u);
            DsbSy();
            StallUs(10u);
        }
        if ((gUser & (1u << 25)) == 0u) {
            /* Non-FSM LUCID_OLE: mirror clk_alpha_pll_lucid_evo_enable(). */
            if ((gMode & 0x80000000u) == 0u) {
                W32(g_Gcc, GCC_GPLL0_MODE, gMode | (1u << 2)); /* RESET_N */
                W32(g_Gcc, GCC_GPLL0_OPMODE, 1u);              /* RUN */
                LogPrintSync("hw: stage1 GPLL0 manual bring-up mode=%08x user=%08x\n", gMode, gUser);
            }
            if (!PollReg(g_Gcc, GCC_GPLL0_MODE, 0x80000000u, 0x80000000u, 2000u)) {
                LogPrintSync("hw: stage1 GPLL0 lock timeout mode=%08x op=%08x l=%08x alpha=%08x user=%08x vote52020=%08x vote57020=%08x vote52018=%08x\n",
                             R32(g_Gcc, GCC_GPLL0_MODE), R32(g_Gcc, GCC_GPLL0_OPMODE),
                             R32(g_Gcc, GCC_GPLL0_L_VAL), R32(g_Gcc, GCC_GPLL0_ALPHA_VAL),
                             R32(g_Gcc, GCC_GPLL0_USER_CTL), R32(g_Gcc, GCC_APCS_GPLL_ENA_VOTE),
                             R32(g_Gcc, 0x57020u), R32(g_Gcc, 0x52018u));
                return FALSE;
            }
            gMode = R32(g_Gcc, GCC_GPLL0_MODE);
            gUser = R32(g_Gcc, GCC_GPLL0_USER_CTL);
            if ((gUser & 0x7u) != 0x7u) W32(g_Gcc, GCC_GPLL0_USER_CTL, gUser | 0x7u);
            if ((gMode & 1u) == 0u) W32(g_Gcc, GCC_GPLL0_MODE, gMode | 1u);
        } else if (!PollReg(g_Gcc, GCC_GPLL0_MODE, 0x80000000u, 0x80000000u, 2000u)) {
            LogPrintSync("hw: stage1 GPLL0 FSM lock timeout mode=%08x op=%08x l=%08x alpha=%08x user=%08x vote52020=%08x vote57020=%08x vote52018=%08x\n",
                         R32(g_Gcc, GCC_GPLL0_MODE), R32(g_Gcc, GCC_GPLL0_OPMODE),
                         R32(g_Gcc, GCC_GPLL0_L_VAL), R32(g_Gcc, GCC_GPLL0_ALPHA_VAL),
                         R32(g_Gcc, GCC_GPLL0_USER_CTL), R32(g_Gcc, GCC_APCS_GPLL_ENA_VOTE),
                         R32(g_Gcc, 0x57020u), R32(g_Gcc, 0x52018u));
            return FALSE;
        }
        LogPrintSync("hw: stage1 GPLL0 locked mode=%08x user=%08x vote52020=%08x\n",
                     R32(g_Gcc, GCC_GPLL0_MODE), R32(g_Gcc, GCC_GPLL0_USER_CTL),
                     R32(g_Gcc, GCC_APCS_GPLL_ENA_VOTE));
    }

    br = R32(g_Gcc, GCC_APCS_CLK_BR_ENA_VOTE);
    if (br == 0xFFFFFFFFu) {
        LogPrintSync("hw: stage1 APCS clock branch vote map invalid br=%08x gpll0=%08x\n",
                     br, R32(g_Gcc, GCC_GPLL0_MODE));
        return FALSE;
    }
    if ((br & 0x00018000u) != 0x00018000u) {
        W32(g_Gcc, GCC_APCS_CLK_BR_ENA_VOTE, br | 0x00018000u);
        DsbSy();
        StallUs(10u);
    }
    if (!EnableBranch(g_Gcc, GCC_GPU_CFG_AHB_CBCR, TRUE, FALSE)) {
        LogPrintSync("hw: stage1 GCC_GPU_CFG_AHB enable timeout cfg=%08x bcr=%08x vote52000=%08x gpll0_mode=%08x gpll0_user=%08x\n",
                     R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR), R32(g_Gcc, GCC_GPU_BCR),
                     R32(g_Gcc, GCC_APCS_CLK_BR_ENA_VOTE), R32(g_Gcc, GCC_GPLL0_MODE),
                     R32(g_Gcc, GCC_GPLL0_USER_CTL));
        return FALSE;
    }
    if ((R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR) & 0x80000000u) != 0u) {
        LogPrintSync("hw: stage1 GCC_GPU_CFG_AHB hw-gated live cfg=%08x (HW_CTL=1, CLK_OFF ignored until CX on)\n",
                     R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR));
    }

    cxGds = R32(g_Gpucc, GPUCC_CX_GDSCR);
    if (cxGds & 1u) {
        W32(g_Gpucc, GPUCC_CX_GDSCR, cxGds & ~1u);
        StallUs(2u);
    }
    if (!PollReg(g_Gpucc, GPUCC_CX_GDSC_HW_CTRL, 0x80000000u, 0x80000000u, 2000u) &&
        !PollReg(g_Gpucc, GPUCC_CX_GDSCR, 0x80000000u, 0x80000000u, 2000u)) {
        LogPrintSync("hw: GPUCC_CX_GDSC timeout gds=%08x hw=%08x cx_bcr=%08x gcc_cfg=%08x\n",
                     R32(g_Gpucc, GPUCC_CX_GDSCR), R32(g_Gpucc, GPUCC_CX_GDSC_HW_CTRL),
                     R32(g_Gpucc, GPUCC_CX_BCR), R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR));
        return FALSE;
    }
    {
        ULONG cxBcr = R32(g_Gpucc, GPUCC_CX_BCR);
        if (cxBcr != 0xFFFFFFFFu && (cxBcr & 1u) != 0u) {
            W32(g_Gpucc, GPUCC_CX_BCR, cxBcr & ~1u);
            StallUs(5u);
        }
        LogPrintSync("hw: CX GDSC on gds=%08x hw=%08x bcr=%08x\n",
                     R32(g_Gpucc, GPUCC_CX_GDSCR), R32(g_Gpucc, GPUCC_CX_GDSC_HW_CTRL),
                     R32(g_Gpucc, GPUCC_CX_BCR));
    }

    /* SM8650 stock A750 sequence (PadA750SmmuObserve / PadA750GmuClocks):
     * CXO_AON+DEMET first, GCC GPU branches, HUB RCG/HUB_AON, HLOS SMMU vote, AHB,
     * then PLL1 -> GMU RCG -> CXO -> CX_GMU. Do not gate on SM8550-only CX_FF/CRC/MEMNOC.
     * Note: CXO_AON/HUB_AON/AHB are voted branches whose bit0 vote reads back 0
     * while CLK_OFF(bit31)=0; EnableBranch/CbcrLive accept either CLK_OFF=0 or
     * HW_CTL=1 hardware-gated live state. GPUCC AHB (0x911C) is BRANCH_HALT_DELAY
     * in Linux gpucc-sm8650.c, so no CLK_OFF wait is required. */
    (void)EnableBranch(g_Gpucc, GPUCC_CXO_AON_CBCR, FALSE, FALSE);
    (void)EnableBranch(g_Gpucc, GPUCC_DEMET_CBCR, FALSE, FALSE);
    StallUs(10u);
    (void)EnableBranch(g_Gcc, GCC_GPU_MEMNOC_GFX_CBCR, TRUE, FALSE);
    (void)EnableBranch(g_Gcc, GCC_GPU_SNOC_DVM_GFX_CBCR, FALSE, TRUE);
    (void)EnableBranch(g_Gcc, GCC_DDRSS_GPU_AXI_CBCR, FALSE, TRUE);

    if (!ProgramRcg(g_Gpucc, GPUCC_HUB_RCG_CMD, (5u << 8) | 5u | 0x00100000u))
        LogPrint("hw: HUB RCG config failed cmd=%08x cfg=%08x\n",
                 R32(g_Gpucc, GPUCC_HUB_RCG_CMD), R32(g_Gpucc, GPUCC_HUB_RCG_CMD + 4u));
    if (!EnableBranch(g_Gpucc, GPUCC_HUB_AON_CBCR, FALSE, FALSE))
        LogPrint("hw: HUB_AON enable timeout rcg=%08x hub=%08x\n",
                 R32(g_Gpucc, GPUCC_HUB_RCG_CMD + 4u), R32(g_Gpucc, GPUCC_HUB_AON_CBCR));
    if (!EnableBranch(g_Gpucc, GPUCC_HLOS1_VOTE_SMMU_CBCR, FALSE, FALSE))
        LogPrint("hw: HLOS SMMU vote timeout val=%08x\n", R32(g_Gpucc, GPUCC_HLOS1_VOTE_SMMU_CBCR));
    if (!EnableBranch(g_Gpucc, GPUCC_AHB_CBCR, FALSE, TRUE))
        LogPrint("hw: GPUCC AHB enable timeout val=%08x\n", R32(g_Gpucc, GPUCC_AHB_CBCR));

    /* SM8650 A750 GMU PLL1: L=0x1B alpha=0x1555 (PLL0 is not programmed by A750 stock). */
    if (!ConfigLucidPll(GPUCC_PLL1_BASE, 0x1Bu, 0x1555u, TRUE))
        LogPrint("hw: GMU PLL1 config failed mode=%08x op=%08x l=%08x alpha=%08x\n",
                 R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_MODE),
                 R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_OPMODE),
                 R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_L_VAL),
                 R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_ALPHA_VAL));
    if (!ProgramRcg(g_Gpucc, GPUCC_GMU_RCG_CMD, (3u << 8) | 3u | 0x00100000u))
        LogPrint("hw: GMU RCG config failed cmd=%08x cfg=%08x\n",
                 R32(g_Gpucc, GPUCC_GMU_RCG_CMD), R32(g_Gpucc, GPUCC_GMU_RCG_CMD + 4u));
    (void)EnableBranch(g_Gpucc, GPUCC_CXO_CBCR, FALSE, FALSE);
    (void)EnableBranch(g_Gpucc, GPUCC_CX_GMU_CBCR, FALSE, FALSE);

    /* A750: do NOT pre-enable GX GDSCR from CPU; GMU powers GX after OOB. */
    StallUs(10u);
    SleepMs(1u);
    if (!CxAxiGateOpen()) {
        LogPrintSync("hw: CX AXI gate failed to open gcc_bcr=%08x cfg=%08x gpll0=%08x vote52000=%08x vote52020=%08x cx_bcr=%08x gds=%08x hw=%08x ahb=%08x hlos=%08x hub=%08x cxo=%08x cxgmu=%08x\n",
                     R32(g_Gcc, GCC_GPU_BCR), R32(g_Gcc, GCC_GPU_CFG_AHB_CBCR),
                     R32(g_Gcc, GCC_GPLL0_MODE), R32(g_Gcc, GCC_APCS_CLK_BR_ENA_VOTE),
                     R32(g_Gcc, GCC_APCS_GPLL_ENA_VOTE), R32(g_Gpucc, GPUCC_CX_BCR),
                     R32(g_Gpucc, GPUCC_CX_GDSCR), R32(g_Gpucc, GPUCC_CX_GDSC_HW_CTRL),
                     R32(g_Gpucc, GPUCC_AHB_CBCR), R32(g_Gpucc, GPUCC_HLOS1_VOTE_SMMU_CBCR),
                     R32(g_Gpucc, GPUCC_HUB_AON_CBCR), R32(g_Gpucc, GPUCC_CXO_CBCR),
                     R32(g_Gpucc, GPUCC_CX_GMU_CBCR));
        return FALSE;
    }
    LogPrintSync("hw: stage 1 CX AXI gate open ahb=%08x hlos=%08x hub=%08x cxo=%08x cxgmu=%08x gmu_rcg=%08x\n",
                 R32(g_Gpucc, GPUCC_AHB_CBCR), R32(g_Gpucc, GPUCC_HLOS1_VOTE_SMMU_CBCR),
                 R32(g_Gpucc, GPUCC_HUB_AON_CBCR), R32(g_Gpucc, GPUCC_CXO_CBCR),
                 R32(g_Gpucc, GPUCC_CX_GMU_CBCR), R32(g_Gpucc, GPUCC_GMU_RCG_CMD + 4u));
    LogPrintSync("hw: [gate] stage1 end clocks/CX_AXI OK\n");
    if (stageMax <= 1u) {
        LogPrintSync("hw: [gate] GmuStageMax=%u stop after stage1 (clocks/CX_AXI)\n", stageMax);
        return FALSE;
    }
    LogPrintSync("hw: [gate] stage2 begin SMMU clock settle (+1100ms per PadA750SmmuObserve)\n");
    SleepMs(1100u); /* PadA750SmmuObserve: required before first KGSL-SMMU read on SM8650 */

    g_Gmu    = MapIo(PA_GMU_CORE, SZ_GMU_CORE);
    g_CxMisc = MapIo(PA_CX_MISC, SZ_CX_MISC);
    g_Rscc   = MapIo(PA_RSCC, SZ_RSCC);
    g_Pdc    = MapIo(PA_GMU_PDC, SZ_GMU_PDC);
    g_Smmu   = MapIo(PA_KGSL_SMMU, SZ_KGSL_SMMU);
    g_Tsens2 = MapIo(PA_TSENS2, SZ_TSENS2);
    if (g_Kgsl == NULL) g_Kgsl = MapIo(PA_KGSL, SZ_KGSL);
    if (!g_Gmu || !g_CxMisc || !g_Rscc || !g_Pdc || !g_Smmu || !g_Tsens2 || !g_Kgsl) {
        LogPrintSync("hw: map GPU blocks failed gmu=%p cxmisc=%p rscc=%p pdc=%p smmu=%p tsens=%p kgsl=%p\n",
                     g_Gmu, g_CxMisc, g_Rscc, g_Pdc, g_Smmu, g_Tsens2, g_Kgsl);
        return FALSE;
    }
    /* v1.0.4.0 safety: verify the KGSL SMMU identity and clean global fault state from
     * the verified SM8650 observation before touching any SMMU/GMU register. If clocks/power
     * or physical base are wrong, reads return 0/0xFFFFFFFF and we abort with no writes. */
    {
        ULONG id0 = R32(g_Smmu, 0x20u), id1 = R32(g_Smmu, 0x24u), id2 = R32(g_Smmu, 0x28u);
        ULONG gfsr = R32(g_Smmu, 0x48u);
        if (id0 != 0x4c017e18u || id1 != 0x40000016u || id2 != 0x00005511u || gfsr != 0u) {
            LogPrintSync("hw: SMMU ID/Fault mismatch id=%08x/%08x/%08x gfsr=%08x -> abort before writes\n",
                         id0, id1, id2, gfsr);
            return FALSE;
        }
        LogPrintSync("hw: stage 2 SMMU identity OK (%08x/%08x/%08x gfsr=0)\n", id0, id1, id2);
    }
    LogPrintSync("hw: [gate] stage2 end SMMU identity OK\n");
    if (stageMax <= 2u) {
        LogPrintSync("hw: [gate] GmuStageMax=%u stop after stage2 (SMMU)\n", stageMax);
        return FALSE;
    }
    LogPrintSync("hw: [gate] stage3 begin GMU firmware/CM3\n");
    {
        ULONG rst0 = R32(g_Gmu, GMU_CM3_SYSRESET);
        ULONG cb10 = R32(g_Smmu, CB1_OFF);
        ULONG hfi0 = R32(g_Gmu, GMU_HFI_CTRL_STATUS);
        LogPrintSync("hw: stage 3 pre-state rst=%x cb1=%x hfi=%x\n", rst0, cb10, hfi0);
        /* SM8650 offsets verified against ShengGmuSource.h:
         *   GMU_CM3_SYSRESET           0x16000 = 0x1f800*4 - 0x68000
         *   GMU_HFI_CTRL_STATUS        0x16600 = 0x1f980*4 - 0x68000
         * rst=1 is the active CM3 reset-hold state (normal at cold boot/reload).
         * hfi bit0=1 is a sticky HFI-ready latch left by the previous owner
         * (XBL/ABL display init or our own HwStopLocked, which only asserts
         * CM3 reset and does not power-collapse CX). CM3 reset does not clear
         * it, so it is NOT a precondition/fault: explicitly hold reset, drop
         * HFI_INIT to 0 for a fresh rising edge, and reload TCM/queues from scratch.
         * CB1 may also be active after an unclean reload; stage 7 disables and
         * reprograms it before use, so it is informational only. */
        if ((rst0 & 1u) == 0u) {
            W32(g_Gmu, GMU_CM3_SYSRESET, 1u);
            DsbSy();
            StallUs(5u);
        }
        W32(g_Gmu, GMU_HFI_INIT, 0u);
        DsbSy();
        if (!PollReg(g_Gmu, GMU_CM3_SYSRESET, 1u, 1u, 1000u)) {
            LogPrintSync("hw: stage 3 CM3 reset-hold timeout rst=%x cb1=%x hfi=%x\n",
                         R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Smmu, CB1_OFF),
                         R32(g_Gmu, GMU_HFI_CTRL_STATUS));
            return FALSE;
        }
    }
    {
        ULONG tcmRet = R32(g_CxMisc, CX_MISC_TCM_RET_CNTL);
        LogPrintSync("hw: stage 3 pre-load clean tcm_ret=%u cb1=%x hfi=%x rst=%x\n", tcmRet,
                     R32(g_Smmu, CB1_OFF), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                     R32(g_Gmu, GMU_CM3_SYSRESET));
        if (tcmRet != 0u) {
            W32(g_CxMisc, CX_MISC_TCM_RET_CNTL, 0u);
            StallUs(2u);
        }
    }

    if (!ReadFwPair(L"\\??\\C:\\Windows\\System32\\drivers\\adreno750\\gmu_gen70900.bin",
                    L"\\??\\C:\\Users\\Public\\gmu_gen70900.bin",
                    fwBuf, 131072u, &fwLen)) {
        LogPrintSync("hw: missing gmu_gen70900.bin\n");
        return FALSE;
    }
    LogPrintSync("hw: stage 4 GMU fw file len=%x\n", fwLen);

    g_GmuPoolVa = AllocContig36(GMU_POOL_PAGES * PAGE_SIZE, &g_GmuPoolPa);
    if (g_GmuPoolVa == NULL || g_GmuPoolPa == 0u || (g_GmuPoolPa & (PAGE_SIZE - 1u)) != 0u ||
        g_GmuPoolPa + (ULONGLONG)GMU_POOL_PAGES * PAGE_SIZE > (1ULL << 36)) {
        LogPrintSync("hw: GMU pool alloc invalid va=%p pa=%llx pages=%u\n",
                     g_GmuPoolVa, g_GmuPoolPa, GMU_POOL_PAGES);
        return FALSE;
    }
    LogPrintSync("hw: stage 5 GMU pool va=%p pa=%llx pages=%u\n", g_GmuPoolVa, g_GmuPoolPa, GMU_POOL_PAGES);

    ptL1   = (volatile ULONGLONG *)((PUCHAR)g_GmuPoolVa + 0x0000u);
    ptL2Lo = (volatile ULONGLONG *)((PUCHAR)g_GmuPoolVa + 0x1000u);
    ptL2Hi = (volatile ULONGLONG *)((PUCHAR)g_GmuPoolVa + 0x2000u);
    {
        ptL1[0] = (g_GmuPoolPa + 0x1000ULL) | 3ULL;
        ptL1[1] = (g_GmuPoolPa + 0x2000ULL) | 3ULL;
        for (ULONG i = 0; i < 8u; i++) {
            ptL2Lo[i] = (g_GmuPoolPa + (ULONGLONG)(3u + i) * PAGE_SIZE) | 3ULL;
        }
        ptL2Hi[256] = (g_GmuPoolPa + 11ULL * PAGE_SIZE) | 3ULL; /* 0x60000000..0x601FFFFF */
        ptL2Hi[258] = (g_GmuPoolPa + 12ULL * PAGE_SIZE) | 3ULL; /* 0x60400000..0x605FFFFF debug */

        for (ULONG e = 0; e < RTL_NUMBER_OF(kGmuExtents); e++) {
            for (ULONG p = 0; p < kGmuExtents[e].Pages; p++) {
                ULONGLONG va = (ULONGLONG)kGmuExtents[e].Iova + (ULONGLONG)p * PAGE_SIZE;
                ULONGLONG pa = g_GmuPoolPa + ((ULONGLONG)GMU_TABLE_PAGES + kGmuExtents[e].Off + p) * PAGE_SIZE;
                ULONG l2i = (ULONG)((va >> 21) & 0x1FFu);
                ULONG l3page;
                if (va < 0x01000000ULL) {
                    l3page = 3u + (ULONG)((va >> 21) & 7u);
                } else if (l2i == 256u) {
                    l3page = 11u;
                } else {
                    l3page = 12u;
                }
                volatile ULONGLONG * l3 = (volatile ULONGLONG *)((PUCHAR)g_GmuPoolVa + (SIZE_T)l3page * PAGE_SIZE);
                l3[(va >> 12) & 0x1FFu] = pa | 0x0000000000000E03ULL;
            }
        }
    }
    DmbSy();

    dataVa = (volatile UCHAR *)g_GmuPoolVa + GMU_DATA_POOL_OFF;  /* IOVA 0x00004000 (ICACHE) */
    hfiVa  = (volatile ULONG *)(dataVa + (SIZE_T)(GMU_ICACHE_PAGES + 8u) * PAGE_SIZE); /* IOVA 0x60008000 (HFI) */

    while (off + 16u <= fwLen) {
        ULONG addr = Le32(fwBuf + off), blen = Le32(fwBuf + off + 4u);
        off += 16u;
        if (blen > fwLen - off || (addr & 3u) || (blen & 3u)) {
            LogPrintSync("hw: GMU fw bad record off=%x addr=%x len=%x fwlen=%x rst=%08x hfi=%08x\n",
                         off - 16u, addr, blen, fwLen, R32(g_Gmu, GMU_CM3_SYSRESET),
                         R32(g_Gmu, GMU_HFI_CTRL_STATUS));
            return FALSE;
        }
        if (blen > 0u) {
            if (addr + blen <= 0x00004000u) {
                for (ULONG w = 0; w < blen; w += 4u) W32(g_Gmu, GMU_ITCM_OFF + addr + w, Le32(fwBuf + off + w));
            } else if (addr >= 0x10004000u && (addr - 0x10004000u) + blen <= 0x00004000u) {
                ULONG db = addr - 0x10004000u;
                for (ULONG w = 0; w < blen; w += 4u) W32(g_Gmu, GMU_DTCM_OFF + db + w, Le32(fwBuf + off + w));
            } else if (addr >= 0x00004000u && addr + blen <= 0x01000000u) {
                volatile ULONG * dst = (volatile ULONG *)(dataVa + (addr - 0x00004000u));
                for (ULONG w = 0; w < blen; w += 4u) dst[w >> 2] = Le32(fwBuf + off + w);
            } else {
                LogPrintSync("hw: GMU fw block unmapped addr=%x len=%x fwlen=%x rst=%08x hfi=%08x\n",
                             addr, blen, fwLen, R32(g_Gmu, GMU_CM3_SYSRESET),
                             R32(g_Gmu, GMU_HFI_CTRL_STATUS));
                return FALSE;
            }
        }
        off += blen;
    }
    DmbSy();
    LogPrintSync("hw: stage 6 GMU fw loaded len=%x dtcm=%x icache_end=%x map=16MB\n",
                 fwLen, R32(g_Gmu, GMU_DTCM_OFF + 0x3F98u), 0x4000u + 0x12ff0u);

    RtlZeroMemory((PVOID)hfiVa, 4u * PAGE_SIZE);
    hfiVa[0] = 0u; hfiVa[1] = GMU_HFI_TABLE_DWORDS; hfiVa[2] = 6u; hfiVa[3] = 12u;
    hfiVa[4] = 3u; hfiVa[5] = 3u;
    for (ULONG q = 0; q < 3u; q++) {
        volatile ULONG * qh = hfiVa + 6u + 12u * q;
        qh[0] = 1u;
        qh[1] = GMU_HFI_IOVA + GMU_HFI_RING_DWORD_OFF * 4u + q * PAGE_SIZE;
        qh[2] = ((q == 2u ? 40u : 10u) << 8) | q;
        qh[3] = 1024u;
    }
    DmbSy();

    /* Program KGSL-SMMU CB1 for GMU (A750: CB1@0x21000, ASID1, stream slot5 SID5) */
    {
        ULONG nsacr = R32(g_Smmu, 0x0010u);
        if (nsacr & (1u << 26)) W32(g_Smmu, 0x0010u, nsacr & ~(1u << 26));
    }
    W32(g_Smmu, 0x0C14u, 0u); /* S2CR5: fault while programming */
    W32(g_Smmu, 0x0814u, 0u); /* SMR5: invalid */
    W32(g_Smmu, 0x0000u, (R32(g_Smmu, 0x0000u) & ~0x00C0FC37u) | 0x00C00406u);

    /* KGSL-SMMU CB1 (bank1 at 0x21000): exact OPD2404 PadA750SmmuObserve values.
     * GR1 CBAR is 0x1004 (0x1008 is bank2 CBAR!), CBA2R1 is 0x1804 (0x1808 is bank2). */
    W32(g_Smmu, 0x1804u, 1u);
    W32(g_Smmu, 0x1004u, 0x0001F300u);
    W32(g_Smmu, CB1_OFF + 0x000u, 0u);
    W32(g_Smmu, CB1_OFF + 0x004u, 0x0000032Bu);
    W32(g_Smmu, CB1_OFF + 0x610u, 1u); /* TLBIASID: ASID 1 */
    W32(g_Smmu, CB1_OFF + 0x7F0u, 0xFFFFFFFFu);
    if (!PollBit0Clear(g_Smmu, CB1_OFF + 0x7F4u, 1000u)) {
        LogPrintSync("hw: SMMU CB1 TLBI pre-set timeout tlb=%08x sctlr=%08x smr5=%08x s2cr5=%08x\n",
                     R32(g_Smmu, CB1_OFF + 0x7F4u), R32(g_Smmu, CB1_OFF),
                     R32(g_Smmu, 0x0814u), R32(g_Smmu, 0x0C14u));
        return FALSE;
    }
    W32(g_Smmu, CB1_OFF + 0x010u, 0x00038011u); /* TCR2 */
    W32(g_Smmu, CB1_OFF + 0x030u, 0x80803519u); /* TCR: TG1=1, 39-bit 3-level */
    W64(g_Smmu, CB1_OFF + 0x020u, g_GmuPoolPa | (1ULL << 48));
    W64(g_Smmu, CB1_OFF + 0x028u, (1ULL << 48));
    W32(g_Smmu, CB1_OFF + 0x038u, 0x0000FF44u); /* MAIR0 */
    W32(g_Smmu, CB1_OFF + 0x03Cu, 0x00000000u); /* MAIR1 */
    W32(g_Smmu, CB1_OFF + 0x058u, 0xFFFFFFFFu); /* FSR: clear all */
    W32(g_Smmu, CB1_OFF + 0x610u, 1u);
    W32(g_Smmu, CB1_OFF + 0x7F0u, 0xFFFFFFFFu);
    if (!PollBit0Clear(g_Smmu, CB1_OFF + 0x7F4u, 1000u)) {
        LogPrintSync("hw: SMMU CB1 TLBI post-TTBR timeout tlb=%08x sctlr=%08x ttbr0_lo=%08x smr5=%08x s2cr5=%08x\n",
                     R32(g_Smmu, CB1_OFF + 0x7F4u), R32(g_Smmu, CB1_OFF),
                     R32(g_Smmu, CB1_OFF + 0x020u), R32(g_Smmu, 0x0814u),
                     R32(g_Smmu, 0x0C14u));
        return FALSE;
    }
    W32(g_Smmu, CB1_OFF + 0x000u, 0x00001167u); /* SCTLR */
    W32(g_Smmu, 0x0C14u, 1u);          /* S2CR5: legacy bank=1 -> CB1 */
    W32(g_Smmu, 0x0814u, 0x80000005u); /* SMR5: SID5 valid */
    g_Cb2Active = TRUE;
    LogPrintSync("hw: stage 7 SMMU CB1+stream5 programmed ttbr0=%llx sctlr=%x smr=%x s2cr=%x\n",
                 g_GmuPoolPa | (1ULL << 48), R32(g_Smmu, CB1_OFF),
                 R32(g_Smmu, 0x0814u), R32(g_Smmu, 0x0C14u));

    /* A750 requires RSCC GEN7_2_1 setup FIRST, then PDC seq/enable, all BEFORE
     * releasing CM3 reset (exact order of sheng_gmu_rsc_setup[]). */
    W32(g_Rscc, RSCC_RSC_STATUS0_DRV0, 1u << 24);
    {
        static const ULONG kRscPairs[][2] = {
            { 0x002Cu, 1u }, { 0x0038u, 0u }, { 0x0034u, 0u }, { 0x0040u, 0u },
            { 0x003Cu, 0u }, { 0x0048u, 0x80000000u }, { 0x0044u, 0u }, { 0x0400u, 0u },
            { 0x0020u, 0x4520u }, { 0x0024u, 0x4510u }, { 0x0028u, 0x4514u },
        };
        static const ULONG kRscSeq[5] = {
            0xEAAAE5A0u, 0xE1A1EBABu, 0xA2E0A581u, 0xECAC82E2u, 0x0020EDADu
        };
        for (ULONG i = 0; i < RTL_NUMBER_OF(kRscPairs); i++) W32(g_Rscc, kRscPairs[i][0], kRscPairs[i][1]);
        for (ULONG i = 0; i < 5u; i++) W32(g_Rscc, RSCC_SEQ_MEM_0_DRV0 + i * 4u, kRscSeq[i]);
    }
    W32(g_Pdc, PDC_GPU_SEQ_START_ADDR, 0u);
    W32(g_Pdc, PDC_GPU_ENABLE_PDC, 0x80000001u);

    W32(g_Gmu, GMU_G2H_INTR_MASK, 0xFFFFFFFFu);
    W32(g_Gmu, GMU_AO_HOST_INTR_MASK, 0x7Fu);
    W32(g_Gmu, GMU_G2H_INTR_CLEAR, 0xFFFFFFFFu);
    W32(g_Gmu, GMU_AO_HOST_INTR_CLR, 0xFFFFFFFFu);
    W32(g_Gmu, GMU_FAL_INTF, 1u);
    W32(g_Gmu, GMU_FALNEXT_INTF, 1u);
    W32(g_CxMisc, CX_MISC_TCM_RET_CNTL, 1u);
    W32(g_Gmu, GMU_AO_AHB_FENCE_RANGE_0, 0x80C808A0u);
    W32(g_Gmu, GMU_CM3_CFG, 0x4052u);
    W32(g_Gmu, GMU_GENERAL_9, 0u);
    W32(g_Gmu, GMU_GENERAL_10, 0x07090100u);
    W32(g_Gmu, GMU_GENERAL_8, GMU_LOG_IOVA | 3u);
    W32(g_Gmu, GMU_SYS_BUS_CONFIG, 1u);
    W32(g_Gmu, GMU_ICACHE_CONFIG, 1u);
    W32(g_Gmu, GMU_DCACHE_CONFIG, 1u);

    fwMaskVal = R32(g_Gmu, GMU_DTCM_MASK_OFF);
    W32(g_Gmu, GMU_CM3_FW_INIT_RESULT, 0u);
    W32(g_Gmu, GMU_CM3_BOOT_CONFIG, 2u);
    W32(g_Gmu, GMU_HFI_QTBL_ADDR, GMU_HFI_IOVA);
    W32(g_Gmu, GMU_HFI_QTBL_INFO, 1u);
    /* ShengGmu.c before CM3 release: program GBIF_QSB_SIDE0..3 (KGSL dword
     * 0x3C03..0x3C06 = 0x00071620) before clearing GBIF_HALT (0x3C45).
     * v1.2.8.0 P1: guard GX MMIO; if GX is collapsed skip and defer to stage19
     * after OOB_GPU + GxAxiGateOpen verified awake. */
    gbifDeferred = HwProgramGbifLocked("stage8") ? FALSE : TRUE;
    LogPrintSync("hw: stage 8 PDC/RSCC/GMU init set; releasing CM3 reset mask=%08x gbifDeferred=%u\n",
                 fwMaskVal, gbifDeferred ? 1u : 0u);
    W32(g_Gmu, GMU_CM3_SYSRESET, 0u);

    {
        ULONG rmask = (fwMaskVal <= 0x20010004u) ? 0xFFFFFFFFu : 0x1FFu;
        ULONG rwant = (fwMaskVal <= 0x20010004u) ? 0xBABEFACEu : 0x100u;
        BOOLEAN ok = FALSE;
        for (ULONG ms = 0; ms < 500u; ms++) {
            if ((R32(g_Gmu, GMU_CM3_FW_INIT_RESULT) & rmask) == rwant) { ok = TRUE; break; }
            SleepMs(1u);
        }
        if (!ok) {
            LogPrintSync("hw: CM3 init timeout res=0x%08x rst=%08x hfi=%08x hfiinit=%08x boot=%08x\n",
                         R32(g_Gmu, GMU_CM3_FW_INIT_RESULT), R32(g_Gmu, GMU_CM3_SYSRESET),
                         R32(g_Gmu, GMU_HFI_CTRL_STATUS), R32(g_Gmu, GMU_HFI_INIT),
                         R32(g_Gmu, GMU_CM3_BOOT_CONFIG));
            return FALSE;
        }
    }
    LogPrintSync("hw: stage 9 CM3 init result=%08x\n", R32(g_Gmu, GMU_CM3_FW_INIT_RESULT));

    W32(g_Gmu, GMU_HFI_INIT, 1u);
    if (!PollReg(g_Gmu, GMU_HFI_CTRL_STATUS, 1u, 1u, 200000u)) {
        LogPrintSync("hw: HFI_INIT timeout (rst=%x hfi=%x hfiinit=%x res=%x qtbl_addr=%x qtbl_info=%x q0=%x/%x q1=%x/%x q2=%x/%x)\n",
                     R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                     R32(g_Gmu, GMU_HFI_INIT), R32(g_Gmu, GMU_CM3_FW_INIT_RESULT),
                     R32(g_Gmu, GMU_HFI_QTBL_ADDR), R32(g_Gmu, GMU_HFI_QTBL_INFO),
                     hfiVa[16], hfiVa[17], hfiVa[28], hfiVa[29], hfiVa[40], hfiVa[41]);
        return FALSE;
    }
    LogPrintSync("hw: stage 10 HFI ready qtbl=%x info=%x status=%x tbl=%u q0=%x/%x q1=%x/%x q2=%x/%x\n",
                 R32(g_Gmu, GMU_HFI_QTBL_ADDR), R32(g_Gmu, GMU_HFI_QTBL_INFO),
                 R32(g_Gmu, GMU_HFI_CTRL_STATUS), hfiVa[1],
                 hfiVa[16], hfiVa[17], hfiVa[28], hfiVa[29], hfiVa[40], hfiVa[41]);
    fwVer = R32(g_Gmu, GMU_DTCM_VERSION_OFF);
    LogPrintSync("hw: stage 11 A750 GMU FW version=%08x (want 20060001) mask=%08x\n", fwVer, fwMaskVal);
    if (fwVer != 0x20060001u) {
        LogPrintSync("hw: A750 GMU firmware version mismatch got=%08x want=20060001 mask=%08x dtcm=%08x res=%08x\n",
                     fwVer, fwMaskVal, R32(g_Gmu, GMU_DTCM_OFF + 0x3F98u),
                     R32(g_Gmu, GMU_CM3_FW_INIT_RESULT));
        return FALSE;
    }
    LogPrintSync("hw: [gate] stage3 end GMU FW/CM3/HFI_INIT ready (fw=%08x)\n", fwVer);
    if (stageMax <= 3u) {
        LogPrintSync("hw: [gate] GmuStageMax=%u stop after stage3 (GMU FW/CM3)\n", stageMax);
        return FALSE;
    }
    LogPrintSync("hw: [gate] stage4 begin HFI/OOB/GX\n");

    /* HFI 2.6.1 startup exactly matching PadA750HfiStartup.inc:
     * PERF_TBL(15) -> BW_TBL(3) -> AOSS QMP ACD -> FEATURE_ACD(11)+ACD_TBL(7)
     * -> FEATURE_IFPC(11,{9,1,0x1680}) -> CORE_START(14) -> START(10)
     * -> (padObserveA750Gx) DCVS_VOTE(30,{1,1,1}) -> OOB_GPU/GX */
    {
        static const ULONG kGpuLvl[13] = {0u,52u,56u,60u,64u,80u,128u,144u,192u,224u,256u,320u,384u};
        static const ULONG kGpuHz[13] = {
            0u,231000000u,310000000u,366000000u,422000000u,500000000u,578000000u,
            629000000u,680000000u,720000000u,770000000u,834000000u,903000000u
        };
        static const ULONG kGmuLvl[3] = {0u,64u,128u};
        static const ULONG kGmuHz[3] = {0u,260000000u,625000000u};
        static const ULONG kBwKbps[10] = {
            0u, 2136718u, 3000000u, 6074218u, 6671875u,
            8171875u, 10687500u, 12449218u, 14398437u, 16500000u
        };
        CMD_DB_ARC gfxArc, mxArc, cxArc, gmxcArc;
        CMD_DB_BCM bcmSh0 = {0}, bcmMc0 = {0}, bcmAcv = {0}, bcmCn0 = {0};
        uint32_t gpuVotes[13], gmuVotes[3];
        ULONG sh0Addr = 327684u, mc0Addr = 327680u, acvAddr = 327784u, cn0Addr = 327736u;
        ULONG sh0Unit = 1050000u, mc0Unit = 1050000u, cn0Unit = 1000u;
        USHORT sh0Width = 16u, mc0Width = 4u, cn0Width = 4u;
        UCHAR sh0Vcd = 0u, mc0Vcd = 1u, acvVcd = 2u, cn0Vcd = 0u;
        ULONG ddrWaitMask = 0u;
        uint32_t cnocRow1Data = 0u;
        BOOLEAN haveGfx, haveMx, haveCx, haveGmxc, acdEnabled = FALSE, ifpcAccepted = FALSE;

        haveGfx = CmdDbLookupArc("gfx.lvl", &gfxArc) && gfxArc.Bytes != 0u;
        haveMx  = CmdDbLookupArc("mx.lvl", &mxArc) && mxArc.Bytes != 0u;
        haveCx  = CmdDbLookupArc("cx.lvl", &cxArc) && cxArc.Bytes != 0u;
        haveGmxc = CmdDbLookupArc("gmxc.lvl", &gmxcArc) && gmxcArc.Bytes != 0u;
        if (!haveGfx || !haveMx || !haveCx) {
            LogPrintSync("hw: A750 cmd-db arc lookup failed gfx=%u mx=%u cx=%u gmxc=%u cmddb=%08x/%08x/%08x/%08x\n",
                         haveGfx ? 1u : 0u, haveMx ? 1u : 0u, haveCx ? 1u : 0u, haveGmxc ? 1u : 0u,
                         g_CmdDb ? R32(g_CmdDb, 0u) : 0u, g_CmdDb ? R32(g_CmdDb, 4u) : 0u,
                         g_CmdDb ? R32(g_CmdDb, 8u) : 0u, g_CmdDb ? R32(g_CmdDb, 12u) : 0u);
            return FALSE;
        }
        /* Mainline a6xx_gmu_rpmh_votes_init: prefer gmxc.lvl as GX secondary rail
         * when cmd-db exposes it, else mx.lvl; CX always pairs with mx.lvl. */
        {
            const CMD_DB_ARC * gxSec = haveGmxc ? &gmxcArc : &mxArc;
            if (!A750ArcVotes(kGpuLvl, 13u, &gfxArc, gxSec, gpuVotes) ||
                !A750ArcVotes(kGmuLvl, 3u, &cxArc, &mxArc, gmuVotes)) {
                LogPrintSync("hw: A750 HFI arc votes build failed gfxArc=%08x/%u mxArc=%08x/%u cxArc=%08x/%u gmxcArc=%08x/%u\n",
                             gfxArc.Addr, gfxArc.Bytes, mxArc.Addr, mxArc.Bytes,
                             cxArc.Addr, cxArc.Bytes, gmxcArc.Addr, gmxcArc.Bytes);
                return FALSE;
            }
            LogPrintSync("hw: A750 HFI GX secondary rail=%s addr=%08x\n",
                         haveGmxc ? "gmxc.lvl" : "mx.lvl",
                         haveGmxc ? gmxcArc.Addr : mxArc.Addr);
        }

        {
            BOOLEAN okSh0 = CmdDbLookupBcm("SH0", &bcmSh0);
            BOOLEAN okMc0 = CmdDbLookupBcm("MC0", &bcmMc0);
            BOOLEAN okAcv = CmdDbLookupBcm("ACV", &bcmAcv);
            BOOLEAN okCn0 = CmdDbLookupBcm("CN0", &bcmCn0);
            if (okSh0 && bcmSh0.Addr != 0u && bcmSh0.Unit >= 1000u &&
                bcmSh0.Width >= 1u && bcmSh0.Width <= 64u) {
                sh0Addr = bcmSh0.Addr; sh0Unit = bcmSh0.Unit; sh0Width = bcmSh0.Width; sh0Vcd = bcmSh0.Vcd;
            } else {
                LogPrintSync("hw: cmd-db BCM SH0 lookup failed (found=%u addr=%08x unit=%u width=%u vcd=%u) -> fallback %08x/%u/%u/%u\n",
                             okSh0 ? 1u : 0u, bcmSh0.Addr, bcmSh0.Unit, bcmSh0.Width, bcmSh0.Vcd,
                             sh0Addr, sh0Unit, sh0Width, sh0Vcd);
            }
            if (okMc0 && bcmMc0.Addr != 0u && bcmMc0.Unit >= 1000u &&
                bcmMc0.Width >= 1u && bcmMc0.Width <= 64u) {
                mc0Addr = bcmMc0.Addr; mc0Unit = bcmMc0.Unit; mc0Width = bcmMc0.Width; mc0Vcd = bcmMc0.Vcd;
            } else {
                LogPrintSync("hw: cmd-db BCM MC0 lookup failed (found=%u addr=%08x unit=%u width=%u vcd=%u) -> fallback %08x/%u/%u/%u\n",
                             okMc0 ? 1u : 0u, bcmMc0.Addr, bcmMc0.Unit, bcmMc0.Width, bcmMc0.Vcd,
                             mc0Addr, mc0Unit, mc0Width, mc0Vcd);
            }
            if (okAcv && bcmAcv.Addr != 0u) {
                acvAddr = bcmAcv.Addr; acvVcd = bcmAcv.Vcd;
            } else {
                LogPrintSync("hw: cmd-db BCM ACV lookup failed (found=%u addr=%08x vcd=%u) -> fallback %08x/%u\n",
                             okAcv ? 1u : 0u, bcmAcv.Addr, bcmAcv.Vcd, acvAddr, acvVcd);
            }
            if (okCn0 && bcmCn0.Addr != 0u &&
                bcmCn0.Unit >= 1000u && bcmCn0.Width >= 1u && bcmCn0.Width <= 64u) {
                cn0Addr = bcmCn0.Addr; cn0Unit = bcmCn0.Unit; cn0Width = bcmCn0.Width; cn0Vcd = bcmCn0.Vcd;
            } else {
                LogPrintSync("hw: cmd-db BCM CN0 lookup failed (found=%u addr=%08x unit=%u width=%u vcd=%u) -> fallback %08x/%u/%u/%u\n",
                             okCn0 ? 1u : 0u, bcmCn0.Addr, bcmCn0.Unit, bcmCn0.Width, bcmCn0.Vcd,
                             cn0Addr, cn0Unit, cn0Width, cn0Vcd);
            }
        }
        if (sh0Vcd != mc0Vcd) ddrWaitMask |= (1u << 0);
        if (mc0Vcd != acvVcd) ddrWaitMask |= (1u << 1);
        ddrWaitMask |= (1u << 2);

        /* Message 15: versioned performance table [0, GPU_PERF=1, gpu_count, 3, entries..., gmu_count, 2, entries...] */
        RtlZeroMemory(hfiMsg, sizeof(hfiMsg));
        {
            ULONG n = 0;
            hfiMsg[n++] = 0u;
            hfiMsg[n++] = 1u;
            hfiMsg[n++] = 13u;
            hfiMsg[n++] = 3u;
            for (ULONG i = 0; i < 13u; i++) {
                hfiMsg[n++] = gpuVotes[i];
                hfiMsg[n++] = 0xFFFFFFFFu;
                hfiMsg[n++] = kGpuHz[i] / 1000u;
            }
            hfiMsg[n++] = 3u;
            hfiMsg[n++] = 2u;
            for (ULONG i = 0; i < 3u; i++) {
                hfiMsg[n++] = gmuVotes[i];
                hfiMsg[n++] = kGmuHz[i] / 1000u;
            }
            LogPrintSync("hw: stage 12 HFI PERF_TBL15 send words=%u\n", n);
            if (!HfiSendWait(hfiVa, 1u, 15u, hfiMsg, n, "PERF_TBL15")) {
                LogPrintSync("hw: PERF_TBL15 FAILED rst=%08x hfi=%08x intr=%08x g2h=%08x\n",
                             R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                             R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), R32(g_Gmu, GMU_G2H_INTR_INFO));
                return FALSE;
            }
        }

        /* Message 3: 159-dword bandwidth table (matches AdrenoHfiStartupEncode stage Bandwidth) */
        RtlZeroMemory(hfiMsg, sizeof(hfiMsg));
        hfiMsg[0] = 10u; hfiMsg[1] = 1u; hfiMsg[2] = 3u; hfiMsg[3] = 1u; hfiMsg[4] = ddrWaitMask;
        hfiMsg[5] = cn0Addr;
        /* Mainline a6xx_generate_bw_table fixed CN0 votes:
         * row0 = BCM_TCS_CMD(true,false,0,0)=0x40000000,
         * row1 = BCM_TCS_CMD(true,true,0,BIT(0))=0x60000001. */
        hfiMsg[11] = 0x40000000u;
        cnocRow1Data = 0x60000001u;
        hfiMsg[17] = cnocRow1Data;
        hfiMsg[23] = sh0Addr; hfiMsg[24] = mc0Addr; hfiMsg[25] = acvAddr;
        for (ULONG i = 0; i < 10u; i++) {
            const ULONG kbps = kBwKbps[i];
            /* j=0 SH0 (var width/unit), j=1 MC0, j=2 ACV (fixed, SM8650 OPD2404 perfmode=BIT(2), DDR threshold 10687500) */
            for (ULONG j = 0; j < 3u; j++) {
                uint32_t data = 0u;
                BOOLEAN commit = (j == 2u) || (j == 0u && sh0Vcd != mc0Vcd) || (j == 1u && mc0Vcd != acvVcd);
                if (commit) data |= 0x40000000u;
                if (kbps != 0u) {
                    data |= 0x20000000u;
                    if (j == 2u) {
                        /* SM8650 OPD2404 ACV fixed perfmode=BIT(2) @ >= 10687500 kbps (10.6875 GB/s),
                         * matches a740_sched.h / A740BuildDdrBwEntry / PadA750HfiStartup.inc stage BW_TBL. */
                        if (kbps >= A740_SM8550_ACV_PERFMODE_BW_KBPS) data |= A740_SM8550_ACV_PERFMODE_BIT;
                    } else {
                        ULONG unit = (j == 0u) ? sh0Unit : mc0Unit;
                        USHORT width = (j == 0u) ? sh0Width : mc0Width;
                        ULONG buswidth = (j == 0u) ? 16u : 4u;
                        uint64_t peak = (uint64_t)kbps * (uint64_t)width / (uint64_t)buswidth;
                        peak = peak * 1000ULL / (uint64_t)unit;
                        uint32_t vote = peak > 0x3FFFu ? 0x3FFFu : (peak != 0ULL ? (uint32_t)peak : 1u);
                        data |= (vote << 14) | vote;
                    }
                }
                hfiMsg[31u + 8u * i + j] = data;
            }
        }
        LogPrintSync("hw: stage 13 HFI BW_TBL send\n");
        if (!HfiSendWait(hfiVa, 2u, 3u, hfiMsg, 159u, "BW_TBL")) {
            LogPrintSync("hw: BW_TBL FAILED rst=%08x hfi=%08x intr=%08x g2h=%08x\n",
                         R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                         R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), R32(g_Gmu, GMU_G2H_INTR_INFO));
            return FALSE;
        }

        /* HFI 2.6.1 ACD: AOSS QMP notification first, then FEATURE_ACD (11) + ACD_TBL (7). */
        if (SendAossGpuAcd(TRUE)) {
            hfiMsg[0] = 12u; hfiMsg[1] = 1u; hfiMsg[2] = 0u;
            if (HfiSendWait(hfiVa, 3u, 11u, hfiMsg, 3u, "FEATURE_ACD")) {
                uint32_t acdPay[A740_HFI_ACD_PAYLOAD_DWORDS];
                A740BuildA750AcdPayload(acdPay);
                for (ULONG i = 0u; i < A740_HFI_ACD_PAYLOAD_DWORDS; i++) hfiMsg[i] = acdPay[i];
                if (HfiSendWait(hfiVa, 4u, 7u, hfiMsg, A740_HFI_ACD_PAYLOAD_DWORDS, "ACD_TBL")) {
                    acdEnabled = TRUE;
                } else {
                    LogPrint("hw: A750 HFI ACD_TBL declined, reverting AOSS QMP ACD\n");
                    (void)SendAossGpuAcd(FALSE);
                }
            } else {
                LogPrint("hw: A750 HFI FEATURE_ACD declined, reverting AOSS QMP ACD\n");
                (void)SendAossGpuAcd(FALSE);
            }
        } else {
            LogPrint("hw: A750 AOSS QMP ACD unavailable, continuing without ACD\n");
        }

        /* Audit #4: NEVER send HFI FEATURE_IFPC enable=1 while g_IfpcEnabled == FALSE.
         * Advertising IFPC lets GMU firmware autonomously power-collapse GX behind KMD's back,
         * which makes raw KGSL/GMU/SMMU MMIO fault with SError (WHEA 0x124). Skip the message
         * entirely until KMD implements coherent IFPC keepalive (OOB stays held).
         * v1.2.4.0: fresh boot/probe path drives negotiation from the registry gate; later
         * Boot exit narrows g_IfpcEnabled to cfg && ifpcAccepted. */
        g_IfpcEnabled = g_RuntimeIfpcCfg;
        if (g_IfpcEnabled) {
            hfiMsg[0] = 9u; hfiMsg[1] = 1u; hfiMsg[2] = 0x1680u;
            LogPrintSync("hw: HFI FEATURE_IFPC send {9,1,1680}\n");
            if (!HfiSendWait(hfiVa, 5u, 11u, hfiMsg, 3u, "FEATURE_IFPC")) {
                LogPrint("hw: A750 HFI FEATURE_IFPC declined, continuing without IFPC\n");
            } else {
                ifpcAccepted = TRUE;
            }
        } else {
            LogPrintSync("hw: HFI FEATURE_IFPC skipped (g_IfpcEnabled=FALSE, GMU IFPC stays disabled)\n");
        }

        hfiMsg[0] = 0u;
        LogPrintSync("hw: stage 14 HFI CORE_START send\n");
        if (!HfiSendWait(hfiVa, 6u, 14u, hfiMsg, 1u, "CORE_START")) {
            LogPrintSync("hw: CORE_START FAILED rst=%08x hfi=%08x intr=%08x g2h=%08x\n",
                         R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                         R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), R32(g_Gmu, GMU_G2H_INTR_INFO));
            return FALSE;
        }
        /* PadA750HfiStartup.inc next={CoreStart, Start}: START(10) with 0 words. */
        hfiMsg[0] = 0u;
        LogPrintSync("hw: stage 15 HFI START send (post-CORE_START)\n");
        if (!HfiSendWait(hfiVa, 7u, 10u, hfiMsg, 0u, "START")) {
            LogPrintSync("hw: START FAILED rst=%08x hfi=%08x intr=%08x g2h=%08x\n",
                         R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                         R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), R32(g_Gmu, GMU_G2H_INTR_INFO));
            return FALSE;
        }
        /* v1.2.4.0: keep Runtime IFPC enabled ONLY when EnableRuntimeIfpc=1 AND GMU accepted
         * FEATURE_IFPC; default 0 forces FALSE here (exact v1.2.3.0 behavior). */
        g_IfpcEnabled = (g_IfpcEnabled && g_RuntimeIfpcCfg && ifpcAccepted) ? TRUE : FALSE;
        /* v1.2.8.0 P0-2: do NOT mark IFPC negotiated yet. g_OobHeld is only published
         * after stage19 verifies OOB ACK + GxAxiGateOpen + HwGmuGxIsOn(); keeping
         * g_IfpcNegotiated FALSE guarantees any stage17/18/19 failure leaves clean flags. */
        g_IfpcNegotiated = FALSE;
        g_HfiVa = hfiVa;
        g_HfiSeq = 9u; /* last startup seq = 8 (DCVS_VOTE sent just before OOB) */
        InterlockedExchange(&g_CurrentFState, 0);
        InterlockedExchange64(&g_CurrentFreqHz, (LONGLONG)A740_MAX_FREQ_HZ);
        LogPrint("hw: GMU PLL1 mode=0x%08x op=0x%08x L=0x%08x alpha=0x%08x ifpc=%u(accepted=%u) acd=%u bcm(SH0=%u/%u/%u MC0=%u/%u/%u ACV=%x/%u CN0=%x/%u/%u/%u) votes0=%08x/%08x cnoc1=%08x\n",
                 R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_MODE),
                 R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_OPMODE),
                 R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_L_VAL),
                 R32(g_Gpucc, GPUCC_PLL1_BASE + PLL_OFF_ALPHA_VAL),
                 g_IfpcEnabled ? 1u : 0u, ifpcAccepted ? 1u : 0u, acdEnabled ? 1u : 0u,
                 sh0Unit, (ULONG)sh0Width, (ULONG)sh0Vcd,
                 mc0Unit, (ULONG)mc0Width, (ULONG)mc0Vcd,
                 acvAddr, (ULONG)acvVcd, cn0Addr, cn0Unit, (ULONG)cn0Width, (ULONG)cn0Vcd,
                 gpuVotes[1], gmuVotes[1], cnocRow1Data);
    }

    /* PadA750HfiStartup / padObserveA750Gx:
     * healthy + OOB bit31 clear -> blocking DCVS_VOTE(30,{1,1,1}) ->
     * HOST2GMU_INTR_SET bit30 -> poll G2H bit31 + GX_CFG_GDSCR bit16 (20 ms) ->
     * read GMU_AO_AHB_FENCE_CTRL -> clear G2H bit31 (OOB held for graphics). */
    {
        ULONG g2h = R32(g_Gmu, GMU_G2H_INTR_INFO);
        if (R32(g_Gmu, GMU_CM3_SYSRESET) != 0u || (R32(g_Gmu, GMU_HFI_CTRL_STATUS) & 1u) == 0u ||
            (g2h & (1u << 15)) != 0u ||
            HwAoFatalStatus(R32(g_Gmu, GMU_AO_HOST_INTR_STATUS)) != 0u) {
            LogPrintSync("hw: OOB precheck unhealthy rst=%x hfi=%x ao=%x g2h=%x\n",
                         R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                         R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), g2h);
            HwIfpcResetOobFlags();
            return FALSE;
        }
        if ((g2h & (1u << 31)) != 0u) {
            LogPrintSync("hw: OOB precheck: stale G2H bit31 info=%08x -> Busy\n", g2h);
            HwIfpcResetOobFlags();
            return FALSE;
        }
        LogPrintSync("hw: stage 17 GMU GX precheck gx_before=%08x g2h=%08x\n",
                     R32(g_Gpucc, GPUCC_GX_CFG_GDSCR), g2h);
    }

    /* PadA750HfiStartup.inc padObserveA750Gx(): ShengGmuPerfVote(1,&bw) -> {1,1,1}
     * blocking HFI DCVS_VOTE, plain bandwidth index 1 (no AB 0xFFFF high bits). */
    hfiMsg[0] = 1u; hfiMsg[1] = 1u; hfiMsg[2] = 1u;
    LogPrintSync("hw: stage 17 HFI DCVS_VOTE send ack=%u freq=%u bw=%08x\n",
                 hfiMsg[0], hfiMsg[1], hfiMsg[2]);
    if (!HfiSendWait(hfiVa, 8u, 30u, hfiMsg, 3u, "DCVS_VOTE")) {
        LogPrintSync("hw: DCVS_VOTE FAILED rst=%08x hfi=%08x intr=%08x g2h=%08x\n",
                     R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                     R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), R32(g_Gmu, GMU_G2H_INTR_INFO));
        HwIfpcResetOobFlags();
        return FALSE;
    }

    LogPrintSync("hw: stage 18 GMU H2G OOB request\n");
    W32(g_Gmu, GMU_H2G_SET, 1u << 30);
    /* v1.2.8.0 P0-2: g_OobHeld is NOT set here; only after ACK + GDSCR bit16 +
     * GxAxiGateOpen() + HwGmuGxIsOn() 1000x10us awake verification below. */
    {
        BOOLEAN seen = FALSE;
        ULONG intrNow = 0u, gxDuring = 0u;
        for (ULONG poll = 0u; poll < 200u; poll++) {
            intrNow = R32(g_Gmu, GMU_G2H_INTR_INFO);
            if ((intrNow & (1u << 15)) != 0u || R32(g_Gmu, GMU_CM3_SYSRESET) != 0u ||
                (R32(g_Gmu, GMU_HFI_CTRL_STATUS) & 1u) == 0u ||
                HwAoFatalStatus(R32(g_Gmu, GMU_AO_HOST_INTR_STATUS)) != 0u) {
                LogPrintSync("hw: OOB poll unhealthy intr=%08x rst=%08x hfi=%08x ao=%08x\n",
                             intrNow, R32(g_Gmu, GMU_CM3_SYSRESET), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                             R32(g_Gmu, GMU_AO_HOST_INTR_STATUS));
                A750LogGmuDiag("OOB", 9u, 30u, g_HfiVa);
                HwIfpcResetOobFlags();
                return FALSE;
            }
            gxDuring = R32(g_Gpucc, GPUCC_GX_CFG_GDSCR);
            if ((intrNow & (1u << 31)) != 0u && gxDuring != 0xFFFFFFFFu && (gxDuring & (1u << 16)) != 0u) {
                seen = TRUE;
                break;
            }
            StallUs(100u);
        }
        if (!seen) {
            LogPrintSync("hw: OOB_REQUEST timeout intr=%08x gx_cfg=%08x hfi=%08x ao=%08x rst=%08x h2g=%08x\n",
                         intrNow, gxDuring, R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                         R32(g_Gmu, GMU_AO_HOST_INTR_STATUS), R32(g_Gmu, GMU_CM3_SYSRESET),
                         R32(g_Gmu, GMU_H2G_SET));
            A750LogGmuDiag("OOB_TIMEOUT", 9u, 30u, g_HfiVa);
            HwIfpcResetOobFlags();
            return FALSE;
        }
        LogPrintSync("hw: stage 19 OOB ack+GX power-up intr=%08x gx_cfg=%08x fence_ctrl=%08x fence=%08x\n",
                     intrNow, gxDuring, R32(g_Gmu, GMU_AO_AHB_FENCE_CTRL),
                     R32(g_Gmu, GMU_AO_AHB_FENCE_STATUS));
    }
    W32(g_Gmu, GMU_G2H_INTR_CLEAR, 1u << 31);
    if (!GxAxiGateOpen()) {
        LogPrintSync("hw: GX AXI gate failed to open after OOB cfg=%08x gds=%08x gx_bcr=%08x cx_bcr=%08x cx_gds=%08x cx_gmu=%08x\n",
                     R32(g_Gpucc, GPUCC_GX_CFG_GDSCR), R32(g_Gpucc, GPUCC_GX_GDSCR),
                     R32(g_Gpucc, GPUCC_GX_BCR), R32(g_Gpucc, GPUCC_CX_BCR),
                     R32(g_Gpucc, GPUCC_CX_GDSCR), R32(g_Gpucc, GPUCC_CX_GDSC_HW_CTRL));
        A750LogGmuDiag("GX_GATE", 9u, 30u, g_HfiVa);
        HwIfpcResetOobFlags();
        return FALSE;
    }
    {
        BOOLEAN awake = FALSE;
        for (ULONG p = 0u; p < 1000u; p++) {
            if (HwGmuGxIsOn()) { awake = TRUE; break; }
            StallUs(10u);
        }
        if (!awake) {
            LogPrintSync("hw: stage 19 OOB hold awake timeout fence=%08x pwr=%08x gx_cfg=%08x gx_gds=%08x\n",
                         GmuDwR32(0x23B10u), R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS),
                         R32(g_Gpucc, GPUCC_GX_CFG_GDSCR), R32(g_Gpucc, GPUCC_GX_GDSCR));
            A750LogGmuDiag("OOB_AWAKE", 9u, 30u, g_HfiVa);
            HwIfpcResetOobFlags();
            return FALSE;
        }
    }
    if (g_Kgsl == NULL) g_Kgsl = MapIo(PA_KGSL, SZ_KGSL);
    if (g_Kgsl == NULL) {
        LogPrintSync("hw: KGSL map failed smmu=%p cb1=%x hfi=%08x gx_cfg=%08x\n",
                     g_Smmu, R32(g_Smmu, CB1_OFF), R32(g_Gmu, GMU_HFI_CTRL_STATUS),
                     R32(g_Gpucc, GPUCC_GX_CFG_GDSCR));
        HwIfpcResetOobFlags();
        return FALSE;
    }
    if (gbifDeferred) {
        if (HwProgramGbifLocked("stage19")) {
            gbifDeferred = FALSE;
        } else {
            LogPrintSync("hw: WARN stage19 GBIF still deferred (GX not awake)\n");
        }
    }
    /* v1.2.8.0 P0-2: OOB_GPU verified held + GX awake; now publish flags and IFPC state. */
    g_OobHeld = TRUE;
    g_OobReleased = FALSE;
    g_IfpcNegotiated = g_IfpcEnabled;
    LogPrintSync("hw: stage 20 A750 GMU/START/DCVS/OOB/GX OK gx_cfg=%08x gx_gds=%08x cb1=%x hfi=%x ifpc_fw=1 runtime_ifpc=%u\n",
                 R32(g_Gpucc, GPUCC_GX_CFG_GDSCR), R32(g_Gpucc, GPUCC_GX_GDSCR),
                 R32(g_Smmu, CB1_OFF), R32(g_Gmu, GMU_HFI_CTRL_STATUS), g_IfpcEnabled ? 1u : 0u);
    LogPrintSync("hw: [gate] stage4 end HFI/OOB/GX OK\n");
    if (stageMax <= 4u) {
        LogPrintSync("hw: [gate] GmuStageMax=%u stop after stage4 (HFI/OOB/GX)\n", stageMax);
        return FALSE;
    }
    LogPrintSync("hw: [gate] stage5 begin ZAP/SQE/AQE (g_GmuReady=1 -> HwStartLocked)\n");
    g_GmuReady = TRUE;
    return TRUE;
}

/* A750 (SM8650) Stage 5 register tables (PadA750CpSource.h / PadA750Cp.inc).
 * A750 has no per-block SM8550 HWCG table; clock gating is loaded via the
 * GMU AO CGC + RBBM CGC P2S handshake instead. */
static const ULONG kA750Gbif[5][2] = {
    {0x3C03u, 0x00071620u}, {0x3C04u, 0x00071620u},
    {0x3C05u, 0x00071620u}, {0x3C06u, 0x00071620u}, {0x0011u, 0x02120212u},
};
static const ULONG kA750AoHwcg[3][2] = {
    {0x23B09u, 0x00020202u}, {0x23B0Au, 0x00010111u}, {0x23B0Bu, 0x00005555u},
};
static const ULONG kA750Protect[48][2] = {
    {0x0850u,0x13FC0000u},{0x0851u,0x0160050Bu},{0x0852u,0x8000050Eu},
    {0x0853u,0x80000510u},{0x0854u,0x80000534u},{0x0855u,0x027405FBu},
    {0x0856u,0x87A40699u},{0x0857u,0x802008A0u},{0x0858u,0x809008ABu},
    {0x0859u,0x800408DEu},{0x085Au,0x052C08E7u},{0x085Bu,0x81340900u},
    {0x085Cu,0x82C8098Du},{0x085Du,0x86F80A41u},{0x085Eu,0x80040DF0u},
    {0x085Fu,0x80000E01u},{0x0860u,0x80200E07u},{0x0861u,0x830C3C00u},
    {0x0862u,0x7FFC3CC4u},{0x0863u,0x873C8630u},{0x0864u,0x80008E00u},
    {0x0865u,0x80008E08u},{0x0866u,0x807C8E50u},{0x0867u,0x8A008E80u},
    {0x0868u,0x876C9624u},{0x0869u,0x80009E40u},{0x086Au,0x80349E64u},
    {0x086Bu,0x861C9E78u},{0x086Cu,0x873CA630u},{0x086Du,0x8000AE02u},
    {0x086Eu,0x803CAE50u},{0x086Fu,0x800CAE66u},{0x0870u,0x800CAE6Fu},
    {0x0871u,0x800CB604u},{0x0872u,0xBFFCEC00u},{0x0873u,0x7FFCFC00u},
    {0x0874u,0x814D8400u},{0x0875u,0x00118454u},{0x0876u,0xFFFD8459u},
    {0x0877u,0xFFFDA459u},{0x0878u,0xFFFDC459u},{0x0879u,0x910DF400u},
    {0x087Au,0x01EDF844u},{0x087Bu,0x8001F860u},{0x087Cu,0x80A9F878u},
    {0x087Du,0x00000000u},{0x087Eu,0x00000000u},{0x087Fu,0x8001F8C0u},
};
/* Exact A750 kA750IfpcRegs[61] (PadA750Cp.inc: TPL1/N C/UCHE/CP protect + 48 CP_PROTECT) */
static const ULONG kA750IfpcRegs[61] = {
    0xB608u, 0xB609u, 0xB60Au, 0xB60Bu, 0xB60Cu,
    0x0500u, /* RBBM_PERFCTR_CNTL */
    0xB604u, /* TPL1_NC_MODE_CNTL */
    0xAE02u, /* SP_NC_MODE_CNTL */
    0x0E3Cu, /* UCHE_CMDQ_CONFIG */
    0x0843u, /* CP_DBG_ECO_CNTL */
    0x084Fu, /* CP_PROTECT_CNTL */
    0x0B09u, /* CP_LPAC_PROTECT_CNTL */
    0x0850u,0x0851u,0x0852u,0x0853u,0x0854u,0x0855u,0x0856u,0x0857u,
    0x0858u,0x0859u,0x085Au,0x085Bu,0x085Cu,0x085Du,0x085Eu,0x085Fu,
    0x0860u,0x0861u,0x0862u,0x0863u,0x0864u,0x0865u,0x0866u,0x0867u,
    0x0868u,0x0869u,0x086Au,0x086Bu,0x086Cu,0x086Du,0x086Eu,0x086Fu,
    0x0870u,0x0871u,0x0872u,0x0873u,0x0874u,0x0875u,0x0876u,0x0877u,
    0x0878u,0x0879u,0x087Au,0x087Bu,0x087Cu,0x087Du,0x087Eu,0x087Fu,
    0x098Du, /* CP_AHB_CNTL */
};
/* Exact A750 pad_a750_cp_powerup[] (16 saved/restored preemption regs) */
static const ULONG kA750Preempt[16] = {
    0x0E09u,0x0E0Au,0x0E07u,0x0E08u,0x0E0Bu,0x0E0Cu,0x0E0Du,0x0E0Eu,
    0x0E17u,0x0E01u,0x8E08u,0x8E28u,0x8E50u,0x0E3Au,0x0E19u,0xB602u,
};

static uint32_t LlccRd0(void *ctx, uint32_t off)   { (void)ctx; return R32(g_Llcc0, off); }
static uint32_t LlccRdBc(void *ctx, uint32_t off)  { (void)ctx; return R32(g_LlccBcast, off); }
static void     LlccWrBc(void *ctx, uint32_t off, uint32_t v) { (void)ctx; W32(g_LlccBcast, off, v); }
static uint32_t LlccRdAnd(void *ctx, uint32_t off) { (void)ctx; return R32(g_LlccBcastAnd, off); }
static void     LlccStall(void *ctx, uint32_t us)  { (void)ctx; StallUs(us); }

static VOID HwLlcActivateLocked(VOID)
{
    A740_LLCC_OPS ops;
    A740_LLCC_STATE st;
    ULONG sc0 = 0u, sc1 = 0u;

    if (g_Llcc0 == NULL)        g_Llcc0        = MapIo(A740_PA_LLCC0, A740_SZ_LLCC_MMIO);
    if (g_LlccBcast == NULL)    g_LlccBcast    = MapIo(A740_PA_LLCC_BCAST, A740_SZ_LLCC_MMIO);
    if (g_LlccBcastAnd == NULL) g_LlccBcastAnd = MapIo(A740_PA_LLCC_BCAST_AND, A740_SZ_LLCC_MMIO);
    if (g_Llcc0 == NULL || g_LlccBcast == NULL) {
        LogPrint("hw: SM8550 LLCC MMIO map failed (llcc0=%p bcast=%p)\n", g_Llcc0, g_LlccBcast);
        return;
    }

    ops.Ctx          = NULL;
    ops.ReadLlcc0    = LlccRd0;
    ops.ReadBcast    = LlccRdBc;
    ops.WriteBcast   = LlccWrBc;
    ops.ReadBcastAnd = (g_LlccBcastAnd != NULL) ? LlccRdAnd : NULL;
    ops.StallUs      = LlccStall;
    RtlZeroMemory(&st, sizeof(st));

    if (A740LlcInitAndActivate(&ops, &st)) {
        KgslW32(A740_REG_GBIF_SCACHE_CNTL1, A740LlcGbifCntl1(SM8550_LLCC_SLICE_GPU));
        KgslW32(A740_REG_GBIF_SCACHE_CNTL0, A740LlcGbifCntl0(SM8550_LLCC_SLICE_GPU));
        DsbSy();
        sc0 = KgslR32(A740_REG_GBIF_SCACHE_CNTL0);
        sc1 = KgslR32(A740_REG_GBIF_SCACHE_CNTL1);
        g_LlccGpuActive = TRUE;
        g_LlccHtwActive = (st.HtwActive != 0) ? TRUE : FALSE;
    } else {
        g_LlccGpuActive = FALSE;
        g_LlccHtwActive = FALSE;
    }

    LogPrint("hw: SM8550 LLCC ver=0x%08x banks=%u gpu(a0=%x a1=%x a2=%x prog=%d st=%x->%x act=%d) "
             "htw(a1=%x prog=%d st=%x->%x act=%d) scache=0x%08x/0x%08x\n",
             st.Version, st.NumBanks,
             st.GpuAttr0, st.GpuAttr1, st.GpuAttr2, st.GpuProgrammed,
             st.GpuStatusBefore, st.GpuStatusAfter, st.GpuActive,
             st.HtwAttr1, st.HtwProgrammed,
             st.HtwStatusBefore, st.HtwStatusAfter, st.HtwActive,
             sc0, sc1);
}

static BOOLEAN ProgramA740AndStartCpLocked(PUCHAR fwBuf)
{
    ULONG zapLen = 0;

    KgslW32(0x3C45u, 0u);
    KgslW32(0x0016u, 0u);
    KgslW32(0xF803u, 0u); KgslW32(0xF800u, 0u); KgslW32(0xF801u, 0u); KgslW32(0xF802u, 0u);

    for (ULONG i = 0; i < 3u; i++) GmuDwW32(kA750AoHwcg[i][0], kA750AoHwcg[i][1]);
    for (ULONG i = 0; i < 5u; i++) KgslW32(kA750Gbif[i][0], kA750Gbif[i][1]);
    /* SM8650 A750: GBIF_CX_CONFIG[31:29] = 1 (stock gen7_9_1 GBIF init) */
    KgslW32(0x3C00u, (KgslR32(0x3C00u) & ~(7u << 29)) | (1u << 29));
    HwLlcActivateLocked();

    KgslW32(0x0E3Au, 0x010240E0u); KgslW32(0x050Bu, 0xFFFFFFFFu);
    KgslW32(0x0E09u, 0xFFFFF000u); KgslW32(0x0E0Au, 0x0001FFFFu);
    KgslW32(0x0E07u, 0xFFFFF000u); KgslW32(0x0E08u, 0x0001FFFFu);
    KgslW32(0x0E0Bu, 0x01000000u); KgslW32(0x0E0Cu, 0u);
    KgslW32(0x0E0Du, 0x012FFFFFu); KgslW32(0x0E0Eu, 0u);
    KgslW32(0x0E17u, 0x00800000u); KgslW32(0x098Du, 1u);
    KgslW32(0x0500u, 1u);          KgslW32(0x001Fu, 0x40CFFFFFu); /* Mainline A740 REG_A6XX_RBBM_INTERFACE_HANG_INT_CNTL: (1<<30)|0xcfffff */
    KgslW32(0x0E19u, 0x00000081u); KgslW32(0x0E3Cu, 0x0006690Eu);

    KgslW32(0x084Fu, 0x0000000Bu);
    for (ULONG i = 0; i < 48u; i++) {
        if (kA750Protect[i][1] != 0u) KgslW32(kA750Protect[i][0], kA750Protect[i][1]);
    }

    KgslW32(0x0844u, 0x6Fu); KgslW32(0x0AD0u, 0x0Fu); KgslW32(0x0B31u, 0x0Fu);
    KgslW32(0x0841u, 1u);   KgslW32(0x0ADAu, 1u);   KgslW32(0x0B30u, 1u);
    if (g_AqeLoaded) {
        ULONGLONG vaAqe = g_KernVaBase + A740_OFF_AQE;
        KgslW32(0x0B70u, (ULONG)vaAqe);        KgslW32(0x0B71u, (ULONG)(vaAqe >> 32));
        KgslW32(0x0B72u, (ULONG)vaAqe);        KgslW32(0x0B73u, (ULONG)(vaAqe >> 32));
        KgslW32(0x0B78u, 1u); /* CP_AQE_APRIV_CNTL BIT(0): privileged AQE I-cache fetches */
    } else {
        KgslW32(0x0B78u, 0u);
    }
    KgslW32(0x8E28u, KgslR32(0x8E28u) | 0x00080000u); /* RB_CMP_DBG_ECO_CNTL bit19 (A750) */
    KgslW32(0xB602u, 0x000C0700u);                   /* TPL1_DBG_ECO_CNTL1 (A750) */
    KgslW32(0x8E08u, 0x00000816u); KgslW32(0xB604u, 0x00000006u); KgslW32(0xAE02u, 0x00000026u);
    KgslW32(0xB609u, 0x3FE05FF4u); KgslW32(0xB60Au, 0x3FA0EBEEu);
    KgslW32(0xB60Bu, 0x3F5193EDu); KgslW32(0xB60Cu, 0x3F0243F0u);
    for (ULONG pipe = 1u; pipe <= 2u; pipe++) {
        KgslW32(0x0A00u, pipe << 12);
        KgslW32(0x8602u, 0x00000060u);
    }
    KgslW32(0x0A00u, 0u); KgslW32(0x0E01u, 0x00600000u); KgslW32(0x0534u, 1u);

    /* A750 CP clock-gating P2S handshake (PadA750Cp.inc padEnableA750CpClockGating) */
    KgslW32(0x00ADu, 1u);   /* RBBM_CLOCK_CNTL_GLOBAL */
    KgslW32(0x011Eu, 1u);   /* RBBM_CGC_GLOBAL_LOAD_CMD */
    KgslW32(0x011Fu, 1u);   /* RBBM_CGC_P2S_TRIG_CMD */
    DsbSy();
    {
        BOOLEAN cgcOk = FALSE;
        for (ULONG i = 0; i < 10u; i++) {
            StallUs(1000u);
            if ((KgslR32(0x0122u) & 1u) != 0u) { cgcOk = TRUE; break; }
        }
        KgslW32(0x00ADu, 0u);
        DsbSy();
        LogPrintSync("hw: A750 CGC P2S status=%x ok=%u\n", KgslR32(0x0122u), cgcOk ? 1u : 0u);
    }

    GmuDwW32(0x23B0Eu, 0xFF000000u);
    GmuDwW32(0x1F841u, (GmuDwR32(0x1F841u) & ~0xFFu) | 0x20u);
    /* v1.2.6.2: RMW like PadA750HfiStartup.inc:338-341; never clobber firmware selector/enable bits. */
    GmuDwW32(0x1F842u, (GmuDwR32(0x1F842u) & ~0xFFu) | 4u);
    GmuDwW32(0x1F840u, GmuDwR32(0x1F840u) | 1u | (1u << 4));
    KgslW32(0x0038u, 0u);          /* Keep RBBM_INT_0 masked during polled CP_ME_INIT + ZAP while g_HwReady == FALSE! */
    KgslW32(0x0037u, 0xFFFFFFFFu); /* Clear stale RBBM_INT_0 status (prevents unclaimed level-IRQ storm on GIC_SPI 300) */
    DsbSy();
    (void)KgslR32(0x0201u);

    RtlZeroMemory((PVOID)g_MemptrsVa, PAGE_SIZE);
    ULONGLONG initDefTtbr0 = ((g_DefaultAs != NULL) ? g_DefaultAs->L1Pa : 0ULL) |
                             ((ULONGLONG)((g_DefaultAs != NULL) ? g_DefaultAs->Asid : A740_ASID_KERNEL_CB0) << 48);
    for (ULONG r = 0; r < A740_NR_RINGS; r++) {
        RtlZeroMemory((PVOID)g_RingVa[r], 8u * PAGE_SIZE);
        g_RingWptr[r] = 0u;
        g_RingRestoreWptr[r] = FALSE;
        g_RingSubmittedFence[r] = 0u;
        g_RingTtbr0Pa[r] = (g_DefaultAs != NULL) ? g_DefaultAs->L1Pa : 0ULL;
        g_RingAsid[r] = (g_DefaultAs != NULL) ? g_DefaultAs->Asid : A740_ASID_KERNEL_CB0;
        g_RingCtxSeqno[r] = 0u;
        g_RingLastPreemptGen[r] = 0u;
        g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO]      = (ULONG)(initDefTtbr0 & 0xFFFFFFFFULL);
        g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO + 1u] = (ULONG)(initDefTtbr0 >> 32);
        g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO + 2u] = 0u;
    }
    InterlockedExchange(&g_TranslationFault, 0);
    InterlockedExchange((volatile LONG *)&g_PendingErrStatus, 0);
    RtlZeroMemory(g_Submitter, sizeof(g_Submitter));
    InterlockedIncrement(&g_QueueGeneration);
    RtlZeroMemory(g_FenceRingTab, sizeof(g_FenceRingTab));
    g_CurRing = 0u;
    g_NextRing = 0u;
    g_CurRingEntryRptr = 0u;
    g_CurRingEntryDone = 0u;
    g_CurRingEntryMinDw = A740_PREEMPT_MIN_DW_SMMU;
    g_CurRingNeedProgress = FALSE;
    InterlockedExchange(&g_PreemptState, A740_PREEMPT_NONE);
    if (g_IfpcEnabled) {
        /* PadA750Cp.inc: enable RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE (0x8E50) and clear
         * CP_CONTEXT_SWITCH_SMMU_INFO (0x08A1/0x08A2) BEFORE packing g_PwrupVa so SQE restores
         * 0x8E50=1 across every IFPC collapse/wake cycle. Default OFF writes nothing extra. */
        KgslW32(0x8E50u, 1u);
        KgslW32(0x08A1u, 0u);
        KgslW32(0x08A2u, 0u);
        DsbSy();
    }
    /* Exact mainline a7xx_patch_pwrup_reglist() (a6xx_gpu.c:809-879) for A750:
     * ifpc_list_len=61, preemption_list_len=16, dynamic_list_len=2 (GRAS_NC_MODE_CNTL 0x8602 for BR & BV). */
    g_PwrupVa[0] = 0; g_PwrupVa[1] = 0; g_PwrupVa[2] = 0;
    g_PwrupVa[3] = 61u | (16u << 8) | (2u << 16);
    {
        ULONG idx = 4u;
        for (ULONG i = 0; i < 61u; i++) {
            g_PwrupVa[idx++] = kA750IfpcRegs[i];
            g_PwrupVa[idx++] = KgslR32(kA750IfpcRegs[i]);
        }
        for (ULONG i = 0; i < 16u; i++) {
            g_PwrupVa[idx++] = kA750Preempt[i];
            g_PwrupVa[idx++] = KgslR32(kA750Preempt[i]);
        }
        for (ULONG pipe = 1u; pipe <= 2u; pipe++) {
            KgslW32(0x0A00u, pipe << 12);
            g_PwrupVa[idx++] = pipe << 12;
            g_PwrupVa[idx++] = 0x8602u;
            g_PwrupVa[idx++] = KgslR32(0x8602u);
        }
        KgslW32(0x0A00u, 0u);
    }
    g_PostambleLen = A740BuildPreemptPostamble((uint32_t *)g_PostambleVa, PAGE_SIZE / 4u);
    DmbSy();

    ULONGLONG vaSqe     = g_KernVaBase + A740_OFF_SQE;
    ULONGLONG vaRing    = g_KernVaBase + A740_OFF_RING;
    ULONGLONG vaMemptrs = g_KernVaBase + A740_OFF_MEMPTRS;
    ULONGLONG vaPwrup   = g_KernVaBase + A740_OFF_PWRUP;
    ULONGLONG vaBrFence = vaMemptrs + (MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR) * 4ULL;

    /* Mainline a6xx_preempt_hw_init(): clear SMMU_INFO and enable GMEM save/restore */
    KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_LO, 0u);
    KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_HI, 0u);
    KgslW32(REG_A7XX_RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE, 1u);

    KgslW32(0x0800u, (ULONG)vaRing);                KgslW32(0x0801u, (ULONG)(vaRing >> 32));
    KgslW32(0x0802u, A740_RB_CNTL_DEFAULT);
    KgslW32(0x0804u, (ULONG)vaMemptrs);             KgslW32(0x0805u, (ULONG)(vaMemptrs >> 32));
    KgslW32(0x0A98u, (ULONG)(vaMemptrs + 8ULL));    KgslW32(0x0A99u, (ULONG)((vaMemptrs + 8ULL) >> 32));
    KgslW32(0x0807u, 0u); KgslW32(0x0885u, 0u);
    KgslW32(0x0830u, (ULONG)vaSqe);                 KgslW32(0x0831u, (ULONG)(vaSqe >> 32));

    if (R32(g_Gmu, GMU_AO_AHB_FENCE_STATUS) != 0u || KgslR32(0x0806u) != 0u) {
        LogPrint("hw: pre-SQE check fail AHB=%x RPTR=%x\n",
                 R32(g_Gmu, GMU_AO_AHB_FENCE_STATUS), KgslR32(0x0806u));
        return FALSE;
    }

    KgslW32(0x0808u, 1u);
    DmbSy();

    /* CP_ME_INIT (mainline a6xx_gpu.c:944-958 mask = 0x0000014B) -> fence 1 */
    volatile ULONG *r0va = g_RingVa[0];
    r0va[0]  = Pm4Type7(0x17u, 1u); r0va[1]  = 1u << 27;
    r0va[2]  = Pm4Type7(0x48u, 7u); r0va[3]  = 0x0000014Bu;
    r0va[4]  = 3u;                  r0va[5]  = 0x20000000u;
    r0va[6]  = 2u;                  r0va[7]  = (ULONG)vaPwrup;
    r0va[8]  = (ULONG)(vaPwrup >> 32); r0va[9]  = 1u << 31;
    r0va[10] = Pm4Type4(0x0885u, 1u); r0va[11] = 1u;
    r0va[12] = Pm4Type7(0x46u, 4u); r0va[13] = 0x88000031u;
    r0va[14] = (ULONG)vaBrFence;
    r0va[15] = (ULONG)(vaBrFence >> 32); r0va[16] = 1u;
    DmbSy();
    LogPrintSync("hw: CP stage CP_ME_INIT submit\n");
    KgslW32(0x0807u, 17u);
    for (ULONG i = 0; i < 5000u; i++) {
        DmbSy();
        if (g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR] >= 1u) break;
        StallUs(100u);
    }
    if (g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR] != 1u) {
        LogPrintSync("hw: CP_ME_INIT timeout f=%u rptr=%x status=%x\n",
                 g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR], KgslR32(0x0806u), KgslR32(0x0210u));
        return FALSE;
    }

    /* Security transition: APERTURE(CB0) + ZAP PAS13 + CP_SET_SECURE_MODE(0) */
    {
        ULONGLONG avail0 = ~0ULL, avail1 = 0ULL;
        BOOLEAN apertureSupported = FALSE;
        LogPrintSync("hw: ZAP stage 0 SCM CP_SMMU_APERTURE probe(0x42000601)\n");
        if (ScmCall64(0x42000601ULL, 1ULL, 0x02000C1BULL, 0ULL, 0ULL, 0ULL, &avail0, &avail1) &&
            avail0 == 0ULL && avail1 != 0ULL) {
            apertureSupported = TRUE;
        }
        LogPrintSync("hw: ZAP stage 0 CP_SMMU_APERTURE probe avail r0=%llx r1=%llx supported=%u\n",
                     avail0, avail1, apertureSupported ? 1u : 0u);
        if (apertureSupported) {
            ULONGLONG r0 = ~0ULL, r1 = 0ULL;
            (void)ScmCall64(0x42000C1BULL, 4ULL, 0xFFFF0000ULL, 0xFFFFFFFFULL,
                            0xFFFFFFFFULL, 0xFFFFFFFFULL, &r0, &r1);
            LogPrintSync("hw: ZAP stage 0 CP_SMMU_APERTURE(CB0) r0=%llx r1=%llx (continuing)\n", r0, r1);
        } else {
            LogPrintSync("hw: ZAP stage 0 CP_SMMU_APERTURE unsupported by SCM; continuing non-secure aperture mode\n");
        }
    }

    if (KgslR32(0xF400u) != 0u) {
        if (!ReadFwPair(L"\\??\\C:\\Windows\\System32\\drivers\\adreno750\\gen70900_zap.mbn",
                        L"\\??\\C:\\Users\\Public\\gen70900_zap.mbn",
                        fwBuf, 131072u, &zapLen) || zapLen < 52u ||
            fwBuf[0] != 0x7F || fwBuf[1] != 'E' || fwBuf[2] != 'L' || fwBuf[3] != 'F') {
            LogPrint("hw: invalid/missing a740_zap.mbn\n");
            return FALSE;
        }
        ULONG phoff = Le32(fwBuf + 28), phent = Le16(fwBuf + 42), phnum = Le16(fwBuf + 44);
        ULONG hashIdx = 0;
        LogPrintSync("hw: ZAP stage 1 ELF loaded len=%x phoff=%x phnum=%u\n", zapLen, phoff, phnum);
        if (phent != 32u || phnum < 2u || phnum > 16u || (ULONGLONG)phoff + phnum * 32ULL > zapLen) return FALSE;
        for (ULONG i = 1; i < phnum; i++) {
            if (((Le32(fwBuf + phoff + i * 32u + 24u) >> 24) & 7u) == 2u) { hashIdx = i; break; }
        }
        if (hashIdx == 0) return FALSE;
        ULONGLONG zlo = ~0ULL, zhi = 0;
        BOOLEAN reloc = FALSE;
        for (ULONG i = 0; i < phnum; i++) {
            ULONG pt = Le32(fwBuf + phoff + i * 32u + 0u), fl = Le32(fwBuf + phoff + i * 32u + 24u);
            ULONG ms = Le32(fwBuf + phoff + i * 32u + 20u), pa = Le32(fwBuf + phoff + i * 32u + 12u);
            if (pt != 1u || ((fl >> 24) & 7u) == 2u || ms == 0) continue;
            if (fl & (1u << 27)) reloc = TRUE;
            if (pa < zlo) zlo = pa;
            ULONGLONG e = ((ULONGLONG)pa + ms + 0xFFFULL) & ~0xFFFULL;
            if (e > zhi) zhi = e;
        }
        if (zlo >= zhi || (zhi - zlo) > SZ_ZAP_REGION || !reloc) {
            LogPrintSync("hw: ZAP bad segment range lo=%llx hi=%llx reloc=%u\n", zlo, zhi, reloc ? 1u : 0u);
            return FALSE;
        }
        ULONG ehSz = Le32(fwBuf + phoff + 16u), hSz = Le32(fwBuf + phoff + hashIdx * 32u + 16u);
        ULONG hOff = Le32(fwBuf + phoff + hashIdx * 32u + 4u);
        ULONG metaPages = (ehSz + hSz + 0xFFFu) >> 12;
        ULONGLONG metaPa = 0;
        PUCHAR metaVa = (PUCHAR)AllocContig36(metaPages * PAGE_SIZE, &metaPa);
        if (metaVa == NULL) return FALSE;
        RtlCopyMemory(metaVa, fwBuf, ehSz);
        RtlCopyMemory(metaVa + ehSz, fwBuf + hOff, hSz);
        DmbSy();

        ULONGLONG r0 = ~0ULL, r1 = 0;
        LogPrintSync("hw: ZAP stage 2 SCM PAS_INIT_IMAGE(13) meta=%llx pages=%u eh=%x h=%x\n",
                     metaPa, metaPages, ehSz, hSz);
        (void)ScmCall64(0x42000201ULL, 2ULL | (2ULL << 6), 13ULL, metaPa, 0ULL, 0ULL, &r0, &r1);
        LogPrintSync("hw: ZAP stage 2 PAS_INIT_IMAGE(13) r0=%llx r1=%llx\n", r0, r1);
        if (r0 == 0 && r1 == 0) {
            /* SM8650 A750: stock ZAP is relocated into fixed PA 0x9B09A000, 0x1000 bytes
             * (gen70900_zap.mbn PT_LOAD p_paddr=0x1000 maps to region offset 0). */
            LogPrintSync("hw: ZAP stage 3 SCM PAS_MEM_SETUP(13) pa=%llx bytes=%llx\n",
                         PA_ZAP_REGION, ZAP_RELOCATED_BYTES);
            (void)ScmCall64(0x42000202ULL, 3ULL, 13ULL, PA_ZAP_REGION, ZAP_RELOCATED_BYTES, 0ULL, &r0, &r1);
            LogPrintSync("hw: ZAP stage 3 PAS_MEM_SETUP(13) r0=%llx r1=%llx\n", r0, r1);
        }
        if (r0 == 0 && r1 == 0) {
            volatile UCHAR * zreg;
            /* v1.0.4.0 safety: never map/write a reservation that overlaps RAM. */
            if (!HwPaOutsideRam(PA_ZAP_REGION, SZ_ZAP_REGION)) {
                LogPrintSync("hw: ZAP reservation %llx overlaps RAM -> abort copy\n", PA_ZAP_REGION);
                MmFreeContiguousMemorySpecifyCache(metaVa, metaPages * PAGE_SIZE, MmNonCached);
                return FALSE;
            }
            LogPrintSync("hw: ZAP stage 4 mapping reservation pa=%llx size=%x\n", PA_ZAP_REGION, SZ_ZAP_REGION);
            zreg = MapIo(PA_ZAP_REGION, SZ_ZAP_REGION);
            if (zreg == NULL) {
                LogPrintSync("hw: ZAP MapIo(%llx) failed\n", PA_ZAP_REGION);
                MmFreeContiguousMemorySpecifyCache(metaVa, metaPages * PAGE_SIZE, MmNonCached);
                return FALSE;
            }
            for (ULONG i = 0; i < phnum; i++) {
                ULONG pt = Le32(fwBuf + phoff + i * 32u + 0u), fl = Le32(fwBuf + phoff + i * 32u + 24u);
                ULONG ms = Le32(fwBuf + phoff + i * 32u + 20u);
                if (pt != 1u || ((fl >> 24) & 7u) == 2u || ms == 0) continue;
                ULONGLONG pa = Le32(fwBuf + phoff + i * 32u + 12u);
                ULONG fs = Le32(fwBuf + phoff + i * 32u + 16u), fo = Le32(fwBuf + phoff + i * 32u + 4u);
                if (pa < ZAP_LOAD_BASE || (pa - ZAP_LOAD_BASE) + ms > ZAP_LOAD_BASE ||
                    (pa - ZAP_LOAD_BASE) + ms > SZ_ZAP_REGION || fs > ms ||
                    fo + fs > zapLen) {
                    LogPrintSync("hw: ZAP bad PT_LOAD pa=%llx fs=%x ms=%x fo=%x\n", pa, fs, ms, fo);
                    MmUnmapIoSpace((PVOID)zreg, SZ_ZAP_REGION);
                    MmFreeContiguousMemorySpecifyCache(metaVa, metaPages * PAGE_SIZE, MmNonCached);
                    return FALSE;
                }
                ULONG at = (ULONG)(pa - ZAP_LOAD_BASE);
                for (ULONG b = 0; b < fs; b++) zreg[at + b] = fwBuf[fo + b];
                for (ULONG b = fs; b < ms; b++) zreg[at + b] = 0;
            }
            DmbSy();
            for (ULONG i = 0; i < phnum; i++) {
                ULONG pt = Le32(fwBuf + phoff + i * 32u + 0u), fl = Le32(fwBuf + phoff + i * 32u + 24u);
                ULONG ms = Le32(fwBuf + phoff + i * 32u + 20u);
                if (pt != 1u || ((fl >> 24) & 7u) == 2u || ms == 0) continue;
                ULONGLONG pa = Le32(fwBuf + phoff + i * 32u + 12u);
                ULONG fs = Le32(fwBuf + phoff + i * 32u + 16u), fo = Le32(fwBuf + phoff + i * 32u + 4u);
                ULONG at = (ULONG)(pa - ZAP_LOAD_BASE);
                for (ULONG b = 0; b < fs; b++) {
                    if (zreg[at + b] != fwBuf[fo + b]) {
                        LogPrintSync("hw: ZAP verify mismatch at=%x b=%x\n", at, b);
                        MmUnmapIoSpace((PVOID)zreg, SZ_ZAP_REGION);
                        MmFreeContiguousMemorySpecifyCache(metaVa, metaPages * PAGE_SIZE, MmNonCached);
                        return FALSE;
                    }
                }
            }
            LogPrintSync("hw: ZAP stage 5 image copied+verified at %llx\n", PA_ZAP_REGION);
            MmUnmapIoSpace((PVOID)zreg, SZ_ZAP_REGION); /* MUST unmap BEFORE PAS_AUTH_RESET! */
            LogPrintSync("hw: ZAP stage 6 SCM PAS_AUTH_RESET(13) begin\n");
            (void)ScmCall64(0x42000205ULL, 1ULL, 13ULL, 0ULL, 0ULL, 0ULL, &r0, &r1);
            LogPrintSync("hw: ZAP stage 6 PAS_AUTH_RESET(13) r0=%llx r1=%llx\n", r0, r1);
        }
        MmFreeContiguousMemorySpecifyCache(metaVa, metaPages * PAGE_SIZE, MmNonCached);
        if (r0 != 0 || r1 != 0) {
            LogPrintSync("hw: ZAP authentication failed r0=%llx r1=%llx\n", r0, r1);
            return FALSE;
        }
        g_ZapLoaded = TRUE;
        LogPrintSync("hw: ZAP stage 7 authentication OK\n");
    }

    r0va[17] = Pm4Type7(0x66u, 1u); r0va[18] = 0u;
    r0va[19] = Pm4Type4(0x0885u, 1u); r0va[20] = 2u;
    r0va[21] = Pm4Type7(0x46u, 4u); r0va[22] = 0x88000031u;
    r0va[23] = (ULONG)vaBrFence;
    r0va[24] = (ULONG)(vaBrFence >> 32); r0va[25] = 2u;
    DmbSy();
    KgslW32(0x0807u, 26u);
    for (ULONG i = 0; i < 5000u; i++) {
        DmbSy();
        if (g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR] >= 2u) break;
        StallUs(100u);
    }
    if (g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR] != 2u || KgslR32(0xF400u) != 0u) {
        LogPrintSync("hw: SECVID non-sec transition fail f=%u trust=%x\n",
                 g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR], KgslR32(0xF400u));
        return FALSE;
    }

    ULONG r0Wptr = 26u;
    ULONG baseFence = 2u;
    if (g_ActiveRings > 1u && g_PreemptRecVa[0] != NULL && g_PreemptRecVa[1] != NULL &&
        g_PreemptRecVa[2] != NULL && g_PreemptSmmuVa != NULL) {
        /* Exact mainline a7xx_preempt_start() (a6xx_gpu.c:881-899):
         * Turn CP protection off, set RING[0] NON_SECURE_SAVE_ADDR + postamble, and yield the floor
         * so SQE initializes its preemption state machine before any cross-ring switch! */
        ULONGLONG rec0Iova  = g_KernVaBase + A740_OFF_PREEMPT_REC_BASE;
        ULONGLONG rec1Iova  = g_KernVaBase + A740_OFF_PREEMPT_REC_BASE + 1ULL * A740_PREEMPT_REC_STRIDE;
        ULONGLONG rec2Iova  = g_KernVaBase + A740_OFF_PREEMPT_REC_BASE + 2ULL * A740_PREEMPT_REC_STRIDE;
        ULONGLONG smmu1Iova = g_KernVaBase + A740_OFF_PREEMPT_SMMU + 1ULL * PAGE_SIZE;
        ULONGLONG smmu2Iova = g_KernVaBase + A740_OFF_PREEMPT_SMMU + 2ULL * PAGE_SIZE;
        ULONGLONG postIova  = g_KernVaBase + A740_OFF_PREEMPT_POSTAMBLE;
        ULONGLONG scratchIova = g_KernVaBase + A740_OFF_SCRATCH;
        volatile ULONG *scratchVa = g_SysPoolVa + (34u * PAGE_SIZE) / 4u;
        uint32_t pseudoPkt[24];
        uint32_t pseudoDw = A740EmitSetPseudoReg(pseudoPkt, 24u, rec0Iova, postIova, g_PostambleLen);

        r0va[r0Wptr++] = Pm4Type7(0x17u, 1u); /* CP_THREAD_CONTROL(SYNC | BOTH) */
        r0va[r0Wptr++] = A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH;
        r0va[r0Wptr++] = Pm4Type7(0x5Fu, 1u); /* CP_SET_PROTECTED_MODE(0) */
        r0va[r0Wptr++] = 0u;
        r0va[r0Wptr++] = Pm4Type7(0x17u, 1u); /* CP_THREAD_CONTROL(BR) */
        r0va[r0Wptr++] = A740_CP_THREAD_BR;
        for (uint32_t k = 0u; k < pseudoDw; k++) {
            r0va[r0Wptr++] = pseudoPkt[k];
        }
        /* CRITICAL (mainline a6xx_gpu.c:624-632): MUST restore CP_THREAD_CONTROL(BOTH) BEFORE
         * CP_CONTEXT_SWITCH_YIELD! Otherwise BV skips YIELD and SQE stalls forever (cntl=0x11)! */
        r0va[r0Wptr++] = Pm4Type7(0x17u, 1u); /* CP_THREAD_CONTROL(BOTH) */
        r0va[r0Wptr++] = A740_CP_THREAD_BOTH;
        r0va[r0Wptr++] = Pm4Type7(A740_CP_CONTEXT_SWITCH_YIELD, 4u);
        r0va[r0Wptr++] = 0u;
        r0va[r0Wptr++] = 0u;
        r0va[r0Wptr++] = 1u;
        r0va[r0Wptr++] = 0u;
        DmbSy();
        KgslW32(0x0807u, r0Wptr);
        for (ULONG i = 0; i < 5000u; i++) {
            DmbSy();
            if ((KgslR32(0x0806u) & KGSL_RING_MASK) == r0Wptr) break;
            StallUs(100u);
        }
        if ((KgslR32(0x0806u) & KGSL_RING_MASK) != r0Wptr) {
            LogPrint("hw: a7xx_preempt_start timeout rptr=%x want=%x status=%x cpInt=%x prot=%x -> single-ring fallback\n",
                     KgslR32(0x0806u), r0Wptr, KgslR32(0x0210u), KgslR32(0x0823u), KgslR32(0x0824u));
            g_PreemptSelfTestFailed = TRUE;
            return FALSE;
        }
        g_RingWptr[0] = r0Wptr;
        g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_RPTR] = r0Wptr;
        g_PreemptRecVa[0]->rptr = r0Wptr;
        g_PreemptRecVa[0]->wptr = r0Wptr;

        /* 20ms live hardware preemption self-test (RING[0] -> RING[2] -> RING[1] with real NOP IB1 -> RING[2]):
         * Verifies ring-level CP_CONTEXT_SWITCH_CNTL + RING[1] protected IB1 execution on this silicon before
         * handing GPU to Windows; falls back cleanly to single-ring if anything stalls or faults! */
        volatile ULONG *r2va = g_RingVa[2];
        ULONG r2Wptr = 0u;
        ULONGLONG vaBrFence2 = vaMemptrs + (MEMPTRS_RING(2u) + MEMPTRS_OFF_FENCE_BR) * 4ULL;
        uint32_t pseudo2Dw = A740EmitSetPseudoReg(pseudoPkt, 24u, rec2Iova, postIova, g_PostambleLen);
        r2va[r2Wptr++] = Pm4Type7(0x17u, 1u); r2va[r2Wptr++] = A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH;
        r2va[r2Wptr++] = Pm4Type7(0x5Fu, 1u); r2va[r2Wptr++] = 0u;
        r2va[r2Wptr++] = Pm4Type7(0x17u, 1u); r2va[r2Wptr++] = A740_CP_THREAD_BR;
        for (uint32_t k = 0u; k < pseudo2Dw; k++) {
            r2va[r2Wptr++] = pseudoPkt[k];
        }
        r2va[r2Wptr++] = Pm4Type4(0x0885u, 1u); r2va[r2Wptr++] = 3u;
        r2va[r2Wptr++] = Pm4Type7(0x46u, 4u);   r2va[r2Wptr++] = 0x88000031u;
        r2va[r2Wptr++] = (ULONG)vaBrFence2;     r2va[r2Wptr++] = (ULONG)(vaBrFence2 >> 32);
        r2va[r2Wptr++] = 3u;
        r2va[r2Wptr++] = Pm4Type7(0x17u, 1u);   r2va[r2Wptr++] = A740_CP_THREAD_BOTH;
        r2va[r2Wptr++] = Pm4Type7(A740_CP_CONTEXT_SWITCH_YIELD, 4u);
        r2va[r2Wptr++] = 0u; r2va[r2Wptr++] = 0u; r2va[r2Wptr++] = 1u; r2va[r2Wptr++] = 0u;

        A740_CP_SMMU_INFO *sinfo2 = (A740_CP_SMMU_INFO *)((PUCHAR)g_PreemptSmmuVa + 2u * PAGE_SIZE);
        ULONGLONG testAsid17Ttbr0 = g_DefaultAs->L1Pa | (17ULL << 48);
        sinfo2->ttbr0 = testAsid17Ttbr0;
        sinfo2->context_idr = 0u;
        g_PreemptRecVa[2]->rptr = 0u;
        g_PreemptRecVa[2]->wptr = r2Wptr;
        DsbSy();

        KgslW32(0x0037u, 0xFFFFFFFFu);
        DsbSy();
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_LO, (ULONG)smmu2Iova);
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_HI, (ULONG)(smmu2Iova >> 32));
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_LO, (ULONG)rec2Iova);
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_HI, (ULONG)(rec2Iova >> 32));
        DmbSy();
        ULONG testCntl = A7XX_CP_CTX_SW_CNTL_LEVEL_RING | A7XX_CP_CTX_SW_CNTL_STOP;
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, testCntl);
        DmbSy();

        ULONG waitUs = 0u;
        BOOLEAN swOk = FALSE;
        for (ULONG i = 0; i < 200u; i++) {
            DmbSy();
            ULONG cntlNow = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL);
            if ((cntlNow & A7XX_CP_CTX_SW_CNTL_STOP) == 0u &&
                g_MemptrsVa[MEMPTRS_RING(2u) + MEMPTRS_OFF_FENCE_BR] >= 3u &&
                (KgslR32(0x0806u) & KGSL_RING_MASK) == r2Wptr) {
                swOk = TRUE;
                waitUs = i * 100u;
                break;
            }
            StallUs(100u);
        }
        if (!swOk || KgslR32(0x0823u) != 0u || KgslR32(0x0824u) != 0u) {
            LogPrint("hw: 4-ring HW preemption SELF-TEST(0->2) FAILED (cntl=0x%x int0=0x%x rbbm=0x%x cpInt=0x%x hwFault=0x%x prot=0x%x rptr=0x%x f2=%u) -> single-ring fallback!\n",
                     KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL), KgslR32(0x0201u), KgslR32(0x0210u),
                     KgslR32(0x0823u), KgslR32(0x0821u), KgslR32(0x0824u), KgslR32(0x0806u),
                     g_MemptrsVa[MEMPTRS_RING(2u) + MEMPTRS_OFF_FENCE_BR]);
            KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, 0u);
            g_PreemptSelfTestFailed = TRUE;
            return FALSE;
        }
        g_RingWptr[2] = r2Wptr;
        g_MemptrsVa[MEMPTRS_RING(2u) + MEMPTRS_OFF_RPTR] = r2Wptr;
        g_PreemptRecVa[2]->rptr = r2Wptr;
        g_PreemptRecVa[2]->wptr = r2Wptr;
        USHORT preemptTestHwAsid = (USHORT)((((ULONGLONG)R32(g_Smmu, CB0_OFF + 0x24u) << 32) |
                                             R32(g_Smmu, CB0_OFF + 0x20u)) >> 48);
        sinfo2->ttbr0 = initDefTtbr0;
        DsbSy();

        /* Step 2: Live test RING[2] -> RING[1] with NOP IB1 on BOTH BR+BV, then RING[1] -> RING[2] */
        scratchVa[0] = Pm4Type7(0x10u, 1u); /* CP_NOP(1) */
        scratchVa[1] = 0u;
        volatile ULONG *r1va = g_RingVa[1];
        ULONG r1Wptr = 0u;
        ULONGLONG vaBrFence1 = vaMemptrs + (MEMPTRS_RING(1u) + MEMPTRS_OFF_FENCE_BR) * 4ULL;
        ULONGLONG vaBvFence1 = vaMemptrs + (MEMPTRS_RING(1u) + MEMPTRS_OFF_FENCE_BV) * 4ULL;
        uint32_t pseudo1Dw = A740EmitSetPseudoReg(pseudoPkt, 24u, rec1Iova, postIova, g_PostambleLen);
        r1va[r1Wptr++] = Pm4Type7(0x17u, 1u); r1va[r1Wptr++] = A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH;
        r1va[r1Wptr++] = Pm4Type7(0x5Fu, 1u); r1va[r1Wptr++] = 0u;
        r1va[r1Wptr++] = Pm4Type7(0x17u, 1u); r1va[r1Wptr++] = A740_CP_THREAD_SYNC | A740_CP_THREAD_BR;
        for (uint32_t k = 0u; k < pseudo1Dw; k++) {
            r1va[r1Wptr++] = pseudoPkt[k];
        }
        r1va[r1Wptr++] = Pm4Type7(0x17u, 1u); r1va[r1Wptr++] = A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH;
        r1va[r1Wptr++] = Pm4Type7(0x65u, 1u); r1va[r1Wptr++] = 0x00000101u;
        r1va[r1Wptr++] = Pm4Type7(0x65u, 1u); r1va[r1Wptr++] = 0x0000000Du;
        r1va[r1Wptr++] = Pm4Type7(0x3Fu, 3u); r1va[r1Wptr++] = (ULONG)scratchIova;
        r1va[r1Wptr++] = (ULONG)(scratchIova >> 32); r1va[r1Wptr++] = 2u;
        r1va[r1Wptr++] = Pm4Type7(0x65u, 1u); r1va[r1Wptr++] = 0x0000000Eu;
        r1va[r1Wptr++] = Pm4Type7(0x17u, 1u); r1va[r1Wptr++] = A740_CP_THREAD_BV;
        r1va[r1Wptr++] = Pm4Type7(0x46u, 4u); r1va[r1Wptr++] = 0x08000031u;
        r1va[r1Wptr++] = (ULONG)vaBvFence1;   r1va[r1Wptr++] = (ULONG)(vaBvFence1 >> 32); r1va[r1Wptr++] = 4u;
        r1va[r1Wptr++] = Pm4Type7(0x17u, 1u); r1va[r1Wptr++] = A740_CP_THREAD_BR;
        r1va[r1Wptr++] = Pm4Type7(0x14u, 4u); r1va[r1Wptr++] = 0u;
        r1va[r1Wptr++] = (ULONG)vaBvFence1;   r1va[r1Wptr++] = (ULONG)(vaBvFence1 >> 32); r1va[r1Wptr++] = 4u;
        r1va[r1Wptr++] = Pm4Type7(0x46u, 4u); r1va[r1Wptr++] = 0x88000031u;
        r1va[r1Wptr++] = (ULONG)vaBrFence1;   r1va[r1Wptr++] = (ULONG)(vaBrFence1 >> 32); r1va[r1Wptr++] = 4u;
        r1va[r1Wptr++] = Pm4Type7(0x17u, 1u); r1va[r1Wptr++] = A740_CP_THREAD_BOTH;
        r1va[r1Wptr++] = Pm4Type7(0x65u, 1u); r1va[r1Wptr++] = 0x00000100u;
        r1va[r1Wptr++] = Pm4Type7(A740_CP_CONTEXT_SWITCH_YIELD, 4u);
        r1va[r1Wptr++] = 0u; r1va[r1Wptr++] = 0u; r1va[r1Wptr++] = 1u; r1va[r1Wptr++] = 0u;

        A740_CP_SMMU_INFO *sinfo1 = (A740_CP_SMMU_INFO *)((PUCHAR)g_PreemptSmmuVa + 1u * PAGE_SIZE);
        sinfo1->ttbr0 = initDefTtbr0;
        sinfo1->context_idr = 0u;
        g_PreemptRecVa[1]->rptr = 0u;
        g_PreemptRecVa[1]->wptr = r1Wptr;
        DmbSy();

        KgslW32(0x0037u, 0xFFFFFFFFu);
        DsbSy();
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_LO, (ULONG)smmu1Iova);
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_HI, (ULONG)(smmu1Iova >> 32));
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_LO, (ULONG)rec1Iova);
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_HI, (ULONG)(rec1Iova >> 32));
        DmbSy();
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, testCntl);
        DmbSy();

        BOOLEAN sw1Ok = FALSE;
        for (ULONG i = 0; i < 200u; i++) {
            DmbSy();
            ULONG cntlNow = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL);
            if ((cntlNow & A7XX_CP_CTX_SW_CNTL_STOP) == 0u &&
                g_MemptrsVa[MEMPTRS_RING(1u) + MEMPTRS_OFF_FENCE_BR] >= 4u &&
                (KgslR32(0x0806u) & KGSL_RING_MASK) == r1Wptr) {
                sw1Ok = TRUE;
                break;
            }
            StallUs(100u);
        }
        if (!sw1Ok || KgslR32(0x0823u) != 0u || KgslR32(0x0824u) != 0u) {
            LogPrint("hw: 4-ring HW preemption SELF-TEST(2->1+IB1) FAILED (cntl=0x%x int0=0x%x rbbm=0x%x cpInt=0x%x prot=0x%x rptr=0x%x want=0x%x f1=%u) -> single-ring fallback!\n",
                     KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL), KgslR32(0x0201u), KgslR32(0x0210u),
                     KgslR32(0x0823u), KgslR32(0x0824u), KgslR32(0x0806u), r1Wptr,
                     g_MemptrsVa[MEMPTRS_RING(1u) + MEMPTRS_OFF_FENCE_BR]);
            KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, 0u);
            g_PreemptSelfTestFailed = TRUE;
            return FALSE;
        }
        g_RingWptr[1] = r1Wptr;
        g_MemptrsVa[MEMPTRS_RING(1u) + MEMPTRS_OFF_RPTR] = r1Wptr;
        g_PreemptRecVa[1]->rptr = r1Wptr;
        g_PreemptRecVa[1]->wptr = r1Wptr;

        /* Switch back RING[1] -> RING[2] and re-arm RING[2] pseudo-reg + YIELD before testing 2 -> 0!
         * Restoring an already-empty ring (rptr==wptr) without re-executing CP_SET_PSEUDO_REG left
         * SQE's NON_SECURE_SAVE_ADDR uninitialized on the very next switch out of RING[2]. */
        pseudo2Dw = A740EmitSetPseudoReg(pseudoPkt, 24u, rec2Iova, postIova, g_PostambleLen);
        r2va[r2Wptr++] = Pm4Type7(0x17u, 1u); r2va[r2Wptr++] = A740_CP_THREAD_BR;
        for (uint32_t k = 0u; k < pseudo2Dw; k++) {
            r2va[r2Wptr++] = pseudoPkt[k];
        }
        r2va[r2Wptr++] = Pm4Type7(0x17u, 1u); r2va[r2Wptr++] = A740_CP_THREAD_BOTH;
        r2va[r2Wptr++] = Pm4Type7(A740_CP_CONTEXT_SWITCH_YIELD, 4u);
        r2va[r2Wptr++] = 0u; r2va[r2Wptr++] = 0u; r2va[r2Wptr++] = 1u; r2va[r2Wptr++] = 0u;
        g_PreemptRecVa[2]->wptr = r2Wptr;
        DmbSy();
        KgslW32(0x0037u, 0xFFFFFFFFu);
        DsbSy();
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_LO, (ULONG)smmu2Iova);
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_HI, (ULONG)(smmu2Iova >> 32));
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_LO, (ULONG)rec2Iova);
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_HI, (ULONG)(rec2Iova >> 32));
        DmbSy();
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, testCntl);
        DmbSy();
        BOOLEAN swBackOk = FALSE;
        for (ULONG i = 0; i < 200u; i++) {
            DmbSy();
            if ((KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL) & A7XX_CP_CTX_SW_CNTL_STOP) == 0u &&
                (KgslR32(0x0806u) & KGSL_RING_MASK) == r2Wptr) {
                swBackOk = TRUE;
                break;
            }
            StallUs(100u);
        }
        if (!swBackOk || KgslR32(0x0823u) != 0u) {
            LogPrint("hw: 4-ring HW preemption SELF-TEST(1->2) FAILED (cntl=0x%x cpInt=0x%x rptr=0x%x) -> single-ring fallback!\n",
                     KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL), KgslR32(0x0823u), KgslR32(0x0806u));
            KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, 0u);
            g_PreemptSelfTestFailed = TRUE;
            return FALSE;
        }
        g_RingWptr[2] = r2Wptr;
        g_MemptrsVa[MEMPTRS_RING(2u) + MEMPTRS_OFF_RPTR] = r2Wptr;
        g_PreemptRecVa[2]->rptr = r2Wptr;
        g_PreemptRecVa[2]->wptr = r2Wptr;

        /* Step 3: Live test RING[2] -> RING[0] and re-arm RING[0] pseudo-reg + YIELD so
         * DWM's first REALTIME ring 0 submission executes immediately with zero boot fault! */
        ULONGLONG smmu0Iova = g_KernVaBase + A740_OFF_PREEMPT_SMMU;
        uint32_t pseudo0Dw = A740EmitSetPseudoReg(pseudoPkt, 24u, rec0Iova, postIova, g_PostambleLen);
        r0va[r0Wptr++] = Pm4Type7(0x17u, 1u); r0va[r0Wptr++] = A740_CP_THREAD_BR;
        for (uint32_t k = 0u; k < pseudo0Dw; k++) {
            r0va[r0Wptr++] = pseudoPkt[k];
        }
        r0va[r0Wptr++] = Pm4Type7(0x17u, 1u); r0va[r0Wptr++] = A740_CP_THREAD_BOTH;
        r0va[r0Wptr++] = Pm4Type7(A740_CP_CONTEXT_SWITCH_YIELD, 4u);
        r0va[r0Wptr++] = 0u; r0va[r0Wptr++] = 0u; r0va[r0Wptr++] = 1u; r0va[r0Wptr++] = 0u;
        A740_CP_SMMU_INFO *sinfo0 = (A740_CP_SMMU_INFO *)g_PreemptSmmuVa;
        sinfo0->ttbr0 = initDefTtbr0;
        sinfo0->context_idr = 0u;
        g_PreemptRecVa[0]->wptr = r0Wptr;
        DmbSy();
        KgslW32(0x0037u, 0xFFFFFFFFu);
        DsbSy();
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_LO, (ULONG)smmu0Iova);
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_HI, (ULONG)(smmu0Iova >> 32));
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_LO, (ULONG)rec0Iova);
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_HI, (ULONG)(rec0Iova >> 32));
        DmbSy();
        KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, testCntl);
        DmbSy();
        BOOLEAN sw0Ok = FALSE;
        for (ULONG i = 0; i < 200u; i++) {
            DmbSy();
            if ((KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL) & A7XX_CP_CTX_SW_CNTL_STOP) == 0u &&
                (KgslR32(0x0806u) & KGSL_RING_MASK) == r0Wptr) {
                sw0Ok = TRUE;
                break;
            }
            StallUs(100u);
        }
        if (!sw0Ok || KgslR32(0x0823u) != 0u) {
            LogPrint("hw: 4-ring HW preemption SELF-TEST(2->0) FAILED (cntl=0x%x cpInt=0x%x rptr=0x%x) -> single-ring fallback!\n",
                     KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL), KgslR32(0x0823u), KgslR32(0x0806u));
            KgslW32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, 0u);
            g_PreemptSelfTestFailed = TRUE;
            return FALSE;
        }
        g_RingWptr[0] = r0Wptr;
        g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_RPTR] = r0Wptr;
        g_PreemptRecVa[0]->rptr = r0Wptr;
        g_PreemptRecVa[0]->wptr = r0Wptr;
        LogPrint("hw: 4-ring HW preemption SELF-TEST PASSED (0->2->1+IB1->2->0 in %uus, cntl=0x%x, int0=0x%x, r0=%u r1=%u r2=%u smmuSwAsid=%u)\n",
                 waitUs, KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL), KgslR32(0x0201u),
                 r0Wptr, r1Wptr, r2Wptr, (ULONG)preemptTestHwAsid);
        g_CurRing = 0u;
        baseFence = 4u;
    } else {
        /* Single-ring mode: disable ringbuffer protected mode ONCE at boot (mainline a7xx_preempt_start
         * parity; HW APRIV enforces CP_PROTECT inside IB1/IB2 automatically so submits never toggle 0x5F). */
        r0va[r0Wptr++] = Pm4Type7(0x17u, 1u);
        r0va[r0Wptr++] = A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH;
        r0va[r0Wptr++] = Pm4Type7(0x5Fu, 1u);
        r0va[r0Wptr++] = 0u;
        DmbSy();
        KgslW32(0x0807u, r0Wptr);
        for (ULONG i = 0; i < 5000u; i++) {
            DmbSy();
            if ((KgslR32(0x0806u) & KGSL_RING_MASK) == r0Wptr) break;
            StallUs(100u);
        }
        g_RingWptr[0] = r0Wptr;
        g_MemptrsVa[MEMPTRS_RING(0u) + MEMPTRS_OFF_RPTR] = r0Wptr;
        if (g_PreemptRecVa[0] != NULL) {
            g_PreemptRecVa[0]->rptr = r0Wptr;
            g_PreemptRecVa[0]->wptr = r0Wptr;
        }
    }

    if (g_NextFence <= (baseFence + 1u)) {
        g_NextFence = baseFence + 1u;
    } else {
        /* Keep fence counter strictly monotonic across HwRecover() so pre-reset waiters
         * unblock immediately instead of cascading into repeated 5-second GPU resets. */
        g_NextFence += 16u;
        for (ULONG r = 0; r < A740_NR_RINGS; r++) {
            g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR] = g_NextFence - 1u;
            g_RingSubmittedFence[r] = g_NextFence - 1u;
        }
        DmbSy();
    }
    for (ULONG r = 0; r < A740_NR_RINGS; r++) {
        if (g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR] < baseFence) {
            g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR] = baseFence;
            g_RingSubmittedFence[r] = baseFence;
        } else if (g_RingSubmittedFence[r] < g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR]) {
            g_RingSubmittedFence[r] = g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR];
        }
    }
    DmbSy();
    InterlockedExchange(&g_LastSubmittedFence, (LONG)g_MemptrsVa[MEMPTRS_RING(g_CurRing) + MEMPTRS_OFF_FENCE_BR]);
    return TRUE;
}

static VOID HaltCpLocked(VOID)
{
    if (g_CpHalted || g_Kgsl == NULL) return;
    KgslW32(0x0038u, 0u);          /* Mask all RBBM_INT_0 interrupts before halting CP */
    KgslW32(0x0037u, 0xFFFFFFFFu); /* Clear any pending RBBM_INT_0 status */
    DsbSy();
    (void)KgslR32(0x0201u);
    KgslW32(0x0808u, 3u);
    DmbSy();
    KgslW32(0x3C45u, 1u);
    for (ULONG i = 0; i < 500u && (KgslR32(0x3C46u) & 1u) == 0u; i++) StallUs(100u);
    KgslW32(0x3C45u, 3u);
    for (ULONG i = 0; i < 500u && (KgslR32(0x3C46u) & 2u) == 0u; i++) StallUs(100u);
    KgslW32(0x3C45u, 0u);
    KgslW32(0x0043u, 1u);
    (void)KgslR32(0x0043u);
    StallUs(150u);
    KgslW32(0x0043u, 0u);
    (void)KgslR32(0x0043u);
    g_CpHalted = TRUE;
}

/* v1.2.8.0 P0-3: KGSL 0x0808 CP_ME_CNTL read is GX MMIO. Never issue it unless the
 * caller has confirmed GX awake (AllowKgslRead) AND HwGmuGxIsOn() verifies fence
 * open + GDSC_POWER_OFF/CLK_OFF == 0 right now; otherwise skip and report unsafe so
 * pools are retained rather than freed under a possibly-running CP. */
static BOOLEAN DisableCb0Locked(BOOLEAN AllowKgslRead)
{
    BOOLEAN ok = TRUE;
    BOOLEAN gxChecked = (g_Kgsl == NULL) ? TRUE : FALSE;
    KeWaitForSingleObject(&g_TlbLock, Executive, KernelMode, FALSE, NULL);
    if (!g_Cb0Active || g_Smmu == NULL) {
        KeReleaseMutex(&g_TlbLock, FALSE);
        return g_Cb0SafeFree;
    }
    if (!HwD0Owned()) {
        /* Powered down (D3/F1/F2): skip SMMU CB0 MMIO teardown; retain pools for DMA safety. */
        g_Cb0Active = FALSE;
        g_Cb0SafeFree = FALSE;
        g_ActiveTtbr0Pa = 0ULL;
        g_ActiveAsid = 0u;
        KeReleaseMutex(&g_TlbLock, FALSE);
        return FALSE;
    }
    W32(g_Smmu, 0x0C00u, 0x00020000u);
    W32(g_Smmu, 0x0C04u, 0x00020000u);
    W32(g_Smmu, 0x0800u, 0u);
    W32(g_Smmu, 0x0804u, 0u);
    W32(g_Smmu, CB0_OFF + 0x000u, 0u);
    W32(g_Smmu, CB0_OFF + 0x618u, 0u);
    W32(g_Smmu, CB0_OFF + 0x7F0u, 0xFFFFFFFFu);
    (void)PollBit0Clear(g_Smmu, CB0_OFF + 0x7F4u, 1000u);
    if (AllowKgslRead && g_Kgsl != NULL && HwGmuGxIsOn()) {
        if (KgslR32(0x0808u) != 0u) ok = FALSE;
        gxChecked = TRUE;
    }
    if (!gxChecked) ok = FALSE;
    if (R32(g_Smmu, CB0_OFF) != 0u || (R32(g_Smmu, CB0_OFF + 0x7F4u) & 1u) != 0u) {
        ok = FALSE;
    }
    g_Cb0Active = FALSE;
    g_Cb0SafeFree = ok;
    g_ActiveTtbr0Pa = 0ULL;
    g_ActiveAsid = 0u;
    KeReleaseMutex(&g_TlbLock, FALSE);
    return ok;
}

static DXGKRNL_INTERFACE g_DxgkSync;
static BOOLEAN           g_DxgkSyncValid = FALSE;

/* Protects lockless PASSIVE_LEVEL and non-DPC DISPATCH_LEVEL readers of
 * g_MemptrsVa (g_SysPoolVa) and MMIO (g_Gmu) against concurrent teardown in
 * HwStopLockedEx(). DxgkCbSynchronizeExecution + KeFlushQueuedDpcs() drain ISRs
 * and DPCs, but cannot wait for threads executing HwIsFenceDone / HwCompletedFence /
 * HwWakeFenceWaiters / HwTimestamp / HwReadGpuBusyCycles outside DPC context. */
static EX_RUNDOWN_REF    g_HwMemRundown;
static BOOLEAN           g_HwMemRundownInit  = FALSE;
static BOOLEAN           g_HwMemRundownArmed = FALSE;

static __inline BOOLEAN HwAcquireMemRef(VOID)
{
    return (g_HwMemRundownInit && ExAcquireRundownProtection(&g_HwMemRundown)) ? TRUE : FALSE;
}

static __inline VOID HwReleaseMemRef(VOID)
{
    ExReleaseRundownProtection(&g_HwMemRundown);
}

static BOOLEAN HwStopSyncNoopCb(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    return TRUE;
}

static VOID HwDcvsThreadStart(VOID);
static VOID HwDcvsThreadStop(VOID);
static BOOLEAN HwIsFenceDone(ULONG Fence);
static VOID HwKeepaliveRefUpdate(BOOLEAN On);
static BOOLEAN HwKeepaliveVote(BOOLEAN On);

/* v1.2.4.0 Runtime IFPC OOB_GPU helpers (PadA750HfiStartup.inc / PadA750Cp.inc).
 * OOB_GPU (GMU H2G bit30) keeps GX powered while held; releasing it (H2G bit31) lets
 * GMU power-collapse GX between frames. Only reached when EnableRuntimeIfpc == 1. */
static BOOLEAN HwOobHoldGpuLocked(VOID)
{
    BOOLEAN ok = FALSE;
    if (g_Gmu == NULL) return FALSE;
    W32(g_Gmu, GMU_H2G_SET, 1u << 30);
    DmbSy();
    for (ULONG poll = 0u; poll < 200u; poll++) {
        if ((R32(g_Gmu, GMU_G2H_INTR_INFO) & (1u << 31)) != 0u) {
            ok = TRUE;
            break;
        }
        StallUs(100u);
    }
    W32(g_Gmu, GMU_G2H_INTR_CLEAR, 1u << 31);
    DmbSy();
    if (!ok) {
        LogPrint("hw: OOB_GPU hold ACK timeout\n");
        return FALSE;
    }
    /* v1.2.8.0 P0-1: padA750OobGpuSet() waits 1000x10us for GxAwakeRaw() after ACK+clear.
     * OOB ACK only means GMU accepted the request; GX GDSC/clock/AHB fence need ~200-400us.
     * Callers must not touch KGSL/GX until HwGmuGxIsOn() confirms awake. */
    for (ULONG poll = 0u; poll < 1000u; poll++) {
        if (HwGmuGxIsOn()) return TRUE;
        StallUs(10u);
    }
    LogPrint("hw: OOB_GPU hold awake timeout fence=%08x pwr=%08x gx_cfg=%08x gx_gds=%08x\n",
             GmuDwR32(0x23B10u), R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS),
             g_Gpucc ? R32(g_Gpucc, GPUCC_GX_CFG_GDSCR) : 0xFFFFFFFFu,
             g_Gpucc ? R32(g_Gpucc, GPUCC_GX_GDSCR) : 0xFFFFFFFFu);
    return FALSE;
}

static BOOLEAN HwOobReleaseGpuLocked(VOID)
{
    if (g_Gmu == NULL || g_MemptrsVa == NULL || g_Kgsl == NULL) return FALSE;
    /* v1.2.8.0 P1: raw KgslR32(0x0210/0x0807) below are GX MMIO; refuse release if GX asleep. */
    if (!HwGmuGxIsOn()) {
        LogPrint("hw: OOB release deferred: GX not awake fence=%08x pwr=%08x\n",
                 GmuDwR32(0x23B10u), R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS));
        return FALSE;
    }
    if (InterlockedCompareExchange(&g_FenceWaiters, 0, 0) != 0) return FALSE;
    if (InterlockedCompareExchange(&g_PreemptState, 0, 0) != A740_PREEMPT_NONE) return FALSE;
    if (!HwIsFenceDone(HwLastSubmittedFence())) return FALSE;
    for (ULONG r = 0u; r < g_ActiveRings && r < A740_NR_RINGS; r++) {
        ULONG shRptr = g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_RPTR] & KGSL_RING_MASK;
        if (shRptr != (g_RingWptr[r] & KGSL_RING_MASK)) return FALSE;
        if (g_RingSubmittedFence[r] != 0u && !HwIsFenceDone(g_RingSubmittedFence[r])) return FALSE;
    }
    /* OOB still held => GX is awake: verify idle RBBM status and WPTR == RPTR. */
    if ((KgslR32(0x0210u) & ~1u) != 0u) return FALSE;
    if ((KgslR32(0x0807u) & KGSL_RING_MASK) != (g_RingWptr[g_CurRing] & KGSL_RING_MASK)) return FALSE;
    /* Select countable 0x4 on XOCLK_4 (0x1F84C) to observe hardware IFPC collapse count. */
    {
        ULONG sel1 = GmuDwR32(0x1F842u);
        ULONG cntEn = GmuDwR32(0x1F840u);
        GmuDwW32(0x1F842u, (sel1 & ~0xFFu) | 0x4u);
        GmuDwW32(0x1F840u, cntEn | (1u << 4));
    }
    DmbSy();
    W32(g_Gmu, GMU_G2H_INTR_CLEAR, 1u << 31);
    DmbSy();
    W32(g_Gmu, GMU_H2G_SET, 1u << 31);
    DmbSy();
    g_IfpcLastCollapseCnt = GmuDwR32(0x1F84Cu);
    g_IfpcCollapseCount = 0u;
    g_IfpcCollapseLogged = 0u;
    g_OobHeld = FALSE;
    g_OobReleased = TRUE;
    return TRUE;
}

static VOID HwStopLockedEx(BOOLEAN PreserveUserAs)
{
    BOOLEAN safeFreeCb0 = TRUE, safeFreeGmu = TRUE;
    BOOLEAN hwPowered;
    BOOLEAN gxCb0Safe = FALSE;
    /* v1.2.6.0: snapshot IFPC enable before teardown clears g_IfpcEnabled below.
     * Previously the keepalive-ref drop block checked g_IfpcEnabled AFTER it was
     * cleared to FALSE, so with EnableRuntimeIfpc=1 g_KeepaliveRef stayed >0 and
     * GMU_PWR_COL_KEEPALIVE (0x1F8C3) stayed 1 across HwStop->HwStart (TDR recovery),
     * pinning GX awake and making IFPC collapse permanently inactive. */
    BOOLEAN wasIfpcEnabled = g_IfpcEnabled;

    /* Audit #3: stop/drain HwDcvsThread BEFORE tearing down GMU/SMMU/KGSL MMIO so the
     * worker can never poll GMU HFI/busy/TSENS after CM3 reset or IO unmap. */
    HwDcvsThreadStop();

    /* Audit #3/#6: teardown MMIO is only legal while device is in D0/F0 with GPU powered.
     * If D3/F2, skip all KGSL/GMU/SMMU MMIO and retain the pools (safeFree=FALSE). */
    hwPowered = HwD0Owned();
    if (hwPowered) {
        BOOLEAN gxSafe = TRUE;
        if (wasIfpcEnabled && g_Gmu != NULL && g_OobReleased) {
            /* Runtime IFPC: wake GX (fence + GDSC/clock) before HaltCpLocked raw KGSL writes. */
            gxSafe = FALSE;
            HwKeepaliveRefUpdate(TRUE);
            DmbSy();
            for (ULONG t = 0u; t < 2000u; t++) {
                if (HwGmuGxIsOn()) { gxSafe = TRUE; break; }
                StallUs(1u);
            }
        } else if (wasIfpcEnabled && g_Gmu != NULL && (!g_OobHeld || !HwGmuGxIsOn())) {
            /* IFPC active and OOB_GPU not held (or GX unexpectedly asleep): never touch GX. */
            gxSafe = FALSE;
        }
        if (gxSafe) {
            HaltCpLocked();
        } else {
            LogPrint("hw: IFPC stop wake timeout -> skip GX HaltCpLocked (fence=%x pwr=%x)\n",
                     g_Gmu ? R32(g_Gmu, GMU_AO_AHB_FENCE_CTRL) : 0xFFFFFFFFu,
                     g_Gmu ? R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS) : 0xFFFFFFFFu);
        }
        gxCb0Safe = gxSafe;
    }
    KeWaitForSingleObject(&g_DcvsLock, Executive, KernelMode, FALSE, NULL);
    /* Publish teardown state and clear sub-pointers BEFORE synchronizing ISR/DPCs,
     * draining PASSIVE/DISPATCH rundown readers, and freeing g_SysPoolVa / MMIO so
     * no concurrent ISR, DPC, or non-DPC reader can dereference unmapped memory
     * (fixes 0xD1 DRIVER_IRQL_NOT_LESS_OR_EQUAL / 0x50 PAGE_FAULT during HwRecover/HwStop). */
    g_HwReady = FALSE;
    InterlockedExchange(&g_SpiGpuHwDisabled, 0);
    g_ActiveRings = 1u;
    g_IfpcEnabled = FALSE;
    g_AqeLoaded = FALSE;
    g_Sched.active_fstate = 0u;
    InterlockedExchange(&g_PreemptState, A740_PREEMPT_NONE);
    for (ULONG r = 0; r < A740_NR_RINGS; r++) g_RingVa[r] = NULL;
    g_MemptrsVa = NULL; g_PwrupVa = NULL; g_PostambleVa = NULL; g_HfiVa = NULL;
    DsbSy();
    if (g_DxgkSyncValid && g_DxgkSync.DxgkCbSynchronizeExecution != NULL) {
        BOOLEAN syncRet = FALSE;
        (void)g_DxgkSync.DxgkCbSynchronizeExecution(
            g_DxgkSync.DeviceHandle, HwStopSyncNoopCb, NULL, 0u, &syncRet);
    }
    KeFlushQueuedDpcs();
    if (g_HwMemRundownInit && g_HwMemRundownArmed) {
        ExWaitForRundownProtectionRelease(&g_HwMemRundown);
        g_HwMemRundownArmed = FALSE;
    }
    /* v1.2.4.0: tear down Runtime IFPC runtime state while GMU/GX MMIO is still mapped and
     * ISR/DPCs are quiesced. Re-hold OOB_GPU before CM3 reset if we released it at bring-up. */
    g_IfpcHoldActive = FALSE;
    g_IfpcIdleUs = 0ULL;
    if (wasIfpcEnabled && g_Gmu != NULL) {
        /* Always reset the refcount and (when MMIO is live) force GMU keepalive 0
         * so the next HwStart begins from a clean IFPC keepalive state. */
        LONG prevRef = InterlockedExchange(&g_KeepaliveRef, 0);
        if (hwPowered) {
            GmuDwW32(0x1F8C3u, 0u);
            DmbSy();
        }
        if (prevRef > 0) {
            LogPrint("hw: IFPC teardown cleared keepalive ref=%ld powered=%u\n",
                     prevRef, hwPowered ? 1u : 0u);
        }
    }
    if (g_OobReleased) {
        if (g_Gmu != NULL && hwPowered && HwOobHoldGpuLocked()) {
            g_OobHeld = TRUE;
            gxCb0Safe = TRUE; /* HwOobHoldGpuLocked verified GX awake after ACK */
            LogPrint("hw: IFPC teardown re-held OOB_GPU\n");
        } else {
            g_OobHeld = FALSE;
            gxCb0Safe = FALSE;
            LogPrint("hw: WARN IFPC teardown OOB_GPU re-hold unavailable/timeout; next start must not touch GX\n");
        }
        g_OobReleased = FALSE;
    }
    safeFreeCb0 = hwPowered ? DisableCb0Locked(gxCb0Safe) : FALSE;
    if (!hwPowered) {
        g_Cb0Active = FALSE;
        g_Cb0SafeFree = FALSE;
        g_ActiveTtbr0Pa = 0ULL;
        g_ActiveAsid = 0u;
    }

    if (g_ZapLoaded) {
        ULONGLONG r0 = ~0ULL, r1 = 0;
        (void)ScmCall64(0x42000206ULL, 1ULL, 13ULL, 0ULL, 0ULL, 0ULL, &r0, &r1);
        LogPrint("hw: PAS_SHUTDOWN(13) r0=%llx r1=%llx\n", r0, r1);
        g_ZapLoaded = FALSE;
    }

    if (g_Gmu != NULL && hwPowered) {
        /* Audit #3: NEVER release OOB_GPU (GMU_H2G_SET bit31) while GMU/SMMU MMIO is still
         * happening. Keep OOB held, reset CM3 FIRST, then tear down SMMU CB1 while GMU is
         * held in reset; OOB stays held after CM3 reset (no release write behind our back). */
        if (g_OobHeld) {
            /* Deliberately no GMU_H2G_SET bit31 release write here: OOB remains held. */
            g_OobHeld = FALSE;
        }
        W32(g_Gmu, GMU_CM3_SYSRESET, 1u);
        (void)PollReg(g_Gmu, GMU_CM3_SYSRESET, 1u, 1u, 1000u);
        if (R32(g_Gmu, GMU_CM3_SYSRESET) != 1u) safeFreeGmu = FALSE;

        if (g_Cb2Active && g_Smmu != NULL) {
            W32(g_Smmu, 0x0C14u, 0u);
            W32(g_Smmu, 0x0814u, 0u);
            W32(g_Smmu, CB1_OFF + 0x000u, 0u);
            W32(g_Smmu, CB1_OFF + 0x610u, 1u);
            W32(g_Smmu, CB1_OFF + 0x7F0u, 0xFFFFFFFFu);
            (void)PollBit0Clear(g_Smmu, CB1_OFF + 0x7F4u, 1000u);
            if (R32(g_Smmu, CB1_OFF) != 0 || (R32(g_Smmu, CB1_OFF + 0x7F4u) & 1u) != 0) safeFreeGmu = FALSE;
            g_Cb2Active = FALSE;
        }
        /* v1.2.5.2: cleanly reset GMU BCR and collapse CX GDSC so the next warm D0 wake
         * or TDR recovery starts GMU/PDC/RSCC from clean cold power-on state (prevents
         * GMU F2H_MSG_ERR "PwrIdleStateMgrStart" when tcm_ret=1 / hfi=1). */
        if (g_Gpucc != NULL) {
            W32(g_Gpucc, GPUCC_CX_GMU_CBCR, R32(g_Gpucc, GPUCC_CX_GMU_CBCR) & ~1u);
            W32(g_Gpucc, GPUCC_CXO_CBCR, R32(g_Gpucc, GPUCC_CXO_CBCR) & ~1u);
            DsbSy();
            StallUs(10u);
            W32(g_Gpucc, GPUCC_GMU_BCR, 1u);
            DsbSy();
            StallUs(10u);
            W32(g_Gpucc, GPUCC_GMU_BCR, 0u);
            DsbSy();
            StallUs(5u);
            {
                ULONG gds = R32(g_Gpucc, GPUCC_CX_GDSCR);
                W32(g_Gpucc, GPUCC_CX_GDSCR, gds | 1u);
                DsbSy();
                (void)PollReg(g_Gpucc, GPUCC_CX_GDSCR, 0x80000000u, 0u, 5000u);
                LogPrint("hw: HwStopLockedEx GMU_BCR reset + CX collapse gds=%08x\n",
                         R32(g_Gpucc, GPUCC_CX_GDSCR));
            }
        }
        g_OobHeld = FALSE;
    } else {
        if (g_Cb2Active) {
            g_Cb2Active = FALSE;
            safeFreeGmu = FALSE;
        }
        if (!hwPowered) safeFreeGmu = FALSE; /* GMU may still be alive: never free GMU pool un-reset */
    }
    g_GmuReady = FALSE;

    if (safeFreeCb0) {
        KernTtbr1FreeLocked();
        if (!PreserveUserAs && g_DefaultAs != NULL) {
            A740_AS *def = g_DefaultAs;
            g_DefaultAs = NULL;
            HwAsRelease(def);
        }
        if (!PreserveUserAs && g_PrrPageVa != NULL) {
            MmFreeContiguousMemorySpecifyCache(g_PrrPageVa, PAGE_SIZE, MmNonCached);
            g_PrrPageVa = NULL;
            g_PrrPagePa = 0ULL;
            g_PrrHwActive = FALSE;
        }
        if (g_SqePoolVa != NULL) {
            MmFreeContiguousMemorySpecifyCache(g_SqePoolVa, SQE_POOL_PAGES * PAGE_SIZE, MmNonCached);
            g_SqePoolVa = NULL;
        }
        if (g_AqePoolVa != NULL) {
            MmFreeContiguousMemorySpecifyCache(g_AqePoolVa, AQE_POOL_PAGES * PAGE_SIZE, MmNonCached);
            g_AqePoolVa = NULL;
            g_AqePoolPa = 0ULL;
        }
        g_AqeLoaded = FALSE;
        if (g_SysPoolVa != NULL) {
            MmFreeContiguousMemorySpecifyCache((PVOID)g_SysPoolVa, SYS_POOL_PAGES * PAGE_SIZE, MmNonCached);
            g_SysPoolVa = NULL;
        }
        if (g_PreemptSmmuVa != NULL) {
            MmFreeContiguousMemorySpecifyCache((PVOID)g_PreemptSmmuVa, PREEMPT_SMMU_PAGES * PAGE_SIZE, MmNonCached);
            g_PreemptSmmuVa = NULL;
            g_PreemptSmmuPa = 0;
        }
        for (ULONG r = 0; r < A740_NR_RINGS; r++) {
            if (g_PreemptRecMdl[r] != NULL) {
                /* Must unmap system VA mapped by MmGetSystemAddressForMdlSafe before freeing pages! */
                if (g_PreemptRecVa[r] != NULL) {
                    MmUnmapLockedPages(g_PreemptRecVa[r], g_PreemptRecMdl[r]);
                    g_PreemptRecVa[r] = NULL;
                }
                MmFreePagesFromMdl(g_PreemptRecMdl[r]);
                ExFreePool(g_PreemptRecMdl[r]);
                g_PreemptRecMdl[r] = NULL;
            }
        }
    } else {
        LogPrint("hw: retaining CB0 pools for DMA safety\n");
    }
    if (safeFreeGmu && g_GmuPoolVa != NULL) {
        MmFreeContiguousMemorySpecifyCache(g_GmuPoolVa, GMU_POOL_PAGES * PAGE_SIZE, MmNonCached);
        g_GmuPoolVa = NULL;
    }
    for (ULONG r = 0; r < A740_NR_RINGS; r++) g_RingVa[r] = NULL;
    g_MemptrsVa = NULL; g_PwrupVa = NULL; g_PostambleVa = NULL; g_HfiVa = NULL;
    g_ActiveRings = 1u;
    g_IfpcEnabled = FALSE;
    g_AqeLoaded = FALSE;

    UnmapIo(&g_Kgsl, SZ_KGSL);     UnmapIo(&g_Gmu, SZ_GMU_CORE);
    UnmapIo(&g_Smmu, SZ_KGSL_SMMU);UnmapIo(&g_Pdc, SZ_GMU_PDC);
    UnmapIo(&g_Rscc, SZ_RSCC);     UnmapIo(&g_CxMisc, SZ_CX_MISC);
    UnmapIo(&g_Gpucc, SZ_GPUCC);   UnmapIo(&g_Gcc, SZ_GCC);
    UnmapIo(&g_Rsc, SZ_APPS_RSC_DRV2); UnmapIo(&g_CmdDb, SZ_CMD_DB);
    UnmapIo(&g_Tsens2, SZ_TSENS2);     UnmapIo(&g_Gicd, SZ_GICD);
    UnmapIo(&g_Llcc0, A740_SZ_LLCC_MMIO);
    UnmapIo(&g_LlccBcast, A740_SZ_LLCC_MMIO);
    UnmapIo(&g_LlccBcastAnd, A740_SZ_LLCC_MMIO);
    g_LlccGpuActive = FALSE;
    g_LlccHtwActive = FALSE;
    g_HwWedged = FALSE;
    KeReleaseMutex(&g_DcvsLock, FALSE);
}

static VOID HwStopLocked(VOID)
{
    HwStopLockedEx(FALSE);
}

static VOID HwDcvsResetStateLocked(VOID);

static BOOLEAN QtbEcatsVerifyLocked(ULONGLONG TestVa, ULONGLONG ExpPa, PULONGLONG OutPa)
{
    if (OutPa != NULL) *OutPa = 0ULL;
    /* QTB ECATS + CB0 MMIO require powered D0/F0 and a mapped SMMU. */
    if (g_Smmu == NULL || !HwD0Owned()) return TRUE;
    volatile UCHAR *qtb = MapIo(PA_GPU_QTB, SZ_GPU_QTB);
    BOOLEAN matched = TRUE;
    /* Under CB0_TCR2 SEP=UPSTREAM (mainline arm-smmu.h), GPU 49-bit TTBR1 addresses
     * (bit 48 = 1, e.g. 0x0001FF8000100000) are sign-extended across bits [63:49] by
     * the GPU->SMMU bridge; QTB ECATS accepts the 64-bit canonical VA directly. */
    ULONGLONG ecatsVa = (TestVa & (1ULL << 48)) ? (TestVa | 0xFFFE000000000000ULL) : TestVa;
    if (OutPa != NULL) *OutPa = 0ULL;
    if (qtb == NULL) return TRUE;
    ULONGLONG qReq = R64(qtb, 0x410u);
    if (qReq != ~0ULL && (qReq & 1ULL) == 0ULL && R64(qtb, 0x448u) == 0ULL) {
        ULONG saved = R32(g_Smmu, CB0_OFF);
        W64(qtb, 0x410u, qReq | 1ULL);
        BOOLEAN halt = FALSE;
        for (ULONG t = 0; t <= 200u; t += 5u) {
            if (R64(qtb, 0x418u) & 1ULL) { halt = TRUE; break; }
            StallUs(5u);
        }
        if (halt) {
            W32(g_Smmu, CB0_OFF, saved & ~0xC0u);
            W64(qtb, 0x430u, 0ULL); W64(qtb, 0x438u, 0x3408ULL);
            W64(qtb, 0x440u, ecatsVa); W64(qtb, 0x448u, 1ULL);
            ULONGLONG qOut = 0, qSt = 0;
            for (ULONG t = 0; t <= 200u; t += 5u) {
                qSt  = R64(qtb, 0x450u);
                qOut = R64(qtb, 0x458u);
                if ((qSt | qOut) & 1ULL) break;
                StallUs(5u);
            }
            W64(qtb, 0x448u, 0ULL);
            W32(g_Smmu, CB0_OFF, saved);
            W64(qtb, 0x410u, qReq);
            if (OutPa != NULL) *OutPa = qOut >> 12;
            matched = ((qOut >> 12) == ExpPa);
            if (!matched) {
                ULONG fsr = R32(g_Smmu, CB0_OFF + 0x058u);
                if (fsr != 0u) W32(g_Smmu, CB0_OFF + 0x058u, fsr);
                LogPrint("hw: QTB ECATS diag va=%llx qSt=%llx qOut=%llx fsr=0x%x\n",
                         ecatsVa, qSt, qOut, fsr);
            }
        } else {
            W64(qtb, 0x410u, qReq);
        }
    }
    UnmapIo(&qtb, SZ_GPU_QTB);
    return matched;
}

static BOOLEAN ProgramCb0Locked(BOOLEAN SplitMode)
{
    ULONG tcr = SplitMode ? A740_SMMU_TCR_SPLIT_39B : A740_SMMU_TCR_LEGACY_39B;
    if (g_Smmu == NULL || g_DefaultAs == NULL || !HwD0Owned()) return FALSE;
    ULONGLONG ttbr0 = g_DefaultAs->L1Pa | ((ULONGLONG)A740_ASID_KERNEL_CB0 << 48);
    ULONGLONG ttbr1 = SplitMode ? (g_Cb0KernL1Pa | ((ULONGLONG)A740_ASID_KERNEL_CB0 << 48))
                                : ((ULONGLONG)A740_ASID_KERNEL_CB0 << 48);
    /* SM8650 stock/ref kGpuActlr = 0x32b (PRR bit5 included; bit3 required) */
    ULONG actlr = 0x0000032Bu;

    g_PrrHwActive = FALSE;
    if (g_PrrPagePa != 0ULL) {
        W32(g_Smmu, ARM_SMMU_GFX_PRR_CFG_LADDR, (ULONG)(g_PrrPagePa & 0xFFFFFFFFULL));
        W32(g_Smmu, ARM_SMMU_GFX_PRR_CFG_UADDR, (ULONG)(g_PrrPagePa >> 32));
        ULONG prrLo = R32(g_Smmu, ARM_SMMU_GFX_PRR_CFG_LADDR);
        ULONG prrHi = R32(g_Smmu, ARM_SMMU_GFX_PRR_CFG_UADDR);
        if ((((ULONGLONG)prrHi << 32) | prrLo) == g_PrrPagePa) {
            g_PrrHwActive = TRUE;
        } else {
            /* PRR page unavailable: drop PRR bit5 but keep required bit3 -> 0x30b */
            actlr &= ~ARM_SMMU_CB_ACTLR_PRR;
        }
        LogPrint("hw: SMMU PRR page=0x%llx hwActive=%u cfg=%08x:%08x actlr=0x%08x\n",
                 g_PrrPagePa, g_PrrHwActive ? 1u : 0u, prrHi, prrLo, actlr);
    } else {
        actlr &= ~ARM_SMMU_CB_ACTLR_PRR;
    }

    W32(g_Smmu, 0x0C00u, 0x00020000u); W32(g_Smmu, 0x0C04u, 0x00020000u);
    W32(g_Smmu, CB0_OFF + 0x000u, 0u);
    W32(g_Smmu, CB0_OFF + 0x004u, actlr);
    W32(g_Smmu, 0x1800u, 1u); W32(g_Smmu, 0x1000u, 0x0001F300u);
    W32(g_Smmu, CB0_OFF + 0x010u, A740_SMMU_TCR2_AARCH64_36B);
    W32(g_Smmu, CB0_OFF + 0x030u, tcr);
    W64(g_Smmu, CB0_OFF + 0x020u, ttbr0);
    W64(g_Smmu, CB0_OFF + 0x028u, ttbr1);
    W32(g_Smmu, CB0_OFF + 0x038u, 0x0000FF44u);
    W32(g_Smmu, CB0_OFF + 0x03Cu, 0u);
    W32(g_Smmu, CB0_OFF + 0x058u, R32(g_Smmu, CB0_OFF + 0x058u) & 0xC00001FEu);
    W32(g_Smmu, CB0_OFF + 0x618u, 0u);
    W32(g_Smmu, CB0_OFF + 0x7F0u, 0xFFFFFFFFu);
    if (!PollBit0Clear(g_Smmu, CB0_OFF + 0x7F4u, 1000u)) return FALSE;
    W32(g_Smmu, CB0_OFF + 0x000u, 0x00001167u);
    W32(g_Smmu, 0x0C00u, 0u); W32(g_Smmu, 0x0800u, 0x80000000u);
    W32(g_Smmu, 0x0C04u, 0u); W32(g_Smmu, 0x0804u, 0x80000001u);
    g_Cb0Active = TRUE;
    g_ActiveTtbr0Pa = g_DefaultAs->L1Pa;
    g_ActiveAsid = A740_ASID_KERNEL_CB0;
    return TRUE;
}

static ULONG         g_GicGpuSavedPrio = 0x50u;
static volatile LONG g_GicGpuHealCount = 0;
static VOID HwReadGicSpiState(ULONG IntId, PULONG En, PULONG Pend, PULONG Act);
static VOID HwReadGicSpiDetail(ULONG IntId, PULONG Ctlr, PULONG Grp, PULONG Prio, PULONG Cfg, PULONGLONG Router);

static BOOLEAN HwStartLocked(VOID)
{
    PUCHAR fwBuf = NULL;
    ULONG sqeLen = 0, sqePayload;
    BOOLEAN ok = FALSE;
    ULONGLONG ecatsPa = 0ULL;

    if (g_HwReady) return TRUE;
    /* v1.2.4.0: restore Runtime IFPC enable from cached registry config. If GMU was already
     * booted (HwProbeGmu) and accepted FEATURE_IFPC, keep active; if booting now, seed from
     * g_RuntimeIfpcCfg so BootPowerAndGmuLocked negotiates FEATURE_IFPC. Default 0 => FALSE. */
    if (g_RuntimeIfpcCfg && g_GmuReady && g_HfiVa != NULL) {
        g_IfpcEnabled = g_IfpcNegotiated ? TRUE : FALSE;
    } else if (!g_GmuReady) {
        g_IfpcEnabled = g_RuntimeIfpcCfg ? TRUE : FALSE;
        g_IfpcNegotiated = FALSE;
    } else {
        g_IfpcEnabled = FALSE;
    }
    /* v1.2.6.2 P1-4: never run ProgramA740 raw GX init while IFPC is negotiated but OOB_GPU
     * was not successfully (re-)held (e.g. HwStopLockedEx recovery re-hold timed out). */
    if (g_RuntimeIfpcCfg && g_GmuReady && g_IfpcNegotiated && !g_OobHeld) {
        LogPrint("hw: IFPC start refused: OOB_GPU not held\n");
        return FALSE;
    }
    /* v1.2.8.0 P0-2: GMU may not collapse GX while first HwStart brings up SQE/AQE/CP;
     * require OOB_GPU held AND GX awake before any StartDevice/HwStart GX write. */
    if (g_IfpcEnabled && g_GmuReady && g_Gmu != NULL && (!g_OobHeld || !HwGmuGxIsOn())) {
        LogPrint("hw: IFPC start refused: OOB_GPU not held or GX not awake (oob=%u fence=%x pwr=%x)\n",
                 g_OobHeld ? 1u : 0u, GmuDwR32(0x23B10u), R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS));
        return FALSE;
    }
    /* Bring-up/teardown always runs in D0/F0: clear any stale power-down latch before MMIO. */
    InterlockedExchange(&g_DeviceD3, 0);
    g_Sched.active_fstate = 0u;
    g_CpHalted = FALSE;
    g_Cb0SafeFree = TRUE;
    fwBuf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, 131072u, A740_POOL_TAG);
    if (fwBuf == NULL) return FALSE;

    if (!g_GmuReady) {
        if (!BootPowerAndGmuLocked(fwBuf)) goto fail;
    }

    if (!ReadFwPair(L"\\??\\C:\\Windows\\System32\\drivers\\adreno750\\gen70900_sqe.fw",
                    L"\\??\\C:\\Users\\Public\\gen70900_sqe.fw",
                    fwBuf, 131072u, &sqeLen) || sqeLen < 8u || (sqeLen - 4u) > 0x15000u) {
        LogPrint("hw: missing/invalid gen70900_sqe.fw len=%u\n", sqeLen);
        goto fail;
    }
    sqePayload = sqeLen - 4u;

    g_SqePoolVa     = AllocContig36(SQE_POOL_PAGES * PAGE_SIZE, &g_SqePoolPa);
    g_SysPoolVa     = (volatile ULONG *)AllocContig36(SYS_POOL_PAGES * PAGE_SIZE, &g_SysPoolPa);
    g_PreemptSmmuVa = (A740_CP_SMMU_INFO *)AllocContig36(PREEMPT_SMMU_PAGES * PAGE_SIZE, &g_PreemptSmmuPa);
    g_Cb0KernL1Va   = (volatile ULONGLONG *)AllocContig36Cached(PAGE_SIZE, &g_Cb0KernL1Pa);
    if (g_PrrPageVa == NULL) {
        g_PrrPageVa = AllocContig36(PAGE_SIZE, &g_PrrPagePa);
        if (g_PrrPageVa != NULL) {
            RtlZeroMemory(g_PrrPageVa, PAGE_SIZE);
            DmbSy();
        }
    }
    if (g_Gicd == NULL) {
        g_Gicd = MapIo(PA_GICD, SZ_GICD);
    }
    if (g_DefaultAs == NULL) {
        g_DefaultAs = HwAsCreate(A740_ASID_KERNEL_CB0, 0u);
    }
    if (!g_SqePoolVa || !g_SysPoolVa || !g_PreemptSmmuVa || !g_Cb0KernL1Va || !g_DefaultAs) goto fail;

    RtlCopyMemory(g_SqePoolVa, fwBuf + 4, sqePayload);
    /* P1-3: load gen70900_aqe.fw (4-byte header skipped, 33172-byte payload in 9 pages).
     * Missing/invalid AQE forces single-ring fallback later (never silently keep 4 rings). */
    g_AqeLoaded = FALSE;
    g_AqePoolVa = AllocContig36(AQE_POOL_PAGES * PAGE_SIZE, &g_AqePoolPa);
    if (g_AqePoolVa != NULL) {
        ULONG aqeLen = 0u;
        if (ReadFwPair(L"\\??\\C:\\Windows\\System32\\drivers\\adreno750\\gen70900_aqe.fw",
                       L"\\??\\C:\\Users\\Public\\gen70900_aqe.fw",
                       fwBuf, 131072u, &aqeLen) && aqeLen > 4u && (aqeLen - 4u) <= AQE_POOL_PAGES * PAGE_SIZE) {
            RtlZeroMemory(g_AqePoolVa, AQE_POOL_PAGES * PAGE_SIZE);
            RtlCopyMemory(g_AqePoolVa, fwBuf + 4, aqeLen - 4u);
            g_AqeLoaded = TRUE;
            LogPrint("hw: gen70900_aqe.fw loaded len=%u payload=%u pa=0x%llx va=0x%llx\n",
                     aqeLen, aqeLen - 4u, g_AqePoolPa, g_KernVaBase + A740_OFF_AQE);
        } else {
            MmFreeContiguousMemorySpecifyCache(g_AqePoolVa, AQE_POOL_PAGES * PAGE_SIZE, MmNonCached);
            g_AqePoolVa = NULL;
            g_AqePoolPa = 0ULL;
            LogPrint("hw: gen70900_aqe.fw missing/invalid len=%u -> single-ring fallback\n", aqeLen);
        }
    }
    DmbSy();
    for (ULONG r = 0; r < A740_NR_RINGS; r++) {
        g_RingVa[r] = g_SysPoolVa + ((SIZE_T)r * 8u * PAGE_SIZE) / 4u;
    }
    g_MemptrsVa   = g_SysPoolVa + (32u * PAGE_SIZE) / 4u;
    g_PwrupVa     = g_SysPoolVa + (33u * PAGE_SIZE) / 4u;
    g_PostambleVa = g_SysPoolVa + (35u * PAGE_SIZE) / 4u;

    /* Allocate 4 x 4208 KiB (1052 pages each) real hardware preemption records (non-contiguous MDLs) */
    BOOLEAN preemptAllocOk = TRUE;
    for (ULONG r = 0; r < A740_NR_RINGS; r++) {
        PHYSICAL_ADDRESS lo = { 0 }, hi, skip = { 0 };
        hi.QuadPart = A740_SMMU_PA_LIMIT;
        g_PreemptRecMdl[r] = MmAllocatePagesForMdlEx(lo, hi, skip, A740_PREEMPT_RECORD_SIZE,
                                                     MmWriteCombined, MM_ALLOCATE_FULLY_REQUIRED);
        if (g_PreemptRecMdl[r] == NULL) {
            preemptAllocOk = FALSE;
            break;
        }
        g_PreemptRecVa[r] = (A740_PREEMPT_RECORD *)MmGetSystemAddressForMdlSafe(
            g_PreemptRecMdl[r], NormalPagePriority | MdlMappingNoExecute);
        if (g_PreemptRecVa[r] == NULL) {
            preemptAllocOk = FALSE;
            break;
        }
        RtlZeroMemory(g_PreemptRecVa[r], A740_PREEMPT_RECORD_SIZE);
    }

    /* Mainline arm-smmu-qcom.c: try Split TTBR1 (kernel global) + TTBR0 (per-process) first */
    g_SplitPagetables = TRUE;
    g_KernVaBase = A740_TTBR1_BASE;
    if (!KernTtbr1MapLocked(A740_OFF_SQE, g_SqePoolPa, SQE_POOL_PAGES, K_ATTR_SQE_RX_GLOBAL) ||
        (g_AqeLoaded && !KernTtbr1MapLocked(A740_OFF_AQE, g_AqePoolPa, AQE_POOL_PAGES, K_ATTR_SQE_RX_GLOBAL)) ||
        !KernTtbr1MapLocked(A740_OFF_RING, g_SysPoolPa, 32u, K_ATTR_GPU_RW_GLOBAL) ||
        !KernTtbr1MapLocked(A740_OFF_MEMPTRS, g_SysPoolPa + 32ULL * PAGE_SIZE, 4u, K_ATTR_GPU_RW_GLOBAL) ||
        !KernTtbr1MapLocked(A740_OFF_PREEMPT_SMMU, g_PreemptSmmuPa, PREEMPT_SMMU_PAGES, K_ATTR_GPU_RW_GLOBAL)) {
        goto fail;
    }
    if (preemptAllocOk) {
        for (ULONG r = 0; r < A740_NR_RINGS; r++) {
            if (!KernTtbr1MapMdlLocked(A740_OFF_PREEMPT_REC_BASE + (ULONGLONG)r * A740_PREEMPT_REC_STRIDE,
                                       g_PreemptRecMdl[r], PREEMPT_REC_PAGES, K_ATTR_GPU_RW_GLOBAL)) {
                preemptAllocOk = FALSE;
                break;
            }
        }
    }

    if (!ProgramCb0Locked(TRUE)) goto fail;

    /* Hardware-verify TTBR1 translation via QTB ECATS; gracefully fall back to legacy TTBR0 if needed */
    if (QtbEcatsVerifyLocked(A740_TTBR1_BASE + A740_OFF_SQE, g_SqePoolPa, &ecatsPa)) {
        g_ActiveRings = (preemptAllocOk && g_AqeLoaded && !g_PreemptSelfTestFailed) ? A740_NR_RINGS : 1u;
        LogPrint("hw: QTB ECATS TTBR1 SPLIT MATCH PA=%llx (TCR=0x%08x, per-process TTBR0 active, hw_rings=%u aqe=%u)\n",
                 g_SqePoolPa, A740_SMMU_TCR_SPLIT_39B, g_ActiveRings, g_AqeLoaded ? 1u : 0u);
    } else {
        LogPrint("hw: QTB ECATS TTBR1 mismatch (out=%llx exp=%llx), falling back to legacy single-TTBR0\n",
                 ecatsPa, g_SqePoolPa);
        (void)DisableCb0Locked(!g_IfpcEnabled || (g_Gmu != NULL && g_OobHeld && HwGmuGxIsOn()));
        g_SplitPagetables = FALSE;
        g_KernVaBase = 0ULL;
        g_ActiveRings = 1u;
        KeWaitForSingleObject(&g_DefaultAs->Lock, Executive, KernelMode, FALSE, NULL);
        BOOLEAN mapped =
            AsMapRangeLocked(g_DefaultAs, A740_OFF_SQE, NULL, g_SqePoolPa, SQE_POOL_PAGES, K_ATTR_SQE_RX) &&
            (!g_AqeLoaded || AsMapRangeLocked(g_DefaultAs, A740_OFF_AQE, NULL, g_AqePoolPa, AQE_POOL_PAGES, K_ATTR_SQE_RX)) &&
            AsMapRangeLocked(g_DefaultAs, A740_OFF_RING, NULL, g_SysPoolPa, 32u, K_ATTR_GPU_RW) &&
            AsMapRangeLocked(g_DefaultAs, A740_OFF_MEMPTRS, NULL, g_SysPoolPa + 32ULL * PAGE_SIZE, 4u, K_ATTR_GPU_RW) &&
            AsMapRangeLocked(g_DefaultAs, A740_OFF_PREEMPT_SMMU, NULL, g_PreemptSmmuPa, PREEMPT_SMMU_PAGES, K_ATTR_GPU_RW);
        KeReleaseMutex(&g_DefaultAs->Lock, FALSE);
        if (!mapped || !ProgramCb0Locked(FALSE)) goto fail;
        if (!QtbEcatsVerifyLocked(A740_OFF_SQE, g_SqePoolPa, &ecatsPa)) {
            LogPrint("hw: QTB ECATS legacy mismatch out=%llx exp=%llx\n", ecatsPa, g_SqePoolPa);
            goto fail;
        }
        LogPrint("hw: QTB ECATS legacy MATCH PA=%llx\n", g_SqePoolPa);
    }

    /* Initialize 4 per-ring A740 hardware preemption records + SMMU info blocks (exact mainline a6xx_preempt_hw_init) */
    A740SchedInit(&g_Sched);
    {
        ULONGLONG defTtbr0 = g_DefaultAs->L1Pa | ((ULONGLONG)g_DefaultAs->Asid << 48);
        for (ULONG r = 0; r < A740_NR_RINGS; r++) {
            A740_CP_SMMU_INFO *sinfo = (A740_CP_SMMU_INFO *)((PUCHAR)g_PreemptSmmuVa + (SIZE_T)r * PAGE_SIZE);
            A740PreemptSmmuInfoInit(sinfo, defTtbr0, 0u);
            if (g_PreemptRecVa[r] != NULL) {
                A740PreemptRecordInit(g_PreemptRecVa[r],
                                      g_KernVaBase + A740_OFF_RING + (ULONGLONG)r * A740_RING_STRIDE_BYTES,
                                      g_KernVaBase + A740_OFF_MEMPTRS + (MEMPTRS_RING(r) + MEMPTRS_OFF_RPTR) * 4ULL,
                                      g_KernVaBase + A740_OFF_MEMPTRS + (MEMPTRS_RING(r) + MEMPTRS_OFF_BV_RPTR) * 4ULL,
                                      0ULL);
            }
        }
    }
    DmbSy();

    {
        BOOLEAN wasPreemptDisabled = g_PreemptSelfTestFailed;
        LogPrintSync("hw: [gate] stage5 begin ZAP/SQE/AQE ProgramA740AndStartCpLocked\n");
        if (g_IfpcEnabled && g_Gmu != NULL && !g_OobHeld) {
            LogPrint("hw: IFPC start refused: OOB_GPU not held before ProgramA740\n");
            goto fail;
        }
        if (g_IfpcEnabled && g_Gmu != NULL && !HwGmuGxIsOn()) {
            LogPrint("hw: IFPC start refused: GX not awake before ProgramA740 (fence=%x pwr=%x)\n",
                     GmuDwR32(0x23B10u), R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS));
            goto fail;
        }
        if (!ProgramA740AndStartCpLocked(fwBuf)) {
            if (!wasPreemptDisabled && g_PreemptSelfTestFailed) {
                /* Preemption self-test failed: cleanly reset GMU+CP preserving user AS and retry in single-ring mode */
                HwStopLockedEx(TRUE);
                ExFreePoolWithTag(fwBuf, A740_POOL_TAG);
                return HwStartLocked();
            }
            goto fail;
        }
    }

    KeWaitForSingleObject(&g_DcvsLock, Executive, KernelMode, FALSE, NULL);
    if (!g_HwMemRundownInit) {
        ExInitializeRundownProtection(&g_HwMemRundown);
        g_HwMemRundownInit = TRUE;
    } else if (!g_HwMemRundownArmed) {
        ExReInitializeRundownProtection(&g_HwMemRundown);
    }
    g_HwMemRundownArmed = TRUE;
    DsbSy();
    g_HwReady = TRUE;
    g_HwWedged = FALSE;
    InterlockedExchange(&g_SpiGpuHwDisabled, 0); /* OS/ddi re-enables SPI 332 on D0 connect */
    InterlockedExchange(&g_FenceIrqArmed, 0);
    DsbSy();
    /* On-demand one-shot fence IRQ: arm ONLY CP_SW + fatal RBBM errors at boot;
     * BIT(20) CP_CACHE_FLUSH_TS is armed on-demand when a thread sleeps in HwWaitFenceEx
     * and immediately disarmed in HwIsr before GICv3 EOI so high-frequency submits never
     * trip Windows ARM64 HAL level-IRQ storm protection on GIC_SPI 300. */
    KgslW32(0x0037u, 0xFFFFFFFFu);
    DsbSy();
    (void)KgslR32(0x0201u);
    KgslW32(0x0038u, A740_RBBM_INT_CP_SW |
                     (1u << 1) | (1u << 9) | (1u << 23) | (1u << 24) | (1u << 28) | (1u << 29));
    DsbSy();
    (void)KgslR32(0x0038u);
    HwDcvsResetStateLocked();
    g_IfpcHoldActive = FALSE;
    g_IfpcIdleUs = 0ULL;
    InterlockedExchange(&g_KeepaliveRef, 0); /* v1.2.6.0: fresh GMU => clean keepalive refcount */
    g_DcvsLastSubmits = (ULONG)InterlockedCompareExchange(&g_DcvsSubmitCount, 0, 0);
    KeReleaseMutex(&g_DcvsLock, FALSE);
    if (g_IfpcEnabled && g_OobHeld && !g_OobReleased) {
        if (!HwOobReleaseGpuLocked()) {
            LogPrint("hw: IFPC OOB_GPU release deferred (GPU not idle); keeping OOB held\n");
        }
    }
    ok = TRUE;
    {
        ULONG g300En = 0, g300P = 0, g300A = 0, gCtlr = 0, gGrp = 0, gPrio = 0, gCfg = 0;
        ULONGLONG gRouter = 0ULL;
        HwReadGicSpiState(A740_GIC_INTID_GPU, &g300En, &g300P, &g300A);
        HwReadGicSpiDetail(A740_GIC_INTID_GPU, &gCtlr, &gGrp, &gPrio, &gCfg, &gRouter);
        if (gPrio > 0u && gPrio < 0xF0u) {
            g_GicGpuSavedPrio = gPrio;
        }
        LogPrintSync("hw: [gate] stage5 end ZAP/SQE/AQE ready\n");
    LogPrint("hw: Adreno 750 READY (CHIP_ID=%llx CB0(%s)+CB1+GMU+SQE+ZAP hw_rings=%u preempt=4x4208KB prr=%u ifpc=%u llcc=%u/%u gic332=%u/%u/%u ctlr=0x%x grp=%u prio=0x%02x cfg=%u router=0x%llx)\n",
                 A740_CHIP_ID, g_SplitPagetables ? "split-TTBR0/TTBR1" : "legacy-TTBR0",
                 g_ActiveRings, g_PrrHwActive ? 1u : 0u, g_IfpcEnabled ? 1u : 0u,
                 g_LlccGpuActive ? 1u : 0u, g_LlccHtwActive ? 1u : 0u,
                 g300En, g300P, g300A, gCtlr, gGrp, gPrio, gCfg, gRouter);
    }

fail:
    if (!ok) HwStopLocked();
    ExFreePoolWithTag(fwBuf, A740_POOL_TAG);
    return ok;
}

VOID HwBindInterruptLock(PDXGKRNL_INTERFACE Dxgk)
{
    if (Dxgk != NULL) {
        RtlCopyMemory(&g_DxgkSync, Dxgk, sizeof(g_DxgkSync));
        g_DxgkSyncValid = (g_DxgkSync.DxgkCbSynchronizeExecution != NULL);
    } else {
        g_DxgkSyncValid = FALSE;
    }
}

static BOOLEAN HwKeepaliveSyncCb(PVOID Context)
{
    BOOLEAN on = *(const BOOLEAN *)Context;
    if (g_Gmu == NULL) {
        return TRUE;
    }
    if (on) {
        LONG n = InterlockedIncrement(&g_KeepaliveRef);
        if (n == 1) {
            GmuDwW32(0x1F8C3u, 1u);
            DmbSy();
        }
    } else {
        /* Saturating decrement: never underflow if release pairs are unbalanced. */
        LONG cur = InterlockedCompareExchange(&g_KeepaliveRef, 0, 0);
        while (cur > 0) {
            LONG prev = InterlockedCompareExchange(&g_KeepaliveRef, cur - 1, cur);
            if (prev == cur) {
                if (cur == 1) {
                    GmuDwW32(0x1F8C3u, 0u);
                    DmbSy();
                }
                break;
            }
            cur = prev;
        }
    }
    return TRUE;
}

static VOID HwKeepaliveRefUpdate(BOOLEAN On)
{
    BOOLEAN onCopy = On;
    BOOLEAN syncRet = FALSE;
    if (g_DxgkSyncValid && g_DxgkSync.DxgkCbSynchronizeExecution != NULL &&
        KeGetCurrentIrql() <= DISPATCH_LEVEL) {
        NTSTATUS st = g_DxgkSync.DxgkCbSynchronizeExecution(
            g_DxgkSync.DeviceHandle, HwKeepaliveSyncCb, &onCopy, 0u, &syncRet);
        if (!NT_SUCCESS(st)) {
            (void)HwKeepaliveSyncCb(&onCopy);
        }
    } else {
        (void)HwKeepaliveSyncCb(&onCopy);
    }
}

/* v1.2.6.2 P0-1: GX is only safe for KGSL MMIO when BOTH the AHB fence is open
 * (GMU_AO_AHB_FENCE_CTRL 0x23B10 == 0) AND the GX GDSC power rail + GX clock are on
 * (GMU_GFX_PWR_CLK_STATUS 0x1F8D0 bits[1:0] == 0; bit0=GDSC_POWER_OFF, bit1=CLK_OFF).
 * Matches mainline a7xx_gmu_gx_is_on() and PadA750Cp.inc padA750GxAwakeRaw().
 * A dead GMU reading 0xFFFFFFFF fails both checks so callers never touch collapsed GX. */
static BOOLEAN HwGmuGxIsOn(VOID)
{
    if (g_Gmu == NULL) return FALSE;
    if (GmuDwR32(0x23B10u) != 0u) return FALSE;
    return ((R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS) & 3u) == 0u) ? TRUE : FALSE;
}

/* v1.2.4.0 Runtime IFPC keepalive enter/leave. Enter votes GMU_PWR_COL_KEEPALIVE=1 via
 * refcount and waits until HwGmuGxIsOn() (AHB fence open AND GX power/clock on) so all
 * subsequent GX/KGSL register accesses are fenced-safe. No-op when g_IfpcEnabled == FALSE. */
static BOOLEAN HwKeepaliveEnter(ULONG TimeoutPolls)
{
    if (!g_IfpcEnabled) return TRUE;
    if (!GpuIoAllowed() || g_Gmu == NULL) return FALSE;
    HwKeepaliveRefUpdate(TRUE);
    DmbSy();
    for (ULONG t = 0u; t < TimeoutPolls; t++) {
        if (HwGmuGxIsOn()) return TRUE;
        if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
            KeStallExecutionProcessor(1u);
        } else {
            StallUs(1u);
        }
    }
    HwKeepaliveRefUpdate(FALSE);
    return FALSE;
}

static VOID HwKeepaliveLeave(VOID)
{
    if (g_IfpcEnabled && g_Gmu != NULL) {
        HwKeepaliveRefUpdate(FALSE);
    }
}

/* Called under g_DcvsLock when entering F1/F2: drop the DCVS load-suppression hold token. */
static VOID HwIfpcHoldReleaseLocked(VOID)
{
    if (g_IfpcHoldActive) {
        g_IfpcHoldActive = FALSE;
        g_IfpcIdleUs = 0ULL;
        if (g_IfpcEnabled) HwKeepaliveRefUpdate(FALSE);
    }
}

/* Public API */
static VOID HwDcvsThreadStart(VOID);
static VOID HwDcvsThreadStop(VOID);

typedef struct _A740_FENCE_ACCT {
    ULONG   Fence;
    ULONG   Pid;
    ULONG   Weight;
    BOOLEAN Active;
} A740_FENCE_ACCT;

typedef struct _A740_PID_BUSY {
    ULONG    Pid;
    ULONG    LastFence;
    LONG     PendingBusyUs;
    LONGLONG FirstSubmitQpc;
    LONGLONG LastSubmitQpc;
    LONGLONG LastDrainQpc;
} A740_PID_BUSY;

#define A740_FENCE_ACCT_SLOTS 128u
#define A740_PID_BUSY_SLOTS   32u
#define A740_PID_MAX_DEBT_US  60000

static KSPIN_LOCK       g_BusyAcctLock;
static BOOLEAN          g_BusyAcctInit = FALSE;
static A740_FENCE_ACCT  g_FenceAcct[A740_FENCE_ACCT_SLOTS];
static ULONG            g_FenceAcctIdx = 0u;
static A740_PID_BUSY    g_PidBusy[A740_PID_BUSY_SLOTS];
static ULONGLONG        g_AcctLastBusy = 0ULL;
static LONGLONG         g_AcctLastQpc = 0LL;
static ULONG            g_AcctLastSubmitPid = 0u;

VOID HwInit(VOID)
{
    KeInitializeMutex(&g_HwLock, 0);
    KeInitializeMutex(&g_DcvsLock, 0);
    KeInitializeMutex(&g_TlbLock, 0);
    KeInitializeSpinLock(&g_HwAsidLock);
    A740AsidPoolInit(&g_HwAsidPool);
    RtlZeroMemory(g_HwExtAsidBitmap, sizeof(g_HwExtAsidBitmap));
    g_HwNextCtxSeqno = 0;
    g_HwAsidPoolInit = TRUE;
    KeInitializeSpinLock(&g_FenceWaiterLock);
    InitializeListHead(&g_FenceWaiterList);
    g_FenceEventInit = TRUE;
    ExInitializeRundownProtection(&g_HwMemRundown);
    ExWaitForRundownProtectionRelease(&g_HwMemRundown);
    g_HwMemRundownInit = TRUE;
    g_HwMemRundownArmed = FALSE;
    g_LastCheckedIrqCount = 0u;
    g_IrqStuckPendingStreak = 0u;
    g_LastIrqHealthQpc = 0;
    KeInitializeEvent(&g_DcvsStopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&g_DcvsWakeEvent, SynchronizationEvent, FALSE);
    g_DcvsWakeBoostPending = 0;
    g_DcvsStopInit = TRUE;
    g_DcvsThread = NULL;
    g_HwReady = FALSE; g_HwWedged = FALSE; g_FaultCount = 0;
    g_DeviceD3 = 0; g_SpiGpuHwDisabled = 0;
    g_LastBusyCycles = 0; g_LastPeakMc = 20000;
    g_SuspendCount = 0;
    RtlZeroMemory(&g_LastFaultInfo, sizeof(g_LastFaultInfo));
    g_Cb0Active = FALSE; g_Cb2Active = FALSE; g_OobHeld = FALSE; g_OobReleased = FALSE;
    g_RuntimeIfpcCfg = FALSE; g_IfpcNegotiated = FALSE; g_IfpcEnabled = FALSE;
    g_IfpcHoldActive = FALSE; g_IfpcIdleUs = 0ULL;
    g_IfpcCollapseCount = 0u; g_IfpcLastCollapseCnt = 0u; g_IfpcCollapseLogged = 0u;
    g_IfpcIsrDeferred = 0; g_IfpcFenceErrCleared = 0;
    g_ZapLoaded = FALSE;
    g_CpHalted = FALSE; g_Cb0SafeFree = TRUE;
    g_SplitPagetables = TRUE; g_KernVaBase = A740_TTBR1_BASE;
    g_ActiveTtbr0Pa = 0ULL; g_ActiveAsid = 0u;
    g_IrqCount = 0; g_IsrEntries = 0; g_FenceIrqCount = 0; g_FenceWaiters = 0; g_LastRbbmFault = 0;
    g_FenceIrqArmed = 0; g_FenceIrqArmCount = 0;
    g_KeepaliveRef = 0;
    KeInitializeSpinLock(&g_BusyAcctLock);
    RtlZeroMemory(g_FenceAcct, sizeof(g_FenceAcct));
    RtlZeroMemory(g_PidBusy, sizeof(g_PidBusy));
    g_FenceAcctIdx = 0u;
    g_AcctLastBusy = 0ULL;
    g_AcctLastQpc = 0LL;
    g_AcctLastSubmitPid = 0u;
    g_BusyAcctInit = TRUE;
}

/* SM8550 GIC-600 Distributor state reader + self-heal for wedged GPU SPI 300 */
static VOID HwReadGicSpiState(ULONG IntId, PULONG En, PULONG Pend, PULONG Act)
{
    ULONG reg, bit;
    if (En)   *En = 0u;
    if (Pend) *Pend = 0u;
    if (Act)  *Act = 0u;
    if (g_Gicd == NULL || IntId >= 1020u) return;
    reg = IntId >> 5;
    bit = IntId & 31u;
    if (En)   *En   = (R32(g_Gicd, 0x0100u + reg * 4u) >> bit) & 1u; /* GICD_ISENABLER */
    if (Pend) *Pend = (R32(g_Gicd, 0x0200u + reg * 4u) >> bit) & 1u; /* GICD_ISPENDR   */
    if (Act)  *Act  = (R32(g_Gicd, 0x0300u + reg * 4u) >> bit) & 1u; /* GICD_ISACTIVER */
}

static VOID HwReadGicSpiDetail(ULONG IntId, PULONG Ctlr, PULONG Grp, PULONG Prio, PULONG Cfg, PULONGLONG Router)
{
    if (Ctlr)   *Ctlr = 0u;
    if (Grp)    *Grp = 0u;
    if (Prio)   *Prio = 0u;
    if (Cfg)    *Cfg = 0u;
    if (Router) *Router = 0ULL;
    if (g_Gicd == NULL || IntId >= 1020u) return;
    if (Ctlr)   *Ctlr = R32(g_Gicd, 0x0000u);
    if (Grp)    *Grp  = (R32(g_Gicd, 0x0080u + (IntId >> 5) * 4u) >> (IntId & 31u)) & 1u;
    if (Prio)   *Prio = (R32(g_Gicd, 0x0400u + (IntId & ~3u)) >> ((IntId & 3u) * 8u)) & 0xFFu;
    if (Cfg)    *Cfg  = (R32(g_Gicd, 0x0C00u + (IntId >> 4) * 4u) >> ((IntId & 15u) * 2u)) & 3u;
    if (Router && IntId >= 32u) {
        ULONG lo = R32(g_Gicd, 0x6000u + IntId * 8u);
        ULONG hi = R32(g_Gicd, 0x6000u + IntId * 8u + 4u);
        *Router = ((ULONGLONG)hi << 32) | (ULONGLONG)lo;
    }
}

static VOID HwGicWaitRwpDirql(VOID)
{
    if (g_Gicd == NULL) return;
    for (ULONG i = 0u; i < 4096u; i++) {
        if ((R32(g_Gicd, 0x0000u) & (1u << 31)) == 0u) {
            break;
        }
    }
}

/* DIRQL-safe SM8550 GIC-600 SPI self-heal (matches SM8550Kit sm8550_gic_spi_heal_stuck).
 * Caller MUST mask & clear RBBM_INT_0 first so the physical SPI 300 wire is strictly LOW.
 * Safely disables SPI -> waits RWP -> verifies Group1 NS / Level-High / unmasked prio ->
 * clears stale latched pending/active bits -> refreshes GICD_IROUTER -> re-enables SPI. */
static VOID HwHealGicSpiDirql(ULONG IntId)
{
    if (g_Gicd == NULL || IntId < 32u || IntId >= 1020u) return;
    ULONG reg  = (IntId >> 5) * 4u;
    ULONG mask = 1u << (IntId & 31u);

    /* 1. Disable SPI and wait for GICD_CTLR.RWP to settle */
    W32(g_Gicd, 0x0180u + reg, mask); /* GICD_ICENABLER */
    HwGicWaitRwpDirql();

    /* 2. Ensure Group 1 Non-Secure */
    ULONG grp = R32(g_Gicd, 0x0080u + reg);
    if ((grp & mask) == 0u) {
        W32(g_Gicd, 0x0080u + reg, grp | mask);
    }

    /* 3. Ensure Level-sensitive (0b00) in GICD_ICFGR */
    ULONG creg = (IntId >> 4) * 4u;
    ULONG csh  = (IntId & 15u) * 2u;
    ULONG icfg = R32(g_Gicd, 0x0C00u + creg);
    if (((icfg >> csh) & 3u) != 0u) {
        W32(g_Gicd, 0x0C00u + creg, icfg & ~(3u << csh));
    }

    /* 4. Unmask priority if raised to >= 0xF0 */
    ULONG preg = (IntId & ~3u);
    ULONG psh  = (IntId & 3u) * 8u;
    ULONG prw  = R32(g_Gicd, 0x0400u + preg);
    ULONG curp = (prw >> psh) & 0xFFu;
    if (curp >= 0xF0u) {
        ULONG targetP = (g_GicGpuSavedPrio > 0u && g_GicGpuSavedPrio < 0xF0u) ? g_GicGpuSavedPrio : 0x50u;
        prw = (prw & ~(0xFFu << psh)) | (targetP << psh);
        W32(g_Gicd, 0x0400u + preg, prw);
    }

    /* 5. Clear stale Distributor pending latch (and stuck active bit if any) while line is LOW */
    W32(g_Gicd, 0x0280u + reg, mask); /* GICD_ICPENDR */
    if ((R32(g_Gicd, 0x0300u + reg) & mask) != 0u) {
        W32(g_Gicd, 0x0380u + reg, mask); /* GICD_ICACTIVER */
    }
    HwGicWaitRwpDirql();

    /* 6. Keep GICD_IROUTER[IntId] anchored to guaranteed-online boot CPU0 (MPIDR=0,
     *    matching Windows HAL's static GSIV 0x14C affinity). Only write IROUTER if it
     *    drifted away from CPU0, avoiding bouncing SPI 300 onto parkable worker cores. */
    ULONG roff = 0x6000u + IntId * 8u;
    ULONGLONG curRt = ((ULONGLONG)R32(g_Gicd, roff + 4u) << 32) | (ULONGLONG)R32(g_Gicd, roff);
    ULONGLONG targetRt = A740GicPickHealRouter(curRt, 0ULL);
    if (curRt != targetRt) {
        W32(g_Gicd, roff,      (ULONG)(targetRt & 0xFFFFFFFFULL));
        W32(g_Gicd, roff + 4u, (ULONG)(targetRt >> 32));
        HwGicWaitRwpDirql();
    }

    /* 7. Re-enable SPI */
    W32(g_Gicd, 0x0100u + reg, mask); /* GICD_ISENABLER */
    (void)R32(g_Gicd, 0x0100u + reg);
    DsbSy();
    InterlockedIncrement(&g_GicGpuHealCount);
}

static volatile LONG g_LastTimeoutCpInt = 0;

/* Mainline Linux a6xx_irq() equivalent: GIC_SPI 300 (GSIV 0x14C) RBBM interrupt handler (DIRQL)
 * Register dword offsets verified against Linux mainline drivers/gpu/drm/msm/registers/adreno/a6xx.xml:
 *   REG_A6XX_RBBM_INT_CLEAR_CMD         = 0x0037
 *   REG_A6XX_RBBM_INT_0_MASK            = 0x0038
 *   REG_A6XX_RBBM_INT_0_STATUS          = 0x0201
 *   REG_A6XX_GMU_GMU_PWR_COL_KEEPALIVE  = 0x1F8C3
 *   REG_A6XX_GMU_AO_AHB_FENCE_CTRL      = 0x23B10
 */
#define A740_RBBM_INT_FENCE_BITS  (1u << 20) /* CP_CACHE_FLUSH_TS (fired by EVENT_WRITE_TS 0x88000031) */
#define A740_RBBM_INT_ERROR_BITS  ((1u << 1) | (1u << 9) | (1u << 23) | (1u << 24) | \
                                   (1u << 28) | (1u << 29))
#define A740_RBBM_INT_BASE_MASK   (A740_RBBM_INT_CP_SW | A740_RBBM_INT_ERROR_BITS)
#define A740_RBBM_INT_ACTIVE_MASK (A740_RBBM_INT_FENCE_BITS | A740_RBBM_INT_BASE_MASK)

static VOID HwPreemptTriggerDirql(VOID);
static BOOLEAN HwAnyOtherRingPendingDirql(VOID);
static VOID HwFencedWriteDirql(ULONG RegDw, ULONG Val, ULONG Mask);
static VOID HwPowerUpRestoreIrq(VOID);

/* DIRQL-only one-shot arming of BIT(20) CP_CACHE_FLUSH_TS */
static VOID HwArmFenceIrqDirql(VOID)
{
    if (!GpuIoAllowed() || g_HwWedged || g_Kgsl == NULL) {
        return;
    }
    /* v1.3.3.0 P1: caller must hold a keepalive token under Runtime IFPC; fail closed if GX collapsed. */
    if (g_IfpcEnabled && g_Gmu != NULL && !HwGmuGxIsOn()) {
        return;
    }
    if (InterlockedCompareExchange(&g_FenceIrqArmed, 0, 0) == 0) {
        KgslW32(0x0037u, A740_RBBM_INT_FENCE_BITS);
        DsbSy();
        (void)KgslR32(0x0201u);
        KgslW32(0x0038u, A740_RBBM_INT_ACTIVE_MASK);
        DsbSy();
        (void)KgslR32(0x0038u);
        InterlockedExchange(&g_FenceIrqArmed, 1);
        InterlockedIncrement(&g_FenceIrqArmCount);
    }
}

/* DIRQL-serialized one-shot arming of BIT(20) CP_CACHE_FLUSH_TS for sleeping fence waiters
 * and stranded secondary rings (prevents 4-ring preemption + one-shot IRQ starvation). */
static BOOLEAN HwArmFenceIrqSyncCb(PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    BOOLEAN ifpcKeep = FALSE;
    if (!GpuIoAllowed() || g_HwWedged || g_Kgsl == NULL) {
        return TRUE;
    }
    if (g_IfpcEnabled) {
        if (!HwKeepaliveEnter(2000u)) return TRUE;
        ifpcKeep = TRUE;
    }
    if (g_ActiveRings > 1u &&
        InterlockedCompareExchange(&g_PreemptState, 0, 0) == A740_PREEMPT_NONE &&
        (KgslR32(0x0807u) & KGSL_RING_MASK) != (g_RingWptr[g_CurRing] & KGSL_RING_MASK)) {
        HwFencedWriteDirql(0x0807u, g_RingWptr[g_CurRing], 1u);
        g_RingRestoreWptr[g_CurRing] = FALSE;
    }
    if (HwAnyOtherRingPendingDirql()) {
        HwPreemptTriggerDirql();
    }
    HwArmFenceIrqDirql();
    if (ifpcKeep) HwKeepaliveLeave();
    return TRUE;
}

VOID HwArmFenceIrq(VOID)
{
    if (!GpuIoAllowed() || g_HwWedged || g_Kgsl == NULL || KeGetCurrentIrql() > DISPATCH_LEVEL) {
        return;
    }
    /* v1.3.1.0 (B5-2): single ring already armed (BIT20 unmasked) -> skip DIRQL round-trip.
     * Multi-ring still enters DIRQL to flush g_RingWptr[g_CurRing] / trigger pending rings. */
    if (g_ActiveRings <= 1u && InterlockedCompareExchange(&g_FenceIrqArmed, 0, 0) != 0) {
        return;
    }
    if (g_DxgkSyncValid && g_DxgkSync.DxgkCbSynchronizeExecution != NULL) {
        BOOLEAN syncRet = FALSE;
        NTSTATUS st = g_DxgkSync.DxgkCbSynchronizeExecution(
            g_DxgkSync.DeviceHandle, HwArmFenceIrqSyncCb, NULL, 0u, &syncRet);
        if (!NT_SUCCESS(st) && KeGetCurrentIrql() == PASSIVE_LEVEL) {
            (void)HwArmFenceIrqSyncCb(NULL);
        }
    } else if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
        (void)HwArmFenceIrqSyncCb(NULL);
    }
}

/* DIRQL-safe fenced register write (exact mainline a6xx_fenced_write) */
static VOID HwFencedWriteDirql(ULONG RegDw, ULONG Val, ULONG Mask)
{
    if (!GpuIoAllowed() || g_Kgsl == NULL) return;
    /* v1.3.3.0 P1: caller must hold a keepalive token under Runtime IFPC; never touch collapsed GX. */
    if (g_IfpcEnabled && g_Gmu != NULL && !HwGmuGxIsOn()) return;
    KgslW32(RegDw, Val);
    DmbSy();
    if (g_Gmu == NULL || !g_IfpcEnabled || !GpuIoAllowed()) return;
    /* v1.2.6.2 P1-3: cap DIRQL retries at ~2 ms worst case (8 x 50 x 5 us) instead of 32 ms,
     * and gate each attempt on HwGmuGxIsOn() (AHB fence open AND GX power/clock on). */
    for (ULONG i = 0; i < 8u; i++) {
        if ((GmuDwR32(0x23B13u) & Mask) == 0u) return;
        BOOLEAN open = FALSE;
        for (ULONG p = 0u; p < 50u; p++) {
            if (HwGmuGxIsOn()) { open = TRUE; break; }
            KeStallExecutionProcessor(5u);
        }
        if (open) {
            GmuDwW32(0x23B14u, Mask);
            DmbSy();
        }
        KgslW32(RegDw, Val);
        DmbSy();
    }
}

/* v1.2.4.0: preempt keepalive is refcounted via HwKeepaliveSyncCb (GMU_PWR_COL_KEEPALIVE
 * 0x1F8C3) instead of raw write, so ISR/DCVS/submit tokens can safely overlap the
 * persistent TRIGGERED preempt token. Returns FALSE if GX did not wake within 2000 us. */
static BOOLEAN HwPreemptKeepaliveDirql(BOOLEAN On)
{
    if (!g_IfpcEnabled || g_Gmu == NULL) return TRUE;
    if (!On) {
        /* Refcounted drop: only clears GMU_PWR_COL_KEEPALIVE when no ISR/submit/DCVS
         * token remains, so the persistent preempt token nests safely with other holders. */
        HwKeepaliveRefUpdate(FALSE);
        DmbSy();
        return TRUE;
    }
    if (!GpuIoAllowed()) return FALSE;
    HwKeepaliveRefUpdate(TRUE);
    DmbSy();
    for (ULONG t = 0; t < 2000u; t++) {
        if (HwGmuGxIsOn()) return TRUE;
        KeStallExecutionProcessor(1u);
    }
    HwKeepaliveRefUpdate(FALSE);
    DmbSy();
    return FALSE;
}

/* Exact mainline a6xx_preempt.h: get_next_ring() (DIRQL-safe) */
static ULONG HwPickNextRingDirql(VOID)
{
    if (g_ActiveRings <= 1u || g_MemptrsVa == NULL) return 0u;
    for (ULONG r = 0; r < g_ActiveRings; r++) {
        ULONG rptr = (r == g_CurRing)
                     ? HwReadCpRptr(r)
                     : (g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_RPTR] & KGSL_RING_MASK);
        BOOLEAN empty = (g_RingWptr[r] == rptr);
        if (!empty && r == g_CurRing) {
            ULONG done = g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR];
            empty = ((LONG)(done - g_RingSubmittedFence[r]) >= 0);
        }
        if (!empty) {
            return r;
        }
    }
    return g_CurRing;
}

static VOID HwPreemptIrqDirql(VOID);

/* Check if A740 SQE already completed the switch to g_NextRing (RB_BASE==next & rptr advanced
 * or idle >= 2 ms) while leaving CP_CONTEXT_SWITCH_CNTL.STOP latched at 1 with zero error.
 * If so, clear STOP=0 so software can immediately complete the transition and flush WPTR. */
static BOOLEAN HwPreemptTryClearStuckStopDirql(ULONG Cntl, ULONG RecErr)
{
    ULONG next = g_NextRing;
    if (next >= A740_NR_RINGS || g_PreemptRecVa[next] == NULL) {
        return FALSE;
    }
    ULONGLONG hwRbBase   = ((ULONGLONG)KgslR32(0x0801u) << 32) | KgslR32(0x0800u);
    ULONGLONG nextRbBase = g_KernVaBase + A740_OFF_RING + (ULONGLONG)next * A740_RING_STRIDE_BYTES;
    ULONG hwRptr = HwReadCpRptr(next) & KGSL_RING_MASK;
    ULONG hwWptr = KgslR32(0x0807u) & KGSL_RING_MASK;
    ULONG rbbmSt = HwReadRbbmStatusSafe();
    LARGE_INTEGER freq = { 0 };
    LONGLONG now = KeQueryPerformanceCounter(&freq).QuadPart;
    LONGLONG t0  = InterlockedCompareExchange64(&g_PreemptTriggerQpc, 0, 0);
    ULONGLONG elapsedMs = (freq.QuadPart > 0 && now > t0 && t0 > 0)
                          ? (((ULONGLONG)(now - t0) * 1000ULL) / (ULONGLONG)freq.QuadPart)
                          : 0ULL;
    if (A740PreemptIsHwAlreadyOnNextRing(hwRbBase, nextRbBase, Cntl, RecErr,
                                         hwRptr, hwWptr, g_PreemptRecVa[next]->rptr,
                                         rbbmSt, elapsedMs, KGSL_RING_MASK)) {
        HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, 0u, 2u);
        InterlockedIncrement(&g_PreemptStopFixups);
        return TRUE;
    }
    return FALSE;
}

/* Reconcile completed HW preemption switch if CP_SW IRQ was raced/delayed,
 * and recover if CP_CONTEXT_SWITCH_CNTL.STOP=1 deadlocked on an already-idle (rptr==wptr) ring. */
static VOID HwPreemptReconcileDirql(VOID)
{
    /* v1.3.3.0 P1: caller must hold a keepalive token under Runtime IFPC; fail closed on collapse. */
    if (g_IfpcEnabled && g_Gmu != NULL && !HwGmuGxIsOn()) {
        return;
    }
    if (g_ActiveRings > 1u &&
        InterlockedCompareExchange(&g_PreemptState, 0, 0) == A740_PREEMPT_TRIGGERED) {
        ULONG cntl = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL);
        if ((cntl & A7XX_CP_CTX_SW_CNTL_STOP) == 0u) {
            /* Match mainline a6xx_preempt.c: never clear RBBM_INT_CP_SW (0x0037) outside
             * HwIsr while CP_SW is unmasked, or we de-assert level-triggered SPI 300 behind
             * GIC-600's back and race into spurious status==0 ISRs. If CP_SW is already
             * in-flight, HwIsr clears it and HwPreemptIrqDirql() safely ignores it once
             * g_PreemptState transitions out of TRIGGERED. */
            HwPreemptIrqDirql();
            return;
        }
        ULONG recErr = 0u;
        if (g_CurRing < A740_NR_RINGS && g_PreemptRecVa[g_CurRing] != NULL) {
            recErr |= g_PreemptRecVa[g_CurRing]->err_no;
        }
        if (g_NextRing < A740_NR_RINGS && g_PreemptRecVa[g_NextRing] != NULL) {
            recErr |= g_PreemptRecVa[g_NextRing]->err_no;
        }
        if (HwPreemptTryClearStuckStopDirql(cntl, recErr)) {
            HwPreemptIrqDirql();
            return;
        }
        /* Detect idle-ring or missed-edge preemption stall on g_CurRing:
         * On A740 SQE, CP_CONTEXT_SWITCH_CNTL.STOP is 0->1 edge-sensitive. If CP already passed
         * CP_CONTEXT_SWITCH_YIELD and parked at rptr==wptr (idle) before STOP=1 latched, or missed
         * the edge while busy, re-arm STOP with a fresh 0->1 pulse before flushing RB_WPTR. */
        if (g_CurRing < A740_NR_RINGS) {
            ULONGLONG hwRbBase  = ((ULONGLONG)KgslR32(0x0801u) << 32) | KgslR32(0x0800u);
            ULONGLONG curRbBase = g_KernVaBase + A740_OFF_RING + (ULONGLONG)g_CurRing * A740_RING_STRIDE_BYTES;
            if (hwRbBase == curRbBase) {
                ULONG hwRptr = HwReadCpRptr(g_CurRing) & KGSL_RING_MASK;
                ULONG hwWptr = KgslR32(0x0807u) & KGSL_RING_MASK;
                ULONG rbbmSt = HwReadRbbmStatusSafe();
                LARGE_INTEGER freq = { 0 };
                LONGLONG now = KeQueryPerformanceCounter(&freq).QuadPart;
                LONGLONG t0  = InterlockedCompareExchange64(&g_PreemptTriggerQpc, 0, 0);
                ULONGLONG elapsedMs = (freq.QuadPart > 0 && now > t0 && t0 > 0)
                                      ? (((ULONGLONG)(now - t0) * 1000ULL) / (ULONGLONG)freq.QuadPart)
                                      : 0ULL;
                if (hwRptr == hwWptr && (rbbmSt & ~1u) == 0u) {
                    if (elapsedMs >= 2ULL && g_RingWptr[g_CurRing] != hwWptr) {
                        /* Re-arm STOP with a fresh 0->1 edge; only flush WPTR if SQE did not
                         * immediately complete the switch to g_NextRing on the 0->1 pulse! */
                        HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, 0u, 2u);
                        HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_CNTL,
                                           A7XX_CP_CTX_SW_CNTL_LEVEL_RING | A7XX_CP_CTX_SW_CNTL_STOP, 2u);
                        ULONGLONG rbAfter = ((ULONGLONG)KgslR32(0x0801u) << 32) | KgslR32(0x0800u);
                        ULONG cntlAfter   = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL);
                        if (rbAfter != curRbBase || (cntlAfter & A7XX_CP_CTX_SW_CNTL_STOP) == 0u) {
                            if ((cntlAfter & A7XX_CP_CTX_SW_CNTL_STOP) == 0u) {
                                HwPreemptIrqDirql();
                            }
                            return;
                        }
                        HwFencedWriteDirql(0x0807u, g_RingWptr[g_CurRing], 1u);
                        g_RingRestoreWptr[g_CurRing] = FALSE;
                        InterlockedExchange64(&g_PreemptTriggerQpc, now);
                    }
                } else if (elapsedMs >= 4ULL && g_RingVa[g_CurRing] != NULL) {
                    ULONG bvRptr = KgslR32(0x0A66u) & KGSL_RING_MASK;
                    if (!A740PreemptIsBvYieldHazard((const uint32_t *)g_RingVa[g_CurRing],
                                                    hwRptr, bvRptr, hwWptr, KGSL_RING_MASK)) {
                        HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, 0u, 2u);
                        HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_CNTL,
                                           A7XX_CP_CTX_SW_CNTL_LEVEL_RING | A7XX_CP_CTX_SW_CNTL_STOP, 2u);
                        InterlockedExchange64(&g_PreemptTriggerQpc, now);
                    }
                }
            }
        }
    }
}

typedef struct _A740_KICK_YIELD_CTX {
    ULONG Ring;
    ULONG NewWptr;
} A740_KICK_YIELD_CTX;

static BOOLEAN HwKickYieldSyncCb(PVOID Context)
{
    const A740_KICK_YIELD_CTX *kc = (const A740_KICK_YIELD_CTX *)Context;
    BOOLEAN ifpcKeep = FALSE;
    if (!g_HwReady || g_HwWedged || g_CurRing != kc->Ring) {
        return TRUE;
    }
    if (InterlockedCompareExchange(&g_PreemptState, 0, 0) != A740_PREEMPT_TRIGGERED) {
        return TRUE;
    }
    if (g_IfpcEnabled) {
        if (!HwKeepaliveEnter(2000u)) return TRUE;
        ifpcKeep = TRUE;
    }
    ULONGLONG hwRbBase  = ((ULONGLONG)KgslR32(0x0801u) << 32) | KgslR32(0x0800u);
    ULONGLONG curRbBase = g_KernVaBase + A740_OFF_RING + (ULONGLONG)kc->Ring * A740_RING_STRIDE_BYTES;
    if (hwRbBase != curRbBase) {
        /* Hardware already switched RB_BASE to g_NextRing; reconcile instead of touching WPTR */
        HwPreemptReconcileDirql();
        if (ifpcKeep) HwKeepaliveLeave();
        return TRUE;
    }
    /* Re-arm STOP with a fresh 0->1 edge first. If SQE immediately accepts the pulse and
     * switches away from kc->Ring, do NOT touch the new ring's CP_RB_WPTR! */
    HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, 0u, 2u);
    HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_CNTL,
                       A7XX_CP_CTX_SW_CNTL_LEVEL_RING | A7XX_CP_CTX_SW_CNTL_STOP, 2u);
    ULONGLONG rbAfter = ((ULONGLONG)KgslR32(0x0801u) << 32) | KgslR32(0x0800u);
    ULONG cntlAfter   = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL);
    if (rbAfter != curRbBase || (cntlAfter & A7XX_CP_CTX_SW_CNTL_STOP) == 0u) {
        if ((cntlAfter & A7XX_CP_CTX_SW_CNTL_STOP) == 0u) {
            HwPreemptIrqDirql();
        }
        if (ifpcKeep) HwKeepaliveLeave();
        return TRUE;
    }
    g_RingWptr[kc->Ring] = kc->NewWptr;
    DmbSy();
    HwFencedWriteDirql(0x0807u, kc->NewWptr, 1u);
    g_RingRestoreWptr[kc->Ring] = FALSE;
    InterlockedExchange64(&g_PreemptTriggerQpc, KeQueryPerformanceCounter(NULL).QuadPart);
    if (ifpcKeep) HwKeepaliveLeave();
    return TRUE;
}

/* PASSIVE_LEVEL helper called from HwWaitFenceEx: if CP_CONTEXT_SWITCH_CNTL.STOP=1 has stalled
 * >= 2 ms on an already-idle ring (hwRptr == hwWptr, RBBM_STATUS == 0x1), acquire g_HwLock
 * without blocking submitters, re-arm STOP (0->1) and either flush any queued submit on g_CurRing
 * (when g_RingRestoreWptr[r] is set) or append a bare SYNC|BOTH + IB1LIST_END + YIELD packet so
 * SQE wakes up and completes the preemption switch in < 50 us. */
static VOID HwKickStuckIdlePreempt(VOID)
{
    if (g_ActiveRings <= 1u || !g_HwReady || g_HwWedged || g_Kgsl == NULL ||
        KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    if (InterlockedCompareExchange(&g_PreemptState, 0, 0) != A740_PREEMPT_TRIGGERED) {
        return;
    }
    LARGE_INTEGER freq = { 0 };
    LONGLONG now = KeQueryPerformanceCounter(&freq).QuadPart;
    LONGLONG t0  = InterlockedCompareExchange64(&g_PreemptTriggerQpc, 0, 0);
    if (freq.QuadPart <= 0 || t0 <= 0 || now <= t0) {
        return;
    }
    ULONGLONG elapsedMs = ((ULONGLONG)(now - t0) * 1000ULL) / (ULONGLONG)freq.QuadPart;
    if (elapsedMs < 2ULL) {
        return;
    }
    LARGE_INTEGER zeroTo;
    zeroTo.QuadPart = 0LL;
    if (KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, &zeroTo) != STATUS_SUCCESS) {
        return;
    }
    BOOLEAN ifpcKeep = FALSE;
    if (g_IfpcEnabled) {
        if (!HwKeepaliveVote(TRUE)) {
            KeReleaseMutex(&g_HwLock, FALSE);
            return;
        }
        ifpcKeep = TRUE;
    }
    ULONG r = g_CurRing;
    BOOLEAN needReconcile = FALSE;
    if (r < A740_NR_RINGS && g_RingVa[r] != NULL &&
        InterlockedCompareExchange(&g_PreemptState, 0, 0) == A740_PREEMPT_TRIGGERED) {
        ULONGLONG hwRbBase  = ((ULONGLONG)KgslR32(0x0801u) << 32) | KgslR32(0x0800u);
        ULONGLONG curRbBase = g_KernVaBase + A740_OFF_RING + (ULONGLONG)r * A740_RING_STRIDE_BYTES;
        ULONG cntl   = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL);
        ULONG hwRptr = HwReadCpRptr(r) & KGSL_RING_MASK;
        ULONG hwWptr = KgslR32(0x0807u) & KGSL_RING_MASK;
        ULONG rbbmSt = HwReadRbbmStatusSafe();
        if (hwRbBase != curRbBase) {
            needReconcile = TRUE;
        } else if ((cntl & A7XX_CP_CTX_SW_CNTL_STOP) != 0u &&
                   hwRptr == hwWptr && (rbbmSt & ~1u) == 0u) {
            A740_KICK_YIELD_CTX kc;
            BOOLEAN doKick = FALSE;
            kc.Ring = r;
            if (g_RingWptr[r] != hwWptr) {
                /* Queued submit already sitting in g_RingVa[r] ending in YIELD: pulse STOP 0->1 + flush */
                kc.NewWptr = g_RingWptr[r];
                doKick = TRUE;
            } else if (((hwRptr - hwWptr - 1u) & KGSL_RING_MASK) >= 16u) {
                volatile ULONG *rva = g_RingVa[r];
                ULONG w = hwWptr;
                rva[(w + 0u) & KGSL_RING_MASK] = Pm4Type7(0x17u, 1u);
                rva[(w + 1u) & KGSL_RING_MASK] = A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH;
                rva[(w + 2u) & KGSL_RING_MASK] = Pm4Type7(0x65u, 1u);
                rva[(w + 3u) & KGSL_RING_MASK] = 0x0000000Eu; /* IB1LIST end */
                rva[(w + 4u) & KGSL_RING_MASK] = Pm4Type7(A740_CP_CONTEXT_SWITCH_YIELD, 4u);
                rva[(w + 5u) & KGSL_RING_MASK] = 0u;
                rva[(w + 6u) & KGSL_RING_MASK] = 0u;
                rva[(w + 7u) & KGSL_RING_MASK] = 1u;
                rva[(w + 8u) & KGSL_RING_MASK] = 0u;
                DmbSy();
                kc.NewWptr = (w + 9u) & KGSL_RING_MASK;
                doKick = TRUE;
            }
            if (doKick) {
                if (g_DxgkSyncValid && g_DxgkSync.DxgkCbSynchronizeExecution != NULL) {
                    BOOLEAN syncRet = FALSE;
                    (void)g_DxgkSync.DxgkCbSynchronizeExecution(
                        g_DxgkSync.DeviceHandle, HwKickYieldSyncCb, &kc, 0u, &syncRet);
                } else {
                    (void)HwKickYieldSyncCb(&kc);
                }
            }
        }
    }
    if (ifpcKeep) (void)HwKeepaliveVote(FALSE);
    KeReleaseMutex(&g_HwLock, FALSE);
    if (needReconcile) {
        HwTriggerPreempt(0u);
    }
}

/* Exact mainline a6xx_preempt.c: a6xx_preempt_trigger() (called at DIRQL or under SynchronizeExecution) */
static VOID HwPreemptTriggerDirql(VOID)
{
    ULONG next;
    ULONG cntl;
    ULONGLONG smmuIova, recIova;
    A740_CP_SMMU_INFO *sinfo;
    A740_PREEMPT_RECORD *rec;
    BOOLEAN ifpcGuard = FALSE;

    if (g_ActiveRings <= 1u || !g_HwReady || g_HwWedged ||
        g_PreemptSmmuVa == NULL || g_MemptrsVa == NULL) {
        return;
    }
    if (g_IfpcEnabled) {
        if (!HwKeepaliveEnter(2000u)) return;
        ifpcGuard = TRUE;
    }
    HwPreemptReconcileDirql();
    if (InterlockedCompareExchange(&g_PreemptState, A740_PREEMPT_START, A740_PREEMPT_NONE) != A740_PREEMPT_NONE) {
        if (ifpcGuard) HwKeepaliveLeave();
        return; /* Preemption already in flight */
    }

    next = HwPickNextRingDirql();
    if (next == g_CurRing) {
        if (g_RingRestoreWptr[g_CurRing] ||
            (KgslR32(0x0807u) & KGSL_RING_MASK) != (g_RingWptr[g_CurRing] & KGSL_RING_MASK)) {
            HwFencedWriteDirql(0x0807u, g_RingWptr[g_CurRing], 1u);
            g_RingRestoreWptr[g_CurRing] = FALSE;
        }
        InterlockedExchange(&g_PreemptState, A740_PREEMPT_NONE);
        if (ifpcGuard) HwKeepaliveLeave();
        return;
    }

    /* Prevent 0-dword back-to-back A->B->A preemption before freshly restored g_CurRing
     * has executed CP_SET_PSEUDO_REG (which arms SQE's NON_SECURE_SAVE_ADDR for g_CurRing).
     * Without this guard, triggering 2->0 immediately after 0->2 (with RING[2] still at 0 dwords)
     * caused SQE to switch RB to RING[0] while leaving CB0_TTBR0 on RING[2] and STOP=1! */
    if (g_CurRingNeedProgress) {
        ULONG curRptr = HwReadCpRptr(g_CurRing) & KGSL_RING_MASK;
        ULONG curWptr = KgslR32(0x0807u) & KGSL_RING_MASK;
        ULONG curDone = g_MemptrsVa[MEMPTRS_RING(g_CurRing) + MEMPTRS_OFF_FENCE_BR];
        if (!A740PreemptCanSwitchCurRing(1, g_CurRingEntryRptr, g_CurRingEntryDone,
                                         curRptr, curWptr, curDone,
                                         g_CurRingEntryMinDw, KGSL_RING_MASK)) {
            if (g_RingRestoreWptr[g_CurRing] ||
                curWptr != (g_RingWptr[g_CurRing] & KGSL_RING_MASK)) {
                HwFencedWriteDirql(0x0807u, g_RingWptr[g_CurRing], 1u);
                g_RingRestoreWptr[g_CurRing] = FALSE;
            }
            InterlockedExchange(&g_PreemptState, A740_PREEMPT_NONE);
            HwArmFenceIrqDirql();
            if (ifpcGuard) HwKeepaliveLeave();
            return;
        }
        g_CurRingNeedProgress = FALSE;
    }

    /* Prevent A740 BR/BV yield-crossing split (CP_OPCODE_ERROR_BV 0x2000):
     * Never assert CP_CONTEXT_SWITCH_CNTL.STOP=1 while BV has already stepped past a
     * CP_CONTEXT_SWITCH_YIELD ahead of BR, or while BR/BV are straddling a non-terminal
     * YIELD with another submit already queued in CP_RB_WPTR. Spin up to 8 us for the
     * 5-dword YIELD to clear; if still in the hazard zone, defer cleanly and re-arm BIT(20). */
    if (g_CurRing < A740_NR_RINGS && g_RingVa[g_CurRing] != NULL) {
        ULONG brRptr = HwReadCpRptr(g_CurRing) & KGSL_RING_MASK;
        ULONG bvRptr = KgslR32(0x0A66u) & KGSL_RING_MASK;
        ULONG curWptr = KgslR32(0x0807u) & KGSL_RING_MASK;
        if (A740PreemptIsBvYieldHazard((const uint32_t *)g_RingVa[g_CurRing],
                                       brRptr, bvRptr, curWptr, KGSL_RING_MASK)) {
            BOOLEAN stillHazard = TRUE;
            for (ULONG waitUs = 0u; waitUs < 8u; waitUs++) {
                KeStallExecutionProcessor(1u);
                brRptr = HwReadCpRptr(g_CurRing) & KGSL_RING_MASK;
                bvRptr = KgslR32(0x0A66u) & KGSL_RING_MASK;
                curWptr = KgslR32(0x0807u) & KGSL_RING_MASK;
                if (!A740PreemptIsBvYieldHazard((const uint32_t *)g_RingVa[g_CurRing],
                                                brRptr, bvRptr, curWptr, KGSL_RING_MASK)) {
                    stillHazard = FALSE;
                    break;
                }
            }
            if (stillHazard) {
                InterlockedIncrement(&g_PreemptBvDeferCount);
                InterlockedExchange(&g_PreemptState, A740_PREEMPT_NONE);
                HwArmFenceIrqDirql();
                if (ifpcGuard) HwKeepaliveLeave();
                return;
            }
        }
    }

    sinfo = (A740_CP_SMMU_INFO *)((PUCHAR)g_PreemptSmmuVa + (SIZE_T)next * PAGE_SIZE);
    rec = g_PreemptRecVa[next];
    if (rec == NULL) {
        InterlockedExchange(&g_PreemptState, A740_PREEMPT_NONE);
        if (ifpcGuard) HwKeepaliveLeave();
        return;
    }
    {
        /* Exact mainline a6xx_preempt.c:236-243: restore GPU-executed memptrs->ttbr0 & context_idr! */
        ULONGLONG ringTtbr0 = ((ULONGLONG)g_MemptrsVa[MEMPTRS_RING(next) + MEMPTRS_OFF_TTBR0_LO + 1u] << 32) |
                              (ULONGLONG)g_MemptrsVa[MEMPTRS_RING(next) + MEMPTRS_OFF_TTBR0_LO];
        ULONG ringCtxIdr    = g_MemptrsVa[MEMPTRS_RING(next) + MEMPTRS_OFF_TTBR0_LO + 2u];
        if (ringTtbr0 == 0ULL) {
            ringTtbr0 = g_RingTtbr0Pa[next] | ((ULONGLONG)g_RingAsid[next] << 48);
        }
        sinfo->ttbr0 = ringTtbr0;
        sinfo->context_idr = ringCtxIdr;
    }
    rec->wptr = g_RingWptr[next];
    g_RingRestoreWptr[next] = FALSE;
    DsbSy();

    if (!HwPreemptKeepaliveDirql(TRUE)) {
        InterlockedExchange(&g_PreemptState, A740_PREEMPT_NONE);
        if (ifpcGuard) HwKeepaliveLeave();
        return;
    }
    if (ifpcGuard) {
        HwKeepaliveLeave();
        ifpcGuard = FALSE;
    }

    smmuIova = g_KernVaBase + A740_OFF_PREEMPT_SMMU + (ULONGLONG)next * PAGE_SIZE;
    recIova  = g_KernVaBase + A740_OFF_PREEMPT_REC_BASE + (ULONGLONG)next * A740_PREEMPT_REC_STRIDE;

    HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_LO, (ULONG)smmuIova, 2u);
    HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_HI, (ULONG)(smmuIova >> 32), 2u);
    HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_LO, (ULONG)recIova, 2u);
    HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_HI, (ULONG)(recIova >> 32), 2u);

    g_NextRing = next;
    InterlockedExchange64(&g_PreemptTriggerQpc, KeQueryPerformanceCounter(NULL).QuadPart);
    InterlockedExchange(&g_PreemptState, A740_PREEMPT_TRIGGERED);

    /* Clean ring-level preemption (LEVEL_RING | STOP): switches cleanly at CP_CONTEXT_SWITCH_YIELD
     * boundaries without corrupting mid-bin GMEM/BV state (no NON_PRIV_SAVE_ADDR needed).
     * Never clear unmasked CP_SW (0x0037) outside HwIsr; HwPreemptIrqDirql() cleanly handles
     * any raced CP_SW while STOP==1 && recErr==0 without poisoning g_PreemptState. */
    cntl = A7XX_CP_CTX_SW_CNTL_LEVEL_RING | A7XX_CP_CTX_SW_CNTL_STOP;
    HwFencedWriteDirql(REG_A7XX_CP_CONTEXT_SWITCH_CNTL, cntl, 2u);
}

/* Exact mainline a6xx_preempt.c: a6xx_preempt_irq() (DIRQL on A6XX_RBBM_INT_0_MASK_CP_SW) */
static VOID HwPreemptIrqDirql(VOID)
{
    ULONG st;
    /* v1.3.3.0 P1: caller must hold a keepalive token under Runtime IFPC; fail closed on collapse. */
    if (g_IfpcEnabled && g_Gmu != NULL && !HwGmuGxIsOn()) {
        return;
    }
    if (InterlockedCompareExchange(&g_PreemptState, A740_PREEMPT_PENDING, A740_PREEMPT_TRIGGERED) != A740_PREEMPT_TRIGGERED) {
        return;
    }
    st = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL);
    if ((st & A7XX_CP_CTX_SW_CNTL_STOP) != 0u) {
        ULONG recErr = 0u;
        if (g_CurRing < A740_NR_RINGS && g_PreemptRecVa[g_CurRing] != NULL) {
            recErr |= g_PreemptRecVa[g_CurRing]->err_no;
        }
        if (g_NextRing < A740_NR_RINGS && g_PreemptRecVa[g_NextRing] != NULL) {
            recErr |= g_PreemptRecVa[g_NextRing]->err_no;
        }
        if ((st & 0x2u) == 0u && recErr == 0u) {
            if (!HwPreemptTryClearStuckStopDirql(st, recErr)) {
                /* Spurious/raced CP_SW while hardware is still cleanly switching with zero error:
                 * restore TRIGGERED so the genuine completion CP_SW finishes the switch without
                 * poisoning g_PreemptState to FAULTED. */
                InterlockedExchange(&g_PreemptState, A740_PREEMPT_TRIGGERED);
                return;
            }
            /* Hardware already switched RB_BASE to g_NextRing and ran past rec[next]->rptr:
             * STOP has been cleared above, fall through to complete transition cleanly! */
        } else {
            InterlockedExchange(&g_PreemptState, A740_PREEMPT_FAULTED);
            InterlockedIncrement(&g_PreemptFaults);
            InterlockedOr((volatile LONG *)&g_PendingErrStatus, A740_RBBM_INT_CP_SW);
            HwPreemptKeepaliveDirql(FALSE);
            return;
        }
    }

    g_CurRing = g_NextRing;
    InterlockedIncrement(&g_PreemptCount);
    {
        ULONG entryRptr = (g_CurRing < A740_NR_RINGS && g_PreemptRecVa[g_CurRing] != NULL)
                          ? (g_PreemptRecVa[g_CurRing]->rptr & KGSL_RING_MASK)
                          : (HwReadCpRptr(g_CurRing) & KGSL_RING_MASK);
        ULONG entryMinDw = A740_PREEMPT_MIN_DW_SMMU;
        if (g_CurRing < A740_NR_RINGS && g_RingVa[g_CurRing] != NULL &&
            g_RingVa[g_CurRing][(entryRptr + 2u) & KGSL_RING_MASK] == Pm4Type7(A740_CP_SET_PSEUDO_REG, 12u)) {
            entryMinDw = A740_PREEMPT_MIN_DW_PLAIN;
        }
        g_CurRingEntryRptr = entryRptr;
        g_CurRingEntryDone = (g_MemptrsVa != NULL && g_CurRing < A740_NR_RINGS)
                             ? g_MemptrsVa[MEMPTRS_RING(g_CurRing) + MEMPTRS_OFF_FENCE_BR] : 0u;
        g_CurRingEntryMinDw = entryMinDw;
        g_CurRingNeedProgress = TRUE;
    }
    if (g_RingRestoreWptr[g_CurRing] ||
        (KgslR32(0x0807u) & KGSL_RING_MASK) != (g_RingWptr[g_CurRing] & KGSL_RING_MASK)) {
        HwFencedWriteDirql(0x0807u, g_RingWptr[g_CurRing], 1u);
        g_RingRestoreWptr[g_CurRing] = FALSE;
    }
    InterlockedExchange(&g_PreemptState, A740_PREEMPT_NONE);
    HwPreemptKeepaliveDirql(FALSE);

    /* Retrigger if an even higher-priority ring became runnable while switch was in flight
     * (g_CurRingNeedProgress ensures freshly restored g_CurRing runs past CP_SET_PSEUDO_REG first). */
    HwPreemptTriggerDirql();
}

/* Fast zero-MMIO check: does any ring other than g_CurRing have pending work, or is a preempt active? */
static BOOLEAN HwAnyOtherRingPendingDirql(VOID)
{
    volatile ULONG *memptrs = g_MemptrsVa;
    ULONG activeRings = g_ActiveRings;
    if (activeRings > A740_NR_RINGS) {
        activeRings = A740_NR_RINGS;
    }
    if (!g_HwReady || activeRings <= 1u || memptrs == NULL) {
        return FALSE;
    }
    if (InterlockedCompareExchange(&g_PreemptState, 0, 0) != A740_PREEMPT_NONE) {
        return TRUE;
    }
    if (g_RingRestoreWptr[g_CurRing]) {
        return TRUE;
    }
    for (ULONG r = 0u; r < activeRings; r++) {
        if (r == g_CurRing) {
            continue;
        }
        ULONG rptr = memptrs[MEMPTRS_RING(r) + MEMPTRS_OFF_RPTR] & KGSL_RING_MASK;
        if (g_RingWptr[r] != rptr) {
            return TRUE;
        }
    }
    return FALSE;
}

BOOLEAN HwIsr(PBOOLEAN QueueDpc)
{
    ULONG status, mask;
    BOOLEAN ifpcKeep = FALSE;

    if (QueueDpc != NULL) {
        *QueueDpc = FALSE;
    }
    /* Audit #2: return FALSE immediately when D3/F1/F2 (RBBM/SPI 332 disabled + GX may be collapsed). */
    if (!GpuIoAllowed() || g_Kgsl == NULL || g_Gmu == NULL) {
        return FALSE;
    }
    InterlockedIncrement(&g_IsrEntries);

    if (g_IfpcEnabled) {
        /* v1.2.6.2 P0-2: 2000 us wake budget (GMU wake 200-400 us + GDSC/clock settle).
         * If GX still does not wake: NEVER read/write GX. GIC SPI 300 is level-triggered,
         * so returning with RBBM_INT_0 still asserted causes a DIRQL storm / HAL SPI lockout;
         * mask + pending-clear SPI 300 here, then let HwDpc restore mask/SPI from PASSIVE
         * once the fence + pwr/clk gate is truly open. */
        if (!HwKeepaliveEnter(2000u)) {
            InterlockedIncrement(&g_IfpcIsrDeferred);
            if (g_Gicd != NULL && A740_GIC_INTID_GPU < 1020u) {
                ULONG reg = (A740_GIC_INTID_GPU >> 5) * 4u;
                ULONG gmask = 1u << (A740_GIC_INTID_GPU & 31u);
                W32(g_Gicd, 0x0180u + reg, gmask); /* GICD_ICENABLER */
                HwGicWaitRwpDirql();
                W32(g_Gicd, 0x0280u + reg, gmask); /* GICD_ICPENDR */
                HwGicWaitRwpDirql();
                InterlockedExchange(&g_SpiGpuHwDisabled, 1);
            }
            InterlockedExchange(&g_FenceIrqArmed, 0);
            if (QueueDpc != NULL) *QueueDpc = TRUE;
            return TRUE;
        }
        ifpcKeep = TRUE;
    }

    /* On-demand one-shot fence IRQ handler:
     * When BIT(20) CP_CACHE_FLUSH_TS fires, IMMEDIATELY mask BIT(20) back to BASE_MASK
     * BEFORE clearing RBBM_INT_CLEAR_CMD and returning to GICv3 EOI. This guarantees
     * SPI 300 is strictly LOW at EOI (eliminating back-to-back level-high interrupt storms
     * that trip Windows ARM64 HAL GICD_ICENABLER storm protection), while HwDpc wakes all
     * sleeping waiters so any still-pending waiter cleanly re-arms BIT(20) at PASSIVE_LEVEL. */
    mask = KgslR32(0x0038u);
    status = KgslR32(0x0201u); /* REG_A6XX_RBBM_INT_0_STATUS */
    if (status != 0u && status != 0xFFFFFFFFu) {
        BOOLEAN sawFence = FALSE;
        for (ULONG pass = 0u; pass < 8u && status != 0u && status != 0xFFFFFFFFu; pass++) {
            if (status & A740_RBBM_INT_FENCE_BITS) {
                sawFence = TRUE;
                /* One-shot disarm BIT(20) BEFORE clearing 0x0037 so a follow-up submit cannot
                 * re-assert SPI 300 while we are clearing/EOI-ing! */
                mask &= ~A740_RBBM_INT_FENCE_BITS;
                KgslW32(0x0038u, mask);
                InterlockedExchange(&g_FenceIrqArmed, 0);
            }
            KgslW32(0x0037u, status); /* REG_A6XX_RBBM_INT_CLEAR_CMD */
            DsbSy();

            if (pass == 0u) {
                InterlockedIncrement(&g_IrqCount);
            }
            if (status & A740_RBBM_INT_ERROR_BITS) {
                g_LastRbbmFault = status;
                InterlockedOr((volatile LONG *)&g_PendingErrStatus, (LONG)(status & A740_RBBM_INT_ERROR_BITS));
                InterlockedIncrement(&g_ErrIrqCount);
                if (QueueDpc != NULL) *QueueDpc = TRUE;
            }
            if (status & A740_RBBM_INT_CP_SW) {
                HwPreemptIrqDirql();
            }
            if (status & A740_RBBM_INT_FENCE_BITS) {
                InterlockedIncrement(&g_FenceIrqCount);
                if (HwAnyOtherRingPendingDirql()) {
                    HwPreemptTriggerDirql();
                }
            }
            /* Re-read AFTER preemption work to ensure all enabled bits are LOW before GIC EOI */
            status = KgslR32(0x0201u);
            if ((status & mask) == 0u) {
                break;
            }
        }
        /* Mask noisy sticky error bits while keeping CP_SW active */
        if (status != 0xFFFFFFFFu &&
            ((status & mask) & ~(A740_RBBM_INT_FENCE_BITS | A740_RBBM_INT_CP_SW)) != 0u) {
            mask &= (A740_RBBM_INT_FENCE_BITS | A740_RBBM_INT_CP_SW);
            KgslW32(0x0038u, mask);
            KgslW32(0x0037u, status);
            DsbSy();
            (void)KgslR32(0x0201u);
        }
        DmbSy();
        if (QueueDpc != NULL && (sawFence || InterlockedCompareExchange(&g_FenceWaiters, 0, 0) > 0)) {
            *QueueDpc = TRUE;
        }
    }

    if (ifpcKeep) {
        HwKeepaliveLeave();
    }
    /* Match mainline Linux a6xx_irq() (always returns IRQ_HANDLED): GSIV 0x14C (GIC_SPI 300)
     * is Exclusive to Adreno 750 RBBM; returning FALSE on a raced/spurious status==0 wake
     * causes Windows ARM64 HAL to permanently disable SPI 300 in GICD_ICENABLER! */
    return TRUE;
}

static ULONG HwCompletedFenceWithMemptrs(volatile ULONG *memptrs, ULONG activeRings)
{
    if (activeRings <= 1u) {
        return memptrs[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR];
    }
    /* Return conservative global watermark: min completed across busy rings, or max across all if idle */
    BOOLEAN anyBusy = FALSE;
    ULONG minBusy = 0u;
    ULONG maxDone = memptrs[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR];
    for (ULONG r = 0; r < activeRings; r++) {
        ULONG done = memptrs[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR];
        ULONG sub  = g_RingSubmittedFence[r];
        if ((LONG)(done - maxDone) > 0) maxDone = done;
        if ((LONG)(sub - done) > 0) {
            if (!anyBusy || (LONG)(done - minBusy) < 0) {
                minBusy = done;
                anyBusy = TRUE;
            }
        }
    }
    return anyBusy ? minBusy : maxDone;
}

static BOOLEAN HwIsFenceDone(ULONG Fence)
{
    BOOLEAN done = FALSE;
    if (Fence == 0u) return TRUE;
    if (!g_HwReady || !HwAcquireMemRef()) return FALSE;
    volatile ULONG *memptrs = g_MemptrsVa;
    ULONG activeRings = g_ActiveRings;
    if (activeRings > A740_NR_RINGS) activeRings = A740_NR_RINGS;
    if (g_HwReady && memptrs != NULL) {
        DmbSy();
        if (activeRings <= 1u) {
            done = ((LONG)(memptrs[MEMPTRS_RING(0u) + MEMPTRS_OFF_FENCE_BR] - Fence) >= 0);
        } else {
            /* Fall back to the global completion floor on table wrap. */
            ULONG idx = Fence & A740_FENCE_RING_MASK;
            ULONGLONG slot = (ULONGLONG)InterlockedCompareExchange64(&g_FenceRingTab[idx], 0, 0);
            ULONG tagFence = (ULONG)(slot >> 32);
            ULONG r = (ULONG)slot;
            if (tagFence == Fence && r < activeRings) {
                done = ((LONG)(memptrs[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR] - Fence) >= 0);
            } else {
                done = ((LONG)(HwCompletedFenceWithMemptrs(memptrs, activeRings) - Fence) >= 0);
            }
        }
    }
    HwReleaseMemRef();
    return done;
}

static VOID HwWakeFenceWaiters(BOOLEAN WakeAll)
{
    KLOCK_QUEUE_HANDLE lq;
    BOOLEAN hasPending = FALSE;
    BOOLEAN needArm = FALSE;

    if (!g_FenceEventInit) {
        return;
    }
    KeAcquireInStackQueuedSpinLock(&g_FenceWaiterLock, &lq);
    for (PLIST_ENTRY e = g_FenceWaiterList.Flink; e != &g_FenceWaiterList; e = e->Flink) {
        A740_FENCE_WAITER *w = CONTAINING_RECORD(e, A740_FENCE_WAITER, Link);
        if (WakeAll || HwIsFenceDone(w->TargetFence)) {
            KeSetEvent(&w->Event, IO_VIDEO_INCREMENT, FALSE);
        } else {
            hasPending = TRUE;
        }
    }
    KeReleaseInStackQueuedSpinLock(&lq);

    needArm = hasPending;
    if (!WakeAll && !needArm && g_HwReady && HwAcquireMemRef()) {
        if (g_HwReady && g_ActiveRings > 1u && HwAnyOtherRingPendingDirql()) {
            needArm = TRUE;
        }
        HwReleaseMemRef();
    }

    if (!WakeAll && g_HwReady && needArm) {
        HwArmFenceIrq();
        /* Close the narrow window where a waiter's fence retired right before HwArmFenceIrq()
         * cleared stale BIT(20): re-scan satisfied waiters once after arming BIT(20). */
        if (hasPending) {
            KeAcquireInStackQueuedSpinLock(&g_FenceWaiterLock, &lq);
            for (PLIST_ENTRY e = g_FenceWaiterList.Flink; e != &g_FenceWaiterList; e = e->Flink) {
                A740_FENCE_WAITER *w = CONTAINING_RECORD(e, A740_FENCE_WAITER, Link);
                if (HwIsFenceDone(w->TargetFence)) {
                    KeSetEvent(&w->Event, IO_VIDEO_INCREMENT, FALSE);
                }
            }
            KeReleaseInStackQueuedSpinLock(&lq);
        }
    }
}

VOID HwDpc(VOID)
{
    /* Wake ONLY satisfied waiters (eliminating thundering-herd WakeAll storms); if unsatisfied
     * waiters or another pending ring remain, HwWakeFenceWaiters re-arms BIT(20) once cleanly. */
    HwWakeFenceWaiters(FALSE);
    MsmNotifyConsumerProgress();
    HwAccountBusyCycles();
    /* v1.2.6.2 P0-2: if HwIsr timed out waking GX and masked GIC SPI 300, retry the wake from
     * PASSIVE_LEVEL and restore RBBM_INT_0 mask + GIC SPI only once GX is genuinely awake. */
    if (g_IfpcEnabled && g_HwReady && GpuIoAllowed() &&
        InterlockedCompareExchange(&g_SpiGpuHwDisabled, 0, 0) != 0) {
        HwPowerUpRestoreIrq();
        if (InterlockedCompareExchange(&g_SpiGpuHwDisabled, 0, 0) != 0) {
            LogPrint("hw: DPC IFPC restore deferred: GX still not awake (fence=%x pwr=%x)\n",
                     g_Gmu ? GmuDwR32(0x23B10u) : 0xFFFFFFFFu,
                     g_Gmu ? R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS) : 0xFFFFFFFFu);
        }
    }
}

ULONG HwIrqCount(VOID)
{
    return (ULONG)InterlockedCompareExchange(&g_IrqCount, 0, 0);
}

/* Mainline Linux a6xx_gpu_busy() equivalent: GMU_CX_GMU_POWER_COUNTER_XOCLK_0 (19.2 MHz) */
ULONGLONG HwReadGpuBusyCycles(VOID)
{
    ULONGLONG cycles = 0ULL;
    if (!GpuIoAllowed() || !HwAcquireMemRef()) {
        /* Powered down (D3/F1/F2) or not ready: return last cached counter, never touch GMU MMIO. */
        return (ULONGLONG)InterlockedCompareExchange64(&g_LastBusyCycles, 0, 0);
    }
    volatile UCHAR *gmu = g_Gmu;
    if (g_HwReady && gmu != NULL && GpuIoAllowed()) {
        /* v1.2.6.0: read ONLY the 32-bit XOCLK_0 LOW register (0x1F844) exactly like
         * PadA750Dcvs.inc. The old 64-bit hi/lo double-read at 0x1F845 reported busy=0%
         * while 2544 D3D11 Compute dispatches saturated the GPU; callers now use the
         * wrap-safe 32-bit delta helper A740DcvsBusyTicksDelta() (~223 s rollover). */
        ULONG lo = GmuDwR32Base(gmu, 0x1F844u);
        cycles = (ULONGLONG)lo;
        InterlockedExchange64(&g_LastBusyCycles, (LONGLONG)cycles);
    } else {
        cycles = (ULONGLONG)InterlockedCompareExchange64(&g_LastBusyCycles, 0, 0);
    }
    HwReleaseMemRef();
    return cycles;
}

static A740_PID_BUSY *HwFindOrAllocPidSlotLocked(ULONG Pid, LONGLONG NowQpc)
{
    A740_PID_BUSY *freeSlot = NULL;
    A740_PID_BUSY *lruSlot = &g_PidBusy[0];
    LONGLONG lruTs = 0x7FFFFFFFFFFFFFFFLL;

    if (Pid == 0u) return NULL;
    for (ULONG i = 0u; i < A740_PID_BUSY_SLOTS; i++) {
        if (g_PidBusy[i].Pid == Pid) {
            return &g_PidBusy[i];
        }
        if (g_PidBusy[i].Pid == 0u && freeSlot == NULL) {
            freeSlot = &g_PidBusy[i];
        }
        LONGLONG ts = (g_PidBusy[i].LastSubmitQpc > g_PidBusy[i].LastDrainQpc)
            ? g_PidBusy[i].LastSubmitQpc : g_PidBusy[i].LastDrainQpc;
        if (ts < lruTs) {
            lruTs = ts;
            lruSlot = &g_PidBusy[i];
        }
    }
    A740_PID_BUSY *s = (freeSlot != NULL) ? freeSlot : lruSlot;
    RtlZeroMemory(s, sizeof(*s));
    s->Pid = Pid;
    s->FirstSubmitQpc = NowQpc;
    s->LastSubmitQpc = NowQpc;
    return s;
}

static VOID HwAddPidBusyLocked(ULONG Pid, LONG AddUs, LONGLONG NowQpc)
{
    if (Pid == 0u || AddUs <= 0) return;
    A740_PID_BUSY *s = HwFindOrAllocPidSlotLocked(Pid, NowQpc);
    if (s == NULL) return;
    LONG v = s->PendingBusyUs + AddUs;
    if (v > A740_PID_MAX_DEBT_US) v = A740_PID_MAX_DEBT_US;
    s->PendingBusyUs = v;
}

/* Single-consumer hardware GMU busy-cycle attribution (exact total, per-PID fence split). */
static VOID HwAccountBusyCyclesLocked(LONGLONG NowQpc, LONGLONG Freq)
{
    ULONG curBusy = (ULONG)(HwReadGpuBusyCycles() & 0xFFFFFFFFULL);
    ULONGLONG dUs = 0ULL;

    if (curBusy == 0u) return;
    if (g_AcctLastBusy == 0ULL) {
        g_AcctLastBusy = (ULONGLONG)curBusy;
        g_AcctLastQpc = NowQpc;
        return;
    }
    ULONG dBusy32 = A740DcvsBusyTicksDelta((uint32_t)g_AcctLastBusy, curBusy);
    if (dBusy32 != 0u) {
        dUs = A740DcvsBusyTicksToUs(dBusy32);
        if (Freq > 0 && g_AcctLastQpc > 0 && NowQpc > g_AcctLastQpc) {
            ULONGLONG elapsedUs = ((ULONGLONG)(NowQpc - g_AcctLastQpc) * 1000000ULL) / (ULONGLONG)Freq;
            if (dUs > elapsedUs) dUs = elapsedUs;
        }
        if (dUs > 50000ULL) dUs = 50000ULL;
        g_AcctLastBusy = (ULONGLONG)curBusy;
        g_AcctLastQpc = NowQpc;
    }

    ULONG donePids[16];
    ULONGLONG doneWeights[16];
    ULONG doneCount = 0u;
    ULONGLONG doneTotalW = 0ULL;

    ULONG livePids[16];
    ULONGLONG liveWeights[16];
    ULONG liveCount = 0u;
    ULONGLONG liveTotalW = 0ULL;

    for (ULONG i = 0u; i < A740_FENCE_ACCT_SLOTS; i++) {
        A740_FENCE_ACCT *e = &g_FenceAcct[i];
        if (!e->Active) continue;
        BOOLEAN isDone = HwIsFenceDone(e->Fence);
        if (isDone) {
            e->Active = FALSE;
            ULONG idx = doneCount;
            for (ULONG j = 0u; j < doneCount; j++) {
                if (donePids[j] == e->Pid) { idx = j; break; }
            }
            if (idx == doneCount && doneCount < 16u) {
                donePids[doneCount] = e->Pid;
                doneWeights[doneCount] = 0ULL;
                doneCount++;
            }
            if (idx < doneCount) {
                doneWeights[idx] += (ULONGLONG)e->Weight;
                doneTotalW += (ULONGLONG)e->Weight;
            }
        } else {
            ULONG idx = liveCount;
            for (ULONG j = 0u; j < liveCount; j++) {
                if (livePids[j] == e->Pid) { idx = j; break; }
            }
            if (idx == liveCount && liveCount < 16u) {
                livePids[liveCount] = e->Pid;
                liveWeights[liveCount] = 0ULL;
                liveCount++;
            }
            if (idx < liveCount) {
                liveWeights[idx] += (ULONGLONG)e->Weight;
                liveTotalW += (ULONGLONG)e->Weight;
            }
        }
    }

    if (dUs == 0ULL) return;

    if (doneCount > 0u && doneTotalW > 0ULL) {
        ULONGLONG distributed = 0ULL;
        for (ULONG j = 0u; j < doneCount; j++) {
            ULONGLONG share = (j + 1u == doneCount)
                ? (dUs - distributed)
                : ((dUs * doneWeights[j]) / doneTotalW);
            distributed += share;
            HwAddPidBusyLocked(donePids[j], (LONG)share, NowQpc);
        }
    } else if (liveCount > 0u && liveTotalW > 0ULL) {
        ULONGLONG distributed = 0ULL;
        for (ULONG j = 0u; j < liveCount; j++) {
            ULONGLONG share = (j + 1u == liveCount)
                ? (dUs - distributed)
                : ((dUs * liveWeights[j]) / liveTotalW);
            distributed += share;
            HwAddPidBusyLocked(livePids[j], (LONG)share, NowQpc);
        }
    } else if (g_AcctLastSubmitPid != 0u) {
        HwAddPidBusyLocked(g_AcctLastSubmitPid, (LONG)dUs, NowQpc);
    }
}

VOID HwAccountBusyCycles(VOID)
{
    KIRQL irql;
    LARGE_INTEGER freq = { 0 }, now;
    if (!g_BusyAcctInit || !g_HwReady) return;
    now = KeQueryPerformanceCounter(&freq);
    KeAcquireSpinLock(&g_BusyAcctLock, &irql);
    HwAccountBusyCyclesLocked(now.QuadPart, freq.QuadPart);
    KeReleaseSpinLock(&g_BusyAcctLock, irql);
}

static VOID HwRecordFenceSubmit(ULONG Fence, ULONG Pid, ULONG TotalDwords)
{
    KIRQL irql;
    LARGE_INTEGER freq = { 0 }, now;
    if (!g_BusyAcctInit || Pid == 0u || Fence == 0u) return;
    now = KeQueryPerformanceCounter(&freq);
    KeAcquireSpinLock(&g_BusyAcctLock, &irql);
    HwAccountBusyCyclesLocked(now.QuadPart, freq.QuadPart);
    A740_FENCE_ACCT *e = &g_FenceAcct[g_FenceAcctIdx++ & (A740_FENCE_ACCT_SLOTS - 1u)];
    e->Fence = Fence;
    e->Pid = Pid;
    e->Weight = (TotalDwords >= 64u) ? (TotalDwords / 64u) : 1u;
    e->Active = TRUE;
    A740_PID_BUSY *s = HwFindOrAllocPidSlotLocked(Pid, now.QuadPart);
    if (s != NULL) {
        s->LastFence = Fence;
        s->LastSubmitQpc = now.QuadPart;
    }
    g_AcctLastSubmitPid = Pid;
    KeReleaseSpinLock(&g_BusyAcctLock, irql);
}

ULONG HwLastSubmittedFenceForPid(ULONG Pid)
{
    KIRQL irql;
    ULONG f = 0u;
    if (!g_BusyAcctInit || Pid == 0u) return HwLastSubmittedFence();
    KeAcquireSpinLock(&g_BusyAcctLock, &irql);
    for (ULONG i = 0u; i < A740_PID_BUSY_SLOTS; i++) {
        if (g_PidBusy[i].Pid == Pid) {
            f = g_PidBusy[i].LastFence;
            break;
        }
    }
    KeReleaseSpinLock(&g_BusyAcctLock, irql);
    return f;
}

ULONG HwTakePidBusyUs(ULONG Pid, BOOLEAN SweepOrphans, ULONG MaxUs)
{
    KIRQL irql;
    LARGE_INTEGER freq = { 0 }, now;
    ULONG take = 0u;
    if (!g_BusyAcctInit || !g_HwReady || MaxUs == 0u) return 0u;
    now = KeQueryPerformanceCounter(&freq);
    KeAcquireSpinLock(&g_BusyAcctLock, &irql);
    HwAccountBusyCyclesLocked(now.QuadPart, freq.QuadPart);
    if (Pid != 0u) {
        A740_PID_BUSY *s = HwFindOrAllocPidSlotLocked(Pid, now.QuadPart);
        if (s != NULL) {
            s->LastDrainQpc = now.QuadPart;
            if (s->PendingBusyUs > 0) {
                ULONG avail = (ULONG)s->PendingBusyUs;
                take = (avail > MaxUs) ? MaxUs : avail;
                s->PendingBusyUs -= (LONG)take;
            }
        }
    }
    /* Sweep orphan busy cycles from non-D3D11 processes (native Vulkan / OpenGL / D3D12)
     * that do not emit their own Node 0 telemetry pings so Task Manager's 3D graph still
     * reflects full hardware GPU utilization. */
    if (take < MaxUs && freq.QuadPart > 0) {
        LONGLONG staleD3dTicks = (freq.QuadPart * 800LL) / 1000LL;
        LONGLONG orphanAgeTicks = (Pid == 0u)
            ? 0LL
            : (SweepOrphans ? ((freq.QuadPart * 100LL) / 1000LL) : ((freq.QuadPart * 250LL) / 1000LL));
        for (ULONG i = 0u; i < A740_PID_BUSY_SLOTS && take < MaxUs; i++) {
            A740_PID_BUSY *o = &g_PidBusy[i];
            if (o->Pid == 0u || o->Pid == Pid || o->PendingBusyUs <= 0) continue;
            BOOLEAN isOrphan = FALSE;
            if (Pid == 0u) {
                isOrphan = TRUE;
            } else if (o->LastDrainQpc == 0LL) {
                /* Process has never emitted a D3D11 telemetry ping after >= 100-250 ms (native Vulkan / OpenGL / D3D12) */
                isOrphan = (BOOLEAN)((now.QuadPart - o->FirstSubmitQpc) >= orphanAgeTicks);
            } else if ((now.QuadPart - o->LastDrainQpc) >= staleD3dTicks) {
                /* Process previously drained, then exited or stopped pinging for >= 800 ms */
                isOrphan = TRUE;
            }
            if (isOrphan) {
                ULONG need = MaxUs - take;
                ULONG avail = (ULONG)o->PendingBusyUs;
                ULONG grab = (avail > need) ? need : avail;
                o->PendingBusyUs -= (LONG)grab;
                take += grab;
            }
        }
    }
    KeReleaseSpinLock(&g_BusyAcctLock, irql);
    return take;
}

VOID HwRefundPidBusyUs(ULONG Pid, ULONG UnspentUs)
{
    KIRQL irql;
    LARGE_INTEGER now;
    if (!g_BusyAcctInit || UnspentUs == 0u) return;
    now = KeQueryPerformanceCounter(NULL);
    KeAcquireSpinLock(&g_BusyAcctLock, &irql);
    ULONG targetPid = (Pid != 0u) ? Pid : g_AcctLastSubmitPid;
    HwAddPidBusyLocked(targetPid, (LONG)UnspentUs, now.QuadPart);
    KeReleaseSpinLock(&g_BusyAcctLock, irql);
}

VOID HwDebitPidBusyUs(ULONG Pid, ULONG OvershootUs)
{
    KIRQL irql;
    LARGE_INTEGER now;
    if (!g_BusyAcctInit || OvershootUs == 0u) return;
    if (OvershootUs > 60000u) OvershootUs = 60000u;
    now = KeQueryPerformanceCounter(NULL);
    KeAcquireSpinLock(&g_BusyAcctLock, &irql);
    ULONG targetPid = (Pid != 0u) ? Pid : g_AcctLastSubmitPid;
    A740_PID_BUSY *s = HwFindOrAllocPidSlotLocked(targetPid, now.QuadPart);
    if (s != NULL) {
        LONG v = s->PendingBusyUs - (LONG)OvershootUs;
        if (v < -30000) v = -30000;
        s->PendingBusyUs = v;
    }
    KeReleaseSpinLock(&g_BusyAcctLock, irql);
}

/* SM8550Perf owns the persisted profile. Only the DCVS thread updates the
 * governor state, so a callback can run at DISPATCH_LEVEL without taking locks. */
static volatile LONG g_GpuThermProfile;
static PCALLBACK_OBJECT g_GpuThermProfileObj;
static PVOID g_GpuThermProfileReg;

static VOID HwLogThermalProfile(ULONG profile)
{
    const A740_GPU_THERMAL_PROFILE *p = A740GpuThermalGetProfile(profile);
    LogPrint("hw: gpu thermal profile=%u (trip0=%dC trip1=%dC hyst=%dC maxCool0=%u)\n",
             (unsigned)profile, p->trip0_mc / 1000, p->trip1_mc / 1000,
             p->hyst_mc / 1000, p->trip0_max_cool);
}

static VOID NTAPI HwThermalProfileCallback(PVOID Context, PVOID Arg1, PVOID Arg2)
{
    ULONG_PTR packed = (ULONG_PTR)Arg1;
    ULONG profile = (ULONG)(packed & 0xffffu);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg2);
    if ((packed >> 16) != 0x5448u || profile > 2u) return;
    if (InterlockedExchange(&g_GpuThermProfile, (LONG)profile) != (LONG)profile) {
        if (g_DcvsStopInit) KeSetEvent(&g_DcvsWakeEvent, IO_NO_INCREMENT, FALSE);
        HwLogThermalProfile(profile);
    }
}

static ULONG HwReadThermalProfile(VOID)
{
    UNICODE_STRING path, name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    ULONG length, profile = 0;
    ULONG buffer[4]; /* KEY_VALUE_PARTIAL_INFORMATION + one DWORD */
    PKEY_VALUE_PARTIAL_INFORMATION value = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\SM8550Perf\\Parameters");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa))) return 0;
    RtlInitUnicodeString(&name, L"ThermalProfile");
    if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, buffer, sizeof(buffer), &length)) &&
        value->Type == REG_DWORD && value->DataLength == sizeof(profile)) {
        RtlCopyMemory(&profile, value->Data, sizeof(profile));
    }
    ZwClose(key);
    return profile <= 2u ? profile : 0u;
}

static VOID HwStartThermalProfileLocked(VOID)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    PCALLBACK_OBJECT req = NULL;
    if (g_GpuThermProfileObj || KeGetCurrentIrql() != PASSIVE_LEVEL) return;

    /* Seed before subscribing so the fallback cannot overwrite a live update.
     * The synchronous request closes the read-to-subscribe window. */
    ULONG profile = HwReadThermalProfile();
    InterlockedExchange(&g_GpuThermProfile, (LONG)profile);
    HwLogThermalProfile(profile);
    RtlInitUnicodeString(&name, L"\\Callback\\WinShengThermalProfile");
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    NTSTATUS st = ExCreateCallback(&g_GpuThermProfileObj, &oa, TRUE, TRUE);
    if (!NT_SUCCESS(st)) {
        LogPrint("hw: thermal callback creation failed st=0x%08x\n", st);
        return;
    }
    g_GpuThermProfileReg = ExRegisterCallback(g_GpuThermProfileObj, HwThermalProfileCallback, NULL);
    if (!g_GpuThermProfileReg) {
        LogPrint("hw: thermal callback registration failed\n");
        ObDereferenceObject(g_GpuThermProfileObj);
        g_GpuThermProfileObj = NULL;
        return;
    }
    RtlInitUnicodeString(&name, L"\\Callback\\WinShengThermalProfileReq");
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    st = ExCreateCallback(&req, &oa, TRUE, TRUE);
    if (NT_SUCCESS(st)) {
        ExNotifyCallback(req, (PVOID)(ULONG_PTR)0x54485251U, NULL);
        ObDereferenceObject(req);
    } else {
        LogPrint("hw: thermal resync creation failed st=0x%08x\n", st);
    }
}

static VOID HwStopThermalProfileLocked(VOID)
{
    if (g_GpuThermProfileReg) {
        ExUnregisterCallback(g_GpuThermProfileReg);
        g_GpuThermProfileReg = NULL;
    }
    if (g_GpuThermProfileObj) {
        ObDereferenceObject(g_GpuThermProfileObj);
        g_GpuThermProfileObj = NULL;
    }
}

BOOLEAN HwStart(VOID)
{
    BOOLEAN ok;
    if (g_HwReady) return TRUE;
    /* v1.2.4.0: read EnableRuntimeIfpc DWORD here (default 0 = OFF = exact v1.2.3.0). */
    g_RuntimeIfpcCfg = (HwReadEnableRuntimeIfpc() != 0u);
    LogPrint("hw: Runtime IFPC registry EnableRuntimeIfpc=%u (default 0/OFF)\n",
             g_RuntimeIfpcCfg ? 1u : 0u);
    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    ok = HwStartLocked();
    if (ok) HwStartThermalProfileLocked();
    KeReleaseMutex(&g_HwLock, FALSE);
    if (ok) {
        HwDcvsThreadStart();
        if (g_DcvsStopInit) KeSetEvent(&g_DcvsWakeEvent, IO_VIDEO_INCREMENT, FALSE);
    }
    return ok;
}

/* Step 1 non-fatal GPU/GMU probe: powers CX/GX, loads gmu_gen70900.bin, runs HFI 2.6.1
 * startup and logs status. Does NOT start CP/SQE/ZAP rings (deferred to Step 2). */
BOOLEAN HwProbeGmu(VOID)
{
    BOOLEAN ok = FALSE;
    /* v1.0.4.0 SAFETY GATE: KMDOD display-only mode must never power up CX/GX,
     * load GMU firmware, program SMMU CB1, or issue ZAP PAS SCM calls.
     * v1.0.5.0: explicit single-shot ProbeGmuOnce override consumes itself here. */
    if (g_SafeDisplayPassthrough && !g_ForceGmuProbeOnce) {
        LogPrintSync("hw: HwProbeGmu SKIPPED in KMDOD safe mode (no GPU MMIO)\n");
        return FALSE;
    }
    if (g_SafeDisplayPassthrough && g_ForceGmuProbeOnce) {
        LogPrintSync("hw: HwProbeGmu ONE-SHOT override active in safe KMDOD (single attempt)\n");
    }
    if (g_GmuReady) {
        LogPrintSync("hw: A750 probe CHIP=0x%08llx GMU=ready (cached)\n", A740_CHIP_ID);
        return TRUE;
    }
    LogPrintSync("hw: A750 probe begin CHIP=0x%08llx\n", A740_CHIP_ID);
    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    if (!g_GmuReady) {
        g_RuntimeIfpcCfg = (HwReadEnableRuntimeIfpc() != 0u);
        PUCHAR fwBuf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, 131072u, A740_POOL_TAG);
        if (fwBuf != NULL) {
            ok = BootPowerAndGmuLocked(fwBuf);
            ExFreePoolWithTag(fwBuf, A740_POOL_TAG);
        } else {
            LogPrintSync("hw: A750 probe fwBuf alloc failed\n");
        }
    } else {
        ok = TRUE;
    }
    KeReleaseMutex(&g_HwLock, FALSE);
    if (g_ForceGmuProbeOnce) {
        g_ForceGmuProbeOnce = FALSE; /* single-shot: never re-arm for this boot */
    }
    LogPrintSync("hw: A750 probe CHIP=0x%08llx GPU_ID=%llu GMU=%s\n",
                 A740_CHIP_ID, A740_GPU_ID, ok ? "ready" : "failed");
    return ok;
}

VOID HwHaltForCleanup(VOID)
{
    HwDcvsThreadStop();
    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    if (g_HwReady || g_Cb0Active) {
        BOOLEAN gxSafe = TRUE;
        BOOLEAN gxCb0Safe = FALSE;
        if (g_IfpcEnabled && g_Gmu != NULL && g_OobReleased && g_HwReady) {
            /* Runtime IFPC: wake GX (fence + GDSC/clock) before HaltCpLocked raw KGSL writes. */
            gxSafe = FALSE;
            HwKeepaliveRefUpdate(TRUE);
            DmbSy();
            for (ULONG t = 0u; t < 2000u; t++) {
                if (HwGmuGxIsOn()) { gxSafe = TRUE; break; }
                StallUs(1u);
            }
        } else if (g_IfpcEnabled && g_Gmu != NULL && (!g_OobHeld || !HwGmuGxIsOn())) {
            gxSafe = FALSE;
        }
        if (gxSafe) {
            HaltCpLocked();
        } else {
            LogPrint("hw: IFPC cleanup wake timeout -> skip GX HaltCpLocked (fence=%x pwr=%x)\n",
                     g_Gmu ? R32(g_Gmu, GMU_AO_AHB_FENCE_CTRL) : 0xFFFFFFFFu,
                     g_Gmu ? R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS) : 0xFFFFFFFFu);
        }
        gxCb0Safe = gxSafe;
        g_HwReady = FALSE;
        g_IfpcHoldActive = FALSE;
        g_IfpcIdleUs = 0ULL;
        if (g_IfpcEnabled && g_Gmu != NULL) {
            InterlockedExchange(&g_KeepaliveRef, 0);
            GmuDwW32(0x1F8C3u, 0u);
            DmbSy();
        }
        if (g_OobReleased) {
            if (g_Gmu != NULL && HwOobHoldGpuLocked()) {
                g_OobHeld = TRUE;
                gxCb0Safe = TRUE;
            } else {
                g_OobHeld = FALSE;
                gxCb0Safe = FALSE;
            }
            g_OobReleased = FALSE;
        }
        (void)DisableCb0Locked(gxCb0Safe);
    }
    KeReleaseMutex(&g_HwLock, FALSE);
}

VOID HwStop(VOID)
{
    HwDcvsThreadStop();
    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    HwStopThermalProfileLocked();
    HwStopLocked();
    KeReleaseMutex(&g_HwLock, FALSE);
}

BOOLEAN   HwReady(VOID)           { return g_HwReady; }
BOOLEAN   HwWedged(VOID)          { return g_HwWedged; }
ULONG     HwFaultCount(VOID)      { return g_FaultCount; }
ULONG     HwSuspendCount(VOID)    { return (ULONG)InterlockedCompareExchange(&g_SuspendCount, 0, 0); }
BOOLEAN   HwSplitPagetables(VOID) { return g_SplitPagetables; }
ULONGLONG HwKernVaBase(VOID)      { return g_KernVaBase; }
ULONGLONG HwUserVaEnd(VOID)       { return g_SplitPagetables ? A740_VA_USER_END_SPLIT : A740_VA_USER_END_LEGACY; }

VOID HwGetLastFaultInfo(A740_FAULT_INFO *Out)
{
    if (Out == NULL) return;
    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    *Out = g_LastFaultInfo;
    KeReleaseMutex(&g_HwLock, FALSE);
}

/* Mainline a6xx_gpu_state_get() / devcoredump equivalent: captures full RBBM/CP/IB/GMU/SMMU/UCHE
 * state + all 4 rings + surrounding 64 PM4 ring dwords and writes to C:\Users\Public\adreno750_crash.log */
static VOID HwWriteCrashFile(PCSTR Text, ULONG Len)
{
    HANDLE hFile = NULL;
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING path;
    IO_STATUS_BLOCK iosb;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Text == NULL || Len == 0u) return;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Users\\Public\\adreno750_crash.log");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&hFile, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_OPEN_IF,
                                FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH,
                                NULL, 0))) {
        (void)ZwWriteFile(hFile, NULL, NULL, NULL, &iosb, (PVOID)Text, Len, NULL, NULL);
        (void)ZwFlushBuffersFile(hFile, &iosb);
        ZwClose(hFile);
    }
}

static VOID HwDumpFaultStateLocked(PCSTR Reason, ULONG ErrStatus)
{
    /* SMMU CB0 / KGSL / GMU register dump requires D0/F0 with hardware ready. */
    if (g_Smmu == NULL || g_Kgsl == NULL || !GpuIoAllowed()) return;
    ULONG fsr = R32(g_Smmu, CB0_OFF + 0x58u);
    ULONGLONG faultAddr = ((ULONGLONG)R32(g_Smmu, CB0_OFF + 0x64u) << 32) | R32(g_Smmu, CB0_OFF + 0x60u);
    ULONG fsynr0 = R32(g_Smmu, CB0_OFF + 0x68u);
    ULONG fsynr1 = R32(g_Smmu, CB0_OFF + 0x6Cu);
    ULONGLONG hwTtbr0Raw = ((ULONGLONG)R32(g_Smmu, CB0_OFF + 0x24u) << 32) | R32(g_Smmu, CB0_OFF + 0x20u);
    ULONGLONG hwTtbr0Pa = hwTtbr0Raw & 0x0000FFFFFFFFFFFFULL;
    USHORT hwAsid = (USHORT)(hwTtbr0Raw >> 48);
    ULONG uchePf = KgslR32(REG_A7XX_UCHE_CLIENT_PF);
    ULONG rbbmSt = HwReadRbbmStatusSafe();
    ULONG rbbmSt1 = KgslR32(0x0211u);
    ULONG rbbmSt2 = KgslR32(0x0212u);
    ULONG rbbmSt3 = KgslR32(0x0213u);
    ULONG rbbmInt = KgslR32(0x0201u);
    ULONG rbbmMask = KgslR32(0x0038u);
    ULONG lastFault = g_LastRbbmFault;
    ULONG effErr = (ErrStatus != 0u) ? ErrStatus : g_PendingErrStatus;
    ULONG cpRptr = HwReadCpRptr(g_CurRing);
    ULONG cpWptr = KgslR32(0x0807u);
    ULONG cpInt = KgslR32(0x0823u);
    ULONG savedCpInt = (ULONG)InterlockedExchange(&g_LastTimeoutCpInt, 0);
    if (cpInt == 0u && savedCpInt != 0u) {
        cpInt = savedCpInt;
    }
    ULONG cpHwFault = KgslR32(0x0821u);
    ULONG cpProtSt = KgslR32(0x0824u);
    ULONG cpStat1 = KgslR32(0x0825u);
    ULONG cpCtxCntl = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_CNTL);
    ULONG cpCtxLvl = KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_LEVEL_STATUS);
    ULONGLONG ib1Base = ((ULONGLONG)KgslR32(0x0929u) << 32) | KgslR32(0x0928u);
    ULONG ib1Rem = KgslR32(0x092Au);
    ULONGLONG ib2Base = ((ULONGLONG)KgslR32(0x092Cu) << 32) | KgslR32(0x092Bu);
    ULONG ib2Rem = KgslR32(0x092Du);
    /* A740 BV pipe diagnostics (exact offsets from mainline a6xx.xml) */
    ULONG bvProtSt = KgslR32(0x0A61u);
    ULONG bvHwFault = KgslR32(0x0A64u);
    ULONG bvRptr = KgslR32(0x0A66u);
    ULONGLONG bvIb1Base = ((ULONGLONG)KgslR32(0x0A6Eu) << 32) | KgslR32(0x0A6Du);
    ULONG bvIb1Rem = KgslR32(0x0A70u);
    ULONGLONG bvIb2Base = ((ULONGLONG)KgslR32(0x0A72u) << 32) | KgslR32(0x0A71u);
    ULONG bvIb2Rem = KgslR32(0x0A74u);
    ULONG gmuFence = g_Gmu ? GmuDwR32(0x23B10u) : 0u;
    ULONG gmuPwrClk = g_Gmu ? R32(g_Gmu, GMU_GFX_PWR_CLK_STATUS) : 0u;
    ULONG gmuCxBusy = g_Gmu ? R32(g_Gmu, GMU_GPU_AO_CX_BUSY_STATUS) : 0u;
    const char *block = A740DecodeFaultBlock(fsynr1, uchePf);
    const char *type = (fsr & (1u << 1)) ? "TRANSLATION" :
                       (fsr & (1u << 3)) ? "PERMISSION"  :
                       (fsr & (1u << 4)) ? "EXTERNAL"    : "NONE";
    const char *dir  = (fsynr0 & (1u << 4)) ? "WRITE" : "READ";

    if (A740TranslationFault(effErr, fsr)) {
        InterlockedExchange(&g_TranslationFault, 1);
        MsmLogFaultVma(hwTtbr0Pa, faultAddr);
    }
    if (hwAsid != 0u && hwAsid < A740_ASID_TABLE_SIZE && hwTtbr0Pa &&
        g_Submitter[hwAsid].Ttbr0 == hwTtbr0Pa) {
        LogPrint("hw: fault address space asid=%u lastSubmitPid=%u lastSubmitFence=%u userVA=%u\n",
                 (ULONG)hwAsid, g_Submitter[hwAsid].Pid, g_Submitter[hwAsid].Fence,
                 (ULONG)(faultAddr >= A740_VA_USER_START && faultAddr < HwUserVaEnd()));
    }
    g_LastFaultInfo.Count = g_FaultCount;
    g_LastFaultInfo.Fsr = fsr;
    g_LastFaultInfo.Far = faultAddr;
    g_LastFaultInfo.Fsynr0 = fsynr0;
    g_LastFaultInfo.Fsynr1 = fsynr1;
    g_LastFaultInfo.UcheClientPf = uchePf;
    g_LastFaultInfo.RbbmStatus = rbbmSt;
    g_LastFaultInfo.CpRptr = cpRptr;
    g_LastFaultInfo.ActiveAsid = hwAsid ? hwAsid : g_ActiveAsid;
    g_LastFaultInfo.ActiveTtbr0 = hwTtbr0Pa ? hwTtbr0Pa : g_ActiveTtbr0Pa;
    RtlStringCbCopyA(g_LastFaultInfo.BlockName, sizeof(g_LastFaultInfo.BlockName), block);

    if (fsr != 0u) {
        W32(g_Smmu, CB0_OFF + 0x58u, fsr); /* W1C clear CB0_FSR */
    }
    LogPrint("hw: fault(%s) hwTtbr0=0x%llx hwAsid=%u errSt=0x%x lastRbbm=0x%x iova=0x%llx dir=%s type=%s source=%s fsr=0x%x fsynr0=0x%x fsynr1=0x%x uchePf=0x%x rbbm=0x%x rptr=0x%x\n",
             Reason, hwTtbr0Pa, (ULONG)hwAsid, effErr, lastFault, faultAddr, dir, type, block,
             fsr, fsynr0, fsynr1, uchePf, rbbmSt, cpRptr);

    /* Full mainline-style devcoredump written to C:\Users\Public\adreno750_crash.log */
    PCHAR dump = (PCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, 12288u, A740_POOL_TAG);
    if (dump != NULL) {
        SIZE_T pos = 0;
        CHAR *end = dump;
        SIZE_T rem = 12288u;
        ULONGLONG hwRbBase = ((ULONGLONG)KgslR32(0x0801u) << 32) | KgslR32(0x0800u);
        ULONG hwRing = g_CurRing;
        for (ULONG r = 0; r < g_ActiveRings; r++) {
            ULONGLONG rbase = g_KernVaBase + A740_OFF_RING + (ULONGLONG)r * A740_RING_STRIDE_BYTES;
            if (hwRbBase == rbase) {
                hwRing = r;
                break;
            }
        }
        ULONGLONG swSmmuReg = ((ULONGLONG)KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_HI) << 32) |
                              KgslR32(REG_A7XX_CP_CONTEXT_SWITCH_SMMU_INFO_LO);
        (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0,
            "=== Adreno 750 GPU Crash State (reason=%s, faults=%u, curRing=%u, nextRing=%u, hwRing=%u, pState=%ld, preempts=%ld, preemptFaults=%ld, errIrqs=%ld) ===\r\n"
            "RBBM: status=0x%08x st1=0x%08x st2=0x%08x st3=0x%08x int0=0x%08x mask0=0x%08x errSt=0x%08x lastRbbm=0x%08x\r\n"
            "CP:   rptr=0x%04x wptr=0x%04x cpInt=0x%08x hwFault=0x%08x protSt=0x%08x stat1=0x%08x ctxCntl=0x%08x ctxLvl=0x%08x smmuInfoReg=0x%016llx\r\n"
            "BV:   rptr=0x%04x hwFault=0x%08x protSt=0x%08x ib1=0x%016llx rem=0x%x | ib2=0x%016llx rem=0x%x\r\n"
            "IB:   ib1=0x%016llx rem=0x%x | ib2=0x%016llx rem=0x%x | gmuFence=0x%08x\r\n"
            "IFPC: fence=0x%08x pwrClk=0x%08x cxBusy=0x%08x ifpc=%u oobHeld=%u oobReleased=%u\r\n"
            "SMMU: hwTtbr0=0x%016llx hwAsid=%u swTtbr0=0x%016llx swAsid=%u fsr=0x%08x far=0x%016llx fsynr0=0x%08x fsynr1=0x%08x (%s %s %s) uchePf=0x%08x\r\n",
            Reason, g_FaultCount, g_CurRing, g_NextRing, hwRing, InterlockedCompareExchange(&g_PreemptState, 0, 0),
            g_PreemptCount, g_PreemptFaults, g_ErrIrqCount,
            rbbmSt, rbbmSt1, rbbmSt2, rbbmSt3, rbbmInt, rbbmMask, effErr, lastFault,
            cpRptr, cpWptr, cpInt, cpHwFault, cpProtSt, cpStat1, cpCtxCntl, cpCtxLvl, swSmmuReg,
            bvRptr, bvHwFault, bvProtSt, bvIb1Base, bvIb1Rem, bvIb2Base, bvIb2Rem,
            ib1Base, ib1Rem, ib2Base, ib2Rem, gmuFence,
            gmuFence, gmuPwrClk, gmuCxBusy, g_IfpcEnabled ? 1u : 0u, g_OobHeld ? 1u : 0u, g_OobReleased ? 1u : 0u,
            hwTtbr0Pa, (ULONG)hwAsid, g_ActiveTtbr0Pa, (ULONG)g_ActiveAsid,
            fsr, faultAddr, fsynr0, fsynr1, dir, type, block, uchePf);
        for (ULONG r = 0; r < g_ActiveRings; r++) {
            ULONG rd = g_MemptrsVa ? g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR] : 0u;
            ULONG bvDone = g_MemptrsVa ? g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BV] : 0u;
            ULONG rp = g_MemptrsVa ? g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_RPTR] : 0u;
            ULONG bvrp = g_MemptrsVa ? g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_BV_RPTR] : 0u;
            ULONGLONG memTt = g_MemptrsVa
                ? (((ULONGLONG)g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO + 1u] << 32) |
                   (ULONGLONG)g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_TTBR0_LO]) : 0ULL;
            A740_CP_SMMU_INFO *si = g_PreemptSmmuVa
                ? (A740_CP_SMMU_INFO *)((PUCHAR)g_PreemptSmmuVa + (SIZE_T)r * PAGE_SIZE) : NULL;
            ULONGLONG siTt = si ? si->ttbr0 : 0ULL;
            ULONG recErr = g_PreemptRecVa[r] ? g_PreemptRecVa[r]->err_no : 0u;
            ULONG recRp  = g_PreemptRecVa[r] ? g_PreemptRecVa[r]->rptr : 0u;
            ULONG recWp  = g_PreemptRecVa[r] ? g_PreemptRecVa[r]->wptr : 0u;
            (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0,
                "RING[%u]: rptr=0x%04x bvRptr=0x%04x wptr=0x%04x sub=%u done=%u bvDone=%u ttbr0=0x%llx asid=%u memTt=0x%llx sinfoTt=0x%llx rec[err=%u r=0x%x w=0x%x]\r\n",
                r, rp, bvrp, g_RingWptr[r], g_RingSubmittedFence[r], rd, bvDone, g_RingTtbr0Pa[r], (ULONG)g_RingAsid[r],
                memTt, siTt, recErr, recRp, recWp);
        }
        if (hwRing < A740_NR_RINGS && g_RingVa[hwRing] != NULL) {
            ULONG baseIdx = (cpRptr - 32u) & KGSL_RING_MASK;
            (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0, "RING[%u] PM4 around rptr=0x%04x:\r\n", hwRing, cpRptr);
            for (ULONG i = 0; i < 64u && rem > 64u; i += 4u) {
                ULONG idx = (baseIdx + i) & KGSL_RING_MASK;
                (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0,
                    "  [%04x] %08x %08x %08x %08x\r\n", idx,
                    g_RingVa[hwRing][idx],
                    g_RingVa[hwRing][(idx + 1u) & KGSL_RING_MASK],
                    g_RingVa[hwRing][(idx + 2u) & KGSL_RING_MASK],
                    g_RingVa[hwRing][(idx + 3u) & KGSL_RING_MASK]);
            }
        }
        if (ib1Base != 0ULL && KeGetCurrentIrql() == PASSIVE_LEVEL && hwRing < A740_NR_RINGS) {
            ULONG ibDw[16];
            ULONGLONG readTtbr0 = (hwTtbr0Pa != 0ULL) ? hwTtbr0Pa : g_RingTtbr0Pa[hwRing];
            ULONG got = MsmReadIovaDwords(readTtbr0, ib1Base, ibDw, 16u);
            if (got == 0u && readTtbr0 != g_RingTtbr0Pa[hwRing]) {
                got = MsmReadIovaDwords(g_RingTtbr0Pa[hwRing], ib1Base, ibDw, 16u);
            }
            if (got > 0u) {
                (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0, "IB1[0x%llx] first %u dwords:\r\n", ib1Base, got);
                for (ULONG i = 0; i < got && rem > 64u; i += 4u) {
                    (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0,
                        "  [+%02x] %08x %08x %08x %08x\r\n", i,
                        ibDw[i], (i + 1u < got) ? ibDw[i + 1u] : 0u,
                        (i + 2u < got) ? ibDw[i + 2u] : 0u, (i + 3u < got) ? ibDw[i + 3u] : 0u);
                }
            }
            /* Also dump IB1 around current execution offset (size - rem, including tail when rem==0) and IB2 if active */
            if (g_RingVa[hwRing] != NULL) {
                ULONG ib1Total = 0u;
                ULONG scanBase = (cpRptr - 32u) & KGSL_RING_MASK;
                for (ULONG i = 0u; i < 48u; i++) {
                    ULONG idx = (scanBase + i) & KGSL_RING_MASK;
                    if ((g_RingVa[hwRing][idx] & 0xFFFF0000u) == 0x70BF0000u) {
                        ULONGLONG cand = ((ULONGLONG)g_RingVa[hwRing][(idx + 2u) & KGSL_RING_MASK] << 32) |
                                         (ULONGLONG)g_RingVa[hwRing][(idx + 1u) & KGSL_RING_MASK];
                        if (cand == ib1Base) {
                            ib1Total = g_RingVa[hwRing][(idx + 3u) & KGSL_RING_MASK];
                        }
                    }
                }
                if (ib1Total >= ib1Rem && ib1Total > 0u) {
                    ULONG curOff = ib1Total - ib1Rem;
                    ULONG startDw = (ib1Rem == 0u)
                                    ? ((ib1Total > 16u) ? (ib1Total - 16u) : 0u)
                                    : ((curOff >= 8u) ? (curOff - 8u) : 0u);
                    ULONG gotCur = MsmReadIovaDwords(readTtbr0, ib1Base + (ULONGLONG)startDw * 4ULL, ibDw, 16u);
                    if (gotCur > 0u) {
                        (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0,
                            "IB1[0x%llx] around cur=0x%x (total=0x%x rem=0x%x):\r\n",
                            ib1Base, curOff, ib1Total, ib1Rem);
                        for (ULONG i = 0; i < gotCur && rem > 64u; i += 4u) {
                            (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0,
                                "  [+%03x] %08x %08x %08x %08x\r\n", startDw + i,
                                ibDw[i], (i + 1u < gotCur) ? ibDw[i + 1u] : 0u,
                                (i + 2u < gotCur) ? ibDw[i + 2u] : 0u, (i + 3u < gotCur) ? ibDw[i + 3u] : 0u);
                        }
                    }
                }
            }
            if (ib2Base != 0ULL) {
                ULONG ib2Dw[24];
                ULONG got2 = MsmReadIovaDwords(readTtbr0, ib2Base, ib2Dw, 24u);
                if (got2 > 0u) {
                    (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0, "IB2[0x%llx] first %u dwords:\r\n", ib2Base, got2);
                    for (ULONG i = 0; i < got2 && rem > 64u; i += 4u) {
                        (void)RtlStringCbPrintfExA(end, rem, &end, &rem, 0,
                            "  [+%02x] %08x %08x %08x %08x\r\n", i,
                            ib2Dw[i], (i + 1u < got2) ? ib2Dw[i + 1u] : 0u,
                            (i + 2u < got2) ? ib2Dw[i + 2u] : 0u, (i + 3u < got2) ? ib2Dw[i + 3u] : 0u);
                    }
                }
            }
        }
        pos = (SIZE_T)(end - dump);
        HwWriteCrashFile(dump, (ULONG)pos);
        ExFreePoolWithTag(dump, A740_POOL_TAG);
    }
}

/* Mainline Linux a6xx_gpu_keepalive_vote() + irq_poll_fence() (a6xx_gpu.c:1875, a6xx_gmu.xml):
 *   REG_A6XX_GMU_GMU_PWR_COL_KEEPALIVE = 0x1F8C3 (dword)
 *   REG_A6XX_GMU_AO_AHB_FENCE_CTRL     = 0x23B10 (dword)
 *   REG_A6XX_GMU_AHB_FENCE_STATUS      = 0x23B13 (dword) */
static BOOLEAN HwKeepaliveVote(BOOLEAN On)
{
    if (g_Gmu == NULL || !g_IfpcEnabled) {
        /* IFPC disabled: no KEEPALIVE/AHB_FENCE MMIO is needed, but never report "MMIO safe"
         * (TRUE) for an On vote while D3/F1/F2! Callers use TRUE to gate KGSL/GMU/SMMU reads. */
        return On ? GpuIoAllowed() : TRUE;
    }
    if (!On) {
        HwKeepaliveRefUpdate(FALSE);
        return TRUE;
    }
    if (!GpuIoAllowed()) {
        return FALSE;
    }
    HwKeepaliveRefUpdate(TRUE);
    for (ULONG t = 0; t < 2000u; t++) {
        if (HwGmuGxIsOn()) {
            return TRUE;
        }
        StallUs(1u);
    }
    HwKeepaliveRefUpdate(FALSE);
    return FALSE;
}

static BOOLEAN HwRecoverInternal(BOOLEAN TranslationOnly, ULONG Fence, ULONG TimeoutMs)
{
    BOOLEAN ok;
    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    /* Another waiter may already have reset the GPU. Never reset its fresh rings. */
    if ((TranslationOnly && (!g_TranslationFault || !g_HwReady)) ||
        (Fence && (!g_HwReady || HwIsFenceDone(Fence)))) {
        ok = g_HwReady;
        KeReleaseMutex(&g_HwLock, FALSE);
        return ok;
    }
    if (TranslationOnly) ++g_FaultCount;
    if (Fence) {
        g_HwWedged = TRUE;
        g_FaultCount++;
        if (g_HwReady && g_Kgsl != NULL && g_Smmu != NULL && HwKeepaliveVote(TRUE)) {
            ULONG cpIntSnap = KgslR32(0x0823u);
            InterlockedExchange(&g_LastTimeoutCpInt, (LONG)cpIntSnap);
            LogPrint("hw: WAIT_FENCE(%u) TIMEOUT (%ums)! done=%u rptr=%x wptr=%x status=%x int=%x cpint=%x sc5=%x sc6=%x sc7=%x ib1=%x:%x rem=%x fsr=%x far=%x:%x fenceCtrl=%x\n",
                     Fence, TimeoutMs, HwCompletedFence(),
                     HwReadCpRptr(g_CurRing), KgslR32(0x0807u), HwReadRbbmStatusSafe(), KgslR32(0x0201u),
                     cpIntSnap, KgslR32(0x0888u), KgslR32(0x0889u), KgslR32(0x088Au),
                     KgslR32(0x0929u), KgslR32(0x0928u), KgslR32(0x092Au),
                     R32(g_Smmu, CB0_OFF + 0x58u),
                     R32(g_Smmu, CB0_OFF + 0x64u), R32(g_Smmu, CB0_OFF + 0x60u),
                     g_Gmu ? GmuDwR32(0x23B10u) : 0u);
            (void)HwKeepaliveVote(FALSE);
        }
    }
    LogPrint("hw: attempting full GPU reset/recovery (mainline a6xx_recover)...\n");
    if (g_HwReady && HwKeepaliveVote(TRUE)) {
        ULONG errSnap = InterlockedExchange((volatile LONG *)&g_PendingErrStatus, 0);
        /* A second dump would overwrite the original fault with FSR=0x400. */
        if (!g_TranslationFault) HwDumpFaultStateLocked("recover", errSnap);
        (void)HwKeepaliveVote(FALSE);
    }
    /* Preserve user per-process TTBR0 page tables + g_DefaultAs across reset (mainline a6xx_recover) */
    HwStopLockedEx(TRUE);
    ok = HwStartLocked();
    if (ok) {
        /* HwStopLockedEx drains HwDcvsThread before teardown; restart it after recovery. */
        HwDcvsThreadStart();
        if (g_DcvsStopInit) KeSetEvent(&g_DcvsWakeEvent, IO_VIDEO_INCREMENT, FALSE);
    }
    KeReleaseMutex(&g_HwLock, FALSE);
    if (ok) {
        MsmRemapAllBos();
        HwWakeFenceWaiters(TRUE);
    }
    LogFlush();
    return ok;
}

BOOLEAN HwRecover(VOID)
{
    return HwRecoverInternal(FALSE, 0u, 0u);
}

VOID HwRecoverTranslationFault(VOID)
{
    if (g_TranslationFault && KeGetCurrentIrql() == PASSIVE_LEVEL)
        (void)HwRecoverInternal(TRUE, 0u, 0u);
}

ULONGLONG HwTimestamp(VOID)
{
    if (g_HwReady) {
        /* Callers include both DIRQL VSync ISRs (serialized by DxgkCbSynchronizeExecution)
         * and PASSIVE_LEVEL queries (ddi.c/msm.c, guarded by g_HwMemRundown). */
        BOOLEAN acquired = FALSE;
        if (KeGetCurrentIrql() <= DISPATCH_LEVEL) {
            acquired = HwAcquireMemRef();
            if (!acquired) {
                return (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
            }
        }
        volatile UCHAR *gmu = g_Gmu;
        /* Audit #2: gate GMU_ALWAYS_ON_CNT MMIO on D0 && F0; powered down returns QPC fallback. */
        if (GpuIoAllowed() && gmu != NULL) {
            ULONG hi0, lo, hi1;
            do {
                hi0 = R32(gmu, GMU_ALWAYS_ON_CNT_H);
                lo  = R32(gmu, GMU_ALWAYS_ON_CNT_L);
                hi1 = R32(gmu, GMU_ALWAYS_ON_CNT_H);
            } while (hi0 != hi1);
            if (acquired) HwReleaseMemRef();
            return ((ULONGLONG)hi0 << 32) | lo;
        }
        if (acquired) HwReleaseMemRef();
    }
    return (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart;
}

ULONG HwCompletedFence(VOID)
{
    ULONG result = 0u;
    if (!g_HwReady || !HwAcquireMemRef()) return 0u;
    volatile ULONG *memptrs = g_MemptrsVa;
    ULONG activeRings = g_ActiveRings;
    if (activeRings > A740_NR_RINGS) activeRings = A740_NR_RINGS;
    if (g_HwReady && memptrs != NULL) {
        DmbSy();
        result = HwCompletedFenceWithMemptrs(memptrs, activeRings);
    }
    HwReleaseMemRef();
    return result;
}

ULONG HwLastSubmittedFence(VOID)
{
    return (ULONG)InterlockedCompareExchange(&g_LastSubmittedFence, 0, 0);
}

/* Low two bits identify the physical FIFO, even with preemption disabled.
 * A ring reset invalidates outstanding FIFO ordering proofs. */
ULONG HwQueueTag(ULONG Prio)
{
    ULONG gen = (ULONG)InterlockedCompareExchange(&g_QueueGeneration, 0, 0);
    ULONG ring = g_ActiveRings > 1u ? A740SchedClampPrio(Prio) : 0u;
    return (gen << 2) | ring;
}

ULONG HwRingLastSubmittedFence(ULONG Ring)
{
    ULONG r = (g_ActiveRings > 1u) ? A740SchedClampPrio(Ring) : 0u;
    return (ULONG)InterlockedCompareExchange((volatile LONG *)&g_RingSubmittedFence[r], 0, 0);
}

ULONG HwRecoveryEpoch(VOID)
{
    return (ULONG)InterlockedCompareExchange(&g_QueueGeneration, 0, 0);
}

ULONG HwMaxRingSubmittedFence(VOID)
{
    ULONG active = g_ActiveRings;
    ULONG maxSub = (ULONG)InterlockedCompareExchange(&g_LastSubmittedFence, 0, 0);
    if (active > A740_NR_RINGS) active = A740_NR_RINGS;
    for (ULONG r = 0u; r < active; r++) {
        ULONG sub = (ULONG)InterlockedCompareExchange((volatile LONG *)&g_RingSubmittedFence[r], 0, 0);
        if (sub != 0u && (maxSub == 0u || (LONG)(sub - maxSub) > 0)) {
            maxSub = sub;
        }
    }
    return maxSub;
}

BOOLEAN HwIsFenceDonePublic(ULONG Fence)
{
    return HwIsFenceDone(Fence);
}

BOOLEAN HwWaitFenceEx(ULONG Fence, ULONG TimeoutMs, BOOLEAN WedgeOnTimeout)
{
    LARGE_INTEGER freq = { 0 }, t0, now;

    if (Fence == 0 || HwIsFenceDone(Fence)) return TRUE;
    if (TimeoutMs == 0u) {
        return HwIsFenceDone(Fence);
    }

    t0 = KeQueryPerformanceCounter(&freq);
    ULONGLONG limitTicks = (freq.QuadPart > 0) ? ((ULONGLONG)TimeoutMs * (ULONGLONG)freq.QuadPart) / 1000ULL : 0ULL;
    ULONGLONG extStepTicks = (freq.QuadPart > 0)
        ? ((ULONGLONG)A740_HANGCHECK_DEFAULT_PERIOD_MS * (ULONGLONG)freq.QuadPart) / 1000ULL
        : 0ULL;

    /* Fast-path adaptive micro-spin (up to 25 us): catches immediate sub-25 us GPU
     * completions without context-switch latency while cutting active CPU spin overhead
     * by ~4.8x on longer waits before handing off to the interrupt/event wait path. */
    if (freq.QuadPart > 0) {
        ULONGLONG spinLimit = ((ULONGLONG)freq.QuadPart * 25ULL) / 1000000ULL;
        if (limitTicks > 0ULL && spinLimit > limitTicks) {
            spinLimit = limitTicks;
        }
        while ((ULONGLONG)(KeQueryPerformanceCounter(NULL).QuadPart - t0.QuadPart) < spinLimit) {
            YieldProcessor();
            if (HwIsFenceDone(Fence)) {
                HwAccountBusyCycles();
                return TRUE;
            }
        }
    }

    /* Mainline Linux msm_gpu.c + a6xx_gpu.c (a6xx_progress): capture initial hardware progress
     * snapshot before blocking so long-running legitimate shaders (e.g. VolumeShaderBM) can
     * earn up to A740_HANGCHECK_PROGRESS_RETRIES (3 x 500 ms) extensions while truly frozen
     * or faulted GPUs trigger immediate HwRecover() with zero extra delay. */
    ULONG prevDoneFence = HwCompletedFence();
    ULONG prevRptr = 0u, prevIb1Rem = 0u;
    ULONGLONG prevIb1Base = 0ULL, prevBusyCycles = 0ULL;
    BOOLEAN hasProgSnap = FALSE;
    ULONG progRetries = 0u;
    if (WedgeOnTimeout && g_HwReady && g_Kgsl != NULL && HwKeepaliveVote(TRUE)) {
        prevRptr       = HwReadCpRptr(g_CurRing) & KGSL_RING_MASK;
        prevIb1Base    = ((ULONGLONG)KgslR32(0x0929u) << 32) | (ULONGLONG)KgslR32(0x0928u);
        prevIb1Rem     = KgslR32(0x092Au);
        prevBusyCycles = HwReadGpuBusyCycles();
        hasProgSnap    = TRUE;
        (void)HwKeepaliveVote(FALSE);
    }

    if (g_FenceEventInit && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        A740_FENCE_WAITER waiter;
        KLOCK_QUEUE_HANDLE lq;
        BOOLEAN done = FALSE;

        KeInitializeEvent(&waiter.Event, NotificationEvent, FALSE);
        waiter.TargetFence = Fence;

        KeAcquireInStackQueuedSpinLock(&g_FenceWaiterLock, &lq);
        InsertTailList(&g_FenceWaiterList, &waiter.Link);
        InterlockedIncrement(&g_FenceWaiters);
        if (HwIsFenceDone(Fence)) {
            RemoveEntryList(&waiter.Link);
            InterlockedDecrement(&g_FenceWaiters);
            done = TRUE;
        }
        KeReleaseInStackQueuedSpinLock(&lq);

        if (done) {
            return TRUE;
        }

        for (;;) {
            if (HwIsFenceDone(Fence)) {
                done = TRUE;
                break;
            }
            now = KeQueryPerformanceCounter(NULL);
            ULONGLONG elapsed = (ULONGLONG)(now.QuadPart - t0.QuadPart);
            if (limitTicks > 0ULL && elapsed >= limitTicks) {
                if (WedgeOnTimeout && hasProgSnap && extStepTicks > 0ULL &&
                    progRetries < A740_HANGCHECK_PROGRESS_RETRIES &&
                    g_HwReady && g_Kgsl != NULL && HwKeepaliveVote(TRUE)) {
                    ULONG curDone      = HwCompletedFence();
                    ULONG curRptr      = HwReadCpRptr(g_CurRing) & KGSL_RING_MASK;
                    ULONGLONG curIb1   = ((ULONGLONG)KgslR32(0x0929u) << 32) | (ULONGLONG)KgslR32(0x0928u);
                    ULONG curIb1Rem    = KgslR32(0x092Au);
                    ULONGLONG curBusy  = HwReadGpuBusyCycles();
                    ULONG rbbmStatus   = HwReadRbbmStatusSafe();
                    ULONG rbbmInt0     = KgslR32(0x0201u);
                    ULONG cpInt        = KgslR32(0x0823u);
                    (void)HwKeepaliveVote(FALSE);
                    rbbmInt0 |= A740HangcheckErrors(g_PendingErrStatus, g_TranslationFault);
                    if (A740HangcheckShouldExtend(prevDoneFence, curDone,
                                                  prevRptr, curRptr,
                                                  prevIb1Base, curIb1,
                                                  prevIb1Rem, curIb1Rem,
                                                  prevBusyCycles, curBusy,
                                                  rbbmStatus, rbbmInt0, cpInt,
                                                  progRetries)) {
                        progRetries++;
                        LogPrint("hw: WAIT_FENCE(%u) mainline progress retry %u/%u (done=%u->%u rptr=%x->%x status=%x busy+%llu)\n",
                                 Fence, progRetries, A740_HANGCHECK_PROGRESS_RETRIES,
                                 prevDoneFence, curDone, prevRptr, curRptr, rbbmStatus,
                                 (curBusy >= prevBusyCycles) ? (curBusy - prevBusyCycles) : 0ULL);
                        prevDoneFence  = curDone;
                        prevRptr       = curRptr;
                        prevIb1Base    = curIb1;
                        prevIb1Rem     = curIb1Rem;
                        prevBusyCycles = curBusy;
                        limitTicks     = elapsed + extStepTicks;
                        continue;
                    }
                }
                break;
            }
            /* Race-free on-demand one-shot IRQ arm sequence:
             * 1. Reset waiter event BEFORE arming BIT(20) so an ISR+DPC firing right after
             *    HwArmFenceIrq() leaves waiter.Event signaled.
             * 2. Arm BIT(20) at DIRQL (clears stale BIT(20), unmasks BIT(20)).
             * 3. Re-check HwIsFenceDone(Fence) BEFORE sleeping -> zero lost-wakeup window! */
            KeResetEvent(&waiter.Event);
            HwArmFenceIrq();
            HwKickStuckIdlePreempt();
            if (HwIsFenceDone(Fence)) {
                done = TRUE;
                break;
            }
            LARGE_INTEGER waitTo;
            waitTo.QuadPart = -20000LL; /* 2 ms fallback; one-shot IRQ+DPC wakes in <10 us */
            (void)KeWaitForSingleObject(&waiter.Event, Executive, KernelMode, FALSE, &waitTo);
        }

        KeAcquireInStackQueuedSpinLock(&g_FenceWaiterLock, &lq);
        RemoveEntryList(&waiter.Link);
        InterlockedDecrement(&g_FenceWaiters);
        KeReleaseInStackQueuedSpinLock(&lq);

        if (done || HwIsFenceDone(Fence)) {
            HwAccountBusyCycles();
            return TRUE;
        }
    } else {
        for (;;) {
            if (HwIsFenceDone(Fence)) {
                return TRUE;
            }
            now = KeQueryPerformanceCounter(NULL);
            if (limitTicks > 0ULL && (ULONGLONG)(now.QuadPart - t0.QuadPart) >= limitTicks) {
                break;
            }
            SleepMs(1u);
        }
    }
    if (HwIsFenceDone(Fence)) {
        return TRUE;
    }
    if (WedgeOnTimeout) {
        if (g_TranslationFault) {
            HwRecoverTranslationFault();
            return FALSE;
        }
        if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
            g_HwWedged = TRUE;
            return FALSE;
        }
        (void)HwRecoverInternal(FALSE, Fence, TimeoutMs);
    }
    return FALSE;
}

BOOLEAN HwWaitFence(ULONG Fence, ULONG TimeoutMs)
{
    return HwWaitFenceEx(Fence, TimeoutMs, TRUE);
}

/* SM8650 Adreno 750 (OPD2404 live.dts qcom,gpu-pwrlevels-0 speed-bin 4 + hw.c PERF_TBL15):
 *   - HFI PERF_TBL levels 1..12 -> 231, 310, 366, 422, 500, 578, 629, 680, 720, 770, 834, 903 MHz
 *   - BW idx 0..9 matches qcom,bus-table-ddr (=kBwKbps[] in HFI BW_TBL); g_Sm8650GpuBwLvl is the
 *     per-OPP qcom,bus-max from live.dts (v1.3.1.0): eliminates DDR bandwidth starvation on
 *     mid-tier OPPs (578-903 MHz all vote DDR bus-max idx 7/9 instead of conservative 5/6/7/8).
 *   - Event-driven instant DCVS burst (v1.3.1.0): app submit bursts directly to 903 MHz
 *     (thermal-capped), 120 ms top-OPP floor, idle drop 600 ms -> 231 MHz / bw=1.
 *   - Thermal: 8 gpuss-0..7 sensors (TSENS2 1..8), stock OPD2404 95 C trip / 5 C hyst / 105 C emergency.
 *   - v1.3.4.0 thermal-profile OPP ceiling (SM8550Perf ThermalProfile 0/1/2):
 *     Profile 0 quiet -> cap OPP 4 (500 MHz), wake burst OPP 2 (366 MHz);
 *     Profile 1 balanced -> cap OPP 8 (720 MHz), wake burst OPP 4 (500 MHz);
 *     Profile 2 performance -> uncapped OPP 11 (903 MHz), instant burst to max allowed.
 *     Effective cap = min(11 - g_GpuCoolState, profile cap); profile changes wake
 *     HwDcvsThread and are enforced immediately on the next tick. */

static const ULONG     g_Sm8650GpuOppLvl[A740_GPU_NUM_OPP_LEVELS] = { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u };
static const ULONG     g_Sm8650GpuBwLvl[A740_GPU_NUM_OPP_LEVELS]  = { 1u, 3u, 3u, 5u, 5u, 7u, 7u, 9u, 9u, 9u, 9u, 9u };
static const ULONGLONG g_Sm8650GpuOppHz[A740_GPU_NUM_OPP_LEVELS]  = {
    231000000ULL, 310000000ULL, 366000000ULL, 422000000ULL,
    500000000ULL, 578000000ULL, 629000000ULL, 680000000ULL,
    720000000ULL, 770000000ULL, 834000000ULL, 903000000ULL
};

static volatile LONG          g_DcvsOppIdx = (LONG)A740_GPU_TOP_OPP_IDX; /* fast_rate = 903 MHz */
static volatile LONG          g_GpuInactive = 0;
static ULONGLONG              g_DcvsLastBusy = 0;
static LONGLONG               g_DcvsLastQpc = 0;
static LONGLONG               g_DcvsLastBurstQpc = 0;
static volatile LONGLONG      g_LastSubmitQpc = 0;
static ULONGLONG              g_BoostMinHz = 0;
static LONGLONG               g_BoostEndQpc = 0;
static ULONG                  g_DcvsVotes = 0;
static ULONG                  g_IdleDrops = 0;
static ULONG                  g_GpuCoolState = 0; /* aggregated cooling state (0..11) */
static A740_GPU_THERMAL_STATE g_GpuThermState;

static VOID HwDcvsResetStateLocked(VOID)
{
    LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
    InterlockedExchange(&g_DcvsOppIdx, (LONG)A740_GPU_TOP_OPP_IDX);
    InterlockedExchange(&g_GpuInactive, 0);
    InterlockedExchange(&g_DcvsWakeBoostPending, 0);
    g_DcvsLastBusy = HwReadGpuBusyCycles();
    g_DcvsLastQpc = now.QuadPart;
    g_DcvsLastSubmits = (ULONG)InterlockedCompareExchange(&g_DcvsSubmitCount, 0, 0);
    g_DcvsLastLogQpc = 0;
    g_DcvsLastBurstQpc = 0;
    InterlockedExchange64(&g_LastSubmitQpc, now.QuadPart);
    g_BoostMinHz = 0;
    g_BoostEndQpc = 0;
    g_GpuCoolState = 0;
    A740GpuThermalReset(&g_GpuThermState);
}

static BOOLEAN HwDcvsSendVoteLocked(ULONG GpuLvl, ULONG BwLvl, ULONGLONG FreqHz, PCSTR Label)
{
    ULONG msg[3] = { 1u, GpuLvl, BwLvl }; /* plain BW index when AB voting is disabled (reference ShengGmuPerfVote) */
    ULONG seq = g_HfiSeq++;
    if (seq == 0u || seq > 0x0FFFu) { g_HfiSeq = 8u; seq = 8u; }
    if (HfiSendWait(g_HfiVa, seq, 30u, msg, 3u, Label)) {
        InterlockedExchange64(&g_CurrentFreqHz, (LONGLONG)FreqHz);
        return TRUE;
    }
    return FALSE;
}

static ULONG HwFreqToOppIdx(ULONGLONG DesiredHz, ULONG MaxAllowedOpp)
{
    ULONG idx = 0u;
    for (ULONG i = 0u; i < A740_GPU_NUM_OPP_LEVELS; i++) {
        idx = i;
        if (g_Sm8650GpuOppHz[i] >= DesiredHz) {
            break;
        }
    }
    if (idx > MaxAllowedOpp) {
        idx = MaxAllowedOpp;
    }
    return idx;
}

/* v1.2.6.0: (re)arm the GMU XOCLK_0 power counter if firmware/S0ix cleared it.
 * Mirrors PadA750Dcvs.inc read-back: mask 0x23B0E=0xFF000000, select_0 low byte
 * 0x20 (0x1F841), enable bit0 (0x1F840); preserves upper bits including bit4
 * (XO_4 countable 0x4 used by IFPC collapse tracking). */
static BOOLEAN HwEnsureBusyCounterLocked(VOID)
{
    if (!GpuIoAllowed() || g_Gmu == NULL) return FALSE;
    ULONG sel0 = GmuDwR32(0x1F841u);
    ULONG en   = GmuDwR32(0x1F840u);
    ULONG mask = GmuDwR32(0x23B0Eu);
    if (en == 0xFFFFFFFFu || sel0 == 0xFFFFFFFFu || mask == 0xFFFFFFFFu) return FALSE;
    if ((en & 1u) != 0u && (sel0 & 0xFFu) == 0x20u && mask == 0xFF000000u) return TRUE;
    GmuDwW32(0x23B0Eu, 0xFF000000u);
    GmuDwW32(0x1F841u, (sel0 & ~0xFFu) | 0x20u);
    GmuDwW32(0x1F840u, en | 1u);
    return TRUE;
}

/* v1.2.6.0: OPP transition audit log (every transition, rate-limited >=200 ms,
 * transitions into top 903 MHz always logged via A740DcvsShouldLogOpp). */
static VOID HwDcvsLogOppLocked(LPCSTR Tag, ULONG OldOpp, ULONG NewOpp,
                               ULONG BusyPct, ULONG SubmitDelta,
                               ULONGLONG ElapsedUs, LONG PeakMc)
{
    if (OldOpp == NewOpp) return;
    LARGE_INTEGER lf = { 0 }, ln = KeQueryPerformanceCounter(&lf);
    int allow = A740DcvsLogAllowed64(g_DcvsLastLogQpc, ln.QuadPart, lf.QuadPart,
                                     A740_DCVS_OPP_LOG_MIN_MS);
    if (!A740DcvsShouldLogOpp(OldOpp, NewOpp, allow)) return;
    g_DcvsLastLogQpc = ln.QuadPart;
    ULONGLONG oldMHz = (OldOpp < A740_GPU_NUM_OPP_LEVELS) ? (g_Sm8650GpuOppHz[OldOpp] / 1000000ULL) : 0ULL;
    ULONGLONG newMHz = (NewOpp < A740_GPU_NUM_OPP_LEVELS) ? (g_Sm8650GpuOppHz[NewOpp] / 1000000ULL) : 0ULL;
    LogPrint("hw: devfreq %s opp %lu(%lluMHz)->%lu(%lluMHz) busy=%lu%% sub=%lu/%llums Tgpu=%ldC cool=%lu votes=%lu\n",
             (Tag != NULL) ? Tag : "ondemand", OldOpp, oldMHz, NewOpp, newMHz,
             BusyPct, SubmitDelta, ElapsedUs / 1000ULL, PeakMc / 1000L,
             g_GpuCoolState, g_DcvsVotes);
}

/* OPD2404 live.dts thermal-zones gpuss-0..7 = <&tsens2 1..8> -> TSENS2 TM 0x0C22A000,
 * SN_STATUS 0xA0 + 4*id (0xA4..0xC0). Retry in-progress conversions up to 3 samples like
 * PadA750Dcvs.inc; aggregate hottest of all 8 sensors. */
static BOOLEAN HwUpdateGpuThermalLocked(PLONG OutPeakMc)
{
    LONG peak = 20000;
    BOOLEAN anyValid = FALSE;

    /* Audit #2: never touch TSENS2 MMIO while D3/F1/F2 or not ready; return cached peak. */
    if (g_Tsens2 == NULL || !GpuIoAllowed()) {
        if (OutPeakMc) *OutPeakMc = InterlockedCompareExchange(&g_LastPeakMc, 0, 0);
        return FALSE;
    }

    for (ULONG z = 0u; z < 8u; z++) {
        ULONG off = 0x00A0u + (z + 1u) * 4u;
        ULONG r = R32(g_Tsens2, off);
        for (ULONG attempt = 1u;
             (r == 0xFFFFFFFFu || (r & (1u << 21)) == 0u) && attempt < 3u;
             attempt++) {
            r = R32(g_Tsens2, off);
        }
        if (r != 0xFFFFFFFFu && (r & (1u << 21)) != 0u) {
            ULONG f = r & 0x0FFFu;
            LONG deci = (f & 0x800u) ? ((LONG)f - 0x1000) : (LONG)f;
            LONG cur = deci * 100;
            if (cur > -40000 && cur < 150000) {
                if (!anyValid || cur > peak) peak = cur;
                anyValid = TRUE;
            }
        }
    }

    if (!anyValid) {
        if (OutPeakMc) *OutPeakMc = 20000;
        return FALSE;
    }

    LARGE_INTEGER freq = { 0 }, now = KeQueryPerformanceCounter(&freq);
    uint64_t nowMs = (freq.QuadPart > 0)
        ? ((uint64_t)now.QuadPart * 1000ULL) / (uint64_t)freq.QuadPart
        : 0ULL;
    uint32_t cool = 0u;
    uint32_t profile = (uint32_t)InterlockedCompareExchange(&g_GpuThermProfile, 0, 0);
    int passive = A740GpuThermalStepProfile(&g_GpuThermState, (int32_t)peak, nowMs, profile, &cool);
    g_GpuCoolState = (ULONG)cool;
    InterlockedExchange(&g_LastPeakMc, peak);
    if (OutPeakMc) *OutPeakMc = peak;
    return passive ? TRUE : FALSE;
}

/* v1.3.1.0 event-driven instant DCVS burst (Wave 2A):
 * Lock-free submit hook — never acquires g_DcvsLock or blocks HwSubmitPrioEx on GMU HFI.
 * Any active app render/compute submit (ring != 0 or prio != 0) below the thermal-legal
 * ceiling wakes HwDcvsThread immediately and bursts straight to that OPP (903 MHz when
 * Cool==0), fixing the 120/144 Hz frame-interval vs 20 ms poll blind spot. Ring0
 * compositor/system submits only wake the worker from deep idle, never top-boost desktop. */
static VOID HwDcvsOnSubmitFast(ULONG Ring, ULONG Prio)
{
    /* v1.2.6.0: lock-free submit counter feeds submit-rate boost in HwDcvsTickLocked
     * (D3D11 Compute dispatches can read GMU busy=0% but still must hit 903 MHz). */
    InterlockedIncrement(&g_DcvsSubmitCount);
    LARGE_INTEGER freq = { 0 }, now = KeQueryPerformanceCounter(&freq);
    InterlockedExchange64(&g_LastSubmitQpc, now.QuadPart);
    if (!g_DcvsStopInit) {
        return;
    }
    LONG inactive = InterlockedCompareExchange(&g_GpuInactive, 0, 0);
    ULONG curOpp = (ULONG)InterlockedCompareExchange(&g_DcvsOppIdx, 0, 0);
    /* v1.3.4.0: ceiling combines thermal cool state with ThermalProfile 0/1/2 cap. */
    uint32_t profile = (uint32_t)InterlockedCompareExchange(&g_GpuThermProfile, 0, 0);
    ULONG maxAllowedOpp = A740DcvsEffectiveMaxOpp(g_GpuCoolState, profile);
    int appSubmit = A740DcvsIsAppSubmit(Ring, Prio);
    if (!A740DcvsShouldBurst(appSubmit, (int)inactive, curOpp, maxAllowedOpp)) {
        return;
    }
    if (InterlockedCompareExchange(&g_DcvsWakeBoostPending, 0, 0) == 0) {
        /* Rate-limit event signaling >= 4 ms so 120/144 Hz submits don't spam KeSetEvent
         * while the HFI vote is already in flight. */
        if (!A740DcvsBurstEventAllowed(g_DcvsLastBurstQpc, now.QuadPart, freq.QuadPart)) {
            return;
        }
        InterlockedExchange64(&g_DcvsLastBurstQpc, now.QuadPart);
        if (InterlockedExchange(&g_DcvsWakeBoostPending, 1) == 0) {
            KeSetEvent(&g_DcvsWakeEvent, IO_KEYBOARD_INCREMENT, FALSE);
        }
    }
}

/* Executes under g_DcvsLock on HwDcvsThread (decoupled from g_HwLock submit mutex!) */
static VOID HwDcvsApplyWakeBoostLocked(VOID)
{
    LARGE_INTEGER freq = { 0 }, now = KeQueryPerformanceCounter(&freq);
    if (!GpuIoAllowed() || g_HwWedged || g_HfiVa == NULL || g_Sched.active_fstate != 0u) {
        return;
    }
    uint32_t profile = (uint32_t)InterlockedCompareExchange(&g_GpuThermProfile, 0, 0);
    ULONG maxAllowedOpp = A740DcvsEffectiveMaxOpp(g_GpuCoolState, profile);
    LONG wasInactive = InterlockedExchange(&g_GpuInactive, 0);
    ULONG curOpp = (ULONG)InterlockedCompareExchange(&g_DcvsOppIdx, 0, 0);
    /* v1.3.4.0: wake/burst target is profile-capped AND thermal-capped:
     * Profile 0 -> 366 MHz (OPP 2), Profile 1 -> 500 MHz (OPP 4),
     * Profile 2 -> maxAllowedOpp (903 MHz at Cool==0). */
    ULONG targetIdx = A740DcvsBurstTargetOppForProfile(maxAllowedOpp, profile);
    g_BoostMinHz = g_Sm8650GpuOppHz[targetIdx];
    if (freq.QuadPart > 0) {
        g_BoostEndQpc = now.QuadPart + ((freq.QuadPart * (LONGLONG)A740_DCVS_WAKE_BOOST_MS) / 1000LL);
    }
    if (wasInactive || targetIdx > curOpp) {
        if (HwDcvsSendVoteLocked(g_Sm8650GpuOppLvl[targetIdx], g_Sm8650GpuBwLvl[targetIdx],
                                 g_Sm8650GpuOppHz[targetIdx],
                                 wasInactive ? "DCVS_WAKE" : "DCVS_BURST")) {
            InterlockedExchange(&g_DcvsOppIdx, (LONG)targetIdx);
            g_DcvsVotes++;
            HwDcvsLogOppLocked(wasInactive ? "wake" : "burst",
                               wasInactive ? 0u : curOpp, targetIdx, 0u, 0u, 0ULL,
                               InterlockedCompareExchange(&g_LastPeakMc, 0, 0));
        }
    }
    /* v1.3.1.0: do NOT reset g_DcvsLastQpc/g_DcvsLastBusy here; the next 20 ms ondemand
     * sample must continue measuring real busy ticks instead of slipping a poll window. */
}

/* Periodic mainline devfreq simple_ondemand (50 ms) + gpuss thermal (10 ms passive) + idle drop.
 * Guarded strictly by g_DcvsLock (mainline df->lock) — NEVER blocks g_HwLock ring submissions! */
static BOOLEAN HwDcvsTickLocked(VOID)
{
    LARGE_INTEGER freq = { 0 }, now;
    LONG peakMc = 20000;
    BOOLEAN passiveActive = FALSE;

    if (!GpuIoAllowed() || g_HwWedged || g_HfiVa == NULL || g_Gmu == NULL) {
        return FALSE;
    }

    /* v1.3.1.0: refresh thermal state first so the burst vote is capped by the freshest
     * Cool/Tgpu level; always consume pending boost even in F1/F2 so WaitMs never tight-spins. */
    BOOLEAN boostPending = (InterlockedExchange(&g_DcvsWakeBoostPending, 0) != 0);
    /* v1.2.6.0: self-heal GMU XOCLK_0 busy counter if firmware cleared enable/select
     * across S0ix F2/F0 or GMU recovery. */
    (void)HwEnsureBusyCounterLocked();

    passiveActive = HwUpdateGpuThermalLocked(&peakMc);
    if (g_Sched.active_fstate != 0u) {
        return passiveActive;
    }
    if (boostPending) {
        HwDcvsApplyWakeBoostLocked();
    }

    now = KeQueryPerformanceCounter(&freq);
    if (freq.QuadPart <= 0) {
        return passiveActive;
    }

    uint32_t profile = (uint32_t)InterlockedCompareExchange(&g_GpuThermProfile, 0, 0);
    ULONG maxAllowedOpp = A740DcvsEffectiveMaxOpp(g_GpuCoolState, profile);
    ULONG curOpp = (ULONG)InterlockedCompareExchange(&g_DcvsOppIdx, 0, 0);

    /* Inactive idle drop -> 231 MHz (gpu lvl 1) / bw=1 when GPU idle >= A740_INACTIVE_PERIOD_MS */
    if (InterlockedCompareExchange(&g_GpuInactive, 0, 0) == 0) {
        ULONG lastF = HwLastSubmittedFence();
        LONGLONG lastSubQpc = InterlockedCompareExchange64(&g_LastSubmitQpc, 0, 0);
        if (HwIsFenceDone(lastF) && lastSubQpc > 0 && now.QuadPart > lastSubQpc) {
            ULONGLONG idleUs = ((ULONGLONG)(now.QuadPart - lastSubQpc) * 1000000ULL) / (ULONGLONG)freq.QuadPart;
            if (idleUs >= ((ULONGLONG)A740_INACTIVE_PERIOD_MS * 1000ULL)) {
                if (HwDcvsSendVoteLocked(1u, 1u, 231000000ULL, "DCVS_IDLE")) {
                    /* v1.2.6.0: release any IFPC keepalive hold before deep idle so GMU can
                     * actually collapse GX; HwDcvsThread sleeps WAIT_INFINITE once inactive,
                     * so a stale hold token previously pinned GX awake forever at idle. */
                    HwIfpcHoldReleaseLocked();
                    HwDcvsLogOppLocked("idle", curOpp, 0u, 0u, 0u, 0ULL, peakMc);
                    InterlockedExchange(&g_GpuInactive, 1);
                    g_IdleDrops++;
                    if (g_IdleDrops <= 8u || (g_IdleDrops % 64u) == 0u) {
                        LogPrint("hw: GPU inactive (%llums) -> 231MHz bw=1 Tgpu=%dC cool=%u drops=%u\n",
                                 idleUs / 1000ULL, (int)(peakMc / 1000), g_GpuCoolState, g_IdleDrops);
                    }
                }
                return passiveActive;
            }
        }
    } else {
        HwIfpcHoldReleaseLocked();
        return passiveActive;
    }

    /* Immediate thermal ceiling enforcement even on 10 ms passive ticks */
    if (curOpp > maxAllowedOpp) {
        if (HwDcvsSendVoteLocked(g_Sm8650GpuOppLvl[maxAllowedOpp], g_Sm8650GpuBwLvl[maxAllowedOpp],
                                 g_Sm8650GpuOppHz[maxAllowedOpp], "DCVS_THERM")) {
            InterlockedExchange(&g_DcvsOppIdx, (LONG)maxAllowedOpp);
            curOpp = maxAllowedOpp;
            g_DcvsVotes++;
            LogPrint("hw: thermal throttle Tgpu=%dC cool=%u -> opp=%u (%lluMHz)\n",
                     (int)(peakMc / 1000), g_GpuCoolState, maxAllowedOpp,
                     g_Sm8650GpuOppHz[maxAllowedOpp] / 1000000ULL);
        }
    }

    /* Exact mainline msm_devfreq_profile.polling_ms = 50 ms */
    ULONG curBusy = (ULONG)(HwReadGpuBusyCycles() & 0xFFFFFFFFULL);
    if (g_DcvsLastQpc == 0 || now.QuadPart <= g_DcvsLastQpc) {
        g_DcvsLastQpc = now.QuadPart;
        g_DcvsLastBusy = (ULONGLONG)curBusy;
        g_DcvsLastSubmits = (ULONG)InterlockedCompareExchange(&g_DcvsSubmitCount, 0, 0);
        return passiveActive;
    }
    ULONGLONG elapsedUs = ((ULONGLONG)(now.QuadPart - g_DcvsLastQpc) * 1000000ULL) / (ULONGLONG)freq.QuadPart;
    if (elapsedUs < ((ULONGLONG)A740_DEVFREQ_POLL_MS * 1000ULL)) {
        return passiveActive;
    }
    /* v1.2.6.0: wrap-safe 32-bit GMU tick delta + lock-free submit-rate sample */
    uint32_t dBusyTicks = A740DcvsBusyTicksDelta((uint32_t)g_DcvsLastBusy, curBusy);
    g_DcvsLastQpc = now.QuadPart;
    g_DcvsLastBusy = (ULONGLONG)curBusy;
    ULONG curSubmits = (ULONG)InterlockedCompareExchange(&g_DcvsSubmitCount, 0, 0);
    ULONG submitDelta = curSubmits - g_DcvsLastSubmits;
    g_DcvsLastSubmits = curSubmits;
    BOOLEAN submitHeavy = (BOOLEAN)A740DcvsSubmitSustainedLoad(submitDelta, elapsedUs);

    ULONGLONG busyUs = A740DcvsBusyTicksToUs(dBusyTicks); /* 19.2 MHz XO clock -> us */
    if (busyUs > elapsedUs) busyUs = elapsedUs;

    /* v1.2.4.0 Runtime IFPC (PadA750Dcvs.inc): suppress GX collapse with a refcounted keepalive
     * hold while 3D/compute busy >= 35% or a submit arrived within the last 100 ms; release
     * after 200 ms sustained idle. Also sample GMU XOCLK_4 countable 0x4 collapse counter. */
    if (g_IfpcEnabled && g_HwReady && g_OobReleased) {
        BOOLEAN wantHold = (busyUs * 100ULL >= elapsedUs * 35ULL);
        if (!wantHold) {
            LONGLONG lastSub = InterlockedCompareExchange64(&g_LastSubmitQpc, 0, 0);
            if (lastSub > 0 && now.QuadPart > lastSub) {
                ULONGLONG subAgeUs = ((ULONGLONG)(now.QuadPart - lastSub) * 1000000ULL) /
                                     (ULONGLONG)freq.QuadPart;
                if (subAgeUs < 100000ULL) wantHold = TRUE;
            }
        }
        if (wantHold) {
            if (!g_IfpcHoldActive) {
                g_IfpcHoldActive = TRUE;
                g_IfpcIdleUs = 0ULL;
                HwKeepaliveRefUpdate(TRUE);
            } else {
                g_IfpcIdleUs = 0ULL;
            }
        } else if (g_IfpcHoldActive) {
            g_IfpcIdleUs += elapsedUs;
            if (g_IfpcIdleUs >= 200000ULL) {
                g_IfpcHoldActive = FALSE;
                g_IfpcIdleUs = 0ULL;
                HwKeepaliveRefUpdate(FALSE);
            }
        }
        if (g_Gmu != NULL) {
            ULONG curCnt = GmuDwR32(0x1F84Cu);
            ULONG delta = curCnt - g_IfpcLastCollapseCnt;
            g_IfpcLastCollapseCnt = curCnt;
            if (delta != 0u) {
                ULONG prev = g_IfpcCollapseCount;
                g_IfpcCollapseCount += delta;
                if (g_IfpcCollapseLogged < 8u ||
                    (prev / 128u) != (g_IfpcCollapseCount / 128u)) {
                    g_IfpcCollapseLogged++;
                    LogPrint("hw: IFPC GX collapse count=%u (+%u) hold=%u isrDefer=%ld fenceErrClr=%ld\n",
                             g_IfpcCollapseCount, delta, g_IfpcHoldActive ? 1u : 0u,
                             InterlockedCompareExchange(&g_IfpcIsrDeferred, 0, 0),
                             InterlockedCompareExchange(&g_IfpcFenceErrCleared, 0, 0));
                }
            }
        }
    }

    ULONGLONG curHz = g_Sm8650GpuOppHz[curOpp];
    ULONGLONG desiredHz;

    /* Exact mainline drivers/devfreq/governor_simpleondemand.c:57-83, plus v1.2.6.0
     * sustained submit-rate compute boost (D3D11 Compute can read GMU busy=0%). */
    if (submitHeavy || busyUs * 100ULL > elapsedUs * A740_DFSO_UPTHRESHOLD) {
        desiredHz = g_Sm8650GpuOppHz[A740_GPU_TOP_OPP_IDX];
    } else if (busyUs * 100ULL > elapsedUs * (A740_DFSO_UPTHRESHOLD - A740_DFSO_DOWNDIFFERENTIAL)) {
        desiredHz = curHz;
    } else {
        ULONGLONG b = (busyUs * curHz) / elapsedUs;
        desiredHz = (b * 100ULL) / (A740_DFSO_UPTHRESHOLD - (A740_DFSO_DOWNDIFFERENTIAL / 2ULL));
    }

    if (g_BoostMinHz > 0ULL) {
        if (now.QuadPart >= g_BoostEndQpc) {
            g_BoostMinHz = 0ULL;
        } else if (desiredHz < g_BoostMinHz) {
            desiredHz = g_BoostMinHz;
        }
    }

    ULONG targetIdx = HwFreqToOppIdx(desiredHz, maxAllowedOpp);
    static ULONG s_DcvsLowTicks = 0u;
    if (targetIdx < curOpp) {
        /* Down-scaling hysteresis (12 x 20ms = 240ms sustained low busy) prevents
         * single-frame CPU/GC/Present lulls from cliff-diving 680MHz/bw=9 -> 220MHz/bw=3! */
        if (++s_DcvsLowTicks < 12u) {
            targetIdx = curOpp;
        } else {
            s_DcvsLowTicks = 0u;
            if (curOpp > 0u && targetIdx < curOpp - 1u) {
                targetIdx = curOpp - 1u; /* smooth 1-OPP step-down */
            }
        }
    } else {
        s_DcvsLowTicks = 0u;
    }
    if (targetIdx != curOpp) {
        if (HwDcvsSendVoteLocked(g_Sm8650GpuOppLvl[targetIdx], g_Sm8650GpuBwLvl[targetIdx],
                                 g_Sm8650GpuOppHz[targetIdx], "DCVS_GOV")) {
            InterlockedExchange(&g_DcvsOppIdx, (LONG)targetIdx);
            g_DcvsVotes++;
            /* v1.2.6.0: log every OPP transition (rate-limited >=200 ms, 903 MHz always
             * captured) instead of only votes<=16 or %64==0 which hid 903 MHz boosts. */
            ULONGLONG busyPct = (busyUs * 100ULL) / elapsedUs;
            HwDcvsLogOppLocked(submitHeavy ? "submit" : "ondemand", curOpp, targetIdx,
                               (ULONG)busyPct, submitDelta, elapsedUs, peakMc);
        }
    }
    return passiveActive;
}

static KSTART_ROUTINE HwDcvsThread;
static VOID HwDcvsThread(PVOID Ctx)
{
    PVOID waits[2] = { &g_DcvsStopEvent, &g_DcvsWakeEvent };
    UNREFERENCED_PARAMETER(Ctx);
    /* v1.3.1.0: responsive event-driven DCVS worker wakes ahead of normal UI/worker threads. */
    KeSetPriorityThread(KeGetCurrentThread(), HIGH_PRIORITY);
    for (;;) {
        uint32_t waitMs = A740_DEVFREQ_POLL_MS;
        KeWaitForSingleObject(&g_DcvsLock, Executive, KernelMode, FALSE, NULL);
        (void)HwDcvsTickLocked();
        waitMs = A740DcvsComputeWaitMs(
            g_HwReady ? 1 : 0,
            g_HwWedged ? 1 : 0,
            g_Sched.active_fstate,
            (InterlockedCompareExchange(&g_GpuInactive, 0, 0) != 0) ? 1 : 0,
            g_GpuCoolState,
            (InterlockedCompareExchange(&g_DcvsWakeBoostPending, 0, 0) != 0) ? 1 : 0);
        KeReleaseMutex(&g_DcvsLock, FALSE);

        if (waitMs == 0u) {
            if (KeReadStateEvent(&g_DcvsStopEvent) != 0) {
                break;
            }
            continue;
        }
        LARGE_INTEGER delay;
        PLARGE_INTEGER pDelay = NULL;
        if (waitMs != A740_DCVS_WAIT_INFINITE) {
            delay.QuadPart = -((LONGLONG)waitMs * 10000LL);
            pDelay = &delay;
        }
        NTSTATUS wt = KeWaitForMultipleObjects(2, waits, WaitAny, Executive, KernelMode, FALSE, pDelay, NULL);
        if (wt == STATUS_WAIT_0) {
            break;
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID HwDcvsThreadStart(VOID)
{
    HANDLE hThread = NULL;
    PETHREAD thObj = NULL;
    if (!g_DcvsStopInit || g_DcvsThread != NULL) return;
    KeClearEvent(&g_DcvsStopEvent);
    if (NT_SUCCESS(PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, HwDcvsThread, NULL))) {
        if (NT_SUCCESS(ObReferenceObjectByHandle(hThread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&thObj, NULL))) {
            g_DcvsThread = thObj;
        }
        ZwClose(hThread);
    }
}

static VOID HwDcvsThreadStop(VOID)
{
    if (g_DcvsThread != NULL) {
        if (g_DcvsStopInit) {
            KeSetEvent(&g_DcvsStopEvent, IO_NO_INCREMENT, FALSE);
        }
        KeWaitForSingleObject(g_DcvsThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_DcvsThread);
        g_DcvsThread = NULL;
    }
}

/* Audit #2/#6: before F1/F2 or D3 power removal, mask RBBM_INT_0 at KGSL and disable GIC SPI 332. */
static VOID HwPowerDownMaskIrq(VOID)
{
    if (g_HwReady && g_Kgsl != NULL) {
        BOOLEAN keep = TRUE;
        if (g_IfpcEnabled) {
            if (g_Gmu != NULL) {
                /* Wake GX through GMU keepalive even though active_fstate/devD3 gate GpuIoAllowed,
                 * so RBBM_INT_0 is masked before the rails drop. */
                HwKeepaliveRefUpdate(TRUE);
                DmbSy();
                keep = FALSE;
                for (ULONG t = 0u; t < 2000u && g_Gmu != NULL; t++) {
                    if (HwGmuGxIsOn()) { keep = TRUE; break; }
                    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
                        KeStallExecutionProcessor(1u);
                    } else {
                        StallUs(1u);
                    }
                }
            } else {
                keep = FALSE;
            }
        }
        if (keep) {
            KgslW32(0x0038u, 0u);
            KgslW32(0x0037u, 0xFFFFFFFFu);
            DsbSy();
            (void)KgslR32(0x0201u);
        }
        if (g_IfpcEnabled && g_Gmu != NULL) {
            HwKeepaliveRefUpdate(FALSE);
        }
    }
    if (g_Gicd != NULL && A740_GIC_INTID_GPU < 1020u) {
        ULONG reg = (A740_GIC_INTID_GPU >> 5) * 4u;
        ULONG mask = 1u << (A740_GIC_INTID_GPU & 31u);
        W32(g_Gicd, 0x0180u + reg, mask); /* GICD_ICENABLER */
        HwGicWaitRwpDirql();
        W32(g_Gicd, 0x0280u + reg, mask); /* GICD_ICPENDR: drop any latched pending */
        HwGicWaitRwpDirql();
        InterlockedExchange(&g_SpiGpuHwDisabled, 1);
    }
    InterlockedExchange(&g_FenceIrqArmed, 0);
}

/* Audit #2/#6: after returning to F0/D0, restore RBBM_INT_0 mask and re-enable GIC SPI 332.
 * v1.2.6.2 P0-2: only re-enable SPI once GX was truly woken and RBBM mask/status cleared;
 * if the IFPC wake still times out, keep SPI 300 masked/pending-cleared so the level-triggered
 * interrupt cannot storm/lock out the GIC (HwIsr queued DPC recovery retries). */
static VOID HwPowerUpRestoreIrq(VOID)
{
    BOOLEAN keep = TRUE;
    if (g_HwReady && g_Kgsl != NULL && HwD0Owned()) {
        if (g_IfpcEnabled) keep = HwKeepaliveVote(TRUE);
        if (keep) {
            ULONG wantMask = (InterlockedCompareExchange(&g_FenceIrqArmed, 0, 0) != 0)
                             ? A740_RBBM_INT_ACTIVE_MASK : A740_RBBM_INT_BASE_MASK;
            DsbSy();
            (void)KgslR32(0x0201u);
            KgslW32(0x0037u, 0xFFFFFFFFu);
            KgslW32(0x0038u, wantMask);
            DsbSy();
            (void)KgslR32(0x0038u);
        }
        if (g_IfpcEnabled) (void)HwKeepaliveVote(FALSE);
    }
    if (!keep) {
        return;
    }
    if (g_Gicd != NULL && A740_GIC_INTID_GPU < 1020u &&
        InterlockedCompareExchange(&g_SpiGpuHwDisabled, 0, 0) != 0) {
        ULONG reg = (A740_GIC_INTID_GPU >> 5) * 4u;
        ULONG mask = 1u << (A740_GIC_INTID_GPU & 31u);
        W32(g_Gicd, 0x0280u + reg, mask); /* GICD_ICPENDR */
        HwGicWaitRwpDirql();
        W32(g_Gicd, 0x0100u + reg, mask); /* GICD_ISENABLER */
        (void)R32(g_Gicd, 0x0100u + reg);
        HwGicWaitRwpDirql();
        InterlockedExchange(&g_SpiGpuHwDisabled, 0);
    }
}

NTSTATUS HwSetPowerFState(UINT FState)
{
    uint32_t gpuLvl = 12u, bwLvl = 9u; /* SM8650 top OPP: gpu lvl 12 / bw 9 / 903 MHz; NEVER lvl 0 (OFF) */
    uint64_t freqHz = A740_MAX_FREQ_HZ;
    ULONG clamped = (FState > 2u) ? 2u : FState;
    BOOLEAN needResumeHw = (clamped == 0u);
    BOOLEAN transitioned = FALSE;
    BOOLEAN deviceD0;
    BOOLEAN voteFailedF2 = FALSE;
    ULONG resumedOpp = (ULONG)A740_GPU_TOP_OPP_IDX;

    /* Real 12-level SM8650 OPD2404 OPP table mapping (a740_sched.h hunk 2 lives in a740_sched.c
     * which is out of scope for this edit; keep the same spec mapping directly here):
     *   F0 = top OPP 903 MHz (gpu lvl 12, bw 9),
     *   F1 IFPC light idle = 422 MHz (gpu lvl 4, stock bw 5),
     *   F2 deep idle/collapse = 231 MHz (gpu lvl 1, bw 1). HFI level 0 is OFF and never voted. */
    if (clamped == 1u) {
        gpuLvl = 4u; bwLvl = 5u; freqHz = 422000000ULL;
    } else if (clamped >= 2u) {
        gpuLvl = 1u; bwLvl = 1u; freqHz = 231000000ULL;
    } else {
        gpuLvl = 12u; bwLvl = 9u; freqHz = A740_MAX_FREQ_HZ;
    }
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return STATUS_SUCCESS;
    }

    /* Strict lock hierarchy: g_HwLock -> g_DcvsLock (only F0 resume touches GX/IRQ under g_HwLock) */
    if (needResumeHw) {
        KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    }
    KeWaitForSingleObject(&g_DcvsLock, Executive, KernelMode, FALSE, NULL);
    if (clamped != 0u) {
        /* Entering F1/F2: drop DCVS IFPC load-suppression hold token before power gate. */
        HwIfpcHoldReleaseLocked();
    }
    deviceD0 = (InterlockedCompareExchange(&g_DeviceD3, 0, 0) == 0);
    if (clamped == 0u) {
        /* v1.3.4.0: F0 resume honours profile ceiling + thermal cap (min of both). */
        uint32_t profile = (uint32_t)InterlockedCompareExchange(&g_GpuThermProfile, 0, 0);
        ULONG maxAllowed = A740DcvsEffectiveMaxOpp(g_GpuCoolState, profile);
        ULONG curOpp = (ULONG)InterlockedCompareExchange(&g_DcvsOppIdx, 0, 0);
        /* v1.3.1.0: F1/F2 -> F0 resume jumps straight to max thermal-legal OPP (903 MHz at
         * Cool==0) so first frame after S0ix never wakes trapped at 231 MHz. */
        ULONG opp = A740DcvsF0ResumeOpp(curOpp, maxAllowed,
                                        (g_Sched.active_fstate != 0u) ? 1 : 0);
        resumedOpp = opp;
        gpuLvl = g_Sm8650GpuOppLvl[opp];
        bwLvl  = g_Sm8650GpuBwLvl[opp];
        freqHz = g_Sm8650GpuOppHz[opp];
    }
    if (g_HwReady && !g_HwWedged && g_HfiVa != NULL && deviceD0) {
        if (g_Sched.active_fstate != clamped) {
            if (HwDcvsSendVoteLocked(gpuLvl, bwLvl, freqHz, "DCVS_FSTATE")) {
                g_Sched.active_fstate = clamped;
                g_Sched.ifpc_transitions++;
                transitioned = TRUE;
                if (clamped == 2u) {
                    InterlockedIncrement(&g_SuspendCount);
                }
                if (clamped == 0u) {
                    LARGE_INTEGER freq = { 0 };
                    LONGLONG nowQpc = KeQueryPerformanceCounter(&freq).QuadPart;
                    InterlockedExchange(&g_GpuInactive, 0);
                    InterlockedExchange(&g_DcvsOppIdx, (LONG)resumedOpp);
                    g_BoostMinHz = g_Sm8650GpuOppHz[resumedOpp];
                    if (freq.QuadPart > 0) {
                        g_BoostEndQpc = nowQpc + ((freq.QuadPart * (LONGLONG)A740_DCVS_WAKE_BOOST_MS) / 1000LL);
                    }
                    g_DcvsLastQpc = nowQpc;
                    InterlockedExchange64(&g_LastSubmitQpc, nowQpc);
                    g_DcvsLastBusy = HwReadGpuBusyCycles();
                    g_DcvsLastSubmits = (ULONG)InterlockedCompareExchange(&g_DcvsSubmitCount, 0, 0);
                }
                InterlockedExchange(&g_CurrentFState, (LONG)clamped);
                if (g_Sched.ifpc_transitions <= 16u || (g_Sched.ifpc_transitions % 64u) == 0u) {
                    LogPrint("hw: PoFx F%u -> GMU DCVS(gpu=%u bw=%u freq=%lluMHz ifpc=%u count=%u)\n",
                             clamped, gpuLvl, bwLvl, freqHz / 1000000ULL,
                             g_IfpcEnabled ? 1u : 0u, g_Sched.ifpc_transitions);
                }
            } else if (clamped == 2u) {
                /* Vote failed but PoFx will complete F2 (GX collapse) anyway: latch F2 so all
                 * runtime paths stop touching GPU/SMMU MMIO while rails may be removed. */
                g_Sched.active_fstate = 2u;
                InterlockedIncrement(&g_SuspendCount);
                InterlockedExchange(&g_CurrentFState, 2);
                voteFailedF2 = TRUE;
                LogPrint("hw: PoFx F2 vote failed -> latched F2 MMIO guard\n");
            }
        }
    } else {
        InterlockedExchange(&g_CurrentFState, (LONG)clamped);
        InterlockedExchange64(&g_CurrentFreqHz, (LONGLONG)freqHz);
    }
    KeReleaseMutex(&g_DcvsLock, FALSE);
    if (clamped == 0u && g_DcvsStopInit) {
        KeSetEvent(&g_DcvsWakeEvent, IO_KEYBOARD_INCREMENT, FALSE);
    }

    /* Audit #2/#6: entering F1/F2, mask RBBM IRQ + disable GIC SPI 332 before OS power-gates GX/CX. */
    if (clamped != 0u && g_Sched.active_fstate == clamped) {
        HwPowerDownMaskIrq();
        if (voteFailedF2) {
            LogPrint("hw: F2 IRQ masked + SPI332 disabled (vote-fail guard)\n");
        }
    }

    /* On F0 resume, ensure GX AHB fence is open and restore RBBM mask + GIC SPI 332. */
    if (needResumeHw) {
        if (transitioned && g_HwReady && !g_HwWedged &&
            InterlockedCompareExchange(&g_DeviceD3, 0, 0) == 0 &&
            g_Sched.active_fstate == 0u) {
            (void)GxAxiGateOpen();
            HwPowerUpRestoreIrq();
        }
        KeReleaseMutex(&g_HwLock, FALSE);
    }
    return STATUS_SUCCESS;
}

/* Called from ddi.c on D3 exit/entry (declared there in final merge). Tracks explicit D0/D3
 * state: on D3 drains HwDcvsThread, masks RBBM IRQ and disables GIC SPI 332, and blocks all
 * GPU/SMMU MMIO via GpuIoAllowed()/SmmuIoAllowed(); on D0 restores IRQ routing + DCVS worker. */
VOID HwSetDevicePowerState(BOOLEAN IsD0)
{
    if (!IsD0) {
        InterlockedExchange(&g_DeviceD3, 1);
        HwDcvsThreadStop();
        g_IfpcHoldActive = FALSE;
        g_IfpcIdleUs = 0ULL;
        if (g_IfpcEnabled && g_Gmu != NULL) {
            InterlockedExchange(&g_KeepaliveRef, 0);
            GmuDwW32(0x1F8C3u, 0u);
            DmbSy();
        }
        HwPowerDownMaskIrq();
        InterlockedExchange(&g_CurrentFState, 2);
        LogPrint("hw: device power -> D3 (MMIO gated, RBBM IRQ masked, SPI332 disabled)\n");
    } else {
        InterlockedExchange(&g_DeviceD3, 0);
        if (g_DcvsStopInit) {
            HwDcvsThreadStart();
            KeSetEvent(&g_DcvsWakeEvent, IO_VIDEO_INCREMENT, FALSE);
        }
        if (GpuIoAllowed()) {
            HwPowerUpRestoreIrq();
        } else if (!g_HwReady) {
            /* HwStartLocked re-arms RBBM mask; OS/ddi re-enables SPI 332 on D0 reconnect. */
            InterlockedExchange(&g_SpiGpuHwDisabled, 0);
        }
        LogPrint("hw: device power -> D0\n");
    }
}

UINT HwCurrentFState(VOID)
{
    return (UINT)InterlockedCompareExchange(&g_CurrentFState, 0, 0);
}

ULONGLONG HwCurrentFreqHz(VOID)
{
    LONGLONG hz = InterlockedCompareExchange64(&g_CurrentFreqHz, 0, 0);
    return (hz > 0) ? (ULONGLONG)hz : A740_MAX_FREQ_HZ;
}

BOOLEAN HwIfpcEnabled(VOID)
{
    return g_IfpcEnabled;
}

typedef struct _A740_FLUSH_CTX {
    ULONG   Ring;
    ULONG   OldWptr;
    ULONG   NewWptr;
    ULONG   Seq;
    BOOLEAN HasSmmu;
} A740_FLUSH_CTX;

typedef struct _A740_IRQ_HEALTH_CTX {
    ULONG   Seq;
    BOOLEAN RestoredMask;
    BOOLEAN UnstuckIrq;
    ULONG   PrevMask;
    ULONG   StuckSt;
    ULONG   StuckMask;
    ULONG   StuckIrqs;
    ULONG   StuckIsrEntries;
    ULONG   StuckCpInt;
    ULONG   StuckRbbm;
    ULONG   StuckCurRing;
    ULONG   StuckPreemptCnt;
    ULONG   BeforeGicEn;
    ULONG   BeforeGicP;
    ULONG   BeforeGicA;
    ULONGLONG BeforeRouter;
} A740_IRQ_HEALTH_CTX;

/* v1.3.1.0 (B5-3): DIRQL-serialized RBBM_INT_0 health check moved out of
 * HwSubmitFlushSyncCb's per-submit hot path. Runs throttled at PASSIVE (<= 1x / 500 ms)
 * and enters DIRQL only for this short critical section via g_DxgkSync.
 * Under on-demand one-shot fence IRQs, BIT(20) is intentionally masked when g_FenceIrqArmed==0;
 * require TWO consecutive checks with unchanged g_IrqCount AND pending (st0 & mask)
 * before triggering HwHealGicSpiDirql() so a brand-new IRQ arriving right as we enter DIRQL
 * never causes a false-positive unstuck heal. */
static BOOLEAN HwIrqHealthCheckSyncCb(PVOID Context)
{
    A740_IRQ_HEALTH_CTX *hc = (A740_IRQ_HEALTH_CTX *)Context;
    BOOLEAN ifpcKeep = FALSE;
    if (!GpuIoAllowed() || g_HwWedged || g_Kgsl == NULL) {
        return TRUE;
    }
    /* v1.3.3.0 P0: all RBBM/GX MMIO below must be fenced-safe under Runtime IFPC.
     * HwKeepaliveEnter() is DIRQL-safe (direct refcount write + HwGmuGxIsOn poll);
     * if GX cannot wake within 2000 us, return without touching GX (hc stays zeroed). */
    if (g_IfpcEnabled) {
        if (!HwKeepaliveEnter(2000u)) return TRUE;
        ifpcKeep = TRUE;
    }
    ULONG mask = KgslR32(0x0038u);
    ULONG curIrqs = (ULONG)InterlockedCompareExchange(&g_IrqCount, 0, 0);
    LONG armed = InterlockedCompareExchange(&g_FenceIrqArmed, 0, 0);
    if ((mask & A740_RBBM_INT_CP_SW) == 0u) {
        ULONG restore = armed ? A740_RBBM_INT_ACTIVE_MASK : A740_RBBM_INT_BASE_MASK;
        KgslW32(0x0038u, mask | restore);
        DsbSy();
        hc->RestoredMask = TRUE;
        hc->PrevMask = mask;
        g_IrqStuckPendingStreak = 0u;
    } else if (curIrqs == g_LastCheckedIrqCount) {
        ULONG st0 = KgslR32(0x0201u);
        if ((st0 & mask & (A740_RBBM_INT_FENCE_BITS | A740_RBBM_INT_CP_SW)) != 0u) {
            if (++g_IrqStuckPendingStreak >= 2u) {
                g_IrqStuckPendingStreak = 0u;
                hc->UnstuckIrq = TRUE;
                hc->StuckSt = st0;
                hc->StuckMask = mask;
                hc->StuckIrqs = curIrqs;
                hc->StuckIsrEntries = (ULONG)InterlockedCompareExchange(&g_IsrEntries, 0, 0);
                hc->StuckCpInt = KgslR32(0x0823u);
                hc->StuckRbbm = HwReadRbbmStatusSafe();
                hc->StuckCurRing = g_CurRing;
                hc->StuckPreemptCnt = (ULONG)InterlockedCompareExchange(&g_PreemptCount, 0, 0);
                HwReadGicSpiState(A740_GIC_INTID_GPU, &hc->BeforeGicEn, &hc->BeforeGicP, &hc->BeforeGicA);
                HwReadGicSpiDetail(A740_GIC_INTID_GPU, NULL, NULL, NULL, NULL, &hc->BeforeRouter);
                /* Drop physical SPI 300 wire strictly LOW before self-healing GIC-600 Distributor */
                KgslW32(0x0038u, 0u);
                KgslW32(0x0037u, 0xFFFFFFFFu);
                DsbSy();
                (void)KgslR32(0x0201u);
                HwHealGicSpiDirql(A740_GIC_INTID_GPU);
                KgslW32(0x0038u, A740_RBBM_INT_BASE_MASK);
                DsbSy();
                (void)KgslR32(0x0038u);
                InterlockedExchange(&g_FenceIrqArmed, 0);
            }
        } else {
            g_IrqStuckPendingStreak = 0u;
        }
    } else {
        g_IrqStuckPendingStreak = 0u;
    }
    g_LastCheckedIrqCount = curIrqs;
    if (ifpcKeep) HwKeepaliveLeave();
    return TRUE;
}

static VOID HwMaybeIrqHealthCheckPassive(ULONG Seq)
{
    if (!g_HwReady || g_HwWedged || !GpuIoAllowed() || g_Kgsl == NULL ||
        KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    LARGE_INTEGER freq = { 0 }, now = KeQueryPerformanceCounter(&freq);
    if (freq.QuadPart <= 0) {
        return;
    }
    LONGLONG prev = InterlockedCompareExchange64(&g_LastIrqHealthQpc, 0, 0);
    if (prev > 0 && now.QuadPart > prev &&
        ((ULONGLONG)(now.QuadPart - prev) * 1000ULL) <
        ((ULONGLONG)freq.QuadPart * (ULONGLONG)A740_IRQ_HEALTH_INTERVAL_MS)) {
        return;
    }
    /* v1.3.3.0 P0 belt-and-suspenders: hold GX awake across the DIRQL sync callback
     * under Runtime IFPC. Vote BEFORE consuming the throttle slot so a failed wake
     * retries on the next submit instead of silently skipping the health check. */
    BOOLEAN healthKeep = FALSE;
    if (g_IfpcEnabled) {
        if (!HwKeepaliveVote(TRUE)) {
            return;
        }
        healthKeep = TRUE;
    }
    if (InterlockedCompareExchange64(&g_LastIrqHealthQpc, now.QuadPart, prev) != prev) {
        if (healthKeep) (void)HwKeepaliveVote(FALSE);
        return;
    }
    A740_IRQ_HEALTH_CTX hc;
    RtlZeroMemory(&hc, sizeof(hc));
    hc.Seq = Seq;
    if (g_DxgkSyncValid && g_DxgkSync.DxgkCbSynchronizeExecution != NULL) {
        BOOLEAN syncRet = FALSE;
        NTSTATUS sst = g_DxgkSync.DxgkCbSynchronizeExecution(
            g_DxgkSync.DeviceHandle, HwIrqHealthCheckSyncCb, &hc, 0u, &syncRet);
        if (!NT_SUCCESS(sst)) {
            (void)HwIrqHealthCheckSyncCb(&hc);
        }
    } else {
        (void)HwIrqHealthCheckSyncCb(&hc);
    }
    if (healthKeep) {
        (void)HwKeepaliveVote(FALSE);
    }
    if (hc.RestoredMask) {
        LogPrint("hw: restored RBBM_INT_0_MASK (was 0x%08x) at seq=%u\n", hc.PrevMask, hc.Seq);
    }
    if (hc.UnstuckIrq) {
        HwWakeFenceWaiters(FALSE);
        static ULONG s_UnstuckLogs = 0;
        if (++s_UnstuckLogs <= 16u || (s_UnstuckLogs % 64u) == 0u) {
            ULONG gEn = 0, gP = 0, gA = 0, mEn = 0, mP = 0, mA = 0;
            ULONG gCtlr = 0, gGrp = 0, gPrio = 0, gCfg = 0;
            ULONGLONG gRouter = 0ULL;
            HwReadGicSpiState(A740_GIC_INTID_GPU, &gEn, &gP, &gA);
            HwReadGicSpiState(A740_GIC_INTID_MDSS, &mEn, &mP, &mA);
            HwReadGicSpiDetail(A740_GIC_INTID_GPU, &gCtlr, &gGrp, &gPrio, &gCfg, &gRouter);
            LogPrint("hw: unstuck RBBM_INT_0 (st=0x%08x mask=0x%08x irqs=%u isr=%u arms=%ld heals=%ld gic300=%u/%u/%u->%u/%u/%u ctlr=0x%x grp=%u prio=0x%02x cfg=%u router=0x%llx->0x%llx gic83=%u/%u/%u cpInt=0x%x rbbm=0x%x curR=%u pre=%u cnt=%u) at seq=%u\n",
                     hc.StuckSt, hc.StuckMask, hc.StuckIrqs, hc.StuckIsrEntries,
                     InterlockedCompareExchange(&g_FenceIrqArmCount, 0, 0),
                     InterlockedCompareExchange(&g_GicGpuHealCount, 0, 0),
                     hc.BeforeGicEn, hc.BeforeGicP, hc.BeforeGicA,
                     gEn, gP, gA, gCtlr, gGrp, gPrio, gCfg, hc.BeforeRouter, gRouter,
                     mEn, mP, mA,
                     hc.StuckCpInt, hc.StuckRbbm, hc.StuckCurRing, hc.StuckPreemptCnt, s_UnstuckLogs, hc.Seq);
        }
    }
}

/* Exact mainline a6xx_flush() + a6xx_preempt_trigger() synchronized with HwIsr() at DIRQL.
 * v1.3.1.0 (B5-1/B5-2/B5-3): lean hot path — single-ring fast exit before any rptr/preempt
 * work, cached rptr reused for the idle check (no second 0x0807 MMIO read), and the periodic
 * RBBM_INT_0 health check moved to HwMaybeIrqHealthCheckPassive() outside DIRQL. */
static BOOLEAN HwSubmitFlushSyncCb(PVOID Context)
{
    A740_FLUSH_CTX *fc = (A740_FLUSH_CTX *)Context;
    ULONG r = fc->Ring;

    g_RingWptr[r] = fc->NewWptr;
    InterlockedExchange((volatile LONG *)&g_RingSubmittedFence[r], (LONG)fc->Seq);
    /* Match mainline a6xx_flush(): NEVER overwrite g_PreemptRecVa[r]->wptr here while a
     * preemption save into rec[r] may be in flight; HwPreemptTriggerDirql() updates
     * rec[next]->wptr strictly when programming the incoming ring! */
    DmbSy();

    if (g_ActiveRings <= 1u) {
        /* Fast-exit single-ring path: no rptr MMIO read, no preempt reconcile, just doorbell. */
        HwFencedWriteDirql(0x0807u, fc->NewWptr, 1u);
        return TRUE;
    }
    HwPreemptReconcileDirql();
    LONG pState = InterlockedCompareExchange(&g_PreemptState, 0, 0);
    if (pState == A740_PREEMPT_NONE && g_CurRing == r && HwPickNextRingDirql() == r) {
        /* B5-1: cache rptr once; idle iff CP already consumed through fc->OldWptr
         * (g_HwLock serializes submit, so CP_RB_WPTR == OldWptr before our write). */
        ULONG hwRptr = HwReadCpRptr(r) & KGSL_RING_MASK;
        if (hwRptr == (fc->OldWptr & KGSL_RING_MASK)) {
            /* Waking an idle ring at fc->OldWptr: arm progress guard so a higher-priority
             * submit arriving 1 us later cannot slam STOP=1 while BV/BR are at [OldWptr..OldWptr+1]
             * (CP_THREAD_CONTROL SYNC|BR) before CP_SET_PSEUDO_REG executes. */
            g_CurRingEntryRptr    = fc->OldWptr & KGSL_RING_MASK;
            g_CurRingEntryDone    = (g_MemptrsVa != NULL && r < A740_NR_RINGS)
                                    ? g_MemptrsVa[MEMPTRS_RING(r) + MEMPTRS_OFF_FENCE_BR] : 0u;
            g_CurRingEntryMinDw   = fc->HasSmmu ? A740_PREEMPT_MIN_DW_SMMU : A740_PREEMPT_MIN_DW_PLAIN;
            g_CurRingNeedProgress = TRUE;
        }
        HwFencedWriteDirql(0x0807u, fc->NewWptr, 1u);
        g_RingRestoreWptr[r] = FALSE;
    } else {
        /* Never push new user IB1 packets onto g_CurRing while STOP=1 is already armed
         * for another ring OR while a higher-priority ring is already runnable (keeping
         * g_CurRing's current YIELD terminal so BV cannot cross into the new submit). */
        g_RingRestoreWptr[r] = TRUE;
        HwPreemptTriggerDirql();
    }
    /* If another ring still has pending work (e.g. Ring 2 waiting behind active Ring 0),
     * arm one-shot BIT(20) CP_CACHE_FLUSH_TS at DIRQL so the active ring's completion
     * immediately triggers preemption to the waiting ring instead of starving! */
    if (HwAnyOtherRingPendingDirql()) {
        HwArmFenceIrqDirql();
    }
    return TRUE;
}

static BOOLEAN HwPreemptTriggerSyncCb(PVOID Context)
{
    (void)Context;
    HwPreemptTriggerDirql();
    return TRUE;
}

VOID HwTriggerPreempt(ULONG TargetRing)
{
    (void)TargetRing;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !g_HwReady || g_HwWedged || g_ActiveRings <= 1u) {
        return;
    }
    if (g_DxgkSyncValid && g_DxgkSync.DxgkCbSynchronizeExecution != NULL) {
        BOOLEAN syncRet = FALSE;
        (void)g_DxgkSync.DxgkCbSynchronizeExecution(
            g_DxgkSync.DeviceHandle, HwPreemptTriggerSyncCb, NULL, 0u, &syncRet);
    } else {
        HwPreemptTriggerDirql();
    }
}

NTSTATUS HwSubmitPrioEx(ULONG Prio, A740_AS *As, const ULONGLONG *IbIova, const ULONG *IbDwords,
                        const BOOLEAN *IbIsCtxRestore, ULONG Count, PULONG Fence, ULONG QueueTag,
                        A740_RING_WAIT *Space, A740_SUBMIT_TIMING *Timing)
{
    ULONG ring = (g_ActiveRings > 1u) ? A740SchedClampPrio(Prio) : 0u;
    uint32_t smmuPkt[A740_SMMU_SWITCH_MAX_DWORDS];
    uint32_t smmuDw = 0u;
    uint32_t pseudoPkt[24];
    uint32_t pseudoDw = 0u;
    A740_AS *targetAs = NULL;
    BOOLEAN sameCtx = FALSE;
    ULONG emitCount = 0u;
    ULONG need, wptr, seq, totalDwords = 0;
    ULONGLONG vaMemptrs = g_KernVaBase + A740_OFF_MEMPTRS;
    ULONGLONG vaFenceBr = vaMemptrs + (MEMPTRS_RING(ring) + MEMPTRS_OFF_FENCE_BR) * 4ULL;
    ULONGLONG vaFenceBv = vaMemptrs + (MEMPTRS_RING(ring) + MEMPTRS_OFF_FENCE_BV) * 4ULL;
    ULONGLONG vaTtbr0Mem = vaMemptrs + (MEMPTRS_RING(ring) + MEMPTRS_OFF_TTBR0_LO) * 4ULL;

    if (!g_HwReady || g_RingVa[ring] == NULL || g_Kgsl == NULL) return STATUS_DEVICE_NOT_READY;
    if (Count == 0 || Count > 512u) return STATUS_INVALID_PARAMETER;

    /* Auto-boost out of F1/F2 S0ix sleep back to active F0 OPP before executing 3D workload */
    if (InterlockedCompareExchange(&g_CurrentFState, 0, 0) != 0) {
        (void)HwSetPowerFState(0u);
    }
    HwDcvsOnSubmitFast(ring, Prio);

    ULONGLONG lockStart = Timing ? A740Time100ns() : 0;
    KeWaitForSingleObject(&g_HwLock, Executive, KernelMode, FALSE, NULL);
    if (Timing) Timing->HwLock += A740Time100ns() - lockStart;
    if (!g_HwReady || g_HwWedged || (QueueTag && QueueTag != HwQueueTag(Prio))) {
        KeReleaseMutex(&g_HwLock, FALSE);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }

    /* Capture any asynchronous RBBM error IRQ into adreno750_crash.log cleanly at PASSIVE_LEVEL */
    ULONG errSt = InterlockedExchange((volatile LONG *)&g_PendingErrStatus, 0);
    if (errSt != 0u && !g_TranslationFault) {
        if (HwKeepaliveVote(TRUE)) {
            HwDumpFaultStateLocked("rbbm_err_irq", errSt);
            (void)HwKeepaliveVote(FALSE);
        } else {
            InterlockedOr((volatile LONG *)&g_PendingErrStatus, (LONG)errSt);
        }
    }
    if (g_TranslationFault) {
        /* Caller drops the cross-ring lock before recovering. No fence is
         * allocated and no old command buffer is replayed after restart. */
        KeReleaseMutex(&g_HwLock, FALSE);
        return STATUS_DEVICE_HARDWARE_ERROR;
    }

    /* Mainline a7xx_submit() + a6xx_set_pagetable(): emit real CP_SMMU_TABLE_UPDATE (0x53)
     * whenever the submitting context uses a different TTBR0 / ASID / CtxSeqno on this ring,
     * OR on the first submit after/across a cross-ring preemption boundary so CB0_TTBR0 is
     * hardware-guaranteed to match targetAs before any user IB1 executes!
     * Also decide CTX_RESTORE_BUF skipping strictly under g_HwLock (matching Linux ring->cur_ctx_seqno)
     * so concurrent submits from two devices or a GPU recovery can NEVER skip CTX_RESTORE_BUF after
     * CP_RESET_CONTEXT_STATE(ALL) or hardware reset. */
    targetAs = (g_SplitPagetables && As != NULL && As->L1Pa != 0ULL) ? As : g_DefaultAs;
    ULONG curPreemptGen = (ULONG)InterlockedCompareExchange(&g_PreemptCount, 0, 0);
    BOOLEAN ringNeedsSmmu = (g_ActiveRings > 1u) &&
        (ring != g_CurRing ||
         InterlockedCompareExchange(&g_PreemptState, 0, 0) != A740_PREEMPT_NONE ||
         g_RingLastPreemptGen[ring] != curPreemptGen);
    if (g_SplitPagetables && targetAs != NULL &&
        (ringNeedsSmmu ||
         targetAs->L1Pa != g_RingTtbr0Pa[ring] ||
         targetAs->Asid != g_RingAsid[ring] ||
         targetAs->CtxSeqno != g_RingCtxSeqno[ring] ||
         (g_ActiveRings > 1u &&
          (ring != g_CurRing ||
           targetAs->L1Pa != g_ActiveTtbr0Pa ||
           targetAs->Asid != g_ActiveAsid ||
           InterlockedCompareExchange(&g_PreemptState, 0, 0) != A740_PREEMPT_NONE)))) {
        ULONG prevSeq = g_RingSubmittedFence[ring];
        smmuDw = A740EmitSmmuTableUpdate(smmuPkt, A740_SMMU_SWITCH_MAX_DWORDS,
                                         targetAs->L1Pa, targetAs->Asid, 0u,
                                         vaFenceBr, prevSeq,
                                         vaTtbr0Mem, targetAs->CtxSeqno);
    }
    sameCtx = (smmuDw == 0u && targetAs != NULL &&
               targetAs->CtxSeqno != 0u &&
               targetAs->CtxSeqno == g_RingCtxSeqno[ring]);
    for (ULONG i = 0u; i < Count; i++) {
        if (IbIsCtxRestore != NULL && IbIsCtxRestore[i] && sameCtx) {
            continue;
        }
        emitCount++;
    }
    if (emitCount == 0u) {
        ULONG doneF = g_RingSubmittedFence[ring];
        KeReleaseMutex(&g_HwLock, FALSE);
        *Fence = (doneF != 0u) ? doneF : HwCompletedFence();
        return STATUS_SUCCESS;
    }
    if (g_ActiveRings > 1u) {
        ULONGLONG recIova  = g_KernVaBase + A740_OFF_PREEMPT_REC_BASE + (ULONGLONG)ring * A740_PREEMPT_REC_STRIDE;
        ULONGLONG postIova = g_KernVaBase + A740_OFF_PREEMPT_POSTAMBLE;
        pseudoDw = A740EmitSetPseudoReg(pseudoPkt, 24u, recIova, postIova, g_PostambleLen);
    }

    need = 64u + smmuDw + pseudoDw + 4u * emitCount;
    if (need >= KGSL_RING_DWORDS) {
        KeReleaseMutex(&g_HwLock, FALSE);
        return STATUS_INVALID_PARAMETER;
    }

    wptr = g_RingWptr[ring];
    if (!HwKeepaliveVote(TRUE)) {
        LogPrint("hw: submit keepalive AHB fence timeout (ctrl=0x%x)\n",
                 (g_Gmu != NULL && GpuIoAllowed()) ? GmuDwR32(0x23B10u) : 0u);
        g_HwWedged = TRUE;
        KeReleaseMutex(&g_HwLock, FALSE);
        return STATUS_IO_TIMEOUT;
    }
    /* v1.3.3.0 P1: HwIsr may have masked GIC SPI 300 on an earlier IFPC wake timeout and
     * DPC retries can all run while GX was asleep. Now that the submit keepalive woke GX,
     * restore RBBM_INT_0 mask + GIC SPI 300 so fence IRQs cannot remain permanently masked. */
    if (g_IfpcEnabled && InterlockedCompareExchange(&g_SpiGpuHwDisabled, 0, 0) != 0) {
        HwPowerUpRestoreIrq();
    }
    ULONG rptr = (ring == g_CurRing)
               ? HwReadCpRptr(ring)
               : (g_MemptrsVa[MEMPTRS_RING(ring) + MEMPTRS_OFF_RPTR] & KGSL_RING_MASK);
    if (((rptr - wptr - 1u) & KGSL_RING_MASK) < need) {
        /* Nothing published yet. Sleep outside BOTH submit locks, then
         * recompute context, preemption state, WPTR and dependencies. */
        int pressure = A740RingFull(Space, A740Time100ns(), g_RingSubmittedFence[ring],
                                    rptr, HwQueueTag(Prio));
        if (pressure == A740_RING_STALLED) g_HwWedged = TRUE;
        (void)HwKeepaliveVote(FALSE);
        KeReleaseMutex(&g_HwLock, FALSE);
        return pressure == A740_RING_RETRY ? STATUS_RETRY : STATUS_IO_TIMEOUT;
    }

    seq = g_NextFence++;
    if (g_NextFence == 0) g_NextFence = 1;
    /* Publish tagged fence->ring mapping BEFORE stamping targetAs->LastSubmitFence so any
     * concurrent HwIsFenceDone() waiter resolves the exact ring without wrap aliasing. */
    InterlockedExchange64(&g_FenceRingTab[seq & A740_FENCE_RING_MASK],
                          (LONG64)(((ULONGLONG)seq << 32) | ring));
    if (targetAs != NULL) {
        targetAs->LastRingFence[ring] = seq;
        targetAs->LastSubmitFence = seq;
        if (targetAs->Asid < A740_ASID_TABLE_SIZE) {
            g_Submitter[targetAs->Asid].Ttbr0 = targetAs->L1Pa;
            g_Submitter[targetAs->Asid].Pid = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
            g_Submitter[targetAs->Asid].Fence = seq;
            InterlockedExchange(&g_AsidLastFence[targetAs->Asid], (LONG)seq);
        }
    }
    A740SchedOnSubmit(&g_Sched, ring, seq);
    volatile ULONG *rva = g_RingVa[ring];
    ULONG n = 0;
#define RW(v) do { rva[(wptr + n++) & KGSL_RING_MASK] = (ULONG)(v); } while (0)
    /* Exact mainline Linux a7xx_submit() (a6xx_gpu.c:499-633):
     * Never toggle CP_SET_PROTECTED_MODE (0x5F) per-submit in BOTH mode on A7xx!
     * HW APRIV (CP_APRIV_CNTL=0x6F / CP_BV_APRIV_CNTL=0x0F) keeps RB privileged and IB1/IB2 protected;
     * toggling 0x5F in BOTH mode raced BV against BR across IB1 boundaries and stalled CP (0x00800005). */
    RW(Pm4Type7(0x17u, 1u)); RW(A740_CP_THREAD_SYNC | A740_CP_THREAD_BR);
    if (smmuDw > 0u) {
        for (uint32_t k = 0u; k < smmuDw; k++) {
            RW(smmuPkt[k]);
        }
        g_RingTtbr0Pa[ring] = targetAs->L1Pa;
        g_RingAsid[ring] = targetAs->Asid;
        g_RingCtxSeqno[ring] = targetAs->CtxSeqno;
        if (ring == g_CurRing && InterlockedCompareExchange(&g_PreemptState, 0, 0) == A740_PREEMPT_NONE) {
            g_RingLastPreemptGen[ring] = curPreemptGen;
        }
        g_ActiveTtbr0Pa = targetAs->L1Pa;
        g_ActiveAsid = targetAs->Asid;
    } else if (targetAs != NULL) {
        g_RingCtxSeqno[ring] = targetAs->CtxSeqno;
    }
    if (pseudoDw > 0u) {
        for (uint32_t k = 0u; k < pseudoDw; k++) {
            RW(pseudoPkt[k]);
        }
    }
    /* Sync BR+BV before entering user IB1 so BV never races BR's CACHE_INVALIDATE/WFI/pseudoReg! */
    RW(Pm4Type7(0x17u, 1u)); RW(A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH);
    if (g_IfpcEnabled) {
        RW(Pm4Type7(0x65u, 1u)); RW(0x00000101u); /* CP_SET_MARKER: IFPC_DISABLE */
    }
    if (g_ActiveRings > 1u) {
        RW(Pm4Type7(0x65u, 1u)); RW(0x0000000Du); /* IB1LIST start */
    }
    for (ULONG i = 0; i < Count; i++) {
        if (IbIsCtxRestore != NULL && IbIsCtxRestore[i] && sameCtx) {
            continue;
        }
        RW(Pm4Type7(0x3Fu, 3u));
        RW((ULONG)IbIova[i]);
        RW((ULONG)(IbIova[i] >> 32));
        RW(IbDwords[i]);
        totalDwords += IbDwords[i];
    }
    if (g_ActiveRings > 1u) {
        /* CRITICAL: restore SYNC | BOTH BEFORE IB1LIST_END (0x0E)! If a user IB1
         * exited in BR-only thread mode, BV would skip 0x0E and stay trapped inside
         * IB1LIST_START (0x0D), causing SQE to ignore CP_CONTEXT_SWITCH_YIELD forever! */
        RW(Pm4Type7(0x17u, 1u)); RW(A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH);
        RW(Pm4Type7(0x65u, 1u)); RW(0x0000000Eu); /* IB1LIST end */
    }
    RW(Pm4Type7(0x17u, 1u)); RW(A740_CP_THREAD_BR);
    RW(Pm4Type4(0x0885u, 1u)); RW(seq);
    RW(Pm4Type7(0x46u, 1u)); RW(24u);         /* CCU_INVALIDATE_DEPTH */
    RW(Pm4Type7(0x46u, 1u)); RW(25u);         /* CCU_INVALIDATE_COLOR */
    RW(Pm4Type7(0x17u, 1u)); RW(A740_CP_THREAD_BV);
    RW(Pm4Type7(0x46u, 4u)); RW(0x08000031u);
    RW((ULONG)vaFenceBv); RW((ULONG)(vaFenceBv >> 32)); RW(seq);
    RW(Pm4Type7(0x17u, 1u)); RW(A740_CP_THREAD_BR);
    RW(Pm4Type7(0x14u, 4u)); RW(0u);
    RW((ULONG)vaFenceBv); RW((ULONG)(vaFenceBv >> 32)); RW(seq);
    RW(Pm4Type7(0x46u, 4u)); RW(0x88000031u);
    RW((ULONG)vaFenceBr); RW((ULONG)(vaFenceBr >> 32)); RW(seq);
    RW(Pm4Type7(0x17u, 1u)); RW(A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH);
    if (g_IfpcEnabled) {
        RW(Pm4Type7(0x65u, 1u)); RW(0x00000100u); /* IFPC_ENABLE */
    }
    if (g_ActiveRings > 1u) {
        /* CP_CONTEXT_SWITCH_YIELD MUST be the absolute last packet in the ring:
         * emitting CP_SET_MARKER(IFPC_ENABLE) after YIELD leaves SQE parked outside
         * the yield point (causing preempts=0 STOP=1 hangs & RBBM 0x800000 faults). */
        RW(Pm4Type7(A740_CP_CONTEXT_SWITCH_YIELD, 4u));
        RW(0u); RW(0u); RW(1u); RW(0u);
    }
#undef RW

    A740_FLUSH_CTX fc;
    RtlZeroMemory(&fc, sizeof(fc));
    fc.Ring = ring;
    fc.OldWptr = wptr;
    fc.NewWptr = (wptr + n) & KGSL_RING_MASK;
    fc.Seq = seq;
    fc.HasSmmu = (smmuDw > 0u);

    DmbSy();

    /* Read GX RBBM_INT_0_STATUS while the submit keepalive token is still held. */
    BOOLEAN doLog = (seq <= 8u || (seq % 4096u) == 0u);
    ULONG logIntSt = doLog ? KgslR32(0x0201u) : 0u;
    if (g_DxgkSyncValid && g_DxgkSync.DxgkCbSynchronizeExecution != NULL) {
        BOOLEAN syncRet = FALSE;
        NTSTATUS sst = g_DxgkSync.DxgkCbSynchronizeExecution(
            g_DxgkSync.DeviceHandle, HwSubmitFlushSyncCb, &fc, 0u, &syncRet);
        if (!NT_SUCCESS(sst)) {
            (void)HwSubmitFlushSyncCb(&fc);
        }
    } else {
        (void)HwSubmitFlushSyncCb(&fc);
    }
    (void)HwKeepaliveVote(FALSE);
    InterlockedExchange(&g_LastSubmittedFence, (LONG)seq);
    HwRecordFenceSubmit(seq, (ULONG)(ULONG_PTR)PsGetCurrentProcessId(), totalDwords);
    *Fence = seq;
    ULONG logIrqs = doLog ? HwIrqCount() : 0u;
    ULONGLONG logBusy = doLog ? HwReadGpuBusyCycles() : 0ULL;
    UINT logFState = doLog ? HwCurrentFState() : 0u;
    USHORT logAsid = (targetAs != NULL) ? targetAs->Asid : g_ActiveAsid;
    static ULONG s_SwitchLog = 0;
    BOOLEAN logSwitch = (smmuDw > 0u && ++s_SwitchLog <= 16u);
    ULONGLONG logTtbr0 = targetAs ? targetAs->L1Pa : 0ULL;
    KeReleaseMutex(&g_HwLock, FALSE);

    /* v1.3.1.0 (B5-3): throttled RBBM health check outside DIRQL (<= 1x / 500 ms). */
    HwMaybeIrqHealthCheckPassive(seq);
    if (logSwitch) {
        LogPrint("hw: CP_SMMU_TABLE_UPDATE emitted (asid=%u ttbr0=0x%llx dw=%u seq=%u)\n",
                 (ULONG)logAsid, logTtbr0, smmuDw, seq);
    }
    if (doLog) {
        ULONG gEn = 0, gP = 0, gA = 0;
        HwReadGicSpiState(A740_GIC_INTID_GPU, &gEn, &gP, &gA);
        LogPrint("hw: submit seq=%u ring=%u asid=%u hwIrqs=%u arms=%ld preempts=%ld stopFix=%ld bvDefer=%ld gicHeals=%ld gic300=%u/%u/%u intSt=0x%x busyCycles=%llu fstate=F%u\n",
                 seq, ring, (ULONG)logAsid, logIrqs,
                 InterlockedCompareExchange(&g_FenceIrqArmCount, 0, 0),
                 InterlockedCompareExchange(&g_PreemptCount, 0, 0),
                 InterlockedCompareExchange(&g_PreemptStopFixups, 0, 0),
                 InterlockedCompareExchange(&g_PreemptBvDeferCount, 0, 0),
                 InterlockedCompareExchange(&g_GicGpuHealCount, 0, 0),
                 gEn, gP, gA, logIntSt, logBusy, logFState);
    }
    return STATUS_SUCCESS;
}

NTSTATUS HwSubmitPrio(ULONG Prio, const ULONGLONG *IbIova, const ULONG *IbDwords, ULONG Count, PULONG Fence)
{
    A740_RING_WAIT space = {0};
    for (;;) {
        NTSTATUS st = HwSubmitPrioEx(Prio, g_DefaultAs, IbIova, IbDwords, NULL, Count, Fence, 0u, &space, NULL);
        if (st == STATUS_DEVICE_HARDWARE_ERROR) HwRecoverTranslationFault();
        if (st != STATUS_RETRY) return st;
        SleepMs(1u);
    }
}

NTSTATUS HwSubmit(const ULONGLONG *IbIova, const ULONG *IbDwords, ULONG Count, PULONG Fence)
{
    return HwSubmitPrio(2u, IbIova, IbDwords, Count, Fence);
}

/* Fine-grained per-AS VA & SMMU page-table operations (take ONLY As->Lock, never g_HwLock!) */
ULONGLONG HwAsVaAlloc(A740_AS *As, SIZE_T Size)
{
    ULONGLONG va;
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;
    if (target == NULL) return 0ULL;
    KeWaitForSingleObject(&target->Lock, Executive, KernelMode, FALSE, NULL);
    va = AsVaAllocLocked(target, Size);
    KeReleaseMutex(&target->Lock, FALSE);
    return va;
}

BOOLEAN HwAsVaReserve(A740_AS *As, ULONGLONG Va, SIZE_T Size)
{
    BOOLEAN ok;
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;
    if (target == NULL) return FALSE;
    KeWaitForSingleObject(&target->Lock, Executive, KernelMode, FALSE, NULL);
    ok = AsVaReserveLocked(target, Va, Size);
    KeReleaseMutex(&target->Lock, FALSE);
    return ok;
}

VOID HwAsVaFree(A740_AS *As, ULONGLONG Va, SIZE_T Size)
{
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;
    if (target == NULL) return;
    KeWaitForSingleObject(&target->Lock, Executive, KernelMode, FALSE, NULL);
    AsVaFreeLocked(target, Va, Size);
    KeReleaseMutex(&target->Lock, FALSE);
}

NTSTATUS HwAsMapMdl(A740_AS *As, ULONGLONG Va, PMDL Mdl, SIZE_T Size, BOOLEAN ReadOnly, BOOLEAN Coherent)
{
    BOOLEAN ok;
    ULONGLONG attr;
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;
    if (target == NULL || Mdl == NULL || Size == 0) return STATUS_INVALID_PARAMETER;
    if (Coherent) {
        attr = ReadOnly ? K_ATTR_GPU_RO_WB : K_ATTR_GPU_RW_WB;
    } else {
        attr = ReadOnly ? K_ATTR_GPU_RO : K_ATTR_GPU_RW;
    }
    KeWaitForSingleObject(&target->Lock, Executive, KernelMode, FALSE, NULL);
    ok = AsMapRangeLocked(target, Va, MmGetMdlPfnArray(Mdl), 0ULL, Size / PAGE_SIZE, attr);
    KeReleaseMutex(&target->Lock, FALSE);
    return ok ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

BOOLEAN HwPrrSupported(VOID)
{
    return (g_PrrPagePa != 0ULL) ? TRUE : FALSE;
}

BOOLEAN HwPrrHwActive(VOID)
{
    return g_PrrHwActive;
}

NTSTATUS HwAsMapMdlSubrangeNoFlush(A740_AS *As, ULONGLONG Va, PMDL Mdl, SIZE_T SrcOffsetBytes,
                                   SIZE_T Size, BOOLEAN ReadOnly, BOOLEAN Coherent, PBOOLEAN OutNeedFlush)
{
    BOOLEAN ok;
    ULONGLONG attr;
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;
    SIZE_T mdlBytes;
    const PFN_NUMBER *pfns;

    if (target == NULL || Mdl == NULL || Size == 0 ||
        (Va & (PAGE_SIZE - 1u)) != 0 || (SrcOffsetBytes & (PAGE_SIZE - 1u)) != 0 ||
        (Size & (PAGE_SIZE - 1u)) != 0) {
        return STATUS_INVALID_PARAMETER;
    }
    mdlBytes = MmGetMdlByteCount(Mdl);
    if (SrcOffsetBytes > mdlBytes || Size > mdlBytes - SrcOffsetBytes) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Va < A740_VA_USER_START || Va > HwUserVaEnd() || Size > HwUserVaEnd() - Va) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Coherent) {
        attr = ReadOnly ? K_ATTR_GPU_RO_WB : K_ATTR_GPU_RW_WB;
    } else {
        attr = ReadOnly ? K_ATTR_GPU_RO : K_ATTR_GPU_RW;
    }
    pfns = MmGetMdlPfnArray(Mdl);
    KeWaitForSingleObject(&target->Lock, Executive, KernelMode, FALSE, NULL);
    ok = AsMapRangeLockedEx(target, Va, pfns + (SrcOffsetBytes >> PAGE_SHIFT), 0ULL,
                            Size >> PAGE_SHIFT, attr, FALSE, OutNeedFlush);
    KeReleaseMutex(&target->Lock, FALSE);
    return ok ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

NTSTATUS HwAsMapMdlSubrange(A740_AS *As, ULONGLONG Va, PMDL Mdl, SIZE_T SrcOffsetBytes,
                            SIZE_T Size, BOOLEAN ReadOnly, BOOLEAN Coherent)
{
    BOOLEAN needFlush = FALSE;
    NTSTATUS st = HwAsMapMdlSubrangeNoFlush(As, Va, Mdl, SrcOffsetBytes, Size, ReadOnly, Coherent, &needFlush);
    if (NT_SUCCESS(st) && needFlush) {
        HwAsFlushTlb(As);
    }
    return st;
}

NTSTATUS HwAsMapNullNoFlush(A740_AS *As, ULONGLONG Va, SIZE_T Size, PBOOLEAN OutNeedFlush)
{
    BOOLEAN ok;
    ULONGLONG attr;
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;

    if (target == NULL || Size == 0 || g_PrrPagePa == 0ULL ||
        (Va & (PAGE_SIZE - 1u)) != 0 || (Size & (PAGE_SIZE - 1u)) != 0) {
        return STATUS_INVALID_PARAMETER;
    }
    if (Va < A740_VA_USER_START || Va > HwUserVaEnd() || Size > HwUserVaEnd() - Va) {
        return STATUS_INVALID_PARAMETER;
    }
    /* When hardware SMMU PRR is active (CB_ACTLR.PRR=1 & PRR_CFG=g_PrrPagePa), map RW so
     * GPU sparse writes silently drop without permission faults while reads return 0 and
     * .rck instructions report non-resident; if PRR HW were inactive, map RO to protect the zero page. */
    attr = g_PrrHwActive ? K_ATTR_GPU_RW_WB : K_ATTR_GPU_RO_WB;
    KeWaitForSingleObject(&target->Lock, Executive, KernelMode, FALSE, NULL);
    ok = AsMapRepeatPageLockedEx(target, Va, g_PrrPagePa, Size >> PAGE_SHIFT, attr, FALSE, OutNeedFlush);
    KeReleaseMutex(&target->Lock, FALSE);
    return ok ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

NTSTATUS HwAsMapNull(A740_AS *As, ULONGLONG Va, SIZE_T Size)
{
    BOOLEAN needFlush = FALSE;
    NTSTATUS st = HwAsMapNullNoFlush(As, Va, Size, &needFlush);
    if (NT_SUCCESS(st) && needFlush) {
        HwAsFlushTlb(As);
    }
    return st;
}

BOOLEAN HwAsUnmapNoFlush(A740_AS *As, ULONGLONG Va, SIZE_T Size)
{
    BOOLEAN unmapped = FALSE;
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;
    if (target == NULL || Va == 0ULL || Size == 0) return FALSE;
    KeWaitForSingleObject(&target->Lock, Executive, KernelMode, FALSE, NULL);
    unmapped = AsUnmapRangeLocked(target, Va, Size / PAGE_SIZE, FALSE);
    KeReleaseMutex(&target->Lock, FALSE);
    return unmapped;
}

VOID HwAsFlushTlb(A740_AS *As)
{
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;
    if (target == NULL) return;
    /* Power down (D3/F1/F2): skip SMMU CB TLBI MMIO; CB0 reprogram on resume invalidates TLB. */
    if (!SmmuIoAllowed()) return;
    Cb0TlbInvalidateAsid(target->Asid);
}

VOID HwAsUnmap(A740_AS *As, ULONGLONG Va, SIZE_T Size)
{
    A740_AS *target = (As != NULL) ? As : g_DefaultAs;
    if (target == NULL || Va == 0ULL || Size == 0) return;
    KeWaitForSingleObject(&target->Lock, Executive, KernelMode, FALSE, NULL);
    (void)AsUnmapRangeLocked(target, Va, Size / PAGE_SIZE, TRUE);
    KeReleaseMutex(&target->Lock, FALSE);
}

ULONGLONG VaAlloc(SIZE_T Size)                  { return HwAsVaAlloc(g_DefaultAs, Size); }
BOOLEAN   VaReserve(ULONGLONG Va, SIZE_T Size)  { return HwAsVaReserve(g_DefaultAs, Va, Size); }
VOID      VaFree(ULONGLONG Va, SIZE_T Size)     { HwAsVaFree(g_DefaultAs, Va, Size); }
NTSTATUS  MmuMap(ULONGLONG Va, PMDL Mdl, SIZE_T Size, BOOLEAN ReadOnly)
{
    return HwAsMapMdl(g_DefaultAs, Va, Mdl, Size, ReadOnly, TRUE);
}
VOID MmuUnmap(ULONGLONG Va, SIZE_T Size)        { HwAsUnmap(g_DefaultAs, Va, Size); }

/* Lock-free physical page allocators (called OUTSIDE g_BoLock and g_HwLock for fine-grained locking!) */
PMDL TgAllocPhysicalMdl(SIZE_T Size)
{
    PHYSICAL_ADDRESS lo, hi, skip;
    PMDL mdl;
    PPFN_NUMBER pfns;
    SIZE_T pages = Size / PAGE_SIZE;

    /* MUST pass LowAddress == 0 so ntoskrnl MiAllocatePagesForMdl takes its O(1) free/zero-list
     * pop path (~1-3 ms for 24 MiB) instead of linearly scanning/trimming the PFN database
     * (which caused 35-880 ms freezes per texture allocation when LowAddress == 4 GiB).
     * MDSS SMMU Stage-1 uses scattered 4KB pages, so <4 GiB no longer needs to be reserved. */
    lo.QuadPart = 0;
    hi.QuadPart = A740_SMMU_PA_LIMIT;
    skip.QuadPart = 0;
    mdl = MmAllocatePagesForMdlEx(lo, hi, skip, Size, MmCached, MM_ALLOCATE_FULLY_REQUIRED);
    if (mdl == NULL) return NULL;

    pfns = MmGetMdlPfnArray(mdl);
    for (SIZE_T i = 0; i < pages; i++) {
        if ((ULONGLONG)pfns[i] >= (1ULL << 24)) {
            MmFreePagesFromMdl(mdl);
            ExFreePool(mdl);
            return NULL;
        }
    }
    return mdl;
}

PMDL TgAllocScatteredWcMdl(SIZE_T Size)
{
    PHYSICAL_ADDRESS lo, hi, skip;
    PMDL mdl;
    PPFN_NUMBER pfns;
    SIZE_T pages = Size / PAGE_SIZE;

    if (Size == 0 || (Size & (PAGE_SIZE - 1u)) != 0 || Size > (64ULL * 1024ULL * 1024ULL)) {
        return NULL;
    }
    /* Allocate scattered 4KB MmWriteCombined pages anywhere in 36-bit RAM with LowAddress == 0
     * so ntoskrnl uses the fast page-list path (ZERO <4 GiB contiguous requirement under MDSS Stage-1). */
    lo.QuadPart = 0;
    hi.QuadPart = A740_SMMU_PA_LIMIT;
    skip.QuadPart = 0;
    mdl = MmAllocatePagesForMdlEx(lo, hi, skip, Size, MmWriteCombined, MM_ALLOCATE_FULLY_REQUIRED);
    if (mdl == NULL) return NULL;
    pfns = MmGetMdlPfnArray(mdl);
    for (SIZE_T i = 0; i < pages; i++) {
        if ((ULONGLONG)pfns[i] >= (1ULL << 24)) {
            MmFreePagesFromMdl(mdl);
            ExFreePool(mdl);
            return NULL;
        }
    }
    return mdl;
}

VOID TgFreePhysicalMdl(PMDL Mdl, PVOID KernelVa)
{
    if (Mdl == NULL) return;
    if (KernelVa != NULL) MmUnmapLockedPages(KernelVa, Mdl);
    MmFreePagesFromMdl(Mdl);
    ExFreePool(Mdl);
}

VOID TgContigPoolCleanup(VOID)
{
    /* No static contiguous pool needed when MDSS SMMU Stage-1 scatter IOVA is active (0 bytes overhead!) */
}

PMDL TgAllocContiguousMdl(SIZE_T Size, PVOID *KernelVa)
{
    PHYSICAL_ADDRESS lo, hi, bound;
    PVOID kva = NULL;
    PMDL mdl;
    PPFN_NUMBER pfns;

    if (Size == 0 || (Size & (PAGE_SIZE - 1u)) != 0 || Size > (64ULL * 1024ULL * 1024ULL)) {
        return NULL;
    }
    lo.QuadPart = 0x80000000LL;
    hi.QuadPart = 0xFFFFFFFFLL;
    bound.QuadPart = 0;
    kva = MmAllocateContiguousMemorySpecifyCache(Size, lo, hi, bound, MmWriteCombined);
    if (kva == NULL) return NULL;
    mdl = IoAllocateMdl(kva, (ULONG)Size, FALSE, FALSE, NULL);
    if (mdl == NULL) {
        MmFreeContiguousMemorySpecifyCache(kva, Size, MmWriteCombined);
        return NULL;
    }
    MmBuildMdlForNonPagedPool(mdl);
    pfns = MmGetMdlPfnArray(mdl);
    if (pfns == NULL || (((ULONGLONG)pfns[0] << PAGE_SHIFT) + Size) > 0x100000000ULL) {
        IoFreeMdl(mdl);
        MmFreeContiguousMemorySpecifyCache(kva, Size, MmWriteCombined);
        return NULL;
    }
    RtlZeroMemory(kva, Size);
    if (KernelVa != NULL) *KernelVa = kva;
    return mdl;
}

VOID TgFreeContiguousMdl(PMDL Mdl, PVOID KernelVa, SIZE_T Size)
{
    if (Mdl != NULL) IoFreeMdl(Mdl);
    if (KernelVa != NULL) {
        MmFreeContiguousMemorySpecifyCache(KernelVa, Size, MmWriteCombined);
    }
}

PMDL TgAllocPages(SIZE_T Size, ULONG Flags, PULONGLONG Iova, PVOID *KernelVa)
{
    PMDL mdl = TgAllocPhysicalMdl(Size);
    ULONGLONG va;
    if (mdl == NULL) return NULL;
    va = HwAsVaAlloc(g_DefaultAs, Size);
    if (va == 0ULL || !NT_SUCCESS(HwAsMapMdl(g_DefaultAs, va, mdl, Size, (Flags & MSM_BO_GPU_READONLY) != 0, TRUE))) {
        if (va != 0ULL) HwAsVaFree(g_DefaultAs, va, Size);
        TgFreePhysicalMdl(mdl, NULL);
        return NULL;
    }
    *Iova = va;
    *KernelVa = NULL;
    return mdl;
}

VOID TgFreePages(PMDL Mdl, PVOID KernelVa, SIZE_T Size, ULONGLONG Iova)
{
    if (Mdl == NULL) return;
    if (Iova != 0ULL) {
        HwAsUnmap(g_DefaultAs, Iova, Size);
        HwAsVaFree(g_DefaultAs, Iova, Size);
    }
    TgFreePhysicalMdl(Mdl, KernelVa);
}

PMDL TgAllocContiguousPages(SIZE_T Size, ULONG Flags, PULONGLONG Iova, PVOID *KernelVa)
{
    PVOID kva = NULL;
    PMDL mdl = TgAllocContiguousMdl(Size, &kva);
    ULONGLONG va;
    if (mdl == NULL) return NULL;
    va = HwAsVaAlloc(g_DefaultAs, Size);
    if (va == 0ULL || !NT_SUCCESS(HwAsMapMdl(g_DefaultAs, va, mdl, Size, (Flags & MSM_BO_GPU_READONLY) != 0, FALSE))) {
        if (va != 0ULL) HwAsVaFree(g_DefaultAs, va, Size);
        TgFreeContiguousMdl(mdl, kva, Size);
        return NULL;
    }
    *Iova = va;
    *KernelVa = kva;
    return mdl;
}

VOID TgFreeContiguousPages(PMDL Mdl, PVOID KernelVa, SIZE_T Size, ULONGLONG Iova)
{
    if (Mdl == NULL) return;
    if (Iova != 0ULL) {
        HwAsUnmap(g_DefaultAs, Iova, Size);
        HwAsVaFree(g_DefaultAs, Iova, Size);
    }
    TgFreeContiguousMdl(Mdl, KernelVa, Size);
}

ULONG HwReadTsens(VOID)
{
    /* Poll TSENS2 sensor 5 (gpuss-4). Never touch TSENS during staged bring-up:
     * g_Tsens2 is mapped at stage2 and g_HwReady flips TRUE only after stage5. */
    if (g_Tsens2 == NULL || !GpuIoAllowed()) return 0;

    /* SM8650 TP RM: TSENS2 TM at 0x0C22A000; SROT at 0x0C222000+0x2000 is left
     * untouched as TSENS is already enabled by XBL/Linux and SROT CTRL is not
     * required for snapshot reads. */

    for (ULONG i = 0; i < 25; i++) {
        /* TSENS_TM_SN_STATUS for sensor 5 (gpuss-4) in TSENS2 (0x0C22A000) */
        ULONG status = R32(g_Tsens2, 0x0A0u + 5u * 4u);
        if (status != 0xFFFFFFFFU && (status & (1u << 21))) {
            LONG raw = (LONG)(status & 0xFFFu);
            if (raw & 0x800) raw |= ~0xFFF;
            return (ULONG)raw; /* return in deciCelsius */
        }
        StallUs(100u);
    }
    return 0;
}
