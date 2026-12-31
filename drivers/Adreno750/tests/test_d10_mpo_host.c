/*
 * test_d10_mpo_host.c - ASan+UBSan host unit tests for SM8650 DPU 10.0
 *                       Target-0 MPO planner/commit + 10-bit/P3/HDR10 scanout.
 *
 * Covers:
 *   - single-plane linear 8-bit, UBWC 4.0, 10-bit HDR10/P3/scRGB, FP16 scRGB
 *   - 2-plane and 4-plane MPO (desktop + NV12/P010 video + UI + overlay)
 *     across 4 x 750px slices with stage 5..8 CTL_EXT overflow bits and the
 *     strict pipe_id < 8 invariant (DMA4/DMA5 on Target 1 never touched)
 *   - cross-slice moving overlay clipping (x = 0..3000)
 *   - BT.2020 PQ / HLG / FP16 register programming through mock MMIO
 *   - full atomic commit, CTL bit31 flush, paired LM LAYER replication,
 *     split-LM bit31 and address-only fast iFlip flush masks
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "../src/disp_mpo.h"

static int g_Fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_Fail++; \
    } \
} while (0)

/* ============================================================================
 * Mock SM8650 MDP MMIO with Target-0 ownership guards
 * ========================================================================== */
#define MOCK_MAX_WRITES 8192U

typedef struct _MOCK_WRITE {
    uint32_t off;
    uint32_t val;
} MOCK_WRITE;

typedef struct _MOCK_D10 {
    uint32_t   write_cnt;
    MOCK_WRITE writes[MOCK_MAX_WRITES];
    int        target1_touched;   /* DMA4/5 SSPP, LM4/5, CTL1 */
    int        dma_vig_only;      /* QSEED/CSC10 region written on DMA0..3 */
} MOCK_D10;

static uint32_t mock_rd32(void *ctx, uint32_t off)
{
    MOCK_D10 *m = (MOCK_D10 *)ctx;
    for (int i = (int)m->write_cnt - 1; i >= 0; i--) {
        if (m->writes[i].off == off) {
            return m->writes[i].val;
        }
    }
    return 0U;
}

static void mock_wr32(void *ctx, uint32_t off, uint32_t val)
{
    MOCK_D10 *m = (MOCK_D10 *)ctx;

    /* Target 1 (DisplayPort): DMA4/DMA5 0x2C000..0x2FFFF, LM4/5 0x48000..,
     * CTL1 0x17000..0x17FFF must NEVER be touched by DPU10 Target-0 MPO. */
    if (off >= 0x2C000U && off < 0x30000U) {
        m->target1_touched = 1;
    }
    if (off >= 0x48000U && off < 0x50000U) {
        m->target1_touched = 1;
    }
    if (off >= 0x17000U && off < 0x18000U) {
        m->target1_touched = 1;
    }
    /* DMA0..3 (0x24000..0x2BFFF) have no QSEED/CSC10 block (>= +0x800). */
    if (off >= 0x24000U && off < 0x2C000U) {
        uint32_t rel = off & 0xFFFU;
        if (rel >= 0x800U) {
            m->dma_vig_only = 1;
        }
    }
    if (m->write_cnt >= MOCK_MAX_WRITES) {
        CHECK(m->write_cnt < MOCK_MAX_WRITES);
        return;
    }
    m->writes[m->write_cnt].off = off;
    m->writes[m->write_cnt].val = val;
    m->write_cnt++;
}

static int mock_find_last(const MOCK_D10 *m, uint32_t off, uint32_t *out_val)
{
    for (int i = (int)m->write_cnt - 1; i >= 0; i--) {
        if (m->writes[i].off == off) {
            if (out_val) {
                *out_val = m->writes[i].val;
            }
            return 1;
        }
    }
    return 0;
}

static uint32_t mock_count_range(const MOCK_D10 *m, uint32_t base, uint32_t len)
{
    uint32_t n = 0U;
    for (uint32_t i = 0U; i < m->write_cnt; i++) {
        if (m->writes[i].off >= base && m->writes[i].off < base + len) {
            n++;
        }
    }
    return n;
}

static uint32_t mock_count_off(const MOCK_D10 *m, uint32_t off)
{
    uint32_t n = 0U;
    for (uint32_t i = 0U; i < m->write_cnt; i++) {
        if (m->writes[i].off == off) {
            n++;
        }
    }
    return n;
}

/* ============================================================================
 * Plane builders
 * ========================================================================== */
static A740_MPO_PLANE_IN make_plane(
    uint32_t layer, uint32_t fmt, uint32_t alpha, uint32_t cs,
    int32_t x, int32_t y, int32_t w, int32_t h, uint32_t iova)
{
    A740_MPO_PLANE_IN p;
    uint32_t bpp = 4U;

    memset(&p, 0, sizeof(p));
    if (fmt == A740_MPO_FMT_A16B16G16R16F) {
        bpp = 8U;
    } else if (fmt == A740_MPO_FMT_NV12) {
        bpp = 1U;
    } else if (fmt == A740_MPO_FMT_P010) {
        bpp = 2U;
    }
    p.enabled     = 1U;
    p.layer_index = layer;
    p.format      = fmt;
    p.alpha_blend = alpha;
    p.rotation    = 1U; /* D3DDDI_ROTATION_IDENTITY */
    p.color_space = cs;
    p.src_l       = 0;
    p.src_t       = 0;
    p.src_r       = w;
    p.src_b       = h;
    p.dst_l       = x;
    p.dst_t       = y;
    p.dst_r       = x + w;
    p.dst_b       = y + h;
    p.surf_w      = (uint32_t)w;
    p.surf_h      = (uint32_t)h;
    p.pitch_bytes = (uint32_t)w * bpp;
    if (fmt == A740_MPO_FMT_NV12 || fmt == A740_MPO_FMT_P010) {
        p.uv_pitch = p.pitch_bytes;
        p.bo_size  = (uint64_t)p.pitch_bytes * (uint64_t)h +
                     (uint64_t)p.pitch_bytes * (uint64_t)(h / 2);
    } else {
        p.bo_size  = (uint64_t)p.pitch_bytes * (uint64_t)h;
    }
    p.iova_base = iova;
    return p;
}

static int make_ubwc_plane(
    A740_MPO_PLANE_IN *p, uint32_t layer, uint32_t fmt, uint32_t alpha,
    uint32_t cs, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t iova)
{
    A740_DPU9_UBWC_LAYOUT layout;

    if (!a740_dpu9_compute_ubwc4_rgb8888((uint32_t)w, (uint32_t)h, &layout)) {
        return 0;
    }
    *p = make_plane(layer, fmt, alpha, cs, x, y, w, h, iova);
    p->is_optimal        = 1U;
    p->pitch_bytes       = 0U;
    p->bo_size           = layout.total_bytes;
    p->ubwc_active       = 1U;
    p->ubwc_pixel_offset = layout.pixel_offset;
    p->ubwc_pixel_pitch  = layout.pixel_pitch;
    p->ubwc_flag_pitch   = layout.flag_pitch;
    p->ubwc_total_bytes  = layout.total_bytes;
    p->ubwc_hbb          = 0U;
    return 1;
}

/* ============================================================================
 * 1. Single-plane linear 8-bit DPU10 (full panel -> 4 slices, VIG0..3)
 * ========================================================================== */
static void test_single_linear_8bit(void)
{
    A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_X8R8G8B8, 0U,
                                     A740_CS_RGB_FULL_G22_P709,
                                     0, 0, 3000, 2120, 0x40000000U);
    A740_MPO_FRAME_PLAN plan;
    MOCK_D10 mdp;
    A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
    A740_MPO_COMMIT_RESULT res;
    const uint32_t orig_lm[4] = { 0U, 0U, 0U, 0U };
    uint32_t v = 0U;
    uint32_t expect_flush;

    memset(&mdp, 0, sizeof(mdp));
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    CHECK(plan.valid == 1U && plan.d10 == 1U);
    CHECK(plan.stage_count == 1U);
    CHECK(plan.pipe_count == 4U);
    for (uint32_t i = 0U; i < 4U; i++) {
        const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
        CHECK(hp->pipe_id == i);
        CHECK(hp->is_vig == 1U && hp->is_yuv == 0U && hp->is_ubwc == 0U);
        CHECK(hp->scaler_en == 0U);
        CHECK(hp->src_w == 750U && hp->src_h == 2120U);
        CHECK(hp->out_w == 750U && hp->out_h == 2120U);
        CHECK(hp->out_x == ((i & 1U) ? 750U : 0U));
        CHECK(hp->src_x == i * 750U);
        CHECK(hp->src_format == 0x000236FFU);
        CHECK(hp->src_unpack == DPU10_MPO_UNPACK_BGRA);
        CHECK(hp->fetch_config == DPU10_MPO_FETCH_CFG_LINEAR);
        CHECK(hp->ucsc_op_mode == 0U && hp->fp16_op_mode == 0U);
        CHECK(hp->pe_c0_lr == 0U && hp->pe_c0_tb == 0U);
        CHECK(hp->pe_c0_req == ((2120U << 16) | 750U));
        CHECK(hp->pe_c1c2_req == hp->pe_c0_req && hp->pe_c3_req == hp->pe_c0_req);
        CHECK(hp->layer_index == 0U && hp->stage_idx == 0U);
        CHECK(hp->sspp_off == (0x04000U + i * 0x2000U));
    }
    CHECK(plan.fetch_pipe_active == A740_D10_FETCH_VIG0123);
    CHECK(plan.sspp_flush_mask == A740_D10_FLUSH_VIG0123);
    CHECK(plan.layer_visible_mask == 1U);
    CHECK(plan.layer_flush_mask[0] == A740_D10_FLUSH_VIG0123);
    /* Paired CTL words per sde_hw_ctl sspp_reg_cfg_tbl (PadDpuRm.h):
     * pair0 = bringup 0x0100002d / 0x55, pair1 = 0x15000140 / 0x5500. */
    CHECK(plan.d10_ctl_pair[0][0] == 0x0100002DU); /* BORDER_OUT | VIG0 s5 | VIG1 s5 */
    CHECK(plan.d10_ctl_pair[0][1] == 0U);
    CHECK(plan.d10_ctl_pair[0][2] == 0U);
    CHECK(plan.d10_ctl_pair[0][3] == 0x00000055U); /* VIG0 rect1 | VIG1 rect1 */
    CHECK(plan.d10_ctl_pair[0][4] == 0U);
    CHECK(plan.d10_ctl_pair[1][0] == 0x15000140U); /* BORDER_OUT | VIG2 s5 | VIG3 s5 */
    CHECK(plan.d10_ctl_pair[1][1] == 0U);
    CHECK(plan.d10_ctl_pair[1][2] == 0U);
    CHECK(plan.d10_ctl_pair[1][3] == 0x00005500U); /* VIG2 rect1 | VIG3 rect1 */
    CHECK(plan.d10_ctl_pair[1][4] == 0U);

    a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, orig_lm, &res);
    CHECK(res.full_reconfig == 1U && res.fast_iflip == 0U);
    expect_flush = A740_D10_FLUSH_VIG0123 | A740_D10_FLUSH_LM0123 |
                   A740_D10_FLUSH_INTF;
    CHECK(res.flush_written == expect_flush);
    CHECK(mock_find_last(&mdp, A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF, &v) &&
          v == expect_flush);
    CHECK((expect_flush & (1U << 31)) == 0U);
    for (uint32_t m = 0U; m < 4U; m++) {
        uint32_t lm = A740_D10_LM_BASE + m * A740_D10_LM_STRIDE;
        uint32_t exp_op = (m & 1U) ? (1U << 31) : 0U;
        CHECK(mock_rd32(&mdp, lm + A740_D10_LM_OUT_SIZE) == 0x084802EEU);
        CHECK(mock_rd32(&mdp, lm + A740_D10_LM_OP_MODE) == exp_op);
        CHECK(mock_rd32(&mdp, lm + A740_D10_LM_BORDER_COLOR_0) == 0U);
        CHECK(mock_rd32(&mdp, lm + A740_D10_LM_BORDER_COLOR_1) == 0U);
        CHECK(mock_rd32(&mdp, lm + 0x68U + DPU9_MPO_LM_BLEND_OP) == DPU9_MPO_BLEND_OP_OPAQUE);
        CHECK(mock_rd32(&mdp, lm + 0x68U + DPU9_MPO_LM_BLEND_ALPHA) == DPU9_MPO_BLEND_ALPHA_OPAQUE);
    }
    /* LM0/1 share pair0 words, LM2/3 share pair1 words. */
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(0)) == plan.d10_ctl_pair[0][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(1)) == plan.d10_ctl_pair[0][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(2)) == plan.d10_ctl_pair[1][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(3)) == plan.d10_ctl_pair[1][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL0_OFF + A740_D10_CTL_FETCH_ACT_OFF) ==
          A740_D10_FETCH_VIG0123);
    for (uint32_t i = 0U; i < 4U; i++) {
        uint32_t off = plan.pipes[i].sspp_off;
        CHECK(mock_rd32(&mdp, off + 0x30U) == 0x000236FFU);
        CHECK(mock_rd32(&mdp, off + 0x34U) == DPU10_MPO_UNPACK_BGRA);
        CHECK(mock_rd32(&mdp, off + 0x38U) == (1U << 31));
        CHECK(mock_rd32(&mdp, off + 0x48U) == DPU10_MPO_FETCH_CFG_LINEAR);
        CHECK(mock_rd32(&mdp, off + 0x100U) == 0U);
        CHECK(mock_rd32(&mdp, off + 0x104U) == 0U);
        CHECK(mock_rd32(&mdp, off + 0x108U) == ((2120U << 16) | 750U));
        CHECK(mock_rd32(&mdp, off + 0x12CU) == (1U << 31));
        CHECK(mock_rd32(&mdp, off + 0x138U) == (1U << 31));
        CHECK(mock_rd32(&mdp, off + 0x170U) == 0U);
        CHECK(mock_rd32(&mdp, off + 0x200U) == 0U);
        CHECK(mock_rd32(&mdp, off + 0x700U) == 0U);
        CHECK(mock_rd32(&mdp, off + 0xA04U) == 0U); /* unscaled VIG restore 0 */
        CHECK(mock_rd32(&mdp, off + 0x1A00U) == 0U); /* RGB VIG CSC10 off */
    }
    CHECK(mdp.target1_touched == 0);
    CHECK(mdp.dma_vig_only == 0);
}

/* ============================================================================
 * 2. Single-plane UBWC 4.0 8-bit DPU10
 * ========================================================================== */
static void test_single_ubwc4(void)
{
    A740_MPO_PLANE_IN p;
    A740_MPO_FRAME_PLAN plan;
    MOCK_D10 mdp;
    A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
    A740_MPO_COMMIT_RESULT res;
    uint32_t v = 0U;

    CHECK(make_ubwc_plane(&p, 0U, A740_MPO_FMT_X8R8G8B8, 0U,
                          A740_CS_RGB_FULL_G22_P709, 0, 0, 3000, 2120, 0x80000000U));
    memset(&mdp, 0, sizeof(mdp));
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    CHECK(plan.pipe_count == 4U);
    CHECK(plan.ubwc_pipe_mask == 0x0000000FU);
    for (uint32_t i = 0U; i < 4U; i++) {
        const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
        CHECK(hp->is_ubwc == 1U && hp->is_vig == 1U);
        CHECK(hp->src_format == (0x000236FFU | DPU9_SRC_FMT_FETCH_UBWC));
        CHECK(hp->src_unpack == DPU10_MPO_UNPACK_UBWC);
        CHECK(hp->ubwc_static_ctrl == DPU9_UBWC_STATIC_CTRL_RGB40);
        CHECK(hp->fetch_config == 0x000C0087U);
        CHECK(hp->src0_addr == 0x80000000U + p.ubwc_pixel_offset);
        CHECK(hp->src2_addr == 0x80000000U);
        CHECK(hp->ystride0 == (p.ubwc_pixel_pitch & 0xFFFFU));
        CHECK(hp->ystride1 == (p.ubwc_flag_pitch & 0xFFFFU));
    }
    a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, &res);
    CHECK(res.full_reconfig == 1U);
    for (uint32_t i = 0U; i < 4U; i++) {
        uint32_t off = plan.pipes[i].sspp_off;
        CHECK(mock_find_last(&mdp, off + DPU9_MPO_SSPP_SRC2_ADDR, &v) && v == 0x80000000U);
        CHECK(mock_find_last(&mdp, off + DPU9_MPO_SSPP_SRC_YSTRIDE1, &v) &&
              v == (p.ubwc_flag_pitch & 0xFFFFU));
        CHECK(mock_find_last(&mdp, off + DPU9_MPO_SSPP_UBWC_STATIC, &v) &&
              v == DPU9_UBWC_STATIC_CTRL_RGB40);
        CHECK(mock_find_last(&mdp, off + DPU9_MPO_SSPP_SRC_OP_MODE, &v) &&
              v == (DPU9_SRC_OP_PE_OVERRIDE | DPU9_SRC_OP_BWC_EN));
    }
    CHECK(mdp.target1_touched == 0 && mdp.dma_vig_only == 0);
}

/* ============================================================================
 * 3. Single-plane 10-bit A2B10G10R10 (PQ HDR10 + linear scRGB + P2020 G22)
 * ========================================================================== */
static void test_single_10bit(void)
{
    A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_A2B10G10R10, 0U,
                                     A740_CS_RGB_FULL_G2084_NONE_P2020,
                                     0, 0, 1920, 1080, 0x50000000U);
    A740_MPO_FRAME_PLAN plan;
    MOCK_D10 mdp;
    A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
    uint32_t v = 0U;

    memset(&mdp, 0, sizeof(mdp));
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    CHECK(plan.pipe_count == 3U); /* 1920px across slices 0,1,2 */
    for (uint32_t i = 0U; i < plan.pipe_count; i++) {
        const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
        CHECK(hp->is_10bit == 1U && hp->is_fp16 == 0U && hp->is_ubwc == 0U);
        CHECK(hp->src_format == DPU10_MPO_FMT_A2B10G10R10_LIN);
        CHECK(hp->src_format == 0x000277FFU);
        CHECK(hp->src_unpack == DPU10_MPO_UNPACK_RGBA);
        CHECK(hp->ucsc_op_mode == 0x00000412U); /* PQ -> SDR */
        CHECK(hp->fp16_op_mode == 0U);
        CHECK(hp->out_w == (i == 2U ? 420U : 750U));
        CHECK(hp->src_w == hp->out_w && hp->src_h == 1080U);
    }
    a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, NULL);
    for (uint32_t i = 0U; i < plan.pipe_count; i++) {
        uint32_t off = plan.pipes[i].sspp_off;
        CHECK(mock_find_last(&mdp, off + 0x30U, &v) && v == 0x000277FFU);
        CHECK(mock_find_last(&mdp, off + 0x34U, &v) && v == 0x03010002U);
        CHECK(mock_find_last(&mdp, off + 0x700U, &v) && v == 0x412U);
        CHECK(mock_find_last(&mdp, off + 0x200U, &v) && v == 0U);
        CHECK(mock_find_last(&mdp, off + 0x1A00U, &v) && v == 0U); /* RGB CSC off */
    }
    CHECK(mdp.target1_touched == 0);

    /* Linear scRGB on 10-bit (cs=1) -> UCSC GC_EN only 0x10. */
    p.color_space = A740_CS_RGB_FULL_G10_P709;
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    CHECK(plan.pipes[0].ucsc_op_mode == 0x00000010U);
    CHECK(plan.pipes[0].fp16_op_mode == 0U);

    /* P2020 G22 (cs=17) -> Gamma22 -> 0x212. */
    p.color_space = A740_CS_RGB_FULL_G22_NONE_P2020;
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    CHECK(plan.pipes[0].ucsc_op_mode == 0x00000212U);

    /* 10-bit HDR10 UBWC 4.0: SRC_FORMAT carries FETCH_UBWC (2U<<30), static RGB40. */
    {
        A740_MPO_PLANE_IN u;
        CHECK(make_ubwc_plane(&u, 0U, A740_MPO_FMT_A2B10G10R10, 0U,
                              A740_CS_RGB_FULL_G2084_NONE_P2020,
                              0, 0, 1920, 1080, 0x90000000U));
        CHECK(a740_d10_mpo_plan_frame_ex(&u, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
        CHECK(plan.pipes[0].is_ubwc == 1U && plan.pipes[0].is_10bit == 1U);
        CHECK(plan.pipes[0].src_format == (0x000277FFU | DPU9_SRC_FMT_FETCH_UBWC));
        CHECK(plan.pipes[0].src_unpack == DPU10_MPO_UNPACK_UBWC);
        CHECK(plan.pipes[0].ucsc_op_mode == 0x412U);
    }

    /* 8-bit RGB must reject PQ / linear colorspaces. */
    {
        A740_MPO_PLANE_IN b = make_plane(0U, A740_MPO_FMT_A8R8G8B8, 0U,
                                         A740_CS_RGB_FULL_G2084_NONE_P2020,
                                         0, 0, 1000, 500, 0x40000000U);
        CHECK(a740_d10_mpo_plan_frame_ex(&b, 1U, 3000U, 2120U, 0U, NULL, NULL) == 0);
        b.color_space = A740_CS_RGB_FULL_G10_P709;
        CHECK(a740_d10_mpo_plan_frame_ex(&b, 1U, 3000U, 2120U, 0U, NULL, NULL) == 0);
    }
}

/* ============================================================================
 * 4. Single-plane FP16 scRGB (A16B16G16R16F = 113)
 * ========================================================================== */
static void test_single_fp16(void)
{
    A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_A16B16G16R16F, 0U,
                                     A740_CS_RGB_FULL_G10_P709,
                                     0, 0, 1280, 720, 0x60000000U);
    A740_MPO_FRAME_PLAN plan;
    MOCK_D10 mdp;
    A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
    uint32_t v = 0U;

    memset(&mdp, 0, sizeof(mdp));
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    CHECK(plan.pipe_count == 2U); /* 1280px across slices 0,1 */
    for (uint32_t i = 0U; i < plan.pipe_count; i++) {
        const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
        CHECK(hp->is_fp16 == 1U && hp->is_10bit == 0U && hp->is_ubwc == 0U);
        CHECK(hp->src_format == DPU10_MPO_FMT_FP16_LIN);
        CHECK(hp->src_format == 0x000337FFU);
        CHECK(hp->src_unpack == DPU10_MPO_UNPACK_RGBA);
        CHECK(hp->fp16_op_mode == 0x00000010U);
        CHECK(hp->ucsc_op_mode == 0U);
        CHECK(hp->fetch_config == DPU10_MPO_FETCH_CFG_LINEAR);
        CHECK(hp->src_w == (i == 0U ? 750U : 530U));
        CHECK(hp->pe_c0_req == ((720U << 16) | hp->src_w));
    }
    a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, NULL);
    for (uint32_t i = 0U; i < plan.pipe_count; i++) {
        uint32_t off = plan.pipes[i].sspp_off;
        CHECK(mock_find_last(&mdp, off + 0x30U, &v) && v == 0x000337FFU);
        CHECK(mock_find_last(&mdp, off + 0x34U, &v) && v == 0x03010002U);
        CHECK(mock_find_last(&mdp, off + 0x200U, &v) && v == 0x10U);
        CHECK(mock_find_last(&mdp, off + 0x700U, &v) && v == 0U);
    }
    CHECK(mdp.target1_touched == 0 && mdp.dma_vig_only == 0);

    /* FP16 + PQ (cs=12) or UBWC must be rejected. */
    p.color_space = A740_CS_RGB_FULL_G2084_NONE_P2020;
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, NULL, NULL) == 0);
    p.color_space = A740_CS_RGB_FULL_G10_P709;
    p.ubwc_active = 1U;
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, NULL, NULL) == 0);
}

/* ============================================================================
 * 5. Two-plane MPO: desktop + video (NV12 / P010) across slices + iFlip
 * ========================================================================== */
static void test_two_plane_video(int is_p010)
{
    A740_MPO_PLANE_IN planes[2];
    A740_MPO_FRAME_PLAN plan;
    MOCK_D10 mdp;
    A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
    A740_MPO_COMMIT_RESULT res;
    uint32_t vid_fmt = is_p010 ? A740_MPO_FMT_P010 : A740_MPO_FMT_NV12;
    uint32_t vid_cs = is_p010 ? A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020
                              : A740_CS_YCBCR_STUDIO_P709;
    uint32_t v = 0U;

    planes[1] = make_plane(1U, A740_MPO_FMT_X8R8G8B8, 0U,
                           A740_CS_RGB_FULL_G22_P709,
                           0, 0, 3000, 2120, 0x40000000U); /* bottom desktop */
    planes[0] = make_plane(0U, vid_fmt, 0U, vid_cs,
                           800, 200, 600, 300, 0x70000000U); /* top video, slice 1 only */
    CHECK(planes[0].pitch_bytes == (is_p010 ? 1200U : 600U));

    memset(&mdp, 0, sizeof(mdp));
    {
        A740_MPO_PLANE_IN ordered[2];
        ordered[0] = planes[0];
        ordered[1] = planes[1];
        CHECK(a740_d10_mpo_plan_frame_ex(ordered, 2U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    }
    CHECK(plan.stage_count == 2U);
    CHECK(plan.pipe_count == 5U); /* desktop 4 slices + 1 video slice */
    /* Video rank1 -> stage6 on VIG1 (slice 1); desktop rank0 -> stage5 VIG0/VIG2/VIG3 + DMA1 */
    for (uint32_t i = 0U; i < plan.pipe_count; i++) {
        const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
        CHECK((uint32_t)hp->pipe_id < 8U);
        if (hp->layer_index == 0U) {
            CHECK(hp->stage_idx == 1U);
            CHECK(hp->is_yuv == 1U && hp->is_vig == 1U);
            CHECK(hp->pipe_id == 1U);
            CHECK(hp->scaler_en == 1U);
            CHECK(hp->src_format == (is_p010 ? DPU10_MPO_FMT_P010 : DPU10_MPO_FMT_NV12));
            CHECK(hp->src_format == (is_p010 ? 0x0194D23FU : 0x0192923FU));
            CHECK(hp->src_unpack == DPU10_MPO_UNPACK_YUV);
            CHECK(hp->src_x == 0U && hp->src_w == 600U); /* full video in slice 1 */
            CHECK(hp->out_x == 800U && hp->out_w == 600U && hp->out_h == 300U);
            CHECK(hp->src0_addr == 0x70000000U);
            CHECK(hp->src1_addr == 0x70000000U +
                  (uint64_t)(hp->ystride0 & 0xFFFFU) * 300U); /* uv_off = pitch * surf_h */
            CHECK((hp->ystride0 & 0xFFFFU) == (is_p010 ? 1200U : 600U));
            CHECK((hp->ystride0 >> 16) == (is_p010 ? 1200U : 600U));
            CHECK(hp->src_y == 0U && hp->src_h == 300U);
            CHECK(hp->csc_mode == (is_p010 ? A740_CSC_2020L : A740_CSC_709L));
            CHECK(hp->ucsc_op_mode == (is_p010 ? 0x412U : 0x212U));
            CHECK(hp->pe_c0_req == ((300U << 16) | 600U));
            CHECK(hp->pe_c1c2_req == ((150U << 16) | 300U));
        } else {
            CHECK(hp->stage_idx == 0U);
            CHECK(hp->is_yuv == 0U);
        }
    }
    /* pair0 (LM0/1): desktop stage5 + video stage6; pair1 (LM2/3): desktop stage5 only.
     * Verify LM0==LM1 replication and exact stage6 bit in pair0. */
    CHECK((plan.d10_ctl_pair[0][0] & (1U << 24)) != 0U);
    CHECK((plan.d10_ctl_pair[1][0] & (1U << 24)) != 0U);
    /* pair0: VIG0(p0)=stage5, VIG1(p1)=stage6, DMA1(p5)=stage5. */
    CHECK(plan.d10_ctl_pair[0][0] == 0x01A00035U); /* BORDER|VIG0 s5|VIG1 s6|DMA1 s5 */
    CHECK(plan.d10_ctl_pair[0][1] == 0U);
    CHECK(plan.d10_ctl_pair[0][2] == 0x00005000U); /* DMA1 rect1 s5 */
    CHECK(plan.d10_ctl_pair[0][3] == 0x00000065U); /* VIG0 rect1 s5 | VIG1 rect1 s6 */
    CHECK(plan.d10_ctl_pair[0][4] == 0U);
    /* pair1: VIG2(p2)=stage5, VIG3(p3)=stage5. */
    CHECK(plan.d10_ctl_pair[1][0] == 0x15000140U);
    CHECK(plan.d10_ctl_pair[1][1] == 0U);
    CHECK(plan.d10_ctl_pair[1][2] == 0U);
    CHECK(plan.d10_ctl_pair[1][3] == 0x00005500U);
    CHECK(plan.d10_ctl_pair[1][4] == 0U);

    a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, &res);
    CHECK(res.full_reconfig == 1U);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(0)) == plan.d10_ctl_pair[0][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(1)) == plan.d10_ctl_pair[0][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(2)) == plan.d10_ctl_pair[1][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(3)) == plan.d10_ctl_pair[1][0]);
    for (uint32_t r = 0U; r < 5U; r++) {
        uint32_t lo = A740_D10_CTL0_OFF + (r == 0U ? 0x00U :
                     r == 1U ? 0x40U : r == 2U ? 0x70U : r == 3U ? 0xA0U : 0xB8U);
        CHECK(mock_rd32(&mdp, lo + 0U) == plan.d10_ctl_pair[0][r]);
        CHECK(mock_rd32(&mdp, lo + 4U) == plan.d10_ctl_pair[0][r]);
        CHECK(mock_rd32(&mdp, lo + 8U) == plan.d10_ctl_pair[1][r]);
        CHECK(mock_rd32(&mdp, lo + 12U) == plan.d10_ctl_pair[1][r]);
    }

    /* Video VIG pipe QSEED/CSC10 registers. */
    {
        const A740_MPO_HW_PIPE *hp = NULL;
        uint32_t off;
        for (uint32_t i = 0U; i < plan.pipe_count; i++) {
            if (plan.pipes[i].layer_index == 0U) {
                hp = &plan.pipes[i];
            }
        }
        CHECK(hp != NULL);
        off = hp->sspp_off;
        CHECK(mock_find_last(&mdp, off + 0x700U, &v) && v == (is_p010 ? 0x412U : 0x212U));
        CHECK(mock_find_last(&mdp, off + 0x1A00U, &v) && v == 3U);
        CHECK(mock_find_last(&mdp, off + 0xA04U, &v) &&
              v == (1U | (3U << 16) | (is_p010 ? 0U : (1U << 14)) |
                    (1U << 12) | (3U << 24)));
        if (is_p010) {
            /* BT.2020 limited CSC10 coefficients (first two packed words). */
            CHECK(mock_find_last(&mdp, off + 0x1A04U, &v) && v == 0x00000254U);
            CHECK(mock_find_last(&mdp, off + 0x1A08U, &v) && v == 0x0254035CU);
        }
    }
    CHECK(mdp.target1_touched == 0 && mdp.dma_vig_only == 0);

    /* Address-only iFlip: change video iova, geometry unchanged -> fast path
     * writes only video SSPP SRC0/SRC1/YSTRIDE0 + flush bit (VIG1). */
    {
        A740_MPO_FRAME_PLAN plan2;
        A740_MPO_PLANE_IN ordered[2];
        ordered[0] = planes[0];
        ordered[0].iova_base = 0x71000000U;
        ordered[1] = planes[1];
        CHECK(a740_d10_mpo_plan_frame_ex(ordered, 2U, 3000U, 2120U, 0U, &plan2, NULL) == 1);
        CHECK(a740_d10_mpo_compute_write_flush_mask(&plan2, &plan) == (1U << 1));
        memset(&mdp, 0, sizeof(mdp));
        a740_d10_mpo_commit_plan_ex(&io, &plan2, &plan, NULL, &res);
        CHECK(res.fast_iflip == 1U && res.full_reconfig == 0U);
        CHECK(res.flush_written == (1U << 1));
        CHECK(res.layer_flushed_mask == 1U);
        CHECK(mock_find_last(&mdp, 0x06000U + DPU9_MPO_SSPP_SRC0_ADDR, &v) &&
              v == 0x71000000U);
        CHECK(mock_find_last(&mdp, 0x06000U + DPU9_MPO_SSPP_SRC1_ADDR, &v) &&
              v == 0x71000000U + 300U * (is_p010 ? 1200U : 600U));
        CHECK(mock_find_last(&mdp, 0x06000U + DPU9_MPO_SSPP_SRC_YSTRIDE0, &v) &&
              v == ((uint32_t)(is_p010 ? 1200U : 600U) * 0x10001U));
        CHECK(mdp.write_cnt == 4U); /* SRC0, SRC1, YSTRIDE0, FLUSH(VIG1) */
    }
}

/* ============================================================================
 * 6. Four-plane MPO: desktop + video (NV12/P010) + UI + overlay, stage 5..8
 *    with stage-8 CTL_EXT overflow bit and pipe_id < 8 invariant.
 * ========================================================================== */
static void test_four_plane_stage8(int is_p010)
{
    A740_MPO_PLANE_IN planes[4];
    A740_MPO_FRAME_PLAN plan;
    MOCK_D10 mdp;
    A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
    A740_MPO_COMMIT_RESULT res;
    uint32_t vid_fmt = is_p010 ? A740_MPO_FMT_P010 : A740_MPO_FMT_NV12;
    uint32_t vid_cs = is_p010 ? A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020
                              : A740_CS_YCBCR_STUDIO_P709;
    uint32_t v = 0U;
    int found_top = 0;

    /* LayerIndex: higher = lower Z. Bottom desktop=3, video=2, UI=1, top=0. */
    planes[3] = make_plane(3U, A740_MPO_FMT_X8R8G8B8, 0U,
                           A740_CS_RGB_FULL_G22_P709,
                           0, 0, 3000, 2120, 0x40000000U);
    planes[2] = make_plane(2U, vid_fmt, 0U, vid_cs,
                           800, 200, 600, 400, 0x70000000U); /* slice 1 */
    planes[1] = make_plane(1U, A740_MPO_FMT_A8R8G8B8, 1U,
                           A740_CS_RGB_FULL_G22_P709,
                           1600, 100, 200, 100, 0x71000000U); /* slice 2 */
    planes[0] = make_plane(0U, A740_MPO_FMT_A8R8G8B8, 1U,
                           A740_CS_RGB_FULL_G22_P709,
                           2900, 60, 100, 60, 0x72000000U); /* slice 3 -> stage8 */

    memset(&mdp, 0, sizeof(mdp));
    CHECK(a740_d10_mpo_plan_frame_ex(planes, 4U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    CHECK(plan.stage_count == 4U);
    CHECK(plan.pipe_count == 7U);
    CHECK(plan.stage_blend_op[0] == DPU9_MPO_BLEND_OP_OPAQUE);
    CHECK(plan.stage_blend_op[1] == DPU9_MPO_BLEND_OP_OPAQUE);
    CHECK(plan.stage_blend_op[2] == DPU9_MPO_BLEND_OP_PREMULTI);
    CHECK(plan.stage_blend_op[3] == DPU9_MPO_BLEND_OP_PREMULTI);
    for (uint32_t i = 0U; i < plan.pipe_count; i++) {
        const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
        CHECK((uint32_t)hp->pipe_id < 8U);
        CHECK(hp->stage_idx == (3U - hp->layer_index)); /* bottom=stage0 .. top=stage3 */
        /* PE block active on every pipe, including unscaled DMA. */
        CHECK(hp->pe_c0_req != 0U && hp->pe_c3_req == hp->pe_c0_req);
        if (hp->layer_index == 0U) {
            found_top = 1;
            CHECK(hp->stage_idx == 3U); /* stage 5 + 3 = 8 */
            CHECK(hp->out_x == 1400U);  /* 2900 - 1500 (pair1 X0) */
            CHECK(hp->out_w == 100U && hp->src_w == 100U);
        }
    }
    CHECK(found_top == 1);
    /* pair0 identical to 2-plane desktop+video: VIG0/VIG1/DMA1 stages 5/6/5. */
    CHECK(plan.d10_ctl_pair[0][0] == 0x01A00035U);
    CHECK(plan.d10_ctl_pair[0][1] == 0U);
    CHECK(plan.d10_ctl_pair[0][2] == 0x00005000U);
    CHECK(plan.d10_ctl_pair[0][3] == 0x00000065U);
    CHECK(plan.d10_ctl_pair[0][4] == 0U);
    /* pair1: VIG2(p2)=s5, VIG3(p3)=s5, DMA2(p6)=s7, DMA3(p7)=s8.
     * DMA2/3 use 4-bit fields in EXT2, so stage8 needs no secondary bit. */
    CHECK(plan.d10_ctl_pair[1][0] == 0x15000140U);
    CHECK(plan.d10_ctl_pair[1][1] == 0U);
    CHECK(plan.d10_ctl_pair[1][2] == 0x00870087U);
    CHECK((plan.d10_ctl_pair[1][2] & 0xFU) == 7U);        /* DMA2 rect0 s7 */
    CHECK(((plan.d10_ctl_pair[1][2] >> 4) & 0xFU) == 8U); /* DMA3 rect0 s8 */
    CHECK(((plan.d10_ctl_pair[1][2] >> 16) & 0xFU) == 7U);/* DMA2 rect1 s7 */
    CHECK(((plan.d10_ctl_pair[1][2] >> 20) & 0xFU) == 8U);/* DMA3 rect1 s8 */
    CHECK(plan.d10_ctl_pair[1][3] == 0x00005500U);
    CHECK(plan.d10_ctl_pair[1][4] == 0U);

    a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, &res);
    CHECK(res.full_reconfig == 1U);
    CHECK(res.layer_flushed_mask == 0xFU);
    CHECK(res.flush_written == (plan.sspp_flush_mask | A740_D10_FLUSH_LM0123 |
                                A740_D10_FLUSH_INTF));
    /* All 4 LM stages 5..8 blend ops written. */
    for (uint32_t m = 0U; m < 4U; m++) {
        uint32_t lm = A740_D10_LM_BASE + m * A740_D10_LM_STRIDE;
        for (uint32_t s = 0U; s < 4U; s++) {
            uint32_t st = lm + 0x20U + (3U + s) * 0x18U;
            CHECK(mock_rd32(&mdp, st + DPU9_MPO_LM_BLEND_OP) == plan.stage_blend_op[s]);
            CHECK(mock_rd32(&mdp, st + DPU9_MPO_LM_BLEND_ALPHA) ==
                  plan.stage_const_alpha[s]);
        }
    }
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(0)) == plan.d10_ctl_pair[0][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(1)) == plan.d10_ctl_pair[0][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(2)) == plan.d10_ctl_pair[1][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(3)) == plan.d10_ctl_pair[1][0]);
    CHECK(mock_find_last(&mdp, A740_D10_CTL_LAYER_EXT4(3), &v) == 1);
    /* Unscaled DMA pipes receive PE block and never QSEED/CSC10. */
    for (uint32_t i = 0U; i < plan.pipe_count; i++) {
        const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
        if (!hp->is_vig) {
            uint32_t off = hp->sspp_off;
            CHECK(mock_count_off(&mdp, off + DPU9_MPO_SSPP_PE_C0_LR) == 1U);
            CHECK(mock_count_off(&mdp, off + DPU9_MPO_SSPP_PE_C0_REQ) == 1U);
            CHECK(mock_count_off(&mdp, off + DPU9_MPO_SSPP_PE_C3_REQ) == 1U);
        }
    }
    CHECK(mock_count_range(&mdp, 0x2C000U, 0x4000U) == 0U);
    CHECK(mock_count_range(&mdp, 0x48000U, 0x8000U) == 0U);
    CHECK(mock_count_range(&mdp, 0x17000U, 0x1000U) == 0U);
    CHECK(mdp.target1_touched == 0 && mdp.dma_vig_only == 0);
}

/* ============================================================================
 * 7. Cross-slice moving overlay clipping x = 0..3000
 * ========================================================================== */
static void test_cross_slice_moving_overlay(void)
{
    static const int32_t xs[] = {
        -100, 0, 1, 10, 100, 590, 591, 600, 700, 739, 740, 741, 749, 750, 751,
        1000, 1489, 1490, 1499, 1500, 1501, 2000, 2240, 2249, 2250, 2251,
        2830, 2839, 2840, 2841, 2940, 2950, 2990, 2950, 3000
    };
    const int32_t w = 160;
    const int32_t h = 80;
    const int32_t y = 400;

    for (uint32_t k = 0U; k < (uint32_t)(sizeof(xs) / sizeof(xs[0])); k++) {
        int32_t x = xs[k];
        A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_A8R8G8B8, 1U,
                                         A740_CS_RGB_FULL_G22_P709,
                                         x, y, w, h, 0x40000000U);
        A740_MPO_FRAME_PLAN plan;
        int ok = a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL);

        if (x >= 3000) {
            CHECK(ok == 0); /* completely clipped out */
            continue;
        }
        CHECK(ok == 1);
        {
            int32_t cl = x < 0 ? 0 : x;
            int32_t cr = x + w > 3000 ? 3000 : x + w;
            uint32_t exp_slices = (uint32_t)((cr - 1) / 750 - cl / 750 + 1);
            uint32_t cov = 0U;
            CHECK(plan.pipe_count == exp_slices);
            CHECK(plan.stage_count == 1U);
            for (uint32_t i = 0U; i < plan.pipe_count; i++) {
                const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
                uint32_t s_pair_x0 = 0U;
                CHECK((uint32_t)hp->pipe_id < 8U);
                CHECK(hp->out_y == 400U && hp->out_h == 80U);
                CHECK(hp->src_y == 0U && hp->src_h == 80U);
                CHECK(hp->src_w == hp->out_w);
                CHECK(hp->out_x + hp->out_w <= 1500U); /* LM-pair local X */
                CHECK(hp->out_w > 0U);
                cov += hp->out_w;
                s_pair_x0 = 0U;
                (void)s_pair_x0;
            }
            CHECK(cov == (uint32_t)(cr - cl));
            /* src span sum matches visible dst span. */
            {
                uint32_t srcsum = 0U;
                for (uint32_t i = 0U; i < plan.pipe_count; i++) {
                    srcsum += plan.pipes[i].src_w;
                }
                CHECK(srcsum == cov);
            }
        }
    }

    /* Exact seam clipping at x=700 w=160: slice0 50px + slice1 110px. */
    {
        A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_A8R8G8B8, 1U,
                                         A740_CS_RGB_FULL_G22_P709,
                                         700, 400, 160, 80, 0x40000000U);
        A740_MPO_FRAME_PLAN plan;
        CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
        CHECK(plan.pipe_count == 2U);
        CHECK(plan.pipes[0].pipe_id == 0U && plan.pipes[1].pipe_id == 1U);
        CHECK(plan.pipes[0].out_x == 700U && plan.pipes[0].out_w == 50U);
        CHECK(plan.pipes[0].src_x == 0U && plan.pipes[0].src_w == 50U);
        CHECK(plan.pipes[1].out_x == 750U && plan.pipes[1].out_w == 110U);
        CHECK(plan.pipes[1].src_x == 50U && plan.pipes[1].src_w == 110U);
    }
}

/* ============================================================================
 * 8. BT.2020 PQ / HLG / FP16 register programming via mock MMIO
 * ========================================================================== */
static void test_hdr_colorspace_registers(void)
{
    /* P010 BT.2020 PQ studio (cs=13) */
    {
        A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_P010, 0U,
                                         A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020,
                                         0, 0, 1000, 600, 0x40000000U);
        A740_MPO_FRAME_PLAN plan;
        MOCK_D10 mdp;
        A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
        uint32_t v = 0U;
        memset(&mdp, 0, sizeof(mdp));
        CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
        CHECK(plan.pipe_count == 2U);
        CHECK(plan.pipes[0].csc_mode == A740_CSC_2020L);
        CHECK(plan.pipes[0].ucsc_op_mode == 0x412U);
        a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, NULL);
        for (uint32_t i = 0U; i < plan.pipe_count; i++) {
            uint32_t off = plan.pipes[i].sspp_off;
            CHECK(mock_find_last(&mdp, off + 0x30U, &v) && v == 0x0194D23FU);
            CHECK(mock_find_last(&mdp, off + 0x34U, &v) && v == 0x00000201U);
            CHECK(mock_find_last(&mdp, off + 0x200U, &v) && v == 0U);
            CHECK(mock_find_last(&mdp, off + 0x700U, &v) && v == 0x412U);
            CHECK(mock_find_last(&mdp, off + 0x1A00U, &v) && v == 3U);
            CHECK(mock_find_last(&mdp, off + 0x1A04U, &v) && v == 0x00000254U);
            CHECK(mock_find_last(&mdp, off + 0x1A08U, &v) && v == 0x0254035CU);
            CHECK(mock_find_last(&mdp, off + 0xA04U, &v) &&
                  v == (1U | (3U << 16) | (1U << 12) | (3U << 24)));
        }
        CHECK(mdp.target1_touched == 0 && mdp.dma_vig_only == 0);
    }

    /* P010 BT.2020 HLG studio (cs=18) */
    {
        A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_P010, 0U,
                                         A740_CS_YCBCR_STUDIO_GHLG_TOPLEFT_P2020,
                                         0, 0, 1000, 600, 0x40000000U);
        A740_MPO_FRAME_PLAN plan;
        MOCK_D10 mdp;
        A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
        uint32_t v = 0U;
        memset(&mdp, 0, sizeof(mdp));
        CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
        CHECK(plan.pipes[0].csc_mode == A740_CSC_2020L);
        CHECK(plan.pipes[0].ucsc_op_mode == 0x312U);
        a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, NULL);
        CHECK(mock_find_last(&mdp, plan.pipes[0].sspp_off + 0x700U, &v) && v == 0x312U);
        CHECK(mock_find_last(&mdp, plan.pipes[0].sspp_off + 0x1A00U, &v) && v == 3U);
        CHECK(mock_find_last(&mdp, plan.pipes[0].sspp_off + 0x1A04U, &v) &&
              v == 0x00000254U);
    }

    /* P010 full BT.2020 G22 (cs=11) -> Gamma22 0x212 + 2020F full-range CSC */
    {
        A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_P010, 0U,
                                         A740_CS_YCBCR_FULL_P2020,
                                         0, 0, 1000, 600, 0x40000000U);
        A740_MPO_FRAME_PLAN plan;
        MOCK_D10 mdp;
        A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
        uint32_t v = 0U;
        memset(&mdp, 0, sizeof(mdp));
        CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
        CHECK(plan.pipes[0].csc_mode == A740_CSC_2020F);
        CHECK(plan.pipes[0].ucsc_op_mode == 0x212U);
        a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, NULL);
        CHECK(mock_find_last(&mdp, plan.pipes[0].sspp_off + 0x700U, &v) && v == 0x212U);
        CHECK(mock_find_last(&mdp, plan.pipes[0].sspp_off + 0x1A04U, &v) &&
              v == 0x00000200U);
        CHECK(mock_find_last(&mdp, plan.pipes[0].sspp_off + 0x1A08U, &v) &&
              v == 0x020002F3U);
    }

    /* NV12 studio P709 (cs=8) -> Gamma22 0x212 + 709L */
    {
        A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_NV12, 0U,
                                         A740_CS_YCBCR_STUDIO_P709,
                                         0, 0, 1000, 600, 0x40000000U);
        A740_MPO_FRAME_PLAN plan;
        CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
        CHECK(plan.pipes[0].src_format == 0x0192923FU);
        CHECK(plan.pipes[0].src_unpack == 0x00000201U);
        CHECK(plan.pipes[0].csc_mode == A740_CSC_709L);
        CHECK(plan.pipes[0].ucsc_op_mode == 0x212U);
    }

    /* FP16 scRGB cs=1 -> +0x200=0x10, +0x700=0, 8bpp pitch */
    {
        A740_MPO_PLANE_IN p = make_plane(0U, A740_MPO_FMT_A16B16G16R16F, 0U,
                                         A740_CS_RGB_FULL_G10_P709,
                                         0, 0, 1000, 600, 0x40000000U);
        A740_MPO_FRAME_PLAN plan;
        CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
        CHECK(plan.pipes[0].src_format == 0x000337FFU);
        CHECK(plan.pipes[0].src_unpack == 0x03010002U);
        CHECK(plan.pipes[0].fp16_op_mode == 0x10U);
        CHECK(plan.pipes[0].ucsc_op_mode == 0U);
        CHECK(plan.pipes[0].src_format == DPU10_MPO_FMT_FP16_LIN);
    }

    /* Verify exact WDK D3DDDI_COLOR_SPACE_TYPE enum numbering and admission. */
    CHECK(A740_CS_RGB_FULL_G22_P709 == 0U);
    CHECK(A740_CS_RGB_FULL_G10_P709 == 1U);
    CHECK(A740_CS_RGB_STUDIO_G22_P709 == 2U);
    CHECK(A740_CS_RGB_STUDIO_G22_P2020 == 3U);
    CHECK(A740_CS_YCBCR_STUDIO_P601 == 6U);
    CHECK(A740_CS_YCBCR_FULL_P709 == 9U);
    CHECK(A740_CS_YCBCR_STUDIO_P2020 == 10U);
    CHECK(A740_CS_YCBCR_FULL_P2020 == 11U);
    CHECK(A740_CS_RGB_FULL_G2084_NONE_P2020 == 12U);
    CHECK(A740_CS_YCBCR_STUDIO_G2084_LEFT_P2020 == 13U);
    CHECK(A740_CS_YCBCR_STUDIO_G22_TOPLEFT_P2020 == 15U);
    CHECK(A740_CS_YCBCR_STUDIO_G2084_TOPLEFT_P2020 == 16U);
    CHECK(A740_CS_RGB_FULL_G22_NONE_P2020 == 17U);
    CHECK(A740_CS_YCBCR_STUDIO_GHLG_TOPLEFT_P2020 == 18U);
    CHECK(A740_CS_YCBCR_FULL_GHLG_TOPLEFT_P2020 == 19U);
    CHECK(a740_mpo_is_supported_format(A740_MPO_FMT_A16B16G16R16F) == 1);
    CHECK(a740_mpo_is_supported_format(A740_MPO_FMT_P010) == 1);
    CHECK(a740_mpo_is_supported_colorspace(A740_MPO_FMT_A8R8G8B8, 12U) == 0);
    CHECK(a740_mpo_is_supported_colorspace(A740_MPO_FMT_A2B10G10R10, 12U) == 1);
    CHECK(a740_mpo_is_supported_colorspace(A740_MPO_FMT_A16B16G16R16F, 1U) == 1);
    CHECK(a740_mpo_is_supported_colorspace(A740_MPO_FMT_A16B16G16R16F, 12U) == 0);
    CHECK(a740_mpo_is_supported_colorspace(A740_MPO_FMT_P010, 18U) == 1);
    CHECK(a740_mpo_is_supported_colorspace(A740_MPO_FMT_NV12, 18U) == 1);
}

/* ============================================================================
 * 9. Empty plan, flush masks, LUT policy, invalid pipe_id guard, rejections
 * ========================================================================== */
static void test_misc_and_invariants(void)
{
    A740_MPO_FRAME_PLAN empty;
    A740_MPO_FRAME_PLAN plan;
    A740_MPO_PLANE_IN p;
    MOCK_D10 mdp;
    A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
    A740_MPO_COMMIT_RESULT res;

    a740_d10_mpo_build_empty_plan(3000U, 2120U, &empty);
    CHECK(empty.valid == 1U && empty.d10 == 1U);
    CHECK(empty.stage_count == 0U && empty.pipe_count == 0U);
    CHECK(empty.d10_ctl_pair[0][0] == (1U << 24));
    CHECK(empty.d10_ctl_pair[1][0] == (1U << 24));
    CHECK(empty.sspp_flush_mask == 0U && empty.fetch_pipe_active == 0U);

    memset(&mdp, 0, sizeof(mdp));
    a740_d10_mpo_commit_plan_ex(&io, &empty, NULL, NULL, &res);
    CHECK(res.full_reconfig == 1U);
    CHECK(res.flush_written == (A740_D10_FLUSH_LM0123 | A740_D10_FLUSH_INTF));
    CHECK(mock_rd32(&mdp, A740_D10_CTL0_OFF + A740_D10_CTL_FETCH_ACT_OFF) == 0U);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(0)) == (1U << 24));
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(1)) == (1U << 24));
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(2)) == (1U << 24));
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(3)) == (1U << 24));
    CHECK(mock_rd32(&mdp, A740_D10_LM_BASE + A740_D10_LM_OP_MODE) == 0U);
    CHECK(mock_rd32(&mdp, A740_D10_LM_BASE + 0x1000U + A740_D10_LM_OP_MODE) == (1U << 31));
    CHECK(mdp.target1_touched == 0);

    /* Invalid plan (pipe_id == 8, DMA4 on Target 1) must not write anything. */
    memset(&mdp, 0, sizeof(mdp));
    p = make_plane(0U, A740_MPO_FMT_X8R8G8B8, 0U, A740_CS_RGB_FULL_G22_P709,
                   0, 0, 1000, 500, 0x40000000U);
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    {
        A740_MPO_FRAME_PLAN bad = plan;
        bad.pipes[plan.pipe_count - 1U].pipe_id = 8U;
        a740_d10_mpo_commit_plan_ex(&io, &bad, NULL, NULL, &res);
        CHECK(res.flush_written == 0U && res.full_reconfig == 0U && res.fast_iflip == 0U);
        CHECK(mdp.write_cnt == 0U);
    }

    /* Same-plan no-op fast path: mask 0 and commit writes nothing. */
    CHECK(a740_d10_mpo_compute_write_flush_mask(&plan, &plan) == 0U);
    memset(&mdp, 0, sizeof(mdp));
    a740_d10_mpo_commit_plan_ex(&io, &plan, &plan, NULL, &res);
    CHECK(res.fast_iflip == 1U && res.flush_written == 0U && mdp.write_cnt == 0U);

    /* Full mask includes previous plan SSPP mask + LM + INTF + CTL. */
    CHECK(a740_d10_mpo_compute_write_flush_mask(&empty, &plan) ==
          (plan.sspp_flush_mask | A740_D10_FLUSH_LM0123 |
           A740_D10_FLUSH_INTF));

    /* LUT active: 8-bit UBWC accepted, linear / 10-bit UBWC / FP16 rejected. */
    {
        A740_MPO_PLANE_IN u;
        CHECK(make_ubwc_plane(&u, 0U, A740_MPO_FMT_A8R8G8B8, 0U,
                              A740_CS_RGB_FULL_G22_P709, 0, 0, 1000, 500, 0x40000000U));
        CHECK(a740_d10_mpo_plan_frame_ex(&u, 1U, 3000U, 2120U, 1U, NULL, NULL) == 1);
        p = make_plane(0U, A740_MPO_FMT_A8R8G8B8, 0U, A740_CS_RGB_FULL_G22_P709,
                       0, 0, 1000, 500, 0x40000000U);
        CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 1U, NULL, NULL) == 0);
        CHECK(make_ubwc_plane(&u, 0U, A740_MPO_FMT_A2B10G10R10, 0U,
                              A740_CS_RGB_FULL_G2084_NONE_P2020,
                              0, 0, 1000, 500, 0x40000000U));
        CHECK(a740_d10_mpo_plan_frame_ex(&u, 1U, 3000U, 2120U, 1U, NULL, NULL) == 0);
    }

    /* Unsupported/invalid inputs: panel != 3000x2120, duplicate layer, rotation. */
    p = make_plane(0U, A740_MPO_FMT_X8R8G8B8, 0U, A740_CS_RGB_FULL_G22_P709,
                   0, 0, 1000, 500, 0x40000000U);
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3048U, 2032U, 0U, NULL, NULL) == 0);
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, NULL, NULL) == 1);
    p.rotation = 2U;
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, NULL, NULL) == 0);
    p.rotation = 1U;
    p.flip_flags = 1U;
    CHECK(a740_d10_mpo_plan_frame_ex(&p, 1U, 3000U, 2120U, 0U, NULL, NULL) == 0);
    p.flip_flags = 0U;
    {
        A740_MPO_PLANE_IN dup[2];
        dup[0] = p;
        dup[1] = p;
        CHECK(a740_d10_mpo_plan_frame_ex(dup, 2U, 3000U, 2120U, 0U, NULL, NULL) == 0);
    }
    /* 4 full-width layers = 16 slice requests > 8 pipes -> reject. */
    {
        A740_MPO_PLANE_IN four[4];
        uint32_t fail = 0U;
        for (uint32_t i = 0U; i < 4U; i++) {
            four[i] = make_plane(i, A740_MPO_FMT_X8R8G8B8, 0U,
                                 A740_CS_RGB_FULL_G22_P709,
                                 0, 0, 3000, 2120, 0x40000000U + i * 0x100000U);
        }
        CHECK(a740_d10_mpo_plan_frame_ex(four, 4U, 3000U, 2120U, 0U, NULL, &fail) == 0);
    }
}

/* ============================================================================
 * 10. Stage-8 3-bit overflow secondary EXT bit (top scaled layer on VIG3)
 * ========================================================================== */
static void test_stage8_vig_overflow_bit(void)
{
    A740_MPO_PLANE_IN planes[4];
    A740_MPO_FRAME_PLAN plan;
    MOCK_D10 mdp;
    A740_MPO_HW_IO io = { &mdp, mock_rd32, mock_wr32, NULL };
    int found_top = 0;

    planes[3] = make_plane(3U, A740_MPO_FMT_X8R8G8B8, 0U,
                           A740_CS_RGB_FULL_G22_P709,
                           0, 0, 3000, 2120, 0x40000000U); /* desktop */
    planes[2] = make_plane(2U, A740_MPO_FMT_NV12, 0U,
                           A740_CS_YCBCR_STUDIO_P709,
                           800, 200, 600, 400, 0x70000000U); /* video slice1 */
    planes[1] = make_plane(1U, A740_MPO_FMT_A8R8G8B8, 1U,
                           A740_CS_RGB_FULL_G22_P709,
                           1600, 100, 200, 100, 0x71000000U); /* UI slice2 */
    /* Top scaled 300x150 -> 600x300 in slice3; requires VIG (QSEED4). */
    planes[0] = make_plane(0U, A740_MPO_FMT_A8R8G8B8, 1U,
                           A740_CS_RGB_FULL_G22_P709,
                           2400, 100, 300, 150, 0x72000000U);
    planes[0].dst_r = 3000;
    planes[0].dst_b = 400;

    memset(&mdp, 0, sizeof(mdp));
    CHECK(a740_d10_mpo_plan_frame_ex(planes, 4U, 3000U, 2120U, 0U, &plan, NULL) == 1);
    CHECK(plan.stage_count == 4U);
    CHECK(plan.pipe_count == 7U); /* 4 desktop + video + UI + top */
    for (uint32_t i = 0U; i < plan.pipe_count; i++) {
        const A740_MPO_HW_PIPE *hp = &plan.pipes[i];
        CHECK((uint32_t)hp->pipe_id < 8U);
        if (hp->layer_index == 0U) {
            found_top = 1;
            CHECK(hp->pipe_id == 3U);         /* VIG3 */
            CHECK(hp->is_vig == 1U && hp->scaler_en == 1U);
            CHECK(hp->stage_idx == 3U);       /* stage 8 */
            CHECK(hp->src_w == 300U && hp->out_w == 600U);
            CHECK(hp->src_h == 150U && hp->out_h == 300U);
            CHECK(hp->out_x == 2400U - 1500U && hp->out_y == 100U);
        }
    }
    CHECK(found_top == 1);
    /* VIG3 (p=3) rect0 stage field is 3-bit at ext[0] bits26..28: 8 & 7 = 0. */
    CHECK(((plan.d10_ctl_pair[1][0] >> 26) & 0x7U) == 0U);
    /* Overflow bit4 in ext[1] secondary mask bit6 must be set. */
    CHECK((plan.d10_ctl_pair[1][1] & (1U << 6)) != 0U);
    CHECK((plan.d10_ctl_pair[1][1] & ~(1U << 6)) == 0U);
    /* VIG3 rect1 4-bit field at ext[3] bits12..15 = 8. */
    CHECK(((plan.d10_ctl_pair[1][3] >> 12) & 0xFU) == 8U);

    a740_d10_mpo_commit_plan_ex(&io, &plan, NULL, NULL, NULL);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(2)) == plan.d10_ctl_pair[1][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL_LAYER(3)) == plan.d10_ctl_pair[1][0]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL0_OFF + 0x40U + 8U) == plan.d10_ctl_pair[1][1]);
    CHECK(mock_rd32(&mdp, A740_D10_CTL0_OFF + 0x40U + 12U) == plan.d10_ctl_pair[1][1]);
    /* Scaled RGB VIG QSEED op mode: YUV bit12 off, RGB bit10/bit29 on. */
    {
        const A740_MPO_HW_PIPE *top = NULL;
        uint32_t v = 0U;
        for (uint32_t i = 0U; i < plan.pipe_count; i++) {
            if (plan.pipes[i].layer_index == 0U) {
                top = &plan.pipes[i];
            }
        }
        CHECK(top != NULL);
        if (top) {
            uint32_t off = top->sspp_off;
            /* 8-bit RGB isDx=0 -> VD bit14 on, RGB bit10/bit29 on. */
            CHECK(mock_find_last(&mdp, off + 0xA04U, &v) &&
                  v == (1U | (3U << 16) | (1U << 14) | (1U << 10) | (1U << 29)));
            CHECK(mock_find_last(&mdp, off + 0x138U, &v) && v == (1U << 31));
        }
    }
    CHECK(mdp.target1_touched == 0 && mdp.dma_vig_only == 0);
}

/* ============================================================================
 * Main
 * ========================================================================== */
int main(void)
{
    test_single_linear_8bit();
    test_single_ubwc4();
    test_single_10bit();
    test_single_fp16();
    test_two_plane_video(0);
    test_two_plane_video(1);
    test_four_plane_stage8(0);
    test_four_plane_stage8(1);
    test_cross_slice_moving_overlay();
    test_hdr_colorspace_registers();
    test_misc_and_invariants();
    test_stage8_vig_overflow_bit();

    if (g_Fail == 0) {
        printf("ALL DPU10 MPO HOST TESTS PASSED!\n");
        return 0;
    }
    fprintf(stderr, "%d DPU10 MPO HOST TEST(S) FAILED\n", g_Fail);
    return 1;
}