/*
 * QcomBtRingPolicy.h - Pure-C HCI H4 framing state machine, ACL packet ring &
 * backpressure policy for QcomBt7850. Host unit-testable (zero WDM dependencies).
 */
#ifndef QCOMBT_RING_POLICY_H
#define QCOMBT_RING_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* HCI H4 packet indicator bytes (Bluetooth Core Spec Vol 4 Part B). */
#define QCOMBT_H4_CMD 0x01U
#define QCOMBT_H4_ACL 0x02U
#define QCOMBT_H4_SCO 0x03U
#define QCOMBT_H4_EVT 0x04U
#define QCOMBT_H4_ISO 0x05U

/* ACL ring: 256 slots (2x the legacy 128-slot ring) with 75%/50% hysteresis
 * backpressure thresholds (~320 KiB non-paged in QCOMBT7850_EXT). */
#define QCOMBT_ACL_RING_SLOTS   256U
#define QCOMBT_ACL_RING_HIGH_WM 192U
#define QCOMBT_ACL_RING_LOW_WM  128U
#define QCOMBT_EVT_RING_SLOTS   128U
#define QCOMBT_MAX_PKT_BYTES    1280U

/* BTHX transport capability contract (exact v2.2.4.0 values accepted by BthMini.sys):
 * BthMini fails start with STATUS_DEVICE_CONFIGURATION_ERROR (0xC0000182) if the
 * transport advertises ScoSupportNone (0) / MaxScoChannels=0. */
#define QCOMBT_BTHX_MAX_ACL_TRANSFER_IN_SIZE 1060U
#define QCOMBT_BTHX_SCO_SUPPORT_HCIBYPASS    2U
#define QCOMBT_BTHX_MAX_SCO_CHANNELS         1U

typedef struct _QCOMBT_PKT_SLOT {
    uint16_t Len;
    uint8_t  Data[QCOMBT_MAX_PKT_BYTES];
} QCOMBT_PKT_SLOT;

typedef struct _QCOMBT_PKT_RING {
    QCOMBT_PKT_SLOT *Slots;
    uint32_t Capacity;
    uint32_t Head;
    uint32_t Tail;
    uint32_t Count;
    uint32_t HighWater;
    uint32_t PopCount;
} QCOMBT_PKT_RING;

static inline int qcombt_ring_init(QCOMBT_PKT_RING *r, QCOMBT_PKT_SLOT *slots, uint32_t capacity)
{
    if (!r || !slots || capacity == 0U) {
        return 0;
    }
    r->Slots = slots;
    r->Capacity = capacity;
    r->Head = 0U;
    r->Tail = 0U;
    r->Count = 0U;
    r->HighWater = 0U;
    r->PopCount = 0U;
    return 1;
}

static inline void qcombt_ring_flush(QCOMBT_PKT_RING *r)
{
    if (!r) return;
    r->Head = 0U;
    r->Tail = 0U;
    r->Count = 0U;
}

static inline void qcombt_ring_reset_stats(QCOMBT_PKT_RING *r)
{
    if (!r) return;
    r->HighWater = 0U;
    r->PopCount = 0U;
}

/* Queue a packet; when full, drop the incoming (newest) packet and leave every
 * already-queued slot (including the head frame) completely untouched. */
static inline int qcombt_ring_push_drop_newest(QCOMBT_PKT_RING *r, const uint8_t *data, uint32_t len)
{
    if (!r || !r->Slots || r->Capacity == 0U || !data || len > QCOMBT_MAX_PKT_BYTES) {
        return 0;
    }
    if (r->Count >= r->Capacity) {
        return 0;
    }
    QCOMBT_PKT_SLOT *s = &r->Slots[r->Tail];
    s->Len = (uint16_t)len;
    for (uint32_t i = 0U; i < len; i++) {
        s->Data[i] = data[i];
    }
    r->Tail = (r->Tail + 1U) % r->Capacity;
    r->Count++;
    if (r->Count > r->HighWater) {
        r->HighWater = r->Count;
    }
    return 1;
}

static inline int qcombt_ring_pop(QCOMBT_PKT_RING *r, uint8_t *out, uint32_t cap, uint32_t *lenOut)
{
    if (!r || !r->Slots || r->Capacity == 0U || r->Count == 0U || !out || !lenOut) {
        return 0;
    }
    const QCOMBT_PKT_SLOT *s = &r->Slots[r->Head];
    if ((uint32_t)s->Len > cap) {
        return 0;
    }
    for (uint32_t i = 0U; i < (uint32_t)s->Len; i++) {
        out[i] = s->Data[i];
    }
    *lenOut = (uint32_t)s->Len;
    r->Head = (r->Head + 1U) % r->Capacity;
    r->Count--;
    r->PopCount++;
    return 1;
}

/* Hysteresis: assert at/above high watermark, release at/below low watermark. */
static inline int qcombt_ring_backpressure(int active, uint32_t count, uint32_t high_wm, uint32_t low_wm)
{
    if (!active) {
        return count >= high_wm ? 1 : 0;
    }
    return count <= low_wm ? 0 : 1;
}

/* ============================================================================
 * HCI H4 packet stream framing state machine
 * ============================================================================ */
#define QCOMBT_H4_STATE_IDLE 0U
#define QCOMBT_H4_STATE_HDR  1U
#define QCOMBT_H4_STATE_BODY 2U

typedef enum _QCOMBT_H4_FEED_RESULT {
    QCOMBT_H4_FEED_NONE = 0,     /* byte consumed, frame still in progress */
    QCOMBT_H4_FEED_PACKET = 1,   /* complete packet in PktBuf: HCI header+payload without H4
                                    indicator (len = Need, type = PktType), matching BTHX layout */
    QCOMBT_H4_FEED_WAKE = 2,     /* 0xFD wake indicator (host must ACK 0xFC) */
    QCOMBT_H4_FEED_IGNORED = 3,  /* 0xFC/0xFE noise or unknown indicator ignored in IDLE */
    QCOMBT_H4_FEED_DROP = 4      /* oversized/malformed header dropped, parser resynced to IDLE */
} QCOMBT_H4_FEED_RESULT;

typedef struct _QCOMBT_H4_PARSER {
    uint32_t State;
    uint8_t  PktType;
    uint32_t Got;
    uint32_t Need;
    uint8_t  PktBuf[QCOMBT_MAX_PKT_BYTES];
} QCOMBT_H4_PARSER;

static inline void qcombt_h4_init(QCOMBT_H4_PARSER *p)
{
    if (!p) return;
    p->State = QCOMBT_H4_STATE_IDLE;
    p->PktType = 0U;
    p->Got = 0U;
    p->Need = 0U;
}

static inline void qcombt_h4_reset(QCOMBT_H4_PARSER *p)
{
    qcombt_h4_init(p);
}

static inline QCOMBT_H4_FEED_RESULT qcombt_h4_feed(QCOMBT_H4_PARSER *p, uint8_t ch)
{
    if (!p) return QCOMBT_H4_FEED_NONE;

    if (p->State == QCOMBT_H4_STATE_IDLE) {
        if (ch == 0xFDU) return QCOMBT_H4_FEED_WAKE;
        if (ch == 0xFCU || ch == 0xFEU) return QCOMBT_H4_FEED_IGNORED;
        uint32_t hdrLen;
        switch (ch) {
        case QCOMBT_H4_CMD: hdrLen = 3U; break;
        case QCOMBT_H4_ACL: hdrLen = 4U; break;
        case QCOMBT_H4_SCO: hdrLen = 3U; break;
        case QCOMBT_H4_EVT: hdrLen = 2U; break;
        case QCOMBT_H4_ISO: hdrLen = 4U; break;
        default: return QCOMBT_H4_FEED_IGNORED;
        }
        p->PktType = ch;
        p->Got = 0U;
        p->Need = hdrLen;
        p->State = QCOMBT_H4_STATE_HDR;
        return QCOMBT_H4_FEED_NONE;
    }

    if (p->State == QCOMBT_H4_STATE_HDR) {
        if (p->Got >= QCOMBT_MAX_PKT_BYTES || p->Need > QCOMBT_MAX_PKT_BYTES) {
            qcombt_h4_reset(p);
            return QCOMBT_H4_FEED_DROP;
        }
        p->PktBuf[p->Got++] = ch;
        if (p->Got < p->Need) {
            return QCOMBT_H4_FEED_NONE;
        }
        uint32_t payload = 0U;
        switch (p->PktType) {
        case QCOMBT_H4_EVT: payload = p->PktBuf[1]; break;
        case QCOMBT_H4_CMD: payload = p->PktBuf[2]; break;
        case QCOMBT_H4_ACL: payload = (uint32_t)p->PktBuf[2] | ((uint32_t)p->PktBuf[3] << 8); break;
        case QCOMBT_H4_SCO: payload = p->PktBuf[2]; break;
        case QCOMBT_H4_ISO: payload = (uint32_t)p->PktBuf[2] | (((uint32_t)p->PktBuf[3] & 0x3FU) << 8); break;
        default: break;
        }
        uint32_t total = p->Need + payload;
        if (total > QCOMBT_MAX_PKT_BYTES) {
            qcombt_h4_reset(p);
            return QCOMBT_H4_FEED_DROP;
        }
        if (payload == 0U) {
            p->Need = total;
            p->State = QCOMBT_H4_STATE_IDLE;
            p->Got = 0U;
            return QCOMBT_H4_FEED_PACKET;
        }
        p->Need = total;
        p->State = QCOMBT_H4_STATE_BODY;
        return QCOMBT_H4_FEED_NONE;
    }

    if (p->State != QCOMBT_H4_STATE_BODY) {
        qcombt_h4_reset(p);
        return QCOMBT_H4_FEED_DROP;
    }
    if (p->Got < QCOMBT_MAX_PKT_BYTES) {
        p->PktBuf[p->Got] = ch;
    }
    p->Got++;
    if (p->Got >= p->Need) {
        p->State = QCOMBT_H4_STATE_IDLE;
        p->Got = 0U;
        return QCOMBT_H4_FEED_PACKET;
    }
    return QCOMBT_H4_FEED_NONE;
}

#ifdef __cplusplus
}
#endif

#endif /* QCOMBT_RING_POLICY_H */