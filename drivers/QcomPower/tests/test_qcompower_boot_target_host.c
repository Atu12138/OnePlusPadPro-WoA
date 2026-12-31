/*
 * test_qcompower_boot_target_host.c - Host ASan/UBSan unit test for QcomPower
 * v2.6.4.0 zero-GPT PMK8550 SDAM2 boot-target mailbox.
 *
 * Compiles the exact production pure helpers from ../src/QcomPower.c with
 * -DQCOMPOWER_BOOT_TARGET_HOST_TEST and drives them against a software
 * SPMI Arbiter v7 + PMK8550 SDAM2 (PPID 0x085, bytes 0x70..0x73) model.
 *
 * Coverage:
 *   1. IOCTL_CAIHONG_SET_BOOT_TARGET (0x0029A408) encoding + strict whitelist
 *      (only 0x00000000 / 0x594B4853 "SHKY" / 0x4D4B4853 "SHKM" accepted;
 *      any other value rejected before touching the SPMI bus).
 *   2. SPMI Arbiter v7 APID lookup: selects the EE0-owned APID for PPID 0x085,
 *      skips EE1-owned aliases, rejects bad version / zero APIDs / missing PPID.
 *   3. Mock SDAM2 EXT_WRITEL -> STATUS poll -> EXT_READL readback round-trip
 *      for SHKY / SHKM / clear; verifies exact byte layout at 0x70..0x73 and
 *      that adjacent SDAM bytes are untouched.
 *   4. Fault paths: dropped write (readback mismatch), STATUS error bits,
 *      timeout, invalid magic -> zero MMIO, and clean recovery.
 *
 * Build:
 *   clang -Wall -Wextra -Werror -fsanitize=address,undefined \
 *         -fno-omit-frame-pointer tests/test_qcompower_boot_target_host.c -o /tmp/t && /tmp/t
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define QCOMPOWER_BOOT_TARGET_HOST_TEST 1
#include "../src/QcomPower.c"

enum {
    FAULT_NONE = 0,
    FAULT_DROP_WRITE,
    FAULT_TIMEOUT_WRITE,
    FAULT_ERROR_WRITE,
    FAULT_TIMEOUT_READ,
    FAULT_ERROR_READ
};

typedef struct {
    uint32_t core[QP_SPMI_CORE_LEN / 4];
    uint32_t cnfg[QP_SPMI_CNFG_LEN / 4];
    uint32_t obs[0x8000 / 4];
    uint32_t chn[0x8000 / 4];
} MOCK_SPMI;

static MOCK_SPMI g_spmi;
static uint8_t g_sdam[256];
static int g_fault;
static unsigned g_ops, g_chn_cmds, g_obs_cmds, g_stalls;
static uint32_t g_last_chn_cmd, g_last_obs_cmd, g_last_chn_wdata, g_last_chn_apid;

static void mock_reset(void) {
    memset(&g_spmi, 0, sizeof(g_spmi));
    memset(g_sdam, 0xA5, sizeof(g_sdam));
    g_fault = FAULT_NONE;
    g_ops = 0u;
    g_chn_cmds = 0u;
    g_obs_cmds = 0u;
    g_stalls = 0u;
    g_last_chn_cmd = 0u;
    g_last_obs_cmd = 0u;
    g_last_chn_wdata = 0u;
    g_last_chn_apid = 0u;
}

static void mock_setup_arbiter(uint32_t apids, const uint32_t *ppids, const uint32_t *owners,
                               uint32_t version) {
    uint32_t i;
    g_spmi.core[0] = version;
    g_spmi.core[QP_SPMI_FEATURES_OFF / 4] = apids;
    for (i = 0u; i < apids; i++) {
        g_spmi.core[(QP_SPMI_APID_MAP_OFF + 4u * i) / 4] = ppids[i] << 8;
        g_spmi.cnfg[(QP_SPMI_CNFG_OWNER_OFF + 4u * i) / 4] = owners[i] & 7u;
    }
}

static void mock_chn_cmd(uint32_t page_off, uint32_t cmd) {
    volatile uint32_t *page = &g_spmi.chn[page_off / 4];
    uint32_t cell = (cmd >> 4) & 0xFFu;
    g_chn_cmds++;
    g_last_chn_cmd = cmd;
    g_last_chn_apid = page_off / QP_SPMI_CHN_STRIDE;
    g_last_chn_wdata = page[QP_SPMI_WDATA0_OFF / 4];
    if ((cmd >> 27) != 0u || (cmd & 7u) != 3u || cell > 0xFCu) {
        page[QP_SPMI_STATUS_OFF / 4] = QP_SPMI_STATUS_DONE | QP_SPMI_STATUS_ERR;
        return;
    }
    if (g_fault == FAULT_TIMEOUT_WRITE) {
        page[QP_SPMI_STATUS_OFF / 4] = 0u;
        return;
    }
    if (g_fault == FAULT_ERROR_WRITE) {
        page[QP_SPMI_STATUS_OFF / 4] = QP_SPMI_STATUS_DONE | 0x02u;
        return;
    }
    if (g_fault != FAULT_DROP_WRITE) {
        g_sdam[cell + 0u] = (uint8_t)(g_last_chn_wdata & 0xFFu);
        g_sdam[cell + 1u] = (uint8_t)((g_last_chn_wdata >> 8) & 0xFFu);
        g_sdam[cell + 2u] = (uint8_t)((g_last_chn_wdata >> 16) & 0xFFu);
        g_sdam[cell + 3u] = (uint8_t)((g_last_chn_wdata >> 24) & 0xFFu);
    }
    page[QP_SPMI_STATUS_OFF / 4] = QP_SPMI_STATUS_DONE;
}

static void mock_obs_cmd(uint32_t ch_off, uint32_t cmd) {
    volatile uint32_t *ch = &g_spmi.obs[ch_off / 4];
    uint32_t cell = (cmd >> 4) & 0xFFu;
    g_obs_cmds++;
    g_last_obs_cmd = cmd;
    if ((cmd >> 27) != 1u || (cmd & 7u) != 3u || cell > 0xFCu) {
        ch[QP_SPMI_STATUS_OFF / 4] = QP_SPMI_STATUS_DONE | QP_SPMI_STATUS_ERR;
        return;
    }
    if (g_fault == FAULT_TIMEOUT_READ) {
        ch[QP_SPMI_STATUS_OFF / 4] = 0u;
        return;
    }
    if (g_fault == FAULT_ERROR_READ) {
        ch[QP_SPMI_STATUS_OFF / 4] = QP_SPMI_STATUS_DONE | 0x04u;
        return;
    }
    ch[QP_SPMI_RDATA0_OFF / 4] = (uint32_t)g_sdam[cell + 0u] |
                                 ((uint32_t)g_sdam[cell + 1u] << 8) |
                                 ((uint32_t)g_sdam[cell + 2u] << 16) |
                                 ((uint32_t)g_sdam[cell + 3u] << 24);
    ch[QP_SPMI_STATUS_OFF / 4] = QP_SPMI_STATUS_DONE;
}

uint32_t QpHostMmioRead32(const volatile uint32_t *addr) {
    g_ops++;
    return *addr;
}

void QpHostSpmiStall(uint32_t microseconds) {
    g_stalls += microseconds;
}

void QpHostMmioWrite32(volatile uint32_t *addr, uint32_t value) {
    const uint8_t *b;
    const uint8_t *obs0, *obs1, *chn0, *chn1;
    g_ops++;
    *addr = value;
    b = (const uint8_t *)addr;
    obs0 = (const uint8_t *)g_spmi.obs;
    obs1 = obs0 + sizeof(g_spmi.obs);
    chn0 = (const uint8_t *)g_spmi.chn;
    chn1 = chn0 + sizeof(g_spmi.chn);
    if (b >= chn0 && b < chn1) {
        uint32_t off = (uint32_t)(b - chn0);
        if ((off & (QP_SPMI_CHN_STRIDE - 1u)) == QP_SPMI_CMD_OFF) {
            mock_chn_cmd(off & ~(QP_SPMI_CHN_STRIDE - 1u), value);
        }
    } else if (b >= obs0 && b < obs1) {
        uint32_t off = (uint32_t)(b - obs0);
        if ((off & (QP_SPMI_OBS_STRIDE - 1u)) == QP_SPMI_CMD_OFF) {
            mock_obs_cmd(off & ~(QP_SPMI_OBS_STRIDE - 1u), value);
        }
    }
}

/* Mirrors QpSetBootTarget() page mapping for an already-resolved APID. */
static int mock_do_target(uint32_t apid, uint32_t magic, uint32_t *readback) {
    uint32_t obs_byte_off = apid * QP_SPMI_OBS_STRIDE;
    volatile uint32_t *obs_page = (volatile uint32_t *)((uint8_t *)g_spmi.obs +
                                                        (obs_byte_off & ~(QP_SPMI_PAGE_LEN - 1u)));
    volatile uint32_t *chn_page = (volatile uint32_t *)((uint8_t *)g_spmi.chn +
                                                        apid * QP_SPMI_CHN_STRIDE);
    return qp_sdam2_write_readback(obs_page, obs_byte_off & (QP_SPMI_PAGE_LEN - 1u),
                                   chn_page, QP_SPMI_SDAM2_CELL, magic, readback);
}

static void test_constants_and_whitelist(void) {
    static const uint32_t bad[] = {
        1u, 2u, 0x4853594Bu /* "KYHS" byte-swapped */, 0x594B4854u, 0x4D4B4854u,
        0x004B4853u, 0xFFFFFFFFu, 0x594B4852u, 0x534B4853u, 0x80000000u
    };
    uint32_t readback = 0xFFFFFFFFu;
    uint32_t v;
    unsigned i;

    assert(strcmp(QCOMPOWER_VERSION, "2.6.5.0") == 0);
    assert(IOCTL_CAIHONG_SET_BOOT_TARGET == 0x0029A408u);
    assert((IOCTL_CAIHONG_SET_BOOT_TARGET >> 16) == 0x0029u);    /* FILE_DEVICE_BATTERY */
    assert(((IOCTL_CAIHONG_SET_BOOT_TARGET >> 14) & 3u) == 2u);  /* FILE_WRITE_ACCESS */
    assert((IOCTL_CAIHONG_SET_BOOT_TARGET & 3u) == 0u);          /* METHOD_BUFFERED */
    assert(((IOCTL_CAIHONG_SET_BOOT_TARGET >> 2) & 0xFFFu) == 0x902u);

    /* SPMI Arbiter v7 constants (verified on OPD2404 / SM8650). */
    assert(QP_SPMI_PA_CORE == 0x0C400000ULL && QP_SPMI_CORE_LEN == 0x3000u);
    assert(QP_SPMI_PA_CNFG == 0x0C42D000ULL && QP_SPMI_CNFG_LEN == 0x1000u);
    assert(QP_SPMI_PA_OBSRVR == 0x0C440000ULL && QP_SPMI_PA_CHNLS == 0x0C500000ULL);
    assert(QP_SPMI_PAGE_LEN == 0x1000u);
    assert(1023u * QP_SPMI_OBS_STRIDE < 0x8000u); /* observer stays within its 0x8000 window */
    assert(QP_SPMI_SDAM2_PPID == 0x085u && QP_SPMI_SDAM2_CELL == 0x70u);

    assert(CAIHONG_BOOT_TARGET_MENU == 0x00000000u);
    assert(CAIHONG_BOOT_TARGET_ANDROID == 0x594B4853u); /* "SHKY" */
    assert(CAIHONG_BOOT_TARGET_MACOS == 0x4D4B4853u);   /* "SHKM" */
    assert(qp_boot_target_valid(CAIHONG_BOOT_TARGET_MENU) == 1);
    assert(qp_boot_target_valid(CAIHONG_BOOT_TARGET_ANDROID) == 1);
    assert(qp_boot_target_valid(CAIHONG_BOOT_TARGET_MACOS) == 1);

    /* Little-endian wire bytes match BootResetCore.h / BootShim.Dualboot.S. */
    v = CAIHONG_BOOT_TARGET_ANDROID;
    assert(((const uint8_t *)&v)[0] == 'S' && ((const uint8_t *)&v)[1] == 'H' &&
           ((const uint8_t *)&v)[2] == 'K' && ((const uint8_t *)&v)[3] == 'Y');
    v = CAIHONG_BOOT_TARGET_MACOS;
    assert(((const uint8_t *)&v)[0] == 'S' && ((const uint8_t *)&v)[1] == 'H' &&
           ((const uint8_t *)&v)[2] == 'K' && ((const uint8_t *)&v)[3] == 'M');

    for (i = 0u; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(qp_boot_target_valid(bad[i]) == 0);
    }

    /* Invalid magic is rejected before any SPMI MMIO access. */
    mock_reset();
    assert(qp_sdam2_write_readback((volatile uint32_t *)g_spmi.obs, 0u,
                                   (volatile uint32_t *)g_spmi.chn, QP_SPMI_SDAM2_CELL,
                                   0x4853594Bu, &readback) == 90);
    assert(readback == 0u && g_ops == 0u && g_chn_cmds == 0u && g_obs_cmds == 0u);
    printf("[PASS] IOCTL 0x0029A408 encoding + strict 3-value whitelist (SHKY/SHKM/clear)\n");
}

static void test_find_ee0_apid(void) {
    static const uint32_t ppids[] = {0x071u, 0x085u, 0x085u, 0x1EEu};
    static const uint32_t owners[] = {0u, 1u, 0u, 0u};
    uint32_t apid;

    mock_reset();
    mock_setup_arbiter(4u, ppids, owners, 0x70000000u);
    apid = 0xFFFFFFFFu;
    assert(qp_spmi_find_ee0_apid((volatile uint32_t *)g_spmi.core, (volatile uint32_t *)g_spmi.cnfg,
                                 0x085u, &apid) == 0);
    assert(apid == 2u); /* APID1 is EE1-owned (skipped); APID2 is EE0 SDAM2 mailbox */

    apid = 0xFFFFFFFFu;
    assert(qp_spmi_find_ee0_apid((volatile uint32_t *)g_spmi.core, (volatile uint32_t *)g_spmi.cnfg,
                                 0x071u, &apid) == 0);
    assert(apid == 0u);

    apid = 0xFFFFFFFFu;
    assert(qp_spmi_find_ee0_apid((volatile uint32_t *)g_spmi.core, (volatile uint32_t *)g_spmi.cnfg,
                                 0x777u, &apid) == 3);
    assert(apid == 0xFFFFFFFFu);

    /* PPID 0x085 mapped only on an EE1-owned APID -> rejected. */
    {
        static const uint32_t foreign_owners[] = {0u, 1u, 3u, 0u};
        mock_setup_arbiter(4u, ppids, foreign_owners, 0x70000000u);
        assert(qp_spmi_find_ee0_apid((volatile uint32_t *)g_spmi.core, (volatile uint32_t *)g_spmi.cnfg,
                                     0x085u, &apid) == 3);
    }

    /* Unsupported arbiter version / zero APID count. */
    mock_setup_arbiter(4u, ppids, owners, 0x60000000u);
    assert(qp_spmi_find_ee0_apid((volatile uint32_t *)g_spmi.core, (volatile uint32_t *)g_spmi.cnfg,
                                 0x085u, &apid) == 1);
    mock_setup_arbiter(0u, ppids, owners, 0x70000000u);
    assert(qp_spmi_find_ee0_apid((volatile uint32_t *)g_spmi.core, (volatile uint32_t *)g_spmi.cnfg,
                                 0x085u, &apid) == 2);
    printf("[PASS] SPMI Arbiter v7 APID lookup: EE0-owned PPID 0x085 channel only\n");
}

static void test_sdam2_roundtrip(void) {
    static const uint32_t ppids[] = {0x071u, 0x085u, 0x085u};
    static const uint32_t owners[] = {0u, 1u, 0u};
    static const uint32_t targets[] = {
        CAIHONG_BOOT_TARGET_ANDROID, CAIHONG_BOOT_TARGET_MACOS, CAIHONG_BOOT_TARGET_MENU
    };
    static const char *names[] = {"SHKY", "SHKM", ""};
    unsigned t;

    for (t = 0u; t < 3u; t++) {
        uint32_t apid = 0xFFFFFFFFu;
        uint32_t readback = 0xFFFFFFFFu;
        mock_reset();
        memset(g_sdam, 0xFF, sizeof(g_sdam));
        mock_setup_arbiter(3u, ppids, owners, 0x70000000u);
        assert(qp_spmi_find_ee0_apid((volatile uint32_t *)g_spmi.core, (volatile uint32_t *)g_spmi.cnfg,
                                     QP_SPMI_SDAM2_PPID, &apid) == 0 && apid == 2u);
        assert(mock_do_target(apid, targets[t], &readback) == 0);
        assert(readback == targets[t]);
        assert(g_last_chn_wdata == targets[t]);
        if (t < 2u) {
            assert(memcmp(&g_sdam[QP_SPMI_SDAM2_CELL], names[t], 4u) == 0);
        } else {
            unsigned i;
            for (i = 0u; i < 4u; i++) {
                assert(g_sdam[QP_SPMI_SDAM2_CELL + i] == 0u);
            }
        }
        /* Adjacent SDAM cells must stay untouched. */
        assert(g_sdam[QP_SPMI_SDAM2_CELL - 1u] == 0xFFu);
        assert(g_sdam[QP_SPMI_SDAM2_CELL + 4u] == 0xFFu);
        /* Exact EXT_WRITEL(4B, 0x70) + EXT_READL(4B, 0x70) protocol. */
        assert(g_last_chn_cmd == (((uint32_t)QP_SPMI_SDAM2_CELL << 4) | 3u));
        assert(g_last_obs_cmd == ((1u << 27) | ((uint32_t)QP_SPMI_SDAM2_CELL << 4) | 3u));
        assert(g_last_chn_apid == apid);
        assert(g_chn_cmds == 1u && g_obs_cmds == 1u);
    }
    printf("[PASS] SDAM2 0x085:0x70..0x73 EXT_WRITEL/EXT_READL roundtrip: SHKY / SHKM / clear\n");
}

static void test_faults(void) {
    static const uint32_t ppids[] = {0x085u};
    static const uint32_t owners[] = {0u};
    uint32_t apid = 0u;
    uint32_t readback = 0u;

    /* Dropped write: ACK'd but SDAM unchanged -> readback mismatch (30). */
    mock_reset();
    memset(g_sdam, 0, sizeof(g_sdam));
    mock_setup_arbiter(1u, ppids, owners, 0x70000000u);
    assert(qp_spmi_find_ee0_apid((volatile uint32_t *)g_spmi.core, (volatile uint32_t *)g_spmi.cnfg,
                                 0x085u, &apid) == 0 && apid == 0u);
    g_fault = FAULT_DROP_WRITE;
    assert(mock_do_target(apid, CAIHONG_BOOT_TARGET_MACOS, &readback) == 30);
    assert(readback == 0u);

    /* SPMI STATUS error bit -> write rc 10+2. */
    g_fault = FAULT_ERROR_WRITE;
    assert(mock_do_target(apid, CAIHONG_BOOT_TARGET_MACOS, &readback) == 12);

    /* SPMI STATUS timeout -> write rc 10+1. */
    g_fault = FAULT_TIMEOUT_WRITE;
    assert(mock_do_target(apid, CAIHONG_BOOT_TARGET_MACOS, &readback) == 11);
    assert(g_stalls > 0u);

    /* Observer error / timeout -> read rc 20+2 / 20+1. */
    g_fault = FAULT_ERROR_READ;
    assert(mock_do_target(apid, CAIHONG_BOOT_TARGET_MACOS, &readback) == 22);
    g_fault = FAULT_TIMEOUT_READ;
    assert(mock_do_target(apid, CAIHONG_BOOT_TARGET_MACOS, &readback) == 21);

    /* Recovery: clear succeeds and verifies once the bus is healthy again. */
    g_fault = FAULT_NONE;
    memset(g_sdam, 0, sizeof(g_sdam));
    assert(mock_do_target(apid, CAIHONG_BOOT_TARGET_MENU, &readback) == 0);
    assert(readback == 0u);
    printf("[PASS] SDAM2 fault paths: dropped write / STATUS error / timeout / recovery\n");
}

int main(void) {
    printf("=== QcomPower v2.6.5.0 SDAM2 boot-target host tests (OPD2404 / SM8650) ===\n");
    test_constants_and_whitelist();
    test_find_ee0_apid();
    test_sdam2_roundtrip();
    test_faults();
    printf("=== ALL TESTS PASSED ===\n");
    return 0;
}
