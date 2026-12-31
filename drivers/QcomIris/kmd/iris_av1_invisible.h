#pragma once
/*
 * iris_av1_invisible.h - Conservative AV1 invisible (alt-ref) temporal-unit detector.
 *
 * AV1 alt-ref / hidden reference frames carry OBU_FRAME / OBU_FRAME_HEADER with
 * show_existing_frame == 0 and show_frame == 0. The VPU decodes them into the internal
 * DPB without emitting a display FBD, so KMD can skip the 40..80 ms output wait for such
 * packets instead of stalling on every alt-ref (3-6x/sec at 4K60).
 *
 * Strictly fail-safe: returns false whenever the packet is ambiguous, has a
 * reduced_still_picture_header sequence header, has no sequence header OBU in the packet,
 * contains any visible / show_existing frame OBU, has multiple frame OBUs, or has any
 * malformed/truncated OBU. A false result only means KMD takes its normal bounded wait;
 * a visible frame is never fast-skipped.
 */
#include <stdbool.h>
#include <stdint.h>

#define IRIS_AV1_OBU_SEQUENCE_HEADER        1U
#define IRIS_AV1_OBU_TEMPORAL_DELIMITER     2U
#define IRIS_AV1_OBU_FRAME_HEADER           3U
#define IRIS_AV1_OBU_TILE_GROUP             4U
#define IRIS_AV1_OBU_METADATA               5U
#define IRIS_AV1_OBU_FRAME                  6U
#define IRIS_AV1_OBU_REDUNDANT_FRAME_HEADER 7U
#define IRIS_AV1_OBU_TILE_LIST              8U
#define IRIS_AV1_OBU_PADDING                15U

static inline bool iris_av1_is_invisible_frame(const uint8_t *buf, uint32_t len) {
    if (!buf || len == 0U) return false;
    bool seen_seq = false;
    bool seen_invisible = false;
    uint32_t frame_obus = 0U;
    uint32_t pos = 0U;

    while (pos < len) {
        uint8_t h = buf[pos++];
        if ((h & 0x80U) != 0U) return false; /* forbidden_bit must be 0 */
        if ((h & 0x01U) != 0U) return false; /* reserved bit must be 0 */
        uint32_t obu_type = ((uint32_t)h >> 3) & 0x0FU;
        bool has_ext      = ((h >> 2) & 1U) != 0U;
        bool has_size     = ((h >> 1) & 1U) != 0U;
        if (has_ext) {
            if (pos >= len) return false;    /* truncated extension header */
            pos++;                           /* temporal_id(3) spatial_id(2) reserved(3) */
        }
        uint64_t obu_size = 0ULL;
        if (has_size) {
            uint32_t shift = 0U;
            bool done = false;
            for (uint32_t i = 0U; i < 8U; i++) {
                if (pos >= len) return false;
                uint8_t b = buf[pos++];
                obu_size |= (uint64_t)(b & 0x7FU) << shift;
                if ((b & 0x80U) == 0U) { done = true; break; }
                shift += 7U;
            }
            if (!done) return false;         /* overlong leb128 */
            if (obu_size > (uint64_t)(len - pos)) return false; /* truncated payload */
        } else {
            /* Low-overhead streams set obu_has_size_field=1; without it the OBU consumes the rest. */
            obu_size = (uint64_t)(len - pos);
        }
        uint32_t payload_pos = pos;
        uint32_t payload_len = (uint32_t)obu_size;
        pos += payload_len;

        switch (obu_type) {
        case IRIS_AV1_OBU_SEQUENCE_HEADER:
            if (payload_len < 1U) return false;
            /* seq_profile(3) still_picture(1) reduced_still_picture_header(1) ... */
            if ((buf[payload_pos] & 0x08U) != 0U) return false; /* reduced still picture is always shown */
            seen_seq = true;
            break;
        case IRIS_AV1_OBU_FRAME_HEADER:
        case IRIS_AV1_OBU_FRAME: {
            if (!seen_seq) return false;     /* cannot trust reduced_still_picture_header state */
            if (payload_len < 1U) return false;
            frame_obus++;
            if (frame_obus > 1U) return false; /* ambiguous / non-conformant multiple frame OBUs */
            uint8_t fh = buf[payload_pos];
            /* AV1 uncompressed_header (non-reduced): show_existing_frame(1), frame_type(2), show_frame(1). */
            uint32_t show_existing = ((uint32_t)fh >> 7) & 1U;
            uint32_t show_frame    = ((uint32_t)fh >> 4) & 1U;
            if (show_existing != 0U) return false; /* show_existing_frame emits a visible frame */
            if (show_frame != 0U) return false;    /* visible frame in this packet */
            seen_invisible = true;
            break;
        }
        case IRIS_AV1_OBU_TEMPORAL_DELIMITER:
        case IRIS_AV1_OBU_TILE_GROUP:
        case IRIS_AV1_OBU_METADATA:
        case IRIS_AV1_OBU_REDUNDANT_FRAME_HEADER:
        case IRIS_AV1_OBU_TILE_LIST:
        case IRIS_AV1_OBU_PADDING:
            break;                           /* non-frame OBU: skip using parsed size */
        default:
            return false;                    /* reserved / unknown OBU: never guess */
        }
    }
    return seen_seq && seen_invisible && frame_obus == 1U;
}