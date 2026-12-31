/*
 * CaihongAudHw.c - OPD2404 (SM8650) 6-Speaker AudioReach Secondary TDM +
 * 6x AW88261 Hardware Engine for Windows 11 ARM64 PortCls WaveRT.
 */
#include <ntddk.h>
#include <stdint.h>
#include <stddef.h>
#include "CaihongAudHw.h"
#include "CaihongAudioDsp.h"
#include "CaihongAudioIpc.h"

#define AUD_LOG_PATH            L"\\??\\C:\\Users\\Public\\caihong_audio.log"

/* SM8650 OPD2404 physical hardware bases */
#define PA_GCC                  0x00100000ULL
#define PA_TLMM                 0x0F100000ULL
#define PA_SMMU                 0x15000000ULL
#define SZ_SMMU                 0x00100000U
#define PA_I2C_HUB_SE4          0x00990000ULL /* Left amps */
#define PA_I2C_HUB_SE7          0x0099C000ULL /* Right amps */

#define GCC_VOTE_OFF            0x52008U
#define GCC_VOTE_BITS           ((1U << 7) | (1U << 8) | (1U << 14) | (1U << 17))
#define HUB_CLK_CFG             ((2U << 4) | 1U)
#define HUB_SCL_COUNTERS        ((7U << 20) | (10U << 10) | 24U)

/* AudioReach Secondary TDM constants (OPD2404 ACDB verified) */
#define GPR_DOMAIN_ADSP         2U
#define GPR_DOMAIN_APPS         3U
#define GPR_PORT                0x2001U
#define GPR_MAX_PKT             512U
#define AR_APM_IID              1U
#define AR_OP_GRAPH_OPEN        0x01001000U
#define AR_OP_GRAPH_PREPARE     0x01001001U
#define AR_OP_GRAPH_START       0x01001002U
#define AR_OP_GRAPH_STOP        0x01001003U
#define AR_OP_GRAPH_CLOSE       0x01001004U
#define AR_OP_SET_CFG           0x01001006U
#define AR_OP_MEM_MAP           0x0100100CU
#define AR_OP_MEM_UNMAP         0x0100100DU
#define AR_OP_MEM_MAP_DONE      0x02001001U
#define AR_OP_BASIC_RESULT      0x02001005U
#define AR_OP_WRITE             0x0400100AU
#define AR_OP_WRITE_DONE        0x05001004U
#define AR_OP_READ              0x0400100BU
#define AR_OP_READ_DONE         0x05001005U
#define AR_PRM_IID              2U
#define AR_OP_PRM_REQUEST       0x0100100FU
#define AR_OP_PRM_REQUEST_DONE  0x02001002U
#define AR_CLK_TX_CORE_MCLK     0x30CU

#define AR_SG_PLAY              0x4001U
#define AR_SG_CAPTURE           0x4003U
#define AR_SG_SPEAKER           0x4005U
#define AR_SG_MIC               0x4007U
#define AR_IID_PLAY_SHMEM       0x6001U
#define AR_IID_PLAY_DEC         0x6002U
#define AR_IID_PLAY_CNV         0x6003U
#define AR_IID_SPEAKER_TDM      0x6051U
#define AR_IID_MIC_DMA          0x6070U
#define AR_IID_CAP_CNV          0x6022U
#define AR_IID_CAP_ENC          0x6023U
#define AR_IID_CAP_SHMEM        0x6024U

#define PLAY_CHUNK_FRAMES       240U   /* 5 ms @ 48 kHz */
#define PLAY_CHUNK_BYTES        CAIHONG_AUD_5MS_BYTES /* 960 */
#define TDM_CHANNELS            8U
#define TDM_CHUNK_BYTES         (PLAY_CHUNK_FRAMES * TDM_CHANNELS * 4U) /* 7680 */
#define DMA_SLOT_STRIDE         16384U
#define DMA_SLOTS               8U
#define CAP_OFFSET              (DMA_SLOTS * DMA_SLOT_STRIDE) /* 128 KiB */
#define CAP_SLOT_STRIDE         4096U
#define CAP_SLOTS               16U
#define CAP_PERIOD_FRAMES       480U   /* 10 ms @ 48 kHz */
#define CAP_PERIOD_BYTES        CAIHONG_AUD_10MS_BYTES /* 1920 */
#define DMA_TOTAL_BYTES         (CAP_OFFSET + CAP_SLOTS * CAP_SLOT_STRIDE) /* 192 KiB */
#define MAX_IN_FLIGHT           4U     /* 4 x 5 ms = 20 ms silence-primed ADSP pipeline */
#define CAP_MAX_IN_FLIGHT       4U
#define VOL_RAMP_STEP_Q15       160U   /* v1.2.5.0: 每帧步进，满幅 205 帧 ≈ 4.3ms 内完成（单 5ms 块内生效且无阶跃） */
/* v1.2.8.0: 零爆音 512 采样增益斜坡 + 4 模式 Q15/Q30 EQ + 28672(-1.2dBFS) 软限幅 + SwapLR TDM 映射
 * 统一抽取至 CaihongAudioDsp.h，与主机 ASan+UBSan 单测共用同一份纯整数实现。 */
#define MAX_NOTIFY_EV           8U
#define RX_RING_SLOTS           64U

/* SM8650 OPD2404 LPASS / SoundWire TX / CMD_DB / RSC bases */
#define PA_CMD_DB               0x81C60000ULL
#define PA_RSC_DRV2             0x17A20000ULL
#define PA_LPASS_LPI_TLMM       0x06E80000ULL
#define PA_TX_MACRO             0x06AE0000ULL
#define PA_VA_MACRO             0x06D44000ULL
#define PA_SWR_TX               0x06D30000ULL
#define WCD_RESET_PIN           107U
#define SWR_TX_LANE             1U

typedef struct {
    void *ctx;
    int (*read16)(void *ctx, uint8_t bus, uint8_t addr, uint8_t reg, uint16_t *out);
    int (*write16)(void *ctx, uint8_t bus, uint8_t addr, uint8_t reg, uint16_t val);
    void (*sleep_ms)(void *ctx, uint32_t ms);
} AwIo;

extern int caihong_aw_init(const AwIo *io, unsigned idx, uint16_t *id_out);
extern int caihong_aw_power_up(const AwIo *io, unsigned idx, uint16_t *sysst_out);
extern int caihong_aw_power_down(const AwIo *io, unsigned idx);

typedef struct {
    uint32_t opcode, token, result_op, status, handle;
    uint64_t address;
    uint32_t data_bytes, offset;
} ArAnswer;

struct _CAIHONG_AUD_HW {
    volatile uint8_t *gcc17, *gcc23, *gccVote, *tlmm, *smmu, *se[2];
    volatile uint8_t *lpiTlmm, *vaMacro, *txMacro, *swrTx;
    uint8_t          *dmaVa;
    uint64_t          dmaPa;
    uint64_t          dspAddr;
    uint32_t          memHandle;
    uint32_t          ampsFound;
    uint32_t          ampsLocked;
    uint32_t          token;
    BOOLEAN           graphOpen;
    BOOLEAN           streaming;
    uint32_t          underruns;
    uint32_t          chunksSent;
    uint32_t          maxGapUs;
    int64_t           qpcFreq;

    /* Dual-Mic Stereo Array (WCD9395 + SWR TX + AudioReach CODEC_TX3) */
    uint8_t           swrId;
    uint8_t           wcdDev;
    BOOLEAN           micTried;
    BOOLEAN           micReady;
    BOOLEAN           capturing;
    KSPIN_LOCK        capRingLock;
    uint8_t          *capRingVa;
    uint32_t          capRingSize;
    uint32_t          capNotifCount;
    uint64_t          capWritePos;
    uint64_t          capReadPos;
    PKEVENT           capNotifEvs[MAX_NOTIFY_EV];
    uint32_t          capNotifEvCnt;
    volatile LONG     capVolDb[2];
    volatile LONG     capMuted[2];
    volatile uint32_t capGainQ15[2];
    volatile LONG     wantCap;
    volatile LONG     capResetPos;
    KEVENT            capIdleEv;
    uint32_t          capInFlight;
    uint64_t          capSeqId;

    /* GLink IPC callbacks */
    PCALLBACK_OBJECT  ctlCb;
    PCALLBACK_OBJECT  rxCb;
    PVOID             rxReg;

    /* GPR RX queue from QcomPower */
    KSPIN_LOCK        rxLock;
    KEVENT            rxEv;
    ArAnswer          rxQ[RX_RING_SLOTS];
    uint32_t          rxHead, rxTail, rxCount;

    /* WaveRT ring & events */
    KSPIN_LOCK        ringLock;
    uint8_t          *ringVa;
    uint32_t          ringSize;
    uint32_t          notifCount;
    uint32_t          periodBytes;
    uint32_t          nextSubmitOff;
    uint64_t          completedBytes;
    uint64_t          lastReportedPlay;
    int64_t           lastDoneQpc;
    PKEVENT           notifEvs[MAX_NOTIFY_EV];
    uint32_t          notifEvCnt;

    /* Volume & mute (protected by atomic loads/stores) */
    volatile LONG     volDb[2];
    volatile LONG     muted[2];
    volatile uint32_t gainQ15[2];
    uint32_t          curGainQ15[2];   /* 当前已施加增益（仅 AudioPumpThread 读写） */

    /* Pump worker */
    KEVENT            ctrlEv;
    KEVENT            stopEv;
    KEVENT            streamIdleEv;
    PEX_TIMER         pumpTimer;
    PVOID             workerObj;
    volatile LONG     stopping;
    volatile LONG     wantRun;
    volatile LONG     resetPos;
    uint32_t          inFlight;
    uint64_t          seqId;

    /* v1.2.6.0: ADSP 就绪等待/自动重同步与麦克风底噪控制 */
    volatile LONG     needResync;
    uint32_t          adspWaitLogMs;
    uint32_t          lastReadyProbeMs;
    uint32_t          capGateGainQ15;
    BOOLEAN           capGateOpen;
    CaihongDcBlock    capDc;         /* v1.2.9.0: 双麦采集 DC-blocker (~80 Hz HPF, 先于软噪声门) */

    /* v1.2.8.0: 运行时声道交换 (SwapLR) / 均衡预设 (EqPreset) 目标值 + 零爆音纯整数 DSP 状态 */
    volatile uint32_t swapLr;        /* 0: 正常 0° 立体声；1: 180° 倒置横屏 L/R 全 6 路槽位交换 */
    volatile uint32_t eqPreset;      /* 0: Flat 旁路；1: Voice；2: Media/Bass；3: Night */
    CaihongDsp        dsp;           /* 滤波延迟线/斜坡包络/限幅器/目标切换状态（仅泵线程在 ringLock 内访问） */
    uint32_t          lastCfgPollMs;
};

/* ---- Helpers ---- */
static inline uint32_t rd32(const volatile uint8_t *b, uint32_t o) {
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
static void sleep_ms(uint32_t ms) {
    LARGE_INTEGER iv;
    iv.QuadPart = -10000LL * (LONGLONG)ms;
    (void)KeDelayExecutionThread(KernelMode, FALSE, &iv);
}
static uint64_t now_ms(void) {
    LARGE_INTEGER f = {0};
    LARGE_INTEGER t = KeQueryPerformanceCounter(&f);
    if (f.QuadPart <= 0) return 0;
    return ((uint64_t)t.QuadPart / (uint64_t)f.QuadPart) * 1000ULL +
           (((uint64_t)t.QuadPart % (uint64_t)f.QuadPart) * 1000ULL) / (uint64_t)f.QuadPart;
}
static volatile uint8_t *map_io(uint64_t pa, size_t sz) {
    PHYSICAL_ADDRESS p;
    p.QuadPart = (LONGLONG)pa;
    return (volatile uint8_t *)MmMapIoSpace(p, sz, MmNonCached);
}
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void clean_dcache(const void *p, size_t len) {
    uintptr_t a = (uintptr_t)p & ~(uintptr_t)63U;
    uintptr_t e = ((uintptr_t)p + len + 63U) & ~(uintptr_t)63U;
    for (; a < e; a += 64U) {
        __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

/* ---- Write-through file logger ---- */
static void log_raw(const char *s, size_t len) {
    UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK isb; HANDLE h = NULL;
    RtlInitUnicodeString(&u, AUD_LOG_PATH);
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &isb, NULL,
                                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0)) && h) {
        (void)ZwWriteFile(h, NULL, NULL, NULL, &isb, (PVOID)s, (ULONG)len, NULL, NULL);
        ZwClose(h);
    }
}
VOID CaihongAudLog(const char *msg) {
    size_t n = 0; while (msg[n]) n++;
    log_raw(msg, n);
}
static void app_str(char *dst, size_t cap, size_t *p, const char *s) {
    while (*s && *p + 1 < cap) dst[(*p)++] = *s++;
}
static void app_hex(char *dst, size_t cap, size_t *p, uint32_t v) {
    static const char hx[] = "0123456789abcdef";
    char tmp[8]; int k = 0;
    if (!v) tmp[k++] = '0';
    else while (v && k < 8) { tmp[k++] = hx[v & 0xFU]; v >>= 4; }
    while (k-- > 0 && *p + 1 < cap) dst[(*p)++] = tmp[k];
}
VOID CaihongAudLogKv(const char *tag, ULONG a, ULONG b, ULONG c, ULONG d) {
    char buf[192]; size_t p = 0;
    app_str(buf, sizeof(buf), &p, tag);
    app_str(buf, sizeof(buf), &p, " a=0x"); app_hex(buf, sizeof(buf), &p, a);
    app_str(buf, sizeof(buf), &p, " b=0x"); app_hex(buf, sizeof(buf), &p, b);
    app_str(buf, sizeof(buf), &p, " c=0x"); app_hex(buf, sizeof(buf), &p, c);
    app_str(buf, sizeof(buf), &p, " d=0x"); app_hex(buf, sizeof(buf), &p, d);
    app_str(buf, sizeof(buf), &p, "\r\n");
    log_raw(buf, p);
}

/* ---- v1.2.5.0: 音量/静音状态持久化（S0ix/驱动重载后恢复，不依赖 Windows 缓存） ---- */
#define AUD_VOL_PATH L"\\??\\C:\\Users\\Public\\caihong_audio_vol.txt"

static char *hex32_append(char *p, uint32_t v) {
    static const char hx[] = "0123456789abcdef";
    char tmp[8];
    int k = 0;
    if (!v) tmp[k++] = '0';
    while (v && k < 8) { tmp[k++] = hx[v & 0xFU]; v >>= 4; }
    while (k-- > 0) *p++ = tmp[k];
    return p;
}
static BOOLEAN hex32_read(const char **pp, uint32_t *out) {
    const char *s = *pp;
    uint32_t v = 0;
    int n = 0;
    while (*s == ' ') s++;
    while (*s && *s != ' ' && *s != '\r' && *s != '\n') {
        char c = *s++;
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else return FALSE;
        if (++n > 8) return FALSE;
        v = (v << 4) | d;
    }
    if (n == 0) return FALSE;
    *out = v;
    *pp = s;
    return TRUE;
}
static VOID vol_state_save(LONG v0, LONG v1, LONG m0, LONG m1) {
    char buf[64]; char *p = buf;
    p = hex32_append(p, (uint32_t)v0); *p++ = ' ';
    p = hex32_append(p, (uint32_t)v1); *p++ = ' ';
    p = hex32_append(p, (uint32_t)m0); *p++ = ' ';
    p = hex32_append(p, (uint32_t)m1); *p++ = '\n';
    UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK isb; HANDLE h = NULL;
    RtlInitUnicodeString(&u, AUD_VOL_PATH);
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&h, FILE_WRITE_DATA | SYNCHRONIZE, &oa, &isb, NULL,
                                FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0)) && h) {
        (void)ZwWriteFile(h, NULL, NULL, NULL, &isb, buf, (ULONG)(p - buf), NULL, NULL);
        ZwClose(h);
    }
}
static BOOLEAN vol_state_load(LONG *v0, LONG *v1, LONG *m0, LONG *m1) {
    char buf[96];
    UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK isb; HANDLE h = NULL;
    RtlInitUnicodeString(&u, AUD_VOL_PATH);
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, FILE_READ_DATA | SYNCHRONIZE, &oa, &isb, NULL,
                                 FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0)) || !h) return FALSE;
    NTSTATUS st = ZwReadFile(h, NULL, NULL, NULL, &isb, buf, sizeof(buf) - 1, NULL, NULL);
    ZwClose(h);
    if (!NT_SUCCESS(st) || isb.Information == 0 || isb.Information >= sizeof(buf)) return FALSE;
    buf[isb.Information] = 0;
    const char *p = buf;
    uint32_t a, b, c, d;
    if (!hex32_read(&p, &a) || !hex32_read(&p, &b) || !hex32_read(&p, &c) || !hex32_read(&p, &d)) return FALSE;
    LONG l0 = (LONG)a, l1 = (LONG)b;
    if (l0 < CAIHONG_VOL_MIN_DB_FIXED || l0 > CAIHONG_VOL_MAX_DB_FIXED) return FALSE;
    if (l1 < CAIHONG_VOL_MIN_DB_FIXED || l1 > CAIHONG_VOL_MAX_DB_FIXED) return FALSE;
    if (c > 1U || d > 1U) return FALSE;
    *v0 = l0; *v1 = l1; *m0 = (LONG)c; *m1 = (LONG)d;
    return TRUE;
}

/* ---- v1.2.7.0: 运行时 DSP 配置（HKLM\...\Services\CaihongAudio\Parameters\SwapLR / EqPreset） ---- */
#define AUD_PARAM_PATH L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\CaihongAudio\\Parameters"

static BOOLEAN reg_query_dword(HANDLE key, PCWSTR valueName, uint32_t *out) {
    UNICODE_STRING vn;
    struct {
        KEY_VALUE_PARTIAL_INFORMATION info;
        UCHAR extra[8];
    } buf;
    ULONG retLen = 0;
    RtlInitUnicodeString(&vn, valueName);
    RtlZeroMemory(&buf, sizeof(buf));
    if (!NT_SUCCESS(ZwQueryValueKey(key, &vn, KeyValuePartialInformation, &buf, sizeof(buf), &retLen)))
        return FALSE;
    if (buf.info.Type != REG_DWORD || buf.info.DataLength != sizeof(uint32_t)) return FALSE;
    const uint8_t *p = (const uint8_t *)buf.info.Data;
    *out = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return TRUE;
}

/* 只在 PASSIVE_LEVEL 的泵线程中调用；值缺失按默认 0 处理，键打不开则保持当前值 */
static VOID poll_runtime_settings(CAIHONG_AUD_HW *hw) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    UNICODE_STRING keyPath;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    RtlInitUnicodeString(&keyPath, AUD_PARAM_PATH);
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa)) || !key) return;

    uint32_t newSwap = 0U, newEq = 0U, v = 0U;
    if (reg_query_dword(key, L"SwapLR", &v)) newSwap = (v != 0U) ? 1U : 0U;
    v = 0U;
    if (reg_query_dword(key, L"EqPreset", &v)) newEq = (v <= 3U) ? v : 0U;
    ZwClose(key);

    uint32_t oldSwap = __atomic_load_n(&hw->swapLr, __ATOMIC_ACQUIRE);
    uint32_t oldEq   = __atomic_load_n(&hw->eqPreset, __ATOMIC_ACQUIRE);
    if (newSwap != oldSwap || newEq != oldEq) {
        __atomic_store_n(&hw->swapLr, newSwap, __ATOMIC_RELEASE);
        __atomic_store_n(&hw->eqPreset, newEq, __ATOMIC_RELEASE);
        /* v1.2.8.0: 不在此处直接清零滤波状态，避免播放中途触发器跳变产生爆音；
         * submit_one_period 逐块调用 caihong_dsp_set_targets 在包络谷底无爆音切换并清零。 */
        CaihongAudLogKv("[DSP] SwapLR/EqPreset", newSwap, newEq, oldSwap, oldEq);
    }
}

/* ---- dB to Q15 gain table (0 dB .. -60 dB in 0.5 dB steps, matching Windows SteppingDelta) ---- */
static const uint16_t kDbGainHalfQ15[121] = {
    32767, 30934, 29204, 27570, 26028, 24572, 23197, 21900, 20675, 19518,
    18426, 17395, 16422, 15504, 14636, 13818, 13045, 12315, 11626, 10976,
    10362,  9782,  9235,  8718,  8231,  7770,  7336,  6925,  6538,  6172,
     5827,  5501,  5193,  4903,  4628,  4370,  4125,  3894,  3677,  3471,
     3277,  3093,  2920,  2757,  2603,  2457,  2320,  2190,  2067,  1952,
     1843,  1740,  1642,  1550,  1464,  1382,  1304,  1232,  1163,  1098,
     1036,   978,   923,   872,   823,   777,   734,   693,   654,   617,
      583,   550,   519,   490,   463,   437,   413,   389,   368,   347,
      328,   309,   292,   276,   260,   246,   232,   219,   207,   195,
      184,   174,   164,   155,   146,   138,   130,   123,   116,   110,
      104,    98,    92,    87,    82,    78,    73,    69,    65,    62,
       58,    55,    52,    49,    46,    44,    41,    39,    37,    35,
        0
};
static uint32_t db_fixed_to_q15(LONG dbFixed) {
    if (dbFixed >= 0) return 32767U;
    /* dbFixed is Q16.16 dB; 0.5 dB index = round(-dbFixed / 32768) */
    LONG halfDb = (-dbFixed + 16384) >> 15;
    if (halfDb <= 0) return 32767U;
    if (halfDb >= 120) return 0U;   /* 0% / -60 dB: exact digital silence */
    return kDbGainHalfQ15[halfDb];
}

/* ---- GENI I2C Hub 400 kHz ---- */
static void geni_abort(volatile uint8_t *se) {
    wr32(se, 0x604U, 4U);
    for (int i = 0; i < 200; i++) {
        uint32_t st = rd32(se, 0x610U);
        if (st & (1U << 4)) { wr32(se, 0x618U, st); return; }
        KeStallExecutionProcessor(10);
    }
    wr32(se, 0x604U, 2U);
    for (int i = 0; i < 200; i++) {
        uint32_t st = rd32(se, 0x610U);
        if (st & (1U << 5)) { wr32(se, 0x618U, st); return; }
        KeStallExecutionProcessor(10);
    }
}
static int geni_i2c_tx(volatile uint8_t *se, uint8_t addr7, const uint8_t *buf, uint32_t len, uint32_t flags) {
    wr32(se, 0x618U, 0xFFFFFFFFU);
    wr32(se, 0x26CU, len);
    wr32(se, 0x600U, (1U << 27) | ((uint32_t)(addr7 & 0x7FU) << 9) | flags);
    uint32_t w = 0;
    for (uint32_t b = 0; b < len && b < 4U; b++) w |= ((uint32_t)buf[b]) << (8U * b);
    wr32(se, 0x700U, w);
    for (int t = 0; t < 2000; t++) {
        uint32_t st = rd32(se, 0x610U);
        if (st & ((1U << 1) | (1U << 2) | (1U << 3) | (0x3FU << 9))) {
            wr32(se, 0x618U, st);
            geni_abort(se);
            return -1;
        }
        if (st & 1U) { wr32(se, 0x618U, st); return 0; }
        KeStallExecutionProcessor(10);
    }
    geni_abort(se);
    return -2;
}
static int geni_i2c_rx(volatile uint8_t *se, uint8_t addr7, uint8_t *buf, uint32_t len) {
    wr32(se, 0x618U, 0xFFFFFFFFU);
    wr32(se, 0x270U, len);
    wr32(se, 0x600U, (2U << 27) | ((uint32_t)(addr7 & 0x7FU) << 9));
    uint32_t got = 0;
    for (int t = 0; t < 2000; t++) {
        uint32_t rw = rd32(se, 0x804U) & 0x01FFFFFFU;
        while (rw > 0 && got < len) {
            uint32_t w = rd32(se, 0x780U);
            for (uint32_t b = 0; b < 4U && got < len; b++) buf[got++] = (uint8_t)((w >> (8U * b)) & 0xFFU);
            rw--;
        }
        uint32_t st = rd32(se, 0x610U);
        if (st & ((1U << 1) | (1U << 2) | (1U << 3) | (0x3FU << 9))) {
            wr32(se, 0x618U, st);
            geni_abort(se);
            return -1;
        }
        if ((st & 1U) && got >= len) { wr32(se, 0x618U, st); return 0; }
        KeStallExecutionProcessor(10);
    }
    geni_abort(se);
    return -2;
}

static int aw_rd16(void *ctx, uint8_t bus, uint8_t addr, uint8_t reg, uint16_t *out) {
    CAIHONG_AUD_HW *hw = (CAIHONG_AUD_HW *)ctx;
    if (bus >= 2 || !hw->se[bus]) return -1;
    uint8_t rx[2] = {0, 0};
    if (geni_i2c_tx(hw->se[bus], addr, &reg, 1U, (1U << 2) /* STOP_STRETCH */) != 0) return -2;
    if (geni_i2c_rx(hw->se[bus], addr, rx, 2U) != 0) return -3;
    *out = (uint16_t)(((uint16_t)rx[0] << 8) | rx[1]);
    return 0;
}
static int aw_wr16(void *ctx, uint8_t bus, uint8_t addr, uint8_t reg, uint16_t val) {
    CAIHONG_AUD_HW *hw = (CAIHONG_AUD_HW *)ctx;
    if (bus >= 2 || !hw->se[bus]) return -1;
    uint8_t tx[3] = { reg, (uint8_t)(val >> 8), (uint8_t)(val & 0xFFU) };
    return geni_i2c_tx(hw->se[bus], addr, tx, 3U, 0U);
}
static void aw_sleep(void *ctx, uint32_t ms) { (void)ctx; sleep_ms(ms); }

/* ---- Apps SMMU bypass for audio streams 0x1001, 0x1081, 0x1061 ---- */
static BOOLEAN setup_smmu(CAIHONG_AUD_HW *hw) {
    volatile uint8_t *base = hw->smmu;
    uint32_t idr0 = rd32(base, 0x20U), idr1 = rd32(base, 0x24U), idr2 = rd32(base, 0x28U);
    uint32_t count = (idr0 & 255U) > 128U ? 128U : (idr0 & 255U);
    uint32_t banks = idr1 & 255U;
    uint32_t pages = 1U << (((idr1 >> 28) & 7U) + 1U);
    if (!(idr0 & (1U << 30)) || !(idr2 & (1U << 12)) || (idr1 >> 31) ||
        !count || banks < 2U || banks > 128U || (pages + banks) * 4096U > SZ_SMMU) {
        CaihongAudLogKv("[SMMU] bad IDR", idr0, idr1, idr2, 0);
        return FALSE;
    }

    BOOLEAN usedBank[128];
    for (uint32_t i = 0; i < 128U; i++) usedBank[i] = FALSE;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t smr = rd32(base, 0x800U + 4U * i);
        if (!(smr & 0x80000000U)) continue;
        uint32_t s2cr = rd32(base, 0xC00U + 4U * i);
        if (((s2cr >> 16) & 3U) == 0U && (s2cr & 255U) < banks) usedBank[s2cr & 255U] = TRUE;
    }

    /* Check if stream 0x1001 is already mapped to a bypass bank (e.g. driver reload) */
    uint32_t bank = banks;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t smr = rd32(base, 0x800U + 4U * i);
        if (smr == (0x80000000U | 0x1001U)) {
            uint32_t s2cr = rd32(base, 0xC00U + 4U * i);
            uint32_t b = s2cr & 255U;
            if (((s2cr >> 16) & 3U) == 0U && b < banks &&
                rd32(base, 0x1000U + 4U * b) == 0x10000U) {
                bank = b;
                break;
            }
        }
    }

    if (bank >= banks) {
        for (int b = (int)banks - 2; b >= 1; b--) {
            if (usedBank[b]) continue;
            uint32_t cb = (pages + (uint32_t)b) * 4096U;
            if (!(rd32(base, cb) & 1U) &&
                rd32(base, 0x1000U + 4U * (uint32_t)b) == 0U &&
                rd32(base, 0x1800U + 4U * (uint32_t)b) == 0U) {
                bank = (uint32_t)b;
                break;
            }
        }
    }
    if (bank >= banks) { CaihongAudLog("[SMMU] no free context bank\r\n"); return FALSE; }

    uint32_t cb = (pages + bank) * 4096U;
    wr32(base, cb, 0U);
    wr32(base, 0x1800U + 4U * bank, 1U);
    wr32(base, 0x1000U + 4U * bank, 0x10000U);

    static const uint16_t kSids[3] = { 0x1001U, 0x1081U, 0x1061U };
    uint32_t mask = 0U;
    for (uint32_t s = 0; s < 3U; s++) {
        uint16_t sid = kSids[s];
        uint32_t freeSlot = count;
        BOOLEAN reused = FALSE, conflict = FALSE;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t smr = rd32(base, 0x800U + 4U * i);
            if (!(smr & 0x80000000U)) { if (freeSlot == count) freeSlot = i; continue; }
            uint32_t smrMask = (smr >> 16) & 0x7FFFU;
            if (((smr ^ sid) & 0x7FFFU & ~smrMask) == 0U) {
                uint32_t s2cr = rd32(base, 0xC00U + 4U * i);
                if (!smrMask && ((s2cr >> 16) & 3U) == 0U && (s2cr & 255U) == bank) reused = TRUE;
                else conflict = TRUE;
                break;
            }
        }
        if (conflict || (!reused && freeSlot >= count)) continue;
        if (!reused) {
            wr32(base, 0xC00U + 4U * freeSlot, bank);
            wr32(base, 0x800U + 4U * freeSlot, 0x80000000U | sid);
        }
        mask |= (1U << s);
    }
    CaihongAudLogKv("[SMMU] bypass OK", bank, mask, count, banks);
    return (mask & 1U) != 0U;
}

/* ---- AudioReach Secondary TDM GPR Builder ---- */
typedef struct { uint8_t *p; uint32_t n, cap; int bad; } GprW;
static void p8(GprW *w, uint32_t v)  { if (w->n + 1 > w->cap) { w->bad = 1; return; } w->p[w->n++] = (uint8_t)v; }
static void p16(GprW *w, uint32_t v) { p8(w, v); p8(w, v >> 8); }
static void p32(GprW *w, uint32_t v) { p16(w, v); p16(w, v >> 16); }
static void s32(GprW *w, uint32_t at, uint32_t v) {
    if (at + 4 <= w->n) { w->p[at]=(uint8_t)v; w->p[at+1]=(uint8_t)(v>>8); w->p[at+2]=(uint8_t)(v>>16); w->p[at+3]=(uint8_t)(v>>24); }
}
static void pad_to(GprW *w, uint32_t end) { while (!w->bad && w->n < end) p8(w, 0); }
static void gpr_begin(GprW *w, uint8_t *out, uint32_t dst, uint32_t tok, uint32_t op) {
    w->p = out; w->n = 0; w->cap = GPR_MAX_PKT; w->bad = 0;
    p32(w, 0); p32(w, GPR_DOMAIN_ADSP | (GPR_DOMAIN_APPS << 8));
    p32(w, GPR_PORT); p32(w, dst); p32(w, tok); p32(w, op);
}
static uint32_t gpr_end(GprW *w) {
    if (w->bad) return 0;
    s32(w, 0, (6U << 4) | (w->n << 8));
    return w->n;
}
static uint32_t cmd_s(GprW *w) { uint32_t a = w->n; p32(w,0); p32(w,0); p32(w,0); p32(w,0); return a; }
static void cmd_e(GprW *w, uint32_t a) { s32(w, a + 12U, w->n - a - 16U); }
static uint32_t par_s(GprW *w, uint32_t iid, uint32_t id) { uint32_t a = w->n; p32(w,iid); p32(w,id); p32(w,0); p32(w,0); return a; }
static void par_e(GprW *w, uint32_t a) { pad_to(w, a + ((w->n - a + 7U) & ~7U)); s32(w, a + 8U, w->n - a - 16U); }

static void put_pcm_out(GprW *w, uint32_t iid, uint32_t interleave) {
    uint32_t a = par_s(w, iid, 0x08001008U);
    p32(w, 1); p32(w, 0x09001000U); p32(w, (16U + TDM_CHANNELS + 3U) & ~3U);
    p16(w, 32); p16(w, 1); p16(w, 32); p16(w, 31); p16(w, 1); p16(w, interleave); p16(w, 0); p16(w, TDM_CHANNELS);
    for (uint32_t i = 0; i < TDM_CHANNELS; i++) p8(w, i + 1U);
    par_e(w, a);
}

static uint32_t build_open_spk_dev(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_GRAPH_OPEN);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_APM_IID, 0x08001001U);
    p32(&w,1); p32(&w,AR_SG_SPEAKER); p32(&w,3);
    p32(&w,0x0800100EU); p32(&w,4); p32(&w,2);
    p32(&w,0x0800100FU); p32(&w,4); p32(&w,1);
    p32(&w,0x08001010U); p32(&w,4); p32(&w,1);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001000U);
    p32(&w,1); p32(&w,AR_SG_SPEAKER); p32(&w,4);
    p32(&w,0x08001011U); p32(&w,8); p32(&w,1); p32(&w,0x0B001001U);
    p32(&w,0x08001012U); p32(&w,4); p32(&w,1);
    p32(&w,0x08001013U); p32(&w,4); p32(&w,8192);
    p32(&w,0x08001014U); p32(&w,4); p32(&w,2);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001002U);
    p32(&w,1); p32(&w,AR_SG_SPEAKER); p32(&w,AR_SG_SPEAKER); p32(&w,1);
    p32(&w,0x0700100EU); p32(&w,AR_IID_SPEAKER_TDM);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001003U);
    p32(&w,1); p32(&w,AR_IID_SPEAKER_TDM); p32(&w,1); p32(&w,0x08001015U); p32(&w,8); p32(&w,1); p32(&w,0);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001004U); p32(&w,0); par_e(&w, a);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_cfg_spk_dev(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_SET_CFG);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_IID_SPEAKER_TDM, 0x0800101BU);
    p32(&w,0); p32(&w,1); p16(&w,1); p16(&w,1); p32(&w,0xFFU); p16(&w,TDM_CHANNELS); p16(&w,32);
    p16(&w,0); p16(&w,0); p16(&w,0); p16(&w,0);
    par_e(&w, a);
    a = par_s(&w, AR_IID_SPEAKER_TDM, 0x08001017U);
    p32(&w,CAIHONG_AUD_RATE); p16(&w,32); p16(&w,TDM_CHANNELS); p32(&w,1);
    par_e(&w, a);
    a = par_s(&w, AR_IID_SPEAKER_TDM, 0x08001018U); p32(&w,1); par_e(&w, a);
    a = par_s(&w, AR_IID_SPEAKER_TDM, 0x0800106AU); p32(&w,2); par_e(&w, a);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_open_play_stream(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_GRAPH_OPEN);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_APM_IID, 0x08001001U);
    p32(&w,1); p32(&w,AR_SG_PLAY); p32(&w,3);
    p32(&w,0x0800100EU); p32(&w,4); p32(&w,2);
    p32(&w,0x0800100FU); p32(&w,4); p32(&w,2);
    p32(&w,0x08001010U); p32(&w,4); p32(&w,1);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001000U);
    p32(&w,1); p32(&w,AR_SG_PLAY); p32(&w,4);
    p32(&w,0x08001011U); p32(&w,8); p32(&w,1); p32(&w,0x0B001001U);
    p32(&w,0x08001012U); p32(&w,4); p32(&w,1);
    p32(&w,0x08001013U); p32(&w,4); p32(&w,8192);
    p32(&w,0x08001014U); p32(&w,4); p32(&w,2);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001002U);
    p32(&w,1); p32(&w,AR_SG_PLAY); p32(&w,AR_SG_PLAY); p32(&w,3);
    p32(&w,0x07001000U); p32(&w,AR_IID_PLAY_SHMEM);
    p32(&w,0x07001005U); p32(&w,AR_IID_PLAY_DEC);
    p32(&w,0x07001003U); p32(&w,AR_IID_PLAY_CNV);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001003U);
    p32(&w,3);
    p32(&w,AR_IID_PLAY_SHMEM); p32(&w,1); p32(&w,0x08001015U); p32(&w,8); p32(&w,0); p32(&w,1);
    p32(&w,AR_IID_PLAY_DEC);   p32(&w,1); p32(&w,0x08001015U); p32(&w,8); p32(&w,1); p32(&w,1);
    p32(&w,AR_IID_PLAY_CNV);   p32(&w,1); p32(&w,0x08001015U); p32(&w,8); p32(&w,1); p32(&w,1);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001004U);
    p32(&w,3);
    p32(&w,AR_IID_PLAY_SHMEM); p32(&w,1); p32(&w,AR_IID_PLAY_DEC);   p32(&w,2);
    p32(&w,AR_IID_PLAY_DEC);   p32(&w,1); p32(&w,AR_IID_PLAY_CNV);   p32(&w,2);
    p32(&w,AR_IID_PLAY_CNV);   p32(&w,1); p32(&w,AR_IID_SPEAKER_TDM); p32(&w,2);
    par_e(&w, a);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_cfg_play_stream(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_SET_CFG);
    uint32_t c = cmd_s(&w);
    put_pcm_out(&w, AR_IID_PLAY_DEC, 1U);
    put_pcm_out(&w, AR_IID_PLAY_CNV, 3U);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_cfg_play_shmem(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_IID_PLAY_SHMEM, tok, AR_OP_SET_CFG);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_IID_PLAY_SHMEM, 0x0800100CU);
    uint32_t body = (12U + 16U + TDM_CHANNELS + 7U) & ~7U;
    p32(&w,1); p32(&w,0x09001000U); p32(&w,body + 16U - 12U);
    p32(&w,CAIHONG_AUD_RATE); p16(&w,32); p16(&w,1); p16(&w,32); p16(&w,31); p16(&w,1); p16(&w,TDM_CHANNELS);
    for (uint32_t i = 0; i < TDM_CHANNELS; i++) p8(&w, i + 1U);
    par_e(&w, a);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_mem_map(uint8_t *out, uint32_t tok, uint64_t addr, uint32_t bytes) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_MEM_MAP);
    p16(&w,3); p16(&w,1); p32(&w,0);
    p32(&w,(uint32_t)addr); p32(&w,(uint32_t)(addr >> 32));
    p32(&w,(bytes + 4095U) & ~4095U);
    pad_to(&w, w.n + 16U);
    return gpr_end(&w);
}

static uint32_t build_mem_unmap(uint8_t *out, uint32_t tok, uint32_t handle) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_MEM_UNMAP);
    p32(&w, handle);
    pad_to(&w, w.n + 16U);
    return gpr_end(&w);
}

static uint32_t build_graph_cmd(uint8_t *out, uint32_t tok, uint32_t op, uint32_t sg) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, op);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_APM_IID, 0x08001005U);
    p32(&w,1); p32(&w,sg);
    par_e(&w, a);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_write(uint8_t *out, uint32_t tok, uint64_t addr, uint32_t handle, uint32_t bytes) {
    GprW w; gpr_begin(&w, out, AR_IID_PLAY_SHMEM, tok, AR_OP_WRITE);
    p32(&w,(uint32_t)addr); p32(&w,(uint32_t)(addr >> 32));
    p32(&w,handle); p32(&w,bytes);
    for (int i = 0; i < 7; i++) p32(&w, 0);
    return gpr_end(&w);
}

static uint32_t build_read(uint8_t *out, uint32_t tok, uint64_t addr, uint32_t handle, uint32_t bytes) {
    GprW w; gpr_begin(&w, out, AR_IID_CAP_SHMEM, tok, AR_OP_READ);
    p32(&w,(uint32_t)addr); p32(&w,(uint32_t)(addr >> 32));
    p32(&w,handle); p32(&w,bytes);
    for (int i = 0; i < 4; i++) p32(&w, 0);
    return gpr_end(&w);
}

static uint32_t build_prm_vote(uint8_t *out, uint32_t tok, uint32_t block) {
    GprW w; gpr_begin(&w, out, AR_PRM_IID, tok, AR_OP_PRM_REQUEST);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_PRM_IID, 0x08001032U);
    p32(&w, block);
    s32(&w, a + 8U, w.n - a - 16U);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_prm_clk(uint8_t *out, uint32_t tok, uint32_t clkId, uint32_t hz, uint32_t attr) {
    GprW w; gpr_begin(&w, out, AR_PRM_IID, tok, AR_OP_PRM_REQUEST);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_PRM_IID, 0x0800102CU);
    p32(&w, 1U); p32(&w, clkId); p32(&w, hz); p32(&w, attr); p32(&w, 0U);
    s32(&w, a + 8U, w.n - a - 16U);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_open_mic_dev(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_GRAPH_OPEN);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_APM_IID, 0x08001001U);
    p32(&w,1); p32(&w,AR_SG_MIC); p32(&w,3);
    p32(&w,0x0800100EU); p32(&w,4); p32(&w,2);
    p32(&w,0x0800100FU); p32(&w,4); p32(&w,1); /* DIR_TX */
    p32(&w,0x08001010U); p32(&w,4); p32(&w,2); /* SCENARIO_RECORD */
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001000U);
    p32(&w,1); p32(&w,AR_SG_MIC); p32(&w,4);
    p32(&w,0x08001011U); p32(&w,8); p32(&w,1); p32(&w,0x0B001001U);
    p32(&w,0x08001012U); p32(&w,4); p32(&w,4); /* POS_GLOBAL_DEV */
    p32(&w,0x08001013U); p32(&w,4); p32(&w,8192);
    p32(&w,0x08001014U); p32(&w,4); p32(&w,2);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001002U);
    p32(&w,1); p32(&w,AR_SG_MIC); p32(&w,AR_SG_MIC); p32(&w,1);
    p32(&w,0x07001024U); p32(&w,AR_IID_MIC_DMA); /* CODEC_DMA_SOURCE */
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001003U);
    p32(&w,1); p32(&w,AR_IID_MIC_DMA); p32(&w,1); p32(&w,0x08001015U); p32(&w,8); p32(&w,0); p32(&w,1);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001004U); p32(&w,0); par_e(&w, a);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_cfg_mic_dev(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_SET_CFG);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_IID_MIC_DMA, 0x08001017U);
    p32(&w,CAIHONG_AUD_RATE); p16(&w,16); p16(&w,2); p32(&w,1);
    par_e(&w, a);
    a = par_s(&w, AR_IID_MIC_DMA, 0x08001018U); p32(&w,1); par_e(&w, a);
    a = par_s(&w, AR_IID_MIC_DMA, 0x08001063U); /* CODEC_DMA_INTF: LPAIF_RXTX=1, CODEC_TX3=4, ch_mask=3 */
    p32(&w,1); p32(&w,4); p32(&w,3);
    par_e(&w, a);
    a = par_s(&w, AR_IID_MIC_DMA, 0x08001176U); p32(&w,0); par_e(&w, a);
    cmd_e(&w, c); return gpr_end(&w);
}

static uint32_t build_open_cap_stream(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_GRAPH_OPEN);
    uint32_t c = cmd_s(&w);
    uint32_t a = par_s(&w, AR_APM_IID, 0x08001001U);
    p32(&w,1); p32(&w,AR_SG_CAPTURE); p32(&w,3);
    p32(&w,0x0800100EU); p32(&w,4); p32(&w,2);
    p32(&w,0x0800100FU); p32(&w,4); p32(&w,1);
    p32(&w,0x08001010U); p32(&w,4); p32(&w,2);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001000U);
    p32(&w,1); p32(&w,AR_SG_CAPTURE); p32(&w,4);
    p32(&w,0x08001011U); p32(&w,8); p32(&w,1); p32(&w,0x0B001001U);
    p32(&w,0x08001012U); p32(&w,4); p32(&w,4);
    p32(&w,0x08001013U); p32(&w,4); p32(&w,8192);
    p32(&w,0x08001014U); p32(&w,4); p32(&w,2);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001002U);
    p32(&w,1); p32(&w,AR_SG_CAPTURE); p32(&w,AR_SG_CAPTURE); p32(&w,3);
    p32(&w,0x07001003U); p32(&w,AR_IID_CAP_CNV);
    p32(&w,0x07001004U); p32(&w,AR_IID_CAP_ENC);
    p32(&w,0x07001001U); p32(&w,AR_IID_CAP_SHMEM);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001003U);
    p32(&w,3);
    p32(&w,AR_IID_CAP_CNV);   p32(&w,1); p32(&w,0x08001015U); p32(&w,8); p32(&w,1); p32(&w,1);
    p32(&w,AR_IID_CAP_ENC);   p32(&w,1); p32(&w,0x08001015U); p32(&w,8); p32(&w,1); p32(&w,1);
    p32(&w,AR_IID_CAP_SHMEM); p32(&w,1); p32(&w,0x08001015U); p32(&w,8); p32(&w,1); p32(&w,0);
    par_e(&w, a);
    a = par_s(&w, AR_APM_IID, 0x08001004U);
    p32(&w,3);
    p32(&w,AR_IID_MIC_DMA); p32(&w,1); p32(&w,AR_IID_CAP_CNV);   p32(&w,2);
    p32(&w,AR_IID_CAP_CNV); p32(&w,1); p32(&w,AR_IID_CAP_ENC);   p32(&w,2);
    p32(&w,AR_IID_CAP_ENC); p32(&w,1); p32(&w,AR_IID_CAP_SHMEM); p32(&w,2);
    par_e(&w, a);
    cmd_e(&w, c); return gpr_end(&w);
}

static void put_pcm_out_cap(GprW *w, uint32_t iid) {
    uint32_t a = par_s(w, iid, 0x08001008U);
    p32(w,1); p32(w,0x09001000U); p32(w,(16U + 2U + 3U) & ~3U);
    p16(w,16); p16(w,1); p16(w,16); p16(w,15); p16(w,1); p16(w,1); p16(w,0); p16(w,2);
    p8(w,1); p8(w,2);
    par_e(w, a);
}

static uint32_t build_cfg_cap_stream(uint8_t *out, uint32_t tok) {
    GprW w; gpr_begin(&w, out, AR_APM_IID, tok, AR_OP_SET_CFG);
    uint32_t c = cmd_s(&w);
    put_pcm_out_cap(&w, AR_IID_CAP_CNV);
    put_pcm_out_cap(&w, AR_IID_CAP_ENC);
    cmd_e(&w, c); return gpr_end(&w);
}

/* ---- GLink IPC helpers ---- */
static BOOLEAN adsp_query_ready(CAIHONG_AUD_HW *hw, uint32_t *chUp, uint32_t *spf) {
    if (!hw->ctlCb) return FALSE;
    CAIHONG_ADSP_AUDIO_REQ req;
    RtlZeroMemory(&req, sizeof(req));
    req.Magic = CAIHONG_AUD_IPC_MAGIC;
    req.Cmd = CAIHONG_AUD_CMD_QUERY;
    req.Status = -1;
    ExNotifyCallback(hw->ctlCb, &req, NULL);
    if (chUp) *chUp = req.ChUp;
    if (spf)  *spf  = req.SpfState;
    return (req.Status == 0 && req.Ready != 0U) ? TRUE : FALSE;
}

/* v1.2.6.0: 平滑等待 ADSP AudioReach 桥就绪。热更新或 S0ix 唤醒后 QcomPower 正在重新拉起
 * ADSP/SPF，此时每 15ms 轻量轮询一次，绝不抢发 GPR 造成 2500ms 超时与爆音。 */
static BOOLEAN adsp_wait_ready(CAIHONG_AUD_HW *hw, uint32_t timeoutMs) {
    uint32_t chUp = 0, spf = 0;
    if (adsp_query_ready(hw, &chUp, &spf)) return TRUE;
    uint64_t start = now_ms();
    uint64_t end = start + (uint64_t)timeoutMs;
    while (!__atomic_load_n(&hw->stopping, __ATOMIC_ACQUIRE) && now_ms() < end) {
        sleep_ms(15);
        if (adsp_query_ready(hw, &chUp, &spf)) {
            CaihongAudLogKv("[AR] ADSP ready", chUp, spf, (uint32_t)(now_ms() - start), 0);
            return TRUE;
        }
    }
    uint32_t now = (uint32_t)now_ms();
    if (!hw->adspWaitLogMs || (uint32_t)(now - hw->adspWaitLogMs) >= 2000U) {
        hw->adspWaitLogMs = now;
        CaihongAudLogKv("[AR] ADSP wait", chUp, spf, timeoutMs, 0);
    }
    return FALSE;
}

static void adsp_set_active(CAIHONG_AUD_HW *hw, BOOLEAN active) {
    if (!hw->ctlCb) return;
    CAIHONG_ADSP_AUDIO_REQ req;
    RtlZeroMemory(&req, sizeof(req));
    req.Magic = CAIHONG_AUD_IPC_MAGIC;
    req.Cmd = CAIHONG_AUD_CMD_SET_ACTIVE;
    req.Active = active ? 1U : 0U;
    ExNotifyCallback(hw->ctlCb, &req, NULL);
}

static BOOLEAN adsp_send(CAIHONG_AUD_HW *hw, const uint8_t *pkt, uint32_t len) {
    if (!hw->ctlCb || !pkt || len < 24U) return FALSE;
    CAIHONG_ADSP_AUDIO_REQ req;
    RtlZeroMemory(&req, sizeof(req));
    req.Magic = CAIHONG_AUD_IPC_MAGIC;
    req.Cmd = CAIHONG_AUD_CMD_SEND;
    req.Data = pkt;
    req.Length = len;
    req.Status = -1;
    ExNotifyCallback(hw->ctlCb, &req, NULL);
    return (req.Status == 0) ? TRUE : FALSE;
}

static VOID adsp_rx_callback(PVOID ctx, PVOID arg1, PVOID arg2) {
    CAIHONG_AUD_HW *hw = (CAIHONG_AUD_HW *)ctx;
    const uint8_t *data = (const uint8_t *)arg1;
    uint32_t len = (uint32_t)(ULONG_PTR)arg2;
    if (!hw || !data || len < 24U) return;
    uint32_t hdrWords = (le32(data) >> 4) & 0xFU;
    uint32_t payOff = hdrWords * 4U;
    if (payOff < 24U || payOff > len) return;
    uint32_t payLen = len - payOff;
    const uint8_t *pay = data + payOff;

    ArAnswer a;
    RtlZeroMemory(&a, sizeof(a));
    a.token  = le32(data + 16U);
    a.opcode = le32(data + 20U);
    if (a.opcode == AR_OP_BASIC_RESULT && payLen >= 8U) {
        a.result_op = le32(pay);
        a.status    = le32(pay + 4U);
    } else if (a.opcode == AR_OP_PRM_REQUEST_DONE && payLen >= 4U) {
        a.status    = le32(pay + (payLen >= 8U ? 4U : 0U));
    } else if (a.opcode == AR_OP_MEM_MAP_DONE && payLen >= 4U) {
        a.handle = le32(pay);
    } else if (a.opcode == AR_OP_WRITE_DONE && payLen >= 16U) {
        a.handle = le32(pay + 8U);
        a.status = le32(pay + 12U);
    } else if (a.opcode == AR_OP_READ_DONE && payLen >= 20U) {
        a.status     = le32(pay);
        a.address    = (uint64_t)le32(pay + 4U) | ((uint64_t)le32(pay + 8U) << 32);
        a.handle     = le32(pay + 12U);
        a.data_bytes = le32(pay + 16U);
        a.offset     = (payLen >= 24U) ? le32(pay + 20U) : 0U;
    } else {
        return;
    }

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->rxLock);
    if (hw->rxCount < RX_RING_SLOTS) {
        hw->rxQ[hw->rxTail] = a;
        hw->rxTail = (hw->rxTail + 1U) % RX_RING_SLOTS;
        hw->rxCount++;
    }
    KeReleaseSpinLock(&hw->rxLock, irql);
    KeSetEvent(&hw->rxEv, IO_NO_INCREMENT, FALSE);
}

static BOOLEAN pop_rx(CAIHONG_AUD_HW *hw, ArAnswer *out) {
    BOOLEAN have = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->rxLock);
    if (hw->rxCount > 0U) {
        *out = hw->rxQ[hw->rxHead];
        hw->rxHead = (hw->rxHead + 1U) % RX_RING_SLOTS;
        hw->rxCount--;
        have = TRUE;
    }
    KeReleaseSpinLock(&hw->rxLock, irql);
    return have;
}

static BOOLEAN run_ar_cmd(CAIHONG_AUD_HW *hw, const uint8_t *pkt, uint32_t len, uint32_t expectedOp) {
    /* v1.2.6.0: 发送前等待桥就绪；超时后区分桥重置/恢复中与单包丢失，平滑重试一次 */
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!adsp_query_ready(hw, NULL, NULL) && !adsp_wait_ready(hw, 2500U)) {
            CaihongAudLogKv("[AR] cmd pending (ADSP not ready)", expectedOp, (uint32_t)attempt, 0, 0);
            __atomic_store_n(&hw->needResync, 1, __ATOMIC_RELEASE);
            return FALSE;
        }
        if (!__atomic_load_n(&hw->stopping, __ATOMIC_ACQUIRE) && adsp_send(hw, pkt, len)) {
            uint64_t end = now_ms() + 2500ULL;
            while (now_ms() < end && !__atomic_load_n(&hw->stopping, __ATOMIC_ACQUIRE)) {
                ArAnswer a;
                while (pop_rx(hw, &a)) {
                    if (a.opcode == AR_OP_MEM_MAP_DONE && expectedOp == AR_OP_MEM_MAP) {
                        hw->memHandle = a.handle;
                        return TRUE;
                    }
                    if (a.opcode == AR_OP_PRM_REQUEST_DONE && expectedOp == AR_OP_PRM_REQUEST) {
                        return (a.status == 0U) ? TRUE : FALSE;
                    }
                    if (a.opcode == AR_OP_BASIC_RESULT && a.result_op == expectedOp) {
                        if (a.status != 0U) CaihongAudLogKv("[AR] cmd err", expectedOp, a.status, 0, 0);
                        return (a.status == 0U) ? TRUE : FALSE;
                    }
                    if (a.opcode == AR_OP_WRITE_DONE && hw->inFlight > 0U) {
                        hw->inFlight--;
                    }
                    if (a.opcode == AR_OP_READ_DONE && hw->capInFlight > 0U) {
                        hw->capInFlight--;
                    }
                }
                LARGE_INTEGER to; to.QuadPart = -10000LL * 5LL;
                (void)KeWaitForSingleObject(&hw->rxEv, Executive, KernelMode, FALSE, &to);
            }
        }
        if (__atomic_load_n(&hw->stopping, __ATOMIC_ACQUIRE)) return FALSE;
        uint32_t chUp = 0, spf = 0;
        BOOLEAN up = adsp_query_ready(hw, &chUp, &spf);
        if (!up) {
            CaihongAudLogKv("[AR] bridge reset, wait resync", expectedOp, spf, 0, 0);
            if (attempt == 0 && adsp_wait_ready(hw, 3000U)) continue;
        } else if (attempt == 0) {
            CaihongAudLogKv("[AR] cmd retry", expectedOp, chUp, spf, 0);
            continue;
        }
        break;
    }
    CaihongAudLogKv("[AR] cmd timeout", expectedOp, 0, 0, 0);
    __atomic_store_n(&hw->needResync, 1, __ATOMIC_RELEASE);
    return FALSE;
}

static BOOLEAN ensure_graph_open(CAIHONG_AUD_HW *hw) {
    if (hw->graphOpen) return TRUE;
    if (!adsp_wait_ready(hw, 1500U)) return FALSE;

    adsp_set_active(hw, TRUE);
    uint8_t b[GPR_MAX_PKT];
    /* Close any stale subgraphs left by a prior driver instance (safe no-op on cold boot) */
    (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_STOP,  AR_SG_PLAY),    AR_OP_GRAPH_STOP);
    (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_STOP,  AR_SG_SPEAKER), AR_OP_GRAPH_STOP);
    (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_CLOSE, AR_SG_PLAY),    AR_OP_GRAPH_CLOSE);
    (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_CLOSE, AR_SG_SPEAKER), AR_OP_GRAPH_CLOSE);

    BOOLEAN ok =
        run_ar_cmd(hw, b, build_open_spk_dev(b, ++hw->token), AR_OP_GRAPH_OPEN) &&
        run_ar_cmd(hw, b, build_cfg_spk_dev(b, ++hw->token), AR_OP_SET_CFG) &&
        run_ar_cmd(hw, b, build_open_play_stream(b, ++hw->token), AR_OP_GRAPH_OPEN) &&
        run_ar_cmd(hw, b, build_cfg_play_stream(b, ++hw->token), AR_OP_SET_CFG) &&
        run_ar_cmd(hw, b, build_cfg_play_shmem(b, ++hw->token), AR_OP_SET_CFG);
    if (ok && !run_ar_cmd(hw, b, build_mem_map(b, ++hw->token, hw->dspAddr, DMA_TOTAL_BYTES), AR_OP_MEM_MAP)) {
        /* If an older driver leaked a mapping at hw->dmaPa, allocate a fresh PA while holding old */
        PHYSICAL_ADDRESS lo = { .QuadPart = 0 }, hi = { .QuadPart = 0xFFFFFFFFULL }, bnd = { .QuadPart = 0 };
        uint8_t *altVa = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(DMA_TOTAL_BYTES, lo, hi, bnd, MmWriteCombined);
        if (altVa) {
            RtlZeroMemory(altVa, DMA_TOTAL_BYTES);
            uint64_t altPa = (uint64_t)MmGetPhysicalAddress(altVa).QuadPart;
            uint64_t altDsp = altPa | (1ULL << 32);
            if (run_ar_cmd(hw, b, build_mem_map(b, ++hw->token, altDsp, DMA_TOTAL_BYTES), AR_OP_MEM_MAP)) {
                MmFreeContiguousMemorySpecifyCache(hw->dmaVa, DMA_TOTAL_BYTES, MmWriteCombined);
                hw->dmaVa = altVa;
                hw->dmaPa = altPa;
                hw->dspAddr = altDsp;
            } else {
                MmFreeContiguousMemorySpecifyCache(altVa, DMA_TOTAL_BYTES, MmWriteCombined);
                ok = FALSE;
            }
        } else {
            ok = FALSE;
        }
    }
    adsp_set_active(hw, FALSE);
    if (ok) {
        hw->graphOpen = TRUE;
        CaihongAudLogKv("[AR] AudioReach 8ch TDM graph OPEN OK", hw->memHandle, (uint32_t)hw->dmaPa, 0, 0);
    }
    return ok;
}

static BOOLEAN graph_lifecycle(CAIHONG_AUD_HW *hw, uint32_t op) {
    uint8_t b[GPR_MAX_PKT];
    uint32_t first  = (op == AR_OP_GRAPH_STOP) ? AR_SG_PLAY : AR_SG_SPEAKER;
    uint32_t second = (first == AR_SG_PLAY) ? AR_SG_SPEAKER : AR_SG_PLAY;
    BOOLEAN a = run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, op, first), op);
    BOOLEAN c = run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, op, second), op);
    return (a && c) ? TRUE : FALSE;
}

static void power_up_amps(CAIHONG_AUD_HW *hw) {
    AwIo io = { hw, aw_rd16, aw_wr16, aw_sleep };
    uint32_t locked = 0;
    for (unsigned i = 0; i < 6U; i++) {
        if (!(hw->ampsFound & (1U << i))) continue;
        uint16_t st = 0;
        if (caihong_aw_power_up(&io, i, &st) == 0) locked |= (1U << i);
    }
    hw->ampsLocked = locked;
    CaihongAudLogKv("[AMP] power_up", hw->ampsFound, locked, 0, 0);
}

static void power_down_amps(CAIHONG_AUD_HW *hw) {
    AwIo io = { hw, aw_rd16, aw_wr16, aw_sleep };
    for (unsigned i = 0; i < 6U; i++) {
        if (!(hw->ampsFound & (1U << i))) continue;
        (void)caihong_aw_power_down(&io, i);
    }
}

/* v1.2.8.0: 软限幅器、4 模式 Q15/Q30 均衡、512 采样斜坡与 TDM 槽位映射已统一抽取至
 * CaihongAudioDsp.h（纯整数实现，内核驱动与主机 ASan+UBSan 单测共用同一份代码）。
 * v1.2.9.0: 增加零延迟软拐点峰值限幅器；fadeOut=TRUE 时先由 caihong_dsp_stop_stream()
 * 触发 240 样本(5ms) 斜坡淡出至 0，再排空在途块并补静音，D3/S0ix 停流零爆音。 */
static BOOLEAN submit_period_ex(CAIHONG_AUD_HW *hw, BOOLEAN silence, BOOLEAN fadeOut) {
    uint32_t slot = (uint32_t)(hw->seqId % DMA_SLOTS);
    int32_t *dst = (int32_t *)(hw->dmaVa + slot * DMA_SLOT_STRIDE);

    if (silence) {
        RtlZeroMemory(dst, TDM_CHUNK_BYTES);
    } else {
        /* 目标增益仍来自 SetVolume/SetMute 的原子写；本函数只在泵线程内逐帧逼近 */
        uint32_t tgtL = __atomic_load_n(&hw->muted[0], __ATOMIC_ACQUIRE) ? 0U : __atomic_load_n(&hw->gainQ15[0], __ATOMIC_ACQUIRE);
        uint32_t tgtR = __atomic_load_n(&hw->muted[1], __ATOMIC_ACQUIRE) ? 0U : __atomic_load_n(&hw->gainQ15[1], __ATOMIC_ACQUIRE);
        uint32_t eq = __atomic_load_n(&hw->eqPreset, __ATOMIC_ACQUIRE);
        uint32_t swap = __atomic_load_n(&hw->swapLr, __ATOMIC_ACQUIRE);

        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->ringLock);
        uint8_t *ring = hw->ringVa;
        uint32_t rsz  = hw->ringSize;
        if (ring && rsz >= PLAY_CHUNK_BYTES) {
            uint32_t off = hw->nextSubmitOff;
            if (off >= rsz) off %= rsz;
            uint32_t gL = hw->curGainQ15[0];
            uint32_t gR = hw->curGainQ15[1];
            /* v1.2.9.0: 停流淡出块：从当前包络 240 样本线性降到 0（保留 SwapLR/EQ/滤波器状态） */
            if (fadeOut) {
                caihong_dsp_stop_stream(&hw->dsp);
            }
            /* v1.2.8.0: 轮询目标变更；若与当前激活状态不同，自动触发 256+256 采样零爆音淡出/重置/淡入 */
            caihong_dsp_set_targets(&hw->dsp, eq, swap);
            for (uint32_t i = 0; i < PLAY_CHUNK_FRAMES; i++) {
                /* v1.2.3.0: 逐帧线性限速逼近目标增益，块边界无阶跃 */
                if (gL < tgtL) { uint32_t d = tgtL - gL; gL += (d > VOL_RAMP_STEP_Q15) ? VOL_RAMP_STEP_Q15 : d; }
                else if (gL > tgtL) { uint32_t d = gL - tgtL; gL -= (d > VOL_RAMP_STEP_Q15) ? VOL_RAMP_STEP_Q15 : d; }
                if (gR < tgtR) { uint32_t d = tgtR - gR; gR += (d > VOL_RAMP_STEP_Q15) ? VOL_RAMP_STEP_Q15 : d; }
                else if (gR > tgtR) { uint32_t d = gR - tgtR; gR -= (d > VOL_RAMP_STEP_Q15) ? VOL_RAMP_STEP_Q15 : d; }

                const int16_t *src = (const int16_t *)(ring + off);
                /* v1.2.8.0: 0 dB (Q15=32767) 直接旁路乘法，确保 EqPreset==0 + 稳态斜坡逐位直通 */
                int32_t l = (gL == (uint32_t)CAIHONG_DSP_Q15_ONE) ? (int32_t)src[0]
                                                            : (int32_t)(((int32_t)src[0] * (int32_t)gL) >> 15);
                int32_t r = (gR == (uint32_t)CAIHONG_DSP_Q15_ONE) ? (int32_t)src[1]
                                                            : (int32_t)(((int32_t)src[1] * (int32_t)gR) >> 15);
                /* v1.2.9.0: 统一 DSP 帧处理：EQ -> 软拐点峰值限幅 -> 斜坡包络 -> SwapLR TDM 打包 */
                caihong_dsp_process_frame(&hw->dsp, l, r, dst + i * TDM_CHANNELS);
                off += 4U;
                if (off >= rsz) off = 0U;
            }
            hw->curGainQ15[0] = gL;
            hw->curGainQ15[1] = gR;
            hw->nextSubmitOff = off;
        } else {
            RtlZeroMemory(dst, TDM_CHUNK_BYTES);
        }
        KeReleaseSpinLock(&hw->ringLock, irql);
    }

    clean_dcache(dst, TDM_CHUNK_BYTES);
    uint8_t b[GPR_MAX_PKT];
    uint32_t n = build_write(b, (uint32_t)hw->seqId, hw->dspAddr + slot * DMA_SLOT_STRIDE, hw->memHandle, TDM_CHUNK_BYTES);
    if (adsp_send(hw, b, n)) {
        hw->seqId++;
        hw->inFlight++;
        if (!silence) hw->chunksSent++;
        return TRUE;
    }
    return FALSE;
}

static BOOLEAN submit_one_period(CAIHONG_AUD_HW *hw, BOOLEAN silence) {
    return submit_period_ex(hw, silence, FALSE);
}

static void on_chunks_submitted(CAIHONG_AUD_HW *hw, uint32_t submittedNow) {
    if (submittedNow == 0U) return;
    PKEVENT evs[MAX_NOTIFY_EV];
    uint32_t cnt = 0;
    BOOLEAN fire = FALSE;
    int64_t doneQpc = KeQueryPerformanceCounter(NULL).QuadPart;

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->ringLock);
    uint64_t prevBytes = hw->completedBytes;
    uint64_t newBytes  = prevBytes + (uint64_t)submittedNow * (uint64_t)PLAY_CHUNK_BYTES;
    hw->completedBytes = newBytes;
    hw->lastDoneQpc    = doneQpc;
    uint32_t pBytes    = hw->periodBytes;
    if (pBytes > 0U && (prevBytes / pBytes) != (newBytes / pBytes)) {
        fire = TRUE;
        cnt = hw->notifEvCnt;
        for (uint32_t i = 0; i < cnt; i++) evs[i] = hw->notifEvs[i];
    }
    KeReleaseSpinLock(&hw->ringLock, irql);

    if (fire) {
        for (uint32_t i = 0; i < cnt; i++) {
            if (evs[i]) KeSetEvent(evs[i], IO_NO_INCREMENT, FALSE);
        }
    }
}

/* ---- Built-in Dual-Mic Stereo Array (WCD9395 + SWR TX + LPASS TX Macro + AudioReach CODEC_TX3) ---- */
static uint32_t cmd_db_find_addr(const uint8_t *db, const char *name) {
    if (le32(db + 4U) != 0x0C0330DBU) return 0U;
    uint8_t id[8] = {0};
    for (int i = 0; i < 8 && name[i]; i++) id[i] = (uint8_t)name[i];
    for (int s = 0; s < 8; s++) {
        const uint8_t *sl = db + 8U + 16U * (uint32_t)s;
        uint16_t sid = (uint16_t)sl[0] | ((uint16_t)sl[1] << 8);
        if (!sid) break;
        uint16_t ho  = 144U + ((uint16_t)sl[2] | ((uint16_t)sl[3] << 8));
        uint16_t cnt = (uint16_t)sl[6] | ((uint16_t)sl[7] << 8);
        if ((uint32_t)ho + (uint32_t)cnt * 24U > 0x20000U) return 0U;
        for (uint32_t e = 0; e < cnt; e++) {
            const uint8_t *en = db + ho + 24U * e;
            int eq = 1;
            for (int k = 0; k < 8; k++) if (en[k] != id[k]) { eq = 0; break; }
            if (eq) return le32(en + 16U);
        }
    }
    return 0U;
}

static void rpmh_tcs2_write(volatile uint8_t *rsc, uint32_t addr, uint32_t val) {
    uint32_t drv_maj = (rd32(rsc, 0) >> 16) & 0xFFU;
    uint32_t tcs   = 0x0D00U + 672U * 2U; /* TCS 2 */
    uint32_t wait  = tcs + ((drv_maj >= 3U) ? 0x20U : 0x10U);
    uint32_t ctrl  = tcs + ((drv_maj >= 3U) ? 0x24U : 0x14U);
    uint32_t cmden = tcs + ((drv_maj >= 3U) ? 0x2CU : 0x1CU);
    uint32_t msgid = tcs + ((drv_maj >= 3U) ? 0x34U : 0x30U);
    uint32_t caddr = tcs + ((drv_maj >= 3U) ? 0x38U : 0x34U);
    uint32_t cdata = tcs + ((drv_maj >= 3U) ? 0x3CU : 0x38U);
    wr32(rsc, 0x0D00U, rd32(rsc, 0x0D00U) | 4U);
    wr32(rsc, ctrl, 0U);
    wr32(rsc, 0x0D08U, 4U);
    wr32(rsc, msgid, 8U | (1U << 8) | (1U << 16));
    wr32(rsc, caddr, addr);
    wr32(rsc, cdata, val);
    wr32(rsc, wait, 1U);
    wr32(rsc, cmden, 1U);
    wr32(rsc, ctrl, 1U << 16);
    wr32(rsc, ctrl, (1U << 16) | (1U << 24));
    sleep_ms(2);
    wr32(rsc, 0x0D08U, 4U);
    wr32(rsc, ctrl, 0U);
    wr32(rsc, cmden, 0U);
}

static BOOLEAN mic_enable_rails(void) {
    volatile uint8_t *cdb = map_io(PA_CMD_DB, 0x20000U);
    volatile uint8_t *rsc = map_io(PA_RSC_DRV2, 0x10000U);
    uint8_t *db = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x20000U, CAIHONG_AUD_TAG);
    BOOLEAN ok = FALSE;
    if (cdb && rsc && db) {
        for (uint32_t o = 0; o < 0x20000U; o += 4U) {
            uint32_t w = rd32(cdb, o);
            db[o+0] = (uint8_t)w; db[o+1] = (uint8_t)(w >> 8);
            db[o+2] = (uint8_t)(w >> 16); db[o+3] = (uint8_t)(w >> 24);
        }
        static const struct { const char *name; uint32_t mv; BOOLEAN npm; BOOLEAN req; } kRails[3] = {
            { "ldob15", 1800U, TRUE,  TRUE  },
            { "ldoc3",  1200U, TRUE,  TRUE  },
            { "bobb1",  3296U, FALSE, FALSE },
        };
        ok = TRUE;
        for (int i = 0; i < 3; i++) {
            uint32_t addr = cmd_db_find_addr(db, kRails[i].name);
            if (!addr) {
                if (kRails[i].req) { ok = FALSE; break; }
                continue;
            }
            if (kRails[i].npm) rpmh_tcs2_write(rsc, addr + 8U, 7U);
            rpmh_tcs2_write(rsc, addr, kRails[i].mv);
            rpmh_tcs2_write(rsc, addr + 4U, 1U);
        }
    }
    if (db)  ExFreePoolWithTag(db, CAIHONG_AUD_TAG);
    if (rsc) MmUnmapIoSpace((PVOID)rsc, 0x10000U);
    if (cdb) MmUnmapIoSpace((PVOID)cdb, 0x20000U);
    return ok;
}

static uint32_t swr_pack(uint8_t data, uint8_t dev, uint8_t id, uint16_t reg) {
    return (uint32_t)reg | ((uint32_t)id << 16) | ((uint32_t)dev << 20) | ((uint32_t)data << 24);
}
static uint8_t swr_next_id(CAIHONG_AUD_HW *hw) {
    hw->swrId = (hw->swrId < 14U) ? (uint8_t)(hw->swrId + 1U) : 0U;
    return hw->swrId;
}
static BOOLEAN swr_wr(CAIHONG_AUD_HW *hw, uint8_t dev, uint16_t reg, uint8_t val) {
    volatile uint8_t *m = hw->swrTx;
    for (unsigned i = 0; i < 100U && ((rd32(m, 0x5050U) >> 8) & 0x1FU) >= 8U; i++) KeStallExecutionProcessor(50);
    wr32(m, 0x5020U, swr_pack(val, dev, swr_next_id(hw), reg));
    return TRUE;
}
static BOOLEAN swr_rd(CAIHONG_AUD_HW *hw, uint8_t dev, uint16_t reg, uint8_t *out) {
    volatile uint8_t *m = hw->swrTx;
    uint8_t id = swr_next_id(hw);
    wr32(m, 0x5024U, swr_pack(1U, dev, id, reg));
    for (unsigned i = 0; i < 200U; i++) {
        if ((rd32(m, 0x5050U) >> 16) & 0x1FU) {
            uint32_t v = rd32(m, 0x5040U);
            if (((v >> 8) & 0xFU) == id) { *out = (uint8_t)v; return TRUE; }
            wr32(m, 0x308U, 1U);
            break;
        }
        KeStallExecutionProcessor(50);
    }
    return FALSE;
}
static BOOLEAN swr_upd(CAIHONG_AUD_HW *hw, uint8_t dev, uint16_t reg, uint8_t mask, uint8_t val) {
    uint8_t v = 0;
    if (!swr_rd(hw, dev, reg, &v)) return FALSE;
    return swr_wr(hw, dev, reg, (uint8_t)((v & ~mask) | (val & mask)));
}

static uint32_t swr_start_master(volatile uint8_t *m) {
    wr32(m, 0x008U, 1U);
    sleep_ms(1);
    wr32(m, 0x101CU, (1U << 3) | 7U);
    wr32(m, 0x500U, 1U);
    wr32(m, 0x1048U, (rd32(m, 0x1048U) & ~(0x1FU << 17)) | (0x1FU << 17));
    wr32(m, 0x018U, 1U);
    wr32(m, 0x5060U, 1U);
    wr32(m, 0x314U, 7U | (1U << 31));
    wr32(m, 0x004U, 1U);
    wr32(m, 0x004U, 2U);
    wr32(m, 0x5008U, 0xFFFFFFFFU);
    wr32(m, 0x5004U, 0x1FFFFU);
    wr32(m, 0x004U, 3U);
    for (unsigned i = 0; i < 500U && !(rd32(m, 0x5064U) & 1U); i++) sleep_ms(1);
    uint32_t slv = 0;
    for (unsigned i = 0; i < 200U && !((slv = rd32(m, 0x1090U)) & 0x3FFFCU); i++) sleep_ms(5);
    return slv;
}

static BOOLEAN cap_graph_lifecycle(CAIHONG_AUD_HW *hw, uint32_t op) {
    uint8_t b[GPR_MAX_PKT];
    uint32_t first  = (op == AR_OP_GRAPH_STOP) ? AR_SG_CAPTURE : AR_SG_MIC;
    uint32_t second = (first == AR_SG_CAPTURE) ? AR_SG_MIC : AR_SG_CAPTURE;
    BOOLEAN a = run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, op, first), op);
    BOOLEAN c = run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, op, second), op);
    return (a && c) ? TRUE : FALSE;
}

static BOOLEAN mic_bring_up(CAIHONG_AUD_HW *hw) {
    if (hw->micReady) return TRUE;
    if (hw->micTried) return FALSE;
    hw->micTried = TRUE;

    if (!mic_enable_rails()) { CaihongAudLog("[MIC] RPMh rails failed\r\n"); return FALSE; }

    /* Deassert WCD9395 audio reset (GPIO 107) if not already output high */
    uint32_t rstOff = WCD_RESET_PIN * 0x1000U;
    uint32_t rstCfg = rd32(hw->tlmm, rstOff);
    uint32_t rstIo  = rd32(hw->tlmm, rstOff + 4U);
    if (!((rstCfg & (1U << 9)) && (rstIo & (1U << 1)))) {
        wr32(hw->tlmm, rstOff + 4U, 0U);
        wr32(hw->tlmm, rstOff, (1U << 9) | (2U << 6));
        sleep_ms(20);
        wr32(hw->tlmm, rstOff + 4U, 1U << 1);
        sleep_ms(20);
    }

    /* PRM votes: HW_MACRO=1, HW_DCODEC=2, TX_CORE_MCLK */
    uint8_t b[GPR_MAX_PKT];
    BOOLEAN p1 = run_ar_cmd(hw, b, build_prm_vote(b, ++hw->token, 1U), AR_OP_PRM_REQUEST);
    BOOLEAN p2 = run_ar_cmd(hw, b, build_prm_vote(b, ++hw->token, 2U), AR_OP_PRM_REQUEST);
    BOOLEAN p3 = run_ar_cmd(hw, b, build_prm_clk(b, ++hw->token, AR_CLK_TX_CORE_MCLK, 19200000U, 1U), AR_OP_PRM_REQUEST) ||
                 run_ar_cmd(hw, b, build_prm_clk(b, ++hw->token, AR_CLK_TX_CORE_MCLK, 9600000U, 1U), AR_OP_PRM_REQUEST) ||
                 run_ar_cmd(hw, b, build_prm_clk(b, ++hw->token, AR_CLK_TX_CORE_MCLK, 19200000U, 0U), AR_OP_PRM_REQUEST);
    if (!p1 || !p2) {
        CaihongAudLogKv("[MIC] PRM failed", p1, p2, p3, 0);
        return FALSE;
    }

    /* Map LPI TLMM, VA Macro, TX Macro, VA SoundWire Master */
    if (!hw->lpiTlmm) hw->lpiTlmm = map_io(PA_LPASS_LPI_TLMM, 0xF000U);
    if (!hw->vaMacro) hw->vaMacro = map_io(PA_VA_MACRO, 0x1000U);
    if (!hw->txMacro) hw->txMacro = map_io(PA_TX_MACRO, 0x1000U);
    if (!hw->swrTx)   hw->swrTx   = map_io(PA_SWR_TX, 0x10000U);
    if (!hw->lpiTlmm || !hw->vaMacro || !hw->txMacro || !hw->swrTx) {
        CaihongAudLog("[MIC] LPASS MMIO map failed\r\n");
        return FALSE;
    }

    static const struct { uint32_t pin, pull; } kLpi[4] = { {0,0}, {1,2}, {2,2}, {14,2} };
    for (int i = 0; i < 4; i++) wr32(hw->lpiTlmm, kLpi[i].pin * 0x1000U, (1U << 11) | (1U << 2) | kLpi[i].pull);

    volatile uint8_t *va = hw->vaMacro, *tx = hw->txMacro, *m = hw->swrTx;
    wr32(va, 0x00U, rd32(va, 0x00U) | 1U);
    wr32(va, 0x04U, rd32(va, 0x04U) | 3U);
    wr32(va, 0x04U, (rd32(va, 0x04U) & ~2U) | 1U);
    wr32(va, 0x80U, rd32(va, 0x80U) | 2U);
    for (uint32_t r = 0xD0U; r <= 0xD8U; r += 4U) wr32(va, r, (rd32(va, r) & ~0xEEU) | 0xCCU);
    wr32(va, 0x08U, rd32(va, 0x08U) | 2U);
    wr32(va, 0x08U, rd32(va, 0x08U) | 1U);
    wr32(va, 0x08U, rd32(va, 0x08U) & ~2U);
    wr32(tx, 0x90U, rd32(tx, 0x90U) | 1U);
    wr32(tx, 0x00U, rd32(tx, 0x00U) | 1U);
    wr32(tx, 0x04U, rd32(tx, 0x04U) | 1U);
    wr32(tx, 0x08U, rd32(tx, 0x08U) | 2U);
    wr32(tx, 0x08U, rd32(tx, 0x08U) | 1U);
    wr32(tx, 0x08U, rd32(tx, 0x08U) & ~2U);

    uint32_t ver = rd32(m, 0x00U);
    if ((ver >> 24) != 2U) { CaihongAudLogKv("[MIC] bad SWR ver", ver, 0, 0, 0); return FALSE; }

    uint32_t slaves = swr_start_master(m);
    if (!(slaves & 0x3FFFCU)) {
        wr32(hw->tlmm, rstOff + 4U, 0U);
        wr32(hw->tlmm, rstOff, (1U << 9) | (2U << 6));
        sleep_ms(20);
        wr32(hw->tlmm, rstOff + 4U, 1U << 1);
        sleep_ms(20);
        slaves = swr_start_master(m);
    }
    if (!(slaves & 0x3FFFCU)) { CaihongAudLogKv("[MIC] no SWR slaves", ver, slaves, 0, 0); return FALSE; }

    uint8_t dev = 1U;
    while (dev < 11U && ((slaves >> (2U * dev)) & 3U) == 0U) dev++;
    hw->wcdDev = dev;

    /* WCD9395 wake + io_init + MICBIAS1/3 (2.70V) + AMIC1/AMIC3 -> ADC1/ADC2 -> DP1 ch1+2 lane 1 */
    BOOLEAN ok = swr_upd(hw, dev, 0x3103U, 0x0EU, 0x0EU) && swr_upd(hw, dev, 0x3103U, 0x80U, 0x80U);
    sleep_ms(1);
    ok = ok && swr_upd(hw, dev, 0x3103U, 0x40U, 0x40U);
    sleep_ms(1);
    ok = ok && swr_upd(hw, dev, 0x3001U, 0x80U, 0x80U) && swr_upd(hw, dev, 0x3001U, 0x40U, 0x40U);
    sleep_ms(10);
    ok = ok && swr_upd(hw, dev, 0x3001U, 0x40U, 0x00U) &&
         swr_upd(hw, dev, 0x345BU, 0x02U, 0x02U) &&
         swr_upd(hw, dev, 0x31E1U, 0xFFU, 0x14U) &&
         swr_upd(hw, dev, 0x31DFU, 0x1FU, 0x08U);
    static const uint8_t kFb[5] = { 0x55U, 0x44U, 0x11U, 0x00U, 0x00U };
    for (uint16_t i = 0; i < 5U && ok; i++) ok = swr_wr(hw, dev, (uint16_t)(0x34D0U + i), kFb[i]);
    static const uint16_t kBiasR[4] = { 0x306BU, 0x306EU, 0x3071U, 0x3074U };
    for (int i = 0; i < 4 && ok; i++) ok = swr_upd(hw, dev, kBiasR[i], 0xE0U, 0xE0U);
    ok = ok && swr_upd(hw, dev, 0x308FU, 0x01U, 0x00U);

    ok = ok && swr_upd(hw, dev, 0x3022U, 0x3FU, 0x22U) &&
         swr_upd(hw, dev, 0x3025U, 0x3FU, 0x22U) &&
         swr_upd(hw, dev, 0x3409U, 0xF0U, 0xF0U) &&
         swr_upd(hw, dev, 0x3408U, 0x18U, 0x18U) &&
         swr_upd(hw, dev, 0x3417U, 0x05U, 0x05U) &&
         swr_upd(hw, dev, 0x306CU, 0x07U, 0x01U) &&
         swr_upd(hw, dev, 0x306FU, 0x07U, 0x01U) &&
         swr_upd(hw, dev, 0x3072U, 0x07U, 0x01U) &&
         swr_upd(hw, dev, 0x3075U, 0x07U, 0x01U) &&
         swr_upd(hw, dev, 0x3022U, 0xC0U, 0x40U) &&
         swr_upd(hw, dev, 0x3025U, 0xC0U, 0x40U) &&
         swr_upd(hw, dev, 0x3127U, 0x3FU, 0x19U) &&
         swr_upd(hw, dev, 0x3457U, 0x03U, 0x02U) &&
         swr_upd(hw, dev, 0x300FU, 0x60U, 0x60U) &&
         swr_upd(hw, dev, 0x3410U, 0xFFU, 0x33U) &&
         swr_upd(hw, dev, 0x3409U, 0x30U, 0x30U) &&
         swr_upd(hw, dev, 0x300FU, 0x60U, 0x00U) &&
         swr_upd(hw, dev, 0x300EU, 0x1FU, 18U) &&
         swr_upd(hw, dev, 0x300FU, 0x1FU, 18U);
    for (uint16_t bank = 0; bank <= 0x10U && ok; bank += 0x10U) {
        ok = swr_wr(hw, dev, (uint16_t)(0x122U + bank), 1U) &&
             swr_wr(hw, dev, (uint16_t)(0x123U + bank), 0U) &&
             swr_wr(hw, dev, (uint16_t)(0x124U + bank), 0U) &&
             swr_wr(hw, dev, (uint16_t)(0x125U + bank), 0U) &&
             swr_wr(hw, dev, (uint16_t)(0x126U + bank), 0xFFU) &&
             swr_wr(hw, dev, (uint16_t)(0x128U + bank), (uint8_t)SWR_TX_LANE);
    }
    ok = ok && swr_wr(hw, dev, 0x102U, 0U) && swr_wr(hw, dev, 0x103U, 0U) && swr_wr(hw, dev, 0x105U, 0x03U);
    for (uint16_t bank = 0; bank <= 0x10U && ok; bank += 0x10U) ok = swr_wr(hw, dev, (uint16_t)(0x120U + bank), 0x03U);
    if (!ok) { CaihongAudLogKv("[MIC] WCD9395 init failed", dev, slaves, 0, 0); return FALSE; }

    for (uint32_t bank = 0; bank < 2U; bank++) {
        wr32(m, 0x1224U + 0x40U * bank, 0x01U | (0x03U << 24));
        wr32(m, 0x1228U + 0x40U * bank, SWR_TX_LANE);
        wr32(m, 0x1234U + 0x40U * bank, 0xF0U);
    }
    wr32(m, 0x122CU, 0U);

    /* LPASS TX Macro DEC0 + DEC1 @ 48 kHz, 150 Hz HPF + +12 dB clean digital voice gain */
    wr32(tx, 0x100U, (rd32(tx, 0x100U) & ~0xFU) | 2U);
    wr32(tx, 0x104U, (rd32(tx, 0x104U) & ~3U) | 1U);
    wr32(tx, 0x404U, (rd32(tx, 0x404U) & ~((3U << 5) | (3U << 1))) | (2U << 5));
    wr32(tx, 0x400U, (rd32(tx, 0x400U) & ~0x3FU) | 4U | 0x10U);
    wr32(tx, 0x400U, rd32(tx, 0x400U) | 0x20U);
    wr32(tx, 0x40CU, 12U); /* DEC0 TX_VOL_CTL = +12 dB */
    wr32(tx, 0x418U, (rd32(tx, 0x418U) & ~3U) | 2U); /* HPF F_CHANGE */
    wr32(tx, 0x418U, (rd32(tx, 0x418U) & ~3U) | 1U); /* HPF ZERO_GATE latch */

    wr32(tx, 0x108U, (rd32(tx, 0x108U) & ~0xFU) | 1U);
    wr32(tx, 0x10CU, (rd32(tx, 0x10CU) & ~3U) | 1U);
    wr32(tx, 0x484U, (rd32(tx, 0x484U) & ~((3U << 5) | (3U << 1))) | (2U << 5));
    wr32(tx, 0x480U, (rd32(tx, 0x480U) & ~0x3FU) | 4U | 0x10U);
    wr32(tx, 0x480U, rd32(tx, 0x480U) | 0x20U);
    wr32(tx, 0x48CU, 12U); /* DEC1 TX_VOL_CTL = +12 dB */
    wr32(tx, 0x498U, (rd32(tx, 0x498U) & ~3U) | 2U); /* HPF F_CHANGE */
    wr32(tx, 0x498U, (rd32(tx, 0x498U) & ~3U) | 1U); /* HPF ZERO_GATE latch */

    /* Close stale capture subgraphs if any, then open fresh Capture Graph */
    (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_STOP,  AR_SG_CAPTURE), AR_OP_GRAPH_STOP);
    (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_STOP,  AR_SG_MIC),     AR_OP_GRAPH_STOP);
    (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_CLOSE, AR_SG_CAPTURE), AR_OP_GRAPH_CLOSE);
    (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_CLOSE, AR_SG_MIC),     AR_OP_GRAPH_CLOSE);

    BOOLEAN gok =
        run_ar_cmd(hw, b, build_open_mic_dev(b, ++hw->token), AR_OP_GRAPH_OPEN) &&
        run_ar_cmd(hw, b, build_cfg_mic_dev(b, ++hw->token), AR_OP_SET_CFG) &&
        run_ar_cmd(hw, b, build_open_cap_stream(b, ++hw->token), AR_OP_GRAPH_OPEN) &&
        run_ar_cmd(hw, b, build_cfg_cap_stream(b, ++hw->token), AR_OP_SET_CFG);
    if (!gok) { CaihongAudLog("[MIC] Capture graph open failed\r\n"); return FALSE; }

    hw->micReady = TRUE;
    CaihongAudLogKv("[MIC] WCD9395 + SWR TX + AudioReach CODEC_TX3 READY", dev, slaves, ver, 0);
    return TRUE;
}

static BOOLEAN submit_one_cap_period(CAIHONG_AUD_HW *hw) {
    uint32_t slot = (uint32_t)(hw->capSeqId % CAP_SLOTS);
    uint8_t b[GPR_MAX_PKT];
    uint32_t n = build_read(b, (uint32_t)hw->capSeqId,
                            hw->dspAddr + CAP_OFFSET + slot * CAP_SLOT_STRIDE,
                            hw->memHandle, CAP_PERIOD_BYTES);
    if (adsp_send(hw, b, n)) {
        hw->capSeqId++;
        hw->capInFlight++;
        return TRUE;
    }
    return FALSE;
}

static void on_cap_read_done(CAIHONG_AUD_HW *hw, const ArAnswer *a) {
    __asm__ volatile("dsb sy" ::: "memory");
    uint64_t base = hw->dspAddr + CAP_OFFSET;
    uint64_t rel  = (a->address >= base) ? (a->address - base) : 0ULL;
    uint32_t slot = (uint32_t)((rel / CAP_SLOT_STRIDE) % CAP_SLOTS);
    uint32_t off  = (a->offset < CAP_PERIOD_BYTES) ? (a->offset & ~3U) : 0U;
    const int16_t *src = (const int16_t *)(hw->dmaVa + CAP_OFFSET + slot * CAP_SLOT_STRIDE + off);

    uint32_t gL = __atomic_load_n(&hw->capMuted[0], __ATOMIC_ACQUIRE) ? 0U : __atomic_load_n(&hw->capGainQ15[0], __ATOMIC_ACQUIRE);
    uint32_t gR = __atomic_load_n(&hw->capMuted[1], __ATOMIC_ACQUIRE) ? 0U : __atomic_load_n(&hw->capGainQ15[1], __ATOMIC_ACQUIRE);

    PKEVENT evs[MAX_NOTIFY_EV];
    uint32_t cnt = 0;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->capRingLock);
    uint8_t *ring = hw->capRingVa;
    uint32_t rsz  = hw->capRingSize;
    if (ring && rsz >= CAIHONG_AUD_10MS_BYTES) {
        uint32_t woff = (uint32_t)(hw->capWritePos % rsz);
        uint32_t gate = hw->capGateGainQ15 ? hw->capGateGainQ15 : 32767U;
        BOOLEAN gateOpen = hw->capGateOpen ? TRUE : FALSE;
        for (uint32_t i = 0; i < CAP_PERIOD_FRAMES; i++) {
            int32_t l = ((int32_t)src[2U * i]      * (int32_t)gL) >> 15;
            int32_t r = ((int32_t)src[2U * i + 1U] * (int32_t)gR) >> 15;
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            /* v1.2.9.0: 双麦采集 DC-blocker (~80Hz HPF) 前置于软噪声门之前，消除低频隆隆/直流冲击，
             * 避免 DC 偏置把噪声门长期顶开；输出已在 Q15 内饱和钳位到 int16 范围。 */
            caihong_dcblock_process(&hw->capDc, &l, &r);
            /* v1.2.6.0: 立体声联动软噪声门（约 -48dBFS 开启 / -57dBFS 关闭，5ms 开启 / 340ms 关闭），
             * 保留双麦拾音灵敏度并压掉空闲底噪；硬件 150Hz HPF + TX +12dB 增益保持不变。 */
            int32_t al = (l < 0) ? -l : l;
            int32_t ar = (r < 0) ? -r : r;
            uint32_t pk = (uint32_t)((al > ar) ? al : ar);
            if (pk >= 128U) gateOpen = TRUE;
            else if (pk < 48U) gateOpen = FALSE;
            uint32_t tgt = gateOpen ? 32767U : 0U;
            if (gate < tgt) { gate += 128U; if (gate > tgt) gate = tgt; }
            else if (gate > tgt) { gate -= 2U; if (gate < tgt) gate = tgt; }
            l = (l * (int32_t)gate) >> 15;
            r = (r * (int32_t)gate) >> 15;
            int16_t *dst = (int16_t *)(ring + woff);
            dst[0] = (int16_t)l;
            dst[1] = (int16_t)r;
            woff += 4U;
            if (woff >= rsz) woff = 0U;
        }
        hw->capGateGainQ15 = gate;
        hw->capGateOpen = gateOpen;
        hw->capWritePos += CAIHONG_AUD_10MS_BYTES;
        hw->capReadPos = hw->capWritePos;
    }
    cnt = hw->capNotifEvCnt;
    for (uint32_t i = 0; i < cnt; i++) evs[i] = hw->capNotifEvs[i];
    KeReleaseSpinLock(&hw->capRingLock, irql);

    for (uint32_t i = 0; i < cnt; i++) {
        if (evs[i]) KeSetEvent(evs[i], IO_NO_INCREMENT, FALSE);
    }
}

static VOID pump_timer_cb(_In_ PEX_TIMER Timer, _In_opt_ PVOID Context) {
    UNREFERENCED_PARAMETER(Timer);
    PKEVENT ev = (PKEVENT)Context;
    if (ev) KeSetEvent(ev, IO_NO_INCREMENT, FALSE);
}

/* v1.2.3.0: 让已提交的真实块全部收到 WRITE_DONE，再补 2×5ms 静音并等待其完成，
 * 之后才允许功放静音/停图。保证不截断在途音频，且 QcomPower aud_tx_q 中不残留旧 WRITE。
 * v1.2.9.0: 队列空位出现时先补 1 个 240 样本(5ms) 斜坡淡出块到 0（紧跟最后真实块），
 * 再补 2×5ms 静音，保证 D3/S0ix 停流与唤醒零爆音且 inFlight 不超 MAX_IN_FLIGHT。 */
static void stop_drain_play(CAIHONG_AUD_HW *hw) {
    uint32_t silLeft = 2U;                 /* 10 ms 尾静音 */
    BOOLEAN fadeSent = FALSE;              /* v1.2.9.0: 5ms 淡出尾块是否已排入 DMA */
    uint64_t deadline = now_ms() + 80ULL;  /* 4×5ms 在途 + 5ms 淡出 + 10ms 静音 + 余量，硬上限 80ms */

    while (now_ms() < deadline) {
        ArAnswer a;
        while (pop_rx(hw, &a)) {
            if (a.opcode == AR_OP_WRITE_DONE) {
                if (hw->inFlight > 0U) hw->inFlight--;
            } else if (a.opcode == AR_OP_READ_DONE) {
                if (hw->capInFlight > 0U) hw->capInFlight--;
                if (hw->capturing) on_cap_read_done(hw, &a);
            }
        }
        /* v1.2.9.0: 只有在途数下降后才补块，淡出块排在所有真实块之后、静音之前 */
        while (hw->inFlight < MAX_IN_FLIGHT) {
            if (!fadeSent) {
                fadeSent = TRUE;
                (void)submit_period_ex(hw, FALSE, TRUE);
                continue;
            }
            if (silLeft == 0U) break;
            if (!submit_one_period(hw, TRUE)) break;
            silLeft--;
        }
        if (fadeSent && silLeft == 0U && hw->inFlight == 0U) break;
        adsp_set_active(hw, TRUE);         /* 保持 QcomPower 2ms 快速轮询 */
        LARGE_INTEGER to; to.QuadPart = -10000LL; /* 1 ms */
        (void)KeWaitForSingleObject(&hw->rxEv, Executive, KernelMode, FALSE, &to);
    }
}

/* ---- Background Audio Pump Thread ---- */
static VOID AudioPumpThread(PVOID ctx) {
    CAIHONG_AUD_HW *hw = (CAIHONG_AUD_HW *)ctx;
    (void)KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY + 2);
    EXT_SET_PARAMETERS timerParams;
    ExInitializeSetTimerParameters(&timerParams);
    int64_t prevLoopQpc = 0;
    uint64_t streamStartMs = 0;

    while (!__atomic_load_n(&hw->stopping, __ATOMIC_ACQUIRE)) {
        /* v1.2.7.0: 在 PASSIVE 泵线程中每 ~500ms 轮询一次 SwapLR / EqPreset 运行时配置 */
        {
            uint32_t nowCfgMs = (uint32_t)now_ms();
            if (!hw->lastCfgPollMs || (uint32_t)(nowCfgMs - hw->lastCfgPollMs) >= 500U) {
                hw->lastCfgPollMs = nowCfgMs ? nowCfgMs : 1U;
                poll_runtime_settings(hw);
            }
        }
        /* v1.2.6.0: ADSP 重置/S0ix 唤醒/桥超时后自动重同步：丢弃旧图状态并等待桥就绪后重建，
         * 避免热更新或唤醒瞬间连续 AR 超时与爆音。 */
        if (__atomic_exchange_n(&hw->needResync, 0, __ATOMIC_ACQ_REL)) {
            if (hw->streaming) {
                hw->streaming = FALSE;
                hw->inFlight = 0;
                power_down_amps(hw);
                if (hw->pumpTimer) (void)ExCancelTimer(hw->pumpTimer, NULL);
                KeSetEvent(&hw->streamIdleEv, IO_NO_INCREMENT, FALSE);
            }
            if (hw->capturing) {
                hw->capturing = FALSE;
                hw->capInFlight = 0;
                KeSetEvent(&hw->capIdleEv, IO_NO_INCREMENT, FALSE);
            }
            hw->graphOpen = FALSE;
            hw->micReady = FALSE;
            hw->micTried = FALSE;
            hw->memHandle = 0;
            ArAnswer stale; uint32_t drained = 0;
            while (pop_rx(hw, &stale)) drained++;
            CaihongAudLogKv("[AR] auto-resync", drained, hw->wantRun, hw->wantCap, 0);
        }

        if (!hw->graphOpen) {
            (void)ensure_graph_open(hw);
        }

        BOOLEAN want = __atomic_load_n(&hw->wantRun, __ATOMIC_ACQUIRE) != 0;
        BOOLEAN wantCap = __atomic_load_n(&hw->wantCap, __ATOMIC_ACQUIRE) != 0;

        if (want && !hw->streaming) {
            if (ensure_graph_open(hw)) {
                KeClearEvent(&hw->streamIdleEv);
                adsp_set_active(hw, TRUE);

                /* v1.2.3.0: 图启动前清零全部 8 个播放 DMA slot（仅前 128 KiB，不碰 CAP 区），
                 * 避免 shmem 残留/未初始化数据在首包前直接送到 TDM。 */
                RtlZeroMemory(hw->dmaVa, DMA_SLOTS * DMA_SLOT_STRIDE);
                clean_dcache(hw->dmaVa, DMA_SLOTS * DMA_SLOT_STRIDE);

                if (graph_lifecycle(hw, AR_OP_GRAPH_PREPARE) && graph_lifecycle(hw, AR_OP_GRAPH_START)) {
                    /* 先清掉上一会话残留的 RX 包，再武装本会话计数 */
                    ArAnswer stale;
                    while (pop_rx(hw, &stale)) {
                        if (stale.opcode == AR_OP_READ_DONE) {
                            if (hw->capInFlight > 0U) hw->capInFlight--;
                            if (hw->capturing) on_cap_read_done(hw, &stale);
                        }
                    }

                    /* v1.2.4.0: 图启动后 DMA 槽仍全是 0 静音，先在纯零数据上完成 ~209ms 的功放上电；
                     * 上电期间不提交任何静音块，不存在耗尽/欠载，也不会产生 maxGap 尖峰。 */
                    power_up_amps(hw);

                    /* 上电完成后再武装本会话计数与首块时间基准 */
                    hw->inFlight        = 0;
                    hw->underruns       = 0;
                    hw->chunksSent      = 0;
                    hw->maxGapUs        = 0;

                    int64_t startQpc = KeQueryPerformanceCounter(NULL).QuadPart;
                    prevLoopQpc = startQpc;
                    streamStartMs = now_ms();
                    {
                        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->ringLock);
                        /* v1.2.8.0: 新流/恢复从零包络起步，512 采样(10.67ms) 0->32767 零爆音淡入 */
                        uint32_t startEq   = __atomic_load_n(&hw->eqPreset, __ATOMIC_ACQUIRE);
                        uint32_t startSwap = __atomic_load_n(&hw->swapLr, __ATOMIC_ACQUIRE);
                        caihong_dsp_start_stream(&hw->dsp, startEq, startSwap);
                        if (__atomic_exchange_n(&hw->resetPos, 0, __ATOMIC_ACQ_REL)) {
                            hw->completedBytes   = 0;
                            hw->lastReportedPlay = 0;
                            hw->nextSubmitOff    = 0;
                        } else if (hw->ringSize > 0U) {
                            hw->nextSubmitOff = (uint32_t)(hw->completedBytes % hw->ringSize) & ~3U;
                        }
                        hw->lastDoneQpc = startQpc;
                        KeReleaseSpinLock(&hw->ringLock, irql);
                    }

                    /* v1.2.4.0: 功放已就绪，再灌入 4×5ms 静音块，随即由主循环 2ms 定时器接管 */
                    for (uint32_t k = 0; k < MAX_IN_FLIGHT && hw->inFlight < MAX_IN_FLIGHT; k++) {
                        if (!submit_one_period(hw, TRUE)) break;
                    }

                    /* v1.2.8.0: 首个真实块由 DSP 512 采样斜坡做 10.67ms 零爆音软件淡入 */
                    hw->streaming = TRUE;
                } else {
                    if (!hw->capturing) adsp_set_active(hw, FALSE);
                    hw->graphOpen = FALSE;
                    __atomic_store_n(&hw->needResync, 1, __ATOMIC_RELEASE);
                    KeSetEvent(&hw->streamIdleEv, IO_NO_INCREMENT, FALSE);
                }
            }
        } else if (!want && hw->streaming) {
            hw->streaming = FALSE;
            /* v1.2.9.0: D3/S0ix/暂停停流由 stop_drain_play 先补 5ms(240 样本) 斜坡淡出块到 0，
             * 等所有在途块与淡出块播完 + 2 块静音完成，再关功放/停图，消除睡眠与唤醒爆音。 */
            /* v1.2.3.0: 等所有在途真实块播完 + 2 块静音完成，再关功放、停图 */
            stop_drain_play(hw);
            power_down_amps(hw);
            (void)graph_lifecycle(hw, AR_OP_GRAPH_STOP);
            if (hw->pumpTimer) (void)ExCancelTimer(hw->pumpTimer, NULL);
            if (!hw->capturing) adsp_set_active(hw, FALSE);
            uint32_t elapsedMs = (uint32_t)(now_ms() - streamStartMs);
            CaihongAudLogKv("[PUMP] stop", hw->chunksSent, hw->underruns, hw->maxGapUs, elapsedMs);
            hw->inFlight = 0;
            if (__atomic_exchange_n(&hw->resetPos, 0, __ATOMIC_ACQ_REL)) {
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->ringLock);
                caihong_dsp_reset(&hw->dsp);
                hw->completedBytes   = 0;
                hw->lastReportedPlay = 0;
                hw->nextSubmitOff    = 0;
                hw->lastDoneQpc      = KeQueryPerformanceCounter(NULL).QuadPart;
                KeReleaseSpinLock(&hw->ringLock, irql);
            }
            KeSetEvent(&hw->streamIdleEv, IO_NO_INCREMENT, FALSE);
        }

        if (wantCap && !hw->capturing) {
            if (ensure_graph_open(hw)) {
                KeClearEvent(&hw->capIdleEv);
                adsp_set_active(hw, TRUE);
                /* v1.2.4.0: 采集图启动前清零 CAP 区并清掉残留 RX 包（旧 READ_DONE 不能被当成本次首个周期数据） */
                RtlZeroMemory(hw->dmaVa + CAP_OFFSET, CAP_SLOTS * CAP_SLOT_STRIDE);
                clean_dcache(hw->dmaVa + CAP_OFFSET, CAP_SLOTS * CAP_SLOT_STRIDE);
                if (mic_bring_up(hw) &&
                    cap_graph_lifecycle(hw, AR_OP_GRAPH_PREPARE) &&
                    cap_graph_lifecycle(hw, AR_OP_GRAPH_START)) {
                    if (hw->txMacro) {
                        sleep_ms(50);
                        wr32(hw->txMacro, 0x400U, rd32(hw->txMacro, 0x400U) & ~0x10U);
                        wr32(hw->txMacro, 0x480U, rd32(hw->txMacro, 0x480U) & ~0x10U);
                    }
                    ArAnswer stale;
                    while (pop_rx(hw, &stale)) {
                        if (stale.opcode == AR_OP_READ_DONE && hw->capInFlight > 0U) hw->capInFlight--;
                    }
                    hw->capInFlight = 0;
                    /* v1.2.9.0: 每次采集启动重置 DC-blocker 与软噪声门状态，避免跨流残留 DC/增益 */
                    {
                        KIRQL capIrql = KeAcquireSpinLockRaiseToDpc(&hw->capRingLock);
                        caihong_dcblock_reset(&hw->capDc);
                        hw->capGateGainQ15 = 32767U;
                        hw->capGateOpen = TRUE;
                        KeReleaseSpinLock(&hw->capRingLock, capIrql);
                    }
                    hw->capturing = TRUE;
                    for (uint32_t k = 0; k < CAP_MAX_IN_FLIGHT && hw->capInFlight < CAP_MAX_IN_FLIGHT; k++) {
                        if (!submit_one_cap_period(hw)) break;
                    }
                    CaihongAudLog("[MIC] Capture stream STARTED\r\n");
                } else {
                    if (!hw->streaming) adsp_set_active(hw, FALSE);
                    KeSetEvent(&hw->capIdleEv, IO_NO_INCREMENT, FALSE);
                }
            }
        } else if (!wantCap && hw->capturing) {
            hw->capturing = FALSE;
            if (hw->txMacro) {
                wr32(hw->txMacro, 0x400U, rd32(hw->txMacro, 0x400U) | 0x10U);
                wr32(hw->txMacro, 0x480U, rd32(hw->txMacro, 0x480U) | 0x10U);
            }
            (void)cap_graph_lifecycle(hw, AR_OP_GRAPH_STOP);
            if (!hw->streaming) adsp_set_active(hw, FALSE);
            hw->capInFlight = 0;
            if (__atomic_exchange_n(&hw->capResetPos, 0, __ATOMIC_ACQ_REL)) {
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->capRingLock);
                hw->capWritePos = 0;
                hw->capReadPos = 0;
                KeReleaseSpinLock(&hw->capRingLock, irql);
            }
            KeSetEvent(&hw->capIdleEv, IO_NO_INCREMENT, FALSE);
        }

        if (hw->streaming || hw->capturing) {
            if (hw->streaming && hw->qpcFreq > 0) {
                int64_t nowQpc = KeQueryPerformanceCounter(NULL).QuadPart;
                if (prevLoopQpc > 0 && nowQpc > prevLoopQpc) {
                    uint64_t gapUs = ((uint64_t)(nowQpc - prevLoopQpc) * 1000000ULL) / (uint64_t)hw->qpcFreq;
                    if (gapUs > hw->maxGapUs) hw->maxGapUs = (gapUs > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)gapUs;
                }
                prevLoopQpc = nowQpc;
            }

            ArAnswer a;
            while (pop_rx(hw, &a)) {
                if (a.opcode == AR_OP_WRITE_DONE) {
                    if (hw->inFlight > 0U) {
                        hw->inFlight--;
                        if (hw->streaming && hw->inFlight == 0U) hw->underruns++;
                    }
                } else if (a.opcode == AR_OP_READ_DONE) {
                    if (hw->capInFlight > 0U) hw->capInFlight--;
                    if (hw->capturing) on_cap_read_done(hw, &a);
                }
            }

            /* v1.2.6.0: 播放/采集期间每 250ms 轻量探活，S0ix 唤醒或 ADSP 异常时触发自动重同步 */
            if (hw->streaming || hw->capturing) {
                uint32_t nowM = (uint32_t)now_ms();
                if (!hw->lastReadyProbeMs || (uint32_t)(nowM - hw->lastReadyProbeMs) >= 250U) {
                    hw->lastReadyProbeMs = nowM ? nowM : 1U;
                    uint32_t chUp = 0, spf = 0;
                    if (!adsp_query_ready(hw, &chUp, &spf)) {
                        CaihongAudLogKv("[AR] ADSP lost during stream", chUp, spf, 0, 0);
                        __atomic_store_n(&hw->needResync, 1, __ATOMIC_RELEASE);
                    }
                }
            }

            if (hw->streaming) {
                uint32_t submittedNow = 0U;
                while (hw->inFlight < MAX_IN_FLIGHT &&
                       __atomic_load_n(&hw->wantRun, __ATOMIC_ACQUIRE) != 0) {
                    if (!submit_one_period(hw, FALSE)) break;
                    submittedNow++;
                }
                if (submittedNow > 0U) {
                    on_chunks_submitted(hw, submittedNow);
                }
            }
            for (uint32_t k = 0; k < CAP_MAX_IN_FLIGHT && hw->capturing && hw->capInFlight < CAP_MAX_IN_FLIGHT; k++) {
                if (!submit_one_cap_period(hw)) break;
            }
            /* Wake QcomPower's GLink poller immediately so WRITE_DONE/READ_DONE never wait
             * for Windows' 15.625 ms default timer tick! */
            adsp_set_active(hw, TRUE);

            KWAIT_BLOCK wb[3];
            PVOID objs[3] = { &hw->stopEv, &hw->ctrlEv, &hw->rxEv };
            if (hw->pumpTimer) {
                (void)ExSetTimer(hw->pumpTimer, -10000LL * 2LL, 0LL, &timerParams);
                (void)KeWaitForMultipleObjects(3U, objs, WaitAny, Executive, KernelMode, FALSE, NULL, wb);
            } else {
                LARGE_INTEGER to; to.QuadPart = -10000LL * 2LL;
                (void)KeWaitForMultipleObjects(3U, objs, WaitAny, Executive, KernelMode, FALSE, &to, wb);
            }
        } else {
            if (__atomic_exchange_n(&hw->resetPos, 0, __ATOMIC_ACQ_REL)) {
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->ringLock);
                hw->completedBytes   = 0;
                hw->lastReportedPlay = 0;
                hw->nextSubmitOff    = 0;
                hw->lastDoneQpc      = KeQueryPerformanceCounter(NULL).QuadPart;
                KeReleaseSpinLock(&hw->ringLock, irql);
            }
            if (__atomic_exchange_n(&hw->capResetPos, 0, __ATOMIC_ACQ_REL)) {
                KIRQL irql = KeAcquireSpinLockRaiseToDpc(&hw->capRingLock);
                hw->capWritePos = 0;
                hw->capReadPos = 0;
                KeReleaseSpinLock(&hw->capRingLock, irql);
            }
            PVOID objs[2] = { &hw->stopEv, &hw->ctrlEv };
            LARGE_INTEGER to; to.QuadPart = -10000LL * (hw->graphOpen ? 100LL : 500LL);
            (void)KeWaitForMultipleObjects(2U, objs, WaitAny, Executive, KernelMode, FALSE, &to, NULL);
        }
    }

    if (hw->streaming) {
        hw->streaming = FALSE;
        /* v1.2.9.0: 驱动卸载/线程退出前 stop_drain_play 同样先 5ms 淡出至 0 再排空停 DMA */
        stop_drain_play(hw);
        power_down_amps(hw);
        (void)graph_lifecycle(hw, AR_OP_GRAPH_STOP);
    }
    if (hw->capturing) {
        hw->capturing = FALSE;
        (void)cap_graph_lifecycle(hw, AR_OP_GRAPH_STOP);
    }
    if (hw->graphOpen) {
        uint8_t b[GPR_MAX_PKT];
        adsp_set_active(hw, TRUE);
        if (hw->micReady) {
            (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_CLOSE, AR_SG_CAPTURE), AR_OP_GRAPH_CLOSE);
            (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_CLOSE, AR_SG_MIC),     AR_OP_GRAPH_CLOSE);
            hw->micReady = FALSE;
        }
        (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_CLOSE, AR_SG_PLAY),    AR_OP_GRAPH_CLOSE);
        (void)run_ar_cmd(hw, b, build_graph_cmd(b, ++hw->token, AR_OP_GRAPH_CLOSE, AR_SG_SPEAKER), AR_OP_GRAPH_CLOSE);
        if (hw->memHandle) {
            (void)run_ar_cmd(hw, b, build_mem_unmap(b, ++hw->token, hw->memHandle), AR_OP_MEM_UNMAP);
            hw->memHandle = 0;
        }
        adsp_set_active(hw, FALSE);
        hw->graphOpen = FALSE;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- Public Hardware Lifecycle & Stream Controls ---- */
NTSTATUS CaihongAudHwCreate(CAIHONG_AUD_HW **OutHw) {
    CaihongAudLog("=== CaihongAudio v1.2.9.0 (OPD2404 6x AW88261 + Dual-Mic + SwapLR + Q15 EQ + Anti-Clip Peak Limiter + Mic DC-Block + Suspend Fade-Out + WaveRT 5ms HiRes Timer) Create ===\r\n");
    CAIHONG_AUD_HW *hw = (CAIHONG_AUD_HW *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(CAIHONG_AUD_HW), CAIHONG_AUD_TAG);
    if (!hw) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(hw, sizeof(*hw));

    LARGE_INTEGER qf = {0};
    (void)KeQueryPerformanceCounter(&qf);
    hw->qpcFreq = qf.QuadPart;

    KeInitializeSpinLock(&hw->rxLock);
    KeInitializeSpinLock(&hw->ringLock);
    KeInitializeSpinLock(&hw->capRingLock);
    KeInitializeEvent(&hw->rxEv,         SynchronizationEvent, FALSE);
    KeInitializeEvent(&hw->ctrlEv,       SynchronizationEvent, FALSE);
    KeInitializeEvent(&hw->stopEv,       NotificationEvent,    FALSE);
    KeInitializeEvent(&hw->streamIdleEv, NotificationEvent,    TRUE);
    KeInitializeEvent(&hw->capIdleEv,    NotificationEvent,    TRUE);
    hw->pumpTimer = ExAllocateTimer(pump_timer_cb, &hw->rxEv, EX_TIMER_HIGH_RESOLUTION);
    if (!hw->pumpTimer) hw->pumpTimer = ExAllocateTimer(pump_timer_cb, &hw->rxEv, 0U);
    hw->token = 100U;
    hw->capGateGainQ15 = 32767U; /* v1.2.6.0: 软噪声门初始全开 */
    hw->capGateOpen = TRUE;
    caihong_dcblock_reset(&hw->capDc); /* v1.2.9.0: 采集 DC-blocker 初始清零 */
    /* v1.2.8.0: 默认旁路（0° 立体声 / Flat）；DSP 状态初始化为零包络稳态 */
    hw->swapLr = 0U;
    hw->eqPreset = 0U;
    caihong_dsp_reset(&hw->dsp);
    caihong_dsp_set_limiter(&hw->dsp, 1U); /* v1.2.9.0: 默认启用零延迟软拐点峰值限幅（保护 6x AW88261） */
    hw->lastCfgPollMs = 0U;
    for (int i = 0; i < 2; i++) {
        hw->volDb[i]      = CAIHONG_VOL_DEFAULT_FIXED;
        hw->muted[i]      = 0;
        hw->gainQ15[i]    = db_fixed_to_q15(CAIHONG_VOL_DEFAULT_FIXED);
        hw->curGainQ15[i] = db_fixed_to_q15(CAIHONG_VOL_DEFAULT_FIXED);
        hw->capVolDb[i]   = 0; /* 0 dB unity capture gain */
        hw->capMuted[i]   = 0;
        hw->capGainQ15[i] = 32767U;
    }
    {
        LONG lv0 = 0, lv1 = 0, lm0 = 0, lm1 = 0;
        if (vol_state_load(&lv0, &lv1, &lm0, &lm1)) {
            hw->volDb[0] = lv0; hw->volDb[1] = lv1;
            hw->muted[0] = lm0; hw->muted[1] = lm1;
            hw->gainQ15[0] = db_fixed_to_q15(lv0);
            hw->gainQ15[1] = db_fixed_to_q15(lv1);
            hw->curGainQ15[0] = hw->gainQ15[0];
            hw->curGainQ15[1] = hw->gainQ15[1];
            CaihongAudLogKv("[VOL] restored", (ULONG)lv0, (ULONG)lv1, (ULONG)lm0, (ULONG)lm1);
        }
    }
    /* v1.2.7.0: 启动时立即读取一次注册表参数（SwapLR / EqPreset），随后由泵线程每 ~500ms 轮询 */
    poll_runtime_settings(hw);

    /* 1. Map MMIO */
    hw->gcc17   = map_io(PA_GCC + 0x17000ULL, 0x1000U);
    hw->gcc23   = map_io(PA_GCC + 0x23000ULL, 0x1000U);
    hw->gccVote = map_io(PA_GCC + 0x52000ULL, 0x1000U);
    hw->tlmm    = map_io(PA_TLMM, 0x100000U);
    hw->smmu    = map_io(PA_SMMU, SZ_SMMU);
    hw->se[0]   = map_io(PA_I2C_HUB_SE4, 0x4000U);
    hw->se[1]   = map_io(PA_I2C_HUB_SE7, 0x4000U);
    if (!hw->gcc17 || !hw->gcc23 || !hw->gccVote || !hw->tlmm || !hw->smmu || !hw->se[0] || !hw->se[1]) {
        CaihongAudLog("[ERR] MMIO map failed\r\n");
        CaihongAudHwDestroy(hw);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* 2. Allocate <4 GiB physically contiguous 128 KiB DMA buffer for ADSP.
     * Note: allocate an extra 128 KiB guard first if needed on hot-reload so we can
     * shift to an unmapped physical address if an older driver instance leaked a map. */
    PHYSICAL_ADDRESS lo = { .QuadPart = 0 }, hi = { .QuadPart = 0xFFFFFFFFULL }, bnd = { .QuadPart = 0 };
    hw->dmaVa = (uint8_t *)MmAllocateContiguousMemorySpecifyCache(DMA_TOTAL_BYTES, lo, hi, bnd, MmWriteCombined);
    if (!hw->dmaVa) {
        CaihongAudLog("[ERR] Contiguous DMA alloc failed\r\n");
        CaihongAudHwDestroy(hw);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(hw->dmaVa, DMA_TOTAL_BYTES);
    hw->dmaPa = (uint64_t)MmGetPhysicalAddress(hw->dmaVa).QuadPart;
    hw->dspAddr = hw->dmaPa | (1ULL << 32); /* stream index 1 (0x1001 & 0xF) */

    /* 3. Bypass Apps SMMU for 0x1001, 0x1081, 0x1061 */
    (void)setup_smmu(hw);

    /* 4. Configure TLMM pins: I2C Hub SE4 (72/73), SE7 (78/79), Secondary TDM (121..124) */
    const uint32_t i2cPins[4] = { 72U, 73U, 78U, 79U };
    for (int i = 0; i < 4; i++) wr32(hw->tlmm, i2cPins[i] * 0x1000U, (1U << 2) | 3U);
    const uint32_t tdmPins[4] = { 121U, 122U, 123U, 124U };
    for (int i = 0; i < 4; i++) wr32(hw->tlmm, tdmPins[i] * 0x1000U, (1U << 2) | (2U << 6) | ((tdmPins[i] == 124U) ? 1U : 0U));

    /* 5. Enable GCC QUP I2C Hub clocks @ 19.2 MHz */
    const uint32_t rcgs[2] = { 0x078U, 0x0CCU };
    for (int i = 0; i < 2; i++) {
        wr32(hw->gcc17, rcgs[i] + 4U, 0U);
        wr32(hw->gcc17, rcgs[i], rd32(hw->gcc17, rcgs[i]) | 1U);
        for (int t = 0; t < 1000 && (rd32(hw->gcc17, rcgs[i]) & 1U); t++) KeStallExecutionProcessor(5);
    }
    wr32(hw->gccVote, GCC_VOTE_OFF & 0xFFFU, rd32(hw->gccVote, GCC_VOTE_OFF & 0xFFFU) | GCC_VOTE_BITS);
    sleep_ms(2);

    /* 6. Init QUP I2C Hub SE4 & SE7 @ 400 kHz */
    for (int b = 0; b < 2; b++) {
        volatile uint8_t *se = hw->se[b];
        uint32_t proto = (rd32(se, 0x68U) >> 8) & 0xFFU;
        if (proto != 3U) { CaihongAudLogKv("[I2C] bad proto", (ULONG)b, proto, 0, 0); continue; }
        wr32(se, 0x28U, rd32(se, 0x28U) | 0x7FU);
        wr32(se, 0xE30U, rd32(se, 0xE30U) | 0x0FU);
        wr32(se, 0x24U, 0x7FU);
        wr32(se, 0x20U, 1U);
        wr32(se, 0xE18U, 0U);
        wr32(se, 0xE1CU, rd32(se, 0xE1CU) & ~(1U << 2));
        wr32(se, 0x258U, 0U);
        wr32(se, 0x260U, 0x0007F8FEU);
        wr32(se, 0x264U, 0x000FFEFEU);
        wr32(se, 0x284U, 0x0007F8FEU);
        wr32(se, 0x288U, 0x000FFEFEU);
        wr32(se, 0x48U, HUB_CLK_CFG);
        wr32(se, 0x278U, HUB_SCL_COUNTERS);
    }

    /* 7. Probe & initialize all 6 AW88261 smart amps (PID 0x2113) */
    AwIo io = { hw, aw_rd16, aw_wr16, aw_sleep };
    uint32_t found = 0;
    uint16_t ids[6] = {0};
    for (unsigned i = 0; i < 6U; i++) {
        if (caihong_aw_init(&io, i, &ids[i]) == 0) found |= (1U << i);
    }
    hw->ampsFound = found;
    CaihongAudLogKv("[AMP] AW88261 probe", found,
                    ((uint32_t)ids[0] << 16) | ids[1],
                    ((uint32_t)ids[2] << 16) | ids[3],
                    ((uint32_t)ids[4] << 16) | ids[5]);

    /* 8. Attach to QcomPower's ADSP Audio GLink callbacks */
    {
        UNICODE_STRING uc, ur; OBJECT_ATTRIBUTES oa;
        RtlInitUnicodeString(&uc, CAIHONG_ADSP_AUDIO_CTL_CB);
        InitializeObjectAttributes(&oa, &uc, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        (void)ExCreateCallback(&hw->ctlCb, &oa, TRUE, TRUE);
        RtlInitUnicodeString(&ur, CAIHONG_ADSP_AUDIO_RX_CB);
        InitializeObjectAttributes(&oa, &ur, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        if (NT_SUCCESS(ExCreateCallback(&hw->rxCb, &oa, TRUE, TRUE)) && hw->rxCb) {
            hw->rxReg = ExRegisterCallback(hw->rxCb, adsp_rx_callback, hw);
        }
    }

    uint32_t chUp = 0, spf = 0;
    BOOLEAN rdy = adsp_query_ready(hw, &chUp, &spf);
    CaihongAudLogKv("[ADSP] GLink bridge status", rdy ? 1U : 0U, chUp, spf, (uint32_t)hw->dmaPa);

    /* 9. Spawn background pump thread */
    HANDLE hTh = NULL;
    NTSTATUS st = PsCreateSystemThread(&hTh, THREAD_ALL_ACCESS, NULL, NULL, NULL, AudioPumpThread, hw);
    if (!NT_SUCCESS(st)) { CaihongAudHwDestroy(hw); return st; }
    (void)ObReferenceObjectByHandle(hTh, THREAD_ALL_ACCESS, NULL, KernelMode, &hw->workerObj, NULL);
    ZwClose(hTh);

    *OutHw = hw;
    return STATUS_SUCCESS;
}

VOID CaihongAudHwDestroy(CAIHONG_AUD_HW *Hw) {
    if (!Hw) return;
    __atomic_store_n(&Hw->stopping, 1, __ATOMIC_RELEASE);
    KeSetEvent(&Hw->stopEv, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Hw->ctrlEv, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Hw->rxEv,   IO_NO_INCREMENT, FALSE);
    if (Hw->workerObj) {
        KeWaitForSingleObject(Hw->workerObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Hw->workerObj);
        Hw->workerObj = NULL;
    }
    if (Hw->pumpTimer) {
        ExDeleteTimer(Hw->pumpTimer, TRUE, TRUE, NULL);
        Hw->pumpTimer = NULL;
    }
    if (Hw->rxReg)   ExUnregisterCallback(Hw->rxReg);
    if (Hw->rxCb)    ObDereferenceObject(Hw->rxCb);
    if (Hw->ctlCb)   ObDereferenceObject(Hw->ctlCb);
    if (Hw->dmaVa)   MmFreeContiguousMemorySpecifyCache(Hw->dmaVa, DMA_TOTAL_BYTES, MmWriteCombined);
    if (Hw->swrTx)   MmUnmapIoSpace((PVOID)Hw->swrTx, 0x10000U);
    if (Hw->txMacro) MmUnmapIoSpace((PVOID)Hw->txMacro, 0x1000U);
    if (Hw->vaMacro) MmUnmapIoSpace((PVOID)Hw->vaMacro, 0x1000U);
    if (Hw->lpiTlmm) MmUnmapIoSpace((PVOID)Hw->lpiTlmm, 0xF000U);
    if (Hw->se[1])   MmUnmapIoSpace((PVOID)Hw->se[1], 0x4000U);
    if (Hw->se[0])   MmUnmapIoSpace((PVOID)Hw->se[0], 0x4000U);
    if (Hw->smmu)    MmUnmapIoSpace((PVOID)Hw->smmu, SZ_SMMU);
    if (Hw->tlmm)    MmUnmapIoSpace((PVOID)Hw->tlmm, 0x100000U);
    if (Hw->gccVote) MmUnmapIoSpace((PVOID)Hw->gccVote, 0x1000U);
    if (Hw->gcc23)   MmUnmapIoSpace((PVOID)Hw->gcc23, 0x1000U);
    if (Hw->gcc17)   MmUnmapIoSpace((PVOID)Hw->gcc17, 0x1000U);
    ExFreePoolWithTag(Hw, CAIHONG_AUD_TAG);
}

NTSTATUS CaihongAudHwAttachRing(CAIHONG_AUD_HW *Hw, PVOID RingVa, ULONG RingSize, ULONG NotificationCount, ULONG *OutFifoBytes) {
    ULONG nCount = (NotificationCount >= 1U) ? NotificationCount : 2U;
    ULONG pBytes = RingSize / nCount;
    if (pBytes < PLAY_CHUNK_BYTES) pBytes = PLAY_CHUNK_BYTES;
    int64_t nowQpc = KeQueryPerformanceCounter(NULL).QuadPart;

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->ringLock);
    Hw->ringVa           = (uint8_t *)RingVa;
    Hw->ringSize         = RingSize;
    Hw->notifCount       = nCount;
    Hw->periodBytes      = pBytes;
    Hw->nextSubmitOff    = 0;
    Hw->completedBytes   = 0;
    Hw->lastReportedPlay = 0;
    Hw->lastDoneQpc      = nowQpc;
    caihong_dsp_reset(&Hw->dsp);
    KeReleaseSpinLock(&Hw->ringLock, irql);
    if (OutFifoBytes) *OutFifoBytes = CAIHONG_AUD_HW_FIFO_BYTES;
    CaihongAudLogKv("[RT] AttachRing", RingSize, nCount, pBytes, CAIHONG_AUD_HW_FIFO_BYTES);
    return STATUS_SUCCESS;
}

VOID CaihongAudHwDetachRing(CAIHONG_AUD_HW *Hw) {
    CaihongAudHwStopStream(Hw, TRUE);
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->ringLock);
    Hw->ringVa = NULL;
    Hw->ringSize = 0;
    Hw->periodBytes = 0;
    Hw->nextSubmitOff = 0;
    Hw->completedBytes = 0;
    Hw->lastReportedPlay = 0;
    Hw->notifEvCnt = 0;
    caihong_dsp_reset(&Hw->dsp);
    KeReleaseSpinLock(&Hw->ringLock, irql);
}

NTSTATUS CaihongAudHwStartStream(CAIHONG_AUD_HW *Hw) {
    /* v1.2.5.0: 新流/S0ix 恢复后首块直接采用已保存的当前音量与静音状态，避免旧增益残留 */
    for (int i = 0; i < 2; i++) {
        uint32_t g = __atomic_load_n(&Hw->muted[i], __ATOMIC_ACQUIRE)
                   ? 0U : __atomic_load_n(&Hw->gainQ15[i], __ATOMIC_ACQUIRE);
        Hw->curGainQ15[i] = g;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->ringLock);
    caihong_dsp_reset(&Hw->dsp);   /* v1.2.8.0: 新流从零态起步，首块由 512 采样斜坡淡入 */
    KeReleaseSpinLock(&Hw->ringLock, irql);
    __atomic_store_n(&Hw->wantRun, 1, __ATOMIC_RELEASE);
    KeSetEvent(&Hw->ctrlEv, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

VOID CaihongAudHwStopStream(CAIHONG_AUD_HW *Hw, BOOLEAN ResetPosition) {
    if (ResetPosition) __atomic_store_n(&Hw->resetPos, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&Hw->wantRun, 0, __ATOMIC_RELEASE);
    KeSetEvent(&Hw->ctrlEv, IO_NO_INCREMENT, FALSE);
    if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
        LARGE_INTEGER to; to.QuadPart = -10000LL * 1000LL;
        (void)KeWaitForSingleObject(&Hw->streamIdleEv, Executive, KernelMode, FALSE, &to);
    }
    if (ResetPosition) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->ringLock);
        Hw->completedBytes   = 0;
        Hw->lastReportedPlay = 0;
        Hw->nextSubmitOff    = 0;
        Hw->lastDoneQpc      = KeQueryPerformanceCounter(NULL).QuadPart;
        caihong_dsp_reset(&Hw->dsp);
        KeReleaseSpinLock(&Hw->ringLock, irql);
    }
}

VOID CaihongAudHwGetPosition(CAIHONG_AUD_HW *Hw, ULONGLONG *OutPlay, ULONGLONG *OutWrite) {
    BOOLEAN active = (__atomic_load_n(&Hw->wantRun, __ATOMIC_ACQUIRE) != 0);
    int64_t nowQpc = KeQueryPerformanceCounter(NULL).QuadPart;

    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->ringLock);
    uint64_t basePlay = Hw->completedBytes;
    int64_t  baseQpc  = Hw->lastDoneQpc;
    uint32_t ringSize = Hw->ringSize;
    uint64_t playPos  = basePlay;
    if (active) {
        uint64_t subBytes = 0ULL;
        if (nowQpc > baseQpc && Hw->qpcFreq > 0) {
            uint64_t dt = (uint64_t)(nowQpc - baseQpc);
            subBytes = (dt * (uint64_t)CAIHONG_AUD_AVG_BPS) / (uint64_t)Hw->qpcFreq;
            uint64_t cap = (uint64_t)(PLAY_CHUNK_BYTES - CAIHONG_AUD_BLOCK_ALIGN);
            if (subBytes > cap) subBytes = cap;
            subBytes &= ~(uint64_t)(CAIHONG_AUD_BLOCK_ALIGN - 1U);
        }
        playPos = basePlay + subBytes;
    }
    /* v1.2.3.0: 暂停(active==false)时也保证 PlayOffset 不低于上次已上报值，
     * 恢复正常播放时同样只允许前进，不回退。 */
    if (playPos < Hw->lastReportedPlay) {
        playPos = Hw->lastReportedPlay;
    } else {
        Hw->lastReportedPlay = playPos;
    }
    KeReleaseSpinLock(&Hw->ringLock, irql);

    /* IMiniportWaveRTStream::GetPosition MUST return cyclic offsets in [0, ringSize) */
    if (ringSize > 0U) {
        ULONGLONG playOff  = (playPos % (ULONGLONG)ringSize) & ~3ULL;
        ULONGLONG writeOff = active ? (((playOff + (ULONGLONG)CAIHONG_AUD_HW_FIFO_BYTES) % (ULONGLONG)ringSize) & ~3ULL) : playOff;
        *OutPlay  = playOff;
        *OutWrite = writeOff;
    } else {
        *OutPlay  = playPos;
        *OutWrite = active ? (playPos + (ULONGLONG)CAIHONG_AUD_HW_FIFO_BYTES) : playPos;
    }
}

NTSTATUS CaihongAudHwRegisterEvent(CAIHONG_AUD_HW *Hw, PKEVENT Event) {
    if (!Event) return STATUS_INVALID_PARAMETER;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->ringLock);
    for (uint32_t i = 0; i < Hw->notifEvCnt; i++) {
        if (Hw->notifEvs[i] == Event) { KeReleaseSpinLock(&Hw->ringLock, irql); return STATUS_SUCCESS; }
    }
    if (Hw->notifEvCnt < MAX_NOTIFY_EV) Hw->notifEvs[Hw->notifEvCnt++] = Event;
    KeReleaseSpinLock(&Hw->ringLock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS CaihongAudHwUnregisterEvent(CAIHONG_AUD_HW *Hw, PKEVENT Event) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->ringLock);
    for (uint32_t i = 0; i < Hw->notifEvCnt; i++) {
        if (Hw->notifEvs[i] == Event) {
            for (uint32_t j = i + 1U; j < Hw->notifEvCnt; j++) Hw->notifEvs[j - 1U] = Hw->notifEvs[j];
            Hw->notifEvCnt--;
            break;
        }
    }
    KeReleaseSpinLock(&Hw->ringLock, irql);
    return STATUS_SUCCESS;
}

LONG CaihongAudHwGetVolume(CAIHONG_AUD_HW *Hw, LONG Channel) {
    if (!Hw) return CAIHONG_VOL_DEFAULT_FIXED;
    if (Channel == 1) return __atomic_load_n(&Hw->volDb[1], __ATOMIC_ACQUIRE);
    return __atomic_load_n(&Hw->volDb[0], __ATOMIC_ACQUIRE);
}
VOID CaihongAudHwSetVolume(CAIHONG_AUD_HW *Hw, LONG Channel, LONG LevelFixedDb) {
    if (!Hw) return;
    if (LevelFixedDb < CAIHONG_VOL_MIN_DB_FIXED) LevelFixedDb = CAIHONG_VOL_MIN_DB_FIXED;
    if (LevelFixedDb > CAIHONG_VOL_MAX_DB_FIXED) LevelFixedDb = CAIHONG_VOL_MAX_DB_FIXED;
    uint32_t q15 = db_fixed_to_q15(LevelFixedDb);
    /* v1.2.5.0: 0/1 为左右声道，其余（-1 或任何主通道哨兵值）统一视作主通道同时作用于双声道 */
    if (Channel != 1) {
        __atomic_store_n(&Hw->volDb[0], LevelFixedDb, __ATOMIC_RELEASE);
        __atomic_store_n(&Hw->gainQ15[0], q15, __ATOMIC_RELEASE);
    }
    if (Channel != 0) {
        __atomic_store_n(&Hw->volDb[1], LevelFixedDb, __ATOMIC_RELEASE);
        __atomic_store_n(&Hw->gainQ15[1], q15, __ATOMIC_RELEASE);
    }
    LONG v0 = __atomic_load_n(&Hw->volDb[0], __ATOMIC_ACQUIRE);
    LONG v1 = __atomic_load_n(&Hw->volDb[1], __ATOMIC_ACQUIRE);
    static volatile LONG lastLogMs = -100000;
    uint32_t now = (uint32_t)now_ms();
    if ((LONG)(now - (uint32_t)lastLogMs) >= 250 || lastLogMs < 0) {
        lastLogMs = (LONG)now;
        CaihongAudLogKv("[VOL] set", (ULONG)Channel, (ULONG)LevelFixedDb, q15, 0);
        vol_state_save(v0, v1,
                       __atomic_load_n(&Hw->muted[0], __ATOMIC_ACQUIRE),
                       __atomic_load_n(&Hw->muted[1], __ATOMIC_ACQUIRE));
    }
}
BOOLEAN CaihongAudHwGetMute(CAIHONG_AUD_HW *Hw, LONG Channel) {
    if (!Hw) return FALSE;
    if (Channel == 1) return __atomic_load_n(&Hw->muted[1], __ATOMIC_ACQUIRE) != 0;
    return __atomic_load_n(&Hw->muted[0], __ATOMIC_ACQUIRE) != 0;
}
VOID CaihongAudHwSetMute(CAIHONG_AUD_HW *Hw, LONG Channel, BOOLEAN Muted) {
    if (!Hw) return;
    LONG v = Muted ? 1 : 0;
    if (Channel != 1) __atomic_store_n(&Hw->muted[0], v, __ATOMIC_RELEASE);
    if (Channel != 0) __atomic_store_n(&Hw->muted[1], v, __ATOMIC_RELEASE);
    CaihongAudLogKv("[MUTE] set", (ULONG)Channel, (ULONG)v, 0, 0);
    vol_state_save(__atomic_load_n(&Hw->volDb[0], __ATOMIC_ACQUIRE),
                   __atomic_load_n(&Hw->volDb[1], __ATOMIC_ACQUIRE),
                   __atomic_load_n(&Hw->muted[0], __ATOMIC_ACQUIRE),
                   __atomic_load_n(&Hw->muted[1], __ATOMIC_ACQUIRE));
}

/* ---- Built-in Dual-Mic Stereo Array Capture Controls ---- */
NTSTATUS CaihongAudHwCapAttachRing(CAIHONG_AUD_HW *Hw, PVOID RingVa, ULONG RingSize, ULONG NotificationCount, ULONG *OutFifoBytes) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->capRingLock);
    Hw->capRingVa = (uint8_t *)RingVa;
    Hw->capRingSize = RingSize;
    Hw->capNotifCount = NotificationCount;
    Hw->capWritePos = 0;
    Hw->capReadPos = 0;
    KeReleaseSpinLock(&Hw->capRingLock, irql);
    if (OutFifoBytes) *OutFifoBytes = CAIHONG_AUD_HW_FIFO_BYTES;
    return STATUS_SUCCESS;
}

VOID CaihongAudHwCapDetachRing(CAIHONG_AUD_HW *Hw) {
    CaihongAudHwCapStopStream(Hw, TRUE);
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->capRingLock);
    Hw->capRingVa = NULL;
    Hw->capRingSize = 0;
    Hw->capNotifEvCnt = 0;
    KeReleaseSpinLock(&Hw->capRingLock, irql);
}

NTSTATUS CaihongAudHwCapStartStream(CAIHONG_AUD_HW *Hw) {
    __atomic_store_n(&Hw->wantCap, 1, __ATOMIC_RELEASE);
    KeSetEvent(&Hw->ctrlEv, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

VOID CaihongAudHwCapStopStream(CAIHONG_AUD_HW *Hw, BOOLEAN ResetPosition) {
    if (ResetPosition) __atomic_store_n(&Hw->capResetPos, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&Hw->wantCap, 0, __ATOMIC_RELEASE);
    KeSetEvent(&Hw->ctrlEv, IO_NO_INCREMENT, FALSE);
    if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
        LARGE_INTEGER to; to.QuadPart = -10000LL * 1000LL;
        (void)KeWaitForSingleObject(&Hw->capIdleEv, Executive, KernelMode, FALSE, &to);
    }
    if (ResetPosition) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->capRingLock);
        Hw->capWritePos = 0;
        Hw->capReadPos  = 0;
        KeReleaseSpinLock(&Hw->capRingLock, irql);
    }
}

VOID CaihongAudHwCapGetPosition(CAIHONG_AUD_HW *Hw, ULONGLONG *OutWrite, ULONGLONG *OutRead) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->capRingLock);
    uint64_t w = Hw->capWritePos;
    uint64_t r = Hw->capReadPos;
    uint32_t sz = Hw->capRingSize;
    KeReleaseSpinLock(&Hw->capRingLock, irql);
    if (sz > 0U) {
        *OutWrite = (w % (ULONGLONG)sz) & ~3ULL;
        *OutRead  = (r % (ULONGLONG)sz) & ~3ULL;
    } else {
        *OutWrite = w;
        *OutRead  = r;
    }
}

NTSTATUS CaihongAudHwCapRegisterEvent(CAIHONG_AUD_HW *Hw, PKEVENT Event) {
    if (!Event) return STATUS_INVALID_PARAMETER;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->capRingLock);
    for (uint32_t i = 0; i < Hw->capNotifEvCnt; i++) {
        if (Hw->capNotifEvs[i] == Event) { KeReleaseSpinLock(&Hw->capRingLock, irql); return STATUS_SUCCESS; }
    }
    if (Hw->capNotifEvCnt < MAX_NOTIFY_EV) Hw->capNotifEvs[Hw->capNotifEvCnt++] = Event;
    KeReleaseSpinLock(&Hw->capRingLock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS CaihongAudHwCapUnregisterEvent(CAIHONG_AUD_HW *Hw, PKEVENT Event) {
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&Hw->capRingLock);
    for (uint32_t i = 0; i < Hw->capNotifEvCnt; i++) {
        if (Hw->capNotifEvs[i] == Event) {
            for (uint32_t j = i + 1U; j < Hw->capNotifEvCnt; j++) Hw->capNotifEvs[j - 1U] = Hw->capNotifEvs[j];
            Hw->capNotifEvCnt--;
            break;
        }
    }
    KeReleaseSpinLock(&Hw->capRingLock, irql);
    return STATUS_SUCCESS;
}

LONG CaihongAudHwCapGetVolume(CAIHONG_AUD_HW *Hw, LONG Channel) {
    if (!Hw) return 0;
    if (Channel == 1) return __atomic_load_n(&Hw->capVolDb[1], __ATOMIC_ACQUIRE);
    return __atomic_load_n(&Hw->capVolDb[0], __ATOMIC_ACQUIRE);
}
VOID CaihongAudHwCapSetVolume(CAIHONG_AUD_HW *Hw, LONG Channel, LONG LevelFixedDb) {
    if (!Hw) return;
    if (LevelFixedDb < CAIHONG_VOL_MIN_DB_FIXED) LevelFixedDb = CAIHONG_VOL_MIN_DB_FIXED;
    if (LevelFixedDb > CAIHONG_VOL_MAX_DB_FIXED) LevelFixedDb = CAIHONG_VOL_MAX_DB_FIXED;
    uint32_t q15 = db_fixed_to_q15(LevelFixedDb);
    if (Channel == -1 || Channel == 0) {
        __atomic_store_n(&Hw->capVolDb[0], LevelFixedDb, __ATOMIC_RELEASE);
        __atomic_store_n(&Hw->capGainQ15[0], q15, __ATOMIC_RELEASE);
    }
    if (Channel == -1 || Channel == 1) {
        __atomic_store_n(&Hw->capVolDb[1], LevelFixedDb, __ATOMIC_RELEASE);
        __atomic_store_n(&Hw->capGainQ15[1], q15, __ATOMIC_RELEASE);
    }
}
BOOLEAN CaihongAudHwCapGetMute(CAIHONG_AUD_HW *Hw, LONG Channel) {
    if (!Hw) return FALSE;
    if (Channel == 1) return __atomic_load_n(&Hw->capMuted[1], __ATOMIC_ACQUIRE) != 0;
    return __atomic_load_n(&Hw->capMuted[0], __ATOMIC_ACQUIRE) != 0;
}
VOID CaihongAudHwCapSetMute(CAIHONG_AUD_HW *Hw, LONG Channel, BOOLEAN Muted) {
    if (!Hw) return;
    LONG v = Muted ? 1 : 0;
    if (Channel == -1 || Channel == 0) __atomic_store_n(&Hw->capMuted[0], v, __ATOMIC_RELEASE);
    if (Channel == -1 || Channel == 1) __atomic_store_n(&Hw->capMuted[1], v, __ATOMIC_RELEASE);
}
