// SPDX-License-Identifier: MIT
// CaihongWindowsPrep.h — Deferred Windows 11 ARM64 hardware bring-up protocol.
//
// In the unified Windows 11 + macOS 27 UEFI image, apps_smmu USB0/QUP bypass
// routes, WCN7850 PMIC rails, USB-C Host PHY/DWC3 init, and PCIe0 RC/ECAM
// bring-up must NOT run during DXE init because macOS drivers (Sm8550AppsSmmu,
// PadUsbDwc3, PadTouchTransport, WCN7850 PCIe0) reject pre-routed SIDs or
// expect PCIe0/WCN7850 in cold reset.
//
// CaihongPcie0Dxe installs this protocol at DXE entry without touching any
// hardware. CaihongAutoBoot.c invokes PrepareForWindows() ONLY after the user
// selects Windows 11 (or WinPE), preserving 100% clean hardware state for macOS.
#ifndef CAIHONG_WINDOWS_PREP_H
#define CAIHONG_WINDOWS_PREP_H

#include <Uefi.h>

#define CAIHONG_WINDOWS_PREP_PROTOCOL_GUID \
  { 0x9f6b4e12, 0x8650, 0x4a1d, { 0x91, 0xa2, 0x43, 0x48, 0x57, 0x49, 0x4e, 0x01 } }

#define CAIHONG_WINDOWS_PREP_REVISION  0x00010000U

typedef struct _CAIHONG_WINDOWS_PREP_PROTOCOL CAIHONG_WINDOWS_PREP_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *CAIHONG_WINDOWS_PREP_RUN)(
  IN CAIHONG_WINDOWS_PREP_PROTOCOL  *This
  );

struct _CAIHONG_WINDOWS_PREP_PROTOCOL {
  UINT32                    Revision;
  CAIHONG_WINDOWS_PREP_RUN  PrepareForWindows;
};

#endif
