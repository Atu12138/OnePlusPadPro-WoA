/*
 * caihong_sensors.c - OPD2404 (SM8650) sensor engine for Windows on ARM64.
 *
 * QcomPower owns the ADSP SMEM GLink FIFO and relays the stock ADSP channels:
 *   - "IPCRTR" (4096 B x 8)  : QRTR -> Service Locator (0x40:0x101) + SEE SSC (0x190)
 *   - "fastrpcglink-apps-dsp": FastRPC reverse tunnel (apps_std VFS, registry
 *                              served from embedded OPD2404 persist registry blob)
 *
 * Sensor model (from OPD2404 stock registry served to ADSP sensorspd):
 *   ALS   : AMS tcs3701    SUID "ambient_light" (rounded/clamped 0..100000 lux, EMA smoothed)
 *   Accel : TDK icm4x607   SUID "accel" (ADSP orient -x,-y,+z -> QSH Android-portrait frame:
 *           +X_qsh = landscape UP, +Y_qsh = landscape LEFT, +Z_qsh = out of screen.
 *           Windows HID gravity = (+ay, -ax, -az) mG, i.e. -R*A_qsh, for Windows landscape
 *           frame +X=right, +Y=up, +Z=out; drives SDO auto-rotation for all 4 postures.)
 *   Gyro  : TDK icm4x607   SUID "gyro"  (same frame: mdps = (-wy, +wx, +wz))
 * Data is published to QcomSensors through the WinSheng* callback objects.
 * QRTR and FastRPC threads stay alive for the device lifetime; link loss re-runs
 * HELLO/SSC discovery/re-subscribe or FastRPC attach with bounded waits.
 * v3.0.10.0: event-driven QRTR/FastRPC wakeups (KeWaitForMultipleObjects on RX/work/stop
 * with adaptive 40ms active / 500ms-2000ms idle timeouts), no periodic synchronous log
 * flushes, display-off/D3 pause/resume of ADSP subscriptions (0 Hz cfg) without QRTR
 * teardown, host-feature gating, and 25 Hz Accel/Gyro + 5 Hz ALS fallback streaming.
 */
#include "win_nt_min.h"
#include <string.h>
#include "qsh_pb.h"
#include "qsh_als_proto.h"
#include "qcom_adsp/QcomQrtr.h"
#include "qcom_tftp_qrtr.h"
#include "CaihongAdspSensorIpc.h"
#include "CaihongSensorsRegistry.h"
#include "caihong_sensors.h"

#include "winsheng_klog.h"
extern WINSHENG_KLOG *SnsGetLog(void);
extern void SnsFlushLog(void);

__declspec(dllimport) NTSTATUS NTAPI KeWaitForMultipleObjects(
    ULONG Count, PVOID Object[], ULONG WaitType, ULONG WaitReason,
    ULONG WaitMode, BOOLEAN Alertable, PLARGE_INTEGER Timeout, PVOID WaitBlockArray);

#define SNS_TAG 0x434E5343u /* 'CSNC' */

static uint32_t s_strlen(const char *s) { uint32_t n = 0; while (s && s[n]) n++; return n; }
static int s_strcmp(const char *a, const char *b) {
    if (!a || !b) return a ? 1 : (b ? -1 : 0);
    while (*a && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}
static void s_strcpy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!dst || !cap) return;
    if (src) { while (src[i] && i + 1u < cap) { dst[i] = src[i]; i++; } }
    dst[i] = 0;
}
static int s_contains(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    uint32_t nl = s_strlen(needle);
    for (; *hay; hay++) {
        uint32_t i = 0;
        while (i < nl && hay[i] && hay[i] == needle[i]) i++;
        if (i == nl) return 1;
    }
    return 0;
}
static const char *s_basename(const char *path) {
    const char *p = path ? path : "";
    for (const char *q = p; *q; q++) if (*q == '/') p = q + 1;
    return p;
}
static uint64_t s_now_ms(void) {
    LARGE_INTEGER fq;
    LARGE_INTEGER c = KeQueryPerformanceCounter(&fq);
    if (!fq.QuadPart) return 0;
    return (uint64_t)((c.QuadPart * 1000ULL) / (uint64_t)fq.QuadPart);
}
static void sns_sleep_ms(uint32_t ms) {
    LARGE_INTEGER to;
    to.QuadPart = -10000LL * (LONGLONG)ms;
    (void)KeDelayExecutionThread(0, FALSE, &to);
}
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

static void sns_log_num_common(const char *tag, uint32_t a, uint32_t b, uint32_t c) {
    WINSHENG_KLOG *lg = SnsGetLog();
    if (!lg) return;
    klog_str(lg, tag);
    klog_str(lg, " a="); klog_u32(lg, a);
    klog_str(lg, " b="); klog_u32(lg, b);
    klog_str(lg, " c="); klog_u32(lg, c);
    klog_nl(lg);
}
/* Buffered log line: no synchronous FILE_WRITE_THROUGH flush. */
static void sns_log_num(const char *tag, uint32_t a, uint32_t b, uint32_t c) {
    sns_log_num_common(tag, a, b, c);
}
/* Boot / lifecycle / error log line: flushed once to disk. NEVER call periodically. */
static void sns_log_num_sync(const char *tag, uint32_t a, uint32_t b, uint32_t c) {
    sns_log_num_common(tag, a, b, c);
    SnsFlushLog();
}

static int32_t ieee754_to_milli(uint32_t bits) {
    const int neg = (bits >> 31) != 0;
    const int exp = (int)((bits >> 23) & 0xffu) - 127;
    const uint32_t frac = bits & 0x7fffffu;
    if (exp == 128) return 0;
    if (exp == -127 && frac == 0) return 0;
    uint64_t mant = (exp == -127) ? (uint64_t)frac : ((uint64_t)frac | (1ULL << 23));
    int shift = (exp == -127 ? -126 : exp) - 23;
    uint64_t scaled = mant * 1000ULL;
    uint64_t mag = 0;
    if (shift >= 0) {
        if (shift >= 30) mag = 2000000000ULL;
        else mag = scaled << shift;
    } else {
        const int rshift = -shift;
        if (rshift >= 63) mag = 0;
        else mag = (scaled + (1ULL << (rshift - 1))) >> rshift;
    }
    if (mag > 2000000000ULL) mag = 2000000000ULL;
    const int32_t s = (int32_t)mag;
    return neg ? -s : s;
}
static int32_t f32_to_milli(float f) {
    union { float f; uint32_t u; } u;
    u.f = f;
    return ieee754_to_milli(u.u);
}

static int link_ctl(PCALLBACK_OBJECT cb, uint32_t cmd, uint32_t active, const uint8_t *data, uint32_t len, uint32_t *chup_out) {
    if (!cb) return -99;
    CAIHONG_ADSP_LINK_REQ req;
    uint8_t *z = (uint8_t *)&req;
    for (uint32_t i = 0; i < sizeof(req); i++) z[i] = 0;
    req.Magic = CAIHONG_ADSP_IPC_MAGIC;
    req.Cmd = cmd;
    req.Active = active;
    req.Data = data;
    req.Length = len;
    ExNotifyCallback(cb, &req, NULL);
    if (chup_out) *chup_out = req.ChUp;
    if (cmd == CAIHONG_ADSP_CMD_SEND) return req.Result;
    return req.Status;
}

/* ====================== FastRPC reverse tunnel ====================== */
#define FRPC_SMMU_BASE        0x15000000ULL
#define FRPC_SMMU_SIZE        0x100000u
#define FRPC_DMA_BYTES        0x40000u
#define FRPC_SID_INDEX        4ULL
#define FRPC_ALIGN            128u
#define FRPC_PAGE_SIZE        4096u
#define FRPC_MAX_FD_LIST      16u
#define FRPC_MAX_CRC_LIST     64u
#define FRPC_PD_SENSORS       2u
#define FRPC_PD_NOTIFY_CTX    0xABCDABCDULL
#define FRPC_SLOT_BYTES       0x20000u
#define FRPC_LISTENER_BYTES   32768u
#define FRPC_MAX_OPEN_FILES   32u
#define FRPC_MAX_OPEN_DIRS    8u
#define FRPC_MAX_RW_FILES     64u
#define FRPC_RW_MAX_BYTES     16384u
#define FRPC_INIT_HANDLE      1u
#define FRPC_LISTENER_H       3u
#define FRPC_LISTENER1_H      7u
#define FRPC_REMOTECTL1_H     8u
#define AEE_BADSIZ            6
#define AEE_BADPARM           2
#define AEE_UNSUPPORTED       5
#define AEE_NOSUCH            39
#define ERRNO_ENOENT          2
#define ERRNO_EBADF           9

typedef struct __attribute__((packed)) {
    int32_t  client_id;
    int32_t  tid;
    uint64_t ctx;
    uint32_t handle;
    uint32_t sc;
    uint64_t addr;
    uint64_t size;
} FRPC_MSG;
typedef struct __attribute__((packed)) {
    uint64_t ctx;
    int32_t  retval;
    uint32_t pad;
} FRPC_RSP;
typedef struct { uint64_t pv, len; } FRPC_RBUF;
typedef struct { uint32_t num, pgidx; } FRPC_IBUF;
typedef struct { uint64_t addr, size; } FRPC_PAGE;
typedef struct { uint8_t *ptr; uint32_t len; } FRPC_ARG;
typedef struct {
    uint8_t used;
    char    name[64];
    uint32_t size;
    uint8_t *data;
} FRPC_RWFILE;
typedef struct {
    uint8_t used, is_rw, eof;
    const uint8_t *ro_data;
    uint32_t ro_size, pos;
    int32_t rw_idx;
} FRPC_OPENFILE;
typedef struct {
    uint8_t used, kind;
    uint32_t index;
} FRPC_OPENDIR;
typedef struct {
    uint8_t active, done;
    uint64_t ctx;
    int32_t retval;
} FRPC_PENDING;

static uint32_t frpc_scalars(uint32_t method, uint32_t inb, uint32_t outb) {
    return ((method & 0x1fu) << 24) | ((inb & 0xffu) << 16) | ((outb & 0xffu) << 8);
}
static uint32_t sc_method(uint32_t sc) { return (sc >> 24) & 0x1fu; }
static uint32_t sc_inb(uint32_t sc) { return (sc >> 16) & 0xffu; }
static uint32_t sc_outb(uint32_t sc) { return (sc >> 8) & 0xffu; }
static uint32_t sc_inh(uint32_t sc) { return (sc >> 4) & 0xfu; }
static uint32_t sc_outh(uint32_t sc) { return sc & 0xfu; }
static uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1u) & ~(a - 1u); }
static uint32_t rdreg(volatile uint8_t *b, uint32_t off) { return *(volatile uint32_t *)(b + off); }
static void wrreg(volatile uint8_t *b, uint32_t off, uint32_t v) { *(volatile uint32_t *)(b + off) = v; __asm__ volatile("dsb sy" ::: "memory"); }

typedef struct {
    uint8_t           started;
    volatile LONG     stop;
    volatile uint32_t inflight;      /* 0/1: fastrpc thread is actively waiting */
    KSPIN_LOCK        rx_lock, wake_lock;
    KEVENT            answer_ev;
    KEVENT            frpc_ev[2];
    volatile LONG     thread_done, reg_done;
    PVOID             thread_obj, reg_thread_obj;

    PCALLBACK_OBJECT  ctl_cb;
    PVOID             rx_reg;
    PCALLBACK_OBJECT  als_cb, acc_cb, gyro_cb;
    PCALLBACK_OBJECT  qrtr_rx_cb;

    volatile uint8_t *smmu_va;
    uint8_t          *dma_va;
    uint64_t          dma_pa, dma_dsp;
    uint32_t          smmu_bank;
    int16_t           added_smr[4];
    uint32_t          added_smr_count;

    FRPC_PENDING      pending[2];
    volatile uint32_t link_up;
    uint32_t          seq;

    FRPC_RWFILE       rw_files[FRPC_MAX_RW_FILES];
    uint8_t          *rw_pool;
    FRPC_OPENFILE     files[FRPC_MAX_OPEN_FILES];
    FRPC_OPENDIR      dirs[FRPC_MAX_OPEN_DIRS];
    uint8_t          *in_buf;
    uint8_t          *out_buf;
    volatile int32_t  stage;
    uint32_t          listener_handle, next2_mid, def_handle;
    int32_t           attach_rc, init2_rc, def_open_rc, def_reg_rc;

    /* QRTR engine */
    QSH_ALS_FILTER    als_filter;
    volatile LONG     resume_gen;
    volatile LONG     reconnect_req;
    uint32_t          qrtr_sessions;
    QcomQrtr          qrtr;
    QCOM_TFTP_SERVER  tftp;           /* service 0x1000 inst 2 = sensor_pd TFTP 0x1002 */
    uint32_t          tftp_logs;
    uint32_t          dbg_frpc_logs;
    uint32_t          dbg_qrtr_logs;
    uint32_t          dbg_qmi_logs;
    uint32_t          dbg_open_logs;
    uint32_t          dbg_suid_logs;
    uint32_t          dbg_suid_rx;
    uint32_t          dbg_parse_err;
    uint32_t          ssc_inds, ssc_resps;
    uint32_t          frpc_calls, frpc_open_ok, frpc_open_fail;
    uint32_t          frpc_reads, frpc_read_bytes;
    uint32_t          frpc_stats, frpc_stat_fail;
    uint32_t          frpc_readdirs, frpc_dir_entries, frpc_unsup;
    uint32_t          last_outer, last_mid;
    uint64_t          frpc_ready_ms;
    uint8_t           requery1, requery2;
    uint8_t          *qrtr_rx_ring;   /* 16 * 4112 */
    KSPIN_LOCK        qrtr_ring_lock;
    uint32_t          qrtr_head, qrtr_tail, qrtr_count;
    KEVENT            qrtr_ev;         /* RX packet queued */
    KEVENT            work_ev;         /* display/D3/host-feature state change */
    KEVENT            stop_ev;         /* engine stop */
    volatile LONG     qrtr_thread_done;
    PVOID             qrtr_thread_obj;
    uint8_t           qrtr_link_up;
    uint8_t           qrtr_hello_sent;
    uint8_t           ssc_found;
    uint32_t          ssc_node, ssc_port;
    uint16_t          qmi_txn;
    uint8_t           suid_queried;
    uint8_t           tried_alt_msgid;
    uint8_t           use_varint_msgid;
    uint64_t          last_query_ms;
    volatile LONG     display_on;      /* 1 = display on (default), 0 = console display off */
    volatile LONG     d3_active;       /* 1 = device in D3 */
    volatile LONG     host_en[3];      /* host SET_FEATURE enable: ALS=1, ACCEL=1, GYRO=0 */
    volatile LONG     state_gen;       /* state change sequence to force work_ev processing */
    uint8_t           link_active_applied;
    uint32_t          last_stats_sum;
    uint32_t          qrtr_tx_fail;
    PCALLBACK_OBJECT  qrtr_ctl_cb;
    PCALLBACK_OBJECT  frpc_ctl_cb;
    PCALLBACK_OBJECT  frpc_rx_obj;
    PVOID             frpc_rx_reg;
} SNS_CTX;

#define QRTR_RING_SLOTS 48u
#define QRTR_RING_PKT   4112u
#define SENS_ALS   0u
#define SENS_ACCEL 1u
#define SENS_GYRO  2u
#define SENS_COUNT 3u
#define SUB_NONE       0u
#define SUB_ACTIVE     1u
#define SUB_SUSPENDED  2u
/* IEEE-754 fixed32 sample-rate bits for SNS_STD_SENSOR_CONFIG (sns_std_sensor_config.sample_rate) */
#define QSH_RATE_BITS_5HZ   0x40a00000u /* 5.0 Hz  (ALS forced stream fallback) */
#define QSH_RATE_BITS_25HZ  0x41c80000u /* 25.0 Hz (Accel/Gyro active while display on) */
#define QSH_RATE_BITS_ZERO  0x00000000u /* 0.0 Hz  (pause/cancel ADSP stream) */
#define SNS_STATS_PERIOD_MS 600000ULL   /* 10 min buffered stats (never flushed) */
typedef struct {
    uint8_t  has_suid, sub_sent, sub_fallback;
    uint8_t  sub_state;
    uint64_t suid_lo, suid_hi;
    uint32_t events;
    uint32_t accuracy;
    int32_t  val_milli[4];
    uint32_t data_count;
    uint32_t dbg_data;
    uint32_t sub_retries;
    uint64_t last_ms;
    uint64_t sub_ms;
} SENS_SLOT;

static SNS_CTX g_Sns;
static const char *const g_SensNames[SENS_COUNT] = { "ambient_light", "accel", "gyro" };
static SENS_SLOT g_Slots[SENS_COUNT];
static const char *const g_QueryNames[5] = { "ambient_light", "accel", "gyro", "mag", "hall" };

static int sns_is_awake(SNS_CTX *s) {
    return __atomic_load_n(&s->display_on, __ATOMIC_ACQUIRE) != 0L &&
           __atomic_load_n(&s->d3_active, __ATOMIC_ACQUIRE) == 0L;
}

static VOID NTAPI frpc_rx_callback(PVOID ctx, PVOID a1, PVOID a2) {
    SNS_CTX *s = (SNS_CTX *)ctx;
    const uint8_t *data = (const uint8_t *)a1;
    uint32_t len = (uint32_t)(uintptr_t)a2;
    if (!s || !data || len < 12u) return;
    FRPC_RSP rsp;
    uint32_t cpy = len >= sizeof(rsp) ? (uint32_t)sizeof(rsp) : 12u;
    for (uint32_t i = 0; i < cpy; i++) ((uint8_t *)&rsp)[i] = data[i];
    if (rsp.ctx == FRPC_PD_NOTIFY_CTX) return;
    int matched = -1;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
    for (unsigned i = 0; i < 2u; i++) {
        if (s->pending[i].active && s->pending[i].ctx == rsp.ctx) {
            s->pending[i].retval = rsp.retval;
            s->pending[i].done = 1;
            matched = (int)i;
            break;
        }
    }
    KeReleaseSpinLock(&s->rx_lock, irql);
    if (matched >= 0) {
        KeSetEvent(&s->frpc_ev[matched], 0, FALSE);
    }
}

static const char kSocIdStr[] = "577\n";
static const char kHwPlatformStr[] = "MTP\n";
static const char kSubtypeStr[] = "0\n";
static const char kSubtypeNameStr[] = "Unknown\n";
static const char kPlatVerStr[] = "65536\n";
static const char kRevStr[] = "2.0\n";
static const char kVendorSnsRegCfg[] =
    "version=3\n"
    "file=hw_platform=/sys/devices/soc0/hw_platform\n"
    "file=platform_subtype=/sys/devices/soc0/platform_subtype\n"
    "file=platform_subtype_id=/sys/devices/soc0/platform_subtype_id\n"
    "file=platform_version=/sys/devices/soc0/platform_version\n"
    "file=soc_id=/sys/devices/soc0/soc_id\n"
    "file=input=json.lst\n"
    "file=revision=/sys/devices/soc0/revision\n"
    "file=config=/odm/etc/sensor/config\n"
    "file=output=/mnt/vendor/persist/sensors/registry/registry\n"
    "property=persist.vendor.sensors.enable.property=/mnt/vendor/persist/sensors/registry/file1\n"
    "property=persist.vendor.sensors.enable.property1=/mnt/vendor/persist/sensors/registry/file2\n";

static int reg_lookup(const CaihongRegEntry *tbl, uint32_t count, const char *base,
                      const uint8_t **ro, uint32_t *ro_sz, int64_t *mtime) {
    uint32_t lo = 0, hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        int cmp = s_strcmp(tbl[mid].name, base);
        if (cmp == 0) {
            *ro = kCaihongRegBlob + tbl[mid].offset;
            *ro_sz = tbl[mid].size;
            *mtime = tbl[mid].mtime;
            return 1;
        }
        if (cmp < 0) lo = mid + 1u;
        else hi = mid;
    }
    return 0;
}

static int frpc_lookup_file(SNS_CTX *s, const char *path, const uint8_t **ro, uint32_t *ro_sz, int32_t *rw_idx, int64_t *mtime) {
    *ro = NULL; *ro_sz = 0; *rw_idx = -1; *mtime = 1785921179LL;
    if (!path || !path[0]) return 0;
    if (s_strcmp(path, "/sys/devices/soc0/soc_id") == 0) { *ro = (const uint8_t *)kSocIdStr; *ro_sz = sizeof(kSocIdStr) - 1u; return 1; }
    if (s_strcmp(path, "/sys/devices/soc0/hw_platform") == 0) { *ro = (const uint8_t *)kHwPlatformStr; *ro_sz = sizeof(kHwPlatformStr) - 1u; return 1; }
    if (s_strcmp(path, "/sys/devices/soc0/platform_subtype_id") == 0) { *ro = (const uint8_t *)kSubtypeStr; *ro_sz = sizeof(kSubtypeStr) - 1u; return 1; }
    if (s_strcmp(path, "/sys/devices/soc0/platform_subtype") == 0) { *ro = (const uint8_t *)kSubtypeNameStr; *ro_sz = sizeof(kSubtypeNameStr) - 1u; return 1; }
    if (s_strcmp(path, "/sys/devices/soc0/platform_version") == 0) { *ro = (const uint8_t *)kPlatVerStr; *ro_sz = sizeof(kPlatVerStr) - 1u; return 1; }
    if (s_strcmp(path, "/sys/devices/soc0/revision") == 0) { *ro = (const uint8_t *)kRevStr; *ro_sz = sizeof(kRevStr) - 1u; return 1; }
    const char *base = s_basename(path);
    if (s_strcmp(base, "sns_reg_config") == 0 && !s_contains(path, "persist") && !s_contains(path, "registry/registry")) {
        *ro = (const uint8_t *)kVendorSnsRegCfg; *ro_sz = sizeof(kVendorSnsRegCfg) - 1u; return 1;
    }
    if (!base || !base[0]) return 0;
    for (uint32_t i = 0; i < FRPC_MAX_RW_FILES; i++) {
        if (s->rw_files[i].used && s_strcmp(s->rw_files[i].name, base) == 0) { *rw_idx = (int32_t)i; return 1; }
    }
    if (s_strcmp(base, "json.lst") == 0 && s_contains(path, "/odm/")) return 0;
    if (reg_lookup(kCaihongRegExtra, CAIHONG_REG_EXTRA_COUNT, base, ro, ro_sz, mtime)) return 1;
    if (s_contains(path, "/vendor/etc/sensors/config/") && s_contains(base, ".json")) {
        static const char stub[] = "{}\n";
        *ro = (const uint8_t *)stub; *ro_sz = sizeof(stub) - 1u; *mtime = 1785921179LL; return 1;
    }
    return reg_lookup(kCaihongRegEntries, CAIHONG_REG_COUNT, base, ro, ro_sz, mtime);
}

static int32_t frpc_open_file(SNS_CTX *s, const char *path, const char *mode, int32_t *fd_out) {
    int want_write = mode && (s_contains(mode, "w") || s_contains(mode, "a") || s_contains(mode, "+"));
    const uint8_t *ro = NULL; uint32_t ro_sz = 0; int32_t rw_idx = -1; int64_t mt = 0;
    int found = frpc_lookup_file(s, path, &ro, &ro_sz, &rw_idx, &mt);
    if (!found && !want_write) return ERRNO_ENOENT;
    int32_t slot = -1;
    for (uint32_t i = 0; i < FRPC_MAX_OPEN_FILES; i++) if (!s->files[i].used) { slot = (int32_t)i; break; }
    if (slot < 0) return AEE_BADSIZ;
    FRPC_OPENFILE *f = &s->files[slot];
    uint8_t *fz = (uint8_t *)f; for (uint32_t i = 0; i < sizeof(*f); i++) fz[i] = 0;
    if (want_write) {
        if (rw_idx < 0) {
            const char *base = s_basename(path);
            for (uint32_t i = 0; i < FRPC_MAX_RW_FILES; i++) {
                if (!s->rw_files[i].used) {
                    rw_idx = (int32_t)i;
                    s->rw_files[i].used = 1;
                    s_strcpy(s->rw_files[i].name, base, sizeof(s->rw_files[i].name));
                    s->rw_files[i].size = 0;
                    if (ro && ro_sz && mode && !s_contains(mode, "w")) {
                        uint32_t cp = ro_sz < FRPC_RW_MAX_BYTES ? ro_sz : FRPC_RW_MAX_BYTES;
                        memcpy(s->rw_files[i].data, ro, cp);
                        s->rw_files[i].size = cp;
                    }
                    break;
                }
            }
        } else if (rw_idx >= 0 && mode && s_contains(mode, "w")) {
            s->rw_files[rw_idx].size = 0;
        }
        f->used = 1;
        f->is_rw = (rw_idx >= 0) ? 1 : 0;
        f->rw_idx = rw_idx;
        f->pos = (f->is_rw && mode && s_contains(mode, "a")) ? s->rw_files[rw_idx].size : 0u;
    } else {
        f->used = 1;
        f->is_rw = (rw_idx >= 0) ? 1 : 0;
        f->rw_idx = rw_idx;
        f->ro_data = ro;
        f->ro_size = ro_sz;
        f->pos = 0;
    }
    *fd_out = slot + 1;
    return 0;
}

static int frpc_setup_smmu(SNS_CTX *s) {
    PHYSICAL_ADDRESS pa; pa.QuadPart = (LONGLONG)FRPC_SMMU_BASE;
    volatile uint8_t *base = (volatile uint8_t *)MmMapIoSpace(pa, FRPC_SMMU_SIZE, MmNonCached);
    if (!base) return 0;
    s->smmu_va = base;
    uint32_t idr0 = rdreg(base, 0x20), idr1 = rdreg(base, 0x24), idr2 = rdreg(base, 0x28);
    uint32_t count = (idr0 & 255u) > 128u ? 128u : (idr0 & 255u);
    uint32_t banks = idr1 & 255u;
    uint32_t pages = 1u << (((idr1 >> 28) & 7u) + 1u);
    if (!(idr0 & (1u << 30)) || !(idr2 & (1u << 12)) || (idr1 >> 31) ||
        !count || banks < 4u || banks > 128u || (pages + banks) * 4096u > FRPC_SMMU_SIZE) {
        sns_log_num_sync("[SNS] SMMU bad idr", idr0, idr1, idr2);
        return 0;
    }
    uint8_t used_bank[128];
    for (uint32_t i = 0; i < 128u; i++) used_bank[i] = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t smr = rdreg(base, 0x800u + 4u * i);
        if (!(smr & 0x80000000u)) continue;
        uint32_t s2cr = rdreg(base, 0xc00u + 4u * i);
        if (((s2cr >> 16) & 3u) == 0 && (s2cr & 255u) < banks) used_bank[s2cr & 255u] = 1;
    }
    uint32_t bank = banks;
    for (int b = (int)banks - 4; b >= 1; b--) {
        uint32_t ub = (uint32_t)b;
        if (used_bank[ub]) continue;
        uint32_t cb = (pages + ub) * 4096u;
        uint32_t sctlr = rdreg(base, cb);
        uint32_t cbar = rdreg(base, 0x1000u + 4u * ub);
        uint32_t cba2r = rdreg(base, 0x1800u + 4u * ub);
        if (!(sctlr & 1u) && cbar == 0 && cba2r == 0) { bank = ub; break; }
    }
    if (bank >= banks) { sns_log_num_sync("[SNS] SMMU no bank", banks, count, 0); return 0; }
    uint32_t cb = (pages + bank) * 4096u;
    wrreg(base, cb, 0u);
    wrreg(base, 0x1800u + 4u * bank, 1u);
    wrreg(base, 0x1000u + 4u * bank, 0x10000u);
    if (rdreg(base, cb) != 0u || rdreg(base, 0x1800u + 4u * bank) != 1u || rdreg(base, 0x1000u + 4u * bank) != 0x10000u) {
        sns_log_num_sync("[SNS] SMMU cb cfg fail", bank, rdreg(base, 0x1000u + 4u * bank), rdreg(base, 0x1800u + 4u * bank));
        return 0;
    }
    s->smmu_bank = bank;
    static const uint16_t sids[4] = { 0x1004u, 0x1084u, 0x1044u, 0x1064u };
    uint32_t mapped = 0;
    s->added_smr_count = 0;
    for (uint32_t k = 0; k < 4u; k++) {
        uint16_t sid = sids[k];
        uint32_t free_slot = count;
        int conflict = 0, reused = 0;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t smr = rdreg(base, 0x800u + 4u * i);
            if (!(smr & 0x80000000u)) { if (free_slot == count) free_slot = i; continue; }
            uint32_t mask = (smr >> 16) & 0x7fffu;
            if (((smr ^ sid) & 0x7fffu & ~mask) == 0) {
                uint32_t s2cr = rdreg(base, 0xc00u + 4u * i);
                if (!mask && ((s2cr >> 16) & 3u) == 0 && (s2cr & 255u) == bank) reused = 1;
                else conflict = 1;
                break;
            }
        }
        if (conflict) continue;
        if (!reused) {
            if (free_slot >= count) continue;
            wrreg(base, 0xc00u + 4u * free_slot, bank);
            if (rdreg(base, 0xc00u + 4u * free_slot) != bank) continue;
            wrreg(base, 0x800u + 4u * free_slot, 0x80000000u | sid);
            if (rdreg(base, 0x800u + 4u * free_slot) != (0x80000000u | sid)) continue;
            s->added_smr[s->added_smr_count++] = (int16_t)free_slot;
        }
        mapped |= (1u << k);
    }
    sns_log_num_sync("[SNS] SMMU ok bank/mapped", bank, mapped, s->added_smr_count);
    return mapped == 0xfu;
}

static int frpc_setup_dma(SNS_CTX *s) {
    PHYSICAL_ADDRESS lo; lo.QuadPart = 0;
    PHYSICAL_ADDRESS hi; hi.QuadPart = 0xFFFFFFFFLL;
    PHYSICAL_ADDRESS bnd; bnd.QuadPart = 0;
    uint8_t *va = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(FRPC_DMA_BYTES, lo, hi, bnd, MmNonCached);
    if (!va) return 0;
    for (uint32_t i = 0; i < FRPC_DMA_BYTES; i++) va[i] = 0;
    PHYSICAL_ADDRESS pa = MmGetPhysicalAddress(va);
    s->dma_va = va;
    s->dma_pa = (uint64_t)pa.QuadPart;
    s->dma_dsp = (s->dma_pa & 0xFFFFFFFFULL) | (FRPC_SID_INDEX << 32);
    __asm__ volatile("dsb sy" ::: "memory");
    return 1;
}

static int32_t frpc_invoke(SNS_CTX *s, uint32_t slot, int32_t client_id, uint32_t pd,
                           uint32_t handle, uint32_t sc, FRPC_ARG *args, uint32_t timeout_ms) {
    if (slot >= 2u || !s->dma_va) return -1;
    uint32_t inb = sc_inb(sc), outb = sc_outb(sc), n = inb + outb;
    if (n > 16u) return -2;
    uint8_t *slot_va = s->dma_va + slot * FRPC_SLOT_BYTES;
    uint64_t slot_dsp = s->dma_dsp + slot * FRPC_SLOT_BYTES;
    uint32_t meta_sz = (uint32_t)((sizeof(FRPC_RBUF) + sizeof(FRPC_IBUF) + sizeof(FRPC_PAGE)) * n) +
                       (uint32_t)(sizeof(uint64_t) * FRPC_MAX_FD_LIST) +
                       (uint32_t)(sizeof(uint32_t) * FRPC_MAX_CRC_LIST) + (uint32_t)sizeof(uint32_t);
    uint32_t off = align_up(meta_sz, FRPC_ALIGN);
    uint32_t arg_off[16];
    for (uint32_t i = 0; i < 16u; i++) arg_off[i] = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (!args[i].len) continue;
        off = align_up(off, FRPC_ALIGN);
        arg_off[i] = off;
        off += args[i].len;
    }
    uint32_t pkt_sz = align_up(off, FRPC_PAGE_SIZE);
    if (pkt_sz > FRPC_SLOT_BYTES) return -3;
    uint32_t hdr_sz = align_up(meta_sz, FRPC_ALIGN);
    for (uint32_t i = 0; i < hdr_sz; i++) slot_va[i] = 0;
    FRPC_RBUF *rpra = (FRPC_RBUF *)slot_va;
    FRPC_IBUF *list = (FRPC_IBUF *)(rpra + n);
    FRPC_PAGE *pages = (FRPC_PAGE *)(list + n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = args[i].len;
        rpra[i].len = len;
        if (!len) { rpra[i].pv = 0; list[i].num = 0; list[i].pgidx = i; continue; }
        uint32_t aoff = arg_off[i];
        rpra[i].pv = (uint64_t)(uintptr_t)(slot_va + aoff);
        list[i].num = 1u;
        list[i].pgidx = i;
        uint64_t start_pg = (slot_dsp + aoff) & ~(uint64_t)(FRPC_PAGE_SIZE - 1u);
        uint64_t end_pg = (slot_dsp + aoff + len - 1u) & ~(uint64_t)(FRPC_PAGE_SIZE - 1u);
        pages[i].addr = start_pg;
        pages[i].size = (end_pg - start_pg) + FRPC_PAGE_SIZE;
        if (i < inb && args[i].ptr) memcpy(slot_va + aoff, args[i].ptr, len);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    uint32_t seq = s->seq + 1u;
    s->seq = seq;
    uint64_t ctx_val = ((uint64_t)seq << 16) | ((uint64_t)(slot + 1u) << 8) | (uint64_t)pd;
    FRPC_MSG msg;
    uint8_t *mz = (uint8_t *)&msg; for (uint32_t i = 0; i < sizeof(msg); i++) mz[i] = 0;
    msg.client_id = client_id;
    msg.tid = (int32_t)(slot + 1u);
    msg.ctx = ctx_val;
    msg.handle = handle;
    msg.sc = sc;
    msg.addr = slot_dsp;
    msg.size = pkt_sz;

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
    s->pending[slot].ctx = ctx_val;
    s->pending[slot].done = 0;
    s->pending[slot].retval = 0;
    s->pending[slot].active = 1;
    KeReleaseSpinLock(&s->rx_lock, irql);

    int send_rc = -1;
    for (unsigned attempt = 0; attempt < 100u && !s->stop; attempt++) {
        send_rc = link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_SEND, 0, (const uint8_t *)&msg, (uint32_t)sizeof(msg), NULL);
        if (send_rc == 0) break;
        sns_sleep_ms(2);
    }
    if (send_rc != 0) {
        irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
        s->pending[slot].active = 0;
        KeReleaseSpinLock(&s->rx_lock, irql);
        return send_rc < 0 ? send_rc - 10 : -4;
    }

    uint64_t start = s_now_ms();
    uint64_t deadline = timeout_ms ? start + timeout_ms : 0;
    uint64_t next_link_check = start + 250ULL;
    int relaxed = 0;
    int32_t rval = 0;
    for (;;) {
        irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
        int got = s->pending[slot].done;
        if (got) { rval = s->pending[slot].retval; s->pending[slot].done = 0; s->pending[slot].active = 0; }
        KeReleaseSpinLock(&s->rx_lock, irql);
        if (got) {
            if (relaxed) {
                link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 1, NULL, 0, NULL);
            }
            __asm__ volatile("dsb sy" ::: "memory");
            for (uint32_t i = inb; i < n; i++) {
                if (args[i].len && args[i].ptr) memcpy(args[i].ptr, slot_va + arg_off[i], args[i].len);
            }
            return rval;
        }
        uint64_t now = s_now_ms();
        if (deadline && now >= deadline) {
            irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
            s->pending[slot].active = 0;
            KeReleaseSpinLock(&s->rx_lock, irql);
            return -110;
        }
        if (s->stop) {
            irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
            s->pending[slot].active = 0;
            KeReleaseSpinLock(&s->rx_lock, irql);
            return -111;
        }
        if (__atomic_load_n(&s->reconnect_req, __ATOMIC_ACQUIRE)) {
            irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
            s->pending[slot].active = 0;
            KeReleaseSpinLock(&s->rx_lock, irql);
            return -113;
        }
        if (now >= next_link_check) {
            next_link_check = now + (relaxed ? 2000ULL : 250ULL);
            uint32_t up = 0;
            link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_QUERY, 0, NULL, 0, &up);
            if (!up) {
                irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
                s->pending[slot].active = 0;
                KeReleaseSpinLock(&s->rx_lock, irql);
                return -112;
            }
        }
        if (!deadline && !relaxed && now >= start + 3000ULL) {
            relaxed = 1;
            link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 0, NULL, 0, NULL);
            next_link_check = now + 2000ULL;
        }
        /* Event-driven wait on this slot's reply event; bounded by the request deadline
         * (250 ms link-health probes while a request is in flight) or, for the idle reverse
         * RPC listener, 2 s link probes (0.5 Hz instead of the old 1 ms/20 ms poll storm). */
        uint64_t wait_ms;
        if (deadline) {
            wait_ms = (deadline > now) ? (deadline - now) : 1ULL;
            if (wait_ms > 250ULL) wait_ms = 250ULL;
        } else if (!relaxed) {
            uint64_t relax_at = start + 3000ULL;
            wait_ms = (relax_at > now) ? (relax_at - now) : 1ULL;
            if (wait_ms > 250ULL) wait_ms = 250ULL;
        } else {
            wait_ms = (next_link_check > now) ? (next_link_check - now) : 1ULL;
            if (wait_ms > 2000ULL) wait_ms = 2000ULL;
        }
        if (wait_ms < 1ULL) wait_ms = 1ULL;
        LARGE_INTEGER to;
        to.QuadPart = -10000LL * (LONGLONG)wait_ms;
        (void)KeWaitForSingleObject(&s->frpc_ev[slot], 0, 0, FALSE, &to);
    }
}

/* ---- listener buffer helpers ---- */
typedef struct { uint8_t *base, *cur, *end; } SBUF;
static void sbuf_align(SBUF *b, uintptr_t align) {
    uintptr_t off = (uintptr_t)(b->cur - b->base);
    uintptr_t al = (off + align - 1u) & ~(align - 1u);
    b->cur = b->base + al;
}
static int sbuf_read_u32(SBUF *b, uint32_t *v) {
    if (b->cur + 4 > b->end) return 0;
    uint8_t *p = b->cur; *v = rd32(p); b->cur += 4; return 1;
}
static int sbuf_write_u32(SBUF *b, uint32_t v, int write_mem) {
    if (write_mem) { if (b->cur + 4 > b->end) return 0; put32(b->cur, v); }
    b->cur += 4; return 1;
}

static int32_t frpc_dispatch_remotectl(uint32_t sc, FRPC_ARG *a) {
    uint32_t mid = sc_method(sc);
    if (mid == 0u || mid == 2u) { /* open1 is method 2 on remotectl1 handle 8 */
        if (sc_inb(sc) != 2u || sc_outb(sc) != 2u || a[0].len < 8u || a[2].len < 8u) return AEE_BADPARM;
        const char *name = (const char *)a[1].ptr;
        uint32_t h = 0, dl_err = 0;
        if (name && s_strcmp(name, "apps_std") == 0) h = 1u;
        else if (name && s_strcmp(name, "apps_mem") == 0) h = 2u;
        else if (name && s_strcmp(name, "adspmsgd_apps") == 0) h = 3u;
        else if (name && s_strcmp(name, "adsp_default_listener") == 0) h = 4u;
        else dl_err = AEE_NOSUCH;
        put32(a[2].ptr, h); put32(a[2].ptr + 4, dl_err);
        if (a[3].ptr && a[3].len) a[3].ptr[0] = 0;
        return h ? 0 : AEE_NOSUCH;
    }
    if (mid == 1u) {
        if (sc_outb(sc) >= 1u && a[sc_inb(sc)].len >= 4u) put32(a[sc_inb(sc)].ptr, 0);
        return 0;
    }
    return AEE_UNSUPPORTED;
}

static void sns_copy_ascii(char *dst, uint32_t cap, const char *src, uint32_t maxlen) {
    uint32_t n = 0;
    if (!dst || !cap) return;
    if (src) {
        for (uint32_t i = 0; i < maxlen && n + 1u < cap; i++) {
            uint8_t c = (uint8_t)src[i];
            if (c == 0u) break;
            dst[n++] = (c >= 0x20u && c < 0x7fu) ? (char)c : '?';
        }
    }
    dst[n] = 0;
}
static void sns_log_open_result(SNS_CTX *s, int32_t rc, const char *path, const char *mode) {
    if (rc == 0) s->frpc_open_ok++;
    else s->frpc_open_fail++;
    if (s->dbg_open_logs >= 16u) return;
    if (rc == 0 && path && s_contains(path, "default_sensors")) return; /* still count, don't flood 16KB log */
    s->dbg_open_logs++;
    WINSHENG_KLOG *lg = SnsGetLog();
    if (!lg) return;
    char pb[80], mb[12];
    sns_copy_ascii(pb, sizeof(pb), path, 75u);
    sns_copy_ascii(mb, sizeof(mb), mode, 10u);
    klog_str(lg, "[SNS] FRPC_OPEN rc="); klog_u32(lg, (uint32_t)rc);
    klog_str(lg, " path='"); klog_str(lg, pb);
    klog_str(lg, "' m='"); klog_str(lg, mb); klog_str(lg, "'");
    klog_nl(lg);
    SnsFlushLog();
}
static void sns_log_unsup(SNS_CTX *s, uint32_t outer, uint32_t mid, uint32_t inb, uint32_t outb) {
    if (s->frpc_unsup > 8u) return;
    WINSHENG_KLOG *lg = SnsGetLog();
    if (!lg) return;
    klog_str(lg, "[SNS] FRPC_UNSUP m="); klog_u32(lg, outer);
    klog_str(lg, "/"); klog_u32(lg, mid);
    klog_str(lg, " io="); klog_u32(lg, inb); klog_str(lg, "/"); klog_u32(lg, outb);
    klog_nl(lg);
    SnsFlushLog();
}
static void sns_log_stat_fail(SNS_CTX *s, const char *path, int32_t rc) {
    (void)s;
    static uint32_t cnt;
    if (cnt >= 16u) return;
    cnt++;
    WINSHENG_KLOG *lg = SnsGetLog();
    if (!lg) return;
    char pb[100];
    sns_copy_ascii(pb, sizeof(pb), path, 95u);
    klog_str(lg, "[SNS] FRPC_STAT fail rc="); klog_u32(lg, (uint32_t)rc);
    klog_str(lg, " path='"); klog_str(lg, pb); klog_str(lg, "'");
    klog_nl(lg);
    SnsFlushLog();
}
static int32_t frpc_dispatch_apps_std(SNS_CTX *s, uint32_t sc, FRPC_ARG *a) {
    uint32_t outer = sc_method(sc);
    uint32_t mid = outer;
    uint32_t inb = sc_inb(sc), outb = sc_outb(sc);
    if (mid == 31u) {
        if (inb < 1u || a[0].len < 4u) return AEE_BADPARM;
        mid = rd32(a[0].ptr);
    }
    s->frpc_calls++;
    s->last_outer = outer; s->last_mid = mid;
    switch (mid) {
    case 0u: {
        if (inb != 3u || outb != 1u || a[3].len < 4u) return AEE_BADPARM;
        int32_t fd = 0;
        int32_t rc = frpc_open_file(s, (const char *)a[1].ptr, (const char *)a[2].ptr, &fd);
        sns_log_open_result(s, rc, (const char *)a[1].ptr, (const char *)a[2].ptr);
        if (rc == 0) put32(a[3].ptr, (uint32_t)fd);
        return rc;
    }
    case 19u: {
        if (inb != 5u || outb != 1u || a[5].len < 4u) return AEE_BADPARM;
        int32_t fd = 0;
        int32_t rc = frpc_open_file(s, (const char *)a[3].ptr, (const char *)a[4].ptr, &fd);
        sns_log_open_result(s, rc, (const char *)a[3].ptr, (const char *)a[4].ptr);
        if (rc == 0) put32(a[5].ptr, (uint32_t)fd);
        return rc;
    }
    case 2u: case 3u: case 11u: case 14u: case 23u: {
        if (inb != 1u || a[0].len < 4u) return AEE_BADPARM;
        int32_t fd = (int32_t)rd32(a[0].ptr);
        if (fd < 1 || fd > (int32_t)FRPC_MAX_OPEN_FILES || !s->files[fd - 1].used) return ERRNO_EBADF;
        if (mid == 3u) s->files[fd - 1].used = 0;
        else if (mid == 11u) { s->files[fd - 1].pos = 0; s->files[fd - 1].eof = 0; }
        else if (mid == 14u) s->files[fd - 1].eof = 0;
        return 0;
    }
    case 4u: {
        if (inb != 1u || outb != 2u || a[0].len < 8u || a[1].len < 8u) return AEE_BADPARM;
        int32_t fd = (int32_t)rd32(a[0].ptr);
        uint32_t req_len = rd32(a[0].ptr + 4);
        if (fd < 1 || fd > (int32_t)FRPC_MAX_OPEN_FILES || !s->files[fd - 1].used) return ERRNO_EBADF;
        FRPC_OPENFILE *f = &s->files[fd - 1];
        const uint8_t *src = f->is_rw ? s->rw_files[f->rw_idx].data : f->ro_data;
        uint32_t sz = f->is_rw ? s->rw_files[f->rw_idx].size : f->ro_size;
        if (req_len > a[2].len) req_len = a[2].len;
        uint32_t avail = (f->pos < sz) ? (sz - f->pos) : 0u;
        uint32_t n = req_len < avail ? req_len : avail;
        if (n && src && a[2].ptr) memcpy(a[2].ptr, src + f->pos, n);
        s->frpc_reads++; s->frpc_read_bytes += n;
        f->pos += n;
        int32_t eof = (n < req_len) ? 1 : 0;
        if (eof) f->eof = 1;
        put32(a[1].ptr, n); put32(a[1].ptr + 4, (uint32_t)eof);
        return 0;
    }
    case 5u: {
        if (inb != 2u || outb != 1u || a[0].len < 8u || a[2].len < 8u) return AEE_BADPARM;
        int32_t fd = (int32_t)rd32(a[0].ptr);
        uint32_t wlen = rd32(a[0].ptr + 4);
        if (fd < 1 || fd > (int32_t)FRPC_MAX_OPEN_FILES || !s->files[fd - 1].used) return ERRNO_EBADF;
        FRPC_OPENFILE *f = &s->files[fd - 1];
        if (wlen > a[1].len) wlen = a[1].len;
        if (f->is_rw && f->rw_idx >= 0) {
            FRPC_RWFILE *rw = &s->rw_files[f->rw_idx];
            if (f->pos < FRPC_RW_MAX_BYTES) {
                uint32_t cp = (f->pos + wlen <= FRPC_RW_MAX_BYTES) ? wlen : (FRPC_RW_MAX_BYTES - f->pos);
                if (cp && a[1].ptr) memcpy(rw->data + f->pos, a[1].ptr, cp);
                f->pos += cp;
                if (f->pos > rw->size) rw->size = f->pos;
            }
        }
        put32(a[2].ptr, wlen); put32(a[2].ptr + 4, 0u);
        return 0;
    }
    case 8u: case 12u: case 13u: {
        if (inb != 1u || outb != 1u || a[0].len < 4u || a[1].len < 4u) return AEE_BADPARM;
        int32_t fd = (int32_t)rd32(a[0].ptr);
        if (fd < 1 || fd > (int32_t)FRPC_MAX_OPEN_FILES || !s->files[fd - 1].used) return ERRNO_EBADF;
        int32_t val = (mid == 8u) ? (int32_t)s->files[fd - 1].pos : (mid == 12u ? (s->files[fd - 1].eof ? 1 : 0) : 0);
        put32(a[1].ptr, (uint32_t)val);
        return 0;
    }
    case 9u: {
        if (inb != 1u || a[0].len < 12u) return AEE_BADPARM;
        int32_t fd = (int32_t)rd32(a[0].ptr);
        int32_t off = (int32_t)rd32(a[0].ptr + 4);
        int32_t whence = (int32_t)rd32(a[0].ptr + 8);
        if (fd < 1 || fd > (int32_t)FRPC_MAX_OPEN_FILES || !s->files[fd - 1].used) return ERRNO_EBADF;
        FRPC_OPENFILE *f = &s->files[fd - 1];
        int64_t sz = f->is_rw ? (int64_t)s->rw_files[f->rw_idx].size : (int64_t)f->ro_size;
        int64_t np = (whence == 0) ? off : ((whence == 1) ? ((int64_t)f->pos + off) : (sz + off));
        if (np < 0) np = 0;
        if (np > sz) np = sz;
        f->pos = (uint32_t)np;
        f->eof = 0;
        return 0;
    }
    case 10u: {
        if (inb != 1u || outb != 1u || a[0].len < 4u || a[1].len < 8u) return AEE_BADPARM;
        int32_t fd = (int32_t)rd32(a[0].ptr);
        if (fd < 1 || fd > (int32_t)FRPC_MAX_OPEN_FILES || !s->files[fd - 1].used) return ERRNO_EBADF;
        FRPC_OPENFILE *f = &s->files[fd - 1];
        uint64_t sz = f->is_rw ? (uint64_t)s->rw_files[f->rw_idx].size : (uint64_t)f->ro_size;
        put32(a[1].ptr, (uint32_t)(sz & 0xFFFFFFFFULL)); put32(a[1].ptr + 4, (uint32_t)(sz >> 32));
        return 0;
    }
    case 15u: case 24u: case 29u: case 30u:
        return 0;
    case 16u: {
        if (inb != 2u || outb != 2u || a[2].len < 4u) return AEE_BADPARM;
        put32(a[2].ptr, 0);
        return ERRNO_ENOENT;
    }
    case 20u: {
        if (inb != 1u || outb != 2u || a[0].len < 8u || a[1].len < 4u) return AEE_BADPARM;
        int32_t fd = (int32_t)rd32(a[0].ptr);
        uint32_t req_len = rd32(a[0].ptr + 4);
        if (fd < 1 || fd > (int32_t)FRPC_MAX_OPEN_FILES || !s->files[fd - 1].used) return ERRNO_EBADF;
        FRPC_OPENFILE *f = &s->files[fd - 1];
        const uint8_t *src = f->is_rw ? s->rw_files[f->rw_idx].data : f->ro_data;
        uint32_t sz = f->is_rw ? s->rw_files[f->rw_idx].size : f->ro_size;
        if (req_len > a[2].len) req_len = a[2].len;
        uint32_t n = 0;
        while (req_len > 1u && n + 1u < req_len && f->pos < sz) {
            uint8_t c = src[f->pos++];
            a[2].ptr[n++] = c;
            if (c == '\n') break;
        }
        if (req_len > 0u && a[2].ptr) a[2].ptr[n] = 0;
        int32_t eof = (n == 0u && f->pos >= sz) ? 1 : 0;
        if (eof) f->eof = 1;
        put32(a[1].ptr, (uint32_t)eof);
        return 0;
    }
    case 22u: {
        if (inb != 2u || outb != 1u || a[2].len < 1u) return AEE_BADPARM;
        const uint8_t *ro = NULL; uint32_t ro_sz = 0; int32_t rw_idx = -1; int64_t mt = 0;
        a[2].ptr[0] = frpc_lookup_file(s, (const char *)a[1].ptr, &ro, &ro_sz, &rw_idx, &mt) ? 1u : 0u;
        return 0;
    }
    case 26u: {
        if (inb != 2u || outb != 1u || a[2].len < 8u) return AEE_BADPARM;
        const char *path = (const char *)a[1].ptr;
        int32_t slot = -1;
        for (uint32_t i = 0; i < FRPC_MAX_OPEN_DIRS; i++) if (!s->dirs[i].used) { slot = (int32_t)i; break; }
        if (slot < 0) return AEE_BADSIZ;
        s->dirs[slot].used = 1;
        if (path && s_contains(path, "registry") && !s_contains(path, "config")) s->dirs[slot].kind = 1u;
        else if (path && s_contains(path, "/odm/etc/sensor/config")) s->dirs[slot].kind = 2u;
        else s->dirs[slot].kind = 0u;
        s->dirs[slot].index = 0;
        uint64_t h = (uint64_t)(slot + 1);
        put32(a[2].ptr, (uint32_t)(h & 0xFFFFFFFFULL)); put32(a[2].ptr + 4, (uint32_t)(h >> 32));
        return 0;
    }
    case 27u: {
        if (inb != 1u || a[0].len < 8u) return AEE_BADPARM;
        uint64_t h = (uint64_t)rd32(a[0].ptr) | ((uint64_t)rd32(a[0].ptr + 4) << 32);
        if (h >= 1u && h <= FRPC_MAX_OPEN_DIRS) s->dirs[h - 1u].used = 0;
        return 0;
    }
    case 28u: {
        if (inb != 1u || outb != 1u || a[0].len < 8u || a[1].len < 264u) return AEE_BADPARM;
        uint64_t h = (uint64_t)rd32(a[0].ptr) | ((uint64_t)rd32(a[0].ptr + 4) << 32);
        if (h < 1u || h > FRPC_MAX_OPEN_DIRS || !s->dirs[h - 1u].used) return ERRNO_EBADF;
        FRPC_OPENDIR *d = &s->dirs[h - 1u];
        s->frpc_readdirs++;
        for (uint32_t i = 0; i < 264u; i++) a[1].ptr[i] = 0;
        int32_t eof = 1;
        if (d->kind == 1u && d->index < CAIHONG_REG_COUNT) {
            put32(a[1].ptr, d->index + 10u);
            s_strcpy((char *)(a[1].ptr + 4), kCaihongRegEntries[d->index].name, 255u);
            d->index++;
            s->frpc_dir_entries++;
            eof = 0;
        } else if (d->kind == 2u) {
            while (d->index < CAIHONG_REG_EXTRA_COUNT) {
                const char *nm = kCaihongRegExtra[d->index++].name;
                if (s_contains(nm, ".json") || s_strcmp(nm, "json_list") == 0) {
                    put32(a[1].ptr, d->index + 500u);
                    s_strcpy((char *)(a[1].ptr + 4), nm, 255u);
                    eof = 0;
                    s->frpc_dir_entries++;
                    break;
                }
            }
        }
        put32(a[1].ptr + 260, (uint32_t)eof);
        return 0;
    }
    case 31u: {
        if (inb != 2u || outb != 1u || a[2].len < 96u) return AEE_BADPARM;
        const char *path = (const char *)a[1].ptr;
        const uint8_t *ro = NULL; uint32_t ro_sz = 0; int32_t rw_idx = -1; int64_t mt = 1785921179LL;
        const char *bn = path ? s_basename(path) : "";
        int is_dir = path && ((s_contains(path, "/registry") && s_strcmp(bn, "registry") == 0) ||
                              (s_contains(path, "/config") && s_strcmp(bn, "config") == 0));
        s->frpc_stats++;
        if (!is_dir && !frpc_lookup_file(s, path, &ro, &ro_sz, &rw_idx, &mt)) {
            s->frpc_stat_fail++;
            sns_log_stat_fail(s, path, ERRNO_ENOENT);
            return ERRNO_ENOENT;
        }
        uint8_t *st = a[2].ptr;
        for (uint32_t i = 0; i < 96u; i++) st[i] = 0;
        uint64_t tsz = 96, ino = 1, sz = is_dir ? 4096u : (uint32_t)(rw_idx >= 0 ? s->rw_files[rw_idx].size : ro_sz);
        uint32_t mode = is_dir ? 0040755u : 0100644u;
        put32(st + 0, (uint32_t)tsz); put32(st + 4, (uint32_t)(tsz >> 32));
        put32(st + 16, (uint32_t)ino); put32(st + 20, (uint32_t)(ino >> 32));
        put32(st + 24, mode); put32(st + 28, 1u);
        put32(st + 40, (uint32_t)sz); put32(st + 44, (uint32_t)(sz >> 32));
        put32(st + 48, (uint32_t)mt); put32(st + 52, (uint32_t)((uint64_t)mt >> 32));
        put32(st + 64, (uint32_t)mt); put32(st + 68, (uint32_t)((uint64_t)mt >> 32));
        put32(st + 80, (uint32_t)mt); put32(st + 84, (uint32_t)((uint64_t)mt >> 32));
        return 0;
    }
    case 32u: {
        if (inb != 1u || a[0].len < 12u) return AEE_BADPARM;
        int32_t fd = (int32_t)rd32(a[0].ptr + 4);
        uint32_t new_len = rd32(a[0].ptr + 8);
        if (fd < 1 || fd > (int32_t)FRPC_MAX_OPEN_FILES || !s->files[fd - 1].used) return ERRNO_EBADF;
        FRPC_OPENFILE *f = &s->files[fd - 1];
        if (f->is_rw && f->rw_idx >= 0) {
            if (new_len > FRPC_RW_MAX_BYTES) new_len = FRPC_RW_MAX_BYTES;
            s->rw_files[f->rw_idx].size = new_len;
            if (f->pos > new_len) f->pos = new_len;
        }
        return 0;
    }
    case 33u: {
        if (inb != 3u) return AEE_BADPARM;
        const char *ob = s_basename((const char *)a[1].ptr);
        const char *nb = s_basename((const char *)a[2].ptr);
        if (ob && nb && ob[0] && nb[0]) {
            for (uint32_t i = 0; i < FRPC_MAX_RW_FILES; i++) {
                if (s->rw_files[i].used && s_strcmp(s->rw_files[i].name, nb) == 0 && s_strcmp(ob, nb) != 0)
                    s->rw_files[i].used = 0;
            }
            for (uint32_t i = 0; i < FRPC_MAX_RW_FILES; i++) {
                if (s->rw_files[i].used && s_strcmp(s->rw_files[i].name, ob) == 0) {
                    s_strcpy(s->rw_files[i].name, nb, sizeof(s->rw_files[i].name));
                    break;
                }
            }
        }
        return 0;
    }
    default:
        s->frpc_unsup++;
        sns_log_unsup(s, outer, mid, inb, outb);
        return AEE_UNSUPPORTED;
    }
}

static void frpc_reg_thread(PVOID param) {
    SNS_CTX *s = (SNS_CTX *)param;
    KeStallExecutionProcessor(1000);
    LARGE_INTEGER to; to.QuadPart = -10000LL * 100LL;
    (void)KeWaitForSingleObject(&s->answer_ev, 0, 0, FALSE, &to);
    static const char def_name[] = "adsp_default_listener";
    uint32_t open_in0[2] = { (uint32_t)sizeof(def_name), 64u };
    uint32_t open_out0[2] = { 0, 0 };
    char dl_err[64];
    for (uint32_t i = 0; i < 64u; i++) dl_err[i] = 0;
    FRPC_ARG args[4] = {
        { (uint8_t *)open_in0, sizeof(open_in0) },
        { (uint8_t *)def_name, (uint32_t)sizeof(def_name) },
        { (uint8_t *)open_out0, sizeof(open_out0) },
        { (uint8_t *)dl_err, sizeof(dl_err) },
    };
    int32_t rc = frpc_invoke(s, 1u, 1, FRPC_PD_SENSORS, FRPC_REMOTECTL1_H, frpc_scalars(2u, 2u, 2u), args, 5000u);
    if (rc != 0 || open_out0[1] != 0u) {
        open_out0[0] = 0; open_out0[1] = 0;
        rc = frpc_invoke(s, 1u, 1, FRPC_PD_SENSORS, 0u, frpc_scalars(0u, 2u, 2u), args, 5000u);
    }
    s->def_open_rc = (rc == 0 && open_out0[1] != 0u) ? (int32_t)open_out0[1] : rc;
    if (rc == 0 && open_out0[1] == 0u && open_out0[0] != 0u) {
        s->def_handle = open_out0[0];
        s->def_reg_rc = frpc_invoke(s, 1u, 1, FRPC_PD_SENSORS, s->def_handle, frpc_scalars(0u, 0u, 0u), NULL, 5000u);
    }
    s->reg_done = 1;
    sns_log_num_sync("[SNS] FastRPC defreg", (uint32_t)s->def_open_rc, (uint32_t)s->def_reg_rc, s->def_handle);
    PsTerminateSystemThread(0);
}

static void frpc_reset_endpoint(SNS_CTX *s) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->rx_lock);
    for (unsigned i = 0; i < 2u; i++) {
        s->pending[i].active = 0;
        s->pending[i].done = 0;
        s->pending[i].ctx = 0;
        s->pending[i].retval = 0;
    }
    KeReleaseSpinLock(&s->rx_lock, irql);
    s->listener_handle = 0;
    s->next2_mid = 0;
    s->def_handle = 0;
    s->def_open_rc = 0;
    s->def_reg_rc = 0;
    s->reg_done = 0;
    s->frpc_calls = s->frpc_open_ok = s->frpc_open_fail = 0;
    s->frpc_reads = s->frpc_read_bytes = 0;
    s->frpc_stats = s->frpc_stat_fail = 0;
    s->frpc_readdirs = s->frpc_dir_entries = s->frpc_unsup = 0;
    s->last_outer = s->last_mid = 0;
    for (uint32_t i = 0; i < FRPC_MAX_OPEN_FILES; i++) s->files[i].used = 0;
    for (uint32_t i = 0; i < FRPC_MAX_OPEN_DIRS; i++) s->dirs[i].used = 0;
}

static void frpc_link_off(SNS_CTX *s) {
    link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 0, NULL, 0, NULL);
    s->link_up = 0;
    frpc_reset_endpoint(s);
}

static void frpc_thread(PVOID param) {
    SNS_CTX *s = (SNS_CTX *)param;
    s->stage = 1;

    /* AP-side SMMU/DMA setup is link-independent: retry instead of terminating. */
    while (!s->stop && !s->smmu_va) {
        if (frpc_setup_smmu(s)) break;
        sns_sleep_ms(100);
    }
    while (!s->stop && !s->dma_va) {
        if (frpc_setup_dma(s)) break;
        sns_sleep_ms(100);
    }
    if (!s->stop && s->smmu_va && s->dma_va) {
        s->rw_pool = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)FRPC_MAX_RW_FILES * FRPC_RW_MAX_BYTES, SNS_TAG);
        s->in_buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, FRPC_LISTENER_BYTES, SNS_TAG);
        s->out_buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, FRPC_LISTENER_BYTES, SNS_TAG);
    }
    if (!s->rw_pool || !s->in_buf || !s->out_buf) {
        s->stage = -10;
        goto done;
    }
    for (uint32_t i = 0; i < FRPC_MAX_RW_FILES; i++) s->rw_files[i].data = s->rw_pool + i * FRPC_RW_MAX_BYTES;
    for (uint32_t i = 0; i < FRPC_LISTENER_BYTES; i++) { s->in_buf[i] = 0; s->out_buf[i] = 0; }

    while (!s->stop) {
        __atomic_store_n(&s->reconnect_req, 0, __ATOMIC_RELEASE);
        uint32_t up = 0;
        uint64_t waited = 0;
        int logged = 0;
        while (!s->stop) {
            link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_QUERY, 0, NULL, 0, &up);
            if (up) break;
            if (!logged && waited >= 30000ULL) {
                logged = 1;
                sns_log_num_sync("[SNS] FastRPC waiting link", 1, 0, 0);
            }
            /* Idle link polling: 10 Hz while awake, 2 Hz while display-off/D3 (was 50 Hz). */
            uint32_t step = sns_is_awake(s) ? 100u : 500u;
            LARGE_INTEGER to;
            to.QuadPart = -10000LL * (LONGLONG)step;
            (void)KeWaitForSingleObject(&s->frpc_ev[0], 0, 0, FALSE, &to);
            waited += (uint64_t)step;
        }
        if (s->stop) break;
        __atomic_store_n(&s->reconnect_req, 0, __ATOMIC_RELEASE);
        frpc_reset_endpoint(s);
        s->link_up = 1;
        s->stage = 1;
        link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 1, NULL, 0, NULL);

        /* 1. FASTRPC_INIT_ATTACH_SNS (pd=2, client_id 0, handle 1, method 0, arg cid=1) */
        int32_t cid = 1;
        FRPC_ARG attach_args[1] = { { (uint8_t *)&cid, sizeof(cid) } };
        s->attach_rc = frpc_invoke(s, 0u, 0, FRPC_PD_SENSORS, FRPC_INIT_HANDLE, frpc_scalars(0u, 1u, 0u), attach_args, 5000u);
        sns_log_num_sync("[SNS] FastRPC attach", (uint32_t)s->attach_rc, 0, 0);
        if (s->attach_rc != 0) { s->stage = -4; goto session_end; }
        s->stage = 2;

        /* 2. listener1_init2 (hdl 7 mid 5) or listener_init2 (hdl 3 mid 3) */
        int32_t i2 = frpc_invoke(s, 0u, 1, FRPC_PD_SENSORS, FRPC_LISTENER1_H, frpc_scalars(5u, 0u, 0u), NULL, 5000u);
        if (i2 == 0) { s->listener_handle = FRPC_LISTENER1_H; s->next2_mid = 6u; }
        else {
            i2 = frpc_invoke(s, 0u, 1, FRPC_PD_SENSORS, FRPC_LISTENER_H, frpc_scalars(3u, 0u, 0u), NULL, 5000u);
            s->listener_handle = FRPC_LISTENER_H; s->next2_mid = 4u;
        }
        s->init2_rc = i2;
        sns_log_num_sync("[SNS] FastRPC init2", (uint32_t)i2, s->listener_handle, s->next2_mid);
        if (i2 != 0) { s->stage = -6; goto session_end; }
        s->stage = 4;

        /* 3. default listener registration on slot 1 */
        HANDLE rh = NULL;
        if (NT_SUCCESS(PsCreateSystemThread(&rh, 0x001F03FFu, NULL, NULL, NULL, frpc_reg_thread, s)) && rh) {
            (void)ObReferenceObjectByHandle(rh, 0x001F03FFu, NULL, 0, &s->reg_thread_obj, NULL);
            ZwClose(rh);
        } else {
            s->stage = -8;
            goto session_end;
        }

        /* 4. next2 reverse RPC loop on slot 0 */
        uint32_t ctx = 0, outbufs_len = 0;
        int32_t result = 0;
        static FRPC_ARG rargs[16];
        while (!s->stop && !__atomic_load_n(&s->reconnect_req, __ATOMIC_ACQUIRE)) {
            uint32_t prim_in[4] = { ctx, (uint32_t)result, outbufs_len, FRPC_LISTENER_BYTES };
            uint32_t prim_out[4] = { 0, 0, 0, 0 };
            FRPC_ARG next_args[4] = {
                { (uint8_t *)prim_in, sizeof(prim_in) },
                { s->out_buf, outbufs_len },
                { (uint8_t *)prim_out, sizeof(prim_out) },
                { s->in_buf, FRPC_LISTENER_BYTES },
            };
            int32_t rc = frpc_invoke(s, 0u, 1, FRPC_PD_SENSORS, s->listener_handle,
                                     frpc_scalars(s->next2_mid, 2u, 2u), next_args, 0u);
            if (rc == -111) break;
            if (rc != 0) { s->stage = -7; break; }
            s->stage = 5;
            ctx = prim_out[0];
            uint32_t rev_handle = prim_out[1];
            uint32_t rev_sc = prim_out[2];
            uint32_t in_req = prim_out[3];
            if (in_req > FRPC_LISTENER_BYTES || sc_inh(rev_sc) + sc_outh(rev_sc) > 0u) {
                result = AEE_BADPARM; outbufs_len = 0; continue;
            }
            uint32_t nin = sc_inb(rev_sc), nout = sc_outb(rev_sc);
            if (nin + nout > 16u) { result = AEE_BADPARM; outbufs_len = 0; continue; }
            for (uint32_t i = 0; i < 16u; i++) { rargs[i].ptr = NULL; rargs[i].len = 0; }
            SBUF ib = { s->in_buf, s->in_buf, s->in_buf + FRPC_LISTENER_BYTES };
            int ok = 1;
            for (uint32_t i = 0; i < nin; i++) {
                uint32_t l = 0;
                if (!sbuf_read_u32(&ib, &l)) { ok = 0; break; }
                rargs[i].len = l;
                if (l) {
                    sbuf_align(&ib, 8u);
                    if (ib.cur + l > ib.end) { ok = 0; break; }
                    rargs[i].ptr = ib.cur;
                    ib.cur += l;
                }
            }
            for (uint32_t i = 0; ok && i < nout; i++) {
                uint32_t l = 0;
                if (!sbuf_read_u32(&ib, &l)) { ok = 0; break; }
                rargs[nin + i].len = l;
            }
            if (!ok) { result = AEE_BADPARM; outbufs_len = 0; continue; }
            SBUF ob = { s->out_buf, s->out_buf, s->out_buf + FRPC_LISTENER_BYTES };
            for (uint32_t i = 0; i < nout; i++) {
                uint32_t l = rargs[nin + i].len;
                if (!sbuf_write_u32(&ob, l, 1)) { ok = 0; break; }
                if (l) {
                    sbuf_align(&ob, 8u);
                    if (ob.cur + l > ob.end) { ok = 0; break; }
                    rargs[nin + i].ptr = ob.cur;
                    for (uint32_t z = 0; z < l; z++) ob.cur[z] = 0;
                    ob.cur += l;
                }
            }
            if (!ok) { result = AEE_BADSIZ; outbufs_len = 0; continue; }
            outbufs_len = (uint32_t)(ob.cur - ob.base);
            if (rev_handle == 0u) result = frpc_dispatch_remotectl(rev_sc, rargs);
            else if (rev_handle == 1u) result = frpc_dispatch_apps_std(s, rev_sc, rargs);
            else if (rev_handle == 3u) result = 0;
            else if (rev_handle == 4u) result = 0; /* adsp_default_listener: register() = ok */
            else result = AEE_UNSUPPORTED;
            if (result != 0) outbufs_len = 0;
        }

session_end:
        if (s->reg_thread_obj) {
            LARGE_INTEGER to; to.QuadPart = -10000LL * 1000LL;
            (void)KeWaitForSingleObject(s->reg_thread_obj, 0, 0, FALSE, &to);
            ObfDereferenceObject(s->reg_thread_obj);
            s->reg_thread_obj = NULL;
        }
        uint32_t last_stage = (uint32_t)s->stage;
        frpc_link_off(s);
        if (s->stop) break;
        sns_log_num_sync("[SNS] FastRPC reconnect", last_stage, (uint32_t)s->attach_rc, (uint32_t)s->init2_rc);
        sns_sleep_ms(100);
    }

done:
    if (s->reg_thread_obj) {
        LARGE_INTEGER to; to.QuadPart = -10000LL * 1000LL;
        (void)KeWaitForSingleObject(s->reg_thread_obj, 0, 0, FALSE, &to);
        ObfDereferenceObject(s->reg_thread_obj);
        s->reg_thread_obj = NULL;
    }
    if (s->frpc_ctl_cb) link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 0, NULL, 0, NULL);
    sns_log_num_sync("[SNS] FastRPC stage", (uint32_t)s->stage, (uint32_t)s->attach_rc, (uint32_t)s->init2_rc);
    s->thread_done = 1;
    PsTerminateSystemThread(0);
}

/* ====================== QRTR / SEE sensor engine ====================== */
/* ---- TFTP-over-QRTR disk filesystem (service 0x1000, instance 2 = sensor_pd 0x1002) ----
 * Matches sns_adsp_hw.c g_FsRoots/g_FsStrip/g_FsSubs so stock ADSP paths such as
 * /mnt/vendor/persist/sensors/registry/registry/<file>, /vendor/etc/sensors/config/json.lst,
 * /vendor/etc/sensors/sns_reg_config and /odm/etc/sensor/config/<json> resolve under
 * C:\Windows\System32\drivers\sheng_persist\. Virtual sysfs/embedded files remain fallbacks. */
static const char *const g_TftpStrip[] = {
    "", "readonly/vendor/firmware/", "readonly/firmware/", "readonly/",
    "readwrite/", "mnt/vendor/persist/", "persist/", "vendor/etc/",
    "vendor/dsp/adsp/", "vendor/lib/rfsa/adsp/", "dsp/adsp/", "lib/rfsa/adsp/",
    "usr/share/qcom/sm8550/Xiaomi/sheng/", "sm8550/Xiaomi/sheng/"
};
static const WCHAR *const g_TftpRoots[] = {
    L"\\??\\C:\\Windows\\System32\\drivers\\sheng_persist\\",
    L"\\??\\C:\\Windows\\System32\\drivers\\sheng_adsp\\",
    L"\\??\\C:\\Windows\\System32\\drivers\\s23audio\\fw\\"
};
static const WCHAR *const g_TftpSubs[] = {
    L"", L"sensors", L"sensors\\config", L"sensors\\registry", L"sensors\\registry\\registry", L"rfs", L"hlos_rfs"
};

static int tftp_starts_ci(const char *s, const char *pfx) {
    while (*pfx) {
        char a = (*s >= 'A' && *s <= 'Z') ? (char)(*s + 32) : *s;
        char b = (*pfx >= 'A' && *pfx <= 'Z') ? (char)(*pfx + 32) : *pfx;
        if (a != b) return 0;
        s++; pfx++;
    }
    return 1;
}

static void tftp_build_wpath(WCHAR *dst, size_t cap, const WCHAR *root, const WCHAR *sub, const char *rel) {
    size_t n = 0;
    for (size_t i = 0; root[i] && n + 2 < cap; i++) dst[n++] = root[i];
    if (sub && sub[0]) {
        for (size_t i = 0; sub[i] && n + 2 < cap; i++) dst[n++] = sub[i];
        if (rel && rel[0] && n + 2 < cap && dst[n - 1U] != L'\\') dst[n++] = L'\\';
    }
    size_t base_n = n;
    if (rel) {
        size_t i = 0;
        while (rel[i] && n + 2 < cap) {
            while (rel[i] == '/' || rel[i] == '\\') i++;
            if (!rel[i]) break;
            size_t start = i;
            while (rel[i] && rel[i] != '/' && rel[i] != '\\') i++;
            size_t slen = i - start;
            if (slen == 1U && rel[start] == '.') continue;
            if (slen == 2U && rel[start] == '.' && rel[start + 1U] == '.') {
                if (n > base_n) {
                    if (dst[n - 1U] == L'\\') n--;
                    while (n > base_n && dst[n - 1U] != L'\\') n--;
                }
                continue;
            }
            if (n > 0 && dst[n - 1U] != L'\\' && n + 2 < cap) dst[n++] = L'\\';
            for (size_t k = 0; k < slen && n + 2 < cap; k++) dst[n++] = (WCHAR)(uint8_t)rel[start + k];
        }
    }
    while (n > 7U && dst[n - 1U] == L'\\') n--;
    dst[n] = 0;
}

static int tftp_open_read(const WCHAR *fullPath, uint8_t **out_buf, uint32_t *out_len) {
    UNICODE_STRING u;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK isb;
    HANDLE fh = NULL;
    RtlInitUnicodeString(&u, fullPath);
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&fh, GENERIC_READ, &oa, &isb, NULL, 0,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                 FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) return -1;
    FILE_STANDARD_INFORMATION fsi;
    for (size_t i = 0; i < sizeof(fsi); i++) ((uint8_t *)&fsi)[i] = 0;
    if (!NT_SUCCESS(ZwQueryInformationFile(fh, &isb, &fsi, sizeof(fsi), FileStandardInformation)) ||
        fsi.Directory || fsi.EndOfFile.QuadPart < 0 || fsi.EndOfFile.QuadPart > (LONGLONG)QCOM_TFTP_MAX_FILE_SZ) {
        ZwClose(fh);
        return -1;
    }
    uint32_t sz = (uint32_t)fsi.EndOfFile.QuadPart;
    uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz ? sz : 1U, SNS_TAG);
    if (!buf) { ZwClose(fh); return -1; }
    uint32_t done = 0;
    LARGE_INTEGER off; off.QuadPart = 0;
    while (done < sz) {
        ULONG chunk = sz - done;
        NTSTATUS st = ZwReadFile(fh, NULL, NULL, NULL, &isb, buf + done, chunk, &off, NULL);
        if (!NT_SUCCESS(st) || isb.Information == 0U) break;
        done += (ULONG)isb.Information;
        off.QuadPart = (LONGLONG)done;
    }
    ZwClose(fh);
    if (done != sz) { ExFreePoolWithTag(buf, SNS_TAG); return -1; }
    *out_buf = buf;
    *out_len = sz;
    return 0;
}

static int sns_tftp_read(void *ctx, const char *req_path, uint8_t **out_buf, uint32_t *out_len) {
    SNS_CTX *s = (SNS_CTX *)ctx;
    *out_buf = NULL;
    *out_len = 0;
    if (!req_path || !req_path[0]) return -1;
    while (*req_path == '/' || *req_path == '\\') req_path++;
    if (*req_path) {
        WCHAR wpath[320];
        for (size_t r = 0; r < sizeof(g_TftpRoots) / sizeof(g_TftpRoots[0]); r++) {
            for (size_t p = 0; p < sizeof(g_TftpStrip) / sizeof(g_TftpStrip[0]); p++) {
                const char *rel = req_path;
                if (g_TftpStrip[p][0]) {
                    if (!tftp_starts_ci(req_path, g_TftpStrip[p])) continue;
                    size_t plen = 0; while (g_TftpStrip[p][plen]) plen++;
                    rel = req_path + plen;
                    while (*rel == '/' || *rel == '\\') rel++;
                }
                if (!rel[0]) continue;
                for (size_t sub = 0; sub < sizeof(g_TftpSubs) / sizeof(g_TftpSubs[0]); sub++) {
                    tftp_build_wpath(wpath, 320, g_TftpRoots[r], g_TftpSubs[sub], rel);
                    if (tftp_open_read(wpath, out_buf, out_len) == 0) return 0;
                }
            }
        }
    }
    /* Virtual files (/sys/devices/soc0/..., sns_reg_config, embedded extras/stubs) */
    {
        char vpath[288];
        uint32_t vi = 0;
        const char *p = req_path;
        vpath[vi++] = '/';
        while (*p && vi + 1U < sizeof(vpath)) vpath[vi++] = *p++;
        vpath[vi] = 0;
        const uint8_t *ro = NULL; uint32_t ro_sz = 0; int32_t rw_idx = -1; int64_t mt = 0;
        if (frpc_lookup_file(s, vpath, &ro, &ro_sz, &rw_idx, &mt) && rw_idx < 0 && ro) {
            uint8_t *buf = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, ro_sz ? ro_sz : 1U, SNS_TAG);
            if (!buf) return -1;
            for (uint32_t i = 0; i < ro_sz; i++) buf[i] = ro[i];
            *out_buf = buf;
            *out_len = ro_sz;
            return 0;
        }
    }
    return -1;
}

static void sns_tftp_free(void *ctx, uint8_t *buf) {
    (void)ctx;
    if (buf) ExFreePoolWithTag(buf, SNS_TAG);
}

static void sns_tftp_log(void *ctx, const char *op, const char *path, uint32_t a, uint32_t b) {
    SNS_CTX *s = (SNS_CTX *)ctx;
    if (s->tftp_logs >= 96U) return;
    s->tftp_logs++;
    WINSHENG_KLOG *lg = SnsGetLog();
    if (!lg) return;
    klog_str(lg, "ADSP_TFTP: ");
    klog_str(lg, op ? op : "");
    klog_str(lg, " '");
    klog_str(lg, path ? path : "");
    klog_str(lg, "' a=");
    klog_u32(lg, a);
    klog_str(lg, " b=");
    klog_u32(lg, b);
    klog_nl(lg);
    SnsFlushLog();
}

static void qrtr_on_tftp(void *ctx, QcomQrtr *q, uint32_t port, uint32_t node, uint32_t from_port,
                         const uint8_t *data, uint32_t length) {
    (void)q;
    SNS_CTX *s = (SNS_CTX *)ctx;
    qcom_tftp_on_packet(&s->tftp, port, node, from_port, data, length);
}

static int qrtr_bridge_send(void *ctx, const uint8_t *packet, uint32_t length) {
    SNS_CTX *s = (SNS_CTX *)ctx;
    int rc = link_ctl(s->qrtr_ctl_cb, CAIHONG_ADSP_CMD_SEND, 0, packet, length, NULL);
    if (rc != 0) s->qrtr_tx_fail++;
    return rc;
}

static const char *const g_PdAudioSvcs[]  = { "avs/audio", "tms/servreg", NULL };
static const char *const g_PdRootSvcs[]   = { "tms/servreg", "kernel/elf_loader", "diag/diag", NULL };
static const char *const g_PdChgSvcs[]    = { "tms/servreg", "charger/charger", NULL };
static const char *const g_PdSensorSvcs[] = { "tms/servreg", "sns/sensors", "qsh/sensors", "sensors/registry", NULL };
static const char *const g_PdGpsSvcs[]    = { "gps/gps_service", NULL };
static const QcomPdDomain g_PdDomains[] = {
    { "msm/adsp/audio_pd",   74U, g_PdAudioSvcs },
    { "msm/adsp/root_pd",    74U, g_PdRootSvcs },
    { "msm/adsp/charger_pd", 74U, g_PdChgSvcs },
    { "msm/adsp/sensor_pd",  74U, g_PdSensorSvcs },
    { "msm/cdsp/root_pd",    76U, NULL },
    { "msm/modem/root_pd",  180U, g_PdGpsSvcs },
};

static void qrtr_on_servloc(void *ctx, QcomQrtr *q, uint32_t port, uint32_t node, uint32_t from_port,
                            const uint8_t *data, uint32_t length) {
    (void)ctx;
    uint8_t answer[448];
    uint32_t n = qcom_servloc_answer(g_PdDomains, (unsigned)(sizeof(g_PdDomains) / sizeof(g_PdDomains[0])),
                                     data, length, answer, sizeof(answer));
    if (n > 0u) (void)qcom_qrtr_send_data(q, port, node, from_port, answer, n);
}

static uint32_t sns_send_ssc(SNS_CTX *s, uint64_t suid_lo, uint64_t suid_hi, uint32_t msg_id,
                             const uint8_t *inner, uint32_t inner_len, uint32_t batch_us) {
    if (!s->ssc_found) return 0;
    uint8_t pb[384];
    qshpb_writer w;
    qshpb_writer_init(&w, pb, sizeof(pb));
    size_t m1 = 0, m3 = 0, m4 = 0;
    qshpb_submsg_begin(&w, 1u, &m1);
    qshpb_put_fixed64(&w, 1u, suid_lo);
    qshpb_put_fixed64(&w, 2u, suid_hi);
    qshpb_submsg_end(&w, m1);
    if (s->use_varint_msgid) qshpb_put_uint64(&w, 2u, msg_id);
    else qshpb_put_fixed32(&w, 2u, msg_id);
    qshpb_submsg_begin(&w, 3u, &m3);
    qshpb_put_uint64(&w, 1u, 1u); /* SNS_STD_CLIENT_PROCESSOR_APSS */
    qshpb_put_uint64(&w, 2u, 0u); /* SNS_CLIENT_DELIVERY_WAKEUP */
    qshpb_submsg_end(&w, m3);
    qshpb_submsg_begin(&w, 4u, &m4);
    if (batch_us) {
        size_t mb = 0;
        qshpb_submsg_begin(&w, 1u, &mb);
        qshpb_put_uint64(&w, 1u, batch_us);
        qshpb_submsg_end(&w, mb);
    }
    if (inner && inner_len) qshpb_put_bytes(&w, 2u, inner, inner_len);
    qshpb_submsg_end(&w, m4);
    if (w.err != QSHPB_OK || w.pos == 0u) return 0;

    uint8_t qmi[448];
    uint16_t pb_len = (uint16_t)w.pos;
    uint16_t tlv_val = (uint16_t)(2u + pb_len);
    uint16_t msg_len = (uint16_t)(3u + tlv_val);
    qmi[0] = 0u;
    put16(qmi + 1, ++s->qmi_txn);
    put16(qmi + 3, 0x0020u);
    put16(qmi + 5, msg_len);
    qmi[7] = 0x01u;
    put16(qmi + 8, tlv_val);
    put16(qmi + 10, pb_len);
    memcpy(qmi + 12, pb, pb_len);
    uint32_t total = 12u + pb_len;
    int rc = qcom_qrtr_send_data(&s->qrtr, 2u, s->ssc_node, s->ssc_port, qmi, total);
    return rc == 0 ? 1u : 0u;
}

static void sns_query_all(SNS_CTX *s) {
    for (unsigned i = 0; i < 5u; i++) {
        const char *nm = g_QueryNames[i];
        uint8_t inner[64];
        qshpb_writer wi;
        qshpb_writer_init(&wi, inner, sizeof(inner));
        qshpb_put_bytes(&wi, 1u, (const uint8_t *)nm, s_strlen(nm));
        qshpb_put_uint64(&wi, 2u, 1u); /* register_updates */
        qshpb_put_uint64(&wi, 3u, 0u); /* default_only */
        if (wi.err == QSHPB_OK)
            (void)sns_send_ssc(s, QSH_SUID_LOOKUP_LOW, QSH_SUID_LOOKUP_HIGH, QSH_MSGID_SUID_REQ, inner, (uint32_t)wi.pos, 0u);
    }
    {
        const char *nm = "registry";
        uint8_t inner[64];
        qshpb_writer wi;
        qshpb_writer_init(&wi, inner, sizeof(inner));
        qshpb_put_bytes(&wi, 1u, (const uint8_t *)nm, s_strlen(nm));
        qshpb_put_uint64(&wi, 2u, 1u);
        qshpb_put_uint64(&wi, 3u, 0u);
        if (wi.err == QSHPB_OK)
            (void)sns_send_ssc(s, QSH_SUID_LOOKUP_LOW, QSH_SUID_LOOKUP_HIGH, QSH_MSGID_SUID_REQ, inner, (uint32_t)wi.pos, 0u);
    }
    {
        uint8_t inner[16];
        qshpb_writer wi;
        qshpb_writer_init(&wi, inner, sizeof(inner));
        qshpb_put_bytes(&wi, 1u, (const uint8_t *)"", 0u);
        qshpb_put_uint64(&wi, 2u, 0u);
        qshpb_put_uint64(&wi, 3u, 0u);
        if (wi.err == QSHPB_OK)
            (void)sns_send_ssc(s, QSH_SUID_LOOKUP_LOW, QSH_SUID_LOOKUP_HIGH, QSH_MSGID_SUID_REQ, inner, (uint32_t)wi.pos, 0u);
    }
    s->suid_queried = 1;
    s->last_query_ms = s_now_ms();
}

static void sns_subscribe(SNS_CTX *s, uint32_t idx, int force_stream) {
    SENS_SLOT *sl = &g_Slots[idx];
    if (!sl->has_suid) return;
    int on_change = (!force_stream) && (idx == SENS_ALS);
    if (on_change) {
        (void)sns_send_ssc(s, sl->suid_lo, sl->suid_hi, QSH_MSGID_STD_ON_CHANGE_CFG, NULL, 0u, 0u);
    } else {
        /* 5 Hz ALS forced-stream fallback; 25 Hz Accel/Gyro active streaming while display on.
         * batch_us=0 (omit batching) so every 40 ms sample is delivered immediately instead of
         * being aggregated into a multi-sample batch at the wrong latency. */
        uint32_t rate_bits = (idx == SENS_ALS) ? QSH_RATE_BITS_5HZ : QSH_RATE_BITS_25HZ;
        uint8_t inner[16];
        qshpb_writer wi;
        qshpb_writer_init(&wi, inner, sizeof(inner));
        qshpb_put_fixed32(&wi, 1u, rate_bits);
        if (wi.err == QSHPB_OK)
            (void)sns_send_ssc(s, sl->suid_lo, sl->suid_hi, QSH_MSGID_STD_SENSOR_CFG, inner, (uint32_t)wi.pos, 0u);
    }
    sl->sub_sent = 1;
    sl->sub_state = SUB_ACTIVE;
    sl->sub_ms = s_now_ms();
}

/* Pause one ADSP sensor stream with sample_rate=0.0 Hz (disables streaming in SEE without
 * cancelling the client/QRTR session). Used on console display-off, D3 and host disable. */
static void sns_pause_sensor(SNS_CTX *s, uint32_t idx) {
    SENS_SLOT *sl = &g_Slots[idx];
    if (!sl->has_suid) return;
    uint8_t inner[16];
    qshpb_writer wi;
    qshpb_writer_init(&wi, inner, sizeof(inner));
    qshpb_put_fixed32(&wi, 1u, QSH_RATE_BITS_ZERO);
    if (wi.err == QSHPB_OK)
        (void)sns_send_ssc(s, sl->suid_lo, sl->suid_hi, QSH_MSGID_STD_SENSOR_CFG, inner, (uint32_t)wi.pos, 0u);
    sl->sub_sent = 0;
    sl->sub_state = SUB_SUSPENDED;
    sl->sub_ms = 0;
}

static int sns_slot_wanted(SNS_CTX *s, uint32_t idx) {
    if (!sns_is_awake(s) || !s->qrtr_link_up || !s->ssc_found) return 0;
    if (!g_Slots[idx].has_suid) return 0;
    return __atomic_load_n(&s->host_en[idx], __ATOMIC_ACQUIRE) != 0L;
}

static void sns_handle_event(SNS_CTX *s, const QSH_SUID *src_suid, const QSH_CLIENT_EVENT *ev) {
    if (ev->has_suid_resp && ev->suid_data_type[0]) {
        for (uint32_t i = 0; i < SENS_COUNT; i++) {
            if (s_strcmp(ev->suid_data_type, g_SensNames[i]) == 0) {
                SENS_SLOT *sl = &g_Slots[i];
                int changed = (!sl->has_suid) ||
                              sl->suid_lo != ev->found_suid.low ||
                              sl->suid_hi != ev->found_suid.high;
                if (changed) {
                    /* Never downgrade a real SUID to a registry placeholder (0x1111../0xADDEADDE..) */
                    if (sl->has_suid &&
                        qsh_suid_is_placeholder(ev->found_suid.low, ev->found_suid.high) &&
                        !qsh_suid_is_placeholder(sl->suid_lo, sl->suid_hi)) {
                        break;
                    }
                    int had = sl->has_suid;
                    sl->suid_lo = ev->found_suid.low;
                    sl->suid_hi = ev->found_suid.high;
                    sl->has_suid = 1;
                    sl->sub_sent = 0;
                    sl->sub_state = SUB_NONE;
                    sl->sub_fallback = 0;
                    sl->sub_ms = 0;
                    sl->sub_retries = 0;
                    if (had) sl->events = 0;
                    if (s->dbg_suid_logs < 16u) {
                        s->dbg_suid_logs++;
                        sns_log_num_sync(had ? "[SNS] SUID update" : "[SNS] SUID found", i,
                                         (uint32_t)(sl->suid_lo & 0xFFFFFFFFULL),
                                         (uint32_t)(sl->suid_hi & 0xFFFFFFFFULL));
                    }
                    /* Do NOT subscribe here: the engine state machine subscribes only when
                     * awake && link up && host_en enabled, and pauses it again on display-off. */
                }
                break;
            }
        }
    }
    if (!ev->has_sensor_data || ev->data_count == 0u) {
        static uint32_t s_other_logs = 0u;
        if (!ev->has_suid_resp && s_other_logs < 16u) {
            s_other_logs++;
            WINSHENG_KLOG *lg = SnsGetLog();
            if (lg) {
                klog_str(lg, "[SNS] EV_RAW msg="); klog_u32(lg, ev->msg_id);
                klog_str(lg, " plen="); klog_u32(lg, ev->pay_len);
                klog_str(lg, " src="); klog_u32(lg, (uint32_t)src_suid->low);
                klog_str(lg, "/"); klog_u32(lg, (uint32_t)src_suid->high);
                klog_str(lg, " w="); klog_u32(lg, ev->pay_w0);
                klog_str(lg, ","); klog_u32(lg, ev->pay_w1);
                klog_nl(lg);
                SnsFlushLog();
            }
        }
        return;
    }
    int matched = 0;
    for (uint32_t i = 0; i < SENS_COUNT; i++) {
        SENS_SLOT *sl = &g_Slots[i];
        if (!sl->has_suid || sl->suid_lo != src_suid->low || sl->suid_hi != src_suid->high) continue;
        matched = 1;
        uint32_t cnt = ev->data_count > 4u ? 4u : ev->data_count;
        for (uint32_t k = 0; k < cnt; k++) sl->val_milli[k] = f32_to_milli(ev->data[k]);
        sl->data_count = cnt;
        sl->accuracy = ev->accuracy;
        sl->events++;
        sl->sub_retries = 0;
        sl->last_ms = s_now_ms();
        if (sl->dbg_data < 8u) {
            sl->dbg_data++;
            WINSHENG_KLOG *lg = SnsGetLog();
            if (lg) {
                klog_str(lg, "[SNS] DATA idx="); klog_u32(lg, i);
                klog_str(lg, " cnt="); klog_u32(lg, cnt);
                klog_str(lg, " v="); klog_u32(lg, (uint32_t)sl->val_milli[0]);
                klog_str(lg, ","); klog_u32(lg, (uint32_t)sl->val_milli[1]);
                klog_str(lg, ","); klog_u32(lg, (uint32_t)sl->val_milli[2]);
                klog_nl(lg);
                /* buffered; flushed with the next periodic stats write */
            }
        }
        if (i == SENS_ALS) {
            int emit = 0;
            uint32_t lux = qsh_als_filter_step(&s->als_filter, sl->val_milli[0], sl->last_ms, &emit);
            if (emit && s->als_cb) ExNotifyCallback(s->als_cb, (PVOID)(uintptr_t)lux, (PVOID)(uintptr_t)sl->accuracy);
        } else if (i == SENS_ACCEL && cnt >= 3u) {
            int16_t mg[3];
            qsh_accel_opd2404_milli_to_win_mg(sl->val_milli, mg);
            uint64_t packed = qsh_accel_pack(mg);
            if (s->acc_cb) ExNotifyCallback(s->acc_cb, (PVOID)(uintptr_t)packed, (PVOID)(uintptr_t)sl->accuracy);
        } else if (i == SENS_GYRO && cnt >= 3u) {
            int32_t mdps[3];
            qsh_gyro_opd2404_milli_to_win_mdps(sl->val_milli, mdps);
            if (s->gyro_cb) ExNotifyCallback(s->gyro_cb, mdps, NULL);
        }
        break;
    }
    if (!matched && s->dbg_parse_err < 4u) {
        s->dbg_parse_err++;
        WINSHENG_KLOG *lg = SnsGetLog();
        if (lg) {
            klog_str(lg, "[SNS] DATA unmatched msg="); klog_u32(lg, ev->msg_id);
            klog_str(lg, " src="); klog_u32(lg, (uint32_t)src_suid->low);
            klog_str(lg, "/"); klog_u32(lg, (uint32_t)src_suid->high);
            klog_str(lg, " cnt="); klog_u32(lg, ev->data_count);
            klog_nl(lg);
        }
    }
}

static void qrtr_on_ssc(void *ctx, QcomQrtr *q, uint32_t port, uint32_t node, uint32_t from_port,
                        const uint8_t *data, uint32_t length) {
    (void)q; (void)port; (void)node; (void)from_port;
    SNS_CTX *s = (SNS_CTX *)ctx;
    QcomQmiMessage m;
    if (qcom_qmi_parse(data, length, &m) != 0) return;
    if (s->dbg_qmi_logs < 14u) {
        s->dbg_qmi_logs++;
        WINSHENG_KLOG *lg = SnsGetLog();
        if (lg) {
            uint32_t w0 = length >= 11u ? rd32(data + 7) : 0;
            uint32_t w1 = length >= 15u ? rd32(data + 11) : 0;
            uint32_t w2 = length >= 19u ? rd32(data + 15) : 0;
            uint32_t w3 = length >= 23u ? rd32(data + 19) : 0;
            klog_str(lg, "[SNS] QMI_RX t="); klog_u32(lg, m.type);
            klog_str(lg, " m="); klog_u32(lg, m.message);
            klog_str(lg, " x="); klog_u32(lg, m.transaction);
            klog_str(lg, " l="); klog_u32(lg, length);
            klog_str(lg, " w="); klog_u32(lg, w0);
            klog_str(lg, ","); klog_u32(lg, w1);
            klog_str(lg, ","); klog_u32(lg, w2);
            klog_str(lg, ","); klog_u32(lg, w3);
            klog_nl(lg);
            SnsFlushLog();
        }
    }
    if (m.type == QCOM_QMI_RESPONSE && m.message == 0x0020u) {
        s->ssc_resps++;
        return;
    }
    if (m.type == QCOM_QMI_INDICATION && (m.message == 0x21u || m.message == 0x22u)) {
        s->ssc_inds++;
        uint64_t cid = 0;
        const uint8_t *pb = NULL;
        size_t pb_len = 0;
        int prc = qsh_qmi_extract_ind_pb(data, length, &cid, &pb, &pb_len);
        if (prc != 0 || !pb || pb_len == 0) {
            if (s->dbg_parse_err < 8u) {
                s->dbg_parse_err++;
                sns_log_num_sync("[SNS] SSC_EXT fail", (uint32_t)prc, length, s->ssc_inds);
            }
            return;
        }
        QSH_EVENT_LIST lst;
        int erc = qsh_pb_parse_client_events(pb, pb_len, &lst);
        if (erc == 0) {
            if (s->dbg_suid_rx < 8u) {
                for (uint32_t ei = 0; ei < lst.count && s->dbg_suid_rx < 8u; ei++) {
                    const QSH_CLIENT_EVENT *ce = &lst.ev[ei];
                    if (!ce->has_suid_resp) continue;
                    s->dbg_suid_rx++;
                    WINSHENG_KLOG *lg = SnsGetLog();
                    if (!lg) break;
                    klog_str(lg, "[SNS] SSC_SUID dt='"); klog_str(lg, ce->suid_data_type);
                    klog_str(lg, "' lo="); klog_u32(lg, (uint32_t)ce->found_suid.low);
                    klog_str(lg, "/"); klog_u32(lg, (uint32_t)(ce->found_suid.low >> 32));
                    klog_str(lg, " hi="); klog_u32(lg, (uint32_t)ce->found_suid.high);
                    klog_str(lg, "/"); klog_u32(lg, (uint32_t)(ce->found_suid.high >> 32));
                    klog_nl(lg);
                }
            }
            for (uint32_t ei = 0; ei < lst.count; ei++)
                sns_handle_event(s, &lst.src_suid, &lst.ev[ei]);
        } else if (s->dbg_parse_err < 8u) {
            s->dbg_parse_err++;
            sns_log_num_sync("[SNS] SSC_PARSE fail", (uint32_t)erc, (uint32_t)pb_len, s->ssc_inds);
        }
    }
}

static void sns_qrtr_drain_ring(SNS_CTX *s) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_ring_lock);
    s->qrtr_head = 0;
    s->qrtr_tail = 0;
    s->qrtr_count = 0;
    KeReleaseSpinLock(&s->qrtr_ring_lock, irql);
}

static void sns_slots_reset_discovery(void) {
    for (uint32_t i = 0; i < SENS_COUNT; i++) {
        uint32_t events = g_Slots[i].events;
        uint8_t *z = (uint8_t *)&g_Slots[i];
        for (uint32_t k = 0; k < sizeof(SENS_SLOT); k++) z[k] = 0;
        g_Slots[i].events = events;
    }
}

static void sns_qrtr_session_reset(SNS_CTX *s) {
    qcom_tftp_shutdown(&s->tftp);
    s->qrtr_link_up = 0;
    s->qrtr_hello_sent = 0;
    s->ssc_found = 0;
    s->ssc_node = 0;
    s->ssc_port = 0;
    s->suid_queried = 0;
    s->tried_alt_msgid = 0;
    s->last_query_ms = 0;
    s->link_active_applied = 0;
    s->ssc_inds = 0;
    s->ssc_resps = 0;
    s->frpc_ready_ms = 0;
    s->requery1 = 0;
    s->requery2 = 0;
    sns_slots_reset_discovery();
    sns_qrtr_drain_ring(s);
}

static void sns_qrtr_start_session(SNS_CTX *s, uint64_t now) {
    (void)now;
    qcom_qrtr_init(&s->qrtr, 1u, qrtr_bridge_send, s);
    (void)qcom_qrtr_add_service(&s->qrtr, QCOM_SERVLOC_SERVICE, QCOM_SERVLOC_INSTANCE, 1u, qrtr_on_servloc, s);
    (void)qcom_qrtr_add_service(&s->qrtr, 0u, 0u, 2u, qrtr_on_ssc, s);
    qcom_tftp_init(&s->tftp, &s->qrtr, sns_tftp_read, sns_tftp_free, sns_tftp_log, s);
    s->tftp_logs = 0u;
    (void)qcom_qrtr_add_service(&s->qrtr, QCOM_TFTP_SVC_ID, 0x0001U, QCOM_TFTP_LISTEN_PORT0, qrtr_on_tftp, s);
    (void)qcom_qrtr_add_service(&s->qrtr, QCOM_TFTP_SVC_ID, 0x0101U, QCOM_TFTP_LISTEN_PORT1, qrtr_on_tftp, s);
    (void)qcom_qrtr_add_service(&s->qrtr, QCOM_TFTP_SVC_ID, 0x0201U, QCOM_TFTP_LISTEN_PORT2, qrtr_on_tftp, s);
    (void)qcom_qrtr_add_service(&s->qrtr, QCOM_TFTP_SVC_ID, 0x0301U, QCOM_TFTP_LISTEN_PORT3, qrtr_on_tftp, s);
    (void)qcom_qrtr_add_service(&s->qrtr, QCOM_TFTP_SVC_ID, 0x0000U, QCOM_TFTP_LISTEN_PORT0 + 1U, qrtr_on_tftp, s);
    (void)qcom_qrtr_add_service(&s->qrtr, QCOM_TFTP_SVC_ID, 0x0002U, QCOM_TFTP_LISTEN_PORT2 + 1U, qrtr_on_tftp, s);
    s->qrtr_link_up = 1;
    qcom_qrtr_start(&s->qrtr);
    s->qrtr_hello_sent = s->qrtr.hello_sent;
    s->dbg_frpc_logs = 0;
    s->dbg_qrtr_logs = 0;
    s->dbg_qmi_logs = 0;
    s->dbg_open_logs = 0;
    s->ssc_inds = 0;
    s->ssc_resps = 0;
    s->frpc_ready_ms = 0;
    s->requery1 = 0;
    s->requery2 = 0;
    s->qrtr_sessions++;
    sns_log_num_sync("[SNS] QRTR session start", s->qrtr_sessions, s->qrtr.hello_sent, 0);
}

static VOID NTAPI qrtr_rx_callback(PVOID ctx, PVOID a1, PVOID a2) {
    SNS_CTX *s = (SNS_CTX *)ctx;
    const uint8_t *data = (const uint8_t *)a1;
    uint32_t len = (uint32_t)(uintptr_t)a2;
    if (!s || !data || len == 0u) return;
    if (!s->qrtr_link_up) return;
    if (len > QRTR_RING_PKT - 4u) return;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_ring_lock);
    if (s->qrtr_count < QRTR_RING_SLOTS && s->qrtr_rx_ring) {
        uint8_t *slot = s->qrtr_rx_ring + s->qrtr_tail * QRTR_RING_PKT;
        put32(slot, len);
        memcpy(slot + 4, data, len);
        s->qrtr_tail = (s->qrtr_tail + 1u) % QRTR_RING_SLOTS;
        s->qrtr_count++;
    }
    KeReleaseSpinLock(&s->qrtr_ring_lock, irql);
    KeSetEvent(&s->qrtr_ev, 0, FALSE);
}

static int sns_any_stream_active(void) {
    for (uint32_t i = 0; i < SENS_COUNT; i++) {
        SENS_SLOT *sl = &g_Slots[i];
        if (sl->has_suid && sl->sub_state == SUB_ACTIVE) {
            if (i != SENS_ALS || sl->sub_fallback) return 1;
        }
    }
    return 0;
}

static uint64_t sns_qrtr_timeout_ms(SNS_CTX *s, uint64_t now, uint64_t next_link_ms,
                                    uint64_t next_hello_ms, uint64_t next_stats_ms) {
    int awake = sns_is_awake(s);
    uint64_t w;
    if (!s->qrtr_link_up) {
        w = awake ? 250ULL : 1000ULL;
    } else if (!awake) {
        w = (__atomic_load_n(&s->d3_active, __ATOMIC_ACQUIRE) != 0L) ? 2000ULL : 1000ULL;
    } else {
        w = sns_any_stream_active() ? 40ULL : 500ULL;
    }
#define SNS_CLAMP_WAIT(dline) do { \
        uint64_t _dl = (dline); \
        if (_dl != 0ULL) { \
            uint64_t _rem = (_dl > now) ? (_dl - now) : 1ULL; \
            if (_rem < w) w = _rem; \
        } \
    } while (0)
    SNS_CLAMP_WAIT(next_link_ms);
    if (s->qrtr_link_up) {
        if (!s->qrtr.hello_received) SNS_CLAMP_WAIT(next_hello_ms);
        if (s->ssc_found) {
            int any_suid = 0, all_suid = 1;
            for (uint32_t i = 0; i < SENS_COUNT; i++) {
                if (g_Slots[i].has_suid) any_suid = 1; else all_suid = 0;
            }
            if (!all_suid && s->frpc_ready_ms && s->requery2 < 24u)
                SNS_CLAMP_WAIT(s->last_query_ms + 5000ULL);
            if (!any_suid && !s->tried_alt_msgid)
                SNS_CLAMP_WAIT(s->last_query_ms + 6000ULL);
            for (uint32_t i = 0; i < SENS_COUNT; i++) {
                SENS_SLOT *sl = &g_Slots[i];
                if (sl->has_suid && sl->sub_state == SUB_ACTIVE && sl->events == 0u && sl->sub_ms)
                    SNS_CLAMP_WAIT(sl->sub_ms + 3000ULL);
            }
        }
    }
    if (awake) SNS_CLAMP_WAIT(next_stats_ms);
#undef SNS_CLAMP_WAIT
    if (w > 2000ULL) w = 2000ULL;
    if (w < 1ULL) w = 1ULL;
    return w;
}

static void sns_qrtr_wait(SNS_CTX *s, uint64_t timeout_ms) {
    PVOID objs[3] = { &s->qrtr_ev, &s->work_ev, &s->stop_ev };
    LARGE_INTEGER to;
    to.QuadPart = -10000LL * (LONGLONG)timeout_ms;
    /* WaitAny (KWAIT_TYPE WaitAny = 0): RX packet, state change or stop wakes immediately. */
    (void)KeWaitForMultipleObjects(3U, objs, 0U /* WaitAny */, Executive, KernelMode,
                                   FALSE, &to, NULL);
}

static void qrtr_engine_thread(PVOID param) {
    SNS_CTX *s = (SNS_CTX *)param;
    uint64_t next_link_ms = 0;
    uint64_t next_hello_ms = 0;
    uint64_t next_stats_ms = s_now_ms() + SNS_STATS_PERIOD_MS;
    uint32_t seen_resume = (uint32_t)__atomic_load_n(&s->resume_gen, __ATOMIC_ACQUIRE);
    uint32_t seen_state = (uint32_t)__atomic_load_n(&s->state_gen, __ATOMIC_ACQUIRE);
    uint8_t pkt[QRTR_RING_PKT];

    sns_qrtr_session_reset(s);
    while (!s->stop) {
        uint64_t now = s_now_ms();
        if (s->stop) break;

        uint32_t rgen = (uint32_t)__atomic_load_n(&s->resume_gen, __ATOMIC_ACQUIRE);
        if (rgen != seen_resume) {
            seen_resume = rgen;
            uint32_t up = 0;
            link_ctl(s->qrtr_ctl_cb, CAIHONG_ADSP_CMD_QUERY, 0, NULL, 0, &up);
            sns_qrtr_session_reset(s);
            if (up) {
                sns_qrtr_start_session(s, now);
                sns_log_num_sync("[SNS] QRTR resume reconnect", s->qrtr_sessions, 0, 0);
            } else {
                sns_log_num_sync("[SNS] QRTR resume link down", 0, 0, 0);
            }
            next_link_ms = now + (sns_is_awake(s) ? 250ULL : 1000ULL);
            next_hello_ms = now + 500ULL;
            seen_state = (uint32_t)__atomic_load_n(&s->state_gen, __ATOMIC_ACQUIRE);
            continue;
        }

        /* Display-off/D3/host-feature transition: work_ev wakes this thread immediately.
         * QRTR transport stays alive; only ADSP subscriptions are paused/resumed. */
        uint32_t sgen = (uint32_t)__atomic_load_n(&s->state_gen, __ATOMIC_ACQUIRE);
        if (sgen != seen_state) {
            seen_state = sgen;
            int awake = sns_is_awake(s);
            now = s_now_ms();
            if (awake) {
                uint32_t up = 0;
                link_ctl(s->qrtr_ctl_cb, CAIHONG_ADSP_CMD_QUERY, 0, NULL, 0, &up);
                if (!up) {
                    if (s->qrtr_link_up) {
                        link_ctl(s->qrtr_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 0, NULL, 0, NULL);
                        s->link_active_applied = 0;
                        sns_log_num_sync("[SNS] QRTR link down", 0, 0, 0);
                        sns_qrtr_session_reset(s);
                    }
                    next_link_ms = now + 250ULL;
                } else if (!s->qrtr_link_up) {
                    sns_qrtr_start_session(s, now);
                    next_hello_ms = now + 500ULL;
                    next_link_ms = now + 1000ULL;
                } else {
                    next_link_ms = now + 1000ULL;
                }
            } else {
                int d3 = (__atomic_load_n(&s->d3_active, __ATOMIC_ACQUIRE) != 0L);
                next_link_ms = now + (d3 ? 2000ULL : 1000ULL);
            }
            next_stats_ms = now + SNS_STATS_PERIOD_MS;
            uint32_t host_bits = (__atomic_load_n(&s->host_en[SENS_ALS], __ATOMIC_ACQUIRE) ? 1u : 0u) |
                                 (__atomic_load_n(&s->host_en[SENS_ACCEL], __ATOMIC_ACQUIRE) ? 2u : 0u) |
                                 (__atomic_load_n(&s->host_en[SENS_GYRO], __ATOMIC_ACQUIRE) ? 4u : 0u);
            sns_log_num("[SNS] state awake/en/disp", (uint32_t)awake, host_bits,
                        (uint32_t)__atomic_load_n(&s->display_on, __ATOMIC_ACQUIRE));
        }

        /* Link health probe: 1 Hz awake, 4 Hz while link-down+awake, 0.5-1 Hz paused. */
        if (now >= next_link_ms) {
            int awake = sns_is_awake(s);
            int d3 = (__atomic_load_n(&s->d3_active, __ATOMIC_ACQUIRE) != 0L);
            uint64_t period;
            if (!s->qrtr_link_up) period = awake ? 250ULL : 1000ULL;
            else period = awake ? 1000ULL : (d3 ? 2000ULL : 1000ULL);
            next_link_ms = now + period;
            uint32_t up = 0;
            link_ctl(s->qrtr_ctl_cb, CAIHONG_ADSP_CMD_QUERY, 0, NULL, 0, &up);
            if (!up) {
                if (s->qrtr_link_up) {
                    link_ctl(s->qrtr_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 0, NULL, 0, NULL);
                    s->link_active_applied = 0;
                    sns_log_num_sync("[SNS] QRTR link down", 0, 0, 0);
                    sns_qrtr_session_reset(s);
                }
            } else if (!s->qrtr_link_up) {
                sns_qrtr_start_session(s, now);
                next_hello_ms = now + 500ULL;
                next_link_ms = now + (awake ? 1000ULL : 2000ULL);
            }
        }

        if (!s->qrtr_link_up) {
            uint64_t wait_ms = sns_qrtr_timeout_ms(s, now, next_link_ms, next_hello_ms, next_stats_ms);
            sns_qrtr_wait(s, wait_ms);
            continue;
        }

        while (s->qrtr_count > 0u) {
            uint32_t len = 0;
            KIRQL irql = KeAcquireSpinLockRaiseToDpc(&s->qrtr_ring_lock);
            if (s->qrtr_count > 0u) {
                uint8_t *slot = s->qrtr_rx_ring + s->qrtr_head * QRTR_RING_PKT;
                len = rd32(slot);
                if (len > QRTR_RING_PKT - 4u) len = QRTR_RING_PKT - 4u;
                memcpy(pkt, slot + 4, len);
                s->qrtr_head = (s->qrtr_head + 1u) % QRTR_RING_SLOTS;
                s->qrtr_count--;
            }
            KeReleaseSpinLock(&s->qrtr_ring_lock, irql);
            if (len) {
                if (len >= 32u && s->dbg_qrtr_logs < 96u) {
                    uint32_t qtype = rd32(pkt + 4), qsn = rd32(pkt + 8), qsp = rd32(pkt + 12), qsz = rd32(pkt + 20), qdp = rd32(pkt + 28);
                    if (qtype == 1u) {
                        s->dbg_qrtr_logs++;
                        WINSHENG_KLOG *lg = SnsGetLog();
                        if (lg) {
                            klog_str(lg, "[SNS] QRTR_DATA sn="); klog_u32(lg, qsn);
                            klog_str(lg, " sp="); klog_u32(lg, qsp);
                            klog_str(lg, " dp="); klog_u32(lg, qdp);
                            klog_str(lg, " sz="); klog_u32(lg, qsz);
                            klog_nl(lg);
                            SnsFlushLog();
                        }
                    }
                }
                (void)qcom_qrtr_receive(&s->qrtr, pkt, len);
            }
        }
        if (!s->qrtr.hello_received) {
            if (now >= next_hello_ms) {
                s->qrtr.hello_sent = 0;
                qcom_qrtr_start(&s->qrtr);
                s->qrtr_hello_sent = s->qrtr.hello_sent;
                next_hello_ms = now + 500ULL;
            }
        } else {
            next_hello_ms = now + 500ULL;
        }
        int ridx = qcom_qrtr_find_remote(&s->qrtr, 0x190u);
        if (ridx >= 0 && (!s->ssc_found || s->ssc_node != s->qrtr.remote[ridx].node || s->ssc_port != s->qrtr.remote[ridx].port)) {
            s->ssc_found = 1;
            s->ssc_node = s->qrtr.remote[ridx].node;
            s->ssc_port = s->qrtr.remote[ridx].port;
            sns_log_num_sync("[SNS] SSC 0x190 found", s->ssc_node, s->ssc_port, 0);
            s->last_query_ms = 0;
            s->suid_queried = 0;
            s->tried_alt_msgid = 0;
            sns_query_all(s);
        } else if (ridx < 0 && s->ssc_found) {
            s->ssc_found = 0;
            s->suid_queried = 0;
            s->tried_alt_msgid = 0;
            s->last_query_ms = 0;
            sns_slots_reset_discovery();
            sns_log_num_sync("[SNS] SSC 0x190 removed", 0, 0, 0);
        }
        now = s_now_ms();
        if (s->ssc_found) {
            int awake = sns_is_awake(s);
            int any_suid = 0, all_suid = 1;
            for (uint32_t i = 0; i < SENS_COUNT; i++) {
                if (g_Slots[i].has_suid) any_suid = 1;
                else all_suid = 0;
            }
            if (!s->frpc_ready_ms && s->stage >= 5) s->frpc_ready_ms = now;
            if (awake && !all_suid && s->frpc_ready_ms && s->requery2 < 24u && now >= s->last_query_ms + 5000ULL) {
                s->requery1 = 1;
                s->requery2++;
                sns_log_num("[SNS] SUID requery", s->requery2, s->ssc_inds, (uint32_t)now);
                sns_query_all(s);
            }
            if (awake && !any_suid && !s->tried_alt_msgid && now >= s->last_query_ms + 6000ULL) {
                s->tried_alt_msgid = 1;
                if (s->ssc_inds == 0u) {
                    s->use_varint_msgid = s->use_varint_msgid ? 0 : 1;
                    sns_log_num_sync("[SNS] SUID alt msgid", s->use_varint_msgid, 0, 0);
                    sns_query_all(s);
                }
            }
            for (uint32_t i = 0; i < SENS_COUNT; i++) {
                SENS_SLOT *sl = &g_Slots[i];
                if (!sl->has_suid) continue;
                if (sns_slot_wanted(s, i)) {
                    if (sl->sub_state != SUB_ACTIVE) {
                        if (sl->sub_state == SUB_SUSPENDED) sl->sub_retries = 0;
                        sns_subscribe(s, i, (i == SENS_ALS && sl->sub_fallback) ? 1 : 0);
                        sl->sub_retries = 0;
                    } else if (!sl->events && sl->sub_ms && now >= sl->sub_ms + 3000ULL) {
                        if (i == SENS_ALS) sl->sub_fallback = 1;
                        if (sl->sub_retries < 3u) {
                            sl->sub_retries++;
                            sns_log_num("[SNS] sub retry idx/retry/gap", i, sl->sub_retries, (uint32_t)(now - sl->sub_ms));
                        }
                        sns_subscribe(s, i, (i == SENS_ALS && sl->sub_fallback) ? 1 : 0);
                    }
                } else if (sl->sub_state == SUB_ACTIVE) {
                    sns_pause_sensor(s, i);
                    sns_log_num("[SNS] paused sensor idx/state/awake", i, sl->sub_state, (uint32_t)awake);
                }
            }
        }

        /* Tell QcomPower's GLink relay to stay at low latency (2 ms) only while an awake
         * host-enabled sensor needs it; drop to relay idle (20 ms) on display-off/D3. */
        int awake = sns_is_awake(s);
        int want_active = 0;
        if (awake && s->qrtr_link_up && s->ssc_found) {
            for (uint32_t i = 0; i < SENS_COUNT; i++) {
                if (g_Slots[i].has_suid && __atomic_load_n(&s->host_en[i], __ATOMIC_ACQUIRE) != 0L) {
                    want_active = 1;
                    break;
                }
            }
        }
        uint8_t applied_now = want_active ? 1u : 0u;
        if (applied_now != s->link_active_applied) {
            link_ctl(s->qrtr_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, applied_now ? 1u : 0u, NULL, 0, NULL);
            s->link_active_applied = applied_now;
        }

        /* Buffered stats every 10 min while awake and changing: NO SnsFlushLog / disk I/O. */
        if (awake && now >= next_stats_ms) {
            next_stats_ms = now + SNS_STATS_PERIOD_MS;
            uint32_t sum = s->qrtr.rx_packets + s->qrtr.tx_packets + s->qrtr_tx_fail +
                           g_Slots[SENS_ALS].events + g_Slots[SENS_ACCEL].events + g_Slots[SENS_GYRO].events +
                           s->frpc_calls + s->ssc_inds;
            WINSHENG_KLOG *lg = SnsGetLog();
            if (sum != s->last_stats_sum && lg && lg->len + 512u < WINSHENG_KLOG_CAP) {
                s->last_stats_sum = sum;
                sns_log_num("[SNS] QRTR stats rx/tx/fail", s->qrtr.rx_packets, s->qrtr.tx_packets, s->qrtr_tx_fail);
                sns_log_num("[SNS] SNS stats suid/events/inds",
                            (uint32_t)(g_Slots[0].has_suid + g_Slots[1].has_suid + g_Slots[2].has_suid),
                            g_Slots[0].events + g_Slots[1].events + g_Slots[2].events, s->ssc_inds);
                sns_log_num("[SNS] FRPC stats calls/rd/unsup", s->frpc_calls, s->frpc_reads, s->frpc_unsup);
            }
        }

        uint64_t wait_ms = sns_qrtr_timeout_ms(s, now, next_link_ms, next_hello_ms, next_stats_ms);
        sns_qrtr_wait(s, wait_ms);
    }
    sns_log_num_sync("[SNS] engine stop slots", g_Slots[0].events, g_Slots[1].events, g_Slots[2].events);
    s->qrtr_thread_done = 1;
    PsTerminateSystemThread(0);
}

void *CaihongSnsStart(void) {
    SNS_CTX *s = &g_Sns;
    if (s->started) return s;
    for (uint32_t i = 0; i < sizeof(*s); i++) ((uint8_t *)s)[i] = 0;
    for (uint32_t i = 0; i < 3u * sizeof(SENS_SLOT); i++) ((uint8_t *)g_Slots)[i] = 0;
    s->stage = 0;
    s->qmi_txn = 1u;
    s->seq = 1u;
    KeInitializeSpinLock(&s->rx_lock);
    KeInitializeSpinLock(&s->qrtr_ring_lock);
    KeInitializeEvent(&s->answer_ev, 1, FALSE);
    KeInitializeEvent(&s->frpc_ev[0], 1, FALSE);
    KeInitializeEvent(&s->frpc_ev[1], 1, FALSE);
    KeInitializeEvent(&s->qrtr_ev, 1, FALSE);
    KeInitializeEvent(&s->work_ev, 1, FALSE);
    KeInitializeEvent(&s->stop_ev, 1, FALSE);
    /* Defaults match QcomSensors SensorAddDevice: display on, D0, ALS+Accel enabled, Gyro idle. */
    __atomic_store_n(&s->display_on, 1L, __ATOMIC_RELEASE);
    __atomic_store_n(&s->d3_active, 0L, __ATOMIC_RELEASE);
    __atomic_store_n(&s->host_en[SENS_ALS], 1L, __ATOMIC_RELEASE);
    __atomic_store_n(&s->host_en[SENS_ACCEL], 1L, __ATOMIC_RELEASE);
    __atomic_store_n(&s->host_en[SENS_GYRO], 0L, __ATOMIC_RELEASE);

    s->qrtr_rx_ring = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)QRTR_RING_SLOTS * QRTR_RING_PKT, SNS_TAG);
    if (!s->qrtr_rx_ring) return NULL;

    /* Open the callback contract with QcomSensors (HID owner) and QcomPower (GLink owner) */
    UNICODE_STRING u; OBJECT_ATTRIBUTES oa;
    RtlInitUnicodeString(&u, CAIHONG_ADSP_QRTR_CTL_CB);
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    (void)ExCreateCallback(&s->qrtr_ctl_cb, &oa, TRUE, TRUE);
    RtlInitUnicodeString(&u, CAIHONG_ADSP_FRPC_CTL_CB);
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    (void)ExCreateCallback(&s->frpc_ctl_cb, &oa, TRUE, TRUE);
    RtlInitUnicodeString(&u, CAIHONG_ADSP_QRTR_RX_CB);
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    if (NT_SUCCESS(ExCreateCallback(&s->qrtr_rx_cb, &oa, TRUE, TRUE)) && s->qrtr_rx_cb)
        s->rx_reg = ExRegisterCallback(s->qrtr_rx_cb, qrtr_rx_callback, s);
    RtlInitUnicodeString(&u, CAIHONG_ADSP_FRPC_RX_CB);
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    if (NT_SUCCESS(ExCreateCallback(&s->frpc_rx_obj, &oa, TRUE, TRUE)) && s->frpc_rx_obj)
        s->frpc_rx_reg = ExRegisterCallback(s->frpc_rx_obj, frpc_rx_callback, s);

    RtlInitUnicodeString(&u, L"\\Callback\\WinShengAlsLux");
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    (void)ExCreateCallback(&s->als_cb, &oa, TRUE, TRUE);
    RtlInitUnicodeString(&u, L"\\Callback\\WinShengAccel");
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    (void)ExCreateCallback(&s->acc_cb, &oa, TRUE, TRUE);
    RtlInitUnicodeString(&u, L"\\Callback\\WinShengGyro");
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    (void)ExCreateCallback(&s->gyro_cb, &oa, TRUE, TRUE);

    s->started = 1;
    HANDLE h = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&h, 0x001F03FFu, NULL, NULL, NULL, qrtr_engine_thread, s)) && h) {
        (void)ObReferenceObjectByHandle(h, 0x001F03FFu, NULL, 0, &s->qrtr_thread_obj, NULL);
        ZwClose(h);
    }
    h = NULL;
    if (NT_SUCCESS(PsCreateSystemThread(&h, 0x001F03FFu, NULL, NULL, NULL, frpc_thread, s)) && h) {
        (void)ObReferenceObjectByHandle(h, 0x001F03FFu, NULL, 0, &s->thread_obj, NULL);
        ZwClose(h);
    }
    sns_log_num_sync("[SNS] engine started", s->qrtr_ctl_cb ? 1u : 0u, s->frpc_ctl_cb ? 1u : 0u, 0);
    return s;
}

void CaihongSnsSetPower(void *handle, int display_on, int d3) {
    SNS_CTX *s = (SNS_CTX *)handle;
    if (!s || !s->started) return;
    LONG new_disp = display_on ? 1L : 0L;
    LONG new_d3 = d3 ? 1L : 0L;
    LONG prev_disp = __atomic_exchange_n(&s->display_on, new_disp, __ATOMIC_ACQ_REL);
    LONG prev_d3 = __atomic_exchange_n(&s->d3_active, new_d3, __ATOMIC_ACQ_REL);
    if (prev_disp != new_disp || prev_d3 != new_d3) {
        __atomic_add_fetch(&s->state_gen, 1, __ATOMIC_ACQ_REL);
        KeSetEvent(&s->work_ev, 0, FALSE);
    }
}

void CaihongSnsSetHostFeature(void *handle, uint32_t sensor, int enabled) {
    SNS_CTX *s = (SNS_CTX *)handle;
    if (!s || !s->started || sensor >= SENS_COUNT) return;
    LONG want = enabled ? 1L : 0L;
    LONG prev = __atomic_exchange_n(&s->host_en[sensor], want, __ATOMIC_ACQ_REL);
    if (prev != want) {
        __atomic_add_fetch(&s->state_gen, 1, __ATOMIC_ACQ_REL);
        KeSetEvent(&s->work_ev, 0, FALSE);
    }
}

void CaihongSnsOnResume(void *handle) {
    SNS_CTX *s = (SNS_CTX *)handle;
    if (!s || !s->started) return;
    __atomic_add_fetch(&s->resume_gen, 1, __ATOMIC_ACQ_REL);
    __atomic_store_n(&s->reconnect_req, 1, __ATOMIC_RELEASE);
    KeSetEvent(&s->qrtr_ev, 0, FALSE);
    KeSetEvent(&s->work_ev, 0, FALSE);
    KeSetEvent(&s->answer_ev, 0, FALSE);
    KeSetEvent(&s->frpc_ev[0], 0, FALSE);
    KeSetEvent(&s->frpc_ev[1], 0, FALSE);
}

void CaihongSnsStop(void *handle) {
    SNS_CTX *s = (SNS_CTX *)handle;
    if (!s || !s->started) return;
    __atomic_store_n(&s->stop, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&s->reconnect_req, 1, __ATOMIC_RELEASE);
    KeSetEvent(&s->stop_ev, 0, FALSE);
    KeSetEvent(&s->work_ev, 0, FALSE);
    KeSetEvent(&s->qrtr_ev, 0, FALSE);
    KeSetEvent(&s->answer_ev, 0, FALSE);
    KeSetEvent(&s->frpc_ev[0], 0, FALSE);
    KeSetEvent(&s->frpc_ev[1], 0, FALSE);
    link_ctl(s->frpc_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 0, NULL, 0, NULL);
    link_ctl(s->qrtr_ctl_cb, CAIHONG_ADSP_CMD_SET_ACTIVE, 0, NULL, 0, NULL);
    LARGE_INTEGER to; to.QuadPart = -10000LL * 5000LL;
    if (s->qrtr_thread_obj) {
        (void)KeWaitForSingleObject(s->qrtr_thread_obj, 0, 0, FALSE, &to);
        ObfDereferenceObject(s->qrtr_thread_obj);
        s->qrtr_thread_obj = NULL;
    }
    if (s->thread_obj) {
        (void)KeWaitForSingleObject(s->thread_obj, 0, 0, FALSE, &to);
        ObfDereferenceObject(s->thread_obj);
        s->thread_obj = NULL;
    }
    if (s->frpc_rx_reg) { ExUnregisterCallback(s->frpc_rx_reg); s->frpc_rx_reg = NULL; }
    if (s->frpc_rx_obj) { ObfDereferenceObject(s->frpc_rx_obj); s->frpc_rx_obj = NULL; }
    if (s->rx_reg) { ExUnregisterCallback(s->rx_reg); s->rx_reg = NULL; }
    if (s->qrtr_rx_cb) { ObfDereferenceObject(s->qrtr_rx_cb); s->qrtr_rx_cb = NULL; }
    if (s->qrtr_ctl_cb) { ObfDereferenceObject(s->qrtr_ctl_cb); s->qrtr_ctl_cb = NULL; }
    if (s->frpc_ctl_cb) { ObfDereferenceObject(s->frpc_ctl_cb); s->frpc_ctl_cb = NULL; }
    if (s->als_cb) { ObfDereferenceObject(s->als_cb); s->als_cb = NULL; }
    if (s->acc_cb) { ObfDereferenceObject(s->acc_cb); s->acc_cb = NULL; }
    if (s->gyro_cb) { ObfDereferenceObject(s->gyro_cb); s->gyro_cb = NULL; }
    if (s->smmu_va) {
        for (uint32_t i = 0; i < s->added_smr_count; i++) wrreg(s->smmu_va, 0x800u + 4u * (uint32_t)s->added_smr[i], 0u);
        MmUnmapIoSpace((PVOID)s->smmu_va, FRPC_SMMU_SIZE);
        s->smmu_va = NULL;
    }
    if (s->dma_va) { MmFreeContiguousMemorySpecifyCache(s->dma_va, FRPC_DMA_BYTES, MmNonCached); s->dma_va = NULL; }
    if (s->in_buf) { ExFreePoolWithTag(s->in_buf, SNS_TAG); s->in_buf = NULL; }
    if (s->out_buf) { ExFreePoolWithTag(s->out_buf, SNS_TAG); s->out_buf = NULL; }
    if (s->rw_pool) { ExFreePoolWithTag(s->rw_pool, SNS_TAG); s->rw_pool = NULL; }
    if (s->qrtr_rx_ring) { ExFreePoolWithTag(s->qrtr_rx_ring, SNS_TAG); s->qrtr_rx_ring = NULL; }
    s->started = 0;
}