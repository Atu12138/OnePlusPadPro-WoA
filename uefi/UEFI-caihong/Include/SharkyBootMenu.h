// SPDX-License-Identifier: MIT
// SharkyBootMenu.h — Portable, zero-float, zero-heap full-screen 32-bit GOP
// framebuffer renderer for OnePlus Pad Pro (OPD2404 / caihong / SM8650, 3000x2120 native).
//
// Features:
//   - Solid matte dark obsidian aesthetic (#0B0D12), ZERO gradients anywhere.
//   - Analytical Q24.8 fixed-point Signed Distance Field (SDF) rounded cards
//     with razor-crisp subpixel anti-aliased borders, left accent pill and
//     a crisp bottom countdown hairline.
//   - Retina 8-bit anti-aliased Inter typography (SharkyBootMenuFont.h):
//       * Pre-kerned Inter SemiBold title ("Sharky Boot Menu")
//       * Full printable ASCII (0x20..0x7E) Inter Medium atlas + FreeType kerning
//         for ANY dynamically discovered OS label / capacity subtitle.
//   - High-resolution analytical SDF OS icons (no external bitmap headers):
//       * Windows (4-pane), macOS (Apple silhouette), ColorOS/Android (robot),
//         Fastboot (lightning bolt), Generic (disc).
//   - Triple-boot card layout: 1..6 items, each with icon + two-line text
//     (label + partition-capacity subtitle), optional DEFAULT badge and
//     quick-select keycap ('1'..'6'), brand header and footer status line.
//   - Exact 1:1 native fast path at 2032 height and bilinear scaling for any
//     arbitrary resolution / aspect ratio (e.g. 3000x2120, 3048x2032, 1920x1080).
//   - Full-screen pure-black framebuffer clear (0x00000000) across entire Stride*Height.
#ifndef SHARKY_BOOT_MENU_H
#define SHARKY_BOOT_MENU_H

#include "SharkyBootMenuFont.h"

#define SHARKY_MENU_ITEM_COUNT  2u  /* Legacy default count */
#define SHARKY_MENU_MAX_ITEMS   6u  /* Dynamic multi-OS capacity (1..6 cards) */
#define SHARKY_MENU_LABEL_MAX   64u /* Null-terminated ASCII display label buffer */
#define SHARKY_MENU_SUB_MAX     64u /* Null-terminated ASCII subtitle buffer */
#define SHARKY_MENU_TEXT_MAX    96u /* Brand / footer / status text buffer */
#define SHARKY_MENU_REF_HEIGHT  2032u

/* Exact solid matte dark palette (0x00RRGGBB) — ZERO gradients */
#define SHARKY_COL_CANVAS       0x0B0D12u
#define SHARKY_COL_TITLE        0xF4F7FBu
#define SHARKY_COL_CARD_SEL_BG  0x1A202Cu
#define SHARKY_COL_CARD_SEL_BD  0x4D8DFFu
#define SHARKY_COL_CARD_SEL_TX  0xF4F7FBu
#define SHARKY_COL_CARD_SEL_SUB 0xB9C7DEu
#define SHARKY_COL_CARD_UNS_BG  0x12151Cu
#define SHARKY_COL_CARD_UNS_BD  0x252C3Au
#define SHARKY_COL_CARD_UNS_TX  0x9AA6BAu
#define SHARKY_COL_CARD_UNS_SUB 0x6F7A8Cu
#define SHARKY_COL_ACCENT       0x4D8DFFu
#define SHARKY_COL_TEXT_DIM     0x7C8798u
#define SHARKY_COL_ACCENT_WIN   0x4EA8FFu
#define SHARKY_COL_ACCENT_MAC   0xE4E6EAu
#define SHARKY_COL_ACCENT_OS    0x38D490u
#define SHARKY_COL_ACCENT_FAST  0xDCDFE4u
#define SHARKY_COL_ACCENT_PWR   0xF07A7Au
#define SHARKY_COL_ACCENT_GEN   0x8A94A6u

typedef enum {
  SharkyPixelBgrx = 0, /* EFI PixelBlueGreenRedReserved8BitPerColor: LE 0x00RRGGBB */
  SharkyPixelRgbx = 1  /* EFI PixelRedGreenBlueReserved8BitPerColor: LE 0x00BBGGRR */
} SHARKY_PIXEL_FORMAT;

typedef struct {
  sharky_u32         *Pixels;
  sharky_u32          Width;
  sharky_u32          Height;
  sharky_u32          Stride; /* PixelsPerScanLine (>= Width) */
  SHARKY_PIXEL_FORMAT Format;
} SHARKY_FB;

typedef struct {
  sharky_i32 X;
  sharky_i32 Y;
  sharky_i32 W;
  sharky_i32 H;
} SHARKY_RECT;

typedef enum {
  SharkyIconGeneric  = 0,
  SharkyIconWindows  = 1,
  SharkyIconMacOs    = 2,
  SharkyIconHyperOs  = 3, /* ColorOS / Android robot */
  SharkyIconColorOs  = 3,
  SharkyIconFastboot = 4,
  SharkyIconPower    = 5
} SHARKY_MENU_ICON;

typedef enum {
  SharkyRolePrimary = 0,
  SharkyRoleUtility = 1
} SHARKY_MENU_ROLE;

typedef struct {
  char             Label[SHARKY_MENU_LABEL_MAX];
  char             Subtitle[SHARKY_MENU_SUB_MAX];
  SHARKY_MENU_ICON Icon;
  SHARKY_MENU_ROLE Role;
  char             Shortcut;    /* '1'..'6' quick-select hint, 0 = none */
  sharky_u8        IsDefault;   /* 1 = draw DEFAULT badge */
  sharky_u32       AccentHex;   /* 0 = automatic per-icon accent */
} SHARKY_MENU_ENTRY_DESC;

typedef struct {
  char                   Brand[SHARKY_MENU_TEXT_MAX];
  char                   HwInfo[SHARKY_MENU_TEXT_MAX];
  char                   Footer[SHARKY_MENU_TEXT_MAX];
  sharky_u32             ItemCount;
  SHARKY_MENU_ENTRY_DESC Items[SHARKY_MENU_MAX_ITEMS];
} SHARKY_MENU_SPEC;

typedef struct {
  sharky_u32      ScaleNum;
  sharky_u32      ScaleDen;
  sharky_u32      ItemCount;
  SHARKY_MENU_SPEC Spec;
  SHARKY_RECT     TitleRect;
  SHARKY_RECT     CardRect[SHARKY_MENU_MAX_ITEMS];
  SHARKY_RECT     CardsBounds;
  sharky_i32      CardRadius256;
  sharky_i32      BorderWidth256;
  sharky_i32      PillInsetX;
  sharky_i32      PillWidth;
  sharky_i32      PillHeight;
  sharky_i32      TextInsetX;
  sharky_i32      TextRightPad;
  sharky_i32      HairlineHeight;
  sharky_i32      IconInsetX;
  sharky_i32      IconSize;
  sharky_i32      SubScaleNum;
  sharky_i32      SubScaleDen;
  sharky_i32      KeycapSize;
  sharky_i32      BadgeHeight;
  sharky_i32      BarScaleNum;
  sharky_i32      BarScaleDen;
  sharky_i32      BrandCenterY;
  sharky_i32      FooterCenterY;
} SHARKY_MENU_LAYOUT;

static inline void
SharkyCopyLabel (char *Dst, sharky_u32 DstCap, const char *Src)
{
  if (Dst == NULL || DstCap == 0u) {
    return;
  }
  sharky_u32 i = 0u;
  if (Src != NULL) {
    while (Src[i] != '\0' && i + 1u < DstCap) {
      sharky_u8 Ch = (sharky_u8)Src[i];
      Dst[i] = (Ch >= SHARKY_FONT_ASCII_FIRST && Ch <= SHARKY_FONT_ASCII_LAST) ? (char)Ch : ' ';
      i++;
    }
  }
  Dst[i] = '\0';
}

/* Copy UTF-8 text into the ASCII-only bitmap font buffer: printable ASCII is kept,
 * multi-byte UTF-8 code points are skipped cleanly (no stray '?' garbage). */
static inline void
SharkyCopyUtf8 (char *Dst, sharky_u32 DstCap, const char *Src)
{
  if (Dst == NULL || DstCap == 0u) {
    return;
  }
  sharky_u32 Out = 0u;
  if (Src != NULL) {
    for (sharky_u32 i = 0u; Src[i] != '\0' && Out + 1u < DstCap; i++) {
      sharky_u8 Ch = (sharky_u8)Src[i];
      if (Ch < SHARKY_FONT_ASCII_FIRST) {
        if (Ch == '\t' || Ch == '\r' || Ch == '\n') {
          Dst[Out++] = ' ';
        }
        continue;
      }
      if (Ch > SHARKY_FONT_ASCII_LAST) {
        continue; /* skip UTF-8 continuation / lead bytes */
      }
      Dst[Out++] = (char)Ch;
    }
  }
  Dst[Out] = '\0';
}

static inline sharky_u32
SharkyPackRgb (SHARKY_PIXEL_FORMAT Fmt, sharky_u8 R, sharky_u8 G, sharky_u8 B)
{
  if (Fmt == SharkyPixelRgbx) {
    return ((sharky_u32)B << 16) | ((sharky_u32)G << 8) | (sharky_u32)R;
  }
  return ((sharky_u32)R << 16) | ((sharky_u32)G << 8) | (sharky_u32)B;
}

static inline sharky_u32
SharkyPackHex (SHARKY_PIXEL_FORMAT Fmt, sharky_u32 RgbHex)
{
  sharky_u8 R = (sharky_u8)((RgbHex >> 16) & 0xFFu);
  sharky_u8 G = (sharky_u8)((RgbHex >> 8) & 0xFFu);
  sharky_u8 B = (sharky_u8)(RgbHex & 0xFFu);
  return SharkyPackRgb (Fmt, R, G, B);
}

static inline void
SharkyUnpackPixel (SHARKY_PIXEL_FORMAT Fmt, sharky_u32 Px, sharky_u8 *R, sharky_u8 *G, sharky_u8 *B)
{
  if (Fmt == SharkyPixelRgbx) {
    *R = (sharky_u8)(Px & 0xFFu);
    *G = (sharky_u8)((Px >> 8) & 0xFFu);
    *B = (sharky_u8)((Px >> 16) & 0xFFu);
  } else {
    *R = (sharky_u8)((Px >> 16) & 0xFFu);
    *G = (sharky_u8)((Px >> 8) & 0xFFu);
    *B = (sharky_u8)(Px & 0xFFu);
  }
}

static inline sharky_u32
SharkyBlendRgb (SHARKY_PIXEL_FORMAT Fmt, sharky_u32 BgPx, sharky_u32 FgHex, sharky_u32 Alpha255)
{
  if (Alpha255 == 0u) {
    return BgPx;
  }
  if (Alpha255 >= 255u) {
    return SharkyPackHex (Fmt, FgHex);
  }
  sharky_u8 Br, Bg, Bb;
  SharkyUnpackPixel (Fmt, BgPx, &Br, &Bg, &Bb);
  sharky_u32 Fr = (FgHex >> 16) & 0xFFu;
  sharky_u32 Fg = (FgHex >> 8) & 0xFFu;
  sharky_u32 Fb = FgHex & 0xFFu;
  sharky_u32 Inv = 255u - Alpha255;
  sharky_u8 Or = (sharky_u8)((Fr * Alpha255 + (sharky_u32)Br * Inv + 127u) / 255u);
  sharky_u8 Og = (sharky_u8)((Fg * Alpha255 + (sharky_u32)Bg * Inv + 127u) / 255u);
  sharky_u8 Ob = (sharky_u8)((Fb * Alpha255 + (sharky_u32)Bb * Inv + 127u) / 255u);
  return SharkyPackRgb (Fmt, Or, Og, Ob);
}

/* Mix two 0xRRGGBB colors (Alpha255 = weight of FgHex). */
static inline sharky_u32
SharkyMixHex (sharky_u32 BgHex, sharky_u32 FgHex, sharky_u32 Alpha255)
{
  if (Alpha255 == 0u) { return BgHex; }
  if (Alpha255 >= 255u) { return FgHex; }
  sharky_u32 Inv = 255u - Alpha255;
  sharky_u32 R = (((FgHex >> 16) & 0xFFu) * Alpha255 + ((BgHex >> 16) & 0xFFu) * Inv + 127u) / 255u;
  sharky_u32 G = (((FgHex >> 8) & 0xFFu) * Alpha255 + ((BgHex >> 8) & 0xFFu) * Inv + 127u) / 255u;
  sharky_u32 B = ((FgHex & 0xFFu) * Alpha255 + (BgHex & 0xFFu) * Inv + 127u) / 255u;
  return (R << 16) | (G << 8) | B;
}

static inline sharky_u32
SharkyIconAccentHex (SHARKY_MENU_ICON Icon, sharky_u32 OverrideHex)
{
  if (OverrideHex != 0u) {
    return OverrideHex;
  }
  switch (Icon) {
    case SharkyIconWindows:  return SHARKY_COL_ACCENT_WIN;
    case SharkyIconMacOs:    return SHARKY_COL_ACCENT_MAC;
    case SharkyIconHyperOs:  return SHARKY_COL_ACCENT_OS;
    case SharkyIconFastboot: return SHARKY_COL_ACCENT_FAST;
    case SharkyIconPower:    return SHARKY_COL_ACCENT_PWR;
    default:                 return SHARKY_COL_ACCENT_GEN;
  }
}

/* Exact integer floor square root for 64-bit unsigned values (zero float deps). */
static inline sharky_u64
SharkyISqrt64 (sharky_u64 N)
{
  sharky_u64 Res = 0u;
  sharky_u64 Bit = 1ULL << 62;
  while (Bit > N) {
    Bit >>= 2;
  }
  while (Bit != 0u) {
    if (N >= Res + Bit) {
      N -= Res + Bit;
      Res = (Res >> 1) + Bit;
    } else {
      Res >>= 1;
    }
    Bit >>= 2;
  }
  return Res;
}

static inline sharky_i32
SharkyScaleI32 (sharky_i32 Val, sharky_u32 Num, sharky_u32 Den)
{
  if (Num == Den) {
    return Val;
  }
  sharky_i64 Prod = (sharky_i64)Val * (sharky_i64)Num;
  if (Prod >= 0) {
    return (sharky_i32)((Prod + (sharky_i64)(Den / 2u)) / (sharky_i64)Den);
  }
  return (sharky_i32)((Prod - (sharky_i64)(Den / 2u)) / (sharky_i64)Den);
}

static inline sharky_i32
SharkyClampCov255 (sharky_i64 Dist256)
{
  /* Smooth 1-pixel anti-aliasing ramp over [-128, +128] in Q24.8 subpixel units. */
  sharky_i64 Cov = 128 - Dist256;
  if (Cov <= 0) {
    return 0;
  }
  if (Cov >= 256) {
    return 255;
  }
  return (sharky_i32)((Cov * 255 + 128) >> 8);
}

/* Rounded-box SDF in Q24.8 subpixel coordinates (negative inside). */
static inline sharky_i64
SharkyRoundedBoxDist256 (
  sharky_i64 X256,
  sharky_i64 Y256,
  sharky_i64 Cx256,
  sharky_i64 Cy256,
  sharky_i64 Hx256,
  sharky_i64 Hy256,
  sharky_i64 R256
  )
{
  sharky_i64 Dx = X256 - Cx256;
  sharky_i64 Dy = Y256 - Cy256;
  if (Dx < 0) { Dx = -Dx; }
  if (Dy < 0) { Dy = -Dy; }
  if (R256 > Hx256) { R256 = Hx256; }
  if (R256 > Hy256) { R256 = Hy256; }

  sharky_i64 Qx = Dx - (Hx256 - R256);
  sharky_i64 Qy = Dy - (Hy256 - R256);
  if (Qx > 0 && Qy > 0) {
    sharky_u64 Sq = (sharky_u64)Qx * (sharky_u64)Qx + (sharky_u64)Qy * (sharky_u64)Qy;
    return (sharky_i64)SharkyISqrt64 (Sq) - R256;
  }
  return ((Qx > Qy) ? Qx : Qy) - R256;
}

/* Exact analytical rounded-rectangle signed distance at pixel center (Px, Py),
 * returned in Q24.8 units (256 = 1.0 pixel; negative inside, positive outside). */
static inline sharky_i64
SharkyRoundedRectSdf256 (
  sharky_i32 Px,
  sharky_i32 Py,
  sharky_i64 Cx256,
  sharky_i64 Cy256,
  sharky_i64 Hx256,
  sharky_i64 Hy256,
  sharky_i64 R256
  )
{
  sharky_i64 X256 = ((sharky_i64)Px << 8) + 128;
  sharky_i64 Y256 = ((sharky_i64)Py << 8) + 128;
  return SharkyRoundedBoxDist256 (X256, Y256, Cx256, Cy256, Hx256, Hy256, R256);
}

static inline sharky_i64
SharkyCircleDist256 (sharky_i64 X256, sharky_i64 Y256, sharky_i64 Cx256, sharky_i64 Cy256, sharky_i64 R256)
{
  sharky_i64 Dx = X256 - Cx256;
  sharky_i64 Dy = Y256 - Cy256;
  sharky_u64 Sq = (sharky_u64)(Dx * Dx) + (sharky_u64)(Dy * Dy);
  return (sharky_i64)SharkyISqrt64 (Sq) - R256;
}

/* Distance from point (X,Y) to segment (A,B), all Q24.8 coordinates. */
static inline sharky_i64
SharkyDistSeg256 (
  sharky_i64 X256, sharky_i64 Y256,
  sharky_i64 Ax256, sharky_i64 Ay256,
  sharky_i64 Bx256, sharky_i64 By256
  )
{
  sharky_i64 Dx = Bx256 - Ax256;
  sharky_i64 Dy = By256 - Ay256;
  sharky_i64 Px = X256 - Ax256;
  sharky_i64 Py = Y256 - Ay256;
  sharky_i64 Len2 = Dx * Dx + Dy * Dy;
  if (Len2 <= 0) {
    return (sharky_i64)SharkyISqrt64 ((sharky_u64)(Px * Px + Py * Py));
  }
  sharky_i64 Dot = Px * Dx + Py * Dy;
  if (Dot <= 0) {
    return (sharky_i64)SharkyISqrt64 ((sharky_u64)(Px * Px + Py * Py));
  }
  if (Dot >= Len2) {
    sharky_i64 Qx = X256 - Bx256;
    sharky_i64 Qy = Y256 - By256;
    return (sharky_i64)SharkyISqrt64 ((sharky_u64)(Qx * Qx + Qy * Qy));
  }
  sharky_i64 Cross = Px * Dy - Py * Dx;
  if (Cross < 0) { Cross = -Cross; }
  sharky_i64 Len = (sharky_i64)SharkyISqrt64 ((sharky_u64)Len2);
  if (Len <= 0) {
    return 0;
  }
  return Cross / Len;
}

static inline sharky_i64
SharkyMin64 (sharky_i64 A, sharky_i64 B)
{
  return (A < B) ? A : B;
}

static inline sharky_i64
SharkyMax64 (sharky_i64 A, sharky_i64 B)
{
  return (A > B) ? A : B;
}

/* ---------- Analytical SDF OS icons (all evaluated in Q24.8) ---------- */

static inline sharky_i64
SharkyIconDistWindows (sharky_i64 X, sharky_i64 Y, sharky_i64 Cx, sharky_i64 Cy, sharky_i64 S)
{
  sharky_i64 PaneH = (S * 2125) / 10000;  /* 0.2125 * S */
  sharky_i64 Off   = (S * 2475) / 10000;  /* 0.2475 * S */
  sharky_i64 Rad   = (S * 520) / 10000;
  sharky_i64 D = SharkyRoundedBoxDist256 (X, Y, Cx - Off, Cy - Off, PaneH, PaneH, Rad);
  D = SharkyMin64 (D, SharkyRoundedBoxDist256 (X, Y, Cx + Off, Cy - Off, PaneH, PaneH, Rad));
  D = SharkyMin64 (D, SharkyRoundedBoxDist256 (X, Y, Cx - Off, Cy + Off, PaneH, PaneH, Rad));
  D = SharkyMin64 (D, SharkyRoundedBoxDist256 (X, Y, Cx + Off, Cy + Off, PaneH, PaneH, Rad));
  return D;
}

static inline sharky_i64
SharkyIconDistMacOs (sharky_i64 X, sharky_i64 Y, sharky_i64 Cx, sharky_i64 Cy, sharky_i64 S)
{
  /* Apple silhouette: two top lobes + lower rounded body + bite + tilted leaf. */
  sharky_i64 LobeR   = (S * 300) / 1000;
  sharky_i64 LobeOff = (S * 205) / 1000;
  sharky_i64 LobeCy  = Cy - (S * 70) / 1000;
  sharky_i64 D = SharkyCircleDist256 (X, Y, Cx - LobeOff, LobeCy, LobeR);
  D = SharkyMin64 (D, SharkyCircleDist256 (X, Y, Cx + LobeOff, LobeCy, LobeR));
  D = SharkyMin64 (D, SharkyCircleDist256 (X, Y, Cx, Cy + (S * 125) / 1000, (S * 365) / 1000));

  /* Bite on the upper right */
  sharky_i64 Bite = SharkyCircleDist256 (X, Y, Cx + (S * 455) / 1000, Cy - (S * 20) / 1000, (S * 210) / 1000);
  D = SharkyMax64 (D, -Bite);

  /* Leaf: rotated ellipse centered above the right lobe */
  sharky_i64 Lcx = Cx + (S * 75) / 1000;
  sharky_i64 Lcy = Cy - (S * 455) / 1000;
  sharky_i64 Dx  = X - Lcx;
  sharky_i64 Dy  = Y - Lcy;
  /* rotate by -35 deg: cos=210/256, sin=147/256 */
  sharky_i64 U = (Dx * 210 + Dy * 147) / 256;
  sharky_i64 V = (-Dx * 147 + Dy * 210) / 256;
  sharky_i64 Rx = (S * 95) / 1000;
  sharky_i64 Ry = (S * 185) / 1000;
  if (Rx < 256) { Rx = 256; }
  if (Ry < 256) { Ry = 256; }
  sharky_i64 Qu = (U * 256) / Rx;
  sharky_i64 Qv = (V * 256) / Ry;
  sharky_u64 Sq = (sharky_u64)(Qu * Qu) + (sharky_u64)(Qv * Qv);
  sharky_i64 EllLen = (sharky_i64)SharkyISqrt64 (Sq);
  sharky_i64 LeafD = ((EllLen - 256) * Rx) >> 8;
  D = SharkyMin64 (D, LeafD);
  return D;
}

static inline sharky_i64
SharkyIconDistAndroid (sharky_i64 X, sharky_i64 Y, sharky_i64 Cx, sharky_i64 Cy, sharky_i64 S)
{
  /* Android robot head: flat-bottom dome + two antennae + two eye cutouts. */
  sharky_i64 Dome = SharkyRoundedBoxDist256 (
                      X, Y, Cx, Cy + (S * 60) / 1000,
                      (S * 400) / 1000, (S * 290) / 1000, (S * 290) / 1000);
  Dome = SharkyMax64 (Dome, Y - (Cy + (S * 300) / 1000));
  sharky_i64 D = Dome;

  sharky_i64 AntR = (S * 32) / 1000;
  sharky_i64 A1 = SharkyDistSeg256 (X, Y,
                    Cx - (S * 260) / 1000, Cy - (S * 200) / 1000,
                    Cx - (S * 400) / 1000, Cy - (S * 440) / 1000) - AntR;
  sharky_i64 A2 = SharkyDistSeg256 (X, Y,
                    Cx + (S * 260) / 1000, Cy - (S * 200) / 1000,
                    Cx + (S * 400) / 1000, Cy - (S * 440) / 1000) - AntR;
  D = SharkyMin64 (D, A1);
  D = SharkyMin64 (D, A2);

  sharky_i64 EyeR = (S * 55) / 1000;
  sharky_i64 EyeL = SharkyCircleDist256 (X, Y, Cx - (S * 170) / 1000, Cy - (S * 40) / 1000, EyeR);
  sharky_i64 EyeRr = SharkyCircleDist256 (X, Y, Cx + (S * 170) / 1000, Cy - (S * 40) / 1000, EyeR);
  D = SharkyMax64 (D, -EyeL);
  D = SharkyMax64 (D, -EyeRr);
  return D;
}

static inline sharky_i64
SharkyIconDistFastboot (sharky_i64 X, sharky_i64 Y, sharky_i64 Cx, sharky_i64 Cy, sharky_i64 S)
{
  sharky_i64 Thick = (S * 72) / 1000;
  sharky_i64 P1x = Cx + (S * 120) / 1000;
  sharky_i64 P1y = Cy - (S * 450) / 1000;
  sharky_i64 P2x = Cx - (S * 180) / 1000;
  sharky_i64 P2y = Cy + (S * 20) / 1000;
  sharky_i64 P3x = Cx + (S * 30) / 1000;
  sharky_i64 P3y = Cy + (S * 20) / 1000;
  sharky_i64 P4x = Cx - (S * 90) / 1000;
  sharky_i64 P4y = Cy + (S * 450) / 1000;
  sharky_i64 D = SharkyDistSeg256 (X, Y, P1x, P1y, P2x, P2y) - Thick;
  D = SharkyMin64 (D, SharkyDistSeg256 (X, Y, P2x, P2y, P3x, P3y) - Thick);
  D = SharkyMin64 (D, SharkyDistSeg256 (X, Y, P3x, P3y, P4x, P4y) - Thick);
  return D;
}

static inline sharky_i64
SharkyIconDistGeneric (sharky_i64 X, sharky_i64 Y, sharky_i64 Cx, sharky_i64 Cy, sharky_i64 S)
{
  sharky_i64 Ring = SharkyCircleDist256 (X, Y, Cx, Cy, (S * 330) / 1000);
  if (Ring < 0) { Ring = -Ring; }
  Ring -= (S * 55) / 1000;
  sharky_i64 Dot = SharkyCircleDist256 (X, Y, Cx, Cy, (S * 140) / 1000);
  return SharkyMin64 (Ring, Dot);
}

/* Draw a crisp anti-aliased analytical OS icon centered at (Cx, Cy) with bounding size Size (pixels). */
static inline void
SharkyDrawIcon (
  const SHARKY_FB  *Fb,
  SHARKY_MENU_ICON  Icon,
  sharky_i32        Cx,
  sharky_i32        Cy,
  sharky_i32        Size,
  sharky_u32        FgHex,
  sharky_u32        BgHex
  )
{
  if (Fb == NULL || Fb->Pixels == NULL || Size <= 0) {
    return;
  }
  (void)BgHex; /* holes are SDF-subtracted, so existing card background shows through */
  sharky_i32 Half = Size / 2 + 3;
  sharky_i32 X0 = Cx - Half;
  sharky_i32 Y0 = Cy - Half;
  sharky_i32 X1 = Cx + Half + 1;
  sharky_i32 Y1 = Cy + Half + 1;
  if (X0 < 0) { X0 = 0; }
  if (Y0 < 0) { Y0 = 0; }
  if (X1 > (sharky_i32)Fb->Width)  { X1 = (sharky_i32)Fb->Width; }
  if (Y1 > (sharky_i32)Fb->Height) { Y1 = (sharky_i32)Fb->Height; }
  if (X0 >= X1 || Y0 >= Y1) {
    return;
  }

  sharky_i64 Cx256 = (sharky_i64)Cx << 8;
  sharky_i64 Cy256 = (sharky_i64)Cy << 8;
  sharky_i64 S256  = (sharky_i64)Size << 8;

  for (sharky_i32 Py = Y0; Py < Y1; Py++) {
    sharky_i64 Y256 = ((sharky_i64)Py << 8) + 128;
    sharky_u32 *Row = Fb->Pixels + (sharky_usize)Py * (sharky_usize)Fb->Stride;
    for (sharky_i32 Px = X0; Px < X1; Px++) {
      sharky_i64 X256 = ((sharky_i64)Px << 8) + 128;
      sharky_i64 D;
      switch (Icon) {
        case SharkyIconWindows:  D = SharkyIconDistWindows (X256, Y256, Cx256, Cy256, S256); break;
        case SharkyIconMacOs:    D = SharkyIconDistMacOs (X256, Y256, Cx256, Cy256, S256); break;
        case SharkyIconHyperOs:  D = SharkyIconDistAndroid (X256, Y256, Cx256, Cy256, S256); break;
        case SharkyIconFastboot: D = SharkyIconDistFastboot (X256, Y256, Cx256, Cy256, S256); break;
        default:                 D = SharkyIconDistGeneric (X256, Y256, Cx256, Cy256, S256); break;
      }
      sharky_i32 Cov = SharkyClampCov255 (D);
      if (Cov > 0) {
        Row[Px] = SharkyBlendRgb (Fb->Format, Row[Px], FgHex, (sharky_u32)Cov);
      }
    }
  }
}

/* Fill an anti-aliased rounded rectangle in pixel coordinates. */
static inline void
SharkyFillRoundedRectAA (
  const SHARKY_FB *Fb,
  sharky_i32       X,
  sharky_i32       Y,
  sharky_i32       W,
  sharky_i32       H,
  sharky_i32       Rad,
  sharky_u32       Hex,
  sharky_u32       Alpha255
  )
{
  if (Fb == NULL || Fb->Pixels == NULL || W <= 0 || H <= 0) {
    return;
  }
  if (Rad < 0) { Rad = 0; }
  if (Rad > W / 2) { Rad = W / 2; }
  if (Rad > H / 2) { Rad = H / 2; }
  sharky_i32 X0 = X - 1;
  sharky_i32 Y0 = Y - 1;
  sharky_i32 X1 = X + W + 1;
  sharky_i32 Y1 = Y + H + 1;
  if (X0 < 0) { X0 = 0; }
  if (Y0 < 0) { Y0 = 0; }
  if (X1 > (sharky_i32)Fb->Width)  { X1 = (sharky_i32)Fb->Width; }
  if (Y1 > (sharky_i32)Fb->Height) { Y1 = (sharky_i32)Fb->Height; }
  if (X0 >= X1 || Y0 >= Y1) {
    return;
  }
  sharky_i64 Cx256 = (((sharky_i64)X * 2 + W) << 7);
  sharky_i64 Cy256 = (((sharky_i64)Y * 2 + H) << 7);
  sharky_i64 Hx256 = (sharky_i64)W << 7;
  sharky_i64 Hy256 = (sharky_i64)H << 7;
  sharky_i64 R256  = ((sharky_i64)Rad << 8) + 64;
  for (sharky_i32 Py = Y0; Py < Y1; Py++) {
    sharky_u32 *Row = Fb->Pixels + (sharky_usize)Py * (sharky_usize)Fb->Stride;
    for (sharky_i32 Px = X0; Px < X1; Px++) {
      sharky_i64 D = SharkyRoundedRectSdf256 (Px, Py, Cx256, Cy256, Hx256, Hy256, R256);
      sharky_i32 Cov = SharkyClampCov255 (D);
      if (Cov > 0) {
        sharky_u32 Eff = ((sharky_u32)Cov * Alpha255 + 127u) / 255u;
        if (Eff > 0u) {
          Row[Px] = SharkyBlendRgb (Fb->Format, Row[Px], Hex, Eff);
        }
      }
    }
  }
}

/* ---------- Layout ---------- */

static inline sharky_u32
SharkyMenuStrLen (const char *S)
{
  sharky_u32 n = 0u;
  if (S != NULL) {
    while (S[n] != '\0') { n++; }
  }
  return n;
}

static inline sharky_u32
SharkyMenuContains (const char *Haystack, const char *Needle)
{
  if (Haystack == NULL || Needle == NULL || Needle[0] == '\0') { return 0u; }
  for (sharky_u32 i = 0u; Haystack[i] != '\0'; i++) {
    sharky_u32 k = 0u;
    while (Needle[k] != '\0' && Haystack[i + k] != '\0') {
      char A = Haystack[i + k];
      char B = Needle[k];
      if (A >= 'A' && A <= 'Z') { A = (char)(A - 'A' + 'a'); }
      if (B >= 'A' && B <= 'Z') { B = (char)(B - 'A' + 'a'); }
      if (A != B) { break; }
      k++;
    }
    if (Needle[k] == '\0') { return 1u; }
  }
  return 0u;
}

static inline void
SharkyInitMenuSpec (SHARKY_MENU_SPEC *Spec, sharky_u32 ItemCount)
{
  if (Spec == NULL) {
    return;
  }
  sharky_u8 *Raw = (sharky_u8 *)Spec;
  for (sharky_usize i = 0u; i < sizeof (*Spec); i++) {
    Raw[i] = 0u;
  }
  SharkyCopyLabel (Spec->Brand, sizeof (Spec->Brand), "OnePlus Pad Pro  |  CAIHONG");
  SharkyCopyLabel (Spec->HwInfo, sizeof (Spec->HwInfo), "SM8650  |  OPD2404");
  SharkyCopyLabel (Spec->Footer, sizeof (Spec->Footer), "UP / DOWN: Select    ENTER: Boot    1-4: Quick Select");
  Spec->ItemCount = (ItemCount == 0u) ? 1u : ((ItemCount > SHARKY_MENU_MAX_ITEMS) ? SHARKY_MENU_MAX_ITEMS : ItemCount);
}

static inline SHARKY_MENU_ICON
SharkyGuessIconFromLabel (const char *Label)
{
  if (Label == NULL) {
    return SharkyIconGeneric;
  }
  if (SharkyMenuContains (Label, "windows")) { return SharkyIconWindows; }
  if (SharkyMenuContains (Label, "mac") || SharkyMenuContains (Label, "darwin") ||
      SharkyMenuContains (Label, "xnu")) { return SharkyIconMacOs; }
  if (SharkyMenuContains (Label, "coloros") || SharkyMenuContains (Label, "hyperos") ||
      SharkyMenuContains (Label, "android")) { return SharkyIconHyperOs; }
  if (SharkyMenuContains (Label, "fastboot")) { return SharkyIconFastboot; }
  return SharkyIconGeneric;
}

static inline void
SharkyComputeLayoutSpec (
  sharky_u32              Width,
  sharky_u32              Height,
  const SHARKY_MENU_SPEC *Spec,
  SHARKY_MENU_LAYOUT     *Out
  )
{
  if (Out == NULL) {
    return;
  }
  SHARKY_MENU_SPEC LocalSpec;
  const SHARKY_MENU_SPEC *S = Spec;
  if (S == NULL) {
    SharkyInitMenuSpec (&LocalSpec, 2u);
    SharkyCopyLabel (LocalSpec.Items[0].Label, sizeof (LocalSpec.Items[0].Label), "Windows 11");
    SharkyCopyLabel (LocalSpec.Items[0].Subtitle, sizeof (LocalSpec.Items[0].Subtitle), "ARM64 Desktop");
    LocalSpec.Items[0].Icon = SharkyIconWindows;
    LocalSpec.Items[0].Shortcut = '1';
    LocalSpec.Items[0].IsDefault = 1u;
    SharkyCopyLabel (LocalSpec.Items[1].Label, sizeof (LocalSpec.Items[1].Label), "ColorOS 16");
    SharkyCopyLabel (LocalSpec.Items[1].Subtitle, sizeof (LocalSpec.Items[1].Subtitle), "Android 16");
    LocalSpec.Items[1].Icon = SharkyIconHyperOs;
    LocalSpec.Items[1].Shortcut = '2';
    S = &LocalSpec;
  }

  sharky_u32 ItemCount = S->ItemCount;
  if (ItemCount == 0u) { ItemCount = 1u; }
  if (ItemCount > SHARKY_MENU_MAX_ITEMS) { ItemCount = SHARKY_MENU_MAX_ITEMS; }
  Out->ItemCount = ItemCount;

  /* Bounded copy of the spec strings into the layout so RenderCards() can redraw later. */
  SharkyCopyUtf8 (Out->Spec.Brand, sizeof (Out->Spec.Brand), S->Brand);
  SharkyCopyUtf8 (Out->Spec.HwInfo, sizeof (Out->Spec.HwInfo), S->HwInfo);
  SharkyCopyUtf8 (Out->Spec.Footer, sizeof (Out->Spec.Footer), S->Footer);
  Out->Spec.ItemCount = ItemCount;
  for (sharky_u32 i = 0u; i < SHARKY_MENU_MAX_ITEMS; i++) {
    if (i < ItemCount) {
      SharkyCopyUtf8 (Out->Spec.Items[i].Label, sizeof (Out->Spec.Items[i].Label), S->Items[i].Label);
      SharkyCopyUtf8 (Out->Spec.Items[i].Subtitle, sizeof (Out->Spec.Items[i].Subtitle), S->Items[i].Subtitle);
      Out->Spec.Items[i].Icon      = S->Items[i].Icon;
      Out->Spec.Items[i].Role      = S->Items[i].Role;
      Out->Spec.Items[i].Shortcut  = S->Items[i].Shortcut;
      Out->Spec.Items[i].IsDefault = S->Items[i].IsDefault;
      Out->Spec.Items[i].AccentHex = S->Items[i].AccentHex;
    } else {
      Out->Spec.Items[i].Label[0]    = '\0';
      Out->Spec.Items[i].Subtitle[0] = '\0';
      Out->Spec.Items[i].Icon        = SharkyIconGeneric;
      Out->Spec.Items[i].Role        = SharkyRolePrimary;
      Out->Spec.Items[i].Shortcut    = 0;
      Out->Spec.Items[i].IsDefault   = 0u;
      Out->Spec.Items[i].AccentHex   = 0u;
    }
    Out->CardRect[i].X = 0;
    Out->CardRect[i].Y = 0;
    Out->CardRect[i].W = 0;
    Out->CardRect[i].H = 0;
  }

  sharky_u32 MinDim = (Width < Height) ? Width : Height;
  sharky_u32 ScaleNum = MinDim;
  sharky_u32 ScaleDen = SHARKY_MENU_REF_HEIGHT;

  sharky_u32 RefCardW = 1500u;
  sharky_u32 RefMaxW  = ((sharky_u32)gSharkyGlyphTitle.Width > RefCardW)
                          ? (sharky_u32)gSharkyGlyphTitle.Width
                          : RefCardW;

  /* Guarantee title and cards always fit with generous horizontal margins. */
  if (Width > 0u && RefMaxW > 0u) {
    sharky_u64 MaxScaleNum = ((sharky_u64)Width * 86u * ScaleDen) / (100u * (sharky_u64)RefMaxW);
    if (MaxScaleNum < (sharky_u64)ScaleNum) {
      ScaleNum = (sharky_u32)MaxScaleNum;
    }
  }
  /* Guarantee vertical fit across 1..6 stacked cards on any aspect ratio. */
  sharky_u32 RefTitleGap = (ItemCount >= 6u) ? 44u : ((ItemCount == 5u) ? 56u : ((ItemCount == 4u) ? 84u : 92u));
  sharky_u32 RefCardH    = (ItemCount >= 6u) ? 112u : ((ItemCount == 5u) ? 132u : ((ItemCount == 4u) ? 188u
                                                                              : ((ItemCount == 3u) ? 192u : 200u)));
  sharky_u32 RefCardGap  = (ItemCount >= 6u) ? 16u : ((ItemCount == 5u) ? 20u : ((ItemCount == 4u) ? 30u : 32u));
  sharky_u32 RefTotalH   = (sharky_u32)gSharkyGlyphTitle.Height + RefTitleGap
                         + ItemCount * RefCardH + (ItemCount - 1u) * RefCardGap;
  if (Height > 0u && RefTotalH > 0u) {
    sharky_u64 MaxScaleV = ((sharky_u64)Height * 82u * ScaleDen) / (100u * (sharky_u64)RefTotalH);
    if (MaxScaleV < (sharky_u64)ScaleNum) {
      ScaleNum = (sharky_u32)MaxScaleV;
    }
  }
  if (ScaleNum < 256u) {
    ScaleNum = 256u;
  }

  Out->ScaleNum = ScaleNum;
  Out->ScaleDen = ScaleDen;

  sharky_i32 TitleW   = SharkyScaleI32 ((sharky_i32)gSharkyGlyphTitle.Width,  ScaleNum, ScaleDen);
  sharky_i32 TitleH   = SharkyScaleI32 ((sharky_i32)gSharkyGlyphTitle.Height, ScaleNum, ScaleDen);
  sharky_i32 TitleGap = SharkyScaleI32 ((sharky_i32)RefTitleGap, ScaleNum, ScaleDen);
  sharky_i32 CardW    = SharkyScaleI32 ((sharky_i32)RefCardW, ScaleNum, ScaleDen);
  sharky_i32 CardH    = SharkyScaleI32 ((sharky_i32)RefCardH, ScaleNum, ScaleDen);
  sharky_i32 CardGap  = SharkyScaleI32 ((sharky_i32)RefCardGap, ScaleNum, ScaleDen);

  if (TitleW < 1)  { TitleW = 1; }
  if (TitleH < 1)  { TitleH = 1; }
  if (CardW < 64)  { CardW = 64; }
  if (CardH < 24)  { CardH = 24; }
  if (CardGap < 4) { CardGap = 4; }

  sharky_i32 CardsH = (sharky_i32)ItemCount * CardH + (sharky_i32)(ItemCount - 1u) * CardGap;
  sharky_i32 TotalH = TitleH + TitleGap + CardsH;
  /* Subtle upward optical centering so visual weight sits calmly centered. */
  sharky_i32 OpticalNudge = SharkyScaleI32 (24, ScaleNum, ScaleDen);
  sharky_i32 TopY = ((sharky_i32)Height - TotalH) / 2 - OpticalNudge;
  if (TopY < 16) {
    TopY = ((sharky_i32)Height - TotalH) / 2;
    if (TopY < 0) { TopY = 0; }
  }

  Out->TitleRect.X = ((sharky_i32)Width - TitleW) / 2;
  Out->TitleRect.Y = TopY;
  Out->TitleRect.W = TitleW;
  Out->TitleRect.H = TitleH;

  sharky_i32 CardX  = ((sharky_i32)Width - CardW) / 2;
  sharky_i32 Card0Y = TopY + TitleH + TitleGap;

  for (sharky_u32 i = 0u; i < ItemCount; i++) {
    Out->CardRect[i].X = CardX;
    Out->CardRect[i].Y = Card0Y + (sharky_i32)i * (CardH + CardGap);
    Out->CardRect[i].W = CardW;
    Out->CardRect[i].H = CardH;
  }

  Out->CardsBounds.X = CardX - 4;
  Out->CardsBounds.Y = Card0Y - 4;
  Out->CardsBounds.W = CardW + 8;
  Out->CardsBounds.H = CardsH + 8;

  Out->CardRadius256  = SharkyScaleI32 (30 * 256, ScaleNum, ScaleDen);
  Out->BorderWidth256 = SharkyScaleI32 (2 * 256,  ScaleNum, ScaleDen);
  if (Out->BorderWidth256 < 320) {
    Out->BorderWidth256 = 320; /* Minimum 1.25px crisp border on low-res screens */
  }
  Out->PillInsetX = SharkyScaleI32 (24, ScaleNum, ScaleDen);
  Out->PillWidth  = SharkyScaleI32 (8,  ScaleNum, ScaleDen);
  Out->PillHeight = SharkyScaleI32 ((sharky_i32)(RefCardH * 42u / 100u), ScaleNum, ScaleDen);
  if (Out->PillWidth < 3)   { Out->PillWidth = 3; }
  if (Out->PillHeight < 12) { Out->PillHeight = 12; }

  Out->IconInsetX = SharkyScaleI32 (52, ScaleNum, ScaleDen);
  Out->IconSize   = SharkyScaleI32 ((sharky_i32)(RefCardH * 50u / 100u), ScaleNum, ScaleDen);
  if (Out->IconSize < 14) { Out->IconSize = 14; }
  if (Out->IconSize > CardH - 12) { Out->IconSize = (CardH > 24) ? (CardH - 12) : CardH; }
  Out->TextInsetX   = Out->IconInsetX + Out->IconSize + SharkyScaleI32 (34, ScaleNum, ScaleDen);
  Out->TextRightPad = SharkyScaleI32 (46, ScaleNum, ScaleDen);
  Out->HairlineHeight = SharkyScaleI32 (3, ScaleNum, ScaleDen);
  if (Out->HairlineHeight < 2) { Out->HairlineHeight = 2; }

  sharky_u32 SubNum = (ScaleNum * 54u) / 100u;
  if (SubNum < 128u) { SubNum = 128u; }
  Out->SubScaleNum = (sharky_i32)SubNum;
  Out->SubScaleDen = (sharky_i32)ScaleDen;

  Out->KeycapSize = SharkyScaleI32 ((sharky_i32)(RefCardH * 26u / 100u), ScaleNum, ScaleDen);
  if (Out->KeycapSize < 14) { Out->KeycapSize = 14; }
  Out->BadgeHeight = SharkyScaleI32 (36, ScaleNum, ScaleDen);
  if (Out->BadgeHeight < 12) { Out->BadgeHeight = 12; }

  sharky_u32 BarNum = (ScaleNum * 62u) / 100u;
  if (BarNum < 128u) { BarNum = 128u; }
  Out->BarScaleNum = (sharky_i32)BarNum;
  Out->BarScaleDen = (sharky_i32)ScaleDen;

  Out->BrandCenterY = Out->TitleRect.Y - SharkyScaleI32 (62, ScaleNum, ScaleDen);
  sharky_i32 MinBarY = SharkyScaleI32 (46, ScaleNum, ScaleDen);
  if (Out->BrandCenterY < MinBarY) { Out->BrandCenterY = MinBarY; }
  Out->FooterCenterY = Out->CardsBounds.Y + Out->CardsBounds.H + SharkyScaleI32 (56, ScaleNum, ScaleDen);
  sharky_i32 MaxFooterY = (sharky_i32)Height - SharkyScaleI32 (34, ScaleNum, ScaleDen);
  if (Out->FooterCenterY > MaxFooterY) { Out->FooterCenterY = MaxFooterY; }
}

static inline void
SharkyComputeLayoutDynamic (
  sharky_u32          Width,
  sharky_u32          Height,
  sharky_u32          ItemCount,
  const char *const  *Labels,
  SHARKY_MENU_LAYOUT *Out
  )
{
  if (Out == NULL) {
    return;
  }
  SHARKY_MENU_SPEC Spec;
  SharkyInitMenuSpec (&Spec, ItemCount);
  for (sharky_u32 i = 0u; i < Spec.ItemCount; i++) {
    if (Labels != NULL && Labels[i] != NULL && Labels[i][0] != '\0') {
      SharkyCopyLabel (Spec.Items[i].Label, sizeof (Spec.Items[i].Label), Labels[i]);
    }
    Spec.Items[i].Icon = SharkyGuessIconFromLabel (Spec.Items[i].Label);
    Spec.Items[i].Shortcut = (char)('1' + (i < 9u ? i : 0u));
  }
  SharkyComputeLayoutSpec (Width, Height, &Spec, Out);
}

static inline void
SharkyComputeLayout (sharky_u32 Width, sharky_u32 Height, SHARKY_MENU_LAYOUT *Out)
{
  static const char *const DefaultLabels[2] = { "Windows 11", "ColorOS" };
  SharkyComputeLayoutDynamic (Width, Height, 2u, DefaultLabels, Out);
}

/* ---------- Primitive fills ---------- */

/* Fill a clipped rectangle with a solid color. */
static inline void
SharkyFillRectSolid (const SHARKY_FB *Fb, sharky_i32 X, sharky_i32 Y, sharky_i32 W, sharky_i32 H, sharky_u32 RgbHex)
{
  if (Fb == NULL || Fb->Pixels == NULL || W <= 0 || H <= 0) {
    return;
  }
  sharky_i32 X0 = (X < 0) ? 0 : X;
  sharky_i32 Y0 = (Y < 0) ? 0 : Y;
  sharky_i32 X1 = X + W;
  sharky_i32 Y1 = Y + H;
  if (X1 > (sharky_i32)Fb->Width)  { X1 = (sharky_i32)Fb->Width; }
  if (Y1 > (sharky_i32)Fb->Height) { Y1 = (sharky_i32)Fb->Height; }
  if (X0 >= X1 || Y0 >= Y1) {
    return;
  }
  sharky_u32 Px = SharkyPackHex (Fb->Format, RgbHex);
  for (sharky_i32 Py = Y0; Py < Y1; Py++) {
    sharky_u32 *Row = Fb->Pixels + (sharky_usize)Py * (sharky_usize)Fb->Stride;
    for (sharky_i32 P = X0; P < X1; P++) {
      Row[P] = Px;
    }
  }
}

/* ---------- Font rasterizer ---------- */

/* Decode a single scanline of a PackBits RLE stream into OutRow[0..Width-1]. */
static inline void
SharkyDecodeRleStream (
  const sharky_u8 *Data,
  sharky_u32       DataSize,
  sharky_u32       RowOffset,
  sharky_u32       Width,
  sharky_u8       *OutRow
  )
{
  for (sharky_u32 i = 0u; i < Width; i++) {
    OutRow[i] = 0u;
  }
  sharky_u32 Pos = RowOffset;
  sharky_u32 X = 0u;
  while (X < Width && Pos < DataSize) {
    sharky_u8 Ctrl = Data[Pos++];
    if ((Ctrl & 0x80u) != 0u) {
      sharky_u32 Cnt = (sharky_u32)(Ctrl & 0x7Fu) + 1u;
      if (Pos >= DataSize) {
        break;
      }
      sharky_u8 Val = Data[Pos++];
      if (X + Cnt > Width) {
        Cnt = Width - X;
      }
      for (sharky_u32 k = 0u; k < Cnt; k++) {
        OutRow[X++] = Val;
      }
    } else {
      sharky_u32 Cnt = (sharky_u32)Ctrl + 1u;
      if (Pos + Cnt > DataSize) {
        Cnt = DataSize - Pos;
      }
      if (X + Cnt > Width) {
        Cnt = Width - X;
      }
      for (sharky_u32 k = 0u; k < Cnt; k++) {
        OutRow[X++] = Data[Pos++];
      }
    }
  }
}

static inline void
SharkyDecodeRleRow (const SHARKY_GLYPH_RUN *Glyph, sharky_u32 RowIdx, sharky_u8 *OutRow)
{
  if (RowIdx >= Glyph->Height) {
    for (sharky_u32 i = 0u; i < Glyph->Width; i++) { OutRow[i] = 0u; }
    return;
  }
  SharkyDecodeRleStream (Glyph->Data, Glyph->DataSize, Glyph->RowOffsets[RowIdx], Glyph->Width, OutRow);
}

/* Composite an anti-aliased glyph run onto the framebuffer (used for pre-kerned title). */
static inline void
SharkyDrawGlyphRun (
  const SHARKY_FB        *Fb,
  const SHARKY_GLYPH_RUN *Glyph,
  sharky_i32              DstX,
  sharky_i32              DstY,
  sharky_u32              ScaleNum,
  sharky_u32              ScaleDen,
  sharky_u32              FgHex
  )
{
  if (Fb == NULL || Fb->Pixels == NULL || Glyph == NULL || Glyph->Width == 0u || Glyph->Height == 0u) {
    return;
  }
  if (Glyph->Width > SHARKY_FONT_MAX_RUN_WIDTH) {
    return;
  }

  /* Fast 1:1 native path (exact zero-blur rasterized Inter Display at 2032 height) */
  if (ScaleNum == ScaleDen) {
    sharky_u8 RowBuf[SHARKY_FONT_MAX_RUN_WIDTH];
    sharky_i32 Sw = (sharky_i32)Glyph->Width;
    sharky_i32 Sh = (sharky_i32)Glyph->Height;
    sharky_i32 Y0 = (DstY < 0) ? -DstY : 0;
    sharky_i32 Y1 = Sh;
    if (DstY + Y1 > (sharky_i32)Fb->Height) { Y1 = (sharky_i32)Fb->Height - DstY; }
    sharky_i32 X0 = (DstX < 0) ? -DstX : 0;
    sharky_i32 X1 = Sw;
    if (DstX + X1 > (sharky_i32)Fb->Width) { X1 = (sharky_i32)Fb->Width - DstX; }
    if (X0 >= X1 || Y0 >= Y1) {
      return;
    }

    for (sharky_i32 Sy = Y0; Sy < Y1; Sy++) {
      SharkyDecodeRleRow (Glyph, (sharky_u32)Sy, RowBuf);
      sharky_u32 *DstRow = Fb->Pixels + (sharky_usize)(DstY + Sy) * (sharky_usize)Fb->Stride + DstX;
      for (sharky_i32 Sx = X0; Sx < X1; Sx++) {
        sharky_u8 A = RowBuf[Sx];
        if (A != 0u) {
          DstRow[Sx] = SharkyBlendRgb (Fb->Format, DstRow[Sx], FgHex, (sharky_u32)A);
        }
      }
    }
    return;
  }

  /* Scaled bilinear path for arbitrary resolutions (e.g. 3000x2120, 1920x1080) */
  sharky_i32 DstW = SharkyScaleI32 ((sharky_i32)Glyph->Width,  ScaleNum, ScaleDen);
  sharky_i32 DstH = SharkyScaleI32 ((sharky_i32)Glyph->Height, ScaleNum, ScaleDen);
  if (DstW <= 0 || DstH <= 0) {
    return;
  }
  sharky_u8 Row0[SHARKY_FONT_MAX_RUN_WIDTH];
  sharky_u8 Row1[SHARKY_FONT_MAX_RUN_WIDTH];
  sharky_u32 Cached0 = 0xFFFFFFFFu;
  sharky_u32 Cached1 = 0xFFFFFFFFu;

  sharky_i32 Dy0 = (DstY < 0) ? -DstY : 0;
  sharky_i32 Dy1 = DstH;
  if (DstY + Dy1 > (sharky_i32)Fb->Height) { Dy1 = (sharky_i32)Fb->Height - DstY; }
  sharky_i32 Dx0 = (DstX < 0) ? -DstX : 0;
  sharky_i32 Dx1 = DstW;
  if (DstX + Dx1 > (sharky_i32)Fb->Width) { Dx1 = (sharky_i32)Fb->Width - DstX; }
  if (Dx0 >= Dx1 || Dy0 >= Dy1) {
    return;
  }

  sharky_u32 SrcW = Glyph->Width;
  sharky_u32 SrcH = Glyph->Height;
  for (sharky_i32 Dy = Dy0; Dy < Dy1; Dy++) {
    sharky_i64 Sy256 = ((((sharky_i64)Dy * 2 + 1) * (sharky_i64)SrcH * 128) / (sharky_i64)DstH) - 128;
    if (Sy256 < 0) { Sy256 = 0; }
    sharky_u32 Sy0 = (sharky_u32)(Sy256 >> 8);
    if (Sy0 >= SrcH) { Sy0 = SrcH - 1u; }
    sharky_u32 Sy1 = (Sy0 + 1u < SrcH) ? (Sy0 + 1u) : (SrcH - 1u);
    sharky_u32 Fy = (sharky_u32)(Sy256 & 0xFF);

    if (Cached0 != Sy0) {
      SharkyDecodeRleRow (Glyph, Sy0, Row0);
      Cached0 = Sy0;
    }
    if (Cached1 != Sy1) {
      if (Sy1 == Sy0) {
        for (sharky_u32 i = 0u; i < SrcW; i++) { Row1[i] = Row0[i]; }
      } else {
        SharkyDecodeRleRow (Glyph, Sy1, Row1);
      }
      Cached1 = Sy1;
    }

    sharky_u32 *DstRow = Fb->Pixels + (sharky_usize)(DstY + Dy) * (sharky_usize)Fb->Stride + DstX;
    for (sharky_i32 Dx = Dx0; Dx < Dx1; Dx++) {
      sharky_i64 Sx256 = ((((sharky_i64)Dx * 2 + 1) * (sharky_i64)SrcW * 128) / (sharky_i64)DstW) - 128;
      if (Sx256 < 0) { Sx256 = 0; }
      sharky_u32 Sx0 = (sharky_u32)(Sx256 >> 8);
      if (Sx0 >= SrcW) { Sx0 = SrcW - 1u; }
      sharky_u32 Sx1 = (Sx0 + 1u < SrcW) ? (Sx0 + 1u) : (SrcW - 1u);
      sharky_u32 Fx = (sharky_u32)(Sx256 & 0xFF);

      sharky_u32 A00 = Row0[Sx0];
      sharky_u32 A10 = Row0[Sx1];
      sharky_u32 A01 = Row1[Sx0];
      sharky_u32 A11 = Row1[Sx1];
      sharky_u32 Top = A00 * (256u - Fx) + A10 * Fx;
      sharky_u32 Bot = A01 * (256u - Fx) + A11 * Fx;
      sharky_u32 A   = (Top * (256u - Fy) + Bot * Fy + 32768u) >> 16;
      if (A != 0u) {
        if (A > 255u) { A = 255u; }
        DstRow[Dx] = SharkyBlendRgb (Fb->Format, DstRow[Dx], FgHex, A);
      }
    }
  }
}

/* Binary search Inter kerning pair table (Q8.8 pixels). */
static inline sharky_i32
SharkyLookupKern256 (sharky_u8 Left, sharky_u8 Right)
{
  if (SHARKY_FONT_KERN_COUNT == 0u) {
    return 0;
  }
  sharky_u16 Key = (sharky_u16)(((sharky_u16)Left << 8) | (sharky_u16)Right);
  sharky_u32 Lo = 0u;
  sharky_u32 Hi = SHARKY_FONT_KERN_COUNT;
  while (Lo < Hi) {
    sharky_u32 Mid = Lo + ((Hi - Lo) >> 1);
    sharky_u16 Val = gSharkyItemKerns[Mid].Pair;
    if (Val == Key) {
      return (sharky_i32)gSharkyItemKerns[Mid].Kern256;
    }
    if (Val < Key) {
      Lo = Mid + 1u;
    } else {
      Hi = Mid;
    }
  }
  return 0;
}

static inline const SHARKY_ASCII_GLYPH *
SharkyAsciiGlyph (sharky_u8 Ch)
{
  if (Ch < SHARKY_FONT_ASCII_FIRST || Ch > SHARKY_FONT_ASCII_LAST) {
    Ch = (sharky_u8)'?';
  }
  return &gSharkyItemGlyphs[Ch - SHARKY_FONT_ASCII_FIRST];
}

/* Composite one Inter ASCII glyph at (DstX, DstY) using exact 1:1 native or bilinear scaling. */
static inline void
SharkyDrawAsciiGlyph (
  const SHARKY_FB          *Fb,
  const SHARKY_ASCII_GLYPH *G,
  sharky_i32                DstX,
  sharky_i32                DstY,
  sharky_u32                ScaleNum,
  sharky_u32                ScaleDen,
  sharky_u32                FgHex
  )
{
  if (G == NULL || G->Width == 0u || G->Height == 0u || G->Width > SHARKY_FONT_MAX_GLYPH_W) {
    return;
  }
  const sharky_u8  *Data    = gSharkyItemRleData + G->DataOffset;
  const sharky_u32 *RowOffs = gSharkyItemRowOffsets + G->RowOffIdx;

  if (ScaleNum == ScaleDen) {
    sharky_u8 RowBuf[SHARKY_FONT_MAX_GLYPH_W];
    sharky_i32 Sw = (sharky_i32)G->Width;
    sharky_i32 Sh = (sharky_i32)G->Height;
    sharky_i32 Y0 = (DstY < 0) ? -DstY : 0;
    sharky_i32 Y1 = Sh;
    if (DstY + Y1 > (sharky_i32)Fb->Height) { Y1 = (sharky_i32)Fb->Height - DstY; }
    sharky_i32 X0 = (DstX < 0) ? -DstX : 0;
    sharky_i32 X1 = Sw;
    if (DstX + X1 > (sharky_i32)Fb->Width) { X1 = (sharky_i32)Fb->Width - DstX; }
    if (X0 >= X1 || Y0 >= Y1) {
      return;
    }
    for (sharky_i32 Sy = Y0; Sy < Y1; Sy++) {
      SharkyDecodeRleStream (Data, G->DataSize, RowOffs[Sy], G->Width, RowBuf);
      sharky_u32 *DstRow = Fb->Pixels + (sharky_usize)(DstY + Sy) * (sharky_usize)Fb->Stride + DstX;
      for (sharky_i32 Sx = X0; Sx < X1; Sx++) {
        sharky_u8 A = RowBuf[Sx];
        if (A != 0u) {
          DstRow[Sx] = SharkyBlendRgb (Fb->Format, DstRow[Sx], FgHex, (sharky_u32)A);
        }
      }
    }
    return;
  }

  sharky_i32 DstW = SharkyScaleI32 ((sharky_i32)G->Width,  ScaleNum, ScaleDen);
  sharky_i32 DstH = SharkyScaleI32 ((sharky_i32)G->Height, ScaleNum, ScaleDen);
  if (DstW <= 0 || DstH <= 0) {
    return;
  }
  sharky_u8 Row0[SHARKY_FONT_MAX_GLYPH_W];
  sharky_u8 Row1[SHARKY_FONT_MAX_GLYPH_W];
  sharky_u32 Cached0 = 0xFFFFFFFFu;
  sharky_u32 Cached1 = 0xFFFFFFFFu;

  sharky_i32 Dy0 = (DstY < 0) ? -DstY : 0;
  sharky_i32 Dy1 = DstH;
  if (DstY + Dy1 > (sharky_i32)Fb->Height) { Dy1 = (sharky_i32)Fb->Height - DstY; }
  sharky_i32 Dx0 = (DstX < 0) ? -DstX : 0;
  sharky_i32 Dx1 = DstW;
  if (DstX + Dx1 > (sharky_i32)Fb->Width) { Dx1 = (sharky_i32)Fb->Width - DstX; }
  if (Dx0 >= Dx1 || Dy0 >= Dy1) {
    return;
  }

  sharky_u32 SrcW = G->Width;
  sharky_u32 SrcH = G->Height;
  for (sharky_i32 Dy = Dy0; Dy < Dy1; Dy++) {
    sharky_i64 Sy256 = ((((sharky_i64)Dy * 2 + 1) * (sharky_i64)SrcH * 128) / (sharky_i64)DstH) - 128;
    if (Sy256 < 0) { Sy256 = 0; }
    sharky_u32 Sy0 = (sharky_u32)(Sy256 >> 8);
    if (Sy0 >= SrcH) { Sy0 = SrcH - 1u; }
    sharky_u32 Sy1 = (Sy0 + 1u < SrcH) ? (Sy0 + 1u) : (SrcH - 1u);
    sharky_u32 Fy = (sharky_u32)(Sy256 & 0xFF);

    if (Cached0 != Sy0) {
      SharkyDecodeRleStream (Data, G->DataSize, RowOffs[Sy0], SrcW, Row0);
      Cached0 = Sy0;
    }
    if (Cached1 != Sy1) {
      if (Sy1 == Sy0) {
        for (sharky_u32 i = 0u; i < SrcW; i++) { Row1[i] = Row0[i]; }
      } else {
        SharkyDecodeRleStream (Data, G->DataSize, RowOffs[Sy1], SrcW, Row1);
      }
      Cached1 = Sy1;
    }

    sharky_u32 *DstRow = Fb->Pixels + (sharky_usize)(DstY + Dy) * (sharky_usize)Fb->Stride + DstX;
    for (sharky_i32 Dx = Dx0; Dx < Dx1; Dx++) {
      sharky_i64 Sx256 = ((((sharky_i64)Dx * 2 + 1) * (sharky_i64)SrcW * 128) / (sharky_i64)DstW) - 128;
      if (Sx256 < 0) { Sx256 = 0; }
      sharky_u32 Sx0 = (sharky_u32)(Sx256 >> 8);
      if (Sx0 >= SrcW) { Sx0 = SrcW - 1u; }
      sharky_u32 Sx1 = (Sx0 + 1u < SrcW) ? (Sx0 + 1u) : (SrcW - 1u);
      sharky_u32 Fx = (sharky_u32)(Sx256 & 0xFF);

      sharky_u32 A00 = Row0[Sx0];
      sharky_u32 A10 = Row0[Sx1];
      sharky_u32 A01 = Row1[Sx0];
      sharky_u32 A11 = Row1[Sx1];
      sharky_u32 Top = A00 * (256u - Fx) + A10 * Fx;
      sharky_u32 Bot = A01 * (256u - Fx) + A11 * Fx;
      sharky_u32 A   = (Top * (256u - Fy) + Bot * Fy + 32768u) >> 16;
      if (A != 0u) {
        if (A > 255u) { A = 255u; }
        DstRow[Dx] = SharkyBlendRgb (Fb->Format, DstRow[Dx], FgHex, A);
      }
    }
  }
}

/* Measure unscaled Inter ASCII string advance width in Q8.8 fixed-point pixels. */
static inline sharky_i32
SharkyMeasureAscii256 (const char *Text, sharky_u32 Len)
{
  sharky_i32 Total256 = 0;
  sharky_u8 Prev = 0u;
  for (sharky_u32 i = 0u; i < Len && Text[i] != '\0'; i++) {
    sharky_u8 Ch = (sharky_u8)Text[i];
    if (Ch < SHARKY_FONT_ASCII_FIRST || Ch > SHARKY_FONT_ASCII_LAST) {
      Ch = (sharky_u8)'?';
    }
    if (Prev != 0u) {
      Total256 += SharkyLookupKern256 (Prev, Ch);
    }
    Total256 += (sharky_i32)SharkyAsciiGlyph (Ch)->Advance256;
    Prev = Ch;
  }
  return Total256;
}

/* Pixel width of Text at the given scale. */
static inline sharky_i32
SharkyMeasureAsciiPx (const char *Text, sharky_u32 Len, sharky_u32 ScaleNum, sharky_u32 ScaleDen)
{
  sharky_i32 W256 = SharkyScaleI32 (SharkyMeasureAscii256 (Text, Len), ScaleNum, ScaleDen);
  if (W256 <= 0) {
    return 0;
  }
  return (W256 + 128) >> 8;
}

/* Draw any dynamic ASCII string in Inter Medium, optically centered on CenterY,
 * with native FreeType kerning and automatic "..." ellipsis truncation if > MaxW. */
static inline void
SharkyDrawAsciiString (
  const SHARKY_FB *Fb,
  const char      *Text,
  sharky_i32       DstX,
  sharky_i32       CenterY,
  sharky_i32       MaxW,
  sharky_u32       ScaleNum,
  sharky_u32       ScaleDen,
  sharky_u32       FgHex
  )
{
  if (Fb == NULL || Fb->Pixels == NULL || Text == NULL || Text[0] == '\0' || MaxW <= 0) {
    return;
  }

  /* Copy into bounded scratch buffer and apply "..." truncation if exceeding MaxW */
  char RenderBuf[SHARKY_MENU_TEXT_MAX + 4u];
  sharky_u32 Len = 0u;
  while (Text[Len] != '\0' && Len < SHARKY_MENU_TEXT_MAX - 1u) {
    RenderBuf[Len] = Text[Len];
    Len++;
  }
  RenderBuf[Len] = '\0';

  sharky_i32 MaxSrc256 = (ScaleNum > 0u)
                           ? (sharky_i32)(((sharky_i64)MaxW * (sharky_i64)ScaleDen * 256) / (sharky_i64)ScaleNum)
                           : (MaxW * 256);
  if (SharkyMeasureAscii256 (RenderBuf, Len) > MaxSrc256) {
    sharky_i32 Ellipsis256 = SharkyMeasureAscii256 ("...", 3u);
    sharky_u32 FitLen = Len;
    while (FitLen > 0u && SharkyMeasureAscii256 (RenderBuf, FitLen) + Ellipsis256 > MaxSrc256) {
      FitLen--;
    }
    /* Trim trailing space before ellipsis for clean visual rhythm */
    while (FitLen > 0u && RenderBuf[FitLen - 1u] == ' ') {
      FitLen--;
    }
    RenderBuf[FitLen + 0u] = '.';
    RenderBuf[FitLen + 1u] = '.';
    RenderBuf[FitLen + 2u] = '.';
    RenderBuf[FitLen + 3u] = '\0';
    Len = FitLen + 3u;
  }

  sharky_i32 Pen256 = 0;
  sharky_u8 Prev = 0u;
  for (sharky_u32 i = 0u; i < Len; i++) {
    sharky_u8 Ch = (sharky_u8)RenderBuf[i];
    if (Ch < SHARKY_FONT_ASCII_FIRST || Ch > SHARKY_FONT_ASCII_LAST) {
      Ch = (sharky_u8)'?';
    }
    if (Prev != 0u) {
      Pen256 += SharkyLookupKern256 (Prev, Ch);
    }
    const SHARKY_ASCII_GLYPH *G = SharkyAsciiGlyph (Ch);
    if (G->Width > 0u && G->Height > 0u) {
      sharky_i32 SrcX256 = Pen256 + ((sharky_i32)G->BearingX << 8);
      sharky_i32 Gx = DstX + ((SharkyScaleI32 (SrcX256, ScaleNum, ScaleDen) + 128) >> 8);
      sharky_i32 Gy = CenterY + SharkyScaleI32 ((sharky_i32)G->BearingY, ScaleNum, ScaleDen);
      SharkyDrawAsciiGlyph (Fb, G, Gx, Gy, ScaleNum, ScaleDen, FgHex);
    }
    Pen256 += (sharky_i32)G->Advance256;
    Prev = Ch;
  }
}

/* Draw a string horizontally centered on CenterX. */
static inline void
SharkyDrawAsciiCentered (
  const SHARKY_FB *Fb,
  const char      *Text,
  sharky_u32       Len,
  sharky_i32       CenterX,
  sharky_i32       CenterY,
  sharky_i32       MaxW,
  sharky_u32       ScaleNum,
  sharky_u32       ScaleDen,
  sharky_u32       FgHex
  )
{
  if (Fb == NULL || Text == NULL || Text[0] == '\0' || Len == 0u || MaxW <= 0) {
    return;
  }
  sharky_i32 W = SharkyMeasureAsciiPx (Text, Len, ScaleNum, ScaleDen);
  if (W > MaxW) {
    W = MaxW;
  }
  SharkyDrawAsciiString (Fb, Text, CenterX - W / 2, CenterY, MaxW, ScaleNum, ScaleDen, FgHex);
}

/* ---------- Card SDF pixel + drawing ---------- */

/* Compute the exact base (background/border/pill/hairline) pixel of one card at (Px, Py).
 * Shared by SharkyDrawCard() and SharkyMenuUpdateHairline() for byte-exact parity. */
static inline sharky_u32
SharkyCardPixel (
  const SHARKY_FB          *Fb,
  const SHARKY_MENU_LAYOUT *L,
  sharky_u32                Index,
  sharky_u32                IsSelected,
  sharky_u32                ProgressPermille,
  sharky_i32                Px,
  sharky_i32                Py
  )
{
  const SHARKY_RECT *R = &L->CardRect[Index];
  sharky_u32 BgHex = IsSelected ? SHARKY_COL_CARD_SEL_BG : SHARKY_COL_CARD_UNS_BG;
  sharky_u32 BdHex = IsSelected ? SHARKY_COL_CARD_SEL_BD : SHARKY_COL_CARD_UNS_BD;
  sharky_u32 CanvasPx = SharkyPackHex (Fb->Format, SHARKY_COL_CANVAS);

  sharky_i64 Cx256 = ((sharky_i64)R->X * 2 + (sharky_i64)R->W) << 7;
  sharky_i64 Cy256 = ((sharky_i64)R->Y * 2 + (sharky_i64)R->H) << 7;
  sharky_i64 Hx256 = (sharky_i64)R->W << 7;
  sharky_i64 Hy256 = (sharky_i64)R->H << 7;
  sharky_i64 Rad256 = L->CardRadius256;
  sharky_i64 Bw256  = L->BorderWidth256;

  sharky_i64 PillCx256  = (((sharky_i64)(R->X + L->PillInsetX) * 2) + (sharky_i64)L->PillWidth) << 7;
  sharky_i64 PillCy256  = Cy256;
  sharky_i64 PillHx256  = (sharky_i64)L->PillWidth << 7;
  sharky_i64 PillHy256  = (sharky_i64)L->PillHeight << 7;
  sharky_i64 PillRad256 = PillHx256;

  if (ProgressPermille > 1000u) { ProgressPermille = 1000u; }
  sharky_i32 HairInsetX = L->PillInsetX;
  sharky_i32 HairMaxW   = R->W - 2 * HairInsetX;
  if (HairMaxW < 0) { HairMaxW = 0; }
  sharky_i32 HairW = (sharky_i32)(((sharky_i64)HairMaxW * (sharky_i64)ProgressPermille + 500) / 1000);
  sharky_u32 ShowHair = (IsSelected && ProgressPermille > 0u && HairW >= L->HairlineHeight) ? 1u : 0u;
  sharky_i32 HairGapBot = SharkyScaleI32 (8, L->ScaleNum, L->ScaleDen);
  if (HairGapBot < 4) { HairGapBot = 4; }
  sharky_i32 HairY1 = R->Y + R->H - HairGapBot;
  sharky_i32 HairY0 = HairY1 - L->HairlineHeight;
  sharky_i32 HairX0 = R->X + HairInsetX;
  sharky_i32 HairX1 = HairX0 + HairW;
  sharky_i64 HairCx256  = ((sharky_i64)HairX0 * 2 + (sharky_i64)HairW) << 7;
  sharky_i64 HairCy256  = ((sharky_i64)HairY0 * 2 + (sharky_i64)L->HairlineHeight) << 7;
  sharky_i64 HairHx256  = (sharky_i64)HairW << 7;
  sharky_i64 HairHy256  = (sharky_i64)L->HairlineHeight << 7;
  sharky_i64 HairRad256 = HairHy256;

  sharky_i64 D = SharkyRoundedRectSdf256 (Px, Py, Cx256, Cy256, Hx256, Hy256, Rad256);
  sharky_i32 OuterCov = SharkyClampCov255 (D);
  if (OuterCov == 0) {
    return CanvasPx;
  }
  sharky_u32 Col = SharkyBlendRgb (Fb->Format, CanvasPx, BdHex, (sharky_u32)OuterCov);
  sharky_i32 InnerCov = SharkyClampCov255 (D + Bw256);
  if (InnerCov > 0) {
    Col = SharkyBlendRgb (Fb->Format, Col, BgHex, (sharky_u32)InnerCov);

    if (ShowHair && Py >= (HairY0 - 2) && Py < (HairY1 + 2) && Px >= (HairX0 - 2) && Px < (HairX1 + 2)) {
      sharky_i64 Hd = SharkyRoundedRectSdf256 (Px, Py, HairCx256, HairCy256, HairHx256, HairHy256, HairRad256);
      sharky_i32 HairCov = SharkyClampCov255 (Hd);
      if (HairCov > 0) {
        sharky_u32 EffCov = ((sharky_u32)HairCov * (sharky_u32)InnerCov + 127u) / 255u;
        Col = SharkyBlendRgb (Fb->Format, Col, SHARKY_COL_ACCENT, EffCov);
      }
    }

    if (IsSelected) {
      sharky_i64 Pd = SharkyRoundedRectSdf256 (Px, Py, PillCx256, PillCy256, PillHx256, PillHy256, PillRad256);
      sharky_i32 PillCov = SharkyClampCov255 (Pd);
      if (PillCov > 0) {
        sharky_u32 EffCov = ((sharky_u32)PillCov * (sharky_u32)InnerCov + 127u) / 255u;
        Col = SharkyBlendRgb (Fb->Format, Col, SHARKY_COL_ACCENT, EffCov);
      }
    }
  }
  return Col;
}

/* Draw one rich card: SDF card base + OS icon + two-line label/subtitle + shortcut keycap + DEFAULT badge. */
static inline void
SharkyDrawCard (
  const SHARKY_FB          *Fb,
  const SHARKY_MENU_LAYOUT *L,
  sharky_u32                Index,
  sharky_u32                IsSelected,
  sharky_u32                ProgressPermille
  )
{
  const SHARKY_RECT *R = &L->CardRect[Index];
  const SHARKY_MENU_ENTRY_DESC *Item = &L->Spec.Items[Index];
  sharky_u32 BgHex   = IsSelected ? SHARKY_COL_CARD_SEL_BG  : SHARKY_COL_CARD_UNS_BG;
  sharky_u32 TxHex   = IsSelected ? SHARKY_COL_CARD_SEL_TX  : SHARKY_COL_CARD_UNS_TX;
  sharky_u32 SubHex  = IsSelected ? SHARKY_COL_CARD_SEL_SUB : SHARKY_COL_CARD_UNS_SUB;
  sharky_u32 AccHex  = SharkyIconAccentHex (Item->Icon, Item->AccentHex);
  sharky_u32 CanvasPx = SharkyPackHex (Fb->Format, SHARKY_COL_CANVAS);
  sharky_u32 BgPx     = SharkyPackHex (Fb->Format, BgHex);

  if (ProgressPermille > 1000u) { ProgressPermille = 1000u; }
  sharky_i32 HairInsetX = L->PillInsetX;
  sharky_i32 HairMaxW   = R->W - 2 * HairInsetX;
  if (HairMaxW < 0) { HairMaxW = 0; }
  sharky_i32 HairW = (sharky_i32)(((sharky_i64)HairMaxW * (sharky_i64)ProgressPermille + 500) / 1000);
  sharky_u32 ShowHair = (IsSelected && ProgressPermille > 0u && HairW >= L->HairlineHeight) ? 1u : 0u;
  sharky_i32 HairGapBot = SharkyScaleI32 (8, L->ScaleNum, L->ScaleDen);
  if (HairGapBot < 4) { HairGapBot = 4; }
  sharky_i32 HairY0 = R->Y + R->H - HairGapBot - L->HairlineHeight;

  sharky_i32 RadPxCeil = (sharky_i32)((L->CardRadius256 + L->BorderWidth256 + 511) >> 8);
  sharky_i32 FastY0 = R->Y + RadPxCeil;
  sharky_i32 FastY1 = R->Y + R->H - RadPxCeil;
  sharky_i32 FastX0 = R->X + RadPxCeil;
  sharky_i32 FastX1 = R->X + R->W - RadPxCeil;
  if (IsSelected && FastX0 < R->X + L->PillInsetX + L->PillWidth + 2) {
    FastX0 = R->X + L->PillInsetX + L->PillWidth + 2;
  }

  sharky_i32 Y0 = R->Y - 2;
  sharky_i32 Y1 = R->Y + R->H + 2;
  sharky_i32 X0 = R->X - 2;
  sharky_i32 X1 = R->X + R->W + 2;
  if (X0 < 0) { X0 = 0; }
  if (Y0 < 0) { Y0 = 0; }
  if (X1 > (sharky_i32)Fb->Width)  { X1 = (sharky_i32)Fb->Width; }
  if (Y1 > (sharky_i32)Fb->Height) { Y1 = (sharky_i32)Fb->Height; }

  for (sharky_i32 Py = Y0; Py < Y1; Py++) {
    sharky_u32 *Row = Fb->Pixels + (sharky_usize)Py * (sharky_usize)Fb->Stride;
    sharky_u32 InFastY = (Py >= FastY0 && Py < FastY1 && (!ShowHair || Py < (HairY0 - 2))) ? 1u : 0u;
    for (sharky_i32 Px = X0; Px < X1; Px++) {
      if (InFastY && Px >= FastX0 && Px < FastX1) {
        Row[Px] = BgPx;
      } else if (Px < R->X - 1 || Px > R->X + R->W || Py < R->Y - 1 || Py > R->Y + R->H) {
        Row[Px] = CanvasPx;
      } else {
        Row[Px] = SharkyCardPixel (Fb, L, Index, IsSelected, IsSelected ? ProgressPermille : 0u, Px, Py);
      }
    }
  }

  /* 1. OS icon */
  sharky_i32 IconCx = R->X + L->IconInsetX + L->IconSize / 2;
  sharky_i32 IconCy = R->Y + R->H / 2;
  sharky_u32 IconFg = IsSelected ? AccHex : SharkyMixHex (BgHex, AccHex, 168u);
  SharkyDrawIcon (Fb, Item->Icon, IconCx, IconCy, L->IconSize, IconFg, BgHex);

  /* 2. Right-side widgets: quick-select keycap, optional DEFAULT badge */
  sharky_i32 Gap = SharkyScaleI32 (18, L->ScaleNum, L->ScaleDen);
  if (Gap < 4) { Gap = 4; }
  sharky_i32 Cursor = R->X + R->W - L->TextRightPad;
  sharky_u32 SmallNum = (sharky_u32)L->SubScaleNum;
  sharky_u32 SmallDen = (sharky_u32)L->SubScaleDen;
  sharky_i32 Kcy = R->Y + R->H / 2;

  if (Item->Shortcut != '\0') {
    sharky_i32 Ks = L->KeycapSize;
    sharky_i32 Kx0 = Cursor - Ks;
    sharky_i32 Ky0 = Kcy - Ks / 2;
    sharky_i32 KRad = Ks * 30 / 100;
    sharky_u32 KOuter = IsSelected ? AccHex : 0x394355u;
    SharkyFillRoundedRectAA (Fb, Kx0, Ky0, Ks, Ks, KRad, KOuter, 255u);
    sharky_i32 Inset = Ks / 12;
    if (Inset < 1) { Inset = 1; }
    SharkyFillRoundedRectAA (Fb, Kx0 + Inset, Ky0 + Inset, Ks - 2 * Inset, Ks - 2 * Inset,
                             (KRad > Inset) ? (KRad - Inset) : 1,
                             IsSelected ? AccHex : BgHex, 255u);
    char Dig[2];
    Dig[0] = Item->Shortcut;
    Dig[1] = '\0';
    SharkyDrawAsciiCentered (Fb, Dig, 1u, Kx0 + Ks / 2, Kcy, Ks - 2 * Inset, SmallNum, SmallDen,
                             IsSelected ? 0x0B0D12u : TxHex);
    Cursor = Kx0 - Gap;
  }

  if (Item->IsDefault) {
    sharky_i32 PadX = SharkyScaleI32 (16, L->ScaleNum, L->ScaleDen);
    if (PadX < 4) { PadX = 4; }
    sharky_i32 TextW = SharkyMeasureAsciiPx ("DEFAULT", 7u, SmallNum, SmallDen);
    sharky_i32 BadgeW = TextW + 2 * PadX;
    sharky_i32 BadgeH = L->BadgeHeight;
    sharky_i32 Bx0 = Cursor - BadgeW;
    sharky_i32 By0 = Kcy - BadgeH / 2;
    sharky_u32 BadgeBg = SharkyMixHex (BgHex, AccHex, IsSelected ? 64u : 38u);
    SharkyFillRoundedRectAA (Fb, Bx0, By0, BadgeW, BadgeH, BadgeH / 2, BadgeBg, 255u);
    SharkyDrawAsciiCentered (Fb, "DEFAULT", 7u, Bx0 + BadgeW / 2, Kcy, BadgeW, SmallNum, SmallDen,
                             IsSelected ? AccHex : SharkyMixHex (BgHex, AccHex, 205u));
    Cursor = Bx0 - Gap;
  }

  /* 3. Label + capacity subtitle */
  sharky_i32 TextX = R->X + L->TextInsetX;
  sharky_i32 MaxTextW = Cursor - TextX;
  if (MaxTextW < 16) { MaxTextW = 16; }
  if (MaxTextW > R->W - L->TextInsetX - L->TextRightPad) {
    MaxTextW = R->W - L->TextInsetX - L->TextRightPad;
  }
  sharky_i32 LabelY = R->Y + (R->H * 42) / 100;
  sharky_i32 SubY   = R->Y + (R->H * 73) / 100;
  SharkyDrawAsciiString (Fb, Item->Label, TextX, LabelY, MaxTextW, L->ScaleNum, L->ScaleDen, TxHex);
  if (Item->Subtitle[0] != '\0') {
    SharkyDrawAsciiString (Fb, Item->Subtitle, TextX, SubY, MaxTextW, SmallNum, SmallDen, SubHex);
  }
}

/* Redraw ONLY the bottom countdown hairline band inside the selected card.
 * Never touches card text, icons, borders, pills, or unselected cards — eliminates
 * countdown flicker completely. Outputs the exact modified dirty rect. */
static inline void
SharkyMenuUpdateHairline (
  const SHARKY_FB          *Fb,
  const SHARKY_MENU_LAYOUT *L,
  sharky_u32                Selected,
  sharky_u32                ProgressPermille,
  SHARKY_RECT              *OutDirtyRect
  )
{
  if (OutDirtyRect != NULL) {
    OutDirtyRect->X = 0; OutDirtyRect->Y = 0; OutDirtyRect->W = 0; OutDirtyRect->H = 0;
  }
  if (Fb == NULL || Fb->Pixels == NULL || L == NULL) {
    return;
  }
  sharky_u32 Count = L->ItemCount;
  if (Count == 0u || Count > SHARKY_MENU_MAX_ITEMS) {
    Count = SHARKY_MENU_ITEM_COUNT;
  }
  if (Selected >= Count) {
    Selected = 0u;
  }

  const SHARKY_RECT *R = &L->CardRect[Selected];
  if (ProgressPermille > 1000u) { ProgressPermille = 1000u; }

  sharky_i32 HairInsetX = L->PillInsetX;
  sharky_i32 HairMaxW   = R->W - 2 * HairInsetX;
  if (HairMaxW <= 0) {
    return;
  }
  sharky_i32 HairGapBot = SharkyScaleI32 (8, L->ScaleNum, L->ScaleDen);
  if (HairGapBot < 4) { HairGapBot = 4; }
  sharky_i32 HairY1 = R->Y + R->H - HairGapBot;
  sharky_i32 HairY0 = HairY1 - L->HairlineHeight;
  sharky_i32 HairX0 = R->X + HairInsetX;

  sharky_i32 DirtyX0 = HairX0 - 2;
  sharky_i32 DirtyX1 = HairX0 + HairMaxW + 2;
  sharky_i32 DirtyY0 = HairY0 - 2;
  sharky_i32 DirtyY1 = HairY1 + 2;
  if (DirtyX0 < 0) { DirtyX0 = 0; }
  if (DirtyY0 < 0) { DirtyY0 = 0; }
  if (DirtyX1 > (sharky_i32)Fb->Width)  { DirtyX1 = (sharky_i32)Fb->Width; }
  if (DirtyY1 > (sharky_i32)Fb->Height) { DirtyY1 = (sharky_i32)Fb->Height; }
  if (DirtyX0 >= DirtyX1 || DirtyY0 >= DirtyY1) {
    return;
  }

  for (sharky_i32 Py = DirtyY0; Py < DirtyY1; Py++) {
    sharky_u32 *Row = Fb->Pixels + (sharky_usize)Py * (sharky_usize)Fb->Stride;
    for (sharky_i32 Px = DirtyX0; Px < DirtyX1; Px++) {
      Row[Px] = SharkyCardPixel (Fb, L, Selected, 1u, ProgressPermille, Px, Py);
    }
  }

  if (OutDirtyRect != NULL) {
    OutDirtyRect->X = DirtyX0;
    OutDirtyRect->Y = DirtyY0;
    OutDirtyRect->W = DirtyX1 - DirtyX0;
    OutDirtyRect->H = DirtyY1 - DirtyY0;
  }
}

/* Clear the ENTIRE framebuffer (including any scanline stride padding) to pure solid black (0x00000000). */
static inline void
SharkyMenuClearFramebuffer (const SHARKY_FB *Fb)
{
  if (Fb == NULL || Fb->Pixels == NULL || Fb->Height == 0u || Fb->Stride == 0u) {
    return;
  }
  sharky_usize TotalPixels = (sharky_usize)Fb->Height * (sharky_usize)Fb->Stride;
  for (sharky_usize i = 0u; i < TotalPixels; i++) {
    Fb->Pixels[i] = 0x00000000u;
  }
}

/* Render ONLY the option cards (fast dirty-rect update on key press or countdown tick). */
static inline void
SharkyMenuRenderCards (
  const SHARKY_FB          *Fb,
  const SHARKY_MENU_LAYOUT *L,
  sharky_u32                Selected,
  sharky_u32                ProgressPermille
  )
{
  if (Fb == NULL || Fb->Pixels == NULL || L == NULL) {
    return;
  }
  sharky_u32 Count = L->ItemCount;
  if (Count == 0u || Count > SHARKY_MENU_MAX_ITEMS) {
    Count = SHARKY_MENU_ITEM_COUNT;
  }
  if (Selected >= Count) {
    Selected = 0u;
  }
  for (sharky_u32 i = 0u; i < Count; i++) {
    sharky_u32 IsSel = (i == Selected) ? 1u : 0u;
    SharkyDrawCard (Fb, L, i, IsSel, IsSel ? ProgressPermille : 0u);
  }
}

/* Full-screen rich render with spec (brand header, title, cards, footer hint + status). */
static inline void
SharkyMenuRenderRich (
  const SHARKY_FB          *Fb,
  const SHARKY_MENU_SPEC   *Spec,
  sharky_u32                Selected,
  sharky_u32                ProgressPermille,
  const char               *StatusText,
  sharky_u32                StatusHex,
  SHARKY_MENU_LAYOUT       *OutLayout
  )
{
  if (Fb == NULL || Fb->Pixels == NULL || Fb->Width == 0u || Fb->Height == 0u || Fb->Stride < Fb->Width) {
    return;
  }
  SHARKY_MENU_LAYOUT Local;
  SHARKY_MENU_LAYOUT *L = (OutLayout != NULL) ? OutLayout : &Local;
  SharkyComputeLayoutSpec (Fb->Width, Fb->Height, Spec, L);

  /* 1. Fill 100% of screen with solid deep matte obsidian (#0B0D12) */
  SharkyFillRectSolid (Fb, 0, 0, (sharky_i32)Fb->Width, (sharky_i32)Fb->Height, SHARKY_COL_CANVAS);

  /* 2. Brand header (left) + hardware tag (right) */
  sharky_u32 BarNum = (sharky_u32)L->BarScaleNum;
  sharky_u32 BarDen = (sharky_u32)L->BarScaleDen;
  sharky_i32 MarginX = SharkyScaleI32 (58, L->ScaleNum, L->ScaleDen);
  sharky_i32 HeaderMaxW = (sharky_i32)Fb->Width - 2 * MarginX;
  SharkyDrawAsciiString (Fb, L->Spec.Brand, MarginX, L->BrandCenterY, HeaderMaxW / 2,
                         BarNum, BarDen, SHARKY_COL_TEXT_DIM);
  if (L->Spec.HwInfo[0] != '\0') {
    sharky_i32 HwW = SharkyMeasureAsciiPx (L->Spec.HwInfo, SharkyMenuStrLen (L->Spec.HwInfo), BarNum, BarDen);
    if (HwW > HeaderMaxW / 2) { HwW = HeaderMaxW / 2; }
    SharkyDrawAsciiString (Fb, L->Spec.HwInfo, (sharky_i32)Fb->Width - MarginX - HwW, L->BrandCenterY,
                           HeaderMaxW / 2, BarNum, BarDen, SHARKY_COL_TEXT_DIM);
  }

  /* 3. Crisp Inter SemiBold title: "Sharky Boot Menu" */
  SharkyDrawGlyphRun (
    Fb,
    &gSharkyGlyphTitle,
    L->TitleRect.X,
    L->TitleRect.Y,
    L->ScaleNum,
    L->ScaleDen,
    SHARKY_COL_TITLE
    );

  /* 4. Cards */
  SharkyMenuRenderCards (Fb, L, Selected, ProgressPermille);

  /* 5. Footer hint (left) + countdown/status line (right) */
  if (L->Spec.Footer[0] != '\0') {
    SharkyDrawAsciiString (Fb, L->Spec.Footer, MarginX, L->FooterCenterY, HeaderMaxW / 2,
                           BarNum, BarDen, SHARKY_COL_TEXT_DIM);
  }
  if (StatusText != NULL && StatusText[0] != '\0') {
    sharky_u32 StatusLen = SharkyMenuStrLen (StatusText);
    sharky_i32 StW = SharkyMeasureAsciiPx (StatusText, StatusLen, BarNum, BarDen);
    if (StW > HeaderMaxW / 2) { StW = HeaderMaxW / 2; }
    sharky_u32 StHex = (StatusHex != 0u) ? StatusHex : SHARKY_COL_TITLE;
    SharkyDrawAsciiString (Fb, StatusText, (sharky_i32)Fb->Width - MarginX - StW, L->FooterCenterY,
                           HeaderMaxW / 2, BarNum, BarDen, StHex);
  }
}

/* Full-screen render with arbitrary dynamic ASCII OS labels (1..6 cards, backward compatible). */
static inline void
SharkyMenuRenderDynamic (
  const SHARKY_FB    *Fb,
  sharky_u32          ItemCount,
  const char *const  *Labels,
  sharky_u32          Selected,
  sharky_u32          ProgressPermille,
  SHARKY_MENU_LAYOUT *OutLayout
  )
{
  if (Fb == NULL || Fb->Pixels == NULL || Fb->Width == 0u || Fb->Height == 0u || Fb->Stride < Fb->Width) {
    return;
  }
  SHARKY_MENU_SPEC Spec;
  SharkyInitMenuSpec (&Spec, ItemCount);
  for (sharky_u32 i = 0u; i < Spec.ItemCount; i++) {
    if (Labels != NULL && Labels[i] != NULL && Labels[i][0] != '\0') {
      SharkyCopyLabel (Spec.Items[i].Label, sizeof (Spec.Items[i].Label), Labels[i]);
    }
    Spec.Items[i].Icon = SharkyGuessIconFromLabel (Spec.Items[i].Label);
    Spec.Items[i].Shortcut = (char)('1' + i);
  }
  SharkyMenuRenderRich (Fb, &Spec, Selected, ProgressPermille, NULL, 0u, OutLayout);
}

/* Backward-compatible 2-item wrapper: "Windows 11" (0) and "ColorOS" (1). */
static inline void
SharkyMenuRenderFull (
  const SHARKY_FB    *Fb,
  sharky_u32          Selected,
  sharky_u32          ProgressPermille,
  SHARKY_MENU_LAYOUT *OutLayout
  )
{
  SHARKY_MENU_SPEC Spec;
  SharkyInitMenuSpec (&Spec, 2u);
  SharkyCopyLabel (Spec.Items[0].Label, sizeof (Spec.Items[0].Label), "Windows 11");
  SharkyCopyLabel (Spec.Items[0].Subtitle, sizeof (Spec.Items[0].Subtitle), "ARM64 Desktop  |  256 GB NTFS");
  Spec.Items[0].Icon = SharkyIconWindows;
  Spec.Items[0].Shortcut = '1';
  Spec.Items[0].IsDefault = 1u;
  SharkyCopyLabel (Spec.Items[1].Label, sizeof (Spec.Items[1].Label), "ColorOS 16");
  SharkyCopyLabel (Spec.Items[1].Subtitle, sizeof (Spec.Items[1].Subtitle), "Android 16  |  256 GB");
  Spec.Items[1].Icon = SharkyIconHyperOs;
  Spec.Items[1].Shortcut = '2';
  SharkyMenuRenderRich (Fb, &Spec, Selected, ProgressPermille, NULL, 0u, OutLayout);
}

#endif /* SHARKY_BOOT_MENU_H */
