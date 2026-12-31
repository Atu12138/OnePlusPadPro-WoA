/*
 * disp_mpo.c - Mainline-Aligned SM8550 DPU 9.0 Multi-Plane Overlay (MPO3)
 *              & Dual-LM Source-Split Planner + Register Commit Engine
 *
 * 100% freestanding pure C: compiles identically under MSVC ARM64 KMD (/kernel /W3)
 * and host clang (-Wall -Wextra -Werror -fsanitize=address,undefined).
 */
#include "disp_mpo.h"
#include "disp_cursor.h"
#ifdef _KERNEL_MODE
#include <ntddk.h>
#endif
#include "dp_hw_core.h"

void a740_mpo_fit_primary_ex(A740_MPO_PLANE_IN *p, uint32_t W, uint32_t H, uint32_t stretch_fill)
{
    /* A full-screen independent RGB flip may already have a panel-sized
     * destination, even though its full source is a smaller game mode.
     * Leave application video, cropped windows and multi-plane layouts alone. */
    if (!stretch_fill && !p->alpha_blend && p->format != A740_MPO_FMT_NV12 &&
        p->src_l == 0 && p->src_t == 0 && p->src_r == (int32_t)p->surf_w && p->src_b == (int32_t)p->surf_h &&
        p->dst_l == 0 && p->dst_t == 0 && p->dst_r == (int32_t)W && p->dst_b == (int32_t)H &&
        (p->surf_w != W || p->surf_h != H)) {
        A740_VIEWPORT v = a740_viewport(p->surf_w, p->surf_h, W, H, A740_ROT_IDENTITY);
        p->dst_l = (int32_t)v.x;
        p->dst_t = (int32_t)v.y;
        p->dst_r = (int32_t)(v.x + v.w);
        p->dst_b = (int32_t)(v.y + v.h);
    }
}

void a740_mpo_fit_primary(A740_MPO_PLANE_IN *p, uint32_t W, uint32_t H)
{
    a740_mpo_fit_primary_ex(p, W, H, 0u);
}

static int32_t mpo_edge(int32_t pos, uint32_t size, uint32_t start, uint32_t extent)
{
    uint32_t edge = pos < 0 ? 0u : (uint32_t)pos;
    if (edge > size) edge = size;
    return (int32_t)(start + (uint64_t)edge * extent / size);
}

/* WDDM destinations and clips are half-open rectangles in the same
 * pre-rotated desktop coordinate space as the composed pointer. */
int a740_mpo_map_to_panel_ex(A740_MPO_PLANE_IN *p, uint32_t sw, uint32_t sh,
                             uint32_t pw, uint32_t ph, uint32_t stretch_fill)
{
    if (!p || sw < 2 || sh < 2 || pw < 2 || ph < 2 ||
        p->dst_l < 0 || p->dst_t < 0 || p->dst_r <= p->dst_l || p->dst_b <= p->dst_t ||
        (uint32_t)p->dst_r > sw || (uint32_t)p->dst_b > sh) return 0;
    A740_VIEWPORT v = a740_viewport_ex(sw, sh, pw, ph, A740_ROT_IDENTITY, stretch_fill);
    p->dst_l = mpo_edge(p->dst_l, sw, v.x, v.w);
    p->dst_r = mpo_edge(p->dst_r, sw, v.x, v.w);
    p->dst_t = mpo_edge(p->dst_t, sh, v.y, v.h);
    p->dst_b = mpo_edge(p->dst_b, sh, v.y, v.h);
    if (p->has_clip_rect) {
        p->clip_l = mpo_edge(p->clip_l, sw, v.x, v.w);
        p->clip_r = mpo_edge(p->clip_r, sw, v.x, v.w);
        p->clip_t = mpo_edge(p->clip_t, sh, v.y, v.h);
        p->clip_b = mpo_edge(p->clip_b, sh, v.y, v.h);
        if (p->clip_l >= p->clip_r || p->clip_t >= p->clip_b) return 0;
    }
    return p->dst_l < p->dst_r && p->dst_t < p->dst_b;
}

int a740_mpo_map_to_panel(A740_MPO_PLANE_IN *p, uint32_t sw, uint32_t sh,
                          uint32_t pw, uint32_t ph)
{
    return a740_mpo_map_to_panel_ex(p, sw, sh, pw, ph, 0u);
}

/* ============================================================================
 * Static SM8550 DPU 9.0 Pipe Descriptor Table (dpu_9_0_sm8550.h + dpu_hw_ctl.c)
 * Strictly excludes VIG2 (0x8000) & VIG3 (0xA000) owned by DP Target 1.
 * ========================================================================== */
typedef struct _DPU9_PIPE_DESC {
    uint8_t  pipe_id;
    uint8_t  is_vig;
    uint8_t  ctl_reg_idx;    /* 0=CTL_LAYER, 2=EXT2, 4=EXT4 */
    uint8_t  ctl_shift;
    uint8_t  ctl_ext_shift;  /* Valid when ctl_reg_idx == 0 */
    uint8_t  fetch_bit;
    uint32_t sspp_off;
    uint32_t flush_bit;
} DPU9_PIPE_DESC;

static const DPU9_PIPE_DESC k_Dpu9Pipes[A740_PIPE_COUNT] = {
    /* Pair 0: VIG0 + VIG1 (RGB + NV12 CSC10 + QSEED4 scaling) */
    { A740_PIPE_VIG0, 1U, 0U,  0U,  0U, 16U, DPU9_MPO_SSPP_VIG0_OFF, DPU9_MPO_FLUSH_VIG0 },
    { A740_PIPE_VIG1, 1U, 0U,  3U,  2U, 17U, DPU9_MPO_SSPP_VIG1_OFF, DPU9_MPO_FLUSH_VIG1 },
    /* Pair 1: DMA0 + DMA1 (1:1 RGB/BGRA/RGBA + Alpha) */
    { A740_PIPE_DMA0, 0U, 0U, 18U, 16U,  0U, DPU9_MPO_SSPP_DMA0_OFF, DPU9_MPO_FLUSH_DMA0 },
    { A740_PIPE_DMA1, 0U, 0U, 21U, 18U,  1U, DPU9_MPO_SSPP_DMA1_OFF, DPU9_MPO_FLUSH_DMA1 },
    /* Pair 2: DMA2 + DMA3 (1:1 RGB/BGRA/RGBA + Alpha) */
    { A740_PIPE_DMA2, 0U, 2U,  0U,  0U,  2U, DPU9_MPO_SSPP_DMA2_OFF, DPU9_MPO_FLUSH_DMA2 },
    { A740_PIPE_DMA3, 0U, 2U,  4U,  0U,  3U, DPU9_MPO_SSPP_DMA3_OFF, DPU9_MPO_FLUSH_DMA3 },
    /* Pair 3: DMA4 + DMA5 (1:1 RGB/BGRA/RGBA + Alpha, CTL_LAYER_EXT4 on DPU >= 9.0) */
    { A740_PIPE_DMA4, 0U, 4U,  0U,  0U,  4U, DPU9_MPO_SSPP_DMA4_OFF, DPU9_MPO_FLUSH_DMA4 },
    { A740_PIPE_DMA5, 0U, 4U,  4U,  0U,  5U, DPU9_MPO_SSPP_DMA5_OFF, DPU9_MPO_FLUSH_DMA5 },
};

/* ============================================================================
 * 10-bit CSC Matrices (mainline dpu_hw_util.c: dpu_csc10_YUV2RGB_601L + 709L/709F)
 * ========================================================================== */
typedef struct _DPU9_CSC10_CFG {
    uint32_t mv[9];      /* S15.16 -> shifted right by 7 to S4.9 in hw */
    uint32_t pre_bv[3];  /* 10-bit signed pre-bias */
    uint32_t post_bv[3]; /* 10-bit signed post-bias */
    uint32_t pre_lv[6];  /* 10-bit unsigned pre-clamp [min, max] x 3 */
    uint32_t post_lv[6]; /* 10-bit unsigned post-clamp [min, max] x 3 */
} DPU9_CSC10_CFG;

static const DPU9_CSC10_CFG k_Csc10_601L = {
    {
        0x00012A00U, 0x00000000U, 0x00019880U,
        0x00012A00U, 0xFFFF9B80U, 0xFFFF3000U,
        0x00012A00U, 0x00020480U, 0x00000000U,
    },
    { 0xFFC0U, 0xFE00U, 0xFE00U },
    { 0x0000U, 0x0000U, 0x0000U },
    { 0x0040U, 0x03ACU, 0x0040U, 0x03C0U, 0x0040U, 0x03C0U },
    { 0x0000U, 0x03FFU, 0x0000U, 0x03FFU, 0x0000U, 0x03FFU },
};

static const DPU9_CSC10_CFG k_Csc10_709L = {
    {
        0x00012A00U, 0x00000000U, 0x0001CB00U,
        0x00012A00U, 0xFFFFC980U, 0xFFFF7780U,
        0x00012A00U, 0x00021D00U, 0x00000000U,
    },
    { 0xFFC0U, 0xFE00U, 0xFE00U },
    { 0x0000U, 0x0000U, 0x0000U },
    { 0x0040U, 0x03ACU, 0x0040U, 0x03C0U, 0x0040U, 0x03C0U },
    { 0x0000U, 0x03FFU, 0x0000U, 0x03FFU, 0x0000U, 0x03FFU },
};

static const DPU9_CSC10_CFG k_Csc10_709F = {
    {
        0x00010000U, 0x00000000U, 0x00019300U,
        0x00010000U, 0xFFFFD000U, 0xFFFF8800U,
        0x00010000U, 0x0001DB00U, 0x00000000U,
    },
    { 0x0000U, 0xFE00U, 0xFE00U },
    { 0x0000U, 0x0000U, 0x0000U },
    { 0x0000U, 0x03FFU, 0x0000U, 0x03FFU, 0x0000U, 0x03FFU },
    { 0x0000U, 0x03FFU, 0x0000U, 0x03FFU, 0x0000U, 0x03FFU },
};

/* BT.2020 YCbCr -> RGB CSC10 (PadDpuPlanes.h:136-144 k2020[0] limited, k2020[1] full,
 * stored S4.9 * 128 like the 601/709 tables above; same bias/clamp as their range peers). */
static const DPU9_CSC10_CFG k_Csc10_2020L = {
    {
        0x00012A00U, 0x00000000U, 0x0001AE00U,
        0x00012A00U, 0xFFFFD000U, 0xFFFF5980U,
        0x00012A00U, 0x00022480U, 0x00000000U,
    },
    { 0xFFC0U, 0xFE00U, 0xFE00U },
    { 0x0000U, 0x0000U, 0x0000U },
    { 0x0040U, 0x03ACU, 0x0040U, 0x03C0U, 0x0040U, 0x03C0U },
    { 0x0000U, 0x03FFU, 0x0000U, 0x03FFU, 0x0000U, 0x03FFU },
};

static const DPU9_CSC10_CFG k_Csc10_2020F = {
    {
        0x00010000U, 0x00000000U, 0x00017980U,
        0x00010000U, 0xFFFFD600U, 0xFFFF6D80U,
        0x00010000U, 0x0001E180U, 0x00000000U,
    },
    { 0x0000U, 0xFE00U, 0xFE00U },
    { 0x0000U, 0x0000U, 0x0000U },
    { 0x0000U, 0x03FFU, 0x0000U, 0x03FFU, 0x0000U, 0x03FFU },
    { 0x0000U, 0x03FFU, 0x0000U, 0x03FFU, 0x0000U, 0x03FFU },
};

/* ============================================================================
 * Portable Helpers
 * ========================================================================== */
static void mpo_zero_mem(void *p, size_t n)
{
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0; i < n; i++) {
        b[i] = 0U;
    }
}

static uint32_t mpo_rd32(const A740_MPO_HW_IO *io, uint32_t off)
{
    if (io && io->rd32) {
        return io->rd32(io->ctx, off);
    }
    return 0U;
}

static void mpo_wr32(const A740_MPO_HW_IO *io, uint32_t off, uint32_t val)
{
    if (io && io->wr32) {
        io->wr32(io->ctx, off, val);
    }
}

int a740_mpo_is_yuv_format(uint32_t d3d_fmt)
{
    return (d3d_fmt == A740_MPO_FMT_NV12 || d3d_fmt == A740_MPO_FMT_P010) ? 1 : 0;
}

int a740_mpo_is_supported_format(uint32_t d3d_fmt)
{
    switch (d3d_fmt) {
    case A740_MPO_FMT_UNKNOWN:
    case A740_MPO_FMT_A8R8G8B8:
    case A740_MPO_FMT_X8R8G8B8:
    case A740_MPO_FMT_A2B10G10R10:
    case A740_MPO_FMT_A8B8G8R8:
    case A740_MPO_FMT_X8B8G8R8:
    case A740_MPO_FMT_A16B16G16R16F:
    case A740_MPO_FMT_NV12:
    case A740_MPO_FMT_P010:
        return 1;
    default:
        return 0;
    }
}

static int mpo_format_has_alpha(uint32_t d3d_fmt)
{
    return (d3d_fmt == A740_MPO_FMT_A8R8G8B8 ||
            d3d_fmt == A740_MPO_FMT_A2B10G10R10 ||
            d3d_fmt == A740_MPO_FMT_A8B8G8R8 ||
            d3d_fmt == A740_MPO_FMT_A16B16G16R16F ||
            d3d_fmt == A740_MPO_FMT_UNKNOWN) ? 1 : 0;
}

static uint32_t mpo_format_unpack(uint32_t d3d_fmt)
{
    if (d3d_fmt == A740_MPO_FMT_NV12 || d3d_fmt == A740_MPO_FMT_P010) {
        return DPU9_MPO_UNPACK_NV12;
    }
    if (d3d_fmt == A740_MPO_FMT_A2B10G10R10 ||
        d3d_fmt == A740_MPO_FMT_A16B16G16R16F ||
        d3d_fmt == A740_MPO_FMT_A8B8G8R8 || d3d_fmt == A740_MPO_FMT_X8B8G8R8) {
        return DPU9_MPO_UNPACK_RGBA;
    }
    return DPU9_MPO_UNPACK_BGRA;
}

/* Exact WDK D3DDDI_COLOR_SPACE_TYPE transfer classification (verified against
 * d3dukmdt.h). cs=0 (RGB_FULL_G22_NONE_P709) is treated as native sRGB/Sdr so
 * the classic SDR desktop stays UCSC bypass (0).  Other G22 tags (studio 709,
 * P2020, YUV G22) use Gamma22 -> +0x700 = 0x212. */
typedef enum _MPO_TRANSFER {
    MPO_XFER_SDR = 0,
    MPO_XFER_GAMMA22,
    MPO_XFER_LINEAR,
    MPO_XFER_PQ,
    MPO_XFER_HLG
} MPO_TRANSFER;

static uint8_t mpo_cs_to_transfer(uint32_t cs)
{
    switch (cs) {
    case A740_CS_RGB_FULL_G22_P709:
        return (uint8_t)MPO_XFER_SDR;
    case A740_CS_RGB_STUDIO_G22_P709:
    case A740_CS_RGB_STUDIO_G22_P2020:
    case A740_CS_RGB_FULL_G22_NONE_P2020:
    case A740_CS_YCBCR_STUDIO_P601:
    case A740_CS_YCBCR_FULL_P601:
    case A740_CS_YCBCR_STUDIO_P709:
    case A740_CS_YCBCR_FULL_P709:
    case A740_CS_YCBCR_STUDIO_P2020:
    case A740_CS_YCBCR_FULL_P2020:
    case A740_CS_YCBCR_STUDIO_G22_TOPLEFT_P2020:
        return (uint8_t)MPO_XFER_GAMMA22;
    case A740_CS_RGB_FULL_G10_P709:
        return (uint8_t)MPO_XFER_LINEAR;
    case A740_CS_RGB_FULL_G2084_NONE_P2020:
    case A740_CS_RGB_STUDIO_G2084_NONE_P2020:
    case A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020:
    case A740_CS_YCBCR_STUDIO_G2084_TOPLEFT_P2020:
        return (uint8_t)MPO_XFER_PQ;
    case A740_CS_YCBCR_STUDIO_GHLG_TOPLEFT_P2020:
    case A740_CS_YCBCR_FULL_GHLG_TOPLEFT_P2020:
        return (uint8_t)MPO_XFER_HLG;
    default:
        return (uint8_t)MPO_XFER_SDR;
    }
}

/* SM8650 SSPP_UCSC (+0x700 REC0), port of sde_hw_color_proc_v4.c ucscOpMode()
 * with destination = Sdr (internal panel). */
static uint32_t mpo_ucsc_op_mode(uint8_t tr)
{
    uint32_t v = 0U;
    if (tr == (uint8_t)MPO_XFER_SDR) {
        return 0U;
    }
    if (tr != (uint8_t)MPO_XFER_LINEAR) {
        v |= (1U << 1); /* UCSC_IGC_EN */
        if (tr == (uint8_t)MPO_XFER_GAMMA22) {
            v |= (1U << 9);
        } else if (tr == (uint8_t)MPO_XFER_HLG) {
            v |= (1U << 8) | (1U << 9);
        } else if (tr == (uint8_t)MPO_XFER_PQ) {
            v |= (1U << 10);
        }
    }
    v |= (1U << 4); /* UCSC_GC_EN (dst Sdr != Linear) */
    return v;
}

/* SM8650 SSPP_FP16 (+0x200 REC0), port of fp16OpMode() with dst = Sdr. */
static uint32_t mpo_fp16_op_mode(uint8_t tr)
{
    return (tr == (uint8_t)MPO_XFER_LINEAR) ? (1U << 4) : 0U;
}

/* Extended admission covering DPU10 10-bit/FP16/P010/HDR color spaces.
 * DPU9 callers keep the legacy numeric gate below so their behavior is 100%
 * unchanged. */
int a740_mpo_is_supported_colorspace(uint32_t d3d_fmt, uint32_t cs)
{
    if (a740_mpo_is_yuv_format(d3d_fmt)) {
        if (d3d_fmt == A740_MPO_FMT_P010) {
            switch (cs) {
            case A740_CS_YCBCR_STUDIO_P709:
            case A740_CS_YCBCR_FULL_P709:
            case A740_CS_YCBCR_STUDIO_P2020:
            case A740_CS_YCBCR_FULL_P2020:
            case A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020:
            case A740_CS_YCBCR_STUDIO_G22_TOPLEFT_P2020:
            case A740_CS_YCBCR_STUDIO_G2084_TOPLEFT_P2020:
            case A740_CS_YCBCR_STUDIO_GHLG_TOPLEFT_P2020:
            case A740_CS_YCBCR_FULL_GHLG_TOPLEFT_P2020:
                return 1;
            default:
                return 0;
            }
        }
        switch (cs) {
        case A740_CS_YCBCR_STUDIO_P601:
        case A740_CS_YCBCR_FULL_P601:
        case A740_CS_YCBCR_STUDIO_P709:
        case A740_CS_YCBCR_FULL_P709:
        case A740_CS_YCBCR_STUDIO_P2020:
        case A740_CS_YCBCR_FULL_P2020:
        case A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020:
        case A740_CS_YCBCR_STUDIO_G22_TOPLEFT_P2020:
        case A740_CS_YCBCR_STUDIO_G2084_TOPLEFT_P2020:
        case A740_CS_YCBCR_STUDIO_GHLG_TOPLEFT_P2020:
        case A740_CS_YCBCR_FULL_GHLG_TOPLEFT_P2020:
            return 1;
        default:
            return 0;
        }
    }
    switch (d3d_fmt) {
    case A740_MPO_FMT_A8R8G8B8:
    case A740_MPO_FMT_X8R8G8B8:
    case A740_MPO_FMT_A8B8G8R8:
    case A740_MPO_FMT_X8B8G8R8:
        /* 8-bit RGB: only SDR G22 transfer (no UCSC/PQ/scRGB). */
        return (cs == A740_CS_RGB_FULL_G22_P709 ||
                cs == A740_CS_RGB_STUDIO_G22_P709 ||
                cs == A740_CS_RGB_STUDIO_G22_P2020 ||
                cs == A740_CS_RGB_FULL_G22_NONE_P2020) ? 1 : 0;
    case A740_MPO_FMT_A2B10G10R10:
        return (cs == A740_CS_RGB_FULL_G22_P709 ||
                cs == A740_CS_RGB_FULL_G10_P709 ||
                cs == A740_CS_RGB_STUDIO_G22_P709 ||
                cs == A740_CS_RGB_STUDIO_G22_P2020 ||
                cs == A740_CS_RGB_FULL_G2084_NONE_P2020 ||
                cs == A740_CS_RGB_STUDIO_G2084_NONE_P2020 ||
                cs == A740_CS_RGB_FULL_G22_NONE_P2020) ? 1 : 0;
    case A740_MPO_FMT_A16B16G16R16F:
        /* FP16: only SDR G22 or linear scRGB G10 (no PQ/HLG via UCSC on DPU10). */
        return (cs == A740_CS_RGB_FULL_G22_P709 ||
                cs == A740_CS_RGB_FULL_G10_P709 ||
                cs == A740_CS_RGB_STUDIO_G22_P709 ||
                cs == A740_CS_RGB_STUDIO_G22_P2020 ||
                cs == A740_CS_RGB_FULL_G22_NONE_P2020) ? 1 : 0;
    default:
        return 0;
    }
}

/* v1.2.6.1: single-plane DPU10 UCSC op mode for a raw WDK color space. SDR (cs=0)
 * returns 0 so the classic SDR desktop stays UCSC bypass. */
uint32_t a740_mpo_ucsc_op_mode_for_cs(uint32_t cs)
{
    return mpo_ucsc_op_mode(mpo_cs_to_transfer(cs));
}

/* Legacy DPU9 admission (numeric values kept byte-identical to v1.2.4.0:
 * the old header mislabeled 1 as RGB studio and 14/22 as YCbCr modes). */
static int mpo_dpu9_format_admitted(uint32_t d3d_fmt)
{
    return (d3d_fmt == A740_MPO_FMT_UNKNOWN ||
            d3d_fmt == A740_MPO_FMT_A8R8G8B8 ||
            d3d_fmt == A740_MPO_FMT_X8R8G8B8 ||
            d3d_fmt == A740_MPO_FMT_A2B10G10R10 ||
            d3d_fmt == A740_MPO_FMT_A8B8G8R8 ||
            d3d_fmt == A740_MPO_FMT_X8B8G8R8 ||
            d3d_fmt == A740_MPO_FMT_NV12) ? 1 : 0;
}

static int mpo_dpu9_colorspace_admitted(uint32_t d3d_fmt, uint32_t cs)
{
    if (d3d_fmt == A740_MPO_FMT_NV12) {
        return (cs == 6U || cs == 7U || cs == 8U || cs == 9U ||
                cs == 14U || cs == 22U) ? 1 : 0;
    }
    return (cs == 0U || cs == 1U) ? 1 : 0;
}

static uint8_t mpo_select_csc_mode(uint32_t cs)
{
    switch (cs) {
    case A740_CS_YCBCR_STUDIO_P601:
        return (uint8_t)A740_CSC_601L;
    case A740_CS_YCBCR_FULL_P709:
    case A740_CS_YCBCR_FULL_P601:
    case 22U: /* legacy A740_CS_YCBCR_FULL_G22_NONE numeric value */
        return (uint8_t)A740_CSC_709F;
    case A740_CS_YCBCR_STUDIO_P709:
    case 14U: /* legacy A740_CS_YCBCR_STUDIO_TL_P709 numeric value */
    default:
        return (uint8_t)A740_CSC_709L;
    }
}

/* DPU10 BT.601/709/2020 limited/full CSC selection (exact WDK enum values). */
static uint8_t mpo_select_csc_mode_d10(uint32_t cs)
{
    switch (cs) {
    case A740_CS_YCBCR_STUDIO_P601:
        return (uint8_t)A740_CSC_601L;
    case A740_CS_YCBCR_FULL_P601:
        return (uint8_t)A740_CSC_709F;
    case A740_CS_YCBCR_STUDIO_P709:
        return (uint8_t)A740_CSC_709L;
    case A740_CS_YCBCR_FULL_P709:
        return (uint8_t)A740_CSC_709F;
    case A740_CS_YCBCR_STUDIO_P2020:
    case A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020:
    case A740_CS_YCBCR_STUDIO_G22_TOPLEFT_P2020:
    case A740_CS_YCBCR_STUDIO_G2084_TOPLEFT_P2020:
    case A740_CS_YCBCR_STUDIO_GHLG_TOPLEFT_P2020:
        return (uint8_t)A740_CSC_2020L;
    case A740_CS_YCBCR_FULL_P2020:
    case A740_CS_YCBCR_FULL_GHLG_TOPLEFT_P2020:
        return (uint8_t)A740_CSC_2020F;
    default:
        return (uint8_t)A740_CSC_709L;
    }
}

/* Stage an SSPP at DPU_STAGE_{stage_idx} (stage_idx 0..3 -> hw mix = stage_idx + 2)
 * matching mainline dpu_hw_ctl.c:dpu_hw_ctl_setup_blendstage(). */
static void mpo_ctl_stage_pipe(uint32_t ctl_layer[5], uint8_t pipe_id, uint8_t stage_idx)
{
    const DPU9_PIPE_DESC *pd = &k_Dpu9Pipes[pipe_id];
    uint32_t mix = (uint32_t)(stage_idx + 2U) & 0x7U;     /* DPU_STAGE_0(1)+1 = 2 .. STAGE_3(4)+1 = 5 */
    uint32_t mix_ext = (uint32_t)(stage_idx + 2U) & 0xFU;

    if (pd->ctl_reg_idx == 0U) {
        ctl_layer[0] |= (mix << pd->ctl_shift);
    } else if (pd->ctl_reg_idx < 5U) {
        ctl_layer[pd->ctl_reg_idx] |= (mix_ext << pd->ctl_shift);
    }
}

/* SM8550 QSEED4 0x3002 (QSEED3_V1_8_LITE), libqseed3 sep1DLUTs row 0. */
static const uint32_t k_Qseed4RgbUpscaleLut[33] = {
    0x00000000U, 0xFE000200U, 0xFC000400U,
    0xFAFF0700U, 0xF9FE0AFFU, 0xF8FC0DFFU,
    0xF6FB10FFU, 0xF6F913FEU, 0xF4F717FEU,
    0xF2F51BFEU, 0xF2F21FFDU, 0xF1EF23FDU,
    0xF1EC27FCU, 0xF0E92CFBU, 0xEFE630FBU,
    0xEFE235FAU, 0xEEDE3AFAU, 0xEEDA3FF9U,
    0xEED644F8U, 0xEDD249F8U, 0xEECD4EF7U,
    0xEDC953F7U, 0xEDC459F6U, 0xEEBF5EF5U,
    0xEDBB64F4U, 0xEDB56AF4U, 0xEEB06FF3U,
    0xEEAB74F3U, 0xEEA67AF2U, 0xEEA180F1U,
    0xEF9B85F1U, 0xEF968BF0U, 0xF09090F0U
};

#define QS_ONE  2097152LL
#define QS_BIAS 16384LL

typedef struct _MPO_QSEED_AXIS {
    uint32_t init_phase, preload, request;
    uint32_t fetch_before, fetch_after;
} MPO_QSEED_AXIS;

typedef struct _MPO_RGB_SCALE {
    uint32_t step_x, step_y;
    MPO_QSEED_AXIS x[2], y;
} MPO_RGB_SCALE;

/* Match ASR for negative Q21 numerators. All divisors here are positive. */
static int64_t mpo_floor_div(int64_t n, int64_t d)
{
    return n / d - (n % d < 0);
}

static int mpo_qseed_axis(MPO_QSEED_AXIS *axis, int horizontal, uint32_t step,
                          uint32_t src_offset, uint32_t dst_offset,
                          uint32_t src_span, uint32_t dst_span, uint32_t total_src)
{
    int64_t phase = mpo_floor_div((int64_t)step - QS_ONE, 2) + QS_BIAS
                  + (int64_t)dst_offset * step - (int64_t)src_offset * QS_ONE;
    int64_t end_phase = phase + (int64_t)(dst_span - 1U) * step
                      - (int64_t)(src_span - 1U) * QS_ONE;
    int64_t radius = horizontal ? 5 : 1;
    int64_t need_before = radius - mpo_floor_div(phase, QS_ONE);
    int64_t need_after = radius + 1 + mpo_floor_div(end_phase, QS_ONE);
    /* Offsets are relative to the validated, clipped SrcRect. Only the
     * internal seam can have pixels available beyond a nominal SSPP edge. */
    int64_t avail_after = (int64_t)total_src - src_offset - src_span;
    int64_t before = need_before < src_offset ? need_before : src_offset;
    int64_t after = need_after < avail_after ? need_after : avail_after;
    int64_t request = src_span + before + after;
    int64_t preload = (horizontal ? 12 : 4) + before - need_before;

    if (need_before < 0 || need_after < 0 || before < 0 || before > 127 ||
        after < 0 || after > 127 || preload < 0 || preload > 127 ||
        request < 2 || request > 65535) return 0;

    axis->init_phase = (uint32_t)phase & 0x1FFFFFU;
    axis->preload = (uint32_t)preload;
    axis->request = (uint32_t)request;
    axis->fetch_before = (uint32_t)before;
    axis->fetch_after = (uint32_t)after;
    return 1;
}

/* Validate both halves together, including for CheckMPO3 without an output
 * plan. The right pipe continues the same truncated step as the left. */
static int mpo_rgb_upscale(MPO_RGB_SCALE *scale, uint32_t sw, uint32_t sh,
                           uint32_t dw, uint32_t dh, uint32_t left_sw, uint32_t left_dw)
{
    scale->step_x = (uint32_t)(((uint64_t)sw << 21) / dw);
    scale->step_y = (uint32_t)(((uint64_t)sh << 21) / dh);
    return scale->step_x <= QS_ONE && scale->step_y <= QS_ONE &&
           mpo_qseed_axis(&scale->y, 0, scale->step_y, 0, 0, sh, dh, sh) &&
           mpo_qseed_axis(&scale->x[0], 1, scale->step_x, 0, 0, left_sw, left_dw, sw) &&
           (left_dw == dw ||
            mpo_qseed_axis(&scale->x[1], 1, scale->step_x, left_sw, left_dw,
                           sw - left_sw, dw - left_dw, sw));
}

static void mpo_set_rgb_upscale(A740_MPO_HW_PIPE *hp, const MPO_RGB_SCALE *scale)
{
    const MPO_QSEED_AXIS *x = &scale->x[hp->pipe_id];
    const MPO_QSEED_AXIS *y = &scale->y;
    uint32_t lr = (x->fetch_after << 24) | (x->fetch_before << 8);
    uint32_t req = (y->request << 16) | x->request;
    uint32_t preload = (y->preload << 8) | x->preload;

    hp->pe_c0_lr = hp->pe_c1c2_lr = hp->pe_c3_lr = lr;
    hp->pe_c0_req = hp->pe_c1c2_req = hp->pe_c3_req = req;
    hp->qseed_src_y_wh = hp->src_uv_wh = req;
    hp->phase_step_yh = hp->phase_step_uh = scale->step_x;
    hp->phase_step_yv = hp->phase_step_uv = scale->step_y;
    hp->phase_init_yh = hp->phase_init_uh = x->init_phase;
    hp->phase_init_yv = hp->phase_init_uv = y->init_phase;
    hp->qseed_preload = preload | (preload << 16);
    hp->qseed_dir_weight = 0xD9U;
    hp->qseed_lut_required = 1U;
    hp->qseed_lut_idx = 0U;

    /* Edge-directed 2D (filter 0), directional interpolation and RGB DE.
     * Boost Detail Enhancer gently for >= 1.8x upscales (e.g. stretched 1080p
     * vertical 1.88x or 720p) to preserve crisp UI text without ringing. */
    uint32_t min_step = scale->step_x < scale->step_y ? scale->step_x : scale->step_y;
    int strong_up = (min_step <= 1165084U); /* <= 2^21 / 1.80 */
    hp->qseed_de_enabled = 1U;
    hp->qseed_op_mode |= (1U << 31) | (1U << 8) | (1U << 4) | 1U;
    hp->qseed_de_sharpen     = strong_up ? 0x00100010U : 0x000C000CU;
    hp->qseed_de_sharpen_ctl = 0x00F48600U;
    hp->qseed_de_shape_ctl   = 0x03FF0000U;
    hp->qseed_de_threshold   = strong_up ? 0x02000020U : 0x02000028U;
    hp->qseed_de_adjust_a    = 0x3F800066U;
    hp->qseed_de_adjust_b    = 0x02004000U;
    hp->qseed_de_adjust_c    = 0x3FE00000U;
}

static void mpo_fill_hw_pipe(
    A740_MPO_HW_PIPE *hp,
    uint8_t pipe_id,
    uint8_t stage_idx,
    uint8_t layer_index,
    uint32_t format,
    uint32_t alpha_en,
    uint8_t csc_mode,
    uint8_t is_ubwc,
    uint32_t ubwc_hbb,
    uint32_t src_x, uint32_t src_y, uint32_t src_w, uint32_t src_h,
    uint32_t src_img_w, uint32_t src_img_h,
    uint32_t out_x, uint32_t out_y, uint32_t out_w, uint32_t out_h,
    uint32_t src0_addr, uint32_t src1_addr, uint32_t src2_addr,
    uint32_t ystride0, uint32_t ystride1,
    const MPO_RGB_SCALE *rgb_scale
)
{
    const DPU9_PIPE_DESC *pd = &k_Dpu9Pipes[pipe_id];
    uint8_t is_yuv = (uint8_t)a740_mpo_is_yuv_format(format);
    uint8_t scaled = (uint8_t)((rgb_scale || src_w != out_w || src_h != out_h) ? 1U : 0U);
    uint8_t scaler_en = (uint8_t)((pd->is_vig && (scaled || is_yuv)) ? 1U : 0U);

    mpo_zero_mem(hp, sizeof(*hp));
    hp->pipe_id     = pipe_id;
    hp->is_vig      = pd->is_vig;
    hp->is_yuv      = is_yuv;
    hp->is_ubwc     = (uint8_t)((is_ubwc && !is_yuv) ? 1U : 0U);
    hp->alpha_en    = (uint8_t)(alpha_en ? 1U : 0U);
    hp->stage_idx   = stage_idx;
    hp->layer_index = layer_index;
    hp->scaler_en   = scaler_en;
    hp->csc_mode    = is_yuv ? csc_mode : (uint8_t)A740_CSC_NONE;

    hp->sspp_off    = pd->sspp_off;
    hp->flush_bit   = pd->flush_bit;
    hp->fetch_bit   = (1U << pd->fetch_bit);

    hp->src_x       = src_x;
    hp->src_y       = src_y;
    hp->src_w       = src_w;
    hp->src_h       = src_h;
    hp->src_img_w   = src_img_w ? src_img_w : (src_x + src_w);
    hp->src_img_h   = src_img_h ? src_img_h : (src_y + src_h);
    hp->out_x       = out_x;
    hp->out_y       = out_y;
    hp->out_w       = out_w;
    hp->out_h       = out_h;

    hp->src0_addr   = src0_addr;
    hp->src1_addr   = is_yuv ? src1_addr : 0U;
    hp->src2_addr   = hp->is_ubwc ? src2_addr : 0U;
    hp->ystride0    = ystride0;
    hp->ystride1    = hp->is_ubwc ? ystride1 : 0U;
    if (is_yuv) {
        hp->src_format       = DPU9_MPO_FMT_NV12;
        hp->src_unpack       = mpo_format_unpack(format);
        hp->ubwc_static_ctrl = 0U;
        hp->fetch_config     = DPU9_FETCH_CFG_RESET;
    } else if (hp->is_ubwc) {
        hp->src_format       = a740_dpu9_src_format_for_d3d(format, alpha_en ? 1 : 0, 1);
        hp->src_unpack       = DPU9_UNPACK_UBWC_WZYX;
        hp->ubwc_static_ctrl = DPU9_UBWC_STATIC_CTRL_RGB40;
        hp->fetch_config     = a740_dpu9_encode_fetch_config(ubwc_hbb ? ubwc_hbb : DPU9_UBWC_DEFAULT_HBB);
    } else {
        hp->src_format       = a740_dpu9_src_format_for_d3d(format, alpha_en ? 1 : 0, 0);
        hp->src_unpack       = mpo_format_unpack(format);
        hp->ubwc_static_ctrl = 0U;
        hp->fetch_config     = DPU9_FETCH_CFG_RESET;
    }

    hp->pe_c0_req = hp->pe_c3_req = (src_h << 16) | src_w;
    hp->pe_c1c2_req = is_yuv ? ((src_h / 2U) << 16) | (src_w / 2U) : hp->pe_c0_req;

    if (pd->is_vig) {
        /* Mainline dpu_hw_util.c:377: BIT(14) (QSEED3_OP_MODE_BIT_14) is ONLY set when !MSM_FORMAT_IS_DX! */
        uint32_t op_mode = a740_dpu9_ubwc_is_10bit_dx(format) ? 0U : (1U << 14);
        if (alpha_en) {
            op_mode |= (1U << 10) | (1U << 29); /* alpha_en | DPU_SCALE_ALPHA_BIL(1)<<29 */
        }
        if (rgb_scale) {
            hp->qseed_op_mode = op_mode;
            mpo_set_rgb_upscale(hp, rgb_scale);
            return;
        }
        if (scaler_en) {
            uint32_t hsub = is_yuv ? 2U : 1U;
            uint32_t vsub = is_yuv ? 2U : 1U;
            /* PHASE_STEP_SHIFT = 21 (mainline dpu_plane.c:38) */
            uint32_t step_yh = (uint32_t)((((uint64_t)src_w) << 21) / (uint64_t)out_w);
            uint32_t step_yv = (uint32_t)((((uint64_t)src_h) << 21) / (uint64_t)out_h);

            op_mode |= (1U << 0) | (3U << 16) | (1U << 31); /* enable | DPU_SCALE_BIL(3)<<16 | blend_cfg=1 */
            if (is_yuv) {
                op_mode |= (1U << 12) | (3U << 24); /* YUV | DPU_SCALE_BIL(3)<<24 */
            }
            hp->phase_step_yh = step_yh & 0xFFFFFFU;
            hp->phase_step_yv = step_yv & 0xFFFFFFU;
            hp->phase_step_uh = (step_yh / hsub) & 0xFFFFFFU;
            hp->phase_step_uv = (step_yv / vsub) & 0xFFFFFFU;
            hp->qseed_preload = 0x02040204U;
            hp->qseed_src_y_wh = hp->pe_c0_req;
            hp->src_uv_wh = hp->pe_c1c2_req;
        }
        hp->qseed_op_mode = op_mode;
    }
}

/* ============================================================================
 * Core MPO3 Validation & Dual-LM Source-Split Planner
 * ========================================================================== */
typedef struct _MPO_CLIPPED_PLANE {
    uint32_t orig_idx;
    uint32_t layer_index;
    uint32_t format;
    uint32_t alpha_en;
    uint32_t blend_op;
    uint8_t  is_yuv;
    uint8_t  is_ubwc;
    uint8_t  needs_vig;
    uint8_t  csc_mode;
    uint8_t  first_pipe;     /* Wide planes also consume first_pipe + 1. */

    uint32_t src_x, src_y, src_w, src_h;
    uint32_t src_img_w, src_img_h;
    uint32_t dst_x, dst_y, dst_w, dst_h;
    uint32_t left_sw;
    const MPO_RGB_SCALE *rgb_scale;
    uint32_t src0_addr;
    uint32_t src1_addr;
    uint32_t src2_addr;
    uint32_t ystride0;
    uint32_t ystride1;
    uint32_t ubwc_hbb;
} MPO_CLIPPED_PLANE;

int a740_mpo_plan_frame_ex(
    const A740_MPO_PLANE_IN *planes,
    uint32_t plane_count,
    uint32_t panel_w,
    uint32_t panel_h,
    uint32_t active_rotation,
    uint32_t lut_active,
    uint32_t clone_mode,
    uint32_t require_iova,
    A740_MPO_FRAME_PLAN *out_plan,
    uint32_t *out_failing_plane,
    int reserve_cursor
)
{
    MPO_CLIPPED_PLANE vis[DPU9_MPO_MAX_PLANES];
    MPO_RGB_SCALE rgb_scale; /* At most one visible plane can use VIG0/1. */
    uint32_t vis_cnt = 0U;
    uint32_t seen_layers = 0U;
    int vig_vis_idx = -1;
    uint32_t half_w;

    if (out_failing_plane) {
        *out_failing_plane = 0U;
    }
    if (out_plan) {
        mpo_zero_mem(out_plan, sizeof(*out_plan));
    }

    if (!planes || plane_count == 0U || plane_count > DPU9_MPO_MAX_PLANES) {
        return 0;
    }
    if (panel_w < 2U || panel_h < 2U || (panel_w & 1U) != 0U || panel_w > 5120U || panel_h > 4096U) {
        return 0;
    }
    /* Reject MPO hardware composition when rotated, gamma LUT active, or Clone mode active */
    if (active_rotation != 1U || lut_active != 0U || clone_mode != 0U) {
        return 0;
    }

    half_w = panel_w / 2U;

    for (uint32_t i = 0U; i < plane_count; i++) {
        const A740_MPO_PLANE_IN *p = &planes[i];
        int64_t src_w, src_h, dst_w, dst_h;
        int64_t cl, ct, cr, cb;
        int64_t csrc_l, csrc_t, csrc_r, csrc_b;
        uint32_t final_sw, final_sh, final_dw, final_dh, left_sw, left_dw;
        uint32_t is_yuv, is_ubwc, scaled, needs_vig, alpha_en;
        uint32_t src0_addr = 0U, src1_addr = 0U, src2_addr = 0U;
        uint32_t ystride0 = 0U, ystride1 = 0U;
        uint32_t src_img_w = 0U, src_img_h = 0U;

        if (!p->enabled) {
            continue;
        }
        if (p->layer_index >= DPU9_MPO_MAX_PLANES || (seen_layers & (1U << p->layer_index)) != 0U) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        seen_layers |= (1U << p->layer_index);

        /* Reject unverified/non-UBWC tiled OPTIMAL allocations */
        if (p->is_optimal != 0U && p->ubwc_active == 0U) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        is_ubwc = (p->ubwc_active != 0U) ? 1U : 0U;
        /* Reject rotated or mirrored planes */
        if (p->rotation != 1U || (p->flip_flags & 3U) != 0U) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (!a740_mpo_is_supported_format(p->format) ||
            !mpo_dpu9_format_admitted(p->format) ||
            !mpo_dpu9_colorspace_admitted(p->format, p->color_space)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        is_yuv = (uint32_t)a740_mpo_is_yuv_format(p->format);
        if (is_yuv && (p->alpha_blend != 0U || is_ubwc != 0U)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (is_ubwc && !a740_dpu9_ubwc_format_supported(p->format)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        /* Validate source & destination rects */
        src_w = (int64_t)p->src_r - (int64_t)p->src_l;
        src_h = (int64_t)p->src_b - (int64_t)p->src_t;
        dst_w = (int64_t)p->dst_r - (int64_t)p->dst_l;
        dst_h = (int64_t)p->dst_b - (int64_t)p->dst_t;
        if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 ||
            p->src_l < 0 || p->src_t < 0) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (p->surf_w > 0U && ((uint64_t)p->src_r > (uint64_t)p->surf_w)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (p->surf_h > 0U && ((uint64_t)p->src_b > (uint64_t)p->surf_h)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        /* Intersect DstRect with ClipRect (if present) and panel [0..panel_w) x [0..panel_h) */
        cl = (int64_t)p->dst_l;
        ct = (int64_t)p->dst_t;
        cr = (int64_t)p->dst_r;
        cb = (int64_t)p->dst_b;
        if (p->has_clip_rect) {
            if (p->clip_l > cl) cl = (int64_t)p->clip_l;
            if (p->clip_t > ct) ct = (int64_t)p->clip_t;
            if (p->clip_r < cr) cr = (int64_t)p->clip_r;
            if (p->clip_b < cb) cb = (int64_t)p->clip_b;
        }
        if (cl < 0) cl = 0;
        if (ct < 0) ct = 0;
        if (cr > (int64_t)panel_w) cr = (int64_t)panel_w;
        if (cb > (int64_t)panel_h) cb = (int64_t)panel_h;

        if (cr <= cl || cb <= ct) {
            /* Fully clipped out: invisible plane */
            continue;
        }

        /* Proportionally clip SrcRect to match clipped DstRect */
        csrc_l = (int64_t)p->src_l + ((cl - (int64_t)p->dst_l) * src_w) / dst_w;
        csrc_t = (int64_t)p->src_t + ((ct - (int64_t)p->dst_t) * src_h) / dst_h;
        csrc_r = (int64_t)p->src_r - (((int64_t)p->dst_r - cr) * src_w) / dst_w;
        csrc_b = (int64_t)p->src_b - (((int64_t)p->dst_b - cb) * src_h) / dst_h;
        if (csrc_l < 0 || csrc_t < 0 || csrc_r <= csrc_l || csrc_b <= csrc_t) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        final_sw = (uint32_t)(csrc_r - csrc_l);
        final_sh = (uint32_t)(csrc_b - csrc_t);
        final_dw = (uint32_t)(cr - cl);
        final_dh = (uint32_t)(cb - ct);

        if (is_yuv) {
            /* NV12 4:2:0 requires even source coords and dimensions >= 2 */
            if (((uint32_t)csrc_l & 1U) != 0U || ((uint32_t)csrc_t & 1U) != 0U ||
                (final_sw & 1U) != 0U || (final_sh & 1U) != 0U ||
                final_sw < 2U || final_sh < 2U || final_dw < 2U || final_dh < 2U) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
        }

        scaled = (final_sw != final_dw || final_sh != final_dh) ? 1U : 0U;
        needs_vig = (is_yuv || scaled) ? 1U : 0U;
        if (needs_vig) {
            if (vig_vis_idx >= 0) {
                /* Only Pair 0 (VIG0+VIG1) has CSC10/QSEED4; VIG2+VIG3 belong to DP Target 1 */
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            vig_vis_idx = (int)vis_cnt;
        }

        left_dw = final_dw > half_w ? half_w - (uint32_t)cl : final_dw;
        left_sw = left_dw;
        vis[vis_cnt].rgb_scale = NULL;
        if (scaled) {
            /* QSEED4 safe limits: up to 8x upscale, down to 0.25x downscale, min 2px */
            if (final_sw < 2U || final_sh < 2U || final_dw < 2U || final_dh < 2U ||
                (uint64_t)final_dw > (uint64_t)final_sw * 8ULL ||
                (uint64_t)final_sw > (uint64_t)final_dw * 4ULL ||
                (uint64_t)final_dh > (uint64_t)final_sh * 8ULL ||
                (uint64_t)final_sh > (uint64_t)final_dh * 4ULL) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            left_sw = (uint32_t)(((uint64_t)final_sw * left_dw) / final_dw);
            if (is_yuv) left_sw &= ~1U;
            if (final_dw > half_w && (left_dw < 2U || final_dw - left_dw < 2U ||
                                      left_sw < 2U || final_sw - left_sw < 2U)) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            if (!is_yuv && mpo_rgb_upscale(&rgb_scale, final_sw, final_sh, final_dw, final_dh,
                                           left_sw, left_dw)) {
                vis[vis_cnt].rgb_scale = &rgb_scale;
            } else if ((uint64_t)left_sw * final_dw != (uint64_t)final_sw * left_dw) {
                /* Phase-zero bilinear fallback still requires an exact split. */
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
        }
        vis[vis_cnt].left_sw = left_sw;

        /* Pitch, UBWC layout & address validation */
        src_img_w = p->surf_w ? p->surf_w : (uint32_t)csrc_r;
        src_img_h = p->surf_h ? p->surf_h : (uint32_t)csrc_b;
        if (is_ubwc) {
            uint64_t ubwc_total = (uint64_t)p->ubwc_total_bytes;
            if (src_img_w < (uint32_t)csrc_r || src_img_h < (uint32_t)csrc_b ||
                !a740_dpu9_ubwc_covers(ubwc_total, p->ubwc_pixel_offset,
                                       p->ubwc_pixel_pitch, p->ubwc_flag_pitch,
                                       (uint64_t)src_img_w, (uint64_t)src_img_h)) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            if (p->bo_size > 0ULL && p->bo_size < ubwc_total) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            if (require_iova) {
                if (p->iova_base == 0U ||
                    (uint64_t)p->iova_base + (uint64_t)p->ubwc_pixel_offset > 0xFFFFFFFFULL) {
                    if (out_failing_plane) *out_failing_plane = i;
                    return 0;
                }
            }
            src0_addr = p->iova_base ? (p->iova_base + p->ubwc_pixel_offset) : 0U;
            src1_addr = 0U;
            src2_addr = p->iova_base;
            ystride0  = p->ubwc_pixel_pitch & 0xFFFFU;
            ystride1  = p->ubwc_flag_pitch & 0xFFFFU;
        } else if (p->pitch_bytes > 0U) {
            uint32_t min_pitch = is_yuv ? (uint32_t)csrc_r : ((uint32_t)csrc_r * 4U);
            if (p->pitch_bytes < min_pitch || p->pitch_bytes > 65535U) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            if (is_yuv) {
                uint32_t uv_p = p->uv_pitch ? p->uv_pitch : p->pitch_bytes;
                uint32_t uv_off = p->uv_offset ? p->uv_offset : (p->pitch_bytes * p->surf_h);
                if (uv_p < (uint32_t)csrc_r || uv_p > 65535U || uv_off == 0U) {
                    if (out_failing_plane) *out_failing_plane = i;
                    return 0;
                }
                if (p->bo_size > 0ULL) {
                    uint64_t uv_end = (uint64_t)uv_off + (uint64_t)uv_p * (((uint64_t)csrc_b + 1ULL) / 2ULL);
                    if (uv_end > p->bo_size) {
                        if (out_failing_plane) *out_failing_plane = i;
                        return 0;
                    }
                }
                src0_addr = p->iova_base;
                src1_addr = p->iova_base + uv_off;
                ystride0  = (p->pitch_bytes & 0xFFFFU) | ((uv_p & 0xFFFFU) << 16);
            } else {
                if (p->bo_size > 0ULL) {
                    uint64_t rgb_end = (uint64_t)p->pitch_bytes * (uint64_t)csrc_b;
                    if (rgb_end > p->bo_size) {
                        if (out_failing_plane) *out_failing_plane = i;
                        return 0;
                    }
                }
                src0_addr = p->iova_base;
                src1_addr = 0U;
                ystride0  = p->pitch_bytes & 0xFFFFU;
            }
        } else if (require_iova) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        if (require_iova && p->iova_base == 0U) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        alpha_en = (p->alpha_blend != 0U && mpo_format_has_alpha(p->format)) ? 1U : 0U;

        vis[vis_cnt].orig_idx    = i;
        vis[vis_cnt].layer_index = p->layer_index;
        vis[vis_cnt].format      = p->format;
        vis[vis_cnt].alpha_en    = alpha_en;
        vis[vis_cnt].blend_op    = alpha_en ? DPU9_MPO_BLEND_OP_PREMULTI : DPU9_MPO_BLEND_OP_OPAQUE;
        vis[vis_cnt].is_yuv      = (uint8_t)is_yuv;
        vis[vis_cnt].is_ubwc     = (uint8_t)is_ubwc;
        vis[vis_cnt].needs_vig   = (uint8_t)needs_vig;
        vis[vis_cnt].csc_mode    = is_yuv ? mpo_select_csc_mode(p->color_space) : (uint8_t)A740_CSC_NONE;
        vis[vis_cnt].first_pipe  = 0U;
        vis[vis_cnt].src_x       = (uint32_t)csrc_l;
        vis[vis_cnt].src_y       = (uint32_t)csrc_t;
        vis[vis_cnt].src_w       = final_sw;
        vis[vis_cnt].src_h       = final_sh;
        vis[vis_cnt].src_img_w   = src_img_w;
        vis[vis_cnt].src_img_h   = src_img_h;
        vis[vis_cnt].dst_x       = (uint32_t)cl;
        vis[vis_cnt].dst_y       = (uint32_t)ct;
        vis[vis_cnt].dst_w       = final_dw;
        vis[vis_cnt].dst_h       = final_dh;
        vis[vis_cnt].src0_addr   = src0_addr;
        vis[vis_cnt].src1_addr   = src1_addr;
        vis[vis_cnt].src2_addr   = src2_addr;
        vis[vis_cnt].ystride0    = ystride0;
        vis[vis_cnt].ystride1    = ystride1;
        vis[vis_cnt].ubwc_hbb    = p->ubwc_hbb ? p->ubwc_hbb : DPU9_UBWC_DEFAULT_HBB;
        vis_cnt++;
    }

    if (vis_cnt == 0U) {
        return 0;
    }

    /* Sort visible planes by DESCENDING WDDM LayerIndex:
     *   vis[0] = highest LayerIndex (BOTTOM-MOST) -> DPU_STAGE_0
     *   vis[vis_cnt-1] = lowest LayerIndex (TOP-MOST, e.g. LayerIndex 0) -> DPU_STAGE_{N-1} */
    for (uint32_t a = 0U; a + 1U < vis_cnt; a++) {
        for (uint32_t b = a + 1U; b < vis_cnt; b++) {
            if (vis[b].layer_index > vis[a].layer_index) {
                MPO_CLIPPED_PLANE tmp = vis[a];
                vis[a] = vis[b];
                vis[b] = tmp;
            }
        }
    }

    /* Assign SSPP pairs deterministically:
     *   - Pair 0 (VIG0+VIG1) goes to whichever plane needs VIG (YUV/scaling), else vis[0] (bottom-most).
     *   - Remaining planes take DMA pipes in stage order, in pairs unless cursor slots are reserved. */
    {
        uint32_t vig_stage = 0U;
        uint8_t next_dma = A740_PIPE_DMA0;
        for (uint32_t s = 0U; s < vis_cnt; s++) {
            if (vis[s].needs_vig) {
                vig_stage = s;
                break;
            }
        }
        for (uint32_t s = 0U; s < vis_cnt; s++) {
            if (s == vig_stage) {
                vis[s].first_pipe = A740_PIPE_VIG0;
            } else {
                /* When cursor caps are published DMA3..5 are reserved for
                 * both targets, even while hidden. Pack narrow planes so
                 * four-layer frames can still fit. Check and Set agree. */
                vis[s].first_pipe = next_dma;
                next_dma += (reserve_cursor && vis[s].dst_w <= half_w) ? 1U : 2U;
                if (reserve_cursor && next_dma > A740_PIPE_DMA3) {
                    if (out_failing_plane) *out_failing_plane = vis[s].orig_idx;
                    return 0;
                }
            }
        }
    }

    if (!out_plan) {
        return 1;
    }

    /* Populate A740_MPO_FRAME_PLAN */
    out_plan->valid       = 1U;
    out_plan->panel_w     = panel_w;
    out_plan->panel_h     = panel_h;
    out_plan->stage_count = vis_cnt;
    out_plan->ctl_layer[0] = DPU9_MPO_CTL_BORDER_OUT;

    for (uint32_t s = 0U; s < DPU9_MPO_MAX_PLANES; s++) {
        out_plan->stage_blend_op[s]    = DPU9_MPO_BLEND_OP_OPAQUE;
        out_plan->stage_const_alpha[s] = DPU9_MPO_BLEND_ALPHA_OPAQUE;
    }

    for (uint32_t s = 0U; s < vis_cnt; s++) {
        const MPO_CLIPPED_PLANE *vp = &vis[s];
        uint8_t left_pipe = vp->first_pipe;
        uint8_t right_pipe = (uint8_t)(left_pipe + 1U);

        out_plan->stage_blend_op[s]    = vp->blend_op;
        out_plan->stage_const_alpha[s] = DPU9_MPO_BLEND_ALPHA_OPAQUE;
        out_plan->lm_color3_mask      |= (1U << (s + 1U)); /* BIT(DPU_STAGE_0 + s) */
        out_plan->layer_visible_mask  |= (1U << vp->layer_index);

        if (vp->dst_w <= half_w) {
            /* Single SSPP (<= 1524 px fits within 120 Hz single-pipe MDP_CLK).
             * Under SM8550 DPU9 Source Split (LM_1.OP_MODE BIT(31)=1), a single SSPP
             * staged on both LM_0 & LM_1 seamlessly handles pure-left, pure-right,
             * AND cross-seam (x < 1524 < x+w) positions with zero seam discontinuity! */
            A740_MPO_HW_PIPE *hp = &out_plan->pipes[out_plan->pipe_count++];
            mpo_fill_hw_pipe(
                hp, left_pipe, (uint8_t)s, (uint8_t)vp->layer_index,
                vp->format, vp->alpha_en, vp->csc_mode, vp->is_ubwc, vp->ubwc_hbb,
                vp->src_x, vp->src_y, vp->src_w, vp->src_h,
                vp->src_img_w, vp->src_img_h,
                vp->dst_x, vp->dst_y, vp->dst_w, vp->dst_h,
                vp->src0_addr, vp->src1_addr, vp->src2_addr,
                vp->ystride0, vp->ystride1, vp->rgb_scale
            );
            mpo_ctl_stage_pipe(out_plan->ctl_layer, left_pipe, (uint8_t)s);
            out_plan->fetch_pipe_active |= hp->fetch_bit;
            out_plan->sspp_flush_mask   |= hp->flush_bit;
            out_plan->layer_flush_mask[vp->layer_index] |= hp->flush_bit;
            if (hp->is_ubwc) out_plan->ubwc_pipe_mask |= (1U << hp->pipe_id);
        } else {
            /* Wide plane (> 1524 px, guaranteed dst_x < 1524 < dst_x + dst_w):
             * Split cleanly at x = half_w (1524) across both SSPPs of the assigned pair,
             * keeping both halves <= 1524 px for 120 Hz MDP clock headroom! */
            uint32_t left_dw  = half_w - vp->dst_x;
            uint32_t right_dw = vp->dst_w - left_dw;
            uint32_t left_sw  = vp->left_sw;
            uint32_t right_sw = vp->src_w - left_sw;
            A740_MPO_HW_PIPE *hl, *hr;

            hl = &out_plan->pipes[out_plan->pipe_count++];
            mpo_fill_hw_pipe(
                hl, left_pipe, (uint8_t)s, (uint8_t)vp->layer_index,
                vp->format, vp->alpha_en, vp->csc_mode, vp->is_ubwc, vp->ubwc_hbb,
                vp->src_x, vp->src_y, left_sw, vp->src_h,
                vp->src_img_w, vp->src_img_h,
                vp->dst_x, vp->dst_y, left_dw, vp->dst_h,
                vp->src0_addr, vp->src1_addr, vp->src2_addr,
                vp->ystride0, vp->ystride1, vp->rgb_scale
            );
            mpo_ctl_stage_pipe(out_plan->ctl_layer, left_pipe, (uint8_t)s);
            out_plan->fetch_pipe_active |= hl->fetch_bit;
            out_plan->sspp_flush_mask   |= hl->flush_bit;
            out_plan->layer_flush_mask[vp->layer_index] |= hl->flush_bit;
            if (hl->is_ubwc) out_plan->ubwc_pipe_mask |= (1U << hl->pipe_id);

            hr = &out_plan->pipes[out_plan->pipe_count++];
            mpo_fill_hw_pipe(
                hr, right_pipe, (uint8_t)s, (uint8_t)vp->layer_index,
                vp->format, vp->alpha_en, vp->csc_mode, vp->is_ubwc, vp->ubwc_hbb,
                vp->src_x + left_sw, vp->src_y, right_sw, vp->src_h,
                vp->src_img_w, vp->src_img_h,
                half_w, vp->dst_y, right_dw, vp->dst_h,
                vp->src0_addr, vp->src1_addr, vp->src2_addr,
                vp->ystride0, vp->ystride1, vp->rgb_scale
            );
            mpo_ctl_stage_pipe(out_plan->ctl_layer, right_pipe, (uint8_t)s);
            out_plan->fetch_pipe_active |= hr->fetch_bit;
            out_plan->sspp_flush_mask   |= hr->flush_bit;
            out_plan->layer_flush_mask[vp->layer_index] |= hr->flush_bit;
            if (hr->is_ubwc) out_plan->ubwc_pipe_mask |= (1U << hr->pipe_id);
        }
    }

    return 1;
}

void a740_mpo_build_disable_plan(uint32_t w, uint32_t h, A740_MPO_FRAME_PLAN *plan)
{
    mpo_zero_mem(plan, sizeof(*plan));
    plan->valid = 1U;
    plan->panel_w = w;
    plan->panel_h = h;
    plan->ctl_layer[0] = DPU9_MPO_CTL_BORDER_OUT;
}

void a740_mpo_build_single_plane_plan(
    uint32_t panel_w,
    uint32_t panel_h,
    uint32_t format,
    uint32_t pitch_bytes,
    uint32_t iova_base,
    uint32_t right_uses_src_xy,
    A740_MPO_FRAME_PLAN *out_plan
)
{
    uint32_t half_w;
    A740_MPO_HW_PIPE *hl, *hr;

    if (!out_plan || panel_w < 2U || panel_h < 2U) {
        return;
    }
    mpo_zero_mem(out_plan, sizeof(*out_plan));
    half_w = panel_w / 2U;

    out_plan->valid                = 1U;
    out_plan->panel_w              = panel_w;
    out_plan->panel_h              = panel_h;
    out_plan->stage_count          = 1U;
    out_plan->ctl_layer[0]         = DPU9_MPO_CTL_BORDER_OUT;
    out_plan->lm_color3_mask       = (1U << 1); /* DPU_STAGE_0 */
    out_plan->layer_visible_mask   = 1U;
    for (uint32_t s = 0U; s < DPU9_MPO_MAX_PLANES; s++) {
        out_plan->stage_blend_op[s]    = DPU9_MPO_BLEND_OP_OPAQUE;
        out_plan->stage_const_alpha[s] = DPU9_MPO_BLEND_ALPHA_OPAQUE;
    }

    hl = &out_plan->pipes[out_plan->pipe_count++];
    mpo_fill_hw_pipe(
        hl, A740_PIPE_VIG0, 0U, 0U,
        format, 0U, (uint8_t)A740_CSC_NONE, 0U, DPU9_UBWC_DEFAULT_HBB,
        0U, 0U, half_w, panel_h,
        panel_w, panel_h,
        0U, 0U, half_w, panel_h,
        iova_base, 0U, 0U, pitch_bytes & 0xFFFFU, 0U, NULL
    );
    mpo_ctl_stage_pipe(out_plan->ctl_layer, A740_PIPE_VIG0, 0U);
    out_plan->fetch_pipe_active |= hl->fetch_bit;
    out_plan->sspp_flush_mask   |= hl->flush_bit;
    out_plan->layer_flush_mask[0] |= hl->flush_bit;

    hr = &out_plan->pipes[out_plan->pipe_count++];
    mpo_fill_hw_pipe(
        hr, A740_PIPE_VIG1, 0U, 0U,
        format, 0U, (uint8_t)A740_CSC_NONE, 0U, DPU9_UBWC_DEFAULT_HBB,
        right_uses_src_xy ? half_w : 0U, 0U, panel_w - half_w, panel_h,
        panel_w, panel_h,
        half_w, 0U, panel_w - half_w, panel_h,
        right_uses_src_xy ? iova_base : (iova_base + half_w * 4U), 0U, 0U, pitch_bytes & 0xFFFFU, 0U, NULL
    );
    mpo_ctl_stage_pipe(out_plan->ctl_layer, A740_PIPE_VIG1, 0U);
    out_plan->fetch_pipe_active |= hr->fetch_bit;
    out_plan->sspp_flush_mask   |= hr->flush_bit;
    out_plan->layer_flush_mask[0] |= hr->flush_bit;
}

/* ============================================================================
 * SM8650 DPU 10.0 Target-0 Multi-Plane Overlay Planner (v1.2.5.0)
 *
 * One Target/one CTL0 drives 4 x 750px LM slices in two split-LM pairs
 * (LM0+LM1 = pair 0, LM2+LM3 = pair 1). All layer staging happens at CTL
 * stage 5..8 (PadDpuRm.h encodeStage, stage-8 EXT overflow BIT(3)).
 * Target-0 owns ONLY p=0..7 (VIG0..3 + DMA0..3); DMA4/5 (p=8/9), LM4/5 and
 * CTL1 belong to the DisplayPort Target 1 and must never be touched here.
 * ========================================================================== */
typedef struct _D10_PIPE_DESC {
    uint8_t  is_vig;
    uint8_t  prio;
    uint8_t  fetch_bit;
    uint32_t sspp_off;
    uint32_t flush_bit;
} D10_PIPE_DESC;

static const D10_PIPE_DESC k_Dpu10Pipes[A740_D10_PIPE_COUNT] = {
    { 1,  7, 16, 0x04000U, (1U << 0)  }, /* VIG0 (p=0, pipe2) */
    { 1,  8, 17, 0x06000U, (1U << 1)  }, /* VIG1 (p=1, pipe3) */
    { 1,  9, 18, 0x08000U, (1U << 2)  }, /* VIG2 (p=2) */
    { 1, 10, 19, 0x0A000U, (1U << 18) }, /* VIG3 (p=3) */
    { 0,  1,  0, 0x24000U, (1U << 11) }, /* DMA0 (p=4, pipe0) */
    { 0,  2,  1, 0x26000U, (1U << 12) }, /* DMA1 (p=5, pipe1) */
    { 0,  3,  2, 0x28000U, (1U << 24) }, /* DMA2 (p=6) */
    { 0,  4,  3, 0x2A000U, (1U << 25) }, /* DMA3 (p=7) */
};

typedef struct _D10_STAGE_MAP {
    uint8_t  reg;
    uint8_t  start;
    uint8_t  bits;
    uint32_t sec_mask;
} D10_STAGE_MAP;

/* CTL_LAYER_REG encoders for DPU10 pipes p=0..7 (rect0, rect1).
 * reg: 0=LAYER, 1..4=EXT..EXT4; sec_mask = CTL_LAYER_EXT bit for overflow. */
static const D10_STAGE_MAP k_D10StageMap[A740_D10_PIPE_COUNT][2] = {
    { { 0,  0, 3, (1U << 0)  },
      { 3,  0, 4, 0 } }, /* VIG0 */
    { { 0,  3, 3, (1U << 2)  },
      { 3,  4, 4, 0 } }, /* VIG1 */
    { { 0,  6, 3, (1U << 4)  },
      { 3,  8, 4, 0 } }, /* VIG2 */
    { { 0, 26, 3, (1U << 6)  },
      { 3, 12, 4, 0 } }, /* VIG3 */
    { { 0, 18, 3, (1U << 16) },
      { 2,  8, 4, 0 } }, /* DMA0 */
    { { 0, 21, 3, (1U << 18) },
      { 2, 12, 4, 0 } }, /* DMA1 */
    { { 2,  0, 4, 0 },
      { 2, 16, 4, 0 } }, /* DMA2 */
    { { 2,  4, 4, 0 },
      { 2, 20, 4, 0 } }, /* DMA3 */
};

static void d10_encode_stage(uint32_t ext[5], uint32_t pipe_id, uint32_t stage)
{
    if (pipe_id >= A740_D10_PIPE_COUNT) {
        return;
    }
    for (uint32_t r = 0U; r < 2U; r++) {
        const D10_STAGE_MAP *m = &k_D10StageMap[pipe_id][r];
        uint32_t mask = (1U << m->bits) - 1U;
        ext[m->reg] &= ~(mask << m->start);
        ext[m->reg] |= ((stage & mask) << m->start);
        if (m->sec_mask != 0U) {
            if ((stage & (1U << m->bits)) != 0U) {
                ext[1] |= m->sec_mask;
            } else {
                ext[1] &= ~m->sec_mask;
            }
        }
    }
}

typedef struct _D10_LAYER {
    uint32_t orig_idx;
    uint32_t layer_index;
    uint32_t format;
    uint32_t color_space;
    uint32_t alpha_en;
    uint32_t blend_op;
    uint8_t  is_yuv;
    uint8_t  is_ubwc;
    uint8_t  is_10bit;
    uint8_t  is_fp16;
    uint8_t  needs_vig;
    uint8_t  csc_mode;
    uint8_t  transfer;
    uint8_t  scaled;
    uint32_t src_x, src_y, src_w, src_h;
    uint32_t dst_x, dst_y, dst_w, dst_h;
    uint32_t src_img_w, src_img_h;
    uint32_t src0_addr, src1_addr, src2_addr;
    uint32_t ystride0, ystride1;
    uint32_t ubwc_hbb;
} D10_LAYER;

typedef struct _D10_REQ {
    uint8_t  layer_rank;   /* 0..3 -> CTL stage = 5 + layer_rank */
    uint8_t  layer_index;
    uint8_t  slice;        /* 0..3 */
    uint8_t  need_vig;
    int8_t   pipe;         /* assigned p=0..7 */
    uint32_t ox0, ox1;     /* global panel X span */
    uint32_t src_x, src_y, src_w, src_h;
    uint32_t out_x, out_y, out_w, out_h;
    uint32_t phase_init_yh, phase_init_yv, phase_init_uh, phase_init_uv;
    uint32_t phase_step_yh, phase_step_yv, phase_step_uh, phase_step_uv;
    uint32_t qseed_preload, qseed_src_y_wh, src_uv_wh;
    uint32_t pe_c0_lr, pe_c0_tb, pe_c0_req;
    uint32_t pe_c1_lr, pe_c1_tb, pe_c1_req;
    uint32_t pe_c3_lr, pe_c3_tb, pe_c3_req;
} D10_REQ;

/* Port of PadDpuScanout.inc qseedLeftExt / qseedRightExt (QSEED4 tap extents). */
static int32_t d10_qseed_left_ext(int64_t init_phase, int32_t tap)
{
    int64_t clean = init_phase & ~0x7fffLL;
    int64_t need = clean - ((int64_t)tap << 21);
    if (need < 0) {
        return (int32_t)((-need + 0x1fffffLL) >> 21);
    }
    return -(int32_t)(need >> 21);
}

static int32_t d10_qseed_right_ext(int64_t init_phase, uint32_t out_len,
                                   uint32_t step, uint32_t src_len, int32_t tap)
{
    int64_t end_diff = init_phase + (int64_t)(out_len - 1U) * (int64_t)step
                     - ((int64_t)(src_len - 1U) << 21);
    int64_t clean = (end_diff & ~0x7fffLL) + ((int64_t)tap << 21) +
                    (((end_diff & 0x1f8000LL) == 0) ? (1LL << 21) : 0LL);
    if (clean > 0) {
        return (int32_t)((clean + 0x1fffffLL) >> 21);
    }
    return -(int32_t)((-clean) >> 21);
}

static int d10_req_geom(D10_REQ *rq, const D10_LAYER *l, uint32_t ox0, uint32_t ox1)
{
    uint32_t pair_x0 = (uint32_t)(rq->slice / 2U) * A740_D10_PAIR_W;
    uint32_t out_x = ox0 - pair_x0;
    uint32_t out_w = ox1 - ox0;
    uint32_t out_y = l->dst_y;
    uint32_t out_h = l->dst_h;
    uint32_t src_x, src_y = l->src_y, src_w, src_h = l->src_h;
    uint8_t qscaled = (uint8_t)((l->scaled || l->is_yuv) ? 1U : 0U);

    if (out_w == 0U) {
        return 0;
    }

    if (!qscaled) {
        uint32_t req = (src_h << 16) | out_w;
        src_x = l->src_x + (ox0 - l->dst_x);
        src_w = out_w;
        rq->pe_c0_lr = rq->pe_c0_tb = 0U;
        rq->pe_c0_req = req;
        rq->pe_c1_lr = rq->pe_c1_tb = 0U;
        rq->pe_c1_req = req;
        rq->pe_c3_lr = rq->pe_c3_tb = 0U;
        rq->pe_c3_req = req;
        rq->qseed_src_y_wh = req;
        rq->src_uv_wh = req;
        rq->qseed_preload = 0U;
        rq->phase_init_yh = rq->phase_init_yv = 0U;
        rq->phase_init_uh = rq->phase_init_uv = 0U;
        rq->phase_step_yh = rq->phase_step_yv = 0U;
        rq->phase_step_uh = rq->phase_step_uv = 0U;
    } else {
        uint32_t step_x, step_y;
        int64_t ginit_x, ginit_y, p0, pend;
        int64_t rel_x0, rel_x1, pipe_init_x;
        uint32_t init_x, init_y, init_ux, init_uy;
        int32_t left_ext, right_ext, top_ext;
        int32_t avail_l, avail_r, q_left_ftch, q_right_ftch;
        int32_t req_w_s;
        uint32_t req_w, req_h = src_h;
        uint32_t pe_lr, req_size;
        int32_t pl_x, pl_y;
        uint32_t uv_pe = 0U, uv_size = 0U, uv_load_x = 0U, uv_load_y = 0U;
        uint32_t preload;
        uint32_t m0, m1;

        if (l->src_w == 0U || l->dst_w == 0U || l->src_h == 0U || l->dst_h == 0U) {
            return 0;
        }
        step_x = (uint32_t)(((uint64_t)l->src_w << 21) / (uint64_t)l->dst_w);
        step_y = (uint32_t)(((uint64_t)l->src_h << 21) / (uint64_t)l->dst_h);
        if (step_x == 0U || step_y == 0U) {
            return 0;
        }
        ginit_x = (((int64_t)step_x - (1LL << 21)) >> 1) + 0x4000LL;
        ginit_y = (((int64_t)step_y - (1LL << 21)) >> 1) + 0x4000LL;

        m0 = ox0 - l->dst_x;
        m1 = ox1 - l->dst_x;
        p0 = ginit_x + (int64_t)m0 * (int64_t)step_x;
        rel_x0 = p0 >> 21;
        if (rel_x0 < 0) {
            rel_x0 = 0;
        }
        if (rel_x0 >= (int64_t)l->src_w) {
            rel_x0 = (int64_t)l->src_w - 1;
        }
        if (l->is_yuv) {
            rel_x0 &= ~1LL;
        }
        pend = ginit_x + (int64_t)(m1 - 1U) * (int64_t)step_x;
        rel_x1 = (pend >> 21) + 1;
        if (rel_x1 <= rel_x0) {
            rel_x1 = rel_x0 + 1;
        }
        if (l->is_yuv) {
            rel_x1 = (rel_x1 + 1) & ~1LL;
        }
        if (rel_x1 > (int64_t)l->src_w) {
            rel_x1 = (int64_t)l->src_w;
        }
        if (rel_x1 <= rel_x0) {
            return 0;
        }
        src_x = l->src_x + (uint32_t)rel_x0;
        src_w = (uint32_t)(rel_x1 - rel_x0);

        if (l->is_yuv) {
            /* 4:2:0 slices must stay even on both axes. */
            if ((out_w & 1U) != 0U || out_h < 2U || out_w < 2U ||
                (src_x & 1U) != 0U || (src_w & 1U) != 0U || src_w < 2U) {
                return 0;
            }
        }

        pipe_init_x = p0 - (rel_x0 << 21);
        init_x = (uint32_t)(pipe_init_x & 0x1fffffLL);
        init_y = (uint32_t)(ginit_y & 0x1fffffLL);

        left_ext = d10_qseed_left_ext(pipe_init_x, 5);
        right_ext = d10_qseed_right_ext(pipe_init_x, out_w, step_x, src_w, 5);
        avail_l = (int32_t)rel_x0;
        avail_r = (int32_t)(l->src_w - (uint32_t)rel_x1);
        q_left_ftch = (left_ext > 0) ? (left_ext < avail_l ? left_ext : avail_l) : left_ext;
        q_right_ftch = (right_ext > 0) ? (right_ext < avail_r ? right_ext : avail_r) : right_ext;
        if (q_left_ftch < -(int32_t)(src_w - 1U)) {
            q_left_ftch = -(int32_t)(src_w - 1U);
        }
        if (q_right_ftch < -(int32_t)(src_w - 1U)) {
            q_right_ftch = -(int32_t)(src_w - 1U);
        }
        if ((int32_t)src_w + q_left_ftch + q_right_ftch < 1) {
            q_left_ftch = 0;
            q_right_ftch = 0;
        }
        req_w_s = (int32_t)src_w + q_left_ftch + q_right_ftch;
        if (req_w_s < 1 || req_w_s > 65535) {
            return 0;
        }
        req_w = (uint32_t)req_w_s;
        pe_lr = (((uint32_t)q_right_ftch & 0xffU) << 24) |
                (((uint32_t)q_left_ftch & 0xffU) << 8);
        req_size = (req_h << 16) | req_w;

        top_ext = d10_qseed_left_ext(ginit_y, 1);
        pl_x = q_left_ftch - left_ext + 12;
        pl_y = -top_ext + 4;
        if (pl_x < 1) pl_x = 1;
        if (pl_x > 127) pl_x = 127;
        if (pl_y < 1) pl_y = 1;
        if (pl_y > 127) pl_y = 127;

        init_ux = init_x;
        init_uy = init_y;
        if (l->is_yuv) {
            int64_t ux = (pipe_init_x >> 1) - (1LL << 19);
            int64_t uy = (ginit_y >> 1) - (1LL << 19);
            int32_t le, re, q_left, q_right;
            init_ux = (uint32_t)ux & 0x1fffffU;
            init_uy = (uint32_t)uy & 0x1fffffU;
            le = d10_qseed_left_ext(ux, 5);
            re = d10_qseed_right_ext(ux, out_w, step_x / 2U, src_w / 2U, 5);
            q_left = (le < 0) ? 0 : (le < avail_l / 2 ? le : avail_l / 2);
            q_right = (re < 0) ? 0 : (re < avail_r / 2 ? re : avail_r / 2);
            uv_pe = ((uint32_t)q_left << 8) | ((uint32_t)q_right << 24);
            uv_size = ((src_h / 2U) << 16) | ((src_w / 2U) + (uint32_t)q_left + (uint32_t)q_right);
            {
                int32_t lx = 12 + q_left - le;
                int32_t ly = 4 - d10_qseed_left_ext(uy, 1);
                if (lx < 0) lx = 0;
                if (lx > 255) lx = 255;
                if (ly < 0) ly = 0;
                if (ly > 255) ly = 255;
                uv_load_x = (uint32_t)lx;
                uv_load_y = (uint32_t)ly;
            }
        }

        preload = ((l->is_yuv ? uv_load_y : (uint32_t)pl_y) << 24) |
                  ((l->is_yuv ? uv_load_x : (uint32_t)pl_x) << 16) |
                  ((uint32_t)pl_y << 8) | (uint32_t)pl_x;

        rq->phase_init_yh = init_x;
        rq->phase_init_yv = init_y;
        rq->phase_init_uh = init_ux;
        rq->phase_init_uv = init_uy;
        rq->phase_step_yh = step_x & 0xFFFFFFU;
        rq->phase_step_yv = step_y & 0xFFFFFFU;
        rq->phase_step_uh = (l->is_yuv ? (step_x / 2U) : step_x) & 0xFFFFFFU;
        rq->phase_step_uv = (l->is_yuv ? (step_y / 2U) : step_y) & 0xFFFFFFU;
        rq->qseed_preload = preload;
        rq->qseed_src_y_wh = req_size;
        rq->src_uv_wh = l->is_yuv ? uv_size : req_size;
        rq->pe_c0_lr = rq->pe_c3_lr = pe_lr;
        rq->pe_c0_tb = rq->pe_c3_tb = 0U;
        rq->pe_c0_req = rq->pe_c3_req = req_size;
        rq->pe_c1_lr = l->is_yuv ? uv_pe : pe_lr;
        rq->pe_c1_tb = 0U;
        rq->pe_c1_req = l->is_yuv ? uv_size : req_size;
    }

    rq->src_x = src_x;
    rq->src_y = src_y;
    rq->src_w = src_w;
    rq->src_h = src_h;
    rq->out_x = out_x;
    rq->out_y = out_y;
    rq->out_w = out_w;
    rq->out_h = out_h;
    return 1;
}

static void d10_fill_hw_pipe(
    A740_MPO_HW_PIPE *hp,
    const D10_LAYER *l,
    const D10_REQ *rq,
    uint32_t pipe_id,
    uint32_t stage_idx
)
{
    const D10_PIPE_DESC *pd = &k_Dpu10Pipes[pipe_id];
    uint8_t scaler_en = (uint8_t)((pd->is_vig && (l->scaled || l->is_yuv)) ? 1U : 0U);
    uint32_t src_format;

    mpo_zero_mem(hp, sizeof(*hp));
    hp->pipe_id     = (uint8_t)pipe_id;
    hp->is_vig      = pd->is_vig;
    hp->is_yuv      = l->is_yuv;
    hp->is_ubwc     = l->is_ubwc;
    hp->is_fp16     = l->is_fp16;
    hp->is_10bit    = l->is_10bit;
    hp->alpha_en    = (uint8_t)l->alpha_en;
    hp->stage_idx   = (uint8_t)stage_idx;
    hp->layer_index = (uint8_t)l->layer_index;
    hp->scaler_en   = scaler_en;
    hp->csc_mode    = l->is_yuv ? l->csc_mode : (uint8_t)A740_CSC_NONE;

    hp->sspp_off    = pd->sspp_off;
    hp->flush_bit   = pd->flush_bit;
    hp->fetch_bit   = (1U << pd->fetch_bit);

    hp->src_x       = rq->src_x;
    hp->src_y       = rq->src_y;
    hp->src_w       = rq->src_w;
    hp->src_h       = rq->src_h;
    hp->src_img_w   = l->src_img_w;
    hp->src_img_h   = l->src_img_h;
    hp->out_x       = rq->out_x;
    hp->out_y       = rq->out_y;
    hp->out_w       = rq->out_w;
    hp->out_h       = rq->out_h;

    hp->src0_addr   = l->src0_addr;
    hp->src1_addr   = l->is_yuv ? l->src1_addr : 0U;
    hp->src2_addr   = l->is_ubwc ? l->src2_addr : 0U;
    hp->ystride0    = l->ystride0;
    hp->ystride1    = l->is_ubwc ? l->ystride1 : 0U;

    if (l->is_yuv) {
        hp->src_format       = l->is_10bit ? DPU10_MPO_FMT_P010 : DPU10_MPO_FMT_NV12;
        hp->src_unpack       = DPU10_MPO_UNPACK_YUV;
        hp->ubwc_static_ctrl = 0U;
        hp->fetch_config     = DPU10_MPO_FETCH_CFG_LINEAR;
        hp->ucsc_op_mode     = mpo_ucsc_op_mode(l->transfer);
        hp->fp16_op_mode     = 0U;
    } else if (l->is_fp16) {
        hp->src_format       = DPU10_MPO_FMT_FP16_LIN;
        hp->src_unpack       = DPU10_MPO_UNPACK_RGBA;
        hp->ubwc_static_ctrl = 0U;
        hp->fetch_config     = DPU10_MPO_FETCH_CFG_LINEAR;
        hp->ucsc_op_mode     = 0U;
        hp->fp16_op_mode     = mpo_fp16_op_mode(l->transfer);
    } else if (l->format == A740_MPO_FMT_A2B10G10R10) {
        src_format = DPU10_MPO_FMT_A2B10G10R10_LIN;
        if (l->is_ubwc) {
            src_format |= DPU9_SRC_FMT_FETCH_UBWC;
            hp->src_unpack = DPU10_MPO_UNPACK_UBWC;
            hp->ubwc_static_ctrl = DPU9_UBWC_STATIC_CTRL_RGB40 |
                                   ((pd->is_vig && scaler_en) ? (1U << 24) : 0U);
            hp->fetch_config = a740_dpu9_encode_fetch_config(
                l->ubwc_hbb ? l->ubwc_hbb : DPU9_UBWC_DEFAULT_HBB);
        } else {
            hp->src_unpack = DPU10_MPO_UNPACK_RGBA;
            hp->ubwc_static_ctrl = 0U;
            hp->fetch_config = DPU10_MPO_FETCH_CFG_LINEAR;
        }
        hp->src_format   = src_format;
        hp->ucsc_op_mode = mpo_ucsc_op_mode(l->transfer);
        hp->fp16_op_mode = 0U;
    } else {
        hp->src_format = a740_dpu9_src_format_for_d3d(l->format, l->alpha_en ? 1 : 0, l->is_ubwc);
        if (l->is_ubwc) {
            hp->src_unpack = DPU10_MPO_UNPACK_UBWC;
            hp->ubwc_static_ctrl = DPU9_UBWC_STATIC_CTRL_RGB40 |
                                   ((pd->is_vig && scaler_en) ? (1U << 24) : 0U);
            hp->fetch_config = a740_dpu9_encode_fetch_config(
                l->ubwc_hbb ? l->ubwc_hbb : DPU9_UBWC_DEFAULT_HBB);
        } else {
            hp->src_unpack = mpo_format_unpack(l->format);
            hp->ubwc_static_ctrl = 0U;
            hp->fetch_config = DPU10_MPO_FETCH_CFG_LINEAR;
        }
        hp->ucsc_op_mode = mpo_ucsc_op_mode(l->transfer);
        hp->fp16_op_mode = 0U;
    }

    hp->pe_c0_lr = rq->pe_c0_lr;
    hp->pe_c0_tb = rq->pe_c0_tb;
    hp->pe_c0_req = rq->pe_c0_req;
    hp->pe_c1c2_lr = rq->pe_c1_lr;
    hp->pe_c1c2_tb = rq->pe_c1_tb;
    hp->pe_c1c2_req = rq->pe_c1_req;
    hp->pe_c3_lr = rq->pe_c3_lr;
    hp->pe_c3_tb = rq->pe_c3_tb;
    hp->pe_c3_req = rq->pe_c3_req;
    hp->qseed_src_y_wh = rq->qseed_src_y_wh;
    hp->src_uv_wh = rq->src_uv_wh;
    hp->phase_init_yh = rq->phase_init_yh;
    hp->phase_init_yv = rq->phase_init_yv;
    hp->phase_init_uh = rq->phase_init_uh;
    hp->phase_init_uv = rq->phase_init_uv;
    hp->phase_step_yh = rq->phase_step_yh;
    hp->phase_step_yv = rq->phase_step_yv;
    hp->phase_step_uh = rq->phase_step_uh;
    hp->phase_step_uv = rq->phase_step_uv;
    hp->qseed_preload = rq->qseed_preload;

    if (pd->is_vig) {
        if (scaler_en) {
            uint8_t is_dx = (uint8_t)((l->is_10bit || l->is_fp16) ? 1U : 0U);
            uint32_t op = 1U | (3U << 16) | (is_dx ? 0U : (1U << 14));
            if (l->is_yuv) {
                op |= (1U << 12) | (3U << 24);
            } else {
                op |= (1U << 10) | (1U << 29);
            }
            hp->qseed_op_mode = op;
        } else {
            /* Unscaled RGB VIG: restore boot QSEED op mode (0 on SM8650 bringup). */
            hp->qseed_op_mode = 0U;
        }
    }
}

void a740_d10_mpo_build_empty_plan(uint32_t panel_w, uint32_t panel_h, A740_MPO_FRAME_PLAN *plan)
{
    if (!plan) {
        return;
    }
    mpo_zero_mem(plan, sizeof(*plan));
    plan->valid = 1U;
    plan->d10 = 1U;
    plan->panel_w = panel_w;
    plan->panel_h = panel_h;
    plan->stage_count = 0U;
    plan->pipe_count = 0U;
    for (uint32_t s = 0U; s < DPU9_MPO_MAX_PLANES; s++) {
        plan->stage_blend_op[s] = DPU9_MPO_BLEND_OP_OPAQUE;
        plan->stage_const_alpha[s] = DPU9_MPO_BLEND_ALPHA_OPAQUE;
    }
    for (uint32_t q = 0U; q < 2U; q++) {
        plan->d10_ctl_pair[q][0] = (1U << 24); /* BORDER_OUT */
    }
}

int a740_d10_mpo_plan_frame_ex(
    const A740_MPO_PLANE_IN *planes,
    uint32_t plane_count,
    uint32_t panel_w,
    uint32_t panel_h,
    uint32_t lut_active,
    A740_MPO_FRAME_PLAN *out_plan,
    uint32_t *out_failing_plane
)
{
    D10_LAYER layers[DPU9_MPO_MAX_PLANES];
    D10_LAYER ord[DPU9_MPO_MAX_PLANES];
    D10_REQ reqs[DPU9_MPO_MAX_PLANES * 4U];
    uint32_t vis_cnt = 0U;
    uint32_t n_req = 0U;
    uint32_t seen_layers = 0U;

    if (out_failing_plane) {
        *out_failing_plane = 0U;
    }
    if (out_plan) {
        mpo_zero_mem(out_plan, sizeof(*out_plan));
    }
    if (!planes || plane_count == 0U || plane_count > A740_D10_MPO_MAX_PLANES) {
        return 0;
    }
    if (panel_w != 3000U || panel_h != 2120U) {
        return 0;
    }

    for (uint32_t i = 0U; i < plane_count; i++) {
        const A740_MPO_PLANE_IN *p = &planes[i];
        int64_t src_w, src_h, dst_w, dst_h;
        int64_t cl, ct, cr, cb;
        int64_t csrc_l, csrc_t, csrc_r, csrc_b;
        uint32_t final_sw, final_sh, final_dw, final_dh;
        uint32_t is_yuv, is_ubwc, is_fp16, is_10bit, scaled, needs_vig, alpha_en;
        uint32_t src0_addr = 0U, src1_addr = 0U, src2_addr = 0U;
        uint32_t ystride0 = 0U, ystride1 = 0U;
        uint32_t src_img_w = 0U, src_img_h = 0U;
        uint32_t ubwc_hbb = 0U;
        D10_LAYER *l;

        if (!p->enabled) {
            continue;
        }
        if (p->layer_index >= DPU9_MPO_MAX_PLANES ||
            (seen_layers & (1U << p->layer_index)) != 0U) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        seen_layers |= (1U << p->layer_index);

        if (p->is_optimal != 0U && p->ubwc_active == 0U) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        is_ubwc = (p->ubwc_active != 0U) ? 1U : 0U;
        if (p->rotation != 1U || (p->flip_flags & 3U) != 0U) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (p->format == A740_MPO_FMT_UNKNOWN ||
            !a740_mpo_is_supported_format(p->format) ||
            !a740_mpo_is_supported_colorspace(p->format, p->color_space)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        is_yuv = (uint32_t)a740_mpo_is_yuv_format(p->format);
        is_fp16 = (p->format == A740_MPO_FMT_A16B16G16R16F) ? 1U : 0U;
        is_10bit = (p->format == A740_MPO_FMT_A2B10G10R10 ||
                    p->format == A740_MPO_FMT_P010) ? 1U : 0U;
        if (is_fp16 && is_ubwc != 0U) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (is_yuv && (p->alpha_blend != 0U || is_ubwc != 0U)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (is_ubwc && !a740_dpu9_ubwc_format_supported(p->format)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (lut_active != 0U) {
            /* GC/Night-Light LUT active: only 8-bit UBWC 4.0 planes allowed. */
            if (is_ubwc == 0U || p->format == A740_MPO_FMT_A2B10G10R10 ||
                is_fp16 != 0U || is_yuv != 0U) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
        }

        src_w = (int64_t)p->src_r - (int64_t)p->src_l;
        src_h = (int64_t)p->src_b - (int64_t)p->src_t;
        dst_w = (int64_t)p->dst_r - (int64_t)p->dst_l;
        dst_h = (int64_t)p->dst_b - (int64_t)p->dst_t;
        if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 ||
            p->src_l < 0 || p->src_t < 0 ||
            p->src_r > 16384 || p->src_b > 16384 ||
            src_w > 16384 || src_h > 16384) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (p->surf_w > 0U && (uint64_t)p->src_r > (uint64_t)p->surf_w) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        if (p->surf_h > 0U && (uint64_t)p->src_b > (uint64_t)p->surf_h) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        cl = (int64_t)p->dst_l;
        ct = (int64_t)p->dst_t;
        cr = (int64_t)p->dst_r;
        cb = (int64_t)p->dst_b;
        if (p->has_clip_rect) {
            if (p->clip_l > cl) cl = (int64_t)p->clip_l;
            if (p->clip_t > ct) ct = (int64_t)p->clip_t;
            if (p->clip_r < cr) cr = (int64_t)p->clip_r;
            if (p->clip_b < cb) cb = (int64_t)p->clip_b;
        }
        if (cl < 0) cl = 0;
        if (ct < 0) ct = 0;
        if (cr > (int64_t)panel_w) cr = (int64_t)panel_w;
        if (cb > (int64_t)panel_h) cb = (int64_t)panel_h;
        if (cr <= cl || cb <= ct) {
            continue;
        }

        csrc_l = (int64_t)p->src_l + ((cl - (int64_t)p->dst_l) * src_w) / dst_w;
        csrc_t = (int64_t)p->src_t + ((ct - (int64_t)p->dst_t) * src_h) / dst_h;
        csrc_r = (int64_t)p->src_r - (((int64_t)p->dst_r - cr) * src_w) / dst_w;
        csrc_b = (int64_t)p->src_b - (((int64_t)p->dst_b - cb) * src_h) / dst_h;
        if (csrc_l < 0 || csrc_t < 0 || csrc_r <= csrc_l || csrc_b <= csrc_t ||
            csrc_r > 16384 || csrc_b > 16384) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        final_sw = (uint32_t)(csrc_r - csrc_l);
        final_sh = (uint32_t)(csrc_b - csrc_t);
        final_dw = (uint32_t)(cr - cl);
        final_dh = (uint32_t)(cb - ct);

        if (is_yuv) {
            if (((uint32_t)csrc_l & 1U) != 0U || ((uint32_t)csrc_t & 1U) != 0U ||
                (final_sw & 1U) != 0U || (final_sh & 1U) != 0U ||
                (final_dw & 1U) != 0U || (final_dh & 1U) != 0U ||
                final_sw < 2U || final_sh < 2U || final_dw < 2U || final_dh < 2U) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
        }

        /* Scale factor <= 4x in both directions (v1.2.5.0 DPU10 policy). */
        if ((uint64_t)final_dw > (uint64_t)final_sw * 4ULL ||
            (uint64_t)final_sw > (uint64_t)final_dw * 4ULL ||
            (uint64_t)final_dh > (uint64_t)final_sh * 4ULL ||
            (uint64_t)final_sh > (uint64_t)final_dh * 4ULL) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }
        scaled = (final_sw != final_dw || final_sh != final_dh) ? 1U : 0U;
        needs_vig = (is_yuv || scaled) ? 1U : 0U;
        if (needs_vig && (final_sw < 2U || final_sh < 2U ||
                          final_dw < 2U || final_dh < 2U)) {
            if (out_failing_plane) *out_failing_plane = i;
            return 0;
        }

        alpha_en = (p->alpha_blend != 0U && mpo_format_has_alpha(p->format)) ? 1U : 0U;
        src_img_w = p->surf_w ? p->surf_w : (uint32_t)csrc_r;
        src_img_h = p->surf_h ? p->surf_h : (uint32_t)csrc_b;

        if (is_ubwc) {
            uint64_t ubwc_total = (uint64_t)p->ubwc_total_bytes;
            if (src_img_w < (uint32_t)csrc_r || src_img_h < (uint32_t)csrc_b ||
                !a740_dpu9_ubwc_covers(ubwc_total, p->ubwc_pixel_offset,
                                       p->ubwc_pixel_pitch, p->ubwc_flag_pitch,
                                       (uint64_t)src_img_w, (uint64_t)src_img_h)) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            if (p->bo_size > 0ULL && p->bo_size < ubwc_total) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            if (p->iova_base != 0U &&
                (uint64_t)p->iova_base + (uint64_t)p->ubwc_pixel_offset > 0xFFFFFFFFULL) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            src0_addr = p->iova_base ? (p->iova_base + p->ubwc_pixel_offset) : 0U;
            src1_addr = 0U;
            src2_addr = p->iova_base;
            ystride0 = p->ubwc_pixel_pitch & 0xFFFFU;
            ystride1 = p->ubwc_flag_pitch & 0xFFFFU;
            ubwc_hbb = p->ubwc_hbb ? p->ubwc_hbb : DPU9_UBWC_DEFAULT_HBB;
        } else if (is_yuv) {
            uint32_t bpp = (p->format == A740_MPO_FMT_P010) ? 2U : 1U;
            uint32_t min_pitch = (uint32_t)csrc_r * bpp;
            uint32_t uv_p = p->uv_pitch ? p->uv_pitch : p->pitch_bytes;
            uint32_t off_h = p->surf_h ? p->surf_h : (uint32_t)csrc_b;
            uint64_t uv_off64 = p->uv_offset ? (uint64_t)p->uv_offset
                                             : (uint64_t)p->pitch_bytes * (uint64_t)off_h;
            if (p->pitch_bytes < min_pitch || p->pitch_bytes > 65535U ||
                p->pitch_bytes == 0U || uv_p < min_pitch || uv_p > 65535U ||
                uv_off64 == 0ULL || uv_off64 > 0xFFFFFFFFULL) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            if (p->bo_size > 0ULL) {
                uint64_t y_end = (uint64_t)p->pitch_bytes * (uint64_t)csrc_b;
                uint64_t uv_end = uv_off64 + (uint64_t)uv_p *
                                  (((uint64_t)csrc_b + 1ULL) / 2ULL);
                if (y_end > p->bo_size || uv_end > p->bo_size) {
                    if (out_failing_plane) *out_failing_plane = i;
                    return 0;
                }
            }
            if (p->iova_base != 0U &&
                (uint64_t)p->iova_base + uv_off64 > 0xFFFFFFFFULL) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            src0_addr = p->iova_base;
            src1_addr = p->iova_base + (uint32_t)uv_off64;
            ystride0 = (p->pitch_bytes & 0xFFFFU) | ((uv_p & 0xFFFFU) << 16);
        } else {
            uint32_t bpp = is_fp16 ? 8U : 4U;
            uint32_t min_pitch = (uint32_t)csrc_r * bpp;
            if (p->pitch_bytes < min_pitch || p->pitch_bytes > 65535U ||
                p->pitch_bytes == 0U) {
                if (out_failing_plane) *out_failing_plane = i;
                return 0;
            }
            if (p->bo_size > 0ULL) {
                uint64_t rgb_end = (uint64_t)p->pitch_bytes * (uint64_t)csrc_b;
                if (rgb_end > p->bo_size) {
                    if (out_failing_plane) *out_failing_plane = i;
                    return 0;
                }
            }
            src0_addr = p->iova_base;
            src1_addr = 0U;
            src2_addr = 0U;
            ystride0 = p->pitch_bytes & 0xFFFFU;
        }

        l = &layers[vis_cnt];
        mpo_zero_mem(l, sizeof(*l));
        l->orig_idx = i;
        l->layer_index = p->layer_index;
        l->format = p->format;
        l->color_space = p->color_space;
        l->alpha_en = alpha_en;
        l->blend_op = alpha_en ? DPU9_MPO_BLEND_OP_PREMULTI : DPU9_MPO_BLEND_OP_OPAQUE;
        l->is_yuv = (uint8_t)is_yuv;
        l->is_ubwc = (uint8_t)is_ubwc;
        l->is_10bit = (uint8_t)is_10bit;
        l->is_fp16 = (uint8_t)is_fp16;
        l->needs_vig = (uint8_t)needs_vig;
        l->scaled = (uint8_t)scaled;
        l->csc_mode = is_yuv ? mpo_select_csc_mode_d10(p->color_space) : (uint8_t)A740_CSC_NONE;
        l->transfer = mpo_cs_to_transfer(p->color_space);
        l->src_x = (uint32_t)csrc_l;
        l->src_y = (uint32_t)csrc_t;
        l->src_w = final_sw;
        l->src_h = final_sh;
        l->dst_x = (uint32_t)cl;
        l->dst_y = (uint32_t)ct;
        l->dst_w = final_dw;
        l->dst_h = final_dh;
        l->src_img_w = src_img_w;
        l->src_img_h = src_img_h;
        l->src0_addr = src0_addr;
        l->src1_addr = src1_addr;
        l->src2_addr = src2_addr;
        l->ystride0 = ystride0;
        l->ystride1 = ystride1;
        l->ubwc_hbb = ubwc_hbb;
        vis_cnt++;
    }

    if (vis_cnt == 0U) {
        return 0;
    }

    /* Sort descending LayerIndex: ord[0] = bottom-most -> stage 5, top -> stage 5+N-1. */
    for (uint32_t a = 0U; a < vis_cnt; a++) {
        ord[a] = layers[a];
    }
    for (uint32_t a = 0U; a + 1U < vis_cnt; a++) {
        for (uint32_t b = a + 1U; b < vis_cnt; b++) {
            if (ord[b].layer_index > ord[a].layer_index) {
                D10_LAYER tmp = ord[a];
                ord[a] = ord[b];
                ord[b] = tmp;
            }
        }
    }

    /* Generate 1..4 per-slice requests per layer (4 x 750px slices). */
    for (uint32_t rank = 0U; rank < vis_cnt; rank++) {
        const D10_LAYER *l = &ord[rank];
        uint32_t s_first = l->dst_x / A740_D10_SLICE_W;
        uint32_t s_last = (l->dst_x + l->dst_w - 1U) / A740_D10_SLICE_W;
        for (uint32_t s = s_first; s <= s_last && s < 4U; s++) {
            uint32_t lx0 = s * A740_D10_SLICE_W;
            uint32_t lx1 = lx0 + A740_D10_SLICE_W;
            uint32_t ox0 = (l->dst_x > lx0) ? l->dst_x : lx0;
            uint32_t ox1 = (l->dst_x + l->dst_w < lx1) ? (l->dst_x + l->dst_w) : lx1;
            D10_REQ *rq;
            if (ox0 >= ox1) {
                continue;
            }
            if (n_req >= (DPU9_MPO_MAX_PLANES * 4U)) {
                if (out_failing_plane) *out_failing_plane = l->orig_idx;
                return 0;
            }
            rq = &reqs[n_req];
            mpo_zero_mem(rq, sizeof(*rq));
            rq->layer_rank = (uint8_t)rank;
            rq->layer_index = (uint8_t)l->layer_index;
            rq->slice = (uint8_t)s;
            rq->need_vig = l->needs_vig;
            rq->pipe = -1;
            rq->ox0 = ox0;
            rq->ox1 = ox1;
            if (!d10_req_geom(rq, l, ox0, ox1)) {
                if (out_failing_plane) *out_failing_plane = l->orig_idx;
                return 0;
            }
            n_req++;
        }
    }
    if (n_req == 0U || n_req > A740_D10_PIPE_COUNT) {
        if (out_failing_plane && n_req > 0U) {
            *out_failing_plane = ord[0].orig_idx;
        }
        return 0;
    }

    /* Pass 1: VIG-requiring requests -> local VIG[slice], else borrow lowest VIG. */
    {
        uint32_t used = 0U;
        uint8_t slice_assigned = 0U;
        for (uint32_t r = 0U; r < n_req; r++) {
            if (!reqs[r].need_vig) {
                continue;
            }
            {
                uint32_t s = reqs[r].slice;
                int32_t pick = -1;
                if ((used & (1U << s)) == 0U) {
                    pick = (int32_t)s;
                } else {
                    for (uint32_t p = 0U; p < 4U; p++) {
                        if ((used & (1U << p)) == 0U) {
                            pick = (int32_t)p;
                            break;
                        }
                    }
                }
                if (pick < 0) {
                    if (out_failing_plane) *out_failing_plane = reqs[r].layer_index;
                    return 0;
                }
                reqs[r].pipe = (int8_t)pick;
                used |= (1U << pick);
            }
        }
        for (uint32_t r = 0U; r < n_req; r++) {
            if (reqs[r].pipe >= 0) {
                slice_assigned |= (uint8_t)(1U << reqs[r].slice);
            }
        }

        /* Pass 2: unscaled RGB -> local VIG[slice] if its slice is still empty,
         * else local DMA[slice] (p=4+slice). */
        for (uint32_t r = 0U; r < n_req; r++) {
            uint32_t s;
            if (reqs[r].pipe >= 0) {
                continue;
            }
            s = reqs[r].slice;
            if ((slice_assigned & (1U << s)) == 0U && (used & (1U << s)) == 0U) {
                reqs[r].pipe = (int8_t)s;
                used |= (1U << s);
                slice_assigned |= (uint8_t)(1U << s);
            } else if ((used & (1U << (4U + s))) == 0U) {
                reqs[r].pipe = (int8_t)(4U + s);
                used |= (1U << (4U + s));
                slice_assigned |= (uint8_t)(1U << s);
            }
        }

        /* Pass 3: borrow idle DMA0..3 (p=4..7), then idle VIG0..3 (p=0..3).
         * DMA4/5 (p=8/9) belong to CTL1/DP Target 1 and are NEVER considered. */
        for (uint32_t r = 0U; r < n_req; r++) {
            int32_t pick = -1;
            if (reqs[r].pipe >= 0) {
                continue;
            }
            for (uint32_t p = 4U; p < A740_D10_PIPE_COUNT; p++) {
                if ((used & (1U << p)) == 0U) {
                    pick = (int32_t)p;
                    break;
                }
            }
            if (pick < 0) {
                for (uint32_t p = 0U; p < 4U; p++) {
                    if ((used & (1U << p)) == 0U) {
                        pick = (int32_t)p;
                        break;
                    }
                }
            }
            if (pick < 0) {
                if (out_failing_plane) *out_failing_plane = reqs[r].layer_index;
                return 0;
            }
            reqs[r].pipe = (int8_t)pick;
            used |= (1U << pick);
        }

        /* Always-on src_split pipe-order repair: within each split-LM pair
         * (slices 0/1 or 2/3) of the same stage, left X must have lower
         * pipePriority than right X. */
        for (uint32_t a = 0U; a < n_req; a++) {
            for (uint32_t b = a + 1U; b < n_req; b++) {
                uint32_t left, right;
                if (reqs[a].layer_rank != reqs[b].layer_rank ||
                    (reqs[a].slice / 2U) != (reqs[b].slice / 2U)) {
                    continue;
                }
                left = (reqs[a].ox0 <= reqs[b].ox0) ? a : b;
                right = (left == a) ? b : a;
                if (k_Dpu10Pipes[(uint32_t)reqs[left].pipe].prio >
                    k_Dpu10Pipes[(uint32_t)reqs[right].pipe].prio) {
                    int8_t tmp = reqs[left].pipe;
                    reqs[left].pipe = reqs[right].pipe;
                    reqs[right].pipe = tmp;
                }
            }
        }
    }

    /* Hard invariant: every assigned pipe must be 0..7. */
    for (uint32_t r = 0U; r < n_req; r++) {
        if (reqs[r].pipe < 0 || (uint32_t)reqs[r].pipe >= A740_D10_PIPE_COUNT) {
            if (out_failing_plane) *out_failing_plane = reqs[r].layer_index;
            return 0;
        }
    }

    if (!out_plan) {
        return 1;
    }

    out_plan->valid = 1U;
    out_plan->d10 = 1U;
    out_plan->panel_w = panel_w;
    out_plan->panel_h = panel_h;
    out_plan->stage_count = vis_cnt;
    out_plan->pipe_count = 0U;
    for (uint32_t s = 0U; s < DPU9_MPO_MAX_PLANES; s++) {
        out_plan->stage_blend_op[s] = DPU9_MPO_BLEND_OP_OPAQUE;
        out_plan->stage_const_alpha[s] = DPU9_MPO_BLEND_ALPHA_OPAQUE;
    }
    for (uint32_t q = 0U; q < 2U; q++) {
        out_plan->d10_ctl_pair[q][0] = (1U << 24); /* BORDER_OUT */
    }
    for (uint32_t rank = 0U; rank < vis_cnt; rank++) {
        out_plan->stage_blend_op[rank] = ord[rank].blend_op;
        out_plan->stage_const_alpha[rank] = DPU9_MPO_BLEND_ALPHA_OPAQUE;
    }

    for (uint32_t r = 0U; r < n_req; r++) {
        const D10_LAYER *l = &ord[reqs[r].layer_rank];
        uint32_t p = (uint32_t)reqs[r].pipe;
        uint32_t stage = A740_D10_STAGE_BASE + (uint32_t)reqs[r].layer_rank;
        A740_MPO_HW_PIPE *hp = &out_plan->pipes[out_plan->pipe_count];

        d10_fill_hw_pipe(hp, l, &reqs[r], p, (uint32_t)reqs[r].layer_rank);
        d10_encode_stage(out_plan->d10_ctl_pair[reqs[r].slice / 2U], p, stage);

        out_plan->fetch_pipe_active |= hp->fetch_bit;
        out_plan->sspp_flush_mask |= hp->flush_bit;
        out_plan->layer_flush_mask[l->layer_index] |= hp->flush_bit;
        out_plan->layer_visible_mask |= (1U << l->layer_index);
        if (hp->is_ubwc) {
            out_plan->ubwc_pipe_mask |= (1U << p);
        }
        out_plan->pipe_count++;
    }
    return 1;
}
/* ============================================================================
 * Hardware Register Commit (Fast-Path iFlip vs Full Atomic Stage Commit)
 * ========================================================================== */
static void mpo_write_csc10(const A740_MPO_HW_IO *io, uint32_t sspp_off, uint8_t csc_mode)
{
    const DPU9_CSC10_CFG *cfg = NULL;
    uint32_t base = sspp_off + DPU9_MPO_VIG_CSC10_COEFF_OFF;

    if (csc_mode == (uint8_t)A740_CSC_NONE) {
        mpo_wr32(io, sspp_off + DPU9_MPO_VIG_CSC10_OP_MODE, 0U);
        return;
    }
    if (csc_mode == (uint8_t)A740_CSC_601L) {
        cfg = &k_Csc10_601L;
    } else if (csc_mode == (uint8_t)A740_CSC_709F) {
        cfg = &k_Csc10_709F;
    } else if (csc_mode == (uint8_t)A740_CSC_2020L) {
        cfg = &k_Csc10_2020L;
    } else if (csc_mode == (uint8_t)A740_CSC_2020F) {
        cfg = &k_Csc10_2020F;
    } else {
        cfg = &k_Csc10_709L;
    }

    /* Mainline dpu_hw_util.c:dpu_hw_csc_setup(..., csc10=true) */
    mpo_wr32(io, base + 0x00U, ((cfg->mv[0] >> 7) & 0x1FFFU) | (((cfg->mv[1] >> 7) & 0x1FFFU) << 16));
    mpo_wr32(io, base + 0x04U, ((cfg->mv[2] >> 7) & 0x1FFFU) | (((cfg->mv[3] >> 7) & 0x1FFFU) << 16));
    mpo_wr32(io, base + 0x08U, ((cfg->mv[4] >> 7) & 0x1FFFU) | (((cfg->mv[5] >> 7) & 0x1FFFU) << 16));
    mpo_wr32(io, base + 0x0CU, ((cfg->mv[6] >> 7) & 0x1FFFU) | (((cfg->mv[7] >> 7) & 0x1FFFU) << 16));
    mpo_wr32(io, base + 0x10U, ((cfg->mv[8] >> 7) & 0x1FFFU));

    mpo_wr32(io, base + 0x14U, (cfg->pre_lv[0] << 16) | cfg->pre_lv[1]);
    mpo_wr32(io, base + 0x18U, (cfg->pre_lv[2] << 16) | cfg->pre_lv[3]);
    mpo_wr32(io, base + 0x1CU, (cfg->pre_lv[4] << 16) | cfg->pre_lv[5]);

    mpo_wr32(io, base + 0x20U, (cfg->post_lv[0] << 16) | cfg->post_lv[1]);
    mpo_wr32(io, base + 0x24U, (cfg->post_lv[2] << 16) | cfg->post_lv[3]);
    mpo_wr32(io, base + 0x28U, (cfg->post_lv[4] << 16) | cfg->post_lv[5]);

    mpo_wr32(io, base + 0x2CU, cfg->pre_bv[0]);
    mpo_wr32(io, base + 0x30U, cfg->pre_bv[1]);
    mpo_wr32(io, base + 0x34U, cfg->pre_bv[2]);

    mpo_wr32(io, base + 0x38U, cfg->post_bv[0]);
    mpo_wr32(io, base + 0x3CU, cfg->post_bv[1]);
    mpo_wr32(io, base + 0x40U, cfg->post_bv[2]);

    /* Enable 10-bit CSC with YUV source data format (VIG_CSC_10_EN | VIG_CSC_10_SRC_DATAFMT) */
    mpo_wr32(io, sspp_off + DPU9_MPO_VIG_CSC10_OP_MODE, 0x3U);
}

void a740_mpo_invalidate_hw(A740_MPO_LUT_CACHE *cache, A740_MPO_FRAME_PLAN *active)
{
    cache->index[A740_PIPE_VIG0] = A740_MPO_LUT_COLD;
    cache->index[A740_PIPE_VIG1] = A740_MPO_LUT_COLD;
    if (active) active->needs_reprogram = 1U;
}

static void mpo_program_rgb_lut(const A740_MPO_HW_IO *io, const A740_MPO_HW_PIPE *hp,
                                uint32_t qbase)
{
    A740_MPO_LUT_CACHE *cache = io->lut_cache;
    mpo_wr32(io, qbase + DPU9_MPO_QSEED_DIR_WEIGHT, hp->qseed_dir_weight);
    if (cache && cache->index[hp->pipe_id] == hp->qseed_lut_idx) return;

    for (uint32_t i = 0U; i < 33U; ++i) {
        mpo_wr32(io, qbase + DPU9_MPO_QSEED_Y_SEP_LUT + 4U * i, k_Qseed4RgbUpscaleLut[i]);
    }
    mpo_wr32(io, qbase + DPU9_MPO_QSEED_COEF_LUT_CTRL, 1U);
    if (cache && io->wr32) cache->index[hp->pipe_id] = hp->qseed_lut_idx;
}

static void mpo_program_sspp_full(const A740_MPO_HW_IO *io, const A740_MPO_HW_PIPE *hp)
{
    uint32_t off = hp->sspp_off;
    uint32_t src_wh = ((hp->src_h & 0xFFFFU) << 16) | (hp->src_w & 0xFFFFU);
    uint32_t img_wh = ((hp->src_img_h & 0xFFFFU) << 16) | (hp->src_img_w & 0xFFFFU);
    uint32_t src_xy = ((hp->src_y & 0xFFFFU) << 16) | (hp->src_x & 0xFFFFU);
    uint32_t out_wh = ((hp->out_h & 0xFFFFU) << 16) | (hp->out_w & 0xFFFFU);
    uint32_t out_xy = ((hp->out_y & 0xFFFFU) << 16) | (hp->out_x & 0xFFFFU);
    uint32_t op_mode = hp->is_ubwc
                     ? (DPU9_SRC_OP_BWC_EN | DPU9_SRC_OP_PE_OVERRIDE)
                     : DPU9_SRC_OP_PE_OVERRIDE;

    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_SIZE,     src_wh);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_XY,       src_xy);
    mpo_wr32(io, off + DPU9_MPO_SSPP_OUT_SIZE,     out_wh);
    mpo_wr32(io, off + DPU9_MPO_SSPP_OUT_XY,       out_xy);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_IMG_SIZE, img_wh);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC0_ADDR,    hp->src0_addr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC1_ADDR,    hp->src1_addr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC2_ADDR,    hp->src2_addr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC3_ADDR,    0U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_YSTRIDE0, hp->ystride0);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_YSTRIDE1, hp->ystride1);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_FORMAT,   hp->src_format);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_UNPACK,   hp->src_unpack);
    mpo_wr32(io, off + DPU9_MPO_SSPP_UBWC_STATIC,  hp->ubwc_static_ctrl);
    mpo_wr32(io, off + DPU9_MPO_SSPP_FETCH_CONFIG, hp->fetch_config ? hp->fetch_config : DPU9_FETCH_CFG_RESET);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_OP_MODE,  op_mode);
    mpo_wr32(io, off + DPU9_MPO_SSPP_UBWC_ERR_STAT, DPU9_UBWC_ERR_CLEAR_BIT);
    mpo_wr32(io, off + DPU9_MPO_SSPP_DECIMATION,   0U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_MULTIRECT,    0U);

    /* Mandatory SW Pixel Extension (dpu_hw_sspp.c:dpu_hw_sspp_setup_pe_config) */
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C0_LR,     hp->pe_c0_lr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C0_TB,     hp->pe_c0_tb);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C0_REQ,    hp->pe_c0_req);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C1C2_LR,   hp->pe_c1c2_lr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C1C2_TB,   hp->pe_c1c2_tb);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C1C2_REQ,  hp->pe_c1c2_req);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C3_LR,     hp->pe_c3_lr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C3_TB,     hp->pe_c3_tb);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C3_REQ,    hp->pe_c3_req);

    /* SM8550 ABL-verified linear QoS LUT + CDP preload (live Xiaomi Pad 6S Pro DPU9 baseline) */
    mpo_wr32(io, off + DPU9_MPO_SSPP_DANGER_LUT,   0x0000FFFFU);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SAFE_LUT,     0x0000FF00U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_CREQ_LUT_0,   0x44556666U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_CREQ_LUT_1,   0x00112233U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_QOS_CTRL,     0x00000001U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_CDP_CNTL,     0x0000000FU);

    /* VIG-only QSEED4 scaler & CSC10 (NEVER touch on DMA pipes whose len == 0x344!) */
    if (hp->is_vig) {
        uint32_t qbase = off + DPU9_MPO_VIG_QSEED_BASE;
        if (hp->scaler_en) {
            if (hp->qseed_de_enabled) {
                mpo_wr32(io, qbase + DPU9_MPO_QSEED_DE_SHARPEN,     hp->qseed_de_sharpen);
                mpo_wr32(io, qbase + DPU9_MPO_QSEED_DE_SHARPEN_CTL, hp->qseed_de_sharpen_ctl);
                mpo_wr32(io, qbase + DPU9_MPO_QSEED_DE_SHAPE_CTL,   hp->qseed_de_shape_ctl);
                mpo_wr32(io, qbase + DPU9_MPO_QSEED_DE_THRESHOLD,   hp->qseed_de_threshold);
                mpo_wr32(io, qbase + DPU9_MPO_QSEED_DE_ADJUST_A,    hp->qseed_de_adjust_a);
                mpo_wr32(io, qbase + DPU9_MPO_QSEED_DE_ADJUST_B,    hp->qseed_de_adjust_b);
                mpo_wr32(io, qbase + DPU9_MPO_QSEED_DE_ADJUST_C,    hp->qseed_de_adjust_c);
            }
            if (hp->qseed_lut_required) mpo_program_rgb_lut(io, hp, qbase);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_INIT_YH, hp->phase_init_yh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_INIT_YV, hp->phase_init_yv);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_INIT_UH, hp->phase_init_uh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_INIT_UV, hp->phase_init_uv);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_STEP_YH, hp->phase_step_yh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_STEP_YV, hp->phase_step_yv);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_STEP_UH, hp->phase_step_uh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_STEP_UV, hp->phase_step_uv);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PRELOAD,       hp->qseed_preload);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_SRC_Y_RGB,     hp->qseed_src_y_wh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_SRC_UV,        hp->src_uv_wh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_DST_SIZE,      out_wh);
        }
        mpo_wr32(io, qbase + DPU9_MPO_QSEED_OP_MODE, hp->qseed_op_mode);
        mpo_write_csc10(io, off, hp->csc_mode);
    }
}

static int mpo_pe_equal(const A740_MPO_HW_PIPE *a, const A740_MPO_HW_PIPE *b)
{
    return a->pe_c0_lr == b->pe_c0_lr && a->pe_c0_tb == b->pe_c0_tb && a->pe_c0_req == b->pe_c0_req &&
           a->pe_c1c2_lr == b->pe_c1c2_lr && a->pe_c1c2_tb == b->pe_c1c2_tb && a->pe_c1c2_req == b->pe_c1c2_req &&
           a->pe_c3_lr == b->pe_c3_lr && a->pe_c3_tb == b->pe_c3_tb && a->pe_c3_req == b->pe_c3_req;
}

/* A VIG filter or extension change needs a full commit, even with identical
 * layer routing. DMA resizes remain local to their SSPP. */
static int mpo_scaler_equal(const A740_MPO_HW_PIPE *a, const A740_MPO_HW_PIPE *b)
{
    return a->scaler_en == b->scaler_en && a->qseed_op_mode == b->qseed_op_mode &&
           (!a->scaler_en || (a->out_w == b->out_w && a->out_h == b->out_h)) &&
           mpo_pe_equal(a, b) &&
           a->phase_init_yh == b->phase_init_yh && a->phase_init_yv == b->phase_init_yv &&
           a->phase_init_uh == b->phase_init_uh && a->phase_init_uv == b->phase_init_uv &&
           a->phase_step_yh == b->phase_step_yh && a->phase_step_yv == b->phase_step_yv &&
           a->phase_step_uh == b->phase_step_uh && a->phase_step_uv == b->phase_step_uv &&
           a->qseed_preload == b->qseed_preload && a->qseed_src_y_wh == b->qseed_src_y_wh &&
           a->src_uv_wh == b->src_uv_wh && a->qseed_dir_weight == b->qseed_dir_weight &&
           a->qseed_de_sharpen == b->qseed_de_sharpen && a->qseed_de_sharpen_ctl == b->qseed_de_sharpen_ctl &&
           a->qseed_de_shape_ctl == b->qseed_de_shape_ctl && a->qseed_de_threshold == b->qseed_de_threshold &&
           a->qseed_de_adjust_a == b->qseed_de_adjust_a && a->qseed_de_adjust_b == b->qseed_de_adjust_b &&
           a->qseed_de_adjust_c == b->qseed_de_adjust_c && a->qseed_de_enabled == b->qseed_de_enabled &&
           a->qseed_lut_idx == b->qseed_lut_idx && a->qseed_lut_required == b->qseed_lut_required;
}

static int mpo_plans_mixer_routing_equal(const A740_MPO_FRAME_PLAN *a, const A740_MPO_FRAME_PLAN *b)
{
    if (!a || !b || !a->valid || !b->valid || b->needs_reprogram) {
        return 0;
    }
    if (a->panel_w != b->panel_w || a->panel_h != b->panel_h ||
        a->stage_count != b->stage_count || a->pipe_count != b->pipe_count ||
        a->lm_color3_mask != b->lm_color3_mask ||
        a->fetch_pipe_active != b->fetch_pipe_active ||
        a->ubwc_pipe_mask != b->ubwc_pipe_mask) {
        return 0;
    }
    for (uint32_t i = 0U; i < 5U; i++) {
        if (a->ctl_layer[i] != b->ctl_layer[i]) return 0;
    }
    for (uint32_t s = 0U; s < DPU9_MPO_MAX_PLANES; s++) {
        if (a->stage_blend_op[s] != b->stage_blend_op[s] ||
            a->stage_const_alpha[s] != b->stage_const_alpha[s]) {
            return 0;
        }
    }
    for (uint32_t p = 0U; p < a->pipe_count; p++) {
        const A740_MPO_HW_PIPE *pa = &a->pipes[p];
        const A740_MPO_HW_PIPE *pb = &b->pipes[p];
        if (pa->pipe_id != pb->pipe_id || pa->stage_idx != pb->stage_idx ||
            pa->layer_index != pb->layer_index || pa->is_vig != pb->is_vig ||
            (pa->is_vig && !mpo_scaler_equal(pa, pb))) {
            return 0;
        }
    }
    return 1;
}

static int mpo_pipe_geometry_equal(const A740_MPO_HW_PIPE *pa, const A740_MPO_HW_PIPE *pb)
{
    return (pa->is_yuv == pb->is_yuv && pa->is_ubwc == pb->is_ubwc &&
            pa->alpha_en == pb->alpha_en &&
            pa->is_fp16 == pb->is_fp16 && pa->is_10bit == pb->is_10bit &&
            pa->ucsc_op_mode == pb->ucsc_op_mode && pa->fp16_op_mode == pb->fp16_op_mode &&
            pa->csc_mode == pb->csc_mode && (pa->is_vig || mpo_pe_equal(pa, pb)) &&
            pa->src_x == pb->src_x && pa->src_y == pb->src_y &&
            pa->src_w == pb->src_w && pa->src_h == pb->src_h &&
            pa->src_img_w == pb->src_img_w && pa->src_img_h == pb->src_img_h &&
            pa->out_x == pb->out_x && pa->out_y == pb->out_y &&
            pa->out_w == pb->out_w && pa->out_h == pb->out_h &&
            pa->src_format == pb->src_format && pa->src_unpack == pb->src_unpack &&
            pa->ubwc_static_ctrl == pb->ubwc_static_ctrl &&
            pa->fetch_config == pb->fetch_config &&
            pa->ystride1 == pb->ystride1) ? 1 : 0;
}

static int mpo_pipe_addr_equal(const A740_MPO_HW_PIPE *pa, const A740_MPO_HW_PIPE *pb)
{
    return (pa->src0_addr == pb->src0_addr &&
            pa->src1_addr == pb->src1_addr &&
            pa->src2_addr == pb->src2_addr &&
            pa->ystride0  == pb->ystride0 &&
            pa->ystride1  == pb->ystride1) ? 1 : 0;
}

uint32_t a740_mpo_compute_write_flush_mask(
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan
)
{
    if (!plan || !plan->valid) {
        return 0U;
    }
    if (mpo_plans_mixer_routing_equal(plan, prev_plan)) {
        uint32_t fm = 0U;
        for (uint32_t p = 0U; p < plan->pipe_count; p++) {
            const A740_MPO_HW_PIPE *np = &plan->pipes[p];
            const A740_MPO_HW_PIPE *op = &prev_plan->pipes[p];
            if (!mpo_pipe_geometry_equal(np, op) || !mpo_pipe_addr_equal(np, op)) {
                fm |= np->flush_bit;
            }
        }
        return fm;
    }
    {
        uint32_t prev_flush = (prev_plan && prev_plan->valid) ? prev_plan->sspp_flush_mask : 0U;
        return plan->sspp_flush_mask | prev_flush |
               DPU9_MPO_FLUSH_LM0 | DPU9_MPO_FLUSH_LM1 | DPU9_MPO_FLUSH_CTL;
    }
}

/* The panel's four MPO stages use mix 2..5. Use the next stage even when
 * fewer planes are visible so a DIRQL reconfiguration never moves the cursor.
 * DP uses BASE (mix 1), with separate local coordinates on LM2 and LM3. */
#define PANEL_CURSOR_MIX (DPU9_MPO_MAX_PLANES + 2u)
#define PANEL_CURSOR_FETCH (1u << 4)

static void cursor_blend(const A740_MPO_HW_IO *io, uint32_t lm, uint32_t mix)
{
    uint32_t stage = lm + DPU9_MPO_LM_STAGE0_BASE + (mix - 2u) * DPU9_MPO_LM_STAGE_STRIDE;
    mpo_wr32(io, stage + DPU9_MPO_LM_BLEND_ALPHA, DPU9_MPO_BLEND_ALPHA_OPAQUE);
    mpo_wr32(io, stage + DPU9_MPO_LM_BLEND_OP, DPU9_MPO_BLEND_OP_PREMULTI);
}

int a740_cursor_commit(const A740_MPO_HW_IO *io, int dp, int dual,
                       const A740_CURSOR_PLAN *plan, uint32_t old_mask, uint32_t pa)
{
    uint32_t ctl = dp ? DPU9_CTL2_OFFSET : DPU9_MPO_CTL0_OFF;
    uint32_t mix = dp ? 2u : PANEL_CURSOR_MIX;
    uint32_t mixers = dp ? ((1u << 8) | (dual ? 1u << 9 : 0u)) :
                            DPU9_MPO_FLUSH_LM0 | DPU9_MPO_FLUSH_LM1;
    uint32_t flush = 0;
    if (!(old_mask | plan->mask)) return 1;
    if (mpo_rd32(io, ctl + DPU9_MPO_CTL_FLUSH) & a740_cursor_pending_mask(dp, dual))
        return 0;

    for (unsigned i = 0; i < (dp && dual ? 2u : 1u); ++i) {
        uint8_t id = !dp ? A740_PIPE_DMA4 : i ? A740_PIPE_DMA3 : A740_PIPE_DMA5;
        const A740_CURSOR_SLICE *r = &plan->slice[i];
        if (plan->mask & (1u << i)) {
            A740_MPO_HW_PIPE hp;
            mpo_fill_hw_pipe(&hp, id, (uint8_t)(mix - 2), 0, A740_MPO_FMT_A8R8G8B8,
                             1, A740_CSC_NONE, 0, 0, r->sx, r->sy, r->w, r->h,
                             A740_CURSOR_SIZE, A740_CURSOR_SIZE, r->dx, r->dy, r->w, r->h,
                             pa, 0, 0, A740_CURSOR_STRIDE, 0, NULL);
            mpo_program_sspp_full(io, &hp);
            flush |= hp.flush_bit;
        }
    }
    if (old_mask != plan->mask) {
        uint32_t fetch = mpo_rd32(io, ctl + DPU9_MPO_CTL_FETCH_PIPE_ACT);
        for (unsigned i = 0; i < (!dp || dual ? 2u : 1u); ++i) {
            uint32_t lm = dp ? (i ? DPU9_LM3_OFFSET : DPU9_LM2_OFFSET)
                             : (i ? DPU9_MPO_LM1_OFF : DPU9_MPO_LM0_OFF);
            uint32_t ext = dp ? (i ? DPU9_CTL_LAYER_EXT2_LM3 : DPU9_CTL_LAYER_EXT4_LM2)
                              : (i ? DPU9_MPO_CTL_LAYER_EXT4_LM1 : DPU9_MPO_CTL_LAYER_EXT4_LM0);
            uint32_t bit = dp ? (1u << (i ? 3 : 5)) : PANEL_CURSOR_FETCH;
            uint32_t shift = dp ? 4u : 0u;
            uint32_t route = mpo_rd32(io, ctl + ext) & ~(15u << shift);
            uint32_t alpha = 1u << (mix - 1);
            uint32_t op = mpo_rd32(io, lm + DPU9_MPO_LM_OP_MODE) & ~alpha;
            fetch &= ~bit;
            if (plan->mask & (dp ? 1u << i : 1u)) {
                cursor_blend(io, lm, mix);
                op |= alpha;
                route |= mix << shift;
                fetch |= bit;
            }
            mpo_wr32(io, lm + DPU9_MPO_LM_OP_MODE, op);
            mpo_wr32(io, ctl + ext, route);
        }
        mpo_wr32(io, ctl + DPU9_MPO_CTL_FETCH_PIPE_ACT, fetch);
        flush |= mixers | DPU9_MPO_FLUSH_CTL;
    }
    /* Trigger only our changes. As for independent MPO flips, never echo
     * another SSPP's pending bits back into the self-clearing trigger. */
    mpo_wr32(io, ctl + DPU9_MPO_CTL_FLUSH, flush);
    return 1;
}

void a740_mpo_commit_plan_ex(
    const A740_MPO_HW_IO *io,
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan,
    uint32_t orig_lm0_op,
    uint32_t orig_lm1_op,
    A740_MPO_COMMIT_RESULT *out_res,
    int panel_cursor
)
{
    A740_MPO_COMMIT_RESULT res;
    mpo_zero_mem(&res, sizeof(res));

    if (!io || !plan || !plan->valid) {
        if (out_res) *out_res = res;
        return;
    }

    /* When routing, blending and scaling are stable, flush only the changed
     * SSPPs so independent layers can still latch in the same VBlank. */
    if (mpo_plans_mixer_routing_equal(plan, prev_plan)) {
        uint32_t flush_mask = 0U;
        for (uint32_t p = 0U; p < plan->pipe_count; p++) {
            const A740_MPO_HW_PIPE *np = &plan->pipes[p];
            const A740_MPO_HW_PIPE *op = &prev_plan->pipes[p];
            if (!mpo_pipe_geometry_equal(np, op)) {
                mpo_program_sspp_full(io, np);
                flush_mask |= np->flush_bit;
                res.layer_flushed_mask |= (1U << np->layer_index);
            } else if (!mpo_pipe_addr_equal(np, op)) {
                mpo_wr32(io, np->sspp_off + DPU9_MPO_SSPP_SRC0_ADDR, np->src0_addr);
                if (np->is_yuv) {
                    mpo_wr32(io, np->sspp_off + DPU9_MPO_SSPP_SRC1_ADDR, np->src1_addr);
                } else if (np->is_ubwc) {
                    mpo_wr32(io, np->sspp_off + DPU9_MPO_SSPP_SRC2_ADDR, np->src2_addr);
                    mpo_wr32(io, np->sspp_off + DPU9_MPO_SSPP_SRC_YSTRIDE1, np->ystride1);
                }
                mpo_wr32(io, np->sspp_off + DPU9_MPO_SSPP_SRC_YSTRIDE0, np->ystride0);
                flush_mask |= np->flush_bit;
                res.layer_flushed_mask |= (1U << np->layer_index);
            }
        }
        if (flush_mask != 0U) {
            mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_FLUSH, flush_mask);
            res.flush_written = flush_mask;
        }
        res.fast_iflip = 1U;
        if (out_res) *out_res = res;
        return;
    }

    /* Full Atomic Composition Reconfig:
     * 1. Program all active SSPP pipes */
    for (uint32_t p = 0U; p < plan->pipe_count; p++) {
        mpo_program_sspp_full(io, &plan->pipes[p]);
        res.layer_flushed_mask |= (1U << plan->pipes[p].layer_index);
    }

    /* Keep cursor routing out of the cached primary plan and layer fences. */
    uint32_t ext4 = plan->ctl_layer[4], fetch = plan->fetch_pipe_active;
    uint32_t color3 = plan->lm_color3_mask;
    if (panel_cursor) {
        ext4 |= PANEL_CURSOR_MIX;
        fetch |= PANEL_CURSOR_FETCH;
        color3 |= 1u << (PANEL_CURSOR_MIX - 1u);
        cursor_blend(io, DPU9_MPO_LM0_OFF, PANEL_CURSOR_MIX);
        cursor_blend(io, DPU9_MPO_LM1_OFF, PANEL_CURSOR_MIX);
    }

    /* 2. Program LM_0 and LM_1 (identical blend stages, LM_0 bit31=0, LM_1 bit31=1 SPLIT_LEFT_RIGHT) */
    {
        uint32_t lm_wh = ((plan->panel_h & 0xFFFFU) << 16) | ((plan->panel_w / 2U) & 0xFFFFU);
        uint32_t lm0_op = (orig_lm0_op & (1U << 30)) | color3;
        uint32_t lm1_op = (orig_lm1_op & (1U << 30)) | (1U << 31) | color3;

        mpo_wr32(io, DPU9_MPO_LM0_OFF + DPU9_MPO_LM_OUT_SIZE,       lm_wh);
        mpo_wr32(io, DPU9_MPO_LM0_OFF + DPU9_MPO_LM_BORDER_COLOR_0, 0U);
        mpo_wr32(io, DPU9_MPO_LM0_OFF + DPU9_MPO_LM_BORDER_COLOR_1, 0U);

        mpo_wr32(io, DPU9_MPO_LM1_OFF + DPU9_MPO_LM_OUT_SIZE,       lm_wh);
        mpo_wr32(io, DPU9_MPO_LM1_OFF + DPU9_MPO_LM_BORDER_COLOR_0, 0U);
        mpo_wr32(io, DPU9_MPO_LM1_OFF + DPU9_MPO_LM_BORDER_COLOR_1, 0U);

        for (uint32_t s = 0U; s < DPU9_MPO_MAX_PLANES; s++) {
            uint32_t st_off = DPU9_MPO_LM_STAGE0_BASE + s * DPU9_MPO_LM_STAGE_STRIDE;
            mpo_wr32(io, DPU9_MPO_LM0_OFF + st_off + DPU9_MPO_LM_BLEND_ALPHA, plan->stage_const_alpha[s]);
            mpo_wr32(io, DPU9_MPO_LM0_OFF + st_off + DPU9_MPO_LM_BLEND_OP,    plan->stage_blend_op[s]);
            mpo_wr32(io, DPU9_MPO_LM1_OFF + st_off + DPU9_MPO_LM_BLEND_ALPHA, plan->stage_const_alpha[s]);
            mpo_wr32(io, DPU9_MPO_LM1_OFF + st_off + DPU9_MPO_LM_BLEND_OP,    plan->stage_blend_op[s]);
        }

        mpo_wr32(io, DPU9_MPO_LM0_OFF + DPU9_MPO_LM_OP_MODE, lm0_op);
        mpo_wr32(io, DPU9_MPO_LM1_OFF + DPU9_MPO_LM_OP_MODE, lm1_op);
    }

    /* 3. Program CTL_0 blendstage routing (identical stage_cfg on LM_0 and LM_1 for Source Split)
     *    and CTL_FETCH_PIPE_ACTIVE, then trigger ONE atomic CTL_FLUSH! */
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_LM0,      plan->ctl_layer[0]);
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_EXT_LM0,  plan->ctl_layer[1]);
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_EXT2_LM0, plan->ctl_layer[2]);
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_EXT3_LM0, plan->ctl_layer[3]);
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_EXT4_LM0, ext4);

    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_LM1,      plan->ctl_layer[0]);
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_EXT_LM1,  plan->ctl_layer[1]);
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_EXT2_LM1, plan->ctl_layer[2]);
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_EXT3_LM1, plan->ctl_layer[3]);
    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_LAYER_EXT4_LM1, ext4);

    mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_FETCH_PIPE_ACT, fetch);

    {
        uint32_t prev_flush = (prev_plan && prev_plan->valid) ? prev_plan->sspp_flush_mask : 0U;
        uint32_t flush_val = plan->sspp_flush_mask | prev_flush |
                             DPU9_MPO_FLUSH_LM0 | DPU9_MPO_FLUSH_LM1 | DPU9_MPO_FLUSH_CTL;
        mpo_wr32(io, DPU9_MPO_CTL0_OFF + DPU9_MPO_CTL_FLUSH, flush_val);
        res.flush_written = flush_val;
        res.full_reconfig = 1U;
    }

    if (out_res) *out_res = res;
}

uint32_t a740_mpo_observe_ubwc_errors(
    const A740_MPO_HW_IO *io,
    const A740_MPO_FRAME_PLAN *plan,
    A740_UBWC_ERR_STATE *err_state
)
{
    uint32_t hits = 0U;
    if (!io || !io->rd32 || !plan || !plan->valid || plan->ubwc_pipe_mask == 0U) {
        return 0U;
    }
    for (uint32_t p = 0U; p < plan->pipe_count; p++) {
        const A740_MPO_HW_PIPE *hp = &plan->pipes[p];
        uint32_t err;
        if (!hp->is_ubwc) {
            continue;
        }
        err = mpo_rd32(io, hp->sspp_off + DPU9_MPO_SSPP_UBWC_ERR_STAT);
        if (err != 0U) {
            if (err_state) {
                (void)a740_ubwc_err_observe(err_state, (uint32_t)hp->pipe_id, err);
            }
            mpo_wr32(io, hp->sspp_off + DPU9_MPO_SSPP_UBWC_ERR_STAT, DPU9_UBWC_ERR_CLEAR_BIT);
            hits++;
        }
    }
    return hits;
}

/* ============================================================================
 * SM8650 DPU 10.0 Target-0 Commit Engine (v1.2.5.0)
 * ========================================================================== */
static void mpo_program_d10_sspp_full(const A740_MPO_HW_IO *io, const A740_MPO_HW_PIPE *hp)
{
    uint32_t off = hp->sspp_off;
    uint32_t src_wh = ((hp->src_h & 0xFFFFU) << 16) | (hp->src_w & 0xFFFFU);
    uint32_t img_wh = ((hp->src_img_h & 0xFFFFU) << 16) | (hp->src_img_w & 0xFFFFU);
    uint32_t src_xy = ((hp->src_y & 0xFFFFU) << 16) | (hp->src_x & 0xFFFFU);
    uint32_t out_wh = ((hp->out_h & 0xFFFFU) << 16) | (hp->out_w & 0xFFFFU);
    uint32_t out_xy = ((hp->out_y & 0xFFFFU) << 16) | (hp->out_x & 0xFFFFU);
    uint32_t op_mode = hp->is_ubwc
                     ? (DPU9_SRC_OP_BWC_EN | DPU9_SRC_OP_PE_OVERRIDE)
                     : DPU9_SRC_OP_PE_OVERRIDE;

    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_SIZE,      src_wh);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_IMG_SIZE,  img_wh);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_XY,        src_xy);
    mpo_wr32(io, off + DPU9_MPO_SSPP_OUT_SIZE,      out_wh);
    mpo_wr32(io, off + DPU9_MPO_SSPP_OUT_XY,        out_xy);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC0_ADDR,     hp->src0_addr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC1_ADDR,     hp->is_yuv ? hp->src1_addr : 0U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC2_ADDR,     hp->is_ubwc ? hp->src2_addr : 0U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC3_ADDR,     0U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_YSTRIDE0,  hp->ystride0);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_YSTRIDE1,  hp->is_ubwc ? hp->ystride1 : 0U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_FORMAT,    hp->src_format);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_UNPACK,    hp->src_unpack);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_OP_MODE,   op_mode);
    mpo_wr32(io, off + DPU9_MPO_SSPP_UBWC_STATIC,   hp->ubwc_static_ctrl);
    mpo_wr32(io, off + DPU9_MPO_SSPP_FETCH_CONFIG,
             hp->fetch_config ? hp->fetch_config : DPU10_MPO_FETCH_CFG_LINEAR);
    mpo_wr32(io, off + 0x12CU, (1U << 31));
    mpo_wr32(io, off + 0x138U, (1U << 31)); /* W1C sticky UBWC error status */
    mpo_wr32(io, off + 0x170U, 0U);         /* MULTIRECT off (one rect per pipe) */

    /* Mandatory SW Pixel Extension on EVERY active pipe (incl. unscaled DMA). */
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C0_LR,      hp->pe_c0_lr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C0_TB,      hp->pe_c0_tb);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C0_REQ,     hp->pe_c0_req);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C1C2_LR,    hp->pe_c1c2_lr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C1C2_TB,    hp->pe_c1c2_tb);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C1C2_REQ,   hp->pe_c1c2_req);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C3_LR,      hp->pe_c3_lr);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C3_TB,      hp->pe_c3_tb);
    mpo_wr32(io, off + DPU9_MPO_SSPP_PE_C3_REQ,     hp->pe_c3_req);

    /* QoS LUT / CDP (same DPU9 baseline values). */
    mpo_wr32(io, off + DPU9_MPO_SSPP_DANGER_LUT,    0x0000FFFFU);
    mpo_wr32(io, off + DPU9_MPO_SSPP_SAFE_LUT,      0x0000FF00U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_CREQ_LUT_0,    0x44556666U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_CREQ_LUT_1,    0x00112233U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_QOS_CTRL,      0x00000001U);
    mpo_wr32(io, off + DPU9_MPO_SSPP_CDP_CNTL,      0x0000000FU);

    /* Color processing (REC0): FP16 +0x200, UCSC +0x700. */
    mpo_wr32(io, off + DPU10_MPO_SSPP_FP16_OP_MODE, hp->fp16_op_mode);
    mpo_wr32(io, off + DPU10_MPO_SSPP_UCSC_OP_MODE, hp->ucsc_op_mode);

    /* VIG-only QSEED4/QSEED4-LITE + CSC10; DMA0..3 length 0x34C ends before 0xA00. */
    if (hp->is_vig) {
        uint32_t qbase = off + DPU9_MPO_VIG_QSEED_BASE;
        if (hp->scaler_en) {
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_INIT_YH, hp->phase_init_yh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_INIT_YV, hp->phase_init_yv);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_INIT_UH, hp->phase_init_uh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_INIT_UV, hp->phase_init_uv);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_STEP_YH, hp->phase_step_yh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_STEP_YV, hp->phase_step_yv);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_STEP_UH, hp->phase_step_uh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PHASE_STEP_UV, hp->phase_step_uv);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_PRELOAD,       hp->qseed_preload);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_SRC_Y_RGB,     hp->qseed_src_y_wh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_SRC_UV,        hp->src_uv_wh);
            mpo_wr32(io, qbase + DPU9_MPO_QSEED_DST_SIZE,      out_wh);
        }
        mpo_wr32(io, qbase + DPU9_MPO_QSEED_OP_MODE, hp->qseed_op_mode);
        mpo_write_csc10(io, off, hp->csc_mode);
    }
}

static int mpo_d10_routing_equal(const A740_MPO_FRAME_PLAN *a, const A740_MPO_FRAME_PLAN *b)
{
    if (!a || !b || !a->valid || !b->valid || !a->d10 || !b->d10 || b->needs_reprogram) {
        return 0;
    }
    if (a->panel_w != b->panel_w || a->panel_h != b->panel_h ||
        a->stage_count != b->stage_count || a->pipe_count != b->pipe_count ||
        a->fetch_pipe_active != b->fetch_pipe_active ||
        a->ubwc_pipe_mask != b->ubwc_pipe_mask) {
        return 0;
    }
    for (uint32_t q = 0U; q < 2U; q++) {
        for (uint32_t r = 0U; r < 5U; r++) {
            if (a->d10_ctl_pair[q][r] != b->d10_ctl_pair[q][r]) {
                return 0;
            }
        }
    }
    for (uint32_t s = 0U; s < DPU9_MPO_MAX_PLANES; s++) {
        if (a->stage_blend_op[s] != b->stage_blend_op[s] ||
            a->stage_const_alpha[s] != b->stage_const_alpha[s]) {
            return 0;
        }
    }
    for (uint32_t p = 0U; p < a->pipe_count; p++) {
        const A740_MPO_HW_PIPE *pa = &a->pipes[p];
        const A740_MPO_HW_PIPE *pb = &b->pipes[p];
        if (pa->pipe_id != pb->pipe_id || pa->stage_idx != pb->stage_idx ||
            pa->layer_index != pb->layer_index || pa->is_vig != pb->is_vig ||
            pa->is_yuv != pb->is_yuv || pa->is_ubwc != pb->is_ubwc ||
            pa->is_fp16 != pb->is_fp16 || pa->is_10bit != pb->is_10bit ||
            pa->alpha_en != pb->alpha_en || pa->csc_mode != pb->csc_mode ||
            pa->scaler_en != pb->scaler_en ||
            pa->src_format != pb->src_format || pa->src_unpack != pb->src_unpack ||
            pa->ubwc_static_ctrl != pb->ubwc_static_ctrl ||
            pa->fetch_config != pb->fetch_config ||
            pa->ucsc_op_mode != pb->ucsc_op_mode ||
            pa->fp16_op_mode != pb->fp16_op_mode) {
            return 0;
        }
        if (pa->is_vig) {
            if (!mpo_scaler_equal(pa, pb)) {
                return 0;
            }
        }
        if (pa->src_x != pb->src_x || pa->src_y != pb->src_y ||
            pa->src_w != pb->src_w || pa->src_h != pb->src_h ||
            pa->src_img_w != pb->src_img_w || pa->src_img_h != pb->src_img_h ||
            pa->out_x != pb->out_x || pa->out_y != pb->out_y ||
            pa->out_w != pb->out_w || pa->out_h != pb->out_h ||
            pa->ystride1 != pb->ystride1 ||
            (pa->is_vig ? 0 : (pa->pe_c0_lr != pb->pe_c0_lr ||
                               pa->pe_c0_tb != pb->pe_c0_tb ||
                               pa->pe_c0_req != pb->pe_c0_req ||
                               pa->pe_c1c2_lr != pb->pe_c1c2_lr ||
                               pa->pe_c1c2_tb != pb->pe_c1c2_tb ||
                               pa->pe_c1c2_req != pb->pe_c1c2_req ||
                               pa->pe_c3_lr != pb->pe_c3_lr ||
                               pa->pe_c3_tb != pb->pe_c3_tb ||
                               pa->pe_c3_req != pb->pe_c3_req))) {
            return 0;
        }
    }
    return 1;
}

uint32_t a740_d10_mpo_compute_write_flush_mask(
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan
)
{
    if (!plan || !plan->valid || !plan->d10) {
        if (prev_plan && prev_plan->valid && prev_plan->d10) {
            return prev_plan->sspp_flush_mask | A740_D10_FLUSH_LM0123;
        }
        return 0U;
    }
    if (!prev_plan || !prev_plan->valid || !prev_plan->d10 ||
        !mpo_d10_routing_equal(plan, prev_plan)) {
        return plan->sspp_flush_mask |
               (prev_plan ? prev_plan->sspp_flush_mask : 0U) |
               A740_D10_FLUSH_LM0123 | A740_D10_FLUSH_INTF;
    }
    {
        uint32_t fm = 0U;
        for (uint32_t p = 0U; p < plan->pipe_count; p++) {
            const A740_MPO_HW_PIPE *np = &plan->pipes[p];
            const A740_MPO_HW_PIPE *op = &prev_plan->pipes[p];
            if (!mpo_pipe_geometry_equal(np, op) || !mpo_pipe_addr_equal(np, op)) {
                fm |= np->flush_bit;
            }
        }
        return fm;
    }
}

void a740_d10_mpo_commit_plan_ex(
    const A740_MPO_HW_IO *io,
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan,
    const uint32_t orig_lm_op[4],
    A740_MPO_COMMIT_RESULT *out_res
)
{
    A740_MPO_COMMIT_RESULT res;

    mpo_zero_mem(&res, sizeof(res));
    if (!io || !io->wr32 || !plan || !plan->valid || !plan->d10 ||
        plan->pipe_count > A740_D10_PIPE_COUNT) {
        if (out_res) *out_res = res;
        return;
    }
    for (uint32_t p = 0U; p < plan->pipe_count; p++) {
        if (plan->pipes[p].pipe_id >= A740_D10_PIPE_COUNT) {
            if (out_res) *out_res = res;
            return;
        }
    }

    if (!prev_plan || !prev_plan->valid || !prev_plan->d10 ||
        !mpo_d10_routing_equal(plan, prev_plan)) {
        uint32_t flush_mask;

        for (uint32_t p = 0U; p < plan->pipe_count; p++) {
            mpo_program_d10_sspp_full(io, &plan->pipes[p]);
        }

        /* All 4 LMs: 750px slice output, border black, stages 5..8 blend,
         * split-LM OP_MODE bit31 forced on odd LMs only. */
        for (uint32_t m = 0U; m < 4U; m++) {
            uint32_t lm = A740_D10_LM_BASE + m * A740_D10_LM_STRIDE;
            uint32_t orig = orig_lm_op ? orig_lm_op[m] : ((m & 1U) ? (1U << 31) : 0U);
            uint32_t lm_op = (orig & ~(1U << 31)) | ((m & 1U) ? (1U << 31) : 0U);

            mpo_wr32(io, lm + A740_D10_LM_OUT_SIZE,
                     ((plan->panel_h & 0xFFFFU) << 16) | (A740_D10_SLICE_W & 0xFFFFU));
            mpo_wr32(io, lm + A740_D10_LM_BORDER_COLOR_0, 0U);
            mpo_wr32(io, lm + A740_D10_LM_BORDER_COLOR_1, 0U);
            for (uint32_t s = 0U; s < 4U; s++) {
                uint32_t st = lm + DPU9_MPO_LM_STAGE0_BASE +
                              (A740_D10_STAGE_BASE - 2U + s) * DPU9_MPO_LM_STAGE_STRIDE;
                mpo_wr32(io, st + DPU9_MPO_LM_BLEND_ALPHA, plan->stage_const_alpha[s]);
                mpo_wr32(io, st + DPU9_MPO_LM_BLEND_OP,    plan->stage_blend_op[s]);
            }
            mpo_wr32(io, lm + A740_D10_LM_OP_MODE, lm_op);
        }

        /* CTL0 paired LAYER/EXT..EXT4: LM0=LM1 = pair0, LM2=LM3 = pair1. */
        for (uint32_t m = 0U; m < 4U; m++) {
            uint32_t q = m / 2U;
            mpo_wr32(io, A740_D10_CTL_LAYER(m),      plan->d10_ctl_pair[q][0]);
            mpo_wr32(io, A740_D10_CTL_LAYER_EXT(m),  plan->d10_ctl_pair[q][1]);
            mpo_wr32(io, A740_D10_CTL_LAYER_EXT2(m), plan->d10_ctl_pair[q][2]);
            mpo_wr32(io, A740_D10_CTL_LAYER_EXT3(m), plan->d10_ctl_pair[q][3]);
            mpo_wr32(io, A740_D10_CTL_LAYER_EXT4(m), plan->d10_ctl_pair[q][4]);
        }
        mpo_wr32(io, A740_D10_CTL0_OFF + A740_D10_CTL_FETCH_ACT_OFF,
                 plan->fetch_pipe_active);

        /* Note (v1.2.5.1 silicon-verified on OPD2404): do NOT set BIT(31) (A740_D10_FLUSH_CTL)
         * on CTL0 without active sub-flush registers — bit 31 never self-clears on VBlank and
         * causes DispWaitCtlFlushCleared timeout (flush=0x80000000) -> TDR 0x117. */
        flush_mask = plan->sspp_flush_mask |
                     (prev_plan ? prev_plan->sspp_flush_mask : 0U) |
                     A740_D10_FLUSH_LM0123 | A740_D10_FLUSH_INTF;
        mpo_wr32(io, A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF, flush_mask);
        res.flush_written = flush_mask;
        res.full_reconfig = 1U;
        res.layer_flushed_mask = plan->layer_visible_mask;
    } else {
        uint32_t flush_mask = 0U;
        uint32_t layer_flushed = 0U;

        for (uint32_t p = 0U; p < plan->pipe_count; p++) {
            const A740_MPO_HW_PIPE *np = &plan->pipes[p];
            const A740_MPO_HW_PIPE *op = &prev_plan->pipes[p];
            if (!mpo_pipe_geometry_equal(np, op)) {
                mpo_program_d10_sspp_full(io, np);
                flush_mask |= np->flush_bit;
                layer_flushed |= (1U << np->layer_index);
            } else if (!mpo_pipe_addr_equal(np, op)) {
                uint32_t off = np->sspp_off;
                mpo_wr32(io, off + DPU9_MPO_SSPP_SRC0_ADDR, np->src0_addr);
                if (np->is_yuv) {
                    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC1_ADDR, np->src1_addr);
                } else if (np->is_ubwc) {
                    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC2_ADDR, np->src2_addr);
                    mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_YSTRIDE1, np->ystride1);
                }
                mpo_wr32(io, off + DPU9_MPO_SSPP_SRC_YSTRIDE0, np->ystride0);
                flush_mask |= np->flush_bit;
                layer_flushed |= (1U << np->layer_index);
            }
        }
        if (flush_mask != 0U) {
            mpo_wr32(io, A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF, flush_mask);
        }
        res.flush_written = flush_mask;
        res.full_reconfig = 0U;
        res.fast_iflip = 1U;
        res.layer_flushed_mask = layer_flushed;
    }

    if (out_res) *out_res = res;
}
