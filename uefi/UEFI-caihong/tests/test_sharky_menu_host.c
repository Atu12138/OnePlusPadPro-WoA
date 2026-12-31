// SPDX-License-Identifier: MIT
// Host unit tests for OnePlus Pad Pro (caihong / OPD2404) Sharky Boot Menu & Config:
//   gcc/clang -Wall -Wextra -Werror -fsanitize=address,undefined tests/test_sharky_menu_host.c
//
// Coverage:
//   1. Real device unixnu.toml (sda15 root) parser: 990+ byte args fully preserved,
//      `gpu-addon=1 apfs-boot-shim=1` tail intact, path resolves to \Payloads\kernel.macho.
//   2. SharkyBootConfig: timeout / default=macos / macos_label= / BOM / round-trip.
//   3. SharkyBootMenu: 4-card triple-boot (Windows 11 + macOS 27 + ColorOS 16 + Fastboot)
//      full-screen render on 3000x2120, bounds checks, icon/subtitle pixels, dirty card
//      redraw parity, and hairline incremental parity + dirty-rect isolation.
//   4. SharkySlotCore regression: Dualboot warm path / stage-2 fallback decision.
//   5. BootResetCore macOS one-shot "SHKM" (0x4D4B4853) beacon: constant contract +
//      strict consume/clear-to-0-before-handoff guarantee against a software SPMI v7 model.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../Include/SharkyBootConfig.h"
#include "../Include/SharkyBootMenu.h"
#include "../Include/SharkySlotCore.h"
#include "../Include/BootResetCore.h"

#define REAL_UNIXNU_TOML "/Volumes/WorkSSD/OPD2404-macOS27/unixnu.toml"

static char *ReadWholeFile (const char *Path, size_t *OutLen)
{
  FILE *F = fopen (Path, "rb");
  if (F == NULL) {
    fprintf (stderr, "FATAL: cannot open %s\n", Path);
    exit (2);
  }
  fseek (F, 0, SEEK_END);
  long Sz = ftell (F);
  fseek (F, 0, SEEK_SET);
  assert (Sz > 0 && Sz < 16384);
  char *Buf = (char *)malloc ((size_t)Sz + 1u);
  assert (Buf != NULL);
  size_t Rd = fread (Buf, 1u, (size_t)Sz, F);
  fclose (F);
  assert (Rd == (size_t)Sz);
  Buf[Sz] = '\0';
  if (OutLen != NULL) { *OutLen = (size_t)Sz; }
  return Buf;
}

static void TestRealUnixnuToml (void)
{
  size_t Len = 0u;
  char *Data = ReadWholeFile (REAL_UNIXNU_TOML, &Len);

  /* OPD2404 sda15 root layout: `\unixnu.toml` -> relative path resolves from volume root. */
  SHARKY_UNIXNU_ENTRY E;
  memset (&E, 0xAA, sizeof (E));
  assert (SharkyParseUniXnuTomlEx (Data, Len, "\\", &E) == 1u);
  assert (E.Valid == 1u);
  assert (strcmp (E.Id, "xnu") == 0);
  assert (strcmp (E.Title, "OPD2404 macOS") == 0);
  assert (strcmp (E.KernelPath, "\\Payloads\\kernel.macho") == 0);
  assert (E.InitrdPath[0] == '\0');

  /* The real args line is 990 bytes (> 900). It MUST NOT be truncated: tail tokens intact. */
  assert (strlen (E.Args) == 990u);
  assert (strlen (E.Args) > 900u);
  assert (strstr (E.Args, "gpu-addon=1 apfs-boot-shim=1") != NULL);
  size_t ALen = strlen (E.Args);
  assert (ALen >= 28u && strcmp (E.Args + ALen - 28u, "gpu-addon=1 apfs-boot-shim=1") == 0);
  assert (strstr (E.Args, "smp=1 armcpu-edge=1") == E.Args);

  /* Classic \EFI\UniXNU\unixnu.toml wrapper resolves relative paths under \EFI\UniXNU\. */
  SHARKY_UNIXNU_ENTRY E2;
  assert (SharkyParseUniXnuToml (Data, Len, &E2) == 1u);
  assert (strcmp (E2.KernelPath, "\\EFI\\UniXNU\\Payloads\\kernel.macho") == 0);
  assert (strcmp (E2.Args, E.Args) == 0);

  /* Absolute path in TOML stays untouched regardless of base dir. */
  const char *AbsToml =
    "[boot]\n"
    "default = \"mac\"\n"
    "[[entry]]\n"
    "id = \"linux\"\n"
    "type = \"xnu\"\n"
    "path = \"/Payloads/abs.macho\"\n"
    "args = \"a=1\"\n"
    "[[entry]]\n"
    "id = \"mac\"\n"
    "title = \"Second\"\n"
    "type = \"xnu\"\n"
    "path = \"Payloads/kernel.macho\"\n"
    "args = \"b=2\"\n";
  SHARKY_UNIXNU_ENTRY E3;
  assert (SharkyParseUniXnuTomlEx (AbsToml, strlen (AbsToml), "\\", &E3) == 1u);
  assert (strcmp (E3.Id, "mac") == 0); /* [boot] default="mac" wins */
  assert (strcmp (E3.Title, "Second") == 0);
  assert (strcmp (E3.KernelPath, "\\Payloads\\kernel.macho") == 0);
  assert (strcmp (E3.Args, "b=2") == 0);

  free (Data);
  printf ("[PASS] Real OPD2404 unixnu.toml parsed: args=%zu bytes, path=%s\n",
          ALen, E.KernelPath);
}

static void TestBootConfig (void)
{
  SHARKY_BOOT_CFG Cfg;
  SharkyInitBootCfg (&Cfg);
  assert (Cfg.TimeoutSec == 10u && Cfg.HasTimeout == 0u);

  const char *CfgText =
    "\xEF\xBB\xBF# Caihong triple-boot config\r\n"
    "timeout=7\r\n"
    "default=macos\r\n"
    "macos_label=macOS 27\r\n"
    "windows_label=Windows 11\r\n"
    "android_label=ColorOS 16\r\n"
    "fastboot_label=Fastboot\r\n"
    "lang=en\r\n"
    "remember_last=1\r\n"
    "once=macos\r\n";
  SharkyParseBootCfg (CfgText, strlen (CfgText), &Cfg);
  assert (Cfg.HasTimeout == 1u && Cfg.TimeoutSec == 7u);
  assert (strcmp (Cfg.DefaultMatch, "macos") == 0);
  assert (strcmp (Cfg.MacOsLabel, "macOS 27") == 0);
  assert (strcmp (Cfg.WindowsLabel, "Windows 11") == 0);
  assert (strcmp (Cfg.AndroidLabel, "ColorOS 16") == 0);
  assert (strcmp (Cfg.FastbootLabel, "Fastboot") == 0);
  assert (Cfg.Lang == SHARKY_LANG_EN && Cfg.HasLang == 1u);
  assert (Cfg.RememberLast == 1u);
  assert (strcmp (Cfg.OnceMatch, "macos") == 0);

  /* Round-trip through SharkyFormatBootCfg() */
  char Out[2048];
  sharky_usize FmtLen = SharkyFormatBootCfg (&Cfg, Out, sizeof (Out));
  assert (FmtLen > 0u);
  assert (strstr (Out, "timeout=7") != NULL);
  assert (strstr (Out, "default=macos") != NULL);
  assert (strstr (Out, "macos_label=macOS 27") != NULL);
  SHARKY_BOOT_CFG Cfg2;
  SharkyInitBootCfg (&Cfg2);
  SharkyParseBootCfg (Out, FmtLen, &Cfg2);
  assert (Cfg2.TimeoutSec == 7u && Cfg2.HasTimeout == 1u);
  assert (strcmp (Cfg2.DefaultMatch, "macos") == 0);
  assert (strcmp (Cfg2.MacOsLabel, "macOS 27") == 0);
  assert (Cfg2.RememberLast == 1u);

  /* timeout=0 disables countdown and is preserved */
  SHARKY_BOOT_CFG Cfg3;
  SharkyInitBootCfg (&Cfg3);
  const char *Zero = "timeout = 0\n";
  SharkyParseBootCfg (Zero, strlen (Zero), &Cfg3);
  assert (Cfg3.HasTimeout == 1u && Cfg3.TimeoutSec == 0u);

  /* Android boot image v4 os_version decoding (Android 16) */
  char And[32];
  sharky_u32 OsVer = ((16u << 14) << 11) | ((26u << 4) | 8u);
  assert (SharkyFormatAndroidOsVersion (OsVer, And, sizeof (And)) == 1u);
  assert (strcmp (And, "Android 16") == 0);

  printf ("[PASS] SharkyBootConfig timeout/default=macos/macos_label=/round-trip\n");
}

static void TestSlotCoreDecision (void)
{
  /* Stage 3: single-slot Dualboot active -> warm dualboot (zero GPT writes). */
  assert (SharkyDecideHyperOsSlotSwitch (SharkySlotA, SharkyBootImgDualboot, SharkyBootImgHyperOs)
          == SharkySwitchWarmDualboot);
  /* Booted via fastboot boot on stock HyperOS slot -> already HyperOS. */
  assert (SharkyDecideHyperOsSlotSwitch (SharkySlotA, SharkyBootImgHyperOs, SharkyBootImgHyperOs)
          == SharkySwitchAlreadyHyperOs);
  /* Stage 2: boot_b test UEFI active + boot_a stock HyperOS -> legacy switch decision
   * (CaihongAutoBoot deliberately ignores this and does zero-GPT cold reset fallback). */
  assert (SharkyDecideHyperOsSlotSwitch (SharkySlotB, SharkyBootImgHyperOs, SharkyBootImgUefi)
          == SharkySwitchToSlotA);
  assert (SharkyDecideHyperOsSlotSwitch (SharkySlotA, SharkyBootImgUefi, SharkyBootImgUefi)
          == SharkySwitchNoAction);
  printf ("[PASS] SharkySlotCore HyperOS decision matrix\n");
}

static void FillFourCardSpec (SHARKY_MENU_SPEC *Spec)
{
  SharkyInitMenuSpec (Spec, 4u);
  SharkyCopyUtf8 (Spec->Brand, sizeof (Spec->Brand), "OnePlus Pad Pro  |  CAIHONG");
  SharkyCopyUtf8 (Spec->HwInfo, sizeof (Spec->HwInfo), "SM8650  |  OPD2404");

  SHARKY_MENU_ENTRY_DESC *It = &Spec->Items[0];
  SharkyCopyUtf8 (It->Label, sizeof (It->Label), "Windows 11");
  SharkyCopyUtf8 (It->Subtitle, sizeof (It->Subtitle), "ARM64 Desktop  |  256 GB NTFS");
  It->Icon = SharkyIconWindows; It->Role = SharkyRolePrimary; It->Shortcut = '1'; It->IsDefault = 1u;

  It = &Spec->Items[1];
  SharkyCopyUtf8 (It->Label, sizeof (It->Label), "macOS 27");
  SharkyCopyUtf8 (It->Subtitle, sizeof (It->Subtitle), "Apple Silicon  |  128 GB APFS");
  It->Icon = SharkyIconMacOs; It->Role = SharkyRolePrimary; It->Shortcut = '2';

  It = &Spec->Items[2];
  SharkyCopyUtf8 (It->Label, sizeof (It->Label), "ColorOS 16");
  SharkyCopyUtf8 (It->Subtitle, sizeof (It->Subtitle), "Android 16  |  256 GB");
  It->Icon = SharkyIconHyperOs; It->Role = SharkyRolePrimary; It->Shortcut = '3';

  It = &Spec->Items[3];
  SharkyCopyUtf8 (It->Label, sizeof (It->Label), "Fastboot");
  SharkyCopyUtf8 (It->Subtitle, sizeof (It->Subtitle), "Bootloader  |  Fastboot mode");
  It->Icon = SharkyIconFastboot; It->Role = SharkyRoleUtility; It->Shortcut = '4';
}

static void TestMenu3000x2120 (void)
{
  const uint32_t W = 3000u, H = 2120u;
  const size_t N = (size_t)W * (size_t)H;
  uint32_t *BufA = (uint32_t *)malloc (N * sizeof (uint32_t));
  uint32_t *BufB = (uint32_t *)malloc (N * sizeof (uint32_t));
  uint32_t *BufC = (uint32_t *)malloc (N * sizeof (uint32_t));
  assert (BufA != NULL && BufB != NULL && BufC != NULL);
  memset (BufA, 0xA5, N * sizeof (uint32_t));
  memset (BufB, 0x5A, N * sizeof (uint32_t));
  memset (BufC, 0x00, N * sizeof (uint32_t));

  SHARKY_FB FbA = { BufA, W, H, W, SharkyPixelBgrx };
  SHARKY_FB FbB = { BufB, W, H, W, SharkyPixelBgrx };
  SHARKY_FB FbC = { BufC, W, H, W, SharkyPixelBgrx };

  SHARKY_MENU_SPEC Spec;
  FillFourCardSpec (&Spec);
  SHARKY_MENU_LAYOUT L;
  memset (&L, 0xCC, sizeof (L));

  const char *Status = "5 sec until macOS 27  |  Press any key to cancel";
  SharkyMenuRenderRich (&FbA, &Spec, 1u, 750u, Status, SHARKY_COL_ACCENT_WIN, &L);

  /* Layout sanity on native 3000x2120 panel */
  assert (L.ItemCount == 4u);
  assert (L.ScaleNum == 2120u && L.ScaleDen == 2032u);
  assert (L.TitleRect.X >= 0 && L.TitleRect.Y >= 0);
  assert (L.TitleRect.X + L.TitleRect.W <= (int32_t)W);
  assert (L.TitleRect.Y + L.TitleRect.H <= (int32_t)H);
  for (uint32_t i = 0u; i < 4u; i++) {
    const SHARKY_RECT *R = &L.CardRect[i];
    assert (R->W > 1000 && R->W < (int32_t)W);
    assert (R->H > 150 && R->H < 300);
    assert (R->X >= 0 && R->Y >= 0);
    assert (R->X + R->W <= (int32_t)W);
    assert (R->Y + R->H <= (int32_t)H);
    if (i > 0u) {
      const SHARKY_RECT *P = &L.CardRect[i - 1u];
      assert (P->Y + P->H < R->Y);
      assert (P->X == R->X && P->W == R->W && P->H == R->H);
    }
  }
  assert (L.CardsBounds.X >= 0 && L.CardsBounds.Y >= 0);
  assert (L.CardsBounds.X + L.CardsBounds.W <= (int32_t)W);
  assert (L.CardsBounds.Y + L.CardsBounds.H <= (int32_t)H);

  /* Card backgrounds + selection colors: canvas, unselected, selected. */
  const SHARKY_RECT *R0 = &L.CardRect[0];
  const SHARKY_RECT *R1 = &L.CardRect[1];
  assert (BufA[(size_t)(R0->Y + 20) * W + (R0->X + R0->W - 60)] == SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CARD_UNS_BG));
  assert (BufA[(size_t)(R1->Y + 20) * W + (R1->X + R1->W - 60)] == SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CARD_SEL_BG));
  assert (BufA[0] == SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CANVAS));
  assert (BufA[N - 1u] == SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CANVAS));

  /* Icon region must contain non-background accent pixels for every card type. */
  for (uint32_t i = 0u; i < 4u; i++) {
    const SHARKY_RECT *R = &L.CardRect[i];
    int32_t Icx = R->X + L.IconInsetX + L.IconSize / 2;
    int32_t Icy = R->Y + R->H / 2;
    uint32_t BgPx = SharkyPackHex (SharkyPixelBgrx, (i == 1u) ? SHARKY_COL_CARD_SEL_BG : SHARKY_COL_CARD_UNS_BG);
    uint32_t Diff = 0u;
    for (int32_t Dy = -L.IconSize / 2; Dy <= L.IconSize / 2; Dy++) {
      for (int32_t Dx = -L.IconSize / 2; Dx <= L.IconSize / 2; Dx++) {
        int32_t X = Icx + Dx, Y = Icy + Dy;
        assert (X >= 0 && Y >= 0 && X < (int32_t)W && Y < (int32_t)H);
        if (BufA[(size_t)Y * W + (size_t)X] != BgPx) { Diff++; }
      }
    }
    assert (Diff > 500u); /* icon really rendered */
  }

  /* Label / subtitle text must paint bright pixels in the text column */
  uint32_t TextDiff = 0u;
  for (int32_t Y = R1->Y + 10; Y < R1->Y + R1->H - 30; Y++) {
    for (int32_t X = R1->X + L.TextInsetX; X < R1->X + L.TextInsetX + 700; X++) {
      uint32_t Px = BufA[(size_t)Y * W + (size_t)X];
      if (Px == SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CARD_SEL_TX) ||
          Px == SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CARD_SEL_SUB)) { TextDiff++; }
    }
  }
  assert (TextDiff > 1000u);

  /* Header / footer / status pixels present (non-canvas) */
  uint32_t HeaderNonCanvas = 0u;
  for (int32_t Y = L.BrandCenterY - 25; Y < L.BrandCenterY + 25; Y++) {
    if (Y < 0 || Y >= (int32_t)H) { continue; }
    for (int32_t X = 0; X < (int32_t)W; X += 3) {
      if (BufA[(size_t)Y * W + (size_t)X] != SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CANVAS)) { HeaderNonCanvas++; }
    }
  }
  assert (HeaderNonCanvas > 20u);
  uint32_t FooterNonCanvas = 0u;
  for (int32_t Y = L.FooterCenterY - 20; Y < L.FooterCenterY + 20; Y++) {
    if (Y < 0 || Y >= (int32_t)H) { continue; }
    for (int32_t X = 0; X < (int32_t)W; X += 3) {
      if (BufA[(size_t)Y * W + (size_t)X] != SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CANVAS)) { FooterNonCanvas++; }
    }
  }
  assert (FooterNonCanvas > 20u);

  /* Rendering Buffer B with Selected=1 gives identical result to A (determinism). */
  SharkyMenuRenderRich (&FbB, &Spec, 1u, 750u, Status, SHARKY_COL_ACCENT_WIN, NULL);
  assert (memcmp (BufA, BufB, N * sizeof (uint32_t)) == 0);

  /* Dirty card redraw parity: full render Selected=3 vs incremental RenderCards() */
  SHARKY_MENU_LAYOUT L2;
  SharkyMenuRenderRich (&FbB, &Spec, 1u, 0u, Status, SHARKY_COL_ACCENT_WIN, &L2);
  SharkyMenuRenderRich (&FbA, &Spec, 3u, 0u, Status, SHARKY_COL_ACCENT_WIN, NULL);
  SharkyMenuRenderCards (&FbB, &L2, 3u, 0u);
  assert (memcmp (BufA, BufB, N * sizeof (uint32_t)) == 0);

  /* Selecting a different card changes card pixels */
  SharkyMenuRenderRich (&FbB, &Spec, 0u, 0u, Status, SHARKY_COL_ACCENT_WIN, NULL);
  assert (memcmp (BufA, BufB, N * sizeof (uint32_t)) != 0);

  /* Hairline incremental parity + strict dirty-rect isolation across progress values */
  SharkyMenuRenderRich (&FbB, &Spec, 1u, 0u, NULL, 0u, &L2);
  memcpy (BufC, BufB, N * sizeof (uint32_t));
  SHARKY_FB FbRef = { BufA, W, H, W, SharkyPixelBgrx };
  const uint32_t ProgressSeq[5] = { 1000u, 750u, 500u, 250u, 0u };
  for (size_t s = 0u; s < 5u; s++) {
    uint32_t Prog = ProgressSeq[s];
    SharkyMenuRenderRich (&FbRef, &Spec, 1u, Prog, NULL, 0u, NULL);
    memcpy (BufC, BufB, N * sizeof (uint32_t)); /* snapshot before incremental update */
    SHARKY_RECT Dirty;
    SharkyMenuUpdateHairline (&FbB, &L2, 1u, Prog, &Dirty);
    assert (Dirty.W > 0 && Dirty.H > 0 && Dirty.H <= 16);
    assert (Dirty.X >= 0 && Dirty.Y >= 0);
    assert (Dirty.X + Dirty.W <= (int32_t)W && Dirty.Y + Dirty.H <= (int32_t)H);
    assert (memcmp (BufB, BufA, N * sizeof (uint32_t)) == 0);
    /* Pixels outside the dirty rect must be untouched */
    for (int32_t Y = 0; Y < (int32_t)H; Y++) {
      if (Y >= Dirty.Y && Y < Dirty.Y + Dirty.H) {
        if (Dirty.X > 0) {
          assert (memcmp (&BufB[(size_t)Y * W], &BufC[(size_t)Y * W], (size_t)Dirty.X * 4u) == 0);
        }
        int32_t Rx = Dirty.X + Dirty.W;
        if (Rx < (int32_t)W) {
          assert (memcmp (&BufB[(size_t)Y * W + (size_t)Rx], &BufC[(size_t)Y * W + (size_t)Rx],
                          (size_t)((int32_t)W - Rx) * 4u) == 0);
        }
      } else {
        assert (memcmp (&BufB[(size_t)Y * W], &BufC[(size_t)Y * W], (size_t)W * 4u) == 0);
      }
    }
  }

  /* Stride-padding safety: render with Stride > Width must never touch padding */
  {
    const uint32_t SW = 640u, SH = 400u, Stride = 700u;
    size_t SN = (size_t)SH * Stride;
    uint32_t *PadBuf = (uint32_t *)malloc (SN * sizeof (uint32_t));
    assert (PadBuf != NULL);
    for (size_t i = 0u; i < SN; i++) { PadBuf[i] = 0xDEADBEEFu; }
    SHARKY_FB FbPad = { PadBuf, SW, SH, Stride, SharkyPixelRgbx };
    SHARKY_MENU_LAYOUT LPad;
    SharkyMenuRenderRich (&FbPad, &Spec, 0u, 500u, "Booting...", SHARKY_COL_ACCENT, &LPad);
    for (uint32_t Y = 0u; Y < SH; Y++) {
      for (uint32_t X = SW; X < Stride; X++) {
        assert (PadBuf[(size_t)Y * Stride + X] == 0xDEADBEEFu);
      }
    }
    free (PadBuf);
  }

  /* Legacy wrappers: full render + clear */
  SharkyMenuClearFramebuffer (&FbC);
  for (size_t i = 0u; i < N; i++) { assert (BufC[i] == 0x00000000u); }
  SharkyMenuRenderFull (&FbC, 0u, 1000u, NULL);
  assert (BufC[0] == SharkyPackHex (SharkyPixelBgrx, SHARKY_COL_CANVAS));
  assert (BufC[N / 2u] != 0u);

  /* UTF-8 helper strips non-ASCII cleanly */
  char Utf[32];
  SharkyCopyUtf8 (Utf, sizeof (Utf), "macOS 27 苹果 OS");
  assert (strcmp (Utf, "macOS 27  OS") == 0);

  free (BufA);
  free (BufB);
  free (BufC);
  printf ("[PASS] 4-card 3000x2120 triple-boot menu render, icons, subtitles, dirty-rect & hairline parity\n");
}

static void TestBootResetMacOsOneShot (void)
{
  /* Constant contract: "SHKM" LE = 0x4D4B4853, distinct from "SHKY" = 0x594B4853. */
  assert (BR_DUALBOOT_MACOS_MAGIC == 0x4D4B4853u);
  assert (BR_DUALBOOT_MAGIC == 0x594B4853u);
  assert (BR_DUALBOOT_MACOS_MAGIC != BR_DUALBOOT_MAGIC);
  {
    uint32_t Shkm = BR_DUALBOOT_MACOS_MAGIC;
    const uint8_t *B = (const uint8_t *)&Shkm;
    assert (B[0] == 'S' && B[1] == 'H' && B[2] == 'K' && B[3] == 'M');
  }

  /* Software SPMI Arbiter v7 + PMK8550 SDAM2 cell model (PPID 0x085, bytes 0x70..0x73). */
  uint32_t *Core = (uint32_t *)calloc (0x3000u / 4u, sizeof (uint32_t));
  uint32_t *Cnfg = (uint32_t *)calloc (0x1000u / 4u, sizeof (uint32_t));
  uint32_t *Obs  = (uint32_t *)calloc (0x8000u / 4u, sizeof (uint32_t));
  uint32_t *Chn  = (uint32_t *)calloc (0x8000u / 4u, sizeof (uint32_t));
  uint8_t Sdam[256];
  assert (Core != NULL && Cnfg != NULL && Obs != NULL && Chn != NULL);
  memset (Sdam, 0xA5, sizeof (Sdam));

  Core[0] = 0x70000000u; /* SPMI Arbiter v7 */
  Core[BR_FEATURES / 4] = 4u;
  /* APID0 PPID 0x071 EE0; APID1 PPID 0x085 EE1 (must be skipped); APID2 PPID 0x085 EE0 = SDAM2 */
  Core[(BR_APID_MAP + 4 * 0) / 4] = (0x071u << 8);
  Core[(BR_APID_MAP + 4 * 1) / 4] = (0x085u << 8);
  Core[(BR_APID_MAP + 4 * 2) / 4] = (0x085u << 8);
  Core[(BR_APID_MAP + 4 * 3) / 4] = (0x1EEu << 8);
  Cnfg[(BR_CNFG_OWNER + 4 * 0) / 4] = 0u;
  Cnfg[(BR_CNFG_OWNER + 4 * 1) / 4] = 1u;
  Cnfg[(BR_CNFG_OWNER + 4 * 2) / 4] = 0u;
  Cnfg[(BR_CNFG_OWNER + 4 * 3) / 4] = 0u;

  struct br_arbiter Arb = { Core, Cnfg, 0 };
  struct br_found F;
  uint32_t Shkm = BR_DUALBOOT_MACOS_MAGIC;
  uint32_t Beacon = 0u;
  uint32_t After = 0u;
  uint32_t ObsOff, ChnOff;
  uint32_t *ObsCh, *ChnCh;

  assert (br_find_ppid (&Arb, BR_SDAM2_PPID, &F) == 0);
  assert (F.apid == 2 && F.owner == 0);

  ObsOff = (uint32_t)F.apid * BR_OBS_APID_STRIDE;
  ChnOff = (uint32_t)F.apid * BR_CHNL_APID_STRIDE;
  ObsCh = (uint32_t *)((uint8_t *)Obs + ObsOff);
  ChnCh = (uint32_t *)((uint8_t *)Chn + ChnOff);

  /* Step 1: Windows QcomPower wrote "SHKM" to SDAM2 0x70..0x73; observer read returns it. */
  memcpy (Sdam + BR_DUALBOOT_CELL, &Shkm, 4u);
  ObsCh[BR_STATUS / 4] = BR_STATUS_DONE;
  ObsCh[BR_RDATA0 / 4] = Shkm;
  assert (br_read32 ((volatile uint32_t *)Obs, &Arb, F.apid, BR_DUALBOOT_CELL, &Beacon) == 0);
  assert (Beacon == BR_DUALBOOT_MACOS_MAGIC);
  assert (ObsCh[BR_CMD / 4] == ((1u << 27) | ((uint32_t)BR_DUALBOOT_CELL << 4) | 3u));

  /* Step 2: strict one-shot clear BEFORE macOS handoff (write 0, readback 0). */
  ObsCh[BR_RDATA0 / 4] = 0u;
  ChnCh[BR_STATUS / 4] = BR_STATUS_DONE;
  ObsCh[BR_STATUS / 4] = BR_STATUS_DONE;
  assert (br_set_dualboot_magic ((volatile uint32_t *)Obs, (volatile uint32_t *)Chn, &Arb,
                                 F.apid, 0u, &After) == 0);
  assert (After == 0u);
  assert (ChnCh[BR_WDATA0 / 4] == 0u);
  assert (ChnCh[BR_CMD / 4] == (((uint32_t)BR_DUALBOOT_CELL << 4) | 3u));
  memcpy (Sdam + BR_DUALBOOT_CELL, &After, 4u);
  for (unsigned I = 0u; I < 4u; I++) { assert (Sdam[BR_DUALBOOT_CELL + I] == 0u); }
  assert (Sdam[BR_DUALBOOT_CELL - 1u] == 0xA5u);
  assert (Sdam[BR_DUALBOOT_CELL + 4u] == 0xA5u);

  /* Step 3: one-shot guarantee: any later reboot / kernel panic reads 0 -> Sharky Boot Menu. */
  ObsCh[BR_RDATA0 / 4] = 0u;
  Beacon = 0xFFFFFFFFu;
  assert (br_read32 ((volatile uint32_t *)Obs, &Arb, F.apid, BR_DUALBOOT_CELL, &Beacon) == 0);
  assert (Beacon == 0u && Beacon != BR_DUALBOOT_MACOS_MAGIC);

  /* Step 4: a clear that did not stick (readback still SHKM) is rejected -> no macOS jump. */
  ObsCh[BR_RDATA0 / 4] = BR_DUALBOOT_MACOS_MAGIC;
  ChnCh[BR_STATUS / 4] = BR_STATUS_DONE;
  ObsCh[BR_STATUS / 4] = BR_STATUS_DONE;
  After = 0u;
  assert (br_set_dualboot_magic ((volatile uint32_t *)Obs, (volatile uint32_t *)Chn, &Arb,
                                 F.apid, 0u, &After) == 40);
  assert (After == BR_DUALBOOT_MACOS_MAGIC);

  /* Step 5: observer STATUS error / timeout propagate (fall through to Sharky Boot Menu). */
  ObsCh[BR_STATUS / 4] = BR_STATUS_DONE | 0x02u;
  assert (br_read32 ((volatile uint32_t *)Obs, &Arb, F.apid, BR_DUALBOOT_CELL, &Beacon) == 2);
  ObsCh[BR_STATUS / 4] = 0u;
  assert (br_read32 ((volatile uint32_t *)Obs, &Arb, F.apid, BR_DUALBOOT_CELL, &Beacon) == 1);

  /* Step 6: PPID 0x085 owned only by another EE -> CaihongAutoBoot's owner==ee guard rejects. */
  Cnfg[(BR_CNFG_OWNER + 4 * 2) / 4] = 3u;
  Cnfg[(BR_CNFG_OWNER + 4 * 1) / 4] = 1u;
  assert (br_find_ppid (&Arb, BR_SDAM2_PPID, &F) == 0);
  assert (F.owner != Arb.ee);

  free (Core); free (Cnfg); free (Obs); free (Chn);
  printf ("[PASS] BootResetCore BR_DUALBOOT_MACOS_MAGIC (SHKM) + SDAM2 one-shot consume/clear guarantee\n");
}

int main (void)
{
  printf ("=== Sharky Boot Menu / Config host tests (OnePlus Pad Pro / OPD2404 / caihong) ===\n");
  TestRealUnixnuToml ();
  TestBootConfig ();
  TestSlotCoreDecision ();
  TestBootResetMacOsOneShot ();
  TestMenu3000x2120 ();
  printf ("=== ALL TESTS PASSED ===\n");
  return 0;
}
