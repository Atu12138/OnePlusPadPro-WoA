/*
 * CaihongPogo.c - Native Windows 11 ARM64 HIDClass Minidriver for the
 * OnePlus Pad Pro (caihong / OPD2404, SM8650) Official Magnetic Pogo Keyboard
 * and Precision Touchpad (Tinno one-wire UART on QUP1 SE7 @ 921600 baud).
 *
 * Verified OPD2404 hardware map (from live FDT & UniXNU-caihong PadPogoUart.inc):
 *   - GCC votes:      0x00152000 (+0x08 core=0xF<<18, +0x10 s7=1<<16)
 *   - GCC SE7 clock:  0x00118000 (+0x764 CBCR, +0x770 RCG -> 14.7456 MHz)
 *   - GCC wrap CBCRs: 0x00123000 (+0x154, +0x144, +0x13C, +0x140)
 *   - QUP1 SE7 UART:  0x00A9C000 (921600 baud, 8N1, ignore CTS, RX/TX FIFO)
 *   - TLMM GPIOs @ 0x0F100000:
 *       GPIO 14  (0x0E000): transceiver TX enable (output, 1=TX, 0=RX)
 *       GPIO 62  (0x3E000): QUP1 SE7 TX (fn1, 8 mA)
 *       GPIO 63  (0x3F000): QUP1 SE7 RX (fn1)
 *       GPIO 100 (0x64000): cover 3V3/5V power rail (output, 1=ON)
 *       GPIO 137 (0x89000): cover detect (input, pull-up, active LOW)
 *
 * Windows 11 HID Top-Level Collections:
 *   - Report ID 1: Standard Keyboard (8-byte boot report + Caps Lock LED output)
 *                  Maps OnePlus top-left AC Back (0x0224) directly to HID Escape (0x29).
 *   - Report ID 2: Consumer Control (Brightness, Volume, Play/Pause, Next/Prev, Mute)
 *   - Report ID 3: Windows 11 Precision Touchpad (PTP, 5-finger, 2764x1630, 120.17x70.87mm ClickPad)
 *                  with Feature Reports 4 (Caps), 5 (Selective), 6 (256B THQA), 7 (Input Mode)
 *   - Report ID 8: Standard Relative Mouse fallback (used before Windows switches PTP Input Mode = 3)
 *   - Report ID 9: System Control (Sleep/Wake)
 *   - Report ID 10 (0x0A): Convertible Slate Mode (0xCC) / System Dock (0xCD)
 *                 Portable Device Control (Generic Desktop 0x0D) TLC;
 *                 bit0 0=Slate/Tablet, 1=Clamshell/Laptop; bit1 1=Docked
 *   - Report ID 11 (0x0B): Vendor output report (33B payload) BLE HOGP touchpad
 *                 injector -> bridges detached BLE OnePlus keyboard touchpad frames
 *                 into the certified Windows 11 PTP (or Mouse fallback) pipeline.
 *   - \Callback\CaihongHallState kernel callback: Arg1 != NULL when Hall cover
 *     closed (1) / open (0), consumed by NovatekTouch for cover touch gating.
 *   - HKLM\SYSTEM\CurrentControlSet\Services\CaihongPogo\State telemetry (via PASSIVE_LEVEL
 *     IO_WORKITEM): PogoAttached, HallClosed, SlateMode, AttachSeq, KeyboardBattery,
 *     HostMacSynced, SyncFrameHex, KeyboardMac
 */
#include "win_hid_irq.h"
#include "sm8550_mmio.h"
#include "sm8550_tlmm.h"

__declspec(dllimport) NTSTATUS NTAPI KeWaitForMultipleObjects(
    ULONG Count, PVOID Object[], ULONG WaitType, ULONG WaitReason,
    UCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout, PVOID WaitBlockArray);
__declspec(dllimport) NTSTATUS NTAPI ZwCreateKey(
    HANDLE *KeyHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes,
    ULONG TitleIndex, PUNICODE_STRING Class, ULONG CreateOptions, PULONG Disposition);
__declspec(dllimport) NTSTATUS NTAPI ZwOpenKey(
    HANDLE *KeyHandle, ULONG DesiredAccess, OBJECT_ATTRIBUTES *ObjectAttributes);
__declspec(dllimport) NTSTATUS NTAPI ZwQueryValueKey(
    HANDLE KeyHandle, PUNICODE_STRING ValueName, ULONG KeyValueInformationClass,
    PVOID KeyValueInformation, ULONG Length, PULONG ResultLength);
__declspec(dllimport) NTSTATUS NTAPI ZwSetValueKey(
    HANDLE KeyHandle, PUNICODE_STRING ValueName, ULONG TitleIndex,
    ULONG Type, PVOID Data, ULONG DataSize);
#define KEY_QUERY_VALUE         0x0001UL
#define KEY_SET_VALUE           0x0002UL
#define POGO_REG_SZ             1UL
#define POGO_REG_BINARY         3UL
#define POGO_REG_DWORD          4UL
#define WS_LOG_MAX_BYTES (64U * 1024U)
#include "win_file_log.h"
#include "CaihongBacklightIpc.h"

#define POGO_LOG_PATH           L"\\??\\C:\\Users\\Public\\caihong_pogo.log"
#define POGO_STATE_REG_PATH     L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\CaihongPogo\\State"
#define POGO_PARAM_REG_PATH     L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\CaihongPogo\\Parameters"
#define POGO_HALL_CB_NAME       L"\\Callback\\CaihongHallState"
#define POGO_SYNC_RAW_MAX       16U
#define POGO_BATT_UNKNOWN       0xFFFFFFFFU
#define POGO_DETECT_DEBOUNCE    3U
#define POGO_VID                0x22D9U /* OPPO / OnePlus */
#define POGO_PID                0x3869U /* OnePlus Pad Pro Smart Keyboard */

/* Hardware physical addresses */
#define PA_GCC_VOTE             0x00152000ULL
#define PA_GCC_QUP1_S7          0x00118000ULL
#define PA_GCC_QUP1_WRAP        0x00123000ULL
#define PA_QUP1_SE7             0x00A9C000ULL
#define PA_TLMM                 0x0F100000ULL
#define SZ_TLMM                 0x00100000U

#define GPIO_POGO_DIR           14U
#define GPIO_POGO_TX            62U
#define GPIO_POGO_RX            63U
#define GPIO_HALL_COVER         66U /* ROHM bu52053nvx magnetic folio Hall sensor (active LOW) */
#define GPIO_POGO_RAIL          100U
#define GPIO_POGO_DETECT        137U

/* GENI UART registers */
#define GENI_FORCE_DEFAULT_REG  0x020U
#define GENI_OUTPUT_CTRL        0x024U
#define SE_GENI_CGC_CTRL        0x028U
#define SE_GENI_STATUS          0x040U
#define GENI_SER_M_CLK_CFG      0x048U
#define GENI_SER_S_CLK_CFG      0x04CU
#define GENI_IF_DISABLE_RO      0x064U
#define GENI_FW_REVISION_RO     0x068U
#define SE_GENI_CLK_SEL         0x07CU
#define SE_GENI_BYTE_GRAN       0x254U
#define SE_GENI_DMA_MODE_EN     0x258U
#define SE_GENI_TX_PACKING_CFG0 0x260U
#define SE_GENI_RX_PACKING_CFG0 0x284U
#define SE_GENI_M_CMD0          0x600U
#define SE_GENI_M_CMD_CTRL      0x604U
#define SE_GENI_M_IRQ_STATUS    0x610U
#define SE_GENI_M_IRQ_EN        0x614U
#define SE_GENI_M_IRQ_CLEAR     0x618U
#define SE_GENI_S_CMD0          0x630U
#define SE_GENI_S_CMD_CTRL      0x634U
#define SE_GENI_S_IRQ_STATUS    0x640U
#define SE_GENI_S_IRQ_EN        0x644U
#define SE_GENI_S_IRQ_CLEAR     0x648U
#define SE_GENI_TX_FIFOn        0x700U
#define SE_GENI_RX_FIFOn        0x780U
#define SE_GENI_RX_FIFO_STATUS  0x804U
#define SE_GENI_RX_WATERMARK    0x810U
#define SE_GENI_RX_RFR_WM       0x814U
#define SE_GSI_EVENT_EN         0xE18U
#define SE_IRQ_EN               0xE1CU
#define SE_HW_PARAM_1           0xE28U
#define SE_DMA_GENERAL_CFG      0xE30U

/* HID Report IDs */
#define RID_KBD                 0x01U
#define RID_CONSUMER            0x02U
#define RID_PTP                 0x03U
#define RID_PTP_CAPS            0x04U
#define RID_PTP_SEL             0x05U
#define RID_PTP_THQA            0x06U
#define RID_PTP_MODE            0x07U
#define RID_MOUSE               0x08U
#define RID_SYSCTRL             0x09U
#define RID_SLATE               0x0AU
#define RID_BLE_PTP_INJECT      11U

#ifndef IOCTL_HID_SET_OUTPUT_REPORT
#define IOCTL_HID_SET_OUTPUT_REPORT 0x000B0407U
#endif

#define PTP_MAX_CONTACTS        5U
#define PTP_RAW_MAX_X           2764U
#define PTP_RAW_MAX_Y           1630U
#define PTP_MODE_MOUSE          0x00U
#define PTP_MODE_PTP            0x03U

#define REPORT_QUEUE_CAP        64U
#define MAX_REPORT_BYTES        40U

/* Touchpad palm / accidental-touch filtering */
#define POGO_TYPING_GUARD_MS    250ULL /* single-finger palm guard after typing key */
#define POGO_HALL_BOUNCE_MS     150ULL /* lid micro-bounce anti double sleep/wake guard */
#define POGO_PAD_PALM_MARGIN_X  100U  /* ~4.3 mm outer edge dead zone for new contacts */
#define POGO_PAD_PALM_MARGIN_Y  90U   /* ~4.0 mm */

/* Standard Consumer Page usages supported by Report ID 2 (0..0x3FF array) */
#define POGO_CONSUMER_USAGE_MAX 0x03FFU

/* OnePlus Pad Pro (OPD2404) special top-row keyboard usages (HID Page 0x07) */
#define POGO_HID_KEY_PRTSCR     0x46U /* Screenshot key -> Win+Shift+S */
#define POGO_HID_KEY_F13        0x68U /* Voice key      -> Win+H       */
#define POGO_HID_KEY_F24        0x73U /* Lock Screen    -> Win+L       */
/* Oplus Tinno alternate Consumer Page special keys (fallback) */
#define POGO_CON_AI_VOICE       0x02FAU /* KEY_AI         -> Win+H */
#define POGO_CON_LOCKSCREEN     0x038EU /* KEY_LOCKSCREEN -> Win+L */
/* Windows 11 target chord modifiers & usages (HID Page 0x07) */
#define POGO_MOD_LSHIFT         0x02U
#define POGO_MOD_LGUI           0x08U
#define POGO_HID_KEY_H          0x0BU
#define POGO_HID_KEY_L          0x0FU
#define POGO_HID_KEY_S          0x16U

/* GENI SE7 RX interrupt bits (S sequencer; RX watermark + cmd/RX errors) */
#define POGO_SE_S_IRQ_MASK      0x0F00003FU
#define POGO_SE_IRQ_EN_S        (1U << 3)

static const uint8_t kPogoGuidConsoleDisplayState[16] = {
    0x56, 0x95, 0xe6, 0x6f, 0x4a, 0x70, 0xa0, 0x47,
    0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47
};
static const uint8_t kPogoGuidLowPowerEpoch[16] = {
    0xe0, 0x32, 0xcd, 0x81, 0x33, 0x78, 0xf3, 0x44,
    0x87, 0x37, 0x70, 0x81, 0xf3, 0x8d, 0x1f, 0x70
};

#pragma pack(push, 1)
typedef struct _POGO_KBD_REPORT {
    uint8_t report_id;      /* RID_KBD (1) */
    uint8_t mods;
    uint8_t reserved;
    uint8_t keys[6];
} POGO_KBD_REPORT;

typedef struct _POGO_CONSUMER_REPORT {
    uint8_t  report_id;     /* RID_CONSUMER (2) */
    uint16_t usage;
} POGO_CONSUMER_REPORT;

typedef struct _POGO_PTP_CONTACT {
    uint8_t  flags;         /* bit 0 = Confidence, bit 1 = Tip Switch */
    uint8_t  contact_id;
    uint16_t x;             /* 0 .. 2764 */
    uint16_t y;             /* 0 .. 1630 */
} POGO_PTP_CONTACT;

typedef struct _POGO_PTP_REPORT {
    uint8_t          report_id;     /* RID_PTP (3) */
    POGO_PTP_CONTACT contacts[PTP_MAX_CONTACTS];
    uint16_t         scan_time;     /* 100 us units */
    uint8_t          contact_count; /* 0 .. 5 */
    uint8_t          buttons;       /* bit 0 = ClickPad switch */
} POGO_PTP_REPORT;

typedef struct _POGO_MOUSE_REPORT {
    uint8_t report_id;      /* RID_MOUSE (8) */
    uint8_t buttons;        /* bit 0 = Left, bit 1 = Right */
    int16_t dx;
    int16_t dy;
    int8_t  wheel;
} POGO_MOUSE_REPORT;

typedef struct _POGO_SLATE_REPORT {
    uint8_t report_id;      /* RID_SLATE (10 / 0x0A) */
    uint8_t flags;          /* bit0 = Convertible Slate Mode (0=Slate, 1=Laptop); bit1 = System Dock */
} POGO_SLATE_REPORT;

typedef struct _POGO_BLE_PTP_SLOT {
    uint8_t  id;
    uint8_t  flags; /* bit0=Confidence, bit1=TipSwitch */
    uint16_t x;     /* 0..2764 */
    uint16_t y;     /* 0..1630 */
} POGO_BLE_PTP_SLOT;

typedef struct _POGO_BLE_PTP_INJECT {
    uint8_t           report_id; /* RID_BLE_PTP_INJECT (11) */
    uint8_t           count;     /* 0..5 */
    uint8_t           buttons;   /* bit0=Left/ClickPad, bit1=Right */
    uint8_t           flags;     /* bit0=lift_all */
    POGO_BLE_PTP_SLOT slots[PTP_MAX_CONTACTS];
} POGO_BLE_PTP_INJECT;
#pragma pack(pop)

_Static_assert(sizeof(POGO_KBD_REPORT) == 9U, "POGO_KBD_REPORT size");
_Static_assert(sizeof(POGO_CONSUMER_REPORT) == 3U, "POGO_CONSUMER_REPORT size");
_Static_assert(sizeof(POGO_PTP_REPORT) == 35U, "POGO_PTP_REPORT size");
_Static_assert(sizeof(POGO_MOUSE_REPORT) == 7U, "POGO_MOUSE_REPORT size");
_Static_assert(sizeof(POGO_SLATE_REPORT) == 2U, "POGO_SLATE_REPORT size");
_Static_assert(sizeof(POGO_BLE_PTP_INJECT) == 34U, "POGO_BLE_PTP_INJECT size");

/* Windows WHLK Precision Touchpad THQA certification blob */
static const uint8_t g_PogoThqaBlob[256] = {
    0xFC, 0x28, 0xFE, 0x84, 0x40, 0xCB, 0x9A, 0x87, 0x0D, 0xBE, 0x57, 0x3C, 0xB6, 0x70, 0x09, 0x88,
    0x07, 0x97, 0x2D, 0x2B, 0xE3, 0x38, 0x34, 0xB6, 0x6C, 0xED, 0xB0, 0xF7, 0xE5, 0x9C, 0xF6, 0xC2,
    0x2E, 0x84, 0x1B, 0xE8, 0xB4, 0x51, 0x78, 0x43, 0x1F, 0x28, 0x4B, 0x7C, 0x2D, 0x53, 0xAF, 0xFC,
    0x47, 0x70, 0x1B, 0x59, 0x6F, 0x74, 0x43, 0xC4, 0xF3, 0x47, 0x18, 0x53, 0x1A, 0xA2, 0xA1, 0x71,
    0xC7, 0x95, 0x0E, 0x31, 0x55, 0x21, 0xD3, 0xB5, 0x1E, 0xE9, 0x0C, 0xBA, 0xEC, 0xB8, 0x89, 0x19,
    0x3E, 0xB3, 0xAF, 0x75, 0x81, 0x9D, 0x53, 0xB9, 0x41, 0x57, 0xF4, 0x6D, 0x39, 0x25, 0x29, 0x7C,
    0x87, 0xD9, 0xB4, 0x98, 0x45, 0x7D, 0xA7, 0x26, 0x9C, 0x65, 0x3B, 0x85, 0x68, 0x89, 0xD7, 0x3B,
    0xBD, 0xFF, 0x14, 0x67, 0xF2, 0x2B, 0xF0, 0x2A, 0x41, 0x54, 0xF0, 0xFD, 0x2C, 0x66, 0x7C, 0xF8,
    0xC0, 0x8F, 0x33, 0x13, 0x03, 0xF1, 0xD3, 0xC1, 0x0B, 0x89, 0xD9, 0x1B, 0x62, 0xCD, 0x51, 0xB7,
    0x80, 0xB8, 0xAF, 0x3A, 0x10, 0xC1, 0x8A, 0x5B, 0xE8, 0x8A, 0x56, 0xF0, 0x8C, 0xAA, 0xFA, 0x35,
    0xE9, 0x42, 0xC4, 0xD8, 0x55, 0xC3, 0x38, 0xCC, 0x2B, 0x53, 0x5C, 0x69, 0x52, 0xD5, 0xC8, 0x73,
    0x02, 0x38, 0x7C, 0x73, 0xB6, 0x41, 0xE7, 0xFF, 0x05, 0xD8, 0x2B, 0x79, 0x9A, 0xE2, 0x34, 0x60,
    0x8F, 0xA3, 0x32, 0x1F, 0x09, 0x78, 0x62, 0xBC, 0x80, 0xE3, 0x0F, 0xBD, 0x65, 0x20, 0x08, 0x13,
    0xC1, 0xE2, 0xEE, 0x53, 0x2D, 0x86, 0x7E, 0xA7, 0x5A, 0xC5, 0xD3, 0x7D, 0x98, 0xBE, 0x31, 0x48,
    0x1F, 0xFB, 0xDA, 0xAF, 0xA2, 0xA8, 0x6A, 0x89, 0xD6, 0xBF, 0xF2, 0xD3, 0x32, 0x2A, 0x9A, 0xE4,
    0xCF, 0x17, 0xB7, 0xB8, 0xF4, 0xE1, 0x33, 0x08, 0x24, 0x8B, 0xC4, 0x43, 0xA5, 0xE5, 0x24, 0xC2
};

/*
 * Precision Touchpad Finger Logical Collection:
 *   Logical X:  0 .. 2764 (0x0ACC)
 *   Physical X: 0 .. 4731 (0x127B) in 0.001 in (= 4.731 in = 120.17 mm)
 *   Logical Y:  0 .. 1630 (0x065E)
 *   Physical Y: 0 .. 2790 (0x0AE6) in 0.001 in (= 2.790 in =  70.87 mm)
 */
#define POGO_PTP_FINGER_ITEM \
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02, \
    0x15, 0x00, 0x25, 0x01, 0x35, 0x00, 0x45, 0x01, 0x55, 0x00, 0x65, 0x00, \
    0x75, 0x01, 0x95, 0x01, \
    0x09, 0x47, 0x81, 0x02,             /* Confidence (1 bit) */ \
    0x09, 0x42, 0x81, 0x02,             /* Tip Switch (1 bit) */ \
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03, /* Padding (6 bits) */ \
    0x09, 0x51, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x35, 0x00, 0x46, 0xFF, 0x00, \
    0x75, 0x08, 0x95, 0x01, 0x81, 0x02, /* Contact ID */ \
    0x05, 0x01, 0x55, 0x0D, 0x65, 0x13, /* Generic Desktop, UnitExp -3, English Linear (0.001 in) */ \
    0x09, 0x30, 0x15, 0x00, 0x26, 0xCC, 0x0A, 0x35, 0x00, 0x46, 0x7B, 0x12, \
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, /* X: 0..2764 -> 0..4.731 in */ \
    0x09, 0x31, 0x15, 0x00, 0x26, 0x5E, 0x06, 0x35, 0x00, 0x46, 0xE6, 0x0A, \
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, /* Y: 0..1630 -> 0..2.790 in */ \
    0x55, 0x00, 0x65, 0x00, \
    0xC0

static const uint8_t g_PogoReportDesc[] = {
    /* Collection 1: Standard Keyboard (Report ID 1) */
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01,
    0x85, RID_KBD,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, /* Modifiers */
    0x75, 0x08, 0x95, 0x01, 0x81, 0x03,                         /* Reserved */
    0x19, 0x00, 0x2A, 0xFF, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x00,                         /* 6 keys */
    /* Output Report ID 1: Keyboard LEDs (Num/Caps/Scroll/Compose/Kana + 3 pad) */
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x05, 0x91, 0x02,
    0x75, 0x03, 0x95, 0x01, 0x91, 0x03,
    0xC0,

    /* Collection 2: Consumer Control (Report ID 2) */
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01,
    0x85, RID_CONSUMER,
    0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
    0xC0,

    /* Collection 3: Windows 11 Precision Touchpad (Report ID 3) */
    0x05, 0x0D, 0x09, 0x05, 0xA1, 0x01,
    0x85, RID_PTP,
    POGO_PTP_FINGER_ITEM,
    POGO_PTP_FINGER_ITEM,
    POGO_PTP_FINGER_ITEM,
    POGO_PTP_FINGER_ITEM,
    POGO_PTP_FINGER_ITEM,
    0x05, 0x0D,
    0x55, 0x0C, 0x66, 0x01, 0x10, /* 100 us */
    0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00,
    0x35, 0x00, 0x47, 0xFF, 0xFF, 0x00, 0x00,
    0x75, 0x10, 0x95, 0x01, 0x09, 0x56, 0x81, 0x02, /* Scan Time */
    0x55, 0x00, 0x65, 0x00,
    0x09, 0x54, 0x15, 0x00, 0x25, PTP_MAX_CONTACTS, 0x35, 0x00, 0x45, PTP_MAX_CONTACTS,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x02,             /* Contact Count */
    0x05, 0x09, 0x09, 0x01, 0x15, 0x00, 0x25, 0x01, 0x35, 0x00, 0x45, 0x01,
    0x75, 0x01, 0x95, 0x01, 0x81, 0x02,             /* ClickPad Button 1 */
    0x75, 0x07, 0x95, 0x01, 0x81, 0x03,             /* 7-bit pad */
    /* Feature Report 4: PTP Capabilities (Contact Count Max + ClickPad Type) */
    0x85, RID_PTP_CAPS,
    0x05, 0x0D,
    0x09, 0x55, 0x15, 0x00, 0x25, 0x0F, 0x35, 0x00, 0x45, 0x0F, 0x75, 0x04, 0x95, 0x01, 0xB1, 0x02,
    0x09, 0x59, 0x15, 0x00, 0x25, 0x01, 0x35, 0x00, 0x45, 0x01, 0x75, 0x01, 0x95, 0x01, 0xB1, 0x02,
    0x75, 0x03, 0x95, 0x01, 0xB1, 0x03,
    /* Feature Report 5: PTP Selective Reporting (Surface + Button) */
    0x85, RID_PTP_SEL,
    0x09, 0x57, 0x09, 0x58, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0xB1, 0x02,
    0x75, 0x06, 0x95, 0x01, 0xB1, 0x03,
    /* Feature Report 6: WHLK THQA Certification Blob (256 bytes) */
    0x85, RID_PTP_THQA,
    0x06, 0x00, 0xFF, 0x09, 0xC5, 0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x96, 0x00, 0x01, 0xB1, 0x02,
    0xC0,

    /* Collection 4: PTP Configuration TLC (Feature Report 7: Input Mode) */
    0x05, 0x0D, 0x09, 0x0E, 0xA1, 0x01,
    0x85, RID_PTP_MODE,
    0x09, 0x23, 0xA1, 0x02,
    0x09, 0x52, 0x15, 0x00, 0x25, 0x0A, 0x75, 0x08, 0x95, 0x01, 0xB1, 0x02,
    0xC0,
    0xC0,

    /* Collection 5: Relative Mouse Fallback (Report ID 8) */
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01,
    0x85, RID_MOUSE,
    0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x02, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81, 0x06,
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01, 0x81, 0x06,
    0xC0,
    0xC0,

    /* Collection 6: System Control (Report ID 9: bit0=Sleep 0x82, bit1=Wake 0x83) */
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01,
    0x85, RID_SYSCTRL,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02,
    0x09, 0x82, 0x09, 0x83, 0x81, 0x02,
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
    0xC0,

    /* Collection 7: Convertible Slate Mode (Report ID 10 / 0x0A)
     * Generic Desktop / Portable Device Control (0x0D) TLC:
     *   bit0 = Convertible Slate Mode (0xCC): 0 = Slate/Tablet, 1 = Clamshell/Laptop/Desktop
     *   bit1 = System Dock (0xCD):            0 = Undocked,     1 = Docked/Keyboard attached
     *   6-bit constant padding (1-byte payload after Report ID). */
    0x05, 0x01, 0x09, 0x0D, 0xA1, 0x01,
    0x85, RID_SLATE,
    0x09, 0xCC, 0x09, 0xCD,
    0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x02,
    0x81, 0x02,
    0x75, 0x06, 0x95, 0x01,
    0x81, 0x03,
    0xC0,

    /* Collection 8: BLE Touchpad -> Certified Win11 PTP Bridge (Output Report ID 11, 33B payload) */
    0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01,
    0x85, RID_BLE_PTP_INJECT,
    0x09, 0x02, 0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x21, 0x91, 0x02,
    0xC0
};

static const HID_DESCRIPTOR g_PogoHidDesc = {
    sizeof(HID_DESCRIPTOR), 0x21, 0x0100, 0x00, 0x01,
    { { 0x22, (USHORT)sizeof(g_PogoReportDesc) } }
};

typedef struct _POGO_PAD_PT {
    uint8_t  id;
    uint16_t x;
    uint16_t y;
} POGO_PAD_PT;

typedef struct _POGO_RX_STATE {
    uint8_t  frame[5 + 255 + 5];
    uint32_t preamble;
    uint32_t used;
} POGO_RX_STATE;

typedef struct _POGO_QUEUED_REPORT {
    uint8_t len;
    uint8_t data[MAX_REPORT_BYTES];
} POGO_QUEUED_REPORT;

/* Live telemetry snapshot written to HKLM\SYSTEM\CurrentControlSet\Services\CaihongPogo\State */
typedef struct _POGO_STATE_DATA {
    ULONG PogoAttached;    /* 1 = debounced GPIO 137 keyboard/pogo attached, 0 = detached */
    ULONG HallClosed;      /* 1 = debounced Hall cover closed, 0 = open */
    ULONG SlateMode;       /* 1 = Desktop/Laptop (attached), 0 = Slate/Tablet */
    ULONG AttachSeq;       /* increments on every debounced attach/detach edge */
    ULONG KeyboardBattery; /* 0..100 from Tinno UART status, else 0xFFFFFFFF */
    ULONG HostMacSynced;   /* 1 after keyboard ACKs cmd 0x3B/0x0D host MAC push */
    WCHAR SyncFrameHex[POGO_SYNC_RAW_MAX * 2U + 1U]; /* first 0x2F payload per attach (hex) */
    WCHAR KeyboardMac[18]; /* Keyboard BLE MAC "XX:XX:XX:XX:XX:XX" from 0x2F frame */
} POGO_STATE_DATA;

typedef struct _POGO_REG_VALUE_BUF {
    ULONG TitleIndex;
    ULONG Type;
    ULONG DataLength;
    UCHAR Data[160];
} POGO_REG_VALUE_BUF;

typedef struct _POGO_EXT {
    volatile void *gcc_vote;
    volatile void *gcc_clk;
    volatile void *gcc_wrap;
    volatile void *se;
    volatile void *tlmm;

    HID_READ_SLOT  read;
    KSPIN_LOCK     q_lock;
    POGO_QUEUED_REPORT q[REPORT_QUEUE_CAP];
    uint32_t       q_head;
    uint32_t       q_tail;
    uint32_t       q_count;

    KEVENT           stop_ev;
    KEVENT           wake_ev;
    PVOID            worker_thread;
    PCALLBACK_OBJECT bl_cb;
    PCALLBACK_OBJECT hall_cb;
    volatile LONG    stopping;

    /* Modern Standby / display-off power gating (0 Hz wait) */
    PVOID            disp_reg;
    PVOID            lpe_reg;
    volatile LONG    display_off;
    volatile LONG    low_power_epoch;
    uint64_t         last_wake_pulse_ms;

    /* QUP1 SE7 UART RX interrupt (POGO ACPI _CRS Exclusive 0x263) */
    PKINTERRUPT      irq_obj;
    KDPC             irq_dpc;
    volatile LONG    irq_connected;
    volatile LONG    irq_count;

    /* Feature / LED state */
    volatile uint8_t ptp_input_mode;  /* 0=Mouse, 3=PTP */
    volatile uint8_t ptp_selective;   /* bit0=surface, bit1=button */
    volatile LONG    led_pending;
    volatile uint8_t led_caps_want;
    int              indicator_state;
    int              touchpad_disabled;

    /* Cover & input state */
    BOOLEAN        powered;
    BOOLEAN        attached;
    BOOLEAN        cover_asleep;
    BOOLEAN        back_as_esc;
    BOOLEAN        hall_closed;
    uint32_t       hall_stable;
    uint32_t       hall_debounce;
    uint64_t       hall_last_edge_ms; /* last accepted Hall edge (anti-bounce) */
    /* Convertible Slate Mode (GPIO 137 debounced) + registry State telemetry */
    PDEVICE_OBJECT     device_obj;
    PIO_WORKITEM       state_work;
    KSPIN_LOCK         state_lock;
    POGO_STATE_DATA    state;
    volatile LONG      state_pending;
    volatile LONG      state_work_queued;
    BOOLEAN            state_log_valid;
    ULONG              state_log_attached;
    BOOLEAN            slate_mode;       /* 1 = Laptop/Desktop (attached), 0 = Slate/Tablet */
    uint32_t           detect_stable;    /* debounced GPIO 137 raw: 0 = attached, 1 = detached */
    uint32_t           detect_debounce;
    /* Oplus Tinno 0x2F sync telemetry + host BT MAC handshake (worker thread only) */
    BOOLEAN            sync2f_raw_logged;
    BOOLEAN            kbd_mac_valid;
    uint8_t            kbd_mac[6];
    uint8_t            host_mac[6];
    BOOLEAN            host_mac_valid;
    BOOLEAN            host_mac_pushed;
    uint8_t            host_mac_attempts;
    uint64_t           host_mac_next_ms;
    uint64_t           host_mac_poll_ms;
    uint64_t       last_input_ms;
    uint8_t        last_keys[8];
    uint16_t       active_consumer;
    uint16_t       active_hotkey;  /* latched OPD2404 Voice/Screenshot/Lock hotkey */
    uint64_t       last_kbd_ms;
    uint16_t       pad_suppressed; /* Contact IDs rejected until lifted. */

    POGO_PAD_PT    pad_active[PTP_MAX_CONTACTS];
    uint32_t       pad_count;
    uint8_t        pad_buttons;
    BOOLEAN        mouse_have_prev;
    uint8_t        mouse_prev_id;
    int32_t        mouse_prev_x;
    int32_t        mouse_prev_y;
    int32_t        mouse_acc_x;
    int32_t        mouse_acc_y;

    POGO_RX_STATE  rx;

    /* BLE HOGP touchpad -> certified PTP bridge (Output Report ID 11) */
    POGO_BLE_PTP_INJECT ble_ptp_q[8];
    uint32_t       ble_ptp_head;
    uint32_t       ble_ptp_tail;
    uint32_t       ble_ptp_count;
    KSPIN_LOCK     ble_ptp_lock;
    BOOLEAN        ble_ptp_logged;

    /* Telemetry */
    uint32_t       fw_rev;
    uint32_t       clk_div;
    uint32_t       bytes_rx;
    uint32_t       frames_ok;
    uint32_t       frames_bad;
    uint32_t       syncs;
    uint32_t       awake_acks;
    uint32_t       kbd_reports;
    uint32_t       media_reports;
    uint32_t       pad_reports;
    uint32_t       batt_level;
} POGO_EXT;

static POGO_EXT *get_ext(PDEVICE_OBJECT Dev) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    return (POGO_EXT *)h->MiniDeviceExtension;
}

static volatile void *kmap(uint64_t pa, size_t sz) {
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)pa;
    return MmMapIoSpace(p, sz, MmNonCached);
}

static void log_kv(const char *tag, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    char line[192];
    size_t pos = 0;
    ws_append_str(line, sizeof(line), &pos, tag);
    ws_append_str(line, sizeof(line), &pos, " a=0x"); ws_append_u64(line, sizeof(line), &pos, a, 1);
    ws_append_str(line, sizeof(line), &pos, " b=0x"); ws_append_u64(line, sizeof(line), &pos, b, 1);
    ws_append_str(line, sizeof(line), &pos, " c=0x"); ws_append_u64(line, sizeof(line), &pos, c, 1);
    ws_append_str(line, sizeof(line), &pos, " d=0x"); ws_append_u64(line, sizeof(line), &pos, d, 1);
    ws_append_str(line, sizeof(line), &pos, "\r\n");
    ws_log_write(POGO_LOG_PATH, line);
}

static uint64_t pogo_now_ms(void) {
    LARGE_INTEGER freq = {0};
    LARGE_INTEGER ctr = KeQueryPerformanceCounter(&freq);
    if (freq.QuadPart <= 0) return 0;
    uint64_t c = (uint64_t)ctr.QuadPart;
    uint64_t f = (uint64_t)freq.QuadPart;
    return (c / f) * 1000ULL + ((c % f) * 1000ULL) / f;
}

/* ============================================================================
 * Pure Input Policy Helpers (host-testable without kernel/MMIO)
 * ============================================================================ */
/* Boot keyboard payload: [mods, reserved, key0..key5]. Only a non-modifier
 * key usage arms the typing guard; pure Ctrl/Alt/Shift/Win reports do not, so
 * Ctrl+scroll and Shift+click stay responsive. */
static BOOLEAN pogo_kbd_payload_is_typing(const uint8_t *pay, uint32_t len) {
    if (!pay || len < 8U) return FALSE;
    for (uint32_t i = 2U; i < 8U; i++) {
        uint8_t key = pay[i];
        if (key == 0U) continue;
        if (key >= 0xE0U && key <= 0xE7U) continue; /* modifier usage */
        return TRUE;
    }
    return FALSE;
}

static BOOLEAN pogo_typing_guard_active(uint64_t now_ms, uint64_t last_typing_ms) {
    if (last_typing_ms == 0ULL || now_ms < last_typing_ms) return FALSE;
    return ((now_ms - last_typing_ms) < POGO_TYPING_GUARD_MS) ? TRUE : FALSE;
}

static BOOLEAN pogo_note_keyboard_report(POGO_EXT *ext, const uint8_t *pay,
                                         uint32_t len, uint64_t now_ms) {
    if (!ext || !pogo_kbd_payload_is_typing(pay, len)) return FALSE;
    ext->last_kbd_ms = now_ms;
    return TRUE;
}

static void pogo_typing_guard_reset(POGO_EXT *ext) {
    if (!ext) return;
    ext->last_kbd_ms = 0ULL;
    ext->pad_suppressed = 0U;
}

/* Typing palm rejection suppresses only new single-finger contacts; existing
 * drags, physical click buttons, and 2/3-finger scroll/gestures pass through. */
static BOOLEAN pogo_pad_should_suppress_new_contact(BOOLEAN was_active, BOOLEAN palm_edge,
                                                    BOOLEAN typing_active,
                                                    uint32_t total_contacts) {
    if (was_active) return FALSE;
    if (palm_edge) return TRUE;
    if (typing_active && total_contacts <= 1U) return TRUE;
    return FALSE;
}

static BOOLEAN pogo_hall_edge_blocked(uint64_t now_ms, uint64_t last_edge_ms) {
    if (last_edge_ms == 0ULL || now_ms < last_edge_ms) return FALSE;
    return ((now_ms - last_edge_ms) < POGO_HALL_BOUNCE_MS) ? TRUE : FALSE;
}

static void reg_bits(volatile void *base, uint32_t off, uint32_t mask, uint32_t val) {
    uint32_t v = mmio_read32(base, off);
    mmio_write32(base, off, (v & ~mask) | (val & mask));
}

static uint16_t pogo_crc16(const uint8_t *data, uint32_t len) {
    uint16_t crc = 0xC596U;
    while (len--) {
        crc ^= (uint16_t)(*data++) << 8;
        for (uint32_t i = 0; i < 8; i++)
            crc = (crc & 0x8000U) ? (uint16_t)((crc << 1) ^ 0x8005U) : (uint16_t)(crc << 1);
    }
    return crc;
}

static BOOLEAN pogo_rx_feed(POGO_EXT *ext, uint8_t b) {
    POGO_RX_STATE *rx = &ext->rx;
    if (rx->used == 0U) {
        if (b == 0x55U) {
            if (rx->preamble < 8U) rx->preamble++;
            return FALSE;
        }
        BOOLEAN start = (rx->preamble >= 4U && (b == 0xF1U || b == 0xF2U)) ? TRUE : FALSE;
        rx->preamble = 0U;
        if (!start) return FALSE;
    }
    rx->frame[rx->used++] = b;
    if ((rx->used == 2U && b != 0xA1U) || (rx->used == 3U && b != 0xA2U)) {
        rx->used = 0U;
        return FALSE;
    }
    if (rx->used < 5U || rx->used != 10U + (uint32_t)rx->frame[4]) return FALSE;

    uint32_t end = 5U + (uint32_t)rx->frame[4];
    rx->used = 0U;
    uint16_t expect = (uint16_t)(((uint16_t)rx->frame[end] << 8) | rx->frame[end + 1U]);
    BOOLEAN valid = (rx->frame[end + 2U] == 0xFEU && rx->frame[end + 3U] == 0xAAU &&
                     b == 0xAAU && pogo_crc16(rx->frame, end) == expect) ? TRUE : FALSE;
    if (!valid) ext->frames_bad++;
    return valid;
}

/* ============================================================================
 * HID Report Delivery (with 64-entry ring so bursts are never lost)
 * ============================================================================ */
static void pogo_emit_report(POGO_EXT *ext, const void *data, uint8_t len) {
    if (!data || len == 0 || len > MAX_REPORT_BYTES) return;

    PIRP irp = hid_take_read(&ext->read, FALSE);
    if (irp) {
        PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(irp);
        ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
        if (irp->UserBuffer && out_len >= len) {
            const uint8_t *src = (const uint8_t *)data;
            uint8_t *dst = (uint8_t *)irp->UserBuffer;
            for (uint8_t i = 0; i < len; i++) dst[i] = src[i];
            hid_complete_irp(irp, STATUS_SUCCESS, len);
        } else {
            hid_complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        }
        return;
    }

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->q_lock);
    if (ext->q_count == REPORT_QUEUE_CAP) {
        /* Drop oldest report to keep latest state fresh */
        ext->q_head = (ext->q_head + 1U) % REPORT_QUEUE_CAP;
        ext->q_count--;
    }
    POGO_QUEUED_REPORT *slot = &ext->q[ext->q_tail];
    slot->len = len;
    const uint8_t *src = (const uint8_t *)data;
    for (uint8_t i = 0; i < len; i++) slot->data[i] = src[i];
    ext->q_tail = (ext->q_tail + 1U) % REPORT_QUEUE_CAP;
    ext->q_count++;
    KeReleaseSpinLock(&ext->q_lock, irql);
}

static void pogo_flush_queue(POGO_EXT *ext) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->q_lock);
    ext->q_head = ext->q_tail = ext->q_count = 0;
    KeReleaseSpinLock(&ext->q_lock, irql);
}

/* ============================================================================
 * Convertible Slate Mode (Report ID 10 / 0x0A) + Registry State telemetry
 * ============================================================================ */
static VOID PogoStateWork(PDEVICE_OBJECT Dev, PVOID Ctx);

static void pogo_emit_slate_report(POGO_EXT *ext, BOOLEAN attached) {
    POGO_SLATE_REPORT rep;
    rep.report_id = RID_SLATE;
    /* bit0 = Convertible Slate Mode (0xCC): 0=Slate/Tablet, 1=Clamshell/Laptop
     * bit1 = System Dock (0xCD):            0=Undocked,     1=Docked */
    rep.flags = attached ? 0x03U : 0x00U;
    pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
}

static POGO_STATE_DATA pogo_state_snapshot(POGO_EXT *ext) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->state_lock);
    POGO_STATE_DATA snap = ext->state;
    KeReleaseSpinLock(&ext->state_lock, irql);
    return snap;
}

static void pogo_state_schedule(POGO_EXT *ext) {
    if (!ext->state_work || !ext->device_obj) return;
    __atomic_store_n(&ext->state_pending, 1, __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&ext->state_work_queued, 1, __ATOMIC_ACQ_REL) == 0) {
        IoQueueWorkItem(ext->state_work, PogoStateWork, DelayedWorkQueue, ext);
    }
}

static void pogo_widen_str(WCHAR *dst, uint32_t cap, const char *src) {
    uint32_t i = 0;
    for (; (i + 1U) < cap && src[i]; i++) dst[i] = (WCHAR)(uint8_t)src[i];
    dst[i] = 0;
    for (uint32_t j = i + 1U; j < cap; j++) dst[j] = 0;
}

static void pogo_state_set_sync_hex(POGO_EXT *ext, const char *hex) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->state_lock);
    pogo_widen_str(ext->state.SyncFrameHex, POGO_SYNC_RAW_MAX * 2U + 1U, hex);
    KeReleaseSpinLock(&ext->state_lock, irql);
    pogo_state_schedule(ext);
}

static void pogo_state_set_keyboard_mac(POGO_EXT *ext, const char *mac) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->state_lock);
    pogo_widen_str(ext->state.KeyboardMac, 18U, mac);
    KeReleaseSpinLock(&ext->state_lock, irql);
    pogo_state_schedule(ext);
}

static void pogo_state_set_host_synced(POGO_EXT *ext, ULONG val) {
    BOOLEAN changed = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->state_lock);
    if (ext->state.HostMacSynced != val) {
        ext->state.HostMacSynced = val;
        changed = TRUE;
    }
    KeReleaseSpinLock(&ext->state_lock, irql);
    if (changed) pogo_state_schedule(ext);
}

static void pogo_log_state_line(const POGO_STATE_DATA *st) {
    char line[192];
    size_t pos = 0;
    ws_append_str(line, sizeof(line), &pos, "CaihongPogo: PogoAttached=");
    ws_append_u64(line, sizeof(line), &pos, st->PogoAttached, 0);
    ws_append_str(line, sizeof(line), &pos, " HallClosed=");
    ws_append_u64(line, sizeof(line), &pos, st->HallClosed, 0);
    ws_append_str(line, sizeof(line), &pos, " SlateMode=");
    ws_append_u64(line, sizeof(line), &pos, st->SlateMode, 0);
    ws_append_str(line, sizeof(line), &pos, " AttachSeq=");
    ws_append_u64(line, sizeof(line), &pos, st->AttachSeq, 0);
    ws_append_str(line, sizeof(line), &pos, " KeyboardBattery=");
    if (st->KeyboardBattery <= 100U) {
        ws_append_u64(line, sizeof(line), &pos, st->KeyboardBattery, 0);
    } else {
        ws_append_str(line, sizeof(line), &pos, "0xFFFFFFFF");
    }
    ws_append_str(line, sizeof(line), &pos, "\r\n");
    ws_log_write(POGO_LOG_PATH, line);
}

static void pogo_state_write_sz(HANDLE key, const WCHAR *name, const WCHAR *val) {
    if (!val || !val[0]) return;
    ULONG chars = 0;
    while (val[chars]) chars++;
    UNICODE_STRING vn;
    RtlInitUnicodeString(&vn, name);
    (void)ZwSetValueKey(key, &vn, 0, POGO_REG_SZ, (PVOID)val,
                        (chars + 1U) * (ULONG)sizeof(WCHAR));
}

/* Runs at PASSIVE_LEVEL via IO_WORKITEM: all registry/file I/O happens here. */
static BOOLEAN pogo_state_reg_write(const POGO_STATE_DATA *st) {
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    RtlInitUnicodeString(&path, POGO_STATE_REG_PATH);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS status = ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0, NULL, 0, NULL);
    if (!NT_SUCCESS(status) || !key) return FALSE;

    static const WCHAR *const names[6] = {
        L"PogoAttached", L"HallClosed", L"SlateMode", L"AttachSeq", L"KeyboardBattery",
        L"HostMacSynced"
    };
    ULONG vals[6] = {
        st->PogoAttached, st->HallClosed, st->SlateMode, st->AttachSeq, st->KeyboardBattery,
        st->HostMacSynced
    };
    BOOLEAN ok = TRUE;
    for (unsigned i = 0; i < 6U; i++) {
        UNICODE_STRING vn;
        RtlInitUnicodeString(&vn, names[i]);
        NTSTATUS vs = ZwSetValueKey(key, &vn, 0, POGO_REG_DWORD, &vals[i], sizeof(vals[i]));
        if (!NT_SUCCESS(vs)) ok = FALSE;
    }
    pogo_state_write_sz(key, L"SyncFrameHex", st->SyncFrameHex);
    pogo_state_write_sz(key, L"KeyboardMac", st->KeyboardMac);
    ZwClose(key);
    return ok;
}

static VOID PogoStateWork(PDEVICE_OBJECT Dev, PVOID Ctx) {
    (void)Dev;
    POGO_EXT *ext = (POGO_EXT *)Ctx;
    if (!ext) return;
    for (;;) {
        __atomic_store_n(&ext->state_pending, 0, __ATOMIC_RELEASE);
        POGO_STATE_DATA snap = pogo_state_snapshot(ext);
        (void)pogo_state_reg_write(&snap);
        if (!ext->state_log_valid || snap.PogoAttached != ext->state_log_attached) {
            ext->state_log_valid = TRUE;
            ext->state_log_attached = snap.PogoAttached;
            pogo_log_state_line(&snap);
        }
        if (__atomic_load_n(&ext->state_pending, __ATOMIC_ACQUIRE) == 0) {
            __atomic_store_n(&ext->state_work_queued, 0, __ATOMIC_RELEASE);
            if (__atomic_load_n(&ext->state_pending, __ATOMIC_ACQUIRE) == 0) break;
            /* New update landed after clearing queued; process it in this pass. */
            if (__atomic_exchange_n(&ext->state_work_queued, 1, __ATOMIC_ACQ_REL) != 0) break;
        }
    }
}

static void pogo_pad_lift_all(POGO_EXT *ext, uint8_t keep_btn);

/* Debounced GPIO 137 attach/detach edge (or resume delta): bump AttachSeq,
 * emit Slate Mode HID report and schedule async registry telemetry. */
static void pogo_state_set_attached(POGO_EXT *ext, BOOLEAN attached) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->state_lock);
    BOOLEAN was_attached = (ext->state.PogoAttached != 0U) ? TRUE : FALSE;
    ULONG val = attached ? 1U : 0U;
    if (ext->state.PogoAttached != val) ext->state.AttachSeq++;
    ext->state.PogoAttached = val;
    ext->state.SlateMode = val;
    KeReleaseSpinLock(&ext->state_lock, irql);

    ext->slate_mode = attached;
    /* PogoAttached 0 -> 1: cleanly lift any BLE-injected touchpad contacts so
     * they cannot leak into the shared PTP/mouse state once the Pogo UART
     * touchpad takes over. */
    if (attached && !was_attached) {
        pogo_typing_guard_reset(ext);
        pogo_pad_lift_all(ext, 0);
    } else if (!attached && was_attached) {
        pogo_typing_guard_reset(ext);
    }
    pogo_emit_slate_report(ext, attached);
    log_kv("CaihongPogo: SlateMode edge", attached ? 1U : 0U, 0U, 0U, 0U);
    pogo_state_schedule(ext);
}

static void pogo_slate_boot_snapshot(POGO_EXT *ext, BOOLEAN attached) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->state_lock);
    ULONG val = attached ? 1U : 0U;
    ext->state.PogoAttached = val;
    ext->state.SlateMode = val;
    ext->state.HallClosed = 0U;
    ext->state.KeyboardBattery = POGO_BATT_UNKNOWN;
    if (attached) ext->state.AttachSeq++;
    KeReleaseSpinLock(&ext->state_lock, irql);

    ext->slate_mode = attached;
    pogo_emit_slate_report(ext, attached);
    log_kv("CaihongPogo: Slate boot snapshot", ext->detect_stable, val, 0U, 0U);
    pogo_state_schedule(ext);
}

static void pogo_state_set_hall(POGO_EXT *ext, BOOLEAN closed) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->state_lock);
    ext->state.HallClosed = closed ? 1U : 0U;
    KeReleaseSpinLock(&ext->state_lock, irql);
    if (ext->hall_cb)
        ExNotifyCallback(ext->hall_cb, (PVOID)(ULONG_PTR)(closed ? 1U : 0U), NULL);
    pogo_state_schedule(ext);
}

/* Tinno one-wire battery status (cmd 0x3B sub 0x0E / sub 0x08 pay[2]). */
static void pogo_note_battery(POGO_EXT *ext, uint8_t level) {
    ext->batt_level = level;
    if (level > 100U) return;
    BOOLEAN changed = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->state_lock);
    if (ext->state.KeyboardBattery != (ULONG)level) {
        ext->state.KeyboardBattery = (ULONG)level;
        changed = TRUE;
    }
    KeReleaseSpinLock(&ext->state_lock, irql);
    if (changed) pogo_state_schedule(ext);
}

static BOOLEAN pogo_is_low_power(POGO_EXT *ext) {
    return (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0) ||
           (__atomic_load_n(&ext->low_power_epoch, __ATOMIC_ACQUIRE) != 0);
}

static void pogo_sysctrl_pulse(POGO_EXT *ext, uint8_t code) {
    uint8_t srep[2] = { RID_SYSCTRL, code };
    pogo_emit_report(ext, srep, sizeof(srep));
    ws_sleep_ms(10);
    srep[1] = 0x00U;
    pogo_emit_report(ext, srep, sizeof(srep));
}

static void pogo_wake_pulse(POGO_EXT *ext) {
    uint64_t now = pogo_now_ms();
    if (ext->last_wake_pulse_ms != 0ULL && (now - ext->last_wake_pulse_ms) < 2000ULL) return;
    ext->last_wake_pulse_ms = now;
    pogo_sysctrl_pulse(ext, 0x02U);
}

static void pogo_submit_merged_keys(POGO_EXT *ext) {
    POGO_KBD_REPORT rep;
    rep.report_id = RID_KBD;
    rep.mods = ext->last_keys[0];
    rep.reserved = 0;
    for (unsigned i = 0; i < 6; i++) rep.keys[i] = ext->last_keys[2 + i];
    if (ext->back_as_esc) {
        BOOLEAN present = FALSE;
        for (unsigned i = 0; i < 6; i++) {
            if (rep.keys[i] == 0x29U) { present = TRUE; break; }
        }
        if (!present) {
            for (unsigned i = 0; i < 6; i++) {
                if (rep.keys[i] == 0U) { rep.keys[i] = 0x29U; break; }
            }
        }
    }
    ext->kbd_reports++;
    pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
}

static uint16_t pogo_map_consumer(uint16_t raw) {
    /* Top-left AC Back is merged into the keyboard report as HID Escape. */
    if (raw == 0x0224U) return 0;
    /* Oplus vendor AI/Voice & LockScreen codes are translated into Win+H / Win+L. */
    if (raw == POGO_CON_AI_VOICE || raw == POGO_CON_LOCKSCREEN) return 0;
    /* Pass through every standard Consumer Page usage (brightness 0x6F/0x70,
     * media 0xB5/0xB6/0xB7/0xCD, mute 0xE2, volume 0xE9/0xEA, and other Fn
     * utility usages) instead of an incomplete fixed whitelist. */
    if (raw == 0U || raw > POGO_CONSUMER_USAGE_MAX) return 0;
    return raw;
}

/* Map unmodified single-key OnePlus Pad Pro top-row special keys (Voice F13,
 * Screenshot PrintScreen, Lock Screen F24) to native Windows 11 chords.
 * Any physical modifier held (e.g. Alt+PrintScreen) bypasses translation. */
static uint16_t pogo_kbd_hotkey_chord(const uint8_t pay[8], uint8_t *out_mods, uint8_t *out_key) {
    if (!pay || !out_mods || !out_key) return 0U;
    if (pay[0] != 0U) return 0U;
    uint8_t only_key = 0U;
    for (unsigned i = 2U; i < 8U; i++) {
        uint8_t k = pay[i];
        if (k == 0U) continue;
        if (only_key != 0U) return 0U;
        only_key = k;
    }
    if (only_key == POGO_HID_KEY_F13) {
        *out_mods = POGO_MOD_LGUI;
        *out_key  = POGO_HID_KEY_H;
        return only_key;
    }
    if (only_key == POGO_HID_KEY_PRTSCR) {
        *out_mods = (uint8_t)(POGO_MOD_LGUI | POGO_MOD_LSHIFT);
        *out_key  = POGO_HID_KEY_S;
        return only_key;
    }
    if (only_key == POGO_HID_KEY_F24) {
        *out_mods = POGO_MOD_LGUI;
        *out_key  = POGO_HID_KEY_L;
        return only_key;
    }
    return 0U;
}

static uint16_t pogo_consumer_hotkey_chord(uint16_t raw, uint8_t *out_mods, uint8_t *out_key) {
    if (!out_mods || !out_key) return 0U;
    if (raw == POGO_CON_AI_VOICE) {
        *out_mods = POGO_MOD_LGUI;
        *out_key  = POGO_HID_KEY_H;
        return raw;
    }
    if (raw == POGO_CON_LOCKSCREEN) {
        *out_mods = POGO_MOD_LGUI;
        *out_key  = POGO_HID_KEY_L;
        return raw;
    }
    return 0U;
}

/* Emit a deterministic 4-phase chord tap (mods DOWN -> mods+key DOWN ->
 * key UP while mods held -> all UP) so Windows never opens lone Start Menu,
 * never auto-repeats toggles while held, and never leaves Win stuck across
 * a Win+L Secure Desktop lock transition. */
static void pogo_emit_hotkey_chord(POGO_EXT *ext, uint8_t mods, uint8_t key) {
    if (!ext || key == 0U) return;
    POGO_KBD_REPORT rep;
    for (size_t i = 0; i < sizeof(rep); i++) ((uint8_t *)&rep)[i] = 0;
    rep.report_id = RID_KBD;
    if (mods != 0U) {
        rep.mods = mods;
        ext->kbd_reports++;
        pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
        ws_sleep_ms(8);
    }
    rep.mods = mods;
    rep.keys[0] = key;
    ext->kbd_reports++;
    pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
    ws_sleep_ms(12);
    rep.keys[0] = 0U;
    if (mods != 0U) {
        ext->kbd_reports++;
        pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
        ws_sleep_ms(8);
        rep.mods = 0U;
    }
    ext->kbd_reports++;
    pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
}

static void pogo_handle_kbd_report(POGO_EXT *ext, const uint8_t pay[8], uint64_t now) {
    if (!ext || !pay) return;
    uint8_t hk_mods = 0U, hk_key = 0U;
    uint16_t hk = pogo_kbd_hotkey_chord(pay, &hk_mods, &hk_key);
    if (hk != 0U) {
        if (hk != ext->active_hotkey) {
            ext->active_hotkey = hk;
            if (pogo_is_low_power(ext)) pogo_wake_pulse(ext);
            pogo_emit_hotkey_chord(ext, hk_mods, hk_key);
        }
        return;
    }
    BOOLEAN had_kbd_hotkey = (ext->active_hotkey != 0U && ext->active_hotkey <= 0xFFU) ? TRUE : FALSE;
    if (had_kbd_hotkey) ext->active_hotkey = 0U;

    (void)pogo_note_keyboard_report(ext, pay, 8U, now);
    BOOLEAN any_key = FALSE;
    BOOLEAN had_prev = ext->back_as_esc;
    for (unsigned k = 0; k < 8; k++) {
        if (ext->last_keys[k]) had_prev = TRUE;
        ext->last_keys[k] = pay[k];
        if (pay[k]) any_key = TRUE;
    }
    if (any_key && pogo_is_low_power(ext)) pogo_wake_pulse(ext);
    if (had_kbd_hotkey && !any_key && !had_prev) return;
    pogo_submit_merged_keys(ext);
}

static void pogo_submit_consumer(POGO_EXT *ext, uint16_t usage) {
    POGO_CONSUMER_REPORT rep;
    rep.report_id = RID_CONSUMER;
    rep.usage = usage;
    if (usage) ext->media_reports++;
    pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
}

static BOOLEAN pt_contains(const POGO_PAD_PT *pts, uint32_t n, uint8_t id) {
    for (uint32_t i = 0; i < n; i++) {
        if (pts[i].id == id) return TRUE;
    }
    return FALSE;
}

static void pogo_pad_emit_ptp(POGO_EXT *ext, const POGO_PAD_PT *next, uint32_t n, uint8_t btn) {
    uint8_t sel = __atomic_load_n(&ext->ptp_selective, __ATOMIC_ACQUIRE);
    BOOLEAN surf_en = (sel & 1U) != 0U;
    BOOLEAN btn_en  = (sel & 2U) != 0U;

    POGO_PTP_REPORT rep;
    for (size_t i = 0; i < sizeof(rep); i++) ((uint8_t *)&rep)[i] = 0;
    rep.report_id = RID_PTP;
    rep.scan_time = hid_scan_time_100us();
    rep.buttons = btn_en ? (btn ? 1U : 0U) : 0U;

    uint8_t out_n = 0;
    if (surf_en) {
        for (uint32_t i = 0; i < n && out_n < PTP_MAX_CONTACTS; i++) {
            rep.contacts[out_n].flags = 0x03U; /* Confidence + Tip Switch */
            rep.contacts[out_n].contact_id = next[i].id;
            rep.contacts[out_n].x = next[i].x;
            rep.contacts[out_n].y = next[i].y;
            out_n++;
        }
        /* Include lifted fingers one final time with Confidence=1, Tip=0 */
        for (uint32_t i = 0; i < ext->pad_count && out_n < PTP_MAX_CONTACTS; i++) {
            if (pt_contains(next, n, ext->pad_active[i].id)) continue;
            rep.contacts[out_n].flags = 0x01U; /* Confidence=1, Tip=0 (lift) */
            rep.contacts[out_n].contact_id = ext->pad_active[i].id;
            rep.contacts[out_n].x = ext->pad_active[i].x;
            rep.contacts[out_n].y = ext->pad_active[i].y;
            out_n++;
        }
    }
    rep.contact_count = out_n;
    if (out_n > 0 || rep.buttons != ext->pad_buttons) {
        ext->pad_reports++;
        pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
        if (n == 0U && out_n > 0U) {
            /* Close multi-finger gesture / tap timers with an explicit
             * zero-contact PTP frame after the final lift report. */
            POGO_PTP_REPORT idle;
            for (size_t i = 0; i < sizeof(idle); i++) ((uint8_t *)&idle)[i] = 0;
            idle.report_id = RID_PTP;
            idle.scan_time = hid_scan_time_100us();
            idle.buttons = rep.buttons;
            pogo_emit_report(ext, &idle, (uint8_t)sizeof(idle));
        }
    }
}

static void pogo_pad_emit_mouse(POGO_EXT *ext, const POGO_PAD_PT *next, uint32_t n, uint8_t raw_flags) {
    int16_t dx = 0, dy = 0;
    uint8_t btn = raw_flags ? (((raw_flags & 2U) || n >= 2U) ? 2U : 1U) : 0U;
    if (n == 1U) {
        if (ext->mouse_have_prev && ext->mouse_prev_id == next[0].id) {
            int32_t rx = (int32_t)next[0].x - ext->mouse_prev_x;
            int32_t ry = (int32_t)next[0].y - ext->mouse_prev_y;
            if (rx > -400 && rx < 400 && ry > -400 && ry < 400) {
                ext->mouse_acc_x += rx;
                ext->mouse_acc_y += ry;
                int32_t mx = ext->mouse_acc_x / 2;
                int32_t my = ext->mouse_acc_y / 2;
                ext->mouse_acc_x -= mx * 2;
                ext->mouse_acc_y -= my * 2;
                dx = (int16_t)mx;
                dy = (int16_t)my;
            }
        }
        ext->mouse_prev_id = next[0].id;
        ext->mouse_prev_x = (int32_t)next[0].x;
        ext->mouse_prev_y = (int32_t)next[0].y;
        ext->mouse_have_prev = TRUE;
    } else {
        ext->mouse_have_prev = FALSE;
        ext->mouse_acc_x = 0;
        ext->mouse_acc_y = 0;
    }
    if (dx || dy || btn != ext->pad_buttons) {
        POGO_MOUSE_REPORT rep;
        rep.report_id = RID_MOUSE;
        rep.buttons = btn;
        rep.dx = dx;
        rep.dy = dy;
        rep.wheel = 0;
        ext->pad_reports++;
        pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
    }
}

static void pogo_pad_lift_all(POGO_EXT *ext, uint8_t keep_btn) {
    uint8_t target = keep_btn ? 1U : 0U;
    if (ext->pad_count == 0U && ext->pad_buttons == target) return;
    if (__atomic_load_n(&ext->ptp_input_mode, __ATOMIC_ACQUIRE) == PTP_MODE_PTP) {
        pogo_pad_emit_ptp(ext, NULL, 0, target);
    } else if (ext->pad_buttons != target) {
        POGO_MOUSE_REPORT rep = { RID_MOUSE, target, 0, 0, 0 };
        pogo_emit_report(ext, &rep, (uint8_t)sizeof(rep));
    }
    ext->pad_count = 0;
    ext->pad_buttons = target;
    ext->pad_suppressed = 0;
    ext->mouse_have_prev = FALSE;
    ext->mouse_acc_x = 0;
    ext->mouse_acc_y = 0;
}

static void pogo_pad_update(POGO_EXT *ext, const uint8_t *p, uint32_t size) {
    if (size < 2U || size > 30U || p[size - 2U] > PTP_MAX_CONTACTS ||
        5U * (uint32_t)p[size - 2U] > size - 2U) {
        return;
    }
    if (ext->touchpad_disabled == 1) {
        pogo_pad_lift_all(ext, 0);
        return;
    }

    uint64_t now_ms = pogo_now_ms();
    BOOLEAN typing = pogo_typing_guard_active(now_ms, ext->last_kbd_ms);
    POGO_PAD_PT cand[PTP_MAX_CONTACTS];
    BOOLEAN cand_active[PTP_MAX_CONTACTS];
    BOOLEAN cand_palm[PTP_MAX_CONTACTS];
    uint32_t nc = 0, seen = 0;
    for (uint32_t i = 0; i < (uint32_t)p[size - 2U]; i++) {
        const uint8_t *rec = p + 5U * i;
        uint8_t id = rec[0] >> 4;
        if (seen & (1U << id)) return;
        seen |= (1U << id);
        if (!(rec[0] & 2U)) {
            ext->pad_suppressed &= (uint16_t)~(1U << id);
            continue;
        }
        if (ext->pad_suppressed & (1U << id)) continue;
        uint16_t x = (uint16_t)((uint16_t)rec[1] | ((uint16_t)rec[2] << 8));
        uint16_t y = (uint16_t)((uint16_t)rec[3] | ((uint16_t)rec[4] << 8));
        if (x > PTP_RAW_MAX_X || y > PTP_RAW_MAX_Y) return;
        cand[nc].id = id;
        cand[nc].x = x;
        cand[nc].y = y;
        cand_active[nc] = pt_contains(ext->pad_active, ext->pad_count, id);
        cand_palm[nc] = (x < POGO_PAD_PALM_MARGIN_X ||
                         x > PTP_RAW_MAX_X - POGO_PAD_PALM_MARGIN_X ||
                         y < POGO_PAD_PALM_MARGIN_Y ||
                         y > PTP_RAW_MAX_Y - POGO_PAD_PALM_MARGIN_Y) ? TRUE : FALSE;
        nc++;
    }

    /* Total touches (frame + omitted active) decides whether this is a
     * multi-finger gesture allowed through the typing guard. */
    uint32_t total_contacts = nc;
    for (uint32_t i = 0; i < ext->pad_count; i++) {
        if (!(seen & (1U << ext->pad_active[i].id))) total_contacts++;
    }

    POGO_PAD_PT next[PTP_MAX_CONTACTS];
    uint32_t n = 0;
    for (uint32_t i = 0; i < nc; i++) {
        if (pogo_pad_should_suppress_new_contact(cand_active[i], cand_palm[i],
                                                 typing, total_contacts)) {
            ext->pad_suppressed |= (uint16_t)(1U << cand[i].id);
            continue;
        }
        next[n++] = cand[i];
    }
    /* Preserve active contacts omitted from partial MCU updates */
    for (uint32_t i = 0; i < ext->pad_count; i++) {
        if (seen & (1U << ext->pad_active[i].id)) continue;
        if (n == PTP_MAX_CONTACTS) return;
        next[n++] = ext->pad_active[i];
    }

    uint8_t raw_flags = p[size - 1U] & 3U;
    uint8_t next_btn = raw_flags ? 1U : 0U;

    if (__atomic_load_n(&ext->ptp_input_mode, __ATOMIC_ACQUIRE) == PTP_MODE_PTP) {
        pogo_pad_emit_ptp(ext, next, n, next_btn);
        ext->pad_buttons = next_btn;
        ext->mouse_have_prev = FALSE;
    } else {
        pogo_pad_emit_mouse(ext, next, n, raw_flags);
        ext->pad_buttons = raw_flags ? (((raw_flags & 2U) || n >= 2U) ? 2U : 1U) : 0U;
    }

    for (uint32_t i = 0; i < n; i++) ext->pad_active[i] = next[i];
    ext->pad_count = n;
}

/* ============================================================================
 * BLE HOGP Touchpad -> Certified Win11 PTP / Mouse Fallback Bridge (RID 11)
 * ============================================================================ */
static void pogo_ble_ptp_enqueue(POGO_EXT *ext, const POGO_BLE_PTP_INJECT *pkt) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->ble_ptp_lock);
    if (ext->ble_ptp_count == 8U) {
        /* Drop oldest so the latest finger frame is never delayed */
        ext->ble_ptp_head = (ext->ble_ptp_head + 1U) % 8U;
        ext->ble_ptp_count--;
    }
    uint8_t *dst = (uint8_t *)&ext->ble_ptp_q[ext->ble_ptp_tail];
    const uint8_t *src = (const uint8_t *)pkt;
    for (size_t i = 0; i < sizeof(POGO_BLE_PTP_INJECT); i++) dst[i] = src[i];
    ext->ble_ptp_tail = (ext->ble_ptp_tail + 1U) % 8U;
    ext->ble_ptp_count++;
    KeReleaseSpinLock(&ext->ble_ptp_lock, irql);
    KeSetEvent(&ext->wake_ev, IO_NO_INCREMENT, FALSE);
}

static void pogo_drain_ble_ptp(POGO_EXT *ext) {
    for (;;) {
        POGO_BLE_PTP_INJECT pkt;
        BOOLEAN have = FALSE;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->ble_ptp_lock);
        if (ext->ble_ptp_count > 0U) {
            uint8_t *dst = (uint8_t *)&pkt;
            const uint8_t *src = (const uint8_t *)&ext->ble_ptp_q[ext->ble_ptp_head];
            for (size_t i = 0; i < sizeof(POGO_BLE_PTP_INJECT); i++) dst[i] = src[i];
            ext->ble_ptp_head = (ext->ble_ptp_head + 1U) % 8U;
            ext->ble_ptp_count--;
            have = TRUE;
        }
        KeReleaseSpinLock(&ext->ble_ptp_lock, irql);
        if (!have) break;

        /* Never fight live Pogo UART input, closed Hall lid, or display-off */
        if (ext->state.PogoAttached != 0U || ext->hall_closed ||
            __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) != 0) {
            continue;
        }
        if (!ext->ble_ptp_logged) {
            ext->ble_ptp_logged = TRUE;
            ws_log_write(POGO_LOG_PATH, "CaihongPogo: BLE PTP bridge active\r\n");
        }
        if ((pkt.flags & 1U) != 0U) {
            pogo_pad_lift_all(ext, 0);
            continue;
        }

        POGO_PAD_PT next[PTP_MAX_CONTACTS];
        uint32_t n = 0;
        uint32_t seen = 0;
        uint32_t cnt = pkt.count;
        if (cnt > PTP_MAX_CONTACTS) cnt = PTP_MAX_CONTACTS;
        for (uint32_t i = 0; i < cnt; i++) {
            const POGO_BLE_PTP_SLOT *slot = &pkt.slots[i];
            if ((slot->flags & 0x02U) == 0U) continue; /* TipSwitch required */
            if (slot->x > PTP_RAW_MAX_X || slot->y > PTP_RAW_MAX_Y) continue;
            uint32_t idbit = 1U << (slot->id & 0x0FU);
            if (seen & idbit) continue;
            seen |= idbit;
            next[n].id = slot->id;
            next[n].x = slot->x;
            next[n].y = slot->y;
            n++;
        }

        uint8_t raw_flags = pkt.buttons & 3U;
        if (__atomic_load_n(&ext->ptp_input_mode, __ATOMIC_ACQUIRE) == PTP_MODE_PTP) {
            pogo_pad_emit_ptp(ext, next, n, raw_flags ? 1U : 0U);
            ext->pad_buttons = raw_flags ? 1U : 0U;
            ext->mouse_have_prev = FALSE;
        } else {
            pogo_pad_emit_mouse(ext, next, n, raw_flags);
            ext->pad_buttons = raw_flags ? (((raw_flags & 2U) || n >= 2U) ? 2U : 1U) : 0U;
        }
        for (uint32_t i = 0; i < n; i++) ext->pad_active[i] = next[i];
        ext->pad_count = n;
    }
}

/* ============================================================================
 * QUP1 SE7 UART Bring-Up & Tinno Half-Duplex TX
 * ============================================================================ */
static uint32_t pogo_baud_clock(volatile void *clk, volatile void *se) {
    const uint32_t rcg = 0x770U;
    uint32_t dfs = mmio_read32(clk, rcg + 0x14U);
    if (dfs == 0xFFFFFFFFU) return 0;
    if (dfs & 1U) {
        for (uint32_t level = 0; level < 8U; level++) {
            uint32_t cfg = mmio_read32(clk, rcg + 0x1CU + 4U * level);
            if (((cfg >> 8) & 7U) != 6U || ((cfg >> 12) & 3U) != 2U) continue;
            uint32_t m = mmio_read32(clk, rcg + 0x5CU + 4U * level) & 0xFFFFU;
            uint32_t n = m + (~mmio_read32(clk, rcg + 0x9CU + 4U * level) & 0xFFFFU);
            uint32_t prediv = (cfg & 31U) ? ((cfg & 31U) + 1U) : 2U;
            uint64_t target = 14745600ULL * (uint64_t)n * (uint64_t)prediv;
            uint64_t numer  = 600000000ULL * (uint64_t)m;
            if (!target || !numer || (numer % target) != 0ULL) continue;
            uint32_t div = (uint32_t)(numer / target);
            if (div > 0xFFFU) continue;
            mmio_write32(se, SE_GENI_CLK_SEL, level);
            return div;
        }
        return 0;
    }
    if (mmio_read32(clk, rcg) & 1U) return 0;
    reg_bits(clk, rcg + 8U,  0xFFFFU, 768U);
    reg_bits(clk, rcg + 12U, 0xFFFFU, ~(15625U - 768U));
    reg_bits(clk, rcg + 16U, 0xFFFFU, ~15625U);
    reg_bits(clk, rcg + 4U,  0x371FU, 0x2601U);
    reg_bits(clk, rcg,       1U,      1U);
    for (uint32_t i = 0; i < 100U; i++) {
        if (!(mmio_read32(clk, rcg) & 1U)) return 1U;
        KeStallExecutionProcessor(1);
    }
    return 0;
}

static void pogo_stop_se(volatile void *se) {
    mmio_write32(se, SE_IRQ_EN, 0);
    mmio_write32(se, SE_GENI_M_IRQ_EN, 0);
    mmio_write32(se, SE_GENI_S_IRQ_EN, 0);
    if (mmio_read32(se, SE_GENI_STATUS) & 0x1000U) {
        mmio_write32(se, SE_GENI_S_CMD_CTRL, 4U);
        for (uint32_t i = 0; i < 500U && (mmio_read32(se, SE_GENI_STATUS) & 0x1000U); i++)
            KeStallExecutionProcessor(10);
        if (mmio_read32(se, SE_GENI_STATUS) & 0x1000U) {
            mmio_write32(se, SE_GENI_S_CMD_CTRL, 2U);
            for (uint32_t i = 0; i < 500U && (mmio_read32(se, SE_GENI_STATUS) & 0x1000U); i++)
                KeStallExecutionProcessor(10);
        }
    }
    if (mmio_read32(se, SE_GENI_STATUS) & 1U) {
        mmio_write32(se, SE_GENI_M_CMD_CTRL, 4U);
        for (uint32_t i = 0; i < 500U && (mmio_read32(se, SE_GENI_STATUS) & 1U); i++)
            KeStallExecutionProcessor(10);
        if (mmio_read32(se, SE_GENI_STATUS) & 1U) {
            mmio_write32(se, SE_GENI_M_CMD_CTRL, 2U);
            for (uint32_t i = 0; i < 500U && (mmio_read32(se, SE_GENI_STATUS) & 1U); i++)
                KeStallExecutionProcessor(10);
        }
    }
    for (uint32_t i = 0; i < 256U && (mmio_read32(se, SE_GENI_RX_FIFO_STATUS) & 0x01FFFFFFU); i++)
        (void)mmio_read32(se, SE_GENI_RX_FIFOn);
    mmio_write32(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
    mmio_write32(se, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFU);
}

static BOOLEAN pogo_init_hw(POGO_EXT *ext) {
    /* 1. Vote QUP1 wrapper + SE7 clocks */
    const uint32_t core = 0xFU << 18;
    const uint32_t s7   = 1U << 16;
    if (mmio_read32(ext->gcc_vote, 8U) == 0xFFFFFFFFU ||
        mmio_read32(ext->gcc_vote, 16U) == 0xFFFFFFFFU) {
        ws_log_write(POGO_LOG_PATH, "CaihongPogo: GCC vote read 0xFFFFFFFF\r\n");
        return FALSE;
    }
    reg_bits(ext->gcc_vote, 8U,  core, core);
    reg_bits(ext->gcc_vote, 16U, s7,   s7);

    BOOLEAN ready = FALSE;
    for (uint32_t i = 0; i < 25U && !ready; i++) {
        ready = (mmio_read32(ext->gcc_clk, 0x764U) & (1U << 31)) == 0U;
        const uint32_t branches[4] = { 0x154U, 0x144U, 0x13CU, 0x140U };
        for (uint32_t b = 0; b < 4U; b++) {
            uint32_t br = mmio_read32(ext->gcc_wrap, branches[b]);
            if (br == 0xFFFFFFFFU || ((br >> 31) && !(branches[b] <= 0x140U && (br & 2U))))
                ready = FALSE;
        }
        if (!ready) ws_sleep_ms(1);
    }
    if (!ready) {
        log_kv("CaihongPogo: clocks not ready",
               mmio_read32(ext->gcc_clk, 0x764U),
               mmio_read32(ext->gcc_wrap, 0x154U),
               mmio_read32(ext->gcc_wrap, 0x144U),
               mmio_read32(ext->gcc_wrap, 0x13CU));
        return FALSE;
    }

    /* 2. Init QUP1 SE7 UART @ 921600 baud */
    volatile void *se = ext->se;
    pogo_stop_se(se);

    uint32_t fw   = mmio_read32(se, GENI_FW_REVISION_RO);
    uint32_t ifd  = mmio_read32(se, GENI_IF_DISABLE_RO);
    uint32_t stat = mmio_read32(se, SE_GENI_STATUS);
    ext->fw_rev = fw;
    if (((fw >> 8) & 0xFFU) != 2U || (ifd & 1U) != 0U || (stat & 0x1001U) != 0U) {
        log_kv("CaihongPogo: SE7 bad state", fw, ifd, stat, 0);
        return FALSE;
    }
    uint32_t depth = (mmio_read32(se, SE_HW_PARAM_1) >> 16) & 0xFFU;
    if (depth < 8U) depth = 48U;

    uint32_t div = pogo_baud_clock(ext->gcc_clk, se);
    ext->clk_div = div;
    if (!div) {
        log_kv("CaihongPogo: baud clock failed", mmio_read32(ext->gcc_clk, 0x784U), 0, 0, 0);
        return FALSE;
    }

    mmio_write32(se, GENI_SER_M_CLK_CFG, (div << 4) | 1U);
    mmio_write32(se, GENI_SER_S_CLK_CFG, (div << 4) | 1U);
    reg_bits(se, SE_GENI_CGC_CTRL,   0x7FU, 0x7FU);
    reg_bits(se, SE_DMA_GENERAL_CFG, 0x0FU, 0x0FU);
    mmio_write32(se, GENI_OUTPUT_CTRL, 0x7FU);
    mmio_write32(se, GENI_FORCE_DEFAULT_REG, 1U);
    mmio_write32(se, SE_GSI_EVENT_EN, 0U);
    mmio_write32(se, SE_IRQ_EN, 0U);
    reg_bits(se, SE_GENI_DMA_MODE_EN, 1U, 0U);
    mmio_write32(se, 0x240U, 0x431CU); /* four-pad UART routing TX2/RX3 */
    mmio_write32(se, 0x22CU, 0U);      /* loopback off */
    mmio_write32(se, 0x25CU, 2U);      /* ignore CTS */
    mmio_write32(se, 0x268U, 8U);      /* TX word len 8 */
    mmio_write32(se, 0x26CU, 0U);      /* 1 stop bit */
    mmio_write32(se, 0x280U, 0U);      /* RX cfg */
    mmio_write32(se, 0x28CU, 8U);      /* RX word len 8 */
    mmio_write32(se, 0x294U, 160U);    /* RX stale count */
    mmio_write32(se, 0x2A4U, 0U);      /* TX parity none */
    mmio_write32(se, 0x2A8U, 0U);      /* RX parity none */

    mmio_write32(se, SE_GENI_TX_PACKING_CFG0, 0x0EU | (0x10EU << 10));
    mmio_write32(se, SE_GENI_TX_PACKING_CFG0 + 4U, 0x20EU | (0x30FU << 10));
    mmio_write32(se, SE_GENI_RX_PACKING_CFG0, 0x0EU | (0x10EU << 10));
    mmio_write32(se, SE_GENI_RX_PACKING_CFG0 + 4U, 0x20EU | (0x30FU << 10));

    mmio_write32(se, SE_GENI_BYTE_GRAN, 0U);
    mmio_write32(se, SE_GENI_RX_WATERMARK, 1U);
    mmio_write32(se, SE_GENI_RX_RFR_WM, depth - 2U);
    mmio_write32(se, SE_GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
    mmio_write32(se, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFU);
    mmio_write32(se, SE_GENI_S_CMD0, (1U << 27) | 0xE0U); /* start continuous RX */
    KeStallExecutionProcessor(40);

    uint32_t active = mmio_read32(se, SE_GENI_STATUS);
    if ((active & (1U << 12)) == 0U) {
        log_kv("CaihongPogo: RX did not start", active, fw, div, depth);
        return FALSE;
    }

    /* 3. Configure TLMM pins */
    mmio_write32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_DIR), 0U);
    reg_bits(ext->tlmm, TLMM_GPIO_CFG(GPIO_POGO_DIR),    0x3FFU, 1U << 9);          /* GPIO 14 out */
    reg_bits(ext->tlmm, TLMM_GPIO_CFG(GPIO_POGO_DETECT), 0x3FFU, 3U);               /* GPIO 137 in + PU */
    reg_bits(ext->tlmm, TLMM_GPIO_CFG(GPIO_POGO_TX),     0x3FFU, (3U << 6) | 4U);   /* GPIO 62 fn1 8mA */
    reg_bits(ext->tlmm, TLMM_GPIO_CFG(GPIO_POGO_RX),     0x3FFU, 4U);               /* GPIO 63 fn1 */
    reg_bits(ext->tlmm, TLMM_GPIO_CFG(GPIO_POGO_RAIL),   0x3FFU, 1U << 9);          /* GPIO 100 out */

    ext->powered = (mmio_read32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_RAIL)) & 2U) != 0U;
    log_kv("CaihongPogo: HW init OK", fw, div, active,
           mmio_read32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_DETECT)) & 1U);
    return TRUE;
}

static BOOLEAN pogo_uart_write(POGO_EXT *ext, const uint8_t *payload, uint32_t len) {
    if (!payload || !len || len > 24U) return FALSE;
    if (mmio_read32(ext->se, SE_GENI_STATUS) & 1U) return FALSE;

    uint8_t pkt[8 + 3 + 24 + 2 + 5];
    for (uint32_t i = 0; i < 8U; i++) pkt[i] = 0x55U;
    pkt[8]  = 0xF1U;
    pkt[9]  = 0xA2U;
    pkt[10] = 0xA1U;
    for (uint32_t i = 0; i < len; i++) pkt[11U + i] = payload[i];
    uint32_t crc_off = 11U + len;
    uint16_t crc = pogo_crc16(pkt + 8, 3U + len);
    pkt[crc_off]      = (uint8_t)(crc >> 8);
    pkt[crc_off + 1U] = (uint8_t)(crc & 0xFFU);
    pkt[crc_off + 2U] = 0xFEU;
    for (uint32_t i = 0; i < 4U; i++) pkt[crc_off + 3U + i] = 0xAAU;
    uint32_t total = crc_off + 7U;

    mmio_write32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_DIR), 2U);
    KeStallExecutionProcessor(450);
    mmio_write32(ext->se, SE_GENI_M_IRQ_CLEAR, 1U);
    mmio_write32(ext->se, 0x270U, total);
    mmio_write32(ext->se, SE_GENI_M_CMD0, 1U << 27);
    for (uint32_t i = 0; i < total; i += 4U) {
        uint32_t w = 0;
        for (uint32_t j = 0; j < 4U && i + j < total; j++)
            w |= ((uint32_t)pkt[i + j]) << (8U * j);
        mmio_write32(ext->se, SE_GENI_TX_FIFOn, w);
    }
    for (uint32_t i = 0; i < 100U && !(mmio_read32(ext->se, SE_GENI_M_IRQ_STATUS) & 1U); i++)
        KeStallExecutionProcessor(10);
    BOOLEAN ok = (mmio_read32(ext->se, SE_GENI_M_IRQ_STATUS) & 1U) != 0U;
    KeStallExecutionProcessor(300);
    mmio_write32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_DIR), 0U);
    return ok;
}

static BOOLEAN pogo_tx_frame(POGO_EXT *ext, const uint8_t *payload, uint32_t len) {
    return pogo_uart_write(ext, payload, len);
}

static void pogo_wake_cover(POGO_EXT *ext) {
    static const uint8_t cmd[5] = { 0x3AU, 3U, 2U, 1U, 0U };
    (void)pogo_tx_frame(ext, cmd, sizeof(cmd));
}

static void pogo_sleep_cover(POGO_EXT *ext) {
    static const uint8_t cmd[5] = { 0x3AU, 3U, 2U, 1U, 1U };
    (void)pogo_tx_frame(ext, cmd, sizeof(cmd));
}

/* Decide cover MCU sleep/wake transition for Modern Standby / display-off:
 *   1 = send pogo_sleep_cover, 2 = send pogo_wake_cover, 0 = no action. */
static int pogo_cover_sleep_action(BOOLEAN attached, BOOLEAN powered,
                                   BOOLEAN low_power, BOOLEAN cover_asleep) {
    if (!attached || !powered) return 0;
    if (low_power && !cover_asleep) return 1;
    if (!low_power && cover_asleep) return 2;
    return 0;
}

static void pogo_hex_bytes(char *out, const uint8_t *data, uint32_t count) {
    static const char kHex[] = "0123456789ABCDEF";
    for (uint32_t i = 0; i < count; i++) {
        out[2U * i] = kHex[data[i] >> 4];
        out[2U * i + 1U] = kHex[data[i] & 0x0FU];
    }
    out[2U * count] = '\0';
}

static void pogo_format_mac(char *out, const uint8_t mac[6]) {
    static const char kHex[] = "0123456789ABCDEF";
    size_t pos = 0;
    for (unsigned i = 0; i < 6U; i++) {
        if (i) out[pos++] = ':';
        out[pos++] = kHex[mac[i] >> 4];
        out[pos++] = kHex[mac[i] & 0x0FU];
    }
    out[pos] = '\0';
}

static BOOLEAN pogo_mac_valid(const uint8_t mac[6]) {
    uint8_t any = 0U;
    uint8_t all_ff = 0xFFU;
    for (unsigned i = 0; i < 6U; i++) {
        any |= mac[i];
        all_ff &= mac[i];
    }
    return (any != 0U && all_ff != 0xFFU) ? TRUE : FALSE;
}

static int pogo_hex_nibble(WCHAR c) {
    if (c >= L'0' && c <= L'9') return (int)(c - L'0');
    if (c >= L'A' && c <= L'F') return (int)(c - L'A') + 10;
    if (c >= L'a' && c <= L'f') return (int)(c - L'a') + 10;
    return -1;
}

static BOOLEAN pogo_parse_mac_wstr(const WCHAR *s, uint32_t chars, uint8_t out[6]) {
    uint8_t tmp[6];
    unsigned n = 0;
    int hi = -1;
    for (uint32_t i = 0; i < chars && s[i] != 0; i++) {
        WCHAR c = s[i];
        if (c == L':' || c == L'-') continue;
        int v = pogo_hex_nibble(c);
        if (v < 0) return FALSE;
        if (hi < 0) {
            hi = v;
        } else {
            if (n >= 6U) return FALSE;
            tmp[n++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }
    if (hi >= 0 || n != 6U || !pogo_mac_valid(tmp)) return FALSE;
    for (unsigned i = 0; i < 6U; i++) out[i] = tmp[i];
    return TRUE;
}

/* Read HKLM\...\CaihongPogo\Parameters\HostBtMacBin (REG_BINARY) or
 * HostBtMac (REG_SZ "XX:XX:XX:XX:XX:XX") at PASSIVE_LEVEL. */
static BOOLEAN pogo_read_host_mac_reg(uint8_t out[6]) {
    UNICODE_STRING path;
    UNICODE_STRING vname;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;

    RtlInitUnicodeString(&path, POGO_PARAM_REG_PATH);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = ZwOpenKey(&key, KEY_QUERY_VALUE, &oa);
    if (!NT_SUCCESS(st) || !key) return FALSE;

    POGO_REG_VALUE_BUF kv;
    ULONG len = 0;
    for (size_t i = 0; i < sizeof(kv); i++) ((uint8_t *)&kv)[i] = 0;
    RtlInitUnicodeString(&vname, L"HostBtMacBin");
    st = ZwQueryValueKey(key, &vname, 2U /* KeyValuePartialInformation */, &kv, sizeof(kv), &len);
    if (NT_SUCCESS(st) && kv.Type == POGO_REG_BINARY && kv.DataLength == 6U &&
        pogo_mac_valid(kv.Data)) {
        for (unsigned i = 0; i < 6U; i++) out[i] = kv.Data[i];
        ZwClose(key);
        return TRUE;
    }

    for (size_t i = 0; i < sizeof(kv); i++) ((uint8_t *)&kv)[i] = 0;
    len = 0;
    RtlInitUnicodeString(&vname, L"HostBtMac");
    st = ZwQueryValueKey(key, &vname, 2U /* KeyValuePartialInformation */, &kv, sizeof(kv), &len);
    if (NT_SUCCESS(st) && kv.Type == POGO_REG_SZ && kv.DataLength >= 2U) {
        const WCHAR *ws = (const WCHAR *)kv.Data;
        uint32_t chars = (uint32_t)(kv.DataLength / sizeof(WCHAR));
        if (pogo_parse_mac_wstr(ws, chars, out)) {
            ZwClose(key);
            return TRUE;
        }
    }
    ZwClose(key);
    return FALSE;
}

/* Oplus Tinno UART cmd 0x3A / payload {0x0D, 0x06, host_mac[0..5]}:
 * push Windows host BT MAC once per attach (or when changed), max 2 tries / 400ms. */
static void pogo_sync_host_bt_mac(POGO_EXT *ext) {
    if (!ext || !ext->attached) return;
    uint64_t now = pogo_now_ms();

    if (now >= ext->host_mac_poll_ms) {
        ext->host_mac_poll_ms = now + 1000ULL;
        uint8_t mac[6];
        if (pogo_read_host_mac_reg(mac)) {
            BOOLEAN changed = !ext->host_mac_valid;
            for (unsigned i = 0; i < 6U; i++) {
                if (ext->host_mac[i] != mac[i]) changed = TRUE;
                ext->host_mac[i] = mac[i];
            }
            if (changed) {
                ext->host_mac_valid = TRUE;
                ext->host_mac_pushed = FALSE;
                ext->host_mac_attempts = 0U;
                ext->host_mac_next_ms = now;
                char macs[18];
                pogo_format_mac(macs, mac);
                char line[64];
                size_t pos = 0;
                ws_append_str(line, sizeof(line), &pos, "CaihongPogo: HostBtMac=");
                ws_append_str(line, sizeof(line), &pos, macs);
                ws_append_str(line, sizeof(line), &pos, "\r\n");
                ws_log_write(POGO_LOG_PATH, line);
            }
        }
    }

    if (ext->host_mac_valid && !ext->host_mac_pushed &&
        ext->host_mac_attempts < 2U && now >= ext->host_mac_next_ms) {
        uint8_t frame[10] = {
            0x3AU, 8U, 0x0DU, 6U,
            ext->host_mac[0], ext->host_mac[1], ext->host_mac[2],
            ext->host_mac[3], ext->host_mac[4], ext->host_mac[5]
        };
        if (pogo_tx_frame(ext, frame, sizeof(frame))) {
            ext->host_mac_attempts++;
            ext->host_mac_next_ms = now + 400ULL;
            log_kv("CaihongPogo: HostBtMac TX", ext->host_mac_attempts, 0x3AU, 0x0DU, 8U);
            if (ext->host_mac_attempts >= 2U) ext->host_mac_pushed = TRUE;
        } else {
            ext->host_mac_next_ms = now + 50ULL;
        }
    }
}

static void pogo_release_all(POGO_EXT *ext) {
    BOOLEAN had_keys = ext->back_as_esc;
    for (unsigned i = 0; i < 8; i++) {
        if (ext->last_keys[i]) had_keys = TRUE;
        ext->last_keys[i] = 0;
    }
    ext->back_as_esc = FALSE;
    ext->active_hotkey = 0U;
    pogo_typing_guard_reset(ext);
    if (had_keys) pogo_submit_merged_keys(ext);
    if (ext->active_consumer) {
        ext->active_consumer = 0;
        pogo_submit_consumer(ext, 0);
    }
    pogo_pad_lift_all(ext, 0);
}

static void pogo_resume_reset(POGO_EXT *ext) {
    if (!ext) return;
    ext->hall_debounce = 0U;
    ext->detect_debounce = 0U;
    pogo_typing_guard_reset(ext);
}

/* Worker power-gate step: entering D3/LPE lifts all held inputs; returning
 * from S0ix clears debounce counters and the typing palm guard. Returns TRUE
 * exactly once on resume. */
static BOOLEAN pogo_power_gate_step(POGO_EXT *ext, BOOLEAN low_power,
                                    BOOLEAN *low_power_state) {
    if (!ext || !low_power_state) return FALSE;
    if (low_power) {
        if (!*low_power_state) pogo_release_all(ext);
        *low_power_state = TRUE;
        return FALSE;
    }
    if (*low_power_state) {
        *low_power_state = FALSE;
        pogo_resume_reset(ext);
        return TRUE;
    }
    return FALSE;
}

/* Clean keyboard detach: drop stale queued reports, lift all held keys /
 * consumer usage / touchpad fingers, then publish Slate Mode disconnected. */
static void pogo_detach_cleanup(POGO_EXT *ext) {
    pogo_flush_queue(ext);
    pogo_release_all(ext);
    ext->attached = FALSE;
    ext->cover_asleep = FALSE;
    if (ext->slate_mode) {
        pogo_state_set_attached(ext, FALSE);
    } else {
        pogo_emit_slate_report(ext, FALSE);
    }
}

/* Debounced Hall GPIO 66 state machine with 150 ms anti-bounce edge guard.
 * raw: 0 = cover closed, 1 = open. */
static BOOLEAN pogo_hall_apply(POGO_EXT *ext, uint32_t raw, uint64_t now_ms, BOOLEAN resumed) {
    if (!ext) return FALSE;
    if (raw == ext->hall_stable) {
        ext->hall_debounce = 0U;
        return FALSE;
    }
    uint32_t need;
    if (resumed) {
        need = 1U;
    } else if (raw == 0U) {
        uint64_t quiet = (now_ms >= ext->last_input_ms) ? (now_ms - ext->last_input_ms) : 0xFFFFFFFFULL;
        need = (quiet < 1500ULL) ? 20U : 10U;
    } else {
        need = 3U;
    }
    if (++ext->hall_debounce < need) return FALSE;

    BOOLEAN closed = (raw == 0U) ? TRUE : FALSE;
    if (closed == ext->hall_closed) {
        ext->hall_debounce = 0U;
        ext->hall_stable = raw;
        return FALSE;
    }
    if (pogo_hall_edge_blocked(now_ms, ext->hall_last_edge_ms)) {
        /* Micro-bounce inside guard window: keep edge pending, retry later. */
        return FALSE;
    }
    ext->hall_debounce = 0U;
    ext->hall_stable = raw;
    ext->hall_last_edge_ms = now_ms;
    ext->hall_closed = closed;
    pogo_state_set_hall(ext, closed);
    log_kv(closed ? "CaihongPogo: Hall COVER CLOSED -> Sleep"
                  : "CaihongPogo: Hall COVER OPEN -> Wake",
           raw, ext->attached ? 1U : 0U, 0U, 0U);
    if (closed) pogo_release_all(ext);
    if (!closed && pogo_is_low_power(ext)) {
        pogo_wake_pulse(ext);
    } else {
        pogo_sysctrl_pulse(ext, closed ? 0x01U : 0x02U);
    }
    return TRUE;
}

static void pogo_observe_sync(POGO_EXT *ext, const uint8_t *data, uint32_t size) {
    if (!ext || !data || size == 0U) return;
    if (!ext->sync2f_raw_logged) {
        ext->sync2f_raw_logged = TRUE;
        uint32_t n = (size > POGO_SYNC_RAW_MAX) ? POGO_SYNC_RAW_MAX : size;
        char hex[POGO_SYNC_RAW_MAX * 2U + 1U];
        pogo_hex_bytes(hex, data, n);
        char line[96];
        size_t pos = 0;
        ws_append_str(line, sizeof(line), &pos, "CaihongPogo: sync2F raw=");
        ws_append_str(line, sizeof(line), &pos, hex);
        ws_append_str(line, sizeof(line), &pos, "\r\n");
        ws_log_write(POGO_LOG_PATH, line);
        pogo_state_set_sync_hex(ext, hex);
    }

    /* Oplus Tinno 0x2F sync carries the keyboard BLE MAC little-endian:
     *   pay[0]==5 && len>=10: MAC = reverse(pay[4..9])
     *   pay[0]==1 && len>=9 : MAC = reverse(pay[3..8]) */
    uint8_t mac[6];
    BOOLEAN have_mac = FALSE;
    if (data[0] == 5U && size >= 10U) {
        for (unsigned i = 0; i < 6U; i++) mac[i] = data[9U - i];
        have_mac = pogo_mac_valid(mac);
    } else if (data[0] == 1U && size >= 9U) {
        for (unsigned i = 0; i < 6U; i++) mac[i] = data[8U - i];
        have_mac = pogo_mac_valid(mac);
    }
    if (have_mac) {
        BOOLEAN changed = !ext->kbd_mac_valid;
        for (unsigned i = 0; i < 6U; i++) {
            if (ext->kbd_mac[i] != mac[i]) changed = TRUE;
            ext->kbd_mac[i] = mac[i];
        }
        if (changed) {
            ext->kbd_mac_valid = TRUE;
            char macs[18];
            pogo_format_mac(macs, mac);
            char line[64];
            size_t pos = 0;
            ws_append_str(line, sizeof(line), &pos, "CaihongPogo: KeyboardMac=");
            ws_append_str(line, sizeof(line), &pos, macs);
            ws_append_str(line, sizeof(line), &pos, "\r\n");
            ws_log_write(POGO_LOG_PATH, line);
            pogo_state_set_keyboard_mac(ext, macs);
        }
    }

    if (size < 2U || data[1] != 2U || (data[0] != 1U && data[0] != 5U)) return;
    if (data[0] == 5U && size >= 3U) {
        ext->indicator_state = (int)data[2];
    }
    uint32_t idx = (data[0] == 5U) ? 10U : 9U;
    if (size > idx && data[idx] <= 1U) {
        ext->touchpad_disabled = (int)data[idx];
    }
}

/* ============================================================================
 * SE7 UART RX IRQ + Power Setting Callbacks
 * ============================================================================ */
static VOID PogoIrqDpc(PKDPC Dpc, PVOID Ctx, PVOID A1, PVOID A2) {
    (void)Dpc; (void)A1; (void)A2;
    POGO_EXT *ext = (POGO_EXT *)Ctx;
    if (ext && __atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) == 0) {
        KeSetEvent(&ext->wake_ev, IO_NO_INCREMENT, FALSE);
    }
}

static BOOLEAN PogoIsr(PKINTERRUPT Interrupt, PVOID ServiceContext) {
    (void)Interrupt;
    PDEVICE_OBJECT dev = (PDEVICE_OBJECT)ServiceContext;
    POGO_EXT *ext = get_ext(dev);
    if (!ext || !ext->se || __atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) != 0) return FALSE;
    uint32_t s_en = mmio_read32(ext->se, SE_GENI_S_IRQ_EN);
    uint32_t s_st = s_en ? (mmio_read32(ext->se, SE_GENI_S_IRQ_STATUS) & s_en) : 0U;
    if (s_st == 0U) return FALSE;
    mmio_write32(ext->se, SE_GENI_S_IRQ_EN, 0U);
    mmio_write32(ext->se, SE_GENI_S_IRQ_CLEAR, s_st);
    __atomic_fetch_add(&ext->irq_count, 1U, __ATOMIC_RELEASE);
    KeInsertQueueDpc(&ext->irq_dpc, NULL, NULL);
    return TRUE;
}

static void pogo_rx_irq_arm(POGO_EXT *ext) {
    if (!ext->se || __atomic_load_n(&ext->irq_connected, __ATOMIC_ACQUIRE) == 0) return;
    mmio_write32(ext->se, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFU);
    mmio_write32(ext->se, SE_GENI_S_IRQ_EN, POGO_SE_S_IRQ_MASK);
    mmio_write32(ext->se, SE_IRQ_EN, POGO_SE_IRQ_EN_S);
    (void)mmio_read32(ext->se, SE_IRQ_EN);
}

static NTSTATUS PogoDispCb(const void *SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    POGO_EXT *ext = (POGO_EXT *)Context;
    if (!ext || !Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    LONG off = (*(const ULONG *)Value == 0U) ? 1L : 0L;
    if (__atomic_exchange_n(&ext->display_off, off, __ATOMIC_ACQ_REL) != off) {
        KeSetEvent(&ext->wake_ev, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS PogoLpeCb(const void *SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    POGO_EXT *ext = (POGO_EXT *)Context;
    if (!ext || !Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    LONG lpe = (*(const ULONG *)Value != 0U) ? 1L : 0L;
    if (__atomic_exchange_n(&ext->low_power_epoch, lpe, __ATOMIC_ACQ_REL) != lpe) {
        KeSetEvent(&ext->wake_ev, IO_NO_INCREMENT, FALSE);
    }
    return STATUS_SUCCESS;
}

static BOOLEAN pogo_wait_events(POGO_EXT *ext, PLARGE_INTEGER timeout) {
    PVOID objs[2] = { &ext->stop_ev, &ext->wake_ev };
    (void)KeWaitForMultipleObjects(2U, objs, 1U /*WaitAny*/, Executive, KernelMode,
                                   FALSE, timeout, NULL);
    return __atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) == 0;
}

/* ============================================================================
 * Worker Thread
 * ============================================================================ */
static void pogo_mark_attached(POGO_EXT *ext) {
    ext->attached = TRUE;
    ext->cover_asleep = FALSE;
    ext->indicator_state = -1;
    ext->touchpad_disabled = 0;
    ext->active_hotkey = 0U;
    pogo_typing_guard_reset(ext);
    ext->sync2f_raw_logged = FALSE;
    ext->host_mac_valid = FALSE;
    ext->host_mac_pushed = FALSE;
    ext->host_mac_attempts = 0U;
    ext->host_mac_next_ms = 0ULL;
    ext->host_mac_poll_ms = 0ULL;
    pogo_state_set_host_synced(ext, 0U);
    if (!ext->slate_mode) pogo_state_set_attached(ext, TRUE);
}

static VOID NTAPI PogoWorker(PVOID Ctx) {
    POGO_EXT *ext = (POGO_EXT *)Ctx;
    if (!pogo_init_hw(ext)) {
        ws_log_write(POGO_LOG_PATH, "CaihongPogo: HW init failed, exiting worker\r\n");
        PsTerminateSystemThread(STATUS_SUCCESS);
        return;
    }
    pogo_rx_irq_arm(ext);

    uint32_t low_cnt = 0;
    uint32_t wake_attempts = 0;
    uint64_t last_frame_ms = pogo_now_ms();
    uint64_t last_tx_ms = 0;
    uint64_t last_stat_ms = last_frame_ms;
    uint64_t next_hall_ms = last_frame_ms + 50ULL;
    BOOLEAN low_power_state = pogo_is_low_power(ext);

    /* Snapshot boot Hall GPIO 66 state (1=open, 0=closed); never force-sleep at boot */
    ext->hall_stable = mmio_read32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_HALL_COVER)) & 1U;
    ext->hall_closed = FALSE;
    ext->hall_debounce = 0;
    ext->hall_last_edge_ms = 0ULL;
    ext->last_input_ms = last_frame_ms;
    log_kv("CaihongPogo: Hall GPIO 66 init", ext->hall_stable,
           mmio_read32(ext->tlmm, TLMM_GPIO_CFG(GPIO_HALL_COVER)), 0, 0);

    /* Snapshot boot Pogo detect GPIO 137 (active LOW: 0=attached, 1=detached)
     * and publish Convertible Slate Mode HID report + State telemetry. */
    ext->detect_stable = mmio_read32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_DETECT)) & 1U;
    ext->detect_debounce = 0;
    pogo_slate_boot_snapshot(ext, (ext->detect_stable == 0U) ? TRUE : FALSE);

    while (__atomic_load_n(&ext->stopping, __ATOMIC_ACQUIRE) == 0) {
        uint64_t now = pogo_now_ms();
        /* BLE PTP bridge drains every iteration, even while detached/low-power */
        pogo_drain_ble_ptp(ext);
        BOOLEAN low_power = pogo_is_low_power(ext);
        BOOLEAN resumed = pogo_power_gate_step(ext, low_power, &low_power_state);
        if (resumed) {
            last_frame_ms = now;
            last_stat_ms = now;
            next_hall_ms = now;
            low_cnt = 0;
        }
        int cover_act = pogo_cover_sleep_action(ext->attached, ext->powered, low_power, ext->cover_asleep);
        if (cover_act == 1 && (now - last_tx_ms) >= 25ULL) {
            pogo_sleep_cover(ext);
            ext->cover_asleep = TRUE;
            last_tx_ms = now;
            ws_log_write(POGO_LOG_PATH, "CaihongPogo: cover SLEEP TX\r\n");
        } else if (cover_act == 2 && (now - last_tx_ms) >= 25ULL) {
            pogo_wake_cover(ext);
            ext->cover_asleep = FALSE;
            wake_attempts = 0U;
            last_tx_ms = now;
            last_frame_ms = now;
            ws_log_write(POGO_LOG_PATH, "CaihongPogo: cover WAKE TX\r\n");
        }

        /* Hall: only sampled while display is ON (single immediate sample on resume);
         * in standby/display-off the worker stays in a 0 Hz event wait. */
        if (!low_power && (resumed || now >= next_hall_ms)) {
            next_hall_ms = now + 50ULL;
            uint32_t raw = mmio_read32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_HALL_COVER)) & 1U;
            (void)pogo_hall_apply(ext, raw, now, resumed);
        }

        uint32_t detect = 0;
        if (!low_power) {
            detect = mmio_read32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_DETECT)) & 1U;
            /* GPIO 137 floats/toggles on OPD2404 once the 5V Pogo rail is active,
             * so only drive SlateMode from raw GPIO 137 while rail is OFF (unattached).
             * While powered/attached, Tinno UART attach (pogo_mark_attached) and the
             * 3s disconnect watchdog own SlateMode -> zero false Tablet/Desktop flicker! */
            if (resumed) {
                ext->detect_debounce = 0;
                ext->detect_stable = detect;
                BOOLEAN att = (ext->attached || ext->powered || detect == 0U) ? TRUE : FALSE;
                if (att != ext->slate_mode) {
                    pogo_state_set_attached(ext, att);
                } else {
                    pogo_emit_slate_report(ext, ext->slate_mode);
                    pogo_state_schedule(ext);
                }
                log_kv("CaihongPogo: Slate resume snapshot", detect, ext->slate_mode ? 1U : 0U,
                       ext->attached ? 1U : 0U, 0U);
            } else if (!ext->powered && !ext->attached) {
                if (detect == ext->detect_stable) {
                    ext->detect_debounce = 0;
                } else if (++ext->detect_debounce >= POGO_DETECT_DEBOUNCE) {
                    ext->detect_debounce = 0;
                    ext->detect_stable = detect;
                    BOOLEAN att = (detect == 0U) ? TRUE : FALSE;
                    if (att != ext->slate_mode) pogo_state_set_attached(ext, att);
                }
            }
            if (!ext->powered) {
                low_cnt = detect ? 0U : (low_cnt + 1U);
                if (low_cnt >= 3U) {
                    mmio_write32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_RAIL), 2U);
                    ext->powered = TRUE;
                    last_frame_ms = now;
                    wake_attempts = 0;
                    ws_log_write(POGO_LOG_PATH, "CaihongPogo: cover detected -> power rail ON\r\n");
                }
            }
        }

        if (ext->powered) {
            /* Drain UART RX FIFO (event-driven; a key frame may wake the worker while
             * display is off through the SE7 RX IRQ path) */
            BOOLEAN fifo_err = FALSE;
            for (uint32_t pass = 0; pass < 8U; pass++) {
                uint32_t fifo = mmio_read32(ext->se, SE_GENI_RX_FIFO_STATUS);
                uint32_t words = fifo & 0x01FFFFFFU;
                if (words > 256U) { fifo_err = TRUE; break; }
                if (words == 0U) break;

                now = pogo_now_ms();
                for (uint32_t i = 0; i < words; i++) {
                    uint32_t word = mmio_read32(ext->se, SE_GENI_RX_FIFOn);
                    uint32_t bytes = 4U;
                    uint32_t tail = (fifo >> 28) & 7U;
                    if (i + 1U == words && (fifo >> 31) && tail && tail < 4U) bytes = tail;

                    for (uint32_t j = 0; j < bytes; j++, word >>= 8) {
                        ext->bytes_rx++;
                        if (!pogo_rx_feed(ext, (uint8_t)(word & 0xFFU))) continue;
                        last_frame_ms = now;
                        ext->frames_ok++;

                        uint8_t cmd = ext->rx.frame[3];
                        uint8_t len = ext->rx.frame[4];
                        const uint8_t *pay = ext->rx.frame + 5;

                        if (cmd == 0x2FU && len >= 4U) {
                            ext->syncs++;
                            if (!ext->attached) {
                                pogo_mark_attached(ext);
                                wake_attempts = 0;
                                log_kv("CaihongPogo: cover ATTACHED", pay[0], pay[1], len, ext->syncs);
                            }
                            pogo_observe_sync(ext, pay, len);
                            /* Tinno 05/02 ends outstanding finger slots; 01/02 ends all */
                            if (ext->pad_count && pay[0] == 5U && pay[1] == 2U)
                                pogo_pad_lift_all(ext, ext->pad_buttons);
                            if ((ext->pad_count || ext->pad_buttons) && pay[0] == 1U && pay[1] == 2U)
                                pogo_pad_lift_all(ext, 0);
                            if ((pay[0] == 5U || pay[0] == 1U) && pay[1] == 2U)
                                ext->pad_suppressed = 0;

                            if (!low_power && !ext->cover_asleep && wake_attempts < 3U && (now - last_tx_ms) >= 250ULL) {
                                pogo_wake_cover(ext);
                                last_tx_ms = now;
                                wake_attempts++;
                            }
                        } else if (cmd == 0x3BU && len >= 2U) {
                            uint8_t sub = pay[0];
                            if (len == 4U && pay[0] == 2U && pay[1] == 2U && pay[2] == 0U && pay[3] == 1U) {
                                ext->awake_acks++;
                                wake_attempts = 3U;
                                if (ext->awake_acks == 1U)
                                    ws_log_write(POGO_LOG_PATH, "CaihongPogo: cover AWAKE ACK\r\n");
                            } else if (sub == 0x0DU) {
                                uint32_t n = (len > POGO_SYNC_RAW_MAX) ? POGO_SYNC_RAW_MAX : len;
                                char hex[POGO_SYNC_RAW_MAX * 2U + 1U];
                                pogo_hex_bytes(hex, pay, n);
                                char line[96];
                                size_t pos = 0;
                                ws_append_str(line, sizeof(line), &pos, "CaihongPogo: 3B0D resp len=");
                                ws_append_u64(line, sizeof(line), &pos, len, 0);
                                ws_append_str(line, sizeof(line), &pos, " raw=");
                                ws_append_str(line, sizeof(line), &pos, hex);
                                ws_append_str(line, sizeof(line), &pos, "\r\n");
                                ws_log_write(POGO_LOG_PATH, line);
                                ext->host_mac_pushed = TRUE;
                                ext->host_mac_attempts = 2U;
                                pogo_state_set_host_synced(ext, 1U);
                            } else if (sub == 0x0EU && len >= 4U) {
                                pogo_note_battery(ext, pay[2]);
                            } else if (sub == 0x08U && len >= 4U && pay[2] <= 100U) {
                                pogo_note_battery(ext, pay[2]);
                            }
                        } else if (!ext->hall_closed && cmd == 0x01U && len == 8U) {
                            if (!ext->attached) {
                                pogo_mark_attached(ext);
                                wake_attempts = 0;
                                log_kv("CaihongPogo: cover ATTACHED (kbd)", cmd, len, ext->syncs, 0);
                            }
                            ext->last_input_ms = now;
                            pogo_handle_kbd_report(ext, pay, now);
                        } else if (!ext->hall_closed && cmd == 0x02U && len >= 2U) {
                            if (!ext->attached) {
                                pogo_mark_attached(ext);
                                wake_attempts = 0;
                                log_kv("CaihongPogo: cover ATTACHED (media)", cmd, len, ext->syncs, 0);
                            }
                            ext->last_input_ms = now;
                            uint16_t raw = (uint16_t)((uint16_t)pay[0] | ((uint16_t)pay[1] << 8));
                            BOOLEAN want_esc = (raw == 0x0224U) ? TRUE : FALSE;
                            if (want_esc != ext->back_as_esc) {
                                ext->back_as_esc = want_esc;
                                pogo_submit_merged_keys(ext);
                            }
                            uint8_t chk_mods = 0U, chk_key = 0U;
                            uint16_t chk = pogo_consumer_hotkey_chord(raw, &chk_mods, &chk_key);
                            if (chk != 0U) {
                                if (chk != ext->active_hotkey) {
                                    ext->active_hotkey = chk;
                                    if (pogo_is_low_power(ext)) pogo_wake_pulse(ext);
                                    pogo_emit_hotkey_chord(ext, chk_mods, chk_key);
                                }
                            } else if (ext->active_hotkey > 0xFFU) {
                                ext->active_hotkey = 0U;
                            }
                            uint16_t hid_u = pogo_map_consumer(raw);
                            if (hid_u && pogo_is_low_power(ext)) pogo_wake_pulse(ext);
                            if (hid_u != ext->active_consumer) {
                                ext->active_consumer = hid_u;
                                /* v1.2.6.0+: emit standard HID Consumer 0x006F/0x0070 only so Windows 11
                                 * drives the native brightness OSD + Adreno750 CIE L* curve directly
                                 * without QcomPower double-writing a desynced level over WMI. */
                                pogo_submit_consumer(ext, hid_u);
                            }
                        } else if (!ext->hall_closed && cmd == 0x03U) {
                            if (!ext->attached) {
                                pogo_mark_attached(ext);
                                wake_attempts = 0;
                                log_kv("CaihongPogo: cover ATTACHED (pad)", cmd, len, ext->syncs, 0);
                            }
                            ext->last_input_ms = now;
                            if (len >= 2U && pay[len - 2U] > 0U && pay[len - 2U] <= PTP_MAX_CONTACTS &&
                                pogo_is_low_power(ext)) pogo_wake_pulse(ext);
                            pogo_pad_update(ext, pay, len);
                        }
                    }
                }
                mmio_write32(ext->se, SE_GENI_S_IRQ_CLEAR, 0xFFFFFFFFU);
            }

            if (fifo_err) {
                ws_log_write(POGO_LOG_PATH, "CaihongPogo: FIFO error, restarting SE7\r\n");
                pogo_init_hw(ext);
            }
            pogo_rx_irq_arm(ext);

            /* Service pending Caps Lock LED command from Windows */
            if (ext->attached && ext->indicator_state >= 0 &&
                __atomic_exchange_n(&ext->led_pending, 0, __ATOMIC_ACQ_REL) != 0 &&
                (now - last_tx_ms) >= 30ULL) {
                uint8_t caps = __atomic_load_n(&ext->led_caps_want, __ATOMIC_ACQUIRE) ? 1U : 0U;
                uint8_t cmd[8] = {
                    0x20U, 6U, 0x0DU, 4U, caps, 0U,
                    (uint8_t)((ext->indicator_state >> 2) & 1U),
                    (uint8_t)((ext->indicator_state >> 3) & 1U)
                };
                (void)pogo_uart_write(ext, cmd, sizeof(cmd));
                last_tx_ms = now;
            }

            /* Push Windows host BT MAC to keyboard once per attach (or when changed) */
            if (!low_power && ext->attached) pogo_sync_host_bt_mac(ext);

            /* Disconnect watchdog only while display is ON (no frames in standby is normal) */
            if (!low_power && (now - last_frame_ms) >= 3000ULL) {
                if (ext->attached) {
                    log_kv("CaihongPogo: cover DETACHED (timeout)", ext->frames_ok, ext->kbd_reports, ext->pad_reports, detect);
                    pogo_detach_cleanup(ext);
                } else if (ext->slate_mode) {
                    pogo_state_set_attached(ext, FALSE);
                }
                mmio_write32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_RAIL), 0U);
                ext->powered = FALSE;
                low_cnt = 0;
                wake_attempts = 0;
                ext->rx.preamble = 0;
                ext->rx.used = 0;
                continue;
            }

            /* Log one summary snapshot 10s after attach (avoid periodic log growth) */
            if (!low_power && ext->attached && last_stat_ms != 0ULL && (now - last_stat_ms) >= 10000ULL) {
                last_stat_ms = 0ULL;
                log_kv("CaihongPogo: ready", ext->frames_ok, ext->kbd_reports, ext->pad_reports,
                       ((uint32_t)ext->ptp_input_mode << 16) | ext->batt_level);
            }
        }

        if (low_power) {
            /* Display off / LPE: true 0 Hz wait (no 2ms/10ms/50ms polling).
             * Woken by stop, display/LPE callback, LED IOCTL, BLE PTP IOCTL, or SE7 UART RX IRQ. */
            if (!pogo_wait_events(ext, NULL)) break;
        } else {
            LARGE_INTEGER iv;
            LONG ms = 20;
            if (!ext->powered) ms = 50;
            else if (!ext->attached) ms = 100;
            iv.QuadPart = -10000LL * ms;
            /* Wait on stop_ev + wake_ev (WaitAny): detached/BLE touchpad frames
             * wake the worker immediately via wake_ev regardless of timeout. */
            if (!pogo_wait_events(ext, &iv)) break;
        }
    }

    pogo_release_all(ext);
    mmio_write32(ext->tlmm, TLMM_GPIO_IN_OUT(GPIO_POGO_RAIL), 0U);
    pogo_stop_se(ext->se);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ============================================================================
 * WDM / HIDClass Dispatch
 * ============================================================================ */
static NTSTATUS PogoStart(PDEVICE_OBJECT Dev, POGO_EXT *ext) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    ws_log_write(POGO_LOG_PATH, "CaihongPogo v1.2.8.0 (OPD2404 OnePlus Keyboard + PTP + Native OSD Backlight + Voice/Screenshot/Lock Hotkeys + Cover Sleep/Wake + Hall Cover + Slate Mode + State Telemetry + UART MAC Sync + BLE PTP Bridge + Typing Palm Guard + Hall Anti-Bounce + D3 Lift-All): Start\r\n");

    KeInitializeSpinLock(&ext->q_lock);
    KeInitializeSpinLock(&ext->state_lock);
    KeInitializeSpinLock(&ext->ble_ptp_lock);
    ext->ble_ptp_head = 0U;
    ext->ble_ptp_tail = 0U;
    ext->ble_ptp_count = 0U;
    ext->ble_ptp_logged = FALSE;
    ext->state.PogoAttached = 0U;
    ext->state.HallClosed = 0U;
    ext->state.SlateMode = 0U;
    ext->state.AttachSeq = 0U;
    ext->state.KeyboardBattery = POGO_BATT_UNKNOWN;
    ext->state.HostMacSynced = 0U;
    for (size_t i = 0; i < POGO_SYNC_RAW_MAX * 2U + 1U; i++) ext->state.SyncFrameHex[i] = 0;
    for (size_t i = 0; i < 18U; i++) ext->state.KeyboardMac[i] = 0;
    __atomic_store_n(&ext->state_pending, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->state_work_queued, 0, __ATOMIC_RELEASE);
    ext->state_log_valid = FALSE;
    ext->state_log_attached = 0U;
    ext->slate_mode = FALSE;
    ext->detect_stable = 1U;
    ext->detect_debounce = 0U;
    ext->device_obj = Dev;
    KeInitializeEvent(&ext->stop_ev, NotificationEvent, FALSE);
    KeInitializeEvent(&ext->wake_ev, SynchronizationEvent, FALSE);
    KeInitializeDpc(&ext->irq_dpc, PogoIrqDpc, ext);
    __atomic_store_n(&ext->stopping, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->display_off, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->low_power_epoch, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->irq_connected, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->irq_count, 0, __ATOMIC_RELEASE);
    ext->disp_reg = NULL;
    ext->lpe_reg = NULL;
    ext->irq_obj = NULL;
    ext->bl_cb = NULL;
    ext->hall_cb = NULL;
    ext->sync2f_raw_logged = FALSE;
    ext->kbd_mac_valid = FALSE;
    ext->host_mac_valid = FALSE;
    ext->host_mac_pushed = FALSE;
    ext->host_mac_attempts = 0U;
    ext->host_mac_next_ms = 0ULL;
    ext->host_mac_poll_ms = 0ULL;
    ext->last_wake_pulse_ms = 0ULL;
    ext->hall_last_edge_ms = 0ULL;
    pogo_typing_guard_reset(ext);

    ext->gcc_vote = kmap(PA_GCC_VOTE, 0x1000U);
    ext->gcc_clk  = kmap(PA_GCC_QUP1_S7, 0x1000U);
    ext->gcc_wrap = kmap(PA_GCC_QUP1_WRAP, 0x1000U);
    ext->se       = kmap(PA_QUP1_SE7, 0x4000U);
    ext->tlmm     = kmap(PA_TLMM, SZ_TLMM);
    if (!ext->gcc_vote || !ext->gcc_clk || !ext->gcc_wrap || !ext->se || !ext->tlmm) {
        ws_log_write(POGO_LOG_PATH, "CaihongPogo: MmMapIoSpace failed\r\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    __atomic_store_n(&ext->ptp_input_mode, PTP_MODE_MOUSE, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->ptp_selective, 0x03U, __ATOMIC_RELEASE);
    ext->indicator_state = -1;

    {
        UNICODE_STRING uBl;
        OBJECT_ATTRIBUTES oa;
        RtlInitUnicodeString(&uBl, CAIHONG_BL_CB_NAME);
        for (size_t i = 0; i < sizeof(oa); i++) ((uint8_t *)&oa)[i] = 0;
        oa.Length = sizeof(oa);
        oa.ObjectName = &uBl;
        oa.Attributes = 0x00000050U; /* OBJ_CASE_INSENSITIVE | OBJ_PERMANENT */
        (void)ExCreateCallback(&ext->bl_cb, &oa, TRUE, TRUE);
    }

    {
        UNICODE_STRING uHall;
        OBJECT_ATTRIBUTES oa;
        RtlInitUnicodeString(&uHall, POGO_HALL_CB_NAME);
        for (size_t i = 0; i < sizeof(oa); i++) ((uint8_t *)&oa)[i] = 0;
        oa.Length = sizeof(oa);
        oa.ObjectName = &uHall;
        oa.Attributes = 0x00000050U; /* OBJ_CASE_INSENSITIVE | OBJ_PERMANENT */
        NTSTATUS hcst = ExCreateCallback(&ext->hall_cb, &oa, TRUE, TRUE);
        log_kv("CaihongPogo: hall cb", (uint32_t)hcst, ext->hall_cb ? 1U : 0U, 0, 0);
    }

    /* SE7 UART RX interrupt: POGO ACPI _CRS owns Exclusive GSIV 0x263; keeps key input
     * event-driven and allows key/wake-pulse detection while display is off. */
    IO_CONNECT_INTERRUPT_PARAMETERS ip;
    for (size_t i = 0; i < sizeof(ip); i++) ((uint8_t *)&ip)[i] = 0;
    ip.Version = CONNECT_LINE_BASED;
    ip.LineBased.PhysicalDeviceObject = h->PhysicalDeviceObject;
    ip.LineBased.InterruptObject = &ext->irq_obj;
    ip.LineBased.ServiceRoutine = PogoIsr;
    ip.LineBased.ServiceContext = Dev;
    NTSTATUS irqst = IoConnectInterruptEx(&ip);
    __atomic_store_n(&ext->irq_connected, NT_SUCCESS(irqst) ? 1L : 0L, __ATOMIC_RELEASE);
    log_kv("CaihongPogo: SE7 IRQ connect", (uint32_t)irqst, 0, 0, 0);

    NTSTATUS cbd = PoRegisterPowerSettingCallback(Dev, kPogoGuidConsoleDisplayState, PogoDispCb, ext, &ext->disp_reg);
    NTSTATUS cbl = PoRegisterPowerSettingCallback(Dev, kPogoGuidLowPowerEpoch, PogoLpeCb, ext, &ext->lpe_reg);
    log_kv("CaihongPogo: power callbacks", (uint32_t)cbd, (uint32_t)cbl, 0, 0);

    hid_enable_read(&ext->read);

    ext->device_obj = Dev;
    if (!ext->state_work) ext->state_work = IoAllocateWorkItem(Dev);
    if (!ext->state_work)
        ws_log_write(POGO_LOG_PATH, "CaihongPogo: IoAllocateWorkItem failed\r\n");

    HANDLE th = NULL;
    NTSTATUS st = PsCreateSystemThread(&th, 0x001FFFFFUL, NULL, NULL, NULL, PogoWorker, ext);
    if (!NT_SUCCESS(st)) return st;
    st = ObReferenceObjectByHandle(th, 0x001FFFFFUL, NULL, KernelMode, &ext->worker_thread, NULL);
    ZwClose(th);
    return st;
}

static VOID PogoStop(POGO_EXT *ext) {
    if (ext->disp_reg) { PoUnregisterPowerSettingCallback(ext->disp_reg); ext->disp_reg = NULL; }
    if (ext->lpe_reg)  { PoUnregisterPowerSettingCallback(ext->lpe_reg);  ext->lpe_reg = NULL; }
    __atomic_store_n(&ext->stopping, 1, __ATOMIC_RELEASE);
    KeSetEvent(&ext->stop_ev, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&ext->wake_ev, IO_NO_INCREMENT, FALSE);
    if (ext->worker_thread) {
        (void)KeWaitForSingleObject(ext->worker_thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(ext->worker_thread);
        ext->worker_thread = NULL;
    }
    if (ext->state_work) {
        /* Flush final State snapshot, then wait until the PASSIVE workitem is idle. */
        pogo_state_schedule(ext);
        for (unsigned i = 0; i < 2000U; i++) {
            if (__atomic_load_n(&ext->state_work_queued, __ATOMIC_ACQUIRE) == 0) break;
            ws_sleep_ms(1U);
        }
        if (__atomic_load_n(&ext->state_work_queued, __ATOMIC_ACQUIRE) == 0)
            IoFreeWorkItem(ext->state_work);
        ext->state_work = NULL;
    }
    ext->device_obj = NULL;
    if (ext->irq_obj) {
        IO_DISCONNECT_INTERRUPT_PARAMETERS d = { CONNECT_LINE_BASED, { ext->irq_obj } };
        IoDisconnectInterruptEx(&d);
        ext->irq_obj = NULL;
    }
    __atomic_store_n(&ext->irq_connected, 0, __ATOMIC_RELEASE);
    KeRemoveQueueDpc(&ext->irq_dpc);
    KeFlushQueuedDpcs();
    hid_stop_reads(&ext->read, STATUS_CANCELLED);
    if (ext->bl_cb)    { ObDereferenceObject(ext->bl_cb); ext->bl_cb = NULL; }
    if (ext->hall_cb)  { ObDereferenceObject(ext->hall_cb); ext->hall_cb = NULL; }
    if (ext->se)       { MmUnmapIoSpace((PVOID)ext->se, 0x4000U); ext->se = NULL; }
    if (ext->tlmm)     { MmUnmapIoSpace((PVOID)ext->tlmm, SZ_TLMM); ext->tlmm = NULL; }
    if (ext->gcc_wrap) { MmUnmapIoSpace((PVOID)ext->gcc_wrap, 0x1000U); ext->gcc_wrap = NULL; }
    if (ext->gcc_clk)  { MmUnmapIoSpace((PVOID)ext->gcc_clk, 0x1000U); ext->gcc_clk = NULL; }
    if (ext->gcc_vote) { MmUnmapIoSpace((PVOID)ext->gcc_vote, 0x1000U); ext->gcc_vote = NULL; }
}

static NTSTATUS PogoInternalIoctl(PDEVICE_OBJECT Dev, PIRP Irp) {
    POGO_EXT *ext = get_ext(Dev);
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sl->Parameters.DeviceIoControl.IoControlCode;
    ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = Irp->UserBuffer;
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (out_len < sizeof(g_PogoHidDesc) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else { *(HID_DESCRIPTOR *)buf = g_PogoHidDesc; info = sizeof(g_PogoHidDesc); }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (out_len < sizeof(g_PogoReportDesc) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else {
            for (size_t i = 0; i < sizeof(g_PogoReportDesc); i++)
                ((uint8_t *)buf)[i] = g_PogoReportDesc[i];
            info = sizeof(g_PogoReportDesc);
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (out_len < sizeof(HID_DEVICE_ATTRIBUTES) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else {
            HID_DEVICE_ATTRIBUTES *a = (HID_DEVICE_ATTRIBUTES *)buf;
            for (size_t i = 0; i < sizeof(*a); i++) ((uint8_t *)a)[i] = 0;
            a->Size = sizeof(*a);
            a->VendorID = POGO_VID;
            a->ProductID = POGO_PID;
            a->VersionNumber = 0x0100;
            info = sizeof(*a);
        }
        break;

    case IOCTL_HID_GET_FEATURE: {
        HID_XFER_PACKET *p = (HID_XFER_PACKET *)buf;
        if (!p || !p->reportBuffer || p->reportBufferLen < 2U) { st = STATUS_INVALID_PARAMETER; break; }
        if (p->reportId == RID_PTP_CAPS) {
            p->reportBuffer[0] = RID_PTP_CAPS;
            p->reportBuffer[1] = (uint8_t)(PTP_MAX_CONTACTS & 0x0FU); /* 5 contacts, ButtonType=0 ClickPad */
            info = 2;
        } else if (p->reportId == RID_PTP_SEL) {
            p->reportBuffer[0] = RID_PTP_SEL;
            p->reportBuffer[1] = __atomic_load_n(&ext->ptp_selective, __ATOMIC_ACQUIRE);
            info = 2;
        } else if (p->reportId == RID_PTP_MODE) {
            p->reportBuffer[0] = RID_PTP_MODE;
            p->reportBuffer[1] = __atomic_load_n(&ext->ptp_input_mode, __ATOMIC_ACQUIRE);
            info = 2;
        } else if (p->reportId == RID_PTP_THQA) {
            if (p->reportBufferLen < 257U) { st = STATUS_BUFFER_TOO_SMALL; break; }
            p->reportBuffer[0] = RID_PTP_THQA;
            for (uint32_t i = 0; i < 256U; i++) p->reportBuffer[1U + i] = g_PogoThqaBlob[i];
            info = 257;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
        break;
    }

    case IOCTL_HID_SET_FEATURE: {
        HID_XFER_PACKET *p = (HID_XFER_PACKET *)buf;
        if (!p || !p->reportBuffer || p->reportBufferLen < 2U) { st = STATUS_INVALID_PARAMETER; break; }
        if (p->reportId == RID_PTP_MODE) {
            uint8_t mode = p->reportBuffer[1];
            __atomic_store_n(&ext->ptp_input_mode, mode, __ATOMIC_RELEASE);
            log_kv("CaihongPogo: SET PTP InputMode", mode, 0, 0, 0);
            info = 2;
        } else if (p->reportId == RID_PTP_SEL) {
            uint8_t sel = p->reportBuffer[1] & 0x03U;
            __atomic_store_n(&ext->ptp_selective, sel, __ATOMIC_RELEASE);
            info = 2;
        } else {
            info = p->reportBufferLen;
        }
        break;
    }

    case IOCTL_HID_WRITE_REPORT:
    case IOCTL_HID_SET_OUTPUT_REPORT: {
        HID_XFER_PACKET *p = (HID_XFER_PACKET *)buf;
        if (!p) { st = STATUS_INVALID_PARAMETER; break; }
        if (p->reportId == RID_BLE_PTP_INJECT) {
            if (!p->reportBuffer || p->reportBufferLen < sizeof(POGO_BLE_PTP_INJECT)) {
                st = STATUS_INVALID_PARAMETER;
                break;
            }
            POGO_BLE_PTP_INJECT pkt;
            const uint8_t *src = (const uint8_t *)p->reportBuffer;
            for (size_t i = 0; i < sizeof(pkt); i++) ((uint8_t *)&pkt)[i] = src[i];
            pogo_ble_ptp_enqueue(ext, &pkt);
            info = sizeof(POGO_BLE_PTP_INJECT);
        } else if (code == IOCTL_HID_WRITE_REPORT && p->reportBuffer &&
                   p->reportBufferLen >= 2U && p->reportId == RID_KBD) {
            uint8_t leds = p->reportBuffer[1];
            __atomic_store_n(&ext->led_caps_want, (leds & 0x02U) ? 1U : 0U, __ATOMIC_RELEASE);
            __atomic_store_n(&ext->led_pending, 1, __ATOMIC_RELEASE);
            KeSetEvent(&ext->wake_ev, IO_NO_INCREMENT, FALSE);
            info = 2;
        }
        break;
    }

    case IOCTL_HID_READ_REPORT: {
        if (out_len < sizeof(POGO_PTP_REPORT) || !buf) { st = STATUS_BUFFER_TOO_SMALL; break; }
        /* Check if a queued report is already waiting */
        POGO_QUEUED_REPORT qr;
        BOOLEAN have = FALSE;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->q_lock);
        if (ext->q_count > 0U) {
            qr = ext->q[ext->q_head];
            ext->q_head = (ext->q_head + 1U) % REPORT_QUEUE_CAP;
            ext->q_count--;
            have = TRUE;
        }
        KeReleaseSpinLock(&ext->q_lock, irql);
        if (have) {
            uint8_t *dst = (uint8_t *)buf;
            for (uint8_t i = 0; i < qr.len; i++) dst[i] = qr.data[i];
            hid_complete_irp(Irp, STATUS_SUCCESS, qr.len);
            return STATUS_SUCCESS;
        }
        return hid_queue_read(&ext->read, Irp);
    }

    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        break;

    default:
        st = STATUS_NOT_SUPPORTED;
        break;
    }

    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS PogoPnp(PDEVICE_OBJECT Dev, PIRP Irp) {
    POGO_EXT *ext = get_ext(Dev);
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    UCHAR minor = IoGetCurrentIrpStackLocation(Irp)->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = STATUS_UNSUCCESSFUL;
        if (IoForwardIrpSynchronously(h->NextDeviceObject, Irp)) {
            st = Irp->IoStatus.Status;
            if (NT_SUCCESS(st)) {
                st = PogoStart(Dev, ext);
                if (!NT_SUCCESS(st)) PogoStop(ext);
            }
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_REMOVE_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL) {
        PogoStop(ext);
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(h->NextDeviceObject, Irp);
}

static NTSTATUS PogoAddDevice(PDRIVER_OBJECT Drv, PDEVICE_OBJECT Fdo) {
    (void)Drv;
    POGO_EXT *ext = get_ext(Fdo);
    for (size_t i = 0; i < sizeof(*ext); i++) ((uint8_t *)ext)[i] = 0;
    ext->stopping = 1;
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS PogoPower(PDEVICE_OBJECT Dev, PIRP Irp) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(h->NextDeviceObject, Irp);
}

static NTSTATUS PogoPassThrough(PDEVICE_OBJECT Dev, PIRP Irp) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(h->NextDeviceObject, Irp);
}

static VOID PogoUnload(PDRIVER_OBJECT Drv) { (void)Drv; }

NTSTATUS DriverEntry(PDRIVER_OBJECT Drv, PUNICODE_STRING RegPath) {
    Drv->DriverUnload = PogoUnload;
    Drv->DriverExtension->AddDevice = PogoAddDevice;
    for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) Drv->MajorFunction[i] = PogoPassThrough;
    Drv->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = PogoInternalIoctl;
    Drv->MajorFunction[IRP_MJ_POWER] = PogoPower;
    Drv->MajorFunction[IRP_MJ_PNP] = PogoPnp;

    HID_MINIDRIVER_REGISTRATION reg;
    for (size_t i = 0; i < sizeof(reg); i++) ((uint8_t *)&reg)[i] = 0;
    reg.Revision = 1U;
    reg.DriverObject = Drv;
    reg.RegistryPath = RegPath;
    reg.DeviceExtensionSize = sizeof(POGO_EXT);
    reg.DevicesArePolled = FALSE;
    return HidRegisterMinidriver(&reg);
}
