/** @file
  CaihongMacOsPrepDxe.c - Open-source OPD2404 (SM8650 / caihong) macOS 27 prep:
  FULL_ADSP PIL bring-up + ADSP/display proxy rail votes.

  DXE entry ONLY installs CAIHONG_MACOS_PREP_PROTOCOL and touches NO hardware, so
  the boot menu and the Windows 11 path keep the pristine firmware state.

  CaihongAutoBoot invokes PrepareForMacOs() only after the user selects macOS 27
  (immediately before DarwinBoot). It performs, in order:
    1. RPMh CMD_DB + RSC DRV2 TCS1 proxy votes:
         xo.lvl (>=0x080), lcx.lvl (>=0x180), lmx.lvl (>=0x180) for ADSP, plus
         best-effort display proxy domains mxa.lvl / mmcx.lvl / mm.lvl (>=0x180)
         when present in CMD_DB (missing resources are logged and skipped).
    2. AOSS QMP message {class: image, res: load_state, name: adsp, val: on}.
    3. FULL_ADSP PIL loading from the "modem_a" GPT partition (fallback: any
       FAT volume that holds \image\adsp_dtb.mdt and \image\adsp.mdt):
         PAS_SHUTDOWN(1), PAS_SHUTDOWN(36), then ELF32/ELF64 split-MDT loading
         of adsp_dtb.mdt + .bNN @ 0x9DE80000 (PAS 36, <= 0x80000) and
         adsp.mdt + .bNN @ 0x9DF00000 (PAS 1, <= 0x5280000) with
         PAS_INIT_IMAGE / PAS_MEM_SETUP / PAS_AUTH_AND_RESET.

  Addresses, SMC FIDs (0x42000201/0x42000202/0x42000205/0x42000206), CMD_DB
  parsing and the QMP mailbox protocol match the OPD2404 hardware-verified
  drivers/QcomPower/src/CaihongAdspOtg.c implementation.

  Fault tolerance: every failure is logged with DEBUG and returned; macOS boot
  is never blocked by this optional prep (CaihongAutoBoot continues into
  DarwinBoot regardless of the returned status).
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include "../../Include/CaihongMacOsPrep.h"

#define CAIHONG_MACOS_PREP_DRIVER_GUID \
  { 0x4c6a9e21, 0x8650, 0x4b18, { 0x9f, 0x12, 0x43, 0x48, 0x4d, 0x41, 0x43, 0x04 } }

/* OPD2404 SM8650 verified hardware map (CaihongAdspOtg.c) */
#define PA_CMD_DB_BASE       0x81C60000ULL
#define SZ_CMD_DB            0x00020000U
#define PA_RSC_DRV2_BASE     0x17A20000ULL
#define PA_QMP_BASE          0x0C300000ULL
#define PA_IPCC_BASE         0x00406000ULL
#define IPCC_SEND_ID_OFF     0x0000000CU
#define PA_ADSP_DTB_BASE     0x9DE80000ULL
#define SZ_ADSP_DTB_REGION   0x00080000U
#define PA_ADSP_FW_BASE      0x9DF00000ULL
#define SZ_ADSP_FW_REGION    0x05280000U

#define PAS_ID_ADSP          1ULL
#define PAS_ID_ADSP_DTB      36ULL

/* Qualcomm TZ PAS SMC FIDs (exactly as verified in CaihongAdspOtg.c) */
#define FID_PAS_INIT_IMAGE       0x42000201ULL
#define FID_PAS_MEM_SETUP        0x42000202ULL
#define FID_PAS_AUTH_AND_RESET   0x42000205ULL
#define FID_PAS_SHUTDOWN         0x42000206ULL

#define ARGINFO_PAS_INIT         (2ULL | (2ULL << 6))   /* 0x82 */
#define ARGINFO_PAS_MEM_SETUP    3ULL
#define ARGINFO_PAS_AUTH         1ULL
#define ARGINFO_PAS_SHUTDOWN     1ULL

#define CAIHONG_ELF_MAX_SEGMENTS  64U
#define CAIHONG_ELF_PATH_MAX      96U
#define CAIHONG_FW_DIR            L"\\image\\"

typedef struct {
  UINT64  Paddr;
  UINT64  Filesz;
  UINT64  Memsz;
  UINT32  Flags;
  UINT32  Index;
} CAIHONG_ELF_SEG;

typedef struct {
  UINT32  Address;
  UINT16  Levels[16];
  UINT32  LevelCount;
} CAIHONG_RPMH_RES;

STATIC EFI_GUID  mCaihongMacOsPrepProtocolGuid = CAIHONG_MACOS_PREP_PROTOCOL_GUID;
STATIC CAIHONG_MACOS_PREP_PROTOCOL  mCaihongMacOsPrepProtocol;

/* ------------------------------------------------------------------------- */
/* Little-endian helpers                                                     */
/* ------------------------------------------------------------------------- */

STATIC
UINT16
CaihongRdLe16 (
  CONST UINT8  *P
  )
{
  return (UINT16)((UINT16)P[0] | ((UINT16)P[1] << 8));
}

STATIC
UINT32
CaihongRdLe32 (
  CONST UINT8  *P
  )
{
  return (UINT32)CaihongRdLe16 (P) | ((UINT32)CaihongRdLe16 (P + 2) << 16);
}

STATIC
UINT64
CaihongRdLe64 (
  CONST UINT8  *P
  )
{
  return (UINT64)CaihongRdLe32 (P) | ((UINT64)CaihongRdLe32 (P + 4) << 32);
}

/* ------------------------------------------------------------------------- */
/* SMC / TZ PAS helpers                                                      */
/* ------------------------------------------------------------------------- */

STATIC
VOID
CaihongSmcCall (
  IN OUT UINT64  R[8]
  )
{
  register UINT64  X0 __asm__ ("x0") = R[0];
  register UINT64  X1 __asm__ ("x1") = R[1];
  register UINT64  X2 __asm__ ("x2") = R[2];
  register UINT64  X3 __asm__ ("x3") = R[3];
  register UINT64  X4 __asm__ ("x4") = R[4];
  register UINT64  X5 __asm__ ("x5") = R[5];
  register UINT64  X6 __asm__ ("x6") = R[6];
  register UINT64  X7 __asm__ ("x7") = R[7];

  __asm__ volatile (
    "dsb sy\n\tsmc #0"
    : "+r" (X0), "+r" (X1), "+r" (X2), "+r" (X3),
      "+r" (X4), "+r" (X5), "+r" (X6), "+r" (X7)
    :
    : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory"
    );
  R[0] = X0;
  R[1] = X1;
  R[2] = X2;
  R[3] = X3;
  R[4] = X4;
  R[5] = X5;
  R[6] = X6;
  R[7] = X7;
}

/* Same retry semantics as CaihongAdspOtg.c scm_call64():
 *   x0 == 1            -> busy, retry immediately
 *   x0 == (int64)-12   -> busy, sleep 30 ms, up to 20 times
 *   success            -> x0 == 0 && x1 == 0
 */
STATIC
BOOLEAN
CaihongScmCall64 (
  IN  UINT64  Fid,
  IN  UINT64  ArgInfo,
  IN  UINT64  A0,
  IN  UINT64  A1,
  IN  UINT64  A2,
  IN  UINT64  A3,
  OUT UINT64  *Out0 OPTIONAL,
  OUT UINT64  *Out1 OPTIONAL
  )
{
  UINT64  R[8];
  UINT32  Busy;

  Busy = 0;
  R[0] = Fid;
  R[1] = ArgInfo;
  R[2] = A0;
  R[3] = A1;
  R[4] = A2;
  R[5] = A3;
  R[6] = 0;
  R[7] = 0;
  for (UINT32 T = 0; T < 10000U; T++) {
    CaihongSmcCall (R);
    if (R[0] == 1ULL) {
      /* QCOM_SCM_INTERRUPTED: resume with x0=1 while preserving x1..x7 (TZ session handle in x6)! */
      R[0] = 1ULL;
      continue;
    }
    if ((R[0] == (UINT64)(-12LL)) && (Busy < 20U)) {
      Busy++;
      gBS->Stall (30000U);
      R[0] = Fid;
      R[1] = ArgInfo;
      R[2] = A0;
      R[3] = A1;
      R[4] = A2;
      R[5] = A3;
      R[6] = 0;
      R[7] = 0;
      continue;
    }
    if (Out0 != NULL) {
      *Out0 = R[0];
    }
    if (Out1 != NULL) {
      *Out1 = R[1];
    }
    return (R[0] == 0ULL) && (R[1] == 0ULL);
  }
  if (Out0 != NULL) {
    *Out0 = R[0];
  }
  if (Out1 != NULL) {
    *Out1 = 0ULL;
  }
  return FALSE;
}

/* ------------------------------------------------------------------------- */
/* RPMh CMD_DB + RSC DRV2 TCS1 proxy votes                                   */
/* ------------------------------------------------------------------------- */

STATIC
VOID
CaihongRpmhTcs1Write (
  IN UINT32  Addr,
  IN UINT32  Val
  )
{
  UINTN   Rsc;
  UINT32  DrvMajor;
  UINT32  Tcs;
  UINT32  Wait;
  UINT32  Ctrl;
  UINT32  CmdEn;
  UINT32  MsgId;
  UINT32  CAddr;
  UINT32  CData;

  Rsc = (UINTN)PA_RSC_DRV2_BASE;
  DrvMajor = (MmioRead32 (Rsc) >> 16) & 0xFFU;
  Tcs  = 0x0D00U + 672U; /* TCS 1 */
  Wait  = Tcs + ((DrvMajor >= 3U) ? 0x20U : 0x10U);
  Ctrl  = Tcs + ((DrvMajor >= 3U) ? 0x24U : 0x14U);
  CmdEn = Tcs + ((DrvMajor >= 3U) ? 0x2CU : 0x1CU);
  MsgId = Tcs + ((DrvMajor >= 3U) ? 0x34U : 0x30U);
  CAddr = Tcs + ((DrvMajor >= 3U) ? 0x38U : 0x34U);
  CData = Tcs + ((DrvMajor >= 3U) ? 0x3CU : 0x38U);

  MmioWrite32 (Rsc + 0x0D00U, MmioRead32 (Rsc + 0x0D00U) | 2U);
  MmioWrite32 (Rsc + Ctrl, 0U);
  MmioWrite32 (Rsc + 0x0D08U, 2U);
  MmioWrite32 (Rsc + MsgId, 8U | (1U << 8) | (1U << 16));
  MmioWrite32 (Rsc + CAddr, Addr);
  MmioWrite32 (Rsc + CData, Val);
  MmioWrite32 (Rsc + Wait, 1U);
  MmioWrite32 (Rsc + CmdEn, 1U);
  MmioWrite32 (Rsc + Ctrl, 1U << 16);
  MmioWrite32 (Rsc + Ctrl, (1U << 16) | (1U << 24));
  gBS->Stall (2000U);
  MmioWrite32 (Rsc + 0x0D08U, 2U);
  MmioWrite32 (Rsc + Ctrl, 0U);
  MmioWrite32 (Rsc + CmdEn, 0U);
}

/* Finds an ARC level resource in the copied CMD_DB. Returns TRUE and the
 * resource address plus the ARC level index matching minVlvl (same selection
 * rule as CaihongAdspOtg.c cmd_db_arc_find()). */
STATIC
BOOLEAN
CaihongCmdDbArcFind (
  IN  CONST UINT8  *Db,
  IN  UINTN        Bytes,
  IN  CONST CHAR8  *Name,
  IN  UINT16       MinVlvl,
  OUT UINT32       *OutAddr,
  OUT UINT32       *OutIdx
  )
{
  UINT8  Id[8];

  if ((Bytes < 144U) || (CaihongRdLe32 (Db + 4) != 0x0C0330DBU)) {
    return FALSE;
  }
  ZeroMem (Id, sizeof (Id));
  for (UINTN I = 0; (I < 8U) && (Name[I] != '\0'); I++) {
    Id[I] = (UINT8)Name[I];
  }
  for (UINTN S = 0; S < 8U; S++) {
    CONST UINT8  *Slave = Db + 8 + 16 * S;
    UINTN        Heads;
    UINTN        Data;
    UINTN        Count;

    if (CaihongRdLe16 (Slave) == 0) {
      break;
    }
    Heads = 144U + CaihongRdLe16 (Slave + 2);
    Data  = 144U + CaihongRdLe16 (Slave + 4);
    Count = CaihongRdLe16 (Slave + 6);
    if (Heads + Count * 24U > Bytes) {
      return FALSE;
    }
    for (UINTN E = 0; E < Count; E++) {
      CONST UINT8  *Entry = Db + Heads + 24 * E;
      UINT32       Addr;
      UINT16       ALen;
      UINT16       AOff;
      UINT32       Idx;

      if (CompareMem (Entry, Id, 8) != 0) {
        continue;
      }
      Addr = CaihongRdLe32 (Entry + 16);
      ALen = CaihongRdLe16 (Entry + 20);
      AOff = CaihongRdLe16 (Entry + 22);
      if (Addr == 0) {
        return FALSE;
      }
      Idx = 0;
      if ((ALen >= 2U) && ((UINT64)Data + AOff + ALen <= (UINT64)Bytes)) {
        UINT32  N = ALen >> 1;
        if (N > 16U) {
          N = 16U;
        }
        for (UINT32 L = 0; L < N; L++) {
          UINT16  Lv = CaihongRdLe16 (Db + Data + AOff + L * 2U);
          if ((L > 0U) && (Lv == 0U)) {
            break;
          }
          Idx = L;
          if (Lv >= MinVlvl) {
            break;
          }
        }
      }
      *OutAddr = Addr;
      *OutIdx = Idx;
      return TRUE;
    }
  }
  return FALSE;
}

STATIC
VOID
CaihongVoteAdspRails (
  VOID
  )
{
  UINT8  *Db;
  UINT32  DrvMajor;

  if (MmioRead32 ((UINTN)(PA_CMD_DB_BASE + 4U)) != 0x0C0330DBU) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] CMD_DB magic missing at 0x%lx, skipping RPMh votes\n", (UINTN)PA_CMD_DB_BASE));
    return;
  }
  Db = AllocatePool (SZ_CMD_DB);
  if (Db == NULL) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] CMD_DB copy allocation failed, skipping RPMh votes\n"));
    return;
  }
  for (UINT32 Off = 0; Off < SZ_CMD_DB; Off += 4U) {
    UINT32 w = MmioRead32 ((UINTN)(PA_CMD_DB_BASE + Off));
    Db[Off + 0] = (UINT8)(w & 0xFFU);
    Db[Off + 1] = (UINT8)((w >> 8) & 0xFFU);
    Db[Off + 2] = (UINT8)((w >> 16) & 0xFFU);
    Db[Off + 3] = (UINT8)((w >> 24) & 0xFFU);
  }
  DrvMajor = (MmioRead32 ((UINTN)PA_RSC_DRV2_BASE) >> 16) & 0xFFU;

  STATIC CONST struct {
    CONST CHAR8  *Name;
    UINT16       MinVlvl;
  } Votes[] = {
    { "xo.lvl",   0x080U },
    { "lcx.lvl",  0x180U },
    { "lmx.lvl",  0x180U },
    /* OPD2404 SM8650 live.dts verified display/SoC proxy domains:
     * /vcs/vdd_mxa -> mx.lvl, /vcs/vdd_cx -> cx.lvl, /vcs/vdd_mm -> mmcx.lvl. */
    { "mx.lvl",   0x180U },
    { "cx.lvl",   0x180U },
    { "mmcx.lvl", 0x180U },
  };

  for (UINTN i = 0; i < ARRAY_SIZE (Votes); i++) {
    UINT32  Addr = 0;
    UINT32  Idx = 0;
    if (CaihongCmdDbArcFind (Db, SZ_CMD_DB, Votes[i].Name, Votes[i].MinVlvl, &Addr, &Idx)) {
      CaihongRpmhTcs1Write (Addr, Idx);
      DEBUG ((DEBUG_ERROR, "[MACOS-PREP] RPMh vote %a addr=0x%x idx=%u (min=0x%x, rsc_major=%u)\n",
              Votes[i].Name, Addr, Idx, Votes[i].MinVlvl, DrvMajor));
    } else {
      DEBUG ((DEBUG_ERROR, "[MACOS-PREP] RPMh vote %a skipped (not in CMD_DB)\n", Votes[i].Name));
    }
  }
  FreePool (Db);
}

/* ------------------------------------------------------------------------- */
/* AOSS QMP "adsp=on" (SM8650 IPCC 0x00406000 + QMP 0x0C300000)              */
/* ------------------------------------------------------------------------- */

STATIC
BOOLEAN
CaihongQmpPollMask (
  IN UINTN    Base,
  IN UINT32   Off,
  IN UINT32   Mask,
  IN UINT32   Want,
  IN UINT32   Ms
  )
{
  for (UINT32 T = 0; T < Ms; T++) {
    if ((MmioRead32 (Base + Off) & Mask) == Want) {
      return TRUE;
    }
    gBS->Stall (1000U);
  }
  return FALSE;
}

STATIC
BOOLEAN
CaihongAossQmpSend (
  IN CONST CHAR8  *Msg
  )
{
  UINTN    Qmp;
  UINTN    Ipcc;
  BOOLEAN  Ok;
  UINT32   Magic;
  UINT32   Ver;
  UINT32   MLink;
  UINT32   MLAck;
  UINT32   MCh;
  UINT32   MCAck;
  UINT32   MSz;
  UINT32   Off;
  BOOLEAN  Rdy;
  UINT8    Buf[96];
  UINT32   Len;
  UINT32   TxLen;

  Qmp  = (UINTN)PA_QMP_BASE;
  Ipcc = (UINTN)PA_IPCC_BASE;
  Ok   = FALSE;
  Magic  = MmioRead32 (Qmp + 0x00U);
  Ver    = MmioRead32 (Qmp + 0x04U);
  MLink  = MmioRead32 (Qmp + 0x24U);
  MLAck  = MmioRead32 (Qmp + 0x28U);
  MCh    = MmioRead32 (Qmp + 0x2CU);
  MCAck  = MmioRead32 (Qmp + 0x30U);
  MSz    = MmioRead32 (Qmp + 0x34U);
  Off    = MmioRead32 (Qmp + 0x38U);

  if ((Magic != 0x4D41494CU) || (Ver != 1U) || (Off < 0x3CU) || (Off + 100U > 0x400U)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] AOSS QMP invalid mailbox magic=0x%x ver=%u off=0x%x\n", Magic, Ver, Off));
    return FALSE;
  }

  Rdy = TRUE;
  if (((MLink & 0xFFFFU) != 0xFFFFU) || ((MLAck & 0xFFFFU) != 0xFFFFU)) {
    MmioWrite32 (Qmp + 0x10U, MmioRead32 (Qmp + 0x0CU));
    MmioWrite32 (Qmp + 0x24U, 0x0000FFFFU);
    MmioWrite32 (Ipcc + IPCC_SEND_ID_OFF, 0U);
    Rdy = CaihongQmpPollMask (Qmp, 0x28U, 0xFFFFU, 0xFFFFU, 500U);
  }
  if (Rdy && (((MCh & 0xFFFFU) != 0xFFFFU) || ((MCAck & 0xFFFFU) != 0xFFFFU))) {
    MmioWrite32 (Qmp + 0x2CU, 0x0000FFFFU);
    MmioWrite32 (Ipcc + IPCC_SEND_ID_OFF, 0U);
    Rdy = CaihongQmpPollMask (Qmp, 0x14U, 0xFFFFU, 0xFFFFU, 500U);
    if (Rdy) {
      MmioWrite32 (Qmp + 0x18U, 0x0000FFFFU);
      MmioWrite32 (Ipcc + IPCC_SEND_ID_OFF, 0U);
      Rdy = CaihongQmpPollMask (Qmp, 0x30U, 0xFFFFU, 0xFFFFU, 500U);
    }
  }
  if (Rdy && CaihongQmpPollMask (Qmp, Off, 0xFFFFFFFFU, 0U, 200U)) {
    ZeroMem (Buf, sizeof (Buf));
    Len = 0;
    while ((Len < 92U) && (Msg[Len] != '\0')) {
      Buf[Len] = (UINT8)Msg[Len];
      Len++;
    }
    TxLen = (Len + 4U) & ~3U;
    if (TxLen < 64U) {
      TxLen = 64U;
    }
    if ((MSz >= 4U) && (TxLen + 4U > MSz)) {
      TxLen = (MSz - 4U) & ~3U;
    }
    for (UINT32 I = 0; I < TxLen; I += 4U) {
      UINT32 w = (UINT32)Buf[I] | ((UINT32)Buf[I + 1] << 8) |
                 ((UINT32)Buf[I + 2] << 16) | ((UINT32)Buf[I + 3] << 24);
      MmioWrite32 (Qmp + Off + 4U + I, w);
    }
    MmioWrite32 (Qmp + Off, TxLen);
    (VOID)MmioRead32 (Qmp + Off);
    MmioWrite32 (Ipcc + IPCC_SEND_ID_OFF, 0U);
    Ok = CaihongQmpPollMask (Qmp, Off, 0xFFFFFFFFU, 0U, 1000U);
    if (!Ok) {
      MmioWrite32 (Qmp + Off, 0U);
    }
  }
  return Ok;
}

/* ------------------------------------------------------------------------- */
/* FAT / SimpleFileSystem helpers                                            */
/* ------------------------------------------------------------------------- */

STATIC
BOOLEAN
CaihongFileExists (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CONST CHAR16       *Path
  )
{
  EFI_FILE_PROTOCOL  *File = NULL;
  if (EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0)) || (File == NULL)) {
    return FALSE;
  }
  File->Close (File);
  return TRUE;
}

STATIC
EFI_STATUS
CaihongReadSmallFile (
  IN  EFI_FILE_PROTOCOL  *Root,
  IN  CONST CHAR16       *Path,
  OUT UINT8              *Buffer,
  IN  UINTN              BufferSize,
  OUT UINTN              *OutSize
  )
{
  EFI_FILE_PROTOCOL  *File = NULL;
  EFI_STATUS         Status;
  UINTN              Total;

  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status) || (File == NULL)) {
    return EFI_NOT_FOUND;
  }
  Total = 0;
  while (Total < BufferSize) {
    UINTN  Wanted = BufferSize - Total;
    Status = File->Read (File, &Wanted, Buffer + Total);
    if (EFI_ERROR (Status)) {
      File->Close (File);
      return Status;
    }
    if (Wanted == 0) {
      break;
    }
    Total += Wanted;
  }
  if (!EFI_ERROR (Status) && (Total == BufferSize)) {
    UINT8  Probe = 0;
    UINTN  ProbeLen = 1;
    if (!EFI_ERROR (File->Read (File, &ProbeLen, &Probe)) && (ProbeLen != 0)) {
      File->Close (File);
      return EFI_BUFFER_TOO_SMALL;
    }
  }
  File->Close (File);
  *OutSize = Total;
  return EFI_SUCCESS;
}

/* Device/UNCACHED_UNBUFFERED-safe copy and zero helpers (NEVER emit DC ZVA or unaligned STP/NEON). */
STATIC
VOID
CaihongCarveCopy (
  IN UINT64       DstPa,
  IN CONST UINT8  *Src,
  IN UINTN        Len
  )
{
  volatile UINT8  *D = (volatile UINT8 *)(UINTN)DstPa;
  UINTN           I = 0;

  while ((I < Len) && ((((UINTN)D + I) & 7U) != 0U)) {
    D[I] = Src[I];
    I++;
  }
  while (I + 8U <= Len) {
    UINT64  V = CaihongRdLe64 (Src + I);
    *(volatile UINT64 *)(D + I) = V;
    I += 8U;
  }
  while (I < Len) {
    D[I] = Src[I];
    I++;
  }
}

STATIC
VOID
CaihongCarveZero (
  IN UINT64  DstPa,
  IN UINTN   Len
  )
{
  volatile UINT8  *D = (volatile UINT8 *)(UINTN)DstPa;
  UINTN           I = 0;

  while ((I < Len) && ((((UINTN)D + I) & 7U) != 0U)) {
    D[I] = 0;
    I++;
  }
  while (I + 8U <= Len) {
    *(volatile UINT64 *)(D + I) = 0ULL;
    I += 8U;
  }
  while (I < Len) {
    D[I] = 0;
    I++;
  }
}

/* Reads exactly ExpectedSize bytes from Path straight into physical carveout
 * address DstPa (page aligned backing). Mirrors load_elf_split() segment copy. */
STATIC
BOOLEAN
CaihongCopyFileToCarveout (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CONST CHAR16       *Path,
  IN UINT64             DstPa,
  IN UINT64             ExpectedSize
  )
{
  EFI_FILE_PROTOCOL  *File = NULL;
  UINT8              *Chunk;
  UINT64             Done;
  BOOLEAN            Ok;

  if (EFI_ERROR (Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0)) || (File == NULL)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] open segment failed: %s\n", Path));
    return FALSE;
  }
  Chunk = AllocatePool (0x10000U);
  if (Chunk == NULL) {
    File->Close (File);
    return FALSE;
  }
  Done = 0;
  Ok = TRUE;
  while (Done < ExpectedSize) {
    UINTN  Want = (ExpectedSize - Done > 0x10000U) ? 0x10000U : (UINTN)(ExpectedSize - Done);
    UINTN  Got = Want;
    EFI_STATUS  Status = File->Read (File, &Got, Chunk);
    if (EFI_ERROR (Status) || (Got == 0)) {
      Ok = FALSE;
      break;
    }
    CaihongCarveCopy (DstPa + Done, Chunk, Got);
    Done += Got;
  }
  FreePool (Chunk);
  File->Close (File);
  if (!Ok) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] short read on %s at 0x%lx / 0x%lx\n", Path, Done, ExpectedSize));
  }
  return Ok;
}

STATIC
BOOLEAN
CaihongVolumeHasAdsp (
  IN EFI_FILE_PROTOCOL  *Root
  )
{
  return CaihongFileExists (Root, L"\\image\\adsp_dtb.mdt") &&
         CaihongFileExists (Root, L"\\image\\adsp.mdt");
}

STATIC
BOOLEAN
CaihongVolumeIsModemA (
  IN EFI_HANDLE  Handle
  )
{
  EFI_PARTITION_INFO_PROTOCOL  *Info = NULL;
  CHAR16                       Name[37];
  STATIC CONST CHAR16          Target[] = L"modem_a";

  if (EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiPartitionInfoProtocolGuid, (VOID **)&Info)) || (Info == NULL)) {
    return FALSE;
  }
  if ((Info->Revision != EFI_PARTITION_INFO_PROTOCOL_REVISION) || (Info->Type != PARTITION_TYPE_GPT)) {
    return FALSE;
  }
  CopyMem (Name, Info->Info.Gpt.PartitionName, 36 * sizeof (CHAR16));
  Name[36] = L'\0';
  for (UINTN I = 0; I < ARRAY_SIZE (Target); I++) {
    if (Name[I] != Target[I]) {
      return FALSE;
    }
  }
  return TRUE;
}

/* Prefer the GPT volume named "modem_a" that holds both MDT files; otherwise
 * fall back to any volume that holds \image\adsp_dtb.mdt + \image\adsp.mdt. */
STATIC
EFI_STATUS
CaihongFindModemVolume (
  OUT EFI_FILE_PROTOCOL  **OutRoot
  )
{
  EFI_HANDLE  *Handles = NULL;
  UINTN       Count = 0;
  EFI_STATUS  Status;
  EFI_FILE_PROTOCOL  *Fallback = NULL;

  *OutRoot = NULL;
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &Count,
                  &Handles
                  );
  if (EFI_ERROR (Status) || (Count == 0) || (Handles == NULL)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] no SimpleFileSystem handles: %r\n", Status));
    return EFI_NOT_FOUND;
  }
  for (UINTN I = 0; I < Count; I++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs = NULL;
    EFI_FILE_PROTOCOL                *Root = NULL;

    if (EFI_ERROR (gBS->HandleProtocol (Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs)) || (Sfs == NULL)) {
      continue;
    }
    if (EFI_ERROR (Sfs->OpenVolume (Sfs, &Root)) || (Root == NULL)) {
      continue;
    }
    if (!CaihongVolumeHasAdsp (Root)) {
      Root->Close (Root);
      continue;
    }
    if (CaihongVolumeIsModemA (Handles[I])) {
      DEBUG ((DEBUG_ERROR, "[MACOS-PREP] using GPT modem_a volume for FULL_ADSP\n"));
      *OutRoot = Root;
      FreePool (Handles);
      return EFI_SUCCESS;
    }
    if (Fallback == NULL) {
      Fallback = Root;
    } else {
      Root->Close (Root);
    }
  }
  FreePool (Handles);
  if (Fallback != NULL) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] modem_a GPT name not found, using fallback ADSP volume\n"));
    *OutRoot = Fallback;
    return EFI_SUCCESS;
  }
  return EFI_NOT_FOUND;
}

/* ------------------------------------------------------------------------- */
/* ELF32 / ELF64 split-MDT PAS loader                                        */
/* ------------------------------------------------------------------------- */

STATIC
VOID
CaihongBuildFwPath (
  OUT CHAR16       *Out,
  IN  UINTN        Capacity,
  IN  CONST CHAR16 *Dir,
  IN  CONST CHAR16 *Base,
  IN  INT32        Segment
  )
{
  (VOID)StrCpyS (Out, Capacity, Dir);
  (VOID)StrCatS (Out, Capacity, Base);
  if (Segment < 0) {
    (VOID)StrCatS (Out, Capacity, L".mdt");
  } else {
    CHAR16  Ext[5];
    UINT32  S = (UINT32)Segment;
    Ext[0] = L'.';
    Ext[1] = L'b';
    Ext[2] = (CHAR16)(L'0' + ((S / 10U) % 10U));
    Ext[3] = (CHAR16)(L'0' + (S % 10U));
    Ext[4] = L'\0';
    (VOID)StrCatS (Out, Capacity, Ext);
  }
}

/* Parses PT_LOAD segments from an ELF32 or ELF64 MDT header. Skips hash
 * segments ((p_flags >> 24) & 7 == 2) exactly like CaihongAdspOtg.c. */
STATIC
BOOLEAN
CaihongParseElfPhdrs (
  IN  CONST UINT8        *Mdt,
  IN  UINTN              MdtLen,
  OUT CAIHONG_ELF_SEG    *Segs,
  IN  UINT32             MaxSegs,
  OUT UINT32             *SegCount,
  OUT UINT64             *MinPa,
  OUT UINT64             *MaxPa,
  OUT BOOLEAN            *HasReloc
  )
{
  UINT64  PhOff;
  UINT16  PhEntSize;
  UINT16  PhNum;
  UINT8   Class;
  UINT64  Lo;
  UINT64  Hi;
  UINT32  Count;
  BOOLEAN Reloc;

  if ((MdtLen < 52U) ||
      (Mdt[0] != 0x7F) || (Mdt[1] != 'E') || (Mdt[2] != 'L') || (Mdt[3] != 'F')) {
    return FALSE;
  }
  Class = Mdt[4];
  if (Class == 1U) {
    PhOff     = CaihongRdLe32 (Mdt + 28);
    PhEntSize = CaihongRdLe16 (Mdt + 42);
    PhNum     = CaihongRdLe16 (Mdt + 44);
    if (PhEntSize < 32U) {
      return FALSE;
    }
  } else if (Class == 2U) {
    if (MdtLen < 64U) {
      return FALSE;
    }
    PhOff     = CaihongRdLe64 (Mdt + 32);
    PhEntSize = CaihongRdLe16 (Mdt + 54);
    PhNum     = CaihongRdLe16 (Mdt + 56);
    if (PhEntSize < 56U) {
      return FALSE;
    }
  } else {
    return FALSE;
  }
  if ((PhNum == 0U) || (PhOff > MdtLen) ||
      ((UINT64)PhNum * PhEntSize > (UINT64)MdtLen - PhOff)) {
    return FALSE;
  }

  Count = 0;
  Lo    = ~0ULL;
  Hi    = 0;
  Reloc = FALSE;
  for (UINT32 I = 0; I < PhNum; I++) {
    CONST UINT8  *Ph = Mdt + (UINTN)PhOff + (UINTN)I * PhEntSize;
    UINT32       PType;
    UINT32       Flags;
    UINT64       Paddr;
    UINT64       Filesz;
    UINT64       Memsz;
    UINT64       End;

    if (Class == 1U) {
      PType  = CaihongRdLe32 (Ph + 0);
      Paddr  = CaihongRdLe32 (Ph + 12);
      Filesz = CaihongRdLe32 (Ph + 16);
      Memsz  = CaihongRdLe32 (Ph + 20);
      Flags  = CaihongRdLe32 (Ph + 24);
    } else {
      PType  = CaihongRdLe32 (Ph + 0);
      Flags  = CaihongRdLe32 (Ph + 4);
      Paddr  = CaihongRdLe64 (Ph + 24);
      Filesz = CaihongRdLe64 (Ph + 32);
      Memsz  = CaihongRdLe64 (Ph + 40);
    }
    if (PType != 1U) {
      continue;
    }
    if (((Flags >> 24) & 7U) == 2U) {
      continue;
    }
    if (Memsz == 0U) {
      continue;
    }
    if (Filesz > Memsz) {
      return FALSE;
    }
    if (Paddr > ~0ULL - Memsz) {
      return FALSE;
    }
    if (Count >= MaxSegs) {
      return FALSE;
    }
    if ((Flags & (1U << 27)) != 0U) {
      Reloc = TRUE;
    }
    End = (Paddr + Memsz + 0xFFFULL) & ~0xFFFULL;
    if (Paddr < Lo) {
      Lo = Paddr;
    }
    if (End > Hi) {
      Hi = End;
    }
    Segs[Count].Paddr  = Paddr;
    Segs[Count].Filesz = Filesz;
    Segs[Count].Memsz  = Memsz;
    Segs[Count].Flags  = Flags;
    Segs[Count].Index  = I;
    Count++;
  }
  if ((Count == 0U) || (Lo >= Hi)) {
    return FALSE;
  }
  *SegCount = Count;
  *MinPa    = Lo;
  *MaxPa    = Hi;
  *HasReloc = Reloc;
  return TRUE;
}

/* Loads <Dir><Base>.mdt + its .bNN segments into CarvePa/CarveSize and issues
 * PAS_INIT_IMAGE (+ PAS_MEM_SETUP when segments are relocatable) and
 * PAS_AUTH_AND_RESET for PasId. On success returns the cached metadata pages
 * in *OutMeta / *OutMetaSz so the caller can free them after AUTH completes
 * (same lifetime as CaihongAdspOtg.c). */
STATIC
BOOLEAN
CaihongLoadElfSplit (
  IN  EFI_FILE_PROTOCOL  *Root,
  IN  CONST CHAR16       *Dir,
  IN  CONST CHAR16       *BaseName,
  IN  UINT64             PasId,
  IN  UINT64             CarvePa,
  IN  UINT64             CarveSize,
  OUT VOID               **OutMeta,
  OUT UINTN              *OutMetaSz
  )
{
  CHAR16          Path[CAIHONG_ELF_PATH_MAX];
  UINT8           *Mdt;
  UINTN           MdtLen;
  EFI_STATUS      Status;
  CAIHONG_ELF_SEG Segs[CAIHONG_ELF_MAX_SEGMENTS];
  UINT32          SegCount;
  UINT64          MinPa;
  UINT64          MaxPa;
  BOOLEAN         HasReloc;
  UINTN           MetaSz;
  EFI_PHYSICAL_ADDRESS  MetaAddr;
  UINTN           MetaPages;
  UINT64          MetaPa;
  UINT64          BaseOff;
  UINT64          R0;
  UINT64          R1;
  BOOLEAN         Ok;

  *OutMeta   = NULL;
  *OutMetaSz = 0;

  Mdt = AllocatePool (0x10000U);
  if (Mdt == NULL) {
    return FALSE;
  }
  CaihongBuildFwPath (Path, ARRAY_SIZE (Path), Dir, BaseName, -1);
  Status = CaihongReadSmallFile (Root, Path, Mdt, 0x10000U, &MdtLen);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] read %s failed: %r\n", Path, Status));
    FreePool (Mdt);
    return FALSE;
  }
  if (!CaihongParseElfPhdrs (Mdt, MdtLen, Segs, CAIHONG_ELF_MAX_SEGMENTS,
                             &SegCount, &MinPa, &MaxPa, &HasReloc)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] invalid ELF MDT %s (%u bytes)\n", Path, (UINT32)MdtLen));
    FreePool (Mdt);
    return FALSE;
  }
  if ((MinPa >= MaxPa) || ((MaxPa - MinPa) > CarveSize)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS %u bad carveout range [0x%lx,0x%lx) size=0x%lx\n",
            (UINT32)PasId, MinPa, MaxPa, MaxPa - MinPa));
    FreePool (Mdt);
    return FALSE;
  }
  DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS %u %s: %u segments [0x%lx,0x%lx) reloc=%u mdt=%u\n",
          (UINT32)PasId, BaseName, SegCount, MinPa, MaxPa, HasReloc ? 1U : 0U, (UINT32)MdtLen));

  /* 4 KiB aligned metadata pages below 4 GiB (requirement of PAS_INIT_IMAGE). */
  MetaSz    = ALIGN_VALUE (MdtLen, (UINTN)EFI_PAGE_SIZE);
  MetaPages = EFI_SIZE_TO_PAGES (MetaSz);
  MetaAddr  = 0xFFFFFFFFULL;
  Status    = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, MetaPages, &MetaAddr);
  if (EFI_ERROR (Status) || (MetaAddr == 0) || (MetaAddr > 0xFFFFFFFFULL)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS %u metadata alloc failed: %r\n", (UINT32)PasId, Status));
    FreePool (Mdt);
    return FALSE;
  }
  ZeroMem ((VOID *)(UINTN)MetaAddr, MetaSz);
  CopyMem ((VOID *)(UINTN)MetaAddr, Mdt, MdtLen);
  WriteBackDataCacheRange ((VOID *)(UINTN)MetaAddr, MetaSz);
  MetaPa = (UINT64)MetaAddr;

  Ok = CaihongScmCall64 (FID_PAS_INIT_IMAGE, ARGINFO_PAS_INIT, PasId, MetaPa, 0, 0, &R0, &R1);
  if (!Ok) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS %u PAS_INIT_IMAGE fail r0=0x%lx r1=0x%lx\n", (UINT32)PasId, R0, R1));
    gBS->FreePages (MetaAddr, MetaPages);
    FreePool (Mdt);
    return FALSE;
  }
  if (HasReloc) {
    Ok = CaihongScmCall64 (FID_PAS_MEM_SETUP, ARGINFO_PAS_MEM_SETUP, PasId, CarvePa, MaxPa - MinPa, 0, &R0, &R1);
    if (!Ok) {
      DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS %u PAS_MEM_SETUP fail r0=0x%lx r1=0x%lx\n", (UINT32)PasId, R0, R1));
      gBS->FreePages (MetaAddr, MetaPages);
      FreePool (Mdt);
      return FALSE;
    }
  }

  BaseOff = HasReloc ? MinPa : CarvePa;
  Ok = TRUE;
  for (UINT32 I = 0; (I < SegCount) && Ok; I++) {
    UINT64  DstPa;
    UINT64  AlignedPa;
    UINT64  AlignedEnd;

    if (Segs[I].Paddr < BaseOff) {
      Ok = FALSE;
      break;
    }
    DstPa = CarvePa + (Segs[I].Paddr - BaseOff);
    if ((DstPa < CarvePa) || (DstPa + Segs[I].Memsz > CarvePa + CarveSize)) {
      DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS %u seg %u out of carveout: 0x%lx+0x%lx\n",
              (UINT32)PasId, Segs[I].Index, DstPa, Segs[I].Memsz));
      Ok = FALSE;
      break;
    }
    if (Segs[I].Filesz > 0U) {
      CaihongBuildFwPath (Path, ARRAY_SIZE (Path), Dir, BaseName, (INT32)Segs[I].Index);
      if (!CaihongCopyFileToCarveout (Root, Path, DstPa, Segs[I].Filesz)) {
        Ok = FALSE;
        break;
      }
    }
    if (Segs[I].Memsz > Segs[I].Filesz) {
      CaihongCarveZero (DstPa + Segs[I].Filesz, (UINTN)(Segs[I].Memsz - Segs[I].Filesz));
    }
    __asm__ volatile ("dsb sy" ::: "memory");
    AlignedPa  = DstPa & ~0xFFFULL;
    AlignedEnd = (DstPa + Segs[I].Memsz + 0xFFFULL) & ~0xFFFULL;
    WriteBackDataCacheRange ((VOID *)(UINTN)AlignedPa, (UINTN)(AlignedEnd - AlignedPa));
  }
  FreePool (Mdt);
  if (!Ok) {
    gBS->FreePages (MetaAddr, MetaPages);
    return FALSE;
  }
  *OutMeta   = (VOID *)(UINTN)MetaAddr;
  *OutMetaSz = MetaSz;
  return TRUE;
}

/* ------------------------------------------------------------------------- */
/* PrepareForMacOs() implementation                                          */
/* ------------------------------------------------------------------------- */

STATIC
EFI_STATUS
EFIAPI
CaihongMacOsPrepRun (
  IN CAIHONG_MACOS_PREP_PROTOCOL  *This
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  VOID               *DtbMeta = NULL;
  UINTN              DtbMetaSz = 0;
  VOID               *FwMeta = NULL;
  UINTN              FwMetaSz = 0;
  UINT64             R0 = 0;
  UINT64             R1 = 0;

  if ((This == NULL) || (This->Revision != CAIHONG_MACOS_PREP_REVISION)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] invalid protocol instance\n"));
    return EFI_INVALID_PARAMETER;
  }
  DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PrepareForMacOs start (OPD2404 SM8650 FULL_ADSP)\n"));

  /* 1. ADSP + optional display proxy RPMh votes via CMD_DB / RSC DRV2 TCS1. */
  CaihongVoteAdspRails ();

  /* 2. AOSS QMP adsp load_state = on (timeout is non-fatal). */
  if (CaihongAossQmpSend ("{class: image, res: load_state, name: adsp, val: on}")) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] AOSS QMP adsp=on OK\n"));
  } else {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] AOSS QMP adsp=on failed (continuing)\n"));
  }

  /* 3. Locate the FULL_ADSP firmware volume (modem_a preferred). */
  Status = CaihongFindModemVolume (&Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] ADSP firmware volume not found: %r (macOS boot continues)\n", Status));
    return EFI_NOT_FOUND;
  }

  /* 3a. Tear down any previous ADSP / ADSP_DTB PAS session (errors tolerated). */
  if (!CaihongScmCall64 (FID_PAS_SHUTDOWN, ARGINFO_PAS_SHUTDOWN, PAS_ID_ADSP, 0, 0, 0, &R0, &R1)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS_SHUTDOWN(1) r0=0x%lx r1=0x%lx (ignored)\n", R0, R1));
  }
  if (!CaihongScmCall64 (FID_PAS_SHUTDOWN, ARGINFO_PAS_SHUTDOWN, PAS_ID_ADSP_DTB, 0, 0, 0, &R0, &R1)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS_SHUTDOWN(36) r0=0x%lx r1=0x%lx (ignored)\n", R0, R1));
  }
  gBS->Stall (80000U);

  /* 3b. ADSP device tree blob (PAS 36 @ 0x9DE80000, <= 512 KiB). */
  Status = EFI_DEVICE_ERROR;
  if (!CaihongLoadElfSplit (Root, CAIHONG_FW_DIR, L"adsp_dtb", PAS_ID_ADSP_DTB,
                            PA_ADSP_DTB_BASE, SZ_ADSP_DTB_REGION, &DtbMeta, &DtbMetaSz)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] adsp_dtb load failed (macOS boot continues)\n"));
    goto Done;
  }
  if (!CaihongScmCall64 (FID_PAS_AUTH_AND_RESET, ARGINFO_PAS_AUTH, PAS_ID_ADSP_DTB, 0, 0, 0, &R0, &R1)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS_AUTH_AND_RESET(adsp_dtb) fail r0=0x%lx r1=0x%lx\n", R0, R1));
    goto Done;
  }
  DEBUG ((DEBUG_ERROR, "[MACOS-PREP] adsp_dtb PAS_AUTH_AND_RESET OK\n"));

  /* 3c. ADSP firmware (PAS 1 @ 0x9DF00000, <= 82.5 MiB). */
  if (!CaihongLoadElfSplit (Root, CAIHONG_FW_DIR, L"adsp", PAS_ID_ADSP,
                            PA_ADSP_FW_BASE, SZ_ADSP_FW_REGION, &FwMeta, &FwMetaSz)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] adsp firmware load failed (macOS boot continues)\n"));
    goto Done;
  }
  if (!CaihongScmCall64 (FID_PAS_AUTH_AND_RESET, ARGINFO_PAS_AUTH, PAS_ID_ADSP, 0, 0, 0, &R0, &R1)) {
    DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PAS_AUTH_AND_RESET(adsp) fail r0=0x%lx r1=0x%lx\n", R0, R1));
    goto Done;
  }
  DEBUG ((DEBUG_ERROR, "[MACOS-PREP] ADSP PAS_AUTH_AND_RESET OK - FULL_ADSP running\n"));
  Status = EFI_SUCCESS;

Done:
  if (FwMeta != NULL) {
    gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)FwMeta, EFI_SIZE_TO_PAGES (FwMetaSz));
  }
  if (DtbMeta != NULL) {
    gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)DtbMeta, EFI_SIZE_TO_PAGES (DtbMetaSz));
  }
  if (Root != NULL) {
    Root->Close (Root);
  }
  DEBUG ((DEBUG_ERROR, "[MACOS-PREP] PrepareForMacOs done: %r\n", Status));
  return Status;
}

/* ------------------------------------------------------------------------- */
/* DXE entry                                                                 */
/* ------------------------------------------------------------------------- */

EFI_STATUS
EFIAPI
CaihongMacOsPrepDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  VOID        *Existing = NULL;

  Status = gBS->LocateProtocol (&mCaihongMacOsPrepProtocolGuid, NULL, &Existing);
  if (!EFI_ERROR (Status)) {
    return EFI_SUCCESS;
  }
  mCaihongMacOsPrepProtocol.Revision          = CAIHONG_MACOS_PREP_REVISION;
  mCaihongMacOsPrepProtocol.PrepareForMacOs   = CaihongMacOsPrepRun;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ImageHandle,
                  &mCaihongMacOsPrepProtocolGuid,
                  &mCaihongMacOsPrepProtocol,
                  NULL
                  );
  DEBUG ((DEBUG_ERROR, "[MACOS-PREP] protocol installed rev=0x%x status=%r (no hardware touched)\n",
          CAIHONG_MACOS_PREP_REVISION, Status));
  return Status;
}
