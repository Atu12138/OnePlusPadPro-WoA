/*
 * test_win_iris_mft_host.c - Bulletproof ASan+UBSan offline verification suite for:
 *   1. iris_bitstream_norm.h (Annex-B passthrough, AVCC/HVCC 4-byte length -> Annex-B,
 *      multi-NAL frames, VP9/AV1 passthrough, truncated/overflow/zero-len fuzzing).
 *   2. WinQcomIrisMft.c COM IMFTransform state machine (QI/AddRef/Release, StreamLimits,
 *      type negotiation for H.264/HEVC/VP9/AV1 -> NV12/P010, invalid type rejection,
 *      ProcessInput -> mock \\.\WinQcomIris IOCTL decode -> ProcessOutput NV12 pixel check,
 *      Flush/Drain/EOS lifecycle, and malformed input handling).
 */
#define WIN_IRIS_MFT_HOST_TEST 1
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "../mft/WinQcomIrisMft.c"
#include "../kmd/iris_av1_invisible.h"
#include "../tools/test_av1_320x240.h"

/* ---- Mock \\.\WinQcomIris Kernel Driver Backend ---- */
static int g_mock_open_cnt = 0;
static int g_mock_close_cnt = 0;
static int g_mock_sessions_opened = 0;
static int g_mock_sessions_closed = 0;
static int g_mock_frames_decoded = 0;
static int g_mock_flushes = 0;
static int g_mock_drains = 0;
static uint32_t g_mock_last_codec = 99;
static int      g_mock_return_p010 = 0;
static uint32_t g_mock_crop_w = 128U;
static uint32_t g_mock_crop_h = 128U;
static int      g_mock_drain_queue = 0;
static int      g_mock_cpu_pending = 0; /* KMD kept a decoded frame in FIFO because IOCTL buffer was too small */
static uint32_t g_mock_cpu_pend_stride = 0, g_mock_cpu_pend_oh = 0, g_mock_cpu_pend_cw = 0, g_mock_cpu_pend_ch = 0;
static int      g_mock_cpu_pend_p010 = 0;
static uint64_t g_mock_cpu_pend_ts = 0;
static uint32_t g_mock_cpu_pend_frames = 0;
static int      g_mock_need_more_input = 0;
static int      g_mock_fail_open_session = 0;
static uint8_t g_mock_last_in[256];
static uint32_t g_mock_last_in_len = 0;

/* ---- D3D11 Zero-Copy GPU ring mock (Adreno KMT escape + ATTACH + DECODE_ZC) ---- */
#define MOCK_ZC_MAX_GEMS 128
typedef struct { int in_use; uint32_t handle; size_t size; uint8_t *mem; } MockZcGem;
static MockZcGem g_zc_gems[MOCK_ZC_MAX_GEMS];
static uint32_t g_zc_next_handle = 0x100U;
static int g_zc_gem_live = 0, g_zc_kmt_open_cnt = 0, g_zc_kmt_close_cnt = 0;
static int g_mock_zc_attach_calls = 0, g_mock_zc_attaches = 0, g_mock_zc_frames = 0;
static int g_mock_zc_fail_attach = 0;
static uint32_t g_mock_zc_min_bufs = 3U;
static int g_mock_zc_fail_gem_at = 0, g_mock_zc_gem_new_calls = 0;
/* Per-session ring state models concurrent KMD sessions (multi-tab Edge). In legacy single-session mode
 * OPEN always returns handle 1 so existing single-tab test assertions stay unchanged. */
#define MOCK_ZC_MAX_SESS 16
typedef struct {
    int attached;
    uint32_t buf_count, handles[IRIS_ZC_MAX_BUFS], held_mask, next_idx;
    /* KMD queues the first bitstream BEFORE returning NEED_BUFS: mock models that queued input so the
     * MFT's in_bytes=0 pull path can be verified (and duplicate input submissions detected). */
    int queued;
    uint64_t queued_ts;
} MockZcSess;
static MockZcSess g_mock_zc_sess[MOCK_ZC_MAX_SESS];
static int g_mock_multi_sess = 0;
static uint32_t g_mock_next_handle = 0;
static int g_mock_zc_inputs_submitted = 0;
static int g_mock_zc_pulls = 0;
static uint32_t g_mock_last_open_flags = 0xFFFFFFFFU;
static MockZcSess *mock_zc_sess(uint32_t handle) { return &g_mock_zc_sess[handle % MOCK_ZC_MAX_SESS]; }

static MockZcGem *mock_zc_find(uint32_t handle) {
    for (int i = 0; i < MOCK_ZC_MAX_GEMS; i++)
        if (g_zc_gems[i].in_use && g_zc_gems[i].handle == handle) return &g_zc_gems[i];
    return NULL;
}
static int mock_zc_kmt_open_fn(uint32_t low, int32_t high, uint32_t *out) {
    (void)low; (void)high; g_zc_kmt_open_cnt++; *out = 0xA740U; return 1;
}
static void mock_zc_kmt_close_fn(uint32_t h) { if (h == 0xA740U) g_zc_kmt_close_cnt++; }
static int mock_zc_gem_new_fn(uint64_t size, uint32_t *out) {
    g_mock_zc_gem_new_calls++;
    if (g_mock_zc_fail_gem_at > 0 && g_mock_zc_gem_new_calls >= g_mock_zc_fail_gem_at) return 0;
    for (int i = 0; i < MOCK_ZC_MAX_GEMS; i++) {
        if (!g_zc_gems[i].in_use) {
            uint8_t *mem = (uint8_t *)calloc(1, (size_t)size);
            if (!mem) return 0;
            g_zc_gems[i].in_use = 1;
            g_zc_gems[i].handle = g_zc_next_handle++;
            g_zc_gems[i].size   = (size_t)size;
            g_zc_gems[i].mem    = mem;
            g_zc_gem_live++;
            *out = g_zc_gems[i].handle;
            return 1;
        }
    }
    return 0;
}
static int mock_zc_gem_mmap_fn(uint32_t handle, uint64_t size, void **out_va) {
    MockZcGem *g = mock_zc_find(handle);
    if (!g || size > g->size) return 0;
    *out_va = g->mem;
    return 1;
}
static void mock_zc_gem_munmap_fn(uint32_t handle, void *va) { (void)handle; (void)va; }
static void mock_zc_gem_close_fn(uint32_t handle) {
    MockZcGem *g = mock_zc_find(handle);
    if (g) { free(g->mem); memset(g, 0, sizeof(*g)); g_zc_gem_live--; }
}
static int mock_zc_luid_from_mgr_fn(QcomMfDxgiDeviceManager *mgr, uint32_t *low, int32_t *high) {
    (void)mgr; *low = 0x1234U; *high = 0; return 1;
}
static int mock_zc_luid_from_device_fn(QcomD3d11Device *dev, uint32_t *low, int32_t *high) {
    (void)dev; *low = 0x1234U; *high = 0; return 1;
}
static const QcomIrisZcHostHooks g_zc_hooks = {
    mock_zc_luid_from_mgr_fn, mock_zc_luid_from_device_fn,
    mock_zc_kmt_open_fn, mock_zc_kmt_close_fn,
    mock_zc_gem_new_fn, mock_zc_gem_mmap_fn, mock_zc_gem_munmap_fn, mock_zc_gem_close_fn
};
static void mock_zc_reset(void) {
    for (int i = 0; i < MOCK_ZC_MAX_GEMS; i++) {
        if (g_zc_gems[i].in_use) free(g_zc_gems[i].mem);
        memset(&g_zc_gems[i], 0, sizeof(g_zc_gems[i]));
    }
    g_zc_gem_live = 0; g_zc_kmt_open_cnt = 0; g_zc_kmt_close_cnt = 0;
    g_mock_zc_attach_calls = 0; g_mock_zc_attaches = 0; g_mock_zc_frames = 0;
    g_mock_zc_fail_attach = 0;
    g_mock_zc_min_bufs = 3U;
    g_mock_zc_fail_gem_at = 0; g_mock_zc_gem_new_calls = 0;
    memset(g_mock_zc_sess, 0, sizeof(g_mock_zc_sess));
    g_mock_multi_sess = 0; g_mock_next_handle = 0U;
    g_mock_zc_inputs_submitted = 0; g_mock_zc_pulls = 0;
    g_mock_cpu_pending = 0;
    g_mock_last_open_flags = 0xFFFFFFFFU;
}

HANDLE mock_iris_open(void) {
    g_mock_open_cnt++;
    return (HANDLE)(uintptr_t)0x1234;
}
void mock_iris_close(HANDLE h) {
    if (h == (HANDLE)(uintptr_t)0x1234) g_mock_close_cnt++;
}
BOOL mock_iris_ioctl(HANDLE h, DWORD code, void *inb, DWORD inl, void *outb, DWORD outl, DWORD *ret) {
    assert(h == (HANDLE)(uintptr_t)0x1234);
    if (ret) *ret = 0;
    if (code == IOCTL_IRIS_OPEN_SESSION) {
        if (g_mock_fail_open_session) return 0;
        assert(inl >= sizeof(WIN_IRIS_OPEN_REQ) && outl >= sizeof(WIN_IRIS_OPEN_RESP));
        WIN_IRIS_OPEN_REQ *req = (WIN_IRIS_OPEN_REQ *)inb;
        WIN_IRIS_OPEN_RESP *resp = (WIN_IRIS_OPEN_RESP *)outb;
        g_mock_sessions_opened++;
        g_mock_last_codec = req->codec;
        g_mock_last_open_flags = req->flags;
        resp->status = 0;
        resp->session_handle = g_mock_multi_sess ? ++g_mock_next_handle : 1U;
        resp->output_width = (req->coded_width + 127U) & ~127U;
        resp->output_height = (req->coded_height + 31U) & ~31U;
        resp->output_size = resp->output_width * resp->output_height * 3U / 2U;
        if (ret) *ret = sizeof(*resp);
        return 1;
    }
    if (code == IOCTL_IRIS_DECODE_FRAME) {
        assert(inl >= sizeof(WIN_IRIS_DECODE_REQ));
        WIN_IRIS_DECODE_REQ req = *(WIN_IRIS_DECODE_REQ *)inb;
        assert(req.session_handle != 0U);
        assert(inl >= sizeof(WIN_IRIS_DECODE_REQ) + req.in_bytes);
        if (req.in_bytes > 0U) {
            uint32_t cap = req.in_bytes < sizeof(g_mock_last_in) ? req.in_bytes : (uint32_t)sizeof(g_mock_last_in);
            memcpy(g_mock_last_in, (const uint8_t *)inb + sizeof(WIN_IRIS_DECODE_REQ), cap);
            g_mock_last_in_len = cap;
        }
        WIN_IRIS_DECODE_RESP *resp = (WIN_IRIS_DECODE_RESP *)outb;
        memset(resp, 0, sizeof(*resp));

        if (g_mock_cpu_pending && req.in_bytes == 0U) {
            /* Pull of retained post-DRC frame after caller grew its IOCTL output buffer */
            uint32_t stride = g_mock_cpu_pend_stride, oh = g_mock_cpu_pend_oh;
            uint32_t pix_bytes = stride * oh * 3U / 2U;
            assert(outl >= sizeof(WIN_IRIS_DECODE_RESP) + pix_bytes);
            resp->status = IRIS_DECODE_STATUS_OK;
            resp->out_width = stride;
            resp->out_height = oh;
            resp->crop_width = g_mock_cpu_pend_cw;
            resp->crop_height = g_mock_cpu_pend_ch;
            resp->bit_depth = g_mock_cpu_pend_p010 ? 10U : 8U;
            resp->picture_type = 1;
            resp->out_bytes = pix_bytes;
            resp->timestamp_us = g_mock_cpu_pend_ts;
            resp->frames_decoded = g_mock_cpu_pend_frames;
            resp->irq_count = g_mock_cpu_pend_frames * 2U;
            uint8_t *pix = (uint8_t *)outb + sizeof(WIN_IRIS_DECODE_RESP);
            uint32_t y_bytes = stride * oh;
            memset(pix, g_mock_cpu_pend_p010 ? 0x62 : 0x7A, y_bytes);
            memset(pix + y_bytes, g_mock_cpu_pend_p010 ? 0xB4 : 0x9C, pix_bytes - y_bytes);
            g_mock_cpu_pending = 0;
            if (ret) *ret = (DWORD)(sizeof(*resp) + pix_bytes);
            return 1;
        }
        if ((req.in_bytes == 0U && g_mock_drain_queue <= 0) || (req.in_bytes > 0U && g_mock_need_more_input)) {
            resp->status = IRIS_DECODE_STATUS_NEED_MORE_INPUT;
            if (ret) *ret = sizeof(*resp);
            return 1;
        }
        if (req.in_bytes == 0U) g_mock_drain_queue--;
        g_mock_frames_decoded++;

        uint32_t cw = g_mock_crop_w ? g_mock_crop_w : 128U;
        uint32_t ch = g_mock_crop_h ? g_mock_crop_h : 128U;
        uint32_t stride = g_mock_return_p010 ? ((cw * 2U + 255U) & ~255U) : ((cw + 127U) & ~127U);
        uint32_t oh = (ch + 31U) & ~31U;
        uint32_t pix_bytes = stride * oh * 3U / 2U;
        uint64_t ts_out = req.in_bytes ? req.timestamp_us : ((uint64_t)g_mock_frames_decoded * 33333ULL);
        if (outl < sizeof(WIN_IRIS_DECODE_RESP) + pix_bytes) {
            /* KMD buf_too_small: retain frame in FIFO, report needed geometry with out_bytes=0 */
            g_mock_cpu_pending = 1;
            g_mock_cpu_pend_stride = stride; g_mock_cpu_pend_oh = oh;
            g_mock_cpu_pend_cw = cw; g_mock_cpu_pend_ch = ch;
            g_mock_cpu_pend_p010 = g_mock_return_p010;
            g_mock_cpu_pend_ts = ts_out;
            g_mock_cpu_pend_frames = (uint32_t)g_mock_frames_decoded;
            resp->status = IRIS_DECODE_STATUS_OK;
            resp->out_width = stride;
            resp->out_height = oh;
            resp->crop_width = cw;
            resp->crop_height = ch;
            resp->bit_depth = g_mock_return_p010 ? 10U : 8U;
            resp->picture_type = 1;
            resp->out_bytes = 0U;
            resp->timestamp_us = ts_out;
            resp->frames_decoded = (uint32_t)g_mock_frames_decoded;
            resp->irq_count = (uint32_t)g_mock_frames_decoded * 2U;
            if (ret) *ret = sizeof(*resp);
            return 1;
        }
        resp->status = IRIS_DECODE_STATUS_OK;
        resp->out_width = stride;
        resp->out_height = oh;
        resp->crop_width = cw;
        resp->crop_height = ch;
        resp->bit_depth = g_mock_return_p010 ? 10U : 8U;
        resp->picture_type = 1;
        resp->out_bytes = pix_bytes;
        resp->timestamp_us = ts_out;
        resp->frames_decoded = (uint32_t)g_mock_frames_decoded;
        resp->irq_count = (uint32_t)g_mock_frames_decoded * 2U;
        uint8_t *pix = (uint8_t *)outb + sizeof(WIN_IRIS_DECODE_RESP);
        uint32_t y_bytes = stride * oh;
        if (y_bytes > pix_bytes) y_bytes = pix_bytes;
        memset(pix, g_mock_return_p010 ? 0x62 : 0x7A, y_bytes);
        if (pix_bytes > y_bytes) {
            memset(pix + y_bytes, g_mock_return_p010 ? 0xB4 : 0x9C, pix_bytes - y_bytes);
        }
        if (ret) *ret = (DWORD)(sizeof(*resp) + pix_bytes);
        return 1;
    }
    if (code == IOCTL_IRIS_FLUSH_DRAIN) {
        WIN_IRIS_CLOSE_REQ *req = (WIN_IRIS_CLOSE_REQ *)inb;
        if (req->flags & 1U) g_mock_drains++; else g_mock_flushes++;
        return 1;
    }
    if (code == IOCTL_IRIS_CLOSE_SESSION) {
        g_mock_sessions_closed++;
        if (inb && inl >= sizeof(WIN_IRIS_CLOSE_REQ)) {
            WIN_IRIS_CLOSE_REQ *creq = (WIN_IRIS_CLOSE_REQ *)inb;
            if (creq->session_handle) mock_zc_sess(creq->session_handle)->attached = 0;
        }
        return 1;
    }
    if (code == IOCTL_IRIS_ATTACH_GPU_BUFS) {
        assert(inl >= sizeof(WIN_IRIS_ATTACH_BUFS_REQ) && outl >= sizeof(WIN_IRIS_ATTACH_BUFS_RESP));
        WIN_IRIS_ATTACH_BUFS_REQ *req = (WIN_IRIS_ATTACH_BUFS_REQ *)inb;
        WIN_IRIS_ATTACH_BUFS_RESP *resp = (WIN_IRIS_ATTACH_BUFS_RESP *)outb;
        memset(resp, 0, sizeof(*resp));
        assert(req->session_handle != 0U && req->buf_count >= 2U && req->buf_count <= IRIS_ZC_MAX_BUFS);
        g_mock_zc_attach_calls++;
        if (g_mock_zc_fail_attach) {
            resp->status = -22;
            if (ret) *ret = sizeof(*resp);
            return 1;
        }
        MockZcSess *zs = mock_zc_sess(req->session_handle);
        for (uint32_t i = 0; i < req->buf_count; i++) {
            MockZcGem *g = mock_zc_find(req->gem_handles[i]);
            assert(g != NULL && req->buf_sizes[i] <= g->size);
        }
        int q = zs->queued; uint64_t qts = zs->queued_ts;
        memset(zs, 0, sizeof(*zs));
        zs->queued = q; zs->queued_ts = qts;
        for (uint32_t i = 0; i < req->buf_count; i++) zs->handles[i] = req->gem_handles[i];
        uint32_t cw = g_mock_crop_w ? g_mock_crop_w : 128U;
        uint32_t ch = g_mock_crop_h ? g_mock_crop_h : 128U;
        zs->attached  = 1;
        zs->buf_count = req->buf_count;
        zs->held_mask = 0U;
        zs->next_idx  = 0U;
        resp->status = 0;
        resp->attached_count = req->buf_count;
        resp->output_stride  = g_mock_return_p010 ? ((cw * 2U + 255U) & ~255U) : ((cw + 127U) & ~127U);
        resp->output_height  = (ch + 31U) & ~31U;
        g_mock_zc_attaches++;
        if (ret) *ret = sizeof(*resp);
        return 1;
    }
    if (code == IOCTL_IRIS_DECODE_ZC) {
        assert(outl == sizeof(WIN_IRIS_DECODE_ZC_RESP));
        assert(inl >= sizeof(WIN_IRIS_DECODE_ZC_REQ));
        WIN_IRIS_DECODE_ZC_REQ *req = (WIN_IRIS_DECODE_ZC_REQ *)inb;
        assert(req->session_handle != 0U && inl >= sizeof(*req) + req->in_bytes);
        MockZcSess *zs = mock_zc_sess(req->session_handle);
        WIN_IRIS_DECODE_ZC_RESP *resp = (WIN_IRIS_DECODE_ZC_RESP *)outb;
        memset(resp, 0, sizeof(*resp));
        if (req->in_bytes > 0U) {
            uint32_t cap = req->in_bytes < sizeof(g_mock_last_in) ? req->in_bytes : (uint32_t)sizeof(g_mock_last_in);
            memcpy(g_mock_last_in, (const uint8_t *)inb + sizeof(*req), cap);
            g_mock_last_in_len = cap;
        }
        uint32_t cw = g_mock_crop_w ? g_mock_crop_w : 128U;
        uint32_t ch = g_mock_crop_h ? g_mock_crop_h : 128U;
        uint32_t stride = g_mock_return_p010 ? ((cw * 2U + 255U) & ~255U) : ((cw + 127U) & ~127U);
        uint32_t oh = (ch + 31U) & ~31U;
        if (!zs->attached) {
            if (req->in_bytes > 0U) {
                /* KMD queues this input bitstream into an HFI DMA slot before answering NEED_BUFS */
                zs->queued = 1;
                zs->queued_ts = req->timestamp_us;
                g_mock_zc_inputs_submitted++;
            }
            uint32_t osz = (stride * oh * 3U / 2U + 4095U) & ~4095U;
            resp->status = IRIS_DECODE_STATUS_NEED_BUFS;
            resp->min_buf_count = g_mock_zc_min_bufs;
            resp->req_buf_size = osz;
            resp->out_width = stride;
            resp->out_height = oh;
            if (ret) *ret = sizeof(*resp);
            return 1;
        }
        int from_queued = 0;
        uint64_t resp_ts = 0;
        if (req->in_bytes == 0U && zs->queued) {
            zs->queued = 0;
            from_queued = 1;
            g_mock_zc_pulls++;
            resp_ts = zs->queued_ts;
        } else {
            if (req->in_bytes > 0U) {
                g_mock_zc_inputs_submitted++;
                resp_ts = req->timestamp_us;
            }
            if ((req->in_bytes == 0U && g_mock_drain_queue <= 0) || (req->in_bytes > 0U && g_mock_need_more_input)) {
                resp->status = IRIS_DECODE_STATUS_NEED_MORE_INPUT;
                if (ret) *ret = sizeof(*resp);
                return 1;
            }
            if (req->in_bytes == 0U) { g_mock_drain_queue--; g_mock_zc_pulls++; }
        }
        zs->held_mask &= ~req->release_buf_mask;
        uint32_t idx = zs->next_idx;
        zs->next_idx = (zs->next_idx + 1U) % zs->buf_count;
        assert((zs->held_mask & (1U << idx)) == 0U);
        zs->held_mask |= (1U << idx);
        MockZcGem *gem = mock_zc_find(zs->handles[idx]);
        assert(gem != NULL && gem->mem != NULL);
        uint32_t y_bytes = stride * oh;
        uint32_t pix_bytes = y_bytes * 3U / 2U;
        assert(pix_bytes <= gem->size);
        memset(gem->mem, g_mock_return_p010 ? 0x62 : 0x7A, y_bytes);
        memset(gem->mem + y_bytes, g_mock_return_p010 ? 0xB4 : 0x9C, pix_bytes - y_bytes);
        g_mock_frames_decoded++;
        g_mock_zc_frames++;
        resp->status = IRIS_DECODE_STATUS_OK;
        resp->buf_index = idx;
        resp->out_width = stride;
        resp->out_height = oh;
        resp->crop_width = cw;
        resp->crop_height = ch;
        resp->bit_depth = g_mock_return_p010 ? 10U : 8U;
        resp->picture_type = 1U;
        resp->timestamp_us = (from_queued || req->in_bytes > 0U) ? resp_ts
                            : ((uint64_t)g_mock_frames_decoded * 33333ULL);
        resp->frames_decoded = (uint32_t)g_mock_frames_decoded;
        if (ret) *ret = sizeof(*resp);
        return 1;
    }
    return 0;
}

/* ---- Minimal Mock IMFMediaType / IMFSample / IMFMediaBuffer ---- */
typedef struct {
    IMFAttributesVtbl *lpVtbl;
    GUID major;
    GUID sub;
    uint64_t frame_size;
} MockMT;

static HRESULT MockMT_GetGUID(void *s, REFGUID k, GUID *out) {
    MockMT *m = (MockMT *)s;
    if (guid_eq(k, &MF_MT_MAJOR_TYPE_g)) { *out = m->major; return S_OK; }
    if (guid_eq(k, &MF_MT_SUBTYPE_g))    { *out = m->sub;   return S_OK; }
    return E_FAIL;
}
static HRESULT MockMT_GetUINT64(void *s, REFGUID k, UINT64 *out) {
    MockMT *m = (MockMT *)s;
    if (guid_eq(k, &MF_MT_FRAME_SIZE_g)) { *out = m->frame_size; return S_OK; }
    return E_FAIL;
}
static IMFAttributesVtbl g_MockMTVtbl = {
    .GetGUID = MockMT_GetGUID,
    .GetUINT64 = MockMT_GetUINT64,
};

typedef struct {
    IMFMediaBufferVtbl *lpVtbl;
    uint8_t *data;
    DWORD cap;
    DWORD cur;
} MockBuf;
static ULONG MockBuf_Rel(void *s) { (void)s; return 1; }
static HRESULT MockBuf_Lock(void *s, BYTE **p, DWORD *mx, DWORD *cu) {
    MockBuf *b = (MockBuf *)s;
    *p = b->data; if (mx) *mx = b->cap; if (cu) *cu = b->cur; return S_OK;
}
static HRESULT MockBuf_Unlock(void *s) { (void)s; return S_OK; }
static HRESULT MockBuf_SetCur(void *s, DWORD n) { ((MockBuf *)s)->cur = n; return S_OK; }
static IMFMediaBufferVtbl g_MockBufVtbl = {
    .Release = MockBuf_Rel, .Lock = MockBuf_Lock, .Unlock = MockBuf_Unlock, .SetCurrentLength = MockBuf_SetCur
};

typedef struct {
    IMFSampleVtbl *lpVtbl;
    MockBuf *buf;
    LONGLONG ts;
} MockSample;
static HRESULT MockSamp_GetTime(void *s, LONGLONG *t) { *t = ((MockSample *)s)->ts; return S_OK; }
static HRESULT MockSamp_SetTime(void *s, LONGLONG t)  { ((MockSample *)s)->ts = t; return S_OK; }
static HRESULT MockSamp_Conv(void *s, IMFMediaBuffer **out) { *out = (IMFMediaBuffer *)((MockSample *)s)->buf; return S_OK; }
static IMFSampleVtbl g_MockSampVtbl = {
    .GetSampleTime = MockSamp_GetTime, .SetSampleTime = MockSamp_SetTime, .ConvertToContiguousBuffer = MockSamp_Conv
};

static void test_bitstream_norm(void) {
    uint8_t out[64];
    /* 1. Annex-B passthrough */
    const uint8_t ab[] = { 0,0,0,1, 0x67, 0x42, 0x00, 0x1E };
    assert(iris_normalize_bitstream(WIN_IRIS_CODEC_H264, ab, sizeof(ab), out, sizeof(out)) == sizeof(ab));
    assert(memcmp(out, ab, sizeof(ab)) == 0);

    /* 2. Multi-NAL AVCC (4-byte BE length) -> Annex-B */
    const uint8_t avcc[] = { 0,0,0,3, 0x67,0x42,0x00,  0,0,0,2, 0x68,0xCE };
    size_t n = iris_normalize_bitstream(WIN_IRIS_CODEC_H264, avcc, sizeof(avcc), out, sizeof(out));
    assert(n == 13);
    const uint8_t expect[] = { 0,0,0,1, 0x67,0x42,0x00,  0,0,0,1, 0x68,0xCE };
    assert(memcmp(out, expect, sizeof(expect)) == 0);

    /* 3. VP9 / AV1 verbatim passthrough */
    const uint8_t vp9[] = { 0x82, 0x49, 0x83, 0x42, 0x00 };
    assert(iris_normalize_bitstream(WIN_IRIS_CODEC_VP9, vp9, sizeof(vp9), out, sizeof(out)) == sizeof(vp9));
    assert(memcmp(out, vp9, sizeof(vp9)) == 0);

    /* 4. Malformed / truncated / zero-length / overflow rejections */
    const uint8_t bad_trunc[] = { 0,0,0,10, 0x65, 0x01 };
    assert(iris_normalize_bitstream(WIN_IRIS_CODEC_H264, bad_trunc, sizeof(bad_trunc), out, sizeof(out)) == 0);
    const uint8_t bad_zero[] = { 0,0,0,0, 0x65 };
    assert(iris_normalize_bitstream(WIN_IRIS_CODEC_H264, bad_zero, sizeof(bad_zero), out, sizeof(out)) == 0);
    assert(iris_normalize_bitstream(WIN_IRIS_CODEC_H264, avcc, sizeof(avcc), out, 8) == 0);
    assert(iris_normalize_bitstream(WIN_IRIS_CODEC_H264, NULL, 4, out, sizeof(out)) == 0);
    assert(iris_normalize_bitstream(WIN_IRIS_CODEC_H264, ab, 0, out, sizeof(out)) == 0);
    /* 5. AVCC (H.264) & HVCC (HEVC) out-of-band extradata -> Annex-B */
    const uint8_t avcc_cfg[] = {
        0x01, 0x64, 0x00, 0x1F, 0xFF, 0xE1,   /* ver=1, High, lenSize=4, 1 SPS */
        0x00, 0x04, 0x67, 0x64, 0x00, 0x1F,   /* SPS (4 bytes) */
        0x01,                                 /* 1 PPS */
        0x00, 0x03, 0x68, 0xEE, 0x3C          /* PPS (3 bytes) */
    };
    n = iris_extract_extradata_annexb(WIN_IRIS_CODEC_H264, avcc_cfg, sizeof(avcc_cfg), out, sizeof(out));
    const uint8_t expect_avcc_ab[] = {
        0,0,0,1, 0x67,0x64,0x00,0x1F,
        0,0,0,1, 0x68,0xEE,0x3C
    };
    assert(n == sizeof(expect_avcc_ab) && memcmp(out, expect_avcc_ab, n) == 0);

    /* HEVC hvcC with 3 arrays: VPS (2B), SPS (3B), PPS (2B) */
    uint8_t hvcc_cfg[23 + (3 + 2 + 2) + (3 + 2 + 3) + (3 + 2 + 2)];
    memset(hvcc_cfg, 0, sizeof(hvcc_cfg));
    hvcc_cfg[0] = 0x01; /* configurationVersion = 1 */
    hvcc_cfg[21] = 0xFF; /* lengthSizeMinusOne = 3 */
    hvcc_cfg[22] = 0x03; /* numOfArrays = 3 */
    size_t hp = 23U;
    hvcc_cfg[hp++] = 0xA0; hvcc_cfg[hp++] = 0x00; hvcc_cfg[hp++] = 0x01; /* VPS, 1 NALU */
    hvcc_cfg[hp++] = 0x00; hvcc_cfg[hp++] = 0x02; hvcc_cfg[hp++] = 0x40; hvcc_cfg[hp++] = 0x01;
    hvcc_cfg[hp++] = 0xA1; hvcc_cfg[hp++] = 0x00; hvcc_cfg[hp++] = 0x01; /* SPS, 1 NALU */
    hvcc_cfg[hp++] = 0x00; hvcc_cfg[hp++] = 0x03; hvcc_cfg[hp++] = 0x42; hvcc_cfg[hp++] = 0x01; hvcc_cfg[hp++] = 0xAA;
    hvcc_cfg[hp++] = 0xA2; hvcc_cfg[hp++] = 0x00; hvcc_cfg[hp++] = 0x01; /* PPS, 1 NALU */
    hvcc_cfg[hp++] = 0x00; hvcc_cfg[hp++] = 0x02; hvcc_cfg[hp++] = 0x44; hvcc_cfg[hp++] = 0x01;
    assert(hp == sizeof(hvcc_cfg));
    n = iris_extract_extradata_annexb(WIN_IRIS_CODEC_HEVC, hvcc_cfg, sizeof(hvcc_cfg), out, sizeof(out));
    const uint8_t expect_hvcc_ab[] = {
        0,0,0,1, 0x40,0x01,
        0,0,0,1, 0x42,0x01,0xAA,
        0,0,0,1, 0x44,0x01
    };
    assert(n == sizeof(expect_hvcc_ab) && memcmp(out, expect_hvcc_ab, n) == 0);

    /* Truncated avcC / hvcC / VP9 rejection */
    assert(iris_extract_extradata_annexb(WIN_IRIS_CODEC_H264, avcc_cfg, 8, out, sizeof(out)) == 0);
    assert(iris_extract_extradata_annexb(WIN_IRIS_CODEC_HEVC, hvcc_cfg, 25, out, sizeof(out)) == 0);
    assert(iris_extract_extradata_annexb(WIN_IRIS_CODEC_VP9, avcc_cfg, sizeof(avcc_cfg), out, sizeof(out)) == 0);
    printf("bitstream_norm: Annex-B, AVCC/HVCC extradata->Annex-B, VP9/AV1, fuzzing refusals: ok\n");
}

static void test_mft_lifecycle(void) {
    IrisMft *m = iris_mft_create();
    assert(m != NULL);
    void *qi = NULL;
    assert(m->lpVtbl->QueryInterface(m, &IID_IMFTransform_g, &qi) == S_OK && qi == m);
    assert(m->lpVtbl->Release(m) == 1);
    assert(m->lpVtbl->QueryInterface(m, &MFMediaType_Video_g, &qi) == E_NOINTERFACE);

    DWORD min_i=0, max_i=0, min_o=0, max_o=0, cnt_i=0, cnt_o=0;
    assert(m->lpVtbl->GetStreamLimits(m, &min_i, &max_i, &min_o, &max_o) == S_OK);
    assert(min_i==1 && max_i==1 && min_o==1 && max_o==1);
    assert(m->lpVtbl->GetStreamCount(m, &cnt_i, &cnt_o) == S_OK && cnt_i==1 && cnt_o==1);

    /* Reject output type before input type */
    MockMT mt_nv12 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == MF_E_TRANSFORM_TYPE_NOT_SET);

    /* Reject unsupported codec & out-of-range size */
    MockMT mt_bad = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_bad, 0) == MF_E_INVALIDMEDIATYPE);
    MockMT mt_tiny = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_H264_g, (16ULL << 32) | 16ULL };
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_tiny, 0) == MF_E_INVALIDMEDIATYPE);

    /* Negotiate H.264 128x128 -> NV12 */
    MockMT mt_h264 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_H264_g, (128ULL << 32) | 128ULL };
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_h264, 0) == S_OK);
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);

    MFT_OUTPUT_STREAM_INFO osi;
    assert(m->lpVtbl->GetOutputStreamInfo(m, 0, &osi) == S_OK);
    assert(osi.cbSize == 128U * 128U * 3U / 2U);

    /* Feed AVCC-framed H.264 NAL into ProcessInput -> verify Annex-B sent to kernel + NV12 returned! */
    uint8_t avcc_in[] = { 0,0,0,4, 0x65,0x88,0x84,0x21 };
    MockBuf in_buf = { &g_MockBufVtbl, avcc_in, sizeof(avcc_in), sizeof(avcc_in) };
    MockSample in_samp = { &g_MockSampVtbl, &in_buf, 333330 };
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(g_mock_open_cnt == 1 && g_mock_sessions_opened == 1 && g_mock_last_codec == WIN_IRIS_CODEC_H264);
    assert(g_mock_last_in_len == 8 && g_mock_last_in[0]==0 && g_mock_last_in[1]==0 && g_mock_last_in[2]==0 && g_mock_last_in[3]==1 && g_mock_last_in[4]==0x65);

    /* Second ProcessInput before draining output must return MF_E_NOTACCEPTING */
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == MF_E_NOTACCEPTING);

    uint8_t out_pix[128 * 128 * 3 / 2];
    memset(out_pix, 0, sizeof(out_pix));
    MockBuf out_buf = { &g_MockBufVtbl, out_pix, sizeof(out_pix), 0 };
    MockSample out_samp = { &g_MockSampVtbl, &out_buf, 0 };
    MFT_OUTPUT_DATA_BUFFER odb = { 0, (IMFSample *)&out_samp, 0, NULL };
    DWORD status = 0;
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(out_buf.cur == sizeof(out_pix));
    assert(out_pix[0] == 0x7A && out_pix[128 * 128 - 1] == 0x7A);
    assert(out_pix[128 * 128] == 0x9C && out_pix[sizeof(out_pix) - 1] == 0x9C);
    assert(out_samp.ts == 333330);

    /* Empty output must return NEED_MORE_INPUT */
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_NEED_MORE_INPUT);

    /* Flush, Drain, Release */
    assert(m->lpVtbl->ProcessMessage(m, 0, 0) == S_OK && g_mock_flushes == 1);
    assert(m->lpVtbl->ProcessMessage(m, 1, 0) == S_OK && g_mock_drains == 1);
    assert(m->lpVtbl->Release(m) == 0);
    assert(g_mock_sessions_closed == 1 && g_mock_close_cnt == 1);
    printf("mft_lifecycle: COM IMFTransform, H264/HEVC/VP9/AV1, AVCC->AnnexB, NV12 roundtrip, flush/drain/close: ok\n");
}

/* ---- Decoder MFT D3D11 / DXGI Manager & IMFDXGIBuffer / IMF2DBuffer Upload Tests ---- */
typedef struct DecMockMgr {
    const QcomMfDxgiDeviceManagerVtbl *lpVtbl;
    int ref_cnt;
    int accept_qi;
} DecMockMgr;
static HRESULT DecMgr_QI(void *r, REFIID riid, void **ppv) {
    DecMockMgr *m = (DecMockMgr *)r;
    if (m->accept_qi && (guid_eq(riid, &IID_IMFDXGIDeviceManager_g) || guid_eq(riid, &IID_IUnknown_g))) {
        m->ref_cnt++; *ppv = m; return S_OK;
    }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG DecMgr_AddRef(void *r) { return (ULONG)(++((DecMockMgr *)r)->ref_cnt); }
static ULONG DecMgr_Rel(void *r) { DecMockMgr *m = (DecMockMgr *)r; assert(m->ref_cnt > 0); return (ULONG)(--m->ref_cnt); }
static const QcomMfDxgiDeviceManagerVtbl g_DecMgrVtbl = {
    .QueryInterface = DecMgr_QI, .AddRef = DecMgr_AddRef, .Release = DecMgr_Rel,
};

typedef struct DecTex DecTex;
typedef struct DecDev DecDev;
typedef struct DecCtx DecCtx;
struct DecTex {
    const QcomD3d11Texture2DVtbl *lpVtbl;
    int ref_cnt, owned_heap;
    DecDev *dev;
    QCOM_D3D11_TEXTURE2D_DESC desc;
    uint32_t pitch;
    uint8_t *pixels;
    size_t pix_size;
};
struct DecCtx {
    const QcomD3d11DeviceContextVtbl *lpVtbl;
    int ref_cnt, map_calls, unmap_calls, copy_calls;
};
struct DecDev {
    const QcomD3d11DeviceVtbl *lpVtbl;
    int ref_cnt, staging_created;
    DecCtx *ctx;
};
static ULONG DecCtx_AddRef(void *r) { return (ULONG)(++((DecCtx *)r)->ref_cnt); }
static ULONG DecCtx_Rel(void *r) { DecCtx *c = (DecCtx *)r; assert(c->ref_cnt > 0); return (ULONG)(--c->ref_cnt); }
static HRESULT DecCtx_Map(void *r, void *res, UINT32 sub, UINT32 mt, UINT32 fl, QCOM_D3D11_MAPPED_SUBRESOURCE *out) {
    (void)sub; (void)fl;
    assert(mt == QCOM_D3D11_MAP_WRITE);
    DecCtx *c = (DecCtx *)r; DecTex *t = (DecTex *)res;
    assert(t->desc.Usage == QCOM_D3D11_USAGE_STAGING);
    c->map_calls++;
    out->pData = t->pixels; out->RowPitch = t->pitch; out->DepthPitch = (UINT32)t->pix_size;
    return S_OK;
}
static void DecCtx_Unmap(void *r, void *res, UINT32 sub) { (void)res; (void)sub; ((DecCtx *)r)->unmap_calls++; }
static void DecCtx_CopySub(void *r, void *dst, UINT32 ds, UINT32 x, UINT32 y, UINT32 z, void *src, UINT32 ss, const void *box) {
    (void)ds;(void)x;(void)y;(void)z;(void)ss;(void)box;
    DecCtx *c = (DecCtx *)r; DecTex *d = (DecTex *)dst; DecTex *s = (DecTex *)src;
    c->copy_calls++;
    assert(d->pitch == s->pitch && d->pix_size == s->pix_size);
    memcpy(d->pixels, s->pixels, d->pix_size);
}
static const QcomD3d11DeviceContextVtbl g_DecCtxVtbl = {
    .AddRef = DecCtx_AddRef, .Release = DecCtx_Rel, .Map = DecCtx_Map, .Unmap = DecCtx_Unmap, .CopySubresourceRegion = DecCtx_CopySub,
};
static HRESULT DecTex_QI(void *r, REFIID riid, void **ppv) {
    DecTex *t = (DecTex *)r; assert(ppv != NULL);
    if (guid_eq(riid, &IID_ID3D11Texture2D_g) || guid_eq(riid, &IID_IUnknown_g)) { t->ref_cnt++; *ppv = t; return S_OK; }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG DecTex_AddRef(void *r) { return (ULONG)(++((DecTex *)r)->ref_cnt); }
static ULONG DecTex_Rel(void *r) {
    DecTex *t = (DecTex *)r; assert(t->ref_cnt > 0);
    int c = --t->ref_cnt;
    if (c == 0 && t->owned_heap) { free(t->pixels); free(t); }
    return (ULONG)c;
}
static void DecTex_GetDev(void *r, QcomD3d11Device **pp) { DecTex *t = (DecTex *)r; t->dev->ref_cnt++; *pp = (QcomD3d11Device *)t->dev; }
static void DecTex_GetDesc(void *r, QCOM_D3D11_TEXTURE2D_DESC *d) { *d = ((DecTex *)r)->desc; }
static const QcomD3d11Texture2DVtbl g_DecTexVtbl = {
    .QueryInterface = DecTex_QI, .AddRef = DecTex_AddRef, .Release = DecTex_Rel, .GetDevice = DecTex_GetDev, .GetDesc = DecTex_GetDesc,
};
static ULONG DecDev_AddRef(void *r) { return (ULONG)(++((DecDev *)r)->ref_cnt); }
static ULONG DecDev_Rel(void *r) { DecDev *d = (DecDev *)r; assert(d->ref_cnt > 0); return (ULONG)(--d->ref_cnt); }
static HRESULT DecDev_CreateTex(void *r, const QCOM_D3D11_TEXTURE2D_DESC *desc, const void *init, QcomD3d11Texture2D **pp) {
    (void)init;
    DecDev *d = (DecDev *)r;
    DecTex *t = (DecTex *)calloc(1, sizeof(DecTex)); assert(t != NULL);
    t->lpVtbl = &g_DecTexVtbl; t->ref_cnt = 1; t->owned_heap = 1; t->dev = d; t->desc = *desc;
    uint32_t bpp = (desc->Format == DXGI_FORMAT_P010) ? 2U : 1U;
    t->pitch = desc->Width * bpp + 64U;
    t->pix_size = (size_t)t->pitch * (size_t)desc->Height * 3U / 2U;
    t->pixels = (uint8_t *)calloc(1, t->pix_size); assert(t->pixels != NULL);
    d->staging_created++;
    *pp = (QcomD3d11Texture2D *)t;
    return S_OK;
}
static void DecDev_GetImmCtx(void *r, QcomD3d11DeviceContext **pp) { DecDev *d = (DecDev *)r; d->ctx->ref_cnt++; *pp = (QcomD3d11DeviceContext *)d->ctx; }
static const QcomD3d11DeviceVtbl g_DecDevVtbl = {
    .AddRef = DecDev_AddRef, .Release = DecDev_Rel, .CreateTexture2D = DecDev_CreateTex, .GetImmediateContext = DecDev_GetImmCtx,
};

typedef struct DecDxgiBuf {
    IMFMediaBufferVtbl *lpVtbl;
    const QcomMfDxgiBufferVtbl *dxgi_vtbl;
    int ref_cnt;
    DecTex *tex;
} DecDxgiBuf;
static DecDxgiBuf *dec_dxgi_from(void *p) { return (DecDxgiBuf *)((uint8_t *)p - offsetof(DecDxgiBuf, dxgi_vtbl)); }
static HRESULT DecDxgiMB_QI(void *r, REFIID riid, void **ppv) {
    DecDxgiBuf *b = (DecDxgiBuf *)r;
    if (guid_eq(riid, &IID_IMFDXGIBuffer_g)) { b->ref_cnt++; *ppv = &b->dxgi_vtbl; return S_OK; }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG DecDxgiMB_Rel(void *r) { DecDxgiBuf *b = (DecDxgiBuf *)r; assert(b->ref_cnt > 0); return (ULONG)(--b->ref_cnt); }
static ULONG DecDxgi_Rel(void *p) { return DecDxgiMB_Rel(dec_dxgi_from(p)); }
static HRESULT DecDxgi_GetRes(void *p, REFIID riid, void **ppv) {
    DecDxgiBuf *b = dec_dxgi_from(p);
    if (guid_eq(riid, &IID_ID3D11Texture2D_g)) { b->tex->ref_cnt++; *ppv = b->tex; return S_OK; }
    *ppv = NULL; return E_NOINTERFACE;
}
static HRESULT DecDxgi_GetSub(void *p, UINT32 *out) { (void)p; *out = 0U; return S_OK; }
static IMFMediaBufferVtbl g_DecDxgiMBVtbl = { .QueryInterface = DecDxgiMB_QI, .Release = DecDxgiMB_Rel };
static const QcomMfDxgiBufferVtbl g_DecDxgiVtbl = { .Release = DecDxgi_Rel, .GetResource = DecDxgi_GetRes, .GetSubresourceIndex = DecDxgi_GetSub };

typedef struct Dec2dBuf {
    IMFMediaBufferVtbl *lpVtbl;
    const QcomMf2dBufferVtbl *b2d_vtbl;
    int ref_cnt, lock_cnt, unlock_cnt;
    uint8_t *pixels;
    int32_t pitch;
    DWORD cur_len;
} Dec2dBuf;
static Dec2dBuf *dec_2d_from(void *p) { return (Dec2dBuf *)((uint8_t *)p - offsetof(Dec2dBuf, b2d_vtbl)); }
static HRESULT Dec2dMB_QI(void *r, REFIID riid, void **ppv) {
    Dec2dBuf *b = (Dec2dBuf *)r;
    if (guid_eq(riid, &IID_IMF2DBuffer_g)) { b->ref_cnt++; *ppv = &b->b2d_vtbl; return S_OK; }
    *ppv = NULL; return E_NOINTERFACE;
}
static ULONG Dec2dMB_Rel(void *r) { Dec2dBuf *b = (Dec2dBuf *)r; assert(b->ref_cnt > 0); return (ULONG)(--b->ref_cnt); }
static HRESULT Dec2dMB_SetCur(void *r, DWORD n) { ((Dec2dBuf *)r)->cur_len = n; return S_OK; }
static ULONG Dec2d_Rel(void *p) { return Dec2dMB_Rel(dec_2d_from(p)); }
static HRESULT Dec2d_Lock2D(void *p, BYTE **ptr, int32_t *pitch) {
    Dec2dBuf *b = dec_2d_from(p); b->lock_cnt++; *ptr = b->pixels; *pitch = b->pitch; return S_OK;
}
static HRESULT Dec2d_Unlock2D(void *p) { dec_2d_from(p)->unlock_cnt++; return S_OK; }
static IMFMediaBufferVtbl g_Dec2dMBVtbl = { .QueryInterface = Dec2dMB_QI, .Release = Dec2dMB_Rel, .SetCurrentLength = Dec2dMB_SetCur };
static const QcomMf2dBufferVtbl g_Dec2dVtbl = { .Release = Dec2d_Rel, .Lock2D = Dec2d_Lock2D, .Unlock2D = Dec2d_Unlock2D };

typedef struct DecGenSamp {
    IMFSampleVtbl *lpVtbl;
    IMFMediaBuffer *buf;
    int *buf_ref_cnt;
    LONGLONG ts;
} DecGenSamp;
static HRESULT DecGen_SetTime(void *s, LONGLONG t) { ((DecGenSamp *)s)->ts = t; return S_OK; }
static HRESULT DecGen_GetBufIdx(void *s, DWORD i, IMFMediaBuffer **out) {
    if (i != 0U) return E_INVALIDARG;
    DecGenSamp *gs = (DecGenSamp *)s;
    (*gs->buf_ref_cnt)++;
    *out = gs->buf;
    return S_OK;
}
static IMFSampleVtbl g_DecGenSampVtbl = { .SetSampleTime = DecGen_SetTime, .GetBufferByIndex = DecGen_GetBufIdx };

static void test_mft_d3d11_aware_and_dxgi_output(void) {
    IrisMft *m = iris_mft_create();
    assert(m != NULL);

    /* 1. MF_SA_D3D11_AWARE & MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE */
    IMFMediaType *attrs = NULL;
    assert(m->lpVtbl->GetAttributes(m, (void **)&attrs) == S_OK && attrs != NULL);
    UINT32 d3d11_aware = 0, dyn_fmt = 0;
    assert(attrs->lpVtbl->GetUINT32(attrs, &MF_SA_D3D11_AWARE_g, &d3d11_aware) == S_OK && d3d11_aware == 1U);
    assert(attrs->lpVtbl->GetUINT32(attrs, &MFT_SUPPORT_DYNAMIC_FORMAT_CHANGE_g, &dyn_fmt) == S_OK && dyn_fmt == 1U);
    assert(attrs->lpVtbl->Release(attrs) == 1U);

    /* 2. MFT_MESSAGE_SET_D3D_MANAGER lifecycle */
    DecMockMgr m1 = { &g_DecMgrVtbl, 1, 1 };
    DecMockMgr m2 = { &g_DecMgrVtbl, 1, 1 };
    DecMockMgr bad = { &g_DecMgrVtbl, 1, 0 };
    assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&m1) == S_OK && m1.ref_cnt == 2);
    assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&m1) == S_OK && m1.ref_cnt == 2);
    assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&m2) == S_OK && m1.ref_cnt == 1 && m2.ref_cnt == 2);
    assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&bad) == E_NOINTERFACE && m2.ref_cnt == 1 && m->dxgi_mgr == NULL);
    assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&m2) == S_OK && m2.ref_cnt == 2);
    assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, 0U) == S_OK && m2.ref_cnt == 1 && m->dxgi_mgr == NULL);
    assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&m2) == S_OK && m2.ref_cnt == 2);

    /* 3. Decode HEVC 10-bit P010 -> IMFDXGIBuffer (ID3D11Texture2D staging upload) */
    MockMT mt_hevc = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_HEVC_g, (128ULL << 32) | 128ULL };
    MockMT mt_p010 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_P010_g, (128ULL << 32) | 128ULL };
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_hevc, 0) == S_OK);
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_p010, 0) == S_OK);
    MFT_OUTPUT_STREAM_INFO osi;
    assert(m->lpVtbl->GetOutputStreamInfo(m, 0, &osi) == S_OK);
    assert(osi.cbSize == 256U * 128U * 3U / 2U && osi.cbAlignment == 256U);

    g_mock_return_p010 = 1;
    uint8_t hevc_in[] = { 0,0,0,1, 0x26,0x01,0xAF,0x02 };
    MockBuf in_buf = { &g_MockBufVtbl, hevc_in, sizeof(hevc_in), sizeof(hevc_in) };
    MockSample in_samp = { &g_MockSampVtbl, &in_buf, 666660 };
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);

    DecCtx dctx = { &g_DecCtxVtbl, 1, 0, 0, 0 };
    DecDev ddev = { &g_DecDevVtbl, 1, 0, &dctx };
    uint32_t pitch = 256U + 64U;
    size_t tsz = (size_t)pitch * 128U * 3U / 2U;
    uint8_t *tpix = (uint8_t *)calloc(1, tsz);
    assert(tpix != NULL);
    DecTex dst_tex = {
        &g_DecTexVtbl, 1, 0, &ddev,
        { 128U, 128U, 1U, 1U, DXGI_FORMAT_P010, 1U, 0U, QCOM_D3D11_USAGE_DEFAULT, 0U, 0U, 0U },
        pitch, tpix, tsz
    };
    DecDxgiBuf dxgi_out = { &g_DecDxgiMBVtbl, &g_DecDxgiVtbl, 1, &dst_tex };
    DecGenSamp out_s = { &g_DecGenSampVtbl, (IMFMediaBuffer *)&dxgi_out, &dxgi_out.ref_cnt, 0 };
    MFT_OUTPUT_DATA_BUFFER odb = { 0, (IMFSample *)&out_s, 0, NULL };
    DWORD status = 0;
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(ddev.staging_created == 1 && dctx.map_calls == 1 && dctx.unmap_calls == 1 && dctx.copy_calls == 1);
    assert(tpix[0] == 0x62 && tpix[255] == 0x62 && tpix[256] == 0x00);
    assert(tpix[pitch * 128U] == 0xB4 && tpix[pitch * 128U + 255U] == 0xB4);
    assert(out_s.ts == 666660);
    assert(dxgi_out.ref_cnt == 1 && dst_tex.ref_cnt == 1 && ddev.ref_cnt == 1 && dctx.ref_cnt == 1);

    /* 3b. Second & third frames on same D3D11 texture MUST reuse persistent staging texture (zero new allocs!) */
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(ddev.staging_created == 1 && dctx.map_calls == 3 && dctx.unmap_calls == 3 && dctx.copy_calls == 3);
    free(tpix);

    /* 4. Decode P010 -> IMF2DBuffer (Lock2D/Unlock2D with padded pitch) */
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    uint32_t p2d = 320U;
    uint8_t *pix2d = (uint8_t *)calloc(1, (size_t)p2d * 128U * 3U / 2U);
    assert(pix2d != NULL);
    Dec2dBuf mb2d = { &g_Dec2dMBVtbl, &g_Dec2dVtbl, 1, 0, 0, pix2d, (int32_t)p2d, 0 };
    DecGenSamp s2d = { &g_DecGenSampVtbl, (IMFMediaBuffer *)&mb2d, &mb2d.ref_cnt, 0 };
    odb.pSample = (IMFSample *)&s2d;
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(mb2d.lock_cnt == 1 && mb2d.unlock_cnt == 1 && mb2d.ref_cnt == 1);
    assert(pix2d[0] == 0x62 && pix2d[255] == 0x62 && pix2d[p2d * 128U] == 0xB4);
    free(pix2d);
    g_mock_return_p010 = 0;

    /* Release decoder MFT -> releases m2 cleanly */
    assert(m->lpVtbl->Release(m) == 0);
    assert(m1.ref_cnt == 1 && m2.ref_cnt == 1);
    printf("mft_d3d11_interop: MF_SA_D3D11_AWARE, SET_D3D_MANAGER, IMFDXGIBuffer P010 & IMF2DBuffer: ok\n");
}

static void test_mft_extradata_drc_drain_and_clone(void) {
    IrisMft *m = iris_mft_create();
    assert(m != NULL);

    /* 1. Build real IMFAttributes-backed input IMFMediaType with avcC MF_MT_MPEG_SEQUENCE_HEADER */
    IMFMediaType *in_mt = host_create_media_type();
    assert(in_mt != NULL);
    in_mt->lpVtbl->SetGUID(in_mt, &MF_MT_MAJOR_TYPE_g, &MFMediaType_Video_g);
    in_mt->lpVtbl->SetGUID(in_mt, &MF_MT_SUBTYPE_g, &MFVideoFormat_H264_g);
    in_mt->lpVtbl->SetUINT64(in_mt, &MF_MT_FRAME_SIZE_g, (128ULL << 32) | 128ULL);
    const uint8_t avcc_hdr[] = {
        0x01, 0x64, 0x00, 0x1F, 0xFF, 0xE1,
        0x00, 0x04, 0x67, 0x64, 0x00, 0x1F,
        0x01,
        0x00, 0x03, 0x68, 0xEE, 0x3C
    };
    assert(in_mt->lpVtbl->SetBlob(in_mt, &MF_MT_MPEG_SEQUENCE_HEADER_g, avcc_hdr, (UINT32)sizeof(avcc_hdr)) == S_OK);
    assert(m->lpVtbl->SetInputType(m, 0, in_mt, 0) == S_OK);

    /* 2. Verify Mft_GetInputCurrentType returns an independent clone with identical GUIDs, frame size, and blob */
    IMFMediaType *cloned = NULL;
    assert(m->lpVtbl->GetInputCurrentType(m, 0, &cloned) == S_OK && cloned != NULL && cloned != in_mt);
    GUID maj = {0}, sub = {0};
    UINT64 fsz = 0;
    UINT32 bsz = 0, bgot = 0;
    uint8_t bcopy[32];
    assert(cloned->lpVtbl->GetGUID(cloned, &MF_MT_MAJOR_TYPE_g, &maj) == S_OK && guid_eq(&maj, &MFMediaType_Video_g));
    assert(cloned->lpVtbl->GetGUID(cloned, &MF_MT_SUBTYPE_g, &sub) == S_OK && guid_eq(&sub, &MFVideoFormat_H264_g));
    assert(cloned->lpVtbl->GetUINT64(cloned, &MF_MT_FRAME_SIZE_g, &fsz) == S_OK && fsz == ((128ULL << 32) | 128ULL));
    assert(cloned->lpVtbl->GetBlobSize(cloned, &MF_MT_MPEG_SEQUENCE_HEADER_g, &bsz) == S_OK && bsz == sizeof(avcc_hdr));
    assert(cloned->lpVtbl->GetBlob(cloned, &MF_MT_MPEG_SEQUENCE_HEADER_g, bcopy, sizeof(bcopy), &bgot) == S_OK &&
           bgot == sizeof(avcc_hdr) && memcmp(bcopy, avcc_hdr, sizeof(avcc_hdr)) == 0);
    assert(cloned->lpVtbl->Release(cloned) == 0);
    assert(in_mt->lpVtbl->Release(in_mt) == 1); /* MFT still holds its own ref */

    /* Negotiate initial NV12 output */
    MockMT mt_nv12 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);

    /* 3. Sample 0 MUST prepend Annex-B SPS/PPS from avcC before the IDR slice */
    uint8_t avcc_idr[] = { 0,0,0,4, 0x65,0x88,0x84,0x21 };
    MockBuf in_buf = { &g_MockBufVtbl, avcc_idr, sizeof(avcc_idr), sizeof(avcc_idr) };
    MockSample in_samp = { &g_MockSampVtbl, &in_buf, 100000 };
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    const uint8_t expect_s0[] = {
        0,0,0,1, 0x67,0x64,0x00,0x1F,
        0,0,0,1, 0x68,0xEE,0x3C,
        0,0,0,1, 0x65,0x88,0x84,0x21
    };
    assert(g_mock_last_in_len == sizeof(expect_s0) && memcmp(g_mock_last_in, expect_s0, sizeof(expect_s0)) == 0);

    uint8_t out_pix[512 * 256 * 3 / 2];
    MockBuf out_buf = { &g_MockBufVtbl, out_pix, sizeof(out_pix), 0 };
    MockSample out_samp = { &g_MockSampVtbl, &out_buf, 0 };
    MFT_OUTPUT_DATA_BUFFER odb = { 0, (IMFSample *)&out_samp, 0, NULL };
    DWORD status = 0;
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);

    /* Sample 1 must NOT re-prepend SPS/PPS */
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    const uint8_t expect_s1[] = { 0,0,0,1, 0x65,0x88,0x84,0x21 };
    assert(g_mock_last_in_len == sizeof(expect_s1) && memcmp(g_mock_last_in, expect_s1, sizeof(expect_s1)) == 0);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);

    /* 4. Mid-stream DRC + P010 format change -> ProcessOutput returns MF_E_TRANSFORM_STREAM_CHANGE! */
    g_mock_return_p010 = 1;
    g_mock_crop_w = 256U;
    g_mock_crop_h = 192U;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    odb.dwStatus = 0;
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_STREAM_CHANGE);
    assert(odb.dwStatus == MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE);

    /* GetOutputAvailableType(0, 0) must now offer P010 at index 0 with 256x192 and 512B stride */
    IMFMediaType *new_out = NULL;
    assert(m->lpVtbl->GetOutputAvailableType(m, 0, 0, &new_out) == S_OK && new_out != NULL);
    UINT32 new_stride = 0;
    assert(new_out->lpVtbl->GetGUID(new_out, &MF_MT_SUBTYPE_g, &sub) == S_OK && guid_eq(&sub, &MFVideoFormat_P010_g));
    assert(new_out->lpVtbl->GetUINT64(new_out, &MF_MT_FRAME_SIZE_g, &fsz) == S_OK && fsz == ((256ULL << 32) | 192ULL));
    assert(new_out->lpVtbl->GetUINT32(new_out, &MF_MT_DEFAULT_STRIDE_g, &new_stride) == S_OK && new_stride == 512U);
    assert(m->lpVtbl->SetOutputType(m, 0, new_out, 0) == S_OK);
    assert(new_out->lpVtbl->Release(new_out) == 0);

    /* Next ProcessOutput delivers the buffered post-DRC P010 frame without losing it! */
    out_buf.cur = 0;
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(out_buf.cur == 512U * 192U * 3U / 2U);

    /* 5. MFT_MESSAGE_COMMAND_DRAIN drains ALL 3 queued FIFO frames through ProcessOutput! */
    g_mock_drain_queue = 3;
    assert(m->lpVtbl->ProcessMessage(m, 1U /* DRAIN */, 0U) == S_OK);
    DWORD out_st = 0;
    assert(m->lpVtbl->GetOutputStatus(m, &out_st) == S_OK && out_st == 1U);
    int drained = 0;
    while (m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK) {
        drained++;
        assert(drained <= 4);
    }
    assert(drained == 3);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_NEED_MORE_INPUT);

    /* Reset mock globals */
    g_mock_return_p010 = 0;
    g_mock_crop_w = 128U;
    g_mock_crop_h = 128U;
    g_mock_drain_queue = 0;

    assert(m->lpVtbl->Release(m) == 0);
    printf("mft_hardening: avcC prepend, cloned GetInputCurrentType, DRC STREAM_CHANGE P010, multi-frame DRAIN FIFO: ok\n");
}

static void test_mft_vpu_fail_fallback(void) {
    IrisMft *m = iris_mft_create();
    assert(m != NULL);
    MockMT mt_h264 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_H264_g, (128ULL << 32) | 128ULL };
    MockMT mt_nv12 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_h264, 0) == S_OK);

    /* VPU firmware OPEN_SESSION fails -> SetOutputType must fail during negotiation (MF_E_INVALIDMEDIATYPE)
     * so the MF topology loader can fall back to the next registered (software) decoder. */
    g_mock_fail_open_session = 1;
    uint32_t opened_before = (uint32_t)g_mock_sessions_opened;
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == MF_E_INVALIDMEDIATYPE);
    assert((uint32_t)g_mock_sessions_opened == opened_before);
    assert(m->out_type_set == 0);

    /* VPU healthy again -> same MFT instance negotiates cleanly and opens exactly one session. */
    g_mock_fail_open_session = 0;
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
    assert((uint32_t)g_mock_sessions_opened == opened_before + 1U);
    assert(m->lpVtbl->Release(m) == 0);
    printf("mft_vpu_fail_fallback: VPU OPEN_SESSION failure fails SetOutputType negotiation cleanly, recovers when healthy: ok\n");
}

static void test_mft_d3d11_zc_ring_and_fallback(void) {
    MockMT mt_h264 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_H264_g, (128ULL << 32) | 128ULL };
    MockMT mt_nv12 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
    uint8_t in_pkt[] = { 0,0,0,1, 0x65,0x88,0x84,0x21 };
    MockBuf in_buf = { &g_MockBufVtbl, in_pkt, sizeof(in_pkt), sizeof(in_pkt) };
    MockSample in_samp = { &g_MockSampVtbl, &in_buf, 555550 };
    uint8_t out_pix[128 * 128 * 3 / 2];
    MockBuf out_buf = { &g_MockBufVtbl, out_pix, sizeof(out_pix), 0 };
    MockSample out_samp = { &g_MockSampVtbl, &out_buf, 0 };
    MFT_OUTPUT_DATA_BUFFER odb = { 0, (IMFSample *)&out_samp, 0, NULL };
    DWORD status = 0;

    /* ---- Part A: automatic D3D11 Zero-Copy ring via IMFDXGIDeviceManager ---- */
    mock_zc_reset();
    g_zc_host_hooks = &g_zc_hooks;
    DecMockMgr mgr = { &g_DecMgrVtbl, 1, 1 };
    IrisMft *m = iris_mft_create();
    assert(m != NULL);
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_h264, 0) == S_OK);
    assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mgr) == S_OK);
    int sess_open_before = g_mock_sessions_opened;
    int sess_closed_before = g_mock_sessions_closed;
    g_mock_last_open_flags = 0xFFFFFFFFU;
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
    assert(g_mock_sessions_opened == sess_open_before + 1);
    assert(g_mock_last_open_flags == WIN_IRIS_OPEN_FLAG_EXTERNAL_OUT_BUFS);
    assert(g_zc_kmt_open_cnt == 1 && g_zc_gem_live == 0);

    /* First frame: DECODE_ZC -> NEED_BUFS -> ATTACH_GPU_BUFS(3 GEM BOs) -> resubmit -> OK */
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(g_mock_zc_attach_calls == 1 && g_mock_zc_attaches == 1);
    assert(g_mock_zc_frames == 1 && m->zc.zc_frames == 1 && m->zc.buf_count == 3);
    assert(g_zc_gem_live == 3);
    assert(out_buf.cur == 0);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(out_buf.cur == sizeof(out_pix) && out_pix[0] == 0x7A && out_pix[128 * 128] == 0x9C);
    assert(out_samp.ts == 555550);

    /* Buffers rotate across the 3-BO ring; each consumed slot is returned via release_buf_mask */
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(g_mock_zc_frames == 4 && m->frames_total == 4U);
    /* First frame was queued once before NEED_BUFS and pulled with in_bytes=0: ZERO duplicate submits */
    assert(g_mock_zc_inputs_submitted == 4 && g_mock_zc_pulls == 1);

    /* DRAIN through ZC: in_bytes=0 + IRIS_DECODE_FLAG_DRAIN on the attached ring */
    g_mock_drain_queue = 2;
    assert(m->lpVtbl->ProcessMessage(m, 1U /* DRAIN */, 0U) == S_OK);
    int drained = 0;
    while (m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK) { drained++; assert(drained <= 3); }
    assert(drained == 2 && g_mock_zc_frames == 6);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_NEED_MORE_INPUT);
    g_mock_drain_queue = 0;

    assert(m->lpVtbl->Release(m) == 0);
    assert(g_zc_gem_live == 0 && g_zc_kmt_close_cnt == 1);
    assert(g_mock_sessions_closed == sess_closed_before + 1);
    assert(mgr.ref_cnt == 1);

    /* ---- Part B: SET_D3D_MANAGER arriving AFTER SetOutputType still upgrades to ZC ---- */
    mock_zc_reset();
    DecMockMgr mgr2 = { &g_DecMgrVtbl, 1, 1 };
    IrisMft *m2 = iris_mft_create();
    assert(m2 != NULL);
    assert(m2->lpVtbl->SetInputType(m2, 0, (IMFMediaType *)&mt_h264, 0) == S_OK);
    g_mock_last_open_flags = 0xFFFFFFFFU;
    assert(m2->lpVtbl->SetOutputType(m2, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
    assert(g_mock_last_open_flags == 0U); /* plain session opened before the manager arrives */
    assert(m2->lpVtbl->ProcessMessage(m2, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mgr2) == S_OK);
    out_buf.cur = 0;
    assert(m2->lpVtbl->ProcessInput(m2, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m2->zc.session_zc == 1 && g_mock_last_open_flags == WIN_IRIS_OPEN_FLAG_EXTERNAL_OUT_BUFS);
    assert(g_mock_zc_frames == 1 && m2->zc.zc_frames == 1);
    assert(m2->lpVtbl->ProcessOutput(m2, 0, 1, &odb, &status) == S_OK);
    assert(out_buf.cur == sizeof(out_pix) && out_pix[0] == 0x7A);
    assert(m2->lpVtbl->Release(m2) == 0);
    assert(g_zc_gem_live == 0 && g_zc_kmt_close_cnt == 1);

    /* ---- Part C: ATTACH failure -> automatic seamless fallback to CPU DECODE_FRAME ---- */
    mock_zc_reset();
    g_mock_zc_fail_attach = 1;
    DecMockMgr mgr3 = { &g_DecMgrVtbl, 1, 1 };
    IrisMft *m3 = iris_mft_create();
    assert(m3 != NULL);
    assert(m3->lpVtbl->SetInputType(m3, 0, (IMFMediaType *)&mt_h264, 0) == S_OK);
    assert(m3->lpVtbl->ProcessMessage(m3, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mgr3) == S_OK);
    int sopen = g_mock_sessions_opened, sclose = g_mock_sessions_closed;
    assert(m3->lpVtbl->SetOutputType(m3, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
    assert(g_mock_last_open_flags == WIN_IRIS_OPEN_FLAG_EXTERNAL_OUT_BUFS);
    out_buf.cur = 0;
    int frames_before = g_mock_frames_decoded;
    assert(m3->lpVtbl->ProcessInput(m3, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m3->zc.session_zc == 0 && m3->zc.failed == 1);
    assert(g_mock_sessions_opened == sopen + 2 && g_mock_sessions_closed == sclose + 1);
    assert(g_mock_last_open_flags == 0U); /* fallback reopened a plain CPU session */
    assert(g_mock_zc_attach_calls == 1 && g_mock_zc_attaches == 0 && g_mock_zc_frames == 0);
    assert(g_zc_gem_live == 0 && g_zc_kmt_close_cnt == 1);
    assert(g_mock_frames_decoded == frames_before + 1); /* CPU DECODE_FRAME produced the frame */
    assert(m3->lpVtbl->ProcessOutput(m3, 0, 1, &odb, &status) == S_OK);
    assert(out_buf.cur == sizeof(out_pix) && out_pix[0] == 0x7A && out_pix[128 * 128] == 0x9C);
    assert(m3->lpVtbl->Release(m3) == 0);
    assert(mgr3.ref_cnt == 1);

    g_zc_host_hooks = NULL;
    mock_zc_reset();
    printf("mft_d3d11_zc_ring: GEM ring ATTACH/DECODE_ZC, release_buf_mask rotation, DRAIN, late manager reopen, ATTACH-fail CPU fallback: ok\n");
}

static void test_av1_invisible_frame_detect(void) {
    assert(!iris_av1_is_invisible_frame(NULL, 0U));
    assert(!iris_av1_is_invisible_frame(NULL, 8U));
    const uint8_t empty[1] = { 0 };
    assert(!iris_av1_is_invisible_frame(empty, 0U));

    /* Real SVT-AV1 320x240 keyframe: TD + SeqHdr + OBU_FRAME (show_frame=1) -> visible */
    assert(sizeof(g_TestAv1_320x240) > 16U);
    assert(!iris_av1_is_invisible_frame(g_TestAv1_320x240, (uint32_t)sizeof(g_TestAv1_320x240)));

    const uint8_t seq_001[] = { 0x0A, 0x01, 0x02 }; /* seq_profile=0, still=0, reduced_still_picture_header=0 */
    const uint8_t seq_reduced[] = { 0x0A, 0x01, 0x18 }; /* still=1, reduced_still_picture_header=1 */
    const uint8_t td[] = { 0x12, 0x00 };
    const uint8_t fh_invis[] = { 0x1A, 0x01, 0x20 }; /* OBU_FRAME_HEADER, show_existing=0, INTER, show_frame=0 */
    const uint8_t frame_invis[] = { 0x32, 0x01, 0x20 }; /* OBU_FRAME, show_existing=0, INTER, show_frame=0 */
    const uint8_t fh_visible_key[] = { 0x1A, 0x01, 0x10 }; /* OBU_FRAME_HEADER KEY_FRAME shown */
    const uint8_t frame_visible_key[] = { 0x32, 0x01, 0x10 }; /* OBU_FRAME KEY_FRAME shown */
    const uint8_t fh_show_existing[] = { 0x1A, 0x01, 0x80 }; /* show_existing_frame=1 */
    const uint8_t frame_show_existing[] = { 0x32, 0x01, 0x80 }; /* show_existing_frame=1 */
    const uint8_t meta_pad[] = { 0x2A, 0x02, 0x00, 0x00, 0x7A, 0x02, 0x00, 0x00 };
    uint8_t pkt[128];
    size_t n;

    /* Invisible alt-ref via OBU_FRAME_HEADER: TD + SeqHdr + FrameHeader compound packet -> true */
    n = 0; memcpy(pkt + n, td, sizeof(td)); n += sizeof(td);
    memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, fh_invis, sizeof(fh_invis)); n += sizeof(fh_invis);
    assert(iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    /* Invisible alt-ref via OBU_FRAME without TD -> true */
    n = 0; memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, frame_invis, sizeof(frame_invis)); n += sizeof(frame_invis);
    assert(iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    /* Non-frame OBUs (metadata + padding) skipped around an invisible frame */
    n = 0; memcpy(pkt + n, td, sizeof(td)); n += sizeof(td);
    memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, meta_pad, sizeof(meta_pad)); n += sizeof(meta_pad);
    memcpy(pkt + n, frame_invis, sizeof(frame_invis)); n += sizeof(frame_invis);
    assert(iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    /* Visible keyframe / show_existing_frame packets -> false */
    n = 0; memcpy(pkt + n, td, sizeof(td)); n += sizeof(td);
    memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, frame_visible_key, sizeof(frame_visible_key)); n += sizeof(frame_visible_key);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    n = 0; memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, fh_visible_key, sizeof(fh_visible_key)); n += sizeof(fh_visible_key);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    n = 0; memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, frame_show_existing, sizeof(frame_show_existing)); n += sizeof(frame_show_existing);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    n = 0; memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, fh_show_existing, sizeof(fh_show_existing)); n += sizeof(fh_show_existing);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    /* Reduced still picture header: frame header bits absent -> always fail-safe false */
    n = 0; memcpy(pkt + n, seq_reduced, sizeof(seq_reduced)); n += sizeof(seq_reduced);
    memcpy(pkt + n, frame_invis, sizeof(frame_invis)); n += sizeof(frame_invis);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    n = 0; memcpy(pkt + n, seq_reduced, sizeof(seq_reduced)); n += sizeof(seq_reduced);
    memcpy(pkt + n, frame_visible_key, sizeof(frame_visible_key)); n += sizeof(frame_visible_key);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    /* No sequence header OBU in packet -> ambiguous -> false */
    assert(!iris_av1_is_invisible_frame(frame_invis, sizeof(frame_invis)));

    /* Malformed / truncated OBUs -> false */
    const uint8_t forbid[] = { 0x8A, 0x01, 0x02 }; /* forbidden_bit set */
    assert(!iris_av1_is_invisible_frame(forbid, sizeof(forbid)));
    const uint8_t reserved[] = { 0x0B, 0x01, 0x02 }; /* reserved bit set */
    assert(!iris_av1_is_invisible_frame(reserved, sizeof(reserved)));
    const uint8_t trunc_hdr[] = { 0x0A };
    assert(!iris_av1_is_invisible_frame(trunc_hdr, sizeof(trunc_hdr)));
    const uint8_t trunc_size[] = { 0x0A, 0x05, 0x02 };
    assert(!iris_av1_is_invisible_frame(trunc_size, sizeof(trunc_size)));
    const uint8_t zero_payload[] = { 0x0A, 0x01, 0x02, 0x1A, 0x00 };
    assert(!iris_av1_is_invisible_frame(zero_payload, sizeof(zero_payload)));
    const uint8_t overlong_leb[] = { 0x0A, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x00 };
    assert(!iris_av1_is_invisible_frame(overlong_leb, sizeof(overlong_leb)));
    const uint8_t ext_trunc[] = { 0x0E };
    assert(!iris_av1_is_invisible_frame(ext_trunc, sizeof(ext_trunc)));

    /* Reserved/unknown OBU type -> false */
    const uint8_t unknown_obu[] = { 0x02, 0x01, 0x00 };
    n = 0; memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, unknown_obu, sizeof(unknown_obu)); n += sizeof(unknown_obu);
    memcpy(pkt + n, frame_invis, sizeof(frame_invis)); n += sizeof(frame_invis);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    /* Invisible frame + visible frame in same packet -> false */
    n = 0; memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, fh_invis, sizeof(fh_invis)); n += sizeof(fh_invis);
    memcpy(pkt + n, frame_visible_key, sizeof(frame_visible_key)); n += sizeof(frame_visible_key);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    /* Two frame OBUs (ambiguous/non-conformant) -> false */
    n = 0; memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, fh_invis, sizeof(fh_invis)); n += sizeof(fh_invis);
    memcpy(pkt + n, frame_invis, sizeof(frame_invis)); n += sizeof(frame_invis);
    assert(!iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    /* Valid extension header on invisible OBU_FRAME (type=6, ext=1, has_size=1 -> 0x36) -> true */
    const uint8_t frame_ext_invis[] = { 0x36, 0x00, 0x01, 0x20 };
    n = 0; memcpy(pkt + n, seq_001, sizeof(seq_001)); n += sizeof(seq_001);
    memcpy(pkt + n, frame_ext_invis, sizeof(frame_ext_invis)); n += sizeof(frame_ext_invis);
    assert(iris_av1_is_invisible_frame(pkt, (uint32_t)n));

    printf("av1_invisible_frame: visible keyframe, alt-ref show_frame=0, show_existing=1, TD+SeqHdr+Frame, reduced/malformed/truncated: ok\n");
}

static void test_mft_decode_order_pts_and_av1_11buf(void) {
    mock_zc_reset();
    g_zc_host_hooks = &g_zc_hooks;

    /* H.264 / HEVC B-frame streams: MUST NOT request DECODE_ORDER; display-order PTS preserved verbatim. */
    for (int c = 0; c < 2; c++) {
        mock_zc_reset();
        MockMT mt_in = { &g_MockMTVtbl, MFMediaType_Video_g,
                         c == 0 ? MFVideoFormat_H264_g : MFVideoFormat_HEVC_g,
                         (128ULL << 32) | 128ULL };
        MockMT mt_out = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
        DecMockMgr mgr = { &g_DecMgrVtbl, 1, 1 };
        IrisMft *m = iris_mft_create();
        assert(m != NULL);
        assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_in, 0) == S_OK);
        assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mgr) == S_OK);
        g_mock_last_open_flags = 0xFFFFFFFFU;
        assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_out, 0) == S_OK);
        assert(g_mock_last_open_flags == WIN_IRIS_OPEN_FLAG_EXTERNAL_OUT_BUFS);
        assert((g_mock_last_open_flags & WIN_IRIS_OPEN_FLAG_DECODE_ORDER) == 0U);
        assert(m->decode_order == 0);

        /* PTS out of decode-order sequence (typical B-frame display order) must pass through unchanged. */
        uint8_t in_pkt[] = { 0,0,0,1, 0x65,0x88,0x84,0x21 };
        const LONGLONG pts[4] = { 0, 333330, 166670, 499990 };
        for (int i = 0; i < 4; i++) {
            MockBuf in_buf = { &g_MockBufVtbl, in_pkt, sizeof(in_pkt), sizeof(in_pkt) };
            MockSample in_samp = { &g_MockSampVtbl, &in_buf, pts[i] };
            uint8_t out_pix[128 * 128 * 3 / 2];
            MockBuf out_buf = { &g_MockBufVtbl, out_pix, sizeof(out_pix), 0 };
            MockSample out_samp = { &g_MockSampVtbl, &out_buf, 0 };
            MFT_OUTPUT_DATA_BUFFER odb = { 0, (IMFSample *)&out_samp, 0, NULL };
            DWORD status = 0;
            assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
            assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
            assert(out_samp.ts == pts[i]);
        }
        assert(m->lpVtbl->Release(m) == 0);
        assert(g_zc_gem_live == 0 && g_iris_zc_live_bytes == 0ULL);
        assert(mgr.ref_cnt == 1);
    }

    /* VP9 has no picture reordering -> ZC session enables DECODE_ORDER. */
    {
        mock_zc_reset();
        MockMT mt_vp9 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_VP90_g, (128ULL << 32) | 128ULL };
        MockMT mt_nv12 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
        DecMockMgr mgr = { &g_DecMgrVtbl, 1, 1 };
        IrisMft *m = iris_mft_create();
        assert(m != NULL);
        assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_vp9, 0) == S_OK);
        assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mgr) == S_OK);
        g_mock_last_open_flags = 0xFFFFFFFFU;
        assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
        assert(g_mock_last_open_flags == (WIN_IRIS_OPEN_FLAG_EXTERNAL_OUT_BUFS | WIN_IRIS_OPEN_FLAG_DECODE_ORDER));
        assert(m->decode_order == 1);
        assert(m->lpVtbl->Release(m) == 0);
        assert(mgr.ref_cnt == 1);
    }

    /* Direct 4K P010 11-buffer ZC ring attach + mid-ring GEM allocation failure cleanup. */
    {
        mock_zc_reset();
        g_mock_crop_w = 3840U; g_mock_crop_h = 2160U; g_mock_return_p010 = 1;
        QcomIrisZcRing zr;
        memset(&zr, 0, sizeof(zr));
        zr.kmt_ready = 1;
        zr.h_device  = 0xA740U;
        uint32_t stride = 0U, height = 0U;
        assert(iris_zc_attach(&zr, (HANDLE)(uintptr_t)0x1234, 1U, 11U, 25067520U, &stride, &height) == 1);
        assert(zr.buf_count == 11U && zr.buf_size == 25067520U);
        assert(zr.bufs[10].gem_handle != 0U && zr.bufs[10].size == 25067520U);
        assert(stride == 7680U && height == 2176U);
        assert(g_mock_zc_sess[1].buf_count == 11U && g_mock_zc_sess[1].attached == 1);
        assert(g_zc_gem_live == 11 && g_iris_zc_live_bytes == 11ULL * 25067520ULL);
        iris_zc_release_ring(&zr);
        assert(g_zc_gem_live == 0 && g_iris_zc_live_bytes == 0ULL && zr.buf_count == 0U);
        zr.kmt_ready = 0;

        mock_zc_reset();
        g_mock_crop_w = 128U; g_mock_crop_h = 128U; g_mock_return_p010 = 0;
        g_mock_zc_fail_gem_at = 5; /* 5th GEM allocation fails after 4 succeeded */
        memset(&zr, 0, sizeof(zr));
        zr.kmt_ready = 1;
        zr.h_device  = 0xA740U;
        assert(iris_zc_attach(&zr, (HANDLE)(uintptr_t)0x1234, 1U, 11U, 65536U, NULL, NULL) == 0);
        assert(g_zc_gem_live == 0 && g_iris_zc_live_bytes == 0ULL && zr.buf_count == 0U);
        zr.kmt_ready = 0;
        g_mock_zc_fail_gem_at = 0;
    }

    /* MFT-level AV1: NEED_BUFS requests 11 BOs -> full 11-slot ring attaches and rotates cleanly. */
    {
        mock_zc_reset();
        g_mock_zc_min_bufs = 11U;
        MockMT mt_av1 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_AV1_g, (128ULL << 32) | 128ULL };
        MockMT mt_nv12 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
        DecMockMgr mgr = { &g_DecMgrVtbl, 1, 1 };
        IrisMft *m = iris_mft_create();
        assert(m != NULL);
        assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_av1, 0) == S_OK);
        assert(m->lpVtbl->ProcessMessage(m, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mgr) == S_OK);
        g_mock_last_open_flags = 0xFFFFFFFFU;
        assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
        assert(g_mock_last_open_flags == (WIN_IRIS_OPEN_FLAG_EXTERNAL_OUT_BUFS | WIN_IRIS_OPEN_FLAG_DECODE_ORDER));
        uint8_t in_pkt[] = { 0x12,0x00, 0x0A,0x01,0x02, 0x32,0x01,0x10 };
        uint32_t seen_mask = 0U;
        for (uint32_t i = 0; i < 13U; i++) {
            LONGLONG ts = (LONGLONG)1000000 + (LONGLONG)i * 166830;
            MockBuf in_buf = { &g_MockBufVtbl, in_pkt, sizeof(in_pkt), sizeof(in_pkt) };
            MockSample in_samp = { &g_MockSampVtbl, &in_buf, ts };
            uint8_t out_pix[128 * 128 * 3 / 2];
            MockBuf out_buf = { &g_MockBufVtbl, out_pix, sizeof(out_pix), 0 };
            MockSample out_samp = { &g_MockSampVtbl, &out_buf, 0 };
            MFT_OUTPUT_DATA_BUFFER odb = { 0, (IMFSample *)&out_samp, 0, NULL };
            DWORD status = 0;
            assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
            assert(m->zc.buf_count == 11U && g_mock_zc_sess[1].buf_count == 11U);
            assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
            assert(out_samp.ts == ts);
            assert(m->zc.last_buf_index < 11U);
            seen_mask |= (1U << m->zc.last_buf_index);
        }
        assert(seen_mask == 0x7FFU); /* all 11 ring slots used */
        assert(g_mock_zc_frames == 13 && m->zc.zc_frames == 13U);
        assert(g_mock_zc_inputs_submitted == 13 && g_mock_zc_pulls == 1); /* no duplicate keyframe submit */
        assert(m->lpVtbl->Release(m) == 0);
        assert(g_zc_gem_live == 0 && g_iris_zc_live_bytes == 0ULL);
        assert(mgr.ref_cnt == 1);
    }

    g_mock_zc_min_bufs = 3U;
    g_mock_crop_w = 128U; g_mock_crop_h = 128U; g_mock_return_p010 = 0;
    g_zc_host_hooks = NULL;
    mock_zc_reset();
    printf("mft_decode_order_pts_av1_11buf: H.264/HEVC no DECODE_ORDER + PTS intact, VP9/AV1 DECODE_ORDER, 4K AV1 11-BO ring, alloc-fail cleanup, 11-slot rotation: ok\n");
}

static void read_negotiated_output(IrisMft *m, GUID *sub, uint64_t *fsz, uint32_t *stride) {
    IMFMediaType *cur = NULL;
    assert(m->lpVtbl->GetOutputCurrentType(m, 0, &cur) == S_OK && cur != NULL);
    assert(cur->lpVtbl->GetGUID(cur, &MF_MT_SUBTYPE_g, sub) == S_OK);
    *fsz = 0;
    assert(cur->lpVtbl->GetUINT64(cur, &MF_MT_FRAME_SIZE_g, fsz) == S_OK);
    *stride = 0;
    assert(cur->lpVtbl->GetUINT32(cur, &MF_MT_DEFAULT_STRIDE_g, stride) == S_OK);
    assert(cur->lpVtbl->Release(cur) == 0);
}

static IMFMediaType *make_h264_mt_avcc(uint32_t w, uint32_t h) {
    IMFMediaType *mt = host_create_media_type();
    assert(mt != NULL);
    static const uint8_t avcc_hdr[] = {
        0x01, 0x64, 0x00, 0x1F, 0xFF, 0xE1,
        0x00, 0x04, 0x67, 0x64, 0x00, 0x1F,
        0x01,
        0x00, 0x03, 0x68, 0xEE, 0x3C
    };
    assert(mt->lpVtbl->SetGUID(mt, &MF_MT_MAJOR_TYPE_g, &MFMediaType_Video_g) == S_OK);
    assert(mt->lpVtbl->SetGUID(mt, &MF_MT_SUBTYPE_g, &MFVideoFormat_H264_g) == S_OK);
    assert(mt->lpVtbl->SetUINT64(mt, &MF_MT_FRAME_SIZE_g, ((uint64_t)w << 32) | (uint64_t)h) == S_OK);
    assert(mt->lpVtbl->SetBlob(mt, &MF_MT_MPEG_SEQUENCE_HEADER_g, avcc_hdr, (UINT32)sizeof(avcc_hdr)) == S_OK);
    return mt;
}

static void test_mft_flush_drain_seek_hardening(void) {
    mock_zc_reset();
    g_mock_return_p010 = 1;
    g_mock_crop_w = 1920U; g_mock_crop_h = 1080U;
    g_mock_drain_queue = 0;
    int sopen = g_mock_sessions_opened, sclose = g_mock_sessions_closed;
    int flushes0 = g_mock_flushes, drains0 = g_mock_drains;

    IrisMft *m = iris_mft_create();
    assert(m != NULL);
    IMFMediaType *in_mt = make_h264_mt_avcc(1920U, 1080U);
    assert(m->lpVtbl->SetInputType(m, 0, in_mt, 0) == S_OK);
    assert(in_mt->lpVtbl->Release(in_mt) == 1);
    MockMT mt_p010 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_P010_g, (1920ULL << 32) | 1080ULL };
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_p010, 0) == S_OK);

    uint32_t cap = 3840U * 1088U * 3U / 2U;
    uint8_t *out_pix = (uint8_t *)malloc(cap);
    assert(out_pix != NULL);
    uint8_t avcc_idr[] = { 0,0,0,4, 0x65,0x88,0x84,0x21 };
    static const uint8_t expect_s0[] = {
        0,0,0,1, 0x67,0x64,0x00,0x1F,
        0,0,0,1, 0x68,0xEE,0x3C,
        0,0,0,1, 0x65,0x88,0x84,0x21
    };
    MockBuf in_buf = { &g_MockBufVtbl, avcc_idr, sizeof(avcc_idr), sizeof(avcc_idr) };
    MockSample in_samp = { &g_MockSampVtbl, &in_buf, 100000 };
    MockBuf out_buf = { &g_MockBufVtbl, out_pix, cap, 0 };
    MockSample out_samp = { &g_MockSampVtbl, &out_buf, 0 };
    MFT_OUTPUT_DATA_BUFFER odb = { 0, (IMFSample *)&out_samp, 0, NULL };
    DWORD status = 0;

    /* Initial IDR: avcC SPS/PPS prepended; 1080p P010 frame decoded and raw-copied with padded stride 3840 */
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(g_mock_last_in_len == sizeof(expect_s0) && memcmp(g_mock_last_in, expect_s0, sizeof(expect_s0)) == 0);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(out_buf.cur == cap && out_pix[0] == 0x62 && out_pix[3840U * 1088U] == 0xB4);
    assert(out_samp.ts == 100000);

    /* Queue a pending decoded frame then FLUSH: stale frame dropped, extradata re-armed, no old PTS */
    in_samp.ts = 1200000;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->have_frame == 1);
    assert(m->lpVtbl->ProcessMessage(m, 0U /* FLUSH */, 0U) == S_OK);
    assert(g_mock_flushes == flushes0 + 1);
    assert(m->have_frame == 0 && m->extradata_sent == 0 && m->format_changed == 0 && m->draining == 0);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_NEED_MORE_INPUT);

    /* Seek resync: next IDR must carry Annex-B SPS/PPS again and produce the fresh PTS with zero stale frame */
    in_samp.ts = 2000000;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(g_mock_last_in_len == sizeof(expect_s0) && memcmp(g_mock_last_in, expect_s0, sizeof(expect_s0)) == 0);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(out_samp.ts == 2000000 && out_buf.cur == cap && out_pix[0] == 0x62);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_NEED_MORE_INPUT);

    /* DRAIN: all remaining FIFO frames delivered monotonically, then NEED_MORE_INPUT with draining clear */
    g_mock_drain_queue = 2;
    assert(m->lpVtbl->ProcessMessage(m, 1U /* DRAIN */, 0U) == S_OK);
    assert(g_mock_drains == drains0 + 1 && m->draining == 1);
    int drained = 0;
    LONGLONG last_drain_ts = 0;
    HRESULT dhr = S_OK;
    while ((dhr = m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status)) == S_OK) {
        drained++;
        assert(out_buf.cur == cap && out_pix[0] == 0x62);
        assert(out_samp.ts > last_drain_ts);
        last_drain_ts = out_samp.ts;
        assert(drained <= 3);
    }
    assert(drained == 2 && dhr == MF_E_TRANSFORM_NEED_MORE_INPUT);
    assert(m->draining == 0 && m->have_frame == 0);
    g_mock_drain_queue = 0;

    /* DRAIN immediately followed by FLUSH (seek during drain): zero deadlock, stale queue discarded */
    g_mock_drain_queue = 3;
    assert(m->lpVtbl->ProcessMessage(m, 1U /* DRAIN */, 0U) == S_OK);
    assert(m->lpVtbl->ProcessMessage(m, 0U /* FLUSH */, 0U) == S_OK);
    assert(m->draining == 0 && m->have_frame == 0);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_NEED_MORE_INPUT);
    g_mock_drain_queue = 0;
    /* Post-flush seek IDR still decodes cleanly (session not stuck in drain/paused state) */
    in_samp.ts = 3000000;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK && out_samp.ts == 3000000);

    assert(m->lpVtbl->Release(m) == 0);
    assert(g_mock_sessions_opened == sopen + 1 && g_mock_sessions_closed == sclose + 1);
    free(out_pix);
    g_mock_return_p010 = 0; g_mock_crop_w = 128U; g_mock_crop_h = 128U;
    mock_zc_reset();
    printf("mft_flush_drain_seek: FLUSH drops pending frame, re-arms avcC, DRAIN FIFO, DRAIN+FLUSH deadlock-free, IDR resync: ok\n");
}

static void test_mft_abr_1080p_to_4k_p010_and_conversions(void) {
    mock_zc_reset();
    g_mock_return_p010 = 0;
    g_mock_crop_w = 1920U; g_mock_crop_h = 1080U;
    g_mock_drain_queue = 0;

    IrisMft *m = iris_mft_create();
    assert(m != NULL);
    MockMT mt_hevc = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_HEVC_g, (1920ULL << 32) | 1080ULL };
    MockMT mt_p010 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_P010_g, (1920ULL << 32) | 1080ULL };
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_hevc, 0) == S_OK);

    /* Before first frame native format unknown (=NV12): idx0 NV12, idx1 P010; target P010 must be current type */
    IMFMediaType *avail0 = NULL, *avail1 = NULL;
    GUID sub = {0}; uint64_t fsz = 0; uint32_t stride = 0;
    assert(m->lpVtbl->GetOutputAvailableType(m, 0, 0, &avail0) == S_OK);
    assert(avail0->lpVtbl->GetGUID(avail0, &MF_MT_SUBTYPE_g, &sub) == S_OK && guid_eq(&sub, &MFVideoFormat_NV12_g));
    assert(avail0->lpVtbl->GetUINT32(avail0, &MF_MT_DEFAULT_STRIDE_g, &stride) == S_OK && stride == 1920U);
    assert(avail0->lpVtbl->Release(avail0) == 0);
    assert(m->lpVtbl->GetOutputAvailableType(m, 0, 1, &avail1) == S_OK);
    assert(avail1->lpVtbl->GetGUID(avail1, &MF_MT_SUBTYPE_g, &sub) == S_OK && guid_eq(&sub, &MFVideoFormat_P010_g));
    assert(avail1->lpVtbl->GetUINT32(avail1, &MF_MT_DEFAULT_STRIDE_g, &stride) == S_OK && stride == 3840U);
    assert(avail1->lpVtbl->Release(avail1) == 0);

    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_p010, 0) == S_OK);
    read_negotiated_output(m, &sub, &fsz, &stride);
    assert(guid_eq(&sub, &MFVideoFormat_P010_g) && fsz == ((1920ULL << 32) | 1080ULL) && stride == 3840U);
    MFT_OUTPUT_STREAM_INFO osi;
    assert(m->lpVtbl->GetOutputStreamInfo(m, 0, &osi) == S_OK);
    const uint32_t cap1080p = 3840U * 1088U * 3U / 2U;
    assert(osi.cbSize == cap1080p && osi.cbAlignment == 256U);

    uint8_t *out_buf_mem = (uint8_t *)malloc(cap1080p);
    assert(out_buf_mem != NULL);
    uint8_t hevc_idr[] = { 0,0,0,1, 0x26,0x01,0xAF,0x02 };
    MockBuf in_buf = { &g_MockBufVtbl, hevc_idr, sizeof(hevc_idr), sizeof(hevc_idr) };
    MockSample in_samp = { &g_MockSampVtbl, &in_buf, 100000 };
    MockBuf out_buf = { &g_MockBufVtbl, out_buf_mem, cap1080p, 0 };
    MockSample out_samp = { &g_MockSampVtbl, &out_buf, 0 };
    MFT_OUTPUT_DATA_BUFFER odb = { 0, (IMFSample *)&out_samp, 0, NULL };
    DWORD status = 0;

    /* 1080p NV12 bitstream -> P010 output: transparent conversion, NO spurious first-frame STREAM_CHANGE */
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    memset(out_buf_mem, 0xCC, cap1080p);
    out_buf.cur = 0;
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(out_samp.ts == 100000 && out_buf.cur == cap1080p);
    assert(out_buf_mem[0] == 0x00 && out_buf_mem[1] == 0x7A && out_buf_mem[2] == 0x00 && out_buf_mem[3] == 0x7A);
    assert(out_buf_mem[2U * 1919U] == 0x00 && out_buf_mem[2U * 1919U + 1U] == 0x7A);
    /* Active 1080 Y rows processed; 8 padding rows (1080..1087) stay untouched; UV starts at stride*scanline */
    assert(out_buf_mem[3840U * 1079U] == 0x00 && out_buf_mem[3840U * 1079U + 1U] == 0x7A);
    assert(out_buf_mem[3840U * 1080U] == 0xCC);
    assert(out_buf_mem[3840U * 1087U] == 0xCC);
    assert(out_buf_mem[3840U * 1088U] == 0x00 && out_buf_mem[3840U * 1088U + 1U] == 0x9C);
    assert(out_buf_mem[3840U * 1088U + 3840U * 539U + 3838U] == 0x00);
    assert(out_buf_mem[3840U * 1088U + 3840U * 539U + 3839U] == 0x9C);

    /* ABR 1080p -> 4K60 P010 mid-stream: MFT grows IO buffer, pulls retained frame, reports STREAM_CHANGE */
    g_mock_crop_w = 3840U; g_mock_crop_h = 2160U; g_mock_return_p010 = 1;
    in_samp.ts = 200000;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->format_changed == 1 && m->have_frame == 1);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_STREAM_CHANGE);
    assert(status == 0 && odb.dwStatus == MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE);
    assert(m->format_changed == 1 && m->out_type_set == 0);
    /* Retrying ProcessOutput without SetOutputType must keep returning STREAM_CHANGE, never write stale sample */
    uint8_t sentinel = out_buf_mem[0];
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == MF_E_TRANSFORM_STREAM_CHANGE);
    assert(odb.dwStatus == MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE && out_buf_mem[0] == sentinel && out_samp.ts == 100000);
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == MF_E_TRANSFORM_TYPE_NOT_SET);
    assert(m->lpVtbl->GetOutputCurrentType(m, 0, &avail0) == MF_E_TRANSFORM_TYPE_NOT_SET);

    /* New native format is P010 4K60: idx0 P010 stride 7680, idx1 NV12 stride 3840 */
    assert(m->lpVtbl->GetOutputAvailableType(m, 0, 0, &avail0) == S_OK);
    assert(avail0->lpVtbl->GetGUID(avail0, &MF_MT_SUBTYPE_g, &sub) == S_OK && guid_eq(&sub, &MFVideoFormat_P010_g));
    assert(avail0->lpVtbl->GetUINT64(avail0, &MF_MT_FRAME_SIZE_g, &fsz) == S_OK && fsz == ((3840ULL << 32) | 2160ULL));
    assert(avail0->lpVtbl->GetUINT32(avail0, &MF_MT_DEFAULT_STRIDE_g, &stride) == S_OK && stride == 7680U);
    assert(m->lpVtbl->SetOutputType(m, 0, avail0, 0) == S_OK);
    assert(avail0->lpVtbl->Release(avail0) == 0);
    read_negotiated_output(m, &sub, &fsz, &stride);
    assert(guid_eq(&sub, &MFVideoFormat_P010_g) && fsz == ((3840ULL << 32) | 2160ULL) && stride == 7680U);
    assert(m->lpVtbl->GetOutputStreamInfo(m, 0, &osi) == S_OK);
    const uint32_t cap4k_p010 = 7680U * 2176U * 3U / 2U;
    assert(osi.cbSize == cap4k_p010 && osi.cbAlignment == 256U);

    uint8_t *out4k = (uint8_t *)malloc(cap4k_p010);
    assert(out4k != NULL);
    memset(out4k, 0xCC, cap4k_p010);
    MockBuf out_buf4 = { &g_MockBufVtbl, out4k, cap4k_p010, 0 };
    MockSample out_samp4 = { &g_MockSampVtbl, &out_buf4, 0 };
    MFT_OUTPUT_DATA_BUFFER odb4 = { 0, (IMFSample *)&out_samp4, 0, NULL };
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb4, &status) == S_OK);
    assert(out_samp4.ts == 200000 && out_buf4.cur == cap4k_p010);
    assert(out4k[0] == 0x62 && out4k[7680U * 2160U - 1U] == 0x62);
    assert(out4k[7680U * 2176U] == 0xB4 && out4k[cap4k_p010 - 1U] == 0xB4);

    /* Alternate output format NV12 on native P010 4K60: P010->NV12 conversion, no STREAM_CHANGE */
    assert(m->lpVtbl->GetOutputAvailableType(m, 0, 1, &avail1) == S_OK);
    assert(avail1->lpVtbl->GetGUID(avail1, &MF_MT_SUBTYPE_g, &sub) == S_OK && guid_eq(&sub, &MFVideoFormat_NV12_g));
    assert(avail1->lpVtbl->GetUINT32(avail1, &MF_MT_DEFAULT_STRIDE_g, &stride) == S_OK && stride == 3840U);
    assert(m->lpVtbl->SetOutputType(m, 0, avail1, 0) == S_OK);
    assert(avail1->lpVtbl->Release(avail1) == 0);
    read_negotiated_output(m, &sub, &fsz, &stride);
    assert(guid_eq(&sub, &MFVideoFormat_NV12_g) && fsz == ((3840ULL << 32) | 2160ULL) && stride == 3840U);
    assert(m->lpVtbl->GetOutputStreamInfo(m, 0, &osi) == S_OK);
    const uint32_t cap4k_nv12 = 3840U * 2176U * 3U / 2U;
    assert(osi.cbSize == cap4k_nv12 && osi.cbAlignment == 64U);

    uint8_t *out_nv12 = (uint8_t *)malloc(cap4k_nv12);
    assert(out_nv12 != NULL);
    memset(out_nv12, 0xCC, cap4k_nv12);
    MockBuf out_buf_nv = { &g_MockBufVtbl, out_nv12, cap4k_nv12, 0 };
    MockSample out_samp_nv = { &g_MockSampVtbl, &out_buf_nv, 0 };
    MFT_OUTPUT_DATA_BUFFER odb_nv = { 0, (IMFSample *)&out_samp_nv, 0, NULL };
    in_samp.ts = 300000;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb_nv, &status) == S_OK);
    assert(out_samp_nv.ts == 300000 && out_buf_nv.cur == cap4k_nv12);
    assert(out_nv12[0] == 0x62 && out_nv12[3839U] == 0x62);
    assert(out_nv12[3840U * 2159U + 3839U] == 0x62);
    assert(out_nv12[3840U * 2160U] == 0xCC); /* 16 padding rows untouched before UV */
    assert(out_nv12[3840U * 2176U] == 0xB4);
    assert(out_nv12[3840U * 2176U + 3840U * 1079U + 3839U] == 0xB4);

    /* Seek/FLUSH while a mid-stream DRC STREAM_CHANGE is pending: cancel change, restore negotiated output
     * type/geometry cleanly (out_type_set re-armed) and accept next IDR without deadlock/STREAM_CHANGE loop. */
    g_mock_crop_w = 1920U; g_mock_crop_h = 1080U; g_mock_return_p010 = 1;
    in_samp.ts = 400000;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->format_changed == 1);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb_nv, &status) == MF_E_TRANSFORM_STREAM_CHANGE);
    assert(m->format_changed == 1 && m->out_type_set == 0);
    assert(m->lpVtbl->ProcessMessage(m, 0U /* FLUSH */, 0U) == S_OK);
    assert(m->format_changed == 0 && m->have_frame == 0 && m->out_type_set == 1);
    assert(m->width == 3840U && m->height == 2160U && m->dec_is_p010 == 1);
    DWORD ost = 1;
    assert(m->lpVtbl->GetOutputStatus(m, &ost) == S_OK && ost == 0U);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb_nv, &status) == MF_E_TRANSFORM_NEED_MORE_INPUT);
    g_mock_crop_w = 3840U; g_mock_crop_h = 2160U; g_mock_return_p010 = 1;
    in_samp.ts = 500000;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    memset(out_nv12, 0xCC, cap4k_nv12);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb_nv, &status) == S_OK);
    assert(out_samp_nv.ts == 500000 && out_nv12[0] == 0x62 && out_nv12[3840U * 2176U] == 0xB4);

    assert(m->lpVtbl->Release(m) == 0);
    free(out_buf_mem); free(out4k); free(out_nv12);
    g_mock_return_p010 = 0; g_mock_crop_w = 128U; g_mock_crop_h = 128U;
    mock_zc_reset();
    printf("mft_abr_p010: 1080p NV12->P010, ABR to 4K60 P010 (stride 7680/scanline 2176/UV offset), P010->NV12 alternate, FLUSH cancels pending DRC: ok\n");
}

static void test_mft_cross_format_d3d11_and_2d_upload(void) {
    mock_zc_reset();
    g_mock_crop_w = 128U; g_mock_crop_h = 128U; g_mock_drain_queue = 0;
    uint8_t pkt[] = { 0,0,0,1, 0x65,0x88,0x84,0x21 };
    MockBuf in_buf = { &g_MockBufVtbl, pkt, sizeof(pkt), sizeof(pkt) };
    MockSample in_samp = { &g_MockSampVtbl, &in_buf, 610000 };
    MFT_OUTPUT_DATA_BUFFER odb = { 0, NULL, 0, NULL };
    DWORD status = 0;

    /* (a) NV12 native bitstream -> P010 IMFDXGIBuffer staging texture (direct Map, NV12->P010 convert) */
    g_mock_return_p010 = 0;
    IrisMft *m = iris_mft_create();
    assert(m != NULL);
    MockMT mt_h264 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_H264_g, (128ULL << 32) | 128ULL };
    MockMT mt_p010 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_P010_g, (128ULL << 32) | 128ULL };
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_h264, 0) == S_OK);
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_p010, 0) == S_OK);
    DecCtx dctx = { &g_DecCtxVtbl, 1, 0, 0, 0 };
    DecDev ddev = { &g_DecDevVtbl, 1, 0, &dctx };
    uint32_t pitch = 320U;
    size_t tsz = (size_t)pitch * 128U * 3U / 2U;
    uint8_t *tpix = (uint8_t *)calloc(1, tsz);
    assert(tpix != NULL);
    DecTex dst_tex = {
        &g_DecTexVtbl, 1, 0, &ddev,
        { 128U, 128U, 1U, 1U, DXGI_FORMAT_P010, 1U, 0U, QCOM_D3D11_USAGE_STAGING, 0U, QCOM_D3D11_CPU_ACCESS_WRITE, 0U },
        pitch, tpix, tsz
    };
    DecDxgiBuf dxgi_out = { &g_DecDxgiMBVtbl, &g_DecDxgiVtbl, 1, &dst_tex };
    DecGenSamp out_s = { &g_DecGenSampVtbl, (IMFMediaBuffer *)&dxgi_out, &dxgi_out.ref_cnt, 0 };
    odb.pSample = (IMFSample *)&out_s;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(ddev.staging_created == 0 && dctx.map_calls == 1 && dctx.unmap_calls == 1 && dctx.copy_calls == 0);
    assert(tpix[0] == 0x00 && tpix[1] == 0x7A && tpix[2] == 0x00 && tpix[3] == 0x7A);
    assert(tpix[pitch * 128U] == 0x00 && tpix[pitch * 128U + 1U] == 0x9C);
    assert(out_s.ts == 610000 && dxgi_out.ref_cnt == 1 && dst_tex.ref_cnt == 1);
    assert(m->lpVtbl->Release(m) == 0);
    free(tpix);

    /* (b) P010 native bitstream -> NV12 IMFDXGIBuffer staging texture (direct Map, P010->NV12 convert) */
    g_mock_return_p010 = 1;
    m = iris_mft_create();
    assert(m != NULL);
    MockMT mt_nv12 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_h264, 0) == S_OK);
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
    DecCtx dctx2 = { &g_DecCtxVtbl, 1, 0, 0, 0 };
    DecDev ddev2 = { &g_DecDevVtbl, 1, 0, &dctx2 };
    uint32_t pitch_nv = 192U;
    size_t tsz_nv = (size_t)pitch_nv * 128U * 3U / 2U;
    uint8_t *tpix_nv = (uint8_t *)calloc(1, tsz_nv);
    assert(tpix_nv != NULL);
    DecTex dst_tex_nv = {
        &g_DecTexVtbl, 1, 0, &ddev2,
        { 128U, 128U, 1U, 1U, DXGI_FORMAT_NV12, 1U, 0U, QCOM_D3D11_USAGE_STAGING, 0U, QCOM_D3D11_CPU_ACCESS_WRITE, 0U },
        pitch_nv, tpix_nv, tsz_nv
    };
    DecDxgiBuf dxgi_nv = { &g_DecDxgiMBVtbl, &g_DecDxgiVtbl, 1, &dst_tex_nv };
    DecGenSamp out_s2 = { &g_DecGenSampVtbl, (IMFMediaBuffer *)&dxgi_nv, &dxgi_nv.ref_cnt, 0 };
    odb.pSample = (IMFSample *)&out_s2;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(ddev2.staging_created == 0 && dctx2.map_calls == 1 && dctx2.unmap_calls == 1 && dctx2.copy_calls == 0);
    assert(tpix_nv[0] == 0x62 && tpix_nv[127] == 0x62 && tpix_nv[128] == 0x00);
    assert(tpix_nv[pitch_nv * 127U + 127U] == 0x62 && tpix_nv[pitch_nv * 127U + 128U] == 0x00);
    assert(tpix_nv[pitch_nv * 128U] == 0xB4 && tpix_nv[pitch_nv * 128U + 127U] == 0xB4);
    assert(out_s2.ts == 610000);
    assert(m->lpVtbl->Release(m) == 0);
    free(tpix_nv);

    /* (c) NV12 native -> P010 IMF2DBuffer (Lock2D/Unlock2D, conversion + SetCurrentLength) */
    g_mock_return_p010 = 0;
    m = iris_mft_create();
    assert(m != NULL);
    assert(m->lpVtbl->SetInputType(m, 0, (IMFMediaType *)&mt_h264, 0) == S_OK);
    assert(m->lpVtbl->SetOutputType(m, 0, (IMFMediaType *)&mt_p010, 0) == S_OK);
    uint32_t p2d = 320U;
    size_t sz2d = (size_t)p2d * 128U * 3U / 2U;
    uint8_t *pix2d = (uint8_t *)calloc(1, sz2d);
    assert(pix2d != NULL);
    Dec2dBuf mb2d = { &g_Dec2dMBVtbl, &g_Dec2dVtbl, 1, 0, 0, pix2d, (int32_t)p2d, 0 };
    DecGenSamp s2d = { &g_DecGenSampVtbl, (IMFMediaBuffer *)&mb2d, &mb2d.ref_cnt, 0 };
    odb.pSample = (IMFSample *)&s2d;
    assert(m->lpVtbl->ProcessInput(m, 0, (IMFSample *)&in_samp, 0) == S_OK);
    assert(m->lpVtbl->ProcessOutput(m, 0, 1, &odb, &status) == S_OK);
    assert(mb2d.lock_cnt == 1 && mb2d.unlock_cnt == 1 && mb2d.ref_cnt == 1);
    assert(mb2d.cur_len == (DWORD)sz2d);
    assert(pix2d[0] == 0x00 && pix2d[1] == 0x7A && pix2d[2U * 127U + 1U] == 0x7A);
    assert(pix2d[p2d * 128U] == 0x00 && pix2d[p2d * 128U + 1U] == 0x9C);
    assert(s2d.ts == 610000);
    assert(m->lpVtbl->Release(m) == 0);
    free(pix2d);

    g_mock_return_p010 = 0; g_mock_crop_w = 128U; g_mock_crop_h = 128U;
    mock_zc_reset();
    printf("mft_cross_format_d3d11_2d: NV12->P010 & P010->NV12 texture upload + IMF2DBuffer conversion/stride: ok\n");
}

static void test_mft_zc_budget_ring_preserve_and_multi_tab(void) {
    mock_zc_reset();
    g_zc_host_hooks = &g_zc_hooks;
    g_mock_crop_w = 128U; g_mock_crop_h = 128U; g_mock_return_p010 = 1;
    g_mock_zc_min_bufs = 3U;
    g_mock_drain_queue = 0;

    /* 1. Ring budget rejection never clamps below firmware min_count */
    QcomIrisZcRing z1;
    memset(&z1, 0, sizeof(z1));
    z1.kmt_ready = 1; z1.h_device = 0xA740U;
    assert(iris_zc_attach(&z1, (HANDLE)(uintptr_t)0x1234U, 1U, 16U, 64ULL * 1024ULL * 1024ULL, NULL, NULL) == 0);
    assert(g_zc_gem_live == 0 && g_iris_zc_live_bytes == 0ULL && z1.buf_count == 0U);

    /* 2. Valid attach succeeds; process-budget refusal declines without downgrade or GEM leak */
    assert(iris_zc_attach(&z1, (HANDLE)(uintptr_t)0x1234U, 1U, 11U, 65536U, NULL, NULL) == 1);
    const uint64_t ring11 = 11ULL * 65536ULL;
    assert(z1.buf_count == 11U && z1.buf_size == 65536U && g_zc_gem_live == 11 && g_iris_zc_live_bytes == ring11);
    uint32_t old_handle0 = z1.bufs[0].gem_handle;
    QcomIrisZcRing z2;
    memset(&z2, 0, sizeof(z2));
    z2.kmt_ready = 1; z2.h_device = 0xA740U;
    g_iris_zc_live_bytes = QCOM_IRIS_ZC_PROC_BUDGET_BYTES - 65536ULL;
    assert(iris_zc_attach(&z2, (HANDLE)(uintptr_t)0x1234U, 1U, 11U, 65536U, NULL, NULL) == 0);
    assert(z2.buf_count == 0U && z2.reserved_bytes == 0ULL && g_zc_gem_live == 11);
    g_iris_zc_live_bytes = ring11;

    /* 3. Failed ATTACH ioctl preserves the old live ring untouched (no UAF/leak/double-free) */
    g_mock_zc_fail_attach = 1;
    assert(iris_zc_attach(&z1, (HANDLE)(uintptr_t)0x1234U, 1U, 11U, 65536U, NULL, NULL) == 0);
    assert(z1.buf_count == 11U && z1.attached == 1 && z1.bufs[0].gem_handle == old_handle0);
    assert(g_iris_zc_live_bytes == ring11 && g_zc_gem_live == 11 && g_zc_kmt_close_cnt == 0);
    g_mock_zc_fail_attach = 0;

    /* 4. Successful re-ATTACH swaps rings atomically: old GEMs closed, new GEMs live, accounting exact */
    assert(iris_zc_attach(&z1, (HANDLE)(uintptr_t)0x1234U, 1U, 11U, 81920U, NULL, NULL) == 1);
    assert(z1.buf_count == 11U && z1.bufs[0].gem_handle != old_handle0 && g_zc_gem_live == 11);
    assert(g_iris_zc_live_bytes == 11ULL * 81920ULL);
    iris_zc_release_ring(&z1);
    assert(g_zc_gem_live == 0 && g_iris_zc_live_bytes == 0ULL && z1.buf_count == 0U);
    z1.kmt_ready = 0;

    /* 5. 4 simultaneous video tabs (AV1 11-BO ring each): 3 fit ZC budget, 4th declines ZC and falls back to
     * clean CPU session decode with zero GEM/session leaks. */
    mock_zc_reset();
    g_mock_multi_sess = 1;
    g_zc_host_hooks = &g_zc_hooks;
    g_mock_zc_min_bufs = 11U;
    g_mock_crop_w = 128U; g_mock_crop_h = 128U; g_mock_return_p010 = 1;
    MockMT mt_av1 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_AV1_g, (128ULL << 32) | 128ULL };
    MockMT mt_nv12 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_NV12_g, (128ULL << 32) | 128ULL };
    MockMT mt_p010 = { &g_MockMTVtbl, MFMediaType_Video_g, MFVideoFormat_P010_g, (128ULL << 32) | 128ULL };
    uint8_t av1_pkt[] = { 0x12,0x00, 0x0A,0x01,0x02, 0x32,0x01,0x10 };
    DecMockMgr mgr[3];
    IrisMft *tabs[3];
    int sopen_before = g_mock_sessions_opened, sclose_before = g_mock_sessions_closed;
    uint8_t tab_out[3][256 * 128 * 3 / 2];
    for (int i = 0; i < 3; i++) {
        mgr[i] = (DecMockMgr){ &g_DecMgrVtbl, 1, 1 };
        tabs[i] = iris_mft_create();
        assert(tabs[i] != NULL);
        assert(tabs[i]->lpVtbl->SetInputType(tabs[i], 0, (IMFMediaType *)&mt_av1, 0) == S_OK);
        assert(tabs[i]->lpVtbl->ProcessMessage(tabs[i], QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mgr[i]) == S_OK);
        assert(tabs[i]->lpVtbl->SetOutputType(tabs[i], 0, (IMFMediaType *)&mt_p010, 0) == S_OK);
        MockBuf ib = { &g_MockBufVtbl, av1_pkt, sizeof(av1_pkt), sizeof(av1_pkt) };
        MockSample is = { &g_MockSampVtbl, &ib, 100000 + i * 1000 };
        assert(tabs[i]->lpVtbl->ProcessInput(tabs[i], 0, (IMFSample *)&is, 0) == S_OK);
        MockBuf ob = { &g_MockBufVtbl, tab_out[i], sizeof(tab_out[i]), 0 };
        MockSample os = { &g_MockSampVtbl, &ob, 0 };
        MFT_OUTPUT_DATA_BUFFER od = { 0, (IMFSample *)&os, 0, NULL };
        DWORD st = 0;
        assert(tabs[i]->lpVtbl->ProcessOutput(tabs[i], 0, 1, &od, &st) == S_OK);
        assert(tabs[i]->zc.session_zc == 1 && tabs[i]->zc.buf_count == 11U && ob.cur == sizeof(tab_out[i]));
    }
    const uint32_t ring_bytes = 11U * 49152U; /* 128x128 P010 = 256*128*3/2 = 49152 */
    assert(g_mock_zc_attaches == 3 && g_zc_gem_live == 33);
    assert(g_iris_zc_live_bytes == 3ULL * ring_bytes);
    assert(g_mock_zc_inputs_submitted == 3 && g_mock_zc_frames == 3);

    /* Exhaust process budget just before tab 4 */
    uint64_t real_live = g_iris_zc_live_bytes;
    g_iris_zc_live_bytes = QCOM_IRIS_ZC_PROC_BUDGET_BYTES - 60000ULL;
    DecMockMgr mgr4 = { &g_DecMgrVtbl, 1, 1 };
    IrisMft *tab4 = iris_mft_create();
    assert(tab4 != NULL);
    assert(tab4->lpVtbl->SetInputType(tab4, 0, (IMFMediaType *)&mt_av1, 0) == S_OK);
    assert(tab4->lpVtbl->ProcessMessage(tab4, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mgr4) == S_OK);
    assert(tab4->lpVtbl->SetOutputType(tab4, 0, (IMFMediaType *)&mt_p010, 0) == S_OK);
    assert(tab4->zc.session_zc == 1 && g_mock_sessions_opened == sopen_before + 4 && g_mock_sessions_closed == sclose_before);
    int open_t4 = g_mock_sessions_opened, close_t4 = g_mock_sessions_closed;
    int attaches_t4 = g_mock_zc_attaches;
    MockBuf ib4 = { &g_MockBufVtbl, av1_pkt, sizeof(av1_pkt), sizeof(av1_pkt) };
    MockSample is4 = { &g_MockSampVtbl, &ib4, 444400 };
    assert(tab4->lpVtbl->ProcessInput(tab4, 0, (IMFSample *)&is4, 0) == S_OK);
    assert(tab4->zc.session_zc == 0 && tab4->zc.failed == 1 && tab4->zc.attached == 0);
    assert(g_mock_zc_attaches == attaches_t4); /* attach ioctl never issued after budget refusal */
    assert(g_mock_sessions_opened == open_t4 + 1 && g_mock_sessions_closed == close_t4 + 1);
    assert(g_mock_last_open_flags == 0U); /* clean plain CPU session fallback */
    uint8_t tab4_out[256 * 128 * 3 / 2];
    MockBuf ob4 = { &g_MockBufVtbl, tab4_out, sizeof(tab4_out), 0 };
    MockSample os4 = { &g_MockSampVtbl, &ob4, 0 };
    MFT_OUTPUT_DATA_BUFFER od4 = { 0, (IMFSample *)&os4, 0, NULL };
    DWORD st4 = 0;
    assert(tab4->lpVtbl->ProcessOutput(tab4, 0, 1, &od4, &st4) == S_OK);
    assert(ob4.cur == sizeof(tab4_out) && tab4_out[0] == 0x62 && tab4_out[256U * 128U] == 0xB4);
    assert(os4.ts == 444400);

    /* Restore budget accounting and tear down all tabs -> zero GEM / budget / session leaks */
    g_iris_zc_live_bytes = real_live;
    for (int i = 0; i < 3; i++) {
        assert(tabs[i]->lpVtbl->Release(tabs[i]) == 0);
        assert(mgr[i].ref_cnt == 1);
    }
    assert(g_zc_gem_live == 0 && g_iris_zc_live_bytes == 0ULL);
    assert(tab4->lpVtbl->Release(tab4) == 0 && mgr4.ref_cnt == 1);
    assert(g_mock_sessions_opened == g_mock_sessions_closed);
    assert(g_mock_zc_frames == 3); /* 4th tab decoded via CPU mock, no phantom ZC frame */

    /* 6. SET_D3D_MANAGER replacement before frame 0 tears down old ZC session/KMT and re-probes new manager;
     * removing the manager falls back to a plain CPU session cleanly. */
    mock_zc_reset();
    g_zc_host_hooks = &g_zc_hooks;
    g_mock_zc_min_bufs = 3U;
    g_mock_crop_w = 128U; g_mock_crop_h = 128U; g_mock_return_p010 = 0;
    DecMockMgr ma = { &g_DecMgrVtbl, 1, 1 };
    DecMockMgr mb = { &g_DecMgrVtbl, 1, 1 };
    IrisMft *ms = iris_mft_create();
    assert(ms != NULL);
    assert(ms->lpVtbl->SetInputType(ms, 0, (IMFMediaType *)&mt_av1, 0) == S_OK);
    assert(ms->lpVtbl->ProcessMessage(ms, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&ma) == S_OK && ma.ref_cnt == 2);
    assert(ms->lpVtbl->SetOutputType(ms, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
    assert(ms->zc.session_zc == 1 && g_zc_kmt_open_cnt == 1 && g_zc_kmt_close_cnt == 0);
    int mgr_had_frames0_close = g_mock_sessions_closed;
    assert(ms->lpVtbl->ProcessMessage(ms, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mb) == S_OK);
    assert(ma.ref_cnt == 1 && mb.ref_cnt == 2 && ms->dxgi_mgr == (QcomMfDxgiDeviceManager *)&mb);
    assert(ms->session_handle == 0U && ms->zc.session_zc == 0 && ms->zc.kmt_ready == 0);
    assert(g_mock_sessions_closed == mgr_had_frames0_close + 1 && g_zc_kmt_close_cnt == 1);
    MockBuf ibs = { &g_MockBufVtbl, av1_pkt, sizeof(av1_pkt), sizeof(av1_pkt) };
    MockSample iss = { &g_MockSampVtbl, &ibs, 777700 };
    assert(ms->lpVtbl->ProcessInput(ms, 0, (IMFSample *)&iss, 0) == S_OK);
    assert(ms->zc.session_zc == 1 && ms->zc.attached == 1 && g_zc_kmt_open_cnt == 2);
    assert(g_zc_gem_live == 3 && g_mock_zc_inputs_submitted == 1 && g_mock_zc_frames == 1);
    uint8_t ms_out[128 * 128 * 3 / 2];
    MockBuf obs = { &g_MockBufVtbl, ms_out, sizeof(ms_out), 0 };
    MockSample oss = { &g_MockSampVtbl, &obs, 0 };
    MFT_OUTPUT_DATA_BUFFER ods = { 0, (IMFSample *)&oss, 0, NULL };
    DWORD sts = 0;
    assert(ms->lpVtbl->ProcessOutput(ms, 0, 1, &ods, &sts) == S_OK && oss.ts == 777700);
    assert(ms->lpVtbl->ProcessMessage(ms, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, 0U) == S_OK);
    assert(mb.ref_cnt == 1 && ms->dxgi_mgr == NULL);
    assert(ms->lpVtbl->Release(ms) == 0);
    assert(g_zc_gem_live == 0 && g_iris_zc_live_bytes == 0ULL && g_zc_kmt_close_cnt == 2);

    /* Pristine manager removal: close ZC session/KMT and fall back to plain CPU on next decode */
    mock_zc_reset();
    g_zc_host_hooks = &g_zc_hooks;
    g_mock_zc_min_bufs = 3U;
    DecMockMgr mc = { &g_DecMgrVtbl, 1, 1 };
    IrisMft *mr = iris_mft_create();
    assert(mr != NULL);
    assert(mr->lpVtbl->SetInputType(mr, 0, (IMFMediaType *)&mt_av1, 0) == S_OK);
    assert(mr->lpVtbl->ProcessMessage(mr, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, (uintptr_t)&mc) == S_OK);
    assert(mr->lpVtbl->SetOutputType(mr, 0, (IMFMediaType *)&mt_nv12, 0) == S_OK);
    assert(mr->zc.session_zc == 1 && g_zc_kmt_open_cnt == 1);
    int crem_open = g_mock_sessions_opened, crem_close = g_mock_sessions_closed;
    assert(mr->lpVtbl->ProcessMessage(mr, QCOM_MFT_MESSAGE_SET_D3D_MANAGER, 0U) == S_OK);
    assert(mc.ref_cnt == 1 && mr->dxgi_mgr == NULL && mr->session_handle == 0U);
    assert(g_mock_sessions_closed == crem_close + 1 && g_zc_kmt_close_cnt == 1 && mr->zc.kmt_ready == 0);
    assert(mr->lpVtbl->ProcessInput(mr, 0, (IMFSample *)&iss, 0) == S_OK);
    assert(g_mock_sessions_opened == crem_open + 1 && g_mock_last_open_flags == 0U);
    assert(mr->zc.session_zc == 0 && mr->zc.attached == 0 && g_zc_gem_live == 0);
    assert(mr->lpVtbl->ProcessOutput(mr, 0, 1, &ods, &sts) == S_OK && obs.cur == sizeof(ms_out));
    assert(mr->lpVtbl->Release(mr) == 0);
    assert(mc.ref_cnt == 1 && g_mock_sessions_opened == g_mock_sessions_closed);

    g_zc_host_hooks = NULL;
    g_mock_zc_min_bufs = 3U;
    g_mock_return_p010 = 0;
    mock_zc_reset();
    printf("mft_zc_hardening: budget refusal no-downgrade, ATTACH-fail old-ring preserve, 4 concurrent tabs fallback, SET_D3D_MANAGER cleanup: ok\n");
}

int main(void) {
    test_bitstream_norm();
    test_mft_lifecycle();
    test_mft_vpu_fail_fallback();
    test_mft_d3d11_aware_and_dxgi_output();
    test_mft_extradata_drc_drain_and_clone();
    test_mft_flush_drain_seek_hardening();
    test_mft_abr_1080p_to_4k_p010_and_conversions();
    test_mft_cross_format_d3d11_and_2d_upload();
    test_mft_zc_budget_ring_preserve_and_multi_tab();
    test_av1_invisible_frame_detect();
    test_mft_d3d11_zc_ring_and_fallback();
    test_mft_decode_order_pts_and_av1_11buf();
    assert(g_mock_open_cnt == g_mock_close_cnt);
    printf("ALL WIN_QCOM_IRIS_MFT ASAN+UBSAN HOST TESTS PASSED!\n");
    return 0;
}
