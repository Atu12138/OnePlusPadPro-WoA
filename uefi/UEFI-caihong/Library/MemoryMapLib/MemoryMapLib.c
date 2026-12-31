// SPDX-License-Identifier: BSD-3-Clause
// MemoryMapLib.c for OnePlus Pad Pro (caihong / OPD2404, SM8650 / pineapple).
// Static reservations verified against live OPD2404 Android 16 FDT & /proc/iomem;
// dynamic FDT & SMEM parsers automatically adapt across 8/12/16 GB RAM SKUs.
#include <Library/MemoryMapLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FdtLib.h>
#include "CaihongMemoryMap.h"

STATIC EFI_MEMORY_REGION_DESCRIPTOR gMemoryDescriptor[] = {
  // Name, Address, Length, HobOption, ResourceType, ResourceAttribute, MemoryType, ArmAttribute

  // DDR Fixed Reservations (captured from live OPD2404 /reserved-memory)
  {"HYP",                 0x80000000, 0x01200000, HobOnlyNoCacheSetting, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"RSRV0",               0x816E0000, 0x00320000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"XBL_DT",              0x81A00000, 0x00040000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"XBL_Ramdump",         0x81A40000, 0x001C0000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"AOP",                 0x81C00000, 0x000A0000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"AOP_TME_UEFI",        0x81CA0000, 0x00044000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"UEFI_Log",            0x81CE4000, 0x00010000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"ChipInfo",            0x81CF4000, 0x00001000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"SMEM",                0x81D00000, 0x00200000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"ADSP_MHI",            0x81F00000, 0x00020000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"PvmFw",               0x824A0000, 0x00100000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"Global_Sync",         0x82600000, 0x00100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"TZ_Stat",             0x82700000, 0x00100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"QDSS",                0x82800000, 0x02000000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Qlink_Log",           0x84800000, 0x00200000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"MPSS_DSM",            0x86B00000, 0x05100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"PIL_Reserved",        0x8BC00000, 0x17580000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Device_Info",         0xA4F00000, 0x00008000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"DBI_Dump",            0xA6100000, 0x00F00000, NoHob,  MMAP_IO, INITIALIZED, Conv,   UNCACHED_UNBUFFERED_XN},

  // UEFI Core Regions
  {"FD_Reserved",         0xA7000000, 0x00100000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"UEFI_FD",             0xA7100000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"UEFI_FD_Reserved",    0xA7500000, 0x00100000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"CPU_Vectors",         0xA7600000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
  {"Info_Blk",            0xA7601000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
  {"MMU_PageTables",      0xA7602000, 0x00003000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"Log_Buffer",          0xA7605000, 0x00008000, AddMem, SYS_MEM, SYS_MEM_CAP, RtData, WRITE_BACK_XN},
  {"UEFI_Stack",          0xA760D000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"SEC_Heap",            0xA764D000, 0x0008C000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"Sched_Heap",          0xA76D9000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"FV_Region",           0xA7AD9000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},
  {"UEFI_RESV",           0xA7ED9000, 0x00127000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK_XN},

  // ABL Kernel Load Window + DXE Heap
  {"Kernel",              0xA8000000, 0x10000000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK_XN},
  {"DXE_Heap",            0xB8000000, 0x1BA00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},

  // Display Continuous Splash & High-32bit Firmware Reservations
  {"HWFence_Shmem",       0xD4E23000, 0x002DD000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"Display_Reserved",    0xD5100000, 0x02B00000, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_THROUGH_XN},
  {"TZ_Merged",           0xD8000000, 0x00800000, HobOnlyNoCacheSetting, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"TZApps_Reserved",     0xD8800000, 0x1B000000, HobOnlyNoCacheSetting, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"TrustUI_VM",          0xF3800000, 0x04400000, HobOnlyNoCacheSetting, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"OEM_VM",              0xF7C00000, 0x04C00000, HobOnlyNoCacheSetting, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},
  {"LLCC_LPI",            0xFF800000, 0x00600000, HobOnlyNoCacheSetting, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED_XN},

  // Static Fallback Usable High DRAM Banks (16 GiB OPD2404; dynamic FDT path adapts 8/12/16 GiB)
  {"PadRam_Low0",         0xD3A00000, 0x01420000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
  {"PadRam_High0",        0x880000000, 0x02F700000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
  {"PadRam_High1",        0x8B0000000, 0x005F00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
#ifdef CAIHONG_8GB_MEMORY_MAP
  {"PadRam_High2",        0x8C0000000, 0x140000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
#elif defined(CAIHONG_12GB_MEMORY_MAP)
  {"PadRam_High2",        0x8C0000000, 0x240000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
#else
  {"PadRam_High2",        0x8C0000000, 0x340000000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
#endif

  // IMEM
  {"IMEM_Base",           0x14680000, 0x0002A000, NoHob,  MMAP_IO, INITIALIZED, Conv,   NS_DEVICE},
  {"IMEM_Cookie_Base",    0x146AA000, 0x00016000, AddDev, MMAP_IO, INITIALIZED, Conv,   NS_DEVICE},

  // Register Regions (SM8650 / OPD2404)
  {"GCC",                 0x00100000, 0x001F5000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"IPC_ROUTER_TOP",      0x00400000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"SECURITY_CONTROL",    0x00780000, 0x00007000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"QUP",                 0x00800000, 0x00300000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"PRNG_CFG_PRNG",       0x010C0000, 0x0000C000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"PCIE0_PARF_PHY",      0x01C00000, 0x00020000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"UFS_MEM_UFS",         0x01D80000, 0x00040000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"CRYPTO0_CRYPTO",      0x01DC0000, 0x00040000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"CLK_TCSR_TCSR_REGS",  0x01F00000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"PERIPH_SS",           0x08800000, 0x00100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"USB",                 0x0A600000, 0x00200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"MDSS",                0x0AE00000, 0x00120000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"AOSS",                0x0B000000, 0x04000000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"TLMM",                0x0F000000, 0x01000000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"SMMU",                0x15000000, 0x00200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"APSS_HM",             0x17000000, 0x02000000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE},
  {"PCIE0_ECAM_MEM",      0x60000000, 0x04000000, AddDev, MMAP_IO, UNCACHEABLE, MmIO,   NS_DEVICE}
};

#define CAIHONG_RANGE_LIMIT MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT
#define CAIHONG_PAGE_MASK   0xFFFULL

typedef struct { UINT64 Base; UINT64 End; } CAIHONG_RAM_RANGE;
STATIC EFI_MEMORY_REGION_DESCRIPTOR mPrepared[CAIHONG_RANGE_LIMIT];
STATIC UINTN mPreparedCount;

STATIC BOOLEAN
CaihongEnabled (CONST VOID *Fdt, INT32 Node)
{
  INT32 Length;
  CONST CHAR8 *Status = FdtGetProp (Fdt, Node, "status", &Length);
  return Status == NULL ||
    (Length == 3 && CompareMem (Status, "ok", 3) == 0) ||
    (Length == 5 && CompareMem (Status, "okay", 5) == 0);
}

STATIC BOOLEAN
CaihongRanges (CONST VOID *Fdt, INT32 Node, CAIHONG_RAM_RANGE *Ranges, UINTN *Count)
{
  INT32 Length;
  CONST UINT8 *Reg = FdtGetProp (Fdt, Node, "reg", &Length);
  if (Reg == NULL) { return TRUE; }
  if (Length < 0 || (Length % 16) != 0) { return FALSE; }
  for (INT32 At = 0; At < Length; At += 16) {
    UINT64 Base = Fdt64ToCpu (ReadUnaligned64 (Reg + At));
    UINT64 Size = Fdt64ToCpu (ReadUnaligned64 (Reg + At + 8));
    if (Size == 0) { continue; }
    if (Size > MAX_UINT64 - Base || *Count == CAIHONG_RANGE_LIMIT) { return FALSE; }
    Ranges[(*Count)++] = (CAIHONG_RAM_RANGE){Base, Base + Size};
  }
  return TRUE;
}

STATIC BOOLEAN
CaihongTwoCells (CONST VOID *Fdt, INT32 Node, CONST CHAR8 *Name)
{
  INT32 Length;
  CONST VOID *Value = FdtGetProp (Fdt, Node, Name, &Length);
  return Value != NULL && Length == 4 && Fdt32ToCpu (ReadUnaligned32 (Value)) == 2;
}

STATIC BOOLEAN
CaihongCut (CAIHONG_RAM_RANGE *Ranges, UINTN *Count, CAIHONG_RAM_RANGE Cut)
{
  CAIHONG_RAM_RANGE Out[CAIHONG_RANGE_LIMIT];
  UINTN Used = 0;
  for (UINTN I = 0; I < *Count; I++) {
    CAIHONG_RAM_RANGE R = Ranges[I];
    if (R.End <= Cut.Base || R.Base >= Cut.End) {
      if (Used == CAIHONG_RANGE_LIMIT) { return FALSE; }
      Out[Used++] = R;
    } else {
      if (R.Base < Cut.Base) {
        if (Used == CAIHONG_RANGE_LIMIT) { return FALSE; }
        Out[Used++] = (CAIHONG_RAM_RANGE){R.Base, Cut.Base};
      }
      if (R.End > Cut.End) {
        if (Used == CAIHONG_RANGE_LIMIT) { return FALSE; }
        Out[Used++] = (CAIHONG_RAM_RANGE){Cut.End, R.End};
      }
    }
  }
  CopyMem (Ranges, Out, Used * sizeof (*Out));
  *Count = Used;
  return TRUE;
}

STATIC BOOLEAN
CaihongAppend (EFI_MEMORY_REGION_DESCRIPTOR Descriptor, UINT64 Base, UINT64 End, UINTN *Count)
{
  if (End <= Base) { return TRUE; }
  if ((Base | End) & CAIHONG_PAGE_MASK) { return FALSE; }
  if (*Count >= CAIHONG_RANGE_LIMIT - 1) { return FALSE; }
  Descriptor.Address = Base;
  Descriptor.Length = End - Base;
  mPrepared[(*Count)++] = Descriptor;
  return TRUE;
}

STATIC VOID
CaihongPrepareMemoryMapFromFdt (IN CONST VOID *Fdt)
{
  CAIHONG_RAM_RANGE Free[CAIHONG_RANGE_LIMIT];
  CAIHONG_RAM_RANGE Reserved[CAIHONG_RANGE_LIMIT];
  UINTN FreeCount = 0, ReservedCount = 0, Count = 0;
  INT32 Root, Memory, Res;

  mPreparedCount = 0;
  if (Fdt == NULL || ((UINTN)Fdt & 3) || FdtCheckHeader (Fdt) != 0) { return; }
  Root = FdtPathOffset (Fdt, "/");
  Memory = FdtPathOffset (Fdt, "/memory");
  Res = FdtPathOffset (Fdt, "/reserved-memory");
  if (Root < 0 || Memory < 0 || Res < 0 ||
      !CaihongTwoCells (Fdt, Root, "#address-cells") || !CaihongTwoCells (Fdt, Root, "#size-cells") ||
      !CaihongTwoCells (Fdt, Res, "#address-cells") || !CaihongTwoCells (Fdt, Res, "#size-cells")) {
    return;
  }
  if (!CaihongEnabled (Fdt, Memory) || !CaihongRanges (Fdt, Memory, Free, &FreeCount) || FreeCount == 0) {
    return;
  }

  BOOLEAN HasHighBank = FALSE;
  for (UINTN I = 0; I < FreeCount; I++) {
    UINT64 Base = Free[I].Base;
    UINT64 End  = Free[I].End;
    if (!((Base >= 0x80000000ULL && End <= 0x100000000ULL) ||
          (Base >= 0x880000000ULL && End <= 0x1000000000ULL))) {
      return;
    }
    if (Base >= 0x880000000ULL && Base <= 0x8C0000000ULL && End >= 0xA00000000ULL) {
      HasHighBank = TRUE;
    }
  }
  if (!HasHighBank) { return; }

  for (INT32 Node = FdtFirstSubnode (Fdt, Res); Node >= 0; Node = FdtNextSubnode (Fdt, Node)) {
    if (CaihongEnabled (Fdt, Node) && !CaihongRanges (Fdt, Node, Reserved, &ReservedCount)) { return; }
  }

  UINT32 Total = FdtTotalSize (Fdt);
  UINT32 Offset = Fdt32ToCpu (ReadUnaligned32 ((CONST UINT8 *)Fdt + 16));
  BOOLEAN Terminated = FALSE;
  if (Total < 40 || Total > SIZE_4MB || Offset < 40 || (Offset & 7)) { return; }
  while (Offset <= Total && Total - Offset >= 16) {
    UINT64 Base = Fdt64ToCpu (ReadUnaligned64 ((CONST UINT8 *)Fdt + Offset));
    UINT64 Size = Fdt64ToCpu (ReadUnaligned64 ((CONST UINT8 *)Fdt + Offset + 8));
    Offset += 16;
    if (Base == 0 && Size == 0) { Terminated = TRUE; break; }
    if (Size > MAX_UINT64 - Base || ReservedCount == CAIHONG_RANGE_LIMIT) { return; }
    Reserved[ReservedCount++] = (CAIHONG_RAM_RANGE){Base, Base + Size};
  }
  if (!Terminated) { return; }

  for (UINTN I = 0; I < ReservedCount; I++) {
    if (!CaihongCut (Free, &FreeCount, Reserved[I])) { return; }
  }

  /* Keep firmware/UEFI/kernel/TZ/VM/display windows strictly protected across all SKUs */
  if (!CaihongCut (Free, &FreeCount, (CAIHONG_RAM_RANGE){0x80000000ULL, 0xB8000000ULL}) ||
      !CaihongCut (Free, &FreeCount, (CAIHONG_RAM_RANGE){0xD4E00000ULL, 0x100000000ULL}) ||
      !CaihongCut (Free, &FreeCount, (CAIHONG_RAM_RANGE){0x8AF700000ULL, 0x8B0000000ULL}) ||
      !CaihongCut (Free, &FreeCount, (CAIHONG_RAM_RANGE){0x8B5F00000ULL, 0x8C0000000ULL})) {
    return;
  }

  UINT64 FdtBase = (UINT64)(UINTN)Fdt & ~CAIHONG_PAGE_MASK;
  UINT64 FdtEnd  = ((UINT64)(UINTN)Fdt + Total + CAIHONG_PAGE_MASK) & ~CAIHONG_PAGE_MASK;
  if (!CaihongCut (Free, &FreeCount, (CAIHONG_RAM_RANGE){FdtBase, FdtEnd})) { return; }

  BOOLEAN HasDxeHeap = FALSE;
  for (UINTN I = 0; I < ARRAY_SIZE (gMemoryDescriptor); I++) {
    EFI_MEMORY_REGION_DESCRIPTOR D = gMemoryDescriptor[I];
    BOOLEAN ExistingFree = (D.MemoryType == Conv && D.ResourceType == SYS_MEM);
    if (!ExistingFree) {
      if (!CaihongAppend (D, D.Address, D.Address + D.Length, &Count)) { return; }
      continue;
    }
    if (AsciiStrCmp (D.Name, "DXE_Heap") != 0) {
      continue;
    }
    for (UINTN J = 0; J < FreeCount; J++) {
      UINT64 Base = MAX (D.Address, Free[J].Base);
      UINT64 End  = MIN (D.Address + D.Length, Free[J].End);
      Base = (Base + CAIHONG_PAGE_MASK) & ~CAIHONG_PAGE_MASK;
      End &= ~CAIHONG_PAGE_MASK;
      if (Base >= End) { continue; }
      if (!CaihongAppend (D, Base, End, &Count)) { return; }
      HasDxeHeap = TRUE;
    }
  }
  if (!HasDxeHeap) { return; }

  for (UINTN I = 0; I < Count; I++) {
    if (!CaihongCut (Free, &FreeCount, (CAIHONG_RAM_RANGE){
          mPrepared[I].Address, mPrepared[I].Address + mPrepared[I].Length})) {
      return;
    }
  }

  EFI_MEMORY_REGION_DESCRIPTOR FdtRamDesc = {
    "FDT_RAM", 0, 0, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN
  };
  for (UINTN I = 0; I < FreeCount; I++) {
    UINT64 Base = (Free[I].Base + CAIHONG_PAGE_MASK) & ~CAIHONG_PAGE_MASK;
    UINT64 End  = Free[I].End & ~CAIHONG_PAGE_MASK;
    if (!CaihongAppend (FdtRamDesc, Base, End, &Count)) { return; }
  }
  mPreparedCount = Count;
}

VOID
CaihongPrepareMemoryMap (IN CONST VOID *Fdt)
{
  mPreparedCount = 0;
  CaihongPrepareMemoryMapFromFdt (Fdt);
}

VOID
GetMemoryMap (
  OUT EFI_MEMORY_REGION_DESCRIPTOR **MemoryDescriptor,
  OUT UINT8                         *MemoryDescriptorCount)
{
  *MemoryDescriptor      = mPreparedCount ? mPrepared : gMemoryDescriptor;
  *MemoryDescriptorCount = mPreparedCount ? (UINT8)mPreparedCount : ARRAY_SIZE (gMemoryDescriptor);
}
