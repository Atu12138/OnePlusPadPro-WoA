/*
 * CaihongSc8547.h - OPD2404 (SM8650) Dual SC8547A charge-pump / VOOCPHY
 * I2C safety controller (Master SE2 @ 0x988000, Slave SE0 @ 0x980000).
 *
 * Phase-1 safety contract:
 *   - NEVER enable VOOCPHY (register 0x2B stays 0x00, write + readback verified).
 *   - Only configure PD/QC OVP/OCP safe registers matching stock
 *     oplus_chg_v2.ko sc8547_voocphy_hw_setting / sc8547_slave_hw_setting
 *     (SETTING_REASON_PDQC), keeping 12V OVP (0x04 = 0x36) so PM8550B 9V
 *     USB-PD/QC negotiation never trips SC8547A OVP.
 *   - Sc8547Ready == 1 ONLY when BOTH Master and Slave are present, configured
 *     and read back cleanly.
 */
#ifndef CAIHONG_SC8547_H
#define CAIHONG_SC8547_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t Ready;
    uint32_t Present[2];
    uint32_t DevId[2];
    uint32_t Reg02[2];
    uint32_t Reg04[2];
    uint32_t Reg07[2];
    uint32_t Reg09[2];
    uint32_t Reg11[2];
    uint32_t Reg2B[2];
    uint32_t PdqcCalls;
    uint32_t I2cFail;
    int32_t  Stage;
} CAIHONG_SC8547_STATE;

/* Map MMIO, configure QUP I2C Hub SE2/SE0 + pins/clocks, probe both SC8547A,
 * apply PDQC safe registers and verify readback. Returns 1 only when BOTH
 * Master and Slave initialized & verified. Idempotent for repeated calls. */
int CaihongSc8547Init(void);

/* Re-apply PDQC safe registers + readback verification before requesting 9V.
 * Returns 1 only when BOTH Master and Slave apply & read back cleanly.
 * Clears ready flag if either side fails. */
int CaihongSc8547ApplyPdqc(void);

/* Returns 1 only when both Master and Slave are ready/verified. */
int CaihongSc8547Ready(void);

void CaihongSc8547GetState(CAIHONG_SC8547_STATE *out);

/* Write compact diagnostic summary into out (null-terminated). Returns length. */
unsigned CaihongSc8547Report(char *out, size_t room);

/* Unmap all MMIO regions and reset state (driver stop/worker cleanup). */
void CaihongSc8547Cleanup(void);

#endif /* CAIHONG_SC8547_H */