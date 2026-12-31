/*
 * camss_core.c - SM8650 CCI Command Queue & OPD2404 Sensor Descriptor Core
 *
 * Host-testable CCI queue encoding helpers and OPD2404 sensor descriptors
 * (Rear SC1320CS, Front SC820CS).
 */
#include "camss_core.h"

static const SHENG_CAM_DESC g_ShengSensors[SHENG_CAM_COUNT] = {
    {
        .id                = SHENG_CAM_REAR_MAIN,
        .name              = "SmartSens SC1320CS (Rear 13MP)",
        .facing            = 1,
        .cci_idx           = 0,
        .cci_master        = 1,
        .i2c_addr7         = 0x36U,
        .csiphy_idx        = 1,
        .csi_lanes         = 4,
        .reset_gpio        = 82U,
        .mclk_hz           = 24000000U,
        .max_width         = 4160U,
        .max_height        = 3120U,
        .chip_id_reg       = 0x3107U,
        .chip_id_reg_bytes = 2U,
        .chip_id_val_bytes = 2U,
        .expected_chip_id  = 0xC658U,
    },
    {
        .id                = SHENG_CAM_FRONT,
        .name              = "SmartSens SC820CS (Front 8MP)",
        .facing            = 0,
        .cci_idx           = 0,
        .cci_master        = 0,
        .i2c_addr7         = 0x10U,
        .csiphy_idx        = 4,
        .csi_lanes         = 4,
        .reset_gpio        = 7U,
        .mclk_hz           = 24000000U,
        .max_width         = 3264U,
        .max_height        = 2448U,
        .chip_id_reg       = 0x3107U,
        .chip_id_reg_bytes = 2U,
        .chip_id_val_bytes = 2U,
        .expected_chip_id  = 0xD154U,
    },
};

const SHENG_CAM_DESC *camss_get_sensor_desc(SHENG_CAM_ID id)
{
    if ((unsigned)id >= (unsigned)SHENG_CAM_COUNT) return NULL;
    return &g_ShengSensors[id];
}

static int cci_push(CCI_CMD_BUF *buf, uint32_t word)
{
    if (!buf || buf->count >= 32U) return -1;
    buf->words[buf->count++] = word;
    return 0;
}

/*
 * Linux i2c-qcom-cci.c cci_i2c_set_freq / set_param:
 *   word = CCI_CMD_SET_PARAM (1) | (addr7 << 4) | (retries << 16) | (id_map << 18)
 */
int camss_cci_build_set_param(CCI_CMD_BUF *buf, uint8_t i2c_addr7, uint8_t retries, uint8_t id_map)
{
    if (!buf || i2c_addr7 > 0x7FU) return -1;
    uint32_t w = CCI_CMD_SET_PARAM |
                 ((uint32_t)(i2c_addr7 & 0x7FU) << 4) |
                 ((uint32_t)(retries & 0x03U) << 16) |
                 ((uint32_t)(id_map & 0x03U) << 18);
    return cci_push(buf, w);
}

/*
 * Linux i2c-qcom-cci.c cci_i2c_write:
 *   First byte (low 4 bits = opcode 5, bits 7:4 = len), followed by payload bytes packed
 *   little-endian into 32-bit words (up to 10 payload bytes per command).
 */
int camss_cci_build_write(CCI_CMD_BUF *buf, const uint8_t *data, size_t len)
{
    if (!buf || !data || len == 0U || len > 10U) return -1;
    uint8_t pkt[16];
    for (size_t i = 0; i < sizeof(pkt); i++) pkt[i] = 0;
    pkt[0] = (uint8_t)(CCI_CMD_I2C_WRITE | ((len & 0x0FU) << 4));
    for (size_t i = 0; i < len; i++) pkt[1 + i] = data[i];
    size_t total_bytes = 1U + len;
    size_t nwords = (total_bytes + 3U) / 4U;
    for (size_t w = 0; w < nwords; w++) {
        uint32_t v = (uint32_t)pkt[4 * w + 0] |
                     ((uint32_t)pkt[4 * w + 1] << 8) |
                     ((uint32_t)pkt[4 * w + 2] << 16) |
                     ((uint32_t)pkt[4 * w + 3] << 24);
        if (cci_push(buf, v) != 0) return -2;
    }
    return 0;
}

/* Linux i2c-qcom-cci.c cci_i2c_read: opcode 9 | ((read_len & 0xFFFF) << 4) */
int camss_cci_build_read(CCI_CMD_BUF *buf, uint16_t read_len)
{
    if (!buf || read_len == 0U || read_len > 12U) return -1;
    uint32_t w = CCI_CMD_I2C_READ | ((uint32_t)read_len << 4);
    return cci_push(buf, w);
}

/* Linux i2c-qcom-cci.c: CCI_CMD_REPORT (11) | (report_id << 4) | (1 << 8) (IRQ enable) */
int camss_cci_build_report(CCI_CMD_BUF *buf, uint8_t report_id)
{
    if (!buf) return -1;
    uint32_t w = CCI_CMD_REPORT | ((uint32_t)(report_id & 0x0FU) << 4) | (1U << 8);
    return cci_push(buf, w);
}

int camss_cci_build_reg_read_seq(CCI_CMD_BUF *buf, uint8_t i2c_addr7,
                                 uint16_t reg, uint8_t reg_bytes, uint8_t read_bytes)
{
    if (!buf || (reg_bytes != 1U && reg_bytes != 2U) || read_bytes == 0U || read_bytes > 12U) {
        return -1;
    }
    buf->count = 0;
    if (camss_cci_build_set_param(buf, i2c_addr7, 3U, 0U) != 0) return -2;
    uint8_t rbuf[2];
    if (reg_bytes == 2U) {
        rbuf[0] = (uint8_t)((reg >> 8) & 0xFFU);
        rbuf[1] = (uint8_t)(reg & 0xFFU);
    } else {
        rbuf[0] = (uint8_t)(reg & 0xFFU);
    }
    if (camss_cci_build_write(buf, rbuf, reg_bytes) != 0) return -3;
    if (camss_cci_build_read(buf, read_bytes) != 0) return -4;
    if (camss_cci_build_report(buf, 1U) != 0) return -5;
    return 0;
}

uint32_t camss_parse_be_id(const uint8_t *bytes, uint8_t count)
{
    if (!bytes || count == 0U || count > 4U) return 0U;
    uint32_t v = 0;
    for (uint8_t i = 0; i < count; i++) {
        v = (v << 8) | (uint32_t)bytes[i];
    }
    return v;
}

int camss_validate_chip_id(SHENG_CAM_ID id, const uint8_t *raw_id, uint8_t len)
{
    const SHENG_CAM_DESC *d = camss_get_sensor_desc(id);
    if (!d || !raw_id || len != d->chip_id_val_bytes) return -1;
    uint32_t got = camss_parse_be_id(raw_id, len);
    return (got == d->expected_chip_id) ? 0 : -2;
}

size_t camss_nv12_frame_bytes(uint32_t width, uint32_t height)
{
    if (width == 0U || height == 0U || (width & 1U) || (height & 1U)) return 0U;
    return (size_t)width * (size_t)height + ((size_t)width * (size_t)height) / 2U;
}

void camss_fill_nv12_colorbar(uint8_t *dst, uint32_t width, uint32_t height, uint32_t frame_seq, uint8_t is_front)
{
    if (!dst || width < 8U || height < 2U || (width & 1U) || (height & 1U)) return;
    static const uint8_t kY[8] = { 235, 210, 170, 145, 106,  81,  41,  16 };
    static const uint8_t kU[8] = { 128,  16, 166,  54, 202,  90, 240, 128 };
    static const uint8_t kV[8] = { 128, 146,  16,  34, 222, 240, 110, 128 };
    uint32_t bar_w = width / 8U;
    if (bar_w == 0U) bar_w = 1U;
    uint32_t shift = (frame_seq * 4U) % width;

    for (uint32_t y = 0; y < height; y++) {
        uint8_t *row = dst + (size_t)y * width;
        for (uint32_t x = 0; x < width; x++) {
            uint32_t sx = (x + shift) % width;
            uint32_t b = (sx / bar_w) & 7U;
            if (is_front) b = 7U - b;
            row[x] = kY[b];
        }
    }
    uint8_t *uv = dst + (size_t)width * height;
    for (uint32_t y = 0; y < height / 2U; y++) {
        uint8_t *row = uv + (size_t)y * width;
        for (uint32_t x = 0; x < width; x += 2U) {
            uint32_t sx = (x + shift) % width;
            uint32_t b = (sx / bar_w) & 7U;
            if (is_front) b = 7U - b;
            row[x + 0] = kU[b];
            row[x + 1] = kV[b];
        }
    }
}
