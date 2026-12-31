// SPDX-License-Identifier: MIT
#include <Library/PlatformSecLib.h>
#include <Library/ArmSmmuDetachLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/BaseLib.h>
#include <Library/MemoryMapLib.h>
#include "../MemoryMapLib/CaihongMemoryMap.h"

extern UINT64 gSecEntryArg0;

VOID
PlatformInitialize (VOID)
{
#ifdef CAIHONG_BRINGUP_DIAG
  /* Early visual heartbeat: draw a bright cyan bar at top of cont_splash FB (0xD5100000)
   * when diagnosing early ABL -> BootShim -> SEC entry. */
  {
    volatile UINT32 *Fb = (volatile UINT32 *)(UINTN)0xD5100000ULL;
    for (UINTN I = 0; I < 3000U * 80U; I++) {
      Fb[I] = 0xFF00D8FFU;
    }
    __asm__ volatile ("dsb sy" ::: "memory");
  }
#endif

  DEBUG ((DEBUG_ERROR, "[CAIHONG] PlatformInitialize: FDT=0x%llx\n", gSecEntryArg0));
  CaihongPrepareMemoryMap ((CONST VOID *)(UINTN)gSecEntryArg0);

  {
    EFI_MEMORY_REGION_DESCRIPTOR *Desc = NULL;
    UINT8 DescCnt = 0;
    UINT64 ConvBytes = 0;
    GetMemoryMap (&Desc, &DescCnt);
    for (UINT8 I = 0; I < DescCnt; I++) {
      if (Desc[I].MemoryType == Conv && Desc[I].ResourceType == SYS_MEM) {
        ConvBytes += Desc[I].Length;
      }
    }
    DEBUG ((DEBUG_ERROR, "[CAIHONG][MEMMAP] entries=%u convMiB=%Lu\n", (UINT32)DescCnt, ConvBytes >> 20));
  }

  /* Keep MDSS/MDP continuous splash and UFS storage IOMMU streams intact.
   * Do NOT pre-route USB0 (0x0040) or QUP1/QUP2 (0x00A3/0x00B6/0x0423/0x0436)
   * bypass SIDs here: macOS drivers (PadUsbDwc3/PadTouchTransport/Sm8550AppsSmmu)
   * must find those SMR slots free. Windows 11 gets them lazily via the deferred
   * CaihongWindowsPrep protocol (CaihongPcie0Dxe) after the OS is chosen. */
  CONST UINT16 SkipStreams[] = {
    0x1C00, 0x1C01, 0x1C03, 0x1C04, 0x1C06, 0x2801, 0x2C01, /* MDSS/MDP Display */
    0x0060                                                   /* UFS Storage */
  };
  ArmSmmuDetach (SkipStreams, ARRAY_SIZE (SkipStreams));
}
