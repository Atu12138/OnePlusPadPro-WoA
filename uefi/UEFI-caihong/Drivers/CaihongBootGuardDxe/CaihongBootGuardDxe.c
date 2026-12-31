#include <Uefi.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Guid/EventGroup.h>
#include "../../Include/CaihongBootGuard.h"

#if defined(CAIHONG_FASTBOOT_TEST_BUILD)
STATIC EFI_EVENT mExitBootEvt = NULL;

STATIC VOID ArmTestWatchdog (VOID) {
  if (CaihongWatchdogCall (BR_WDT_SET_TIME, 895000U, 900000U) != 0) {
    if (CaihongWatchdogCall (BR_WDT_SET_TIME, 595000U, 600000U) != 0) {
      if (CaihongWatchdogCall (BR_WDT_SET_TIME, 475000U, 480000U) != 0) {
        CaihongWatchdogCall (BR_WDT_SET_TIME, 355000U, 360000U);
      }
    }
  }
  CaihongWatchdogCall (BR_WDT_CONTROL, BR_WDT_ENABLE, 0);
  CaihongWatchdogCall (BR_WDT_PING, 0, 0);
}

STATIC VOID EFIAPI OnExitBootServices (EFI_EVENT Event, VOID *Context) {
  (VOID)Event;
  (VOID)Context;
  ArmTestWatchdog ();
}
#endif

EFI_STATUS EFIAPI CaihongBootGuardDxeEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  (VOID)ImageHandle;
  (VOID)SystemTable;
#if defined(CAIHONG_FASTBOOT_TEST_BUILD)
  (VOID)gBS->CreateEventEx (
               EVT_NOTIFY_SIGNAL,
               TPL_CALLBACK,
               OnExitBootServices,
               NULL,
               &gEfiEventExitBootServicesGuid,
               &mExitBootEvt
             );
#endif
  return EFI_SUCCESS;
}
