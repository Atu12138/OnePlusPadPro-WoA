// SPDX-License-Identifier: MIT
#ifndef CAIHONG_BOOT_GUARD_H
#define CAIHONG_BOOT_GUARD_H

#include <Uefi.h>
#include "BootResetCore.h"

/* OnePlus Pad Pro (OPD2404) LUN0 misc partition (sda3) verified at 4K LBA 8200 */
#define CAIHONG_MISC_LBA  8200ULL

/* SMCCC 1.1 3-arg call helper for Gunyah WDT and PSCI SYSTEM_RESET */
static inline UINT64
CaihongWatchdogCall (
  IN UINT64  Fid,
  IN UINT64  Arg1,
  IN UINT64  Arg2
  )
{
  register UINT64 X0 __asm__("x0") = Fid;
  register UINT64 X1 __asm__("x1") = Arg1;
  register UINT64 X2 __asm__("x2") = Arg2;
  register UINT64 X3 __asm__("x3") = 0;
  __asm__ volatile (
    "dsb sy\n\tsmc #0"
    : "+r"(X0), "+r"(X1), "+r"(X2), "+r"(X3)
    :
    : "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory"
    );
  return X0;
}

#endif /* CAIHONG_BOOT_GUARD_H */
