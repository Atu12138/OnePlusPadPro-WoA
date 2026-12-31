/*
 * CaihongBacklight.c - OPD2404 (OnePlus Pad Pro, SM8650) Dual-KTZ8866 Hardware
 * Backlight & Display Sleep/Wake Controller (compiled into QcomPower.sys).
 *
 * Verified OPD2404 hardware (from PadBacklight.cpp + PadBacklightMap.inc):
 *   - Master KTZ8866    @ I2C 0x11 on QUP1 SE6 (0x00A98000, GPIO 56/57)
 *   - Secondary KTZ8866 @ I2C 0x11 on QUP1 SE2 (0x00A88000, GPIO 40/41)
 *   - GCC votes: 0x00152008 bits (1<<28)|(1<<24), common 0xF<<18
 *   - Branch CBCRs: 0x0011862C (SE6), 0x00118274 (SE2)
 *   - Stock OPD2404 KTZ8866 regs: 0x02=0xD3, 0x11=0x37, 0x14=0x44, 0x15=0xF8
 *   - 11-bit brightness: 0x04[2:0] (LSB), 0x05[7:0] (MSB), 0x08 (0x4F=ON, 0x00=OFF)
 */
#include <stdint.h>
#include <stddef.h>
#include "CaihongBacklightIpc.h"
#include "CaihongBacklightMap.h"
#include "CaihongBacklightCurve.h"

typedef int32_t  NTSTATUS;
typedef uint8_t  BOOLEAN, UCHAR, KIRQL;
typedef uint16_t USHORT, WCHAR;
typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef uint64_t ULONGLONG, ULONG_PTR, SIZE_T, KSPIN_LOCK;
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
typedef struct __attribute__((aligned(8))) { uint64_t Opaque[4]; } KEVENT, *PKEVENT;
typedef struct _CALLBACK_OBJECT *PCALLBACK_OBJECT;
typedef struct _BL_GUID { uint32_t Data1; uint16_t Data2; uint16_t Data3; uint8_t Data4[8]; } BL_GUID;
typedef NTSTATUS (*PBL_POWER_CB)(const BL_GUID *, PVOID, ULONG, PVOID);

#define FALSE 0
#define TRUE  1
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define OBJ_PERMANENT        0x00000010U
#define OBJ_CASE_INSENSITIVE 0x00000040U
#define OBJ_KERNEL_HANDLE    0x00000200U
#define MmNonCached          0

__declspec(dllimport) PVOID MmMapIoSpace(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG CacheType);
__declspec(dllimport) VOID  MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) PVOID ExAllocatePool2(ULONGLONG Flags, SIZE_T NumberOfBytes, ULONG Tag);
__declspec(dllimport) VOID  ExFreePoolWithTag(PVOID P, ULONG Tag);
__declspec(dllimport) NTSTATUS KeDelayExecutionThread(char WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Interval);
__declspec(dllimport) VOID  KeStallExecutionProcessor(ULONG MicroSeconds);
__declspec(dllimport) VOID  RtlInitUnicodeString(PUNICODE_STRING DestinationString, PCWSTR SourceString);
__declspec(dllimport) NTSTATUS ZwCreateFile(HANDLE *FileHandle, ULONG DesiredAccess, POBJECT_ATTRIBUTES ObjectAttributes, PIO_STATUS_BLOCK IoStatusBlock, PLARGE_INTEGER AllocationSize, ULONG FileAttributes, ULONG ShareAccess, ULONG CreateDisposition, ULONG CreateOptions, PVOID EaBuffer, ULONG EaLength);
__declspec(dllimport) NTSTATUS ZwWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PIO_STATUS_BLOCK IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, ULONG *Key);
__declspec(dllimport) NTSTATUS ZwClose(HANDLE Handle);
__declspec(dllimport) VOID  KeInitializeSpinLock(KSPIN_LOCK *SpinLock);
__declspec(dllimport) KIRQL KeAcquireSpinLockRaiseToDpc(KSPIN_LOCK *SpinLock);
__declspec(dllimport) VOID  KeReleaseSpinLock(KSPIN_LOCK *SpinLock, KIRQL NewIrql);
__declspec(dllimport) VOID  KeInitializeEvent(PKEVENT Event, ULONG Type, BOOLEAN State);
__declspec(dllimport) LONG  KeSetEvent(PKEVENT Event, LONG Increment, BOOLEAN Wait);
__declspec(dllimport) NTSTATUS ExCreateCallback(PCALLBACK_OBJECT *CallbackObject, POBJECT_ATTRIBUTES ObjectAttributes, BOOLEAN Create, BOOLEAN AllowMultipleCallbacks);
__declspec(dllimport) PVOID ExRegisterCallback(PCALLBACK_OBJECT CallbackObject, VOID (*CallbackFunction)(PVOID, PVOID, PVOID), PVOID CallbackContext);
__declspec(dllimport) VOID  ExUnregisterCallback(PVOID CallbackRegistration);
__declspec(dllimport) VOID  ObfDereferenceObject(PVOID Object);
__declspec(dllimport) NTSTATUS PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId, VOID (*StartRoutine)(PVOID), PVOID StartContext);
__declspec(dllimport) NTSTATUS PsTerminateSystemThread(NTSTATUS ExitStatus);
__declspec(dllimport) NTSTATUS ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess, PVOID ObjectType, char AccessMode, PVOID *Object, PVOID HandleInfo);
__declspec(dllimport) NTSTATUS KeWaitForSingleObject(PVOID Object, ULONG WaitReason, char WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout);
__declspec(dllimport) NTSTATUS PoRegisterPowerSettingCallback(PVOID DeviceObject, const BL_GUID *SettingGuid, PBL_POWER_CB Callback, PVOID Context, PVOID *Handle);
__declspec(dllimport) NTSTATUS PoUnregisterPowerSettingCallback(PVOID Handle);

#define PA_GCC_VOTE       0x00152000ULL
#define PA_GCC_WRAP       0x00123000ULL
#define PA_GCC_BR         0x00118000ULL
#define PA_QUP1_SE6       0x00A98000ULL /* Master KTZ8866 */
#define PA_QUP1_SE2       0x00A88000ULL /* Secondary KTZ8866 */
#define PA_TLMM_SE6_PINS  0x0F138000ULL /* GPIO 56/57 */
#define PA_TLMM_SE2_PINS  0x0F128000ULL /* GPIO 40/41 */

#define KTZ_I2C_ADDR      0x11U
#define KTZ_EN_DEFAULT    0x4FU
#define TAG_BL            0x4C424843U /* 'CHBL' */

static const WCHAR g_BlLogPath[] = L"\\??\\C:\\Users\\Public\\caihong_backlight.log";

/* GUID_CONSOLE_DISPLAY_STATE = {6fe69556-704a-47a0-8f24-c28d936fda47} */
static const BL_GUID g_GuidConsoleDisplayState = {
    0x6FE69556U, 0x704AU, 0x47A0U, { 0x8FU, 0x24U, 0xC2U, 0x8DU, 0x93U, 0x6FU, 0xDAU, 0x47U }
};

/* 16 CIE 1931 L* perceptually uniform steps across logical bl_lvl (2..1798) */
#define kBlSteps kCaihongBlSteps

static const uint32_t kSavedRegs[11] = {
    0x258U, 0x260U, 0x264U, 0x284U, 0x288U, 0x254U, 0x80CU, 0x26CU, 0x270U, 0x614U, 0xE1CU
};

typedef struct _BL_CTX {
    volatile uint8_t *gccVote;
    volatile uint8_t *gccWrap;
    volatile uint8_t *gccBr;
    volatile uint8_t *se[2];
    volatile uint8_t *pins[2];

    KSPIN_LOCK        lock;
    KEVENT            wakeEv;
    PVOID             threadObj;
    PCALLBACK_OBJECT  cbObj;
    PVOID             cbReg;
    PVOID             dispHandle;
    volatile LONG     stopping;

    BOOLEAN           hwOk;
    BOOLEAN           icConfigured;
    BOOLEAN           restoreNeeded;
    BOOLEAN           panelOff;
    BOOLEAN           dimmed;
    uint8_t           enReg;
    uint32_t          awakeLevel;     /* 1..2047 logical level */
    uint32_t          currentLevel;   /* 0..2047 currently applied */

    /* Pending commands from callback/power/IOCTL */
    BOOLEAN           hasPendingLevel;
    uint32_t          pendingLevel;
    BOOLEAN           hasPendingPower;
    uint32_t          pendingPower;   /* 0=off, 1=on, 2=dim */
    int32_t           pendingSteps;
    uint32_t          setsCount;
    uint32_t          sleepsCount;
    uint32_t          wakesCount;
} BL_CTX;

static BL_CTX *g_Bl = NULL;

static inline uint32_t bl_rd32(volatile uint8_t *b, uint32_t o) {
    __asm__ volatile("dmb sy" ::: "memory");
    uint32_t v = *(const volatile uint32_t *)(b + o);
    __asm__ volatile("dmb sy" ::: "memory");
    return v;
}
static inline void bl_wr32(volatile uint8_t *b, uint32_t o, uint32_t v) {
    __asm__ volatile("dmb sy" ::: "memory");
    *(volatile uint32_t *)(b + o) = v;
    __asm__ volatile("dmb sy" ::: "memory");
}
static void bl_sleep_ms(uint32_t ms) {
    LARGE_INTEGER iv;
    iv.QuadPart = -10000LL * (LONGLONG)ms;
    (void)KeDelayExecutionThread(0, FALSE, &iv);
}
static void bl_zero(void *p, size_t n) {
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0; i < n; i++) b[i] = 0;
}
static volatile uint8_t *bl_map(uint64_t pa, size_t sz) {
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)pa;
    return (volatile uint8_t *)MmMapIoSpace(p, sz, MmNonCached);
}

static void bl_log_raw(const char *s, size_t len) {
    UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK isb; HANDLE h = NULL;
    RtlInitUnicodeString(&u, g_BlLogPath);
    bl_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa); oa.ObjectName = &u; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE;
    if (NT_SUCCESS(ZwCreateFile(&h, 0x00100004U, &oa, &isb, NULL, 0x80U, 3U, 3U, 0x20U, NULL, 0)) && h) {
        (void)ZwWriteFile(h, NULL, NULL, NULL, &isb, (PVOID)s, (ULONG)len, NULL, NULL);
        ZwClose(h);
    }
}
static void bl_str(char *dst, size_t cap, size_t *p, const char *s) {
    while (*s && *p + 1 < cap) dst[(*p)++] = *s++;
}
static void bl_hex(char *dst, size_t cap, size_t *p, uint32_t v) {
    static const char hx[] = "0123456789abcdef";
    char t[8]; int k = 0;
    if (!v) t[k++] = '0';
    else while (v && k < 8) { t[k++] = hx[v & 0xFU]; v >>= 4; }
    while (k-- > 0 && *p + 1 < cap) dst[(*p)++] = t[k];
}
static void bl_log_kv(const char *tag, uint32_t a, uint32_t b, uint32_t c) {
    char buf[160]; size_t p = 0;
    bl_str(buf, sizeof(buf), &p, tag);
    bl_str(buf, sizeof(buf), &p, " a=0x"); bl_hex(buf, sizeof(buf), &p, a);
    bl_str(buf, sizeof(buf), &p, " b=0x"); bl_hex(buf, sizeof(buf), &p, b);
    bl_str(buf, sizeof(buf), &p, " c=0x"); bl_hex(buf, sizeof(buf), &p, c);
    bl_str(buf, sizeof(buf), &p, "\r\n");
    bl_log_raw(buf, p);
}

static uint32_t bl_level_to_pct(uint32_t lvl) {
    return caihong_bl_level_to_pct(lvl);
}
static uint32_t bl_pct_to_level(uint32_t pct) {
    return caihong_bl_pct_to_level(pct);
}
static uint32_t bl_hw_to_logical(uint32_t hwReg) {
    if (hwReg == 0U) return 0U;
    if (hwReg >= kKtz8866BacklightMap[2047]) return 2047U;
    uint32_t lo = 1U, hi = 2047U;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2U;
        if (kKtz8866BacklightMap[mid] < hwReg) lo = mid + 1U;
        else hi = mid;
    }
    if (lo > 1U && (kKtz8866BacklightMap[lo] - hwReg) > (hwReg - kKtz8866BacklightMap[lo - 1U]))
        return lo - 1U;
    return lo;
}

/* ---- GENI I2C polling helpers (matches CaihongAudHw.c & PadBacklight.cpp) ---- */
static void bl_geni_abort(volatile uint8_t *se) {
    bl_wr32(se, 0x604U, 4U);
    for (int i = 0; i < 200; i++) {
        uint32_t st = bl_rd32(se, 0x610U);
        if (st & (1U << 4)) { bl_wr32(se, 0x618U, st); return; }
        KeStallExecutionProcessor(10);
    }
    bl_wr32(se, 0x604U, 2U);
    for (int i = 0; i < 200; i++) {
        uint32_t st = bl_rd32(se, 0x610U);
        if (st & (1U << 5)) { bl_wr32(se, 0x618U, st); return; }
        KeStallExecutionProcessor(10);
    }
}

static BOOLEAN bl_i2c_tx(volatile uint8_t *se, const uint8_t *buf, uint32_t len, uint32_t flags) {
    if (bl_rd32(se, 0x40U) & 0x1001U) return FALSE;
    bl_wr32(se, 0x618U, 0xFFFFFFFFU);
    bl_wr32(se, 0x26CU, len);
    bl_wr32(se, 0x600U, (1U << 27) | ((uint32_t)KTZ_I2C_ADDR << 9) | flags);
    uint32_t w = 0;
    for (uint32_t b = 0; b < len && b < 4U; b++) w |= ((uint32_t)buf[b]) << (8U * b);
    bl_wr32(se, 0x700U, w);
    for (int t = 0; t < 1500; t++) {
        uint32_t st = bl_rd32(se, 0x610U);
        if (st & ((1U << 1) | (1U << 2) | (1U << 3) | (0x3FU << 9))) {
            bl_wr32(se, 0x618U, st);
            bl_geni_abort(se);
            return FALSE;
        }
        if (st & 1U) { bl_wr32(se, 0x618U, st); return TRUE; }
        KeStallExecutionProcessor(10);
    }
    bl_geni_abort(se);
    return FALSE;
}

static BOOLEAN bl_i2c_rx1(volatile uint8_t *se, uint8_t *out) {
    bl_wr32(se, 0x618U, 0xFFFFFFFFU);
    bl_wr32(se, 0x270U, 1U);
    bl_wr32(se, 0x600U, (2U << 27) | ((uint32_t)KTZ_I2C_ADDR << 9));
    for (int t = 0; t < 1500; t++) {
        uint32_t st = bl_rd32(se, 0x610U);
        if (st & ((1U << 1) | (1U << 2) | (1U << 3) | (0x3FU << 9))) {
            bl_wr32(se, 0x618U, st);
            bl_geni_abort(se);
            return FALSE;
        }
        if (st & ((1U << 26) | (1U << 27) | 1U)) {
            if (bl_rd32(se, 0x804U) & 0x01FFFFFFU) {
                *out = (uint8_t)(bl_rd32(se, 0x780U) & 0xFFU);
            }
            if (st & 1U) { bl_wr32(se, 0x618U, st); return TRUE; }
            bl_wr32(se, 0x618U, st & ~1U);
        }
        KeStallExecutionProcessor(10);
    }
    bl_geni_abort(se);
    return FALSE;
}

static BOOLEAN bl_ktz_wr(volatile uint8_t *se, uint8_t reg, uint8_t val) {
    uint8_t b[2] = { reg, val };
    return bl_i2c_tx(se, b, 2U, 0U);
}

static BOOLEAN bl_ktz_rd(volatile uint8_t *se, uint8_t reg, uint8_t *out) {
    if (!bl_i2c_tx(se, &reg, 1U, (1U << 2) /* STOP_STRETCH */)) return FALSE;
    return bl_i2c_rx1(se, out);
}

typedef struct {
    uint32_t saved[2][11];
    uint32_t addedVotes;
    BOOLEAN  active;
} BL_BUS_GUARD;

static BOOLEAN bl_bus_acquire(BL_CTX *bl, BL_BUS_GUARD *g) {
    bl_zero(g, sizeof(*g));
    const uint32_t common = 0xFU << 18;
    const uint32_t serial = (1U << 28) | (1U << 24);
    uint32_t before = bl_rd32(bl->gccVote, 8U);
    if (before == 0xFFFFFFFFU || (before & common) != common) return FALSE;

    const uint32_t wrapOff[4] = { 0x154U, 0x144U, 0x13CU, 0x140U };
    for (int i = 0; i < 4; i++) {
        uint32_t v = bl_rd32(bl->gccWrap, wrapOff[i]);
        if (v == 0xFFFFFFFFU || ((v >> 31) && !(i >= 2 && (v & 2U)))) return FALSE;
    }

    g->addedVotes = serial & ~before;
    if (g->addedVotes) bl_wr32(bl->gccVote, 8U, before | g->addedVotes);

    BOOLEAN clkOk = FALSE;
    for (int t = 0; t < 25; t++) {
        uint32_t b0 = bl_rd32(bl->gccBr, 0x62CU);
        uint32_t b1 = bl_rd32(bl->gccBr, 0x274U);
        if (!(b0 >> 31) && !(b1 >> 31)) { clkOk = TRUE; break; }
        KeStallExecutionProcessor(40);
    }
    if (!clkOk) {
        if (g->addedVotes) bl_wr32(bl->gccVote, 8U, bl_rd32(bl->gccVote, 8U) & ~g->addedVotes);
        return FALSE;
    }

    for (int b = 0; b < 2; b++) {
        volatile uint8_t *se = bl->se[b];
        uint32_t fw = bl_rd32(se, 0x68U);
        uint32_t ifd = bl_rd32(se, 0x64U);
        uint32_t clk = bl_rd32(se, 0x48U);
        uint32_t scl = bl_rd32(se, 0x278U);
        uint32_t st  = bl_rd32(se, 0x40U);
        if (((fw >> 8) & 0xFFU) != 3U || ifd != 0U || !(clk & 1U) || scl == 0U || (st & 0x1001U)) {
            if (g->addedVotes) bl_wr32(bl->gccVote, 8U, bl_rd32(bl->gccVote, 8U) & ~g->addedVotes);
            return FALSE;
        }
        /* Ensure TLMM pins are I2C func 1 */
        for (int p = 0; p < 2; p++) {
            uint32_t cfg = bl_rd32(bl->pins[b], (uint32_t)p * 0x1000U);
            if (((cfg >> 2) & 0xFU) != 1U) {
                bl_wr32(bl->pins[b], (uint32_t)p * 0x1000U, (1U << 2) | 3U);
            }
        }
        for (int r = 0; r < 11; r++) g->saved[b][r] = bl_rd32(se, kSavedRegs[r]);
        bl_wr32(se, 0xE1CU, g->saved[b][10] & ~(1U << 2));
        bl_wr32(se, 0x258U, 0U);
        bl_wr32(se, 0x260U, 0x0007F8FEU);
        bl_wr32(se, 0x264U, 0x000FFEFEU);
        bl_wr32(se, 0x284U, 0x0007F8FEU);
        bl_wr32(se, 0x288U, 0x000FFEFEU);
        bl_wr32(se, 0x254U, 0U);
        bl_wr32(se, 0x80CU, 1U);
        bl_wr32(se, 0x614U, 0U);
        bl_wr32(se, 0x618U, 0xFFFFFFFFU);
    }
    g->active = TRUE;
    return TRUE;
}

static void bl_bus_release(BL_CTX *bl, BL_BUS_GUARD *g) {
    if (!g->active) return;
    for (int b = 0; b < 2; b++) {
        for (int r = 0; r < 11; r++) bl_wr32(bl->se[b], kSavedRegs[r], g->saved[b][r]);
    }
    if (g->addedVotes) {
        bl_wr32(bl->gccVote, 8U, bl_rd32(bl->gccVote, 8U) & ~g->addedVotes);
    }
    g->active = FALSE;
}

static BOOLEAN bl_ensure_ktz_cfg(BL_CTX *bl, BOOLEAN force) {
    if (bl->icConfigured && !force) return TRUE;
    static const struct { uint8_t reg, val; } kInit[4] = {
        { 0x02U, 0xD3U }, { 0x11U, 0x37U }, { 0x14U, 0x44U }, { 0x15U, 0xF8U }
    };
    BOOLEAN ok = TRUE;
    for (int i = 0; i < 4; i++) {
        for (int b = 0; b < 2; b++) {
            if (!bl_ktz_wr(bl->se[b], kInit[i].reg, kInit[i].val)) ok = FALSE;
        }
    }
    if (ok) bl->icConfigured = TRUE;
    return ok;
}

static BOOLEAN bl_hw_program(BL_CTX *bl, uint32_t logicalLvl, BOOLEAN waking, BOOLEAN writeEnable) {
    if (logicalLvl > 2047U) logicalLvl = 2047U;
    uint32_t hwReg = kKtz8866BacklightMap[logicalLvl];
    uint8_t lo = (uint8_t)(hwReg & 7U);
    uint8_t hi = (uint8_t)((hwReg >> 3) & 0xFFU);
    uint8_t en = logicalLvl ? bl->enReg : 0U;

    BL_BUS_GUARD g;
    if (!bl_bus_acquire(bl, &g)) return FALSE;

    if (logicalLvl > 0U) (void)bl_ensure_ktz_cfg(bl, waking);
    BOOLEAN ok = TRUE;
    for (int b = 0; b < 2; b++) ok &= bl_ktz_wr(bl->se[b], 0x04U, lo);
    for (int b = 0; b < 2; b++) ok &= bl_ktz_wr(bl->se[b], 0x05U, hi);
    if (writeEnable) {
        if (waking) bl_sleep_ms(20);
        for (int b = 0; b < 2; b++) ok &= bl_ktz_wr(bl->se[b], 0x08U, en);
    }
    bl_bus_release(bl, &g);

    if (ok) {
        bl->currentLevel = logicalLvl;
        if (logicalLvl > 0U) {
            bl->restoreNeeded = FALSE;
        } else {
            bl->restoreNeeded = TRUE;
            bl->icConfigured = FALSE;
        }
    }
    return ok;
}

static BOOLEAN bl_hw_probe(BL_CTX *bl) {
    BL_BUS_GUARD g;
    if (!bl_bus_acquire(bl, &g)) return FALSE;
    uint8_t r04[2] = {0}, r05[2] = {0}, r08[2] = {0};
    BOOLEAN ok = TRUE;
    for (int b = 0; b < 2; b++) {
        ok &= bl_ktz_rd(bl->se[b], 0x04U, &r04[b]);
        ok &= bl_ktz_rd(bl->se[b], 0x05U, &r05[b]);
        ok &= bl_ktz_rd(bl->se[b], 0x08U, &r08[b]);
    }
    bl_bus_release(bl, &g);
    if (!ok) return FALSE;

    uint32_t hw0 = ((uint32_t)r05[0] << 3) | (r04[0] & 7U);
    uint32_t logLvl = bl_hw_to_logical(hw0);
    bl->enReg = (r08[0] == 0x4FU) ? 0x4FU : KTZ_EN_DEFAULT;
    bl->currentLevel = logLvl;
    bl->awakeLevel = (logLvl > 0U) ? logLvl : 960U;
    bl->hwOk = TRUE;
    bl_log_kv("[BL] KTZ8866 probe OK",
              logLvl,
              ((uint32_t)r08[0] << 16) | ((uint32_t)r05[0] << 8) | r04[0],
              ((uint32_t)r08[1] << 16) | ((uint32_t)r05[1] << 8) | r04[1]);
    return TRUE;
}

/* ---- Request Dispatcher (safe from any IRQL <= DISPATCH_LEVEL) ---- */
static void bl_apply_req(BL_CTX *bl, CAIHONG_BL_REQ *req) {
    if (!bl || !req || req->Magic != CAIHONG_BL_IPC_MAGIC) return;
    BOOLEAN wake = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&bl->lock);

    if (req->Cmd == CAIHONG_BL_CMD_GET) {
        uint32_t cur = bl->panelOff ? 0U : (bl->hasPendingLevel ? bl->pendingLevel : bl->currentLevel);
        req->Value   = (int32_t)cur;
        req->Percent = bl_level_to_pct(cur);
        req->PowerOn = bl->panelOff ? 0U : 1U;
        req->Status  = bl->hwOk ? 0 : -1;
    } else if (req->Cmd == CAIHONG_BL_CMD_SET_LEVEL) {
        uint32_t lvl = (req->Value < 0) ? 0U : ((req->Value > 2047) ? 2047U : (uint32_t)req->Value);
        bl->pendingLevel = lvl;
        bl->hasPendingLevel = TRUE;
        bl->pendingSteps = 0;
        if (lvl > 0U) bl->awakeLevel = lvl;
        req->Value   = (int32_t)lvl;
        req->Percent = bl_level_to_pct(lvl);
        req->PowerOn = (lvl > 0U && !bl->panelOff) ? 1U : 0U;
        req->Status  = 0;
        wake = TRUE;
    } else if (req->Cmd == CAIHONG_BL_CMD_SET_PCT) {
        uint32_t pct = (req->Value < 0) ? 0U : ((req->Value > 100) ? 100U : (uint32_t)req->Value);
        uint32_t lvl = bl_pct_to_level(pct);
        bl->pendingLevel = lvl;
        bl->hasPendingLevel = TRUE;
        bl->pendingSteps = 0;
        if (lvl > 0U) bl->awakeLevel = lvl;
        req->Value   = (int32_t)lvl;
        req->Percent = pct;
        req->PowerOn = (lvl > 0U && !bl->panelOff) ? 1U : 0U;
        req->Status  = 0;
        wake = TRUE;
    } else if (req->Cmd == CAIHONG_BL_CMD_STEP) {
        int32_t dir = (req->Value >= 0) ? 1 : -1;
        bl->pendingSteps += dir;
        if (bl->pendingSteps > 16) bl->pendingSteps = 16;
        if (bl->pendingSteps < -16) bl->pendingSteps = -16;
        req->Value   = (int32_t)bl->awakeLevel;
        req->Percent = bl_level_to_pct(bl->awakeLevel);
        req->PowerOn = bl->panelOff ? 0U : 1U;
        req->Status  = 0;
        wake = TRUE;
    } else if (req->Cmd == CAIHONG_BL_CMD_POWER) {
        bl->pendingPower = (uint32_t)req->Value;
        bl->hasPendingPower = TRUE;
        req->Status = 0;
        wake = TRUE;
    } else {
        req->Status = -22;
    }

    KeReleaseSpinLock(&bl->lock, irql);
    if (wake) KeSetEvent(&bl->wakeEv, 0, FALSE);
}

static VOID bl_callback_fn(PVOID ctx, PVOID arg1, PVOID arg2) {
    (void)arg2;
    bl_apply_req((BL_CTX *)ctx, (CAIHONG_BL_REQ *)arg1);
}

static NTSTATUS bl_display_power_cb(const BL_GUID *guid, PVOID val, ULONG len, PVOID ctx) {
    (void)guid;
    BL_CTX *bl = (BL_CTX *)ctx;
    if (!bl || !val || len < sizeof(ULONG)) return 0;
    ULONG st = *(const ULONG *)val; /* 0=off, 1=on, 2=dim */
    CAIHONG_BL_REQ req;
    bl_zero(&req, sizeof(req));
    req.Magic = CAIHONG_BL_IPC_MAGIC;
    req.Cmd   = CAIHONG_BL_CMD_POWER;
    req.Value = (int32_t)st;
    bl_apply_req(bl, &req);
    return 0;
}

static VOID BlWorker(PVOID param) {
    BL_CTX *bl = (BL_CTX *)param;
    if (!bl_hw_probe(bl)) {
        bl_log_kv("[BL] KTZ8866 initial probe failed", 0, 0, 0);
    }

    while (!__atomic_load_n(&bl->stopping, __ATOMIC_ACQUIRE)) {
        BOOLEAN doPower = FALSE, doLevel = FALSE;
        uint32_t pwrState = 1U, targetLvl = 0U;
        int32_t steps = 0;

        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&bl->lock);
        if (bl->hasPendingPower) {
            doPower = TRUE;
            pwrState = bl->pendingPower;
            bl->hasPendingPower = FALSE;
        }
        if (bl->hasPendingLevel) {
            doLevel = TRUE;
            targetLvl = bl->pendingLevel;
            bl->hasPendingLevel = FALSE;
        }
        if (bl->pendingSteps != 0) {
            steps = bl->pendingSteps;
            bl->pendingSteps = 0;
        }
        KeReleaseSpinLock(&bl->lock, irql);

        if (doPower) {
            if (pwrState == 0U) {
                bl->panelOff = TRUE;
                bl->dimmed = FALSE;
                if (bl_hw_program(bl, 0U, FALSE, TRUE)) {
                    bl->sleepsCount++;
                    bl_log_kv("[BL] Display OFF", bl->awakeLevel, bl->sleepsCount, 0);
                }
            } else if (pwrState == 2U) {
                if (!bl->panelOff) {
                    bl->dimmed = TRUE;
                    uint32_t dimLvl = bl->awakeLevel / 4U;
                    if (dimLvl < CAIHONG_BL_MANUAL_MIN_LEVEL) dimLvl = CAIHONG_BL_MANUAL_MIN_LEVEL;
                    if (dimLvl > bl->awakeLevel) dimLvl = bl->awakeLevel;
                    (void)bl_hw_program(bl, dimLvl, FALSE, FALSE);
                    bl_log_kv("[BL] Display DIM", dimLvl, bl->awakeLevel, 0);
                }
            } else {
                BOOLEAN wasOff = bl->panelOff || bl->restoreNeeded;
                bl->panelOff = FALSE;
                bl->dimmed = FALSE;
                uint32_t lvl = bl->awakeLevel ? bl->awakeLevel : CAIHONG_BL_DEFAULT_AWAKE_LVL;
                if (bl_hw_program(bl, lvl, wasOff, wasOff)) {
                    if (wasOff) bl->wakesCount++;
                    bl_log_kv("[BL] Display ON", lvl, bl->wakesCount, wasOff ? 1U : 0U);
                }
            }
        }

        if (steps != 0 && !bl->panelOff) {
            uint32_t cur = bl->dimmed ? bl->awakeLevel : bl->currentLevel;
            bl->dimmed = FALSE;
            int best = 0;
            uint32_t bestDiff = 0xFFFFFFFFU;
            for (int i = 0; i < 16; i++) {
                uint32_t d = (cur >= kBlSteps[i]) ? (cur - kBlSteps[i]) : (kBlSteps[i] - cur);
                if (d < bestDiff) { bestDiff = d; best = i; }
            }
            int nxt = best + steps;
            if (nxt < 0) nxt = 0;
            if (nxt > 15) nxt = 15;
            targetLvl = kBlSteps[nxt];
            bl->awakeLevel = targetLvl;
            doLevel = TRUE;
        }

        if (doLevel) {
            if (targetLvl > 0U) bl->awakeLevel = targetLvl;
            if (!bl->panelOff) {
                BOOLEAN wake = (targetLvl > 0U) && bl->restoreNeeded;
                BOOLEAN wrEn = wake || (targetLvl == 0U);
                if (bl_hw_program(bl, targetLvl, wake, wrEn)) {
                    bl->setsCount++;
                }
            }
        }

        LARGE_INTEGER to;
        to.QuadPart = -10000LL * 500LL;
        (void)KeWaitForSingleObject(&bl->wakeEv, 0, 0, FALSE, &to);
    }

    PsTerminateSystemThread(0);
}

/* ---- Public API called from QcomPower.c ---- */
VOID CaihongBacklightStart(PVOID fdo) {
    if (g_Bl) return;
    BL_CTX *bl = (BL_CTX *)ExAllocatePool2(0x40ULL, sizeof(BL_CTX), TAG_BL);
    if (!bl) return;
    bl_zero(bl, sizeof(*bl));
    KeInitializeSpinLock(&bl->lock);
    KeInitializeEvent(&bl->wakeEv, 1 /* SynchronizationEvent */, FALSE);
    bl->enReg = KTZ_EN_DEFAULT;
    bl->awakeLevel = CAIHONG_BL_DEFAULT_AWAKE_LVL;

    bl->gccVote = bl_map(PA_GCC_VOTE, 0x1000U);
    bl->gccWrap = bl_map(PA_GCC_WRAP, 0x1000U);
    bl->gccBr   = bl_map(PA_GCC_BR,   0x1000U);
    bl->se[0]   = bl_map(PA_QUP1_SE6, 0x4000U);
    bl->se[1]   = bl_map(PA_QUP1_SE2, 0x4000U);
    bl->pins[0] = bl_map(PA_TLMM_SE6_PINS, 0x2000U);
    bl->pins[1] = bl_map(PA_TLMM_SE2_PINS, 0x2000U);
    if (!bl->gccVote || !bl->gccWrap || !bl->gccBr || !bl->se[0] || !bl->se[1] || !bl->pins[0] || !bl->pins[1]) {
        bl_log_kv("[BL] MMIO map failed", 0, 0, 0);
        if (bl->pins[1]) MmUnmapIoSpace((PVOID)bl->pins[1], 0x2000U);
        if (bl->pins[0]) MmUnmapIoSpace((PVOID)bl->pins[0], 0x2000U);
        if (bl->se[1])   MmUnmapIoSpace((PVOID)bl->se[1],   0x4000U);
        if (bl->se[0])   MmUnmapIoSpace((PVOID)bl->se[0],   0x4000U);
        if (bl->gccBr)   MmUnmapIoSpace((PVOID)bl->gccBr,   0x1000U);
        if (bl->gccWrap) MmUnmapIoSpace((PVOID)bl->gccWrap, 0x1000U);
        if (bl->gccVote) MmUnmapIoSpace((PVOID)bl->gccVote, 0x1000U);
        ExFreePoolWithTag(bl, TAG_BL);
        return;
    }

    g_Bl = bl;

    UNICODE_STRING uCb; OBJECT_ATTRIBUTES oa;
    RtlInitUnicodeString(&uCb, CAIHONG_BL_CB_NAME);
    bl_zero(&oa, sizeof(oa));
    oa.Length = sizeof(oa); oa.ObjectName = &uCb; oa.Attributes = OBJ_CASE_INSENSITIVE | OBJ_PERMANENT;
    if (NT_SUCCESS(ExCreateCallback(&bl->cbObj, &oa, TRUE, TRUE)) && bl->cbObj) {
        bl->cbReg = ExRegisterCallback(bl->cbObj, bl_callback_fn, bl);
    }

    if (fdo) {
        (void)PoRegisterPowerSettingCallback(fdo, &g_GuidConsoleDisplayState, bl_display_power_cb, bl, &bl->dispHandle);
    }

    HANDLE hTh = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&hTh, 0x001F03FFU, NULL, NULL, NULL, BlWorker, bl)) && hTh) {
        (void)ObReferenceObjectByHandle(hTh, 0x001F03FFU, NULL, 0, &bl->threadObj, NULL);
        ZwClose(hTh);
    }
}

VOID CaihongBacklightStop(VOID) {
    BL_CTX *bl = g_Bl;
    if (!bl) return;
    g_Bl = NULL;
    __atomic_store_n(&bl->stopping, 1, __ATOMIC_RELEASE);
    if (bl->dispHandle) { PoUnregisterPowerSettingCallback(bl->dispHandle); bl->dispHandle = NULL; }
    if (bl->cbReg)      { ExUnregisterCallback(bl->cbReg); bl->cbReg = NULL; }
    KeSetEvent(&bl->wakeEv, 0, FALSE);
    if (bl->threadObj) {
        KeWaitForSingleObject(bl->threadObj, 0, 0, FALSE, NULL);
        ObfDereferenceObject(bl->threadObj);
        bl->threadObj = NULL;
    }
    if (bl->cbObj)   ObfDereferenceObject(bl->cbObj);
    if (bl->pins[1]) MmUnmapIoSpace((PVOID)bl->pins[1], 0x2000U);
    if (bl->pins[0]) MmUnmapIoSpace((PVOID)bl->pins[0], 0x2000U);
    if (bl->se[1])   MmUnmapIoSpace((PVOID)bl->se[1],   0x4000U);
    if (bl->se[0])   MmUnmapIoSpace((PVOID)bl->se[0],   0x4000U);
    if (bl->gccBr)   MmUnmapIoSpace((PVOID)bl->gccBr,   0x1000U);
    if (bl->gccWrap) MmUnmapIoSpace((PVOID)bl->gccWrap, 0x1000U);
    if (bl->gccVote) MmUnmapIoSpace((PVOID)bl->gccVote, 0x1000U);
    ExFreePoolWithTag(bl, TAG_BL);
}

NTSTATUS CaihongBacklightHandleIoctl(CAIHONG_BL_REQ *req) {
    BL_CTX *bl = g_Bl;
    if (!bl || !req || req->Magic != CAIHONG_BL_IPC_MAGIC) return (NTSTATUS)0xC000000DL;
    bl_apply_req(bl, req);
    return (req->Status == 0) ? 0 : (NTSTATUS)0xC0000001L;
}
