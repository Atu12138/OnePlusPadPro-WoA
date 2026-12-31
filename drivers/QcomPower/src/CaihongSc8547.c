/*
 * CaihongSc8547.c - OPD2404 (SM8650) Dual SC8547A I2C safety init for
 * Windows 11 ARM64 kernel drivers.
 *
 * Ported from refs/UniXNU-caihong/package/PadSc8547.cpp and uses the same
 * QUPv3 GENI I2C Hub 400 kHz sequence proven on OPD2404 Windows in
 * drivers/CaihongAudio/src/CaihongAudHw.c.
 *
 * Hardware map:
 *   GCC       = 0x00100000  (RCG S2 +0x17040, RCG S0 +0x17008,
 *                            votes +0x52008 bits 7/8/10/12, halts 0x23000/4, 0x1703c/4)
 *   TLMM      = 0x0f100000  (master gpio68 SDA / gpio69 SCL, slave gpio64 SDA / gpio65 SCL)
 *   Master    = SE2 0x00988000, Slave = SE0 0x00980000, both @ 0x6F
 *
 * SAFETY: VOOCPHY is NEVER enabled (0x2B stays 0x00 and is verified by readback).
 */
#include <stdint.h>
#include <stddef.h>
#include "CaihongSc8547.h"

typedef int32_t  NTSTATUS;
typedef uint8_t  UCHAR, BOOLEAN;
typedef uint32_t ULONG;
typedef uint64_t ULONG_PTR, SIZE_T;
typedef void     VOID, *PVOID;
typedef struct { int64_t QuadPart; } PHYSICAL_ADDRESS;

#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)

__declspec(dllimport) PVOID MmMapIoSpace(PHYSICAL_ADDRESS PhysicalAddress, SIZE_T NumberOfBytes, ULONG CacheType);
__declspec(dllimport) VOID  MmUnmapIoSpace(PVOID BaseAddress, SIZE_T NumberOfBytes);
__declspec(dllimport) VOID  KeStallExecutionProcessor(ULONG MicroSeconds);

#define MmNonCached 0U

/* SM8650 OPD2404 dual SC8547A hardware constants */
#define PA_GCC                0x00100000ULL
#define PA_TLMM               0x0f100000ULL
#define PA_SE_MASTER          0x00988000ULL /* QUPV3 I2C Hub SE2 */
#define PA_SE_SLAVE           0x00980000ULL /* QUPV3 I2C Hub SE0 */
#define SZ_SE                 0x4000U
#define SZ_GCC_PAGE           0x1000U
#define SZ_TLMM               0x100000U
#define SC8547_ADDR           0x6fU

#define GCC_VOTE_OFF          0x52008U
#define GCC_VOTE_BITS         ((1U << 7) | (1U << 8) | (1U << 10) | (1U << 12))
#define HUB_CLK_CFG           ((2U << 4) | 1U)                      /* 0x21: 19.2 MHz -> ~400 kHz */
#define HUB_SCL_COUNTERS      ((7U << 20) | (10U << 10) | 24U)      /* 0x00702818 */

/* GENI SE register offsets (same as sm8550_geni.h / CaihongAudHw.c) */
#define GENI_FW_REVISION      0x0068U
#define GENI_FORCE_DEFAULT    0x0020U
#define GENI_OUTPUT_CTRL      0x0024U
#define GENI_CGC_CTRL         0x0028U
#define GENI_SER_M_CLK_CFG    0x0048U
#define GENI_M_CMD0           0x0600U
#define GENI_M_CMD_CTRL       0x0604U
#define GENI_M_IRQ_STATUS     0x0610U
#define GENI_M_IRQ_CLEAR      0x0618U
#define GENI_TX_FIFOn         0x0700U
#define GENI_RX_FIFOn         0x0780U
#define GENI_RX_FIFO_STATUS   0x0804U
#define SE_I2C_TX_TRANS_LEN   0x026CU
#define SE_I2C_RX_TRANS_LEN   0x0270U
#define SE_I2C_SCL_COUNTERS   0x0278U
#define GENI_PROTO_I2C        3U
#define I2C_WRITE_OPCODE      (1U << 27)
#define I2C_READ_OPCODE       (2U << 27)
#define I2C_SLV_ADDR_SHFT     9U
#define I2C_STOP_STRETCH      (1U << 2)

typedef struct {
    volatile uint8_t *gcc17;    /* 0x00117000, 0x1000 */
    volatile uint8_t *gcc23;    /* 0x00123000, 0x1000 */
    volatile uint8_t *gccVote;  /* 0x00152000, 0x1000 */
    volatile uint8_t *tlmm;     /* 0x0f100000, 0x100000 */
    volatile uint8_t *se[2];    /* [0]=Master SE2, [1]=Slave SE0 (0x4000 each) */
    int               hw_mapped;
    int               initialized;
    int               ready;
    int               present[2];
    uint8_t           devId[2];
    uint8_t           reg02[2];
    uint8_t           reg04[2];
    uint8_t           reg07[2];
    uint8_t           reg09[2];
    uint8_t           reg11[2];
    uint8_t           reg2b[2];
    uint32_t          pdqcCalls;
    uint32_t          i2cFail;
    int32_t           stage;
} SC8547_CTX;

static SC8547_CTX g_sc;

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

static void sc_nop(unsigned count) {
    for (unsigned i = 0; i < count; i++) __asm__ volatile("nop" ::: "memory");
}

static PVOID map_phys(uint64_t pa, uint32_t size) {
    PHYSICAL_ADDRESS p;
    p.QuadPart = (int64_t)pa;
    return MmMapIoSpace(p, (SIZE_T)size, MmNonCached);
}

static void geni_abort(volatile uint8_t *se) {
    wr32(se, GENI_M_CMD_CTRL, (1U << 2)); /* CANCEL */
    for (int i = 0; i < 200; i++) {
        uint32_t st = rd32(se, GENI_M_IRQ_STATUS);
        if (st & (1U << 4)) { wr32(se, GENI_M_IRQ_CLEAR, st); return; }
    }
    wr32(se, GENI_M_CMD_CTRL, (1U << 1)); /* ABORT */
    for (int i = 0; i < 200; i++) {
        uint32_t st = rd32(se, GENI_M_IRQ_STATUS);
        if (st & (1U << 5)) { wr32(se, GENI_M_IRQ_CLEAR, st); return; }
    }
}

static int geni_i2c_tx(volatile uint8_t *se, uint8_t addr7, const uint8_t *buf, uint32_t len, uint32_t flags) {
    wr32(se, GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
    wr32(se, SE_I2C_TX_TRANS_LEN, len);
    wr32(se, GENI_M_CMD0, I2C_WRITE_OPCODE | ((uint32_t)(addr7 & 0x7FU) << I2C_SLV_ADDR_SHFT) | flags);
    uint32_t w = 0;
    for (uint32_t b = 0; b < len && b < 4U; b++) w |= ((uint32_t)buf[b]) << (8U * b);
    wr32(se, GENI_TX_FIFOn, w);
    for (int t = 0; t < 2000; t++) {
        uint32_t st = rd32(se, GENI_M_IRQ_STATUS);
        if (st & ((1U << 1) | (1U << 2) | (1U << 3) | (0x3FU << 9))) {
            wr32(se, GENI_M_IRQ_CLEAR, st);
            geni_abort(se);
            return -1;
        }
        if (st & 1U) { wr32(se, GENI_M_IRQ_CLEAR, st); return 0; }
        KeStallExecutionProcessor(10);
    }
    geni_abort(se);
    return -2;
}

static int geni_i2c_rx(volatile uint8_t *se, uint8_t addr7, uint8_t *buf, uint32_t len) {
    wr32(se, GENI_M_IRQ_CLEAR, 0xFFFFFFFFU);
    wr32(se, SE_I2C_RX_TRANS_LEN, len);
    wr32(se, GENI_M_CMD0, I2C_READ_OPCODE | ((uint32_t)(addr7 & 0x7FU) << I2C_SLV_ADDR_SHFT));
    uint32_t got = 0;
    for (int t = 0; t < 2000; t++) {
        uint32_t rw = rd32(se, GENI_RX_FIFO_STATUS) & 0x01FFFFFFU;
        while (rw > 0U && got < len) {
            uint32_t w = rd32(se, GENI_RX_FIFOn);
            for (uint32_t b = 0; b < 4U && got < len; b++) buf[got++] = (uint8_t)((w >> (8U * b)) & 0xFFU);
            rw--;
        }
        uint32_t st = rd32(se, GENI_M_IRQ_STATUS);
        if (st & ((1U << 1) | (1U << 2) | (1U << 3) | (0x3FU << 9))) {
            wr32(se, GENI_M_IRQ_CLEAR, st);
            geni_abort(se);
            return -1;
        }
        if ((st & 1U) && got >= len) { wr32(se, GENI_M_IRQ_CLEAR, st); return 0; }
        KeStallExecutionProcessor(10);
    }
    geni_abort(se);
    return -2;
}

static int sc_write_reg(unsigned idx, uint8_t reg, uint8_t val) {
    if (idx >= 2U || !g_sc.se[idx]) return -1;
    uint8_t tx[2] = { reg, val };
    if (geni_i2c_tx(g_sc.se[idx], SC8547_ADDR, tx, 2U, 0U) != 0) {
        g_sc.i2cFail++;
        return -1;
    }
    return 0;
}

static int sc_read_reg(unsigned idx, uint8_t reg, uint8_t *out) {
    if (idx >= 2U || !g_sc.se[idx] || !out) return -1;
    uint8_t tx = reg, rx = 0U;
    if (geni_i2c_tx(g_sc.se[idx], SC8547_ADDR, &tx, 1U, I2C_STOP_STRETCH) != 0) {
        g_sc.i2cFail++;
        return -1;
    }
    if (geni_i2c_rx(g_sc.se[idx], SC8547_ADDR, &rx, 1U) != 0) {
        g_sc.i2cFail++;
        return -1;
    }
    *out = rx;
    return 0;
}

static int refresh_regs(unsigned idx) {
    uint8_t v = 0U;
    int ok = 1;
    if (!g_sc.present[idx]) return 0;
    if (sc_read_reg(idx, 0x02U, &v) == 0) g_sc.reg02[idx] = v; else ok = 0;
    if (sc_read_reg(idx, 0x04U, &v) == 0) g_sc.reg04[idx] = v; else ok = 0;
    if (sc_read_reg(idx, 0x07U, &v) == 0) g_sc.reg07[idx] = v; else ok = 0;
    if (sc_read_reg(idx, 0x09U, &v) == 0) g_sc.reg09[idx] = v; else ok = 0;
    if (sc_read_reg(idx, 0x11U, &v) == 0) g_sc.reg11[idx] = v; else ok = 0;
    if (sc_read_reg(idx, 0x2BU, &v) == 0) g_sc.reg2b[idx] = v; else ok = 0;
    return ok;
}

static int verify_both(void) {
    if (!g_sc.present[0] || !g_sc.present[1]) return 0;
    if (!refresh_regs(0) || !refresh_regs(1)) return 0;
    /* Read back and verify every PDQC safe register on BOTH Master and Slave.
     * Master: reg07 = 0x04, reg09 = 0x10.
     * Slave:  reg07 = 0x05, reg09 = 0x00.
     * Common: reg02 = 0x01, reg04 = 0x36, reg11 = 0x00, reg2B = 0x00 (VOOCPHY OFF). */
    if (g_sc.reg02[0] != 0x01U || g_sc.reg04[0] != 0x36U ||
        g_sc.reg07[0] != 0x04U || g_sc.reg09[0] != 0x10U ||
        g_sc.reg11[0] != 0x00U || g_sc.reg2b[0] != 0x00U) return 0;
    if (g_sc.reg02[1] != 0x01U || g_sc.reg04[1] != 0x36U ||
        g_sc.reg07[1] != 0x05U || g_sc.reg09[1] != 0x00U ||
        g_sc.reg11[1] != 0x00U || g_sc.reg2b[1] != 0x00U) return 0;
    return 1;
}

static int apply_pdqc_locked(void) {
    g_sc.pdqcCalls++;
    if (!g_sc.present[0] || !g_sc.present[1]) {
        g_sc.ready = 0;
        g_sc.stage = 12;
        return 0;
    }
    /* Master SC8547A: oplus_chg_v2.ko sc8547_voocphy_hw_setting(SETTING_REASON_PDQC) */
    int ok0 = (sc_write_reg(0U, 0x00U, 0x2EU) == 0) &&
              (sc_write_reg(0U, 0x04U, 0x36U) == 0) &&
              (sc_write_reg(0U, 0x02U, 0x01U) == 0) &&
              (sc_write_reg(0U, 0x07U, 0x04U) == 0) &&
              (sc_write_reg(0U, 0x09U, 0x10U) == 0) &&
              (sc_write_reg(0U, 0x11U, 0x00U) == 0) &&
              (sc_write_reg(0U, 0x2BU, 0x00U) == 0);
    /* Slave SC8547A: oplus_chg_v2.ko sc8547_slave_hw_setting(SETTING_REASON_PDQC) */
    int ok1 = (sc_write_reg(1U, 0x02U, 0x01U) == 0) &&
              (sc_write_reg(1U, 0x04U, 0x36U) == 0) &&
              (sc_write_reg(1U, 0x07U, 0x05U) == 0) &&
              (sc_write_reg(1U, 0x09U, 0x00U) == 0) &&
              (sc_write_reg(1U, 0x11U, 0x00U) == 0) &&
              (sc_write_reg(1U, 0x2BU, 0x00U) == 0);
    if (!ok0 || !ok1) {
        g_sc.ready = 0;
        g_sc.stage = 21;
        return 0;
    }
    if (!verify_both()) {
        g_sc.ready = 0;
        g_sc.stage = 22;
        return 0;
    }
    g_sc.ready = 1;
    g_sc.stage = 4;
    return 1;
}

static int setup_pins(void) {
    /* Master SE2: gpio68 (SDA), gpio69 (SCL); Slave SE0: gpio64 (SDA), gpio65 (SCL).
     * Stock FDT: function mux 1 (bit 2), 2mA drive, internal pull-up (3). */
    static const uint32_t i2cPins[4] = { 68U, 69U, 64U, 65U };
    if (!g_sc.tlmm) {
        g_sc.tlmm = (volatile uint8_t *)map_phys(PA_TLMM, SZ_TLMM);
        if (!g_sc.tlmm) return 0;
    }
    for (unsigned i = 0; i < 4U; i++) {
        wr32(g_sc.tlmm, i2cPins[i] * 0x1000U, (1U << 2) | 3U);
    }
    return 1;
}

static int setup_clocks(void) {
    if (!g_sc.gcc17) {
        g_sc.gcc17 = (volatile uint8_t *)map_phys(PA_GCC + 0x17000ULL, SZ_GCC_PAGE);
        if (!g_sc.gcc17) return 0;
    }
    if (!g_sc.gcc23) {
        g_sc.gcc23 = (volatile uint8_t *)map_phys(PA_GCC + 0x23000ULL, SZ_GCC_PAGE);
        if (!g_sc.gcc23) return 0;
    }
    if (!g_sc.gccVote) {
        g_sc.gccVote = (volatile uint8_t *)map_phys(PA_GCC + 0x52000ULL, SZ_GCC_PAGE);
        if (!g_sc.gccVote) return 0;
    }

    /* Enable QUP I2C Hub RCG S2 (0x17040) and S0 (0x17008) @ 19.2 MHz BI_TCXO */
    static const uint32_t rcgs[2] = { 0x17040U, 0x17008U };
    for (unsigned i = 0; i < 2U; i++) {
        uint32_t off = rcgs[i] & 0xFFFU;
        wr32(g_sc.gcc17, off + 4U, 0U);
        wr32(g_sc.gcc17, off, rd32(g_sc.gcc17, off) | 1U);
        for (unsigned t = 0; t < 1000U && (rd32(g_sc.gcc17, off) & 1U); t++) {
            KeStallExecutionProcessor(5);
        }
    }

    /* Set QUPV3 I2C hub votes: AHB (7), CORE (8), S0 (10), S2 (12) */
    {
        uint32_t off = GCC_VOTE_OFF & 0xFFFU;
        wr32(g_sc.gccVote, off, rd32(g_sc.gccVote, off) | GCC_VOTE_BITS);
    }

    /* Wait up to ~20 ms for I2C hub halt blocks to release (do not hard-fail; probe verifies). */
    static const uint32_t halts[4] = { 0x23000U, 0x23004U, 0x1703CU, 0x17004U };
    for (unsigned i = 0; i < 2000U; i++) {
        int ok = 1;
        for (unsigned h = 0; h < 4U; h++) {
            volatile uint8_t *page = ((halts[h] >> 12) == 0x23U) ? g_sc.gcc23 : g_sc.gcc17;
            uint32_t v = rd32(page, halts[h] & 0xFFFU);
            if ((v & (1U << 31)) && !(v & 2U)) { ok = 0; break; }
        }
        if (ok) break;
        KeStallExecutionProcessor(10);
    }
    sc_nop(120U);
    return 1;
}

static int setup_bus(unsigned b) {
    static const uint64_t kSe[2] = { PA_SE_MASTER, PA_SE_SLAVE };
    if (b >= 2U) return 0;
    if (!g_sc.se[b]) {
        g_sc.se[b] = (volatile uint8_t *)map_phys(kSe[b], SZ_SE);
        if (!g_sc.se[b]) return 0;
    }
    uint32_t proto = (rd32(g_sc.se[b], GENI_FW_REVISION) >> 8) & 0xFFU;
    if (proto != GENI_PROTO_I2C) return 0;

    wr32(g_sc.se[b], GENI_CGC_CTRL, rd32(g_sc.se[b], GENI_CGC_CTRL) | 0x7FU);
    wr32(g_sc.se[b], 0x0E30U, rd32(g_sc.se[b], 0x0E30U) | 0x0FU);
    wr32(g_sc.se[b], GENI_OUTPUT_CTRL, 0x7FU);
    wr32(g_sc.se[b], GENI_FORCE_DEFAULT, 1U);
    wr32(g_sc.se[b], 0x0E18U, 0U);
    wr32(g_sc.se[b], 0x0E1CU, rd32(g_sc.se[b], 0x0E1CU) & ~(1U << 2));
    /* Standard 4-byte FIFO packing (proven in CaihongAudHw.c) */
    wr32(g_sc.se[b], 0x0258U, 0U);
    wr32(g_sc.se[b], 0x0260U, 0x0007F8FEU);
    wr32(g_sc.se[b], 0x0264U, 0x000FFEFEU);
    wr32(g_sc.se[b], 0x0284U, 0x0007F8FEU);
    wr32(g_sc.se[b], 0x0288U, 0x000FFEFEU);
    wr32(g_sc.se[b], GENI_SER_M_CLK_CFG, HUB_CLK_CFG);
    wr32(g_sc.se[b], SE_I2C_SCL_COUNTERS, HUB_SCL_COUNTERS);
    return 1;
}

static int ensure_hw(void) {
    if (g_sc.hw_mapped) return 1;
    g_sc.stage = 1;
    if (!setup_clocks()) { g_sc.stage = -1; return 0; }
    if (!setup_pins())   { g_sc.stage = -2; return 0; }
    int buses = 0;
    for (unsigned b = 0; b < 2U; b++) {
        if (setup_bus(b)) buses++;
    }
    if (buses != 2) { g_sc.stage = -3; return 0; }
    g_sc.hw_mapped = 1;
    return 1;
}

int CaihongSc8547Init(void) {
    if (g_sc.initialized) return g_sc.ready;
    g_sc.initialized = 1;
    g_sc.present[0] = g_sc.present[1] = 0;

    if (!ensure_hw()) {
        g_sc.ready = 0;
        return 0;
    }

    g_sc.stage = 3;
    for (unsigned i = 0; i < 2U; i++) {
        uint8_t id = 0U;
        if (sc_read_reg(i, 0x31U, &id) == 0) {
            g_sc.present[i] = 1;
            g_sc.devId[i] = id;
            refresh_regs(i);
        }
    }
    if (!g_sc.present[0] || !g_sc.present[1]) {
        g_sc.ready = 0;
        g_sc.stage = 11;
        return 0;
    }

    /* Apply PDQC OVP/OCP/VOOCPHY-OFF safe registers and readback verify BOTH. */
    return apply_pdqc_locked();
}

int CaihongSc8547ApplyPdqc(void) {
    if (!ensure_hw()) return 0;
    /* Re-probe any side that was not present at boot (e.g. VBUS power-up timing). */
    for (unsigned i = 0; i < 2U; i++) {
        if (!g_sc.present[i]) {
            uint8_t id = 0U;
            if (sc_read_reg(i, 0x31U, &id) == 0) {
                g_sc.present[i] = 1;
                g_sc.devId[i] = id;
                refresh_regs(i);
            }
        }
    }
    return apply_pdqc_locked();
}

int CaihongSc8547Ready(void) {
    return g_sc.ready;
}

void CaihongSc8547GetState(CAIHONG_SC8547_STATE *out) {
    if (!out) return;
    out->Ready = g_sc.ready ? 1U : 0U;
    out->PdqcCalls = g_sc.pdqcCalls;
    out->I2cFail = g_sc.i2cFail;
    out->Stage = g_sc.stage;
    for (unsigned i = 0; i < 2U; i++) {
        out->Present[i] = g_sc.present[i] ? 1U : 0U;
        out->DevId[i] = g_sc.devId[i];
        out->Reg02[i] = g_sc.reg02[i];
        out->Reg04[i] = g_sc.reg04[i];
        out->Reg07[i] = g_sc.reg07[i];
        out->Reg09[i] = g_sc.reg09[i];
        out->Reg11[i] = g_sc.reg11[i];
        out->Reg2B[i] = g_sc.reg2b[i];
    }
}

static unsigned sc_append_u(unsigned n, char *out, unsigned p, size_t room) {
    char tmp[12];
    unsigned k = 0U;
    if (n == 0U) { tmp[k++] = '0'; }
    else {
        while (n > 0U && k < sizeof(tmp)) { tmp[k++] = (char)('0' + (n % 10U)); n /= 10U; }
    }
    while (k > 0U && p + 1U < room) out[p++] = tmp[--k];
    return p;
}

static unsigned sc_append_hex8(unsigned v, char *out, unsigned p, size_t room) {
    static const char hx[] = "0123456789abcdef";
    if (p + 2U < room) { out[p++] = '0'; out[p++] = 'x'; }
    for (int s = 4; s >= 0; s -= 4) {
        if (p + 1U < room) out[p++] = hx[(v >> s) & 0xFU];
    }
    return p;
}

static unsigned sc_append_str(const char *s, char *out, unsigned p, size_t room) {
    while (*s && p + 1U < room) out[p++] = *s++;
    return p;
}

unsigned CaihongSc8547Report(char *out, size_t room) {
    if (!out || room == 0U) return 0U;
    unsigned p = 0U;
    p = sc_append_str("sc8547: st=", out, p, room);
    if (g_sc.stage < 0) {
        if (p + 1U < room) out[p++] = '-';
        p = sc_append_u((unsigned)(-g_sc.stage), out, p, room);
    } else {
        p = sc_append_u((unsigned)g_sc.stage, out, p, room);
    }
    p = sc_append_str(" m=", out, p, room);
    p = sc_append_u(g_sc.present[0] ? 1U : 0U, out, p, room);
    p = sc_append_str("(id=", out, p, room);
    p = sc_append_hex8(g_sc.devId[0], out, p, room);
    p = sc_append_str(",r04=", out, p, room);
    p = sc_append_hex8(g_sc.reg04[0], out, p, room);
    p = sc_append_str(",r07=", out, p, room);
    p = sc_append_hex8(g_sc.reg07[0], out, p, room);
    p = sc_append_str(",r2b=", out, p, room);
    p = sc_append_hex8(g_sc.reg2b[0], out, p, room);
    p = sc_append_str(") s=", out, p, room);
    p = sc_append_u(g_sc.present[1] ? 1U : 0U, out, p, room);
    p = sc_append_str("(id=", out, p, room);
    p = sc_append_hex8(g_sc.devId[1], out, p, room);
    p = sc_append_str(",r04=", out, p, room);
    p = sc_append_hex8(g_sc.reg04[1], out, p, room);
    p = sc_append_str(",r07=", out, p, room);
    p = sc_append_hex8(g_sc.reg07[1], out, p, room);
    p = sc_append_str(",r2b=", out, p, room);
    p = sc_append_hex8(g_sc.reg2b[1], out, p, room);
    p = sc_append_str(") pdqc=", out, p, room);
    p = sc_append_u(g_sc.pdqcCalls, out, p, room);
    p = sc_append_str(" fail=", out, p, room);
    p = sc_append_u(g_sc.i2cFail, out, p, room);
    if (p < room) out[p] = 0;
    return p;
}

void CaihongSc8547Cleanup(void) {
    for (unsigned i = 0; i < 2U; i++) {
        if (g_sc.se[i]) { MmUnmapIoSpace((PVOID)g_sc.se[i], SZ_SE); g_sc.se[i] = 0; }
    }
    if (g_sc.gcc17)   { MmUnmapIoSpace((PVOID)g_sc.gcc17, SZ_GCC_PAGE); g_sc.gcc17 = 0; }
    if (g_sc.gcc23)   { MmUnmapIoSpace((PVOID)g_sc.gcc23, SZ_GCC_PAGE); g_sc.gcc23 = 0; }
    if (g_sc.gccVote) { MmUnmapIoSpace((PVOID)g_sc.gccVote, SZ_GCC_PAGE); g_sc.gccVote = 0; }
    if (g_sc.tlmm)    { MmUnmapIoSpace((PVOID)g_sc.tlmm, SZ_TLMM); g_sc.tlmm = 0; }
    for (size_t i = 0; i < sizeof(g_sc); i++) ((uint8_t *)&g_sc)[i] = 0;
}