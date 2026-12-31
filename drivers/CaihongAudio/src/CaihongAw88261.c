/*
 * CaihongAw88261.c - OPD2404 6x Awinic AW88261 (PID 0x2113) smart speaker amplifier driver.
 * Register tables verified from OPD2404 /odm/firmware/aw882xx_acf.bin (Music profile).
 */
#include <stdint.h>

#define AW_AMPS             6U
#define AW_CHIP_ID          0x2113U
#define AW_REG_ID           0x00U
#define AW_REG_SYSST        0x01U
#define AW_REG_SYSINT       0x02U
#define AW_REG_SYSCTRL      0x04U
#define AW_REG_SYSCTRL2     0x05U
#define AW_REG_I2SCTRL1     0x06U
#define AW_REG_I2SCTRL2     0x07U
#define AW_REG_I2SCTRL3     0x08U

#define AW_SYSCTRL_ACTIVE    0x3250U
#define AW_SYSCTRL_PWDN      0x0001U
#define AW_SYSCTRL_AMPPD     0x0002U
#define AW_SYSCTRL_HMUTE     0x0100U
#define AW_SYSCTRL_ULS_HMUTE 0x4000U
#define AW_SYSCTRL_IDLE      (AW_SYSCTRL_ACTIVE | AW_SYSCTRL_PWDN | AW_SYSCTRL_AMPPD | AW_SYSCTRL_HMUTE | AW_SYSCTRL_ULS_HMUTE)

#define AW_SYSST_PLL_MASK    0x0011U
#define AW_SYSST_ST_MASK     0x0311U

typedef struct {
    uint8_t  bus;
    uint8_t  addr;
    uint8_t  tdm_slot;
    uint8_t  is_right;
    uint16_t reg05;
    uint16_t reg06;
    uint16_t reg07;
    uint16_t reg08;
    uint16_t reg61;
} AwAmpInfo;

typedef struct {
    void *ctx;
    int (*read16)(void *ctx, uint8_t bus, uint8_t addr, uint8_t reg, uint16_t *out);
    int (*write16)(void *ctx, uint8_t bus, uint8_t addr, uint8_t reg, uint16_t val);
    void (*sleep_ms)(void *ctx, uint32_t ms);
} AwIo;

/* Bus 0 (0x990000): Left speakers (0x34=slot0, 0x35=slot2, 0x37=slot6)
 * Bus 1 (0x99C000): Right speakers (0x34=slot1, 0x35=slot3, 0x37=slot5) */
static const AwAmpInfo kAwAmps[AW_AMPS] = {
    { 0, 0x34, 0, 0, 0x0014U, 0x35E8U, 0x5000U, 0x00F6U, 0x896CU },
    { 1, 0x34, 1, 1, 0x0014U, 0x35E8U, 0x5111U, 0x00F6U, 0x896CU },
    { 0, 0x35, 2, 0, 0x0014U, 0x39E8U, 0x5222U, 0x00F7U, 0x896CU },
    { 1, 0x35, 3, 1, 0x0014U, 0x39E8U, 0x5333U, 0x00F7U, 0x896CU },
    { 1, 0x37, 5, 1, 0x004CU, 0x35E8U, 0x5555U, 0x00F6U, 0x8958U },
    { 0, 0x37, 6, 0, 0x004CU, 0x39E8U, 0x5666U, 0x00F7U, 0x8958U },
};

static const struct { uint8_t reg; uint16_t val; } kCommonRegs[] = {
    { 0x03U, 0xFFFFU },
    { 0x09U, 0x626DU }, { 0x0AU, 0x0964U }, { 0x0BU, 0x2590U }, { 0x0CU, 0x1C64U },
    { 0x0DU, 0x005BU }, { 0x0EU, 0x4A9BU }, { 0x0FU, 0x5264U }, { 0x10U, 0x5008U },
    { 0x11U, 0x1F20U }, { 0x12U, 0x002BU }, { 0x13U, 0x2102U }, { 0x14U, 0xC003U },
    { 0x15U, 0x0643U }, { 0x16U, 0x000AU },
    { 0x30U, 0x460CU }, { 0x31U, 0xC989U }, { 0x32U, 0x3541U }, { 0x33U, 0x4DB8U },
    { 0x34U, 0xD6F9U }, { 0x35U, 0x7ACEU }, { 0x36U, 0xEC7CU }, { 0x37U, 0xF18CU },
    { 0x38U, 0x0800U }, { 0x3AU, 0x8884U }, { 0x3BU, 0x0666U }, { 0x3CU, 0x0ED2U },
    { 0x3DU, 0x0663U }, { 0x3EU, 0x01AEU }, { 0x3FU, 0x0505U }, { 0x40U, 0xFFA0U },
    { 0x51U, 0x00F3U }, { 0x52U, 0x3EE8U }, { 0x53U, 0x8005U }, { 0x54U, 0x1708U },
    { 0x55U, 0x0202U }, { 0x56U, 0x3800U }, { 0x57U, 0x84C9U }, { 0x58U, 0x41D6U },
    { 0x59U, 0x0000U }, { 0x5AU, 0x0000U }, { 0x5BU, 0x01C0U }, { 0x5CU, 0x0049U },
    { 0x60U, 0x0FCDU }, { 0x62U, 0x4A40U }, { 0x63U, 0x6077U }, { 0x64U, 0x0053U },
    { 0x65U, 0x5CA1U }, { 0x66U, 0x40F9U }, { 0x67U, 0x508EU }, { 0x68U, 0x0048U },
};

int caihong_aw_init(const AwIo *io, unsigned idx, uint16_t *id_out) {
    if (!io || idx >= AW_AMPS) return -1;
    const AwAmpInfo *a = &kAwAmps[idx];
    uint16_t id = 0;
    if (io->read16(io->ctx, a->bus, a->addr, AW_REG_ID, &id) != 0) return -2;
    if (id_out) *id_out = id;
    if (id != AW_CHIP_ID) return -3;

    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_ID, 0x55AAU) != 0) return -4;
    io->sleep_ms(io->ctx, 2);
    if (io->write16(io->ctx, a->bus, a->addr, 0x73U, 0x1D40U) != 0) return -5;
    io->sleep_ms(io->ctx, 3);

    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_SYSCTRL, AW_SYSCTRL_IDLE) != 0) return -6;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_SYSCTRL2, a->reg05) != 0) return -6;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_I2SCTRL1, a->reg06) != 0) return -6;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_I2SCTRL2, a->reg07) != 0) return -6;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_I2SCTRL3, (uint16_t)(a->reg08 & ~0x0040U)) != 0) return -6;
    if (io->write16(io->ctx, a->bus, a->addr, 0x61U, a->reg61) != 0) return -6;

    for (unsigned i = 0; i < (sizeof(kCommonRegs) / sizeof(kCommonRegs[0])); i++) {
        if (io->write16(io->ctx, a->bus, a->addr, kCommonRegs[i].reg, kCommonRegs[i].val) != 0) return -7;
    }
    return 0;
}

int caihong_aw_power_up(const AwIo *io, unsigned idx, uint16_t *sysst_out) {
    if (!io || idx >= AW_AMPS) return -1;
    const AwAmpInfo *a = &kAwAmps[idx];
    uint16_t st = 0;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_I2SCTRL3, a->reg08) != 0) return -2;

    uint16_t ctrl = AW_SYSCTRL_ACTIVE | AW_SYSCTRL_AMPPD | AW_SYSCTRL_HMUTE | AW_SYSCTRL_ULS_HMUTE;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_SYSCTRL, ctrl) != 0) return -3;
    io->sleep_ms(io->ctx, 2);

    int pll_ok = 0;
    for (unsigned i = 0; i < 15; i++) {
        if (io->read16(io->ctx, a->bus, a->addr, AW_REG_SYSST, &st) == 0 &&
            (st & AW_SYSST_PLL_MASK) == AW_SYSST_PLL_MASK) {
            pll_ok = 1;
            break;
        }
        io->sleep_ms(io->ctx, 2);
    }

    ctrl &= (uint16_t)~AW_SYSCTRL_AMPPD;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_SYSCTRL, ctrl) != 0) return -4;
    io->sleep_ms(io->ctx, 2);

    for (unsigned i = 0; i < 10; i++) {
        if (io->read16(io->ctx, a->bus, a->addr, AW_REG_SYSST, &st) == 0 &&
            (st & AW_SYSST_ST_MASK) == AW_SYSST_ST_MASK) {
            break;
        }
        io->sleep_ms(io->ctx, 2);
    }

    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_SYSCTRL, AW_SYSCTRL_ACTIVE) != 0) return -5;
    if (sysst_out) *sysst_out = st;
    return pll_ok ? 0 : -6;
}

int caihong_aw_power_down(const AwIo *io, unsigned idx) {
    if (!io || idx >= AW_AMPS) return -1;
    const AwAmpInfo *a = &kAwAmps[idx];
    uint16_t ctrl = AW_SYSCTRL_ACTIVE | AW_SYSCTRL_HMUTE | AW_SYSCTRL_ULS_HMUTE;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_SYSCTRL, ctrl) != 0) return -2;
    io->sleep_ms(io->ctx, 5);
    ctrl |= AW_SYSCTRL_AMPPD;
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_SYSCTRL, ctrl) != 0) return -3;
    io->sleep_ms(io->ctx, 2);
    (void)io->write16(io->ctx, a->bus, a->addr, AW_REG_I2SCTRL3, (uint16_t)(a->reg08 & ~0x0040U));
    io->sleep_ms(io->ctx, 1);
    if (io->write16(io->ctx, a->bus, a->addr, AW_REG_SYSCTRL, AW_SYSCTRL_IDLE) != 0) return -4;
    return 0;
}
