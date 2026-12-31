/*
 * camss_hw_sm8650.h - Qualcomm SM8650 (OnePlus Pad Pro / OPD2404) Camera Subsystem bring-up
 *   - RPMh MXC/MMCX/MX + LDOB4/LDOB16/LDOG2/LDOI2/LDOI3/LDOB9 rails (TCS 1, ack-checked)
 *   - GCC camera clocks + CAM_CC TITAN_TOP_GDSC / PLL0 / PLL2 / RCGs / CBCRs
 *   - CPAS v880 Q-channel handshake + MainCamera/AON select
 *   - TLMM pinmux (CCI0 113-116, MCLK4 104, MCLK1 101, RST2 EGPIO7, RST1 GPIO82)
 *   - CCI v2.0 I2C (Master 0 = Front SC820CS @0x10, Master 1 = Rear SC1320CS @0x36)
 *   - Probes Front SmartSens SC820CS (0xD154) & Rear SmartSens SC1320CS (0xC658) @ reg 0x3107
 *
 * Hardware constants verified against:
 *   - device_dump/sysinfo/live.dts + dmesg.txt (OPD2404)
 *   - mainline Linux arch/arm64/boot/dts/qcom/sm8650.dtsi
 *   - mainline Linux drivers/clk/qcom/camcc-sm8650.c & gcc-sm8650.c
 *   - UniXNU-caihong PadCamera.cpp (proven working on OPD2404 hardware)
 */
#ifndef CAMSS_HW_SM8650_H
#define CAMSS_HW_SM8650_H

#include <ntddk.h>
#include <stdint.h>

/* ---- Physical Bases (OPD2404 live.dts / mainline sm8650.dtsi) ---- */
#define SM8650_CAM_PA_CMD_DB         0x81C60000ULL  /* aop_cmd_db 0x81c60000 */
#define SM8650_CAM_SZ_CMD_DB         0x00020000U
#define SM8650_CAM_PA_APPS_RSC       0x17A20000ULL  /* apps_rsc drv-2 reg (<0x17a20000 0x10000>) */
#define SM8650_CAM_SZ_APPS_RSC       0x00010000U
#define SM8650_CAM_PA_GCC            0x00100000ULL
#define SM8650_CAM_SZ_GCC            0x00040000U
#define SM8650_CAM_PA_TLMM           0x0F100000ULL
#define SM8650_CAM_SZ_TLMM           0x00300000U
#define SM8650_CAM_PA_CAMCC          0x0ADE0000ULL
#define SM8650_CAM_SZ_CAMCC          0x00020000U
#define SM8650_CAM_PA_CPAS           0x0AC13000ULL  /* cam_cpas_top@ac13000 */
#define SM8650_CAM_SZ_CPAS           0x00001000U
#define SM8650_CAM_PA_CCI0           0x0AC15000ULL  /* qcom,cci0@ac15000, GIC SPI 426 -> GSIV 458 */
#define SM8650_CAM_SZ_CCI            0x00001000U
#define SM8650_CAM_PA_CSID_WRAPPER   0x0ACB6000ULL
#define SM8650_CAM_PA_CSID0          0x0ACB8000ULL  /* GIC SPI 601 -> GSIV 633 */
#define SM8650_CAM_PA_CSID1          0x0ACBA000ULL  /* GIC SPI 603 -> GSIV 635 */
#define SM8650_CAM_PA_CSID2          0x0ACBC000ULL
#define SM8650_CAM_PA_CSID_LITE0     0x0ACCB000ULL  /* csid-lite0@accb000, GIC SPI 605 (0x25D) -> GSIV 637 */
#define SM8650_CAM_PA_VFE_LITE0      0x0ACCC000ULL  /* ife-lite0 +0x1000, GIC SPI 606 (0x25E) -> GSIV 638 */
#define SM8650_CAM_PA_CSID_LITE1     0x0ACD0000ULL  /* GIC SPI 376 (0x178) -> GSIV 408 */
#define SM8650_CAM_PA_VFE_LITE1      0x0ACD1000ULL  /* GIC SPI 377 (0x179) -> GSIV 409 */
#define SM8650_CAM_PA_CSIPHY1        0x0ACE6000ULL  /* Rear SC1320CS 4-lane, GIC SPI 478 -> GSIV 510 */
#define SM8650_CAM_PA_CSIPHY3        0x0ACEA000ULL
#define SM8650_CAM_PA_CSIPHY4        0x0ACEC000ULL  /* Front SC820CS 4-lane, GIC SPI 122 -> GSIV 154 */
#define SM8650_CAM_PA_VFE0           0x0AC62000ULL
#define SM8650_CAM_PA_VFE1           0x0AC71000ULL
#define SM8650_CAM_PA_VFE2           0x0AC80000ULL
#define SM8650_CAM_PA_APPS_SMMU      0x15000000ULL

/* GSIV (GIC SPI + 32) for key blocks */
#define SM8650_GSIV_CSID_LITE0       637U
#define SM8650_GSIV_VFE_LITE0        638U
#define SM8650_GSIV_CSID_LITE1       408U
#define SM8650_GSIV_VFE_LITE1        409U
#define SM8650_GSIV_CCI0             458U

/* ---- SM8650 GCC Camera Clock Offsets (gcc-sm8650.c) ---- */
#define SM8650_GCC_CAM_BCR           0x26000U
#define SM8650_GCC_CAM_AHB_CBCR      0x26004U
#define SM8650_GCC_CAM_HF_AXI_CBCR   0x26010U
#define SM8650_GCC_CAM_SF_AXI_CBCR   0x2601CU
#define SM8650_GCC_CAM_XO_CBCR       0x26028U
#define SM8650_GCC_CAM_QMIP_N_CBCR   0x26008U
#define SM8650_GCC_CAM_QMIP_R_CBCR   0x2600CU

/* ---- SM8650 CAM_CC Offsets (verified camcc-sm8650.c + live.dts) ---- */
#define CAMCC_PLL0_BASE              0x00000U  /* Lucid OLE 1200/600/400 MHz */
#define CAMCC_PLL2_BASE              0x02000U  /* Rivian OLE 960 MHz (MCLK 24 MHz) */
#define CAMCC_FAST_AHB_RCGR          0x10018U
#define CAMCC_SLOW_AHB_RCGR          0x10034U
#define CAMCC_CPHY_RX_RCGR           0x1104CU
#define CAMCC_IFE_LITE_RCGR          0x13000U
#define CAMCC_IFE_LITE_CBCR          0x13018U
#define CAMCC_CPAS_IFE_LITE_CBCR     0x13024U
#define CAMCC_IFE_LITE_CSID_RCGR     0x13028U
#define CAMCC_IFE_LITE_CSID_CBCR     0x13040U
#define CAMCC_IFE_LITE_CPHY_RX_CBCR  0x1304CU
#define CAMCC_IFE_LITE_AHB_CBCR      0x13050U
#define CAMCC_ICP_RCGR               0x131A4U
#define CAMCC_ICP_CBCR               0x131BCU
#define CAMCC_ICP_AHB_CBCR           0x131C8U
#define CAMCC_CCI0_RCGR              0x131CCU
#define CAMCC_CCI0_CBCR              0x131E4U
#define CAMCC_CPAS_AHB_CBCR          0x13220U
#define CAMCC_CPAS_FAST_AHB_CBCR     0x1322CU
#define CAMCC_CSID_RCGR              0x13238U
#define CAMCC_CSID_CBCR              0x13250U
#define CAMCC_CAMNOC_AXI_RT_RCGR     0x1325CU
#define CAMCC_CAMNOC_AXI_RT_CBCR     0x13274U
#define CAMCC_CAMNOC_AXI_NRT_CBCR    0x13284U
#define CAMCC_CAMNOC_DCD_XO_CBCR     0x13290U
#define CAMCC_CAMNOC_XO_CBCR         0x13294U
#define CAMCC_QDSS_DEBUG_XO_CBCR     0x132B8U
#define CAMCC_TITAN_TOP_GDSCR        0x132BCU
#define CAMCC_CORE_AHB_CBCR          0x132D0U
#define CAMCC_XO_RCGR                0x132D4U
#define CAMCC_GDSC_CLK_CBCR          0x132ECU
#define CAMCC_SLEEP_CLK_CBCR         0x13308U
#define CAMCC_TITAN_SHIFT_CBCR       0x1330CU
#define CAMCC_DRV_XO_CBCR            0x13314U
#define CAMCC_DRV_AHB_CBCR           0x13318U
#define CAMCC_MCLK1_RCGR             0x1501CU
#define CAMCC_MCLK1_CBCR             0x15034U
#define CAMCC_MCLK4_RCGR             0x15070U
#define CAMCC_MCLK4_CBCR             0x15088U
#define CAMCC_CSI1PHYTIMER_RCGR      0x15104U
#define CAMCC_CSI1PHYTIMER_CBCR      0x1511CU
#define CAMCC_CSIPHY1_CBCR           0x15120U
#define CAMCC_CSI4PHYTIMER_RCGR      0x15164U
#define CAMCC_CSI4PHYTIMER_CBCR      0x1517CU
#define CAMCC_CSIPHY4_CBCR           0x15180U

/* ---- CCI v2.0 Registers (mainline i2c-qcom-cci.c / OPD2404 verified) ---- */
#define CCI2_HW_VERSION              0x0000U
#define CCI2_RESET_CMD               0x0004U
#define CCI2_QUEUE_START             0x0008U
#define CCI2_HALT_REQ                0x0034U
#define CCI2_SCL_CTL(m)              (0x0100U + 0x100U * (m))
#define CCI2_SDA_CTL_0(m)            (0x0104U + 0x100U * (m))
#define CCI2_SDA_CTL_1(m)            (0x0108U + 0x100U * (m))
#define CCI2_SDA_CTL_2(m)            (0x010CU + 0x100U * (m))
#define CCI2_MISC_CTL(m)             (0x0110U + 0x100U * (m))
#define CCI2_READ_DATA(m)            (0x0118U + 0x100U * (m))
#define CCI2_READ_BUF_LEVEL(m)       (0x011CU + 0x100U * (m))
#define CCI2_Q_EXEC_WORD_CNT(m, n)   (0x0300U + 0x200U * (m) + 0x100U * (n))
#define CCI2_Q_CUR_WORD_CNT(m, n)    (0x0304U + 0x200U * (m) + 0x100U * (n))
#define CCI2_Q_LOAD_DATA(m, n)       (0x0310U + 0x200U * (m) + 0x100U * (n))
#define CCI2_IRQ_GLOBAL_CLEAR        0x0C00U
#define CCI2_IRQ_MASK_0              0x0C04U
#define CCI2_IRQ_CLEAR_0             0x0C08U
#define CCI2_IRQ_STATUS_0            0x0C0CU
#define CCI2_IRQ_MASK_1              0x0C10U
#define CCI2_IRQ_CLEAR_1             0x0C14U

#define CCI2_IRQ_RST_DONE_ACK        (1U << 24)
#define CCI2_IRQ_M0_ERROR_MASK       0x18000EE6U
#define CCI2_IRQ_M1_ERROR_MASK       0x60EE6000U

#define CCI2_OP_SET_PARAM            1U
#define CCI2_OP_LOCK                 6U
#define CCI2_OP_UNLOCK               7U
#define CCI2_OP_REPORT               8U
#define CCI2_OP_WRITE                9U
#define CCI2_OP_READ                 10U
#define CCI2_OP_WRITE_DISABLE_P      11U

#define CCI2_ERR_ARGS                0xCC100001U
#define CCI2_ERR_IO                  0xCC100002U
#define CCI2_ERR_TIMEOUT             0xCC100003U
#define CCI2_ERR_NODATA              0xCC100004U

/* ---- OPD2404 sensor hardware identity ---- */
#define SM8650_CAM_REAR_NAME         "SmartSens SC1320CS 13MP"
#define SM8650_CAM_FRONT_NAME        "SmartSens SC820CS 8MP"
#define SM8650_CAM_REAR_CCI_MASTER   1U
#define SM8650_CAM_REAR_I2C_ADDR7    0x36U  /* 8-bit 0x6C */
#define SM8650_CAM_REAR_CHIP_ID_REG  0x3107U
#define SM8650_CAM_REAR_CHIP_ID      0xC658U
#define SM8650_CAM_FRONT_CCI_MASTER  0U
#define SM8650_CAM_FRONT_I2C_ADDR7   0x10U  /* 8-bit 0x20 */
#define SM8650_CAM_FRONT_CHIP_ID_REG 0x3107U
#define SM8650_CAM_FRONT_CHIP_ID     0xD154U

/* Sensor GPIOs (TLMM) */
#define SM8650_GPIO_CCI0_M0_SDA      113U
#define SM8650_GPIO_CCI0_M0_SCL      114U
#define SM8650_GPIO_CCI0_M1_SDA      115U
#define SM8650_GPIO_CCI0_M1_SCL      116U
#define SM8650_GPIO_MCLK4            104U  /* cam_aon_mclk4, front SC820CS */
#define SM8650_GPIO_MCLK1            101U  /* cam_mclk1, rear SC1320CS */
#define SM8650_GPIO_RST_FRONT        7U    /* EGPIO pin: MUST keep BIT(12)=1 for APPS */
#define SM8650_GPIO_RST_REAR         82U

typedef struct _CAM_SM8650_BRINGUP {
    uint32_t rpmh_mask;
    uint32_t mmcx_vlvl;
    uint32_t mxc_vlvl;
    uint32_t mx_vlvl;
    uint32_t gcc_bcr;
    uint32_t gcc_ahb;
    uint32_t gcc_xo;
    uint32_t gcc_hf_axi;
    uint32_t gcc_sf_axi;
    uint32_t gcc_qmip_n;
    uint32_t gcc_qmip_r;
    uint32_t titan_gdscr;
    uint32_t titan_cfg;
    uint32_t pll0_mode;
    uint32_t pll2_mode;
    uint32_t cpas_ahb;
    uint32_t camnoc_axi;
    uint32_t cci0_cbcr;
    uint32_t mclk1_cbcr;
    uint32_t mclk4_cbcr;
    uint32_t csid_cbcr;
    uint32_t ife_lite_cbcr;
    uint32_t csiphy1_cbcr;
    uint32_t csiphy4_cbcr;
    uint32_t cci0_ver;
    uint32_t cci0_rst_ok;
    uint32_t cci_clk_37m5;
    uint32_t csid_lite0_ver;
    uint32_t vfe_lite0_ver;
    uint32_t cpas_ver;
    uint32_t qch_before;
    uint32_t qch_after;
    uint32_t aon_sel0;
    uint32_t aon_sel1;
    uint32_t rear_id;
    uint32_t rear_err;
    uint32_t front_id;
    uint32_t front_err;
    uint8_t  rear_present;
    uint8_t  front_present;
} CAM_SM8650_BRINGUP;

static __inline uint32_t cam_rd32(volatile uint8_t *base, uint32_t off) {
    __dmb(_ARM64_BARRIER_SY);
    uint32_t v = *(volatile uint32_t *)(base + off);
    __dmb(_ARM64_BARRIER_SY);
    return v;
}

static __inline void cam_wr32(volatile uint8_t *base, uint32_t off, uint32_t val) {
    __dmb(_ARM64_BARRIER_SY);
    *(volatile uint32_t *)(base + off) = val;
    __dmb(_ARM64_BARRIER_SY);
}

static __inline void cam_upd32(volatile uint8_t *base, uint32_t off, uint32_t mask, uint32_t val) {
    uint32_t v = cam_rd32(base, off);
    cam_wr32(base, off, (v & ~mask) | (val & mask));
}

static __inline void cam_sleep_ms(uint32_t ms) {
    LARGE_INTEGER d;
    d.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &d);
}

/* ---- Standalone SM8650 CMD-DB + RPMh RSC DRV2 TCS sender ---- */
typedef struct {
    uint32_t addr;
    uint16_t levels[16];
    uint32_t level_cnt;
} CAM_RPMH_RES;

static uint16_t cam_le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t cam_le32(const uint8_t *p) { return (uint32_t)cam_le16(p) | ((uint32_t)cam_le16(p + 2) << 16); }

static int cam_cmd_db_find(const uint8_t *db, uint32_t sz, const char *name, CAM_RPMH_RES *out) {
    if (!db || sz < 144U || cam_le32(db + 4U) != 0x0C0330DBU || !name || !out) return 0;
    uint8_t key[8] = {0};
    for (uint32_t i = 0; i < 8U && name[i]; i++) key[i] = (uint8_t)name[i];
    for (uint32_t s = 0; s < 8U; s++) {
        const uint8_t *slv = db + 8U + 16U * s;
        if (!cam_le16(slv)) break;
        uint32_t heads = 144U + cam_le16(slv + 2U);
        uint32_t data  = 144U + cam_le16(slv + 4U);
        uint32_t cnt   = cam_le16(slv + 6U);
        if (heads + cnt * 24U > sz) return 0;
        for (uint32_t e = 0; e < cnt; e++) {
            const uint8_t *ent = db + heads + 24U * e;
            int eq = 1;
            for (uint32_t k = 0; k < 8U; k++) {
                if (ent[k] != key[k]) { eq = 0; break; }
            }
            if (!eq) continue;
            for (size_t z = 0; z < sizeof(*out); z++) ((uint8_t *)out)[z] = 0;
            out->addr = cam_le32(ent + 16U);
            uint32_t dlen = cam_le16(ent + 20U);
            uint32_t at   = data + cam_le16(ent + 22U);
            if (!out->addr || at + dlen > sz) return 0;
            for (uint32_t l = 0; l + 1U < dlen && out->level_cnt < 16U; l += 2U) {
                uint16_t lv = cam_le16(db + at + l);
                if (out->level_cnt && !lv) break;
                out->levels[out->level_cnt++] = lv;
            }
            return 1;
        }
    }
    return 0;
}

static uint32_t cam_arc_hlvl(const CAM_RPMH_RES *res, uint16_t min_vlvl) {
    if (!res || res->level_cnt == 0U) return 1U;
    uint32_t best = 0U;
    for (uint32_t i = 0; i < res->level_cnt; i++) {
        if (res->levels[i] == 0U && i > 0U) break;
        best = i;
        if (res->levels[i] >= min_vlvl) return i;
    }
    return best;
}

/* TCS 1 (stride 672) to avoid colliding with WinQcomSensors (TCS 0) and WinQcomIris (TCS 2) */
static int cam_rpmh_send_one(volatile uint8_t *rsc, uint32_t drv_major, uint32_t addr, uint32_t data) {
    const uint32_t tcs = 1U;
    const uint32_t tcs_bit = (1U << tcs);
    const uint32_t top = 0x0D00U;
    const uint32_t base = top + 672U * tcs;
    const uint32_t irqen  = 0x00U;
    const uint32_t irqst  = 0x04U;
    const uint32_t irqclr = 0x08U;
    const uint32_t wait   = (drv_major >= 3U) ? 0x20U : 0x10U;
    const uint32_t ctrl   = (drv_major >= 3U) ? 0x24U : 0x14U;
    const uint32_t stat   = (drv_major >= 3U) ? 0x28U : 0x18U;
    const uint32_t cmden  = (drv_major >= 3U) ? 0x2CU : 0x1CU;
    const uint32_t msgid  = (drv_major >= 3U) ? 0x34U : 0x30U;
    const uint32_t caddr  = (drv_major >= 3U) ? 0x38U : 0x34U;
    const uint32_t cdata  = (drv_major >= 3U) ? 0x3CU : 0x38U;

    for (uint32_t i = 0; i < 200U; i++) {
        if ((cam_rd32(rsc, base + stat) & 1U) != 0U) break;
        KeStallExecutionProcessor(50U);
    }
    if ((cam_rd32(rsc, base + stat) & 1U) == 0U) return 0;

    uint32_t svIrq = cam_rd32(rsc, top + irqen);
    if ((svIrq & tcs_bit) == 0U) cam_wr32(rsc, top + irqen, svIrq | tcs_bit);

    cam_wr32(rsc, base + ctrl, 0U);
    cam_wr32(rsc, top + irqclr, tcs_bit);
    cam_wr32(rsc, base + cmden, 0U);
    cam_wr32(rsc, base + msgid, 8U | (1U << 8) | (1U << 16));
    cam_wr32(rsc, base + caddr, addr);
    cam_wr32(rsc, base + cdata, data);
    cam_wr32(rsc, base + wait, 1U);
    cam_wr32(rsc, base + cmden, 1U);

    uint32_t c = cam_rd32(rsc, base + ctrl);
    c &= ~(1U << 24); cam_wr32(rsc, base + ctrl, c); (void)cam_rd32(rsc, base + ctrl);
    c &= ~(1U << 16); cam_wr32(rsc, base + ctrl, c); (void)cam_rd32(rsc, base + ctrl);
    c |=  (1U << 16); cam_wr32(rsc, base + ctrl, c); (void)cam_rd32(rsc, base + ctrl);
    c |=  (1U << 24); cam_wr32(rsc, base + ctrl, c); (void)cam_rd32(rsc, base + ctrl);

    int acked = 0;
    for (uint32_t i = 0; i < 1000U; i++) {
        if ((cam_rd32(rsc, top + irqst) & tcs_bit) != 0U) { acked = 1; break; }
        KeStallExecutionProcessor(20U);
    }
    cam_wr32(rsc, top + irqclr, tcs_bit);
    cam_wr32(rsc, base + ctrl, 0U);
    cam_wr32(rsc, base + cmden, 0U);
    return acked;
}

/* OPD2404 power tree (live.dts):
 *   ARC   : mxc.lvl, mmcx.lvl, mx.lvl
 *   BCM   : MM0, MM1
 *   VRM   : ldob4(VIO 1.8V), ldob16(VANA 2.8V), ldog2(VDIG 1.2V), ldoi2(CSI 0.9V),
 *           ldoi3(CSI 1.2V), ldob9(VAF 2.8V)
 */
static void cam_vote_rails(CAM_SM8650_BRINGUP *st) {
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CMD_DB;
    volatile uint8_t *dbw = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CMD_DB, PAGE_READWRITE | PAGE_NOCACHE);
    if (!dbw) return;
    uint8_t *db = (uint8_t *)ExAllocatePool2(POOL_FLAG_NON_PAGED, SM8650_CAM_SZ_CMD_DB, 'AMCC');
    if (!db) {
        MmUnmapIoSpace((PVOID)dbw, SM8650_CAM_SZ_CMD_DB);
        return;
    }
    for (uint32_t i = 0; i < SM8650_CAM_SZ_CMD_DB; i += 4U) {
        uint32_t w = *(volatile uint32_t *)(dbw + i);
        db[i] = (uint8_t)(w & 0xFFU);
        db[i + 1U] = (uint8_t)((w >> 8) & 0xFFU);
        db[i + 2U] = (uint8_t)((w >> 16) & 0xFFU);
        db[i + 3U] = (uint8_t)((w >> 24) & 0xFFU);
    }
    MmUnmapIoSpace((PVOID)dbw, SM8650_CAM_SZ_CMD_DB);

    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_APPS_RSC;
    volatile uint8_t *rsc = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_APPS_RSC, PAGE_READWRITE | PAGE_NOCACHE);
    if (!rsc) {
        ExFreePoolWithTag(db, 'AMCC');
        return;
    }
    uint32_t drv_major = (cam_rd32(rsc, 0x00U) >> 16) & 0xFFU;

    static const char *const kArcNames[3] = { "mxc.lvl", "mmcx.lvl", "mx.lvl" };
    for (uint32_t i = 0; i < 3U; i++) {
        CAM_RPMH_RES res;
        if (!cam_cmd_db_find(db, SM8650_CAM_SZ_CMD_DB, kArcNames[i], &res)) continue;
        uint32_t hlvl = cam_arc_hlvl(&res, 256U);
        if (cam_rpmh_send_one(rsc, drv_major, res.addr, hlvl)) {
            st->rpmh_mask |= (1U << (1U + i));
            if (i == 0U) st->mxc_vlvl = hlvl;
            else if (i == 1U) st->mmcx_vlvl = hlvl;
            else st->mx_vlvl = hlvl;
        }
    }

    /* BCM votes MM0/MM1: exact OPD2404 value from PadCamera loadCmdDb */
    static const char *const kBcmNames[2] = { "MM0", "MM1" };
    for (uint32_t i = 0; i < 2U; i++) {
        CAM_RPMH_RES res;
        if (!cam_cmd_db_find(db, SM8650_CAM_SZ_CMD_DB, kBcmNames[i], &res)) continue;
        if (cam_rpmh_send_one(rsc, drv_major, res.addr,
                              (1U << 30) | (1U << 29) | (0x20U << 14) | 0x20U)) {
            st->rpmh_mask |= (1U << (12U + i));
        }
    }

    /* VRM LDOs: same raw encoding as Linux/PadCamera (1800 = 1.8V) */
    static const struct { const char *name; uint32_t mv; uint32_t bit; int required; } kLdos[6] = {
        { "ldob4",  1800U, 4U,  1 },
        { "ldob16", 2800U, 5U,  1 },
        { "ldog2",  1200U, 6U,  1 },
        { "ldoi2",   900U, 7U,  1 },
        { "ldoi3",  1200U, 8U,  1 },
        { "ldob9",  2800U, 9U,  0 },
    };
    for (uint32_t i = 0; i < 6U; i++) {
        CAM_RPMH_RES res;
        if (!cam_cmd_db_find(db, SM8650_CAM_SZ_CMD_DB, kLdos[i].name, &res)) continue;
        int ok = 1;
        ok &= cam_rpmh_send_one(rsc, drv_major, res.addr + 8U, 7U);      /* HPM=7 */
        ok &= cam_rpmh_send_one(rsc, drv_major, res.addr, kLdos[i].mv);  /* voltage */
        ok &= cam_rpmh_send_one(rsc, drv_major, res.addr + 4U, 1U);      /* ENABLE */
        if (ok) st->rpmh_mask |= (1U << kLdos[i].bit);
    }

    MmUnmapIoSpace((VOID *)rsc, SM8650_CAM_SZ_APPS_RSC);
    ExFreePoolWithTag(db, 'AMCC');
}

/* ---- CAMCC helpers ---- */
static uint32_t cam_enable_cbcr(volatile uint8_t *cc, uint32_t off) {
    cam_wr32(cc, off, cam_rd32(cc, off) | 1U);
    for (uint32_t i = 0; i < 1000U; i++) {
        if ((cam_rd32(cc, off) & 0x80000000U) == 0U) break;
        KeStallExecutionProcessor(10U);
    }
    return cam_rd32(cc, off);
}

static uint32_t cam_rcg2_set(volatile uint8_t *cc, uint32_t off, uint32_t src, uint32_t hid,
                             uint32_t m, uint32_t n) {
    cam_upd32(cc, off, 2U, 2U);
    for (uint32_t i = 0; i < 500U; i++) {
        if ((cam_rd32(cc, off) & 0x80000000U) == 0U) break;
        KeStallExecutionProcessor(2U);
    }
    uint32_t cfg = ((src & 7U) << 8) | (hid & 0x1FU);
    if (n) {
        cfg |= (2U << 12);
        cam_wr32(cc, off + 0x08U, m & 0xFFU);
        cam_wr32(cc, off + 0x0CU, (~(n - m)) & 0xFFU);
        cam_wr32(cc, off + 0x10U, (~n) & 0xFFU);
    }
    cam_upd32(cc, off + 0x04U, 0x10371FU, cfg);
    cam_upd32(cc, off, 1U, 1U);
    for (uint32_t i = 0; i < 500U; i++) {
        if ((cam_rd32(cc, off) & 1U) == 0U) break;
        KeStallExecutionProcessor(2U);
    }
    cam_upd32(cc, off, 2U, 0U);
    return cam_rd32(cc, off);
}

static uint32_t cam_enable_pll0(volatile uint8_t *cc) {
    const uint32_t p = CAMCC_PLL0_BASE;
    if ((cam_rd32(cc, p + 0x04U) & 1U) && (cam_rd32(cc, p) & 0x80000001U) == 0x80000001U)
        return cam_rd32(cc, p);
    cam_upd32(cc, p, 5U, 0U);
    cam_wr32(cc, p + 0x04U, 0U);
    cam_wr32(cc, p + 0x10U, 0x3EU | (0x44U << 16) | (0x44U << 24));
    cam_wr32(cc, p + 0x14U, 0x8000U);
    cam_wr32(cc, p + 0x20U, 0x20485699U);
    cam_wr32(cc, p + 0x24U, 0x00182261U);
    cam_wr32(cc, p + 0x28U, 0x82AA299CU);
    cam_wr32(cc, p + 0x2CU, 0x00000000U);
    cam_wr32(cc, p + 0x30U, 0x00000003U);
    cam_wr32(cc, p + 0x34U, 0x00009000U);
    cam_wr32(cc, p + 0x38U, 0x00000034U);
    cam_wr32(cc, p + 0x18U, 0x00008400U);
    cam_wr32(cc, p + 0x1CU, 0x00000005U);
    cam_upd32(cc, p, 4U, 4U);
    cam_wr32(cc, p + 0x04U, 1U);
    for (uint32_t i = 0; i < 2000U; i++) {
        if (cam_rd32(cc, p) & 0x80000000U) break;
        KeStallExecutionProcessor(2U);
    }
    cam_upd32(cc, p + 0x18U, 7U, 7U);
    cam_upd32(cc, p, 1U, 1U);
    return cam_rd32(cc, p);
}

static uint32_t cam_enable_pll2(volatile uint8_t *cc) {
    /* Rivian OLE cam_cc_pll2: L=0x32 -> 960 MHz, MCLK1/MCLK4 = 24.0 MHz */
    const uint32_t p = CAMCC_PLL2_BASE;
    if ((cam_rd32(cc, p + 0x04U) & 1U) && (cam_rd32(cc, p) & 0x80000001U) == 0x80000001U)
        return cam_rd32(cc, p);
    cam_upd32(cc, p, 7U, 0U);
    cam_wr32(cc, p + 0x04U, 0U);
    cam_wr32(cc, p + 0x1CU, 0x10000030U);
    cam_wr32(cc, p + 0x20U, 0x80890263U);
    cam_wr32(cc, p + 0x24U, 0x00000217U);
    cam_wr32(cc, p + 0x10U, 0x32U);
    cam_wr32(cc, p + 0x14U, 0x00000001U);
    cam_wr32(cc, p + 0x18U, 0x00000000U);
    cam_upd32(cc, p, 6U, 6U);
    KeStallExecutionProcessor(5U);
    cam_wr32(cc, p + 0x04U, 1U);
    for (uint32_t i = 0; i < 4000U; i++) {
        if (cam_rd32(cc, p) & 0x80000000U) break;
        KeStallExecutionProcessor(2U);
    }
    cam_upd32(cc, p + 0x14U, 3U, 3U);
    cam_upd32(cc, p, 1U, 1U);
    return cam_rd32(cc, p);
}

/* ---- TLMM helpers (OPD2404 pinctrl-pineapple) ---- */
static void cam_sm8650_pinmux(volatile uint8_t *tlmm, uint32_t gpio, uint32_t func,
                              uint32_t pull, uint32_t drv, uint32_t oe) {
    uint32_t off = gpio * 0x1000U;
    uint32_t old = cam_rd32(tlmm, off);
    uint32_t ctl = (pull & 3U) | ((func & 0xFU) << 2) | ((drv & 7U) << 6) | (oe ? (1U << 9) : 0U);
    /* GPIO 7 is an EGPIO pin (pinctrl-pineapple): BIT(12)=1 routes to APPS TLMM,
     * BIT(12)=0 hands it to AON/LPASS. Always force APPS ownership for front RST2. */
    if (gpio == SM8650_GPIO_RST_FRONT || (old & (1U << 11))) ctl |= (1U << 12);
    cam_wr32(tlmm, off, ctl);
}

static void cam_sm8650_gpio_out(volatile uint8_t *tlmm, uint32_t gpio, uint32_t high) {
    cam_wr32(tlmm, gpio * 0x1000U + 4U, high ? 2U : 0U);
    cam_sm8650_pinmux(tlmm, gpio, 0U, 0U, 0U, 1U);
}

/* ---- CCI v2.0 operations (OPD2404-verified single-queue protocol) ---- */
static void cam_cci2_clear_irqs(volatile uint8_t *cci) {
    cam_wr32(cci, CCI2_IRQ_CLEAR_0, 0xFFFFFFFFU);
    cam_wr32(cci, CCI2_IRQ_CLEAR_1, 0xFFFFFFFFU);
    cam_wr32(cci, CCI2_IRQ_GLOBAL_CLEAR, 1U);
}

static void cam_cci2_abort_master(volatile uint8_t *cci, uint32_t master) {
    cam_wr32(cci, CCI2_HALT_REQ, 1U << master);
    KeStallExecutionProcessor(500U);
    cam_wr32(cci, CCI2_RESET_CMD, (master == 0U) ? 0x3F1U : 0x3F001U);
    KeStallExecutionProcessor(500U);
    cam_wr32(cci, CCI2_IRQ_CLEAR_0, 0xFFFFFFFFU);
    cam_wr32(cci, CCI2_IRQ_GLOBAL_CLEAR, 1U);
}

static uint32_t cam_cci2_reset_init(volatile uint8_t *cci, uint32_t clk_37m5) {
    cam_wr32(cci, CCI2_IRQ_MASK_0, 0x7FFF7FF7U);
    cam_wr32(cci, CCI2_IRQ_MASK_1, 0x00DD0000U);
    cam_wr32(cci, CCI2_IRQ_CLEAR_0, 0xFFFFFFFFU);
    cam_wr32(cci, CCI2_IRQ_CLEAR_1, 0xFFFFFFFFU);
    cam_wr32(cci, CCI2_IRQ_GLOBAL_CLEAR, 1U);
    cam_wr32(cci, CCI2_RESET_CMD, 0x0F73F3F7U);

    uint32_t rst_ok = 0U;
    for (uint32_t i = 0; i < 2000U; i++) {
        uint32_t s = cam_rd32(cci, CCI2_IRQ_STATUS_0);
        if (s & CCI2_IRQ_RST_DONE_ACK) {
            cam_wr32(cci, CCI2_IRQ_CLEAR_0, s);
            cam_wr32(cci, CCI2_IRQ_GLOBAL_CLEAR, 1U);
            rst_ok = 1U;
            break;
        }
        KeStallExecutionProcessor(10U);
    }
    if (!rst_ok) return CCI2_ERR_TIMEOUT;

    /* OPD2404 stock CCI timing (37.5 MHz): 0x26/0x38, 0x28/0x28, 0x16/0x23, 0x3E */
    for (uint32_t m = 0; m < 2U; m++) {
        if (clk_37m5) {
            cam_wr32(cci, CCI2_SCL_CTL(m),   (0x26U << 16) | 0x38U);
            cam_wr32(cci, CCI2_SDA_CTL_0(m), (0x28U << 16) | 0x28U);
            cam_wr32(cci, CCI2_SDA_CTL_1(m), (0x16U << 16) | 0x23U);
            cam_wr32(cci, CCI2_SDA_CTL_2(m), 0x3EU);
            cam_wr32(cci, CCI2_MISC_CTL(m),  (1U << 8) | (6U << 4) | 3U);
        } else {
            cam_wr32(cci, CCI2_SCL_CTL(m),   (20U <<16) | 28U);
            cam_wr32(cci, CCI2_SDA_CTL_0(m), (20U <<16) | 28U);
            cam_wr32(cci, CCI2_SDA_CTL_1(m), (15U <<16) | 22U);
            cam_wr32(cci, CCI2_SDA_CTL_2(m), (30U <<16));
            cam_wr32(cci, CCI2_MISC_CTL(m),  (6U << 4) | 3U);
        }
    }
    return 0U;
}

/* Write 8-bit register: reg16(2 bytes) + val8 (3 payload bytes, 8-bit I2C address) */
static uint32_t cam_cci2_write8(volatile uint8_t *cci, uint32_t master, uint8_t sid7,
                                uint16_t reg, uint8_t val) {
    if (master > 1U) return CCI2_ERR_ARGS;
    const uint32_t q = 0U;
    /* Queue RAM layout (OPD2404 PadCamera.cpp / i2c-qcom-cci v2):
     * LOAD_DATA (0x0310) is a FIFO port written repeatedly at the SAME address;
     * EXEC_WORD_CNT (0x0300) / CUR_WORD_CNT (0x0304) are the count registers. */
    const uint32_t qoff = 0x200U * master + 0x100U * q;
    const uint32_t load = 0x0310U + qoff;
    const uint32_t exec = 0x0300U + qoff;
    const uint32_t cur  = 0x0304U + qoff;
    const uint32_t rptBit = (master == 0U) ? 0x00000010U : 0x00010000U;
    const uint32_t errMask = (master == 0U) ? CCI2_IRQ_M0_ERROR_MASK : CCI2_IRQ_M1_ERROR_MASK;

    cam_cci2_clear_irqs(cci);
    cam_wr32(cci, load, CCI2_OP_LOCK);
    cam_wr32(cci, load, CCI2_OP_SET_PARAM | ((uint32_t)sid7 << 4) | (3U << 16));
    uint32_t wrCmd = (CCI2_OP_WRITE | (3U << 4)) |
                     ((uint32_t)((reg >> 8) & 0xFFU) << 8) |
                     ((uint32_t)(reg & 0xFFU) << 16) |
                     ((uint32_t)val << 24);
    cam_wr32(cci, load, wrCmd);
    cam_wr32(cci, load, CCI2_OP_REPORT | (1U << 8) | (1U << 9));
    cam_wr32(cci, load, CCI2_OP_UNLOCK);

    uint32_t cnt = cam_rd32(cci, cur);
    cam_wr32(cci, exec, cnt);
    cam_wr32(cci, CCI2_QUEUE_START, 1U << (master * 2U + q));

    uint32_t st = 0U;
    for (uint32_t i = 0; i < 5000U; i++) {
        st = cam_rd32(cci, CCI2_IRQ_STATUS_0);
        if (st & (rptBit | errMask)) break;
        KeStallExecutionProcessor(10U);
    }
    cam_wr32(cci, CCI2_IRQ_CLEAR_0, st);
    cam_wr32(cci, CCI2_IRQ_GLOBAL_CLEAR, 1U);
    if (st & errMask) {
        cam_cci2_abort_master(cci, master);
        return CCI2_ERR_IO;
    }
    return (st & rptBit) ? 0U : CCI2_ERR_TIMEOUT;
}

/* Read nbytes (1..3) from 16-bit register address, 8-bit I2C address */
static uint32_t cam_cci2_read(volatile uint8_t *cci, uint32_t master, uint8_t sid7,
                              uint16_t reg, uint8_t *out, uint32_t nbytes) {
    if (master > 1U || !out || nbytes == 0U || nbytes > 3U) return CCI2_ERR_ARGS;
    const uint32_t q = 1U;
    /* LOAD_DATA is a FIFO port: all 5 command words MUST be written to the SAME register. */
    const uint32_t qoff = 0x200U * master + 0x100U * q;
    const uint32_t load = 0x0310U + qoff;
    const uint32_t exec = 0x0300U + qoff;
    const uint32_t cur  = 0x0304U + qoff;
    const uint32_t rdDoneBit = (master == 0U) ? 0x00000001U : 0x00001000U;
    const uint32_t errMask = (master == 0U) ? CCI2_IRQ_M0_ERROR_MASK : CCI2_IRQ_M1_ERROR_MASK;

    cam_cci2_clear_irqs(cci);
    cam_wr32(cci, load, CCI2_OP_LOCK);
    cam_wr32(cci, load, CCI2_OP_SET_PARAM | ((uint32_t)sid7 << 4) | (3U << 16));
    uint32_t addrCmd = (CCI2_OP_WRITE_DISABLE_P | (2U << 4)) |
                       ((uint32_t)((reg >> 8) & 0xFFU) << 8) |
                       ((uint32_t)(reg & 0xFFU) << 16);
    cam_wr32(cci, load, addrCmd);
    cam_wr32(cci, load, CCI2_OP_READ | (nbytes << 4));
    cam_wr32(cci, load, CCI2_OP_UNLOCK);

    uint32_t cnt = cam_rd32(cci, cur);
    cam_wr32(cci, exec, cnt);
    cam_wr32(cci, CCI2_QUEUE_START, 1U << (master * 2U + q));

    uint32_t st = 0U;
    for (uint32_t i = 0; i < 5000U; i++) {
        st = cam_rd32(cci, CCI2_IRQ_STATUS_0);
        if (st & (rdDoneBit | errMask)) break;
        KeStallExecutionProcessor(10U);
    }
    cam_wr32(cci, CCI2_IRQ_CLEAR_0, st);
    cam_wr32(cci, CCI2_IRQ_GLOBAL_CLEAR, 1U);
    if (st & errMask) {
        cam_cci2_abort_master(cci, master);
        return CCI2_ERR_IO;
    }
    if (!(st & rdDoneBit)) return CCI2_ERR_TIMEOUT;

    uint32_t lvl = cam_rd32(cci, CCI2_READ_BUF_LEVEL(master));
    if (lvl == 0U) return CCI2_ERR_NODATA;
    /* Byte 0 of READ_DATA FIFO is echoed ((sid7<<1)|1); payload starts at byte 1 */
    uint32_t word = cam_rd32(cci, CCI2_READ_DATA(master));
    for (uint32_t i = 0; i < nbytes; i++) {
        out[i] = (uint8_t)((word >> ((i + 1U) * 8U)) & 0xFFU);
    }
    return 0U;
}

/* ---- Sensor power wake / safe idle (CAMCC/TITAN_GDSC stay live; RPMh rails stay voted) ---- */
static void cam_sm8650_wake_sensors(void) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_TLMM;
    volatile uint8_t *tlmm = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_TLMM, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CAMCC;
    volatile uint8_t *cc = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CAMCC, PAGE_READWRITE | PAGE_NOCACHE);
    if (tlmm) {
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_FRONT, 0U);
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_REAR, 0U);
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_MCLK4, 1U, 0U, 1U, 0U);
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_MCLK1, 1U, 0U, 1U, 0U);
    }
    if (cc) {
        (void)cam_enable_cbcr(cc, CAMCC_MCLK4_CBCR);
        (void)cam_enable_cbcr(cc, CAMCC_MCLK1_CBCR);
    }
    cam_sleep_ms(2U); /* MCLK stable before RESET_N release */
    if (tlmm) {
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_FRONT, 1U);
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_REAR, 1U);
    }
    if (tlmm) MmUnmapIoSpace((PVOID)tlmm, SM8650_CAM_SZ_TLMM);
    if (cc)   MmUnmapIoSpace((PVOID)cc, SM8650_CAM_SZ_CAMCC);
    cam_sleep_ms(8U);
}

/* CRITICAL SAFETY (matches PadCamera / SM8550 driver):
 * - Never disable CAMCC core AHB/GDSC_CLK/SLEEP_CLK/TITAN_TOP_GDSC or park CAMNOC AXI.
 * - Never turn off ldoi3 (1.2V): on SM8650 it is shared with USB HS/SS PHYs (USB active!).
 * - RPMh LDOs stay voted at the probe levels; idle only gates external MCLK1/MCLK4 and
 *   holds both sensor RESET_N lines low. */
static void cam_sm8650_power_down(void) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CAMCC;
    volatile uint8_t *cc = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CAMCC, PAGE_READWRITE | PAGE_NOCACHE);
    if (cc) {
        cam_wr32(cc, CAMCC_MCLK4_CBCR, cam_rd32(cc, CAMCC_MCLK4_CBCR) & ~1U);
        cam_wr32(cc, CAMCC_MCLK1_CBCR, cam_rd32(cc, CAMCC_MCLK1_CBCR) & ~1U);
        MmUnmapIoSpace((PVOID)cc, SM8650_CAM_SZ_CAMCC);
    }
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_TLMM;
    volatile uint8_t *tlmm = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_TLMM, PAGE_READWRITE | PAGE_NOCACHE);
    if (tlmm) {
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_MCLK4, 1U, 1U, 1U, 0U);
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_MCLK1, 1U, 1U, 1U, 0U);
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_FRONT, 0U);
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_REAR, 0U);
        MmUnmapIoSpace((PVOID)tlmm, SM8650_CAM_SZ_TLMM);
    }
    cam_sleep_ms(2U);
}

typedef void (*CAM_CKPT_FN)(const char *tag, uint32_t a, uint32_t b);

static __inline void cam_ckpt_call(CAM_CKPT_FN fn, const char *tag, uint32_t a, uint32_t b) {
    if (fn) fn(tag, a, b);
}

/* Bounded CBCR enable+verify helper: writes CLK_ENABLE=1 (leaves HW_CTL untouched like PadCamera)
 * and polls CLK_OFF with a hard 10 ms cap. Returns the final CBCR value. */
static uint32_t cam_cbcr_ensure(volatile uint8_t *cc, uint32_t off) {
    cam_wr32(cc, off, cam_rd32(cc, off) | 1U);
    uint32_t v = cam_rd32(cc, off);
    for (uint32_t i = 0; i < 1000U; i++) {
        v = cam_rd32(cc, off);
        if ((v & 0x80000000U) == 0U) break;
        KeStallExecutionProcessor(10U);
    }
    return v;
}

/* v5.0.4.0 stream-start power/clock re-validation (PASSIVE only, called under g_CamPowerLock).
 * Re-votes RPMh rails, re-enables & VERIFIES GCC + CAMCC clocks, TITAN_TOP_GDSC, PLL0/PLL2,
 * CPAS Q-channel and sensor MCLK/reset. Returns 1 ONLY when every block used by streaming
 * (CSIPHY/CSID/VFE/CCI0/CPAS/CAMNOC) is proven clocked-live; otherwise returns 0 so stream
 * start aborts cleanly BEFORE any MMIO touches an unclocked/gated block (SM8650 NoC hang). */
static uint32_t cam_sm8650_stream_prepare(CAM_SM8650_BRINGUP *st, CAM_CKPT_FN ckpt) {
    if (!st || KeGetCurrentIrql() != PASSIVE_LEVEL) return 0U;
    PHYSICAL_ADDRESS pa;

    cam_ckpt_call(ckpt, "PREP_RAILS", st->rpmh_mask, 0U);
    st->rpmh_mask = 0U;
    cam_vote_rails(st);
    cam_ckpt_call(ckpt, "PREP_RAILS_DONE", st->rpmh_mask, (st->mmcx_vlvl << 16) | (st->mxc_vlvl & 0xFFFFU));
    if ((st->rpmh_mask & 0x000001FEU) != 0x000001FEU) {
        cam_ckpt_call(ckpt, "PREP_ABORT_RAILS", st->rpmh_mask, 0U);
        return 0U;
    }

    /* GCC camera clocks (same values as probe) */
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_GCC;
    volatile uint8_t *gcc = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_GCC, PAGE_READWRITE | PAGE_NOCACHE);
    if (!gcc) { cam_ckpt_call(ckpt, "PREP_ABORT_GCC_MAP", 0U, 0U); return 0U; }
    cam_upd32(gcc, SM8650_GCC_CAM_AHB_CBCR,    1U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_XO_CBCR,     1U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_QMIP_N_CBCR, 3U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_QMIP_R_CBCR, 3U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_HF_AXI_CBCR, 3U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_SF_AXI_CBCR, 3U, 1U);
    KeStallExecutionProcessor(50U);
    st->gcc_ahb    = cam_rd32(gcc, SM8650_GCC_CAM_AHB_CBCR);
    st->gcc_xo     = cam_rd32(gcc, SM8650_GCC_CAM_XO_CBCR);
    st->gcc_qmip_n = cam_rd32(gcc, SM8650_GCC_CAM_QMIP_N_CBCR);
    st->gcc_qmip_r = cam_rd32(gcc, SM8650_GCC_CAM_QMIP_R_CBCR);
    st->gcc_hf_axi = cam_rd32(gcc, SM8650_GCC_CAM_HF_AXI_CBCR);
    st->gcc_sf_axi = cam_rd32(gcc, SM8650_GCC_CAM_SF_AXI_CBCR);
    MmUnmapIoSpace((VOID *)gcc, SM8650_CAM_SZ_GCC);
    cam_ckpt_call(ckpt, "PREP_GCC", st->gcc_ahb, st->gcc_hf_axi);
    if (st->gcc_ahb == 0U || st->gcc_ahb == 0xFFFFFFFFU) {
        cam_ckpt_call(ckpt, "PREP_ABORT_GCC_CLK", st->gcc_ahb, st->gcc_xo);
        return 0U;
    }

    /* CAMCC: GDSC clock keeps + TITAN_TOP_GDSCR live check (bounded 20 ms) */
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CAMCC;
    volatile uint8_t *cc = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CAMCC, PAGE_READWRITE | PAGE_NOCACHE);
    if (!cc) { cam_ckpt_call(ckpt, "PREP_ABORT_CAMCC_MAP", 0U, 0U); return 0U; }
    cam_wr32(cc, CAMCC_GDSC_CLK_CBCR, cam_rd32(cc, CAMCC_GDSC_CLK_CBCR) | 1U);
    cam_wr32(cc, CAMCC_SLEEP_CLK_CBCR, cam_rd32(cc, CAMCC_SLEEP_CLK_CBCR) | 1U);
    cam_wr32(cc, CAMCC_TITAN_SHIFT_CBCR, cam_rd32(cc, CAMCC_TITAN_SHIFT_CBCR) | 1U);
    cam_wr32(cc, CAMCC_DRV_XO_CBCR, cam_rd32(cc, CAMCC_DRV_XO_CBCR) | 1U);
    cam_wr32(cc, CAMCC_DRV_AHB_CBCR, cam_rd32(cc, CAMCC_DRV_AHB_CBCR) | 1U);

    cam_ckpt_call(ckpt, "PREP_GDSC_CHECK", cam_rd32(cc, CAMCC_TITAN_TOP_GDSCR), 0U);
    if ((cam_rd32(cc, CAMCC_TITAN_TOP_GDSCR) & 0x80000000U) == 0U) {
        cam_upd32(cc, CAMCC_TITAN_TOP_GDSCR, 1U | (1U << 11), 1U << 11);
        for (uint32_t i = 0; i < 2000U; i++) {
            if (cam_rd32(cc, CAMCC_TITAN_TOP_GDSCR) & 0x80000000U) break;
            KeStallExecutionProcessor(10U);
        }
    }
    st->titan_gdscr = cam_rd32(cc, CAMCC_TITAN_TOP_GDSCR);
    st->titan_cfg   = cam_rd32(cc, CAMCC_TITAN_TOP_GDSCR + 4U);
    cam_ckpt_call(ckpt, "PREP_GDSC", st->titan_gdscr, st->titan_cfg);
    if ((st->titan_gdscr & 0x80000000U) == 0U) {
        MmUnmapIoSpace((VOID *)cc, SM8650_CAM_SZ_CAMCC);
        cam_ckpt_call(ckpt, "PREP_ABORT_GDSC", st->titan_gdscr, st->titan_cfg);
        return 0U;
    }

    /* PLL0/PLL2: idempotent fast path when already locked, bounded bring-up otherwise */
    st->pll0_mode = cam_enable_pll0(cc);
    st->pll2_mode = cam_enable_pll2(cc);
    cam_ckpt_call(ckpt, "PREP_PLL", st->pll0_mode, st->pll2_mode);
    if ((st->pll0_mode & 0x80000000U) == 0U) {
        MmUnmapIoSpace((VOID *)cc, SM8650_CAM_SZ_CAMCC);
        cam_ckpt_call(ckpt, "PREP_ABORT_PLL0", st->pll0_mode, st->pll2_mode);
        return 0U;
    }
    st->cci_clk_37m5 = 1;

    /* Every stream CBCR must report CLK_OFF=0 (each bounded 10 ms). */
    st->camnoc_axi     = cam_cbcr_ensure(cc, CAMCC_CAMNOC_AXI_RT_CBCR);
    st->cpas_ahb       = cam_cbcr_ensure(cc, CAMCC_CPAS_AHB_CBCR);
    uint32_t cpas_fast = cam_cbcr_ensure(cc, CAMCC_CPAS_FAST_AHB_CBCR);
    uint32_t core_ahb  = cam_cbcr_ensure(cc, CAMCC_CORE_AHB_CBCR);
    uint32_t camnoc_rt = cam_cbcr_ensure(cc, CAMCC_CAMNOC_AXI_NRT_CBCR);
    uint32_t camnoc_xo = cam_cbcr_ensure(cc, CAMCC_CAMNOC_XO_CBCR);
    uint32_t camnoc_dx = cam_cbcr_ensure(cc, CAMCC_CAMNOC_DCD_XO_CBCR);
    st->csid_cbcr      = cam_cbcr_ensure(cc, CAMCC_CSID_CBCR);
    st->ife_lite_cbcr  = cam_cbcr_ensure(cc, CAMCC_IFE_LITE_CBCR);
    st->csiphy1_cbcr   = cam_cbcr_ensure(cc, CAMCC_CSIPHY1_CBCR);
    st->csiphy4_cbcr   = cam_cbcr_ensure(cc, CAMCC_CSIPHY4_CBCR);
    st->cci0_cbcr      = cam_cbcr_ensure(cc, CAMCC_CCI_0_CBCR);
    uint32_t csi1tmr   = cam_cbcr_ensure(cc, CAMCC_CSI1PHYTIMER_CBCR);
    uint32_t csi4tmr   = cam_cbcr_ensure(cc, CAMCC_CSI4PHYTIMER_CBCR);
    uint32_t ife_ahb   = cam_cbcr_ensure(cc, CAMCC_IFE_LITE_AHB_CBCR);
    uint32_t cpas_ife  = cam_cbcr_ensure(cc, CAMCC_CPAS_IFE_LITE_CBCR);
    uint32_t ife_csid  = cam_cbcr_ensure(cc, CAMCC_IFE_LITE_CSID_CBCR);
    uint32_t ife_cphy  = cam_cbcr_ensure(cc, CAMCC_IFE_LITE_CPHY_RX_CBCR);
    uint32_t icp       = cam_cbcr_ensure(cc, CAMCC_ICP_CBCR);
    uint32_t icp_ahb   = cam_cbcr_ensure(cc, CAMCC_ICP_AHB_CBCR);

    cam_ckpt_call(ckpt, "PREP_CBCR1", st->camnoc_axi, st->cpas_ahb);
    cam_ckpt_call(ckpt, "PREP_CBCR2", st->csid_cbcr, st->ife_lite_cbcr);
    cam_ckpt_call(ckpt, "PREP_CBCR3", st->csiphy1_cbcr, st->csiphy4_cbcr);
    cam_ckpt_call(ckpt, "PREP_CBCR4", st->cci0_cbcr, ife_ahb);
    cam_ckpt_call(ckpt, "PREP_CBCR5", ife_csid, ife_cphy);
    cam_ckpt_call(ckpt, "PREP_CBCR6", cpas_fast, core_ahb);
    cam_ckpt_call(ckpt, "PREP_CBCR7", camnoc_rt, camnoc_xo);
    cam_ckpt_call(ckpt, "PREP_CBCR8", camnoc_dx, cpas_ife);
    cam_ckpt_call(ckpt, "PREP_CBCR9", icp, icp_ahb);

    const uint32_t OFF = 0x80000000U;
    BOOLEAN clkOk = ((st->camnoc_axi & OFF) == 0U) && ((st->cpas_ahb & OFF) == 0U) &&
                    ((st->csid_cbcr & OFF) == 0U) && ((st->ife_lite_cbcr & OFF) == 0U) &&
                    ((st->csiphy1_cbcr & OFF) == 0U) && ((st->csiphy4_cbcr & OFF) == 0U) &&
                    ((st->cci0_cbcr & OFF) == 0U) && ((ife_ahb & OFF) == 0U) &&
                    ((ife_csid & OFF) == 0U) && ((ife_cphy & OFF) == 0U) &&
                    ((cpas_fast & OFF) == 0U) && ((core_ahb & OFF) == 0U) &&
                    ((csi1tmr & OFF) == 0U) && ((csi4tmr & OFF) == 0U) &&
                    ((cpas_ife & OFF) == 0U);
    if (!clkOk) {
        MmUnmapIoSpace((VOID *)cc, SM8650_CAM_SZ_CAMCC);
        cam_ckpt_call(ckpt, "PREP_ABORT_CBCR", st->csid_cbcr, (ife_ahb & 0xFFFF0000U) | (ife_csid & 0xFFFFU));
        return 0U;
    }

    /* CPAS Q-channel handshake (bounded 50 ms; idempotent AON select clear like PadCamera) */
    if ((st->cpas_ahb & OFF) == 0U) {
        pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CPAS;
        volatile uint8_t *cpas = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x1000U, PAGE_READWRITE | PAGE_NOCACHE);
        if (cpas) {
            st->cpas_ver = cam_rd32(cpas, 0x0000U);
            cam_wr32(cpas, 0x005CU, 1U);
            st->qch_after = 0U;
            for (uint32_t i = 0; i < 5000U; i++) {
                st->qch_after = cam_rd32(cpas, 0x0060U);
                if (st->qch_after & 1U) break;
                KeStallExecutionProcessor(10U);
            }
            cam_upd32(cpas, 0x01E0U, 0x0101U, 0U);
            cam_upd32(cpas, 0x01E4U, 0x0101U, 0U);
            st->aon_sel0 = cam_rd32(cpas, 0x01E0U);
            st->aon_sel1 = cam_rd32(cpas, 0x01E4U);
            MmUnmapIoSpace((VOID *)cpas, 0x1000U);
            cam_ckpt_call(ckpt, "PREP_CPAS", st->qch_after, st->aon_sel0);
            if ((st->qch_after & 1U) == 0U) cam_ckpt_call(ckpt, "PREP_WARN_CPAS_TIMEOUT", st->qch_after, st->cpas_ver);
        }
    }

    /* Sensor RESET_N / MCLK1+MCLK4 (same proven PadCamera order) and verify MCLK live */
    cam_ckpt_call(ckpt, "PREP_SENSORS", 0U, 0U);
    cam_sm8650_wake_sensors();
    st->mclk1_cbcr = cam_rd32(cc, CAMCC_MCLK1_CBCR);
    st->mclk4_cbcr = cam_rd32(cc, CAMCC_MCLK4_CBCR);
    MmUnmapIoSpace((VOID *)cc, SM8650_CAM_SZ_CAMCC);
    cam_ckpt_call(ckpt, "PREP_SENSORS_DONE", st->mclk1_cbcr, st->mclk4_cbcr);
    if ((st->mclk1_cbcr & OFF) != 0U || (st->mclk4_cbcr & OFF) != 0U) {
        cam_ckpt_call(ckpt, "PREP_ABORT_MCLK", st->mclk1_cbcr, st->mclk4_cbcr);
        return 0U;
    }
    cam_ckpt_call(ckpt, "PREP_OK", st->camnoc_axi, st->cpas_ahb);
    return 1U;
}

static void cam_sm8650_power_and_probe_ex(CAM_SM8650_BRINGUP *st, CAM_CKPT_FN ckpt) {
    for (size_t i = 0; i < sizeof(*st); i++) ((uint8_t *)st)[i] = 0;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;

    /* 1. RPMh rails: require mxc+mmcx+mx and all 5 mandatory LDOs acked before touching CAMCC */
    if (ckpt) ckpt("STEP1_RPMH_START", 0U, 0U);
    cam_vote_rails(st);
    if (ckpt) ckpt("STEP1_RPMH_DONE", st->rpmh_mask, (st->mmcx_vlvl << 16) | (st->mxc_vlvl & 0xFFFFU));
    if ((st->rpmh_mask & 0x000001FEU) != 0x000001FEU) {
        if (ckpt) ckpt("STEP1_RPMH_ABORT", st->rpmh_mask, 0U);
        return;
    }

    PHYSICAL_ADDRESS pa;

    /* 2. GCC camera clocks: match PadCamera (preserve AHB/XO HW_CTL; clear HW_CTL on QMIP/AXI) */
    if (ckpt) ckpt("STEP2_GCC_START", 0U, 0U);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_GCC;
    volatile uint8_t *gcc = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_GCC, PAGE_READWRITE | PAGE_NOCACHE);
    if (!gcc) return;
    st->gcc_bcr = cam_rd32(gcc, SM8650_GCC_CAM_BCR);
    cam_upd32(gcc, SM8650_GCC_CAM_AHB_CBCR,    1U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_XO_CBCR,     1U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_QMIP_N_CBCR, 3U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_QMIP_R_CBCR, 3U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_HF_AXI_CBCR, 3U, 1U);
    cam_upd32(gcc, SM8650_GCC_CAM_SF_AXI_CBCR, 3U, 1U);
    KeStallExecutionProcessor(100U);
    st->gcc_ahb    = cam_rd32(gcc, SM8650_GCC_CAM_AHB_CBCR);
    st->gcc_xo     = cam_rd32(gcc, SM8650_GCC_CAM_XO_CBCR);
    st->gcc_qmip_n = cam_rd32(gcc, SM8650_GCC_CAM_QMIP_N_CBCR);
    st->gcc_qmip_r = cam_rd32(gcc, SM8650_GCC_CAM_QMIP_R_CBCR);
    st->gcc_hf_axi = cam_rd32(gcc, SM8650_GCC_CAM_HF_AXI_CBCR);
    st->gcc_sf_axi = cam_rd32(gcc, SM8650_GCC_CAM_SF_AXI_CBCR);
    MmUnmapIoSpace((VOID *)gcc, SM8650_CAM_SZ_GCC);
    if (ckpt) ckpt("STEP2_GCC_DONE", st->gcc_ahb, st->gcc_xo);
    if ((st->gcc_ahb & 1U) == 0U) return;

    /* 3. CAMCC critical clocks + TITAN_TOP_GDSC + PLL0/PLL2 + RCGs + CBCRs */
    if (ckpt) ckpt("STEP3A_CAMCC_MAP", SM8650_CAM_PA_CAMCC, 0U);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CAMCC;
    volatile uint8_t *cc = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CAMCC, PAGE_READWRITE | PAGE_NOCACHE);
    if (!cc) return;

    /* Critical CBCRs per camcc-sm8650.c probe: GDSC_CLK, SLEEP_CLK, XO, TITAN_SHIFT, DRV_XO/AHB */
    cam_wr32(cc, CAMCC_GDSC_CLK_CBCR,  cam_rd32(cc, CAMCC_GDSC_CLK_CBCR)  | 1U);
    cam_wr32(cc, CAMCC_SLEEP_CLK_CBCR, cam_rd32(cc, CAMCC_SLEEP_CLK_CBCR) | 1U);
    (void)cam_rcg2_set(cc, CAMCC_XO_RCGR, 0U, 1U, 0U, 0U);
    cam_upd32(cc, CAMCC_TITAN_SHIFT_CBCR, 1U, 1U);
    cam_upd32(cc, CAMCC_DRV_XO_CBCR,  1U, 1U);
    cam_upd32(cc, CAMCC_DRV_AHB_CBCR, 1U, 1U);
    (void)cam_enable_cbcr(cc, CAMCC_QDSS_DEBUG_XO_CBCR);

    /* TITAN_TOP_GDSC on (0x132BC): RETAIN_FF_ENABLE=1, SW_COLLAPSE=0, poll bit31 */
    cam_upd32(cc, CAMCC_TITAN_TOP_GDSCR, 1U | (1U << 11), 1U << 11);
    uint32_t gdsc_ok = 0U;
    for (uint32_t i = 0; i < 2000U; i++) {
        st->titan_gdscr = cam_rd32(cc, CAMCC_TITAN_TOP_GDSCR);
        if (st->titan_gdscr & 0x80000000U) { gdsc_ok = 1U; break; }
        KeStallExecutionProcessor(10U);
    }
    st->titan_cfg = cam_rd32(cc, CAMCC_TITAN_TOP_GDSCR + 4U);
    if (ckpt) ckpt("STEP3B_TITAN_DONE", st->titan_gdscr, st->titan_cfg);
    if (!gdsc_ok) {
        MmUnmapIoSpace((VOID *)cc, SM8650_CAM_SZ_CAMCC);
        return;
    }

    st->pll0_mode = cam_enable_pll0(cc);
    st->pll2_mode = cam_enable_pll2(cc);
    if (ckpt) ckpt("STEP3C_PLLS_DONE", st->pll0_mode, st->pll2_mode);
    uint32_t pll0_ok = (st->pll0_mode & 0x80000000U) ? 1U : 0U;
    uint32_t pll2_ok = (st->pll2_mode & 0x80000000U) ? 1U : 0U;
    st->cci_clk_37m5 = pll0_ok;

    /* RCGs: exact PadCamera SM8650 source/divider map */
    if (pll0_ok) {
        (void)cam_rcg2_set(cc, CAMCC_SLOW_AHB_RCGR,      2U, 14U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_FAST_AHB_RCGR,      2U,  3U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_CAMNOC_AXI_RT_RCGR, 2U,  3U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_CSID_RCGR,          1U,  5U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_ICP_RCGR,           3U,  1U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_CCI0_RCGR,          2U, 31U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_CPHY_RX_RCGR,       1U,  5U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_CSI1PHYTIMER_RCGR,  1U,  5U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_CSI4PHYTIMER_RCGR,  1U,  5U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_IFE_LITE_RCGR,      1U,  5U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_IFE_LITE_CSID_RCGR, 1U,  5U, 0U, 0U);
    } else {
        (void)cam_rcg2_set(cc, CAMCC_SLOW_AHB_RCGR,      0U,  1U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_FAST_AHB_RCGR,      0U,  1U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_CAMNOC_AXI_RT_RCGR, 0U,  1U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_CCI0_RCGR,          0U,  1U, 0U, 0U);
    }
    if (pll2_ok) {
        (void)cam_rcg2_set(cc, CAMCC_MCLK4_RCGR, 3U, 19U, 1U, 4U); /* 24.0 MHz */
        (void)cam_rcg2_set(cc, CAMCC_MCLK1_RCGR, 3U, 19U, 1U, 4U); /* 24.0 MHz */
    } else {
        (void)cam_rcg2_set(cc, CAMCC_MCLK4_RCGR, 0U, 1U, 0U, 0U);
        (void)cam_rcg2_set(cc, CAMCC_MCLK1_RCGR, 0U, 1U, 0U, 0U);
    }

    st->cpas_ahb      = cam_enable_cbcr(cc, CAMCC_CPAS_AHB_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_CORE_AHB_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_CPAS_FAST_AHB_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_CAMNOC_XO_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_CAMNOC_DCD_XO_CBCR);
    st->camnoc_axi    = cam_enable_cbcr(cc, CAMCC_CAMNOC_AXI_RT_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_CAMNOC_AXI_NRT_CBCR);
    st->csid_cbcr     = cam_enable_cbcr(cc, CAMCC_CSID_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_ICP_AHB_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_ICP_CBCR);
    st->cci0_cbcr     = cam_enable_cbcr(cc, CAMCC_CCI0_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_CSI1PHYTIMER_CBCR);
    st->csiphy1_cbcr  = cam_enable_cbcr(cc, CAMCC_CSIPHY1_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_CSI4PHYTIMER_CBCR);
    st->csiphy4_cbcr  = cam_enable_cbcr(cc, CAMCC_CSIPHY4_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_IFE_LITE_AHB_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_CPAS_IFE_LITE_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_IFE_LITE_CSID_CBCR);
    (void)cam_enable_cbcr(cc, CAMCC_IFE_LITE_CPHY_RX_CBCR);
    st->ife_lite_cbcr = cam_enable_cbcr(cc, CAMCC_IFE_LITE_CBCR);
    if (ckpt) ckpt("STEP3D_CBCR_DONE", st->cpas_ahb, st->cci0_cbcr);

    /* 3b. Map CSID-lite0/VFE-lite0 for version diagnostics */
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CSID_LITE0;
    volatile uint8_t *ifel = (volatile uint8_t *)MmMapIoSpaceEx(pa, 0x2800U, PAGE_READWRITE | PAGE_NOCACHE);
    if (ifel) {
        st->csid_lite0_ver = cam_rd32(ifel, 0x0000U);
        st->vfe_lite0_ver  = cam_rd32(ifel, 0x1000U);
        MmUnmapIoSpace((VOID *)ifel, 0x2800U);
    }

    /* 4. CPAS v880 Q-channel handshake + MainCamera/AON select for CSIPHY4/MCLK4 */
    if (st->cpas_ahb & 1U) {
        pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CPAS;
        volatile uint8_t *cpas = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CPAS, PAGE_READWRITE | PAGE_NOCACHE);
        if (cpas) {
            st->cpas_ver = cam_rd32(cpas, 0x0000U);
            st->qch_before = cam_rd32(cpas, 0x0060U);
            cam_wr32(cpas, 0x005CU, 1U);
            for (uint32_t i = 0; i < 5000U; i++) {
                st->qch_after = cam_rd32(cpas, 0x0060U);
                if (st->qch_after & 1U) break;
                KeStallExecutionProcessor(10U);
            }
            cam_upd32(cpas, 0x01E0U, (1U << 0) | (1U << 8), 0U);
            cam_upd32(cpas, 0x01E4U, (1U << 0) | (1U << 8), 0U);
            st->aon_sel0 = cam_rd32(cpas, 0x01E0U);
            st->aon_sel1 = cam_rd32(cpas, 0x01E4U);
            MmUnmapIoSpace((VOID *)cpas, SM8650_CAM_SZ_CPAS);
        }
    }

    /* 5. TLMM: CCI0 pins (113-116), reset pins low, MCLK pins, enable MCLK CBCRs, release resets */
    if (ckpt) ckpt("STEP4_TLMM_START", st->camnoc_axi, st->cci0_cbcr);
    pa.QuadPart = (LONGLONG)SM8650_CAM_PA_TLMM;
    volatile uint8_t *tlmm = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_TLMM, PAGE_READWRITE | PAGE_NOCACHE);
    if (tlmm) {
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_CCI0_M0_SDA, 1U, 3U, 0U, 0U);
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_CCI0_M0_SCL, 1U, 3U, 0U, 0U);
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_CCI0_M1_SDA, 1U, 3U, 0U, 0U);
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_CCI0_M1_SCL, 1U, 3U, 0U, 0U);
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_FRONT, 0U);
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_REAR, 0U);
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_MCLK4, 1U, 0U, 1U, 0U);
        cam_sm8650_pinmux(tlmm, SM8650_GPIO_MCLK1, 1U, 0U, 1U, 0U);
        st->mclk4_cbcr = cam_enable_cbcr(cc, CAMCC_MCLK4_CBCR);
        st->mclk1_cbcr = cam_enable_cbcr(cc, CAMCC_MCLK1_CBCR);
        cam_sleep_ms(2U);
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_FRONT, 1U);
        cam_sm8650_gpio_out(tlmm, SM8650_GPIO_RST_REAR, 1U);
        MmUnmapIoSpace((VOID *)tlmm, SM8650_CAM_SZ_TLMM);
        if (ckpt) ckpt("STEP4_TLMM_DONE", st->mclk1_cbcr, st->mclk4_cbcr);
    }
    MmUnmapIoSpace((VOID *)cc, SM8650_CAM_SZ_CAMCC);
    cam_sleep_ms(10U);

    /* 6. CCI0 probe: Front SC820CS (M0 @0x10 -> 0xD154) & Rear SC1320CS (M1 @0x36 -> 0xC658) */
    if (((st->camnoc_axi & 0x80000001U) == 1U) && ((st->cpas_ahb & 0x80000001U) == 1U) &&
        ((st->cci0_cbcr & 0x80000001U) == 1U)) {
        pa.QuadPart = (LONGLONG)SM8650_CAM_PA_CCI0;
        volatile uint8_t *cci = (volatile uint8_t *)MmMapIoSpaceEx(pa, SM8650_CAM_SZ_CCI, PAGE_READWRITE | PAGE_NOCACHE);
        if (cci) {
            st->cci0_ver = cam_rd32(cci, CCI2_HW_VERSION);
            uint32_t rst = cam_cci2_reset_init(cci, st->cci_clk_37m5);
            st->cci0_rst_ok = (rst == 0U) ? 1U : 0U;
            if (rst == 0U) {
                uint8_t idb[2] = { 0, 0 };
                st->front_err = cam_cci2_read(cci, SM8650_CAM_FRONT_CCI_MASTER,
                                              SM8650_CAM_FRONT_I2C_ADDR7,
                                              SM8650_CAM_FRONT_CHIP_ID_REG, idb, 2U);
                if (st->front_err == 0U) {
                    st->front_id = ((uint32_t)idb[0] << 8) | (uint32_t)idb[1];
                    st->front_present = (st->front_id == SM8650_CAM_FRONT_CHIP_ID) ? 1U : 0U;
                }
                idb[0] = idb[1] = 0U;
                st->rear_err = cam_cci2_read(cci, SM8650_CAM_REAR_CCI_MASTER,
                                             SM8650_CAM_REAR_I2C_ADDR7,
                                             SM8650_CAM_REAR_CHIP_ID_REG, idb, 2U);
                if (st->rear_err == 0U) {
                    st->rear_id = ((uint32_t)idb[0] << 8) | (uint32_t)idb[1];
                    st->rear_present = (st->rear_id == SM8650_CAM_REAR_CHIP_ID) ? 1U : 0U;
                }
            }
            MmUnmapIoSpace((VOID *)cci, SM8650_CAM_SZ_CCI);
        }
    }
    if (ckpt) ckpt("STEP5_PROBE_DONE", st->rear_id, st->front_id);

    /* Idle sensors safely: RESET_N low + gate MCLK1/MCLK4; rails/ldoi3 stay on. */
    cam_sm8650_power_down();
}

static __attribute__((unused)) void cam_sm8650_power_and_probe(CAM_SM8650_BRINGUP *st) {
    cam_sm8650_power_and_probe_ex(st, NULL);
}

#endif /* CAMSS_HW_SM8650_H */