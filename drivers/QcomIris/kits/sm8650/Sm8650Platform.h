/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* OnePlus Pad Pro (caihong / OPD2404, SM8650) video platform constants from the live FDT (device_dump/sysinfo/live.dts):
 *   video-codec@aa00000  interrupts <GIC_SPI 0xae>, iommus 0x1940..0x1947, firmware-name vpu33_4v
 *   videocc@aaf0000      reg 0xaaf0000 (0x10000)          gcc: reg 0x100000 (0x1f0000)
 *   video_mem@9bb00000   8 MiB carveout for PAS 9          cmd-db 0x81c60000, apps_rsc 0x17a20000
 */
#ifndef SM8650_PLATFORM_H
#define SM8650_PLATFORM_H
#ifdef __cplusplus
extern "C" {
#endif
#define SM8650_VIDEO_VPU_BASE 0x0aa00000ULL
#define SM8650_VIDEO_VPU_SIZE 0x000f0000ULL
#define SM8650_VIDEO_SPI 174U                       /* GIC_SPI 0xae -> GSIV 206 */
#define SM8650_VIDEO_PAS_ID 9U
#define SM8650_VIDEO_FW_NAME L"vpu33_4v.mbn"
#define SM8650_VIDEO_FW_PATH L"\\??\\C:\\Windows\\System32\\drivers\\qcomiris\\vpu33_4v.mbn"
#define SM8650_VIDEO_SID_COMMAND 0x1940U
#define SM8650_VIDEO_SID_PIXEL 0x1947U
#define SM8650_PA_APPS_RSC 0x17A20000ULL
#define SM8650_SZ_APPS_RSC 0x00010000U
#define SM8650_PA_CMD_DB 0x81C60000ULL
#define SM8650_SZ_CMD_DB 0x00020000U
#define SM8650_PA_VIDEO_CARVEOUT 0x9BB00000ULL
#define SM8650_SZ_VIDEO_CARVEOUT 0x00800000U
#define SM8650_VIDEO_MVS0_HZ 1305000000U
#define SM8650_VIDEO_LEVEL_NOMINAL 256U
/* SM8650 VPU3.3 fixed device pages (SMMU SIDs above the dynamic IOVA window). */
#define SM8650_DEVICE_TIMER_IOVA 0xffade000U
#define SM8650_DEVICE_FENCE_IOVA 0xffadf000U
#define SM8650_DEVICE_AON_IOVA 0xffae0000U
#define SM8650_DEVICE_TIMER_PA 0x17421000ULL
#define SM8650_DEVICE_FENCE_PA 0x00508000ULL
#define SM8650_DEVICE_AON_PA 0x0aae0000ULL
#ifdef __cplusplus
}
#endif
#endif
