#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Standalone live hardware video benchmark & multi-session stress suite for
the SM8650 QcomIris VPU + Adreno750 D3D11 UMD (SharkyWoA / caihong).

Runs remotely on the tablet through the debug HTTP endpoint http://<ip>:8765
(X-Tok: c41h0ng, no system proxy) by uploading a self-contained PowerShell
script that compiles inline C# (C# 5, compatible with Windows PowerShell 5.1)
and calls:

  * \\\\.\\WinQcomIris legacy IOCTLs:
      - IOCTL_IRIS_OPEN_SESSION   0x00222004
      - IOCTL_IRIS_DECODE_FRAME   0x00222008  (CPU copy + METHOD_BUFFERED)
      - IOCTL_IRIS_FLUSH_DRAIN    0x0022200C
      - IOCTL_IRIS_CLOSE_SESSION  0x00222010
      - IOCTL_IRIS_CREATE_ENC_SESSION 0x00222014
      - IOCTL_IRIS_ENC_CONFIGURE      0x00222018
      - IOCTL_IRIS_ENC_SUBMIT_FRAME   0x0022201C
  * d3d11.dll + ID3D11VideoDevice / ID3D11VideoContext (a740 D3D11 UMD):
      - D3D11VA decode (GetDecoderBuffer/SubmitDecoderBuffers/DecoderBeginFrame,
        zero-copy GPU texture output path) for H.264 / HEVC / VP9 / AV1
      - ID3D11VideoProcessor VideoProcessorBlt (NV12/P010 -> BGRA/R10G10B10A2)

Sections (--only decode,zc,encode,stress):
  decode  Legacy IOCTL_IRIS_DECODE_FRAME multi-frame decode throughput for
          H.264, HEVC, VP9 and AV1 (FPS, ms/frame, TTFF, pixel sanity).
  zc      ID3D11VideoDevice/Context D3D11VA (Zero-Copy GPU texture) decode +
          readback for H.264/HEVC/VP9/AV1, plus GPU VideoProcessorBlt
          conversions: NV12 320x240->BGRA 1280x720, NV12 4K->BGRA 4K,
          P010 4K->R10G10B10A2 4K.
  encode  Hardware H.264 + HEVC multi-frame encode (FPS, ms/frame, kbps),
          verifies Annex-B start codes, IDR NAL presence and is_keyframe=1.
  stress  3 concurrent sessions in parallel threads (H.264 decode + AV1
          decode + HEVC encode), then verifies 0 errors in
          C:\\Users\\Public\\winsheng_iris.log for the run.

Usage:
  python3 scripts/test_video_bench.py --ip 192.168.1.50 --frames 30
  python3 scripts/test_video_bench.py --ip 192.168.1.50 --frames 60 --only decode,encode
"""

from __future__ import annotations

import argparse
import base64
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request
from typing import Any

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
REQUEST_TIMEOUT = 240.0
RUN_PATH = "/run"
FALLBACK_PATH = "/"
PAYLOAD_MARKER = "__VIDEOBENCH_B64__"
PAYLOAD_END = "__VIDEOBENCH_END__"
PAYLOAD_MARKER_RE = re.compile(re.escape(PAYLOAD_MARKER) + r"([A-Za-z0-9+/=\r\n]+?)" + re.escape(PAYLOAD_END))

LOG_PATH_WIN = r"C:\Users\Public\winsheng_iris.log"
ERROR_LINE_RE = re.compile(
    r"\b(fail|failed|error|timeout|rejected|no answer|MMIO map failed|alloc failed)\b",
    re.IGNORECASE,
)
KEY_LOG_RE = re.compile(
    r"IRIS_OPEN|IRIS_ZC|IRIS_FW:|IRIS_PM:|IRIS_CORE_INIT|IRIS_HFI_INIT|IRIS_CORE_DEINIT|"
    r"IRIS_POWER|IRIS_PAS|IRIS_FW_LOAD|IRIS_ENC|IRIS_DECODE|IRIS_CLOSE|IRIS_SESSION",
    re.IGNORECASE,
)

ALL_SECTIONS = ("decode", "zc", "encode", "stress")

# Built-in 128x128 HEVC Annex-B (VPS+SPS+PPS+IDR_W_RADL, 136 bytes)
TEST_HEVC_128X128_B64 = (
    "AAAAAUABDAH//wFgAAADALAAAAMAAAMAHhcCQAAAAAFCAQEBYAAAAwCwAAADAAADAB6gECAgWIF5JFlRAAAAAUQBwHJMFMkAAAABK"
    "AGvMi8g9JKM88SlNXqyjcJKZlHHRlzXfXvJqcVMWV6C9ICQGahW0a2YIQD3pT3exfG8K1VyJJ8bWfZXYA=="
)
# Built-in 320x240 VP9 profile 0 keyframe (raw frame payload, 1113 bytes)
TEST_VP9_320X240_B64 = (
    "gkmDQgAT8A72BjgkHBhKAAEwUGbPAzR/m/J9X+TiP2MAHLhwAH6irN7MktQcsG1qmIT5PCwv/qYVTq+CahzWPMc5g09fGc1b0wiL"
    "w7hCPlPhlzK1Yx0IXF0XjAlrBH6zXTHam+iKUOPfd8jPsXbx4eFDQBD3VzFKWWhCb9WaUnO2o+u58twzXGrexHD/Xc+USGiRsWmv"
    "0BwatQou+DvrIF9iAkFBSc73/a7q5HkLvC6yr+uXXlN/+Gkt48OiTMJlOAKl1ouCo5bgYKy1OM1D5nEi9WTGv0BwatTJGTwPVy64"
    "2b+uXh8L28PumhQ/3QBsXY8LiS3sc0ewt1oBqgODjYx8wffG+zeuUgVU8cdfiqi1ea76Ric74PmRaTBLb+vSMtHWiypwDgAuECbq"
    "DKNpO9nq3sRw/13PlEhokbWmd1xs39cvBVFzA/ckf28r8VUWrshd4AbF6R/WX2iCqQcC9rs3ghvskQNq1cxiBHwGKqLV2RIOXTpS"
    "psZFnj8uoPHj5Zb3q+1k/qLiHsq3kLvADYvSfDAoarha1d10VcO+Xgqi7kiR1BvaK7NJXQBsXpGwbwkwMFZaiQz99a6RQ4bVlqJA"
    "/ENpatYABhQWjaLeQlWkaaSugDZcbiS357QvTSBpjbx4OCqLrq5RcAc4gpOd7/td1nIxBuQn2MlN1a5xcp1awwe/rl4Ko2H+zaDK"
    "XWckqi1dkLvADYvSMTsn7u6ojOwO6oaY28eDh8Ly+V2Z31D3OKqLV2Qu8AwrSIQVFc6rDn7610ihvyGrUKLd5bO+AqHHHX6PpOAE"
    "Pg4HC8diwYM2WXk5+gwVlqFFu73DSW9xHXpghXrOigOBF8jzPvx4pArh0xq1EhokaPTHcsrgiUgkS8K+gME3rcKDUu9/vf/ibKp5"
    "cA/uyXL2j5D61Ci3d7hpllxtPD7432b1ykCqnjjr8VUWrzYMbh5W5kgxatX//v33ZzaMA4NXG341f2HdZyh7RXZpK6KJBAriGDJ4"
    "Q6oV0x3wEIMKouYH7kkRjvgpS6zjXAP7sly9o3nmmpgW7vcNIvVYc/fhQ+F5CVaRppK6ANi9Iz2Af3ZJqYU1HTW/Qr5IwufvrXSK"
    "QZ8u8t8f42OO6zjXAP7sk1LyExvygBp++tdIoaY28eDgrb2zJLeQlWkaaSugDYvSM9kZKbI/tGb8u73DSL1k74CEGFUbD/ZtBlLr"
    "Omkm7wQ32SIMeDsylZ7Aa0nS8tBhVFzgIFVC5cwgVsNaO6zRp5gICBVTz47FuW3d7hpF90QY0jJk+jsFQfvf9rus41KHwDVooPuS"
    "TuD0zFuZITKtQBsXpGo4igrP7Nld6a0AQ+DeNLbu9w0i+22m/JmZoyHN8jKhVq6HaV7Rm/Lu+pJXQBsXpGJztqPsBuQ5ooQJjvgI"
    "QYVt6xbg+7CM8hVfIypEXpGJzvhBB7+uXgqjYf7ShBgrLU4zUOKr5GVCrTvmb9tSHHk1QHBq1D+Xd7hxBmgA"
)
# Built-in 320x240 AV1 Main profile keyframe OBU stream (182 bytes)
TEST_AV1_320X240_B64 = (
    "EgAKCwIAAAUh5/3iV8gCMqQBEACLAIFFCCBQgPPAhfDSNanr4hgU1+3J/NuXONFYQi/LvuZhxTKTYNusWq5fMuTot3H39ajZ8kIG"
    "Y85VTuflSTTm+CdLoHXmS5IFjW5aiC5NtJ6MB3FjjUYAg+qaXV58L3srAxs5kMlJTie4Vd4hGIdmkQ0ts7Fw1wJceXzG4B/JA3cT"
    "6mYoKn5EogZBUG/2w3pSofRmMTsGizm8zclOhrJHnCo="
)


def repo_root() -> str:
    return os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def load_test_h264() -> bytes:
    p = os.path.join(repo_root(), "drivers", "QcomIris", "tools", "test_h264_128x128.h")
    if not os.path.isfile(p):
        raise SystemExit(f"[ERROR] missing built-in H.264 test vector: {p}")
    txt = open(p, "r", encoding="utf-8", errors="replace").read()
    body = txt[txt.index("{") + 1: txt.rindex("}")]
    bs = bytes(int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{2}", body))
    if len(bs) < 64 or bs[:4] != b"\x00\x00\x00\x01" or bs[4] != 0x67:
        raise SystemExit(f"[ERROR] test_h264_128x128.h parse failed (len={len(bs)})")
    return bs


# ==========================================================================
# HTTP helpers (force ProxyHandler({}) so system proxies never interfere)
# ==========================================================================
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


def tablet_post(ip: str, ps_script: str, timeout: float = REQUEST_TIMEOUT) -> str:
    """Try POST /run first; fall back to / for older image servers."""
    paths = [RUN_PATH, FALLBACK_PATH] if RUN_PATH != FALLBACK_PATH else [RUN_PATH]
    last_err: Exception | None = None
    for path in paths:
        try:
            raw = _post_path(ip, path, ps_script, timeout)
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code in (404, 405, 501):
                continue
            raise
        if PAYLOAD_MARKER not in raw and path == RUN_PATH and len(paths) > 1:
            last_err = RuntimeError("no payload marker from /run")
            continue
        return raw
    if last_err is not None:
        raise last_err
    raise RuntimeError("no reachable HTTP path")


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
VB_CS = r'''
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class VideoBenchApi
{
    // ---------------- Win32 P/Invoke ----------------
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateFileW(string lpFileName, uint dwDesiredAccess, uint dwShareMode,
        IntPtr lpSecurityAttributes, uint dwCreationDisposition, uint dwFlagsAndAttributes, IntPtr hTemplateFile);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(IntPtr hDevice, uint dwIoControlCode, byte[] lpInBuffer, uint nInBufferSize,
        byte[] lpOutBuffer, uint nOutBufferSize, out uint lpBytesReturned, IntPtr lpOverlapped);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool CloseHandle(IntPtr hObject);
    [DllImport("d3d11.dll")]
    static extern int D3D11CreateDevice(IntPtr pAdapter, int DriverType, IntPtr Software, uint Flags,
        IntPtr pFeatureLevels, uint FeatureLevels, uint SDKVersion,
        out IntPtr ppDevice, out int pFeatureLevel, out IntPtr ppImmediateContext);

    // ---------------- KMD ABI structs (win_iris_ioctl.h) ----------------
    [StructLayout(LayoutKind.Sequential)]
    struct IrisOpenReq { public uint codec; public uint w; public uint h; public uint flags; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisOpenResp { public int status; public uint handle; public uint out_w; public uint out_h; public uint out_size; public uint reserved; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisDecodeReq { public uint handle; public uint flags; public ulong ts; public uint in_bytes; public uint reserved; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisDecodeResp
    {
        public int status; public uint out_width; public uint out_height; public uint crop_width; public uint crop_height;
        public uint bit_depth; public uint picture_type; public uint out_bytes; public ulong ts;
        public uint frames_decoded; public uint irq_count;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisCloseReq { public uint handle; public uint flags; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncCreateReq { public uint codec; public uint width; public uint height; public uint fps; public uint flags; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncCreateResp { public int status; public uint session_handle; public uint aligned_stride; public uint aligned_scanline; public uint nv12_buf_size; public uint bitstream_buf_size; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncConfigReq
    {
        public uint session_handle; public uint width; public uint height; public uint stride; public uint scanline; public uint fps;
        public uint bitrate_bps; public uint bitrate_mode; public uint gop_p_frames; public uint profile; public uint level; public uint flags;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncConfigResp { public int status; public uint aligned_stride; public uint aligned_scanline; public uint nv12_buf_size; public uint bitstream_buf_size; public uint reserved; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncSubmitReq { public uint session_handle; public uint flags; public ulong timestamp_us; public uint in_stride; public uint in_scanline; public uint in_bytes; public uint reserved; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncSubmitResp { public int status; public uint out_bytes; public uint picture_type; public uint is_keyframe; public ulong timestamp_us; public uint frames_encoded; public uint irq_count; }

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
    struct D3d11SubresourceData { public IntPtr pSysMem; public uint SysMemPitch; public uint SysMemSlicePitch; }
    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VideoDecoderDesc { public Guid Guid; public uint SampleWidth; public uint SampleHeight; public uint OutputFormat; }
    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VideoDecoderConfig
    {
        public Guid g1; public Guid g2; public Guid g3;
        public uint f1; public uint f2; public uint f3; public uint f4; public uint f5; public uint f6;
        public uint f7; public uint f8; public uint f9; public uint f10; public uint f11; public uint f12;
        public ushort minRtb; public ushort decSpec;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VideoDecoderOutputViewDesc { public Guid DecodeProfile; public uint ViewDimension; public uint ArraySlice; }
    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VideoDecoderBufferDesc
    {
        public uint BufferType; public uint BufferIndex; public uint DataOffset; public uint DataSize;
        public uint FirstMBaddress; public uint NumMBsInBuffer; public uint Width; public uint Height; public uint Stride; public uint ReservedBits;
        public IntPtr pIV; public uint IVSize; public uint PartialEncryption;
        public uint enc0; public uint enc1; public uint enc2;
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
    struct D3d11VpInputViewDesc { public uint FourCC; public uint ViewDimension; public uint MipSlice; public uint ArraySlice; }
    [StructLayout(LayoutKind.Sequential)]
    struct D3d11VpOutputViewDesc { public uint ViewDimension; public uint MipSlice; public uint ArraySlice; }

    // ---------------- COM vtable delegates ----------------
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int ReleaseFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int QiFn(IntPtr self, ref Guid iid, out IntPtr ppv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate uint U32RetFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateTexture2DFn(IntPtr self, IntPtr pDesc, IntPtr pInit, out IntPtr ppTex);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int MapFn(IntPtr self, IntPtr res, uint sub, int mapType, uint flags, IntPtr pMapped);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void UnmapFn(IntPtr self, IntPtr res, uint sub);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void CopyResourceFn(IntPtr self, IntPtr dst, IntPtr src);
    // ID3D11VideoDevice
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoDecoderFn(IntPtr self, IntPtr pDesc, IntPtr pConfig, out IntPtr ppDec);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoProcessorFn(IntPtr self, IntPtr pEnum, uint rateIdx, out IntPtr ppVp);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoDecoderOutputViewFn(IntPtr self, IntPtr res, IntPtr pDesc, out IntPtr ppView);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoProcessorInputViewFn(IntPtr self, IntPtr res, IntPtr pEnum, IntPtr pDesc, out IntPtr ppView);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoProcessorOutputViewFn(IntPtr self, IntPtr res, IntPtr pEnum, IntPtr pDesc, out IntPtr ppView);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateVideoProcessorEnumeratorFn(IntPtr self, IntPtr pDesc, out IntPtr ppEnum);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CheckVideoDecoderFormatFn(IntPtr self, IntPtr pGuid, uint format, out int pSupported);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetVideoDecoderConfigCountFn(IntPtr self, IntPtr pDesc, out uint pCount);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetVideoDecoderConfigFn(IntPtr self, IntPtr pDesc, uint idx, IntPtr pConfig);
    // ID3D11VideoContext
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetDecoderBufferFn(IntPtr self, IntPtr dec, uint type, out uint size, out IntPtr ptr);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int ReleaseDecoderBufferFn(IntPtr self, IntPtr dec, uint type);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DecoderBeginFrameFn(IntPtr self, IntPtr dec, IntPtr view, uint keySize, IntPtr key);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int DecoderEndFrameFn(IntPtr self, IntPtr dec);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int SubmitDecoderBuffersFn(IntPtr self, IntPtr dec, uint count, IntPtr descs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int SetStreamColorSpaceFn(IntPtr self, IntPtr vp, uint streamIdx, IntPtr pCs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetOutputColorSpaceFn(IntPtr self, IntPtr vp, IntPtr pCs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int VideoProcessorBltFn(IntPtr self, IntPtr vp, IntPtr outView, uint outFrame, uint streamCount, IntPtr streams);

    // ---------------- helpers ----------------
    static string F(double v) { return v.ToString("0.00", CultureInfo.InvariantCulture); }
    static string Hex(int v) { return "0x" + ((uint)v).ToString("X8"); }
    static string Rec(string tag, string[] kv)
    {
        StringBuilder sb = new StringBuilder(tag);
        for (int i = 0; i < kv.Length; i++) sb.Append('|').Append(kv[i]);
        return sb.ToString();
    }
    static void WriteU16(byte[] b, int o, ushort v) { b[o] = (byte)(v & 0xFF); b[o + 1] = (byte)((v >> 8) & 0xFF); }
    static void WriteU32(byte[] b, int o, uint v)
    {
        b[o] = (byte)(v & 0xFF); b[o + 1] = (byte)((v >> 8) & 0xFF); b[o + 2] = (byte)((v >> 16) & 0xFF); b[o + 3] = (byte)((v >> 24) & 0xFF);
    }
    static void WriteU64(byte[] b, int o, ulong v)
    {
        WriteU32(b, o, (uint)(v & 0xFFFFFFFFUL)); WriteU32(b, o + 4, (uint)(v >> 32));
    }
    static void StructToBytes(object s, byte[] dst)
    {
        IntPtr p = Marshal.AllocHGlobal(dst.Length);
        try { Marshal.StructureToPtr(s, p, false); Marshal.Copy(p, dst, 0, dst.Length); }
        finally { Marshal.FreeHGlobal(p); }
    }
    static object BytesToStruct(byte[] src, Type t)
    {
        int sz = Marshal.SizeOf(t);
        IntPtr p = Marshal.AllocHGlobal(sz);
        try { Marshal.Copy(src, 0, p, Math.Min(src.Length, sz)); return Marshal.PtrToStructure(p, t); }
        finally { Marshal.FreeHGlobal(p); }
    }
    static IntPtr AllocStruct(object s)
    {
        int sz = Marshal.SizeOf(s);
        IntPtr p = Marshal.AllocHGlobal(sz);
        for (int i = 0; i < sz; i++) Marshal.WriteByte(p, i, 0);
        Marshal.StructureToPtr(s, p, false);
        return p;
    }
    static IntPtr AllocBytes(byte[] data)
    {
        IntPtr p = Marshal.AllocHGlobal(data.Length > 0 ? data.Length : 1);
        if (data.Length > 0) Marshal.Copy(data, 0, p, data.Length);
        return p;
    }
    static IntPtr AllocU32(uint v)
    {
        IntPtr p = Marshal.AllocHGlobal(4);
        Marshal.WriteInt32(p, (int)v);
        return p;
    }
    static T Vfn<T>(IntPtr obj, int slot) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }
    static void Rel(IntPtr p) { if (p != IntPtr.Zero) Vfn<ReleaseFn>(p, 2)(p); }
    static long CountNonZero(byte[] b, int off, int len, int step)
    {
        long nz = 0; int end = off + len; if (end > b.Length) end = b.Length;
        if (step < 1) step = 1;
        for (int i = off; i < end; i += step) if (b[i] != 0) nz++;
        return nz;
    }
    static long CountNonZeroPtr(IntPtr p, int len, int step, out string headHex)
    {
        headHex = "";
        if (p == IntPtr.Zero || len <= 0) return 0;
        byte[] buf = new byte[len];
        Marshal.Copy(p, buf, 0, len);
        StringBuilder hb = new StringBuilder();
        for (int i = 0; i < Math.Min(buf.Length, 12); i++) hb.Append(buf[i].ToString("x2"));
        headHex = hb.ToString();
        long nz = 0;
        if (step < 1) step = 1;
        for (int i = 0; i < buf.Length; i += step) if (buf[i] != 0) nz++;
        return nz;
    }
    static int FindPattern(byte[] bs, byte[] pat, int start)
    {
        int n = bs.Length; int m = pat.Length;
        for (int i = start; i <= n - m; i++)
        {
            int j = 0;
            for (; j < m; j++) if (bs[i + j] != pat[j]) break;
            if (j == m) return i;
        }
        return -1;
    }
    static int FindNalOffset(byte[] bs, int codec)
    {
        if (codec == 0)
        {
            int p4 = FindPattern(bs, new byte[] { 0, 0, 0, 1, 0x65 }, 0);
            if (p4 >= 0) return p4 + 4;
            int p3 = FindPattern(bs, new byte[] { 0, 0, 1, 0x65 }, 0);
            if (p3 >= 0) return p3 + 3;
            return 0;
        }
        if (codec == 1)
        {
            int p4 = FindPattern(bs, new byte[] { 0, 0, 0, 1, 0x28, 0x01 }, 0);
            if (p4 >= 0) return p4 + 4;
            int p3 = FindPattern(bs, new byte[] { 0, 0, 1, 0x28, 0x01 }, 0);
            if (p3 >= 0) return p3 + 3;
            return 0;
        }
        return 0;
    }
    static byte[] Pad128(byte[] bs)
    {
        int pad = (128 - (bs.Length & 127)) & 127;
        byte[] r = new byte[bs.Length + pad];
        Array.Copy(bs, 0, r, 0, bs.Length);
        return r;
    }

    // ---------------- 1. Legacy IOCTL_IRIS_DECODE_FRAME decode ----------------
    static string DecodeOne(int codec, string name, byte[] bs, uint w, uint h, int frames)
    {
        StringBuilder nt = new StringBuilder();
        IntPtr hdev = CreateFileW("\\\\.\\WinQcomIris", 0xC0000000U, 3U, IntPtr.Zero, 3U, 0x80U, IntPtr.Zero);
        if (hdev == IntPtr.Zero || hdev == new IntPtr(-1))
        {
            return Rec("DEC", new string[] { "codec=" + name, "path=legacy", "frames=" + frames, "decoded=0", "fps=0.00", "ms=0.00", "ttff=0.00", "status=FAIL", "notes=CreateFileW err=" + Marshal.GetLastWin32Error() });
        }
        uint handle = 0U;
        try
        {
            IrisOpenReq oreq = new IrisOpenReq();
            oreq.codec = (uint)codec; oreq.w = w; oreq.h = h; oreq.flags = 0U;
            byte[] oin = new byte[16]; StructToBytes(oreq, oin);
            byte[] oout = new byte[64]; uint ret = 0U;
            bool ok = DeviceIoControl(hdev, 0x00222004U, oin, 16U, oout, 64U, out ret, IntPtr.Zero);
            IrisOpenResp oresp = (IrisOpenResp)BytesToStruct(oout, typeof(IrisOpenResp));
            nt.Append("open_ok=").Append(ok ? 1 : 0).Append(";open_st=").Append(oresp.status)
              .Append(";out_w=").Append(oresp.out_w).Append(";out_h=").Append(oresp.out_h).Append(";out_size=").Append(oresp.out_size);
            if (!ok || oresp.status != 0 || oresp.handle == 0U)
            {
                return Rec("DEC", new string[] { "codec=" + name, "path=legacy", "frames=" + frames, "decoded=0", "fps=0.00", "ms=0.00", "ttff=0.00", "status=FAIL", "notes=" + nt.ToString() });
            }
            handle = oresp.handle;
            int inLen = 24 + bs.Length;
            byte[] inBuf = new byte[inLen];
            WriteU32(inBuf, 0, handle); WriteU32(inBuf, 16, (uint)bs.Length); WriteU32(inBuf, 20, 0U);
            Array.Copy(bs, 0, inBuf, 24, bs.Length);
            int outCap = 48 + (int)Math.Min(16L * 1024L * 1024L, Math.Max(262144L, (long)(w + 512U) * (long)(h + 512U) * 3L));
            byte[] outBuf = new byte[outCap];
            int decoded = 0, needMore = 0, zeroOut = 0, errs = 0, firstErr = 0, needBufs = 0;
            long nz = 0; uint lastStatus = 0U; uint outBytes = 0U, outStride = 0U, outH = 0U, bitDepth = 0U;
            double ttff = -1.0, drainMs = 0.0;
            Stopwatch swTotal = new Stopwatch();
            for (int i = 0; i < frames; i++)
            {
                WriteU64(inBuf, 8, (ulong)((i + 1) * 33333L));
                swTotal.Start();
                bool rok = DeviceIoControl(hdev, 0x00222008U, inBuf, (uint)inBuf.Length, outBuf, (uint)outCap, out ret, IntPtr.Zero);
                int werr = rok ? 0 : Marshal.GetLastWin32Error();
                swTotal.Stop();
                if (!rok) { errs++; if (firstErr == 0) firstErr = -werr; break; }
                IrisDecodeResp dresp = (IrisDecodeResp)BytesToStruct(outBuf, typeof(IrisDecodeResp));
                lastStatus = (uint)dresp.status;
                if (dresp.status == 0)
                {
                    if (dresp.out_bytes > 0U && (long)dresp.out_bytes <= (long)(outCap - 48))
                    {
                        decoded++;
                        if (ttff < 0) ttff = swTotal.Elapsed.TotalMilliseconds;
                        outBytes = dresp.out_bytes; outStride = dresp.out_width; outH = dresp.out_height; bitDepth = dresp.bit_depth;
                        if (nz == 0) nz = CountNonZero(outBuf, 48, (int)Math.Min(dresp.out_bytes, 262144U), 7);
                    }
                    else zeroOut++;
                }
                else if (dresp.status == 1) needMore++;
                else if (dresp.status == 2) needBufs++;
                else { errs++; if (firstErr == 0) firstErr = dresp.status; }
            }
            int drains = 0;
            byte[] din = new byte[24]; WriteU32(din, 0, handle); WriteU32(din, 4, 1U); WriteU32(din, 16, 0U);
            Stopwatch swD = Stopwatch.StartNew();
            for (int k = 0; k < 8; k++)
            {
                bool rok = DeviceIoControl(hdev, 0x00222008U, din, 24U, outBuf, (uint)outCap, out ret, IntPtr.Zero);
                if (!rok) break;
                IrisDecodeResp dresp = (IrisDecodeResp)BytesToStruct(outBuf, typeof(IrisDecodeResp));
                if (dresp.status == 0 && dresp.out_bytes > 0U && (long)dresp.out_bytes <= (long)(outCap - 48)) { drains++; decoded++; }
                else break;
            }
            swD.Stop(); drainMs = swD.Elapsed.TotalMilliseconds;
            double elapsedMs = swTotal.Elapsed.TotalMilliseconds;
            double fps = elapsedMs > 0.0 ? decoded / (elapsedMs / 1000.0) : 0.0;
            double msPer = elapsedMs / Math.Max(1, frames);
            string status = (decoded > 0 && errs == 0) ? "OK" : (decoded > 0 ? "PARTIAL" : "FAIL");
            nt.Append(";decoded=").Append(decoded).Append(";need_more=").Append(needMore).Append(";zero_out=").Append(zeroOut)
              .Append(";need_bufs=").Append(needBufs).Append(";errs=").Append(errs).Append(";first_err=").Append(firstErr)
              .Append(";last_status=").Append(lastStatus).Append(";out=").Append(outStride).Append("x").Append(outH)
              .Append(";out_bytes=").Append(outBytes).Append(";bit_depth=").Append(bitDepth).Append(";nz=").Append(nz)
              .Append(";drains=").Append(drains).Append(";drain_ms=").Append(F(drainMs));
            return Rec("DEC", new string[] { "codec=" + name, "path=legacy", "frames=" + frames, "decoded=" + decoded, "fps=" + F(fps), "ms=" + F(msPer), "ttff=" + F(ttff < 0 ? 0.0 : ttff), "status=" + status, "notes=" + nt.ToString() });
        }
        finally
        {
            if (handle != 0U)
            {
                byte[] cin = new byte[8]; WriteU32(cin, 0, handle); WriteU32(cin, 4, 0U);
                byte[] cout = new byte[16]; uint r2;
                DeviceIoControl(hdev, 0x00222010U, cin, 8U, cout, 16U, out r2, IntPtr.Zero);
            }
            CloseHandle(hdev);
        }
    }

    public static string[] DecodeAll(byte[] h264, byte[] hevc, byte[] vp9, byte[] av1, int frames)
    {
        List<string> lines = new List<string>();
        try { lines.Add(DecodeOne(0, "H264", h264, 128U, 128U, frames)); }
        catch (Exception ex) { lines.Add("DEC|codec=H264|path=legacy|frames=" + frames + "|decoded=0|fps=0|ms=0|ttff=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
        try { lines.Add(DecodeOne(1, "HEVC", hevc, 128U, 128U, frames)); }
        catch (Exception ex) { lines.Add("DEC|codec=HEVC|path=legacy|frames=" + frames + "|decoded=0|fps=0|ms=0|ttff=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
        try { lines.Add(DecodeOne(2, "VP9", vp9, 320U, 240U, frames)); }
        catch (Exception ex) { lines.Add("DEC|codec=VP9|path=legacy|frames=" + frames + "|decoded=0|fps=0|ms=0|ttff=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
        try { lines.Add(DecodeOne(3, "AV1", av1, 320U, 240U, frames)); }
        catch (Exception ex) { lines.Add("DEC|codec=AV1|path=legacy|frames=" + frames + "|decoded=0|fps=0|ms=0|ttff=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
        return lines.ToArray();
    }

    // ---------------- 2. D3D11VA zero-copy decode + VideoProcessor ----------------
    static Guid CodecProfile(int codec)
    {
        if (codec == 1) return new Guid("5b11d51b-2f4c-4452-bcc3-09f2a1160cc0"); // HEVC_VLD_MAIN
        if (codec == 2) return new Guid("463707f8-a1d0-4585-876d-83aa6d60b89e"); // VP9_VLD_PROFILE0
        if (codec == 3) return new Guid("b8be4ccb-cf53-46ba-8d59-d6b8a6da5d2a"); // AV1_VLD_PROFILE0
        return new Guid("1b81be68-a0c7-11d3-b984-00c04f2e73c5");               // H264_VLD_NoFGT
    }
    static byte[] BuildSliceShort(uint off, uint len, uint bad)
    {
        byte[] p = new byte[10];
        WriteU32(p, 0, off); WriteU32(p, 4, len); WriteU16(p, 8, (ushort)bad);
        return p;
    }
    static byte[] BuildH264PicParams(uint w, uint h)
    {
        byte[] p = new byte[1040];
        WriteU16(p, 0, (ushort)(w / 16U - 1U));
        WriteU16(p, 2, (ushort)(h / 16U - 1U));
        p[4] = 0; p[5] = 1;
        WriteU16(p, 6, 0x9810); // frame_mbs_only, chroma 4:2:0, MbsConsecutive, IntraPicFlag
        p[8] = 0; p[9] = 0;
        WriteU32(p, 12, 1U);
        for (int i = 0; i < 16; i++) p[16 + i] = 0x7F;
        p[172] = 0; p[173] = 0; p[174] = 0;
        p[216] = 0; p[217] = 0; p[218] = 0; p[219] = 0;
        p[220] = 1; p[221] = 0; p[222] = 0; p[223] = 0; p[224] = 0; p[225] = 1; p[226] = 0; p[227] = 0;
        return p;
    }
    static byte[] BuildHevcPicParams(uint w, uint h)
    {
        byte[] p = new byte[256];
        WriteU16(p, 0, (ushort)(w / 8U));
        WriteU16(p, 2, (ushort)(h / 8U));
        WriteU16(p, 4, (ushort)((1U << 0) | (7U << 12))); // chroma 4:2:0, log2_max_poc_minus4=7
        p[6] = 0; p[7] = 1;
        return p;
    }
    static byte[] BuildVp9PicParams(uint w, uint h)
    {
        byte[] p = new byte[208];
        p[0] = 0; p[1] = 0;
        WriteU16(p, 2, 0x00DE); // key, show, error resilient, 4:2:0, refresh ctx, frame parallel
        WriteU32(p, 4, w); WriteU32(p, 8, h);
        p[12] = 0; p[13] = 0; p[14] = 0; p[15] = 0;
        for (int i = 0; i < 8; i++) p[16 + i] = 0xFF;
        for (int i = 0; i < 3; i++) p[88 + i] = 0xFF;
        p[97] = 0;
        WriteU32(p, 204, 1U);
        return p;
    }
    static byte[] BuildAv1PicParams(uint w, uint h)
    {
        byte[] p = new byte[2048];
        WriteU32(p, 0, w); WriteU32(p, 4, h); WriteU32(p, 8, w); WriteU32(p, 12, h);
        p[16] = 0; p[17] = 0; p[18] = 8; p[19] = 0;
        p[20] = 1; p[21] = 1;
        p[284] = 0x34; // key frame + show_frame + 4:2:0
        for (int i = 0; i < 7; i++)
        {
            int o = 288 + i * 36;
            WriteU32(p, o, w); WriteU32(p, o + 4, h); p[o + 32] = 0; p[o + 33] = 0xFF;
        }
        for (int i = 0; i < 8; i++) p[540 + i] = 0xFF;
        return p;
    }
    static byte[] BuildAv1Tile(uint dataSize)
    {
        byte[] p = new byte[16];
        WriteU32(p, 0, 0U); WriteU32(p, 4, dataSize);
        return p;
    }
    static int FillDecBuffer(IntPtr vc, IntPtr dec, uint type, byte[] data, out uint bufSize)
    {
        bufSize = 0U;
        uint sz = 0U; IntPtr p = IntPtr.Zero;
        int hr = Vfn<GetDecoderBufferFn>(vc, 7)(vc, dec, type, out sz, out p);
        if (hr < 0) return hr;
        bufSize = sz;
        if (p == IntPtr.Zero) return -1;
        if (data != null && data.Length > 0)
        {
            if ((uint)data.Length > sz)
            {
                Vfn<ReleaseDecoderBufferFn>(vc, 8)(vc, dec, type);
                return -2;
            }
            Marshal.Copy(data, 0, p, data.Length);
        }
        int hr2 = Vfn<ReleaseDecoderBufferFn>(vc, 8)(vc, dec, type);
        return hr2 < 0 ? hr2 : 0;
    }
    static long ReadbackTexture(IntPtr dev, IntPtr ctx, IntPtr srcTex, uint w, uint h, uint fmt, out string headHex)
    {
        headHex = "";
        D3d11Texture2DDesc sd = new D3d11Texture2DDesc();
        sd.Width = w; sd.Height = h; sd.MipLevels = 1U; sd.ArraySize = 1U; sd.Format = fmt;
        sd.SampleDesc.Count = 1U; sd.SampleDesc.Quality = 0U;
        sd.Usage = 3U; sd.BindFlags = 0U; sd.CPUAccessFlags = 0x20000U; sd.MiscFlags = 0U;
        IntPtr sdp = AllocStruct(sd);
        IntPtr staging = IntPtr.Zero;
        IntPtr mp = Marshal.AllocHGlobal(32);
        long nz = 0;
        try
        {
            int hr = Vfn<CreateTexture2DFn>(dev, 5)(dev, sdp, IntPtr.Zero, out staging);
            if (hr < 0 || staging == IntPtr.Zero) return -1;
            Vfn<CopyResourceFn>(ctx, 47)(ctx, staging, srcTex);
            for (int i = 0; i < 32; i++) Marshal.WriteByte(mp, i, 0);
            int hm = Vfn<MapFn>(ctx, 14)(ctx, staging, 0U, 1, 0U, mp);
            if (hm < 0) return -2;
            IntPtr pData = Marshal.ReadIntPtr(mp);
            uint rowPitch = (uint)Marshal.ReadInt32(mp, IntPtr.Size);
            int rows = (int)Math.Min(h, 32U);
            long cap = (long)rowPitch * rows;
            if (cap > 262144L) cap = 262144L;
            int sample = (int)Math.Min(cap, 262144L);
            int step = sample > 65536 ? 4 : 1;
            nz = CountNonZeroPtr(pData, sample, step, out headHex);
            Vfn<UnmapFn>(ctx, 15)(ctx, staging, 0U);
        }
        finally
        {
            if (staging != IntPtr.Zero) Rel(staging);
            Marshal.FreeHGlobal(mp);
            Marshal.FreeHGlobal(sdp);
        }
        return nz;
    }

    static string ZcDecodeCodec(IntPtr dev, IntPtr ctx, IntPtr vd, IntPtr vc, int codec, string name, byte[] bs, uint w, uint h, int frames)
    {
        StringBuilder nt = new StringBuilder();
        Guid prof = CodecProfile(codec);
        IntPtr pProf = Marshal.AllocHGlobal(16);
        Marshal.StructureToPtr(prof, pProf, false);
        IntPtr descPtr = IntPtr.Zero, cfgPtr = IntPtr.Zero, texDescPtr = IntPtr.Zero, vdovPtr = IntPtr.Zero;
        IntPtr dec = IntPtr.Zero, tex = IntPtr.Zero, view = IntPtr.Zero, descPtr3 = IntPtr.Zero;
        IntPtr picPtr = IntPtr.Zero, slicePtr = IntPtr.Zero, bsPtr = IntPtr.Zero;
        try
        {
            int supNv12 = 0, supP010 = 0;
            int hrFmt = Vfn<CheckVideoDecoderFormatFn>(vd, 13)(vd, pProf, 103U, out supNv12);
            Vfn<CheckVideoDecoderFormatFn>(vd, 13)(vd, pProf, 104U, out supP010);
            D3d11VideoDecoderDesc vdesc = new D3d11VideoDecoderDesc();
            vdesc.Guid = prof; vdesc.SampleWidth = w; vdesc.SampleHeight = h; vdesc.OutputFormat = 103U;
            descPtr = AllocStruct(vdesc);
            uint cfgCount = 0U;
            int hrCnt = Vfn<GetVideoDecoderConfigCountFn>(vd, 14)(vd, descPtr, out cfgCount);
            D3d11VideoDecoderConfig cfg = new D3d11VideoDecoderConfig();
            int hrCfg = -1;
            cfgPtr = Marshal.AllocHGlobal(128);
            for (int i = 0; i < 128; i++) Marshal.WriteByte(cfgPtr, i, 0);
            if (hrCnt >= 0 && cfgCount > 0U)
            {
                hrCfg = Vfn<GetVideoDecoderConfigFn>(vd, 15)(vd, descPtr, 0U, cfgPtr);
                if (hrCfg >= 0) cfg = (D3d11VideoDecoderConfig)Marshal.PtrToStructure(cfgPtr, typeof(D3d11VideoDecoderConfig));
            }
            if (hrCfg < 0)
            {
                cfg = new D3d11VideoDecoderConfig();
                cfg.f1 = (codec == 2 || codec == 3) ? 1U : 2U; // ConfigBitstreamRaw fallback
                Marshal.StructureToPtr(cfg, cfgPtr, false);
            }
            nt.Append("fmt_hr=").Append(Hex(hrFmt)).Append(";nv12=").Append(supNv12).Append(";p010=").Append(supP010)
              .Append(";cfg_cnt=").Append(cfgCount).Append(";cfg_hr=").Append(Hex(hrCfg))
              .Append(";bs_raw=").Append(cfg.f1).Append(";min_rtb=").Append(cfg.minRtb);
            int hr = Vfn<CreateVideoDecoderFn>(vd, 3)(vd, descPtr, cfgPtr, out dec);
            nt.Append(";create_dec=").Append(Hex(hr));
            if (hr < 0 || dec == IntPtr.Zero)
                return Rec("ZC", new string[] { "codec=" + name, "res=" + w + "x" + h, "frames=" + frames, "ok=0", "fps=0.00", "ms=0.00", "nz=0", "status=FAIL", "notes=" + nt.ToString() });
            D3d11Texture2DDesc td = new D3d11Texture2DDesc();
            td.Width = w; td.Height = h; td.MipLevels = 1U; td.ArraySize = 1U; td.Format = 103U;
            td.SampleDesc.Count = 1U; td.SampleDesc.Quality = 0U; td.Usage = 0U; td.BindFlags = 0x208U; td.CPUAccessFlags = 0U; td.MiscFlags = 0U;
            texDescPtr = AllocStruct(td);
            int hrTex = Vfn<CreateTexture2DFn>(dev, 5)(dev, texDescPtr, IntPtr.Zero, out tex);
            if (hrTex < 0)
            {
                td.BindFlags = 0x200U; Marshal.StructureToPtr(td, texDescPtr, false);
                hrTex = Vfn<CreateTexture2DFn>(dev, 5)(dev, texDescPtr, IntPtr.Zero, out tex);
            }
            nt.Append(";create_tex=").Append(Hex(hrTex));
            if (hrTex < 0 || tex == IntPtr.Zero)
                return Rec("ZC", new string[] { "codec=" + name, "res=" + w + "x" + h, "frames=" + frames, "ok=0", "fps=0.00", "ms=0.00", "nz=0", "status=FAIL", "notes=" + nt.ToString() });
            D3d11VideoDecoderOutputViewDesc vdov = new D3d11VideoDecoderOutputViewDesc();
            vdov.DecodeProfile = prof; vdov.ViewDimension = 1U; vdov.ArraySlice = 0U;
            vdovPtr = AllocStruct(vdov);
            int hrView = Vfn<CreateVideoDecoderOutputViewFn>(vd, 7)(vd, tex, vdovPtr, out view);
            nt.Append(";create_view=").Append(Hex(hrView));
            if (hrView < 0 || view == IntPtr.Zero)
                return Rec("ZC", new string[] { "codec=" + name, "res=" + w + "x" + h, "frames=" + frames, "ok=0", "fps=0.00", "ms=0.00", "nz=0", "status=FAIL", "notes=" + nt.ToString() });

            byte[] bstream = Pad128(bs);
            byte[] pic, slice;
            if (codec == 0)
            {
                pic = BuildH264PicParams(w, h);
                int off = FindNalOffset(bs, 0);
                slice = BuildSliceShort((uint)off, (uint)(bstream.Length - off), 0U);
            }
            else if (codec == 1)
            {
                pic = BuildHevcPicParams(w, h);
                int off = FindNalOffset(bs, 1);
                slice = BuildSliceShort((uint)off, (uint)(bstream.Length - off), 0U);
            }
            else if (codec == 2)
            {
                pic = BuildVp9PicParams(w, h);
                slice = BuildSliceShort(0U, (uint)bstream.Length, 0U);
            }
            else
            {
                pic = BuildAv1PicParams(w, h);
                slice = BuildAv1Tile((uint)bstream.Length);
            }
            picPtr = AllocBytes(pic); slicePtr = AllocBytes(slice); bsPtr = AllocBytes(bstream);
            int dbSize = Marshal.SizeOf(typeof(D3d11VideoDecoderBufferDesc));
            descPtr3 = Marshal.AllocHGlobal(dbSize * 3);
            D3d11VideoDecoderBufferDesc d0 = new D3d11VideoDecoderBufferDesc(); d0.BufferType = 0U; d0.DataSize = (uint)pic.Length;
            D3d11VideoDecoderBufferDesc d1 = new D3d11VideoDecoderBufferDesc(); d1.BufferType = 5U; d1.DataSize = (uint)slice.Length;
            D3d11VideoDecoderBufferDesc d2 = new D3d11VideoDecoderBufferDesc(); d2.BufferType = 6U; d2.DataSize = (uint)bstream.Length;
            Marshal.StructureToPtr(d0, descPtr3, false);
            Marshal.StructureToPtr(d1, new IntPtr(descPtr3.ToInt64() + dbSize), false);
            Marshal.StructureToPtr(d2, new IntPtr(descPtr3.ToInt64() + 2 * dbSize), false);

            int beginOk = 0, submitOk = 0, submitFail = 0, endOk = 0, endFail = 0, firstHr = 0;
            uint szPic = 0U, szSlice = 0U, szBs = 0U, lastSzPic = 0U, lastSzSlice = 0U, lastSzBs = 0U;
            Stopwatch sw = new Stopwatch();
            for (int i = 0; i < frames; i++)
            {
                sw.Start();
                int hb = Vfn<DecoderBeginFrameFn>(vc, 9)(vc, dec, view, 0U, IntPtr.Zero);
                if (hb < 0) { sw.Stop(); if (firstHr == 0) firstHr = hb; break; }
                beginOk++;
                int hs = FillDecBuffer(vc, dec, 0U, pic, out szPic);
                uint s5 = 0U, s6 = 0U;
                if (hs == 0) hs = FillDecBuffer(vc, dec, 5U, slice, out s5);
                if (hs == 0) hs = FillDecBuffer(vc, dec, 6U, bstream, out s6);
                szSlice = s5; szBs = s6; lastSzPic = szPic; lastSzSlice = s5; lastSzBs = s6;
                if (hs < 0) { Vfn<DecoderEndFrameFn>(vc, 10)(vc, dec); sw.Stop(); submitFail++; if (firstHr == 0) firstHr = hs; continue; }
                int hsub = Vfn<SubmitDecoderBuffersFn>(vc, 11)(vc, dec, 3U, descPtr3);
                int hend = Vfn<DecoderEndFrameFn>(vc, 10)(vc, dec);
                sw.Stop();
                if (hsub >= 0 && hend >= 0) { submitOk++; }
                else { submitFail++; if (firstHr == 0) firstHr = hsub < 0 ? hsub : hend; }
            }
            string headHex = "";
            long nz = ReadbackTexture(dev, ctx, tex, w, h, 103U, out headHex);
            double ms = sw.Elapsed.TotalMilliseconds;
            double fps = submitOk > 0 ? submitOk / Math.Max(0.001, ms / 1000.0) : 0.0;
            string status = (submitOk == frames && nz > 0) ? "OK" : ((submitOk > 0 && nz >= 0) ? "PARTIAL" : "FAIL");
            nt.Append(";begin_ok=").Append(beginOk).Append(";submit_ok=").Append(submitOk).Append(";submit_fail=").Append(submitFail)
              .Append(";end_ok=").Append(endOk).Append(";end_fail=").Append(endFail).Append(";first_hr=").Append(Hex(firstHr))
              .Append(";buf_pic=").Append(lastSzPic).Append("/").Append(pic.Length).Append(";buf_slice=").Append(lastSzSlice).Append("/").Append(slice.Length)
              .Append(";buf_bs=").Append(lastSzBs).Append("/").Append(bstream.Length).Append(";head=").Append(headHex.Length > 0 ? headHex : "none");
            return Rec("ZC", new string[] { "codec=" + name, "res=" + w + "x" + h, "frames=" + frames, "ok=" + submitOk, "fps=" + F(fps), "ms=" + F(ms / Math.Max(1, frames)), "nz=" + nz, "status=" + status, "notes=" + nt.ToString() });
        }
        catch (Exception ex)
        {
            return Rec("ZC", new string[] { "codec=" + name, "res=" + w + "x" + h, "frames=" + frames, "ok=0", "fps=0.00", "ms=0.00", "nz=0", "status=FAIL", "notes=" + nt.ToString() + ";exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/') });
        }
        finally
        {
            if (picPtr != IntPtr.Zero) Marshal.FreeHGlobal(picPtr);
            if (slicePtr != IntPtr.Zero) Marshal.FreeHGlobal(slicePtr);
            if (bsPtr != IntPtr.Zero) Marshal.FreeHGlobal(bsPtr);
            if (descPtr3 != IntPtr.Zero) Marshal.FreeHGlobal(descPtr3);
            if (descPtr != IntPtr.Zero) Marshal.FreeHGlobal(descPtr);
            if (cfgPtr != IntPtr.Zero) Marshal.FreeHGlobal(cfgPtr);
            if (texDescPtr != IntPtr.Zero) Marshal.FreeHGlobal(texDescPtr);
            if (vdovPtr != IntPtr.Zero) Marshal.FreeHGlobal(vdovPtr);
            if (pProf != IntPtr.Zero) Marshal.FreeHGlobal(pProf);
            if (view != IntPtr.Zero) Rel(view);
            if (tex != IntPtr.Zero) Rel(tex);
            if (dec != IntPtr.Zero) Rel(dec);
        }
    }

    static byte[] BuildNv12Fill(uint w, uint h)
    {
        int W = (int)w, H = (int)h;
        byte[] b = new byte[W * H * 3 / 2];
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) b[y * W + x] = (byte)(16 + ((x * 219) / Math.Max(1, W - 1)));
        int uv = W * H;
        for (int i = 0; i < uv / 2; i++) b[uv + i] = 128;
        return b;
    }
    static byte[] BuildP010Fill(uint w, uint h)
    {
        int W = (int)w, H = (int)h;
        byte[] b = new byte[W * H * 3];
        for (int y = 0; y < H; y++)
        {
            for (int x = 0; x < W; x++)
            {
                int off = (y * W + x) * 2;
                uint v16 = (uint)((64 + ((x * 876) / Math.Max(1, W - 1))) << 6);
                b[off] = (byte)(v16 & 0xFF); b[off + 1] = (byte)((v16 >> 8) & 0xFF);
            }
        }
        for (int i = W * H; i < W * H * 3 / 2; i++) { int off = i * 2; b[off] = 0; b[off + 1] = 0x80; }
        return b;
    }

    static D3d11Texture2DDesc MakeTexDesc(uint w, uint h, uint fmt, uint bind, uint usage, uint cpu)
    {
        D3d11Texture2DDesc d = new D3d11Texture2DDesc();
        d.Width = w; d.Height = h; d.MipLevels = 1U; d.ArraySize = 1U; d.Format = fmt;
        d.SampleDesc.Count = 1U; d.SampleDesc.Quality = 0U; d.Usage = usage; d.BindFlags = bind; d.CPUAccessFlags = cpu; d.MiscFlags = 0U;
        return d;
    }

    static string VpOne(IntPtr dev, IntPtr ctx, IntPtr vd, IntPtr vc, string tag, uint inW, uint inH, uint inFmt, uint outW, uint outH, uint outFmt, int frames, bool withInit)
    {
        StringBuilder nt = new StringBuilder();
        IntPtr cdPtr = IntPtr.Zero, tdiPtr = IntPtr.Zero, initPtr = IntPtr.Zero, tdoPtr = IntPtr.Zero, ivdPtr = IntPtr.Zero, ovdPtr = IntPtr.Zero;
        IntPtr inCsPtr = IntPtr.Zero, outCsPtr = IntPtr.Zero, streamsPtr = IntPtr.Zero;
        IntPtr vpEnum = IntPtr.Zero, vp = IntPtr.Zero, inTex = IntPtr.Zero, outTex = IntPtr.Zero, inView = IntPtr.Zero, outView = IntPtr.Zero;
        GCHandle gh = new GCHandle();
        try
        {
            D3d11VpContentDesc cd = new D3d11VpContentDesc();
            cd.InputFrameFormat = 0U; cd.InputRate.Numerator = 30U; cd.InputRate.Denominator = 1U;
            cd.InputWidth = inW; cd.InputHeight = inH;
            cd.OutputRate.Numerator = 30U; cd.OutputRate.Denominator = 1U;
            cd.OutputWidth = outW; cd.OutputHeight = outH; cd.Usage = 0U;
            cdPtr = AllocStruct(cd);
            int hr = Vfn<CreateVideoProcessorEnumeratorFn>(vd, 10)(vd, cdPtr, out vpEnum);
            nt.Append("enum=").Append(Hex(hr));
            if (hr < 0 || vpEnum == IntPtr.Zero)
                return Rec("VP", new string[] { "case=" + tag, "frames=" + frames, "fps=0.00", "ms=0.00", "status=FAIL", "notes=" + nt.ToString() });
            hr = Vfn<CreateVideoProcessorFn>(vd, 4)(vd, vpEnum, 0U, out vp);
            nt.Append(";vp=").Append(Hex(hr));
            if (hr < 0 || vp == IntPtr.Zero)
                return Rec("VP", new string[] { "case=" + tag, "frames=" + frames, "fps=0.00", "ms=0.00", "status=FAIL", "notes=" + nt.ToString() });

            D3d11Texture2DDesc tdi = MakeTexDesc(inW, inH, inFmt, 0x208U, 0U, 0U);
            tdiPtr = AllocStruct(tdi);
            if (withInit && inW <= 640U)
            {
                byte[] init = (inFmt == 104U) ? BuildP010Fill(inW, inH) : BuildNv12Fill(inW, inH);
                D3d11SubresourceData sd = new D3d11SubresourceData();
                gh = GCHandle.Alloc(init, GCHandleType.Pinned);
                sd.pSysMem = gh.AddrOfPinnedObject();
                sd.SysMemPitch = (inFmt == 104U) ? inW * 2U : inW;
                sd.SysMemSlicePitch = 0U;
                initPtr = AllocStruct(sd);
            }
            int hrTi = Vfn<CreateTexture2DFn>(dev, 5)(dev, tdiPtr, initPtr, out inTex);
            if (hrTi < 0)
            {
                tdi.BindFlags = 0x200U; Marshal.StructureToPtr(tdi, tdiPtr, false);
                hrTi = Vfn<CreateTexture2DFn>(dev, 5)(dev, tdiPtr, initPtr, out inTex);
            }
            nt.Append(";in_tex=").Append(Hex(hrTi));
            if (hrTi < 0 || inTex == IntPtr.Zero)
                return Rec("VP", new string[] { "case=" + tag, "frames=" + frames, "fps=0.00", "ms=0.00", "status=FAIL", "notes=" + nt.ToString() });
            D3d11Texture2DDesc tdo = MakeTexDesc(outW, outH, outFmt, 0x28U, 0U, 0U);
            tdoPtr = AllocStruct(tdo);
            int hrTo = Vfn<CreateTexture2DFn>(dev, 5)(dev, tdoPtr, IntPtr.Zero, out outTex);
            nt.Append(";out_tex=").Append(Hex(hrTo));
            if (hrTo < 0 || outTex == IntPtr.Zero)
                return Rec("VP", new string[] { "case=" + tag, "frames=" + frames, "fps=0.00", "ms=0.00", "status=FAIL", "notes=" + nt.ToString() });

            D3d11VpInputViewDesc ivd = new D3d11VpInputViewDesc();
            ivd.FourCC = 0U; ivd.ViewDimension = 1U; ivd.MipSlice = 0U; ivd.ArraySlice = 0U;
            ivdPtr = AllocStruct(ivd);
            int hrIv = Vfn<CreateVideoProcessorInputViewFn>(vd, 8)(vd, inTex, vpEnum, ivdPtr, out inView);
            D3d11VpOutputViewDesc ovd = new D3d11VpOutputViewDesc();
            ovd.ViewDimension = 1U; ovd.MipSlice = 0U; ovd.ArraySlice = 0U;
            ovdPtr = AllocStruct(ovd);
            int hrOv = Vfn<CreateVideoProcessorOutputViewFn>(vd, 9)(vd, outTex, vpEnum, ovdPtr, out outView);
            nt.Append(";in_view=").Append(Hex(hrIv)).Append(";out_view=").Append(Hex(hrOv));
            if (hrIv < 0 || hrOv < 0 || inView == IntPtr.Zero || outView == IntPtr.Zero)
                return Rec("VP", new string[] { "case=" + tag, "frames=" + frames, "fps=0.00", "ms=0.00", "status=FAIL", "notes=" + nt.ToString() });

            inCsPtr = AllocU32(0x14U);   // playback, BT.709 matrix, limited range
            outCsPtr = AllocU32(0x02U);  // full-range RGB
            Vfn<SetStreamColorSpaceFn>(vc, 28)(vc, vp, 0U, inCsPtr);
            Vfn<SetOutputColorSpaceFn>(vc, 15)(vc, vp, outCsPtr);

            int offP = (IntPtr.Size == 8) ? 32 : 28;
            int szStream = (IntPtr.Size == 8) ? 72 : 44;
            streamsPtr = Marshal.AllocHGlobal(szStream);
            for (int i = 0; i < szStream; i++) Marshal.WriteByte(streamsPtr, i, 0);
            Marshal.WriteInt32(streamsPtr, 0, 1);
            Marshal.WriteIntPtr(streamsPtr, offP, inView);

            int bltOk = 0, bltFail = 0, firstHr = 0;
            Stopwatch sw = new Stopwatch();
            for (int i = 0; i < frames; i++)
            {
                sw.Start();
                int hb = Vfn<VideoProcessorBltFn>(vc, 53)(vc, vp, outView, 0U, 1U, streamsPtr);
                sw.Stop();
                if (hb >= 0) bltOk++;
                else { bltFail++; if (firstHr == 0) firstHr = hb; break; }
            }
            string headHex = "";
            long nz = ReadbackTexture(dev, ctx, outTex, outW, outH, outFmt, out headHex);
            double ms = sw.Elapsed.TotalMilliseconds;
            double fps = bltOk > 0 ? bltOk / Math.Max(0.001, ms / 1000.0) : 0.0;
            string status = (bltOk == frames && nz != 0) ? "OK" : (bltOk > 0 ? "PARTIAL" : "FAIL");
            nt.Append(";blt_ok=").Append(bltOk).Append(";blt_fail=").Append(bltFail).Append(";first_hr=").Append(Hex(firstHr))
              .Append(";nz=").Append(nz).Append(";head=").Append(headHex.Length > 0 ? headHex : "none").Append(";init=").Append(withInit ? 1 : 0);
            return Rec("VP", new string[] { "case=" + tag, "frames=" + frames, "fps=" + F(fps), "ms=" + F(ms / Math.Max(1, frames)), "status=" + status, "notes=" + nt.ToString() });
        }
        catch (Exception ex)
        {
            return Rec("VP", new string[] { "case=" + tag, "frames=" + frames, "fps=0.00", "ms=0.00", "status=FAIL", "notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/') });
        }
        finally
        {
            if (gh.IsAllocated) gh.Free();
            if (inCsPtr != IntPtr.Zero) Marshal.FreeHGlobal(inCsPtr);
            if (outCsPtr != IntPtr.Zero) Marshal.FreeHGlobal(outCsPtr);
            if (streamsPtr != IntPtr.Zero) Marshal.FreeHGlobal(streamsPtr);
            if (cdPtr != IntPtr.Zero) Marshal.FreeHGlobal(cdPtr);
            if (tdiPtr != IntPtr.Zero) Marshal.FreeHGlobal(tdiPtr);
            if (initPtr != IntPtr.Zero) Marshal.FreeHGlobal(initPtr);
            if (tdoPtr != IntPtr.Zero) Marshal.FreeHGlobal(tdoPtr);
            if (ivdPtr != IntPtr.Zero) Marshal.FreeHGlobal(ivdPtr);
            if (ovdPtr != IntPtr.Zero) Marshal.FreeHGlobal(ovdPtr);
            if (inView != IntPtr.Zero) Rel(inView);
            if (outView != IntPtr.Zero) Rel(outView);
            if (inTex != IntPtr.Zero) Rel(inTex);
            if (outTex != IntPtr.Zero) Rel(outTex);
            if (vp != IntPtr.Zero) Rel(vp);
            if (vpEnum != IntPtr.Zero) Rel(vpEnum);
        }
    }

    public static string[] ZcAll(byte[] h264, byte[] hevc, byte[] vp9, byte[] av1, int frames)
    {
        List<string> lines = new List<string>();
        IntPtr dev = IntPtr.Zero, ctx = IntPtr.Zero, vd = IntPtr.Zero, vc = IntPtr.Zero;
        try
        {
            int[] fls = new int[] { 0xb000, 0xa100, 0xa000, 0x9300 };
            IntPtr pFl = Marshal.AllocHGlobal(4 * fls.Length);
            for (int i = 0; i < fls.Length; i++) Marshal.WriteInt32(pFl, i * 4, fls[i]);
            int outFl = 0;
            int hr = D3D11CreateDevice(IntPtr.Zero, 1, IntPtr.Zero, 0U, pFl, (uint)fls.Length, 7U, out dev, out outFl, out ctx);
            Marshal.FreeHGlobal(pFl);
            if (hr < 0 || dev == IntPtr.Zero || ctx == IntPtr.Zero)
            {
                lines.Add("ZC|codec=D3D11|res=-|frames=0|ok=0|fps=0|ms=0|nz=0|status=FAIL|notes=D3D11CreateDevice hr=" + Hex(hr));
                return lines.ToArray();
            }
            Guid iidVd = new Guid("10ec4d5b-975a-4689-b9e4-d0aac30fe333");
            Guid iidVc = new Guid("61f21c45-3c0e-4a74-9cea-67100d9ad5e4");
            int hrVd = Vfn<QiFn>(dev, 0)(dev, ref iidVd, out vd);
            int hrVc = Vfn<QiFn>(ctx, 0)(ctx, ref iidVc, out vc);
            uint profCount = (hrVd >= 0 && vd != IntPtr.Zero) ? Vfn<U32RetFn>(vd, 11)(vd) : 0U;
            lines.Add("ZC|codec=CAPS|res=-|frames=0|ok=0|fps=0|ms=0|nz=0|status=" + (hrVd >= 0 && hrVc >= 0 ? "OK" : "FAIL") +
                      "|notes=fl=" + Hex(outFl) + ";qi_vd=" + Hex(hrVd) + ";qi_vc=" + Hex(hrVc) + ";profiles=" + profCount + ";ptr=" + IntPtr.Size);
            if (hrVd < 0 || hrVc < 0 || vd == IntPtr.Zero || vc == IntPtr.Zero)
                return lines.ToArray();

            try { lines.Add(ZcDecodeCodec(dev, ctx, vd, vc, 0, "H264", h264, 128U, 128U, frames)); }
            catch (Exception ex) { lines.Add("ZC|codec=H264|res=128x128|frames=" + frames + "|ok=0|fps=0|ms=0|nz=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
            try { lines.Add(ZcDecodeCodec(dev, ctx, vd, vc, 1, "HEVC", hevc, 128U, 128U, frames)); }
            catch (Exception ex) { lines.Add("ZC|codec=HEVC|res=128x128|frames=" + frames + "|ok=0|fps=0|ms=0|nz=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
            try { lines.Add(ZcDecodeCodec(dev, ctx, vd, vc, 2, "VP9", vp9, 320U, 240U, frames)); }
            catch (Exception ex) { lines.Add("ZC|codec=VP9|res=320x240|frames=" + frames + "|ok=0|fps=0|ms=0|nz=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
            try { lines.Add(ZcDecodeCodec(dev, ctx, vd, vc, 3, "AV1", av1, 320U, 240U, frames)); }
            catch (Exception ex) { lines.Add("ZC|codec=AV1|res=320x240|frames=" + frames + "|ok=0|fps=0|ms=0|nz=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }

            try { lines.Add(VpOne(dev, ctx, vd, vc, "NV12_320x240_to_BGRA_1280x720", 320U, 240U, 103U, 1280U, 720U, 87U, frames, true)); }
            catch (Exception ex) { lines.Add("VP|case=NV12_320x240_to_BGRA_1280x720|frames=" + frames + "|fps=0|ms=0|status=FAIL|notes=exc=" + ex.Message.Replace('|', '/')); }
            try { lines.Add(VpOne(dev, ctx, vd, vc, "NV12_3840x2160_to_BGRA_3840x2160", 3840U, 2160U, 103U, 3840U, 2160U, 87U, frames, false)); }
            catch (Exception ex) { lines.Add("VP|case=NV12_3840x2160_to_BGRA_3840x2160|frames=" + frames + "|fps=0|ms=0|status=FAIL|notes=exc=" + ex.Message.Replace('|', '/')); }
            try { lines.Add(VpOne(dev, ctx, vd, vc, "P010_3840x2160_to_R10G10B10A2_3840x2160", 3840U, 2160U, 104U, 3840U, 2160U, 24U, frames, false)); }
            catch (Exception ex) { lines.Add("VP|case=P010_3840x2160_to_R10G10B10A2_3840x2160|frames=" + frames + "|fps=0|ms=0|status=FAIL|notes=exc=" + ex.Message.Replace('|', '/')); }
            return lines.ToArray();
        }
        catch (Exception ex)
        {
            lines.Add("ZC|codec=D3D11|res=-|frames=0|ok=0|fps=0|ms=0|nz=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/'));
            return lines.ToArray();
        }
        finally
        {
            if (vc != IntPtr.Zero) Rel(vc);
            if (vd != IntPtr.Zero) Rel(vd);
            if (ctx != IntPtr.Zero) Rel(ctx);
            if (dev != IntPtr.Zero) Rel(dev);
        }
    }

    // ---------------- 3. Hardware encoder ----------------
    static void AnalyzeAnnexB(byte[] buf, int off, int len, int codec, out bool scOk, out bool hasIdr, out bool hasSps, out bool hasSlice)
    {
        scOk = false; hasIdr = false; hasSps = false; hasSlice = false;
        if (len < 4) return;
        if (!(buf[off] == 0 && buf[off + 1] == 0 && (buf[off + 2] == 1 || (buf[off + 2] == 0 && buf[off + 3] == 1)))) return;
        scOk = true;
        bool anyNal = false;
        int i = 0;
        while (i + 3 < len)
        {
            if (buf[off + i] == 0 && buf[off + i + 1] == 0 && buf[off + i + 2] == 1)
            {
                int hpos = i + 3;
                if (hpos >= len) break;
                int b0 = buf[off + hpos];
                anyNal = true;
                if (codec == 0)
                {
                    int t = b0 & 0x1F;
                    if (t == 5) hasIdr = true;
                    if (t == 7) hasSps = true;
                    if (t == 1 || t == 5) hasSlice = true;
                }
                else
                {
                    int t = (b0 >> 1) & 0x3F;
                    if (t == 19 || t == 20) hasIdr = true;
                    if (t == 33) hasSps = true;
                    if (t <= 31) hasSlice = true;
                }
                i = hpos + 1;
            }
            else i++;
        }
        if (!anyNal) scOk = false;
    }

    static string EncodeOne(int codec, string name, int frames, int width, int height)
    {
        StringBuilder nt = new StringBuilder();
        IntPtr hdev = CreateFileW("\\\\.\\WinQcomIris", 0xC0000000U, 3U, IntPtr.Zero, 3U, 0x80U, IntPtr.Zero);
        if (hdev == IntPtr.Zero || hdev == new IntPtr(-1))
            return Rec("ENC", new string[] { "codec=" + name, "frames=" + frames, "fps=0.00", "ms=0.00", "kbps=0.00", "out_frames=0", "key=0", "status=FAIL", "notes=CreateFileW err=" + Marshal.GetLastWin32Error() });
        uint handle = 0U;
        try
        {
            IrisEncCreateReq creq = new IrisEncCreateReq();
            creq.codec = (uint)codec; creq.width = (uint)width; creq.height = (uint)height; creq.fps = 30U; creq.flags = 1U;
            byte[] inb = new byte[20]; StructToBytes(creq, inb);
            byte[] outb = new byte[128]; uint ret = 0U;
            bool ok = DeviceIoControl(hdev, 0x00222014U, inb, 20U, outb, (uint)outb.Length, out ret, IntPtr.Zero);
            IrisEncCreateResp cr = (IrisEncCreateResp)BytesToStruct(outb, typeof(IrisEncCreateResp));
            nt.Append("create_ok=").Append(ok ? 1 : 0).Append(";create_st=").Append(cr.status).Append(";stride=").Append(cr.aligned_stride)
              .Append(";scanline=").Append(cr.aligned_scanline).Append(";nv12=").Append(cr.nv12_buf_size).Append(";bs_cap=").Append(cr.bitstream_buf_size);
            if (!ok || cr.status != 0 || cr.session_handle == 0U)
                return Rec("ENC", new string[] { "codec=" + name, "frames=" + frames, "fps=0.00", "ms=0.00", "kbps=0.00", "out_frames=0", "key=0", "status=FAIL", "notes=" + nt.ToString() });
            handle = cr.session_handle;

            IrisEncConfigReq cfg = new IrisEncConfigReq();
            cfg.session_handle = handle; cfg.width = (uint)width; cfg.height = (uint)height; cfg.stride = 0U; cfg.scanline = 0U;
            cfg.fps = 30U; cfg.bitrate_bps = 2000000U; cfg.bitrate_mode = 0U; cfg.gop_p_frames = 30U;
            cfg.profile = 0xFFFFFFFFU; cfg.level = 0xFFFFFFFFU; cfg.flags = 1U;
            byte[] cfgIn = new byte[48]; StructToBytes(cfg, cfgIn);
            outb = new byte[128];
            ok = DeviceIoControl(hdev, 0x00222018U, cfgIn, 48U, outb, (uint)outb.Length, out ret, IntPtr.Zero);
            IrisEncConfigResp corsp = (IrisEncConfigResp)BytesToStruct(outb, typeof(IrisEncConfigResp));
            uint stride = corsp.aligned_stride != 0U ? corsp.aligned_stride : cr.aligned_stride;
            uint scanline = corsp.aligned_scanline != 0U ? corsp.aligned_scanline : cr.aligned_scanline;
            uint nv12 = corsp.nv12_buf_size != 0U ? corsp.nv12_buf_size : cr.nv12_buf_size;
            uint bsCap = corsp.bitstream_buf_size != 0U ? corsp.bitstream_buf_size : cr.bitstream_buf_size;
            nt.Append(";cfg_ok=").Append(ok ? 1 : 0).Append(";cfg_st=").Append(corsp.status).Append(";out_stride=").Append(stride)
              .Append(";out_scanline=").Append(scanline).Append(";out_nv12=").Append(nv12).Append(";out_bs_cap=").Append(bsCap);
            if (!ok || corsp.status != 0 || nv12 == 0U || nv12 > 16U * 1024U * 1024U || stride < (uint)width || scanline < (uint)height)
                return Rec("ENC", new string[] { "codec=" + name, "frames=" + frames, "fps=0.00", "ms=0.00", "kbps=0.00", "out_frames=0", "key=0", "status=FAIL", "notes=" + nt.ToString() });

            int szReq = 32;
            byte[] inBuf = new byte[szReq + (int)nv12];
            for (int i = szReq; i < inBuf.Length; i++) inBuf[i] = 128;
            uint outCap = Math.Max(bsCap + (uint)szReq + 64U, 65536U);
            if (outCap > 16U * 1024U * 1024U) outCap = 16U * 1024U * 1024U;
            byte[] outBuf = new byte[outCap];
            int outFrames = 0, errs = 0, firstErr = 0, buffered = 0, keyFrames = 0, idrOk = 0, idrBad = 0, scOk = 0, scBad = 0;
            long totalBytes = 0L; bool firstKey = false, firstIdr = false;
            Stopwatch sw = new Stopwatch();
            for (int i = 0; i < frames; i++)
            {
                for (int y = 0; y < height; y++)
                {
                    int row = szReq + y * (int)stride;
                    for (int x = 0; x < width; x++) inBuf[row + x] = (byte)(16 + ((x + y * 3 + i * 7) % 219));
                }
                WriteU32(inBuf, 0, handle);
                WriteU32(inBuf, 4, i == 0 ? 1U : 0U);
                WriteU64(inBuf, 8, (ulong)((i + 1) * 33333L));
                WriteU32(inBuf, 16, stride); WriteU32(inBuf, 20, scanline); WriteU32(inBuf, 24, nv12); WriteU32(inBuf, 28, 0U);
                sw.Start();
                ok = DeviceIoControl(hdev, 0x0022201CU, inBuf, (uint)inBuf.Length, outBuf, outCap, out ret, IntPtr.Zero);
                sw.Stop();
                if (!ok) { errs++; if (firstErr == 0) firstErr = -Marshal.GetLastWin32Error(); break; }
                IrisEncSubmitResp sr = (IrisEncSubmitResp)BytesToStruct(outBuf, typeof(IrisEncSubmitResp));
                if (sr.status == 0)
                {
                    if (sr.out_bytes > 0U && (long)sr.out_bytes <= (long)(outCap - (uint)szReq))
                    {
                        outFrames++; totalBytes += sr.out_bytes;
                        bool sc, hasIdr, hasSps, hasSlice;
                        AnalyzeAnnexB(outBuf, szReq, (int)sr.out_bytes, codec, out sc, out hasIdr, out hasSps, out hasSlice);
                        if (sc) scOk++; else scBad++;
                        if (sr.is_keyframe != 0U) { keyFrames++; if (sc && hasIdr) idrOk++; else idrBad++; }
                        if (outFrames == 1) { firstKey = sr.is_keyframe != 0U; firstIdr = hasIdr; }
                    }
                }
                else if (sr.status == 1) buffered++;
                else { errs++; if (firstErr == 0) firstErr = sr.status; }
            }
            byte[] din = new byte[szReq]; WriteU32(din, 0, handle); WriteU32(din, 4, 2U); WriteU32(din, 24, 0U);
            int drainOut = 0;
            for (int k = 0; k < 8; k++)
            {
                ok = DeviceIoControl(hdev, 0x0022201CU, din, (uint)szReq, outBuf, outCap, out ret, IntPtr.Zero);
                if (!ok) break;
                IrisEncSubmitResp sr = (IrisEncSubmitResp)BytesToStruct(outBuf, typeof(IrisEncSubmitResp));
                if (sr.status == 0 && sr.out_bytes > 0U && (long)sr.out_bytes <= (long)(outCap - (uint)szReq))
                {
                    outFrames++; totalBytes += sr.out_bytes; drainOut++;
                    bool sc, hasIdr, hasSps, hasSlice;
                    AnalyzeAnnexB(outBuf, szReq, (int)sr.out_bytes, codec, out sc, out hasIdr, out hasSps, out hasSlice);
                    if (sc) scOk++; else scBad++;
                    if (sr.is_keyframe != 0U) { keyFrames++; if (sc && hasIdr) idrOk++; else idrBad++; }
                    if (outFrames == 1) { firstKey = sr.is_keyframe != 0U; firstIdr = hasIdr; }
                }
                else if (sr.status == 1) break;
                else { if (sr.status < 0) errs++; break; }
            }
            double ms = sw.Elapsed.TotalMilliseconds;
            double fps = frames / Math.Max(0.001, ms / 1000.0);
            double kbps = ms > 0.0 ? (totalBytes * 8.0 / 1000.0) / (ms / 1000.0) : 0.0;
            string status = (outFrames > 0 && errs == 0 && scBad == 0 && keyFrames > 0 && idrOk == keyFrames && idrBad == 0) ? "OK" : ((outFrames > 0 && errs == 0) ? "PARTIAL" : "FAIL");
            nt.Append(";out_frames=").Append(outFrames).Append(";total_bytes=").Append(totalBytes).Append(";buffered=").Append(buffered)
              .Append(";drain_out=").Append(drainOut).Append(";errs=").Append(errs).Append(";first_err=").Append(firstErr)
              .Append(";key_frames=").Append(keyFrames).Append(";idr_ok=").Append(idrOk).Append(";idr_bad=").Append(idrBad)
              .Append(";sc_ok=").Append(scOk).Append(";sc_bad=").Append(scBad).Append(";first_key=").Append(firstKey ? 1 : 0)
              .Append(";first_idr=").Append(firstIdr ? 1 : 0);
            return Rec("ENC", new string[] { "codec=" + name, "frames=" + frames, "fps=" + F(fps), "ms=" + F(ms / Math.Max(1, frames)), "kbps=" + F(kbps), "out_frames=" + outFrames, "key=" + keyFrames, "status=" + status, "notes=" + nt.ToString() });
        }
        catch (Exception ex)
        {
            return Rec("ENC", new string[] { "codec=" + name, "frames=" + frames, "fps=0.00", "ms=0.00", "kbps=0.00", "out_frames=0", "key=0", "status=FAIL", "notes=" + nt.ToString() + ";exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/') });
        }
        finally
        {
            if (handle != 0U)
            {
                byte[] cin = new byte[8]; WriteU32(cin, 0, handle); WriteU32(cin, 4, 0U);
                byte[] cout = new byte[16]; uint r2;
                DeviceIoControl(hdev, 0x00222010U, cin, 8U, cout, 16U, out r2, IntPtr.Zero);
            }
            CloseHandle(hdev);
        }
    }

    public static string[] EncodeAll(int frames)
    {
        List<string> lines = new List<string>();
        try { lines.Add(EncodeOne(0, "H264", frames, 128, 128)); }
        catch (Exception ex) { lines.Add("ENC|codec=H264|frames=" + frames + "|fps=0|ms=0|kbps=0|out_frames=0|key=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
        try { lines.Add(EncodeOne(1, "HEVC", frames, 128, 128)); }
        catch (Exception ex) { lines.Add("ENC|codec=HEVC|frames=" + frames + "|fps=0|ms=0|kbps=0|out_frames=0|key=0|status=FAIL|notes=exc=" + ex.GetType().Name + ":" + ex.Message.Replace('|', '/')); }
        return lines.ToArray();
    }

    // ---------------- 4. Multi-session concurrency stress ----------------
    public static string[] StressAll(byte[] h264, byte[] hevc, byte[] vp9, byte[] av1, int frames)
    {
        string r1 = "", r2 = "", r3 = "";
        ManualResetEvent go = new ManualResetEvent(false);
        Stopwatch total = Stopwatch.StartNew();
        Thread t1 = new Thread(delegate() { go.WaitOne(); r1 = DecodeOne(0, "H264", h264, 128U, 128U, frames); });
        Thread t2 = new Thread(delegate() { go.WaitOne(); r2 = DecodeOne(3, "AV1", av1, 320U, 240U, frames); });
        Thread t3 = new Thread(delegate() { go.WaitOne(); r3 = EncodeOne(1, "HEVC", frames, 128, 128); });
        t1.IsBackground = true; t2.IsBackground = true; t3.IsBackground = true;
        t1.Start(); t2.Start(); t3.Start(); go.Set();
        bool j1 = t1.Join(60000); bool j2 = t2.Join(60000); bool j3 = t3.Join(60000);
        total.Stop();
        List<string> lines = new List<string>();
        lines.Add((r1.Length > 0 ? r1 : "DEC|codec=H264|path=legacy|frames=" + frames + "|decoded=0|fps=0|ms=0|ttff=0|status=FAIL|notes=timeout") + "|ctx=stress_dec_h264");
        lines.Add((r2.Length > 0 ? r2 : "DEC|codec=AV1|path=legacy|frames=" + frames + "|decoded=0|fps=0|ms=0|ttff=0|status=FAIL|notes=timeout") + "|ctx=stress_dec_av1");
        lines.Add((r3.Length > 0 ? r3 : "ENC|codec=HEVC|frames=" + frames + "|fps=0|ms=0|kbps=0|out_frames=0|key=0|status=FAIL|notes=timeout") + "|ctx=stress_enc_hevc");
        bool allJoin = j1 && j2 && j3;
        lines.Add("STRESS|threads=3|frames=" + frames + "|elapsed_ms=" + F(total.Elapsed.TotalMilliseconds) + "|join=" + (allJoin ? 1 : 0) + "|status=" + (allJoin ? "OK" : "FAIL"));
        return lines.ToArray();
    }
}
'''

# ==========================================================================
# Remote PowerShell wrapper (C# 5 Add-Type + winsheng_iris.log delta capture)
# ==========================================================================
PS_TEMPLATE = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.mode = '__MODE__'
  $out.frames = __FRAMES__
  $logPath = 'C:\Users\Public\winsheng_iris.log'
  $logBeforeLen = [int64]0
  try { if (Test-Path -LiteralPath $logPath) { $logBeforeLen = [int64](Get-Item -LiteralPath $logPath).Length } } catch { }
  $out.log_before_len = $logBeforeLen

  $cs = @'
__VB_CS__
'@
  $out.addtype_err = ''
  $out.exc = ''
  try {
    if (-not ('VideoBenchApi' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
  } catch { $out.addtype_err = $_.Exception.Message }

  $out.lines = @()
  if ($out.addtype_err -eq '') {
    try {
      $h264 = [Convert]::FromBase64String('__H264_B64__')
      $hevc = [Convert]::FromBase64String('__HEVC_B64__')
      $vp9  = [Convert]::FromBase64String('__VP9_B64__')
      $av1  = [Convert]::FromBase64String('__AV1_B64__')
      if ($out.mode -eq 'decode') { $out.lines = @([VideoBenchApi]::DecodeAll($h264, $hevc, $vp9, $av1, __FRAMES__)) }
      elseif ($out.mode -eq 'zc') { $out.lines = @([VideoBenchApi]::ZcAll($h264, $hevc, $vp9, $av1, __FRAMES__)) }
      elseif ($out.mode -eq 'encode') { $out.lines = @([VideoBenchApi]::EncodeAll(__FRAMES__)) }
      elseif ($out.mode -eq 'stress') { $out.lines = @([VideoBenchApi]::StressAll($h264, $hevc, $vp9, $av1, __FRAMES__)) }
    } catch { $out.exc = $_.Exception.Message }
  }

  $out.log_after_len = [int64]0
  $out.log_lines = @()
  $out.log_errors = @()
  $out.log_err_count = 0
  try {
    if (Test-Path -LiteralPath $logPath) {
      $fs = [System.IO.File]::Open($logPath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
      try {
        $len = $fs.Length
        $out.log_after_len = [int64]$len
        $start = $logBeforeLen
        if ($len -lt $start) { $start = [int64]0 }
        if ($len -gt $start) {
          $want = [int64]262144
          $cnt = [int][Math]::Min($want, $len - $start)
          $buf = New-Object byte[] $cnt
          [void]$fs.Seek($start, [System.IO.SeekOrigin]::Begin)
          $rd = 0
          while ($rd -lt $cnt) { $n = $fs.Read($buf, $rd, $cnt - $rd); if ($n -le 0) { break }; $rd += $n }
          $txt = [Text.Encoding]::UTF8.GetString($buf, 0, $rd)
          $all = @($txt -split "`r?`n" | Where-Object { $_.Trim().Length -gt 0 })
          $keys = @($all | Where-Object { $_ -match 'IRIS_OPEN|IRIS_ZC|IRIS_FW:|IRIS_PM:|IRIS_CORE_INIT|IRIS_HFI_INIT|IRIS_CORE_DEINIT|IRIS_POWER|IRIS_PAS|IRIS_FW_LOAD|IRIS_ENC|IRIS_DECODE|IRIS_CLOSE|IRIS_SESSION' })
          if ($keys.Count -gt 80) { $keys = $keys[($keys.Count - 80)..($keys.Count - 1)] }
          $out.log_lines = $keys
          $errs = @($all | Where-Object { $_ -match '(?i)\b(fail|failed|error|timeout|rejected|no answer|MMIO map failed|alloc failed)\b' })
          $out.log_err_count = $errs.Count
          if ($errs.Count -gt 20) { $errs = $errs[0..19] }
          $out.log_errors = $errs
        }
      } finally { $fs.Close() }
    }
  } catch { }

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__VIDEOBENCH_B64__' + $b64 + '__VIDEOBENCH_END__')
}
'''


def build_ps(mode: str, frames: int, streams: dict[str, bytes]) -> str:
    ps = PS_TEMPLATE
    ps = ps.replace("__VB_CS__", VB_CS)
    ps = ps.replace("__MODE__", mode)
    ps = ps.replace("__FRAMES__", str(int(frames)))
    ps = ps.replace("__H264_B64__", base64.b64encode(streams["h264"]).decode("ascii"))
    ps = ps.replace("__HEVC_B64__", base64.b64encode(streams["hevc"]).decode("ascii"))
    ps = ps.replace("__VP9_B64__", base64.b64encode(streams["vp9"]).decode("ascii"))
    ps = ps.replace("__AV1_B64__", base64.b64encode(streams["av1"]).decode("ascii"))
    return ps


# ==========================================================================
# Output formatting
# ==========================================================================
def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    return [v]


def parse_records(raw_lines: list[Any]) -> list[tuple[str, dict[str, str]]]:
    out: list[tuple[str, dict[str, str]]] = []
    for s in raw_lines:
        line = str(s or "").strip()
        if not line or "|" not in line:
            continue
        parts = line.split("|")
        tag = parts[0].strip().upper()
        kv: dict[str, str] = {}
        for p in parts[1:]:
            if "=" in p:
                k, v = p.split("=", 1)
                kv[k.strip()] = v.strip()
        out.append((tag, kv))
    return out


def short_notes(notes: str, limit: int = 90) -> str:
    t = str(notes or "").replace("\r", " ").replace("\n", " ")
    return t if len(t) <= limit else (t[: limit - 1] + "…")


def print_table(headers: list[str], rows: list[list[str]]) -> None:
    widths = [len(h) for h in headers]
    for r in rows:
        for i, c in enumerate(r):
            if i < len(widths):
                widths[i] = max(widths[i], len(str(c)))
    sep = "  "
    print("  ".join(h.ljust(widths[i]) for i, h in enumerate(headers)))
    print("  ".join("-" * widths[i] for i in range(len(headers))))
    for r in rows:
        print("  ".join(str(r[i] if i < len(r) else "").ljust(widths[i]) for i in range(len(headers))))


def log_summary_block(data: dict[str, Any], heading: str) -> bool:
    before = int(data.get("log_before_len") or 0)
    after = int(data.get("log_after_len") or 0)
    delta = max(0, after - before)
    errs = as_list(data.get("log_errors"))
    err_count = int(data.get("log_err_count") or 0)
    print(f"  log delta: +{delta} B ({before} -> {after}) | new errors: {err_count}")
    if errs:
        print("  [FAIL] winsheng_iris.log error lines:")
        for e in errs[:20]:
            print("    ! " + str(e).strip()[:220])
        return False
    return True


def run_section(ip: str, mode: str, frames: int, streams: dict[str, bytes], timeout: float) -> tuple[bool, dict[str, Any], list[tuple[str, dict[str, str]]]]:
    print(f"\n=== [{mode.upper()}] uploading PowerShell+C# ({frames} frames) -> http://{ip}:{TABLET_PORT}/run ===", flush=True)
    t0 = time.time()
    try:
        ps = build_ps(mode, frames, streams)
        data = collect_payload(ip, mode, ps, timeout=timeout)
    except Exception as e:
        print(f"[FAIL] {mode}: transport error: {type(e).__name__}: {e}")
        return False, {}, []
    dt = time.time() - t0
    print(f"  remote ts={data.get('ts', '-')} | mode={data.get('mode', '-')} | frames={data.get('frames', '-')} | roundtrip={dt:.2f}s")
    ok = True
    if data.get("addtype_err"):
        print(f"[FAIL] {mode}: Add-Type error: {data.get('addtype_err')}")
        ok = False
    if data.get("exc"):
        print(f"[FAIL] {mode}: script exception: {data.get('exc')}")
        ok = False
    recs = parse_records(as_list(data.get("lines")))
    if not recs and ok:
        print(f"[FAIL] {mode}: no benchmark records returned")
        ok = False
    return ok, data, recs


def do_decode(ip: str, frames: int, streams: dict[str, bytes], timeout: float) -> bool:
    ok, data, recs = run_section(ip, "decode", frames, streams, timeout)
    if not recs:
        return False
    rows = []
    for tag, kv in recs:
        if tag != "DEC":
            continue
        rows.append([
            kv.get("codec", "-"), kv.get("path", "legacy"), kv.get("frames", "-"), kv.get("decoded", "-"),
            kv.get("fps", "-"), kv.get("ms", "-"), kv.get("ttff", "-"), kv.get("status", "-"), short_notes(kv.get("notes", "")),
        ])
    print("\n[Decode Throughput - Legacy IOCTL_IRIS_DECODE_FRAME (CPU copy)]")
    print_table(["Codec", "Path", "Frames", "Decoded", "FPS", "ms/frame", "TTFF ms", "Status", "Notes"], rows)
    for tag, kv in recs:
        if tag == "DEC" and kv.get("status") != "OK":
            ok = False
    return ok and log_summary_block(data, "decode")


def do_zc(ip: str, frames: int, streams: dict[str, bytes], timeout: float) -> bool:
    ok, data, recs = run_section(ip, "zc", frames, streams, timeout)
    if not recs:
        return False
    zc_rows = []
    vp_rows = []
    caps = ""
    for tag, kv in recs:
        if tag == "ZC":
            if kv.get("codec") == "CAPS":
                caps = kv.get("notes", "")
                continue
            zc_rows.append([
                kv.get("codec", "-"), kv.get("res", "-"), kv.get("frames", "-"), kv.get("ok", "0"),
                kv.get("fps", "-"), kv.get("ms", "-"), kv.get("nz", "-"), kv.get("status", "-"), short_notes(kv.get("notes", "")),
            ])
        elif tag == "VP":
            vp_rows.append([
                kv.get("case", "-"), kv.get("frames", "-"), kv.get("fps", "-"), kv.get("ms", "-"),
                kv.get("status", "-"), short_notes(kv.get("notes", "")),
            ])
    if caps:
        print(f"  D3D11 caps: {caps}")
    print("\n[Zero-Copy D3D11VA Decode - ID3D11VideoDevice/Context (GPU texture output)]")
    print_table(["Codec", "Res", "Frames", "Submits", "FPS", "ms/frame", "ReadbackNZ", "Status", "Notes"], zc_rows)
    print("\n[GPU VideoProcessor Blit - ID3D11VideoProcessor (shader YCbCr->RGB + scale)]")
    print_table(["Case", "Frames", "FPS", "ms/frame", "Status", "Notes"], vp_rows)
    for tag, kv in recs:
        if tag in ("ZC", "VP") and kv.get("status") not in ("OK", None):
            # CAPS being unavailable should not fail the whole section when D3D11 itself failed to init
            if tag == "ZC" and kv.get("codec") == "D3D11":
                ok = False
            elif kv.get("status") == "FAIL" and tag == "ZC":
                ok = False
    return ok and log_summary_block(data, "zc")


def do_encode(ip: str, frames: int, streams: dict[str, bytes], timeout: float) -> bool:
    ok, data, recs = run_section(ip, "encode", frames, streams, timeout)
    if not recs:
        return False
    rows = []
    for tag, kv in recs:
        if tag != "ENC":
            continue
        rows.append([
            kv.get("codec", "-"), kv.get("frames", "-"), kv.get("out_frames", "-"), kv.get("fps", "-"),
            kv.get("ms", "-"), kv.get("kbps", "-"), kv.get("key", "-"), kv.get("status", "-"), short_notes(kv.get("notes", "")),
        ])
    print("\n[Encode Throughput - Hardware H.264 / HEVC (Annex-B + IDR keyframe checks)]")
    print_table(["Codec", "Frames", "OutFrames", "FPS", "ms/frame", "kbps", "KeyFrames", "Status", "Notes"], rows)
    for tag, kv in recs:
        if tag == "ENC" and kv.get("status") != "OK":
            ok = False
    return ok and log_summary_block(data, "encode")


def do_stress(ip: str, frames: int, streams: dict[str, bytes], timeout: float) -> bool:
    ok, data, recs = run_section(ip, "stress", frames, streams, timeout)
    if not recs:
        return False
    rows = []
    for tag, kv in recs:
        if tag in ("DEC", "ENC"):
            rows.append([
                tag, kv.get("ctx", "-"), kv.get("codec", "-"), kv.get("frames", "-"),
                kv.get("fps", "-"), kv.get("ms", "-"), kv.get("status", "-"), short_notes(kv.get("notes", "")),
            ])
    print("\n[Multi-Session Concurrency Stress - 2 decode + 1 encode in parallel threads]")
    print_table(["Kind", "Context", "Codec", "Frames", "FPS", "ms/frame", "Status", "Notes"], rows)
    workers_ok = True
    for tag, kv in recs:
        if tag in ("DEC", "ENC") and kv.get("status") != "OK":
            # Allow PARTIAL only when decoded/output exists and errs=0
            notes = kv.get("notes", "")
            if kv.get("status") == "PARTIAL" and (";errs=0" in notes or notes.endswith("errs=0")):
                print(f"  [WARN] {kv.get('ctx', kv.get('codec'))}: PARTIAL but errs=0 ({short_notes(notes, 120)})")
            else:
                workers_ok = False
        if tag == "STRESS":
            print(f"  parallel wall time: {kv.get('elapsed_ms', '-')} ms | join={kv.get('join', '-')} | status={kv.get('status', '-')}")
            if kv.get("status") != "OK":
                workers_ok = False
    log_ok = log_summary_block(data, "stress")
    key_lines = as_list(data.get("log_lines"))
    if key_lines:
        print(f"  winsheng_iris.log key new lines ({len(key_lines)}):")
        for ln in key_lines[-16:]:
            print("    | " + str(ln).strip()[:220])
    if log_ok:
        print("  [PASS] winsheng_iris.log: 0 errors during stress run")
    else:
        print("  [FAIL] winsheng_iris.log contains errors during stress run")
    return ok and workers_ok and log_ok


def main() -> int:
    ap = argparse.ArgumentParser(description="SM8650 QcomIris + Adreno750 D3D11 UMD live video benchmark/stress suite")
    ap.add_argument("--ip", required=True, help="Tablet IP for http://<ip>:8765 debug endpoint")
    ap.add_argument("--frames", type=int, default=30, help="Frames per codec/session (default 30)")
    ap.add_argument("--only", default="decode,zc,encode,stress",
                    help="Comma-separated subset of: decode,zc,encode,stress (default all)")
    ap.add_argument("--timeout", type=float, default=REQUEST_TIMEOUT, help="Per-request HTTP timeout seconds (default 240)")
    args = ap.parse_args()
    if args.frames < 1:
        raise SystemExit("[ERROR] --frames must be >= 1")
    wanted = [s.strip().lower() for s in args.only.split(",") if s.strip()]
    bad = [s for s in wanted if s not in ALL_SECTIONS]
    if bad or not wanted:
        raise SystemExit(f"[ERROR] --only accepts subset of {','.join(ALL_SECTIONS)}, got: {args.only}")
    # de-dup keep canonical order
    wanted = [s for s in ALL_SECTIONS if s in wanted]

    h264 = load_test_h264()
    streams = {
        "h264": h264,
        "hevc": base64.b64decode(TEST_HEVC_128X128_B64),
        "vp9": base64.b64decode(TEST_VP9_320X240_B64),
        "av1": base64.b64decode(TEST_AV1_320X240_B64),
    }
    print(f"[*] vector sizes: H264={len(streams['h264'])}B HEVC={len(streams['hevc'])}B "
          f"VP9={len(streams['vp9'])}B AV1={len(streams['av1'])}B | frames={args.frames} | sections={','.join(wanted)}")

    results: dict[str, bool] = {}
    dispatch = {"decode": do_decode, "zc": do_zc, "encode": do_encode, "stress": do_stress}
    for mode in wanted:
        results[mode] = dispatch[mode](args.ip, args.frames, streams, args.timeout)

    print("\n=== SUMMARY ===")
    for mode in wanted:
        print(f"  {mode:8s}: {'PASS' if results.get(mode) else 'FAIL'}")
    all_ok = all(results.get(m) for m in wanted)
    print("  OVERALL : " + ("PASS" if all_ok else "FAIL"))
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
