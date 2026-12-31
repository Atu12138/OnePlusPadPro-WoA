/*
 * SM8550Perf.c - Qualcomm SM8650 (Pineapple / OnePlus Pad Pro caihong) EPSS 1+3+2+2
 * 4-Cluster CPU DVFS (Cortex-X4 / A720-H / A720-L / A520), TSENS v2 Thermal Monitor,
 * and S0ix / Modern Standby Hardware Coordinator.
 *
 * Verified against live OPD2404 FDT (/sys/firmware/fdt) & mainline Linux (qcom-cpufreq-hw.c,
 * sm8650.dtsi, tsens-v2.c, qcom_stats.c, qcom-pdc.c, rpmh-rsc.c):
 *   - EPSS domains match FDT qcom,freq-domain:
 *       D0 L3 0x17D90000 (interconnect)
 *       D1 A520   0x17D91000 -> freq-domain0 = cpu0..1 (2 cores)
 *       D2 A720-L 0x17D92000 -> freq-domain1 = cpu5..6 (2 cores)
 *       D3 X4     0x17D93000 -> freq-domain2 = cpu7    (Prime)
 *       D4 A720-H 0x17D94000 -> freq-domain3 = cpu2..4 (3 cores)
 *   - L3 OPP tables follow mainline sm8650.dtsi cpu{0,2,5,7}_opp_table (opp-peak-kBps[2] / 32)
 *   - TSENS0..2:        0x0C228000..0x0C22A000 (read-only status @ 0xA0+4*n)
 *   - RPMh Sleep Stats: 0x0C3F0000 (+0x48 = aosd, +0x68 = cxsd, +0x88 = ddr; 32B records)
 *   - PDC v3.2:         0x0B220000 (IRQ_CFG @ 0x0110 + 4*n, bit3=IRQ_ENABLE, bit5=GPIO_STS)
 *   - APPS RSC DRV2:    0x17A20000 (tcs-offset=0xD00, DRV_SOLVER_CONFIG @ 0x04)
 *   - Power modes:      GUID_ACDC_POWER_SOURCE + GUID_POWER_SAVING_STATUS select frequency
 *                       ceilings (DC: X4 100%, A720/A520 85%; DC saver 70%) and thermal trip
 *                       bias; GUID_CONSOLE_DISPLAY_STATE handles screen-off active S0 (strict
 *                       all-domain LUT index-0 idle floor lock, 500 ms DVFS tick) and arms a
 *                       1.2 s tapered display-wake boost; GUID_LOW_POWER_EPOCH marks true
 *                       Modern Standby/S0ix (EPSS level 0 park, 0 Hz worker wait,
 *                       before/after AOSD/CXSD/DDR delta + elapsed ms logging).
 * v2.4.0.0: per-domain DC ceiling, display-off idle drop + relaxed tick, 1.5 s wake boost,
 *           early-boot ncpu<8 guard (hold ceiling instead of pinning unseen clusters to min).
 * v2.5.0.0: ThermalProfile now applies per-profile ALL-DOMAIN frequency ceilings
 *           (D3 X4, D4 A720-H, D2 A720-L, D1 A520, D0 L3) snapped to EPSS LUT OPPs,
 *           min()'d with thermal cooling + user/prime caps; Profile 0 gentler schedutil
 *           ramp + faster drop; immediate clamp + worker wake on profile switch.
 * v2.5.1.0: display-off / S0ix strict idle floor pins ALL 5 domains (4 CPU clusters + L3)
 *           to LUT index 0 with wake-boost timers disabled; display-on releases the clamp
 *           immediately with a crisp 1.2 s wake boost; thermal governor gains a clean
 *           3-4 C release hysteresis band to stop sustained-load clock ping-pong.
 */
#include "win_hid_irq.h"
#include "sm8550_mmio.h"
#include "sm8550_tlmm.h"
#include "winsheng_klog.h"
#include "sm8550_thermal_policy.h"
#include "sm8550_perf_policy.h"
#include "sm8550_thermal_nt.h"

#define EPSS_REG_ENABLE             0x0000U
#define EPSS_REG_DOMAIN_STATE       0x0020U
#define EPSS_REG_L3_VOTE            0x0090U
#define EPSS_REG_DCVS_CTRL          0x00B0U
#define EPSS_REG_LUT_BASE           0x0100U
#define EPSS_REG_LUT_ROW_SIZE       4U
#define EPSS_REG_PERF_STATE         0x0320U
#define EPSS_MAX_LUT_ENTRIES        40U
#define EPSS_XO_KHZ                 19200U
#define EPSS_GPLL_HALF_KHZ          300000U

#define TSENS_TM_SN_STATUS(n)       (0x00A0U + (n) * 4U)
#define TSENS_SENSOR_VALID_BIT      (1U << 21)
#define TSENS_TEMP_MASK             0x00000FFFU

#define PA_RPMH_STATS               0x0C3F0000ULL
#define SZ_RPMH_STATS               0x0400U
#define RPMH_STATS_OFF              0x0048U /* aosd (0x48), cxsd (0x68), ddr (0x88) */
#define RPMH_RECORD_STRIDE          0x0020U /* struct sleep_stats = 32 bytes */

#define PA_PDC_DRV2                 0x0B220000ULL
#define SZ_PDC_DRV2                 0x2000U
#define PDC_VERSION_REG             0x1000U
#define PDC_IRQ_CFG_BASE            0x0110U
#define PDC_NUM_AUDIT_PINS          143U

#define PA_APPS_RSC_DRV2            0x17A20000ULL
#define SZ_APPS_RSC_DRV2            0x3000U
#define RSC_DRV_SOLVER_CONFIG       0x0004U

#define IOCTL_PERF_GET_STATUS       0x80002000U
#define IOCTL_PERF_SET_CEILING      0x80002004U
#define IOCTL_PERF_GET_SLEEP_STATS  0x80002008U
#define IOCTL_PERF_SET_PRIME_CAP    0x80002018U /* Input: ULONG cap_khz (0 = uncapped / 3.19 GHz) */
#define IOCTL_PERF_GET_PRIME_CAP    0x8000201CU /* Output: ULONG cap_khz */

#define IOCTL_PERF_SET_THERMAL_PROFILE 0x80002020U /* Input: ULONG 0..2 */
#define IOCTL_PERF_GET_THERMAL_PROFILE 0x80002024U /* Output: ULONG 0..2 */

#define PERF_DOMAINS                5U /* D0=L3, D1=A520(0..1), D2=A720-L(5..6), D3=X4(7), D4=A720-H(2..4) */
#define PERF_CPU_DOMAINS            4U
#define PERF_DC_TRIP_BIAS_MC        (-5000)
#define PERF_SAVER_TRIP_BIAS_MC     (-8000)

/* Read-only, fixed-size cached telemetry. No MMIO in the caller's context. */
#define IOCTL_PERF_GET_EPSS 0x80006020U
typedef struct {
    ULONG sequence, request_khz, readback_khz, domain_khz;
    ULONG retries, mismatches, max_seen_khz, max_request_samples;
} EPSS_OBSERVATION;
typedef struct { ULONG version; EPSS_OBSERVATION cpu[PERF_CPU_DOMAINS]; } EPSS_REPORT;
_Static_assert(sizeof(EPSS_REPORT) == 132, "EPSS report v2 (SM8650 4 CPU domains)");

#define SYS_INFO_PROC_PERF          8U
#define SM8550_MAX_CPUS             8U

typedef struct _SYS_PROC_PERF_INFO {
    int64_t  IdleTime;
    int64_t  KernelTime; /* includes IdleTime on Windows NT */
    int64_t  UserTime;
    int64_t  DpcTime;
    int64_t  InterruptTime;
    uint32_t InterruptCount;
    uint32_t Reserved0;
} SYS_PROC_PERF_INFO;

__declspec(dllimport) NTSTATUS NTAPI ZwQuerySystemInformation(
    ULONG SystemInformationClass,
    PVOID SystemInformation,
    ULONG SystemInformationLength,
    PULONG ReturnLength);

__declspec(dllimport) NTSTATUS NTAPI KeWaitForMultipleObjects(
    ULONG Count,
    PVOID Object[],
    ULONG WaitType,
    ULONG WaitReason,
    int8_t WaitMode,
    BOOLEAN Alertable,
    PLARGE_INTEGER Timeout,
    PVOID WaitBlockArray);

typedef struct _PERF_STATUS_OUT {
    LONG  max_temp_mc;
    ULONG thermal_zone;
    ULONG lut_count[PERF_DOMAINS];
    ULONG current_level[PERF_DOMAINS];
    ULONG current_freq_khz[PERF_DOMAINS];
} PERF_STATUS_OUT;

typedef struct _SLEEP_STAT_REC {
    uint32_t stat_type;
    uint32_t count;
    uint64_t last_entered;
    uint64_t last_exited;
    uint64_t accumulated;
} SLEEP_STAT_REC;

typedef struct _PERF_SLEEP_OUT {
    uint32_t aosd_count;
    uint32_t cxsd_count;
    uint32_t ddr_count;
    uint64_t aosd_accum;
    uint64_t cxsd_accum;
    uint64_t ddr_accum;
    uint32_t standby_entries;
    uint32_t standby_exits;
    uint32_t last_standby_ms;
    uint32_t in_standby;
    uint32_t pdc_version;
    uint32_t pdc_enabled_count;
    uint32_t pdc_pin1_cfg;
    uint32_t rsc_solver_cfg;
} PERF_SLEEP_OUT;

/* GUID_CONSOLE_DISPLAY_STATE = {6fe69556-704a-47a0-8f24-c28d936fda47} (0=off/standby, 1=on, 2=dim) */
static const uint8_t kGuidConsoleDisplayState[16] = {
    0x56, 0x95, 0xE6, 0x6F, 0x4A, 0x70, 0xA0, 0x47,
    0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47
};
/* GUID_LOW_POWER_EPOCH = {81cd32e0-7833-44f3-8737-7081f38d1f70} (1=Modern Standby DRIPS active) */
static const uint8_t kGuidLowPowerEpoch[16] = {
    0xE0, 0x32, 0xCD, 0x81, 0x33, 0x78, 0xF3, 0x44,
    0x87, 0x37, 0x70, 0x81, 0xF3, 0x8D, 0x1F, 0x70
};
/* GUID_ACDC_POWER_SOURCE = {5d3e9a59-e9d5-4b00-a6bd-ff34ff516548} (0=AC, 1=DC, 2=hot) */
static const uint8_t kGuidAcDcPowerSource[16] = {
    0x59, 0x9A, 0x3E, 0x5D, 0xD5, 0xE9, 0x00, 0x4B,
    0xA6, 0xBD, 0xFF, 0x34, 0xFF, 0x51, 0x65, 0x48
};
/* GUID_POWER_SAVING_STATUS = {e00958c0-c213-4ace-ac77-fecced2eeea5} (1=battery saver on) */
static const uint8_t kGuidPowerSavingStatus[16] = {
    0xC0, 0x58, 0x09, 0xE0, 0x13, 0xC2, 0xCE, 0x4A,
    0xAC, 0x77, 0xFE, 0xCC, 0xED, 0x2E, 0xEE, 0xA5
};

#define CPU_THERMAL_ZONES           15U

typedef struct _PERF_EXT {
    PDEVICE_OBJECT lower_dev;
    PDEVICE_OBJECT pdo;
    volatile void *epss_va[PERF_DOMAINS];   /* L3, A520, A720-L, X4, A720-H */
    volatile void *tsens_va[3];             /* TSENS0, TSENS1, TSENS2 */
    volatile void *stats_va;                /* 0x0C3F0000 RPMh sleep stats */
    volatile void *pdc_va;                  /* 0x0B220000 PDC v3.2 */
    volatile void *rsc_va;                  /* 0x17A20000 apps_rsc DRV2 */
    PVOID          lpe_reg;                 /* PoRegisterPowerSettingCallback(GUID_LOW_POWER_EPOCH) handle */
    PVOID          disp_reg;                /* PoRegisterPowerSettingCallback(GUID_CONSOLE_DISPLAY_STATE) handle */
    PVOID          acdc_reg;                /* PoRegisterPowerSettingCallback(GUID_ACDC_POWER_SOURCE) handle */
    PVOID          saver_reg;               /* PoRegisterPowerSettingCallback(GUID_POWER_SAVING_STATUS) handle */
    volatile LONG  on_battery;              /* 1 = DC (battery), 0 = AC */
    volatile LONG  power_saver;             /* 1 = Windows battery saver enabled */
    volatile LONG  max_temp_mc;
    volatile ULONG thermal_zone;            /* 0=normal, 1=trip0, 2=trip1 */
    volatile ULONG thermal_profile;
    KEVENT         profile_lock;            /* serialize PASSIVE_LEVEL writes and teardown */
    PCALLBACK_OBJECT profile_pub;
    PCALLBACK_OBJECT profile_req;
    PVOID          profile_req_reg;
    ULONG          lut_count[PERF_DOMAINS];
    ULONG          lut_khz[PERF_DOMAINS][EPSS_MAX_LUT_ENTRIES];
    ULONG          best_requestable[PERF_DOMAINS];
    BOOLEAN        per_core_dcvs[PERF_DOMAINS];
    volatile ULONG current_level[PERF_DOMAINS];
    ULONG          lmh_hw_khz[PERF_DOMAINS];
    KSPIN_LOCK     vote_lock;
    EPSS_REPORT    report;
    ULONG          pending_idx[PERF_DOMAINS];
    BOOLEAN        retried[PERF_DOMAINS];
    volatile LONG  reset_window;
    volatile ULONG standby_entries;
    volatile ULONG standby_exits;
    volatile ULONG last_standby_ms;
    volatile LONG  in_standby;
    volatile LONG  display_off;
    volatile LONGLONG wake_boost_start_qpc; /* QPC at display wake; 0 = boost inactive */
    volatile ULONG wake_boost_floor_pct;    /* tapered 0..100 boost floor, refreshed each tick */
    ULONG          last_ncpu;               /* CPU count seen by previous aggregate tick */
    LONGLONG       standby_enter_qpc;
    uint32_t       enter_aosd;
    uint32_t       enter_cxsd;
    uint32_t       enter_ddr;
    volatile LONG  stopping;
    volatile BOOLEAN started;
    KEVENT         stop_ev;
    KEVENT         wake_ev;
    PVOID          thermal_thread;
    volatile ULONG user_ceiling_pct;
    volatile ULONG prime_cap_khz;           /* Optional X4/Prime ceiling in kHz; 0 = uncapped */
    volatile ULONG applied_pct;
    ULONG          cluster_util[PERF_DOMAINS];    /* L3, A520(0-1), A720-L(5-6), X4(7), A720-H(2-4) */
    ULONG          ema_khz[PERF_DOMAINS];         /* asymmetric PELT-like target freq */
    LONG           cluster_temp_mc[PERF_DOMAINS]; /* per-cluster TSENS peak (mC) */
    ULONG          cluster_cool_st[PERF_DOMAINS]; /* mainline gov_step_wise cooling state (D1..D4; D0 L3 never cooled) */
    CPU_TZ_STATE   cpu_tz[CPU_THERMAL_ZONES];
    SYS_PROC_PERF_INFO perf_ring[4][SM8550_MAX_CPUS]; /* 4x25ms = 100ms sliding window for 25ms DVFS cadence */
    ULONG          perf_ring_idx;
    ULONG          perf_ring_fill;
    BOOLEAN        wdt_armed;
    volatile void *gicd_va;
    uint32_t       msi_prev_pend;
    volatile ULONG msi_heal_count;
} PERF_EXT;

/* Gunyah hypervisor hardware watchdog SMC ABI (matches UEFI-sheng BootResetCore.h).
 * Read-only status query ONLY: never pet the test-build Gunyah HW WDT from the OS,
 * so a userspace/Setup/OOBE hang can never defeat the 900s hard-reset failsafe! */
#define GH_WDT_STATUS_SMC  0x86000006ULL

static inline uint64_t gunyah_wdt_smc(uint64_t fn, uint64_t *out1) {
    register uint64_t x0 __asm__("x0") = fn;
    register uint64_t x1 __asm__("x1") = 0;
    register uint64_t x2 __asm__("x2") = 0;
    register uint64_t x3 __asm__("x3") = 0;
    __asm__ volatile ("smc #0"
        : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
        :
        : "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
          "x12", "x13", "x14", "x15", "x16", "x17");
    if (out1) *out1 = x1;
    return x0;
}

#ifndef PERF_VERBOSE_LOG
#define PERF_VERBOSE_LOG 0
#endif

static UNICODE_STRING g_DevName;
static UNICODE_STRING g_SymLink;
static WINSHENG_KLOG  g_PerfLog;
static WINSHENG_KLOG  g_SleepLog;
static const WCHAR    g_PerfLogPath[]  = L"\\??\\C:\\Users\\Public\\sm8550_perf.log";
static const WCHAR    g_SleepLogPath[] = L"\\??\\C:\\Users\\Public\\sm8550_sleep.log";
static const uint32_t g_DomainCpus[PERF_DOMAINS] = { 1U, 2U, 2U, 1U, 3U };

static inline ULONG epss_lut_khz(uint32_t row) {
    return (row >> 30) ? (EPSS_XO_KHZ * (row & 0xFFU)) : EPSS_GPLL_HALF_KHZ;
}

static void read_rpmh_rec(volatile void *base, uint32_t idx, SLEEP_STAT_REC *out) {
    for (size_t i = 0; i < sizeof(*out); i++) ((uint8_t *)out)[i] = 0;
    if (!base) return;
    uint32_t off = RPMH_STATS_OFF + idx * RPMH_RECORD_STRIDE;
    out->stat_type = mmio_read32(base, off + 0x00U);
    out->count     = mmio_read32(base, off + 0x04U);
    uint64_t lo, hi;
    lo = mmio_read32(base, off + 0x08U); hi = mmio_read32(base, off + 0x0CU);
    out->last_entered = lo | (hi << 32);
    lo = mmio_read32(base, off + 0x10U); hi = mmio_read32(base, off + 0x14U);
    out->last_exited = lo | (hi << 32);
    lo = mmio_read32(base, off + 0x18U); hi = mmio_read32(base, off + 0x1CU);
    out->accumulated = lo | (hi << 32);
}

static void fill_sleep_out(PERF_EXT *ext, PERF_SLEEP_OUT *o) {
    for (size_t i = 0; i < sizeof(*o); i++) ((uint8_t *)o)[i] = 0;
    SLEEP_STAT_REC r[3];
    for (uint32_t i = 0; i < 3U; i++) read_rpmh_rec(ext->stats_va, i, &r[i]);
    o->aosd_count = r[0].count; o->aosd_accum = r[0].accumulated;
    o->cxsd_count = r[1].count; o->cxsd_accum = r[1].accumulated;
    o->ddr_count  = r[2].count; o->ddr_accum  = r[2].accumulated;
    o->standby_entries = ext->standby_entries;
    o->standby_exits   = ext->standby_exits;
    o->last_standby_ms = ext->last_standby_ms;
    o->in_standby      = (uint32_t)__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE);
    if (ext->pdc_va) {
        o->pdc_version  = mmio_read32(ext->pdc_va, PDC_VERSION_REG);
        o->pdc_pin1_cfg = mmio_read32(ext->pdc_va, PDC_IRQ_CFG_BASE + 4U * 1U);
        uint32_t en_cnt = 0;
        for (uint32_t p = 0; p < PDC_NUM_AUDIT_PINS; p++) {
            uint32_t cfg = mmio_read32(ext->pdc_va, PDC_IRQ_CFG_BASE + 4U * p);
            if (cfg & (1U << 3)) en_cnt++;
        }
        o->pdc_enabled_count = en_cnt;
    }
    if (ext->rsc_va) {
        o->rsc_solver_cfg = mmio_read32(ext->rsc_va, RSC_DRV_SOLVER_CONFIG);
    }
}

static void discover_epss_luts(PERF_EXT *ext) {
    for (uint32_t d = 0; d < PERF_DOMAINS; d++) {
        volatile void *base = ext->epss_va[d];
        ext->lut_count[d] = 0;
        ext->best_requestable[d] = 0;
        ext->per_core_dcvs[d] = FALSE;
        if (!base) continue;
        if ((mmio_read32(base, EPSS_REG_ENABLE) & 1U) == 0U) continue;
        if (d > 0U && (mmio_read32(base, EPSS_REG_DCVS_CTRL) & 1U) != 0U) {
            ext->per_core_dcvs[d] = TRUE;
        }
        ULONG prev_khz = 0, best_idx = 0, best_khz = 0;
        for (uint32_t i = 0; i < EPSS_MAX_LUT_ENTRIES; i++) {
            uint32_t row = mmio_read32(base, EPSS_REG_LUT_BASE + i * EPSS_REG_LUT_ROW_SIZE);
            ULONG khz = epss_lut_khz(row);
            if (i > 0 && khz == prev_khz) break;
            ext->lut_khz[d][i] = khz;
            ext->lut_count[d] = i + 1U;
            prev_khz = khz;
            /* Keep single-core boost rows in the software request range. The
             * old filter made the X3 software ceiling stop at 2956.8 MHz. */
            if (khz >= best_khz) { best_khz = khz; best_idx = i; }
        }
        ext->best_requestable[d] = best_idx;
    }
}

static BOOLEAN read_tsens_sensor_mc(volatile void *base, uint32_t s, LONG *out_mc) {
    if (!base || s >= 16U) return FALSE;
    uint32_t r[3];
    int32_t picked = 0;
    BOOLEAN ok = FALSE;
    /* Fast path: read once and accept immediately when TSENS_SENSOR_VALID_BIT is set
     * (avoids 2 extra non-cached MMIO reads per sensor when healthy). */
    r[0] = mmio_read32(base, TSENS_TM_SN_STATUS(s));
    if (r[0] & TSENS_SENSOR_VALID_BIT) {
        uint32_t f = r[0] & TSENS_TEMP_MASK;
        picked = (f & 0x800U) ? ((int32_t)f - 0x1000) : (int32_t)f;
        ok = TRUE;
    } else {
        for (uint32_t k = 1U; k < 3U; k++) {
            r[k] = mmio_read32(base, TSENS_TM_SN_STATUS(s));
            if (r[k] & TSENS_SENSOR_VALID_BIT) {
                uint32_t f = r[k] & TSENS_TEMP_MASK;
                picked = (f & 0x800U) ? ((int32_t)f - 0x1000) : (int32_t)f;
                ok = TRUE;
                break;
            }
        }
        if (!ok) {
            for (uint32_t k = 1U; k < 3U; k++) {
                if ((r[k] & TSENS_TEMP_MASK) == (r[k - 1U] & TSENS_TEMP_MASK)) {
                    uint32_t f = r[k] & TSENS_TEMP_MASK;
                    picked = (f & 0x800U) ? ((int32_t)f - 0x1000) : (int32_t)f;
                    ok = TRUE;
                    break;
                }
            }
        }
    }
    if (!ok) return FALSE;
    LONG mc = (LONG)picked * 100;
    if (mc <= -40000 || mc >= 130000) return FALSE;
    *out_mc = mc;
    return TRUE;
}

static LONG read_tsens_max_mc(volatile void *base, uint32_t num_sensors) {
    LONG peak = 20000;
    if (!base) return peak;
    if (num_sensors > 16U) num_sensors = 16U;
    for (uint32_t s = 0; s < num_sensors; s++) {
        LONG mc = 0;
        if (read_tsens_sensor_mc(base, s, &mc) && mc > peak) peak = mc;
    }
    return peak;
}

/* Exact verified OPD2404 (SM8650 pineapple) live FDT 15 CPU thermal-zones + gov_step_wise.c:
 *   Zones 0..5:   cpu-2-{0..2}-{0,1}  (TSENS0 5..10)  -> D4 A720-H (cpu2..4)
 *   Zones 6..9:   cpu-1-{0,1}-{0,1}   (TSENS0 11..14) -> D2 A720-L (cpu5..6)
 *   Zones 10..12: cpu-1-2-{0..2}      (TSENS1 1..3)   -> D3 X4     (cpu7)
 *   Zones 13..14: cpu-0-{0,1}-0       (TSENS1 4..5)   -> D1 A520   (cpu0..1)
 *   D0 (epss_l3) is an interconnect, NOT a thermal cooling device. */
static LONG update_cluster_stepwise_thermal(PERF_EXT *ext, ULONG profile, int32_t trip_bias_mc) {
    static const struct { uint8_t tsens; uint8_t sensor; uint8_t domain; } kCpuZones[CPU_THERMAL_ZONES] = {
        { 0,  5, 4 }, { 0,  6, 4 }, { 0,  7, 4 }, { 0,  8, 4 },           /* cpu2..3 (A720-H) */
        { 0,  9, 4 }, { 0, 10, 4 },                                       /* cpu4    (A720-H) */
        { 0, 11, 2 }, { 0, 12, 2 }, { 0, 13, 2 }, { 0, 14, 2 },           /* cpu5..6 (A720-L) */
        { 1,  1, 3 }, { 1,  2, 3 }, { 1,  3, 3 },                         /* cpu7    (X4) */
        { 1,  4, 1 }, { 1,  5, 1 },                                       /* cpu0..1 (A520) */
    };
    static const uint32_t kTsensSensors[3] = { 15U, 16U, 13U };

    LONG cpeak[PERF_DOMAINS] = { 20000, 20000, 20000, 20000, 20000 };
    ULONG new_cool[PERF_DOMAINS] = { 0, 0, 0, 0, 0 };
    BOOLEAN domain_seen[PERF_DOMAINS] = { FALSE, FALSE, FALSE, FALSE, FALSE };
    ULONG active_trip = 0U;

    for (uint32_t z = 0; z < CPU_THERMAL_ZONES; z++) {
        uint32_t d = kCpuZones[z].domain;
        LONG cur = 0;
        if (!read_tsens_sensor_mc(ext->tsens_va[kCpuZones[z].tsens], kCpuZones[z].sensor, &cur)) {
            continue;
        }
        domain_seen[d] = TRUE;
        if (cur > cpeak[d]) cpeak[d] = cur;
        if (cur > cpeak[0]) cpeak[0] = cur;

        CPU_TZ_STATE *st = &ext->cpu_tz[z];
        cpu_thermal_step_bias(st, profile, cur, (int32_t)ext->cluster_cool_st[d],
                              (int32_t)ext->best_requestable[d], trip_bias_mc);
        if (st->trip1_active && active_trip < 2U) active_trip = 2U;
        else if (st->trip0_active && active_trip < 1U) active_trip = 1U;

        if (st->target0 > (LONG)new_cool[d]) new_cool[d] = (ULONG)st->target0;
        if (st->target1 > (LONG)new_cool[d]) new_cool[d] = (ULONG)st->target1;
    }

    ext->cluster_cool_st[0] = 0U; /* L3 never thermally cooled independently */
    for (uint32_t d = 0; d < PERF_DOMAINS; d++) {
        if (d == 0U || domain_seen[d]) {
            ext->cluster_temp_mc[d] = cpeak[d];
            if (d > 0U) ext->cluster_cool_st[d] = new_cool[d];
        }
    }
    ext->thermal_zone = active_trip;

    LONG global_peak = cpeak[0];
    for (uint32_t t = 0; t < 3U; t++) {
        LONG v = read_tsens_max_mc(ext->tsens_va[t], kTsensSensors[t]);
        if (v > global_peak) global_peak = v;
    }
    return global_peak;
}

/* Exact mainline sm8650.dtsi cpu{0,2,5,7}_opp_table -> epss_l3 interconnect mapping
 * (opp-peak-kBps[2] / 32). D1=A520 uses cpu0, D2/D4=A720 use cpu2/cpu5 (identical),
 * D3=Cortex-X4 uses cpu7. */
static ULONG mainline_l3_khz_for_cluster(uint32_t domain, ULONG cpu_khz) {
    typedef struct { ULONG cpu_khz; ULONG l3_khz; } L3_MAP;
    static const L3_MAP kSilverL3[] = {
        { 307200U,  307200U }, { 364800U,  307200U }, { 460800U,  384000U }, { 556800U,  499200U },
        { 672000U,  499200U }, { 787200U,  729600U }, { 902400U,  844800U }, { 1017600U, 940800U },
        { 1132800U, 1036800U }, { 1248000U, 1132800U }, { 1344000U, 1248000U }, { 1440000U, 1248000U },
        { 1459200U, 1248000U }, { 1536000U, 1440000U }, { 1574400U, 1440000U }, { 1651200U, 1440000U },
        { 1689600U, 1440000U }, { 1747200U, 1440000U }, { 1804800U, 1555200U }, { 1843200U, 1555200U },
        { 1920000U, 1651200U }, { 1939200U, 1651200U }, { 2035200U, 1843200U }, { 2150400U, 1843200U },
        { 2265600U, 2035200U },
    };
    static const L3_MAP kGoldL3[] = {
        { 460800U,  307200U }, { 499200U,  307200U }, { 576000U,  307200U }, { 614400U,  499200U },
        { 691200U,  499200U }, { 729600U,  499200U }, { 806400U,  499200U }, { 844800U,  499200U },
        { 902400U,  499200U }, { 960000U,  844800U }, { 1036800U, 844800U }, { 1075200U, 844800U },
        { 1152000U, 844800U }, { 1190400U, 1036800U }, { 1267200U, 1036800U }, { 1286400U, 1036800U },
        { 1382400U, 1036800U }, { 1401600U, 1248000U }, { 1497600U, 1248000U }, { 1612800U, 1248000U },
        { 1708800U, 1248000U }, { 1728000U, 1248000U }, { 1824000U, 1248000U }, { 1843200U, 1248000U },
        { 1920000U, 1440000U }, { 1958400U, 1440000U }, { 2035200U, 1440000U }, { 2073600U, 1440000U },
        { 2131200U, 1440000U }, { 2188800U, 1440000U }, { 2246400U, 1440000U }, { 2304000U, 1440000U },
        { 2323200U, 1440000U }, { 2380800U, 1440000U }, { 2400000U, 1440000U }, { 2438400U, 1440000U },
        { 2515200U, 1440000U }, { 2572800U, 1651200U }, { 2630400U, 1651200U }, { 2707200U, 1651200U },
        { 2764800U, 1843200U }, { 2841600U, 1843200U }, { 2899200U, 1843200U }, { 2956800U, 1843200U },
        { 3014400U, 1843200U }, { 3072000U, 1843200U }, { 3148800U, 2035200U },
    };
    static const L3_MAP kPrimeL3[] = {
        { 480000U,  307200U }, { 499200U,  307200U }, { 576000U,  307200U }, { 614400U,  499200U },
        { 672000U,  499200U }, { 729600U,  499200U }, { 787200U,  499200U }, { 844800U,  499200U },
        { 902400U,  499200U }, { 940800U,  499200U }, { 1017600U, 844800U }, { 1075200U, 844800U },
        { 1132800U, 844800U }, { 1190400U, 1036800U }, { 1248000U, 1036800U }, { 1305600U, 1036800U },
        { 1363200U, 1036800U }, { 1420800U, 1248000U }, { 1478400U, 1248000U }, { 1555200U, 1248000U },
        { 1593600U, 1248000U }, { 1670400U, 1248000U }, { 1708800U, 1248000U }, { 1804800U, 1248000U },
        { 1824000U, 1248000U }, { 1939200U, 1440000U }, { 2035200U, 1440000U }, { 2073600U, 1440000U },
        { 2112000U, 1440000U }, { 2169600U, 1440000U }, { 2208000U, 1440000U }, { 2246400U, 1440000U },
        { 2304000U, 1440000U }, { 2342400U, 1440000U }, { 2380800U, 1440000U }, { 2438400U, 1440000U },
        { 2457600U, 1440000U }, { 2496000U, 1440000U }, { 2553600U, 1440000U }, { 2630400U, 1651200U },
        { 2688000U, 1651200U }, { 2745600U, 1843200U }, { 2803200U, 1843200U }, { 2880000U, 1843200U },
        { 2937600U, 1843200U }, { 2995200U, 1843200U }, { 3052800U, 1843200U }, { 3187200U, 2035200U },
        { 3302400U, 2035200U },
    };
    const L3_MAP *tbl = (domain == 1U) ? kSilverL3 : ((domain == 3U) ? kPrimeL3 : kGoldL3);
    size_t cnt = (domain == 1U) ? (sizeof(kSilverL3) / sizeof(kSilverL3[0]))
               : ((domain == 3U) ? (sizeof(kPrimeL3) / sizeof(kPrimeL3[0]))
                                 : (sizeof(kGoldL3) / sizeof(kGoldL3[0])));
    ULONG res = tbl[0].l3_khz;
    for (size_t i = 0; i < cnt; i++) {
        res = tbl[i].l3_khz;
        if (tbl[i].cpu_khz >= cpu_khz) break;
    }
    return res;
}

static void write_epss_locked(PERF_EXT *ext, uint32_t domain, ULONG idx) {
    if (domain >= PERF_DOMAINS || !ext->epss_va[domain] || ext->lut_count[domain] == 0U) return;
    if (idx >= ext->lut_count[domain]) idx = ext->lut_count[domain] - 1U;
    if (domain == 0U) {
        mmio_write32(ext->epss_va[0], EPSS_REG_L3_VOTE, idx);
    } else {
        /* Mainline qcom-cpufreq-hw.c:123-127: always write reg_perf_state, plus per-core if per_core_dcvs */
        mmio_write32(ext->epss_va[domain], EPSS_REG_PERF_STATE, idx);
        if (ext->per_core_dcvs[domain]) {
            uint32_t ncpu = g_DomainCpus[domain];
            for (uint32_t c = 1; c < ncpu; c++) {
                mmio_write32(ext->epss_va[domain], EPSS_REG_PERF_STATE + c * 4U, idx);
            }
        }
    }
    ext->current_level[domain] = idx;
}

static BOOLEAN epss_active(PERF_EXT *ext) {
    return !__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE);
}

/* Serialize S0ix parking and the worker. A delayed tick cannot undo parking.
 * Display-off (display_off) enforces a strict all-domain LUT index-0 idle floor. */
static void vote_epss_level(PERF_EXT *ext, uint32_t domain, ULONG idx) {
    if (domain >= PERF_DOMAINS) return;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->vote_lock);
    if (idx == 0U || epss_active(ext)) {
        write_epss_locked(ext, domain, idx);
        ext->pending_idx[domain] = 0;
        ext->retried[domain] = FALSE;
    }
    KeReleaseSpinLock(&ext->vote_lock, irql);
}

static void vote_l3_from_clusters(PERF_EXT *ext) {
    if (ext->lut_count[0] == 0U) return;
    if (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0) {
        ULONG idle_idx = perf_display_off_idle_idx(PERF_DOMAIN_L3);
        if (ext->current_level[0] != idle_idx) vote_epss_level(ext, 0U, idle_idx);
        return;
    }
    ULONG req_l3_khz = 307200U;
    for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
        if (ext->lut_count[d] == 0U) continue;
        ULONG cur_khz = ext->lut_khz[d][ext->current_level[d]];
        ULONG need = mainline_l3_khz_for_cluster(d, cur_khz);
        if (need > req_l3_khz) req_l3_khz = need;
    }
    ULONG best0 = ext->best_requestable[0];
    ULONG target0 = 0U;
    for (ULONG i = 0U; i <= best0 && i < ext->lut_count[0]; i++) {
        target0 = i;
        if (ext->lut_khz[0][i] >= req_l3_khz) break;
    }
    ULONG l3_cap_khz = perf_profile_domain_cap_khz(
        __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE), PERF_DOMAIN_L3);
    if (l3_cap_khz > 0U) {
        ULONG l3_cap_idx = perf_cap_idx_ascending((const uint32_t *)ext->lut_khz[0], ext->lut_count[0], best0, l3_cap_khz);
        if (target0 > l3_cap_idx) target0 = l3_cap_idx;
    }
    if (target0 != ext->current_level[0]) {
        vote_epss_level(ext, 0U, target0);
    }
}

/* Display-wake boost: full ceiling for PERF_WAKE_BOOST_HOLD_MS, then a linear
 * taper across the remaining 0.3 s (1.2 s total) so wake/unlock stays instant
 * without a hard cliff back to the steady battery ceiling. Disabled whenever
 * display_off is set (strict idle floor lock). */
static void update_wake_boost(PERF_EXT *ext) {
    if (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0) {
        __atomic_store_n(&ext->wake_boost_start_qpc, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&ext->wake_boost_floor_pct, 0U, __ATOMIC_RELEASE);
        return;
    }
    ULONG floor = 0U;
    LONGLONG start = __atomic_load_n(&ext->wake_boost_start_qpc, __ATOMIC_ACQUIRE);
    if (start > 0) {
        LARGE_INTEGER freq;
        LARGE_INTEGER now = KeQueryPerformanceCounter(&freq);
        int64_t delta = now.QuadPart - start;
        if (freq.QuadPart > 0 && delta >= 0) {
            uint64_t ms = ((uint64_t)delta * 1000ULL) / (uint64_t)freq.QuadPart;
            uint32_t ms32 = (ms > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)ms;
            floor = perf_wake_boost_floor_pct(ms32);
        }
    }
    __atomic_store_n(&ext->wake_boost_floor_pct, floor, __ATOMIC_RELEASE);
}

static void arm_wake_boost(PERF_EXT *ext) {
    if (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0) return;
    LARGE_INTEGER freq;
    LARGE_INTEGER now = KeQueryPerformanceCounter(&freq);
    if (freq.QuadPart > 0 && now.QuadPart > 0) {
        __atomic_store_n(&ext->wake_boost_start_qpc, now.QuadPart, __ATOMIC_RELEASE);
        __atomic_store_n(&ext->wake_boost_floor_pct, 100U, __ATOMIC_RELEASE);
    }
}

static void clear_wake_boost(PERF_EXT *ext) {
    __atomic_store_n(&ext->wake_boost_start_qpc, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->wake_boost_floor_pct, 0U, __ATOMIC_RELEASE);
}

/* Per-profile all-domain cap (kHz; 0 = uncapped), min()'d with explicit X4
 * IOCTL_PERF_SET_PRIME_CAP. Snapped down to the highest legal EPSS LUT OPP
 * (never below domain min) and combined via min() with thermal cooling and
 * the percentage mode/user ceiling. */
static ULONG compute_domain_max_idx(PERF_EXT *ext, uint32_t d, ULONG ceiling_pct) {
    if (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0) {
        /* Display-off / S0ix strict idle floor: pin ALL domains (L3 + 4 CPU
         * clusters) to their lowest safe OPP regardless of profile/thermal/user
         * ceilings or boost timers. */
        return perf_display_off_idle_idx(d);
    }
    ULONG best = ext->best_requestable[d];
    ULONG cool = ext->cluster_cool_st[d];
    ULONG thermal_max_idx = (cool < best) ? (best - cool) : 0U;
    ULONG user_max_idx = (best * ceiling_pct) / 100U;
    ULONG max_idx = (thermal_max_idx < user_max_idx) ? thermal_max_idx : user_max_idx;
    ULONG profile = __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE);
    ULONG cap_khz = perf_profile_domain_cap_khz(profile, d);
    if (d == 3U) {
        ULONG prime_khz = __atomic_load_n(&ext->prime_cap_khz, __ATOMIC_ACQUIRE);
        if (prime_khz > 0U && (cap_khz == 0U || prime_khz < cap_khz)) cap_khz = prime_khz;
    }
    if (cap_khz > 0U && ext->lut_count[d] > 0U) {
        ULONG cap_idx = perf_cap_idx_ascending((const uint32_t *)ext->lut_khz[d], ext->lut_count[d], best, cap_khz);
        if (cap_idx < max_idx) max_idx = cap_idx;
    }
    return max_idx;
}

static ULONG effective_ceiling_pct(PERF_EXT *ext, uint32_t domain) {
    ULONG user = __atomic_load_n(&ext->user_ceiling_pct, __ATOMIC_ACQUIRE);
    ULONG boost = __atomic_load_n(&ext->wake_boost_floor_pct, __ATOMIC_ACQUIRE);
    return perf_effective_ceiling_pct(
        domain,
        __atomic_load_n(&ext->on_battery, __ATOMIC_ACQUIRE) ? 1 : 0,
        __atomic_load_n(&ext->power_saver, __ATOMIC_ACQUIRE) ? 1 : 0,
        __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) ? 1 : 0,
        boost, user);
}

static int32_t effective_trip_bias_mc(PERF_EXT *ext) {
    if (!__atomic_load_n(&ext->on_battery, __ATOMIC_ACQUIRE)) return 0;
    return __atomic_load_n(&ext->power_saver, __ATOMIC_ACQUIRE)
         ? PERF_SAVER_TRIP_BIAS_MC : PERF_DC_TRIP_BIAS_MC;
}

/* Sample the PREVIOUS request, not the one about to be written. As in
 * qcom-cpufreq-hw.c, PERF_STATE is an index, DOMAIN_STATE[7:0] an XO
 * multiplier. A low domain clock alone must NEVER cause a retry. */
static void observe_epss(PERF_EXT *ext, ULONG d, ULONG target, ULONG busy) {
    if (d < 1U || d >= PERF_DOMAINS || !ext->epss_va[d] || !ext->lut_count[d]) return;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->vote_lock);
    ULONG prev = ext->current_level[d];
    if (epss_active(ext) && prev < ext->lut_count[d]) {
        EPSS_OBSERVATION *o = &ext->report.cpu[d-1];
        ULONG actual = mmio_read32(ext->epss_va[d], EPSS_REG_PERF_STATE);
        ULONG lval = mmio_read32(ext->epss_va[d], EPSS_REG_DOMAIN_STATE) & 0xffU;
        ULONG top = ext->best_requestable[d];  /* includes boost rows */
        ULONG khz = lval * EPSS_XO_KHZ;
        if (khz < ext->lut_khz[d][0] || khz > ext->lut_khz[d][top]) khz = 0U;
        o->sequence++;
        o->request_khz = ext->lut_khz[d][prev];
        o->readback_khz = actual < ext->lut_count[d] ? ext->lut_khz[d][actual] : 0U;
        ext->lmh_hw_khz[d] = o->domain_khz = khz;
        if (prev == top && actual == top && khz) {
            o->max_request_samples++;
            if (khz > o->max_seen_khz) o->max_seen_khz = khz;
        }
        if (o->readback_khz && actual != prev) o->mismatches++;
        ULONG profile = __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE);
        /* Only one reissue per unchanged full-load vote. Reject invalid
         * samples, cooling, cap changes and mismatches lasting one tick. */
        if (prev == top && target == prev && actual < prev && khz &&
            o->readback_khz && busy >= 90U && !ext->retried[d] &&
            !ext->thermal_zone && ext->cluster_temp_mc[d] > 0 &&
            ext->max_temp_mc > 0 &&
            ext->max_temp_mc < cpu_thermal_profile(profile)->trip0_mc + effective_trip_bias_mc(ext) &&
            prev == compute_domain_max_idx(ext, d, effective_ceiling_pct(ext, d))) {
            if (ext->pending_idx[d] == actual + 1U) {
                write_epss_locked(ext, d, prev);
                ext->retried[d] = TRUE;
                o->retries++;
            } else {
                ext->pending_idx[d] = actual + 1U;
            }
        } else {
            ext->pending_idx[d] = 0;
        }
    }
    KeReleaseSpinLock(&ext->vote_lock, irql);
}

static void apply_epss_pct(PERF_EXT *ext) {
    update_wake_boost(ext);
    int disp_off = (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0);
    for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
        if (ext->lut_count[d] > 0U) {
            ULONG idx = compute_domain_max_idx(ext, d, effective_ceiling_pct(ext, d));
            if (disp_off) ext->ema_khz[d] = ext->lut_khz[d][0];
            vote_epss_level(ext, d, idx);
        }
    }
    vote_l3_from_clusters(ext);
    ext->applied_pct = effective_ceiling_pct(ext, PERF_DOMAIN_A720H);
}

/* Display-off / S0ix strict idle floor: pin ALL 5 domains (L3 + 4 CPU
 * clusters) to LUT index 0 and clear any wake-boost timer. Background load
 * stays parked at the lowest safe OPP for minimal Modern Standby drain. */
static void drop_clusters_to_idle(PERF_EXT *ext) {
    if (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) != 0 ||
        __atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) != 0) return;
    clear_wake_boost(ext);
    for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
        if (ext->lut_count[d] == 0U) continue;
        ext->ema_khz[d] = ext->lut_khz[d][0];
        if (ext->current_level[d] != 0U) vote_epss_level(ext, d, 0U);
    }
    if (ext->lut_count[0] > 0U && ext->current_level[0] != 0U) {
        vote_epss_level(ext, 0U, perf_display_off_idle_idx(PERF_DOMAIN_L3));
    }
    ext->perf_ring_fill = 0U;
    ext->perf_ring_idx = 0U;
    __atomic_store_n(&ext->reset_window, 1, __ATOMIC_RELEASE);
    ext->applied_pct = effective_ceiling_pct(ext, PERF_DOMAIN_A720H);
}

static void log_topology(ULONG ncpu) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    static WINSHENG_KLOG log;
    klog_reset(&log);
    klog_str(&log, "[SM8650Perf] ncpu=");
    klog_u32(&log, ncpu);
    if (perf_topology_ready(ncpu)) {
        klog_str(&log, " full 1+3+2+2 topology\r\n");
    } else {
        klog_str(&log, " (<8: holding ceiling, schedutil skipped)\r\n");
    }
    klog_flush(&log, g_PerfLogPath);
}

/* Sample real per-CPU utilization via a 4x25ms sliding window (25 ms DVFS responsiveness without
 * 15.6 ms NT clock quantization noise) and run frequency-invariant Linux schedutil:
 *   next_khz = cur_khz * raw_util * 1.25 (with fast saturation ramp & smooth PELT-like decay),
 * reading settled EPSS_REG_DOMAIN_STATE BEFORE voting the next level so LMh telemetry is real. */
static void update_schedutil_epss(PERF_EXT *ext) {
    update_wake_boost(ext);
    if (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0) {
        /* Strict display-off idle floor: keep ALL 5 domains pinned to LUT
         * index 0 regardless of background load; no schedutil scaling. */
        for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
            if (ext->lut_count[d] == 0U) continue;
            ext->ema_khz[d] = ext->lut_khz[d][0];
            if (ext->current_level[d] != 0U) vote_epss_level(ext, d, 0U);
        }
        if (ext->lut_count[0] > 0U && ext->current_level[0] != 0U) {
            vote_epss_level(ext, 0U, perf_display_off_idle_idx(PERF_DOMAIN_L3));
        }
        ext->perf_ring_fill = 0U;
        ext->perf_ring_idx = 0U;
        ext->applied_pct = effective_ceiling_pct(ext, PERF_DOMAIN_A720H);
        return;
    }
    SYS_PROC_PERF_INFO cur[SM8550_MAX_CPUS];
    ULONG ret_len = 0;
    NTSTATUS st = ZwQuerySystemInformation(SYS_INFO_PROC_PERF, cur, sizeof(cur), &ret_len);
    if (st < 0 || ret_len < sizeof(SYS_PROC_PERF_INFO)) {
        apply_epss_pct(ext);
        return;
    }
    ULONG ncpu = ret_len / sizeof(SYS_PROC_PERF_INFO);
    if (ncpu > SM8550_MAX_CPUS) ncpu = SM8550_MAX_CPUS;
    if (ext->last_ncpu != ncpu) {
        log_topology(ncpu);
        ext->last_ncpu = ncpu;
        ext->perf_ring_fill = 0U;
        ext->perf_ring_idx = 0U;
    }
    if (!perf_topology_ready(ncpu)) {
        /* Early boot / hot-add: never aggregate missing CPUs as 0% utilization,
         * which would pin A720-L / X4 / A720-H to minimum OPP. Hold the ceiling
         * until Windows reports all 8 CPUs, then reseed the ring from scratch. */
        ext->perf_ring_fill = 0U;
        ext->perf_ring_idx = 0U;
        apply_epss_pct(ext);
        for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
            if (ext->lut_count[d] > 0U) ext->ema_khz[d] = ext->lut_khz[d][ext->current_level[d]];
        }
        return;
    }

    if (__atomic_exchange_n(&ext->reset_window, 0, __ATOMIC_ACQ_REL)) ext->perf_ring_fill = 0U;
    if (ext->perf_ring_fill == 0U) {
        for (ULONG s = 0; s < 4U; s++) {
            for (ULONG c = 0; c < ncpu; c++) ext->perf_ring[s][c] = cur[c];
        }
        ext->perf_ring_idx = 1U; /* Slot zero is the baseline until the ring fills. */
        ext->perf_ring_fill = 1U;
        if (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0) {
            /* Screen-off baseline stays at idle OPP; only real background load
             * observed by later ticks may scale clusters back up. */
            for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
                if (ext->lut_count[d] == 0U) continue;
                ext->ema_khz[d] = ext->lut_khz[d][0];
                if (ext->current_level[d] != 0U) vote_epss_level(ext, d, 0U);
            }
            vote_l3_from_clusters(ext);
            ext->applied_pct = effective_ceiling_pct(ext, PERF_DOMAIN_A720H);
        } else {
            apply_epss_pct(ext);
            for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
                if (ext->lut_count[d] > 0U) ext->ema_khz[d] = ext->lut_khz[d][ext->current_level[d]];
            }
        }
        return;
    }

    /* Compare against oldest slot in ring (100 ms window once full) AND previous 25 ms slot for burst detection */
    ULONG oldest_slot = (ext->perf_ring_fill < 4U) ? 0U : ext->perf_ring_idx;
    ULONG prev_slot = (ext->perf_ring_idx + 3U) & 3U;

    ULONG cpu_u[SM8550_MAX_CPUS];
    ULONG cpu_burst[SM8550_MAX_CPUS];
    for (ULONG c = 0; c < SM8550_MAX_CPUS; c++) { cpu_u[c] = 0U; cpu_burst[c] = 0U; }

    for (ULONG c = 0; c < ncpu; c++) {
        int64_t d_idle = cur[c].IdleTime - ext->perf_ring[oldest_slot][c].IdleTime;
        int64_t d_tot  = (cur[c].KernelTime - ext->perf_ring[oldest_slot][c].KernelTime) +
                         (cur[c].UserTime   - ext->perf_ring[oldest_slot][c].UserTime);
        if (d_tot > 0) {
            int64_t d_busy = (d_tot > d_idle) ? (d_tot - d_idle) : 0;
            ULONG pct = (ULONG)(((uint64_t)d_busy * 100ULL) / (uint64_t)d_tot);
            cpu_u[c] = (pct > 100U) ? 100U : pct;
        }
        int64_t b_idle = cur[c].IdleTime - ext->perf_ring[prev_slot][c].IdleTime;
        int64_t b_tot  = (cur[c].KernelTime - ext->perf_ring[prev_slot][c].KernelTime) +
                         (cur[c].UserTime   - ext->perf_ring[prev_slot][c].UserTime);
        if (b_tot > 0) {
            int64_t b_busy = (b_tot > b_idle) ? (b_tot - b_idle) : 0;
            ULONG bpct = (ULONG)(((uint64_t)b_busy * 100ULL) / (uint64_t)b_tot);
            cpu_burst[c] = (bpct > 100U) ? 100U : bpct;
        }
        ext->perf_ring[ext->perf_ring_idx][c] = cur[c];
    }
    ext->perf_ring_idx = (ext->perf_ring_idx + 1U) & 3U;
    if (ext->perf_ring_fill < 4U) ext->perf_ring_fill++;

    /* Aggregate per SM8650 (OPD2404) 1+3+2+2 EPSS topology:
     *   D1 A520   = max(cpu 0..1), D2 A720-L = max(cpu 5..6),
     *   D3 X4     = cpu 7,         D4 A720-H = max(cpu 2..4) */
    ULONG u1 = cpu_u[0], b1 = cpu_burst[0];
    if (cpu_u[1] > u1) u1 = cpu_u[1];
    if (cpu_burst[1] > b1) b1 = cpu_burst[1];

    ULONG u4 = cpu_u[2], b4 = cpu_burst[2];
    for (ULONG c = 3; c <= 4; c++) {
        if (cpu_u[c] > u4) u4 = cpu_u[c];
        if (cpu_burst[c] > b4) b4 = cpu_burst[c];
    }

    ULONG u2 = cpu_u[5], b2 = cpu_burst[5];
    if (cpu_u[6] > u2) u2 = cpu_u[6];
    if (cpu_burst[6] > b2) b2 = cpu_burst[6];

    ULONG u3 = cpu_u[7], b3 = cpu_burst[7];
    ULONG u0 = u1;
    if (u2 > u0) u0 = u2;
    if (u3 > u0) u0 = u3;
    if (u4 > u0) u0 = u4;

    ULONG cl_burst[PERF_DOMAINS] = { 0U, b1, b2, b3, b4 };
    ext->cluster_util[0] = u0;
    ext->cluster_util[1] = u1;
    ext->cluster_util[2] = u2;
    ext->cluster_util[3] = u3;
    ext->cluster_util[4] = u4;
    ext->applied_pct = effective_ceiling_pct(ext, PERF_DOMAIN_A720H);

    ULONG profile = __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE);
    for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
        if (ext->lut_count[d] == 0U) continue;
        ULONG best = ext->best_requestable[d];
        ULONG max_idx = compute_domain_max_idx(ext, d, effective_ceiling_pct(ext, d));

        ULONG cur_khz = ext->lut_khz[d][ext->current_level[d]];

        /* Mainline Linux frequency-invariant schedutil:
         *   effective_util = (cur_khz / max_khz) * raw_busy  =>  next_khz = cur_khz * raw_busy * 1.25.
         * Profile 0 uses a gentler 1.15x ramp, >=95% saturation and faster EMA release.
         * Clamp BOTH next_khz and existing ema_khz to cap_khz BEFORE smoothing so step_up
         * never overshoots past max_khz and delays downclocking! */
        ULONG max_khz = ext->lut_khz[d][best];
        ULONG cap_khz = ext->lut_khz[d][max_idx];
        ULONG raw_u = ext->cluster_util[d];
        /* Upward: accept a >=75% 25ms burst immediately. Downward: track a newer
         * 25ms sample that is already lighter than the 100ms average, so light
         * load falls back within 1-2 ticks instead of lingering for a full window. */
        ULONG eff_u = perf_burst_blend_util(raw_u, cl_burst[d]);
        ULONG next_khz = perf_schedutil_next_khz_profile(profile, cur_khz, max_khz, cap_khz, eff_u);
        if (ext->ema_khz[d] > cap_khz) ext->ema_khz[d] = cap_khz;
        ext->ema_khz[d] = perf_ema_update_profile(profile, ext->ema_khz[d], next_khz, eff_u);

        ULONG target_idx = 0U;
        for (ULONG i = 0U; i <= max_idx && i < ext->lut_count[d]; i++) {
            target_idx = i;
            if (ext->lut_khz[d][i] >= ext->ema_khz[d]) break;
        }
        if (target_idx > max_idx) target_idx = max_idx;

        observe_epss(ext, d, target_idx, eff_u);
        if (target_idx != ext->current_level[d]) {
            vote_epss_level(ext, d, target_idx);
        }
    }

    /* Mainline sm8650.dtsi epss_l3 interconnect: driven strictly by active A520/A720/X4 OPPs */
    vote_l3_from_clusters(ext);
}

static void sample_and_log(PERF_EXT *ext) {
    LONG peak = ext->max_temp_mc;
    ULONG profile = __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE);
    const CPU_THERMAL_PROFILE *p = cpu_thermal_profile(profile);
    ULONG zone = ext->thermal_zone;

    klog_str(&g_PerfLog, "[SM8550Perf] Tmax=");
    klog_u32(&g_PerfLog, (uint32_t)(peak / 1000));
    klog_str(&g_PerfLog, "C cool=");
    klog_u32(&g_PerfLog, ext->cluster_cool_st[1]); klog_str(&g_PerfLog, "/");
    klog_u32(&g_PerfLog, ext->cluster_cool_st[2]); klog_str(&g_PerfLog, "/");
    klog_u32(&g_PerfLog, ext->cluster_cool_st[3]); klog_str(&g_PerfLog, "/");
    klog_u32(&g_PerfLog, ext->cluster_cool_st[4]);
    klog_str(&g_PerfLog, " z=");
    klog_u32(&g_PerfLog, zone);
    klog_str(&g_PerfLog, " profile="); klog_u32(&g_PerfLog, profile);
    klog_str(&g_PerfLog, " trips="); klog_u32(&g_PerfLog, p->trip0_mc / 1000);
    klog_str(&g_PerfLog, "/"); klog_u32(&g_PerfLog, p->trip1_mc / 1000);
    klog_str(&g_PerfLog, " pwr=");
    if (__atomic_load_n(&ext->on_battery, __ATOMIC_ACQUIRE)) {
        klog_str(&g_PerfLog, __atomic_load_n(&ext->power_saver, __ATOMIC_ACQUIRE) ? "DC+saver" : "DC");
    } else {
        klog_str(&g_PerfLog, "AC");
    }
    klog_str(&g_PerfLog, " pct="); klog_u32(&g_PerfLog, effective_ceiling_pct(ext, PERF_DOMAIN_A720H));
    klog_str(&g_PerfLog, " bias="); klog_i32(&g_PerfLog, effective_trip_bias_mc(ext) / 1000);
    for (uint32_t d = 0; d < PERF_DOMAINS; d++) {
        klog_str(&g_PerfLog, " D");
        klog_u32(&g_PerfLog, d);
        klog_str(&g_PerfLog, "=");
        klog_u32(&g_PerfLog, ext->lut_count[d] ? (ext->lut_khz[d][ext->current_level[d]] / 1000U) : 0U);
        klog_str(&g_PerfLog, "MHz(");
        klog_u32(&g_PerfLog, ext->cluster_util[d]);
        klog_str(&g_PerfLog, "%)");
        if (d > 0U && ext->lmh_hw_khz[d] > 0U && ext->lut_count[d] > 0U &&
            ext->lmh_hw_khz[d] + 50000U < ext->lut_khz[d][ext->current_level[d]]) {
            klog_str(&g_PerfLog, "[lmh=");
            klog_u32(&g_PerfLog, ext->lmh_hw_khz[d] / 1000U);
            klog_str(&g_PerfLog, "]");
        }
    }
    if (ext->wdt_armed) {
        klog_str(&g_PerfLog, " wdt=armed(hard)");
    }
    klog_str(&g_PerfLog, "\r\n");
    klog_flush(&g_PerfLog, g_PerfLogPath);
}

/* Guard SM8550 PCIe0 GIC_MSI_FRAME (0x17110000) SPIs 800..831 (WCN7850 Wi-Fi 7).
 * Single 32-bit GICD word (reg index 25 = 800..831): 3 MMIO reads (<1 us) when healthy.
 * If any enabled MSI SPI stays (en=1, pend=1, act=0) across 2 consecutive ticks (>=25 ms),
 * heal that single edge-triggered SPI so WCN7850 REO/TX/MHI rings never wedge permanently. */
static void guard_pcie0_msi_spis(PERF_EXT *ext) {
    if (!ext || !ext->gicd_va) return;
    const uint32_t reg = (800U >> 5) * 4U; /* 25 * 4 = 0x64 -> SPIs 800..831 */
    uint32_t en   = mmio_read32(ext->gicd_va, 0x0100U + reg);
    uint32_t pend = mmio_read32(ext->gicd_va, 0x0200U + reg);
    uint32_t act  = mmio_read32(ext->gicd_va, 0x0300U + reg);
    uint32_t cand = en & pend & ~act;
    uint32_t stuck = cand & ext->msi_prev_pend;
    if (stuck != 0U) {
        for (uint32_t b = 0U; b < 32U; b++) {
            if (stuck & (1U << b)) {
                sm8550_gic_msi_heal_stuck(ext->gicd_va, 800U + b);
                __atomic_fetch_add(&ext->msi_heal_count, 1U, __ATOMIC_RELAXED);
            }
        }
    }
    ext->msi_prev_pend = cand & ~stuck;
}

static VOID NTAPI ThermalMonitorThread(PVOID Context) {
    PERF_EXT *ext = (PERF_EXT *)Context;
    LARGE_INTEGER interval;
    uint32_t ticks = 0;
    ULONG sampled_profile = 0U;
    int32_t sampled_bias = 0;
    PVOID wait_objs[2] = { &ext->stop_ev, &ext->wake_ev };

    while (__atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) == 0) {
        BOOLEAN in_s0ix = (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) != 0);
        BOOLEAN disp_off = (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0);
        if (in_s0ix) {
            /* Modern Standby (LPE=1): park EPSS at level 0 before sleeping. */
            for (uint32_t d = 0; d < PERF_DOMAINS; d++) {
                if (ext->lut_count[d] > 0U && ext->current_level[d] != 0U) {
                    vote_epss_level(ext, d, 0U);
                }
            }
        }
        /* True S0ix waits infinitely (0 Hz wakeups) until wake_ev or stop_ev.
         * Screen-off active S0 relaxes the tick to 500 ms once every cluster is
         * at idle OPP (250 ms while a background cluster is still above idle),
         * and keeps the PCIe0 MSI guard alive under the strict idle floor. */
        LARGE_INTEGER *cur_iv = NULL;
        if (!in_s0ix) {
            ULONG tick_ms = PERF_TICK_ACTIVE_MS;
            if (disp_off) {
                int any_busy = 0;
                for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
                    if (ext->lut_count[d] > 0U && ext->current_level[d] != 0U) {
                        any_busy = 1;
                        break;
                    }
                }
                tick_ms = perf_off_tick_ms(any_busy);
            }
            interval.QuadPart = -(LONGLONG)tick_ms * 10000LL;
            cur_iv = &interval;
        }
        NTSTATUS wt = KeWaitForMultipleObjects(2U, wait_objs, 1U /*WaitAny*/, 0, 0, FALSE, cur_iv, NULL);
        (void)wt; /* wake_ev is an auto-reset SynchronizationEvent: never treat it as exit */
        if (__atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) != 0) {
            break;
        }
        if (!ext->started) {
            continue;
        }
        if (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) != 0) {
            continue; /* parked above; wait on wake_ev at 0 Hz */
        }
        update_wake_boost(ext);
        guard_pcie0_msi_spis(ext);
        ticks++;
        ULONG prev_cool = ext->cluster_cool_st[1] + ext->cluster_cool_st[2] + ext->cluster_cool_st[3] + ext->cluster_cool_st[4];
        /* Poll 15 CPU thermal zones every 100 ms when hot (>=80C or cooling active), else every 500 ms */
        ULONG therm_mod = (ext->max_temp_mc >= 80000 || prev_cool > 0U) ? 4U : 20U;
        ULONG profile = __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE);
        int32_t bias = effective_trip_bias_mc(ext);
        if (profile != sampled_profile || bias != sampled_bias || (ticks % therm_mod) == 1U) {
            ext->max_temp_mc = update_cluster_stepwise_thermal(ext, profile, bias);
            sampled_profile = profile;
            sampled_bias = bias;
        }

        update_schedutil_epss(ext);

        ULONG cur_cool = ext->cluster_cool_st[1] + ext->cluster_cool_st[2] + ext->cluster_cool_st[3] + ext->cluster_cool_st[4];
#if PERF_VERBOSE_LOG
        if ((cur_cool != prev_cool) || (ticks % 400U) == 0U) { /* Log on cooling change or every 10s */
            sample_and_log(ext);
        }
#else
        (void)cur_cool; (void)prev_cool;
#endif
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void log_sleep_snapshot(PERF_EXT *ext, const char *tag, BOOLEAN with_delta) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    PERF_SLEEP_OUT o;
    fill_sleep_out(ext, &o);
    klog_str(&g_SleepLog, "[S0ix] ");
    klog_str(&g_SleepLog, tag);
    klog_str(&g_SleepLog, " aosd="); klog_u32(&g_SleepLog, o.aosd_count);
    klog_str(&g_SleepLog, " cxsd="); klog_u32(&g_SleepLog, o.cxsd_count);
    klog_str(&g_SleepLog, " ddr=");  klog_u32(&g_SleepLog, o.ddr_count);
    if (with_delta) {
        klog_str(&g_SleepLog, " daosd="); klog_u32(&g_SleepLog, o.aosd_count - ext->enter_aosd);
        klog_str(&g_SleepLog, " dcxsd="); klog_u32(&g_SleepLog, o.cxsd_count - ext->enter_cxsd);
        klog_str(&g_SleepLog, " dddr=");  klog_u32(&g_SleepLog, o.ddr_count - ext->enter_ddr);
    }
    klog_str(&g_SleepLog, " disp=");
    klog_u32(&g_SleepLog, __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0 ? 1U : 0U);
    klog_str(&g_SleepLog, " bat=");
    klog_u32(&g_SleepLog, __atomic_load_n(&ext->on_battery, __ATOMIC_ACQUIRE) != 0 ? 1U : 0U);
    klog_str(&g_SleepLog, " saver=");
    klog_u32(&g_SleepLog, __atomic_load_n(&ext->power_saver, __ATOMIC_ACQUIRE) != 0 ? 1U : 0U);
    klog_str(&g_SleepLog, " pct="); klog_u32(&g_SleepLog, effective_ceiling_pct(ext, PERF_DOMAIN_A720H));
    klog_str(&g_SleepLog, " tmax="); klog_u32(&g_SleepLog, (uint32_t)(ext->max_temp_mc / 1000));
    klog_str(&g_SleepLog, " pdc_en="); klog_u32(&g_SleepLog, o.pdc_enabled_count);
    klog_str(&g_SleepLog, " pin1="); klog_hex32(&g_SleepLog, o.pdc_pin1_cfg);
    klog_str(&g_SleepLog, " rsc="); klog_hex32(&g_SleepLog, o.rsc_solver_cfg);
    klog_str(&g_SleepLog, " last_ms="); klog_u32(&g_SleepLog, o.last_standby_ms);
    klog_str(&g_SleepLog, "\r\n");
    klog_flush(&g_SleepLog, g_SleepLogPath);
}

static void log_disp_event(PERF_EXT *ext, const char *tag) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    klog_str(&g_SleepLog, "[Disp] ");
    klog_str(&g_SleepLog, tag);
    klog_str(&g_SleepLog, " pct="); klog_u32(&g_SleepLog, effective_ceiling_pct(ext, PERF_DOMAIN_A720H));
    klog_str(&g_SleepLog, " s0ix=");
    klog_u32(&g_SleepLog, __atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) != 0 ? 1U : 0U);
    klog_str(&g_SleepLog, " tmax="); klog_u32(&g_SleepLog, (uint32_t)(ext->max_temp_mc / 1000));
    klog_str(&g_SleepLog, "\r\n");
    klog_flush(&g_SleepLog, g_SleepLogPath);
}

static void log_power_mode(PERF_EXT *ext, const char *tag) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    static WINSHENG_KLOG log;
    klog_reset(&log);
    klog_str(&log, "[Power] ");
    klog_str(&log, tag);
    klog_str(&log, " bat=");
    klog_u32(&log, __atomic_load_n(&ext->on_battery, __ATOMIC_ACQUIRE) != 0 ? 1U : 0U);
    klog_str(&log, " saver=");
    klog_u32(&log, __atomic_load_n(&ext->power_saver, __ATOMIC_ACQUIRE) != 0 ? 1U : 0U);
    klog_str(&log, " pct="); klog_u32(&log, effective_ceiling_pct(ext, PERF_DOMAIN_A720H));
    klog_str(&log, " bias_c="); klog_i32(&log, effective_trip_bias_mc(ext) / 1000);
    klog_str(&log, "\r\n");
    klog_flush(&log, g_PerfLogPath);
}

/* Immediately trim any cluster above the new mode ceiling; upward headroom is
 * released lazily by the governor on demand (no full-max spike on AC plug-in). */
static void clamp_epss_to_ceiling(PERF_EXT *ext) {
    if (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) != 0 ||
        __atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) != 0) return;
    update_wake_boost(ext);
    for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
        if (ext->lut_count[d] == 0U) continue;
        ULONG max_idx = compute_domain_max_idx(ext, d, effective_ceiling_pct(ext, d));
        ULONG cap_khz = ext->lut_khz[d][max_idx];
        if (ext->ema_khz[d] > cap_khz) ext->ema_khz[d] = cap_khz;
        if (ext->current_level[d] > max_idx) vote_epss_level(ext, d, max_idx);
    }
    vote_l3_from_clusters(ext);
    ext->applied_pct = effective_ceiling_pct(ext, PERF_DOMAIN_A720H);
}

static void power_mode_changed(PERF_EXT *ext, const char *tag) {
    if (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) == 0) {
        clamp_epss_to_ceiling(ext);
        KeSetEvent(&ext->wake_ev, 0, FALSE);
    }
    log_power_mode(ext, tag);
}

/* Screen-off active S0 (LPE=0): pin all 5 domains (4 CPU clusters + L3) to
 * their lowest safe idle OPP and disable wake-boost timers; the worker relaxes
 * to its 500 ms idle tick while keeping the PCIe0 MSI guard alive. */
static NTSTATUS DisplayStateCb(const void *SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    PERF_EXT *ext = (PERF_EXT *)Context;
    if (!ext || !ext->started || !Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    ULONG dispState = *(const ULONG *)Value; /* 0 = Off, 1 = On, 2 = Dimmed */
    if (dispState == 0U) {
        if (__atomic_exchange_n(&ext->display_off, 1, __ATOMIC_ACQ_REL) == 0) {
            clear_wake_boost(ext);
            __atomic_store_n(&ext->reset_window, 1, __ATOMIC_RELEASE);
            if (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) == 0) {
                drop_clusters_to_idle(ext);
                KeSetEvent(&ext->wake_ev, 0, FALSE);
            }
            log_disp_event(ext, "OFF");
        }
    } else {
        if (__atomic_exchange_n(&ext->display_off, 0, __ATOMIC_ACQ_REL) != 0) {
            if (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) == 0) {
                /* Release the strict idle floor immediately and arm a crisp 1.2 s
                 * tapered wake boost for instant lockscreen / unlock responsiveness. */
                arm_wake_boost(ext);
                __atomic_store_n(&ext->reset_window, 1, __ATOMIC_RELEASE);
                apply_epss_pct(ext);
                KeSetEvent(&ext->wake_ev, 0, FALSE);
            }
            log_disp_event(ext, "ON");
        }
    }
    return STATUS_SUCCESS;
}

/* GUID_LOW_POWER_EPOCH: true Modern Standby DRIPS entry/exit. */
static NTSTATUS LpeStateCb(const void *SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    PERF_EXT *ext = (PERF_EXT *)Context;
    if (!ext || !ext->started || !Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    LONG lpe = (*(const ULONG *)Value != 0U) ? 1L : 0L;
    if (lpe) {
        if (__atomic_exchange_n(&ext->in_standby, 1L, __ATOMIC_ACQ_REL) == 0) {
            LARGE_INTEGER freq;
            LARGE_INTEGER now = KeQueryPerformanceCounter(&freq);
            clear_wake_boost(ext);
            ext->standby_entries++;
            ext->standby_enter_qpc = now.QuadPart;
            PERF_SLEEP_OUT snap;
            fill_sleep_out(ext, &snap);
            ext->enter_aosd = snap.aosd_count;
            ext->enter_cxsd = snap.cxsd_count;
            ext->enter_ddr  = snap.ddr_count;
            for (uint32_t d = 0; d < PERF_DOMAINS; d++) {
                if (ext->lut_count[d] > 0U) vote_epss_level(ext, d, 0U);
            }
            log_sleep_snapshot(ext, "ENTER", FALSE);
            KeSetEvent(&ext->wake_ev, 0, FALSE);
        }
    } else {
        if (__atomic_exchange_n(&ext->in_standby, 0L, __ATOMIC_ACQ_REL) != 0) {
            LARGE_INTEGER freq;
            LARGE_INTEGER now = KeQueryPerformanceCounter(&freq);
            ext->standby_exits++;
            if (freq.QuadPart > 0 && now.QuadPart >= ext->standby_enter_qpc) {
                ext->last_standby_ms = (ULONG)(((uint64_t)(now.QuadPart - ext->standby_enter_qpc) * 1000ULL) / (uint64_t)freq.QuadPart);
            }
            __atomic_store_n(&ext->reset_window, 1, __ATOMIC_RELEASE);
            if (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) == 0) {
                arm_wake_boost(ext); /* display already on: keep wake boost on LPE exit */
                /* Restore EPSS immediately respecting cooling + per-domain DC/display ceilings */
                apply_epss_pct(ext);
            } else {
                drop_clusters_to_idle(ext); /* screen still off: stay at idle OPP */
            }
            KeSetEvent(&ext->wake_ev, 0, FALSE);
            log_sleep_snapshot(ext, "EXIT", TRUE);
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS AcDcStateCb(const void *SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    PERF_EXT *ext = (PERF_EXT *)Context;
    if (!ext || !ext->started || !Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    LONG bat = (*(const ULONG *)Value != 0U) ? 1L : 0L; /* 0=AC, 1=DC, 2=hot */
    if (__atomic_exchange_n(&ext->on_battery, bat, __ATOMIC_ACQ_REL) != bat) {
        power_mode_changed(ext, "ACDC");
    }
    return STATUS_SUCCESS;
}

static NTSTATUS PowerSavingCb(const void *SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    PERF_EXT *ext = (PERF_EXT *)Context;
    if (!ext || !ext->started || !Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    LONG ps = (*(const ULONG *)Value != 0U) ? 1L : 0L;
    if (__atomic_exchange_n(&ext->power_saver, ps, __ATOMIC_ACQ_REL) != ps) {
        power_mode_changed(ext, "SAVER");
    }
    return STATUS_SUCCESS;
}

static void profile_log_error(const char *operation, NTSTATUS status) {
    static WINSHENG_KLOG log;
    klog_str(&log, "[SM8550Perf] ThermalProfile ");
    klog_str(&log, operation);
    klog_str(&log, " failed status=");
    klog_hex32(&log, (uint32_t)status);
    klog_str(&log, "\r\n");
    klog_flush(&log, g_PerfLogPath);
}

/* Use a kernel handle even when SET runs in the control center's process. */
static NTSTATUS profile_registry(BOOLEAN write, ULONG *profile) {
    UNICODE_STRING path, name;
    OBJECT_ATTRIBUTES oa = {
        .Length = sizeof(oa),
        .RootDirectory = NULL,
        .ObjectName = &path,
        .Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
        .SecurityDescriptor = NULL,
        .SecurityQualityOfService = NULL
    };
    HANDLE key = NULL;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\SM8550Perf\\Parameters");
    RtlInitUnicodeString(&name, L"ThermalProfile");
    NTSTATUS st = write ? ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0, NULL, 0, NULL)
                        : ZwOpenKey(&key, KEY_QUERY_VALUE, &oa);
    if (!NT_SUCCESS(st)) return st;

    if (write) {
        st = ZwSetValueKey(key, &name, 0, REG_DWORD, profile, sizeof(*profile));
    } else {
        struct { ULONG title_index, type, data_length, data; } value;
        ULONG length;
        st = ZwQueryValueKey(key, &name, 2U /* KeyValuePartialInformation */, &value, sizeof(value), &length);
        if (NT_SUCCESS(st)) {
            if (length != sizeof(value) || value.type != REG_DWORD ||
                value.data_length != sizeof(ULONG) || value.data > 2U) {
                st = STATUS_INVALID_PARAMETER;
            } else {
                *profile = value.data;
            }
        }
    }
    ZwClose(key);
    return st;
}

static void profile_publish(PERF_EXT *ext) {
    if (!ext->profile_pub) return;
    /* A simultaneous SET may finish notifying while a resync is in flight.
     * Re-send the latest value if that happened, without blocking the callback. */
    ULONG profile;
    do {
        profile = __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE);
        ExNotifyCallback(ext->profile_pub, (PVOID)(ULONG_PTR)(0x54480000U | profile), NULL);
    } while (profile != __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE));
}

static VOID NTAPI profile_request(PVOID context, PVOID arg1, PVOID arg2) {
    (void)arg2;
    if ((ULONG_PTR)arg1 == 0x54485251U) profile_publish((PERF_EXT *)context);
}

static void profile_start(PERF_EXT *ext) {
    ULONG profile = 0U;
    NTSTATUS st = profile_registry(FALSE, &profile);
    if (!NT_SUCCESS(st)) profile_log_error("read (using Conservative)", st);
    __atomic_store_n(&ext->thermal_profile, profile, __ATOMIC_RELEASE);
    apply_epss_pct(ext); /* Immediately honor stored profile's all-domain caps. */

    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa = {
        .Length = sizeof(oa),
        .RootDirectory = NULL,
        .ObjectName = &name,
        .Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT,
        .SecurityDescriptor = NULL,
        .SecurityQualityOfService = NULL
    };
    RtlInitUnicodeString(&name, L"\\Callback\\WinShengThermalProfile");
    st = ExCreateCallback(&ext->profile_pub, &oa, TRUE, TRUE);
    if (!NT_SUCCESS(st)) {
        profile_log_error("publisher", st);
        return;
    }
    RtlInitUnicodeString(&name, L"\\Callback\\WinShengThermalProfileReq");
    st = ExCreateCallback(&ext->profile_req, &oa, TRUE, TRUE);
    if (NT_SUCCESS(st)) {
        ext->profile_req_reg = ExRegisterCallback(ext->profile_req, profile_request, ext);
        if (!ext->profile_req_reg) st = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(st)) profile_log_error("resync registration", st);
    profile_publish(ext); /* GPU may already be listening. */
}

static NTSTATUS profile_set(PERF_EXT *ext, ULONG profile) {
    if (profile > 2U) return STATUS_INVALID_PARAMETER;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&ext->profile_lock, 0, 0, FALSE, NULL);
    NTSTATUS st = STATUS_INVALID_DEVICE_STATE;
    if (ext->started && !__atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE)) {
        st = profile_registry(TRUE, &profile);
        if (!NT_SUCCESS(st)) {
            profile_log_error("write", st);
        } else if (__atomic_exchange_n(&ext->thermal_profile, profile, __ATOMIC_ACQ_REL) != profile) {
            if (!__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE)) {
                /* Trim any cluster/L3 above the new profile ceiling right now
                 * (microseconds) and wake the worker for full re-evaluation. */
                clamp_epss_to_ceiling(ext);
                KeSetEvent(&ext->wake_ev, 0, FALSE);
            }
            profile_publish(ext);
        }
    }
    KeSetEvent(&ext->profile_lock, 0, FALSE);
    return st;
}

static void profile_stop(PERF_EXT *ext) {
    KeWaitForSingleObject(&ext->profile_lock, 0, 0, FALSE, NULL);
    if (ext->profile_req_reg) {
        ExUnregisterCallback(ext->profile_req_reg);
        ext->profile_req_reg = NULL;
    }
    if (ext->profile_req) {
        ObDereferenceObject(ext->profile_req);
        ext->profile_req = NULL;
    }
    if (ext->profile_pub) {
        ObDereferenceObject(ext->profile_pub);
        ext->profile_pub = NULL;
    }
    KeSetEvent(&ext->profile_lock, 0, FALSE);
}

static void perf_cleanup_hw(PERF_EXT *ext) {
    __atomic_store_n(&ext->stopping, 1, __ATOMIC_RELEASE);
    ext->started = FALSE;
    /* Unregister all power-setting callbacks before unmapping any MMIO. */
    if (ext->disp_reg)  { PoUnregisterPowerSettingCallback(ext->disp_reg);  ext->disp_reg  = NULL; }
    if (ext->lpe_reg)   { PoUnregisterPowerSettingCallback(ext->lpe_reg);   ext->lpe_reg   = NULL; }
    if (ext->acdc_reg)  { PoUnregisterPowerSettingCallback(ext->acdc_reg);  ext->acdc_reg  = NULL; }
    if (ext->saver_reg) { PoUnregisterPowerSettingCallback(ext->saver_reg); ext->saver_reg = NULL; }
    profile_stop(ext);
    if (ext->thermal_thread) {
        KeSetEvent(&ext->stop_ev, 0, FALSE);
        KeSetEvent(&ext->wake_ev, 0, FALSE);
        KeWaitForSingleObject(ext->thermal_thread, 0, 0, FALSE, NULL);
        ObDereferenceObject(ext->thermal_thread);
        ext->thermal_thread = NULL;
    }
    if (ext->rsc_va)   { MmUnmapIoSpace((PVOID)ext->rsc_va, SZ_APPS_RSC_DRV2); ext->rsc_va = NULL; }
    if (ext->pdc_va)   { MmUnmapIoSpace((PVOID)ext->pdc_va, SZ_PDC_DRV2); ext->pdc_va = NULL; }
    if (ext->stats_va) { MmUnmapIoSpace((PVOID)ext->stats_va, SZ_RPMH_STATS); ext->stats_va = NULL; }
    if (ext->gicd_va)  { MmUnmapIoSpace((PVOID)ext->gicd_va, SM8550_SZ_GICD); ext->gicd_va = NULL; }
    for (uint32_t i = 0; i < PERF_DOMAINS; i++) {
        if (ext->epss_va[i]) { MmUnmapIoSpace((PVOID)ext->epss_va[i], SM8550_SZ_EPSS_DOMAIN); ext->epss_va[i] = NULL; }
    }
    for (uint32_t i = 0; i < 3; i++) {
        if (ext->tsens_va[i]) { MmUnmapIoSpace((PVOID)ext->tsens_va[i], SM8550_SZ_TSENS_TM); ext->tsens_va[i] = NULL; }
    }
}

static NTSTATUS PerfPower(PDEVICE_OBJECT Dev, PIRP Irp) {
    PERF_EXT *ext = (PERF_EXT *)Dev->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->lower_dev, Irp);
}

static NTSTATUS PerfSysCtrl(PDEVICE_OBJECT Dev, PIRP Irp) {
    PERF_EXT *ext = (PERF_EXT *)Dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->lower_dev, Irp);
}

static NTSTATUS PerfPnp(PDEVICE_OBJECT Dev, PIRP Irp) {
    PERF_EXT *ext = (PERF_EXT *)Dev->DeviceExtension;
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    UCHAR minor = sl->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = STATUS_INSUFFICIENT_RESOURCES;
        if (IoForwardIrpSynchronously(ext->lower_dev, Irp)) {
            st = Irp->IoStatus.Status;
            if (NT_SUCCESS(st) && !ext->started) {
                static const uint64_t epss_pa[PERF_DOMAINS] = {
                    SM8550_PA_EPSS_L3,        /* 0x17D90000 L3 interconnect */
                    SM8550_PA_EPSS_SILVER,    /* 0x17D91000 D1 A520   cpu0..1 */
                    SM8550_PA_EPSS_GOLD,      /* 0x17D92000 D2 A720-L cpu5..6 */
                    SM8550_PA_EPSS_GOLD2,     /* 0x17D93000 D3 X4     cpu7 */
                    SM8550_PA_EPSS_GOLD_PLUS  /* 0x17D94000 D4 A720-H cpu2..4 */
                };
                static const uint64_t tsens_pa[3] = {
                    SM8550_PA_TSENS0_TM, SM8550_PA_TSENS1_TM, SM8550_PA_TSENS2_TM
                };
                for (uint32_t i = 0; i < PERF_DOMAINS; i++) {
                    PHYSICAL_ADDRESS pa; pa.QuadPart = (LONGLONG)epss_pa[i];
                    ext->epss_va[i] = MmMapIoSpace(pa, SM8550_SZ_EPSS_DOMAIN, MmNonCached);
                }
                for (uint32_t i = 0; i < 3; i++) {
                    PHYSICAL_ADDRESS pa; pa.QuadPart = (LONGLONG)tsens_pa[i];
                    ext->tsens_va[i] = MmMapIoSpace(pa, SM8550_SZ_TSENS_TM, MmNonCached);
                }
                {
                    PHYSICAL_ADDRESS pa;
                    pa.QuadPart = (LONGLONG)PA_RPMH_STATS;
                    ext->stats_va = MmMapIoSpace(pa, SZ_RPMH_STATS, MmNonCached);
                    pa.QuadPart = (LONGLONG)PA_PDC_DRV2;
                    ext->pdc_va = MmMapIoSpace(pa, SZ_PDC_DRV2, MmNonCached);
                    pa.QuadPart = (LONGLONG)PA_APPS_RSC_DRV2;
                    ext->rsc_va = MmMapIoSpace(pa, SZ_APPS_RSC_DRV2, MmNonCached);
                    pa.QuadPart = (LONGLONG)SM8550_PA_GICD;
                    ext->gicd_va = MmMapIoSpace(pa, SM8550_SZ_GICD, MmNonCached);
                }
                __atomic_store_n(&ext->stopping, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->in_standby, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->display_off, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->on_battery, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->power_saver, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->wake_boost_start_qpc, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->wake_boost_floor_pct, 0U, __ATOMIC_RELEASE);
                ext->last_ncpu = 0U;
                ext->disp_reg = NULL; ext->lpe_reg = NULL;
                ext->acdc_reg = NULL; ext->saver_reg = NULL;
                ext->reset_window = 1;
                for (size_t i = 0; i < sizeof(ext->report); i++) ((uint8_t *)&ext->report)[i] = 0;
                ext->report.version = 2U;
                discover_epss_luts(ext);
                ext->user_ceiling_pct = 100U;
                ext->thermal_zone = 0U;
                apply_epss_pct(ext);
                {
                    uint64_t wdt_st = 0;
                    uint64_t rc = gunyah_wdt_smc(GH_WDT_STATUS_SMC, &wdt_st);
                    if (rc == 0ULL && (wdt_st & 1ULL) != 0ULL) {
                        ext->wdt_armed = TRUE;
                    }
                }
                KeInitializeEvent(&ext->stop_ev, 0 /*NotificationEvent*/, FALSE);
                KeInitializeEvent(&ext->wake_ev, 1 /*SynchronizationEvent*/, FALSE);
                profile_start(ext);
                /* Seed the boot log before handing the zone state to its sole writer. */
                ext->max_temp_mc = update_cluster_stepwise_thermal(ext, ext->thermal_profile, 0);
                klog_str(&g_PerfLog, "[SM8550Perf] v2.5.1.0\r\n");
                klog_str(&g_PerfLog, "[SM8650Perf] D1=A520(0-1) D2=A720L(5-6) D3=X4(7) D4=A720H(2-4) LUT=");
                for (uint32_t d = 1U; d < PERF_DOMAINS; d++) {
                    if (d > 1U) klog_str(&g_PerfLog, "/");
                    klog_u32(&g_PerfLog, ext->lut_count[d]);
                    klog_str(&g_PerfLog, ":");
                    klog_u32(&g_PerfLog, ext->lut_count[d] ? (ext->lut_khz[d][ext->best_requestable[d]] / 1000U) : 0U);
                }
                klog_str(&g_PerfLog, "MHz\r\n");
                sample_and_log(ext);
                ext->started = TRUE;
                {
                    HANDLE hThread = NULL;
                    if (NT_SUCCESS(PsCreateSystemThread(&hThread, 0x001F03FFU /*THREAD_ALL_ACCESS*/, NULL, NULL, NULL, ThermalMonitorThread, ext))) {
                        PVOID thObj = NULL;
                        if (NT_SUCCESS(ObReferenceObjectByHandle(hThread, 0x001F03FFU, NULL, 0 /*KernelMode*/, &thObj, NULL))) {
                            ext->thermal_thread = thObj;
                        }
                        ZwClose(hThread);
                    }
                }
                NTSTATUS cbd = PoRegisterPowerSettingCallback(Dev, kGuidConsoleDisplayState, DisplayStateCb, ext, &ext->disp_reg);
                NTSTATUS cbl = PoRegisterPowerSettingCallback(Dev, kGuidLowPowerEpoch, LpeStateCb, ext, &ext->lpe_reg);
                NTSTATUS cba = PoRegisterPowerSettingCallback(Dev, kGuidAcDcPowerSource, AcDcStateCb, ext, &ext->acdc_reg);
                NTSTATUS cbs = PoRegisterPowerSettingCallback(Dev, kGuidPowerSavingStatus, PowerSavingCb, ext, &ext->saver_reg);
                klog_str(&g_PerfLog, "[SM8650Perf] callbacks disp="); klog_hex32(&g_PerfLog, (uint32_t)cbd);
                klog_str(&g_PerfLog, " lpe="); klog_hex32(&g_PerfLog, (uint32_t)cbl);
                klog_str(&g_PerfLog, " acdc="); klog_hex32(&g_PerfLog, (uint32_t)cba);
                klog_str(&g_PerfLog, " saver="); klog_hex32(&g_PerfLog, (uint32_t)cbs);
                klog_str(&g_PerfLog, "\r\n");
                klog_flush(&g_PerfLog, g_PerfLogPath);
                log_sleep_snapshot(ext, "BOOT", FALSE);
            }
        }
        Irp->IoStatus.Status = st;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_REMOVE_DEVICE) {
        perf_cleanup_hw(ext);
        IoDeleteSymbolicLink(&g_SymLink);
        PDEVICE_OBJECT lower = ext->lower_dev;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        NTSTATUS st = IoCallDriver(lower, Irp);
        IoDetachDevice(lower);
        IoDeleteDevice(Dev);
        return st;
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL) {
        perf_cleanup_hw(ext);
        Irp->IoStatus.Status = STATUS_SUCCESS;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->lower_dev, Irp);
}

static NTSTATUS PerfDispatch(PDEVICE_OBJECT Dev, PIRP Irp) {
    PERF_EXT *ext = (PERF_EXT *)Dev->DeviceExtension;
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    if (sl->MajorFunction == IRP_MJ_DEVICE_CONTROL && ext->started) {
        ULONG code = sl->Parameters.DeviceIoControl.IoControlCode;
        ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
        ULONG in_len  = sl->Parameters.DeviceIoControl.InputBufferLength;
        if (code == IOCTL_PERF_SET_THERMAL_PROFILE) {
            if (in_len < sizeof(ULONG) || !Irp->AssociatedIrp.SystemBuffer) {
                st = STATUS_INVALID_PARAMETER;
            } else {
                st = profile_set(ext, *(const ULONG *)Irp->AssociatedIrp.SystemBuffer);
            }
        } else if (code == IOCTL_PERF_GET_THERMAL_PROFILE) {
            if (out_len < sizeof(ULONG) || !Irp->AssociatedIrp.SystemBuffer) {
                st = STATUS_BUFFER_TOO_SMALL;
            } else {
                *(ULONG *)Irp->AssociatedIrp.SystemBuffer = __atomic_load_n(&ext->thermal_profile, __ATOMIC_ACQUIRE);
                info = sizeof(ULONG);
            }
        } else if (code == IOCTL_PERF_GET_STATUS && out_len >= sizeof(PERF_STATUS_OUT) && Irp->AssociatedIrp.SystemBuffer) {
#if PERF_VERBOSE_LOG
            sample_and_log(ext);
#endif
            PERF_STATUS_OUT *o = (PERF_STATUS_OUT *)Irp->AssociatedIrp.SystemBuffer;
            o->max_temp_mc = ext->max_temp_mc;
            o->thermal_zone = ext->thermal_zone;
            for (uint32_t d = 0; d < PERF_DOMAINS; d++) {
                o->lut_count[d] = ext->lut_count[d];
                o->current_level[d] = ext->current_level[d];
                o->current_freq_khz[d] = ext->lut_count[d] ? ext->lut_khz[d][ext->current_level[d]] : 0U;
            }
            info = sizeof(PERF_STATUS_OUT);
        } else if (code == IOCTL_PERF_GET_EPSS) {
            if (out_len < sizeof(EPSS_REPORT) || !Irp->AssociatedIrp.SystemBuffer) {
                st = STATUS_BUFFER_TOO_SMALL;
            } else {
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->vote_lock);
                if (epss_active(ext)) {
                    EPSS_REPORT *dst = (EPSS_REPORT *)Irp->AssociatedIrp.SystemBuffer;
                    dst->version = ext->report.version;
                    for (ULONG i = 0; i < PERF_CPU_DOMAINS; i++) dst->cpu[i] = ext->report.cpu[i];
                    info = sizeof(*dst);
                } else {
                    st = STATUS_DEVICE_NOT_READY;
                }
                KeReleaseSpinLock(&ext->vote_lock, irql);
            }
        } else if (code == IOCTL_PERF_GET_SLEEP_STATS && out_len >= sizeof(PERF_SLEEP_OUT) && Irp->AssociatedIrp.SystemBuffer) {
            PERF_SLEEP_OUT *o = (PERF_SLEEP_OUT *)Irp->AssociatedIrp.SystemBuffer;
            fill_sleep_out(ext, o);
            info = sizeof(PERF_SLEEP_OUT);
#define IOCTL_PERF_GET_GIC_SPI      0x80002010UL

        } else if (code == IOCTL_PERF_SET_CEILING && in_len >= sizeof(ULONG) && Irp->AssociatedIrp.SystemBuffer) {
            ULONG pct = *(ULONG *)Irp->AssociatedIrp.SystemBuffer;
            if (pct < 1U) pct = 1U;
            if (pct > 100U) pct = 100U;
            __atomic_store_n(&ext->user_ceiling_pct, pct, __ATOMIC_RELEASE);
            if (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) == 0) {
                KeSetEvent(&ext->wake_ev, 0, FALSE);
            }
        } else if (code == IOCTL_PERF_SET_PRIME_CAP && in_len >= sizeof(ULONG) && Irp->AssociatedIrp.SystemBuffer) {
            ULONG cap_khz = *(ULONG *)Irp->AssociatedIrp.SystemBuffer;
            if (cap_khz > 0U && cap_khz < 595200U) cap_khz = 595200U;
            __atomic_store_n(&ext->prime_cap_khz, cap_khz, __ATOMIC_RELEASE);
            if (__atomic_load_n(&ext->in_standby, __ATOMIC_ACQUIRE) == 0) {
                KeSetEvent(&ext->wake_ev, 0, FALSE);
            }
        } else if (code == IOCTL_PERF_GET_PRIME_CAP && out_len >= sizeof(ULONG) && Irp->AssociatedIrp.SystemBuffer) {
            *(ULONG *)Irp->AssociatedIrp.SystemBuffer = __atomic_load_n(&ext->prime_cap_khz, __ATOMIC_ACQUIRE);
            info = sizeof(ULONG);
        } else if (code == IOCTL_PERF_GET_GIC_SPI && in_len >= 8U && Irp->AssociatedIrp.SystemBuffer) {
            uint32_t base_id = ((const uint32_t *)Irp->AssociatedIrp.SystemBuffer)[0];
            uint32_t count   = ((const uint32_t *)Irp->AssociatedIrp.SystemBuffer)[1];
            if (count > 64U) count = 64U;
            if (out_len < count * sizeof(SM8550_GIC_SPI_INFO)) {
                st = STATUS_BUFFER_TOO_SMALL;
            } else if (!ext->gicd_va) {
                st = STATUS_INSUFFICIENT_RESOURCES;
            } else {
                SM8550_GIC_SPI_INFO *arr = (SM8550_GIC_SPI_INFO *)Irp->AssociatedIrp.SystemBuffer;
                for (uint32_t i = 0; i < count; i++) {
                    (void)sm8550_gic_spi_info(ext->gicd_va, base_id + i, &arr[i]);
                }
                info = count * sizeof(SM8550_GIC_SPI_INFO);
            }
        } else if (code == 0x80002014UL && out_len >= sizeof(ULONG) && Irp->AssociatedIrp.SystemBuffer) {
            *(ULONG *)Irp->AssociatedIrp.SystemBuffer = __atomic_load_n(&ext->msi_heal_count, __ATOMIC_RELAXED);
            info = sizeof(ULONG);
        } else if (out_len >= sizeof(LONG) && Irp->AssociatedIrp.SystemBuffer) {
            *(LONG *)Irp->AssociatedIrp.SystemBuffer = ext->max_temp_mc;
            info = sizeof(LONG);
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
    }
    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS PerfAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT PhysicalDeviceObject) {
    PDEVICE_OBJECT fdo = NULL;
    RtlInitUnicodeString(&g_DevName, L"\\Device\\SM8550Perf");
    RtlInitUnicodeString(&g_SymLink, L"\\DosDevices\\SM8550Perf");
    NTSTATUS st = IoCreateDevice(DriverObject, sizeof(PERF_EXT), &g_DevName, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &fdo);
    if (!NT_SUCCESS(st)) return st;
    PERF_EXT *ext = (PERF_EXT *)fdo->DeviceExtension;
    for (size_t i = 0; i < sizeof(*ext); i++) ((uint8_t *)ext)[i] = 0;
    KeInitializeSpinLock(&ext->vote_lock);
    KeInitializeEvent(&ext->profile_lock, 1 /*SynchronizationEvent*/, TRUE);
    ext->pdo = PhysicalDeviceObject;
    ext->lower_dev = IoAttachDeviceToDeviceStack(fdo, PhysicalDeviceObject);
    if (!ext->lower_dev) { IoDeleteDevice(fdo); return STATUS_UNSUCCESSFUL; }
    IoCreateSymbolicLink(&g_SymLink, &g_DevName);
    fdo->Flags |= DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID PerfUnload(PDRIVER_OBJECT DriverObject) { (void)DriverObject; }

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    (void)RegistryPath;
    DriverObject->DriverUnload = PerfUnload;
    DriverObject->DriverExtension->AddDevice = PerfAddDevice;
    for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) DriverObject->MajorFunction[i] = PerfDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = PerfPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = PerfSysCtrl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = PerfPnp;
    return STATUS_SUCCESS;
}
