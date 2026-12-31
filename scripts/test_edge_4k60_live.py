#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
test_edge_4k60_live.py - Microsoft Edge GPU / hardware video decode inspection
+ real 4K60 (3840x2160) D3D11 VideoProcessor zero-copy stress + CPU% benchmark
+ optional reversible Edge/Chrome GPU tuning for the OnePlus Pad Pro (caihong).

Python 3 stdlib only. Talks to the tablet's 8765 HTTP PowerShell runner
(POST http://<ip>:8765/run, X-Tok: c41h0ng, forced ProxyHandler({}) so system
proxies never interfere; falls back to / for older listeners).

Sections:
  1. Edge & Media Foundation GPU / hardware decode inspection:
       - locate msedge.exe (App Paths registry + standard install paths)
       - Edge/Chrome hardware acceleration & media policies
         (HardwareAccelerationModeEnabled, VideoCaptureAllowed, ...)
       - Installed Store media extensions (AV1VideoExtension, VP9VideoExtensions,
         HEVCVideoExtension, WebMediaExtensions) via Appx + WindowsApps fallback
       - Edge Local State hardware-acceleration flags (read-only)
       - safe isolated headless Edge probe (fresh temp --user-data-dir,
         bounded 15 s per process, no user profile touched):
           * --dump-dom edge://gpu (Video Decode: Hardware accelerated,
             Direct3D 11, Adreno 750, GPU0 vendor/device)
           * --dump-dom data: HTML probe (WebGL renderer/vendor, MSE codec
             support, navigator.mediaCapabilities 4K60 powerEfficient flags)
           * chrome_debug.log / --log-file GPU init lines
       - Media Foundation D3D11VA MFT file + COM/Transform registration and
         Adreno D3D11 zero-copy env read-only check
  2. Real 4K60 D3D11 VideoProcessorBlt stress (60 frames each):
       - NV12 3840x2160 -> BGRA 3840x2160 (SDR 4K60 YouTube/Bilibili)
       - P010 3840x2160 (BT.2020 PQ) -> R10G10B10A2_UNORM 3840x2160 (HDR10 4K60)
       - GPU completion-synced E2E timing (VideoProcessorBlt x N + Flush +
         CopyResource to staging + Map) -> real FPS / ms/frame
       - process + system CPU% via GetSystemTimes / TotalProcessorTime delta,
         confirming GPU offload keeps CPU low
       - D3D11 adapter detection (DXGI_ADAPTER_DESC: Adreno 750) + decoder
         profile NV12/P010 format caps + ID3D11VideoContext1 color space path
       - verifies 0 new error lines in both C:\\Users\\Public\\adreno_d3d11_umd.log
         and C:\\Users\\Public\\winsheng_iris.log
  3. Optional --tune-edge / --revert-edge modes:
       - --tune-edge applies HardwareAccelerationModeEnabled=1 (Edge, and Chrome
         only when Chrome is installed / policy key exists) with a JSON backup
         in C:\\Users\\Public\\caihong_edge_4k60_tune_backup.json and creates a
         dedicated public-desktop shortcut "Edge-4K60-GPU.lnk" carrying safe GPU
         flags; never modifies existing shortcuts, user profiles or browser data.
         Then runs the full live inspection + 4K60 stress.
       - --revert-edge restores the original policy values / removes values or
         keys we created and deletes only our dedicated shortcut.
  4. --self-test:
       - validates record parsers, edge://gpu DOM parser, probe parser, log
         scanners, scorecard evaluators (happy + degraded payloads), tune
         evaluator, endpoint/header/proxy invariants and inline C# / PowerShell
         brace balance + ASCII safety, completely offline (no network).

Usage:
  python3 scripts/test_edge_4k60_live.py --ip 192.168.31.8
  python3 scripts/test_edge_4k60_live.py --ip 192.168.31.8 --frames 60 --verbose
  python3 scripts/test_edge_4k60_live.py --ip 192.168.31.8 --tune-edge
  python3 scripts/test_edge_4k60_live.py --ip 192.168.31.8 --revert-edge
  python3 scripts/test_edge_4k60_live.py --self-test
"""

from __future__ import annotations

import argparse
import base64
import html
import json
import math
import re
import sys
import time
import urllib.error
import urllib.request
from typing import Any

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
RUN_PATH = "/run"
FALLBACK_PATH = "/"
DEFAULT_IP = "192.168.31.8"
REQUEST_TIMEOUT = 240.0

PAYLOAD_MARKER = "__EDGE4K_B64__"
PAYLOAD_END = "__EDGE4K_END__"
PAYLOAD_MARKER_RE = re.compile(
    re.escape(PAYLOAD_MARKER) + r"([A-Za-z0-9+/=\s]+?)" + re.escape(PAYLOAD_END)
)

EDGE_PROBE_TIMEOUT_MS = 15000
TARGET_FPS = 60.0
TARGET_MS_PER_FRAME = 1000.0 / 60.0
PROC_CPU_PASS_PCT = 25.0
PROC_CPU_FAIL_PCT = 50.0
SYS_CPU_PASS_PCT = 75.0
SYS_CPU_FAIL_PCT = 90.0

SDR_CASE = "NV12_3840x2160_to_BGRA_3840x2160"
HDR_CASE = "P010_3840x2160_to_R10G10B10A2_3840x2160"

UMD_LOG_WIN = r"C:\Users\Public\adreno_d3d11_umd.log"
IRIS_LOG_WIN = r"C:\Users\Public\winsheng_iris.log"
BACKUP_PATH_WIN = r"C:\Users\Public\caihong_edge_4k60_tune_backup.json"

UMD_ERROR_PATTERN = (
    r"\b(error|failed|fail|fatal|exception|timeout|rejected)\b|"
    r"device removed|device lost|VK_ERROR_|DXGI_ERROR_"
)
IRIS_ERROR_PATTERN = (
    r"\b(fail|failed|error|timeout|rejected|no answer|MMIO map failed|alloc failed)\b"
)
UMD_KEY_PATTERN = r"d3d11video|ZERO-COPY|a740-d11|CreateDevice|OpenAdapter|VideoProcessor|IRIS"
IRIS_KEY_PATTERN = (
    r"IRIS_OPEN|IRIS_ZC|IRIS_FW:|IRIS_PM:|IRIS_CORE_INIT|IRIS_HFI_INIT|IRIS_CORE_DEINIT|"
    r"IRIS_POWER|IRIS_PAS|IRIS_FW_LOAD|IRIS_ENC|IRIS_DECODE|IRIS_CLOSE|IRIS_SESSION"
)


# ==========================================================================
# HTTP helpers (forced ProxyHandler({}) so system proxies never interfere)
# ==========================================================================
def _opener() -> urllib.request.OpenerDirector:
    return urllib.request.build_opener(urllib.request.ProxyHandler({}))


def endpoint_url(ip: str, path: str = RUN_PATH) -> str:
    return f"http://{ip}:{TABLET_PORT}{path}"


def build_headers() -> dict[str, str]:
    return {
        "X-Tok": API_TOKEN,
        "Content-Type": "text/plain; charset=utf-8",
        "Connection": "close",
    }


def _post_path(ip: str, path: str, ps_script: str, timeout: float) -> str:
    req = urllib.request.Request(
        endpoint_url(ip, path),
        data=ps_script.encode("utf-8"),
        method="POST",
        headers=build_headers(),
    )
    with _opener().open(req, timeout=timeout) as resp:
        return resp.read().decode("utf-8", errors="replace")


def tablet_post(ip: str, ps_script: str, timeout: float = REQUEST_TIMEOUT) -> str:
    """Try POST /run first; fall back to / for older image servers."""
    paths = [RUN_PATH, FALLBACK_PATH]
    last_err: Exception | None = None
    for path in paths:
        try:
            raw = _post_path(ip, path, ps_script, timeout)
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code in (404, 405, 501):
                continue
            raise
        if PAYLOAD_MARKER not in raw and path == RUN_PATH:
            last_err = RuntimeError("no payload marker from /run")
            continue
        if PAYLOAD_MARKER in raw:
            return raw
    if last_err is not None:
        raise last_err
    raise RuntimeError("no payload marker in HTTP response")


def collect_payload(ip: str, name: str, ps_script: str, timeout: float) -> dict[str, Any]:
    raw = tablet_post(ip, ps_script, timeout=timeout)
    m = PAYLOAD_MARKER_RE.search(raw)
    if not m:
        snippet = raw.strip().replace("\r", " ").replace("\n", " | ")[:600]
        raise RuntimeError(f"{name} returned unparseable response: {snippet}")
    b64 = re.sub(r"\s+", "", m.group(1))
    data = json.loads(base64.b64decode(b64).decode("utf-8"))
    if not isinstance(data, dict):
        raise RuntimeError(f"{name} returned non-dict JSON")
    return data


# ==========================================================================
# Inline C# (C# 5 syntax, Windows PowerShell 5.1 Add-Type compatible)
# ==========================================================================
EDGE4K_CS = r'''
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;

public static class Edge4kLiveV1
{
    // ---------------- Win32 / D3D11 P/Invoke ----------------
    [DllImport("d3d11.dll")]
    static extern int D3D11CreateDevice(IntPtr pAdapter, int DriverType, IntPtr Software, uint Flags,
        IntPtr pFeatureLevels, uint FeatureLevels, uint SDKVersion,
        out IntPtr ppDevice, out int pFeatureLevel, out IntPtr ppImmediateContext);

    [StructLayout(LayoutKind.Sequential)]
    struct FileTime { public uint Low; public uint High; }

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetSystemTimes(out FileTime lpIdleTime, out FileTime lpKernelTime, out FileTime lpUserTime);

    // ---------------- D3D11 structs ----------------
    [StructLayout(LayoutKind.Sequential)]
    struct D3d11SampleDesc { public uint Count; public uint Quality; }

    [StructLayout(LayoutKind.Sequential)]
    struct D3d11Texture2DDesc
    {
        public uint Width; public uint Height; public uint MipLevels; public uint ArraySize; public uint Format;
        public D3d11SampleDesc SampleDesc; public uint Usage; public uint BindFlags; public uint CPUAccessFlags; public uint MiscFlags;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct D3d11Rational { public uint Numerator; public uint Denominator; }

    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VpContentDesc
    {
        public uint InputFrameFormat; public D3d11Rational InputRate; public uint InputWidth; public uint InputHeight;
        public D3d11Rational OutputRate; public uint OutputWidth; public uint OutputHeight; public uint Usage;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VpInputViewDesc
    {
        public uint FourCC; public uint ViewDimension; public uint MipSlice; public uint ArraySlice;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VpOutputViewDesc
    {
        public uint ViewDimension; public uint MipSlice;
    }

    // Exact D3D11_VIDEO_PROCESSOR_STREAM layout (d3d11.h):
    // BOOL Enable; UINT OutputIndex; UINT InputFrameOrField; UINT PastFrames; UINT FutureFrames;
    // ID3D11VideoProcessorInputView** ppPastSurfaces;
    // ID3D11VideoProcessorInputView*  pInputSurface;
    // ID3D11VideoProcessorInputView** ppFutureSurfaces;
    // ID3D11VideoProcessorInputView** ppPastSurfacesRight;
    // ID3D11VideoProcessorInputView*  pInputSurfaceRight;
    // ID3D11VideoProcessorInputView** ppFutureSurfacesRight;
    // x64 = 72 bytes, x86 = 44 bytes; pInputSurface is at offset 32 (x64) / 24 (x86).
    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VpStream
    {
        public int Enable;
        public uint OutputIndex;
        public uint InputFrameOrField;
        public uint PastFrames;
        public uint FutureFrames;
        public IntPtr ppPastSurfaces;
        public IntPtr pInputSurface;
        public IntPtr ppFutureSurfaces;
        public IntPtr ppPastSurfacesRight;
        public IntPtr pInputSurfaceRight;
        public IntPtr ppFutureSurfacesRight;
    }

    // ---------------- COM vtable delegates ----------------
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int ReleaseFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int QiFn(IntPtr self, ref Guid iid, out IntPtr ppv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate uint U32RetFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateTexture2DFn(IntPtr self, IntPtr pDesc, IntPtr pInit, out IntPtr ppTex);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int MapFn(IntPtr self, IntPtr res, uint sub, int mapType, uint flags, IntPtr pMapped);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void UnmapFn(IntPtr self, IntPtr res, uint sub);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void CopyResourceFn(IntPtr self, IntPtr dst, IntPtr src);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void FlushFn(IntPtr self);

    // IDXGIDevice / IDXGIAdapter
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetAdapterFn(IntPtr self, out IntPtr ppAdapter);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetDescFn(IntPtr self, IntPtr pDesc);

    // ID3D11VideoDevice
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoProcessorFn(IntPtr self, IntPtr pEnum, uint rateIdx, out IntPtr ppVp);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoProcessorEnumeratorFn(IntPtr self, IntPtr pDesc, out IntPtr ppEnum);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoProcessorInputViewFn(IntPtr self, IntPtr res, IntPtr pEnum, IntPtr pDesc, out IntPtr ppView);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoProcessorOutputViewFn(IntPtr self, IntPtr res, IntPtr pEnum, IntPtr pDesc, out IntPtr ppView);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate uint GetProfileCountFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetProfileFn(IntPtr self, uint idx, out Guid g);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CheckFmtFn(IntPtr self, ref Guid g, uint fmt, out int supported);

    // ID3D11VideoContext
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetStreamColorSpaceFn(IntPtr self, IntPtr vp, uint streamIdx, IntPtr pCs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetOutputColorSpaceFn(IntPtr self, IntPtr vp, IntPtr pCs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int VideoProcessorBltFn(IntPtr self, IntPtr vp, IntPtr outView, uint outFrame, uint streamCount, IntPtr pStreams);

    // ID3D11VideoContext1 (slots 70 / 74 after ID3D11VideoContext's 58 methods)
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetCs1Fn(IntPtr self, IntPtr vp, int colorSpace);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetStreamCs1Fn(IntPtr self, IntPtr vp, uint streamIdx, int colorSpace);

    // ---------------- helpers ----------------
    static string F(double v) { return v.ToString("0.00", CultureInfo.InvariantCulture); }
    static string Hex(int v) { return "0x" + ((uint)v).ToString("X8"); }
    static string Clean(string s)
    {
        if (s == null) return "";
        s = s.Replace('|', '/').Replace('\r', ' ').Replace('\n', ' ');
        if (s.Length > 600) s = s.Substring(0, 600);
        return s;
    }
    static string Rec(string tag, string[] kv)
    {
        StringBuilder sb = new StringBuilder(tag);
        for (int i = 0; i < kv.Length; i++) sb.Append('|').Append(kv[i]);
        return sb.ToString();
    }
    static T Vfn<T>(IntPtr obj, int slot) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }
    static void Rel(IntPtr p) { if (p != IntPtr.Zero) Vfn<ReleaseFn>(p, 2)(p); }
    static IntPtr AllocStruct(object s)
    {
        int sz = Marshal.SizeOf(s);
        IntPtr p = Marshal.AllocHGlobal(sz);
        for (int i = 0; i < sz; i++) Marshal.WriteByte(p, i, 0);
        Marshal.StructureToPtr(s, p, false);
        return p;
    }
    static IntPtr AllocU32(uint v)
    {
        IntPtr p = Marshal.AllocHGlobal(4);
        Marshal.WriteInt32(p, (int)v);
        return p;
    }
    static D3d11Texture2DDesc MakeTexDesc(uint w, uint h, uint fmt, uint bind, uint usage, uint cpu)
    {
        D3d11Texture2DDesc d = new D3d11Texture2DDesc();
        d.Width = w; d.Height = h; d.MipLevels = 1U; d.ArraySize = 1U; d.Format = fmt;
        d.SampleDesc.Count = 1U; d.SampleDesc.Quality = 0U;
        d.Usage = usage; d.BindFlags = bind; d.CPUAccessFlags = cpu; d.MiscFlags = 0U;
        return d;
    }
    static long FtToLong(FileTime ft)
    {
        return ((long)ft.High << 32) | (long)ft.Low;
    }
    static long CountNonZeroPtr(IntPtr p, int len, int step, out string headHex)
    {
        headHex = "";
        if (p == IntPtr.Zero || len <= 0) return 0;
        byte[] buf = new byte[len];
        Marshal.Copy(p, buf, 0, len);
        StringBuilder hb = new StringBuilder();
        int hlim = Math.Min(buf.Length, 12);
        for (int i = 0; i < hlim; i++) hb.Append(buf[i].ToString("x2"));
        headHex = hb.ToString();
        long nz = 0;
        if (step < 1) step = 1;
        for (int i = 0; i < buf.Length; i += step) if (buf[i] != 0) nz++;
        return nz;
    }
    static int CreateDevWithFlags(uint flags, out IntPtr dev, out IntPtr ctx, out int outFl)
    {
        dev = IntPtr.Zero; ctx = IntPtr.Zero; outFl = 0;
        int[] fls = new int[] { 0xb000, 0xa100, 0xa000, 0x9300 };
        IntPtr pFl = Marshal.AllocHGlobal(4 * fls.Length);
        for (int i = 0; i < fls.Length; i++) Marshal.WriteInt32(pFl, i * 4, fls[i]);
        int hr = D3D11CreateDevice(IntPtr.Zero, 1, IntPtr.Zero, flags, pFl, (uint)fls.Length, 7U, out dev, out outFl, out ctx);
        Marshal.FreeHGlobal(pFl);
        if (hr < 0 || dev == IntPtr.Zero || ctx == IntPtr.Zero)
        {
            if (ctx != IntPtr.Zero) Rel(ctx);
            if (dev != IntPtr.Zero) Rel(dev);
            dev = IntPtr.Zero; ctx = IntPtr.Zero; outFl = 0;
        }
        return hr;
    }

    // ---------------- 1. D3D11 adapter + decoder profile caps ----------------
    public static string ProbeCaps()
    {
        string lastNotes = "no_attempt";
        for (int attempt = 0; attempt < 2; attempt++)
        {
            uint flags = (attempt == 0) ? 0U : 0x800U;
            IntPtr dev = IntPtr.Zero, ctx = IntPtr.Zero;
            StringBuilder nt = new StringBuilder();
            nt.Append("flags=").Append(Hex((int)flags));
            try
            {
                int outFl = 0;
                int hr = CreateDevWithFlags(flags, out dev, out ctx, out outFl);
                nt.Append(";dev_hr=").Append(Hex(hr)).Append(";fl=").Append(Hex(outFl)).Append(";ptr=").Append(IntPtr.Size);
                if (hr < 0 || dev == IntPtr.Zero || ctx == IntPtr.Zero)
                {
                    lastNotes = nt.ToString();
                    continue;
                }

                string adapter = "";
                string vendor = "";
                string device = "";
                string vramMb = "";
                string sharedMb = "";
                try
                {
                    Guid iidDxgiDev = new Guid("54ec77fa-1377-44e6-8c32-88fd5f44c84c");
                    IntPtr dxgiDev = IntPtr.Zero;
                    int hrQ = Vfn<QiFn>(dev, 0)(dev, ref iidDxgiDev, out dxgiDev);
                    if (hrQ >= 0 && dxgiDev != IntPtr.Zero)
                    {
                        IntPtr adapterPtr = IntPtr.Zero;
                        int hrA = Vfn<GetAdapterFn>(dxgiDev, 7)(dxgiDev, out adapterPtr);
                        if (hrA >= 0 && adapterPtr != IntPtr.Zero)
                        {
                            IntPtr desc = Marshal.AllocHGlobal(512);
                            for (int i = 0; i < 512; i++) Marshal.WriteByte(desc, i, 0);
                            int hrD = Vfn<GetDescFn>(adapterPtr, 8)(adapterPtr, desc);
                            if (hrD >= 0)
                            {
                                adapter = Marshal.PtrToStringUni(desc);
                                vendor = "0x" + ((uint)Marshal.ReadInt32(desc, 256)).ToString("X4");
                                device = "0x" + ((uint)Marshal.ReadInt32(desc, 260)).ToString("X4");
                                long dm, shared;
                                if (IntPtr.Size == 8)
                                {
                                    dm = Marshal.ReadIntPtr(desc, 272).ToInt64();
                                    shared = Marshal.ReadIntPtr(desc, 288).ToInt64();
                                }
                                else
                                {
                                    dm = (long)Marshal.ReadInt32(desc, 272);
                                    shared = (long)Marshal.ReadInt32(desc, 280);
                                }
                                vramMb = (dm / (1024L * 1024L)).ToString();
                                sharedMb = (shared / (1024L * 1024L)).ToString();
                            }
                            Marshal.FreeHGlobal(desc);
                            Rel(adapterPtr);
                        }
                        Rel(dxgiDev);
                    }
                    nt.Append(";adapter=").Append(Clean(adapter)).Append(";vendor=").Append(vendor).Append(";device=").Append(device)
                      .Append(";vram_mb=").Append(vramMb).Append(";shared_mb=").Append(sharedMb);
                }
                catch (Exception ex)
                {
                    nt.Append(";adapter_exc=").Append(Clean(ex.GetType().Name + ":" + ex.Message));
                }

                Guid iidVd = new Guid("10ec4d5b-975a-4689-b9e4-d0aac30fe333");
                Guid iidVc = new Guid("61f21c45-3c0e-4a74-9cea-67100d9ad5e4");
                IntPtr vd = IntPtr.Zero, vc = IntPtr.Zero;
                int hrVd = Vfn<QiFn>(dev, 0)(dev, ref iidVd, out vd);
                int hrVc = Vfn<QiFn>(ctx, 0)(ctx, ref iidVc, out vc);
                uint profCount = 0U;
                int nv12 = 0, p010 = 0;
                string vc1Hex = "";
                StringBuilder pf = new StringBuilder();
                try
                {
                    if (hrVd >= 0 && vd != IntPtr.Zero)
                    {
                        profCount = Vfn<GetProfileCountFn>(vd, 11)(vd);
                        uint lim = profCount < 16U ? profCount : 16U;
                        for (uint i = 0; i < lim; i++)
                        {
                            Guid g = Guid.Empty;
                            int h = Vfn<GetProfileFn>(vd, 12)(vd, i, out g);
                            if (h < 0) continue;
                            Guid g1 = g, g2 = g;
                            int s1 = 0, s2 = 0;
                            Vfn<CheckFmtFn>(vd, 13)(vd, ref g1, 103U, out s1);
                            Vfn<CheckFmtFn>(vd, 13)(vd, ref g2, 104U, out s2);
                            if (s1 != 0) nv12++;
                            if (s2 != 0) p010++;
                            pf.Append(i).Append(':').Append(s1).Append('/').Append(s2).Append(',');
                        }
                    }
                    if (hrVc >= 0 && vc != IntPtr.Zero)
                    {
                        Guid iidVc1 = new Guid("a7f026da-a5f8-4487-a564-15e34357651e");
                        IntPtr vc1 = IntPtr.Zero;
                        int hrVc1 = Vfn<QiFn>(vc, 0)(vc, ref iidVc1, out vc1);
                        vc1Hex = Hex(hrVc1);
                        if (vc1 != IntPtr.Zero) Rel(vc1);
                    }
                }
                finally
                {
                    if (vc != IntPtr.Zero) Rel(vc);
                    if (vd != IntPtr.Zero) Rel(vd);
                }
                nt.Append(";vd=").Append(Hex(hrVd)).Append(";vc=").Append(Hex(hrVc)).Append(";vc1=").Append(vc1Hex)
                  .Append(";profiles=").Append(profCount).Append(";nv12_profiles=").Append(nv12).Append(";p010_profiles=").Append(p010)
                  .Append(";pf=").Append(pf.ToString().TrimEnd(','));
                bool ok = (hrVd >= 0 && hrVc >= 0 && profCount > 0U);
                if (ok) return Rec("CAPS", new string[] { "status=OK", "notes=" + nt.ToString() });
                lastNotes = nt.ToString();
            }
            catch (Exception ex)
            {
                lastNotes = nt.ToString() + ";exc=" + Clean(ex.GetType().Name + ":" + ex.Message);
            }
            finally
            {
                if (ctx != IntPtr.Zero) Rel(ctx);
                if (dev != IntPtr.Zero) Rel(dev);
            }
        }
        return Rec("CAPS", new string[] { "status=FAIL", "notes=" + Clean(lastNotes) });
    }

    // ---------------- 2. 4K60 VideoProcessorBlt stress ----------------
    static string FailVp60(string caseName, string modeName, int frames, string note)
    {
        return Rec("VP60", new string[] {
            "case=" + caseName, "mode=" + modeName, "width=3840", "height=2160",
            "frames=" + frames, "blt_ok=0", "blt_fail=0", "first_hr=0x00000000", "map_hr=0x00000000",
            "nz=0", "head=", "submit_ms=0.00", "submit_fps=0.00", "e2e_ms=0.00", "e2e_fps=0.00",
            "ms_per_frame=0.00", "proc_cpu_ms=0.00", "proc_cpu_pct=0.00", "proc_cpu_cores=0.00",
            "sys_cpu_ms=0.00", "sys_cpu_pct=0.00", "cores=0", "cs_mode=none", "cs_in=0", "cs_out=0",
            "status=FAIL", "notes=" + Clean(note)
        });
    }

    static string Vp4k60One(IntPtr dev, IntPtr ctx, IntPtr vd, IntPtr vc, string caseName, string modeName,
        uint inFmt, uint outFmt, int dxgiInCs, int dxgiOutCs, int frames)
    {
        StringBuilder nt = new StringBuilder();
        IntPtr cdPtr = IntPtr.Zero, inDescPtr = IntPtr.Zero, outDescPtr = IntPtr.Zero;
        IntPtr ivdPtr = IntPtr.Zero, ovdPtr = IntPtr.Zero, streamPtr = IntPtr.Zero, stgDescPtr = IntPtr.Zero;
        IntPtr vpEnum = IntPtr.Zero, vp = IntPtr.Zero, inTex = IntPtr.Zero, outTex = IntPtr.Zero, stgTex = IntPtr.Zero;
        IntPtr inView = IntPtr.Zero, outView = IntPtr.Zero, vc1 = IntPtr.Zero;
        try
        {
            uint W = 3840U, H = 2160U;
            D3d11VpContentDesc cd = new D3d11VpContentDesc();
            cd.InputFrameFormat = 0U;
            cd.InputRate.Numerator = 60U; cd.InputRate.Denominator = 1U;
            cd.InputWidth = W; cd.InputHeight = H;
            cd.OutputRate.Numerator = 60U; cd.OutputRate.Denominator = 1U;
            cd.OutputWidth = W; cd.OutputHeight = H;
            cd.Usage = 0U;
            cdPtr = AllocStruct(cd);
            int hr = Vfn<CreateVideoProcessorEnumeratorFn>(vd, 10)(vd, cdPtr, out vpEnum);
            nt.Append("enum=").Append(Hex(hr));
            if (hr < 0 || vpEnum == IntPtr.Zero) return FailVp60(caseName, modeName, frames, nt.ToString());
            hr = Vfn<CreateVideoProcessorFn>(vd, 4)(vd, vpEnum, 0U, out vp);
            nt.Append(";vp=").Append(Hex(hr));
            if (hr < 0 || vp == IntPtr.Zero) return FailVp60(caseName, modeName, frames, nt.ToString());

            D3d11Texture2DDesc tdi = MakeTexDesc(W, H, inFmt, 0x208U, 0U, 0U);
            inDescPtr = AllocStruct(tdi);
            int hrTi = Vfn<CreateTexture2DFn>(dev, 5)(dev, inDescPtr, IntPtr.Zero, out inTex);
            if (hrTi < 0)
            {
                tdi.BindFlags = 0x200U; Marshal.StructureToPtr(tdi, inDescPtr, false);
                hrTi = Vfn<CreateTexture2DFn>(dev, 5)(dev, inDescPtr, IntPtr.Zero, out inTex);
            }
            if (hrTi < 0)
            {
                tdi.BindFlags = 0U; Marshal.StructureToPtr(tdi, inDescPtr, false);
                hrTi = Vfn<CreateTexture2DFn>(dev, 5)(dev, inDescPtr, IntPtr.Zero, out inTex);
            }
            nt.Append(";in_tex=").Append(Hex(hrTi));
            if (hrTi < 0 || inTex == IntPtr.Zero) return FailVp60(caseName, modeName, frames, nt.ToString());

            D3d11Texture2DDesc tdo = MakeTexDesc(W, H, outFmt, 0x28U, 0U, 0U);
            outDescPtr = AllocStruct(tdo);
            int hrTo = Vfn<CreateTexture2DFn>(dev, 5)(dev, outDescPtr, IntPtr.Zero, out outTex);
            if (hrTo < 0)
            {
                tdo.BindFlags = 0x20U; Marshal.StructureToPtr(tdo, outDescPtr, false);
                hrTo = Vfn<CreateTexture2DFn>(dev, 5)(dev, outDescPtr, IntPtr.Zero, out outTex);
            }
            if (hrTo < 0)
            {
                tdo.BindFlags = 0U; Marshal.StructureToPtr(tdo, outDescPtr, false);
                hrTo = Vfn<CreateTexture2DFn>(dev, 5)(dev, outDescPtr, IntPtr.Zero, out outTex);
            }
            nt.Append(";out_tex=").Append(Hex(hrTo));
            if (hrTo < 0 || outTex == IntPtr.Zero) return FailVp60(caseName, modeName, frames, nt.ToString());

            D3d11VpInputViewDesc ivd = new D3d11VpInputViewDesc();
            ivd.FourCC = 0U; ivd.ViewDimension = 1U; ivd.MipSlice = 0U; ivd.ArraySlice = 0U;
            ivdPtr = AllocStruct(ivd);
            int hrIv = Vfn<CreateVideoProcessorInputViewFn>(vd, 8)(vd, inTex, vpEnum, ivdPtr, out inView);
            D3d11VpOutputViewDesc ovd = new D3d11VpOutputViewDesc();
            ovd.ViewDimension = 1U; ovd.MipSlice = 0U;
            ovdPtr = AllocStruct(ovd);
            int hrOv = Vfn<CreateVideoProcessorOutputViewFn>(vd, 9)(vd, outTex, vpEnum, ovdPtr, out outView);
            nt.Append(";in_view=").Append(Hex(hrIv)).Append(";out_view=").Append(Hex(hrOv));
            if (hrIv < 0 || hrOv < 0 || inView == IntPtr.Zero || outView == IntPtr.Zero)
                return FailVp60(caseName, modeName, frames, nt.ToString());

            // Color space: prefer ID3D11VideoContext1 DXGI color space (BT.2020 PQ aware),
            // fall back to legacy ID3D11VideoContext color space struct when QI fails.
            string csMode = "legacy";
            Guid iidVc1 = new Guid("a7f026da-a5f8-4487-a564-15e34357651e");
            int hrVc1 = Vfn<QiFn>(vc, 0)(vc, ref iidVc1, out vc1);
            nt.Append(";vc1=").Append(Hex(hrVc1));
            if (hrVc1 >= 0 && vc1 != IntPtr.Zero)
            {
                csMode = "ctx1";
                Vfn<SetCs1Fn>(vc1, 70)(vc1, vp, dxgiOutCs);
                Vfn<SetStreamCs1Fn>(vc1, 74)(vc1, vp, 0U, dxgiInCs);
            }
            else
            {
                IntPtr inCsPtr = AllocU32(0x14U);
                IntPtr outCsPtr = AllocU32(0x00U);
                Vfn<SetStreamColorSpaceFn>(vc, 28)(vc, vp, 0U, inCsPtr);
                Vfn<SetOutputColorSpaceFn>(vc, 15)(vc, vp, outCsPtr);
                Marshal.FreeHGlobal(inCsPtr);
                Marshal.FreeHGlobal(outCsPtr);
            }

            D3d11VpStream st = new D3d11VpStream();
            st.Enable = 1;
            st.OutputIndex = 0U;
            st.InputFrameOrField = 0U;
            st.PastFrames = 0U;
            st.FutureFrames = 0U;
            st.pInputSurface = inView;
            streamPtr = AllocStruct(st);

            D3d11Texture2DDesc stg = MakeTexDesc(W, H, outFmt, 0U, 3U, 0x20000U);
            stgDescPtr = AllocStruct(stg);
            int hrStg = Vfn<CreateTexture2DFn>(dev, 5)(dev, stgDescPtr, IntPtr.Zero, out stgTex);
            nt.Append(";stg_tex=").Append(Hex(hrStg));
            if (hrStg < 0 || stgTex == IntPtr.Zero) return FailVp60(caseName, modeName, frames, nt.ToString());

            double procCpu0 = 0.0;
            try { procCpu0 = Process.GetCurrentProcess().TotalProcessorTime.TotalMilliseconds; } catch { }
            FileTime si0 = new FileTime(), sk0 = new FileTime(), su0 = new FileTime();
            bool sysOk0 = false;
            try { sysOk0 = GetSystemTimes(out si0, out sk0, out su0); } catch { }

            int bltOk = 0, bltFail = 0, firstHr = 0;
            Stopwatch sw = new Stopwatch();
            sw.Start();
            for (int i = 0; i < frames; i++)
            {
                int hb = Vfn<VideoProcessorBltFn>(vc, 53)(vc, vp, outView, 0U, 1U, streamPtr);
                if (hb >= 0) { bltOk++; }
                else { bltFail++; if (firstHr == 0) firstHr = hb; break; }
            }
            long submitTicks = sw.ElapsedTicks;

            Vfn<FlushFn>(ctx, 111)(ctx);
            Vfn<CopyResourceFn>(ctx, 47)(ctx, stgTex, outTex);
            IntPtr mp = Marshal.AllocHGlobal(32);
            for (int i = 0; i < 32; i++) Marshal.WriteByte(mp, i, 0);
            int hm = Vfn<MapFn>(ctx, 14)(ctx, stgTex, 0U, 1, 0U, mp);
            sw.Stop();
            double e2eMs = sw.Elapsed.TotalMilliseconds;
            double submitMs = (double)submitTicks * 1000.0 / (double)Stopwatch.Frequency;

            double procCpu1 = 0.0;
            try { procCpu1 = Process.GetCurrentProcess().TotalProcessorTime.TotalMilliseconds; } catch { }
            FileTime si1 = new FileTime(), sk1 = new FileTime(), su1 = new FileTime();
            bool sysOk1 = false;
            try { sysOk1 = GetSystemTimes(out si1, out sk1, out su1); } catch { }

            long nz = 0;
            string headHex = "";
            bool readOk = false;
            if (hm >= 0)
            {
                IntPtr pData = Marshal.ReadIntPtr(mp);
                if (pData != IntPtr.Zero)
                {
                    uint rowPitch = (uint)Marshal.ReadInt32(mp, IntPtr.Size);
                    int rows = (int)Math.Min(H, 32U);
                    long cap = (long)rowPitch * rows;
                    if (cap > 262144L) cap = 262144L;
                    int sample = (int)Math.Min(cap, 262144L);
                    int step = 1;
                    nz = CountNonZeroPtr(pData, sample, step, out headHex);
                    readOk = true;
                }
                Vfn<UnmapFn>(ctx, 15)(ctx, stgTex, 0U);
            }
            Marshal.FreeHGlobal(mp);

            double wallMs = e2eMs;
            if (wallMs < 0.001) wallMs = 0.001;
            int cores = Environment.ProcessorCount;
            if (cores < 1) cores = 1;
            double procCpuMs = procCpu1 - procCpu0;
            if (procCpuMs < 0.0) procCpuMs = 0.0;
            double procCpuPct = procCpuMs / wallMs * 100.0 / (double)cores;
            double procCpuCores = procCpuMs / wallMs;

            double sysCpuMs = 0.0, sysCpuPct = 0.0;
            if (sysOk0 && sysOk1)
            {
                long i0 = FtToLong(si0), k0 = FtToLong(sk0), u0 = FtToLong(su0);
                long i1 = FtToLong(si1), k1 = FtToLong(sk1), u1 = FtToLong(su1);
                long dIdle = i1 - i0;
                long dKernel = k1 - k0;
                long dUser = u1 - u0;
                long dTotal = dKernel + dUser;
                long dBusy = dTotal - dIdle;
                if (dTotal > 0) sysCpuPct = (double)dBusy * 100.0 / (double)dTotal;
                if (sysCpuPct < 0.0) sysCpuPct = 0.0;
                if (sysCpuPct > 100.0) sysCpuPct = 100.0;
                sysCpuMs = (double)dBusy / 10000.0;
            }

            double submitFps = submitMs > 0.001 ? (double)bltOk / (submitMs / 1000.0) : 0.0;
            double e2eFps = e2eMs > 0.001 ? (double)bltOk / (e2eMs / 1000.0) : 0.0;
            double msPerFrame = e2eMs / Math.Max(1, frames);
            string status = (bltOk == frames && bltFail == 0 && hm >= 0 && readOk && nz > 0) ? "OK" : "FAIL";
            nt.Append(";blt_ok=").Append(bltOk).Append(";blt_fail=").Append(bltFail).Append(";first_hr=").Append(Hex(firstHr))
              .Append(";map_hr=").Append(Hex(hm)).Append(";nz=").Append(nz).Append(";head=").Append(headHex.Length > 0 ? headHex : "none");
            return Rec("VP60", new string[] {
                "case=" + caseName, "mode=" + modeName, "width=3840", "height=2160",
                "in_fmt=" + inFmt, "out_fmt=" + outFmt, "frames=" + frames,
                "blt_ok=" + bltOk, "blt_fail=" + bltFail, "first_hr=" + Hex(firstHr), "map_hr=" + Hex(hm),
                "nz=" + nz, "head=" + (headHex.Length > 0 ? headHex : "none"),
                "submit_ms=" + F(submitMs), "submit_fps=" + F(submitFps),
                "e2e_ms=" + F(e2eMs), "e2e_fps=" + F(e2eFps), "ms_per_frame=" + F(msPerFrame),
                "proc_cpu_ms=" + F(procCpuMs), "proc_cpu_pct=" + F(procCpuPct), "proc_cpu_cores=" + F(procCpuCores),
                "sys_cpu_ms=" + F(sysCpuMs), "sys_cpu_pct=" + F(sysCpuPct), "cores=" + cores,
                "cs_mode=" + csMode, "cs_in=" + dxgiInCs, "cs_out=" + dxgiOutCs,
                "status=" + status, "notes=" + Clean(nt.ToString())
            });
        }
        catch (Exception ex)
        {
            return FailVp60(caseName, modeName, frames, nt.ToString() + ";exc=" + ex.GetType().Name + ":" + ex.Message);
        }
        finally
        {
            if (vc1 != IntPtr.Zero) Rel(vc1);
            if (outView != IntPtr.Zero) Rel(outView);
            if (inView != IntPtr.Zero) Rel(inView);
            if (stgTex != IntPtr.Zero) Rel(stgTex);
            if (outTex != IntPtr.Zero) Rel(outTex);
            if (inTex != IntPtr.Zero) Rel(inTex);
            if (vp != IntPtr.Zero) Rel(vp);
            if (vpEnum != IntPtr.Zero) Rel(vpEnum);
            if (cdPtr != IntPtr.Zero) Marshal.FreeHGlobal(cdPtr);
            if (inDescPtr != IntPtr.Zero) Marshal.FreeHGlobal(inDescPtr);
            if (outDescPtr != IntPtr.Zero) Marshal.FreeHGlobal(outDescPtr);
            if (ivdPtr != IntPtr.Zero) Marshal.FreeHGlobal(ivdPtr);
            if (ovdPtr != IntPtr.Zero) Marshal.FreeHGlobal(ovdPtr);
            if (streamPtr != IntPtr.Zero) Marshal.FreeHGlobal(streamPtr);
            if (stgDescPtr != IntPtr.Zero) Marshal.FreeHGlobal(stgDescPtr);
        }
    }

    public static string[] Vp4k60All(int frames)
    {
        string failNote = "no_attempt";
        string[] best = null;
        for (int attempt = 0; attempt < 2; attempt++)
        {
            uint flags = (attempt == 0) ? 0U : 0x800U;
            List<string> attemptLines = new List<string>();
            IntPtr dev = IntPtr.Zero, ctx = IntPtr.Zero, vd = IntPtr.Zero, vc = IntPtr.Zero;
            try
            {
                int outFl = 0;
                int hr = CreateDevWithFlags(flags, out dev, out ctx, out outFl);
                if (hr < 0 || dev == IntPtr.Zero || ctx == IntPtr.Zero)
                {
                    failNote = "flags=" + Hex((int)flags) + ";dev_hr=" + Hex(hr);
                    continue;
                }
                Guid iidVd = new Guid("10ec4d5b-975a-4689-b9e4-d0aac30fe333");
                Guid iidVc = new Guid("61f21c45-3c0e-4a74-9cea-67100d9ad5e4");
                int hrVd = Vfn<QiFn>(dev, 0)(dev, ref iidVd, out vd);
                int hrVc = Vfn<QiFn>(ctx, 0)(ctx, ref iidVc, out vc);
                if (hrVd < 0 || hrVc < 0 || vd == IntPtr.Zero || vc == IntPtr.Zero)
                {
                    failNote = "flags=" + Hex((int)flags) + ";qi_vd=" + Hex(hrVd) + ";qi_vc=" + Hex(hrVc);
                    continue;
                }
                try
                {
                    attemptLines.Add(Vp4k60One(dev, ctx, vd, vc, SDR_CASE_NAME, "SDR", 103U, 87U, 8, 0, frames));
                }
                catch (Exception ex)
                {
                    attemptLines.Add(FailVp60(SDR_CASE_NAME, "SDR", frames, "exc=" + ex.GetType().Name + ":" + ex.Message));
                }
                try
                {
                    attemptLines.Add(Vp4k60One(dev, ctx, vd, vc, HDR_CASE_NAME, "HDR10", 104U, 24U, 13, 12, frames));
                }
                catch (Exception ex)
                {
                    attemptLines.Add(FailVp60(HDR_CASE_NAME, "HDR10", frames, "exc=" + ex.GetType().Name + ":" + ex.Message));
                }
                bool anyOk = false;
                for (int li = 0; li < attemptLines.Count; li++)
                {
                    if (attemptLines[li].IndexOf("|status=OK", StringComparison.Ordinal) >= 0) anyOk = true;
                }
                if (anyOk || attempt == 1) return attemptLines.ToArray();
                best = attemptLines.ToArray();
            }
            catch (Exception ex)
            {
                failNote = "flags=" + Hex((int)flags) + ";exc=" + Clean(ex.GetType().Name + ":" + ex.Message);
            }
            finally
            {
                if (vc != IntPtr.Zero) Rel(vc);
                if (vd != IntPtr.Zero) Rel(vd);
                if (ctx != IntPtr.Zero) Rel(ctx);
                if (dev != IntPtr.Zero) Rel(dev);
            }
        }
        if (best != null) return best;
        return new string[] {
            FailVp60(SDR_CASE_NAME, "SDR", frames, failNote),
            FailVp60(HDR_CASE_NAME, "HDR10", frames, failNote)
        };
    }

    const string SDR_CASE_NAME = "NV12_3840x2160_to_BGRA_3840x2160";
    const string HDR_CASE_NAME = "P010_3840x2160_to_R10G10B10A2_3840x2160";
}
'''

# ==========================================================================
# Remote PowerShell (pure ASCII, Windows PowerShell 5.1 compatible)
# ==========================================================================
INSPECT_PS = r'''& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.user = $env:USERNAME
  $out.psver = $PSVersionTable.PSVersion.ToString()
  $out.is64 = [int][Environment]::Is64BitProcess
  $out.frames = __FRAMES__
  $out.edge_probe_timeout_ms = 15000

  $umdLogPath = 'C:\Users\Public\adreno_d3d11_umd.log'
  $irisLogPath = 'C:\Users\Public\winsheng_iris.log'
  $out.umd_log_before_len = [int64]0
  $out.iris_log_before_len = [int64]0
  try { if (Test-Path -LiteralPath $umdLogPath) { $out.umd_log_before_len = [int64](Get-Item -LiteralPath $umdLogPath).Length } } catch { }
  try { if (Test-Path -LiteralPath $irisLogPath) { $out.iris_log_before_len = [int64](Get-Item -LiteralPath $irisLogPath).Length } } catch { }

  function Join-Safe {
    param([string]$Base, [string]$Child)
    if ([string]::IsNullOrEmpty($Base)) { return '' }
    try { return (Join-Path $Base $Child) } catch { return '' }
  }

  function Read-TextShared {
    param([string]$Path, [int64]$MaxBytes = 4194304)
    $res = [ordered]@{ exists = 0; size = [int64]0; mtime = ''; text = ''; read = 0; truncated = 0; err = '' }
    try {
      if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $res }
      $res.exists = 1
      $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
      try {
        $res.size = [int64]$fs.Length
        if ($fs.Length -gt 0) {
          $cnt = [int][Math]::Min($MaxBytes, $fs.Length)
          if ($fs.Length -gt $MaxBytes) { $res.truncated = 1 }
          $buf = New-Object byte[] $cnt
          $rd = 0
          while ($rd -lt $cnt) {
            $n = $fs.Read($buf, $rd, $cnt - $rd)
            if ($n -le 0) { break }
            $rd += $n
          }
          $res.read = $rd
          $res.text = [Text.Encoding]::UTF8.GetString($buf, 0, $rd)
        }
      } finally { $fs.Close() }
      try { $res.mtime = (Get-Item -LiteralPath $Path).LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss') } catch { }
    } catch { $res.err = [string]$_.Exception.Message }
    return $res
  }

  function Get-FileMeta {
    param([string]$Path)
    $o = [ordered]@{ path = $Path; exists = 0; size = [int64]0; mtime = ''; version = '' }
    try {
      if ($Path -and (Test-Path -LiteralPath $Path -PathType Leaf)) {
        $fi = Get-Item -LiteralPath $Path -ErrorAction Stop
        $o.exists = 1
        $o.size = [int64]$fi.Length
        $o.mtime = $fi.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
        try { $o.version = [string]$fi.VersionInfo.FileVersion } catch { }
      }
    } catch { }
    return $o
  }

  function Get-RegRaw {
    param([string]$Path, [string]$Name)
    try {
      $k = Get-Item -LiteralPath $Path -ErrorAction Stop
      return $k.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    } catch { return $null }
  }

  function Find-BrowserExe {
    param([string]$ExeName, [string[]]$Candidates, [string[]]$AppPathKeys)
    $res = [ordered]@{ found = 0; path = ''; version = ''; size = [int64]0; source = ''; exe = $ExeName }
    foreach ($k in $AppPathKeys) {
      try {
        $key = Get-Item -LiteralPath $k -ErrorAction Stop
        $p = [string]$key.GetValue('')
        if ($p -and (Test-Path -LiteralPath $p -PathType Leaf)) {
          $res.found = 1; $res.path = $p; $res.source = 'app_paths'; break
        }
      } catch { }
    }
    if ($res.found -eq 0) {
      foreach ($c in $Candidates) {
        if ($c -and (Test-Path -LiteralPath $c -PathType Leaf)) {
          $res.found = 1; $res.path = $c; $res.source = 'candidate'; break
        }
      }
    }
    if ($res.found -eq 1) {
      try {
        $fi = Get-Item -LiteralPath $res.path -ErrorAction Stop
        $res.size = [int64]$fi.Length
        try { $res.version = [string]$fi.VersionInfo.ProductVersion } catch { }
        if (-not $res.version) { try { $res.version = [string]$fi.VersionInfo.FileVersion } catch { } }
      } catch { }
    }
    return $res
  }

  # ---------- C# caps + 4K60 video processor stress ----------
  $out.caps_lines = @()
  $out.vp_lines = @()
  $out.addtype_err = ''
  $out.exc = ''
  $cs = @'
__EDGE4K_CS__
'@
  try {
    if (-not ('Edge4kLiveV1' -as [type])) {
      Add-Type -TypeDefinition $cs -Language CSharp -ErrorAction Stop
    }
  } catch { $out.addtype_err = [string]$_.Exception.Message }
  if ($out.addtype_err -eq '') {
    try { $out.caps_lines = @([Edge4kLiveV1]::ProbeCaps()) } catch { $out.caps_lines = @('CAPS|status=FAIL|notes=exc:' + [string]$_.Exception.Message) }
    try { $out.vp_lines = @([Edge4kLiveV1]::Vp4k60All([int]$out.frames)) } catch { $out.vp_lines = @() ; $out.exc = [string]$_.Exception.Message }
  }

  # ---------- Edge / Chrome location ----------
  $edgeCandidates = @(
    (Join-Safe $env:ProgramFiles 'Microsoft\Edge\Application\msedge.exe'),
    (Join-Safe ${env:ProgramFiles(x86)} 'Microsoft\Edge\Application\msedge.exe'),
    (Join-Safe $env:LOCALAPPDATA 'Microsoft\Edge\Application\msedge.exe'),
    'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe',
    'C:\Program Files\Microsoft\Edge\Application\msedge.exe'
  )
  $chromeCandidates = @(
    (Join-Safe $env:ProgramFiles 'Google\Chrome\Application\chrome.exe'),
    (Join-Safe ${env:ProgramFiles(x86)} 'Google\Chrome\Application\chrome.exe'),
    (Join-Safe $env:LOCALAPPDATA 'Google\Chrome\Application\chrome.exe')
  )
  $edgeAppKeys = @(
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\msedge.exe',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\App Paths\msedge.exe',
    'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\msedge.exe'
  )
  $chromeAppKeys = @(
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\chrome.exe',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\App Paths\chrome.exe',
    'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\chrome.exe'
  )
  $out.edge = Find-BrowserExe 'msedge.exe' $edgeCandidates $edgeAppKeys
  $out.chrome = Find-BrowserExe 'chrome.exe' $chromeCandidates $chromeAppKeys

  # ---------- Edge / Chrome policies ----------
  $out.policies = @()
  $policyPaths = @(
    [ordered]@{ product = 'Edge'; scope = 'HKLM'; path = 'HKLM:\SOFTWARE\Policies\Microsoft\Edge' },
    [ordered]@{ product = 'Edge'; scope = 'HKCU'; path = 'HKCU:\SOFTWARE\Policies\Microsoft\Edge' },
    [ordered]@{ product = 'Edge'; scope = 'HKLM_WOW64'; path = 'HKLM:\SOFTWARE\WOW6432Node\Policies\Microsoft\Edge' },
    [ordered]@{ product = 'Chrome'; scope = 'HKLM'; path = 'HKLM:\SOFTWARE\Policies\Google\Chrome' },
    [ordered]@{ product = 'Chrome'; scope = 'HKCU'; path = 'HKCU:\SOFTWARE\Policies\Google\Chrome' },
    [ordered]@{ product = 'Chrome'; scope = 'HKLM_WOW64'; path = 'HKLM:\SOFTWARE\WOW6432Node\Policies\Google\Chrome' }
  )
  foreach ($pp in $policyPaths) {
    $rec = [ordered]@{ product = [string]$pp.product; scope = [string]$pp.scope; path = [string]$pp.path; exists = 0; hw_accel = $null; video_capture = $null; values = [ordered]@{} }
    try {
      $k = Get-Item -LiteralPath $pp.path -ErrorAction Stop
      $rec.exists = 1
      foreach ($vn in @($k.GetValueNames())) {
        $disp = $vn
        if ([string]::IsNullOrEmpty($disp)) { $disp = '(default)' }
        try {
          $val = $k.GetValue($vn, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
          if ($null -eq $val) { $val = '' }
          $rec['values'][$disp] = [string]$val
        } catch { }
      }
      $hv = $k.GetValue('HardwareAccelerationModeEnabled', $null)
      if ($null -ne $hv) { try { $rec.hw_accel = [int]$hv } catch { $rec.hw_accel = [string]$hv } }
      $vv = $k.GetValue('VideoCaptureAllowed', $null)
      if ($null -ne $vv) { try { $rec.video_capture = [int]$vv } catch { $rec.video_capture = [string]$vv } }
    } catch { }
    $out.policies += $rec
  }

  # ---------- Installed media extensions (Store Appx + WindowsApps fallback) ----------
  $out.extensions = @()
  $out.appx_scope = 'none'
  $allPkgs = @()
  $appxOk = $false
  try {
    $allPkgs = @(Get-AppxPackage -AllUsers -ErrorAction Stop)
    $out.appx_scope = 'all_users'
    $appxOk = $true
  } catch {
    try {
      $allPkgs = @(Get-AppxPackage -ErrorAction Stop)
      $out.appx_scope = 'current_user'
      $appxOk = $true
    } catch { $appxOk = $false }
  }
  $extTargets = @(
    [ordered]@{ key = 'AV1'; expected = 'Microsoft.AV1VideoExtension'; rx = 'AV1VideoExtension' },
    [ordered]@{ key = 'VP9'; expected = 'Microsoft.VP9VideoExtensions'; rx = 'VP9VideoExtensions' },
    [ordered]@{ key = 'HEVC'; expected = 'Microsoft.HEVCVideoExtension'; rx = 'HEVCVideoExtension' },
    [ordered]@{ key = 'WebM'; expected = 'Microsoft.WebMediaExtensions'; rx = 'WebMediaExtensions' }
  )
  $folderHits = @()
  try {
    $wapps = Join-Safe $env:ProgramFiles 'WindowsApps'
    if ($wapps -and (Test-Path -LiteralPath $wapps)) {
      foreach ($d in @(Get-ChildItem -LiteralPath $wapps -Directory -ErrorAction Stop)) {
        if ($d.Name -match 'AV1VideoExtension|VP9VideoExtensions|HEVCVideoExtension|WebMediaExtensions') { $folderHits += $d.Name }
      }
    }
  } catch { }
  foreach ($et in $extTargets) {
    $pakHits = @()
    if ($appxOk) {
      foreach ($p in @($allPkgs)) {
        if ($null -eq $p) { continue }
        $pn = [string]$p.Name
        if ($pn -match $et.rx) {
          $pakHits += [ordered]@{ name = $pn; version = [string]$p.Version; status = [string]$p.Status; install_location = [string]$p.InstallLocation }
        }
      }
    }
    $fHits = @()
    foreach ($fh in $folderHits) { if ($fh -match $et.rx) { $fHits += $fh } }
    $found = 0
    if ($pakHits.Count -gt 0 -or $fHits.Count -gt 0) { $found = 1 }
    $out.extensions += [ordered]@{ key = [string]$et.key; expected = [string]$et.expected; found = $found; packages = @($pakHits); folders = @($fHits) }
  }

  # ---------- Edge Local State (read-only) ----------
  $udDir = Join-Safe $env:LOCALAPPDATA 'Microsoft\Edge\User Data'
  $lsPath = Join-Safe $udDir 'Local State'
  $lsInfo = Read-TextShared $lsPath 2097152
  $out.local_state = [ordered]@{ path = $lsPath; exists = $lsInfo.exists; size = $lsInfo.size; mtime = $lsInfo.mtime; matches = @(); profile_count = 0 }
  if ($lsInfo.exists -eq 1) {
    $rxLs = '"(?:hardware_acceleration_mode[^"]*|gpu_disabled|software_rendering|disable_gpu_compositing|disable_gpu_rasterization|enable_gpu_rasterization)"\s*:\s*(?:true|false|null|-?\d+|"[^"]*"|\{[^{}]{0,200}\})'
    $ms = [regex]::Matches([string]$lsInfo.text, $rxLs)
    $marr = @()
    foreach ($m in $ms) { if ($marr.Count -lt 20) { $marr += $m.Value } }
    $out.local_state.matches = @($marr)
    try {
      $out.local_state.profile_count = @(Get-ChildItem -LiteralPath $udDir -Directory -ErrorAction Stop | Where-Object { $_.Name -eq 'Default' -or $_.Name -like 'Profile *' }).Count
    } catch { }
  }

  # ---------- Media Foundation D3D11VA + env read-only ----------
  $out.mf = [ordered]@{}
  $out.mf.mft_native = Get-FileMeta (Join-Safe $env:SystemRoot 'System32\WinQcomIrisMft.dll')
  $out.mf.mft_x86 = Get-FileMeta (Join-Safe $env:SystemRoot 'SysWOW64\WinQcomIrisMft_x86.dll')
  $decClsid = '{7A85501D-3C14-4F90-B217-5348454E4701}'
  $clsidSrvPath = 'HKLM:\SOFTWARE\Classes\CLSID\' + $decClsid + '\InprocServer32'
  $out.mf.clsid_server = ''
  try { $out.mf.clsid_server = [string](Get-RegRaw $clsidSrvPath '') } catch { }
  $out.mf.clsid_registered = [int](Test-Path -LiteralPath $clsidSrvPath)
  $out.mf.transform_registered = [int](Test-Path -LiteralPath ('HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\' + $decClsid))
  $out.env_gpu_video = [ordered]@{}
  foreach ($en in @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ZC', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA')) {
    $ev = Get-RegRaw 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment' $en
    if ($null -eq $ev) { $out.env_gpu_video[$en] = '' } else { $out.env_gpu_video[$en] = [string]$ev }
  }

  # ---------- bounded isolated headless Edge GPU probe ----------
  function Quote-Arg {
    param([string]$A)
    if ($A -match '^[A-Za-z0-9_./:=+@\\,-]+$') { return $A }
    return ('"' + ($A -replace '"', '\"') + '"')
  }

  function Invoke-BoundedProcess {
    param([string]$Exe, [string[]]$ArgsList, [string]$OutFile, [string]$ErrFile, [int]$TimeoutMs = 15000)
    $r = [ordered]@{ started = 0; exit_code = -1; timed_out = 0; err = '' }
    try {
      $argStr = (@($ArgsList | ForEach-Object { Quote-Arg ([string]$_) }) -join ' ')
      $p = Start-Process -FilePath $Exe -ArgumentList $argStr -PassThru -WindowStyle Hidden -RedirectStandardOutput $OutFile -RedirectStandardError $ErrFile -ErrorAction Stop
      if ($null -eq $p) { $r.err = 'start_process_null'; return $r }
      $r.started = 1
      if (-not $p.WaitForExit($TimeoutMs)) {
        $r.timed_out = 1
        try { & taskkill.exe /F /T /PID $p.Id 2>$null | Out-Null } catch { }
        Start-Sleep -Milliseconds 350
      }
      try {
        $p.Refresh()
        if ($p.HasExited) { $r.exit_code = $p.ExitCode }
      } catch { }
    } catch { $r.err = [string]$_.Exception.Message }
    return $r
  }

  $gp = [ordered]@{
    ran = 0; timeout_ms = 15000; dom_len = 0; dom_text = ''; dom_truncated = 0; dom_exit = -1; dom_timed_out = 0; dom_err = '';
    probe_out = ''; probe_len = 0; probe_exit = -1; probe_timed_out = 0; probe_err = '';
    debug_log_count = 0; debug_lines = @(); temp_cleanup = 0; exe = ''
  }
  if ($out.edge.found -eq 1) {
    $gp.ran = 1
    $gp.exe = [string]$out.edge.path
    $tmpRoot = $env:TEMP
    if (-not $tmpRoot -or -not (Test-Path -LiteralPath $tmpRoot)) { $tmpRoot = 'C:\Windows\Temp' }
    $tag = [Guid]::NewGuid().ToString('N').Substring(0, 10)
    $ud1 = Join-Safe $tmpRoot ('caihong_edge4k_gpu_' + $tag)
    $ud2 = Join-Safe $tmpRoot ('caihong_edge4k_web_' + $tag)
    $f1out = Join-Safe $tmpRoot ('caihong_edge4k_gpu_' + $tag + '.out.txt')
    $f1err = Join-Safe $tmpRoot ('caihong_edge4k_gpu_' + $tag + '.err.txt')
    $f2out = Join-Safe $tmpRoot ('caihong_edge4k_web_' + $tag + '.out.txt')
    $f2err = Join-Safe $tmpRoot ('caihong_edge4k_web_' + $tag + '.err.txt')
    $log1 = Join-Safe $tmpRoot ('caihong_edge4k_gpu_' + $tag + '.log')
    $log2 = Join-Safe $tmpRoot ('caihong_edge4k_web_' + $tag + '.log')
    try { [void](New-Item -ItemType Directory -Path $ud1 -Force -ErrorAction Stop) } catch { }
    try { [void](New-Item -ItemType Directory -Path $ud2 -Force -ErrorAction Stop) } catch { }

    $common = @(
      '--headless=new', '--no-first-run', '--no-default-browser-check', '--disable-extensions',
      '--disable-background-networking', '--disable-component-update', '--disable-sync',
      '--disable-default-apps', '--metrics-recording-only', '--mute-audio',
      '--enable-gpu', '--ignore-gpu-blocklist', '--use-angle=d3d11', '--disable-gpu-sandbox',
      '--enable-logging', '--v=1'
    )
    # Probe 1: edge://gpu DOM dump
    $a1 = @() + $common + @(
      ('--user-data-dir=' + $ud1),
      ('--log-file=' + $log1),
      '--virtual-time-budget=4000',
      '--dump-dom',
      'edge://gpu'
    )
    $r1 = Invoke-BoundedProcess $out.edge.path $a1 $f1out $f1err 15000
    $gp.dom_exit = [int]$r1.exit_code
    $gp.dom_timed_out = [int]$r1.timed_out
    $gp.dom_err = [string]$r1.err

    # Probe 2: data: HTML WebGL + MSE + MediaCapabilities probe
    $probeHtml = @'
<!doctype html>
<html><head><meta charset="utf-8"><title>caihong-edge-4k60-probe</title></head>
<body>
<canvas id="c" width="64" height="64"></canvas>
<pre id="out">pending</pre>
<script>
(function(){
  var lines = [];
  function push(k, v) { lines.push(k + '=' + v); var el = document.getElementById('out'); if (el) el.textContent = lines.join('\n'); }
  try {
    var gl = document.getElementById('c').getContext('webgl2') || document.getElementById('c').getContext('webgl');
    push('WEBGL', gl ? '1' : '0');
    if (gl) {
      var dbg = gl.getExtension('WEBGL_debug_renderer_info');
      try { push('VENDOR', dbg ? gl.getParameter(dbg.UNMASKED_VENDOR_WEBGL) : gl.getParameter(gl.VENDOR)); } catch (e) { push('VENDOR', 'ERR'); }
      try { push('RENDERER', dbg ? gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL) : gl.getParameter(gl.RENDERER)); } catch (e) { push('RENDERER', 'ERR'); }
      try { push('GLVERSION', gl.getParameter(gl.VERSION)); } catch (e) { push('GLVERSION', 'ERR'); }
    }
  } catch (e) { push('WEBGL_ERR', String(e)); }
  try {
    function mse(t) { try { return (window.MediaSource && MediaSource.isTypeSupported && MediaSource.isTypeSupported(t)) ? '1' : '0'; } catch (e) { return '0'; } }
    function can(t) { try { return (document.createElement('video').canPlayType(t) || ''); } catch (e) { return ''; } }
    push('MSE', window.MediaSource ? '1' : '0');
    push('MSE_H264', mse('video/mp4; codecs="avc1.640028"'));
    push('MSE_HEVC', mse('video/mp4; codecs="hvc1.1.6.L120.90"'));
    push('MSE_VP9', mse('video/webm; codecs="vp9"'));
    push('MSE_AV1', mse('video/mp4; codecs="av01.0.08M.08"'));
    push('CAN_H264', can('video/mp4; codecs="avc1.640028"'));
  } catch (e) { push('MSE_ERR', String(e)); }
  try {
    if (navigator.mediaCapabilities && navigator.mediaCapabilities.decodingInfo) {
      var cfgs = {
        H264_4K60: { contentType: 'video/mp4; codecs="avc1.640033"', width: 3840, height: 2160, bitrate: 20000000, framerate: 60 },
        HEVC_4K60: { contentType: 'video/mp4; codecs="hvc1.2.4.L153.B0"', width: 3840, height: 2160, bitrate: 20000000, framerate: 60 },
        VP9_4K60: { contentType: 'video/webm; codecs="vp09.00.10.08"', width: 3840, height: 2160, bitrate: 20000000, framerate: 60 },
        AV1_4K60: { contentType: 'video/mp4; codecs="av01.0.08M.08"', width: 3840, height: 2160, bitrate: 20000000, framerate: 60 }
      };
      Object.keys(cfgs).forEach(function(label) {
        try {
          navigator.mediaCapabilities.decodingInfo({ type: 'file', video: cfgs[label] }).then(function(r) {
            push('MC_' + label, (r.supported ? '1' : '0') + '/' + (r.smooth ? '1' : '0') + '/' + (r.powerEfficient ? '1' : '0'));
          }).catch(function(e) { push('MC_' + label, 'ERR'); });
        } catch (e) { push('MC_' + label, 'ERR'); }
      });
    } else {
      push('MC', 'NA');
    }
  } catch (e) { push('MC', 'ERR'); }
})();
</script>
</body></html>
'@
    $b64Html = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($probeHtml))
    $a2 = @() + $common + @(
      ('--user-data-dir=' + $ud2),
      ('--log-file=' + $log2),
      '--virtual-time-budget=4000',
      '--dump-dom',
      ('data:text/html;base64,' + $b64Html)
    )
    $r2 = Invoke-BoundedProcess $out.edge.path $a2 $f2out $f2err 15000
    $gp.probe_exit = [int]$r2.exit_code
    $gp.probe_timed_out = [int]$r2.timed_out
    $gp.probe_err = [string]$r2.err

    $domInfo = Read-TextShared $f1out 2097152
    $domRaw = ''
    if ($domInfo.exists -eq 1) { $domRaw = [string]$domInfo.text }
    $gp.dom_len = $domRaw.Length
    if ($domRaw.Length -gt 150000) { $domRaw = $domRaw.Substring(0, 150000); $gp.dom_truncated = 1 }
    $gp.dom_text = $domRaw

    $pInfo = Read-TextShared $f2out 1048576
    $pRaw = ''
    if ($pInfo.exists -eq 1) { $pRaw = [string]$pInfo.text }
    $gp.probe_len = $pRaw.Length
    if ($pRaw.Length -gt 100000) { $pRaw = $pRaw.Substring(0, 100000) }
    $gp.probe_out = $pRaw

    $seen = @()
    $dbgCount = 0
    foreach ($lp in @($log1, (Join-Safe $ud1 'chrome_debug.log'), $log2, (Join-Safe $ud2 'chrome_debug.log'))) {
      if (-not $lp) { continue }
      $di = Read-TextShared $lp 1048576
      if ($di.exists -eq 1 -and $di.text) {
        $lns = @([string]$di.text -split "`r?`n" | Where-Object { $_.Trim().Length -gt 0 })
        $dbgCount += $lns.Count
        $sel = @($lns | Where-Object { $_ -match '(?i)(Adreno|D3D11|D3D12|Direct3D|ANGLE|Vulkan|GPU|gpu_|Gpu|VideoDecode|Video Decode|Hardware|hw_accel|blocklist|SwiftShader|software)' })
        foreach ($l in $sel) { if ($seen.Count -lt 80) { $seen += $l.Trim() } }
      }
    }
    $gp.debug_log_count = $dbgCount
    $gp.debug_lines = @($seen)

    # cleanup isolated temp dirs/files only
    foreach ($pth in @($ud1, $ud2, $f1out, $f1err, $f2out, $f2err, $log1, $log2)) {
      try { if ($pth -and (Test-Path -LiteralPath $pth)) { Remove-Item -LiteralPath $pth -Recurse -Force -ErrorAction SilentlyContinue } } catch { }
    }
    $left = 0
    foreach ($pth in @($ud1, $ud2)) { try { if ($pth -and (Test-Path -LiteralPath $pth)) { $left++ } } catch { } }
    if ($left -eq 0) { $gp.temp_cleanup = 1 }
  }
  $out.gpu_probe = $gp

  # ---------- Log delta scanners ----------
  function Get-LogDelta {
    param([string]$Path, [int64]$BeforeLen, [string]$ErrPattern, [string]$KeyPattern)
    $r = [ordered]@{ path = $Path; exists = 0; before_len = $BeforeLen; after_len = [int64]0; delta_bytes = [int64]0; delta_lines = 0; error_count = 0; errors = @(); key_lines = @(); exc = '' }
    try {
      if (-not (Test-Path -LiteralPath $Path)) { return $r }
      $r.exists = 1
      $fs = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
      try {
        $len = $fs.Length
        $r.after_len = [int64]$len
        $start = $BeforeLen
        if ($len -lt $start) { $start = [int64]0 }
        $r.delta_bytes = [int64]($len - $start)
        if ($len -gt $start) {
          $want = [int64]262144
          $cnt = [int][Math]::Min($want, $len - $start)
          $buf = New-Object byte[] $cnt
          [void]$fs.Seek($start, [System.IO.SeekOrigin]::Begin)
          $rd = 0
          while ($rd -lt $cnt) {
            $n = $fs.Read($buf, $rd, $cnt - $rd)
            if ($n -le 0) { break }
            $rd += $n
          }
          $txt = [Text.Encoding]::UTF8.GetString($buf, 0, $rd)
          $all = @($txt -split "`r?`n" | Where-Object { $_.Trim().Length -gt 0 })
          $r.delta_lines = $all.Count
          $errs = @($all | Where-Object { $_ -match $ErrPattern })
          $r.error_count = $errs.Count
          if ($errs.Count -gt 20) { $errs = $errs[0..19] }
          $r.errors = @($errs)
          $keys = @($all | Where-Object { $_ -match $KeyPattern })
          if ($keys.Count -gt 30) { $keys = $keys[($keys.Count - 30)..($keys.Count - 1)] }
          $r.key_lines = @($keys)
        }
      } finally { $fs.Close() }
    } catch { $r.exc = [string]$_.Exception.Message }
    return $r
  }
  $umdErrPat = '\b(error|failed|fail|fatal|exception|timeout|rejected)\b|device removed|device lost|VK_ERROR_|DXGI_ERROR_'
  $irisErrPat = '\b(fail|failed|error|timeout|rejected|no answer|MMIO map failed|alloc failed)\b'
  $umdKeyPat = 'd3d11video|ZERO-COPY|a740-d11|CreateDevice|OpenAdapter|VideoProcessor|IRIS'
  $irisKeyPat = 'IRIS_OPEN|IRIS_ZC|IRIS_FW:|IRIS_PM:|IRIS_CORE_INIT|IRIS_HFI_INIT|IRIS_CORE_DEINIT|IRIS_POWER|IRIS_PAS|IRIS_FW_LOAD|IRIS_ENC|IRIS_DECODE|IRIS_CLOSE|IRIS_SESSION'
  $out.umd_log = Get-LogDelta $umdLogPath $out.umd_log_before_len $umdErrPat $umdKeyPat
  $out.iris_log = Get-LogDelta $irisLogPath $out.iris_log_before_len $irisErrPat $irisKeyPat

  try { $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress }
  catch {
    $fb = [ordered]@{ ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss'); computer = $env:COMPUTERNAME; json_error = [string]$_.Exception.Message }
    $json = ConvertTo-Json -InputObject $fb -Compress
  }
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__EDGE4K_B64__' + $b64 + '__EDGE4K_END__')
}'''


TUNE_PS = r'''& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $mode = '__MODE__'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.mode = $mode
  $out.computer = $env:COMPUTERNAME
  $out.user = $env:USERNAME
  $out.is_admin = 0
  try {
    $id = [System.Security.Principal.WindowsIdentity]::GetCurrent()
    $pr = New-Object System.Security.Principal.WindowsPrincipal($id)
    if ($pr.IsInRole([System.Security.Principal.WindowsBuiltInRole]::Administrator)) { $out.is_admin = 1 }
  } catch { }
  $out.lines = @()
  $out.backup_path = 'C:\Users\Public\caihong_edge_4k60_tune_backup.json'
  $out.shortcut_path = ''
  $backupPath = 'C:\Users\Public\caihong_edge_4k60_tune_backup.json'
  $shortcutDir = 'C:\Users\Public\Desktop'
  if (-not (Test-Path -LiteralPath $shortcutDir)) { $shortcutDir = 'C:\Users\Public' }
  $shortcutPath = Join-Path $shortcutDir 'Edge-4K60-GPU.lnk'
  $out.shortcut_path = $shortcutPath

  function Join-Safe {
    param([string]$Base, [string]$Child)
    if ([string]::IsNullOrEmpty($Base)) { return '' }
    try { return (Join-Path $Base $Child) } catch { return '' }
  }
  function Get-RegRaw {
    param([string]$Path, [string]$Name)
    try {
      $k = Get-Item -LiteralPath $Path -ErrorAction Stop
      return $k.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    } catch { return $null }
  }
  function Find-Exe {
    param([string[]]$Candidates)
    foreach ($c in $Candidates) {
      if ($c -and (Test-Path -LiteralPath $c -PathType Leaf)) { return $c }
    }
    return ''
  }
  function Clean-Note {
    param([string]$S)
    if ($null -eq $S) { return '' }
    $x = [string]$S
    $x = $x -replace '\|', '/'
    $x = $x -replace '[\r\n]+', ' '
    return $x.Trim()
  }

  $edgeCandidates = @(
    (Join-Safe $env:ProgramFiles 'Microsoft\Edge\Application\msedge.exe'),
    (Join-Safe ${env:ProgramFiles(x86)} 'Microsoft\Edge\Application\msedge.exe'),
    (Join-Safe $env:LOCALAPPDATA 'Microsoft\Edge\Application\msedge.exe'),
    'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe',
    'C:\Program Files\Microsoft\Edge\Application\msedge.exe'
  )
  $chromeCandidates = @(
    (Join-Safe $env:ProgramFiles 'Google\Chrome\Application\chrome.exe'),
    (Join-Safe ${env:ProgramFiles(x86)} 'Google\Chrome\Application\chrome.exe'),
    (Join-Safe $env:LOCALAPPDATA 'Google\Chrome\Application\chrome.exe')
  )
  $edgeExe = Find-Exe $edgeCandidates
  $chromeExe = Find-Exe $chromeCandidates
  $out.edge_exe = $edgeExe
  $out.chrome_exe = $chromeExe

  $edgeKey = 'HKLM:\SOFTWARE\Policies\Microsoft\Edge'
  $chromeKey = 'HKLM:\SOFTWARE\Policies\Google\Chrome'
  $targets = @(
    [ordered]@{ product = 'Edge'; key = $edgeKey; exe = $edgeExe; apply = [int]1 },
    [ordered]@{ product = 'Chrome'; key = $chromeKey; exe = $chromeExe; apply = [int]0 }
  )
  if ($chromeExe -or (Test-Path -LiteralPath $chromeKey)) { $targets[1].apply = [int]1 }

  if ($mode -eq 'apply') {
    $backup = [ordered]@{ version = 1; created = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss'); targets = @(); shortcuts = @() }
    if (Test-Path -LiteralPath $backupPath) {
      try {
        $ob = ConvertFrom-Json -InputObject ([System.IO.File]::ReadAllText($backupPath, [Text.Encoding]::UTF8))
        if ($ob -and $ob.targets) {
          $backup.version = 1
          $backup.created = [string]$ob.created
          $backup.targets = @($ob.targets)
          if ($ob.shortcuts) { $backup.shortcuts = @($ob.shortcuts | Where-Object { $_ }) }
        }
      } catch { }
    }
    foreach ($t in $targets) {
      if ($t.apply -ne 1) {
        $out.lines += ('TUNE|action=apply|product=' + $t.product + '|status=SKIP|notes=not_installed')
        continue
      }
      $keyExisted = [int](Test-Path -LiteralPath $t.key)
      $hwExisted = 0
      $hwValue = $null
      $hwKind = ''
      if ($keyExisted -eq 1) {
        try {
          $k = Get-Item -LiteralPath $t.key -ErrorAction Stop
          $v = $k.GetValue('HardwareAccelerationModeEnabled', $null)
          if ($null -ne $v) {
            $hwExisted = 1
            try { $hwValue = [int]$v } catch { $hwValue = [string]$v }
            try { $hwKind = [string]$k.GetValueKind('HardwareAccelerationModeEnabled') } catch { $hwKind = 'DWord' }
          }
        } catch { }
      }
      $foundRec = $false
      foreach ($br in @($backup.targets)) {
        if ($br -and ([string]$br.product) -eq $t.product) { $foundRec = $true; break }
      }
      if (-not $foundRec) {
        $backup.targets = @($backup.targets) + @([ordered]@{ product = $t.product; key = $t.key; key_existed = $keyExisted; hw_existed = $hwExisted; hw_value = $hwValue; hw_kind = $hwKind })
      }
      $err = ''
      try {
        if (-not (Test-Path -LiteralPath $t.key)) { New-Item -Path $t.key -Force -ErrorAction Stop | Out-Null }
        New-ItemProperty -Path $t.key -Name 'HardwareAccelerationModeEnabled' -Value 1 -PropertyType DWord -Force -ErrorAction Stop | Out-Null
      } catch { $err = Clean-Note ([string]$_.Exception.Message) }
      $after = Get-RegRaw $t.key 'HardwareAccelerationModeEnabled'
      if ($null -ne $after) { $afterShow = [string]([int]$after) } else { $afterShow = 'unset' }
      if ($hwExisted -eq 1) { $beforeShow = [string]$hwValue } else { $beforeShow = 'unset' }
      $st = 'FAIL'
      if ($err -eq '' -and $afterShow -eq '1') { $st = 'OK' }
      $out.lines += ('TUNE|action=apply|kind=policy|product=' + $t.product + '|key=' + $t.key + '|key_existed=' + $keyExisted + '|hw_existed=' + $hwExisted + '|hw_before=' + $beforeShow + '|hw_after=' + $afterShow + '|status=' + $st + '|notes=' + $err)
    }

    $scSt = 'SKIP'
    $scNote = ''
    if ($edgeExe) {
      try {
        $wsh = New-Object -ComObject WScript.Shell
        $sc = $wsh.CreateShortcut($shortcutPath)
        $sc.TargetPath = $edgeExe
        $sc.Arguments = '--ignore-gpu-blocklist --enable-gpu-rasterization --enable-zero-copy --enable-features=MediaFoundationVideoCapture,D3D11VideoDecoder'
        $sc.WorkingDirectory = Split-Path -Parent $edgeExe
        $sc.IconLocation = $edgeExe + ',0'
        $sc.Description = 'Caihong Edge 4K60 GPU profile (safe flags; created by test_edge_4k60_live.py; revert with --revert-edge)'
        $sc.Save()
        $scSt = 'OK'
        $list = @($backup.shortcuts)
        if ($list -notcontains $shortcutPath) { $list += $shortcutPath }
        $backup.shortcuts = @($list)
      } catch { $scSt = 'FAIL'; $scNote = Clean-Note ([string]$_.Exception.Message) }
    } else {
      $scNote = 'edge_not_found'
    }
    $scExists = [int](Test-Path -LiteralPath $shortcutPath)
    if ($scSt -eq 'OK' -and $scExists -eq 0) { $scSt = 'FAIL'; $scNote = 'shortcut_not_created' }
    if ($scSt -eq 'OK' -and $scNote -eq '') { $scNote = 'flags=--ignore-gpu-blocklist,--enable-gpu-rasterization,--enable-zero-copy,--enable-features=MediaFoundationVideoCapture,D3D11VideoDecoder;profile_touched=0' }
    $out.lines += ('TUNE|action=apply|kind=shortcut|path=' + $shortcutPath + '|exists=' + $scExists + '|status=' + $scSt + '|notes=' + $scNote)

    try {
      $bjson = ConvertTo-Json -InputObject $backup -Depth 6 -Compress
      [System.IO.File]::WriteAllText($backupPath, $bjson, [Text.Encoding]::UTF8)
      $out.backup_written = 1
    } catch {
      $out.backup_written = 0
      $out.backup_err = Clean-Note ([string]$_.Exception.Message)
    }

    # Read-only Media Foundation D3D11VA readiness check
    $mfNative = Join-Safe $env:SystemRoot 'System32\WinQcomIrisMft.dll'
    $mfX86 = Join-Safe $env:SystemRoot 'SysWOW64\WinQcomIrisMft_x86.dll'
    $mfNativeOk = [int](Test-Path -LiteralPath $mfNative)
    $mfX86Ok = [int](Test-Path -LiteralPath $mfX86)
    $clsidOk = [int](Test-Path -LiteralPath 'HKLM:\SOFTWARE\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}\InprocServer32')
    $envNames = @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ZC', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA')
    $envMap = @()
    $envOk = 1
    foreach ($n in $envNames) {
      $v = [Environment]::GetEnvironmentVariable($n, 'Machine')
      if ([string]::IsNullOrEmpty($v)) { $v = 'unset' }
      if ($v -ne '1') { $envOk = 0 }
      $envMap += ($n + '=' + $v)
    }
    $mfSt = 'WARN'
    if ($mfNativeOk -eq 1 -and $clsidOk -eq 1) { $mfSt = 'OK' }
    $out.lines += ('TUNE|action=' + $mode + '|kind=mf_d3d11va|mft_native=' + $mfNativeOk + '|mft_x86=' + $mfX86Ok + '|clsid=' + $clsidOk + '|env_ok=' + $envOk + '|status=' + $mfSt + '|notes=' + ([string]::Join(',', [string[]]$envMap)))
    $out.lines += 'TUNE|action=apply|kind=profile_safe|profile_touched=0|status=OK|notes=no_user_profile_or_existing_shortcut_modified'
  } elseif ($mode -eq 'revert') {
    if (-not (Test-Path -LiteralPath $backupPath)) {
      $out.lines += 'TUNE|action=revert|status=FAIL|notes=backup_missing'
    } else {
      $bak = $null
      try { $bak = ConvertFrom-Json -InputObject ([System.IO.File]::ReadAllText($backupPath, [Text.Encoding]::UTF8)) } catch { $bak = $null }
      if ($null -eq $bak) {
        $out.lines += 'TUNE|action=revert|status=FAIL|notes=backup_parse_error'
      } else {
        foreach ($br in @($bak.targets)) {
          if ($null -eq $br) { continue }
          $product = [string]$br.product
          $key = [string]$br.key
          $keyExisted = [int]$br.key_existed
          $hwExisted = [int]$br.hw_existed
          $st = 'OK'
          $err = ''
          try {
            if ($hwExisted -eq 1) {
              if (-not (Test-Path -LiteralPath $key)) { New-Item -Path $key -Force -ErrorAction Stop | Out-Null }
              $kind = [string]$br.hw_kind
              if ($kind -eq 'String') {
                New-ItemProperty -Path $key -Name 'HardwareAccelerationModeEnabled' -Value ([string]$br.hw_value) -PropertyType String -Force -ErrorAction Stop | Out-Null
              } else {
                New-ItemProperty -Path $key -Name 'HardwareAccelerationModeEnabled' -Value ([int]$br.hw_value) -PropertyType DWord -Force -ErrorAction Stop | Out-Null
              }
            } else {
              if (Test-Path -LiteralPath $key) { Remove-ItemProperty -Path $key -Name 'HardwareAccelerationModeEnabled' -ErrorAction SilentlyContinue }
            }
          } catch { $st = 'FAIL'; $err = Clean-Note ([string]$_.Exception.Message) }
          $removedKey = 0
          if ($keyExisted -eq 0 -and (Test-Path -LiteralPath $key)) {
            try {
              $k = Get-Item -LiteralPath $key -ErrorAction Stop
              $hasVals = @($k.GetValueNames() | Where-Object { $_ -ne '' }).Count -gt 0
              $hasDefault = $false
              try { if ($null -ne $k.GetValue('')) { $hasDefault = $true } } catch { }
              $hasSubs = @($k.GetSubKeyNames()).Count -gt 0
              if (-not $hasVals -and -not $hasDefault -and -not $hasSubs) {
                Remove-Item -LiteralPath $key -Force -ErrorAction Stop
                $removedKey = 1
              }
            } catch { }
          }
          $after = Get-RegRaw $key 'HardwareAccelerationModeEnabled'
          if ($null -eq $after) { $afterShow = 'unset' } else { $afterShow = [string]$after }
          if ($st -eq 'OK') {
            if ($hwExisted -eq 0 -and $afterShow -ne 'unset') { $st = 'FAIL'; $err = 'value_not_removed' }
            if ($hwExisted -eq 1) {
              $origShow = [string]$br.hw_value
              if ($afterShow -eq 'unset') { $st = 'FAIL'; $err = 'value_missing_after_restore' }
              elseif ($afterShow -ne $origShow) { $st = 'FAIL'; $err = 'restore_mismatch:orig=' + $origShow + ',after=' + $afterShow }
            }
          }
          $out.lines += ('TUNE|action=revert|kind=policy|product=' + $product + '|key=' + $key + '|hw_existed=' + $hwExisted + '|hw_after=' + $afterShow + '|key_removed=' + $removedKey + '|status=' + $st + '|notes=' + $err)
        }
        foreach ($scp in @($bak.shortcuts)) {
          $scPath = [string]$scp
          $leaf = ''
          try { $leaf = [System.IO.Path]::GetFileName($scPath) } catch { $leaf = '' }
          if ($leaf -ne 'Edge-4K60-GPU.lnk') {
            $out.lines += ('TUNE|action=revert|kind=shortcut|path=' + $scPath + '|status=SKIP|notes=unexpected_leaf')
            continue
          }
          $removed = 0
          $st = 'OK'
          $err = ''
          try {
            if (Test-Path -LiteralPath $scPath) {
              Remove-Item -LiteralPath $scPath -Force -ErrorAction Stop
              $removed = 1
            }
          } catch { $st = 'FAIL'; $err = Clean-Note ([string]$_.Exception.Message) }
          $out.lines += ('TUNE|action=revert|kind=shortcut|path=' + $scPath + '|removed=' + $removed + '|status=' + $st + '|notes=' + $err)
        }
        $anyFail = @($out.lines | Where-Object { $_ -match '\|status=FAIL' }).Count -gt 0
        if (-not $anyFail) {
          try {
            Remove-Item -LiteralPath $backupPath -Force -ErrorAction Stop
            $out.lines += 'TUNE|action=revert|kind=backup|removed=1|status=OK'
          } catch {
            $out.lines += ('TUNE|action=revert|kind=backup|removed=0|status=WARN|notes=' + (Clean-Note ([string]$_.Exception.Message)))
          }
        } else {
          $out.lines += 'TUNE|action=revert|kind=backup|removed=0|status=SKIP|notes=kept_for_retry'
        }
        $out.lines += 'TUNE|action=revert|kind=profile_safe|profile_touched=0|status=OK|notes=no_user_profile_or_existing_shortcut_modified'
      }
    }
  }

  try { $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress }
  catch {
    $fb = [ordered]@{ ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss'); computer = $env:COMPUTERNAME; mode = $mode; json_error = [string]$_.Exception.Message }
    $json = ConvertTo-Json -InputObject $fb -Compress
  }
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__EDGE4K_B64__' + $b64 + '__EDGE4K_END__')
}'''


def build_inspect_ps(frames: int = 60) -> str:
    ps = INSPECT_PS.replace("__EDGE4K_CS__", EDGE4K_CS.strip()).replace("__FRAMES__", str(int(frames)))
    return ps


def build_tune_ps(mode: str) -> str:
    if mode not in ("apply", "revert"):
        raise ValueError(f"invalid tune mode: {mode}")
    return TUNE_PS.replace("__MODE__", mode)


# ==========================================================================
# Parsers
# ==========================================================================
def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    if isinstance(v, tuple):
        return list(v)
    return [v]


def int_or_none(v: Any) -> int | None:
    if v is None:
        return None
    if isinstance(v, bool):
        return int(v)
    if isinstance(v, int):
        return v
    if isinstance(v, float):
        return int(v) if not (math.isnan(v) or math.isinf(v)) else None
    s = str(v).strip()
    if s == "" or s.lower() in ("none", "null", "unset", ""):
        return None
    try:
        return int(float(s))
    except Exception:
        return None


def parse_float(v: Any, default: float = 0.0) -> float:
    if v is None:
        return default
    try:
        x = float(str(v).strip())
        if math.isnan(x) or math.isinf(x):
            return default
        return x
    except Exception:
        return default


def parse_records(lines: Any) -> list[tuple[str, dict[str, str]]]:
    """Parse 'TAG|k=v|k2=v2' lines into [(TAG, {k: v})]; values may contain '='."""
    out: list[tuple[str, dict[str, str]]] = []
    for raw in as_list(lines):
        if raw is None:
            continue
        s = str(raw).strip()
        if not s:
            continue
        parts = s.split("|")
        tag = parts[0].strip()
        kv: dict[str, str] = {}
        for p in parts[1:]:
            if "=" in p:
                k, v = p.split("=", 1)
                kv[k.strip()] = v.strip()
            elif p.strip():
                kv[p.strip()] = "1"
        out.append((tag, kv))
    return out


def _flat_html(raw: str) -> str:
    t = re.sub(r"(?is)<(script|style)\b[^>]*>.*?</\1>", " ", raw or "")
    t = re.sub(r"(?s)<[^>]+>", " ", t)
    t = html.unescape(t).replace("\xa0", " ")
    t = re.sub(r"\s+", " ", t)
    return t.strip()


def parse_edge_gpu_text(raw: str) -> dict[str, Any]:
    """Parse edge://gpu / chrome://gpu HTML DOM or plain GPU report text."""
    raw = raw or ""
    flat = _flat_html(raw)
    decoded = html.unescape(raw)

    video_hw = bool(re.search(r"Video\s*Decode[^A-Za-z0-9]{0,40}Hardware\s+accelerated", flat, re.I))
    video_sw = bool(re.search(r"Video\s*Decode[^A-Za-z0-9]{0,40}Software\s+only", flat, re.I))
    video_encode_hw = bool(re.search(r"Video\s*Encode[^A-Za-z0-9]{0,40}Hardware\s+accelerated", flat, re.I))
    canvas_hw = bool(re.search(r"Canvas[^A-Za-z0-9]{0,20}Hardware\s+accelerated", flat, re.I))
    webgl_hw = bool(re.search(r"WebGL[^A-Za-z0-9]{0,20}Hardware\s+accelerated", flat, re.I))
    d3d11_present = bool(re.search(r"Direct3D\s*11|D3D11", decoded, re.I))
    adreno_present = bool(
        re.search(r"Adreno\s*\(?(?:TM)?\)?\s*750|Adreno\s*750|Adreno750", decoded, re.I)
    )
    qualcomm_present = bool(re.search(r"Qualcomm", decoded, re.I))

    vend = re.findall(r"(?i)VENDOR\s*=\s*(0x[0-9a-f]+)", flat)
    vend += re.findall(r"(?i)VendorId\s*[:=]\s*(0x[0-9a-f]+)", flat)
    devi = re.findall(r"(?i)DEVICE\s*=\s*(0x[0-9a-f]+)", flat)
    devi += re.findall(r"(?i)DeviceId\s*[:=]\s*(0x[0-9a-f]+)", flat)

    def _dedup_keep(vals: list[str]) -> list[str]:
        seen: set[str] = set()
        out: list[str] = []
        for v in vals:
            lv = v.lower()
            if lv not in seen:
                seen.add(lv)
                out.append(v)
        return out

    gl_renderer = ""
    m = re.search(r"GL_RENDERER\s*[:=]\s*([^\r\n<]+)", decoded)
    if m:
        gl_renderer = html.unescape(m.group(1)).strip()[:240]
    if not gl_renderer:
        m = re.search(r"ANGLE\s*\([^)\r\n<]{3,200}\)", decoded)
        if m:
            gl_renderer = m.group(0).strip()[:240]

    # Relevant excerpts for reporting / verbose diagnostics
    pieces: list[str] = []
    for chunk in re.split(r"<[^>]+>|\r?\n", decoded):
        c = html.unescape(chunk).replace("\xa0", " ")
        c = re.sub(r"\s+", " ", c).strip()
        if len(c) < 4:
            continue
        if re.search(
            r"(?i)(video\s*decode|video\s*encode|direct3d|d3d11|adreno|gpu0|gl_renderer|angle|"
            r"hardware\s+accelerated|software\s+only|vendor\s*=|device\s*=|qualcomm)",
            c,
        ):
            pieces.append(c[:260])
    excerpts: list[str] = []
    seen_p: set[str] = set()
    for p in pieces:
        if p not in seen_p:
            seen_p.add(p)
            excerpts.append(p)
        if len(excerpts) >= 12:
            break

    return {
        "raw_len": len(raw),
        "has_gpu_page": bool(re.search(r"Graphics Feature Status|GPU0|Graphics Backend|Canvas", flat, re.I)),
        "video_decode_hw": video_hw,
        "video_decode_sw": video_sw,
        "video_encode_hw": video_encode_hw,
        "canvas_hw": canvas_hw,
        "webgl_hw": webgl_hw,
        "d3d11_present": d3d11_present,
        "adreno_present": adreno_present,
        "qualcomm_present": qualcomm_present,
        "vendor_ids": _dedup_keep(vend),
        "device_ids": _dedup_keep(devi),
        "gl_renderer": gl_renderer,
        "excerpts": excerpts,
    }


def parse_probe_dom(raw: str) -> dict[str, Any]:
    """Parse the data: HTML probe --dump-dom output (WEBGL/VENDOR/RENDERER/MSE/MC_*)."""
    dec = html.unescape(raw or "")
    no_tags = re.sub(r"(?is)<(script|style)\b[^>]*>.*?</\1>", " ", dec)
    no_tags = re.sub(r"(?s)<[^>]+>", "", no_tags)
    # decode may contain escaped newline-like sequences in serialized text; normalize CRLF only
    text_lines = [ln.strip() for ln in no_tags.splitlines() if ln.strip()]

    kv: dict[str, str] = {}
    for ln in text_lines:
        m = re.match(r"^([A-Z][A-Z0-9_]*)=(.*)$", ln)
        if m:
            k = m.group(1)
            v = m.group(2).strip()
            if v and k not in kv:
                kv[k] = v
    # Fallback: tokens separated by spaces on a single line
    flat = re.sub(r"\s+", " ", no_tags).strip()
    for m in re.finditer(r"(?<![A-Za-z0-9_])([A-Z][A-Z0-9_]*)=([^\s<]+)", flat):
        k, v = m.group(1), m.group(2).strip()
        if k not in kv:
            kv[k] = v

    def gi(key: str) -> int:
        v = kv.get(key, "")
        m2 = re.match(r"^(\d+)", str(v))
        return int(m2.group(1)) if m2 else 0

    def clean_val(key: str) -> str:
        v = str(kv.get(key, ""))
        return v.split("<")[0].strip()[:240]

    webgl = 1 if gi("WEBGL") == 1 else 0
    vendor = clean_val("VENDOR")
    renderer = clean_val("RENDERER")
    glversion = clean_val("GLVERSION")
    mse = 1 if gi("MSE") == 1 else 0
    mse_codecs: dict[str, int] = {}
    for k in ("MSE_H264", "MSE_HEVC", "MSE_VP9", "MSE_AV1"):
        if k in kv:
            m3 = re.match(r"^(\d+)", str(kv[k]))
            mse_codecs[k] = int(m3.group(1)) if m3 else 0
    can_h264 = clean_val("CAN_H264")

    media_caps: dict[str, dict[str, Any]] = {}
    for m4 in re.finditer(
        r"(?<![A-Za-z0-9_])(MC_[A-Z0-9_]+)=(\d/\d/\d|NA|ERR|NA/NA/NA)(?![A-Za-z0-9_/])",
        flat,
    ):
        k = m4.group(1)[3:]
        v = m4.group(2)
        if v == "NA":
            media_caps[k] = {
                "raw": v, "supported": None, "smooth": None,
                "power_efficient": None, "hw": False,
            }
        elif v == "ERR":
            media_caps[k] = {
                "raw": v, "supported": False, "smooth": False,
                "power_efficient": False, "hw": False, "error": True,
            }
        else:
            parts = v.split("/")
            sup = parts[0] == "1" if len(parts) > 0 else False
            smo = parts[1] == "1" if len(parts) > 1 else False
            pe = parts[2] == "1" if len(parts) > 2 else False
            media_caps[k] = {
                "raw": v, "supported": sup, "smooth": smo,
                "power_efficient": pe, "hw": pe,
            }
    # Also accept key=value style if tokens lost separation
    for k, v in kv.items():
        if k.startswith("MC_") and k[3:] not in media_caps:
            label = k[3:]
            vv = str(v).strip()
            m5 = re.match(r"^(\d)/(\d)/(\d)", vv)
            if m5:
                sup, smo, pe = m5.group(1) == "1", m5.group(2) == "1", m5.group(3) == "1"
                media_caps[label] = {
                    "raw": vv, "supported": sup, "smooth": smo,
                    "power_efficient": pe, "hw": pe,
                }
            elif vv in ("NA", "ERR"):
                media_caps[label] = {
                    "raw": vv,
                    "supported": None if vv == "NA" else False,
                    "smooth": None if vv == "NA" else False,
                    "power_efficient": None if vv == "NA" else False,
                    "hw": False,
                }

    mc_hw_labels = sorted([k for k, v in media_caps.items() if v.get("hw")])
    mc_supported = sorted([k for k, v in media_caps.items() if v.get("supported")])
    return {
        "raw_len": len(raw or ""),
        "parsed_any": bool(kv),
        "webgl": webgl,
        "vendor": vendor,
        "renderer": renderer,
        "glversion": glversion,
        "mse": mse,
        "mse_codecs": mse_codecs,
        "can_h264": can_h264,
        "media_caps": media_caps,
        "mc_hw_labels": mc_hw_labels,
        "mc_supported": mc_supported,
        "tokens": kv,
        "lines": text_lines[:24],
    }


def scan_log_text(text: str, kind: str = "umd") -> dict[str, Any]:
    err_re = re.compile(UMD_ERROR_PATTERN if kind == "umd" else IRIS_ERROR_PATTERN, re.I)
    key_re = re.compile(UMD_KEY_PATTERN if kind == "umd" else IRIS_KEY_PATTERN, re.I)
    lines = [ln.strip() for ln in str(text or "").splitlines() if ln.strip()]
    errors = [ln for ln in lines if err_re.search(ln)]
    keys = [ln for ln in lines if key_re.search(ln)]
    return {
        "line_count": len(lines),
        "error_count": len(errors),
        "errors": errors[:20],
        "key_lines": keys[-30:],
    }


# ==========================================================================
# Scorecard evaluators
# ==========================================================================
def _mk_check(section: str, item: str, status: str, detail: str) -> dict[str, str]:
    return {"section": section, "item": item, "status": status, "detail": detail}


def evaluate_vp60(rec: dict[str, str] | None, frames: int, item: str) -> dict[str, str]:
    if not rec:
        return _mk_check("stress", item, "FAIL", "missing VP60 record")
    status_txt = str(rec.get("status") or "").upper()
    rec_frames = int_or_none(rec.get("frames"))
    blt_ok = int_or_none(rec.get("blt_ok")) or 0
    blt_fail = int_or_none(rec.get("blt_fail")) or 0
    nz = int_or_none(rec.get("nz")) or 0
    e2e_fps = parse_float(rec.get("e2e_fps"))
    submit_fps = parse_float(rec.get("submit_fps"))
    ms = parse_float(rec.get("ms_per_frame"))
    proc_cpu = parse_float(rec.get("proc_cpu_pct"))
    sys_cpu = parse_float(rec.get("sys_cpu_pct"))
    cs_mode = str(rec.get("cs_mode") or "-")
    cs_in = str(rec.get("cs_in") or "-")
    cs_out = str(rec.get("cs_out") or "-")

    core_ok = (
        status_txt == "OK"
        and rec_frames == frames
        and blt_ok == frames
        and blt_fail == 0
        and nz > 0
        and e2e_fps >= TARGET_FPS
        and ms <= TARGET_MS_PER_FRAME + 1e-6
    )
    cpu_fail = proc_cpu > PROC_CPU_FAIL_PCT or sys_cpu > SYS_CPU_FAIL_PCT
    cpu_warn = proc_cpu > PROC_CPU_PASS_PCT or sys_cpu > SYS_CPU_PASS_PCT
    if not core_ok or cpu_fail:
        st = "FAIL"
    elif cpu_warn:
        st = "WARN"
    else:
        st = "PASS"
    detail = (
        f"e2e={e2e_fps:.2f} FPS, submit={submit_fps:.2f} FPS, {ms:.2f} ms/frame, "
        f"proc_cpu={proc_cpu:.2f}%, sys_cpu={sys_cpu:.2f}%, blt={blt_ok}/{frames} "
        f"(fail={blt_fail}), nz={nz}, cs={cs_mode}({cs_in}->{cs_out})"
    )
    if rec_frames != frames:
        detail += f", frames_mismatch({rec_frames}!={frames})"
    if status_txt != "OK":
        detail += f", rec_status={status_txt}"
    return _mk_check("stress", item, st, detail)


def _scan_policy_rows(policies_raw: Any) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    rows: list[dict[str, Any]] = []
    for p in as_list(policies_raw):
        if not isinstance(p, dict):
            continue
        path = str(p.get("path") or "")
        product = str(p.get("product") or ("Edge" if "\\Edge" in path else ("Chrome" if "Chrome" in path else "Unknown")))
        scope = str(p.get("scope") or "")
        hw = int_or_none(p.get("hw_accel"))
        vc = int_or_none(p.get("video_capture"))
        rows.append({
            "product": product, "scope": scope, "path": path,
            "exists": int_or_none(p.get("exists")) or 0,
            "hw_accel": hw, "video_capture": vc,
            "values": p.get("values") if isinstance(p.get("values"), dict) else {},
        })
    return rows, []


def _eval_policy(rows: list[dict[str, Any]]) -> dict[str, str]:
    disabled = [r for r in rows if r["hw_accel"] == 0]
    parts = []
    for product in ("Edge", "Chrome"):
        vals = []
        for r in rows:
            if r["product"] != product:
                continue
            hw = r["hw_accel"]
            if hw is None:
                continue
            vals.append(f"{r['scope']}={hw}")
        if vals:
            parts.append(f"{product}:" + ",".join(vals))
        else:
            parts.append(f"{product}:unset")
    if disabled:
        names = ",".join(f"{r['product']}/{r['scope']}" for r in disabled)
        return _mk_check("edge", "edge_hw_policy", "FAIL",
                         f"HardwareAccelerationModeEnabled=0 at {names}; " + "; ".join(parts))
    return _mk_check("edge", "edge_hw_policy", "PASS",
                     "HardwareAccelerationModeEnabled not disabled; " + "; ".join(parts))


def _eval_video_capture(rows: list[dict[str, Any]]) -> dict[str, str]:
    blocked = [r for r in rows if r["video_capture"] == 0]
    if blocked:
        names = ",".join(f"{r['product']}/{r['scope']}" for r in blocked)
        return _mk_check("edge", "edge_video_capture_policy", "WARN",
                         f"VideoCaptureAllowed=0 at {names} (webcam capture disabled; video playback unaffected)")
    return _mk_check("edge", "edge_video_capture_policy", "PASS",
                     "VideoCaptureAllowed not disabled")


def _eval_extensions(exts_raw: Any) -> dict[str, str]:
    ext_map: dict[str, dict[str, Any]] = {}
    for e in as_list(exts_raw):
        if isinstance(e, dict):
            key = str(e.get("key") or "").upper()
            if key:
                ext_map[key] = e
    found_flags: dict[str, bool] = {}
    vers: list[str] = []
    for key in ("AV1", "VP9", "HEVC", "WEBM"):
        e = ext_map.get(key, {})
        if not e:
            found = False
        elif isinstance(e.get("found"), bool):
            found = bool(e.get("found"))
        else:
            iv = int_or_none(e.get("found"))
            found = bool(iv) if iv is not None else bool(e.get("found"))
        found_flags[key] = found
        pkgs = as_list(e.get("packages")) if e else []
        if pkgs:
            for p in pkgs:
                if isinstance(p, dict):
                    nm = str(p.get("name") or key)
                    ver = str(p.get("version") or "")
                    vers.append(f"{nm}@{ver}" if ver else nm)
        elif found:
            folders = as_list(e.get("folders")) if e else []
            if folders:
                vers.append(str(folders[0]))
    shown = " ".join(f"{k}={1 if found_flags[k] else 0}" for k in ("AV1", "VP9", "HEVC", "WEBM"))
    if found_flags.get("AV1") and found_flags.get("VP9") and found_flags.get("WEBM"):
        st = "PASS"
        detail = shown + ((" | " + ", ".join(vers[:4])) if vers else "")
        if not found_flags.get("HEVC"):
            detail += " (HEVC optional missing)"
        return _mk_check("edge", "edge_media_extensions", st, detail)
    if any(found_flags.values()):
        return _mk_check("edge", "edge_media_extensions", "WARN",
                         shown + " (missing core AV1/VP9/WebM extension)")
    return _mk_check("edge", "edge_media_extensions", "FAIL", shown + " (no media extensions found)")


def _eval_gpu_probe(data: dict[str, Any], caps_record: dict[str, str]) -> dict[str, str]:
    gp = data.get("gpu_probe") if isinstance(data.get("gpu_probe"), dict) else {}
    dom_raw = str(gp.get("dom_text") or "")
    probe_raw = str(gp.get("probe_out") or "")
    debug_lines = [str(x) for x in as_list(gp.get("debug_lines"))]
    debug_text = "\n".join(debug_lines)

    dom = parse_edge_gpu_text(dom_raw)
    pr = parse_probe_dom(probe_raw)

    adapter = str(caps_record.get("adapter") or "")
    adapter_adreno = bool(re.search(r"Adreno|750", adapter, re.I))

    video_hw_dom = bool(dom.get("video_decode_hw"))
    video_sw_dom = bool(dom.get("video_decode_sw"))
    mc_hw = list(pr.get("mc_hw_labels") or [])
    debug_hw = bool(
        re.search(r"Video\s*Decode[^A-Za-z0-9]{0,40}Hardware\s+accelerated", _flat_html(debug_text), re.I)
    )
    hw_any = video_hw_dom or bool(mc_hw) or debug_hw

    renderer = str(pr.get("renderer") or "") + " " + str(pr.get("vendor") or "")
    d3d11_any = bool(
        dom.get("d3d11_present")
        or re.search(r"Direct3D\s*11|D3D11", debug_text, re.I)
        or re.search(r"Direct3D\s*11|D3D11", renderer, re.I)
    )
    adreno_any = bool(
        dom.get("adreno_present")
        or adapter_adreno
        or re.search(r"Adreno\s*\(?(?:TM)?\)?\s*750|Adreno\s*750|Adreno750", debug_text, re.I)
        or re.search(r"Adreno", renderer, re.I)
    )

    ran = int_or_none(gp.get("ran")) or 0
    timed_out = int_or_none(gp.get("dom_timed_out")) or 0
    timed_out2 = int_or_none(gp.get("probe_timed_out")) or 0
    dom_exit = int_or_none(gp.get("dom_exit"))
    probe_exit = int_or_none(gp.get("probe_exit"))

    if ran != 1 and not dom_raw and not probe_raw:
        return _mk_check("edge", "edge_gpu_probe", "FAIL",
                         "probe not run (msedge.exe not found or launch failed)")

    has_any_evidence = bool(dom_raw.strip() or probe_raw.strip() or debug_lines)
    if not has_any_evidence:
        return _mk_check("edge", "edge_gpu_probe", "FAIL",
                         f"probe produced no output (dom_exit={dom_exit}, probe_exit={probe_exit}, "
                         f"timed_out={timed_out}/{timed_out2})")
    if not hw_any:
        src = "software" if video_sw_dom else "no_hw_decode_evidence"
        return _mk_check("edge", "edge_gpu_probe", "FAIL",
                         f"{src}; dom_video_decode_hw=0 mediaCap_hw=0 renderer='{pr.get('renderer','')[:90]}'")

    hw_src = []
    if video_hw_dom:
        hw_src.append("dom")
    if mc_hw:
        hw_src.append("mediaCaps:" + ",".join(mc_hw[:3]))
    if debug_hw:
        hw_src.append("log")
    detail = (
        f"hw_decode=1(src={';'.join(hw_src)}) d3d11={1 if d3d11_any else 0} "
        f"adreno={1 if adreno_any else 0} renderer='{pr.get('renderer','')[:100]}' "
        f"vendor='{pr.get('vendor','')[:40]}' mse={pr.get('mse',0)} "
        f"mse_codecs={','.join(f'{k[4:]}={v}' for k, v in (pr.get('mse_codecs') or {}).items())}"
    )
    if d3d11_any and adreno_any:
        st = "PASS"
    else:
        st = "WARN"
        detail += " (partial GPU evidence)"
    return _mk_check("edge", "edge_gpu_probe", st, detail)


def analyze_payload(data: dict[str, Any], frames: int | None = None) -> dict[str, Any]:
    frames = int(frames if frames is not None else (int_or_none(data.get("frames")) or 60))
    checks: list[dict[str, str]] = []

    addtype_err = str(data.get("addtype_err") or "").strip()
    exc = str(data.get("exc") or "").strip()
    if addtype_err or exc:
        checks.append(_mk_check(
            "remote", "csharp_compile", "FAIL",
            ("addtype_err=" + addtype_err[:160] if addtype_err else "") +
            (" exc=" + exc[:160] if exc else ""),
        ))
    else:
        checks.append(_mk_check("remote", "csharp_compile", "PASS", "inline C# compiled"))

    edge = data.get("edge") if isinstance(data.get("edge"), dict) else {}
    edge_found = bool(int_or_none(edge.get("found")))
    if edge_found:
        checks.append(_mk_check(
            "edge", "edge_located", "PASS",
            f"path={edge.get('path','')} version={edge.get('version','')} source={edge.get('source','')}",
        ))
    else:
        checks.append(_mk_check("edge", "edge_located", "FAIL", "msedge.exe not found"))

    rows, _ = _scan_policy_rows(data.get("policies"))
    checks.append(_eval_policy(rows))
    checks.append(_eval_video_capture(rows))
    checks.append(_eval_extensions(data.get("extensions")))

    recs = parse_records(as_list(data.get("caps_lines")) + as_list(data.get("vp_lines")))
    caps: dict[str, str] = {}
    vp_by_case: dict[str, dict[str, str]] = {}
    vp_by_mode: dict[str, dict[str, str]] = {}
    for tag, kv in recs:
        if tag == "CAPS" and not caps:
            caps = _expand_notes_kv(kv)
        elif tag == "VP60":
            if kv.get("case"):
                vp_by_case[kv["case"]] = kv
            if kv.get("mode"):
                vp_by_mode[kv["mode"].upper()] = kv

    checks.append(_eval_gpu_probe(data, caps))

    caps_status = str(caps.get("status") or "").upper()
    adapter = str(caps.get("adapter") or "")
    vendor = str(caps.get("vendor") or "")
    device = str(caps.get("device") or "")
    if caps_status != "OK" or not caps:
        checks.append(_mk_check("d3d11", "d3d11_adapter", "FAIL",
                                f"caps status={caps_status or 'missing'} notes={caps.get('notes','')[:160]}"))
    elif re.search(r"Adreno|750", adapter, re.I) or (vendor.lower() == "0x5143" and adapter):
        checks.append(_mk_check("d3d11", "d3d11_adapter", "PASS",
                                f"adapter={adapter} vendor={vendor} device={device} "
                                f"vram_mb={caps.get('vram_mb','?')} shared_mb={caps.get('shared_mb','?')}"))
    else:
        checks.append(_mk_check("d3d11", "d3d11_adapter", "WARN",
                                f"adapter={adapter or 'empty'} vendor={vendor} device={device} (no Adreno 750 match)"))

    profiles = int_or_none(caps.get("profiles")) or 0
    nv12_p = int_or_none(caps.get("nv12_profiles")) or 0
    p010_p = int_or_none(caps.get("p010_profiles")) or 0
    fl = str(caps.get("fl") or "?")
    vc1 = str(caps.get("vc1") or "?")
    if caps_status != "OK" or profiles <= 0 or nv12_p <= 0:
        checks.append(_mk_check("d3d11", "d3d11_video_caps", "FAIL",
                                f"profiles={profiles} nv12={nv12_p} p010={p010_p} fl={fl} vc1={vc1}"))
    elif p010_p <= 0:
        checks.append(_mk_check("d3d11", "d3d11_video_caps", "WARN",
                                f"profiles={profiles} nv12={nv12_p} p010={p010_p} (P010 profile absent) fl={fl} vc1={vc1}"))
    else:
        checks.append(_mk_check("d3d11", "d3d11_video_caps", "PASS",
                                f"profiles={profiles} nv12={nv12_p} p010={p010_p} fl={fl} vc1={vc1}"))

    mf = data.get("mf") if isinstance(data.get("mf"), dict) else {}
    mft_n = mf.get("mft_native") if isinstance(mf.get("mft_native"), dict) else {}
    mft_x = mf.get("mft_x86") if isinstance(mf.get("mft_x86"), dict) else {}
    native_ok = bool(int_or_none(mft_n.get("exists")))
    x86_ok = bool(int_or_none(mft_x.get("exists")))
    clsid_ok = bool(int_or_none(mf.get("clsid_registered")))
    trans_ok = bool(int_or_none(mf.get("transform_registered")))
    env_map = data.get("env_gpu_video") if isinstance(data.get("env_gpu_video"), dict) else {}
    env_ok = all(str(env_map.get(k, "")).strip() == "1" for k in (
        "ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE", "ADRENO_D3D11_VIDEO_ZC", "ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA"))
    if native_ok and clsid_ok:
        checks.append(_mk_check(
            "d3d11", "mf_d3d11va_ready", "PASS",
            f"mft_native=1 mft_x86={1 if x86_ok else 0} clsid=1 transform={1 if trans_ok else 0} "
            f"env_ok={1 if env_ok else 0} server={str(mf.get('clsid_server') or '')[:80]}",
        ))
    else:
        checks.append(_mk_check(
            "d3d11", "mf_d3d11va_ready", "WARN",
            f"mft_native={1 if native_ok else 0} clsid={1 if clsid_ok else 0} transform={1 if trans_ok else 0} "
            f"env_ok={1 if env_ok else 0} server={str(mf.get('clsid_server') or '')[:80]}",
        ))

    sdr_rec = vp_by_case.get(SDR_CASE) or vp_by_mode.get("SDR")
    hdr_rec = vp_by_case.get(HDR_CASE) or vp_by_mode.get("HDR10")
    checks.append(evaluate_vp60(sdr_rec, frames, "sdr_nv12_to_bgra_4k60"))
    checks.append(evaluate_vp60(hdr_rec, frames, "hdr_p010_to_r10_4k60"))

    umd = data.get("umd_log") if isinstance(data.get("umd_log"), dict) else {}
    iris = data.get("iris_log") if isinstance(data.get("iris_log"), dict) else {}
    umd_err = int_or_none(umd.get("error_count")) or 0
    iris_err = int_or_none(iris.get("error_count")) or 0
    umd_errs = [str(x) for x in as_list(umd.get("errors"))]
    iris_errs = [str(x) for x in as_list(iris.get("errors"))]
    umd_detail = f"delta_bytes={umd.get('delta_bytes', 0)} lines={umd.get('delta_lines', 0)} errors={umd_err}"
    if umd_errs:
        umd_detail += " | " + umd_errs[0][:150]
    checks.append(_mk_check("logs", "adreno_d3d11_umd_clean",
                            "PASS" if umd_err == 0 else "FAIL", umd_detail))
    iris_detail = f"delta_bytes={iris.get('delta_bytes', 0)} lines={iris.get('delta_lines', 0)} errors={iris_err}"
    if iris_errs:
        iris_detail += " | " + iris_errs[0][:150]
    checks.append(_mk_check("logs", "winsheng_iris_clean",
                            "PASS" if iris_err == 0 else "FAIL", iris_detail))

    counts = {"PASS": 0, "WARN": 0, "FAIL": 0}
    for c in checks:
        counts[c["status"]] = counts.get(c["status"], 0) + 1
    overall = "FAIL" if counts["FAIL"] > 0 else ("WARN" if counts["WARN"] > 0 else "PASS")
    return {
        "checks": checks,
        "counts": counts,
        "overall": overall,
        "caps": caps,
        "vp_records": vp_by_case,
        "vp_by_mode": vp_by_mode,
        "recs": recs,
        "parsed": {
            "edge": edge,
            "policies": rows,
            "gpu_dom": parse_edge_gpu_text(str((data.get("gpu_probe") or {}).get("dom_text") or "")),
            "probe": parse_probe_dom(str((data.get("gpu_probe") or {}).get("probe_out") or "")),
        },
    }


# ==========================================================================
# Tune evaluator (apply / revert records)
# ==========================================================================
def analyze_tune_payload(data: dict[str, Any], expected_mode: str) -> dict[str, Any]:
    lines = as_list(data.get("lines"))
    recs = parse_records(lines)
    checks: list[dict[str, str]] = []
    any_fail_lines = [kv for _, kv in recs if str(kv.get("status") or "").upper() == "FAIL"]

    if "json_error" in data:
        checks.append(_mk_check("tune", "remote_json", "FAIL", str(data.get("json_error"))[:160]))
    else:
        checks.append(_mk_check("tune", "remote_json", "PASS", "tune payload parsed"))

    if expected_mode == "apply":
        pol_edge = None
        pol_chrome = None
        shortcut = None
        mf_line = None
        profile_safe = None
        for tag, kv in recs:
            if tag != "TUNE":
                continue
            kind = str(kv.get("kind") or "")
            product = str(kv.get("product") or "")
            if kind == "policy" and product == "Edge":
                pol_edge = kv
            elif kind == "policy" and product == "Chrome":
                pol_chrome = kv
            elif kind == "shortcut":
                shortcut = kv
            elif kind == "mf_d3d11va":
                mf_line = kv
            elif kind == "profile_safe":
                profile_safe = kv

        if pol_edge and str(pol_edge.get("status")).upper() == "OK" and str(pol_edge.get("hw_after")) == "1":
            checks.append(_mk_check("tune", "tune_policy_edge", "PASS",
                                    f"key={pol_edge.get('key','')} hw_before={pol_edge.get('hw_before','')} hw_after=1"))
        else:
            checks.append(_mk_check("tune", "tune_policy_edge", "FAIL",
                                    f"Edge policy not applied: {pol_edge}"))

        if pol_chrome and str(pol_chrome.get("status")).upper() == "SKIP":
            checks.append(_mk_check("tune", "tune_policy_chrome", "PASS", "Chrome not installed; skipped"))
        elif pol_chrome and str(pol_chrome.get("status")).upper() == "OK" and str(pol_chrome.get("hw_after")) == "1":
            checks.append(_mk_check("tune", "tune_policy_chrome", "PASS",
                                    f"key={pol_chrome.get('key','')} hw_after=1"))
        else:
            checks.append(_mk_check("tune", "tune_policy_chrome", "FAIL",
                                    f"Chrome policy handling failed: {pol_chrome}"))

        if shortcut and str(shortcut.get("status")).upper() == "OK" and str(shortcut.get("exists")) == "1":
            checks.append(_mk_check("tune", "tune_shortcut", "PASS", f"path={shortcut.get('path','')}"))
        elif shortcut and str(shortcut.get("status")).upper() == "SKIP":
            checks.append(_mk_check("tune", "tune_shortcut", "WARN", f"skipped: {shortcut.get('notes','')}"))
        else:
            checks.append(_mk_check("tune", "tune_shortcut", "FAIL", f"shortcut not created: {shortcut}"))

        if int_or_none(data.get("backup_written")) == 1:
            checks.append(_mk_check("tune", "tune_backup", "PASS",
                                    f"backup={data.get('backup_path','')}"))
        else:
            checks.append(_mk_check("tune", "tune_backup", "FAIL",
                                    f"backup_written={data.get('backup_written')} err={str(data.get('backup_err',''))[:120]}"))

        if mf_line and str(mf_line.get("status")).upper() == "OK":
            checks.append(_mk_check("tune", "mf_d3d11va", "PASS",
                                    f"mft_native={mf_line.get('mft_native')} clsid={mf_line.get('clsid')} env_ok={mf_line.get('env_ok')}"))
        elif mf_line and str(mf_line.get("status")).upper() == "WARN":
            checks.append(_mk_check("tune", "mf_d3d11va", "WARN",
                                    f"mft_native={mf_line.get('mft_native')} clsid={mf_line.get('clsid')} env_ok={mf_line.get('env_ok')}"))
        else:
            checks.append(_mk_check("tune", "mf_d3d11va", "FAIL", "MF D3D11VA check line missing"))

        if profile_safe and str(profile_safe.get("profile_touched")) == "0":
            checks.append(_mk_check("tune", "profile_safe", "PASS",
                                    "no user profile files or existing shortcuts modified"))
        else:
            checks.append(_mk_check("tune", "profile_safe", "WARN", "profile_safe line missing"))
    elif expected_mode == "revert":
        pol_lines = [kv for tag, kv in recs if tag == "TUNE" and str(kv.get("kind") or "") == "policy"]
        sc_lines = [kv for tag, kv in recs if tag == "TUNE" and str(kv.get("kind") or "") == "shortcut"]
        bak_lines = [kv for tag, kv in recs if tag == "TUNE" and str(kv.get("kind") or "") == "backup"]
        profile_lines = [kv for tag, kv in recs if tag == "TUNE" and str(kv.get("kind") or "") == "profile_safe"]

        if any(str(kv.get("notes") or "") == "backup_missing" for _, kv in recs):
            checks.append(_mk_check("tune", "revert_backup", "FAIL", "backup missing (nothing to revert)"))
        elif bak_lines and str(bak_lines[-1].get("status")).upper() == "OK" and str(bak_lines[-1].get("removed")) == "1":
            checks.append(_mk_check("tune", "revert_backup", "PASS", "backup removed after full revert"))
        elif bak_lines and str(bak_lines[-1].get("status")).upper() == "WARN":
            checks.append(_mk_check("tune", "revert_backup", "WARN",
                                    f"reverted but backup kept: {bak_lines[-1].get('notes','')}"))
        elif bak_lines and str(bak_lines[-1].get("status")).upper() == "SKIP":
            checks.append(_mk_check("tune", "revert_backup", "FAIL", "revert incomplete; backup kept for retry"))
        else:
            checks.append(_mk_check("tune", "revert_backup", "FAIL", f"no backup record: {recs}"))

        if not pol_lines:
            checks.append(_mk_check("tune", "revert_policies", "FAIL", "no policy restore records"))
        else:
            bad = []
            for kv in pol_lines:
                st = str(kv.get("status") or "").upper()
                hw_ex = int_or_none(kv.get("hw_existed")) or 0
                after = str(kv.get("hw_after") or "")
                if st != "OK":
                    bad.append(f"{kv.get('product')}:{st}")
                elif hw_ex == 0 and after != "unset":
                    bad.append(f"{kv.get('product')}:not_removed({after})")
                elif hw_ex == 1 and after in ("", "unset"):
                    bad.append(f"{kv.get('product')}:not_restored")
            if bad:
                checks.append(_mk_check("tune", "revert_policies", "FAIL", " ".join(bad)))
            else:
                detail = "; ".join(
                    f"{kv.get('product')}:hw_existed={kv.get('hw_existed')},hw_after={kv.get('hw_after')},key_removed={kv.get('key_removed','0')}"
                    for kv in pol_lines
                )
                checks.append(_mk_check("tune", "revert_policies", "PASS", detail))

        if not sc_lines:
            checks.append(_mk_check("tune", "revert_shortcuts", "PASS", "no shortcut entries in backup"))
        else:
            bad = [kv for kv in sc_lines if str(kv.get("status") or "").upper() == "FAIL"]
            skip = [kv for kv in sc_lines if str(kv.get("status") or "").upper() == "SKIP"]
            if bad:
                checks.append(_mk_check("tune", "revert_shortcuts", "FAIL", f"{len(bad)} shortcut revert failures"))
            elif skip:
                checks.append(_mk_check("tune", "revert_shortcuts", "WARN",
                                        f"skipped: {skip[0].get('notes','')} path={skip[0].get('path','')}"))
            else:
                detail = "; ".join(
                    f"path={kv.get('path','')},removed={kv.get('removed','0')}" for kv in sc_lines
                )
                checks.append(_mk_check("tune", "revert_shortcuts", "PASS", detail))

        if profile_lines and str(profile_lines[-1].get("profile_touched")) == "0":
            checks.append(_mk_check("tune", "profile_safe", "PASS",
                                    "no user profile files or existing shortcuts modified"))
        else:
            checks.append(_mk_check("tune", "profile_safe", "WARN", "profile_safe line missing"))
    else:
        checks.append(_mk_check("tune", "mode", "FAIL", f"unknown tune mode {expected_mode}"))

    counts = {"PASS": 0, "WARN": 0, "FAIL": 0}
    for c in checks:
        counts[c["status"]] = counts.get(c["status"], 0) + 1
    overall = "FAIL" if counts["FAIL"] > 0 else ("WARN" if counts["WARN"] > 0 else "PASS")
    return {"checks": checks, "counts": counts, "overall": overall, "recs": recs}


# ==========================================================================
# Reporting
# ==========================================================================
def render_tune_report(data: dict[str, Any], analysis: dict[str, Any], mode: str) -> None:
    print("\n" + "=" * 78)
    print(f"EDGE 4K60 TUNE ({mode.upper()}) - {data.get('computer', '?')} ts={data.get('ts', '?')}")
    print("=" * 78)
    if mode == "apply":
        print(f"  is_admin={data.get('is_admin', 0)} edge={data.get('edge_exe', '')}")
        print(f"  shortcut={data.get('shortcut_path', '')}")
        print(f"  backup={data.get('backup_path', '')} written={data.get('backup_written', 0)}")
    for tag, kv in parse_records(data.get("lines")):
        if tag != "TUNE":
            continue
        kind = kv.get("kind", "")
        if kind:
            print(f"  TUNE {kind:<13} {kv}")
        else:
            print(f"  TUNE {kv}")
    print("  Scorecard:")
    for c in analysis["checks"]:
        print(f"    {c['item']:<24} {c['status']:<6} {c['detail']}")
    counts = analysis["counts"]
    print(f"  Overall: {analysis['overall']} (PASS={counts.get('PASS',0)} WARN={counts.get('WARN',0)} FAIL={counts.get('FAIL',0)})")


def render_report(data: dict[str, Any], analysis: dict[str, Any], verbose: bool = False) -> None:
    print("\n" + "=" * 78)
    print("EDGE 4K60 LIVE INSPECTION + D3D11 VIDEO PROCESSOR STRESS")
    print("=" * 78)
    print(f"Tablet: {data.get('computer', '?')}  user={data.get('user', '?')}  PS={data.get('psver', '?')}  "
          f"is64={data.get('is64', '?')}  frames={data.get('frames', '?')}  ts={data.get('ts', '?')}")

    edge = data.get("edge") if isinstance(data.get("edge"), dict) else {}
    print("\n[1] Browser / Edge inspection")
    print(f"  msedge.exe : found={edge.get('found', 0)} path={edge.get('path', '')} "
          f"version={edge.get('version', '')} source={edge.get('source', '')}")
    chrome = data.get("chrome") if isinstance(data.get("chrome"), dict) else {}
    if int_or_none(chrome.get("found")):
        print(f"  chrome.exe : path={chrome.get('path', '')} version={chrome.get('version', '')}")
    print("  Policies (HardwareAccelerationModeEnabled / VideoCaptureAllowed):")
    for r in analysis["parsed"]["policies"]:
        hv = r["hw_accel"] if r["hw_accel"] is not None else "unset"
        vc = r["video_capture"] if r["video_capture"] is not None else "unset"
        print(f"    {r['product']:<6} {r['scope']:<10} exists={r['exists']} hw_accel={hv} video_capture={vc}")
    print("  Media extensions:")
    for e in as_list(data.get("extensions")):
        if not isinstance(e, dict):
            continue
        pkgs = as_list(e.get("packages"))
        vers = ", ".join(
            f"{p.get('name', '')}@{p.get('version', '')}" for p in pkgs if isinstance(p, dict)
        )
        if not vers:
            fh = as_list(e.get("folders"))
            vers = ", ".join(str(x) for x in fh[:2])
        print(f"    {str(e.get('key', '')):<4} expected={str(e.get('expected', '')):<32} "
              f"found={e.get('found', 0)} {vers}")
    ls = data.get("local_state") if isinstance(data.get("local_state"), dict) else {}
    print(f"  Edge Local State: exists={ls.get('exists', 0)} size={ls.get('size', 0)} "
          f"profiles={ls.get('profile_count', 0)} matches={as_list(ls.get('matches'))}")
    gp = data.get("gpu_probe") if isinstance(data.get("gpu_probe"), dict) else {}
    domp = analysis["parsed"]["gpu_dom"]
    pr = analysis["parsed"]["probe"]
    print(f"  Headless GPU probe (timeout={gp.get('timeout_ms', EDGE_PROBE_TIMEOUT_MS)} ms): "
          f"ran={gp.get('ran', 0)} dom_timed_out={gp.get('dom_timed_out', 0)} "
          f"probe_timed_out={gp.get('probe_timed_out', 0)} dom_len={gp.get('dom_len', 0)} "
          f"probe_len={gp.get('probe_len', len(str(gp.get('probe_out') or '')))} "
          f"cleanup={gp.get('temp_cleanup', 0)}")
    print(f"    edge://gpu DOM : video_decode_hw={int(domp['video_decode_hw'])} "
          f"video_decode_sw={int(domp['video_decode_sw'])} video_encode_hw={int(domp['video_encode_hw'])} "
          f"d3d11={int(domp['d3d11_present'])} adreno750={int(domp['adreno_present'])} "
          f"vendor_ids={domp['vendor_ids']} device_ids={domp['device_ids']}")
    if domp["gl_renderer"]:
        print(f"    GL_RENDERER    : {domp['gl_renderer']}")
    print(f"    WebGL/MSE probe: WEBGL={pr['webgl']} VENDOR='{pr['vendor'][:60]}' "
          f"RENDERER='{pr['renderer'][:110]}' MSE={pr['mse']} CODECS={pr['mse_codecs']}")
    if pr["media_caps"]:
        print("    mediaCapabilities 4K60 (supported/smooth/powerEfficient): " +
              ", ".join(f"{k}={v.get('raw', '?')}" for k, v in pr["media_caps"].items()))
    print(f"    debug log lines: {gp.get('debug_log_count', 0)} "
          f"(selected {len(as_list(gp.get('debug_lines')))})")
    mf = data.get("mf") if isinstance(data.get("mf"), dict) else {}
    mftn = mf.get("mft_native") if isinstance(mf.get("mft_native"), dict) else {}
    envs = data.get("env_gpu_video") if isinstance(data.get("env_gpu_video"), dict) else {}
    print(f"  Media Foundation: mft_native={mftn.get('exists', 0)} "
          f"version={mftn.get('version', '')} clsid={mf.get('clsid_registered', 0)} "
          f"transform={mf.get('transform_registered', 0)} env={envs}")
    if verbose:
        for line in domp["excerpts"][:10]:
            print("    [gpu-dom] " + line)
        for line in as_list(gp.get("debug_lines"))[:20]:
            print("    [debug] " + str(line)[:220])

    print("\n[2] D3D11 adapter / decoder caps + 4K60 VideoProcessorBlt stress")
    caps = analysis["caps"]
    print(f"  CAPS: status={caps.get('status', '?')} adapter={caps.get('adapter', '')} "
          f"vendor={caps.get('vendor', '')} device={caps.get('device', '')} fl={caps.get('fl', '')} "
          f"profiles={caps.get('profiles', '')} nv12={caps.get('nv12_profiles', '')} "
          f"p010={caps.get('p010_profiles', '')} vc1={caps.get('vc1', '')}")
    vp_rows = [kv for tag, kv in analysis["recs"] if tag == "VP60"]
    if vp_rows:
        print("  Case                                        Frames  SubmitFPS  E2EFPS  ms/frame  "
              "ProcCPU%  SysCPU%  BLT(ok/fail)     NZ   CS      Status")
        for kv in vp_rows:
            print(f"  {str(kv.get('case', '?')):<42} {str(kv.get('frames', '?')):>4}   "
                  f"{parse_float(kv.get('submit_fps')):>7.2f}  {parse_float(kv.get('e2e_fps')):>6.2f}  "
                  f"{parse_float(kv.get('ms_per_frame')):>7.2f}  "
                  f"{parse_float(kv.get('proc_cpu_pct')):>7.2f}  "
                  f"{parse_float(kv.get('sys_cpu_pct')):>6.2f}  "
                  f"{(str(kv.get('blt_ok', '0')) + '/' + str(kv.get('blt_fail', '0'))):>10}  "
                  f"{str(kv.get('nz', '0')):>6}  {str(kv.get('cs_mode', '-')):<7} "
                  f"{str(kv.get('status', '?'))}")
            if verbose:
                print(f"      head={kv.get('head', '')} cores={kv.get('cores', '?')} "
                      f"proc_cpu_cores={kv.get('proc_cpu_cores', '?')} cs_in={kv.get('cs_in', '')} "
                      f"cs_out={kv.get('cs_out', '')} notes={kv.get('notes', '')}")
    else:
        print("  No VP60 records returned.")

    print("\n[3] Driver logs (delta after benchmark)")
    for label, key in (("adreno_d3d11_umd.log", "umd_log"), ("winsheng_iris.log", "iris_log")):
        lg = data.get(key) if isinstance(data.get(key), dict) else {}
        print(f"  {label:<24} exists={lg.get('exists', 0)} delta_bytes={lg.get('delta_bytes', 0)} "
              f"delta_lines={lg.get('delta_lines', 0)} errors={lg.get('error_count', 0)}")
        errs = as_list(lg.get("errors"))
        for e in errs[:8]:
            print(f"    [ERROR] {str(e)[:220]}")
        keys = as_list(lg.get("key_lines"))
        show_keys = keys if (verbose or errs) else keys[-4:]
        for k in show_keys[:14]:
            print(f"    [line ] {str(k)[:220]}")
        if verbose and len(keys) > 14:
            print(f"    ... ({len(keys) - 14} more key lines)")

    print("\n[4] Scorecard")
    print(f"  {'Section':<9} {'Item':<28} {'Status':<6} Detail")
    for c in analysis["checks"]:
        print(f"  {c['section']:<9} {c['item']:<28} {c['status']:<6} {c['detail']}")
    counts = analysis["counts"]
    print(f"\nOverall: {analysis['overall']}  "
          f"(PASS={counts.get('PASS', 0)} WARN={counts.get('WARN', 0)} FAIL={counts.get('FAIL', 0)})")


# ==========================================================================
# Live runners (only used when not in --self-test)
# ==========================================================================
def run_live(ip: str, frames: int, timeout: float, verbose: bool,
             tune_edge: bool = False, revert_edge: bool = False) -> int:
    rc_tune = 0
    if revert_edge:
        print(f"[tune] Requesting reversible Edge 4K60 revert from http://{ip}:{TABLET_PORT}{RUN_PATH} ...")
        try:
            data = collect_payload(ip, "revert", build_tune_ps("revert"), timeout)
            res = analyze_tune_payload(data, "revert")
            render_tune_report(data, res, "revert")
            return 0 if res["overall"] != "FAIL" else 1
        except Exception as e:
            print(f"[tune] ERROR: {e}")
            return 1

    if tune_edge:
        print(f"[tune] Applying safe reversible Edge 4K60 tuning on {ip} ...")
        try:
            data = collect_payload(ip, "tune", build_tune_ps("apply"), timeout)
            res = analyze_tune_payload(data, "apply")
            render_tune_report(data, res, "apply")
            if res["overall"] == "FAIL":
                rc_tune = 1
                print("[tune] WARNING: tune reported FAIL; continuing with live inspection.")
            else:
                print("[tune] Tuning applied; running full live inspection + 4K60 stress ...")
        except Exception as e:
            print(f"[tune] ERROR: {e}")
            return 1

    ps = build_inspect_ps(frames)
    print(f"[live] POST http://{ip}:{TABLET_PORT}{RUN_PATH} ({len(ps)} chars, frames={frames}, "
          f"timeout={timeout:.0f}s, Edge probe timeout={EDGE_PROBE_TIMEOUT_MS} ms) ...")
    t0 = time.time()
    try:
        data = collect_payload(ip, "live", ps, timeout)
    except Exception as e:
        print(f"[live] ERROR: {e}")
        return 1
    elapsed = time.time() - t0
    print(f"[live] Response parsed in {elapsed:.2f}s")
    analysis = analyze_payload(data, frames=frames)
    render_report(data, analysis, verbose=verbose)
    rc_live = 0 if analysis["overall"] != "FAIL" else 1
    return 1 if (rc_tune or rc_live) else 0


# ==========================================================================
# Offline self-test utilities
# ==========================================================================
def _strip_cs_literals(code: str) -> str:
    out: list[str] = []
    i = 0
    n = len(code)
    while i < n:
        c = code[i]
        if c == "/" and i + 1 < n and code[i + 1] == "/":
            j = code.find("\n", i)
            if j < 0:
                break
            i = j
            continue
        if c == "/" and i + 1 < n and code[i + 1] == "*":
            j = code.find("*/", i + 2)
            if j < 0:
                break
            i = j + 2
            continue
        if c == '"':
            i += 1
            while i < n:
                if code[i] == "\\":
                    i += 2
                    continue
                if code[i] == '"':
                    i += 1
                    break
                i += 1
            out.append('""')
            continue
        if c == "'":
            i += 1
            while i < n:
                if code[i] == "\\":
                    i += 2
                    continue
                if code[i] == "'":
                    i += 1
                    break
                i += 1
            out.append("''")
            continue
        out.append(c)
        i += 1
    return "".join(out)


def _strip_ps_literals(ps: str) -> str:
    s = re.sub(r"@'\s*\r?\n.*?\r?\n'@", "''", ps, flags=re.S)
    s = re.sub(r'@"\s*\r?\n.*?\r?\n"@', '""', s, flags=re.S)
    out: list[str] = []
    i = 0
    n = len(s)
    while i < n:
        c = s[i]
        if c == "#":
            j = s.find("\n", i)
            if j < 0:
                break
            i = j
            continue
        if c == "'":
            i += 1
            while i < n:
                if s[i] == "'":
                    if i + 1 < n and s[i + 1] == "'":
                        i += 2
                        continue
                    i += 1
                    break
                i += 1
            out.append("''")
            continue
        if c == '"':
            i += 1
            while i < n:
                if s[i] == "`":
                    i += 2
                    continue
                if s[i] == '"':
                    if i + 1 < n and s[i + 1] == '"':
                        i += 2
                        continue
                    i += 1
                    break
                i += 1
            out.append('""')
            continue
        out.append(c)
        i += 1
    return "".join(out)


def check_balanced(code: str, strip_fn: Any) -> tuple[bool, dict[str, int]]:
    s = strip_fn(code)
    pairs = {"}": "{", ")": "(", "]": "["}
    stack: list[str] = []
    counts = {"{": 0, "}": 0, "(": 0, ")": 0, "[": 0, "]": 0}
    for ch in s:
        if ch in "{([":
            stack.append(ch)
            counts[ch] += 1
        elif ch in "})]":
            counts[ch] += 1
            if not stack or stack[-1] != pairs[ch]:
                return False, counts
            stack.pop()
    return (len(stack) == 0), counts


def _expand_notes_kv(kv: dict[str, str]) -> dict[str, str]:
    out = dict(kv)
    notes = str(kv.get("notes") or "")
    for part in notes.split(";"):
        if "=" in part:
            k, v = part.split("=", 1)
            k = k.strip()
            v = v.strip()
            if k and k not in out:
                out[k] = v
    return out


# ==========================================================================
# Offline self-test fixtures
# ==========================================================================
def _synth_dom_hw() -> str:
    return (
        '<html><body><div id="content"><h1>Graphics Feature Status</h1>'
        '<div><span class="feature-name">Canvas</span>'
        '<span class="feature-status">Hardware accelerated</span></div>'
        '<div><span class="feature-name">Video Decode</span>'
        '<span class="feature-status">Hardware accelerated</span></div>'
        '<div><span class="feature-name">Video Encode</span>'
        '<span class="feature-status">Hardware accelerated</span></div>'
        '<h2>GPU0</h2><table><tr><td>VENDOR</td><td>= 0x5143</td></tr>'
        '<tr><td>DEVICE</td><td>= 0x43051401</td></tr></table>'
        '<div>GL_RENDERER: ANGLE (Qualcomm, Adreno (TM) 750 GPU (0x00000514), '
        'Direct3D11 vs_5_0 ps_5_0, D3D11)</div>'
        '<div>Direct3D 11</div><div>Adreno (TM) 750</div>'
        '</div></body></html>'
    )


def _synth_dom_sw() -> str:
    return (
        '<html><body><div><span>Video Decode</span>'
        '<span>Software only</span></div>'
        '<div>Direct3D 11</div><div>SwiftShader</div></body></html>'
    )


def _synth_probe_out() -> str:
    return (
        '<html><body><pre id="out">WEBGL=1\n'
        'VENDOR=Qualcomm\n'
        'RENDERER=ANGLE (Qualcomm, Adreno (TM) 750 GPU (0x00000514), Direct3D11 vs_5_0 ps_5_0, D3D11)\n'
        'GLVERSION=WebGL 2.0 (OpenGL ES 3.0 Chromium)\n'
        'MSE=1\nMSE_H264=1\nMSE_HEVC=1\nMSE_VP9=1\nMSE_AV1=1\nCAN_H264=probably\n'
        'MC_H264_4K60=1/1/1\nMC_HEVC_4K60=1/1/1\nMC_VP9_4K60=1/1/1\nMC_AV1_4K60=1/1/1\n'
        '</pre></body></html>'
    )


def _synth_vp60(case: str, mode: str, frames: int = 60, fps: float = 60.2,
                ms: float = 16.61, proc: float = 8.5, sys_cpu: float = 22.0,
                status: str = "OK", blt_ok: int = 60, blt_fail: int = 0,
                nz: int = 12000, cs_mode: str = "ctx1",
                cs_in: int = 8, cs_out: int = 0) -> str:
    e2e_ms = ms * frames
    return (
        f"VP60|case={case}|mode={mode}|width=3840|height=2160|in_fmt=103|out_fmt=87|frames={frames}|"
        f"blt_ok={blt_ok}|blt_fail={blt_fail}|first_hr=0x00000000|map_hr=0x00000000|"
        f"nz={nz}|head=00ff00ff|submit_ms=2.10|submit_fps=28571.43|"
        f"e2e_ms={e2e_ms:.2f}|e2e_fps={fps:.2f}|ms_per_frame={ms:.2f}|"
        f"proc_cpu_ms=85.00|proc_cpu_pct={proc:.2f}|proc_cpu_cores=0.68|"
        f"sys_cpu_ms=220.00|sys_cpu_pct={sys_cpu:.2f}|cores=8|"
        f"cs_mode={cs_mode}|cs_in={cs_in}|cs_out={cs_out}|status={status}|notes=ok"
    )


def _synth_caps_ok() -> str:
    return (
        "CAPS|status=OK|notes=dev_hr=0x00000000;fl=0xB000;ptr=8;"
        "adapter=Qualcomm(R) Adreno(TM) 750 GPU;vendor=0x5143;device=0x43051401;"
        "vram_mb=4096;shared_mb=8192;vd=0x00000000;vc=0x00000000;vc1=0x00000000;"
        "profiles=7;nv12_profiles=7;p010_profiles=4;pf=0:1/1,1:1/1"
    )


def _synth_payload(frames: int = 60) -> dict[str, Any]:
    return {
        "ts": "2026-12-30 12:00:00",
        "computer": "CAIHONG",
        "user": "caihong",
        "psver": "5.1",
        "is64": 1,
        "frames": frames,
        "addtype_err": "",
        "exc": "",
        "caps_lines": [_synth_caps_ok()],
        "vp_lines": [
            _synth_vp60(SDR_CASE, "SDR", frames, cs_in=8, cs_out=0),
            _synth_vp60(HDR_CASE, "HDR10", frames, fps=60.1, ms=16.64,
                        proc=9.1, sys_cpu=24.5, cs_in=13, cs_out=12),
        ],
        "edge": {
            "found": 1,
            "path": r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
            "version": "143.0.0.0",
            "size": 123456,
            "source": "candidate",
            "exe": "msedge.exe",
        },
        "chrome": {"found": 0, "path": "", "version": "", "size": 0, "source": ""},
        "policies": [
            {"product": "Edge", "scope": "HKLM", "path": r"HKLM:\SOFTWARE\Policies\Microsoft\Edge",
             "exists": 1, "hw_accel": 1, "video_capture": 1,
             "values": {"HardwareAccelerationModeEnabled": "1", "VideoCaptureAllowed": "1"}},
            {"product": "Edge", "scope": "HKCU", "path": r"HKCU:\SOFTWARE\Policies\Microsoft\Edge",
             "exists": 0, "hw_accel": None, "video_capture": None, "values": {}},
            {"product": "Edge", "scope": "HKLM_WOW64",
             "path": r"HKLM:\SOFTWARE\WOW6432Node\Policies\Microsoft\Edge",
             "exists": 0, "hw_accel": None, "video_capture": None, "values": {}},
            {"product": "Chrome", "scope": "HKLM", "path": r"HKLM:\SOFTWARE\Policies\Google\Chrome",
             "exists": 0, "hw_accel": None, "video_capture": None, "values": {}},
            {"product": "Chrome", "scope": "HKCU", "path": r"HKCU:\SOFTWARE\Policies\Google\Chrome",
             "exists": 0, "hw_accel": None, "video_capture": None, "values": {}},
            {"product": "Chrome", "scope": "HKLM_WOW64",
             "path": r"HKLM:\SOFTWARE\WOW6432Node\Policies\Google\Chrome",
             "exists": 0, "hw_accel": None, "video_capture": None, "values": {}},
        ],
        "extensions": [
            {"key": "AV1", "expected": "Microsoft.AV1VideoExtension", "found": 1,
             "packages": [{"name": "Microsoft.AV1VideoExtension", "version": "1.2.3.0", "status": "Ok"}],
             "folders": []},
            {"key": "VP9", "expected": "Microsoft.VP9VideoExtensions", "found": 1,
             "packages": [{"name": "Microsoft.VP9VideoExtensions", "version": "1.0.0.0", "status": "Ok"}],
             "folders": []},
            {"key": "HEVC", "expected": "Microsoft.HEVCVideoExtension", "found": 1,
             "packages": [{"name": "Microsoft.HEVCVideoExtension", "version": "2.0.0.0", "status": "Ok"}],
             "folders": []},
            {"key": "WebM", "expected": "Microsoft.WebMediaExtensions", "found": 1,
             "packages": [{"name": "Microsoft.WebMediaExtensions", "version": "1.0.0.0", "status": "Ok"}],
             "folders": []},
        ],
        "local_state": {
            "exists": 1, "size": 1234, "mtime": "2026-12-30 11:00:00",
            "matches": ['"hardware_acceleration_mode_previous":true'], "profile_count": 1,
        },
        "gpu_probe": {
            "ran": 1, "timeout_ms": 15000, "dom_len": len(_synth_dom_hw()),
            "dom_text": _synth_dom_hw(), "dom_truncated": 0,
            "dom_exit": 0, "dom_timed_out": 0, "dom_err": "",
            "probe_out": _synth_probe_out(), "probe_len": len(_synth_probe_out()),
            "probe_exit": 0, "probe_timed_out": 0, "probe_err": "",
            "debug_log_count": 20,
            "debug_lines": [
                "[gpu] Video Decode: Hardware accelerated",
                "[gpu] D3D11 Adreno (TM) 750",
            ],
            "temp_cleanup": 1,
            "exe": r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
        },
        "mf": {
            "mft_native": {"path": r"C:\Windows\System32\WinQcomIrisMft.dll", "exists": 1,
                           "size": 123456, "mtime": "", "version": "2.0.0.0"},
            "mft_x86": {"path": r"C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll", "exists": 1,
                        "size": 100000, "mtime": "", "version": "2.0.0.0"},
            "clsid_server": r"C:\Windows\System32\WinQcomIrisMft.dll",
            "clsid_registered": 1,
            "transform_registered": 1,
        },
        "env_gpu_video": {
            "ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE": "1",
            "ADRENO_D3D11_VIDEO_ZC": "1",
            "ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA": "1",
        },
        "umd_log": {
            "path": UMD_LOG_WIN, "exists": 1, "before_len": 100, "after_len": 150,
            "delta_bytes": 50, "delta_lines": 2, "error_count": 0, "errors": [],
            "key_lines": ["[a740-d11] d3d11video: ZERO-COPY attached"],
        },
        "iris_log": {
            "path": IRIS_LOG_WIN, "exists": 1, "before_len": 100, "after_len": 160,
            "delta_bytes": 60, "delta_lines": 2, "error_count": 0, "errors": [],
            "key_lines": ["IRIS_OPEN ok"],
        },
    }


def _find_check(analysis: dict[str, Any], item: str) -> dict[str, str] | None:
    for c in analysis["checks"]:
        if c["item"] == item:
            return c
    return None


def _synth_tune_apply() -> dict[str, Any]:
    return {
        "ts": "2026-12-30 12:00:00",
        "mode": "apply",
        "computer": "CAIHONG",
        "is_admin": 1,
        "edge_exe": r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
        "shortcut_path": r"C:\Users\Public\Desktop\Edge-4K60-GPU.lnk",
        "backup_path": BACKUP_PATH_WIN,
        "backup_written": 1,
        "lines": [
            r"TUNE|action=apply|kind=policy|product=Edge|key=HKLM:\SOFTWARE\Policies\Microsoft\Edge|key_existed=1|hw_existed=0|hw_before=unset|hw_after=1|status=OK|notes=",
            r"TUNE|action=apply|kind=policy|product=Chrome|key=HKLM:\SOFTWARE\Policies\Google\Chrome|status=SKIP|notes=not_installed",
            r"TUNE|action=apply|kind=shortcut|path=C:\Users\Public\Desktop\Edge-4K60-GPU.lnk|exists=1|status=OK|notes=",
            "TUNE|action=apply|kind=mf_d3d11va|mft_native=1|mft_x86=1|clsid=1|env_ok=1|status=OK|notes=ADRENO_D3D11_VIDEO_ZC=1",
            "TUNE|action=apply|kind=profile_safe|profile_touched=0|status=OK|notes=no_user_profile_or_existing_shortcut_modified",
        ],
    }


def _synth_tune_revert() -> dict[str, Any]:
    return {
        "ts": "2026-12-30 12:00:00",
        "mode": "revert",
        "computer": "CAIHONG",
        "is_admin": 1,
        "lines": [
            r"TUNE|action=revert|kind=policy|product=Edge|key=HKLM:\SOFTWARE\Policies\Microsoft\Edge|hw_existed=0|hw_after=unset|key_removed=1|status=OK|notes=",
            r"TUNE|action=revert|kind=policy|product=Chrome|key=HKLM:\SOFTWARE\Policies\Google\Chrome|hw_existed=1|hw_after=1|key_removed=0|status=OK|notes=",
            r"TUNE|action=revert|kind=shortcut|path=C:\Users\Public\Desktop\Edge-4K60-GPU.lnk|removed=1|status=OK|notes=",
            "TUNE|action=revert|kind=backup|removed=1|status=OK",
            "TUNE|action=revert|kind=profile_safe|profile_touched=0|status=OK|notes=no_user_profile_or_existing_shortcut_modified",
        ],
    }


def run_self_test() -> int:
    tests: list[tuple[str, bool, str]] = []

    def run(name: str, fn: Any) -> None:
        try:
            ok, detail = fn()
        except Exception as e:  # noqa: BLE001
            ok, detail = False, f"exception: {type(e).__name__}: {e}"
        tests.append((name, bool(ok), detail))
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}" + (f" - {detail}" if detail else ""))

    print("=" * 78)
    print("SELF-TEST: test_edge_4k60_live.py (offline, no tablet connection)")
    print("=" * 78)

    def t_constants() -> tuple[bool, str]:
        ok = (
            DEFAULT_IP == "192.168.31.8"
            and API_TOKEN == "c41h0ng"
            and TABLET_PORT == 8765
            and endpoint_url(DEFAULT_IP) == "http://192.168.31.8:8765/run"
            and endpoint_url("1.2.3.4", "/") == "http://1.2.3.4:8765/"
            and build_headers()["X-Tok"] == "c41h0ng"
            and EDGE_PROBE_TIMEOUT_MS == 15000
            and abs(TARGET_MS_PER_FRAME - 16.6667) < 0.01
        )
        opener = _opener()
        proxy_attached = []
        for scheme, lst in opener.handle_open.items():
            for h in lst:
                if isinstance(h, urllib.request.ProxyHandler):
                    proxy_attached.append((scheme, getattr(h, "proxies", None)))
        direct_http = bool(opener.handle_open.get("http")) and all(
            type(h).__name__ != "ProxyHandler" for h in opener.handle_open.get("http", [])
        )
        ok = ok and not proxy_attached and direct_http
        return ok, (f"endpoint={endpoint_url(DEFAULT_IP)} proxy_attached={proxy_attached} "
                    f"direct_http={direct_http}")

    def t_records() -> tuple[bool, str]:
        recs = parse_records([
            "VP60|case=A|notes=a=b;c=1|status=OK",
            "CAPS|status=OK",
            "",
            "BADNOTAG",
        ])
        kv = recs[0][1]
        ok = (
            len(recs) == 3
            and recs[0][0] == "VP60"
            and kv.get("case") == "A"
            and kv.get("notes") == "a=b;c=1"
            and kv.get("status") == "OK"
            and recs[1][0] == "CAPS"
        )
        recs_scalar = parse_records("VP60|case=Z|mode=HDR10")
        ok = ok and len(recs_scalar) == 1 and recs_scalar[0][1].get("mode") == "HDR10"
        return ok, f"{len(recs)} records parsed"

    def t_edge_dom_hw() -> tuple[bool, str]:
        d = parse_edge_gpu_text(_synth_dom_hw())
        ok = (
            d["video_decode_hw"]
            and not d["video_decode_sw"]
            and d["video_encode_hw"]
            and d["d3d11_present"]
            and d["adreno_present"]
            and "0x5143" in d["vendor_ids"]
            and "0x43051401" in d["device_ids"]
            and "Adreno" in d["gl_renderer"]
        )
        return ok, (f"hw={d['video_decode_hw']} sw={d['video_decode_sw']} d3d11={d['d3d11_present']} "
                    f"adreno={d['adreno_present']} vendor={d['vendor_ids']} device={d['device_ids']}")

    def t_edge_dom_sw() -> tuple[bool, str]:
        d = parse_edge_gpu_text(_synth_dom_sw())
        ok = d["video_decode_sw"] and not d["video_decode_hw"] and not d["adreno_present"]
        nbsp = parse_edge_gpu_text("Video&nbsp;Decode</span><span>Hardware accelerated</span> Direct3D 11 Adreno 750")
        ok = ok and nbsp["video_decode_hw"] and nbsp["adreno_present"] and nbsp["d3d11_present"]
        plain = parse_edge_gpu_text("Video Decode: Hardware accelerated\nDirect3D 11\nAdreno (TM) 750")
        ok = ok and plain["video_decode_hw"] and plain["adreno_present"]
        return ok, f"sw={d['video_decode_sw']} nbsp_hw={nbsp['video_decode_hw']} plain_hw={plain['video_decode_hw']}"

    def t_probe_dom() -> tuple[bool, str]:
        p = parse_probe_dom(_synth_probe_out())
        mc = p["media_caps"]
        ok = (
            p["webgl"] == 1
            and "Adreno" in p["renderer"]
            and p["vendor"] == "Qualcomm"
            and p["mse"] == 1
            and p["mse_codecs"].get("MSE_AV1") == 1
            and p["mse_codecs"].get("MSE_HEVC") == 1
            and "AV1_4K60" in p["mc_hw_labels"]
            and mc["HEVC_4K60"]["power_efficient"] is True
        )
        bad = parse_probe_dom("<pre>WEBGL=0\nMSE=0\nMC_AV1_4K60=0/0/0\nMC_VP9_4K60=ERR</pre>")
        ok = ok and bad["webgl"] == 0 and bad["mse"] == 0 and not bad["mc_hw_labels"] and bad["media_caps"]["VP9_4K60"].get("error") is True
        return ok, f"webgl={p['webgl']} mse={p['mse']} codecs={p['mse_codecs']} mc_hw={p['mc_hw_labels']}"

    def t_logs() -> tuple[bool, str]:
        clean_umd = scan_log_text(
            "[a740-d11 pid=1 tid=2] d3d11video: ZERO-COPY attached\n"
            "[a740-d11 pid=1 tid=2] CreateDevice: OK", "umd")
        bad_umd = scan_log_text(
            "[a740-d11 pid=1 tid=2] CreateDevice: failed hr=0x887A0005\n"
            "[a740-d11 pid=1 tid=2] VK_ERROR_OUT_OF_DEVICE_MEMORY\n"
            "[a740-d11 pid=1 tid=2] Present failed: hr=0x887A0007", "umd")
        clean_iris = scan_log_text("IRIS_OPEN ok\nIRIS_DECODE session=1\nIRIS_CLOSE", "iris")
        bad_iris = scan_log_text("IRIS_DECODE timeout waiting HFI\nMMIO map failed\nIRIS_OPEN ok", "iris")
        ok = (clean_umd["error_count"] == 0 and clean_umd["line_count"] == 2
              and bad_umd["error_count"] == 3
              and clean_iris["error_count"] == 0 and clean_iris["line_count"] == 3
              and bad_iris["error_count"] == 2
              and bool(clean_umd["key_lines"]) and bool(clean_iris["key_lines"]))
        return ok, (f"umd_clean_err={clean_umd['error_count']} umd_bad_err={bad_umd['error_count']} "
                    f"iris_clean_err={clean_iris['error_count']} iris_bad_err={bad_iris['error_count']}")

    def t_vp60_eval() -> tuple[bool, str]:
        rec = parse_records(_synth_vp60(SDR_CASE, "SDR"))[0][1]
        ok = evaluate_vp60(rec, 60, "sdr")["status"] == "PASS"
        slow = dict(rec, e2e_fps="45.00", ms_per_frame="22.22")
        ok = ok and evaluate_vp60(slow, 60, "sdr")["status"] == "FAIL"
        slow_ms = dict(rec, e2e_fps="58.00", ms_per_frame="17.24")
        ok = ok and evaluate_vp60(slow_ms, 60, "sdr")["status"] == "FAIL"
        high_proc = dict(rec, proc_cpu_pct="60.00")
        ok = ok and evaluate_vp60(high_proc, 60, "sdr")["status"] == "FAIL"
        high_sys = dict(rec, sys_cpu_pct="95.00")
        ok = ok and evaluate_vp60(high_sys, 60, "sdr")["status"] == "FAIL"
        warn_proc = dict(rec, proc_cpu_pct="30.00")
        ok = ok and evaluate_vp60(warn_proc, 60, "sdr")["status"] == "WARN"
        warn_sys = dict(rec, sys_cpu_pct="80.00")
        ok = ok and evaluate_vp60(warn_sys, 60, "sdr")["status"] == "WARN"
        blt_fail = dict(rec, blt_fail="1", blt_ok="59", status="FAIL")
        ok = ok and evaluate_vp60(blt_fail, 60, "sdr")["status"] == "FAIL"
        nz_zero = dict(rec, nz="0")
        ok = ok and evaluate_vp60(nz_zero, 60, "sdr")["status"] == "FAIL"
        mismatch = dict(rec, frames="30")
        ok = ok and evaluate_vp60(mismatch, 60, "sdr")["status"] == "FAIL"
        ok = ok and evaluate_vp60(None, 60, "sdr")["status"] == "FAIL"
        return ok, "happy/slow/ms/cpu/blt/nz/frames/missing cases verified"

    def t_payload_happy() -> tuple[bool, str]:
        data = _synth_payload()
        a = analyze_payload(data, frames=60)
        ok = a["overall"] == "PASS" and a["counts"]["FAIL"] == 0 and a["counts"]["WARN"] == 0
        ok = ok and a["counts"]["PASS"] == len(a["checks"]) == 13
        caps = a["caps"]
        ok = ok and caps.get("adapter", "").find("Adreno") >= 0 and caps.get("p010_profiles") == "4"
        return ok, f"overall={a['overall']} counts={a['counts']} checks={len(a['checks'])}"

    def t_payload_low_fps() -> tuple[bool, str]:
        data = _synth_payload()
        data["vp_lines"][0] = _synth_vp60(SDR_CASE, "SDR", 60, fps=45.0, ms=22.22)
        a = analyze_payload(data, frames=60)
        c = _find_check(a, "sdr_nv12_to_bgra_4k60")
        ok = a["overall"] == "FAIL" and c is not None and c["status"] == "FAIL"
        return ok, f"overall={a['overall']} sdr={c['status'] if c else 'missing'}"

    def t_payload_high_cpu() -> tuple[bool, str]:
        data = _synth_payload()
        data["vp_lines"][1] = _synth_vp60(HDR_CASE, "HDR10", 60, proc=65.0, sys_cpu=40.0)
        a = analyze_payload(data, frames=60)
        c = _find_check(a, "hdr_p010_to_r10_4k60")
        ok = a["overall"] == "FAIL" and c is not None and c["status"] == "FAIL"
        return ok, f"overall={a['overall']} hdr={c['status'] if c else 'missing'}"

    def t_payload_log_errors() -> tuple[bool, str]:
        data = _synth_payload()
        data["umd_log"]["error_count"] = 1
        data["umd_log"]["errors"] = ["CreateDevice: failed hr=0x887A0005"]
        data["iris_log"]["error_count"] = 1
        data["iris_log"]["errors"] = ["IRIS_DECODE timeout"]
        a = analyze_payload(data, frames=60)
        cu = _find_check(a, "adreno_d3d11_umd_clean")
        ci = _find_check(a, "winsheng_iris_clean")
        ok = (a["overall"] == "FAIL" and cu is not None and cu["status"] == "FAIL"
              and ci is not None and ci["status"] == "FAIL")
        return ok, f"umd={cu['status'] if cu else '?'} iris={ci['status'] if ci else '?'} overall={a['overall']}"

    def t_payload_policy_ext_probe_fail() -> tuple[bool, str]:
        data = _synth_payload()
        data["policies"][0]["hw_accel"] = 0
        data["extensions"] = []
        data["gpu_probe"]["dom_text"] = _synth_dom_sw()
        data["gpu_probe"]["probe_out"] = "<pre>WEBGL=0\nMSE=0\nMC_AV1_4K60=0/0/0</pre>"
        data["gpu_probe"]["debug_lines"] = []
        a = analyze_payload(data, frames=60)
        cp = _find_check(a, "edge_hw_policy")
        ce = _find_check(a, "edge_media_extensions")
        cg = _find_check(a, "edge_gpu_probe")
        ok = (
            a["overall"] == "FAIL"
            and cp is not None and cp["status"] == "FAIL"
            and ce is not None and ce["status"] == "FAIL"
            and cg is not None and cg["status"] == "FAIL"
        )
        return ok, (f"policy={cp['status'] if cp else '?'} ext={ce['status'] if ce else '?'} "
                    f"probe={cg['status'] if cg else '?'}")

    def t_payload_blt_and_missing_hdr() -> tuple[bool, str]:
        data = _synth_payload()
        data["vp_lines"][0] = _synth_vp60(SDR_CASE, "SDR", 60, blt_ok=59, blt_fail=1, status="FAIL")
        data["vp_lines"] = data["vp_lines"][:1]
        a = analyze_payload(data, frames=60)
        cs = _find_check(a, "sdr_nv12_to_bgra_4k60")
        ch = _find_check(a, "hdr_p010_to_r10_4k60")
        ok = (a["overall"] == "FAIL" and cs is not None and cs["status"] == "FAIL"
              and ch is not None and ch["status"] == "FAIL")
        return ok, f"sdr={cs['status'] if cs else '?'} hdr={ch['status'] if ch else '?'}"

    def t_payload_caps_fail_and_probe_timeout() -> tuple[bool, str]:
        data = _synth_payload()
        data["caps_lines"] = ["CAPS|status=FAIL|notes=dev_hr=0x8007000E"]
        data["gpu_probe"] = {
            "ran": 1, "timeout_ms": 15000, "dom_len": 0, "dom_text": "",
            "dom_exit": -1, "dom_timed_out": 1, "probe_out": "", "probe_exit": -1,
            "probe_timed_out": 1, "debug_lines": [], "debug_log_count": 0, "temp_cleanup": 1,
        }
        a = analyze_payload(data, frames=60)
        ca = _find_check(a, "d3d11_adapter")
        cv = _find_check(a, "d3d11_video_caps")
        cg = _find_check(a, "edge_gpu_probe")
        ok = (a["overall"] == "FAIL" and ca is not None and ca["status"] == "FAIL"
              and cv is not None and cv["status"] == "FAIL"
              and cg is not None and cg["status"] == "FAIL")
        return ok, f"adapter={ca['status'] if ca else '?'} caps={cv['status'] if cv else '?'} probe={cg['status'] if cg else '?'}"

    def t_payload_media_caps_fallback() -> tuple[bool, str]:
        data = _synth_payload()
        data["gpu_probe"]["dom_text"] = ""
        data["gpu_probe"]["debug_lines"] = []
        data["gpu_probe"]["probe_out"] = (
            '<pre>WEBGL=1\nVENDOR=Qualcomm\n'
            'RENDERER=ANGLE (Qualcomm, Adreno (TM) 750 GPU, Direct3D11 vs_5_0 ps_5_0, D3D11)\n'
            'MSE=1\nMSE_AV1=1\nMC_AV1_4K60=1/1/1\n</pre>'
        )
        a = analyze_payload(data, frames=60)
        cg = _find_check(a, "edge_gpu_probe")
        ok = a["overall"] == "PASS" and cg is not None and cg["status"] == "PASS" and "mediaCaps" in cg["detail"]
        return ok, f"overall={a['overall']} probe={cg['status'] if cg else '?'} detail={cg['detail'][:80] if cg else ''}"

    def t_payload_media_caps_partial_warn() -> tuple[bool, str]:
        data = _synth_payload()
        data["gpu_probe"]["dom_text"] = ""
        data["gpu_probe"]["debug_lines"] = []
        data["gpu_probe"]["probe_out"] = (
            '<pre>WEBGL=1\nVENDOR=Google\nRENDERER=ANGLE (Google, SwiftShader Device)\n'
            'MSE=1\nMSE_AV1=1\nMC_AV1_4K60=1/1/1\n</pre>'
        )
        a = analyze_payload(data, frames=60)
        cg = _find_check(a, "edge_gpu_probe")
        ok = a["overall"] == "WARN" and cg is not None and cg["status"] == "WARN"
        return ok, f"overall={a['overall']} probe={cg['status'] if cg else '?'}"

    def t_tune_eval() -> tuple[bool, str]:
        a1 = analyze_tune_payload(_synth_tune_apply(), "apply")
        a2 = analyze_tune_payload(_synth_tune_revert(), "revert")
        miss = analyze_tune_payload(
            {"ts": "", "mode": "revert",
             "lines": ["TUNE|action=revert|status=FAIL|notes=backup_missing"]}, "revert")
        bad_apply = _synth_tune_apply()
        bad_apply["lines"][0] = (bad_apply["lines"][0]
                                 .replace("hw_after=1", "hw_after=0")
                                 .replace("status=OK", "status=FAIL"))
        bad_apply["backup_written"] = 0
        a3 = analyze_tune_payload(bad_apply, "apply")
        ok = (a1["overall"] == "PASS" and a2["overall"] == "PASS"
              and miss["overall"] == "FAIL" and a3["overall"] == "FAIL")
        return ok, f"apply={a1['overall']} revert={a2['overall']} missing={miss['overall']} bad_apply={a3['overall']}"

    def t_brace_csharp() -> tuple[bool, str]:
        ok1, c1 = check_balanced(EDGE4K_CS, _strip_cs_literals)
        ok_str, _ = check_balanced('class X { string s = "{{{"; void F() { } }', _strip_cs_literals)
        ok_cmt, _ = check_balanced('class X { /* } */ void F() { } }', _strip_cs_literals)
        bad1, _ = check_balanced("class X { void F() { }", _strip_cs_literals)
        bad2, _ = check_balanced('class X { string s = "}"; void F() { }', _strip_cs_literals)
        bad3, _ = check_balanced("class X { void F() { } } }", _strip_cs_literals)
        must = [
            "D3D11CreateDevice", "ProbeCaps", "Vp4k60All", "Vp4k60One",
            "VideoProcessorBltFn", "a7f026da-a5f8-4487-a564-15e34357651e",
            "NV12_3840x2160_to_BGRA_3840x2160", "P010_3840x2160_to_R10G10B10A2_3840x2160",
            "103U", "104U", "87U", "24U", "GetSystemTimes", "CopyResourceFn",
            "CreateDevWithFlags", "0x800U", "Vfn<SetCs1Fn>(vc1, 70)", "Vfn<SetStreamCs1Fn>(vc1, 74)",
            "Vfn<VideoProcessorBltFn>(vc, 53)", "Vfn<FlushFn>(ctx, 111)", "Vfn<CopyResourceFn>(ctx, 47)",
            "Vfn<MapFn>(ctx, 14)", "Vfn<UnmapFn>(ctx, 15)",
        ]
        missing = [m for m in must if m not in EDGE4K_CS]
        ok = (
            ok1 and ok_str and ok_cmt and (not bad1) and (not bad2) and (not bad3)
            and not missing and EDGE4K_CS.isascii()
        )
        return ok, (f"balanced={ok1} str_lit_ok={ok_str} cmt_ok={ok_cmt} "
                    f"bad={bad1}/{bad2}/{bad3} counts={c1} missing={missing}")

    def t_brace_ps() -> tuple[bool, str]:
        ps_i = build_inspect_ps(60)
        ps_a = build_tune_ps("apply")
        ps_r = build_tune_ps("revert")
        res = {}
        for nm, ps in (("inspect", ps_i), ("apply", ps_a), ("revert", ps_r)):
            bal, cnt = check_balanced(ps, _strip_ps_literals)
            opens = len(re.findall(r"(?m)@'\s*$", ps))
            closes = len(re.findall(r"(?m)^\s*'@\s*$", ps))
            res[nm] = (bal, cnt, ps.isascii(), opens, closes)
        bad1, _ = check_balanced("& { if ($true) { Write-Output 1 }", _strip_ps_literals)
        bad2, _ = check_balanced("& { $x = @{ a = 1 }", _strip_ps_literals)
        good_here = "& { $x = @'\n}\n'@\nif ($true) { Write-Output 1 } }"
        ok_here, _ = check_balanced(good_here, _strip_ps_literals)
        ok = all(v[0] and v[2] and v[3] == v[4] and (v[3] > 0 if nm == "inspect" else True)
                 for nm, v in res.items())
        ok = ok and (not bad1) and (not bad2) and ok_here
        ok = ok and ("Edge4kLiveV1" in ps_i) and ("__FRAMES__" not in ps_i)
        ok = ok and ("__EDGE4K_CS__" not in ps_i) and ("15000" in ps_i)
        ok = ok and ("edge://gpu" in ps_i) and ("data:text/html;base64," in ps_i)
        ok = ok and ("HardwareAccelerationModeEnabled" in ps_a) and ("Edge-4K60-GPU.lnk" in ps_a)
        ok = ok and ("profile_touched=0" in ps_a) and ("profile_touched=0" in ps_r)
        ok = ok and ("$rec['values'][$disp]" in ps_i) and ("$rec.values[" not in ps_i)
        ok = ok and ("CreateDevWithFlags" in ps_i) and ("flags=--ignore-gpu-blocklist" in ps_a)
        ok = ok and ("__MODE__" not in ps_a) and ("__MODE__" not in ps_r)
        ok = ok and ("ConvertTo-Json -InputObject $out -Depth 8 -Compress" in ps_i)
        detail = " ".join(
            f"{nm}:bal={v[0]},ascii={v[2]},here={v[3]}/{v[4]},cnt={v[1]['{']}" for nm, v in res.items()
        )
        return ok, detail

    def t_payload_marker() -> tuple[bool, str]:
        js = json.dumps({"ok": 1, "txt": "héllo"})
        b64 = base64.b64encode(js.encode("utf-8")).decode("ascii")
        raw = f"noise\n{PAYLOAD_MARKER}{b64}{PAYLOAD_END}\ntrailing"
        m = PAYLOAD_MARKER_RE.search(raw)
        ok = bool(m) and json.loads(base64.b64decode(re.sub(r"\s+", "", m.group(1))).decode("utf-8"))["ok"] == 1
        wrapped = PAYLOAD_MARKER + b64[:10] + "\n" + b64[10:] + PAYLOAD_END
        ok = ok and bool(PAYLOAD_MARKER_RE.search(wrapped))
        return ok, "marker regex + base64 JSON decode verified"

    run("constants/endpoint/X-Tok/ProxyHandler({})", t_constants)
    run("parse_records (pipe/equals/scalar)", t_records)
    run("edge://gpu DOM parser (hardware accelerated)", t_edge_dom_hw)
    run("edge://gpu DOM parser (software fallback / entities)", t_edge_dom_sw)
    run("WebGL/MSE/mediaCapabilities probe parser", t_probe_dom)
    run("UMD + IRIS log error/delta scanner", t_logs)
    run("VP60 4K60 scorecard thresholds", t_vp60_eval)
    run("payload scorecard happy path -> PASS", t_payload_happy)
    run("payload low FPS -> FAIL", t_payload_low_fps)
    run("payload high CPU -> FAIL", t_payload_high_cpu)
    run("payload driver log errors -> FAIL", t_payload_log_errors)
    run("payload policy disabled / missing extensions / software probe -> FAIL", t_payload_policy_ext_probe_fail)
    run("payload blt fail + missing HDR record -> FAIL", t_payload_blt_and_missing_hdr)
    run("payload caps fail + probe timeout -> FAIL", t_payload_caps_fail_and_probe_timeout)
    run("payload mediaCapabilities powerEfficient fallback -> PASS", t_payload_media_caps_fallback)
    run("payload partial GPU evidence -> WARN", t_payload_media_caps_partial_warn)
    run("tune apply/revert/missing/bad evaluator", t_tune_eval)
    run("inline C# brace balance + ABI identifiers", t_brace_csharp)
    run("PowerShell brace balance + ASCII + here-strings", t_brace_ps)
    run("payload marker/base64 decoder", t_payload_marker)

    passed = sum(1 for _, ok, _ in tests if ok)
    total = len(tests)
    print("-" * 78)
    print(f"[self-test] {passed}/{total} checks PASSED -> {'100% PASS' if passed == total else 'FAILED'}")
    return 0 if passed == total else 1


# ==========================================================================
# CLI
# ==========================================================================
def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Edge 4K60 hardware decode inspection + D3D11 VideoProcessor zero-copy "
                    "stress + reversible Edge/Chrome GPU tuning for OnePlus Pad Pro (caihong)."
    )
    ap.add_argument("--ip", default=DEFAULT_IP, help=f"tablet IP (default {DEFAULT_IP})")
    ap.add_argument("--frames", type=int, default=60, help="4K frames per case (default 60)")
    ap.add_argument("--timeout", type=float, default=REQUEST_TIMEOUT,
                    help=f"HTTP request timeout seconds (default {REQUEST_TIMEOUT:.0f})")
    ap.add_argument("--verbose", action="store_true", help="print DOM excerpts, debug log lines and raw notes")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--tune-edge", action="store_true",
                   help="apply reversible Edge/Chrome GPU policy + dedicated shortcut, then run live test")
    g.add_argument("--revert-edge", action="store_true",
                   help="revert policy/shortcut changes recorded by --tune-edge and exit")
    ap.add_argument("--self-test", action="store_true",
                    help="offline self-test (no tablet connection, validates parsers/scorecards/brace balance)")
    args = ap.parse_args(argv)

    if args.self_test:
        return run_self_test()

    if args.frames < 1 or args.frames > 600:
        print("[error] --frames must be in 1..600")
        return 2
    if args.timeout < 10:
        print("[error] --timeout must be >= 10 seconds")
        return 2
    if not re.match(r"^[0-9A-Za-z_.:-]+$", str(args.ip)):
        print("[error] invalid --ip value")
        return 2

    return run_live(
        ip=str(args.ip),
        frames=int(args.frames),
        timeout=float(args.timeout),
        verbose=bool(args.verbose),
        tune_edge=bool(args.tune_edge),
        revert_edge=bool(args.revert_edge),
    )


if __name__ == "__main__":
    sys.exit(main())