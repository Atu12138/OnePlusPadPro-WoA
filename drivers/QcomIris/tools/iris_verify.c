/*
 * iris_verify.c - Pure kernel32-only static import ARM64 Live Hardware Verification Tool
 * for WinQcomIris.sys (\\.\WinQcomIris) + WinQcomIrisMft.dll.
 *
 * Covers (v2.6.9.0):
 *   1. Decode: H.264 128x128, HEVC 128x128, VP9 320x240, AV1 320x240 (IOCTL_IRIS_OPEN_SESSION + DECODE_FRAME)
 *   2. Encode: H.264 128x128 + HEVC 128x128 (IOCTL_IRIS_CREATE_ENC_SESSION / ENC_CONFIGURE / ENC_SUBMIT_FRAME)
 *   3. INF out-of-box MFT registration: registry InputTypes/OutputTypes 32-byte MFT_REGISTER_TYPE_INFO layout
 *      (MEDIATYPE_Video + subtype, AV01 not AV1\0) for native ARM64 + WOW6432Node + WOW6432Node\Classes
 *   4. MFTEnumEx BEFORE DllRegisterServer (out-of-box INF proof) and AFTER DllRegisterServer for H264/HEVC/VP9/AV1
 *
 * Output is written to stdout (incremental, works interactively and when redirected) AND to a
 * log file: D:\WinShengDiag\iris_verify.log when that directory exists, otherwise falling
 * back to C:\Users\Public\iris_verify.log (always creatable by Administrators/Users).
 */
#include <stdint.h>
#include <stddef.h>
#include "win_iris_ioctl.h"
#include "test_h264_128x128.h"
#include "test_hevc_128x128.h"
#include "test_vp9_320x240.h"
#include "test_av1_320x240.h"

typedef uint32_t DWORD, ULONG, UINT32;
typedef uint16_t WCHAR;
typedef int32_t  BOOL, HRESULT, LONG;
typedef void    *HANDLE, *LPVOID;
#define WINAPI
#define DLLIMPORT __declspec(dllimport)
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define HKEY_LOCAL_MACHINE   ((HANDLE)(uintptr_t)0x80000002ULL)
#define KEY_READ             0x20019U

typedef struct _GUID { uint32_t Data1; uint16_t Data2; uint16_t Data3; uint8_t Data4[8]; } GUID;
typedef struct _MFT_REGISTER_TYPE_INFO { GUID guidMajorType; GUID guidSubtype; } MFT_REGISTER_TYPE_INFO;

DLLIMPORT HANDLE WINAPI CreateFileW(const WCHAR *, DWORD, DWORD, LPVOID, DWORD, DWORD, HANDLE);
DLLIMPORT BOOL   WINAPI WriteFile(HANDLE, const void *, DWORD, DWORD *, LPVOID);
DLLIMPORT BOOL   WINAPI CloseHandle(HANDLE);
DLLIMPORT HANDLE WINAPI GetStdHandle(DWORD);
DLLIMPORT BOOL   WINAPI DeviceIoControl(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, DWORD *, LPVOID);
DLLIMPORT DWORD  WINAPI GetLastError(void);
DLLIMPORT HANDLE WINAPI LoadLibraryW(const WCHAR *);
DLLIMPORT void  *WINAPI GetProcAddress(HANDLE, const char *);
DLLIMPORT void   WINAPI ExitProcess(UINT32);

typedef HRESULT (*PFN_CoInit)(LPVOID, DWORD);
typedef void    (*PFN_CoUninit)(void);
typedef HRESULT (*PFN_MFStartup)(ULONG, DWORD);
typedef HRESULT (*PFN_MFShutdown)(void);
typedef HRESULT (*PFN_MFTEnumEx)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *, const MFT_REGISTER_TYPE_INFO *, void ***, UINT32 *);
typedef HRESULT (*PFN_DllReg)(void);
typedef uint32_t (*PFN_VtblRelease)(void *);
typedef void    (*PFN_CoTaskMemFree)(LPVOID);

typedef LONG (*PFN_RegOpenKeyExW)(HANDLE, const WCHAR *, DWORD, DWORD, HANDLE *);
typedef LONG (*PFN_RegQueryValueExW)(HANDLE, const WCHAR *, DWORD *, DWORD *, uint8_t *, DWORD *);
typedef LONG (*PFN_RegCloseKey)(HANDLE);

void *memset(void *d, int v, size_t n) { uint8_t *p=(uint8_t*)d; for(size_t i=0;i<n;i++) p[i]=(uint8_t)v; return d; }
void *memcpy(void *d, const void *s, size_t n) { uint8_t *a=(uint8_t*)d; const uint8_t *b=(const uint8_t*)s; for(size_t i=0;i<n;i++) a[i]=b[i]; return d; }
int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x=(const uint8_t*)a, *y=(const uint8_t*)b;
    for (size_t i = 0; i < n; i++) { if (x[i] != y[i]) return (int)x[i] - (int)y[i]; }
    return 0;
}

static char g_log[32768];
static size_t g_pos = 0;

static void lg_str(const char *s) { while (s && *s && g_pos + 1 < sizeof(g_log)) g_log[g_pos++] = *s++; }
static void lg_u32(uint32_t v) {
    char tmp[16]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    else while (v) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0 && g_pos + 1 < sizeof(g_log)) g_log[g_pos++] = tmp[--n];
}
static void lg_i32(int32_t v) {
    if (v < 0) { lg_str("-"); lg_u32((uint32_t)(-v)); }
    else lg_u32((uint32_t)v);
}
static void lg_hex32(uint32_t v) {
    static const char hx[] = "0123456789ABCDEF";
    lg_str("0x");
    for (int i = 7; i >= 0 && g_pos + 1 < sizeof(g_log); i--) g_log[g_pos++] = hx[(v >> (i * 4)) & 0xF];
}
static size_t g_out_pos = 0;

static void flush_log(void) {
    /* 1. Incremental stdout output (STD_OUTPUT_HANDLE = -11) */
    HANDLE so = GetStdHandle(0xFFFFFFF5U);
    if (so != NULL && so != INVALID_HANDLE_VALUE && g_pos > g_out_pos) {
        DWORD wr = 0;
        (void)WriteFile(so, g_log + g_out_pos, (DWORD)(g_pos - g_out_pos), &wr, NULL);
        g_out_pos = g_pos;
    }
    /* 2. Log file: D:\WinShengDiag\iris_verify.log, or fallback C:\Users\Public\iris_verify.log */
    static const WCHAR path_diag[] = L"D:\\WinShengDiag\\iris_verify.log";
    static const WCHAR path_pub[]  = L"C:\\Users\\Public\\iris_verify.log";
    HANDLE lf = CreateFileW(path_diag, 0x40000000U, 3U, NULL, 2U, 0x80U, NULL);
    if (lf == INVALID_HANDLE_VALUE) {
        lf = CreateFileW(path_pub, 0x40000000U, 3U, NULL, 2U, 0x80U, NULL);
    }
    if (lf != INVALID_HANDLE_VALUE) {
        DWORD wr = 0;
        WriteFile(lf, g_log, (DWORD)g_pos, &wr, NULL);
        CloseHandle(lf);
    }
}

static uint8_t g_io[262144];

/* ========================================================================== */
/* 1) Decode verification: H.264 / HEVC / VP9 / AV1                           */
/* ========================================================================== */
static void verify_decode_one(HANDLE h, uint32_t codec, uint32_t w, uint32_t hgt,
                              const uint8_t *bs, uint32_t len, const char *name) {
    WIN_IRIS_OPEN_REQ oreq = { codec, w, hgt, 0U };
    WIN_IRIS_OPEN_RESP oresp;
    DWORD ret = 0;
    memset(&oresp, 0, sizeof(oresp));
    BOOL ok = DeviceIoControl(h, IOCTL_IRIS_OPEN_SESSION, &oreq, sizeof(oreq), &oresp, sizeof(oresp), &ret, NULL);
    lg_str("OPEN_"); lg_str(name); lg_str(" ok="); lg_u32(ok ? 1U : 0U);
    lg_str(" rc="); lg_i32(oresp.status);
    lg_str(" handle="); lg_u32(oresp.session_handle);
    lg_str(" out="); lg_u32(oresp.output_width); lg_str("x"); lg_u32(oresp.output_height);
    lg_str("\r\n");
    if (!ok || oresp.status != 0 || oresp.session_handle == 0U) return;

    WIN_IRIS_DECODE_REQ *dreq = (WIN_IRIS_DECODE_REQ *)g_io;
    memset(dreq, 0, sizeof(*dreq));
    dreq->session_handle = oresp.session_handle;
    dreq->flags          = 1U;
    dreq->timestamp_us   = 33333ULL;
    dreq->in_bytes       = len;
    memcpy(g_io + sizeof(WIN_IRIS_DECODE_REQ), bs, len);

    ok = DeviceIoControl(h, IOCTL_IRIS_DECODE_FRAME,
                         g_io, (DWORD)(sizeof(WIN_IRIS_DECODE_REQ) + len),
                         g_io, (DWORD)sizeof(g_io), &ret, NULL);
    WIN_IRIS_DECODE_RESP *dresp = (WIN_IRIS_DECODE_RESP *)g_io;
    lg_str("DECODE_"); lg_str(name); lg_str(" ok="); lg_u32(ok ? 1U : 0U);
    lg_str(" status="); lg_i32(dresp->status);
    lg_str(" out="); lg_u32(dresp->out_width); lg_str("x"); lg_u32(dresp->out_height);
    lg_str(" crop="); lg_u32(dresp->crop_width); lg_str("x"); lg_u32(dresp->crop_height);
    lg_str(" bytes="); lg_u32(dresp->out_bytes);
    lg_str(" depth="); lg_u32(dresp->bit_depth);
    lg_str(" pic="); lg_u32(dresp->picture_type);
    lg_str(" frames="); lg_u32(dresp->frames_decoded);
    lg_str(" irqs="); lg_u32(dresp->irq_count);
    lg_str("\r\n");

    if (ok && dresp->status == 0 && dresp->out_bytes > 0U &&
        dresp->out_bytes <= (uint32_t)(sizeof(g_io) - sizeof(WIN_IRIS_DECODE_RESP))) {
        const uint8_t *pix = g_io + sizeof(WIN_IRIS_DECODE_RESP);
        uint32_t fnv = 2166136261U, nonzero = 0U;
        uint64_t y_sum = 0ULL;
        uint32_t y_n = dresp->out_width * dresp->out_height;
        if (y_n > dresp->out_bytes) y_n = dresp->out_bytes;
        for (uint32_t i = 0; i < dresp->out_bytes; i++) {
            fnv = (fnv ^ pix[i]) * 16777619U;
            if (pix[i] != 0U) nonzero++;
            if (i < y_n) y_sum += pix[i];
        }
        uint32_t y_avg = y_n ? (uint32_t)(y_sum / y_n) : 0U;
        uint32_t u0 = (y_n + 1U < dresp->out_bytes) ? pix[y_n] : 0U;
        uint32_t v0 = (y_n + 1U < dresp->out_bytes) ? pix[y_n + 1U] : 0U;
        lg_str("NV12_"); lg_str(name); lg_str(": nonzero="); lg_u32(nonzero);
        lg_str("/"); lg_u32(dresp->out_bytes);
        lg_str(" y_avg="); lg_u32(y_avg);
        lg_str(" u0="); lg_u32(u0);
        lg_str(" v0="); lg_u32(v0);
        lg_str(" fnv="); lg_hex32(fnv);
        lg_str("\r\n");
    }
    WIN_IRIS_CLOSE_REQ creq = { oresp.session_handle, 0U };
    (void)DeviceIoControl(h, IOCTL_IRIS_CLOSE_SESSION, &creq, sizeof(creq), NULL, 0, &ret, NULL);
}

/* ========================================================================== */
/* 2) Hardware encoder verification: H.264 / HEVC                             */
/* ========================================================================== */
static uint32_t annexb_startcode(const uint8_t *p, uint32_t n) {
    if (!p || n < 3U) return 0U;
    if (n >= 4U && p[0] == 0U && p[1] == 0U && p[2] == 0U && p[3] == 1U) return 1U;
    if (p[0] == 0U && p[1] == 0U && p[2] == 1U) return 1U;
    return 0U;
}

static void verify_encode_one(HANDLE h, uint32_t codec, const char *name) {
    DWORD ret = 0;
    IRIS_ENC_CREATE_REQ creq;
    memset(&creq, 0, sizeof(creq));
    creq.codec = codec;
    creq.width = 128U;
    creq.height = 128U;
    creq.fps = 30U;
    creq.flags = IRIS_ENC_CFG_PREPEND_SPSPPS;
    memset(g_io, 0, sizeof(IRIS_ENC_CREATE_RESP) + 64U);
    BOOL ok = DeviceIoControl(h, IOCTL_IRIS_CREATE_ENC_SESSION,
                              &creq, sizeof(creq), g_io, sizeof(IRIS_ENC_CREATE_RESP), &ret, NULL);
    IRIS_ENC_CREATE_RESP *cr = (IRIS_ENC_CREATE_RESP *)g_io;
    uint32_t handle = cr->session_handle;
    lg_str("ENC_"); lg_str(name); lg_str("_CREATE ok="); lg_u32(ok ? 1U : 0U);
    lg_str(" rc="); lg_i32(cr->status);
    lg_str(" handle="); lg_u32(handle);
    lg_str(" stride="); lg_u32(cr->aligned_stride);
    lg_str(" scanline="); lg_u32(cr->aligned_scanline);
    lg_str(" nv12="); lg_u32(cr->nv12_buf_size);
    lg_str(" bs_cap="); lg_u32(cr->bitstream_buf_size);
    lg_str("\r\n");
    if (!ok || cr->status != 0 || handle == 0U) return;

    uint32_t stride = cr->aligned_stride, scanline = cr->aligned_scanline;
    uint32_t nv12 = cr->nv12_buf_size;
    int32_t cfg_rc = -1;
    {
        IRIS_ENC_CONFIG_REQ cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.session_handle = handle;
        cfg.width = 128U;
        cfg.height = 128U;
        cfg.fps = 30U;
        cfg.bitrate_bps = 2000000U;
        cfg.bitrate_mode = IRIS_ENC_RC_VBR;
        cfg.gop_p_frames = 30U;
        cfg.profile = IRIS_ENC_DEFAULT_PARAM;
        cfg.level = IRIS_ENC_DEFAULT_PARAM;
        cfg.flags = IRIS_ENC_CFG_PREPEND_SPSPPS;
        IRIS_ENC_CONFIG_RESP cresp;
        memset(&cresp, 0, sizeof(cresp));
        BOOL cok = DeviceIoControl(h, IOCTL_IRIS_ENC_CONFIGURE,
                                   &cfg, sizeof(cfg), &cresp, sizeof(cresp), &ret, NULL);
        cfg_rc = cok ? cresp.status : -999;
        if (cok && cresp.status == 0) {
            if (cresp.aligned_stride != 0U) stride = cresp.aligned_stride;
            if (cresp.aligned_scanline != 0U) scanline = cresp.aligned_scanline;
            if (cresp.nv12_buf_size != 0U) nv12 = cresp.nv12_buf_size;
        }
    }

    lg_str("ENC_"); lg_str(name); lg_str("_CFG rc="); lg_i32(cfg_rc);
    lg_str(" stride="); lg_u32(stride);
    lg_str(" scanline="); lg_u32(scanline);
    lg_str(" nv12="); lg_u32(nv12);
    lg_str("\r\n");

    if (cfg_rc == 0 && stride >= 128U && scanline >= 128U && (scanline & 1U) == 0U &&
        nv12 > 0U && nv12 <= (uint32_t)(sizeof(g_io) - sizeof(IRIS_ENC_SUBMIT_REQ) - 64U)) {
        uint8_t *pix = g_io + sizeof(IRIS_ENC_SUBMIT_REQ);
        memset(pix, 128, nv12);
        for (uint32_t y = 0; y < 128U; y++) {
            for (uint32_t x = 0; x < 128U; x++) {
                pix[(size_t)y * stride + x] = (uint8_t)(16U + ((x + y) * 180U) / 254U);
            }
        }
        for (uint32_t y = 0; y < scanline / 2U; y++) {
            for (uint32_t x = 0; x < stride; x++) {
                pix[(size_t)stride * scanline + (size_t)y * stride + x] = 128U;
            }
        }
        IRIS_ENC_SUBMIT_REQ sreq;
        memset(&sreq, 0, sizeof(sreq));
        sreq.session_handle = handle;
        sreq.flags = IRIS_ENC_FLAG_FORCE_KEYFRAME;
        sreq.timestamp_us = 33333ULL;
        sreq.in_stride = stride;
        sreq.in_scanline = scanline;
        sreq.in_bytes = nv12;
        memcpy(g_io, &sreq, sizeof(sreq));
        BOOL sok = DeviceIoControl(h, IOCTL_IRIS_ENC_SUBMIT_FRAME,
                                   g_io, (DWORD)(sizeof(IRIS_ENC_SUBMIT_REQ) + nv12),
                                   g_io, (DWORD)sizeof(g_io), &ret, NULL);
        IRIS_ENC_SUBMIT_RESP *sr = (IRIS_ENC_SUBMIT_RESP *)g_io;
        int32_t st0 = sok ? sr->status : -999;
        uint32_t out0 = sok ? sr->out_bytes : 0U;
        uint32_t key0 = sok ? sr->is_keyframe : 0U;
        uint32_t pic0 = sok ? sr->picture_type : 0U;

        int32_t drain_st = -1;
        uint32_t out_bytes = out0, is_key = key0, pic = pic0, frames = 0U, irqs = 0U;
        const uint8_t *bs_out = g_io + sizeof(IRIS_ENC_SUBMIT_RESP);
        uint32_t bs_cap = (uint32_t)(sizeof(g_io) - sizeof(IRIS_ENC_SUBMIT_RESP));
        if (st0 == 0) {
            frames = sr->frames_encoded; irqs = sr->irq_count;
        } else if (st0 == 1) {
            IRIS_ENC_SUBMIT_REQ dreq;
            memset(&dreq, 0, sizeof(dreq));
            dreq.session_handle = handle;
            dreq.flags = IRIS_ENC_FLAG_DRAIN;
            dreq.timestamp_us = 66666ULL;
            BOOL dok = DeviceIoControl(h, IOCTL_IRIS_ENC_SUBMIT_FRAME,
                                       &dreq, sizeof(dreq),
                                       g_io, (DWORD)sizeof(g_io), &ret, NULL);
            drain_st = dok ? sr->status : -999;
            if (dok && sr->status == 0) {
                out_bytes = sr->out_bytes;
                is_key = sr->is_keyframe;
                pic = sr->picture_type;
                frames = sr->frames_encoded;
                irqs = sr->irq_count;
            }
        }
        if (out_bytes > bs_cap) out_bytes = bs_cap;
        uint32_t sc = annexb_startcode(bs_out, out_bytes < 64U ? out_bytes : 64U);
        lg_str("ENC_"); lg_str(name); lg_str(": submit0_status="); lg_i32(st0);
        lg_str(" submit0_out="); lg_u32(out0);
        lg_str(" drain_status="); lg_i32(drain_st);
        lg_str(" out_bytes="); lg_u32(out_bytes);
        lg_str(" key="); lg_u32(is_key);
        lg_str(" pic="); lg_u32(pic);
        lg_str(" startcode="); lg_u32(sc);
        lg_str(" frames="); lg_u32(frames);
        lg_str(" irqs="); lg_u32(irqs);
        lg_str(" head_hex=");
        static const char hx[] = "0123456789ABCDEF";
        for (uint32_t i = 0; i < 12U && i < out_bytes && g_pos + 3 < sizeof(g_log); i++) {
            g_log[g_pos++] = hx[(bs_out[i] >> 4) & 0xF];
            g_log[g_pos++] = hx[bs_out[i] & 0xF];
        }
        lg_str("\r\n");
    }

    WIN_IRIS_CLOSE_REQ cl;
    memset(&cl, 0, sizeof(cl));
    cl.session_handle = handle;
    (void)DeviceIoControl(h, IOCTL_IRIS_CLOSE_SESSION, &cl, sizeof(cl), NULL, 0, &ret, NULL);
}

/* ========================================================================== */
/* 3) INF out-of-box MFT registration check (advapi32 loaded dynamically)     */
/* ========================================================================== */
static const uint8_t kMediaVideo[16] = {
    0x76, 0x69, 0x64, 0x73, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
};

static uint32_t fourcc_tag(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int check_mft_reg_key(PFN_RegOpenKeyExW pOpen, PFN_RegQueryValueExW pQuery, PFN_RegCloseKey pClose,
                             const WCHAR *subkey, const char *tag, int is_encoder) {
    HANDLE hk = NULL;
    if (pOpen(HKEY_LOCAL_MACHINE, subkey, 0U, KEY_READ, &hk) != 0 || !hk) {
        lg_str("INF_REG "); lg_str(tag); lg_str(" open=0\r\n");
        return 0;
    }
    static const WCHAR vIn[] = L"InputTypes";
    static const WCHAR vOut[] = L"OutputTypes";
    uint8_t inb[256], outb[128];
    DWORD in_len = sizeof(inb), out_len = sizeof(outb), ty = 0U;
    memset(inb, 0, sizeof(inb));
    memset(outb, 0, sizeof(outb));
    LONG rin = pQuery(hk, vIn, NULL, &ty, inb, &in_len);
    LONG rout = pQuery(hk, vOut, NULL, &ty, outb, &out_len);
    pClose(hk);

    int ok = (rin == 0 && rout == 0 && in_len == 128U && out_len == 64U);
    uint32_t in_mask = 0U, out_mask = 0U;
    uint32_t av01_seen = 0U, major_bad = 0U;
    for (uint32_t i = 0; ok && i < in_len; i += 32U) {
        if (memcmp(inb + i, kMediaVideo, 16U) != 0) { major_bad++; ok = 0; break; }
        uint32_t f = fourcc_tag(inb + i + 16U);
        if (f == fourcc_tag((const uint8_t *)"H264")) in_mask |= 1U << 0;
        else if (f == fourcc_tag((const uint8_t *)"HEVC")) in_mask |= 1U << 1;
        else if (f == fourcc_tag((const uint8_t *)"VP90")) in_mask |= 1U << 2;
        else if (f == fourcc_tag((const uint8_t *)"AV01")) { in_mask |= 1U << 3; av01_seen = 1U; }
        else if (f == fourcc_tag((const uint8_t *)"NV12")) in_mask |= 1U << 0;
        else if (f == fourcc_tag((const uint8_t *)"I420") || f == fourcc_tag((const uint8_t *)"IYUV")) in_mask |= 1U << 1;
        else if (f == fourcc_tag((const uint8_t *)"P010")) in_mask |= 1U << 2;
        else { ok = 0; break; }
    }
    for (uint32_t i = 0; ok && i < out_len; i += 32U) {
        if (memcmp(outb + i, kMediaVideo, 16U) != 0) { major_bad++; ok = 0; break; }
        uint32_t f = fourcc_tag(outb + i + 16U);
        if (f == fourcc_tag((const uint8_t *)"NV12")) out_mask |= 1U << 0;
        else if (f == fourcc_tag((const uint8_t *)"P010")) out_mask |= 1U << 1;
        else if (f == fourcc_tag((const uint8_t *)"H264")) out_mask |= 1U << 0;
        else if (f == fourcc_tag((const uint8_t *)"HEVC")) out_mask |= 1U << 1;
        else { ok = 0; break; }
    }
    uint32_t need_mask = is_encoder ? 0x7U : 0xFU;
    uint32_t out_need = 0x3U;
    if (in_mask != need_mask || out_mask != out_need) ok = 0;

    lg_str("INF_REG "); lg_str(tag);
    lg_str(" ok="); lg_u32(ok ? 1U : 0U);
    lg_str(" open=1 in_bytes="); lg_u32(rin == 0 ? in_len : 0U);
    lg_str(" out_bytes="); lg_u32(rout == 0 ? out_len : 0U);
    lg_str(" in_mask="); lg_hex32(in_mask);
    lg_str(" out_mask="); lg_hex32(out_mask);
    lg_str(" av01="); lg_u32(av01_seen);
    lg_str(" major_bad="); lg_u32(major_bad);
    lg_str("\r\n");
    return ok;
}

static void verify_inf_registry(void) {
    HANDLE hAdv = LoadLibraryW(L"advapi32.dll");
    if (!hAdv) { lg_str("INF_REG load advapi32 FAIL\r\n"); return; }
    PFN_RegOpenKeyExW  pOpen  = (PFN_RegOpenKeyExW)GetProcAddress(hAdv, "RegOpenKeyExW");
    PFN_RegQueryValueExW pQuery = (PFN_RegQueryValueExW)GetProcAddress(hAdv, "RegQueryValueExW");
    PFN_RegCloseKey    pClose = (PFN_RegCloseKey)GetProcAddress(hAdv, "RegCloseKey");
    if (!pOpen || !pQuery || !pClose) { lg_str("INF_REG advapi32 procs missing\r\n"); return; }

    check_mft_reg_key(pOpen, pQuery, pClose,
                      L"SOFTWARE\\Classes\\MediaFoundation\\Transforms\\{7a85501d-3c14-4f90-b217-5348454e4701}",
                      "native_dec", 0);
    check_mft_reg_key(pOpen, pQuery, pClose,
                      L"SOFTWARE\\Classes\\MediaFoundation\\Transforms\\{7a85501d-3c14-4f90-b217-5348454e4702}",
                      "native_enc", 1);
    check_mft_reg_key(pOpen, pQuery, pClose,
                      L"SOFTWARE\\Classes\\WOW6432Node\\MediaFoundation\\Transforms\\{7a85501d-3c14-4f90-b217-5348454e4701}",
                      "wow6432_dec", 0);
    check_mft_reg_key(pOpen, pQuery, pClose,
                      L"SOFTWARE\\Classes\\WOW6432Node\\MediaFoundation\\Transforms\\{7a85501d-3c14-4f90-b217-5348454e4702}",
                      "wow6432_enc", 1);
    check_mft_reg_key(pOpen, pQuery, pClose,
                      L"SOFTWARE\\WOW6432Node\\Classes\\MediaFoundation\\Transforms\\{7a85501d-3c14-4f90-b217-5348454e4701}",
                      "wow_sw_dec", 0);
}

/* ========================================================================== */
/* 4) MFT enumeration (before / after DllRegisterServer)                      */
/* ========================================================================== */
static void mft_enum4(PFN_MFTEnumEx pEnum, PFN_CoTaskMemFree pFree, const char *tag) {
    static const GUID kCat = { 0xD6C02D4BU, 0x6833U, 0x45B4U, {0x97,0x1A,0x05,0xA4,0xB0,0x4B,0xAB,0x91} };
    static const GUID kVid = { 0x73646976U, 0x0000U, 0x0010U, {0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71} };
    static const GUID kH264= { 0x34363248U, 0x0000U, 0x0010U, {0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71} };
    static const GUID kHEVC= { 0x43564548U, 0x0000U, 0x0010U, {0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71} };
    static const GUID kVP9 = { 0x30395056U, 0x0000U, 0x0010U, {0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71} };
    static const GUID kAV1 = { 0x31305641U, 0x0000U, 0x0010U, {0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71} };
    const GUID *codecs[4] = { &kH264, &kHEVC, &kVP9, &kAV1 };
    const char *names[4]  = { "H264", "HEVC", "VP9", "AV1" };
    lg_str(tag);
    for (int i = 0; i < 4; i++) {
        MFT_REGISTER_TYPE_INFO ti;
        ti.guidMajorType = kVid;
        ti.guidSubtype = *codecs[i];
        void **acts = NULL;
        UINT32 cnt = 0;
        HRESULT ehr = pEnum(kCat, 0x00000001U | 0x00000040U, &ti, NULL, &acts, &cnt);
        lg_str(" "); lg_str(names[i]); lg_str("="); lg_u32((ehr >= 0) ? cnt : 0U);
        if (ehr >= 0 && acts) {
            if (cnt <= 64U) {
                for (UINT32 j = 0; j < cnt; j++) {
                    void *act = acts[j];
                    if (act) {
                        void **vt = *(void ***)act;
                        if (vt && vt[2]) (void)((PFN_VtblRelease)vt[2])(act);
                    }
                }
            }
            if (pFree) pFree(acts);
        }
    }
    lg_str("\r\n");
}

void mainCRTStartup(void) {
    lg_str("=== WinQcomIris Live Hardware Verification (v2.6.9.0) ===\r\n");
    flush_log();

    /* ---- 1) Device open + 4-codec hardware decode ---- */
    HANDLE h = CreateFileW(L"\\\\.\\WinQcomIris", 0xC0000000U, 3U, NULL, 3U, 0x80U, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        lg_str("OPEN_DEV_FAIL err="); lg_u32(GetLastError()); lg_str("\r\n");
    } else {
        WIN_IRIS_INFO info;
        memset(&info, 0, sizeof(info));
        DWORD ret = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_IRIS_GET_INFO, NULL, 0, &info, sizeof(info), &ret, NULL);
        lg_str("GET_INFO ok="); lg_u32(ok ? 1U : 0U);
        lg_str(" state="); lg_u32(info.core_state);
        lg_str(" init_rc="); lg_i32(info.init_rc);
        lg_str(" fw_rc="); lg_i32(info.fw_load_rc);
        lg_str(" vcc_fail="); lg_hex32(info.videocc_fail);
        lg_str(" scm_x0="); lg_hex32((uint32_t)info.scm_x0);
        lg_str(" scm_x1="); lg_hex32(info.scm_x1);
        lg_str(" rpmh="); lg_u32(info.rpmh_mask);
        lg_str(" bank="); lg_u32(info.smmu_bank);
        lg_str(" asid="); lg_u32(info.smmu_asid);
        lg_str(" bits="); lg_u32(info.output_bits);
        lg_str(" irqs="); lg_u32(info.irq_count);
        lg_str(" fw_ver="); lg_str(info.fw_version[0] ? info.fw_version : "(empty)");
        lg_str("\r\n");
        flush_log();

        if (ok && info.core_state == 2U) {
            verify_decode_one(h, WIN_IRIS_CODEC_H264, 128U, 128U, g_TestH264_128x128, (uint32_t)sizeof(g_TestH264_128x128), "H264");
            verify_decode_one(h, WIN_IRIS_CODEC_HEVC, 128U, 128U, g_TestHevc_128x128, (uint32_t)sizeof(g_TestHevc_128x128), "HEVC");
            verify_decode_one(h, WIN_IRIS_CODEC_VP9, 320U, 240U, g_TestVp9_320x240, (uint32_t)sizeof(g_TestVp9_320x240), "VP9");
            verify_decode_one(h, WIN_IRIS_CODEC_AV1, 320U, 240U, g_TestAv1_320x240, (uint32_t)sizeof(g_TestAv1_320x240), "AV1");
            flush_log();

            /* ---- 2) Hardware encoders ---- */
            verify_encode_one(h, IRIS_CODEC_H264, "H264");
            verify_encode_one(h, IRIS_CODEC_HEVC, "HEVC");
            flush_log();
        }
        CloseHandle(h);
    }

    /* ---- 3) INF registry layout (32B MFT_REGISTER_TYPE_INFO entries) ---- */
    verify_inf_registry();
    flush_log();

    /* ---- 4) MFT out-of-box enumeration BEFORE DllRegisterServer, then after ---- */
    HANDLE hOle = LoadLibraryW(L"ole32.dll");
    HANDLE hMf  = LoadLibraryW(L"mfplat.dll");
    PFN_CoTaskMemFree pFree = NULL;
    if (hOle) {
        PFN_CoInit pInit = (PFN_CoInit)GetProcAddress(hOle, "CoInitializeEx");
        if (pInit) (void)pInit(NULL, 0U);
        pFree = (PFN_CoTaskMemFree)GetProcAddress(hOle, "CoTaskMemFree");
    }
    HANDLE hMft = LoadLibraryW(L"C:\\Windows\\System32\\WinQcomIrisMft.dll");
    if (hMf) {
        PFN_MFStartup  pStart = (PFN_MFStartup)GetProcAddress(hMf, "MFStartup");
        PFN_MFShutdown pStop  = (PFN_MFShutdown)GetProcAddress(hMf, "MFShutdown");
        PFN_MFTEnumEx  pEnum  = (PFN_MFTEnumEx)GetProcAddress(hMf, "MFTEnumEx");
        if (pStart && pEnum && pStart(0x00020070U, 0U) >= 0) {
            mft_enum4(pEnum, pFree, "MFT_ENUM_OOB:");   /* out-of-box INF registration (no DllRegisterServer yet) */
            flush_log();
            if (hMft) {
                PFN_DllReg pReg = (PFN_DllReg)GetProcAddress(hMft, "DllRegisterServer");
                HRESULT rhr = pReg ? pReg() : (HRESULT)0x80004005L;
                lg_str("MFT_REG hr="); lg_hex32((uint32_t)rhr); lg_str("\r\n");
            } else {
                lg_str("MFT_LOAD_FAIL err="); lg_u32(GetLastError()); lg_str("\r\n");
            }
            mft_enum4(pEnum, pFree, "MFT_ENUM_AFTER_REG:");
            if (pStop) pStop();
        }
    }
    if (hOle) {
        PFN_CoUninit pUn = (PFN_CoUninit)GetProcAddress(hOle, "CoUninitialize");
        if (pUn) pUn();
    }
    flush_log();
    ExitProcess(0);
}
