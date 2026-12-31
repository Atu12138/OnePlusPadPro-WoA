// SPDX-License-Identifier: MIT
// CaihongMacOsPrep.h — Deferred macOS 27 hardware preparation protocol.
//
// CaihongMacOsPrepDxe installs this protocol at DXE entry without touching any
// hardware. CaihongAutoBoot.c invokes PrepareForMacOs() ONLY after the user
// selects macOS 27, right before DarwinBoot, so the boot menu keeps the
// pristine hardware state left by the firmware / Windows handoff.
//
// PrepareForMacOs() performs open-source OPD2404 (SM8650 / caihong):
//   1. RPMh CMD_DB + RSC DRV2 proxy votes for ADSP ARC rails (xo.lvl, lcx.lvl,
//      lmx.lvl) and display proxy domains (mxa.lvl, mmcx.lvl, mm.lvl) when present.
//   2. AOSS QMP message {class: image, res: load_state, name: adsp, val: on}.
//   3. FULL_ADSP PIL bring-up from the "modem_a" GPT partition (fallback: any
//      volume holding \image\adsp_dtb.mdt + \image\adsp.mdt): PAS_SHUTDOWN 1/36,
//      ELF split-MDT load of adsp_dtb (PAS 36 @ 0x9DE80000) and adsp firmware
//      (PAS 1 @ 0x9DF00000), PAS_INIT_IMAGE / PAS_MEM_SETUP / PAS_AUTH_AND_RESET.
// Every failure is logged and returned; the loader never blocks macOS boot.
#ifndef CAIHONG_MACOS_PREP_H
#define CAIHONG_MACOS_PREP_H

#include <Uefi.h>

#define CAIHONG_MACOS_PREP_PROTOCOL_GUID \
  { 0x9f6b4e12, 0x8650, 0x4a1d, { 0x91, 0xa2, 0x43, 0x48, 0x4d, 0x41, 0x43, 0x01 } }

#define CAIHONG_MACOS_PREP_REVISION  0x00010000U

typedef struct _CAIHONG_MACOS_PREP_PROTOCOL CAIHONG_MACOS_PREP_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *CAIHONG_MACOS_PREP_RUN)(
  IN CAIHONG_MACOS_PREP_PROTOCOL  *This
  );

struct _CAIHONG_MACOS_PREP_PROTOCOL {
  UINT32                  Revision;
  CAIHONG_MACOS_PREP_RUN  PrepareForMacOs;
};

#endif
