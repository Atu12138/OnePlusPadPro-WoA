/*
 * QcomUsb.c - Qualcomm SM8650 USB-C Host Companion for OnePlus Pad Pro (caihong / OPD2404).
 *
 * Hardware-verified against OPD2404 live.dts & live silicon:
 *   - DWC31 @ 0x0A600000 / QSCRATCH @ 0x0A6F8800 (cooperates with Windows urssynopsys.sys + usbxhci.sys)
 *   - SM8650 TCSR CLKREF @ 0x01FF1000 (+0x108 USB3, +0x118 USB2)
 *   - PM8550B eUSB2 Repeater (SPMI v7 PPID 0x7FD): OPD2404 Host tuning {51:0d,53:06,54:04,57:03} + 19.2MHz force
 *   - SNPS eUSB2 HS PHY @ 0x088E3000 + SM8650 QMP USB3-DP Combo PHY @ 0x088E8000 (live CC1/CC2 orientation)
 *   - WCD9395 USBSS D+/D- analog switch & HS equalizer (@ 0x0E on QUP1 SE3 0x00A8C000, 0x415=0xD0)
 *   - Critical SM8650 HS fix: DWC3_GFLADJ (0xC630) = 0x000000A0 (clear REFCLK_LPM_SEL bit 31 so HS 125us
 *     SOF/microframe timing locks to the 30/60MHz UTMI PHY clock instead of drifting on mock_utmi_clk)
 *   - Enforces OPD2404 DWC3 quirks (GCTL.DSBLCLKGTNG+SOFITPSYNC, clear QSCRATCH+0x10/+0x30,
 *     GUSB2PHYCFG SUSPHY/ENBLSLPM, GUCTL1 HS/SS park-mode disable + TX IPGAP linecheck dis,
 *     GUCTL3 split/retry enabled, RMW GFLADJ 30MHz + REFCLK_LPM_SEL=0)
 *   - USB 3.0 Hub Transaction Translator compatibility for USB 1.1/2.0 LS/FS HID receivers
 *     (UGREEN Type-C dock): no HS park-mode pipelining, stable 1ms SOF / split scheduling
 *   - Idle USB PHY LPM power saving (v2.6.3.0): snapshots boot defaults for GUSB2PHYCFG/
 *     GUSB3PIPECTL, applies TT-split SUSPHY/ENBLSLPM clears only while a partner is
 *     attached / CC attach hold is active / DP Alt-Mode owns the PHY, and restores
 *     low-power suspend (USB2 SUSPHY+ENBLSLPM, USB3 PIPE SUSPHY) when unplugged/idle
 *   - USB2 LPM guard hardening + post-D0 resume grace (v2.6.4.0) + Root Hub boot-init
 *     guard & no-empty-port WPR (v2.6.5.0): defer orientation/PIPE3/idle-SUSPHY while
 *     USBHUB3 ports are still PP=0 or PLS=4 (Disabled, 0x280) and never blast WPR on
 *     an empty RxDetect (0x2A0) port, eliminating cold-boot USB\ROOT_HUB30 Code 43.
 *     partner/hub/USB 1.1-2.0 banking U-Key (CCS/PED/PR/WPR/PLS busy or unreadable
 *     ports) holds SUSPHY/ENBLSLPM strictly disabled, and a ~2000 ms grace window
 *     after D0/S0ix resume keeps the PHY active until hub/U-Key link status settles
 *     (eUSB2 repeater/PHY recovery also deferred during the grace); S0ix wake with an
 *     already-attached USB2 hub/U-Key skips destructive SS PORTSC1 WPR when no CC
 *     orientation change occurred; parseable TELEM telemetry written to winsheng_usb.log
 *   - xHCI-guarded SuperSpeed orientation switch (v2.6.3.0): PORTSC1 PP/WPR writes and
 *     PIPE3 soft reset defer/retry while xHCI is resetting, busy, CNR/halted, or a live
 *     SS link is already enabled; DP callback fallback uses DISP_CC DPTX0 clocks
 *   - 0 Hz Modern Standby S0ix support + write-through diagnostics to C:\Users\Public\winsheng_usb.log
 */
#include "win_hid_irq.h"
#include "sm8550_mmio.h"
#include "sm8550_tlmm.h"
#include "sm8550_geni.h"
#include "winsheng_klog.h"
#include "QcomUsbRecoveryPolicy.h"

__declspec(dllimport) NTSTATUS NTAPI KeWaitForMultipleObjects(
    ULONG Count, PVOID Object[], ULONG WaitType, ULONG WaitReason,
    char WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout, PVOID WaitBlockArray);

/* GUID_LOW_POWER_EPOCH & GUID_CONSOLE_DISPLAY_STATE */
static const uint8_t kUsbGuidLowPowerEpoch[16] = {
    0xE0, 0x32, 0xCD, 0x81, 0x33, 0x78, 0xF3, 0x44,
    0x87, 0x37, 0x70, 0x81, 0xF3, 0x8D, 0x1F, 0x70
};
static const uint8_t kUsbGuidConsoleDisplayState[16] = {
    0x56, 0x95, 0xE6, 0x6F, 0x4A, 0x70, 0xA0, 0x47,
    0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47
};

#define PA_TCSR_CLKREF          0x01FF1000ULL  /* SM8650 */
#define PA_EUSB2_PHY            0x088E3000ULL
#define PA_QMP_USB3_PHY         0x088E8000ULL
#define PA_QSCRATCH_PAGE        0x0A6F8000ULL
#define PA_SPMI_CORE            0x0C400000ULL
#define PA_SPMI_CNFG            0x0C42D000ULL
#define PA_SPMI_OBSRVR          0x0C440000ULL
#define PA_SPMI_CHNLS           0x0C500000ULL
#define PA_QUP1_SE3_WCD         0x00A8C000ULL
#define PA_DISP_CC              0x0AF00000ULL
#define SZ_DISP_CC              0x00010000U
/* SM8650 DISP_CC DP0 registers (verified against Adreno750 dp.h / dispcc-sm8550.c) */
#define DISP_CC_MDSS_CORE_GDSCR     0x9000U
#define DISP_CC_MDSS_AHB_CBCR       0x80A4U
#define DISP_CC_MDSS_DPTX0_LINK_CBCR    0x8040U
#define DISP_CC_MDSS_DPTX0_PIXEL0_CBCR  0x8050U
#define DISP_CC_MDSS_DPTX0_AUX_CBCR     0x8058U
#define DP_ALTMODE_MAGIC        0x5AU
#define DP_ALTMODE_REQ_RESYNC   0x5A000001U

#define DWC3_GSNPSID            0xC120U
#define DWC3_GCTL               0xC110U
#define DWC3_GUCTL1             0xC11CU
#define DWC3_GUSB2PHYCFG        0xC200U
#define DWC3_GUSB3PIPECTL       0xC2C0U
#define DWC3_GUCTL3             0xC60CU
#define DWC3_GFLADJ             0xC630U
/* SM8650 vendor DWC31 register 0xD024 bit 10: undocumented USB3 PHY tuning bit
 * carried over from OPD2404 UEFI bring-up (CaihongPcie0Dxe) / Sheng Pcie0Dxe.
 * Kept write-1 with readback verification; no public DWC3 name is known. */
#define DWC3_VENDOR_D024        0xD024U
#define DWC3_VENDOR_D024_BIT10  (1U << 10)

/* DWC3 global register bits (Linux drivers/usb/dwc3/core.h, DWC31/SM8650) */
#define DWC3_GCTL_DSBLCLKGTNG              (1U << 0)
#define DWC3_GCTL_SOFITPSYNC               (1U << 10)
#define DWC3_GUCTL1_PARKMODE_DISABLE_HS    (1U << 16)
#define DWC3_GUCTL1_PARKMODE_DISABLE_SS    (1U << 17)
#define DWC3_GUCTL1_TX_IPGAP_LINECHECK_DIS (1U << 28)
#define DWC3_GUSB2PHYCFG_SUSPHY            (1U << 6)
#define DWC3_GUSB2PHYCFG_ENBLSLPM          (1U << 8)
#define DWC3_GUSB3PIPECTL_SUSPHY           (1U << 17)
#define DWC3_GUSB3PIPECTL_UX_EXIT_PX       (1U << 27)
#define DWC3_GUCTL3_SPLITDISABLE           (1U << 14)
#define DWC3_GUCTL3_USB20_RETRY_DISABLE    (1U << 16)
#define DWC3_GFLADJ_30MHZ_MASK             0x3FU
#define DWC3_GFLADJ_30MHZ_SDBND_SEL        (1U << 7)
#define DWC3_GFLADJ_REFCLK_LPM_SEL         (1U << 23)
#define DWC3_GFLADJ_UTMI_30MHZ             0x000000A0U    /* SDBND_SEL | 0x20 (30MHz), REFCLK_LPM_SEL=0 */

typedef struct { uint16_t off; uint8_t mask, val; } EUSB2_WRITE;
typedef struct { uint16_t off; uint8_t val; } QMP_WRITE;
typedef struct { uint8_t sts, ctl, en, val; BOOLEAN valid; } USB_RPTR;

static const EUSB2_WRITE kOpd2404Eusb2[] = {
    {0x094,0x02,0x02},{0x050,0x02,0x02},{0x054,0x09,0x09},{0x130,0x04,0x04},
    {0x098,0x40,0x00},{0x0B8,0x01,0x01},{0x054,0x70,0x40},{0x05C,0xFF,0xC8},
    {0x060,0x0F,0x00},{0x060,0xF0,0x00},{0x058,0xFE,0x00},{0x068,0xFC,0x20},
    {0x068,0x03,0x01},{0x06C,0x1F,0x10},{0x070,0x07,0x00},{0x06C,0xC0,0x40},
    {0x064,0x10,0x10},{0x07C,0x07,0x00},{0x07C,0x60,0x40},{0x07C,0x18,0x08},
    {0x078,0x38,0x18},{0x078,0xC0,0x00},{0x064,0x0C,0x0C},{0x03C,0x01,0x01},
    {0x054,0x02,0x02},{0x054,0x04,0x00},{0x050,0x02,0x00},{0x064,0x08,0x00},
    {0x094,0x02,0x00},
};

static const QMP_WRITE kOpd2404Qmp[] = {
    {0x1000,0xC0},{0x1004,0x01},{0x1010,0x02},{0x1014,0x16},{0x1018,0x36},{0x101C,0x04},
    {0x1020,0x16},{0x1024,0x41},{0x1028,0x41},{0x102C,0x00},{0x1030,0x55},{0x1034,0x75},
    {0x1038,0x01},{0x103C,0x01},{0x1048,0x25},{0x104C,0x02},{0x1050,0x5C},{0x1054,0x0F},
    {0x1058,0x5C},{0x105C,0x0F},{0x1060,0xC0},{0x1064,0x01},{0x1070,0x02},{0x1074,0x16},
    {0x1078,0x36},{0x1080,0x08},{0x1084,0x1A},{0x1088,0x41},{0x108C,0x00},{0x1090,0x55},
    {0x1094,0x75},{0x1098,0x01},{0x10A8,0x25},{0x10AC,0x02},{0x10BC,0x0A},{0x10C0,0x01},
    {0x10CC,0x62},{0x10D0,0x02},{0x10E8,0x0C},{0x1110,0x1A},{0x1124,0x14},{0x1140,0x04},
    {0x1170,0x20},{0x1174,0x16},{0x11A4,0xB6},{0x11A8,0x4B},{0x11AC,0x37},{0x11B4,0x0C},
    {0x1234,0x00},{0x1238,0x00},{0x123C,0x1F},{0x1240,0x09},{0x1284,0xF5},{0x128C,0x3F},
    {0x1290,0x3F},{0x1294,0x5F},{0x12A4,0x12},{0x12E4,0x21},{0x1408,0x0A},{0x1414,0x06},
    {0x1430,0x2F},{0x1434,0x7F},{0x143C,0xFF},{0x1440,0x0F},{0x1444,0x99},{0x144C,0x08},
    {0x1450,0x08},{0x1454,0x00},{0x1458,0x0A},{0x1460,0xA0},{0x14D4,0x54},{0x14D8,0x0F},
    {0x14DC,0x13},{0x14EC,0x0F},{0x14F0,0x4A},{0x14F4,0x0A},{0x14F8,0x07},{0x14FC,0x00},
    {0x1510,0x47},{0x151C,0x04},{0x1524,0x0E},{0x155C,0x3F},{0x1560,0xBF},{0x1564,0xFF},
    {0x1568,0xDF},{0x156C,0xED},{0x1570,0xDC},{0x1574,0x5C},{0x1578,0x9F},{0x157C,0x1D},
    {0x1580,0x3D},{0x15A0,0x04},{0x15A4,0x38},{0x15A8,0x0C},{0x15B0,0x10},{0x15E4,0x14},
    {0x15F8,0x08},{0x1634,0x00},{0x1638,0x00},{0x163C,0x1F},{0x1640,0x09},{0x1684,0xF5},
    {0x168C,0x3F},{0x1690,0x3F},{0x1694,0x5F},{0x16A4,0x12},{0x16E4,0x05},{0x1808,0x0A},
    {0x1814,0x06},{0x1830,0x2F},{0x1834,0x7F},{0x183C,0xFF},{0x1840,0x0F},{0x1844,0x99},
    {0x184C,0x08},{0x1850,0x08},{0x1854,0x00},{0x1858,0x0A},{0x1860,0xA0},{0x18D4,0x54},
    {0x18D8,0x0F},{0x18DC,0x13},{0x18EC,0x0F},{0x18F0,0x4A},{0x18F4,0x0A},{0x18F8,0x07},
    {0x18FC,0x00},{0x1910,0x47},{0x191C,0x04},{0x1924,0x0E},{0x195C,0xBF},{0x1960,0xBF},
    {0x1964,0xBF},{0x1968,0xDF},{0x196C,0xFD},{0x1970,0xDC},{0x1974,0x5C},{0x1978,0x9F},
    {0x197C,0x1D},{0x1980,0x3D},{0x19A0,0x04},{0x19A4,0x38},{0x19A8,0x0C},{0x19B0,0x10},
    {0x19E4,0x14},{0x19F8,0x08},{0x1CC4,0xC4},{0x1CC8,0x89},{0x1CCC,0x20},{0x1CD8,0x13},
    {0x1CDC,0x21},{0x1D88,0x99},{0x1D90,0xE7},{0x1D94,0x03},{0x1DB0,0x0A},{0x1DC0,0x88},
    {0x1DC4,0x13},{0x1DD0,0x0C},{0x1DDC,0x4B},{0x1DEC,0x10},{0x1F00,0x68},{0x1F18,0xF8},
    {0x1F3C,0x07},{0x1F40,0x40},{0x1F44,0x00},
};

typedef struct _USB_EXT {
    PDEVICE_OBJECT lower_dev;
    volatile void *gcc_va;
    volatile void *tlmm_va;
    volatile void *dwc3_va;
    volatile void *qmp_va;
    volatile void *tcsr;
    volatile void *phy;
    volatile void *qs;
    volatile void *obs_page;
    volatile void *chn_page;
    ULONG          obs_off;
    PCALLBACK_OBJECT usb_cb_obj;
    PVOID          usb_cb_reg;
    PCALLBACK_OBJECT dp_alt_cb_obj;
    PVOID          dp_alt_cb_reg;
    PVOID          disp_reg;
    PVOID          lpe_reg;
    KEVENT         stop_event;
    KEVENT         wake_event;
    PVOID          thread_obj;
    volatile LONG  stop_flag;
    volatile LONG  display_off;
    volatile LONG  low_power_epoch;
    volatile LONG  pending_cc_ori;
    volatile LONG  dp_altmode_active;
    volatile LONG  dp_four_lane;
    volatile LONG  dp_restore_pending;
    volatile LONGLONG dp_exit_qpc;
    volatile LONG  dp_defer_pending;
    volatile LONGLONG cc_attach_until;
    volatile LONG  orient_port_pending;
    volatile LONG  orient_defer_pending;
    volatile LONGLONG resume_grace_until;  /* ms deadline for post-D0/S0ix LPM guard */
    volatile LONGLONG last_resume_ms;      /* last D0/S0ix resume timestamp */
    volatile ULONG s0ix_resumes;           /* Modern Standby (LPE exit) resume count */
    volatile ULONG s0ix_ss_skips;          /* destructive SS WPR suppressed on wake */
    volatile ULONG s0ix_hs_holds;          /* eUSB2/PHY HS recoveries held off */
    ULONG          telem_guard;            /* last LPM guard reason bitmask */
    UCHAR          telem_attach;
    UCHAR          telem_usb2;
    UCHAR          telem_grace;
    UCHAR          telem_pad;
    ULONG          telem_grace_ms;
    PCALLBACK_OBJECT wcd_dpaux_cb_obj;
    PVOID          wcd_dpaux_cb_reg;
    KEVENT         wcd_gate;
    volatile ULONG pending_events;
    volatile ULONG wake_events;
    USB_HS_POLICY  hs;
    LONGLONG       qpc_freq;
    ULONG          dp_defer_cnt;
    ULONG          dp_restore_tries;
    ULONG          dp_cb_missing;
    ULONG          orient_live_skips;
    ULONG          orient_defer_cnt;
    ULONG          orient_defer_total;
    ULONG          orient_defer_giveup;
    ULONG          phy_lpm_switches;
    ULONG          u2cfg_boot;
    ULONG          u3ctl_boot;
    ULONG          d024_quirk;
    volatile void *dispcc_va;
    ULONG          ports_gctl;
    ULONG          ports_qshs;
    ULONG          snps_id;
    ULONG          usb_mstr_cbcr;
    ULONG          pipe_cbcr;
    ULONG          u2cfg;
    ULONG          u3ctl;
    ULONG          guctl1;
    ULONG          guctl3;
    ULONG          gfladj;
    ULONG          qmp_typec;
    UCHAR          phy_mode; /* 0 idle LPM, 1 active TT-split quirks, 2 unknown */
    uint8_t        wcd_ok, wcd_406, wcd_415, wcd_419;
    uint8_t        wcd_dp_ok, wcd_dp_ori, wcd_dp_403, wcd_dp_404, wcd_dp_407;
    ULONG          wcd_dpaux_calls, wcd_restore_skips;
    ULONG          eusb2_rec;
    ULONG          ori_flips;
    UCHAR          qmp_orient;
    USB_RPTR       rptr;
    USB_PORTS      ports;
    BOOLEAN        ports_valid;
    BOOLEAN        fallback_ran;
    BOOLEAN        phy_boot_valid;
    BOOLEAN        started;
} USB_EXT;

static WINSHENG_KLOG g_UsbLog;
static const WCHAR   g_UsbLogPath[] = L"\\??\\C:\\Users\\Public\\winsheng_usb.log";

static void usb_delay_us(uint32_t us) {
    LARGE_INTEGER li;
    li.QuadPart = -10LL * (LONGLONG)us;
    KeDelayExecutionThread(KernelMode, FALSE, &li);
}
static void usb_delay_ms(uint32_t ms) { usb_delay_us(ms * 1000U); }

static BOOLEAN usb_active(USB_EXT *ext) {
    return !__atomic_load_n(&ext->stop_flag, __ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) &&
           !__atomic_load_n(&ext->low_power_epoch, __ATOMIC_ACQUIRE);
}

static uint64_t usb_now_ms(USB_EXT *ext) {
    uint64_t freq = (uint64_t)ext->qpc_freq;
    if (freq == 0ULL) return 0ULL;
    uint64_t ticks = (uint64_t)KeQueryPerformanceCounter(NULL).QuadPart;
    return (ticks / freq) * 1000ULL + (ticks % freq) * 1000ULL / freq;
}

static void usb_kick_burst(USB_EXT *ext, ULONG events) {
    if (!ext || __atomic_load_n(&ext->stop_flag, __ATOMIC_ACQUIRE)) return;
    __atomic_fetch_or(&ext->pending_events, events, __ATOMIC_RELEASE);
    __atomic_fetch_add(&ext->wake_events, 1U, __ATOMIC_RELAXED);
    KeSetEvent(&ext->wake_event, 0, FALSE);
}

/* Arm the post-D0/S0ix resume grace window (2 s). During this window the USB2
 * PHY SUSPHY/ENBLSLPM guard is forced active so attached hub/U-Key links can
 * settle without entering U2/L1 suspend. Only LPE exit counts as an S0ix resume. */
static void usb_arm_resume_grace(USB_EXT *ext, BOOLEAN count_s0ix) {
    if (!ext || ext->qpc_freq <= 0) return;
    if (!__atomic_load_n(&ext->started, __ATOMIC_ACQUIRE)) return;
    uint64_t now = usb_now_ms(ext);
    uint64_t until = usb_phy_resume_grace_arm(now);
    __atomic_store_n(&ext->resume_grace_until, (LONGLONG)until, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->last_resume_ms, (LONGLONG)now, __ATOMIC_RELEASE);
    if (count_s0ix) __atomic_fetch_add(&ext->s0ix_resumes, 1U, __ATOMIC_RELAXED);
}

/* DP Alt-Mode coexistence gate: never reset QMP combo PHY (GCC 0x50000) or touch
 * the USB3-DP PHY while DisplayPort owns it or is still tearing down. */
static BOOLEAN usb_is_dp_phy_busy(USB_EXT *ext) {
    if (!ext || !ext->gcc_va || !ext->dispcc_va || !ext->qmp_va) return TRUE;
    if (ext->dp_alt_cb_reg == NULL) {
        /* DP callback missing (DP driver absent/not updated): do not block all
         * orientation switching forever; fall through to the DISP_CC DPTX0
         * live-clock check below and record the degraded mode in the log. */
        ext->dp_cb_missing = 1U;
    }
    if (__atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L) return TRUE;
    LONGLONG exit_qpc = __atomic_load_n(&ext->dp_exit_qpc, __ATOMIC_ACQUIRE);
    if (exit_qpc > 0 && ext->qpc_freq > 0) {
        LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
        LONGLONG grace_ticks = (ext->qpc_freq * 250LL) / 1000LL; /* 250 ms post-unplug teardown guard */
        if (now.QuadPart >= exit_qpc && (now.QuadPart - exit_qpc) < grace_ticks) return TRUE;
    }
    /* SM8650 OPD2404 keeps QMP in USB3|DP concurrent mode (mode=3) while USB is active,
     * so QMP bit1 alone cannot distinguish DP ownership: require live DISP_CC DPTX0 clocks. */
    ULONG qmpMode = mmio_read32(ext->qmp_va, 0x0000U);
    if ((qmpMode & 0x02U) != 0U) {
        ULONG gdscr = mmio_read32(ext->dispcc_va, DISP_CC_MDSS_CORE_GDSCR);
        ULONG ahb   = mmio_read32(ext->dispcc_va, DISP_CC_MDSS_AHB_CBCR);
        if ((gdscr & 0x80000007U) == 0x80000000U && (ahb & 0x80000001U) == 0x00000001U) {
            ULONG link = mmio_read32(ext->dispcc_va, DISP_CC_MDSS_DPTX0_LINK_CBCR);
            ULONG pix0 = mmio_read32(ext->dispcc_va, DISP_CC_MDSS_DPTX0_PIXEL0_CBCR);
            ULONG aux  = mmio_read32(ext->dispcc_va, DISP_CC_MDSS_DPTX0_AUX_CBCR);
            if ((link & 0x80000001U) == 0x00000001U ||
                (pix0 & 0x80000001U) == 0x00000001U ||
                (aux  & 0x80000001U) == 0x00000001U) return TRUE;
        }
    }
    return FALSE;
}

static VOID NTAPI UsbDpAltModeCallback(PVOID Context, PVOID Arg1, PVOID Arg2) {
    USB_EXT *ext = (USB_EXT *)Context;
    ULONG packed = (ULONG)(ULONG_PTR)Arg1;
    (void)Arg2;
    if (!ext || ((packed >> 24) & 0xFFU) != DP_ALTMODE_MAGIC) return;
    ULONG mux = (packed >> 6) & 0x0FU;
    ULONG pin = (packed >> 10) & 0x3FU;
    LONG active = (mux >= 2U && pin != 0U) ? 1L : 0L;
    LONG four = (mux == 2U || pin == 3U || pin == 5U) ? 1L : 0L;
    /* 4-lane DP-only (pin C/E or mux=2) takes the SuperSpeed lanes away from USB3 */
    __atomic_store_n(&ext->dp_four_lane, active ? four : 0L, __ATOMIC_RELEASE);
    if (active) {
        __atomic_store_n(&ext->dp_restore_pending, 0L, __ATOMIC_RELEASE);
    }
    if (!active && __atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE)) {
        LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
        __atomic_store_n(&ext->dp_exit_qpc, now.QuadPart, __ATOMIC_RELEASE);
    }
    LONG prev = __atomic_exchange_n(&ext->dp_altmode_active, active, __ATOMIC_ACQ_REL);
    if (prev != active) {
        if (!active && prev) __atomic_store_n(&ext->dp_restore_pending, 1L, __ATOMIC_RELEASE);
        usb_kick_burst(ext, USB_DP_CHANGE);
    }
}

static void usb_rmw32(volatile void *base, uint32_t off, uint32_t mask, uint32_t val) {
    uint32_t r = (mmio_read32(base, off) & ~mask) | (val & mask);
    mmio_write32(base, off, r);
    (void)mmio_read32(base, off);
}

static void usb_ensure_bits(volatile void *base, uint32_t off, uint32_t mask, uint32_t val) {
    uint32_t old = mmio_read32(base, off);
    if ((old & mask) == val || old == 0xFFFFFFFFU) return;
    mmio_write32(base, off, (old & ~mask) | val);
    (void)mmio_read32(base, off);
}

static volatile void *usb_map_page(uint64_t addr) {
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)addr;
    return MmMapIoSpace(pa, 0x1000U, MmNonCached);
}
static void usb_unmap_page(volatile void **p) {
    if (*p) MmUnmapIoSpace((PVOID)*p, 0x1000U);
    *p = NULL;
}

static BOOLEAN usb_spmi_done(volatile void *base, uint32_t off) {
    for (unsigned i = 0; i < 1000U; ++i) {
        uint32_t st = mmio_read32(base, off + 0x08U);
        if (st & 1U) return (st & 0x0EU) == 0U;
        KeStallExecutionProcessor(2);
    }
    return FALSE;
}

static BOOLEAN usb_spmi_rd8(USB_EXT *ext, uint8_t reg, uint8_t *out) {
    if (!ext->obs_page || !usb_active(ext)) return FALSE;
    mmio_write32(ext->obs_page, ext->obs_off, (1U << 27) | ((uint32_t)reg << 4));
    if (!usb_spmi_done(ext->obs_page, ext->obs_off)) return FALSE;
    *out = (uint8_t)mmio_read32(ext->obs_page, ext->obs_off + 0x18U);
    return TRUE;
}

static BOOLEAN usb_spmi_wr8(USB_EXT *ext, uint8_t reg, uint8_t val) {
    if (!ext->chn_page || !usb_active(ext)) return FALSE;
    mmio_write32(ext->chn_page, 0x10U, val);
    mmio_write32(ext->chn_page, 0x00U, (uint32_t)reg << 4);
    return usb_spmi_done(ext->chn_page, 0U);
}

static void usb_map_repeater(USB_EXT *ext) {
    volatile void *core = usb_map_page(PA_SPMI_CORE);
    volatile void *map  = usb_map_page(PA_SPMI_CORE + 0x2000U);
    volatile void *own  = usb_map_page(PA_SPMI_CNFG);
    if (core && map && own && (mmio_read32(core, 0) >> 28) == 7U) {
        uint32_t cnt = mmio_read32(core, 4U) & 0x7FFU;
        for (uint32_t i = 0; cnt <= 1024U && i < cnt; ++i) {
            if (((mmio_read32(map, 4U * i) >> 8) & 0xFFFU) != 0x7FDU ||
                (mmio_read32(own, 4U * i) & 7U) != 0U) continue;
            uint32_t off = i * 0x20U;
            ext->obs_page = usb_map_page(PA_SPMI_OBSRVR + (off & ~0xFFFU));
            ext->obs_off  = off & 0xFFFU;
            ext->chn_page = usb_map_page(PA_SPMI_CHNLS + i * 0x1000U);
            break;
        }
    }
    usb_unmap_page(&own);
    usb_unmap_page(&map);
    usb_unmap_page(&core);
}

static void usb_read_repeater(USB_EXT *ext) {
    USB_RPTR r = {0};
    r.valid = usb_spmi_rd8(ext, 0x08U, &r.sts) &&
              usb_spmi_rd8(ext, 0x46U, &r.ctl) &&
              usb_spmi_rd8(ext, 0xE8U, &r.en) &&
              usb_spmi_rd8(ext, 0xEDU, &r.val);
    ext->rptr = r;
}

static BOOLEAN usb_rptr_is_host(USB_RPTR r) {
    return r.valid && (r.sts & 0x80U) && r.ctl == 0x80U && r.en == 0x40U && r.val == 0x40U;
}

static BOOLEAN usb_init_repeater_host(USB_EXT *ext, BOOLEAN cycle) {
    if (!ext->chn_page || !ext->obs_page || !usb_active(ext)) return FALSE;
    if (cycle) {
        if (!usb_spmi_wr8(ext, 0x46U, 0U)) return FALSE;
        KeStallExecutionProcessor(50);
    }
    if (!usb_spmi_wr8(ext, 0x46U, 0x80U) ||
        !usb_spmi_wr8(ext, 0x51U, 0x0DU) ||
        !usb_spmi_wr8(ext, 0x53U, 0x06U) ||
        !usb_spmi_wr8(ext, 0x54U, 0x04U) ||
        !usb_spmi_wr8(ext, 0x57U, 0x03U)) return FALSE;
    for (unsigned i = 0; i < 20U; ++i) {
        uint8_t sts = 0;
        KeStallExecutionProcessor(50);
        if (!usb_spmi_rd8(ext, 0x08U, &sts)) return FALSE;
        if (sts & 0x80U) {
            return usb_spmi_wr8(ext, 0xE8U, 0x40U) && usb_spmi_wr8(ext, 0xEDU, 0x40U);
        }
    }
    return FALSE;
}

static void usb_eusb2_phy_program(USB_EXT *ext) {
    if (!ext->gcc_va || !ext->phy || !usb_active(ext)) return;
    mmio_write32(ext->gcc_va, 0x12000U, 1U);
    usb_delay_us(150);
    mmio_write32(ext->gcc_va, 0x12000U, 0U);
    usb_delay_us(100);
    for (size_t i = 0; i < sizeof(kOpd2404Eusb2) / sizeof(kOpd2404Eusb2[0]); ++i) {
        usb_rmw32(ext->phy, kOpd2404Eusb2[i].off, kOpd2404Eusb2[i].mask, kOpd2404Eusb2[i].val);
    }
}

static BOOLEAN usb_qmp_program(USB_EXT *ext, BOOLEAN reverse, BOOLEAN glitchless_mux) {
    volatile void *gcc = ext->gcc_va, *qmp = ext->qmp_va;
    if (!gcc || !qmp || !usb_active(ext)) return FALSE;
    /* DP AltMode owns the combo PHY: never touch QMP COM/VCO or GCC 0x50018 while active */
    if (__atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L ||
        __atomic_load_n(&ext->dp_four_lane, __ATOMIC_ACQUIRE) != 0L ||
        usb_is_dp_phy_busy(ext)) return FALSE;
    if (glitchless_mux) {
        usb_rmw32(gcc, 0x3906CU, 3U, 2U);
        usb_delay_us(50);
    }
    if ((mmio_read32(gcc, 0x50018U) & (1U << 31)) == 0U) {
        usb_rmw32(gcc, 0x50018U, 1U, 0U);
        for (int t = 0; t < 500; t++) {
            if (!usb_active(ext) ||
                __atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L ||
                __atomic_load_n(&ext->dp_four_lane, __ATOMIC_ACQUIRE) != 0L) return FALSE;
            if (mmio_read32(gcc, 0x50018U) & (1U << 31)) break;
            usb_delay_us(20);
        }
    }
    if (!usb_active(ext) || usb_is_dp_phy_busy(ext) ||
        __atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L ||
        __atomic_load_n(&ext->dp_four_lane, __ATOMIC_ACQUIRE) != 0L ||
        !(mmio_read32(gcc, 0x50018U) & (1U << 31))) return FALSE;
    mmio_write32(gcc, 0x50000U, 1U);
    mmio_write32(gcc, 0x50008U, 1U);
    usb_delay_us(150);
    mmio_write32(gcc, 0x50008U, 0U);
    mmio_write32(gcc, 0x50000U, 0U);
    usb_delay_us(150);
    if (!usb_active(ext) || usb_is_dp_phy_busy(ext) ||
        __atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L ||
        __atomic_load_n(&ext->dp_four_lane, __ATOMIC_ACQUIRE) != 0L) return FALSE;
    usb_rmw32(gcc, 0x39060U, 1U, 1U);
    usb_rmw32(gcc, 0x39064U, 1U, 1U);
    if (!glitchless_mux) {
        usb_rmw32(gcc, 0x3906CU, 3U, 0U);
    }
    usb_rmw32(gcc, 0x39068U, 1U, 1U);

    usb_rmw32(qmp, 0x0008U, 1U, 1U);
    usb_rmw32(qmp, 0x001CU, 0x0FU, 0x0FU);
    mmio_write32(qmp, 0x0010U, 0x02U | (reverse ? 0x01U : 0x00U));
    mmio_write32(qmp, 0x0000U, 3U); /* USB3_MODE | DP_MODE concurrent combo PHY */
    usb_rmw32(qmp, 0x001CU, 0x0FU, 0U);
    usb_rmw32(qmp, 0x000CU, 0x03U, 0U);
    usb_rmw32(qmp, 0x0004U, 0x01U, 0U);
    usb_rmw32(qmp, 0x1C40U, 0x01U, 0x01U);
    for (size_t i = 0; i < sizeof(kOpd2404Qmp) / sizeof(kOpd2404Qmp[0]); ++i) {
        mmio_write32(qmp, kOpd2404Qmp[i].off, kOpd2404Qmp[i].val);
    }
    usb_rmw32(qmp, 0x1C00U, 0x01U, 0U);
    usb_rmw32(qmp, 0x1C44U, 0x03U, 0x03U);
    BOOLEAN ok = FALSE;
    for (int t = 0; t < 200; t++) {
        if ((mmio_read32(qmp, 0x1C14U) & (1U << 6)) == 0U) { ok = TRUE; break; }
        usb_delay_us(200);
    }
    if (glitchless_mux && ok) {
        usb_rmw32(gcc, 0x3906CU, 3U, 0U);
    }
    ext->qmp_typec = mmio_read32(qmp, 0x0010U);
    return ok;
}

static BOOLEAN wcd_rd(volatile void *se, uint16_t reg, uint8_t *out) {
    uint8_t pg[2] = { 0x00U, (uint8_t)(reg >> 8) };
    if (!NT_SUCCESS(geni_i2c_write(se, 0x0EU, pg, 2U))) return FALSE;
    uint8_t r = (uint8_t)(reg & 0xFFU);
    return NT_SUCCESS(geni_i2c_write_read(se, 0x0EU, &r, 1U, out, 1U));
}
static BOOLEAN wcd_wr(volatile void *se, uint16_t reg, uint8_t val) {
    uint8_t pg[2] = { 0x00U, (uint8_t)(reg >> 8) };
    if (!NT_SUCCESS(geni_i2c_write(se, 0x0EU, pg, 2U))) return FALSE;
    uint8_t b[2] = { (uint8_t)(reg & 0xFFU), val };
    return NT_SUCCESS(geni_i2c_write(se, 0x0EU, b, 2U));
}

/* Serialize all WCD939x QUP1 SE3 I2C transactions between USB worker and DP AUX callback */
static void usb_wcd_lock(USB_EXT *ext) {
    (void)KeWaitForSingleObject(&ext->wcd_gate, Executive, KernelMode, FALSE, NULL);
}
static void usb_wcd_unlock(USB_EXT *ext) {
    (void)KeSetEvent(&ext->wcd_gate, 0, FALSE);
}

/* Open QUP1 SE3 (0x00A8C000, addr 0x0E) for WCD939x register access */
static volatile void *usb_wcd_se_open(USB_EXT *ext) {
    if (!ext || !ext->gcc_va || !ext->tlmm_va) return NULL;
    uint32_t need = (0xFU << 18) | (1U << 25);
    usb_rmw32(ext->gcc_va, 0x52008U, need, need);
    BOOLEAN unhalted = FALSE;
    for (int i = 0; i < 100; i++) {
        if ((mmio_read32(ext->gcc_va, 0x18284U) & (1U << 31)) == 0U) { unhalted = TRUE; break; }
        KeStallExecutionProcessor(20);
    }
    if (!unhalted) return NULL;
    sm8550_gpio_cfg(ext->tlmm_va, 44U, 1U, 0U, TLMM_PULL_UP, FALSE);
    sm8550_gpio_cfg(ext->tlmm_va, 45U, 1U, 0U, TLMM_PULL_UP, FALSE);
    PHYSICAL_ADDRESS pa; pa.QuadPart = PA_QUP1_SE3_WCD;
    volatile void *se = MmMapIoSpace(pa, 0x4000U, MmNonCached);
    if (!se) return NULL;
    uint32_t fw = mmio_read32(se, GENI_FW_REVISION);
    if (((fw >> 8) & 0xFFU) != GENI_PROTO_I2C) {
        MmUnmapIoSpace((PVOID)se, 0x4000U);
        return NULL;
    }
    geni_setup_fifo_packing(se);
    if ((mmio_read32(se, GENI_SER_M_CLK_CFG) & 1U) == 0U) {
        geni_setup_i2c_100khz(se);
    }
    return se;
}

static BOOLEAN usb_wcd_update_bits(volatile void *se, uint16_t reg, uint8_t mask, uint8_t val) {
    uint8_t v = 0;
    if (!wcd_rd(se, reg, &v)) return FALSE;
    return wcd_wr(se, reg, (uint8_t)((v & (uint8_t)~mask) | (uint8_t)(val & mask)));
}

/* Normal USB-SS switch state + OPD2404 HS equalizer (qcom,wcd_usbss_equalizer1 = 0x0a -> 0xD0) */
static BOOLEAN usb_wcd_usb_mode_program(volatile void *se, USB_EXT *ext) {
    uint8_t v = 0;
    if (!wcd_rd(se, 0x0413U, &v)) return FALSE;
    (void)wcd_wr(se, 0x0413U, (uint8_t)((v & ~0x03U) | 0x01U));
    if (wcd_rd(se, 0x0020U, &v)) (void)wcd_wr(se, 0x0020U, (uint8_t)(v | 0x09U));
    if (wcd_rd(se, 0x0027U, &v)) (void)wcd_wr(se, 0x0027U, (uint8_t)(v | 0x24U));
    if (wcd_rd(se, 0x002BU, &v)) (void)wcd_wr(se, 0x002BU, (uint8_t)(v | 0x24U));
    (void)wcd_wr(se, 0x00A1U, 0xFFU);
    if (wcd_rd(se, 0x0002U, &v)) (void)wcd_wr(se, 0x0002U, (uint8_t)(v & ~0x20U));
    if (wcd_rd(se, 0x002CU, &v)) (void)wcd_wr(se, 0x002CU, (uint8_t)(v & ~0x20U));
    if (wcd_rd(se, 0x0419U, &v)) (void)wcd_wr(se, 0x0419U, (uint8_t)((v & ~0x17U) | 0x05U));
    usb_delay_ms(12);
    if (wcd_rd(se, 0x0404U, &v)) (void)wcd_wr(se, 0x0404U, (uint8_t)((v & ~0x3CU) | 0x14U));
    if (wcd_rd(se, 0x0403U, &v)) (void)wcd_wr(se, 0x0403U, (uint8_t)(v | 0x98U));
    (void)wcd_wr(se, 0x0415U, 0xD0U); /* EQ_EN | (0x0A << 3) */
    usb_delay_ms(2);
    (void)wcd_rd(se, 0x0406U, &ext->wcd_406);
    (void)wcd_rd(se, 0x0415U, &ext->wcd_415);
    (void)wcd_rd(se, 0x0419U, &ext->wcd_419);
    return TRUE;
}

/* Initialize WCD9395 USBSS D+/D- switch & OPD2404 equalizer (skipped while DP owns AUX) */
static void usb_init_wcd_usbss(USB_EXT *ext) {
    if (!ext || !ext->gcc_va || !ext->tlmm_va || !usb_active(ext)) return;
    if (__atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L ||
        __atomic_load_n(&ext->dp_four_lane, __ATOMIC_ACQUIRE) != 0L) {
        ext->wcd_restore_skips++;
        return;
    }
    usb_wcd_lock(ext);
    if (__atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L) {
        ext->wcd_restore_skips++;
        usb_wcd_unlock(ext);
        return;
    }
    volatile void *se = usb_wcd_se_open(ext);
    if (se) {
        ext->wcd_ok = usb_wcd_usb_mode_program(se, ext) ? 1U : 0U;
        MmUnmapIoSpace((PVOID)se, 0x4000U);
    } else {
        ext->wcd_ok = 0;
    }
    usb_wcd_unlock(ext);
}

/* Stock wcd_usbss_i2c.ko sequence: switch WCD939x SBU1/SBU2 to DP AUX (ori=1 CC1 / 2 CC2)
 * or back to USB-only (ori=0). Runs under wcd_gate so it never races usb_init_wcd_usbss. */
static void usb_wcd_dp_aux_sequence(USB_EXT *ext, LONG ori) {
    if (!ext || !ext->gcc_va || !ext->tlmm_va) return;
    if (__atomic_load_n(&ext->stop_flag, __ATOMIC_ACQUIRE)) return;
    usb_wcd_lock(ext);
    volatile void *se = usb_wcd_se_open(ext);
    if (!se) { usb_wcd_unlock(ext); return; }
    BOOLEAN ok = TRUE;
    /* 1. wcd_usbss_update_reg_init (charge pump, bias, CLSH) */
    ok = ok && usb_wcd_update_bits(se, 0x0413U, 0x03U, 0x01U);
    ok = ok && usb_wcd_update_bits(se, 0x0020U, 0x09U, 0x09U);
    ok = ok && usb_wcd_update_bits(se, 0x0027U, 0x24U, 0x24U);
    ok = ok && usb_wcd_update_bits(se, 0x002BU, 0x24U, 0x24U);
    ok = ok && usb_wcd_update_bits(se, 0x0415U, 0x80U, 0x00U);
    ok = ok && wcd_wr(se, 0x00A1U, 0xFFU);
    /* 2. wcd_usbss_pd_pu_enable */
    ok = ok && usb_wcd_update_bits(se, 0x0002U, 0x20U, 0x00U);
    ok = ok && usb_wcd_update_bits(se, 0x002CU, 0x20U, 0x00U);
    ok = ok && usb_wcd_update_bits(se, 0x001FU, 0x01U, 0x01U);
    ok = ok && usb_wcd_update_bits(se, 0x0022U, 0x01U, 0x01U);
    ok = ok && usb_wcd_update_bits(se, 0x0025U, 0x01U, 0x01U);
    ok = ok && usb_wcd_update_bits(se, 0x0029U, 0x01U, 0x01U);
    /* 3. exit standby + 12 ms settle */
    ok = ok && usb_wcd_update_bits(se, 0x0419U, 0x10U, 0x00U);
    usb_delay_ms(12);
    /* 4. disable SBU switches (0x403 bits [6:5] = 00) */
    ok = ok && usb_wcd_update_bits(se, 0x0403U, 0x60U, 0x00U);
    if (ok && ori == 0L) {
        /* Back to USB-only: restore USBSS switch + equalizer immediately */
        ext->wcd_dp_ok = 0;
        ext->wcd_dp_ori = 0;
        if (usb_wcd_usb_mode_program(se, ext)) ext->wcd_ok = 1;
        (void)wcd_rd(se, 0x0403U, &ext->wcd_dp_403);
        (void)wcd_rd(se, 0x0404U, &ext->wcd_dp_404);
        (void)wcd_rd(se, 0x0407U, &ext->wcd_dp_407);
    } else if (ok) {
        /* 5. DP compliance bias */
        ok = ok && usb_wcd_update_bits(se, 0x0081U, 0x07U, 0x01U);
        ok = ok && usb_wcd_update_bits(se, 0x0080U, 0xE0U, 0xE0U);
        /* 6. orientation select in 0x404 bits [7:6] */
        uint8_t sel = (ori == 1L) ? 0x40U : 0x80U;
        uint8_t expect = (ori == 1L) ? 0x48U : 0x84U;
        ok = ok && usb_wcd_update_bits(se, 0x0404U, 0xC0U, sel);
        /* 7. re-enable SBU switches + 200 us + status verify */
        ok = ok && usb_wcd_update_bits(se, 0x0403U, 0x60U, 0x60U);
        if (ok) usb_delay_us(200);
        (void)wcd_rd(se, 0x0403U, &ext->wcd_dp_403);
        (void)wcd_rd(se, 0x0404U, &ext->wcd_dp_404);
        (void)wcd_rd(se, 0x0407U, &ext->wcd_dp_407);
        ext->wcd_dp_ori = (uint8_t)ori;
        ext->wcd_dp_ok = (ok && ((ext->wcd_dp_407 & 0xCCU) == expect)) ? 1U : 0U;
    } else {
        ext->wcd_dp_ok = 0;
    }
    ext->wcd_dpaux_calls++;
    MmUnmapIoSpace((PVOID)se, 0x4000U);
    usb_wcd_unlock(ext);
}

/* Synchronous \Callback\WinShengWcdDpAux(Arg1 = 0 USB-only / 1 CC1 / 2 CC2) from DP worker */
static VOID NTAPI UsbWcdDpAuxCallback(PVOID Context, PVOID Arg1, PVOID Arg2) {
    USB_EXT *ext = (USB_EXT *)Context;
    LONG ori = (LONG)(ULONG_PTR)Arg1;
    (void)Arg2;
    if (!ext) return;
    if (ori != 0L && ori != 1L && ori != 2L) return;
    usb_wcd_dp_aux_sequence(ext, ori);
}

static BOOLEAN usb_dwc_ready(USB_EXT *ext) {
    if (!usb_active(ext) || !ext->gcc_va || !ext->dwc3_va) return FALSE;
    ext->usb_mstr_cbcr = mmio_read32(ext->gcc_va, SM8550_GCC_USB30_PRIM_MSTR_CBCR);
    if (ext->usb_mstr_cbcr & (1U << 31)) return FALSE;
    ULONG id = mmio_read32(ext->dwc3_va, DWC3_GSNPSID);
    ext->snps_id = id;
    return (id >> 16) == 0x3331U || (id >> 16) == 0x5533U || (id >> 16) == 0x3332U;
}

static BOOLEAN usb_sample_ports(USB_EXT *ext) {
    ext->ports_valid = FALSE;
    if (!usb_dwc_ready(ext)) return FALSE;
    USB_PORTS p;
    p.cmd  = mmio_read32(ext->dwc3_va, 0x20U);
    p.sts  = mmio_read32(ext->dwc3_va, 0x24U);
    p.p0   = mmio_read32(ext->dwc3_va, 0x420U);
    p.p1   = mmio_read32(ext->dwc3_va, 0x430U);
    ext->ports_gctl = mmio_read32(ext->dwc3_va, 0xC110U);
    ext->ports_qshs = ext->qs ? mmio_read32(ext->qs, 0x810U) : 0U;
    ext->u2cfg  = mmio_read32(ext->dwc3_va, 0xC200U);
    ext->u3ctl  = mmio_read32(ext->dwc3_va, 0xC2C0U);
    ext->guctl1 = mmio_read32(ext->dwc3_va, 0xC11CU);
    ext->guctl3 = mmio_read32(ext->dwc3_va, 0xC60CU);
    ext->gfladj = mmio_read32(ext->dwc3_va, DWC3_GFLADJ);
    if (ext->qmp_va) ext->qmp_typec = mmio_read32(ext->qmp_va, 0x0010U);
    ext->ports = p;
    ext->ports_valid = (p.cmd != 0xFFFFFFFFU && p.sts != 0xFFFFFFFFU);
    return ext->ports_valid;
}

static BOOLEAN usb_host_mode(USB_EXT *ext) {
    uint32_t ctl = mmio_read32(ext->dwc3_va, 0xC110U);
    if (ctl & (1U << 11)) return FALSE;
    uint32_t role = (ctl >> 12) & 3U;
    return role == 1U || (role == 3U && (mmio_read32(ext->dwc3_va, 0xC118U) & 3U) == 1U);
}

static BOOLEAN usb_dp_four_lane_active(USB_EXT *ext) {
    return __atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L &&
           __atomic_load_n(&ext->dp_four_lane, __ATOMIC_ACQUIRE) != 0L;
}

/* Capture firmware/boot defaults once at START before the first quirk write
 * (bit 31 PHYSOFTRST masked so a restore can never assert a PHY soft reset). */
static void usb_capture_phy_defaults(USB_EXT *ext) {
    if (!ext || !ext->dwc3_va) return;
    ULONG u2 = mmio_read32(ext->dwc3_va, DWC3_GUSB2PHYCFG);
    ULONG u3 = mmio_read32(ext->dwc3_va, DWC3_GUSB3PIPECTL);
    if (u2 == 0xFFFFFFFFU || u3 == 0xFFFFFFFFU) return;
    ext->u2cfg_boot = u2 & ~(1U << 31);
    ext->u3ctl_boot = u3 & ~(1U << 31);
    ext->phy_boot_valid = TRUE;
}

/* Evaluate the hardened LPM guard reason bitmask and refresh diagnostic
 * telemetry. Guard active (non-zero) => USB2 SUSPHY/ENBLSLPM strictly disabled.
 * Sources: ANY attached partner/hub/U-Key (CCS/PED/PR/WPR/PLS busy/MMIO bad),
 * post-D0/S0ix 2000 ms resume grace, CC attach hold, or DP Alt-Mode ownership. */
static uint32_t usb_phy_eval_guard(USB_EXT *ext) {
    if (!ext || !ext->dwc3_va) {
        return USB_PHY_GUARD_PARTNER | USB_PHY_GUARD_DP_ALT;
    }
    int dp_four = usb_dp_four_lane_active(ext) ? 1 : 0;
    int dp_alt = (__atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) != 0L) ||
                 usb_is_dp_phy_busy(ext);
    uint32_t p0 = mmio_read32(ext->dwc3_va, 0x420U);
    uint32_t p1 = mmio_read32(ext->dwc3_va, 0x430U);
    uint64_t now = usb_now_ms(ext);
    uint64_t hold_until = (uint64_t)__atomic_load_n(&ext->cc_attach_until, __ATOMIC_ACQUIRE);
    uint64_t grace_until = (uint64_t)__atomic_load_n(&ext->resume_grace_until, __ATOMIC_ACQUIRE);
    uint32_t reasons = usb_phy_guard_reasons(p0, p1, dp_alt, dp_four, now,
                                             hold_until, grace_until);
    ext->telem_guard = reasons;
    ext->telem_attach = usb_phy_any_partner_attached(p0, p1) ? 1U : 0U;
    ext->telem_usb2 = usb_phy_port_partner_present(p0) ? 1U : 0U;
    ext->telem_grace = usb_phy_resume_grace_active(now, grace_until) ? 1U : 0U;
    ext->telem_grace_ms = usb_phy_resume_grace_remaining_ms(now, grace_until);
    return reasons;
}

/* Active TT-split quirks are needed only while a USB partner/hub/U-Key is
 * attached, within the CC attach hold / post-D0 resume grace window, or while
 * DP Alt-Mode owns the combo PHY. Otherwise the combo PHY is idle and
 * USB2/USB3 suspend/LPM should be allowed to save standby battery. */
static BOOLEAN usb_phy_active_needed(USB_EXT *ext) {
    return usb_phy_lpm_guard_active(usb_phy_eval_guard(ext)) ? TRUE : FALSE;
}

static void usb_apply_quirks(USB_EXT *ext) {
    if (!usb_dwc_ready(ext) || !usb_host_mode(ext)) return;
    if ((mmio_read32(ext->dwc3_va, DWC3_GUSB2PHYCFG) |
         mmio_read32(ext->dwc3_va, DWC3_GUSB3PIPECTL)) & (1U << 31)) return;
    if (ext->qs) {
        usb_ensure_bits(ext->qs, 0x810U, (1U << 20) | (1U << 28), 0U);
        usb_ensure_bits(ext->qs, 0x830U, (1U << 24), 0U);
    }
    /* SM8650 OPD2404 DWC31 quirks (USB 1.1/2.0 LS/FS HID behind USB3 dock hub):
     *  - GCTL: DSBLCLKGTNG=1 (DTS snps,disable-clk-gating) and SOFITPSYNC=1 so the
     *    1 ms USB2 SOF/microframe counter stays locked to the UTMI/eUSB2 PHY clock;
     *    the hub Transaction Translator (TT) needs jitter-free SOF to schedule
     *    periodic split transactions for LS/FS devices (wireless mouse receivers).
     *  - GFLADJ: RMW program 30MHz SDBND_SEL + 0x20 and clear REFCLK_LPM_SEL (bit 23)
     *    without clobbering firmware FLADJ/240MHz DECR fields; fixes HS/LS/FS frame drift.
     *  - GUSB2PHYCFG / GUSB3PIPECTL (conditioned on partner attachment in v2.6.3.0):
     *      * Attached / CC attach hold / DP owned: clear USB2 SUSPHY (bit 6) +
     *        ENBLSLPM (bit 8) and USB3 SUSPHY (bit 17) + UX_EXIT_PX (bit 27) so USB2
     *        never enters U2/L1 suspend in the middle of LS/FS split bursts, except
     *        4-lane DP-only which holds USB3 SUSPHY=1 while DP owns SS lanes.
     *      * Detached/idle: allow low-power suspend (USB2 SUSPHY+ENBLSLPM, USB3
     *        SUSPHY, boot-default UX_EXIT_PX preserved) to save standby battery.
     *  - GUCTL1: PARKMODE_DISABLE_HS (bit 16) + PARKMODE_DISABLE_SS (bit 17) stop HS
     *    packet pipelining that conflicts with TT split scheduling; TX_IPGAP_LINECHECK_DIS
     *    (bit 28) removes the TX inter-packet linestate check that corrupts LS/FS turnarounds.
     *  - GUCTL3: keep SPLITDISABLE (bit 14) and USB20_RETRY_DISABLE (bit 16) clear so
     *    hub TT split transactions and USB2 internal retries remain enabled. */
    usb_ensure_bits(ext->dwc3_va, DWC3_GCTL,
                    DWC3_GCTL_DSBLCLKGTNG | DWC3_GCTL_SOFITPSYNC,
                    DWC3_GCTL_DSBLCLKGTNG | DWC3_GCTL_SOFITPSYNC);
    {
        uint32_t fl = mmio_read32(ext->dwc3_va, DWC3_GFLADJ);
        if (fl != 0xFFFFFFFFU) {
            uint32_t mask = DWC3_GFLADJ_30MHZ_MASK | DWC3_GFLADJ_30MHZ_SDBND_SEL |
                            DWC3_GFLADJ_REFCLK_LPM_SEL;
            uint32_t want = (fl & ~mask) | (DWC3_GFLADJ_UTMI_30MHZ & mask);
            if (want != fl) {
                mmio_write32(ext->dwc3_va, DWC3_GFLADJ, want);
                (void)mmio_read32(ext->dwc3_va, DWC3_GFLADJ);
            }
        }
    }
    BOOLEAN active = usb_phy_active_needed(ext);
    if (!active) {
        uint32_t p0_now = mmio_read32(ext->dwc3_va, 0x420U);
        uint32_t p1_now = mmio_read32(ext->dwc3_va, 0x430U);
        if (usb_port_hub_initializing(p0_now) || usb_port_hub_initializing(p1_now)) {
            active = TRUE;
        }
    }
    if (active) {
        usb_ensure_bits(ext->dwc3_va, DWC3_GUSB2PHYCFG,
                        DWC3_GUSB2PHYCFG_SUSPHY | DWC3_GUSB2PHYCFG_ENBLSLPM, 0U);
        if (usb_dp_four_lane_active(ext)) {
            /* 4-lane DP-only: SS lanes belong to DP; hold USB3 PHY in suspend, keep USB2 alive */
            usb_ensure_bits(ext->dwc3_va, DWC3_GUSB3PIPECTL,
                            DWC3_GUSB3PIPECTL_SUSPHY, DWC3_GUSB3PIPECTL_SUSPHY);
        } else {
            usb_ensure_bits(ext->dwc3_va, DWC3_GUSB3PIPECTL,
                            DWC3_GUSB3PIPECTL_SUSPHY | DWC3_GUSB3PIPECTL_UX_EXIT_PX, 0U);
        }
    } else {
        /* Unplugged/idle: enable USB2 PHY suspend + LPM and USB3 PIPE suspend */
        usb_ensure_bits(ext->dwc3_va, DWC3_GUSB2PHYCFG,
                        usb_phy_u2cfg_mask(), usb_phy_u2cfg_idle());
        usb_ensure_bits(ext->dwc3_va, DWC3_GUSB3PIPECTL,
                        usb_phy_u3ctl_mask(),
                        usb_phy_u3ctl_idle(ext->u3ctl_boot, ext->phy_boot_valid ? 1 : 0));
    }
    UCHAR mode = active ? 1U : 0U;
    if (ext->phy_mode != mode) {
        if (ext->phy_mode != 2U) ext->phy_lpm_switches++;
        ext->phy_mode = mode;
    }
    usb_ensure_bits(ext->dwc3_va, DWC3_GUCTL1,
                    DWC3_GUCTL1_PARKMODE_DISABLE_HS | DWC3_GUCTL1_PARKMODE_DISABLE_SS |
                    DWC3_GUCTL1_TX_IPGAP_LINECHECK_DIS,
                    DWC3_GUCTL1_PARKMODE_DISABLE_HS | DWC3_GUCTL1_PARKMODE_DISABLE_SS |
                    DWC3_GUCTL1_TX_IPGAP_LINECHECK_DIS);
    usb_ensure_bits(ext->dwc3_va, DWC3_GUCTL3,
                    DWC3_GUCTL3_SPLITDISABLE | DWC3_GUCTL3_USB20_RETRY_DISABLE, 0U);
    usb_ensure_bits(ext->dwc3_va, DWC3_VENDOR_D024,
                    DWC3_VENDOR_D024_BIT10, DWC3_VENDOR_D024_BIT10);
    ext->d024_quirk = mmio_read32(ext->dwc3_va, DWC3_VENDOR_D024);
}

static void usb_flush_log(USB_EXT *ext) {
    klog_reset(&g_UsbLog);
    klog_str(&g_UsbLog, "=== WinQcomUsb OPD2404 SM8650 v2.6.5.0 (RootHub Boot-Init Guard + No-Empty-WPR + USB2 LPM Guard Hardening + Post-D0 2000ms Resume Grace + Non-Destructive S0ix Wake + Idle PHY LPM + DP-AltMode AUX/4LN-gate) ===\r\n");
    klog_str(&g_UsbLog, "MSTR="); klog_hex32(&g_UsbLog, ext->usb_mstr_cbcr);
    klog_str(&g_UsbLog, " PIPE="); klog_hex32(&g_UsbLog, ext->pipe_cbcr);
    klog_str(&g_UsbLog, " ID="); klog_hex32(&g_UsbLog, ext->snps_id);
    klog_str(&g_UsbLog, " GCTL="); klog_hex32(&g_UsbLog, ext->ports_gctl);
    klog_str(&g_UsbLog, " GFLADJ="); klog_hex32(&g_UsbLog, ext->gfladj);
    klog_str(&g_UsbLog, " D024="); klog_hex32(&g_UsbLog, ext->d024_quirk);
    klog_nl(&g_UsbLog);
    klog_str(&g_UsbLog, "CMD="); klog_hex32(&g_UsbLog, ext->ports.cmd);
    klog_str(&g_UsbLog, " STS="); klog_hex32(&g_UsbLog, ext->ports.sts);
    klog_str(&g_UsbLog, " P0="); klog_hex32(&g_UsbLog, ext->ports.p0);
    klog_str(&g_UsbLog, " P1="); klog_hex32(&g_UsbLog, ext->ports.p1);
    klog_nl(&g_UsbLog);
    klog_str(&g_UsbLog, "U2CFG="); klog_hex32(&g_UsbLog, ext->u2cfg);
    klog_str(&g_UsbLog, " U3CTL="); klog_hex32(&g_UsbLog, ext->u3ctl);
    klog_str(&g_UsbLog, " GUCTL1="); klog_hex32(&g_UsbLog, ext->guctl1);
    klog_str(&g_UsbLog, " GUCTL3="); klog_hex32(&g_UsbLog, ext->guctl3);
    klog_str(&g_UsbLog, " TYPEC="); klog_hex32(&g_UsbLog, ext->qmp_typec);
    klog_nl(&g_UsbLog);
    klog_str(&g_UsbLog, "PHY mode="); klog_u32(&g_UsbLog, ext->phy_mode);
    klog_str(&g_UsbLog, " lpm_sw="); klog_u32(&g_UsbLog, ext->phy_lpm_switches);
    klog_str(&g_UsbLog, " U2B="); klog_hex32(&g_UsbLog, ext->u2cfg_boot);
    klog_str(&g_UsbLog, " U3B="); klog_hex32(&g_UsbLog, ext->u3ctl_boot);
    klog_str(&g_UsbLog, " ORI="); klog_u32(&g_UsbLog, ext->qmp_orient);
    klog_str(&g_UsbLog, " FLIPS="); klog_u32(&g_UsbLog, ext->ori_flips);
    klog_str(&g_UsbLog, " odefer="); klog_u32(&g_UsbLog, ext->orient_defer_total);
    klog_str(&g_UsbLog, " odrop="); klog_u32(&g_UsbLog, ext->orient_defer_giveup);
    klog_str(&g_UsbLog, " olive="); klog_u32(&g_UsbLog, ext->orient_live_skips);
    klog_str(&g_UsbLog, " dp_defer="); klog_u32(&g_UsbLog, ext->dp_defer_cnt);
    klog_str(&g_UsbLog, " dpnocb="); klog_u32(&g_UsbLog, ext->dp_cb_missing);
    klog_str(&g_UsbLog, " wakes="); klog_u32(&g_UsbLog, __atomic_load_n(&ext->wake_events, __ATOMIC_RELAXED));
    klog_nl(&g_UsbLog);
    {
        uint64_t tnow = usb_now_ms(ext);
        uint64_t guntil = (uint64_t)__atomic_load_n(&ext->resume_grace_until, __ATOMIC_ACQUIRE);
        uint32_t t_attach = ext->telem_attach;
        uint32_t t_usb2 = ext->telem_usb2;
        if (ext->ports_valid) {
            t_attach = usb_phy_any_partner_attached(ext->ports.p0, ext->ports.p1) ? 1U : 0U;
            t_usb2 = usb_phy_port_partner_present(ext->ports.p0) ? 1U : 0U;
        }
        klog_str(&g_UsbLog, "TELEM attach="); klog_u32(&g_UsbLog, t_attach);
        klog_str(&g_UsbLog, " usb2="); klog_u32(&g_UsbLog, t_usb2);
        klog_str(&g_UsbLog, " lpm="); klog_u32(&g_UsbLog, ext->phy_mode);
        klog_str(&g_UsbLog, " grace="); klog_u32(&g_UsbLog, usb_phy_resume_grace_active(tnow, guntil) ? 1U : 0U);
        klog_str(&g_UsbLog, " grace_ms="); klog_u32(&g_UsbLog, usb_phy_resume_grace_remaining_ms(tnow, guntil));
        klog_str(&g_UsbLog, " s0ix="); klog_u32(&g_UsbLog, __atomic_load_n(&ext->s0ix_resumes, __ATOMIC_RELAXED));
        klog_str(&g_UsbLog, " guard="); klog_hex32(&g_UsbLog, ext->telem_guard);
        klog_str(&g_UsbLog, " ss_skip="); klog_u32(&g_UsbLog, __atomic_load_n(&ext->s0ix_ss_skips, __ATOMIC_RELAXED));
        klog_str(&g_UsbLog, " hs_hold="); klog_u32(&g_UsbLog, __atomic_load_n(&ext->s0ix_hs_holds, __ATOMIC_RELAXED));
        klog_nl(&g_UsbLog);
    }
    klog_str(&g_UsbLog, "WCD ok="); klog_u32(&g_UsbLog, ext->wcd_ok);
    klog_str(&g_UsbLog, " 406="); klog_hex8(&g_UsbLog, ext->wcd_406);
    klog_str(&g_UsbLog, " 415="); klog_hex8(&g_UsbLog, ext->wcd_415);
    klog_str(&g_UsbLog, " 419="); klog_hex8(&g_UsbLog, ext->wcd_419);
    klog_str(&g_UsbLog, " 4LN="); klog_u32(&g_UsbLog, usb_dp_four_lane_active(ext) ? 1U : 0U);
    klog_str(&g_UsbLog, " dpaux="); klog_u32(&g_UsbLog, ext->wcd_dpaux_calls);
    klog_str(&g_UsbLog, " aux_ok="); klog_u32(&g_UsbLog, ext->wcd_dp_ok);
    klog_str(&g_UsbLog, " aux_ori="); klog_u32(&g_UsbLog, ext->wcd_dp_ori);
    klog_str(&g_UsbLog, " 407="); klog_hex8(&g_UsbLog, ext->wcd_dp_407);
    klog_str(&g_UsbLog, " skip="); klog_u32(&g_UsbLog, ext->wcd_restore_skips);
    klog_str(&g_UsbLog, " RPTR valid="); klog_u32(&g_UsbLog, ext->rptr.valid ? 1U : 0U);
    klog_str(&g_UsbLog, " sts="); klog_hex8(&g_UsbLog, ext->rptr.sts);
    klog_str(&g_UsbLog, " ctl="); klog_hex8(&g_UsbLog, ext->rptr.ctl);
    klog_str(&g_UsbLog, " e8="); klog_hex8(&g_UsbLog, ext->rptr.en);
    klog_str(&g_UsbLog, " ed="); klog_hex8(&g_UsbLog, ext->rptr.val);
    klog_str(&g_UsbLog, " rec="); klog_u32(&g_UsbLog, ext->eusb2_rec);
    klog_nl(&g_UsbLog);
    klog_flush(&g_UsbLog, g_UsbLogPath);
}

static BOOLEAN usb_confirm_orient(USB_EXT *ext, UCHAR want, UCHAR *out) {
    /* 15 ms debounce before switching SuperSpeed lanes (eliminates CC bounce flip) */
    LARGE_INTEGER wait15ms;
    wait15ms.QuadPart = -150000LL;
    (void)KeWaitForSingleObject(&ext->stop_event, Executive, KernelMode, FALSE, &wait15ms);
    if (!usb_active(ext)) return FALSE;
    LONG confirm = __atomic_load_n(&ext->pending_cc_ori, __ATOMIC_ACQUIRE);
    if (confirm != (LONG)want) return FALSE;
    if (usb_is_dp_phy_busy(ext)) {
        ext->dp_defer_cnt++;
        __atomic_store_n(&ext->dp_defer_pending, 1, __ATOMIC_RELEASE);
        return FALSE;
    }
    /* Extra 50 ms settle check so DP teardown cannot race right behind the CC event */
    LARGE_INTEGER wait50ms;
    wait50ms.QuadPart = -500000LL;
    (void)KeWaitForSingleObject(&ext->stop_event, Executive, KernelMode, FALSE, &wait50ms);
    if (!usb_active(ext)) return FALSE;
    confirm = __atomic_load_n(&ext->pending_cc_ori, __ATOMIC_ACQUIRE);
    if (confirm != (LONG)want) return FALSE;
    if (usb_is_dp_phy_busy(ext)) {
        ext->dp_defer_cnt++;
        __atomic_store_n(&ext->dp_defer_pending, 1, __ATOMIC_RELEASE);
        return FALSE;
    }
    __atomic_store_n(&ext->dp_defer_pending, 0, __ATOMIC_RELEASE);
    *out = (UCHAR)confirm;
    return TRUE;
}

static void usb_orient_defer(USB_EXT *ext) {
    ext->orient_defer_total++;
    ext->orient_defer_cnt++;
    if (ext->orient_defer_cnt >= USB_ORIENT_DEFER_MAX) {
        /* xHCI stayed busy/halted for ~10 s: stop 100 ms defer polling; a new
         * CC event or ordinary burst/500 ms poll will retry if needed. */
        ext->orient_defer_cnt = 0;
        ext->orient_defer_giveup++;
        __atomic_store_n(&ext->orient_port_pending, 0L, __ATOMIC_RELEASE);
        __atomic_store_n(&ext->orient_defer_pending, 0L, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&ext->orient_defer_pending, 1L, __ATOMIC_RELEASE);
}

/* xHCI-guarded DWC3 SuperSpeed port re-sync after QMP orientation programming.
 * Returns TRUE when complete/no-op; FALSE when xHCI is busy, resetting or
 * reporting CNR/halt/fault and the worker must retry after a 100 ms defer.
 * suppress_portsc_wpr: keep the PIPE3 soft reset latch but skip all PORTSC1
 * PP/WPR warm-reset writes (S0ix wake with already-attached USB2 hub/U-Key
 * and no CC orientation change -> never reset the SuperSpeed port). */
static BOOLEAN usb_reconcile_ss_port_ex(USB_EXT *ext, BOOLEAN suppress_portsc_wpr) {
    if (!ext || !ext->dwc3_va || !usb_active(ext) || usb_is_dp_phy_busy(ext)) return TRUE;
    if (!usb_dwc_ready(ext) || !usb_host_mode(ext)) return FALSE;
    if (!usb_sample_ports(ext)) return FALSE;
    unsigned act = usb_orient_port_action(ext->ports);
    if (act == USB_ORIENT_PORT_ALREADY_UP) { ext->orient_live_skips++; return TRUE; }
    if (act != USB_ORIENT_PORT_GO) return FALSE;

    if (usb_is_dp_phy_busy(ext)) return TRUE;
    /* Keep TT-split quirks active through PHY reset, PP/WPR and enumeration */
    {
        uint64_t hold_until = usb_now_ms(ext) + USB_PHY_ATTACH_HOLD_MS;
        __atomic_store_n(&ext->cc_attach_until, (LONGLONG)hold_until, __ATOMIC_RELEASE);
    }
    /* Latch the new QMP combo-PHY lanes into the DWC3 PIPE3 interface */
    usb_rmw32(ext->dwc3_va, DWC3_GUSB3PIPECTL, 1U << 31, 1U << 31);
    usb_delay_ms(5);
    usb_rmw32(ext->dwc3_va, DWC3_GUSB3PIPECTL, 1U << 31, 0U);
    usb_apply_quirks(ext);
    usb_delay_ms(5);
    if (suppress_portsc_wpr) {
        /* Preserve non-destructive port power programming only; never write
         * WPR/PP|WPR to PORTSC1 while the USB2 hub/U-Key link stays up. */
        if (!usb_sample_ports(ext)) return FALSE;
        if ((ext->ports.p1 & USB_PORT_PP) == 0U) {
            unsigned act2 = usb_orient_port_action(ext->ports);
            if (act2 == USB_ORIENT_PORT_ALREADY_UP) { ext->orient_live_skips++; return TRUE; }
            if (act2 != USB_ORIENT_PORT_GO) return FALSE;
            mmio_write32(ext->dwc3_va, 0x430U, (ext->ports.p1 & ~0x00FE0002U) | USB_PORT_PP);
            usb_delay_ms(10);
        }
        return TRUE;
    }

    /* Re-check xHCI + port state immediately before every PORTSC1 write */
    if (!usb_sample_ports(ext)) return FALSE;
    act = usb_orient_port_action(ext->ports);
    if (act == USB_ORIENT_PORT_ALREADY_UP) { ext->orient_live_skips++; return TRUE; }
    if (act != USB_ORIENT_PORT_GO) return FALSE;
    uint32_t p1 = ext->ports.p1;
    if ((p1 & USB_PORT_PP) == 0U) {
        if (usb_is_dp_phy_busy(ext)) return TRUE;
        mmio_write32(ext->dwc3_va, 0x430U, (p1 & ~0x00FE0002U) | USB_PORT_PP);
        usb_delay_ms(10);
        if (!usb_sample_ports(ext)) return FALSE;
        act = usb_orient_port_action(ext->ports);
        if (act == USB_ORIENT_PORT_ALREADY_UP) { ext->orient_live_skips++; return TRUE; }
        if (act != USB_ORIENT_PORT_GO) return FALSE;
        p1 = ext->ports.p1;
    }

    if (usb_orient_need_ss_wpr(p1)) {
        for (unsigned attempt = 0; attempt < 2U; ++attempt) {
            if (attempt != 0U) {
                if (!usb_sample_ports(ext)) return FALSE;
                p1 = ext->ports.p1;
                if ((p1 & USB_PORT_WPR) != 0U) break; /* previous reset still completing */
                act = usb_orient_port_action(ext->ports);
                if (act == USB_ORIENT_PORT_ALREADY_UP) { ext->orient_live_skips++; return TRUE; }
                if (act != USB_ORIENT_PORT_GO) return FALSE;
            }
            if (usb_is_dp_phy_busy(ext)) return TRUE;
            mmio_write32(ext->dwc3_va, 0x430U, (p1 & ~0x00FE0002U) | USB_PORT_PP | USB_PORT_WPR);
            usb_delay_ms(100);
            if (!usb_sample_ports(ext)) return FALSE;
            p1 = ext->ports.p1;
            if ((p1 & (USB_PORT_CCS | USB_PORT_PED)) == (USB_PORT_CCS | USB_PORT_PED) ||
                !(p1 & USB_PORT_CCS)) break;
        }
        if ((p1 & USB_PORT_WPR) != 0U) {
            for (unsigned t = 0; t < 20U && (p1 & USB_PORT_WPR) != 0U; ++t) {
                usb_delay_ms(5);
                if (!usb_sample_ports(ext)) return FALSE;
                p1 = ext->ports.p1;
            }
            if ((p1 & USB_PORT_WPR) != 0U) {
                if (usb_is_dp_phy_busy(ext)) return TRUE;
                if (!usb_sample_ports(ext) || !usb_orient_wpr_clear_safe(ext->ports)) return FALSE;
                p1 = ext->ports.p1;
                mmio_write32(ext->dwc3_va, 0x430U,
                             (p1 & ~0x00FE0002U & ~USB_PORT_WPR) | USB_PORT_PP);
                usb_delay_ms(5);
            }
        }
    }
    return TRUE;
}

static BOOLEAN usb_reconcile_ss_port(USB_EXT *ext) {
    return usb_reconcile_ss_port_ex(ext, FALSE);
}

static void usb_switch_qmp_orient(USB_EXT *ext, UCHAR cc_ori) {
    if (!usb_active(ext) || usb_is_dp_phy_busy(ext) || !ext->gcc_va || !ext->qmp_va) return;
    if (cc_ori != 1U && cc_ori != 2U) return;
    BOOLEAN reverse = (cc_ori == 2U);

    /* Guard the whole orientation change while xHCI is busy/resetting or a
     * SuperSpeed link is already enabled. A connected-but-not-enabled SS port
     * (CCS only) passes so PP/WPR can bring the flipped lanes up. A PED SS
     * link with a conflicting CC orientation is deferred (not blindly trusted:
     * it may be a stale port state mid-flip) until xHCI settles/disconnects. */
    BOOLEAN guarded = FALSE;
    if (ext->dwc3_va && usb_dwc_ready(ext) && usb_host_mode(ext)) {
        guarded = TRUE;
        unsigned act = USB_ORIENT_PORT_DEFER;
        if (usb_sample_ports(ext)) act = usb_orient_port_action(ext->ports);
        if (act != USB_ORIENT_PORT_GO) {
            usb_orient_defer(ext);
            return;
        }
    }

    if (usb_qmp_program(ext, reverse, TRUE)) {
        ext->pipe_cbcr = mmio_read32(ext->gcc_va, 0x39068U);
        ext->qmp_orient = cc_ori;
        ext->ori_flips++;
        if (!usb_active(ext) || usb_is_dp_phy_busy(ext)) { (void)usb_sample_ports(ext); usb_flush_log(ext); return; }
        if (guarded) {
            if (!usb_reconcile_ss_port(ext)) {
                __atomic_store_n(&ext->orient_port_pending, 1L, __ATOMIC_RELEASE);
                usb_orient_defer(ext);
                return;
            }
        }
        __atomic_store_n(&ext->orient_port_pending, 0L, __ATOMIC_RELEASE);
        __atomic_store_n(&ext->orient_defer_pending, 0L, __ATOMIC_RELEASE);
        ext->orient_defer_cnt = 0;
    }
    (void)usb_sample_ports(ext);
    usb_flush_log(ext);
}

static void usb_recover_hs(USB_EXT *ext) {
    if (!ext->phy || !ext->tcsr || !ext->chn_page || !usb_active(ext)) return;
    ext->eusb2_rec++;
    usb_rmw32(ext->tcsr, 0x118U, 1U, 1U);
    if (usb_init_repeater_host(ext, TRUE)) {
        usb_eusb2_phy_program(ext);
        usb_delay_ms(2);
        if (usb_dwc_ready(ext) && usb_host_mode(ext)) {
            usb_rmw32(ext->dwc3_va, 0xC200U, 1U << 31, 1U << 31);
            usb_delay_ms(20);
            usb_rmw32(ext->dwc3_va, 0xC200U, 1U << 31, 0U);
            usb_apply_quirks(ext);
        }
    }
    usb_read_repeater(ext);
    (void)usb_sample_ports(ext);
    usb_flush_log(ext);
}

static VOID NTAPI UsbEventCb(PVOID Context, PVOID Arg1, PVOID Arg2) {
    USB_EXT *ext = (USB_EXT *)Context;
    (void)Arg2;
    if (!ext) return;
    LONG ori = (LONG)(ULONG_PTR)Arg1;
    if (ori == 1L || ori == 2L) {
        __atomic_store_n(&ext->pending_cc_ori, ori, __ATOMIC_RELEASE);
        /* Keep active TT-split PHY quirks long enough for attach debounce/enumeration */
        uint64_t hold_until = usb_now_ms(ext) + USB_PHY_ATTACH_HOLD_MS;
        __atomic_store_n(&ext->cc_attach_until, (LONGLONG)hold_until, __ATOMIC_RELEASE);
    } else if (ori == 0L) {
        __atomic_store_n(&ext->cc_attach_until, 0LL, __ATOMIC_RELEASE);
    }
    usb_kick_burst(ext, USB_HS_ATTACH);
}

static NTSTATUS NTAPI UsbDispCb(const void *G, PVOID V, ULONG L, PVOID Ctx) {
    USB_EXT *ext = (USB_EXT *)Ctx; (void)G;
    if (!ext || !V || L < sizeof(ULONG)) return STATUS_SUCCESS;
    LONG off = (*(const ULONG *)V == 0U) ? 1L : 0L;
    if (__atomic_exchange_n(&ext->display_off, off, __ATOMIC_ACQ_REL) != off) {
        if (off) KeSetEvent(&ext->wake_event, 0, FALSE);
        else {
            usb_arm_resume_grace(ext, FALSE);
            usb_kick_burst(ext, USB_HS_WAKE);
        }
    }
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI UsbLpeCb(const void *G, PVOID V, ULONG L, PVOID Ctx) {
    USB_EXT *ext = (USB_EXT *)Ctx; (void)G;
    if (!ext || !V || L < sizeof(ULONG)) return STATUS_SUCCESS;
    LONG lpe = (*(const ULONG *)V != 0U) ? 1L : 0L;
    if (__atomic_exchange_n(&ext->low_power_epoch, lpe, __ATOMIC_ACQ_REL) != lpe) {
        if (lpe) KeSetEvent(&ext->wake_event, 0, FALSE);
        else {
            usb_arm_resume_grace(ext, TRUE);  /* S0ix exit */
            usb_kick_burst(ext, USB_HS_WAKE);
        }
    }
    return STATUS_SUCCESS;
}

static VOID NTAPI UsbWorkerThread(PVOID Context) {
    USB_EXT *ext = (USB_EXT *)Context;
    PVOID objs[2] = { &ext->stop_event, &ext->wake_event };
    ULONG prev_p0 = 0xFFFFFFFFU, prev_p1 = 0xFFFFFFFFU;
    while (!__atomic_load_n(&ext->stop_flag, __ATOMIC_ACQUIRE)) {
        uint64_t now = usb_now_ms(ext);
        uint32_t wms = qcomusb_orient_wait_ms(
            __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE),
            __atomic_load_n(&ext->low_power_epoch, __ATOMIC_ACQUIRE),
            now, ext->hs.burst_until,
            __atomic_load_n(&ext->dp_defer_pending, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&ext->dp_restore_pending, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&ext->orient_defer_pending, __ATOMIC_ACQUIRE));
        LARGE_INTEGER to;
        PLARGE_INTEGER pto = NULL;
        if (wms != QCOMUSB_WAIT_INFINITE) {
            to.QuadPart = -10000LL * (LONGLONG)wms;
            pto = &to;
        }
        (void)KeWaitForMultipleObjects(2U, objs, 1U, Executive, KernelMode, FALSE, pto, NULL);
        if (!usb_active(ext)) continue;
        now = usb_now_ms(ext);
        ULONG events = __atomic_exchange_n(&ext->pending_events, 0, __ATOMIC_ACQ_REL);
        if (events) usb_hs_event(&ext->hs, now, events);
        /* Apply active/idle PHY LPM state immediately on wake/attach events,
         * before any debounce/orientation waits. */
        usb_apply_quirks(ext);

        /* DP AltMode teardown: after 250 ms PHY grace, restore WCD USBSS switch + QMP USB3 mode */
        if (__atomic_load_n(&ext->dp_altmode_active, __ATOMIC_ACQUIRE) == 0L &&
            __atomic_load_n(&ext->dp_restore_pending, __ATOMIC_ACQUIRE) != 0L &&
            !usb_is_dp_phy_busy(ext)) {
            if (usb_active(ext)) {
                UCHAR ori = ext->qmp_orient;
                if (ori != 1U && ori != 2U) {
                    LONG pend = __atomic_load_n(&ext->pending_cc_ori, __ATOMIC_ACQUIRE);
                    ori = (pend == 1L || pend == 2L) ? (UCHAR)pend : 1U;
                }
                BOOLEAN reverse = (ori == 2U);
                usb_init_wcd_usbss(ext);
                BOOLEAN qmp_ok = usb_qmp_program(ext, reverse, FALSE);
                if (qmp_ok) {
                    ext->pipe_cbcr = mmio_read32(ext->gcc_va, 0x39068U);
                    ext->qmp_orient = ori;
                    ext->dp_restore_tries = 0;
                    __atomic_store_n(&ext->dp_restore_pending, 0L, __ATOMIC_RELEASE);
                    usb_apply_quirks(ext);
                    (void)usb_sample_ports(ext);
                    usb_flush_log(ext);
                } else if (++ext->dp_restore_tries >= 20U) {
                    ext->dp_restore_tries = 0;
                    __atomic_store_n(&ext->dp_restore_pending, 0L, __ATOMIC_RELEASE);
                }
            }
        }

        LONG want_ori = __atomic_load_n(&ext->pending_cc_ori, __ATOMIC_ACQUIRE);

        /* Finish deferred SS port reconcile (PORTSC1 PP/WPR) once xHCI settles.
         * v2.6.4.0: on S0ix wake with an already-attached USB2 partner/hub and
         * no SS partner / no CC orientation change, suppress the destructive
         * PORTSC1 warm reset entirely (USB2 hub/U-Key stays enumerated). */
        if (__atomic_load_n(&ext->orient_port_pending, __ATOMIC_ACQUIRE) != 0L &&
            usb_active(ext)) {
            BOOLEAN skip_wake_wpr = FALSE;
            if (!usb_is_dp_phy_busy(ext) && usb_sample_ports(ext)) {
                int usb2_att = usb_phy_port_partner_present(ext->ports.p0);
                int ss_att = usb_phy_port_partner_present(ext->ports.p1);
                int ori_chg = usb_orient_change_pending(ext->qmp_orient,
                    (int)__atomic_load_n(&ext->pending_cc_ori, __ATOMIC_ACQUIRE));
                uint64_t gnow = usb_now_ms(ext);
                uint64_t guntil = (uint64_t)__atomic_load_n(&ext->resume_grace_until, __ATOMIC_ACQUIRE);
                int gact = usb_phy_resume_grace_active(gnow, guntil) ? 1 : 0;
                skip_wake_wpr = usb_s0ix_wake_suppress_ss_reset(gact, usb2_att, ss_att, ori_chg) ? TRUE : FALSE;
            }
            if (usb_is_dp_phy_busy(ext) || usb_reconcile_ss_port_ex(ext, skip_wake_wpr)) {
                if (skip_wake_wpr)
                    __atomic_fetch_add(&ext->s0ix_ss_skips, 1U, __ATOMIC_RELAXED);
                __atomic_store_n(&ext->orient_port_pending, 0L, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->orient_defer_pending, 0L, __ATOMIC_RELEASE);
                ext->orient_defer_cnt = 0;
                if (!usb_is_dp_phy_busy(ext)) {
                    (void)usb_sample_ports(ext);
                    usb_flush_log(ext);
                }
            } else {
                usb_orient_defer(ext);
            }
            want_ori = __atomic_load_n(&ext->pending_cc_ori, __ATOMIC_ACQUIRE);
        }

        if ((want_ori == 1L || want_ori == 2L) && (UCHAR)want_ori != ext->qmp_orient) {
            UCHAR confirmed = 0;
            if (usb_confirm_orient(ext, (UCHAR)want_ori, &confirmed)) {
                usb_hs_event(&ext->hs, usb_now_ms(ext), USB_HS_ORIENT);
                usb_switch_qmp_orient(ext, confirmed);
                if (!usb_active(ext)) continue;
                if (ext->qmp_orient != confirmed && usb_is_dp_phy_busy(ext)) {
                    ext->dp_defer_cnt++;
                    __atomic_store_n(&ext->dp_defer_pending, 1, __ATOMIC_RELEASE);
                }
            } else if (!usb_active(ext)) {
                continue;
            }
        }
        if (ext->qmp_orient == (UCHAR)__atomic_load_n(&ext->pending_cc_ori, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&ext->dp_defer_pending, 0, __ATOMIC_RELEASE);
        }
        /* Drop stale defer state when detached or when orientation already matches
         * and no SS port reconcile remains pending. */
        if (__atomic_load_n(&ext->orient_port_pending, __ATOMIC_ACQUIRE) == 0L) {
            LONG cur_want = __atomic_load_n(&ext->pending_cc_ori, __ATOMIC_ACQUIRE);
            if ((cur_want != 1L && cur_want != 2L) ||
                ext->qmp_orient == (UCHAR)cur_want) {
                __atomic_store_n(&ext->orient_defer_pending, 0L, __ATOMIC_RELEASE);
                ext->orient_defer_cnt = 0;
            }
        }

        now = usb_now_ms(ext);
        usb_apply_quirks(ext);
        usb_read_repeater(ext);
        if (usb_sample_ports(ext)) {
            BOOLEAN changed = (ext->ports.p0 != prev_p0 || ext->ports.p1 != prev_p1);
            prev_p0 = ext->ports.p0;
            prev_p1 = ext->ports.p1;
            BOOLEAN repeater_bad = ext->rptr.valid && !usb_rptr_is_host(ext->rptr);
            USB_HS_REASON reason = usb_hs_sample(&ext->hs, now, ext->ports, repeater_bad);
            if (reason != USB_HS_NONE) {
                uint64_t rnow = usb_now_ms(ext);
                uint64_t runt = (uint64_t)__atomic_load_n(&ext->resume_grace_until, __ATOMIC_ACQUIRE);
                uint64_t aholdt = (uint64_t)__atomic_load_n(&ext->cc_attach_until, __ATOMIC_ACQUIRE);
                int rgrace = usb_phy_resume_grace_active(rnow, runt) ? 1 : 0;
                int ahold = usb_phy_attach_hold_active(rnow, aholdt) ? 1 : 0;
                int patt = usb_phy_any_partner_attached(ext->ports.p0, ext->ports.p1);
                if (usb_hs_recovery_holdoff(rgrace, ahold, patt)) {
                    /* Post-resume / attach grace: let the attached USB2
                     * hub/U-Key settle before cycling the repeater/PHY. */
                    __atomic_fetch_add(&ext->s0ix_hs_holds, 1U, __ATOMIC_RELAXED);
                } else {
                    usb_hs_charge(&ext->hs, rnow);
                    usb_recover_hs(ext);
                }
            } else if (changed) {
                usb_flush_log(ext);
            }
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void usb_cleanup(USB_EXT *ext) {
    __atomic_store_n(&ext->stop_flag, 1, __ATOMIC_RELEASE);
    if (ext->started) KeSetEvent(&ext->stop_event, 0, FALSE);
    if (ext->thread_obj) {
        KeWaitForSingleObject(ext->thread_obj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(ext->thread_obj);
        ext->thread_obj = NULL;
    }
    if (ext->usb_cb_reg) { ExUnregisterCallback(ext->usb_cb_reg); ext->usb_cb_reg = NULL; }
    if (ext->usb_cb_obj) { ObDereferenceObject(ext->usb_cb_obj); ext->usb_cb_obj = NULL; }
    if (ext->dp_alt_cb_reg) { ExUnregisterCallback(ext->dp_alt_cb_reg); ext->dp_alt_cb_reg = NULL; }
    if (ext->dp_alt_cb_obj) { ObDereferenceObject(ext->dp_alt_cb_obj); ext->dp_alt_cb_obj = NULL; }
    if (ext->wcd_dpaux_cb_reg) { ExUnregisterCallback(ext->wcd_dpaux_cb_reg); ext->wcd_dpaux_cb_reg = NULL; }
    if (ext->wcd_dpaux_cb_obj) { ObDereferenceObject(ext->wcd_dpaux_cb_obj); ext->wcd_dpaux_cb_obj = NULL; }
    if (ext->disp_reg) { PoUnregisterPowerSettingCallback(ext->disp_reg); ext->disp_reg = NULL; }
    if (ext->lpe_reg)  { PoUnregisterPowerSettingCallback(ext->lpe_reg);  ext->lpe_reg = NULL; }
    ext->started = FALSE;
    __atomic_store_n(&ext->started, FALSE, __ATOMIC_RELEASE);
    usb_unmap_page(&ext->obs_page);
    usb_unmap_page(&ext->chn_page);
    usb_unmap_page(&ext->qs);
    usb_unmap_page(&ext->phy);
    usb_unmap_page(&ext->tcsr);
    if (ext->dispcc_va) { MmUnmapIoSpace((PVOID)ext->dispcc_va, SZ_DISP_CC); ext->dispcc_va = NULL; }
    if (ext->qmp_va)  { MmUnmapIoSpace((PVOID)ext->qmp_va, 0x3000U); ext->qmp_va = NULL; }
    if (ext->dwc3_va) { MmUnmapIoSpace((PVOID)ext->dwc3_va, 0x10000U); ext->dwc3_va = NULL; }
    if (ext->tlmm_va) { MmUnmapIoSpace((PVOID)ext->tlmm_va, SM8550_SZ_TLMM); ext->tlmm_va = NULL; }
    if (ext->gcc_va)  { MmUnmapIoSpace((PVOID)ext->gcc_va, 0x70000U); ext->gcc_va = NULL; }
}

static NTSTATUS UsbPower(PDEVICE_OBJECT Dev, PIRP Irp) {
    USB_EXT *ext = (USB_EXT *)Dev->DeviceExtension;
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    if (ext && sl && sl->MinorFunction == IRP_MN_SET_POWER &&
        sl->Parameters.Power.Type == DevicePowerState &&
        sl->Parameters.Power.State == PowerDeviceD0 &&
        __atomic_load_n(&ext->started, __ATOMIC_ACQUIRE)) {
        /* Device returned to D0: arm the post-D0 resume grace window */
        usb_arm_resume_grace(ext, FALSE);
        usb_kick_burst(ext, USB_HS_WAKE);
    }
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->lower_dev, Irp);
}
static NTSTATUS UsbSysCtrl(PDEVICE_OBJECT Dev, PIRP Irp) {
    USB_EXT *ext = (USB_EXT *)Dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->lower_dev, Irp);
}

static NTSTATUS UsbPnp(PDEVICE_OBJECT Dev, PIRP Irp) {
    USB_EXT *ext = (USB_EXT *)Dev->DeviceExtension;
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    UCHAR minor = sl->MinorFunction;
    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = STATUS_INSUFFICIENT_RESOURCES;
        if (IoForwardIrpSynchronously(ext->lower_dev, Irp)) {
            st = Irp->IoStatus.Status;
            if (NT_SUCCESS(st) && !ext->started) {
                PHYSICAL_ADDRESS pa;
                pa.QuadPart = (LONGLONG)SM8550_PA_GCC;       ext->gcc_va  = MmMapIoSpace(pa, 0x70000U, MmNonCached);
                pa.QuadPart = (LONGLONG)SM8550_PA_TLMM;      ext->tlmm_va = MmMapIoSpace(pa, SM8550_SZ_TLMM, MmNonCached);
                pa.QuadPart = (LONGLONG)SM8550_PA_USB0_DWC3; ext->dwc3_va = MmMapIoSpace(pa, 0x10000U, MmNonCached);
                pa.QuadPart = (LONGLONG)PA_QMP_USB3_PHY;     ext->qmp_va  = MmMapIoSpace(pa, 0x3000U, MmNonCached);
                pa.QuadPart = (LONGLONG)PA_DISP_CC;          ext->dispcc_va = MmMapIoSpace(pa, SZ_DISP_CC, MmNonCached);
                ext->qs   = usb_map_page(PA_QSCRATCH_PAGE);
                ext->tcsr = usb_map_page(PA_TCSR_CLKREF);
                ext->phy  = usb_map_page(PA_EUSB2_PHY);
                {
                    LARGE_INTEGER qFreq;
                    (void)KeQueryPerformanceCounter(&qFreq);
                    ext->qpc_freq = qFreq.QuadPart;
                }

                KeInitializeEvent(&ext->stop_event, NotificationEvent, FALSE);
                KeInitializeEvent(&ext->wake_event, SynchronizationEvent, FALSE);
                KeInitializeEvent(&ext->wcd_gate, SynchronizationEvent, TRUE);
                __atomic_store_n(&ext->stop_flag, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->display_off, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->low_power_epoch, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->dp_defer_pending, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->dp_altmode_active, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->dp_four_lane, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->dp_restore_pending, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->dp_exit_qpc, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->pending_events, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->wake_events, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->cc_attach_until, 0LL, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->orient_port_pending, 0L, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->orient_defer_pending, 0L, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->resume_grace_until, 0LL, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->last_resume_ms, 0LL, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->s0ix_resumes, 0U, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->s0ix_ss_skips, 0U, __ATOMIC_RELEASE);
                __atomic_store_n(&ext->s0ix_hs_holds, 0U, __ATOMIC_RELEASE);
                ext->telem_guard = 0;
                ext->telem_attach = 0;
                ext->telem_usb2 = 0;
                ext->telem_grace = 0;
                ext->telem_grace_ms = 0;
                ext->hs.pending = 0;
                ext->hs.candidate = USB_HS_NONE;
                ext->hs.attempts = 0;
                ext->hs.rearm = 0;
                ext->dp_defer_cnt = 0;
                ext->dp_restore_tries = 0;
                ext->dp_cb_missing = 0;
                ext->orient_live_skips = 0;
                ext->orient_defer_cnt = 0;
                ext->orient_defer_total = 0;
                ext->orient_defer_giveup = 0;
                ext->phy_lpm_switches = 0;
                ext->u2cfg_boot = 0;
                ext->u3ctl_boot = 0;
                ext->d024_quirk = 0;
                ext->phy_mode = 2U;
                ext->phy_boot_valid = FALSE;

                (void)PoRegisterPowerSettingCallback(Dev, kUsbGuidConsoleDisplayState, UsbDispCb, ext, &ext->disp_reg);
                (void)PoRegisterPowerSettingCallback(Dev, kUsbGuidLowPowerEpoch, UsbLpeCb, ext, &ext->lpe_reg);
                {
                    UNICODE_STRING uev; OBJECT_ATTRIBUTES oa;
                    RtlInitUnicodeString(&uev, L"\\Callback\\WinShengUsbEvent");
                    oa.Length = sizeof(oa); oa.RootDirectory = NULL; oa.ObjectName = &uev;
                    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
                    oa.SecurityDescriptor = NULL; oa.SecurityQualityOfService = NULL;
                    if (NT_SUCCESS(ExCreateCallback(&ext->usb_cb_obj, &oa, TRUE, TRUE)) && ext->usb_cb_obj) {
                        ext->usb_cb_reg = ExRegisterCallback(ext->usb_cb_obj, UsbEventCb, ext);
                    }
                }
                {
                    UNICODE_STRING cbName, reqName;
                    OBJECT_ATTRIBUTES oa;
                    PCALLBACK_OBJECT reqObj = NULL;
                    RtlInitUnicodeString(&cbName, L"\\Callback\\WinShengDpAltMode");
                    oa.Length = sizeof(oa); oa.RootDirectory = NULL; oa.ObjectName = &cbName;
                    oa.Attributes = OBJ_CASE_INSENSITIVE; oa.SecurityDescriptor = NULL; oa.SecurityQualityOfService = NULL;
                    if (NT_SUCCESS(ExCreateCallback(&ext->dp_alt_cb_obj, &oa, TRUE, TRUE)) && ext->dp_alt_cb_obj) {
                        ext->dp_alt_cb_reg = ExRegisterCallback(ext->dp_alt_cb_obj, UsbDpAltModeCallback, ext);
                    }
                    RtlInitUnicodeString(&reqName, L"\\Callback\\WinShengDpAltModeReq");
                    oa.Length = sizeof(oa); oa.RootDirectory = NULL; oa.ObjectName = &reqName;
                    oa.Attributes = OBJ_CASE_INSENSITIVE; oa.SecurityDescriptor = NULL; oa.SecurityQualityOfService = NULL;
                    if (NT_SUCCESS(ExCreateCallback(&reqObj, &oa, TRUE, TRUE)) && reqObj) {
                        ExNotifyCallback(reqObj, (PVOID)(ULONG_PTR)DP_ALTMODE_REQ_RESYNC, NULL);
                        ObDereferenceObject(reqObj);
                    }
                }

                {
                    UNICODE_STRING auxName;
                    OBJECT_ATTRIBUTES oa;
                    RtlInitUnicodeString(&auxName, L"\\Callback\\WinShengWcdDpAux");
                    oa.Length = sizeof(oa); oa.RootDirectory = NULL; oa.ObjectName = &auxName;
                    oa.Attributes = OBJ_CASE_INSENSITIVE; oa.SecurityDescriptor = NULL; oa.SecurityQualityOfService = NULL;
                    if (NT_SUCCESS(ExCreateCallback(&ext->wcd_dpaux_cb_obj, &oa, TRUE, TRUE)) && ext->wcd_dpaux_cb_obj) {
                        ext->wcd_dpaux_cb_reg = ExRegisterCallback(ext->wcd_dpaux_cb_obj, UsbWcdDpAuxCallback, ext);
                    }
                }

                usb_init_wcd_usbss(ext);
                usb_map_repeater(ext);
                /* Program PM8550B eUSB2 repeater host tuning (0x51=0D,0x53=06,0x54=04,0x57=03)
                 * + force 19.2MHz clock (0xE8/0xED=0x40) without cycling the repeater; its
                 * analog pass-through carries USB 1.1/2.0 LS/FS HID through the dock hub. */
                if (ext->chn_page && ext->obs_page) {
                    (void)usb_init_repeater_host(ext, FALSE);
                }
                if (ext->gcc_va) {
                    /* Ensure SM8650 USB30 AXI/Sleep branch clocks are enabled */
                    usb_rmw32(ext->gcc_va, 0x39088U, 1U, 1U);
                    usb_rmw32(ext->gcc_va, 0x3908CU, 1U, 1U);
                    usb_rmw32(ext->gcc_va, 0x39024U, 1U, 1U);
                    ext->usb_mstr_cbcr = mmio_read32(ext->gcc_va, SM8550_GCC_USB30_PRIM_MSTR_CBCR);
                    ext->pipe_cbcr = mmio_read32(ext->gcc_va, 0x39068U);
                    if ((ext->pipe_cbcr & (1U << 31)) || (mmio_read32(ext->gcc_va, 0x50000U) & 1U)) {
                        if (ext->tcsr) usb_rmw32(ext->tcsr, 0x108U, 1U, 1U);
                        if (!usb_is_dp_phy_busy(ext)) {
                            (void)usb_qmp_program(ext, FALSE, FALSE);
                            ext->pipe_cbcr = mmio_read32(ext->gcc_va, 0x39068U);
                            ext->fallback_ran = TRUE;
                        }
                    }
                }
                usb_capture_phy_defaults(ext);
                usb_apply_quirks(ext);
                usb_read_repeater(ext);
                (void)usb_sample_ports(ext);
                usb_hs_event(&ext->hs, usb_now_ms(ext), USB_HS_START);
                if (usb_active(ext)) usb_flush_log(ext);

                ext->started = TRUE;
                __atomic_store_n(&ext->started, TRUE, __ATOMIC_RELEASE);
                HANDLE hTh = NULL;
                st = PsCreateSystemThread(&hTh, SYNCHRONIZE, NULL, NULL, NULL, UsbWorkerThread, ext);
                if (NT_SUCCESS(st)) {
                    (void)ObReferenceObjectByHandle(hTh, SYNCHRONIZE, NULL, KernelMode, &ext->thread_obj, NULL);
                    ZwClose(hTh);
                }
            }
        }
        Irp->IoStatus.Status = st;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_REMOVE_DEVICE) {
        usb_cleanup(ext);
        PDEVICE_OBJECT lower = ext->lower_dev;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        NTSTATUS st = IoCallDriver(lower, Irp);
        IoDetachDevice(lower);
        IoDeleteDevice(Dev);
        return st;
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL) {
        usb_cleanup(ext);
        Irp->IoStatus.Status = STATUS_SUCCESS;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->lower_dev, Irp);
}

static NTSTATUS UsbDispatch(PDEVICE_OBJECT Dev, PIRP Irp) {
    (void)Dev;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS UsbAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo) {
    PDEVICE_OBJECT fdo = NULL;
    NTSTATUS st = IoCreateDevice(DriverObject, sizeof(USB_EXT), NULL, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &fdo);
    if (!NT_SUCCESS(st)) return st;
    USB_EXT *ext = (USB_EXT *)fdo->DeviceExtension;
    for (size_t i = 0; i < sizeof(*ext); i++) ((uint8_t *)ext)[i] = 0;
    ext->lower_dev = IoAttachDeviceToDeviceStack(fdo, Pdo);
    if (!ext->lower_dev) { IoDeleteDevice(fdo); return STATUS_UNSUCCESSFUL; }
    fdo->Flags |= DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID UsbUnload(PDRIVER_OBJECT DriverObject) { (void)DriverObject; }

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    (void)RegistryPath;
    DriverObject->DriverUnload = UsbUnload;
    DriverObject->DriverExtension->AddDevice = UsbAddDevice;
    for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) DriverObject->MajorFunction[i] = UsbDispatch;
    DriverObject->MajorFunction[IRP_MJ_POWER] = UsbPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = UsbSysCtrl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = UsbPnp;
    return STATUS_SUCCESS;
}
