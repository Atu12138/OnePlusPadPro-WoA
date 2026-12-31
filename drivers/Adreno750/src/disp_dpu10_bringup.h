/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * disp_dpu10_bringup.h - DPU 10.0 (SM8650 / OPD2404) full sleep/wake core
 * bring-up recovery helpers: health detection, LM0..3 / PP0..3 / MERGE_3D /
 * DSC0..3 / VIG0..3 / INTF1..2 / CTL0, and DSI0/1 PHY+PLL+host restore.
 *
 * Offset provenance (verified against refs/UniXNU-caihong/scripts/prepare_pad_dpu.py
 * on the live OPD2404 FDT and PadDpuBringup.h/PadDpuDsc.h):
 *   The FDT MDP node is reg = <0x0ae00000 0x84000> (MDSS_BASE = 0x0AE00000).
 *   PadDpuBringup.h/PadDpuPower.cpp address everything relative to MDSS_BASE.
 *   disp.c's g_MdpVa maps MDP_BASE_PA = 0x0AE01000, so EVERY offset below is
 *   the FDT/reference MDSS offset MINUS 0x1000:
 *     VIG0..3     MDSS 0x5000,0x7000,0x9000,0xb000 -> MDP 0x4000 + i*0x2000
 *     LM0..3      MDSS 0x45000 + i*0x1000          -> MDP 0x44000 + i*0x1000
 *     PP0..3      MDSS 0x6a000 + i*0x1000          -> MDP 0x69000 + i*0x1000
 *     MERGE_3D_0/1 MDSS 0x4f000/0x50000            -> MDP 0x4e000/0x4f000
 *     DSC cmn(i)  MDSS 0x81000+(i/2)*0x1000        -> MDP 0x80000+(i/2)*0x1000
 *     DSC enc(i)  MDSS 0x81100+(i/2)*0x1000+(i%2)*0x100
 *                                                  -> MDP 0x80100+... (same delta)
 *     DSC ctl(i)  MDSS 0x81f00+(i/2)*0x1000+(i%2)*0x80
 *                                                  -> MDP 0x80f00+... (same delta)
 *     INTF1/2     MDSS 0x36000/0x37000             -> MDP 0x35000/0x36000
 *     CTL0        MDSS 0x16000                     -> MDP 0x15000
 *     MDP TOP     MDSS 0x1010/0x1018/0x1028/0x12f4/0x12f8/0x13f0
 *                                                  -> MDP 0x0010/0x0018/0x0028/
 *                                                     0x02f4/0x02f8/0x03f0
 *   MDSS_TOP UBWC (0x0144/0x0150/0x0154) lives at g_MdssVa (DispInitMdssUbwc).
 *
 * DSC lane math and PPS packet layout are direct C ports of PadDpuDsc.h
 * (SM8650 DSC 1.2 defaultOpd2404Config: 1500x2120, 750x20 slices, 8bpc/8bpp,
 * blockPred, splitPanel, multiplex, video, native422, initialLines=2).
 * DSI PHY v5.2 / shared PLL0 / DSI_CTRL v2.8 helpers and DISPCC RCG/CBCR
 * sequences are direct C ports of PadDpuDsiPhy.h and PadDpuPower.cpp.
 */
#ifndef _DISP_DPU10_BRINGUP_H_
#define _DISP_DPU10_BRINGUP_H_

#include <stdint.h>
#include "disp_dpu10_color.h"

/* ---- DPU 10.0 block offsets relative to g_MdpVa (MDP_BASE 0x0AE01000) ---- */
#define A740_D10_VIG_BASE          0x04000u
#define A740_D10_VIG_STRIDE        0x2000u
#ifndef A740_D10_LM_BASE
#define A740_D10_LM_BASE           0x44000u
#endif
#ifndef A740_D10_LM_STRIDE
#define A740_D10_LM_STRIDE         0x1000u
#endif
#define A740_D10_PP_BASE           0x69000u
#define A740_D10_PP_STRIDE         0x1000u
#define A740_D10_MERGE3D0          0x4e000u
#define A740_D10_MERGE3D1          0x4f000u
#define A740_D10_DSC_CMN0          0x80000u
#define A740_D10_DSC_STRIDE        0x1000u
#define A740_D10_INTF1             0x35000u
#define A740_D10_INTF2             0x36000u
#define A740_D10_CTL0              0x15000u
#define A740_D10_TOP_INTR_EN       0x0010u
#define A740_D10_TOP_INTR_CLEAR    0x0018u
#define A740_D10_TOP_SPARE         0x0028u
#define A740_D10_TOP_SPLIT_EN      0x02f4u
#define A740_D10_TOP_SPLIT_UP      0x02f8u
#define A740_D10_TOP_SPLIT_LOW     0x03f0u
#define A740_D10_CTL_INTF_FLUSH    0x110u
#define A740_D10_CTL_DSC_FLUSH     0x104u
#define A740_D10_CTL_FETCH_VIG     0x000f0000u
#define A740_D10_SLICE_SZ          0x084802eeu /* (2120<<16)|750 */
#define A740_D10_DSC_DATAFLOW      0x12bc1202u /* 2 | (1<<9) | (1<<12) | (1199<<18) */

static inline uint32_t a740_d10_vig_off(uint32_t i)
{
    return A740_D10_VIG_BASE + i * A740_D10_VIG_STRIDE;
}
static inline uint32_t a740_d10_lm_off(uint32_t i)
{
    return A740_D10_LM_BASE + i * A740_D10_LM_STRIDE;
}
static inline uint32_t a740_d10_pp_off(uint32_t i)
{
    return A740_D10_PP_BASE + i * A740_D10_PP_STRIDE;
}
static inline uint32_t a740_d10_dsc_cmn_off(uint32_t i)
{
    return A740_D10_DSC_CMN0 + (i / 2u) * A740_D10_DSC_STRIDE;
}
static inline uint32_t a740_d10_dsc_core_off(uint32_t i)
{
    return A740_D10_DSC_CMN0 + 0x100u + (i / 2u) * A740_D10_DSC_STRIDE + (i % 2u) * 0x100u;
}
static inline uint32_t a740_d10_dsc_ctl_off(uint32_t i)
{
    return A740_D10_DSC_CMN0 + 0xf00u + (i / 2u) * A740_D10_DSC_STRIDE + (i % 2u) * 0x80u;
}

/* ---- Panel timing (OPD2404 3000x2120; matches disp.c DFPS table) ---- */
typedef struct _A740_D10_TIMING {
    uint32_t hpw, hbp, hfp, vpw, vbp, vfp, width, height;
} A740_D10_TIMING;

static inline int a740_d10_timing_for_hz(uint32_t hz, A740_D10_TIMING *t)
{
    if (t == 0) {
        return 0;
    }
    t->width = 3000u;
    t->height = 2120u;
    t->hpw = 20u;
    t->vpw = 2u;
    t->vbp = 208u;
    if (hz == 60u) {
        t->hbp = 100u; t->hfp = 118u; t->vfp = 2382u;
    } else if (hz == 90u) {
        t->hbp = 100u; t->hfp = 118u; t->vfp = 811u;
    } else if (hz == 120u) {
        t->hbp = 100u; t->hfp = 118u; t->vfp = 26u;
    } else if (hz == 144u) {
        t->hbp = 38u; t->hfp = 57u; t->vfp = 26u;
    } else {
        return 0;
    }
    return 1;
}
static inline uint32_t a740_d10_t_line(const A740_D10_TIMING *t)
{
    return 500u + t->hpw + t->hbp + t->hfp;
}
static inline uint32_t a740_d10_t_lines(const A740_D10_TIMING *t)
{
    return t->height + t->vpw + t->vbp + t->vfp;
}

/* ---- DSC 1.2 lane config ---- */
typedef struct _A740_D10_DSC_LANE {
    uint32_t cmn_main;
    uint32_t data_flow;
    uint32_t mux;
    uint32_t config;
    uint32_t swap;
    uint32_t merge;
    uint32_t alignment;
    uint32_t fields[27]; /* DSC_MAIN_CONF (0x30) .. RC_RANGE_BPG_OFFSETS_2 */
} A740_D10_DSC_LANE;

typedef struct _A740_D10_DSC_PACKET {
    uint32_t header;
    uint8_t pps[128];
} A740_D10_DSC_PACKET;

static inline int a740_d10_dsc_compute(uint32_t index, A740_D10_DSC_LANE *out)
{
    const uint32_t picWidth = 1500u, picHeight = 2120u;
    const uint32_t sliceWidth = 750u, sliceHeight = 20u;
    const uint32_t bpc = 8u, bpp = 8u, bppX16 = bpp * 16u, lbd = bpc + 1u;
    const uint32_t minor = 2u, rcModel = 8192u, muxW = 48u;
    uint32_t flBpg = 15u;
    uint32_t uncompBpg, rcEdge = 6u, tgtHi = 3u, tgtLo = 3u;
    uint32_t lim0 = 11u, lim1 = 11u, initOff = 6144u, initXmit = 512u;
    uint32_t flatMin = 3u, flatMax = 12u;
    uint32_t detThresh, gpl, chunk, minRbs, hrd, initDec, initScale;
    uint32_t sliceBits, gTot, nflBpg, preExtra, extra, sliceBpg;
    uint32_t finalOff, finalScale, sii, sdi, obMax;
    static const uint8_t thresh[14] = {
        0x0eu, 0x1cu, 0x2au, 0x38u, 0x46u, 0x54u, 0x62u,
        0x69u, 0x70u, 0x77u, 0x79u, 0x7bu, 0x7du, 0x7eu
    };
    static const uint8_t minQp[15] = { 0, 0, 1, 1, 3, 3, 3, 3, 3, 3, 5, 5, 5, 9, 12 };
    static const uint8_t maxQp[15] = { 4, 4, 5, 6, 7, 7, 7, 8, 9, 10, 10, 11, 11, 12, 13 };
    static const int8_t bpgOff[15] = { 2, 0, 0, -2, -4, -6, -8, -8, -8, -10, -10, -12, -12, -12, -12 };
    uint32_t i;

    if (out == 0 || index >= 4u) {
        return 0;
    }
    for (i = 0u; i < sizeof(*out) / sizeof(uint32_t); ++i) {
        ((uint32_t *)out)[i] = 0u;
    }
    if (sliceHeight < 8u) {
        flBpg = 2u * (sliceHeight - 1u);
    } else if (sliceHeight < 20u) {
        flBpg = 12u;
    } else if (sliceHeight <= 30u) {
        flBpg = 13u;
    } else if (sliceHeight < 42u) {
        flBpg = 14u;
    }
    uncompBpg = (3u * bpp + 2u) * 3u;
    if (flBpg > uncompBpg - 3u * bpp) {
        flBpg = uncompBpg - 3u * bpp;
    }
    detThresh = 2u << (bpc - 8u);
    gpl = (sliceWidth + 2u) / 3u;
    chunk = (sliceWidth * bpp + 7u) / 8u;
    minRbs = rcModel - initOff + initXmit * bpp + gpl * flBpg;
    hrd = (minRbs + bpp - 1u) / bpp;
    initDec = hrd - initXmit;
    initScale = (8u * rcModel) / (rcModel - initOff);
    sliceBits = 8u * chunk * sliceHeight;
    gTot = gpl * sliceHeight;
    nflBpg = (flBpg * 2048u + (sliceHeight - 2u)) / (sliceHeight - 1u);
    preExtra = 3u * (muxW + (4u * bpc + 4u) - 2u);
    extra = preExtra - (muxW - ((sliceBits - preExtra) % muxW));
    sliceBpg = (2048u * (rcModel - initOff + extra) + (gTot - 1u)) / gTot;
    finalOff = rcModel - initXmit * bpp + extra;
    finalScale = (8u * rcModel) / (rcModel - finalOff);
    if (finalScale <= 9u || (nflBpg + sliceBpg) == 0u || initScale <= 8u) {
        return 0;
    }
    sii = (2048u * finalOff) / ((finalScale - 9u) * (nflBpg + sliceBpg));
    sdi = gpl / (initScale - 8u);
    obMax = 1199u; /* native422=true */

    out->cmn_main = 1u | 2u | (1u << 7); /* splitPanel | multiplex | always */
    out->data_flow = (2u & 0xffu) | (1u << 9) | (1u << 12) | (obMax << 18);
    out->mux = index;
    out->config = 1u | (1u << 11) | (1u << 12) | (1u << 13);
    out->swap = 0x0002c688u;
    out->fields[0] = (minor << 28) | (1u << 20) | (bppX16 << 10) | (lbd << 6) | (1u << 4) | bpc;
    out->fields[1] = (picHeight << 16) | picWidth;
    out->fields[2] = (sliceHeight << 16) | sliceWidth;
    out->fields[3] = chunk;
    out->fields[4] = initXmit | (initDec << 16);
    out->fields[5] = initScale;
    out->fields[6] = sii | (sdi << 16);
    out->fields[7] = flBpg;
    out->fields[8] = nflBpg | (sliceBpg << 16);
    out->fields[9] = initOff | (finalOff << 16);
    out->fields[10] = 0u;
    out->fields[11] = flatMin | (flatMax << 5) | (detThresh << 10);
    out->fields[12] = rcModel;
    out->fields[13] = rcEdge | (lim0 << 8) | (lim1 << 13) | (tgtHi << 20) | (tgtLo << 24);
    for (i = 0u; i < 14u; ++i) {
        out->fields[14u + i / 4u] |= (uint32_t)thresh[i] << (8u * (i % 4u));
    }
    for (i = 0u; i < 15u; ++i) {
        out->fields[18u + i / 5u] |= (uint32_t)(minQp[i] & 31u) << (5u * (i % 5u));
        out->fields[21u + i / 5u] |= (uint32_t)(maxQp[i] & 31u) << (5u * (i % 5u));
        out->fields[24u + i / 5u] |= (uint32_t)((uint8_t)bpgOff[i] & 63u) << (6u * (i % 5u));
    }
    return 1;
}

static inline void a740_d10_dsc_program(const A740_DPU10_COLOR_IO *io,
                                        uint32_t index, const A740_D10_DSC_LANE *s)
{
    uint32_t enc = a740_d10_dsc_core_off(index);
    uint32_t ctl = a740_d10_dsc_ctl_off(index);
    uint32_t i;
    if (io == 0 || io->wr32 == 0 || s == 0) {
        return;
    }
    if ((index & 1u) == 0u) {
        io->wr32(io->ctx, a740_d10_dsc_cmn_off(index), s->cmn_main);
    }
    io->wr32(io->ctx, enc, s->data_flow);
    for (i = 0u; i < 27u; ++i) {
        io->wr32(io->ctx, enc + 0x30u + 4u * i, s->fields[i]);
    }
    io->wr32(io->ctx, ctl, s->mux);
    io->wr32(io->ctx, ctl + 8u, s->swap);
    io->wr32(io->ctx, ctl + 0x14u, s->alignment);
    io->wr32(io->ctx, ctl + 0x10u, s->merge);
    io->wr32(io->ctx, ctl + 4u, s->config);
}

/* Port of PadDpuDsc.h::makePacket: 132-byte DSI PPS packet (header 0xc00a0080
 * "last, long, DSI PPS, 128-byte payload" + 128 PPS bytes). */
static inline int a740_d10_dsc_make_pps(const A740_D10_DSC_LANE *s, A740_D10_DSC_PACKET *pkt)
{
    uint8_t *p;
    uint32_t i, rc, cfg, picture;
    if (s == 0 || pkt == 0) {
        return 0;
    }
    cfg = s->fields[0];
    picture = s->fields[1];
    if (!(s->config & 1u) || !s->data_flow || (cfg >> 28) != 2u || (cfg & 15u) != 8u ||
        !(cfg & (1u << 4)) || (cfg & ((1u << 21) | (1u << 22))) ||
        ((cfg >> 10) & 1023u) != 128u || (picture >> 16) != 2120u ||
        ((picture & 65535u) != 750u && (picture & 65535u) != 1500u &&
         (picture & 65535u) != 3000u) ||
        s->fields[2] != ((20u << 16) | 750u) || (s->fields[3] & 65535u) != 750u ||
        !s->fields[4] || s->fields[12] != 8192u) {
        return 0;
    }
    for (i = 0u; i < sizeof(*pkt); ++i) {
        ((uint8_t *)pkt)[i] = 0u;
    }
    pkt->header = 0xc00a0080u;
    p = pkt->pps;
#define A740_D10_PPS_BE(at, word) \
    do { p[(at)] = (uint8_t)((word) >> 8); p[(at) + 1u] = (uint8_t)(word); } while (0)
    p[0] = 0x12u;
    p[3] = (uint8_t)(((cfg & 15u) << 4) | ((cfg >> 6) & 15u));
    p[4] = (uint8_t)((((cfg >> 20) & 1u) << 5) | (cfg & 16u) | ((cfg >> 18) & 3u));
    p[5] = (uint8_t)(cfg >> 10);
    A740_D10_PPS_BE(6, 2120u);
    A740_D10_PPS_BE(8, 1500u);
    A740_D10_PPS_BE(10, s->fields[2] >> 16);
    A740_D10_PPS_BE(12, s->fields[2]);
    A740_D10_PPS_BE(14, s->fields[3]);
    A740_D10_PPS_BE(16, s->fields[4] & 0x3ffu);
    A740_D10_PPS_BE(18, s->fields[4] >> 16);
    p[21] = (uint8_t)(s->fields[5] & 63u);
    A740_D10_PPS_BE(22, s->fields[6]);
    A740_D10_PPS_BE(24, (s->fields[6] >> 16) & 0xfffu);
    p[27] = (uint8_t)(s->fields[7] & 31u);
    A740_D10_PPS_BE(28, s->fields[8]);
    A740_D10_PPS_BE(30, s->fields[8] >> 16);
    A740_D10_PPS_BE(32, s->fields[9]);
    A740_D10_PPS_BE(34, s->fields[9] >> 16);
    p[36] = (uint8_t)(s->fields[11] & 31u);
    p[37] = (uint8_t)((s->fields[11] >> 5) & 31u);
    A740_D10_PPS_BE(38, s->fields[12]);
    rc = s->fields[13];
    p[40] = (uint8_t)(rc & 15u);
    p[41] = (uint8_t)((rc >> 8) & 31u);
    p[42] = (uint8_t)((rc >> 13) & 31u);
    p[43] = (uint8_t)(((rc >> 16) & 0xf0u) | ((rc >> 24) & 15u));
    for (i = 0u; i < 14u; ++i) {
        p[44u + i] = (uint8_t)(s->fields[14u + (i / 4u)] >> (8u * (i % 4u)));
        if (i != 0u && p[44u + i] <= p[43u + i]) {
            return 0;
        }
    }
    for (i = 0u; i < 15u; ++i) {
        uint32_t grp = i / 5u;
        uint32_t n = i % 5u;
        uint32_t lo = (s->fields[18u + grp] >> (5u * n)) & 31u;
        uint32_t hi = (s->fields[21u + grp] >> (5u * n)) & 31u;
        uint32_t bpg = (s->fields[24u + grp] >> (6u * n)) & 63u;
        if (lo > hi) {
            return 0;
        }
        A740_D10_PPS_BE(58u + 2u * i, (lo << 11) | (hi << 6) | bpg);
    }
    p[89] = (uint8_t)((s->fields[7] >> 5) & 31u);
    A740_D10_PPS_BE(90, s->fields[10]);
    A740_D10_PPS_BE(92, s->fields[10] >> 16);
#undef A740_D10_PPS_BE
    return 1;
}

/* ---- Health / loss detection for warm-wake fast path ---- */
typedef struct _A740_D10_HEALTH {
    uint32_t ctl_intf_active, ctl_fetch, ctl_dsc, ctl_intf_master;
    uint32_t intf1_en, intf2_en, intf1_htotal, intf2_htotal;
    uint32_t intf1_vtotal, intf2_vtotal, intf1_mux, intf2_mux;
    uint32_t vig_sz[4], vig_fmt[4], lm_sz[4], lm_op[4];
    uint32_t dsc0_flow, dsc3_flow, split_en;
    int lost;
} A740_D10_HEALTH;

/* Returns 1 if the CTL0/LM/VIG/INTF/DSC live pipeline lost state (cold wake:
 * caller must run bringup), 0 if intact (warm wake: leave hardware untouched). */
static inline int a740_d10_detect_lost(const A740_DPU10_COLOR_IO *io,
                                       A740_D10_HEALTH *h)
{
    uint32_t i, ok = 1u, hs1, hs2, vp1, vp2;
    if (io == 0 || io->rd32 == 0 || h == 0) {
        return 1;
    }
    for (i = 0u; i < sizeof(*h) / sizeof(uint32_t); ++i) {
        ((uint32_t *)h)[i] = 0u;
    }
    h->ctl_intf_active = io->rd32(io->ctx, A740_D10_CTL0 + 0xf4u);
    h->ctl_fetch       = io->rd32(io->ctx, A740_D10_CTL0 + 0xfcu);
    h->ctl_dsc         = io->rd32(io->ctx, A740_D10_CTL0 + 0xe8u);
    h->ctl_intf_master = io->rd32(io->ctx, A740_D10_CTL0 + 0x134u);
    h->intf1_en        = io->rd32(io->ctx, A740_D10_INTF1 + 0x00u);
    h->intf2_en        = io->rd32(io->ctx, A740_D10_INTF2 + 0x00u);
    hs1 = io->rd32(io->ctx, A740_D10_INTF1 + 0x08u);
    hs2 = io->rd32(io->ctx, A740_D10_INTF2 + 0x08u);
    vp1 = io->rd32(io->ctx, A740_D10_INTF1 + 0x0cu);
    vp2 = io->rd32(io->ctx, A740_D10_INTF2 + 0x0cu);
    h->intf1_htotal = (hs1 >> 16) & 0xffffu;
    h->intf2_htotal = (hs2 >> 16) & 0xffffu;
    h->intf1_vtotal = (h->intf1_htotal >= 500u) ? (vp1 / h->intf1_htotal) : 0u;
    h->intf2_vtotal = (h->intf2_htotal >= 500u) ? (vp2 / h->intf2_htotal) : 0u;
    h->intf1_mux = io->rd32(io->ctx, A740_D10_INTF1 + 0x25cu);
    h->intf2_mux = io->rd32(io->ctx, A740_D10_INTF2 + 0x25cu);
    for (i = 0u; i < 4u; ++i) {
        h->vig_sz[i]  = io->rd32(io->ctx, a740_d10_vig_off(i) + 0x00u);
        h->vig_fmt[i] = io->rd32(io->ctx, a740_d10_vig_off(i) + 0x30u);
        h->lm_op[i]   = io->rd32(io->ctx, a740_d10_lm_off(i) + 0x00u);
        h->lm_sz[i]   = io->rd32(io->ctx, a740_d10_lm_off(i) + 0x04u);
    }
    h->dsc0_flow = io->rd32(io->ctx, a740_d10_dsc_core_off(0u));
    h->dsc3_flow = io->rd32(io->ctx, a740_d10_dsc_core_off(3u));
    h->split_en  = io->rd32(io->ctx, A740_D10_TOP_SPLIT_EN);

    /* Note (v1.2.5.3 silicon-verified on OPD2404): A740_D10_TOP_SPLIT_EN (0x2f4) reads
     * back 0 on live SM8650 OPD2404 DPU 10.0 (dual-DSI sync uses CTL_INTF_MASTER == 2).
     * Do NOT treat split_en == 0 as lost, or every warm lock/unlock wake gets misclassified
     * as a cold collapse and overwrites the running DPU10/DSC pipeline. */
    if (h->ctl_intf_active != 6u || h->ctl_fetch != A740_D10_CTL_FETCH_VIG ||
        h->ctl_dsc != 0xfu || h->ctl_intf_master != 2u ||
        (h->intf1_en & 1u) == 0u || (h->intf2_en & 1u) == 0u ||
        h->intf1_mux != 0x000f0000u || h->intf2_mux != 0x000f0002u ||
        h->dsc0_flow != A740_D10_DSC_DATAFLOW ||
        h->dsc3_flow != A740_D10_DSC_DATAFLOW) {
        ok = 0u;
    }
    if (!((h->intf1_htotal == 738u && (h->intf1_vtotal == 2356u ||
             h->intf1_vtotal == 3141u || h->intf1_vtotal == 4712u)) ||
          (h->intf1_htotal == 615u && h->intf1_vtotal == 2356u)) ||
        h->intf1_htotal != h->intf2_htotal ||
        h->intf1_vtotal != h->intf2_vtotal) {
        ok = 0u;
    }
    for (i = 0u; i < 4u; ++i) {
        if (h->vig_sz[i] != A740_D10_SLICE_SZ || h->vig_fmt[i] == 0u ||
            h->lm_sz[i] != A740_D10_SLICE_SZ ||
            (((i & 1u) != 0u) != ((h->lm_op[i] & 0x80000000u) != 0u))) {
            ok = 0u;
        }
    }
    h->lost = ok ? 0 : 1;
    return h->lost;
}

/* ---- Core bring-up (mirrors PadDpuBringup.h::programCore, offsets -0x1000).
 * MDSS_TOP UBWC 0x144/0x150/0x154 is programmed by DispInitMdssUbwc() on
 * g_MdssVa before this call. INTF1/2 are left disabled (EN=0) so caller can
 * finish DSI prepare; call a740_d10_enable_intf() afterwards. ---- */
static inline void a740_d10_bringup_core(const A740_DPU10_COLOR_IO *io,
                                         const A740_D10_TIMING *m,
                                         const A740_D10_DSC_LANE lanes[4],
                                         uint32_t splash_pa, uint32_t fmt, uint32_t pat,
                                         const uint32_t vig_opmode[4],
                                         const uint32_t vig_fetch_cfg[4])
{
    uint32_t i, st, slice_w, slice_sz, line, lines, first, vstart, vend, compr_span;
    if (io == 0 || io->wr32 == 0 || m == 0 || lanes == 0) {
        return;
    }
    slice_w = m->width / 4u;
    slice_sz = (m->height << 16) | slice_w;
    line = a740_d10_t_line(m);
    lines = a740_d10_t_lines(m);
    first = m->hpw + m->hbp;
    vstart = m->vpw + m->vbp;
    vend = vstart + m->height;
    compr_span = 249u; /* matches live INTF1/2 0x64 = 0x01710078 at first=120 */

    /* 1. Mask/clear all MDP TOP interrupts; caller re-arms VSync. */
    io->wr32(io->ctx, A740_D10_TOP_INTR_EN, 0u);
    io->wr32(io->ctx, A740_D10_TOP_INTR_CLEAR, 0xffffffffu);

    /* 2. LM0..3 + PP0..3. */
    for (i = 0u; i < 4u; ++i) {
        uint32_t lm = a740_d10_lm_off(i);
        uint32_t pp = a740_d10_pp_off(i);
        io->wr32(io->ctx, lm + 0x00u, (i & 1u) ? 0x80000000u : 0x00000000u);
        io->wr32(io->ctx, lm + 0x04u, slice_sz);
        io->wr32(io->ctx, lm + 0x08u, 0u);
        io->wr32(io->ctx, lm + 0x10u, 0u);
        for (st = 0u; st < 11u; ++st) {
            uint32_t off = lm + 0x20u + st * 0x18u;
            io->wr32(io->ctx, off + 0x04u, 0x00ff0000u);
            io->wr32(io->ctx, off + 0x00u, (st >= 4u) ? 0x00000600u : 0x00000400u);
        }
        io->wr32(io->ctx, pp + 0x00u, 0u);
        io->wr32(io->ctx, pp + 0x0cu, 0u);
        io->wr32(io->ctx, pp + 0xd0u, 0u);
        io->wr32(io->ctx, pp + 0xe0u, 1u);
    }

    /* 3. MERGE_3D_0..1 bypass. */
    io->wr32(io->ctx, A740_D10_MERGE3D0, 0u);
    io->wr32(io->ctx, A740_D10_MERGE3D0 + 4u, 0u);
    io->wr32(io->ctx, A740_D10_MERGE3D1, 0u);
    io->wr32(io->ctx, A740_D10_MERGE3D1 + 4u, 0u);

    /* 4. DSC 1.2 common + four encoder lanes. */
    for (i = 0u; i < 4u; ++i) {
        a740_d10_dsc_program(io, i, &lanes[i]);
    }

    /* 5. VIG0..3 initial scanout pointing at boot splash (750px slices). */
    for (i = 0u; i < 4u; ++i) {
        uint32_t p = a740_d10_vig_off(i);
        uint32_t op = (vig_opmode != 0 && vig_opmode[i] != 0u) ? vig_opmode[i] : 0x80000000u;
        uint32_t fc = (vig_fetch_cfg != 0 && vig_fetch_cfg[i] != 0u) ? vig_fetch_cfg[i] : 0x87u;
        io->wr32(io->ctx, p + 0x00u, slice_sz);
        io->wr32(io->ctx, p + 0x08u, i * slice_w);
        io->wr32(io->ctx, p + 0x0cu, slice_sz);
        io->wr32(io->ctx, p + 0x10u, (i & 1u) ? slice_w : 0u);
        io->wr32(io->ctx, p + 0x14u, splash_pa);
        io->wr32(io->ctx, p + 0x18u, 0u);
        io->wr32(io->ctx, p + 0x1cu, 0u);
        io->wr32(io->ctx, p + 0x20u, 0u);
        io->wr32(io->ctx, p + 0x24u, m->width * 4u);
        io->wr32(io->ctx, p + 0x28u, 0u);
        io->wr32(io->ctx, p + 0x30u, fmt);
        io->wr32(io->ctx, p + 0x34u, pat);
        io->wr32(io->ctx, p + 0x38u, op | 0x80000000u);
        io->wr32(io->ctx, p + 0x44u, 0u);
        io->wr32(io->ctx, p + 0x48u, fc);
        io->wr32(io->ctx, p + 0x100u, 0u);
        io->wr32(io->ctx, p + 0x104u, 0u);
        io->wr32(io->ctx, p + 0x108u, slice_sz);
        io->wr32(io->ctx, p + 0x110u, 0u);
        io->wr32(io->ctx, p + 0x114u, 0u);
        io->wr32(io->ctx, p + 0x118u, slice_sz);
        io->wr32(io->ctx, p + 0x120u, 0u);
        io->wr32(io->ctx, p + 0x124u, 0u);
        io->wr32(io->ctx, p + 0x128u, slice_sz);
        io->wr32(io->ctx, p + 0x330u, 4u);
        io->wr32(io->ctx, p + 0xa04u, 0u);
        io->wr32(io->ctx, p + 0x1a00u, 0u);
    }

    /* 6. INTF1/2 video timing engines, kept disabled (EN=0). */
    io->wr32(io->ctx, A740_D10_TOP_SPARE, 0u);
    io->wr32(io->ctx, A740_D10_TOP_SPLIT_LOW, 0u);
    io->wr32(io->ctx, A740_D10_TOP_SPLIT_UP, 0u);
    io->wr32(io->ctx, A740_D10_TOP_SPLIT_EN, 1u);
    for (i = 0u; i < 2u; ++i) {
        uint32_t itf = (i == 0u) ? A740_D10_INTF1 : A740_D10_INTF2;
        io->wr32(io->ctx, itf + 0x00u, 0u);
        io->wr32(io->ctx, itf + 0x04u, 0x80800000u);
        io->wr32(io->ctx, itf + 0x08u, (line << 16) | m->hpw);
        io->wr32(io->ctx, itf + 0x0cu, line * lines);
        io->wr32(io->ctx, itf + 0x10u, 0u);
        io->wr32(io->ctx, itf + 0x14u, line * m->vpw);
        io->wr32(io->ctx, itf + 0x18u, 0u);
        io->wr32(io->ctx, itf + 0x1cu, line * vstart);
        io->wr32(io->ctx, itf + 0x20u, 0u);
        io->wr32(io->ctx, itf + 0x24u, line * vend - 1u);
        io->wr32(io->ctx, itf + 0x3cu, ((first + 499u) << 16) | first);
        io->wr32(io->ctx, itf + 0x40u, 0u);
        io->wr32(io->ctx, itf + 0x60u, 0x00001111u);
        io->wr32(io->ctx, itf + 0x64u, ((first + compr_span) << 16) | first);
        io->wr32(io->ctx, itf + 0x68u, 0u);
        io->wr32(io->ctx, itf + 0x8cu, 0x00000011u);
        io->wr32(io->ctx, itf + 0x90u, 0x00002100u);
        io->wr32(io->ctx, itf + 0xa8u, 0x00000003u);
        io->wr32(io->ctx, itf + 0x170u, (lines - 24u) * line + 1u);
        io->wr32(io->ctx, itf + 0x25cu, (i == 0u) ? 0x000f0000u : 0x000f0002u);
        io->wr32(io->ctx, itf + 0x294u, 0u);
    }

    /* 7. CTL0 active-CTL topology: VIG0..3 -> LM0..3 -> DSC0..3 -> INTF1/2. */
    io->wr32(io->ctx, A740_D10_CTL0 + 0x14u, 0xf0000000u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0xe0u, 0x00000001u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0xe4u, 0u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0xe8u, 0x0000000fu);
    io->wr32(io->ctx, A740_D10_CTL0 + 0xecu, 0u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0xf0u, 0u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0xf4u, 0x00000006u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0xf8u, 0u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0xfcu, A740_D10_CTL_FETCH_VIG);
    io->wr32(io->ctx, A740_D10_CTL0 + 0x134u, 0x00000002u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0x138u, 0u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0x00u, 0x0100002du);
    io->wr32(io->ctx, A740_D10_CTL0 + 0x04u, 0x0100002du);
    io->wr32(io->ctx, A740_D10_CTL0 + 0x08u, 0x15000140u);
    io->wr32(io->ctx, A740_D10_CTL0 + 0x0cu, 0x15000140u);
    for (i = 0u; i < 4u; ++i) {
        io->wr32(io->ctx, A740_D10_CTL0 + 0x40u + i * 4u, 0u);
        io->wr32(io->ctx, A740_D10_CTL0 + 0x70u + i * 4u, 0u);
        io->wr32(io->ctx, A740_D10_CTL0 + 0xa0u + i * 4u, 0u);
        io->wr32(io->ctx, A740_D10_CTL0 + 0xb8u + i * 4u, 0u);
    }
    io->wr32(io->ctx, A740_D10_CTL0 + 0x100u, 0u);
    io->wr32(io->ctx, A740_D10_CTL0 + A740_D10_CTL_DSC_FLUSH, 0x0000000fu);
    io->wr32(io->ctx, A740_D10_CTL0 + A740_D10_CTL_INTF_FLUSH, 0x00000006u);
    /* Video mode: CTL_FLUSH + INTF_TIMING_ENGINE_EN starts scanout; never CTL_START. */
    io->wr32(io->ctx, A740_D10_CTL0 + 0x18u,
             (1u << 31) | (1u << 22) | (1u << 18) | (1u << 17) | 0x3c7u);
    if (io->barrier != 0) {
        io->barrier(io->ctx);
    }
}

/* Start master INTF1 first, then mirror to slave INTF2 if not already live. */
static inline int a740_d10_enable_intf(const A740_DPU10_COLOR_IO *io)
{
    uint32_t i;
    if (io == 0 || io->wr32 == 0 || io->rd32 == 0) {
        return 0;
    }
    for (i = 0u; i < 2u; ++i) {
        uint32_t itf = (i == 0u) ? A740_D10_INTF1 : A740_D10_INTF2;
        io->wr32(io->ctx, itf + 0x8cu, 0x00000011u);
        io->wr32(io->ctx, itf + 0xa8u, 0x00000003u);
    }
    if (io->barrier != 0) {
        io->barrier(io->ctx);
    }
    io->wr32(io->ctx, A740_D10_INTF1 + 0x00u, 1u);
    if (io->barrier != 0) {
        io->barrier(io->ctx);
    }
    if ((io->rd32(io->ctx, A740_D10_INTF2 + 0x00u) & 1u) == 0u) {
        io->wr32(io->ctx, A740_D10_INTF2 + 0x00u, 1u);
        if (io->barrier != 0) {
            io->barrier(io->ctx);
        }
    }
    return ((io->rd32(io->ctx, A740_D10_INTF1 + 0x00u) & 1u) != 0u &&
            (io->rd32(io->ctx, A740_D10_INTF2 + 0x00u) & 1u) != 0u) ? 1 : 0;
}

/* ==================== DSI0/1 PHY v5.2 + PLL0 + host restore ==================== */
#define A740_D10_DSI_IO_COUNT    5u
typedef struct _A740_D10_DSI_IO {
    void *dsi[2];
    void *phy[2];
    void *cc;
    uint32_t (*rd32)(void *base, uint32_t off);
    void (*wr32)(void *base, uint32_t off, uint32_t val);
    void (*barrier)(void);
    void (*delay_us)(uint32_t us);
} A740_D10_DSI_IO;

#define A740_D10_CTRL_REG_COUNT 38u
typedef struct _A740_D10_CTRL_REG_DEF {
    uint16_t off;
    uint32_t val;
} A740_D10_CTRL_REG_DEF;

static const A740_D10_CTRL_REG_DEF g_A740D10DefaultCtrlRegs[A740_D10_CTRL_REG_COUNT] = {
    { 0x010u, 0x02009130u }, /* DSI_VIDEO_MODE_CTRL (widebus bit25, sync event) */
    { 0x014u, 0x31211101u }, /* DSI_VIDEO_MODE_SYNC_DATATYPE */
    { 0x018u, 0x3e2e1e0eu }, /* DSI_VIDEO_MODE_PIXEL_DATATYPE */
    { 0x01cu, 0x00001900u }, /* DSI_VIDEO_MODE_BLANKING_DATATYPE */
    { 0x020u, 0x00000000u }, /* DSI_VIDEO_MODE_DATA_CTRL */
    { 0x024u, 0x026c0078u }, /* DSI_VIDEO_MODE_ACTIVE_H (120..620) */
    { 0x028u, 0x091a00d2u }, /* DSI_VIDEO_MODE_ACTIVE_V (210..2330) */
    { 0x02cu, 0x093302e1u }, /* DSI_VIDEO_MODE_TOTAL (738-1, 2356-1) */
    { 0x030u, 0x00140000u }, /* DSI_VIDEO_MODE_HSYNC (hpw=20) */
    { 0x034u, 0x00000000u }, /* DSI_VIDEO_MODE_VSYNC */
    { 0x038u, 0x00020000u }, /* DSI_VIDEO_MODE_VSYNC_VPOS (vpw=2) */
    { 0x03cu, 0x14000000u }, /* DSI_COMMAND_MODE_DMA_CTRL */
    { 0x040u, 0x06100008u }, /* DSI_COMMAND_MODE_MDP_CTRL */
    { 0x044u, 0x00013c2cu }, /* DSI_COMMAND_MODE_MDP_DCS_CMD_CTRL */
    { 0x054u, 0x00000900u }, /* DSI_DMA_NULL_PACKET_DATA */
    { 0x07cu, 0x22211211u }, /* DSI_RDBK_DATATYPE0 */
    { 0x080u, 0x001c1a02u }, /* DSI_RDBK_DATATYPE1 */
    { 0x084u, 0x80000004u }, /* DSI_TRIG_CTRL */
    { 0x0acu, 0x01000000u }, /* DSI_LANE_CTRL (HS clock keep-alive) */
    { 0x0b0u, 0x00000000u }, /* DSI_LANE_SWAP_CTRL */
    { 0x0b8u, 0xffffffffu }, /* DSI_LP_TIMER_CTRL */
    { 0x0bcu, 0x0004ea60u }, /* DSI_HS_TIMER_CTRL */
    { 0x0c4u, 0x00000000u }, /* DSI_CLKOUT_TIMING_CTRL */
    { 0x0c8u, 0x010f0f08u }, /* DSI_EOT_PACKET */
    { 0x0ccu, 0x00000001u }, /* DSI_EOT_PACKET_CTRL */
    { 0x10cu, 0x7ffffbffu }, /* DSI_ERR_INT_MASK0 */
    { 0x11cu, 0x0000023fu }, /* DSI_CLK_CTRL */
    { 0x1b8u, 0x00110006u }, /* DSI_COMMAND_MODE_MDP_CTRL2 */
    { 0x1ccu, 0x00000007u }, /* DSI_VBIF_CTRL */
    { 0x1e8u, 0x00000000u }, /* DSI_TIMING_DB_MODE */
    { 0x2a0u, 0x05dc0b01u }, /* DSI_VIDEO_COMPRESSION_MODE_CTRL */
    { 0x2a4u, 0x00000000u }, /* DSI_VIDEO_COMPRESSION_MODE_CTRL2 */
    { 0x2a8u, 0x39003900u }, /* DSI_COMMAND_COMPRESSION_MODE_CTRL */
    { 0x2b8u, 0x3e2e0600u }, /* DSI_COMMAND_COMPRESSION_MODE_CTRL2 */
    { 0x2d8u, 0x00000000u }, /* DSI_CPHY_MODE_CTRL */
    { 0x310u, 0x00008421u }, /* DSI_LOGICAL_LANE_SWAP_CTRL */
    { 0x330u, 0x33531000u }, /* DSI_SPLIT_LINK */
    { 0x000u, 0x00000000u }  /* sentinel unused */
};

/* PHY register offsets (PHY0 PA 0x0AE95000, PHY1 PA 0x0AE97000) */
#define A740_DSI_PHY_BASE            0x0ae95000ULL
#define A740_DSI_CTRL_BASE           0x0ae94000ULL
#define A740_DSI_CTRL_SIZE           0x400u
#define A740_DSI_PHY_SIZE            0x1000u
#define A740_DSI_CMN_CLK_CFG0        0x010u
#define A740_DSI_CMN_CLK_CFG1        0x014u
#define A740_DSI_CMN_CTRL0           0x024u
#define A740_DSI_CMN_RBUF_CTRL       0x01cu
#define A740_DSI_CMN_VREG_CTRL0      0x020u
#define A740_DSI_CMN_CTRL2           0x02cu
#define A740_DSI_CMN_CTRL3           0x030u
#define A740_DSI_CMN_LANE_CFG0       0x034u
#define A740_DSI_CMN_LANE_CFG1       0x038u
#define A740_DSI_CMN_PLL_CNTRL       0x03cu
#define A740_DSI_CMN_LANE_CTRL0      0x0a0u
#define A740_DSI_CMN_TIMING0         0x0b4u
#define A740_DSI_CMN_HSTX_STR0       0x0ecu
#define A740_DSI_CMN_RESCODE_TOP     0x0f4u
#define A740_DSI_CMN_RESCODE_BOT     0x0f8u
#define A740_DSI_CMN_LPTX_STR        0x100u
#define A740_DSI_CMN_PEMPH0          0x104u
#define A740_DSI_CMN_STR_SWI_CAL     0x10cu
#define A740_DSI_CMN_VREG_CTRL1      0x110u
#define A740_DSI_CMN_CTRL4           0x114u
#define A740_DSI_CMN_SPARE4          0x128u
#define A740_DSI_CMN_PHY_STATUS      0x140u
#define A740_DSI_CMN_SPARE10         0x1acu
#define A740_DSI_PHY_LN_BASE         0x200u
#define A740_DSI_PHY_LN_STRIDE       0x080u
#define A740_DSI_PHY_PLL_BASE        0x500u

/* DISPCC offsets (base 0x0AF00000) */
#define A740_CC_PCLK0_CBCR           0x8004u
#define A740_CC_PCLK1_CBCR           0x8008u
#define A740_CC_BYTE0_CBCR           0x8028u
#define A740_CC_BYTE0_INTF_CBCR      0x802cu
#define A740_CC_BYTE1_CBCR           0x8030u
#define A740_CC_BYTE1_INTF_CBCR      0x8034u
#define A740_CC_ESC0_CBCR            0x8038u
#define A740_CC_ESC1_CBCR            0x803cu
#define A740_CC_PCLK0_RCG            0x80a8u
#define A740_CC_PCLK1_RCG            0x80c0u
#define A740_CC_BYTE0_RCG            0x8108u
#define A740_CC_BYTE0_DIV            0x8120u
#define A740_CC_BYTE1_RCG            0x8124u
#define A740_CC_BYTE1_DIV            0x813cu
#define A740_CC_ESC0_RCG             0x8140u
#define A740_CC_ESC1_RCG             0x8158u

typedef struct _A740_D10_DSI_SNAPSHOT {
    uint32_t captured;
    uint32_t clk_cfg0[2];
    uint32_t clk_cfg1[2];
    uint32_t vreg0, vreg1, res_top, res_bot, hstx_str, lptx_str;
    uint32_t timing[14];
    uint32_t ln_cfg2[5], ln_tx_dctrl[5];
    uint32_t dec_div, frac_lo, frac_mid, frac_hi;
    uint32_t analog5_1, vco_cfg1, clk_inv1, cmode1, perf_opt;
    uint32_t ctrl_vals[2][A740_D10_CTRL_REG_COUNT];
    uint32_t ctrl_reg[2];
} A740_D10_DSI_SNAPSHOT;

static inline void a740_d10_dsi_init_default(A740_D10_DSI_SNAPSHOT *s)
{
    static const uint32_t kT[14] = {
        0x00u, 0x29u, 0x0au, 0x0bu, 0x1bu, 0x25u, 0x0bu,
        0x0bu, 0x0au, 0x02u, 0x04u, 0x00u, 0x21u, 0x10u
    };
    static const uint32_t kC2[5] = { 0x0au, 0x0au, 0x0au, 0x0au, 0x8au };
    static const uint32_t kTd[5] = { 0x40u, 0x40u, 0x40u, 0x46u, 0x41u };
    uint32_t i;
    if (s == 0) {
        return;
    }
    for (i = 0u; i < sizeof(*s); ++i) {
        ((uint8_t *)s)[i] = 0u;
    }
    s->clk_cfg0[0] = 0x31u; s->clk_cfg0[1] = 0x31u;
    s->clk_cfg1[0] = 0x31u; s->clk_cfg1[1] = 0x34u;
    s->vreg0 = 0x44u; s->vreg1 = 0x19u;
    s->res_top = 0x3du; s->res_bot = 0x38u;
    s->hstx_str = 0x88u; s->lptx_str = 0x55u;
    for (i = 0u; i < 14u; ++i) {
        s->timing[i] = kT[i];
    }
    for (i = 0u; i < 5u; ++i) {
        s->ln_cfg2[i] = kC2[i];
        s->ln_tx_dctrl[i] = kTd[i];
    }
    s->dec_div = 0x20u; s->frac_lo = 0x03u; s->frac_mid = 0x67u; s->frac_hi = 0x02u;
    s->analog5_1 = 0x01u; s->vco_cfg1 = 0x08u; s->clk_inv1 = 0x20u;
    s->cmode1 = 0x10u; s->perf_opt = 0x22u;
    for (i = 0u; i < A740_D10_CTRL_REG_COUNT - 1u; ++i) {
        s->ctrl_vals[0][i] = g_A740D10DefaultCtrlRegs[i].val;
        s->ctrl_vals[1][i] = g_A740D10DefaultCtrlRegs[i].val;
    }
    s->ctrl_reg[0] = 0x000001f7u;
    s->ctrl_reg[1] = 0x000001f7u;
}

static inline int a740_d10_dsi_is_live(const A740_D10_DSI_IO *io)
{
    uint32_t pll, ctrl;
    if (io == 0 || io->rd32 == 0 || io->dsi[0] == 0 || io->phy[0] == 0) {
        return 0;
    }
    pll = io->rd32(io->phy[0], A740_DSI_CMN_PLL_CNTRL);
    ctrl = io->rd32(io->dsi[0], 0x004u);
    return ((pll != 0xffffffffu) && (ctrl != 0xffffffffu) &&
            (pll & 1u) != 0u && (ctrl & 1u) != 0u) ? 1 : 0;
}

static inline void a740_d10_dsi_capture(A740_D10_DSI_SNAPSHOT *s, const A740_D10_DSI_IO *io)
{
    uint32_t i, k;
    if (s == 0) {
        return;
    }
    a740_d10_dsi_init_default(s);
    if (io == 0 || io->rd32 == 0 || io->dsi[0] == 0 || io->dsi[1] == 0 ||
        io->phy[0] == 0 || io->phy[1] == 0 || !a740_d10_dsi_is_live(io)) {
        return;
    }
    for (i = 0u; i < 2u; ++i) {
        s->clk_cfg0[i] = io->rd32(io->phy[i], A740_DSI_CMN_CLK_CFG0);
        s->clk_cfg1[i] = io->rd32(io->phy[i], A740_DSI_CMN_CLK_CFG1);
        s->ctrl_reg[i] = io->rd32(io->dsi[i], 0x004u);
    }
    s->vreg0 = io->rd32(io->phy[0], A740_DSI_CMN_VREG_CTRL0);
    s->vreg1 = io->rd32(io->phy[0], A740_DSI_CMN_VREG_CTRL1);
    s->res_top = io->rd32(io->phy[0], A740_DSI_CMN_RESCODE_TOP);
    s->res_bot = io->rd32(io->phy[0], A740_DSI_CMN_RESCODE_BOT);
    s->hstx_str = io->rd32(io->phy[0], A740_DSI_CMN_HSTX_STR0);
    s->lptx_str = io->rd32(io->phy[0], A740_DSI_CMN_LPTX_STR);
    for (i = 0u; i < 14u; ++i) {
        s->timing[i] = io->rd32(io->phy[0], A740_DSI_CMN_TIMING0 + i * 4u);
    }
    for (i = 0u; i < 5u; ++i) {
        uint32_t lb = A740_DSI_PHY_LN_BASE + i * A740_DSI_PHY_LN_STRIDE;
        s->ln_cfg2[i] = io->rd32(io->phy[0], lb + 0x08u);
        s->ln_tx_dctrl[i] = io->rd32(io->phy[0], lb + 0x18u);
    }
    s->dec_div = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0e0u);
    s->frac_lo = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0e4u);
    s->frac_mid = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0e8u);
    s->frac_hi = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0ecu);
    s->analog5_1 = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x258u);
    s->vco_cfg1 = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x240u);
    s->clk_inv1 = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x248u);
    s->cmode1 = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x250u);
    s->perf_opt = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x260u);
    for (i = 0u; i < 2u; ++i) {
        for (k = 0u; k < A740_D10_CTRL_REG_COUNT - 1u; ++k) {
            s->ctrl_vals[i][k] = io->rd32(io->dsi[i], g_A740D10DefaultCtrlRegs[k].off);
        }
    }
    s->captured = 1u;
}

static inline void a740_d10_dsi_reset_phys(const A740_D10_DSI_IO *io)
{
    uint32_t i;
    if (io == 0 || io->wr32 == 0 || io->delay_us == 0) {
        return;
    }
    for (i = 0u; i < 2u; ++i) {
        io->wr32(io->dsi[i], 0x12cu, (1u << 24) | 1u);
        io->delay_us(1000u);
        io->wr32(io->dsi[i], 0x12cu, 0u);
        io->delay_us(100u);
    }
}

static inline int a740_d10_dsi_enable_one_phy(const A740_D10_DSI_SNAPSHOT *s, uint32_t idx,
                                              const A740_D10_DSI_IO *io)
{
    uint32_t t, i;
    void *phy;
    if (s == 0 || io == 0 || idx >= 2u) {
        return 0;
    }
    phy = io->phy[idx];
    if (phy == 0) {
        return 0;
    }
    io->wr32(phy, A740_DSI_CMN_SPARE10, 0x01u);
    io->delay_us(500u);
    {
        int ref_ok = 0;
        for (t = 0u; t < 400u; ++t) {
            if ((io->rd32(phy, A740_DSI_CMN_PHY_STATUS) & 1u) != 0u) {
                ref_ok = 1;
                break;
            }
            io->delay_us(5u);
        }
        if (!ref_ok) {
            return 0;
        }
    }
    io->wr32(phy, A740_DSI_CMN_CTRL0, (1u << 6) | (1u << 5));
    io->wr32(phy, A740_DSI_CMN_PLL_CNTRL, 0x00u);
    io->wr32(phy, A740_DSI_CMN_RBUF_CTRL, 0x00u);
    io->wr32(phy, A740_DSI_CMN_CTRL4, 0x04u);
    io->wr32(phy, A740_DSI_CMN_LANE_CFG0, 0x21u);
    io->wr32(phy, A740_DSI_CMN_LANE_CFG1, 0x84u);
    io->wr32(phy, A740_DSI_CMN_VREG_CTRL0, s->vreg0);
    io->wr32(phy, A740_DSI_CMN_VREG_CTRL1, s->vreg1);
    io->wr32(phy, A740_DSI_CMN_CTRL3, 0x00u);
    io->wr32(phy, A740_DSI_CMN_STR_SWI_CAL, 0x00u);
    io->wr32(phy, A740_DSI_CMN_HSTX_STR0, s->hstx_str);
    io->wr32(phy, A740_DSI_CMN_PEMPH0, 0x00u);
    io->wr32(phy, A740_DSI_CMN_RESCODE_TOP, s->res_top);
    io->wr32(phy, A740_DSI_CMN_RESCODE_BOT, s->res_bot);
    io->wr32(phy, A740_DSI_CMN_LPTX_STR, s->lptx_str);
    io->wr32(phy, A740_DSI_CMN_CTRL0, 0x7fu);
    io->wr32(phy, A740_DSI_CMN_LANE_CTRL0, 0x1fu);
    io->wr32(phy, A740_DSI_CMN_CTRL2, 0x40u);
    io->wr32(phy, A740_DSI_CMN_CLK_CFG0, s->clk_cfg0[idx]);
    io->wr32(phy, A740_DSI_CMN_CLK_CFG1, s->clk_cfg1[idx] & ~0x30u);
    for (i = 0u; i < 14u; ++i) {
        io->wr32(phy, A740_DSI_CMN_TIMING0 + i * 4u, s->timing[i]);
    }
    for (i = 0u; i < 5u; ++i) {
        uint32_t lb = A740_DSI_PHY_LN_BASE + i * A740_DSI_PHY_LN_STRIDE;
        io->wr32(phy, lb + 0x14u, (i == 0u) ? 0x03u : 0x00u);
        io->wr32(phy, lb + 0x10u, 0x00u);
        io->wr32(phy, lb + 0x00u, 0x00u);
        io->wr32(phy, lb + 0x04u, 0x00u);
        io->wr32(phy, lb + 0x08u, s->ln_cfg2[i]);
        io->wr32(phy, lb + 0x18u, s->ln_tx_dctrl[i]);
    }
    return 1;
}

static inline int a740_d10_dsi_enable_shared_pll0(const A740_D10_DSI_SNAPSHOT *s,
                                                  const A740_D10_DSI_IO *io,
                                                  uint32_t *out_status)
{
    uint32_t i, t, st = 0u;
    if (s == 0 || io == 0) {
        return 0;
    }
    for (i = 0u; i < 2u; ++i) {
        uint32_t v = io->rd32(io->phy[i], A740_DSI_CMN_CTRL0);
        io->wr32(io->phy[i], A740_DSI_CMN_CTRL0, v | (1u << 5));
        io->wr32(io->phy[i], A740_DSI_PHY_PLL_BASE + 0x028u, 0xc0u);
    }
    io->delay_us(1u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0bcu, 0x12u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0e0u, s->dec_div);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0e4u, s->frac_lo);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0e8u, s->frac_mid);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0ecu, s->frac_hi);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x158u, 0x40u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x194u, 0x06u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x250u, s->cmode1);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x248u, s->clk_inv1);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x258u, s->analog5_1);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x240u, s->vco_cfg1);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x018u, 0x01u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x004u, 0x03u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x010u, 0x00u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x020u, 0x00u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x024u, 0x4eu);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x044u, 0x40u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x068u, 0xbau);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x078u, 0x0cu);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0a8u, 0x00u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0b8u, 0x00u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x0c8u, 0x08u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x160u, 0x0au);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x168u, 0xc0u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x170u, 0x84u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x170u, 0x82u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x178u, 0x4cu);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x190u, 0x80u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x090u, 0x29u);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x090u, 0x2fu);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x094u, 0x2au);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x094u, 0x3fu);
    io->wr32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x260u, s->perf_opt ? s->perf_opt : 0x22u);
    io->wr32(io->phy[1], A740_DSI_PHY_PLL_BASE + 0x260u, s->perf_opt ? s->perf_opt : 0x22u);
    io->wr32(io->phy[0], A740_DSI_CMN_PLL_CNTRL, 0x01u);
    {
        int locked = 0;
        for (t = 0u; t < 100u; ++t) {
            st = io->rd32(io->phy[0], A740_DSI_PHY_PLL_BASE + 0x1b0u);
            if ((st & 1u) != 0u) {
                locked = 1;
                break;
            }
            io->delay_us(100u);
        }
        if (out_status != 0) {
            *out_status = st;
        }
        if (!locked) {
            return 0;
        }
    }
    for (i = 0u; i < 2u; ++i) {
        io->wr32(io->phy[i], A740_DSI_CMN_SPARE4, 0x01u);
        io->delay_us(1u);
        io->wr32(io->phy[i], A740_DSI_CMN_SPARE4, 0x00u);
        io->delay_us(1u);
        io->wr32(io->phy[i], A740_DSI_CMN_CTRL3, 0x04u);
        io->wr32(io->phy[i], A740_DSI_CMN_CLK_CFG0, s->clk_cfg0[i]);
        io->wr32(io->phy[i], A740_DSI_CMN_CLK_CFG1, s->clk_cfg1[i] | 0x30u);
        io->wr32(io->phy[i], A740_DSI_CMN_RBUF_CTRL, 0x01u);
    }
    return 1;
}

#define A740_DSI_DYNAMIC_FORCE_ON 0x00200bffu

static inline void a740_d10_dsi_init_hosts(const A740_D10_DSI_SNAPSHOT *s,
                                           const A740_D10_DSI_IO *io, int enable_video)
{
    uint32_t i, k, lane_mask, final_ctrl;
    if (s == 0 || io == 0) {
        return;
    }
    for (i = 0u; i < 2u; ++i) {
        void *dsi = io->dsi[i];
        io->wr32(dsi, 0x004u, 0x00000000u);
        for (k = 0u; k < A740_D10_CTRL_REG_COUNT - 1u; ++k) {
            io->wr32(dsi, g_A740D10DefaultCtrlRegs[k].off, s->ctrl_vals[i][k]);
        }
        io->wr32(dsi, 0x15cu, 0x00000000u);
        io->wr32(dsi, 0x1ecu, 0x00000001u);
        io->delay_us(2u);
        io->wr32(dsi, 0x1ecu, 0x00000000u);
        lane_mask = s->ctrl_reg[i] & ~0x7u;
        final_ctrl = lane_mask | (enable_video ? 0x7u : 0x1u);
        io->wr32(dsi, 0x004u, lane_mask);
        io->wr32(dsi, 0x11cu, A740_DSI_DYNAMIC_FORCE_ON);
        io->wr32(dsi, 0x004u, final_ctrl);
        io->wr32(dsi, 0x11cu, 0x0000023fu);
        io->wr32(dsi, 0x110u, 0x01010101u);
    }
    if (io->barrier != 0) {
        io->barrier();
    }
}

static inline void a740_d10_dsi_soft_reset_hosts(const A740_D10_DSI_IO *io)
{
    uint32_t i;
    if (io == 0) {
        return;
    }
    for (i = 0u; i < 2u; ++i) {
        void *dsi = io->dsi[i];
        uint32_t ctrl = io->rd32(dsi, 0x004u);
        uint32_t clk = io->rd32(dsi, 0x11cu);
        uint32_t fifo, phy_err;
        io->wr32(dsi, 0x004u, ctrl & ~0x7u);
        io->wr32(dsi, 0x11cu, clk | A740_DSI_DYNAMIC_FORCE_ON);
        io->wr32(dsi, 0x118u, 0x00000001u);
        io->delay_us(2u);
        io->wr32(dsi, 0x118u, 0x00000000u);
        io->delay_us(2u);
        io->wr32(dsi, 0x15cu, 0x00000000u);
        io->wr32(dsi, 0x1ecu, 0x00000001u);
        io->delay_us(2u);
        io->wr32(dsi, 0x1ecu, 0x00000000u);
        if ((io->rd32(dsi, 0x008u) & 0x80000000u) != 0u) {
            io->wr32(dsi, 0x008u, 0x80000000u);
        }
        fifo = io->rd32(dsi, 0x00cu) & 0xcccc0480u;
        if (fifo != 0u) {
            io->wr32(dsi, 0x00cu, fifo);
        }
        phy_err = io->rd32(dsi, 0x0b4u);
        if ((phy_err & 0x011111u) != 0u) {
            io->wr32(dsi, 0x0b4u, phy_err);
        }
        io->wr32(dsi, 0x110u, 0x01010101u);
        io->wr32(dsi, 0x11cu, clk ? clk : 0x0000023fu);
        io->wr32(dsi, 0x004u, ctrl);
    }
    if (io->barrier != 0) {
        io->barrier();
    }
}

static inline void a740_d10_dsi_set_video(const A740_D10_DSI_SNAPSHOT *s,
                                          const A740_D10_DSI_IO *io, int on)
{
    uint32_t i;
    if (s == 0 || io == 0) {
        return;
    }
    for (i = 0u; i < 2u; ++i) {
        uint32_t base_ctrl = (s->ctrl_reg[i] & ~0x7u) | 0x1u;
        io->wr32(io->dsi[i], 0x004u, on ? (base_ctrl | 0x2u) : base_ctrl);
    }
    if (io->barrier != 0) {
        io->barrier();
    }
}

static inline void a740_d10_dsi_set_timing(const A740_D10_DSI_IO *io,
                                           const A740_D10_TIMING *m)
{
    uint32_t i, line, lines, first;
    if (io == 0 || m == 0) {
        return;
    }
    line = a740_d10_t_line(m);
    lines = a740_d10_t_lines(m);
    first = m->hpw + m->hbp;
    for (i = 0u; i < 2u; ++i) {
        io->wr32(io->dsi[i], 0x1e8u, 0u);
        if (io->barrier != 0) {
            io->barrier();
        }
        io->wr32(io->dsi[i], 0x024u, ((first + 500u) << 16) | first);
        io->wr32(io->dsi[i], 0x030u, m->hpw << 16);
        io->wr32(io->dsi[i], 0x02cu, ((lines - 1u) << 16) | (line - 1u));
    }
    if (io->barrier != 0) {
        io->barrier();
    }
}

static inline int a740_d10_dispcc_rcg_set(const A740_D10_DSI_IO *io, uint32_t rcg,
                                          uint32_t cfg, int clear_mnd)
{
    const uint32_t cfg_mask = 0x1fu | (7u << 8) | (3u << 12);
    uint32_t i;
    int ok = 0;
    if (io == 0 || io->cc == 0) {
        return 0;
    }
    io->wr32(io->cc, rcg, io->rd32(io->cc, rcg) | 2u);
    if (io->barrier != 0) {
        io->barrier();
    }
    for (i = 0u; i < 500u; ++i) {
        if ((io->rd32(io->cc, rcg) & (1u << 31)) == 0u) {
            ok = 1;
            break;
        }
        io->delay_us(2u);
    }
    if (ok) {
        if (clear_mnd) {
            io->wr32(io->cc, rcg + 0x08u, 0u);
            io->wr32(io->cc, rcg + 0x0cu, 0u);
            io->wr32(io->cc, rcg + 0x10u, 0u);
        }
        io->wr32(io->cc, rcg + 0x04u, (io->rd32(io->cc, rcg + 0x04u) & ~cfg_mask) | (cfg & cfg_mask));
        io->wr32(io->cc, rcg, io->rd32(io->cc, rcg) | 1u);
        if (io->barrier != 0) {
            io->barrier();
        }
        ok = 0;
        for (i = 0u; i < 500u; ++i) {
            if ((io->rd32(io->cc, rcg) & 1u) == 0u) {
                ok = 1;
                break;
            }
            io->delay_us(2u);
        }
    }
    io->wr32(io->cc, rcg, io->rd32(io->cc, rcg) & ~2u);
    if (io->barrier != 0) {
        io->barrier();
    }
    return ok;
}

static inline int a740_d10_dispcc_cbcr_set(const A740_D10_DSI_IO *io, uint32_t reg,
                                           int on, int skip_halt)
{
    uint32_t cur, i;
    if (io == 0 || io->cc == 0) {
        return 0;
    }
    cur = io->rd32(io->cc, reg);
    if (cur == 0xffffffffu) {
        return 0;
    }
    io->wr32(io->cc, reg, on ? (cur | 1u) : (cur & ~1u));
    if (io->barrier != 0) {
        io->barrier();
    }
    if (skip_halt || ((cur & 2u) != 0u && on)) {
        return 1;
    }
    for (i = 0u; i < 500u; ++i) {
        int off = (io->rd32(io->cc, reg) & (1u << 31)) != 0u;
        if (off != (on ? 1 : 0)) {
            return 1;
        }
        io->delay_us(2u);
    }
    return 0;
}

/* Port of PadDpuPower.cpp opd2404_dpu_dsi_power_on (minus panel DCS On; our
 * KMD does not own panel reset/DCS init and keeps DDIC state across S0ix). */
static inline int a740_d10_dsi_power_on(const A740_D10_DSI_SNAPSHOT *s,
                                        const A740_D10_DSI_IO *io,
                                        int enable_video,
                                        const uint32_t pclk_cfg[2],
                                        const uint32_t byte_cfg[2],
                                        const uint32_t byte_div[2],
                                        uint32_t *out_pll_status)
{
    uint32_t pll_st = 0u;
    int ok, link_ok;
    if (s == 0 || io == 0 || pclk_cfg == 0 || byte_cfg == 0 || byte_div == 0 ||
        io->cc == 0 || io->dsi[0] == 0 || io->dsi[1] == 0 ||
        io->phy[0] == 0 || io->phy[1] == 0) {
        return 0;
    }
    a740_d10_dsi_reset_phys(io);
    ok = a740_d10_dsi_enable_one_phy(s, 0u, io) &&
         a740_d10_dsi_enable_one_phy(s, 1u, io);
    if (!ok) {
        return 0;
    }
    a740_d10_dsi_init_hosts(s, io, enable_video);
    if (!a740_d10_dispcc_rcg_set(io, A740_CC_ESC0_RCG, 0u, 0) ||
        !a740_d10_dispcc_rcg_set(io, A740_CC_ESC1_RCG, 0u, 0) ||
        !a740_d10_dispcc_cbcr_set(io, A740_CC_ESC0_CBCR, 1, 0) ||
        !a740_d10_dispcc_cbcr_set(io, A740_CC_ESC1_CBCR, 1, 0)) {
        return 0;
    }
    ok = a740_d10_dsi_enable_shared_pll0(s, io, &pll_st);
    if (!ok) {
        io->delay_us(500u);
        ok = a740_d10_dsi_enable_shared_pll0(s, io, &pll_st);
    }
    if (out_pll_status != 0) {
        *out_pll_status = pll_st;
    }
    if (!ok) {
        return 0;
    }
    io->delay_us(20u);
    link_ok = a740_d10_dispcc_rcg_set(io, A740_CC_PCLK0_RCG, pclk_cfg[0], 1) &&
              a740_d10_dispcc_rcg_set(io, A740_CC_PCLK1_RCG, pclk_cfg[1], 1) &&
              a740_d10_dispcc_rcg_set(io, A740_CC_BYTE0_RCG, byte_cfg[0], 0) &&
              a740_d10_dispcc_rcg_set(io, A740_CC_BYTE1_RCG, byte_cfg[1], 0);
    io->wr32(io->cc, A740_CC_BYTE0_DIV, byte_div[0]);
    io->wr32(io->cc, A740_CC_BYTE1_DIV, byte_div[1]);
    if (io->barrier != 0) {
        io->barrier();
    }
    link_ok = link_ok &&
              a740_d10_dispcc_cbcr_set(io, A740_CC_BYTE0_CBCR, 1, 0) &&
              a740_d10_dispcc_cbcr_set(io, A740_CC_BYTE0_INTF_CBCR, 1, 0) &&
              a740_d10_dispcc_cbcr_set(io, A740_CC_PCLK0_CBCR, 1, 0) &&
              a740_d10_dispcc_cbcr_set(io, A740_CC_BYTE1_CBCR, 1, 0) &&
              a740_d10_dispcc_cbcr_set(io, A740_CC_BYTE1_INTF_CBCR, 1, 0) &&
              a740_d10_dispcc_cbcr_set(io, A740_CC_PCLK1_CBCR, 1, 0);
    if (!link_ok) {
        return 0;
    }
    {
        uint32_t i;
        for (i = 0u; i < 2u; ++i) {
            io->wr32(io->phy[i], A740_DSI_CMN_RBUF_CTRL, 0x00u);
            io->delay_us(1u);
            io->wr32(io->phy[i], A740_DSI_CMN_RBUF_CTRL, 0x01u);
        }
    }
    a740_d10_dsi_soft_reset_hosts(io);
    return 1;
}

#endif /* _DISP_DPU10_BRINGUP_H_ */