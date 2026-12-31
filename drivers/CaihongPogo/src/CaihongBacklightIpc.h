#pragma once
/*
 * CaihongBacklightIpc.h - Shared kernel callback & user-mode IOCTL protocol
 * for OPD2404 dual-KTZ8866 hardware backlight control.
 */
#include <stdint.h>

#define CAIHONG_BL_CB_NAME          L"\\Callback\\CaihongBacklight"
#define CAIHONG_BL_DEV_NAME         L"\\Device\\CaihongBacklight"
#define CAIHONG_BL_DOS_NAME         L"\\DosDevices\\CaihongBacklight"
#define CAIHONG_BL_IPC_MAGIC        0x4341424CU /* 'CABL' */

#define CAIHONG_BL_CMD_GET          1U
#define CAIHONG_BL_CMD_SET_LEVEL    2U /* Value = 0..2047 logical bl_lvl */
#define CAIHONG_BL_CMD_SET_PCT      3U /* Value = 0..100 percent */
#define CAIHONG_BL_CMD_STEP         4U /* Step  = +1 (brighter) or -1 (dimmer) */
#define CAIHONG_BL_CMD_POWER        5U /* Value = 0 (off), 1 (on), 2 (dim) */

/* Buffered IOCTL on \\.\CaihongBacklight (FILE_DEVICE_BATTERY=0x29, func=0x901, METHOD_BUFFERED) */
#define IOCTL_CAIHONG_BACKLIGHT     0x00292404U

typedef struct _CAIHONG_BL_REQ {
    uint32_t Magic;
    uint32_t Cmd;
    int32_t  Value;     /* IN: level/pct/step/power; OUT: current logical level (0..2047) */
    uint32_t Percent;   /* OUT: current brightness percent (0..100) */
    uint32_t PowerOn;   /* OUT: 1=on, 0=off */
    int32_t  Status;    /* OUT: 0=OK, <0=err */
} CAIHONG_BL_REQ;
