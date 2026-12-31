#pragma once
/*
 * CaihongAudioIpc.h - Kernel-mode ExCreateCallback IPC between QcomPower.sys
 * (which owns ADSP PIL + SMEM GLink) and CaihongAudio.sys (PortCls WaveRT).
 */
#include <stdint.h>

#define CAIHONG_ADSP_AUDIO_CTL_CB   L"\\Callback\\CaihongAdspAudioCtl"
#define CAIHONG_ADSP_AUDIO_RX_CB    L"\\Callback\\CaihongAdspAudioRx"
#define CAIHONG_AUD_IPC_MAGIC       0x43415544U /* 'CAUD' */

#define CAIHONG_AUD_CMD_QUERY       1U
#define CAIHONG_AUD_CMD_SET_ACTIVE  2U
#define CAIHONG_AUD_CMD_SEND        3U

typedef struct _CAIHONG_ADSP_AUDIO_REQ {
    uint32_t       Magic;
    uint32_t       Cmd;
    uint32_t       Active;   /* IN for SET_ACTIVE */
    uint32_t       Ready;    /* OUT for QUERY: 1 = adsp_apps up && SPF ready */
    uint32_t       ChUp;     /* OUT for QUERY: 1 = adsp_apps GLink channel up */
    uint32_t       SpfState; /* OUT for QUERY: 0=idle, 1=wait, 2=ready */
    const uint8_t *Data;     /* IN for SEND */
    uint32_t       Length;   /* IN for SEND */
    int32_t        Status;   /* OUT: 0=OK, <0=error */
} CAIHONG_ADSP_AUDIO_REQ;
