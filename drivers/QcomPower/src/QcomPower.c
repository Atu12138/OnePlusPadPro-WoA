/*
 * QcomPower.c - Mainline-grade Windows 11 ARM64 Battery Miniclass Driver
 * for OnePlus Pad Pro (OPD2404 / SM8650, BLPA83 9510 mAh / 36,994 mWh pack).
 *
 * Implements:
 *   - Real Windows battc.sys + wmilib.sys Battery Miniclass ABI (CAD.sys 0x2B safe).
 *   - Live mainline OPD2404 ADSP battmgr telemetry (dual fuel gauge aggregated
 *     SoC, pack voltage/current with 1S/2S handling, charge counter, USB
 *     voltage/current/adapter_type/charge_type) delivered over kernel callback
 *     \Callback\WinShengBattmgr from CaihongAdspOtg's shared ADSP SMEM GLink
 *     PMIC_RTR_ADSP_APPS transport (zero FIFO contention).
 *   - Proper WDM IRP_MJ_POWER (PoStartNextPowerIrp + PoCallDriver) + RemoveLock/StopLock.
 *   - Write-through diagnostic log at C:\Users\Public\winsheng_pwr.log.
 */
#include <stdint.h>
#include <stddef.h>

#define QCOMPOWER_VERSION "2.6.5.0"

/* v2.6.5.0: CIE 1931 L* perceptually linear backlight curve (CaihongBacklightCurve.h). */

/* ============================================================================
 * v2.6.4.0: Zero-GPT PMK8550 SDAM2 boot-target mailbox (vendor IOCTL).
 *
 * Windows one-click switch writes one of three strictly whitelisted 32-bit
 * magics to PMK8550 SDAM2 (PPID 0x085) bytes 0x70..0x73 through the SM8650
 * SPMI Arbiter v7 EXT_WRITEL/EXT_READL channel protocol, verifies readback,
 * and returns the readback value to user mode:
 *   0x00000000             clear -> normal Sharky Boot Menu
 *   0x594B4853 ("SHKY")    direct ColorOS 16 boot (BootShim.Dualboot.S consumes)
 *   0x4D4B4853 ("SHKM")    one-shot direct macOS 27 boot (CaihongAutoBoot.c consumes)
 *
 * Only this APID's 4 KiB SPMI channel page and 4 KiB observer page are mapped
 * (never the 4 MiB CHNLS / 0x8000 OBSRVR window). Runs at PASSIVE_LEVEL.
 * The pure helpers below are OS-independent and compiled verbatim by the
 * host ASan+UBSan test (tests/test_qcompower_boot_target_host.c) with
 * -DQCOMPOWER_BOOT_TARGET_HOST_TEST.
 * ========================================================================== */
#define IOCTL_CAIHONG_SET_BOOT_TARGET 0x0029A408u /* FILE_DEVICE_BATTERY=0x29, FILE_WRITE_ACCESS, func 0x902, METHOD_BUFFERED */

#define CAIHONG_BOOT_TARGET_MENU    0x00000000u /* clear -> Sharky Boot Menu */
#define CAIHONG_BOOT_TARGET_ANDROID 0x594B4853u /* "SHKY" (LE bytes 53 48 4B 59) -> ColorOS 16 */
#define CAIHONG_BOOT_TARGET_MACOS   0x4D4B4853u /* "SHKM" (LE bytes 53 48 4B 4D) -> macOS 27 one-shot */

/* SM8650 SPMI Arbiter v7 physical windows (verified on OPD2404). */
#define QP_SPMI_PA_CORE        0x0C400000ULL
#define QP_SPMI_PA_CNFG        0x0C42D000ULL
#define QP_SPMI_PA_OBSRVR      0x0C440000ULL
#define QP_SPMI_PA_CHNLS       0x0C500000ULL
#define QP_SPMI_CORE_LEN       0x3000u
#define QP_SPMI_CNFG_LEN       0x1000u
#define QP_SPMI_PAGE_LEN       0x1000u
#define QP_SPMI_FEATURES_OFF   0x0004u
#define QP_SPMI_APID_MAP_OFF   0x2000u
#define QP_SPMI_OBS_STRIDE     0x0020u
#define QP_SPMI_CHN_STRIDE     0x1000u
#define QP_SPMI_CNFG_OWNER_OFF 0x0000u
#define QP_SPMI_CMD_OFF        0x0000u
#define QP_SPMI_STATUS_OFF     0x0008u
#define QP_SPMI_WDATA0_OFF     0x0010u
#define QP_SPMI_RDATA0_OFF     0x0018u
#define QP_SPMI_STATUS_DONE    0x00000001u
#define QP_SPMI_STATUS_ERR     0x0000000Eu
#define QP_SPMI_VER_MIN        0x70000000u
#define QP_SPMI_VER_MAX        0x80000000u
#define QP_SPMI_SDAM2_PPID     0x085u
#define QP_SPMI_SDAM2_CELL     0x70u
#ifndef QP_SPMI_POLLS
#define QP_SPMI_POLLS          1000u
#endif
#define QP_SPMI_CMD_WRITEL(cell) ((((uint32_t)(cell)) << 4) | 3u)
#define QP_SPMI_CMD_READL(cell)  ((1u << 27) | (((uint32_t)(cell)) << 4) | 3u)

#if defined(QCOMPOWER_BOOT_TARGET_HOST_TEST)
extern uint32_t QpHostMmioRead32(const volatile uint32_t *addr);
extern void     QpHostMmioWrite32(volatile uint32_t *addr, uint32_t value);
extern void     QpHostSpmiStall(uint32_t microseconds);
#define QP_MMIO_R32(p)    QpHostMmioRead32(p)
#define QP_MMIO_W32(p, v) QpHostMmioWrite32((p), (v))
#define QP_SPMI_STALL(us) QpHostSpmiStall(us)
#else
__declspec(dllimport) void KeStallExecutionProcessor(uint32_t MicroSeconds);
#define QP_MMIO_R32(p)    (*(p))
#define QP_MMIO_W32(p, v) (*(p) = (v))
#define QP_SPMI_STALL(us) KeStallExecutionProcessor(us)
#endif

static int qp_boot_target_valid(uint32_t magic) {
    return magic == CAIHONG_BOOT_TARGET_MENU ||
           magic == CAIHONG_BOOT_TARGET_ANDROID ||
           magic == CAIHONG_BOOT_TARGET_MACOS;
}

static int qp_spmi_wait_done(volatile uint32_t *page, uint32_t ch_off) {
    uint32_t n;
    for (n = 0u; n < QP_SPMI_POLLS; ++n) {
        uint32_t st = QP_MMIO_R32(page + ((ch_off + QP_SPMI_STATUS_OFF) >> 2));
        if (st & QP_SPMI_STATUS_DONE) {
            return (st & QP_SPMI_STATUS_ERR) ? 2 : 0;
        }
        QP_SPMI_STALL(5u);
    }
    return 1;
}

/* Locate the EE0-owned APID serving `ppid` (SPMI Arbiter v7 APID map + CNFG owner). */
static int qp_spmi_find_ee0_apid(volatile uint32_t *core, volatile uint32_t *cnfg,
                                 uint32_t ppid, uint32_t *out_apid) {
    uint32_t version = QP_MMIO_R32(core);
    uint32_t apids;
    uint32_t i;
    if (version < QP_SPMI_VER_MIN || version >= QP_SPMI_VER_MAX) return 1;
    apids = QP_MMIO_R32(core + (QP_SPMI_FEATURES_OFF >> 2)) & 0x7FFu;
    if (apids == 0u || apids > 1024u) return 2;
    for (i = 0u; i < apids; ++i) {
        uint32_t map = QP_MMIO_R32(core + ((QP_SPMI_APID_MAP_OFF + 4u * i) >> 2));
        uint32_t owner;
        if (map == 0u || ((map >> 8) & 0xFFFu) != ppid) continue;
        owner = QP_MMIO_R32(cnfg + ((QP_SPMI_CNFG_OWNER_OFF + 4u * i) >> 2)) & 7u;
        if (owner == 0u) { /* EE0 (APSS/HLOS) must own the mailbox APID. */
            *out_apid = i;
            return 0;
        }
    }
    return 3;
}

static int qp_spmi_write32(volatile uint32_t *chn_page, uint32_t ch_off, uint8_t cell, uint32_t value) {
    QP_MMIO_W32(chn_page + ((ch_off + QP_SPMI_WDATA0_OFF) >> 2), value);
    QP_MMIO_W32(chn_page + ((ch_off + QP_SPMI_CMD_OFF) >> 2), QP_SPMI_CMD_WRITEL(cell));
    return qp_spmi_wait_done(chn_page, ch_off);
}

static int qp_spmi_read32(volatile uint32_t *obs_page, uint32_t obs_off, uint8_t cell, uint32_t *value) {
    int rc;
    QP_MMIO_W32(obs_page + ((obs_off + QP_SPMI_CMD_OFF) >> 2), QP_SPMI_CMD_READL(cell));
    rc = qp_spmi_wait_done(obs_page, obs_off);
    if (rc != 0) return rc;
    *value = QP_MMIO_R32(obs_page + ((obs_off + QP_SPMI_RDATA0_OFF) >> 2));
    return 0;
}

/* Whitelist check + EXT_WRITEL(4B) -> STATUS poll -> EXT_READL(4B) readback verify. */
static int qp_sdam2_write_readback(volatile uint32_t *obs_page, uint32_t obs_off,
                                   volatile uint32_t *chn_page, uint32_t cell,
                                   uint32_t value, uint32_t *readback) {
    int rc;
    *readback = 0u;
    if (!qp_boot_target_valid(value)) return 90;
    rc = qp_spmi_write32(chn_page, 0u, (uint8_t)cell, value);
    if (rc != 0) return 10 + rc;
    rc = qp_spmi_read32(obs_page, obs_off, (uint8_t)cell, readback);
    if (rc != 0) return 20 + rc;
    return (*readback == value) ? 0 : 30;
}

/* ======================= end host-testable pure helpers ==================== */

#if !defined(QCOMPOWER_BOOT_TARGET_HOST_TEST)
#include "winsheng_battmgr_ipc.h"
#include "qcompower_rate.h"
#include "CaihongBacklightIpc.h"
#include "qcompower_fc_policy.h"

extern void CaihongAdspOtgStart(volatile int32_t *stopping);
extern void CaihongAdspOtgStop(void);
extern void CaihongAdspOtgGetChargeLimit(uint32_t *active, uint32_t *bypass_once, uint32_t *pct);
extern void CaihongAdspOtgGetChargeLimitEnable(uint32_t *enable, uint32_t *bypass_once);
extern void CaihongBacklightStart(void *fdo);
extern void CaihongBacklightStop(void);
extern int32_t CaihongBacklightHandleIoctl(CAIHONG_BL_REQ *req);

typedef int32_t  NTSTATUS;
typedef uint8_t  BOOLEAN, UCHAR, KIRQL;
typedef int8_t   CHAR;
typedef uint16_t USHORT, WCHAR;
typedef int16_t  CSHORT;
typedef uint32_t ULONG, *PULONG;
typedef int32_t  LONG;
typedef uint64_t ULONGLONG, ULONG_PTR, SIZE_T;
typedef int64_t  LONGLONG;
typedef void     VOID, *PVOID, *HANDLE;
typedef const uint16_t *PCWSTR;

#define FALSE 0
#define TRUE  1
#define NT_SUCCESS(s)                   ((NTSTATUS)(s) >= 0)
#define STATUS_SUCCESS                  ((NTSTATUS)0x00000000L)
#define STATUS_PENDING                  ((NTSTATUS)0x00000103L)
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#define STATUS_UNSUCCESSFUL             ((NTSTATUS)0xC0000001L)
#define STATUS_NOT_SUPPORTED            ((NTSTATUS)0xC00000BBL)
#define STATUS_INVALID_PARAMETER        ((NTSTATUS)0xC000000DL)
#define STATUS_INVALID_DEVICE_REQUEST   ((NTSTATUS)0xC0000010L)
#define STATUS_BUFFER_TOO_SMALL         ((NTSTATUS)0xC0000023L)
#define STATUS_NO_SUCH_DEVICE           ((NTSTATUS)0xC000000EL)
#define STATUS_DELETE_PENDING           ((NTSTATUS)0xC0000056L)
#define STATUS_WMI_GUID_NOT_FOUND       ((NTSTATUS)0xC0000295L)

#define IRP_MJ_CREATE                   0x00u
#define IRP_MJ_CLOSE                    0x02u
#define IRP_MJ_DEVICE_CONTROL           0x0Eu
#define IRP_MJ_POWER                    0x16u
#define IRP_MJ_SYSTEM_CONTROL           0x17u
#define IRP_MJ_PNP                      0x1Bu
#define IRP_MJ_MAXIMUM_FUNCTION         0x1Bu
#define IRP_MN_START_DEVICE             0x00u
#define IRP_MN_QUERY_REMOVE_DEVICE      0x01u
#define IRP_MN_REMOVE_DEVICE            0x02u
#define IRP_MN_CANCEL_REMOVE_DEVICE     0x03u
#define IRP_MN_STOP_DEVICE              0x04u
#define IRP_MN_QUERY_STOP_DEVICE        0x05u
#define IRP_MN_CANCEL_STOP_DEVICE       0x06u
#define IRP_MN_SURPRISE_REMOVAL         0x17u
#define IRP_MN_SET_POWER                0x02u

#define FILE_DEVICE_BATTERY             0x00000029u
#define IOCTL_SHENG_CHARGE_MODE          0x0029A400u /* write access, vendor function 0x900, buffered */
#define FILE_DEVICE_SECURE_OPEN         0x00000100u
#define DO_BUFFERED_IO                  0x00000004u
#define DO_DEVICE_INITIALIZING          0x00000080u
#define DO_POWER_PAGABLE                0x00002000u
#define IO_NO_INCREMENT                 0
#define NotificationEvent               0
#define SynchronizationEvent            1
#define Executive                       0
#define KernelMode                      0
#define MmNonCached                     0
#define WMIREG_ACTION_REGISTER          1u
#define WMIREG_ACTION_DEREGISTER        2u
#define WMIREG_FLAG_INSTANCE_PDO        0x00000020u
#define OBJ_PERMANENT                   0x00000010u
#define OBJ_CASE_INSENSITIVE            0x00000040u
#define OBJ_KERNEL_HANDLE               0x00000200u
#define KEY_SET_VALUE                   0x0002u
#define REG_DWORD                       4u

#define BATTERY_TAG_INVALID             0u
#define BATTERY_UNKNOWN_CAPACITY        0xFFFFFFFFu
#define BATTERY_UNKNOWN_VOLTAGE         0xFFFFFFFFu
#define BATTERY_UNKNOWN_TIME            0xFFFFFFFFu
#define BATTERY_UNKNOWN_RATE            ((LONG)0x80000000)
#define BATTERY_SYSTEM_BATTERY          0x80000000u
#define BATTERY_POWER_ON_LINE           0x00000001u
#define BATTERY_DISCHARGING             0x00000002u
#define BATTERY_CHARGING                0x00000004u
#define BATTERY_CRITICAL                0x00000008u

#define PA_SMEM_BASE                    0x81D00000ULL
#define SZ_SMEM                         0x00200000U
#define SMEM_HOST_ADSP                  2U
#define SMEM_SMP2P_ADSP_IN              443U
#define SMEM_GLINK_DESC                 478U

#define SHENG_DESIGN_MV                 3890U
#define SHENG_DESIGN_MAH                9510U
#define SHENG_DESIGN_MWH                36994U

typedef struct _LARGE_INTEGER { LONGLONG QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef LARGE_INTEGER PHYSICAL_ADDRESS;

typedef struct _UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    ULONG  _pad;
    WCHAR *Buffer;
} UNICODE_STRING, *PUNICODE_STRING;
_Static_assert(sizeof(UNICODE_STRING) == 16, "UNICODE_STRING size");

typedef struct __attribute__((aligned(8))) _KEVENT {
    ULONGLONG Opaque[4];
} KEVENT, *PKEVENT;
_Static_assert(sizeof(KEVENT) == 32, "KEVENT size");

typedef struct __attribute__((aligned(8))) _IO_REMOVE_LOCK {
    ULONGLONG Opaque[4];
} IO_REMOVE_LOCK, *PIO_REMOVE_LOCK;
_Static_assert(sizeof(IO_REMOVE_LOCK) == 32, "IO_REMOVE_LOCK size");

typedef struct _IO_STATUS_BLOCK {
    union { NTSTATUS Status; PVOID Pointer; };
    ULONG_PTR Information;
} IO_STATUS_BLOCK, *PIO_STATUS_BLOCK;
_Static_assert(sizeof(IO_STATUS_BLOCK) == 16, "IO_STATUS_BLOCK size");

typedef struct _OBJECT_ATTRIBUTES {
    ULONG Length, _pad0;
    HANDLE RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG Attributes, _pad1;
    PVOID SecurityDescriptor, SecurityQualityOfService;
} OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;
_Static_assert(sizeof(OBJECT_ATTRIBUTES) == 48, "OBJECT_ATTRIBUTES size");

typedef struct _DRIVER_OBJECT DRIVER_OBJECT, *PDRIVER_OBJECT;
typedef struct _DEVICE_OBJECT DEVICE_OBJECT, *PDEVICE_OBJECT;
__declspec(dllimport) NTSTATUS IoCreateSymbolicLink(PUNICODE_STRING SymbolicLinkName, PUNICODE_STRING DeviceName);
__declspec(dllimport) NTSTATUS IoDeleteSymbolicLink(PUNICODE_STRING SymbolicLinkName);
static PDRIVER_OBJECT g_PwrDriver = NULL;
static PDEVICE_OBJECT g_BlControlDev = NULL;
typedef struct _IRP IRP, *PIRP;
typedef struct _IO_STACK_LOCATION IO_STACK_LOCATION, *PIO_STACK_LOCATION;
typedef NTSTATUS (*PDRIVER_DISPATCH)(PDEVICE_OBJECT, PIRP);
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(PDRIVER_OBJECT, PDEVICE_OBJECT);
typedef VOID     (*PDRIVER_UNLOAD)(PDRIVER_OBJECT);
typedef NTSTATUS (*PIO_COMPLETION_ROUTINE)(PDEVICE_OBJECT, PIRP, PVOID);
typedef VOID     (*PKSTART_ROUTINE)(PVOID);

typedef struct _DRIVER_EXTENSION {
    PDRIVER_OBJECT DriverObject;
    PDRIVER_ADD_DEVICE AddDevice;
    ULONG Count, _pad;
    UNICODE_STRING ServiceKeyName;
} DRIVER_EXTENSION, *PDRIVER_EXTENSION;

struct _DRIVER_OBJECT {
    CSHORT Type, Size;
    ULONG _pad0;
    PDEVICE_OBJECT DeviceObject;
    ULONG Flags, _pad1;
    PVOID DriverStart;
    ULONG DriverSize, _pad2;
    PVOID DriverSection;
    PDRIVER_EXTENSION DriverExtension;
    UNICODE_STRING DriverName;
    PUNICODE_STRING HardwareDatabase;
    PVOID FastIoDispatch;
    PVOID DriverInit;
    PVOID DriverStartIo;
    PDRIVER_UNLOAD DriverUnload;
    PDRIVER_DISPATCH MajorFunction[IRP_MJ_MAXIMUM_FUNCTION + 1];
};
_Static_assert(offsetof(DRIVER_OBJECT, DriverExtension) == 0x30, "DriverExtension off");
_Static_assert(offsetof(DRIVER_OBJECT, DriverUnload) == 0x68, "DriverUnload off");
_Static_assert(offsetof(DRIVER_OBJECT, MajorFunction) == 0x70, "MajorFunction off");

struct _DEVICE_OBJECT {
    UCHAR _pad0[0x30];
    ULONG Flags;
    ULONG Characteristics;
    PVOID Vpb;
    PVOID DeviceExtension;
};
_Static_assert(offsetof(DEVICE_OBJECT, Flags) == 0x30, "DO.Flags off");
_Static_assert(offsetof(DEVICE_OBJECT, DeviceExtension) == 0x40, "DO.DeviceExtension off");

struct _IO_STACK_LOCATION {
    UCHAR MajorFunction, MinorFunction, Flags, Control;
    ULONG _pad0;
    union {
        struct { ULONG OutputBufferLength, _p0, InputBufferLength, _p1, IoControlCode, _p2; PVOID Type3InputBuffer; } DeviceIoControl;
        UCHAR RawParams[32];
    } Parameters;
    PDEVICE_OBJECT DeviceObject;
    PVOID FileObject;
    PIO_COMPLETION_ROUTINE CompletionRoutine;
    PVOID Context;
};
_Static_assert(sizeof(IO_STACK_LOCATION) == 0x48, "IO_STACK_LOCATION size");

struct _IRP {
    UCHAR           _pad0[0x18];
    PVOID           SystemBuffer;
    UCHAR           _pad1[0x10];
    IO_STATUS_BLOCK IoStatus;
    CHAR            RequestorMode;
    BOOLEAN         PendingReturned;
    CHAR            StackCount;
    CHAR            CurrentLocation;
    BOOLEAN         Cancel;
    KIRQL           CancelIrql;
    UCHAR           _pad2[0x22];
    PVOID           CancelRoutine;
    PVOID           UserBuffer;
    UCHAR           _pad3[0x40];
    PIO_STACK_LOCATION CurrentStackLocation;
};
_Static_assert(offsetof(IRP, IoStatus) == 0x30, "IRP.IoStatus off");
_Static_assert(offsetof(IRP, CurrentLocation) == 0x43, "IRP.CurrentLocation off");
_Static_assert(offsetof(IRP, CurrentStackLocation) == 0xB8, "IRP.CurrentStackLocation off");

typedef enum _BATTERY_QUERY_INFORMATION_LEVEL {
    BatteryInformation = 0,
    BatteryGranularityInformation = 1,
    BatteryTemperature = 2,
    BatteryEstimatedTime = 3,
    BatteryDeviceName = 4,
    BatteryManufactureDate = 5,
    BatteryManufactureName = 6,
    BatteryUniqueID = 7,
    BatterySerialNumber = 8
} BATTERY_QUERY_INFORMATION_LEVEL;

typedef enum _BATTERY_SET_INFORMATION_LEVEL {
    BatteryCriticalBias = 0,
    BatteryCharge = 1,
    BatteryDischarge = 2
} BATTERY_SET_INFORMATION_LEVEL;

typedef struct _BATTERY_INFORMATION {
    ULONG Capabilities;
    UCHAR Technology;
    UCHAR Reserved[3];
    UCHAR Chemistry[4];
    ULONG DesignedCapacity;
    ULONG FullChargedCapacity;
    ULONG DefaultAlert1;
    ULONG DefaultAlert2;
    ULONG CriticalBias;
    ULONG CycleCount;
} BATTERY_INFORMATION;
_Static_assert(sizeof(BATTERY_INFORMATION) == 36, "BATTERY_INFORMATION size");

typedef struct _BATTERY_REPORTING_SCALE {
    ULONG Granularity;
    ULONG Capacity;
} BATTERY_REPORTING_SCALE;

typedef struct _BATTERY_STATUS {
    ULONG PowerState;
    ULONG Capacity;
    ULONG Voltage;
    LONG  Rate;
} BATTERY_STATUS, *PBATTERY_STATUS;

typedef struct _BATTERY_NOTIFY {
    ULONG PowerState;
    ULONG LowCapacity;
    ULONG HighCapacity;
} BATTERY_NOTIFY, *PBATTERY_NOTIFY;

typedef NTSTATUS (*PBCLASS_QUERY_TAG)(PVOID, PULONG);
typedef NTSTATUS (*PBCLASS_QUERY_INFORMATION)(PVOID, ULONG, BATTERY_QUERY_INFORMATION_LEVEL, LONG, PVOID, ULONG, PULONG);
typedef NTSTATUS (*PBCLASS_SET_INFORMATION)(PVOID, ULONG, BATTERY_SET_INFORMATION_LEVEL, PVOID);
typedef NTSTATUS (*PBCLASS_QUERY_STATUS)(PVOID, ULONG, PBATTERY_STATUS);
typedef NTSTATUS (*PBCLASS_SET_STATUS_NOTIFY)(PVOID, ULONG, PBATTERY_NOTIFY);
typedef NTSTATUS (*PBCLASS_DISABLE_STATUS_NOTIFY)(PVOID);

typedef struct _BATTERY_MINIPORT_INFO_V1_1 {
    USHORT MajorVersion, MinorVersion;
    ULONG  _pad0;
    PVOID  Context;
    PBCLASS_QUERY_TAG             QueryTag;
    PBCLASS_QUERY_INFORMATION     QueryInformation;
    PBCLASS_SET_INFORMATION       SetInformation;
    PBCLASS_QUERY_STATUS          QueryStatus;
    PBCLASS_SET_STATUS_NOTIFY     SetStatusNotify;
    PBCLASS_DISABLE_STATUS_NOTIFY DisableStatusNotify;
    PDEVICE_OBJECT                Pdo;
    PUNICODE_STRING               DeviceName;
    PDEVICE_OBJECT                Fdo;
} BATTERY_MINIPORT_INFO_V1_1, *PBATTERY_MINIPORT_INFO_V1_1;
_Static_assert(sizeof(BATTERY_MINIPORT_INFO_V1_1) == 0x58, "BATTERY_MINIPORT_INFO_V1_1 size");

typedef enum _SYSCTL_IRP_DISPOSITION {
    IrpProcessed = 0, IrpNotCompleted = 1, IrpNotWmi = 2, IrpForward = 3
} SYSCTL_IRP_DISPOSITION, *PSYSCTL_IRP_DISPOSITION;

typedef NTSTATUS (*PWMI_QUERY_REGINFO)(PDEVICE_OBJECT, ULONG *, PUNICODE_STRING, PUNICODE_STRING *, PUNICODE_STRING, PDEVICE_OBJECT *);
typedef NTSTATUS (*PWMI_QUERY_DATABLOCK)(PDEVICE_OBJECT, PIRP, ULONG, ULONG, ULONG, ULONG *, ULONG, UCHAR *);

typedef struct _WMILIB_CONTEXT {
    ULONG GuidCount, _pad;
    PVOID GuidList;
    PWMI_QUERY_REGINFO   QueryWmiRegInfo;
    PWMI_QUERY_DATABLOCK QueryWmiDataBlock;
    PVOID SetWmiDataBlock, SetWmiDataItem, ExecuteWmiMethod, WmiFunctionControl;
} WMILIB_CONTEXT, *PWMILIB_CONTEXT;
_Static_assert(sizeof(WMILIB_CONTEXT) == 0x40, "WMILIB_CONTEXT size");

__declspec(dllimport) PVOID    MmMapIoSpace(PHYSICAL_ADDRESS pa, SIZE_T len, ULONG cache);
__declspec(dllimport) VOID     MmUnmapIoSpace(PVOID va, SIZE_T len);
__declspec(dllimport) NTSTATUS IoCreateDevice(PDRIVER_OBJECT, ULONG, PUNICODE_STRING, ULONG, ULONG, BOOLEAN, PDEVICE_OBJECT *);
__declspec(dllimport) VOID     IoDeleteDevice(PDEVICE_OBJECT);
__declspec(dllimport) PDEVICE_OBJECT IoAttachDeviceToDeviceStack(PDEVICE_OBJECT, PDEVICE_OBJECT);
__declspec(dllimport) VOID     IoDetachDevice(PDEVICE_OBJECT);
__declspec(dllimport) NTSTATUS IofCallDriver(PDEVICE_OBJECT, PIRP);
__declspec(dllimport) VOID     IofCompleteRequest(PIRP, CHAR);
__declspec(dllimport) NTSTATUS PoCallDriver(PDEVICE_OBJECT, PIRP);
__declspec(dllimport) VOID     PoStartNextPowerIrp(PIRP);
__declspec(dllimport) VOID     KeInitializeEvent(PKEVENT, ULONG, BOOLEAN);
__declspec(dllimport) LONG     KeSetEvent(PKEVENT, LONG, BOOLEAN);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID, ULONG, CHAR, BOOLEAN, PLARGE_INTEGER);
__declspec(dllimport) LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *, ULONG, POBJECT_ATTRIBUTES, HANDLE, PVOID, PKSTART_ROUTINE, PVOID);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE, ULONG, PVOID, CHAR, PVOID *, PVOID);
__declspec(dllimport) VOID     ObfDereferenceObject(PVOID);
__declspec(dllimport) VOID     IoInitializeRemoveLockEx(PIO_REMOVE_LOCK, ULONG, ULONG, ULONG, ULONG);
__declspec(dllimport) NTSTATUS IoAcquireRemoveLockEx(PIO_REMOVE_LOCK, PVOID, const char *, ULONG, ULONG);
__declspec(dllimport) VOID     IoReleaseRemoveLockEx(PIO_REMOVE_LOCK, PVOID, ULONG);
__declspec(dllimport) VOID     IoReleaseRemoveLockAndWaitEx(PIO_REMOVE_LOCK, PVOID, ULONG);
__declspec(dllimport) NTSTATUS IoWMIRegistrationControl(PDEVICE_OBJECT, ULONG);
__declspec(dllimport) VOID     RtlInitUnicodeString(PUNICODE_STRING, PCWSTR);
typedef VOID (*PCALLBACK_FUNCTION)(PVOID CallbackContext, PVOID Argument1, PVOID Argument2);
__declspec(dllimport) VOID     KeInitializeSpinLock(ULONGLONG *);
__declspec(dllimport) KIRQL    KeAcquireSpinLockRaiseToDpc(ULONGLONG *);
__declspec(dllimport) VOID     KeReleaseSpinLock(ULONGLONG *, KIRQL);
__declspec(dllimport) NTSTATUS ExCreateCallback(PVOID *, POBJECT_ATTRIBUTES, BOOLEAN, BOOLEAN);
__declspec(dllimport) PVOID    ExRegisterCallback(PVOID, PCALLBACK_FUNCTION, PVOID);
__declspec(dllimport) VOID     ExUnregisterCallback(PVOID);
__declspec(dllimport) VOID     ExNotifyCallback(PVOID, PVOID, PVOID);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *, ULONG, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID, ULONG, PLARGE_INTEGER, ULONG *);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE);
__declspec(dllimport) NTSTATUS ZwCreateKey(HANDLE *, ULONG, POBJECT_ATTRIBUTES, ULONG, PUNICODE_STRING, ULONG, PULONG);
__declspec(dllimport) NTSTATUS ZwSetValueKey(HANDLE, PUNICODE_STRING, ULONG, ULONG, PVOID, ULONG);

/* v2.6.2.0 Win11 26100 native Smart Charging indicator: verified 8-byte
 * BATTERY_UPDATE_DATA payload consumed by battc.sys!BatteryClassUpdateData.
 * Version must be 1; Flags bit 0 = ChargeLimitState (0 = off, 1 = limiting). */
typedef struct _QCOM_BATTERY_UPDATE_DATA {
    ULONG Version;
    ULONG Flags;
} QCOM_BATTERY_UPDATE_DATA;
_Static_assert(sizeof(QCOM_BATTERY_UPDATE_DATA) == 8, "QCOM_BATTERY_UPDATE_DATA must be 8 bytes");
#define QCOM_BATTERY_UPDATE_VERSION      1u
#define QCOM_BATTERY_FLAG_CHARGE_LIMIT   0x00000001u

__declspec(dllimport) NTSTATUS BatteryClassInitializeDevice(PBATTERY_MINIPORT_INFO_V1_1, PVOID *);
__declspec(dllimport) NTSTATUS BatteryClassUpdateData(PVOID, QCOM_BATTERY_UPDATE_DATA *);
__declspec(dllimport) NTSTATUS BatteryClassUnload(PVOID);
__declspec(dllimport) NTSTATUS BatteryClassIoctl(PVOID, PIRP);
__declspec(dllimport) NTSTATUS BatteryClassStatusNotify(PVOID);
__declspec(dllimport) NTSTATUS BatteryClassSystemControl(PVOID, PWMILIB_CONTEXT, PDEVICE_OBJECT, PIRP, PSYSCTL_IRP_DISPOSITION);
__declspec(dllimport) NTSTATUS BatteryClassQueryWmiDataBlock(PVOID, PDEVICE_OBJECT, PIRP, ULONG, ULONG *, ULONG, UCHAR *);
__declspec(dllimport) NTSTATUS WmiCompleteRequest(PDEVICE_OBJECT, PIRP, NTSTATUS, ULONG, CHAR);

static void mem_zero(void *p, size_t n) { uint8_t *b = (uint8_t *)p; for (size_t i = 0; i < n; i++) b[i] = 0; }
static void mem_copy(void *d, const void *s, size_t n) { uint8_t *a = (uint8_t *)d; const uint8_t *b = (const uint8_t *)s; for (size_t i = 0; i < n; i++) a[i] = b[i]; }

#ifndef QCOMPWR_VERBOSE_LOG
#define QCOMPWR_VERBOSE_LOG 0
#endif

static void pwr_log(const char *msg) {
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, L"\\??\\C:\\Users\\Public\\winsheng_pwr.log");
    OBJECT_ATTRIBUTES oa;
    mem_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    if (!NT_SUCCESS(ZwCreateFile(&h, 0x00100004u, &oa, &iosb, NULL, 0x80u, 3u, 3u, 0x22u, NULL, 0))) {
        return;
    }
    ULONG len = 0;
    while (msg[len]) len++;
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, (PVOID)msg, len, NULL, NULL);
    ZwClose(h);
}

static void pwr_log_hex(const char *label, uint32_t v0, uint32_t v1) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[128];
    size_t p = 0;
    while (label[p] && p < 80) { buf[p] = label[p]; p++; }
    buf[p++] = ' '; buf[p++] = '0'; buf[p++] = 'x';
    for (int s = 28; s >= 0; s -= 4) buf[p++] = hex[(v0 >> s) & 0xFu];
    buf[p++] = ' '; buf[p++] = '0'; buf[p++] = 'x';
    for (int s = 28; s >= 0; s -= 4) buf[p++] = hex[(v1 >> s) & 0xFu];
    buf[p++] = '\r'; buf[p++] = '\n'; buf[p] = 0;
    pwr_log(buf);
}

static inline void IoSkipStack(PIRP irp) {
    irp->CurrentLocation++;
    irp->CurrentStackLocation++;
}

static inline void IoCopyStackToNext(PIRP irp) {
    PIO_STACK_LOCATION cur = irp->CurrentStackLocation;
    PIO_STACK_LOCATION nxt = cur - 1;
    nxt->MajorFunction = cur->MajorFunction;
    nxt->MinorFunction = cur->MinorFunction;
    nxt->Flags         = cur->Flags;
    nxt->Control       = 0;
    mem_copy(&nxt->Parameters, &cur->Parameters, sizeof(cur->Parameters));
    nxt->FileObject    = cur->FileObject;
}

static size_t pwr_append_str(char *dst, size_t pos, size_t cap, const char *s) {
    while (*s && pos + 1U < cap) dst[pos++] = *s++;
    dst[pos] = 0;
    return pos;
}

static size_t pwr_append_u32(char *dst, size_t pos, size_t cap, uint32_t v) {
    char tmp[16];
    size_t n = 0U;
    if (v == 0U) { tmp[n++] = '0'; }
    else { while (v > 0U && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10U)); v /= 10U; } }
    while (n > 0U && pos + 1U < cap) dst[pos++] = tmp[--n];
    dst[pos] = 0;
    return pos;
}

static size_t pwr_append_i32(char *dst, size_t pos, size_t cap, int32_t v) {
    if (v < 0) {
        if (pos + 1U < cap) dst[pos++] = '-';
        uint32_t mag = (uint32_t)(-(int64_t)v);
        return pwr_append_u32(dst, pos, cap, mag);
    }
    return pwr_append_u32(dst, pos, cap, (uint32_t)v);
}

static void pwr_log_snapshot(const WINSHENG_BATTMGR_SNAPSHOT *snap, ULONG pwrState, ULONG remMwh, ULONG fullMwh, LONG rateMw) {
    char buf[384];
    size_t p = 0U;
    uint32_t usbMw = 0U;
    if (snap->ValidMask & WINSHENG_BM_VALID_USB) {
        usbMw = (uint32_t)(((uint64_t)snap->UsbVoltageMv * (uint64_t)snap->UsbCurrentMa + 500ULL) / 1000ULL);
    }
    int32_t tWhole = snap->TempC_x100 / 100;
    uint32_t tFrac = (uint32_t)((snap->TempC_x100 >= 0 ? snap->TempC_x100 : -snap->TempC_x100) % 100);
    p = pwr_append_str(buf, p, sizeof(buf), "[BATT] soc=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->Percent);
    p = pwr_append_str(buf, p, sizeof(buf), "% fg1=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->Fg1RmMah);
    p = pwr_append_str(buf, p, sizeof(buf), "/");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->Fg1FccMah);
    p = pwr_append_str(buf, p, sizeof(buf), " fg2=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->Fg2RmMah);
    p = pwr_append_str(buf, p, sizeof(buf), "/");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->Fg2FccMah);
    p = pwr_append_str(buf, p, sizeof(buf), " mwh=");
    p = pwr_append_u32(buf, p, sizeof(buf), remMwh);
    p = pwr_append_str(buf, p, sizeof(buf), "/");
    p = pwr_append_u32(buf, p, sizeof(buf), fullMwh);
    p = pwr_append_str(buf, p, sizeof(buf), " mv=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->VoltageMv);
    p = pwr_append_str(buf, p, sizeof(buf), " ma=");
    p = pwr_append_i32(buf, p, sizeof(buf), snap->CurrentMa);
    p = pwr_append_str(buf, p, sizeof(buf), " mw=");
    p = pwr_append_i32(buf, p, sizeof(buf), rateMw);
    p = pwr_append_str(buf, p, sizeof(buf), " T=");
    p = pwr_append_i32(buf, p, sizeof(buf), tWhole);
    p = pwr_append_str(buf, p, sizeof(buf), ".");
    if (tFrac < 10U) p = pwr_append_str(buf, p, sizeof(buf), "0");
    p = pwr_append_u32(buf, p, sizeof(buf), tFrac);
    p = pwr_append_str(buf, p, sizeof(buf), "C usb=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->UsbOnline);
    p = pwr_append_str(buf, p, sizeof(buf), " uv=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->UsbVoltageMv);
    p = pwr_append_str(buf, p, sizeof(buf), " ua=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->UsbCurrentMa);
    p = pwr_append_str(buf, p, sizeof(buf), " umw=");
    p = pwr_append_u32(buf, p, sizeof(buf), usbMw);
    p = pwr_append_str(buf, p, sizeof(buf), " rt=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->RealType);
    p = pwr_append_str(buf, p, sizeof(buf), " at=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->UsbAdapType);
    p = pwr_append_str(buf, p, sizeof(buf), " ct=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->QuickChargeType);
    p = pwr_append_str(buf, p, sizeof(buf), " pmax=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->PowerMaxW);
    p = pwr_append_str(buf, p, sizeof(buf), "W auth=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->Authentic);
    p = pwr_append_str(buf, p, sizeof(buf), "/");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->SlaveAuthentic);
    p = pwr_append_str(buf, p, sizeof(buf), " pd=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->PdVerified);
    p = pwr_append_str(buf, p, sizeof(buf), " fc=");
    p = pwr_append_u32(buf, p, sizeof(buf), snap->FastchgMode);
    p = pwr_append_str(buf, p, sizeof(buf), " ps=");
    p = pwr_append_u32(buf, p, sizeof(buf), pwrState);
    if (snap->ValidMask & WINSHENG_BM_VALID_HEALTH) {
        p = pwr_append_str(buf, p, sizeof(buf), " hlth=");
        p = pwr_append_u32(buf, p, sizeof(buf), snap->Health);
        p = pwr_append_str(buf, p, sizeof(buf), " soh=");
        p = pwr_append_u32(buf, p, sizeof(buf), snap->SohPercent);
    }
    if ((snap->ValidMask & WINSHENG_BM_VALID_SMART_CHG) || snap->ChargeInhibited) {
        p = pwr_append_str(buf, p, sizeof(buf), " schg=");
        p = pwr_append_u32(buf, p, sizeof(buf), snap->SmartChgRaw);
        p = pwr_append_str(buf, p, sizeof(buf), " inh=");
        p = pwr_append_u32(buf, p, sizeof(buf), snap->ChargeInhibited);
    }
    p = pwr_append_str(buf, p, sizeof(buf), "\r\n");
    pwr_log(buf);
}

typedef struct _PWR_STATE {
    BOOLEAN Valid;
    BOOLEAN HasRealData;
    ULONG   Tag;
    ULONG   PowerState;
    ULONG   DesignedMwh;
    ULONG   FullMwh;
    ULONG   RemainingMwh;
    ULONG   VoltageMv;
    LONG    RateMw;
    ULONG   TempTenthsK;
    ULONG   Cycles;
    ULONG   Percent;
    ULONG   TimeToEmptySec;
    ULONG   LastRealType;
    ULONG   LastChargeType;
    ULONG   LastUsbOnline;
    /* v2.4.0.0 live wattage & fast-charge telemetry (HKLM\...\QcomPower\State) */
    ULONG   UsbVoltageMv;
    ULONG   UsbCurrentMa;
    ULONG   UsbPowerMw;
    LONG    CurrentMa;
    LONG    TempC_x100;
    ULONG   UsbAdapType;
    ULONG   AdapterSubtype;
    ULONG   FastChargeMode;
    ULONG   AppliedIclMa;
    ULONG   TargetIclMa;
    ULONG   AppliedFccMa;
    ULONG   TargetFccMa;
    ULONG   AppliedFvMv;
    ULONG   PdRequestedMv;
    ULONG   QcRequestedMv;
    ULONG   ThermalSuspended;
    ULONG   CollapseCeilingMa;
    ULONG   Sc8547Ready;
    LONG    LastSetRc;
    ULONG   Seq;
    ULONG   PowerMaxW;
} PWR_STATE;

typedef struct _PWR_EXT {
    PDEVICE_OBJECT   Fdo;
    PDEVICE_OBJECT   Pdo;
    PDEVICE_OBJECT   LowerDevice;
    PVOID            ClassData;
    WMILIB_CONTEXT   WmiLibContext;
    BOOLEAN          WmiRegistered;
    BOOLEAN          StopLockInited;
    IO_REMOVE_LOCK   RemoveLock;
    IO_REMOVE_LOCK   StopLock;
    KEVENT           StateLock;
    KEVENT           WakeEvent;
    PVOID            ThreadObj;
    volatile LONG    Stopping;
    PWR_STATE        State;
    BOOLEAN          NotifyArmed;
    BOOLEAN          NotifyFired;
    ULONG            NotifyPowerState;
    ULONG            NotifyLowCap;
    ULONG            NotifyHighCap;
    ULONGLONG        SnapSpinLock;
    WINSHENG_BATTMGR_SNAPSHOT PendingSnap;
    BOOLEAN          PendingSnapValid;
    PVOID            BattCbObj;
    PVOID            BattCbReg;
    PVOID            ReqCbObj;
    ULONGLONG        LastSnapMs;
    BOOLEAN          StaleMarked;
    /* v2.4.0.0 State registry write throttle/change detector */
    BOOLEAN          RegInited;
    ULONGLONG        LastRegWriteMs;
    ULONG            RegLastFastMode;
    ULONG            RegLastThermal;
    ULONG            RegLastSc;
    LONG             RegLastSetRc;
    ULONG            RegLastOnline;
    ULONG            RegLastAppliedIcl;
    ULONG            RegLastPdReq;
    /* v2.5.2.0 battery health charge-limit State change detector */
    ULONG            RegLastClActive;
    ULONG            RegLastClBypassOnce;
    ULONG            RegLastClPct;
    /* v2.6.2.0 Win11 Smart Charging indicator edge detector (0xFFFFFFFF = unset) */
    ULONG            LastSmartChargeFlag;
    /* v2.6.3.0 forced re-assert request: D0 resume (S0ix wake) / USB plug-unplug edge */
    volatile LONG    SmartChargeForce;
} PWR_EXT;

static ULONGLONG pwr_now_ms(VOID) {
    LARGE_INTEGER f, t;
    t = KeQueryPerformanceCounter(&f);
    if (f.QuadPart <= 0) return 0ULL;
    return (ULONGLONG)((t.QuadPart * 1000ULL) / (ULONGLONG)f.QuadPart);
}

/* Runs at IRQL <= DISPATCH_LEVEL when QcomAudio publishes a live ADSP battmgr snapshot.
 * Backward-compatible: accepts both legacy v2 (42 words) and v3 (56 words) senders. */
static VOID OnBattmgrSnapshot(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    PWR_EXT *ext = (PWR_EXT *)CallbackContext;
    const WINSHENG_BATTMGR_SNAPSHOT *snap = (const WINSHENG_BATTMGR_SNAPSHOT *)Argument1;
    (void)Argument2;
    if (!ext || !snap || snap->Magic != WINSHENG_BATTMGR_MAGIC) return;
    if (snap->Version != WINSHENG_BATTMGR_VERSION && snap->Version != 2U) return;
    uint32_t bytes = (snap->Version == 2U) ? (WINSHENG_BATTMGR_V2_WORDS * 4U) : (uint32_t)sizeof(ext->PendingSnap);
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->SnapSpinLock);
    mem_zero(&ext->PendingSnap, sizeof(ext->PendingSnap));
    mem_copy(&ext->PendingSnap, snap, bytes);
    ext->PendingSnap.Version = WINSHENG_BATTMGR_VERSION;
    ext->PendingSnapValid = TRUE;
    KeReleaseSpinLock(&ext->SnapSpinLock, irql);
    KeSetEvent(&ext->WakeEvent, IO_NO_INCREMENT, FALSE);
}

static VOID ApplyBattmgrSnapshot(PWR_EXT *ext, const WINSHENG_BATTMGR_SNAPSHOT *snap, ULONG *logCount) {
    BOOLEAN notify = FALSE;
    BOOLEAN logNow = FALSE;
    ULONG outPs = 0U, outRem = 0U, outFull = 0U;
    LONG outRate = BATTERY_UNKNOWN_RATE;

    KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
    PWR_STATE prev = ext->State;
    BOOLEAN firstReal = !prev.HasRealData;

    uint32_t desMah = (snap->DesignMah >= 4000U && snap->DesignMah <= 20000U) ? snap->DesignMah : SHENG_DESIGN_MAH;
    ULONG desMwh = (ULONG)(((uint64_t)desMah * SHENG_DESIGN_MV + 500ULL) / 1000ULL);

    ULONG fullMwh = prev.FullMwh ? prev.FullMwh : desMwh;
    ULONG remMwh  = prev.RemainingMwh;
    ULONG pct     = (snap->Percent <= 100U) ? snap->Percent : (firstReal ? 50UL : prev.Percent);
    if (prev.HasRealData && prev.Percent <= 100U) {
        /* Limit percentage jump to 5% per snapshot in case the gauge briefly resets */
        if (pct > prev.Percent + 5UL) pct = prev.Percent + 5UL;
        else if (pct + 5UL < prev.Percent) pct = prev.Percent - 5UL;
    }

    if ((snap->ValidMask & WINSHENG_BM_VALID_FG12) &&
        ((uint64_t)snap->Fg1FccMah + (uint64_t)snap->Fg2FccMah) > 0ULL) {
        uint64_t fcc = (uint64_t)snap->Fg1FccMah + (uint64_t)snap->Fg2FccMah;
        uint64_t rm  = (uint64_t)snap->Fg1RmMah  + (uint64_t)snap->Fg2RmMah;
        if (rm > fcc) rm = fcc;
        /* Mainline dual fuel gauge: sum of both cells' FCC/RM. Support uAh (>50000) and mAh. */
        uint64_t fccMah = (fcc > 50000ULL) ? ((fcc + 500ULL) / 1000ULL) : fcc;
        uint64_t rmMah  = (fcc > 50000ULL) ? ((rm  + 500ULL) / 1000ULL) : rm;
        fullMwh = (ULONG)((fccMah * SHENG_DESIGN_MV + 500ULL) / 1000ULL);
        if (fullMwh < 1000U || fullMwh > 60000U) fullMwh = desMwh;
        remMwh  = (ULONG)((rmMah  * SHENG_DESIGN_MV + 500ULL) / 1000ULL);
        if (remMwh > fullMwh) remMwh = fullMwh;
    } else if (snap->ValidMask & WINSHENG_BM_VALID_SOC) {
        if (snap->FullMah >= 4000U && snap->FullMah <= 20000U) {
            fullMwh = (ULONG)(((uint64_t)snap->FullMah * SHENG_DESIGN_MV + 500ULL) / 1000ULL);
        } else {
            fullMwh = desMwh;
        }
        if (fullMwh < 1000U || fullMwh > 60000U) fullMwh = desMwh;
        if ((snap->ValidMask & WINSHENG_BM_VALID_CHARGE_COUNTER) &&
            snap->ChargeCounterMah <= 20000U && fullMwh > 0U) {
            /* Smooth mWh capacity straight from the OPD2404 gauge charge counter. */
            remMwh = (ULONG)(((uint64_t)snap->ChargeCounterMah * SHENG_DESIGN_MV + 500ULL) / 1000ULL);
        } else {
            remMwh = (ULONG)(((uint64_t)fullMwh * pct + 50ULL) / 100ULL);
        }
        if (remMwh > fullMwh) remMwh = fullMwh;
    }

    /* Slew-limit remaining capacity so a gauge reset cannot jump the Windows battery bar */
    if (prev.HasRealData && prev.RemainingMwh != BATTERY_UNKNOWN_CAPACITY && fullMwh > 1000U && remMwh <= fullMwh) {
        ULONG step = fullMwh / 25UL; /* max ~4% of full capacity per publish (~1.8 s) */
        if (step < 150UL) step = 150UL;
        if (step > 2500UL) step = 2500UL;
        remMwh = qcompower_slew_u32(prev.RemainingMwh, remMwh, step);
    }

    ULONG voltMv = prev.VoltageMv;
    if ((snap->ValidMask & WINSHENG_BM_VALID_VOLT) && snap->VoltageMv >= 2500U && snap->VoltageMv <= 10000U) {
        voltMv = snap->VoltageMv;
    } else if (voltMv == BATTERY_UNKNOWN_VOLTAGE) {
        voltMv = SHENG_DESIGN_MV;
    }

    ULONG ps = prev.PowerState;
    LONG rawRate = BATTERY_UNKNOWN_RATE;
    qcompower_compute_ps_and_rate(snap, (uint32_t)prev.PowerState, (uint32_t)pct, (uint32_t)voltMv,
                                  (uint32_t *)&ps, (int32_t *)&rawRate);
    LONG rateMw = rawRate;
    if (rawRate != BATTERY_UNKNOWN_RATE && prev.HasRealData && prev.PowerState == ps) {
        rateMw = qcompower_smooth_rate_ex(prev.RateMw, rawRate);
    }

    ULONG tempTk = prev.TempTenthsK ? prev.TempTenthsK : 2982u;
    if ((snap->ValidMask & WINSHENG_BM_VALID_TEMP) && snap->TempC_x100 >= -4000 && snap->TempC_x100 <= 9000) {
        ULONG rawTk = (ULONG)((snap->TempC_x100 + 27315 + 5) / 10);
        tempTk = qcompower_smooth_temp_tk(prev.HasRealData ? prev.TempTenthsK : 0U, rawTk);
    } else {
        tempTk = qcompower_smooth_temp_tk(prev.HasRealData ? prev.TempTenthsK : 0U, tempTk);
    }

    ext->State.Valid          = TRUE;
    ext->State.HasRealData    = TRUE;
    if (firstReal) {
        /* Bump tag 1 -> 2 once on first real telemetry so battc.sys re-queries real FullCharged/Design/Cycles */
        ext->State.Tag        = 2u;
    }
    ext->State.DesignedMwh    = desMwh;
    ext->State.FullMwh        = fullMwh;
    ext->State.RemainingMwh   = remMwh;
    ext->State.VoltageMv      = voltMv;
    ext->State.RateMw         = rateMw;
    ext->State.TempTenthsK    = tempTk;
    ext->State.Percent        = pct;
    if ((snap->ValidMask & WINSHENG_BM_VALID_CYCLES) && snap->CycleCount <= 20000U) {
        ext->State.Cycles     = snap->CycleCount;
    }
    if ((snap->ValidMask & WINSHENG_BM_VALID_TIME) && snap->TimeToEmptySec <= 100U * 3600U) {
        ext->State.TimeToEmptySec = snap->TimeToEmptySec;
    }
    ext->State.PowerState     = ps;
    ext->State.LastRealType   = snap->RealType;
    ext->State.LastChargeType = snap->QuickChargeType;
    /* v2.6.3.0: USB plug/unplug transition forces a Smart Charging re-assert
     * (consumed by the PASSIVE worker at the top of its next iteration). */
    if (qfcp_smart_charge_usb_edge((int32_t)prev.LastUsbOnline, (int32_t)snap->UsbOnline)) {
        __atomic_store_n(&ext->SmartChargeForce, 1L, __ATOMIC_RELEASE);
    }
    ext->State.LastUsbOnline  = snap->UsbOnline;

    /* v2.4.0.0 live wattage & fast-charge telemetry snapshot (PASSIVE worker reads for registry State) */
    if (snap->UsbOnline != 0U && (snap->ValidMask & WINSHENG_BM_VALID_USB)) {
        ext->State.UsbVoltageMv = (snap->UsbVoltageMv <= 30000U) ? snap->UsbVoltageMv : 0U;
        ext->State.UsbCurrentMa = (snap->UsbCurrentMa <= 30000U) ? snap->UsbCurrentMa : 0U;
        if (snap->UsbPowerMw > 0U) ext->State.UsbPowerMw = snap->UsbPowerMw;
        else ext->State.UsbPowerMw = (ULONG)(((uint64_t)ext->State.UsbVoltageMv * (uint64_t)ext->State.UsbCurrentMa + 500ULL) / 1000ULL);
    } else {
        ext->State.UsbVoltageMv = 0U;
        ext->State.UsbCurrentMa = 0U;
        ext->State.UsbPowerMw = 0U;
    }
    {
        int32_t currMa = (snap->ValidMask & WINSHENG_BM_VALID_CURR) ? snap->CurrentMa : 0;
        if (currMa < -30000 || currMa > 30000) currMa = 0; /* reject corrupted gauge frame */
        ext->State.CurrentMa = currMa;
    }
    ext->State.TempC_x100      = (snap->ValidMask & WINSHENG_BM_VALID_TEMP) ? snap->TempC_x100 : 0;
    ext->State.UsbAdapType     = snap->UsbAdapType;
    ext->State.AdapterSubtype  = snap->AdapterSubtype;
    ext->State.FastChargeMode  = (snap->FastChargeMode <= 3U) ? snap->FastChargeMode : 0U;
    ext->State.AppliedIclMa    = snap->AppliedIclMa;
    ext->State.TargetIclMa     = snap->TargetIclMa;
    ext->State.AppliedFccMa    = snap->AppliedFccMa;
    ext->State.TargetFccMa     = snap->TargetFccMa;
    ext->State.AppliedFvMv     = snap->AppliedFvMv;
    ext->State.PdRequestedMv   = snap->PdRequestedMv;
    ext->State.QcRequestedMv   = snap->QcRequestedMv;
    ext->State.ThermalSuspended = snap->ThermalSuspended ? 1U : 0U;
    ext->State.CollapseCeilingMa = snap->CollapseCeilingMa;
    ext->State.Sc8547Ready     = snap->Sc8547Ready ? 1U : 0U;
    ext->State.LastSetRc       = snap->LastSetRc;
    ext->State.Seq             = snap->Seq;
    ext->State.PowerMaxW       = snap->PowerMaxW;

    if (firstReal || ps != prev.PowerState || pct != prev.Percent) {
        notify = TRUE;
        logNow = TRUE;
    }
    if (snap->RealType != prev.LastRealType || snap->QuickChargeType != prev.LastChargeType ||
        snap->UsbOnline != prev.LastUsbOnline) {
        /* Adapter / charge-type changes are logged immediately. */
        logNow = TRUE;
    }
    if (ext->NotifyArmed && !ext->NotifyFired) {
        if (ps != ext->NotifyPowerState || remMwh < ext->NotifyLowCap || remMwh > ext->NotifyHighCap) {
            notify = TRUE;
            logNow = TRUE;
            ext->NotifyFired = TRUE; /* battery class re-arms via SetStatusNotify; never spam-wake */
        }
    }
    outPs = ps; outRem = remMwh; outFull = fullMwh; outRate = rateMw;
    PVOID cls = ext->ClassData;
    KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);

    if (notify && cls) {
        (void)BatteryClassStatusNotify(cls);
    }
    (*logCount)++;
#if QCOMPWR_VERBOSE_LOG
    if (logNow || ((*logCount % 12U) == 0U)) {
        pwr_log_snapshot(snap, outPs, outRem, outFull, outRate);
    }
#else
    if (logNow || ((*logCount % 16U) == 0U)) {
        pwr_log_snapshot(snap, outPs, outRem, outFull, outRate);
    }
#endif
}

/* PASSIVE_LEVEL only (called from PwrWorker): publish live telemetry DWORDs to
 * HKLM\SYSTEM\CurrentControlSet\Services\QcomPower\State for ControlCenter / scripts. */
static BOOLEAN pwr_write_state_reg(PWR_EXT *ext) {
    UNICODE_STRING path, vn;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    PWR_STATE s;

    KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
    s = ext->State;
    KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);

    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\QcomPower\\State");
    mem_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    NTSTATUS st = ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0U, NULL, 0U, NULL);
    if (!NT_SUCCESS(st) || !key) return FALSE;

    uint32_t battVoltMv = (s.VoltageMv >= 2500U && s.VoltageMv <= 10000U) ? s.VoltageMv : 0U;
    int32_t  battCurrMa = s.CurrentMa;
    int32_t  battTempDeci = (s.TempC_x100 >= -4000 && s.TempC_x100 <= 9000) ? (s.TempC_x100 / 10) : 0;
    int32_t  battPowerMw = (battVoltMv > 0U)
        ? (int32_t)(((int64_t)battVoltMv * (int64_t)battCurrMa) / 1000LL) : 0;

    BOOLEAN ok = TRUE;
#define PWR_REG_DWORD(name, val) do { \
        RtlInitUnicodeString(&vn, name); \
        ULONG _v = (ULONG)(val); \
        if (!NT_SUCCESS(ZwSetValueKey(key, &vn, 0U, REG_DWORD, &_v, sizeof(_v)))) ok = FALSE; \
    } while (0)
    PWR_REG_DWORD(L"UsbVoltMv", s.UsbVoltageMv);
    PWR_REG_DWORD(L"UsbCurrMa", s.UsbCurrentMa);
    PWR_REG_DWORD(L"UsbPowerMw", s.UsbPowerMw);
    PWR_REG_DWORD(L"BattVoltMv", battVoltMv);
    PWR_REG_DWORD(L"BattCurrMa", (ULONG)(LONG)battCurrMa);
    PWR_REG_DWORD(L"BattPowerMw", (ULONG)battPowerMw);
    PWR_REG_DWORD(L"BattTempDeciC", (ULONG)(LONG)battTempDeci);
    PWR_REG_DWORD(L"AdapterType", s.UsbAdapType);
    PWR_REG_DWORD(L"AdapterSubtype", s.AdapterSubtype);
    PWR_REG_DWORD(L"FastChargeMode", s.FastChargeMode);
    PWR_REG_DWORD(L"AppliedIclMa", s.AppliedIclMa);
    PWR_REG_DWORD(L"TargetIclMa", s.TargetIclMa);
    PWR_REG_DWORD(L"AppliedFccMa", s.AppliedFccMa);
    PWR_REG_DWORD(L"TargetFccMa", s.TargetFccMa);
    PWR_REG_DWORD(L"AppliedFvMv", s.AppliedFvMv);
    PWR_REG_DWORD(L"PdRequestedMv", s.PdRequestedMv);
    PWR_REG_DWORD(L"QcRequestedMv", s.QcRequestedMv);
    PWR_REG_DWORD(L"Sc8547Ready", s.Sc8547Ready);
    PWR_REG_DWORD(L"ThermalSuspended", s.ThermalSuspended);
    PWR_REG_DWORD(L"LastSetRc", (ULONG)(LONG)s.LastSetRc);
    PWR_REG_DWORD(L"CollapseCeilingMa", s.CollapseCeilingMa);
    PWR_REG_DWORD(L"Seq", s.Seq);
    PWR_REG_DWORD(L"PowerMaxW", s.PowerMaxW);
    /* v2.5.2.0 battery health charge limit live State (own thread-safe getter,
     * no Winsheng snapshot ABI change so QcomAudio stays binary compatible). */
    {
        uint32_t clActive = 0U, clOnce = 0U, clPct = 80U;
        CaihongAdspOtgGetChargeLimit(&clActive, &clOnce, &clPct);
        PWR_REG_DWORD(L"ChargeLimitActive", (clActive != 0U) ? 1U : 0U);
        PWR_REG_DWORD(L"ChargeLimitBypassOnce", (clOnce != 0U) ? 1U : 0U);
        PWR_REG_DWORD(L"ChargeLimitPct", clPct);
    }
#undef PWR_REG_DWORD
    ZwClose(key);
    return ok;
}

/* v2.6.3.0: sync the Win11 26100 native Smart Charging indicator
 * (battc.sys!BatteryClassUpdateData -> taskbar plug icon + "智能充电" tooltip).
 * PASSIVE_LEVEL only: called exclusively from PwrWorker (system thread), never
 * under SnapSpinLock and never at DISPATCH_LEVEL (D0/power completion only sets
 * SmartChargeForce + signals WakeEvent). Edge-triggered via
 * ext->LastSmartChargeFlag, and forcibly re-asserted on D0 resume (S0ix wake)
 * and USB plug/unplug transitions whenever ChargeLimitEnable==1 and
 * ChargeLimitBypassOnce==0. A non-zero battc return never fails or blocks D0
 * resume; the worker simply retries on its next PASSIVE pass. */
static VOID PwrSyncSmartChargingFlag(PWR_EXT *ext) {
    if (!ext || !ext->ClassData) return;
    if (__atomic_load_n(&ext->Stopping, __ATOMIC_ACQUIRE)) return;

    int32_t force = (__atomic_exchange_n(&ext->SmartChargeForce, 0, __ATOMIC_ACQ_REL) != 0) ? 1 : 0;

    uint32_t enable = 0U, bypass_once = 0U;
    CaihongAdspOtgGetChargeLimitEnable(&enable, &bypass_once);
    uint32_t want = qfcp_smart_charge_flag((int32_t)enable, (int32_t)bypass_once) ? 1U : 0U;
    int32_t lastRep = (ext->LastSmartChargeFlag == 0xFFFFFFFFu) ? -1 : (int32_t)ext->LastSmartChargeFlag;
    if (!qfcp_smart_charge_should_push((int32_t)want, lastRep, force)) return;

    QCOM_BATTERY_UPDATE_DATA upd;
    upd.Version = QCOM_BATTERY_UPDATE_VERSION;
    upd.Flags   = (want != 0U) ? QCOM_BATTERY_FLAG_CHARGE_LIMIT : 0U;
    NTSTATUS st = BatteryClassUpdateData(ext->ClassData, &upd);
    pwr_log_hex("QcomPower v" QCOMPOWER_VERSION ": BatteryClassUpdateData st/want=", (uint32_t)st, want);

    ULONG reported = (lastRep < 0) ? 0U : (ULONG)lastRep;
    if (NT_SUCCESS(st)) {
        ext->LastSmartChargeFlag = want;
        reported = want;
    } else {
        /* Never block resume: request another PASSIVE retry on the next loop. */
        __atomic_store_n(&ext->SmartChargeForce, 1L, __ATOMIC_RELEASE);
    }

    UNICODE_STRING path, vn;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\QcomPower\\State");
    mem_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    if (NT_SUCCESS(ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0U, NULL, 0U, NULL)) && key) {
        RtlInitUnicodeString(&vn, L"SmartChargeReported");
        ULONG v = reported;
        (void)ZwSetValueKey(key, &vn, 0U, REG_DWORD, &v, sizeof(v));
        ZwClose(key);
    }
}

static VOID PwrWorker(PVOID ctx) {
    PWR_EXT *ext = (PWR_EXT *)ctx;
    ULONG logCount = 0U;

    /* Ask QcomAudio to immediately push its latest cached snapshot if ADSP is already up */
    if (ext->ReqCbObj) {
        ExNotifyCallback(ext->ReqCbObj, (PVOID)(ULONG_PTR)1U, NULL);
    }
    ext->LastSnapMs = pwr_now_ms();
    ext->StaleMarked = FALSE;

    while (!__atomic_load_n(&ext->Stopping, __ATOMIC_ACQUIRE)) {
        /* PASSIVE_LEVEL Smart Charging indicator sync (never under spinlock) */
        PwrSyncSmartChargingFlag(ext);
        WINSHENG_BATTMGR_SNAPSHOT snap;
        BOOLEAN haveSnap = FALSE;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->SnapSpinLock);
        if (ext->PendingSnapValid) {
            mem_copy(&snap, &ext->PendingSnap, sizeof(snap));
            ext->PendingSnapValid = FALSE;
            haveSnap = TRUE;
        }
        KeReleaseSpinLock(&ext->SnapSpinLock, irql);

        if (haveSnap) {
            ApplyBattmgrSnapshot(ext, &snap, &logCount);
            ext->LastSnapMs = pwr_now_ms();
            ext->StaleMarked = FALSE;

            /* Throttled ~1.5s (matches ~1.78s snapshot cadence) or on fast-charge state change */
            uint32_t regClActive = 0U, regClOnce = 0U, regClPct = 80U;
            CaihongAdspOtgGetChargeLimit(&regClActive, &regClOnce, &regClPct);
            BOOLEAN needReg = !ext->RegInited ||
                              (ext->LastSnapMs >= ext->LastRegWriteMs + 1500ULL) ||
                              snap.FastChargeMode != ext->RegLastFastMode ||
                              snap.ThermalSuspended != ext->RegLastThermal ||
                              snap.Sc8547Ready != ext->RegLastSc ||
                              snap.LastSetRc != ext->RegLastSetRc ||
                              snap.UsbOnline != ext->RegLastOnline ||
                              snap.AppliedIclMa != ext->RegLastAppliedIcl ||
                              snap.PdRequestedMv != ext->RegLastPdReq ||
                              regClActive != ext->RegLastClActive ||
                              regClOnce != ext->RegLastClBypassOnce ||
                              regClPct != ext->RegLastClPct;
            if (needReg && pwr_write_state_reg(ext)) {
                ext->RegInited = TRUE;
                ext->LastRegWriteMs = ext->LastSnapMs;
                ext->RegLastFastMode = snap.FastChargeMode;
                ext->RegLastThermal = snap.ThermalSuspended;
                ext->RegLastSc = snap.Sc8547Ready;
                ext->RegLastSetRc = snap.LastSetRc;
                ext->RegLastOnline = snap.UsbOnline;
                ext->RegLastAppliedIcl = snap.AppliedIclMa;
                ext->RegLastPdReq = snap.PdRequestedMv;
                ext->RegLastClActive = regClActive;
                ext->RegLastClBypassOnce = regClOnce;
                ext->RegLastClPct = regClPct;
            }
            continue;
        }

        BOOLEAN hasReal = FALSE;
        KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
        hasReal = ext->State.HasRealData;
        KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);

        /* Telemetry freshness watchdog: stale link must not freeze a fake CHARGING/0 W state */
        ULONGLONG nowMs = pwr_now_ms();
        if (hasReal && !ext->StaleMarked && ext->LastSnapMs != 0ULL && nowMs > ext->LastSnapMs + 12000ULL) {
            ext->StaleMarked = TRUE;
            KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
            if (ext->State.HasRealData && ext->State.RateMw != BATTERY_UNKNOWN_RATE) {
                ext->State.RateMw = BATTERY_UNKNOWN_RATE;
            }
            KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);
            pwr_log("WinQcomPower: telemetry stale >12s, RateMw=UNKNOWN\r\n");
            if (ext->ReqCbObj) ExNotifyCallback(ext->ReqCbObj, (PVOID)(ULONG_PTR)1U, NULL);
        }

        if (!hasReal && ext->ReqCbObj) {
            ExNotifyCallback(ext->ReqCbObj, (PVOID)(ULONG_PTR)1U, NULL);
        }

        /* Periodic 3s wake keeps the stale-telemetry watchdog alive at negligible cost */
        LARGE_INTEGER wait;
        wait.QuadPart = -30000000LL;
        KeWaitForSingleObject(&ext->WakeEvent, Executive, KernelMode, FALSE, &wait);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS PwrQueryTag(PVOID ctx, PULONG tag) {
#if QCOMPWR_VERBOSE_LOG
    static volatile LONG logged = 0;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_ACQ_REL)) pwr_log("WinQcomPower: cb QueryTag\r\n");
#endif
    PWR_EXT *ext = (PWR_EXT *)ctx;
    if (!ext || !tag) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
    BOOLEAN ok = ext->State.Valid;
    *tag = ok ? ext->State.Tag : BATTERY_TAG_INVALID;
    KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);
    return ok ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS PwrQueryInfo(PVOID ctx, ULONG tag, BATTERY_QUERY_INFORMATION_LEVEL level,
                             LONG atRate, PVOID buf, ULONG len, PULONG returned) {
#if QCOMPWR_VERBOSE_LOG
    static volatile LONG logged = 0;
    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 4) pwr_log_hex("WinQcomPower: cb QueryInfo lv/len=", (uint32_t)level, len);
#endif
    PWR_EXT *ext = (PWR_EXT *)ctx;
    if (returned) *returned = 0;
    if (!ext || !returned) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
    PWR_STATE s = ext->State;
    KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);
    if (!s.Valid || tag == BATTERY_TAG_INVALID || tag != s.Tag) return STATUS_NO_SUCH_DEVICE;

    static const WCHAR devName[]  = L"BLPA83-9510mAh";
    static const WCHAR mfgName[]  = L"OnePlus / ATL";
    static const WCHAR uniqId[]   = L"CAIHONG-BLPA83-PMIC-GLINK-1";
    static const WCHAR serialNo[] = L"OPD2404-0001";

    BATTERY_INFORMATION info;
    BATTERY_REPORTING_SCALE scale;
    ULONG scalar = 0;
    const void *src = NULL;
    ULONG need = 0;

    switch (level) {
    case BatteryInformation:
        mem_zero(&info, sizeof(info));
        info.Capabilities = BATTERY_SYSTEM_BATTERY;
        info.Technology = 1;
        info.Chemistry[0] = 'L'; info.Chemistry[1] = 'I'; info.Chemistry[2] = 'O'; info.Chemistry[3] = 'N';
        info.DesignedCapacity = s.DesignedMwh;
        info.FullChargedCapacity = s.FullMwh;
        info.DefaultAlert1 = (s.DesignedMwh * 5u) / 100u;
        info.DefaultAlert2 = (s.DesignedMwh * 10u) / 100u;
        info.CycleCount = s.Cycles;
        src = &info; need = sizeof(info);
        break;
    case BatteryGranularityInformation:
        scale.Granularity = 10u; scale.Capacity = s.FullMwh;
        src = &scale; need = sizeof(scale);
        break;
    case BatteryTemperature:
        scalar = s.TempTenthsK; src = &scalar; need = sizeof(scalar);
        break;
    case BatteryEstimatedTime: {
        if (atRate == 0 && s.HasRealData && !(s.PowerState & BATTERY_POWER_ON_LINE) && s.TimeToEmptySec > 0U) {
            scalar = s.TimeToEmptySec;
        } else {
            LONG rate = atRate ? atRate : ((s.RateMw < 0 && s.RateMw != BATTERY_UNKNOWN_RATE) ? s.RateMw : 0);
            if (rate < 0 && rate != BATTERY_UNKNOWN_RATE && s.RemainingMwh != BATTERY_UNKNOWN_CAPACITY) {
                uint64_t secs = ((uint64_t)s.RemainingMwh * 3600ULL) / (uint64_t)(-(int64_t)rate);
                scalar = (secs > 0xFFFFFFFEULL) ? 0xFFFFFFFEu : (ULONG)secs;
            } else {
                scalar = BATTERY_UNKNOWN_TIME;
            }
        }
        src = &scalar; need = sizeof(scalar);
        break;
    }
    case BatteryDeviceName:      src = devName;  need = sizeof(devName);  break;
    case BatteryManufactureName: src = mfgName;  need = sizeof(mfgName);  break;
    case BatteryUniqueID:        src = uniqId;   need = sizeof(uniqId);   break;
    case BatterySerialNumber:    src = serialNo; need = sizeof(serialNo); break;
    case BatteryManufactureDate: return STATUS_INVALID_DEVICE_REQUEST;
    default:                     return STATUS_INVALID_PARAMETER;
    }
    *returned = need;
    if (len < need) return STATUS_BUFFER_TOO_SMALL;
    if (!buf) return STATUS_INVALID_PARAMETER;
    mem_copy(buf, src, need);
    return STATUS_SUCCESS;
}

static NTSTATUS PwrSetInfo(PVOID ctx, ULONG tag, BATTERY_SET_INFORMATION_LEVEL level, PVOID buf) {
    PWR_EXT *ext = (PWR_EXT *)ctx;
    (void)level; (void)buf;
    if (!ext) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
    BOOLEAN ok = (ext->State.Valid && tag != BATTERY_TAG_INVALID && tag == ext->State.Tag);
    KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);
    return ok ? STATUS_INVALID_DEVICE_REQUEST : STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS PwrQueryStatus(PVOID ctx, ULONG tag, PBATTERY_STATUS out) {
#if QCOMPWR_VERBOSE_LOG
    static volatile LONG logged = 0;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_ACQ_REL)) pwr_log("WinQcomPower: cb QueryStatus\r\n");
#endif
    PWR_EXT *ext = (PWR_EXT *)ctx;
    if (out) mem_zero(out, sizeof(*out));
    if (!ext || !out) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
    PWR_STATE s = ext->State;
    KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);
    if (!s.Valid || tag == BATTERY_TAG_INVALID || tag != s.Tag) return STATUS_NO_SUCH_DEVICE;
    out->PowerState = s.PowerState;
    out->Capacity   = s.RemainingMwh;
    out->Voltage    = s.VoltageMv;
    out->Rate       = s.RateMw;
    return STATUS_SUCCESS;
}

static NTSTATUS PwrSetNotify(PVOID ctx, ULONG tag, PBATTERY_NOTIFY notify) {
#if QCOMPWR_VERBOSE_LOG
    static volatile LONG logged = 0;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_ACQ_REL)) pwr_log("WinQcomPower: cb SetNotify\r\n");
#endif
    PWR_EXT *ext = (PWR_EXT *)ctx;
    if (!ext || !notify) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
    if (!ext->State.Valid || tag == BATTERY_TAG_INVALID || tag != ext->State.Tag) {
        KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);
        return STATUS_NO_SUCH_DEVICE;
    }
    ext->NotifyPowerState = notify->PowerState;
    ext->NotifyLowCap     = notify->LowCapacity;
    ext->NotifyHighCap    = notify->HighCapacity;
    ext->NotifyArmed      = TRUE;
    ext->NotifyFired      = FALSE;
    KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS PwrDisableNotify(PVOID ctx) {
    PWR_EXT *ext = (PWR_EXT *)ctx;
    if (!ext) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
    ext->NotifyArmed = FALSE;
    ext->NotifyFired = FALSE;
    BOOLEAN ok = ext->State.Valid;
    KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);
    return ok ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS PwrQueryWmiReg(PDEVICE_OBJECT fdo, ULONG *flags, PUNICODE_STRING inst,
                               PUNICODE_STRING *regPath, PUNICODE_STRING mof, PDEVICE_OBJECT *pdo) {
    PWR_EXT *ext = (PWR_EXT *)fdo->DeviceExtension;
    (void)inst; (void)regPath; (void)mof;
    *flags = WMIREG_FLAG_INSTANCE_PDO;
    *pdo = ext->Pdo;
    return STATUS_SUCCESS;
}

static NTSTATUS PwrQueryWmiData(PDEVICE_OBJECT fdo, PIRP irp, ULONG guidIdx, ULONG instIdx,
                                ULONG instCnt, ULONG *instLen, ULONG bufAvail, UCHAR *buf) {
    PWR_EXT *ext = (PWR_EXT *)fdo->DeviceExtension;
    (void)instIdx; (void)instCnt;
    NTSTATUS st = STATUS_WMI_GUID_NOT_FOUND;
    if (ext->ClassData) st = BatteryClassQueryWmiDataBlock(ext->ClassData, fdo, irp, guidIdx, instLen, bufAvail, buf);
    if (st == STATUS_WMI_GUID_NOT_FOUND) st = WmiCompleteRequest(fdo, irp, STATUS_WMI_GUID_NOT_FOUND, 0, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS SyncComp(PDEVICE_OBJECT fdo, PIRP irp, PVOID ctx) {
    (void)fdo; (void)irp;
    KeSetEvent((PKEVENT)ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS SendSync(PDEVICE_OBJECT lower, PIRP irp) {
    KEVENT ev;
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    IoCopyStackToNext(irp);
    PIO_STACK_LOCATION nxt = irp->CurrentStackLocation - 1;
    nxt->CompletionRoutine = SyncComp;
    nxt->Context = &ev;
    nxt->Control = 0xE0u;
    NTSTATUS st = IofCallDriver(lower, irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
        st = irp->IoStatus.Status;
    }
    return st;
}

static VOID StopHw(PWR_EXT *ext, PVOID tag) {
    __atomic_store_n(&ext->Stopping, 1, __ATOMIC_RELEASE);
    CaihongBacklightStop();
    if (g_BlControlDev) {
        UNICODE_STRING dosName;
        RtlInitUnicodeString(&dosName, CAIHONG_BL_DOS_NAME);
        (void)IoDeleteSymbolicLink(&dosName);
        IoDeleteDevice(g_BlControlDev);
        g_BlControlDev = NULL;
    }
    CaihongAdspOtgStop();
    if (ext->BattCbReg) { ExUnregisterCallback(ext->BattCbReg); ext->BattCbReg = NULL; }
    KeSetEvent(&ext->WakeEvent, IO_NO_INCREMENT, FALSE);
    if (ext->ThreadObj) {
        KeWaitForSingleObject(ext->ThreadObj, Executive, KernelMode, FALSE, NULL);
        ObfDereferenceObject(ext->ThreadObj);
        ext->ThreadObj = NULL;
    }
    if (ext->BattCbObj) { ObfDereferenceObject(ext->BattCbObj); ext->BattCbObj = NULL; }
    if (ext->ReqCbObj)  { ObfDereferenceObject(ext->ReqCbObj);  ext->ReqCbObj  = NULL; }
    if (ext->StopLockInited) {
        IoReleaseRemoveLockAndWaitEx(&ext->StopLock, tag, sizeof(IO_REMOVE_LOCK));
        ext->StopLockInited = FALSE;
    }
    if (ext->WmiRegistered) { IoWMIRegistrationControl(ext->Fdo, WMIREG_ACTION_DEREGISTER); ext->WmiRegistered = FALSE; }
    /* v2.6.2.0: reset Smart Charging edge detector BEFORE BatteryClassUnload */
    ext->LastSmartChargeFlag = 0xFFFFFFFFu;
    if (ext->ClassData) {
        BatteryClassUnload(ext->ClassData);
        ext->ClassData = NULL;
    }
}

static NTSTATUS PwrPnp(PDEVICE_OBJECT fdo, PIRP irp) {
    PWR_EXT *ext = (PWR_EXT *)fdo->DeviceExtension;
    NTSTATUS rl = IoAcquireRemoveLockEx(&ext->RemoveLock, irp, "wpwr", 1, sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(rl)) { irp->IoStatus.Status = rl; irp->IoStatus.Information = 0; IofCompleteRequest(irp, IO_NO_INCREMENT); return rl; }
    UCHAR minor = irp->CurrentStackLocation->MinorFunction;

    if (minor == IRP_MN_START_DEVICE) {
        NTSTATUS st = SendSync(ext->LowerDevice, irp);
        if (NT_SUCCESS(st)) {
            pwr_log("=== QcomPower v" QCOMPOWER_VERSION " StartDevice (mainline XIAOMI_BATTMGR_SM8550 + UniXNU#174 + battc.sys) ===\r\n");
            __atomic_store_n(&ext->Stopping, 0, __ATOMIC_RELEASE);
            ext->LastSmartChargeFlag = 0xFFFFFFFFu;
            KeInitializeEvent(&ext->WakeEvent, SynchronizationEvent, FALSE);
            if (!ext->StopLockInited) {
                IoInitializeRemoveLockEx(&ext->StopLock, 0x52575053u, 0, 0, sizeof(IO_REMOVE_LOCK));
                ext->StopLockInited = NT_SUCCESS(IoAcquireRemoveLockEx(&ext->StopLock, ext, "wpwr", 1, sizeof(IO_REMOVE_LOCK)));
            }

            /* Initialize pre-ADSP state safely as DISCHARGING + UNKNOWN (NEVER fake 85% AC!) */
            KeWaitForSingleObject(&ext->StateLock, Executive, KernelMode, FALSE, NULL);
            if (!ext->State.HasRealData) {
                ext->State.Valid          = TRUE;
                ext->State.Tag            = 1u;
                ext->State.DesignedMwh    = SHENG_DESIGN_MWH;
                ext->State.FullMwh        = SHENG_DESIGN_MWH;
                ext->State.Percent        = 0u;
                ext->State.RemainingMwh   = BATTERY_UNKNOWN_CAPACITY;
                ext->State.VoltageMv      = BATTERY_UNKNOWN_VOLTAGE;
                ext->State.RateMw         = BATTERY_UNKNOWN_RATE;
                ext->State.TempTenthsK    = 2982u;
                ext->State.TimeToEmptySec = 0u;
                ext->State.PowerState     = BATTERY_DISCHARGING;
            }
            KeSetEvent(&ext->StateLock, IO_NO_INCREMENT, FALSE);

            if (!ext->ClassData) {
                BATTERY_MINIPORT_INFO_V1_1 bmi;
                mem_zero(&bmi, sizeof(bmi));
                bmi.MajorVersion = 1; bmi.MinorVersion = 1;
                bmi.Context = ext;
                bmi.QueryTag = PwrQueryTag;
                bmi.QueryInformation = PwrQueryInfo;
                bmi.SetInformation = PwrSetInfo;
                bmi.QueryStatus = PwrQueryStatus;
                bmi.SetStatusNotify = PwrSetNotify;
                bmi.DisableStatusNotify = PwrDisableNotify;
                bmi.Pdo = ext->Pdo;
                bmi.Fdo = ext->Fdo;
                st = BatteryClassInitializeDevice(&bmi, &ext->ClassData);
            }
            if (NT_SUCCESS(st)) {
                if (!ext->WmiRegistered) {
                    NTSTATUS wst = IoWMIRegistrationControl(fdo, WMIREG_ACTION_REGISTER);
                    ext->WmiRegistered = NT_SUCCESS(wst);
                }
                /* Subscribe to \Callback\WinShengBattmgr from QcomAudio's shared ADSP PMIC_RTR transport */
                if (!ext->BattCbObj) {
                    UNICODE_STRING uCb;
                    OBJECT_ATTRIBUTES oa;
                    RtlInitUnicodeString(&uCb, WINSHENG_BATTMGR_CB_NAME);
                    mem_zero(&oa, sizeof(oa));
                    oa.Length = sizeof(oa);
                    oa.ObjectName = &uCb;
                    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
                    if (NT_SUCCESS(ExCreateCallback(&ext->BattCbObj, &oa, TRUE, TRUE)) && ext->BattCbObj) {
                        ext->BattCbReg = ExRegisterCallback(ext->BattCbObj, OnBattmgrSnapshot, ext);
                    }
                }
                if (!ext->ReqCbObj) {
                    UNICODE_STRING uReq;
                    OBJECT_ATTRIBUTES oa;
                    RtlInitUnicodeString(&uReq, WINSHENG_BATTMGR_REQ_CB_NAME);
                    mem_zero(&oa, sizeof(oa));
                    oa.Length = sizeof(oa);
                    oa.ObjectName = &uReq;
                    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
                    (void)ExCreateCallback(&ext->ReqCbObj, &oa, TRUE, TRUE);
                }
                if (!ext->ThreadObj) {
                    HANDLE hTh = NULL;
                    if (NT_SUCCESS(PsCreateSystemThread(&hTh, 0x001F03FFu, NULL, NULL, NULL, PwrWorker, ext))) {
                        PVOID obj = NULL;
                        if (NT_SUCCESS(ObReferenceObjectByHandle(hTh, 0x001F03FFu, NULL, KernelMode, &obj, NULL))) {
                            ext->ThreadObj = obj;
                        }
                        ZwClose(hTh);
                    }
                }
                CaihongAdspOtgStart(&ext->Stopping);
                CaihongBacklightStart(ext->Fdo);
                if (!g_BlControlDev && g_PwrDriver) {
                    UNICODE_STRING devName, dosName;
                    RtlInitUnicodeString(&devName, CAIHONG_BL_DEV_NAME);
                    RtlInitUnicodeString(&dosName, CAIHONG_BL_DOS_NAME);
                    if (NT_SUCCESS(IoCreateDevice(g_PwrDriver, 0, &devName, FILE_DEVICE_BATTERY, FILE_DEVICE_SECURE_OPEN, FALSE, &g_BlControlDev)) && g_BlControlDev) {
                        g_BlControlDev->Flags |= DO_BUFFERED_IO;
                        g_BlControlDev->Flags &= ~DO_DEVICE_INITIALIZING;
                        (void)IoCreateSymbolicLink(&dosName, &devName);
                    }
                }
                pwr_log_hex("QcomPower v" QCOMPOWER_VERSION ": battc OK wmi/cb=", ext->WmiRegistered ? 1u : 0u, ext->BattCbReg ? 1u : 0u);
            } else {
                pwr_log_hex("QcomPower: BatteryClassInitializeDevice FAIL", (uint32_t)st, 0);
            }
        }
        irp->IoStatus.Status = st;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
        return st;
    }

    if (minor == IRP_MN_STOP_DEVICE || minor == IRP_MN_SURPRISE_REMOVAL) {
        StopHw(ext, ext);
        irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipStack(irp);
        NTSTATUS st = IofCallDriver(ext->LowerDevice, irp);
        IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
        return st;
    }
    if (minor == IRP_MN_REMOVE_DEVICE) {
        IoReleaseRemoveLockAndWaitEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
        StopHw(ext, ext);
        irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipStack(irp);
        NTSTATUS st = IofCallDriver(ext->LowerDevice, irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(fdo);
        return st;
    }
    if (minor == IRP_MN_QUERY_STOP_DEVICE || minor == IRP_MN_QUERY_REMOVE_DEVICE ||
        minor == IRP_MN_CANCEL_STOP_DEVICE || minor == IRP_MN_CANCEL_REMOVE_DEVICE) {
        irp->IoStatus.Status = STATUS_SUCCESS;
    }
    IoSkipStack(irp);
    NTSTATUS st = IofCallDriver(ext->LowerDevice, irp);
    IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
    return st;
}

/* v2.6.4.0: PASSIVE_LEVEL PMK8550 SDAM2 boot-target mailbox writer.
 * Whitelist validation happens before any MMIO mapping; maps CORE (0x3000),
 * CNFG (0x1000) and only the target APID's 4 KiB observer + 4 KiB channel pages. */
static NTSTATUS QpSetBootTarget(uint32_t magic, uint32_t *readback_out) {
    PHYSICAL_ADDRESS pa;
    volatile uint32_t *core = NULL;
    volatile uint32_t *cnfg = NULL;
    volatile uint32_t *obs_page = NULL;
    volatile uint32_t *chn_page = NULL;
    uint32_t apid = 0u;
    uint32_t readback = 0u;
    uint32_t obs_byte_off;
    int rc;
    NTSTATUS st = STATUS_UNSUCCESSFUL;

    if (readback_out == NULL || !qp_boot_target_valid(magic)) {
        return STATUS_INVALID_PARAMETER;
    }
    *readback_out = 0u;

    pa.QuadPart = (LONGLONG)QP_SPMI_PA_CORE;
    core = (volatile uint32_t *)MmMapIoSpace(pa, QP_SPMI_CORE_LEN, MmNonCached);
    pa.QuadPart = (LONGLONG)QP_SPMI_PA_CNFG;
    cnfg = (volatile uint32_t *)MmMapIoSpace(pa, QP_SPMI_CNFG_LEN, MmNonCached);
    if (core != NULL && cnfg != NULL &&
        qp_spmi_find_ee0_apid(core, cnfg, QP_SPMI_SDAM2_PPID, &apid) == 0) {
        obs_byte_off = apid * QP_SPMI_OBS_STRIDE;
        pa.QuadPart = (LONGLONG)(QP_SPMI_PA_OBSRVR +
                                 (uint64_t)(obs_byte_off & ~(QP_SPMI_PAGE_LEN - 1u)));
        obs_page = (volatile uint32_t *)MmMapIoSpace(pa, QP_SPMI_PAGE_LEN, MmNonCached);
        pa.QuadPart = (LONGLONG)(QP_SPMI_PA_CHNLS + (uint64_t)apid * QP_SPMI_CHN_STRIDE);
        chn_page = (volatile uint32_t *)MmMapIoSpace(pa, QP_SPMI_PAGE_LEN, MmNonCached);
        if (obs_page != NULL && chn_page != NULL) {
            rc = qp_sdam2_write_readback(obs_page, obs_byte_off & (QP_SPMI_PAGE_LEN - 1u),
                                         chn_page, QP_SPMI_SDAM2_CELL, magic, &readback);
            *readback_out = readback;
            if (rc == 0 && readback == magic) {
                st = STATUS_SUCCESS;
            }
            pwr_log_hex("QcomPower v" QCOMPOWER_VERSION " SDAM2 boot-target rc/apid:", (uint32_t)rc, apid);
        } else {
            pwr_log("QcomPower v" QCOMPOWER_VERSION ": SDAM2 MMIO map failed\r\n");
        }
    } else {
        pwr_log_hex("QcomPower v" QCOMPOWER_VERSION ": SDAM2 PPID 0x085 EE0 APID not found core/cnfg:",
                    core != NULL ? 1u : 0u, cnfg != NULL ? 1u : 0u);
    }
    if (chn_page != NULL) MmUnmapIoSpace((PVOID)chn_page, QP_SPMI_PAGE_LEN);
    if (obs_page != NULL) MmUnmapIoSpace((PVOID)obs_page, QP_SPMI_PAGE_LEN);
    if (cnfg != NULL) MmUnmapIoSpace((PVOID)cnfg, QP_SPMI_CNFG_LEN);
    if (core != NULL) MmUnmapIoSpace((PVOID)core, QP_SPMI_CORE_LEN);
    return st;
}

static NTSTATUS PwrDeviceControl(PDEVICE_OBJECT fdo, PIRP irp) {
    if (fdo == g_BlControlDev) {
        NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
        ULONG_PTR info = 0;
        PIO_STACK_LOCATION isl = irp->CurrentStackLocation;
        ULONG code = isl->Parameters.DeviceIoControl.IoControlCode;
        if (code == IOCTL_CAIHONG_BACKLIGHT &&
            irp->SystemBuffer &&
            isl->Parameters.DeviceIoControl.InputBufferLength >= sizeof(CAIHONG_BL_REQ) &&
            isl->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(CAIHONG_BL_REQ)) {
            st = CaihongBacklightHandleIoctl((CAIHONG_BL_REQ *)irp->SystemBuffer);
            if (NT_SUCCESS(st)) info = sizeof(CAIHONG_BL_REQ);
        } else if (code == IOCTL_CAIHONG_SET_BOOT_TARGET) {
            st = STATUS_INVALID_PARAMETER;
            if (irp->SystemBuffer &&
                isl->Parameters.DeviceIoControl.InputBufferLength >= sizeof(uint32_t) &&
                isl->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(uint32_t)) {
                uint32_t magic = 0u;
                uint32_t readback = 0u;
                mem_copy(&magic, irp->SystemBuffer, sizeof(magic));
                /* User-mode DeviceIoControl on this control device dispatches at PASSIVE_LEVEL. */
                st = QpSetBootTarget(magic, &readback);
                if (NT_SUCCESS(st)) {
                    mem_copy(irp->SystemBuffer, &readback, sizeof(readback));
                    info = sizeof(readback);
                }
            }
        }
        irp->IoStatus.Status = st;
        irp->IoStatus.Information = info;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
    PWR_EXT *ext = (PWR_EXT *)fdo->DeviceExtension;
    NTSTATUS st = IoAcquireRemoveLockEx(&ext->RemoveLock, irp, "wpwr", 1, sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(st)) { irp->IoStatus.Status = st; irp->IoStatus.Information = 0; IofCompleteRequest(irp, IO_NO_INCREMENT); return st; }
    NTSTATUS stopSt = ext->StopLockInited ? IoAcquireRemoveLockEx(&ext->StopLock, irp, "wpwr", 1, sizeof(IO_REMOVE_LOCK)) : STATUS_DELETE_PENDING;
    if (irp->CurrentStackLocation->Parameters.DeviceIoControl.IoControlCode == IOCTL_SHENG_CHARGE_MODE) {
        ULONG mode = 0;
        if (!NT_SUCCESS(stopSt) || !ext->ReqCbObj) {
            st = STATUS_NO_SUCH_DEVICE;
        } else if (!irp->SystemBuffer ||
                   irp->CurrentStackLocation->Parameters.DeviceIoControl.InputBufferLength != sizeof(mode)) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            mem_copy(&mode, irp->SystemBuffer, sizeof(mode));
            st = STATUS_INVALID_PARAMETER;
            if (mode <= WINSHENG_CHARGE_MODE_BYPASS) {
                ExNotifyCallback(ext->ReqCbObj, (PVOID)(ULONG_PTR)WINSHENG_BATTMGR_REQ_CHARGE_MODE,
                                 (PVOID)(ULONG_PTR)mode);
                st = STATUS_SUCCESS; /* Delivery only, no hardware state implied. */
            }
        }
        if (NT_SUCCESS(stopSt)) IoReleaseRemoveLockEx(&ext->StopLock, irp, sizeof(IO_REMOVE_LOCK));
        IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
        irp->IoStatus.Status = st;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
    if (!NT_SUCCESS(stopSt) || !ext->ClassData) {
        if (NT_SUCCESS(stopSt)) IoReleaseRemoveLockEx(&ext->StopLock, irp, sizeof(IO_REMOVE_LOCK));
        IoSkipStack(irp);
        st = IofCallDriver(ext->LowerDevice, irp);
        IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
        return st;
    }
    st = BatteryClassIoctl(ext->ClassData, irp);
    if (st == STATUS_NOT_SUPPORTED) {
        /*
         * CRITICAL FIX (verified via 0x2B PANIC_STACK_SWITCH minidump):
         * On an ACPI PDO (ACPI\SHNG0003), forwarding unknown IOCTLs (such as
         * CAD.sys charging-arbitration notification IOCTLs) down to ACPI.sys
         * causes ACPI.sys to complete the IRP immediately with STATUS_SUCCESS,
         * which triggers CAD.sys's WDF completion routine to synchronously
         * re-send the IOCTL on the same stack until kernel stack overflow (0x2B).
         * Complete non-battery IOCTLs directly with STATUS_NOT_SUPPORTED instead.
         */
#if QCOMPWR_VERBOSE_LOG
        static volatile LONG unsup_logged = 0;
        if (__atomic_fetch_add(&unsup_logged, 1, __ATOMIC_RELAXED) < 6) {
            ULONG code = irp->CurrentStackLocation->Parameters.DeviceIoControl.IoControlCode;
            pwr_log_hex("WinQcomPower: unsup IOCTL completed C00000BB code=", code, 0u);
        }
#endif
        irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        st = STATUS_NOT_SUPPORTED;
    }
    IoReleaseRemoveLockEx(&ext->StopLock, irp, sizeof(IO_REMOVE_LOCK));
    IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
    return st;
}

static NTSTATUS PwrSystemControl(PDEVICE_OBJECT fdo, PIRP irp) {
#if QCOMPWR_VERBOSE_LOG
    static volatile LONG logged = 0;
    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 2) pwr_log_hex("WinQcomPower: cb SysCtrl mn=", irp->CurrentStackLocation->MinorFunction, 0);
#endif
    PWR_EXT *ext = (PWR_EXT *)fdo->DeviceExtension;
    NTSTATUS st = IoAcquireRemoveLockEx(&ext->RemoveLock, irp, "wpwr", 1, sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(st)) { irp->IoStatus.Status = st; irp->IoStatus.Information = 0; IofCompleteRequest(irp, IO_NO_INCREMENT); return st; }
    NTSTATUS stopSt = ext->StopLockInited ? IoAcquireRemoveLockEx(&ext->StopLock, irp, "wpwr", 1, sizeof(IO_REMOVE_LOCK)) : STATUS_DELETE_PENDING;
    if (!NT_SUCCESS(stopSt) || !ext->ClassData) {
        if (NT_SUCCESS(stopSt)) IoReleaseRemoveLockEx(&ext->StopLock, irp, sizeof(IO_REMOVE_LOCK));
        IoSkipStack(irp);
        st = IofCallDriver(ext->LowerDevice, irp);
        IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
        return st;
    }
    SYSCTL_IRP_DISPOSITION disp = IrpForward;
    st = BatteryClassSystemControl(ext->ClassData, &ext->WmiLibContext, fdo, irp, &disp);
    if (disp == IrpNotCompleted) {
        IofCompleteRequest(irp, IO_NO_INCREMENT);
    } else if (disp != IrpProcessed) {
        IoSkipStack(irp);
        st = IofCallDriver(ext->LowerDevice, irp);
    }
    IoReleaseRemoveLockEx(&ext->StopLock, irp, sizeof(IO_REMOVE_LOCK));
    IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
    return st;
}

/* v2.6.3.0: completion observer for IRP_MJ_POWER / IRP_MN_SET_POWER.
 * Runs at IRQL <= DISPATCH_LEVEL, so it only flags the desired re-assert and
 * wakes PwrWorker; BatteryClassUpdateData itself is always called at
 * PASSIVE_LEVEL from the worker and its return value can never block D0
 * resume (S0ix wake). */
static NTSTATUS PwrPowerComplete(PDEVICE_OBJECT dev, PIRP irp, PVOID ctx) {
    (void)dev;
    PWR_EXT *ext = (PWR_EXT *)ctx;
    if (ext && irp && NT_SUCCESS(irp->IoStatus.Status)) {
        PIO_STACK_LOCATION isl = irp->CurrentStackLocation;
        if (isl && isl->MinorFunction == IRP_MN_SET_POWER) {
            int32_t ptype = 0, pstate = 0;
            mem_copy(&ptype, &isl->Parameters.RawParams[0], sizeof(ptype));
            mem_copy(&pstate, &isl->Parameters.RawParams[4], sizeof(pstate));
            if (qfcp_is_power_resume((int32_t)isl->MinorFunction, ptype, pstate)) {
                __atomic_store_n(&ext->SmartChargeForce, 1L, __ATOMIC_RELEASE);
                KeSetEvent(&ext->WakeEvent, IO_NO_INCREMENT, FALSE);
            }
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS PwrPower(PDEVICE_OBJECT fdo, PIRP irp) {
    PWR_EXT *ext = (PWR_EXT *)fdo->DeviceExtension;
    NTSTATUS st = IoAcquireRemoveLockEx(&ext->RemoveLock, irp, "wpwr", 1, sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(st)) {
        PoStartNextPowerIrp(irp);
        irp->IoStatus.Status = st;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    }
    PoStartNextPowerIrp(irp);
    if (irp->CurrentStackLocation->MinorFunction == IRP_MN_SET_POWER) {
        IoCopyStackToNext(irp);
        PIO_STACK_LOCATION nxt = irp->CurrentStackLocation - 1;
        nxt->CompletionRoutine = PwrPowerComplete;
        nxt->Context = ext;
        nxt->Control = 0xE0u;
        st = PoCallDriver(ext->LowerDevice, irp);
    } else {
        IoSkipStack(irp);
        st = PoCallDriver(ext->LowerDevice, irp);
    }
    IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
    return st;
}

static NTSTATUS PwrCreateClose(PDEVICE_OBJECT fdo, PIRP irp) {
    if (fdo == g_BlControlDev) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp->IoStatus.Information = 0;
        IofCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    PWR_EXT *ext = (PWR_EXT *)fdo->DeviceExtension;
    NTSTATUS st = IoAcquireRemoveLockEx(&ext->RemoveLock, irp, "wpwr", 1, sizeof(IO_REMOVE_LOCK));
    if (!NT_SUCCESS(st)) { irp->IoStatus.Status = st; irp->IoStatus.Information = 0; IofCompleteRequest(irp, IO_NO_INCREMENT); return st; }
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    IoReleaseRemoveLockEx(&ext->RemoveLock, irp, sizeof(IO_REMOVE_LOCK));
    return STATUS_SUCCESS;
}

static NTSTATUS PwrAddDevice(PDRIVER_OBJECT drv, PDEVICE_OBJECT pdo) {
    PDEVICE_OBJECT fdo = NULL;
    NTSTATUS st = IoCreateDevice(drv, sizeof(PWR_EXT), NULL, FILE_DEVICE_BATTERY, FILE_DEVICE_SECURE_OPEN, FALSE, &fdo);
    if (!NT_SUCCESS(st) || !fdo) return st;
    PWR_EXT *ext = (PWR_EXT *)fdo->DeviceExtension;
    mem_zero(ext, sizeof(*ext));
    ext->Fdo = fdo; ext->Pdo = pdo;
    IoInitializeRemoveLockEx(&ext->RemoveLock, 0x52575052u, 0, 0, sizeof(IO_REMOVE_LOCK));
    KeInitializeEvent(&ext->StateLock, SynchronizationEvent, TRUE);
    KeInitializeEvent(&ext->WakeEvent, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&ext->SnapSpinLock);
    ext->WmiLibContext.GuidCount = 0;
    ext->WmiLibContext.QueryWmiRegInfo = PwrQueryWmiReg;
    ext->WmiLibContext.QueryWmiDataBlock = PwrQueryWmiData;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!ext->LowerDevice) { IoDeleteDevice(fdo); return STATUS_NO_SUCH_DEVICE; }
    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID PwrUnload(PDRIVER_OBJECT drv) {
    (void)drv;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg);
PVOID gPwrRelocAnchors[2] = { (PVOID)&DriverEntry, (PVOID)&PwrUnload };

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg) {
    (void)reg;
    g_PwrDriver = drv;
    drv->DriverUnload = PwrUnload;
    drv->DriverExtension->AddDevice = PwrAddDevice;
    drv->MajorFunction[IRP_MJ_CREATE]         = PwrCreateClose;
    drv->MajorFunction[IRP_MJ_CLOSE]          = PwrCreateClose;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PwrDeviceControl;
    drv->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = PwrSystemControl;
    drv->MajorFunction[IRP_MJ_POWER]          = PwrPower;
    drv->MajorFunction[IRP_MJ_PNP]            = PwrPnp;
    return STATUS_SUCCESS;
}

#endif /* !QCOMPOWER_BOOT_TARGET_HOST_TEST */
