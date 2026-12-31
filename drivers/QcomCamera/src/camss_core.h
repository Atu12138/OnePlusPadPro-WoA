/*
 * camss_core.h - Qualcomm SM8650 CAMSS + CCI + Sensor Core for OnePlus Pad Pro (OPD2404):
 *   - Rear Main 13MP : SmartSens SC1320CS (CCI0 Bus 1 @ 0x36, CSIPHY1 4-lane, RST GPIO 82, ID 0xC658)
 *   - Front 8MP      : SmartSens SC820CS  (CCI0 Bus 0 @ 0x10, CSIPHY4 4-lane, RST GPIO 7,  ID 0xD154)
 *
 * Verified against OPD2404 live.dts/dmesg and mainline SM8650:
 *   - arch/arm64/boot/dts/qcom/sm8650.dtsi (camss@accb000, camcc@ade0000, cci0@ac15000)
 *   - drivers/clk/qcom/camcc-sm8650.c
 */
#pragma once

#include <stdint.h>
#include <stddef.h>

/* Exact SM8550 Hardware Base Addresses (verified from live sheng DT) */
#define SM8650_PA_CAMCC             0x0ADE0000ULL
#define SM8650_SZ_CAMCC             0x00020000U
#define SM8650_PA_CCI0              0x0AC15000ULL  /* GIC SPI 426 (0x1AA) */
#define SM8650_SZ_CCI               0x00001000U
#define SM8650_PA_CSID_LITE0        0x0ACCB000ULL  /* GIC SPI 605 (0x25D) */
#define SM8650_PA_VFE_LITE0         0x0ACCC000ULL  /* GIC SPI 606 (0x25E) */
#define SM8650_PA_CSIPHY1           0x0ACE6000ULL  /* Rear SC1320CS 4-lane */
#define SM8650_PA_CSIPHY4           0x0ACEC000ULL  /* Front SC820CS 4-lane */
#define SM8650_PA_CPAS              0x0AC13000ULL

/* SM8650 CAMCC offsets (camcc-sm8650.c) */
#define SM8650_GCC_CAM_AHB_CBCR     0x26004U
#define CAMCC_TITAN_TOP_GDSCR       0x132BCU
#define CAMCC_CCI_0_CBCR            0x131E4U
#define CAMCC_CPAS_AHB_CBCR         0x13220U
#define CAMCC_CAMNOC_AXI_RT_CBCR    0x13274U
#define CAMCC_MCLK1_CBCR            0x15034U    /* Rear SC1320CS */
#define CAMCC_MCLK4_CBCR            0x15088U    /* Front SC820CS */

/* Qualcomm CCI v2.x register offsets (from Linux mainline drivers/i2c/busses/i2c-qcom-cci.c) */
#define CCI_HW_VERSION              0x0000U
#define CCI_RESET_CMD               0x0004U
#define CCI_I2C_MM_SCL_CTL(m)       (0x0100U + 0x100U * (m))
#define CCI_I2C_MM_SDA_CTL_0(m)     (0x0104U + 0x100U * (m))
#define CCI_I2C_MM_SDA_CTL_1(m)     (0x0108U + 0x100U * (m))
#define CCI_I2C_MM_SDA_CTL_2(m)     (0x010CU + 0x100U * (m))
#define CCI_I2C_MM_MISC_CTL(m)      (0x0110U + 0x100U * (m))
#define CCI_I2C_MM_READ_DATA(m)     (0x0118U + 0x100U * (m))
#define CCI_I2C_MM_READ_BUF_LVL(m)  (0x011CU + 0x100U * (m))
#define CCI_I2C_MM_Q0_LOAD_DATA(m)  (0x0300U + 0x200U * (m))
#define CCI_I2C_MM_Q0_EXEC_WORD(m)  (0x0304U + 0x200U * (m))
#define CCI_I2C_MM_Q0_CUR_WORD(m)   (0x0308U + 0x200U * (m))
#define CCI_QUEUE_START             0x0008U
#define CCI_HALT_REQ                0x0034U
#define CCI_IRQ_MASK_0              0x0C04U
#define CCI_IRQ_CLEAR_0             0x0C08U
#define CCI_IRQ_STATUS_0            0x0C0CU
#define CCI_IRQ_GLOBAL_CLEAR_CMD    0x0C00U

/* CCI Command Queue opcodes (bits 3:0 of queue dword) */
#define CCI_CMD_SET_PARAM           0x01U
#define CCI_CMD_WAIT                0x02U
#define CCI_CMD_WAIT_SYNC           0x03U
#define CCI_CMD_WAIT_GPIO_EVENT     0x04U
#define CCI_CMD_I2C_WRITE           0x05U
#define CCI_CMD_I2C_WRITE_ASYNC     0x06U
#define CCI_CMD_I2C_WRITE_SYNC      0x07U
#define CCI_CMD_I2C_WRITE_SYNC_BLK  0x08U
#define CCI_CMD_I2C_READ            0x09U
#define CCI_CMD_LOCK                0x0AU
#define CCI_CMD_REPORT              0x0BU
#define CCI_CMD_I2C_WRITE_DISABLE_P 0x0CU

/* CCI IRQ Status bits (i2c-qcom-cci.c) */
#define CCI_IRQ_RST_DONE            (1U << 0)
#define CCI_IRQ_I2C_M0_RD_DONE      (1U << 1)
#define CCI_IRQ_I2C_M0_Q0_REPORT    (1U << 4)
#define CCI_IRQ_I2C_M1_RD_DONE      (1U << 12)
#define CCI_IRQ_I2C_M1_Q0_REPORT    (1U << 15)
#define CCI_IRQ_I2C_M0_Q0Q1_HALT    (1U << 24)
#define CCI_IRQ_I2C_M1_Q0Q1_HALT    (1U << 25)
#define CCI_IRQ_I2C_M0_ERROR        (1U << 26)
#define CCI_IRQ_I2C_M1_ERROR        (1U << 27)

/* Sensor definitions for Xiaomi Pad 6S Pro (sheng) */
typedef enum _SHENG_CAM_ID {
    SHENG_CAM_REAR_MAIN  = 0,  /* SmartSens SC1320CS 13MP */
    SHENG_CAM_FRONT      = 1,  /* SmartSens SC820CS  8MP */
    SHENG_CAM_COUNT      = 2
} SHENG_CAM_ID;

typedef struct _SHENG_CAM_DESC {
    SHENG_CAM_ID id;
    const char  *name;
    uint8_t      facing;       /* 0 = front, 1 = back */
    uint8_t      cci_idx;      /* 0 = CCI0, 1 = CCI1 */
    uint8_t      cci_master;   /* 0 or 1 */
    uint8_t      i2c_addr7;    /* 7-bit I2C address */
    uint8_t      csiphy_idx;   /* 1, 3, or 4 */
    uint8_t      csi_lanes;    /* 1 or 4 */
    uint16_t     reset_gpio;   /* TLMM GPIO number (active-low) */
    uint32_t     mclk_hz;
    uint32_t     max_width;
    uint32_t     max_height;
    uint32_t     chip_id_reg;
    uint8_t      chip_id_reg_bytes; /* 1 or 2 */
    uint8_t      chip_id_val_bytes; /* 2 or 3 */
    uint32_t     expected_chip_id;
} SHENG_CAM_DESC;

typedef struct _CCI_CMD_BUF {
    uint32_t words[32];
    uint32_t count;
} CCI_CMD_BUF;

/* Pure mainline CCI command-queue & sensor protocol helpers (ASan/UBSan host-testable) */
const SHENG_CAM_DESC *camss_get_sensor_desc(SHENG_CAM_ID id);
int camss_cci_build_set_param(CCI_CMD_BUF *buf, uint8_t i2c_addr7, uint8_t retries, uint8_t id_map);
int camss_cci_build_write(CCI_CMD_BUF *buf, const uint8_t *data, size_t len);
int camss_cci_build_read(CCI_CMD_BUF *buf, uint16_t read_len);
int camss_cci_build_report(CCI_CMD_BUF *buf, uint8_t report_id);
int camss_cci_build_reg_read_seq(CCI_CMD_BUF *buf, uint8_t i2c_addr7,
                                 uint16_t reg, uint8_t reg_bytes, uint8_t read_bytes);
uint32_t camss_parse_be_id(const uint8_t *bytes, uint8_t count);
int camss_validate_chip_id(SHENG_CAM_ID id, const uint8_t *raw_id, uint8_t len);
size_t camss_nv12_frame_bytes(uint32_t width, uint32_t height);
void camss_fill_nv12_colorbar(uint8_t *dst, uint32_t width, uint32_t height, uint32_t frame_seq, uint8_t is_front);
