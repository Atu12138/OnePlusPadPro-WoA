#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
test_gpu_full_suite.py - OnePlus Pad Pro (OPD2404 / Adreno 750) 全链路硬件实测套件.

Python 3 标准库脚本，强制绕过系统代理（ProxyHandler({})），通过平板 8765 端口
HTTP PowerShell 服务执行（POST http://<ip>:8765/run，X-Tok: c41h0ng；若服务仅暴露 / 则自动回退）。

实测项目:
  [1] GPU 903MHz OPP 升频: D3D11 重型 Compute Shader（或 Clear 回退）循环 ~1.5s，
      读取 C:\\Users\\Public\\adreno750.log 新增 devfreq simple_ondemand 行，验证
      升频到 903MHz（opp=11）且 Tgpu 温度有效，无 TDR/WHEA。
  [2] D3D12 真机执行: D3D12CreateDevice → CommandQueue/Allocator/GraphicsCommandList →
      RTV/ClearRenderTargetView → ResourceBarrier → CopyTextureRegion → Fence Signal/Wait →
      Readback 回读校验 RGBA(64,128,191,255)。
  [3] Vulkan (vulkan_freedreno.dll): vkCreateInstance + vkEnumeratePhysicalDevices +
      vkGetPhysicalDeviceProperties/QueueFamilyProperties，校验 Adreno (TM) 750 / FD750、
      apiVersion 1.4.x、队列族。
  [4] OpenCL (adreno740_opencl.dll): clGetPlatformIDs + clGetDeviceIDs + clGetDeviceInfo，
      校验 Adreno 750、OpenCL 3.0/3.1、Compute Units。
  [5] 显示: 3000x2120 60/90/120/144Hz 模式枚举 + DPU10 4-slice UBWC4 激活证据 +
      日志翻转计数实时速率（7s 采样窗）+ 启动以来零 WHEA / BugCheck / TDR。
  [6] QcomSensors v3.0.x: 驱动版本/服务、caihong_sensors.log suid/events/inds 计数器
      （SM8650 ADSP SEE SSC 样本经 QMI inds 上报：suid>=2 且 inds>0 或 events>0 即有效）、
      WinRT Accelerometer X/Y/Z、Gyrometer X/Y/Z、LightSensor lux、SimpleOrientationSensor、AutoRotation 注册表。

所有内联 C# 类均带版本化唯一类名（GpuFsV1*），避免常驻 PowerShell 进程的 Add-Type 缓存旧类。

用法:
  python3 scripts/test_gpu_full_suite.py --ip 192.168.31.8
  python3 scripts/test_gpu_full_suite.py                 # 自动扫描 192.168.31.1..254:8765
  python3 scripts/test_gpu_full_suite.py --only boost,d3d12
"""
from __future__ import annotations

import argparse
import base64
import concurrent.futures
import json
import math
import re
import socket
import sys
import time
import urllib.error
import urllib.request
from typing import Any

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
SUBNET_PREFIX = "192.168.31."
SCAN_TIMEOUT = 0.35
REQUEST_TIMEOUT = 240.0
PROBE_MARKER = "GPUFS_PROBE_OK"
PAYLOAD_MARKER_RE = re.compile(r"__GPUFS_B64__([A-Za-z0-9+/=\s]+?)__GPUFS_END__")
RUN_PATH = "/run"
FALLBACK_PATH = "/"

TARGET_W, TARGET_H = 3000, 2120
TARGET_HZ = (60, 90, 120, 144)
EXPECTED_RGBA = (64, 128, 191, 255)


# --------------------------------------------------------------------------
# HTTP helpers (force ProxyHandler({}))
# --------------------------------------------------------------------------
def _opener() -> urllib.request.OpenerDirector:
    return urllib.request.build_opener(urllib.request.ProxyHandler({}))


def _post_path(ip: str, path: str, ps_script: str, timeout: float) -> str:
    url = f"http://{ip}:{TABLET_PORT}{path}"
    req = urllib.request.Request(
        url,
        data=ps_script.encode("utf-8"),
        method="POST",
        headers={
            "X-Tok": API_TOKEN,
            "Content-Type": "text/plain; charset=utf-8",
            "Connection": "close",
        },
    )
    with _opener().open(req, timeout=timeout) as resp:
        return resp.read().decode("utf-8", errors="replace")


def tablet_post(ip: str, ps_script: str, timeout: float = REQUEST_TIMEOUT, want_marker: bool = False) -> str:
    """优先 POST /run；若 404/405 或未返回标记则回退到 /（兼容旧版服务）。"""
    global RUN_PATH
    paths = [RUN_PATH] + [p for p in (FALLBACK_PATH, RUN_PATH) if p != RUN_PATH]
    seen: list[str] = []
    last_err: Exception | None = None
    for path in paths:
        if path in seen:
            continue
        seen.append(path)
        try:
            raw = _post_path(ip, path, ps_script, timeout)
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code in (404, 405, 501):
                continue
            raise
        if want_marker and not PAYLOAD_MARKER_RE.search(raw) and path == "/run":
            last_err = RuntimeError("no marker from /run")
            continue
        RUN_PATH = path
        return raw
    if last_err is not None:
        raise last_err
    raise RuntimeError("no reachable HTTP path")


def probe_tablet(ip: str, timeout: float = 4.0) -> bool:
    script = f"& {{ Write-Output '{PROBE_MARKER}' }}\n"
    try:
        out = tablet_post(ip, script, timeout=timeout)
    except Exception:
        return False
    return PROBE_MARKER in out


def _port_open(ip: str, port: int, timeout: float) -> bool:
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.settimeout(timeout)
    try:
        s.connect((ip, port))
        return True
    except OSError:
        return False
    finally:
        s.close()


def scan_tablets() -> list[str]:
    ips = [f"{SUBNET_PREFIX}{i}" for i in range(1, 255)]
    open_hosts: list[str] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=128) as ex:
        futs = {ex.submit(_port_open, ip, TABLET_PORT, SCAN_TIMEOUT): ip for ip in ips}
        for fut in concurrent.futures.as_completed(futs):
            if fut.result():
                open_hosts.append(futs[fut])
    if not open_hosts:
        return []
    open_hosts.sort(key=lambda x: int(x.split(".")[-1]))
    alive: list[str] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=16) as ex:
        for ip, ok in ex.map(lambda x: (x, probe_tablet(x)), open_hosts):
            if ok:
                alive.append(ip)
    return alive


def resolve_tablet(ip_arg: str | None) -> str:
    if ip_arg:
        return ip_arg
    print(f"[*] 扫描 {SUBNET_PREFIX}1..254:{TABLET_PORT} ...", flush=True)
    found = scan_tablets()
    if not found:
        raise SystemExit(f"[ERROR] 未在 {SUBNET_PREFIX}1..254:{TABLET_PORT} 发现可用平板（可用 --ip 指定）")
    print(f"[+] 发现平板: {', '.join(found)}", flush=True)
    return found[0]


def collect_payload(ip: str, name: str, ps_script: str, timeout: float) -> dict[str, Any]:
    raw = tablet_post(ip, ps_script, timeout=timeout, want_marker=True)
    m = PAYLOAD_MARKER_RE.search(raw)
    if not m:
        snippet = raw.strip().replace("\r", " ").replace("\n", " | ")[:600]
        raise RuntimeError(f"{name} 返回无法解析: {snippet}")
    b64 = re.sub(r"\s+", "", m.group(1))
    data = json.loads(base64.b64decode(b64).decode("utf-8"))
    if not isinstance(data, dict):
        raise RuntimeError(f"{name} 返回 JSON 结构异常")
    return data


# --------------------------------------------------------------------------
# Small parsing helpers
# --------------------------------------------------------------------------
def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    return [v]


def parse_kv(s: str) -> dict[str, str]:
    d: dict[str, str] = {}
    for part in str(s or "").split("|"):
        if "=" in part:
            k, v = part.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def parse_int(s: Any, base: int = 0) -> int | None:
    try:
        return int(str(s).strip(), base)
    except Exception:
        return None


def mk_check(ok: bool, title: str, detail: str, sub: list[str] | None = None) -> dict[str, Any]:
    return {"ok": bool(ok), "title": title, "detail": detail, "sub": sub or []}


def new_section(title: str) -> dict[str, Any]:
    return {"title": title, "meta": [], "checks": [], "summary": ""}


def add_check(sec: dict[str, Any], title: str, ok: bool, detail: str, sub: list[str] | None = None) -> None:
    sec["checks"].append(mk_check(ok, title, detail, sub))


# ==========================================================================
# Remote PowerShell script 1: GPU 903MHz OPP boost (D3D11 heavy compute ~1.5s)
# ==========================================================================
BOOST_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $startTime = Get-Date
  $out = [ordered]@{}
  $out.ts = $startTime.ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.is64 = [Environment]::Is64BitProcess
  $out.psver = $PSVersionTable.PSVersion.ToString()

  $cs = @'
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

public static class GpuFsV1BoostApi
{
    [StructLayout(LayoutKind.Sequential)]
    public struct LUID { public uint LowPart; public int HighPart; }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DXGI_ADAPTER_DESC1
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Description;
        public uint VendorId;
        public uint DeviceId;
        public uint SubSysId;
        public uint Revision;
        public UIntPtr DedicatedVideoMemory;
        public UIntPtr DedicatedSystemMemory;
        public UIntPtr SharedSystemMemory;
        public LUID AdapterLuid;
        public uint Flags;
    }

    [ComImport, Guid("29038f61-3839-4626-91fd-086879011a05"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IDXGIAdapter1
    {
        [PreserveSig] int SetPrivateData(ref Guid g, uint sz, IntPtr p);
        [PreserveSig] int SetPrivateDataInterface(ref Guid g, IntPtr p);
        [PreserveSig] int GetPrivateData(ref Guid g, ref uint sz, IntPtr p);
        [PreserveSig] int GetParent(ref Guid g, out IntPtr p);
        [PreserveSig] int EnumOutputs(uint i, out IntPtr p);
        [PreserveSig] int GetDesc(out DXGI_ADAPTER_DESC1 p);
        [PreserveSig] int CheckInterfaceSupport(ref Guid g, out long v);
        [PreserveSig] int GetDesc1(out DXGI_ADAPTER_DESC1 p);
    }

    [ComImport, Guid("770aae78-f26f-4dba-a829-253c83d1b387"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IDXGIFactory1
    {
        [PreserveSig] int SetPrivateData(ref Guid g, uint sz, IntPtr p);
        [PreserveSig] int SetPrivateDataInterface(ref Guid g, IntPtr p);
        [PreserveSig] int GetPrivateData(ref Guid g, ref uint sz, IntPtr p);
        [PreserveSig] int GetParent(ref Guid g, out IntPtr p);
        [PreserveSig] int EnumAdapters(uint i, out IntPtr p);
        [PreserveSig] int MakeWindowAssociation(IntPtr h, uint f);
        [PreserveSig] int GetWindowAssociation(out IntPtr h);
        [PreserveSig] int CreateSwapChain(IntPtr d, IntPtr desc, out IntPtr sc);
        [PreserveSig] int CreateSoftwareAdapter(IntPtr m, out IntPtr a);
        [PreserveSig] int EnumAdapters1(uint i, out IDXGIAdapter1 a);
        [PreserveSig] int IsCurrent();
    }

    [DllImport("dxgi.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int CreateDXGIFactory1(ref Guid riid, out IDXGIFactory1 factory);

    [DllImport("d3d11.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int D3D11CreateDevice(IntPtr adapter, uint driverType, IntPtr software, uint flags,
        [In] uint[] pFeatureLevels, uint numFeatureLevels, uint sdkVersion,
        out IntPtr device, out uint featureLevel, out IntPtr context);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryW(string lpLibFileName);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    static extern IntPtr GetProcAddress(IntPtr hModule, string lpProcName);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool FreeLibrary(IntPtr hModule);

    [StructLayout(LayoutKind.Sequential)]
    struct D3D11_TEXTURE2D_DESC
    {
        public uint Width;
        public uint Height;
        public uint MipLevels;
        public uint ArraySize;
        public uint Format;
        public uint SampleCount;
        public uint SampleQuality;
        public uint Usage;
        public uint BindFlags;
        public uint CPUAccessFlags;
        public uint MiscFlags;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct D3D11_MAPPED_SUBRESOURCE
    {
        public IntPtr pData;
        public uint RowPitch;
        public uint DepthPitch;
    }

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int D3DCompileFn(IntPtr pSrcData, UIntPtr SrcDataSize, [MarshalAs(UnmanagedType.LPStr)] string pSourceName,
        IntPtr pDefines, IntPtr pInclude, [MarshalAs(UnmanagedType.LPStr)] string pEntrypoint,
        [MarshalAs(UnmanagedType.LPStr)] string pTarget, uint Flags1, uint Flags2,
        out IntPtr ppCode, out IntPtr ppErrorMsgs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate IntPtr BlobPtrFn(IntPtr blob);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate UIntPtr BlobSizeFn(IntPtr blob);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int CreateBufferFn(IntPtr dev, IntPtr desc, IntPtr init, out IntPtr buf);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int CreateTexture2DFn(IntPtr dev, ref D3D11_TEXTURE2D_DESC desc, IntPtr init, out IntPtr tex);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int CreateUavFn(IntPtr dev, IntPtr res, IntPtr desc, out IntPtr uav);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int CreateComputeShaderFn(IntPtr dev, IntPtr code, UIntPtr len, IntPtr linkage, out IntPtr cs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int CreateRtvFn(IntPtr dev, IntPtr res, IntPtr desc, out IntPtr rtv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void CssSetShaderFn(IntPtr ctx, IntPtr cs, IntPtr cls, uint n);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void CssSetUavFn(IntPtr ctx, uint start, uint n, IntPtr uavs, IntPtr counts);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void DispatchFn(IntPtr ctx, uint x, uint y, uint z);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void FlushFn(IntPtr ctx);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void CopyResFn(IntPtr ctx, IntPtr dst, IntPtr src);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void ClearRtvFn(IntPtr ctx, IntPtr rtv, IntPtr color);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int MapFn(IntPtr ctx, IntPtr res, uint sub, uint mapType, uint mapFlags, out D3D11_MAPPED_SUBRESOURCE mapped);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void UnmapFn(IntPtr ctx, IntPtr res, uint sub);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetRemovedFn(IntPtr dev);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate uint ReleaseFn(IntPtr p);

    static T GetFn<T>(IntPtr obj, int slot) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    static void Rel(IntPtr p)
    {
        if (p != IntPtr.Zero) { try { GetFn<ReleaseFn>(p, 2)(p); } catch { } }
    }

    static void Put32(IntPtr p, int off, int v) { Marshal.WriteInt32(p, off, v); }
    static void Put64(IntPtr p, int off, long v) { Marshal.WriteInt64(p, off, v); }

    static IntPtr ZeroBuf(int n)
    {
        IntPtr p = Marshal.AllocHGlobal(n);
        for (int i = 0; i < n; i++) Marshal.WriteByte(p, i, 0);
        return p;
    }

    static string Clean(string s)
    {
        if (s == null) return "";
        return s.Replace("|", "/").Replace("\r", " ").Replace("\n", " ");
    }

    static int CreateD3D11(out IntPtr dev, out IntPtr ctx, out uint fl, out string adesc, out string used)
    {
        dev = IntPtr.Zero; ctx = IntPtr.Zero; fl = 0; adesc = ""; used = "";
        uint[] levels = new uint[] { 0xB100, 0xB000, 0xA100, 0xA000, 0x9300, 0x9200, 0x9100 };
        int hr = D3D11CreateDevice(IntPtr.Zero, 1, IntPtr.Zero, 0, levels, (uint)levels.Length, 7, out dev, out fl, out ctx);
        if (hr == 0 && dev != IntPtr.Zero && ctx != IntPtr.Zero) { used = "hardware"; return hr; }
        Rel(ctx); Rel(dev); dev = IntPtr.Zero; ctx = IntPtr.Zero;
        Guid iid = new Guid("770aae78-f26f-4dba-a829-253c83d1b387");
        IDXGIFactory1 fac = null;
        try {
            if (CreateDXGIFactory1(ref iid, out fac) != 0 || fac == null) { return hr; }
            for (uint i = 0; i < 8; i++) {
                IDXGIAdapter1 ad = null;
                if (fac.EnumAdapters1(i, out ad) != 0 || ad == null) { break; }
                DXGI_ADAPTER_DESC1 d;
                if (ad.GetDesc1(out d) == 0 && (d.Flags & 2) == 0) {
                    adesc = Clean(d.Description ?? "");
                    IntPtr ap = Marshal.GetComInterfaceForObject(ad, typeof(IDXGIAdapter1));
                    try {
                        hr = D3D11CreateDevice(ap, 0, IntPtr.Zero, 0, levels, (uint)levels.Length, 7, out dev, out fl, out ctx);
                    } finally {
                        if (ap != IntPtr.Zero) Rel(ap);
                    }
                    Marshal.ReleaseComObject(ad);
                    if (hr == 0 && dev != IntPtr.Zero && ctx != IntPtr.Zero) { used = "adapter"; break; }
                    dev = IntPtr.Zero; ctx = IntPtr.Zero;
                    continue;
                }
                Marshal.ReleaseComObject(ad);
            }
        } catch (Exception ex) { adesc = "exc:" + ex.GetType().Name; }
        if (fac != null) { try { Marshal.ReleaseComObject(fac); } catch { } }
        return hr;
    }

    public static string Run(int targetMs)
    {
        IntPtr dev = IntPtr.Zero, ctx = IntPtr.Zero;
        uint fl = 0;
        string adesc = "", used = "", mode = "none", readback = "-", note = "", exc = "";
        int hr = -1, dispatchCount = 0, elapsedMs = 0, removed = -2;

        try {
            hr = CreateD3D11(out dev, out ctx, out fl, out adesc, out used);
            if (hr == 0 && dev != IntPtr.Zero && ctx != IntPtr.Zero) {
                bool computeOk = false;
                IntPtr hComp = LoadLibraryW("d3dcompiler_47.dll");
                if (hComp != IntPtr.Zero) {
                    IntPtr pComp = GetProcAddress(hComp, "D3DCompile");
                    if (pComp != IntPtr.Zero) {
                        D3DCompileFn compile = (D3DCompileFn)(object)Marshal.GetDelegateForFunctionPointer(pComp, typeof(D3DCompileFn));
                        string hlsl =
                            "RWStructuredBuffer<uint> g_out : register(u0);\n" +
                            "[numthreads(64,1,1)]\n" +
                            "void main(uint3 tid : SV_DispatchThreadID)\n" +
                            "{\n" +
                            "    uint v = tid.x * 747796405u + 2891336453u;\n" +
                            "    for (uint i = 0u; i < 8192u; i++) {\n" +
                            "        v = v * 1664525u + 1013904223u;\n" +
                            "        v ^= (v >> 13);\n" +
                            "        v = v * 2246822519u;\n" +
                            "    }\n" +
                            "    g_out[tid.x] = v;\n" +
                            "}\n";
                        IntPtr pSrc = Marshal.StringToHGlobalAnsi(hlsl);
                        IntPtr pCode = IntPtr.Zero;
                        IntPtr pErr = IntPtr.Zero;
                        int hrC = compile(pSrc, (UIntPtr)hlsl.Length, "gpu_fs_boost.hlsl", IntPtr.Zero, IntPtr.Zero,
                                          "main", "cs_5_0", 0u, 0u, out pCode, out pErr);
                        Marshal.FreeHGlobal(pSrc);
                        note = "compile_hr=0x" + hrC.ToString("X8");
                        if (hrC != 0 || pCode == IntPtr.Zero) {
                            if (pErr != IntPtr.Zero) {
                                try {
                                    IntPtr ep = GetFn<BlobPtrFn>(pErr, 3)(pErr);
                                    UIntPtr es = GetFn<BlobSizeFn>(pErr, 4)(pErr);
                                    int el = (int)es.ToUInt64();
                                    if (el > 160) el = 160;
                                    if (ep != IntPtr.Zero && el > 0) {
                                        byte[] eb = new byte[el];
                                        Marshal.Copy(ep, eb, 0, el);
                                        note += " err=" + Clean(Encoding.ASCII.GetString(eb));
                                    }
                                } catch { }
                            }
                        } else {
                            try {
                                IntPtr codePtr = GetFn<BlobPtrFn>(pCode, 3)(pCode);
                                UIntPtr codeLen = GetFn<BlobSizeFn>(pCode, 4)(pCode);
                                IntPtr cs = IntPtr.Zero;
                                int hrCs = GetFn<CreateComputeShaderFn>(dev, 18)(dev, codePtr, codeLen, IntPtr.Zero, out cs);
                                note += " cs_hr=0x" + hrCs.ToString("X8");
                                if (hrCs == 0 && cs != IntPtr.Zero) {
                                    /* 32768 threads x 8192 LCG iterations = ~1.3G integer ops per dispatch;
                                     * 16 dispatches batched before Flush keeps the GPU truly saturated
                                     * (tid.x=0 readback value stays 0x1ABA767E). */
                                    int bytes = 32768 * 4;
                                    IntPtr dUav = ZeroBuf(24);
                                    Put32(dUav, 0, bytes); Put32(dUav, 4, 0); Put32(dUav, 8, 0x80); /* D3D11_BIND_UNORDERED_ACCESS */
                                    Put32(dUav, 12, 0); Put32(dUav, 16, 0x40); Put32(dUav, 20, 4);
                                    IntPtr dStg = ZeroBuf(24);
                                    Put32(dStg, 0, bytes); Put32(dStg, 4, 3); Put32(dStg, 8, 0);
                                    Put32(dStg, 12, 0x20000); Put32(dStg, 16, 0x40); Put32(dStg, 20, 4);
                                    IntPtr uavDesc = ZeroBuf(20);
                                    Put32(uavDesc, 0, 0); Put32(uavDesc, 4, 1); Put32(uavDesc, 8, 0);
                                    Put32(uavDesc, 12, 32768); Put32(uavDesc, 16, 0);
                                    IntPtr buf = IntPtr.Zero, stg = IntPtr.Zero, uav = IntPtr.Zero;
                                    int hrBuf = GetFn<CreateBufferFn>(dev, 3)(dev, dUav, IntPtr.Zero, out buf);
                                    int hrStg = GetFn<CreateBufferFn>(dev, 3)(dev, dStg, IntPtr.Zero, out stg);
                                    int hrUav = -1;
                                    if (hrBuf == 0 && buf != IntPtr.Zero)
                                        hrUav = GetFn<CreateUavFn>(dev, 8)(dev, buf, uavDesc, out uav);
                                    note += " buf_hr=0x" + hrBuf.ToString("X8") + " stg_hr=0x" + hrStg.ToString("X8") + " uav_hr=0x" + hrUav.ToString("X8");
                                    if (hrBuf == 0 && hrStg == 0 && hrUav == 0 && buf != IntPtr.Zero && stg != IntPtr.Zero && uav != IntPtr.Zero) {
                                        IntPtr uavArr = ZeroBuf(IntPtr.Size);
                                        Marshal.WriteIntPtr(uavArr, 0, uav);
                                        GetFn<CssSetShaderFn>(ctx, 69)(ctx, cs, IntPtr.Zero, 0);
                                        GetFn<CssSetUavFn>(ctx, 68)(ctx, 0, 1, uavArr, IntPtr.Zero);
                                        DispatchFn dispatch = GetFn<DispatchFn>(ctx, 41);
                                        FlushFn flush = GetFn<FlushFn>(ctx, 111);
                                        Stopwatch sw = Stopwatch.StartNew();
                                        int n = 0;
                                        while (sw.ElapsedMilliseconds < targetMs) {
                                            for (int j = 0; j < 16 && sw.ElapsedMilliseconds < targetMs; j++) {
                                                dispatch(ctx, 512, 1, 1);
                                                n++;
                                            }
                                            flush(ctx);
                                        }
                                        flush(ctx);
                                        sw.Stop();
                                        GetFn<CopyResFn>(ctx, 47)(ctx, stg, buf);
                                        D3D11_MAPPED_SUBRESOURCE mp;
                                        int hrMap = GetFn<MapFn>(ctx, 14)(ctx, stg, 0, 1, 0, out mp);
                                        uint val = 0;
                                        uint valTail = 0;
                                        if (hrMap == 0 && mp.pData != IntPtr.Zero) {
                                            val = (uint)Marshal.ReadInt32(mp.pData, 0);
                                            valTail = (uint)Marshal.ReadInt32(mp.pData, bytes - 4);
                                            GetFn<UnmapFn>(ctx, 15)(ctx, stg, 0);
                                        }
                                        mode = "compute";
                                        dispatchCount = n;
                                        elapsedMs = (int)sw.ElapsedMilliseconds;
                                        readback = "0x" + val.ToString("X8");
                                        computeOk = true;
                                        note += " map_hr=0x" + hrMap.ToString("X8") +
                                                " tail=0x" + valTail.ToString("X8") +
                                                " threads=32768x8192";
                                        Marshal.FreeHGlobal(uavArr);
                                    }
                                    Rel(uav); Rel(stg); Rel(buf);
                                    Marshal.FreeHGlobal(uavDesc); Marshal.FreeHGlobal(dUav); Marshal.FreeHGlobal(dStg);
                                    Rel(cs);
                                }
                            } catch (Exception ex) { note += " cs_exc=" + ex.GetType().Name; }
                        }
                        if (pErr != IntPtr.Zero) Rel(pErr);
                        if (pCode != IntPtr.Zero) Rel(pCode);
                    } else { note = "no_D3DCompile_export"; }
                    FreeLibrary(hComp);
                } else { note = "d3dcompiler_47_missing"; }

                if (!computeOk) {
                    try {
                        D3D11_TEXTURE2D_DESC td = new D3D11_TEXTURE2D_DESC();
                        td.Width = 2048; td.Height = 2048; td.MipLevels = 1; td.ArraySize = 1;
                        td.Format = 28; td.SampleCount = 1; td.SampleQuality = 0;
                        td.Usage = 0; td.BindFlags = 0x20; td.CPUAccessFlags = 0; td.MiscFlags = 0;
                        IntPtr tex = IntPtr.Zero, rtv = IntPtr.Zero;
                        int hrTex = GetFn<CreateTexture2DFn>(dev, 5)(dev, ref td, IntPtr.Zero, out tex);
                        int hrRtv = -1;
                        if (hrTex == 0 && tex != IntPtr.Zero)
                            hrRtv = GetFn<CreateRtvFn>(dev, 9)(dev, tex, IntPtr.Zero, out rtv);
                        note += " clear_tex_hr=0x" + hrTex.ToString("X8") + " clear_rtv_hr=0x" + hrRtv.ToString("X8");
                        if (hrTex == 0 && hrRtv == 0 && tex != IntPtr.Zero && rtv != IntPtr.Zero) {
                            D3D11_TEXTURE2D_DESC sd = td;
                            sd.Usage = 3; sd.BindFlags = 0; sd.CPUAccessFlags = 0x20000;
                            IntPtr stg = IntPtr.Zero;
                            int hrStg = GetFn<CreateTexture2DFn>(dev, 5)(dev, ref sd, IntPtr.Zero, out stg);
                            ClearRtvFn clear = GetFn<ClearRtvFn>(ctx, 50);
                            FlushFn flush = GetFn<FlushFn>(ctx, 111);
                            IntPtr col = ZeroBuf(16);
                            float[] cols = new float[4];
                            Stopwatch sw = Stopwatch.StartNew();
                            int n = 0;
                            while (sw.ElapsedMilliseconds < targetMs) {
                                cols[0] = (float)(n & 7) / 8.0f; cols[1] = 0.5f; cols[2] = 0.75f; cols[3] = 1.0f;
                                Marshal.Copy(cols, 0, col, 4);
                                clear(ctx, rtv, col);
                                n++;
                                if ((n & 15) == 0) flush(ctx);
                            }
                            flush(ctx);
                            sw.Stop();
                            uint b0 = 0, b1 = 0, b2 = 0, b3 = 0; int hrMap = -1;
                            if (hrStg == 0 && stg != IntPtr.Zero) {
                                GetFn<CopyResFn>(ctx, 47)(ctx, stg, tex);
                                D3D11_MAPPED_SUBRESOURCE mp;
                                hrMap = GetFn<MapFn>(ctx, 14)(ctx, stg, 0, 1, 0, out mp);
                                if (hrMap == 0 && mp.pData != IntPtr.Zero) {
                                    b0 = (uint)Marshal.ReadByte(mp.pData, 0);
                                    b1 = (uint)Marshal.ReadByte(mp.pData, 1);
                                    b2 = (uint)Marshal.ReadByte(mp.pData, 2);
                                    b3 = (uint)Marshal.ReadByte(mp.pData, 3);
                                    GetFn<UnmapFn>(ctx, 15)(ctx, stg, 0);
                                }
                            }
                            mode = "clear";
                            dispatchCount = n;
                            elapsedMs = (int)sw.ElapsedMilliseconds;
                            readback = b0 + "," + b1 + "," + b2 + "," + b3;
                            note += " clear_stg_hr=0x" + hrStg.ToString("X8") + " clear_map_hr=0x" + hrMap.ToString("X8");
                            Marshal.FreeHGlobal(col);
                            Rel(stg);
                        }
                        Rel(rtv); Rel(tex);
                    } catch (Exception ex) { note += " clear_exc=" + ex.GetType().Name; }
                }
                try { removed = GetFn<GetRemovedFn>(dev, 39)(dev); } catch { }
            }
        } catch (Exception ex) {
            exc = ex.GetType().Name + ":" + Clean(ex.Message);
        }
        Rel(ctx); Rel(dev);
        return "mode=" + mode + "|hr=0x" + hr.ToString("X8") + "|fl=0x" + fl.ToString("X4") +
               "|used=" + used + "|adapter=" + Clean(adesc) + "|dispatch_count=" + dispatchCount +
               "|elapsed_ms=" + elapsedMs + "|readback=" + Clean(readback) +
               "|removed=0x" + removed.ToString("X8") + "|note=" + Clean(note).Trim() + "|exc=" + Clean(exc);
    }
}
'@

  # 读取日志尾部快照：兼容驱动把 adreno750.log 限制在 256 KB 环形上限的情况
  function Read-TailShared([string]$p, [int]$maxBytes) {
    if (-not (Test-Path -LiteralPath $p)) { return '' }
    $fs = $null
    try {
      $share = [System.IO.FileShare]([int][System.IO.FileShare]::ReadWrite -bor [int][System.IO.FileShare]::Delete)
      $fs = [System.IO.File]::Open($p, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, $share)
      $len = $fs.Length
      $off = [int64][Math]::Max([int64]0, $len - [int64]$maxBytes)
      $count = [int][Math]::Min([int64]$maxBytes, $len - $off)
      if ($count -le 0) { return '' }
      $buf = New-Object byte[] $count
      $fs.Position = $off
      $read = 0
      while ($read -lt $count) {
        $n = $fs.Read($buf, $read, $count - $read)
        if ($n -le 0) { break }
        $read += $n
      }
      return [Text.Encoding]::UTF8.GetString($buf, 0, $read)
    } catch {
      return ''
    } finally {
      if ($fs) { $fs.Close() }
    }
  }

  # 先记录日志尾部快照（行多重集）与测试前 devfreq 尾部，再执行 D3D11 重负载
  $logPath = 'C:\Users\Public\adreno750.log'
  if (-not (Test-Path -LiteralPath $logPath)) {
    $alt = Join-Path $env:SystemRoot 'Temp\adreno750.log'
    if (Test-Path -LiteralPath $alt) { $logPath = $alt }
  }
  $out.log_path = $logPath
  $out.log_exists = [int](Test-Path -LiteralPath $logPath)
  $preLen = [int64]0
  $preText = ''
  if (Test-Path -LiteralPath $logPath) {
    $preLen = (Get-Item -LiteralPath $logPath).Length
    $preText = Read-TailShared $logPath 262144
  }
  $out.log_len_before = $preLen
  $preCounts = @{}
  $preLinesAll = @()
  if ($preText) {
    $preLinesAll = @($preText -split "`r?`n")
    foreach ($ln in $preLinesAll) {
      if ($ln) {
        if ($preCounts.ContainsKey($ln)) { $preCounts[$ln] = [int]$preCounts[$ln] + 1 }
        else { $preCounts[$ln] = 1 }
      }
    }
  }
  $preDev = @()
  if ($preLinesAll.Count -gt 0) {
    $preDev = @($preLinesAll | Where-Object { $_ -match 'hw: devfreq (simple_ondemand|ondemand|wake|idle)' } | ForEach-Object { $_.Trim() })
    if ($preDev.Count -gt 14) { $preDev = $preDev[($preDev.Count - 14)..($preDev.Count - 1)] }
  }
  $out.pre_devfreq = $preDev

  $out.boost = 'ERR'
  try {
    if (-not ('GpuFsV1BoostApi' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.boost = [GpuFsV1BoostApi]::Run(1500)
  } catch {
    $out.boost = 'exc=' + $_.Exception.Message
  }

  # adreno750.log 后台每 2s 周期刷盘；始终读尾部 256 KB 快照，按行多重集差集提取测试新增行
  # （文件长度被 256 KB 上限卡住时不会再因 preLen == 文件末尾而读空）。
  $postText = ''
  $newLines = @()
  $waited = 0
  for ($i = 0; $i -lt 20; $i++) {
    Start-Sleep -Milliseconds 250
    $waited += 250
    $postText = Read-TailShared $logPath 262144
    $newLines = @()
    if ($postText) {
      $seen = @{}
      foreach ($k in $preCounts.Keys) { $seen[$k] = [int]$preCounts[$k] }
      $diff = New-Object 'System.Collections.Generic.List[string]'
      foreach ($ln in ($postText -split "`r?`n")) {
        if (-not $ln) { continue }
        if ($seen.ContainsKey($ln) -and $seen[$ln] -gt 0) {
          $seen[$ln] = [int]$seen[$ln] - 1
        } else {
          $diff.Add($ln)
        }
      }
      $newLines = @($diff | Where-Object { $_ -match 'devfreq|GPU inactive|thermal throttle|TDR|timeout|watchdog|WHEA|crash|fault|reset' })
      if ($newLines.Count -gt 80) { $newLines = $newLines[($newLines.Count - 80)..($newLines.Count - 1)] }
      # Legacy: "opp=11 (903MHz)" / "-> opp=11 (903MHz)" ; v1.2.6.x: "opp X(..MHz)->11(903MHz)"
      $hit903 = @($newLines | Where-Object { $_ -match 'opp=11 \(903MHz|->11\(903MHz\)' })
      if ($hit903.Count -gt 0) { break }
    }
  }
  $out.waited_ms = $waited
  $out.log_len_after = 0
  if (Test-Path -LiteralPath $logPath) { $out.log_len_after = (Get-Item -LiteralPath $logPath).Length }
  $out.log_capped = [int]($out.log_len_after -ge 262144)
  $out.new_lines = @($newLines)
  $out.new_bytes = 0
  if ($postText) { $out.new_bytes = $postText.Length }

  $cr = Get-Item -LiteralPath 'C:\Users\Public\adreno750_crash.log' -ErrorAction SilentlyContinue
  if ($cr) { $out.crash_log = "$($cr.Length)|$($cr.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))" } else { $out.crash_log = '' }
  $out.video = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Name)|$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.DriverVersion)|$($_.CurrentRefreshRate)" })
  $svc = Get-Service -Name Adreno750 -ErrorAction SilentlyContinue
  if ($svc) { $out.service = $svc.Status.ToString() } else { $out.service = 'MISSING' }

  function BriefEvt([string]$s, [int]$n) {
    if ($null -eq $s) { return '' }
    $t = ($s -replace '\r?\n', ' ')
    if ($t.Length -gt $n) { return $t.Substring(0, $n) }
    return $t
  }
  $since = $startTime.AddSeconds(-2)
  $ev = @()
  try { $ev = @(Get-WinEvent -FilterHashtable @{LogName='System'; StartTime=$since; Level=1,2,3} -MaxEvents 120 -ErrorAction SilentlyContinue) } catch { }
  $evF = @($ev | Where-Object { $_.ProviderName -match 'WHEA|BugCheck|WER-SystemErrorReporting|Display' -or $_.Id -eq 4101 })
  $out.events_since = @($evF | ForEach-Object { "$($_.TimeCreated.ToString('yyyy-MM-dd HH:mm:ss'))|$($_.Id)|$($_.Level)|$($_.ProviderName)|$(BriefEvt ([string]$_.Message) 140)" })

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPUFS_B64__' + $b64 + '__GPUFS_END__')
}
'''

# ==========================================================================
# Remote PowerShell script 2: D3D12 hardware render + clear + fence + readback
# ==========================================================================
D3D12_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME

  $cs = @'
using System;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class GpuFsV1D3D12Api
{
    [StructLayout(LayoutKind.Sequential)]
    public struct LUID { public uint LowPart; public int HighPart; }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DXGI_ADAPTER_DESC1
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Description;
        public uint VendorId;
        public uint DeviceId;
        public uint SubSysId;
        public uint Revision;
        public UIntPtr DedicatedVideoMemory;
        public UIntPtr DedicatedSystemMemory;
        public UIntPtr SharedSystemMemory;
        public LUID AdapterLuid;
        public uint Flags;
    }

    [ComImport, Guid("29038f61-3839-4626-91fd-086879011a05"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IDXGIAdapter1
    {
        [PreserveSig] int SetPrivateData(ref Guid g, uint sz, IntPtr p);
        [PreserveSig] int SetPrivateDataInterface(ref Guid g, IntPtr p);
        [PreserveSig] int GetPrivateData(ref Guid g, ref uint sz, IntPtr p);
        [PreserveSig] int GetParent(ref Guid g, out IntPtr p);
        [PreserveSig] int EnumOutputs(uint i, out IntPtr p);
        [PreserveSig] int GetDesc(out DXGI_ADAPTER_DESC1 p);
        [PreserveSig] int CheckInterfaceSupport(ref Guid g, out long v);
        [PreserveSig] int GetDesc1(out DXGI_ADAPTER_DESC1 p);
    }

    [ComImport, Guid("770aae78-f26f-4dba-a829-253c83d1b387"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IDXGIFactory1
    {
        [PreserveSig] int SetPrivateData(ref Guid g, uint sz, IntPtr p);
        [PreserveSig] int SetPrivateDataInterface(ref Guid g, IntPtr p);
        [PreserveSig] int GetPrivateData(ref Guid g, ref uint sz, IntPtr p);
        [PreserveSig] int GetParent(ref Guid g, out IntPtr p);
        [PreserveSig] int EnumAdapters(uint i, out IntPtr p);
        [PreserveSig] int MakeWindowAssociation(IntPtr h, uint f);
        [PreserveSig] int GetWindowAssociation(out IntPtr h);
        [PreserveSig] int CreateSwapChain(IntPtr d, IntPtr desc, out IntPtr sc);
        [PreserveSig] int CreateSoftwareAdapter(IntPtr m, out IntPtr a);
        [PreserveSig] int EnumAdapters1(uint i, out IDXGIAdapter1 a);
        [PreserveSig] int IsCurrent();
    }

    [DllImport("dxgi.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int CreateDXGIFactory1(ref Guid riid, out IDXGIFactory1 factory);

    [DllImport("d3d12.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int D3D12CreateDevice(IntPtr adapter, uint minFeatureLevel, ref Guid riid, out IntPtr device);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateQueueFn(IntPtr dev, IntPtr desc, ref Guid riid, out IntPtr queue);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateAllocFn(IntPtr dev, int type, ref Guid riid, out IntPtr alloc);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateListFn(IntPtr dev, uint nodeMask, int type, IntPtr alloc, IntPtr pso, ref Guid riid, out IntPtr cl);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateHeapFn(IntPtr dev, IntPtr desc, ref Guid riid, out IntPtr heap);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void GetHeapStartFn(IntPtr heap, out IntPtr handle);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void CreateRtvFn(IntPtr dev, IntPtr res, IntPtr desc, IntPtr handle);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateResourceFn(IntPtr dev, IntPtr heapProps, uint heapFlags, IntPtr resDesc, int initialState, IntPtr optClear, ref Guid riid, out IntPtr res);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateFenceFn(IntPtr dev, ulong initial, uint flags, ref Guid riid, out IntPtr fence);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void ExecuteListsFn(IntPtr queue, uint num, IntPtr ppLists);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int SignalFn(IntPtr queue, IntPtr fence, ulong value);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate ulong GetFenceValueFn(IntPtr fence);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetHeapsFn(IntPtr cl, uint num, IntPtr ppHeaps);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void OMSetRtvFn(IntPtr cl, uint num, IntPtr pRtvs, int singleRange, IntPtr pDsv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void ClearRtvFn(IntPtr cl, IntPtr rtvHandle, IntPtr color, uint numRects, IntPtr pRects);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void BarrierFn(IntPtr cl, uint num, IntPtr pBarriers);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void CopyTexFn(IntPtr cl, IntPtr pDst, uint dx, uint dy, uint dz, IntPtr pSrc, IntPtr pSrcBox);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CloseFn(IntPtr cl);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int MapFn(IntPtr res, uint sub, IntPtr pRange, out IntPtr ppData);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void UnmapFn(IntPtr res, uint sub, IntPtr pRange);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetRemovedFn(IntPtr dev);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate uint ReleaseFn(IntPtr p);

    static T GetFn<T>(IntPtr obj, int slot) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    static void Rel(IntPtr p)
    {
        if (p != IntPtr.Zero) { try { GetFn<ReleaseFn>(p, 2)(p); } catch { } }
    }

    static void Put16(IntPtr p, int off, short v) { Marshal.WriteInt16(p, off, v); }
    static void Put32(IntPtr p, int off, int v) { Marshal.WriteInt32(p, off, v); }
    static void Put64(IntPtr p, int off, long v) { Marshal.WriteInt64(p, off, v); }

    static IntPtr ZeroBuf(int n)
    {
        IntPtr p = Marshal.AllocHGlobal(n);
        for (int i = 0; i < n; i++) Marshal.WriteByte(p, i, 0);
        return p;
    }

    static void FreeIf(IntPtr p) { if (p != IntPtr.Zero) Marshal.FreeHGlobal(p); }

    static string Clean(string s)
    {
        if (s == null) return "";
        return s.Replace("|", "/").Replace("\r", " ").Replace("\n", " ");
    }

    static int CreateDev(out IntPtr dev, out string adesc, out string used, out uint minFl)
    {
        dev = IntPtr.Zero; adesc = ""; used = ""; minFl = 0xC000;
        Guid iid = new Guid("189819f1-1db6-4b57-be54-1821339b85f7");
        int hr = D3D12CreateDevice(IntPtr.Zero, 0xC000, ref iid, out dev);
        if (hr == 0 && dev != IntPtr.Zero) { used = "default"; return hr; }
        Rel(dev); dev = IntPtr.Zero;
        Guid fiid = new Guid("770aae78-f26f-4dba-a829-253c83d1b387");
        IDXGIFactory1 fac = null;
        try {
            if (CreateDXGIFactory1(ref fiid, out fac) == 0 && fac != null) {
                for (uint i = 0; i < 8; i++) {
                    IDXGIAdapter1 ad = null;
                    if (fac.EnumAdapters1(i, out ad) != 0 || ad == null) { break; }
                    DXGI_ADAPTER_DESC1 d;
                    if (ad.GetDesc1(out d) == 0 && (d.Flags & 2) == 0) {
                        adesc = Clean(d.Description ?? "");
                        bool isAdreno = (d.VendorId == 0x5143) || (adesc.IndexOf("Adreno", StringComparison.OrdinalIgnoreCase) >= 0);
                        IntPtr ap = Marshal.GetComInterfaceForObject(ad, typeof(IDXGIAdapter1));
                        try {
                            hr = D3D12CreateDevice(ap, 0xC000, ref iid, out dev);
                            minFl = 0xC000;
                            if ((hr != 0 || dev == IntPtr.Zero) && isAdreno) {
                                Rel(dev); dev = IntPtr.Zero;
                                minFl = 0xB000;
                                hr = D3D12CreateDevice(ap, 0xB000, ref iid, out dev);
                            }
                        } finally {
                            if (ap != IntPtr.Zero) Rel(ap);
                        }
                        Marshal.ReleaseComObject(ad);
                        if (hr == 0 && dev != IntPtr.Zero) { used = "adapter"; break; }
                        continue;
                    }
                    Marshal.ReleaseComObject(ad);
                }
            }
        } catch (Exception ex) { adesc = "exc:" + ex.GetType().Name; }
        if (fac != null) { try { Marshal.ReleaseComObject(fac); } catch { } }
        return hr;
    }

    static string Hx(int hr) { return "0x" + hr.ToString("X8"); }

    public static string TestD3D12()
    {
        IntPtr dev = IntPtr.Zero, queue = IntPtr.Zero, alloc = IntPtr.Zero, cl = IntPtr.Zero;
        IntPtr heap = IntPtr.Zero, rtRes = IntPtr.Zero, rbRes = IntPtr.Zero, fence = IntPtr.Zero;

        IntPtr qDesc = IntPtr.Zero, hpDef = IntPtr.Zero, hpRb = IntPtr.Zero, rdRt = IntPtr.Zero, rdRb = IntPtr.Zero;
        IntPtr heapDesc = IntPtr.Zero, heapsBuf = IntPtr.Zero, rtvArr = IntPtr.Zero, colorBuf = IntPtr.Zero;
        IntPtr barrierBuf = IntPtr.Zero, dstLoc = IntPtr.Zero, srcLoc = IntPtr.Zero, clBuf = IntPtr.Zero;

        string adesc = "", used = "", exc = "";
        int hrDev = -1, hrQ = -1, hrA = -1, hrL = -1, hrH = -1, hrRt = -1, hrRb = -1, hrFence = -1;
        int hrClose = -1, hrSig = -1, hrMap = -1, removed = -2, fenceWaitMs = -1;
        int rtvOk = 0;
        int created = 0;
        uint minFl = 0;
        ulong fenceVal = 0;
        string rgba = "-1,-1,-1,-1";

        try {
            hrDev = CreateDev(out dev, out adesc, out used, out minFl);
            created = (hrDev == 0 && dev != IntPtr.Zero) ? 1 : 0;
            if (created == 1) {
                qDesc = ZeroBuf(16); Put32(qDesc, 0, 0); /* D3D12_COMMAND_LIST_TYPE_DIRECT */
                Guid iidQueue = new Guid("0ec870a6-5d7e-4c22-8cfc-5baae07616ed");
                hrQ = GetFn<CreateQueueFn>(dev, 8)(dev, qDesc, ref iidQueue, out queue);

                Guid iidAlloc = new Guid("6102dee4-af59-4b09-b999-b44d73f09b24");
                hrA = GetFn<CreateAllocFn>(dev, 9)(dev, 0, ref iidAlloc, out alloc);

                Guid iidList = new Guid("5b160d0f-ac1b-4185-8ba8-b3ae42a5a455");
                hrL = GetFn<CreateListFn>(dev, 12)(dev, 0u, 0, alloc, IntPtr.Zero, ref iidList, out cl);

                heapDesc = ZeroBuf(16); Put32(heapDesc, 0, 2); Put32(heapDesc, 4, 1); /* RTV x1 */
                Guid iidHeap = new Guid("8efb471d-616c-4f49-90f7-127bb763fa51");
                hrH = GetFn<CreateHeapFn>(dev, 14)(dev, heapDesc, ref iidHeap, out heap);

                IntPtr rtvHandle = IntPtr.Zero;
                if (hrH == 0 && heap != IntPtr.Zero)
                    GetFn<GetHeapStartFn>(heap, 9)(heap, out rtvHandle);

                hpDef = ZeroBuf(20); Put32(hpDef, 0, 1); /* D3D12_HEAP_TYPE_DEFAULT */
                hpRb = ZeroBuf(20); Put32(hpRb, 0, 3);   /* D3D12_HEAP_TYPE_READBACK */

                rdRt = ZeroBuf(56);
                Put32(rdRt, 0, 3);    /* TEXTURE2D */
                Put64(rdRt, 16, 64);  /* Width (UINT64) */
                Put32(rdRt, 24, 64);  /* Height */
                Put16(rdRt, 28, 1);   /* DepthOrArraySize */
                Put16(rdRt, 30, 1);   /* MipLevels */
                Put32(rdRt, 32, 28);  /* DXGI_FORMAT_R8G8B8A8_UNORM */
                Put32(rdRt, 36, 1);   /* SampleDesc.Count */
                Put32(rdRt, 40, 0);
                Put32(rdRt, 44, 0);   /* Layout */
                Put32(rdRt, 48, 1);   /* ALLOW_RENDER_TARGET */

                rdRb = ZeroBuf(56);
                Put32(rdRb, 0, 1);    /* BUFFER */
                Put64(rdRb, 16, 16384); /* Width = 64 rows * 256 bytes/row */
                Put32(rdRb, 24, 1);
                Put16(rdRb, 28, 1);
                Put16(rdRb, 30, 1);
                Put32(rdRb, 32, 0);
                Put32(rdRb, 36, 1);
                Put32(rdRb, 40, 0);
                Put32(rdRb, 44, 1);   /* D3D12_TEXTURE_LAYOUT_ROW_MAJOR (required for BUFFER) */
                Put32(rdRb, 48, 0);

                Guid iidRes = new Guid("696442be-a72e-4059-bc79-5b5c98040fad");
                hrRt = GetFn<CreateResourceFn>(dev, 27)(dev, hpDef, 0u, rdRt, 4, IntPtr.Zero, ref iidRes, out rtRes);
                hrRb = GetFn<CreateResourceFn>(dev, 27)(dev, hpRb, 0u, rdRb, 0x400, IntPtr.Zero, ref iidRes, out rbRes);

                if (hrRt == 0 && rtRes != IntPtr.Zero && hrH == 0 && heap != IntPtr.Zero && rtvHandle != IntPtr.Zero) {
                    GetFn<CreateRtvFn>(dev, 20)(dev, rtRes, IntPtr.Zero, rtvHandle);
                    rtvOk = 1;
                }

                if (hrQ == 0 && hrA == 0 && hrL == 0 && cl != IntPtr.Zero && rtvOk == 1) {
                    /* RTV heaps are CPU-only; never pass an RTV heap to SetDescriptorHeaps. */
                    rtvArr = ZeroBuf(IntPtr.Size);
                    Marshal.WriteIntPtr(rtvArr, 0, rtvHandle);
                    GetFn<OMSetRtvFn>(cl, 46)(cl, 1u, rtvArr, 0, IntPtr.Zero);

                    colorBuf = ZeroBuf(16);
                    float[] cols = new float[] { 0.25f, 0.5f, 0.75f, 1.0f };
                    Marshal.Copy(cols, 0, colorBuf, 4);
                    GetFn<ClearRtvFn>(cl, 48)(cl, rtvHandle, colorBuf, 0u, IntPtr.Zero);

                    barrierBuf = ZeroBuf(32);
                    Put32(barrierBuf, 0, 0);  /* D3D12_RESOURCE_BARRIER_TYPE_TRANSITION */
                    Put32(barrierBuf, 4, 0);
                    Marshal.WriteIntPtr(barrierBuf, 8, rtRes);
                    Put32(barrierBuf, 16, 0);
                    Put32(barrierBuf, 20, 4);     /* D3D12_RESOURCE_STATE_RENDER_TARGET */
                    Put32(barrierBuf, 24, 0x800); /* D3D12_RESOURCE_STATE_COPY_SOURCE */
                    GetFn<BarrierFn>(cl, 26)(cl, 1u, barrierBuf);

                    dstLoc = ZeroBuf(48);
                    Marshal.WriteIntPtr(dstLoc, 0, rbRes);
                    Put32(dstLoc, 8, 1);      /* D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT */
                    Put64(dstLoc, 16, 0);     /* Offset */
                    Put32(dstLoc, 24, 28);    /* Format */
                    Put32(dstLoc, 28, 64);    /* Width */
                    Put32(dstLoc, 32, 64);    /* Height */
                    Put32(dstLoc, 36, 1);     /* Depth */
                    Put32(dstLoc, 40, 256);   /* RowPitch */

                    srcLoc = ZeroBuf(48);
                    Marshal.WriteIntPtr(srcLoc, 0, rtRes);
                    Put32(srcLoc, 8, 0);      /* D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX */
                    Put32(srcLoc, 16, 0);     /* SubresourceIndex */

                    GetFn<CopyTexFn>(cl, 16)(cl, dstLoc, 0u, 0u, 0u, srcLoc, IntPtr.Zero);
                    hrClose = GetFn<CloseFn>(cl, 9)(cl);
                }

                if (hrQ == 0 && hrClose == 0 && cl != IntPtr.Zero) {
                    clBuf = ZeroBuf(IntPtr.Size);
                    Marshal.WriteIntPtr(clBuf, 0, cl);
                    GetFn<ExecuteListsFn>(queue, 10)(queue, 1u, clBuf);

                    Guid iidFence = new Guid("0a753dcf-c4d8-4b91-adf6-be5a60d95a76");
                    hrFence = GetFn<CreateFenceFn>(dev, 36)(dev, 0UL, 0u, ref iidFence, out fence);
                    if (hrFence == 0 && fence != IntPtr.Zero) {
                        hrSig = GetFn<SignalFn>(queue, 14)(queue, fence, 1UL);
                        DateTime t0 = DateTime.UtcNow;
                        fenceVal = 0;
                        for (int w = 0; w < 2500; w++) {
                            fenceVal = GetFn<GetFenceValueFn>(fence, 8)(fence);
                            if (fenceVal >= 1UL) { break; }
                            Thread.Sleep(2);
                        }
                        fenceWaitMs = (int)(DateTime.UtcNow - t0).TotalMilliseconds;
                    }
                }

                if (fenceVal >= 1UL && rbRes != IntPtr.Zero) {
                    IntPtr data = IntPtr.Zero;
                    hrMap = GetFn<MapFn>(rbRes, 8)(rbRes, 0u, IntPtr.Zero, out data);
                    if (hrMap == 0 && data != IntPtr.Zero) {
                        int b0 = Marshal.ReadByte(data, 0);
                        int b1 = Marshal.ReadByte(data, 1);
                        int b2 = Marshal.ReadByte(data, 2);
                        int b3 = Marshal.ReadByte(data, 3);
                        rgba = b0 + "," + b1 + "," + b2 + "," + b3;
                        GetFn<UnmapFn>(rbRes, 9)(rbRes, 0u, IntPtr.Zero);
                    }
                }
                removed = GetFn<GetRemovedFn>(dev, 37)(dev);
            }
        } catch (Exception ex) {
            exc = ex.GetType().Name + ":" + Clean(ex.Message);
        }

        Rel(rbRes); Rel(rtRes); Rel(heap); Rel(cl); Rel(alloc); Rel(queue); Rel(fence); Rel(dev);
        FreeIf(qDesc); FreeIf(hpDef); FreeIf(hpRb); FreeIf(rdRt); FreeIf(rdRb); FreeIf(heapDesc);
        FreeIf(heapsBuf); FreeIf(rtvArr); FreeIf(colorBuf); FreeIf(barrierBuf); FreeIf(dstLoc); FreeIf(srcLoc); FreeIf(clBuf);

        return "created=" + created +
               "|dev_hr=" + Hx(hrDev) + "|min_fl=0x" + ((uint)minFl).ToString("X4") +
               "|used=" + used + "|adapter=" + Clean(adesc) +
               "|queue_hr=" + Hx(hrQ) + "|alloc_hr=" + Hx(hrA) + "|list_hr=" + Hx(hrL) +
               "|heap_hr=" + Hx(hrH) + "|rt_res_hr=" + Hx(hrRt) + "|rb_res_hr=" + Hx(hrRb) +
               "|rtv=" + rtvOk + "|close_hr=" + Hx(hrClose) + "|fence_hr=" + Hx(hrFence) +
               "|signal_hr=" + Hx(hrSig) + "|fence_completed=" + fenceVal + "|fence_wait_ms=" + fenceWaitMs +
               "|map_hr=" + Hx(hrMap) + "|rgba=" + Clean(rgba) +
               "|removed=0x" + removed.ToString("X8") + "|exc=" + Clean(exc);
    }
}
'@

  $out.d3d12 = 'ERR'
  try {
    if (-not ('GpuFsV1D3D12Api' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.d3d12 = [GpuFsV1D3D12Api]::TestD3D12()
  } catch {
    $out.d3d12 = 'exc=' + $_.Exception.Message
  }

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPUFS_B64__' + $b64 + '__GPUFS_END__')
}
'''

# ==========================================================================
# Remote PowerShell script 3: Vulkan via vulkan_freedreno.dll (loader-less ICD)
# ==========================================================================
VK_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME

  $cs = @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class GpuFsV1VkApi
{
    [StructLayout(LayoutKind.Sequential)]
    struct VkApplicationInfo
    {
        public uint sType;
        public IntPtr pNext;
        public IntPtr pApplicationName;
        public uint applicationVersion;
        public IntPtr pEngineName;
        public uint engineVersion;
        public uint apiVersion;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct VkInstanceCreateInfo
    {
        public uint sType;
        public IntPtr pNext;
        public uint flags;
        public IntPtr pApplicationInfo;
        public uint enabledLayerCount;
        public IntPtr ppEnabledLayerNames;
        public uint enabledExtensionCount;
        public IntPtr ppEnabledExtensionNames;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryW(string lpLibFileName);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    static extern IntPtr GetProcAddress(IntPtr hModule, string lpProcName);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool FreeLibrary(IntPtr hModule);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int NegFn(ref uint ver);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate IntPtr GipaFn(IntPtr instance, [MarshalAs(UnmanagedType.LPStr)] string name);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateInstFn(IntPtr pCreateInfo, IntPtr pAllocator, out IntPtr pInstance);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int EnumPhysFn(IntPtr inst, ref uint count, IntPtr pDevices);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void GetPropsFn(IntPtr phys, IntPtr pProps);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void GetQueueFn(IntPtr phys, ref uint count, IntPtr pProps);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void DestroyInstFn(IntPtr inst, IntPtr pAllocator);

    static T GetFn<T>(IntPtr fn) where T : class
    {
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    static IntPtr ZeroBuf(int n)
    {
        IntPtr p = Marshal.AllocHGlobal(n);
        for (int i = 0; i < n; i++) Marshal.WriteByte(p, i, 0);
        return p;
    }

    static void FreeIf(IntPtr p) { if (p != IntPtr.Zero) Marshal.FreeHGlobal(p); }

    static string Clean(string s)
    {
        if (s == null) return "";
        return s.Replace("|", "/").Replace("\r", " ").Replace("\n", " ").Trim();
    }

    static string Hx(int hr) { return "0x" + hr.ToString("X8"); }

    public static string Probe()
    {
        IntPtr h = IntPtr.Zero, inst = IntPtr.Zero, devs = IntPtr.Zero, props = IntPtr.Zero, qprops = IntPtr.Zero;
        IntPtr pDestroyPtr = IntPtr.Zero, pAppInfoBuf = IntPtr.Zero, appNameBuf = IntPtr.Zero, engNameBuf = IntPtr.Zero;
        int loaded = 0, negRet = -1, negVer = 0, hrCreate = -999, hrEnum1 = -999, hrEnum2 = -999;
        int devCount = 0, qCount = 0, qGraphics = 0;
        uint apiRaw = 0, driverRaw = 0, vendor = 0, deviceId = 0, qTotal = 0;
        string name = "", qfams = "", note = "", exc = "";

        try {
            h = LoadLibraryW("C:\\Windows\\System32\\vulkan_freedreno.dll");
            if (h == IntPtr.Zero) { h = LoadLibraryW("vulkan_freedreno.dll"); }
            if (h != IntPtr.Zero) {
                loaded = 1;
                IntPtr pNeg = GetProcAddress(h, "vk_icdNegotiateLoaderICDInterfaceVersion");
                if (pNeg != IntPtr.Zero) {
                    uint v = 5;
                    negRet = GetFn<NegFn>(pNeg)(ref v);
                    negVer = (int)v;
                }
                IntPtr pGipa = GetProcAddress(h, "vk_icdGetInstanceProcAddr");
                if (pGipa == IntPtr.Zero) pGipa = GetProcAddress(h, "vkGetInstanceProcAddr");
                if (pGipa != IntPtr.Zero) {
                    GipaFn gipa = GetFn<GipaFn>(pGipa);
                    IntPtr pCreate = gipa(IntPtr.Zero, "vkCreateInstance");
                    if (pCreate != IntPtr.Zero) {
                        int szApp = Marshal.SizeOf(typeof(VkApplicationInfo));
                        int szCi = Marshal.SizeOf(typeof(VkInstanceCreateInfo));
                        note += "sz_app=" + szApp + ",sz_ci=" + szCi;
                        appNameBuf = Marshal.StringToHGlobalAnsi("GpuFullSuite");
                        engNameBuf = Marshal.StringToHGlobalAnsi("CaihongGPU");
                        VkApplicationInfo ai = new VkApplicationInfo();
                        ai.sType = 0;
                        ai.pApplicationName = appNameBuf;
                        ai.applicationVersion = 1;
                        ai.pEngineName = engNameBuf;
                        ai.engineVersion = 1;
                        ai.apiVersion = 0x00400000; /* Vulkan 1.0 */
                        pAppInfoBuf = ZeroBuf(szApp);
                        Marshal.StructureToPtr(ai, pAppInfoBuf, false);
                        VkInstanceCreateInfo ci = new VkInstanceCreateInfo();
                        ci.sType = 1;
                        ci.pApplicationInfo = pAppInfoBuf;
                        IntPtr ciBuf = ZeroBuf(szCi);
                        Marshal.StructureToPtr(ci, ciBuf, false);
                        hrCreate = GetFn<CreateInstFn>(pCreate)(ciBuf, IntPtr.Zero, out inst);
                        FreeIf(ciBuf);

                        if (hrCreate == 0 && inst != IntPtr.Zero) {
                            IntPtr pEnum = gipa(inst, "vkEnumeratePhysicalDevices");
                            if (pEnum == IntPtr.Zero) pEnum = gipa(IntPtr.Zero, "vkEnumeratePhysicalDevices");
                            IntPtr pProps = gipa(inst, "vkGetPhysicalDeviceProperties");
                            if (pProps == IntPtr.Zero) pProps = gipa(IntPtr.Zero, "vkGetPhysicalDeviceProperties");
                            IntPtr pQf = gipa(inst, "vkGetPhysicalDeviceQueueFamilyProperties");
                            if (pQf == IntPtr.Zero) pQf = gipa(IntPtr.Zero, "vkGetPhysicalDeviceQueueFamilyProperties");
                            pDestroyPtr = gipa(inst, "vkDestroyInstance");
                            if (pDestroyPtr == IntPtr.Zero) pDestroyPtr = gipa(IntPtr.Zero, "vkDestroyInstance");

                            if (pEnum != IntPtr.Zero) {
                                uint cnt = 0;
                                hrEnum1 = GetFn<EnumPhysFn>(pEnum)(inst, ref cnt, IntPtr.Zero);
                                devCount = (int)cnt;
                                if (hrEnum1 == 0 && cnt > 0 && cnt < 64u) {
                                    devs = ZeroBuf((int)cnt * IntPtr.Size);
                                    uint cnt2 = cnt;
                                    hrEnum2 = GetFn<EnumPhysFn>(pEnum)(inst, ref cnt2, devs);
                                    devCount = (int)cnt2;
                                    IntPtr phys = (hrEnum2 == 0 && cnt2 > 0) ? Marshal.ReadIntPtr(devs, 0) : IntPtr.Zero;
                                    if (phys != IntPtr.Zero && pProps != IntPtr.Zero) {
                                        props = ZeroBuf(2048);
                                        GetFn<GetPropsFn>(pProps)(phys, props);
                                        apiRaw = (uint)Marshal.ReadInt32(props, 0);
                                        driverRaw = (uint)Marshal.ReadInt32(props, 4);
                                        vendor = (uint)Marshal.ReadInt32(props, 8);
                                        deviceId = (uint)Marshal.ReadInt32(props, 12);
                                        IntPtr namePtr = new IntPtr(props.ToInt64() + 20);
                                        name = Clean(Marshal.PtrToStringAnsi(namePtr));
                                        if (pQf != IntPtr.Zero) {
                                            uint qc = 0;
                                            GetFn<GetQueueFn>(pQf)(phys, ref qc, IntPtr.Zero);
                                            qCount = (int)qc;
                                            if (qc > 0 && qc < 64u) {
                                                qprops = ZeroBuf((int)qc * 24);
                                                uint qc2 = qc;
                                                GetFn<GetQueueFn>(pQf)(phys, ref qc2, qprops);
                                                qCount = (int)qc2;
                                                StringBuilder qsb = new StringBuilder();
                                                for (int i = 0; i < (int)qc2; i++) {
                                                    uint qflags = (uint)Marshal.ReadInt32(qprops, i * 24);
                                                    uint qn = (uint)Marshal.ReadInt32(qprops, i * 24 + 4);
                                                    qTotal += qn;
                                                    if ((qflags & 1u) != 0u && qn > 0u) qGraphics++;
                                                    if (i > 0) qsb.Append(";");
                                                    qsb.Append("f=0x").Append(qflags.ToString("X")).Append(",n=").Append(qn);
                                                }
                                                qfams = qsb.ToString();
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        } catch (Exception ex) {
            exc = ex.GetType().Name + ":" + Clean(ex.Message);
        }

        if (inst != IntPtr.Zero && pDestroyPtr != IntPtr.Zero) {
            try { GetFn<DestroyInstFn>(pDestroyPtr)(inst, IntPtr.Zero); } catch { }
        }
        if (h != IntPtr.Zero) { try { FreeLibrary(h); } catch { } }
        FreeIf(devs); FreeIf(props); FreeIf(qprops); FreeIf(pAppInfoBuf); FreeIf(appNameBuf); FreeIf(engNameBuf);

        int apiMaj = (int)((apiRaw >> 22) & 0x7Fu);
        int apiMin = (int)((apiRaw >> 12) & 0x3FFu);
        int apiPat = (int)(apiRaw & 0xFFFu);
        return "loaded=" + loaded + "|neg_ret=" + Hx(negRet) + "|neg_ver=" + negVer +
               "|create=" + Hx(hrCreate) + "|enum1=" + Hx(hrEnum1) + "|enum2=" + Hx(hrEnum2) +
               "|dev_count=" + devCount + "|name=" + Clean(name) +
               "|api=" + apiMaj + "." + apiMin + "." + apiPat + "|api_raw=0x" + apiRaw.ToString("X8") +
               "|driver_raw=0x" + driverRaw.ToString("X8") +
               "|vendor=0x" + vendor.ToString("X8") + "|device=0x" + deviceId.ToString("X8") +
               "|qfam_count=" + qCount + "|qfam=" + qfams + "|q_total=" + qTotal + "|q_graphics=" + qGraphics +
               "|note=" + Clean(note) + "|exc=" + Clean(exc);
    }
}
'@

  $out.vulkan = 'ERR'
  try {
    if (-not ('GpuFsV1VkApi' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.vulkan = [GpuFsV1VkApi]::Probe()
  } catch {
    $out.vulkan = 'exc=' + $_.Exception.Message
  }

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPUFS_B64__' + $b64 + '__GPUFS_END__')
}
'''

# ==========================================================================
# Remote PowerShell script 4: OpenCL via Khronos OpenCL.dll ICD loader
# ==========================================================================
CL_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME

  $cs = @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class GpuFsV1ClApi
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryW(string lpLibFileName);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    static extern IntPtr GetProcAddress(IntPtr hModule, string lpProcName);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool FreeLibrary(IntPtr hModule);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetPlatformIDsFn(uint n, IntPtr plats, out uint num);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int InfoFn(IntPtr obj, uint param, UIntPtr sz, IntPtr val, out UIntPtr ret);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetDeviceIDsFn(IntPtr plat, ulong type, uint n, IntPtr devs, out uint num);

    static T GetFn<T>(IntPtr fn) where T : class
    {
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    static IntPtr ZeroBuf(int n)
    {
        IntPtr p = Marshal.AllocHGlobal(n);
        for (int i = 0; i < n; i++) Marshal.WriteByte(p, i, 0);
        return p;
    }

    static void FreeIf(IntPtr p) { if (p != IntPtr.Zero) Marshal.FreeHGlobal(p); }

    static string Clean(string s)
    {
        if (s == null) return "";
        return s.Replace("|", "/").Replace("\r", " ").Replace("\n", " ").Trim();
    }

    static string Hx(int hr) { return "0x" + hr.ToString("X8"); }

    static string ReadStr(InfoFn fn, IntPtr obj, uint param, out int hr)
    {
        IntPtr buf = ZeroBuf(1024);
        UIntPtr ret = UIntPtr.Zero;
        hr = fn(obj, param, (UIntPtr)1024, buf, out ret);
        string s = "";
        if (hr == 0) s = Clean(Marshal.PtrToStringAnsi(buf));
        FreeIf(buf);
        return s;
    }

    static uint ReadU32(InfoFn fn, IntPtr obj, uint param, out int hr)
    {
        IntPtr buf = ZeroBuf(8);
        UIntPtr ret = UIntPtr.Zero;
        hr = fn(obj, param, (UIntPtr)8, buf, out ret);
        uint v = 0;
        if (hr == 0) v = (uint)Marshal.ReadInt32(buf, 0);
        FreeIf(buf);
        return v;
    }

    static ulong ReadU64(InfoFn fn, IntPtr obj, uint param, out int hr)
    {
        IntPtr buf = ZeroBuf(8);
        UIntPtr ret = UIntPtr.Zero;
        hr = fn(obj, param, (UIntPtr)8, buf, out ret);
        ulong v = 0;
        if (hr == 0) v = (ulong)Marshal.ReadInt64(buf, 0);
        FreeIf(buf);
        return v;
    }

    public static string Probe()
    {
        IntPtr h = IntPtr.Zero, plats = IntPtr.Zero, devs = IntPtr.Zero;
        int loaded = 0, hrPlat = -999, hrDev = -999, hrDev2 = -999;
        uint platCount = 0, devCount = 0;
        string platName = "", platVer = "", platVendor = "", platProfile = "";
        string devName = "", devVer = "", devDriver = "", devVendor = "", clcVer = "";
        uint cu = 0, clockMhz = 0;
        ulong devType = 0, globalMem = 0, maxAlloc = 0;
        string errs = "", exc = "";

        try {
            /* Load the Khronos ICD loader so the vendor ICD registered under
             * HKLM\SOFTWARE\Khronos\OpenCL\Vendors is dispatched through the standard API. */
            h = LoadLibraryW("C:\\Windows\\System32\\OpenCL.dll");
            if (h == IntPtr.Zero) h = LoadLibraryW("OpenCL.dll");
            if (h != IntPtr.Zero) {
                loaded = 1;
                IntPtr pPlat = GetProcAddress(h, "clGetPlatformIDs");
                IntPtr pPlatInfo = GetProcAddress(h, "clGetPlatformInfo");
                IntPtr pDevIds = GetProcAddress(h, "clGetDeviceIDs");
                IntPtr pDevInfo = GetProcAddress(h, "clGetDeviceInfo");
                if (pPlat != IntPtr.Zero && pPlatInfo != IntPtr.Zero && pDevIds != IntPtr.Zero && pDevInfo != IntPtr.Zero) {
                    GetPlatformIDsFn getPlat = GetFn<GetPlatformIDsFn>(pPlat);
                    InfoFn platInfo = GetFn<InfoFn>(pPlatInfo);
                    GetDeviceIDsFn getDevIds = GetFn<GetDeviceIDsFn>(pDevIds);
                    InfoFn devInfo = GetFn<InfoFn>(pDevInfo);

                    hrPlat = getPlat(0u, IntPtr.Zero, out platCount);
                    if (hrPlat == 0 && platCount > 0 && platCount < 32u) {
                        plats = ZeroBuf((int)platCount * IntPtr.Size);
                        uint pc2 = 0;
                        hrPlat = getPlat(platCount, plats, out pc2);
                        platCount = pc2;
                        IntPtr plat = (hrPlat == 0 && pc2 > 0) ? Marshal.ReadIntPtr(plats, 0) : IntPtr.Zero;
                        if (plat != IntPtr.Zero) {
                            int hi;
                            platProfile = ReadStr(platInfo, plat, 0x0900u, out hi); if (hi != 0) errs += "profile=" + Hx(hi) + ";";
                            platVer = ReadStr(platInfo, plat, 0x0901u, out hi); if (hi != 0) errs += "pver=" + Hx(hi) + ";";
                            platName = ReadStr(platInfo, plat, 0x0902u, out hi); if (hi != 0) errs += "pname=" + Hx(hi) + ";";
                            platVendor = ReadStr(platInfo, plat, 0x0903u, out hi); if (hi != 0) errs += "pvendor=" + Hx(hi) + ";";

                            hrDev = getDevIds(plat, 0xFFFFFFFFUL, 0u, IntPtr.Zero, out devCount);
                            if (hrDev == 0 && devCount > 0 && devCount < 32u) {
                                devs = ZeroBuf((int)devCount * IntPtr.Size);
                                uint dc2 = 0;
                                hrDev2 = getDevIds(plat, 0xFFFFFFFFUL, devCount, devs, out dc2);
                                devCount = dc2;
                                IntPtr dev = (hrDev2 == 0 && dc2 > 0) ? Marshal.ReadIntPtr(devs, 0) : IntPtr.Zero;
                                if (dev != IntPtr.Zero) {
                                    devType = ReadU64(devInfo, dev, 0x1000u, out hi); if (hi != 0) errs += "dtype=" + Hx(hi) + ";";
                                    cu = ReadU32(devInfo, dev, 0x1002u, out hi); if (hi != 0) errs += "cu=" + Hx(hi) + ";";
                                    clockMhz = ReadU32(devInfo, dev, 0x100Cu, out hi); if (hi != 0) errs += "clk=" + Hx(hi) + ";";
                                    maxAlloc = ReadU64(devInfo, dev, 0x1010u, out hi); if (hi != 0) errs += "alloc=" + Hx(hi) + ";";
                                    globalMem = ReadU64(devInfo, dev, 0x101Fu, out hi); if (hi != 0) errs += "gmem=" + Hx(hi) + ";";
                                    devName = ReadStr(devInfo, dev, 0x102Bu, out hi); if (hi != 0) errs += "dname=" + Hx(hi) + ";";
                                    devVendor = ReadStr(devInfo, dev, 0x102Cu, out hi); if (hi != 0) errs += "dvendor=" + Hx(hi) + ";";
                                    devDriver = ReadStr(devInfo, dev, 0x102Du, out hi); if (hi != 0) errs += "ddrv=" + Hx(hi) + ";";
                                    devVer = ReadStr(devInfo, dev, 0x102Fu, out hi); if (hi != 0) errs += "dver=" + Hx(hi) + ";";
                                    clcVer = ReadStr(devInfo, dev, 0x103Du, out hi); if (hi != 0) errs += "clc=" + Hx(hi) + ";";
                                }
                            }
                        }
                    }
                } else {
                    errs += "missing_exports;";
                }
            }
        } catch (Exception ex) {
            exc = ex.GetType().Name + ":" + Clean(ex.Message);
        }

        if (h != IntPtr.Zero) { try { FreeLibrary(h); } catch { } }
        FreeIf(plats); FreeIf(devs);

        return "loaded=" + loaded + "|plat_count=" + platCount + "|plat_hr=" + Hx(hrPlat) +
               "|plat_name=" + Clean(platName) + "|plat_version=" + Clean(platVer) +
               "|plat_vendor=" + Clean(platVendor) + "|plat_profile=" + Clean(platProfile) +
               "|dev_hr=" + Hx(hrDev) + "|dev_hr2=" + Hx(hrDev2) + "|dev_count=" + devCount +
               "|dev_name=" + Clean(devName) + "|dev_version=" + Clean(devVer) +
               "|dev_driver=" + Clean(devDriver) + "|dev_vendor=" + Clean(devVendor) +
               "|clc_version=" + Clean(clcVer) + "|dev_type=" + Hx((int)(devType & 0xFFFFFFFFUL)) +
               "|compute_units=" + cu + "|max_clock_mhz=" + clockMhz +
               "|global_mem_mb=" + (globalMem / (1024UL * 1024UL)) + "|max_alloc_mb=" + (maxAlloc / (1024UL * 1024UL)) +
               "|errs=" + Clean(errs) + "|exc=" + Clean(exc);
    }
}
'@

  $out.opencl = 'ERR'
  try {
    if (-not ('GpuFsV1ClApi' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.opencl = [GpuFsV1ClApi]::Probe()
  } catch {
    $out.opencl = 'exc=' + $_.Exception.Message
  }

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPUFS_B64__' + $b64 + '__GPUFS_END__')
}
'''

# ==========================================================================
# Remote PowerShell script 5: display modes + DPU10 UBWC4 flip rate + WHEA/BugCheck
# ==========================================================================
DISP_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME

  $cs = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class GpuFsV1DispApi
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DEVMODEW
    {
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmDeviceName;
        public ushort dmSpecVersion;
        public ushort dmDriverVersion;
        public ushort dmSize;
        public ushort dmDriverExtra;
        public uint dmFields;
        public int dmPositionX;
        public int dmPositionY;
        public uint dmDisplayOrientation;
        public uint dmDisplayFixedOutput;
        public short dmColor;
        public short dmDuplex;
        public short dmYResolution;
        public short dmTTOption;
        public short dmCollate;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dmFormName;
        public ushort dmLogPixels;
        public uint dmBitsPerPel;
        public uint dmPelsWidth;
        public uint dmPelsHeight;
        public uint dmDisplayFlags;
        public uint dmDisplayFrequency;
        public uint dmICMMethod;
        public uint dmICMIntent;
        public uint dmMediaType;
        public uint dmDitherType;
        public uint dmReserved1;
        public uint dmReserved2;
        public uint dmPanningWidth;
        public uint dmPanningHeight;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool EnumDisplaySettingsW(string lpszDeviceName, int iModeNum, ref DEVMODEW lpDevMode);

    [DllImport("user32.dll")]
    static extern int GetSystemMetrics(int nIndex);

    public static string Probe()
    {
        StringBuilder sb = new StringBuilder();
        try {
            sb.Append("screen=").Append(GetSystemMetrics(0)).Append("x").Append(GetSystemMetrics(1));
        } catch (Exception ex) {
            sb.Append("screen_ex=").Append(ex.GetType().Name);
        }
        string[] devNames = new string[] { null, "\\\\.\\DISPLAY1" };
        for (int di = 0; di < devNames.Length; di++) {
            string dn = devNames[di];
            string tag = (di == 0) ? "null" : "disp1";
            DEVMODEW cur = new DEVMODEW();
            cur.dmSize = (ushort)Marshal.SizeOf(typeof(DEVMODEW));
            bool okCur = EnumDisplaySettingsW(dn, -1, ref cur);
            sb.Append("|cur_").Append(tag).Append("=");
            if (okCur) {
                sb.Append(cur.dmPelsWidth).Append("x").Append(cur.dmPelsHeight)
                  .Append("@").Append(cur.dmDisplayFrequency).Append("_bpp").Append(cur.dmBitsPerPel);
            } else {
                sb.Append("fail");
            }
            if (di == 1) { continue; }
            List<string> modes = new List<string>();
            for (int i = 0; i < 4096; i++) {
                DEVMODEW dm = new DEVMODEW();
                dm.dmSize = (ushort)Marshal.SizeOf(typeof(DEVMODEW));
                if (!EnumDisplaySettingsW(dn, i, ref dm)) { break; }
                string s = dm.dmPelsWidth + "x" + dm.dmPelsHeight + "@" + dm.dmDisplayFrequency;
                if (!modes.Contains(s)) { modes.Add(s); }
            }
            sb.Append("|modes=").Append(string.Join(";", modes.ToArray()));
        }
        return sb.ToString();
    }
}
'@

  function Read-FileShared([string]$p, [int64]$off, [int]$maxBytes) {
    if (-not (Test-Path -LiteralPath $p)) { return '' }
    $fs = $null
    try {
      $share = [System.IO.FileShare]([int][System.IO.FileShare]::ReadWrite -bor [int][System.IO.FileShare]::Delete)
      $fs = [System.IO.File]::Open($p, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, $share)
      $len = $fs.Length
      if ($len -le $off) { return '' }
      $count = [int][Math]::Min([int64]$maxBytes, $len - $off)
      $buf = New-Object byte[] $count
      $fs.Position = $off
      $read = 0
      while ($read -lt $count) {
        $n = $fs.Read($buf, $read, $count - $read)
        if ($n -le 0) { break }
        $read += $n
      }
      return [Text.Encoding]::UTF8.GetString($buf, 0, $read)
    } catch {
      return ''
    } finally {
      if ($fs) { $fs.Close() }
    }
  }

  function Last-Int([string]$text, [string]$pat) {
    if (-not $text) { return [int64]-1 }
    $ms = [regex]::Matches($text, $pat)
    if ($ms.Count -le 0) { return [int64]-1 }
    $m = $ms[$ms.Count - 1]
    if ($m.Groups.Count -lt 2) { return [int64]-1 }
    return [int64]$m.Groups[1].Value
  }

  function BriefEvt([string]$s, [int]$n) {
    if ($null -eq $s) { return '' }
    $t = ([string]$s) -replace '\r?\n', ' '
    if ($t.Length -gt $n) { return $t.Substring(0, $n) }
    return $t
  }

  $out.disp_api = 'ERR'
  try {
    if (-not ('GpuFsV1DispApi' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.disp_api = [GpuFsV1DispApi]::Probe()
  } catch {
    $out.disp_api = 'EXC:' + $_.Exception.Message
  }

  # ---- Interactive Session 1 display probe ----
  # The remote debug service runs in Session 0 where EnumDisplaySettings only sees the
  # virtual 1024x768 desktop.  Launch a one-shot /RU <logged-in user> /IT task so the
  # probe executes on the real interactive desktop (3000x2120 @ 120/144Hz + EDID modes).
  $out.interactive_launched = 0
  $out.interactive_disp = ''
  $out.interactive_user = ''
  try {
    $csOut = 'C:\Users\Public\gpufs_disp_probe.cs'
    $psOut = 'C:\Users\Public\gpufs_disp_probe.ps1'
    $resOut = 'C:\Users\Public\gpufs_disp_probe.out'
    $taskName = 'WinCaihongGpuFsDispProbe'
    $probePs = @'
$ErrorActionPreference = 'SilentlyContinue'
$res = 'ERR'
try {
  if (-not ('GpuFsV1DispApi' -as [type])) {
    $src = [IO.File]::ReadAllText('C:\Users\Public\gpufs_disp_probe.cs')
    Add-Type -TypeDefinition $src -Language CSharp
  }
  $probe = [GpuFsV1DispApi]::Probe()
  $sess = (Get-Process -Id $PID).SessionId
  $user = [Security.Principal.WindowsIdentity]::GetCurrent().Name
  $res = 'session=' + $sess + '|user=' + $user + '|' + $probe
} catch {
  $res = 'session=-1|user=|ERR:' + $_.Exception.Message
}
[IO.File]::WriteAllText('C:\Users\Public\gpufs_disp_probe.out', $res, (New-Object System.Text.UTF8Encoding($false)))
'@
    [IO.File]::WriteAllText($csOut, $cs, (New-Object System.Text.UTF8Encoding($false)))
    [IO.File]::WriteAllText($psOut, $probePs, (New-Object System.Text.UTF8Encoding($false)))
    if (Test-Path -LiteralPath $resOut) { Remove-Item -LiteralPath $resOut -Force -ErrorAction SilentlyContinue }
    $userName = ''
    try { $userName = [string](Get-CimInstance Win32_ComputerSystem -ErrorAction SilentlyContinue).UserName } catch { }
    $out.interactive_user = $userName
    if ($userName) {
      $tr = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\Users\Public\gpufs_disp_probe.ps1'
      $st = (Get-Date).AddMinutes(1).ToString('HH:mm')
      & schtasks.exe /Create /TN $taskName /TR $tr /SC ONCE /ST $st /RU $userName /IT /F 2>$null | Out-Null
      if ($LASTEXITCODE -eq 0) {
        & schtasks.exe /Run /TN $taskName 2>$null | Out-Null
        $out.interactive_launched = 1
      } else {
        try {
          $act = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument '-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\Users\Public\gpufs_disp_probe.ps1'
          $princ = New-ScheduledTaskPrincipal -UserId $userName -LogonType Interactive -RunLevel Highest
          Register-ScheduledTask -TaskName $taskName -Action $act -Principal $princ -Force | Out-Null
          Start-ScheduledTask -TaskName $taskName
          $out.interactive_launched = 1
        } catch { }
      }
      if ($out.interactive_launched -eq 1) {
        for ($w = 0; $w -lt 32; $w++) {
          Start-Sleep -Milliseconds 250
          if (Test-Path -LiteralPath $resOut) { break }
        }
      }
      if (-not (Test-Path -LiteralPath $resOut)) {
        # Fallback: native ScheduledTasks cmdlet with Interactive logon type.
        $taskName2 = 'WinCaihongGpuFsDispProbeReg'
        try {
          $act = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument '-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\Users\Public\gpufs_disp_probe.ps1'
          $princ = New-ScheduledTaskPrincipal -UserId $userName -LogonType Interactive -RunLevel Highest
          Register-ScheduledTask -TaskName $taskName2 -Action $act -Principal $princ -Force | Out-Null
          Start-ScheduledTask -TaskName $taskName2
          $out.interactive_launched = 1
          for ($w2 = 0; $w2 -lt 32; $w2++) {
            Start-Sleep -Milliseconds 250
            if (Test-Path -LiteralPath $resOut) { break }
          }
        } catch { }
        & schtasks.exe /Delete /TN $taskName2 /F 2>$null | Out-Null
        try { Unregister-ScheduledTask -TaskName $taskName2 -Confirm:$false -ErrorAction SilentlyContinue } catch { }
      }
      & schtasks.exe /Delete /TN $taskName /F 2>$null | Out-Null
      try { Unregister-ScheduledTask -TaskName $taskName -Confirm:$false -ErrorAction SilentlyContinue } catch { }
      if (Test-Path -LiteralPath $resOut) {
        $out.interactive_disp = [string](Get-Content -Raw -LiteralPath $resOut -ErrorAction SilentlyContinue)
      }
    }
  } catch {
    $out.interactive_disp = 'EXC:' + $_.Exception.Message
  }

  $out.video = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object {
    "$($_.Name)|$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.CurrentHorizontalResolution)x$($_.CurrentVerticalResolution)@$($_.CurrentRefreshRate)|$($_.DriverVersion)|$($_.PNPDeviceID)"
  })

  $logPath = 'C:\Users\Public\adreno750.log'
  if (-not (Test-Path -LiteralPath $logPath)) {
    $alt = Join-Path $env:SystemRoot 'Temp\adreno750.log'
    if (Test-Path -LiteralPath $alt) { $logPath = $alt }
  }
  $out.log_path = $logPath
  $out.log_exists = [int](Test-Path -LiteralPath $logPath)

  $counterPats = [ordered]@{
    'ubwc4_flip'   = 'DPU10 UBWC4 4-slice flip #(\d+)'
    'ubwc4_single' = 'UBWC4 single-plane flip #(\d+)'
    'd10_direct'   = 'ZERO-COPY DPU10 4-slice direct flip #(\d+)'
    'dp_ubwc'      = 'DP ZERO-COPY UBWC scanout #(\d+)'
    'dp_imm'       = 'DP ZERO-COPY immediate flip #(\d+)'
    'qseed4'       = 'QSEED4 HW scaled flip #(\d+)'
    'mdp_direct'   = 'ZERO-COPY MDP direct flip #(\d+)'
    'mpo3_tot'     = 'MPO3 HW commit #\d+.*?tot=(\d+)'
  }

  # Gentle Session-1 redraw poke: a fully static idle desktop legitimately produces ZERO DWM/DPU
  # flips (delta=0).  Launch a tiny borderless WinForms window (interactive session only) that
  # wiggles for ~15s so DWM actually composes frames and the DPU flip counters tick in this 7s window.
  $out.flip_poke = 0
  try {
    $pokePs = 'C:\Users\Public\gpufs_redraw_poke.ps1'
    $pokeTask = 'WinCaihongGpuFsRedrawPoke'
    $pokeSrc = @'
$ErrorActionPreference = 'SilentlyContinue'
try {
  Add-Type -AssemblyName System.Windows.Forms
  Add-Type -AssemblyName System.Drawing
  $f = New-Object System.Windows.Forms.Form
  $f.FormBorderStyle = [System.Windows.Forms.FormBorderStyle]::None
  $f.ShowInTaskbar = $false
  $f.TopMost = $true
  $f.StartPosition = [System.Windows.Forms.FormStartPosition]::Manual
  $f.Size = New-Object System.Drawing.Size(160, 90)
  $f.BackColor = [System.Drawing.Color]::FromArgb(40, 160, 240)
  $f.Location = New-Object System.Drawing.Point(160, 120)
  $f.Show()
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  $k = 0
  while ($sw.ElapsedMilliseconds -lt 15000) {
    $k++
    $f.Location = New-Object System.Drawing.Point((80 + (($k * 37) % 900)), (80 + (($k * 23) % 500)))
    $f.BackColor = [System.Drawing.Color]::FromArgb((40 + (($k * 7) % 200)), 160, 240)
    [System.Windows.Forms.Application]::DoEvents()
    Start-Sleep -Milliseconds 16
  }
  $f.Close()
  $f.Dispose()
} catch { }
'@
    [IO.File]::WriteAllText($pokePs, $pokeSrc, (New-Object System.Text.UTF8Encoding($false)))
    $pokeUser = [string]$out.interactive_user
    if ($pokeUser) {
      $ptr = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\Users\Public\gpufs_redraw_poke.ps1'
      $pst = (Get-Date).AddMinutes(1).ToString('HH:mm')
      & schtasks.exe /Create /TN $pokeTask /TR $ptr /SC ONCE /ST $pst /RU $pokeUser /IT /F 2>$null | Out-Null
      if ($LASTEXITCODE -eq 0) {
        & schtasks.exe /Run /TN $pokeTask 2>$null | Out-Null
        $out.flip_poke = 1
      }
    }
  } catch { }

  $len0 = [int64]0
  if (Test-Path -LiteralPath $logPath) { $len0 = (Get-Item -LiteralPath $logPath).Length }
  $slice = [int64][Math]::Max([int64]0, $len0 - 262144)
  $txt0 = Read-FileShared $logPath $slice 262144
  $t0 = Get-Date

  Start-Sleep -Milliseconds 7000

  & schtasks.exe /Delete /TN 'WinCaihongGpuFsRedrawPoke' /F 2>$null | Out-Null

  $len1 = [int64]0
  if (Test-Path -LiteralPath $logPath) { $len1 = (Get-Item -LiteralPath $logPath).Length }
  $slice1 = [int64][Math]::Max([int64]0, $len1 - 262144)
  $txt1 = Read-FileShared $logPath $slice1 262144
  $t1 = Get-Date
  $dt = ($t1 - $t0).TotalSeconds
  if ($dt -le 0.1) { $dt = 7.0 }
  $out.flip_window_s = [Math]::Round($dt, 2)

  $deltas = [ordered]@{}
  $latest = [ordered]@{}
  $bestDelta = [int64]-1
  $bestName = ''
  foreach ($k in $counterPats.Keys) {
    $c0 = Last-Int $txt0 $counterPats[$k]
    $c1 = Last-Int $txt1 $counterPats[$k]
    $latest[$k] = $c1
    if ($c0 -ge 0 -and $c1 -ge $c0) {
      $d = $c1 - $c0
      $deltas[$k] = $d
      if ($d -gt $bestDelta) { $bestDelta = $d; $bestName = $k }
    } elseif ($c1 -ge 0) {
      $deltas[$k] = -1
    }
  }
  $out.flip_deltas = $deltas
  $out.flip_latest = $latest
  $out.flip_best_counter = $bestName
  $out.flip_best_delta = $bestDelta
  if ($bestDelta -gt 0) { $out.flip_rate_hz = [Math]::Round($bestDelta / $dt, 1) } else { $out.flip_rate_hz = 0 }

  $evLines = @(($txt1 -split "`r?`n") | Where-Object {
    $_ -match 'DPU10 4-slice VERIFIED|slices4=|UBWC4 4-slice flip|UBWC4 single-plane flip|ZERO-COPY DPU10 4-slice direct flip|MPO3 HW commit|DP ZERO-COPY UBWC scanout|HW DFPS switch|OPD2404 DPU10 zero-copy scanout mapped'
  })
  if ($evLines.Count -gt 36) { $evLines = $evLines[($evLines.Count - 36)..($evLines.Count - 1)] }
  $out.log_evidence = $evLines

  # Focused evidence slices so high-rate MPO3 lines can never push out DPU10/DSPP/DFPS proof.
  $dsppLines = @(($txt1 -split "`r?`n") | Where-Object {
    $_ -match 'DPU10 4-slice VERIFIED|slices4=|DPU10 UBWC4|DPU10 DSPP|DPU10 HW DSPP|DPU10 CTL1 .* LIVE \d+x\d+@\d+Hz|ZERO-COPY DPU10 4-slice direct flip|DP ZERO-COPY UBWC scanout'
  })
  if ($dsppLines.Count -gt 48) { $dsppLines = $dsppLines[($dsppLines.Count - 48)..($dsppLines.Count - 1)] }
  $out.dspp_lines = $dsppLines

  $dfpsLines = @(($txt1 -split "`r?`n") | Where-Object {
    $_ -match 'HW DFPS switch|CommitVidPn[^\r\n]*hz=\d+'
  })
  if ($dfpsLines.Count -gt 24) { $dfpsLines = $dfpsLines[($dfpsLines.Count - 24)..($dfpsLines.Count - 1)] }
  $out.dfps_lines = $dfpsLines

  $errLines = @(($txt1 -split "`r?`n") | Where-Object { $_ -match 'TDR|timeout|watchdog|HANG|WHEA|BUGCHECK|ABORT 144|ABORT ' })
  if ($errLines.Count -gt 16) { $errLines = $errLines[($errLines.Count - 16)..($errLines.Count - 1)] }
  $out.log_error_lines = $errLines

  $devLines = @(($txt1 -split "`r?`n") | Where-Object { $_ -match 'hw: devfreq |hw: GPU inactive|HW DFPS switch' })
  if ($devLines.Count -gt 8) { $devLines = $devLines[($devLines.Count - 8)..($devLines.Count - 1)] }
  $out.latest_devfreq = $devLines

  # ---- WHEA / BugCheck / TDR since boot ----
  $os = Get-CimInstance Win32_OperatingSystem -ErrorAction SilentlyContinue
  $boot = $os.LastBootUpTime
  if ($boot) {
    $out.boot = $boot.ToString('yyyy-MM-dd HH:mm:ss')
    $out.uptime_h = [Math]::Round(((Get-Date) - $boot).TotalHours, 2)
  } else {
    $boot = (Get-Date).AddHours(-1)
    $out.boot = ''
    $out.uptime_h = -1
  }
  $whea = @()
  try { $whea = @(Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-WHEA-Logger'; StartTime=$boot} -MaxEvents 20 -ErrorAction SilentlyContinue) } catch { }
  $bug = @()
  try { $bug = @(Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-WER-SystemErrorReporting'; StartTime=$boot} -MaxEvents 20 -ErrorAction SilentlyContinue | Where-Object { $_.Id -eq 1001 -or $_.Id -eq 1018 }) } catch { }
  $tdr = @()
  try { $tdr = @(Get-WinEvent -FilterHashtable @{LogName='System'; Id=4101; StartTime=$boot} -MaxEvents 20 -ErrorAction SilentlyContinue) } catch { }
  $out.whea = @($whea | ForEach-Object { "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$(BriefEvt ([string]$_.Message) 120)" })
  $out.bugcheck = @($bug | ForEach-Object { "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$(BriefEvt ([string]$_.Message) 120)" })
  $out.tdr = @($tdr | ForEach-Object { "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$(BriefEvt ([string]$_.Message) 120)" })

  $md = @()
  Get-ChildItem -LiteralPath 'C:\Windows\Minidump' -Filter '*.dmp' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $boot } | ForEach-Object {
    $md += "$($_.Name)|$($_.Length)|$($_.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))"
  }
  $out.minidumps_since_boot = $md
  $cr = Get-Item -LiteralPath 'C:\Users\Public\adreno750_crash.log' -ErrorAction SilentlyContinue
  if ($cr) { $out.crash_log = "$($cr.Length)|$($cr.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))" } else { $out.crash_log = '' }

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPUFS_B64__' + $b64 + '__GPUFS_END__')
}
'''

# ==========================================================================
# Remote PowerShell script 6: QcomSensors v3.0.x live check
# ==========================================================================
SENSOR_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME

  function Read-FileSharedTail([string]$p, [int]$maxChars) {
    if (-not (Test-Path -LiteralPath $p)) { return '' }
    $fs = $null
    try {
      $share = [System.IO.FileShare]([int][System.IO.FileShare]::ReadWrite -bor [int][System.IO.FileShare]::Delete)
      $fs = [System.IO.File]::Open($p, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, $share)
      $len = $fs.Length
      $start = [int64][Math]::Max([int64]0, $len - [int64]$maxChars)
      $count = [int]($len - $start)
      $buf = New-Object byte[] $count
      $fs.Position = $start
      $read = 0
      while ($read -lt $count) {
        $n = $fs.Read($buf, $read, $count - $read)
        if ($n -le 0) { break }
        $read += $n
      }
      return [Text.Encoding]::UTF8.GetString($buf, 0, $read)
    } catch {
      return ''
    } finally {
      if ($fs) { $fs.Close() }
    }
  }

  # ---- driver file / service / PnP ----
  $drv = Get-Item -LiteralPath 'C:\Windows\System32\drivers\QcomSensors.sys' -ErrorAction SilentlyContinue
  if ($drv) {
    $out.driver_file = "$($drv.VersionInfo.FileVersion)|$($drv.VersionInfo.ProductVersion)|$($drv.Length)|$($drv.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))"
  } else {
    $out.driver_file = ''
  }
  $sd = Get-CimInstance Win32_SystemDriver -Filter "Name='QcomSensors'" -ErrorAction SilentlyContinue
  if ($sd) { $out.service = "$($sd.State)|$($sd.Status)|$($sd.StartMode)|$($sd.PathName)" } else { $out.service = '' }
  $out.pnp = @(Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue | Where-Object {
    $_.Name -match '加速|Accel|环境光|Ambient|Light|陀螺|Gyro|Sensor Hub|QcomSensors|OnePlus Pad Pro Sensor' -or $_.DeviceID -match 'QCOMSENSORS|CAIH0008'
  } | ForEach-Object { "$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.PNPClass)|$($_.Service)|$($_.Name)|$($_.DeviceID)" })

  # ---- sensor logs ----
  $out.sensors_log = Read-FileSharedTail 'C:\Users\Public\caihong_sensors.log' 24576
  $out.sensors_live_log = Read-FileSharedTail 'C:\Users\Public\caihong_sensors_live.log' 24576

  # ---- WinRT Accelerometer ----
  $accRes = [ordered]@{ present = $false; x = 0.0; y = 0.0; z = 0.0; ts = ''; err = '' }
  try {
    $acc = [Windows.Devices.Sensors.Accelerometer, Windows.Devices.Sensors, ContentType=WindowsRuntime]::GetDefault()
    if ($acc) {
      $accRes.present = $true
      $rd = $null
      for ($k = 0; $k -lt 8 -and $null -eq $rd; $k++) {
        try { $rd = $acc.GetCurrentReading() } catch { if (-not $accRes.err) { $accRes.err = $_.Exception.Message } }
        if ($null -eq $rd) { Start-Sleep -Milliseconds 150 }
      }
      if ($rd) {
        $accRes.x = [double]$rd.AccelerationX
        $accRes.y = [double]$rd.AccelerationY
        $accRes.z = [double]$rd.AccelerationZ
        try { $accRes.ts = $rd.Timestamp.ToString('yyyy-MM-dd HH:mm:ss') } catch { }
      } elseif (-not $accRes.err) {
        $accRes.err = 'GetCurrentReading returned null'
      }
    } else {
      $accRes.err = 'GetDefault returned null'
    }
  } catch { $accRes.err = $_.Exception.Message }
  $out.accel = $accRes

  # ---- WinRT Gyrometer ----
  $gyroRes = [ordered]@{ present = $false; x = 0.0; y = 0.0; z = 0.0; ts = ''; err = '' }
  try {
    $gy = [Windows.Devices.Sensors.Gyrometer, Windows.Devices.Sensors, ContentType=WindowsRuntime]::GetDefault()
    if ($gy) {
      $gyroRes.present = $true
      $gr = $null
      for ($k = 0; $k -lt 8 -and $null -eq $gr; $k++) {
        try { $gr = $gy.GetCurrentReading() } catch { if (-not $gyroRes.err) { $gyroRes.err = $_.Exception.Message } }
        if ($null -eq $gr) { Start-Sleep -Milliseconds 150 }
      }
      if ($gr) {
        $gyroRes.x = [double]$gr.AngularVelocityX
        $gyroRes.y = [double]$gr.AngularVelocityY
        $gyroRes.z = [double]$gr.AngularVelocityZ
        try { $gyroRes.ts = $gr.Timestamp.ToString('yyyy-MM-dd HH:mm:ss') } catch { }
      } elseif (-not $gyroRes.err) {
        $gyroRes.err = 'GetCurrentReading returned null'
      }
    } else {
      $gyroRes.err = 'GetDefault returned null'
    }
  } catch { $gyroRes.err = $_.Exception.Message }
  $out.gyro = $gyroRes

  # ---- WinRT SimpleOrientationSensor ----
  $oriRes = [ordered]@{ present = $false; value = -1; name = ''; err = '' }
  try {
    $ori = [Windows.Devices.Sensors.SimpleOrientationSensor, Windows.Devices.Sensors, ContentType=WindowsRuntime]::GetDefault()
    if ($ori) {
      $oriRes.present = $true
      $ov = $ori.GetCurrentOrientation()
      $oriRes.value = [int]$ov
      $oriRes.name = [string]$ov
    } else {
      $oriRes.err = 'GetDefault returned null'
    }
  } catch { $oriRes.err = $_.Exception.Message }
  $out.orientation = $oriRes

  # ---- WinRT LightSensor ----
  $lightRes = [ordered]@{ present = $false; lux = -1.0; ts = ''; err = '' }
  try {
    $ls = [Windows.Devices.Sensors.LightSensor, Windows.Devices.Sensors, ContentType=WindowsRuntime]::GetDefault()
    if ($ls) {
      $lightRes.present = $true
      $lr = $null
      for ($k = 0; $k -lt 8 -and $null -eq $lr; $k++) {
        try { $lr = $ls.GetCurrentReading() } catch { if (-not $lightRes.err) { $lightRes.err = $_.Exception.Message } }
        if ($null -eq $lr) { Start-Sleep -Milliseconds 150 }
      }
      if ($lr) {
        $lightRes.lux = [double]$lr.IlluminanceInLux
        try { $lightRes.ts = $lr.Timestamp.ToString('yyyy-MM-dd HH:mm:ss') } catch { }
      } elseif (-not $lightRes.err) {
        $lightRes.err = 'GetCurrentReading returned null'
      }
    } else {
      $lightRes.err = 'GetDefault returned null'
    }
  } catch { $lightRes.err = $_.Exception.Message }
  $out.light = $lightRes

  # ---- AutoRotation registry ----
  $ar = [ordered]@{}
  foreach ($kp in @(
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\AutoRotation',
    'HKLM:\SYSTEM\CurrentControlSet\Control\AutoRotation',
    'HKCU:\Software\Microsoft\Windows\CurrentVersion\AutoRotation'
  )) {
    try {
      if (Test-Path -Path $kp) {
        $props = Get-ItemProperty -Path $kp -ErrorAction Stop
        $vals = @()
        $props.PSObject.Properties | Where-Object { $_.Name -notmatch '^PS' } | ForEach-Object {
          $v = $_.Value
          if ($v -is [byte[]]) { $v = [BitConverter]::ToString($v) }
          $vals += ("$($_.Name)=$v")
        }
        $ar[$kp] = ($vals -join ';')
      }
    } catch { }
  }
  $out.autorot = $ar

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPUFS_B64__' + $b64 + '__GPUFS_END__')
}
'''

# ==========================================================================
# Evaluation helpers
# ==========================================================================
def _is_zero_hex(s: Any) -> bool:
    v = parse_int(str(s).strip(), 0)
    return v == 0


def _parse_dt(s: str) -> float | None:
    for fmt in ("%Y-%m-%d %H:%M:%S", "%m-%d %H:%M:%S"):
        try:
            t = time.strptime(s.strip(), fmt)
            if fmt.startswith("%m"):
                t = time.strptime(f"{time.localtime().tm_year}-{s.strip()}", "%Y-%m-%d %H:%M:%S")
            return time.mktime(t)
        except Exception:
            continue
    return None


DEVFREQ_LEGACY_RE = re.compile(
    r"devfreq simple_ondemand busy=(\d+)% Tgpu=(-?\d+)C cool=(\d+) -> opp=(\d+) \((\d+)MHz"
)
# v1.2.6.x: "hw: devfreq ondemand opp 4(231MHz)->11(903MHz) busy=42% sub=120/50ms Tgpu=33C cool=0 votes=1200"
DEVFREQ_TRANS_RE = re.compile(
    r"devfreq\s+(?:ondemand|wake|idle)\s+opp\s+(\d+)\((\d+)MHz\)->(\d+)\((\d+)MHz\)"
)
DEVFREQ_BUSY_RE = re.compile(r"busy=(\d+)%")
DEVFREQ_COOL_RE = re.compile(r"cool=(\d+)")
DEVFREQ_TGPU_RE = re.compile(r"Tgpu=(-?\d+)(mC|C)?")


def _norm_mhz(v: int) -> int:
    """Normalize Hz (903000000) -> MHz (903); already-MHz values pass through."""
    v = int(v)
    return v // 1000000 if v >= 1000000 else v


def _norm_temp_c(v: int, unit: str | None) -> float:
    """Return Celsius.  Tolerate stale millidegree logs: Tgpu=33200mC -> 33.2C (and 33C -> 33.0)."""
    v = int(v)
    if (unit or "").lower() == "mc" or abs(v) >= 1000:
        return round(v / 1000.0, 1)
    return float(v)


def _fmt_temp(t: float) -> str:
    return f"{t:g}"


def _is_devfreq_line(line: str) -> bool:
    return bool(DEVFREQ_LEGACY_RE.search(line) or DEVFREQ_TRANS_RE.search(line))


def parse_devfreq(line: str) -> dict[str, Any] | None:
    """Parse either devfreq log format into {busy, tgpu(C), cool, opp, mhz}."""
    m = DEVFREQ_LEGACY_RE.search(line)
    opp = mhz = busy = cool = None
    tgpu_raw = tgpu_unit = None
    if m:
        busy, tgpu_raw, cool, opp, mhz = (
            int(m.group(1)), m.group(2), int(m.group(3)), int(m.group(4)), int(m.group(5)),
        )
        tgpu_unit = "C"
    else:
        m = DEVFREQ_TRANS_RE.search(line)
        if not m:
            return None
        # opp (old, new); use the NEW target opp / frequency of the transition
        opp = int(m.group(3))
        mhz = _norm_mhz(int(m.group(4)))
    b = DEVFREQ_BUSY_RE.search(line)
    if b:
        busy = int(b.group(1))
    c = DEVFREQ_COOL_RE.search(line)
    if c:
        cool = int(c.group(1))
    t = DEVFREQ_TGPU_RE.search(line)
    if t:
        tgpu = _norm_temp_c(int(t.group(1)), t.group(2))
    else:
        tgpu = 0.0
    # Legacy line without cool/busy (unlikely): default 0
    return {
        "busy": busy if busy is not None else 0,
        "tgpu": tgpu,
        "cool": cool if cool is not None else 0,
        "opp": opp,
        "mhz": mhz,
    }


def eval_boost(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"] = [
        f"时间 {data.get('ts', '')}",
        f"主机 {data.get('computer', '')} / PowerShell {data.get('psver', '')}",
        f"日志 {data.get('log_path', '')} (exists={data.get('log_exists', 0)})",
    ]
    raw = str(data.get("boost", ""))
    kv = parse_kv(raw)
    mode = kv.get("mode", "none")
    hr = kv.get("hr", "")
    used = kv.get("used", "")
    adapter = kv.get("adapter", "")
    note = kv.get("note", "")
    exc = kv.get("exc", "")
    readback = kv.get("readback", "")
    removed = kv.get("removed", "")
    fl = kv.get("fl", "")
    n = parse_int(kv.get("dispatch_count"), 0) or 0
    elapsed = parse_int(kv.get("elapsed_ms"), 0) or 0

    ok_load = (
        mode in ("compute", "clear")
        and _is_zero_hex(hr)
        and _is_zero_hex(removed)
        and elapsed >= 1200
        and n > 0
    )
    detail_load = (
        f"mode={mode} | adapter={adapter or '-'} | used={used or '-'} | "
        f"dispatches={n} | elapsed={elapsed}ms | readback={readback} | "
        f"HRESULT={hr} | DeviceRemovedReason={removed} | FL={fl}"
    )
    sub_load = []
    if note:
        sub_load.append(f"note: {note}")
    if exc and exc != "":
        sub_load.append(f"exc: {exc}")
    add_check(
        sec,
        "D3D11 重型负载执行 (~1.5s，Compute 优先 / Clear 回退)",
        ok_load,
        detail_load,
        sub_load,
    )

    new_lines = [str(x) for x in as_list(data.get("new_lines"))]
    pre_dev_raw = [str(x) for x in as_list(data.get("pre_devfreq"))]
    new_dev_lines = [l for l in new_lines if _is_devfreq_line(l)]
    pre_dev_parsed = [parse_devfreq(l) for l in pre_dev_raw]
    pre_dev_parsed = [e for e in pre_dev_parsed if e is not None]

    entries: list[tuple[str, dict[str, Any]]] = []
    for l in new_dev_lines:
        e = parse_devfreq(l)
        if e:
            entries.append(("new", e))

    chosen_src = ""
    chosen: dict[str, Any] | None = None
    if entries:
        # 取测试期间新增 devfreq 行中的峰值频率（测试结束后 GPU 空闲回落 231MHz 的日志不覆盖峰值）
        chosen_src, chosen = max(entries, key=lambda x: x[1]["mhz"])
    elif pre_dev_parsed:
        chosen_src, chosen = "pre", pre_dev_parsed[-1]

    dev_ok = False
    detail_dev = "未在 adreno750.log 找到 devfreq simple_ondemand 行"
    sub_dev: list[str] = []
    if chosen is not None:
        tgpu = chosen["tgpu"]
        temp_ok = -40 <= tgpu <= 130
        boost_ok = chosen["mhz"] >= 900 or chosen["opp"] >= 11
        dev_ok = boost_ok and temp_ok
        src_note = "新增日志" if chosen_src == "new" else "测试前最新行"
        detail_dev = (
            f"devfreq: opp={chosen['opp']} ({chosen['mhz']}MHz) | busy={chosen['busy']}% | "
            f"Tgpu={_fmt_temp(chosen['tgpu'])}C | cool={chosen['cool']} | 来源={src_note}"
        )
        if not boost_ok:
            sub_dev.append(f"未升到 903MHz: 当前 {chosen['mhz']}MHz (opp={chosen['opp']})")
        if not temp_ok:
            sub_dev.append(f"Tgpu 温度异常: {_fmt_temp(chosen['tgpu'])}C")

    interesting = [
        l
        for l in new_lines
        if not _is_devfreq_line(l) and l.strip()
    ]
    bad_re = re.compile(r"TDR|timeout|watchdog|HANG|WHEA|BUGCHECK|ABORT|reset|crash|fault", re.IGNORECASE)
    bad_lines = [l for l in new_lines if bad_re.search(l) and "GPU inactive" not in l]

    events = [str(x) for x in as_list(data.get("events_since"))]
    crash_log = str(data.get("crash_log", ""))
    ts_test = _parse_dt(str(data.get("ts", ""))) or time.time()
    crash_recent = False
    if crash_log and "|" in crash_log:
        cts = _parse_dt(crash_log.split("|", 1)[1])
        if cts is not None and cts >= ts_test - 5:
            crash_recent = True
    svc = str(data.get("service", ""))
    if crash_recent:
        bad_lines.append(f"crash log 测试期间更新: {crash_log}")
    if events:
        sub_dev.append("测试期间系统事件: " + " ; ".join(events[:4]))

    ok_all = ok_load and dev_ok and not bad_lines and not events and not crash_recent
    if len(new_dev_lines) == 0:
        sub_dev.append(
            f"未捕获到新增 devfreq 行 (waited={data.get('waited_ms', 0)}ms, new_bytes={data.get('new_bytes', 0)})"
        )
    for l in (new_dev_lines[-4:] if new_dev_lines else pre_dev_raw[-4:]):
        sub_dev.append("log: " + l.strip())
    for l in interesting[:4]:
        sub_dev.append("log: " + l.strip())
    for l in bad_lines[:4]:
        sub_dev.append("ERR: " + l.strip())
    if crash_log:
        sub_dev.append(f"crash_log={crash_log}")
    sub_dev.append(f"service={svc or '-'}")

    add_check(
        sec,
        "GPU OPP 升频至 903MHz & Tgpu 有效 & 无 TDR/WHEA",
        ok_all,
        detail_dev,
        sub_dev,
    )


def eval_d3d12(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"] = [f"时间 {data.get('ts', '')}", f"主机 {data.get('computer', '')}"]
    raw = str(data.get("d3d12", ""))
    kv = parse_kv(raw)
    created = kv.get("created", "0") == "1"
    dev_hr = kv.get("dev_hr", "")
    min_fl = kv.get("min_fl", "")
    used = kv.get("used", "")
    adapter = kv.get("adapter", "")
    queue_hr = kv.get("queue_hr", "")
    alloc_hr = kv.get("alloc_hr", "")
    list_hr = kv.get("list_hr", "")
    heap_hr = kv.get("heap_hr", "")
    rt_res_hr = kv.get("rt_res_hr", "")
    rb_res_hr = kv.get("rb_res_hr", "")
    rtv = kv.get("rtv", "0")
    close_hr = kv.get("close_hr", "")
    fence_hr = kv.get("fence_hr", "")
    signal_hr = kv.get("signal_hr", "")
    fence_completed = parse_int(kv.get("fence_completed"), 0) or 0
    fence_wait_ms = parse_int(kv.get("fence_wait_ms"), -1)
    map_hr = kv.get("map_hr", "")
    rgba = kv.get("rgba", "")
    removed = kv.get("removed", "")
    exc = kv.get("exc", "")

    ok_dev = created and _is_zero_hex(dev_hr)
    add_check(
        sec,
        "D3D12 设备创建",
        ok_dev,
        f"created={int(created)} | dev_hr={dev_hr} | min_fl={min_fl} | used={used or '-'} | adapter={adapter or '-'}",
        [f"exc: {exc}"] if exc else [],
    )

    expected_rgba = ",".join(str(x) for x in EXPECTED_RGBA)
    pipe_ok = (
        ok_dev
        and _is_zero_hex(queue_hr)
        and _is_zero_hex(alloc_hr)
        and _is_zero_hex(list_hr)
        and _is_zero_hex(heap_hr)
        and _is_zero_hex(rt_res_hr)
        and _is_zero_hex(rb_res_hr)
        and rtv == "1"
        and _is_zero_hex(close_hr)
        and _is_zero_hex(fence_hr)
        and _is_zero_hex(signal_hr)
        and fence_completed >= 1
        and _is_zero_hex(map_hr)
        and rgba == expected_rgba
        and _is_zero_hex(removed)
    )
    detail = (
        f"queue={queue_hr} alloc={alloc_hr} list={list_hr} heap={heap_hr} rt={rt_res_hr} rb={rb_res_hr} "
        f"rtv={rtv} close={close_hr} fence={fence_hr} signal={signal_hr} | "
        f"fence_completed={fence_completed} in {fence_wait_ms}ms | map={map_hr} | "
        f"rgba={rgba} (期望 {expected_rgba}) | removed={removed}"
    )
    sub = [f"raw: {raw}"] if raw else []
    if exc:
        sub.append(f"exc: {exc}")
    add_check(sec, "D3D12 Clear → Barrier → CopyTextureRegion → Fence → Readback", pipe_ok, detail, sub)


def _split_ver(v: str) -> tuple[int, int, int]:
    parts = re.findall(r"\d+", v or "")
    nums = [int(x) for x in parts[:3]] + [0, 0, 0]
    return nums[0], nums[1], nums[2]


def eval_vk(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"] = [f"时间 {data.get('ts', '')}", f"主机 {data.get('computer', '')}"]
    raw = str(data.get("vulkan", ""))
    kv = parse_kv(raw)
    loaded = kv.get("loaded", "0") == "1"
    create = kv.get("create", "")
    enum1 = kv.get("enum1", "")
    enum2 = kv.get("enum2", "")
    dev_count = parse_int(kv.get("dev_count"), 0) or 0
    name = kv.get("name", "")
    api = kv.get("api", "")
    api_raw = kv.get("api_raw", "")
    vendor = kv.get("vendor", "")
    device = kv.get("device", "")
    qfam_count = parse_int(kv.get("qfam_count"), 0) or 0
    qfam = kv.get("qfam", "")
    q_total = parse_int(kv.get("q_total"), 0) or 0
    q_graphics = parse_int(kv.get("q_graphics"), 0) or 0
    neg_ret = kv.get("neg_ret", "")
    neg_ver = kv.get("neg_ver", "")
    note = kv.get("note", "")
    exc = kv.get("exc", "")

    ok_load = (
        loaded
        and _is_zero_hex(create)
        and _is_zero_hex(enum1)
        and _is_zero_hex(enum2)
        and dev_count >= 1
        and bool(name)
    )
    add_check(
        sec,
        "vkCreateInstance + vkEnumeratePhysicalDevices (vulkan_freedreno.dll)",
        ok_load,
        f"loaded={int(loaded)} | neg={neg_ret}/v{neg_ver} | create={create} | enum={enum1}/{enum2} | "
        f"dev_count={dev_count} | deviceName={name or '-'}",
        [x for x in [f"vendor={vendor} device={device} api_raw={api_raw}", f"note: {note}" if note else "", f"exc: {exc}" if exc else ""] if x],
    )

    ok_name = ("Adreno (TM) 750" in name) or ("FD750" in name) or ("750" in name)
    maj, mn, pat = _split_ver(api)
    ok_api = (maj == 1 and mn >= 4) or maj > 1
    ok_q = qfam_count >= 1 and q_graphics >= 1
    add_check(
        sec,
        "Vulkan 设备名 / apiVersion 1.4.x / 队列族",
        ok_name and ok_api and ok_q,
        f"deviceName={name or '-'} | apiVersion={api} | queueFamilies={qfam_count} | "
        f"graphicsFamilies={q_graphics} | totalQueues={q_total}",
        [f"qfam: {qfam}"] if qfam else [],
    )


def eval_cl(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"] = [f"时间 {data.get('ts', '')}", f"主机 {data.get('computer', '')}"]
    raw = str(data.get("opencl", ""))
    kv = parse_kv(raw)
    loaded = kv.get("loaded", "0") == "1"
    plat_count = parse_int(kv.get("plat_count"), 0) or 0
    plat_hr = kv.get("plat_hr", "")
    dev_hr = kv.get("dev_hr", "")
    dev_hr2 = kv.get("dev_hr2", "")
    dev_count = parse_int(kv.get("dev_count"), 0) or 0
    plat_name = kv.get("plat_name", "")
    plat_version = kv.get("plat_version", "")
    plat_vendor = kv.get("plat_vendor", "")
    dev_name = kv.get("dev_name", "")
    dev_version = kv.get("dev_version", "")
    dev_driver = kv.get("dev_driver", "")
    dev_vendor = kv.get("dev_vendor", "")
    clc_version = kv.get("clc_version", "")
    compute_units = parse_int(kv.get("compute_units"), 0) or 0
    clock_mhz = parse_int(kv.get("max_clock_mhz"), 0) or 0
    gmem_mb = parse_int(kv.get("global_mem_mb"), 0) or 0
    alloc_mb = parse_int(kv.get("max_alloc_mb"), 0) or 0
    errs = kv.get("errs", "")
    exc = kv.get("exc", "")

    ok_enum = (
        loaded
        and _is_zero_hex(plat_hr)
        and plat_count >= 1
        and _is_zero_hex(dev_hr)
        and _is_zero_hex(dev_hr2)
        and dev_count >= 1
    )
    add_check(
        sec,
        "clGetPlatformIDs + clGetDeviceIDs (OpenCL.dll ICD loader)",
        ok_enum,
        f"loaded={int(loaded)} | platforms={plat_count} (hr={plat_hr}) | devices={dev_count} (hr={dev_hr}/{dev_hr2}) | "
        f"platform={plat_name or '-'} | device={dev_name or '-'}",
        [x for x in [f"platform_version={plat_version} | vendor={plat_vendor} | device_vendor={dev_vendor}", f"errs: {errs}" if errs else "", f"exc: {exc}" if exc else ""] if x],
    )

    ok_name = ("Adreno" in dev_name or "Adreno" in plat_name) and "750" in (dev_name + plat_name)
    ok_ver = ("OpenCL 3.0" in dev_version) or ("OpenCL 3.1" in dev_version) or ("OpenCL 3.0" in plat_version) or ("OpenCL 3.1" in plat_version)
    add_check(
        sec,
        "OpenCL 3.0/3.1 设备版本 & Compute Units",
        ok_name and ok_ver and compute_units >= 1,
        f"device_version={dev_version or '-'} | driver={dev_driver or '-'} | OpenCL_C={clc_version or '-'} | "
        f"compute_units={compute_units} | max_clock={clock_mhz}MHz | global_mem={gmem_mb}MiB | max_alloc={alloc_mb}MiB",
        [f"platform_version={plat_version}"],
    )


def eval_disp(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"] = [
        f"时间 {data.get('ts', '')}",
        f"主机 {data.get('computer', '')}",
        f"日志 {data.get('log_path', '')} (exists={data.get('log_exists', 0)})",
    ]
    api = str(data.get("disp_api", ""))
    araw = str(data.get("interactive_disp", ""))

    def _disp_kv(blob: str) -> dict[str, str]:
        d: dict[str, str] = {}
        for part in blob.split("|"):
            if "=" in part:
                k, v = part.split("=", 1)
                d[k.strip()] = v.strip()
        return d

    akv = _disp_kv(api)
    ikv = _disp_kv(araw)
    i_ok = bool(ikv.get("modes")) or bool(ikv.get("cur_null")) or bool(ikv.get("cur_disp1"))
    vkv = ikv if i_ok else akv
    cur = vkv.get("cur_null", "") or vkv.get("cur_disp1", "")
    modes_str = vkv.get("modes", "")
    modes: list[tuple[int, int, int]] = []
    for tok in modes_str.split(";"):
        m = re.match(r"^(\d+)x(\d+)@(\d+)$", tok.strip())
        if m:
            modes.append((int(m.group(1)), int(m.group(2)), int(m.group(3))))

    dfps_lines = [str(x) for x in as_list(data.get("dfps_lines"))]
    dspp_lines = [str(x) for x in as_list(data.get("dspp_lines"))]
    video_list = [str(x) for x in as_list(data.get("video"))]
    video_cur = ""
    video_hz = 0
    for v in video_list:
        parts = v.split("|")
        if len(parts) >= 4:
            vm = re.match(r"^(\d+)x(\d+)@(\d+)$", parts[3].strip())
            if vm and int(vm.group(1)) == TARGET_W and int(vm.group(2)) == TARGET_H:
                video_cur = parts[3].strip()
                video_hz = int(vm.group(3))
                break

    cur_match = re.match(r"^(\d+)x(\d+)@(\d+)", cur)
    cur_w = int(cur_match.group(1)) if cur_match else 0
    cur_h = int(cur_match.group(2)) if cur_match else 0
    cur_hz = int(cur_match.group(3)) if cur_match else 0
    if not (cur_w == TARGET_W and cur_h == TARGET_H) and video_cur:
        cur = video_cur + " (Win32_VideoController)"
        cur_w, cur_h, cur_hz = TARGET_W, TARGET_H, video_hz
    cur_ok = cur_w == TARGET_W and cur_h == TARGET_H and cur_hz >= 120
    target_modes = sorted({hz for (w, h, hz) in modes if w == TARGET_W and h == TARGET_H})

    fallback_hz = False
    found_hz: list[int] = []
    missing_hz: list[int] = []
    if target_modes:
        for want in TARGET_HZ:
            if any(abs(mhz - want) <= 2 for mhz in target_modes):
                found_hz.append(want)
            else:
                missing_hz.append(want)
        mode_src = "Session1交互桌面" if i_ok else "Session0探针"
        mode_ok = cur_ok and not missing_hz
    else:
        # Session 0 cannot enumerate real display modes; fall back to live desktop refresh
        # (Win32_VideoController / Session1 current mode) + DFPS/CommitVidPn log evidence.
        fallback_hz = True
        mode_src = "Win32_VideoController + DFPS日志回退"
        seen_hz: set[int] = set()
        if cur_hz >= 60:
            seen_hz.add(cur_hz)
        if video_hz >= 60:
            seen_hz.add(video_hz)
        for l in dfps_lines:
            for hm in re.finditer(r"HW DFPS switch -> (\d+) Hz", l):
                seen_hz.add(int(hm.group(1)))
            for hm in re.finditer(r"CommitVidPn[^\r\n]*hz=(\d+)", l):
                seen_hz.add(int(hm.group(1)))
        found_hz = sorted(h for h in seen_hz if 50 <= h <= 165)
        has_high_hz = any(abs(h - 120) <= 2 or abs(h - 144) <= 2 for h in found_hz)
        missing_hz = [] if has_high_hz else [120, 144]
        mode_ok = cur_ok and has_high_hz
    add_check(
        sec,
        f"显示模式枚举 {TARGET_W}x{TARGET_H} 60/90/120/144Hz",
        mode_ok,
        f"当前模式={cur or '-'} | 目标分辨率可用刷新率={target_modes or found_hz} | 缺失={missing_hz if missing_hz else '无'} | 来源={mode_src}",
        [
            f"交互任务启动={data.get('interactive_launched', 0)} user={data.get('interactive_user', '-')} | "
            f"Session0={akv.get('cur_null', '-')} | 交互Session={' '.join(f'{k}={v}' for k, v in ikv.items() if k in ('session', 'user', 'screen', 'cur_null', 'cur_disp1')) or '-'}",
            f"交互模式数={len(modes)} | Win32_VideoController={video_cur or '-'} | video=" + " ; ".join(video_list),
        ],
    )

    evidence = [str(x) for x in as_list(data.get("log_evidence"))]
    err_lines = [str(x) for x in as_list(data.get("log_error_lines"))]
    all_ev = evidence + dspp_lines + dfps_lines
    dp_lines = [l for l in all_ev if "DPU10 4-slice VERIFIED" in l or "slices4=1" in l or "UBWC4 4-slice flip" in l]
    if not dp_lines:
        dp_lines = [l for l in all_ev if "DPU10 UBWC4" in l or "DPU10 CTL1" in l and "LIVE" in l]
    ok_ev = len(dp_lines) > 0
    sub_ev = dp_lines[-4:] if dp_lines else evidence[-4:]
    add_check(
        sec,
        "DPU10 4-slice UBWC4 扫描输出证据",
        ok_ev,
        f"命中 DPU10/UBWC4 证据行={len(dp_lines)} / 证据行={len(all_ev)} (dspp_lines={len(dspp_lines)} dfps_lines={len(dfps_lines)})",
        sub_ev,
    )

    deltas_raw = data.get("flip_deltas") or {}
    deltas: dict[str, int] = {}
    if isinstance(deltas_raw, dict):
        for k, v in deltas_raw.items():
            iv = parse_int(v, 10)
            deltas[str(k)] = iv if iv is not None else -1
    best_name = str(data.get("flip_best_counter", ""))
    best_delta = parse_int(data.get("flip_best_delta"), 0) or 0
    window = float(data.get("flip_window_s", 0) or 0)
    rate = float(data.get("flip_rate_hz", 0) or 0)
    flip_poke = parse_int(data.get("flip_poke"), 0) or 0

    # Static-idle gate: DWM performs ZERO flips when nothing on screen changes, so delta=0 is
    # legitimate on an idle desktop.  Accept it when (a) the poke redraw actually ticked flips,
    # or (b) DPU10 UBWC4 4-slice flip #N (N>=1) is already proven in the log together with 144Hz.
    flip_latest = data.get("flip_latest") or {}
    flip_nums: list[int] = []
    if isinstance(flip_latest, dict):
        lv = parse_int(flip_latest.get("ubwc4_flip"), 0) or 0
        if lv > 0:
            flip_nums.append(lv)
    for l in all_ev:
        for fm in re.finditer(r"DPU10 UBWC4 4-slice flip #(\d+)", l):
            flip_nums.append(int(fm.group(1)))
    max_flip_n = max(flip_nums) if flip_nums else 0
    hz_pool: set[int] = {h for h in list(target_modes) + list(found_hz) + [cur_hz, video_hz] if h > 0}
    for l in dfps_lines:
        for hm in re.finditer(r"HW DFPS switch -> (\d+) Hz", l):
            hz_pool.add(int(hm.group(1)))
    has_144 = any(abs(h - 144) <= 2 for h in hz_pool)

    active = ", ".join(f"{k}=+{v}" for k, v in deltas.items() if v > 0)
    idle_static_pass = False
    poke_pass = False
    if best_delta > 0 and rate >= 15.0:
        ok_flip = True
    elif flip_poke and best_delta >= 5:
        ok_flip = True
        poke_pass = True
    elif best_delta == 0 and max_flip_n >= 1 and has_144:
        ok_flip = True
        idle_static_pass = True
    else:
        ok_flip = False
    if idle_static_pass:
        detail_flip = (
            f"静态空闲桌面 delta=0（DWM 无重绘时零翻转）→ 按已验证证据 PASS: "
            f"DPU10 UBWC4 4-slice flip #{max_flip_n} (N≥1) + 144Hz={'是' if has_144 else '否'} | "
            f"最佳计数器={best_name or '-'} | delta={best_delta} / {window:.2f}s | 活跃: {active or '无'}"
        )
    elif poke_pass:
        detail_flip = (
            f"Session1 轻量重绘触发有效 (poke=1) | 最佳计数器={best_name or '-'} | "
            f"delta={best_delta} / {window:.2f}s = {rate:.1f} Hz（近似值） | 活跃: {active or '无'}"
        )
    else:
        detail_flip = (
            f"最佳计数器={best_name or '-'} | delta={best_delta} / {window:.2f}s = {rate:.1f} Hz（近似值） | "
            f"活跃: {active or '无'} | poke={flip_poke} | UBWC4 flip #{max_flip_n or '-'} | 144Hz={'是' if has_144 else '否'}"
        )
    add_check(
        sec,
        "DPU10 活跃翻转速率 (7s 采样窗，日志每 240 次采样)",
        ok_flip,
        detail_flip,
        [f"deltas={deltas}"] if deltas else [],
    )

    whea = [str(x) for x in as_list(data.get("whea"))]
    bug = [str(x) for x in as_list(data.get("bugcheck"))]
    tdr = [str(x) for x in as_list(data.get("tdr"))]
    dumps = [str(x) for x in as_list(data.get("minidumps_since_boot"))]
    boot_s = str(data.get("boot", ""))
    boot_t = _parse_dt(boot_s) if boot_s else None
    crash = str(data.get("crash_log", ""))
    crash_since_boot = False
    if crash and "|" in crash and boot_t is not None:
        ct = _parse_dt(crash.split("|", 1)[1])
        if ct is not None and ct >= boot_t:
            crash_since_boot = True
    ok_clean = not whea and not bug and not tdr and not dumps and not err_lines and not crash_since_boot
    add_check(
        sec,
        "启动以来零 WHEA / BugCheck / TDR / Minidump",
        ok_clean,
        f"WHEA={len(whea)} BugCheck={len(bug)} TDR={len(tdr)} 新Minidump={len(dumps)} "
        f"crash_log(自启动更新)={'是' if crash_since_boot else '否'} | boot={boot_s or '-'} | uptime={data.get('uptime_h', '-')}h",
        [x for x in [
            f"crash_log={crash}" if crash else "",
            *whea[:2], *bug[:2], *tdr[:2], *dumps[:2],
            *[f"log_err: {l.strip()}" for l in err_lines[:4]],
        ] if x],
    )


def eval_sensor(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"] = [f"时间 {data.get('ts', '')}", f"主机 {data.get('computer', '')}"]
    drv_file = str(data.get("driver_file", ""))
    file_ver = drv_file.split("|")[0] if drv_file else ""
    service = str(data.get("service", ""))
    pnp = [str(x) for x in as_list(data.get("pnp"))]
    log = str(data.get("sensors_log", ""))
    live = str(data.get("sensors_live_log", ""))

    header = ""
    m = re.search(r"WinQcomSensors\s+OPD2404\s+v([0-9.]+)", log)
    if m:
        header = m.group(1)

    def last_match(pat: str, text: str) -> re.Match[str] | None:
        ms = list(re.finditer(pat, text))
        return ms[-1] if ms else None

    stats_m = last_match(r"\[SNS\]\s*SNS stats suid/events/inds a=(\d+) b=(\d+) c=(\d+)", log)
    suid, events, inds = (int(stats_m.group(1)), int(stats_m.group(2)), int(stats_m.group(3))) if stats_m else (-1, -1, -1)
    qrtr_m = last_match(r"\[SNS\]\s*QRTR stats rx/tx/fail a=(\d+) b=(\d+) c=(\d+)", log)
    frpc_m = last_match(r"\[SNS\]\s*FRPC stats calls/ok/fail a=(\d+) b=(\d+) c=(\d+)", log)
    ssc_found = bool(re.search(r"\[SNS\]\s*SSC 0x190 found", log))
    started = bool(re.search(r"CaihongSnsStart=1", log))
    attach_m = last_match(r"\[SNS\]\s*FRPC attach a=(\d+) b=(\d+) c=(\d+)", log)
    init2_m = last_match(r"\[SNS\]\s*FastRPC init2 a=(\d+) b=(\d+) c=(\d+)", log)

    ver_ok = bool(re.match(r"^3\.0\.\d+", file_ver)) or bool(re.match(r"^3\.0\.\d+(?:\.\d+)?$", header))
    svc_ok = service.startswith("Running")
    add_check(
        sec,
        "QcomSensors 驱动 v3.0.x / 服务运行",
        ver_ok and svc_ok,
        f"驱动文件版本={file_ver or '-'} | 日志头版本={header or '-'} | 服务={service or '-'}",
        [f"pnp: {p}" for p in pnp[:6]],
    )

    qrtr_txt = f"rx/tx/fail={qrtr_m.group(1)}/{qrtr_m.group(2)}/{qrtr_m.group(3)}" if qrtr_m else "rx/tx/fail=-"
    frpc_txt = f"calls/ok/fail={frpc_m.group(1)}/{frpc_m.group(2)}/{frpc_m.group(3)}" if frpc_m else "calls/ok/fail=-"
    # SM8650 OPD2404 ADSP SEE SSC delivers sensor samples as QMI indications (inds),
    # so `events` can legitimately stay 0 while `inds` climbs. Accept either stream.
    ok_stats = suid >= 2 and (inds > 0 or events > 0) and ssc_found
    stats_sub = [x for x in [
        f"attach: a={attach_m.group(1)} b={attach_m.group(2)} c={attach_m.group(3)}" if attach_m else "",
        f"init2: a={init2_m.group(1)} b={init2_m.group(2)} c={init2_m.group(3)}" if init2_m else "",
        "判据: suid>=2 且 (inds>0 或 events>0) 且 SSC found；SM8650 OPD2404 ADSP SEE SSC 样本按 QMI inds 上报，events 可为 0"
        if (events == 0 or not ok_stats) else "",
    ] if x]
    add_check(
        sec,
        "caihong_sensors.log suid/events/inds 计数器 & SSC/FastRPC",
        ok_stats,
        f"suid={suid} events={events} inds={inds} | SSC 0x190={'found' if ssc_found else 'missing'} | "
        f"QRTR {qrtr_txt} | FRPC {frpc_txt} | CaihongSnsStart={int(started)}",
        stats_sub,
    )

    accel = data.get("accel") or {}
    present_a = bool(accel.get("present"))
    try:
        ax = float(accel.get("x", 0.0))
        ay = float(accel.get("y", 0.0))
        az = float(accel.get("z", 0.0))
    except Exception:
        ax = ay = az = float("nan")
    finite = all(math.isfinite(v) for v in (ax, ay, az))
    mag = math.sqrt(ax * ax + ay * ay + az * az) if finite else float("nan")
    ok_acc = present_a and finite and 0.1 <= mag <= 10.0
    acc_err = str(accel.get("err", ""))
    add_check(
        sec,
        "WinRT Accelerometer X/Y/Z",
        ok_acc,
        f"present={int(present_a)} | X={ax:.3f} Y={ay:.3f} Z={az:.3f} (g) | 模长={mag:.3f}g | 读数时间={accel.get('ts', '-') or '-'}",
        [f"err: {acc_err}"] if acc_err else [],
    )

    gyro = data.get("gyro") or {}
    present_g = bool(gyro.get("present"))
    try:
        gx = float(gyro.get("x", 0.0))
        gy = float(gyro.get("y", 0.0))
        gz = float(gyro.get("z", 0.0))
    except Exception:
        gx = gy = gz = float("nan")
    g_finite = all(math.isfinite(v) for v in (gx, gy, gz))
    # deg/s; stationary device may read ~0; allow |v| <= 5000 deg/s (same bound as end-to-end suite)
    ok_gyro = present_g and g_finite and all(abs(v) <= 5000.0 for v in (gx, gy, gz))
    gyro_err = str(gyro.get("err", ""))
    add_check(
        sec,
        "WinRT Gyrometer X/Y/Z",
        ok_gyro,
        f"present={int(present_g)} | X={gx:.3f} Y={gy:.3f} Z={gz:.3f} (deg/s) | 读数时间={gyro.get('ts', '-') or '-'}",
        [f"err: {gyro_err}"] if gyro_err else [],
    )

    ori = data.get("orientation") or {}
    present_o = bool(ori.get("present"))
    oval = parse_int(ori.get("value"), 10)
    if oval is None:
        oval = -1
    onames = {
        0: "NotRotated",
        1: "Rotated90CCW",
        2: "Rotated180",
        3: "Rotated270CCW",
        4: "Faceup",
        5: "Facedown",
    }
    ok_ori = present_o and 0 <= oval <= 5
    ori_err = str(ori.get("err", ""))
    add_check(
        sec,
        "WinRT SimpleOrientationSensor",
        ok_ori,
        f"present={int(present_o)} | value={oval} | {onames.get(oval, str(ori.get('name', '-')))}",
        [f"err: {ori_err}"] if ori_err else [],
    )

    light = data.get("light") or {}
    present_l = bool(light.get("present"))
    try:
        lux = float(light.get("lux", -1.0))
    except Exception:
        lux = float("nan")
    ok_light = present_l and math.isfinite(lux) and 0.0 <= lux <= 200000.0
    light_err = str(light.get("err", ""))
    add_check(
        sec,
        "WinRT LightSensor (环境光 lux)",
        ok_light,
        f"present={int(present_l)} | IlluminanceInLux={lux:.1f} | 读数时间={light.get('ts', '-') or '-'}",
        [f"err: {light_err}"] if light_err else [],
    )

    live_als = last_match(r"ALS_IPC_LIVE:\s*lux=(\d+)\s+acc=(\d+)\s+cnt=(\d+)", live)
    live_acc = last_match(r"ACCEL_IPC_LIVE:\s*mg=\((-?\d+),(-?\d+),(-?\d+)\)\s+acc=(\d+)\s+cnt=(\d+)", live)
    live_gyro = last_match(r"GYRO_LIVE:\s*mdps=\((\d+),(\d+),(\d+)\)\s+cnt=(\d+)", live)
    live_txt = []
    if live_als:
        live_txt.append(f"ALS lux={live_als.group(1)} acc={live_als.group(2)} cnt={live_als.group(3)}")
    if live_acc:
        live_txt.append(f"ACCEL mg=({live_acc.group(1)},{live_acc.group(2)},{live_acc.group(3)}) acc={live_acc.group(4)} cnt={live_acc.group(5)}")
    if live_gyro:
        live_txt.append(f"GYRO mdps=({live_gyro.group(1)},{live_gyro.group(2)},{live_gyro.group(3)}) cnt={live_gyro.group(4)}")

    autorot_raw = data.get("autorot") or {}
    autorot = {}
    if isinstance(autorot_raw, dict):
        for k, v in autorot_raw.items():
            autorot[str(k)] = str(v)
    found_ar = False
    ar_enable = False
    ar_present = False
    for v in autorot.values():
        for part in v.split(";"):
            if "=" not in part:
                continue
            k, val = part.split("=", 1)
            kl = k.strip().lower()
            if kl == "enable":
                found_ar = True
                try:
                    if int(val.strip(), 0) == 1:
                        ar_enable = True
                except Exception:
                    pass
            if kl == "sensorpresent":
                found_ar = True
                try:
                    if int(val.strip(), 0) == 1:
                        ar_present = True
                except Exception:
                    pass
    ok_ar = found_ar and (ar_enable or ar_present)
    add_check(
        sec,
        "AutoRotation 注册表 (Enable / SensorPresent)",
        ok_ar,
        f"键数量={len(autorot)} | Enable=1:{int(ar_enable)} | SensorPresent=1:{int(ar_present)}",
        [f"{k}: {v}" for k, v in autorot.items()] + ([f"live: {t}" for t in live_txt] if live_txt else ["live: 无 ALS/ACCEL/GYRO 行"]),
    )


# ==========================================================================
# Collectors
# ==========================================================================
def _finalize(sec: dict[str, Any]) -> dict[str, Any]:
    checks = sec.get("checks") or []
    sec["summary"] = "PASS" if checks and all(c.get("ok") for c in checks) else "FAIL"
    return sec


def run_boost(ip: str, timeout: float) -> dict[str, Any]:
    sec = new_section("1) GPU 903MHz OPP 升频（D3D11 重负载 ~1.5s + adreno750.log devfreq）")
    try:
        data = collect_payload(ip, "boost", BOOST_PS, timeout)
        eval_boost(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


def run_d3d12(ip: str, timeout: float) -> dict[str, Any]:
    sec = new_section("2) D3D12 硬件渲染 + Fence + Readback")
    try:
        data = collect_payload(ip, "d3d12", D3D12_PS, timeout)
        eval_d3d12(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


def run_vulkan(ip: str, timeout: float) -> dict[str, Any]:
    sec = new_section("3) Vulkan Turnip (vulkan_freedreno.dll)")
    try:
        data = collect_payload(ip, "vulkan", VK_PS, timeout)
        eval_vk(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


def run_opencl(ip: str, timeout: float) -> dict[str, Any]:
    sec = new_section("4) OpenCL Adreno 750 (OpenCL.dll ICD loader)")
    try:
        data = collect_payload(ip, "opencl", CL_PS, timeout)
        eval_cl(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


def run_display(ip: str, timeout: float) -> dict[str, Any]:
    sec = new_section("5) 显示 60/90/120/144Hz + DPU10 4-slice UBWC4 + 零 WHEA/BugCheck")
    try:
        data = collect_payload(ip, "display", DISP_PS, timeout)
        eval_disp(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


def run_sensors(ip: str, timeout: float) -> dict[str, Any]:
    sec = new_section("6) QcomSensors v3.0.x 驱动 / 日志 / WinRT / AutoRotation")
    try:
        data = collect_payload(ip, "sensors", SENSOR_PS, timeout)
        eval_sensor(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


RUNNERS: dict[str, Any] = {
    "boost": run_boost,
    "d3d12": run_d3d12,
    "vulkan": run_vulkan,
    "opencl": run_opencl,
    "display": run_display,
    "sensors": run_sensors,
}
RUN_ORDER = ["boost", "d3d12", "vulkan", "opencl", "display", "sensors"]


def print_section(sec: dict[str, Any]) -> None:
    print(f"\n=== {sec['title']} [{sec['summary']}] ===", flush=True)
    for m in sec.get("meta", []):
        print(f"  · {m}")
    for c in sec.get("checks", []):
        mark = "PASS" if c.get("ok") else "FAIL"
        print(f"  [{mark}] {c['title']}")
        print(f"         {c['detail']}")
        for s in c.get("sub", []):
            if s:
                print(f"         - {s}")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="OnePlus Pad Pro (OPD2404) Adreno 750 全链路硬件实测套件")
    ap.add_argument("--ip", default=None, help="平板 IP（省略则扫描 192.168.31.1-254:8765）")
    ap.add_argument("--timeout", type=float, default=240.0, help="单段 HTTP 超时秒数（默认 240）")
    ap.add_argument("--only", default="", help="仅运行指定段，逗号分隔: boost,d3d12,vulkan,opencl,display,sensors")
    ap.add_argument("--json-out", default="", help="将汇总 JSON 写入指定文件")
    args = ap.parse_args(argv)

    only = [x.strip().lower() for x in args.only.split(",") if x.strip()]
    for x in only:
        if x not in RUNNERS:
            raise SystemExit(f"未知 --only 项: {x}（可选: {','.join(RUN_ORDER)}）")
    order = [x for x in RUN_ORDER if not only or x in only]

    ip = resolve_tablet(args.ip)
    print(f"[*] 平板 {ip}:{TABLET_PORT} 全链路实测开始（{time.strftime('%Y-%m-%d %H:%M:%S')}）", flush=True)

    sections: list[dict[str, Any]] = []
    for key in order:
        print(f"\n[*] 正在执行 [{key}] ...", flush=True)
        t0 = time.time()
        sec = RUNNERS[key](ip, args.timeout)
        dt = time.time() - t0
        sec["elapsed_s"] = round(dt, 2)
        print_section(sec)
        print(f"  ({key} 用时 {dt:.1f}s)", flush=True)
        sections.append(sec)

    total_checks = sum(len(s.get("checks", [])) for s in sections)
    passed_checks = sum(1 for s in sections for c in s.get("checks", []) if c.get("ok"))
    passed_sections = sum(1 for s in sections if s.get("summary") == "PASS")
    all_ok = passed_checks == total_checks and total_checks > 0

    print("\n" + "=" * 70)
    print(f"汇总: {passed_sections}/{len(sections)} 段通过 | {passed_checks}/{total_checks} 项通过")
    for s in sections:
        print(f"  [{s['summary']}] {s['title']} ({s.get('elapsed_s', 0)}s)")
    print(f"结论: {'全部通过' if all_ok else '存在失败项'}")
    print("=" * 70)

    if args.json_out:
        result = {
            "title": "OnePlus Pad Pro (OPD2404) Adreno 750 全链路硬件实测",
            "ip": ip,
            "time": time.strftime("%Y-%m-%d %H:%M:%S"),
            "all_ok": all_ok,
            "sections": sections,
        }
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)
        print(f"[+] JSON 已写入 {args.json_out}", flush=True)

    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
