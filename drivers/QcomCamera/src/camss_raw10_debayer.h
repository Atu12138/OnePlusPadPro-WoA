/*
 * camss_raw10_debayer.h - Fast freestanding MIPI CSI-2 packed RAW10 -> NV12 debayer
 * for OnePlus Pad Pro (OPD2404 / SM8650) SmartSens SC1320CS (Rear 1920x1080) and
 * SC820CS (Front 3264x2448). Mirrors the hardware-proven PadCamera debayer path:
 *   - MIPI RAW10 packed 5 bytes / 4 pixels: row[(x >> 2) * 5 + (x & 3)] = pixel MSB
 *     (matches CSID RDI0 decode_fmt=0xF payload-only + VFE WM0 PACKER_CFG=0 PLAIN_128)
 *   - 2x2 BGGR quad at (sx,sy): (0,0)=B (0,1)=Gb (1,0)=Gr (1,1)=R
 *   - 4:3 source modes (Front 3264x2448) are center-cropped to 16:9 before scaling
 *   - sRGB gamma 2.2 LUT + grey-world white-balance gains (Q8) from cam_ae_awb.h
 *   - NV12 output: Y plane (dst_w*dst_h) followed by interleaved UV plane
 * v5.0.7.0: fixes the unsigned fixed-point center-bias underflow that wrapped every sample
 * coordinate to cell 32767 (massive out-of-bounds read -> constant garbage image), and
 * replaces the heavy 10-bit bilinear interpolator with the fast 4-read-per-pair reference
 * algorithm so a 30 fps frame does not starve the CPU.
 * v5.1.0.0: closed-loop AE now regulates sensor exposure/gain to mid-tone luma ~120;
 * debayer applies temporally-damped grey-world AWB Q8 gains (0.65x..1.85x) provided by
 * cam_ae_awb_update() through cam_debayer_raw10_to_nv12_wb(). The old crude per-frame
 * 80/mG software auto-gain is removed (unity green gain) so AE luma targets are stable.
 */
#ifndef CAMSS_RAW10_DEBAYER_H
#define CAMSS_RAW10_DEBAYER_H

#include <stdint.h>
#include <stddef.h>
#include "cam_ae_awb.h"

/* ---- Debayer RAW10 -> NV12 with explicit grey-world WB Q8 gains ----
 * wb_r_q8 / wb_b_q8: Q8 gains (256 = 1.0x, clamped 0.65x..1.85x by AE/AWB loop).
 * Green channel stays unity so AWB is chroma-only and does not disturb AE luma. */
static inline void cam_debayer_raw10_to_nv12_wb(
    const uint8_t *raw, uint32_t raw_w, uint32_t raw_h, uint32_t raw_stride,
    CAM_BAYER_FMT fmt, int mirror_x, uint32_t wb_r_q8, uint32_t wb_b_q8,
    uint8_t *nv12_dst, uint32_t dst_w, uint32_t dst_h)
{
    if (!raw || !nv12_dst || raw_w < 4U || raw_h < 4U || raw_w > 8192U || raw_h > 8192U ||
        (raw_w & 3U) || (raw_h & 1U) || raw_stride < (raw_w >> 2) * 5U ||
        dst_w < 2U || dst_h < 2U || (dst_w & 1U) || (dst_h & 1U) ||
        dst_w > raw_w || dst_h > raw_h) return;

    if (wb_r_q8 == 0U) wb_r_q8 = CAM_AWB_UNITY_Q8;
    if (wb_b_q8 == 0U) wb_b_q8 = CAM_AWB_UNITY_Q8;

    /* 4:3 sensor mode (Front SC820CS 3264x2448) -> center-crop to 16:9 like PadCamera. */
    uint32_t src_y0 = 0U, crop_h = raw_h;
    if ((uint64_t)raw_w * 9ULL < (uint64_t)raw_h * 16ULL) {
        uint32_t ch = (raw_w * 9U / 16U) & ~1U;
        if (ch >= 4U && ch <= raw_h) {
            src_y0 = ((raw_h - ch) / 2U) & ~1U;
            crop_h = ch;
        }
    }

    uint8_t *uvplane = nv12_dst + (size_t)dst_w * dst_h;
    for (uint32_t oy = 0; oy < dst_h; oy++) {
        const uint32_t sy = (src_y0 + (oy * crop_h) / dst_h) & ~1U;
        const uint8_t *row0 = raw + (size_t)sy * raw_stride;
        const uint8_t *row1 = row0 + raw_stride;
        uint8_t *yrow = nv12_dst + (size_t)oy * dst_w;
        uint8_t *uvrow = uvplane + (size_t)(oy >> 1) * dst_w;
        const int write_uv = ((oy & 1U) == 0U);
        for (uint32_t ox = 0; ox < dst_w; ox += 2U) {
            int32_t r2[2], g2[2], b2[2];
            for (uint32_t k = 0; k < 2U; k++) {
                const uint32_t dx = mirror_x ? (dst_w - 1U - (ox + k)) : (ox + k);
                const uint32_t sx = ((uint32_t)(((uint64_t)dx * raw_w) / dst_w)) & ~1U;
                const int32_t a = (int32_t)cam_raw10_msb(row0, sx);
                const int32_t b = (int32_t)cam_raw10_msb(row0, sx + 1U);
                const int32_t c = (int32_t)cam_raw10_msb(row1, sx);
                const int32_t d = (int32_t)cam_raw10_msb(row1, sx + 1U);
                int32_t r, g, bl;
                if (fmt == CAM_BAYER_GRBG) {
                    r = cam_sub16(b); g = cam_sub16((a + d) >> 1); bl = cam_sub16(c);
                } else {
                    r = cam_sub16(d); g = cam_sub16((b + c) >> 1); bl = cam_sub16(a);
                }
                uint32_t ri = ((uint32_t)r * wb_r_q8 + 128U) >> 8;
                uint32_t gi = (uint32_t)g; /* unity green: AWB is chroma-only */
                uint32_t bi = ((uint32_t)bl * wb_b_q8 + 128U) >> 8;
                if (ri > 255U) ri = 255U;
                if (gi > 255U) gi = 255U;
                if (bi > 255U) bi = 255U;
                r2[k] = g_CamGammaLut[ri];
                g2[k] = g_CamGammaLut[gi];
                b2[k] = g_CamGammaLut[bi];
                const int32_t yv = (77 * r2[k] + 150 * g2[k] + 29 * b2[k]) >> 8;
                yrow[ox + k] = cam_clamp_u8(yv);
            }
            if (write_uv) {
                const int32_t rm = (r2[0] + r2[1]) >> 1;
                const int32_t gm = (g2[0] + g2[1]) >> 1;
                const int32_t bm = (b2[0] + b2[1]) >> 1;
                const int32_t u = ((-43 * rm - 85 * gm + 128 * bm) >> 8) + 128;
                const int32_t v = ((128 * rm - 107 * gm - 21 * bm) >> 8) + 128;
                uvrow[ox]      = cam_clamp_u8(u);
                uvrow[ox + 1U] = cam_clamp_u8(v);
            }
        }
    }
}

/* Backwards-compatible wrapper: one-shot grey-world AWB clamped 0.65x..1.85x.
 * The kernel frame worker uses cam_ae_awb_update() + cam_debayer_raw10_to_nv12_wb()
 * for temporally smoothed continuous AWB. */
static inline void cam_debayer_raw10_to_nv12(
    const uint8_t *raw, uint32_t raw_w, uint32_t raw_h, uint32_t raw_stride,
    CAM_BAYER_FMT fmt, int mirror_x, uint8_t *nv12_dst, uint32_t dst_w, uint32_t dst_h)
{
    CAM_AE_STATS st;
    uint32_t r_gain = CAM_AWB_UNITY_Q8;
    uint32_t b_gain = CAM_AWB_UNITY_Q8;
    cam_ae_stats_compute(raw, raw_w, raw_h, raw_stride, fmt, &st);
    if (st.weight_sum != 0U && st.r_avg >= 4U && st.g_avg >= 4U && st.b_avg >= 4U) {
        r_gain = cam_ae_clamp_u32((st.g_avg << 8) / st.r_avg,
                                  CAM_AWB_GAIN_MIN_Q8, CAM_AWB_GAIN_MAX_Q8);
        b_gain = cam_ae_clamp_u32((st.g_avg << 8) / st.b_avg,
                                  CAM_AWB_GAIN_MIN_Q8, CAM_AWB_GAIN_MAX_Q8);
    }
    cam_debayer_raw10_to_nv12_wb(raw, raw_w, raw_h, raw_stride, fmt, mirror_x,
                                 r_gain, b_gain, nv12_dst, dst_w, dst_h);
}
#endif