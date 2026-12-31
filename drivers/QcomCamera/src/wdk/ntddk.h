#pragma once
/*
 * Minimal freestanding WDK-compatible ntddk.h shim for cross-building QcomCamera
 * (Windows 11 ARM64 kernel driver) on macOS/Linux with Clang + lld-link.
 * ABI-critical KS/AVStream structures are mirrored from WDK 10 headers.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <win_nt_min.h>

#ifndef PASSIVE_LEVEL
#define PASSIVE_LEVEL 0U
#endif
#ifndef DISPATCH_LEVEL
#define DISPATCH_LEVEL 2U
#endif
#ifndef THREAD_ALL_ACCESS
#define THREAD_ALL_ACCESS 0x001F0003UL
#endif
#ifndef ACCESS_MASK
typedef ULONG ACCESS_MASK;
#endif
typedef char CHAR, *PCHAR;
typedef const char *PCSTR, *LPCSTR;
typedef WCHAR *PWSTR;
typedef const WCHAR *PCWSTR, *LPCWSTR;

#ifndef INT32
typedef int32_t INT32;
typedef uint32_t UINT32;
typedef int64_t INT64;
typedef uint64_t UINT64;
typedef LONGLONG *PLONGLONG;
#endif

#ifndef STATUS_NOT_FOUND
#define STATUS_NOT_FOUND       ((NTSTATUS)0xC0000225L)
#endif
#ifndef STATUS_NO_MATCH
#define STATUS_NO_MATCH        ((NTSTATUS)0xC0000279L)
#endif
#ifndef STATUS_BUFFER_OVERFLOW
#define STATUS_BUFFER_OVERFLOW ((NTSTATUS)0x80000005L)
#endif
#ifndef STATUS_MORE_PROCESSING_REQUIRED
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#endif

#ifndef PAGE_READWRITE
#define PAGE_READWRITE 0x04UL
#endif
#ifndef PAGE_NOCACHE
#define PAGE_NOCACHE   0x200UL
#endif

#ifndef UNREFERENCED_PARAMETER
#define UNREFERENCED_PARAMETER(P) ((void)(P))
#endif

struct _KINTERRUPT;
struct _KDPC;
typedef struct _KINTERRUPT KINTERRUPT, *PKINTERRUPT;

typedef enum _KINTERRUPT_MODE {
    Latched = 0,
    LevelSensitive = 1
} KINTERRUPT_MODE;

typedef struct _KMUTEX {
    DISPATCHER_HEADER Header;
    LIST_ENTRY MutantListEntry;
    PVOID OwnerThread;
    LONG Abandoned;
    UCHAR ApcDisable;
    UCHAR Reserved[3];
    ULONG Pad;
} KMUTEX, *PKMUTEX;

typedef VOID (*PKDEFERRED_ROUTINE)(struct _KDPC *Dpc, PVOID DeferredContext, PVOID SystemArgument1, PVOID SystemArgument2);

typedef struct _KDPC {
    UCHAR Type;
    UCHAR Importance;
    USHORT Number;
    LIST_ENTRY DpcListEntry;
    PVOID DeferredRoutine;
    PVOID DeferredContext;
    PVOID SystemArgument1;
    PVOID SystemArgument2;
    PVOID DpcData;
} KDPC, *PKDPC, *PRKDPC;

typedef struct _EX_RUNDOWN_REF {
    ULONG_PTR Count;
} EX_RUNDOWN_REF, *PEX_RUNDOWN_REF;

typedef BOOLEAN (*PKSERVICE_ROUTINE)(struct _KINTERRUPT *Interrupt, PVOID ServiceContext);
typedef BOOLEAN (*PKSYNCHRONIZE_ROUTINE)(PVOID SynchronizeContext);

/* ---- Interlocked intrinsics (compile to ARM64 ldxr/stxr) ---- */
static inline LONG InterlockedExchange(volatile LONG *Target, LONG Value)
{
    return __atomic_exchange_n(Target, Value, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedCompareExchange(volatile LONG *Destination, LONG Exchange, LONG Comparand)
{
    return __atomic_compare_exchange_n(Destination, &Comparand, Exchange, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
               ? Comparand : __atomic_load_n(Destination, __ATOMIC_SEQ_CST);
}
static inline PVOID InterlockedCompareExchangePointer(PVOID volatile *Destination, PVOID Exchange, PVOID Comparand)
{
    PVOID expected = Comparand;
    if (__atomic_compare_exchange_n(Destination, &expected, Exchange, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        return Comparand;
    return expected;
}

/* ---- Memory helpers ---- */
static inline VOID RtlZeroMemory(VOID *Destination, SIZE_T Length)
{
    volatile UCHAR *p = (volatile UCHAR *)Destination;
    while (Length--) *p++ = 0;
}
static inline VOID RtlCopyMemory(VOID *Destination, const VOID *Source, SIZE_T Length)
{
    UCHAR *d = (UCHAR *)Destination;
    const UCHAR *s = (const UCHAR *)Source;
    while (Length--) *d++ = *s++;
}
static inline SIZE_T RtlCompareMemory(const VOID *Source1, const VOID *Source2, SIZE_T Length)
{
    const UCHAR *a = (const UCHAR *)Source1;
    const UCHAR *b = (const UCHAR *)Source2;
    SIZE_T i = 0;
    while (i < Length && a[i] == b[i]) i++;
    return i;
}
static inline VOID KeMemoryBarrier(VOID)
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

/* ARM64 DSB helper used by cam_dcache_clean_inv in camss_stream_sm8650.h */
#ifndef _ARM64_BARRIER_SY
#define _ARM64_BARRIER_SY 0xFU
#endif
static inline VOID __dsb(unsigned int option)
{
    (void)option;
    __asm__ volatile("dsb sy" ::: "memory");
}
static inline VOID __dmb(unsigned int option)
{
    (void)option;
    __asm__ volatile("dmb sy" ::: "memory");
}
static inline VOID __isb(unsigned int option)
{
    (void)option;
    __asm__ volatile("isb" ::: "memory");
}

/* ---- kernel imports used by the camera driver ---- */
/* ARM64: KeGetCurrentIrql is exported by HAL.dll, not ntoskrnl.exe. */
DLLIMPORT KIRQL NTAPI KeGetCurrentIrql(VOID);
/* ARM64 WDK defines KeQueryInterruptTime() as an inline KUSER_SHARED_DATA read;
 * ntoskrnl.exe exports only KeQueryInterruptTimePrecise (same 100 ns units). */
DLLIMPORT ULONG64 NTAPI KeQueryInterruptTimePrecise(ULONG64 *QpcTimeStamp);
static inline ULONGLONG KeQueryInterruptTime(VOID)
{
    ULONG64 interruptTime = 0;
    return (ULONGLONG)KeQueryInterruptTimePrecise(&interruptTime);
}
DLLIMPORT NTSTATUS NTAPI KeWaitForSingleObject(PVOID Object, ULONG WaitReason, UCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout);
DLLIMPORT VOID NTAPI KeInitializeMutex(PKMUTEX Mutex, ULONG Level);
DLLIMPORT LONG NTAPI KeReleaseMutex(PKMUTEX Mutex, BOOLEAN Wait);
DLLIMPORT VOID NTAPI KeInitializeDpc(PRKDPC Dpc, PKDEFERRED_ROUTINE DeferredRoutine, PVOID DeferredContext);
DLLIMPORT BOOLEAN NTAPI KeInsertQueueDpc(PRKDPC Dpc, PVOID SystemArgument1, PVOID SystemArgument2);
DLLIMPORT VOID NTAPI KeFlushQueuedDpcs(VOID);
DLLIMPORT BOOLEAN NTAPI KeSynchronizeExecution(PKINTERRUPT Interrupt, PKSYNCHRONIZE_ROUTINE SynchronizeRoutine, PVOID SynchronizeContext);

DLLIMPORT VOID NTAPI ExInitializeRundownProtection(PEX_RUNDOWN_REF RunRef);
DLLIMPORT BOOLEAN NTAPI ExAcquireRundownProtection(PEX_RUNDOWN_REF RunRef);
DLLIMPORT VOID NTAPI ExReleaseRundownProtection(PEX_RUNDOWN_REF RunRef);
DLLIMPORT VOID NTAPI ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF RunRef);
DLLIMPORT VOID NTAPI ExReInitializeRundownProtection(PEX_RUNDOWN_REF RunRef);

DLLIMPORT PVOID NTAPI MmMapIoSpaceEx(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG Protect);
DLLIMPORT VOID NTAPI MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);

DLLIMPORT NTSTATUS NTAPI IoConnectInterrupt(
    PKINTERRUPT *InterruptObject,
    PKSERVICE_ROUTINE ServiceRoutine,
    PVOID ServiceContext,
    PKSPIN_LOCK SpinLock,
    ULONG Vector,
    KIRQL Irql,
    KIRQL SynchronizeIrql,
    KINTERRUPT_MODE InterruptMode,
    BOOLEAN ShareVector,
    KAFFINITY ProcessorEnableMask,
    BOOLEAN FloatingSave);
DLLIMPORT VOID NTAPI IoDisconnectInterrupt(PKINTERRUPT InterruptObject);

/* WDK ntstrsafe.h implements these inline (no ntoskrnl exports on ARM64). */
DLLIMPORT int _vsnprintf(char *pszDest, SIZE_T cchDest, const char *pszFormat, va_list argList);

static inline NTSTATUS RtlStringCbLengthA(const char *psz, SIZE_T cbMax, SIZE_T *pcbLength)
{
    SIZE_T len = 0;
    if (!psz || cbMax == 0) {
        if (pcbLength) *pcbLength = 0;
        return STATUS_INVALID_PARAMETER;
    }
    while (len < cbMax && psz[len] != '\0') len++;
    if (len >= cbMax) {
        if (pcbLength) *pcbLength = 0;
        return STATUS_INVALID_PARAMETER;
    }
    if (pcbLength) *pcbLength = len;
    return STATUS_SUCCESS;
}

static inline NTSTATUS RtlStringCbPrintfA(char *pszDest, SIZE_T cbDest, const char *pszFormat, ...)
{
    va_list args;
    int n;
    if (!pszDest || cbDest == 0 || !pszFormat) return STATUS_INVALID_PARAMETER;
    va_start(args, pszFormat);
    n = _vsnprintf(pszDest, cbDest, pszFormat, args);
    va_end(args);
    pszDest[cbDest - 1] = '\0';
    if (n < 0 || (SIZE_T)n >= cbDest) return STATUS_BUFFER_OVERFLOW;
    return STATUS_SUCCESS;
}

/* ---- Resource lists (translated interrupt resources from PnP start IRP) ---- */
typedef int INTERFACE_TYPE;
typedef int DEVICE_POWER_STATE;
typedef int SYSTEM_POWER_STATE;

typedef struct _CM_PARTIAL_RESOURCE_DESCRIPTOR {
    UCHAR Type;
    UCHAR ShareDisposition;
    USHORT Flags;
    union {
        struct {
            PHYSICAL_ADDRESS Start;
            ULONG Length;
        } Generic;
        struct {
            USHORT Level;
            USHORT Group;
            ULONG Vector;
            KAFFINITY Affinity;
        } Interrupt;
        struct {
            ULONG Data[3];
        } DevicePrivate;
        struct {
            ULONG Start;
            ULONG Length;
            ULONG Reserved;
        } BusNumber;
        struct {
            ULONG DataSize;
            ULONG Reserved1;
            ULONG Reserved2;
        } DeviceSpecificData;
    } u;
} CM_PARTIAL_RESOURCE_DESCRIPTOR, *PCM_PARTIAL_RESOURCE_DESCRIPTOR;

typedef struct _CM_PARTIAL_RESOURCE_LIST {
    USHORT Version;
    USHORT Revision;
    ULONG Count;
    CM_PARTIAL_RESOURCE_DESCRIPTOR PartialDescriptors[1];
} CM_PARTIAL_RESOURCE_LIST, *PCM_PARTIAL_RESOURCE_LIST;

typedef struct _CM_FULL_RESOURCE_DESCRIPTOR {
    INTERFACE_TYPE InterfaceType;
    ULONG BusNumber;
    CM_PARTIAL_RESOURCE_LIST PartialResourceList;
} CM_FULL_RESOURCE_DESCRIPTOR, *PCM_FULL_RESOURCE_DESCRIPTOR;

typedef struct _CM_RESOURCE_LIST {
    ULONG Count;
    CM_FULL_RESOURCE_DESCRIPTOR List[1];
} CM_RESOURCE_LIST, *PCM_RESOURCE_LIST;

#define CmResourceTypeInterrupt 2U
#define CmResourceShareShared 3U
#define CM_RESOURCE_INTERRUPT_LEVEL_SENSITIVE 0x00U
#define CM_RESOURCE_INTERRUPT_LATCHED         0x01U
