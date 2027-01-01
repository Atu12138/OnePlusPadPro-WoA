/*
 * test_pogo_host.c - Comprehensive host-side unit test suite for CaihongPogo
 * (ASan + UBSan, clang -Wall -Wextra -Werror -fsanitize=address,undefined).
 *
 * Compiles the real driver source (../src/CaihongPogo.c) against minimal host
 * shims in tests/include/ and exercises:
 *   - Tinno one-wire UART framing / CRC16 / RX state machine
 *   - 0x2F sync frame BLE MAC extraction for both 0x05 and 0x01 layouts,
 *     all-zero / all-FF rejection, bounds safety and indicator/touchpad state
 *   - HID report descriptor structural parse: balanced collections, 8 TLCs,
 *     exact report bit/byte sizes matching packed report structs
 *   - BLE PTP inject ring buffer wrap-around / drop-oldest / concurrent stress
 *   - Multi-finger lift transition (2 -> 1 -> 0) with Tip=0 Confidence=1 lift
 *     frame followed by zero-contact idle frame
 *   - Bounds rejection (x/y > max, count > 5, duplicate slot id, Tip=0 slot)
 *   - Button bit0/bit1 handling in PTP mode and Mouse fallback mode
 *   - Clean lift-all on PogoAttached 0->1, HallClosed 1, D3 entry, detach,
 *     and pkt.flags bit0
 *   - Slate Mode 0xCC/0xCD (Report ID 10) transitions / boot snapshots
 *   - HID minidriver IOCTL feature/output/report paths including RID 11 inject
 *   - Typing palm rejection: 250ms single-finger guard, modifier reports do
 *     not arm it, active drags / click buttons / 2-3 finger gestures allowed,
 *     expiry restores touch, reset on attach/detach/S0ix resume
 *   - Hall lid anti-bounce (150ms edge guard) + lid-close lift-all
 */
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../src/CaihongPogo.c"

/* ------------------------------------------------------------------------- */
/* Minimal test harness                                                       */
/* ------------------------------------------------------------------------- */
static int g_checks;
static int g_fails;
static int g_groups;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        g_fails++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define TEST_GROUP(fn) do { \
    g_groups++; \
    int before = g_fails; \
    fn(); \
    printf("%-58s %s\n", #fn, (g_fails == before) ? "PASS" : "FAIL"); \
} while (0)

/* ------------------------------------------------------------------------- */
/* Host kernel stubs                                                          */
/* ------------------------------------------------------------------------- */
typedef struct {
    PKSPIN_LOCK    key;
    pthread_mutex_t mu;
} HostLockEntry;

static HostLockEntry  g_host_locks[32];
static pthread_mutex_t g_host_locks_guard = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_cancel_mutex = PTHREAD_MUTEX_INITIALIZER;

static pthread_mutex_t *host_lock_for(PKSPIN_LOCK lk) {
    pthread_mutex_lock(&g_host_locks_guard);
    HostLockEntry *found = NULL;
    HostLockEntry *empty = NULL;
    for (int i = 0; i < 32; i++) {
        if (g_host_locks[i].key == lk) { found = &g_host_locks[i]; break; }
        if (!g_host_locks[i].key && !empty) empty = &g_host_locks[i];
    }
    if (!found && empty) {
        empty->key = lk;
        pthread_mutex_init(&empty->mu, NULL);
        found = empty;
    }
    pthread_mutex_unlock(&g_host_locks_guard);
    if (!found) abort();
    return &found->mu;
}

static int g_complete_count;
static NTSTATUS g_last_complete_status;
static ULONG_PTR g_last_complete_info;

static int g_notify_count;
static PVOID g_notify_arg1;
static PVOID g_notify_arg2;
static int g_fake_cb;

static int g_fake_large_int;

static int g_prod_done;

VOID NTAPI KeInitializeSpinLock(PKSPIN_LOCK SpinLock) {
    if (SpinLock) *SpinLock = 0;
}

KIRQL NTAPI KeAcquireSpinLockRaiseToDpc(PKSPIN_LOCK SpinLock) {
    pthread_mutex_t *m = host_lock_for(SpinLock);
    pthread_mutex_lock(m);
    return 0;
}

VOID NTAPI KeReleaseSpinLock(PKSPIN_LOCK SpinLock, KIRQL NewIrql) {
    (void)NewIrql;
    pthread_mutex_t *m = host_lock_for(SpinLock);
    pthread_mutex_unlock(m);
}

VOID NTAPI IoAcquireCancelSpinLock(PKIRQL Irql) {
    if (Irql) *Irql = 0;
    pthread_mutex_lock(&g_cancel_mutex);
}

VOID NTAPI IoReleaseCancelSpinLock(KIRQL Irql) {
    (void)Irql;
    pthread_mutex_unlock(&g_cancel_mutex);
}

VOID NTAPI IofCompleteRequest(PIRP Irp, UCHAR PriorityBoost) {
    (void)PriorityBoost;
    g_complete_count++;
    if (Irp) {
        g_last_complete_status = Irp->IoStatus.Status;
        g_last_complete_info = Irp->IoStatus.Information;
    }
}

NTSTATUS NTAPI IofCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    (void)DeviceObject; (void)Irp;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    (void)DeviceObject; (void)Irp;
    return STATUS_SUCCESS;
}

VOID NTAPI PoStartNextPowerIrp(PIRP Irp) { (void)Irp; }

NTSTATUS NTAPI PoRegisterPowerSettingCallback(
    PDEVICE_OBJECT DeviceObject, const void *SettingGuid,
    PPOWER_SETTING_CALLBACK Callback, PVOID Context, PVOID *Handle) {
    (void)DeviceObject; (void)SettingGuid; (void)Callback; (void)Context;
    if (Handle) *Handle = &g_fake_large_int;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PoUnregisterPowerSettingCallback(PVOID Handle) {
    (void)Handle;
    return STATUS_SUCCESS;
}

VOID NTAPI KeInitializeEvent(PKEVENT Event, ULONG Type, BOOLEAN State) {
    (void)Event; (void)Type; (void)State;
}

LONG NTAPI KeSetEvent(PKEVENT Event, KPRIORITY Increment, BOOLEAN Wait) {
    (void)Event; (void)Increment; (void)Wait;
    return 0;
}

NTSTATUS NTAPI KeWaitForSingleObject(
    PVOID Object, ULONG WaitReason, UCHAR WaitMode, BOOLEAN Alertable,
    PLARGE_INTEGER Timeout) {
    (void)Object; (void)WaitReason; (void)WaitMode; (void)Alertable; (void)Timeout;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI KeWaitForMultipleObjects(
    ULONG Count, PVOID Object[], ULONG WaitType, ULONG WaitReason,
    UCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout,
    PVOID WaitBlockArray) {
    (void)Count; (void)Object; (void)WaitType; (void)WaitReason;
    (void)WaitMode; (void)Alertable; (void)Timeout; (void)WaitBlockArray;
    return STATUS_SUCCESS;
}

VOID NTAPI KeStallExecutionProcessor(ULONG MicroSeconds) { (void)MicroSeconds; }

NTSTATUS NTAPI KeDelayExecutionThread(
    UCHAR WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Interval) {
    (void)WaitMode; (void)Alertable; (void)Interval;
    return STATUS_SUCCESS;
}

LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER PerformanceFrequency) {
    static uint64_t seq;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    ns += (uint64_t)__atomic_fetch_add(&seq, 1, __ATOMIC_RELAXED);
    if (PerformanceFrequency) PerformanceFrequency->QuadPart = 1000000000LL;
    LARGE_INTEGER out;
    out.QuadPart = (LONGLONG)ns;
    return out;
}

VOID NTAPI KeInitializeDpc(PKDPC Dpc, PKDEFERRED_ROUTINE DeferredRoutine, PVOID DeferredContext) {
    (void)Dpc; (void)DeferredRoutine; (void)DeferredContext;
}
BOOLEAN NTAPI KeInsertQueueDpc(PKDPC Dpc, PVOID SystemArgument1, PVOID SystemArgument2) {
    (void)Dpc; (void)SystemArgument1; (void)SystemArgument2;
    return FALSE;
}
BOOLEAN NTAPI KeRemoveQueueDpc(PKDPC Dpc) { (void)Dpc; return FALSE; }
VOID NTAPI KeFlushQueuedDpcs(VOID) {}

NTSTATUS NTAPI IoConnectInterruptEx(PIO_CONNECT_INTERRUPT_PARAMETERS Parameters) {
    (void)Parameters;
    return STATUS_UNSUCCESSFUL;
}
VOID NTAPI IoDisconnectInterruptEx(PIO_DISCONNECT_INTERRUPT_PARAMETERS Parameters) {
    (void)Parameters;
}
BOOLEAN NTAPI IoForwardIrpSynchronously(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    (void)DeviceObject; (void)Irp;
    return TRUE;
}
PIO_WORKITEM NTAPI IoAllocateWorkItem(PDEVICE_OBJECT DeviceObject) {
    (void)DeviceObject;
    return NULL;
}
VOID NTAPI IoFreeWorkItem(PIO_WORKITEM IoWorkItem) { (void)IoWorkItem; }
VOID NTAPI IoQueueWorkItem(PIO_WORKITEM IoWorkItem, PIO_WORKITEM_ROUTINE WorkerRoutine,
                           ULONG QueueType, PVOID Context) {
    (void)IoWorkItem; (void)WorkerRoutine; (void)QueueType; (void)Context;
}

PVOID NTAPI MmMapIoSpace(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG CacheType) {
    (void)PhysicalAddress; (void)NumberOfBytes; (void)CacheType;
    return NULL;
}
VOID NTAPI MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes) {
    (void)BaseAddress; (void)NumberOfBytes;
}

NTSTATUS NTAPI PsCreateSystemThread(HANDLE *ThreadHandle, ULONG DesiredAccess,
    PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID ClientId,
    PKSTART_ROUTINE StartRoutine, PVOID StartContext) {
    (void)DesiredAccess; (void)ObjectAttributes; (void)ProcessHandle;
    (void)ClientId; (void)StartRoutine; (void)StartContext;
    if (ThreadHandle) *ThreadHandle = NULL;
    return STATUS_UNSUCCESSFUL;
}
NTSTATUS NTAPI PsTerminateSystemThread(NTSTATUS ExitStatus) {
    (void)ExitStatus;
    return STATUS_SUCCESS;
}
NTSTATUS NTAPI ObReferenceObjectByHandle(HANDLE Handle, ULONG DesiredAccess,
    PVOID ObjectType, UCHAR AccessMode, PVOID *Object, PVOID HandleInformation) {
    (void)Handle; (void)DesiredAccess; (void)ObjectType; (void)AccessMode;
    (void)Object; (void)HandleInformation;
    return STATUS_UNSUCCESSFUL;
}
VOID NTAPI ObfDereferenceObject(PVOID Object) { (void)Object; }

VOID NTAPI RtlInitUnicodeString(PUNICODE_STRING DestinationString, const WCHAR *SourceString) {
    if (!DestinationString) return;
    size_t len = 0;
    if (SourceString) {
        while (SourceString[len]) len++;
    }
    DestinationString->Length = (USHORT)(len * sizeof(WCHAR));
    DestinationString->MaximumLength = (USHORT)((len + 1U) * sizeof(WCHAR));
    DestinationString->Buffer = (PWCHAR)SourceString;
}

NTSTATUS NTAPI ZwClose(HANDLE Handle) { (void)Handle; return STATUS_SUCCESS; }

NTSTATUS NTAPI ZwCreateKey(HANDLE *KeyHandle, ULONG DesiredAccess,
    OBJECT_ATTRIBUTES *ObjectAttributes, ULONG TitleIndex, PUNICODE_STRING Class,
    ULONG CreateOptions, PULONG Disposition) {
    (void)KeyHandle; (void)DesiredAccess; (void)ObjectAttributes; (void)TitleIndex;
    (void)Class; (void)CreateOptions; (void)Disposition;
    return STATUS_UNSUCCESSFUL;
}
NTSTATUS NTAPI ZwOpenKey(HANDLE *KeyHandle, ULONG DesiredAccess,
    OBJECT_ATTRIBUTES *ObjectAttributes) {
    (void)KeyHandle; (void)DesiredAccess; (void)ObjectAttributes;
    return STATUS_UNSUCCESSFUL;
}
NTSTATUS NTAPI ZwQueryValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName,
    ULONG KeyValueInformationClass, PVOID KeyValueInformation, ULONG Length,
    PULONG ResultLength) {
    (void)KeyHandle; (void)ValueName; (void)KeyValueInformationClass;
    (void)KeyValueInformation; (void)Length; (void)ResultLength;
    return STATUS_UNSUCCESSFUL;
}
NTSTATUS NTAPI ZwSetValueKey(HANDLE KeyHandle, PUNICODE_STRING ValueName,
    ULONG TitleIndex, ULONG Type, PVOID Data, ULONG DataSize) {
    (void)KeyHandle; (void)ValueName; (void)TitleIndex; (void)Type;
    (void)Data; (void)DataSize;
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS NTAPI ExCreateCallback(PCALLBACK_OBJECT *CallbackObject,
    POBJECT_ATTRIBUTES ObjectAttributes, BOOLEAN Create, BOOLEAN AllowMultipleCallbacks) {
    (void)ObjectAttributes; (void)Create; (void)AllowMultipleCallbacks;
    if (CallbackObject) *CallbackObject = (PCALLBACK_OBJECT)&g_fake_cb;
    return STATUS_SUCCESS;
}

VOID NTAPI ExNotifyCallback(PVOID CallbackObject, PVOID Argument1, PVOID Argument2) {
    (void)CallbackObject;
    g_notify_count++;
    g_notify_arg1 = Argument1;
    g_notify_arg2 = Argument2;
}

NTSTATUS NTAPI HidRegisterMinidriver(PHID_MINIDRIVER_REGISTRATION MinidriverRegistration) {
    (void)MinidriverRegistration;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* Shared test fixtures & helpers                                             */
/* ------------------------------------------------------------------------- */
static POGO_EXT g_ext;

static void host_ext_init(POGO_EXT *ext, uint8_t mode) {
    memset(ext, 0, sizeof(*ext));
    KeInitializeSpinLock(&ext->q_lock);
    KeInitializeSpinLock(&ext->state_lock);
    KeInitializeSpinLock(&ext->ble_ptp_lock);
    __atomic_store_n(&ext->ptp_input_mode, mode, __ATOMIC_RELEASE);
    __atomic_store_n(&ext->ptp_selective, 0x03U, __ATOMIC_RELEASE);
    ext->state.KeyboardBattery = POGO_BATT_UNKNOWN;
    ext->indicator_state = -1;
    ext->read.Active = FALSE;
    ext->read.Count = 0U;
}

static BOOLEAN host_pop(POGO_EXT *ext, uint8_t *out, uint8_t *out_len) {
    BOOLEAN have = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->q_lock);
    if (ext->q_count > 0U) {
        POGO_QUEUED_REPORT *qr = &ext->q[ext->q_head];
        if (out_len) *out_len = qr->len;
        if (out && qr->len <= MAX_REPORT_BYTES) memcpy(out, qr->data, qr->len);
        ext->q_head = (ext->q_head + 1U) % REPORT_QUEUE_CAP;
        ext->q_count--;
        have = TRUE;
    }
    KeReleaseSpinLock(&ext->q_lock, irql);
    return have;
}

static uint32_t host_qcount(POGO_EXT *ext) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->q_lock);
    uint32_t n = ext->q_count;
    KeReleaseSpinLock(&ext->q_lock, irql);
    return n;
}

static void host_clear_reports(POGO_EXT *ext) {
    pogo_flush_queue(ext);
}

static POGO_PTP_REPORT host_pop_ptp(POGO_EXT *ext) {
    uint8_t buf[64];
    uint8_t len = 0;
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(ext, buf, &len));
    CHECK(len == sizeof(POGO_PTP_REPORT));
    CHECK(buf[0] == RID_PTP);
    POGO_PTP_REPORT r;
    memset(&r, 0, sizeof(r));
    memcpy(&r, buf, sizeof(r));
    return r;
}

static POGO_MOUSE_REPORT host_pop_mouse(POGO_EXT *ext) {
    uint8_t buf[64];
    uint8_t len = 0;
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(ext, buf, &len));
    CHECK(len == sizeof(POGO_MOUSE_REPORT));
    CHECK(buf[0] == RID_MOUSE);
    POGO_MOUSE_REPORT r;
    memset(&r, 0, sizeof(r));
    memcpy(&r, buf, sizeof(r));
    return r;
}

static POGO_SLATE_REPORT host_pop_slate(POGO_EXT *ext) {
    uint8_t buf[64];
    uint8_t len = 0;
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(ext, buf, &len));
    CHECK(len == sizeof(POGO_SLATE_REPORT));
    CHECK(buf[0] == RID_SLATE);
    POGO_SLATE_REPORT r;
    memset(&r, 0, sizeof(r));
    memcpy(&r, buf, sizeof(r));
    return r;
}

static POGO_BLE_PTP_INJECT host_ble_pkt(uint8_t count, uint8_t buttons, uint8_t flags) {
    POGO_BLE_PTP_INJECT p;
    memset(&p, 0, sizeof(p));
    p.report_id = RID_BLE_PTP_INJECT;
    p.count = count;
    p.buttons = buttons;
    p.flags = flags;
    return p;
}

static void host_ble_slot(POGO_BLE_PTP_INJECT *p, unsigned idx,
                          uint8_t id, uint8_t flags, uint16_t x, uint16_t y) {
    CHECK(idx < PTP_MAX_CONTACTS);
    p->slots[idx].id = id;
    p->slots[idx].flags = flags;
    p->slots[idx].x = x;
    p->slots[idx].y = y;
}

static void host_ble_inject(POGO_EXT *ext, const POGO_BLE_PTP_INJECT *pkt) {
    pogo_ble_ptp_enqueue(ext, pkt);
    pogo_drain_ble_ptp(ext);
}

static void host_ble_inject_simple(POGO_EXT *ext, uint8_t count, uint8_t buttons, uint8_t flags) {
    POGO_BLE_PTP_INJECT p = host_ble_pkt(count, buttons, flags);
    host_ble_inject(ext, &p);
}

/* Tinno 0x03 Pogo touchpad payload builder: 5-byte records
 * ([id<<4 | tip<<1], x LE16, y LE16) followed by count and button flags. */
typedef struct {
    uint8_t  id;
    BOOLEAN  tip;
    uint16_t x;
    uint16_t y;
} HostPadPoint;

static size_t host_pad_frame(uint8_t *out, const HostPadPoint *pts, unsigned n, uint8_t buttons) {
    size_t pos = 0;
    for (unsigned i = 0; i < n; i++) {
        out[pos++] = (uint8_t)(((pts[i].id & 0x0FU) << 4) | (pts[i].tip ? 0x02U : 0x00U));
        out[pos++] = (uint8_t)(pts[i].x & 0xFFU);
        out[pos++] = (uint8_t)(pts[i].x >> 8);
        out[pos++] = (uint8_t)(pts[i].y & 0xFFU);
        out[pos++] = (uint8_t)(pts[i].y >> 8);
    }
    out[pos++] = (uint8_t)n;
    out[pos++] = buttons;
    return pos;
}

static void host_pad_feed(POGO_EXT *ext, const HostPadPoint *pts, unsigned n, uint8_t buttons) {
    uint8_t frame[32];
    size_t len = host_pad_frame(frame, pts, n, buttons);
    pogo_pad_update(ext, frame, (uint32_t)len);
}

static void host_pop_sysctrl(POGO_EXT *ext, uint8_t expected) {
    uint8_t buf[64];
    uint8_t len = 0;
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(ext, buf, &len));
    CHECK(len == 2U);
    CHECK(buf[0] == RID_SYSCTRL);
    CHECK(buf[1] == expected);
}

static void host_check_ring_invariants(const POGO_EXT *ext) {
    CHECK(ext->ble_ptp_head < 8U);
    CHECK(ext->ble_ptp_tail < 8U);
    CHECK(ext->ble_ptp_count <= 8U);
    CHECK((ext->ble_ptp_head + ext->ble_ptp_count) % 8U == ext->ble_ptp_tail);
}

static uint16_t ref_crc16(const uint8_t *p, size_t n) {
    uint16_t crc = 0xC596U;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)((uint16_t)p[i] << 8);
        for (int b = 0; b < 8; b++) {
            if (crc & 0x8000U) crc = (uint16_t)((crc << 1) ^ 0x8005U);
            else crc = (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static size_t build_rx_frame(uint8_t *out, uint8_t start, uint8_t cmd,
                             const uint8_t *pay, uint8_t len) {
    size_t n = 0;
    for (int i = 0; i < 8; i++) out[n++] = 0x55U;
    out[n++] = start;
    out[n++] = 0xA1U;
    out[n++] = 0xA2U;
    out[n++] = cmd;
    out[n++] = len;
    for (uint8_t i = 0; i < len; i++) out[n++] = pay[i];
    uint16_t crc = pogo_crc16(out + 8, (size_t)(5U + len));
    out[n++] = (uint8_t)(crc >> 8);
    out[n++] = (uint8_t)(crc & 0xFFU);
    out[n++] = 0xFEU;
    out[n++] = 0xAAU;
    out[n++] = 0xAAU;
    return n;
}

/* ------------------------------------------------------------------------- */
/* 1. Tinno UART framing & CRC16                                              */
/* ------------------------------------------------------------------------- */
static void test_tinno_uart_framing_crc(void) {
    /* Independent bitwise CRC reference + known vectors */
    const uint8_t v1[] = { '1','2','3','4','5','6','7','8','9' };
    CHECK(pogo_crc16(v1, sizeof(v1)) == 0xAA45U);
    CHECK(ref_crc16(v1, sizeof(v1)) == 0xAA45U);
    CHECK(pogo_crc16(v1, 0) == 0xC596U);
    CHECK(pogo_crc16(NULL, 0) == 0xC596U);
    const uint8_t v2[] = { 0xF1,0xA1,0xA2,0x2F,0x0A,5,2,0x0A,2,0xEB,0xD8,0xAE,0xF0,0x6C,0x7C };
    CHECK(pogo_crc16(v2, sizeof(v2)) == 0x9C1BU);
    const uint8_t v3[] = { 0xF1,0xA1,0xA2,0x01,0x08,1,2,3,4 };
    CHECK(pogo_crc16(v3, sizeof(v3)) == 0x8EEBU);

    /* Deterministic pseudo-random cross-check against independent reference */
    uint8_t buf[64];
    uint32_t seed = 0x12345678U;
    for (size_t len = 0; len <= sizeof(buf); len++) {
        for (size_t i = 0; i < len; i++) {
            seed = seed * 1664525U + 1013904223U;
            buf[i] = (uint8_t)(seed >> 24);
        }
        CHECK(pogo_crc16(buf, len) == ref_crc16(buf, len));
    }

    /* Valid frame feed byte-by-byte */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    uint8_t pay[12] = { 5, 2, 0x0A, 2, 0xEB, 0xD8, 0xAE, 0xF0, 0x6C, 0x7C, 1, 0 };
    uint8_t frame[64];
    size_t flen = build_rx_frame(frame, 0xF1U, 0x2FU, pay, 12);
    CHECK(flen == 18U + 12U);
    BOOLEAN got = FALSE;
    for (size_t i = 0; i < flen; i++) {
        BOOLEAN r = pogo_rx_feed(&g_ext, frame[i]);
        if (i + 1U < flen) CHECK(!r);
        else { CHECK(r); got = TRUE; }
    }
    CHECK(got);
    CHECK(g_ext.rx.used == 0U);
    CHECK(g_ext.frames_bad == 0U);
    CHECK(g_ext.rx.frame[0] == 0xF1U);
    CHECK(g_ext.rx.frame[1] == 0xA1U);
    CHECK(g_ext.rx.frame[2] == 0xA2U);
    CHECK(g_ext.rx.frame[3] == 0x2FU);
    CHECK(g_ext.rx.frame[4] == 12U);
    CHECK(memcmp(g_ext.rx.frame + 5, pay, 12) == 0);

    /* Start byte 0xF2 also accepted; trailing module AA bytes ignored, then
     * a second valid frame parses cleanly right after. */
    uint8_t f2pay[3] = { 0x11, 0x22, 0x33 };
    size_t f2len = build_rx_frame(frame, 0xF2U, 0x3BU, f2pay, 3);
    BOOLEAN got2 = FALSE;
    for (size_t i = 0; i < f2len + 3U; i++) {
        uint8_t b = (i < f2len) ? frame[i] : 0xAAU;
        BOOLEAN r = pogo_rx_feed(&g_ext, b);
        if (i == f2len - 1U) { CHECK(r); got2 = TRUE; }
        else if (i < f2len) CHECK(!r);
    }
    CHECK(got2);
    CHECK(g_ext.rx.frame[3] == 0x3BU);
    CHECK(g_ext.frames_bad == 0U);

    /* Bad CRC increments frames_bad and is rejected */
    uint8_t bad[64];
    memcpy(bad, frame, f2len);
    bad[13] ^= 0x5AU;
    BOOLEAN bad_ret = FALSE;
    for (size_t i = 0; i < f2len; i++) bad_ret = pogo_rx_feed(&g_ext, bad[i]);
    CHECK(!bad_ret);
    CHECK(g_ext.frames_bad == 1U);

    /* Short preamble (3 x 0x55) is rejected entirely */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    uint8_t shortf[64];
    flen = build_rx_frame(shortf, 0xF1U, 0x2FU, pay, 12);
    BOOLEAN any = FALSE;
    /* Drop 5 preamble bytes -> only 3 x 0x55 remain */
    for (size_t i = 5; i < flen; i++) {
        if (pogo_rx_feed(&g_ext, shortf[i])) any = TRUE;
    }
    CHECK(!any);
    CHECK(g_ext.rx.used == 0U);

    /* Garbage/half preamble resets cleanly; full 8-byte preamble still parses */
    any = FALSE;
    uint8_t noise[] = { 0x00, 0x55, 0x55, 0x12 };
    for (size_t i = 0; i < sizeof(noise); i++) {
        if (pogo_rx_feed(&g_ext, noise[i])) any = TRUE;
    }
    for (size_t i = 0; i < flen; i++) {
        if (pogo_rx_feed(&g_ext, shortf[i])) any = TRUE;
    }
    CHECK(any);
    CHECK(g_ext.frames_bad == 0U);

    /* Bad A1/A2 header resets parser without counting as completed bad frame */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    flen = build_rx_frame(shortf, 0xF1U, 0x2FU, pay, 12);
    shortf[9] = 0x99U; /* corrupt A1 / A2 byte position */
    any = FALSE;
    for (size_t i = 0; i < flen; i++) {
        if (pogo_rx_feed(&g_ext, shortf[i])) any = TRUE;
    }
    CHECK(!any);
    CHECK(g_ext.frames_bad == 0U);
    CHECK(g_ext.rx.used == 0U);

    /* Truncated frame held until remaining bytes arrive */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    flen = build_rx_frame(shortf, 0xF1U, 0x2FU, pay, 12);
    any = FALSE;
    for (size_t i = 0; i < flen - 1U; i++) {
        if (pogo_rx_feed(&g_ext, shortf[i])) any = TRUE;
    }
    CHECK(!any);
    CHECK(g_ext.rx.used == flen - 8U - 1U);
    CHECK(pogo_rx_feed(&g_ext, shortf[flen - 1U]));
    CHECK(g_ext.rx.used == 0U);

    /* Zero-length payload frame */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    flen = build_rx_frame(shortf, 0xF1U, 0x3AU, NULL, 0);
    CHECK(flen == 18U);
    any = FALSE;
    for (size_t i = 0; i < flen; i++) {
        if (pogo_rx_feed(&g_ext, shortf[i])) any = TRUE;
    }
    CHECK(any);
    CHECK(g_ext.rx.frame[4] == 0U);
    CHECK(g_ext.frames_bad == 0U);
}

/* ------------------------------------------------------------------------- */
/* 2. 0x2F sync MAC extraction + bounds + filtering                           */
/* ------------------------------------------------------------------------- */
static void test_observe_sync_mac_and_state(void) {
    /* 0x05 frame layout: pay[0]=5, pay[1]=2, pay[2]=indicator, pay[3]=brand,
     * pay[4..9]=MAC little-endian, pay[10]=touchpad_disabled */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    host_log_reset();
    const uint8_t p05[12] = { 5, 2, 0x0A, 2, 0xEB, 0xD8, 0xAE, 0xF0, 0x6C, 0x7C, 1, 0x00 };
    pogo_observe_sync(&g_ext, p05, sizeof(p05));
    CHECK(g_ext.kbd_mac_valid);
    CHECK(g_ext.kbd_mac[0] == 0x7CU && g_ext.kbd_mac[1] == 0x6CU &&
          g_ext.kbd_mac[2] == 0xF0U && g_ext.kbd_mac[3] == 0xAEU &&
          g_ext.kbd_mac[4] == 0xD8U && g_ext.kbd_mac[5] == 0xEBU);
    CHECK(memcmp(g_ext.state.KeyboardMac, L"7C:6C:F0:AE:D8:EB",
                 sizeof(L"7C:6C:F0:AE:D8:EB")) == 0);
    CHECK(strstr(g_host_log, "CaihongPogo: KeyboardMac=7C:6C:F0:AE:D8:EB") != NULL);
    CHECK(strstr(g_host_log, "CaihongPogo: sync2F raw=05020A02EBD8AEF06C7C0100") != NULL);
    CHECK(g_ext.sync2f_raw_logged);
    CHECK(memcmp(g_ext.state.SyncFrameHex, L"05020A02EBD8AEF06C7C0100",
                 sizeof(L"05020A02EBD8AEF06C7C0100")) == 0);
    CHECK(g_ext.indicator_state == 0x0A);
    CHECK(g_ext.touchpad_disabled == 1);

    /* 0x01 frame layout: pay[0]=1, pay[1]=2, pay[2]=brand,
     * pay[3..8]=MAC little-endian, pay[9]=touchpad_disabled */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    host_log_reset();
    const uint8_t p01[10] = { 1, 2, 2, 0xEB, 0xD8, 0xAE, 0xF0, 0x6C, 0x7C, 0 };
    pogo_observe_sync(&g_ext, p01, sizeof(p01));
    CHECK(g_ext.kbd_mac_valid);
    CHECK(g_ext.kbd_mac[0] == 0x7CU && g_ext.kbd_mac[1] == 0x6CU &&
          g_ext.kbd_mac[2] == 0xF0U && g_ext.kbd_mac[3] == 0xAEU &&
          g_ext.kbd_mac[4] == 0xD8U && g_ext.kbd_mac[5] == 0xEBU);
    CHECK(memcmp(g_ext.state.KeyboardMac, L"7C:6C:F0:AE:D8:EB",
                 sizeof(L"7C:6C:F0:AE:D8:EB")) == 0);
    CHECK(strstr(g_host_log, "KeyboardMac=7C:6C:F0:AE:D8:EB") != NULL);
    CHECK(g_ext.indicator_state == -1);
    CHECK(g_ext.touchpad_disabled == 0);

    /* Exact minimum lengths (heap allocated so ASan catches over-reads) */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    uint8_t *b10 = (uint8_t *)malloc(10);
    CHECK(b10 != NULL);
    if (b10) {
        b10[0] = 5; b10[1] = 2; b10[2] = 0x01; b10[3] = 2;
        b10[4] = 0xEB; b10[5] = 0xD8; b10[6] = 0xAE;
        b10[7] = 0xF0; b10[8] = 0x6C; b10[9] = 0x7C;
        pogo_observe_sync(&g_ext, b10, 10);
        CHECK(g_ext.kbd_mac_valid);
        CHECK(g_ext.kbd_mac[0] == 0x7CU && g_ext.kbd_mac[5] == 0xEBU);
        free(b10);
    }
    host_ext_init(&g_ext, PTP_MODE_PTP);
    uint8_t *b9 = (uint8_t *)malloc(9);
    CHECK(b9 != NULL);
    if (b9) {
        b9[0] = 1; b9[1] = 2; b9[2] = 2;
        b9[3] = 0xEB; b9[4] = 0xD8; b9[5] = 0xAE;
        b9[6] = 0xF0; b9[7] = 0x6C; b9[8] = 0x7C;
        pogo_observe_sync(&g_ext, b9, 9);
        CHECK(g_ext.kbd_mac_valid);
        CHECK(g_ext.kbd_mac[0] == 0x7CU && g_ext.kbd_mac[5] == 0xEBU);
        free(b9);
    }

    /* One byte short: MAC must NOT be read/derived */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    uint8_t *short05 = (uint8_t *)malloc(9);
    CHECK(short05 != NULL);
    if (short05) {
        short05[0] = 5; short05[1] = 2; short05[2] = 0; short05[3] = 2;
        short05[4] = 0xEB; short05[5] = 0xD8; short05[6] = 0xAE;
        short05[7] = 0xF0; short05[8] = 0x6C;
        pogo_observe_sync(&g_ext, short05, 9);
        CHECK(!g_ext.kbd_mac_valid);
        CHECK(g_ext.state.KeyboardMac[0] == 0);
        free(short05);
    }
    host_ext_init(&g_ext, PTP_MODE_PTP);
    uint8_t *short01 = (uint8_t *)malloc(8);
    CHECK(short01 != NULL);
    if (short01) {
        short01[0] = 1; short01[1] = 2; short01[2] = 2;
        short01[3] = 0xEB; short01[4] = 0xD8; short01[5] = 0xAE;
        short01[6] = 0xF0; short01[7] = 0x6C;
        pogo_observe_sync(&g_ext, short01, 8);
        CHECK(!g_ext.kbd_mac_valid);
        CHECK(g_ext.state.KeyboardMac[0] == 0);
        free(short01);
    }

    /* Defensive NULL / zero-size guard (bounds hardening) */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    g_ext.sync2f_raw_logged = TRUE;
    pogo_observe_sync(&g_ext, NULL, 0);
    CHECK(!g_ext.kbd_mac_valid);
    CHECK(g_ext.indicator_state == -1);
    CHECK(g_ext.touchpad_disabled == 0);
    const uint8_t dummy[1] = { 5 };
    pogo_observe_sync(&g_ext, dummy, 0);
    CHECK(!g_ext.kbd_mac_valid);

    /* All-zero and all-FF MACs rejected for both frame types */
    const uint8_t z05[12] = { 5, 2, 0, 2, 0,0,0,0,0,0, 0, 0 };
    const uint8_t f05[12] = { 5, 2, 0, 2, 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF, 0, 0 };
    const uint8_t z01[10] = { 1, 2, 2, 0,0,0,0,0,0, 0 };
    const uint8_t f01[10] = { 1, 2, 2, 0xFF,0xFF,0xFF,0xFF,0xFF,0xFF, 0 };

    host_ext_init(&g_ext, PTP_MODE_PTP);
    host_log_reset();
    pogo_observe_sync(&g_ext, z05, sizeof(z05));
    CHECK(!g_ext.kbd_mac_valid);
    CHECK(g_ext.state.KeyboardMac[0] == 0);
    pogo_observe_sync(&g_ext, f05, sizeof(f05));
    CHECK(!g_ext.kbd_mac_valid);
    CHECK(strstr(g_host_log, "KeyboardMac=") == NULL);

    host_ext_init(&g_ext, PTP_MODE_PTP);
    host_log_reset();
    pogo_observe_sync(&g_ext, z01, sizeof(z01));
    CHECK(!g_ext.kbd_mac_valid);
    pogo_observe_sync(&g_ext, f01, sizeof(f01));
    CHECK(!g_ext.kbd_mac_valid);
    CHECK(strstr(g_host_log, "KeyboardMac=") == NULL);

    /* pogo_mac_valid edge cases */
    const uint8_t m_zero[6] = {0,0,0,0,0,0};
    const uint8_t m_ff[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    const uint8_t m_edge[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0x00};
    const uint8_t m_ok[6] = {0x7C,0x6C,0xF0,0xAE,0xD8,0xEB};
    CHECK(!pogo_mac_valid(m_zero));
    CHECK(!pogo_mac_valid(m_ff));
    CHECK(pogo_mac_valid(m_edge));
    CHECK(pogo_mac_valid(m_ok));

    /* indicator / touchpad_disabled parsing for 0x01 frame ignores idx10 */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    const uint8_t p01_dis[10] = { 1, 2, 2, 0xEB, 0xD8, 0xAE, 0xF0, 0x6C, 0x7C, 1 };
    pogo_observe_sync(&g_ext, p01_dis, sizeof(p01_dis));
    CHECK(g_ext.touchpad_disabled == 1);
    /* invalid (>1) touchpad_disabled ignored */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    pogo_observe_sync(&g_ext, p01, sizeof(p01)); /* toggle to 0 */
    const uint8_t p01_bad[10] = { 1, 2, 2, 0xEB, 0xD8, 0xAE, 0xF0, 0x6C, 0x7C, 7 };
    pogo_observe_sync(&g_ext, p01_bad, sizeof(p01_bad));
    CHECK(g_ext.touchpad_disabled == 0);
}

/* ------------------------------------------------------------------------- */
/* 3. HID report descriptor structural parser                                 */
/* ------------------------------------------------------------------------- */
static void test_hid_report_descriptor(void) {
    static unsigned bits[32][3]; /* [rid][0=in,1=out,2=feature] */
    memset(bits, 0, sizeof(bits));
    unsigned depth = 0, max_depth = 0, top_count = 0;
    BOOLEAN balanced = TRUE;
    unsigned top_page[12], top_usage[12];
    memset(top_page, 0, sizeof(top_page));
    memset(top_usage, 0, sizeof(top_usage));
    unsigned rid = 0, rsize = 0, rcount = 0, usage_page = 0;
    unsigned local_usage[8] = {0}, local_n = 0;
    BOOLEAN slate_cc_cd_ok = FALSE;
    BOOLEAN ptp_max_x_ok = FALSE, ptp_max_y_ok = FALSE;

    size_t i = 0;
    const size_t desc_len = sizeof(g_PogoReportDesc);
    while (i < desc_len) {
        uint8_t b = g_PogoReportDesc[i++];
        if (b == 0xFEU) { CHECK(0); break; }
        unsigned sz = b & 3U;
        if (sz == 3U) sz = 4U;
        if (i + sz > desc_len) { CHECK(0); break; }
        uint32_t val = 0;
        for (unsigned k = 0; k < sz; k++) val |= (uint32_t)g_PogoReportDesc[i + k] << (8U * k);
        i += sz;
        unsigned typ = (b >> 2) & 3U;
        unsigned tag = (b >> 4) & 0xFU;
        if (typ == 1U) { /* Global */
            if (tag == 0U) usage_page = val;
            else if (tag == 2U) {
                if (rid == RID_PTP && val == 0x0ACCU) ptp_max_x_ok = TRUE;
                if (rid == RID_PTP && val == 0x065EU) ptp_max_y_ok = TRUE;
            }
            else if (tag == 7U) rsize = val;
            else if (tag == 8U) rid = val;
            else if (tag == 9U) rcount = val;
        } else if (typ == 2U) { /* Local */
            if (tag == 0U) {
                if (local_n < 8U) local_usage[local_n] = val;
                local_n++;
            }
        } else if (typ == 0U) { /* Main */
            if (tag == 0xAU) { /* Collection */
                if (depth == 0U) {
                    if (top_count < 12U) {
                        top_page[top_count] = usage_page;
                        top_usage[top_count] = (local_n > 0U) ? local_usage[0] : 0U;
                    }
                    top_count++;
                }
                depth++;
                if (depth > max_depth) max_depth = depth;
            } else if (tag == 0xCU) { /* End Collection */
                if (depth == 0U) balanced = FALSE;
                else depth--;
            } else if (tag == 8U || tag == 9U || tag == 0xBU) { /* Input/Output/Feature */
                unsigned kind = (tag == 8U) ? 0U : (tag == 9U ? 1U : 2U);
                if (rid <= 31U) bits[rid][kind] += rsize * rcount;
                else CHECK(0);
                if (tag == 8U && rid == RID_PTP && rsize == 16U && rcount == 1U &&
                    local_n == 1U && usage_page == 0x01U &&
                    (local_usage[0] == 0x30U || local_usage[0] == 0x31U)) {
                    /* X/Y 16-bit main items already checked via logical max */
                }
                if (tag == 8U && rid == RID_SLATE) {
                    if (rsize == 1U && rcount == 2U && local_n == 2U &&
                        local_usage[0] == 0xCCU && local_usage[1] == 0xCDU) {
                        slate_cc_cd_ok = TRUE;
                    }
                }
            }
            local_n = 0; /* reset local items after every Main item */
        } else {
            CHECK(0);
        }
    }

    CHECK(i == desc_len);
    CHECK(balanced);
    CHECK(depth == 0U);
    CHECK(max_depth == 2U);
    CHECK(top_count == 8U);
    CHECK(slate_cc_cd_ok);
    CHECK(ptp_max_x_ok);
    CHECK(ptp_max_y_ok);

    /* 8 top-level collections, in descriptor order:
     * KBD, Consumer, PTP, PTP Config, Mouse, SysCtrl, Slate Mode, BLE Inject */
    static const unsigned exp_page[8]  = { 0x01, 0x0C, 0x0D, 0x0D, 0x01, 0x01, 0x01, 0xFF00 };
    static const unsigned exp_usage[8] = { 0x06, 0x01, 0x05, 0x0E, 0x02, 0x80, 0x0D, 0x01 };
    for (unsigned c = 0; c < 8U && c < top_count; c++) {
        CHECK(top_page[c] == exp_page[c]);
        CHECK(top_usage[c] == exp_usage[c]);
    }

    /* Exact payload bit lengths for ALL report IDs / report types */
    CHECK(bits[RID_KBD][0] == 64U);            /* 1+1+6 bytes payload */
    CHECK(bits[RID_KBD][1] == 8U);             /* LEDs */
    CHECK(bits[RID_CONSUMER][0] == 16U);
    CHECK(bits[RID_PTP][0] == 272U);           /* 5*6 + 2 + 1 + 1 bytes */
    CHECK(bits[RID_PTP_CAPS][2] == 8U);
    CHECK(bits[RID_PTP_SEL][2] == 8U);
    CHECK(bits[RID_PTP_THQA][2] == 2048U);     /* 256 bytes */
    CHECK(bits[RID_PTP_MODE][2] == 8U);
    CHECK(bits[RID_MOUSE][0] == 48U);          /* 1 + 4 + 1 bytes */
    CHECK(bits[RID_SYSCTRL][0] == 8U);
    CHECK(bits[RID_SLATE][0] == 8U);
    CHECK(bits[RID_BLE_PTP_INJECT][1] == 264U);/* 33 bytes payload */

    /* No unexpected report entries, every report is byte-aligned */
    for (unsigned rid_i = 0; rid_i < 32U; rid_i++) {
        for (unsigned k = 0; k < 3U; k++) {
            if (bits[rid_i][k] != 0U) CHECK((bits[rid_i][k] % 8U) == 0U);
        }
    }
    CHECK(bits[0][0] == 0U && bits[0][1] == 0U && bits[0][2] == 0U);
    CHECK(bits[12][0] == 0U && bits[12][1] == 0U && bits[12][2] == 0U);

    /* Report wire sizes (+1 byte Report ID) must equal packed struct sizes */
    CHECK(bits[RID_KBD][0] / 8U + 1U == sizeof(POGO_KBD_REPORT));
    CHECK(bits[RID_CONSUMER][0] / 8U + 1U == sizeof(POGO_CONSUMER_REPORT));
    CHECK(bits[RID_PTP][0] / 8U + 1U == sizeof(POGO_PTP_REPORT));
    CHECK(bits[RID_MOUSE][0] / 8U + 1U == sizeof(POGO_MOUSE_REPORT));
    CHECK(bits[RID_SLATE][0] / 8U + 1U == sizeof(POGO_SLATE_REPORT));
    CHECK(bits[RID_BLE_PTP_INJECT][1] / 8U + 1U == sizeof(POGO_BLE_PTP_INJECT));
    CHECK(bits[RID_PTP_CAPS][2] / 8U + 1U == 2U);
    CHECK(bits[RID_PTP_SEL][2] / 8U + 1U == 2U);
    CHECK(bits[RID_PTP_THQA][2] / 8U + 1U == 257U);
    CHECK(bits[RID_PTP_MODE][2] / 8U + 1U == 2U);
    CHECK(bits[RID_SYSCTRL][0] / 8U + 1U == 2U);

    /* HID descriptor header */
    CHECK(g_PogoHidDesc.bLength == 9U);
    CHECK(sizeof(HID_DESCRIPTOR) == 9U);
    CHECK(g_PogoHidDesc.bDescriptorType == 0x21U);
    CHECK(g_PogoHidDesc.bcdHID == 0x0100U);
    CHECK(g_PogoHidDesc.bCountry == 0U);
    CHECK(g_PogoHidDesc.bNumDescriptors == 1U);
    CHECK(g_PogoHidDesc.DescriptorList[0].bReportType == 0x22U);
    CHECK(g_PogoHidDesc.DescriptorList[0].wReportLength == sizeof(g_PogoReportDesc));
}

/* ------------------------------------------------------------------------- */
/* 4. BLE PTP ring buffer: wrap, drop-oldest, concurrent stress               */
/* ------------------------------------------------------------------------- */
static void test_ble_ring_buffer_wrap_and_stress(void) {
    host_ext_init(&g_ext, PTP_MODE_PTP);

    /* Overfill 12 packets into 8-slot ring: keep newest 8 in order (5..12) */
    for (uint32_t seq = 1U; seq <= 12U; seq++) {
        POGO_BLE_PTP_INJECT p = host_ble_pkt(1, 0, 0);
        host_ble_slot(&p, 0, 0, 0x03, (uint16_t)(100U + seq), 200);
        pogo_ble_ptp_enqueue(&g_ext, &p);
        host_check_ring_invariants(&g_ext);
    }
    CHECK(g_ext.ble_ptp_count == 8U);
    CHECK(g_ext.ble_ptp_head == 4U);
    CHECK(g_ext.ble_ptp_tail == 4U);
    for (uint32_t k = 0; k < 8U; k++) {
        const POGO_BLE_PTP_INJECT *q = &g_ext.ble_ptp_q[(g_ext.ble_ptp_head + k) % 8U];
        CHECK(q->report_id == RID_BLE_PTP_INJECT);
        CHECK(q->slots[0].x == (uint16_t)(100U + 5U + k));
    }

    pogo_drain_ble_ptp(&g_ext);
    CHECK(host_qcount(&g_ext) == 8U);
    for (uint32_t k = 0; k < 8U; k++) {
        POGO_PTP_REPORT r = host_pop_ptp(&g_ext);
        CHECK(r.contact_count == 1U);
        CHECK(r.contacts[0].contact_id == 0U);
        CHECK(r.contacts[0].flags == 0x03U);
        CHECK(r.contacts[0].x == (uint16_t)(100U + 5U + k));
        CHECK(r.contacts[0].y == 200U);
    }
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.ble_ptp_count == 0U);
    CHECK(g_ext.ble_ptp_head == g_ext.ble_ptp_tail);
    CHECK(g_ext.pad_count == 1U);
    CHECK(g_ext.pad_reports == 8U);
    host_check_ring_invariants(&g_ext);

    /* Repeated wrap-around enqueue/drain cycles */
    uint16_t next_x = 105U;
    for (int cycle = 0; cycle < 40; cycle++) {
        uint32_t adds = (uint32_t)((cycle % 8) + 1);
        for (uint32_t j = 0; j < adds; j++) {
            next_x++;
            if (next_x > 2700U) next_x = 105U;
            POGO_BLE_PTP_INJECT p = host_ble_pkt(1, 0, 0);
            host_ble_slot(&p, 0, 0, 0x03, next_x, 300);
            pogo_ble_ptp_enqueue(&g_ext, &p);
            host_check_ring_invariants(&g_ext);
        }
        pogo_drain_ble_ptp(&g_ext);
        CHECK(host_qcount(&g_ext) == adds);
        uint16_t expect_x = (uint16_t)(next_x - adds + 1U);
        for (uint32_t j = 0; j < adds; j++) {
            POGO_PTP_REPORT r = host_pop_ptp(&g_ext);
            CHECK(r.contact_count == 1U);
            CHECK(r.contacts[0].x == (uint16_t)(expect_x + j));
        }
        CHECK(g_ext.ble_ptp_count == 0U);
        host_check_ring_invariants(&g_ext);
    }
}

/* Producer thread used by the concurrent ring stress test */
typedef struct {
    POGO_EXT *ext;
    int count;
} ProdArg;
static ProdArg g_prod_arg;

static void *ble_producer_thread(void *arg) {
    ProdArg *pa = (ProdArg *)arg;
    for (int seq = 0; seq < pa->count; seq++) {
        POGO_BLE_PTP_INJECT p;
        memset(&p, 0, sizeof(p));
        p.report_id = RID_BLE_PTP_INJECT;
        p.count = 1;
        p.slots[0].id = 0;
        p.slots[0].flags = 0x03;
        p.slots[0].x = (uint16_t)(100 + (seq % 150) * 16);
        p.slots[0].y = (uint16_t)(100 + (seq / 150) * 10);
        pogo_ble_ptp_enqueue(pa->ext, &p);
        if ((seq & 31) == 0) sched_yield();
    }
    __atomic_store_n(&g_prod_done, 1, __ATOMIC_RELEASE);
    return NULL;
}

static BOOLEAN host_ble_ring_empty(POGO_EXT *ext) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&ext->ble_ptp_lock);
    BOOLEAN empty = (ext->ble_ptp_count == 0U) ? TRUE : FALSE;
    KeReleaseSpinLock(&ext->ble_ptp_lock, irql);
    return empty;
}

static void test_ble_ring_concurrent_stress(void) {
    host_ext_init(&g_ext, PTP_MODE_PTP);
    const int N = 20000;
    g_prod_arg.ext = &g_ext;
    g_prod_arg.count = N;
    __atomic_store_n(&g_prod_done, 0, __ATOMIC_RELEASE);
    pthread_t th;
    CHECK(pthread_create(&th, NULL, ble_producer_thread, &g_prod_arg) == 0);

    int last_seq = -1;
    long emitted = 0;
    for (;;) {
        pogo_drain_ble_ptp(&g_ext);
        uint8_t buf[64];
        uint8_t len = 0;
        while (host_pop(&g_ext, buf, &len)) {
            CHECK(len == sizeof(POGO_PTP_REPORT));
            CHECK(buf[0] == RID_PTP);
            POGO_PTP_REPORT r;
            memset(&r, 0, sizeof(r));
            memcpy(&r, buf, sizeof(r));
            CHECK(r.contact_count == 1U);
            CHECK(r.contacts[0].flags == 0x03U);
            CHECK(r.contacts[0].contact_id == 0U);
            CHECK(r.contacts[0].x >= 100U && r.contacts[0].x <= 2484U);
            CHECK(r.contacts[0].y >= 100U && r.contacts[0].y <= 1430U);
            CHECK(((r.contacts[0].x - 100U) % 16U) == 0U);
            CHECK(((r.contacts[0].y - 100U) % 10U) == 0U);
            int low = ((int)r.contacts[0].x - 100) / 16;
            int high = ((int)r.contacts[0].y - 100) / 10;
            int seq = high * 150 + low;
            CHECK(seq > last_seq);
            CHECK(seq >= 0 && seq < N);
            last_seq = seq;
            emitted++;
        }
        if (__atomic_load_n(&g_prod_done, __ATOMIC_ACQUIRE) != 0 &&
            host_ble_ring_empty(&g_ext)) {
            break;
        }
        sched_yield();
    }
    CHECK(pthread_join(th, NULL) == 0);
    CHECK(emitted > 0 && emitted <= N);
    CHECK(last_seq == N - 1);
    CHECK(g_ext.ble_ptp_count == 0U);
    host_check_ring_invariants(&g_ext);
    CHECK(g_ext.pad_count == 1U);
    int final_low = (N - 1) % 150;
    int final_high = (N - 1) / 150;
    CHECK(g_ext.pad_active[0].x == (uint16_t)(100 + final_low * 16));
    CHECK(g_ext.pad_active[0].y == (uint16_t)(100 + final_high * 10));
}

/* ------------------------------------------------------------------------- */
/* 5. BLE multi-finger lift transition 2 -> 1 -> 0 + idle frame               */
/* ------------------------------------------------------------------------- */
static void test_ble_multifinger_lift_and_idle(void) {
    host_ext_init(&g_ext, PTP_MODE_PTP);

    POGO_BLE_PTP_INJECT p = host_ble_pkt(2, 0, 0);
    host_ble_slot(&p, 0, 0, 0x03, 100, 200);
    host_ble_slot(&p, 1, 1, 0x03, 300, 400);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    POGO_PTP_REPORT r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.buttons == 0U);
    CHECK(r.contacts[0].flags == 0x03U && r.contacts[0].contact_id == 0U &&
          r.contacts[0].x == 100U && r.contacts[0].y == 200U);
    CHECK(r.contacts[1].flags == 0x03U && r.contacts[1].contact_id == 1U &&
          r.contacts[1].x == 300U && r.contacts[1].y == 400U);
    CHECK(g_ext.pad_count == 2U);

    /* 2 fingers -> 1 finger: id1 must appear once more as Confidence=1 Tip=0 */
    POGO_BLE_PTP_INJECT p1 = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p1, 0, 0, 0x03, 110, 210);
    host_ble_inject(&g_ext, &p1);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].flags == 0x03U && r.contacts[0].contact_id == 0U &&
          r.contacts[0].x == 110U && r.contacts[0].y == 210U);
    CHECK(r.contacts[1].flags == 0x01U); /* Confidence=1, Tip=0 lift */
    CHECK(r.contacts[1].contact_id == 1U);
    CHECK(r.contacts[1].x == 300U && r.contacts[1].y == 400U);
    CHECK(g_ext.pad_count == 1U);
    CHECK(g_ext.pad_active[0].id == 0U && g_ext.pad_active[0].x == 110U);

    /* 1 finger -> 0 fingers: lift frame followed by idle zero-contact frame */
    POGO_BLE_PTP_INJECT p0 = host_ble_pkt(0, 0, 0);
    host_ble_inject(&g_ext, &p0);
    CHECK(host_qcount(&g_ext) == 2U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U);
    CHECK(r.contacts[0].flags == 0x01U);
    CHECK(r.contacts[0].contact_id == 0U);
    CHECK(r.contacts[0].x == 110U && r.contacts[0].y == 210U);
    POGO_PTP_REPORT idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U);
    CHECK(idle.buttons == 0U);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 0U);
    CHECK(g_ext.pad_buttons == 0U);

    /* Repeated 0-finger packet is idle and emits nothing */
    uint32_t before = g_ext.pad_reports;
    host_ble_inject(&g_ext, &p0);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_reports == before);

    /* 2 fingers -> 0 fingers: both fingers lifted + idle frame */
    p = host_ble_pkt(2, 0, 0);
    host_ble_slot(&p, 0, 2, 0x03, 500, 600);
    host_ble_slot(&p, 1, 3, 0x03, 700, 800);
    host_ble_inject(&g_ext, &p);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    host_clear_reports(&g_ext);
    host_ble_inject(&g_ext, &p0);
    CHECK(host_qcount(&g_ext) == 2U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].flags == 0x01U && r.contacts[0].contact_id == 2U &&
          r.contacts[0].x == 500U && r.contacts[0].y == 600U);
    CHECK(r.contacts[1].flags == 0x01U && r.contacts[1].contact_id == 3U &&
          r.contacts[1].x == 700U && r.contacts[1].y == 800U);
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U);
    CHECK(g_ext.pad_count == 0U);

    /* flags bit0 lift_all with active contacts + button held */
    p = host_ble_pkt(2, 1, 0);
    host_ble_slot(&p, 0, 4, 0x03, 910, 920);
    host_ble_slot(&p, 1, 5, 0x03, 930, 940);
    host_ble_inject(&g_ext, &p);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U && r.buttons == 1U);
    POGO_BLE_PTP_INJECT lift = host_ble_pkt(2, 1, 1);
    host_ble_slot(&lift, 0, 9, 0x03, 11, 22); /* must be ignored on lift_all */
    host_ble_slot(&lift, 1, 8, 0x03, 33, 44);
    host_ble_inject(&g_ext, &lift);
    CHECK(host_qcount(&g_ext) == 2U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.buttons == 0U); /* keep_btn=0 on BLE lift_all */
    CHECK(r.contacts[0].flags == 0x01U && r.contacts[0].contact_id == 4U &&
          r.contacts[0].x == 910U && r.contacts[0].y == 920U);
    CHECK(r.contacts[1].flags == 0x01U && r.contacts[1].contact_id == 5U &&
          r.contacts[1].x == 930U && r.contacts[1].y == 940U);
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 0U);
    CHECK(g_ext.pad_count == 0U && g_ext.pad_buttons == 0U);

    /* Idempotent lift_all when already idle -> no reports */
    before = g_ext.pad_reports;
    host_ble_inject(&g_ext, &lift);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_reports == before);

    /* flags bit1 only is NOT lift_all; slot still processed normally */
    p = host_ble_pkt(1, 0, 0x02U);
    host_ble_slot(&p, 0, 6, 0x03, 123, 456);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U && r.contacts[0].contact_id == 6U &&
          r.contacts[0].x == 123U && r.contacts[0].y == 456U);

    /* pogo_pad_lift_all(keep_btn=1) keeps ClickPad bit set in lift + idle */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    p = host_ble_pkt(1, 1, 0);
    host_ble_slot(&p, 0, 2, 0x03, 700, 800);
    host_ble_inject(&g_ext, &p);
    r = host_pop_ptp(&g_ext);
    CHECK(r.buttons == 1U);
    pogo_pad_lift_all(&g_ext, 1);
    CHECK(host_qcount(&g_ext) == 2U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U && r.buttons == 1U &&
          r.contacts[0].flags == 0x01U && r.contacts[0].contact_id == 2U);
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 1U);
    CHECK(g_ext.pad_count == 0U && g_ext.pad_buttons == 1U);
}

/* ------------------------------------------------------------------------- */
/* 6. BLE bounds checking, dedupe, count clamp                                */
/* ------------------------------------------------------------------------- */
static void test_ble_bounds_and_dedupe(void) {
    host_ext_init(&g_ext, PTP_MODE_PTP);

    /* x > 2764 rejected */
    POGO_BLE_PTP_INJECT p = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p, 0, 3, 0x03, PTP_RAW_MAX_X + 1U, 100);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 0U);

    /* y > 1630 rejected */
    p = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p, 0, 3, 0x03, 100, PTP_RAW_MAX_Y + 1U);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 0U);

    /* Exact boundary values accepted */
    p = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p, 0, 3, 0x03, PTP_RAW_MAX_X, PTP_RAW_MAX_Y);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    POGO_PTP_REPORT r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U);
    CHECK(r.contacts[0].contact_id == 3U);
    CHECK(r.contacts[0].x == PTP_RAW_MAX_X && r.contacts[0].y == PTP_RAW_MAX_Y);
    host_ble_inject_simple(&g_ext, 0, 0, 0);
    host_clear_reports(&g_ext);

    /* TipSwitch bit clear -> slot ignored */
    p = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p, 0, 4, 0x01, 500, 600); /* Confidence only, Tip=0 */
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 0U);

    /* Duplicate slot id: first valid slot wins */
    p = host_ble_pkt(2, 0, 0);
    host_ble_slot(&p, 0, 4, 0x03, 100, 100);
    host_ble_slot(&p, 1, 4, 0x03, 200, 200);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U);
    CHECK(r.contacts[0].contact_id == 4U);
    CHECK(r.contacts[0].x == 100U && r.contacts[0].y == 100U);
    host_ble_inject_simple(&g_ext, 0, 0, 0);
    host_clear_reports(&g_ext);

    /* Duplicate via id & 0x0F mask (ids 0x02 and 0x12 collide) */
    p = host_ble_pkt(2, 0, 0);
    host_ble_slot(&p, 0, 0x02, 0x03, 300, 300);
    host_ble_slot(&p, 1, 0x12, 0x03, 400, 400);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U && r.contacts[0].contact_id == 0x02U &&
          r.contacts[0].x == 300U);
    host_ble_inject_simple(&g_ext, 0, 0, 0);
    host_clear_reports(&g_ext);

    /* count > 5 clamped to PTP_MAX_CONTACTS without OOB */
    p = host_ble_pkt(0xFFU, 0, 0);
    for (unsigned k = 0; k < PTP_MAX_CONTACTS; k++) {
        host_ble_slot(&p, k, (uint8_t)k, 0x03, (uint16_t)(10U + k * 10U), 50);
    }
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 5U);
    for (unsigned k = 0; k < 5U; k++) {
        CHECK(r.contacts[k].contact_id == k);
        CHECK(r.contacts[k].x == 10U + k * 10U);
        CHECK(r.contacts[k].flags == 0x03U);
    }
    host_ble_inject_simple(&g_ext, 0, 0, 0);
    host_clear_reports(&g_ext);

    p = host_ble_pkt(7, 0, 0);
    for (unsigned k = 0; k < PTP_MAX_CONTACTS; k++) {
        host_ble_slot(&p, k, (uint8_t)(10U + k), 0x03, (uint16_t)(100U + k), 60);
    }
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 5U);
    host_ble_inject_simple(&g_ext, 0, 0, 0);
    host_clear_reports(&g_ext);

    /* Mixed valid + invalid slots: only valid ones emitted */
    p = host_ble_pkt(3, 0, 0);
    host_ble_slot(&p, 0, 0, 0x03, 150, 150);
    host_ble_slot(&p, 1, 1, 0x03, PTP_RAW_MAX_X + 10U, 150);
    host_ble_slot(&p, 2, 2, 0x03, 250, 250);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].contact_id == 0U && r.contacts[0].x == 150U);
    CHECK(r.contacts[1].contact_id == 2U && r.contacts[1].x == 250U);

    /* count=0 lifts the 2 active contacts (lift + idle), then stays silent */
    host_ble_inject_simple(&g_ext, 0, 0, 0);
    CHECK(host_qcount(&g_ext) == 2U);
    host_clear_reports(&g_ext);
    host_ble_inject_simple(&g_ext, 0, 0, 0);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 0U);
}

/* ------------------------------------------------------------------------- */
/* 7. Buttons bit0/bit1 in PTP mode and Mouse fallback mode                   */
/* ------------------------------------------------------------------------- */
static void test_ble_buttons_ptp_and_mouse(void) {
    host_ext_init(&g_ext, PTP_MODE_PTP);

    /* PTP mode: button-only frames emit report even with 0 contacts */
    POGO_BLE_PTP_INJECT p = host_ble_pkt(0, 0x01, 0);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    POGO_PTP_REPORT r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 0U && r.buttons == 1U);
    CHECK(g_ext.pad_buttons == 1U);

    /* Same state again -> no duplicate report */
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 0U);

    /* Bit0 release -> buttons=0 frame */
    host_ble_inject_simple(&g_ext, 0, 0x00, 0);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 0U && r.buttons == 0U);

    /* PTP mode bit1 (Right) maps to ClickPad button bit0=1 */
    host_ble_inject_simple(&g_ext, 0, 0x02, 0);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 0U && r.buttons == 1U);
    CHECK(g_ext.pad_buttons == 1U);

    /* bit0+bit1 (0x03) stays pressed=1, no new report */
    host_ble_inject_simple(&g_ext, 0, 0x03, 0);
    CHECK(host_qcount(&g_ext) == 0U);

    /* Upper bits masked; 0xFC has no low bits -> releases button */
    host_ble_inject_simple(&g_ext, 0, 0xFC, 0);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.buttons == 0U);
    host_ble_inject_simple(&g_ext, 0, 0xFD, 0); /* bit0 + upper */
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.buttons == 1U);
    host_ble_inject_simple(&g_ext, 0, 0x00, 0);
    host_clear_reports(&g_ext);

    /* Mouse fallback mode */
    host_ext_init(&g_ext, PTP_MODE_MOUSE);

    /* bit0 -> left button (1) */
    host_ble_inject_simple(&g_ext, 0, 0x01, 0);
    CHECK(host_qcount(&g_ext) == 1U);
    POGO_MOUSE_REPORT m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 1U && m.dx == 0 && m.dy == 0 && m.wheel == 0);
    CHECK(g_ext.pad_buttons == 1U);

    /* release */
    host_ble_inject_simple(&g_ext, 0, 0x00, 0);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 0U && m.dx == 0 && m.dy == 0);

    /* bit1 -> right button (2) with single finger first sample (no movement) */
    p = host_ble_pkt(1, 0x02, 0);
    host_ble_slot(&p, 0, 0, 0x03, 100, 200);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 2U && m.dx == 0 && m.dy == 0);
    CHECK(g_ext.pad_buttons == 2U);
    CHECK(g_ext.mouse_have_prev == TRUE);

    /* delta 10,10 -> accumulator /2 yields 5,5 */
    p = host_ble_pkt(1, 0x02, 0);
    host_ble_slot(&p, 0, 0, 0x03, 110, 210);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 2U && m.dx == 5 && m.dy == 5);
    CHECK(g_ext.mouse_acc_x == 0 && g_ext.mouse_acc_y == 0);

    /* Fractional delta: +1,+1 stored, next +1,+1 emits +1,+1 */
    p = host_ble_pkt(1, 0x02, 0);
    host_ble_slot(&p, 0, 0, 0x03, 111, 211);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.mouse_acc_x == 1 && g_ext.mouse_acc_y == 1);
    p = host_ble_pkt(1, 0x02, 0);
    host_ble_slot(&p, 0, 0, 0x03, 112, 212);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.dx == 1 && m.dy == 1);
    CHECK(g_ext.mouse_acc_x == 0 && g_ext.mouse_acc_y == 0);

    /* Release button */
    host_ble_inject_simple(&g_ext, 0, 0x00, 0);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 0U);

    /* Two-finger press with bit0 becomes right-click (2) in mouse mode */
    p = host_ble_pkt(2, 0x01, 0);
    host_ble_slot(&p, 0, 0, 0x03, 300, 400);
    host_ble_slot(&p, 1, 1, 0x03, 500, 600);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 2U && m.dx == 0 && m.dy == 0);
    CHECK(g_ext.pad_buttons == 2U);
    CHECK(g_ext.pad_count == 2U);
    CHECK(g_ext.mouse_have_prev == FALSE);

    /* Lift-all in mouse mode releases right button with 0 delta */
    host_clear_reports(&g_ext);
    pogo_pad_lift_all(&g_ext, 0);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 0U && m.dx == 0 && m.dy == 0);
    CHECK(g_ext.pad_count == 0U && g_ext.pad_buttons == 0U);

    /* bits 0+1 together in mouse mode -> right button (2) */
    host_ble_inject_simple(&g_ext, 0, 0x03, 0);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 2U);
}

/* ------------------------------------------------------------------------- */
/* 8. Clean lift-all triggers: PogoAttached 0->1, HallClosed 1, flags bit0    */
/* ------------------------------------------------------------------------- */
static void test_ble_lift_all_triggers(void) {
    /* --- A. PogoAttached 0 -> 1 via pogo_state_set_attached() ------------ */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    CHECK(g_ext.state.PogoAttached == 0U);
    CHECK(g_ext.state.SlateMode == 0U);
    CHECK(g_ext.state.AttachSeq == 0U);

    POGO_BLE_PTP_INJECT p = host_ble_pkt(2, 0, 0);
    host_ble_slot(&p, 0, 0, 0x03, 100, 200);
    host_ble_slot(&p, 1, 1, 0x03, 300, 400);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    (void)host_pop_ptp(&g_ext);
    CHECK(g_ext.pad_count == 2U);

    pogo_state_set_attached(&g_ext, TRUE);
    CHECK(g_ext.state.PogoAttached == 1U);
    CHECK(g_ext.state.SlateMode == 1U);
    CHECK(g_ext.state.AttachSeq == 1U);
    CHECK(g_ext.slate_mode == TRUE);
    CHECK(g_ext.pad_count == 0U);
    CHECK(g_ext.pad_buttons == 0U);
    CHECK(host_qcount(&g_ext) == 3U);

    /* Clean lift frame: both fingers Confidence=1 Tip=0 with old coords */
    POGO_PTP_REPORT r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].flags == 0x01U && r.contacts[0].contact_id == 0U &&
          r.contacts[0].x == 100U && r.contacts[0].y == 200U);
    CHECK(r.contacts[1].flags == 0x01U && r.contacts[1].contact_id == 1U &&
          r.contacts[1].x == 300U && r.contacts[1].y == 400U);
    /* Followed by zero-contact idle frame */
    POGO_PTP_REPORT idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 0U);
    /* And Slate Mode 0xCC/0xCD report */
    POGO_SLATE_REPORT s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x03U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* While PogoAttached==1, BLE inject packets are discarded and must NOT
     * disturb live Pogo UART touchpad contacts. */
    g_ext.pad_active[0].id = 5U;
    g_ext.pad_active[0].x = 555U;
    g_ext.pad_active[0].y = 666U;
    g_ext.pad_count = 1U;
    host_clear_reports(&g_ext);
    p = host_ble_pkt(1, 0x01, 0);
    host_ble_slot(&p, 0, 2, 0x03, 100, 100);
    host_ble_inject(&g_ext, &p);
    host_ble_inject_simple(&g_ext, 0, 0, 1);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 1U && g_ext.pad_active[0].id == 5U);

    /* Transition 1 -> 0 emits Slate 0x00 and bumps AttachSeq */
    pogo_state_set_attached(&g_ext, FALSE);
    CHECK(g_ext.state.PogoAttached == 0U);
    CHECK(g_ext.state.SlateMode == 0U);
    CHECK(g_ext.state.AttachSeq == 2U);
    CHECK(host_qcount(&g_ext) == 1U);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x00U);

    /* Repeated same-state call emits report but does not bump AttachSeq */
    pogo_state_set_attached(&g_ext, FALSE);
    CHECK(g_ext.state.AttachSeq == 2U);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x00U);

    /* --- B. PogoAttached 0 -> 1 via pogo_mark_attached() (UART path) ----- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    p = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p, 0, 0, 0x03, 150, 250);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 1U);
    (void)host_pop_ptp(&g_ext);
    CHECK(g_ext.pad_count == 1U);
    g_ext.host_mac_valid = TRUE;
    g_ext.sync2f_raw_logged = TRUE;
    g_ext.touchpad_disabled = 1;
    g_ext.indicator_state = 0x55;

    pogo_mark_attached(&g_ext);
    CHECK(g_ext.attached == TRUE);
    CHECK(g_ext.state.PogoAttached == 1U);
    CHECK(g_ext.state.SlateMode == 1U);
    CHECK(g_ext.state.AttachSeq == 1U);
    CHECK(g_ext.pad_count == 0U);
    CHECK(g_ext.pad_buttons == 0U);
    CHECK(g_ext.touchpad_disabled == 0);
    CHECK(g_ext.indicator_state == -1);
    CHECK(!g_ext.sync2f_raw_logged);
    CHECK(!g_ext.host_mac_valid);
    CHECK(host_qcount(&g_ext) == 3U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U && r.contacts[0].flags == 0x01U &&
          r.contacts[0].contact_id == 0U && r.contacts[0].x == 150U &&
          r.contacts[0].y == 250U);
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x03U);

    /* --- C. HallClosed becomes 1 (worker sequence: state_set_hall + release_all) */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    p = host_ble_pkt(2, 0, 0);
    host_ble_slot(&p, 0, 0, 0x03, 100, 200);
    host_ble_slot(&p, 1, 1, 0x03, 300, 400);
    host_ble_inject(&g_ext, &p);
    (void)host_pop_ptp(&g_ext);
    CHECK(g_ext.pad_count == 2U);
    host_clear_reports(&g_ext);

    g_ext.last_keys[0] = 0x02U;
    g_ext.last_keys[2] = 0x04U;
    g_ext.back_as_esc = TRUE;
    g_ext.active_consumer = 0x00E9U;
    g_ext.hall_cb = (PCALLBACK_OBJECT)&g_fake_cb;
    g_notify_count = 0;
    g_notify_arg1 = NULL;
    g_ext.hall_closed = TRUE;
    pogo_state_set_hall(&g_ext, TRUE);
    CHECK(g_ext.state.HallClosed == 1U);
    CHECK(g_notify_count == 1);
    CHECK((ULONG_PTR)g_notify_arg1 == 1U);
    pogo_release_all(&g_ext);
    CHECK(g_ext.pad_count == 0U);
    CHECK(g_ext.pad_buttons == 0U);
    CHECK(g_ext.back_as_esc == FALSE);
    CHECK(g_ext.active_consumer == 0U);
    for (int i = 0; i < 8; i++) CHECK(g_ext.last_keys[i] == 0U);
    CHECK(host_qcount(&g_ext) == 4U);

    /* 1) Keyboard all-keys-released report */
    uint8_t buf[64];
    uint8_t len = 0;
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_KBD_REPORT));
    CHECK(buf[0] == RID_KBD);
    for (size_t i = 1; i < len; i++) CHECK(buf[i] == 0U);
    /* 2) Consumer release (usage 0) */
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_CONSUMER_REPORT));
    CHECK(buf[0] == RID_CONSUMER);
    CHECK(buf[1] == 0U && buf[2] == 0U);
    /* 3) PTP lift frame with both contacts */
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].flags == 0x01U && r.contacts[0].contact_id == 0U &&
          r.contacts[0].x == 100U && r.contacts[0].y == 200U);
    CHECK(r.contacts[1].flags == 0x01U && r.contacts[1].contact_id == 1U &&
          r.contacts[1].x == 300U && r.contacts[1].y == 400U);
    /* 4) PTP idle zero-contact frame */
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 0U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* While HallClosed, BLE inject packets discarded */
    p = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p, 0, 3, 0x03, 100, 100);
    host_ble_inject(&g_ext, &p);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 0U);
    /* Hall open notification arg 0 */
    g_ext.hall_closed = FALSE;
    pogo_state_set_hall(&g_ext, FALSE);
    CHECK(g_ext.state.HallClosed == 0U);
    CHECK(g_notify_count == 2);
    CHECK((ULONG_PTR)g_notify_arg1 == 0U);

    /* --- D. pkt.flags & 1 lift_all --------------------------------------- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    p = host_ble_pkt(2, 0, 0);
    host_ble_slot(&p, 0, 2, 0x03, 500, 600);
    host_ble_slot(&p, 1, 3, 0x03, 700, 800);
    host_ble_inject(&g_ext, &p);
    (void)host_pop_ptp(&g_ext);
    host_clear_reports(&g_ext);
    POGO_BLE_PTP_INJECT lift = host_ble_pkt(0, 0, 0x01U);
    host_ble_inject(&g_ext, &lift);
    CHECK(host_qcount(&g_ext) == 2U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].flags == 0x01U && r.contacts[0].contact_id == 2U &&
          r.contacts[0].x == 500U && r.contacts[0].y == 600U);
    CHECK(r.contacts[1].flags == 0x01U && r.contacts[1].contact_id == 3U &&
          r.contacts[1].x == 700U && r.contacts[1].y == 800U);
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 0U);
    CHECK(g_ext.pad_count == 0U);
    /* Idempotent repeat */
    host_ble_inject(&g_ext, &lift);
    CHECK(host_qcount(&g_ext) == 0U);

    /* flags bit0 combined with high bits (0x81) still lifts all */
    p = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p, 0, 7, 0x03, 400, 400);
    host_ble_inject(&g_ext, &p);
    (void)host_pop_ptp(&g_ext);
    host_clear_reports(&g_ext);
    host_ble_inject_simple(&g_ext, 0, 0, 0x81U);
    CHECK(host_qcount(&g_ext) == 2U);
    (void)host_pop_ptp(&g_ext);
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U);
    CHECK(g_ext.pad_count == 0U);
}

/* ------------------------------------------------------------------------- */
/* 9. Slate Mode (0xCC / 0xCD, Report ID 10) transitions                      */
/* ------------------------------------------------------------------------- */
static void test_slate_mode_transitions(void) {
    /* Direct emit helper */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    pogo_emit_slate_report(&g_ext, TRUE);
    POGO_SLATE_REPORT s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x03U); /* bit0 0xCC Laptop + bit1 0xCD Docked */
    pogo_emit_slate_report(&g_ext, FALSE);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x00U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* Boot snapshot attached=TRUE */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    g_ext.state.SlateMode = 0U;
    g_ext.state.HallClosed = 1U;
    pogo_slate_boot_snapshot(&g_ext, TRUE);
    CHECK(g_ext.state.PogoAttached == 1U);
    CHECK(g_ext.state.SlateMode == 1U);
    CHECK(g_ext.state.HallClosed == 0U);
    CHECK(g_ext.state.KeyboardBattery == POGO_BATT_UNKNOWN);
    CHECK(g_ext.state.AttachSeq == 1U);
    CHECK(g_ext.slate_mode == TRUE);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x03U);

    /* Boot snapshot attached=FALSE */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    pogo_slate_boot_snapshot(&g_ext, FALSE);
    CHECK(g_ext.state.PogoAttached == 0U);
    CHECK(g_ext.state.SlateMode == 0U);
    CHECK(g_ext.state.AttachSeq == 0U);
    CHECK(g_ext.slate_mode == FALSE);
    CHECK(g_ext.state.KeyboardBattery == POGO_BATT_UNKNOWN);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x00U);

    /* Attach/detach edge sequence via pogo_state_set_attached: 0->1->1->0 */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    pogo_state_set_attached(&g_ext, TRUE);
    CHECK(g_ext.state.AttachSeq == 1U);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x03U);
    pogo_state_set_attached(&g_ext, TRUE); /* no edge */
    CHECK(g_ext.state.AttachSeq == 1U);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x03U);
    pogo_state_set_attached(&g_ext, FALSE);
    CHECK(g_ext.state.AttachSeq == 2U);
    s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x00U);
    CHECK(host_qcount(&g_ext) == 0U);
}

/* ------------------------------------------------------------------------- */
/* 10. HID minidriver IOCTLs: RID 11 inject + features + descriptors          */
/* ------------------------------------------------------------------------- */
typedef struct {
    HID_DEVICE_EXTENSION hde;
    POGO_EXT ext;
} HostDeviceBundle;

static HostDeviceBundle g_devbundle;
static DEVICE_OBJECT g_devobj;
static IRP g_irp;
static IO_STACK_LOCATION g_stack;

static NTSTATUS host_ioctl(ULONG code, PVOID buf, ULONG out_len) {
    memset(&g_irp, 0, sizeof(g_irp));
    memset(&g_stack, 0, sizeof(g_stack));
    g_stack.Parameters.DeviceIoControl.IoControlCode = code;
    g_stack.Parameters.DeviceIoControl.OutputBufferLength = out_len;
    g_irp.Tail.CurrentStackLocation = &g_stack;
    g_irp.UserBuffer = buf;
    g_irp.IoStatus.Status = (NTSTATUS)0x7FFFFFFF;
    g_irp.IoStatus.Information = 0;
    return PogoInternalIoctl(&g_devobj, &g_irp);
}

static void test_ioctl_ble_inject_and_features(void) {
    memset(&g_devbundle, 0, sizeof(g_devbundle));
    host_ext_init(&g_devbundle.ext, PTP_MODE_PTP);
    g_devbundle.hde.MiniDeviceExtension = &g_devbundle.ext;
    memset(&g_devobj, 0, sizeof(g_devobj));
    g_devobj.DeviceExtension = &g_devbundle.hde;

    /* --- RID 11 via IOCTL_HID_WRITE_REPORT --- */
    _Alignas(16) uint8_t inject_buf[sizeof(POGO_BLE_PTP_INJECT)];
    memset(inject_buf, 0, sizeof(inject_buf));
    POGO_BLE_PTP_INJECT pkt = host_ble_pkt(1, 0x01, 0);
    host_ble_slot(&pkt, 0, 7, 0x03, 123, 456);
    memcpy(inject_buf, &pkt, sizeof(pkt));
    HID_XFER_PACKET xfer;
    xfer.reportBuffer = inject_buf;
    xfer.reportBufferLen = (ULONG)sizeof(inject_buf);
    xfer.reportId = RID_BLE_PTP_INJECT;
    NTSTATUS st = host_ioctl(IOCTL_HID_WRITE_REPORT, &xfer, 0);
    CHECK(st == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Status == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Information == sizeof(POGO_BLE_PTP_INJECT));
    CHECK(g_devbundle.ext.ble_ptp_count == 1U);
    CHECK(g_devbundle.ext.ble_ptp_q[0].count == 1U);
    CHECK(g_devbundle.ext.ble_ptp_q[0].buttons == 0x01U);
    CHECK(g_devbundle.ext.ble_ptp_q[0].slots[0].id == 7U);
    CHECK(g_devbundle.ext.ble_ptp_q[0].slots[0].x == 123U);

    /* Drain and verify report comes out of RID 3 PTP path */
    pogo_drain_ble_ptp(&g_devbundle.ext);
    CHECK(host_qcount(&g_devbundle.ext) == 1U);
    POGO_PTP_REPORT pr = host_pop_ptp(&g_devbundle.ext);
    CHECK(pr.contact_count == 1U && pr.buttons == 1U);
    CHECK(pr.contacts[0].contact_id == 7U && pr.contacts[0].x == 123U &&
          pr.contacts[0].y == 456U);

    /* Same via IOCTL_HID_SET_OUTPUT_REPORT */
    st = host_ioctl(IOCTL_HID_SET_OUTPUT_REPORT, &xfer, 0);
    CHECK(st == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Information == sizeof(POGO_BLE_PTP_INJECT));
    CHECK(g_devbundle.ext.ble_ptp_count == 1U);
    pogo_drain_ble_ptp(&g_devbundle.ext);
    CHECK(host_qcount(&g_devbundle.ext) == 1U);
    host_clear_reports(&g_devbundle.ext);

    /* Short buffer rejected, nothing enqueued */
    xfer.reportBufferLen = (ULONG)sizeof(POGO_BLE_PTP_INJECT) - 1U;
    st = host_ioctl(IOCTL_HID_WRITE_REPORT, &xfer, 0);
    CHECK(st == STATUS_INVALID_PARAMETER);
    CHECK(g_irp.IoStatus.Status == STATUS_INVALID_PARAMETER);
    CHECK(g_irp.IoStatus.Information == 0);
    CHECK(g_devbundle.ext.ble_ptp_count == 0U);
    /* NULL reportBuffer rejected */
    xfer.reportBuffer = NULL;
    xfer.reportBufferLen = (ULONG)sizeof(POGO_BLE_PTP_INJECT);
    st = host_ioctl(IOCTL_HID_WRITE_REPORT, &xfer, 0);
    CHECK(st == STATUS_INVALID_PARAMETER);
    /* NULL xfer rejected */
    st = host_ioctl(IOCTL_HID_WRITE_REPORT, NULL, 0);
    CHECK(st == STATUS_INVALID_PARAMETER);

    /* Report ID 1 write goes to Keyboard LED path, not BLE inject */
    _Alignas(16) uint8_t led_buf[2] = { RID_KBD, 0x02U };
    xfer.reportBuffer = led_buf;
    xfer.reportBufferLen = 2U;
    xfer.reportId = RID_KBD;
    st = host_ioctl(IOCTL_HID_WRITE_REPORT, &xfer, 0);
    CHECK(st == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Information == 2U);
    CHECK(g_devbundle.ext.led_caps_want == 1U);
    CHECK(g_devbundle.ext.led_pending == 1);
    CHECK(g_devbundle.ext.ble_ptp_count == 0U);
    led_buf[1] = 0x00U;
    st = host_ioctl(IOCTL_HID_WRITE_REPORT, &xfer, 0);
    CHECK(st == STATUS_SUCCESS);
    CHECK(g_devbundle.ext.led_caps_want == 0U);

    /* --- GET_FEATURE --- */
    _Alignas(16) uint8_t feat[300];
    memset(feat, 0, sizeof(feat));
    xfer.reportBuffer = feat;
    xfer.reportBufferLen = 4U;
    xfer.reportId = RID_PTP_CAPS;
    st = host_ioctl(IOCTL_HID_GET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && g_irp.IoStatus.Information == 2U);
    CHECK(feat[0] == RID_PTP_CAPS && feat[1] == PTP_MAX_CONTACTS);

    xfer.reportBufferLen = 2U;
    xfer.reportId = RID_PTP_SEL;
    st = host_ioctl(IOCTL_HID_GET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && feat[0] == RID_PTP_SEL && feat[1] == 3U);

    xfer.reportId = RID_PTP_MODE;
    st = host_ioctl(IOCTL_HID_GET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && feat[0] == RID_PTP_MODE && feat[1] == 3U);

    xfer.reportId = RID_PTP_THQA;
    xfer.reportBufferLen = 256U;
    st = host_ioctl(IOCTL_HID_GET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_BUFFER_TOO_SMALL);
    xfer.reportBufferLen = 257U;
    st = host_ioctl(IOCTL_HID_GET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && g_irp.IoStatus.Information == 257U);
    CHECK(feat[0] == RID_PTP_THQA);
    CHECK(memcmp(feat + 1, g_PogoThqaBlob, 256U) == 0);

    xfer.reportId = RID_SYSCTRL;
    xfer.reportBufferLen = 4U;
    st = host_ioctl(IOCTL_HID_GET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_INVALID_PARAMETER);

    /* Small reportBufferLen rejected */
    xfer.reportId = RID_PTP_CAPS;
    xfer.reportBufferLen = 1U;
    st = host_ioctl(IOCTL_HID_GET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_INVALID_PARAMETER);

    /* --- SET_FEATURE --- */
    _Alignas(16) uint8_t setbuf[2] = { RID_PTP_MODE, 0x00U };
    xfer.reportBuffer = setbuf;
    xfer.reportBufferLen = 2U;
    xfer.reportId = RID_PTP_MODE;
    st = host_ioctl(IOCTL_HID_SET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && g_irp.IoStatus.Information == 2U);
    CHECK(g_devbundle.ext.ptp_input_mode == PTP_MODE_MOUSE);
    setbuf[1] = 0x03U;
    st = host_ioctl(IOCTL_HID_SET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && g_devbundle.ext.ptp_input_mode == PTP_MODE_PTP);

    setbuf[0] = RID_PTP_SEL;
    setbuf[1] = 0xFFU;
    xfer.reportId = RID_PTP_SEL;
    st = host_ioctl(IOCTL_HID_SET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && g_devbundle.ext.ptp_selective == 0x03U);
    setbuf[1] = 0x01U;
    st = host_ioctl(IOCTL_HID_SET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && g_devbundle.ext.ptp_selective == 0x01U);
    setbuf[1] = 0x03U;
    st = host_ioctl(IOCTL_HID_SET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && g_devbundle.ext.ptp_selective == 0x03U);

    /* Unknown feature report id accepted with info=len */
    setbuf[0] = RID_SYSCTRL;
    xfer.reportId = RID_SYSCTRL;
    st = host_ioctl(IOCTL_HID_SET_FEATURE, &xfer, 0);
    CHECK(st == STATUS_SUCCESS && g_irp.IoStatus.Information == 2U);

    /* --- Device / report descriptor & attributes --- */
    _Alignas(16) uint8_t out[1024];
    memset(out, 0, sizeof(out));
    st = host_ioctl(IOCTL_HID_GET_DEVICE_DESCRIPTOR, out, (ULONG)sizeof(HID_DESCRIPTOR));
    CHECK(st == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Information == sizeof(HID_DESCRIPTOR));
    CHECK(memcmp(out, &g_PogoHidDesc, sizeof(HID_DESCRIPTOR)) == 0);
    st = host_ioctl(IOCTL_HID_GET_DEVICE_DESCRIPTOR, out, 4U);
    CHECK(st == STATUS_BUFFER_TOO_SMALL);

    st = host_ioctl(IOCTL_HID_GET_REPORT_DESCRIPTOR, out, (ULONG)sizeof(g_PogoReportDesc));
    CHECK(st == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Information == sizeof(g_PogoReportDesc));
    CHECK(memcmp(out, g_PogoReportDesc, sizeof(g_PogoReportDesc)) == 0);
    st = host_ioctl(IOCTL_HID_GET_REPORT_DESCRIPTOR, out,
                    (ULONG)sizeof(g_PogoReportDesc) - 1U);
    CHECK(st == STATUS_BUFFER_TOO_SMALL);

    HID_DEVICE_ATTRIBUTES *attr = (HID_DEVICE_ATTRIBUTES *)out;
    memset(out, 0, sizeof(out));
    st = host_ioctl(IOCTL_HID_GET_DEVICE_ATTRIBUTES, out, (ULONG)sizeof(*attr));
    CHECK(st == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Information == sizeof(*attr));
    CHECK(attr->Size == sizeof(*attr));
    CHECK(attr->VendorID == POGO_VID);
    CHECK(attr->ProductID == POGO_PID);
    CHECK(attr->VersionNumber == 0x0100U);
    st = host_ioctl(IOCTL_HID_GET_DEVICE_ATTRIBUTES, out, 4U);
    CHECK(st == STATUS_BUFFER_TOO_SMALL);

    /* --- IOCTL_HID_READ_REPORT: queued report path --- */
    host_ext_init(&g_devbundle.ext, PTP_MODE_PTP);
    POGO_BLE_PTP_INJECT p2 = host_ble_pkt(1, 0, 0);
    host_ble_slot(&p2, 0, 9, 0x03, 999, 888);
    host_ble_inject(&g_devbundle.ext, &p2);
    CHECK(host_qcount(&g_devbundle.ext) == 1U);
    _Alignas(16) uint8_t rbuf[64];
    memset(rbuf, 0, sizeof(rbuf));
    st = host_ioctl(IOCTL_HID_READ_REPORT, rbuf, (ULONG)sizeof(POGO_PTP_REPORT));
    CHECK(st == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Status == STATUS_SUCCESS);
    CHECK(g_irp.IoStatus.Information == sizeof(POGO_PTP_REPORT));
    CHECK(host_qcount(&g_devbundle.ext) == 0U);
    POGO_PTP_REPORT rr;
    memset(&rr, 0, sizeof(rr));
    memcpy(&rr, rbuf, sizeof(rr));
    CHECK(rr.report_id == RID_PTP && rr.contact_count == 1U &&
          rr.contacts[0].contact_id == 9U && rr.contacts[0].x == 999U &&
          rr.contacts[0].y == 888U);

    /* Too-small read buffer rejected before dequeue */
    st = host_ioctl(IOCTL_HID_READ_REPORT, rbuf, (ULONG)sizeof(POGO_PTP_REPORT) - 1U);
    CHECK(st == STATUS_BUFFER_TOO_SMALL);

    /* Empty queue with read slot disabled -> DEVICE_NOT_READY */
    g_devbundle.ext.read.Active = FALSE;
    st = host_ioctl(IOCTL_HID_READ_REPORT, rbuf, (ULONG)sizeof(POGO_PTP_REPORT));
    CHECK(st == STATUS_DEVICE_NOT_READY);

    /* Empty queue with read slot enabled -> PENDING, then cancel cleanly */
    g_devbundle.ext.read.Active = TRUE;
    st = host_ioctl(IOCTL_HID_READ_REPORT, rbuf, (ULONG)sizeof(POGO_PTP_REPORT));
    CHECK(st == STATUS_PENDING);
    CHECK(g_irp.IoStatus.Status == (NTSTATUS)0x7FFFFFFF);
    CHECK(g_devbundle.ext.read.Count == 1U);
    CHECK((g_irp.Tail.CurrentStackLocation->Control & 0x01U) != 0U);
    hid_stop_reads(&g_devbundle.ext.read, STATUS_CANCELLED);
    CHECK(g_devbundle.ext.read.Count == 0U);
    CHECK(g_devbundle.ext.read.Active == FALSE);
    CHECK(g_irp.IoStatus.Status == STATUS_CANCELLED);

    /* Activate / deactivate / unknown */
    st = host_ioctl(IOCTL_HID_ACTIVATE_DEVICE, NULL, 0);
    CHECK(st == STATUS_SUCCESS);
    st = host_ioctl(IOCTL_HID_DEACTIVATE_DEVICE, NULL, 0);
    CHECK(st == STATUS_SUCCESS);
    st = host_ioctl(0x000B0099U, NULL, 0);
    CHECK(st == STATUS_NOT_SUPPORTED);
}

/* ------------------------------------------------------------------------- */
/* 11. Regression: keyboard merge / consumer map / flush queue semantics      */
/* ------------------------------------------------------------------------- */
static void test_keyboard_merge_and_queue(void) {
    host_ext_init(&g_ext, PTP_MODE_PTP);

    /* Consumer usage mapping */
    CHECK(pogo_map_consumer(0x0224U) == 0U);   /* AC Back -> Esc via keyboard */
    CHECK(pogo_map_consumer(POGO_CON_AI_VOICE) == 0U);
    CHECK(pogo_map_consumer(POGO_CON_LOCKSCREEN) == 0U);
    CHECK(pogo_map_consumer(0x0000U) == 0U);
    CHECK(pogo_map_consumer(0x03FFU) == 0x03FFU);
    CHECK(pogo_map_consumer(0x0400U) == 0U);
    CHECK(pogo_map_consumer(0x006FU) == 0x006FU);
    CHECK(pogo_map_consumer(0x00E9U) == 0x00E9U);

    /* back_as_esc injects 0x29 into first empty key slot */
    g_ext.last_keys[0] = 0x02U;
    g_ext.last_keys[2] = 0x04U;
    g_ext.back_as_esc = TRUE;
    pogo_submit_merged_keys(&g_ext);
    uint8_t buf[64];
    uint8_t len = 0;
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_KBD_REPORT));
    CHECK(buf[0] == RID_KBD);
    CHECK(buf[1] == 0x02U && buf[2] == 0U);
    CHECK(buf[3] == 0x04U);
    CHECK(buf[4] == 0x29U); /* Esc inserted in next empty slot */
    CHECK(buf[5] == 0U && buf[6] == 0U && buf[7] == 0U && buf[8] == 0U);

    /* If 0x29 already present, not duplicated */
    host_clear_reports(&g_ext);
    g_ext.last_keys[2] = 0x29U;
    g_ext.back_as_esc = TRUE;
    pogo_submit_merged_keys(&g_ext);
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(buf[3] == 0x29U);
    CHECK(buf[4] == 0U && buf[5] == 0U && buf[6] == 0U && buf[7] == 0U && buf[8] == 0U);

    /* Queue capacity 64 drops oldest */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    for (uint32_t i = 0; i < REPORT_QUEUE_CAP + 5U; i++) {
        uint8_t rep[2] = { RID_SLATE, (uint8_t)(i & 0x7FU) };
        pogo_emit_report(&g_ext, rep, 2U);
    }
    CHECK(host_qcount(&g_ext) == REPORT_QUEUE_CAP);
    for (uint32_t i = 0; i < REPORT_QUEUE_CAP; i++) {
        uint8_t dummy[2];
        uint8_t dl = 0;
        CHECK(host_pop(&g_ext, dummy, &dl));
        CHECK(dl == 2U);
        CHECK(dummy[0] == RID_SLATE);
        CHECK(dummy[1] == (uint8_t)((i + 5U) & 0x7FU));
    }
    CHECK(host_qcount(&g_ext) == 0U);

    /* pogo_flush_queue clears q_count/head/tail */
    pogo_emit_report(&g_ext, (const uint8_t[]){ RID_SLATE, 0 }, 2U);
    CHECK(host_qcount(&g_ext) == 1U);
    pogo_flush_queue(&g_ext);
    CHECK(g_ext.q_count == 0U && g_ext.q_head == 0U && g_ext.q_tail == 0U);
}

/* ------------------------------------------------------------------------- */
/* 12. Smart typing palm rejection on precision touchpad                      */
/* ------------------------------------------------------------------------- */
static void test_typing_palm_rejection(void) {
    CHECK(POGO_TYPING_GUARD_MS == 250ULL);

    /* --- pure keyboard payload typing classifier --- */
    uint8_t regular[8] = { 0x02U, 0U, 0x04U, 0U, 0U, 0U, 0U, 0U }; /* Shift+'a' */
    uint8_t plain[8]   = { 0x00U, 0U, 0x1EU, 0U, 0U, 0U, 0U, 0U }; /* '1' */
    uint8_t mod_shift[8] = { 0x02U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
    uint8_t mod_ctrl[8]  = { 0x01U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
    uint8_t mod_alt[8]   = { 0x04U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
    uint8_t mod_win[8]   = { 0x08U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
    uint8_t mod_all[8]   = { 0x0FU, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
    uint8_t mod_key_only[8] = { 0U, 0U, 0xE1U, 0U, 0U, 0U, 0U, 0U };
    uint8_t release[8] = { 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };
    CHECK(pogo_kbd_payload_is_typing(regular, 8U));
    CHECK(pogo_kbd_payload_is_typing(plain, 8U));
    CHECK(!pogo_kbd_payload_is_typing(mod_shift, 8U));
    CHECK(!pogo_kbd_payload_is_typing(mod_ctrl, 8U));
    CHECK(!pogo_kbd_payload_is_typing(mod_alt, 8U));
    CHECK(!pogo_kbd_payload_is_typing(mod_win, 8U));
    CHECK(!pogo_kbd_payload_is_typing(mod_all, 8U));
    CHECK(!pogo_kbd_payload_is_typing(mod_key_only, 8U));
    CHECK(!pogo_kbd_payload_is_typing(release, 8U));
    CHECK(!pogo_kbd_payload_is_typing(regular, 7U));
    CHECK(!pogo_kbd_payload_is_typing(NULL, 8U));

    /* --- 250ms guard expiry policy --- */
    CHECK(!pogo_typing_guard_active(50ULL, 0ULL));
    CHECK(pogo_typing_guard_active(1000ULL, 1000ULL));
    CHECK(pogo_typing_guard_active(1249ULL, 1000ULL));
    CHECK(!pogo_typing_guard_active(1250ULL, 1000ULL));
    CHECK(!pogo_typing_guard_active(1251ULL, 1000ULL));
    CHECK(!pogo_typing_guard_active(999ULL, 1000ULL));

    /* --- keyboard report note: modifiers ignored, regular key arms --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    CHECK(pogo_note_keyboard_report(&g_ext, regular, 8U, 1000ULL));
    CHECK(g_ext.last_kbd_ms == 1000ULL);
    CHECK(pogo_typing_guard_active(1100ULL, g_ext.last_kbd_ms));
    CHECK(!pogo_note_keyboard_report(&g_ext, mod_shift, 8U, 1200ULL));
    CHECK(!pogo_note_keyboard_report(&g_ext, mod_ctrl, 8U, 1210ULL));
    CHECK(!pogo_note_keyboard_report(&g_ext, mod_alt, 8U, 1220ULL));
    CHECK(!pogo_note_keyboard_report(&g_ext, mod_win, 8U, 1230ULL));
    CHECK(g_ext.last_kbd_ms == 1000ULL); /* modifier reports never renew guard */
    CHECK(pogo_note_keyboard_report(&g_ext, plain, 8U, 1400ULL));
    CHECK(g_ext.last_kbd_ms == 1400ULL);

    /* --- pure single-finger suppression policy --- */
    CHECK(pogo_pad_should_suppress_new_contact(FALSE, FALSE, TRUE, 1U));
    CHECK(!pogo_pad_should_suppress_new_contact(FALSE, FALSE, TRUE, 2U));
    CHECK(!pogo_pad_should_suppress_new_contact(FALSE, FALSE, TRUE, 3U));
    CHECK(!pogo_pad_should_suppress_new_contact(TRUE, FALSE, TRUE, 1U));
    CHECK(!pogo_pad_should_suppress_new_contact(FALSE, FALSE, FALSE, 1U));
    CHECK(pogo_pad_should_suppress_new_contact(FALSE, TRUE, FALSE, 2U));

    /* --- full pogo_pad_update: typing key suppresses single-finger tap --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    HostPadPoint one = { 0U, TRUE, 1200U, 800U };
    HostPadPoint one_moved = { 0U, TRUE, 1240U, 840U };
    HostPadPoint lift0 = { 0U, FALSE, 1240U, 840U };
    uint64_t t0 = pogo_now_ms();
    CHECK(pogo_note_keyboard_report(&g_ext, regular, 8U, t0));
    host_pad_feed(&g_ext, &one, 1U, 0U);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 0U);
    CHECK((g_ext.pad_suppressed & 1U) != 0U);
    /* Held/moved suppressed finger stays rejected until lift */
    host_pad_feed(&g_ext, &one_moved, 1U, 0U);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(g_ext.pad_count == 0U);
    host_pad_feed(&g_ext, &lift0, 1U, 0U);
    CHECK((g_ext.pad_suppressed & 1U) == 0U);
    CHECK(host_qcount(&g_ext) == 0U);
    /* New single-finger tap inside guard is rejected again */
    host_pad_feed(&g_ext, &one, 1U, 0U);
    CHECK(host_qcount(&g_ext) == 0U);
    host_pad_feed(&g_ext, &lift0, 1U, 0U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* 250ms expiry restores single-finger touch */
    struct timespec expiry_ts = { 0, 280000000L };
    nanosleep(&expiry_ts, NULL);
    host_pad_feed(&g_ext, &one, 1U, 0U);
    CHECK(host_qcount(&g_ext) == 1U);
    POGO_PTP_REPORT r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U);
    CHECK(r.contacts[0].flags == 0x03U && r.contacts[0].contact_id == 0U);
    CHECK(r.contacts[0].x == 1200U && r.contacts[0].y == 800U);
    CHECK(g_ext.pad_count == 1U);

    /* Already-active intentional drag continues through typing guard */
    t0 = pogo_now_ms();
    CHECK(pogo_note_keyboard_report(&g_ext, plain, 8U, t0));
    host_pad_feed(&g_ext, &one_moved, 1U, 0U);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U);
    CHECK(r.contacts[0].contact_id == 0U && r.contacts[0].x == 1240U &&
          r.contacts[0].y == 840U);
    host_pad_feed(&g_ext, &lift0, 1U, 0U);
    CHECK(host_qcount(&g_ext) == 2U); /* lift frame + zero-contact idle frame */
    (void)host_pop_ptp(&g_ext);
    POGO_PTP_REPORT idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 0U);
    CHECK(g_ext.pad_count == 0U);

    /* --- pure modifier keys (Ctrl/Alt/Shift/Win) do NOT suppress --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    CHECK(!pogo_note_keyboard_report(&g_ext, mod_shift, 8U, 1100ULL));
    CHECK(!pogo_note_keyboard_report(&g_ext, mod_ctrl, 8U, 1110ULL));
    CHECK(!pogo_note_keyboard_report(&g_ext, mod_alt, 8U, 1120ULL));
    CHECK(!pogo_note_keyboard_report(&g_ext, mod_win, 8U, 1130ULL));
    CHECK(g_ext.last_kbd_ms == 0ULL);
    host_pad_feed(&g_ext, &one, 1U, 0U);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U && r.contacts[0].contact_id == 0U);
    CHECK(g_ext.pad_count == 1U);
    host_pad_feed(&g_ext, &lift0, 1U, 0U);
    host_clear_reports(&g_ext);

    /* --- 2-finger scroll allowed during typing guard --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    CHECK(pogo_note_keyboard_report(&g_ext, regular, 8U, pogo_now_ms()));
    HostPadPoint two[2] = { { 0U, TRUE, 1200U, 800U }, { 1U, TRUE, 1500U, 900U } };
    host_pad_feed(&g_ext, two, 2U, 0U);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].contact_id == 0U && r.contacts[1].contact_id == 1U);
    CHECK(r.contacts[0].flags == 0x03U && r.contacts[1].flags == 0x03U);
    CHECK((g_ext.pad_suppressed & 3U) == 0U);
    CHECK(g_ext.pad_count == 2U);
    HostPadPoint lift_two[2] = { { 0U, FALSE, 1200U, 800U }, { 1U, FALSE, 1500U, 900U } };
    host_pad_feed(&g_ext, lift_two, 2U, 0U);
    CHECK(host_qcount(&g_ext) == 2U);
    (void)host_pop_ptp(&g_ext);
    (void)host_pop_ptp(&g_ext);
    host_clear_reports(&g_ext);

    /* --- 3-finger gesture allowed during typing guard --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    CHECK(pogo_note_keyboard_report(&g_ext, regular, 8U, pogo_now_ms()));
    HostPadPoint three[3] = { { 0U, TRUE, 1000U, 700U }, { 1U, TRUE, 1300U, 700U },
                              { 2U, TRUE, 1600U, 700U } };
    host_pad_feed(&g_ext, three, 3U, 0U);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 3U && g_ext.pad_count == 3U);
    CHECK((g_ext.pad_suppressed & 7U) == 0U);
    HostPadPoint lift_three[3] = { { 0U, FALSE, 1000U, 700U }, { 1U, FALSE, 1300U, 700U },
                                   { 2U, FALSE, 1600U, 700U } };
    host_pad_feed(&g_ext, lift_three, 3U, 0U);
    host_clear_reports(&g_ext);

    /* --- physical click buttons allowed during typing guard --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    CHECK(pogo_note_keyboard_report(&g_ext, regular, 8U, pogo_now_ms()));
    host_pad_feed(&g_ext, NULL, 0U, 1U); /* button-only click press */
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 0U && r.buttons == 1U);
    CHECK(g_ext.pad_buttons == 1U);
    host_pad_feed(&g_ext, NULL, 0U, 0U); /* release */
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 0U && r.buttons == 0U);
    /* finger + click: single finger stays rejected, ClickPad button passes */
    host_pad_feed(&g_ext, &one, 1U, 1U);
    CHECK(host_qcount(&g_ext) == 1U);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 0U && r.buttons == 1U);
    CHECK(g_ext.pad_count == 0U);
    CHECK((g_ext.pad_suppressed & 1U) != 0U);
    host_pad_feed(&g_ext, &lift0, 1U, 0U);
    host_clear_reports(&g_ext);

    /* --- mouse fallback: typing suppresses finger, click button passes --- */
    host_ext_init(&g_ext, PTP_MODE_MOUSE);
    CHECK(pogo_note_keyboard_report(&g_ext, regular, 8U, pogo_now_ms()));
    host_pad_feed(&g_ext, NULL, 0U, 1U);
    CHECK(host_qcount(&g_ext) == 1U);
    POGO_MOUSE_REPORT m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 1U && m.dx == 0 && m.dy == 0);
    host_pad_feed(&g_ext, &one, 1U, 1U); /* button held, finger suppressed */
    CHECK(host_qcount(&g_ext) == 0U); /* suppressed finger emits no move */
    CHECK(g_ext.pad_count == 0U);
    CHECK((g_ext.pad_suppressed & 1U) != 0U);
    host_pad_feed(&g_ext, NULL, 0U, 0U);
    CHECK(host_qcount(&g_ext) == 1U);
    m = host_pop_mouse(&g_ext);
    CHECK(m.buttons == 0U && m.dx == 0 && m.dy == 0);
    host_clear_reports(&g_ext);

    /* --- reset cleanly on attach / detach / S0ix resume --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    g_ext.last_kbd_ms = 5000ULL;
    g_ext.pad_suppressed = 0x05U;
    pogo_mark_attached(&g_ext);
    CHECK(g_ext.attached == TRUE);
    CHECK(g_ext.last_kbd_ms == 0ULL && g_ext.pad_suppressed == 0U);
    host_clear_reports(&g_ext);

    g_ext.last_kbd_ms = 5000ULL;
    g_ext.pad_suppressed = 0x03U;
    pogo_detach_cleanup(&g_ext);
    CHECK(g_ext.attached == FALSE);
    CHECK(g_ext.last_kbd_ms == 0ULL && g_ext.pad_suppressed == 0U);
    host_clear_reports(&g_ext);

    host_ext_init(&g_ext, PTP_MODE_PTP);
    BOOLEAN lp = pogo_is_low_power(&g_ext);
    CHECK(lp == FALSE);
    g_ext.last_kbd_ms = 5000ULL;
    g_ext.pad_suppressed = 0x06U;
    g_ext.hall_debounce = 9U;
    g_ext.detect_debounce = 4U;
    CHECK(!pogo_power_gate_step(&g_ext, TRUE, &lp)); /* D3 entry */
    CHECK(lp == TRUE);
    CHECK(g_ext.last_kbd_ms == 0ULL && g_ext.pad_suppressed == 0U);
    g_ext.last_kbd_ms = 6000ULL;
    g_ext.pad_suppressed = 0x0AU;
    g_ext.hall_debounce = 9U;
    g_ext.detect_debounce = 4U;
    CHECK(pogo_power_gate_step(&g_ext, FALSE, &lp)); /* S0ix resume */
    CHECK(lp == FALSE);
    CHECK(g_ext.last_kbd_ms == 0ULL && g_ext.pad_suppressed == 0U);
    CHECK(g_ext.hall_debounce == 0U && g_ext.detect_debounce == 0U);
    CHECK(!pogo_power_gate_step(&g_ext, FALSE, &lp)); /* resume fires once */
}

/* ------------------------------------------------------------------------- */
/* 13. Hall anti-bounce debounce + lid-close/D3/detach lift-all               */
/* ------------------------------------------------------------------------- */
static void test_hall_debounce_and_lift_all(void) {
    CHECK(POGO_HALL_BOUNCE_MS == 150ULL);
    CHECK(!pogo_hall_edge_blocked(5000ULL, 0ULL));
    CHECK(pogo_hall_edge_blocked(1149ULL, 1000ULL));
    CHECK(!pogo_hall_edge_blocked(1150ULL, 1000ULL));
    CHECK(!pogo_hall_edge_blocked(999ULL, 1000ULL));

    /* --- Hall close debounce: 10 quiet samples, then clean lift-all --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    g_ext.hall_stable = 1U; /* open */
    g_ext.hall_closed = FALSE;
    g_ext.hall_debounce = 0U;
    g_ext.hall_last_edge_ms = 0ULL;
    g_ext.last_input_ms = 0U;
    g_ext.attached = TRUE;
    g_ext.slate_mode = TRUE;
    g_ext.state.PogoAttached = 1U;
    g_ext.state.SlateMode = 1U;
    g_ext.last_keys[0] = 0x02U;
    g_ext.last_keys[2] = 0x04U;
    g_ext.back_as_esc = TRUE;
    g_ext.active_consumer = 0x00E9U;
    HostPadPoint hall_two[2] = { { 0U, TRUE, 500U, 600U }, { 1U, TRUE, 700U, 800U } };
    host_pad_feed(&g_ext, hall_two, 2U, 0U);
    CHECK(g_ext.pad_count == 2U);
    g_ext.last_kbd_ms = 5000ULL;
    g_ext.pad_suppressed = 0x03U;
    host_clear_reports(&g_ext);

    for (uint32_t i = 0; i < 9U; i++) {
        CHECK(!pogo_hall_apply(&g_ext, 0U, 10000ULL + (uint64_t)i * 10ULL, FALSE));
    }
    CHECK(g_ext.hall_closed == FALSE);
    CHECK(g_ext.pad_count == 2U);
    CHECK(host_qcount(&g_ext) == 0U);

    CHECK(pogo_hall_apply(&g_ext, 0U, 10090ULL, FALSE));
    CHECK(g_ext.hall_closed == TRUE);
    CHECK(g_ext.state.HallClosed == 1U);
    CHECK(g_ext.hall_stable == 0U);
    CHECK(g_ext.hall_last_edge_ms == 10090ULL);
    CHECK(g_ext.hall_debounce == 0U);
    CHECK(g_ext.pad_count == 0U && g_ext.pad_buttons == 0U);
    CHECK(g_ext.last_kbd_ms == 0ULL && g_ext.pad_suppressed == 0U);
    CHECK(g_ext.back_as_esc == FALSE && g_ext.active_consumer == 0U);
    for (int i = 0; i < 8; i++) CHECK(g_ext.last_keys[i] == 0U);

    /* 1) Keyboard all-keys-released report */
    uint8_t buf[64];
    uint8_t len = 0;
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_KBD_REPORT) && buf[0] == RID_KBD);
    for (size_t i = 1; i < len; i++) CHECK(buf[i] == 0U);
    /* 2) Consumer release */
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_CONSUMER_REPORT) && buf[0] == RID_CONSUMER);
    CHECK(buf[1] == 0U && buf[2] == 0U);
    /* 3) PTP lift frame with both contacts then idle */
    POGO_PTP_REPORT r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].flags == 0x01U && r.contacts[0].contact_id == 0U &&
          r.contacts[0].x == 500U && r.contacts[0].y == 600U);
    CHECK(r.contacts[1].flags == 0x01U && r.contacts[1].contact_id == 1U &&
          r.contacts[1].x == 700U && r.contacts[1].y == 800U);
    POGO_PTP_REPORT idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 0U);
    /* 4) Sleep sysctrl pulse 0x01 then 0x00 */
    host_pop_sysctrl(&g_ext, 0x01U);
    host_pop_sysctrl(&g_ext, 0x00U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* --- lid micro-bounce open inside 150ms guard: no wake flap --- */
    CHECK(!pogo_hall_apply(&g_ext, 1U, 10100ULL, FALSE)); /* deb 1 */
    CHECK(!pogo_hall_apply(&g_ext, 1U, 10130ULL, FALSE)); /* deb 2 */
    CHECK(!pogo_hall_apply(&g_ext, 1U, 10160ULL, FALSE)); /* deb 3, 70ms < 150 blocked */
    CHECK(g_ext.hall_closed == TRUE);
    CHECK(g_ext.hall_stable == 0U);
    CHECK(g_ext.hall_last_edge_ms == 10090ULL);
    CHECK(host_qcount(&g_ext) == 0U);
    /* bounce returns to closed: resets debounce, still no extra sleep pulse */
    CHECK(!pogo_hall_apply(&g_ext, 0U, 10190ULL, FALSE));
    CHECK(g_ext.hall_closed == TRUE && g_ext.hall_debounce == 0U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* --- persistent open after guard: wake accepted once --- */
    CHECK(!pogo_hall_apply(&g_ext, 1U, 10250ULL, FALSE));
    CHECK(!pogo_hall_apply(&g_ext, 1U, 10280ULL, FALSE));
    CHECK(pogo_hall_apply(&g_ext, 1U, 10310ULL, FALSE));
    CHECK(g_ext.hall_closed == FALSE);
    CHECK(g_ext.state.HallClosed == 0U);
    CHECK(g_ext.hall_stable == 1U);
    CHECK(g_ext.hall_last_edge_ms == 10310ULL);
    CHECK(host_qcount(&g_ext) == 2U);
    host_pop_sysctrl(&g_ext, 0x02U);
    host_pop_sysctrl(&g_ext, 0x00U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* --- close bounce inside guard after open edge is also blocked --- */
    for (uint32_t i = 0; i < 10U; i++) {
        CHECK(!pogo_hall_apply(&g_ext, 0U, 10320ULL + (uint64_t)i * 10ULL, FALSE));
    }
    CHECK(g_ext.hall_closed == FALSE);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(!pogo_hall_apply(&g_ext, 1U, 10450ULL, FALSE)); /* bounce ends */
    CHECK(g_ext.hall_closed == FALSE && g_ext.hall_debounce == 0U);
    /* persistent close past guard accepted after 10 quiet samples */
    for (uint32_t i = 0; i < 9U; i++) {
        CHECK(!pogo_hall_apply(&g_ext, 0U, 10470ULL + (uint64_t)i * 10ULL, FALSE));
    }
    CHECK(pogo_hall_apply(&g_ext, 0U, 10560ULL, FALSE));
    CHECK(g_ext.hall_closed == TRUE);
    CHECK(g_ext.hall_last_edge_ms == 10560ULL);
    CHECK(host_qcount(&g_ext) == 2U);
    host_pop_sysctrl(&g_ext, 0x01U);
    host_pop_sysctrl(&g_ext, 0x00U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* --- resume single-sample Hall transition, guard still applies --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    g_ext.hall_stable = 1U;
    g_ext.hall_closed = FALSE;
    CHECK(pogo_hall_apply(&g_ext, 0U, 20000ULL, TRUE));
    CHECK(g_ext.hall_closed == TRUE);
    CHECK(g_ext.hall_last_edge_ms == 20000ULL);
    CHECK(host_qcount(&g_ext) == 2U);
    host_pop_sysctrl(&g_ext, 0x01U);
    host_pop_sysctrl(&g_ext, 0x00U);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(!pogo_hall_apply(&g_ext, 1U, 20050ULL, TRUE)); /* inside guard */
    CHECK(g_ext.hall_closed == TRUE);
    CHECK(host_qcount(&g_ext) == 0U);
    CHECK(pogo_hall_apply(&g_ext, 1U, 20150ULL, TRUE)); /* 150ms elapsed */
    CHECK(g_ext.hall_closed == FALSE);
    CHECK(g_ext.hall_last_edge_ms == 20150ULL);
    CHECK(host_qcount(&g_ext) == 2U);
    host_pop_sysctrl(&g_ext, 0x02U);
    host_pop_sysctrl(&g_ext, 0x00U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* --- D3 entry lifts all held keys / consumer / touchpad --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    BOOLEAN lp = pogo_is_low_power(&g_ext);
    CHECK(lp == FALSE);
    g_ext.last_keys[0] = 0x01U;
    g_ext.last_keys[2] = 0x04U;
    g_ext.back_as_esc = TRUE;
    g_ext.active_consumer = 0x00E9U;
    HostPadPoint d3pt = { 3U, TRUE, 900U, 500U };
    host_pad_feed(&g_ext, &d3pt, 1U, 0U);
    CHECK(g_ext.pad_count == 1U);
    g_ext.last_kbd_ms = 5000ULL;
    g_ext.pad_suppressed = 0x08U;
    host_clear_reports(&g_ext);
    CHECK(!pogo_power_gate_step(&g_ext, TRUE, &lp));
    CHECK(lp == TRUE);
    CHECK(g_ext.pad_count == 0U && g_ext.pad_buttons == 0U);
    CHECK(g_ext.last_kbd_ms == 0ULL && g_ext.pad_suppressed == 0U);
    CHECK(g_ext.back_as_esc == FALSE && g_ext.active_consumer == 0U);
    for (int i = 0; i < 8; i++) CHECK(g_ext.last_keys[i] == 0U);
    CHECK(host_qcount(&g_ext) == 4U);
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_KBD_REPORT) && buf[0] == RID_KBD);
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_CONSUMER_REPORT) && buf[0] == RID_CONSUMER);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 1U && r.contacts[0].flags == 0x01U &&
          r.contacts[0].contact_id == 3U && r.contacts[0].x == 900U &&
          r.contacts[0].y == 500U);
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 0U);
    CHECK(host_qcount(&g_ext) == 0U);
    /* Repeated low-power ticks do not re-emit */
    g_ext.last_keys[2] = 0x05U;
    CHECK(!pogo_power_gate_step(&g_ext, TRUE, &lp));
    CHECK(g_ext.last_keys[2] == 0x05U);
    CHECK(host_qcount(&g_ext) == 0U);
    g_ext.last_keys[2] = 0U;

    /* --- detach cleanup flushes stale queue, lifts all, publishes Slate --- */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    g_ext.attached = TRUE;
    g_ext.slate_mode = TRUE;
    g_ext.state.PogoAttached = 1U;
    g_ext.state.SlateMode = 1U;
    g_ext.state.AttachSeq = 3U;
    g_ext.last_keys[0] = 0x02U;
    g_ext.last_keys[2] = 0x1EU;
    g_ext.back_as_esc = TRUE;
    g_ext.active_consumer = 0x00E9U;
    HostPadPoint det[2] = { { 0U, TRUE, 800U, 600U }, { 1U, TRUE, 1100U, 900U } };
    host_pad_feed(&g_ext, det, 2U, 0U);
    CHECK(g_ext.pad_count == 2U);
    g_ext.last_kbd_ms = 7000ULL;
    g_ext.pad_suppressed = 0x03U;
    uint8_t stale[2] = { RID_SLATE, 0x55U };
    pogo_emit_report(&g_ext, stale, 2U);
    pogo_detach_cleanup(&g_ext);
    CHECK(g_ext.attached == FALSE);
    CHECK(g_ext.state.PogoAttached == 0U);
    CHECK(g_ext.state.SlateMode == 0U);
    CHECK(g_ext.state.AttachSeq == 4U);
    CHECK(g_ext.slate_mode == FALSE);
    CHECK(g_ext.pad_count == 0U && g_ext.pad_buttons == 0U);
    CHECK(g_ext.last_kbd_ms == 0ULL && g_ext.pad_suppressed == 0U);
    CHECK(g_ext.back_as_esc == FALSE && g_ext.active_consumer == 0U);
    for (int i = 0; i < 8; i++) CHECK(g_ext.last_keys[i] == 0U);
    CHECK(host_qcount(&g_ext) == 5U); /* flush stale, then kbd/consumer/lift/idle/slate */
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_KBD_REPORT) && buf[0] == RID_KBD);
    for (size_t i = 1; i < len; i++) CHECK(buf[i] == 0U);
    memset(buf, 0, sizeof(buf));
    CHECK(host_pop(&g_ext, buf, &len));
    CHECK(len == sizeof(POGO_CONSUMER_REPORT) && buf[0] == RID_CONSUMER);
    r = host_pop_ptp(&g_ext);
    CHECK(r.contact_count == 2U);
    CHECK(r.contacts[0].flags == 0x01U && r.contacts[0].contact_id == 0U);
    CHECK(r.contacts[1].flags == 0x01U && r.contacts[1].contact_id == 1U);
    idle = host_pop_ptp(&g_ext);
    CHECK(idle.contact_count == 0U && idle.buttons == 0U);
    POGO_SLATE_REPORT s = host_pop_slate(&g_ext);
    CHECK(s.flags == 0x00U);
    CHECK(host_qcount(&g_ext) == 0U);
}

/* ------------------------------------------------------------------------- */
/* 15. OPD2404 Voice (F13), Screenshot (PrtScr), Lock Screen (F24) hotkeys   */
/* ------------------------------------------------------------------------- */
static void test_opd2404_special_hotkeys(void) {
    uint8_t mods = 0U, key = 0U;

    /* Pure chord classifier */
    uint8_t p_voice[8] = { 0U, 0U, POGO_HID_KEY_F13, 0U, 0U, 0U, 0U, 0U };
    uint8_t p_shot[8]  = { 0U, 0U, POGO_HID_KEY_PRTSCR, 0U, 0U, 0U, 0U, 0U };
    uint8_t p_lock[8]  = { 0U, 0U, POGO_HID_KEY_F24, 0U, 0U, 0U, 0U, 0U };
    uint8_t p_alt_shot[8] = { 0x04U, 0U, POGO_HID_KEY_PRTSCR, 0U, 0U, 0U, 0U, 0U };
    uint8_t p_multi[8] = { 0U, 0U, POGO_HID_KEY_F13, 0x04U, 0U, 0U, 0U, 0U };
    uint8_t p_zero[8]  = { 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U };

    CHECK(pogo_kbd_hotkey_chord(p_voice, &mods, &key) == POGO_HID_KEY_F13);
    CHECK(mods == POGO_MOD_LGUI && key == POGO_HID_KEY_H);

    CHECK(pogo_kbd_hotkey_chord(p_shot, &mods, &key) == POGO_HID_KEY_PRTSCR);
    CHECK(mods == (POGO_MOD_LGUI | POGO_MOD_LSHIFT) && key == POGO_HID_KEY_S);

    CHECK(pogo_kbd_hotkey_chord(p_lock, &mods, &key) == POGO_HID_KEY_F24);
    CHECK(mods == POGO_MOD_LGUI && key == POGO_HID_KEY_L);

    CHECK(pogo_kbd_hotkey_chord(p_alt_shot, &mods, &key) == 0U);
    CHECK(pogo_kbd_hotkey_chord(p_multi, &mods, &key) == 0U);
    CHECK(pogo_kbd_hotkey_chord(p_zero, &mods, &key) == 0U);

    CHECK(pogo_consumer_hotkey_chord(POGO_CON_AI_VOICE, &mods, &key) == POGO_CON_AI_VOICE);
    CHECK(mods == POGO_MOD_LGUI && key == POGO_HID_KEY_H);
    CHECK(pogo_consumer_hotkey_chord(POGO_CON_LOCKSCREEN, &mods, &key) == POGO_CON_LOCKSCREEN);
    CHECK(mods == POGO_MOD_LGUI && key == POGO_HID_KEY_L);
    CHECK(pogo_consumer_hotkey_chord(0x00E9U, &mods, &key) == 0U);

    /* End-to-end 4-phase chord emission + hold anti-repeat + release latch clear */
    host_ext_init(&g_ext, PTP_MODE_PTP);
    pogo_handle_kbd_report(&g_ext, p_lock, 1000ULL);
    CHECK(g_ext.active_hotkey == POGO_HID_KEY_F24);
    CHECK(host_qcount(&g_ext) == 4U);
    uint8_t buf[64];
    uint8_t len = 0U;
    /* 1: LWin DOWN */
    CHECK(host_pop(&g_ext, buf, &len) && len == 9U && buf[0] == RID_KBD && buf[1] == POGO_MOD_LGUI && buf[3] == 0U);
    /* 2: LWin + L DOWN */
    CHECK(host_pop(&g_ext, buf, &len) && len == 9U && buf[0] == RID_KBD && buf[1] == POGO_MOD_LGUI && buf[3] == POGO_HID_KEY_L);
    /* 3: L UP (LWin still held) */
    CHECK(host_pop(&g_ext, buf, &len) && len == 9U && buf[0] == RID_KBD && buf[1] == POGO_MOD_LGUI && buf[3] == 0U);
    /* 4: all UP */
    CHECK(host_pop(&g_ext, buf, &len) && len == 9U && buf[0] == RID_KBD && buf[1] == 0U && buf[3] == 0U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* Holding the key (repeated frame) must NOT re-fire */
    pogo_handle_kbd_report(&g_ext, p_lock, 1050ULL);
    CHECK(host_qcount(&g_ext) == 0U);

    /* Releasing clears latch cleanly without redundant zero frame */
    pogo_handle_kbd_report(&g_ext, p_zero, 1100ULL);
    CHECK(g_ext.active_hotkey == 0U);
    CHECK(host_qcount(&g_ext) == 0U);

    /* Next press (Screenshot -> Win+Shift+S) fires cleanly */
    pogo_handle_kbd_report(&g_ext, p_shot, 1200ULL);
    CHECK(g_ext.active_hotkey == POGO_HID_KEY_PRTSCR);
    CHECK(host_qcount(&g_ext) == 4U);
    CHECK(host_pop(&g_ext, buf, &len) && buf[1] == (POGO_MOD_LGUI | POGO_MOD_LSHIFT) && buf[3] == 0U);
    CHECK(host_pop(&g_ext, buf, &len) && buf[1] == (POGO_MOD_LGUI | POGO_MOD_LSHIFT) && buf[3] == POGO_HID_KEY_S);
    CHECK(host_pop(&g_ext, buf, &len) && buf[1] == (POGO_MOD_LGUI | POGO_MOD_LSHIFT) && buf[3] == 0U);
    CHECK(host_pop(&g_ext, buf, &len) && buf[1] == 0U && buf[3] == 0U);

    /* Alt+PrintScreen passes through unmodified */
    pogo_handle_kbd_report(&g_ext, p_zero, 1250ULL);
    pogo_handle_kbd_report(&g_ext, p_alt_shot, 1300ULL);
    CHECK(g_ext.active_hotkey == 0U);
    CHECK(host_qcount(&g_ext) == 1U);
    CHECK(host_pop(&g_ext, buf, &len) && buf[1] == 0x04U && buf[3] == POGO_HID_KEY_PRTSCR);

    /* Cover sleep/wake standby action state machine */
    CHECK(pogo_cover_sleep_action(FALSE, TRUE, TRUE, FALSE) == 0);
    CHECK(pogo_cover_sleep_action(TRUE, FALSE, TRUE, FALSE) == 0);
    CHECK(pogo_cover_sleep_action(TRUE, TRUE, TRUE, FALSE) == 1);  /* enter sleep */
    CHECK(pogo_cover_sleep_action(TRUE, TRUE, TRUE, TRUE) == 0);   /* already asleep */
    CHECK(pogo_cover_sleep_action(TRUE, TRUE, FALSE, TRUE) == 2);  /* resume wake */
    CHECK(pogo_cover_sleep_action(TRUE, TRUE, FALSE, FALSE) == 0); /* already awake */
}

/* ------------------------------------------------------------------------- */
/* main                                                                       */
/* ------------------------------------------------------------------------- */
int main(void) {
    printf("CaihongPogo host test suite (ASan+UBSan build)\n");
    printf("sizeof(POGO_BLE_PTP_INJECT)=%zu sizeof(POGO_PTP_REPORT)=%zu descriptor=%zu bytes\n",
           sizeof(POGO_BLE_PTP_INJECT), sizeof(POGO_PTP_REPORT), sizeof(g_PogoReportDesc));

    TEST_GROUP(test_tinno_uart_framing_crc);
    TEST_GROUP(test_observe_sync_mac_and_state);
    TEST_GROUP(test_hid_report_descriptor);
    TEST_GROUP(test_ble_ring_buffer_wrap_and_stress);
    TEST_GROUP(test_ble_ring_concurrent_stress);
    TEST_GROUP(test_ble_multifinger_lift_and_idle);
    TEST_GROUP(test_ble_bounds_and_dedupe);
    TEST_GROUP(test_ble_buttons_ptp_and_mouse);
    TEST_GROUP(test_ble_lift_all_triggers);
    TEST_GROUP(test_slate_mode_transitions);
    TEST_GROUP(test_ioctl_ble_inject_and_features);
    TEST_GROUP(test_keyboard_merge_and_queue);
    TEST_GROUP(test_typing_palm_rejection);
    TEST_GROUP(test_hall_debounce_and_lift_all);
    TEST_GROUP(test_opd2404_special_hotkeys);

    printf("\nTotal: %d checks in %d groups, %d failure(s)\n",
           g_checks, g_groups, g_fails);
    if (g_fails == 0) {
        printf("RESULT: 100%% PASS\n");
        return 0;
    }
    printf("RESULT: FAILURES DETECTED\n");
    return 1;
}