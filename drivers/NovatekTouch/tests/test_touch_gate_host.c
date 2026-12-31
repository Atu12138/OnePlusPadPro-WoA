/*
 * test_touch_gate_host.c - Host ASan+UBSan unit tests for NovatekTouch v2.8.6.0
 * stylus-priority palm rejection + 250 ms hysteresis + Hall lid-closed gating,
 * plus v2.8.6.0 daily touch polish (tap deadzone/breakout, bezel palm rejection,
 * clean S0ix/D3/D0/Hall all-contacts-up lift and filter reset).
 *
 * Compiles the real driver source (../src/CaihongTouch.c + ../src/NvtProtocol.c)
 * against minimal host shims in tests/include/ and exercises the actual static
 * drivers paths: emit_hid_report(), handle_pen_subreport(), touch_service_cover_closed(),
 * touch_release_all_contacts(), TouchPower(), TouchDispCb(), TouchHallCallback(),
 * and the NvtTouchGate.h policy state machine.
 *
 * Build (macOS/Linux):
 *   clang -std=c11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
 *     -Wall -Wextra -Werror -DCAIHONG_HOST_TEST=1 -Itests/include -Isrc \
 *     tests/test_touch_gate_host.c src/NvtProtocol.c -o test_touch_gate_host
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/CaihongTouch.c"

/* ------------------------------------------------------------------------- */
/* Minimal check harness                                                      */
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
static int g_complete_count;
static PIRP g_last_completed_irp;
static int g_fake_cb;
static int g_fake_large_int;

VOID NTAPI IofCompleteRequest(PIRP Irp, UCHAR PriorityBoost) {
    (void)PriorityBoost;
    g_complete_count++;
    g_last_completed_irp = Irp;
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

VOID NTAPI KeStallExecutionProcessor(ULONG MicroSeconds) { (void)MicroSeconds; }

LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER PerformanceFrequency) {
    static uint64_t seq;
    if (PerformanceFrequency) PerformanceFrequency->QuadPart = 1000000000LL;
    seq += 1000000ULL; /* deterministic 1 ms synthetic ticks */
    LARGE_INTEGER out;
    out.QuadPart = (LONGLONG)seq;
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

VOID NTAPI IoAcquireCancelSpinLock(PKIRQL Irql) {
    if (Irql) *Irql = 0;
}
VOID NTAPI IoReleaseCancelSpinLock(KIRQL Irql) { (void)Irql; }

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

NTSTATUS NTAPI ExCreateCallback(PCALLBACK_OBJECT *CallbackObject,
    POBJECT_ATTRIBUTES ObjectAttributes, BOOLEAN Create, BOOLEAN AllowMultipleCallbacks) {
    (void)ObjectAttributes; (void)Create; (void)AllowMultipleCallbacks;
    if (CallbackObject) *CallbackObject = (PCALLBACK_OBJECT)&g_fake_cb;
    return STATUS_SUCCESS;
}
PVOID NTAPI ExRegisterCallback(PCALLBACK_OBJECT CallbackObject,
    PCALLBACK_FUNCTION CallbackFunction, PVOID CallbackContext) {
    (void)CallbackObject; (void)CallbackFunction; (void)CallbackContext;
    return &g_fake_large_int;
}
VOID NTAPI ExUnregisterCallback(PVOID CallbackRegistration) { (void)CallbackRegistration; }

PVOID NTAPI ExAllocatePool2(ULONG64 Flags, SIZE_T NumberOfBytes, ULONG Tag) {
    (void)Flags; (void)Tag;
    return calloc(1, NumberOfBytes ? NumberOfBytes : 1U);
}
VOID NTAPI ExFreePoolWithTag(PVOID P, ULONG Tag) { (void)Tag; free(P); }

NTSTATUS NTAPI HidRegisterMinidriver(PHID_MINIDRIVER_REGISTRATION MinidriverRegistration) {
    (void)MinidriverRegistration;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* Fixtures & helpers                                                         */
/* ------------------------------------------------------------------------- */
#define HOST_TIMER_HZ 19200000ULL
#define HOST_FRAME_TICKS (HOST_TIMER_HZ / 120ULL) /* 8 ms at 120 Hz */

static TOUCH_EXT g_ext;

typedef struct {
    IRP irp;
    IO_STACK_LOCATION sl;
    uint8_t buf[96];
} TEST_IRP;

static void setup_ext(void) {
    memset(&g_ext, 0, sizeof(g_ext));
    g_host_cntfrq = HOST_TIMER_HZ;
    g_host_cntpct = 100000000ULL;
    g_ext.timer_hz = HOST_TIMER_HZ;
    nvt_stylus_gate_reset(&g_ext.stylus_gate, g_ext.timer_hz);
    g_ext.touch_read.Active = TRUE;
    g_ext.pen_read.Active = TRUE;
    g_ext.touch_read.Count = 0U;
    g_ext.pen_read.Count = 0U;
    g_complete_count = 0;
    g_last_completed_irp = NULL;
}

static NTSTATUS queue_irp(TOUCH_READ_QUEUE *q, TEST_IRP *t, ULONG buflen) {
    memset(t, 0, sizeof(*t));
    t->sl.Parameters.DeviceIoControl.OutputBufferLength = buflen;
    t->irp.Tail.CurrentStackLocation = &t->sl;
    t->irp.UserBuffer = t->buf;
    t->irp.Cancel = FALSE;
    return touch_queue_read(q, &t->irp);
}

static int was_completed(const TEST_IRP *t, int before_count) {
    return g_complete_count == before_count + 1 && g_last_completed_irp == &t->irp;
}

static void pkt_clear(uint8_t pkt[NVT_FINGER_PKT_LEN]) {
    memset(pkt, 0, NVT_FINGER_PKT_LEN);
}

static void pkt_add(uint8_t pkt[NVT_FINGER_PKT_LEN], unsigned id,
                    unsigned raw_x, unsigned raw_y, unsigned state) {
    uint8_t *p = pkt + 6U * (id - 1U);
    p[0] = (uint8_t)((id << 3) | (state & 7U));
    p[1] = (uint8_t)(raw_x >> 8);
    p[2] = (uint8_t)raw_x;
    p[3] = (uint8_t)(raw_y >> 8);
    p[4] = (uint8_t)raw_y;
    p[5] = 0U;
}

static void pkt_set_weight(uint8_t pkt[NVT_FINGER_PKT_LEN], unsigned id, uint8_t weight) {
    pkt[6U * (id - 1U) + 5U] = weight;
}

/* Add a contact using landscape HID coordinates (x 0..29999, y 0..21199). */
static void pkt_add_hid(uint8_t pkt[NVT_FINGER_PKT_LEN], unsigned id,
                        unsigned hx, unsigned hy, unsigned state, uint8_t weight) {
    pkt_add(pkt, id, 21199U - hy, hx, state);
    pkt_set_weight(pkt, id, weight);
}

static void pkt_10_finger(uint8_t pkt[NVT_FINGER_PKT_LEN]) {
    /* Ten far-flung fingertips (span > 50 mm x 42 mm so frame palm rejection
     * never triggers; each id spread across raw_x and raw_y). */
    pkt_clear(pkt);
    for (unsigned i = 0; i < MAX_CONTACTS; i++) {
        pkt_add(pkt, i + 1U, 1000U + i * 1900U, 1500U + i * 2800U, 1U);
    }
}

/* Build a 14-byte NT36532 pen subreport with valid 8-bit checksum.
 * raw_x < 21200, raw_y < 30000, pressure_raw < 16384, tilt -60..60. */
static void pen_build(uint8_t q[NVT_PEN_SUBREPORT], uint8_t q0,
                      unsigned raw_x, unsigned raw_y, unsigned pressure_raw,
                      int tilt_tx, int tilt_ty, uint8_t buttons,
                      uint8_t sig_l, uint8_t sig_h) {
    memset(q, 0, NVT_PEN_SUBREPORT);
    q[0] = q0;
    q[1] = (uint8_t)(raw_x >> 8);
    q[2] = (uint8_t)raw_x;
    q[3] = (uint8_t)(raw_y >> 8);
    q[4] = (uint8_t)raw_y;
    q[5] = (uint8_t)(pressure_raw >> 8);
    q[6] = (uint8_t)pressure_raw;
    q[7] = (uint8_t)(int8_t)tilt_tx;
    q[8] = (uint8_t)(int8_t)tilt_ty;
    q[9] = sig_l;
    q[10] = sig_h;
    q[11] = buttons;
    uint8_t sum = 0;
    for (unsigned i = 0; i < 13U; i++) sum = (uint8_t)(sum + q[i]);
    q[13] = (uint8_t)(0U - sum);
}

static HID_TOUCH_REPORT expect_touch_report(const uint8_t *pkt) {
    TEST_IRP t;
    HID_TOUCH_REPORT rep;
    memset(&rep, 0, sizeof(rep));
    int before = g_complete_count;
    CHECK(queue_irp(&g_ext.touch_read, &t, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    emit_hid_report(&g_ext, pkt);
    CHECK(was_completed(&t, before));
    CHECK(t.irp.IoStatus.Status == STATUS_SUCCESS);
    CHECK(t.irp.IoStatus.Information == sizeof(HID_TOUCH_REPORT));
    memcpy(&rep, t.buf, sizeof(rep));
    return rep;
}

static void expect_no_touch_report(const uint8_t *pkt) {
    TEST_IRP t;
    int before = g_complete_count;
    g_last_completed_irp = NULL;
    CHECK(queue_irp(&g_ext.touch_read, &t, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    emit_hid_report(&g_ext, pkt);
    CHECK(g_complete_count == before);
    CHECK(g_last_completed_irp == NULL);
    /* Drain the untouched pending IRP so the FIFO stays clean. */
    PIRP popped = touch_take_read(&g_ext.touch_read);
    CHECK(popped == &t.irp);
}

static HID_PEN_REPORT expect_pen_report(const uint8_t *q) {
    TEST_IRP t;
    HID_PEN_REPORT rep;
    memset(&rep, 0, sizeof(rep));
    int before = g_complete_count;
    CHECK(queue_irp(&g_ext.pen_read, &t, sizeof(HID_PEN_REPORT)) == STATUS_PENDING);
    handle_pen_subreport(&g_ext, q);
    CHECK(was_completed(&t, before));
    CHECK(t.irp.IoStatus.Status == STATUS_SUCCESS);
    CHECK(t.irp.IoStatus.Information == sizeof(HID_PEN_REPORT));
    memcpy(&rep, t.buf, sizeof(rep));
    return rep;
}

static void expect_no_pen_report(const uint8_t *q) {
    TEST_IRP t;
    int before = g_complete_count;
    g_last_completed_irp = NULL;
    CHECK(queue_irp(&g_ext.pen_read, &t, sizeof(HID_PEN_REPORT)) == STATUS_PENDING);
    handle_pen_subreport(&g_ext, q);
    CHECK(g_complete_count == before);
    CHECK(g_last_completed_irp == NULL);
    PIRP popped = touch_take_read(&g_ext.pen_read);
    CHECK(popped == &t.irp);
}

static const HID_CONTACT *contact_by_id(const HID_TOUCH_REPORT *rep, uint8_t id) {
    for (unsigned i = 0; i < rep->contact_count && i < MAX_CONTACTS; i++) {
        if (rep->contacts[i].id == id) return &rep->contacts[i];
    }
    return NULL;
}

/* ------------------------------------------------------------------------- */
/* 0. NvtTouchGate.h policy math (ticks, hysteresis, wrap-around)             */
/* ------------------------------------------------------------------------- */
static void test_gate_policy_ticks_and_bounds(void) {
    CHECK(nvt_stylus_hold_ticks(19200000ULL) == 4800000ULL);
    CHECK(nvt_stylus_hold_ticks(24000000ULL) == 6000000ULL);
    CHECK(nvt_stylus_hold_ticks(0ULL) == 4800000ULL);

    struct nvt_stylus_gate g;
    nvt_stylus_gate_reset(&g, HOST_TIMER_HZ);
    CHECK(g.active == 0U);
    CHECK(g.hold_ticks == 4800000ULL);
    CHECK(nvt_stylus_gate_suppressed(&g, 0ULL) == 0);
    CHECK(nvt_stylus_gate_suppressed(&g, 12345ULL) == 0);

    /* Active sample arms suppression for exactly 250 ms. */
    nvt_stylus_gate_pen_active(&g, 1000ULL);
    CHECK(g.active == 1U);
    CHECK(nvt_stylus_gate_suppressed(&g, 1000ULL) == 1);
    CHECK(nvt_stylus_gate_suppressed(&g, 1000ULL + 4799999ULL) == 1);
    CHECK(nvt_stylus_gate_suppressed(&g, 1000ULL + 4800000ULL) == 0);
    /* Stale 'active' flag never latches suppression past the deadline. */
    CHECK(nvt_stylus_gate_suppressed(&g, 1000ULL + 9999999ULL) == 0);

    /* Release re-arms the hold from release time, once per stroke. */
    nvt_stylus_gate_pen_active(&g, 2000ULL);
    nvt_stylus_gate_pen_release(&g, 3000ULL);
    CHECK(g.active == 0U);
    CHECK(g.hold_until_ticks == 3000ULL + 4800000ULL);
    uint64_t deadline = g.hold_until_ticks;
    nvt_stylus_gate_pen_release(&g, 5000ULL); /* repeated OOR must not extend */
    CHECK(g.hold_until_ticks == deadline);
    CHECK(nvt_stylus_gate_suppressed(&g, deadline - 1ULL) == 1);
    CHECK(nvt_stylus_gate_suppressed(&g, deadline) == 0);

    /* Reset clears both state and hold deadline. */
    nvt_stylus_gate_reset(&g, HOST_TIMER_HZ);
    CHECK(g.active == 0U && g.hold_until_ticks == 0ULL);
    CHECK(nvt_stylus_gate_suppressed(&g, HOST_TIMER_HZ) == 0);
}

/* ------------------------------------------------------------------------- */
/* 1. Baseline 10-finger + lift + malformed sanity                            */
/* ------------------------------------------------------------------------- */
static void test_normal_multitouch_and_lift(void) {
    setup_ext();
    uint8_t pkt[NVT_FINGER_PKT_LEN];
    HID_TOUCH_REPORT rep;

    pkt_clear(pkt);
    pkt_add(pkt, 1, 2000, 3000, 1);
    rep = expect_touch_report(pkt);
    CHECK(rep.report_id == REPORT_ID_TOUCH);
    CHECK(rep.contact_count == 1U);
    CHECK(rep.contacts[0].id == 1U && rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 3000U && rep.contacts[0].y == 19199U);

    /* Add second finger. */
    pkt_add(pkt, 2, 10000, 20000, 1);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 2U);
    const HID_CONTACT *c1 = contact_by_id(&rep, 1U);
    const HID_CONTACT *c2 = contact_by_id(&rep, 2U);
    CHECK(c1 && c1->flags == 0x07U && c1->x == 3000U && c1->y == 19199U);
    CHECK(c2 && c2->flags == 0x07U && c2->x == 20000U && c2->y == 11199U);

    /* Move finger 1. */
    pkt_add(pkt, 1, 2100, 3100, 2);
    rep = expect_touch_report(pkt);
    c1 = contact_by_id(&rep, 1U);
    c2 = contact_by_id(&rep, 2U);
    CHECK(rep.contact_count == 2U);
    CHECK(c1 && c1->flags == 0x07U && c1->x == 3100U && c1->y == 19099U);
    CHECK(c2 && c2->flags == 0x07U && c2->x == 20000U && c2->y == 11199U);

    /* Lift both: one clean flags=0x04 report, then silence. */
    pkt_clear(pkt);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 2U);
    c1 = contact_by_id(&rep, 1U);
    c2 = contact_by_id(&rep, 2U);
    CHECK(c1 && c1->flags == 0x04U && c1->x == 3100U && c1->y == 19099U);
    CHECK(c2 && c2->flags == 0x04U && c2->x == 20000U && c2->y == 11199U);
    CHECK(g_ext.prev_mask == 0U);
    expect_no_touch_report(pkt);

    /* Full 10-finger spread still passes untouched (no stylus, no Hall). */
    pkt_10_finger(pkt);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == MAX_CONTACTS);
    for (unsigned i = 0; i < MAX_CONTACTS; i++) {
        const HID_CONTACT *c = contact_by_id(&rep, (uint8_t)(i + 1U));
        CHECK(c != NULL);
        if (c) {
            CHECK(c->flags == 0x07U);
            CHECK(c->x == 1500U + i * 2800U);
            CHECK(c->y == 21199U - (1000U + i * 1900U));
        }
    }
    CHECK(g_ext.palm_frames == 0U);

    /* Lift all 10 then verify a malformed frame never emits. */
    pkt_clear(pkt);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == MAX_CONTACTS);
    for (unsigned i = 0; i < MAX_CONTACTS; i++) CHECK(rep.contacts[i].flags == 0x04U);
    CHECK(g_ext.prev_mask == 0U);

    pkt_clear(pkt);
    pkt_add(pkt, 1, 25000, 1000, 1); /* raw_x >= 21200 -> malformed */
    expect_no_touch_report(pkt);
}

/* ------------------------------------------------------------------------- */
/* 2. Stylus in range / tip down lifts held fingers and suppresses            */
/* ------------------------------------------------------------------------- */
static void test_stylus_in_range_lifts_and_suppresses_fingers(void) {
    setup_ext();
    uint8_t pkt[NVT_FINGER_PKT_LEN];
    uint8_t pen[NVT_PEN_SUBREPORT];
    HID_TOUCH_REPORT rep;
    HID_PEN_REPORT prep;

    pkt_clear(pkt);
    pkt_add(pkt, 1, 2000, 3000, 1);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x07U);
    CHECK(g_ext.prev_mask == 0x1U);

    /* Stylus enters range (hover, InRange only) while finger 1 is held down. */
    pen_build(pen, 0x01, 1000, 2000, 0, 10, -20, 0, 40, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.report_id == REPORT_ID_PEN);
    CHECK(prep.flags == 0x02U); /* InRange, no Tip */
    CHECK(prep.x == 2000U && prep.y == 20199U);
    CHECK(prep.pressure == 0U);
    CHECK(prep.tilt_x == -20 && prep.tilt_y == -10);
    CHECK(g_ext.pen_in_range == 1);
    CHECK(g_ext.pen_reports == 1U);
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, g_host_cntpct) == 1);

    /* Held finger must be released cleanly (flags=0x04) even though the
     * resting finger is still reported by the digitizer. */
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U);
    CHECK(rep.contacts[0].id == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 3000U && rep.contacts[0].y == 19199U);
    CHECK(g_ext.prev_mask == 0U);

    /* Subsequent finger frames while the pen is in range emit nothing. */
    expect_no_touch_report(pkt);
    CHECK(g_ext.prev_mask == 0U);

    /* Tip down (with barrel button) stays suppressed and reports tip pressure. */
    g_host_cntpct += HOST_FRAME_TICKS;
    pen_build(pen, 0x01, 1500, 2500, 4000, -5, 7, 0x01, 0, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.flags == (0x01U | 0x02U | 0x04U)); /* Tip + InRange + Barrel */
    CHECK(prep.x == 2500U && prep.y == 19699U);
    CHECK(prep.pressure == 1000U); /* 4000 >> 2 */
    CHECK(prep.tilt_x == 7 && prep.tilt_y == 5);
    expect_no_touch_report(pkt);

    /* Eraser (second barrel button sets Invert + Eraser, Tip stays set). */
    g_host_cntpct += HOST_FRAME_TICKS;
    pen_build(pen, 0x01, 1600, 2600, 8000, 0, 0, 0x02, 0, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.flags == 0x1BU); /* Tip|InRange|Invert|Eraser */
    CHECK(prep.pressure == 2000U);
    expect_no_touch_report(pkt);
}

/* ------------------------------------------------------------------------- */
/* 3. 250 ms hysteresis after stylus leaves range                             */
/* ------------------------------------------------------------------------- */
static void test_stylus_250ms_hysteresis_release(void) {
    setup_ext();
    uint8_t pkt[NVT_FINGER_PKT_LEN];
    uint8_t pen[NVT_PEN_SUBREPORT];
    HID_TOUCH_REPORT rep;
    HID_PEN_REPORT prep;

    /* Finger down, then pen enters range: held finger is lifted once. */
    pkt_clear(pkt);
    pkt_add(pkt, 1, 2000, 3000, 1);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U);

    uint64_t t0 = g_host_cntpct;
    pen_build(pen, 0x01, 1000, 2000, 0, 4, -6, 0, 40, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.flags == 0x02U);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(g_ext.prev_mask == 0U);

    /* Keep the stylus hovering for 40 frames (~333 ms > 250 ms): each active
     * sample refreshes the hysteresis deadline, so fingers stay suppressed. */
    for (unsigned i = 0; i < 40U; i++) {
        g_host_cntpct += HOST_FRAME_TICKS;
        pen_build(pen, 0x01, 1000U + i, 2000U + i, 0, 0, 0, 0, 40, 0);
        handle_pen_subreport(&g_ext, pen); /* no pen IRP: state still updates */
    }
    CHECK((g_host_cntpct - t0) > 4800000ULL);
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, g_host_cntpct) == 1);
    expect_no_touch_report(pkt);

    /* Last hover sample: raw_x=1039, raw_y=2039 -> x=2039, y=21199-1039=20160. */
    uint64_t t_rel = g_host_cntpct + HOST_FRAME_TICKS;
    g_host_cntpct = t_rel;
    pen_build(pen, 0xFF, 0, 0, 0, 0, 0, 0, 0, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.report_id == REPORT_ID_PEN);
    CHECK(prep.flags == 0U);
    CHECK(prep.pressure == 0U);
    CHECK(prep.x == 2039U && prep.y == 20160U);
    CHECK(prep.tilt_x == 0 && prep.tilt_y == 0);
    CHECK(g_ext.pen_in_range == 0);
    CHECK(g_ext.pen_release_pending == FALSE);
    CHECK(g_ext.stylus_gate.active == 0U);
    CHECK(g_ext.stylus_gate.hold_until_ticks == t_rel + 4800000ULL);

    /* Repeated out-of-range subreports during the hold must not extend it. */
    g_host_cntpct = t_rel + 2000000ULL;
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, g_host_cntpct) == 1);
    handle_pen_subreport(&g_ext, pen);
    CHECK(g_ext.stylus_gate.hold_until_ticks == t_rel + 4800000ULL);
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, g_host_cntpct) == 1);

    /* 249.9999 ms after release: still suppressed. */
    g_host_cntpct = t_rel + 4799999ULL;
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, g_host_cntpct) == 1);
    expect_no_touch_report(pkt);
    CHECK(g_ext.prev_mask == 0U);

    /* Exactly 250 ms after release: fingers work immediately again. */
    g_host_cntpct = t_rel + 4800000ULL;
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, g_host_cntpct) == 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U);
    CHECK(rep.contacts[0].id == 1U && rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 3000U && rep.contacts[0].y == 19199U);

    /* 10-finger operation is intact after the hysteresis window ends. */
    uint8_t pkt10[NVT_FINGER_PKT_LEN];
    pkt_10_finger(pkt10);
    rep = expect_touch_report(pkt10);
    CHECK(rep.contact_count == MAX_CONTACTS);
    for (unsigned i = 0; i < MAX_CONTACTS; i++) {
        const HID_CONTACT *c = contact_by_id(&rep, (uint8_t)(i + 1U));
        CHECK(c != NULL);
        if (c) CHECK(c->flags == 0x07U);
    }
    CHECK(g_ext.palm_frames == 0U);

    /* Counter wrap-around: hold deadline crosses UINT64_MAX safely. */
    setup_ext();
    uint64_t near_wrap = UINT64_MAX - 1000ULL;
    g_host_cntpct = near_wrap;
    pen_build(pen, 0x01, 1200, 2200, 0, 0, 0, 0, 40, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.flags == 0x02U);
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, near_wrap) == 1);
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, near_wrap + 4799999ULL) == 1);
    CHECK(nvt_stylus_gate_suppressed(&g_ext.stylus_gate, near_wrap + 4800000ULL) == 0);
    g_host_cntpct = near_wrap + 4799999ULL;
    expect_no_touch_report(pkt);
    g_host_cntpct = near_wrap + 4800000ULL;
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x07U);
}

/* ------------------------------------------------------------------------- */
/* 4a. Hall lid-closed suppresses finger touches                              */
/* ------------------------------------------------------------------------- */
static void test_hall_closed_suppresses_fingers(void) {
    setup_ext();
    uint8_t pkt[NVT_FINGER_PKT_LEN];
    HID_TOUCH_REPORT rep;

    pkt_clear(pkt);
    pkt_add(pkt, 1, 2000, 3000, 1);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U);
    CHECK(g_ext.prev_mask == 0x1U);

    /* Cover closes. */
    TouchHallCallback(&g_ext, (PVOID)&g_host_cntfrq, NULL);
    CHECK(g_ext.hall_closed == 1);

    /* Service must lift the held finger cleanly (flags=0x04) once. */
    TEST_IRP lift;
    int before = g_complete_count;
    CHECK(queue_irp(&g_ext.touch_read, &lift, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(was_completed(&lift, before));
    memcpy(&rep, lift.buf, sizeof(rep));
    CHECK(rep.report_id == REPORT_ID_TOUCH);
    CHECK(rep.contact_count == 1U);
    CHECK(rep.contacts[0].id == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 3000U && rep.contacts[0].y == 19199U);
    CHECK(g_ext.prev_mask == 0U);

    /* While closed, finger packets are ignored and no reports are emitted. */
    expect_no_touch_report(pkt);
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    expect_no_touch_report(pkt);
    CHECK(g_ext.prev_mask == 0U);

    /* Cover opens: normal touch resumes immediately. */
    TouchHallCallback(&g_ext, NULL, NULL);
    CHECK(g_ext.hall_closed == 0);
    CHECK(touch_service_cover_closed(&g_ext) == FALSE);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x07U);
}

/* ------------------------------------------------------------------------- */
/* 4b. Hall lid-closed releases + gates BOTH stylus and fingers               */
/* ------------------------------------------------------------------------- */
static void test_hall_closed_gates_pen_and_fingers(void) {
    setup_ext();
    uint8_t pkt[NVT_FINGER_PKT_LEN];
    uint8_t pen[NVT_PEN_SUBREPORT];
    HID_TOUCH_REPORT rep;
    HID_PEN_REPORT prep;

    /* Finger held down, then pen tip down (palm-resting-while-writing state).
     * No finger frame is processed after pen tip-down, so prev_mask stays 1
     * until Hall close must lift it. */
    pkt_clear(pkt);
    pkt_add(pkt, 1, 2000, 3000, 1);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U);
    CHECK(g_ext.prev_mask == 0x1U);

    pen_build(pen, 0x01, 2500, 4000, 6000, 12, -9, 0x01, 0, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.flags == 0x07U); /* Tip + InRange + Barrel */
    CHECK(prep.x == 4000U && prep.y == 18699U);
    CHECK(prep.pressure == 1500U); /* 6000 >> 2 */
    CHECK(prep.tilt_x == -9 && prep.tilt_y == -12);
    CHECK(g_ext.pen_in_range == 1);
    CHECK(g_ext.prev_mask == 0x1U);
    CHECK(g_ext.stylus_gate.active == 1U);

    /* Close the magnetic cover. */
    TouchHallCallback(&g_ext, (PVOID)&g_host_cntfrq, NULL);
    CHECK(g_ext.hall_closed == 1);

    /* Queue both read IRPs: one service pass must emit clean pen release AND
     * clean finger lift. */
    TEST_IRP pen_rel, touch_lift;
    int before = g_complete_count;
    CHECK(queue_irp(&g_ext.pen_read, &pen_rel, sizeof(HID_PEN_REPORT)) == STATUS_PENDING);
    CHECK(queue_irp(&g_ext.touch_read, &touch_lift, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(g_complete_count == before + 2);

    CHECK(pen_rel.irp.IoStatus.Status == STATUS_SUCCESS);
    CHECK(pen_rel.irp.IoStatus.Information == sizeof(HID_PEN_REPORT));
    memcpy(&prep, pen_rel.buf, sizeof(prep));
    CHECK(prep.report_id == REPORT_ID_PEN);
    CHECK(prep.flags == 0U);
    CHECK(prep.x == 4000U && prep.y == 18699U);
    CHECK(prep.pressure == 0U);
    CHECK(prep.tilt_x == -9 && prep.tilt_y == -12);

    CHECK(touch_lift.irp.IoStatus.Status == STATUS_SUCCESS);
    CHECK(touch_lift.irp.IoStatus.Information == sizeof(HID_TOUCH_REPORT));
    memcpy(&rep, touch_lift.buf, sizeof(rep));
    CHECK(rep.report_id == REPORT_ID_TOUCH);
    CHECK(rep.contact_count == 1U);
    CHECK(rep.contacts[0].id == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 3000U && rep.contacts[0].y == 19199U);

    CHECK(g_ext.pen_in_range == 0);
    CHECK(g_ext.pen_release_pending == FALSE);
    CHECK(g_ext.prev_mask == 0U);
    CHECK(g_ext.stylus_gate.active == 0U);
    CHECK(g_ext.stylus_gate.hold_until_ticks == 0ULL);

    /* While the cover is closed, active pen subreports are suppressed, do not
     * alter pen state/counters, and invalid subreports are ignored silently. */
    uint32_t reports_before = g_ext.pen_reports;
    uint32_t errors_before = g_ext.pen_errors;
    pen_build(pen, 0x01, 3000, 5000, 7000, 0, 0, 0, 0, 0);
    expect_no_pen_report(pen);
    CHECK(g_ext.pen_reports == reports_before);
    CHECK(g_ext.pen_errors == errors_before);
    CHECK(g_ext.pen_in_range == 0);
    CHECK(g_ext.stylus_gate.active == 0U);

    uint8_t bad_pen[NVT_PEN_SUBREPORT];
    pen_build(bad_pen, 0x01, 3000, 5000, 7000, 0, 0, 0, 0, 0);
    bad_pen[13] ^= 0x55U; /* corrupt checksum */
    expect_no_pen_report(bad_pen);
    CHECK(g_ext.pen_errors == errors_before);

    expect_no_touch_report(pkt);

    /* Service is idempotent while closed (no queued IRPs -> no completions). */
    int idle_before = g_complete_count;
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(g_complete_count == idle_before);

    /* Cover opens: normal finger AND stylus operation resume; active stylus
     * once again suppresses fingers. */
    TouchHallCallback(&g_ext, NULL, NULL);
    CHECK(g_ext.hall_closed == 0);
    CHECK(touch_service_cover_closed(&g_ext) == FALSE);

    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x07U);
    CHECK(g_ext.prev_mask == 0x1U);

    pen_build(pen, 0x01, 2600, 4100, 5000, 1, 2, 0, 0, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.flags == 0x03U); /* Tip + InRange */
    CHECK(prep.x == 4100U && prep.y == 18599U);
    CHECK(prep.pressure == 1250U); /* 5000 >> 2 */
    CHECK(g_ext.pen_in_range == 1);

    /* Finger held before pen became active is lifted and suppressed again. */
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(g_ext.prev_mask == 0U);
    expect_no_touch_report(pkt);
}

/* ------------------------------------------------------------------------- */
/* 4c. Hall closed with no pending pen IRP retries the pen release cleanly     */
/* ------------------------------------------------------------------------- */
static void test_hall_closed_pen_release_retries(void) {
    setup_ext();
    uint8_t pen[NVT_PEN_SUBREPORT];
    HID_PEN_REPORT prep;

    pen_build(pen, 0x01, 2200, 3300, 4000, 3, -4, 0, 0, 0);
    prep = expect_pen_report(pen);
    CHECK(prep.flags == 0x03U);
    CHECK(prep.x == 3300U && prep.y == 18999U);
    CHECK(g_ext.pen_in_range == 1);
    CHECK(g_ext.pen_have_last == TRUE);

    TouchHallCallback(&g_ext, (PVOID)1, NULL);
    CHECK(g_ext.hall_closed == 1);

    /* No pen read IRP pending: release stays pending and is retried on the
     * next service pass (worker runs every frame while cover is closed). */
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(g_ext.pen_in_range == 1);
    CHECK(g_ext.pen_release_pending == TRUE);
    CHECK(g_ext.stylus_gate.active == 0U);

    /* Host posts a pen read IRP: next pass emits the clean zero release. */
    TEST_IRP pen_rel;
    int before = g_complete_count;
    CHECK(queue_irp(&g_ext.pen_read, &pen_rel, sizeof(HID_PEN_REPORT)) == STATUS_PENDING);
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(was_completed(&pen_rel, before));
    memcpy(&prep, pen_rel.buf, sizeof(prep));
    CHECK(prep.report_id == REPORT_ID_PEN);
    CHECK(prep.flags == 0U && prep.pressure == 0U);
    CHECK(prep.x == 3300U && prep.y == 18999U);
    CHECK(prep.tilt_x == -4 && prep.tilt_y == -3);
    CHECK(g_ext.pen_in_range == 0);
    CHECK(g_ext.pen_release_pending == FALSE);

    /* No duplicate release emitted on subsequent passes. */
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(g_complete_count == before + 1);

    TouchHallCallback(&g_ext, NULL, NULL);
    CHECK(touch_service_cover_closed(&g_ext) == FALSE);
}

/* ------------------------------------------------------------------------- */
/* 5. Hall closed with nothing active emits nothing                           */
/* ------------------------------------------------------------------------- */
static void test_hall_closed_idle_no_reports(void) {
    setup_ext();
    TouchHallCallback(&g_ext, (PVOID)&g_host_cntfrq, NULL);
    TEST_IRP touch_irp, pen_irp;
    int before = g_complete_count;
    CHECK(queue_irp(&g_ext.touch_read, &touch_irp, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    CHECK(queue_irp(&g_ext.pen_read, &pen_irp, sizeof(HID_PEN_REPORT)) == STATUS_PENDING);
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(g_complete_count == before);
    CHECK(g_ext.touch_read.Count == 1U);
    CHECK(g_ext.pen_read.Count == 1U);
    CHECK(touch_take_read(&g_ext.touch_read) == &touch_irp.irp);
    CHECK(touch_take_read(&g_ext.pen_read) == &pen_irp.irp);
    TouchHallCallback(&g_ext, NULL, NULL);
}

/* ------------------------------------------------------------------------- */
/* 6. v2.8.6.0 micro-jitter tap deadzone + breakout-to-raw drag               */
/* ------------------------------------------------------------------------- */
static void test_tap_deadzone_stabilization_and_breakout(void) {
    setup_ext();
    uint8_t pkt[NVT_FINGER_PKT_LEN];
    HID_TOUCH_REPORT rep;

    /* Fresh touch-down anchors at the first reported coordinate. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15000, 10000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.tap_filter[0].active == 1U && g_ext.tap_filter[0].broken_out == 0U);

    /* 36-unit jitter inside the 3-4 px deadzone: rock-steady anchor, zero micro-drag. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15030, 10020, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);

    /* Diagonal 56.6 units (< 60 breakout) still locked. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15040, 10040, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);

    /* 59 units locked; 60 units breaks out to raw on the same frame. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15059, 10000, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15060, 10000, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15060U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.tap_filter[0].broken_out == 1U);

    /* Breakout -> swipe/scroll raw 1:1 with zero smoothing lag, no re-lock. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15280, 10035, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15280U && rep.contacts[0].y == 10035U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15285, 10035, 2, 0); /* tiny follow-up still raw 1:1 */
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15285U && rep.contacts[0].y == 10035U);

    /* Lift carries last reported coordinate and resets the filter. */
    pkt_clear(pkt);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 15285U && rep.contacts[0].y == 10035U);
    CHECK(g_ext.tap_filter[0].active == 0U && g_ext.tap_filter[0].broken_out == 0U);

    /* Next tap re-anchors at the new location. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 16000, 12000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 16000U && rep.contacts[0].y == 12000U);
    pkt_clear(pkt);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x04U);

    /* Broad/heavy contact (weight 80): adaptive breakout grows to 65 units. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15000, 10000, 1, 80);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15064, 10000, 2, 80);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15065, 10000, 2, 80);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15065U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.tap_locked_frames > 0U);
}

/* ------------------------------------------------------------------------- */
/* 7. v2.8.6.0 bezel edge accidental palm rejection                           */
/* ------------------------------------------------------------------------- */
static void test_bezel_palm_rejection_and_inward_swipe(void) {
    setup_ext();
    uint8_t pkt[NVT_FINGER_PKT_LEN];
    HID_TOUCH_REPORT rep;

    /* Wide/heavy grip on left bezel (outermost 2% X margin) rejected frame 1. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 250, 10000, 1, 60);
    expect_no_touch_report(pkt);
    CHECK(g_ext.prev_mask == 0U);
    CHECK(g_ext.grip_frames == 1U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 252, 10000, 2, 60);
    expect_no_touch_report(pkt);
    CHECK(g_ext.prev_mask == 0U);

    /* Wide grip on right bezel rejected as well. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 29750, 10000, 1, 70);
    expect_no_touch_report(pkt);
    CHECK(g_ext.grip_frames == 3U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt); /* idle frame resets per-slot gates */

    /* Ordinary short tap on the left bezel passes with stable tap-lock coords. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 300, 10000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 300U && rep.contacts[0].y == 10000U);
    for (unsigned f = 0; f < 5U; f++) {
        pkt_clear(pkt);
        pkt_add_hid(pkt, 1, 300U + f * 2U, 10000U + (f & 1U), 2, 0);
        rep = expect_touch_report(pkt);
        CHECK(rep.contacts[0].flags == 0x07U);
        CHECK(rep.contacts[0].x == 300U && rep.contacts[0].y == 10000U);
    }
    pkt_clear(pkt);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 300U && rep.contacts[0].y == 10000U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt);

    /* Stationary low-velocity grip latches after dwell and lifts cleanly once. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 120, 10000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 120U);
    for (unsigned f = 1; f < NVT_BEZEL_STILL_FRAMES; f++) {
        pkt_clear(pkt);
        pkt_add_hid(pkt, 1, 120, 10000, 2, 0);
        rep = expect_touch_report(pkt);
        CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 120U);
    }
    /* Next stationary frame reaches the latch: grip rejected -> clean lift. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 120, 10000, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 120U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.prev_mask == 0U);
    /* Continued resting grip stays suppressed silently. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 121, 10000, 2, 0);
    expect_no_touch_report(pkt);
    CHECK(g_ext.prev_mask == 0U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt);

    /* Deliberate inward swipe from left bezel: escape, raw 1:1, never re-suppressed. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 200, 10000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 200U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 350, 10000, 2, 0); /* inward 150 units >= breakout */
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 350U);
    CHECK(g_ext.bezel_gate[0].escaped == 1U);
    /* Pausing while still inside the margin must not re-suppress the swipe. */
    for (unsigned f = 0; f < NVT_BEZEL_STILL_FRAMES + 4U; f++) {
        pkt_clear(pkt);
        pkt_add_hid(pkt, 1, 350, 10000, 2, 0);
        rep = expect_touch_report(pkt);
        CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 350U);
    }
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 900, 10000, 2, 0); /* leaves bezel margin */
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 900U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt);

    /* Wide grip suppressed on contact frame escapes when swiped inward. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 250, 10000, 1, 80);
    expect_no_touch_report(pkt);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 500, 10000, 2, 80);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 500U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.bezel_gate[0].escaped == 1U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt);

    /* Right bezel inward swipe (decreasing X) passes raw 1:1. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 29800, 10000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 29800U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 29600, 10000, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 29600U);
    CHECK(g_ext.bezel_gate[0].escaped == 1U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt);

    /* Wide contacts away from the bezel margin pass untouched. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 1500, 10000, 1, 200);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 1500U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt);
    CHECK(g_ext.grip_frames > 0U);
}

/* ------------------------------------------------------------------------- */
/* 8. v2.8.6.0 clean S0ix / D3 suspend & D0 resume all-contacts lift          */
/* ------------------------------------------------------------------------- */
static void test_suspend_lift_all_and_filter_reset(void) {
    setup_ext();
    uint8_t pkt[NVT_FINGER_PKT_LEN];
    HID_TOUCH_REPORT rep;

    /* Finger down with tap-lock state active. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15000, 10000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 15000U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15020, 10010, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.prev_mask == 1U);

    /* Enter S0ix/D3 suspend: worker emits clean all-fingers-up and resets filters. */
    TEST_IRP lift;
    int before = g_complete_count;
    CHECK(queue_irp(&g_ext.touch_read, &lift, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    touch_release_all_contacts(&g_ext);
    CHECK(was_completed(&lift, before));
    memcpy(&rep, lift.buf, sizeof(rep));
    CHECK(rep.report_id == REPORT_ID_TOUCH);
    CHECK(rep.contact_count == 1U && rep.contacts[0].id == 1U);
    CHECK(rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.prev_mask == 0U);
    CHECK(g_ext.tap_filter[0].active == 0U && g_ext.tap_filter[0].broken_out == 0U);
    CHECK(g_ext.bezel_gate[0].active == 0U);

    /* Idempotent: no dangling lift with no contacts down. */
    expect_no_touch_report(NULL);

    /* After filter reset, a fresh contact anchors at its own new coordinate. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 16000, 12000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 16000U && rep.contacts[0].y == 12000U);

    /* Display-off transition (Modern Standby/S0ix path) suspends and lifts cleanly. */
    ULONG disp_off = 0;
    __atomic_store_n(&g_ext.disp_seen_on, 1L, __ATOMIC_RELEASE);
    CHECK(TouchDispCb(kTouchGuidConsoleDisplayState, &disp_off, sizeof(disp_off), &g_ext) == STATUS_SUCCESS);
    CHECK(g_ext.display_off == 1);
    CHECK(touch_is_suspended(&g_ext));
    TEST_IRP lift2;
    before = g_complete_count;
    CHECK(queue_irp(&g_ext.touch_read, &lift2, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    touch_release_all_contacts(&g_ext);
    CHECK(was_completed(&lift2, before));
    memcpy(&rep, lift2.buf, sizeof(rep));
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 16000U && rep.contacts[0].y == 12000U);
    CHECK(g_ext.prev_mask == 0U);

    /* Display-on resume clears suspend state. */
    ULONG disp_on = 1;
    CHECK(TouchDispCb(kTouchGuidConsoleDisplayState, &disp_on, sizeof(disp_on), &g_ext) == STATUS_SUCCESS);
    CHECK(g_ext.display_off == 0);
    CHECK(!touch_is_suspended(&g_ext));

    /* D0 wake: no phantom contact; new touch reports exact raw coordinates. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 17000, 11000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 17000U && rep.contacts[0].y == 11000U);
    pkt_clear(pkt);
    rep = expect_touch_report(pkt);
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(g_ext.prev_mask == 0U);
}

/* ------------------------------------------------------------------------- */
/* 9. v2.8.6.0 TouchPower D3/D0 arms lift-all + Hall lid-close resets filters  */
/* ------------------------------------------------------------------------- */
static void test_touchpower_d3_d0_and_hall_filter_reset(void) {
    setup_ext();
    g_ext.started = 1;
    HID_DEVICE_EXTENSION hde;
    memset(&hde, 0, sizeof(hde));
    hde.MiniDeviceExtension = &g_ext;
    DEVICE_OBJECT fdo;
    memset(&fdo, 0, sizeof(fdo));
    fdo.DeviceExtension = &hde;
    IO_STACK_LOCATION stacks[2];
    memset(stacks, 0, sizeof(stacks));
    IRP irp;
    memset(&irp, 0, sizeof(irp));
    irp.Tail.CurrentStackLocation = &stacks[0];
    stacks[0].MinorFunction = IRP_MN_SET_POWER;
    stacks[0].Parameters.Power.Type = DevicePowerState;
    stacks[0].Parameters.Power.State = PowerDeviceD3;

    uint8_t pkt[NVT_FINGER_PKT_LEN];
    HID_TOUCH_REPORT rep;

    /* Finger down with tap lock state before D3 entry. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15000, 10000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 15000U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15020, 10005, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);

    /* Entering D3/S0ix: TouchPower arms lift_all_pending for the worker. */
    CHECK(TouchPower(&fdo, &irp) == STATUS_SUCCESS);
    CHECK(g_ext.in_d3 == 1);
    CHECK(g_ext.lift_all_pending == 1);
    CHECK(__atomic_load_n(&g_ext.resume_pending, __ATOMIC_ACQUIRE) == 0);

    /* Worker consumes the flag: clean all-fingers-up + filter reset. */
    TEST_IRP lift;
    int before = g_complete_count;
    CHECK(queue_irp(&g_ext.touch_read, &lift, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    CHECK(__atomic_exchange_n(&g_ext.lift_all_pending, 0L, __ATOMIC_ACQ_REL) != 0L);
    touch_release_all_contacts(&g_ext);
    CHECK(was_completed(&lift, before));
    memcpy(&rep, lift.buf, sizeof(rep));
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.prev_mask == 0U);
    CHECK(g_ext.tap_filter[0].active == 0U);

    /* D0 resume: arms lift-all + resume_pending; no stale point after wake. */
    memset(&stacks[0], 0, sizeof(stacks[0]));
    irp.Tail.CurrentStackLocation = &stacks[0];
    stacks[0].MinorFunction = IRP_MN_SET_POWER;
    stacks[0].Parameters.Power.Type = DevicePowerState;
    stacks[0].Parameters.Power.State = PowerDeviceD0;
    CHECK(TouchPower(&fdo, &irp) == STATUS_SUCCESS);
    CHECK(g_ext.in_d3 == 0);
    CHECK(g_ext.lift_all_pending == 1);
    CHECK(__atomic_load_n(&g_ext.resume_pending, __ATOMIC_ACQUIRE) == 1);
    expect_no_touch_report(NULL);
    CHECK(__atomic_exchange_n(&g_ext.lift_all_pending, 0L, __ATOMIC_ACQ_REL) != 0L);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 16500, 10500, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 16500U && rep.contacts[0].y == 10500U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt); /* lift */

    /* Hall lid-close: clean lift + filter reset; reopen re-anchors fresh. */
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15000, 10000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U && rep.contacts[0].x == 15000U);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 15025, 10008, 2, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);

    TouchHallCallback(&g_ext, (PVOID)&g_host_cntfrq, NULL);
    CHECK(g_ext.hall_closed == 1);
    TEST_IRP hall_lift;
    before = g_complete_count;
    CHECK(queue_irp(&g_ext.touch_read, &hall_lift, sizeof(HID_TOUCH_REPORT)) == STATUS_PENDING);
    CHECK(touch_service_cover_closed(&g_ext) == TRUE);
    CHECK(was_completed(&hall_lift, before));
    memcpy(&rep, hall_lift.buf, sizeof(rep));
    CHECK(rep.contact_count == 1U && rep.contacts[0].flags == 0x04U);
    CHECK(rep.contacts[0].x == 15000U && rep.contacts[0].y == 10000U);
    CHECK(g_ext.prev_mask == 0U);
    CHECK(g_ext.tap_filter[0].active == 0U && g_ext.bezel_gate[0].active == 0U);

    TouchHallCallback(&g_ext, NULL, NULL);
    CHECK(g_ext.hall_closed == 0);
    CHECK(touch_service_cover_closed(&g_ext) == FALSE);
    pkt_clear(pkt);
    pkt_add_hid(pkt, 1, 16000, 12000, 1, 0);
    rep = expect_touch_report(pkt);
    CHECK(rep.contacts[0].flags == 0x07U);
    CHECK(rep.contacts[0].x == 16000U && rep.contacts[0].y == 12000U);
    pkt_clear(pkt);
    emit_hid_report(&g_ext, pkt);
}

int main(void) {
    TEST_GROUP(test_gate_policy_ticks_and_bounds);
    TEST_GROUP(test_normal_multitouch_and_lift);
    TEST_GROUP(test_stylus_in_range_lifts_and_suppresses_fingers);
    TEST_GROUP(test_stylus_250ms_hysteresis_release);
    TEST_GROUP(test_hall_closed_suppresses_fingers);
    TEST_GROUP(test_hall_closed_gates_pen_and_fingers);
    TEST_GROUP(test_hall_closed_pen_release_retries);
    TEST_GROUP(test_hall_closed_idle_no_reports);
    TEST_GROUP(test_tap_deadzone_stabilization_and_breakout);
    TEST_GROUP(test_bezel_palm_rejection_and_inward_swipe);
    TEST_GROUP(test_suspend_lift_all_and_filter_reset);
    TEST_GROUP(test_touchpower_d3_d0_and_hall_filter_reset);

    printf("\n%d checks, %d groups, %d failures\n", g_checks, g_groups, g_fails);
    if (g_fails == 0) {
        printf("ALL NOVATEK TOUCH STYLUS/HALL GATE HOST TESTS PASSED!\n");
        return 0;
    }
    printf("NOVATEK TOUCH STYLUS/HALL GATE HOST TESTS FAILED!\n");
    return 1;
}