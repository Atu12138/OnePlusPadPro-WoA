#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/camss_core.h"

int main(void)
{
    /* 1. Verify exact OPD2404 DT sensor descriptors */
    const SHENG_CAM_DESC *rear = camss_get_sensor_desc(SHENG_CAM_REAR_MAIN);
    const SHENG_CAM_DESC *front = camss_get_sensor_desc(SHENG_CAM_FRONT);
    assert(rear && rear->cci_idx == 0 && rear->cci_master == 1 && rear->i2c_addr7 == 0x36U && rear->reset_gpio == 82U);
    assert(front && front->cci_idx == 0 && front->cci_master == 0 && front->i2c_addr7 == 0x10U && front->reset_gpio == 7U);
    assert(camss_get_sensor_desc(SHENG_CAM_COUNT) == NULL);

    /* 2. Verify CCI command queue encoding for SC1320CS / SC820CS @ reg 0x3107 */
    CCI_CMD_BUF q;
    assert(camss_cci_build_reg_read_seq(&q, rear->i2c_addr7, 0x3107U, 2U, 2U) == 0);
    assert(q.count == 4U);
    assert((q.words[0] & 0xFU) == CCI_CMD_SET_PARAM && ((q.words[0] >> 4) & 0x7FU) == 0x36U);
    assert((q.words[1] & 0xFFU) == (CCI_CMD_I2C_WRITE | (2U << 4)));
    assert(((q.words[1] >> 8) & 0xFFU) == 0x31U && ((q.words[1] >> 16) & 0xFFU) == 0x07U);
    assert((q.words[2] & 0xFU) == CCI_CMD_I2C_READ && ((q.words[2] >> 4) & 0xFFFFU) == 2U);
    assert((q.words[3] & 0xFU) == CCI_CMD_REPORT);

    assert(camss_cci_build_reg_read_seq(&q, front->i2c_addr7, 0x3107U, 2U, 2U) == 0);
    assert(((q.words[0] >> 4) & 0x7FU) == 0x10U);

    /* 3. Verify sensor chip ID validation (positive & negative cases) */
    uint8_t sc1320_id[2] = { 0xC6, 0x58 };
    uint8_t sc820_id[2] = { 0xD1, 0x54 };
    uint8_t bad_id[2] = { 0xFF, 0xFF };
    assert(camss_validate_chip_id(SHENG_CAM_REAR_MAIN, sc1320_id, 2) == 0);
    assert(camss_validate_chip_id(SHENG_CAM_FRONT,     sc820_id,  2) == 0);
    assert(camss_validate_chip_id(SHENG_CAM_REAR_MAIN, bad_id,    2) < 0);

    /* 4. Verify NV12 buffer size & ASan-checked frame fill */
    size_t sz = camss_nv12_frame_bytes(1280U, 720U);
    assert(sz == 1280U * 720U * 3U / 2U);
    assert(camss_nv12_frame_bytes(1281U, 720U) == 0U);
    uint8_t *fb = (uint8_t *)malloc(sz);
    assert(fb != NULL);
    camss_fill_nv12_colorbar(fb, 1280U, 720U, 7U, 0U);
    camss_fill_nv12_colorbar(fb, 1280U, 720U, 8U, 1U);
    free(fb);

    printf("PASS: SM8650 CAMSS CCI queue encoding, SC1320CS/SC820CS IDs, and NV12 tests\n");
    return 0;
}
