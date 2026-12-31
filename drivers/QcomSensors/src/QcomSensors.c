/*
 * WinQcomSensors.c - Native Windows 11 ARM64 HID Sensor Collection V2 (HUTRR39b)
 * + Interrupt-Driven Hall Switches (Lid GPIO 171, Tablet GPIO 172) & FPC1020 (GPIO 40/41)
 * Driver for OnePlus Pad Pro (OPD2404 / SM8650, ADSP SEE + FastRPC).
 *
 * Strictly conforms to Microsoft HID Sensors Usages (HUTRR39b / SensorsHidClassDriver.inf):
 *   - Collection 1 (Report ID 1): Ambient Light Sensor (亮度传感器 / ALS, Usage 0x41)
 *       Feature: Connection Type (1..3 Named Array), Reporting State (1..6 Named Array),
 *                Power State (1..6 Named Array), Sensor State (1..6 Named Array),
 *                32-bit Report Interval (0x030E, ms), 16-bit Change Sensitivity Abs (0x030F)
 *       Input:   Sensor State (1..6 Named Array), Sensor Event (1..5 Named Array),
 *                Illuminance (0x04D1, uint32 Lux, 0..100000)
 *   - Collection 2 (Report ID 2): 3D Accelerometer (Usage 0x73)
 *       Feature: Same standard HUTRR39b sensor properties
 *       Input:   Sensor State, Sensor Event, Acceleration Axis X/Y/Z (0x0453..0x0455, milli-G)
 *   - Collection 3 (Report ID 3): 3D Gyrometer (Usage 0x76)
 *       Feature: Same standard HUTRR39b sensor properties; sensitivity 0x1456 (Angular Velocity | Change Sensitivity Abs)
 *       Input:   Sensor State, Sensor Event, Angular Velocity Axis X/Y/Z (0x0457..0x0459, int32 millideg/s, Unit Exponent -3)
 *   - v3.0.9.0: Fix Gyrometer 3D input axis usages (HUTRR39b 0x0457/0x0458/0x0459, was 0x0456/0x0457/0x0458),
 *                bind logical range to +/-4,000,000 mdps, gate Gyro streaming on host SET_FEATURE.
 *   - v3.0.9.1: Fix ALS/Accel regression from v3.0.9.0: restore FIFO read-IRP draining (pop the
 *                oldest pending read IRP and always complete it: STATUS_SUCCESS with the report,
 *                or STATUS_BUFFER_TOO_SMALL when the buffer is too small) instead of leaving
 *                non-fitting IRPs parked in the shared queue; add SET_FEATURE (Report 1/2) kicks
 *                and a full-queue release so all three collections stream simultaneously.
 *   - v3.0.10.0: Display-off/D3 power saving: register PoRegisterPowerSettingCallback
 *                (GUID_CONSOLE_DISPLAY_STATE) and pause/resume ADSP Accel/Gyro/ALS streams
 *                without tearing down the QRTR transport (sub-50ms wake); honor host report
 *                intervals (clamped 10..200 ms) with 25 Hz fresh ADSP IMU data; forward host
 *                SET_FEATURE enable transitions to the sensor engine.
 *   - Hardware Interrupts: TLMM Summary Shared Interrupt (GSIV 240) for FPC1020 + Hall Lid/Tablet
 *   - QSH/SEE Protobuf SUID lookup encoder (qsh_pb.h) for "ambient_light" & "accel"
 *   - Proper WDM IRP_MJ_POWER (PoStartNextPowerIrp + PoCallDriver)
 */
#include "win_hid_irq.h"
#include "sm8550_mmio.h"
#include "sm8550_tlmm.h"
#include "winsheng_klog.h"
#include "qsh_pb.h"
#include "qsh_als_proto.h"
#include "caihong_sensors.h"

#define SNS_VENDOR_ID               0x2717U /* Xiaomi */
#define SNS_PRODUCT_ID              0x5854U /* Sheng Sensors */

#define IOCTL_HID_GET_INPUT_REPORT  0x000B01A2U

/* HUTRR39b 1-based selector indices matching the Logical Collections below */
#define SNS_CONN_INTEGRATED         1U
#define SNS_RPT_NO_EVENTS           1U
#define SNS_RPT_ALL_EVENTS          2U
#define SNS_PWR_D0_FULL             2U
#define SNS_STATE_READY             2U
#define SNS_EVENT_DATA_UPDATED      3U

/* Exact HUTRR39b / Microsoft SensorsHidClassDriver HID Report Descriptor */
static const uint8_t g_SnsReportDesc[] = {
    /* ===== Collection 1: Ambient Light Sensor (亮度传感器) ===== */
    0x05, 0x20,             /* Usage Page (Sensors) */
    0x09, 0x41,             /* Usage (Light: Ambient Light) */
    0xA1, 0x01,             /* Collection (Application) */
    0x85, 0x01,             /*   Report ID (1) */

    /* Feature Report (Report ID 1): 10 bytes payload */
    0x0A, 0x09, 0x03,       /*   Usage (Property: Sensor Connection Type) */
    0xA1, 0x02,             /*   Collection (Logical) */
    0x0A, 0x30, 0x08,       /*     Usage (Connection Type: PC Integrated) */
    0x0A, 0x31, 0x08,       /*     Usage (Connection Type: PC Attached) */
    0x0A, 0x32, 0x08,       /*     Usage (Connection Type: PC External) */
    0x15, 0x01, 0x25, 0x03, /*     Logical Min (1), Max (3) */
    0x75, 0x08, 0x95, 0x01, /*     Report Size (8), Count (1) */
    0xB1, 0x00,             /*     Feature (Data, Ary, Abs) */
    0xC0,                   /*   End Collection */

    0x0A, 0x16, 0x03,       /*   Usage (Property: Reporting State) */
    0xA1, 0x02,             /*   Collection (Logical) */
    0x0A, 0x40, 0x08,       /*     Usage (Reporting State: No Events) */
    0x0A, 0x41, 0x08,       /*     Usage (Reporting State: All Events) */
    0x0A, 0x42, 0x08,       /*     Usage (Reporting State: Threshold Events) */
    0x0A, 0x43, 0x08,       /*     Usage (Reporting State: Wake On No Events) */
    0x0A, 0x44, 0x08,       /*     Usage (Reporting State: Wake On All Events) */
    0x0A, 0x45, 0x08,       /*     Usage (Reporting State: Wake On Threshold Events) */
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,             /*     Feature (Data, Ary, Abs) */
    0xC0,

    0x0A, 0x19, 0x03,       /*   Usage (Property: Power State) */
    0xA1, 0x02,
    0x0A, 0x50, 0x08,       /*     Power State: Undefined */
    0x0A, 0x51, 0x08,       /*     Power State: D0 Full Power */
    0x0A, 0x52, 0x08,       /*     Power State: D1 Low Power */
    0x0A, 0x53, 0x08,       /*     Power State: D2 Standby Power with Wake */
    0x0A, 0x54, 0x08,       /*     Power State: D3 Sleep with Wake */
    0x0A, 0x55, 0x08,       /*     Power State: D4 Power Off */
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x01, 0x02,       /*   Usage (Event: Sensor State) */
    0xA1, 0x02,
    0x0A, 0x00, 0x08,       /*     Sensor State: Undefined */
    0x0A, 0x01, 0x08,       /*     Sensor State: Ready */
    0x0A, 0x02, 0x08,       /*     Sensor State: Not Available */
    0x0A, 0x03, 0x08,       /*     Sensor State: No Data */
    0x0A, 0x04, 0x08,       /*     Sensor State: Initializing */
    0x0A, 0x05, 0x08,       /*     Sensor State: Access Denied */
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x0E, 0x03,       /*   Usage (Property: Report Interval, uint32 ms) */
    0x15, 0x00,
    0x27, 0xFF, 0xFF, 0xFF, 0x7F,
    0x75, 0x20, 0x95, 0x01,
    0x55, 0x00,
    0xB1, 0x02,             /*   Feature (Data, Var, Abs) */

    0x0A, 0xD1, 0x14,       /*   Usage (Data Field: Illuminance | Mod: Change Sensitivity Abs) */
    0x15, 0x00,
    0x26, 0xFF, 0xFF,
    0x75, 0x10, 0x95, 0x01,
    0x55, 0x00,
    0xB1, 0x02,             /*   Feature (Data, Var, Abs) */

    /* Input Report (Report ID 1): 6 bytes payload */
    0x0A, 0x01, 0x02,       /*   Usage (Event: Sensor State) */
    0xA1, 0x02,
    0x0A, 0x00, 0x08,
    0x0A, 0x01, 0x08,
    0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08,
    0x0A, 0x04, 0x08,
    0x0A, 0x05, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0x81, 0x00,             /*     Input (Data, Ary, Abs) */
    0xC0,

    0x0A, 0x02, 0x02,       /*   Usage (Event: Sensor Event) */
    0xA1, 0x02,
    0x0A, 0x10, 0x08,       /*     Sensor Event: Unknown */
    0x0A, 0x11, 0x08,       /*     Sensor Event: State Changed */
    0x0A, 0x12, 0x08,       /*     Sensor Event: Property Changed */
    0x0A, 0x13, 0x08,       /*     Sensor Event: Data Updated */
    0x0A, 0x14, 0x08,       /*     Sensor Event: Poll Response */
    0x15, 0x01, 0x25, 0x05,
    0x75, 0x08, 0x95, 0x01,
    0x81, 0x00,
    0xC0,

    0x0A, 0xD1, 0x04,       /*   Usage (Data Field: Illuminance, Lux) */
    0x55, 0x00,             /*   Unit Exponent (0 -> 1 Lux) */
    0x15, 0x00,             /*   Logical Min (0) */
    0x27, 0xA0, 0x86, 0x01, 0x00, /* Logical Max (100000 Lux) */
    0x75, 0x20, 0x95, 0x01, /*   Report Size (32), Count (1) */
    0x81, 0x02,             /*   Input (Data, Var, Abs) */
    0xC0,                   /* End Collection */

    /* ===== Collection 2: 3D Accelerometer ===== */
    0x05, 0x20,             /* Usage Page (Sensors) */
    0x09, 0x73,             /* Usage (Motion: Accelerometer 3D) */
    0xA1, 0x01,             /* Collection (Application) */
    0x85, 0x02,             /*   Report ID (2) */

    0x0A, 0x09, 0x03,
    0xA1, 0x02,
    0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
    0x15, 0x01, 0x25, 0x03,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x16, 0x03,
    0xA1, 0x02,
    0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
    0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x19, 0x03,
    0xA1, 0x02,
    0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
    0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x01, 0x02,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x0E, 0x03,       /*   Report Interval (uint32 ms) */
    0x15, 0x00,
    0x27, 0xFF, 0xFF, 0xFF, 0x7F,
    0x75, 0x20, 0x95, 0x01,
    0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0x52, 0x14,       /*   Acceleration | Mod: Change Sensitivity Abs */
    0x15, 0x00,
    0x26, 0xFF, 0xFF,
    0x75, 0x10, 0x95, 0x01,
    0x55, 0x0D,             /*   Unit Exponent (-3 -> milli-G) */
    0xB1, 0x02,

    /* Input Report (Report ID 2): 8 bytes payload */
    0x0A, 0x01, 0x02,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0x81, 0x00,
    0xC0,

    0x0A, 0x02, 0x02,
    0xA1, 0x02,
    0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
    0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08,
    0x15, 0x01, 0x25, 0x05,
    0x75, 0x08, 0x95, 0x01,
    0x81, 0x00,
    0xC0,

    0x55, 0x0D,             /*   Unit Exponent (-3 -> milli-G) */
    0x16, 0x00, 0x80,       /*   Logical Min (-32768) */
    0x26, 0xFF, 0x7F,       /*   Logical Max (32767) */
    0x75, 0x10, 0x95, 0x01,
    0x0A, 0x53, 0x04,       /*   Acceleration Axis X */
    0x81, 0x02,
    0x0A, 0x54, 0x04,       /*   Acceleration Axis Y */
    0x81, 0x02,
    0x0A, 0x55, 0x04,       /*   Acceleration Axis Z */
    0x81, 0x02,
    0xC0,                   /* End Collection */

    /* ===== Collection 3: 3D Gyrometer ===== */
    0x05, 0x20,             /* Usage Page (Sensors) */
    0x09, 0x76,             /* Usage (Motion: Gyrometer 3D) */
    0xA1, 0x01,             /* Collection (Application) */
    0x85, 0x03,             /*   Report ID (3) */

    0x0A, 0x09, 0x03,       /*   Property: Sensor Connection Type */
    0xA1, 0x02,
    0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
    0x15, 0x01, 0x25, 0x03,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x16, 0x03,       /*   Property: Reporting State */
    0xA1, 0x02,
    0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
    0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x19, 0x03,       /*   Property: Power State */
    0xA1, 0x02,
    0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
    0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x01, 0x02,       /*   Event: Sensor State */
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x0E, 0x03,       /*   Report Interval (uint32 ms) */
    0x15, 0x00,
    0x27, 0xFF, 0xFF, 0xFF, 0x7F,
    0x75, 0x20, 0x95, 0x01,
    0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0x56, 0x14,       /*   Angular Velocity | Change Sensitivity Abs (0x0456|0x1000) */
    0x15, 0x00,
    0x26, 0xFF, 0xFF,
    0x75, 0x10, 0x95, 0x01,
    0x55, 0x0D,
    0xB1, 0x02,

    /* Input Report (Report ID 3): state/event + 3 x int32 millideg/s */
    0x0A, 0x01, 0x02,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08,
    0x15, 0x01, 0x25, 0x06,
    0x75, 0x08, 0x95, 0x01,
    0x81, 0x00,
    0xC0,

    0x0A, 0x02, 0x02,
    0xA1, 0x02,
    0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
    0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08,
    0x15, 0x01, 0x25, 0x05,
    0x75, 0x08, 0x95, 0x01,
    0x81, 0x00,
    0xC0,

    0x55, 0x0D,             /*   Unit Exponent (-3 -> mdps = 10^-3 deg/s) */
    0x17, 0x00, 0xF7, 0xC2, 0xFF, /* Logical Min (-4,000,000 mdps = -4000 dps) */
    0x27, 0x00, 0x09, 0x3D, 0x00, /* Logical Max (+4,000,000 mdps = +4000 dps) */
    0x75, 0x20, 0x95, 0x01,
    0x0A, 0x57, 0x04,       /*   Angular Velocity Axis X (0x0457) */
    0x81, 0x02,
    0x0A, 0x58, 0x04,       /*   Angular Velocity Axis Y (0x0458) */
    0x81, 0x02,
    0x0A, 0x59, 0x04,       /*   Angular Velocity Axis Z (0x0459) */
    0x81, 0x02,
    0xC0                   /* End Collection */
};

static const HID_DESCRIPTOR g_SnsHidDesc = {
    sizeof(HID_DESCRIPTOR), 0x21, 0x0100, 0x00, 0x01,
    { { 0x22, (USHORT)sizeof(g_SnsReportDesc) } }
};

typedef struct __attribute__((packed)) _SNS_FEATURE {
    uint8_t  report_id;      /* 1 = ALS, 2 = Accel, 3 = Gyro */
    uint8_t  conn_type;      /* 1 = PC Integrated */
    uint8_t  report_state;   /* 2 = All Events */
    uint8_t  power_state;    /* 2 = D0 Full Power */
    uint8_t  sensor_state;   /* 2 = Ready */
    uint32_t interval_ms;    /* 32-bit report interval ms */
    uint16_t sensitivity;    /* 16-bit change sensitivity */
} SNS_FEATURE;
_Static_assert(sizeof(SNS_FEATURE) == 11, "SNS_FEATURE size");

typedef struct __attribute__((packed)) _ALS_INPUT {
    uint8_t  report_id;      /* 1 */
    uint8_t  sensor_state;   /* 2 = Ready */
    uint8_t  sensor_event;   /* 4 = Data Updated */
    uint32_t illuminance_lux;
} ALS_INPUT;

typedef struct __attribute__((packed)) _ACCEL_INPUT {
    uint8_t  report_id;      /* 2 */
    uint8_t  sensor_state;   /* 2 = Ready */
    uint8_t  sensor_event;   /* 4 = Data Updated */
    int16_t  ax_mg;
    int16_t  ay_mg;
    int16_t  az_mg;
} ACCEL_INPUT;

typedef struct __attribute__((packed)) _GYRO_INPUT {
    uint8_t  report_id;
    uint8_t  sensor_state;
    uint8_t  sensor_event;
    int32_t  gx_mdps;
    int32_t  gy_mdps;
    int32_t  gz_mdps;
} GYRO_INPUT;
_Static_assert(sizeof(GYRO_INPUT) == 15, "GYRO_INPUT size");

typedef struct _SENSOR_EXT {
    HID_READ_SLOT  read;
    SNS_FEATURE    als_feat;
    SNS_FEATURE    acc_feat;
    SNS_FEATURE    gyro_feat;
    uint32_t       als_lux;
    uint64_t       accel_packed;
    volatile LONG  accel_dirty;
    int32_t        gyro_mdps[3];
    volatile LONG  gyro_dirty;
    volatile LONG  gyro_host_enabled;   /* set only by host SET_FEATURE report 3 (WinRT Gyrometer subscribe) */
    volatile LONG  acc_host_enabled;    /* host SET_FEATURE report 2 Reporting State (default enabled) */
    volatile LONG  acc_interval_ms;     /* host-requested Accel report pacing (clamped 10..200 ms) */
    volatile LONG  gyro_interval_ms;    /* host-requested Gyro report pacing (clamped 10..200 ms) */
    volatile LONG  display_off;         /* console display state == 0 (pause ADSP streams, keep QRTR) */
    volatile LONG  disp_seen_on;        /* ignore an initial display=0 so boot sensors still stream */
    PVOID          disp_reg;            /* PoRegisterPowerSettingCallback handle */
    PCALLBACK_OBJECT als_lux_cb_obj;
    PVOID          als_lux_cb_reg;
    PCALLBACK_OBJECT als_req_cb_obj;
    PCALLBACK_OBJECT als_ctl_cb_obj;
    volatile LONG  als_host_enabled;
    PCALLBACK_OBJECT acc_cb_obj;
    PVOID          acc_cb_reg;
    PCALLBACK_OBJECT acc_req_cb_obj;
    PCALLBACK_OBJECT gyro_cb_obj;
    PVOID          gyro_cb_reg;
    PVOID          adsp_ctx;
    BOOLEAN        als_live;
    ULONG          als_live_cnt;
    BOOLEAN        acc_live;
    ULONG          acc_live_cnt;
    BOOLEAN        gyro_live;
    ULONG          gyro_live_cnt;
    ULONGLONG      acc_last_hid_100ns;
    ULONGLONG      gyro_last_hid_100ns;
    volatile LONG  initial_sent;
    volatile LONG  in_d3;
    BOOLEAN        started;
} SENSOR_EXT;

static WINSHENG_KLOG g_SnsLog;
static const WCHAR   g_SnsLogPath[] = L"\\??\\C:\\Users\\Public\\caihong_sensors.log";
static const WCHAR   g_SnsDiagPath[] = L"\\??\\C:\\Users\\Public\\caihong_sensors_live.log";

WINSHENG_KLOG *SnsGetLog(void) { return &g_SnsLog; }
void SnsFlushLog(void) {
    klog_flush(&g_SnsLog, g_SnsLogPath);
    klog_flush(&g_SnsLog, g_SnsDiagPath);
}

#define SNS_INTERVAL_MIN_MS 10U
#define SNS_INTERVAL_MAX_MS 200U
#define SNS_CNTPCT_PER_MS   19200ULL /* arm generic timer 19.2 MHz */

static uint32_t sns_clamp_interval(uint32_t ms) {
    if (ms < SNS_INTERVAL_MIN_MS) return SNS_INTERVAL_MIN_MS;
    if (ms > SNS_INTERVAL_MAX_MS) return SNS_INTERVAL_MAX_MS;
    return ms;
}

/* GUID_CONSOLE_DISPLAY_STATE {6fe69556-704a-47a0-8f24-c28d936fda47} */
static const uint8_t kSnsGuidConsoleDisplayState[16] = {
    0x56, 0x95, 0xE6, 0x6F, 0x4A, 0x70, 0xA0, 0x47,
    0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47
};

static void fill_als_input(SENSOR_EXT *ext, ALS_INPUT *r);
static void fill_accel_input(SENSOR_EXT *ext, ACCEL_INPUT *r);
static void fill_gyro_input(SENSOR_EXT *ext, GYRO_INPUT *r);

/* Pop the oldest pending HID read IRP and answer it with one fresh report:
 *   1 = ALS (7B), 2 = Accel (9B), 3 = Gyro (15B).
 * If the IRP buffer is too small (or has no user buffer), the IRP is completed with
 * STATUS_BUFFER_TOO_SMALL so the shared read queue ALWAYS drains (same contract as the
 * proven v3.0.8.1 scheduler; never leave a too-small IRP parked in the queue).
 * Returns TRUE when a report was actually written and delivered. */
static BOOLEAN sns_send_one(SENSOR_EXT *ext, ULONG kind) {
    ULONG need = (kind == 1U) ? (ULONG)sizeof(ALS_INPUT)
               : ((kind == 2U) ? (ULONG)sizeof(ACCEL_INPUT) : (ULONG)sizeof(GYRO_INPUT));
    PIRP irp = hid_take_read(&ext->read, FALSE);
    if (!irp) return FALSE;
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(irp);
    ULONG out_len = sl ? sl->Parameters.DeviceIoControl.OutputBufferLength : 0U;
    if (!irp->UserBuffer || out_len < need) {
        hid_complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
        return FALSE;
    }
    if (kind == 1U) {
        ALS_INPUT r;
        fill_als_input(ext, &r);
        for (size_t i = 0; i < sizeof(r); i++) ((uint8_t *)irp->UserBuffer)[i] = ((uint8_t *)&r)[i];
        hid_complete_irp(irp, STATUS_SUCCESS, sizeof(r));
    } else if (kind == 2U) {
        ACCEL_INPUT r;
        fill_accel_input(ext, &r);
        for (size_t i = 0; i < sizeof(r); i++) ((uint8_t *)irp->UserBuffer)[i] = ((uint8_t *)&r)[i];
        hid_complete_irp(irp, STATUS_SUCCESS, sizeof(r));
    } else {
        GYRO_INPUT r;
        fill_gyro_input(ext, &r);
        for (size_t i = 0; i < sizeof(r); i++) ((uint8_t *)irp->UserBuffer)[i] = ((uint8_t *)&r)[i];
        hid_complete_irp(irp, STATUS_SUCCESS, sizeof(r));
    }
    return TRUE;
}

void SnsNotifyLiveAlsLux(void *owner_ext, uint32_t lux, uint32_t acc) {
    (void)acc;
    SENSOR_EXT *ext = (SENSOR_EXT *)owner_ext;
    if (!ext || !ext->started) return;
    __atomic_store_n(&ext->als_lux, lux, __ATOMIC_RELEASE);
    ext->als_live = TRUE;
    __atomic_fetch_add(&ext->als_live_cnt, 1U, __ATOMIC_RELAXED);
    if (__atomic_load_n(&ext->in_d3, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE)) return;
    (void)sns_send_one(ext, 1U);
}

static BOOLEAN sns_als_feature_wants_enabled(const SNS_FEATURE *f) {
    /* 1-based HID HUTRR39b logical indices in g_SnsReportDesc:
     *   report_state: 1=No Events, 4=Wake On No Events -> OFF; 2/3/5/6 -> ON
     *   power_state:  5=D3 Sleep, 6=D4 Power Off -> OFF; 1..4 -> ON */
    if (!f) return TRUE;
    if (f->report_state == 1U || f->report_state == 4U) return FALSE;
    if (f->power_state == 5U || f->power_state == 6U) return FALSE;
    return TRUE;
}

static VOID NTAPI SnsLiveAlsLuxCb(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    SENSOR_EXT *ext = (SENSOR_EXT *)CallbackContext;
    if (!ext || !ext->started) return;
    uint32_t lux = (uint32_t)(uintptr_t)Argument1;
    uint32_t acc = (uint32_t)(uintptr_t)Argument2;
    if (__atomic_load_n(&ext->als_host_enabled, __ATOMIC_ACQUIRE) == 0) {
        /* Host disabled ALS (No Events / D3): keep the cached sample fresh for
         * IOCTL_HID_GET_INPUT_REPORT and the next SET_FEATURE kick, but do not consume
         * shared read IRPs while the collection is idle. */
        __atomic_store_n(&ext->als_lux, lux, __ATOMIC_RELEASE);
        ext->als_live = TRUE;
        __atomic_fetch_add(&ext->als_live_cnt, 1U, __ATOMIC_RELAXED);
        if (ext->als_ctl_cb_obj) {
            ExNotifyCallback(ext->als_ctl_cb_obj, (PVOID)0, NULL);
        }
        return;
    }
    BOOLEAN first = !ext->als_live;
    SnsNotifyLiveAlsLux(ext, lux, acc);
    if (first || ext->als_live_cnt <= 4U) {
        klog_str(&g_SnsLog, "ALS_IPC_LIVE: lux="); klog_u32(&g_SnsLog, lux);
        klog_str(&g_SnsLog, " acc="); klog_u32(&g_SnsLog, acc);
        klog_str(&g_SnsLog, " cnt="); klog_u32(&g_SnsLog, ext->als_live_cnt);
        klog_nl(&g_SnsLog);
        SnsFlushLog();
    }
}

static void klog_i16(WINSHENG_KLOG *log, int16_t v) {
    if (v < 0) {
        klog_str(log, "-");
        klog_u32(log, (uint32_t)(-(int32_t)v));
    } else {
        klog_u32(log, (uint32_t)v);
    }
}

static __inline uint64_t sns_rd_cntpct(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
}

void SnsNotifyLiveAccel(void *owner_ext, uint64_t packed_mg, uint32_t acc) {
    (void)acc;
    SENSOR_EXT *ext = (SENSOR_EXT *)owner_ext;
    if (!ext || !ext->started) return;
    __atomic_store_n(&ext->accel_packed, packed_mg, __ATOMIC_RELEASE);
    ext->acc_live = TRUE;
    __atomic_fetch_add(&ext->acc_live_cnt, 1U, __ATOMIC_RELAXED);
    /* Host disabled Accel (No Events / D3): never consume the shared read IRPs. */
    if (__atomic_load_n(&ext->acc_host_enabled, __ATOMIC_ACQUIRE) == 0L) return;
    if (!sns_als_feature_wants_enabled(&ext->acc_feat)) return;
    if (__atomic_load_n(&ext->in_d3, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&ext->accel_dirty, 1, __ATOMIC_RELEASE);
        return;
    }
    /* Honor host Report Interval (clamped 10..200 ms) instead of a fixed 50 ms pace.
     * ADSP streams at 25 Hz (40 ms), so HID pacing never has to wait for the next sample. */
    uint64_t now_t = sns_rd_cntpct();
    uint64_t pace = (uint64_t)__atomic_load_n(&ext->acc_interval_ms, __ATOMIC_ACQUIRE) * SNS_CNTPCT_PER_MS;
    if (ext->acc_live_cnt > 4U && now_t < ext->acc_last_hid_100ns + pace) {
        return;
    }
    ext->acc_last_hid_100ns = now_t;
    if (sns_send_one(ext, 2U)) {
        __atomic_store_n(&ext->accel_dirty, 0, __ATOMIC_RELEASE);
    } else {
        /* No pending IRP (or one that could not fit the report): hold dirty so the next
         * IOCTL_HID_READ_REPORT / SET_FEATURE kick delivers the sample. */
        __atomic_store_n(&ext->accel_dirty, 1, __ATOMIC_RELEASE);
    }
}

static VOID NTAPI SnsLiveAccelCb(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    SENSOR_EXT *ext = (SENSOR_EXT *)CallbackContext;
    if (!ext || !ext->started) return;
    uint64_t packed = (uint64_t)(uintptr_t)Argument1;
    uint32_t acc    = (uint32_t)(uintptr_t)Argument2;
    BOOLEAN first = !ext->acc_live;
    SnsNotifyLiveAccel(ext, packed, acc);
    if (first || ext->acc_live_cnt <= 4U) {
        int16_t mg[3];
        qsh_accel_unpack(packed, mg);
        klog_str(&g_SnsLog, "ACCEL_IPC_LIVE: mg=(");
        klog_i16(&g_SnsLog, mg[0]); klog_str(&g_SnsLog, ",");
        klog_i16(&g_SnsLog, mg[1]); klog_str(&g_SnsLog, ",");
        klog_i16(&g_SnsLog, mg[2]);
        klog_str(&g_SnsLog, ") acc="); klog_u32(&g_SnsLog, acc);
        klog_str(&g_SnsLog, " cnt="); klog_u32(&g_SnsLog, ext->acc_live_cnt);
        klog_nl(&g_SnsLog);
        SnsFlushLog();
    }
}

void SnsNotifyLiveGyro(void *owner_ext, const int32_t mdps[3]) {
    SENSOR_EXT *ext = (SENSOR_EXT *)owner_ext;
    if (!ext || !ext->started || !mdps) return;
    for (int i = 0; i < 3; i++) ext->gyro_mdps[i] = mdps[i];
    ext->gyro_live = TRUE;
    __atomic_fetch_add(&ext->gyro_live_cnt, 1U, __ATOMIC_RELAXED);
    /* Never touch shared read IRPs / dirty state from Gyro unless the host explicitly enabled
     * Collection 3 via SET_FEATURE report 3 (WinRT Gyrometer subscription).  This keeps
     * Accelerometer (Auto-Rotation) and ALS (adaptive brightness) unaffected before subscribe. */
    if (__atomic_load_n(&ext->gyro_host_enabled, __ATOMIC_ACQUIRE) == 0) return;
    if (!sns_als_feature_wants_enabled(&ext->gyro_feat)) return;
    if (__atomic_load_n(&ext->in_d3, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&ext->gyro_dirty, 1, __ATOMIC_RELEASE);
        return;
    }
    /* Honor host Report Interval (clamped 10..200 ms) with 25 Hz fresh ADSP data. */
    uint64_t now_t = sns_rd_cntpct();
    uint64_t pace = (uint64_t)__atomic_load_n(&ext->gyro_interval_ms, __ATOMIC_ACQUIRE) * SNS_CNTPCT_PER_MS;
    if (ext->gyro_live_cnt > 4U && now_t < ext->gyro_last_hid_100ns + pace) {
        return;
    }
    ext->gyro_last_hid_100ns = now_t;
    if (sns_send_one(ext, 3U)) {
        __atomic_store_n(&ext->gyro_dirty, 0, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&ext->gyro_dirty, 1, __ATOMIC_RELEASE);
    }
}

/* Deliver the latest Gyro sample immediately when host SET_FEATURE enables Collection 3
 * (and the HID stack already has a pending read IRP), so WinRT Gyrometer GetCurrentReading
 * never waits for the next ADSP notification. */
static void sns_kick_gyro_read(SENSOR_EXT *ext) {
    if (!ext || !ext->started) return;
    if (!__atomic_exchange_n(&ext->gyro_dirty, 0, __ATOMIC_ACQ_REL)) return;
    if (sns_send_one(ext, 3U)) {
        __atomic_store_n(&ext->gyro_dirty, 0, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&ext->gyro_dirty, 1, __ATOMIC_RELEASE);
    }
}

static VOID NTAPI SnsLiveGyroCb(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    (void)Argument2;
    SENSOR_EXT *ext = (SENSOR_EXT *)CallbackContext;
    if (!ext || !ext->started || !Argument1) return;
    const int32_t *mdps = (const int32_t *)Argument1;
    BOOLEAN first = !ext->gyro_live;
    SnsNotifyLiveGyro(ext, mdps);
    if (first || ext->gyro_live_cnt <= 4U) {
        klog_str(&g_SnsLog, "GYRO_LIVE: mdps=(");
        klog_u32(&g_SnsLog, (uint32_t)mdps[0]); klog_str(&g_SnsLog, ",");
        klog_u32(&g_SnsLog, (uint32_t)mdps[1]); klog_str(&g_SnsLog, ",");
        klog_u32(&g_SnsLog, (uint32_t)mdps[2]);
        klog_str(&g_SnsLog, ") cnt="); klog_u32(&g_SnsLog, ext->gyro_live_cnt);
        klog_nl(&g_SnsLog);
        SnsFlushLog();
    }
}

static SENSOR_EXT *get_ext(PDEVICE_OBJECT Dev) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    return (SENSOR_EXT *)h->MiniDeviceExtension;
}

static void fill_als_input(SENSOR_EXT *ext, ALS_INPUT *r) {
    r->report_id       = 1U;
    r->sensor_state    = SNS_STATE_READY;
    r->sensor_event    = 4U; /* Data Updated (1-based index 4) */
    r->illuminance_lux = __atomic_load_n(&ext->als_lux, __ATOMIC_ACQUIRE);
}

static void fill_accel_input(SENSOR_EXT *ext, ACCEL_INPUT *r) {
    int16_t mg[3];
    uint64_t packed = __atomic_load_n(&ext->accel_packed, __ATOMIC_ACQUIRE);
    qsh_accel_unpack(packed, mg);
    r->report_id    = 2U;
    r->sensor_state = SNS_STATE_READY;
    r->sensor_event = 4U;
    r->ax_mg        = mg[0];
    r->ay_mg        = mg[1];
    r->az_mg        = mg[2];
}

static int32_t sns_clamp_mdps(int32_t v) {
    if (v > 4000000) return 4000000;
    if (v < -4000000) return -4000000;
    return v;
}

static void fill_gyro_input(SENSOR_EXT *ext, GYRO_INPUT *r) {
    r->report_id    = 3U;
    r->sensor_state = SNS_STATE_READY;
    r->sensor_event = 4U;
    r->gx_mdps      = sns_clamp_mdps(ext->gyro_mdps[0]);
    r->gy_mdps      = sns_clamp_mdps(ext->gyro_mdps[1]);
    r->gz_mdps      = sns_clamp_mdps(ext->gyro_mdps[2]);
}

/* Push the combined display/D3 wake state into the sensor engine.  The engine pauses or
 * resumes ADSP subscriptions in place without closing QRTR/FastRPC (sub-50ms wake). */
static void sns_apply_power(SENSOR_EXT *ext) {
    if (!ext || !ext->started || !ext->adsp_ctx) return;
    int display_on = (__atomic_load_n(&ext->display_off, __ATOMIC_ACQUIRE) == 0L);
    int d3 = (__atomic_load_n(&ext->in_d3, __ATOMIC_ACQUIRE) != 0L);
    CaihongSnsSetPower(ext->adsp_ctx, display_on, d3);
}

static NTSTATUS SnsDispCb(const void *SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    (void)SettingGuid;
    SENSOR_EXT *ext = (SENSOR_EXT *)Context;
    if (!ext || !ext->started || !Value || ValueLength < sizeof(ULONG)) return STATUS_SUCCESS;
    ULONG state = *(const ULONG *)Value;
    if (state != 0U) {
        __atomic_store_n(&ext->disp_seen_on, 1L, __ATOMIC_RELEASE);
    } else if (__atomic_load_n(&ext->disp_seen_on, __ATOMIC_ACQUIRE) == 0L) {
        /* Ignore an initial display=0 before the first real display-on notification (same
         * guard as CaihongPogo/NovatekTouch) so boot sensors are not paused spuriously. */
        return STATUS_SUCCESS;
    }
    LONG off = (state == 0U) ? 1L : 0L;
    if (__atomic_exchange_n(&ext->display_off, off, __ATOMIC_ACQ_REL) != off) {
        klog_str(&g_SnsLog, "DISPLAY_STATE: state="); klog_u32(&g_SnsLog, state);
        klog_str(&g_SnsLog, " off="); klog_u32(&g_SnsLog, (uint32_t)off);
        klog_str(&g_SnsLog, " d3="); klog_u32(&g_SnsLog, (uint32_t)__atomic_load_n(&ext->in_d3, __ATOMIC_ACQUIRE));
        klog_nl(&g_SnsLog);
        SnsFlushLog();
        sns_apply_power(ext);
    }
    return STATUS_SUCCESS;
}

static void sns_cleanup_hw(SENSOR_EXT *ext) {
    ext->started = FALSE;
    if (ext->disp_reg) { PoUnregisterPowerSettingCallback(ext->disp_reg); ext->disp_reg = NULL; }
    if (ext->adsp_ctx) {
        CaihongSnsStop(ext->adsp_ctx);
        ext->adsp_ctx = NULL;
    }
    PIRP pending = hid_take_read(&ext->read, TRUE);
    if (pending) hid_complete_irp(pending, STATUS_CANCELLED, 0);
    if (ext->als_lux_cb_reg) { ExUnregisterCallback(ext->als_lux_cb_reg); ext->als_lux_cb_reg = NULL; }
    if (ext->als_lux_cb_obj) { ObDereferenceObject(ext->als_lux_cb_obj); ext->als_lux_cb_obj = NULL; }
    if (ext->als_req_cb_obj) { ObDereferenceObject(ext->als_req_cb_obj); ext->als_req_cb_obj = NULL; }
    if (ext->als_ctl_cb_obj) { ObDereferenceObject(ext->als_ctl_cb_obj); ext->als_ctl_cb_obj = NULL; }
    if (ext->acc_cb_reg) { ExUnregisterCallback(ext->acc_cb_reg); ext->acc_cb_reg = NULL; }
    if (ext->acc_cb_obj) { ObDereferenceObject(ext->acc_cb_obj); ext->acc_cb_obj = NULL; }
    if (ext->acc_req_cb_obj) { ObDereferenceObject(ext->acc_req_cb_obj); ext->acc_req_cb_obj = NULL; }
    if (ext->gyro_cb_reg) { ExUnregisterCallback(ext->gyro_cb_reg); ext->gyro_cb_reg = NULL; }
    if (ext->gyro_cb_obj) { ObDereferenceObject(ext->gyro_cb_obj); ext->gyro_cb_obj = NULL; }
}

static NTSTATUS SensorPower(PDEVICE_OBJECT Dev, PIRP Irp) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    SENSOR_EXT *ext = get_ext(Dev);
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    if (sl->MinorFunction == IRP_MN_SET_POWER && sl->Parameters.Power.Type == DevicePowerState) {
        BOOLEAN entering_d3 = (sl->Parameters.Power.State != PowerDeviceD0);
        LONG was_d3 = __atomic_exchange_n(&ext->in_d3, entering_d3 ? 1 : 0, __ATOMIC_ACQ_REL);
        if ((LONG)(entering_d3 ? 1 : 0) != was_d3) {
            /* Pause/resume ADSP subscriptions in place; do NOT reset the QRTR session here so
             * D3->D0 wake re-subscribes within <50 ms on the already-established transport. */
            sns_apply_power(ext);
        }
    }
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(h->NextDeviceObject, Irp);
}

static NTSTATUS SensorPassThrough(PDEVICE_OBJECT Dev, PIRP Irp) {
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(h->NextDeviceObject, Irp);
}

static NTSTATUS SensorInternalIoctl(PDEVICE_OBJECT Dev, PIRP Irp) {
    SENSOR_EXT *ext = get_ext(Dev);
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sl->Parameters.DeviceIoControl.IoControlCode;
    ULONG out_len = sl->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = Irp->UserBuffer;
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (out_len < sizeof(g_SnsHidDesc) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else { *(HID_DESCRIPTOR *)buf = g_SnsHidDesc; info = sizeof(g_SnsHidDesc); }
        break;
    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (out_len < sizeof(g_SnsReportDesc) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else {
            for (size_t i = 0; i < sizeof(g_SnsReportDesc); i++) ((uint8_t *)buf)[i] = g_SnsReportDesc[i];
            info = sizeof(g_SnsReportDesc);
        }
        break;
    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (out_len < sizeof(HID_DEVICE_ATTRIBUTES) || !buf) st = STATUS_BUFFER_TOO_SMALL;
        else {
            HID_DEVICE_ATTRIBUTES *a = (HID_DEVICE_ATTRIBUTES *)buf;
            a->Size = sizeof(*a); a->VendorID = SNS_VENDOR_ID; a->ProductID = SNS_PRODUCT_ID; a->VersionNumber = 0x0110;
            info = sizeof(*a);
        }
        break;
    case IOCTL_HID_GET_STRING: {
        static const WCHAR s_mfg[] = L"Xiaomi / Qualcomm";
        static const WCHAR s_prd[] = L"Sheng Ambient Light & IMU Sensor Hub";
        static const WCHAR s_ser[] = L"SHENG-SNS-001";
        ULONG id = (ULONG)((uintptr_t)sl->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFFU);
        const WCHAR *src = (id == 0x0Eu) ? s_mfg : ((id == 0x0Fu) ? s_prd : s_ser);
        ULONG bytes = 0;
        while (src[bytes / 2U]) bytes += 2U;
        bytes += 2U;
        if (!buf || out_len < bytes) { st = STATUS_BUFFER_TOO_SMALL; break; }
        for (ULONG i = 0; i < bytes; i++) ((uint8_t *)buf)[i] = ((const uint8_t *)src)[i];
        info = bytes;
        break;
    }
    case IOCTL_HID_GET_FEATURE: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)buf;
        if (!pkt || !pkt->reportBuffer || pkt->reportBufferLen < sizeof(SNS_FEATURE)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        SNS_FEATURE *src = (pkt->reportId == 2U) ? &ext->acc_feat : ((pkt->reportId == 3U) ? &ext->gyro_feat : &ext->als_feat);
        for (size_t i = 0; i < sizeof(SNS_FEATURE); i++) pkt->reportBuffer[i] = ((uint8_t *)src)[i];
        info = sizeof(SNS_FEATURE);
        break;
    }
    case IOCTL_HID_SET_FEATURE: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)buf;
        if (!pkt || !pkt->reportBuffer || pkt->reportBufferLen < sizeof(SNS_FEATURE)) {
            st = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        SNS_FEATURE *dst = (pkt->reportId == 2U) ? &ext->acc_feat : ((pkt->reportId == 3U) ? &ext->gyro_feat : &ext->als_feat);
        for (size_t i = 0; i < sizeof(SNS_FEATURE); i++) ((uint8_t *)dst)[i] = pkt->reportBuffer[i];
        dst->report_id = (pkt->reportId == 2U) ? 2U : ((pkt->reportId == 3U) ? 3U : 1U);
        dst->conn_type = SNS_CONN_INTEGRATED;
        dst->sensor_state = SNS_STATE_READY;
        if (dst->report_id == 1U) {
            LONG want = sns_als_feature_wants_enabled(dst) ? 1L : 0L;
            LONG prev = __atomic_exchange_n(&ext->als_host_enabled, want, __ATOMIC_ACQ_REL);
            if (prev != want) {
                klog_str(&g_SnsLog, "ALS_SET_FEATURE: rep="); klog_u32(&g_SnsLog, dst->report_state);
                klog_str(&g_SnsLog, " pwr="); klog_u32(&g_SnsLog, dst->power_state);
                klog_str(&g_SnsLog, " intv="); klog_u32(&g_SnsLog, dst->interval_ms);
                klog_str(&g_SnsLog, " en="); klog_u32(&g_SnsLog, (uint32_t)want);
                klog_nl(&g_SnsLog);
                if (ext->adsp_ctx) {
                    CaihongSnsSetHostFeature(ext->adsp_ctx, CAIHONG_SNS_ALS, (int)want);
                }
                if (ext->als_ctl_cb_obj) {
                    ExNotifyCallback(ext->als_ctl_cb_obj, (PVOID)(uintptr_t)want, NULL);
                }
            }
            /* Host (re)activated the ALS collection: push one fresh report right away if a
             * read IRP is already pending, so WinRT LightSensor GetCurrentReading never
             * waits for the next slow ALS on-change notification. */
            if (want) {
                (void)sns_send_one(ext, 1U);
            }
        } else if (dst->report_id == 2U) {
            /* Track host Report Interval (clamped 10..200 ms pacing) and Reporting State so
             * the ADSP Accel stream is subscribed/cancelled with the host collection. */
            uint32_t pace = sns_clamp_interval(dst->interval_ms);
            __atomic_store_n(&ext->acc_interval_ms, (LONG)pace, __ATOMIC_RELEASE);
            LONG want = sns_als_feature_wants_enabled(dst) ? 1L : 0L;
            LONG prev = __atomic_exchange_n(&ext->acc_host_enabled, want, __ATOMIC_ACQ_REL);
            if (prev != want) {
                klog_str(&g_SnsLog, "ACC_SET_FEATURE: rep="); klog_u32(&g_SnsLog, dst->report_state);
                klog_str(&g_SnsLog, " pwr="); klog_u32(&g_SnsLog, dst->power_state);
                klog_str(&g_SnsLog, " intv="); klog_u32(&g_SnsLog, dst->interval_ms);
                klog_str(&g_SnsLog, " en="); klog_u32(&g_SnsLog, (uint32_t)want);
                klog_nl(&g_SnsLog);
                SnsFlushLog();
                if (ext->adsp_ctx) {
                    CaihongSnsSetHostFeature(ext->adsp_ctx, CAIHONG_SNS_ACCEL, (int)want);
                }
            }
            /* Host (re)activated the Accelerometer collection: deliver one fresh report
             * immediately (mirrors the Gyro kick) so Auto-Rotation / WinRT Accelerometer
             * always gets data right after SET_FEATURE. */
            if (want) {
                __atomic_store_n(&ext->accel_dirty, 1, __ATOMIC_RELEASE);
                if (sns_send_one(ext, 2U)) {
                    __atomic_store_n(&ext->accel_dirty, 0, __ATOMIC_RELEASE);
                }
            }
        } else if (dst->report_id == 3U) {
            uint32_t pace = sns_clamp_interval(dst->interval_ms);
            __atomic_store_n(&ext->gyro_interval_ms, (LONG)pace, __ATOMIC_RELEASE);
            LONG want = sns_als_feature_wants_enabled(dst) ? 1L : 0L;
            LONG prev = __atomic_exchange_n(&ext->gyro_host_enabled, want, __ATOMIC_ACQ_REL);
            if (prev != want) {
                klog_str(&g_SnsLog, "GYRO_SET_FEATURE: rep="); klog_u32(&g_SnsLog, dst->report_state);
                klog_str(&g_SnsLog, " pwr="); klog_u32(&g_SnsLog, dst->power_state);
                klog_str(&g_SnsLog, " intv="); klog_u32(&g_SnsLog, dst->interval_ms);
                klog_str(&g_SnsLog, " en="); klog_u32(&g_SnsLog, (uint32_t)want);
                klog_nl(&g_SnsLog);
                SnsFlushLog();
                if (ext->adsp_ctx) {
                    CaihongSnsSetHostFeature(ext->adsp_ctx, CAIHONG_SNS_GYRO, (int)want);
                }
            }
            if (want) {
                __atomic_store_n(&ext->gyro_dirty, 1, __ATOMIC_RELEASE);
                sns_kick_gyro_read(ext);
            }
        }
        info = sizeof(SNS_FEATURE);
        break;
    }
    case IOCTL_HID_GET_INPUT_REPORT: {
        HID_XFER_PACKET *pkt = (HID_XFER_PACKET *)buf;
        if (!pkt || !pkt->reportBuffer) { st = STATUS_INVALID_PARAMETER; break; }
        if (pkt->reportId == 2U) {
            if (pkt->reportBufferLen < sizeof(ACCEL_INPUT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            ACCEL_INPUT r; fill_accel_input(ext, &r);
            for (size_t i = 0; i < sizeof(r); i++) pkt->reportBuffer[i] = ((uint8_t *)&r)[i];
            info = sizeof(r);
        } else if (pkt->reportId == 3U) {
            if (pkt->reportBufferLen < sizeof(GYRO_INPUT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            GYRO_INPUT r; fill_gyro_input(ext, &r);
            for (size_t i = 0; i < sizeof(r); i++) pkt->reportBuffer[i] = ((uint8_t *)&r)[i];
            info = sizeof(r);
        } else {
            if (pkt->reportBufferLen < sizeof(ALS_INPUT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            ALS_INPUT r; fill_als_input(ext, &r);
            for (size_t i = 0; i < sizeof(r); i++) pkt->reportBuffer[i] = ((uint8_t *)&r)[i];
            info = sizeof(r);
        }
        break;
    }
    case IOCTL_HID_READ_REPORT: {
        LONG step = __atomic_fetch_add(&ext->initial_sent, 1, __ATOMIC_ACQ_REL);
        if (step == 0 && buf && out_len >= sizeof(ALS_INPUT)) {
            ALS_INPUT r; fill_als_input(ext, &r);
            for (size_t i = 0; i < sizeof(r); i++) ((uint8_t *)buf)[i] = ((uint8_t *)&r)[i];
            hid_complete_irp(Irp, STATUS_SUCCESS, sizeof(r));
            return STATUS_SUCCESS;
        }
        if (step == 1 && buf && out_len >= sizeof(ACCEL_INPUT)) {
            ACCEL_INPUT r; fill_accel_input(ext, &r);
            for (size_t i = 0; i < sizeof(r); i++) ((uint8_t *)buf)[i] = ((uint8_t *)&r)[i];
            __atomic_store_n(&ext->accel_dirty, 0, __ATOMIC_RELEASE);
            hid_complete_irp(Irp, STATUS_SUCCESS, sizeof(r));
            return STATUS_SUCCESS;
        }
        if (step == 2 && buf && out_len >= sizeof(GYRO_INPUT)) {
            GYRO_INPUT r; fill_gyro_input(ext, &r);
            for (size_t i = 0; i < sizeof(r); i++) ((uint8_t *)buf)[i] = ((uint8_t *)&r)[i];
            __atomic_store_n(&ext->gyro_dirty, 0, __ATOMIC_RELEASE);
            hid_complete_irp(Irp, STATUS_SUCCESS, sizeof(r));
            return STATUS_SUCCESS;
        }
        if (buf && out_len >= sizeof(ACCEL_INPUT) && __atomic_exchange_n(&ext->accel_dirty, 0, __ATOMIC_ACQ_REL)) {
            ACCEL_INPUT r; fill_accel_input(ext, &r);
            for (size_t i = 0; i < sizeof(r); i++) ((uint8_t *)buf)[i] = ((uint8_t *)&r)[i];
            hid_complete_irp(Irp, STATUS_SUCCESS, sizeof(r));
            return STATUS_SUCCESS;
        }
        if (buf && out_len >= sizeof(GYRO_INPUT) && __atomic_exchange_n(&ext->gyro_dirty, 0, __ATOMIC_ACQ_REL)) {
            GYRO_INPUT r; fill_gyro_input(ext, &r);
            for (size_t i = 0; i < sizeof(r); i++) ((uint8_t *)buf)[i] = ((uint8_t *)&r)[i];
            hid_complete_irp(Irp, STATUS_SUCCESS, sizeof(r));
            return STATUS_SUCCESS;
        }
        if (ext->read.Count >= HID_READ_QUEUE_CAP) {
            /* Shared read queue is full (3 TLCs open at once): release the oldest pending
             * IRP with a fresh report instead of failing the new read with STATUS_DEVICE_BUSY. */
            if (__atomic_load_n(&ext->accel_dirty, __ATOMIC_ACQUIRE)) {
                if (sns_send_one(ext, 2U)) __atomic_store_n(&ext->accel_dirty, 0, __ATOMIC_RELEASE);
            } else {
                (void)sns_send_one(ext, 1U);
            }
        }
        return hid_queue_read(&ext->read, Irp);
    }
    default:
        st = STATUS_NOT_SUPPORTED;
        break;
    }
    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS SensorPnp(PDEVICE_OBJECT Dev, PIRP Irp) {
    SENSOR_EXT *ext = get_ext(Dev);
    HID_DEVICE_EXTENSION *h = (HID_DEVICE_EXTENSION *)Dev->DeviceExtension;
    PIO_STACK_LOCATION sl = IoGetCurrentIrpStackLocation(Irp);
    UCHAR minor = sl->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = STATUS_INSUFFICIENT_RESOURCES;
        if (IoForwardIrpSynchronously(h->NextDeviceObject, Irp)) {
            st = Irp->IoStatus.Status;
            if (NT_SUCCESS(st) && !ext->started) {
                hid_enable_read(&ext->read);
                ext->started = TRUE;

                {
                    static const WCHAR als_cb_name[]  = L"\\Callback\\WinShengAlsLux";
                    static const WCHAR als_req_name[] = L"\\Callback\\WinShengAlsReq";
                    static const WCHAR als_ctl_name[] = L"\\Callback\\WinShengAlsCtl";
                    static const WCHAR acc_cb_name[]  = L"\\Callback\\WinShengAccel";
                    static const WCHAR acc_req_name[] = L"\\Callback\\WinShengAccelReq";
                    static const WCHAR gyro_cb_name[] = L"\\Callback\\WinShengGyro";
                    UNICODE_STRING uAls, uReq, uCtl, uAcc, uAccReq, uGyro;
                    OBJECT_ATTRIBUTES oaAls, oaReq, oaCtl, oaAcc, oaAccReq, oaGyro;
                    RtlInitUnicodeString(&uAls, als_cb_name);
                    InitializeObjectAttributes(&oaAls, &uAls, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
                    if (NT_SUCCESS(ExCreateCallback(&ext->als_lux_cb_obj, &oaAls, TRUE, TRUE)) && ext->als_lux_cb_obj)
                        ext->als_lux_cb_reg = ExRegisterCallback(ext->als_lux_cb_obj, SnsLiveAlsLuxCb, ext);
                    RtlInitUnicodeString(&uCtl, als_ctl_name);
                    InitializeObjectAttributes(&oaCtl, &uCtl, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
                    if (NT_SUCCESS(ExCreateCallback(&ext->als_ctl_cb_obj, &oaCtl, TRUE, TRUE)) && ext->als_ctl_cb_obj) {
                        LONG en = __atomic_load_n(&ext->als_host_enabled, __ATOMIC_ACQUIRE);
                        ExNotifyCallback(ext->als_ctl_cb_obj, (PVOID)(uintptr_t)en, NULL);
                    }
                    RtlInitUnicodeString(&uReq, als_req_name);
                    InitializeObjectAttributes(&oaReq, &uReq, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
                    if (NT_SUCCESS(ExCreateCallback(&ext->als_req_cb_obj, &oaReq, TRUE, TRUE)) && ext->als_req_cb_obj)
                        ExNotifyCallback(ext->als_req_cb_obj, NULL, NULL);
                    RtlInitUnicodeString(&uAcc, acc_cb_name);
                    InitializeObjectAttributes(&oaAcc, &uAcc, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
                    if (NT_SUCCESS(ExCreateCallback(&ext->acc_cb_obj, &oaAcc, TRUE, TRUE)) && ext->acc_cb_obj)
                        ext->acc_cb_reg = ExRegisterCallback(ext->acc_cb_obj, SnsLiveAccelCb, ext);
                    RtlInitUnicodeString(&uAccReq, acc_req_name);
                    InitializeObjectAttributes(&oaAccReq, &uAccReq, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
                    if (NT_SUCCESS(ExCreateCallback(&ext->acc_req_cb_obj, &oaAccReq, TRUE, TRUE)) && ext->acc_req_cb_obj)
                        ExNotifyCallback(ext->acc_req_cb_obj, NULL, NULL);
                    RtlInitUnicodeString(&uGyro, gyro_cb_name);
                    InitializeObjectAttributes(&oaGyro, &uGyro, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
                    if (NT_SUCCESS(ExCreateCallback(&ext->gyro_cb_obj, &oaGyro, TRUE, TRUE)) && ext->gyro_cb_obj)
                        ext->gyro_cb_reg = ExRegisterCallback(ext->gyro_cb_obj, SnsLiveGyroCb, ext);
                }

                klog_reset(&g_SnsLog);
                klog_str(&g_SnsLog, "=== WinQcomSensors OPD2404 v3.0.10.0 (ADSP SEE SSC + FastRPC + Display-Off Pause + Event-Driven QRTR + ALS/Accel/Gyro) ===\r\n");
                klog_str(&g_SnsLog, "desc="); klog_u32(&g_SnsLog, (uint32_t)sizeof(g_SnsReportDesc));
                klog_nl(&g_SnsLog);
                klog_flush(&g_SnsLog, g_SnsLogPath);

                ext->disp_reg = NULL;
                NTSTATUS pst = PoRegisterPowerSettingCallback(Dev, kSnsGuidConsoleDisplayState, SnsDispCb, ext, &ext->disp_reg);
                klog_str(&g_SnsLog, "DisplayPowerCb="); klog_u32(&g_SnsLog, (uint32_t)(NT_SUCCESS(pst) && ext->disp_reg != NULL));
                klog_nl(&g_SnsLog);

                ext->adsp_ctx = CaihongSnsStart();
                klog_str(&g_SnsLog, "CaihongSnsStart="); klog_u32(&g_SnsLog, ext->adsp_ctx ? 1U : 0U);
                klog_nl(&g_SnsLog);
                if (ext->adsp_ctx) {
                    /* Sync initial policy (display/D3 + host collection enable states) into the engine. */
                    sns_apply_power(ext);
                    CaihongSnsSetHostFeature(ext->adsp_ctx, CAIHONG_SNS_ALS,
                        sns_als_feature_wants_enabled(&ext->als_feat) ? 1 : 0);
                    CaihongSnsSetHostFeature(ext->adsp_ctx, CAIHONG_SNS_ACCEL,
                        (__atomic_load_n(&ext->acc_host_enabled, __ATOMIC_ACQUIRE) != 0L &&
                         sns_als_feature_wants_enabled(&ext->acc_feat)) ? 1 : 0);
                    CaihongSnsSetHostFeature(ext->adsp_ctx, CAIHONG_SNS_GYRO,
                        (__atomic_load_n(&ext->gyro_host_enabled, __ATOMIC_ACQUIRE) != 0L &&
                         sns_als_feature_wants_enabled(&ext->gyro_feat)) ? 1 : 0);
                }
                klog_flush(&g_SnsLog, g_SnsLogPath);
            }
        }
        Irp->IoStatus.Status = st;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }
    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_REMOVE_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL) {
        sns_cleanup_hw(ext);
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(h->NextDeviceObject, Irp);
}

static NTSTATUS SensorAddDevice(PDRIVER_OBJECT Drv, PDEVICE_OBJECT Fdo) {
    (void)Drv;
    SENSOR_EXT *ext = get_ext(Fdo);
    for (size_t i = 0; i < sizeof(*ext); i++) ((uint8_t *)ext)[i] = 0;
    ext->als_feat.report_id    = 1U;
    ext->als_feat.conn_type    = SNS_CONN_INTEGRATED;
    ext->als_feat.report_state = SNS_RPT_ALL_EVENTS;
    ext->als_feat.power_state  = SNS_PWR_D0_FULL;
    ext->als_feat.sensor_state = SNS_STATE_READY;
    ext->als_feat.interval_ms  = 200U;
    ext->als_feat.sensitivity  = 5U;
    ext->als_host_enabled      = 1L;
    ext->acc_host_enabled      = 1L;
    ext->acc_interval_ms       = 50L;
    ext->gyro_interval_ms      = 50L;
    ext->display_off           = 0L;
    ext->disp_seen_on          = 0L;

    ext->acc_feat              = ext->als_feat;
    ext->acc_feat.report_id    = 2U;
    ext->acc_feat.interval_ms  = 50U;
    ext->acc_feat.sensitivity  = 10U;

    ext->gyro_feat             = ext->als_feat;
    ext->gyro_feat.report_id   = 3U;
    /* HID Sensor idle default: No Events until SensorsHidClassDriver/WinRT subscribes via
     * SET_FEATURE report 3.  This keeps Gyro callbacks from competing with Accel (Auto-Rotation)
     * and ALS (adaptive brightness) for shared HID read IRPs before the host asks for Gyro. */
    ext->gyro_feat.report_state = SNS_RPT_NO_EVENTS;
    ext->gyro_feat.interval_ms = 50U;
    ext->gyro_feat.sensitivity = 10U;
    ext->gyro_host_enabled     = 0L;

    ext->als_lux               = 180U;
    {
        /* Before live ADSP accel arrives (acc_live == FALSE), report the native landscape
         * upright gravity vector (0, -1000, 0) so Windows SDO immediately selects Landscape.
         * The old FaceUp default (0, 0, -1000) makes SDO hold whatever stale rotation is
         * current (e.g. portrait left over from earlier bad data or a previous boot). */
        int16_t init_mg[3] = { 0, -1000, 0 };
        ext->accel_packed = qsh_accel_pack(init_mg);
    }
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID SensorUnload(PDRIVER_OBJECT Drv) { (void)Drv; }

NTSTATUS DriverEntry(PDRIVER_OBJECT Drv, PUNICODE_STRING RegPath) {
    Drv->DriverUnload = SensorUnload;
    Drv->DriverExtension->AddDevice = SensorAddDevice;
    for (int i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) Drv->MajorFunction[i] = SensorPassThrough;
    Drv->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = SensorInternalIoctl;
    Drv->MajorFunction[IRP_MJ_POWER] = SensorPower;
    Drv->MajorFunction[IRP_MJ_PNP] = SensorPnp;

    HID_MINIDRIVER_REGISTRATION reg;
    for (size_t i = 0; i < sizeof(reg); i++) ((uint8_t *)&reg)[i] = 0;
    reg.Revision = 1U;
    reg.DriverObject = Drv;
    reg.RegistryPath = RegPath;
    reg.DeviceExtensionSize = sizeof(SENSOR_EXT);
    reg.DevicesArePolled = FALSE;
    return HidRegisterMinidriver(&reg);
}
