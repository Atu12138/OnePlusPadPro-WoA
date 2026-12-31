/*
 * dp.c - Mainline-based SM8550 DisplayPort Alt-Mode Controller + QMP Combo PHY + PS5169 Retimer
 *
 * Implements:
 *   1. Alt-Mode IPC Receiver (\Callback\WinShengDpAltMode + \Callback\WinShengDpAltModeReq)
 *      with dedicated PASSIVE_LEVEL system worker thread
 *   2. Parade PS5169 Type-C retimer mux configuration & chip ID probe (I2C 0x28 on QUP1 SE0 0x00A80000)
 *   3. Freestanding 1:1 Linux-mainline HW core (dp_hw_core.c): QMP v6 PHY, DISP_CC DP0 clocks,
 *      DP AUX / DPCD / EDID / DP 1.4 Link Training / MSA & TU / DPU 9.0 INTF_0
 *   4. DisplayPort Audio (CTA-861 EDID SAD, ACR M/N, SDP parity, Audio InfoFrame, auto-enable)
 *   5. Strictly clock-gated kernel MMIO & GENI I2C access (NEVER faults on gated clocks)
 */
#ifdef _KERNEL_MODE
#include "adreno740.h"
#endif
#include "dp.h"
#include "dp_hw_core.h"

/* ============================================================================
 * Alt-Mode IPC Shared 32-bit Packed Contract
 * ========================================================================== */

uint32_t a740_dp_altmode_pack(const A740_DP_ALTMODE_EVENT *ev)
{
    uint32_t v = 0U;
    if (!ev) return 0U;
    v |= ((uint32_t)ev->port_idx & 0x0FU) << 0;
    v |= ((uint32_t)ev->orientation & 0x03U) << 4;
    v |= ((uint32_t)ev->mux_ctrl & 0x0FU) << 6;
    v |= ((uint32_t)ev->dp_pin_assignment & 0x3FU) << 10;
    v |= ((uint32_t)(ev->hpd_state ? 1U : 0U)) << 16;
    v |= ((uint32_t)(ev->hpd_irq ? 1U : 0U)) << 17;
    v |= ((uint32_t)(ev->magic ? ev->magic : A740_DP_ALTMODE_MAGIC) & 0xFFU) << 24;
    return v;
}

int a740_dp_altmode_unpack(uint32_t packed, A740_DP_ALTMODE_EVENT *out)
{
    uint8_t magic;
    if (!out) return -1;
    magic = (uint8_t)((packed >> 24) & 0xFFU);
    if (magic != A740_DP_ALTMODE_MAGIC) {
        return -2;
    }
    out->port_idx          = (uint8_t)((packed >> 0) & 0x0FU);
    out->orientation       = (uint8_t)((packed >> 4) & 0x03U);
    out->mux_ctrl          = (uint8_t)((packed >> 6) & 0x0FU);
    out->dp_pin_assignment = (uint8_t)((packed >> 10) & 0x3FU);
    out->hpd_state         = (uint8_t)((packed >> 16) & 0x01U);
    out->hpd_irq           = (uint8_t)((packed >> 17) & 0x01U);
    out->magic             = magic;
    return 0;
}

A740_DP_PIN_ASSIGN a740_dp_altmode_to_pin(const A740_DP_ALTMODE_EVENT *ev)
{
    if (!ev) return A740_DP_PIN_NONE;
    if (ev->dp_pin_assignment == A740_DP_IPC_PIN_C_4LANE ||
        ev->dp_pin_assignment == A740_DP_IPC_PIN_E) {
        return A740_DP_PIN_C_4LANE;
    }
    if (ev->dp_pin_assignment == A740_DP_IPC_PIN_D_2LANE ||
        ev->dp_pin_assignment == A740_DP_IPC_PIN_F) {
        return A740_DP_PIN_D_2LANE;
    }
    if (ev->mux_ctrl == A740_DP_MUX_DP_4LN) {
        return A740_DP_PIN_C_4LANE;
    }
    if (ev->mux_ctrl == A740_DP_MUX_USB3_DP_2LN) {
        return A740_DP_PIN_D_2LANE;
    }
    return A740_DP_PIN_NONE;
}

/* ============================================================================
 * Pure Mainline Protocol & Calculation Helpers (ASan/UBSan Host-Testable)
 * ========================================================================== */

uint8_t a740_ps5169_mode_byte(A740_DP_ORIENTATION orient, A740_DP_PIN_ASSIGN pin)
{
    if (orient == A740_DP_ORIENT_REVERSE) {
        if (pin == A740_DP_PIN_C_4LANE) return PS5169_MODE_DP_4LANE_FLIP;
        if (pin == A740_DP_PIN_D_2LANE) return PS5169_MODE_DP_2LANE_FLIP;
        return PS5169_MODE_USB_ONLY_FLIP;
    }
    if (pin == A740_DP_PIN_C_4LANE) return PS5169_MODE_DP_4LANE_NORM;
    if (pin == A740_DP_PIN_D_2LANE) return PS5169_MODE_DP_2LANE_NORM;
    return PS5169_MODE_USB_ONLY_NORM;
}

uint32_t a740_dp_pack_aux_header(uint8_t cmd, uint32_t addr, uint8_t len)
{
    uint32_t b0 = (((uint32_t)cmd & 0x0FU) << 4) | ((addr >> 16) & 0x0FU);
    uint32_t b1 = (addr >> 8) & 0xFFU;
    uint32_t b2 = addr & 0xFFU;
    uint32_t b3 = (len > 0U && len <= 16U) ? (uint32_t)(len - 1U) : 0U;
    return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
}

int a740_dp_parse_dpcd_caps(const uint8_t dpcd[16], A740_DP_LINK_CAPS *out)
{
    if (!dpcd || !out) return -1;
    uint8_t rev = dpcd[DPCD_REV];
    uint8_t rate = dpcd[DPCD_MAX_LINK_RATE];
    uint8_t lanes = dpcd[DPCD_MAX_LANE_COUNT] & 0x1FU;
    if (rev < 0x10U) return -2;
    if (rate > DP_LINK_RATE_HBR3) {
        rate = DP_LINK_RATE_HBR3; /* Clamp DP 2.0 UHBR docks to SM8550 QMP v6 max HBR3 (8.1 Gbps) */
    }
    if (rate != DP_LINK_RATE_RBR && rate != DP_LINK_RATE_HBR &&
        rate != DP_LINK_RATE_HBR2 && rate != DP_LINK_RATE_HBR3) {
        return -3;
    }
    if (lanes != 1U && lanes != 2U && lanes != 4U) return -4;
    out->dpcd_rev = rev;
    out->max_link_rate = rate;
    out->max_lane_count = lanes;
    out->enhanced_framing = (dpcd[DPCD_MAX_LANE_COUNT] & 0x80U) ? 1U : 0U;
    out->tps3_supported   = (rev >= 0x12U && (dpcd[DPCD_MAX_LANE_COUNT] & 0x40U)) ? 1U : 0U;
    out->tps4_supported   = (rev >= 0x14U && (dpcd[DPCD_MAX_DOWNSPREAD] & 0x80U)) ? 1U : 0U;
    out->downspread       = (dpcd[DPCD_MAX_DOWNSPREAD] & 0x01U) ? 1U : 0U;
    out->assr_capable     = (dpcd[DPCD_EDP_CONFIG_CAP] & 0x01U) ? 1U : 0U;
    out->aux_rd_interval  = (uint8_t)(dpcd[DPCD_TRAINING_AUX_RD_INT] & 0x7FU);
    return 0;
}

static uint32_t dp_link_rate_khz(uint8_t rate_code)
{
    switch (rate_code) {
    case DP_LINK_RATE_RBR:  return 162000U;
    case DP_LINK_RATE_HBR:  return 270000U;
    case DP_LINK_RATE_HBR2: return 540000U;
    case DP_LINK_RATE_HBR3: return 810000U;
    default:                return 0U;
    }
}

int a740_dp_select_link_config(const A740_DP_LINK_CAPS *caps, const A740_DP_TIMING *t,
                               uint8_t *out_rate, uint8_t *out_lanes)
{
    static const uint8_t kRates[4] = {
        DP_LINK_RATE_RBR, DP_LINK_RATE_HBR, DP_LINK_RATE_HBR2, DP_LINK_RATE_HBR3
    };
    static const uint8_t kLanes[3] = { 1U, 2U, 4U };

    if (!caps || !t || !out_rate || !out_lanes || t->pixel_clk_khz == 0U) return -1;

    uint64_t need_kbps = (uint64_t)t->pixel_clk_khz * 24ULL;
    for (unsigned li = 0; li < 3U; li++) {
        uint8_t lanes = kLanes[li];
        if (lanes > caps->max_lane_count) continue;
        for (unsigned ri = 0; ri < 4U; ri++) {
            uint8_t rate = kRates[ri];
            if (rate > caps->max_link_rate) continue;
            uint64_t avail_kbps = (uint64_t)dp_link_rate_khz(rate) * 8ULL * (uint64_t)lanes;
            if (avail_kbps >= need_kbps) {
                *out_rate = rate;
                *out_lanes = lanes;
                return 0;
            }
        }
    }
    return -2;
}

void a740_dp_compute_mvid_nvid(uint32_t pixel_clk_khz, uint8_t link_rate_code,
                               uint32_t *out_mvid, uint32_t *out_nvid)
{
    uint32_t lclk = dp_link_rate_khz(link_rate_code);
    uint32_t nvid = 0x8000U;
    uint32_t mvid = 0U;
    if (lclk > 0U && pixel_clk_khz > 0U) {
        mvid = (uint32_t)(((uint64_t)pixel_clk_khz * (uint64_t)nvid) / (uint64_t)lclk);
    }
    if (out_mvid) *out_mvid = mvid;
    if (out_nvid) *out_nvid = nvid;
}

static int dp_parse_dtd_18(const uint8_t d[18], A740_DP_TIMING *out)
{
    uint32_t pclk_10khz = (uint32_t)d[0] | ((uint32_t)d[1] << 8);
    if (pclk_10khz == 0U || !out) return -1;

    uint32_t h_act = (uint32_t)d[2] | (((uint32_t)(d[4] >> 4) & 0x0FU) << 8);
    uint32_t h_blk = (uint32_t)d[3] | (((uint32_t)(d[4] & 0x0FU)) << 8);
    uint32_t v_act = (uint32_t)d[5] | (((uint32_t)(d[7] >> 4) & 0x0FU) << 8);
    uint32_t v_blk = (uint32_t)d[6] | (((uint32_t)(d[7] & 0x0FU)) << 8);
    uint32_t h_fp  = (uint32_t)d[8] | (((uint32_t)(d[11] >> 6) & 0x03U) << 8);
    uint32_t h_sw  = (uint32_t)d[9] | (((uint32_t)(d[11] >> 4) & 0x03U) << 8);
    uint32_t v_fp  = ((uint32_t)(d[10] >> 4) & 0x0FU) | (((uint32_t)(d[11] >> 2) & 0x03U) << 4);
    uint32_t v_sw  = ((uint32_t)(d[10] & 0x0FU)) | (((uint32_t)(d[11] & 0x03U)) << 4);

    if (h_act < 640U || v_act < 480U || h_act > 5120U || v_act > 2880U ||
        h_blk < 32U || v_blk < 8U || (d[17] & 0x80U) != 0U /* skip interlaced */) {
        return -2;
    }
    uint64_t total_px = (uint64_t)(h_act + h_blk) * (uint64_t)(v_act + v_blk);
    uint32_t pclk_khz = pclk_10khz * 10U;
    uint32_t hz = (total_px > 0ULL) ? (uint32_t)(((uint64_t)pclk_khz * 1000ULL + total_px / 2ULL) / total_px) : 60U;
    if (hz < 24U || hz > 480U) return -3;

    out->h_active = h_act;
    out->h_blank = h_blk;
    out->h_front_porch = h_fp;
    out->h_sync_width = h_sw;
    out->v_active = v_act;
    out->v_blank = v_blk;
    out->v_front_porch = v_fp;
    out->v_sync_width = v_sw;
    out->pixel_clk_khz = pclk_khz;
    out->refresh_hz = hz;
    out->hsync_pos = (d[17] & 0x02U) ? 1U : 0U;
    out->vsync_pos = (d[17] & 0x04U) ? 1U : 0U;
    return 0;
}

int a740_dp_parse_edid_preferred(const uint8_t *edid, size_t len, A740_DP_TIMING *out)
{
    if (!edid || len < 128U || !out) return -1;
    static const uint8_t hdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    for (unsigned i = 0; i < 8U; i++) {
        if (edid[i] != hdr[i]) return -2;
    }
    uint8_t sum = 0;
    for (unsigned i = 0; i < 128U; i++) sum = (uint8_t)(sum + edid[i]);
    if (sum != 0U) return -3;

    if (dp_parse_dtd_18(edid + 54, out) != 0) {
        return -4;
    }
    return 0;
}

int a740_dp_timing_fits_hw(const A740_DP_TIMING *t, uint8_t link_rate_code, uint8_t lanes)
{
    uint32_t lclk_khz;
    if (!t || t->h_active == 0U || t->v_active == 0U || t->pixel_clk_khz == 0U) {
        return 0;
    }
    if (t->h_active > 4096U || t->v_active > 2160U) {
        return 0;
    }
    if (t->pixel_clk_khz > A740_DP_MAX_PIXEL_CLK_KHZ) {
        return 0;
    }
    lclk_khz = dp_link_rate_khz(link_rate_code);
    if (lclk_khz == 0U || lanes == 0U || lanes > 4U) {
        return 0;
    }
    /* Uncompressed 8bpc RGB (24 bpp) vs available 8b/10b link symbol bandwidth */
    if ((uint64_t)t->pixel_clk_khz * 24ULL > (uint64_t)lclk_khz * 8ULL * (uint64_t)lanes) {
        return 0;
    }
    return 1;
}

static void dp_append_mode_unique(A740_DP_TIMING *modes, uint32_t *count, uint32_t max_modes,
                                  const A740_DP_TIMING *cand, uint8_t link_rate_code, uint8_t lanes)
{
    if (!modes || !count || !cand || *count >= max_modes) return;
    if (!a740_dp_timing_fits_hw(cand, link_rate_code, lanes)) return;
    for (uint32_t i = 0U; i < *count; i++) {
        if (modes[i].h_active == cand->h_active &&
            modes[i].v_active == cand->v_active &&
            modes[i].refresh_hz == cand->refresh_hz) {
            return;
        }
    }
    modes[(*count)++] = *cand;
}

/*
 * Parse all valid EDID DTDs (Block 0 + CTA-861 Block 1) plus safe standard/high-Hz modes
 * within the monitor's EDID max resolution & max vertical refresh rate and strictly
 * within SM8550's 675 MHz single-pixel DP clock + trained link bandwidth.
 */
uint32_t a740_dp_build_supported_modes(const uint8_t *edid, size_t len,
                                       uint8_t link_rate_code, uint8_t lanes,
                                       A740_DP_TIMING *out_modes, uint32_t max_modes)
{
    static const A740_DP_TIMING kStdModes[] = {
        /* 4K60 CVT-RB (533.250 MHz -> fits 2-lane HBR3 540 MHz & 4-lane HBR2+) */
        { 3840U, 160U,  48U, 32U, 2160U, 62U, 3U,  5U, 533250U,  60U, 1U, 0U },
        /* 4K30 CTA-861 VIC 95 (297.000 MHz -> fits 2-lane HBR2 360 MHz HDMI hubs) */
        { 3840U, 560U, 176U, 88U, 2160U, 90U, 8U, 10U, 297000U,  30U, 1U, 1U },
        /* 1440p144 CVT-RB (580.080 MHz) */
        { 2560U, 160U,  48U, 32U, 1440U, 41U, 3U,  5U, 580080U, 144U, 1U, 0U },
        /* 1440p120 CVT-RB (483.400 MHz -> fits 2-lane HBR3 540 MHz) */
        { 2560U, 160U,  48U, 32U, 1440U, 41U, 3U,  5U, 483400U, 120U, 1U, 0U },
        /* 1440p60 CVT-RB (241.500 MHz -> fits 2-lane HBR2 360 MHz) */
        { 2560U, 160U,  48U, 32U, 1440U, 41U, 3U,  5U, 241500U,  60U, 1U, 0U },
        /* 1080p240 CTA-861 (594.000 MHz -> fits 4-lane HBR2/HBR3) */
        { 1920U, 280U,  88U, 44U, 1080U, 45U, 4U,  5U, 594000U, 240U, 1U, 1U },
        /* 1080p144 CVT-RB (332.770 MHz -> fits 2-lane HBR2 360 MHz) */
        { 1920U, 160U,  48U, 32U, 1080U, 31U, 3U,  5U, 332770U, 144U, 1U, 0U },
        /* 1080p120 CTA-861 VIC 63 (297.000 MHz) */
        { 1920U, 280U,  88U, 44U, 1080U, 45U, 4U,  5U, 297000U, 120U, 1U, 1U },
        /* 1080p60 CTA-861 VIC 16 (148.500 MHz) */
        { 1920U, 280U,  88U, 44U, 1080U, 45U, 4U,  5U, 148500U,  60U, 1U, 1U },
        /* 1600x900@60 VESA DMT (108.000 MHz -> ensures selectable resolutions on 1080p monitors) */
        { 1600U, 200U,  24U, 80U,  900U, 100U, 1U, 3U, 108000U,  60U, 1U, 1U },
        /* 1280x720@60 CTA-861 VIC 4 (74.250 MHz) */
        { 1280U, 370U, 110U, 40U,  720U,  30U, 5U, 5U,  74250U,  60U, 1U, 1U },
    };
    uint32_t count = 0U;
    uint32_t max_w = 0U, max_h = 0U, max_vrate = 60U;
    uint32_t pref_w = 0U, pref_h = 0U;

    if (!out_modes || max_modes == 0U) return 0U;

    if (edid && len >= 128U) {
        static const uint8_t hdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
        int hdr_ok = 1;
        uint8_t sum = 0U;
        for (unsigned i = 0U; i < 8U; i++) {
            if (edid[i] != hdr[i]) hdr_ok = 0;
        }
        for (unsigned i = 0U; i < 128U; i++) sum = (uint8_t)(sum + edid[i]);

        if (hdr_ok && sum == 0U) {
            /* Scan Block 0 descriptors (4 x 18B at 54, 72, 90, 108) */
            for (unsigned off = 54U; off <= 108U; off += 18U) {
                const uint8_t *d = edid + off;
                if (d[0] == 0U && d[1] == 0U && d[2] == 0U && d[3] == 0xFDU) {
                    /* Monitor Range Limits: byte 6 = max vertical rate (Hz) */
                    uint32_t vr = (uint32_t)d[6];
                    if ((d[4] & 0x02U) != 0U) vr += 255U; /* EDID 1.4 +255 Hz offset */
                    if (vr > max_vrate && vr <= 480U) max_vrate = vr;
                } else {
                    A740_DP_TIMING t;
                    if (dp_parse_dtd_18(d, &t) == 0) {
                        if (pref_w == 0U) { pref_w = t.h_active; pref_h = t.v_active; }
                        if (t.h_active > max_w) max_w = t.h_active;
                        if (t.v_active > max_h) max_h = t.v_active;
                        if (t.refresh_hz > max_vrate) max_vrate = t.refresh_hz;
                        dp_append_mode_unique(out_modes, &count, max_modes, &t, link_rate_code, lanes);
                    }
                }
            }
            /* Scan extension blocks 1..N (CTA-861 + DisplayID 1.3/2.0 Detailed Timings) */
            for (unsigned blk_off = 128U; blk_off + 128U <= len; blk_off += 128U) {
                const uint8_t *blk = edid + blk_off;
                uint8_t csum = 0U;
                for (unsigned i = 0U; i < 128U; i++) csum = (uint8_t)(csum + blk[i]);
                if (csum != 0U) {
                    continue;
                }
                if (blk[0] == A740_DP_EDID_EXT_CTA) {
                    uint8_t dtd_off = blk[2];
                    if (dtd_off >= 4U && dtd_off <= 127U) {
                        /* Scan CTA-861 Video Data Block (tag 2) so VIC-only HDMI caps raise max_w/h/vrate */
                        unsigned pos = 4U;
                        unsigned end = (unsigned)dtd_off;
                        while (pos < end) {
                            uint8_t hdr = blk[pos++];
                            uint8_t tag = (uint8_t)((hdr >> 5) & 0x07U);
                            uint8_t db_len = (uint8_t)(hdr & 0x1FU);
                            if (pos + (unsigned)db_len > end) break;
                            if (tag == 2U) {
                                for (unsigned j = 0U; j < (unsigned)db_len; j++) {
                                    uint8_t svd = blk[pos + j];
                                    uint8_t vic = (svd >= 129U && svd <= 192U) ? (uint8_t)(svd & 0x7FU) : svd;
                                    if (vic == 95U || vic == 96U || vic == 97U || vic == 117U || vic == 118U) {
                                        if (3840U > max_w) max_w = 3840U;
                                        if (2160U > max_h) max_h = 2160U;
                                        if ((vic == 117U || vic == 118U) && 120U > max_vrate) max_vrate = 120U;
                                    } else if (vic == 63U || vic == 64U) {
                                        if (1920U > max_w) max_w = 1920U;
                                        if (1080U > max_h) max_h = 1080U;
                                        if (120U > max_vrate) max_vrate = 120U;
                                    } else if (vic == 16U || vic == 31U) {
                                        if (1920U > max_w) max_w = 1920U;
                                        if (1080U > max_h) max_h = 1080U;
                                    }
                                }
                            }
                            pos += (unsigned)db_len;
                        }
                        if (dtd_off <= 108U) {
                            for (unsigned off = (unsigned)dtd_off; off + 18U <= 127U; off += 18U) {
                                A740_DP_TIMING t;
                                if (dp_parse_dtd_18(blk + off, &t) == 0) {
                                    if (t.h_active > max_w) max_w = t.h_active;
                                    if (t.v_active > max_h) max_h = t.v_active;
                                    if (t.refresh_hz > max_vrate) max_vrate = t.refresh_hz;
                                    dp_append_mode_unique(out_modes, &count, max_modes, &t, link_rate_code, lanes);
                                }
                            }
                        }
                    }
                } else if (blk[0] == A740_DP_EDID_EXT_DISPLAYID) {
                    /* DisplayID 1.3 (Type I, tag 0x03, 10 kHz pclk) & 2.0 (Type VII, tag 0x22, 1 kHz pclk) */
                    uint8_t did_ver = blk[1];
                    uint8_t did_bytes = blk[2];
                    if (did_bytes <= 121U) {
                        uint8_t dsum = 0U;
                        for (unsigned i = 1U; i < 6U + (unsigned)did_bytes; i++) {
                            dsum = (uint8_t)(dsum + blk[i]);
                        }
                        if (dsum == 0U) {
                            unsigned pos = 5U;
                            unsigned end = 5U + (unsigned)did_bytes;
                            while (pos + 3U <= end) {
                                uint8_t tag = blk[pos];
                                uint8_t dlen = blk[pos + 2U];
                                pos += 3U;
                                if (pos + (unsigned)dlen > end) break;
                                if (tag == 0x03U || tag == 0x22U) {
                                    for (unsigned toff = 0U; toff + 20U <= (unsigned)dlen; toff += 20U) {
                                        const uint8_t *td = blk + pos + toff;
                                        uint32_t raw_pclk = (uint32_t)td[0] | ((uint32_t)td[1] << 8) | ((uint32_t)td[2] << 16);
                                        uint8_t flags = td[3];
                                        if ((flags & 0x10U) != 0U) continue; /* skip interlaced */
                                        uint32_t pclk_khz = (tag == 0x22U || did_ver >= 0x20U)
                                                          ? (raw_pclk + 1U)
                                                          : ((raw_pclk + 1U) * 10U);
                                        uint32_t h_act = ((uint32_t)td[4] | ((uint32_t)td[5] << 8)) + 1U;
                                        uint32_t h_blk = ((uint32_t)td[6] | ((uint32_t)td[7] << 8)) + 1U;
                                        uint32_t h_fp  = ((uint32_t)td[8] | (((uint32_t)(td[9] & 0x7FU)) << 8)) + 1U;
                                        uint32_t h_sw  = ((uint32_t)td[10] | ((uint32_t)td[11] << 8)) + 1U;
                                        uint32_t v_act = ((uint32_t)td[12] | ((uint32_t)td[13] << 8)) + 1U;
                                        uint32_t v_blk = ((uint32_t)td[14] | ((uint32_t)td[15] << 8)) + 1U;
                                        uint32_t v_fp  = ((uint32_t)td[16] | (((uint32_t)(td[17] & 0x7FU)) << 8)) + 1U;
                                        uint32_t v_sw  = ((uint32_t)td[18] | ((uint32_t)td[19] << 8)) + 1U;
                                        if (h_act >= 640U && v_act >= 480U && h_blk > 0U && v_blk > 0U && pclk_khz > 0U) {
                                            uint64_t tot = (uint64_t)(h_act + h_blk) * (uint64_t)(v_act + v_blk);
                                            uint32_t hz = (tot > 0ULL) ? (uint32_t)(((uint64_t)pclk_khz * 1000ULL + (tot / 2ULL)) / tot) : 60U;
                                            if (hz >= 24U && hz <= 480U) {
                                                A740_DP_TIMING t;
                                                t.h_active = h_act;
                                                t.h_blank = h_blk;
                                                t.h_front_porch = h_fp;
                                                t.h_sync_width = h_sw;
                                                t.v_active = v_act;
                                                t.v_blank = v_blk;
                                                t.v_front_porch = v_fp;
                                                t.v_sync_width = v_sw;
                                                t.pixel_clk_khz = pclk_khz;
                                                t.refresh_hz = hz;
                                                t.hsync_pos = (td[9] & 0x80U) ? 1U : 0U;
                                                t.vsync_pos = (td[17] & 0x80U) ? 1U : 0U;
                                                if (t.h_active > max_w) max_w = t.h_active;
                                                if (t.v_active > max_h) max_h = t.v_active;
                                                if (t.refresh_hz > max_vrate) max_vrate = t.refresh_hz;
                                                dp_append_mode_unique(out_modes, &count, max_modes, &t, link_rate_code, lanes);
                                            }
                                        }
                                    }
                                }
                                pos += (unsigned)dlen;
                            }
                        }
                    }
                }
            }
        }
    }

    if (max_w == 0U || max_h == 0U) {
        max_w = 1920U;
        max_h = 1080U;
    }
    /* First, if preferred EDID resolution had pclk > 675 MHz (e.g. 1080p@320Hz or 4K@160Hz),
     * prefer the highest standard mode at that exact resolution! */
    if (count == 0U && pref_w > 0U && pref_h > 0U) {
        for (size_t i = 0; i < sizeof(kStdModes) / sizeof(kStdModes[0]); i++) {
            if (kStdModes[i].h_active == pref_w && kStdModes[i].v_active == pref_h &&
                kStdModes[i].refresh_hz <= max_vrate) {
                dp_append_mode_unique(out_modes, &count, max_modes, &kStdModes[i], link_rate_code, lanes);
            }
        }
    }
    /* Append remaining standard modes <= monitor max resolution & max vertical refresh rate */
    for (size_t i = 0; i < sizeof(kStdModes) / sizeof(kStdModes[0]); i++) {
        if (kStdModes[i].h_active <= max_w && kStdModes[i].v_active <= max_h &&
            kStdModes[i].refresh_hz <= max_vrate) {
            dp_append_mode_unique(out_modes, &count, max_modes, &kStdModes[i], link_rate_code, lanes);
        }
    }
    if (count == 0U) {
        /* Absolute fallback 1080p60 */
        out_modes[count++] = kStdModes[sizeof(kStdModes) / sizeof(kStdModes[0]) - 1U];
    }
    return count;
}

static uint8_t dp_lane_status(const uint8_t link_status[6], uint8_t lane)
{
    uint8_t byte = link_status[lane >> 1];
    return (lane & 1U) ? (uint8_t)((byte >> 4) & 0x0FU) : (uint8_t)(byte & 0x0FU);
}

int a740_dp_check_cr_done(const uint8_t link_status[6], uint8_t lanes)
{
    if (!link_status || lanes == 0U || lanes > 4U) return 0;
    for (uint8_t i = 0; i < lanes; i++) {
        if ((dp_lane_status(link_status, i) & 0x01U) == 0U) return 0;
    }
    return 1;
}

int a740_dp_check_eq_done(const uint8_t link_status[6], uint8_t lanes)
{
    if (!link_status || lanes == 0U || lanes > 4U) return 0;
    if ((link_status[2] & 0x01U) == 0U) return 0; /* INTERLANE_ALIGN_DONE */
    for (uint8_t i = 0; i < lanes; i++) {
        if ((dp_lane_status(link_status, i) & 0x07U) != 0x07U) return 0; /* CR + EQ + SYM_LOCK */
    }
    return 1;
}

/* ============================================================================
 * DisplayPort Audio Core (Pure Host-Testable, Mainline dp_audio.c / dp_utils.c)
 * ========================================================================== */

static uint8_t dp_edid_checksum(const uint8_t block[128])
{
    uint8_t sum = 0U;
    for (unsigned i = 0; i < 128U; i++) {
        sum = (uint8_t)(sum + block[i]);
    }
    return sum;
}

int a740_dp_parse_edid_audio(const uint8_t *edid, size_t len, A740_DP_AUDIO_CAPS *out)
{
    static const uint8_t kEdidHdr[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };

    if (!edid || len < 128U || !out) return -1;

    {
        uint8_t *p = (uint8_t *)out;
        for (size_t i = 0; i < sizeof(*out); i++) p[i] = 0U;
    }

    for (unsigned i = 0; i < 8U; i++) {
        if (edid[i] != kEdidHdr[i]) return -2;
    }
    if (dp_edid_checksum(edid) != 0U) return -3;

    uint8_t ext_count = edid[126];
    size_t max_ext = (len / 128U) - 1U;
    size_t scan_ext = (ext_count < max_ext) ? (size_t)ext_count : max_ext;

    for (size_t blk = 1U; blk <= scan_ext; blk++) {
        const uint8_t *ext = edid + blk * 128U;
        if (ext[0] != A740_DP_EDID_EXT_CTA) {
            continue;
        }
        if (dp_edid_checksum(ext) != 0U) {
            return -4;
        }
        out->has_cta_ext = 1U;
        if ((ext[3] & A740_DP_CTA_BASIC_AUDIO_BIT) != 0U) {
            out->basic_audio = 1U;
        }

        uint8_t rev = ext[1];
        uint8_t dtd_off = ext[2];
        if (rev >= 3U && dtd_off > 4U && dtd_off <= 127U) {
            size_t pos = 4U;
            while (pos < (size_t)dtd_off) {
                uint8_t hdr = ext[pos++];
                uint8_t tag = (uint8_t)((hdr >> 5) & 0x07U);
                uint8_t db_len = (uint8_t)(hdr & 0x1FU);
                if (pos + (size_t)db_len > (size_t)dtd_off) {
                    break;
                }
                if (tag == A740_DP_CTA_TAG_AUDIO) {
                    for (size_t j = 0; j + 3U <= (size_t)db_len; j += 3U) {
                        uint8_t b0 = ext[pos + j];
                        uint8_t b1 = ext[pos + j + 1U];
                        uint8_t b2 = ext[pos + j + 2U];
                        uint8_t fmt = (uint8_t)((b0 >> 3) & 0x0FU);
                        uint8_t ch  = (uint8_t)((b0 & 0x07U) + 1U);
                        uint8_t rates = (uint8_t)(b1 & 0x7FU);
                        uint8_t bits = (fmt == A740_DP_AUD_FMT_LPCM) ? (uint8_t)(b2 & 0x07U) : b2;

                        if (fmt == 0U) {
                            continue;
                        }
                        if (out->sad_count < A740_DP_SAD_MAX) {
                            A740_DP_AUDIO_SAD *sad = &out->sads[out->sad_count++];
                            sad->format_code = fmt;
                            sad->max_channels = ch;
                            sad->rate_mask = rates;
                            sad->bit_depth_mask = bits;
                        }
                        if (fmt == A740_DP_AUD_FMT_LPCM) {
                            if (ch > out->max_lpcm_channels) {
                                out->max_lpcm_channels = ch;
                            }
                            out->lpcm_rate_mask = (uint8_t)(out->lpcm_rate_mask | rates);
                            out->lpcm_bits_mask = (uint8_t)(out->lpcm_bits_mask | bits);
                        }
                    }
                } else if (tag == A740_DP_CTA_TAG_SPEAKER && db_len >= 1U) {
                    out->speaker_alloc = ext[pos];
                }
                pos += (size_t)db_len;
            }
        }
    }

    if (out->basic_audio && out->max_lpcm_channels == 0U) {
        out->max_lpcm_channels = 2U;
        out->lpcm_rate_mask = (uint8_t)(A740_DP_AUD_RATE_32K |
                                        A740_DP_AUD_RATE_44K1 |
                                        A740_DP_AUD_RATE_48K);
        out->lpcm_bits_mask = A740_DP_AUD_BITS_16;
    }

    return 0;
}

int a740_dp_calc_audio_acr(uint8_t link_rate_code, uint32_t sample_rate_hz,
                           uint32_t *out_m, uint32_t *out_n)
{
    typedef struct {
        uint32_t fs_hz;
        uint32_t m_rbr;
        uint32_t m_hbr;
        uint32_t m_hbr2;
        uint32_t m_hbr3;
    } DP_ACR_ENTRY;

    static const DP_ACR_ENTRY kAcrTable[] = {
        {  32000U,    3314U,     1988U,      994U,       663U },
        {  44100U,    4567U,     2740U,     1370U,       913U },
        {  48000U,    4971U,     2983U,     1491U,       994U },
        {  88200U,    9134U,     5481U,     2740U,      1827U },
        {  96000U,    9942U,     5965U,     2983U,      1988U },
        { 176400U,   18269U,    10961U,     5481U,      3654U },
        { 192000U,   19884U,    11930U,     5965U,      3977U },
    };

    if (!out_m || !out_n) return -1;

    for (size_t i = 0; i < sizeof(kAcrTable) / sizeof(kAcrTable[0]); i++) {
        if (kAcrTable[i].fs_hz != sample_rate_hz) {
            continue;
        }
        uint32_t m = 0U;
        switch (link_rate_code) {
        case DP_LINK_RATE_RBR:  m = kAcrTable[i].m_rbr;  break;
        case DP_LINK_RATE_HBR:  m = kAcrTable[i].m_hbr;  break;
        case DP_LINK_RATE_HBR2: m = kAcrTable[i].m_hbr2; break;
        case DP_LINK_RATE_HBR3: m = kAcrTable[i].m_hbr3; break;
        default:                return -2;
        }
        *out_m = m;
        *out_n = DP_AUDIO_ACR_NAUD_DEFAULT;
        return 0;
    }

    return -3;
}

uint32_t a740_dp_audio_acr_ctrl_reg(uint8_t link_rate_code)
{
    uint32_t select = 0U;
    switch (link_rate_code) {
    case DP_LINK_RATE_RBR:  select = 0U; break;
    case DP_LINK_RATE_HBR:  select = 1U; break;
    case DP_LINK_RATE_HBR2: select = 2U; break;
    case DP_LINK_RATE_HBR3: select = 3U; break;
    default:                select = 0U; break;
    }
    return (select << DP_AUDIO_ACR_CTRL_LINK_SHIFT) |
           DP_AUDIO_ACR_CTRL_ENABLE |
           DP_AUDIO_ACR_CTRL_GTC_EN |
           DP_AUDIO_ACR_CTRL_N_MULT_EN;
}

static uint8_t dp_sdp_get_g0(uint8_t data)
{
    uint8_t c0 = (uint8_t)((data >> 0) & 1U);
    uint8_t c1 = (uint8_t)((data >> 1) & 1U);
    uint8_t c2 = (uint8_t)((data >> 2) & 1U);
    uint8_t c3 = (uint8_t)((data >> 3) & 1U);
    uint8_t g0 = c3;
    uint8_t g1 = (uint8_t)(c0 ^ c3);
    uint8_t g2 = c1;
    uint8_t g3 = c2;
    return (uint8_t)(g0 | (g1 << 1) | (g2 << 2) | (g3 << 3));
}

static uint8_t dp_sdp_get_g1(uint8_t data)
{
    uint8_t c0 = (uint8_t)((data >> 0) & 1U);
    uint8_t c1 = (uint8_t)((data >> 1) & 1U);
    uint8_t c2 = (uint8_t)((data >> 2) & 1U);
    uint8_t c3 = (uint8_t)((data >> 3) & 1U);
    uint8_t g0 = (uint8_t)(c0 ^ c3);
    uint8_t g1 = (uint8_t)(c0 ^ c1 ^ c3);
    uint8_t g2 = (uint8_t)(c1 ^ c2);
    uint8_t g3 = (uint8_t)(c2 ^ c3);
    return (uint8_t)(g0 | (g1 << 1) | (g2 << 2) | (g3 << 3));
}

uint8_t a740_dp_sdp_parity(uint32_t data)
{
    uint8_t x0 = 0U;
    uint8_t x1 = 0U;
    uint8_t num_nibbles = ((data & 0xFF00U) != 0U) ? 8U : 2U;

    for (uint8_t i = 0U; i < num_nibbles; i++) {
        uint8_t idata = (uint8_t)((data >> (i * 4U)) & 0x0FU);
        uint8_t ci = (uint8_t)(idata ^ x1);
        x1 = (uint8_t)(x0 ^ dp_sdp_get_g1(ci));
        x0 = dp_sdp_get_g0(ci);
    }

    return (uint8_t)(x1 | (x0 << 4));
}

void a740_dp_pack_sdp_header(uint8_t hb0, uint8_t hb1, uint8_t hb2, uint8_t hb3,
                             uint32_t out_hdr[2])
{
    if (!out_hdr) return;
    out_hdr[0] = ((uint32_t)hb0) |
                 ((uint32_t)a740_dp_sdp_parity(hb0) << 8) |
                 ((uint32_t)hb1 << 16) |
                 ((uint32_t)a740_dp_sdp_parity(hb1) << 24);
    out_hdr[1] = ((uint32_t)hb2) |
                 ((uint32_t)a740_dp_sdp_parity(hb2) << 8) |
                 ((uint32_t)hb3 << 16) |
                 ((uint32_t)a740_dp_sdp_parity(hb3) << 24);
}

int a740_dp_build_audio_infoframe(uint32_t channels, uint32_t sample_rate_hz,
                                  uint32_t bits, uint32_t out_sdp[4])
{
    if (!out_sdp || channels < 2U || channels > 8U) return -1;

    uint8_t sf = 0U;
    switch (sample_rate_hz) {
    case  32000U: sf = 1U; break;
    case  44100U: sf = 2U; break;
    case  48000U: sf = 3U; break;
    case  88200U: sf = 4U; break;
    case  96000U: sf = 5U; break;
    case 176400U: sf = 6U; break;
    case 192000U: sf = 7U; break;
    default:      return -2;
    }

    uint8_t ss = 0U;
    switch (bits) {
    case 16U: ss = 1U; break;
    case 20U: ss = 2U; break;
    case 24U: ss = 3U; break;
    default:  return -3;
    }

    uint8_t ca = 0x00U;
    switch (channels) {
    case 2U: ca = 0x00U; break;
    case 3U: ca = 0x02U; break;
    case 4U: ca = 0x08U; break;
    case 5U: ca = 0x0AU; break;
    case 6U: ca = 0x0BU; break;
    case 7U: ca = 0x12U; break;
    case 8U: ca = 0x13U; break;
    default: return -1;
    }

    a740_dp_pack_sdp_header(0x00U, DP_SDP_TYPE_AUDIO_INFOFRAME, 0x1BU, (uint8_t)(0x11U << 2),
                            &out_sdp[0]);

    uint8_t db0 = (uint8_t)((A740_DP_AUD_FMT_LPCM << 4) | ((channels - 1U) & 0x07U));
    uint8_t db1 = (uint8_t)((sf << 2) | ss);
    uint8_t db2 = 0x00U;
    uint8_t db3 = ca;
    uint8_t db4 = 0x00U;

    out_sdp[2] = (uint32_t)db0 |
                 ((uint32_t)db1 << 8) |
                 ((uint32_t)db2 << 16) |
                 ((uint32_t)db3 << 24);
    out_sdp[3] = (uint32_t)db4;
    return 0;
}

uint32_t a740_dp_audio_safe_to_exit_level(uint8_t lanes)
{
    switch (lanes) {
    case 1U: return 14U;
    case 2U: return 8U;
    case 4U: return 5U;
    default: return 14U;
    }
}

/* Pull in freestanding 1:1 Linux-mainline hardware core (compiles in both KMD & host tests) */
#include "dp_hw_core.c"

/* ============================================================================
 * Windows ARM64 Kernel-Mode DisplayPort Driver + Alt-Mode IPC Receiver
 * v1.2.3.0 SM8650 (OPD2404) DP AltMode: DP 0x0AF54000, QMP v6, DISPCC widebus,
 * DPU10 CTL1+DMA4/5+LM4/5+PP4/5+MERGE_3D_2+INTF0 isolated from Target 0.
 * ========================================================================== */
#ifdef _KERNEL_MODE

static A740_DP_STATE    g_DpState;
static KMUTEX           g_DpLock;
static BOOLEAN          g_DpLockInit = FALSE;
static KSPIN_LOCK       g_DpIpcLock;
static BOOLEAN          g_DpIpcInit = FALSE;
static volatile ULONG   g_DpPendingPacked = 0u;
static volatile BOOLEAN g_DpHasPending = FALSE;
static KEVENT           g_DpWorkEvent;
static KEVENT           g_DpStopEvent;
static KEVENT           g_DpWorkerExit;
static PVOID            g_DpWorkerObj = NULL;
static BOOLEAN          g_DpWorkerStarted = FALSE;
static PCALLBACK_OBJECT g_DpAltModeCbObj = NULL;
static PVOID            g_DpAltModeReg = NULL;
static PCALLBACK_OBJECT g_DpAltModeReqCbObj = NULL;
static PCALLBACK_OBJECT g_DpWcdAuxCbObj = NULL;
static volatile LONG    g_DpAltEverReported = 0;
static volatile LONG    g_DpAltLastPacked = 0;
static ULONG            g_DpWcdAuxOri = 0u;

/* ----------------------------------------------------------------------------
 * SM8650 DP/QMP/DISPCC MMIO context (gated, never faults on off clocks)
 * -------------------------------------------------------------------------- */
typedef struct _DP8650_CTX {
    volatile UCHAR *DpVa;      /* 0x0AF54000, 0x4000 */
    volatile UCHAR *QmpVa;     /* 0x088E8000, 0x3000 */
    volatile UCHAR *DispCcVa;  /* 0x0AF00000, 0x20000 */
    volatile UCHAR *GccVa;     /* 0x00100000, 0x60000 */
    BOOLEAN Mapped;
    BOOLEAN AuxClkOn;
    BOOLEAN LinkClkOn;
    BOOLEAN PixelClkOn;
    BOOLEAN QmpGateOk;
    BOOLEAN QmpPowered;
    BOOLEAN AuxInited;
    A740_DP_ORIENTATION Orient;
    UINT8   Lanes;
    BOOLEAN Reverse;
    A740_DP_HW_IO io;
} DP8650_CTX;

static DP8650_CTX g_Dp8650;
static BOOLEAN g_Dp8650Mapped = FALSE;

static uint32_t Dp8650RawRd(volatile UCHAR *base, uint32_t off)
{
    return *(volatile uint32_t *)(base + off);
}

static void Dp8650RawWr(volatile UCHAR *base, uint32_t off, uint32_t val)
{
    *(volatile uint32_t *)(base + off) = val;
    KeMemoryBarrier();
}

/* Need DISP_CC read gated by always-on GCC_DISP_AHB_CBCR (0x00127004) to avoid SError/0x124 when collapsed */
static BOOLEAN Dp8650GccDispAhbLive(DP8650_CTX *k)
{
    uint32_t v;
    if (k == NULL || k->GccVa == NULL) return FALSE;
    v = Dp8650RawRd(k->GccVa, 0x27004u);
    if (v == 0u || v == 0xFFFFFFFFu) return FALSE;
    return ((v & 1u) != 0u && !((v & 0x80000001u) == 0x80000001u && (v & 2u) == 0u)) ? TRUE : FALSE;
}

static uint32_t Dp8650DpRemap(uint32_t off)
{
    /* Legacy dp_hw_core.c passes SM8550 offsets (LINK=0x400, P0=0x1000, P1=0x1400);
     * remap them onto SM8650 windows (LINK=0x1000, P0=0x2000, P1=0x3000). */
    if (off < 0x0400u) return off;                       /* AHB 0x000 / AUX 0x200 */
    if (off < 0x1000u) return 0x1000u + (off - 0x0400u); /* LINK */
    if (off < 0x1400u) return 0x2000u + (off - 0x1000u); /* P0 */
    if (off < 0x1800u) return 0x3000u + (off - 0x1400u); /* P1 */
    return 0xFFFFFFFFu;
}

static uint32_t Dp8650HwRd(void *ctx, A740_DP_MMIO_REGION region, uint32_t off)
{
    DP8650_CTX *k = (DP8650_CTX *)ctx;
    if (k == NULL || !k->Mapped) return 0u;
    if (region == A740_DP_MMIO_DISPCC) {
        if (k->DispCcVa == NULL || off >= SM8650_SZ_DISPCC || !Dp8650GccDispAhbLive(k)) return 0u;
        return Dp8650RawRd(k->DispCcVa, off);
    }
    if (region == A740_DP_MMIO_QMP) {
        if (k->QmpVa == NULL || !k->QmpGateOk || off >= SM8650_SZ_QMP_COMBO) return 0u;
        return Dp8650RawRd(k->QmpVa, off);
    }
    if (region == A740_DP_MMIO_DP) {
        uint32_t ro;
        if (k->DpVa == NULL || !k->AuxClkOn) return 0u;
        if (k->DispCcVa == NULL || !Dp8650GccDispAhbLive(k) ||
            (Dp8650RawRd(k->DispCcVa, DISP_CC_MDSS_DPTX0_AUX_CBCR) & 0x80000001u) != 1u) {
            return 0u;
        }
        ro = Dp8650DpRemap(off);
        if (ro == 0xFFFFFFFFu || ro >= SM8650_SZ_DP_ALL) return 0u;
        return Dp8650RawRd(k->DpVa, ro);
    }
    return 0u;
}

static void Dp8650HwWr(void *ctx, A740_DP_MMIO_REGION region, uint32_t off, uint32_t val)
{
    DP8650_CTX *k = (DP8650_CTX *)ctx;
    if (k == NULL || !k->Mapped) return;
    if (region == A740_DP_MMIO_DISPCC) {
        uint32_t gd;
        if (k->DispCcVa == NULL || off >= SM8650_SZ_DISPCC || !Dp8650GccDispAhbLive(k)) return;
        gd = Dp8650RawRd(k->DispCcVa, DISP_CC_MDSS_CORE_GDSCR);
        if ((gd & 0x80000007u) != 0x80000000u) return;
        Dp8650RawWr(k->DispCcVa, off, val);
        return;
    }
    if (region == A740_DP_MMIO_QMP) {
        if (k->QmpVa == NULL || !k->QmpGateOk || off >= SM8650_SZ_QMP_COMBO) return;
        if (k->GccVa != NULL &&
            (Dp8650RawRd(k->GccVa, 0x39060u) & 0x80000000u) != 0u) return;
        Dp8650RawWr(k->QmpVa, off, val);
        return;
    }
    if (region == A740_DP_MMIO_DP) {
        uint32_t ro;
        if (k->DpVa == NULL || !k->AuxClkOn) return;
        if (k->DispCcVa == NULL || !Dp8650GccDispAhbLive(k) ||
            (Dp8650RawRd(k->DispCcVa, DISP_CC_MDSS_DPTX0_AUX_CBCR) & 0x80000001u) != 1u) return;
        ro = Dp8650DpRemap(off);
        if (ro == 0xFFFFFFFFu || ro >= SM8650_SZ_DP_ALL) return;
        Dp8650RawWr(k->DpVa, ro, val);
    }
}

static void Dp8650Udelay(void *ctx, uint32_t us)
{
    (void)ctx;
    KeStallExecutionProcessor(us);
}

static BOOLEAN Dp8650IoOpen(VOID)
{
    PHYSICAL_ADDRESS pa;
    if (g_Dp8650Mapped) return TRUE;
    RtlZeroMemory(&g_Dp8650, sizeof(g_Dp8650));
    pa.QuadPart = (LONGLONG)SM8650_PA_DISPCC;
    g_Dp8650.DispCcVa = (volatile UCHAR *)MmMapIoSpaceEx(pa, SM8650_SZ_DISPCC, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_PA_QMP_COMBO;
    g_Dp8650.QmpVa = (volatile UCHAR *)MmMapIoSpaceEx(pa, SM8650_SZ_QMP_COMBO, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_PA_DP_AHB;
    g_Dp8650.DpVa = (volatile UCHAR *)MmMapIoSpaceEx(pa, SM8650_SZ_DP_ALL, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)SM8650_PA_GCC;
    g_Dp8650.GccVa = (volatile UCHAR *)MmMapIoSpaceEx(pa, SM8650_SZ_GCC, PAGE_READWRITE | PAGE_NOCACHE);
    if (g_Dp8650.DispCcVa == NULL || g_Dp8650.QmpVa == NULL || g_Dp8650.DpVa == NULL) {
        LogPrint("dp: SM8650 MMIO map FAILED (dispcc=%p qmp=%p dp=%p)\n",
                 (PVOID)g_Dp8650.DispCcVa, (PVOID)g_Dp8650.QmpVa, (PVOID)g_Dp8650.DpVa);
        if (g_Dp8650.DispCcVa) MmUnmapIoSpace((PVOID)g_Dp8650.DispCcVa, SM8650_SZ_DISPCC);
        if (g_Dp8650.QmpVa) MmUnmapIoSpace((PVOID)g_Dp8650.QmpVa, SM8650_SZ_QMP_COMBO);
        if (g_Dp8650.DpVa) MmUnmapIoSpace((PVOID)g_Dp8650.DpVa, SM8650_SZ_DP_ALL);
        if (g_Dp8650.GccVa) MmUnmapIoSpace((PVOID)g_Dp8650.GccVa, SM8650_SZ_GCC);
        RtlZeroMemory(&g_Dp8650, sizeof(g_Dp8650));
        return FALSE;
    }
    g_Dp8650.io.ctx = &g_Dp8650;
    g_Dp8650.io.rd32 = Dp8650HwRd;
    g_Dp8650.io.wr32 = Dp8650HwWr;
    g_Dp8650.io.i2c_read = NULL;
    g_Dp8650.io.i2c_write = NULL;
    g_Dp8650.io.udelay = Dp8650Udelay;
    g_Dp8650.Mapped = TRUE;
    g_Dp8650Mapped = TRUE;
    LogPrint("dp: SM8650 DP 0x0AF54000 mapped (QMP=%p DISPCC=%p DP=%p GCC=%p)\n",
             (PVOID)g_Dp8650.QmpVa, (PVOID)g_Dp8650.DispCcVa, (PVOID)g_Dp8650.DpVa,
             (PVOID)g_Dp8650.GccVa);
    return TRUE;
}

static void Dp8650IoClose(VOID)
{
    if (!g_Dp8650Mapped) return;
    if (g_Dp8650.DispCcVa) MmUnmapIoSpace((PVOID)g_Dp8650.DispCcVa, SM8650_SZ_DISPCC);
    if (g_Dp8650.QmpVa) MmUnmapIoSpace((PVOID)g_Dp8650.QmpVa, SM8650_SZ_QMP_COMBO);
    if (g_Dp8650.DpVa) MmUnmapIoSpace((PVOID)g_Dp8650.DpVa, SM8650_SZ_DP_ALL);
    if (g_Dp8650.GccVa) MmUnmapIoSpace((PVOID)g_Dp8650.GccVa, SM8650_SZ_GCC);
    RtlZeroMemory(&g_Dp8650, sizeof(g_Dp8650));
    g_Dp8650Mapped = FALSE;
}

static BOOLEAN Dp8650EnsureQmpGccClocks(VOID)
{
    ULONG gdscr, aux, comAux;
    if (!Dp8650IoOpen() || g_Dp8650.GccVa == NULL) return FALSE;
    if (g_Dp8650.QmpGateOk) return TRUE;

    gdscr  = Dp8650RawRd(g_Dp8650.GccVa, 0x50018u); /* GCC USB3 PHY GDSCR */
    aux    = Dp8650RawRd(g_Dp8650.GccVa, 0x39060u); /* 0x139060 USB3_PHY_COM_AUX_CBCR */
    comAux = Dp8650RawRd(g_Dp8650.GccVa, 0x39064u);

    if ((gdscr & 0x80000000u) == 0u) {
        Dp8650RawWr(g_Dp8650.GccVa, 0x50018u, gdscr & ~1u);
        for (ULONG t = 0; t < 500u; t++) {
            gdscr = Dp8650RawRd(g_Dp8650.GccVa, 0x50018u);
            if ((gdscr & 0x80000000u) != 0u) break;
            KeStallExecutionProcessor(10u);
        }
    }
    if ((aux & 0x80000000u) != 0u) {
        Dp8650RawWr(g_Dp8650.GccVa, 0x39060u, aux | 1u);
        for (ULONG t = 0; t < 200u; t++) {
            aux = Dp8650RawRd(g_Dp8650.GccVa, 0x39060u);
            if ((aux & 0x80000000u) == 0u) break;
            KeStallExecutionProcessor(10u);
        }
    }
    if ((comAux & 0x80000000u) != 0u) {
        Dp8650RawWr(g_Dp8650.GccVa, 0x39064u, comAux | 1u);
        for (ULONG t = 0; t < 200u; t++) {
            comAux = Dp8650RawRd(g_Dp8650.GccVa, 0x39064u);
            if ((comAux & 0x80000000u) == 0u) break;
            KeStallExecutionProcessor(10u);
        }
    }
    if ((gdscr & 0x80000000u) == 0u || (aux & 0x80000000u) != 0u || (comAux & 0x80000000u) != 0u) {
        LogPrint("dp: SM8650 GCC USB3 gates not live (gdscr=0x%08x aux=0x%08x comAux=0x%08x) -> QMP untouched\n",
                 gdscr, aux, comAux);
        return FALSE;
    }
    g_Dp8650.QmpGateOk = TRUE;
    return TRUE;
}

static uint32_t Dp8650RateKhz(uint8_t rate)
{
    switch (rate) {
    case DP_LINK_RATE_RBR:  return 162000u;
    case DP_LINK_RATE_HBR:  return 270000u;
    case DP_LINK_RATE_HBR2: return 540000u;
    case DP_LINK_RATE_HBR3: return 810000u;
    default: return 0u;
    }
}

/* ----------------------------------------------------------------------------
 * QMP Combo DP PHY v6 (SM8650) - exact §2.4 sequence
 * -------------------------------------------------------------------------- */
static void Dp8650QmpWrTbl(const A740_DP_HW_IO *io, uint32_t base,
                           const QMP_REG_VAL *tbl, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        hw_wr32(io, A740_DP_MMIO_QMP, base + tbl[i].off, tbl[i].val);
    }
}

static int Dp8650QmpComInit(const A740_DP_HW_IO *io, A740_DP_ORIENTATION orient, uint8_t lanes)
{
    BOOLEAN rev = (orient == A740_DP_ORIENT_REVERSE) ? TRUE : FALSE;
    BOOLEAN four = (lanes >= 4u) ? TRUE : FALSE;
    uint32_t v;
    if (!io || !g_Dp8650.QmpGateOk) return -1;
    if ((Dp8650RawRd(g_Dp8650.GccVa, 0x39060u) & 0x80000000u) != 0u) return -2;
    v = hw_rd32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_POWER_DOWN_CTRL);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_POWER_DOWN_CTRL, v | 1u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_TYPEC_CTRL, 2u | (rev ? 1u : 0u));
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_PHY_MODE_CTRL, four ? 2u : 3u);
    v = hw_rd32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_RESET_OVRD_CTRL);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_RESET_OVRD_CTRL,
            v & ~(four ? 0x3u : 0xFu));
    v = hw_rd32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_SWI_CTRL);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_SWI_CTRL, v & ~3u);
    v = hw_rd32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_SW_RESET);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_COM_BASE + QPHY_V3_DP_COM_SW_RESET, v & ~1u);
    return 0;
}

static int Dp8650QmpAuxInit(const A740_DP_HW_IO *io, A740_DP_ORIENTATION orient, uint8_t lanes)
{
    static const uint8_t kAuxCfg[10] = { 0x00, 0x13, 0xA4, 0x00, 0x0A, 0x26, 0x0A, 0x03, 0xB7, 0x03 };
    uint32_t v;
    int rc;
    if (!io) return -1;
    rc = Dp8650QmpComInit(io, orient, lanes);
    if (rc != 0) return rc;
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_AHB_OFFSET + DP_REG_PHY_CTRL, 0x5u);
    hw_udelay(io, 1000u);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_AHB_OFFSET + DP_REG_PHY_CTRL, 0x0u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_PD_CTL, 0x67u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_SERDES_BASE + QSERDES_V6_COM_PLL_BIAS_EN_CLK_BUF, 0x17u);
    for (uint32_t i = 0; i < 10u; i++) {
        hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + 0x20u + i * 4u, kAuxCfg[i]);
    }
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V4_DP_PHY_AUX_INT_MASK, 0x1Fu);
    v = hw_rd32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V6_DP_PHY_STATUS);
    LogPrint("dp: SM8650 QMP aux init done orient=%u lanes=%u status=0x%08x\n",
             (ULONG)orient, (ULONG)lanes, v);
    return 0;
}

static int Dp8650QmpPllEnable(const A740_DP_HW_IO *io, A740_DP_ORIENTATION orient,
                              uint8_t lanes, uint8_t rate_code)
{
    static const QMP_REG_VAL kSerdes[] = {
        {0x17C,0x15},{0x110,0x3B},{0x0E4,0x02},{0x0E0,0x0C},{0x0E8,0x06},{0x164,0x30},
        {0x0F4,0x0F},{0x078,0x36},{0x074,0x16},{0x070,0x06},{0x090,0x00},{0x174,0x12},
        {0x0A0,0x3F},{0x0A4,0x00},{0x140,0x00},{0x0BC,0x0A},{0x07C,0x14},{0x13C,0x00},
        {0x0DC,0x17},{0x170,0x0F}
    };
    static const QMP_REG_VAL kRbr[] = {
        {0x03C,0x05},{0x088,0x34},{0x094,0xC0},{0x098,0x0B},{0x080,0x37},{0x084,0x04},
        {0x120,0x04},{0x058,0x71},{0x05C,0x0C}
    };
    static const QMP_REG_VAL kHbr[] = {
        {0x03C,0x03},{0x088,0x34},{0x094,0xC0},{0x098,0x0B},{0x080,0x07},{0x084,0x07},
        {0x120,0x08},{0x058,0x71},{0x05C,0x0C}
    };
    static const QMP_REG_VAL kHbr2[] = {
        {0x03C,0x01},{0x088,0x46},{0x094,0x00},{0x098,0x05},{0x080,0x0F},{0x084,0x0E},
        {0x120,0x08},{0x058,0x97},{0x05C,0x10}
    };
    static const QMP_REG_VAL kHbr3[] = {
        {0x03C,0x00},{0x088,0x34},{0x094,0xC0},{0x098,0x0B},{0x080,0x17},{0x084,0x15},
        {0x120,0x08},{0x058,0x71},{0x05C,0x0C}
    };
    static const QMP_REG_VAL kTx[] = {
        {0x0C8,0x40},{0x020,0x30},{0x02C,0x3B},{0x008,0x0F},{0x01C,0x03},{0x0C0,0x0F},
        {0x060,0x00},{0x0C4,0x00},{0x03C,0x0C},{0x040,0x0C},{0x024,0x04}
    };
    const QMP_REG_VAL *rtbl;
    uint32_t vco_div;
    BOOLEAN rev = (orient == A740_DP_ORIENT_REVERSE) ? TRUE : FALSE;
    uint32_t pdCtl;

    if (!io || !g_Dp8650.QmpGateOk) return -1;
    if (lanes == 0u || lanes > 4u) return -2;
    switch (rate_code) {
    case DP_LINK_RATE_RBR:  rtbl = kRbr;  vco_div = 1u; break;
    case DP_LINK_RATE_HBR:  rtbl = kHbr;  vco_div = 1u; break;
    case DP_LINK_RATE_HBR2: rtbl = kHbr2; vco_div = 2u; break;
    case DP_LINK_RATE_HBR3: rtbl = kHbr3; vco_div = 0u; break;
    default: return -3;
    }

    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V6_DP_PHY_SPARE0,
            (rev ? 0x20u : 0x10u) | (lanes & 0x0Fu));
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG_1, 0x0Fu);
    pdCtl = 0x01u | 0x04u | 0x20u | 0x40u;
    if (lanes == 4u || rev)  pdCtl |= 0x08u;
    if (lanes == 4u || !rev) pdCtl |= 0x10u;
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_PD_CTL, pdCtl);

    Dp8650QmpWrTbl(io, QMP_V3_DP_SERDES_BASE, kSerdes, sizeof(kSerdes)/sizeof(kSerdes[0]));
    Dp8650QmpWrTbl(io, QMP_V3_DP_SERDES_BASE, rtbl, sizeof(kRbr)/sizeof(kRbr[0]));

    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V6_DP_PHY_VCO_DIV, vco_div);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_MODE, rev ? 0x4Cu : 0x5Cu);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_AUX_CFG1, 0x13u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_AUX_CFG2, 0xA4u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V4_DP_PHY_TX0_TX1_LANE_CTL, 0x05u);
    Dp8650QmpWrTbl(io, QMP_V3_DP_TXA_BASE, kTx, sizeof(kTx)/sizeof(kTx[0]));
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V4_DP_PHY_TX2_TX3_LANE_CTL, 0x05u);
    Dp8650QmpWrTbl(io, QMP_V3_DP_TXB_BASE, kTx, sizeof(kTx)/sizeof(kTx[0]));
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V6_DP_PHY_VCO_DIV, vco_div);

    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG, 0x01u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG, 0x05u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG, 0x01u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG, 0x09u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_SERDES_BASE + QSERDES_V6_COM_RESETSM_CNTRL, 0x20u);

    if (hw_poll_mask(io, A740_DP_MMIO_QMP, QMP_V3_DP_SERDES_BASE + QSERDES_V6_COM_C_READY_STATUS,
                     1u, 1u, 200u, 20000u) != 0 ||
        hw_poll_mask(io, A740_DP_MMIO_QMP, QMP_V3_DP_SERDES_BASE + QSERDES_V6_COM_CMN_STATUS,
                     3u, 3u, 200u, 20000u) != 0) {
        LogPrint("dp: QMP PLL c_ready/cmn timeout rate=0x%02x lanes=%u\n", (ULONG)rate_code, (ULONG)lanes);
        return -4;
    }
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG, 0x19u);
    if (hw_poll_mask(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V6_DP_PHY_STATUS,
                     3u, 3u, 200u, 20000u) != 0) {
        LogPrint("dp: QMP PLL phy_status timeout rate=0x%02x lanes=%u st=0x%08x\n",
                 (ULONG)rate_code, (ULONG)lanes,
                 hw_rd32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V6_DP_PHY_STATUS));
        return -5;
    }
    g_Dp8650.QmpPowered = TRUE;
    return 0;
}

static int Dp8650QmpSetSwingPre(const A740_DP_HW_IO *io, uint8_t rate_code, uint8_t v, uint8_t p)
{
    static const uint8_t kSwingHbrRbr[4][4] = {{0x07,0x0F,0x16,0x1F},{0x11,0x1E,0x1F,0xFF},{0x18,0x1F,0xFF,0xFF},{0x1F,0xFF,0xFF,0xFF}};
    static const uint8_t kPreHbrRbr[4][4]   = {{0x00,0x0D,0x14,0x1A},{0x00,0x0E,0x15,0xFF},{0x01,0x0E,0xFF,0xFF},{0x02,0xFF,0xFF,0xFF}};
    static const uint8_t kSwingHbr23[4][4]  = {{0x02,0x12,0x16,0x1A},{0x09,0x19,0x1F,0xFF},{0x10,0x1F,0xFF,0xFF},{0x1F,0xFF,0xFF,0xFF}};
    static const uint8_t kPreHbr23[4][4]    = {{0x00,0x0C,0x15,0x1B},{0x02,0x0E,0x16,0xFF},{0x02,0x11,0xFF,0xFF},{0x04,0xFF,0xFF,0xFF}};
    uint32_t khz = Dp8650RateKhz(rate_code);
    BOOLEAN high = (khz > 270000u) ? TRUE : FALSE;
    const uint8_t (*sw)[4] = high ? kSwingHbr23 : kSwingHbrRbr;
    const uint8_t (*pr)[4] = high ? kPreHbr23 : kPreHbrRbr;
    uint8_t sv, pv;
    if (v > 3u) v = 3u;
    if (p > 3u) p = 3u;
    sv = sw[v][p]; pv = pr[v][p];
    if (sv == 0xFFu || pv == 0xFFu) return -1;
    sv = (uint8_t)(sv | 0x20u); pv = (uint8_t)(pv | 0x20u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXA_BASE + QSERDES_V6_TX_TX_DRV_LVL, sv);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXB_BASE + QSERDES_V6_TX_TX_DRV_LVL, sv);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXA_BASE + QSERDES_V6_TX_TX_EMP_POST1_LVL, pv);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXB_BASE + QSERDES_V6_TX_TX_EMP_POST1_LVL, pv);
    return 0;
}

static int Dp8650QmpConfigureLanes(const A740_DP_HW_IO *io, A740_DP_ORIENTATION orient,
                                   uint8_t lanes, uint8_t rate_code)
{
    BOOLEAN rev = (orient == A740_DP_ORIENT_REVERSE) ? TRUE : FALSE;
    uint32_t bias0, bias1, drvr0, drvr1;
    if (!io) return -1;
    if (lanes == 1u) {
        bias0 = rev ? 0x3Eu : 0x15u; bias1 = rev ? 0x15u : 0x3Eu;
        drvr0 = rev ? 0x13u : 0x10u; drvr1 = rev ? 0x10u : 0x13u;
    } else if (lanes == 2u) {
        bias0 = rev ? 0x3Fu : 0x15u; bias1 = rev ? 0x15u : 0x3Fu;
        drvr0 = 0x10u; drvr1 = 0x10u;
    } else {
        bias0 = 0x3Fu; bias1 = 0x3Fu; drvr0 = 0x10u; drvr1 = 0x10u;
    }
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXA_BASE + QSERDES_V6_TX_HIGHZ_DRVR_EN, drvr0);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXA_BASE + QSERDES_V6_TX_TRANSCEIVER_BIAS_EN, bias0);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXB_BASE + QSERDES_V6_TX_HIGHZ_DRVR_EN, drvr1);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXB_BASE + QSERDES_V6_TX_TRANSCEIVER_BIAS_EN, bias1);

    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG, 0x18u);
    hw_udelay(io, 2000u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG, 0x19u);
    if (hw_poll_mask(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_V6_DP_PHY_STATUS,
                     2u, 2u, 200u, 20000u) != 0) return -2;

    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXA_BASE + QSERDES_V6_TX_TX_POL_INV, 0x0Au);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXB_BASE + QSERDES_V6_TX_TX_POL_INV, 0x0Au);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXA_BASE + QSERDES_V6_TX_TX_DRV_LVL, 0x2Au);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXB_BASE + QSERDES_V6_TX_TX_DRV_LVL, 0x2Au);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXA_BASE + QSERDES_V6_TX_TX_EMP_POST1_LVL, 0x20u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_TXB_BASE + QSERDES_V6_TX_TX_EMP_POST1_LVL, 0x20u);
    (void)Dp8650QmpSetSwingPre(io, rate_code, 0u, 0u);
    return 0;
}

static void Dp8650QmpPowerOff(const A740_DP_HW_IO *io, BOOLEAN keep_aux)
{
    if (!io || !g_Dp8650.QmpGateOk) return;
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_CFG, 0x00u);
    hw_udelay(io, 100u);
    hw_wr32(io, A740_DP_MMIO_QMP, QMP_V3_DP_PHY_BASE + QSERDES_DP_PHY_PD_CTL, keep_aux ? 0x67u : 0x02u);
    if (!keep_aux) g_Dp8650.QmpPowered = FALSE;
}

/* ----------------------------------------------------------------------------
 * SM8650 DISPCC pixel0 clock (widebus half pixel clock, rational M/N)
 * -------------------------------------------------------------------------- */
static int Dp8650DispccEnablePixel0(const A740_DP_HW_IO *io, uint8_t rate_code, uint32_t pixel_clk_khz)
{
    uint32_t pclk_half = pixel_clk_khz / 2u;
    uint32_t vco_div_khz = (rate_code == DP_LINK_RATE_RBR) ? 810000u : 1350000u;
    uint32_t m = 0u, n = 0u;
    if (!io || pclk_half == 0u || pixel_clk_khz < 2u) return -1;
    if (!a740_dispcc_mdss_ready(io)) return -2;
    a740_dp_rational_best_approx((uint64_t)pclk_half, (uint64_t)vco_div_khz, 0xFFFFu, 0xFFFFu, &m, &n);
    if (n == 0u) return -3;
    if (m > n) m = n;

    dispcc_cbcr_disable_wait(io, DISP_CC_MDSS_DPTX0_PIXEL0_CBCR);
    if (m == n) {
        hw_wr32(io, A740_DP_MMIO_DISPCC, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR + 0x08u, 0u);
        hw_wr32(io, A740_DP_MMIO_DISPCC, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR + 0x0Cu, 0u);
        hw_wr32(io, A740_DP_MMIO_DISPCC, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR + 0x10u, 0u);
        hw_wr32(io, A740_DP_MMIO_DISPCC, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR + 0x04u, (2u << 8));
    } else {
        hw_wr32(io, A740_DP_MMIO_DISPCC, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR + 0x08u, m & 0xFFFFu);
        hw_wr32(io, A740_DP_MMIO_DISPCC, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR + 0x0Cu, (~(n - m)) & 0xFFFFu);
        hw_wr32(io, A740_DP_MMIO_DISPCC, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR + 0x10u, (~n) & 0xFFFFu);
        hw_wr32(io, A740_DP_MMIO_DISPCC, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR + 0x04u, (2u << 8) | (2u << 12));
    }
    if (dispcc_rcg_update(io, DISP_CC_MDSS_DPTX0_PIXEL0_RCGR) != 0) return -4;
    if (dispcc_cbcr_enable(io, DISP_CC_MDSS_DPTX0_PIXEL0_CBCR) != 0) return -5;
    g_Dp8650.PixelClkOn = TRUE;
    g_DpState.clocks_active = 1u;
    LogPrint("dp: SM8650 PIXEL0 half=%ukHz M=%u N=%u vco=%ukHz\n", pclk_half, m, n, vco_div_khz);
    return 0;
}

/* ----------------------------------------------------------------------------
 * SM8650 DP controller link bring-up, training, stream prepare/commit/teardown
 * -------------------------------------------------------------------------- */
static void Dp8650MainlinkEnable(const A740_DP_HW_IO *io)
{
    uint32_t ctrl = dp_link_rd(io, DP_LINK_MAINLINK_CTRL);
    ctrl &= ~(DP_MAINLINK_CTRL_ENABLE | DP_MAINLINK_CTRL_RESET | DP_STATE_CTRL_PUSH_IDLE | (3u << 23));
    ctrl |= DP_MAINLINK_FB_BOUNDARY_SEL;
    dp_link_wr(io, DP_LINK_MAINLINK_CTRL, ctrl);
    dp_link_wr(io, DP_LINK_MAINLINK_CTRL, ctrl | DP_MAINLINK_CTRL_RESET);
    dp_link_wr(io, DP_LINK_MAINLINK_CTRL, ctrl);
    dp_link_wr(io, DP_LINK_MAINLINK_CTRL, ctrl | DP_MAINLINK_CTRL_ENABLE);
}

static void Dp8650MainlinkDisable(const A740_DP_HW_IO *io)
{
    dp_link_wr(io, DP_LINK_STATE_CTRL, DP_STATE_CTRL_PUSH_IDLE);
    hw_udelay(io, 2000u);
    dp_link_wr(io, DP_LINK_MAINLINK_CTRL, dp_link_rd(io, DP_LINK_MAINLINK_CTRL) & ~DP_MAINLINK_CTRL_ENABLE);
    dp_link_wr(io, DP_LINK_STATE_CTRL, 0u);
    dp_link_wr(io, SM8650_DP_LINK_MISR_CTRL, 0u);
    dp_link_wr(io, SM8650_DP_LINK_SRC_CRC_CTRL, 0u);
}

static int Dp8650SetPattern(const A740_DP_HW_IO *io, uint32_t pat)
{
    uint32_t state_bit = (pat >= 1u && pat <= 4u) ? (1u << (pat - 1u)) : 0u;
    uint32_t ready_bit = (pat >= 1u && pat <= 4u) ? (1u << (pat + 2u)) : 0u;
    dp_link_wr(io, DP_LINK_STATE_CTRL, 0u);
    if (state_bit == 0u) return 0;
    dp_link_wr(io, DP_LINK_STATE_CTRL, state_bit);
    return hw_poll_mask(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + DP_LINK_MAINLINK_READY,
                        ready_bit, ready_bit, 100u, 10000u);
}

static int Dp8650ConfigLink(const A740_DP_HW_IO *io, uint8_t lanes)
{
    uint32_t cfg;
    if (!io || lanes == 0u || lanes > 4u) return -1;
    dp_link_wr(io, DP_LINK_LANE_MAPPING, 0xE4u);
    /* PadDp live-verified SM8650: LSCLK_DIV=2(/4) | (lanes-1)<<4 | EDID_FEC? bit7 |
     * SCRAMBLE_EN bit6 | ENHANCED_FRAME bit2 | ASSR bit1 | LSCLK_EN bit0 */
    cfg = (2u << 13) | (((uint32_t)lanes - 1u) << 4) |
          ((g_DpState.dpcd_raw[2] & 0x80u) ? 0x80u : 0u) |
          (1u << 6) | (1u << 2) | (1u << 1) | 1u;
    dp_link_wr(io, DP_LINK_CONFIGURATION_CTRL, cfg);
    dp_link_wr(io, SM8650_DP_LINK_HBR2_SCRAM_RESET, 0x2000u);
    dp_link_wr(io, DP_LINK_MISC1_MISC0, 0x21u);
    return 0;
}

static int Dp8650WriteLaneSwing(const A740_DP_HW_IO *io, uint8_t rate, uint8_t lanes,
                                uint8_t v, uint8_t p)
{
    uint8_t buf[4];
    uint8_t val;
    (void)Dp8650QmpSetSwingPre(io, rate, v, p);
    val = (uint8_t)((v & 0x03u) | ((p & 0x03u) << 3));
    if (v >= 3u) val |= (1u << 2);
    if (p >= 3u) val |= (1u << 5);
    for (uint32_t i = 0; i < 4u; i++) buf[i] = val;
    if (a740_dp_dpcd_write(io, DPCD_TRAINING_LANE0_SET, buf, lanes) != 0) return -1;
    return 0;
}

static int Dp8650TrainAt(const A740_DP_HW_IO *io, A740_DP_STATE *st, uint8_t rate, uint8_t lanes)
{
    uint8_t linkCfg[2];
    uint8_t pat;
    uint8_t status[6];
    uint8_t v = 0u, p = 0u;
    uint32_t same = 0u;
    int rc, crOk = 0, eqOk = 0;
    uint32_t patbit;
    uint8_t dpcdPat;
    uint32_t rdIntervalUs;
    uint8_t dpcd_raw_test[16];

    if (!io || !st || lanes == 0u || lanes > 4u) return -1;
    st->link_trained = 0u;

    /* 1. Tear down any previous link (keep AUX alive) */
    if (g_Dp8650.LinkClkOn) Dp8650MainlinkDisable(io);
    a740_dispcc_disable_dp_clks(io, 0u);
    g_Dp8650.PixelClkOn = FALSE;
    g_Dp8650.LinkClkOn = FALSE;
    if (g_Dp8650.QmpPowered) Dp8650QmpPowerOff(io, TRUE);
    hw_udelay(io, 1000u);

    /* 2. DPCD link rate/lane config */
    linkCfg[0] = rate;
    linkCfg[1] = (uint8_t)(lanes | ((st->dpcd_raw[2] & 0x80u) ? 0x80u : 0x00u));
    if (a740_dp_dpcd_write(io, DPCD_LINK_BW_SET, linkCfg, 2u) != 0) return -2;
    hw_udelay(io, 1000u);
    {
        uint8_t ds = 0x00u, coding = 0x01u;
        (void)a740_dp_dpcd_write(io, DPCD_DOWNSPREAD_CTRL, &ds, 1u);
        (void)a740_dp_dpcd_write(io, 0x0108u, &coding, 1u);
    }

    /* 3. QMP PLL phase 1 */
    rc = Dp8650QmpPllEnable(io, st->orientation, lanes, rate);
    if (rc != 0) return -3;
    /* 4. DISPCC link clocks + QMP lanes phase 2 */
    rc = a740_dispcc_enable_link_clks(io);
    if (rc != 0) return -4;
    g_Dp8650.LinkClkOn = TRUE;
    rc = Dp8650QmpConfigureLanes(io, st->orientation, lanes, rate);
    if (rc != 0) return -5;

    /* 5. config link + levels + mainlink enable */
    if (Dp8650ConfigLink(io, lanes) != 0) return -6;
    {
        uint32_t safe = (lanes >= 4u) ? 5u : ((lanes == 2u) ? 8u : 14u);
        dp_link_wr(io, DP_LINK_MAINLINK_LEVELS, (dp_link_rd(io, DP_LINK_MAINLINK_LEVELS) & 0xFE0u) | safe);
    }
    Dp8650MainlinkEnable(io);

    /* 6. Clock recovery TPS1 */
    if (Dp8650SetPattern(io, 1u) != 0) return -7;
    pat = (uint8_t)(DP_TRAINING_PATTERN_1 | DP_LINK_SCRAMBLING_DISABLE);
    if (a740_dp_dpcd_write(io, DPCD_TRAINING_PATTERN_SET, &pat, 1u) != 0) return -8;
    (void)Dp8650WriteLaneSwing(io, rate, lanes, 0u, 0u);
    for (uint32_t t = 0; t < 12u; t++) {
        hw_udelay(io, 1000u);
        if (a740_dp_dpcd_read(io, DPCD_LANE0_1_STATUS, status, 6u) != 0) break;
        for (uint32_t k = 0; k < 6u; k++) st->last_lstat[k] = status[k];
        if (a740_dp_check_cr_done(status, lanes)) { crOk = 1; break; }
        {
            uint8_t nv = v, np = p;
            a740_dp_link_adjust_levels(status, lanes, &nv, &np);
            if (nv == v && np == p) { if (++same >= 5u) break; }
            else same = 0u;
            v = nv; p = np;
            (void)Dp8650WriteLaneSwing(io, rate, lanes, v, p);
        }
    }
    st->v_level = v; st->p_level = p;
    if (!crOk) {
        pat = 0;
        (void)a740_dp_dpcd_write(io, DPCD_TRAINING_PATTERN_SET, &pat, 1u);
        dp_link_wr(io, DP_LINK_STATE_CTRL, 0u);
        return -9;
    }

    /* 7. Channel equalization */
    if (st->dpcd_raw[3] & 0x80u) {
        patbit = 4u; dpcdPat = 0x07u;
    } else if (st->dpcd_raw[2] & 0x40u) {
        patbit = 3u; dpcdPat = 0x23u;
    } else {
        patbit = 2u; dpcdPat = 0x22u;
    }
    if (Dp8650SetPattern(io, patbit) != 0) return -10;
    (void)a740_dp_dpcd_write(io, DPCD_TRAINING_PATTERN_SET, &dpcdPat, 1u);
    (void)Dp8650WriteLaneSwing(io, rate, lanes, v, p);
    rdIntervalUs = (st->dpcd_raw[14] & 0x7Fu) ? (uint32_t)(st->dpcd_raw[14] & 0x7Fu) * 4000u : 4000u;
    if (rdIntervalUs > 16000u) rdIntervalUs = 16000u;
    for (uint32_t t = 0; t < 6u; t++) {
        hw_udelay(io, rdIntervalUs);
        if (a740_dp_dpcd_read(io, DPCD_LANE0_1_STATUS, status, 6u) != 0) break;
        for (uint32_t k = 0; k < 6u; k++) st->last_lstat[k] = status[k];
        if (!a740_dp_check_cr_done(status, lanes)) break;
        if (a740_dp_check_eq_done(status, lanes)) { eqOk = 1; break; }
        {
            uint8_t nv = v, np = p;
            a740_dp_link_adjust_levels(status, lanes, &nv, &np);
            if (nv != v || np != p) {
                v = nv; p = np;
                (void)Dp8650WriteLaneSwing(io, rate, lanes, v, p);
            }
        }
    }
    pat = 0;
    (void)a740_dp_dpcd_write(io, DPCD_TRAINING_PATTERN_SET, &pat, 1u);
    dp_link_wr(io, DP_LINK_STATE_CTRL, 0u);
    hw_udelay(io, 1000u);

    /* Suppress unused variable warnings */
    (void)dpcd_raw_test;
    st->v_level = v; st->p_level = p;
    if (!eqOk) {
        st->last_train_sub_rc = (int8_t)(-11);
        return -11;
    }
    st->active_link_rate = rate;
    st->active_lanes = lanes;
    st->link_trained = 1u;
    return 0;
}

static int Dp8650TrainLink(const A740_DP_HW_IO *io, A740_DP_STATE *st, uint8_t max_pin_lanes)
{
    uint8_t pwr = DP_SET_POWER_D0;
    uint8_t rate, lanes, max_lanes;
    int rc;

    if (!io || !st) return -1;
    st->last_train_stage = 0u;
    st->last_train_sub_rc = 0;
    st->link_trained = 0u;

    /* 1. DPCD capabilities */
    if (a740_dp_dpcd_read(io, DPCD_REV, st->dpcd_raw, 16u) != 0) return -2;
    if (a740_dp_parse_dpcd_caps(st->dpcd_raw, &st->caps) != 0) return -3;
    if ((st->dpcd_raw[DPCD_TRAINING_AUX_RD_INT] & DPCD_EXT_CAP_PRESENT_BIT) != 0u) {
        uint8_t ext[16]; A740_DP_LINK_CAPS ec;
        if (a740_dp_dpcd_read(io, DPCD_EXT_REV, ext, 16u) == 0 &&
            a740_dp_parse_dpcd_caps(ext, &ec) == 0 &&
            ec.dpcd_rev >= st->caps.dpcd_rev && ec.max_link_rate >= st->caps.max_link_rate &&
            ec.max_lane_count >= st->caps.max_lane_count) {
            for (uint32_t i = 0; i < 16u; i++) st->dpcd_raw[i] = ext[i];
            st->caps = ec;
        }
    }
    /* 2. Wake sink */
    if (st->caps.dpcd_rev >= 0x11u) {
        for (uint32_t r = 0; r < 3u; r++) {
            if (a740_dp_dpcd_write(io, DPCD_SET_POWER, &pwr, 1u) == 0) break;
            hw_udelay(io, 2000u);
        }
        hw_udelay(io, 2000u);
    }

    max_lanes = (st->caps.max_lane_count && st->caps.max_lane_count < max_pin_lanes)
                    ? st->caps.max_lane_count : max_pin_lanes;
    if (max_lanes > 4u) max_lanes = 4u;
    if (max_lanes == 3u) max_lanes = 2u;
    if (max_lanes == 0u) max_lanes = 2u;
    rate = st->caps.max_link_rate;
    if (rate > DP_LINK_RATE_HBR3) rate = DP_LINK_RATE_HBR3;
    if (rate < DP_LINK_RATE_RBR) rate = DP_LINK_RATE_RBR;
    lanes = max_lanes;

    LogPrint("dp: SM8650 training start dpcd=%02x/%02x/%02x lanes=%u rate=0x%02x\n",
             st->dpcd_raw[0], st->dpcd_raw[1], st->dpcd_raw[2], (ULONG)lanes, (ULONG)rate);

    for (uint32_t iter = 0; iter < 8u; iter++) {
        st->last_train_stage = 1u;
        rc = Dp8650TrainAt(io, st, rate, lanes);
        if (rc == 0) {
            LogPrint("dp: LINK TRAINED rate=0x%02x lanes=%u v=%u p=%u\n",
                     (ULONG)st->active_link_rate, (ULONG)st->active_lanes,
                     (ULONG)st->v_level, (ULONG)st->p_level);
            return 0;
        }
        LogPrint("dp: train failed rate=0x%02x lanes=%u rc=%d lstat=%02x %02x %02x %02x %02x %02x\n",
                 (ULONG)rate, (ULONG)lanes, rc,
                 st->last_lstat[0], st->last_lstat[1], st->last_lstat[2],
                 st->last_lstat[3], st->last_lstat[4], st->last_lstat[5]);
        /* clean retry state */
        if (g_Dp8650.LinkClkOn) Dp8650MainlinkDisable(io);
        a740_dispcc_disable_dp_clks(io, 0u);
        g_Dp8650.PixelClkOn = FALSE;
        g_Dp8650.LinkClkOn = FALSE;
        if (g_Dp8650.QmpPowered) Dp8650QmpPowerOff(io, TRUE);
        hw_udelay(io, 1000u);
        if (rate > DP_LINK_RATE_RBR) {
            if (rate == DP_LINK_RATE_HBR3) rate = DP_LINK_RATE_HBR2;
            else if (rate == DP_LINK_RATE_HBR2) rate = DP_LINK_RATE_HBR;
            else if (rate == DP_LINK_RATE_HBR) rate = DP_LINK_RATE_RBR;
        } else if (lanes > 1u) {
            lanes = (lanes > 2u) ? 2u : 1u;
            rate = st->caps.max_link_rate;
            if (rate > DP_LINK_RATE_HBR3) rate = DP_LINK_RATE_HBR3;
        } else {
            break;
        }
    }
    st->link_trained = 0u;
    return -10;
}

static void Dp8650AuxInitHw(const A740_DP_HW_IO *io)
{
    if (!io) return;
    dp_ahb_wr(io, DP_REG_INTR_STATUS, 0u);
    dp_ahb_wr(io, DP_REG_INTR_STATUS2, 0u);
    dp_aux_wr(io, DP_AUX_HPD_INT_MASK, 0u);
    dp_aux_wr(io, DP_AUX_HPD_REFTIMER, 0x00010013u);
    dp_aux_wr(io, DP_AUX_HPD_EVENT_TIME_0, 0x03E800FAu);
    dp_aux_wr(io, DP_AUX_HPD_EVENT_TIME_1, 0x01F407D0u);
    dp_aux_wr(io, DP_AUX_HPD_CTRL, 0x00000001u);
    dp_aux_wr(io, DP_AUX_TIMEOUT_COUNT, 0xFFFFu);
    dp_aux_wr(io, DP_AUX_LIMITS, 0xFFFFu);
    dp_aux_reset_hw(io);
    dp_aux_wr(io, DP_AUX_CTRL, dp_aux_rd(io, DP_AUX_CTRL) | DP_AUX_CTRL_ENABLE);
    g_Dp8650.AuxInited = TRUE;
}

static int Dp8650CtrlSwReset(const A740_DP_HW_IO *io)
{
    uint32_t sw;
    if (!io) return -1;
    sw = dp_ahb_rd(io, DP_REG_SW_RESET);
    dp_ahb_wr(io, DP_REG_SW_RESET, sw | DP_SW_RESET_BIT);
    hw_udelay(io, 1000u);
    dp_ahb_wr(io, DP_REG_SW_RESET, sw & ~DP_SW_RESET_BIT);
    return 0;
}

static int Dp8650PrepareStream(const A740_DP_HW_IO *io, A740_DP_STATE *st, const A740_DP_TIMING *t)
{
    uint32_t rate_khz, mvid, nvid = 0x8000u;
    uint32_t h_total, v_total, h_bp, v_bp, h_start, v_start, pol;
    uint32_t valid_upper = 32u, vb2 = 0u, delay_start, tu_size = 64u;
    uint64_t pclk_bytes, link_bytes, num, rem;
    uint32_t fl;
    uint32_t levels;
    uint8_t rate;

    if (!io || !st || !t || !st->link_trained) return -1;
    rate = st->active_link_rate;
    rate_khz = Dp8650RateKhz(rate);
    if (rate_khz == 0u || t->pixel_clk_khz == 0u || st->active_lanes == 0u) return -2;

    /* 1. If already streaming, push idle first */
    if (st->stream_active) {
        dp_link_wr(io, DP_LINK_STATE_CTRL, DP_STATE_CTRL_PUSH_IDLE);
        hw_udelay(io, 1000u);
        dp_link_wr(io, DP_LINK_STATE_CTRL, 0u);
    }
    /* 2. Ensure link clocks */
    if (a740_dispcc_enable_link_clks(io) != 0) return -3;
    g_Dp8650.LinkClkOn = TRUE;
    /* 3. Pixel0 clock = pixel_clk/2 (widebus) */
    if (Dp8650DispccEnablePixel0(io, rate, t->pixel_clk_khz) != 0) return -4;

    /* 4. Lane mapping + clean MAINLINK_CTRL (never FLUSH_MODE=3<<23) */
    dp_link_wr(io, DP_LINK_LANE_MAPPING, 0xE4u);
    {
        uint32_t ctrl = dp_link_rd(io, DP_LINK_MAINLINK_CTRL);
        ctrl &= ~(DP_MAINLINK_CTRL_RESET | DP_MAINLINK_CTRL_ENABLE | (3u << 23));
        ctrl |= DP_MAINLINK_FB_BOUNDARY_SEL | DP_MAINLINK_CTRL_ENABLE;
        dp_link_wr(io, DP_LINK_MAINLINK_CTRL, ctrl);
    }
    /* 5. CONFIGURATION_CTRL + MISC0 */
    (void)Dp8650ConfigLink(io, st->active_lanes);

    /* 6. MSA (full pixel clock) */
    h_total = t->h_active + t->h_blank;
    v_total = t->v_active + t->v_blank;
    h_bp = (t->h_blank > t->h_front_porch + t->h_sync_width)
               ? (t->h_blank - t->h_front_porch - t->h_sync_width) : 16u;
    v_bp = (t->v_blank > t->v_front_porch + t->v_sync_width)
               ? (t->v_blank - t->v_front_porch - t->v_sync_width) : 4u;
    h_start = t->h_sync_width + h_bp;
    v_start = t->v_sync_width + v_bp;
    pol = ((t->vsync_pos ? 0u : 1u) << 1) | (t->hsync_pos ? 0u : 1u);
    dp_link_wr(io, DP_LINK_TOTAL_HOR_VER, (v_total << 16) | h_total);
    dp_link_wr(io, DP_LINK_START_HOR_VER_SYNC, (v_start << 16) | h_start);
    dp_link_wr(io, DP_LINK_HSYNC_VSYNC_WIDTH,
               (t->v_sync_width << 16) | t->h_sync_width |
               ((t->vsync_pos ? 0u : 1u) << 31) | ((t->hsync_pos ? 0u : 1u) << 15));
    dp_link_wr(io, DP_LINK_ACTIVE_HOR_VER, (t->v_active << 16) | t->h_active);

    /* 7. P0 widebus */
    {
        uint32_t stream_cfg;
        dp_p0_wr(io, DP_P0_BIST_ENABLE, 0u);
        dp_p0_wr(io, 0x0060u, 0u);
        dp_p0_wr(io, DP_P0_DSC_DTO, 0u);
        dp_p0_wr(io, DP_P0_INTF_CONFIG, dp_p0_rd(io, DP_P0_INTF_CONFIG) | 0x10u);
        dp_p0_wr(io, DP_P0_TIMING_ENGINE_EN, (dp_p0_rd(io, DP_P0_TIMING_ENGINE_EN) & ~1u) | 0x100u);
        stream_cfg = (dp_link_rd(io, DP_LINK_MAINLINK_CTRL) >> 8) & 1u;
        dp_p0_wr(io, SM8650_DP_P0_STREAM_CFG, stream_cfg);
    }

    /* 8. MVID/NVID (full pixel clock) */
    mvid = (uint32_t)(((uint64_t)t->pixel_clk_khz * nvid + (rate_khz / 2u)) / rate_khz);
    dp_link_wr(io, DP_LINK_SOFTWARE_NVID, nvid);
    dp_link_wr(io, DP_LINK_SOFTWARE_MVID, mvid);

    /* 9. TU / VALID_BOUNDARY (exact §2.6 algorithm) */
    pclk_bytes = (uint64_t)t->pixel_clk_khz * 3ULL;
    link_bytes = (uint64_t)rate_khz * st->active_lanes;
    if (link_bytes != 0ULL) {
        num = (uint64_t)tu_size * pclk_bytes;
        fl = (uint32_t)(num / link_bytes);
        rem = num % link_bytes;
        if (rem == 0ULL) {
            valid_upper = fl ? fl : 1u;
        } else {
            uint32_t bestU = 1u, bestL = 1u;
            uint64_t bestErr = ~0ULL;
            valid_upper = (fl + 1u <= tu_size) ? (fl + 1u) : tu_size;
            for (uint32_t u = 1u; u <= 15u; u++) {
                for (uint32_t l = 1u; l <= 15u; l++) {
                    uint64_t lhs = (uint64_t)u * link_bytes;
                    uint64_t rhs = (uint64_t)(u + l) * rem;
                    uint64_t diff = (lhs >= rhs) ? (lhs - rhs) : (rhs - lhs);
                    uint64_t err = diff / (u + l);
                    if (err < bestErr) { bestErr = err; bestU = u; bestL = l; if (!diff) break; }
                }
            }
            {
                uint32_t valid_lower = fl ? fl : 1u;
                vb2 = 1u | (valid_lower << 1) | (bestU << 16) | (bestL << 20);
            }
        }
    }
    delay_start = (tu_size > valid_upper ? (tu_size - valid_upper) : 0u) + 8u;
    if (delay_start < 16u) delay_start = 16u;
    {
        uint64_t h_blank_link = ((uint64_t)t->h_blank * rate_khz) / (t->pixel_clk_khz ? t->pixel_clk_khz : 1u);
        if (h_blank_link > 8u && delay_start > h_blank_link - 4u) delay_start = (uint32_t)(h_blank_link - 4u);
    }
    dp_link_wr(io, DP_LINK_TU, 0x3Fu);
    dp_link_wr(io, DP_LINK_VALID_BOUNDARY, (delay_start << 16) | (valid_upper & 0xFFFFu));
    dp_link_wr(io, DP_LINK_VALID_BOUNDARY_2, vb2);

    /* 10. Levels + mainlink bits + MISR/CRC control */
    levels = (dp_link_rd(io, DP_LINK_MAINLINK_LEVELS) & 0xFE0u) | a740_dp_audio_safe_to_exit_level(st->active_lanes);
    dp_link_wr(io, DP_LINK_MAINLINK_LEVELS, levels);
    {
        uint32_t ctrl = dp_link_rd(io, DP_LINK_MAINLINK_CTRL);
        ctrl &= ~(3u << 23);
        ctrl |= DP_MAINLINK_CTRL_ENABLE | DP_MAINLINK_FB_BOUNDARY_SEL;
        dp_link_wr(io, DP_LINK_MAINLINK_CTRL, ctrl);
    }
    dp_link_wr(io, SM8650_DP_LINK_MISR_CTRL, 0x501u);
    dp_link_wr(io, SM8650_DP_LINK_SRC_CRC_CTRL, 0x101u);

    st->active_timing = *t;
    st->stream_active = 1u;
    (void)pol;
    LogPrint("dp: SM8650 stream PREPARED %ux%u@%uHz pclk=%ukHz rate=0x%02x lanes=%u mvid=%u tu=64 halfclk=%u\n",
             t->h_active, t->v_active, t->refresh_hz, t->pixel_clk_khz,
             (ULONG)st->active_link_rate, (ULONG)st->active_lanes, mvid, t->pixel_clk_khz / 2u);
    return 0;
}

static int Dp8650CommitStream(const A740_DP_HW_IO *io)
{
    if (!io) return -1;
    dp_link_wr(io, DP_LINK_STATE_CTRL, 0u);
    hw_udelay(io, 200u);
    dp_link_wr(io, DP_LINK_STATE_CTRL, DP_STATE_CTRL_SEND_VIDEO);
    if (hw_poll_mask(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + DP_LINK_MAINLINK_READY,
                     DP_MAINLINK_READY_FOR_VIDEO, DP_MAINLINK_READY_FOR_VIDEO, 500u, 100000u) == 0) {
        LogPrint("dp: SM8650 SEND_VIDEO committed mainlinkReady=1 (ready=0x%08x)\n",
                 dp_link_rd(io, DP_LINK_MAINLINK_READY));
        return 0;
    }
    LogPrint("dp: SEND_VIDEO commit mainlinkReady=0 (ready=0x%08x)\n", dp_link_rd(io, DP_LINK_MAINLINK_READY));
    return -2;
}

static void Dp8650StopStream(const A740_DP_HW_IO *io, A740_DP_STATE *st)
{
    if (!io) return;
    dp_link_wr(io, DP_LINK_STATE_CTRL, DP_STATE_CTRL_PUSH_IDLE);
    hw_udelay(io, 2000u);
    dp_link_wr(io, DP_LINK_STATE_CTRL, 0u);
    dp_link_wr(io, DP_LINK_MAINLINK_CTRL, dp_link_rd(io, DP_LINK_MAINLINK_CTRL) & ~DP_MAINLINK_CTRL_ENABLE);
    dp_link_wr(io, SM8650_DP_LINK_MISR_CTRL, 0u);
    dp_link_wr(io, SM8650_DP_LINK_SRC_CRC_CTRL, 0u);
    dp_link_wr(io, SM8650_DP_LINK_HBR2_SCRAM_RESET, 0u);
    /* Gate only PIXEL0 clock, keep LINK/LINK_INTF clocks live while link trained */
    dispcc_cbcr_disable_wait(io, DISP_CC_MDSS_DPTX0_PIXEL0_CBCR);
    g_Dp8650.PixelClkOn = FALSE;
    if (st) st->stream_active = 0u;
}

static void Dp8650FullTeardown(const A740_DP_HW_IO *io, A740_DP_STATE *st)
{
    if (!io) return;
    if (g_Dp8650.LinkClkOn) Dp8650MainlinkDisable(io);
    a740_dispcc_disable_dp_clks(io, 0u);
    g_Dp8650.PixelClkOn = FALSE;
    g_Dp8650.LinkClkOn = FALSE;
    if (g_Dp8650.QmpPowered) Dp8650QmpPowerOff(io, FALSE);
    g_Dp8650.QmpPowered = FALSE;
    if (st) {
        st->stream_active = 0u;
        st->link_trained = 0u;
        st->connected = 0u;
        st->edid_len = 0u;
        st->supported_mode_count = 0u;
    }
}

static void DpWcdDpAuxSet(ULONG Ori)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    if (Ori > 2u) Ori = 0u;
    if (g_DpWcdAuxCbObj == NULL) {
        RtlInitUnicodeString(&name, L"\\Callback\\WinShengWcdDpAux");
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        if (!NT_SUCCESS(ExCreateCallback(&g_DpWcdAuxCbObj, &oa, TRUE, TRUE)) || g_DpWcdAuxCbObj == NULL) {
            g_DpWcdAuxCbObj = NULL;
            LogPrint("dp: open \\Callback\\WinShengWcdDpAux FAILED\n");
            return;
        }
    }
    if (g_DpWcdAuxOri != Ori || Ori == 0u) {
        LogPrint("dp: WCD DP AUX switch -> ori=%u\n", Ori);
    }
    g_DpWcdAuxOri = Ori;
    ExNotifyCallback(g_DpWcdAuxCbObj, (PVOID)(ULONG_PTR)Ori, NULL);
}

/* ----------------------------------------------------------------------------
 * DPU 10.0 DP pipeline: CTL1 + DMA4/5 + LM4/5 + PP4/5 + MERGE_3D_2 + INTF0
 * Isolated from Target 0 (CTL0/VIG0..3/LM0..3/PP0..3/INTF1/2 untouched).
 * -------------------------------------------------------------------------- */
static void Dpu10DpReadVigTemplate(const A740_DP_HW_IO *io, uint32_t tpl[8])
{
    if (!io || !io->rd32) {
        for (uint32_t i = 0; i < 8u; i++) tpl[i] = 0u;
        tpl[0] = 0x87u;
        return;
    }
    tpl[0] = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x048u); /* fetchCfg */
    tpl[1] = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x060u); /* dangerLut */
    tpl[2] = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x064u); /* safeLut */
    tpl[3] = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x06Cu); /* qosCtrl */
    tpl[4] = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x074u); /* creq0 */
    tpl[5] = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x078u); /* creq1 */
    tpl[6] = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x134u); /* cdpCntl */
    tpl[7] = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x330u); /* clkCtrl */
    if (tpl[0] == 0u || tpl[0] == 0xFFFFFFFFu) tpl[0] = 0x87u;
}

static void Dpu10DpProgramDma(const A740_DP_HW_IO *io, uint32_t dma, uint32_t sx, uint32_t sw,
                              uint32_t h, uint32_t fb_pa, uint32_t stride,
                              const uint32_t tpl[8])
{
    uint32_t wh = ((h & 0xFFFFu) << 16) | (sw & 0xFFFFu);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x000u, wh);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x008u, sx);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x00Cu, wh);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x010u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x014u, fb_pa + sx * 4u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x024u, stride);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x030u, DPU9_FMT_XRGB8888);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x034u, DPU9_UNPACK_BGRX);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x038u, 0x80000000u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x044u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x048u, tpl[0]);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x060u, tpl[1]);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x064u, tpl[2]);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x06Cu, tpl[3]);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x074u, tpl[4]);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x078u, tpl[5]);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x0B4u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x134u, tpl[6]);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x170u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x200u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x700u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x330u, tpl[7]);
    /* PE override SW pixel extension */
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C0_LR, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C0_TB, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C0_REQ_PIXELS, wh);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C1C2_LR, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C1C2_TB, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C1C2_REQ_PIXELS, wh);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C3_LR, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C3_TB, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SW_PIX_EXT_C3_REQ_PIXELS, wh);
    hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_UBWC_ERROR_STATUS, DPU9_UBWC_ERR_CLEAR_BIT);
}

int a740_dpu10_dp_setup_pipeline(const A740_DP_HW_IO *io, const A740_DP_TIMING *timing,
                                 uint32_t fb_pa_32, uint32_t stride_bytes)
{
    uint32_t tpl[8];
    uint32_t w, h, sliceW, dual, flush;
    uint32_t hAct, hFp, hSw, hBlankHalf, hBp, hTotal, vTotal, vBackPorch;
    uint32_t hsyncStartX, hsyncEndX, dispHctl, dispVStart, dispVEnd, actVStart, actVEnd, polCtl;
    if (!io || !timing || fb_pa_32 == 0u || stride_bytes == 0u) return -1;
    if (timing->h_active == 0u || timing->v_active == 0u) return -2;

    w = timing->h_active; h = timing->v_active;
    dual = a740_dpu10_dp_needs_dual_lm(timing) ? 1u : 0u;
    sliceW = (w & 1u) ? w : (dual ? (w / 2u) : w);
    Dpu10DpReadVigTemplate(io, tpl);

    /* MDP TOP */
    {
        uint32_t v = hw_rd32(io, A740_DP_MMIO_MDP, DPU9_MDP_DISP_INTF_SEL);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU9_MDP_DISP_INTF_SEL, (v & ~0xFFu) | 0x0Au);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU9_MDP_DP_PHY_INTF_SEL, 0x41u);
    }
    /* DMA4 (+DMA5 if dual) */
    Dpu10DpProgramDma(io, DPU10_DP_DMA4_OFFSET, 0u, sliceW, h, fb_pa_32, stride_bytes, tpl);
    if (dual) {
        Dpu10DpProgramDma(io, DPU10_DP_DMA5_OFFSET, sliceW, w - sliceW, h, fb_pa_32, stride_bytes, tpl);
    }
    /* LM4/LM5 */
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM4_OFFSET + DPU9_LM_OP_MODE, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM4_OFFSET + DPU9_LM_OUT_SIZE, (h << 16) | sliceW);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM4_OFFSET + DPU9_LM_BORDER_COLOR_0, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM4_OFFSET + DPU9_LM_BORDER_COLOR_1, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM4_OFFSET + DPU9_LM_BLEND0_CONST_ALPHA, 0x00FF0000u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM4_OFFSET + DPU9_LM_BLEND0_OP, 0x00000400u);
    if (dual) {
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM5_OFFSET + DPU9_LM_OP_MODE, 1u << 31);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM5_OFFSET + DPU9_LM_OUT_SIZE, (h << 16) | (w - sliceW));
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM5_OFFSET + DPU9_LM_BORDER_COLOR_0, 0u);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM5_OFFSET + DPU9_LM_BORDER_COLOR_1, 0u);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM5_OFFSET + DPU9_LM_BLEND0_CONST_ALPHA, 0x00FF0000u);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_LM5_OFFSET + DPU9_LM_BLEND0_OP, 0x00000400u);
    }
    /* PP4/PP5 dither off */
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_PP4_OFFSET + 0x0E0u, 0u);
    if (dual) hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_PP5_OFFSET + 0x0E0u, 0u);
    /* MERGE_3D_2 */
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_MERGE3D2_OFFSET + DPU9_MERGE_3D_MUX, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_MERGE3D2_OFFSET + DPU9_MERGE_3D_MODE, dual ? 3u : 0u);

    /* INTF0 widebus half-width timing */
    hAct = w / 2u;
    hFp = timing->h_front_porch / 2u;
    hSw = timing->h_sync_width / 2u;
    hBlankHalf = timing->h_blank / 2u;
    hBp = (hBlankHalf > hFp + hSw) ? (hBlankHalf - hFp - hSw) : 8u;
    hTotal = hAct + hFp + hSw + hBp;
    vTotal = timing->v_active + timing->v_blank;
    vBackPorch = (timing->v_blank > timing->v_front_porch + timing->v_sync_width)
                     ? (timing->v_blank - timing->v_front_porch - timing->v_sync_width) : 4u;
    hsyncStartX = hSw + hBp;
    hsyncEndX = hsyncStartX + hAct - 1u;
    dispHctl = (hsyncEndX << 16) | hsyncStartX;
    dispVStart = (timing->v_sync_width + vBackPorch) * hTotal + hsyncStartX;
    dispVEnd = (vTotal - timing->v_front_porch) * hTotal - hFp - 1u;
    actVStart = dispVStart;
    actVEnd = actVStart + h * hTotal - 1u;
    polCtl = ((timing->vsync_pos ? 0u : 1u) << 1) | (timing->hsync_pos ? 0u : 1u);

    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_MUX, 0x000F0004u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_HSYNC_CTL, (hTotal << 16) | hSw);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_VSYNC_PERIOD, vTotal * hTotal);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_VSYNC_PW, timing->v_sync_width * hTotal);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_DISP_HCTL, dispHctl);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_DISP_VSTART, dispVStart);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_DISP_VEND, dispVEnd);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_ACT_HCTL, dispHctl);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_ACT_VSTART, actVStart);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_ACT_VEND, actVEnd);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_BORDER, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_UNDERFLOW, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_SKEW, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_POLARITY, polCtl);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_FRAME_LINE_EN, 3u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_CONFIG, 0x60800000u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_PANEL_FMT, 0x2100u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_CONFIG2, 0x01000011u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_DATA_HCTL, dispHctl);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_ACT_DATA_HCTL, 0u);

    /* CTL1 */
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_TOP, 0xF0000000u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_DSC_ACTIVE, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_WB_ACTIVE, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_CWB_ACTIVE, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_MERGE3D_ACTIVE, dual ? (1u << 2) : 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_INTF_ACTIVE, 1u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_INTF_MASTER, 1u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_FETCH_ACTIVE, dual ? ((1u << 4) | (1u << 5)) : (1u << 4));
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_LAYER_LM4, 1u << 24);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_LAYER_EXT4_LM4, 2u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_LAYER_LM5, dual ? (1u << 24) : 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_LAYER_EXT4_LM5, dual ? (2u << 4) : 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_MERGE3D_FLUSH, dual ? (1u << 2) : 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_INTF_FLUSH, 1u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_PERIPH_FLUSH, 1u);
    flush = (1u << 13) | (1u << 10) | (1u << 31) | (1u << 30) | (1u << 17);
    if (dual) flush |= (1u << 14) | (1u << 20) | (1u << 23);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_FLUSH, flush);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_START, 1u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_TIMING_EN, 1u);

    LogPrint("disp: DPU10 DP pipeline setup %s %ux%u stride=%u dma4=%x dma5=%x intf0=%x ctl1=%x\n",
             dual ? "DUAL" : "SINGLE", w, h, stride_bytes,
             DPU10_DP_DMA4_OFFSET, DPU10_DP_DMA5_OFFSET, DPU10_DP_INTF0_OFFSET, DPU10_DP_CTL1_OFFSET);
    return 0;
}

void a740_dpu10_dp_flip_dual(const A740_DP_HW_IO *io, uint32_t fb_pa_32, uint32_t stride_bytes,
                             uint32_t active_width, int dual_lm)
{
    uint32_t right_pa;
    if (!io || fb_pa_32 == 0u || stride_bytes == 0u) return;
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA4_OFFSET + DPU9_SSPP_SRC0_ADDR, fb_pa_32);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA4_OFFSET + DPU9_SSPP_SRC_YSTRIDE0, stride_bytes);
    if (dual_lm && active_width >= 2u) {
        right_pa = fb_pa_32 + ((active_width / 2u) * 4u);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA5_OFFSET + DPU9_SSPP_SRC0_ADDR, right_pa);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA5_OFFSET + DPU9_SSPP_SRC_YSTRIDE0, stride_bytes);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_FLUSH,
                DPU10_DP_FLUSH_DMA4 | DPU10_DP_FLUSH_DMA5);
    } else {
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_FLUSH, DPU10_DP_FLUSH_DMA4);
    }
}

void a740_dpu10_dp_flip(const A740_DP_HW_IO *io, uint32_t fb_pa_32, uint32_t stride_bytes)
{
    a740_dpu10_dp_flip_dual(io, fb_pa_32, stride_bytes, 0u, 0);
}

void a740_dpu10_dp_flip_ex(const A740_DP_HW_IO *io, uint32_t fb_pa_32, uint32_t stride_bytes,
                           uint32_t active_width)
{
    a740_dpu10_dp_flip_dual(io, fb_pa_32, stride_bytes, active_width,
                            (active_width > 2560u) ? 1 : 0);
}

void a740_dpu10_dp_flip_dual_linear(const A740_DP_HW_IO *io, uint32_t fb_pa_32, uint32_t stride_bytes,
                                    uint32_t active_width, uint32_t active_height,
                                    uint32_t src_format, uint32_t src_unpack,
                                    int dual_lm, int full_teardown)
{
    uint32_t w, h, sliceW, sx, sw, fmt, unpack, fetchLin;
    if (!io || fb_pa_32 == 0u || stride_bytes == 0u) return;
    w = active_width ? active_width : (dual_lm ? 0u : 0u);
    h = active_height;
    if (w == 0u || h == 0u) {
        a740_dpu10_dp_flip_dual(io, fb_pa_32, stride_bytes, active_width, dual_lm);
        return;
    }
    fmt = src_format ? (src_format & ~DPU9_SRC_FMT_FETCH_UBWC) : DPU9_FMT_XRGB8888;
    unpack = src_unpack ? src_unpack : DPU9_UNPACK_BGRX;
    fetchLin = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_VIG0_TEMPLATE + 0x048u) & ~(3u << 18);
    if (fetchLin == 0u || fetchLin == 0xFFFFFFFFu) fetchLin = 0x87u;
    if (full_teardown) {
        sliceW = dual_lm ? (w / 2u) : w;
        for (uint32_t p = 0; p < (dual_lm ? 2u : 1u); p++) {
            uint32_t dma = p ? DPU10_DP_DMA5_OFFSET : DPU10_DP_DMA4_OFFSET;
            sx = p ? sliceW : 0u;
            sw = p ? (w - sliceW) : sliceW;
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_SIZE, (h << 16) | sw);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_XY, sx);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_OUT_SIZE, (h << 16) | sw);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_OUT_XY, 0u);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC0_ADDR, fb_pa_32 + sx * 4u);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC1_ADDR, 0u);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC2_ADDR, 0u);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC3_ADDR, 0u);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_YSTRIDE0, stride_bytes);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_YSTRIDE1, 0u);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_FORMAT, fmt);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_UNPACK_PATTERN, unpack);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_UBWC_STATIC_CTRL, 0u);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_FETCH_CONFIG, fetchLin);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_OP_MODE, 0x80000000u);
            hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_UBWC_ERROR_STATUS, DPU9_UBWC_ERR_CLEAR_BIT);
        }
    }
    a740_dpu10_dp_flip_dual(io, fb_pa_32, stride_bytes, w, dual_lm);
}

void a740_dpu10_dp_flip_dual_ubwc(const A740_DP_HW_IO *io, uint32_t base_iova,
                                  uint32_t pixel_offset, uint32_t pixel_pitch, uint32_t flag_pitch,
                                  uint32_t active_width, uint32_t active_height,
                                  uint32_t src_format, uint32_t hbb,
                                  int dual_lm, int full_setup)
{
    uint32_t pix_addr, w, h, sliceW, fmt;
    if (!io || base_iova == 0u || pixel_offset < 4096u || (pixel_offset & 4095u) != 0u ||
        pixel_pitch == 0u || flag_pitch == 0u || active_width < 16u || active_height == 0u) return;
    if ((uint64_t)base_iova + (uint64_t)pixel_offset > 0xFFFFFFFFULL) return;
    pix_addr = base_iova + pixel_offset;
    w = active_width; h = active_height;
    sliceW = dual_lm ? (w / 2u) : w;
    fmt = (src_format ? src_format : DPU9_FMT_XRGB8888) | DPU9_SRC_FMT_FETCH_UBWC;
    (void)hbb; (void)full_setup;
    for (uint32_t p = 0; p < (dual_lm ? 2u : 1u); p++) {
        uint32_t dma = p ? DPU10_DP_DMA5_OFFSET : DPU10_DP_DMA4_OFFSET;
        uint32_t sx = p ? sliceW : 0u;
        uint32_t sw = p ? (w - sliceW) : sliceW;
        uint32_t wh = (h << 16) | sw;
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_SIZE, wh);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_XY, sx);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_OUT_SIZE, wh);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_OUT_XY, 0u);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC0_ADDR, pix_addr);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC1_ADDR, 0u);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC2_ADDR, base_iova);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC3_ADDR, 0u);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_YSTRIDE0, pixel_pitch & 0xFFFFu);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_YSTRIDE1, flag_pitch & 0xFFFFu);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_FORMAT, fmt);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_UNPACK_PATTERN, DPU9_UNPACK_UBWC_WZYX);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_SRC_OP_MODE, 0x80000001u);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_UBWC_STATIC_CTRL, 0x40000000u);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_FETCH_CONFIG, 0x87u | (3u << 18));
        hw_wr32(io, A740_DP_MMIO_MDP, dma + DPU9_SSPP_UBWC_ERROR_STATUS, DPU9_UBWC_ERR_CLEAR_BIT);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x200u, 0u);
        hw_wr32(io, A740_DP_MMIO_MDP, dma + 0x700u, 0u);
    }
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_FLUSH,
            DPU10_DP_FLUSH_MASK(dual_lm) | DPU10_DP_FLUSH_LM4 | DPU10_DP_FLUSH_INTF0 |
            (dual_lm ? (DPU10_DP_FLUSH_LM5 | DPU10_DP_FLUSH_MERGE3D2) : 0u));
}

uint32_t a740_dpu10_dp_observe_ubwc_errors(const A740_DP_HW_IO *io, int dual_lm,
                                           A740_UBWC_ERR_STATE *err_state)
{
    uint32_t hits = 0u;
    uint32_t err;
    if (!io || !io->rd32 || !io->wr32) return 0u;
    err = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA4_OFFSET + DPU9_SSPP_UBWC_ERROR_STATUS);
    if (err != 0u) {
        if (err_state) (void)a740_ubwc_err_observe(err_state, A740_UBWC_PIPE_DP_VIG2, err);
        hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA4_OFFSET + DPU9_SSPP_UBWC_ERROR_STATUS, DPU9_UBWC_ERR_CLEAR_BIT);
        hits++;
    }
    if (dual_lm) {
        err = hw_rd32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA5_OFFSET + DPU9_SSPP_UBWC_ERROR_STATUS);
        if (err != 0u) {
            if (err_state) (void)a740_ubwc_err_observe(err_state, A740_UBWC_PIPE_DP_VIG3, err);
            hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA5_OFFSET + DPU9_SSPP_UBWC_ERROR_STATUS, DPU9_UBWC_ERR_CLEAR_BIT);
            hits++;
        }
    }
    return hits;
}

void a740_dpu10_dp_disable(const A740_DP_HW_IO *io)
{
    if (!io) return;
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_TIMING_EN, 0u);
    (void)hw_poll_mask(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_STATUS,
                       0x01u, 0x00u, 100u, 30000u);
    hw_udelay(io, 20000u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_LAYER_LM4, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_LAYER_LM5, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_LAYER_EXT4_LM4, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_LAYER_EXT4_LM5, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_FETCH_ACTIVE, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_MERGE3D_ACTIVE, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_INTF_ACTIVE, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_INTF_MASTER, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_INTF_FLUSH, 1u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_CTL1_OFFSET + DPU10_DP_CTL_FLUSH,
            DPU10_DP_FLUSH_INTF0 | DPU10_DP_FLUSH_CTL);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA4_OFFSET + 0x200u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA4_OFFSET + 0x700u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA5_OFFSET + 0x200u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_DMA5_OFFSET + 0x700u, 0u);
    hw_wr32(io, A740_DP_MMIO_MDP, DPU10_DP_INTF0_OFFSET + DPU10_DP_INTF_MUX, 0x000F000Fu);
    LogPrint("disp: DPU10 INTF_0 (DP) pipeline disabled\n");
}

/* ----------------------------------------------------------------------------
 * Alt-Mode IPC + worker thread
 * -------------------------------------------------------------------------- */
static VOID DpAltModeCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2)
{
    uint32_t packed = (uint32_t)(ULONG_PTR)Argument1;
    KIRQL oldIrql;
    (void)CallbackContext; (void)Argument2;
    if (g_DpIpcInit) {
        KeAcquireSpinLock(&g_DpIpcLock, &oldIrql);
        g_DpPendingPacked = packed;
        g_DpHasPending = TRUE;
        KeReleaseSpinLock(&g_DpIpcLock, oldIrql);
    } else {
        g_DpPendingPacked = packed;
        g_DpHasPending = TRUE;
    }
    KeSetEvent(&g_DpWorkEvent, IO_NO_INCREMENT, FALSE);
}

static VOID DpPingAltModeResync(VOID)
{
    if (g_DpAltModeReqCbObj != NULL) {
        ExNotifyCallback(g_DpAltModeReqCbObj, (PVOID)(ULONG_PTR)A740_DP_ALTMODE_REQ_RESYNC, NULL);
    }
}

static VOID DpProcessAltModeEvent(uint32_t packed)
{
    A740_DP_ALTMODE_EVENT ev;
    BOOLEAN valid, wasConnected, notifyHpd = FALSE;
    uint8_t lanes;
    A740_DP_PIN_ASSIGN pin_assign;
    A740_DP_ORIENTATION orient;
    int rc;

    if (a740_dp_altmode_unpack(packed, &ev) != 0) {
        return; /* invalid magic -> drop */
    }
    g_DpAltEverReported = 1;
    InterlockedExchange(&g_DpAltLastPacked, (LONG)packed);

    valid = (ev.mux_ctrl >= A740_DP_MUX_DP_4LN && ev.dp_pin_assignment != A740_DP_IPC_PIN_NONE &&
             ev.hpd_state != 0u && (ev.orientation == 1u || ev.orientation == 2u)) ? TRUE : FALSE;
    wasConnected = (g_DpState.connected != 0u) ? TRUE : FALSE;

    if (!valid) {
        if (wasConnected || g_DpState.stream_active) {
            LogPrint("dp: ALTMODE unplug packed=0x%08x\n", packed);
            DispDpQuiescePipelineBeforeClockGate();
            if (KeWaitForSingleObject(&g_DpLock, Executive, KernelMode, FALSE, NULL) == STATUS_SUCCESS) {
                if (g_Dp8650Mapped) {
                    Dp8650FullTeardown(&g_Dp8650.io, &g_DpState);
                    if (g_Dp8650.DpVa && g_Dp8650.AuxInited) {
                        a740_dp_aux_deinit_hw(&g_Dp8650.io);
                    }
                    g_Dp8650.AuxInited = FALSE;
                    /* Disable AUX clock asynchronously? keep safe: gate only when link clk off */
                    if (g_Dp8650.DispCcVa && g_Dp8650.AuxClkOn) {
                        dispcc_cbcr_disable_wait(&g_Dp8650.io, DISP_CC_MDSS_DPTX0_AUX_CBCR);
                        g_Dp8650.AuxClkOn = FALSE;
                    }
                }
                g_DpState.connected = 0u;
                g_DpState.link_trained = 0u;
                g_DpState.stream_active = 0u;
                g_DpState.edid_len = 0u;
                g_DpState.supported_mode_count = 0u;
                KeReleaseMutex(&g_DpLock, FALSE);
            }
            DpWcdDpAuxSet(0u);
            DispNotifyDpHotplug(FALSE);
        } else {
            DpWcdDpAuxSet(0u);
        }
        return;
    }

    lanes = (ev.mux_ctrl == A740_DP_MUX_DP_4LN || ev.dp_pin_assignment == A740_DP_IPC_PIN_C_4LANE ||
             ev.dp_pin_assignment == 5u) ? 4u : 2u;
    pin_assign = (ev.dp_pin_assignment == A740_DP_IPC_PIN_C_4LANE || ev.dp_pin_assignment == 5u)
                     ? A740_DP_PIN_C_4LANE : A740_DP_PIN_D_2LANE;
    orient = (ev.orientation == 2u) ? A740_DP_ORIENT_REVERSE : A740_DP_ORIENT_NORMAL;

    /* Duplicate/idempotent event while connected and same config: only short HPD refresh */
    if (wasConnected && g_DpState.orientation == orient && g_DpState.pin_assign == pin_assign &&
        !ev.hpd_irq) {
        return;
    }

    /* Pass WCD AUX switch BEFORE touching QMP/DISPCC (PASSIVE, outside lock) */
    DpWcdDpAuxSet((ULONG)ev.orientation);
    {
        LARGE_INTEGER d; d.QuadPart = -20000LL; /* 20 ms settle */
        KeDelayExecutionThread(KernelMode, FALSE, &d);
    }

    if (KeWaitForSingleObject(&g_DpLock, Executive, KernelMode, FALSE, NULL) != STATUS_SUCCESS) return;

    if (g_DpState.stream_active || g_DpState.link_trained) {
        if (g_Dp8650Mapped) Dp8650FullTeardown(&g_Dp8650.io, &g_DpState);
    }
    if (!Dp8650IoOpen()) {
        g_DpState.connected = 0u;
        KeReleaseMutex(&g_DpLock, FALSE);
        DpWcdDpAuxSet(0u);
        return;
    }
    g_Dp8650.Orient = orient; g_Dp8650.Lanes = lanes; g_Dp8650.Reverse = (orient == A740_DP_ORIENT_REVERSE);
    g_DpState.orientation = orient;
    g_DpState.pin_assign = pin_assign;

    /* 1. AUX clock + DP controller reset + QMP init */
    if (a740_dispcc_enable_aux_clk(&g_Dp8650.io) != 0) {
        LogPrint("dp: SM8650 enable_aux_clk FAILED (DISP_CC not ready)\n");
        goto fail;
    }
    g_Dp8650.AuxClkOn = TRUE;
    g_DpState.clocks_active = 1u;
    g_DpState.dp_hw_version = hw_rd32(&g_Dp8650.io, A740_DP_MMIO_DP, DP_REG_HW_VERSION);
    LogPrint("dp: SM8650 DP HW_VERSION=0x%08x\n", g_DpState.dp_hw_version);
    if (g_DpState.dp_hw_version == 0u || g_DpState.dp_hw_version == 0xFFFFFFFFu) goto fail;
    Dp8650CtrlSwReset(&g_Dp8650.io);
    a740_dp_ctrl_phy_reset(&g_Dp8650.io);
    if (!Dp8650EnsureQmpGccClocks()) goto fail;
    rc = Dp8650QmpAuxInit(&g_Dp8650.io, orient, lanes);
    if (rc != 0) { LogPrint("dp: QMP aux init FAILED rc=%d\n", rc); goto fail; }
    Dp8650AuxInitHw(&g_Dp8650.io);
    hw_udelay(&g_Dp8650.io, 2000u);
    g_DpState.hw_present = 1u;

    /* 2. DPCD read with 6 retries (150 ms) + one SBU swap attempt */
    {
        uint8_t dpcd[16];
        BOOLEAN ok = FALSE;
        for (uint32_t attempt = 0; attempt < 6u && !ok; attempt++) {
            if (attempt > 0u) {
                DpWcdDpAuxSet((ULONG)ev.orientation);
                {
                    LARGE_INTEGER d; d.QuadPart = -150000LL;
                    KeDelayExecutionThread(KernelMode, FALSE, &d);
                }
            }
            if (a740_dp_dpcd_read(&g_Dp8650.io, DPCD_REV, dpcd, 16u) == 0) { ok = TRUE; break; }
        }
        if (!ok) {
            ULONG opp = (ev.orientation == 1u) ? 2u : 1u;
            DpWcdDpAuxSet(opp);
            hw_udelay(&g_Dp8650.io, 2000u);
            if (a740_dp_dpcd_read(&g_Dp8650.io, DPCD_REV, dpcd, 16u) == 0) {
                ok = TRUE;
                LogPrint("dp: WCD SBU opposite ori=%u worked\n", opp);
            } else {
                DpWcdDpAuxSet((ULONG)ev.orientation);
            }
        }
        if (!ok) { LogPrint("dp: DPCD read FAILED after retries\n"); goto fail; }
        for (uint32_t i = 0; i < 16u; i++) g_DpState.dpcd_raw[i] = dpcd[i];
        LogPrint("dp: DPCD %02x %02x %02x %02x dpcd_rev=0x%02x max_rate=0x%02x max_lanes=%u\n",
                 dpcd[0], dpcd[1], dpcd[2], dpcd[3], dpcd[0], dpcd[1], (ULONG)(dpcd[2] & 0x1Fu));
    }

    /* 3. Link training */
    rc = Dp8650TrainLink(&g_Dp8650.io, &g_DpState, lanes);
    if (rc != 0) { LogPrint("dp: LINK TRAIN FAILED rc=%d\n", rc); goto fail; }

    /* 4. EDID + modes */
    if (a740_dp_edid_read(&g_Dp8650.io, g_DpState.edid, sizeof(g_DpState.edid), &g_DpState.edid_len) != 0) {
        LogPrint("dp: EDID read FAILED\n");
        g_DpState.edid_len = 0u;
    }
    (void)a740_dp_parse_edid_audio(g_DpState.edid, g_DpState.edid_len, &g_DpState.audio_caps);
    g_DpState.supported_mode_count = a740_dp_build_supported_modes(
        g_DpState.edid, g_DpState.edid_len, g_DpState.active_link_rate, g_DpState.active_lanes,
        g_DpState.supported_modes, A740_DP_MAX_MODES);
    if (g_DpState.supported_mode_count > 0xFFFFFFFFu) g_DpState.supported_mode_count = 0u;
    if (g_DpState.supported_mode_count > 0u) {
        g_DpState.active_timing = g_DpState.supported_modes[0];
    } else if (a740_dp_parse_edid_preferred(g_DpState.edid, g_DpState.edid_len, &g_DpState.active_timing) != 0) {
        /* safe 1080p60 fallback */
        A740_DP_TIMING t;
        RtlZeroMemory(&t, sizeof(t));
        t.h_active = 1920; t.h_blank = 280; t.h_front_porch = 88; t.h_sync_width = 44;
        t.v_active = 1080; t.v_blank = 45; t.v_front_porch = 4; t.v_sync_width = 5;
        t.pixel_clk_khz = 148500; t.refresh_hz = 60; t.hsync_pos = 0; t.vsync_pos = 0;
        g_DpState.supported_modes[0] = t;
        g_DpState.supported_mode_count = 1u;
        g_DpState.active_timing = t;
    }
    g_DpState.connected = 1u;
    LogPrint("dp: LINK TRAINED SM8650 rate=0x%02x lanes=%u edid=%uB modes=%u pref=%ux%u@%uHz\n",
             (ULONG)g_DpState.active_link_rate, (ULONG)g_DpState.active_lanes,
             g_DpState.edid_len, g_DpState.supported_mode_count,
             g_DpState.active_timing.h_active, g_DpState.active_timing.v_active,
             g_DpState.active_timing.refresh_hz);
    notifyHpd = TRUE;
    KeReleaseMutex(&g_DpLock, FALSE);
    if (notifyHpd) DispNotifyDpHotplug(TRUE);
    return;

fail:
    if (g_Dp8650Mapped) {
        Dp8650FullTeardown(&g_Dp8650.io, &g_DpState);
        if (g_Dp8650.AuxInited && g_Dp8650.DpVa) a740_dp_aux_deinit_hw(&g_Dp8650.io);
        g_Dp8650.AuxInited = FALSE;
        if (g_Dp8650.DispCcVa && g_Dp8650.AuxClkOn) {
            dispcc_cbcr_disable_wait(&g_Dp8650.io, DISP_CC_MDSS_DPTX0_AUX_CBCR);
            g_Dp8650.AuxClkOn = FALSE;
        }
    }
    g_DpState.connected = 0u;
    g_DpState.link_trained = 0u;
    g_DpState.stream_active = 0u;
    g_DpState.clocks_active = 0u;
    KeReleaseMutex(&g_DpLock, FALSE);
    DpWcdDpAuxSet(0u);
    if (wasConnected) DispNotifyDpHotplug(FALSE);
}

static VOID DpWorkerThread(PVOID Context)
{
    uint32_t resyncTries = 0u;
    (void)Context;
    for (;;) {
        PVOID objs[2];
        LARGE_INTEGER timeout;
        NTSTATUS st;
        objs[0] = (PVOID)&g_DpWorkEvent;
        objs[1] = (PVOID)&g_DpStopEvent;
        timeout.QuadPart = -200000LL; /* 200 ms */
        st = KeWaitForMultipleObjects(2, objs, WaitAny, Executive, KernelMode, FALSE, &timeout, NULL);
        if (st == STATUS_WAIT_1) break;
        if (st == STATUS_TIMEOUT) {
            if (InterlockedCompareExchange(&g_DpAltEverReported, 0, 0) == 0 && resyncTries < 15u) {
                resyncTries++;
                DpPingAltModeResync();
            }
            continue;
        }
        if (st == STATUS_WAIT_0) {
            BOOLEAN has = FALSE;
            ULONG packed = 0u;
            KIRQL oldIrql;
            KeResetEvent(&g_DpWorkEvent);
            if (g_DpIpcInit) {
                KeAcquireSpinLock(&g_DpIpcLock, &oldIrql);
                has = g_DpHasPending;
                packed = g_DpPendingPacked;
                g_DpHasPending = FALSE;
                KeReleaseSpinLock(&g_DpIpcLock, oldIrql);
            }
            if (has) {
                DpProcessAltModeEvent(packed);
            }
        }
    }
    KeSetEvent(&g_DpWorkerExit, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ----------------------------------------------------------------------------
 * Public API called by disp.c
 * -------------------------------------------------------------------------- */
VOID DpInitAndProbe(VOID)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    HANDLE hThread = NULL;
    NTSTATUS st;
    if (g_DpLockInit) return;
    RtlZeroMemory(&g_DpState, sizeof(g_DpState));
    KeInitializeMutex(&g_DpLock, 0);
    g_DpLockInit = TRUE;
    KeInitializeSpinLock(&g_DpIpcLock);
    g_DpIpcInit = TRUE;
    KeInitializeEvent(&g_DpWorkEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&g_DpStopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&g_DpWorkerExit, NotificationEvent, FALSE);
    g_DpAltEverReported = 0;
    g_DpWcdAuxOri = 0u;

    st = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, DpWorkerThread, NULL);
    if (NT_SUCCESS(st)) {
        g_DpWorkerStarted = TRUE;
        ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, NULL, KernelMode, &g_DpWorkerObj, NULL);
        ZwClose(hThread);
    } else {
        LogPrint("dp: worker create FAILED 0x%08x\n", st);
    }

    /* Open AltMode notification callback object */
    RtlInitUnicodeString(&name, L"\\Callback\\WinShengDpAltMode");
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    if (!NT_SUCCESS(ExCreateCallback(&g_DpAltModeCbObj, &oa, TRUE, TRUE)) || g_DpAltModeCbObj == NULL) {
        g_DpAltModeCbObj = NULL;
        LogPrint("dp: open \\Callback\\WinShengDpAltMode FAILED\n");
    } else {
        g_DpAltModeReg = ExRegisterCallback(g_DpAltModeCbObj, DpAltModeCallback, NULL);
        if (g_DpAltModeReg == NULL) LogPrint("dp: ExRegisterCallback WinShengDpAltMode FAILED\n");
    }
    /* Open resync request callback object and ping once */
    RtlInitUnicodeString(&name, L"\\Callback\\WinShengDpAltModeReq");
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    if (NT_SUCCESS(ExCreateCallback(&g_DpAltModeReqCbObj, &oa, TRUE, TRUE)) && g_DpAltModeReqCbObj != NULL) {
        DpPingAltModeResync();
    } else {
        g_DpAltModeReqCbObj = NULL;
    }
    /* Open WCD AUX switch callback object (do not call yet) */
    RtlInitUnicodeString(&name, L"\\Callback\\WinShengWcdDpAux");
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
    if (!NT_SUCCESS(ExCreateCallback(&g_DpWcdAuxCbObj, &oa, TRUE, TRUE)) || g_DpWcdAuxCbObj == NULL) {
        g_DpWcdAuxCbObj = NULL;
        LogPrint("dp: open \\Callback\\WinShengWcdDpAux FAILED\n");
    }
    LogPrint("dp: SM8650 DP AltMode probe initialized (0x0AF54000, QMP 0x088E8000)\n");
}

VOID DpStop(VOID)
{
    if (!g_DpLockInit) return;
    if (g_DpAltModeReg && g_DpAltModeCbObj) {
        ExUnregisterCallback(g_DpAltModeReg);
        g_DpAltModeReg = NULL;
    }
    if (g_DpAltModeCbObj) {
        ObDereferenceObject(g_DpAltModeCbObj);
        g_DpAltModeCbObj = NULL;
    }
    if (g_DpAltModeReqCbObj) {
        ObDereferenceObject(g_DpAltModeReqCbObj);
        g_DpAltModeReqCbObj = NULL;
    }
    if (g_DpWorkerStarted) {
        LARGE_INTEGER ti;
        KeSetEvent(&g_DpStopEvent, IO_NO_INCREMENT, FALSE);
        ti.QuadPart = -100000000LL; /* 10 s */
        (void)KeWaitForSingleObject(&g_DpWorkerExit, Executive, KernelMode, FALSE, &ti);
        if (g_DpWorkerObj) {
            ObDereferenceObject(g_DpWorkerObj);
            g_DpWorkerObj = NULL;
        }
        g_DpWorkerStarted = FALSE;
    }
    DpWcdDpAuxSet(0u);
    if (g_DpWcdAuxCbObj) {
        ObDereferenceObject(g_DpWcdAuxCbObj);
        g_DpWcdAuxCbObj = NULL;
    }
    KeWaitForSingleObject(&g_DpLock, Executive, KernelMode, FALSE, NULL);
    if (g_Dp8650Mapped) {
        Dp8650FullTeardown(&g_Dp8650.io, &g_DpState);
        Dp8650IoClose();
    }
    g_DpState.connected = 0u;
    g_DpState.link_trained = 0u;
    g_DpState.stream_active = 0u;
    KeReleaseMutex(&g_DpLock, FALSE);
}

BOOLEAN DpIsConnected(VOID)
{
    return (g_DpLockInit && g_DpState.connected && g_DpState.link_trained) ? TRUE : FALSE;
}

BOOLEAN DpGetEdid(PUCHAR OutBuf, ULONG BufLen, PULONG OutLen)
{
    if (!OutBuf || !OutLen || g_DpState.edid_len == 0u || BufLen < g_DpState.edid_len) {
        if (OutLen) *OutLen = 0u;
        return FALSE;
    }
    RtlCopyMemory(OutBuf, g_DpState.edid, g_DpState.edid_len);
    *OutLen = g_DpState.edid_len;
    return TRUE;
}

BOOLEAN DpGetPreferredTiming(A740_DP_TIMING *OutTiming)
{
    if (!OutTiming || !g_DpState.connected || g_DpState.supported_mode_count == 0u) return FALSE;
    *OutTiming = g_DpState.active_timing;
    return TRUE;
}

ULONG DpGetSupportedTimings(A740_DP_TIMING *OutModes, ULONG MaxModes)
{
    ULONG n;
    if (!OutModes || MaxModes == 0u || !g_DpState.connected) return 0u;
    n = g_DpState.supported_mode_count;
    if (n > MaxModes) n = MaxModes;
    if (n > A740_DP_MAX_MODES) n = A740_DP_MAX_MODES;
    RtlCopyMemory(OutModes, g_DpState.supported_modes, n * sizeof(A740_DP_TIMING));
    return n;
}

const A740_DP_STATE *DpGetState(VOID)
{
    return &g_DpState;
}

NTSTATUS DpStartVideoStream(const A740_DP_TIMING *Timing)
{
    int rc;
    BOOLEAN enableAudio;
    if (Timing == NULL || KeGetCurrentIrql() != PASSIVE_LEVEL || !g_DpLockInit) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    KeWaitForSingleObject(&g_DpLock, Executive, KernelMode, FALSE, NULL);
    if (!g_DpState.connected || !g_DpState.link_trained || !g_Dp8650Mapped) {
        KeReleaseMutex(&g_DpLock, FALSE);
        return STATUS_DEVICE_NOT_CONNECTED;
    }
    if (g_DpState.audio_enabled) {
        /* disable audio during mode change */
        uint32_t cfg = hw_rd32(&g_Dp8650.io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_CFG);
        hw_wr32(&g_Dp8650.io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_CFG,
                cfg & ~DP_AUDIO_CFG_ENABLE);
        g_DpState.audio_enabled = 0u;
    }
    rc = Dp8650PrepareStream(&g_Dp8650.io, &g_DpState, Timing);
    enableAudio = (rc == 0 && (g_DpState.audio_caps.basic_audio || g_DpState.audio_caps.max_lpcm_channels > 0u))
                      ? TRUE : FALSE;
    KeReleaseMutex(&g_DpLock, FALSE);
    if (rc != 0) {
        LogPrint("dp: DpStartVideoStream %ux%u@%uHz PREPARE failed rc=%d\n",
                 Timing->h_active, Timing->v_active, Timing->refresh_hz, rc);
        return STATUS_UNSUCCESSFUL;
    }
    if (enableAudio) (VOID)DpAudioConfigure(48000u, 2u, 16u, TRUE);
    return STATUS_SUCCESS;
}

NTSTATUS DpCommitVideoStream(VOID)
{
    int rc;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !g_DpLockInit) return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&g_DpLock, Executive, KernelMode, FALSE, NULL);
    if (!g_Dp8650Mapped || !g_DpState.stream_active) {
        KeReleaseMutex(&g_DpLock, FALSE);
        return STATUS_INVALID_DEVICE_STATE;
    }
    rc = Dp8650CommitStream(&g_Dp8650.io);
    KeReleaseMutex(&g_DpLock, FALSE);
    return (rc == 0) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

VOID DpStopVideoStream(VOID)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !g_DpLockInit) return;
    if (g_DpState.audio_enabled) (VOID)DpAudioConfigure(0u, 0u, 0u, FALSE);
    KeWaitForSingleObject(&g_DpLock, Executive, KernelMode, FALSE, NULL);
    if (g_DpState.stream_active && g_Dp8650Mapped) {
        Dp8650StopStream(&g_Dp8650.io, &g_DpState);
    }
    KeReleaseMutex(&g_DpLock, FALSE);
}

NTSTATUS DpAudioConfigure(uint32_t sample_rate_hz, uint32_t channels,
                          uint32_t bits, BOOLEAN enable)
{
    uint32_t info_sdp[4] = { 0, 0, 0, 0 };
    uint32_t hdr[2] = { 0, 0 };
    uint32_t maud = 0u, naud = 0u;
    uint8_t link_rate, lanes;
    A740_DP_HW_IO *io;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    if (!g_DpLockInit) return STATUS_INVALID_DEVICE_STATE;
    link_rate = (g_DpState.active_link_rate != 0u) ? g_DpState.active_link_rate : DP_LINK_RATE_HBR;
    lanes = (g_DpState.active_lanes != 0u) ? g_DpState.active_lanes : 2u;
    if (enable) {
        if (a740_dp_build_audio_infoframe(channels, sample_rate_hz, bits, info_sdp) != 0 ||
            a740_dp_calc_audio_acr(link_rate, sample_rate_hz, &maud, &naud) != 0) {
            return STATUS_INVALID_PARAMETER;
        }
    }
    KeWaitForSingleObject(&g_DpLock, Executive, KernelMode, FALSE, NULL);
    if (!g_Dp8650Mapped || !g_DpState.connected) {
        KeReleaseMutex(&g_DpLock, FALSE);
        if (!enable) { g_DpState.audio_enabled = 0u; return STATUS_SUCCESS; }
        return STATUS_DEVICE_NOT_CONNECTED;
    }
    io = &g_Dp8650.io;
    if (!enable) {
        uint32_t ctrl = hw_rd32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_CFG);
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_CFG, ctrl & ~DP_AUDIO_CFG_ENABLE);
        g_DpState.audio_enabled = 0u;
        KeReleaseMutex(&g_DpLock, FALSE);
        return STATUS_SUCCESS;
    }
    {
        uint32_t sdp = hw_rd32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_SDP_CFG);
        sdp |= DP_SDP_CFG_AUDIO_TIMESTAMP_EN | DP_SDP_CFG_AUDIO_STREAM_EN |
               DP_SDP_CFG_AUDIO_COPYMGMT_EN | DP_SDP_CFG_AUDIO_ISRC_EN | DP_SDP_CFG_AUDIO_INFOFRAME_EN;
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_SDP_CFG, sdp);
        sdp = hw_rd32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_SDP_CFG2);
        sdp &= ~(DP_SDP_CFG2_IFRM_REGSRC | DP_SDP_CFG2_STREAM_HB3_REGSRC);
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_SDP_CFG2, sdp);
    }
    a740_dp_pack_sdp_header(0x00u, DP_SDP_TYPE_AUDIO_STREAM, 0x00u, (uint8_t)(channels - 1u), hdr);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_STREAM_0, hdr[0]);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_STREAM_1, hdr[1]);
    a740_dp_pack_sdp_header(0x00u, DP_SDP_TYPE_AUDIO_TIMESTAMP, 0x17u, (uint8_t)(0x11u << 2), hdr);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_TIMESTAMP_0, hdr[0]);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_TIMESTAMP_1, hdr[1]);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_INFOFRAME_0, info_sdp[0]);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_INFOFRAME_1, info_sdp[1]);
    a740_dp_pack_sdp_header(0x00u, DP_SDP_TYPE_AUDIO_COPYMGMT, 0x0Fu, 0x00u, hdr);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_COPYMANAGEMENT_0, hdr[0]);
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_COPYMANAGEMENT_1, hdr[1]);
    {
        uint32_t isrc1 = hw_rd32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_ISRC_1);
        uint8_t hb3 = (uint8_t)((isrc1 >> 16) & 0xFFu);
        a740_dp_pack_sdp_header(0x00u, DP_SDP_TYPE_AUDIO_ISRC, 0x0Fu, hb3, hdr);
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_ISRC_0, hdr[0]);
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_ISRC_1, hdr[1]);
    }
    hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_ACR_CTRL,
            a740_dp_audio_acr_ctrl_reg(link_rate));
    {
        uint32_t lv = hw_rd32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_MAINLINK_LEVELS);
        lv = (lv & 0xFE0u) | a740_dp_audio_safe_to_exit_level(lanes);
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_MAINLINK_LEVELS, lv);
    }
    {
        uint32_t ctrl = hw_rd32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_CFG);
        ctrl |= DP_AUDIO_CFG_ENABLE;
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_AUDIO_CFG, ctrl);
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_SDP_CFG3, DP_SDP_CFG3_UPDATE_SDP);
        hw_wr32(io, A740_DP_MMIO_DP, SM8550_DP_LINK_OFFSET + REG_DP_SDP_CFG3, 0u);
    }
    g_DpState.audio_enabled = 1u;
    g_DpState.audio_sample_rate_hz = sample_rate_hz;
    g_DpState.audio_channels = channels;
    g_DpState.audio_bits = bits;
    g_DpState.audio_maud = maud;
    g_DpState.audio_naud = naud;
    KeReleaseMutex(&g_DpLock, FALSE);
    LogPrint("dp: audio enabled rate=%u ch=%u bits=%u link=0x%02x lanes=%u\n",
             sample_rate_hz, channels, bits, (ULONG)link_rate, (ULONG)lanes);
    return STATUS_SUCCESS;
}

#endif /* _KERNEL_MODE */
