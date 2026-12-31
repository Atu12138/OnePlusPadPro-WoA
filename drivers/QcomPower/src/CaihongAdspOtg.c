/*
 * CaihongAdspOtg.c - OPD2404 (SM8650 / OnePlus Pad Pro) ADSP PAS PIL Loader,
 * SMEM GLink PMIC_RTR_ADSP_APPS client, OPLUS 5V OTG VBUS boost controller,
 * and real battery telemetry publisher for Windows 11 ARM64.
 *
 * Verified OPD2404 SM8650 hardware map (from live.dts & PadPmicGlink.cpp):
 *   - ADSP DTB carveout: 0x9DE80000 (512 KiB, PAS ID 36)
 *   - ADSP FW  carveout: 0x9DF00000 (82.5 MiB, PAS ID 1)
 *   - SMEM:              0x81D00000 (2 MiB, APPS=0 <-> ADSP=2)
 *   - TCSR HW Mutex 3:   0x01F43000
 *   - IPCC:              0x00406000 (SEND_ID=+0x0C, LPASS=3, GLINK=0, SMP2P=2)
 *   - AOSS QMP:          0x0C300000
 *   - CMD_DB / RSC DRV2: 0x81C60000 / 0x17A20000 (TCS 1 for ADSP proxy votes)
 *   - OPLUS PMIC GLINK:  owner=32778 (0x800A), USB_SET=0x33:
 *       prop 17 = OPLUS_USB_OTG_AP_ENABLE (1)
 *       prop 18 = OPLUS_USB_OTG_SWITCH (1)
 *       prop 22 = OPLUS_USB_TYPEC_MODE (0=DRP)
 *       prop 24 = OPLUS_USB_OTG_VBUS_REGULATOR_ENABLE (1=5V boost ON, 0=OFF)
 */
#include <stdint.h>
#include <stddef.h>
#include "QcomSmem.h"
#include "QcomGlink.h"
#include "winsheng_battmgr_ipc.h"
#include "CaihongAudioIpc.h"
#include "CaihongAdspSensorIpc.h"
#include "CaihongSc8547.h"
#include "qcompower_fc_policy.h"

typedef int32_t  NTSTATUS;
typedef uint8_t  BOOLEAN, UCHAR;
typedef uint16_t USHORT, WCHAR;
typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef uint64_t ULONGLONG, ULONG_PTR, SIZE_T;
typedef int64_t  LONGLONG;
typedef void     VOID, *PVOID, *HANDLE;
typedef const uint16_t *PCWSTR;
typedef struct { LONGLONG QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef LARGE_INTEGER PHYSICAL_ADDRESS;
typedef struct { USHORT Length, MaximumLength; ULONG _pad; WCHAR *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct { union { NTSTATUS Status; PVOID Pointer; }; ULONG_PTR Information; } IO_STATUS_BLOCK, *PIO_STATUS_BLOCK;
typedef struct {
    ULONG Length, _pad0;
    HANDLE RootDirectory;
    PUNICODE_STRING ObjectName;
    ULONG Attributes, _pad1;
    PVOID SecurityDescriptor, SecurityQualityOfService;
} OBJECT_ATTRIBUTES, *POBJECT_ATTRIBUTES;
typedef struct _CALLBACK_OBJECT *PCALLBACK_OBJECT;

#define FALSE 0
#define TRUE  1
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define OBJ_PERMANENT        0x00000010u
#define OBJ_CASE_INSENSITIVE 0x00000040u
#define OBJ_KERNEL_HANDLE    0x00000200u
#define MmNonCached          0
#define MmWriteCombined      2

__declspec(dllimport) PVOID MmMapIoSpace(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG CacheType);
__declspec(dllimport) VOID  MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) PVOID MmAllocateContiguousMemorySpecifyCache(SIZE_T NumberOfBytes, PHYSICAL_ADDRESS Low, PHYSICAL_ADDRESS High, PHYSICAL_ADDRESS Boundary, ULONG CacheType);
__declspec(dllimport) VOID  MmFreeContiguousMemorySpecifyCache(PVOID BaseAddress, SIZE_T NumberOfBytes, ULONG CacheType);
__declspec(dllimport) PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID BaseAddress);
__declspec(dllimport) PVOID ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) VOID  ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Interval);
__declspec(dllimport) VOID  KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER PerformanceFrequency);
__declspec(dllimport) VOID  RtlInitUnicodeString(PUNICODE_STRING DestinationString, PCWSTR SourceString);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, PIO_STATUS_BLOCK IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS ZwReadFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PIO_STATUS_BLOCK IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PIO_STATUS_BLOCK IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
__declspec(dllimport) NTSTATUS ZwOpenKey(HANDLE *KeyHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes);
__declspec(dllimport) NTSTATUS ZwQueryValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName, ULONG KeyValueInformationClass, PVOID KeyValueInformation, ULONG Length, ULONG *ResultLength);
__declspec(dllimport) NTSTATUS ZwCreateKey(HANDLE *KeyHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, ULONG TitleIndex, PUNICODE_STRING Class, ULONG CreateOptions, ULONG *Disposition);
__declspec(dllimport) NTSTATUS ZwSetValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName, ULONG TitleIndex, ULONG Type, PVOID Data, ULONG DataSize);
#define KEY_QUERY_VALUE 0x0001U
#define KEY_SET_VALUE   0x0002U
#define REG_DWORD       4U
#define KeyValuePartialInformation 2U
typedef uint64_t KSPIN_LOCK;
typedef uint8_t  KIRQL;
typedef struct __attribute__((aligned(8))) { uint64_t Opaque[4]; } KEVENT, *PKEVENT;
__declspec(dllimport) PVOID ExRegisterCallback(PCALLBACK_OBJECT CallbackObject, VOID (*CallbackFunction)(PVOID, PVOID, PVOID), PVOID CallbackContext);
__declspec(dllimport) VOID ExUnregisterCallback(PVOID CallbackRegistration);
__declspec(dllimport) VOID KeInitializeSpinLock(KSPIN_LOCK *SpinLock);
__declspec(dllimport) KIRQL KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK *SpinLock);
__declspec(dllimport) VOID KeReleaseSpinLock(KSPIN_LOCK *SpinLock, KIRQL NewIrql);
__declspec(dllimport) VOID KeInitializeEvent(PKEVENT Event, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG KeSetEvent(PKEVENT Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS ExCreateCallback(PCALLBACK_OBJECT *CallbackObject, POBJECT_ATTRIBUTES ObjectAttributes, BOOLEAN Create, BOOLEAN AllowMultipleCallbacks);
__declspec(dllimport) VOID ExNotifyCallback(PCALLBACK_OBJECT CallbackObject, PVOID Argument1, PVOID Argument2);
__declspec(dllimport) VOID ObfDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, VOID (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInfo);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG WaitReason, char WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout);
__declspec(dllimport) PVOID KeGetCurrentThread(VOID);
__declspec(dllimport) LONG  KeSetPriorityThread(PVOID Thread, LONG Priority);
#define LOW_REALTIME_PRIORITY 16

#define PA_ADSP_DTB_BASE        0x9DE80000ULL
#define SZ_ADSP_DTB_REGION      0x00080000U
#define PA_ADSP_FW_BASE         0x9DF00000ULL
#define SZ_ADSP_FW_REGION       0x05280000U
#define PA_SMEM_BASE            0x81D00000ULL
#define SZ_SMEM                 0x00200000U
#define PA_TCSR_MUTEX3          0x01F43000ULL
#define PA_IPCC_BASE            0x00406000ULL  /* SM8650 ipcc@406000 */
#define PA_QMP_BASE             0x0C300000ULL
#define PA_CMD_DB_BASE          0x81C60000ULL
#define PA_RSC_DRV2_BASE        0x17A20000ULL

#define PAS_ID_ADSP             1ULL
#define PAS_ID_ADSP_DTB         36ULL

#define SMEM_HOST_APPS          0U
#define SMEM_HOST_ADSP          2U
#define SMEM_SMP2P_ADSP_OUT     429U
#define SMEM_SMP2P_ADSP_IN      443U
#define SMEM_GLINK_DESC         478U
#define SMEM_GLINK_FIFO_0       479U
#define SMEM_GLINK_FIFO_1       480U
#define SMP2P_MAGIC             0x504D5324U
#define SMP2P_ITEM_BYTES        340U

#define IPCC_SEND_ID_OFF        0x00CU
#define IPCC_CLIENT_LPASS       3U
#define IPCC_SIGNAL_GLINK       0U
#define IPCC_SIGNAL_SMP2P       2U
#define IPCC_ID(c, s)           ((((uint32_t)(c)) << 16) | ((uint32_t)(s) & 0xFFFFU))

/* OPLUS SM8650 PMIC GLINK constants (verified from PadPmicGlink.cpp) */
#define PMIC_OWNER_BATTMGR      32778U
#define PMIC_OWNER_ALTMODE      32780U  /* 0x800C: USB-C DisplayPort AltMode */
#define PMIC_TYPE_REQ_RESP      1U
#define PMIC_TYPE_NOTIFY        2U

/* USB-C AltMode owner 32780 ops / SVID / packed callback contract */
#define ALTMODE_OP_PAN          0x15U
#define ALTMODE_PAN_EN          0x10U
#define ALTMODE_PAN_ACK         0x11U
#define ALTMODE_OP_NOTIFY_IND   0x16U
#define ALTMODE_OP_SC8180X_IND  0x13U
#define ALTMODE_SVID_DP         0xFF01U
#define ALTMODE_PACK_MAGIC      0x5AU
#define ALTMODE_REQ_RESYNC      0x5A000001U
#define BC_SET_NOTIFY_REQ       0x04U
#define BC_NOTIFY_IND           0x07U
#define BC_BATTERY_GET          0x30U
#define BC_BATTERY_SET          0x31U
#define BC_USB_GET              0x32U
#define BC_USB_SET              0x33U

#define USB_PROP_ONLINE         0U
#define USB_PROP_VOLT_NOW       1U
#define USB_PROP_VOLT_MAX       2U
#define USB_PROP_CURR_NOW       3U
#define USB_PROP_CURR_MAX       4U
#define USB_PROP_INPUT_LIMIT    5U
#define USB_PROP_TYPE           6U
#define USB_PROP_ADAP_TYPE      7U
#define USB_PROP_ADAPTER_SUBTYPE 13U
#define USB_PROP_VBUS_COLLAPSE  14U
#define USB_PROP_OTG_AP_EN      17U
#define USB_PROP_OTG_SWITCH     18U
#define USB_PROP_CC_ORI         20U
#define USB_PROP_CID_STATUS     21U
#define USB_PROP_TYPEC_MODE     22U
#define USB_PROP_OTG_VBUS_EN    24U

/* OPD2404 oplus_chg_v2.ko BC_BATTERY_GET property IDs (verified from stock vendor dlkm) */
#define BATT_PROP_STATUS        0U
#define BATT_PROP_HEALTH        1U
#define BATT_PROP_PRESENT       2U
#define BATT_PROP_CHARGE_TYPE   3U
#define BATT_PROP_CAPACITY      4U
#define BATT_PROP_VOLT_NOW      7U
#define BATT_PROP_VOLT_MAX      8U
#define BATT_PROP_CURR_NOW      9U
#define BATT_PROP_FAST_CHARGE_CURRENT 10U  /* ADSP fast-charge current (FCC) limit, uA */
#define BATT_PROP_FCC           BATT_PROP_FAST_CHARGE_CURRENT
#define BATT_PROP_TEMP          12U
#define BATT_PROP_CHARGE_COUNTER 14U
#define BATT_PROP_DESIGN_CAP    16U
#define BATT_PROP_FULL_CAP      17U
#define BATT_PROP_CHARGER_EN    24U
#define BATT_PROP_PD_CONFIG     25U
#define BATT_PROP_QC_CONFIG     26U

/* valid_mask bits (legacy low bits kept stable) */
#define VM_SOC          (1U << 0)
#define VM_VOLT         (1U << 1)
#define VM_CURR         (1U << 2)
#define VM_TEMP         (1U << 3)
#define VM_USB_ONLINE   (1U << 4)
#define VM_USB_VOLT     (1U << 5)
#define VM_CID          (1U << 6)
#define VM_TYPEC_MODE   (1U << 7)
#define VM_CC_ORI       (1U << 8)
#define VM_BATT_STATUS  (1U << 9)
#define VM_FULL_MAH     (1U << 11)
#define VM_HEALTH       (1U << 12)
#define VM_PRESENT      (1U << 13)
#define VM_CHARGE_TYPE  (1U << 14)
#define VM_VOLT_MAX     (1U << 15)
#define VM_CHARGE_CNT   (1U << 16)
#define VM_DESIGN_MAH   (1U << 17)
#define VM_USB_CURR     (1U << 18)
#define VM_USB_CURR_MAX (1U << 19)
#define VM_USB_LIMIT    (1U << 20)
#define VM_USB_TYPE     (1U << 21)
#define VM_USB_ADAP     (1U << 22)
#define VM_USB_VOLT_MAX (1U << 23)
#define VM_USB_SUBTYPE  (1U << 24)
#define VM_VBUS_COLLAPSE (1U << 25)
#define VM_CHARGER_EN   (1U << 26)

#define BC_OTG_ENABLE           0x50U
#define BC_OTG_DISABLE          0x51U
#define BC_CID_DETECT           0x53U
#define BC_TYPEC_STATE_CHG      0x55U
#define BC_PLUGIN_IRQ           0x57U

#define TAG_ADSP                0x50534441U /* 'ADSP' */

static const WCHAR g_AdspLogPath[] = L"\\??\\C:\\Users\\Public\\caihong_adsp_otg.log";

static void a_zero(void *p, size_t n) {
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0; i < n; i++) b[i] = 0;
}
static void a_copy(void *d, const void *s, size_t n) {
    uint8_t *dst = (uint8_t *)d;
    const uint8_t *src = (const uint8_t *)s;
    for (size_t i = 0; i < n; i++) dst[i] = src[i];
}
static void a_sleep_ms(uint32_t ms) {
    LARGE_INTEGER iv;
    iv.QuadPart = -10000LL * (LONGLONG)ms;
    (void)KeDelayExecutionThread(0, FALSE, &iv);
}
static uint64_t a_now_ms(void) {
    LARGE_INTEGER f, t;
    t = KeQueryPerformanceCounter(&f);
    if (f.QuadPart <= 0) return 0;
    return (uint64_t)(t.QuadPart * 1000ULL / (uint64_t)f.QuadPart);
}
static inline uint32_t rd32(volatile uint8_t *b, uint32_t o) {
    __asm__ volatile("dmb sy" ::: "memory");
    uint32_t v = *(const volatile uint32_t *)(b + o);
    __asm__ volatile("dmb sy" ::: "memory");
    return v;
}
static inline void wr32(volatile uint8_t *b, uint32_t o, uint32_t v) {
    __asm__ volatile("dmb sy" ::: "memory");
    *(volatile uint32_t *)(b + o) = v;
    __asm__ volatile("dmb sy" ::: "memory");
}
static uint16_t le16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)le16(p) | ((uint32_t)le16(p + 2) << 16); }

static void a_log_raw(const char *s, size_t len) {
    UNICODE_STRING u;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK isb;
    HANDLE h = NULL;
    RtlInitUnicodeString(&u, g_AdspLogPath);
    a_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &u;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    if (NT_SUCCESS(ZwCreateFile(&h, 0x00100004U /*FILE_APPEND_DATA|SYNCHRONIZE*/, &oa, &isb,
                                NULL, 0x80U, 3U, 3U /*FILE_OPEN_IF*/, 0x20U, NULL, 0)) && h) {
        (void)ZwWriteFile(h, NULL, NULL, NULL, &isb, (PVOID)s, (ULONG)len, NULL, NULL);
        ZwClose(h);
    }
}
static void a_log(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    a_log_raw(s, n);
}
static void a_hex(char *dst, size_t cap, size_t *pos, uint64_t v) {
    static const char hx[] = "0123456789abcdef";
    char tmp[16];
    int k = 0;
    if (!v) tmp[k++] = '0';
    else while (v && k < 16) { tmp[k++] = hx[v & 0xF]; v >>= 4; }
    while (k-- > 0 && *pos + 1 < cap) dst[(*pos)++] = tmp[k];
}
static void a_str(char *dst, size_t cap, size_t *pos, const char *s) {
    while (*s && *pos + 1 < cap) dst[(*pos)++] = *s++;
}
static void a_u32(char *dst, size_t cap, size_t *pos, uint32_t v) {
    char tmp[12];
    int k = 0;
    if (!v) tmp[k++] = '0';
    else while (v > 0U && k < (int)sizeof(tmp)) { tmp[k++] = (char)('0' + (v % 10U)); v /= 10U; }
    while (k-- > 0 && *pos + 1 < cap) dst[(*pos)++] = tmp[k];
}
static void a_log_kv(const char *tag, uint64_t a, uint64_t b, uint64_t c) {
    char buf[160];
    size_t p = 0;
    a_str(buf, sizeof(buf), &p, tag);
    a_str(buf, sizeof(buf), &p, " 0x"); a_hex(buf, sizeof(buf), &p, a);
    a_str(buf, sizeof(buf), &p, " 0x"); a_hex(buf, sizeof(buf), &p, b);
    a_str(buf, sizeof(buf), &p, " 0x"); a_hex(buf, sizeof(buf), &p, c);
    a_str(buf, sizeof(buf), &p, "\r\n");
    a_log_raw(buf, p);
}

static volatile uint8_t *map_io(uint64_t pa, size_t sz, ULONG cache) {
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)pa;
    return (volatile uint8_t *)MmMapIoSpace(p, sz, cache);
}

static void smc_call(uint64_t r[8]) {
    register uint64_t x0 __asm__("x0") = r[0];
    register uint64_t x1 __asm__("x1") = r[1];
    register uint64_t x2 __asm__("x2") = r[2];
    register uint64_t x3 __asm__("x3") = r[3];
    register uint64_t x4 __asm__("x4") = r[4];
    register uint64_t x5 __asm__("x5") = r[5];
    register uint64_t x6 __asm__("x6") = r[6];
    register uint64_t x7 __asm__("x7") = r[7];
    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
                     :: "memory");
    r[0] = x0; r[1] = x1; r[2] = x2; r[3] = x3;
    r[4] = x4; r[5] = x5; r[6] = x6; r[7] = x7;
}

static BOOLEAN scm_call64(uint64_t fid, uint64_t arginfo,
                          uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t *out0, uint64_t *out1) {
    uint64_t r[8] = { fid, arginfo, a0, a1, a2, a3, 0, 0 };
    uint32_t busy = 0;
    for (uint32_t t = 0; t < 10000U; t++) {
        smc_call(r);
        if (r[0] == 1ULL) { r[0] = 1ULL; continue; }
        if (r[0] == (uint64_t)(int64_t)-12 && busy < 20U) {
            busy++;
            a_sleep_ms(30);
            r[0] = fid; r[1] = arginfo; r[2] = a0; r[3] = a1; r[4] = a2; r[5] = a3; r[6] = 0; r[7] = 0;
            continue;
        }
        if (out0) *out0 = r[0];
        if (out1) *out1 = r[1];
        return (r[0] == 0ULL && r[1] == 0ULL);
    }
    if (out0) *out0 = r[0];
    if (out1) *out1 = 0ULL;
    return FALSE;
}

static BOOLEAN poll_mask(volatile uint8_t *b, uint32_t off, uint32_t mask, uint32_t want, uint32_t ms) {
    for (uint32_t t = 0; t < ms; t++) {
        if ((rd32(b, off) & mask) == want) return TRUE;
        a_sleep_ms(1);
    }
    return FALSE;
}

/* AOSS QMP send ("{class: image, res: load_state, name: adsp, val: on}") via SM8650 IPCC 0x406000 */
static BOOLEAN aoss_qmp_send(const char *msg) {
    volatile uint8_t *qmp  = map_io(PA_QMP_BASE, 0x1000U, MmNonCached);
    volatile uint8_t *ipcc = map_io(PA_IPCC_BASE, 0x1000U, MmNonCached);
    BOOLEAN ok = FALSE;
    if (qmp && ipcc) {
        uint32_t magic = rd32(qmp, 0x00U), ver = rd32(qmp, 0x04U);
        uint32_t mlink = rd32(qmp, 0x24U), mlack = rd32(qmp, 0x28U);
        uint32_t mch   = rd32(qmp, 0x2CU), mcack = rd32(qmp, 0x30U);
        uint32_t msz   = rd32(qmp, 0x34U), off   = rd32(qmp, 0x38U);
        if (magic == 0x4D41494CU && ver == 1U && off >= 0x3CU && off + 100U <= 0x400U) {
            BOOLEAN rdy = TRUE;
            if ((mlink & 0xFFFFU) != 0xFFFFU || (mlack & 0xFFFFU) != 0xFFFFU) {
                wr32(qmp, 0x10U, rd32(qmp, 0x0CU));
                wr32(qmp, 0x24U, 0x0000FFFFU);
                wr32(ipcc, IPCC_SEND_ID_OFF, 0U);
                rdy = poll_mask(qmp, 0x28U, 0xFFFFU, 0xFFFFU, 500U);
            }
            if (rdy && ((mch & 0xFFFFU) != 0xFFFFU || (mcack & 0xFFFFU) != 0xFFFFU)) {
                wr32(qmp, 0x2CU, 0x0000FFFFU);
                wr32(ipcc, IPCC_SEND_ID_OFF, 0U);
                rdy = poll_mask(qmp, 0x14U, 0xFFFFU, 0xFFFFU, 500U);
                if (rdy) {
                    wr32(qmp, 0x18U, 0x0000FFFFU);
                    wr32(ipcc, IPCC_SEND_ID_OFF, 0U);
                    rdy = poll_mask(qmp, 0x30U, 0xFFFFU, 0xFFFFU, 500U);
                }
            }
            if (rdy && poll_mask(qmp, off, 0xFFFFFFFFU, 0U, 200U)) {
                uint8_t buf[96]; a_zero(buf, sizeof(buf));
                uint32_t len = 0;
                while (len < 92U && msg[len]) { buf[len] = (uint8_t)msg[len]; len++; }
                uint32_t txLen = (len + 4U) & ~3U;
                if (txLen < 64U) txLen = 64U;
                if (msz >= 4U && txLen + 4U > msz) txLen = (msz - 4U) & ~3U;
                for (uint32_t i = 0; i < txLen; i += 4U) {
                    wr32(qmp, off + 4U + i, le32(buf + i));
                }
                wr32(qmp, off, txLen);
                (void)rd32(qmp, off);
                wr32(ipcc, IPCC_SEND_ID_OFF, 0U);
                ok = poll_mask(qmp, off, 0xFFFFFFFFU, 0U, 1000U);
                if (!ok) wr32(qmp, off, 0U);
            }
        }
    }
    if (ipcc) MmUnmapIoSpace((PVOID)ipcc, 0x1000U);
    if (qmp)  MmUnmapIoSpace((PVOID)qmp, 0x1000U);
    return ok;
}

/* CMD_DB + RPMh TCS 1 helper for ADSP proxy votes */
static uint32_t cmd_db_arc_find(const uint8_t *db, const char *name, uint16_t minVlvl, uint32_t *outIdx) {
    if (le32(db + 4) != 0x0C0330DBU) return 0;
    uint8_t id[8] = {0};
    for (int i = 0; i < 8 && name[i]; i++) id[i] = (uint8_t)name[i];
    for (int s = 0; s < 8; s++) {
        const uint8_t *sl = db + 8 + 16 * s;
        if (!le16(sl)) break;
        size_t ho = 144U + le16(sl + 2), doff = 144U + le16(sl + 4), cnt = le16(sl + 6);
        if (ho + cnt * 24U > 0x20000U) return 0;
        for (size_t e = 0; e < cnt; e++) {
            const uint8_t *en = db + ho + 24 * e;
            int eq = 1;
            for (int k = 0; k < 8; k++) if (en[k] != id[k]) { eq = 0; break; }
            if (!eq) continue;
            uint32_t addr = le32(en + 16);
            uint16_t alen = le16(en + 20), aoff = le16(en + 22);
            uint32_t idx = 0;
            if (outIdx && alen >= 2U && doff + aoff + alen <= 0x20000U) {
                uint32_t n = alen >> 1;
                if (n > 16U) n = 16U;
                for (uint32_t l = 0; l < n; l++) {
                    uint16_t lv = le16(db + doff + aoff + l * 2U);
                    if (l > 0 && lv == 0) break;
                    idx = l;
                    if (lv >= minVlvl) break;
                }
                *outIdx = idx;
            }
            return addr;
        }
    }
    return 0;
}

static void rpmh_tcs1_write(volatile uint8_t *rsc, uint32_t addr, uint32_t val) {
    uint32_t drv_maj = (rd32(rsc, 0) >> 16) & 0xFFU;
    uint32_t tcs = 0x0D00U + 672U; /* TCS 1 */
    uint32_t wait  = tcs + ((drv_maj >= 3U) ? 0x20U : 0x10U);
    uint32_t ctrl  = tcs + ((drv_maj >= 3U) ? 0x24U : 0x14U);
    uint32_t cmden = tcs + ((drv_maj >= 3U) ? 0x2CU : 0x1CU);
    uint32_t msgid = tcs + ((drv_maj >= 3U) ? 0x34U : 0x30U);
    uint32_t caddr = tcs + ((drv_maj >= 3U) ? 0x38U : 0x34U);
    uint32_t cdata = tcs + ((drv_maj >= 3U) ? 0x3CU : 0x38U);
    wr32(rsc, 0x0D00U, rd32(rsc, 0x0D00U) | 2U);
    wr32(rsc, ctrl, 0U);
    wr32(rsc, 0x0D08U, 2U);
    wr32(rsc, msgid, 8U | (1U << 8) | (1U << 16));
    wr32(rsc, caddr, addr);
    wr32(rsc, cdata, val);
    wr32(rsc, wait, 1U);
    wr32(rsc, cmden, 1U);
    wr32(rsc, ctrl, 1U << 16);
    wr32(rsc, ctrl, (1U << 16) | (1U << 24));
    a_sleep_ms(2);
    wr32(rsc, 0x0D08U, 2U);
    wr32(rsc, ctrl, 0U);
    wr32(rsc, cmden, 0U);
}

static void build_fw_path(WCHAR *dst, const WCHAR *dir, const WCHAR *base, int seg) {
    size_t p = 0;
    while (*dir && p < 240) dst[p++] = *dir++;
    dst[p++] = L'\\';
    while (*base && p < 250) dst[p++] = *base++;
    dst[p++] = L'.';
    if (seg < 0) {
        dst[p++] = L'm'; dst[p++] = L'd'; dst[p++] = L't';
    } else {
        dst[p++] = L'b';
        dst[p++] = (WCHAR)(L'0' + ((seg / 10) % 10));
        dst[p++] = (WCHAR)(L'0' + (seg % 10));
    }
    dst[p] = 0;
}

static BOOLEAN load_elf_split(const WCHAR *dir, const WCHAR *name, uint64_t pasId,
                              uint64_t carvePa, uint32_t carveSz,
                              PVOID *outMeta, SIZE_T *outMetaSz) {
    WCHAR path[280];
    build_fw_path(path, dir, name, -1);
    UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK isb; HANDLE fh = NULL;
    RtlInitUnicodeString(&u, path);
    a_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa); oa.ObjectName = &u; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    NTSTATUS st = ZwCreateFile(&fh, 0x00120089U, &oa, &isb, NULL, 0, 3U, 1U, 0x20U, NULL, 0);
    if (!NT_SUCCESS(st) || !fh) {
        a_log_kv("[PIL] open mdt fail", pasId, (uint32_t)st, 0);
        return FALSE;
    }
    uint8_t *mdt = (uint8_t *)ExAllocatePool2(0x40ULL, 65536U, TAG_ADSP);
    if (!mdt) { ZwClose(fh); return FALSE; }
    LARGE_INTEGER off0 = { .QuadPart = 0 };
    st = ZwReadFile(fh, NULL, NULL, NULL, &isb, mdt, 65536U, &off0, NULL);
    ZwClose(fh);
    uint32_t mdtLen = (uint32_t)isb.Information;
    if (!NT_SUCCESS(st) || mdtLen < 52U || mdt[0] != 0x7F || mdt[1] != 'E' || mdt[2] != 'L' || mdt[3] != 'F') {
        ExFreePoolWithTag(mdt, TAG_ADSP);
        return FALSE;
    }
    uint32_t phoff = le32(mdt + 28), phnum = le16(mdt + 44);
    if (phoff + phnum * 32U > mdtLen) { ExFreePoolWithTag(mdt, TAG_ADSP); return FALSE; }

    uint64_t minPa = ~0ULL, maxPa = 0;
    BOOLEAN reloc = FALSE;
    for (uint32_t i = 0; i < phnum; i++) {
        const uint8_t *ph = mdt + phoff + i * 32U;
        uint32_t pt = le32(ph), fl = le32(ph + 24), pa = le32(ph + 12), ms = le32(ph + 20);
        if (pt != 1U || ((fl >> 24) & 7U) == 2U || ms == 0U) continue;
        if (fl & (1U << 27)) reloc = TRUE;
        if (pa < minPa) minPa = pa;
        uint64_t e = ((uint64_t)pa + ms + 0xFFFULL) & ~0xFFFULL;
        if (e > maxPa) maxPa = e;
    }
    if (minPa >= maxPa || (maxPa - minPa) > carveSz) {
        a_log_kv("[PIL] bad range", pasId, minPa, maxPa);
        ExFreePoolWithTag(mdt, TAG_ADSP);
        return FALSE;
    }

    SIZE_T metaSz = ((SIZE_T)mdtLen + 0xFFFU) & ~(SIZE_T)0xFFFU;
    PHYSICAL_ADDRESS lo = { .QuadPart = 0 }, hi = { .QuadPart = 0xFFFFFFFFULL }, bnd = { .QuadPart = 0 };
    PVOID metaVa = MmAllocateContiguousMemorySpecifyCache(metaSz, lo, hi, bnd, MmNonCached);
    if (!metaVa) { ExFreePoolWithTag(mdt, TAG_ADSP); return FALSE; }
    a_copy(metaVa, mdt, mdtLen);
    __asm__ volatile("dsb sy" ::: "memory");
    uint64_t metaPa = (uint64_t)MmGetPhysicalAddress(metaVa).QuadPart;

    uint64_t r0 = ~0ULL, r1 = 0;
    if (!scm_call64(0x42000201ULL, 2ULL | (2ULL << 6), pasId, metaPa, 0, 0, &r0, &r1)) {
        a_log_kv("[PIL] PAS_INIT fail", pasId, r0, r1);
        MmFreeContiguousMemorySpecifyCache(metaVa, metaSz, MmNonCached);
        ExFreePoolWithTag(mdt, TAG_ADSP);
        return FALSE;
    }
    if (reloc) {
        if (!scm_call64(0x42000202ULL, 3ULL, pasId, carvePa, maxPa - minPa, 0, &r0, &r1)) {
            a_log_kv("[PIL] PAS_MEM fail", pasId, r0, r1);
            MmFreeContiguousMemorySpecifyCache(metaVa, metaSz, MmNonCached);
            ExFreePoolWithTag(mdt, TAG_ADSP);
            return FALSE;
        }
    }

    uint8_t *chunk = (uint8_t *)ExAllocatePool2(0x40ULL, 65536U, TAG_ADSP);
    BOOLEAN ok = (chunk != NULL);
    uint64_t baseOff = reloc ? minPa : carvePa;
    for (uint32_t i = 0; i < phnum && ok; i++) {
        const uint8_t *ph = mdt + phoff + i * 32U;
        uint32_t pt = le32(ph), fl = le32(ph + 24), pa32 = le32(ph + 12);
        uint32_t fs = le32(ph + 16), ms = le32(ph + 20);
        if (pt != 1U || ((fl >> 24) & 7U) == 2U || ms == 0U) continue;
        uint64_t dstPa = carvePa + ((uint64_t)pa32 - baseOff);
        uint64_t mapPa = dstPa & ~0xFFFULL;
        uint32_t lead  = (uint32_t)(dstPa - mapPa);
        SIZE_T mapSz   = ((SIZE_T)lead + ms + 0xFFFU) & ~(SIZE_T)0xFFFU;
        volatile uint8_t *dst = map_io(mapPa, mapSz, MmWriteCombined);
        if (!dst) { ok = FALSE; break; }
        if (fs > 0U) {
            build_fw_path(path, dir, name, (int)i);
            RtlInitUnicodeString(&u, path);
            HANDLE sh = NULL;
            if (!NT_SUCCESS(ZwCreateFile(&sh, 0x00120089U, &oa, &isb, NULL, 0, 3U, 1U, 0x20U, NULL, 0))) {
                MmUnmapIoSpace((PVOID)dst, mapSz);
                ok = FALSE;
                break;
            }
            uint32_t done = 0;
            while (done < fs) {
                LARGE_INTEGER roff = { .QuadPart = done };
                ULONG want = (fs - done > 65536U) ? 65536U : (fs - done);
                if (!NT_SUCCESS(ZwReadFile(sh, NULL, NULL, NULL, &isb, chunk, want, &roff, NULL)) || !isb.Information) break;
                uint32_t got = (uint32_t)isb.Information;
                for (uint32_t k = 0; k < got; k++) dst[lead + done + k] = chunk[k];
                done += got;
            }
            ZwClose(sh);
            if (done != fs) { MmUnmapIoSpace((PVOID)dst, mapSz); ok = FALSE; break; }
        }
        for (uint32_t k = fs; k < ms; k++) dst[lead + k] = 0;
        __asm__ volatile("dsb sy" ::: "memory");
        MmUnmapIoSpace((PVOID)dst, mapSz);
    }
    if (chunk) ExFreePoolWithTag(chunk, TAG_ADSP);
    ExFreePoolWithTag(mdt, TAG_ADSP);
    if (!ok) {
        MmFreeContiguousMemorySpecifyCache(metaVa, metaSz, MmNonCached);
        return FALSE;
    }
    *outMeta = metaVa;
    *outMetaSz = metaSz;
    return TRUE;
}

#define AUD_TX_RING_SLOTS       32U
#define AUD_MAX_PKT_BYTES       512U
#define AUD_RX_RING_SLOTS       32U

typedef struct {
    uint32_t len;
    uint8_t  data[AUD_MAX_PKT_BYTES];
} AUD_PKT_SLOT;

#define LINK_TX_RING_SLOTS      16U
#define LINK_RX_RING_SLOTS      16U
#define QRTR_MAX_PKT_BYTES      4096U
#define FRPC_MAX_PKT_BYTES      128U
typedef struct {
    uint32_t len;
    uint8_t  data[QRTR_MAX_PKT_BYTES];
} QRTR_SLOT;
typedef struct {
    uint32_t len;
    uint8_t  data[FRPC_MAX_PKT_BYTES];
} FRPC_SLOT;

/* SMEM + SMP2P + PMIC GLINK OPLUS OTG + adsp_apps AudioReach GPR session */
typedef struct {
    QcomGlink        link;
    QcomGlinkChannel *pmic;
    QcomGlinkChannel *aud;
    QcomGlinkFifo    tx_fifo;
    QcomGlinkFifo    rx_fifo;
    volatile uint8_t *rx_base;
    uint32_t         rx_len;
    BOOLEAN          rx_known;
    uint64_t         last_rx_ms;
    uint64_t         last_loop_ms;
    uint64_t         last_relink_ms;
    uint64_t         link_up_since_ms;
    BOOLEAN          link_active_open_sent;
    uint32_t         link_resets;
    uint32_t         relinks_since_up;
    uint64_t         last_hard_recover_ms;
    uint8_t          rx_buf[8 * 1024];
    uint8_t          aud_rx_buf[20 * 512];
    volatile uint8_t *ipcc;
    uint32_t         lcx_addr, lmx_addr;
    BOOLEAN          handed_over;
    BOOLEAN          channel_up;
    BOOLEAN          state_dirty;
    BOOLEAN          init_sent;
    BOOLEAN          otg_online;
    int              vbus_boost_sent;
    BOOLEAN          rearm_drp;
    BOOLEAN          notify_dirty;
    BOOLEAN          need_usb_wake;
    uint32_t         last_notify_code;
    int32_t          batt_status;   /* BatteryGet 0 (1=chg, 2=dischg, 3=not_chg, 4=full) */
    int32_t          soc_x100;      /* BatteryGet 4 (0..10000) */
    int32_t          volt_uv;       /* BatteryGet 7 */
    int32_t          curr_ua;       /* BatteryGet 9 */
    int32_t          temp_x100;     /* BatteryGet 12 (0.1C -> x100) */
    int32_t          cycles;        /* reserved (OPD2404 battmgr has no cycle counter prop) */
    int32_t          design_mah;    /* BatteryGet 16 (uAh -> mAh) */
    int32_t          full_mah;      /* BatteryGet 17 (uAh -> mAh) */
    int32_t          health;        /* BatteryGet 1 */
    int32_t          present;       /* BatteryGet 2 */
    int32_t          charge_type;   /* BatteryGet 3 (charge_type) */
    int32_t          volt_max_uv;   /* BatteryGet 8 */
    int32_t          charge_counter_ua; /* BatteryGet 14 */
    int32_t          charger_enabled;   /* BatteryGet 24 */
    int32_t          usb_online;    /* UsbGet 0 */
    int32_t          usb_uv;        /* UsbGet 1 */
    int32_t          usb_volt_max_uv; /* UsbGet 2 */
    int32_t          usb_curr_ua;   /* UsbGet 3 (measured USB input current) */
    int32_t          usb_curr_max_ua; /* UsbGet 4 */
    int32_t          usb_input_limit_ua; /* UsbGet 5 */
    int32_t          usb_type;      /* UsbGet 6 */
    int32_t          usb_adap_type; /* UsbGet 7 (adapter_type) */
    int32_t          usb_subtype;   /* UsbGet 13 (adapter_subtype) */
    int32_t          usb_vbus_collapse; /* UsbGet 14 */
    int32_t          cc_ori;        /* UsbGet 20 (1=CC1 normal, 2=CC2 reverse) */
    int32_t          last_sent_ori;
    int32_t          cid_status;    /* UsbGet 21 */
    int32_t          typec_mode;    /* UsbGet 22 */
    BOOLEAN          need_ori_poll;
    uint32_t         valid_mask;
    uint32_t         otg_notifs;
    PCALLBACK_OBJECT batt_cb;
    PCALLBACK_OBJECT usb_cb;

    /* USB-C DP AltMode owner 32780 bridge -> \Callback\WinShengDpAltMode */
    PCALLBACK_OBJECT dp_alt_cb;
    PCALLBACK_OBJECT dp_alt_req_cb;
    PVOID            dp_alt_req_reg;
    BOOLEAN          altmodeNeedEnable;
    BOOLEAN          altmodeNeedAck;
    BOOLEAN          altLastValid;
    BOOLEAN          altLogDirty;
    volatile LONG    altResyncPending;
    uint32_t         altmodeAckPort;
    uint32_t         altLastPacked;
    uint32_t         altSvid, altPort, altOri, altMux, altPin, altHpd, altIrq;
    uint32_t         altW[4];
    uint32_t         altCount;
    BOOLEAN          altmodeEnablePending;
    BOOLEAN          altmodeEnableAcked;
    uint32_t         altmodeEnableAttempts;
    uint64_t         altmodeEnableAtMs;

    /* Battery publish smoothing state */
    uint32_t         pub_seq;
    uint32_t         last_pub_pct;
    BOOLEAN          pub_pct_valid;

    /* v2.5.1.0 safe 9V PD (up to 27W/3A) + 5V high-current policy state */
    BOOLEAN          fc_online_prev;
    BOOLEAN          fc_enabled;
    int32_t          fc_enable_mode;       /* 0=legacy 5V, 1=9V up to 27W/3A, 2=9V 18W/2A cap */
    BOOLEAN          fc_enabled_read;
    uint64_t         fc_enabled_next_ms;
    int32_t          fc_attach_polls;
    int32_t          fc_hv_stage;          /* 0=idle,1=drop_icl,2=wait_9v,3=active_9v,4=fallback_5v */
    int32_t          fc_pd_req_mv;
    int32_t          fc_qc_req_mv;
    int32_t          fc_applied_icl_ua;
    int32_t          fc_target_icl_ua;
    int32_t          fc_applied_fcc_ua;
    int32_t          fc_target_fcc_ua;
    int32_t          fc_applied_fv_mv;
    int32_t          fc_collapse_ceiling_ua;
    int32_t          fc_droop_clean_polls; /* v2.6.3.0: stable-9V clean poll streak */
    int32_t          fc_hv_wait_polls;
    int32_t          fc_we_suspended_chg;
    int32_t          fc_bypass_active;
    int32_t          fc_fcc_init;
    int32_t          fc_thermal_suspended;
    int32_t          fc_hv_latched_off;
    int32_t          fc_hv_thermal_hold;  /* HV exit hysteresis: 43.0C exit, 41.0C re-arm */
    int32_t          fc_boost27_hold;     /* 27W exit hysteresis: 38.0C exit, 36.0C re-arm */
    int32_t          fc_vbat_fault;
    int32_t          fc_2s_guard;
    int32_t          fc_qc_detect_sent;
    int32_t          fc_mode;              /* 0=Idle/5V, 1=5V_HighCurr, 2=PD_9V, 3=QC_9V */
    int32_t          fc_sc8547_ready;
    /* v2.5.2.0 battery health charge limit + PM8550B hardware system bypass power */
    int32_t          fc_charge_limit_active;
    int32_t          fc_cl_legacy_fcc_held;
    int32_t          cl_enable;            /* ChargeLimitEnable (Parameters DWORD) */
    int32_t          cl_percent;           /* ChargeLimitPercent clamped 60..95 */
    int32_t          cl_bypass_once;       /* ChargeLimitBypassOnce (auto-reset on unplug) */
    BOOLEAN          cl_reg_read;
    uint64_t         cl_next_ms;
    int32_t          fc_last_set_rc;
    uint32_t         fc_set_ok_count;
    uint32_t         fc_set_err_count;
    uint32_t         fc_set_timeout_count;
    uint32_t         fc_log_flags;
    uint32_t         fc_set_log_op, fc_set_log_prop;
    int32_t          fc_set_log_rc;
    uint64_t         fc_fast_until_ms;
    uint64_t         fc_next_fast_ms;
    uint32_t         fc_fast_idx;
    uint64_t         fc_sc8547_retry_ms;
    /* Non-blocking BC_*_SET queue drained in worker loop */
    struct {
        uint32_t op;
        uint32_t prop;
        int32_t  val;
    } fc_set_q[24];
    uint32_t         fc_set_head, fc_set_tail, fc_set_count;
    uint32_t         fc_set_inflight;
    BOOLEAN          fc_set_acked;
    uint32_t         fc_set_active_op, fc_set_active_prop;
    int32_t          fc_set_active_val;
    uint64_t         fc_set_sent_ms;

    /* adsp_apps AudioReach GPR bridge */
    BOOLEAN          aud_up;
    BOOLEAN          aud_state_dirty;
    uint32_t         spf_state;     /* 0=idle, 1=waiting, 2=ready */
    uint32_t         spf_token;
    uint64_t         next_spf_ms;
    volatile uint32_t aud_active;
    KSPIN_LOCK       aud_tx_lock;
    AUD_PKT_SLOT     aud_tx_q[AUD_TX_RING_SLOTS];
    uint32_t         aud_tx_head, aud_tx_tail, aud_tx_count;
    AUD_PKT_SLOT     aud_rx_q[AUD_RX_RING_SLOTS];
    uint32_t         aud_rx_head, aud_rx_tail, aud_rx_count;
    KEVENT           tx_wake_ev;
    PCALLBACK_OBJECT aud_ctl_cb;
    PVOID            aud_ctl_reg;
    PCALLBACK_OBJECT aud_rx_cb;

    /* IPCRTR (QRTR) + fastrpcglink-apps-dsp relay for QcomSensors */
    QcomGlinkChannel *qrtr;
    QcomGlinkChannel *frpc;
    uint8_t          qrtr_rx_buf[8 * 4096];
    uint8_t          frpc_rx_buf[16 * 128];
    uint8_t          link_drain_buf[QRTR_MAX_PKT_BYTES];
    BOOLEAN          qrtr_up;
    BOOLEAN          frpc_up;
    BOOLEAN          qrtr_state_dirty;
    BOOLEAN          frpc_state_dirty;
    volatile uint32_t qrtr_active;
    volatile uint32_t frpc_active;
    KSPIN_LOCK       qrtr_tx_lock, qrtr_rx_lock;
    KSPIN_LOCK       frpc_tx_lock, frpc_rx_lock;
    QRTR_SLOT        qrtr_tx_q[LINK_TX_RING_SLOTS];
    QRTR_SLOT        qrtr_rx_q[LINK_RX_RING_SLOTS];
    FRPC_SLOT        frpc_tx_q[LINK_TX_RING_SLOTS];
    FRPC_SLOT        frpc_rx_q[LINK_RX_RING_SLOTS];
    uint32_t         qrtr_tx_head, qrtr_tx_tail, qrtr_tx_count;
    uint32_t         qrtr_rx_head, qrtr_rx_tail, qrtr_rx_count;
    uint32_t         frpc_tx_head, frpc_tx_tail, frpc_tx_count;
    uint32_t         frpc_rx_head, frpc_rx_tail, frpc_rx_count;
    PCALLBACK_OBJECT qrtr_ctl_cb;
    PVOID            qrtr_ctl_reg;
    PCALLBACK_OBJECT qrtr_rx_cb;
    PCALLBACK_OBJECT frpc_ctl_cb;
    PVOID            frpc_ctl_reg;
    PCALLBACK_OBJECT frpc_rx_cb;
} OTG_CTX;

static void glink_kick(void *ctx) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    if (s && s->ipcc) {
        wr32(s->ipcc, IPCC_SEND_ID_OFF, IPCC_ID(IPCC_CLIENT_LPASS, IPCC_SIGNAL_GLINK));
    }
}

static int pmic_send_u32s(OTG_CTX *s, const uint32_t *w, uint32_t cnt) {
    if (!s->pmic || !s->channel_up) return QcomGlinkNotOpen;
    return qcom_glink_send(&s->link, s->pmic, (const uint8_t *)w, cnt * 4U);
}

/* ONLY call from AdspOtgWorker main loop (never from GLINK callbacks) */
static BOOLEAN pmic_send_retry(OTG_CTX *s, const uint32_t *w, uint32_t cnt) {
    if (!s->pmic || !s->channel_up) return FALSE;
    for (int tries = 0; tries < 25; tries++) {
        int rc = qcom_glink_send(&s->link, s->pmic, (const uint8_t *)w, cnt * 4U);
        if (rc == QcomGlinkOk) return TRUE;
        if (rc != QcomGlinkAgain) return FALSE;
        a_sleep_ms(10);
        (void)qcom_glink_poll(&s->link);
    }
    return FALSE;
}

static BOOLEAN pmic_usb_set_retry(OTG_CTX *s, uint32_t prop, uint32_t val) {
    uint32_t req[6] = { PMIC_OWNER_BATTMGR, PMIC_TYPE_REQ_RESP, BC_USB_SET, 0U, prop, val };
    return pmic_send_retry(s, req, 6U);
}

static void pmic_get(OTG_CTX *s, uint32_t op, uint32_t prop) {
    uint32_t req[6] = { PMIC_OWNER_BATTMGR, PMIC_TYPE_REQ_RESP, op, 0U, prop, 0U };
    (void)pmic_send_u32s(s, req, 6U);
}

/* GLINK callbacks MUST remain strictly non-reentrant (no send/poll/log/ExNotifyCallback) */
static void pmic_on_state(void *ctx, QcomGlinkChannel *ch, int up) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)ch;
    s->channel_up = (up != 0);
    s->init_sent = FALSE;
    s->vbus_boost_sent = -1;
    s->state_dirty = TRUE;
    s->fc_set_head = s->fc_set_tail = s->fc_set_count = 0U;
    s->fc_set_inflight = 0U;
    s->fc_set_acked = FALSE;
    if (up != 0) {
        s->relinks_since_up = 0U;
        s->altmodeNeedEnable = TRUE;
        s->altmodeNeedAck = FALSE;
        s->altmodeEnablePending = TRUE;
        s->altmodeEnableAcked = FALSE;
        s->altmodeEnableAttempts = 0U;
        s->altmodeEnableAtMs = 0ULL;
    } else {
        BOOLEAN hadAlt = s->altLastValid;
        s->altmodeNeedEnable = FALSE;
        s->altmodeNeedAck = FALSE;
        s->altmodeEnablePending = FALSE;
        s->altmodeEnableAcked = FALSE;
        s->altLastValid = FALSE;
        s->altLastPacked = 0U;
        __atomic_store_n(&s->altResyncPending, hadAlt ? 1 : 0, __ATOMIC_RELEASE);
    }
}

static uint8_t altmode_ori_from_wire(uint32_t wire) {
    /* Linux pmic_glink_altmode_orientation(): wire 0 -> NORMAL(1), 1 -> REVERSE(2), else NONE(0) */
    return (uint8_t)(wire == 0U ? 1U : (wire == 1U ? 2U : 0U));
}

/* Cache one USB-C AltMode owner 32780 notification (runs inside GLink RX callback) */
static void altmode_rx_record(OTG_CTX *s, uint32_t svid, uint32_t port, uint32_t ori,
                              uint32_t mux, uint32_t pin, uint32_t hpd, uint32_t irq, const uint32_t w[4]) {
    s->altSvid = svid;
    s->altPort = port;
    s->altOri = ori;
    s->altMux = mux;
    s->altPin = pin;
    s->altHpd = hpd;
    s->altIrq = irq;
    s->altW[0] = w[0]; s->altW[1] = w[1]; s->altW[2] = w[2]; s->altW[3] = w[3];
    if (svid == ALTMODE_SVID_DP) {
        s->altLastPacked = (port & 0x0FU) |
                           ((ori & 0x03U) << 4) |
                           ((mux & 0x0FU) << 6) |
                           ((pin & 0x3FU) << 10) |
                           ((hpd & 1U) << 16) |
                           ((irq & 1U) << 17) |
                           (((uint32_t)ALTMODE_PACK_MAGIC & 0xFFU) << 24);
        s->altLastValid = TRUE;
        __atomic_store_n(&s->altResyncPending, 1, __ATOMIC_RELEASE);
    }
    s->altmodeAckPort = port;
    s->altmodeNeedAck = TRUE;
    s->altmodeEnableAcked = TRUE;
    s->altmodeEnablePending = FALSE;
    s->altCount++;
    s->altLogDirty = TRUE;
}

static void pmic_on_rx(void *ctx, QcomGlinkChannel *ch, const uint8_t *data, uint32_t bytes) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)ch;
    if (bytes < 12U) return;
    uint32_t owner = le32(data), type = le32(data + 4), op = le32(data + 8);
    if (owner == PMIC_OWNER_ALTMODE) {
        uint32_t opcode = op & 0xFFU;
        uint32_t svid = (op >> 16) & 0xFFFFU;
        if (opcode == ALTMODE_OP_PAN) {
            if (type == PMIC_TYPE_REQ_RESP) {
                s->altmodeEnableAcked = TRUE;
                s->altmodeEnablePending = FALSE;
            }
            return;
        }
        if (opcode == ALTMODE_OP_NOTIFY_IND && bytes >= 16U) {
            uint32_t port = (bytes >= 13U) ? (uint32_t)data[12] : 0U;
            uint32_t wire_ori = (bytes >= 14U) ? (uint32_t)data[13] : 0xFFU;
            uint32_t mux = (bytes >= 15U) ? (uint32_t)data[14] : 0U;
            uint32_t pin = 0U, hpd = 0U, irq = 0U;
            if (svid == 0U && bytes >= 20U) {
                svid = (uint32_t)data[18] | ((uint32_t)data[19] << 8);
            }
            if (svid == ALTMODE_SVID_DP && bytes >= 21U) {
                uint8_t dp0 = data[20];
                pin = (uint32_t)(dp0 & 0x3FU);
                hpd = (uint32_t)((dp0 >> 6) & 1U);
                irq = (uint32_t)((dp0 >> 7) & 1U);
            }
            uint32_t w[4] = { 0U, 0U, 0U, 0U };
            uint32_t avail = bytes - 12U;
            uint32_t n = (avail < 16U) ? avail : 16U;
            a_copy(w, data + 12, n);
            altmode_rx_record(s, svid, port, altmode_ori_from_wire(wire_ori), mux, pin, hpd, irq, w);
        } else if (opcode == ALTMODE_OP_SC8180X_IND && bytes >= 16U) {
            uint32_t notif = le32(data + 12);
            uint32_t port = notif & 0xFFU;
            uint32_t wire_ori = (notif >> 8) & 0xFFU;
            uint32_t mux = (notif >> 16) & 0xFFU;
            uint32_t pin = (notif >> 24) & 0x3FU;
            uint32_t hpd = (notif >> 30) & 1U;
            uint32_t irq = (notif >> 31) & 1U;
            if (mux == 2U) svid = ALTMODE_SVID_DP;
            uint32_t w[4] = { notif, 0U, (pin & 0x3FU) | (hpd << 6) | (irq << 7), 0U };
            altmode_rx_record(s, svid, port, altmode_ori_from_wire(wire_ori), mux, pin, hpd, irq, w);
        }
        return;
    }
    if (owner != PMIC_OWNER_BATTMGR) return;

    if (type == PMIC_TYPE_NOTIFY && op == BC_NOTIFY_IND && bytes >= 16U) {
        uint32_t code = le32(data + 12);
        s->last_notify_code = code;
        s->notify_dirty = TRUE;
        if (code == BC_OTG_ENABLE) {
            s->otg_online = TRUE;
            s->usb_online = 0;
            s->otg_notifs++;
            s->need_ori_poll = TRUE;
            s->need_usb_wake = TRUE;
        } else if (code == BC_OTG_DISABLE) {
            s->otg_online = FALSE;
            s->otg_notifs++;
            s->rearm_drp = TRUE;
        } else if (code == BC_CID_DETECT || code == BC_TYPEC_STATE_CHG || code == BC_PLUGIN_IRQ) {
            s->rearm_drp = TRUE;
            s->need_ori_poll = TRUE;
            s->need_usb_wake = TRUE;
        }
        return;
    }

    if (type == PMIC_TYPE_REQ_RESP && bytes >= 16U) {
        uint32_t prop = (bytes >= 24U) ? le32(data + 12) : 0U;
        int32_t  val  = (bytes >= 24U) ? (int32_t)le32(data + 16) : 0;
        int32_t  rc   = (bytes >= 24U) ? (int32_t)le32(data + 20) : (int32_t)le32(data + 12);
        if (op == BC_BATTERY_SET || op == BC_USB_SET) {
            /* Parse BC_USB_SET / BC_BATTERY_SET reply cleanly (both 24-byte and 16-byte frames).
             * Never log or send from this GLink callback: record rc/dirty flags for worker loop. */
            if (s->fc_set_inflight != 0U && op == s->fc_set_active_op &&
                (bytes < 24U || prop == s->fc_set_active_prop)) {
                s->fc_set_inflight = 0U;
                s->fc_set_acked = TRUE;
                s->fc_last_set_rc = rc;
                if (rc == 0) {
                    s->fc_set_ok_count++;
                } else {
                    s->fc_set_err_count++;
                    s->fc_set_log_op = op;
                    s->fc_set_log_prop = prop;
                    s->fc_set_log_rc = rc;
                    s->fc_log_flags |= (1U << 0);
                }
            } else if (rc != 0) {
                /* Late / unsolicited SET error response: log via worker without crashing */
                s->fc_last_set_rc = rc;
                s->fc_set_err_count++;
                s->fc_set_log_op = op;
                s->fc_set_log_prop = prop;
                s->fc_set_log_rc = rc;
                s->fc_log_flags |= (1U << 0);
            }
            return;
        }
        if (bytes == 24U && rc == 0) {
            if (op == BC_BATTERY_GET) {
                if (prop == BATT_PROP_STATUS && val >= 0 && val <= 4) { s->batt_status = val; s->valid_mask |= VM_BATT_STATUS; }
                if (prop == BATT_PROP_HEALTH) { s->health = val; s->valid_mask |= VM_HEALTH; }
                if (prop == BATT_PROP_PRESENT) { s->present = val; s->valid_mask |= VM_PRESENT; }
                if (prop == BATT_PROP_CHARGE_TYPE) { s->charge_type = val; s->valid_mask |= VM_CHARGE_TYPE; }
                if (prop == BATT_PROP_CAPACITY && val >= 0 && val <= 10000) { s->soc_x100 = val; s->valid_mask |= VM_SOC; }
                if (prop == BATT_PROP_VOLT_NOW && val >= 2500000 && val <= 10000000) { s->volt_uv = val; s->valid_mask |= VM_VOLT; }
                if (prop == BATT_PROP_VOLT_MAX && val >= 2500000 && val <= 30000000) { s->volt_max_uv = val; s->valid_mask |= VM_VOLT_MAX; }
                if (prop == BATT_PROP_CURR_NOW && val >= -30000000 && val <= 30000000) { s->curr_ua = val; s->valid_mask |= VM_CURR; }
                if (prop == BATT_PROP_CHARGE_COUNTER && val >= 0 && val <= 30000000) {
                    s->charge_counter_ua = val; s->valid_mask |= VM_CHARGE_CNT;
                }
                if (prop == BATT_PROP_TEMP) {
                    /* OPD2404 BC_BATTERY_GET prop 12 is temperature in 0.1 C (e.g. 285 = 28.5 C) */
                    if (val >= -400 && val <= 900) {
                        s->temp_x100 = val * 10;
                        s->valid_mask |= VM_TEMP;
                    } else if (val >= -4000 && val <= 9000) {
                        s->temp_x100 = val;
                        s->valid_mask |= VM_TEMP;
                    }
                }
                if (prop == BATT_PROP_DESIGN_CAP && val > 0) {
                    int32_t mah = (val > 50000) ? (val / 1000) : val;
                    if (mah >= 3000 && mah <= 20000) {
                        s->design_mah = mah;
                        s->valid_mask |= VM_DESIGN_MAH;
                    }
                }
                if (prop == BATT_PROP_FULL_CAP && val > 0) {
                    int32_t mah = (val > 50000) ? (val / 1000) : val;
                    if (mah >= 3000 && mah <= 20000) {
                        s->full_mah = mah;
                        s->valid_mask |= VM_FULL_MAH;
                    }
                }
                if (prop == BATT_PROP_CHARGER_EN) { s->charger_enabled = val; s->valid_mask |= VM_CHARGER_EN; }
            } else if (op == BC_USB_GET) {
                if (prop == USB_PROP_ONLINE && val >= 0 && val <= 4) { s->usb_online = (val != 0) ? 1 : 0; s->valid_mask |= VM_USB_ONLINE; }
                if (prop == USB_PROP_VOLT_NOW && val >= 0 && val <= 30000000)   { s->usb_uv     = val; s->valid_mask |= VM_USB_VOLT; }
                if (prop == USB_PROP_VOLT_MAX && val >= 0 && val <= 30000000)   { s->usb_volt_max_uv = val; s->valid_mask |= VM_USB_VOLT_MAX; }
                if (prop == USB_PROP_CURR_NOW && val >= 0 && val <= 30000000)   { s->usb_curr_ua = val; s->valid_mask |= VM_USB_CURR; }
                if (prop == USB_PROP_CURR_MAX && val >= 0 && val <= 30000000)   { s->usb_curr_max_ua = val; s->valid_mask |= VM_USB_CURR_MAX; }
                if (prop == USB_PROP_INPUT_LIMIT && val >= 0 && val <= 30000000) { s->usb_input_limit_ua = val; s->valid_mask |= VM_USB_LIMIT; }
                if (prop == USB_PROP_TYPE)       { s->usb_type = val; s->valid_mask |= VM_USB_TYPE; }
                if (prop == USB_PROP_ADAP_TYPE)  { s->usb_adap_type = val; s->valid_mask |= VM_USB_ADAP; }
                if (prop == USB_PROP_ADAPTER_SUBTYPE) { s->usb_subtype = val; s->valid_mask |= VM_USB_SUBTYPE; }
                if (prop == USB_PROP_VBUS_COLLAPSE) { s->usb_vbus_collapse = val; s->valid_mask |= VM_VBUS_COLLAPSE; }
                if (prop == USB_PROP_CC_ORI)     {
                    s->cc_ori = val;
                    s->valid_mask |= VM_CC_ORI;
                    if (val > 0 && val != s->last_sent_ori) s->need_usb_wake = TRUE;
                }
                if (prop == USB_PROP_CID_STATUS) { s->cid_status = val; s->valid_mask |= VM_CID; }
                if (prop == USB_PROP_TYPEC_MODE) { s->typec_mode = val; s->valid_mask |= VM_TYPEC_MODE; }
            }
        }
    }
}


/* \Callback\WinShengDpAltModeReq listener: DP driver/CDM resync request (IRQL-safe) */
static VOID dp_alt_req_callback(PVOID ctx, PVOID arg1, PVOID arg2) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)arg2;
    if (!s) return;
    if ((uint32_t)(ULONG_PTR)arg1 == ALTMODE_REQ_RESYNC) {
        __atomic_store_n(&s->altResyncPending, 1, __ATOMIC_RELEASE);
        KeSetEvent(&s->tx_wake_ev, 0, FALSE);
    }
}

/* ===== IPCRTR / fastrpcglink-apps-dsp relay for QcomSensors ===== */
static void qrtr_on_state(void *ctx, QcomGlinkChannel *ch, int up) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)ch;
    s->qrtr_up = (up != 0);
    s->qrtr_state_dirty = TRUE;
}
static void qrtr_on_rx(void *ctx, QcomGlinkChannel *ch, const uint8_t *data, uint32_t bytes) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)ch;
    if (!data || bytes == 0U) return;
    if (bytes > QRTR_MAX_PKT_BYTES) bytes = QRTR_MAX_PKT_BYTES;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_rx_lock);
    if (s->qrtr_rx_count < LINK_RX_RING_SLOTS) {
        QRTR_SLOT *sl = &s->qrtr_rx_q[s->qrtr_rx_tail];
        sl->len = bytes;
        a_copy(sl->data, data, bytes);
        s->qrtr_rx_tail = (s->qrtr_rx_tail + 1U) % LINK_RX_RING_SLOTS;
        s->qrtr_rx_count++;
    }
    KeReleaseSpinLock(&s->qrtr_rx_lock, irql);
}
static void frpc_on_state(void *ctx, QcomGlinkChannel *ch, int up) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)ch;
    s->frpc_up = (up != 0);
    s->frpc_state_dirty = TRUE;
}
static void frpc_on_rx(void *ctx, QcomGlinkChannel *ch, const uint8_t *data, uint32_t bytes) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)ch;
    if (!data || bytes == 0U) return;
    if (bytes > FRPC_MAX_PKT_BYTES) bytes = FRPC_MAX_PKT_BYTES;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->frpc_rx_lock);
    if (s->frpc_rx_count < LINK_RX_RING_SLOTS) {
        FRPC_SLOT *sl = &s->frpc_rx_q[s->frpc_rx_tail];
        sl->len = bytes;
        a_copy(sl->data, data, bytes);
        s->frpc_rx_tail = (s->frpc_rx_tail + 1U) % LINK_RX_RING_SLOTS;
        s->frpc_rx_count++;
    }
    KeReleaseSpinLock(&s->frpc_rx_lock, irql);
}

static VOID link_ctl_callback(PVOID ctx, PVOID arg1, PVOID arg2, BOOLEAN is_qrtr) {
    (void)arg2;
    OTG_CTX *s = (OTG_CTX *)ctx;
    CAIHONG_ADSP_LINK_REQ *req = (CAIHONG_ADSP_LINK_REQ *)arg1;
    if (!s || !req || req->Magic != CAIHONG_ADSP_IPC_MAGIC) return;
    if (req->Cmd == CAIHONG_ADSP_CMD_QUERY) {
        req->ChUp = (is_qrtr ? s->qrtr_up : s->frpc_up) ? 1U : 0U;
        req->Ready = req->ChUp;
        req->Status = 0;
    } else if (req->Cmd == CAIHONG_ADSP_CMD_SET_ACTIVE) {
        if (is_qrtr) __atomic_store_n(&s->qrtr_active, req->Active ? 1U : 0U, __ATOMIC_RELEASE);
        else         __atomic_store_n(&s->frpc_active, req->Active ? 1U : 0U, __ATOMIC_RELEASE);
        KeSetEvent(&s->tx_wake_ev, 0, FALSE);
        req->Status = 0;
    } else if (req->Cmd == CAIHONG_ADSP_CMD_SEND) {
        BOOLEAN up = is_qrtr ? s->qrtr_up : s->frpc_up;
        uint32_t maxlen = is_qrtr ? QRTR_MAX_PKT_BYTES : FRPC_MAX_PKT_BYTES;
        if (!up || !req->Data || req->Length == 0U) { req->Result = -1; return; }
        if (req->Length > maxlen) { req->Result = -3; return; }
        KSPIN_LOCK *lk = is_qrtr ? &s->qrtr_tx_lock : &s->frpc_tx_lock;
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(lk);
        uint32_t *cnt = is_qrtr ? &s->qrtr_tx_count : &s->frpc_tx_count;
        if (*cnt >= LINK_TX_RING_SLOTS) {
            req->Result = -2;
        } else if (is_qrtr) {
            QRTR_SLOT *sl = &s->qrtr_tx_q[s->qrtr_tx_tail];
            sl->len = req->Length;
            a_copy(sl->data, req->Data, req->Length);
            s->qrtr_tx_tail = (s->qrtr_tx_tail + 1U) % LINK_TX_RING_SLOTS;
            (*cnt)++;
            req->Result = 0;
        } else {
            FRPC_SLOT *sl = &s->frpc_tx_q[s->frpc_tx_tail];
            sl->len = req->Length;
            a_copy(sl->data, req->Data, req->Length);
            s->frpc_tx_tail = (s->frpc_tx_tail + 1U) % LINK_TX_RING_SLOTS;
            (*cnt)++;
            req->Result = 0;
        }
        KeReleaseSpinLock(lk, irql);
        if (req->Result == 0) KeSetEvent(&s->tx_wake_ev, 0, FALSE);
    }
}
static VOID qrtr_ctl_callback(PVOID ctx, PVOID a1, PVOID a2) { link_ctl_callback(ctx, a1, a2, TRUE); }
static VOID frpc_ctl_callback(PVOID ctx, PVOID a1, PVOID a2) { link_ctl_callback(ctx, a1, a2, FALSE); }

static void aud_on_state(void *ctx, QcomGlinkChannel *ch, int up) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)ch;
    s->aud_up = (up != 0);
    if (!up) s->spf_state = 0U;
    s->aud_state_dirty = TRUE;
}

/* Non-reentrant GLink RX callback: buffer GPR packet into aud_rx_q for worker delivery */
static void aud_on_rx(void *ctx, QcomGlinkChannel *ch, const uint8_t *data, uint32_t bytes) {
    OTG_CTX *s = (OTG_CTX *)ctx;
    (void)ch;
    if (!data || bytes < 24U || bytes > AUD_MAX_PKT_BYTES) return;
    uint32_t opcode = le32(data + 20);
    if (opcode == 0x02001007U && bytes >= 28U && le32(data + 24) == 1U) {
        s->spf_state = 2U; /* SpfReady */
    }
    if (s->aud_rx_count < AUD_RX_RING_SLOTS) {
        AUD_PKT_SLOT *sl = &s->aud_rx_q[s->aud_rx_tail];
        sl->len = bytes;
        a_copy(sl->data, data, bytes);
        s->aud_rx_tail = (s->aud_rx_tail + 1U) % AUD_RX_RING_SLOTS;
        s->aud_rx_count++;
    }
}

static VOID aud_ctl_callback(PVOID ctx, PVOID arg1, PVOID arg2) {
    (void)arg2;
    OTG_CTX *s = (OTG_CTX *)ctx;
    CAIHONG_ADSP_AUDIO_REQ *req = (CAIHONG_ADSP_AUDIO_REQ *)arg1;
    if (!s || !req || req->Magic != CAIHONG_AUD_IPC_MAGIC) return;

    if (req->Cmd == CAIHONG_AUD_CMD_QUERY) {
        req->ChUp = s->aud_up ? 1U : 0U;
        req->SpfState = s->spf_state;
        req->Ready = (s->aud_up && s->spf_state == 2U) ? 1U : 0U;
        req->Status = 0;
    } else if (req->Cmd == CAIHONG_AUD_CMD_SET_ACTIVE) {
        __atomic_store_n(&s->aud_active, req->Active ? 1U : 0U, __ATOMIC_RELEASE);
        KeSetEvent(&s->tx_wake_ev, 0, FALSE);
        req->Status = 0;
    } else if (req->Cmd == CAIHONG_AUD_CMD_SEND) {
        if (!s->aud_up || !req->Data || req->Length < 24U || req->Length > AUD_MAX_PKT_BYTES) {
            req->Status = -1;
            return;
        }
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->aud_tx_lock);
        if (s->aud_tx_count >= AUD_TX_RING_SLOTS) {
            req->Status = -2;
        } else {
            AUD_PKT_SLOT *sl = &s->aud_tx_q[s->aud_tx_tail];
            sl->len = req->Length;
            a_copy(sl->data, req->Data, req->Length);
            s->aud_tx_tail = (s->aud_tx_tail + 1U) % AUD_TX_RING_SLOTS;
            s->aud_tx_count++;
            req->Status = 0;
        }
        KeReleaseSpinLock(&s->aud_tx_lock, irql);
        if (req->Status == 0) KeSetEvent(&s->tx_wake_ev, 0, FALSE);
    }
}

/* ===== v2.5.2.0 safe 9V PD (up to 27W/3A) + 80% battery health protection =====
 * Shared pure decision policy lives in qcompower_fc_policy.h so production and the
 * host ASan+UBSan interlock test suite execute the exact same code.
 * v2.5.2.0 adds the ChargeLimit* registry contract (Parameters polled every
 * 500 ms, zero reboot; live State ChargeLimitActive/BypassOnce/Pct) and PM8550B
 * hardware system bypass power: while holding at ChargeLimitPercent, USB adapter
 * input (9V/5V + ICL 2000..3000 mA) stays fully active and only battery FCC is
 * forced to 0 so the charger powers VPH_PWR directly. ChargeLimitBypassOnce=1 is
 * a one-time 100% override that auto-resets to 0 on USB unplug.
 * v2.5.1.0 fixes from live State capture (UsbVoltMv=4565, UsbCurrMa=2062,
 * BattVoltMv=4266, AdapterType=8, PowerMaxW=25, AppliedFccMa=0, PdRequestedMv=5000,
 * CollapseCeilingMa=2204):
 *   - active-9V UV split into mild cable-droop (250 mA AICL step, stays 9V) vs
 *     true brownout (< 7400 mV / collapse at 1500 mA floor -> 5V + HV latch);
 *   - >2A boost gate lowered to PowerMaxW >= 22 || UsbCurrMax >= 2.5 A with
 *     min(3000 mA, Vbat taper, charger cap) target;
 *   - stuck full-charge tail latch (SOC >= 95% + Vbat=4266 mV -> FCC 0/0) fixed;
 *   - runtime EnableFastCharge change re-arms HV without unplugging. */
#define FC_LOG_SET_RC       (1U << 0)
#define FC_LOG_COLLAPSE     (1U << 1)
#define FC_LOG_HV_DOWN      (1U << 2)
#define FC_LOG_HV_UP        (1U << 3)
#define FC_LOG_THERMAL      (1U << 4)
#define FC_LOG_SC8547       (1U << 5)
#define FC_LOG_VBAT_FAULT   (1U << 6)
#define FC_LOG_2S_GUARD     (1U << 7)
#define FC_LOG_BOOST27      (1U << 8)
#define FC_LOG_CHARGE_LIMIT (1U << 9)

static BOOLEAN reg_query_dword(HANDLE key, PCWSTR name, uint32_t *out) {
    UNICODE_STRING vn;
    struct { uint32_t title_index, type, data_length, data; } buf;
    ULONG ret = 0;
    if (!key || !name || !out) return FALSE;
    RtlInitUnicodeString(&vn, name);
    a_zero(&buf, sizeof(buf));
    if (!NT_SUCCESS(ZwQueryValueKey(key, &vn, KeyValuePartialInformation, &buf, sizeof(buf), &ret))) return FALSE;
    if (buf.type != REG_DWORD || buf.data_length != 4U) return FALSE;
    *out = buf.data;
    return TRUE;
}

/* Registry override: HKLM\SYSTEM\CurrentControlSet\Services\QcomPower\Parameters\EnableFastCharge
 * (fallback: Services\QcomPower\EnableFastCharge). DWORD default 1:
 *   0 = legacy 5V safe (no HV, no ICL/FCC/FV policy)
 *   1 = safe 9V PD up to 27W (3000 mA ICL / 4000 mA FCC) when charger & thermals allow
 *   2 = conservative 9V capped at 18W / 2000 mA */
static int32_t fc_read_enable_reg(void) {
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    uint32_t v = 0U;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\QcomPower\\Parameters");
    a_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa)) && key) {
        BOOLEAN got = reg_query_dword(key, L"EnableFastCharge", &v);
        ZwClose(key);
        if (got) return (v == 0U) ? 0 : ((v == 2U) ? 2 : 1);
    }
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\QcomPower");
    a_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    key = NULL;
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa)) && key) {
        BOOLEAN got = reg_query_dword(key, L"EnableFastCharge", &v);
        ZwClose(key);
        if (got) return (v == 0U) ? 0 : ((v == 2U) ? 2 : 1);
    }
    return 1; /* default-safe Phase-1.5 enabled (9V up to 27W gated) */
}

/* ===== v2.5.2.0 battery health charge limit (Parameters registry contract) =====
 * Inputs under HKLM\SYSTEM\CurrentControlSet\Services\QcomPower\Parameters,
 * polled dynamically at runtime (500 ms, zero reboot when toggled):
 *   ChargeLimitEnable     DWORD 0 = Off [default], 1 = On
 *   ChargeLimitPercent    DWORD default 80, clamped 60..95
 *   ChargeLimitBypassOnce DWORD 0 = Normal [default], 1 = one-time override to
 *                               charge to 100% for the current plug session
 * Live State (HKLM\...\QcomPower\State, written by QcomPower.c via the getter):
 *   ChargeLimitActive, ChargeLimitBypassOnce, ChargeLimitPct
 */
static volatile uint32_t g_cl_active = 0U;
static volatile uint32_t g_cl_bypass_once = 0U;
static volatile uint32_t g_cl_percent = (uint32_t)QFCP_CHARGE_LIMIT_DEFAULT_PCT;
static volatile uint32_t g_cl_enable = 0U;

VOID CaihongAdspOtgGetChargeLimit(uint32_t *active, uint32_t *bypass_once, uint32_t *pct);
VOID CaihongAdspOtgGetChargeLimit(uint32_t *active, uint32_t *bypass_once, uint32_t *pct) {
    if (active)      *active      = __atomic_load_n(&g_cl_active, __ATOMIC_ACQUIRE);
    if (bypass_once) *bypass_once = __atomic_load_n(&g_cl_bypass_once, __ATOMIC_ACQUIRE);
    if (pct)         *pct         = __atomic_load_n(&g_cl_percent, __ATOMIC_ACQUIRE);
}

/* v2.6.0.0: expose ChargeLimitEnable + ChargeLimitBypassOnce getter.
 * v2.6.1.0: battc.sys BatteryClassUpdateData sync temporarily removed.
 * v2.6.2.0: Smart Charging sync re-enabled via edge-triggered PASSIVE_LEVEL
 * PwrSyncSmartChargingFlag in QcomPower.c (the 0x11D crash was proven to be a
 * torn SYSTEM hive from GPU hot-restart, NOT BatteryClassUpdateData). */
VOID CaihongAdspOtgGetChargeLimitEnable(uint32_t *enable, uint32_t *bypass_once);
VOID CaihongAdspOtgGetChargeLimitEnable(uint32_t *enable, uint32_t *bypass_once) {
    if (enable)      *enable      = __atomic_load_n(&g_cl_enable, __ATOMIC_ACQUIRE);
    if (bypass_once) *bypass_once = __atomic_load_n(&g_cl_bypass_once, __ATOMIC_ACQUIRE);
}

static void fc_publish_charge_limit(const OTG_CTX *s) {
    if (!s) return;
    __atomic_store_n(&g_cl_active, (s->fc_charge_limit_active != 0) ? 1U : 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_cl_bypass_once, (s->cl_bypass_once != 0) ? 1U : 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&g_cl_percent, (uint32_t)qfcp_clamp_charge_limit_pct(s->cl_percent), __ATOMIC_RELEASE);
    __atomic_store_n(&g_cl_enable, (s->cl_enable != 0) ? 1U : 0U, __ATOMIC_RELEASE);
}

static void fc_read_charge_limit_reg(int32_t *out_en, int32_t *out_pct, int32_t *out_once) {
    int32_t en = 0;
    int32_t pct = QFCP_CHARGE_LIMIT_DEFAULT_PCT;
    int32_t once = 0;
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\QcomPower\\Parameters");
    a_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa)) && key) {
        uint32_t v = 0U;
        if (reg_query_dword(key, L"ChargeLimitEnable", &v)) en = (v != 0U) ? 1 : 0;
        if (reg_query_dword(key, L"ChargeLimitPercent", &v)) {
            pct = qfcp_clamp_charge_limit_pct((int32_t)v);
        }
        if (reg_query_dword(key, L"ChargeLimitBypassOnce", &v)) once = (v != 0U) ? 1 : 0;
        ZwClose(key);
    }
    if (out_en) *out_en = en;
    if (out_pct) *out_pct = pct;
    if (out_once) *out_once = once;
}

/* Write one DWORD back under HKLM\...\QcomPower\Parameters (used by the
 * one-time override auto-reset on USB unplug: ChargeLimitBypassOnce = 0). */
static BOOLEAN fc_write_parameters_dword(PCWSTR name, uint32_t val) {
    UNICODE_STRING path, vn;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    if (!name) return FALSE;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\QcomPower\\Parameters");
    a_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa);
    oa.ObjectName = &path;
    oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    if (!NT_SUCCESS(ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0U, NULL, 0U, NULL)) || !key) return FALSE;
    RtlInitUnicodeString(&vn, name);
    ULONG v = (ULONG)val;
    NTSTATUS st = ZwSetValueKey(key, &vn, 0U, REG_DWORD, &v, sizeof(v));
    ZwClose(key);
    return NT_SUCCESS(st);
}

static void fc_mark_fast(OTG_CTX *s, uint64_t now, uint64_t ms) {
    uint64_t until = now + ms;
    if (until > s->fc_fast_until_ms) s->fc_fast_until_ms = until;
}

static void fc_reset_session(OTG_CTX *s, BOOLEAN unplug) {
    s->fc_attach_polls = 0;
    s->fc_hv_stage = FC_HV_IDLE;
    s->fc_hv_wait_polls = 0;
    s->fc_collapse_ceiling_ua = 0;
    s->fc_droop_clean_polls = 0;
    s->fc_vbat_fault = 0;
    s->fc_2s_guard = 0;
    s->fc_hv_latched_off = 0;
    s->fc_hv_thermal_hold = 0;
    s->fc_boost27_hold = 0;
    s->fc_qc_detect_sent = 0;
    s->fc_bypass_active = 0;
    /* v2.5.2.0: clean charge-limit session latch on attach/unplug */
    s->fc_charge_limit_active = 0;
    s->fc_cl_legacy_fcc_held = 0;
    s->fc_fcc_init = 0;
    s->fc_target_icl_ua = 0;
    s->fc_target_fcc_ua = 0;
    s->fc_mode = FC_MODE_IDLE_5V;
    s->fc_fast_until_ms = 0;
    s->fc_next_fast_ms = 0;
    s->fc_fast_idx = 0;
    if (unplug) {
        /* ADSP returns to its own defaults on unplug; drop stale session-applied values. */
        s->fc_pd_req_mv = 0;
        s->fc_qc_req_mv = 0;
        s->fc_applied_icl_ua = 0;
        s->fc_applied_fcc_ua = 0;
        s->fc_applied_fv_mv = 0;
        s->fc_we_suspended_chg = 0;
    }
}

static BOOLEAN fc_enqueue_set(OTG_CTX *s, uint32_t op, uint32_t prop, int32_t val) {
    const uint32_t qcap = (uint32_t)(sizeof(s->fc_set_q) / sizeof(s->fc_set_q[0]));
    if (s->fc_set_count >= qcap) {
        s->fc_last_set_rc = -3;
        return FALSE;
    }
    uint32_t t = s->fc_set_tail;
    s->fc_set_q[t].op = op;
    s->fc_set_q[t].prop = prop;
    s->fc_set_q[t].val = val;
    s->fc_set_tail = (t + 1U) % qcap;
    s->fc_set_count++;
    fc_mark_fast(s, a_now_ms(), 1200ULL);
    return TRUE;
}

/* Hard safety clamps enforced at enqueue time (defense in depth).
 * v2.5.1.0: 5V paths may lift to 3000 mA; 9V >2000 mA only for PD-9V with mode==1,
 * Sc8547Ready==1 and collapse ceiling respected (qfcp_clamp_icl_enqueue_ua). */
static BOOLEAN fc_enqueue_usb_set(OTG_CTX *s, uint32_t prop, int32_t val) {
    if (prop == USB_PROP_INPUT_LIMIT) {
        val = qfcp_clamp_icl_enqueue_ua(val, s->fc_pd_req_mv, s->fc_qc_req_mv,
                                         s->fc_sc8547_ready, s->fc_enable_mode,
                                         s->fc_collapse_ceiling_ua);
    }
    return fc_enqueue_set(s, BC_USB_SET, prop, val);
}

static BOOLEAN fc_enqueue_batt_set(OTG_CTX *s, uint32_t prop, int32_t val) {
    if (prop == BATT_PROP_PD_CONFIG || prop == BATT_PROP_QC_CONFIG) {
        /* NEVER exceed 9V: only 0 (detect/off), 5000 mV, or 9000 mV permitted. */
        if (val != 0 && val != 5000 && val != 9000) {
            s->fc_last_set_rc = -4;
            return FALSE;
        }
    } else if (prop == BATT_PROP_FAST_CHARGE_CURRENT) {
        if (val < 0) val = 0;
        if (val > 4000000) val = 4000000;
    } else if (prop == BATT_PROP_VOLT_MAX) {
        if (val < 3300000) val = 3300000;
        if (val > 4455000) val = 4455000; /* OPD2404 safe 1S max float 4455 mV */
    } else if (prop == BATT_PROP_CHARGER_EN) {
        val = (val != 0) ? 1 : 0;
    }
    return fc_enqueue_set(s, BC_BATTERY_SET, prop, val);
}

static void fc_drain_set_queue(OTG_CTX *s, uint64_t now) {
    const uint32_t qcap = (uint32_t)(sizeof(s->fc_set_q) / sizeof(s->fc_set_q[0]));
    if (!s->channel_up || !s->init_sent) return;
    if (s->fc_set_inflight != 0U) {
        if (s->fc_set_acked) {
            s->fc_set_inflight = 0U;
            s->fc_set_acked = FALSE;
        } else if (now > s->fc_set_sent_ms + 1200ULL) {
            s->fc_set_inflight = 0U;
            s->fc_last_set_rc = -1;
            s->fc_set_timeout_count++;
            s->fc_set_log_op = s->fc_set_active_op;
            s->fc_set_log_prop = s->fc_set_active_prop;
            s->fc_set_log_rc = -1;
            s->fc_log_flags |= FC_LOG_SET_RC;
        } else {
            return; /* wait for ACK/timeout before sending next SET */
        }
    }
    if (s->fc_set_count == 0U) return;
    if (s->fc_set_acked) s->fc_set_acked = FALSE;
    uint32_t h = s->fc_set_head;
    uint32_t op = s->fc_set_q[h].op;
    uint32_t prop = s->fc_set_q[h].prop;
    int32_t  val = s->fc_set_q[h].val;
    uint32_t req[6] = { PMIC_OWNER_BATTMGR, PMIC_TYPE_REQ_RESP, op, 0U, prop, (uint32_t)val };
    int rc = qcom_glink_send(&s->link, s->pmic, (const uint8_t *)req, 24U);
    if (rc == QcomGlinkAgain) return; /* non-blocking: retry next worker iteration */
    if (rc != QcomGlinkOk) {
        s->fc_set_head = (h + 1U) % qcap;
        s->fc_set_count--;
        s->fc_last_set_rc = -2;
        s->fc_set_err_count++;
        s->fc_set_log_op = op;
        s->fc_set_log_prop = prop;
        s->fc_set_log_rc = -2;
        s->fc_log_flags |= FC_LOG_SET_RC;
        return;
    }
    s->fc_set_head = (h + 1U) % qcap;
    s->fc_set_count--;
    s->fc_set_inflight = 1U;
    s->fc_set_acked = FALSE;
    s->fc_set_active_op = op;
    s->fc_set_active_prop = prop;
    s->fc_set_active_val = val;
    s->fc_set_sent_ms = now;
}

/* Sync driver fields <-> pure policy state (qcompower_fc_policy.h). */
static void fc_load_state(const OTG_CTX *s, QFCP_STATE *st) {
    st->hv_stage = s->fc_hv_stage;
    st->hv_wait_polls = s->fc_hv_wait_polls;
    st->pd_req_mv = s->fc_pd_req_mv;
    st->qc_req_mv = s->fc_qc_req_mv;
    st->applied_icl_ua = s->fc_applied_icl_ua;
    st->target_icl_ua = s->fc_target_icl_ua;
    st->applied_fcc_ua = s->fc_applied_fcc_ua;
    st->target_fcc_ua = s->fc_target_fcc_ua;
    st->applied_fv_mv = s->fc_applied_fv_mv;
    st->collapse_ceiling_ua = s->fc_collapse_ceiling_ua;
    st->droop_clean_polls = s->fc_droop_clean_polls;
    st->we_suspended_chg = s->fc_we_suspended_chg;
    st->bypass_active = s->fc_bypass_active;
    st->fcc_init = s->fc_fcc_init;
    st->thermal_suspended = s->fc_thermal_suspended;
    st->hv_latched_off = s->fc_hv_latched_off;
    st->hv_thermal_hold = s->fc_hv_thermal_hold;
    st->boost27_hold = s->fc_boost27_hold;
    st->vbat_fault = s->fc_vbat_fault;
    st->s2_guard = s->fc_2s_guard;
    st->qc_detect_sent = s->fc_qc_detect_sent;
    st->mode = s->fc_mode;
    st->sc8547_ready = s->fc_sc8547_ready;
    st->charge_limit_active = s->fc_charge_limit_active;
    st->cl_legacy_fcc_held = s->fc_cl_legacy_fcc_held;
}

static void fc_store_state(OTG_CTX *s, const QFCP_STATE *st) {
    s->fc_hv_stage = st->hv_stage;
    s->fc_hv_wait_polls = st->hv_wait_polls;
    s->fc_pd_req_mv = st->pd_req_mv;
    s->fc_qc_req_mv = st->qc_req_mv;
    s->fc_applied_icl_ua = st->applied_icl_ua;
    s->fc_target_icl_ua = st->target_icl_ua;
    s->fc_applied_fcc_ua = st->applied_fcc_ua;
    s->fc_target_fcc_ua = st->target_fcc_ua;
    s->fc_applied_fv_mv = st->applied_fv_mv;
    s->fc_collapse_ceiling_ua = st->collapse_ceiling_ua;
    s->fc_droop_clean_polls = st->droop_clean_polls;
    s->fc_we_suspended_chg = st->we_suspended_chg;
    s->fc_bypass_active = st->bypass_active;
    s->fc_fcc_init = st->fcc_init;
    s->fc_thermal_suspended = st->thermal_suspended;
    s->fc_hv_latched_off = st->hv_latched_off;
    s->fc_hv_thermal_hold = st->hv_thermal_hold;
    s->fc_boost27_hold = st->boost27_hold;
    s->fc_vbat_fault = st->vbat_fault;
    s->fc_2s_guard = st->s2_guard;
    s->fc_qc_detect_sent = st->qc_detect_sent;
    s->fc_mode = st->mode;
    s->fc_sc8547_ready = st->sc8547_ready;
    s->fc_charge_limit_active = st->charge_limit_active;
    s->fc_cl_legacy_fcc_held = st->cl_legacy_fcc_held;
}

static int fc_policy_apply_sc8547(void *ctx) {
    (void)ctx;
    return CaihongSc8547ApplyPdqc() ? 1 : 0;
}

static void fc_evaluate(OTG_CTX *s, uint64_t now) {
    /* Refresh EnableFastCharge registry override every 5s (default 1 = 9V/27W gated). */
    if (!s->fc_enabled_read || now >= s->fc_enabled_next_ms) {
        int32_t en = fc_read_enable_reg();
        if (s->fc_enabled_read && en != s->fc_enable_mode) {
            a_log_kv("[FC] EnableFastCharge changed", (uint32_t)en, (uint32_t)s->fc_enable_mode, 0);
            /* v2.5.1.0: runtime mode toggle (e.g. Control Center 2 -> 1) re-arms HV
             * negotiation without unplugging: drop the session droop/collapse latches
             * and kick the fast poll so the next DROP_ICL -> 9V sequence starts right
             * away. Hard VBAT-fault / 2S latches and an active VBUS OVP condition are
             * never cleared here. */
            if (en != 0 && !s->fc_vbat_fault && !s->fc_2s_guard &&
                !((s->valid_mask & VM_USB_VOLT) &&
                  s->usb_uv > (int32_t)(QFCP_VBUS_OV_THR_MV * 1000))) {
                s->fc_hv_latched_off = 0;
                s->fc_collapse_ceiling_ua = 0;
                s->fc_droop_clean_polls = 0;
                s->fc_hv_wait_polls = 0;
                if (s->fc_hv_stage == FC_HV_FALLBACK_5V) s->fc_hv_stage = FC_HV_IDLE;
                s->fc_fast_idx = 0;
                s->fc_next_fast_ms = now;
                fc_mark_fast(s, now, 4000ULL);
                a_log_kv("[FC] runtime mode change -> re-arm HV", (uint32_t)en, 0, 0);
            }
        }
        s->fc_enable_mode = en;
        s->fc_enabled = (en != 0) ? TRUE : FALSE;
        s->fc_enabled_read = TRUE;
        s->fc_enabled_next_ms = now + 5000ULL;
    }

    /* v2.5.2.0: poll ChargeLimit Parameters dynamically every 500 ms (zero reboot). */
    if (!s->cl_reg_read || now >= s->cl_next_ms) {
        int32_t clEn = 0, clPct = QFCP_CHARGE_LIMIT_DEFAULT_PCT, clOnce = 0;
        fc_read_charge_limit_reg(&clEn, &clPct, &clOnce);
        if (s->cl_reg_read && (clEn != s->cl_enable || clPct != s->cl_percent || clOnce != s->cl_bypass_once)) {
            a_log_kv("[CL] ChargeLimit en/pct/once", (uint32_t)clEn, (uint32_t)clPct, (uint32_t)clOnce);
            s->fc_fast_idx = 0;
            fc_mark_fast(s, now, 1500ULL);
        }
        s->cl_enable = clEn;
        s->cl_percent = clPct;
        s->cl_bypass_once = clOnce;
        s->cl_reg_read = TRUE;
        s->cl_next_ms = now + 500ULL;
        fc_publish_charge_limit(s);
    }

    BOOLEAN sourcing = (s->otg_online || s->typec_mode == 1) ? TRUE : FALSE;
    BOOLEAN online = (!sourcing && (s->valid_mask & VM_USB_ONLINE) && s->usb_online > 0) ? TRUE : FALSE;
    if (!online) {
        if (s->fc_online_prev) {
            a_log_kv("[FC] unplug/sink -> reset session", s->otg_online ? 1U : 0U, 0, 0);
            fc_reset_session(s, TRUE);
            s->fc_online_prev = FALSE;
            /* v2.5.2.0: one-time override auto-reset on USB unplug. If the
             * ChargeLimitBypassOnce override was pending, clear it in memory AND
             * write ChargeLimitBypassOnce=0 back to Parameters. The active bypass
             * latch is cleared so the next plug-in cleanly re-evaluates SOC. */
            {
                int32_t rEn = 0, rPct = QFCP_CHARGE_LIMIT_DEFAULT_PCT, rOnce = 0;
                /* Re-read registry at detach to catch a toggle not yet polled. */
                fc_read_charge_limit_reg(&rEn, &rPct, &rOnce);
                if (rOnce != 0) s->cl_bypass_once = 1;
                int32_t clNeedWriteZero = qfcp_charge_limit_on_unplug(&s->fc_charge_limit_active, &s->cl_bypass_once);
                if (clNeedWriteZero) {
                    BOOLEAN wok = fc_write_parameters_dword(L"ChargeLimitBypassOnce", 0U);
                    a_log_kv("[CL] unplug auto-reset ChargeLimitBypassOnce=0", wok ? 1U : 0U, 0U, 0U);
                }
                fc_publish_charge_limit(s);
            }
        }
        s->fc_mode = FC_MODE_IDLE_5V;
        s->fc_target_icl_ua = 0;
        s->fc_target_fcc_ua = 0;
        s->fc_set_head = s->fc_set_tail = s->fc_set_count = 0U;
        s->fc_set_inflight = 0U;
        s->fc_set_acked = FALSE;
        return;
    }
    if (!s->fc_online_prev) {
        s->fc_online_prev = TRUE;
        fc_reset_session(s, FALSE);
        fc_mark_fast(s, now, 4000ULL);
        s->fc_next_fast_ms = now;
        a_log_kv("[FC] attach start", 0, 0, 0);
    }
    if (s->fc_attach_polls < 100000) s->fc_attach_polls++;

    /* Retry SC8547A dual-side verify when charger attached & not yet ready (throttled 8s). */
    if (!s->fc_sc8547_ready && now >= s->fc_sc8547_retry_ms) {
        s->fc_sc8547_retry_ms = now + 8000ULL;
        if (CaihongSc8547ApplyPdqc()) {
            s->fc_sc8547_ready = 1;
            s->fc_log_flags |= FC_LOG_SC8547;
        }
    }

    QFCP_STATE st;
    QFCP_STATE prev;
    QFCP_INPUT in;
    QFCP_OUT out;
    fc_load_state(s, &st);
    prev = st;

    a_zero(&in, sizeof(in));
    in.enable_mode = s->fc_enable_mode;
    in.attach_polls = s->fc_attach_polls;
    in.temp_x100 = s->temp_x100;
    in.temp_valid = (s->valid_mask & VM_TEMP) ? 1 : 0;
    in.volt_uv = s->volt_uv;
    in.volt_valid = (s->valid_mask & VM_VOLT) ? 1 : 0;
    in.curr_ua = s->curr_ua;
    in.curr_valid = (s->valid_mask & VM_CURR) ? 1 : 0;
    in.batt_status = s->batt_status;
    in.batt_status_valid = (s->valid_mask & VM_BATT_STATUS) ? 1 : 0;
    in.soc_x100 = s->soc_x100;
    in.soc_valid = (s->valid_mask & VM_SOC) ? 1 : 0;
    in.vbus_uv = s->usb_uv;
    in.vbus_valid = (s->valid_mask & VM_USB_VOLT) ? 1 : 0;
    in.usb_curr_max_ua = s->usb_curr_max_ua;
    in.usb_curr_max_valid = (s->valid_mask & VM_USB_CURR_MAX) ? 1 : 0;
    in.usb_limit_ua = s->usb_input_limit_ua;
    in.usb_limit_valid = (s->valid_mask & VM_USB_LIMIT) ? 1 : 0;
    in.usb_adap_type = s->usb_adap_type;
    in.usb_adap_valid = (s->valid_mask & VM_USB_ADAP) ? 1 : 0;
    in.usb_subtype = s->usb_subtype;
    in.usb_subtype_valid = (s->valid_mask & VM_USB_SUBTYPE) ? 1 : 0;
    in.vbus_collapse = s->usb_vbus_collapse;
    in.vbus_collapse_valid = (s->valid_mask & VM_VBUS_COLLAPSE) ? 1 : 0;
    in.power_max_w = qfcp_calc_power_max_w(
        s->usb_uv, in.vbus_valid,
        s->usb_volt_max_uv, (s->valid_mask & VM_USB_VOLT_MAX) ? 1 : 0,
        s->usb_curr_ua, (s->valid_mask & VM_USB_CURR) ? 1 : 0,
        s->usb_curr_max_ua, in.usb_curr_max_valid,
        s->usb_input_limit_ua, in.usb_limit_valid);
    in.charger_enabled = s->charger_enabled;
    in.charger_enabled_valid = (s->valid_mask & VM_CHARGER_EN) ? 1 : 0;
    in.charge_limit_enable = s->cl_enable;
    in.charge_limit_percent = s->cl_percent;
    in.charge_limit_bypass_once = s->cl_bypass_once;

    (void)qfcp_step(&st, &in, &out, fc_policy_apply_sc8547, s);

    /* Commit the policy state first so enqueue-time defense-in-depth clamps see
     * the new PD/QC request, SC8547 readiness and latched collapse ceiling. */
    fc_store_state(s, &st);
    BOOLEAN allOk = TRUE;
    if (out.set_pd_mv >= 0) {
        if (!fc_enqueue_batt_set(s, BATT_PROP_PD_CONFIG, out.set_pd_mv)) allOk = FALSE;
    }
    if (out.set_qc_mv >= 0) {
        if (!fc_enqueue_batt_set(s, BATT_PROP_QC_CONFIG, out.set_qc_mv)) allOk = FALSE;
    }
    if (out.set_fv_mv >= 0) {
        if (!fc_enqueue_batt_set(s, BATT_PROP_VOLT_MAX, out.set_fv_mv * 1000)) allOk = FALSE;
    }
    if (out.set_icl_ua >= 0) {
        if (!fc_enqueue_usb_set(s, USB_PROP_INPUT_LIMIT, out.set_icl_ua)) allOk = FALSE;
    }
    if (out.set_fcc_ua >= 0) {
        if (!fc_enqueue_batt_set(s, BATT_PROP_FAST_CHARGE_CURRENT, out.set_fcc_ua)) allOk = FALSE;
    }
    if (out.set_charger_en >= 0) {
        if (!fc_enqueue_batt_set(s, BATT_PROP_CHARGER_EN, out.set_charger_en)) allOk = FALSE;
    }
    if (!allOk) {
        /* Queue pressure: keep every latched safety guard, revert request/progress
         * fields to prev so the next poll re-issues the same safe transition. */
        QFCP_STATE rb = st;
        rb.hv_stage = prev.hv_stage;
        rb.hv_wait_polls = prev.hv_wait_polls;
        rb.pd_req_mv = prev.pd_req_mv;
        rb.qc_req_mv = prev.qc_req_mv;
        rb.applied_icl_ua = prev.applied_icl_ua;
        rb.target_icl_ua = prev.target_icl_ua;
        rb.applied_fcc_ua = prev.applied_fcc_ua;
        rb.target_fcc_ua = prev.target_fcc_ua;
        rb.applied_fv_mv = prev.applied_fv_mv;
        rb.we_suspended_chg = prev.we_suspended_chg;
        rb.fcc_init = prev.fcc_init;
        rb.qc_detect_sent = prev.qc_detect_sent;
        rb.droop_clean_polls = prev.droop_clean_polls;
        rb.mode = prev.mode;
        fc_store_state(s, &rb);
    }

    if (out.thermal_changed) s->fc_log_flags |= FC_LOG_THERMAL;
    if (out.hv_up) s->fc_log_flags |= FC_LOG_HV_UP;
    if (out.hv_down) s->fc_log_flags |= FC_LOG_HV_DOWN;
    if (out.collapse_flag) s->fc_log_flags |= FC_LOG_COLLAPSE;
    if (out.vbat_fault_new) s->fc_log_flags |= FC_LOG_VBAT_FAULT;
    if (out.s2_guard_new) s->fc_log_flags |= FC_LOG_2S_GUARD;
    if (out.sc8547_fail) s->fc_log_flags |= FC_LOG_SC8547;
    if (out.boost27_enter || out.boost27_leave) s->fc_log_flags |= FC_LOG_BOOST27;
    if (out.charge_limit_changed) s->fc_log_flags |= FC_LOG_CHARGE_LIMIT;
    /* v2.5.2.0: publish live ChargeLimitActive / ChargeLimitBypassOnce / pct to State. */
    fc_publish_charge_limit(s);
    if (out.fast_poll_ms > 0) fc_mark_fast(s, now, (uint64_t)out.fast_poll_ms);
}

static void publish_battery(OTG_CTX *s) {
    if (!s->batt_cb) return;
    /* Wait for a complete core set so Windows never sees half-initialized values. */
    const uint32_t core = VM_SOC | VM_VOLT | VM_CURR | VM_USB_ONLINE | VM_BATT_STATUS;
    if ((s->valid_mask & core) != core) return;

    WINSHENG_BATTMGR_SNAPSHOT snap;
    a_zero(&snap, sizeof(snap));
    snap.Magic = WINSHENG_BATTMGR_MAGIC;
    snap.Version = WINSHENG_BATTMGR_VERSION;
    snap.Seq = ++s->pub_seq;
    snap.Present = (s->valid_mask & VM_PRESENT) ? (s->present != 0 ? 1U : 0U) : 1U;

    uint32_t cap = (s->soc_x100 >= 0) ? (uint32_t)s->soc_x100 : 0U;
    if (cap > 10000U) cap = 10000U;
    uint32_t pct = (cap + 50U) / 100U;
    if (pct > 100U) pct = 100U;
    /* Slew-limit reported percentage so a gauge glitch cannot jump Windows battery UI. */
    if (s->pub_pct_valid) {
        if (pct > s->last_pub_pct + 2U) pct = s->last_pub_pct + 2U;
        else if (pct + 2U < s->last_pub_pct) pct = (s->last_pub_pct >= 2U) ? (s->last_pub_pct - 2U) : 0U;
    }
    s->last_pub_pct = pct;
    s->pub_pct_valid = TRUE;
    snap.Percent = pct;

    uint32_t valid = WINSHENG_BM_VALID_SOC | WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS;
    /* Accept both 1S (OPD2404 ~3.8-4.4 V) and 2S-series dual-cell packs (up to 10 V). */
    if (s->volt_uv >= 2500000 && s->volt_uv <= 10000000) {
        snap.VoltageMv = (uint32_t)s->volt_uv / 1000U;
        valid |= WINSHENG_BM_VALID_VOLT;
    }
    if (s->curr_ua != (int32_t)0x80000000) {
        /* OPD2404 reports discharge positive; Battery Class wants charge positive. */
        int64_t ma = -(int64_t)s->curr_ua / 1000LL;
        if (ma >= -30000LL && ma <= 30000LL) {
            snap.CurrentMa = (int32_t)ma;
            valid |= WINSHENG_BM_VALID_CURR;
        }
    }
    if (s->valid_mask & VM_TEMP) {
        snap.TempC_x100 = (s->temp_x100 >= -4000 && s->temp_x100 <= 9000) ? s->temp_x100 : 2800;
        valid |= WINSHENG_BM_VALID_TEMP;
    }

    /* OPD2404: never report external AC online when tablet is sourcing 5V OTG (otg_online or typec_mode==SRC) */
    BOOLEAN sourcing = s->otg_online || (s->typec_mode == 1);
    BOOLEAN realAc = (!sourcing && s->usb_online > 0) ? TRUE : FALSE;
    snap.UsbOnline = realAc ? 1U : 0U;

    /* Trust PMIC battery status even when a weak adapter cannot keep up with load:
     * usb_online stays 1 and qcompower_rate reports POWER_ON_LINE|DISCHARGING. */
    if (s->batt_status == 1 && realAc)      snap.BattStatus = WINSHENG_PSY_STATUS_CHARGING;
    else if (s->batt_status == 4 && realAc) snap.BattStatus = WINSHENG_PSY_STATUS_FULL;
    else if (s->batt_status == 3 && realAc) snap.BattStatus = WINSHENG_PSY_STATUS_NOT_CHARGING;
    else                                    snap.BattStatus = WINSHENG_PSY_STATUS_DISCHARGING;

    snap.DesignMah = (s->valid_mask & VM_DESIGN_MAH) ? (uint32_t)s->design_mah : 9510U;
    if (snap.DesignMah < 3000U || snap.DesignMah > 20000U) snap.DesignMah = 9510U;
    snap.FullMah = (s->valid_mask & VM_FULL_MAH) ? (uint32_t)s->full_mah : snap.DesignMah;
    if (snap.FullMah < 3000U || snap.FullMah > 20000U) snap.FullMah = snap.DesignMah;
    if (s->valid_mask & (VM_FULL_MAH | VM_DESIGN_MAH)) valid |= WINSHENG_BM_VALID_DESIGN_FULL;

    if (s->valid_mask & VM_CHARGE_CNT) {
        uint32_t rawcc = (uint32_t)s->charge_counter_ua;
        uint32_t cc = (rawcc > 50000U) ? ((rawcc + 500U) / 1000U) : rawcc;
        if (cc <= 30000U) {
            snap.ChargeCounterMah = cc;
            valid |= WINSHENG_BM_VALID_CHARGE_COUNTER;
        }
    }
    if (s->valid_mask & VM_HEALTH) {
        snap.Health = (uint32_t)s->health;
        valid |= WINSHENG_BM_VALID_HEALTH;
    }
    if ((s->valid_mask & VM_DESIGN_MAH) && snap.DesignMah > 0U && snap.FullMah > 0U) {
        uint32_t soh = (snap.FullMah * 100U + snap.DesignMah / 2U) / snap.DesignMah;
        if (soh > 0U && soh <= 100U) {
            snap.SohPercent = soh;
            valid |= WINSHENG_BM_VALID_HEALTH;
        }
    }
    if (s->valid_mask & VM_CHARGE_TYPE) {
        /* OPD2404 BATT_CHG_TYPE (prop 3): standard / fast / vooc / supervooc */
        snap.QuickChargeType = (s->charge_type >= 0) ? (uint32_t)s->charge_type : 0U;
        valid |= WINSHENG_BM_VALID_XM_FASTCHG;
    }
    if (s->valid_mask & VM_USB_SUBTYPE) snap.AdapterId = (uint32_t)s->usb_subtype;

    if (realAc) {
        if ((s->valid_mask & VM_USB_VOLT) && s->usb_uv >= 2500000 && s->usb_uv <= 30000000)
            snap.UsbVoltageMv = (uint32_t)s->usb_uv / 1000U;
        if ((s->valid_mask & VM_USB_CURR) && s->usb_curr_ua > 0 && s->usb_curr_ua <= 30000000)
            snap.UsbCurrentMa = (uint32_t)s->usb_curr_ua / 1000U;
        if ((s->valid_mask & VM_USB_CURR_MAX) && s->usb_curr_max_ua > 0 && s->usb_curr_max_ua <= 30000000)
            snap.UsbCurrentMaxMa = (uint32_t)s->usb_curr_max_ua / 1000U;
        if ((s->valid_mask & VM_USB_LIMIT) && s->usb_input_limit_ua > 0 && s->usb_input_limit_ua <= 30000000)
            snap.UsbInputLimitMa = (uint32_t)s->usb_input_limit_ua / 1000U;

        uint32_t adap = (s->valid_mask & VM_USB_ADAP) ? (uint32_t)s->usb_adap_type : 0U;
        uint32_t utype = (s->valid_mask & VM_USB_TYPE) ? (uint32_t)s->usb_type : 0U;
        snap.UsbAdapType = adap ? adap : utype;
        snap.UsbType = utype ? utype : adap;
        snap.RealType = snap.UsbAdapType;

        uint32_t effType = snap.RealType;
        BOOLEAN isPd = (effType == WINSHENG_USB_TYPE_PD ||
                        effType == WINSHENG_USB_TYPE_PD_DRP ||
                        effType == WINSHENG_USB_TYPE_PD_PPS);
        BOOLEAN isPps = (effType == WINSHENG_USB_TYPE_PD_PPS);
        uint32_t pwr = qfcp_calc_power_max_w(
            s->usb_uv, (s->valid_mask & VM_USB_VOLT) ? 1 : 0,
            s->usb_volt_max_uv, (s->valid_mask & VM_USB_VOLT_MAX) ? 1 : 0,
            s->usb_curr_ua, (s->valid_mask & VM_USB_CURR) ? 1 : 0,
            s->usb_curr_max_ua, (s->valid_mask & VM_USB_CURR_MAX) ? 1 : 0,
            s->usb_input_limit_ua, (s->valid_mask & VM_USB_LIMIT) ? 1 : 0);
        if (pwr > 0U) snap.PowerMaxW = pwr;
        /* PD/PPS verified flag + fast charge category for consumers/log diagnostics. */
        snap.PdVerified = (isPd || isPps) ? 1U : 0U;
        BOOLEAN fastType = ((s->valid_mask & VM_CHARGE_TYPE) && s->charge_type >= 1) ? TRUE : FALSE;
        snap.FastchgMode = (isPd || fastType || snap.PowerMaxW >= 15U) ? 1U : 0U;
        valid |= WINSHENG_BM_VALID_XM_FASTCHG;
    } else {
        snap.PdVerified = 0U;
        snap.FastchgMode = 0U;
        snap.PowerMaxW = 0U;
        snap.QuickChargeType = 0U;
    }

    /* v3 fast-charge & live wattage telemetry (backward-compatible append after v2 fields) */
    snap.UsbPowerMw = realAc
        ? (uint32_t)(((uint64_t)snap.UsbVoltageMv * (uint64_t)snap.UsbCurrentMa + 500ULL) / 1000ULL)
        : 0U;
    snap.AdapterSubtype = (s->valid_mask & VM_USB_SUBTYPE) ? (uint32_t)s->usb_subtype : 0U;
    snap.FastChargeMode = (s->fc_mode >= 0 && s->fc_mode <= 3) ? (uint32_t)s->fc_mode : 0U;
    snap.AppliedIclMa = (s->fc_applied_icl_ua > 0) ? ((uint32_t)s->fc_applied_icl_ua / 1000U) : 0U;
    snap.TargetIclMa = (s->fc_target_icl_ua > 0) ? ((uint32_t)s->fc_target_icl_ua / 1000U) : 0U;
    snap.AppliedFccMa = (s->fc_applied_fcc_ua > 0) ? ((uint32_t)s->fc_applied_fcc_ua / 1000U) : 0U;
    snap.TargetFccMa = (s->fc_target_fcc_ua > 0) ? ((uint32_t)s->fc_target_fcc_ua / 1000U) : 0U;
    snap.AppliedFvMv = (s->fc_applied_fv_mv > 0) ? (uint32_t)s->fc_applied_fv_mv : 0U;
    snap.PdRequestedMv = (s->fc_pd_req_mv > 0) ? (uint32_t)s->fc_pd_req_mv : 0U;
    snap.QcRequestedMv = (s->fc_qc_req_mv > 0) ? (uint32_t)s->fc_qc_req_mv : 0U;
    snap.ThermalSuspended = (s->fc_thermal_suspended != 0) ? 1U : 0U;
    snap.CollapseCeilingMa = (s->fc_collapse_ceiling_ua > 0) ? ((uint32_t)s->fc_collapse_ceiling_ua / 1000U) : 0U;
    snap.Sc8547Ready = s->fc_sc8547_ready ? 1U : 0U;
    snap.LastSetRc = s->fc_last_set_rc;

    snap.ValidMask = valid;
    ExNotifyCallback(s->batt_cb, &snap, NULL);
}

static BOOLEAN glink_attach_channels(OTG_CTX *s) {
    QcomGlinkClient cli = { pmic_on_state, pmic_on_rx };
    s->pmic = qcom_glink_channel(&s->link, "PMIC_RTR_ADSP_APPS", 1024U, 8U, s->rx_buf, &cli, s, 0);
    if (!s->pmic) return FALSE;
    QcomGlinkClient aud_cli = { aud_on_state, aud_on_rx };
    s->aud = qcom_glink_channel(&s->link, "adsp_apps", 512U, 20U, s->aud_rx_buf, &aud_cli, s, 0);
    QcomGlinkClient qrtr_cli = { qrtr_on_state, qrtr_on_rx };
    s->qrtr = qcom_glink_channel(&s->link, "IPCRTR", 4096U, 8U, s->qrtr_rx_buf, &qrtr_cli, s, 0);
    QcomGlinkClient frpc_cli = { frpc_on_state, frpc_on_rx };
    s->frpc = qcom_glink_channel(&s->link, "fastrpcglink-apps-dsp", 128U, 16U, s->frpc_rx_buf, &frpc_cli, s, 0);
    return (s->aud && s->qrtr && s->frpc) ? TRUE : FALSE;
}

static void glink_force_active_open(OTG_CTX *s) {
    QcomGlinkChannel *chs[4] = { s->pmic, s->aud, s->qrtr, s->frpc };
    for (int i = 0; i < 4; i++) {
        QcomGlinkChannel *c = chs[i];
        if (c && !c->up) {
            c->initiator = 1;
            c->intent_asked = 0;
            c->open_sent = 0;
            c->open_acked = 0;
        }
    }
}

static void glink_clear_stale_queues(OTG_CTX *s) {
    KIRQL irql;
    s->aud_rx_head = 0U;
    s->aud_rx_count = 0U;
    irql = KeAcquireSpinLockRaiseToDpc(&s->aud_tx_lock);
    s->aud_tx_head = 0U;
    s->aud_tx_count = 0U;
    KeReleaseSpinLock(&s->aud_tx_lock, irql);
    irql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_rx_lock);
    s->qrtr_rx_head = 0U;
    s->qrtr_rx_count = 0U;
    KeReleaseSpinLock(&s->qrtr_rx_lock, irql);
    irql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_tx_lock);
    s->qrtr_tx_head = 0U;
    s->qrtr_tx_count = 0U;
    KeReleaseSpinLock(&s->qrtr_tx_lock, irql);
    irql = KeAcquireSpinLockRaiseToDpc(&s->frpc_rx_lock);
    s->frpc_rx_head = 0U;
    s->frpc_rx_count = 0U;
    KeReleaseSpinLock(&s->frpc_rx_lock, irql);
    irql = KeAcquireSpinLockRaiseToDpc(&s->frpc_tx_lock);
    s->frpc_tx_head = 0U;
    s->frpc_tx_count = 0U;
    KeReleaseSpinLock(&s->frpc_tx_lock, irql);
}

static BOOLEAN glink_soft_relink(OTG_CTX *s, uint64_t now) {
    if (s->last_relink_ms != 0ULL && now < s->last_relink_ms + 3000ULL) return FALSE;
    s->last_relink_ms = now;
    s->link_resets++;
    s->relinks_since_up++;
    BOOLEAN hadAlt = s->altLastValid;

    s->channel_up = FALSE;
    s->aud_up = FALSE;
    s->qrtr_up = FALSE;
    s->frpc_up = FALSE;
    s->init_sent = FALSE;
    s->spf_state = 0U;
    s->altmodeNeedEnable = FALSE;
    s->altmodeNeedAck = FALSE;
    s->altmodeEnablePending = FALSE;
    s->altmodeEnableAcked = FALSE;
    s->altmodeEnableAttempts = 0U;
    s->altLastValid = FALSE;
    s->altLastPacked = 0U;
    if (hadAlt) __atomic_store_n(&s->altResyncPending, 1, __ATOMIC_RELEASE);
    s->link_active_open_sent = FALSE;

    glink_clear_stale_queues(s);
    qcom_glink_init(&s->link, s->tx_fifo, s->rx_fifo, glink_kick, s);
    if (s->rx_known) qcom_glink_set_rx(&s->link, s->rx_base, s->rx_len);
    BOOLEAN attached = glink_attach_channels(s);
    s->link_up_since_ms = now;
    s->last_rx_ms = now;
    a_log_kv("[GLINK] soft relink # / rx / attached", s->link_resets, s->rx_known ? 1U : 0U, attached ? 1U : 0U);
    return TRUE;
}

static BOOLEAN boot_opd2404_adsp(OTG_CTX *s, volatile LONG *stopping);

/* Last-resort recovery when repeated soft relinks fail to bring PMIC_RTR back:
 * clean PAS_SHUTDOWN + ADSP firmware reload + fresh GLink FIFOs/channels. */
static BOOLEAN glink_hard_recover(OTG_CTX *s, volatile LONG *stopping, uint64_t now) {
    if (s->last_hard_recover_ms != 0ULL && now < s->last_hard_recover_ms + 20000ULL) return FALSE;
    s->last_hard_recover_ms = now;
    s->relinks_since_up = 0U;
    s->link_resets++;
    a_log("[GLINK] hard recovery: PAS_SHUTDOWN + ADSP reload\r\n");

    BOOLEAN hadAlt = s->altLastValid;
    s->channel_up = FALSE;
    s->aud_up = FALSE;
    s->qrtr_up = FALSE;
    s->frpc_up = FALSE;
    s->init_sent = FALSE;
    s->spf_state = 0U;
    s->altmodeNeedEnable = FALSE;
    s->altmodeNeedAck = FALSE;
    s->altmodeEnablePending = FALSE;
    s->altmodeEnableAcked = FALSE;
    s->altLastValid = FALSE;
    s->altLastPacked = 0U;
    if (hadAlt) __atomic_store_n(&s->altResyncPending, 1, __ATOMIC_RELEASE);
    s->link_active_open_sent = FALSE;
    glink_clear_stale_queues(s);

    uint64_t r0 = 0, r1 = 0;
    (void)scm_call64(0x42000206ULL, 1ULL, PAS_ID_ADSP, 0, 0, 0, &r0, &r1);
    (void)scm_call64(0x42000206ULL, 1ULL, PAS_ID_ADSP_DTB, 0, 0, 0, &r0, &r1);
    if (s->tx_fifo.head) *s->tx_fifo.head = 0;
    if (s->tx_fifo.tail) *s->tx_fifo.tail = 0;
    if (s->rx_fifo.head) *s->rx_fifo.head = 0;
    if (s->rx_fifo.tail) *s->rx_fifo.tail = 0;
    a_sleep_ms(80);
    if (!boot_opd2404_adsp(s, stopping)) {
        a_log("[GLINK] hard recovery boot failed\r\n");
        s->last_relink_ms = now;
        s->link_up_since_ms = now;
        s->last_rx_ms = now;
        return FALSE;
    }
    qcom_glink_init(&s->link, s->tx_fifo, s->rx_fifo, glink_kick, s);
    if (s->rx_known) qcom_glink_set_rx(&s->link, s->rx_base, s->rx_len);
    BOOLEAN attached = glink_attach_channels(s);
    s->link_up_since_ms = now;
    s->last_rx_ms = now;
    s->last_relink_ms = now;
    a_log_kv("[GLINK] hard recovery done # / attached", s->link_resets, attached ? 1U : 0U, 0);
    return TRUE;
}

static BOOLEAN boot_opd2404_adsp(OTG_CTX *s, volatile LONG *stopping) {
    static const WCHAR kAdspDir[] = L"\\SystemRoot\\System32\\drivers\\caihong_adsp";
    a_log("=== CaihongAdspOtg OPD2404 SM8650 v2.6.3.0 Start ===\r\n");

    /* Wait up to 10s for caihong_adsp\adsp.mdt to be readable */
    WCHAR testPath[280];
    build_fw_path(testPath, kAdspDir, L"adsp", -1);
    BOOLEAN found = FALSE;
    for (int i = 0; i < 20 && !__atomic_load_n(stopping, __ATOMIC_ACQUIRE); i++) {
        UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK isb; HANDLE h = NULL;
        RtlInitUnicodeString(&u, testPath);
        a_zero(&oa, sizeof(oa));
        oa.Length = sizeof(oa); oa.ObjectName = &u; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
        if (NT_SUCCESS(ZwCreateFile(&h, 0x00120089U, &oa, &isb, NULL, 0, 3U, 1U, 0x20U, NULL, 0)) && h) {
            ZwClose(h);
            found = TRUE;
            break;
        }
        a_sleep_ms(500);
    }
    if (!found) {
        a_log("[PIL] caihong_adsp\\adsp.mdt not found\r\n");
        return FALSE;
    }

    /* Vote ADSP proxy ARC rails (xo.lvl, lcx.lvl, lmx.lvl) via CMD_DB + RSC TCS 1 */
    volatile uint8_t *cdb = map_io(PA_CMD_DB_BASE, 0x20000U, MmNonCached);
    volatile uint8_t *rsc = map_io(PA_RSC_DRV2_BASE, 0x2000U, MmNonCached);
    uint8_t *dbCopy = (uint8_t *)ExAllocatePool2(0x40ULL, 0x20000U, TAG_ADSP);
    if (cdb && rsc && dbCopy) {
        for (uint32_t o = 0; o < 0x20000U; o += 4U) {
            uint32_t w = rd32(cdb, o);
            dbCopy[o+0] = (uint8_t)w; dbCopy[o+1] = (uint8_t)(w >> 8);
            dbCopy[o+2] = (uint8_t)(w >> 16); dbCopy[o+3] = (uint8_t)(w >> 24);
        }
        uint32_t idx = 0;
        uint32_t xo  = cmd_db_arc_find(dbCopy, "xo.lvl",  0x080U, &idx);
        if (xo)  rpmh_tcs1_write(rsc, xo, idx);
        uint32_t lcx = cmd_db_arc_find(dbCopy, "lcx.lvl", 0x180U, &idx);
        if (lcx) { s->lcx_addr = lcx; rpmh_tcs1_write(rsc, lcx, idx); }
        uint32_t lmx = cmd_db_arc_find(dbCopy, "lmx.lvl", 0x180U, &idx);
        if (lmx) { s->lmx_addr = lmx; rpmh_tcs1_write(rsc, lmx, idx); }
        a_log_kv("[PIL] RPMh proxy votes xo/lcx/lmx", xo, lcx, lmx);
    }
    if (dbCopy) ExFreePoolWithTag(dbCopy, TAG_ADSP);
    if (rsc)    MmUnmapIoSpace((PVOID)rsc, 0x2000U);
    if (cdb)    MmUnmapIoSpace((PVOID)cdb, 0x20000U);

    if (!aoss_qmp_send("{class: image, res: load_state, name: adsp, val: on}")) {
        a_log("[PIL] AOSS QMP adsp=on failed (continuing)\r\n");
    } else {
        a_log("[PIL] AOSS QMP adsp=on OK\r\n");
    }

    PVOID dtbMeta = NULL, fwMeta = NULL;
    SIZE_T dtbMetaSz = 0, fwMetaSz = 0;
    if (!load_elf_split(kAdspDir, L"adsp_dtb", PAS_ID_ADSP_DTB, PA_ADSP_DTB_BASE, SZ_ADSP_DTB_REGION, &dtbMeta, &dtbMetaSz)) {
        return FALSE;
    }
    uint64_t r0 = ~0ULL, r1 = 0;
    if (!scm_call64(0x42000205ULL, 1ULL, PAS_ID_ADSP_DTB, 0, 0, 0, &r0, &r1)) {
        a_log_kv("[PIL] PAS_AUTH(adsp_dtb) fail", r0, r1, 0);
        MmFreeContiguousMemorySpecifyCache(dtbMeta, dtbMetaSz, MmNonCached);
        return FALSE;
    }
    a_log("[PIL] adsp_dtb AUTH OK\r\n");

    if (!load_elf_split(kAdspDir, L"adsp", PAS_ID_ADSP, PA_ADSP_FW_BASE, SZ_ADSP_FW_REGION, &fwMeta, &fwMetaSz)) {
        MmFreeContiguousMemorySpecifyCache(dtbMeta, dtbMetaSz, MmNonCached);
        return FALSE;
    }
    if (!scm_call64(0x42000205ULL, 1ULL, PAS_ID_ADSP, 0, 0, 0, &r0, &r1)) {
        a_log_kv("[PIL] PAS_AUTH(adsp) fail", r0, r1, 0);
        MmFreeContiguousMemorySpecifyCache(fwMeta, fwMetaSz, MmNonCached);
        MmFreeContiguousMemorySpecifyCache(dtbMeta, dtbMetaSz, MmNonCached);
        return FALSE;
    }
    a_log("[PIL] ADSP PAS_AUTH_AND_RESET OK!\r\n");
    MmFreeContiguousMemorySpecifyCache(fwMeta, fwMetaSz, MmNonCached);
    MmFreeContiguousMemorySpecifyCache(dtbMeta, dtbMetaSz, MmNonCached);
    return TRUE;
}

typedef struct {
    volatile LONG *stopping;
    PVOID          thread_obj;
} ADSP_HOST;

static ADSP_HOST g_AdspHost;

static VOID AdspOtgWorker(PVOID param) {
    volatile LONG *stopping = (volatile LONG *)param;
    /* v2.3.3.0: 音频 GLink TX/RX 共用本循环，必须高于普通线程，避免 2ms 轮询被抢占 */
    (void)KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY + 2);
    OTG_CTX *s = (OTG_CTX *)ExAllocatePool2(0x40ULL, sizeof(OTG_CTX), TAG_ADSP);
    if (!s) { PsTerminateSystemThread(0); return; }
    a_zero(s, sizeof(*s));
    s->vbus_boost_sent = -1;

    /* Create / open callbacks to feed QcomPower, QcomUsb, and CaihongAudio */
    KeInitializeSpinLock(&s->aud_tx_lock);
    KeInitializeSpinLock(&s->qrtr_tx_lock);
    KeInitializeSpinLock(&s->qrtr_rx_lock);
    KeInitializeSpinLock(&s->frpc_tx_lock);
    KeInitializeSpinLock(&s->frpc_rx_lock);
    KeInitializeEvent(&s->tx_wake_ev, 1 /* SynchronizationEvent */, FALSE);
    {
        UNICODE_STRING ub, uu, uac, uar; OBJECT_ATTRIBUTES oa;
        RtlInitUnicodeString(&ub, WINSHENG_BATTMGR_CB_NAME);
        a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &ub; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
        (void)ExCreateCallback(&s->batt_cb, &oa, TRUE, TRUE);
        RtlInitUnicodeString(&uu, L"\\Callback\\WinShengUsbEvent");
        a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &uu; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
        (void)ExCreateCallback(&s->usb_cb, &oa, TRUE, TRUE);
        {
            UNICODE_STRING uda, udr;
            RtlInitUnicodeString(&uda, L"\\Callback\\WinShengDpAltMode");
            a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &uda; oa.Attributes = OBJ_CASE_INSENSITIVE;
            (void)ExCreateCallback(&s->dp_alt_cb, &oa, TRUE, TRUE);
            RtlInitUnicodeString(&udr, L"\\Callback\\WinShengDpAltModeReq");
            a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &udr; oa.Attributes = OBJ_CASE_INSENSITIVE;
            if (NT_SUCCESS(ExCreateCallback(&s->dp_alt_req_cb, &oa, TRUE, TRUE)) && s->dp_alt_req_cb) {
                s->dp_alt_req_reg = ExRegisterCallback(s->dp_alt_req_cb, dp_alt_req_callback, s);
            }
        }
        RtlInitUnicodeString(&uac, CAIHONG_ADSP_AUDIO_CTL_CB);
        a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &uac; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
        if (NT_SUCCESS(ExCreateCallback(&s->aud_ctl_cb, &oa, TRUE, TRUE)) && s->aud_ctl_cb) {
            s->aud_ctl_reg = ExRegisterCallback(s->aud_ctl_cb, aud_ctl_callback, s);
        }
        RtlInitUnicodeString(&uar, CAIHONG_ADSP_AUDIO_RX_CB);
        a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &uar; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
        (void)ExCreateCallback(&s->aud_rx_cb, &oa, TRUE, TRUE);

        UNICODE_STRING uqc, uqr, ufc, ufr;
        RtlInitUnicodeString(&uqc, CAIHONG_ADSP_QRTR_CTL_CB);
        a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &uqc; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
        if (NT_SUCCESS(ExCreateCallback(&s->qrtr_ctl_cb, &oa, TRUE, TRUE)) && s->qrtr_ctl_cb)
            s->qrtr_ctl_reg = ExRegisterCallback(s->qrtr_ctl_cb, qrtr_ctl_callback, s);
        RtlInitUnicodeString(&uqr, CAIHONG_ADSP_QRTR_RX_CB);
        a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &uqr; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
        (void)ExCreateCallback(&s->qrtr_rx_cb, &oa, TRUE, TRUE);
        RtlInitUnicodeString(&ufc, CAIHONG_ADSP_FRPC_CTL_CB);
        a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &ufc; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
        if (NT_SUCCESS(ExCreateCallback(&s->frpc_ctl_cb, &oa, TRUE, TRUE)) && s->frpc_ctl_cb)
            s->frpc_ctl_reg = ExRegisterCallback(s->frpc_ctl_cb, frpc_ctl_callback, s);
        RtlInitUnicodeString(&ufr, CAIHONG_ADSP_FRPC_RX_CB);
        a_zero(&oa, sizeof(oa)); oa.Length = sizeof(oa); oa.ObjectName = &ufr; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
        (void)ExCreateCallback(&s->frpc_rx_cb, &oa, TRUE, TRUE);
    }

    volatile uint8_t *smem_va = map_io(PA_SMEM_BASE, SZ_SMEM, MmNonCached);
    volatile uint8_t *mutex   = map_io(PA_TCSR_MUTEX3, 0x1000U, MmNonCached);
    s->ipcc                   = map_io(PA_IPCC_BASE, 0x1000U, MmNonCached);
    if (!smem_va || !mutex || !s->ipcc) {
        a_log("[ADSP] MMIO map failed\r\n");
        goto cleanup;
    }

    QcomSmem smem = { smem_va, SZ_SMEM };
    QcomSmemPartition part;
    if (qcom_smem_partition(&smem, SMEM_HOST_APPS, SMEM_HOST_ADSP, &part) != QcomSmemOk) {
        a_log("[ADSP] SMEM partition APPS<->ADSP not found\r\n");
        goto cleanup;
    }

    /* Acquire TCSR HW mutex 3 and allocate SMP2P out (429) + GLink desc (478) + TX FIFO (479) */
    BOOLEAN locked = FALSE;
    for (int n = 0; n < 1000; n++) {
        wr32(mutex, 0, 1U);
        if (rd32(mutex, 0) == 1U) { locked = TRUE; break; }
        KeStallExecutionProcessor(10);
    }
    if (!locked) { a_log("[ADSP] TCSR mutex timeout\r\n"); goto cleanup; }
    int rc_out  = qcom_smem_alloc(&smem, &part, SMEM_SMP2P_ADSP_OUT, SMP2P_ITEM_BYTES);
    int rc_desc = qcom_smem_alloc(&smem, &part, SMEM_GLINK_DESC, 32U);
    int rc_tx   = qcom_smem_alloc(&smem, &part, SMEM_GLINK_FIFO_0, 16384U);
    wr32(mutex, 0, 0U);
    a_log_kv("[SMEM] alloc out/desc/tx", (uint32_t)rc_out, (uint32_t)rc_desc, (uint32_t)rc_tx);

    uint32_t out_off = 0, out_sz = 0, desc_off = 0, desc_sz = 0, tx_off = 0, tx_sz = 0;
    if (qcom_smem_find(&smem, &part, SMEM_SMP2P_ADSP_OUT, &out_off, &out_sz) != QcomSmemOk ||
        qcom_smem_find(&smem, &part, SMEM_GLINK_DESC, &desc_off, &desc_sz) != QcomSmemOk ||
        qcom_smem_find(&smem, &part, SMEM_GLINK_FIFO_0, &tx_off, &tx_sz) != QcomSmemOk) {
        a_log("[SMEM] find items failed\r\n");
        goto cleanup;
    }

    /* Initialize SMP2P master-kernel BEFORE booting ADSP */
    volatile uint8_t *smp_out = smem_va + out_off;
    if (rd32(smp_out, 0) != SMP2P_MAGIC) {
        for (uint32_t b = 0; b + 4U <= out_sz; b += 4U) wr32(smp_out, b, 0U);
        wr32(smp_out, 0U,  SMP2P_MAGIC);
        wr32(smp_out, 4U,  1U | (1U << 8));
        wr32(smp_out, 8U,  SMEM_HOST_APPS | (SMEM_HOST_ADSP << 16));
        wr32(smp_out, 12U, 16U);
        wr32(smp_out, 16U, 0U);
        static const char kn[16] = "master-kernel";
        for (int i = 0; i < 16; i++) smp_out[20U + i] = (uint8_t)kn[i];
        wr32(smp_out, 36U, 0U);
        wr32(smp_out, 12U, 16U | (1U << 16));
    }
    wr32(s->ipcc, IPCC_SEND_ID_OFF, IPCC_ID(IPCC_CLIENT_LPASS, IPCC_SIGNAL_SMP2P));

    /* Check if ADSP RX FIFO already exists; on hot-reload, cleanly reset prior ADSP via PAS_SHUTDOWN
     * so GLink FIFO pointers and channels re-handshake cleanly without requiring a Windows reboot. */
    uint32_t rx_off = 0, rx_sz = 0;
    if (qcom_smem_find(&smem, &part, SMEM_GLINK_FIFO_1, &rx_off, &rx_sz) == QcomSmemOk && rx_sz >= 4096U) {
        uint64_t r0 = 0, r1 = 0;
        (void)scm_call64(0x42000206ULL, 1ULL, PAS_ID_ADSP, 0, 0, 0, &r0, &r1);
        (void)scm_call64(0x42000206ULL, 1ULL, PAS_ID_ADSP_DTB, 0, 0, 0, &r0, &r1);
        volatile uint32_t *dpre = (volatile uint32_t *)(smem_va + desc_off);
        dpre[0] = 0; dpre[1] = 0; dpre[2] = 0; dpre[3] = 0;
        a_sleep_ms(60);
        a_log("[ADSP] Clean PAS_SHUTDOWN of prior ADSP session -> rebooting ADSP\r\n");
    }
    if (!boot_opd2404_adsp(s, stopping)) {
        a_log("[ADSP] boot_opd2404_adsp failed\r\n");
        goto cleanup;
    }

    volatile uint32_t *d = (volatile uint32_t *)(smem_va + desc_off);
    d[0] = 0; d[1] = 0; d[2] = 0; d[3] = 0;
    QcomGlinkFifo txf = { &d[1], &d[0], smem_va + tx_off, tx_sz };
    QcomGlinkFifo rxf = { &d[3], &d[2], NULL, 0 };
    s->tx_fifo = txf;
    s->rx_fifo = rxf;
    qcom_glink_init(&s->link, txf, rxf, glink_kick, s);
    if (!glink_attach_channels(s)) { a_log("[GLINK] channel alloc fail\r\n"); goto cleanup; }
    a_log_kv("[GLINK] qrtr/frpc ch", s->qrtr ? 1U : 0U, s->frpc ? 1U : 0U, 0);

    uint64_t next_poll = 0, next_drp_refresh = 0;
    uint32_t poll_idx = 0;
    BOOLEAN rx_attached = FALSE;
    BOOLEAN prev_ch_up = FALSE;
    s->last_loop_ms = a_now_ms();
    s->link_up_since_ms = s->last_loop_ms;
    s->last_rx_ms = s->last_loop_ms;

    /* v2.5.1.0: initialize dual SC8547A safety controller once at worker start
     * (Master SE2 0x988000 @0x6F + Slave SE0 0x980000 @0x6F, VOOCPHY OFF 0x2B=0x00). */
    s->fc_enabled = TRUE;
    s->fc_enable_mode = 1;
    s->fc_enabled_read = FALSE;
    s->fc_sc8547_ready = CaihongSc8547Init() ? 1 : 0;
    s->fc_sc8547_retry_ms = s->last_loop_ms + 5000ULL;
    s->fc_log_flags = FC_LOG_SC8547;
    {
        int32_t en0 = fc_read_enable_reg();
        s->fc_enable_mode = en0;
        s->fc_enabled = (en0 != 0) ? TRUE : FALSE;
        s->fc_enabled_read = TRUE;
        s->fc_enabled_next_ms = s->last_loop_ms + 5000ULL;
        a_log_kv("[FC] init EnableFastCharge(mode)/Sc8547Ready",
                 (uint32_t)s->fc_enable_mode, (uint32_t)s->fc_sc8547_ready, 0);
    }
    /* v2.5.2.0: seed battery health charge-limit registry mirror (defaults: off/80/0). */
    {
        int32_t clEn0 = 0, clPct0 = QFCP_CHARGE_LIMIT_DEFAULT_PCT, clOnce0 = 0;
        fc_read_charge_limit_reg(&clEn0, &clPct0, &clOnce0);
        s->cl_enable = clEn0;
        s->cl_percent = clPct0;
        s->cl_bypass_once = clOnce0;
        s->cl_reg_read = TRUE;
        s->cl_next_ms = s->last_loop_ms + 500ULL;
        s->fc_charge_limit_active = 0;
        s->fc_cl_legacy_fcc_held = 0;
        fc_publish_charge_limit(s);
        a_log_kv("[CL] init ChargeLimit en/pct/once", (uint32_t)clEn0, (uint32_t)clPct0, (uint32_t)clOnce0);
    }

    while (!__atomic_load_n(stopping, __ATOMIC_ACQUIRE)) {
        uint64_t now = a_now_ms();
        /* S0ix resume / long scheduler gap: force battery channel re-init, full poll refresh and AltMode resync */
        if (s->last_loop_ms != 0ULL && now > s->last_loop_ms + 1500ULL) {
            a_log_kv("[ADSP] resume gap ms", now - s->last_loop_ms, s->link_resets, s->channel_up ? 1U : 0U);
            s->pub_pct_valid = FALSE;
            s->init_sent = FALSE;
            next_poll = 0ULL;
            if (s->channel_up) {
                s->altmodeEnablePending = TRUE;
                s->altmodeEnableAcked = FALSE;
                s->altmodeEnableAttempts = 0U;
                s->altmodeEnableAtMs = now + 150ULL;
                if (s->altLastValid) __atomic_store_n(&s->altResyncPending, 1, __ATOMIC_RELEASE);
            }
        }
        s->last_loop_ms = now;
        /* Poll SMP2P slave-kernel handover (bit 2) to release lcx/lmx proxy votes */
        if (!s->handed_over) {
            uint32_t in_off = 0, in_sz = 0;
            if (qcom_smem_find(&smem, &part, SMEM_SMP2P_ADSP_IN, &in_off, &in_sz) == QcomSmemOk && in_sz >= 40U) {
                uint32_t sv = rd32(smem_va + in_off, 36U);
                if (sv & (1U << 2)) {
                    s->handed_over = TRUE;
                    volatile uint8_t *rsc = map_io(PA_RSC_DRV2_BASE, 0x2000U, MmNonCached);
                    if (rsc) {
                        if (s->lcx_addr) rpmh_tcs1_write(rsc, s->lcx_addr, 0U);
                        if (s->lmx_addr) rpmh_tcs1_write(rsc, s->lmx_addr, 0U);
                        MmUnmapIoSpace((PVOID)rsc, 0x2000U);
                    }
                    a_log_kv("[PIL] ADSP SMP2P handover OK sv=", sv, 0, 0);
                }
            }
        }

        if (!rx_attached && qcom_smem_find(&smem, &part, SMEM_GLINK_FIFO_1, &rx_off, &rx_sz) == QcomSmemOk && rx_sz >= 4096U) {
            s->rx_base = smem_va + rx_off;
            s->rx_len = rx_sz;
            s->rx_known = TRUE;
            qcom_glink_set_rx(&s->link, s->rx_base, s->rx_len);
            rx_attached = TRUE;
            s->link_up_since_ms = now;
            s->last_rx_ms = now;
            a_log_kv("[GLINK] RX FIFO attached", rx_off, rx_sz, 0);
        }

        int poll_rc = qcom_glink_poll(&s->link);
        if (poll_rc > 0) s->last_rx_ms = now;
        if ((poll_rc == QcomGlinkCorrupt || s->link.broken) && glink_soft_relink(s, now)) {
            a_log_kv("[GLINK] link corrupted -> soft relink", (uint64_t)(poll_rc == QcomGlinkCorrupt ? 1 : 2),
                     s->link_resets, s->last_rx_ms);
            rx_attached = s->rx_known;
        }
        if (prev_ch_up && !s->channel_up) {
            s->link_active_open_sent = FALSE;
            s->link_up_since_ms = now;
        }
        prev_ch_up = s->channel_up;

        /* PMIC telemetry watchdog: channel reported up but no response for 6s (ADSP reset after S0ix etc.) */
        if (s->channel_up && s->last_rx_ms != 0ULL && now > s->last_rx_ms + 6000ULL) {
            if (glink_soft_relink(s, now)) {
                a_log_kv("[GLINK] telemetry stale -> soft relink", now - s->last_rx_ms, s->link_resets, 0);
                rx_attached = s->rx_known;
            }
        }
        /* Fallback active OPEN when the remote never announces a channel (e.g. relink to a still-running ADSP) */
        if (rx_attached && !s->channel_up && s->link.version_agreed && !s->link_active_open_sent &&
            s->link_up_since_ms != 0ULL && now > s->link_up_since_ms + 4000ULL) {
            glink_force_active_open(s);
            s->link_active_open_sent = TRUE;
            a_log_kv("[GLINK] active OPEN fallback", now - s->link_up_since_ms, s->link_resets, 0);
        }
        if (!s->channel_up && s->relinks_since_up >= 3U && now > s->last_relink_ms + 7000ULL) {
            if (glink_hard_recover(s, stopping, now)) rx_attached = s->rx_known;
            prev_ch_up = FALSE;
        }

        /* Deliver buffered adsp_apps RX GPR packets to CaihongAudio outside GLink poll */
        while (s->aud_rx_count > 0U) {
            AUD_PKT_SLOT *sl = &s->aud_rx_q[s->aud_rx_head];
            uint32_t rlen = sl->len;
            uint8_t tmp[AUD_MAX_PKT_BYTES];
            a_copy(tmp, sl->data, rlen);
            s->aud_rx_head = (s->aud_rx_head + 1U) % AUD_RX_RING_SLOTS;
            s->aud_rx_count--;
            if (s->aud_rx_cb) ExNotifyCallback(s->aud_rx_cb, tmp, (PVOID)(ULONG_PTR)rlen);
        }

        if (s->aud_state_dirty) {
            s->aud_state_dirty = FALSE;
            a_log_kv("[GLINK] adsp_apps state", s->aud_up ? 1U : 0U, s->spf_state, 0);
        }

        /* Deliver buffered IPCRTR / fastrpc RX packets to QcomSensors outside GLink poll */
        while (s->qrtr_rx_count > 0U) {
            uint32_t rlen = 0;
            KIRQL lirql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_rx_lock);
            if (s->qrtr_rx_count > 0U) {
                QRTR_SLOT *sl = &s->qrtr_rx_q[s->qrtr_rx_head];
                rlen = sl->len;
                a_copy(s->link_drain_buf, sl->data, rlen);
                s->qrtr_rx_head = (s->qrtr_rx_head + 1U) % LINK_RX_RING_SLOTS;
                s->qrtr_rx_count--;
            }
            KeReleaseSpinLock(&s->qrtr_rx_lock, lirql);
            if (rlen && s->qrtr_rx_cb) ExNotifyCallback(s->qrtr_rx_cb, s->link_drain_buf, (PVOID)(ULONG_PTR)rlen);
        }
        while (s->frpc_rx_count > 0U) {
            uint32_t rlen = 0;
            KIRQL lirql = KeAcquireSpinLockRaiseToDpc(&s->frpc_rx_lock);
            if (s->frpc_rx_count > 0U) {
                FRPC_SLOT *sl = &s->frpc_rx_q[s->frpc_rx_head];
                rlen = sl->len;
                a_copy(s->link_drain_buf, sl->data, rlen);
                s->frpc_rx_head = (s->frpc_rx_head + 1U) % LINK_RX_RING_SLOTS;
                s->frpc_rx_count--;
            }
            KeReleaseSpinLock(&s->frpc_rx_lock, lirql);
            if (rlen && s->frpc_rx_cb) ExNotifyCallback(s->frpc_rx_cb, s->link_drain_buf, (PVOID)(ULONG_PTR)rlen);
        }
        /* Drain IPCRTR TX queue */
        if (s->qrtr && s->qrtr_up) {
            for (int burst = 0; burst < 8; burst++) {
                QRTR_SLOT pkt;
                BOOLEAN have = FALSE;
                KIRQL lirql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_tx_lock);
                if (s->qrtr_tx_count > 0U) {
                    pkt.len = s->qrtr_tx_q[s->qrtr_tx_head].len;
                    a_copy(pkt.data, s->qrtr_tx_q[s->qrtr_tx_head].data, pkt.len);
                    have = TRUE;
                }
                KeReleaseSpinLock(&s->qrtr_tx_lock, lirql);
                if (!have) break;
                if (qcom_glink_send(&s->link, s->qrtr, pkt.data, pkt.len) != QcomGlinkOk) break;
                lirql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_tx_lock);
                if (s->qrtr_tx_count > 0U) {
                    s->qrtr_tx_head = (s->qrtr_tx_head + 1U) % LINK_TX_RING_SLOTS;
                    s->qrtr_tx_count--;
                }
                KeReleaseSpinLock(&s->qrtr_tx_lock, lirql);
            }
        }
        /* Drain fastrpcglink TX queue */
        if (s->frpc && s->frpc_up) {
            for (int burst = 0; burst < 8; burst++) {
                FRPC_SLOT pkt;
                BOOLEAN have = FALSE;
                KIRQL lirql = KeAcquireSpinLockRaiseToDpc(&s->frpc_tx_lock);
                if (s->frpc_tx_count > 0U) {
                    pkt.len = s->frpc_tx_q[s->frpc_tx_head].len;
                    a_copy(pkt.data, s->frpc_tx_q[s->frpc_tx_head].data, pkt.len);
                    have = TRUE;
                }
                KeReleaseSpinLock(&s->frpc_tx_lock, lirql);
                if (!have) break;
                if (qcom_glink_send(&s->link, s->frpc, pkt.data, pkt.len) != QcomGlinkOk) break;
                lirql = KeAcquireSpinLockRaiseToDpc(&s->frpc_tx_lock);
                if (s->frpc_tx_count > 0U) {
                    s->frpc_tx_head = (s->frpc_tx_head + 1U) % LINK_TX_RING_SLOTS;
                    s->frpc_tx_count--;
                }
                KeReleaseSpinLock(&s->frpc_tx_lock, lirql);
            }
        }
        if (s->qrtr_state_dirty) {
            s->qrtr_state_dirty = FALSE;
            a_log_kv("[GLINK] IPCRTR state", s->qrtr_up ? 1U : 0U, 0, 0);
        }
        if (s->frpc_state_dirty) {
            s->frpc_state_dirty = FALSE;
            a_log_kv("[GLINK] fastrpc state", s->frpc_up ? 1U : 0U, 0, 0);
        }

        /* Probe APM SPF state once adsp_apps opens */
        uint64_t now_aud = a_now_ms();
        if (s->aud && s->aud_up && s->spf_state < 2U && now_aud >= s->next_spf_ms) {
            uint32_t gpr[6] = {
                (6U << 4) | (24U << 8),
                2U | (3U << 8), /* ADSP=2, APPS=3 */
                0x2000U,
                1U,             /* APM_IID */
                ++s->spf_token,
                0x01001021U     /* APM_CMD_GET_SPF_STATE */
            };
            if (qcom_glink_send(&s->link, s->aud, gpr, sizeof(gpr)) == QcomGlinkOk) {
                s->spf_state = 1U;
                s->next_spf_ms = now_aud + 500ULL;
            } else {
                s->next_spf_ms = now_aud + 100ULL;
            }
        }

        /* Drain pending audio GPR TX packets queued by CaihongAudio */
        if (s->aud && s->aud_up) {
            for (int burst = 0; burst < 8; burst++) {
                AUD_PKT_SLOT pkt;
                BOOLEAN have = FALSE;
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->aud_tx_lock);
                if (s->aud_tx_count > 0U) {
                    pkt.len = s->aud_tx_q[s->aud_tx_head].len;
                    a_copy(pkt.data, s->aud_tx_q[s->aud_tx_head].data, pkt.len);
                    have = TRUE;
                }
                KeReleaseSpinLock(&s->aud_tx_lock, irql);
                if (!have) break;
                int trc = qcom_glink_send(&s->link, s->aud, pkt.data, pkt.len);
                if (trc == QcomGlinkOk) {
                    irql = KeAcquireSpinLockRaiseToDpc(&s->aud_tx_lock);
                    if (s->aud_tx_count > 0U) {
                        s->aud_tx_head = (s->aud_tx_head + 1U) % AUD_TX_RING_SLOTS;
                        s->aud_tx_count--;
                    }
                    KeReleaseSpinLock(&s->aud_tx_lock, irql);
                } else {
                    break;
                }
            }
        }

        if (s->state_dirty) {
            s->state_dirty = FALSE;
            a_log_kv("[GLINK] PMIC_RTR_ADSP_APPS state", s->channel_up ? 1U : 0U, 0, 0);
        }
        if (s->notify_dirty) {
            s->notify_dirty = FALSE;
            if (s->last_notify_code != 0x80U) {
                a_log_kv("[OTG] BC_NOTIFY_IND", s->last_notify_code, s->otg_online ? 1U : 0U, s->otg_notifs);
            }
        }
        if (s->altLogDirty) {
            s->altLogDirty = FALSE;
            a_log_kv("[ALTMODE] rx svid/port/ori/mux",
                     ((uint64_t)s->altSvid << 32) | (uint64_t)s->altPort |
                     ((uint64_t)s->altOri << 8) | ((uint64_t)s->altMux << 16),
                     ((uint64_t)s->altPin) | ((uint64_t)s->altHpd << 8) | ((uint64_t)s->altIrq << 16),
                     ((uint64_t)s->altW[2] << 24) | (uint64_t)s->altW[3]);
        }
        /* USB-C DP AltMode owner 32780: resync broadcast even if PMIC channel down, then PAN_ACK -> delayed PAN_EN */
        if (__atomic_exchange_n(&s->altResyncPending, 0, __ATOMIC_ACQ_REL) != 0L) {
            uint32_t packed = s->altLastValid ? s->altLastPacked
                                              : (((uint32_t)ALTMODE_PACK_MAGIC & 0xFFU) << 24);
            if (s->dp_alt_cb) ExNotifyCallback(s->dp_alt_cb, (PVOID)(ULONG_PTR)packed, NULL);
            a_log_kv("[ALTMODE] notify DP packed", (uint64_t)packed,
                     s->altLastValid ? (uint64_t)s->altPort : 0xFFULL, (uint64_t)s->altPin);
        }
        if (s->channel_up) {
            if (s->altmodeNeedAck) {
                uint32_t ackPort = s->altmodeAckPort;
                uint32_t req[6] = { PMIC_OWNER_ALTMODE, PMIC_TYPE_REQ_RESP,
                                    ALTMODE_OP_PAN, ALTMODE_PAN_ACK, ackPort, 0U };
                if (pmic_send_u32s(s, req, 6U) == QcomGlinkOk) {
                    s->altmodeNeedAck = FALSE;
                    a_log_kv("[ALTMODE] PAN_ACK sent", (uint64_t)ackPort, (uint64_t)s->altPin,
                             (uint64_t)s->altHpd | ((uint64_t)s->altIrq << 8));
                }
            } else if (s->init_sent && s->altmodeEnablePending && !s->altmodeEnableAcked) {
                if (s->altmodeEnableAtMs == 0ULL) s->altmodeEnableAtMs = now + 250ULL;
                if (now >= s->altmodeEnableAtMs) {
                    if (s->altmodeEnableAttempts >= 5U) {
                        /* Back off after 5 unacked attempts; retry slowly (every 8s) without hammering PMIC */
                        s->altmodeEnableAttempts = 0U;
                        s->altmodeEnableAtMs = now + 8000ULL;
                    } else {
                        uint32_t req[6] = { PMIC_OWNER_ALTMODE, PMIC_TYPE_REQ_RESP,
                                            ALTMODE_OP_PAN, ALTMODE_PAN_EN, 0U, 0U };
                        if (pmic_send_u32s(s, req, 6U) == QcomGlinkOk) {
                            s->altmodeEnableAttempts++;
                            s->altmodeEnableAtMs = now + 1000ULL;
                            a_log_kv("[ALTMODE] PAN_EN sent", (uint64_t)s->altmodeEnableAttempts, 0, 0);
                        } else {
                            s->altmodeEnableAtMs = now + 250ULL;
                        }
                    }
                }
            }
        }
        if (s->channel_up && !s->init_sent) {
            /* 1. BC_SET_NOTIFY_REQ */
            uint32_t nreq[7] = { PMIC_OWNER_BATTMGR, PMIC_TYPE_REQ_RESP, BC_SET_NOTIFY_REQ, 0U, 0U, 1U, 100U };
            BOOLEAN ok0 = pmic_send_retry(s, nreq, 7U);
            a_sleep_ms(30);
            /* 2. OPLUS gauge init (op=0x31, prop=38) */
            uint32_t greq[6] = { PMIC_OWNER_BATTMGR, PMIC_TYPE_REQ_RESP, BC_BATTERY_SET, 0U, 38U, 0U };
            BOOLEAN ok1 = pmic_send_retry(s, greq, 6U);
            a_sleep_ms(30);
            /* 3. OPLUS OTG / DRP Enable (prop 17=1, prop 18=1, prop 22=0 DRP) */
            BOOLEAN ok2 = pmic_usb_set_retry(s, USB_PROP_OTG_AP_EN, 1U);
            a_sleep_ms(20);
            BOOLEAN ok3 = pmic_usb_set_retry(s, USB_PROP_OTG_SWITCH, 1U);
            a_sleep_ms(20);
            BOOLEAN ok4 = pmic_usb_set_retry(s, USB_PROP_TYPEC_MODE, 0U /* DRP */);
            if (ok0 && ok2 && ok3 && ok4) {
                s->init_sent = TRUE;
                a_log_kv("[OTG] OPLUS OTG init OK", (uint32_t)(ok0 | (ok1<<1) | (ok2<<2) | (ok3<<3) | (ok4<<4)), 0, 0);
                next_poll = now + 200ULL;
                next_drp_refresh = now + 55000ULL;
            }
        }

        if (s->channel_up && s->init_sent) {
            fc_drain_set_queue(s, now);
            /* Fast critical poll window (~420 ms per 14-prop sweep) during attach/HV transitions;
             * steady state remains on the existing 26-prop ~1.78 s sweep for backward compatibility. */
            if (s->fc_enabled && now < s->fc_fast_until_ms && now >= s->fc_next_fast_ms) {
                static const struct { uint32_t op, prop; } kFcFastPolls[] = {
                    { BC_USB_GET, USB_PROP_ONLINE },
                    { BC_USB_GET, USB_PROP_VOLT_NOW },
                    { BC_USB_GET, USB_PROP_CURR_NOW },
                    { BC_USB_GET, USB_PROP_CURR_MAX },
                    { BC_USB_GET, USB_PROP_INPUT_LIMIT },
                    { BC_USB_GET, USB_PROP_ADAP_TYPE },
                    { BC_USB_GET, USB_PROP_ADAPTER_SUBTYPE },
                    { BC_USB_GET, USB_PROP_VBUS_COLLAPSE },
                    { BC_USB_GET, USB_PROP_TYPEC_MODE },
                    { BC_BATTERY_GET, BATT_PROP_VOLT_NOW },
                    { BC_BATTERY_GET, BATT_PROP_CURR_NOW },
                    { BC_BATTERY_GET, BATT_PROP_TEMP },
                    { BC_BATTERY_GET, BATT_PROP_STATUS },
                    { BC_BATTERY_GET, BATT_PROP_CHARGER_EN },
                };
                const uint32_t fc_poll_count = (uint32_t)(sizeof(kFcFastPolls) / sizeof(kFcFastPolls[0]));
                if (s->fc_fast_idx == 0U) fc_evaluate(s, now);
                pmic_get(s, kFcFastPolls[s->fc_fast_idx].op, kFcFastPolls[s->fc_fast_idx].prop);
                s->fc_fast_idx = (s->fc_fast_idx + 1U) % fc_poll_count;
                s->fc_next_fast_ms = now + 30ULL;
            }
            if (s->need_ori_poll) {
                s->need_ori_poll = FALSE;
                pmic_get(s, BC_USB_GET, USB_PROP_CC_ORI);
            }
            /* Apply OTG 5V VBUS boost IMMEDIATELY on notify or poll state change */
            BOOLEAN need_boost = s->otg_online ||
                (s->usb_online <= 0 && s->cid_status > 0 && s->typec_mode > 0);
            int want = need_boost ? 1 : 0;
            if (s->vbus_boost_sent != want) {
                if (pmic_usb_set_retry(s, USB_PROP_OTG_VBUS_EN, (uint32_t)want)) {
                    s->vbus_boost_sent = want;
                    a_log_kv("[OTG] Set PM8550B 5V boost", (uint32_t)want, (uint32_t)s->cc_ori, (uint32_t)s->cid_status);
                    if (want) {
                        pmic_get(s, BC_USB_GET, USB_PROP_CC_ORI);
                        s->need_usb_wake = TRUE;
                    }
                }
            }
            if (s->need_usb_wake) {
                s->need_usb_wake = FALSE;
                s->last_sent_ori = s->cc_ori;
                ULONG ori_arg = (s->cc_ori > 0) ? (ULONG)s->cc_ori : 0U;
                if (s->usb_cb) ExNotifyCallback(s->usb_cb, (PVOID)(ULONG_PTR)ori_arg, NULL);
            }
            /* v2.3.3.0: 音频活动期间跳过两次阻塞式 pmic_send_retry（最长 2×250ms），
             * 保留 rearm_drp=TRUE，待音频空闲后的下一轮循环立即补做，不丢事件。 */
            BOOLEAN audBusy = (__atomic_load_n(&s->aud_active, __ATOMIC_ACQUIRE) != 0U);
            /* Gate DRP re-send on usb_online == 0 so sink charging is never disrupted. */
            if (!audBusy && s->usb_online <= 0 && !s->otg_online &&
                (s->rearm_drp || now >= next_drp_refresh)) {
                s->rearm_drp = FALSE;
                (void)pmic_usb_set_retry(s, USB_PROP_OTG_SWITCH, 1U);
                (void)pmic_usb_set_retry(s, USB_PROP_TYPEC_MODE, 0U);
                next_drp_refresh = now + 55000ULL;
            }
            if (now >= next_poll) {
                static const struct { uint32_t op, prop; } kPolls[] = {
                    { BC_BATTERY_GET, BATT_PROP_STATUS },
                    { BC_BATTERY_GET, BATT_PROP_PRESENT },
                    { BC_BATTERY_GET, BATT_PROP_CAPACITY },
                    { BC_BATTERY_GET, BATT_PROP_VOLT_NOW },
                    { BC_BATTERY_GET, BATT_PROP_CURR_NOW },
                    { BC_BATTERY_GET, BATT_PROP_TEMP },
                    { BC_BATTERY_GET, BATT_PROP_CHARGE_TYPE },
                    { BC_BATTERY_GET, BATT_PROP_CHARGE_COUNTER },
                    { BC_BATTERY_GET, BATT_PROP_DESIGN_CAP },
                    { BC_BATTERY_GET, BATT_PROP_FULL_CAP },
                    { BC_BATTERY_GET, BATT_PROP_HEALTH },
                    { BC_BATTERY_GET, BATT_PROP_VOLT_MAX },
                    { BC_BATTERY_GET, BATT_PROP_CHARGER_EN },
                    { BC_USB_GET, USB_PROP_ONLINE },
                    { BC_USB_GET, USB_PROP_VOLT_NOW },
                    { BC_USB_GET, USB_PROP_VOLT_MAX },
                    { BC_USB_GET, USB_PROP_CURR_NOW },
                    { BC_USB_GET, USB_PROP_CURR_MAX },
                    { BC_USB_GET, USB_PROP_INPUT_LIMIT },
                    { BC_USB_GET, USB_PROP_TYPE },
                    { BC_USB_GET, USB_PROP_ADAP_TYPE },
                    { BC_USB_GET, USB_PROP_ADAPTER_SUBTYPE },
                    { BC_USB_GET, USB_PROP_VBUS_COLLAPSE },
                    { BC_USB_GET, USB_PROP_CC_ORI },
                    { BC_USB_GET, USB_PROP_CID_STATUS },
                    { BC_USB_GET, USB_PROP_TYPEC_MODE },
                };
                const uint32_t poll_count = (uint32_t)(sizeof(kPolls) / sizeof(kPolls[0]));
                pmic_get(s, kPolls[poll_idx].op, kPolls[poll_idx].prop);
                poll_idx = (poll_idx + 1U) % poll_count;
                if (poll_idx == 0U) {
                    publish_battery(s);
                    fc_evaluate(s, now);
                    next_poll = now + 1000ULL;
                } else {
                    next_poll = now + 30ULL;
                }
            }
        }

        if (s->fc_log_flags != 0U && s->channel_up) {
            uint32_t fl = s->fc_log_flags;
            s->fc_log_flags = 0U;
            if (fl & FC_LOG_SET_RC) {
                a_log_kv("[FC] SET rc!=0 op||prop/rc",
                         ((uint64_t)s->fc_set_log_op << 32) | (uint64_t)s->fc_set_log_prop,
                         (uint32_t)s->fc_set_log_rc, 0);
            }
            if (fl & FC_LOG_COLLAPSE) {
                a_log_kv("[FC] VBUS_COLLAPSE ceiling/applied mA",
                         (uint32_t)(s->fc_collapse_ceiling_ua / 1000),
                         (uint32_t)(s->fc_applied_icl_ua / 1000), 0);
            }
            if (fl & FC_LOG_HV_UP) {
                a_log_kv("[FC] HV up stage/pdMv/qcMv", (uint32_t)s->fc_hv_stage,
                         (uint32_t)s->fc_pd_req_mv, (uint32_t)s->fc_qc_req_mv);
            }
            if (fl & FC_LOG_HV_DOWN) {
                a_log_kv("[FC] HV down stage/pdMv/qcMv", (uint32_t)s->fc_hv_stage,
                         (uint32_t)s->fc_pd_req_mv, (uint32_t)s->fc_qc_req_mv);
            }
            if (fl & FC_LOG_THERMAL) {
                a_log_kv("[FC] thermal suspended/temp_x100",
                         (uint32_t)s->fc_thermal_suspended, (uint32_t)s->temp_x100, 0);
            }
            if (fl & FC_LOG_SC8547) {
                char rbuf[192];
                (void)CaihongSc8547Report(rbuf, sizeof(rbuf));
                a_log("[FC] ");
                a_log(rbuf);
                a_log("\r\n");
            }
            if (fl & FC_LOG_VBAT_FAULT) {
                a_log_kv("[FC] VBAT>=4500mV fault latch hv_off",
                         (uint32_t)s->volt_uv, (uint32_t)s->fc_hv_latched_off, 0);
            }
            if (fl & FC_LOG_2S_GUARD) {
                a_log_kv("[FC] VBAT>=5000mV 2S guard abort HV", (uint32_t)s->volt_uv, 0, 0);
            }
            if (fl & FC_LOG_BOOST27) {
                char bbuf[144];
                size_t bp = 0;
                a_str(bbuf, sizeof(bbuf), &bp, "[FC] PD-9V boost TargetIclMa=");
                a_u32(bbuf, sizeof(bbuf), &bp, (uint32_t)(s->fc_target_icl_ua / 1000));
                a_str(bbuf, sizeof(bbuf), &bp, " AppliedIclMa=");
                a_u32(bbuf, sizeof(bbuf), &bp, (uint32_t)(s->fc_applied_icl_ua / 1000));
                a_str(bbuf, sizeof(bbuf), &bp, " TargetFccMa=");
                a_u32(bbuf, sizeof(bbuf), &bp, (uint32_t)(s->fc_target_fcc_ua / 1000));
                a_str(bbuf, sizeof(bbuf), &bp, " TempDeciC=");
                a_u32(bbuf, sizeof(bbuf), &bp, (uint32_t)(s->temp_x100 / 10));
                a_str(bbuf, sizeof(bbuf), &bp, "\r\n");
                a_log_raw(bbuf, bp);
            }
            if (fl & FC_LOG_CHARGE_LIMIT) {
                a_log_kv("[CL] ChargeLimitActive/en-pct/once",
                         (uint32_t)s->fc_charge_limit_active,
                         ((uint32_t)(s->cl_enable ? 1U : 0U) << 16) | ((uint32_t)s->cl_percent & 0xFFFFU),
                         (uint32_t)s->cl_bypass_once);
            }
        }

        {
            BOOLEAN fast_aud = (__atomic_load_n(&s->aud_active, __ATOMIC_ACQUIRE) != 0U) ||
                               (__atomic_load_n(&s->qrtr_active, __ATOMIC_ACQUIRE) != 0U) ||
                               (__atomic_load_n(&s->frpc_active, __ATOMIC_ACQUIRE) != 0U) ||
                               (s->aud_tx_count > 0U) || (s->qrtr_tx_count > 0U) || (s->frpc_tx_count > 0U);
            LARGE_INTEGER to;
            to.QuadPart = -10000LL * (fast_aud ? 2LL : (s->channel_up ? 20LL : 50LL));
            (void)KeWaitForSingleObject(&s->tx_wake_ev, 0, 0, FALSE, &to);
        }
    }

cleanup:
    if (s->qrtr_ctl_reg) ExUnregisterCallback(s->qrtr_ctl_reg);
    if (s->qrtr_ctl_cb)  ObfDereferenceObject(s->qrtr_ctl_cb);
    if (s->qrtr_rx_cb)   ObfDereferenceObject(s->qrtr_rx_cb);
    if (s->frpc_ctl_reg) ExUnregisterCallback(s->frpc_ctl_reg);
    if (s->frpc_ctl_cb)  ObfDereferenceObject(s->frpc_ctl_cb);
    if (s->frpc_rx_cb)   ObfDereferenceObject(s->frpc_rx_cb);
    if (s->aud_ctl_reg) ExUnregisterCallback(s->aud_ctl_reg);
    if (s->aud_ctl_cb)  ObfDereferenceObject(s->aud_ctl_cb);
    if (s->aud_rx_cb)   ObfDereferenceObject(s->aud_rx_cb);
    if (s->usb_cb)      ObfDereferenceObject(s->usb_cb);
    if (s->dp_alt_req_reg) ExUnregisterCallback(s->dp_alt_req_reg);
    if (s->dp_alt_req_cb)  ObfDereferenceObject(s->dp_alt_req_cb);
    if (s->dp_alt_cb)      ObfDereferenceObject(s->dp_alt_cb);
    if (s->batt_cb) ObfDereferenceObject(s->batt_cb);
    if (s->ipcc)    MmUnmapIoSpace((PVOID)s->ipcc, 0x1000U);
    if (mutex)      MmUnmapIoSpace((PVOID)mutex, 0x1000U);
    if (smem_va)    MmUnmapIoSpace((PVOID)smem_va, SZ_SMEM);
    CaihongSc8547Cleanup();
    ExFreePoolWithTag(s, TAG_ADSP);
    PsTerminateSystemThread(0);
}

VOID CaihongAdspOtgStart(volatile LONG *stopping) {
    if (g_AdspHost.thread_obj) return;
    g_AdspHost.stopping = stopping;
    HANDLE h = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&h, 0x001F03FFU, NULL, NULL, NULL, AdspOtgWorker, (PVOID)stopping)) && h) {
        (void)ObReferenceObjectByHandle(h, 0x001F03FFU, NULL, 0, &g_AdspHost.thread_obj, NULL);
        ZwClose(h);
    }
}

VOID CaihongAdspOtgStop(VOID) {
    if (g_AdspHost.thread_obj) {
        KeWaitForSingleObject(g_AdspHost.thread_obj, 0, 0, FALSE, NULL);
        ObfDereferenceObject(g_AdspHost.thread_obj);
        g_AdspHost.thread_obj = NULL;
    }
}
