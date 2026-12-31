/*
 * CaihongTouch.c - Purpose-built Windows 11 ARM64 HID Multi-Touch Minidriver
 * for OnePlus Pad Pro (caihong / OPD2404, SM8650, CSOT NT36532 3000x2120).
 *
 * Hardware facts verified against live OPD2404 FDT & UniXNU-caihong:
 *   - QUP1 SE4 has GENI_FIFO_IF_DISABLE=1 (FIFO/SE_DMA locked out by QUP FW);
 *     SPI Mode 0 runs directly over TLMM GPIO 48..51 (MISO=48, MOSI=49, CLK=50, CS=51)
 *     using the 19.2 MHz architectural counter (cntpct_el0, 4 ticks/half-cycle ~2.4 MHz).
 *   - Reset GPIO 161 is left LOW by ABL; pulsed LOW 10ms -> HIGH 30ms before probe.
 *   - IRQ GPIO 162 is active-low falling edge on TLMM summary IRQ (ACPI GSIV 0xF0).
 *   - Firmware: C:\Windows\System32\drivers\novatek_nt36532_n81a_fw_csot.bin (249,856 B,
 *     stripped of 80-byte Oplus FwUp header), golden CRCs at +0x18 / +0x1C, event_buf=0x125800.
 *   - Reports standard Novatek 65-byte on-chip 10-finger coordinate packets:
 *       id = p[0]>>3 (1..10), state = p[0]&7 (1=down, 2=move),
 *       raw_x = BE16(p[1..2]) in 0..21199, raw_y = BE16(p[3..4]) in 0..29999,
 *       landscape X = raw_y (0..29999), landscape Y = 21199 - raw_x (0..21199).
 *   - Each 65-byte finger packet is immediately followed in the event buffer by a
 *     14-byte pen subreport (OPD2404 NT36532 integrated digitizer pen transducer,
 *     verified against UniXNU-caihong PadPanelPen.inc):
 *       q[0] = 0x01 in-range / 0xFF out-of-range, q[1..2] = BE16 raw_x,
 *       q[3..4] = BE16 raw_y, q[5..6] = BE16 14-bit pressure (0..16383),
 *       q[7..8] = signed tilt X/Y (-60..60 deg), q[9..10] = hover signal levels,
 *       q[11] & 3 = side barrel buttons, q[0..13] checksum sum == 0.
 *     The pen subreport has its own checksum and is parsed independently so the
 *     10-finger path and its 65-byte checksum contract stay untouched.
 *
 * v2.8.6.0: daily tablet touch polish on top of the v2.8.5 stylus/Hall gates:
 *   - Micro-jitter tap stabilization: adaptive touch-down deadzone (3-4 px)
 *     anchors fresh contacts so banking soft-keyboard keys and small Win11
 *     controls tap rock-steady; after ~6 px breakout raw 1:1 coordinates pass
 *     with zero smoothing lag for swipes/scrolling.
 *   - Left/right bezel accidental palm rejection: wide or stationary grip
 *     contacts inside the outermost 2% X margin are rejected while inward
 *     swipes, normal taps and the stylus/pen path stay untouched.
 *   - Clean S0ix/D3 suspend + D0 resume and Hall lid-close all-contacts-up HID
 *     lift report with full filter reset (no phantom stuck touch on wake).
 * Stylus-priority palm rejection (250 ms hysteresis) and Hall cover gating stay
 * intact; coordinate resolution remains raw (8.3 um/count) after breakout.
 */
#include "win_hid_irq.h"
#include "sm8550_mmio.h"
#include "sm8550_tlmm.h"
#include "NvtProtocol.h"
#include "NvtTouchGate.h"
#include "Opd2404TouchFw.h"
#define WS_LOG_MAX_BYTES (64U * 1024U)
#include "win_file_log.h"

#define TOUCH_VID           0x2A70U /* OnePlus */
#define TOUCH_PID           0x3653U /* NT36532 */
#define TOUCH_LOG_PATH      L"\\??\\C:\\Users\\Public\\winsheng_touch.log"
#define TOUCH_FW_PATH       L"\\SystemRoot\\System32\\drivers\\novatek_nt36532_n81a_fw_csot.bin"
#define HALL_CB_NAME        L"\\Callback\\CaihongHallState"

#define GPIO_MISO           48U
#define GPIO_MOSI           49U
#define GPIO_CLK            50U
#define GPIO_CS             51U
#define GPIO_RESET          161U
#define GPIO_IRQ            162U

#define MAX_CONTACTS        10U
#define REPORT_ID_TOUCH     1U
#define REPORT_ID_MAXCNT    2U
#define REPORT_ID_DEVMODE   3U
#define REPORT_ID_PEN       0x0AU
#define REPORT_ID_HIGH_RESP 0x10U

#define NVT_FINGER_PKT_LEN  65U
#define NVT_PEN_SUBREPORT   14U
/* Stock NT36532 event record is 120 bytes (aligned to 4B; pen subreport lives at +65). */
#define NVT_EVENT_PKT_LEN   120U
#define TOUCH_READ_LEN      (2U + NVT_EVENT_PKT_LEN)
#define PEN_PRESSURE_MAX    4095U
#define PEN_TILT_DEG_MAX    60

/* Conservative frame-level palm rejection: >=6 contacts packed into a small box
 * (<= 50mm x 42mm). Real 10-finger touches span far more area, so never dropped. */
#define PALM_MIN_CONTACTS   6U
#define PALM_MAX_SPAN_X     6000U
#define PALM_MAX_SPAN_Y     5000U

#ifdef CAIHONG_HOST_TEST
/* Deterministic clock hooks for host ASan/UBSan unit tests; never compiled
 * into the ARM64 driver (which reads cntpct_el0 / cntfrq_el0 directly). */
static uint64_t g_host_cntpct;
static uint64_t g_host_cntfrq = 19200000ULL;
#endif

static const uint8_t kTouchGuidConsoleDisplayState[16] = {
    0x56, 0x95, 0xe6, 0x6f, 0x4a, 0x70, 0xa0, 0x47,
    0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47
};

#define NVT_EVENT_BUF       0x125800U
#define NVT_CMD_ADDR        0x125850U
#define NVT_STATUS_ADDR     0x125860U
#define NVT_INFO_ADDR       0x125878U

#define FINGER_DESC_BYTES \
    0x05, 0x0D,                         /* Usage Page (Digitizers) */ \
    0x09, 0x22,                         /* Usage (Finger) */ \
    0xA1, 0x02,                         /* Collection (Logical) */ \
    0x09, 0x42,                         /*   Usage (Tip Switch) */ \
    0x09, 0x32,                         /*   Usage (In Range) */ \
    0x09, 0x47,                         /*   Usage (Confidence) */ \
    0x15, 0x00, 0x25, 0x01,             /*   Logical Min 0, Max 1 */ \
    0x75, 0x01, 0x95, 0x03, 0x81, 0x02, /*   3 bits Data/Var/Abs */ \
    0x75, 0x05, 0x95, 0x01, 0x81, 0x03, /*   5 bits Const pad */ \
    0x09, 0x51,                         /*   Usage (Contact Identifier) */ \
    0x75, 0x08, 0x95, 0x01,             /*   8 bits */ \
    0x15, 0x00, 0x26, 0xFF, 0x00,       /*   0..255 */ \
    0x81, 0x02,                         /*   Input */ \
    0x05, 0x01,                         /*   Usage Page (Generic Desktop) */ \
    0x09, 0x30,                         /*   Usage (X) */ \
    0x15, 0x00, 0x26, 0x2F, 0x75,       /*   Logical 0..29999 */ \
    0x35, 0x00, 0x46, 0xC4, 0x09,       /*   Physical 0..2500 (250.0mm) */ \
    0x55, 0x0E, 0x65, 0x11,             /*   Unit Exp -2 (0.1mm), cm */ \
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, /*   16-bit X */ \
    0x09, 0x31,                         /*   Usage (Y) */ \
    0x15, 0x00, 0x26, 0xCF, 0x52,       /*   Logical 0..21199 */ \
    0x35, 0x00, 0x46, 0xEA, 0x06,       /*   Physical 0..1770 (177.0mm) */ \
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, /*   16-bit Y */ \
    0x55, 0x00, 0x65, 0x00,             /*   Reset Unit */ \
    0xC0                                /* End Collection */

static const uint8_t g_TouchReportDesc[] = {
    0x05, 0x0D,                         /* Usage Page (Digitizers) */
    0x09, 0x04,                         /* Usage (Touch Screen) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, REPORT_ID_TOUCH,              /*   Report ID (1) */
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    FINGER_DESC_BYTES,
    0x05, 0x0D,                         /*   Usage Page (Digitizers) */
    0x09, 0x54,                         /*   Usage (Contact Count) */
    0x15, 0x00, 0x25, MAX_CONTACTS,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x56,                         /*   Usage (Scan Time) */
    0x55, 0x0C, 0x66, 0x01, 0x10,       /*   100us units */
    0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x55, 0x00, 0x65, 0x00,
    /* Feature Report ID 2: Contact Count Maximum */
    0x85, REPORT_ID_MAXCNT,
    0x09, 0x55,                         /*   Usage (Contact Count Maximum) */
    0x15, 0x00, 0x25, MAX_CONTACTS,
    0x75, 0x08, 0x95, 0x01, 0xB1, 0x02,
    /* Feature Report ID 3: Device Mode */
    0x85, REPORT_ID_DEVMODE,
    0x09, 0x52,                         /*   Usage (Device Mode) */
    0x09, 0x53,                         /*   Usage (Device Identifier) */
    0x15, 0x00, 0x25, 0x0A,
    0x75, 0x08, 0x95, 0x02, 0xB1, 0x02,
    /* Feature Report ID 0x10: Vendor High-Response Mode (request, applied) */
    0x06, 0x00, 0xFF,                   /*   Usage Page (Vendor 0xFF00) */
    0x09, 0x07,                         /*   Usage (0x07) */
    0x15, 0x00, 0x26, 0xFF, 0x7F,       /*   Logical 0..0x7FFF */
    0x35, 0x00, 0x46, 0xFF, 0x7F,       /*   Physical 0..0x7FFF */
    0x85, REPORT_ID_HIGH_RESP,          /*   Report ID (0x10) */
    0x75, 0x10, 0x95, 0x01,             /*   16-bit, 1 */
    0xB1, 0x02,                         /*   Feature (Data,Var,Abs) */
    0xC0,                               /* End Collection (Touch Screen) */
    /* Top-level collection: active pen (Report ID 0x0A) */
    0x05, 0x0D,                         /* Usage Page (Digitizers) */
    0x09, 0x02,                         /* Usage (Pen) */
    0xA1, 0x01,                         /* Collection (Application) */
    0x85, REPORT_ID_PEN,                /*   Report ID (0x0A) */
    0x09, 0x20,                         /*   Usage (Stylus) */
    0xA1, 0x00,                         /*   Collection (Physical) */
    0x09, 0x42,                         /*     Usage (Tip Switch) */
    0x09, 0x32,                         /*     Usage (In Range) */
    0x09, 0x44,                         /*     Usage (Barrel Switch) */
    0x09, 0x3C,                         /*     Usage (Invert) */
    0x09, 0x45,                         /*     Usage (Eraser) */
    0x15, 0x00, 0x25, 0x01,             /*     Logical Min 0, Max 1 */
    0x75, 0x01, 0x95, 0x05, 0x81, 0x02, /*     5 bits Data/Var/Abs */
    0x75, 0x03, 0x95, 0x01, 0x81, 0x03, /*     3 bits Const pad */
    0x05, 0x01,                         /*     Usage Page (Generic Desktop) */
    0x55, 0x0E, 0x65, 0x11,             /*     Unit Exp -2 (0.1mm), cm */
    0x09, 0x30,                         /*     Usage (X) */
    0x15, 0x00, 0x26, 0x2F, 0x75,       /*     Logical 0..29999 */
    0x35, 0x00, 0x46, 0xC4, 0x09,       /*     Physical 0..2500 (250.0mm) */
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, /*     16-bit X */
    0x09, 0x31,                         /*     Usage (Y) */
    0x15, 0x00, 0x26, 0xCF, 0x52,       /*     Logical 0..21199 */
    0x35, 0x00, 0x46, 0xEA, 0x06,       /*     Physical 0..1770 (177.0mm) */
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, /*     16-bit Y */
    0x55, 0x00, 0x65, 0x00,             /*     Reset Unit */
    0x05, 0x0D,                         /*     Usage Page (Digitizers) */
    0x09, 0x30,                         /*     Usage (Tip Pressure) */
    0x15, 0x00, 0x26, 0xFF, 0x0F,       /*     Logical 0..4095 (4096 levels) */
    0x35, 0x00, 0x46, 0xFF, 0x0F,       /*     Physical 0..4095 */
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, /*     16-bit Pressure */
    0x09, 0x3D,                         /*     Usage (X Tilt) */
    0x09, 0x3E,                         /*     Usage (Y Tilt) */
    0x15, 0xC4, 0x25, 0x3C,             /*     Logical -60..60 */
    0x35, 0xC4, 0x45, 0x3C,             /*     Physical -60..60 */
    0x65, 0x14,                         /*     Unit (degrees) */
    0x75, 0x08, 0x95, 0x02, 0x81, 0x02, /*     8-bit X Tilt, Y Tilt */
    0x55, 0x00, 0x65, 0x00,
    0xC0,                               /*   End Collection (Physical Stylus) */
    0xC0                                /* End Collection (Pen) */
};

static const HID_DESCRIPTOR g_TouchHidDesc = {
    sizeof(HID_DESCRIPTOR), 0x21, 0x0100, 0x00, 0x01,
    { { 0x22, (USHORT)sizeof(g_TouchReportDesc) } }
};

#pragma pack(push, 1)
typedef struct _HID_CONTACT {
    uint8_t  flags; /* bit0=Tip, bit1=InRange, bit2=Confidence */
    uint8_t  id;
    uint16_t x;
    uint16_t y;
} HID_CONTACT;

typedef struct _HID_TOUCH_REPORT {
    uint8_t     report_id;
    HID_CONTACT contacts[MAX_CONTACTS];
    uint8_t     contact_count;
    uint16_t    scan_time;
} HID_TOUCH_REPORT;

typedef struct _HID_PEN_REPORT {
    uint8_t  report_id;
    uint8_t  flags; /* bit0=Tip, bit1=InRange, bit2=Barrel, bit3=Invert, bit4=Eraser */
    uint16_t x;
    uint16_t y;
    uint16_t pressure; /* 0..4095 */
    int8_t   tilt_x;   /* -60..60 degrees */
    int8_t   tilt_y;   /* -60..60 degrees */
} HID_PEN_REPORT;
#pragma pack(pop)
_Static_assert(sizeof(HID_TOUCH_REPORT) == 1 + 10 * 6 + 1 + 2, "HID touch report size");
_Static_assert(sizeof(HID_PEN_REPORT) == 10, "HID pen report size");

/* Independent per-collection HID read queues (touch COL01 vs pen COL02).
 * Kit HID_READ_QUEUE_CAP is only 4; two collections plus a 4 ms poll can fill a
 * shared queue and make HIDCLASS get STATUS_DEVICE_BUSY or mix 64B/10B reports. */
#define TOUCH_READ_QCAP 16U
typedef struct _TOUCH_READ_QUEUE {
    PIRP    Irps[TOUCH_READ_QCAP];
    ULONG   Count;
    BOOLEAN Active;
} TOUCH_READ_QUEUE;

static inline VOID touch_cancel_read(PDEVICE_OBJECT Device, PIRP Irp) {
    (void)Device;
    TOUCH_READ_QUEUE *q = (TOUCH_READ_QUEUE *)Irp->Tail.DriverContext[0];
    if (q) {
        for (ULONG i = 0; i < q->Count; ++i) {
            if (q->Irps[i] == Irp) {
                for (ULONG j = i + 1U; j < q->Count; ++j) q->Irps[j - 1U] = q->Irps[j];
                q->Count--;
                q->Irps[q->Count] = NULL;
                break;
            }
        }
    }
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    hid_complete_irp(Irp, STATUS_CANCELLED, 0);
}

static inline NTSTATUS touch_queue_read(TOUCH_READ_QUEUE *q, PIRP irp) {
    KIRQL irql;
    NTSTATUS status;
    IoAcquireCancelSpinLock(&irql);
    if (!q->Active) {
        status = STATUS_DEVICE_NOT_READY;
    } else if (irp->Cancel) {
        status = STATUS_CANCELLED;
    } else if (q->Count >= TOUCH_READ_QCAP) {
        status = STATUS_DEVICE_BUSY;
    } else {
        IoMarkIrpPending(irp);
        irp->Tail.DriverContext[0] = q;
        irp->CancelRoutine = (PVOID)touch_cancel_read;
        q->Irps[q->Count++] = irp;
        status = STATUS_PENDING;
    }
    IoReleaseCancelSpinLock(irql);
    if (status != STATUS_PENDING) hid_complete_irp(irp, status, 0);
    return status;
}

static inline PIRP touch_take_read(TOUCH_READ_QUEUE *q) {
    KIRQL irql;
    PIRP irp = NULL;
    IoAcquireCancelSpinLock(&irql);
    if (q->Count > 0U) {
        irp = q->Irps[0];
        for (ULONG j = 1U; j < q->Count; ++j) q->Irps[j - 1U] = q->Irps[j];
        q->Count--;
        q->Irps[q->Count] = NULL;
        irp->CancelRoutine = NULL;
    }
    IoReleaseCancelSpinLock(irql);
    return irp;
}

static inline VOID touch_stop_reads(TOUCH_READ_QUEUE *q, NTSTATUS status) {
    PIRP pending[TOUCH_READ_QCAP];
    ULONG n = 0;
    KIRQL irql;
    IoAcquireCancelSpinLock(&irql);
    q->Active = FALSE;
    while (q->Count > 0U) {
        PIRP irp = q->Irps[--q->Count];
        q->Irps[q->Count] = NULL;
        if (irp) { irp->CancelRoutine = NULL; pending[n++] = irp; }
    }
    IoReleaseCancelSpinLock(irql);
    for (ULONG i = 0; i < n; ++i) hid_complete_irp(pending[i], status, 0);
}

static inline VOID touch_enable_read(TOUCH_READ_QUEUE *q) {
    KIRQL irql;
    IoAcquireCancelSpinLock(&irql);
    q->Active = TRUE;
    IoReleaseCancelSpinLock(irql);
}

typedef struct _TOUCH_EXT {
    volatile void *tlmm_va;
    PKINTERRUPT    irq_obj;
    KDPC           irq_dpc;
    TOUCH_READ_QUEUE touch_read;
    TOUCH_READ_QUEUE pen_read;
    KEVENT         irq_ev;
    KEVENT         stop_ev;
    PVOID          worker_thread;
    volatile LONG  stopping;
    volatile LONG  irq_count;
    volatile LONG  display_off;
    volatile LONG  disp_seen_on;
    volatile LONG  in_d3;
    volatile LONG  resume_pending;
    volatile LONG  high_response_mode;
    volatile LONG  applied_high_response;
    volatile LONG  hr_pending;
    volatile LONG  started;
    PVOID          disp_reg;
    PCALLBACK_OBJECT hall_cb;
    PVOID          hall_reg;
    volatile LONG  hall_closed;
    BOOLEAN        irq_connected;
    BOOLEAN        fast_spi;
    uint64_t       timer_hz;
    struct nvt_bus bus;
    struct nvt_chip chip;
    struct nvt_map board_map;
    uint8_t       *tx_buf;
    uint8_t       *rx_buf;
    uint32_t       prev_mask;
    uint16_t       prev_x[MAX_CONTACTS];
    uint16_t       prev_y[MAX_CONTACTS];
    uint16_t       scan_time_100us;
    uint32_t       packets_ok;
    uint32_t       packets_bad;
    uint32_t       palm_frames;
    /* Stylus-priority palm rejection state (touched only by TouchWorker;
     * timer initialized in TouchStart from cntfrq_el0). */
    struct nvt_stylus_gate stylus_gate;
    /* v2.8.6.0 daily touch polish (touched only by TouchWorker). */
    struct nvt_tap_filter tap_filter[MAX_CONTACTS];
    struct nvt_bezel_gate bezel_gate[MAX_CONTACTS];
    volatile LONG  lift_all_pending;
    uint32_t       grip_frames;
    uint32_t       tap_locked_frames;
    /* Pen subreport state (touched only by TouchWorker) */
    volatile LONG  pen_in_range;
    BOOLEAN        pen_release_pending;
    BOOLEAN        pen_have_last;
    BOOLEAN        pen_tip_logged;
    uint8_t        pen_last_report[sizeof(HID_PEN_REPORT)];
    uint16_t       pen_last_x;
    uint16_t       pen_last_y;
    int8_t         pen_last_tx;
    int8_t         pen_last_ty;
    uint32_t       pen_reports;
    uint32_t       pen_errors;
} TOUCH_EXT;

static TOUCH_EXT *get_ext(PDEVICE_OBJECT Dev) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    return (TOUCH_EXT *)h->MiniDeviceExtension;
}

static inline void pin_out(TOUCH_EXT *ext, uint32_t gpio, BOOLEAN high) {
    mmio_write32(ext->tlmm_va, TLMM_GPIO_IN_OUT(gpio), high ? 2U : 0U);
}

static inline uint32_t pin_in(TOUCH_EXT *ext, uint32_t gpio) {
    return mmio_read32(ext->tlmm_va, TLMM_GPIO_IN_OUT(gpio)) & 1U;
}

static inline void touch_dsb_sy(void) {
#ifndef CAIHONG_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static inline void spi_half_period(TOUCH_EXT *ext, BOOLEAN bulk) {
#ifdef CAIHONG_HOST_TEST
    (void)ext; (void)bulk;
#else
    if (!bulk || ext->timer_hz != 19200000ULL) {
        KeStallExecutionProcessor(1);
        return;
    }
    uint64_t begin, now;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(begin));
    do {
        __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(now));
    } while ((now - begin) < 4ULL);
#endif
}

static int bb_spi_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len) {
    TOUCH_EXT *ext = (TOUCH_EXT *)ctx;
    if (!tx || !len || len > NVT_TRANSFER_LEN + 1U) return NVT_ERR_PARAM;
    BOOLEAN bulk = (ext->fast_spi || (!rx && len > 255U));
    pin_out(ext, GPIO_CS, FALSE);
    KeStallExecutionProcessor(1);
    for (size_t i = 0; i < len; i++) {
        uint8_t out_b = tx[i];
        uint8_t in_b = 0;
        for (unsigned bit = 0; bit < 8; bit++) {
            pin_out(ext, GPIO_MOSI, (out_b & (0x80U >> bit)) != 0);
            spi_half_period(ext, bulk);
            pin_out(ext, GPIO_CLK, TRUE);
            spi_half_period(ext, bulk);
            if (rx) {
                in_b = (uint8_t)((in_b << 1) | (uint8_t)pin_in(ext, GPIO_MISO));
            }
            pin_out(ext, GPIO_CLK, FALSE);
        }
        if (rx) rx[i] = in_b;
    }
    KeStallExecutionProcessor(1);
    pin_out(ext, GPIO_CS, TRUE);
    KeStallExecutionProcessor(1);
    return 0;
}

static void bb_delay_ms(void *ctx, unsigned ms) {
    (void)ctx;
    ws_sleep_ms(ms);
}

static void touch_reset_hw(TOUCH_EXT *ext) {
    pin_out(ext, GPIO_RESET, FALSE);
    ws_sleep_ms(10);
    pin_out(ext, GPIO_RESET, TRUE);
    ws_sleep_ms(30);
}

static void touch_take_pins(TOUCH_EXT *ext) {
    /* Configure GPIO 48..51 as GPIO func 0 (6mA drive), GPIO 161 reset (8mA out), GPIO 162 IRQ (8mA in, no pull) */
    uint32_t c_miso = mmio_read32(ext->tlmm_va, TLMM_GPIO_CFG(GPIO_MISO));
    mmio_write32(ext->tlmm_va, TLMM_GPIO_CFG(GPIO_MISO), (c_miso & ~(0x3FFU)) | (2U << 6)); /* in, func0, 6mA, no pull */

    const uint32_t out_pins[4] = { GPIO_CS, GPIO_CLK, GPIO_MOSI, GPIO_RESET };
    for (unsigned i = 0; i < 4; i++) {
        uint32_t g = out_pins[i];
        pin_out(ext, g, (g == GPIO_CS));
        uint32_t drv = (g == GPIO_RESET) ? 3U : 2U; /* 8mA for reset, 6mA for SPI */
        uint32_t c = mmio_read32(ext->tlmm_va, TLMM_GPIO_CFG(g));
        mmio_write32(ext->tlmm_va, TLMM_GPIO_CFG(g), (c & ~(0x3FFU)) | (drv << 6) | (1U << 9));
    }

    uint32_t c_irq = mmio_read32(ext->tlmm_va, TLMM_GPIO_CFG(GPIO_IRQ));
    mmio_write32(ext->tlmm_va, TLMM_GPIO_CFG(GPIO_IRQ), (c_irq & ~(0x3FFU)) | (3U << 6)); /* in, func0, 8mA, no pull */
    touch_reset_hw(ext);
}

static BOOLEAN touch_cmd(TOUCH_EXT *ext, const uint8_t *bytes, unsigned len) {
    uint8_t reply = 0xFFU;
    if (nvt_write(&ext->chip, NVT_CMD_ADDR, bytes, len) != 0) return FALSE;
    for (unsigned i = 0; i < 5 && reply != 0; i++) {
        ws_sleep_ms(20);
        if (nvt_read(&ext->chip, NVT_CMD_ADDR, &reply, 1) != 0) return FALSE;
    }
    return reply == 0;
}

static void log_line(const char *tag, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    char line[160];
    size_t pos = 0;
    ws_append_str(line, sizeof(line), &pos, tag);
    ws_append_str(line, sizeof(line), &pos, " a=0x"); ws_append_u64(line, sizeof(line), &pos, a, 1);
    ws_append_str(line, sizeof(line), &pos, " b=0x"); ws_append_u64(line, sizeof(line), &pos, b, 1);
    ws_append_str(line, sizeof(line), &pos, " c=0x"); ws_append_u64(line, sizeof(line), &pos, c, 1);
    ws_append_str(line, sizeof(line), &pos, " d=0x"); ws_append_u64(line, sizeof(line), &pos, d, 1);
    ws_append_str(line, sizeof(line), &pos, "\r\n");
    ws_log_write(TOUCH_LOG_PATH, line);
}

static inline uint64_t rd_cntpct(void) {
#ifdef CAIHONG_HOST_TEST
    return __atomic_load_n(&g_host_cntpct, __ATOMIC_RELAXED);
#else
    uint64_t v;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(v));
    return v;
#endif
}

static void log_diag(uint32_t irq_ok, uint32_t gpio_in, uint32_t raw_edge,
                     const uint8_t *rx, uint32_t packets_bad, ULONG hid_q, ULONG pen_q,
                     LONG d3, LONG disp) {
    char line[192];
    size_t pos = 0;
    static const char kHex[] = "0123456789ABCDEF";
    ws_append_str(line, sizeof(line), &pos, "CaihongTouch: diag irq_ok=");
    ws_append_u64(line, sizeof(line), &pos, irq_ok, 0);
    ws_append_str(line, sizeof(line), &pos, " gpio162_in=");
    ws_append_u64(line, sizeof(line), &pos, gpio_in, 0);
    ws_append_str(line, sizeof(line), &pos, " raw_edge=");
    ws_append_u64(line, sizeof(line), &pos, raw_edge, 0);
    ws_append_str(line, sizeof(line), &pos, " rx[2..5]=0x");
    if (rx) {
        for (unsigned i = 0; i < 4U; i++) {
            uint8_t b = rx[2U + i];
            char h[3] = { kHex[b >> 4], kHex[b & 0x0FU], 0 };
            ws_append_str(line, sizeof(line), &pos, h);
        }
    } else {
        ws_append_str(line, sizeof(line), &pos, "--------");
    }
    ws_append_str(line, sizeof(line), &pos, " packets_bad=");
    ws_append_u64(line, sizeof(line), &pos, packets_bad, 0);
    ws_append_str(line, sizeof(line), &pos, " hid_read_queued=");
    ws_append_u64(line, sizeof(line), &pos, hid_q, 0);
    ws_append_str(line, sizeof(line), &pos, " pen_queue=");
    ws_append_u64(line, sizeof(line), &pos, pen_q, 0);
    ws_append_str(line, sizeof(line), &pos, " d3=");
    ws_append_u64(line, sizeof(line), &pos, (uint32_t)d3, 0);
    ws_append_str(line, sizeof(line), &pos, " disp_off=");
    ws_append_u64(line, sizeof(line), &pos, (uint32_t)disp, 0);
    ws_append_str(line, sizeof(line), &pos, "\r\n");
    ws_log_write(TOUCH_LOG_PATH, line);
}

static BOOLEAN touch_init_hw(TOUCH_EXT *ext) {
    const uint8_t *fw_img = g_Opd2404TouchFw;
    size_t fw_sz = sizeof(g_Opd2404TouchFw);
    struct nvt_fw *fw = (struct nvt_fw *)ExAllocatePool2(0x40ULL, sizeof(struct nvt_fw), 0x54434846U);
    if (!fw) return FALSE;

    int rc = nvt_fw_parse(fw, fw_img, fw_sz);
    if (rc == 0 && fw->count >= 2) {
        /* OPD2404 no-flash FW carries hardware golden ILM/DLM CRCs at +0x18 and +0x1C */
        for (unsigned i = 0; i < 2; i++) {
            const uint8_t *w = fw_img + 0x18U + 4U * i;
            fw->part[i].crc = (uint32_t)w[0] | ((uint32_t)w[1] << 8) | ((uint32_t)w[2] << 16) | ((uint32_t)w[3] << 24);
        }
    }

    ext->fast_spi = FALSE;
    if (rc == 0) rc = nvt_identify(&ext->chip);
    uint32_t chip_id = ((uint32_t)ext->chip.id[3] << 16) | ((uint32_t)ext->chip.id[4] << 8) | ext->chip.id[5];
    log_line("CaihongTouch: identify", (uint32_t)rc, chip_id, (uint32_t)ext->chip.cascade, (uint32_t)fw_sz);

    if (rc == 0 && ext->chip.map) {
        ext->board_map = *ext->chip.map;
        ext->board_map.event_buf = NVT_EVENT_BUF;
        ext->chip.map = &ext->board_map;
        rc = nvt_download_firmware(&ext->chip, fw);
        log_line("CaihongTouch: download", (uint32_t)rc, ext->chip.dl_stage, ext->chip.dl_attempt, ext->chip.crc_flags);
    }

    ExFreePoolWithTag(fw, 0x54434846U);
    if (rc != 0) return FALSE;

    uint8_t info[38];
    for (size_t i = 0; i < sizeof(info); i++) info[i] = 0;
    rc = nvt_read(&ext->chip, NVT_INFO_ADDR, info, sizeof(info));
    uint32_t pid = ((uint32_t)info[35] << 8) | info[34];
    log_line("CaihongTouch: info", (uint32_t)rc, info[0], info[12], pid);

    /* Send OPD2404 Huaxing landscape panel normal init sequence */
    static const struct { uint8_t b[3]; uint8_t len; } cmds[] = {
        { { 0x7C, 0x28, 0x00 }, 2 },
        { { 0x7E, 0x00, 0x00 }, 1 },
        { { 0x7F, 0x0D, 0xFF }, 3 },
        { { 0x7F, 0x0C, 0xFF }, 3 },
        { { 0x7F, 0x11, 0x00 }, 2 },
        { { 0x7F, 0x07, 0x00 }, 2 },
    };
    uint32_t acks = 0;
    for (unsigned i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        if (!touch_cmd(ext, cmds[i].b, cmds[i].len)) break;
        acks++;
    }
    uint8_t status = 0;
    for (unsigned i = 0; i < 16; i++) {
        if (nvt_read(&ext->chip, NVT_STATUS_ADDR, &status, 1) == 0 && status >= 0xA3U && status <= 0xAFU) break;
        ws_sleep_ms(20);
    }
    log_line("CaihongTouch: modes", acks, status, 0, 0);

    ext->fast_spi = TRUE;
    if (nvt_set_page(&ext->chip, NVT_EVENT_BUF) != 0) return FALSE;
    return TRUE;
}

static void touch_arm_irq(TOUCH_EXT *ext) {
    /* SM8650 (Lanai) TLMM GPIO_INTR_CFG: TARGET is bits [10:8] (3=APPS -> 0x300),
     * RAW_STATUS_EN=bit4 (0x10), DETECT=2 falling (0x08), POLARITY=1 (0x02), EN=bit0 (0x01).
     * Exact match to working OPD2404 UniXNU PadTouchGpio.inc (0x1a + (3u << 8) + 1u). */
    if (!ext->tlmm_va) return;
    uint32_t cfg = mmio_read32(ext->tlmm_va, TLMM_GPIO_INTR_CFG(GPIO_IRQ));
    cfg &= ~((7U << 8) | 0x1FU);
    cfg |= (3U << 8) | 0x1AU;
    mmio_write32(ext->tlmm_va, TLMM_GPIO_INTR_CFG(GPIO_IRQ), cfg);
    mmio_write32(ext->tlmm_va, TLMM_GPIO_INTR_STAT(GPIO_IRQ), 0U);
    mmio_write32(ext->tlmm_va, TLMM_GPIO_INTR_CFG(GPIO_IRQ), cfg | 1U);
    (void)mmio_read32(ext->tlmm_va, TLMM_GPIO_INTR_CFG(GPIO_IRQ));
    touch_dsb_sy();
}

static void touch_disarm_irq(TOUCH_EXT *ext) {
    if (!ext->tlmm_va) return;
    uint32_t cfg = mmio_read32(ext->tlmm_va, TLMM_GPIO_INTR_CFG(GPIO_IRQ));
    mmio_write32(ext->tlmm_va, TLMM_GPIO_INTR_CFG(GPIO_IRQ), cfg & ~1U);
    mmio_write32(ext->tlmm_va, TLMM_GPIO_INTR_STAT(GPIO_IRQ), 0U);
    (void)mmio_read32(ext->tlmm_va, TLMM_GPIO_INTR_CFG(GPIO_IRQ));
    touch_dsb_sy();
}

static BOOLEAN touch_is_suspended(TOUCH_EXT *ext) {
    /* Only the display-off callback suspends touch. A spurious D3 on the FDO at boot
     * must never freeze the poll loop (diagnostic log still reports d3 state). */
    return __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0;
}

static void touch_apply_high_response(TOUCH_EXT *ext) {
    LONG want = __atomic_load_n(&ext->high_response_mode, __ATOMIC_ACQUIRE) ? 1L : 0L;
    LONG cur = __atomic_load_n(&ext->applied_high_response, __ATOMIC_ACQUIRE);
    if (want == cur) return;
    /* OPD2404 NT36532 (stock GPIO-SPI firmware) has no NT36532E 0xBF host command
     * interface: nvt_set_custom_cmd(0x01/0x0F) always times out (-110) and leaves
     * 0xBF stuck in NVT_CMD_ADDR (0x125850). Stock UniXNU driver never sends these;
     * active scan is already active after the 0x7C/0x7E/0x7F normal-mode sequence.
     * Never poke the command register here so touch scanning cannot be disturbed. */
    __atomic_store_n(&ext->applied_high_response, want, __ATOMIC_RELEASE);
    ws_log_write(TOUCH_LOG_PATH, "CaihongTouch: high-response cmd skipped (unsupported on OPD2404 NT36532)\r\n");
}

static NTSTATUS TouchDispCb(const void *SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    TOUCH_EXT *ext = (TOUCH_EXT *)Context;
    if (!ext || !Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    ULONG state = *(const ULONG *)Value;
    if (state != 0U) {
        __atomic_store_n(&ext->disp_seen_on, 1L, __ATOMIC_RELEASE);
    } else if (__atomic_load_n(&ext->disp_seen_on, __ATOMIC_ACQUIRE) == 0L) {
        /* Basic Display Adapter reports 0 on initial callback; do not suspend touch until a real 1->0 transition. */
        return STATUS_SUCCESS;
    }
    LONG off = (state == 0U) ? 1L : 0L;
    if (__atomic_exchange_n(&ext->display_off, off, __ATOMIC_ACQ_REL) != off) {
        log_line("CaihongTouch: display state", state, (uint32_t)ext->disp_seen_on, (uint32_t)off, 0);
        if (!off) __atomic_store_n(&ext->resume_pending, 1L, __ATOMIC_RELEASE);
        KeSetEvent(&ext->irq_ev, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

static VOID TouchHallCallback(PVOID Context, PVOID Arg1, PVOID Arg2) {
    (void)Arg2;
    TOUCH_EXT *ext = (TOUCH_EXT *)Context;
    if (ext) {
        __atomic_store_n(&ext->hall_closed, (Arg1 != NULL) ? 1L : 0L, __ATOMIC_RELEASE);
    }
}

/* True while finger HID reports must be suppressed: either the magnetic cover
 * is closed (Hall) or the stylus is active / inside its 250 ms hysteresis
 * window after leaving range. */
static inline BOOLEAN touch_fingers_gated(TOUCH_EXT *ext, uint64_t now_ticks) {
    if (__atomic_load_n(&ext->hall_closed, __ATOMIC_ACQUIRE) != 0) return TRUE;
    return nvt_stylus_gate_suppressed(&ext->stylus_gate, now_ticks) ? TRUE : FALSE;
}

/* Clear per-contact tap-lock and bezel-grip state so no stale anchor or
 * suppression survives Hall gating, stylus priority, or suspend/resume. */
static void touch_reset_input_filters(TOUCH_EXT *ext) {
    for (unsigned s = 0; s < MAX_CONTACTS; s++) {
        nvt_tap_filter_reset(&ext->tap_filter[s]);
        nvt_bezel_gate_reset(&ext->bezel_gate[s]);
    }
}

static void emit_hid_report(TOUCH_EXT *ext, const uint8_t *pkt) {
    uint32_t cur_mask = 0;
    uint16_t cur_x[MAX_CONTACTS], cur_y[MAX_CONTACTS];
    for (unsigned i = 0; i < MAX_CONTACTS; i++) { cur_x[i] = 0; cur_y[i] = 0; }

    if (touch_fingers_gated(ext, rd_cntpct())) {
        /* Hall cover closed or stylus active (in range / tip down) plus its
         * 250 ms post-range hysteresis: if any finger was down, fall through
         * with cur_mask == 0 to emit one clean all-fingers-up report
         * (flags=0x04), then suppress all finger contacts until gating clears.
         * pkt may be NULL when the worker services gating on an idle frame. */
        touch_reset_input_filters(ext);
        if (ext->prev_mask == 0U) return;
    } else if (pkt != NULL) {
        uint32_t present_mask = 0;
        for (unsigned i = 0; i < MAX_CONTACTS; i++) {
            const uint8_t *p = pkt + 6U * i;
            unsigned id = p[0] >> 3;
            unsigned st = p[0] & 7U;
            if (id == 0 || id > MAX_CONTACTS || (st != 1U && st != 2U)) continue;
            unsigned raw_x = ((unsigned)p[1] << 8) | p[2];
            unsigned raw_y = ((unsigned)p[3] << 8) | p[4];
            if (raw_x >= 21200U || raw_y >= 30000U) return; /* malformed frame */
            unsigned slot = id - 1U;
            int lx = (int)raw_y;               /* Landscape X: 0..29999 */
            int ly = (int)(21199U - raw_x);    /* Landscape Y: 0..21199 */
            present_mask |= (1U << slot);
            /* v2.8.6.0 bezel accidental palm rejection: reject wide/heavy or
             * stationary grip contacts in the outermost 2% left/right X margin.
             * Deliberate inward swipes, normal taps and stylus reports pass. */
            if (nvt_bezel_gate_step(&ext->bezel_gate[slot], lx, ly, (int)p[5]) != 0) {
                nvt_tap_filter_reset(&ext->tap_filter[slot]);
                __atomic_fetch_add(&ext->grip_frames, 1U, __ATOMIC_RELAXED);
                continue;
            }
            /* v2.8.6.0 micro-jitter tap stabilization: rock-steady touch-down
             * anchor through the deadzone, raw 1:1 after the ~6 px breakout. */
            if (nvt_tap_filter_apply(&ext->tap_filter[slot], (int)p[5], &lx, &ly) != 0) {
                __atomic_fetch_add(&ext->tap_locked_frames, 1U, __ATOMIC_RELAXED);
            }
            cur_mask |= (1U << slot);
            cur_x[slot] = (uint16_t)lx;
            cur_y[slot] = (uint16_t)ly;
        }
        for (unsigned s = 0; s < MAX_CONTACTS; s++) {
            if (!(present_mask & (1U << s))) {
                nvt_tap_filter_reset(&ext->tap_filter[s]);
                nvt_bezel_gate_reset(&ext->bezel_gate[s]);
            }
        }

        /* Conservative palm rejection: only suppress frames where >=6 contacts are
         * crammed into a small palm-sized box. Normal 10-finger frames are never
         * affected because ten fingertips cannot fit in 50mm x 42mm. */
        if (cur_mask != 0U) {
            unsigned active = 0;
            unsigned min_x = 0xFFFFU, max_x = 0U, min_y = 0xFFFFU, max_y = 0U;
            for (unsigned s = 0; s < MAX_CONTACTS; s++) {
                if (!(cur_mask & (1U << s))) continue;
                active++;
                if (cur_x[s] < min_x) min_x = cur_x[s];
                if (cur_x[s] > max_x) max_x = cur_x[s];
                if (cur_y[s] < min_y) min_y = cur_y[s];
                if (cur_y[s] > max_y) max_y = cur_y[s];
            }
            if (active >= PALM_MIN_CONTACTS &&
                (max_x - min_x) <= PALM_MAX_SPAN_X &&
                (max_y - min_y) <= PALM_MAX_SPAN_Y) {
                __atomic_fetch_add(&ext->palm_frames, 1U, __ATOMIC_RELAXED);
                return;
            }
        }
    } else {
        /* pkt == NULL forced release (D3/S0ix suspend, D0 resume, lid close):
         * always fall through with cur_mask == 0 so any held contact lifts. */
        if (ext->prev_mask == 0U) return;
    }

    uint32_t union_mask = cur_mask | ext->prev_mask;
    if (union_mask == 0U) return;

    HID_TOUCH_REPORT rep;
    for (size_t i = 0; i < sizeof(rep); i++) ((uint8_t *)&rep)[i] = 0;
    rep.report_id = REPORT_ID_TOUCH;
    uint8_t cnt = 0;
    for (unsigned s = 0; s < MAX_CONTACTS; s++) {
        if (!(union_mask & (1U << s))) continue;
        BOOLEAN active = (cur_mask & (1U << s)) != 0U;
        rep.contacts[cnt].flags = active ? 0x07U : 0x04U; /* Tip+InRange+Conf vs Lift+Conf */
        rep.contacts[cnt].id = (uint8_t)(s + 1U);
        rep.contacts[cnt].x = active ? cur_x[s] : ext->prev_x[s];
        rep.contacts[cnt].y = active ? cur_y[s] : ext->prev_y[s];
        cnt++;
    }
    rep.contact_count = cnt;
    rep.scan_time = hid_scan_time_100us();

    ext->prev_mask = cur_mask;
    for (unsigned s = 0; s < MAX_CONTACTS; s++) {
        if (cur_mask & (1U << s)) {
            ext->prev_x[s] = cur_x[s];
            ext->prev_y[s] = cur_y[s];
        }
    }

    PIRP irp = touch_take_read(&ext->touch_read);
    if (irp) {
        PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(irp);
        ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
        if (irp->UserBuffer && out_len >= sizeof(rep)) {
            for (size_t i = 0; i < sizeof(rep); i++) ((uint8_t *)irp->UserBuffer)[i] = ((const uint8_t *)&rep)[i];
            hid_complete_irp(irp, STATUS_SUCCESS, sizeof(rep));
        } else {
            hid_complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
    }
}

/* v2.8.6.0: guarantee a clean all-contacts-up HID report and reset every
 * per-contact filter before D3/S0ix suspend, on D0 resume and on Hall
 * lid-close, so Modern Standby can never leave a phantom stuck touch point. */
static void touch_release_all_contacts(TOUCH_EXT *ext) {
    emit_hid_report(ext, NULL);
    touch_reset_input_filters(ext);
}

static BOOLEAN emit_pen_report(TOUCH_EXT *ext, const HID_PEN_REPORT *rep) {
    const uint8_t *src = (const uint8_t *)rep;
    BOOLEAN same = ext->pen_have_last;
    if (same) {
        for (size_t i = 0; i < sizeof(HID_PEN_REPORT); i++) {
            if (src[i] != ext->pen_last_report[i]) { same = FALSE; break; }
        }
    }
    if (same) return TRUE;
    PIRP irp = touch_take_read(&ext->pen_read);
    if (!irp) return FALSE;
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(irp);
    ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
    if (out_len < sizeof(HID_PEN_REPORT) || !irp->UserBuffer) {
        hid_complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        return FALSE;
    }
    for (size_t i = 0; i < sizeof(HID_PEN_REPORT); i++) {
        ((uint8_t *)irp->UserBuffer)[i] = src[i];
        ext->pen_last_report[i] = src[i];
    }
    ext->pen_have_last = TRUE;
    hid_complete_irp(irp, STATUS_SUCCESS, sizeof(HID_PEN_REPORT));
    return TRUE;
}

static void pen_try_release(TOUCH_EXT *ext) {
    if (!ext->pen_in_range && !ext->pen_release_pending) return;
    HID_PEN_REPORT rep;
    for (size_t i = 0; i < sizeof(rep); i++) ((uint8_t *)&rep)[i] = 0;
    rep.report_id = REPORT_ID_PEN;
    rep.x = ext->pen_last_x;
    rep.y = ext->pen_last_y;
    rep.tilt_x = ext->pen_last_tx;
    rep.tilt_y = ext->pen_last_ty;
    if (emit_pen_report(ext, &rep)) {
        if (ext->pen_in_range) ws_log_write(TOUCH_LOG_PATH, "CaihongTouch: pen out of range\r\n");
        ext->pen_in_range = 0;
        ext->pen_release_pending = FALSE;
    } else {
        ext->pen_release_pending = TRUE;
    }
}

/* Parse the 14-byte OPD2404 NT36532 pen subreport that follows the 65-byte finger packet.
 * Completely independent of the finger checksum/HID path (own checksum, own report ID). */
static void handle_pen_subreport(TOUCH_EXT *ext, const uint8_t *q) {
    if (__atomic_load_n(&ext->hall_closed, __ATOMIC_ACQUIRE) != 0) {
        /* Magnetic cover closed: never emit stylus reports (worker releases pen state). */
        return;
    }
    if (q[0] != 0x01U && q[0] != 0xFFU) return;
    uint8_t sum = 0;
    for (unsigned i = 0; i < NVT_PEN_SUBREPORT; i++) sum = (uint8_t)(sum + q[i]);
    if (sum != 0U) { if (q[0] == 0x01U) ext->pen_errors++; return; }
    unsigned pressure_raw = ((unsigned)q[5] << 8) | q[6];
    if (q[0] == 0xFFU || (pressure_raw == 0U && q[9] == 0U && q[10] == 0U)) {
        /* Stylus left range (or idle subreport): arm the 250 ms finger
         * suppression hysteresis once per stroke, then release the pen. */
        nvt_stylus_gate_pen_release(&ext->stylus_gate, rd_cntpct());
        pen_try_release(ext);
        return;
    }
    unsigned raw_x = ((unsigned)q[1] << 8) | q[2];
    unsigned raw_y = ((unsigned)q[3] << 8) | q[4];
    int raw_tx = (int)(int8_t)q[7];
    int raw_ty = (int)(int8_t)q[8];
    if (raw_x >= 21200U || raw_y >= 30000U || pressure_raw >= 16384U ||
        raw_tx < -PEN_TILT_DEG_MAX || raw_tx > PEN_TILT_DEG_MAX ||
        raw_ty < -PEN_TILT_DEG_MAX || raw_ty > PEN_TILT_DEG_MAX) {
        ext->pen_errors++;
        return;
    }
    /* 14-bit hardware pressure (0..16383) -> 12-bit HID range (0..4095, 4096 levels) */
    unsigned pressure = pressure_raw >> 2;
    if (pressure_raw != 0U && pressure == 0U) pressure = 1U;
    if (pressure > PEN_PRESSURE_MAX) pressure = PEN_PRESSURE_MAX;
    uint8_t flags = 0x02U; /* In Range */
    if (pressure_raw != 0U) flags |= 0x01U; /* Tip Switch */
    if (q[11] & 0x01U) flags |= 0x04U;      /* Barrel Switch */
    if (q[11] & 0x02U) flags |= 0x18U;      /* second barrel button -> Invert + Eraser */
    /* Landscape orientation matches the finger path: X=raw_y, Y=21199-raw_x;
     * tilt rotates the same way: X Tilt=raw TX tiltY, Y Tilt=-raw tiltX. */
    int tilt_x = raw_ty;
    int tilt_y = -raw_tx;
    if (tilt_x < -PEN_TILT_DEG_MAX) tilt_x = -PEN_TILT_DEG_MAX;
    if (tilt_x > PEN_TILT_DEG_MAX) tilt_x = PEN_TILT_DEG_MAX;
    if (tilt_y < -PEN_TILT_DEG_MAX) tilt_y = -PEN_TILT_DEG_MAX;
    if (tilt_y > PEN_TILT_DEG_MAX) tilt_y = PEN_TILT_DEG_MAX;
    HID_PEN_REPORT rep;
    for (size_t i = 0; i < sizeof(rep); i++) ((uint8_t *)&rep)[i] = 0;
    rep.report_id = REPORT_ID_PEN;
    rep.flags = flags;
    rep.x = (uint16_t)raw_y;
    rep.y = (uint16_t)(21199U - raw_x);
    rep.pressure = (uint16_t)pressure;
    rep.tilt_x = (int8_t)tilt_x;
    rep.tilt_y = (int8_t)tilt_y;
    ext->pen_in_range = 1;
    ext->pen_release_pending = FALSE;
    ext->pen_reports++;
    /* Active stylus (InRange hover or TipSwitch down): suppress finger HID
     * reports and refresh the 250 ms post-range hysteresis deadline. */
    nvt_stylus_gate_pen_active(&ext->stylus_gate, rd_cntpct());
    ext->pen_last_x = rep.x;
    ext->pen_last_y = rep.y;
    ext->pen_last_tx = rep.tilt_x;
    ext->pen_last_ty = rep.tilt_y;
    if (ext->pen_reports == 1U) log_line("CaihongTouch: first pen subreport", q[0], q[1], q[5], q[6]);
    if ((flags & 0x01U) && !ext->pen_tip_logged) {
        ext->pen_tip_logged = TRUE;
        log_line("CaihongTouch: pen tip down", rep.x, rep.y, rep.pressure, (uint32_t)(uint8_t)rep.tilt_x);
    }
    (void)emit_pen_report(ext, &rep);
}

/* Magnetic cover closed: cleanly release an active/pending pen report and any
 * held finger contacts, clear the stylus hysteresis state, and keep both
 * finger and stylus inputs suppressed until the Hall callback reports open. */
static BOOLEAN touch_service_cover_closed(TOUCH_EXT *ext) {
    if (__atomic_load_n(&ext->hall_closed, __ATOMIC_ACQUIRE) == 0) return FALSE;
    nvt_stylus_gate_reset(&ext->stylus_gate, ext->timer_hz);
    if (ext->pen_in_range || ext->pen_release_pending) pen_try_release(ext);
    touch_release_all_contacts(ext);
    return TRUE;
}

static VOID TouchDpc(PKDPC Dpc, PVOID Ctx, PVOID A1, PVOID A2) {
    (void)Dpc; (void)A1; (void)A2;
    TOUCH_EXT *ext = (TOUCH_EXT *)Ctx;
    if (ext && __atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) == 0) {
        KeSetEvent(&ext->irq_ev, IO_NO_INCREMENT, FALSE);
    }
}

static BOOLEAN TouchIsr(PKINTERRUPT Interrupt, PVOID ServiceContext) {
    (void)Interrupt;
    PDEVICE_OBJECT dev = (PDEVICE_OBJECT)ServiceContext;
    TOUCH_EXT *ext = get_ext(dev);
    if (!ext || !ext->tlmm_va) return FALSE;
    if (!sm8550_gpio_intr_pending(ext->tlmm_va, GPIO_IRQ)) return FALSE;
    sm8550_gpio_intr_clear(ext->tlmm_va, GPIO_IRQ);
    __atomic_fetch_add(&ext->irq_count, 1, __ATOMIC_RELEASE);
    KeInsertQueueDpc(&ext->irq_dpc, NULL, NULL);
    return TRUE;
}

static VOID NTAPI TouchWorker(PVOID Ctx) {
    TOUCH_EXT *ext = (TOUCH_EXT *)Ctx;
    if (!touch_init_hw(ext)) {
        ws_log_write(TOUCH_LOG_PATH, "CaihongTouch: init failed, worker exiting\r\n");
        PsTerminateSystemThread(STATUS_SUCCESS);
        return;
    }

    touch_apply_high_response(ext);
    sm8550_gpio_intr_clear(ext->tlmm_va, GPIO_IRQ);
    touch_arm_irq(ext);
    ws_log_write(TOUCH_LOG_PATH, "CaihongTouch: READY (3000x2120 10-finger + pen live)\r\n");

    /* 2 dummy bytes + 65-byte finger packet + 14-byte pen subreport */
    uint8_t zero_tx[TOUCH_READ_LEN];
    uint8_t rx[TOUCH_READ_LEN];
    for (size_t i = 0; i < sizeof(zero_tx); i++) zero_tx[i] = 0;

    /* Pure IRQ-driven (0 Hz) when active: GPIO162 reads low at idle on OPD2404, so
     * polling on pin level hammers the event buffer mid-update and corrupts frames.
     * 500 ms wake is used only for the one-shot 3 s bring-up diagnostic / IRQ fallback. */
    LARGE_INTEGER fallback_iv = { .QuadPart = -500000LL };
    BOOLEAN irq_ok = ext->irq_connected;
    LONG last_irq = 0;
    BOOLEAN suspended = FALSE;
    uint64_t diag_start = rd_cntpct();
    BOOLEAN diag_done = FALSE;

    while (__atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) == 0) {
        /* D3/S0ix entry or D0 wake armed by TouchPower: lift any held contacts
         * and reset touch filters before touching the bus again. */
        if (__atomic_exchange_n(&ext->lift_all_pending, 0L, __ATOMIC_ACQ_REL) != 0L) {
            touch_release_all_contacts(ext);
        }
        /* One-shot bring-up diagnostic ~3 s after READY: reports IRQ/pin/raw/bus state
         * even if no touch frame ever arrives. */
        if (!diag_done && (rd_cntpct() - diag_start) >= (3ULL * ext->timer_hz)) {
            diag_done = TRUE;
            uint32_t gin = mmio_read32(ext->tlmm_va, TLMM_GPIO_IN_OUT(GPIO_IRQ)) & 1U;
            uint32_t raw = sm8550_gpio_intr_pending(ext->tlmm_va, GPIO_IRQ) ? 1U : 0U;
            int drc = bb_spi_xfer(ext, zero_tx, rx, sizeof(zero_tx));
            log_diag(irq_ok ? 1U : 0U, gin, raw, drc == 0 ? rx : NULL,
                     ext->packets_bad, ext->touch_read.Count, ext->pen_read.Count,
                     __atomic_load_n(&ext->in_d3, __ATOMIC_ACQUIRE),
                     __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE));
        }

        if (touch_is_suspended(ext)) {
            if (!suspended) {
                suspended = TRUE;
                /* v2.8.6.0: emit clean all-fingers-up HID lift + reset filters
                 * before parking SPI for Modern Standby / display off. */
                touch_release_all_contacts(ext);
                touch_disarm_irq(ext);
            }
            /* Modern Standby / display off: stop SPI reads and wait at 0 Hz once the
             * 3 s diagnostic has fired. Woken by display/D3 callback or stop event. */
            LARGE_INTEGER *pto = (irq_ok && diag_done) ? NULL : &fallback_iv;
            (void)KeWaitForSingleObject(&ext->irq_ev, Executive, KernelMode, FALSE, pto);
            continue;
        }

        if (suspended) {
            suspended = FALSE;
            __atomic_store_n(&ext->resume_pending, 0, __ATOMIC_RELEASE);
            if (nvt_set_page(&ext->chip, NVT_EVENT_BUF) != 0) { /* retry next wake */ }
            sm8550_gpio_intr_clear(ext->tlmm_va, GPIO_IRQ);
            touch_arm_irq(ext);
            last_irq = __atomic_load_n(&ext->irq_count, __ATOMIC_ACQUIRE);
            if (__atomic_exchange_n(&ext->hr_pending, 0, __ATOMIC_ACQ_REL) != 0) {
                touch_apply_high_response(ext);
            }
            /* Don't let a pre-sleep stylus/pen state keep fingers suppressed. */
            nvt_stylus_gate_reset(&ext->stylus_gate, ext->timer_hz);
            /* v2.8.6.0 D0 resume: fresh filters, and defensively lift any stale
             * contact state so waking never leaves a phantom touch point. */
            touch_release_all_contacts(ext);
            /* fall through: read one snapshot frame to resync state */
        } else {
            LARGE_INTEGER *wait_to = (irq_ok && diag_done) ? NULL : &fallback_iv;
            (void)KeWaitForSingleObject(&ext->irq_ev, Executive, KernelMode, FALSE, wait_to);
            if (__atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) != 0) break;
            if (__atomic_exchange_n(&ext->lift_all_pending, 0L, __ATOMIC_ACQ_REL) != 0L) {
                touch_release_all_contacts(ext);
            }
            if (touch_is_suspended(ext)) continue;
            if (__atomic_exchange_n(&ext->hr_pending, 0, __ATOMIC_ACQ_REL) != 0) {
                touch_apply_high_response(ext);
            }

            LONG cur_irq = __atomic_load_n(&ext->irq_count, __ATOMIC_ACQUIRE);
            BOOLEAN raw_edge = sm8550_gpio_intr_pending(ext->tlmm_va, GPIO_IRQ);
            if (raw_edge) sm8550_gpio_intr_clear(ext->tlmm_va, GPIO_IRQ);
            if (!raw_edge && cur_irq == last_irq) continue;
            last_irq = cur_irq;
        }

        if (__atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) != 0) break;
        if (touch_is_suspended(ext)) continue;

        if (bb_spi_xfer(ext, zero_tx, rx, sizeof(zero_tx)) != 0) continue;
        const uint8_t *pkt = rx + 2;

        /* Magnetic cover closed: cleanly release any active pen report and held
         * fingers immediately (even on heartbeat/WDT/idle frames), suppress
         * both finger and stylus reports until the Hall callback reports open. */
        if (touch_service_cover_closed(ext)) continue;

        /* Skip heartbeat (0x77*6), WDT (0xFD/0xFE*6), and idle (0xFF*65) */
        BOOLEAN hb = TRUE, wdt = TRUE, idle = TRUE;
        for (unsigned i = 0; i < 6; i++) {
            if (pkt[i] != 0x77U) hb = FALSE;
            if (pkt[i] != 0xFDU && pkt[i] != 0xFEU) wdt = FALSE;
        }
        for (unsigned i = 0; i < 65 && idle; i++) {
            if (pkt[i] != 0xFFU) idle = FALSE;
        }
        /* The 14-byte pen subreport follows the 65-byte finger packet and carries
         * its own checksum; finger data may be idle/corrupt while the pen is in
         * range, so parse pen independently before the finger filters. */
        if (!hb && !wdt) handle_pen_subreport(ext, pkt + NVT_FINGER_PKT_LEN);
        /* Stylus-priority palm rejection: while the pen is in range/tip-down or
         * within the 250 ms hysteresis window, lift any held fingers and suppress
         * finger reports even if this finger packet is idle or malformed. */
        if (touch_fingers_gated(ext, rd_cntpct())) {
            emit_hid_report(ext, NULL);
            continue;
        }
        if (hb || wdt || idle) continue;

        uint8_t sum = 0;
        for (unsigned i = 0; i < 65; i++) sum = (uint8_t)(sum + pkt[i]);
        if (sum != 0U) {
            ext->packets_bad++;
            continue;
        }
        ext->packets_ok++;
        if (ext->packets_ok == 1U) {
            log_line("CaihongTouch: first valid touch frame", pkt[0], pkt[1], pkt[2], pkt[3]);
        }
        emit_hid_report(ext, pkt);
    }

    touch_disarm_irq(ext);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS TouchStart(PDEVICE_OBJECT Dev, PDEVICE_OBJECT Pdo, TOUCH_EXT *ext) {
    ws_log_write(TOUCH_LOG_PATH, "CaihongTouch v2.8.6.0 (OPD2404 GPIO-SPI NT36532 + pen, tap lock + bezel palm + suspend lift + stylus/hall gate): Start\r\n");
#ifdef CAIHONG_HOST_TEST
    ext->timer_hz = g_host_cntfrq;
#else
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(ext->timer_hz));
#endif
    nvt_stylus_gate_reset(&ext->stylus_gate, ext->timer_hz);
    touch_reset_input_filters(ext);
    __atomic_store_n(&ext->lift_all_pending, 0, __ATOMIC_RELEASE);
    ext->grip_frames = 0; ext->tap_locked_frames = 0;

    KeInitializeEvent(&ext->irq_ev, SynchronizationEvent, FALSE);
    KeInitializeEvent(&ext->stop_ev, NotificationEvent, FALSE);
    KeInitializeDpc(&ext->irq_dpc, TouchDpc, ext);
    __atomic_store_n(&ext->stopping, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->irq_count, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->display_off, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->disp_seen_on, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->in_d3, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->resume_pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->high_response_mode, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->applied_high_response, -1, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->hr_pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->started, 0, __ATOMIC_RELEASE);
    ext->disp_reg = NULL;
    ext->hall_cb = NULL;
    ext->hall_reg = NULL;
    __atomic_store_n(&ext->hall_closed, 0L, __ATOMIC_RELEASE);
    ext->irq_connected = FALSE;
    /* Reset frame/pen state on every (re)start so first-frame logs re-arm. */
    ext->packets_ok = 0; ext->packets_bad = 0; ext->palm_frames = 0;
    ext->pen_in_range = 0; ext->pen_release_pending = FALSE; ext->pen_have_last = FALSE;
    ext->pen_tip_logged = FALSE; ext->pen_reports = 0; ext->pen_errors = 0;
    ext->prev_mask = 0;
    ext->touch_read.Count = 0; ext->pen_read.Count = 0;

    PHYSICAL_ADDRESS pa = { .QuadPart = (LONGLONG)SM8550_PA_TLMM };
    ext->tlmm_va = MmMapIoSpace(pa, SM8550_SZ_TLMM, MmNonCached);
    ext->tx_buf = (uint8_t *)ExAllocatePool2(0x40ULL, NVT_TRANSFER_LEN + 8U, 0x54434854U);
    ext->rx_buf = (uint8_t *)ExAllocatePool2(0x40ULL, NVT_READ_MAX + 8U, 0x54434852U);
    if (!ext->tlmm_va || !ext->tx_buf || !ext->rx_buf) return STATUS_INSUFFICIENT_RESOURCES;

    ext->bus.ctx = ext;
    ext->bus.xfer = bb_spi_xfer;
    ext->bus.delay_ms = bb_delay_ms;
    ext->chip.bus = &ext->bus;
    ext->chip.scratch = ext->tx_buf;
    ext->chip.rxbuf = ext->rx_buf;

    touch_take_pins(ext);

    IO_CONNECT_INTERRUPT_PARAMETERS p;
    for (size_t i = 0; i < sizeof(p); i++) ((uint8_t *)&p)[i] = 0;
    p.Version = CONNECT_LINE_BASED;
    p.LineBased.PhysicalDeviceObject = Pdo;
    p.LineBased.InterruptObject = &ext->irq_obj;
    p.LineBased.ServiceRoutine = TouchIsr;
    p.LineBased.ServiceContext = Dev;
    NTSTATUS irqst = IoConnectInterruptEx(&p);
    ext->irq_connected = NT_SUCCESS(irqst) ? TRUE : FALSE;
    if (!NT_SUCCESS(irqst)) {
        ext->irq_obj = NULL;
        log_line("CaihongTouch: IRQ connect failed (50ms fallback)", (uint32_t)irqst, 0, 0, 0);
    }

    touch_enable_read(&ext->touch_read);
    touch_enable_read(&ext->pen_read);
    __atomic_store_n(&ext->started, 1, __ATOMIC_RELEASE);
    NTSTATUS cbs = PoRegisterPowerSettingCallback(Dev, kTouchGuidConsoleDisplayState, TouchDispCb, ext, &ext->disp_reg);
    log_line("CaihongTouch: display power cb", (uint32_t)cbs, 0, 0, 0);

    {
        UNICODE_STRING uHall;
        OBJECT_ATTRIBUTES oa;
        RtlInitUnicodeString(&uHall, HALL_CB_NAME);
        for (size_t i = 0; i < sizeof(oa); i++) ((uint8_t *)&oa)[i] = 0;
        oa.Length = sizeof(oa);
        oa.ObjectName = &uHall;
        oa.Attributes = 0x00000050U; /* OBJ_CASE_INSENSITIVE | OBJ_PERMANENT */
        NTSTATUS hst = ExCreateCallback(&ext->hall_cb, &oa, TRUE, TRUE);
        if (NT_SUCCESS(hst) && ext->hall_cb) {
            ext->hall_reg = ExRegisterCallback(ext->hall_cb, TouchHallCallback, ext);
        }
        log_line("CaihongTouch: hall cb", (uint32_t)hst, ext->hall_reg ? 1U : 0U, 0, 0);
    }

    HANDLE th = NULL;
    NTSTATUS st = PsCreateSystemThread(&th, 0x001FFFFFUL, NULL, NULL, NULL, TouchWorker, ext);
    if (!NT_SUCCESS(st)) {
        __atomic_store_n(&ext->started, 0, __ATOMIC_RELEASE);
        return st;
    }
    st = ObReferenceObjectByHandle(th, 0x001FFFFFUL, NULL, KernelMode, &ext->worker_thread, NULL);
    ZwClose(th);
    return st;
}

static VOID TouchStop(TOUCH_EXT *ext) {
    __atomic_store_n(&ext->started, 0, __ATOMIC_RELEASE);
    if (ext->disp_reg) { PoUnregisterPowerSettingCallback(ext->disp_reg); ext->disp_reg = NULL; }
    if (ext->hall_reg) { ExUnregisterCallback(ext->hall_reg); ext->hall_reg = NULL; }
    if (ext->hall_cb)  { ObDereferenceObject(ext->hall_cb); ext->hall_cb = NULL; }
    __atomic_store_n(&ext->hall_closed, 0L, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->stopping, 1, __ATOMIC_RELEASE);
    KeSetEvent(&ext->stop_ev, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&ext->irq_ev, IO_NO_INCREMENT, FALSE);
    if (ext->worker_thread) {
        (void)KeWaitForSingleObject(ext->worker_thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(ext->worker_thread);
        ext->worker_thread = NULL;
    }
    if (ext->irq_obj) {
        IO_DISCONNECT_INTERRUPT_PARAMETERS d = { CONNECT_LINE_BASED, { ext->irq_obj } };
        IoDisconnectInterruptEx(&d);
        ext->irq_obj = NULL;
    }
    ext->irq_connected = FALSE;
    KeRemoveQueueDpc(&ext->irq_dpc);
    KeFlushQueuedDpcs();
    touch_stop_reads(&ext->touch_read, STATUS_CANCELLED);
    touch_stop_reads(&ext->pen_read, STATUS_CANCELLED);
    if (ext->tx_buf) { ExFreePoolWithTag(ext->tx_buf, 0x54434854U); ext->tx_buf = NULL; }
    if (ext->rx_buf) { ExFreePoolWithTag(ext->rx_buf, 0x54434852U); ext->rx_buf = NULL; }
    if (ext->tlmm_va) { MmUnmapIoSpace((PVOID)ext->tlmm_va, SM8550_SZ_TLMM); ext->tlmm_va = NULL; }
}

static NTSTATUS TouchInternalIoctl(PDEVICE_OBJECT Dev, PIRP Irp) {
    TOUCH_EXT *ext = get_ext(Dev);
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sl->Parameters.DeviceIoControl.IoControlCode;
    ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = Irp->UserBuffer;
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (out_len < sizeof(g_TouchHidDesc) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else { *(HID_DESCRIPTOR *)buf = g_TouchHidDesc; info = sizeof(g_TouchHidDesc); }
        break;
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (out_len < sizeof(g_TouchReportDesc) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else {
            for (size_t i = 0; i < sizeof(g_TouchReportDesc); i++) ((uint8_t *)buf)[i] = g_TouchReportDesc[i];
            info = sizeof(g_TouchReportDesc);
        }
        break;
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (out_len < sizeof(HID_DEVICE_ATTRIBUTES) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else {
            HID_DEVICE_ATTRIBUTES *a = (HID_DEVICE_ATTRIBUTES *)buf;
            for (size_t i = 0; i < sizeof(*a); i++) ((uint8_t *)a)[i] = 0;
            a->Size = sizeof(*a); a->VendorID = TOUCH_VID; a->ProductID = TOUCH_PID; a->VersionNumber = 0x0286;
            info = sizeof(*a);
        }
        break;
    case IOCTL_HID_GET_FEATURE: {
        HID_XFER_PACKET *p = (HID_XFER_PACKET *)buf;
        if (!p || !p->reportBuffer || p->reportBufferLen < 2) { st = STATUS_INVALID_PARAMETER; break; }
        if (p->reportId == REPORT_ID_MAXCNT) {
            p->reportBuffer[0] = REPORT_ID_MAXCNT;
            p->reportBuffer[1] = MAX_CONTACTS;
            info = 2;
        } else if (p->reportId == REPORT_ID_DEVMODE && p->reportBufferLen >= 3) {
            p->reportBuffer[0] = REPORT_ID_DEVMODE;
            p->reportBuffer[1] = 2; /* Multi-input device */
            p->reportBuffer[2] = 0;
            info = 3;
        } else if (p->reportId == REPORT_ID_HIGH_RESP && p->reportBufferLen >= 3) {
            p->reportBuffer[0] = REPORT_ID_HIGH_RESP;
            p->reportBuffer[1] = __atomic_load_n(&ext->high_response_mode, __ATOMIC_ACQUIRE) ? 1U : 0U;
            p->reportBuffer[2] = (__atomic_load_n(&ext->applied_high_response, __ATOMIC_ACQUIRE) == 1L) ? 1U : 0U;
            info = 3;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
        break;
    }
    case IOCTL_HID_SET_FEATURE: {
        HID_XFER_PACKET *p = (HID_XFER_PACKET *)buf;
        if (p && p->reportBuffer && p->reportId == REPORT_ID_HIGH_RESP) {
            if (p->reportBufferLen < 3U || p->reportBuffer[1] > 1U || p->reportBuffer[2] != 0U) {
                st = STATUS_INVALID_PARAMETER;
                break;
            }
            LONG want = p->reportBuffer[1] ? 1L : 0L;
            LONG prev = __atomic_exchange_n(&ext->high_response_mode, want, __ATOMIC_ACQ_REL);
            if (prev != want) {
                __atomic_store_n(&ext->hr_pending, 1L, __ATOMIC_RELEASE);
                if (__atomic_load_n(&ext->started, __ATOMIC_ACQUIRE) != 0)
                    KeSetEvent(&ext->irq_ev, IO_NO_INCREMENT, FALSE);
            }
            info = 3;
        } else {
            info = 0;
        }
        break;
    }
    case IOCTL_HID_READ_REPORT:
        if (out_len < sizeof(HID_PEN_REPORT) || !buf) { st = STATUS_BUFFER_TOO_SMALL; break; }
        if (out_len >= sizeof(HID_TOUCH_REPORT)) return touch_queue_read(&ext->touch_read, Irp);
        return touch_queue_read(&ext->pen_read, Irp);
    default:
        st = STATUS_NOT_SUPPORTED;
        break;
    }
    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS TouchPnp(PDEVICE_OBJECT Dev, PIRP Irp) {
    TOUCH_EXT *ext = get_ext(Dev);
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    UCHAR minor = IoGetCurrentIrpStackLocation(Irp)->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = STATUS_UNSUCCESSFUL;
        if (IoForwardIrpSynchronously(h->NextDeviceObject, Irp)) {
            st = Irp->IoStatus.Status;
            if (NT_SUCCESS(st)) {
                st = TouchStart(Dev, h->PhysicalDeviceObject, ext);
                if (!NT_SUCCESS(st)) TouchStop(ext);
            }
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_REMOVE_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL) {
        TouchStop(ext);
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(h->NextDeviceObject, Irp);
}

static NTSTATUS TouchAddDevice(PDRIVER_OBJECT Drv, PDEVICE_OBJECT Fdo) {
    (void)Drv;
    TOUCH_EXT *ext = get_ext(Fdo);
    for (size_t i = 0; i < sizeof(*ext); i++) ((uint8_t *)ext)[i] = 0;
    ext->stopping = 1;
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS TouchPower(PDEVICE_OBJECT Dev, PIRP Irp) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    TOUCH_EXT *ext = get_ext(Dev);
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    if (__atomic_load_n(&ext->started, __ATOMIC_ACQUIRE) != 0 &&
        sl->MinorFunction == IRP_MN_SET_POWER &&
        sl->Parameters.Power.Type == DevicePowerState) {
        LONG d3 = (sl->Parameters.Power.State == PowerDeviceD3) ? 1L : 0L;
        if (__atomic_exchange_n(&ext->in_d3, d3, __ATOMIC_ACQ_REL) != d3) {
            log_line("CaihongTouch: device power", (uint32_t)d3, (uint32_t)sl->Parameters.Power.State, 0, 0);
            /* v2.8.6.0: arm worker all-contacts-up lift + filter reset on both
             * D3/S0ix entry and D0 resume; wake the worker to service it. */
            __atomic_store_n(&ext->lift_all_pending, 1L, __ATOMIC_RELEASE);
            if (!d3) __atomic_store_n(&ext->resume_pending, 1L, __ATOMIC_RELEASE);
            KeSetEvent(&ext->irq_ev, IO_NO_INCREMENT, FALSE);
        }
    }
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(h->NextDeviceObject, Irp);
}

static NTSTATUS TouchPassThrough(PDEVICE_OBJECT Dev, PIRP Irp) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(h->NextDeviceObject, Irp);
}

static VOID TouchUnload(PDRIVER_OBJECT Drv) { (void)Drv; }

NTSTATUS DriverEntry(PDRIVER_OBJECT Drv, PUNICODE_STRING RegPath) {
    Drv->DriverUnload = TouchUnload;
    Drv->DriverExtension->AddDevice = TouchAddDevice;
    for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) Drv->MajorFunction[i] = TouchPassThrough;
    Drv->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = TouchInternalIoctl;
    Drv->MajorFunction[IRP_MJ_POWER] = TouchPower;
    Drv->MajorFunction[IRP_MJ_PNP] = TouchPnp;

    HID_MINIDRIVER_REGISTRATION reg;
    for (size_t i = 0; i < sizeof(reg); i++) ((uint8_t *)&reg)[i] = 0;
    reg.Revision = 1U;
    reg.DriverObject = Drv;
    reg.RegistryPath = RegPath;
    reg.DeviceExtensionSize = sizeof(TOUCH_EXT);
    reg.DevicesArePolled = FALSE;
    return HidRegisterMinidriver(&reg);
}
