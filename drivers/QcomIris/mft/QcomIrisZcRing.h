#pragma once
/*
 * QcomIrisZcRing.h - Shared D3D11 Zero-Copy GPU output ring for WinQcomIrisMft.c and QcomIrisD3d11Va.h
 *
 * Protocol (all ABI in kmd/win_iris_ioctl.h, KERNEL32-only imports):
 *   1. Open Iris session with WIN_IRIS_OPEN_FLAG_EXTERNAL_OUT_BUFS.
 *   2. First IOCTL_IRIS_DECODE_ZC returns status=NEED_BUFS (+min_buf_count / req_buf_size) once the
 *      stream header (or a DRC) has been parsed.
 *   3. Allocate Adreno GEM BOs via the Adreno KMD private escape on a D3DKMT device bound to the
 *      caller process (same mechanism adreno740_d3d11umd's Vulkan/Turnip allocation path uses):
 *        gdi32!D3DKMTOpenAdapterFromLuid -> D3DKMTCreateDevice -> D3DKMTEscape(TOPAZGPU)
 *        NR_GEM_NEW (0x40+0x02) with MSM_BO_WC|MSM_BO_SCANOUT (WC -> NCache SMMU + MmWriteCombined)
 *        NR_MMAP (0x1001) -> user VA of the BO MDL.
 *   4. IOCTL_IRIS_ATTACH_GPU_BUFS pins those GEM BOs into the Iris SMMU output ring (2..16).
 *   5. IOCTL_IRIS_DECODE_ZC decodes straight into the GPU BO ring (64-byte response, no pixel copy
 *      through the IOCTL); the response's buf_index identifies the linear NV12/P010 frame in the
 *      mapped BO. Consumed indices are returned via release_buf_mask on the next DECODE_ZC call.
 *
 * Every step degrades gracefully: if the KMT/GEM escape, ATTACH or DECODE_ZC fails before the first
 * frame of a stream, callers close the ZC session and reopen a plain session (flags=0) so the
 * existing CPU IOCTL_IRIS_DECODE_FRAME path runs with zero regression.
 */

/* ---- Pure-COM DXGI interface GUIDs (no dxgi.lib / d3d11.lib imports) ---- */
static const GUID IID_ID3D11Device_g  = { 0xDB6F6DDBU, 0xAC77U, 0x4E88U, { 0x82, 0x53, 0x81, 0x9D, 0xF9, 0xBB, 0xF1, 0x40 } };
static const GUID IID_IDXGIDevice_g  = { 0x54EC77FAU, 0x1377U, 0x44E6U, { 0x8C, 0x32, 0x88, 0xFD, 0x5F, 0x44, 0xC8, 0x4C } };
static const GUID IID_IDXGIAdapter_g = { 0x2411E7E1U, 0x12ACU, 0x4CCFU, { 0xBD, 0x14, 0x97, 0x98, 0xE8, 0x53, 0x4D, 0xC0 } };

typedef struct QcomLuid { uint32_t LowPart; int32_t HighPart; } QcomLuid;

typedef struct QcomDxgiAdapterDesc {
    uint16_t Description[128];
    uint32_t VendorId;
    uint32_t DeviceId;
    uint32_t SubSysId;
    uint32_t Revision;
    uintptr_t DedicatedVideoMemory;
    uintptr_t DedicatedSystemMemory;
    uintptr_t SharedSystemMemory;
    QcomLuid AdapterLuid;
} QcomDxgiAdapterDesc;

/* IDXGIDevice (IDXGIObject slots 0..6 + GetAdapter at slot 7) */
typedef struct QcomDxgiDeviceVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG   (WINAPI *AddRef)(void *);
    ULONG   (WINAPI *Release)(void *);
    void    *pad_obj[4];
    HRESULT (WINAPI *GetAdapter)(void *, void **);
    void    *pad_after_get_adapter[4];
} QcomDxgiDeviceVtbl;
typedef struct QcomDxgiDevice { const QcomDxgiDeviceVtbl *lpVtbl; } QcomDxgiDevice;

/* IDXGIAdapter (IDXGIObject slots 0..6 + EnumOutputs 7 + GetDesc 8) */
typedef struct QcomDxgiAdapterVtbl {
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG   (WINAPI *AddRef)(void *);
    ULONG   (WINAPI *Release)(void *);
    void    *pad_obj[4];
    void    *EnumOutputs;
    HRESULT (WINAPI *GetDesc)(void *, QcomDxgiAdapterDesc *);
    void    *CheckInterfaceSupport;
} QcomDxgiAdapterVtbl;
typedef struct QcomDxgiAdapter { const QcomDxgiAdapterVtbl *lpVtbl; } QcomDxgiAdapter;

/* ---- Minimal D3DKMT user-mode ABI (gdi32.dll, loaded dynamically from kernel32) ---- */
typedef struct QcomD3dkmtOpenAdapterFromLuid {
    QcomLuid AdapterLuid;
    uint32_t hAdapter;
} QcomD3dkmtOpenAdapterFromLuid;

typedef struct QcomD3dkmtCreateDevice {
    union { uint32_t hAdapter; void *pAdapter; } u;
    uint32_t Flags;
    uint32_t hDevice;
    void    *pCommandBuffer;
    uint32_t CommandBufferSize;
    void    *pAllocationList;
    uint32_t AllocationListSize;
    void    *pPatchLocationList;
    uint32_t PatchLocationListSize;
} QcomD3dkmtCreateDevice;

typedef struct QcomD3dkmtEscape {
    uint32_t hAdapter;
    uint32_t hDevice;
    uint32_t Type;                    /* D3DKMT_ESCAPE_DRIVERPRIVATE = 0 */
    uint32_t Flags;
    void    *pPrivateDriverData;
    uint32_t PrivateDriverDataSize;
    uint32_t hContext;
} QcomD3dkmtEscape;

typedef int32_t (WINAPI *QcomPfnD3dkmtOpenAdapterFromLuid)(QcomD3dkmtOpenAdapterFromLuid *);
typedef int32_t (WINAPI *QcomPfnD3dkmtCreateDevice)(QcomD3dkmtCreateDevice *);
typedef int32_t (WINAPI *QcomPfnD3dkmtDestroyDevice)(const uint32_t *);
typedef int32_t (WINAPI *QcomPfnD3dkmtCloseAdapter)(const uint32_t *);
typedef int32_t (WINAPI *QcomPfnD3dkmtEscape)(QcomD3dkmtEscape *);

/* ---- Adreno KMD private escape ABI (drivers/Adreno750/src/adreno740_escape.h, read-only mirror) ---- */
#define QCOM_TOPAZ_ESC_MAGIC       0x55504754U  /* 'TGPU' */
#define QCOM_TOPAZ_NR_GEM_NEW      0x42U       /* DRM_COMMAND_BASE (0x40) + DRM_MSM_GEM_NEW (0x02) */
#define QCOM_TOPAZ_NR_GEM_CLOSE    0x09U       /* TOPAZGPU_NR_GEM_CLOSE */
#define QCOM_TOPAZ_NR_MMAP         0x1001U
#define QCOM_TOPAZ_NR_MUNMAP       0x1002U
#define QCOM_MSM_BO_SCANOUT        0x00000001U
#define QCOM_MSM_BO_WC             0x00020000U /* WC BO: MmWriteCombined + NC SMMU mapping -> CPU-coherent */

typedef struct QcomTopazEscape {
    uint32_t magic;
    uint32_t nr;
    uint32_t size;
    int32_t  ret;
    uint8_t  data[1024];
} QcomTopazEscape;

typedef struct QcomTopazGemNew {
    uint64_t size;
    uint32_t flags;
    uint32_t handle;
} QcomTopazGemNew;

typedef struct QcomTopazMmap {
    uint64_t offset;   /* gem_handle << PAGE_SHIFT */
    uint64_t size;
    uint64_t addr;     /* out: user VA */
} QcomTopazMmap;

typedef struct QcomTopazMunmap {
    uint64_t addr;
} QcomTopazMunmap;

typedef struct QcomTopazGemClose {
    uint32_t handle;
    uint32_t reserved;
} QcomTopazGemClose;

typedef struct QcomIrisZcBuf {
    uint32_t gem_handle;
    uint32_t size;
    void    *va;
    int      mapped;
} QcomIrisZcBuf;

typedef struct QcomIrisZcRing {
    int      kmt_ready;        /* D3DKMT adapter/device open + gdi32 KMT functions resolved */
    int      attached;         /* GEM BO ring imported into Iris SMMU via IOCTL_IRIS_ATTACH_GPU_BUFS */
    int      session_zc;       /* current Iris session was opened with EXTERNAL_OUT_BUFS */
    int      failed;           /* ZC permanently unavailable for this stream/MFT instance */
    uint32_t buf_count;
    uint32_t buf_size;
    uint32_t release_mask;     /* consumed buffer bits to return via release_buf_mask on next call */
    uint32_t last_buf_index;
    uint32_t zc_frames;
    uint64_t reserved_bytes;   /* accounted against g_iris_zc_live_bytes while attached */
    QcomIrisZcBuf bufs[IRIS_ZC_MAX_BUFS];
    uint32_t h_adapter;
    uint32_t h_device;
    void    *h_gdi;
    QcomPfnD3dkmtOpenAdapterFromLuid pfn_open_adapter;
    QcomPfnD3dkmtCreateDevice        pfn_create_device;
    QcomPfnD3dkmtDestroyDevice       pfn_destroy_device;
    QcomPfnD3dkmtCloseAdapter        pfn_close_adapter;
    QcomPfnD3dkmtEscape              pfn_escape;
} QcomIrisZcRing;

/* Ring memory guards: 4K P010 BOs are ~24 MiB each, so AV1 (11+) fits ~276 MiB and 16 BOs
 * ~401 MiB. Keep a per-ring ceiling and a process-wide multi-session budget; attach clamps
 * the ring depth down cleanly (or returns 0 -> CPU fallback) instead of overcommitting RAM. */
#define QCOM_IRIS_ZC_BUF_MAX_BYTES      (256ULL * 1024ULL * 1024ULL)
#define QCOM_IRIS_ZC_RING_BUDGET_BYTES  (512ULL * 1024ULL * 1024ULL)
#define QCOM_IRIS_ZC_PROC_BUDGET_BYTES  (1024ULL * 1024ULL * 1024ULL)
static uint64_t g_iris_zc_live_bytes = 0ULL;

#ifdef WIN_IRIS_MFT_HOST_TEST
/* Host-test hooks: NULL by default (ZC cleanly reports unavailable -> plain CPU path runs).
 * Factored tests set g_zc_host_hooks before exercising the ZC fast path. */
typedef struct QcomIrisZcHostHooks {
    int  (*luid_from_mgr)(QcomMfDxgiDeviceManager *mgr, uint32_t *low, int32_t *high);
    int  (*luid_from_device)(QcomD3d11Device *dev, uint32_t *low, int32_t *high);
    int  (*kmt_open)(uint32_t low, int32_t high, uint32_t *out_dev_handle);
    void (*kmt_close)(uint32_t dev_handle);
    int  (*gem_new)(uint64_t size, uint32_t *out_handle);
    int  (*gem_mmap)(uint32_t handle, uint64_t size, void **out_va);
    void (*gem_munmap)(uint32_t handle, void *va);
    void (*gem_close)(uint32_t handle);
} QcomIrisZcHostHooks;
static const QcomIrisZcHostHooks *g_zc_host_hooks = NULL;
#endif

/* ---- KMT / Adreno GEM primitives ---- */

#ifndef WIN_IRIS_MFT_HOST_TEST
static int iris_zc_escape(QcomIrisZcRing *z, uint32_t nr, const void *in, uint32_t in_size,
                          void *out, uint32_t out_size) {
    if (!z || !z->kmt_ready || !z->pfn_escape) return 0;
    QcomTopazEscape *esc = (QcomTopazEscape *)mft_alloc(sizeof(QcomTopazEscape));
    if (!esc) return 0;
    esc->magic = QCOM_TOPAZ_ESC_MAGIC;
    esc->nr    = nr;
    esc->size  = in_size;
    if (in && in_size && in_size <= sizeof(esc->data)) memcpy(esc->data, in, in_size);
    QcomD3dkmtEscape e;
    memset(&e, 0, sizeof(e));
    e.hAdapter             = z->h_adapter;
    e.hDevice              = z->h_device;
    e.Type                 = 0U; /* D3DKMT_ESCAPE_DRIVERPRIVATE */
    e.Flags                = 0U;
    e.pPrivateDriverData   = esc;
    e.PrivateDriverDataSize = (uint32_t)sizeof(QcomTopazEscape);
    int32_t st = z->pfn_escape(&e);
    int ok = (st == 0 && esc->ret == 0);
    if (ok && out && out_size && out_size <= sizeof(esc->data)) memcpy(out, esc->data, out_size);
    mft_free(esc);
    return ok;
}
#endif

static int iris_zc_gem_new(QcomIrisZcRing *z, uint32_t size, uint32_t *out_handle) {
#ifdef WIN_IRIS_MFT_HOST_TEST
    (void)z;
    if (!g_zc_host_hooks || !g_zc_host_hooks->gem_new) return 0;
    return g_zc_host_hooks->gem_new((uint64_t)size, out_handle);
#else
    QcomTopazGemNew g;
    memset(&g, 0, sizeof(g));
    g.size  = (uint64_t)size;
    g.flags = QCOM_MSM_BO_WC | QCOM_MSM_BO_SCANOUT;
    if (!iris_zc_escape(z, QCOM_TOPAZ_NR_GEM_NEW, &g, (uint32_t)sizeof(g), &g, (uint32_t)sizeof(g))) return 0;
    if (!g.handle) return 0;
    *out_handle = g.handle;
    return 1;
#endif
}

static int iris_zc_gem_mmap(QcomIrisZcRing *z, uint32_t handle, uint32_t size, void **out_va) {
#ifdef WIN_IRIS_MFT_HOST_TEST
    (void)z;
    if (!g_zc_host_hooks || !g_zc_host_hooks->gem_mmap) return 0;
    return g_zc_host_hooks->gem_mmap(handle, (uint64_t)size, out_va);
#else
    QcomTopazMmap m;
    memset(&m, 0, sizeof(m));
    m.offset = ((uint64_t)handle) << 12; /* Adreno Mmap: handle = A->offset >> PAGE_SHIFT */
    m.size   = (uint64_t)size;
    if (!iris_zc_escape(z, QCOM_TOPAZ_NR_MMAP, &m, (uint32_t)sizeof(m), &m, (uint32_t)sizeof(m))) return 0;
    if (!m.addr) return 0;
    *out_va = (void *)(uintptr_t)m.addr;
    return 1;
#endif
}

static void iris_zc_gem_munmap(QcomIrisZcRing *z, void *va) {
#ifdef WIN_IRIS_MFT_HOST_TEST
    (void)z;
    if (g_zc_host_hooks && g_zc_host_hooks->gem_munmap) g_zc_host_hooks->gem_munmap(0U, va);
#else
    QcomTopazMunmap u;
    memset(&u, 0, sizeof(u));
    u.addr = (uint64_t)(uintptr_t)va;
    (void)iris_zc_escape(z, QCOM_TOPAZ_NR_MUNMAP, &u, (uint32_t)sizeof(u), NULL, 0U);
#endif
}

static void iris_zc_gem_close(QcomIrisZcRing *z, uint32_t handle) {
#ifdef WIN_IRIS_MFT_HOST_TEST
    (void)z;
    if (g_zc_host_hooks && g_zc_host_hooks->gem_close) g_zc_host_hooks->gem_close(handle);
#else
    QcomTopazGemClose c;
    memset(&c, 0, sizeof(c));
    c.handle = handle;
    (void)iris_zc_escape(z, QCOM_TOPAZ_NR_GEM_CLOSE, &c, (uint32_t)sizeof(c), NULL, 0U);
#endif
}

#ifndef WIN_IRIS_MFT_HOST_TEST
/* ---- Adapter LUID discovery via the caller's D3D11 device / IMFDXGIDeviceManager ---- */
static int iris_zc_luid_from_dxgi_device(QcomD3d11Device *dev, uint32_t *out_low, int32_t *out_high) {
    if (!dev || !dev->lpVtbl || !dev->lpVtbl->QueryInterface) return 0;
    QcomDxgiDevice *dxdev = NULL;
    if (dev->lpVtbl->QueryInterface((void *)dev, &IID_IDXGIDevice_g, (void **)&dxdev) < 0 || !dxdev) return 0;
    int ok = 0;
    if (dxdev->lpVtbl && dxdev->lpVtbl->GetAdapter) {
        QcomDxgiAdapter *adapter = NULL;
        if (dxdev->lpVtbl->GetAdapter(dxdev, (void **)&adapter) >= 0 && adapter) {
            if (adapter->lpVtbl && adapter->lpVtbl->GetDesc) {
                QcomDxgiAdapterDesc desc;
                memset(&desc, 0, sizeof(desc));
                if (adapter->lpVtbl->GetDesc(adapter, &desc) >= 0) {
                    *out_low  = desc.AdapterLuid.LowPart;
                    *out_high = desc.AdapterLuid.HighPart;
                    ok = 1;
                }
            }
            if (adapter->lpVtbl && adapter->lpVtbl->Release) adapter->lpVtbl->Release(adapter);
        }
    }
    if (dxdev->lpVtbl && dxdev->lpVtbl->Release) dxdev->lpVtbl->Release(dxdev);
    return ok;
}

static int iris_zc_luid_from_mgr(QcomMfDxgiDeviceManager *mgr, uint32_t *out_low, int32_t *out_high) {
    if (!mgr || !mgr->lpVtbl) return 0;
    const QcomMfDxgiDeviceManagerVtbl *vt = mgr->lpVtbl;
    if (!vt->OpenDeviceHandle || !vt->LockDevice || !vt->UnlockDevice || !vt->CloseDeviceHandle) return 0;
    HANDLE hDev = NULL;
    if (vt->OpenDeviceHandle(mgr, &hDev) < 0 || !hDev) return 0;
    int ok = 0;
    QcomD3d11Device *d3ddev = NULL;
    if (vt->LockDevice(mgr, hDev, &IID_ID3D11Device_g, (void **)&d3ddev, 1) >= 0 && d3ddev) {
        ok = iris_zc_luid_from_dxgi_device(d3ddev, out_low, out_high);
        if (d3ddev->lpVtbl && d3ddev->lpVtbl->Release) d3ddev->lpVtbl->Release(d3ddev);
        (void)vt->UnlockDevice(mgr, hDev, 1);
    }
    (void)vt->CloseDeviceHandle(mgr, hDev);
    return ok;
}

/* Process-wide cached gdi32.dll KMT entrypoints: LoadLibraryW/GetProcAddress are resolved ONCE per
 * process instead of leaking a module reference on every MFT/tab open-close cycle. */
static HMODULE g_iris_zc_gdi_mod = NULL;
static QcomPfnD3dkmtOpenAdapterFromLuid g_iris_zc_pfn_open_adapter = NULL;
static QcomPfnD3dkmtCreateDevice        g_iris_zc_pfn_create_device = NULL;
static QcomPfnD3dkmtDestroyDevice       g_iris_zc_pfn_destroy_device = NULL;
static QcomPfnD3dkmtCloseAdapter        g_iris_zc_pfn_close_adapter = NULL;
static QcomPfnD3dkmtEscape              g_iris_zc_pfn_escape = NULL;

static int iris_zc_kmt_resolve(QcomIrisZcRing *z) {
    if (!g_iris_zc_gdi_mod) g_iris_zc_gdi_mod = (HMODULE)LoadLibraryW(L"gdi32.dll");
    if (!g_iris_zc_gdi_mod) return 0;
    if (!g_iris_zc_pfn_escape) {
        g_iris_zc_pfn_open_adapter  = (QcomPfnD3dkmtOpenAdapterFromLuid)GetProcAddress(g_iris_zc_gdi_mod, "D3DKMTOpenAdapterFromLuid");
        g_iris_zc_pfn_create_device = (QcomPfnD3dkmtCreateDevice)GetProcAddress(g_iris_zc_gdi_mod, "D3DKMTCreateDevice");
        g_iris_zc_pfn_destroy_device= (QcomPfnD3dkmtDestroyDevice)GetProcAddress(g_iris_zc_gdi_mod, "D3DKMTDestroyDevice");
        g_iris_zc_pfn_close_adapter = (QcomPfnD3dkmtCloseAdapter)GetProcAddress(g_iris_zc_gdi_mod, "D3DKMTCloseAdapter");
        g_iris_zc_pfn_escape        = (QcomPfnD3dkmtEscape)GetProcAddress(g_iris_zc_gdi_mod, "D3DKMTEscape");
    }
    z->h_gdi             = g_iris_zc_gdi_mod;
    z->pfn_open_adapter  = g_iris_zc_pfn_open_adapter;
    z->pfn_create_device = g_iris_zc_pfn_create_device;
    z->pfn_destroy_device= g_iris_zc_pfn_destroy_device;
    z->pfn_close_adapter = g_iris_zc_pfn_close_adapter;
    z->pfn_escape        = g_iris_zc_pfn_escape;
    return (z->pfn_open_adapter && z->pfn_create_device && z->pfn_destroy_device &&
            z->pfn_close_adapter && z->pfn_escape) ? 1 : 0;
}

static int iris_zc_kmt_open_luid(QcomIrisZcRing *z, uint32_t low, int32_t high) {
    if (z->kmt_ready) return 1;
    if (!iris_zc_kmt_resolve(z)) return 0;
    if (!z->pfn_open_adapter || !z->pfn_create_device || !z->pfn_destroy_device ||
        !z->pfn_close_adapter || !z->pfn_escape) return 0;
    QcomD3dkmtOpenAdapterFromLuid oa;
    memset(&oa, 0, sizeof(oa));
    oa.AdapterLuid.LowPart  = low;
    oa.AdapterLuid.HighPart = high;
    if (z->pfn_open_adapter(&oa) != 0 || oa.hAdapter == 0U) return 0;
    z->h_adapter = oa.hAdapter;
    QcomD3dkmtCreateDevice cd;
    memset(&cd, 0, sizeof(cd));
    cd.u.hAdapter = z->h_adapter;
    if (z->pfn_create_device(&cd) != 0 || cd.hDevice == 0U) {
        uint32_t a = z->h_adapter;
        (void)z->pfn_close_adapter(&a);
        z->h_adapter = 0U;
        return 0;
    }
    z->h_device  = cd.hDevice;
    z->kmt_ready = 1;
    return 1;
}
#endif

/* Probe using IMFDXGIDeviceManager (WinQcomIrisMft decoder path). Returns 1 when KMT device is ready. */
static int iris_zc_probe_mgr(QcomIrisZcRing *z, QcomMfDxgiDeviceManager *mgr) {
    if (!z || z->failed || !mgr) return 0;
    if (z->kmt_ready) return 1;
    uint32_t low = 0U;
    int32_t  high = 0;
#ifdef WIN_IRIS_MFT_HOST_TEST
    if (!g_zc_host_hooks || !g_zc_host_hooks->luid_from_mgr || !g_zc_host_hooks->kmt_open) return 0;
    if (!g_zc_host_hooks->luid_from_mgr(mgr, &low, &high)) return 0;
    uint32_t hdev = 0U;
    if (!g_zc_host_hooks->kmt_open(low, high, &hdev) || !hdev) return 0;
    z->h_device  = hdev;
    z->kmt_ready = 1;
    return 1;
#else
    if (!iris_zc_luid_from_mgr(mgr, &low, &high)) return 0;
    return iris_zc_kmt_open_luid(z, low, high);
#endif
}

/* Probe using the output view's ID3D11Device (QcomIrisD3d11Va.h path). Returns 1 when KMT device is ready. */
static int iris_zc_probe_device(QcomIrisZcRing *z, QcomD3d11Device *dev) {
    if (!z || z->failed || !dev) return 0;
    if (z->kmt_ready) return 1;
    uint32_t low = 0U;
    int32_t  high = 0;
#ifdef WIN_IRIS_MFT_HOST_TEST
    (void)dev;
    if (!g_zc_host_hooks || !g_zc_host_hooks->luid_from_device || !g_zc_host_hooks->kmt_open) return 0;
    if (!g_zc_host_hooks->luid_from_device(dev, &low, &high)) return 0;
    uint32_t hdev = 0U;
    if (!g_zc_host_hooks->kmt_open(low, high, &hdev) || !hdev) return 0;
    z->h_device  = hdev;
    z->kmt_ready = 1;
    return 1;
#else
    if (!iris_zc_luid_from_dxgi_device(dev, &low, &high)) return 0;
    return iris_zc_kmt_open_luid(z, low, high);
#endif
}

/* ---- Ring lifecycle ---- */

/* Drop all user mappings + GEM handles. KMD must already have unpinned them (session closed or ATTACH replaced ring). */
static void iris_zc_release_ring(QcomIrisZcRing *z) {
    if (!z) return;
    for (uint32_t i = 0; i < IRIS_ZC_MAX_BUFS; i++) {
        if (z->bufs[i].mapped && z->bufs[i].va) {
            if (z->kmt_ready) iris_zc_gem_munmap(z, z->bufs[i].va);
            z->bufs[i].va     = NULL;
            z->bufs[i].mapped = 0;
        }
        if (z->bufs[i].gem_handle) {
            if (z->kmt_ready) iris_zc_gem_close(z, z->bufs[i].gem_handle);
            z->bufs[i].gem_handle = 0U;
        }
        z->bufs[i].size = 0U;
    }
    if (z->reserved_bytes != 0ULL) {
        (void)__atomic_sub_fetch(&g_iris_zc_live_bytes, z->reserved_bytes, __ATOMIC_RELAXED);
        z->reserved_bytes = 0ULL;
    }
    z->buf_count    = 0U;
    z->buf_size     = 0U;
    z->release_mask = 0U;
    z->attached     = 0;
}

static void iris_zc_close_kmt(QcomIrisZcRing *z) {
    if (!z) return;
    iris_zc_release_ring(z);
#ifdef WIN_IRIS_MFT_HOST_TEST
    if (z->kmt_ready && z->h_device && g_zc_host_hooks && g_zc_host_hooks->kmt_close)
        g_zc_host_hooks->kmt_close(z->h_device);
#else
    if (z->kmt_ready) {
        if (z->h_device && z->pfn_destroy_device) {
            uint32_t h = z->h_device;
            (void)z->pfn_destroy_device(&h);
        }
        if (z->h_adapter && z->pfn_close_adapter) {
            uint32_t a = z->h_adapter;
            (void)z->pfn_close_adapter(&a);
        }
    }
#endif
    z->h_device    = 0U;
    z->h_adapter   = 0U;
    z->kmt_ready   = 0;
    z->session_zc  = 0;
    z->zc_frames   = 0U;
    z->last_buf_index = 0U;
#ifndef WIN_IRIS_MFT_HOST_TEST
    /* gdi32 module is process-cached; just detach cached pointers from this ring instance */
    z->h_gdi              = NULL;
    z->pfn_open_adapter   = NULL;
    z->pfn_create_device  = NULL;
    z->pfn_destroy_device = NULL;
    z->pfn_close_adapter  = NULL;
    z->pfn_escape         = NULL;
#endif
}

/* Allocate a fresh Adreno GEM BO ring and attach it to the Iris session (IOCTL_IRIS_ATTACH_GPU_BUFS). */
static int iris_zc_attach(QcomIrisZcRing *z, HANDLE h_dev, uint32_t session_handle,
                          uint32_t min_count, uint32_t req_size,
                          uint32_t *out_stride, uint32_t *out_height) {
    if (!z || !h_dev || !session_handle || !z->kmt_ready) return 0;
    /* Honor req_buf_count / min_buf_count up to IRIS_ZC_MAX_BUFS (16): AV1 needs 11+ buffers and
     * VP9 9+ at 4K P010 without starving DPB/output rotation. Bounded by per-ring/process budgets. */
    uint32_t cnt = (min_count < 2U) ? 2U : min_count;
    if (cnt > IRIS_ZC_MAX_BUFS) cnt = IRIS_ZC_MAX_BUFS;
    uint32_t osz = (req_size + 4095U) & ~4095U;
    if (osz < 4096U) osz = 4096U;
    if ((uint64_t)osz > QCOM_IRIS_ZC_BUF_MAX_BYTES) return 0;

    uint64_t ring_total = (uint64_t)cnt * (uint64_t)osz;
    /* Never clamp cnt below firmware min_count: starving DPB rotation hangs/glitches multi-tab 4K.
     * If this ring cannot fit the ring budget, decline cleanly so caller falls back to CPU path. */
    if (ring_total > QCOM_IRIS_ZC_RING_BUDGET_BYTES) return 0;
    uint64_t live = __atomic_load_n(&g_iris_zc_live_bytes, __ATOMIC_RELAXED);
    uint64_t own  = z->reserved_bytes;
    uint64_t live_other = (live > own) ? (live - own) : 0ULL;
    if (live_other >= QCOM_IRIS_ZC_PROC_BUDGET_BYTES) return 0;
    uint64_t avail = QCOM_IRIS_ZC_PROC_BUDGET_BYTES - live_other;
    if (ring_total > avail) return 0;

    QcomIrisZcBuf newbufs[IRIS_ZC_MAX_BUFS];
    memset(newbufs, 0, sizeof(newbufs));
    int ok = 1;
    for (uint32_t i = 0; ok && i < cnt; i++) {
        uint32_t gh = 0U;
        if (!iris_zc_gem_new(z, osz, &gh) || !gh) { ok = 0; break; }
        newbufs[i].gem_handle = gh;
        newbufs[i].size       = osz;
        void *va = NULL;
        if (!iris_zc_gem_mmap(z, gh, osz, &va) || !va) { ok = 0; break; }
        newbufs[i].va     = va;
        newbufs[i].mapped = 1;
    }

    WIN_IRIS_ATTACH_BUFS_RESP resp;
    memset(&resp, 0, sizeof(resp));
    if (ok) {
        WIN_IRIS_ATTACH_BUFS_REQ req;
        memset(&req, 0, sizeof(req));
        req.session_handle = session_handle;
        req.buf_count      = cnt;
        for (uint32_t i = 0; i < cnt; i++) {
            req.gem_handles[i] = newbufs[i].gem_handle;
            req.buf_sizes[i]   = newbufs[i].size;
        }
        DWORD ret = 0;
        BOOL iok = mft_dev_ioctl(h_dev, IOCTL_IRIS_ATTACH_GPU_BUFS,
                                 &req, (DWORD)sizeof(req), &resp, (DWORD)sizeof(resp), &ret);
        if (!iok || ret < sizeof(resp) || resp.status != 0 || resp.attached_count != cnt) ok = 0;
    }

    /* Swap rings ONLY after the KMD ATTACH succeeded (old ring is then unpinned and HW stopped). If the
 * ioctl failed early (validation/min_count/budget), the old ring may still be pinned by KMD: keep it
 * mapped until session close / fallback/Release, and only free this attempt's fresh GEMs. */
    if (!ok) {
        for (uint32_t i = 0; i < cnt; i++) {
            if (newbufs[i].mapped && newbufs[i].va) iris_zc_gem_munmap(z, newbufs[i].va);
            if (newbufs[i].gem_handle) iris_zc_gem_close(z, newbufs[i].gem_handle);
        }
        return 0;
    }
    iris_zc_release_ring(z);
    for (uint32_t i = 0; i < cnt; i++) z->bufs[i] = newbufs[i];
    z->buf_count      = cnt;
    z->buf_size       = osz;
    z->reserved_bytes = ring_total;
    (void)__atomic_add_fetch(&g_iris_zc_live_bytes, ring_total, __ATOMIC_RELAXED);
    z->attached       = 1;
    z->release_mask   = 0U;
    if (out_stride) *out_stride = resp.output_stride;
    if (out_height) *out_height = resp.output_height;
    return 1;
}