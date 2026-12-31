/*
 * test_bt_ring_host.c - Host ASan+UBSan unit tests for QcomBt7850 v2.2.5.1:
 *   1. HCI H4 framing boundaries (EVT / ACL / SCO / CMD / ISO, zero-payload, noise/wake, oversize)
 *   2. ACL ring wraparound, FIFO order, HighWater / PopCount accounting
 *   3. Overflow policy: drop-newest with head-frame integrity + RFR backpressure hysteresis
 *   4. SCO isolation: SCO frames are never mixed into the ACL ring/queue
 *   5. BTHX capability contract: v2.2.4.0 BthMini-accepted ScoSupportHCIBypass / MaxScoChannels=1
 *
 * Note: like the driver/BTHX ABI, a completed packet's PktBuf/Need contains the
 * HCI header+payload with the H4 indicator byte stripped (Type carries the indicator).
 *
 * Build/run (host):
 *   clang -Wall -Wextra -Werror -fsanitize=address,undefined -I src tests/test_bt_ring_host.c -o /tmp/t && /tmp/t
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "QcomBtRingPolicy.h"

typedef struct {
    uint8_t  type;
    uint32_t len;
    uint8_t  data[QCOMBT_MAX_PKT_BYTES];
} TEST_PKT;

static int feed_stream(QCOMBT_H4_PARSER *p, const uint8_t *bytes, size_t n,
                       TEST_PKT *out, int maxOut, int *wakes, int *drops, int *ignored)
{
    int count = 0;
    for (size_t i = 0; i < n; i++) {
        QCOMBT_H4_FEED_RESULT r = qcombt_h4_feed(p, bytes[i]);
        if (r == QCOMBT_H4_FEED_PACKET) {
            assert(count < maxOut);
            out[count].type = p->PktType;
            out[count].len = p->Need;
            assert(p->Need <= QCOMBT_MAX_PKT_BYTES);
            for (uint32_t j = 0; j < p->Need; j++) {
                out[count].data[j] = p->PktBuf[j];
            }
            count++;
        } else if (r == QCOMBT_H4_FEED_WAKE) {
            if (wakes) (*wakes)++;
        } else if (r == QCOMBT_H4_FEED_DROP) {
            if (drops) (*drops)++;
        } else if (r == QCOMBT_H4_FEED_IGNORED) {
            if (ignored) (*ignored)++;
        }
    }
    return count;
}

/* Feed a full H4 wire frame byte by byte (wire[0] = indicator); packet completes on the last byte.
 * PktBuf must contain wire[1..n-1] and Need must equal n-1 (H4 indicator stripped, BTHX layout). */
static void expect_single_packet(QCOMBT_H4_PARSER *p, const uint8_t *wire, size_t n, uint8_t type)
{
    assert(n >= 2U);
    assert(wire[0] == type);
    qcombt_h4_reset(p);
    for (size_t i = 0; i < n; i++) {
        QCOMBT_H4_FEED_RESULT r = qcombt_h4_feed(p, wire[i]);
        if (i + 1U < n) {
            assert(r == QCOMBT_H4_FEED_NONE);
        } else {
            assert(r == QCOMBT_H4_FEED_PACKET);
        }
    }
    assert(p->PktType == type);
    assert(p->Need == (uint32_t)(n - 1U));
    assert(p->State == QCOMBT_H4_STATE_IDLE);
    assert(p->Got == 0U);
    for (uint32_t i = 0; i < p->Need; i++) {
        assert(p->PktBuf[i] == wire[i + 1U]);
    }
    /* Parser must be ready for a fresh frame immediately after completion. */
    assert(qcombt_h4_feed(p, 0x04U) == QCOMBT_H4_FEED_NONE);
    assert(p->State == QCOMBT_H4_STATE_HDR);
    assert(p->PktType == QCOMBT_H4_EVT);
    qcombt_h4_reset(p);
}

static void test_h4_event_boundaries(void)
{
    QCOMBT_H4_PARSER parser;
    qcombt_h4_init(&parser);

    /* HCI_Reset Command Complete wire frame: 04 0E 04 01 03 0C 00 -> Data = 0E 04 01 03 0C 00 (6 B). */
    const uint8_t evtCC[7] = { 0x04U, 0x0EU, 0x04U, 0x01U, 0x03U, 0x0CU, 0x00U };
    expect_single_packet(&parser, evtCC, sizeof(evtCC), QCOMBT_H4_EVT);

    /* Event with zero payload: 04 FF 00 -> completes at 2-byte HCI header boundary (Data = FF 00). */
    const uint8_t evtZero[3] = { 0x04U, 0xFFU, 0x00U };
    expect_single_packet(&parser, evtZero, sizeof(evtZero), QCOMBT_H4_EVT);

    /* Max event payload: 1 indicator + 2 header + 255 payload = 258 wire bytes, Need = 257. */
    uint8_t evtMax[258];
    evtMax[0] = 0x04U;
    evtMax[1] = 0xFFU;
    evtMax[2] = 0xFFU; /* plen = 255 */
    for (uint32_t i = 3U; i < sizeof(evtMax); i++) evtMax[i] = (uint8_t)(i - 3U);
    expect_single_packet(&parser, evtMax, sizeof(evtMax), QCOMBT_H4_EVT);
}

static void test_h4_acl_boundaries(void)
{
    QCOMBT_H4_PARSER parser;
    qcombt_h4_init(&parser);

    /* ACL wire frame: 02 | handle/flags 01 20 | dlen 04 00 | payload AA BB CC DD -> Need = 8. */
    const uint8_t acl[9] = { 0x02U, 0x01U, 0x20U, 0x04U, 0x00U, 0xAAU, 0xBBU, 0xCCU, 0xDDU };
    expect_single_packet(&parser, acl, sizeof(acl), QCOMBT_H4_ACL);

    /* ACL zero-length payload completes at the 4-byte HCI header boundary (Data = 01 20 00 00). */
    const uint8_t aclZero[5] = { 0x02U, 0x01U, 0x20U, 0x00U, 0x00U };
    expect_single_packet(&parser, aclZero, sizeof(aclZero), QCOMBT_H4_ACL);

    /* Payload bytes that look like H4 indicators/noise/wake must stay inside the body. */
    const uint8_t aclTricky[13] = {
        0x02U, 0x01U, 0x20U, 0x08U, 0x00U,
        0x04U, 0xFDU, 0xFCU, 0xFEU, 0x03U, 0x02U, 0x01U, 0x05U
    };
    TEST_PKT pkt;
    int wakes = 0, drops = 0, ignored = 0;
    qcombt_h4_reset(&parser);
    int n = feed_stream(&parser, aclTricky, sizeof(aclTricky), &pkt, 1, &wakes, &drops, &ignored);
    assert(n == 1);
    assert(pkt.type == QCOMBT_H4_ACL && pkt.len == 12U);
    assert(wakes == 0 && drops == 0 && ignored == 0);
    for (uint32_t i = 0; i < 12U; i++) assert(pkt.data[i] == aclTricky[i + 1U]);
}

static void test_h4_sco_boundaries(void)
{
    QCOMBT_H4_PARSER parser;
    qcombt_h4_init(&parser);

    /* SCO wire frame: 03 | handle 01 00 | dlen 03 | payload 11 22 33 -> Data need = 6. */
    const uint8_t sco[7] = { 0x03U, 0x01U, 0x00U, 0x03U, 0x11U, 0x22U, 0x33U };
    expect_single_packet(&parser, sco, sizeof(sco), QCOMBT_H4_SCO);

    /* SCO zero payload completes at the 3-byte HCI header boundary (Data = 01 00 00). */
    const uint8_t scoZero[4] = { 0x03U, 0x01U, 0x00U, 0x00U };
    expect_single_packet(&parser, scoZero, sizeof(scoZero), QCOMBT_H4_SCO);

    /* SCO max 8-bit payload: 1 indicator + 3 header + 255 payload = 259 wire bytes, Need = 258. */
    uint8_t scoMax[259];
    scoMax[0] = 0x03U;
    scoMax[1] = 0x01U;
    scoMax[2] = 0x00U;
    scoMax[3] = 0xFFU;
    for (uint32_t i = 4U; i < sizeof(scoMax); i++) scoMax[i] = (uint8_t)(i * 3U);
    expect_single_packet(&parser, scoMax, sizeof(scoMax), QCOMBT_H4_SCO);
}

static void test_h4_stream_wake_and_resync(void)
{
    QCOMBT_H4_PARSER parser;
    qcombt_h4_init(&parser);

    const uint8_t evt1[3] = { 0x04U, 0x0EU, 0x00U };
    const uint8_t acl1[9] = { 0x02U, 0x01U, 0x20U, 0x04U, 0x00U, 0x10U, 0x11U, 0x12U, 0x13U };
    const uint8_t sco1[5] = { 0x03U, 0x01U, 0x00U, 0x01U, 0x77U };
    const uint8_t evt2[4] = { 0x04U, 0x05U, 0x01U, 0x42U };
    const uint8_t noise[5] = { 0xFCU, 0xFEU, 0x00U, 0x99U, 0xFDU };

    uint8_t stream[sizeof(evt1) + sizeof(noise) + sizeof(acl1) + sizeof(sco1) + sizeof(noise) + sizeof(evt2)];
    size_t off = 0;
    memcpy(stream + off, evt1, sizeof(evt1)); off += sizeof(evt1);
    memcpy(stream + off, noise, sizeof(noise)); off += sizeof(noise);
    memcpy(stream + off, acl1, sizeof(acl1)); off += sizeof(acl1);
    memcpy(stream + off, sco1, sizeof(sco1)); off += sizeof(sco1);
    memcpy(stream + off, noise, sizeof(noise)); off += sizeof(noise);
    memcpy(stream + off, evt2, sizeof(evt2)); off += sizeof(evt2);
    assert(off == sizeof(stream));

    TEST_PKT pkts[4];
    memset(pkts, 0, sizeof(pkts));
    int wakes = 0, drops = 0, ignored = 0;
    int n = feed_stream(&parser, stream, sizeof(stream), pkts, 4, &wakes, &drops, &ignored);
    assert(n == 4);
    assert(wakes == 2);
    assert(drops == 0);
    assert(ignored == 8); /* 2 noise blocks * (0xFC + 0xFE + 0x00 + 0x99) */

    assert(pkts[0].type == QCOMBT_H4_EVT && pkts[0].len == 2U);
    assert(pkts[1].type == QCOMBT_H4_ACL && pkts[1].len == 8U);
    assert(pkts[2].type == QCOMBT_H4_SCO && pkts[2].len == 4U);
    assert(pkts[3].type == QCOMBT_H4_EVT && pkts[3].len == 3U);
    for (uint32_t i = 0; i < pkts[0].len; i++) assert(pkts[0].data[i] == evt1[i + 1U]);
    for (uint32_t i = 0; i < pkts[1].len; i++) assert(pkts[1].data[i] == acl1[i + 1U]);
    for (uint32_t i = 0; i < pkts[2].len; i++) assert(pkts[2].data[i] == sco1[i + 1U]);
    for (uint32_t i = 0; i < pkts[3].len; i++) assert(pkts[3].data[i] == evt2[i + 1U]);

    /* Mid-frame reset discards partial header cleanly, next frame parses normally. */
    assert(qcombt_h4_feed(&parser, 0x02U) == QCOMBT_H4_FEED_NONE);
    assert(qcombt_h4_feed(&parser, 0x01U) == QCOMBT_H4_FEED_NONE);
    assert(parser.State == QCOMBT_H4_STATE_HDR);
    qcombt_h4_reset(&parser);
    assert(parser.State == QCOMBT_H4_STATE_IDLE && parser.Got == 0U && parser.Need == 0U);
    TEST_PKT after;
    int n2 = feed_stream(&parser, acl1, sizeof(acl1), &after, 1, NULL, NULL, NULL);
    assert(n2 == 1 && after.type == QCOMBT_H4_ACL && after.len == 8U);
}

static void test_h4_oversize_and_other_types(void)
{
    QCOMBT_H4_PARSER parser;
    qcombt_h4_init(&parser);

    /* Max supported ACL: 1 indicator + 4-byte header + 1276 payload = 1281 wire bytes;
     * Data length = 1280 = QCOMBT_MAX_PKT_BYTES (exact cap). */
    uint8_t *maxAcl = (uint8_t *)malloc(1281U);
    assert(maxAcl != NULL);
    maxAcl[0] = 0x02U;
    maxAcl[1] = 0x01U;
    maxAcl[2] = 0x20U;
    maxAcl[3] = 0xFCU; /* 1276 = 0x04FC little endian */
    maxAcl[4] = 0x04U;
    for (uint32_t i = 5U; i < 1281U; i++) maxAcl[i] = (uint8_t)(i ^ 0x5AU);
    TEST_PKT pkt;
    int drops = 0, wakes = 0, ignored = 0;
    int n = feed_stream(&parser, maxAcl, 1281U, &pkt, 1, &wakes, &drops, &ignored);
    assert(n == 1 && pkt.type == QCOMBT_H4_ACL && pkt.len == 1280U);
    assert(drops == 0);
    for (uint32_t i = 0; i < 1280U; i++) assert(pkt.data[i] == maxAcl[i + 1U]);
    free(maxAcl);

    /* One byte over cap: dlen=1277 (4+1277=1281 > 1280) -> DROP at header, parser resyncs. */
    const uint8_t oversizeHdr[5] = { 0x02U, 0x01U, 0x20U, 0xFDU, 0x04U };
    qcombt_h4_reset(&parser);
    drops = 0;
    n = feed_stream(&parser, oversizeHdr, sizeof(oversizeHdr), &pkt, 1, &wakes, &drops, &ignored);
    assert(n == 0 && drops == 1);
    assert(parser.State == QCOMBT_H4_STATE_IDLE && parser.Got == 0U);

    /* After oversize drop, a normal packet still parses cleanly. */
    const uint8_t evt[3] = { 0x04U, 0x0EU, 0x00U };
    n = feed_stream(&parser, evt, sizeof(evt), &pkt, 1, &wakes, &drops, &ignored);
    assert(n == 1 && pkt.type == QCOMBT_H4_EVT && pkt.len == 2U);

    /* CMD (0x01) and ISO (0x05) boundaries. */
    const uint8_t cmd[4] = { 0x01U, 0x03U, 0x0CU, 0x00U };
    expect_single_packet(&parser, cmd, sizeof(cmd), QCOMBT_H4_CMD);
    const uint8_t iso[8] = { 0x05U, 0x01U, 0x00U, 0x03U, 0x00U, 0xAAU, 0xBBU, 0xCCU };
    expect_single_packet(&parser, iso, sizeof(iso), QCOMBT_H4_ISO);
}

static void fill_pattern(uint8_t *buf, uint32_t len, uint32_t tag)
{
    for (uint32_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)((tag * 31U + i) & 0xFFU);
    }
}

static void test_ring_wraparound(void)
{
    QCOMBT_PKT_SLOT *slots = (QCOMBT_PKT_SLOT *)calloc(4U, sizeof(QCOMBT_PKT_SLOT));
    assert(slots != NULL);
    QCOMBT_PKT_RING ring;
    assert(qcombt_ring_init(NULL, slots, 4U) == 0);
    assert(qcombt_ring_init(&ring, NULL, 4U) == 0);
    assert(qcombt_ring_init(&ring, slots, 0U) == 0);
    assert(qcombt_ring_init(&ring, slots, 4U) == 1);

    const uint32_t lens[6] = { 5U, 17U, 300U, 1280U, 9U, 64U };
    uint8_t buf[QCOMBT_MAX_PKT_BYTES];
    uint8_t out[QCOMBT_MAX_PKT_BYTES];

    for (uint32_t i = 0; i < 4U; i++) {
        uint32_t tag = i + 1U;
        buf[0] = (uint8_t)tag;
        fill_pattern(buf + 1, lens[i] - 1U, tag);
        assert(qcombt_ring_push_drop_newest(&ring, buf, lens[i]) == 1);
        assert(ring.Count == i + 1U);
        assert(ring.HighWater == i + 1U);
    }
    assert(ring.Head == 0U && ring.Tail == 0U); /* wrapped exactly once */
    assert(ring.PopCount == 0U);

    /* Pop 2, then push 2 more (tail wraps past slot 0/1). */
    for (uint32_t i = 0; i < 2U; i++) {
        uint32_t lenOut = 0U;
        assert(qcombt_ring_pop(&ring, out, sizeof(out), &lenOut) == 1);
        assert(lenOut == lens[i]);
        uint8_t exp[QCOMBT_MAX_PKT_BYTES];
        exp[0] = (uint8_t)(i + 1U);
        fill_pattern(exp + 1, lens[i] - 1U, i + 1U);
        for (uint32_t j = 0; j < lenOut; j++) assert(out[j] == exp[j]);
    }
    assert(ring.Count == 2U && ring.Head == 2U && ring.Tail == 0U);

    for (uint32_t i = 4U; i < 6U; i++) {
        uint32_t tag = i + 1U;
        buf[0] = (uint8_t)tag;
        fill_pattern(buf + 1, lens[i] - 1U, tag);
        assert(qcombt_ring_push_drop_newest(&ring, buf, lens[i]) == 1);
    }
    assert(ring.Count == 4U && ring.Head == 2U && ring.Tail == 2U);

    /* FIFO order across wrap: tags 3,4,5,6. */
    for (uint32_t i = 2U; i < 6U; i++) {
        uint32_t lenOut = 0U;
        assert(qcombt_ring_pop(&ring, out, sizeof(out), &lenOut) == 1);
        assert(lenOut == lens[i]);
        assert(out[0] == (uint8_t)(i + 1U));
        uint8_t exp[QCOMBT_MAX_PKT_BYTES];
        exp[0] = (uint8_t)(i + 1U);
        fill_pattern(exp + 1, lens[i] - 1U, i + 1U);
        for (uint32_t j = 0; j < lenOut; j++) assert(out[j] == exp[j]);
    }
    assert(ring.Count == 0U && ring.PopCount == 6U);
    {
        uint32_t lenOut = 0U;
        assert(qcombt_ring_pop(&ring, out, sizeof(out), &lenOut) == 0);
        assert(lenOut == 0U);
        assert(ring.PopCount == 6U);
    }

    /* Too-small output cap leaves queued frame untouched. */
    buf[0] = 0xABU;
    buf[1] = 0xCDU;
    assert(qcombt_ring_push_drop_newest(&ring, buf, 2U) == 1);
    assert(ring.Count == 1U && ring.Head == 2U && ring.Tail == 3U);
    {
        uint32_t lenOut = 0U;
        assert(qcombt_ring_pop(&ring, out, 1U, &lenOut) == 0);
        assert(ring.Count == 1U && ring.Head == 2U && ring.Tail == 3U);
        assert(qcombt_ring_pop(&ring, out, sizeof(out), &lenOut) == 1);
        assert(lenOut == 2U && out[0] == 0xABU && out[1] == 0xCDU);
    }

    /* Oversized / invalid pushes rejected without touching ring. */
    assert(qcombt_ring_push_drop_newest(&ring, buf, QCOMBT_MAX_PKT_BYTES + 1U) == 0);
    assert(qcombt_ring_push_drop_newest(&ring, NULL, 4U) == 0);
    assert(ring.Count == 0U);
    assert(qcombt_ring_push_drop_newest(NULL, buf, 4U) == 0);

    /* Flush preserves stats; reset_stats clears them. */
    fill_pattern(buf, 10U, 1U);
    assert(qcombt_ring_push_drop_newest(&ring, buf, 10U) == 1);
    assert(qcombt_ring_push_drop_newest(&ring, buf, 10U) == 1);
    qcombt_ring_flush(&ring);
    assert(ring.Count == 0U && ring.Head == 0U && ring.Tail == 0U);
    assert(ring.HighWater == 4U);
    qcombt_ring_reset_stats(&ring);
    assert(ring.HighWater == 0U && ring.PopCount == 0U);
    qcombt_ring_flush(NULL);
    qcombt_ring_reset_stats(NULL);

    free(slots);
}

static void test_ring_overflow_drop_newest_head_integrity(void)
{
    /* Production sizing sanity. */
    assert(QCOMBT_ACL_RING_SLOTS == 256U);
    assert(QCOMBT_ACL_RING_HIGH_WM == 192U);
    assert(QCOMBT_ACL_RING_LOW_WM == 128U);
    assert(QCOMBT_ACL_RING_LOW_WM < QCOMBT_ACL_RING_HIGH_WM);
    assert(QCOMBT_ACL_RING_HIGH_WM < QCOMBT_ACL_RING_SLOTS);

    QCOMBT_PKT_SLOT *slots = (QCOMBT_PKT_SLOT *)calloc(QCOMBT_ACL_RING_SLOTS, sizeof(QCOMBT_PKT_SLOT));
    assert(slots != NULL);
    QCOMBT_PKT_RING ring;
    assert(qcombt_ring_init(&ring, slots, QCOMBT_ACL_RING_SLOTS) == 1);

    uint16_t expLen[QCOMBT_ACL_RING_SLOTS];
    uint8_t buf[QCOMBT_MAX_PKT_BYTES];
    uint8_t out[QCOMBT_MAX_PKT_BYTES];

    for (uint32_t i = 0; i < QCOMBT_ACL_RING_SLOTS; i++) {
        uint32_t len = 5U + (i % 64U);
        expLen[i] = (uint16_t)len;
        /* 4-byte ACL header (handle + dlen) carries sequence/length for verification. */
        buf[0] = (uint8_t)(i & 0xFFU);
        buf[1] = 0x20U;
        buf[2] = (uint8_t)((len - 4U) & 0xFFU);
        buf[3] = 0x00U;
        fill_pattern(buf + 4, len - 4U, i);
        assert(qcombt_ring_push_drop_newest(&ring, buf, len) == 1);
        assert(ring.Count == i + 1U);
        assert(ring.HighWater == i + 1U);
    }
    assert(ring.Count == QCOMBT_ACL_RING_SLOTS);
    assert(ring.Head == 0U && ring.Tail == 0U);
    assert(ring.HighWater == QCOMBT_ACL_RING_SLOTS);

    /* Ring full: newest packets are rejected (never oldest), head pointer cannot move. */
    for (uint32_t k = 0; k < 16U; k++) {
        uint32_t len = 32U;
        buf[0] = 0xEEU;
        buf[1] = 0x20U;
        buf[2] = (uint8_t)k;
        buf[3] = 0xFFU; /* marker that must never appear in queued frames */
        fill_pattern(buf + 4, len - 4U, 0x1000U + k);
        assert(qcombt_ring_push_drop_newest(&ring, buf, len) == 0);
        assert(ring.Count == QCOMBT_ACL_RING_SLOTS);
        assert(ring.Head == 0U && ring.Tail == 0U);
        assert(ring.HighWater == QCOMBT_ACL_RING_SLOTS);
    }

    /* Every queued frame (especially head frame 0) must be byte-for-byte intact and in FIFO order. */
    for (uint32_t i = 0; i < QCOMBT_ACL_RING_SLOTS; i++) {
        uint32_t lenOut = 0U;
        assert(qcombt_ring_pop(&ring, out, sizeof(out), &lenOut) == 1);
        assert(lenOut == expLen[i]);
        assert(out[0] == (uint8_t)(i & 0xFFU));
        assert(out[1] == 0x20U);
        assert(out[2] == (uint8_t)((expLen[i] - 4U) & 0xFFU));
        assert(out[3] == 0x00U);
        uint8_t expPayload[64];
        fill_pattern(expPayload, (uint32_t)expLen[i] - 4U, i);
        for (uint32_t j = 0; j < (uint32_t)expLen[i] - 4U; j++) assert(out[4U + j] == expPayload[j]);
    }
    assert(ring.Count == 0U);
    assert(ring.PopCount == QCOMBT_ACL_RING_SLOTS);
    assert(ring.HighWater == QCOMBT_ACL_RING_SLOTS);

    /* Ring is reusable after draining. */
    buf[0] = 0xAAU; buf[1] = 0xBBU; buf[2] = 0xCCU; buf[3] = 0xDDU;
    assert(qcombt_ring_push_drop_newest(&ring, buf, 4U) == 1);
    uint32_t lenOut = 0U;
    assert(qcombt_ring_pop(&ring, out, sizeof(out), &lenOut) == 1);
    assert(lenOut == 4U && out[0] == 0xAAU && out[3] == 0xDDU);
    assert(ring.PopCount == QCOMBT_ACL_RING_SLOTS + 1U);

    free(slots);
}

static void test_backpressure_hysteresis(void)
{
    const uint32_t hi = QCOMBT_ACL_RING_HIGH_WM;
    const uint32_t lo = QCOMBT_ACL_RING_LOW_WM;
    assert(qcombt_ring_backpressure(0, 0U, hi, lo) == 0);
    assert(qcombt_ring_backpressure(0, hi - 1U, hi, lo) == 0);
    assert(qcombt_ring_backpressure(0, hi, hi, lo) == 1);
    assert(qcombt_ring_backpressure(0, hi + 1U, hi, lo) == 1);
    assert(qcombt_ring_backpressure(1, hi - 1U, hi, lo) == 1);
    assert(qcombt_ring_backpressure(1, hi, hi, lo) == 1);
    assert(qcombt_ring_backpressure(1, lo + 1U, hi, lo) == 1);
    assert(qcombt_ring_backpressure(1, lo, hi, lo) == 0);
    assert(qcombt_ring_backpressure(1, lo - 1U, hi, lo) == 0);
    assert(qcombt_ring_backpressure(0, lo, hi, lo) == 0);
}

static void test_sco_never_mixed_into_acl_ring(void)
{
    /* Simulated driver dispatch: EVT/ACL queued, SCO consumed and counted, ACL ring only ACL. */
    const uint32_t cap = 8U;
    QCOMBT_PKT_SLOT *slots = (QCOMBT_PKT_SLOT *)calloc(cap, sizeof(QCOMBT_PKT_SLOT));
    assert(slots != NULL);
    QCOMBT_PKT_RING aclRing;
    assert(qcombt_ring_init(&aclRing, slots, cap) == 1);

    const uint8_t evt1[3] = { 0x04U, 0x0EU, 0x00U };
    const uint8_t acl1[11] = { 0x02U, 0x01U, 0x20U, 0x06U, 0x00U, 0xAAU, 0xA1U, 0xA2U, 0xA3U, 0xA4U, 0xA5U };
    const uint8_t sco1[6] = { 0x03U, 0x01U, 0x00U, 0x02U, 0x55U, 0x66U };
    const uint8_t acl2[13] = { 0x02U, 0x02U, 0x20U, 0x08U, 0x00U, 0xBBU, 0xB1U, 0xB2U, 0xB3U, 0xB4U, 0xB5U, 0xB6U, 0xB7U };
    const uint8_t sco2[5] = { 0x03U, 0x02U, 0x00U, 0x01U, 0x77U };
    const uint8_t evt2[3] = { 0x04U, 0x05U, 0x00U };

    uint8_t stream[sizeof(evt1) + sizeof(acl1) + sizeof(sco1) + sizeof(acl2) + sizeof(sco2) + sizeof(evt2)];
    size_t off = 0;
    memcpy(stream + off, evt1, sizeof(evt1)); off += sizeof(evt1);
    memcpy(stream + off, acl1, sizeof(acl1)); off += sizeof(acl1);
    memcpy(stream + off, sco1, sizeof(sco1)); off += sizeof(sco1);
    memcpy(stream + off, acl2, sizeof(acl2)); off += sizeof(acl2);
    memcpy(stream + off, sco2, sizeof(sco2)); off += sizeof(sco2);
    memcpy(stream + off, evt2, sizeof(evt2)); off += sizeof(evt2);
    assert(off == sizeof(stream));

    QCOMBT_H4_PARSER parser;
    qcombt_h4_init(&parser);
    uint8_t evtSeen[4][16];
    uint32_t evtLen[4];
    uint32_t evtCount = 0U, scoDropped = 0U;

    for (size_t i = 0; i < sizeof(stream); i++) {
        QCOMBT_H4_FEED_RESULT r = qcombt_h4_feed(&parser, stream[i]);
        if (r != QCOMBT_H4_FEED_PACKET) continue;
        if (parser.PktType == QCOMBT_H4_EVT) {
            assert(evtCount < 4U && parser.Need <= sizeof(evtSeen[0]));
            evtLen[evtCount] = parser.Need;
            memcpy(evtSeen[evtCount], parser.PktBuf, parser.Need);
            evtCount++;
        } else if (parser.PktType == QCOMBT_H4_ACL) {
            assert(qcombt_ring_push_drop_newest(&aclRing, parser.PktBuf, parser.Need) == 1);
        } else if (parser.PktType == QCOMBT_H4_SCO) {
            scoDropped++; /* HCIBypass capability advertised, but SCO is discarded at boundary, never queued */
        }
    }

    assert(evtCount == 2U && scoDropped == 2U);
    assert(evtLen[0] == sizeof(evt1) - 1U && evtLen[1] == sizeof(evt2) - 1U);
    assert(aclRing.Count == 2U);

    uint8_t out[QCOMBT_MAX_PKT_BYTES];
    uint32_t lenOut = 0U;
    assert(qcombt_ring_pop(&aclRing, out, sizeof(out), &lenOut) == 1);
    assert(lenOut == sizeof(acl1) - 1U && out[0] == 0x01U && out[1] == 0x20U);
    for (uint32_t j = 0; j < lenOut; j++) assert(out[j] == acl1[j + 1U]);
    assert(qcombt_ring_pop(&aclRing, out, sizeof(out), &lenOut) == 1);
    assert(lenOut == sizeof(acl2) - 1U && out[0] == 0x02U && out[1] == 0x20U);
    for (uint32_t j = 0; j < lenOut; j++) assert(out[j] == acl2[j + 1U]);
    assert(aclRing.Count == 0U);

    free(slots);
}

static void test_bthx_capability_contract(void)
{
    /* Regression guard for the v2.2.5.0 live-silicon failure: BthMini.sys failed
     * ACPI\CAIH0007 start with ProblemCode=10 / STATUS_DEVICE_CONFIGURATION_ERROR
     * (0xC0000182) when the transport advertised ScoSupportNone (0) / MaxScoChannels=0.
     * v2.2.5.1 restores the exact v2.2.4.0 values while keeping the 256-slot ACL ring. */
    assert(QCOMBT_BTHX_MAX_ACL_TRANSFER_IN_SIZE == 1060U);
    assert(QCOMBT_BTHX_SCO_SUPPORT_HCIBYPASS == 2U);
    assert(QCOMBT_BTHX_SCO_SUPPORT_HCIBYPASS != 0U);
    assert(QCOMBT_BTHX_MAX_SCO_CHANNELS == 1U);
    assert(QCOMBT_BTHX_MAX_SCO_CHANNELS > 0U);
    assert(QCOMBT_ACL_RING_SLOTS == 256U);
}

int main(void)
{
    test_h4_event_boundaries();
    test_h4_acl_boundaries();
    test_h4_sco_boundaries();
    test_h4_stream_wake_and_resync();
    test_h4_oversize_and_other_types();
    test_ring_wraparound();
    test_ring_overflow_drop_newest_head_integrity();
    test_backpressure_hysteresis();
    test_sco_never_mixed_into_acl_ring();
    test_bthx_capability_contract();
    printf("PASS: test_bt_ring_host (all assertions passed)\n");
    return 0;
}