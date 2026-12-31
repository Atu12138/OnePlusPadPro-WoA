#pragma once
/*
 * iris_annexb_keyframe.h - Annex-B NAL prefix keyframe classifier shared by
 * kmd/QcomIris.c, mft/WinQcomIrisMft.c and host ASan+UBSan tests.
 *
 * HFI Gen2 encoder output can omit HFI_PROP_PICTURE_TYPE (picture_type == 0) and
 * Gen2 HFI_BUF_FW_FLAG_* has no SYNCFRAME bit, so fall back to the bitstream
 * the hardware just produced: scan the first few start codes for SPS/VPS/IDR.
 *
 * codec: 0 = H.264/AVC, 1 = HEVC/H.265 (matches enum qcom_iris_codec).
 */
#include <stdbool.h>
#include <stdint.h>

#define IRIS_ANNEXX_MAX_NALS 8U

static inline bool iris_annexb_is_keyframe(uint32_t codec, const uint8_t *buf, uint32_t len) {
    if (!buf || len < 4U) return false;
    uint32_t nals = 0U;
    for (uint32_t i = 0U; i + 3U < len && nals < IRIS_ANNEXX_MAX_NALS; ) {
        if (buf[i] != 0U || buf[i + 1U] != 0U) { i++; continue; }
        if (buf[i + 2U] != 1U) { i++; continue; } /* a 4-byte 00 00 00 01 matches at the next i */
        const uint32_t pos = i + 3U;             /* first NAL header byte after the start code */
        const uint8_t b = buf[pos];
        if (codec == 0U) {
            const uint32_t nal_type = (uint32_t)(b & 0x1FU);
            if (nal_type == 5U || nal_type == 7U) return true; /* IDR / SPS */
        } else if (codec == 1U) {
            const uint32_t nal_type = (uint32_t)((b >> 1) & 0x3FU);
            if (nal_type == 19U || nal_type == 20U || nal_type == 21U || nal_type == 32U || nal_type == 33U)
                return true; /* IDR_W_RADL / IDR_N_LP / CRA / VPS / SPS */
        } else {
            return false; /* VP9 / AV1 are not Annex-B */
        }
        nals++;
        i = pos + 1U;
    }
    return false;
}