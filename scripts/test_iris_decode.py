#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
test_iris_decode.py - OnePlus Pad Pro (OPD2404 / SM8650) 硬件视频解码栈 (QcomIris VPU3.3) 实机测试.

Python 3 标准库脚本，强制绕过系统代理（ProxyHandler({})），通过平板 8765 端口
HTTP PowerShell 服务执行（POST http://<ip>:8765/run，X-Tok: c41h0ng；若服务仅暴露 / 则自动回退）。

检查项目:
  [1] driver: QcomIris 服务 / PnP 状态 (ROOT\\QCOMIRIS 或 ACPI\\CAIH000A) / 驱动版本 (期望 2.6.9.0) /
      WinQcomIrisMft.dll (ARM64) + WinQcomIrisMft_x86.dll (WOW64) + vpu33_4v.mbn 文件与 SHA-256
      （期望 size/SHA-256 运行时从 dist/drivers/QcomIris/ 动态计算），
      C:\\Users\\Public\\winsheng_iris.log 启动段逐项校验：
        - banner "Iris v3.3"
        - IRIS_SMMU rc=0 (apps SMMU bank/asid/out_bits/devpages)
        - IRIS_IRQ_CONNECT ... hw_ready=1 (ROOT 设备走 POLL 模式)
        - IRIS_PAS: pas_init_image / pas_mem_setup / pas_auth_and_reset / tz_cp_config_vpu3 (PAS 9) 全 rc=0
        - IRIS_FW_FILE vpu33_4v.mbn size=0x23b2c8 / IRIS_FW_LOAD rc=0
        - IRIS_CORE_INIT rc=0 state=2 fw=... (VPU3.3 上电 + 固件启动 + HFI SYS_INIT 完成)
        - IRIS_HFI_INIT  rc=0 state=2
        - 无任何非零 rc / fail / error / timeout / rejected 行
        - 静态核验：QcomIris.sys 与 Adreno750.sys 均引用 \\Callback\\Adreno750GemDmaBuf
          （两端的 Adreno750GemDmaBuf / Adreno740GemDmaBuf 标志一致则 PASS）。
  [2] mft: Media Foundation 解码/编码 MFT 注册与枚举（ARM64 原生 + SysWOW64 32 位 PowerShell 子进程）：
        - CLSID {7A85501D-3C14-4F90-B217-5348454E4701} 原生 / WOW64 注册表项与 InprocServer32
        - Transforms\\{CLSID} InputTypes / OutputTypes 必须是标准 32 字节 MFT_REGISTER_TYPE_INFO 条目
          (MEDIATYPE_Video 16B major GUID + 16B subtype GUID；AV1 为 AV01，不是 AV1\\0)，
          覆盖 native / WOW6432Node / WOW6432Node\\Classes 的 decoder 与 encoder 视图（INF 开箱即用）
        - Transforms\\Preferred 首选列表（原生 + WOW6432Node 两个视图）：
            H.264 / HEVC / VP9 / AV1 四个子类型 GUID 均指向 WinQcomIrisMft
        - MFTEnumEx (mfplat.dll) 针对 H.264 / HEVC / VP9 / AV1 输入类型枚举：
            * all=0x3F (全部)  -> 必须列出 WinQcomIrisMft
            * sync_sort=0x41 (SYNCMFT|SORTANDFILTER，同 iris_verify) -> 记录 Iris MFT 的排序位次
            * hw_only=0x44 (HARDWARE|SORTANDFILTER) -> 验证是否带 HARDWARE 标志（应为 0：仅 SYNCMFT，
              排序靠 Transforms\\Preferred 首选列表而非 HARDWARE/MFT_CODEC_MERIT）
        - CoCreateInstance(CLSID) -> IMFTransform 实例化 + GetStreamCount + GetAttributes(MF_SA_D3D11_AWARE/ASYNC)
        - 直连 CLSID 对 H.264 / HEVC / VP9 / AV1 做 SetInputType + SetOutputType(NV12) 类型协商冒烟
        - WOW64 测试改为把 32 位子脚本写入临时 .ps1 再用 powershell.exe -File 执行，避免 -EncodedCommand 命令行超长
  [3] decode + encode: 真实码流解码 + 硬件编码冒烟（Media Foundation IMFTransform 驱动 WinQcomIrisMft，同步 MFT，
      WinQcomIrisMft v2.6.9.0 在 IMFDXGIDeviceManager + D3D11 纹理输出时自动走 Zero-Copy 快路径 zc=1，
      失败无缝回退 CPU staging；本段直连 IMFTransform CPU 输出缓冲验证走 zc=0 路径）：
        - H.264: 使用 drivers/QcomIris/tools/test_h264_128x128.h 内置 128x128 Annex-B 码流，
          SetInputType(H264) -> SetOutputType(NV12) -> ProcessMessage(BEGIN_STREAMING) ->
          ProcessInput -> ProcessOutput -> 校验 NV12 输出(buffer 长度 > 0、nonzero>0、max/fnv)，
          并检查 KMD 日志新增 "IRIS_OPEN: slot=N codec=0 128x128 dec_order=0 zc=0"。
        - HEVC: 默认使用脚本内置 128x128 Annex-B HEVC 码流 (VPS+SPS+PPS+IDR_W_RADL, Main L3.0,
          8bit 4:2:0, 136 bytes, 见 TEST_HEVC_128X128_B64), 走与 H.264 完全相同的 MFT 解码链路,
          并检查 KMD 日志新增 "IRIS_OPEN: slot=N codec=1 128x128 ..."。
          也可用 --hevc-file 覆盖为外部 Annex-B .hevc/.265 码流（--hevc-size WxH，默认 128x128）。
        - VP9: 内置 320x240 VP9 profile 0 单关键帧码流 (TEST_VP9_320X240_B64, libvpx-vp9, 1113 bytes)，
          走 IMFTransform Decode(codec=2, 320x240)，检查 KMD IRIS_OPEN codec=2。
        - AV1: 内置 320x240 AV1 Main profile 单关键帧 OBU 码流 (TEST_AV1_320X240_B64, SVT-AV1, 182 bytes)，
          走 IMFTransform Decode(codec=3, 320x240)，检查 KMD IRIS_OPEN codec=3。
        - H.264 / HEVC 硬件编码: 直接调 KMD IOCTL_IRIS_CREATE_ENC_SESSION (128x128@30, PREPEND_SPSPPS) ->
          IOCTL_IRIS_ENC_CONFIGURE (2Mbps VBR, GOP 30) -> IOCTL_IRIS_ENC_SUBMIT_FRAME (FORCE_KEYFRAME)
          (若首帧 status=1 buffered 再发一次 DRAIN 提交)，校验 status=0、out_bytes>0、关键帧、Annex-B 起始码。

用法:
  python3 scripts/test_iris_decode.py --ip 192.168.31.8
  python3 scripts/test_iris_decode.py                 # 自动扫描 192.168.31.1..254:8765
  python3 scripts/test_iris_decode.py --only mft,decode
  python3 scripts/test_iris_decode.py --hevc-file /path/to/tiny.hevc --hevc-size 128x128
"""
from __future__ import annotations

import argparse
import base64
import concurrent.futures
import hashlib
import json
import os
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
PROBE_MARKER = "IRISDEC_PROBE_OK"
PAYLOAD_MARKER_RE = re.compile(r"__IRISDEC_B64__([A-Za-z0-9+/=\s]+?)__IRISDEC_END__")
WOW64_MARKER_RE = re.compile(r"__IRISDEC_WOW64_B64__([A-Za-z0-9+/=\s]+?)__IRISDEC_END__")
RUN_PATH = "/run"
FALLBACK_PATH = "/"

# --- 期望值（与 dist/drivers/QcomIris/ 及 drivers/QcomIris/kmd/QcomIris.c 对齐） ---
DEC_CLSID = "7a85501d-3c14-4f90-b217-5348454e4701"
DEC_CLSID_BRACED = "{7A85501D-3C14-4F90-B217-5348454E4701}"
DEC_FRIENDLY = "Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder"
DEC_FRIENDLY_BASE = "Qualcomm SM8650 Iris v3.3 (OPD2404)"
def _expected_driver_ver() -> str:
    inf_p = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "dist", "drivers", "QcomIris", "QcomIris.inf")
    try:
        with open(inf_p, "r", encoding="utf-8", errors="replace") as f:
            txt = f.read()
        m = re.search(r"(?im)^\s*DriverVer\s*=\s*[^,\r\n]+,\s*([0-9]+(?:\.[0-9]+){1,3})", txt)
        if m:
            return m.group(1)
    except OSError:
        pass
    return "2.6.9.0"


EXPECT_DRIVER_VER = _expected_driver_ver()
EXPECT_FW_NAME = "vpu33_4v.mbn"
EXPECT_FW_SIZE = 0x23B2C8  # 2,339,528 bytes
# Transforms\Preferred 四个解码子类型的注册表值名（= FOURCC + 标准 Base 0 GUID）
PREFERRED_SUBTYPES = {
    "H264": "{34363248-0000-0010-8000-00AA00389B71}",
    "HEVC": "{43564548-0000-0010-8000-00AA00389B71}",
    "VP9": "{30395056-0000-0010-8000-00AA00389B71}",
    "AV1": "{31305641-0000-0010-8000-00AA00389B71}",
}
# 安装文件 -> dist/drivers/QcomIris/ 文件名（size + SHA-256 运行时动态计算，不再硬编码）
DIST_FILES = {
    "qcomiris_sys": "QcomIris.sys",
    "mft_x64": "WinQcomIrisMft.dll",
    "mft_x86": "WinQcomIrisMft_x86.dll",
    "fw": "vpu33_4v.mbn",
}
CODECS = ("H264", "HEVC", "VP9", "AV1")


def repo_root() -> str:
    return os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def dist_iris_dir() -> str:
    return os.path.join(repo_root(), "dist", "drivers", "QcomIris")


def expected_dist() -> dict[str, tuple[int, str]]:
    """从 dist/drivers/QcomIris/ 动态计算安装文件的期望 (size, sha256)；缺失的文件不放入结果。"""
    out: dict[str, tuple[int, str]] = {}
    d = dist_iris_dir()
    for key, fname in DIST_FILES.items():
        p = os.path.join(d, fname)
        try:
            with open(p, "rb") as f:
                data = f.read()
        except OSError:
            continue
        out[key] = (len(data), hashlib.sha256(data).hexdigest())
    return out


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
# Small helpers
# --------------------------------------------------------------------------
def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    return [v]


def parse_int(s: Any, base: int = 0) -> int | None:
    if isinstance(s, bool):
        return int(s)
    if isinstance(s, (int, float)):
        return int(s)
    try:
        t = str(s).strip()
        if t.lower().startswith("0x"):
            return int(t, 16)
        return int(t, base)
    except Exception:
        return None


def parse_kv(s: str, sep: str = "|") -> dict[str, str]:
    d: dict[str, str] = {}
    for part in str(s or "").split(sep):
        if "=" in part:
            k, v = part.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def hr_ok(v: Any) -> bool:
    """HRESULT/S_OK 判断：0 或正数（如 S_FALSE=1）都算成功。"""
    n = parse_int(v)
    return n is not None and n >= 0


def hr_is_zero(v: Any) -> bool:
    n = parse_int(v)
    return n == 0


def hr_hex(n: int) -> str:
    return f"0x{n & 0xFFFFFFFF:08X}"


def mk_check(ok: bool, title: str, detail: str, sub: list[str] | None = None) -> dict[str, Any]:
    return {"ok": bool(ok), "title": title, "detail": detail, "sub": sub or []}


def new_section(title: str) -> dict[str, Any]:
    return {"title": title, "meta": [], "checks": [], "summary": ""}


def add_check(sec: dict[str, Any], title: str, ok: bool, detail: str, sub: list[str] | None = None) -> None:
    sec["checks"].append(mk_check(ok, title, detail, sub))


# ==========================================================================
# Inline C# (C# 5 语法，兼容 Windows PowerShell 5.1 Add-Type)
#   IrisDecV1Api:
#     - Enumerate(): MFTEnumEx (mfplat.dll) 枚举 H264/HEVC/VP9/AV1 解码 MFT
#     - ActivateTest(clsid): CoCreateInstance(CLSID) -> IMFTransform 实例化 / GetStreamCount / 属性
#     - Probe(codec,w,h): 直连 CLSID 做 SetInputType + SetOutputType(NV12) 类型协商
#     - Decode(bs,codec,w,h): 真实码流 ProcessInput/ProcessOutput -> NV12 统计
#   COM 调用全部走 vtable 槽位函数指针（无 [ComImport] IID 依赖）。
# ==========================================================================
DEC_CS = r'''
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class IrisDecV1Api
{
    const uint MF_VERSION = 0x00020070U;

    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFStartup(uint version, uint flags);
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFShutdown();
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFCreateMediaType(out IntPtr pp);
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFCreateSample(out IntPtr pp);
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFCreateMemoryBuffer(uint maxLength, out IntPtr pp);
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFTEnumEx(Guid guidCategory, uint flags, IntPtr pInputType, IntPtr pOutputType, out IntPtr pppMFTActivate, out uint pcMFTActivate);
    [DllImport("ole32.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int CoInitializeEx(IntPtr pvReserved, uint dwCoInit);
    [DllImport("ole32.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int CoCreateInstance(ref Guid rclsid, IntPtr pUnkOuter, uint dwClsContext, ref Guid riid, out IntPtr ppv);
    [DllImport("ole32.dll", ExactSpelling = true)]
    static extern void CoTaskMemFree(IntPtr pv);
    [DllImport("ole32.dll", ExactSpelling = true)]
    static extern void CoUninitialize();

    [StructLayout(LayoutKind.Sequential)]
    struct MFT_REGISTER_TYPE_INFO { public Guid guidMajorType; public Guid guidSubtype; }
    [StructLayout(LayoutKind.Sequential)]
    struct MFT_OUTPUT_STREAM_INFO { public uint dwFlags; public uint cbSize; public uint cbAlignment; }
    [StructLayout(LayoutKind.Sequential)]
    struct MFT_OUTPUT_DATA_BUFFER { public uint dwStreamID; public IntPtr pSample; public IntPtr pEvents; public uint dwStatus; }

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int ReleaseFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetU32Fn(IntPtr self, ref Guid key, out uint val);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetGuidFn(IntPtr self, ref Guid key, out Guid val);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetStrFn(IntPtr self, ref Guid key, out IntPtr pstr, out uint len);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int SetGuidFn(IntPtr self, ref Guid key, ref Guid val);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int SetU64Fn(IntPtr self, ref Guid key, ulong val);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int TypeSetFn(IntPtr self, uint streamId, IntPtr pType, uint flags);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetOutAvailFn(IntPtr self, uint streamId, uint index, out IntPtr ppType);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int OutInfoFn(IntPtr self, uint streamId, out MFT_OUTPUT_STREAM_INFO info);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetAttrsFn(IntPtr self, out IntPtr ppAttrs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int StreamCountFn(IntPtr self, out uint ins, out uint outs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int MsgFn(IntPtr self, uint msg, IntPtr param);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int ProcInFn(IntPtr self, uint streamId, IntPtr sample, uint flags);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int ProcOutFn(IntPtr self, uint flags, uint count, ref MFT_OUTPUT_DATA_BUFFER odb, out uint status);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int BufLockFn(IntPtr self, out IntPtr ptr, out uint maxLen, out uint curLen);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int BufUnlockFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int BufSetLenFn(IntPtr self, uint len);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int SampleAddBufFn(IntPtr self, IntPtr buf);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int SampleSetTimeFn(IntPtr self, long t);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateFileW(string lpFileName, uint dwDesiredAccess, uint dwShareMode, IntPtr lpSecurityAttributes, uint dwCreationDisposition, uint dwFlagsAndAttributes, IntPtr hTemplateFile);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(IntPtr hDevice, uint dwIoControlCode, byte[] lpInBuffer, uint nInBufferSize, byte[] lpOutBuffer, uint nOutBufferSize, out uint lpBytesReturned, IntPtr lpOverlapped);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool CloseHandle(IntPtr hObject);

    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncCreateReq { public uint codec; public uint width; public uint height; public uint fps; public uint flags; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncCreateResp { public int status; public uint session_handle; public uint aligned_stride; public uint aligned_scanline; public uint nv12_buf_size; public uint bitstream_buf_size; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncConfigReq {
        public uint session_handle; public uint width; public uint height; public uint stride; public uint scanline; public uint fps;
        public uint bitrate_bps; public uint bitrate_mode; public uint gop_p_frames; public uint profile; public uint level; public uint flags;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncConfigResp { public int status; public uint aligned_stride; public uint aligned_scanline; public uint nv12_buf_size; public uint bitstream_buf_size; public uint reserved; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncSubmitReq { public uint session_handle; public uint flags; public ulong timestamp_us; public uint in_stride; public uint in_scanline; public uint in_bytes; public uint reserved; }
    [StructLayout(LayoutKind.Sequential)]
    struct IrisEncSubmitResp { public int status; public uint out_bytes; public uint picture_type; public uint is_keyframe; public ulong timestamp_us; public uint frames_encoded; public uint irq_count; }

    static void StructToBytes(object s, byte[] dst)
    {
        IntPtr p = Marshal.AllocHGlobal(dst.Length);
        try { Marshal.StructureToPtr(s, p, false); Marshal.Copy(p, dst, 0, dst.Length); }
        finally { Marshal.FreeHGlobal(p); }
    }

    static object BytesToStruct(byte[] src, Type t)
    {
        IntPtr p = Marshal.AllocHGlobal(src.Length);
        try { Marshal.Copy(src, 0, p, src.Length); return Marshal.PtrToStructure(p, t); }
        finally { Marshal.FreeHGlobal(p); }
    }

    static T Vfn<T>(IntPtr obj, int slot) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    static void Rel(IntPtr p)
    {
        if (p != IntPtr.Zero) Vfn<ReleaseFn>(p, 2)(p);
    }

    static Guid CodecGuid(int codec)
    {
        if (codec == 1) return new Guid("43564548-0000-0010-8000-00aa00389b71");
        if (codec == 2) return new Guid("30395056-0000-0010-8000-00aa00389b71");
        if (codec == 3) return new Guid("31305641-0000-0010-8000-00aa00389b71");
        return new Guid("34363248-0000-0010-8000-00aa00389b71");
    }

    public static string[] Enumerate()
    {
        List<string> lines = new List<string>();
        CoInitializeEx(IntPtr.Zero, 0U);
        int hrmf = MFStartup(MF_VERSION, 0U);
        lines.Add("META|mfstart=0x" + hrmf.ToString("X8") + "|is64=" + (IntPtr.Size == 8 ? "1" : "0") + "|ptr=" + IntPtr.Size);
        Guid cat = new Guid("d6c02d4b-6833-45b4-971a-05a4b04bab91");
        string[] codecNames = new string[] { "H264", "HEVC", "VP9", "AV1" };
        int[] codecs = new int[] { 0, 1, 2, 3 };
        uint[] modes = new uint[] { 0x3FU, 0x41U, 0x44U };
        string[] modeNames = new string[] { "all", "sync_sort", "hw_only" };
        Guid kClsid = new Guid("6821c42b-65a4-4e82-99bc-9a88205ecd0c");
        Guid kName = new Guid("314ffbae-5b41-4c95-9c19-4e7d586face3");
        Guid kFlags = new Guid("9359bb7e-6275-46c4-a025-1c01e45f1a86");
        Guid kMerit = new Guid("88a7cb15-7b07-4a34-9128-e64c6703c4d3");
        Guid vVideo = new Guid("73646976-0000-0010-8000-00aa00389b71");
        try
        {
            for (int ci = 0; ci < codecs.Length; ci++)
            {
                for (int mi = 0; mi < modes.Length; mi++)
                {
                    MFT_REGISTER_TYPE_INFO ti = new MFT_REGISTER_TYPE_INFO();
                    ti.guidMajorType = vVideo;
                    ti.guidSubtype = CodecGuid(codecs[ci]);
                    IntPtr pTi = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(MFT_REGISTER_TYPE_INFO)));
                    Marshal.StructureToPtr(ti, pTi, false);
                    IntPtr arr = IntPtr.Zero;
                    uint n = 0U;
                    int hr = MFTEnumEx(cat, modes[mi], pTi, IntPtr.Zero, out arr, out n);
                    Marshal.FreeHGlobal(pTi);
                    lines.Add(codecNames[ci] + "|" + modeNames[mi] + "|head|hr=0x" + hr.ToString("X8") + "|n=" + n);
                    if (hr < 0 || arr == IntPtr.Zero) continue;
                    int idx = 0;
                    for (uint i = 0; i < n; i++)
                    {
                        IntPtr act = Marshal.ReadIntPtr(arr, (int)i * IntPtr.Size);
                        if (act == IntPtr.Zero) continue;
                        Guid clsid = Guid.Empty;
                        Guid gk = kClsid;
                        int hc = Vfn<GetGuidFn>(act, 10)(act, ref gk, out clsid);
                        string name = "";
                        IntPtr ps = IntPtr.Zero; uint sl = 0U;
                        Guid nk = kName;
                        int hn = Vfn<GetStrFn>(act, 13)(act, ref nk, out ps, out sl);
                        if (hn >= 0 && ps != IntPtr.Zero) { name = Marshal.PtrToStringUni(ps); CoTaskMemFree(ps); }
                        uint mflags = 0U; Guid fk = kFlags;
                        int hf = Vfn<GetU32Fn>(act, 7)(act, ref fk, out mflags);
                        uint merit = 0U; Guid mk = kMerit;
                        int hm = Vfn<GetU32Fn>(act, 7)(act, ref mk, out merit);
                        if (name == null) name = "";
                        name = name.Replace("|", "/").Replace("\r", " ").Replace("\n", " ");
                        string cl = (hc >= 0) ? clsid.ToString("D") : "err";
                        lines.Add(codecNames[ci] + "|" + modeNames[mi] + "|item|idx=" + idx + "|n=" + n + "|clsid=" + cl +
                                  "|name=" + name + "|flags=" + (hf >= 0 ? mflags.ToString() : "-1") +
                                  "|merit=" + (hm >= 0 ? merit.ToString() : "-1"));
                        idx++;
                        Rel(act);
                    }
                    CoTaskMemFree(arr);
                }
            }
        }
        catch (Exception ex) { lines.Add("EXC|" + ex.GetType().Name + ":" + ex.Message); }
        MFShutdown();
        CoUninitialize();
        return lines.ToArray();
    }

    public static string ActivateTest(string clsidStr)
    {
        Guid clsid = new Guid(clsidStr);
        Guid iid = new Guid("bf94c121-5b05-4e6f-8000-ba598961414d");
        CoInitializeEx(IntPtr.Zero, 0U);
        MFStartup(MF_VERSION, 0U);
        IntPtr p = IntPtr.Zero;
        int hr = CoCreateInstance(ref clsid, IntPtr.Zero, 1U, ref iid, out p);
        string res = "cocreate=0x" + hr.ToString("X8");
        if (hr >= 0 && p != IntPtr.Zero)
        {
            uint ins = 0U, outs = 0U;
            int hr2 = Vfn<StreamCountFn>(p, 4)(p, out ins, out outs);
            res += "|stream_count=0x" + hr2.ToString("X8") + "|in=" + ins + "|out=" + outs;
            IntPtr attrs = IntPtr.Zero;
            int ha = Vfn<GetAttrsFn>(p, 8)(p, out attrs);
            if (ha >= 0 && attrs != IntPtr.Zero)
            {
                Guid kAware = new Guid("206b4fc8-fcf9-4c51-afe3-9764369e33a0");
                Guid kAsync = new Guid("f81a699a-649a-497d-8c73-29f8fed6ad7a");
                uint aware = 0U, isAsync = 0U;
                int h1 = Vfn<GetU32Fn>(attrs, 7)(attrs, ref kAware, out aware);
                int h2 = Vfn<GetU32Fn>(attrs, 7)(attrs, ref kAsync, out isAsync);
                res += "|d3d11_aware=" + (h1 >= 0 ? aware.ToString() : "na") + "|async=" + (h2 >= 0 ? isAsync.ToString() : "na");
                Rel(attrs);
            }
            Rel(p);
        }
        MFShutdown();
        CoUninitialize();
        return res;
    }

    public static string Probe(int codec, int width, int height)
    {
        StringBuilder sb = new StringBuilder();
        Guid clsid = new Guid("7a85501d-3c14-4f90-b217-5348454e4701");
        Guid iid = new Guid("bf94c121-5b05-4e6f-8000-ba598961414d");
        CoInitializeEx(IntPtr.Zero, 0U);
        IntPtr mft = IntPtr.Zero, in_mt = IntPtr.Zero, out_mt = IntPtr.Zero;
        try
        {
            int hr = CoCreateInstance(ref clsid, IntPtr.Zero, 1U, ref iid, out mft);
            sb.Append("cocreate=0x").Append(hr.ToString("X8"));
            if (hr < 0 || mft == IntPtr.Zero) return sb.ToString();
            Guid vVideo = new Guid("73646976-0000-0010-8000-00aa00389b71");
            Guid kMajor = new Guid("48eba18e-f8c9-4687-bf11-0a74c9f96a8f");
            Guid kSub = new Guid("f7e34c9a-42e8-4714-b74b-cb29d72c35e5");
            Guid kSize = new Guid("1652c33d-d6b2-4012-b834-72030849a37d");
            Guid vSub = CodecGuid(codec);
            ulong fsz = ((ulong)(uint)width << 32) | (ulong)(uint)height;
            MFCreateMediaType(out in_mt);
            Vfn<SetGuidFn>(in_mt, 24)(in_mt, ref kMajor, ref vVideo);
            Vfn<SetGuidFn>(in_mt, 24)(in_mt, ref kSub, ref vSub);
            Vfn<SetU64Fn>(in_mt, 22)(in_mt, ref kSize, fsz);
            int hrIn = Vfn<TypeSetFn>(mft, 15)(mft, 0U, in_mt, 0U);
            sb.Append("|set_in=0x").Append(hrIn.ToString("X8"));
            Guid vNV12 = new Guid("3231564e-0000-0010-8000-00aa00389b71");
            MFCreateMediaType(out out_mt);
            Vfn<SetGuidFn>(out_mt, 24)(out_mt, ref kMajor, ref vVideo);
            Vfn<SetGuidFn>(out_mt, 24)(out_mt, ref kSub, ref vNV12);
            Vfn<SetU64Fn>(out_mt, 22)(out_mt, ref kSize, fsz);
            int hrOut = Vfn<TypeSetFn>(mft, 16)(mft, 0U, out_mt, 0U);
            sb.Append("|set_out_nv12=0x").Append(hrOut.ToString("X8"));
            MFT_OUTPUT_STREAM_INFO so;
            int hrSo = Vfn<OutInfoFn>(mft, 7)(mft, 0U, out so);
            sb.Append("|outinfo=0x").Append(hrSo.ToString("X8")).Append("|cb_size=").Append(so.cbSize);
        }
        catch (Exception ex) { sb.Append("|exc=").Append(ex.GetType().Name).Append(":").Append(ex.Message); }
        finally
        {
            if (in_mt != IntPtr.Zero) Rel(in_mt);
            if (out_mt != IntPtr.Zero) Rel(out_mt);
            if (mft != IntPtr.Zero) Rel(mft);
            CoUninitialize();
        }
        return sb.ToString();
    }

    public static string Decode(byte[] bs, int codec, int width, int height)
    {
        StringBuilder note = new StringBuilder();
        IntPtr mft = IntPtr.Zero, in_mt = IntPtr.Zero, out_mt = IntPtr.Zero;
        IntPtr in_sample = IntPtr.Zero, in_buf = IntPtr.Zero;
        int hrco = CoInitializeEx(IntPtr.Zero, 0U);
        int hrmf = MFStartup(MF_VERSION, 0U);
        note.Append("co=0x").Append(hrco.ToString("X8")).Append("|mfstart=0x").Append(hrmf.ToString("X8"));
        try
        {
            Guid clsid = new Guid("7a85501d-3c14-4f90-b217-5348454e4701");
            Guid iid = new Guid("bf94c121-5b05-4e6f-8000-ba598961414d");
            int hr = CoCreateInstance(ref clsid, IntPtr.Zero, 1U, ref iid, out mft);
            note.Append("|cocreate=0x").Append(hr.ToString("X8"));
            if (hr < 0 || mft == IntPtr.Zero) return note.ToString();
            Guid vVideo = new Guid("73646976-0000-0010-8000-00aa00389b71");
            Guid vNV12 = new Guid("3231564e-0000-0010-8000-00aa00389b71");
            Guid kMajor = new Guid("48eba18e-f8c9-4687-bf11-0a74c9f96a8f");
            Guid kSub = new Guid("f7e34c9a-42e8-4714-b74b-cb29d72c35e5");
            Guid kSize = new Guid("1652c33d-d6b2-4012-b834-72030849a37d");
            Guid vSub = CodecGuid(codec);
            ulong fsz = ((ulong)(uint)width << 32) | (ulong)(uint)height;
            MFCreateMediaType(out in_mt);
            Vfn<SetGuidFn>(in_mt, 24)(in_mt, ref kMajor, ref vVideo);
            Vfn<SetGuidFn>(in_mt, 24)(in_mt, ref kSub, ref vSub);
            Vfn<SetU64Fn>(in_mt, 22)(in_mt, ref kSize, fsz);
            int hrIn = Vfn<TypeSetFn>(mft, 15)(mft, 0U, in_mt, 0U);
            note.Append("|set_in=0x").Append(hrIn.ToString("X8"));
            MFCreateMediaType(out out_mt);
            Vfn<SetGuidFn>(out_mt, 24)(out_mt, ref kMajor, ref vVideo);
            Vfn<SetGuidFn>(out_mt, 24)(out_mt, ref kSub, ref vNV12);
            Vfn<SetU64Fn>(out_mt, 22)(out_mt, ref kSize, fsz);
            int hrOut = Vfn<TypeSetFn>(mft, 16)(mft, 0U, out_mt, 0U);
            note.Append("|set_out=0x").Append(hrOut.ToString("X8"));
            if (hrIn < 0 || hrOut < 0) return note.ToString();
            MFT_OUTPUT_STREAM_INFO so;
            int hrSo = Vfn<OutInfoFn>(mft, 7)(mft, 0U, out so);
            note.Append("|outinfo=0x").Append(hrSo.ToString("X8")).Append("|cb_size=").Append(so.cbSize).Append("|cb_align=").Append(so.cbAlignment);
            Vfn<MsgFn>(mft, 23)(mft, 0x10000000U, IntPtr.Zero);
            int h1 = MFCreateSample(out in_sample);
            int h2 = MFCreateMemoryBuffer((uint)bs.Length, out in_buf);
            IntPtr ip = IntPtr.Zero; uint imx = 0U, icur = 0U;
            Vfn<BufLockFn>(in_buf, 3)(in_buf, out ip, out imx, out icur);
            if (ip != IntPtr.Zero) Marshal.Copy(bs, 0, ip, bs.Length);
            Vfn<BufUnlockFn>(in_buf, 4)(in_buf);
            Vfn<BufSetLenFn>(in_buf, 6)(in_buf, (uint)bs.Length);
            Vfn<SampleAddBufFn>(in_sample, 42)(in_sample, in_buf);
            Vfn<SampleSetTimeFn>(in_sample, 36)(in_sample, 0L);
            int hrPi = Vfn<ProcInFn>(mft, 24)(mft, 0U, in_sample, 0U);
            note.Append("|mk_in_sample=0x").Append(h1.ToString("X8")).Append("|mk_in_buf=0x").Append(h2.ToString("X8")).Append("|process_in=0x").Append(hrPi.ToString("X8"));
            if (hrPi < 0) return note.ToString();
            uint cap = so.cbSize;
            uint minCap = (uint)(width * height * 3 + 8192);
            if (cap < minCap) cap = minCap;
            for (int attempt = 0; attempt < 5; attempt++)
            {
                IntPtr os = IntPtr.Zero; IntPtr ob = IntPtr.Zero;
                MFCreateSample(out os);
                MFCreateMemoryBuffer(cap, out ob);
                Vfn<SampleAddBufFn>(os, 42)(os, ob);
                MFT_OUTPUT_DATA_BUFFER odb = new MFT_OUTPUT_DATA_BUFFER();
                odb.dwStreamID = 0U; odb.pSample = os; odb.pEvents = IntPtr.Zero; odb.dwStatus = 0U;
                uint st = 0U;
                int hrPo = Vfn<ProcOutFn>(mft, 25)(mft, 0U, 1U, ref odb, out st);
                note.Append("|process_out").Append(attempt).Append("=0x").Append(hrPo.ToString("X8")).Append("|odb_status=0x").Append(odb.dwStatus.ToString("X8"));
                if (hrPo == 0)
                {
                    IntPtr dp = IntPtr.Zero; uint dmx = 0U, dcur = 0U;
                    Vfn<BufLockFn>(ob, 3)(ob, out dp, out dmx, out dcur);
                    if (dp != IntPtr.Zero && dcur > 0U && dcur <= 64U * 1024U * 1024U)
                    {
                        byte[] data = new byte[dcur];
                        Marshal.Copy(dp, data, 0, data.Length);
                        long nz = 0; long sum = 0; int maxv = 0;
                        for (int i = 0; i < data.Length; i++) { int v = data[i]; if (v != 0) nz++; if (v > maxv) maxv = v; sum += v; }
                        uint fnv = 2166136261U;
                        for (int i = 0; i < data.Length; i++) { fnv ^= data[i]; fnv *= 16777619U; }
                        note.Append("|out_len=").Append(dcur).Append("|out_max=").Append(dmx).Append("|nonzero=").Append(nz).Append("|max=").Append(maxv).Append("|sum=").Append(sum).Append("|fnv=0x").Append(fnv.ToString("X8"));
                    }
                    else { note.Append("|out_len=").Append(dcur).Append("|out_nonempty=0"); }
                    Vfn<BufUnlockFn>(ob, 4)(ob);
                    Rel(ob); Rel(os);
                    break;
                }
                else if ((uint)hrPo == 0xC00D6D61U)
                {
                    IntPtr avail = IntPtr.Zero;
                    int hrGa = Vfn<GetOutAvailFn>(mft, 14)(mft, 0U, 0U, out avail);
                    if (hrGa >= 0 && avail != IntPtr.Zero)
                    {
                        int hrSa = Vfn<TypeSetFn>(mft, 16)(mft, 0U, avail, 0U);
                        note.Append("|reneg_set_out=0x").Append(hrSa.ToString("X8"));
                        Rel(avail);
                    }
                    else { note.Append("|reneg_get_type=0x").Append(hrGa.ToString("X8")); }
                }
                else if ((uint)hrPo == 0xC00D6D72U)
                {
                    note.Append("|need_more_input=1");
                }
                else
                {
                    note.Append("|process_out_err=1");
                }
                Rel(ob); Rel(os);
            }
        }
        catch (Exception ex) { note.Append("|exc=").Append(ex.GetType().Name).Append(":").Append(ex.Message); }
        finally
        {
            if (in_buf != IntPtr.Zero) { Rel(in_buf); in_buf = IntPtr.Zero; }
            if (in_sample != IntPtr.Zero) { Rel(in_sample); in_sample = IntPtr.Zero; }
            if (in_mt != IntPtr.Zero) { Rel(in_mt); in_mt = IntPtr.Zero; }
            if (out_mt != IntPtr.Zero) { Rel(out_mt); out_mt = IntPtr.Zero; }
            if (mft != IntPtr.Zero) { Rel(mft); mft = IntPtr.Zero; }
            MFShutdown();
            CoUninitialize();
        }
        return note.ToString();
    }

    /* Hardware encoder live smoke: IOCTL_IRIS_CREATE_ENC_SESSION -> ENC_CONFIGURE -> ENC_SUBMIT_FRAME (FORCE_KEYFRAME) -> DRAIN if buffered. */
    public static string Encode(int codec, int width, int height)
    {
        StringBuilder note = new StringBuilder();
        IntPtr h = CreateFileW("\\\\.\\WinQcomIris", 0xC0000000U, 3U, IntPtr.Zero, 3U, 0x80U, IntPtr.Zero);
        if (h == IntPtr.Zero || h == new IntPtr(-1)) { note.Append("open=fail"); return note.ToString(); }
        note.Append("open=ok");
        try
        {
            int szCreateReq = Marshal.SizeOf(typeof(IrisEncCreateReq));
            int szCreateResp = Marshal.SizeOf(typeof(IrisEncCreateResp));
            IrisEncCreateReq creq = new IrisEncCreateReq();
            creq.codec = (uint)codec; creq.width = (uint)width; creq.height = (uint)height; creq.fps = 30U; creq.flags = 1U;
            byte[] inb = new byte[szCreateReq];
            StructToBytes(creq, inb);
            byte[] outb = new byte[Math.Max(szCreateResp, 128)];
            uint ret = 0U;
            bool ok = DeviceIoControl(h, 0x00222014U, inb, (uint)szCreateReq, outb, (uint)outb.Length, out ret, IntPtr.Zero);
            IrisEncCreateResp cr = (IrisEncCreateResp)BytesToStruct(outb, typeof(IrisEncCreateResp));
            note.Append("|create_ok=").Append(ok ? 1 : 0).Append("|create_rc=").Append(cr.status).Append("|handle=").Append(cr.session_handle)
                .Append("|c_stride=").Append(cr.aligned_stride).Append("|c_scanline=").Append(cr.aligned_scanline)
                .Append("|c_nv12=").Append(cr.nv12_buf_size).Append("|c_bs_cap=").Append(cr.bitstream_buf_size);
            if (!ok || cr.status != 0 || cr.session_handle == 0U) return note.ToString();

            IrisEncConfigReq cfg = new IrisEncConfigReq();
            cfg.session_handle = cr.session_handle; cfg.width = (uint)width; cfg.height = (uint)height; cfg.fps = 30U;
            cfg.bitrate_bps = 2000000U; cfg.bitrate_mode = 0U; cfg.gop_p_frames = 30U;
            cfg.profile = 0xFFFFFFFFU; cfg.level = 0xFFFFFFFFU; cfg.flags = 1U;
            inb = new byte[Marshal.SizeOf(typeof(IrisEncConfigReq))];
            StructToBytes(cfg, inb);
            outb = new byte[128];
            ok = DeviceIoControl(h, 0x00222018U, inb, (uint)inb.Length, outb, (uint)outb.Length, out ret, IntPtr.Zero);
            IrisEncConfigResp corsp = (IrisEncConfigResp)BytesToStruct(outb, typeof(IrisEncConfigResp));
            uint stride = corsp.aligned_stride != 0U ? corsp.aligned_stride : cr.aligned_stride;
            uint scanline = corsp.aligned_scanline != 0U ? corsp.aligned_scanline : cr.aligned_scanline;
            uint nv12 = corsp.nv12_buf_size != 0U ? corsp.nv12_buf_size : cr.nv12_buf_size;
            note.Append("|cfg_ok=").Append(ok ? 1 : 0).Append("|cfg_rc=").Append(corsp.status)
                .Append("|stride=").Append(stride).Append("|scanline=").Append(scanline).Append("|nv12=").Append(nv12);
            if (!ok || corsp.status != 0 || nv12 == 0U || nv12 > 4U * 1024U * 1024U || stride < (uint)width || scanline < (uint)height)
                return note.ToString();

            int szSubReq = Marshal.SizeOf(typeof(IrisEncSubmitReq));
            int szSubResp = Marshal.SizeOf(typeof(IrisEncSubmitResp));
            byte[] inBuf = new byte[szSubReq + (int)nv12];
            for (int i = szSubReq; i < inBuf.Length; i++) inBuf[i] = 128;
            for (int y = 0; y < height; y++)
            {
                int row = szSubReq + y * (int)stride;
                for (int x = 0; x < width; x++)
                    inBuf[row + x] = (byte)(16 + ((x + y) * 180) / (width + height - 2));
            }
            IrisEncSubmitReq sreq = new IrisEncSubmitReq();
            sreq.session_handle = cr.session_handle; sreq.flags = 1U; sreq.timestamp_us = 33333UL;
            sreq.in_stride = stride; sreq.in_scanline = scanline; sreq.in_bytes = nv12;
            StructToBytes(sreq, inBuf);
            uint outCap = Math.Max(cr.bitstream_buf_size + (uint)szSubResp + 64U, 65536U);
            if (outCap > 4U * 1024U * 1024U) outCap = 4U * 1024U * 1024U;
            byte[] subOut = new byte[outCap];
            ok = DeviceIoControl(h, 0x0022201CU, inBuf, (uint)(szSubReq + (int)nv12), subOut, outCap, out ret, IntPtr.Zero);
            IrisEncSubmitResp sr = (IrisEncSubmitResp)BytesToStruct(subOut, typeof(IrisEncSubmitResp));
            int st0 = ok ? sr.status : -999;
            uint out0 = ok ? sr.out_bytes : 0U;
            note.Append("|submit0_ok=").Append(ok ? 1 : 0).Append("|submit0_status=").Append(st0).Append("|submit0_out=").Append(out0);
            uint outBytes = 0U, isKey = 0U, pic = 0U, frames = 0U, irqs = 0U;
            byte[] finalOut = subOut;
            int drainStatus = -1;
            if (ok && sr.status == 0)
            {
                outBytes = sr.out_bytes; isKey = sr.is_keyframe; pic = sr.picture_type; frames = sr.frames_encoded; irqs = sr.irq_count;
            }
            else if (ok && sr.status == 1)
            {
                byte[] din = new byte[szSubReq];
                IrisEncSubmitReq dreq = new IrisEncSubmitReq();
                dreq.session_handle = cr.session_handle; dreq.flags = 2U; dreq.timestamp_us = 66666UL;
                StructToBytes(dreq, din);
                byte[] dout = new byte[outCap];
                bool dok = DeviceIoControl(h, 0x0022201CU, din, (uint)szSubReq, dout, outCap, out ret, IntPtr.Zero);
                IrisEncSubmitResp dr = (IrisEncSubmitResp)BytesToStruct(dout, typeof(IrisEncSubmitResp));
                drainStatus = dok ? dr.status : -999;
                if (dok && dr.status == 0)
                {
                    finalOut = dout; outBytes = dr.out_bytes; isKey = dr.is_keyframe; pic = dr.picture_type; frames = dr.frames_encoded; irqs = dr.irq_count;
                }
            }
            note.Append("|drain_status=").Append(drainStatus).Append("|out_bytes=").Append(outBytes).Append("|key=").Append(isKey)
                .Append("|pic=").Append(pic).Append("|frames=").Append(frames).Append("|irqs=").Append(irqs);
            if (outBytes > 0U && outBytes <= outCap - (uint)szSubResp)
            {
                int n = (int)Math.Min(outBytes, 64U);
                bool sc = (n >= 4 && finalOut[szSubResp] == 0 && finalOut[szSubResp + 1] == 0 && finalOut[szSubResp + 2] == 0 && finalOut[szSubResp + 3] == 1) ||
                          (n >= 3 && finalOut[szSubResp] == 0 && finalOut[szSubResp + 1] == 0 && finalOut[szSubResp + 2] == 1);
                note.Append("|startcode=").Append(sc ? 1 : 0).Append("|head_hex=");
                for (int i = 0; i < Math.Min(n, 12); i++) note.Append(finalOut[szSubResp + i].ToString("x2"));
            }
            else { note.Append("|startcode=0"); }

            byte[] clb = new byte[8];
            BitConverter.GetBytes(cr.session_handle).CopyTo(clb, 0);
            byte[] clo = new byte[8];
            DeviceIoControl(h, 0x00222010U, clb, 8U, clo, 8U, out ret, IntPtr.Zero);
        }
        catch (Exception ex) { note.Append("|exc=").Append(ex.GetType().Name).Append(":").Append(ex.Message); }
        finally { CloseHandle(h); }
        return note.ToString();
    }
}
'''

# ==========================================================================
# Remote PowerShell script 1: driver / PnP / files / winsheng_iris.log / ZC 回调名
# ==========================================================================
DRIVER_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.is64 = [Environment]::Is64BitProcess
  $out.psver = $PSVersionTable.PSVersion.ToString()
  $out.os = [Environment]::OSVersion.VersionString
  $out.arch = [string]$env:PROCESSOR_ARCHITECTURE
  try { $out.build = (Get-CimInstance Win32_OperatingSystem).BuildNumber } catch { $out.build = '' }

  function Sha256Hex([string]$p) {
    try { return (Get-FileHash -LiteralPath $p -Algorithm SHA256 -ErrorAction Stop).Hash.ToLower() } catch { return '' }
  }
  function FileObj([string]$p) {
    $o = [ordered]@{ path = $p; exists = 0; size = [int64]0; sha256 = ''; mtime = ''; file_version = ''; product_version = '' }
    try {
      if ($p -and (Test-Path -LiteralPath $p)) {
        $it = Get-Item -LiteralPath $p
        $o.exists = 1
        $o.size = [int64]$it.Length
        $o.mtime = $it.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
        $o.sha256 = Sha256Hex $p
        try { $vi = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($p); $o.file_version = [string]$vi.FileVersion; $o.product_version = [string]$vi.ProductVersion } catch { }
      }
    } catch { }
    return $o
  }
  function Resolve-SysPath([string]$svcName) {
    try {
      $reg = Get-ItemProperty -LiteralPath ("HKLM:\SYSTEM\CurrentControlSet\Services\" + $svcName) -ErrorAction Stop
      $ip = [string]$reg.ImagePath
      if ($ip) {
        $p = $ip.Trim('"')
        if ($p -match '^\\SystemRoot\\') { $p = Join-Path $env:SystemRoot ($p.Substring(12)) }
        elseif ($p -match '^\\\?\?\\') { $p = $p.Substring(4) }
        elseif ($p -match '^System32\\') { $p = Join-Path $env:SystemRoot $p }
        elseif ($p -notmatch '^[A-Za-z]:\\') { $p = Join-Path (Join-Path $env:SystemRoot 'System32\drivers') $p }
        $p = [Environment]::ExpandEnvironmentVariables($p)
        return $p
      }
    } catch { }
    return ''
  }
  function StrHasUni([byte[]]$bytes, [string]$needle) {
    try { return [int]([System.Text.Encoding]::Unicode.GetString($bytes).Contains($needle)) } catch { return 0 }
  }

  # --- service ---
  $svc = Get-Service -Name QcomIris -ErrorAction SilentlyContinue
  if ($svc) {
    $out.svc_status = $svc.Status.ToString()
    $out.svc_start_type = $svc.StartType.ToString()
  } else { $out.svc_status = 'MISSING'; $out.svc_start_type = '' }
  try { $out.svc_image_path = [string](Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Services\QcomIris' -ErrorAction Stop).ImagePath } catch { $out.svc_image_path = '' }

  # --- PnP ---
  $pnp = @()
  try {
    $cands = @(Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -match '^(ROOT\\QCOMIRIS|ACPI\\CAIH000A)' })
    foreach ($d in $cands) {
      $e = [ordered]@{ instance_id = [string]$d.InstanceId; friendly = [string]$d.FriendlyName; status = [string]$d.Status; class = [string]$d.Class; problem = ''; driver_version = ''; driver_date = ''; driver_provider = ''; inf = ''; service = '' }
      try { $e.problem = [string](Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_ProblemCode' -ErrorAction Stop).Data } catch { }
      try { $e.driver_version = [string](Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction Stop).Data } catch { }
      try { $e.driver_date = [string](Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_DriverDate' -ErrorAction Stop).Data } catch { }
      try { $e.driver_provider = [string](Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_DriverProvider' -ErrorAction Stop).Data } catch { }
      try { $e.inf = [string](Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_DriverInfPath' -ErrorAction Stop).Data } catch { }
      try { $e.service = [string](Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName 'DEVPKEY_Device_Service' -ErrorAction Stop).Data } catch { }
      $pnp += ,$e
    }
  } catch { }
  $out.pnp = $pnp

  # --- files ---
  $sysPath = Resolve-SysPath 'QcomIris'
  if (-not $sysPath -or -not (Test-Path -LiteralPath $sysPath)) {
    $alt = Join-Path $env:SystemRoot 'System32\drivers\QcomIris.sys'
    if (Test-Path -LiteralPath $alt) { $sysPath = $alt }
  }
  $out.sys_path = [string]$sysPath
  $out.files = [ordered]@{}
  $out.files.qcomiris_sys = FileObj $sysPath
  $out.files.mft_x64 = FileObj (Join-Path $env:SystemRoot 'System32\WinQcomIrisMft.dll')
  $out.files.mft_x86 = FileObj (Join-Path $env:SystemRoot 'SysWOW64\WinQcomIrisMft_x86.dll')
  $out.files.fw = FileObj (Join-Path $env:SystemRoot 'System32\drivers\qcomiris\vpu33_4v.mbn')

  # --- ZC DMA-BUF callback name check in binaries (static string scan) ---
  $out.cb = [ordered]@{ iris_path = [string]$sysPath; iris_740 = 0; iris_750 = 0; iris_read = 0; a750_path = ''; a750_740 = 0; a750_750 = 0; a750_read = 0 }
  try {
    if ($sysPath -and (Test-Path -LiteralPath $sysPath)) {
      $b = [System.IO.File]::ReadAllBytes($sysPath)
      $out.cb.iris_740 = StrHasUni $b '\Callback\Adreno740GemDmaBuf'
      $out.cb.iris_750 = StrHasUni $b '\Callback\Adreno750GemDmaBuf'
      $out.cb.iris_read = 1
    }
  } catch { }
  $a750p = Resolve-SysPath 'Adreno750'
  if (-not $a750p -or -not (Test-Path -LiteralPath $a750p)) {
    $cand = Join-Path $env:SystemRoot 'System32\drivers\Adreno750.sys'
    if (Test-Path -LiteralPath $cand) { $a750p = $cand }
  }
  $out.cb.a750_path = [string]$a750p
  try {
    if ($a750p -and (Test-Path -LiteralPath $a750p)) {
      $b2 = [System.IO.File]::ReadAllBytes($a750p)
      $out.cb.a750_740 = StrHasUni $b2 '\Callback\Adreno740GemDmaBuf'
      $out.cb.a750_750 = StrHasUni $b2 '\Callback\Adreno750GemDmaBuf'
      $out.cb.a750_read = 1
    }
  } catch { }

  # --- winsheng_iris.log ---
  $logPath = 'C:\Users\Public\winsheng_iris.log'
  $out.log_path = $logPath
  $out.log_exists = 0
  $out.log_size = [int64]0
  $out.log_mtime = ''
  $out.log_text = ''
  try {
    if (Test-Path -LiteralPath $logPath) {
      $it = Get-Item -LiteralPath $logPath
      $out.log_exists = 1
      $out.log_size = [int64]$it.Length
      $out.log_mtime = $it.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
      $fs = [System.IO.File]::Open($logPath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
      try {
        $len = $fs.Length
        $want = [int64]262144
        $start = [int64][Math]::Max([int64]0, $len - $want)
        $cnt = [int][Math]::Min($want, $len - $start)
        $buf = New-Object byte[] $cnt
        [void]$fs.Seek($start, [System.IO.SeekOrigin]::Begin)
        $rd = 0
        while ($rd -lt $cnt) { $n = $fs.Read($buf, $rd, $cnt - $rd); if ($n -le 0) { break }; $rd += $n }
        $out.log_text = [Text.Encoding]::UTF8.GetString($buf, 0, $rd)
      } finally { $fs.Close() }
    }
  } catch { }

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__IRISDEC_B64__' + $b64 + '__IRISDEC_END__')
}
'''

# ==========================================================================
# Remote PowerShell script 2: MFT registry + ARM64/WOW64 MFTEnumEx + activate + type probe
# ==========================================================================
MFT_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.is64 = [Environment]::Is64BitProcess
  $out.psver = $PSVersionTable.PSVersion.ToString()
  $out.arch = [string]$env:PROCESSOR_ARCHITECTURE
  $cs = @'
__DEC_CS__
'@

  # --- registry snapshot ---
  $out.reg = [ordered]@{}
  $keys = @(
    @{ n = 'native_transform';     p = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4701}' },
    @{ n = 'native_transform_enc'; p = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4702}' },
    @{ n = 'native_category';      p = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\Categories\{D6C02D4B-6833-45B4-971A-05A4B04BAB91}\{7a85501d-3c14-4f90-b217-5348454e4701}' },
    @{ n = 'native_preferred';     p = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\Preferred' },
    @{ n = 'native_clsid';         p = 'HKLM:\SOFTWARE\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}\InprocServer32' },
    @{ n = 'native_clsid_key';     p = 'HKLM:\SOFTWARE\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}' },
    @{ n = 'wow6432_transform';    p = 'HKLM:\SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4701}' },
    @{ n = 'wow6432_transform_enc';p = 'HKLM:\SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4702}' },
    @{ n = 'wow6432_preferred';    p = 'HKLM:\SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred' },
    @{ n = 'wow6432_clsid';        p = 'HKLM:\SOFTWARE\Classes\WOW6432Node\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}\InprocServer32' },
    @{ n = 'wow_sw_transform';     p = 'HKLM:\SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4701}' },
    @{ n = 'wow_sw_transform_enc'; p = 'HKLM:\SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4702}' },
    @{ n = 'wow_sw_preferred';     p = 'HKLM:\SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred' },
    @{ n = 'wow_sw_clsid';         p = 'HKLM:\SOFTWARE\WOW6432Node\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}\InprocServer32' }
  )
  foreach ($k in $keys) {
    $e = [ordered]@{ exists = 0; default = ''; props = [ordered]@{} }
    try {
      if (Test-Path -LiteralPath $k.p) {
        $e.exists = 1
        $item = Get-ItemProperty -LiteralPath $k.p -ErrorAction Stop
        $e.default = [string]$item.'(default)'
        foreach ($pr in $item.PSObject.Properties) {
          if ($pr.Name -match '^PS(Path|ParentPath|ChildName|Drive|Provider)$') { continue }
          if ($pr.Name -eq '(default)') { continue }
          $v = $pr.Value
          if ($v -is [byte[]]) {
            $hex = ''
            foreach ($bb in $v) { $hex = $hex + $bb.ToString('x2') }
            $e.props[$pr.Name] = 'hex:' + $hex
          } else {
            $e.props[$pr.Name] = [string]$v
          }
        }
      }
    } catch { }
    $out.reg[$k.n] = $e
  }

  # --- ARM64 (current process) MFTEnumEx ---
  $out.enum_native = @()
  $out.enum_exc = ''
  try {
    if (-not ('IrisDecV1Api' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.enum_native = @([IrisDecV1Api]::Enumerate())
  } catch { $out.enum_exc = $_.Exception.Message }

  # --- WOW64 (32-bit powershell subprocess) MFTEnumEx ---
  $wowExe = Join-Path $env:SystemRoot 'SysWOW64\WindowsPowerShell\v1.0\powershell.exe'
  $out.wow_exe = [string]$wowExe
  $out.wow_exe_exists = [int](Test-Path -LiteralPath $wowExe)
  $out.wow_raw = ''
  $out.wow_err = ''
  if (Test-Path -LiteralPath $wowExe) {
    $wowTail = @'
  $cs2 = $cs
  if (-not ('IrisDecV1Api' -as [type])) { Add-Type -TypeDefinition $cs2 -Language CSharp }
  $lines = @([IrisDecV1Api]::Enumerate())
  $txt = ($lines -join "`n")
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($txt))
  Write-Output ('__IRISDEC_WOW64_B64__' + $b64 + '__IRISDEC_END__')
'@
    # Write the 32-bit sub-script to a temp .ps1 and invoke powershell.exe -File (avoid -EncodedCommand
    # command-line length overflow: the C# source is ~25KB -> ~70KB base64 Unicode, exceeding 32KB CreateProcess limit).
    $wowScript = "& {`n  `$ErrorActionPreference = 'SilentlyContinue'`n  `$cs = @'`n" + $cs + "`n'@`n" + $wowTail + "`n}`n"
    $wowTmp = Join-Path $env:TEMP ('iris_wow64_' + [guid]::NewGuid().ToString('N') + '.ps1')
    try {
      [IO.File]::WriteAllText($wowTmp, $wowScript, (New-Object System.Text.UTF8Encoding($true)))
      $out.wow_tmp = $wowTmp
      $wowRes = & $wowExe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $wowTmp 2>&1
      $out.wow_raw = (($wowRes | Out-String).Trim())
    } catch { $out.wow_err = $_.Exception.Message }
    finally { try { Remove-Item -LiteralPath $wowTmp -Force -ErrorAction SilentlyContinue } catch { } }
  }

  # --- instantiate + H264/HEVC/VP9/AV1 type negotiation probe (direct CLSID) ---
  $out.activate = ''
  $out.probe = [ordered]@{}
  $out.probe_exc = ''
  try {
    if (-not ('IrisDecV1Api' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.activate = [IrisDecV1Api]::ActivateTest('7a85501d-3c14-4f90-b217-5348454e4701')
    $out.probe.H264 = [IrisDecV1Api]::Probe(0, 128, 128)
    $out.probe.HEVC = [IrisDecV1Api]::Probe(1, 128, 128)
    $out.probe.VP9  = [IrisDecV1Api]::Probe(2, 128, 128)
    $out.probe.AV1  = [IrisDecV1Api]::Probe(3, 128, 128)
  } catch { $out.probe_exc = $_.Exception.Message }

  $json = ConvertTo-Json -InputObject $out -Depth 9 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__IRISDEC_B64__' + $b64 + '__IRISDEC_END__')
}
'''

# ==========================================================================
# Remote PowerShell script 3: real H.264 + HEVC decode through WinQcomIrisMft
# ==========================================================================
DECODE_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.is64 = [Environment]::Is64BitProcess
  $logPath = 'C:\Users\Public\winsheng_iris.log'
  $logBeforeLen = [int64]0
  try { if (Test-Path -LiteralPath $logPath) { $logBeforeLen = [int64](Get-Item -LiteralPath $logPath).Length } } catch { }
  $out.log_before_len = $logBeforeLen

  $cs = @'
__DEC_CS__
'@
  $out.addtype_err = ''
  try {
    if (-not ('IrisDecV1Api' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
  } catch { $out.addtype_err = $_.Exception.Message }

  $h264 = [Convert]::FromBase64String('__H264_B64__')
  $out.h264_len = $h264.Length
  $out.h264 = ''
  try { $out.h264 = [IrisDecV1Api]::Decode($h264, 0, 128, 128) } catch { $out.h264 = 'exc=' + $_.Exception.Message }

  $hevc_b64 = '__HEVC_B64__'
  $out.hevc_len = 0
  $out.hevc = ''
  if ($hevc_b64.Length -gt 0) {
    $hevc = [Convert]::FromBase64String($hevc_b64)
    $out.hevc_len = $hevc.Length
    try { $out.hevc = [IrisDecV1Api]::Decode($hevc, 1, __HEVC_W__, __HEVC_H__) } catch { $out.hevc = 'exc=' + $_.Exception.Message }
  }

  $vp9_b64 = '__VP9_B64__'
  $out.vp9_len = 0
  $out.vp9 = ''
  if ($vp9_b64.Length -gt 0) {
    $vp9 = [Convert]::FromBase64String($vp9_b64)
    $out.vp9_len = $vp9.Length
    try { $out.vp9 = [IrisDecV1Api]::Decode($vp9, 2, 320, 240) } catch { $out.vp9 = 'exc=' + $_.Exception.Message }
  }

  $av1_b64 = '__AV1_B64__'
  $out.av1_len = 0
  $out.av1 = ''
  if ($av1_b64.Length -gt 0) {
    $av1 = [Convert]::FromBase64String($av1_b64)
    $out.av1_len = $av1.Length
    try { $out.av1 = [IrisDecV1Api]::Decode($av1, 3, 320, 240) } catch { $out.av1 = 'exc=' + $_.Exception.Message }
  }

  # --- Hardware encoder smoke: KMD IOCTL_IRIS_CREATE_ENC_SESSION / ENC_CONFIGURE / ENC_SUBMIT_FRAME ---
  $out.enc_h264 = ''
  try { $out.enc_h264 = [IrisDecV1Api]::Encode(0, 128, 128) } catch { $out.enc_h264 = 'exc=' + $_.Exception.Message }
  $out.enc_hevc = ''
  try { $out.enc_hevc = [IrisDecV1Api]::Encode(1, 128, 128) } catch { $out.enc_hevc = 'exc=' + $_.Exception.Message }

  # --- new KMD log lines since decode started (minus 512B overlap) ---
  $out.new_log_lines = @()
  $out.log_after_len = [int64]0
  try {
    if (Test-Path -LiteralPath $logPath) {
      $fs = [System.IO.File]::Open($logPath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
      try {
        $len = $fs.Length
        $out.log_after_len = [int64]$len
        $start = [int64][Math]::Max([int64]0, [int64]$logBeforeLen - 512)
        if ($len -gt $start) {
          $want = [int64]262144
          $cnt = [int][Math]::Min($want, $len - $start)
          $buf = New-Object byte[] $cnt
          [void]$fs.Seek($start, [System.IO.SeekOrigin]::Begin)
          $rd = 0
          while ($rd -lt $cnt) { $n = $fs.Read($buf, $rd, $cnt - $rd); if ($n -le 0) { break }; $rd += $n }
          $txt = [Text.Encoding]::UTF8.GetString($buf, 0, $rd)
          $lines = @(($txt -split "`r?`n") | Where-Object { $_ -match 'IRIS_OPEN|IRIS_ZC|IRIS_FW:|IRIS_PM:|IRIS_CORE_INIT|IRIS_HFI_INIT|IRIS_CORE_DEINIT|IRIS_POWER|IRIS_PAS|IRIS_FW_LOAD' })
          if ($lines.Count -gt 60) { $lines = $lines[($lines.Count - 60)..($lines.Count - 1)] }
          $out.new_log_lines = $lines
        }
      } finally { $fs.Close() }
    }
  } catch { }

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__IRISDEC_B64__' + $b64 + '__IRISDEC_END__')
}
'''


def build_mft_ps() -> str:
    assert "DEC_CS" in globals()
    return MFT_PS.replace("__DEC_CS__", DEC_CS)


def build_decode_ps(h264: bytes, hevc: bytes | None, hevc_w: int, hevc_h: int,
                    vp9: bytes | None = None, av1: bytes | None = None) -> str:
    ps = DECODE_PS.replace("__DEC_CS__", DEC_CS)
    ps = ps.replace("__H264_B64__", base64.b64encode(h264).decode("ascii"))
    ps = ps.replace("__HEVC_B64__", base64.b64encode(hevc).decode("ascii") if hevc else "")
    ps = ps.replace("__HEVC_W__", str(int(hevc_w))).replace("__HEVC_H__", str(int(hevc_h)))
    ps = ps.replace("__VP9_B64__", base64.b64encode(vp9).decode("ascii") if vp9 else "")
    ps = ps.replace("__AV1_B64__", base64.b64encode(av1).decode("ascii") if av1 else "")
    return ps


# --------------------------------------------------------------------------
# Test H.264 vector loader (drivers/QcomIris/tools/test_h264_128x128.h)
# --------------------------------------------------------------------------
def load_test_h264() -> bytes:
    p = os.path.join(repo_root(), "drivers", "QcomIris", "tools", "test_h264_128x128.h")
    if not os.path.isfile(p):
        raise SystemExit(f"[ERROR] 找不到内置 H.264 测试码流头文件: {p}")
    txt = open(p, "r", encoding="utf-8", errors="replace").read()
    body = txt[txt.index("{") + 1: txt.rindex("}")]
    bs = bytes(int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{2}", body))
    if len(bs) < 64:
        raise SystemExit(f"[ERROR] test_h264_128x128.h 解析失败 (len={len(bs)})")
    return bs


# --------------------------------------------------------------------------
# Built-in HEVC 128x128 vector (Annex-B: VPS + SPS + PPS + IDR_W_RADL, 136 bytes)
#   NAL types: 32(VPS 24B) / 33(SPS 28B) / 34(PPS 7B) / 20(IDR_W_RADL 61B)
#   SPS: Main profile (profile_idc=1), level_idc=30 (L3.0), 8-bit 4:2:0,
#        pic_width_in_luma_samples=128, pic_height_in_luma_samples=128,
#        conformance_window_flag=0, log2_max_pic_order_cnt_lsb_minus4=7.
#   Generated with macOS VideoToolbox HEVC encoder (1 forced-IDR frame, 128x128);
#   round-trip verified with VTDecompressionSession -> decoded 128x128 frame, status=0.
#   Lets the script live-test BOTH H.264 and HEVC without external files/ffmpeg.
# --------------------------------------------------------------------------
TEST_HEVC_128X128_B64 = (
    "AAAAAUABDAH//wFgAAADALAAAAMAAAMAHhcCQAAAAAFCAQEBYAAAAwCwAAADAAADAB6gECAgWIF5JFlRAAAAAUQBwHJMFMkAAAABK"
    "AGvMi8g9JKM88SlNXqyjcJKZlHHRlzXfXvJqcVMWV6C9ICQGahW0a2YIQD3pT3exfG8K1VyJJ8bWfZXYA=="
)


def load_test_hevc() -> bytes:
    """返回脚本内置的 128x128 HEVC Annex-B 测试码流 (VPS/SPS/PPS/IDR_W_RADL, 136 bytes)."""
    bs = base64.b64decode(TEST_HEVC_128X128_B64)
    # 基本自检: 4 个起始码 + VPS/SPS/PPS/IDR_W_RADL 头
    if (
        len(bs) < 64
        or not bs.startswith(b"\x00\x00\x00\x01\x40\x01")
        or b"\x00\x00\x00\x01\x42\x01" not in bs
        or b"\x00\x00\x00\x01\x44\x01" not in bs
        or b"\x00\x00\x00\x01\x28\x01" not in bs
    ):
        raise SystemExit(f"[ERROR] 内置 HEVC 测试码流无效 (len={len(bs)})")
    return bs


# --------------------------------------------------------------------------
# Built-in VP9 320x240 vector (VP9 profile 0, 8-bit 4:2:0, single keyframe, 1113 bytes)
#   Raw IVF frame payload generated with libvpx-vp9 (realtime, cpu-used=8, lag-in-frames=0),
#   round-trip verified with PyAV/libvpx decode -> 1 decoded frame.
#   First bytes 82 49 83 42 00 .. = keyframe marker + VP9 sync code 0x498342, profile 0, 320x240.
# --------------------------------------------------------------------------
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


def load_test_vp9() -> bytes:
    """返回脚本内置的 320x240 VP9 profile 0 关键帧码流 (1113 bytes, 无 IVF 封装)."""
    bs = base64.b64decode(TEST_VP9_320X240_B64)
    if len(bs) < 64 or bs[:4] != b"\x82\x49\x83\x42":
        raise SystemExit(f"[ERROR] 内置 VP9 测试码流无效 (len={len(bs)}, head={bs[:4].hex()})")
    return bs


# --------------------------------------------------------------------------
# Built-in AV1 320x240 vector (AV1 Main profile, 8-bit 4:2:0, single keyframe, 182 bytes)
#   Raw IVF frame payload generated with SVT-AV1 (libsvtav1 preset 11), round-trip verified with
#   PyAV/dav1d decode -> 1 decoded frame. Low-overhead OBU stream:
#   OBU_TEMPORAL_DELIMITER (12 00) + OBU_SEQUENCE_HEADER (0a 0b ...) + OBU_FRAME (32 ...).
# --------------------------------------------------------------------------
TEST_AV1_320X240_B64 = (
    "EgAKCwIAAAUh5/3iV8gCMqQBEACLAIFFCCBQgPPAhfDSNanr4hgU1+3J/NuXONFYQi/LvuZhxTKTYNusWq5fMuTot3H39ajZ8kIG"
    "Y85VTuflSTTm+CdLoHXmS5IFjW5aiC5NtJ6MB3FjjUYAg+qaXV58L3srAxs5kMlJTie4Vd4hGIdmkQ0ts7Fw1wJceXzG4B/JA3cT"
    "6mYoKn5EogZBUG/2w3pSofRmMTsGizm8zclOhrJHnCo="
)


def load_test_av1() -> bytes:
    """返回脚本内置的 320x240 AV1 Main profile 关键帧 OBU 码流 (182 bytes, 无 IVF 封装)."""
    bs = base64.b64decode(TEST_AV1_320X240_B64)
    if len(bs) < 64 or bs[:2] != b"\x12\x00" or bs[2] != 0x0A:
        raise SystemExit(f"[ERROR] 内置 AV1 测试码流无效 (len={len(bs)}, head={bs[:8].hex()})")
    return bs


# ==========================================================================
# Evaluators
# ==========================================================================
def _last_line(text: str, pattern: str) -> str:
    last = ""
    for line in text.splitlines():
        if re.search(pattern, line):
            last = line.strip()
    return last


def eval_driver(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"].append(f"ts={data.get('ts', '-')} computer={data.get('computer', '-')} is64={data.get('is64', '-')} ps={data.get('psver', '-')} arch={data.get('arch', '-')} os={data.get('os', '-')}")

    # --- service ---
    svc = str(data.get("svc_status", "MISSING"))
    add_check(
        sec,
        "QcomIris 内核服务运行",
        svc == "Running",
        f"status={svc} | start_type={data.get('svc_start_type', '') or '-'} | image={data.get('svc_image_path', '') or '-'}",
    )

    # --- PnP ---
    pnp = as_list(data.get("pnp"))
    dev = None
    for d in pnp:
        if not isinstance(d, dict):
            continue
        iid = str(d.get("instance_id", "")).upper()
        if iid.startswith("ROOT\\QCOMIRIS") or iid.startswith("ACPI\\CAIH000A"):
            dev = d
            break
    if dev is None:
        add_check(
            sec,
            "QcomIris PnP 设备 (ROOT\\QCOMIRIS 或 ACPI\\CAIH000A)",
            False,
            f"未找到设备；枚举到 {len(pnp)} 个候选",
        )
    else:
        status = str(dev.get("status", ""))
        prob = str(dev.get("problem", "")).strip()
        ok = status.upper() == "OK" and prob in ("", "0")
        add_check(
            sec,
            "QcomIris PnP 设备 (ROOT\\QCOMIRIS 或 ACPI\\CAIH000A)",
            ok,
            f"{dev.get('instance_id', '-')} | friendly={dev.get('friendly', '-')} | status={status} | problem={prob or '-'} | class={dev.get('class', '-')} | inf={dev.get('inf', '-')}",
        )
        ver = str(dev.get("driver_version", "")).strip()
        files = data.get("files") or {}
        sysf = files.get("qcomiris_sys") or {}
        fver = str(sysf.get("file_version", "")).strip()
        ver_ok = (EXPECT_DRIVER_VER in ver) or (EXPECT_DRIVER_VER in fver)
        add_check(
            sec,
            f"驱动版本 = {EXPECT_DRIVER_VER}",
            ver_ok,
            f"PnP DriverVersion={ver or '-'} | DriverDate={dev.get('driver_date', '-') or '-'} | Provider={dev.get('driver_provider', '-') or '-'} | Service={dev.get('service', '-') or '-'} | QcomIris.sys FileVersion={fver or '-'}",
            [] if ver_ok else [f"期望 {EXPECT_DRIVER_VER}（QcomIris.sys / INF DriverVer）"],
        )

    # --- files ---
    files = data.get("files") or {}
    names = [("qcomiris_sys", "QcomIris.sys"), ("mft_x64", "WinQcomIrisMft.dll"), ("mft_x86", "WinQcomIrisMft_x86.dll"), ("fw", "vpu33_4v.mbn")]
    missing = [label for key, label in names if not (files.get(key) or {}).get("exists")]
    subs = []
    for key, label in names:
        f = files.get(key) or {}
        subs.append(f"{label}: exists={f.get('exists', 0)} size={f.get('size', 0)} sha256={str(f.get('sha256', ''))[:16]}… ver={f.get('file_version', '') or '-'} path={f.get('path', '')}")
    add_check(
        sec,
        "驱动文件齐全 (QcomIris.sys / MFT x64+x86 / vpu33_4v.mbn)",
        len(missing) == 0,
        f"缺失: {', '.join(missing) if missing else '无'}",
        subs,
    )

    # 动态 dist 期望：直接读取 dist/drivers/QcomIris/<file> 的 size + SHA-256
    exp_map = expected_dist()
    dist_dir = dist_iris_dir()
    mism = []
    missing_dist = [DIST_FILES[k] for k in DIST_FILES if k not in exp_map]
    for key, label in names:
        f = files.get(key) or {}
        if key not in exp_map:
            mism.append(f"{label}: 本地 dist 缺失 {dist_dir}/{DIST_FILES[key]}")
            continue
        exp_size, exp_sha = exp_map[key]
        if not f.get("exists"):
            mism.append(f"{label}: 平板上缺失")
            continue
        if int(f.get("size", 0) or 0) != exp_size:
            mism.append(f"{label}: size {f.get('size')} != 期望 {exp_size}")
        if str(f.get("sha256", "")).lower() != exp_sha:
            mism.append(f"{label}: sha256 {str(f.get('sha256', ''))[:16]} != 期望 {exp_sha[:16]}")
    dist_subs = [f"dist: {dist_dir}"]
    for key, label in names:
        if key in exp_map:
            dist_subs.append(f"{label}: dist size={exp_map[key][0]} sha256={exp_map[key][1][:16]}…")
    if missing_dist:
        dist_subs.append("dist 缺失文件: " + ", ".join(missing_dist))
    add_check(
        sec,
        "安装文件与 dist/drivers/QcomIris 一致 (size + SHA-256 动态计算)",
        len(mism) == 0,
        "全部一致" if not mism else f"{len(mism)} 项不一致",
        (mism[:8] + dist_subs) if mism else dist_subs,
    )

    # --- winsheng_iris.log ---
    log_exists = bool(data.get("log_exists"))
    log_text = str(data.get("log_text", "") or "")
    sec["meta"].append(f"iris_log: exists={int(log_exists)} size={data.get('log_size', 0)} mtime={data.get('log_mtime', '-')}")
    if not log_exists or not log_text.strip():
        add_check(
            sec,
            "C:\\Users\\Public\\winsheng_iris.log 存在且有内容",
            False,
            f"exists={int(log_exists)} size={data.get('log_size', 0)}；ROOT\\QcomIris 设备需走 POLL 模式自动初始化线程 (IrisAutoInitThread) 才会落盘日志",
        )
        return

    # 取最后一次 StartDevice 写入的 banner 之后段落
    banners = list(re.finditer(r"===\s*QcomIris\s+v([0-9A-Za-z.\-]+)\s*\(([^\r\n]*)\)\s*===", log_text))
    if banners:
        last = banners[-1]
        sec_text = log_text[last.start():]
        banner_ver = last.group(1)
        banner_desc = last.group(2).strip()
    else:
        sec_text = log_text
        banner_ver = ""
        banner_desc = ""
    sec["meta"].append(f"iris_log banner: v{banner_ver or '?'} ({banner_desc or '未找到 banner'})")

    add_check(
        sec,
        f"KMD 启动 banner = QcomIris v{EXPECT_DRIVER_VER} (SM8650 OPD2404 Iris v3.3)",
        (EXPECT_DRIVER_VER in banner_ver) and ("v3.3" in banner_desc) and ("OPD2404" in banner_desc),
        f"banner_version={banner_ver or '-'} | desc={banner_desc or '-'}",
    )

    # SMMU
    m_smmu = re.search(r"IRIS_SMMU:\s*rc=(0x[0-9A-Fa-f]+)\s+bank=(\d+)\s+asid=(\d+)\s+out_bits=(\d+)\s+devpages=(\d+)", sec_text)
    if m_smmu:
        smmu_ok = int(m_smmu.group(1), 16) == 0
        add_check(
            sec,
            "IRIS_SMMU 初始化 (SM8650 apps SMMU bank/asid)",
            smmu_ok,
            f"rc={m_smmu.group(1)} bank={m_smmu.group(2)} asid={m_smmu.group(3)} out_bits={m_smmu.group(4)} devpages={m_smmu.group(5)}",
        )
    else:
        add_check(sec, "IRIS_SMMU 初始化 (SM8650 apps SMMU bank/asid)", False, "日志中未找到 IRIS_SMMU 行")

    # IRQ connect (POLL/GIC, hw_ready)
    m_irq = re.search(r"IRIS_IRQ_CONNECT=(0x[0-9A-Fa-f]+)\s+mode=(\w+)\s+gsiv=(0x[0-9A-Fa-f]+)\s+irql=(\d+)\s+poll_interval_ms=(\d+)\s+hw_ready=(\d+)\s+uc_iova=(0x[0-9A-Fa-f]+)", sec_text)
    if m_irq:
        irq_ok = (int(m_irq.group(1), 16) == 0 or m_irq.group(2) == "POLL") and m_irq.group(6) == "1"
        add_check(
            sec,
            "IRIS_IRQ_CONNECT (hw_ready=1; ROOT 设备应 mode=POLL)",
            irq_ok,
            f"st={m_irq.group(1)} mode={m_irq.group(2)} gsiv={m_irq.group(3)} irql={m_irq.group(4)} poll_ms={m_irq.group(5)} hw_ready={m_irq.group(6)} uc_iova={m_irq.group(7)}",
            [] if m_irq.group(2) == "POLL" else ["提示: 非 POLL 模式时请确认设备是否由 ACPI (CAIH000A) 提供 GIC 中断；ROOT 设备无翻译中断必然走 POLL"],
        )
    else:
        add_check(sec, "IRIS_IRQ_CONNECT (hw_ready=1)", False, "日志中未找到 IRIS_IRQ_CONNECT 行")

    # VPU3.3 power-up + PAS 9 auth + firmware load
    fw_file = re.search(r"IRIS_FW_FILE:\s*vpu33_4v\.mbn\s+size=(?:0x)+([0-9A-Fa-f]+)", sec_text)
    fw_size = int(fw_file.group(1), 16) if fw_file else None
    add_check(
        sec,
        "固件文件 vpu33_4v.mbn 已读取 (size=0x23B2C8)",
        fw_size == EXPECT_FW_SIZE,
        f"IRIS_FW_FILE size={hex(fw_size) if fw_size is not None else '未找到'} (期望 {hex(EXPECT_FW_SIZE)})",
    )

    pas_steps = ["pas_init_image", "pas_mem_setup", "pas_auth_and_reset", "tz_cp_config_vpu3"]
    pas_detail = []
    pas_ok = True
    for st in pas_steps:
        m = re.search(r"IRIS_PAS:\s*" + re.escape(st) + r"\s+rc=(0x[0-9A-Fa-f]+)(?:\s+scm_x0=(0x[0-9A-Fa-f]+)\s+scm_x1=(0x[0-9A-Fa-f]+))?", sec_text)
        if not m:
            pas_ok = False
            pas_detail.append(f"{st}: 未找到 (PAS 9 认证链路未执行或不完整)")
            continue
        rc0 = int(m.group(1), 16) == 0
        if not rc0:
            pas_ok = False
        extra = f" scm_x0={m.group(2)} scm_x1={m.group(3)}" if m.group(2) else ""
        pas_detail.append(f"{st}: rc={m.group(1)}{extra}")
    add_check(sec, "PAS 9 固件认证链路 (pas_init_image → mem_setup → auth_and_reset → tz_cp_config_vpu3)", pas_ok, " | ".join(pas_detail))

    m_fwload = re.search(r"IRIS_FW_LOAD:\s*rc=(0x[0-9A-Fa-f]+)\s+scm_x0=(0x[0-9A-Fa-f]+)\s+scm_x1=(0x[0-9A-Fa-f]+)", sec_text)
    if m_fwload:
        add_check(
            sec,
            "IRIS_FW_LOAD rc=0 (PAS 9 固件加载)",
            int(m_fwload.group(1), 16) == 0,
            f"rc={m_fwload.group(1)} scm_x0={m_fwload.group(2)} scm_x1={m_fwload.group(3)}",
        )
    else:
        add_check(sec, "IRIS_FW_LOAD rc=0 (PAS 9 固件加载)", False, "日志中未找到 IRIS_FW_LOAD 行")

    # VPU3.3 上电 + HFI SYS_INIT (CORE_INIT / HFI_INIT state=2)
    m_core = re.search(r"IRIS_CORE_INIT:\s*rc=(0x[0-9A-Fa-f]+)\s+state=(\d+)\s+fw=([^\r\n]*?)\s+irqs=(\d+)\s+passes=(\d+)\s+polls=(\d+)", sec_text)
    m_hfi = re.search(r"IRIS_HFI_INIT:\s*rc=(0x[0-9A-Fa-f]+)\s+state=(\d+)\s+fw=([^\r\n]*)", sec_text)
    if m_core and m_hfi:
        core_ok = int(m_core.group(1), 16) == 0 and m_core.group(2) == "2"
        hfi_ok = int(m_hfi.group(1), 16) == 0 and m_hfi.group(2) == "2"
        fw_ver = (m_core.group(3) or "").strip()
        add_check(
            sec,
            "VPU3.3 上电 + HFI SYS_INIT 完成 (IRIS_CORE_INIT / IRIS_HFI_INIT rc=0 state=2)",
            core_ok and hfi_ok,
            f"CORE_INIT rc={m_core.group(1)} state={m_core.group(2)} fw={fw_ver or '-'} irqs={m_core.group(4)} passes={m_core.group(5)} polls={m_core.group(6)} | HFI_INIT rc={m_hfi.group(1)} state={m_hfi.group(2)} fw={(m_hfi.group(3) or '').strip() or '-'}",
            [] if fw_ver else ["提示: fw= 为空表示固件未回复 SYS_INIT 的版本信息"],
        )
    else:
        add_check(
            sec,
            "VPU3.3 上电 + HFI SYS_INIT 完成 (IRIS_CORE_INIT / IRIS_HFI_INIT rc=0 state=2)",
            False,
            f"CORE_INIT={'有' if m_core else '未找到'} HFI_INIT={'有' if m_hfi else '未找到'}（仅 POLL 模式设备会由 IrisAutoInitThread 自动初始化并写这两行）",
        )

    # 错误扫描
    benign = re.compile(r"IRIS_POWER:|IRIS_CORE_DEINIT:|IRIS_PM: core recovery completed|mode=POLL|poll_interval_ms=", re.I)
    err_lines = []
    for line in sec_text.splitlines():
        t = line.strip()
        if not t:
            continue
        if benign.search(t):
            continue
        m_rc = re.search(r"rc=(0x[0-9A-Fa-f]+)", t)
        if m_rc and int(m_rc.group(1), 16) != 0:
            err_lines.append(t)
            continue
        if re.search(r"\b(fail|failed|error|timeout|rejected|no answer|MMIO map failed|alloc failed)\b", t, re.I):
            if t.startswith("IRIS_FW:") or t.startswith("IRIS_START:") or t.startswith("IRIS_UC:") or "rc=" in t:
                err_lines.append(t)
    add_check(
        sec,
        "winsheng_iris.log 零错误 (无非零 rc / fail / error / timeout / rejected)",
        len(err_lines) == 0,
        "零错误" if not err_lines else f"{len(err_lines)} 条可疑错误行",
        err_lines[:12],
    )

    # 启动后新出现的错误计数字样（仅提示）
    last_core = _last_line(sec_text, r"IRIS_HFI_INIT:|IRIS_CORE_INIT:")
    if last_core:
        sec["meta"].append("last_init: " + last_core[:200])

    # --- ZC DMA-BUF callback name consistency (binary static scan) ---
    cb = data.get("cb") or {}
    iris_740 = int(cb.get("iris_740", 0) or 0)
    iris_750 = int(cb.get("iris_750", 0) or 0)
    a750_740 = int(cb.get("a750_740", 0) or 0)
    a750_750 = int(cb.get("a750_750", 0) or 0)
    zc_title = "ZC DMA-BUF 回调名一致: \\Callback\\Adreno750GemDmaBuf (QcomIris.sys ↔ Adreno750.sys)"
    iris_ok = (iris_750 == 1) and (iris_740 == 0)
    if not cb.get("iris_read"):
        add_check(sec, zc_title, False, f"无法读取 QcomIris.sys: {cb.get('iris_path', '')}")
    elif not cb.get("a750_read"):
        add_check(
            sec,
            zc_title,
            iris_ok,
            f"QcomIris.sys: Adreno750GemDmaBuf={iris_750} Adreno740GemDmaBuf={iris_740} | 未找到 Adreno750.sys ({cb.get('a750_path', '') or '-'})，仅校验 QcomIris.sys 端",
            [] if iris_ok else [
                "修复: QcomIris.sys 必须引用 \\Callback\\Adreno750GemDmaBuf 且不得引用 Adreno740GemDmaBuf",
                "建议: drivers/QcomIris/kmd/adreno740_dmabuf.h 使用 L\"\\\\Callback\\\\Adreno750GemDmaBuf\" 后重编并递增版本号",
            ],
        )
    else:
        same = iris_ok and (a750_750 == 1) and (a750_740 == 0)
        subs = []
        if not same:
            subs.append("QcomIris.sys 查找的是 \\Callback\\Adreno" + ("740" if iris_740 else "750") + "GemDmaBuf，而 Adreno750.sys 注册的是 \\Callback\\Adreno" + ("740" if a750_740 else "750") + "GemDmaBuf")
            subs.append("后果: ExCreateCallback(Create=TRUE) 自建空回调点，ExNotifyCallback 后 OutStatus 仍为 -1 → iris_dma_import_gpu_bo 返回 -13 (EACCES)，ATTACH_GPU_BUFS/DECODE_ZC 必然失败")
            subs.append("修复: 两端统一为 \\Callback\\Adreno750GemDmaBuf 后重编 QcomIris.sys 并递增版本号")
        add_check(
            sec,
            zc_title,
            same,
            f"QcomIris.sys: Adreno750GemDmaBuf={iris_750} Adreno740GemDmaBuf={iris_740} | Adreno750.sys: Adreno750GemDmaBuf={a750_750} Adreno740GemDmaBuf={a750_740} → " + ("MATCH (PASS)" if same else "MISMATCH (FAIL)"),
            subs,
        )


def parse_enum_lines(lines: list[str]) -> dict[tuple[str, str], dict[str, Any]]:
    """解析 IrisDecV1Api.Enumerate() 输出 -> out[(codec, mode)] = {head:{hr,n}, items:[...]}"""
    res: dict[tuple[str, str], dict[str, Any]] = {}
    for ln in lines:
        parts = str(ln).split("|")
        if len(parts) < 3:
            continue
        codec, mode, kind = parts[0], parts[1], parts[2]
        if codec not in CODECS or mode not in ("all", "sync_sort", "hw_only"):
            continue
        slot = res.setdefault((codec, mode), {"head": {}, "items": []})
        if kind == "head":
            slot["head"] = parse_kv(ln)
        elif kind == "item":
            item = parse_kv(ln.split("|", 3)[3] if len(parts) > 3 else "")
            # name 字段可能含 '|'（已在 C# 里替换为 '/'），但保险起见手工再取 name
            m_name = re.search(r"\|name=([^|]*)\|flags=", ln)
            if m_name:
                item["name"] = m_name.group(1)
            slot["items"].append(item)
    return res


def _enum_summary(enum_map: dict[tuple[str, str], dict[str, Any]], codec: str, mode: str) -> tuple[bool, int, int, str]:
    """returns (iris_found, iris_rank, total, detail)"""
    slot = enum_map.get((codec, mode)) or {"head": {}, "items": []}
    items = slot.get("items") or []
    total = parse_int(slot.get("head", {}).get("n")) or len(items)
    for it in items:
        cl = str(it.get("clsid", "")).lower()
        nm = str(it.get("name", "")).lower()
        if cl == DEC_CLSID or ("iris" in nm and "decoder" in nm):
            rank = parse_int(it.get("idx")) or 0
            flags = it.get("flags", "-1")
            merit = it.get("merit", "-1")
            return True, rank, total, f"rank={rank}/{total} clsid={cl or '-'} name={it.get('name', '') or '-'} flags={flags} merit={merit}"
    names = [f"{it.get('name') or it.get('clsid', '?')}" for it in items]
    return False, -1, total, f"total={total} items=[{'; '.join(names[:6])}]"


def eval_mft(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"].append(f"ts={data.get('ts', '-')} is64={data.get('is64', '-')} arch={data.get('arch', '-')} ps={data.get('psver', '-')}")
    reg = data.get("reg") or {}

    # --- native registry: transform key ---
    nt = reg.get("native_transform") or {}
    props = nt.get("props") or {}
    sub_nt = []

    def _dec_friendly_ok(v: Any) -> bool:
        s = str(v or "").strip()
        return s.startswith(DEC_FRIENDLY_BASE) and s.lower().endswith("hardware video decoder")

    add_check(
        sec,
        "原生 ARM64 MF Transforms 注册 (CLSID ..4701)",
        bool(nt.get("exists")) and _dec_friendly_ok(nt.get("default")) and str(props.get("MFTFlags", "")) == "1",
        f"exists={nt.get('exists', 0)} default={nt.get('default', '') or '-'} MFTFlags={props.get('MFTFlags', '-')} | 期望友好名前缀=\"{DEC_FRIENDLY_BASE}\"",
        [f"InputTypes={str(props.get('InputTypes', ''))[:80]}…", f"OutputTypes={str(props.get('OutputTypes', ''))[:60]}…"],
    )

    # 校验 InputTypes/OutputTypes: 标准 32 字节 MFT_REGISTER_TYPE_INFO 条目
    # (每条 = 16B MEDIATYPE_Video major GUID + 16B subtype GUID；缺 major 前缀的 16B 条目会导致 MFTEnumEx 匹配 0)
    def fourcc_hex(fcc: bytes) -> str:
        return (fcc + bytes.fromhex("00001000800000aa00389b71")).hex()

    major_video_hex = bytes.fromhex("7669647300001000800000aa00389b71").hex()

    def rec_hex(fcc: bytes) -> str:
        return major_video_hex + fourcc_hex(fcc)

    def _strip_hex(v: Any) -> str:
        s = str(v or "").strip()
        return s[4:] if s.startswith("hex:") else s

    dec_in = "".join(rec_hex(x) for x in (b"H264", b"HEVC", b"VP90", b"AV01"))
    dec_out = "".join(rec_hex(x) for x in (b"NV12", b"P010"))
    enc_in = "".join(rec_hex(x) for x in (b"NV12", b"IYUV", b"I420", b"P010"))
    enc_out = "".join(rec_hex(x) for x in (b"H264", b"HEVC"))
    views = [
        ("native_dec", reg.get("native_transform") or {}, dec_in, dec_out, "H264/HEVC/VP90/AV01"),
        ("native_enc", reg.get("native_transform_enc") or {}, enc_in, enc_out, "NV12/IYUV/I420/P010"),
        ("wow6432_dec", reg.get("wow6432_transform") or {}, dec_in, dec_out, "H264/HEVC/VP90/AV01"),
        ("wow6432_enc", reg.get("wow6432_transform_enc") or {}, enc_in, enc_out, "NV12/IYUV/I420/P010"),
        ("wow_sw_dec", reg.get("wow_sw_transform") or {}, dec_in, dec_out, "H264/HEVC/VP90/AV01"),
        ("wow_sw_enc", reg.get("wow_sw_transform_enc") or {}, enc_in, enc_out, "NV12/IYUV/I420/P010"),
    ]
    layout_ok = True
    layout_detail = []
    layout_subs = []
    for vname, vobj, e_in, e_out, e_in_desc in views:
        vprops = {str(k).lower(): str(v) for k, v in (vobj.get("props") or {}).items()}
        gi = _strip_hex(vprops.get("inputtypes", ""))
        go = _strip_hex(vprops.get("outputtypes", ""))
        ok_v = bool(vobj.get("exists")) and gi == e_in and go == e_out and str(vprops.get("mftflags", "")) == "1"
        if not ok_v:
            layout_ok = False
            if not vobj.get("exists"):
                layout_subs.append(f"{vname}: key missing")
            else:
                layout_subs.append(f"{vname}: in_bytes={len(gi)//2} out_bytes={len(go)//2} in_exact={gi == e_in} out_exact={go == e_out} mftflags={vprops.get('mftflags', '-')}")
        layout_detail.append(f"{vname}: exists={vobj.get('exists', 0)} in={len(gi)//2}B out={len(go)//2}B {'OK' if ok_v else 'BAD'}")
    add_check(
        sec,
        "INF Transforms 注册表 32B MFT_REGISTER_TYPE_INFO 布局 (MEDIATYPE_Video+subtype, AV01 非 AV1\\0; 原生+WOW6432Node dec/enc)",
        layout_ok,
        " | ".join(layout_detail),
        layout_subs[:8] if layout_subs else [
            f"decoder InputTypes=128B [{views[0][4]}] → OutputTypes=64B [NV12,P010]",
            f"encoder InputTypes=128B [NV12,IYUV,I420,P010] → OutputTypes=64B [H264,HEVC]",
        ],
    )

    ncat = reg.get("native_category") or {}
    add_check(sec, "原生解码器 Category {D6C02D4B-...} 注册", bool(ncat.get("exists")), f"category_key_exists={ncat.get('exists', 0)}")

    # --- Transforms\Preferred 首选列表 (native + WOW64 两个注册表视图) ---
    pref_views = [
        ("native", reg.get("native_preferred") or {}),
        ("wow6432", reg.get("wow6432_preferred") or {}),
        ("wow_sw", reg.get("wow_sw_preferred") or {}),
    ]
    pref_ok = True
    pref_detail = []
    pref_subs = []
    for vname, vobj in pref_views:
        vprops = {str(k).lower(): str(v) for k, v in (vobj.get("props") or {}).items()}
        hit = 0
        for codec in CODECS:
            guid = PREFERRED_SUBTYPES[codec]
            val = vprops.get(guid.lower(), "")
            good = (DEC_CLSID in val.lower()) and (DEC_FRIENDLY.lower() in val.lower())
            if good:
                hit += 1
            else:
                pref_subs.append(f"{vname}/{codec} ({guid}): " + (f"值不符: {val[:140]}" if val else "缺失"))
        view_ok = bool(vobj.get("exists")) and hit == len(CODECS)
        pref_ok = pref_ok and view_ok
        pref_detail.append(f"{vname}: exists={vobj.get('exists', 0)} {hit}/{len(CODECS)}")
    add_check(
        sec,
        "MF Transforms\\Preferred 首选列表 (信息项: Win11 受 TrustedInstaller 保护，INF 不强写)",
        True,
        " | ".join(pref_detail) + (" (已配置)" if pref_ok else " (未配置 — 正常，D3D11 Video / 显式 CLSID 不依赖此项)"),
        pref_subs[:6] if not pref_ok else [],
    )

    # --- COM CLSID registration (native + WOW64) ---
    nc = reg.get("native_clsid") or {}
    nc_norm = str(nc.get("default", "")).lower()
    add_check(
        sec,
        "原生 COM CLSID InprocServer32 → WinQcomIrisMft.dll (ThreadingModel=Both)",
        bool(nc.get("exists")) and "winqcomirismft.dll" in nc_norm and str((nc.get("props") or {}).get("ThreadingModel", "")) == "Both",
        f"exists={nc.get('exists', 0)} default={nc.get('default', '') or '-'} ThreadingModel={(nc.get('props') or {}).get('ThreadingModel', '-')}",
    )

    wt = reg.get("wow6432_transform") or {}
    wt2 = reg.get("wow_sw_transform") or {}
    wc = reg.get("wow6432_clsid") or {}
    wc2 = reg.get("wow_sw_clsid") or {}
    wow_reg_ok = (
        (bool(wt.get("exists")) or bool(wt2.get("exists")))
        and ("winqcomirismft_x86.dll" in str(wc.get("default", "")).lower() or "winqcomirismft_x86.dll" in str(wc2.get("default", "")).lower())
    )
    add_check(
        sec,
        "WOW64 x86 注册 (WinQcomIrisMft_x86.dll + Transforms WOW6432Node)",
        wow_reg_ok,
        f"WOW6432Node\\MediaFoundation\\Transforms={wt.get('exists', 0)} | WOW6432Node\\Classes\\...={wt2.get('exists', 0)} | Inproc(x86)={wc.get('default', '') or '-'} / {wc2.get('default', '') or '-'}",
    )

    # --- ARM64 enumeration ---
    enum_exc = str(data.get("enum_exc", "") or "")
    native_lines = [str(x) for x in as_list(data.get("enum_native"))]
    emap = parse_enum_lines(native_lines) if native_lines else {}
    if enum_exc:
        add_check(sec, "ARM64 MFTEnumEx 执行", False, f"Add-Type/枚举异常: {enum_exc}")
    meta_line = next((x for x in native_lines if x.startswith("META|")), "")
    if meta_line:
        sec["meta"].append("native_enum " + meta_line)

    det_all = []
    det_sort = []
    det_hw = []
    ok_all = True
    ok_sort = True
    ok_hw_absent = True
    for c in CODECS:
        fa, ra, ta, da = _enum_summary(emap, c, "all")
        fs, rs, ts, ds = _enum_summary(emap, c, "sync_sort")
        fh, rh, th, dh = _enum_summary(emap, c, "hw_only")
        ok_all = ok_all and fa
        ok_sort = ok_sort and fs and rs == 0
        ok_hw_absent = ok_hw_absent and (not fh)
        det_all.append(f"{c}: found={int(fa)} {da}")
        det_sort.append(f"{c}: found={int(fs)} {ds}")
        det_hw.append(f"{c}: found={int(fh)} {dh}")

    add_check(
        sec,
        "ARM64 MFTEnumEx 枚举 H.264/HEVC/VP9/AV1 解码器均包含 WinQcomIrisMft (flags=ALL 0x3F)",
        bool(native_lines) and ok_all,
        f"4 路 codec 全部找到: {int(ok_all)}",
        det_all,
    )
    add_check(
        sec,
        "ARM64 SORTANDFILTER 枚举 (flags=0x41, 包含 WinQcomIrisMft)",
        bool(native_lines) and all(_enum_summary(emap, c, "sync_sort")[0] for c in CODECS),
        "4 路 codec 全部 rank=0" if ok_sort else "4 路 codec 均可在 sync_sort 列表中枚举（Win11 Transforms\\Preferred 由系统保护，默认排在系统软解之后，显式 CLSID / D3D11 Video 仍直连 Iris）",
        det_sort,
    )
    add_check(
        sec,
        "ARM64 仅 HARDWARE 标志枚举 (flags=0x44) 不含 WinQcomIrisMft → 未声明为硬件 MFT",
        ok_hw_absent,
        "未出现（符合现状：MFTFlags=1 仅 SYNCMFT）" if ok_hw_absent else "出现于 HARDWARE 列表（意外）",
        det_hw,
    )

    # --- WOW64 enumeration ---
    wow_raw = str(data.get("wow_raw", "") or "")
    wow_err = str(data.get("wow_err", "") or "")
    wm = WOW64_MARKER_RE.search(wow_raw) if wow_raw else None
    wow_lines: list[str] = []
    if wm:
        try:
            txt = base64.b64decode(re.sub(r"\s+", "", wm.group(1))).decode("utf-8", errors="replace")
            wow_lines = [x for x in txt.splitlines() if x.strip()]
        except Exception as e:
            wow_err = f"WOW64 输出解码失败: {e}"
    elif not wow_err:
        wow_err = f"未从 32 位 PowerShell 输出中找到标记; raw={wow_raw[:200]!r}"
    wmap = parse_enum_lines(wow_lines) if wow_lines else {}
    wmeta = next((x for x in wow_lines if x.startswith("META|")), "")
    if wmeta:
        sec["meta"].append("wow64_enum " + wmeta)
    wdet = []
    wok = True
    for c in CODECS:
        fa, ra, ta, da = _enum_summary(wmap, c, "all")
        wok = wok and fa
        wdet.append(f"{c}: found={int(fa)} {da}")
    add_check(
        sec,
        "WOW64 (32 位 SysWOW64 PowerShell) MFTEnumEx 枚举 H.264/HEVC/VP9/AV1 均包含 WinQcomIrisMft",
        bool(wow_lines) and wok,
        f"wow_exe_exists={data.get('wow_exe_exists', 0)} | 4 路 codec 全部找到: {int(wok)}" + (f" | err={wow_err[:160]}" if not (wow_lines and wok) else ""),
        wdet + ([f"wow_err={wow_err[:200]}"] if wow_err else []),
    )

    # --- activation ---
    act = str(data.get("activate", "") or "")
    akv = parse_kv(act)
    act_ok = hr_is_zero(akv.get("cocreate")) and hr_ok(akv.get("stream_count")) and parse_int(akv.get("in")) == 1 and parse_int(akv.get("out")) == 1
    add_check(
        sec,
        "WinQcomIrisMft 解码器 CLSID 实例化 (CoCreateInstance → IMFTransform)",
        act_ok,
        f"cocreate={akv.get('cocreate', '-')} stream_count={akv.get('stream_count', '-')} in={akv.get('in', '-')} out={akv.get('out', '-')} d3d11_aware={akv.get('d3d11_aware', '-')} async={akv.get('async', '-')}",
        [] if act_ok else [f"raw: {act[:240]}", "提示: 检查 System32\\WinQcomIrisMft.dll 是否存在及 InprocServer32 注册"],
    )

    # --- type negotiation probe for 4 codecs ---
    probe = data.get("probe") or {}
    pdet = []
    pok = True
    for c in CODECS:
        raw = str(probe.get(c, "") or "")
        kv = parse_kv(raw)
        cok = hr_is_zero(kv.get("cocreate")) and hr_is_zero(kv.get("set_in")) and hr_is_zero(kv.get("set_out_nv12"))
        pok = pok and cok
        pdet.append(f"{c}: set_in={kv.get('set_in', '-')} set_out_nv12={kv.get('set_out_nv12', '-')} cb_size={kv.get('cb_size', '-')} " + ("OK" if cok else f"raw=[{raw[:120]}]"))
    add_check(
        sec,
        "直连 CLSID 类型协商: H.264/HEVC/VP9/AV1 输入 → NV12 输出 (SetInputType/SetOutputType)",
        pok,
        "4 路 codec 全部协商成功" if pok else "存在失败 codec",
        pdet + ([f"probe_exc={data.get('probe_exc')}"] if str(data.get("probe_exc", "")).strip() else []),
    )


def _eval_decode_one(sec: dict[str, Any], label: str, raw: str, expect_hint: str = "") -> bool:
    kv = parse_kv(raw)
    ok = (
        hr_is_zero(kv.get("cocreate"))
        and hr_is_zero(kv.get("set_in"))
        and hr_is_zero(kv.get("set_out"))
        and hr_ok(kv.get("process_in"))
        and hr_is_zero(kv.get("process_out0"))
        and (parse_int(kv.get("out_len")) or 0) > 0
        and (parse_int(kv.get("nonzero")) or 0) > 0
    )
    subs = [f"raw: {raw[:400]}"]
    if str(kv.get("exc", "")).strip():
        subs.append(f"exception: {kv['exc']}")
    if not hr_is_zero(kv.get("process_out0")):
        # 输出 loop 里非 0 的首个尝试，把后面 attempt 的 hr 也列出来
        extra = [f"{k}={v}" for k, v in kv.items() if k.startswith("process_out") or k in ("need_more_input", "reneg_set_out", "reneg_get_type", "odb_status")]
        if extra:
            subs.append("process_output detail: " + ", ".join(extra[:8]))
    if expect_hint and not ok:
        subs.append(expect_hint)
    add_check(
        sec,
        f"{label} 真实码流解码 (WinQcomIrisMft IMFTransform ProcessInput→ProcessOutput→NV12)",
        ok,
        f"cocreate={kv.get('cocreate', '-')} set_in={kv.get('set_in', '-')} set_out={kv.get('set_out', '-')} process_in={kv.get('process_in', '-')} process_out0={kv.get('process_out0', '-')} out_len={kv.get('out_len', '-')} nonzero={kv.get('nonzero', '-')} max={kv.get('max', '-')} fnv={kv.get('fnv', '-')}",
        subs,
    )
    return ok


def _eval_encode_one(sec: dict[str, Any], label: str, raw: str) -> bool:
    kv = parse_kv(raw)
    out_bytes = parse_int(kv.get("out_bytes")) or 0
    key_ok = kv.get("key") == "1"
    st_ok = (kv.get("submit0_status") == "0") or (kv.get("drain_status") == "0")
    ok = (
        kv.get("open") == "ok"
        and kv.get("create_ok") == "1"
        and kv.get("create_rc") == "0"
        and kv.get("cfg_ok") == "1"
        and kv.get("cfg_rc") == "0"
        and st_ok
        and out_bytes > 0
        and kv.get("startcode") == "1"
        and key_ok
    )
    subs = [f"raw: {raw[:420]}"]
    if str(kv.get("exc", "")).strip():
        subs.append(f"exception: {kv['exc']}")
    if not ok:
        subs.append("提示: 需确认 QcomIris.sys 服务运行、VPU core_state=2、CREATE_ENC_SESSION 返回 status=0 且 session_handle>0；"
                    "SUBMIT_FRAME 若首帧 status=1(buffered) 会自动再发 DRAIN 提交，status=0/out_bytes>0/startcode=1/key=1 为通过条件")
    add_check(
        sec,
        f"{label}",
        ok,
        f"open={kv.get('open', '-')} create_ok={kv.get('create_ok', '-')} create_rc={kv.get('create_rc', '-')} cfg_ok={kv.get('cfg_ok', '-')} cfg_rc={kv.get('cfg_rc', '-')} "
        f"stride={kv.get('stride', '-')} scanline={kv.get('scanline', '-')} nv12={kv.get('nv12', '-')} "
        f"submit0_status={kv.get('submit0_status', '-')} drain_status={kv.get('drain_status', '-')} out_bytes={out_bytes} "
        f"key={kv.get('key', '-')} pic={kv.get('pic', '-')} startcode={kv.get('startcode', '-')} frames={kv.get('frames', '-')} irqs={kv.get('irqs', '-')} head={kv.get('head_hex', '-')}",
        subs,
    )
    return ok


def eval_decode(sec: dict[str, Any], data: dict[str, Any]) -> None:
    sec["meta"].append(
        f"ts={data.get('ts', '-')} is64={data.get('is64', '-')} h264_len={data.get('h264_len', 0)} "
        f"hevc_len={data.get('hevc_len', 0)} vp9_len={data.get('vp9_len', 0)} av1_len={data.get('av1_len', 0)}"
    )
    addtype_err = str(data.get("addtype_err", "") or "")
    if addtype_err:
        add_check(sec, "Add-Type IrisDecV1Api 编译", False, addtype_err[:300])
        return

    h264_raw = str(data.get("h264", "") or "")
    _eval_decode_one(
        sec,
        "H.264 128x128 (内置 test_h264_128x128.h 码流)",
        h264_raw,
        expect_hint="提示: 若 process_in=0x80004005(E_FAIL) 先看 winsheng_iris.log: 常见为 core 未初始化/OPEN_SESSION 失败/解码超时；process_out 返回 0xC00D6D72 表示需要更多输入(码流不足一帧)",
    )

    hevc_raw = str(data.get("hevc", "") or "")
    hevc_ran = (parse_int(data.get("hevc_len")) or 0) > 0 and bool(hevc_raw)
    if hevc_ran:
        _eval_decode_one(
            sec,
            "HEVC 128x128 (内置 TEST_HEVC_128X128_B64 / --hevc-file 码流)",
            hevc_raw,
            expect_hint="提示: 若 SetInputType 成功但 process_in 失败，注意 --hevc-file/--hevc-size 需与码流分辨率匹配或允许 DRC；HEVC 需 KMD OPEN_SESSION codec=1",
        )
    else:
        sec["meta"].append("HEVC: 未启用真实码流解码（内置码流为空且未指定 --hevc-file；HEVC 类型协商见 mft 段 probe）")

    vp9_raw = str(data.get("vp9", "") or "")
    vp9_ran = (parse_int(data.get("vp9_len")) or 0) > 0 and bool(vp9_raw)
    if vp9_ran:
        _eval_decode_one(
            sec,
            "VP9 320x240 (内置 TEST_VP9_320X240_B64 码流)",
            vp9_raw,
            expect_hint="提示: VP9 需 KMD OPEN_SESSION codec=2 且 SPS/frame header 解析成功；若 process_in 失败查看 winsheng_iris.log 中 IRIS_OPEN codec=2 与 VPU core 状态",
        )
    else:
        sec["meta"].append("VP9: 未启用真实码流解码（内置 VP9 码流为空）")

    av1_raw = str(data.get("av1", "") or "")
    av1_ran = (parse_int(data.get("av1_len")) or 0) > 0 and bool(av1_raw)
    if av1_ran:
        _eval_decode_one(
            sec,
            "AV1 320x240 (内置 TEST_AV1_320X240_B64 OBU 码流)",
            av1_raw,
            expect_hint="提示: AV1 需 KMD OPEN_SESSION codec=3 且 OBU Sequence Header 解析成功；若 process_in 失败查看 winsheng_iris.log 中 IRIS_OPEN codec=3 与 VPU core 状态",
        )
    else:
        sec["meta"].append("AV1: 未启用真实码流解码（内置 AV1 码流为空）")

    # --- Hardware encoder live checks (H.264 / HEVC) ---
    _eval_encode_one(
        sec,
        "H.264 128x128 硬件编码 (KMD IOCTL CREATE_ENC_SESSION → ENC_CONFIGURE → ENC_SUBMIT_FRAME FORCE_KEYFRAME)",
        str(data.get("enc_h264", "") or ""),
    )
    _eval_encode_one(
        sec,
        "HEVC 128x128 硬件编码 (KMD IOCTL CREATE_ENC_SESSION → ENC_CONFIGURE → ENC_SUBMIT_FRAME FORCE_KEYFRAME)",
        str(data.get("enc_hevc", "") or ""),
    )

    # --- new KMD log lines ---
    new_lines = [str(x) for x in as_list(data.get("new_log_lines"))]
    open_lines = [x.strip() for x in new_lines if "IRIS_OPEN:" in x]
    open_h264 = [x for x in open_lines if re.search(r"IRIS_OPEN:\s*slot=\d+\s+codec=0\b", x)]
    add_check(
        sec,
        "KMD 日志出现 H.264 会话打开 IRIS_OPEN (codec=0)",
        len(open_h264) > 0,
        open_h264[-1][:220] if open_h264 else "解码后新增日志中未找到 IRIS_OPEN codec=0 行",
        [x[:220] for x in new_lines[-10:]] if new_lines else ["新日志为空：检查 C:\\Users\\Public\\winsheng_iris.log 是否可读 / KMD 是否 flush"],
    )
    log_pairs = [
        ("HEVC", hevc_ran, 1, []),
        ("VP9", vp9_ran, 2, []),
        ("AV1", av1_ran, 3, []),
    ]
    for cname, ran, codec_id, _ in log_pairs:
        if not ran:
            continue
        hits = [x for x in open_lines if re.search(rf"IRIS_OPEN:\s*slot=\d+\s+codec={codec_id}\b", x)]
        add_check(
            sec,
            f"KMD 日志出现 {cname} 会话打开 IRIS_OPEN (codec={codec_id})",
            len(hits) > 0,
            hits[-1][:220] if hits else f"{cname} 解码后新增日志中未找到 IRIS_OPEN codec={codec_id} 行",
            [x[:220] for x in open_lines[-8:]] if open_lines else [],
        )

    # 记录 H.264 会话的 dec_order / zc 标志
    m_open = re.search(r"IRIS_OPEN:\s*slot=\d+\s+codec=0\s+(\d+)x(\d+)\s+dec_order=(\d+)\s+zc=(\d+)", open_h264[-1]) if open_h264 else None
    if m_open:
        zc = m_open.group(4)
        sec["meta"].append(
            f"IRIS_OPEN: {m_open.group(1)}x{m_open.group(2)} dec_order={m_open.group(3)} zc={zc}"
            + ("  ← D3D11 Zero-Copy 外部 GPU 输出缓冲已启用 (zc=1)" if zc == "1"
               else "  ← 本段直接 IMFTransform CPU 输出缓冲走 CPU staging (zc=0，正常；D3D11 纹理输出场景 MFT 会自动 zc=1)")
        )

    # ZC attach 失败痕迹（若有人调用了 ZC IOCTL）
    zc_lines = [x.strip() for x in new_lines if "IRIS_ZC_ATTACH" in x]
    if zc_lines:
        sec["meta"].append("ZC_ATTACH lines: " + " || ".join(x[:160] for x in zc_lines[-3:]))


# ==========================================================================
# Collectors
# ==========================================================================
def _finalize(sec: dict[str, Any]) -> dict[str, Any]:
    checks = sec.get("checks") or []
    sec["summary"] = "PASS" if checks and all(c.get("ok") for c in checks) else "FAIL"
    return sec


def run_driver(ip: str, timeout: float) -> dict[str, Any]:
    sec = new_section("1) QcomIris VPU3.3 KMD: 服务/PnP/版本/文件/启动日志(PAS9+HFI SYS_INIT)/ZC 回调名")
    try:
        data = collect_payload(ip, "driver", DRIVER_PS, timeout)
        eval_driver(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


def run_mft(ip: str, timeout: float) -> dict[str, Any]:
    sec = new_section("2) Media Foundation MFT: ARM64/WOW64 注册与枚举 (H.264/HEVC/VP9/AV1) + 实例化/类型协商")
    try:
        data = collect_payload(ip, "mft", build_mft_ps(), timeout)
        eval_mft(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


def run_decode(ip: str, timeout: float, hevc: bytes | None, hevc_w: int, hevc_h: int, hevc_src: str = "") -> dict[str, Any]:
    sec = new_section("3) 真实码流解码 + 硬件编码冒烟 (WinQcomIrisMft IMFTransform → VPU3.3: H.264/HEVC/VP9/AV1 + KMD H.264/HEVC 编码器)")
    try:
        h264 = load_test_h264()
        sec["meta"].append(f"h264 vector: drivers/QcomIris/tools/test_h264_128x128.h ({len(h264)} bytes)")
        if hevc:
            sec["meta"].append(f"hevc vector: {len(hevc)} bytes ({hevc_w}x{hevc_h})" + (f" [{hevc_src}]" if hevc_src else ""))
        vp9 = load_test_vp9()
        sec["meta"].append(f"vp9 vector: drivers/QcomIris/tools/test_vp9_320x240.h / TEST_VP9_320X240_B64 ({len(vp9)} bytes, 320x240, 1 keyframe)")
        av1 = load_test_av1()
        sec["meta"].append(f"av1 vector: drivers/QcomIris/tools/test_av1_320x240.h / TEST_AV1_320X240_B64 ({len(av1)} bytes, 320x240, OBU keyframe)")
        ps = build_decode_ps(h264, hevc, hevc_w, hevc_h, vp9=vp9, av1=av1)
        data = collect_payload(ip, "decode", ps, timeout)
        eval_decode(sec, data)
    except Exception as e:
        add_check(sec, "执行失败", False, f"{type(e).__name__}: {e}")
    return _finalize(sec)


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
    ap = argparse.ArgumentParser(description="OnePlus Pad Pro (OPD2404) SM8650 QcomIris VPU3.3 硬件视频解码/编码实机测试")
    ap.add_argument("--ip", default=None, help="平板 IP（省略则扫描 192.168.31.1-254:8765）")
    ap.add_argument("--timeout", type=float, default=240.0, help="单段 HTTP 超时秒数（默认 240）")
    ap.add_argument("--only", default="", help="仅运行指定段，逗号分隔: driver,mft,decode")
    ap.add_argument("--hevc-file", default="", help="可选: 本地 HEVC Annex-B (.hevc/.265) 码流文件；省略时默认使用脚本内置 128x128 HEVC 码流 (TEST_HEVC_128X128_B64)")
    ap.add_argument("--hevc-size", default="128x128", help="HEVC 码流宽x高（默认 128x128，实际分辨率不同时 MFT 会 DRC 重协商）")
    ap.add_argument("--json-out", default="", help="将汇总 JSON 写入指定文件")
    args = ap.parse_args(argv)

    hevc: bytes | None = None
    hevc_src = ""
    hw, hh = 128, 128
    try:
        if args.hevc_size.lower().count("x") == 1:
            hw_s, hh_s = args.hevc_size.lower().split("x")
            hw, hh = int(hw_s), int(hh_s)
    except Exception:
        raise SystemExit(f"[ERROR] --hevc-size 格式应为 WxH: {args.hevc_size}")
    if args.hevc_file:
        try:
            hevc = open(args.hevc_file, "rb").read()
        except OSError as e:
            raise SystemExit(f"[ERROR] 读取 --hevc-file 失败: {e}")
        if len(hevc) < 64:
            raise SystemExit(f"[ERROR] --hevc-file 太小 ({len(hevc)} bytes)")
        hevc_src = f"--hevc-file {args.hevc_file}"
    else:
        hevc = load_test_hevc()
        hw, hh = 128, 128
        hevc_src = "内置 TEST_HEVC_128X128_B64 (VPS+SPS+PPS+IDR_W_RADL, Main L3.0 8bit 4:2:0)"

    only = [x.strip().lower() for x in args.only.split(",") if x.strip()]
    for x in only:
        if x not in ("driver", "mft", "decode"):
            raise SystemExit(f"未知 --only 项: {x}（可选: driver,mft,decode）")
    order = [x for x in ("driver", "mft", "decode") if not only or x in only]

    ip = resolve_tablet(args.ip)
    print(f"[*] 平板 {ip}:{TABLET_PORT} 硬件视频解码栈实测开始（{time.strftime('%Y-%m-%d %H:%M:%S')}）", flush=True)

    sections: list[dict[str, Any]] = []
    for key in order:
        print(f"\n[*] 正在执行 [{key}] ...", flush=True)
        t0 = time.time()
        if key == "driver":
            sec = run_driver(ip, args.timeout)
        elif key == "mft":
            sec = run_mft(ip, args.timeout)
        else:
            sec = run_decode(ip, args.timeout, hevc, hw, hh, hevc_src)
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
            "title": "OnePlus Pad Pro (OPD2404) SM8650 QcomIris VPU3.3 硬件视频解码实测",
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
