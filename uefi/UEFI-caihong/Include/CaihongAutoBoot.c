#include <Guid/FileInfo.h>
#include <Guid/GlobalVariable.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/ScsiPassThruExt.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/UfsDeviceConfig.h>
#include <Protocol/UfsHostController.h>
#include "CaihongBootGuard.h"
#include "CaihongWindowsPrep.h"
#include "CaihongMacOsPrep.h"
#include <Protocol/UniXNULoader.h>
#define SHARKY_UEFI_TYPES 1
#include "SharkyBootMenu.h"
#include "SharkyBootConfig.h"
#include "SharkySlotCore.h"

#if defined(SHENG_VRAM_TEST)
#include "ShengVram.h"
#endif

/* 4-arg ARM SMCCC 1.1 SMC helper for Qualcomm SCM (SDI disable + TCSR dload clear) */
STATIC UINT64 __attribute__((noinline))
ShengSmcCall4 (
  IN  UINT64  Fid,
  IN  UINT64  Arg1,
  IN  UINT64  Arg2,
  IN  UINT64  Arg3,
  OUT UINT64 *OutR1 OPTIONAL
  )
{
  register UINT64 X0 __asm__("x0") = Fid;
  register UINT64 X1 __asm__("x1") = Arg1;
  register UINT64 X2 __asm__("x2") = Arg2;
  register UINT64 X3 __asm__("x3") = Arg3;
  register UINT64 X4 __asm__("x4") = 0;
  register UINT64 X5 __asm__("x5") = 0;
  register UINT64 X6 __asm__("x6") = 0;
  register UINT64 X7 __asm__("x7") = 0;
  __asm__ volatile (
    "dsb sy\n\tsmc #0"
    : "+r"(X0), "+r"(X1), "+r"(X2), "+r"(X3), "+r"(X4), "+r"(X5), "+r"(X6), "+r"(X7)
    :
    : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory"
    );
  if (OutR1 != NULL) {
    *OutR1 = X1;
  }
  return X0;
}

/* Disable Qualcomm SM8550 SDI (System Debug Image) & clear TCSR_BOOT_MISC_DETECT (0x01FD9000)
 * download cookie before issuing a warm/watchdog reset.
 * Matches mainline Linux drivers/firmware/qcom/qcom_scm.c + sm8550.dtsi (&tcsr 0x19000 = 0x01FD9000):
 * without disabling SDI, warm reset / WDT reset on ColorOS 3 traps in SDI/ramdump black-screen hang! */
STATIC VOID
ShengClearDloadAndSdi (VOID)
{
  UINT64 R1_64 = 0, R1_32 = 0, R1 = 0;
  /* QCOM_SCM_SVC_INFO (0x06), QCOM_SCM_INFO_IS_CALL_AVAIL (0x01) -> 0x0601 */
  UINT64 R0_64 = ShengSmcCall4 (0xC2000601ULL, 1ULL, 0x02000601ULL, 0ULL, &R1_64);
  UINT64 R0_32 = ShengSmcCall4 (0x82000601ULL, 1ULL, 0x02000601ULL, 0ULL, &R1_32);
  UINT64 ScmBase;
  if (R0_64 == 0ULL && R1_64 == 1ULL) {
    ScmBase = 0xC2000000ULL;
  } else if (R0_32 == 0ULL && R1_32 == 1ULL) {
    ScmBase = 0x82000000ULL;
  } else {
    ScmBase = 0xC2000000ULL;
  }

  /* 1. QCOM_SCM_SVC_BOOT (0x01) | QCOM_SCM_BOOT_SDI_CONFIG (0x09): disable_wdog_debug=1, disable_sdi=0 */
  (VOID)ShengSmcCall4 (ScmBase | 0x0109ULL, 2ULL, 1ULL, 0ULL, &R1);
  /* 2. QCOM_SCM_SVC_IO (0x05) | QCOM_SCM_IO_WRITE (0x02): clear SM8550 TCSR_BOOT_MISC_DETECT (0x01FD9000) */
  (VOID)ShengSmcCall4 (ScmBase | 0x0502ULL, 2ULL, 0x01FD9000ULL, 0ULL, &R1);
  /* 3. Legacy QCOM_SCM_BOOT_SET_DLOAD_MODE (0x10): args[0]=0x10, args[1]=0 */
  (VOID)ShengSmcCall4 (ScmBase | 0x0110ULL, 2ULL, 0x10ULL, 0ULL, &R1);
}

/* Write standard Android Bootloader Control Block (BCB) to LUN 0 misc (LBA 1024).
 * Works safely on ColorOS 1, 2, and 3 without touching PMIC SDAM (which triggers
 * 9008 EDL on ColorOS 3 if written with 0x04). */
STATIC EFI_STATUS
ShengWriteMiscBcb (IN CONST CHAR8 *Command)
{
  EFI_STATUS  Status;
  UINTN       HandleCount = 0;
  EFI_HANDLE  *Handles = NULL;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status) || Handles == NULL) {
    return Status;
  }

  EFI_STATUS WriteStatus = EFI_NOT_FOUND;
  for (UINTN I = 0; I < HandleCount; I++) {
    EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo)) ||
        BlkIo == NULL || BlkIo->Media == NULL || !BlkIo->Media->MediaPresent) {
      continue;
    }
    /* LUN 0 whole-disk handle: raw disk (not logical partition), 4096B blocks, >40 GiB */
    if (!BlkIo->Media->LogicalPartition &&
        BlkIo->Media->BlockSize == 4096 &&
        BlkIo->Media->LastBlock > 10000000ULL) {
      UINT8 *Buf = AllocateZeroPool (4096);
      if (Buf != NULL) {
        UINTN CmdLen = AsciiStrLen (Command);
        if (CmdLen > 31) CmdLen = 31;
        CopyMem (Buf, Command, CmdLen);
        WriteStatus = BlkIo->WriteBlocks (BlkIo, BlkIo->Media->MediaId, CAIHONG_MISC_LBA, 4096, Buf);
        if (!EFI_ERROR (WriteStatus)) {
          BlkIo->FlushBlocks (BlkIo);
        }
        FreePool (Buf);
      }
      break;
    }
  }
  FreePool (Handles);
  return WriteStatus;
}

STATIC VOID
ShengSetPmicRebootReason (IN UINT8 Reason)
{
  struct br_arbiter Arbiter = {
    (volatile uint32_t *)(UINTN)0x0C400000ULL,
    (volatile uint32_t *)(UINTN)0x0C42D000ULL,
    0
  };
  struct br_found Found;
  if (br_find (&Arbiter, &Found) == 0 && Found.owner == Arbiter.ee) {
    uint8_t Before = 0, After = 0;
    int Rc = br_set_reboot_reason (
               (volatile uint32_t *)(UINTN)0x0C440000ULL,
               (volatile uint32_t *)(UINTN)0x0C500000ULL,
               &Arbiter, Found.apid, Reason, &Before, &After
               );
    DEBUG ((DEBUG_ERROR, "[REBOOT] SDAM0 0x71:0x48 apid=%d reason=%u rc=%d (0x%02x->0x%02x)\n",
            Found.apid, (UINT32)Reason, Rc, (UINT32)Before, (UINT32)After));
  }
}

STATIC VOID
ShengBcbReboot (IN CONST CHAR8 *Command)
{
  (VOID)ShengWriteMiscBcb (Command);
  if (SharkyStrCaseEq (Command, "bootonce-bootloader")) {
    /* Hardware-verified on ColorOS 3 OS3.0.303.0: abl_a ignores misc "bootonce-bootloader"
     * and enters Fastboot cleanly in 4s via PMK8550 SDAM0 0x71:0x48 mode-bootloader (2)
     * + ClearDloadAndSdi + cold PSCI_SYSTEM_RESET (identical to Linux /bin/rebootbl). */
    ShengSetPmicRebootReason (BR_REBOOT_BOOTLOADER);
  } else {
    ShengSetPmicRebootReason (BR_REBOOT_NORMAL);
  }
  ShengClearDloadAndSdi ();
  CaihongWatchdogCall (0x84000009ULL, 0, 0); /* PSCI SYSTEM_RESET */
  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
}

/* Single-slot multi-OS cold-reset-proof reboot into stock ColorOS kernel in the SAME active slot:
 *   1. Write 4-byte one-shot magic ("SHKY" = 0x594B4853) to PMK8550 SDAM2 (PPID=0x085,
 *      bytes 0x70..0x73) via SPMI Arbiter v7 and verify readback.
 *      Hardware-verified 100% survival across cold PSCI_SYSTEM_RESET (zero DRAM loss,
 *      zero PSCI_SYSTEM_RESET2 warm-reset hang!).
 *   2. Clear SDAM0 0x71:0x48 reboot-reason (normal boot) and misc BCB ("").
 *   3. Disable SDI + clear TCSR_BOOT_MISC_DETECT (0x01FD9000) and issue cold PSCI_SYSTEM_RESET. */
STATIC VOID
ShengWarmRebootToHyperOs (VOID)
{
  struct br_arbiter Arbiter = {
    (volatile uint32_t *)(UINTN)0x0C400000ULL,
    (volatile uint32_t *)(UINTN)0x0C42D000ULL,
    0
  };
  struct br_found Found;
  if (br_find_ppid (&Arbiter, BR_SDAM2_PPID, &Found) == 0 && Found.owner == Arbiter.ee) {
    uint32_t After = 0;
    int Rc = br_set_dualboot_magic (
               (volatile uint32_t *)(UINTN)0x0C440000ULL,
               (volatile uint32_t *)(UINTN)0x0C500000ULL,
               &Arbiter, Found.apid, BR_DUALBOOT_MAGIC, &After
               );
    DEBUG ((DEBUG_ERROR, "[HYPEROS] SDAM2 0x85:0x70 apid=%d rc=%d magic=0x%08x\n",
            Found.apid, Rc, After));
  } else {
    DEBUG ((DEBUG_ERROR, "[HYPEROS] ERR: PMK8550 SDAM2 (PPID=0x085) not found!\n"));
  }

  ShengSetPmicRebootReason (BR_REBOOT_NORMAL);
  (VOID)ShengWriteMiscBcb ("");
  ShengClearDloadAndSdi ();
  CaihongWatchdogCall (0x84000009ULL, 0, 0); /* Cold PSCI 0.2 SYSTEM_RESET */
  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
}

/* Pre-boot safety net for Windows 11 26H2 partmgr.sys pelba bug:
 * Repairs any raw 4K-sector UFS LUN whose Primary GPT Header (LBA 1) has
 * PartitionEntryLBA != 2 while the valid partition array sits at LBA 2. */
STATIC VOID
ShengRepairAllUfsGptHeaders (VOID)
{
  UINTN       HandleCount = 0;
  EFI_HANDLE  *Handles = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles)) ||
      Handles == NULL) {
    return;
  }
  UINT8 *Buf = AllocateZeroPool (6U * 4096U);
  if (Buf == NULL) {
    FreePool (Handles);
    return;
  }
  for (UINTN I = 0; I < HandleCount; I++) {
    EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo)) ||
        BlkIo == NULL || BlkIo->Media == NULL || !BlkIo->Media->MediaPresent ||
        BlkIo->Media->LogicalPartition || BlkIo->Media->BlockSize != 4096 ||
        BlkIo->Media->LastBlock < 32ULL) {
      continue;
    }
    if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, 0ULL, 6U * 4096U, Buf))) {
      continue;
    }
    UINT8 *Hdr = Buf + 4096U;
    if (CompareMem (Hdr, "EFI PART", 8) != 0) {
      continue;
    }
    UINT32 Hsz   = *(UINT32 *)(Hdr + 12);
    UINT64 Pelba = *(UINT64 *)(Hdr + 72);
    UINT32 Npe   = *(UINT32 *)(Hdr + 80);
    UINT32 Pesz  = *(UINT32 *)(Hdr + 84);
    UINT32 Pecrc = *(UINT32 *)(Hdr + 88);
    if (Hsz != 92U || Pesz != 128U || Npe == 0U || Npe > 128U || (Npe * Pesz) > 4U * 4096U) {
      continue;
    }
    UINT32 Crc2 = 0;
    if (Pelba != 2ULL && !EFI_ERROR (gBS->CalculateCrc32 (Buf + 2U * 4096U, Npe * Pesz, &Crc2)) && Crc2 == Pecrc) {
      *(UINT64 *)(Hdr + 72) = 2ULL;
      *(UINT32 *)(Hdr + 16) = 0U;
      UINT32 NewHcrc = 0;
      if (!EFI_ERROR (gBS->CalculateCrc32 (Hdr, 92U, &NewHcrc))) {
        *(UINT32 *)(Hdr + 16) = NewHcrc;
        if (!EFI_ERROR (BlkIo->WriteBlocks (BlkIo, BlkIo->Media->MediaId, 1ULL, 4096U, Hdr))) {
          BlkIo->FlushBlocks (BlkIo);
          DEBUG ((DEBUG_ERROR, "[GPT-GUARD] UEFI fixed LUN handle[%u] pelba %llu->2 hcrc=0x%08x\n",
                  (UINT32)I, Pelba, NewHcrc));
        }
      }
    }
  }
  FreePool (Buf);
  FreePool (Handles);
}

/* Locate active UEFI Graphics Output Protocol (GOP). */
STATIC EFI_GRAPHICS_OUTPUT_PROTOCOL *
ShengLocateGop (VOID)
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop = NULL;
  if (gST != NULL && gST->ConsoleOutHandle != NULL) {
    if (!EFI_ERROR (gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop)) &&
        Gop != NULL && Gop->Mode != NULL && Gop->Mode->Info != NULL) {
      return Gop;
    }
    Gop = NULL;
  }
  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) &&
      Gop != NULL && Gop->Mode != NULL && Gop->Mode->Info != NULL) {
    return Gop;
  }
  return NULL;
}

/* Completely hide/clear the entire display to pure solid black (0x00000000)
 * before booting Windows/Linux or rebooting to ColorOS. */
STATIC VOID
ShengClearScreenToBlack (IN EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop)
{
  if (Gop == NULL) {
    Gop = ShengLocateGop ();
  }

  if (Gop != NULL && Gop->Mode != NULL && Gop->Mode->Info != NULL) {
    UINT32 Width  = Gop->Mode->Info->HorizontalResolution;
    UINT32 Height = Gop->Mode->Info->VerticalResolution;
    UINT32 Stride = Gop->Mode->Info->PixelsPerScanLine;
    if (Stride < Width) {
      Stride = Width;
    }

    if (Gop->Mode->FrameBufferBase != 0 && Gop->Mode->FrameBufferSize > 0 &&
        Gop->Mode->Info->PixelFormat != PixelBltOnly) {
      UINTN ExpectedBytes = (UINTN)Height * (UINTN)Stride * sizeof (UINT32);
      if (Gop->Mode->FrameBufferSize >= ExpectedBytes && ExpectedBytes > 0) {
        SHARKY_FB DirectFb;
        DirectFb.Pixels = (UINT32 *)(UINTN)Gop->Mode->FrameBufferBase;
        DirectFb.Width  = Width;
        DirectFb.Height = Height;
        DirectFb.Stride = Stride;
        DirectFb.Format = SharkyPixelBgrx;
        SharkyMenuClearFramebuffer (&DirectFb);
      } else {
        ZeroMem ((VOID *)(UINTN)Gop->Mode->FrameBufferBase, (UINTN)Gop->Mode->FrameBufferSize);
      }
      WriteBackDataCacheRange ((VOID *)(UINTN)Gop->Mode->FrameBufferBase, (UINTN)Gop->Mode->FrameBufferSize);
    }

    if (Width > 0 && Height > 0 && Gop->Blt != NULL) {
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL BlackPixel;
      ZeroMem (&BlackPixel, sizeof (BlackPixel));
      (VOID)Gop->Blt (
                   Gop,
                   &BlackPixel,
                   EfiBltVideoFill,
                   0,
                   0,
                   0,
                   0,
                   Width,
                   Height,
                   0
                   );
    }
  }

  if (gST != NULL && gST->ConOut != NULL) {
    gST->ConOut->EnableCursor (gST->ConOut, FALSE);
    gST->ConOut->SetAttribute (gST->ConOut, EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK);
    gST->ConOut->ClearScreen (gST->ConOut);
  }
}

/* Flush either shadow-buffered/direct GOP framebuffer region or PixelBltOnly backing buffer to display. */
STATIC VOID
ShengPresentMenu (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop,
  IN CONST SHARKY_FB              *Fb,
  IN UINT32                       *DirectPixels OPTIONAL,
  IN BOOLEAN                       UseBltOnly,
  IN CONST SHARKY_RECT            *DirtyRect OPTIONAL
  )
{
  if (Gop == NULL || Fb == NULL || Fb->Pixels == NULL) {
    return;
  }
  INT32 X0 = 0;
  INT32 Y0 = 0;
  INT32 W  = (INT32)Fb->Width;
  INT32 H  = (INT32)Fb->Height;
  if (DirtyRect != NULL) {
    X0 = (DirtyRect->X < 0) ? 0 : DirtyRect->X;
    Y0 = (DirtyRect->Y < 0) ? 0 : DirtyRect->Y;
    INT32 X1 = DirtyRect->X + DirtyRect->W;
    INT32 Y1 = DirtyRect->Y + DirtyRect->H;
    if (X1 > (INT32)Fb->Width)  { X1 = (INT32)Fb->Width; }
    if (Y1 > (INT32)Fb->Height) { Y1 = (INT32)Fb->Height; }
    W = X1 - X0;
    H = Y1 - Y0;
    if (W <= 0 || H <= 0) {
      return;
    }
  }

  if (UseBltOnly) {
    if (Gop->Blt != NULL) {
      (VOID)Gop->Blt (
                   Gop,
                   (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)Fb->Pixels,
                   EfiBltBufferToVideo,
                   (UINTN)X0,
                   (UINTN)Y0,
                   (UINTN)X0,
                   (UINTN)Y0,
                   (UINTN)W,
                   (UINTN)H,
                   (UINTN)Fb->Stride * sizeof (UINT32)
                   );
    }
  } else if (DirectPixels != NULL && DirectPixels != Fb->Pixels) {
    /* Double-buffered present: blit completed dirty rectangle from off-screen shadow RAM
     * into live GOP scanout VRAM so the DSI panel never scans a mid-redraw frame. */
    UINTN RowBytes = (UINTN)W * sizeof (UINT32);
    for (INT32 Py = Y0; Py < Y0 + H; Py++) {
      UINTN Off = (UINTN)Py * (UINTN)Fb->Stride + (UINTN)X0;
      CopyMem (DirectPixels + Off, Fb->Pixels + Off, RowBytes);
    }
    UINT8 *StartAddr = (UINT8 *)(DirectPixels + (UINTN)Y0 * (UINTN)Fb->Stride);
    UINTN  FlushBytes = (UINTN)H * (UINTN)Fb->Stride * sizeof (UINT32);
    WriteBackDataCacheRange (StartAddr, FlushBytes);
  } else {
    UINT8 *StartAddr = (UINT8 *)(Fb->Pixels + (UINTN)Y0 * (UINTN)Fb->Stride);
    UINTN  FlushBytes = (UINTN)H * (UINTN)Fb->Stride * sizeof (UINT32);
    WriteBackDataCacheRange (StartAddr, FlushBytes);
  }
}

/* OPD2404 HARD SAFETY CONSTRAINT (single-slot BootShim.Dualboot only):
 * ShengAutoMigrateLegacyToDualbootSlot(), ShengSetUfsBootLun() and the legacy dual-slot
 * ShengSwitchActiveSlotAllLuns() are DELIBERATELY REMOVED from CaihongAutoBoot.c.
 * Stage 2 test boots live on stock GPT boot_b (tries=1) with factory ColorOS untouched on
 * boot_a; any GPT TypeGUID/Attribute rewrite or UFS bBootLunEn switch could brick or
 * silently corrupt the stock slot. ColorOS selection NEVER writes any GPT byte. */

/* Probe UFS LUN 4 boot_a / boot_b to determine ColorOS/Android availability and header os_version. */
STATIC VOID
ShengProbeAndroidSlot (
  OUT SHARKY_SWITCH_DECISION *OutDecision,
  OUT UINT32                 *OutOsVersion,
  OUT BOOLEAN                *OutIsDualboot
  )
{
  if (OutDecision != NULL)  { *OutDecision  = SharkySwitchNoAction; }
  if (OutOsVersion != NULL) { *OutOsVersion = 0U; }
  if (OutIsDualboot != NULL) { *OutIsDualboot = FALSE; }

  UINTN       HandleCount = 0;
  EFI_HANDLE  *Handles = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles)) ||
      Handles == NULL || HandleCount == 0) {
    return;
  }

  UINTN  EntriesBufSz = (UINTN)SHARKY_GPT_MAX_ENTRIES * (UINTN)SHARKY_GPT_ENTRY_SIZE;
  UINT8 *PrimHdr    = AllocateZeroPool (SHARKY_GPT_SECTOR_SIZE);
  UINT8 *BootHdrA   = AllocateZeroPool (2U * SHARKY_GPT_SECTOR_SIZE);
  UINT8 *BootHdrB   = AllocateZeroPool (2U * SHARKY_GPT_SECTOR_SIZE);
  UINT8 *Entries    = AllocateZeroPool (EntriesBufSz);

  if (PrimHdr != NULL && BootHdrA != NULL && BootHdrB != NULL && Entries != NULL) {
    for (UINTN I = 0; I < HandleCount; I++) {
      EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
      if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo)) ||
          BlkIo == NULL || BlkIo->Media == NULL || !BlkIo->Media->MediaPresent ||
          BlkIo->Media->LogicalPartition || BlkIo->Media->BlockSize != SHARKY_GPT_SECTOR_SIZE ||
          BlkIo->Media->LastBlock < 32ULL) {
        continue;
      }
      if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, 1ULL, SHARKY_GPT_SECTOR_SIZE, PrimHdr))) {
        continue;
      }
      UINT32 Hsz = 0, Npe = 0;
      UINT64 AltLba = 0, Pelba = 0;
      if (!SharkyValidateGptPrimary (PrimHdr, NULL, &Hsz, &Npe, &AltLba, &Pelba)) {
        continue;
      }
      UINT64 EntryBlocks = (((UINT64)Npe * SHARKY_GPT_ENTRY_SIZE) + (SHARKY_GPT_SECTOR_SIZE - 1ULL)) / SHARKY_GPT_SECTOR_SIZE;
      if (Pelba < 2ULL || Pelba + EntryBlocks > BlkIo->Media->LastBlock ||
          EntryBlocks * SHARKY_GPT_SECTOR_SIZE > EntriesBufSz) {
        continue;
      }
      if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Pelba, (UINTN)(EntryBlocks * SHARKY_GPT_SECTOR_SIZE), Entries))) {
        continue;
      }
      if (!SharkyValidateGptPrimary (PrimHdr, Entries, &Hsz, &Npe, &AltLba, &Pelba)) {
        continue;
      }
      SHARKY_GPT_BOOT_INFO BootA, BootB;
      if (!SharkyFindBootAbEntries (Entries, Npe, &BootA, &BootB)) {
        continue;
      }
      SHARKY_SLOT ActiveSlot = SharkyDetectActiveSlot (BootA.Attributes, BootB.Attributes);
      SHARKY_BOOTIMG_KIND KindA = SharkyBootImgUnknown;
      SHARKY_BOOTIMG_KIND KindB = SharkyBootImgUnknown;
      UINT32 OsVerA = 0U, OsVerB = 0U;

      if (BootA.StartLba > 0ULL && BootA.StartLba + 1ULL <= BlkIo->Media->LastBlock &&
          !EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, BootA.StartLba, 2U * SHARKY_GPT_SECTOR_SIZE, BootHdrA))) {
        KindA  = SharkyClassifyBootImage (BootHdrA, BootHdrA + SHARKY_GPT_SECTOR_SIZE);
        OsVerA = SharkyReadLe32 (BootHdrA + 16U);
      }
      if (BootB.StartLba > 0ULL && BootB.StartLba + 1ULL <= BlkIo->Media->LastBlock &&
          !EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, BootB.StartLba, 2U * SHARKY_GPT_SECTOR_SIZE, BootHdrB))) {
        KindB  = SharkyClassifyBootImage (BootHdrB, BootHdrB + SHARKY_GPT_SECTOR_SIZE);
        OsVerB = SharkyReadLe32 (BootHdrB + 16U);
      }

      SHARKY_SWITCH_DECISION Dec = SharkyDecideHyperOsSlotSwitch (ActiveSlot, KindA, KindB);
      if (OutDecision != NULL) { *OutDecision = Dec; }
      if (OutIsDualboot != NULL) {
        SHARKY_BOOTIMG_KIND ActiveKind = (ActiveSlot == SharkySlotA) ? KindA : KindB;
        *OutIsDualboot = (ActiveKind == SharkyBootImgDualboot) ? TRUE : FALSE;
      }
      if (OutOsVersion != NULL) {
        if (Dec == SharkySwitchToSlotA || (ActiveSlot == SharkySlotA && (Dec == SharkySwitchWarmDualboot || Dec == SharkySwitchAlreadyHyperOs))) {
          *OutOsVersion = OsVerA;
        } else if (Dec == SharkySwitchToSlotB || (ActiveSlot == SharkySlotB && (Dec == SharkySwitchWarmDualboot || Dec == SharkySwitchAlreadyHyperOs))) {
          *OutOsVersion = OsVerB;
        }
      }
      break;
    }
  }

  if (PrimHdr != NULL)  { FreePool (PrimHdr); }
  if (BootHdrA != NULL) { FreePool (BootHdrA); }
  if (BootHdrB != NULL) { FreePool (BootHdrB); }
  if (Entries != NULL)  { FreePool (Entries); }
  FreePool (Handles);
}

/* Reliable ColorOS 16 boot with STRICT ZERO-GPT-WRITE policy on OPD2404:
 *   - Phase 3 single-slot BootShim.Dualboot active (ActiveKind == SharkyBootImgDualboot):
 *     PMK8550 SDAM2 0x085:0x70 = "SHKY" one-shot mailbox + clear SDAM0/BCB + SDI off + cold reset.
 *   - Any other state (Phase 2 stock-GPT boot_b tries=1 test image, or fastboot boot on stock slot):
 *     clear SDAM0 reason (normal), clear misc BCB, disable SDI + TCSR dload cookie, cold reset.
 *     Qualcomm XBL/ABL exhausts boot_b (tries=1) and automatically falls back to factory boot_a ColorOS.
 *   - NEVER calls ShengAutoMigrateLegacyToDualbootSlot / ShengSwitchActiveSlotAllLuns /
 *     ShengSetUfsBootLun; NEVER writes UFS LUN0/LUN4 GPT headers or partition attributes. */
STATIC VOID
ShengBootHyperOs (VOID)
{
  BOOLEAN     UseWarmDualboot = FALSE;
  UINTN       HandleCount = 0;
  EFI_HANDLE  *Handles = NULL;

  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles)) &&
      Handles != NULL && HandleCount > 0) {
    UINTN  EntriesBufSz = (UINTN)SHARKY_GPT_MAX_ENTRIES * (UINTN)SHARKY_GPT_ENTRY_SIZE;
    UINT8 *PrimHdr      = AllocateZeroPool (SHARKY_GPT_SECTOR_SIZE);
    UINT8 *BootHdrBuf   = AllocateZeroPool (2U * SHARKY_GPT_SECTOR_SIZE);
    UINT8 *Entries      = AllocateZeroPool (EntriesBufSz);

    if (PrimHdr != NULL && BootHdrBuf != NULL && Entries != NULL) {
      for (UINTN I = 0; I < HandleCount; I++) {
        EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
        if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo)) ||
            BlkIo == NULL || BlkIo->Media == NULL || !BlkIo->Media->MediaPresent ||
            BlkIo->Media->LogicalPartition || BlkIo->Media->BlockSize != SHARKY_GPT_SECTOR_SIZE ||
            BlkIo->Media->LastBlock < 32ULL) {
          continue;
        }
        if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, 1ULL, SHARKY_GPT_SECTOR_SIZE, PrimHdr))) {
          continue;
        }
        UINT32 Hsz = 0, Npe = 0;
        UINT64 AltLba = 0, Pelba = 0;
        if (!SharkyValidateGptPrimary (PrimHdr, NULL, &Hsz, &Npe, &AltLba, &Pelba)) {
          continue;
        }
        UINT64 EntryBlocks = (((UINT64)Npe * SHARKY_GPT_ENTRY_SIZE) + (SHARKY_GPT_SECTOR_SIZE - 1ULL)) / SHARKY_GPT_SECTOR_SIZE;
        if (Pelba < 2ULL || Pelba + EntryBlocks > BlkIo->Media->LastBlock ||
            EntryBlocks * SHARKY_GPT_SECTOR_SIZE > EntriesBufSz) {
          continue;
        }
        if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Pelba, (UINTN)(EntryBlocks * SHARKY_GPT_SECTOR_SIZE), Entries))) {
          continue;
        }
        if (!SharkyValidateGptPrimary (PrimHdr, Entries, &Hsz, &Npe, &AltLba, &Pelba)) {
          continue;
        }
        SHARKY_GPT_BOOT_INFO BootA, BootB;
        if (!SharkyFindBootAbEntries (Entries, Npe, &BootA, &BootB)) {
          continue;
        }
        SHARKY_SLOT ActiveSlot = SharkyDetectActiveSlot (BootA.Attributes, BootB.Attributes);
        SHARKY_BOOTIMG_KIND ActiveKind = SharkyBootImgUnknown;
        UINT64 ActiveStart = (ActiveSlot == SharkySlotA) ? BootA.StartLba : BootB.StartLba;
        if (ActiveStart > 0ULL && ActiveStart + 1ULL <= BlkIo->Media->LastBlock &&
            !EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, ActiveStart, 2U * SHARKY_GPT_SECTOR_SIZE, BootHdrBuf))) {
          ActiveKind = SharkyClassifyBootImage (BootHdrBuf, BootHdrBuf + SHARKY_GPT_SECTOR_SIZE);
        }
        UseWarmDualboot = (ActiveKind == SharkyBootImgDualboot) ? TRUE : FALSE;
        DEBUG ((DEBUG_ERROR, "[HYPEROS] Active slot_%a kind=%u -> %a (zero GPT writes)\n",
                (ActiveSlot == SharkySlotA) ? "a" : "b", (UINT32)ActiveKind,
                UseWarmDualboot ? "SDAM2 SHKY warm reboot" : "SDAM0/BCB cold reset + XBL tries fallback"));
        break;
      }
    }
    if (PrimHdr != NULL)    { FreePool (PrimHdr); }
    if (BootHdrBuf != NULL) { FreePool (BootHdrBuf); }
    if (Entries != NULL)    { FreePool (Entries); }
    FreePool (Handles);
  } else {
    DEBUG ((DEBUG_ERROR, "[HYPEROS] BlockIo scan unavailable -> SDAM0/BCB cold reset (zero GPT writes)\n"));
  }

  if (UseWarmDualboot) {
    /* Phase 3: BootShim.Dualboot lives in the SAME single active slot as ColorOS on LUN4.
     * The SHKY mailbox survives cold PSCI_SYSTEM_RESET and tells the shim to chainload ColorOS. */
    ShengWarmRebootToHyperOs ();
  } else {
    /* Phase 2 / fastboot boot: active slot has NO Dualboot shim. Clear SDAM0/BCB, turn off
     * SDI and cold-reset. Stock ABL decrements boot_b tries=1 -> 0 and falls back to boot_a. */
    ShengBcbReboot ("");
  }
  for (;;) { gBS->Stall (1000000); }
}

/* Auto-refresh active UEFI/Dualboot slot GPT attributes (tries_remaining=7, successful=1)
 * before booting Windows/Linux so ABL never marks the active slot unbootable after 7 boots. */
STATIC VOID
ShengRefreshActiveSlotABootAttrs (VOID)
{
  UINTN       HandleCount = 0;
  EFI_HANDLE  *Handles = NULL;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles)) ||
      Handles == NULL || HandleCount == 0) {
    return;
  }

  UINTN  EntriesBufSz = (UINTN)SHARKY_GPT_MAX_ENTRIES * (UINTN)SHARKY_GPT_ENTRY_SIZE;
  UINT8 *PrimHdr    = AllocateZeroPool (SHARKY_GPT_SECTOR_SIZE);
  UINT8 *BakHdr     = AllocateZeroPool (SHARKY_GPT_SECTOR_SIZE);
  UINT8 *BootHdrBuf = AllocateZeroPool (2U * SHARKY_GPT_SECTOR_SIZE);
  UINT8 *Entries    = AllocateZeroPool (EntriesBufSz);

  if (PrimHdr != NULL && BakHdr != NULL && BootHdrBuf != NULL && Entries != NULL) {
    BOOLEAN NeedRefresh = FALSE;
    SHARKY_SLOT RefreshSlot = SharkySlotNone;

    for (UINTN I = 0; I < HandleCount; I++) {
      EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
      if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo)) ||
          BlkIo == NULL || BlkIo->Media == NULL || !BlkIo->Media->MediaPresent ||
          BlkIo->Media->LogicalPartition || BlkIo->Media->BlockSize != SHARKY_GPT_SECTOR_SIZE ||
          BlkIo->Media->LastBlock < 32ULL) {
        continue;
      }
      if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, 1ULL, SHARKY_GPT_SECTOR_SIZE, PrimHdr))) {
        continue;
      }
      UINT32 Hsz = 0, Npe = 0;
      UINT64 AltLba = 0, Pelba = 0;
      if (!SharkyValidateGptPrimary (PrimHdr, NULL, &Hsz, &Npe, &AltLba, &Pelba)) {
        continue;
      }
      UINT64 EntryBlocks = (((UINT64)Npe * SHARKY_GPT_ENTRY_SIZE) + (SHARKY_GPT_SECTOR_SIZE - 1ULL)) / SHARKY_GPT_SECTOR_SIZE;
      UINTN  EntryBytes  = (UINTN)(EntryBlocks * SHARKY_GPT_SECTOR_SIZE);
      if (Pelba < 2ULL || Pelba + EntryBlocks > BlkIo->Media->LastBlock || EntryBytes > EntriesBufSz) {
        continue;
      }
      if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Pelba, EntryBytes, Entries))) {
        continue;
      }
      if (!SharkyValidateGptPrimary (PrimHdr, Entries, &Hsz, &Npe, &AltLba, &Pelba)) {
        continue;
      }
      SHARKY_GPT_BOOT_INFO BootA, BootB;
      if (!SharkyFindBootAbEntries (Entries, Npe, &BootA, &BootB)) {
        continue;
      }
      SHARKY_SLOT ActiveSlot = SharkyDetectActiveSlot (BootA.Attributes, BootB.Attributes);
      SHARKY_GPT_BOOT_INFO *ActiveBoot = (ActiveSlot == SharkySlotB) ? &BootB : &BootA;
      SHARKY_BOOTIMG_KIND ActiveKind = SharkyBootImgUnknown;
      if (ActiveBoot->StartLba > 0ULL && ActiveBoot->StartLba + 1ULL <= BlkIo->Media->LastBlock &&
          !EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, ActiveBoot->StartLba, 2U * SHARKY_GPT_SECTOR_SIZE, BootHdrBuf))) {
        ActiveKind = SharkyClassifyBootImage (BootHdrBuf, BootHdrBuf + SHARKY_GPT_SECTOR_SIZE);
      }
      /* Only refresh tries/successful on Phase-3 Single-Slot Dualboot images;
       * never mutate sde GPT during Phase-2 standalone boot_b (tries=1) tests. */
      if (ActiveKind == SharkyBootImgDualboot &&
          SharkyShouldRefreshActiveUefiSlot (ActiveSlot, ActiveBoot->Attributes, ActiveKind)) {
        NeedRefresh = TRUE;
        RefreshSlot = ActiveSlot;
      }
      break;
    }

    if (NeedRefresh && (RefreshSlot == SharkySlotA || RefreshSlot == SharkySlotB)) {
      for (UINTN I = 0; I < HandleCount; I++) {
        EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
        if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo)) ||
            BlkIo == NULL || BlkIo->Media == NULL || !BlkIo->Media->MediaPresent ||
            BlkIo->Media->LogicalPartition || BlkIo->Media->BlockSize != SHARKY_GPT_SECTOR_SIZE ||
            BlkIo->Media->LastBlock < 32ULL) {
          continue;
        }
        if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, 1ULL, SHARKY_GPT_SECTOR_SIZE, PrimHdr))) {
          continue;
        }
        UINT32 Hsz = 0, Npe = 0;
        UINT64 AltLba = 0, Pelba = 0;
        if (!SharkyValidateGptPrimary (PrimHdr, NULL, &Hsz, &Npe, &AltLba, &Pelba)) {
          continue;
        }
        UINT64 EntryBlocks = (((UINT64)Npe * SHARKY_GPT_ENTRY_SIZE) + (SHARKY_GPT_SECTOR_SIZE - 1ULL)) / SHARKY_GPT_SECTOR_SIZE;
        UINTN  EntryBytes  = (UINTN)(EntryBlocks * SHARKY_GPT_SECTOR_SIZE);
        if (Pelba < 2ULL || Pelba + EntryBlocks > BlkIo->Media->LastBlock || EntryBytes > EntriesBufSz) {
          continue;
        }
        if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Pelba, EntryBytes, Entries))) {
          continue;
        }
        if (!SharkyValidateGptPrimary (PrimHdr, Entries, &Hsz, &Npe, &AltLba, &Pelba)) {
          continue;
        }

        BOOLEAN BakValid = FALSE;
        UINT64  BakPelba = 0ULL;
        if (AltLba > Pelba + EntryBlocks && AltLba <= BlkIo->Media->LastBlock &&
            !EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, AltLba, SHARKY_GPT_SECTOR_SIZE, BakHdr))) {
          if (SharkyValidateGptBackup (BakHdr, AltLba, Pelba, EntryBlocks, Npe, &BakPelba)) {
            BakValid = TRUE;
          }
        }

        UINT32 Modified = SharkyRefreshSlotGptLunInPlace (
                            PrimHdr,
                            Entries,
                            Npe,
                            BakValid ? BakHdr : NULL,
                            RefreshSlot
                            );
        if (Modified == 0U) {
          continue;
        }

        (VOID)BlkIo->WriteBlocks (BlkIo, BlkIo->Media->MediaId, Pelba, EntryBytes, Entries);
        (VOID)BlkIo->WriteBlocks (BlkIo, BlkIo->Media->MediaId, 1ULL, SHARKY_GPT_SECTOR_SIZE, PrimHdr);
        if (BakValid) {
          (VOID)BlkIo->WriteBlocks (BlkIo, BlkIo->Media->MediaId, BakPelba, EntryBytes, Entries);
          (VOID)BlkIo->WriteBlocks (BlkIo, BlkIo->Media->MediaId, AltLba, SHARKY_GPT_SECTOR_SIZE, BakHdr);
        }
        BlkIo->FlushBlocks (BlkIo);
      }
    }
  }

  if (PrimHdr != NULL)    { FreePool (PrimHdr); }
  if (BakHdr != NULL)     { FreePool (BakHdr); }
  if (BootHdrBuf != NULL) { FreePool (BootHdrBuf); }
  if (Entries != NULL)    { FreePool (Entries); }
  FreePool (Handles);
}


/* Pure open-source SPMI v7 PMIC button polling for OnePlus Pad Pro (OPD2404 / SM8650):
 *   - Power Key: PMIC PON_HLOS (SID=0, PPID=0x013) INT_RT_STS (0x10) bit 7 -> Enter
 *   - RESIN (Vol+): PMIC PON_HLOS (SID=0, PPID=0x013) INT_RT_STS (0x10) bit 6 -> SCAN_UP
 *   - GPIO6 (Vol-): PM8550 GPIO6 (SID=1, PPID=0x18D) INT_RT_STS (0x10) bit 0 -> SCAN_DOWN */
STATIC UINT8 mPrevPmicBtnMask = 0xFFU;

STATIC BOOLEAN
CaihongPollPmicButtons (OUT EFI_INPUT_KEY *Key)
{
  STATIC BOOLEAN Inited = FALSE;
  STATIC INT32   PonApid = -1;
  STATIC INT32   VolApid = -1;
  struct br_arbiter Arb = {
    (volatile uint32_t *)(UINTN)0x0C400000ULL,
    (volatile uint32_t *)(UINTN)0x0C42D000ULL,
    0
  };
  if (!Inited) {
    struct br_found F;
    if (br_find_ppid (&Arb, 0x013U, &F) == 0) { PonApid = F.apid; }
    /* PM8550 GPIO6 on SID 1: PPID = (1<<8) | (0x88 + 5) = 0x18D */
    if (br_find_ppid (&Arb, 0x18DU, &F) == 0) { VolApid = F.apid; }
    Inited = TRUE;
  }
  UINT8 Mask = 0U;
  if (PonApid >= 0) {
    uint8_t Rt = 0;
    if (br_read8 ((volatile uint32_t *)(UINTN)0x0C440000ULL, &Arb, PonApid, 0x10U, &Rt) == 0) {
      if (Rt & 0x80U) { Mask |= 1U; } /* Power */
      if (Rt & 0x40U) { Mask |= 2U; } /* RESIN (Vol+) */
    }
  }
  if (VolApid >= 0) {
    uint8_t Rt = 0;
    if (br_read8 ((volatile uint32_t *)(UINTN)0x0C440000ULL, &Arb, VolApid, 0x10U, &Rt) == 0) {
      if ((Rt & 0x01U) == 0U) { Mask |= 4U; } /* Active-low GPIO6 (Vol-) */
    }
  }
  if (mPrevPmicBtnMask == 0xFFU) {
    mPrevPmicBtnMask = Mask;
    return FALSE;
  }
  UINT8 Rising = (UINT8)(Mask & (UINT8)(~mPrevPmicBtnMask));
  mPrevPmicBtnMask = Mask;
  if (Rising & 2U) {
    Key->ScanCode = SCAN_UP;
    Key->UnicodeChar = 0;
    return TRUE;
  }
  if (Rising & 4U) {
    Key->ScanCode = SCAN_DOWN;
    Key->UnicodeChar = 0;
    return TRUE;
  }
  if (Rising & 1U) {
    Key->ScanCode = SCAN_NULL;
    Key->UnicodeChar = CHAR_CARRIAGE_RETURN;
    return TRUE;
  }
  return FALSE;
}

STATIC BOOLEAN
ShengPollKey (OUT EFI_INPUT_KEY *Key)
{
  if (CaihongPollPmicButtons (Key)) { return TRUE; }
  UINTN HandleCount = 0;
  EFI_HANDLE *Handles = NULL;
  if (gST->ConIn != NULL && !EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, Key))) {
    return TRUE;
  }
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleTextInProtocolGuid, NULL, &HandleCount, &Handles))) {
    BOOLEAN Got = FALSE;
    for (UINTN I = 0; I < HandleCount && !Got; I++) {
      EFI_SIMPLE_TEXT_INPUT_PROTOCOL *In = NULL;
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleTextInProtocolGuid, (VOID **)&In))) {
        if (!EFI_ERROR (In->ReadKeyStroke (In, Key))) {
          Got = TRUE;
        }
      }
    }
    FreePool (Handles);
    return Got;
  }
  return FALSE;
}

/* ---------- Dynamic Multi-OS Discovery ---------- */

typedef enum {
  SharkyActionEfi      = 0,
  SharkyActionHyperOs  = 1,
  SharkyActionFastboot = 2,
  SharkyActionMacOs    = 5
} SHARKY_ENTRY_ACTION;

typedef struct {
  SHARKY_ENTRY_ACTION Action;
  SHARKY_MENU_ICON    Icon;
  CHAR8               Label[SHARKY_MENU_LABEL_MAX];
  CHAR8               Subtitle[SHARKY_MENU_SUB_MAX];
  CHAR8               ConfigKey[SHARKY_MENU_LABEL_MAX];
  EFI_HANDLE          FsHandle;
  UINT32              FsIndex;
  CHAR16              EfiPath[SHARKY_CFG_PATH_CAP];
  CHAR8               EfiPathAscii[SHARKY_CFG_PATH_CAP];
} SHARKY_MENU_ITEM;

/* Resolved uniXNU entry for the macOS 27 card (Args[2048] kept in BSS, not on stack). */
STATIC SHARKY_UNIXNU_ENTRY mMacOsBootEntry;
STATIC BOOLEAN              mHasMacOsBootEntry = FALSE;

typedef struct {
  UINT64 Win11Bytes;
  UINT64 MacOsBytes;
  UINT64 UserdataBytes;
} CAIHONG_STORAGE_LAYOUT;

typedef struct {
  CHAR8 Label[SHARKY_MENU_LABEL_MAX];
  CHAR8 EfiPath[SHARKY_CFG_PATH_CAP];
} SHARKY_NVRAM_HINT;

STATIC VOID
ShengUtf16ToAscii (IN CONST CHAR16 *Src, OUT CHAR8 *Dst, IN UINTN DstCap)
{
  if (Dst == NULL || DstCap == 0) { return; }
  UINTN I = 0;
  if (Src != NULL) {
    while (Src[I] != L'\0' && I + 1 < DstCap) {
      CHAR16 Ch = Src[I];
      Dst[I] = (Ch >= 0x20 && Ch <= 0x7E) ? (CHAR8)Ch : '?';
      I++;
    }
  }
  Dst[I] = '\0';
}

STATIC VOID
ShengAsciiToUtf16 (IN CONST CHAR8 *Src, OUT CHAR16 *Dst, IN UINTN DstCap)
{
  if (Dst == NULL || DstCap == 0) { return; }
  UINTN I = 0;
  if (Src != NULL) {
    while (Src[I] != '\0' && I + 1 < DstCap) {
      Dst[I] = (CHAR16)(UINT8)Src[I];
      I++;
    }
  }
  Dst[I] = L'\0';
}

STATIC BOOLEAN
ShengFileExistsOnRoot (IN EFI_FILE_PROTOCOL *Root, IN CONST CHAR16 *Path)
{
  EFI_FILE_PROTOCOL *File = NULL;
  if (Root == NULL || Path == NULL || Path[0] == L'\0') { return FALSE; }
  if (!EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0))) {
    File->Close (File);
    return TRUE;
  }
  return FALSE;
}

STATIC UINTN
ShengReadSmallFile (IN EFI_FILE_PROTOCOL *Root, IN CONST CHAR16 *Path, OUT UINT8 *Buf, IN UINTN MaxBytes)
{
  EFI_FILE_PROTOCOL *File = NULL;
  if (Root == NULL || Path == NULL || Buf == NULL || MaxBytes == 0) { return 0; }
  if (EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0))) {
    return 0;
  }
  UINTN ReadSz = MaxBytes;
  EFI_STATUS St = File->Read (File, &ReadSz, Buf);
  File->Close (File);
  return EFI_ERROR (St) ? 0 : ReadSz;
}

/* Read UEFI NVRAM BootOrder + Boot#### descriptions & file paths as dynamic label hints. */
STATIC UINT32
ShengLoadNvramBootHints (OUT SHARKY_NVRAM_HINT *Hints, IN UINT32 MaxHints)
{
  if (Hints == NULL || MaxHints == 0 || gRT == NULL) { return 0U; }
  UINT16 BootOrder[32];
  UINTN  OrderSz = sizeof (BootOrder);
  if (EFI_ERROR (gRT->GetVariable (L"BootOrder", &gEfiGlobalVariableGuid, NULL, &OrderSz, BootOrder))) {
    return 0U;
  }
  UINTN OrderCount = OrderSz / sizeof (UINT16);
  UINT32 Found = 0U;
  UINT8 *OptBuf = AllocatePool (2048);
  if (OptBuf == NULL) { return 0U; }

  for (UINTN I = 0; I < OrderCount && Found < MaxHints; I++) {
    CHAR16 VarName[16];
    UnicodeSPrint (VarName, sizeof (VarName), L"Boot%04X", BootOrder[I]);
    UINTN OptSz = 2048;
    if (EFI_ERROR (gRT->GetVariable (VarName, &gEfiGlobalVariableGuid, NULL, &OptSz, OptBuf)) || OptSz < 10) {
      continue;
    }
    UINT16 FpLen = *(UINT16 *)(OptBuf + 4);
    CONST CHAR16 *Desc = (CONST CHAR16 *)(OptBuf + 6);
    UINTN DescChars = 0;
    while ((6 + (DescChars + 1) * 2) <= OptSz && Desc[DescChars] != L'\0') {
      DescChars++;
    }
    UINTN DpOff = 6 + (DescChars + 1) * 2;
    if (DescChars == 0 || DpOff + FpLen > OptSz) {
      continue;
    }
    /* Walk EFI_DEVICE_PATH nodes looking for MEDIA_FILEPATH_DP (Type=4, SubType=4) */
    UINTN Pos = DpOff;
    UINTN End = DpOff + FpLen;
    while (Pos + 4 <= End) {
      UINT8  Type = OptBuf[Pos + 0];
      UINT8  Sub  = OptBuf[Pos + 1];
      UINT16 Len  = *(UINT16 *)(OptBuf + Pos + 2);
      if (Len < 4 || Pos + Len > End || Type == 0x7F) {
        break;
      }
      if (Type == 4 && Sub == 4 && Len > 6) {
        ShengUtf16ToAscii (Desc, Hints[Found].Label, sizeof (Hints[Found].Label));
        ShengUtf16ToAscii ((CONST CHAR16 *)(OptBuf + Pos + 4), Hints[Found].EfiPath, sizeof (Hints[Found].EfiPath));
        if (Hints[Found].Label[0] != '\0' && Hints[Found].EfiPath[0] != '\0') {
          Found++;
        }
        break;
      }
      Pos += Len;
    }
  }
  FreePool (OptBuf);
  return Found;
}

STATIC CONST CHAR8 *
ShengFindNvramLabelForPath (IN CONST SHARKY_NVRAM_HINT *Hints, IN UINT32 HintCount, IN CONST CHAR8 *EfiPath)
{
  for (UINT32 I = 0; I < HintCount; I++) {
    CONST CHAR8 *Hp = Hints[I].EfiPath;
    CONST CHAR8 *Ep = EfiPath;
    if (Hp[0] == '\\') { Hp++; }
    if (Ep[0] == '\\') { Ep++; }
    if (SharkyStrCaseEq (Hp, Ep)) {
      return Hints[I].Label;
    }
  }
  return NULL;
}

STATIC BOOLEAN
ShengHasEfiPathAlready (IN CONST SHARKY_MENU_ITEM *Items, IN UINT32 Count, IN CONST CHAR8 *EfiPath)
{
  CONST CHAR8 *Ep = (EfiPath[0] == '\\') ? (EfiPath + 1) : EfiPath;
  for (UINT32 I = 0; I < Count; I++) {
    if (Items[I].Action != SharkyActionEfi) { continue; }
    CONST CHAR8 *Ip = (Items[I].EfiPathAscii[0] == '\\') ? (Items[I].EfiPathAscii + 1) : Items[I].EfiPathAscii;
    if (SharkyStrCaseEq (Ip, Ep)) {
      return TRUE;
    }
  }
  return FALSE;
}

STATIC VOID
ShengAddEfiEntry (
  IN OUT SHARKY_MENU_ITEM *Items,
  IN OUT UINT32           *Count,
  IN     UINT32            MaxItems,
  IN     EFI_HANDLE        FsHandle,
  IN     UINT32            FsIndex,
  IN     CONST CHAR8      *Label,
  IN     CONST CHAR8      *EfiPathAscii
  )
{
  if (*Count >= MaxItems || Label == NULL || Label[0] == '\0' || EfiPathAscii == NULL || EfiPathAscii[0] == '\0') {
    return;
  }
  if (ShengHasEfiPathAlready (Items, *Count, EfiPathAscii)) {
    return;
  }
  SHARKY_MENU_ITEM *It = &Items[*Count];
  ZeroMem (It, sizeof (*It));
  It->Action   = SharkyActionEfi;
  It->FsHandle = FsHandle;
  It->FsIndex  = FsIndex;
  SharkyCopyLabel (It->Label, sizeof (It->Label), Label);
  SharkyCopyLabel (It->ConfigKey, sizeof (It->ConfigKey), Label);
  It->Icon = SharkyGuessIconFromLabel (It->Label);
  SharkyStrCopy (It->EfiPathAscii, sizeof (It->EfiPathAscii), EfiPathAscii);
  ShengAsciiToUtf16 (EfiPathAscii, It->EfiPath, SHARKY_CFG_PATH_CAP);
  (*Count)++;
}

/* Score candidate .efi binary names inside \EFI\<Vendor>\ (higher = better primary bootloader). */
STATIC UINT32
ShengScoreEfiBinary (IN CONST CHAR8 *Name)
{
  if (!SharkyStrEndsWithCase (Name, ".efi")) { return 0U; }
  /* Skip helper/fallback/memory-test utilities */
  if (SharkyStrCaseEq (Name, "fbaa64.efi") || SharkyStrCaseEq (Name, "mmaa64.efi") ||
      SharkyStrCaseContains (Name, "memtest") || SharkyStrCaseContains (Name, "bootmgr")) {
    return 0U;
  }
  if (SharkyStrCaseEq (Name, "bootmgfw.efi"))         { return 100U; }
  if (SharkyStrCaseEq (Name, "shimaa64.efi"))         { return 90U; }
  if (SharkyStrCaseEq (Name, "grubaa64.efi"))         { return 85U; }
  if (SharkyStrCaseEq (Name, "systemd-bootaa64.efi")) { return 80U; }
  if (SharkyStrCaseEq (Name, "refind_aa64.efi"))      { return 75U; }
  if (SharkyStrCaseEq (Name, "bootaa64.efi"))         { return 70U; }
  if (SharkyStrCaseContains (Name, "grub"))           { return 60U; }
  if (SharkyStrCaseContains (Name, "shim"))           { return 55U; }
  return 20U;
}

/* Find the best primary .efi file inside an open directory handle. */
STATIC BOOLEAN
ShengFindBestEfiInDir (IN EFI_FILE_PROTOCOL *Dir, OUT CHAR8 *OutFileName, IN UINT32 Cap)
{
  if (Dir == NULL || OutFileName == NULL || Cap == 0) { return FALSE; }
  OutFileName[0] = '\0';
  UINT32 BestScore = 0U;
  UINTN  InfoCap = 512;
  UINT8 *InfoBuf = AllocatePool (InfoCap);
  if (InfoBuf == NULL) { return FALSE; }

  for (UINT32 Guard = 0; Guard < 64U; Guard++) {
    UINTN Sz = InfoCap;
    EFI_STATUS St = Dir->Read (Dir, &Sz, InfoBuf);
    if (EFI_ERROR (St) || Sz == 0) { break; }
    EFI_FILE_INFO *Info = (EFI_FILE_INFO *)InfoBuf;
    if ((Info->Attribute & EFI_FILE_DIRECTORY) != 0) { continue; }
    CHAR8 Name[64];
    ShengUtf16ToAscii (Info->FileName, Name, sizeof (Name));
    UINT32 Score = ShengScoreEfiBinary (Name);
    if (Score > BestScore) {
      BestScore = Score;
      SharkyStrCopy (OutFileName, Cap, Name);
    }
  }
  FreePool (InfoBuf);
  return (BestScore > 0U);
}

/* Case-insensitive compare of a GPT UTF-16LE partition name (72 bytes @ offset 56) with ASCII. */
STATIC BOOLEAN
ShengGptPartitionNameEq (
  IN CONST UINT8 *Entry,
  IN CONST CHAR8 *Name
  )
{
  for (UINTN I = 0U; I < 36U; I++) {
    UINT8 Lo   = Entry[56U + I * 2U];
    UINT8 Hi   = Entry[56U + I * 2U + 1U];
    CHAR8 Want = Name[I];
    if (Lo == 0U && Hi == 0U) {
      return (Want == '\0') ? TRUE : FALSE;
    }
    if (Want == '\0' || Hi != 0U) {
      return FALSE;
    }
    if (Lo >= 'a' && Lo <= 'z')       { Lo   = (UINT8)(Lo - 'a' + 'A'); }
    if (Want >= 'a' && Want <= 'z')   { Want = (CHAR8)(Want - 'a' + 'A'); }
    if (Lo != (UINT8)Want) {
      return FALSE;
    }
  }
  return (Name[36] == '\0') ? TRUE : FALSE;
}

STATIC UINT32
ShengBytesToGiBRounded (
  IN UINT64 Bytes
  )
{
  if (Bytes == 0ULL) {
    return 0U;
  }
  UINT64 Gib = (Bytes + (1ULL << 29)) >> 30;
  if (Gib == 0ULL) {
    Gib = 1ULL;
  }
  return (UINT32)Gib;
}

/* Scan raw 4K-sector UFS LUNs for real GPT partition sizes shown as menu subtitles:
 *   WIN11 -> Windows 11 ESP/data, unixnu-data/unixnu-root/macos/unixnu -> macOS 27 APFS,
 *   userdata -> ColorOS 16 / Android. Read-only: never writes any disk byte. */
STATIC VOID
ShengDetectStorageLayout (
  OUT CAIHONG_STORAGE_LAYOUT *Out
  )
{
  if (Out == NULL) {
    return;
  }
  ZeroMem (Out, sizeof (*Out));

  UINTN       HandleCount = 0;
  EFI_HANDLE  *Handles = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles)) ||
      Handles == NULL || HandleCount == 0) {
    return;
  }

  UINTN  EntriesBufSz = (UINTN)SHARKY_GPT_MAX_ENTRIES * (UINTN)SHARKY_GPT_ENTRY_SIZE;
  UINT8 *PrimHdr      = AllocateZeroPool (SHARKY_GPT_SECTOR_SIZE);
  UINT8 *Entries      = AllocateZeroPool (EntriesBufSz);
  if (PrimHdr != NULL && Entries != NULL) {
    for (UINTN H = 0U; H < HandleCount; H++) {
      EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
      if (EFI_ERROR (gBS->HandleProtocol (Handles[H], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo)) ||
          BlkIo == NULL || BlkIo->Media == NULL || !BlkIo->Media->MediaPresent ||
          BlkIo->Media->LogicalPartition || BlkIo->Media->BlockSize != SHARKY_GPT_SECTOR_SIZE ||
          BlkIo->Media->LastBlock < 32ULL) {
        continue;
      }
      if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, 1ULL, SHARKY_GPT_SECTOR_SIZE, PrimHdr))) {
        continue;
      }
      UINT32 Hsz = 0U, Npe = 0U;
      UINT64 AltLba = 0ULL, Pelba = 0ULL;
      if (!SharkyValidateGptPrimary (PrimHdr, NULL, &Hsz, &Npe, &AltLba, &Pelba)) {
        continue;
      }
      UINT64 EntryBlocks = (((UINT64)Npe * SHARKY_GPT_ENTRY_SIZE) + (SHARKY_GPT_SECTOR_SIZE - 1ULL)) / SHARKY_GPT_SECTOR_SIZE;
      if (Pelba < 2ULL || Pelba + EntryBlocks > BlkIo->Media->LastBlock ||
          EntryBlocks * SHARKY_GPT_SECTOR_SIZE > EntriesBufSz) {
        continue;
      }
      if (EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Pelba, (UINTN)(EntryBlocks * SHARKY_GPT_SECTOR_SIZE), Entries))) {
        continue;
      }
      if (!SharkyValidateGptPrimary (PrimHdr, Entries, &Hsz, &Npe, &AltLba, &Pelba)) {
        continue;
      }

      CAIHONG_STORAGE_LAYOUT Disk;
      ZeroMem (&Disk, sizeof (Disk));
      for (UINT32 N = 0U; N < Npe; N++) {
        CONST UINT8 *E = Entries + (UINTN)N * SHARKY_GPT_ENTRY_SIZE;
        BOOLEAN Unused = TRUE;
        for (UINTN K = 0U; K < 16U; K++) {
          if (E[K] != 0U) { Unused = FALSE; break; }
        }
        if (Unused) {
          continue;
        }
        UINT64 First = SharkyReadLe64 (E + 32U);
        UINT64 Last  = SharkyReadLe64 (E + 40U);
        if (First == 0ULL || Last < First) {
          continue;
        }
        UINT64 PartBytes = (Last - First + 1ULL) * BlkIo->Media->BlockSize;
        if (ShengGptPartitionNameEq (E, "WIN11")) {
          if (PartBytes > Disk.Win11Bytes) { Disk.Win11Bytes = PartBytes; }
        } else if (ShengGptPartitionNameEq (E, "unixnu-data") ||
                   ShengGptPartitionNameEq (E, "unixnu-root") ||
                   ShengGptPartitionNameEq (E, "macos") ||
                   ShengGptPartitionNameEq (E, "unixnu")) {
          Disk.MacOsBytes += PartBytes;
        } else if (ShengGptPartitionNameEq (E, "userdata")) {
          Disk.UserdataBytes = PartBytes;
        }
      }
      DEBUG ((DEBUG_ERROR, "[TELEM] Disk[%u] WIN11=%u GB macOS=%u GB userdata=%u GB\n",
              (UINT32)H, ShengBytesToGiBRounded (Disk.Win11Bytes),
              ShengBytesToGiBRounded (Disk.MacOsBytes),
              ShengBytesToGiBRounded (Disk.UserdataBytes)));
      if (Disk.Win11Bytes + Disk.MacOsBytes + Disk.UserdataBytes >
          Out->Win11Bytes + Out->MacOsBytes + Out->UserdataBytes) {
        *Out = Disk;
      }
    }
  }
  if (PrimHdr != NULL) { FreePool (PrimHdr); }
  if (Entries != NULL) { FreePool (Entries); }
  FreePool (Handles);
}

STATIC VOID
ShengFormatMenuSubtitle (
  OUT CHAR8       *Dst,
  IN  UINTN        Cap,
  IN  CONST CHAR8 *Prefix,
  IN  UINT32       GiB,
  IN  CONST CHAR8 *FsTag
  )
{
  if (Dst == NULL || Cap == 0U) {
    return;
  }
  if (GiB > 0U && FsTag != NULL && FsTag[0] != '\0') {
    AsciiSPrint (Dst, Cap, "%a  |  %u GB %a", Prefix, GiB, FsTag);
  } else if (GiB > 0U) {
    AsciiSPrint (Dst, Cap, "%a  |  %u GB", Prefix, GiB);
  } else {
    AsciiSPrint (Dst, Cap, "%a", Prefix);
  }
}

STATIC UINT32
ShengMenuMatchScore (
  IN CONST SHARKY_MENU_ITEM *It,
  IN CONST CHAR8            *Pattern
  )
{
  UINT32 Score = 0U;
  if (Pattern == NULL || Pattern[0] == '\0') {
    return 0U;
  }
  if (SharkyStrCaseContains (It->Label, Pattern))     { Score += 100U; }
  if (It->ConfigKey[0] != '\0' && SharkyStrCaseContains (It->ConfigKey, Pattern)) { Score += 90U; }

  if (SharkyStrCaseContains (Pattern, "mac") || SharkyStrCaseContains (Pattern, "darwin") ||
      SharkyStrCaseContains (Pattern, "xnu") || SharkyStrCaseContains (Pattern, "apple")) {
    if (It->Action == SharkyActionMacOs) { Score += 40U; }
  }
  if (SharkyStrCaseContains (Pattern, "win")) {
    if (It->Icon == SharkyIconWindows) { Score += 40U; }
  }
  if (SharkyStrCaseContains (Pattern, "coloros") || SharkyStrCaseContains (Pattern, "hyperos") ||
      SharkyStrCaseContains (Pattern, "android") || SharkyStrCaseContains (Pattern, "os16")) {
    if (It->Action == SharkyActionHyperOs) { Score += 40U; }
  }
  if (SharkyStrCaseContains (Pattern, "fast")) {
    if (It->Action == SharkyActionFastboot) { Score += 40U; }
  }
  if (SharkyStrCaseContains (Pattern, "efi") || SharkyStrCaseContains (Pattern, "boot")) {
    if (It->Action == SharkyActionEfi) { Score += 10U; }
  }
  return Score;
}

STATIC UINT32
ShengResolveMenuMatch (
  IN CONST SHARKY_MENU_ITEM *Items,
  IN UINT32                  Count,
  IN CONST CHAR8            *Pattern
  )
{
  UINT32 Best      = 0xFFFFFFFFU;
  UINT32 BestScore = 0U;
  for (UINT32 I = 0U; I < Count; I++) {
    UINT32 S = ShengMenuMatchScore (&Items[I], Pattern);
    if (S > BestScore) {
      BestScore = S;
      Best      = I;
    }
  }
  return Best;
}

STATIC BOOLEAN
ShengWriteBootCfgAnyVolume (
  IN CONST SHARKY_BOOT_CFG *Cfg
  )
{
  char  Buf[2048];
  SharkyFormatBootCfg (Cfg, Buf, sizeof (Buf));
  UINTN Len = AsciiStrLen (Buf);
  if (Len == 0U) {
    return FALSE;
  }
  UINTN       HandleCount = 0;
  EFI_HANDLE  *Handles = NULL;
  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &HandleCount, &Handles)) ||
      Handles == NULL) {
    return FALSE;
  }
  BOOLEAN Ok = FALSE;
  for (UINTN I = 0U; I < HandleCount && !Ok; I++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
    EFI_FILE_PROTOCOL *Root = NULL;
    EFI_FILE_PROTOCOL *File = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) || Fs == NULL) {
      continue;
    }
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root)) || Root == NULL) {
      continue;
    }
    if (!EFI_ERROR (Root->Open (Root, &File, L"\\sharky-boot.cfg",
                    EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0)) && File != NULL) {
      UINTN W = Len;
      EFI_STATUS St = File->Write (File, &W, Buf);
      if (!EFI_ERROR (St)) {
        File->Flush (File);
        Ok = TRUE;
      }
      File->Close (File);
    }
    Root->Close (Root);
  }
  FreePool (Handles);
  DEBUG ((DEBUG_ERROR, "[CFG] Persist \\sharky-boot.cfg -> %a (default='%a' remember=%u)\n",
          Ok ? "ok" : "failed", Cfg->DefaultMatch, Cfg->RememberLast));
  return Ok;
}

STATIC VOID
ShengAnnotateEfiEntry (
  IN OUT SHARKY_MENU_ITEM *Items,
  IN     UINT32            Count,
  IN     CONST CHAR8      *EfiPathAscii,
  IN     SHARKY_MENU_ICON  Icon,
  IN     CONST CHAR8      *Subtitle,
  IN     CONST CHAR8      *ConfigKey
  )
{
  for (UINT32 I = 0U; I < Count; I++) {
    if (Items[I].Action != SharkyActionEfi) {
      continue;
    }
    if (SharkyStrCaseEq (Items[I].EfiPathAscii, EfiPathAscii)) {
      Items[I].Icon = Icon;
      if (Subtitle != NULL)  { SharkyCopyLabel (Items[I].Subtitle, sizeof (Items[I].Subtitle), Subtitle); }
      if (ConfigKey != NULL) { SharkyCopyLabel (Items[I].ConfigKey, sizeof (Items[I].ConfigKey), ConfigKey); }
      return;
    }
  }
}

/* Full-screen rich Sharky Boot Menu: 3-OS cards (Windows / macOS / ColorOS + Fastboot)
 * with SDF icons, partition-size subtitles, DEFAULT badge, 1-4 shortcuts and a countdown
 * hairline updated incrementally on an off-screen shadow framebuffer (zero tearing). */
STATIC UINT32
ShengShowDynamicBootMenu (
  IN CONST SHARKY_MENU_ITEM *Items,
  IN UINT32                  ItemCount,
  IN UINT32                  DefaultIndex,
  IN UINT32                  TimeoutSec,
  IN BOOLEAN                 AutoBootImmediate
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop = ShengLocateGop ();
  if (ItemCount == 0U) {
    ShengClearScreenToBlack (Gop);
    return 0U;
  }
  if (DefaultIndex >= ItemCount) {
    DefaultIndex = 0U;
  }
  if (AutoBootImmediate) {
    ShengClearScreenToBlack (Gop);
    return DefaultIndex;
  }

  SHARKY_MENU_SPEC Spec;
  SharkyInitMenuSpec (&Spec, ItemCount);
  for (UINT32 I = 0U; I < ItemCount && I < SHARKY_MENU_MAX_ITEMS; I++) {
    SHARKY_MENU_ENTRY_DESC *D = &Spec.Items[I];
    SharkyCopyUtf8 (D->Label, sizeof (D->Label), Items[I].Label);
    if (Items[I].Subtitle[0] != '\0') {
      SharkyCopyUtf8 (D->Subtitle, sizeof (D->Subtitle), Items[I].Subtitle);
    }
    D->Icon      = Items[I].Icon;
    D->Role      = (Items[I].Action == SharkyActionFastboot) ? SharkyRoleUtility : SharkyRolePrimary;
    D->Shortcut  = (I < 9U) ? (char)('1' + I) : 0;
    D->IsDefault = (I == DefaultIndex) ? 1u : 0u;
    D->AccentHex = 0u;
  }

  if (gST != NULL && gST->ConOut != NULL) {
    gST->ConOut->EnableCursor (gST->ConOut, FALSE);
  }

  for (UINTN Drain = 0; Drain < 16; Drain++) {
    EFI_INPUT_KEY Junk;
    if (!ShengPollKey (&Junk)) { break; }
  }

  SHARKY_FB Fb;
  ZeroMem (&Fb, sizeof (Fb));
  BOOLEAN UseGop = FALSE;
  BOOLEAN UseBltOnly = FALSE;
  UINT32 *BltBuf = NULL;
  UINT32 *DirectPixels = NULL;

  if (Gop != NULL && Gop->Mode != NULL && Gop->Mode->Info != NULL &&
      Gop->Mode->Info->HorizontalResolution > 0 && Gop->Mode->Info->VerticalResolution > 0) {
    UINT32 Width  = Gop->Mode->Info->HorizontalResolution;
    UINT32 Height = Gop->Mode->Info->VerticalResolution;
    UINT32 Stride = Gop->Mode->Info->PixelsPerScanLine;
    if (Stride < Width) { Stride = Width; }

    BOOLEAN DirectOk = FALSE;
    SHARKY_PIXEL_FORMAT PixFmt = SharkyPixelBgrx;
    if (Gop->Mode->FrameBufferBase != 0 &&
        Gop->Mode->FrameBufferSize >= (UINTN)Height * (UINTN)Stride * sizeof (UINT32)) {
      if (Gop->Mode->Info->PixelFormat == PixelBlueGreenRedReserved8BitPerColor) {
        PixFmt   = SharkyPixelBgrx;
        DirectOk = TRUE;
      } else if (Gop->Mode->Info->PixelFormat == PixelRedGreenBlueReserved8BitPerColor) {
        PixFmt   = SharkyPixelRgbx;
        DirectOk = TRUE;
      } else if (Gop->Mode->Info->PixelFormat == PixelBitMask) {
        if (Gop->Mode->Info->PixelInformation.RedMask == 0x000000FFU &&
            Gop->Mode->Info->PixelInformation.GreenMask == 0x0000FF00U &&
            Gop->Mode->Info->PixelInformation.BlueMask == 0x00FF0000U) {
          PixFmt   = SharkyPixelRgbx;
          DirectOk = TRUE;
        } else if (Gop->Mode->Info->PixelInformation.BlueMask == 0x000000FFU &&
                   Gop->Mode->Info->PixelInformation.GreenMask == 0x0000FF00U &&
                   Gop->Mode->Info->PixelInformation.RedMask == 0x00FF0000U) {
          PixFmt   = SharkyPixelBgrx;
          DirectOk = TRUE;
        }
      }
    }

    if (DirectOk) {
      DirectPixels = (UINT32 *)(UINTN)Gop->Mode->FrameBufferBase;
      /* Prefer an off-screen RAM shadow buffer so redraws never tear/flicker on live scanout VRAM. */
      BltBuf    = AllocatePool ((UINTN)Height * (UINTN)Stride * sizeof (UINT32));
      Fb.Pixels = (BltBuf != NULL) ? BltBuf : DirectPixels;
      Fb.Width  = Width;
      Fb.Height = Height;
      Fb.Stride = Stride;
      Fb.Format = PixFmt;
      UseGop    = TRUE;
    } else if (Gop->Blt != NULL) {
      BltBuf = AllocatePool ((UINTN)Width * (UINTN)Height * sizeof (UINT32));
      if (BltBuf != NULL) {
        Fb.Pixels  = BltBuf;
        Fb.Width   = Width;
        Fb.Height  = Height;
        Fb.Stride  = Width;
        Fb.Format  = SharkyPixelBgrx;
        UseGop     = TRUE;
        UseBltOnly = TRUE;
      }
    }
  }

  UINT32  Selected = DefaultIndex;
  BOOLEAN Countdown = (TimeoutSec > 0U);
  UINT32  ElapsedSlices = 0U;
  UINT32  TotalSlices = TimeoutSec * 20U; /* 50ms per slice */
  CHAR8   StatusText[SHARKY_MENU_TEXT_MAX];
  StatusText[0] = '\0';
  if (Countdown) {
    AsciiSPrint (StatusText, sizeof (StatusText), "%u sec until boot  |  Press any key to cancel", TimeoutSec);
  }
  SHARKY_MENU_LAYOUT Layout;
  ZeroMem (&Layout, sizeof (Layout));
  CONST CHAR8 *ExitReason = "timeout";
  EFI_INPUT_KEY ExitKey;
  ZeroMem (&ExitKey, sizeof (ExitKey));

  DEBUG ((DEBUG_ERROR, "[MENU] Show: Gop=%p UseGop=%u BltOnly=%u %ux%u fmt=%u shadow=%u timeout=%us items=%u def=%u\n",
          Gop, UseGop ? 1U : 0U, UseBltOnly ? 1U : 0U, Fb.Width, Fb.Height, (UINT32)Fb.Format,
          (BltBuf != NULL) ? 1U : 0U, TimeoutSec, ItemCount, DefaultIndex));

  if (UseGop) {
    SharkyMenuRenderRich (&Fb, &Spec, Selected, Countdown ? 1000U : 0U, StatusText, SHARKY_COL_ACCENT, &Layout);
    ShengPresentMenu (Gop, &Fb, DirectPixels, UseBltOnly, NULL);
  } else if (gST != NULL && gST->ConOut != NULL) {
    gST->ConOut->ClearScreen (gST->ConOut);
    Print (L"\r\n  Sharky Boot Menu\r\n\r\n");
    for (UINT32 I = 0U; I < ItemCount; I++) {
      Print (L"  %s %a  [%a]\r\n", (I == Selected) ? L">" : L" ", Items[I].Label, Items[I].Subtitle);
    }
  }

  for (;;) {
    EFI_INPUT_KEY Key;
    if (ShengPollKey (&Key)) {
      BOOLEAN NeedRedraw = FALSE;
      BOOLEAN Confirm    = FALSE;
      if (Countdown) {
        Countdown  = FALSE;
        NeedRedraw = TRUE;
      }
      StatusText[0] = '\0';
      if (Key.ScanCode == SCAN_UP) {
        Selected   = (Selected == 0U) ? (ItemCount - 1U) : (Selected - 1U);
        NeedRedraw = TRUE;
      } else if (Key.ScanCode == SCAN_DOWN) {
        Selected   = (Selected + 1U) % ItemCount;
        NeedRedraw = TRUE;
      } else if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.UnicodeChar == L'\n') {
        Confirm = TRUE;
      } else if (Key.UnicodeChar >= L'1' && Key.UnicodeChar <= L'9') {
        UINT32 Pick = (UINT32)(Key.UnicodeChar - L'1');
        if (Pick < ItemCount) {
          Selected = Pick;
          Confirm  = TRUE;
        }
      }
      if (Confirm) {
        ExitReason = "key";
        ExitKey    = Key;
        goto chosen;
      }

      if (NeedRedraw) {
        if (UseGop) {
          SharkyMenuRenderRich (&Fb, &Spec, Selected, 0U, NULL, 0u, &Layout);
          ShengPresentMenu (Gop, &Fb, DirectPixels, UseBltOnly, NULL);
        } else if (gST != NULL && gST->ConOut != NULL) {
          gST->ConOut->ClearScreen (gST->ConOut);
          Print (L"\r\n  Sharky Boot Menu\r\n\r\n");
          for (UINT32 I = 0U; I < ItemCount; I++) {
            Print (L"  %s %a  [%a]\r\n", (I == Selected) ? L">" : L" ", Items[I].Label, Items[I].Subtitle);
          }
        }
      }
    }

    gBS->Stall (50000);

    if (Countdown) {
      ElapsedSlices++;
      if (ElapsedSlices >= TotalSlices) {
        goto chosen;
      }
      if (UseGop) {
        UINT32 RemainSlices = TotalSlices - ElapsedSlices;
        UINT32 ProgPermille = (RemainSlices * 1000U) / TotalSlices;
        if ((ElapsedSlices % 20U) == 0U) {
          /* 1-second boundary: full redraw updates the countdown text + hairline. */
          UINT32 RemainSec = (RemainSlices + 19U) / 20U;
          AsciiSPrint (StatusText, sizeof (StatusText), "%u sec until boot  |  Press any key to cancel", RemainSec);
          SharkyMenuRenderRich (&Fb, &Spec, Selected, ProgPermille, StatusText, SHARKY_COL_ACCENT, &Layout);
          ShengPresentMenu (Gop, &Fb, DirectPixels, UseBltOnly, NULL);
        } else {
          /* Within a second: only the <=16px hairline dirty rect is redrawn + flushed. */
          SHARKY_RECT HairDirty;
          SharkyMenuUpdateHairline (&Fb, &Layout, Selected, ProgPermille, &HairDirty);
          ShengPresentMenu (Gop, &Fb, DirectPixels, UseBltOnly, &HairDirty);
        }
      }
    }
  }

chosen:
  DEBUG ((DEBUG_ERROR, "[MENU] Exit: idx=%u reason=%a scan=0x%x ch=0x%x elapsed=%u/%u\n",
          Selected, ExitReason, (UINT32)ExitKey.ScanCode, (UINT32)ExitKey.UnicodeChar,
          ElapsedSlices, TotalSlices));
  if (BltBuf != NULL) {
    FreePool (BltBuf);
    BltBuf = NULL;
  }

  ShengClearScreenToBlack (Gop);
  return Selected;
}

STATIC UINTN
ShengCountProtocol (IN EFI_GUID *Guid)
{
  UINTN       Count = 0;
  EFI_HANDLE  *Handles = NULL;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, Guid, NULL, &Count, &Handles))) {
    if (Handles != NULL) { FreePool (Handles); }
    return Count;
  }
  return 0;
}

STATIC VOID
ShengFlushLogs (IN EFI_FILE_PROTOCOL *Root, IN UINT32 FsIdx, IN CONST CHAR16 *BootPath, IN UINTN UfsCount, IN UINTN BlkCount)
{
  EFI_FILE_PROTOCOL *LogFile = NULL;
  if (!EFI_ERROR (Root->Open (Root, &LogFile, L"\\uefi_boot.log",
      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0))) {
    CHAR8 Msg[192];
    UINTN Len = AsciiSPrint (Msg, sizeof (Msg),
      "ShengUEFI: FS=%u Boot=%s UFS=%u BLK=%u\r\n",
      FsIdx, BootPath, (UINT32)UfsCount, (UINT32)BlkCount);
    LogFile->Write (LogFile, &Len, Msg);
    LogFile->Flush (LogFile);
    LogFile->Close (LogFile);
  }
  volatile UINT32 *LogHdr = (volatile UINT32 *)(UINTN)0xA7605000ULL;
  if (LogHdr[0] == 0x474C4853U && LogHdr[1] > 0U) {
    UINT32 Total = LogHdr[1];
    UINT8 *LogRing = (UINT8 *)(UINTN)0xA7605010ULL;
    UINTN DumpLen = (Total > 0x6FF0U) ? 0x6FF0U : (UINTN)Total;
    UINT8 *Flat = AllocatePool (DumpLen);
    if (Flat != NULL) {
      UINT32 Start = (Total > 0x6FF0U) ? (Total % 0x6FF0U) : 0U;
      for (UINTN k = 0; k < DumpLen; k++) {
        Flat[k] = LogRing[(Start + k) % 0x6FF0U];
      }
      EFI_FILE_PROTOCOL *RingFile = NULL;
      if (!EFI_ERROR (Root->Open (Root, &RingFile, L"\\uefi_ring.log",
          EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0))) {
        UINTN WLen = DumpLen;
        RingFile->Write (RingFile, &WLen, Flat);
        RingFile->Flush (RingFile);
        RingFile->Close (RingFile);
      }
      FreePool (Flat);
    }
  }
}

/* Flush the in-RAM UEFI ring log to \uefi_macos_boot.log on the chosen FAT32 volume.
 * If the volume is not writable, silently skip (never fatal for the macOS boot path). */
STATIC VOID
ShengFlushMacOsBootLog (
  IN EFI_FILE_PROTOCOL *Root,
  IN UINT32             FsIdx,
  IN CONST CHAR16      *KernelPath,
  IN UINTN              UfsCount,
  IN UINTN              BlkCount
  )
{
  EFI_FILE_PROTOCOL *LogFile = NULL;
  if (Root == NULL) {
    return;
  }
  if (EFI_ERROR (Root->Open (Root, &LogFile, L"\\uefi_macos_boot.log",
      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0)) || LogFile == NULL) {
    DEBUG ((DEBUG_ERROR, "[MACOS] FS[%u] not writable; skip \\uefi_macos_boot.log\n", FsIdx));
    return;
  }
  CHAR8 Msg[256];
  UINTN Len = AsciiSPrint (Msg, sizeof (Msg),
    "CaihongUEFI macOS 27 boot: FS=%u Kernel=%s UFS=%u BLK=%u\r\n",
    FsIdx, KernelPath, (UINT32)UfsCount, (UINT32)BlkCount);
  if (Len > sizeof (Msg)) { Len = sizeof (Msg); }
  LogFile->Write (LogFile, &Len, Msg);

  volatile UINT32 *LogHdr = (volatile UINT32 *)(UINTN)0xA7605000ULL;
  if (LogHdr[0] == 0x474C4853U && LogHdr[1] > 0U) {
    UINT32 Total = LogHdr[1];
    UINT8 *LogRing = (UINT8 *)(UINTN)0xA7605010ULL;
    UINTN DumpLen = (Total > 0x6FF0U) ? 0x6FF0U : (UINTN)Total;
    UINT8 *Flat = AllocatePool (DumpLen);
    if (Flat != NULL) {
      UINT32 Start = (Total > 0x6FF0U) ? (Total % 0x6FF0U) : 0U;
      for (UINTN k = 0; k < DumpLen; k++) {
        Flat[k] = LogRing[(Start + k) % 0x6FF0U];
      }
      UINTN WLen = DumpLen;
      LogFile->Write (LogFile, &WLen, Flat);
      FreePool (Flat);
    }
  }
  LogFile->Flush (LogFile);
  LogFile->Close (LogFile);
  DEBUG ((DEBUG_ERROR, "[MACOS] Flushed UEFI ring log -> \\uefi_macos_boot.log on FS[%u]\n", FsIdx));
}

/* Direct macOS 27 handoff via UniXNULoader (DarwinBoot):
 *   - NEVER calls CaihongWindowsPrep (PCIe0/WCN7850/USB0/QUP SMMU stay untouched for XNU)
 *   - NEVER calls EfiSignalEventReadyToBoot() (Windows KernelErrataPatcher hooks stay dormant)
 *   - Calls CaihongMacOsPrep::PrepareForMacOs() (open-source FULL_ADSP + display proxy rails)
 *   - Flushes the UEFI ring log to \uefi_macos_boot.log, then UniXNULoader->Boot(&Request). */
STATIC VOID
ShengBootMacOs (
  IN EFI_HANDLE                 FsHandle,
  IN UINT32                     FsIndex,
  IN CONST SHARKY_UNIXNU_ENTRY *Entry,
  IN UINTN                      UfsCount,
  IN UINTN                      BlkCount
  )
{
  EFI_STATUS                       Status;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
  EFI_FILE_PROTOCOL               *Root = NULL;
  UNIXNU_LOADER_PROTOCOL          *Loader = NULL;
  CHAR16                           KernelW[SHARKY_CFG_PATH_CAP];
  CHAR16                          *ArgsW = NULL;
  VOID                            *Initrd = NULL;
  UINTN                            InitrdSz = 0;

  if (FsHandle == NULL || Entry == NULL || !Entry->Valid || Entry->KernelPath[0] == '\0') {
    DEBUG ((DEBUG_ERROR, "[MACOS] ERR: Invalid UniXNU entry\n"));
    gBS->Stall (15000000);
    return;
  }

  /* 0. Open kernel volume early and flush pre-prep diagnostic log */
  ShengAsciiToUtf16 (Entry->KernelPath, KernelW, SHARKY_CFG_PATH_CAP);
  Status = gBS->HandleProtocol (FsHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  if (EFI_ERROR (Status) || Fs == NULL || EFI_ERROR (Fs->OpenVolume (Fs, &Root)) || Root == NULL) {
    DEBUG ((DEBUG_ERROR, "[MACOS] ERR: OpenVolume failed: %r\n", Status));
    gBS->Stall (15000000);
    return;
  }
  ShengFlushMacOsBootLog (Root, FsIndex, KernelW, UfsCount, BlkCount);

  /* 1. macOS-specific hardware prep (non-fatal, recorded) */
  {
    EFI_GUID                     PrepGuid = CAIHONG_MACOS_PREP_PROTOCOL_GUID;
    CAIHONG_MACOS_PREP_PROTOCOL *MacPrep = NULL;
    Status = gBS->LocateProtocol (&PrepGuid, NULL, (VOID **)&MacPrep);
    if (!EFI_ERROR (Status) && MacPrep != NULL && MacPrep->PrepareForMacOs != NULL) {
      Status = MacPrep->PrepareForMacOs (MacPrep);
      DEBUG ((DEBUG_ERROR, "[MACOS] CaihongMacOsPrep rev=0x%x PrepareForMacOs -> %r\n",
              MacPrep->Revision, Status));
    } else {
      DEBUG ((DEBUG_ERROR, "[MACOS] CaihongMacOsPrep protocol unavailable (%r), continuing\n", Status));
    }
  }

  /* 2. Prepare boot args & optional ramdisk */
  ArgsW = AllocateZeroPool (SHARKY_UNIXNU_ARGS_CAP * sizeof (CHAR16));
  if (ArgsW == NULL) {
    DEBUG ((DEBUG_ERROR, "[MACOS] ERR: Out of memory for boot args\n"));
    Root->Close (Root);
    gBS->Stall (15000000);
    return;
  }
  ShengAsciiToUtf16 (Entry->Args, ArgsW, SHARKY_UNIXNU_ARGS_CAP);
  DEBUG ((DEBUG_ERROR, "[MACOS] Entry kernel=%s args=%u bytes (cap=%u)\n",
          KernelW, (UINT32)AsciiStrLen (Entry->Args), (UINT32)(SHARKY_UNIXNU_ARGS_CAP - 1U)));

  if (Entry->InitrdPath[0] != '\0') {
    CHAR16 InitrdW[SHARKY_CFG_PATH_CAP];
    ShengAsciiToUtf16 (Entry->InitrdPath, InitrdW, SHARKY_CFG_PATH_CAP);
    EFI_FILE_PROTOCOL *InitrdFile = NULL;
    if (!EFI_ERROR (Root->Open (Root, &InitrdFile, InitrdW, EFI_FILE_MODE_READ, 0))) {
      UINTN Sizes[5];
      Sizes[0] = 128U * 1024U * 1024U;
      Sizes[1] =  64U * 1024U * 1024U;
      Sizes[2] =  32U * 1024U * 1024U;
      Sizes[3] =  16U * 1024U * 1024U;
      Sizes[4] =   4U * 1024U * 1024U;
      for (UINTN S = 0U; S < 5U && Initrd == NULL; S++) {
        VOID *Buf = AllocatePool (Sizes[S]);
        if (Buf == NULL) {
          continue;
        }
        UINTN R = Sizes[S];
        Status = InitrdFile->Read (InitrdFile, &R, Buf);
        if (!EFI_ERROR (Status) && R > 0U) {
          Initrd = Buf;
          InitrdSz = R;
        } else {
          FreePool (Buf);
        }
      }
      InitrdFile->Close (InitrdFile);
    }
    if (Initrd != NULL) {
      DEBUG ((DEBUG_ERROR, "[MACOS] Initrd %a loaded: %u bytes\n", Entry->InitrdPath, (UINT32)InitrdSz));
    } else {
      DEBUG ((DEBUG_ERROR, "[MACOS] WARN: initrd %a unavailable, booting without ramdisk\n", Entry->InitrdPath));
    }
  }

#if defined(CAIHONG_FASTBOOT_TEST_BUILD)
  {
    EFI_STATUS BcbSt = ShengWriteMiscBcb ("bootonce-bootloader");
    DEBUG ((DEBUG_ERROR, "[MACOS] Test build: wrote misc BCB 'bootonce-bootloader' -> %r\n", BcbSt));
  }
#endif

  /* 3. Flush UEFI ring log BEFORE calling Loader->Boot (writable FAT32 only) */
  ShengFlushMacOsBootLog (Root, FsIndex, KernelW, UfsCount, BlkCount);
  Root->Close (Root);
  Root = NULL;

  /* 4. Locate UniXNULoader protocol installed by DarwinBoot */
  Status = gBS->LocateProtocol (&gUniXNULoaderProtocolGuid, NULL, (VOID **)&Loader);
  if (EFI_ERROR (Status) || Loader == NULL || Loader->Boot == NULL) {
    DEBUG ((DEBUG_ERROR, "[MACOS] ERR: UniXNULoader protocol not installed (%r)\n", Status));
    goto Fail;
  }

  ShengClearScreenToBlack (NULL);

  UNIXNU_LOADER_BOOT_REQUEST Request;
  ZeroMem (&Request, sizeof (Request));
  Request.Volume         = FsHandle;
  Request.KernelPath     = KernelW;
  Request.BootArgs       = (ArgsW[0] != L'\0') ? ArgsW : NULL;
  Request.DeviceTree     = NULL;
  Request.DeviceTreeSize = 0;
  Request.Ramdisk        = Initrd;
  Request.RamdiskSize    = InitrdSz;
  Request.Kexts          = NULL;
  Request.KextCount      = 0;

  DEBUG ((DEBUG_ERROR, "[MACOS] Invoking UniXNULoader->Boot(kernel=%s, args=%u chars)...\n",
          KernelW, (UINT32)StrLen ((ArgsW[0] != L'\0') ? ArgsW : L"")));
  Status = Loader->Boot (Loader, &Request);
  DEBUG ((DEBUG_ERROR, "[MACOS] UniXNULoader->Boot returned %r\n", Status));

Fail:
  if (Fs != NULL && !EFI_ERROR (Fs->OpenVolume (Fs, &Root)) && Root != NULL) {
    ShengFlushMacOsBootLog (Root, FsIndex, KernelW, UfsCount, BlkCount);
    Root->Close (Root);
    Root = NULL;
  }
  if (Initrd != NULL) { FreePool (Initrd); }
  if (ArgsW != NULL)  { FreePool (ArgsW); }
#if defined(CAIHONG_FASTBOOT_TEST_BUILD)
  ShengBcbReboot ("bootonce-bootloader");
#endif
  gBS->Stall (15000000);
}

STATIC VOID
ShengTryBootFromAllFs (VOID)
{
  EFI_STATUS  Status;
  UINTN       UfsHandleCount = 0;
  EFI_HANDLE  *UfsHandles = NULL;
  UINTN       HandleCount = 0;
  EFI_HANDLE  *Handles = NULL;

  DEBUG ((DEBUG_ERROR, "[WIN] 1. Connecting UFS controller handle only (SID 0x60 preserved)...\n"));
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEdkiiUfsHostControllerProtocolGuid, NULL, &UfsHandleCount, &UfsHandles))) {
    for (UINTN I = 0; I < UfsHandleCount; I++) {
      Status = gBS->ConnectController (UfsHandles[I], NULL, NULL, TRUE);
      DEBUG ((DEBUG_ERROR, "[WIN] 1b. ConnectController(UFS[%u]) -> %r\n", (UINT32)I, Status));
    }
    FreePool (UfsHandles);
  }

  UINTN UfsCount  = ShengCountProtocol (&gEdkiiUfsHostControllerProtocolGuid);
  UINTN ScsiCount = ShengCountProtocol (&gEfiExtScsiPassThruProtocolGuid);
  UINTN BlkCount  = ShengCountProtocol (&gEfiBlockIoProtocolGuid);
  UINTN FsCount   = ShengCountProtocol (&gEfiSimpleFileSystemProtocolGuid);
  DEBUG ((DEBUG_ERROR, "[WIN] 2. UFS=%u SCSI=%u BLK=%u FS=%u\n",
          (UINT32)UfsCount, (UINT32)ScsiCount, (UINT32)BlkCount, (UINT32)FsCount));

  /* GPT header pelba self-heal (pre-existing Windows 26H2 partmgr.sys safety net).
   * NEVER migrate legacy dual-slot slots or rewrite any sde GPT here! */
  ShengRepairAllUfsGptHeaders ();

  /* Dynamic OS discovery across all mounted FAT32 volumes + NVRAM + UFS boot slots */
  SHARKY_BOOT_CFG Cfg;
  SharkyInitBootCfg (&Cfg);

  SHARKY_NVRAM_HINT NvHints[16];
  UINT32 NvHintCount = ShengLoadNvramBootHints (NvHints, 16U);

  SHARKY_MENU_ITEM Items[SHARKY_MENU_MAX_ITEMS];
  UINT32 ItemCount = 0U;

  SHARKY_SWITCH_DECISION AndroidDec = SharkySwitchNoAction;
  UINT32  AndroidOsVer = 0U;
  BOOLEAN AndroidIsDualboot = FALSE;
  ShengProbeAndroidSlot (&AndroidDec, &AndroidOsVer, &AndroidIsDualboot);
  BOOLEAN HasAndroid = (AndroidDec != SharkySwitchNoAction);
  DEBUG ((DEBUG_ERROR, "[ANDROID] Dec=%u OsVer=0x%x ActiveDualboot=%u\n",
          (UINT32)AndroidDec, AndroidOsVer, (UINT32)AndroidIsDualboot));

  CAIHONG_STORAGE_LAYOUT Storage;
  ShengDetectStorageLayout (&Storage);
  DEBUG ((DEBUG_ERROR, "[TELEM] Selected disk: WIN11=%u GB macOS=%u GB userdata=%u GB\n",
          ShengBytesToGiBRounded (Storage.Win11Bytes),
          ShengBytesToGiBRounded (Storage.MacOsBytes),
          ShengBytesToGiBRounded (Storage.UserdataBytes)));

  /* Reserve 2 slots for ColorOS/Android + Fastboot and 1 for macOS 27 */
  UINT32 MaxEfiItems = SHARKY_MENU_MAX_ITEMS - (HasAndroid ? 2U : 1U) - 1U;

  BOOLEAN HasWin11 = FALSE;
  BOOLEAN HasWinPe = FALSE;
  BOOLEAN HasOtherEfi = FALSE;
  BOOLEAN HasMacOs = FALSE;
  EFI_HANDLE WinPeHandle = NULL;
  UINT32     WinPeFsIdx  = 0U;
  CHAR8      BlsSystemdTitle[SHARKY_MENU_LABEL_MAX];
  BlsSystemdTitle[0] = '\0';

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &HandleCount, &Handles);
  if (!EFI_ERROR (Status) && Handles != NULL && HandleCount > 0) {
    /* Pass A: Read optional \sharky-boot.cfg + \loader\entries\*.conf across volumes */
    UINT8 *Scratch = AllocatePool (65536);
    if (Scratch != NULL) {
      for (UINTN I = 0; I < HandleCount; I++) {
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
        EFI_FILE_PROTOCOL *Root = NULL;
        if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) { continue; }
        if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }

        UINTN CfgSz = ShengReadSmallFile (Root, L"\\sharky-boot.cfg", Scratch, 4096);
        if (CfgSz > 0) {
          SharkyParseBootCfg ((CONST CHAR8 *)Scratch, CfgSz, &Cfg);
        }

        /* Scan Boot Loader Specification \loader\entries\*.conf */
        EFI_FILE_PROTOCOL *EntDir = NULL;
        if (!EFI_ERROR (Root->Open (Root, &EntDir, L"\\loader\\entries", EFI_FILE_MODE_READ, 0))) {
          UINT8 *InfoBuf = AllocatePool (512);
          if (InfoBuf != NULL) {
            for (UINT32 G = 0; G < 32U; G++) {
              UINTN Sz = 512;
              if (EFI_ERROR (EntDir->Read (EntDir, &Sz, InfoBuf)) || Sz == 0) { break; }
              EFI_FILE_INFO *Info = (EFI_FILE_INFO *)InfoBuf;
              if ((Info->Attribute & EFI_FILE_DIRECTORY) != 0) { continue; }
              CHAR8 FName[64];
              ShengUtf16ToAscii (Info->FileName, FName, sizeof (FName));
              if (!SharkyStrEndsWithCase (FName, ".conf")) { continue; }
              CHAR16 ConfPath[128];
              UnicodeSPrint (ConfPath, sizeof (ConfPath), L"\\loader\\entries\\%s", Info->FileName);
              UINTN ConfSz = ShengReadSmallFile (Root, ConfPath, Scratch, 4096);
              if (ConfSz > 0) {
                CHAR8 Title[SHARKY_MENU_LABEL_MAX];
                CHAR8 EfiP[SHARKY_CFG_PATH_CAP];
                SharkyParseBlsEntryConf ((CONST CHAR8 *)Scratch, ConfSz, Title, sizeof (Title), EfiP, sizeof (EfiP));
                if (Title[0] != '\0' && EfiP[0] != '\0') {
                  CHAR16 EfiW[SHARKY_CFG_PATH_CAP];
                  ShengAsciiToUtf16 (EfiP, EfiW, SHARKY_CFG_PATH_CAP);
                  if (ShengFileExistsOnRoot (Root, EfiW)) {
                    ShengAddEfiEntry (Items, &ItemCount, MaxEfiItems, Handles[I], (UINT32)I, Title, EfiP);
                    HasOtherEfi = TRUE;
                  }
                } else if (Title[0] != '\0' && BlsSystemdTitle[0] == '\0') {
                  SharkyStrCopy (BlsSystemdTitle, sizeof (BlsSystemdTitle), Title);
                }
              }
            }
            FreePool (InfoBuf);
          }
          EntDir->Close (EntDir);
        }
        Root->Close (Root);
      }

      /* Pass B: Add verified custom entries from \sharky-boot.cfg */
      for (UINT32 C = 0; C < Cfg.CustomCount && ItemCount < MaxEfiItems; C++) {
        CHAR16 CustomW[SHARKY_CFG_PATH_CAP];
        ShengAsciiToUtf16 (Cfg.Custom[C].EfiPath, CustomW, SHARKY_CFG_PATH_CAP);
        for (UINTN I = 0; I < HandleCount; I++) {
          EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
          EFI_FILE_PROTOCOL *Root = NULL;
          if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) { continue; }
          if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }
          BOOLEAN Exists = ShengFileExistsOnRoot (Root, CustomW);
          Root->Close (Root);
          if (Exists) {
            UINT32 Before = ItemCount;
            ShengAddEfiEntry (Items, &ItemCount, MaxEfiItems, Handles[I], (UINT32)I, Cfg.Custom[C].Label, Cfg.Custom[C].EfiPath);
            if (ItemCount > Before) {
              SharkyCopyLabel (Items[ItemCount - 1U].Subtitle, sizeof (Items[ItemCount - 1U].Subtitle), "Custom EFI boot entry");
            }
            HasOtherEfi = TRUE;
            break;
          }
        }
      }

      /* Pass C: Dynamically enumerate Windows 11 + WinPE/EFI fallback on every FAT32 volume */
      for (UINTN I = 0; I < HandleCount; I++) {
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
        EFI_FILE_PROTOCOL *Root = NULL;
        if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) { continue; }
        if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }

        if (ShengFileExistsOnRoot (Root, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi")) {
          HasWin11 = TRUE;
          CHAR8 WinLbl[SHARKY_MENU_LABEL_MAX];
          WinLbl[0] = '\0';
          if (Cfg.WindowsLabel[0] != '\0') {
            SharkyStrCopy (WinLbl, sizeof (WinLbl), Cfg.WindowsLabel);
          } else {
            CONST CHAR8 *Nv = ShengFindNvramLabelForPath (NvHints, NvHintCount, "\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
            if (Nv != NULL && Nv[0] != '\0') {
              SharkyStrCopy (WinLbl, sizeof (WinLbl), Nv);
            } else {
              UINTN BcdSz = ShengReadSmallFile (Root, L"\\EFI\\Microsoft\\Boot\\BCD", Scratch, 65536);
              if (BcdSz == 0 || !SharkyExtractBcdWindowsLabel (Scratch, BcdSz, WinLbl, sizeof (WinLbl)) || WinLbl[0] == '\0') {
                SharkyStrCopy (WinLbl, sizeof (WinLbl), "Windows 11");
              }
            }
          }
          UINT32 Before = ItemCount;
          ShengAddEfiEntry (Items, &ItemCount, MaxEfiItems, Handles[I], (UINT32)I, WinLbl, "\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
          if (ItemCount > Before) {
            CHAR8 WinSub[SHARKY_MENU_SUB_MAX];
            ShengFormatMenuSubtitle (WinSub, sizeof (WinSub), "ARM64 Desktop",
                                     ShengBytesToGiBRounded (Storage.Win11Bytes), "NTFS");
            ShengAnnotateEfiEntry (Items, ItemCount, "\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
                                   SharkyIconWindows, WinSub, "Windows 11");
          }
        }

        if (ShengFileExistsOnRoot (Root, L"\\EFI\\Boot\\bootaa64.efi")) {
          BOOLEAN IsRealWinPe = ShengFileExistsOnRoot (Root, L"\\sources\\boot.wim");
          if (!HasWinPe || IsRealWinPe) {
            HasWinPe    = TRUE;
            WinPeHandle = Handles[I];
            WinPeFsIdx  = (UINT32)I;
          }
        }
        Root->Close (Root);
      }

      /* Pass C2: UniXNU macOS 27 loader scan on every mounted FAT32 volume.
       * Both real-world unixnu.toml locations are probed:
       *   \unixnu.toml            (OPD2404 sda15 unixnu-boot root layout)
       *   \EFI\UniXNU\unixnu.toml (classic layout)
       * Requires the kernel payload (e.g. Payloads/kernel.macho) to exist on the same volume.
       * Full args string (up to 2047 bytes) is preserved verbatim for XNU boot-args. */
      if (!HasMacOs && ItemCount <= MaxEfiItems) {
        UINT8 *TomlBuf = AllocatePool (16384);
        if (TomlBuf != NULL) {
          for (UINTN I = 0U; I < HandleCount && !HasMacOs; I++) {
            EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
            EFI_FILE_PROTOCOL *Root = NULL;
            if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) || Fs == NULL) { continue; }
            if (EFI_ERROR (Fs->OpenVolume (Fs, &Root)) || Root == NULL) { continue; }
            for (UINT32 T = 0U; T < 2U && !HasMacOs; T++) {
              CONST CHAR16 *TomlPath = (T == 0U) ? L"\\unixnu.toml" : L"\\EFI\\UniXNU\\unixnu.toml";
              CONST CHAR8  *BaseDir  = (T == 0U) ? "\\" : "\\EFI\\UniXNU\\";
              UINTN TomlSz = ShengReadSmallFile (Root, TomlPath, TomlBuf, 16384);
              if (TomlSz == 0U) {
                continue;
              }
              SHARKY_UNIXNU_ENTRY Ent;
              ZeroMem (&Ent, sizeof (Ent));
              if (!SharkyParseUniXnuTomlEx ((CONST CHAR8 *)TomlBuf, TomlSz, BaseDir, &Ent) ||
                  !Ent.Valid || Ent.KernelPath[0] == '\0') {
                DEBUG ((DEBUG_ERROR, "[MACOS] FS[%u] %a invalid or empty kernel path\n",
                        (UINT32)I, (T == 0U) ? "\\unixnu.toml" : "\\EFI\\UniXNU\\unixnu.toml"));
                continue;
              }
              CHAR16 KernelW[SHARKY_CFG_PATH_CAP];
              ShengAsciiToUtf16 (Ent.KernelPath, KernelW, SHARKY_CFG_PATH_CAP);
              if (!ShengFileExistsOnRoot (Root, KernelW)) {
                DEBUG ((DEBUG_ERROR, "[MACOS] FS[%u] unixnu.toml found but kernel %s missing\n", (UINT32)I, KernelW));
                continue;
              }
              if (ItemCount > MaxEfiItems) {
                break;
              }
              SHARKY_MENU_ITEM *It = &Items[ItemCount];
              ZeroMem (It, sizeof (*It));
              It->Action   = SharkyActionMacOs;
              It->Icon     = SharkyIconMacOs;
              It->FsHandle = Handles[I];
              It->FsIndex  = (UINT32)I;
              if (Cfg.MacOsLabel[0] != '\0') {
                SharkyCopyLabel (It->Label, sizeof (It->Label), Cfg.MacOsLabel);
              } else {
                SharkyCopyLabel (It->Label, sizeof (It->Label), "macOS 27");
              }
              ShengFormatMenuSubtitle (It->Subtitle, sizeof (It->Subtitle), "Apple Silicon",
                                       ShengBytesToGiBRounded (Storage.MacOsBytes), "APFS");
              SharkyCopyLabel (It->ConfigKey, sizeof (It->ConfigKey), "macOS");
              SharkyStrCopy (It->EfiPathAscii, sizeof (It->EfiPathAscii), Ent.KernelPath);
              ShengAsciiToUtf16 (Ent.KernelPath, It->EfiPath, SHARKY_CFG_PATH_CAP);
              mMacOsBootEntry    = Ent;
              mHasMacOsBootEntry = TRUE;
              ItemCount++;
              HasMacOs = TRUE;
              DEBUG ((DEBUG_ERROR, "[MACOS] Detected on FS[%u] %a -> kernel=%a args=%u bytes initrd='%a'\n",
                      (UINT32)I, (T == 0U) ? "\\unixnu.toml" : "\\EFI\\UniXNU\\unixnu.toml",
                      Ent.KernelPath, (UINT32)AsciiStrLen (Ent.Args), Ent.InitrdPath));
            }
            Root->Close (Root);
          }
          FreePool (TomlBuf);
        }
      }

      /* Pass D: Dynamically scan ALL remaining \EFI\<DirName>\ subdirectories */
      for (UINTN I = 0; I < HandleCount && ItemCount < MaxEfiItems; I++) {
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
        EFI_FILE_PROTOCOL *Root = NULL;
        EFI_FILE_PROTOCOL *EfiDir = NULL;
        if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) { continue; }
        if (EFI_ERROR (Fs->OpenVolume (Fs, &Root))) { continue; }
        if (!EFI_ERROR (Root->Open (Root, &EfiDir, L"\\EFI", EFI_FILE_MODE_READ, 0))) {
          UINT8 *InfoBuf = AllocatePool (512);
          if (InfoBuf != NULL) {
            for (UINT32 G = 0; G < 64U && ItemCount < MaxEfiItems; G++) {
              UINTN Sz = 512;
              if (EFI_ERROR (EfiDir->Read (EfiDir, &Sz, InfoBuf)) || Sz == 0) { break; }
              EFI_FILE_INFO *Info = (EFI_FILE_INFO *)InfoBuf;
              if ((Info->Attribute & EFI_FILE_DIRECTORY) == 0) { continue; }
              CHAR8 DirName[48];
              ShengUtf16ToAscii (Info->FileName, DirName, sizeof (DirName));
              if (DirName[0] == '.' || SharkyStrCaseEq (DirName, "Microsoft") || SharkyStrCaseEq (DirName, "Boot")) {
                continue;
              }
              CHAR16 SubPathW[96];
              UnicodeSPrint (SubPathW, sizeof (SubPathW), L"\\EFI\\%s", Info->FileName);
              EFI_FILE_PROTOCOL *SubDir = NULL;
              if (!EFI_ERROR (Root->Open (Root, &SubDir, SubPathW, EFI_FILE_MODE_READ, 0))) {
                CHAR8 BinName[64];
                if (ShengFindBestEfiInDir (SubDir, BinName, sizeof (BinName))) {
                  CHAR8 FullPathA[SHARKY_CFG_PATH_CAP];
                  AsciiSPrint (FullPathA, sizeof (FullPathA), "\\EFI\\%a\\%a", DirName, BinName);
                  CHAR8 Lbl[SHARKY_MENU_LABEL_MAX];
                  CONST CHAR8 *Nv = ShengFindNvramLabelForPath (NvHints, NvHintCount, FullPathA);
                  if (Nv != NULL && Nv[0] != '\0') {
                    SharkyStrCopy (Lbl, sizeof (Lbl), Nv);
                  } else if (SharkyStrCaseEq (DirName, "systemd") && BlsSystemdTitle[0] != '\0') {
                    SharkyStrCopy (Lbl, sizeof (Lbl), BlsSystemdTitle);
                  } else {
                    SharkyFormatVendorLabel (DirName, Lbl, sizeof (Lbl));
                  }
                  UINT32 Before = ItemCount;
                  ShengAddEfiEntry (Items, &ItemCount, MaxEfiItems, Handles[I], (UINT32)I, Lbl, FullPathA);
                  if (ItemCount > Before) {
                    SharkyCopyLabel (Items[ItemCount - 1U].Subtitle, sizeof (Items[ItemCount - 1U].Subtitle), "EFI Boot");
                  }
                  HasOtherEfi = TRUE;
                }
                SubDir->Close (SubDir);
              }
            }
            FreePool (InfoBuf);
          }
          EfiDir->Close (EfiDir);
        }
        /* Standalone GRUB inside \EFI\Boot\grubaa64.efi if not already covered */
        if (ItemCount < MaxEfiItems && ShengFileExistsOnRoot (Root, L"\\EFI\\Boot\\grubaa64.efi")) {
          CONST CHAR8 *Nv = ShengFindNvramLabelForPath (NvHints, NvHintCount, "\\EFI\\Boot\\grubaa64.efi");
          UINT32 Before = ItemCount;
          ShengAddEfiEntry (Items, &ItemCount, MaxEfiItems, Handles[I], (UINT32)I, (Nv != NULL) ? Nv : "Linux", "\\EFI\\Boot\\grubaa64.efi");
          if (ItemCount > Before) {
            SharkyCopyLabel (Items[ItemCount - 1U].Subtitle, sizeof (Items[ItemCount - 1U].Subtitle), "EFI Boot");
          }
          HasOtherEfi = TRUE;
        }
        Root->Close (Root);
      }

      /* Pass E: If no Windows 11 loader exists but WinPE / EFI fallback exists, add it */
      if (!HasWin11 && HasWinPe && WinPeHandle != NULL && ItemCount < MaxEfiItems) {
        CHAR8 FallbackLbl[SHARKY_MENU_LABEL_MAX];
        SharkyStrCopy (FallbackLbl, sizeof (FallbackLbl), "Windows PE");
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
        EFI_FILE_PROTOCOL *Root = NULL;
        if (!EFI_ERROR (gBS->HandleProtocol (WinPeHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) &&
            !EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
          if (!ShengFileExistsOnRoot (Root, L"\\sources\\boot.wim")) {
            SharkyStrCopy (FallbackLbl, sizeof (FallbackLbl), "EFI Fallback");
          }
          Root->Close (Root);
        }
        UINT32 Before = ItemCount;
        ShengAddEfiEntry (Items, &ItemCount, MaxEfiItems, WinPeHandle, WinPeFsIdx, FallbackLbl, "\\EFI\\Boot\\bootaa64.efi");
        if (ItemCount > Before) {
          SharkyCopyLabel (Items[ItemCount - 1U].Subtitle, sizeof (Items[ItemCount - 1U].Subtitle), "Windows Recovery  |  WinPE");
        }
      }

      FreePool (Scratch);
    }
  }

  /* Add dynamically-detected ColorOS 16 / Android slot entry (default labels prettified) */
  if (HasAndroid && ItemCount < SHARKY_MENU_MAX_ITEMS) {
    SHARKY_MENU_ITEM *It = &Items[ItemCount++];
    ZeroMem (It, sizeof (*It));
    It->Action = SharkyActionHyperOs;
    It->Icon   = SharkyIconHyperOs;
    SharkyCopyLabel (It->ConfigKey, sizeof (It->ConfigKey), "ColorOS");

    if (Cfg.AndroidLabel[0] != '\0') {
      SharkyCopyLabel (It->Label, sizeof (It->Label), Cfg.AndroidLabel);
    } else {
      SharkyCopyLabel (It->Label, sizeof (It->Label), "ColorOS");
    }
    ShengFormatMenuSubtitle (It->Subtitle, sizeof (It->Subtitle),
                             "Android",
                             ShengBytesToGiBRounded (Storage.UserdataBytes), NULL);
  }

  /* Always provide safe Fastboot entry (misc BCB "bootonce-bootloader") */
  if (ItemCount < SHARKY_MENU_MAX_ITEMS) {
    SHARKY_MENU_ITEM *It = &Items[ItemCount++];
    ZeroMem (It, sizeof (*It));
    It->Action = SharkyActionFastboot;
    It->Icon   = SharkyIconFastboot;
    SharkyCopyLabel (It->Label, sizeof (It->Label), (Cfg.FastbootLabel[0] != '\0') ? Cfg.FastbootLabel : "Fastboot");
    SharkyCopyLabel (It->Subtitle, sizeof (It->Subtitle), "Bootloader  |  Fastboot mode");
    SharkyCopyLabel (It->ConfigKey, sizeof (It->ConfigKey), "Fastboot");
  }

  /* Resolve default= and one-shot once= selection from \sharky-boot.cfg */
  UINT32 DefaultIdx = 0U;
  if (Cfg.DefaultMatch[0] != '\0') {
    UINT32 Match = ShengResolveMenuMatch (Items, ItemCount, Cfg.DefaultMatch);
    if (Match < ItemCount) {
      DefaultIdx = Match;
    }
  }
  BOOLEAN OnceConsumed = FALSE;
  if (Cfg.OnceMatch[0] != '\0') {
    UINT32 Match = ShengResolveMenuMatch (Items, ItemCount, Cfg.OnceMatch);
    if (Match < ItemCount) {
      DefaultIdx = Match;
      Cfg.OnceMatch[0] = '\0';
      OnceConsumed = TRUE;
    }
  }
  if (OnceConsumed) {
    (VOID)ShengWriteBootCfgAnyVolume (&Cfg);
  }

  for (UINT32 D = 0U; D < ItemCount; D++) {
    DEBUG ((DEBUG_ERROR, "[MENU] Item[%u] action=%u icon=%u label='%a' sub='%a' key='%a'%a\n",
            D, (UINT32)Items[D].Action, (UINT32)Items[D].Icon, Items[D].Label, Items[D].Subtitle,
            Items[D].ConfigKey, (D == DefaultIdx) ? " [DEFAULT]" : ""));
  }

  /* ---------- macOS 27 one-shot direct boot via PMK8550 SDAM2 hardware mailbox ----------
   * Windows QcomPower v2.6.4.0 (CaihongBootSwitch --to-macos) writes "SHKM" (0x4D4B4853) to
   * PMK8550 SDAM2 (PPID 0x085) bytes 0x70..0x73 before its clean reboot. Right before the
   * Sharky Boot Menu would be shown, consume the beacon and IMMEDIATELY clear SDAM2 back to
   * 0x00000000 with readback verification BEFORE handing off to XNU, so any later reboot or
   * kernel panic always returns to the Sharky Boot Menu (strict one-shot guarantee). */
  {
    struct br_arbiter MacArb = {
      (volatile uint32_t *)(UINTN)0x0C400000ULL,
      (volatile uint32_t *)(UINTN)0x0C42D000ULL,
      0
    };
    struct br_found MacFound;
    if (br_find_ppid (&MacArb, BR_SDAM2_PPID, &MacFound) == 0 && MacFound.owner == MacArb.ee) {
      uint32_t Beacon = 0;
      if (br_read32 ((volatile uint32_t *)(UINTN)0x0C440000ULL, &MacArb, MacFound.apid,
                     BR_DUALBOOT_CELL, &Beacon) == 0 &&
          Beacon == BR_DUALBOOT_MACOS_MAGIC) {
        uint32_t After = 0;
        int ClearRc = br_set_dualboot_magic ((volatile uint32_t *)(UINTN)0x0C440000ULL,
                                             (volatile uint32_t *)(UINTN)0x0C500000ULL,
                                             &MacArb, MacFound.apid, 0u, &After);
        if (ClearRc == 0 && After == 0u) {
          UINT32 MacItem = ItemCount;
          for (UINT32 D = 0U; D < ItemCount; D++) {
            if (Items[D].Action == SharkyActionMacOs) { MacItem = D; break; }
          }
          if (mHasMacOsBootEntry && mMacOsBootEntry.Valid &&
              MacItem < ItemCount && Items[MacItem].FsHandle != NULL) {
            EFI_HANDLE MacFsHandle = Items[MacItem].FsHandle;
            UINT32     MacFsIndex  = Items[MacItem].FsIndex;
            DEBUG ((DEBUG_ERROR, "[MACOS] SDAM2 one-shot 'SHKM' consumed -> direct macOS 27 boot (skipping menu)\n"));
            if (Handles != NULL) { FreePool (Handles); Handles = NULL; }
            ShengBootMacOs (MacFsHandle, MacFsIndex, &mMacOsBootEntry, UfsCount, BlkCount);
            return;
          }
          DEBUG ((DEBUG_ERROR, "[MACOS] SDAM2 one-shot 'SHKM' cleared but no valid macOS entry; showing Sharky Boot Menu\n"));
        } else {
          DEBUG ((DEBUG_ERROR, "[MACOS] WARN: SDAM2 one-shot 'SHKM' clear failed rc=%d after=0x%08x; showing Sharky Boot Menu\n",
                  ClearRc, After));
        }
      }
    }
  }

  /* Preserve unattended WinPE staging fast-path ONLY when WinPE is the sole OS staged
   * (no Win11/macOS/ColorOS/other EFI). Never bypass the 3-OS menu on OPD2404. */
  BOOLEAN AutoWinPeFast = (!HasWin11 && HasWinPe && !HasOtherEfi && !HasMacOs && !HasAndroid &&
                           ItemCount > 0 && Items[0].Action == SharkyActionEfi);
  BOOLEAN HasAnyOs = (HasWin11 || HasWinPe || HasMacOs || HasAndroid) ? TRUE : FALSE;
  UINT32  MenuTimeout = HasAnyOs ? Cfg.TimeoutSec : 0U;
  UINT32  ChosenIdx = ShengShowDynamicBootMenu (Items, ItemCount, DefaultIdx, MenuTimeout, AutoWinPeFast);
  SHARKY_MENU_ITEM *Chosen = &Items[ChosenIdx];
  DEBUG ((DEBUG_ERROR, "[MENU] Chosen[%u] action=%u label='%a' fs=%u path=%a\n",
          ChosenIdx, (UINT32)Chosen->Action, Chosen->Label, Chosen->FsIndex, Chosen->EfiPathAscii));

  /* Optional remember_last (default OFF): persist chosen ConfigKey as new default. */
  if (Cfg.RememberLast && Chosen->ConfigKey[0] != '\0' &&
      !SharkyStrCaseEq (Cfg.DefaultMatch, Chosen->ConfigKey)) {
    SharkyStrCopy (Cfg.DefaultMatch, sizeof (Cfg.DefaultMatch), Chosen->ConfigKey);
    (VOID)ShengWriteBootCfgAnyVolume (&Cfg);
  }

  /* ---------- ColorOS 16 branch: ZERO GPT writes ---------- */
  if (Chosen->Action == SharkyActionHyperOs) {
    if (Handles != NULL) { FreePool (Handles); }
    /* IMPORTANT: no ShengRefreshActiveSlotABootAttrs() before ColorOS! It would reset
     * boot_b tries=1 -> 7 and defeat the stock ABL auto-rollback on Phase 2 test images. */
    ShengBootHyperOs ();
    return;
  }

  /* ---------- Fastboot branch ---------- */
  if (Chosen->Action == SharkyActionFastboot) {
    if (Handles != NULL) { FreePool (Handles); }
    ShengBcbReboot ("bootonce-bootloader");
    for (;;) { gBS->Stall (1000000); }
  }

  /* ---------- macOS 27 branch: isolated UniXNULoader handoff ---------- */
  if (Chosen->Action == SharkyActionMacOs) {
    EFI_HANDLE MacFsHandle = Chosen->FsHandle;
    UINT32     MacFsIndex  = Chosen->FsIndex;
    if (Handles != NULL) { FreePool (Handles); Handles = NULL; }
    if (!mHasMacOsBootEntry || !mMacOsBootEntry.Valid) {
      DEBUG ((DEBUG_ERROR, "[MACOS] ERR: macOS selected but no parsed UniXNU entry cached\n"));
      gBS->Stall (15000000);
      return;
    }
    ShengBootMacOs (MacFsHandle, MacFsIndex, &mMacOsBootEntry, UfsCount, BlkCount);
    return;
  }

  /* ---------- EFI / Windows 11 / WinPE / other EFI branch ---------- */
  /* Refresh active UEFI/Dualboot slot tries_remaining=7 & successful=1 before chainloading EFI OS */
  ShengRefreshActiveSlotABootAttrs ();

  /* Deferred Windows hardware bring-up: USB0/QUP SMMU bypass + WCN7850 PCIe0 + USB-C Host.
   * NEVER executed on the macOS or ColorOS paths (they return above). */
  {
    EFI_GUID                       WinPrepGuid = CAIHONG_WINDOWS_PREP_PROTOCOL_GUID;
    CAIHONG_WINDOWS_PREP_PROTOCOL *WinPrep = NULL;
    EFI_STATUS                     WpSt = gBS->LocateProtocol (&WinPrepGuid, NULL, (VOID **)&WinPrep);
    if (!EFI_ERROR (WpSt) && WinPrep != NULL && WinPrep->PrepareForWindows != NULL) {
      EFI_STATUS PrepSt = WinPrep->PrepareForWindows (WinPrep);
      DEBUG ((DEBUG_ERROR, "[WIN] CaihongWindowsPrep rev=0x%x PrepareForWindows -> %r\n",
              WinPrep->Revision, PrepSt));
    } else {
      DEBUG ((DEBUG_ERROR, "[WIN] WARN: CaihongWindowsPrep protocol unavailable (%r), continuing\n", WpSt));
    }
  }

  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
  EFI_FILE_PROTOCOL *Root = NULL;
  if (Chosen->FsHandle != NULL &&
      !EFI_ERROR (gBS->HandleProtocol (Chosen->FsHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) &&
      !EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
#if defined(CAIHONG_FASTBOOT_TEST_BUILD)
    {
      EFI_STATUS BcbSt = ShengWriteMiscBcb ("bootonce-bootloader");
      DEBUG ((DEBUG_ERROR, "[WIN] Test build: wrote misc BCB 'bootonce-bootloader' -> %r\n", BcbSt));
    }
#endif
#if defined(SHENG_VRAM_TEST)
    CONST CHAR8 *VramPath = Chosen->EfiPathAscii;
    if (*VramPath == '\\') { ++VramPath; }
    if (SharkyStrCaseEq (VramPath, "EFI\\Microsoft\\Boot\\bootmgfw.efi")) {
      EFI_STATUS VramStatus = ShengReserveVram ();
      DEBUG ((DEBUG_ERROR, "[WIN] SGVR 128 MiB reservation: %r\n", VramStatus));
    }
#endif
#if defined(SHENG_CPPC_TEST)
    CONST CHAR8 *CppcPath = Chosen->EfiPathAscii;
    if (*CppcPath == '\\') { ++CppcPath; }
    if (SharkyStrCaseEq (CppcPath, "EFI\\Microsoft\\Boot\\bootmgfw.efi")) {
      EFI_STATUS CppcStatus = ShengInstallCppc ();
      DEBUG ((DEBUG_ERROR, "[WIN] CPPC SSDT: %r\n", CppcStatus));
    }
#endif
    ShengFlushLogs (Root, Chosen->FsIndex, Chosen->EfiPath, UfsCount, BlkCount);
    Root->Close (Root);
    EFI_DEVICE_PATH_PROTOCOL *DevPath = FileDevicePath (Chosen->FsHandle, Chosen->EfiPath);
    EFI_HANDLE ImageHandle = NULL;
    DEBUG ((DEBUG_ERROR, "[WIN] 3. Booting '%a' (%s) on FS[%u], ReadyToBoot & LoadImage...\n",
            Chosen->Label, Chosen->EfiPath, Chosen->FsIndex));
    EfiSignalEventReadyToBoot ();
    Status = gBS->LoadImage (TRUE, gImageHandle, DevPath, NULL, 0, &ImageHandle);
    DEBUG ((DEBUG_ERROR, "[WIN] 4. LoadImage -> %r\n", Status));
    if (!EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "[WIN] 5. Calling StartImage...\n"));
      Status = gBS->StartImage (ImageHandle, NULL, NULL);
      DEBUG ((DEBUG_ERROR, "[WIN] 6. StartImage returned -> %r\n", Status));
#if defined(CAIHONG_FASTBOOT_TEST_BUILD)
      ShengBcbReboot ("bootonce-bootloader");
#endif
      gBS->Stall (15000000);
    } else {
      gBS->Stall (15000000);
    }
    if (DevPath != NULL) { FreePool (DevPath); }
  } else {
    DEBUG ((DEBUG_ERROR, "[WIN] ERR: Could not open chosen EFI volume; pausing 15s...\n"));
#if defined(CAIHONG_FASTBOOT_TEST_BUILD)
    ShengBcbReboot ("bootonce-bootloader");
#endif
    gBS->Stall (15000000);
  }
  if (Handles != NULL) { FreePool (Handles); }
}
