/*
 * disp_mpo.h - Mainline-Aligned SM8550 DPU 9.0 Multi-Plane Overlay (MPO3)
 *              & Dual-LM Source-Split Planner + Register Commit Engine
 *
 * 100% freestanding pure C (zero OS headers, zero CRT, zero float): compiles
 * identically inside Adreno740.sys (WDDM 2.7 ARM64 KMD) and macOS/Linux
 * ASan+UBSan host unit tests (tests/test_disp_mpo_host.c).
 *
 * Hardware target: Qualcomm SM8550 DPU 9.0 (drivers/gpu/drm/msm/disp/dpu1/)
 *   - Target 0 Dual-DSI 3048x2032 @ 120 Hz: LM_0 + LM_1 (Source Split) -> CTL_0
 *   - 4 SSPP pairs reserved for Target 0 (ZERO conflict with DP Target 1 VIG2/VIG3):
 *       Pair 0: VIG0 (0x04000) + VIG1 (0x06000) [RGB, YUV NV12 CSC10, QSEED4 0.25x..8x]
 *       Pair 1: DMA0 (0x24000) + DMA1 (0x26000) [1:1 RGB/BGRA/RGBA + Alpha + Clipping]
 *       Pair 2: DMA2 (0x28000) + DMA3 (0x2A000) [1:1 RGB/BGRA/RGBA + Alpha + Clipping]
 *       Pair 3: DMA4 (0x2C000) + DMA5 (0x2E000) [1:1 RGB/BGRA/RGBA + Alpha + Clipping]
 *   - Z-order mapping (WDDM MPO3 -> DPU9 LM Blend Stages):
 *       WDDM LayerIndex 0 = TOP-MOST -> highest active DPU_STAGE_{N-1}
 *       WDDM highest LayerIndex = BOTTOM-MOST -> DPU_STAGE_0 (over BORDER_OUT)
 */
#ifndef A740_DISP_MPO_H
#define A740_DISP_MPO_H

#include <stdint.h>
#include <stddef.h>
#include "disp_ubwc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * SM8550 DPU 9.0 Verified Hardware Constants (mainline dpu_9_0_sm8550.h)
 * ========================================================================== */
#define DPU9_MPO_MAX_PLANES          4U
#define DPU9_MPO_MAX_HW_PIPES        8U  /* 4 pairs x 2 pipes */

/* SSPP pipe indices in Target 0 pool (never includes VIG2/VIG3 owned by DP Target 1) */
typedef enum _A740_DPU9_PIPE_ID {
    A740_PIPE_VIG0 = 0,
    A740_PIPE_VIG1 = 1,
    A740_PIPE_DMA0 = 2,
    A740_PIPE_DMA1 = 3,
    A740_PIPE_DMA2 = 4,
    A740_PIPE_DMA3 = 5,
    A740_PIPE_DMA4 = 6,
    A740_PIPE_DMA5 = 7,
    A740_PIPE_COUNT = 8
} A740_DPU9_PIPE_ID;

/* ---- SM8650 DPU 10.0 Target-0 pool (PadDpuRm.h p=0..7; NEVER p>=8) ----
 * p=8/9 (DMA4/DMA5) plus LM4/5 and CTL1 belong to the DisplayPort Target 1
 * (dp.c) and must NEVER be enumerated or touched by the DPU10 MPO planner/commit. */
#define A740_D10_PIPE_COUNT          8U
#define A740_D10_MPO_MAX_PLANES      4U
#define A740_D10_SLICE_W             750U
#define A740_D10_PAIR_W              1500U

typedef enum _A740_D10_PIPE_ID {
    A740_D10_PIPE_VIG0 = 0,
    A740_D10_PIPE_VIG1 = 1,
    A740_D10_PIPE_VIG2 = 2,
    A740_D10_PIPE_VIG3 = 3,
    A740_D10_PIPE_DMA0 = 4,
    A740_D10_PIPE_DMA1 = 5,
    A740_D10_PIPE_DMA2 = 6,
    A740_D10_PIPE_DMA3 = 7,  /* DMA4/5 (8,9) belong to CTL1/DP */
    A740_D10_PIPE_MAX  = 8
} A740_D10_PIPE_ID;

#define A740_D10_CTL0_OFF            0x15000U
#define A740_D10_CTL_LAYER(m)        (A740_D10_CTL0_OFF + (m) * 4U) /* m=0..3 */
#define A740_D10_CTL_LAYER_EXT(m)    (A740_D10_CTL0_OFF + 0x40U + (m) * 4U)
#define A740_D10_CTL_LAYER_EXT2(m)   (A740_D10_CTL0_OFF + 0x70U + (m) * 4U)
#define A740_D10_CTL_LAYER_EXT3(m)   (A740_D10_CTL0_OFF + 0xA0U + (m) * 4U)
#define A740_D10_CTL_LAYER_EXT4(m)   (A740_D10_CTL0_OFF + 0xB8U + (m) * 4U)
#define A740_D10_CTL_FLUSH_OFF       0x018U
#define A740_D10_CTL_FETCH_ACT_OFF   0x0FCU
#define A740_D10_LM_BASE             0x44000U
#define A740_D10_LM_STRIDE           0x1000U
#define A740_D10_LM_OP_MODE          0x000U
#define A740_D10_LM_OUT_SIZE         0x004U
#define A740_D10_LM_BORDER_COLOR_0   0x008U
#define A740_D10_LM_BORDER_COLOR_1   0x010U
#define A740_D10_LM_STAGE0_BASE      0x020U
#define A740_D10_LM_STAGE_STRIDE     0x018U
#define A740_D10_LM_BLEND_OP         0x000U
#define A740_D10_LM_BLEND_ALPHA      0x004U
#define A740_D10_STAGE_BASE          5U    /* bottom layer CTL stage; 5..8 = 4 layers */

#define A740_D10_FLUSH_VIG0123       0x00040007U /* VIG0=0,VIG1=1,VIG2=2,VIG3=18 */
#define A740_D10_FLUSH_DMA0123       0x03001800U /* DMA0=11,DMA1=12,DMA2=24,DMA3=25 */
#define A740_D10_FLUSH_LM0123        0x000003C0U /* LM0..3 = bits 6..9 */
#define A740_D10_FLUSH_INTF          (1U << 17)  /* ref frame-sync bit; DP INTF0 */
#define A740_D10_FLUSH_CTL           (1U << 31)  /* CTL commit (dp.c / bringup / color) */
#define A740_D10_FETCH_VIG0123       0x000F0000U
#define A740_D10_FETCH_DMA0123       0x0000000FU

/* SSPP_SRC_FORMAT / UNPACK extras (PadDpuColor.h:29-100, PadDpuVideo.inc:56-62) */
#define DPU10_MPO_FMT_A2B10G10R10_LIN 0x000277FFU /* 0x000237FF | BIT(14) DX */
#define DPU10_MPO_FMT_FP16_LIN        0x000337FFU /* 0x000237FF | BIT(16) */
#define DPU10_MPO_FMT_NV12            0x0192923FU /* (3<<23)|(2<<19)|(1<<15)|(1<<12)|(1<<9)|0x3F|BIT(17) */
#define DPU10_MPO_FMT_P010            0x0194D23FU /* same |BIT(14)|BIT(18), no BIT(17) */
#define DPU10_MPO_UNPACK_BGRA         0x03020001U
#define DPU10_MPO_UNPACK_RGBA         0x03010002U
#define DPU10_MPO_UNPACK_UBWC         0x03010002U
#define DPU10_MPO_UNPACK_YUV          0x00000201U
#define DPU10_MPO_FETCH_CFG_LINEAR    0x000C0087U /* encode_fetch_config(HBB=16) */
#define DPU10_MPO_SSPP_FP16_OP_MODE   0x200U
#define DPU10_MPO_SSPP_UCSC_OP_MODE   0x700U

/* MDP sub-block offsets relative to MDP_BASE_PA = 0x0AE01000 */
#define DPU9_MPO_CTL0_OFF            0x15000U
#define DPU9_MPO_LM0_OFF             0x44000U
#define DPU9_MPO_LM1_OFF             0x45000U

#define DPU9_MPO_SSPP_VIG0_OFF       0x04000U
#define DPU9_MPO_SSPP_VIG1_OFF       0x06000U
#define DPU9_MPO_SSPP_DMA0_OFF       0x24000U
#define DPU9_MPO_SSPP_DMA1_OFF       0x26000U
#define DPU9_MPO_SSPP_DMA2_OFF       0x28000U
#define DPU9_MPO_SSPP_DMA3_OFF       0x2A000U
#define DPU9_MPO_SSPP_DMA4_OFF       0x2C000U
#define DPU9_MPO_SSPP_DMA5_OFF       0x2E000U

/* CTL_0 register offsets (mainline dpu_hw_ctl.c) */
#define DPU9_MPO_CTL_LAYER_LM0       0x000U
#define DPU9_MPO_CTL_LAYER_LM1       0x004U
#define DPU9_MPO_CTL_FLUSH           0x018U
#define DPU9_MPO_CTL_LAYER_EXT_LM0   0x040U
#define DPU9_MPO_CTL_LAYER_EXT_LM1   0x044U
#define DPU9_MPO_CTL_LAYER_EXT2_LM0  0x070U
#define DPU9_MPO_CTL_LAYER_EXT2_LM1  0x074U
#define DPU9_MPO_CTL_LAYER_EXT3_LM0  0x0A0U
#define DPU9_MPO_CTL_LAYER_EXT3_LM1  0x0A4U
#define DPU9_MPO_CTL_LAYER_EXT4_LM0  0x0B8U
#define DPU9_MPO_CTL_LAYER_EXT4_LM1  0x0BCU
#define DPU9_MPO_CTL_FETCH_PIPE_ACT  0x0FCU

#define DPU9_MPO_CTL_BORDER_OUT      (1U << 24)
#define DPU9_MPO_FLUSH_VIG0          (1U << 0)
#define DPU9_MPO_FLUSH_VIG1          (1U << 1)
#define DPU9_MPO_FLUSH_LM0           (1U << 6)
#define DPU9_MPO_FLUSH_LM1           (1U << 7)
#define DPU9_MPO_FLUSH_DMA0          (1U << 11)
#define DPU9_MPO_FLUSH_DMA1          (1U << 12)
#define DPU9_MPO_FLUSH_DMA4          (1U << 13)
#define DPU9_MPO_FLUSH_DMA5          (1U << 14)
#define DPU9_MPO_FLUSH_CTL           (1U << 17)
#define DPU9_MPO_FLUSH_DMA2          (1U << 24)
#define DPU9_MPO_FLUSH_DMA3          (1U << 25)

/* LM register offsets (mainline dpu_hw_lm.c, sdm845_lm_sblk for DPU 9.0 < v12) */
#define DPU9_MPO_LM_OP_MODE          0x000U
#define DPU9_MPO_LM_OUT_SIZE         0x004U
#define DPU9_MPO_LM_BORDER_COLOR_0   0x008U
#define DPU9_MPO_LM_BORDER_COLOR_1   0x010U
#define DPU9_MPO_LM_STAGE0_BASE      0x020U
#define DPU9_MPO_LM_STAGE_STRIDE     0x018U /* 0x20, 0x38, 0x50, 0x68 */
#define DPU9_MPO_LM_BLEND_OP         0x000U
#define DPU9_MPO_LM_BLEND_ALPHA      0x004U

/* Blend equations (mainline dpu_hw_mdss.h + dpu_crtc.c:_dpu_crtc_setup_blend_cfg)
 * - Opaque: FG*1.0 + BG*0.0  -> FG_CONST(0<<0) | BG_CONST(1<<8) = 0x0100, alpha=0x00FF0000
 * - Premultiplied: FG*1.0 + BG*(1 - FG.a) -> FG_CONST(0<<0) | BG_FG_PIXEL(2<<8) | BG_INV(1<<10) = 0x0600, alpha=0x00FF0000 */
#define DPU9_MPO_BLEND_OP_OPAQUE     0x00000100U
#define DPU9_MPO_BLEND_OP_PREMULTI   0x00000600U
#define DPU9_MPO_BLEND_ALPHA_OPAQUE  0x00FF0000U

/* SSPP register offsets (mainline dpu_hw_sspp.c) */
#define DPU9_MPO_SSPP_SRC_SIZE       0x000U
#define DPU9_MPO_SSPP_SRC_IMG_SIZE   0x004U
#define DPU9_MPO_SSPP_SRC_XY         0x008U
#define DPU9_MPO_SSPP_OUT_SIZE       0x00CU
#define DPU9_MPO_SSPP_OUT_XY         0x010U
#define DPU9_MPO_SSPP_SRC0_ADDR      0x014U
#define DPU9_MPO_SSPP_SRC1_ADDR      0x018U
#define DPU9_MPO_SSPP_SRC2_ADDR      0x01CU
#define DPU9_MPO_SSPP_SRC3_ADDR      0x020U
#define DPU9_MPO_SSPP_SRC_YSTRIDE0   0x024U
#define DPU9_MPO_SSPP_SRC_YSTRIDE1   0x028U
#define DPU9_MPO_SSPP_SRC_FORMAT     0x030U
#define DPU9_MPO_SSPP_SRC_UNPACK     0x034U
#define DPU9_MPO_SSPP_SRC_OP_MODE    0x038U
#define DPU9_MPO_SSPP_UBWC_STATIC    0x044U
#define DPU9_MPO_SSPP_FETCH_CONFIG   0x048U
#define DPU9_MPO_SSPP_DANGER_LUT     0x060U
#define DPU9_MPO_SSPP_SAFE_LUT       0x064U
#define DPU9_MPO_SSPP_QOS_CTRL       0x06CU
#define DPU9_MPO_SSPP_CREQ_LUT_0     0x074U
#define DPU9_MPO_SSPP_CREQ_LUT_1     0x078U
#define DPU9_MPO_SSPP_DECIMATION     0x0B4U
#define DPU9_MPO_SSPP_PE_C0_LR       0x100U
#define DPU9_MPO_SSPP_PE_C0_TB       0x104U
#define DPU9_MPO_SSPP_PE_C0_REQ      0x108U
#define DPU9_MPO_SSPP_PE_C1C2_LR     0x110U
#define DPU9_MPO_SSPP_PE_C1C2_TB     0x114U
#define DPU9_MPO_SSPP_PE_C1C2_REQ    0x118U
#define DPU9_MPO_SSPP_PE_C3_LR       0x120U
#define DPU9_MPO_SSPP_PE_C3_TB       0x124U
#define DPU9_MPO_SSPP_PE_C3_REQ      0x128U
#define DPU9_MPO_SSPP_CDP_CNTL       0x134U
#define DPU9_MPO_SSPP_UBWC_ERR_STAT  0x138U
#define DPU9_MPO_SSPP_MULTIRECT      0x170U

/* VIG-only QSEED4 (scaler_blk.base = 0x0A00) and CSC10 (csc_blk.base = 0x1A00) */
#define DPU9_MPO_VIG_QSEED_BASE      0x0A00U
#define DPU9_MPO_QSEED_HW_VERSION    0x000U
#define DPU9_MPO_QSEED_OP_MODE       0x004U
#define DPU9_MPO_QSEED_PHASE_STEP_YH 0x010U
#define DPU9_MPO_QSEED_PHASE_STEP_YV 0x014U
#define DPU9_MPO_QSEED_PHASE_STEP_UH 0x018U
#define DPU9_MPO_QSEED_PHASE_STEP_UV 0x01CU
#define DPU9_MPO_QSEED_PRELOAD       0x020U
#define DPU9_MPO_QSEED_DE_SHARPEN     0x024U
#define DPU9_MPO_QSEED_DE_SHARPEN_CTL 0x028U
#define DPU9_MPO_QSEED_DE_SHAPE_CTL   0x02CU
#define DPU9_MPO_QSEED_DE_THRESHOLD   0x030U
#define DPU9_MPO_QSEED_DE_ADJUST_A    0x034U
#define DPU9_MPO_QSEED_DE_ADJUST_B    0x038U
#define DPU9_MPO_QSEED_DE_ADJUST_C    0x03CU
#define DPU9_MPO_QSEED_SRC_Y_RGB     0x040U
#define DPU9_MPO_QSEED_SRC_UV        0x044U
#define DPU9_MPO_QSEED_DST_SIZE      0x048U
#define DPU9_MPO_QSEED_COEF_LUT_CTRL 0x04CU
#define DPU9_MPO_QSEED_DIR_WEIGHT    0x060U
#define DPU9_MPO_QSEED_PHASE_INIT_YH 0x090U
#define DPU9_MPO_QSEED_PHASE_INIT_YV 0x094U
#define DPU9_MPO_QSEED_PHASE_INIT_UH 0x098U
#define DPU9_MPO_QSEED_PHASE_INIT_UV 0x09CU
#define DPU9_MPO_QSEED_Y_SEP_LUT     0x100U
#define DPU9_MPO_QSEED_UV_SEP_LUT    0x300U

#define DPU9_MPO_VIG_CSC10_OP_MODE   0x1A00U
#define DPU9_MPO_VIG_CSC10_COEFF_OFF 0x1A04U /* csc_blk.base (0x1A00) + CSC_10BIT_OFFSET (4) */

/* Linear SSPP_SRC_FORMAT / SSPP_SRC_UNPACK_PATTERN (mainline dpu_hw_sspp.c + mdp_format.c) */
#define DPU9_MPO_FMT_RGBX8888        0x000236FFU /* 8bpc, 4bpp, tight, SRCC3_EN=0 */
#define DPU9_MPO_FMT_RGBA8888        0x000237FFU /* 8bpc, 4bpp, tight, SRCC3_EN=1 */
#define DPU9_MPO_FMT_NV12            0x0192923FU /* CHROMA_420(3)<<23 | PSEUDO_PLANAR(2)<<19 | TIGHT(1)<<17 | YUV(1)<<15 | (2-1)<<12 | (2-1)<<9 | 0x3F */

#define DPU9_MPO_UNPACK_BGRA         0x03020001U /* [B, G, R, A] */
#define DPU9_MPO_UNPACK_RGBA         0x03010002U /* [R, G, B, A] */
#define DPU9_MPO_UNPACK_NV12         0x00000201U /* [Cb, Cr] */

/* Portable D3DDDIFORMAT numeric constants (verified against WDK 10.0.26100.0
 * d3dukmdt.h D3DDDIFORMAT: A8R8G8B8=21, X8R8G8B8=22, A2B10G10R10=31,
 * A8B8G8R8=32, X8B8G8R8=33, A16B16G16R16F=113). NV12/P010 are FOURCCs. */
#define A740_MPO_FMT_UNKNOWN         0U
#define A740_MPO_FMT_A8R8G8B8        21U
#define A740_MPO_FMT_X8R8G8B8        22U
#define A740_MPO_FMT_A2B10G10R10     31U
#define A740_MPO_FMT_A8B8G8R8        32U
#define A740_MPO_FMT_X8B8G8R8        33U
#define A740_MPO_FMT_A16B16G16R16F   113U /* verify WDK D3DDDIFMT: 113 */
#define A740_MPO_FMT_NV12            0x3231564EU
#define A740_MPO_FMT_P010            0x30313050U /* FOURCC 'P010'; not in d3dukmdt.h */

/* Portable D3DDDI_COLOR_SPACE_TYPE numeric constants.
 * Verified against WDK 10.0.26100.0 shared/d3dukmdt.h D3DDDI_COLOR_SPACE_TYPE. */
#define A740_CS_RGB_FULL_G22_P709                  0U
#define A740_CS_RGB_FULL_G10_P709                  1U /* linear scRGB */
#define A740_CS_RGB_STUDIO_G22_P709                2U
#define A740_CS_RGB_STUDIO_G22_P2020               3U
#define A740_CS_YCBCR_FULL_G22_P709_X601           5U
#define A740_CS_YCBCR_STUDIO_P601                  6U
#define A740_CS_YCBCR_FULL_P601                    7U
#define A740_CS_YCBCR_STUDIO_P709                  8U
#define A740_CS_YCBCR_FULL_P709                    9U
#define A740_CS_YCBCR_STUDIO_P2020                 10U
#define A740_CS_YCBCR_FULL_P2020                   11U
#define A740_CS_RGB_FULL_G2084_NONE_P2020          12U /* HDR10 PQ */
#define A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020      13U
#define A740_CS_RGB_STUDIO_G2084_NONE_P2020        14U
#define A740_CS_YCBCR_STUDIO_G22_TOPLEFT_P2020     15U
#define A740_CS_YCBCR_STUDIO_G2084_TOPLEFT_P2020   16U
#define A740_CS_RGB_FULL_G22_NONE_P2020            17U
#define A740_CS_YCBCR_STUDIO_GHLG_TOPLEFT_P2020    18U
#define A740_CS_YCBCR_FULL_GHLG_TOPLEFT_P2020      19U
#define A740_CS_RGB_STUDIO_G24_NONE_P709           20U
#define A740_CS_RGB_STUDIO_G24_NONE_P2020          21U
#define A740_CS_YCBCR_STUDIO_G24_LEFT_P709         22U
#define A740_CS_YCBCR_STUDIO_G24_LEFT_P2020        23U
#define A740_CS_YCBCR_STUDIO_G24_TOPLEFT_P2020     24U
/* Short aliases matching the reference PadDpu / spec naming. */
#define A740_CS_RGB_FULL_G10                       A740_CS_RGB_FULL_G10_P709
#define A740_CS_RGB_FULL_G2084_P2020               A740_CS_RGB_FULL_G2084_NONE_P2020
#define A740_CS_RGB_STUDIO_G2084_P2020             A740_CS_RGB_STUDIO_G2084_NONE_P2020
#define A740_CS_RGB_FULL_G22_P2020                 A740_CS_RGB_FULL_G22_NONE_P2020
#define A740_CS_YCBCR_STUDIO_G2084_P2020           A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020
#define A740_CS_YCBCR_STUDIO_TL_P2020              A740_CS_YCBCR_STUDIO_G22_TOPLEFT_P2020
#define A740_CS_YCBCR_STUDIO_TL_G2084_P2020        A740_CS_YCBCR_STUDIO_G2084_TOPLEFT_P2020
#define A740_CS_YCBCR_STUDIO_GHLG_P2020            A740_CS_YCBCR_STUDIO_GHLG_TOPLEFT_P2020
#define A740_CS_YCBCR_FULL_GHLG_P2020              A740_CS_YCBCR_FULL_GHLG_TOPLEFT_P2020

/* CSC preset selector for VIG NV12 / P010 (DPU9 + DPU10) */
typedef enum _A740_DPU9_CSC_MODE {
    A740_CSC_NONE  = 0,
    A740_CSC_601L  = 1,
    A740_CSC_709L  = 2,
    A740_CSC_709F  = 3,
    A740_CSC_2020L = 4,
    A740_CSC_2020F = 5
} A740_DPU9_CSC_MODE;

/* Input descriptor for one WDDM MPO3 plane */
typedef struct _A740_MPO_PLANE_IN {
    uint32_t enabled;
    uint32_t layer_index;    /* WDDM 0 = top-most, higher = lower Z */
    uint32_t format;         /* D3DDDIFORMAT */
    uint32_t is_optimal;     /* 1 if A740_D11_ALLOC_TAG_OPTIMAL -> reject linear scanout */
    uint32_t alpha_blend;    /* DXGK_MULTIPLANE_OVERLAY_BLEND.AlphaBlend (1=Premultiplied) */
    uint32_t rotation;       /* D3DDDI_ROTATION (1 = IDENTITY) */
    uint32_t flip_flags;     /* DXGK_MULTIPLANE_OVERLAY_FLAGS (bit0=VFlip, bit1=HFlip) */
    uint32_t color_space;    /* D3DDDI_COLOR_SPACE_TYPE */

    int32_t  src_l, src_t, src_r, src_b;
    int32_t  dst_l, dst_t, dst_r, dst_b;
    int32_t  clip_l, clip_t, clip_r, clip_b;
    uint32_t has_clip_rect;  /* 1 if ClipRect is valid and should clip DstRect */

    uint32_t surf_w;
    uint32_t surf_h;
    uint32_t pitch_bytes;
    uint32_t uv_offset;      /* For NV12: byte offset of UV plane from BO base (0 -> pitch*surf_h) */
    uint32_t uv_pitch;       /* For NV12: UV row pitch in bytes (0 -> pitch_bytes) */
    uint64_t bo_size;        /* Total BO size for bounds check (0 = skip size check in CheckMPO3) */
    uint32_t iova_base;      /* 32-bit MDSS IOVA (0 allowed in CheckMPO3 validation-only mode) */

    /* SM8550 DPU 9.0 UBWC 4.0 surface descriptor (zero-initialized for linear planes) */
    uint32_t ubwc_active;       /* 1 if verified UBWC 4.0 RGB8888 surface */
    uint32_t ubwc_pixel_offset; /* 4 KiB-aligned macrotile pixel plane offset */
    uint32_t ubwc_pixel_pitch;  /* 256 B-aligned macrotile row pitch */
    uint32_t ubwc_flag_pitch;   /* 64 B-aligned flag row pitch */
    uint32_t ubwc_total_bytes;  /* Total UBWC backing size (flag + pixel planes) */
    uint32_t ubwc_hbb;          /* Highest bank bit (0 -> DPU9_UBWC_DEFAULT_HBB = 16) */
} A740_MPO_PLANE_IN;

void a740_mpo_fit_primary(A740_MPO_PLANE_IN *p, uint32_t W, uint32_t H);
void a740_mpo_fit_primary_ex(A740_MPO_PLANE_IN *p, uint32_t W, uint32_t H, uint32_t stretch_fill);
int a740_mpo_map_to_panel(A740_MPO_PLANE_IN *p, uint32_t sw, uint32_t sh,
                          uint32_t pw, uint32_t ph);
int a740_mpo_map_to_panel_ex(A740_MPO_PLANE_IN *p, uint32_t sw, uint32_t sh,
                             uint32_t pw, uint32_t ph, uint32_t stretch_fill);

/* Planned hardware register configuration for a single active SSPP */
typedef struct _A740_MPO_HW_PIPE {
    uint8_t  pipe_id;        /* A740_DPU9_PIPE_ID (0..7) */
    uint8_t  is_vig;         /* 1 for VIG0/VIG1, 0 for DMA0..5 */
    uint8_t  is_yuv;         /* 1 for NV12 */
    uint8_t  is_ubwc;        /* 1 for UBWC 4.0 RGB8888 */
    uint8_t  alpha_en;       /* 1 if SRCC3_EN set */
    uint8_t  stage_idx;      /* 0..3 -> DPU_STAGE_0..3 (mix = stage_idx + 2) */
    uint8_t  layer_index;    /* Originating WDDM LayerIndex (0..3) */
    uint8_t  scaler_en;      /* 1 if QSEED4 active (scaled or NV12) */
    uint8_t  csc_mode;       /* A740_DPU9_CSC_MODE */

    uint32_t sspp_off;
    uint32_t flush_bit;
    uint32_t fetch_bit;

    uint32_t src_x, src_y, src_w, src_h;
    uint32_t src_img_w, src_img_h;
    uint32_t out_x, out_y, out_w, out_h;
    uint32_t src0_addr;
    uint32_t src1_addr;
    uint32_t src2_addr;
    uint32_t ystride0;
    uint32_t ystride1;
    uint32_t src_format;
    uint32_t src_unpack;
    uint32_t ubwc_static_ctrl;
    uint32_t fetch_config;

    uint32_t pe_c0_lr, pe_c0_tb, pe_c0_req;
    uint32_t pe_c1c2_lr, pe_c1c2_tb, pe_c1c2_req;
    uint32_t pe_c3_lr, pe_c3_tb, pe_c3_req;

    /* QSEED4 fields (used only when is_vig != 0) */
    uint32_t qseed_op_mode;
    uint32_t phase_init_yh, phase_init_yv, phase_init_uh, phase_init_uv;
    uint32_t phase_step_yh;
    uint32_t phase_step_yv;
    uint32_t phase_step_uh;
    uint32_t phase_step_uv;
    uint32_t src_uv_wh;
    uint32_t qseed_preload, qseed_src_y_wh, qseed_dir_weight;
    uint32_t qseed_de_sharpen, qseed_de_sharpen_ctl, qseed_de_shape_ctl, qseed_de_threshold;
    uint32_t qseed_de_adjust_a, qseed_de_adjust_b, qseed_de_adjust_c;
    uint8_t  qseed_lut_idx, qseed_lut_required, qseed_de_enabled;
    uint8_t  is_fp16;        /* 1 = 64bpp half-float linear (0x337FF) */
    uint8_t  is_10bit;       /* 1 = A2B10G10R10 / P010 */
    uint32_t ucsc_op_mode;   /* SSPP +0x700 (REC0); 0 for FP16 pipes */
    uint32_t fp16_op_mode;   /* SSPP +0x200 (REC0); 0 for non-FP16 */
} A740_MPO_HW_PIPE;

/* Complete atomic DPU 9.0 frame plan for Target 0 (LM0 + LM1 -> CTL0) */
typedef struct _A740_MPO_FRAME_PLAN {
    uint32_t valid;
    uint32_t needs_reprogram; /* Retain previous routing/flush bits across power loss. */
    uint32_t panel_w;
    uint32_t panel_h;
    uint32_t stage_count;    /* Number of active LM blend stages (0..4) */
    uint32_t pipe_count;     /* Number of active SSPP pipes (0..8) */

    A740_MPO_HW_PIPE pipes[DPU9_MPO_MAX_HW_PIPES];

    /* Per-stage Layer Mixer blend config (indexed 0..3 for DPU_STAGE_0..3) */
    uint32_t stage_blend_op[DPU9_MPO_MAX_PLANES];
    uint32_t stage_const_alpha[DPU9_MPO_MAX_PLANES];
    uint32_t lm_color3_mask; /* BIT(1..4) for active DPU_STAGE_0..3 */

    /* Identical CTL_LAYER* values written to both LM_0 and LM_1 (Source Split!) */
    uint32_t ctl_layer[5];   /* [0]=CTL_LAYER, [1]=EXT, [2]=EXT2, [3]=EXT3, [4]=EXT4 */
    uint32_t fetch_pipe_active;
    uint32_t sspp_flush_mask;

    /* Per-WDDM-LayerIndex SSPP flush bits (for Independent Flip & VBlank latch tracking) */
    uint32_t layer_flush_mask[DPU9_MPO_MAX_PLANES];
    uint32_t layer_visible_mask; /* Bit (1<<layer_index) for each visible plane */
    uint32_t ubwc_pipe_mask;     /* Bit (1<<pipe_id) for each active UBWC 4.0 SSPP */
    uint32_t d10;                    /* 1 = DPU 10.0 four-slice plan (pipes 0..7) */
    uint32_t d10_ctl_pair[2][5];     /* [pair][LAYER,EXT,EXT2,EXT3,EXT4] for LM{0,1} / LM{2,3} */
} A740_MPO_FRAME_PLAN;

/* Residency belongs to the physical VIGs, independent of the current frame. */
#define A740_MPO_LUT_COLD 0xFFU
typedef struct _A740_MPO_LUT_CACHE {
    uint8_t index[2];
} A740_MPO_LUT_CACHE;

/* Set both VIGs cold. Pass the active plan on reset to force the next
 * commit through full programming, or NULL when initializing the cache. */
void a740_mpo_invalidate_hw(A740_MPO_LUT_CACHE *cache, A740_MPO_FRAME_PLAN *active);

/* MMIO callback interface for freestanding hardware commit (KMD MMIO or mock test) */
typedef struct _A740_MPO_HW_IO {
    void     *ctx;
    uint32_t (*rd32)(void *ctx, uint32_t mdp_off);
    void     (*wr32)(void *ctx, uint32_t mdp_off, uint32_t val);
    A740_MPO_LUT_CACHE *lut_cache; /* NULL means no residency guarantee. */
} A740_MPO_HW_IO;

typedef struct _A740_MPO_COMMIT_RESULT {
    uint32_t flush_written;  /* Value written to CTL0_FLUSH (0 if no-op) */
    uint32_t fast_iflip;     /* 1 if address-only Independent Flip fast-path was used */
    uint32_t full_reconfig;  /* 1 if full CTL/LM/SSPP atomic reconfig was performed */
    uint32_t layer_flushed_mask; /* Bit (1<<layer_index) for layers whose regs changed */
} A740_MPO_COMMIT_RESULT;

/* Format/color-space helpers */
int a740_mpo_is_supported_format(uint32_t d3d_fmt);
int a740_mpo_is_yuv_format(uint32_t d3d_fmt);
int a740_mpo_is_supported_colorspace(uint32_t d3d_fmt, uint32_t cs);
/* v1.2.6.1: single-plane DPU10 UCSC op mode for a raw WDK color space (SDR cs=0 -> 0). */
uint32_t a740_mpo_ucsc_op_mode_for_cs(uint32_t cs);

/*
 * Validate & plan a Target 0 MPO3 frame (1..4 planes).
 *   - require_iova == 0: CheckMultiPlaneOverlaySupport3 validation mode (iova_base may be 0)
 *   - require_iova == 1: SetVidPnSourceAddressWithMultiPlaneOverlay3 commit mode (all visible planes need iova_base != 0)
 * Returns 1 if supported (and populates *out_plan), 0 if unsupported (sets *out_failing_plane).
 */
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
);

static inline int a740_mpo_plan_frame(
    const A740_MPO_PLANE_IN *planes,
    uint32_t plane_count,
    uint32_t panel_w,
    uint32_t panel_h,
    uint32_t active_rotation,
    uint32_t lut_active,
    uint32_t clone_mode,
    uint32_t require_iova,
    A740_MPO_FRAME_PLAN *out_plan,
    uint32_t *out_failing_plane
)
{
    return a740_mpo_plan_frame_ex(planes, plane_count, panel_w, panel_h, active_rotation,
                                  lut_active, clone_mode, require_iova, out_plan, out_failing_plane, 0);
}

/* Turnip's non-VM_BIND submit list can declare the entire swapchain
 * writable. A client plane can stay on screen across arbitrary DWM flips,
 * including the very submit needed to replace it. Let DWM compose these
 * surfaces before a physical owner exists. Never waive a write barrier. */
static inline int a740_mpo_client_needs_composition(uint32_t count, int ubwc, int compositor)
{
    return count > 1u && ubwc && !compositor;
}

/* Empty mixer routing, with the cursor still handled by commit_plan_ex. */
void a740_mpo_build_disable_plan(uint32_t w, uint32_t h, A740_MPO_FRAME_PLAN *plan);

/* Build a single-plane full-screen VIG0+VIG1 revert plan (e.g. legacy flip / BSOD / splash) */
void a740_mpo_build_single_plane_plan(
    uint32_t panel_w,
    uint32_t panel_h,
    uint32_t format,
    uint32_t pitch_bytes,
    uint32_t iova_base,
    uint32_t right_uses_src_xy,
    A740_MPO_FRAME_PLAN *out_plan
);

/* Return the exact DPU9 CTL_FLUSH bitmask that a740_mpo_commit_plan() will write
 * when transitioning from *prev_plan to *plan (0 if no hardware registers change). */
uint32_t a740_mpo_compute_write_flush_mask(
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan
);

/*
 * Commit *plan to SM8550 DPU 9.0 hardware via *io.
 * Compares against *prev_plan (may be NULL or invalid on first commit) to select
 * either per-pipe partial SSPP update/iFlip or full atomic LM+CTL stage commit.
 * If *out_res != NULL, records flush mask & path taken.
 */
void a740_mpo_commit_plan_ex(
    const A740_MPO_HW_IO *io,
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan,
    uint32_t orig_lm0_op,
    uint32_t orig_lm1_op,
    A740_MPO_COMMIT_RESULT *out_res,
    int panel_cursor
);

static inline void a740_mpo_commit_plan(
    const A740_MPO_HW_IO *io,
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan,
    uint32_t orig_lm0_op,
    uint32_t orig_lm1_op,
    A740_MPO_COMMIT_RESULT *out_res
)
{
    a740_mpo_commit_plan_ex(io, plan, prev_plan, orig_lm0_op, orig_lm1_op, out_res, 0);
}

/* ============================================================================
 * SM8650 DPU 10.0 Target-0 MPO + 10-bit / HDR10 scanout API
 * ========================================================================== */
/*
 * Validate & plan a DPU 10.0 Target-0 frame (1..4 planes over 4 x 750px slices).
 *   - iova_base may be 0 (CheckMultiPlaneOverlaySupport3 validation-only mode);
 *     Set-MPO3 callers already resolved all allocations.
 *   - out_plan == NULL validates only.
 * Returns 1 if supported, 0 if rejected (sets *out_failing_plane).
 */
int a740_d10_mpo_plan_frame_ex(
    const A740_MPO_PLANE_IN *planes,
    uint32_t plane_count,
    uint32_t panel_w,
    uint32_t panel_h,
    uint32_t lut_active,
    A740_MPO_FRAME_PLAN *out_plan,
    uint32_t *out_failing_plane
);

/* Empty (no active layer) DPU10 plan: valid=1, d10=1, stage/pipe_count=0,
 * both CTL pair words carry BORDER_OUT only. */
void a740_d10_mpo_build_empty_plan(uint32_t panel_w, uint32_t panel_h, A740_MPO_FRAME_PLAN *plan);

/* Exact DPU10 CTL0 flush mask that a740_d10_mpo_commit_plan_ex() will write
 * when transitioning from *prev_plan to *plan (0 if no registers change). */
uint32_t a740_d10_mpo_compute_write_flush_mask(
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan
);

/* Commit a DPU10 plan to CTL0/LM0..3/VIG0..3+DMA0..3 via *io.
 * Fast address-only iFlip is used when routing/format/geometry/scaler match;
 * otherwise all active SSPPs + 4 LMs + paired CTL layer words are rewritten
 * and latched with one CTL0_FLUSH. orig_lm_op[4] are the probe-captured
 * LM0..3 OP_MODE values (bit31 is forced on odd LMs). */
void a740_d10_mpo_commit_plan_ex(
    const A740_MPO_HW_IO *io,
    const A740_MPO_FRAME_PLAN *plan,
    const A740_MPO_FRAME_PLAN *prev_plan,
    const uint32_t orig_lm_op[4],
    A740_MPO_COMMIT_RESULT *out_res
);

/* Read and W1C-clear SSPP_UBWC_ERROR_STATUS on every active UBWC pipe in *plan.
 * Returns number of pipes that reported a non-zero error status. */
uint32_t a740_mpo_observe_ubwc_errors(
    const A740_MPO_HW_IO *io,
    const A740_MPO_FRAME_PLAN *plan,
    A740_UBWC_ERR_STATE *err_state
);

#ifdef __cplusplus
}
#endif

#endif /* A740_DISP_MPO_H */
