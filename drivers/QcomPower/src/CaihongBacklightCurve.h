#pragma once
/*
 * CaihongBacklightCurve.h - Shared CIE 1931 L* perceptually linear backlight
 * mapping for OnePlus Pad Pro (caihong / OPD2404, CSOT-NT36532 + dual KTZ8866).
 *
 * Calibrated against the OPD2404 factory optical curve (2.33 nits at bl_lvl=2,
 * ktz=135 through 600.224 nits at bl_lvl=1798, ktz=1919) in KTZ8866 hardware
 * exponential dimming mode (reg 0x02 = 0xD3).
 *
 * Used identically by:
 *   - drivers/Adreno750/src/disp.c       (Windows 11 native brightness slider)
 *   - drivers/QcomPower/src/CaihongBacklight.c (Control Center IOCTL + Pogo F1/F2)
 *
 * Every 1% slider increment delivers ~0.965 CIE L* (max error < 0.09 L* across
 * 0..100%), with strictly monotonic logical levels AND KTZ8866 DAC codes.
 * 0% maps to bl_lvl=2 (2.33 nits, dark-room comfortable, never blacks out);
 * panel off / sleep explicitly writes level 0 via display power transitions.
 */
#include <stdint.h>

#define CAIHONG_BL_MANUAL_MIN_LEVEL  2U     /* 2.33 nits (ktz=135) */
#define CAIHONG_BL_MANUAL_MAX_LEVEL  1798U  /* 600.22 nits (ktz=1919, ColorOS/macOS 100%) */
#define CAIHONG_BL_DEFAULT_AWAKE_LVL 809U   /* 50% perceptual (~119.6 nits) */

static const uint16_t kCaihongPctToLevel[101] = {
       2U,   12U,   24U,   30U,   36U,   41U,   45U,   55U,   59U,   63U,
      67U,   76U,   81U,   86U,   97U,  110U,  123U,  136U,  148U,  161U,
     172U,  187U,  206U,  227U,  248U,  268U,  290U,  311U,  332U,  355U,
     375U,  395U,  415U,  434U,  455U,  476U,  500U,  522U,  545U,  568U,
     590U,  612U,  635U,  656U,  678U,  700U,  722U,  743U,  764U,  787U,
     809U,  830U,  851U,  871U,  893U,  916U,  938U,  959U,  982U, 1006U,
    1027U, 1049U, 1070U, 1092U, 1112U, 1132U, 1153U, 1171U, 1191U, 1210U,
    1228U, 1249U, 1268U, 1289U, 1307U, 1331U, 1350U, 1371U, 1390U, 1411U,
    1430U, 1450U, 1467U, 1486U, 1504U, 1521U, 1538U, 1556U, 1573U, 1591U,
    1608U, 1626U, 1646U, 1666U, 1683U, 1701U, 1721U, 1741U, 1759U, 1779U,
    1798U
};

/* 16 Pogo keyboard F1/F2 steps equally spaced in CIE L* (~6.43 L* per step) */
static const uint16_t kCaihongBlSteps[16] = {
       2U,   53U,   87U,  172U,  304U,  441U,  590U,  738U,
     880U, 1027U, 1165U, 1295U, 1430U, 1549U, 1670U, 1798U
};

static __inline uint32_t caihong_bl_pct_to_level(uint32_t pct) {
    if (pct >= 100U) return CAIHONG_BL_MANUAL_MAX_LEVEL;
    return (uint32_t)kCaihongPctToLevel[pct];
}

static __inline uint32_t caihong_bl_level_to_pct(uint32_t lvl) {
    uint32_t lo = 0U, hi = 100U;
    if (lvl <= CAIHONG_BL_MANUAL_MIN_LEVEL) return 0U;
    if (lvl >= CAIHONG_BL_MANUAL_MAX_LEVEL) return 100U;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2U;
        if ((uint32_t)kCaihongPctToLevel[mid] < lvl) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }
    if (lo > 0U) {
        uint32_t dHi = (uint32_t)kCaihongPctToLevel[lo] - lvl;
        uint32_t dLo = lvl - (uint32_t)kCaihongPctToLevel[lo - 1U];
        if (dLo < dHi) return lo - 1U;
    }
    return lo;
}
