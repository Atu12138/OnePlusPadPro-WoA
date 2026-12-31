#pragma once
/*
 * CaihongAdspSensorIpc.h - IPC contract between QcomPower (GLink owner for
 * IPCRTR + fastrpcglink-apps-dsp) and QcomSensors (OPD2404 SEE/FastRPC engine).
 * Only one driver may own the SMEM GLink FIFO, so QcomPower relays raw packets.
 */
#include <stdint.h>

#define CAIHONG_ADSP_QRTR_CTL_CB  L"\\Callback\\CaihongAdspQrtrCtl"
#define CAIHONG_ADSP_QRTR_RX_CB   L"\\Callback\\CaihongAdspQrtrRx"
#define CAIHONG_ADSP_FRPC_CTL_CB  L"\\Callback\\CaihongAdspFastRpcCtl"
#define CAIHONG_ADSP_FRPC_RX_CB   L"\\Callback\\CaihongAdspFastRpcRx"

#define CAIHONG_ADSP_IPC_MAGIC    0x43534E53u /* 'CSNS' */

#define CAIHONG_ADSP_CMD_QUERY      1u
#define CAIHONG_ADSP_CMD_SET_ACTIVE 2u
#define CAIHONG_ADSP_CMD_SEND       3u

typedef struct {
    uint32_t       Magic;
    uint32_t       Cmd;
    uint32_t       Active;   /* in: SET_ACTIVE */
    uint32_t       ChUp;     /* out: GLink channel opened */
    uint32_t       Ready;    /* out: reserved */
    uint32_t       Status;   /* out: 0 ok, -1 not up, -2 ring full, -3 too big */
    const uint8_t *Data;     /* in: SEND payload */
    uint32_t       Length;   /* in: SEND length */
    int32_t        Result;   /* out: queue rc */
    uint32_t       Pad;
} CAIHONG_ADSP_LINK_REQ;