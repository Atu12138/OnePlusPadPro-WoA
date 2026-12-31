#pragma once
/*
 * CaihongAudHw.h - OPD2404 (SM8650) 6-Speaker AW88261 + AudioReach TDM Hardware Engine
 */
#include <wdm.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAIHONG_AUD_TAG             'DUAC'
#define CAIHONG_AUD_RATE            48000U
#define CAIHONG_AUD_CHANNELS        2U
#define CAIHONG_AUD_BITS            16U
#define CAIHONG_AUD_BLOCK_ALIGN     4U
#define CAIHONG_AUD_AVG_BPS         (CAIHONG_AUD_RATE * CAIHONG_AUD_BLOCK_ALIGN)
#define CAIHONG_AUD_10MS_BYTES      1920U
#define CAIHONG_AUD_5MS_BYTES       960U
#define CAIHONG_AUD_HW_FIFO_BYTES   128U

/* Volume range in 1/65536 dB: -60.0 dB to 0.0 dB in 0.5 dB steps */
#define CAIHONG_VOL_MIN_DB_FIXED    (-60 * 65536)
#define CAIHONG_VOL_MAX_DB_FIXED    (0)
#define CAIHONG_VOL_STEP_DB_FIXED   (32768)
#define CAIHONG_VOL_DEFAULT_FIXED   (-6 * 65536)

typedef struct _CAIHONG_AUD_HW CAIHONG_AUD_HW;

VOID     CaihongAudLog(const char *msg);
VOID     CaihongAudLogKv(const char *tag, ULONG a, ULONG b, ULONG c, ULONG d);

NTSTATUS CaihongAudHwCreate(CAIHONG_AUD_HW **OutHw);
VOID     CaihongAudHwDestroy(CAIHONG_AUD_HW *Hw);

NTSTATUS CaihongAudHwAttachRing(
    CAIHONG_AUD_HW *Hw,
    PVOID           RingVa,
    ULONG           RingSize,
    ULONG           NotificationCount,
    ULONG          *OutFifoBytes
);
VOID     CaihongAudHwDetachRing(CAIHONG_AUD_HW *Hw);
NTSTATUS CaihongAudHwStartStream(CAIHONG_AUD_HW *Hw);
VOID     CaihongAudHwStopStream(CAIHONG_AUD_HW *Hw, BOOLEAN ResetPosition);
VOID     CaihongAudHwGetPosition(CAIHONG_AUD_HW *Hw, ULONGLONG *OutPlay, ULONGLONG *OutWrite);
NTSTATUS CaihongAudHwRegisterEvent(CAIHONG_AUD_HW *Hw, PKEVENT Event);
NTSTATUS CaihongAudHwUnregisterEvent(CAIHONG_AUD_HW *Hw, PKEVENT Event);

LONG     CaihongAudHwGetVolume(CAIHONG_AUD_HW *Hw, LONG Channel);
VOID     CaihongAudHwSetVolume(CAIHONG_AUD_HW *Hw, LONG Channel, LONG LevelFixedDb);
BOOLEAN  CaihongAudHwGetMute(CAIHONG_AUD_HW *Hw, LONG Channel);
VOID     CaihongAudHwSetMute(CAIHONG_AUD_HW *Hw, LONG Channel, BOOLEAN Muted);

/* Built-in Dual-Mic Stereo Array Capture (WCD9395 + SWR TX + AudioReach CODEC_TX3) */
NTSTATUS CaihongAudHwCapAttachRing(
    CAIHONG_AUD_HW *Hw,
    PVOID           RingVa,
    ULONG           RingSize,
    ULONG           NotificationCount,
    ULONG          *OutFifoBytes
);
VOID     CaihongAudHwCapDetachRing(CAIHONG_AUD_HW *Hw);
NTSTATUS CaihongAudHwCapStartStream(CAIHONG_AUD_HW *Hw);
VOID     CaihongAudHwCapStopStream(CAIHONG_AUD_HW *Hw, BOOLEAN ResetPosition);
VOID     CaihongAudHwCapGetPosition(CAIHONG_AUD_HW *Hw, ULONGLONG *OutWrite, ULONGLONG *OutRead);
NTSTATUS CaihongAudHwCapRegisterEvent(CAIHONG_AUD_HW *Hw, PKEVENT Event);
NTSTATUS CaihongAudHwCapUnregisterEvent(CAIHONG_AUD_HW *Hw, PKEVENT Event);

LONG     CaihongAudHwCapGetVolume(CAIHONG_AUD_HW *Hw, LONG Channel);
VOID     CaihongAudHwCapSetVolume(CAIHONG_AUD_HW *Hw, LONG Channel, LONG LevelFixedDb);
BOOLEAN  CaihongAudHwCapGetMute(CAIHONG_AUD_HW *Hw, LONG Channel);
VOID     CaihongAudHwCapSetMute(CAIHONG_AUD_HW *Hw, LONG Channel, BOOLEAN Muted);

#ifdef __cplusplus
}
#endif
