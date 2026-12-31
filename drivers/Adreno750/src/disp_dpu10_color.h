/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * disp_dpu10_color.h - DPU 10.0 (SM8650 / OPD2404) DSPP0..3 hardware gamma
 * (GC LUT) for Windows Night Light / color calibration on CTL0 Target 0.
 *
 * Offset provenance (verified against refs/UniXNU-caihong/scripts/prepare_pad_dpu.py
 * on the live OPD2404 FDT):
 *   MDP node reg = <0x0ae00000 0x84000> (MDSS_BASE = 0x0AE00000).
 *   qcom,sde-dspp-off = <0x55000 0x57000 0x59000 0x5b000> (relative MDSS_BASE).
 *   disp.c's g_MdpVa maps MDP_BASE_PA = 0x0AE01000, so every FDT/MDSS offset
 *   subtracts 0x1000: DSPP0..3 = 0x54000 + i*0x2000 relative to g_MdpVa.
 *   (The 0x1000 delta flagged by task-4297 is exactly MDSS_BASE vs MDP_BASE,
 *    not a DPU10 block-layout difference. Existing kDpu10LmOff/VigOff follow
 *    the same rule and match the live FDT.)
 *   DSPP sub-block offsets (FDT / PadDpuColor.inc, relative to each DSPP):
 *     PCC   = +0x1700 (PadDpuColor base = padDspp(i)+0x1700)
 *     GC    = +0x17c0 (FDT qcom,sde-dspp-gc = 0x17c0; PadDpuColor base+0xc0)
 *     IGC   = +0x1260 (FDT qcom,sde-dspp-igc = 0x1260)
 *     gamut = +0x1000 (FDT qcom,sde-dspp-gamut = 0x1000)
 *   CTL0 DSPP flush (MDSS 0x1613c + i*4 -> MDP 0x1513c + i*4) and CTL_FLUSH
 *   (MDSS 0x16018 -> MDP 0x15018) bit 29 are from PadDpuColor.inc
 *   (padColorApply / padColorFlush).
 *
 * Only GC is programmed here: the WDDM DDI exposes a 256-entry 16-bit RGB gamma
 * ramp (D3DKMDT_GAMMA_RAMP_RGB256x3x16) which maps onto the 1024-entry 10-bit
 * GC LUT. IGC/gamut require LUTDMA + mdp_lut_clk + factory calibration data,
 * and Unity/PCC needs a matrix API that DXGK does not expose. Direct GC FIFO
 * writes match PadDpuColor.inc::padColorApply(useGc) on the same OPD2404
 * hardware and need no LUTDMA / mdp_lut_clk, so UBWC 4.0 zero-copy scanout
 * stays enabled.
 */
#ifndef _DISP_DPU10_COLOR_H_
#define _DISP_DPU10_COLOR_H_

#include <stdint.h>

typedef struct _A740_DPU10_COLOR_IO {
    void *ctx;
    uint32_t (*rd32)(void *ctx, uint32_t mdp_off); /* relative MDP_BASE (g_MdpVa) */
    void (*wr32)(void *ctx, uint32_t mdp_off, uint32_t val);
    void (*barrier)(void *ctx);
    void (*delay_us)(void *ctx, uint32_t us);
} A740_DPU10_COLOR_IO;

#define A740_D10_DSPP_BASE          0x54000u /* MDSS 0x55000 - 0x1000 */
#define A740_D10_DSPP_STRIDE        0x2000u
#define A740_D10_DSPP_COUNT         4u
#define A740_D10_DSPP_PCC_OFF       0x1700u
#define A740_D10_DSPP_GC_OFF        0x17c0u /* PCC + 0xc0 */
#define A740_D10_DSPP_IGC_OFF       0x1260u
#define A740_D10_DSPP_GAMUT_OFF     0x1000u
#ifndef A740_D10_CTL0_OFF
#define A740_D10_CTL0_OFF           0x15000u /* MDSS 0x16000 - 0x1000 */
#endif
#ifndef A740_D10_CTL_FLUSH_OFF
#define A740_D10_CTL_FLUSH_OFF      0x18u
#endif
#define A740_D10_CTL_DSPP_FLUSH0    0x13cu   /* CTL0 + 0x13c + i*4 */
#define A740_D10_CTL_FLUSH_DSPP     (1u << 29) /* PadDpuColor::padColorFlush */
#define A740_D10_DSPP_FLUSH_GC      (1u << 5)  /* PadDpuColor changes=32 (GC) */
#define A740_D10_DSPP_FLUSH_PCC     (1u << 4)  /* PadDpuColor changes=16 (PCC) */

static inline uint32_t a740_d10_dspp_off(uint32_t i)
{
    return A740_D10_DSPP_BASE + i * A740_D10_DSPP_STRIDE;
}

/* Read the four DSPP GC control words (bit0 = GC_EN). PadDpuColor.inc refuses
 * to override GC when the boot firmware already enabled a factory/QDCM GC LUT. */
static inline int a740_d10_gc_capture(const A740_DPU10_COLOR_IO *io,
                                      uint32_t orig_gc[A740_D10_DSPP_COUNT])
{
    uint32_t i;
    if (io == 0 || io->rd32 == 0 || orig_gc == 0) {
        return 0;
    }
    for (i = 0u; i < A740_D10_DSPP_COUNT; ++i) {
        orig_gc[i] = io->rd32(io->ctx, a740_d10_dspp_off(i) + A740_D10_DSPP_GC_OFF);
    }
    return 1;
}

/* Port of PadDpuColor.h::sample / gcPair: 257-entry 16-bit gamma (1.0=65536
 * in the reference; Windows ramp max is 65535 and works unchanged) sampled to
 * the DPU10 10-bit GC LUT, packed two samples per 32-bit FIFO word. Channel
 * order is Qualcomm GC G/B/R: c=0 -> G, c=1 -> B, c=2 -> R. */
static inline uint32_t a740_d10_gc_sample(const uint32_t *src, uint32_t i)
{
    uint32_t n = i * 256u;
    uint32_t j = n / 1023u;
    uint32_t f = n % 1023u;
    uint32_t value = src[j] * (1023u - f);
    if (f != 0u) {
        value += src[j + 1u] * f;
    }
    return (value + 32768u) / 65536u;
}

static inline uint32_t a740_d10_gc_pair(const uint32_t (*gamma)[257],
                                        uint32_t channel, uint32_t pair)
{
    const uint32_t *src = gamma[(channel + 1u) % 3u]; /* R,G,B storage -> G,B,R FIFO */
    uint32_t lo = a740_d10_gc_sample(src, pair * 2u);
    uint32_t hi = a740_d10_gc_sample(src, pair * 2u + 1u);
    return lo | (hi << 16);
}

static inline int a740_d10_color_wait_idle(const A740_DPU10_COLOR_IO *io, uint32_t timeout_ms)
{
    uint32_t waited_us = 0u;
    uint32_t limit_us = timeout_ms * 1000u;
    if (io == 0 || io->rd32 == 0 || io->delay_us == 0) {
        return 0;
    }
    if ((io->rd32(io->ctx, A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF) &
         A740_D10_CTL_FLUSH_DSPP) == 0u) {
        return 1;
    }
    while (waited_us < limit_us) {
        io->delay_us(io->ctx, 200u);
        waited_us += 200u;
        if ((io->rd32(io->ctx, A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF) &
             A740_D10_CTL_FLUSH_DSPP) == 0u) {
            return 1;
        }
    }
    return 0;
}

/*
 * Program (use_gc=1) or bypass/restore (use_gc=0) GC on all four DSPPs.
 * gamma[c][0..255] = 16-bit ramp for R/G/B; gamma[c][256] = endpoint (clamped
 * to entry 255 so the last 10-bit LUT point matches the 256-entry ramp).
 * orig_gc[i] must be the boot capture; when any slice already has GC_EN=1 the
 * reference refuses to clobber the factory calibration and this returns 0
 * (caller keeps the existing CPU LUT fallback path).
 * Returns 1 only after CTL_FLUSH bit29 goes idle and GC_EN reads back as
 * requested on all four slices.
 */
static inline int a740_d10_gc_apply(const A740_DPU10_COLOR_IO *io,
                                    const uint32_t (*gamma)[257],
                                    const uint32_t orig_gc[A740_D10_DSPP_COUNT],
                                    int use_gc)
{
    uint32_t i, c, j;

    if (io == 0 || io->rd32 == 0 || io->wr32 == 0 || io->barrier == 0 ||
        io->delay_us == 0 || orig_gc == 0) {
        return 0;
    }
    if (use_gc) {
        if (gamma == 0) {
            return 0;
        }
        for (i = 0u; i < A740_D10_DSPP_COUNT; ++i) {
            if ((orig_gc[i] & 1u) != 0u) {
                return 0; /* factory/QDCM GC already enabled: do not override */
            }
        }
    }
    if (!a740_d10_color_wait_idle(io, 55u)) {
        return 0;
    }
    for (i = 0u; i < A740_D10_DSPP_COUNT; ++i) {
        uint32_t gc = a740_d10_dspp_off(i) + A740_D10_DSPP_GC_OFF;
        if (use_gc) {
            for (c = 0u; c < 3u; ++c) {
                io->wr32(io->ctx, gc + 8u + c * 8u, 0u);
            }
            for (j = 0u; j < 512u; ++j) {
                for (c = 0u; c < 3u; ++c) {
                    io->wr32(io->ctx, gc + 4u + c * 8u,
                             a740_d10_gc_pair(gamma, c, j));
                }
            }
            io->wr32(io->ctx, gc + 0x1cu, 1u);
            io->wr32(io->ctx, gc, 1u); /* GC_EN */
        } else {
            io->wr32(io->ctx, gc, orig_gc[i]);
        }
    }
    io->barrier(io->ctx);
    for (i = 0u; i < A740_D10_DSPP_COUNT; ++i) {
        io->wr32(io->ctx, A740_D10_CTL0_OFF + A740_D10_CTL_DSPP_FLUSH0 + i * 4u,
                 A740_D10_DSPP_FLUSH_GC);
    }
    io->barrier(io->ctx);
    io->wr32(io->ctx, A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF,
             A740_D10_CTL_FLUSH_DSPP);
    io->barrier(io->ctx);
    if (!a740_d10_color_wait_idle(io, 55u)) {
        return 0;
    }
    for (i = 0u; i < A740_D10_DSPP_COUNT; ++i) {
        uint32_t want = use_gc ? 1u : (orig_gc[i] & 1u);
        uint32_t got = io->rd32(io->ctx, a740_d10_dspp_off(i) + A740_D10_DSPP_GC_OFF);
        if ((got & 1u) != want) {
            return 0;
        }
    }
    return 1;
}

#endif /* _DISP_DPU10_COLOR_H_ */