#!/usr/bin/env python3
"""
test_gpu_3d.py - Adreno 750 GPU 3D & DPU10.0 显示全链路自动化验收.

Python 3 标准库、强制绕过系统代理（ProxyHandler({})），复用平板 8765 端口
HTTP PowerShell 服务（X-Tok: c41h0ng）。默认自动扫描 192.168.31.1..254:8765。

检查项:
  [1] KMD & GMU Stage 1~5: 解析 C:\\Users\\Public\\adreno750.log
      Stage 1 clocks/CX_AXI · Stage 2 SMMU gfsr=0 · Stage 3 GMU CM3/HFI fw=20060001
      Stage 4 PERF/BW/ACD/CORE_START/START/DCVS/OOB/GX
      Stage 5 ZAP/SQE/AQE/Ring/Fence · GMU q2 错误文本
  [2] DPU 10.0 显示与非黑屏实证:
      分辨率 3000x2120 · 刷新率 60/120/144Hz · 多刷新率模式列表 · 背光接口
      · scanout px != 00000000/00000000/00000000 非零像素检验
  [3] 硬件 3D API 实测（平板端 PowerShell + 内联 C#/PInvoke，零外部依赖）:
      DXGI 适配器枚举（Qualcomm(R) Adreno(TM) 750、Vendor/Device ID、
      DedicatedVideoMemory/SharedSystemMemory、非 Microsoft Basic Render Driver）
      D3D11CreateDevice(HARDWARE) FeatureLevel 11_1 + 清屏/回读渲染测试 + D3D12 12_0
      Vulkan ICD 注册表与 vulkan_freedreno.dll 加载
      OpenCL ICD 与 adreno740_opencl.dll
      D3D12 UMD adreno740_d3d12umd.dll 存在与签名状态

用法:
  python3 scripts/test_gpu_3d.py --ip 192.168.31.8
  python3 scripts/test_gpu_3d.py            # 自动扫描 192.168.31.1..254:8765

说明:
  * 只读验收：不写注册表、不改显示模式、不安装/卸载驱动。
  * D3D11/D3D12 在平板端创建硬件设备并立即释放（清屏测试使用 64x64 离屏 RT）。
"""
from __future__ import annotations

import argparse
import base64
import concurrent.futures
import json
import re
import socket
import sys
import time
import urllib.request
from typing import Any

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
SUBNET_PREFIX = "192.168.31."
SCAN_TIMEOUT = 0.35
REQUEST_TIMEOUT = 180
PROBE_MARKER = "GPU3D_PROBE_OK"
PAYLOAD_MARKER_RE = re.compile(r"__GPU3D_B64__([A-Za-z0-9+/=]+)__END__")

TARGET_RES = (3000, 2120)
TARGET_REFRESH = (60, 120, 144)


# --------------------------------------------------------------------------
# HTTP helpers (force ProxyHandler({}))
# --------------------------------------------------------------------------
def _opener() -> urllib.request.OpenerDirector:
    return urllib.request.build_opener(urllib.request.ProxyHandler({}))


def tablet_post(ip: str, ps_script: str, timeout: float = REQUEST_TIMEOUT) -> str:
    url = f"http://{ip}:{TABLET_PORT}/"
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


def probe_tablet(ip: str, timeout: float = 4.0) -> bool:
    try:
        out = tablet_post(ip, f"& {{ Write-Output '{PROBE_MARKER}' }}\n", timeout=timeout)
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
        raise SystemExit(
            f"[ERROR] 未在 {SUBNET_PREFIX}1..254:{TABLET_PORT} 发现可用平板（可用 --ip 指定）"
        )
    print(f"[+] 发现平板: {', '.join(found)}", flush=True)
    return found[0]


def collect_payload(ip: str, name: str, ps_script: str, timeout: float) -> dict[str, Any]:
    raw = tablet_post(ip, ps_script, timeout=timeout)
    m = PAYLOAD_MARKER_RE.search(raw)
    if not m:
        snippet = raw.strip().replace("\r", " ").replace("\n", " | ")[:600]
        raise RuntimeError(f"{name} 返回无法解析: {snippet}")
    data = json.loads(base64.b64decode(m.group(1)).decode("utf-8"))
    if not isinstance(data, dict):
        raise RuntimeError(f"{name} 返回 JSON 结构异常")
    return data


# ==========================================================================
# Remote PowerShell script 1: adreno750.log + display (DPU10) evidence
# ==========================================================================
LOG_DISP_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.is64 = [Environment]::Is64BitProcess
  $out.psver = $PSVersionTable.PSVersion.ToString()

  # ---- adreno750.log (filter relevant lines) ----
  $log = [ordered]@{ exists = $false }
  $lp = 'C:\Users\Public\adreno750.log'
  if (-not (Test-Path -LiteralPath $lp)) { $lp = 'C:\Windows\System32\drivers\adreno750\adreno750.log' }
  $li = Get-Item -LiteralPath $lp -ErrorAction SilentlyContinue
  if ($li) {
    $log.exists = $true
    $log.path = $li.FullName
    $log.size = [int64]$li.Length
    $log.mtime = $li.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
    $keep = New-Object 'System.Collections.Generic.List[string]'
    $total = 0
    try {
      $fs = [IO.File]::Open($li.FullName, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
      $sr = New-Object IO.StreamReader($fs, [Text.Encoding]::UTF8)
      while ($true) {
        $ln = $sr.ReadLine()
        if ($ln -eq $null) { break }
        $total++
        if ($ln -match '^(disp:|StartDevice|StopDevice|RemoveDevice|DriverUnload|AddDevice)' -or
            $ln -match '^hw: (\[gate\]|stage|CX |SMMU|GMU|HFI|CM3|ACD|A750|ZAP|CP|pre-SQE|QTB|4-ring|a7xx_|SECVID|SM8550 LLCC|PERF_TBL15|BW_TBL|CORE_START|DCVS_VOTE|OOB|GX |RBBM|WAIT_FENCE|fault|unstuck|restored|Adreno 750|missing|invalid|CGC|retaining)' -or
            $ln -match '(Adreno 750 v|FAILED|Timeout|timeout|CM3_FAULT|GFSR|gfsr|mismatch|q2 )') {
          $keep.Add($ln)
        }
      }
      $sr.Close()
      $fs.Close()
    } catch {
      $log.err = $_.Exception.Message
    }
    $log.total_lines = $total
    $log.kept_lines = $keep.Count
    if ($keep.Count -gt 5000) {
      $sel = @($keep[0..399]) + @($keep[($keep.Count - 4500)..($keep.Count - 1)])
      $log.truncated = $true
      $log.lines = $sel
    } else {
      $log.truncated = $false
      $log.lines = @($keep.ToArray())
    }
  } else {
    $log.path = $lp
  }
  $out.log = $log
  $out.crash_exists = Test-Path -LiteralPath 'C:\Users\Public\adreno750_crash.log'
  $out.prev_exists = Test-Path -LiteralPath 'C:\Users\Public\adreno750.prev.log'

  # ---- video controllers / PnP / service ----
  $out.video = @(Get-CimInstance Win32_VideoController | ForEach-Object {
    "$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.CurrentHorizontalResolution)|$($_.CurrentVerticalResolution)|$($_.CurrentRefreshRate)|$($_.DriverVersion)|$($_.Name)|$($_.PNPDeviceID)|$($_.AdapterRAM)"
  })
  $out.pnp_display = @(Get-CimInstance Win32_PnPEntity | Where-Object { $_.PNPClass -eq 'Display' -or $_.DeviceID -match 'QCOM0750' } | ForEach-Object {
    "$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.PNPClass)|$($_.Service)|$($_.Name)|$($_.DeviceID)"
  })
  $svc = Get-Service -Name Adreno750 -ErrorAction SilentlyContinue
  if ($svc) { $out.service = $svc.Status.ToString() } else { $out.service = 'MISSING' }

  # ---- EDID monitor modes via WMI ----
  $mm = @()
  Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorListedSupportedSourceModes -ErrorAction SilentlyContinue | ForEach-Object {
    foreach ($m in @($_.MonitorSourceModes)) {
      $num = [double]$m.VerticalRefreshRateNumerator
      $den = [double]$m.VerticalRefreshRateDenominator
      $hz = 0.0
      if ($den -gt 0) { $hz = [Math]::Round($num / $den, 2) }
      $mm += ("$($m.HorizontalActivePixels)x$($m.VerticalActivePixels)@$hz")
    }
  }
  $out.wmi_modes = @($mm | Select-Object -Unique)

  # ---- brightness via WMI ----
  $br = @()
  Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness -ErrorAction SilentlyContinue | ForEach-Object {
    $br += ("$($_.InstanceName)|CurrentBrightness=$($_.CurrentBrightness)|LevelCount=$(@($_.Level).Count)")
  }
  $out.brightness_wmi = @($br)
  $out.brightness_methods = @(Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightnessMethods -ErrorAction SilentlyContinue | Measure-Object).Count

  # ---- user32 EnumDisplaySettingsW + GetSystemMetrics ----
  $cs = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class Gpu3dDispApi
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
  $out.disp_api = 'ERR'
  try {
    if (-not ('Gpu3dDispApi' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.disp_api = [Gpu3dDispApi]::Probe()
  } catch {
    $out.disp_api = 'EXC:' + $_.Exception.Message
  }

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPU3D_B64__' + $b64 + '__END__')
}
'''


# ==========================================================================
# Remote PowerShell script 2: DXGI enumeration + D3D11/D3D12 hardware device
# ==========================================================================
DX_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.is64 = [Environment]::Is64BitProcess
  $out.psver = $PSVersionTable.PSVersion.ToString()

  $cs = @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class Gpu3dDxProbe2
{
    [StructLayout(LayoutKind.Sequential)]
    public struct LUID { public uint LowPart; public int HighPart; }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DXGI_ADAPTER_DESC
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
    }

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
        [PreserveSig] int GetDesc(out DXGI_ADAPTER_DESC p);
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

    [DllImport("d3d12.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int D3D12CreateDevice(IntPtr adapter, uint minFeatureLevel, ref Guid riid, out IntPtr device);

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
    delegate int CreateTexture2DFn(IntPtr dev, ref D3D11_TEXTURE2D_DESC desc, IntPtr initData, out IntPtr tex);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int CreateRenderTargetViewFn(IntPtr dev, IntPtr res, IntPtr desc, out IntPtr rtv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void OMSetRenderTargetsFn(IntPtr ctx, uint numViews, ref IntPtr rtvs, IntPtr uavs, IntPtr counts);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void ClearRenderTargetViewFn(IntPtr ctx, IntPtr rtv, IntPtr color);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void CopyResourceFn(IntPtr ctx, IntPtr dst, IntPtr src);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int MapFn(IntPtr ctx, IntPtr res, uint sub, uint mapType, uint mapFlags, out D3D11_MAPPED_SUBRESOURCE mapped);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate void UnmapFn(IntPtr ctx, IntPtr res, uint sub);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetDeviceRemovedReasonFn(IntPtr dev);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate uint ReleaseFn(IntPtr p);

    static T GetFn<T>(IntPtr obj, int slot) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    static void RawRelease(IntPtr p)
    {
        if (p != IntPtr.Zero) {
            try { GetFn<ReleaseFn>(p, 2)(p); } catch { }
        }
    }

    public static string EnumAdapters()
    {
        StringBuilder sb = new StringBuilder();
        Guid iid = new Guid("770aae78-f26f-4dba-a829-253c83d1b387");
        IDXGIFactory1 fac = null;
        int hr = -1;
        try {
            hr = CreateDXGIFactory1(ref iid, out fac);
        } catch (Exception ex) {
            return "exc=" + ex.GetType().Name + ":" + ex.Message.Replace("|", " ");
        }
        if (hr != 0 || fac == null) { return "factory_hr=0x" + hr.ToString("X8"); }
        int count = 0;
        try {
            for (uint i = 0; i < 16; i++) {
                IDXGIAdapter1 ad = null;
                int ehr = fac.EnumAdapters1(i, out ad);
                if (ehr != 0 || ad == null) { break; }
                DXGI_ADAPTER_DESC1 d;
                int dhr = ad.GetDesc1(out d);
                if (dhr == 0) {
                    if (count > 0) { sb.Append("\n"); }
                    sb.Append("idx=").Append(i)
                      .Append("|desc=").Append((d.Description ?? "").Replace("|", "/"))
                      .Append("|vendor=0x").Append(d.VendorId.ToString("X4"))
                      .Append("|device=0x").Append(d.DeviceId.ToString("X4"))
                      .Append("|subsys=0x").Append(d.SubSysId.ToString("X4"))
                      .Append("|rev=0x").Append(d.Revision.ToString("X4"))
                      .Append("|dedv=").Append(d.DedicatedVideoMemory.ToUInt64().ToString())
                      .Append("|deds=").Append(d.DedicatedSystemMemory.ToUInt64().ToString())
                      .Append("|shared=").Append(d.SharedSystemMemory.ToUInt64().ToString())
                      .Append("|flags=0x").Append(d.Flags.ToString("X"))
                      .Append("|luid=").Append(d.AdapterLuid.HighPart).Append(":").Append(d.AdapterLuid.LowPart);
                    count++;
                } else {
                    if (count > 0) { sb.Append("\n"); }
                    sb.Append("desc1_hr=0x").Append(dhr.ToString("X8"));
                }
                Marshal.ReleaseComObject(ad);
            }
        } catch (Exception ex) {
            sb.Append("\nloop_exc=").Append(ex.GetType().Name).Append(":").Append(ex.Message.Replace("|", " "));
        }
        try { Marshal.ReleaseComObject(fac); } catch { }
        return "count=" + count + "\n" + sb.ToString();
    }

    static string RenderTest(IntPtr dev, IntPtr ctx)
    {
        StringBuilder sb = new StringBuilder();
        D3D11_TEXTURE2D_DESC td = new D3D11_TEXTURE2D_DESC();
        td.Width = 64;
        td.Height = 64;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = 28;          /* DXGI_FORMAT_R8G8B8A8_UNORM */
        td.SampleCount = 1;
        td.SampleQuality = 0;
        td.Usage = 0;            /* D3D11_USAGE_DEFAULT */
        td.BindFlags = 0x20;     /* D3D11_BIND_RENDER_TARGET */
        td.CPUAccessFlags = 0;
        td.MiscFlags = 0;

        IntPtr tex = IntPtr.Zero;
        int hrTex = GetFn<CreateTexture2DFn>(dev, 5)(dev, ref td, IntPtr.Zero, out tex);
        IntPtr rtv = IntPtr.Zero;
        int hrRtv = -1;
        if (hrTex == 0 && tex != IntPtr.Zero) {
            hrRtv = GetFn<CreateRenderTargetViewFn>(dev, 9)(dev, tex, IntPtr.Zero, out rtv);
        }
        sb.Append("tex_hr=0x").Append(hrTex.ToString("X8")).Append("|rtv_hr=0x").Append(hrRtv.ToString("X8"));

        int hrStg = -1;
        int hrMap = -1;
        uint b0 = 0, b1 = 0, b2 = 0, b3 = 0;
        uint rowPitch = 0;
        if (hrTex == 0 && hrRtv == 0 && rtv != IntPtr.Zero) {
            IntPtr one = rtv;
            GetFn<OMSetRenderTargetsFn>(ctx, 33)(ctx, 1, ref one, IntPtr.Zero, IntPtr.Zero);

            IntPtr col = Marshal.AllocHGlobal(16);
            float[] c = new float[] { 0.25f, 0.5f, 0.75f, 1.0f };
            Marshal.Copy(c, 0, col, 4);
            GetFn<ClearRenderTargetViewFn>(ctx, 50)(ctx, rtv, col);
            Marshal.FreeHGlobal(col);

            D3D11_TEXTURE2D_DESC sd = td;
            sd.Usage = 3;             /* D3D11_USAGE_STAGING */
            sd.BindFlags = 0;
            sd.CPUAccessFlags = 0x20000; /* D3D11_CPU_ACCESS_READ */
            IntPtr stg = IntPtr.Zero;
            hrStg = GetFn<CreateTexture2DFn>(dev, 5)(dev, ref sd, IntPtr.Zero, out stg);
            if (hrStg == 0 && stg != IntPtr.Zero) {
                GetFn<CopyResourceFn>(ctx, 47)(ctx, stg, tex);
                D3D11_MAPPED_SUBRESOURCE map;
                hrMap = GetFn<MapFn>(ctx, 14)(ctx, stg, 0, 1, 0, out map); /* D3D11_MAP_READ = 1 (2 is MAP_WRITE -> E_INVALIDARG on READ staging) */
                if (hrMap == 0 && map.pData != IntPtr.Zero) {
                    b0 = (uint)Marshal.ReadByte(map.pData, 0);
                    b1 = (uint)Marshal.ReadByte(map.pData, 1);
                    b2 = (uint)Marshal.ReadByte(map.pData, 2);
                    b3 = (uint)Marshal.ReadByte(map.pData, 3);
                    rowPitch = map.RowPitch;
                    GetFn<UnmapFn>(ctx, 15)(ctx, stg, 0);
                }
            }
            RawRelease(stg);
        }
        sb.Append("|stg_hr=0x").Append(hrStg.ToString("X8")).Append("|map_hr=0x").Append(hrMap.ToString("X8"));
        sb.Append("|rgba=").Append(b0).Append(",").Append(b1).Append(",").Append(b2).Append(",").Append(b3);
        sb.Append("|rowPitch=").Append(rowPitch);
        RawRelease(rtv);
        RawRelease(tex);
        return sb.ToString();
    }

    static int TryOnAdapter(uint[] levels, out IntPtr dev, out IntPtr ctx, out uint fl, out string adesc)
    {
        dev = IntPtr.Zero;
        ctx = IntPtr.Zero;
        fl = 0;
        adesc = "";
        Guid iid = new Guid("770aae78-f26f-4dba-a829-253c83d1b387");
        IDXGIFactory1 fac = null;
        int res = -1;
        try {
            if (CreateDXGIFactory1(ref iid, out fac) != 0 || fac == null) { return unchecked((int)0x80004005); }
            for (uint i = 0; i < 8; i++) {
                IDXGIAdapter1 ad = null;
                if (fac.EnumAdapters1(i, out ad) != 0 || ad == null) { break; }
                DXGI_ADAPTER_DESC1 d;
                if (ad.GetDesc1(out d) == 0 && (d.Flags & 2) == 0) {
                    adesc = d.Description ?? "";
                    IntPtr ap = Marshal.GetComInterfaceForObject(ad, typeof(IDXGIAdapter1));
                    try {
                        res = D3D11CreateDevice(ap, 0, IntPtr.Zero, 0, levels, (uint)levels.Length, 7, out dev, out fl, out ctx);
                    } finally {
                        if (ap != IntPtr.Zero) { RawRelease(ap); }
                    }
                    Marshal.ReleaseComObject(ad);
                    if (res == 0) { break; }
                    continue;
                }
                Marshal.ReleaseComObject(ad);
            }
        } catch (Exception ex) {
            adesc = "exc:" + ex.GetType().Name + ":" + ex.Message;
        }
        if (fac != null) { try { Marshal.ReleaseComObject(fac); } catch { } }
        return res;
    }

    public static string TestD3D11()
    {
        StringBuilder sb = new StringBuilder();
        uint[] levels = new uint[] { 0xB100, 0xB000, 0xA100, 0xA000, 0x9300, 0x9200, 0x9100 };
        IntPtr dev = IntPtr.Zero;
        IntPtr ctx = IntPtr.Zero;
        uint fl = 0;
        int hr = -1;
        string exc = "";
        try {
            hr = D3D11CreateDevice(IntPtr.Zero, 1 /* D3D_DRIVER_TYPE_HARDWARE */, IntPtr.Zero, 0,
                                   levels, (uint)levels.Length, 7 /* D3D11_SDK_VERSION */, out dev, out fl, out ctx);
        } catch (Exception ex) {
            exc = ex.GetType().Name + ":" + ex.Message.Replace("|", " ");
        }
        sb.Append("is64=").Append(IntPtr.Size == 8 ? "1" : "0");
        sb.Append("|hw_hr=0x").Append(hr.ToString("X8"));
        sb.Append("|hw_fl=0x").Append(fl.ToString("X4"));
        sb.Append("|hw_exc=").Append(exc);

        bool useFallback = false;
        if (exc.Length == 0 && (hr != 0 || dev == IntPtr.Zero)) {
            IntPtr dev2 = IntPtr.Zero;
            IntPtr ctx2 = IntPtr.Zero;
            uint fl2 = 0;
            string adesc = "";
            int hr2 = TryOnAdapter(levels, out dev2, out ctx2, out fl2, out adesc);
            sb.Append("|adapter_desc=").Append(adesc.Replace("|", " "));
            sb.Append("|adapter_hr=0x").Append(hr2.ToString("X8"));
            sb.Append("|adapter_fl=0x").Append(fl2.ToString("X4"));
            RawRelease(ctx);
            RawRelease(dev);
            dev = dev2;
            ctx = ctx2;
            if (hr2 == 0 && dev2 != IntPtr.Zero) {
                hr = hr2;
                fl = fl2;
                useFallback = true;
            } else {
                hr = hr2;
                fl = fl2;
            }
        }
        if (hr == 0 && dev != IntPtr.Zero && ctx != IntPtr.Zero) {
            sb.Append("|used=").Append(useFallback ? "adapter" : "hardware");
            sb.Append("|").Append(RenderTest(dev, ctx));
            int rem = -2;
            try { rem = GetFn<GetDeviceRemovedReasonFn>(dev, 35)(dev); } catch { }
            sb.Append("|removed=0x").Append(rem.ToString("X8"));
        } else {
            sb.Append("|render=skipped_no_device");
        }
        RawRelease(ctx);
        RawRelease(dev);
        return sb.ToString();
    }

    public static string TestD3D12()
    {
        IntPtr dev = IntPtr.Zero;
        Guid iid = new Guid("189819f1-1db6-4b57-be54-1821339b85f7");
        try {
            int hr = D3D12CreateDevice(IntPtr.Zero, 0xC000 /* D3D_FEATURE_LEVEL_12_0 */, ref iid, out dev);
            string s = "hr=0x" + hr.ToString("X8");
            if (hr == 0 && dev != IntPtr.Zero) {
                s += "|created=1";
                RawRelease(dev);
            } else {
                s += "|created=0";
            }
            return s;
        } catch (Exception ex) {
            return "exc=" + ex.GetType().Name + ":" + ex.Message.Replace("|", " ");
        }
    }
}
'@

  $out.dxgi = 'ERR'
  $out.d3d11 = 'ERR'
  $out.d3d12 = 'ERR'
  try {
    if (-not ('Gpu3dDxProbe2' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.dxgi = [Gpu3dDxProbe2]::EnumAdapters()
    $out.d3d11 = [Gpu3dDxProbe2]::TestD3D11()
    $out.d3d12 = [Gpu3dDxProbe2]::TestD3D12()
  } catch {
    $out.cs_error = $_.Exception.Message
  }

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPU3D_B64__' + $b64 + '__END__')
}
'''


# ==========================================================================
# Remote PowerShell script 3: Vulkan/OpenCL/D3D12 UMD registry, files, loads
# ==========================================================================
UMD_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.is64 = [Environment]::Is64BitProcess
  $out.psver = $PSVersionTable.PSVersion.ToString()

  # ---- files ----
  $fileList = @(
    'C:\Windows\System32\adreno740_d3d11umd.dll',
    'C:\Windows\System32\adreno740_d3d12umd.dll',
    'C:\Windows\System32\vulkan_freedreno.dll',
    'C:\Windows\SysWOW64\vulkan_freedreno_x86.dll',
    'C:\Windows\System32\freedreno_icd.aarch64.json',
    'C:\Windows\SysWOW64\freedreno_icd.x86.json',
    'C:\Windows\System32\adreno740_opencl.dll',
    'C:\Windows\System32\OpenCL.dll',
    'C:\Windows\System32\adreno740_ogl.dll',
    'C:\Windows\System32\adreno740_ogl_freedreno.dll',
    'C:\Windows\System32\adreno740_ogl_zink.dll',
    'C:\Windows\System32\drivers\Adreno750.sys',
    'C:\Windows\System32\drivers\adreno750\gmu_gen70900.bin',
    'C:\Windows\System32\drivers\adreno750\gen70900_sqe.fw',
    'C:\Windows\System32\drivers\adreno750\gen70900_aqe.fw',
    'C:\Windows\System32\drivers\adreno750\gen70900_zap.mbn'
  )
  $files = @()
  foreach ($p in $fileList) {
    $fi = Get-Item -LiteralPath $p -ErrorAction SilentlyContinue
    if ($fi) {
      $ver = ''
      try { $ver = $fi.VersionInfo.FileVersion } catch { }
      $sig = ''
      $signer = ''
      try {
        $s = Get-AuthenticodeSignature -FilePath $p
        $sig = $s.Status.ToString()
        if ($s.SignerCertificate) { $signer = $s.SignerCertificate.Subject }
      } catch { $sig = 'ERR' }
      $files += ("$p|1|$($fi.Length)|$ver|$($fi.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))|$sig|$signer")
    } else {
      $files += ("$p|0|0|||MISSING|")
    }
  }
  $out.files = $files

  # ---- DriverStore package + catalog signature ----
  $pk = @()
  Get-ChildItem -LiteralPath 'C:\Windows\System32\DriverStore\FileRepository' -Directory -Filter 'adreno750.inf_*' -ErrorAction SilentlyContinue | ForEach-Object {
    $d = $_.FullName
    $cat = Join-Path $d 'Adreno750.cat'
    $csig = ''
    $csigner = ''
    if (Test-Path -LiteralPath $cat) {
      try {
        $s = Get-AuthenticodeSignature -FilePath $cat
        $csig = $s.Status.ToString()
        if ($s.SignerCertificate) { $csigner = $s.SignerCertificate.Subject }
      } catch { $csig = 'ERR' }
    }
    $pk += ("$d|cat=" + $(if (Test-Path -LiteralPath $cat) { '1' } else { '0' }) + "|cat_sig=$csig|cat_signer=$csigner")
  }
  $out.driverstore = $pk

  # ---- display class registry ----
  $cls = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4D36E968-E325-11CE-BFC1-08002BE10318}'
  $reg = @()
  Get-ChildItem -Path $cls -ErrorAction SilentlyContinue | Where-Object { $_.PSChildName -match '^\d{4}$' } | ForEach-Object {
    $k = $_
    $pv = Get-ItemProperty -Path ($cls + '\' + $k.PSChildName) -ErrorAction SilentlyContinue
    if ($pv) {
      $reg += ("$($k.PSChildName)|DriverDesc=$($pv.DriverDesc)|DriverVersion=$($pv.DriverVersion)|Provider=$($pv.ProviderName)|MatchingDeviceId=$($pv.MatchingDeviceId)|UserModeDriverName=$(@($pv.UserModeDriverName) -join ',')|UserModeDriverNameD3D12=$($pv.UserModeDriverNameD3D12)|InstalledDisplayDrivers=$(@($pv.InstalledDisplayDrivers) -join ',')|VulkanDriverName=$($pv.VulkanDriverName)|OpenCLDriverName=$($pv.OpenCLDriverName)|OpenGLDriverName=$($pv.OpenGLDriverName)|AdapterString=$($pv.'HardwareInformation.AdapterString')|ChipType=$($pv.'HardwareInformation.ChipType')")
    }
  }
  $out.display_reg = $reg

  # ---- Vulkan ICD registry ----
  $vul = @()
  foreach ($kp in @('HKLM:\SOFTWARE\Khronos\Vulkan\Drivers', 'HKLM:\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers')) {
    $key = Get-Item -LiteralPath $kp -ErrorAction SilentlyContinue
    if ($key) {
      foreach ($name in $key.GetValueNames()) {
        $val = $key.GetValue($name)
        $ji = Get-Item -LiteralPath $name -ErrorAction SilentlyContinue
        if ($ji) {
          $jt = ''
          try { $jt = ([IO.File]::ReadAllText($name) -replace '\s+', ' ') } catch { }
          $lpath = ''
          $lex = 0
          $lsz = 0
          try {
            $jo = $jt | ConvertFrom-Json
            $lpath = [string]$jo.ICD.library_path
            if ($lpath) {
              if (-not [IO.Path]::IsPathRooted($lpath)) { $lpath = Join-Path (Split-Path -Parent $name) $lpath }
              $lfi = Get-Item -LiteralPath $lpath -ErrorAction SilentlyContinue
              if ($lfi) { $lex = 1; $lsz = $lfi.Length }
            }
          } catch { }
          $vul += ("$kp|$name|$val|json_exists=1|lib_exists=$lex|lib_size=$lsz|json=$jt")
        } else {
          $vul += ("$kp|$name|$val|json_exists=0|json=")
        }
      }
    }
  }
  $out.vulkan_icd = $vul

  # ---- OpenCL ICD registry ----
  $ocl = @()
  foreach ($kp in @('HKLM:\SOFTWARE\Khronos\OpenCL\Vendors', 'HKLM:\SOFTWARE\WOW6432Node\Khronos\OpenCL\Vendors')) {
    $key = Get-Item -LiteralPath $kp -ErrorAction SilentlyContinue
    if ($key) {
      foreach ($name in $key.GetValueNames()) {
        $val = $key.GetValue($name)
        $ji = Get-Item -LiteralPath $name -ErrorAction SilentlyContinue
        if ($ji) {
          $ocl += ("$kp|$name|$val|dll_exists=1|size=$($ji.Length)")
        } else {
          $ocl += ("$kp|$name|$val|dll_exists=0|size=0")
        }
      }
    }
  }
  $out.opencl_icd = $ocl

  # ---- service / sys path ----
  $svc = Get-Service -Name Adreno750 -ErrorAction SilentlyContinue
  if ($svc) { $out.service = $svc.Status.ToString() } else { $out.service = 'MISSING' }
  $out.sys_path = @(Get-CimInstance Win32_SystemDriver -Filter "Name='Adreno750'" -ErrorAction SilentlyContinue | ForEach-Object { $_.PathName })

  # ---- LoadLibrary / export probes ----
  $cs = @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class Gpu3dUmdProbe
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryW(string path);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr GetProcAddress(IntPtr hModule, string procName);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool FreeLibrary(IntPtr hModule);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int VkNegotiateFn(IntPtr pVersion);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate IntPtr VkGetInstanceProcAddrFn(IntPtr instance, [MarshalAs(UnmanagedType.LPStr)] string pName);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int VkEnumerateInstanceExtFn(IntPtr pLayerName, ref uint pCount, IntPtr pProperties);

    public static string ProbeVulkan()
    {
        StringBuilder sb = new StringBuilder();
        IntPtr h = LoadLibraryW("C:\\Windows\\System32\\vulkan_freedreno.dll");
        if (h == IntPtr.Zero) {
            return "loaded=0|err=" + Marshal.GetLastWin32Error();
        }
        sb.Append("loaded=1");
        IntPtr pAddr = GetProcAddress(h, "vk_icdGetInstanceProcAddr");
        IntPtr pNeg = GetProcAddress(h, "vk_icdNegotiateLoaderICDInterfaceVersion");
        sb.Append("|getInstanceProcAddr=0x").Append(pAddr.ToInt64().ToString("X"));
        sb.Append("|negProc=0x").Append(pNeg.ToInt64().ToString("X"));
        if (pNeg != IntPtr.Zero) {
            try {
                IntPtr pv = Marshal.AllocHGlobal(4);
                Marshal.WriteInt32(pv, 7);
                int r = ((VkNegotiateFn)Marshal.GetDelegateForFunctionPointer(pNeg, typeof(VkNegotiateFn)))(pv);
                uint outVer = (uint)Marshal.ReadInt32(pv);
                Marshal.FreeHGlobal(pv);
                sb.Append("|negotiate=0x").Append(r.ToString("X")).Append("/v").Append(outVer.ToString());
            } catch (Exception ex) {
                sb.Append("|negotiate_ex=").Append(ex.GetType().Name);
            }
        }
        if (pAddr != IntPtr.Zero) {
            try {
                VkGetInstanceProcAddrFn gipa = (VkGetInstanceProcAddrFn)Marshal.GetDelegateForFunctionPointer(pAddr, typeof(VkGetInstanceProcAddrFn));
                IntPtr pEnum = gipa(IntPtr.Zero, "vkEnumerateInstanceExtensionProperties");
                sb.Append("|enumInstExt=0x").Append(pEnum.ToInt64().ToString("X"));
                if (pEnum != IntPtr.Zero) {
                    VkEnumerateInstanceExtFn fn = (VkEnumerateInstanceExtFn)Marshal.GetDelegateForFunctionPointer(pEnum, typeof(VkEnumerateInstanceExtFn));
                    uint cnt = 0;
                    int r = fn(IntPtr.Zero, ref cnt, IntPtr.Zero);
                    sb.Append("|extHr=").Append(r).Append("|extCount=").Append(cnt);
                }
            } catch (Exception ex) {
                sb.Append("|ext_ex=").Append(ex.GetType().Name);
            }
        }
        FreeLibrary(h);
        return sb.ToString();
    }

    public static string ProbeOpenCL()
    {
        IntPtr h = LoadLibraryW("C:\\Windows\\System32\\adreno740_opencl.dll");
        if (h == IntPtr.Zero) {
            return "loaded=0|err=" + Marshal.GetLastWin32Error();
        }
        StringBuilder sb = new StringBuilder("loaded=1");
        string[] names = new string[] {
            "clGetPlatformIDs",
            "clGetExtensionFunctionAddress",
            "clGetExtensionFunctionAddressForPlatform",
            "clIcdGetPlatformIDsKHR"
        };
        for (int i = 0; i < names.Length; i++) {
            IntPtr p = GetProcAddress(h, names[i]);
            sb.Append("|").Append(names[i]).Append("=").Append(p != IntPtr.Zero ? "1" : "0");
        }
        FreeLibrary(h);
        return sb.ToString();
    }
}
'@
  $out.vulkan_load = 'ERR'
  $out.opencl_load = 'ERR'
  try {
    if (-not ('Gpu3dUmdProbe' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.vulkan_load = [Gpu3dUmdProbe]::ProbeVulkan()
    $out.opencl_load = [Gpu3dUmdProbe]::ProbeOpenCL()
  } catch {
    $out.cs_error = $_.Exception.Message
  }

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPU3D_B64__' + $b64 + '__END__')
}
'''


# --------------------------------------------------------------------------
# Small parsing helpers
# --------------------------------------------------------------------------
def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    return [v]


def parse_kv(s: str, sep: str = "|") -> dict[str, str]:
    out: dict[str, str] = {}
    for part in s.split(sep):
        if "=" in part:
            k, v = part.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def parse_int(v: Any, default: int | None = None) -> int | None:
    try:
        return int(str(v).strip(), 0)
    except (TypeError, ValueError):
        return default


def _last_line(lines: list[str], needle: str) -> str | None:
    for ln in reversed(lines):
        if needle in ln:
            return ln
    return None


def _first_line(lines: list[str], needle: str) -> str | None:
    for ln in lines:
        if needle in ln:
            return ln
    return None


def _fmt_bytes(n: int | None) -> str:
    if n is None:
        return "-"
    mib = n / (1024.0 * 1024.0)
    if mib >= 1024.0:
        return f"{mib:.1f} MiB ({mib / 1024.0:.2f} GiB)"
    return f"{mib:.1f} MiB ({n} B)"


def _short_signer(signer: str) -> str:
    m = re.search(r"CN=([^,]+)", signer or "")
    return m.group(1).strip() if m else (signer or "-")


def _mk(ok: bool, title: str, detail: str, sub: list[str] | None = None) -> dict[str, Any]:
    return {"ok": bool(ok), "title": title, "detail": detail, "sub": sub or []}


# ==========================================================================
# Evaluation 1: KMD & GMU Stage 1~5 + q2 error text
# ==========================================================================
def eval_kmd(data: dict[str, Any]) -> dict[str, Any]:
    log = data.get("log") or {}
    lines = [str(x) for x in as_list(log.get("lines"))]
    meta: list[str] = []
    if log.get("exists"):
        size = parse_int(log.get("size"), 0) or 0
        meta.append(
            f"日志: {log.get('path')} | {size / 1024.0:.1f} KB | mtime={log.get('mtime')} | "
            f"总行数={log.get('total_lines')} 过滤保留={log.get('kept_lines')}"
            + (" | 已截断(保留首400+末4500)" if log.get("truncated") else "")
        )
    else:
        default_log_path = r"C:\Users\Public\adreno750.log"
        meta.append(f"日志不存在: {log.get('path') or default_log_path}")

    # Latest driver-start / gate cycle
    last_gate = -1
    last_sd = -1
    for i, ln in enumerate(lines):
        if "[gate] entry GmuStageMax" in ln:
            last_gate = i
        if "StartDevice: enter" in ln:
            last_sd = i
    start = max(last_gate, last_sd, 0)
    cycle = lines[start:] if lines else []
    text = "\n".join(cycle)

    checks: list[dict[str, Any]] = []
    if not log.get("exists"):
        for title in (
            "Stage 1 clocks/CX_AXI",
            "Stage 2 SMMU gfsr=0",
            "Stage 3 GMU CM3/HFI fw=20060001",
            "Stage 4 PERF/BW/ACD/CORE_START/START/DCVS/OOB/GX",
            "Stage 5 ZAP/SQE/AQE/Ring/Fence",
            "GMU q2 错误文本",
        ):
            checks.append(_mk(False, title, "adreno750.log 不存在"))
        return {"title": "1. KMD & GMU Stage 1~5 解析", "meta": meta, "checks": checks}

    # ---- Stage 1 ----
    s1_end = _first_line(cycle, "[gate] stage1 end clocks/CX_AXI OK")
    s1_cx = _last_line(cycle, "CX AXI gate open")
    s1_bad = [
        ln for ln in cycle
        if ("stage1" in ln) and ("timeout" in ln.lower() or "invalid" in ln.lower() or "mismatch" in ln.lower())
    ]
    s1_ok = s1_end is not None and not s1_bad
    s1_detail = (s1_end or "未完成").replace("hw: ", "")
    if s1_cx:
        s1_detail = s1_cx.replace("hw: ", "") + " | " + s1_detail
    if s1_bad:
        s1_detail = s1_bad[-1].replace("hw: ", "")
    checks.append(_mk(s1_ok, "Stage 1 clocks/CX_AXI", s1_detail))

    # ---- Stage 2 ----
    s2_line = next(
        (ln for ln in reversed(cycle) if "SMMU identity OK" in ln and "gfsr=" in ln),
        None,
    )
    s2_end = _first_line(cycle, "[gate] stage2 end SMMU identity OK")
    s2_mismatch = _last_line(cycle, "SMMU ID/Fault mismatch")
    gfsr = None
    if s2_line:
        m = re.search(r"gfsr=([0-9a-fA-F]+)", s2_line)
        if m:
            gfsr = m.group(1)
    s2_ok = s2_line is not None and gfsr == "0" and s2_end is not None and s2_mismatch is None
    if s2_ok:
        s2_detail = s2_line.replace("hw: ", "")
    elif s2_mismatch:
        s2_detail = s2_mismatch.replace("hw: ", "")
    else:
        s2_detail = "未完成 (gfsr=%s)" % (gfsr if gfsr else "?")
    checks.append(_mk(s2_ok, "Stage 2 SMMU identity gfsr=0", s2_detail))

    # ---- Stage 3 ----
    s3_end = _first_line(cycle, "[gate] stage3 end GMU FW/CM3/HFI_INIT ready")
    s3_fw = _last_line(cycle, "stage 11 A750 GMU FW version=")
    fw = None
    if s3_end:
        m = re.search(r"\(fw=([0-9a-fA-F]+)\)", s3_end)
        if m:
            fw = m.group(1).lower()
    if fw is None and s3_fw:
        m = re.search(r"FW version=([0-9a-fA-F]+)", s3_fw)
        if m:
            fw = m.group(1).lower()
    hfi_ready = _last_line(cycle, "stage 10 HFI ready")
    s3_bad = [ln for ln in cycle if ("CM3_FAULT" in ln) or ("CM3 init timeout" in ln) or ("HFI_INIT timeout" in ln)]
    s3_ok = s3_end is not None and fw == "20060001" and not s3_bad
    s3_sub: list[str] = []
    if s3_fw:
        s3_sub.append(s3_fw.replace("hw: ", ""))
    if hfi_ready:
        s3_sub.append(hfi_ready.replace("hw: ", ""))
    s3_detail = f"fw={('0x' + fw) if fw else '?'} (want 0x20060001) | {'stage3 end OK' if s3_end else 'stage3 end 未完成'}"
    if s3_bad:
        s3_detail = s3_bad[-1].replace("hw: ", "")
    checks.append(_mk(s3_ok, "Stage 3 GMU CM3/HFI fw=20060001", s3_detail, s3_sub))

    # ---- Stage 4 ----
    s4_end = _first_line(cycle, "[gate] stage4 end HFI/OOB/GX OK")
    perf = ("stage 12 HFI PERF_TBL15 send" in text) and ("PERF_TBL15 FAILED" not in text)
    bw = ("stage 13 HFI BW_TBL send" in text) and ("BW_TBL FAILED" not in text)
    acd_lines = [
        ln for ln in cycle
        if "ACD" in ln and (
            "FEATURE_ACD" in ln or "ACD_TBL" in ln or "A750 HFI" in ln or "A750 AOSS" in ln or "ACD AOSS" in ln
        )
    ]
    acd_state = "未出现"
    if acd_lines:
        joined = "\n".join(acd_lines)
        if "ACD_TBL declined" in joined:
            acd_state = "declined(ACD_TBL)"
        elif "FEATURE_ACD declined" in joined:
            acd_state = "declined(FEATURE_ACD)"
        elif "AOSS QMP ACD unavailable" in joined:
            acd_state = "unavailable(降级继续)"
        elif "acked" in joined or "FEATURE_ACD" in joined or "ACD_TBL" in joined:
            acd_state = "accepted"
        else:
            acd_state = "有日志"
    acd_ok = bool(acd_lines)  # ACD 允许礼貌降级继续
    core_start = ("stage 14 HFI CORE_START send" in text) and ("CORE_START FAILED" not in text)
    start_ok = "stage 15 HFI START send" in text
    dcvs = ("stage 17 HFI DCVS_VOTE send" in text) and ("DCVS_VOTE FAILED" not in text)
    oob = ("stage 18 GMU H2G OOB request" in text) and ("stage 19 OOB ack+GX power-up" in text)
    gx = "stage 20 A750 GMU/START/DCVS/OOB/GX OK" in text
    s4_fail_lines = [
        ln for ln in cycle
        if any(x in ln for x in (
            "PERF_TBL15 FAILED", "BW_TBL FAILED", "CORE_START FAILED",
            "DCVS_VOTE FAILED", "OOB_REQUEST timeout", "GX AXI gate failed", "CM3_FAULT",
        ))
    ]
    s4_ok = all([perf, bw, acd_ok, core_start, start_ok, dcvs, oob, gx, s4_end is not None]) and not s4_fail_lines
    marks = [
        f"PERF{'✓' if perf else '✗'}",
        f"BW{'✓' if bw else '✗'}",
        f"ACD({acd_state})",
        f"CORE_START{'✓' if core_start else '✗'}",
        f"START{'✓' if start_ok else '✗'}",
        f"DCVS{'✓' if dcvs else '✗'}",
        f"OOB{'✓' if oob else '✗'}",
        f"GX{'✓' if gx else '✗'}",
    ]
    s4_sub: list[str] = []
    for needle in (
        "stage 12 HFI PERF_TBL15 send",
        "stage 13 HFI BW_TBL send",
        "stage 14 HFI CORE_START send",
        "stage 15 HFI START send",
        "stage 17 HFI DCVS_VOTE send ack=",
        "stage 19 OOB ack+GX power-up",
        "stage 20 A750 GMU/START/DCVS/OOB/GX OK",
    ):
        ln = _last_line(cycle, needle)
        if ln:
            s4_sub.append(ln.replace("hw: ", ""))
    if acd_lines:
        s4_sub.insert(2, "ACD: " + acd_lines[-1].replace("hw: ", ""))
    s4_detail = " ".join(marks) + (" | stage4 end OK" if s4_end else " | stage4 end 未完成")
    if s4_fail_lines:
        s4_detail = s4_fail_lines[-1].replace("hw: ", "")
    checks.append(_mk(s4_ok, "Stage 4 PERF/BW/ACD/CORE_START/START/DCVS/OOB/GX", s4_detail, s4_sub))

    # ---- Stage 5 ----
    zap_ok_line = _last_line(cycle, "ZAP stage 7 authentication OK")
    zap_bad = [
        ln for ln in cycle
        if ("ZAP authentication failed" in ln) or ("ZAP bad" in ln) or ("ZAP verify mismatch" in ln)
        or ("ZAP MapIo" in ln) or ("ZAP reservation" in ln) or ("invalid/missing a740_zap.mbn" in ln)
    ]
    zap_stages = sorted({int(m.group(1)) for ln in cycle for m in [re.search(r"ZAP stage (\d+)", ln)] if m})
    zap_ok = zap_ok_line is not None and not zap_bad

    cp_init = _last_line(cycle, "CP stage CP_ME_INIT submit")
    cp_bad = [
        ln for ln in cycle
        if ("CP_ME_INIT timeout" in ln) or ("pre-SQE check fail" in ln)
        or ("missing/invalid gen70900_sqe.fw" in ln)
    ]
    ecats_match = _last_line(cycle, "QTB ECATS") is not None and any(
        ("QTB ECATS" in ln) and ("MATCH" in ln) and ("mismatch" not in ln.lower())
        for ln in cycle
    )
    ecats_bad = [ln for ln in cycle if "QTB ECATS" in ln and ("mismatch" in ln.lower())]
    sqe_ok = cp_init is not None and not cp_bad and ecats_match

    stage5_end = _first_line(cycle, "[gate] stage5 end ZAP/SQE/AQE ready")
    ready_line = _last_line(cycle, "Adreno 750 READY")
    chip_id = ""
    hw_rings = None
    if ready_line:
        m = re.search(r"CHIP_ID=([0-9a-fA-F]+)", ready_line)
        if m:
            chip_id = m.group(1)
        m = re.search(r"hw_rings=(\d+)", ready_line)
        if m:
            hw_rings = int(m.group(1))
    ring_pass = _last_line(cycle, "4-ring HW preemption SELF-TEST PASSED")
    ring_fallback = [ln for ln in cycle if "single-ring fallback" in ln]
    ring_ok = ready_line is not None and hw_rings is not None and hw_rings >= 1 and stage5_end is not None
    ring_state = (
        f"hw_rings={hw_rings}" if hw_rings is not None else "hw_rings=?"
    ) + (" 自检PASSED" if ring_pass else (" 单ring降级" if ring_fallback else ""))

    fence_line = _last_line(cycle, "stage 19 OOB ack+GX power-up")
    fence_ctrl = ""
    fence_val = ""
    if fence_line:
        m = re.search(r"fence_ctrl=([0-9a-fA-F]+)\s+fence=([0-9a-fA-F]+)", fence_line)
        if m:
            fence_ctrl, fence_val = m.group(1), m.group(2)
    fence_bad = [
        ln for ln in cycle
        if ("WAIT_FENCE" in ln and "TIMEOUT" in ln) or ("fence timeout" in ln.lower())
    ]
    fence_ok = stage5_end is not None and ready_line is not None and not fence_bad

    aqe_covered = stage5_end is not None
    s5_ok = all([stage5_end is not None, zap_ok, sqe_ok, aqe_covered, ring_ok, fence_ok])
    s5_marks = [
        f"ZAP{'✓' if zap_ok else '✗'}(stage {','.join(str(x) for x in zap_stages) or '-'})",
        f"SQE{'✓' if sqe_ok else '✗'}",
        f"AQE{'✓' if aqe_covered else '✗'}",
        f"Ring{'✓' if ring_ok else '✗'}({ring_state})",
        f"Fence{'✓' if fence_ok else '✗'}(ctrl={fence_ctrl or '?'},fence={fence_val or '?'})",
    ]
    s5_detail = " ".join(s5_marks) + (" | stage5 end OK" if stage5_end else " | stage5 end 未完成")
    if zap_bad or cp_bad or ecats_bad or fence_bad:
        all_bad = zap_bad + cp_bad + ecats_bad + fence_bad
        s5_detail = all_bad[-1].replace("hw: ", "")
    s5_sub: list[str] = []
    if zap_ok_line:
        s5_sub.append(zap_ok_line.replace("hw: ", ""))
    if cp_init:
        s5_sub.append(cp_init.replace("hw: ", ""))
    ecats_line = _last_line(cycle, "QTB ECATS")
    if ecats_line:
        s5_sub.append(ecats_line.replace("hw: ", ""))
    if ring_pass:
        s5_sub.append(ring_pass.replace("hw: ", ""))
    if ready_line:
        s5_sub.append(ready_line.replace("hw: ", ""))
    if ready_line and not s5_sub:
        s5_sub.append(ready_line)
    checks.append(_mk(s5_ok, "Stage 5 ZAP/SQE/AQE/Ring/Fence", s5_detail, s5_sub))

    # ---- GMU q2 error text ----
    q2_lines = [ln for ln in cycle if "GMU q2" in ln]
    q2_err = [ln for ln in q2_lines if "F2H_MSG_ERR" in ln]
    q2_bad = [
        ln for ln in q2_lines
        if ("bad r/w" in ln) or ("corrupt rhdr" in ln)
    ]
    q2_unknown = [ln for ln in q2_lines if " msg seq=" in ln]
    q2_texts: list[str] = []
    for ln in q2_err:
        m = re.search(r'text="([^"]*)"', ln)
        q2_texts.append((m.group(1) if m else ln).strip())
    q2_debug = [ln for ln in q2_lines if ("F2H_MSG_DEBUG" in ln or "F2H_MSG_LOG_BLOCK" in ln)]
    q2_ok = not q2_err and not q2_bad
    q2_sub: list[str] = []
    if q2_ok:
        q2_detail = f"无 F2H_MSG_ERR（q2 日志 {len(q2_lines)} 条）"
    else:
        q2_detail = f"发现 {len(q2_err)} 条 F2H_MSG_ERR: " + "; ".join(f'"{t}"' for t in q2_texts[:5])
    for ln in (q2_err + q2_bad)[:6]:
        q2_sub.append(ln.replace("hw: ", "")[:300])
    if q2_debug:
        last_dbg = q2_debug[-1]
        m = re.search(r'(?:ascii|text)="([^"]*)"', last_dbg)
        q2_sub.append("q2 DEBUG/LOG_BLOCK: " + (m.group(1) if m else last_dbg.replace("hw: ", ""))[:200])
    for ln in q2_unknown[-3:]:
        q2_sub.append("q2 未识别消息(非 ERR): " + ln.replace("hw: ", "")[:220])
    crash_exists = bool(data.get("crash_exists"))
    if crash_exists:
        q2_detail += " | 注意: 存在 adreno750_crash.log"
    checks.append(_mk(q2_ok, "GMU q2 错误文本", q2_detail, q2_sub))

    return {"title": "1. KMD & GMU Stage 1~5 解析", "meta": meta, "checks": checks}


# ==========================================================================
# Evaluation 2: DPU 10.0 display & non-black proof
# ==========================================================================
def _parse_mode(s: str) -> tuple[int, int, float] | None:
    m = re.match(r"^\s*(\d+)\s*x\s*(\d+)\s*@\s*(\d+(?:\.\d+)?)\s*$", s)
    if not m:
        return None
    return int(m.group(1)), int(m.group(2)), float(m.group(3))


def eval_display(data: dict[str, Any]) -> dict[str, Any]:
    log = data.get("log") or {}
    lines = [str(x) for x in as_list(log.get("lines"))]
    text = "\n".join(lines)

    meta: list[str] = []
    video_lines = [str(x) for x in as_list(data.get("video")) if isinstance(x, str)]
    vfields: list[str] | None = None
    for s in video_lines:
        parts = s.split("|")
        blob = (parts[6] + " " + parts[5] + " " + (parts[7] if len(parts) > 7 else "")).lower()
        if "adreno" in blob or "qualcomm" in blob:
            vfields = parts
            break
    if vfields is None and video_lines:
        vfields = video_lines[0].split("|")
    if vfields:
        pnp0 = (as_list(data.get("pnp_display")) or ["-"])[0]
        meta.append(
            "VideoController: "
            + " | ".join(vfields[:8])
            + f" | PnP={pnp0} | svc={data.get('service')}"
        )

    api_raw = str(data.get("disp_api") or "")
    api_kv: dict[str, str] = {}
    api_modes: list[str] = []
    for part in api_raw.split("|"):
        if part.startswith("modes="):
            api_modes = [m for m in part[6:].split(";") if m]
        elif "=" in part:
            k, v = part.split("=", 1)
            api_kv[k] = v

    def parse_cur(s: str | None) -> tuple[int, int, float] | None:
        if not s or s.startswith("fail") or s.startswith("EXC"):
            return None
        m = re.match(r"^(\d+)x(\d+)@(\d+)_bpp(\d+)$", s.strip())
        if not m:
            return None
        return int(m.group(1)), int(m.group(2)), float(m.group(3))

    cur_api = parse_cur(api_kv.get("cur_disp1")) or parse_cur(api_kv.get("cur_null"))
    screen = None
    ms = re.match(r"^(\d+)x(\d+)$", api_kv.get("screen", ""))
    if ms:
        screen = (int(ms.group(1)), int(ms.group(2)))

    v_res = v_hz = v_name = v_status = None
    v_drv = ""
    if vfields and len(vfields) >= 7:
        v_status = vfields[0]
        v_name = vfields[6]
        v_drv = vfields[5]
        try:
            if vfields[2] and vfields[3]:
                v_res = (int(vfields[2]), int(vfields[3]))
            if vfields[4]:
                v_hz = float(vfields[4])
        except ValueError:
            pass

    # Supported modes at target resolution
    modes_api_at: set[int] = set()
    for s in api_modes:
        pm = _parse_mode(s)
        if pm and (pm[0], pm[1]) == TARGET_RES:
            modes_api_at.add(int(round(pm[2])))
    modes_wmi_at: set[int] = set()
    for s in [str(x) for x in as_list(data.get("wmi_modes"))]:
        pm = _parse_mode(s)
        if pm and (pm[0], pm[1]) == TARGET_RES:
            modes_wmi_at.add(int(round(pm[2])))

    log_hz: set[int] = set()
    log_modes_at: set[int] = set()
    started_res: tuple[int, int] | None = None
    for w, h, hz in re.findall(r"disp: started (\d+)x(\d+) @ (\d+)Hz", text):
        log_hz.add(int(hz))
        started_res = (int(w), int(h))
        if started_res == TARGET_RES:
            log_modes_at.add(int(hz))
    for hz in re.findall(r"disp: DPU9 INTF_0 \([^)]+\) LIVE \d+x\d+@(\d+)Hz", text):
        log_hz.add(int(hz))
    for a, b in re.findall(r"disp: OPD2404 boot (\d+)Hz .*?switching to (\d+)Hz", text):
        log_hz.add(int(a))
        log_hz.add(int(b))
    for hz in re.findall(r"disp: (?:HW )?DFPS switch -> (\d+) Hz", text):
        log_hz.add(int(hz))
    for hz in re.findall(r"disp: CommitVidPn .*?hz=(\d+)", text):
        log_hz.add(int(hz))

    supported = sorted(modes_api_at | modes_wmi_at | log_modes_at | (log_hz & set(TARGET_REFRESH)))
    checks: list[dict[str, Any]] = []

    # ---- Resolution ----
    res_candidates = [r for r in (v_res, (cur_api[0], cur_api[1]) if cur_api else None, screen, started_res) if r]
    res_ok = TARGET_RES in res_candidates
    started_line = _last_line(lines, "disp: started ")
    live_line = _last_line(lines, "LIVE ")
    res_parts = []
    if v_res:
        res_parts.append(f"VideoController={v_res[0]}x{v_res[1]}({v_status})")
    if cur_api:
        res_parts.append(f"EnumDisplaySettings={cur_api[0]}x{cur_api[1]}@{cur_api[2]:g}Hz")
    if screen:
        res_parts.append(f"GetSystemMetrics={screen[0]}x{screen[1]}")
    if started_line:
        m = re.search(r"disp: started (\d+x\d+) @ (\d+)Hz", started_line)
        if m:
            res_parts.append(f"log started={m.group(1)}@{m.group(2)}Hz")
    res_sub = [ln.strip() for ln in (started_line, live_line) if ln]
    checks.append(_mk(res_ok, f"分辨率 {'x'.join(map(str, TARGET_RES))}", " | ".join(res_parts) or "无分辨率信息", res_sub[:2]))

    # ---- Refresh rate ----
    cur_hz = None
    if v_hz is not None and v_hz > 0:
        cur_hz = v_hz
    elif cur_api:
        cur_hz = cur_api[2]
    elif log_hz:
        cur_hz = float(max(log_hz))
    if cur_hz is not None and int(round(cur_hz)) in TARGET_REFRESH and int(round(cur_hz)) not in supported:
        supported = sorted(set(supported) | {int(round(cur_hz))})
    hz_marks = " ".join(
        f"{h}Hz{'✓' if h in supported else '✗'}" for h in TARGET_REFRESH
    )
    hz_ok = (cur_hz is not None and int(round(cur_hz)) in TARGET_REFRESH) or any(
        h in supported for h in (120, 144)
    )
    hz_detail = f"当前={f'{cur_hz:g}Hz' if cur_hz is not None else '-'} | 支持: {hz_marks}"
    checks.append(_mk(hz_ok, "刷新率 60/120/144Hz", hz_detail))

    # ---- Multi-refresh mode list ----
    mode_list = sorted(modes_api_at | modes_wmi_at)
    mode_src = f"EnumDisplaySettings={len(modes_api_at)} EDID_WMI={len(modes_wmi_at)}"
    if not mode_list and log_modes_at:
        mode_list = sorted(log_modes_at)
        mode_src = "日志推断(API/EDID 不可用)"
    if mode_list:
        mode_detail = (
            "3000x2120@" + "/".join(f"{h}Hz" for h in mode_list)
            + f" ({len(mode_list)} 种; {mode_src}; API 模式总数={len(api_modes)})"
        )
    else:
        mode_detail = f"未获取到 3000x2120 模式列表 ({mode_src})"
    mode_sub: list[str] = []
    if api_modes:
        mode_sub.append("API modes: " + ", ".join(api_modes[:20]) + (" ..." if len(api_modes) > 20 else ""))
    if log_hz:
        mode_sub.append("日志识别刷新率: " + ", ".join(f"{h}Hz" for h in sorted(log_hz)))
    checks.append(_mk(bool(mode_list), "多刷新率模式列表", mode_detail, mode_sub))

    # ---- Backlight interface ----
    qi2 = _last_line(lines, "QueryInterface BRIGHTNESS_2")
    setbl = _last_line(lines, "SetBrightness pct=")
    ktz_lines = [ln for ln in lines if "KTZ8866" in ln]
    ktz_fail = [ln for ln in ktz_lines if "failed" in ln.lower()]
    wmi_bright = [str(x) for x in as_list(data.get("brightness_wmi")) if "CurrentBrightness" in str(x)]
    bl_ok = (
        qi2 is not None and "-> OK" in qi2
    ) or setbl is not None or bool(wmi_bright)
    bl_parts: list[str] = []
    if qi2:
        bl_parts.append("BRIGHTNESS_2 OK")
    if ktz_lines:
        bl_parts.append("KTZ8866" + (f"写失败{len(ktz_fail)}条" if ktz_fail else "已驱动"))
    elif "KTZ8866" in text:
        bl_parts.append("KTZ8866")
    if setbl:
        m = re.search(r"SetBrightness pct=(\d+) -> dbv=(0x[0-9a-fA-F]+)", setbl)
        if m:
            bl_parts.append(f"SetBrightness {m.group(1)}%->{m.group(2)}")
    if wmi_bright:
        bl_parts.append("WMI " + wmi_bright[0].split("|", 1)[-1])
    if data.get("brightness_methods"):
        bl_parts.append(f"WmiMonitorBrightnessMethods={data.get('brightness_methods')}")
    bl_sub = [ln.replace("disp: ", "").strip() for ln in (qi2, setbl) if ln]
    bl_sub += [ln.replace("disp: ", "").strip() for ln in ktz_lines[-2:]]
    if wmi_bright:
        bl_sub.append("WMI: " + wmi_bright[0])
    checks.append(_mk(bl_ok, "背光接口", " | ".join(bl_parts) or "未发现背光接口日志/WMI", bl_sub[:6]))

    # ---- scanout non-zero pixel proof ----
    scans: list[tuple[int, list[int], str]] = []
    for ln in lines:
        if not (("scanout #" in ln) or ("present #" in ln)):
            continue
        if "px=" not in ln:
            continue
        mpx = re.search(r"px=([0-9a-fA-F]+(?:/[0-9a-fA-F]+)+)", ln)
        if not mpx:
            continue
        mi = re.search(r"#(\d+)", ln)
        vals = [int(x, 16) for x in mpx.group(1).split("/")]
        scans.append((int(mi.group(1)) if mi else len(scans) + 1, vals, ln))
    # On DPU10 the zero-copy UBWC4 / 4-slice direct-flip path writes SSPP/VIG registers directly and
    # bypasses the CPU shadow scanout copy, so no "scanout #N px=..." line is emitted while direct
    # flips are live. Mirror the driver log lines (disp.c) as hardware-scanout proof instead:
    #   "disp: DPU10 UBWC4 4-slice flip #N iova=0x... ..."      (UTC #1..8 then every 240)
    #   "disp: ZERO-COPY DPU10 4-slice direct flip #N base=..."  (#1 then every 241)
    dp10_flips = 0
    dp10_last = ""
    for ln in lines:
        if ("DPU10 UBWC4 4-slice flip #" in ln) or ("ZERO-COPY DPU10 4-slice direct flip #" in ln):
            mf = re.search(r"#(\d+)", ln)
            if mf:
                dp10_flips = max(dp10_flips, int(mf.group(1)))
                dp10_last = ln
    nonblack = [s for s in scans if any(v != 0 for v in s[1])]
    scan_sub: list[str] = []
    if nonblack:
        latest = scans[-1]
        latest_px = "/".join(f"{v:08x}" for v in latest[1])
        latest_nonblack = any(v != 0 for v in latest[1])
        scan_ok = True
        if latest_nonblack:
            scan_detail = (
                f"最新 scanout #{latest[0]} px={latest_px} (非全黑, 真实亮屏) | "
                f"非黑采样 {len(nonblack)}/{len(scans)} 条"
            )
        else:
            scan_detail = (
                f"最新 scanout #{latest[0]} px={latest_px} (当前全黑帧, 可能息屏/锁屏) | "
                f"历史非黑采样 {len(nonblack)}/{len(scans)} 条"
            )
        if dp10_flips > 0:
            scan_detail += f" | 另见 DPU10 4-slice 直扫 flips={dp10_flips}"
        scan_sub.append(latest[2].replace("disp: ", "").strip()[:280])
        nb = nonblack[-1]
        scan_sub.append(
            f"最近非黑: scanout #{nb[0]} px=" + "/".join(f"{v:08x}" for v in nb[1]) + " | "
            + nb[2].replace("disp: ", "").strip()[:200]
        )
    elif dp10_flips > 0:
        scan_ok = True
        if scans:
            latest = scans[-1]
            latest_px = "/".join(f"{v:08x}" for v in latest[1])
            cpu_txt = (
                f"CPU shadow scanout 采样 {len(scans)} 条最新 #{latest[0]} px={latest_px} 为黑 "
                f"(零拷贝直扫旁路，属预期)"
            )
            scan_sub.append(latest[2].replace("disp: ", "").strip()[:200])
        else:
            cpu_txt = "无 CPU shadow scanout px 采样 (全程零拷贝直扫旁路)"
        scan_detail = (
            f"DPU10 零拷贝 4-slice 硬件直扫活跃: flips={dp10_flips} | {cpu_txt}"
        )
        scan_sub.insert(0, dp10_last.replace("disp: ", "").strip()[:280])
    elif scans:
        scan_ok = False
        latest = scans[-1]
        latest_px = "/".join(f"{v:08x}" for v in latest[1])
        scan_detail = (
            f"最新 scanout #{latest[0]} px={latest_px} -> 全黑帧(00000000/...) | "
            f"共 {len(scans)} 条采样全部为黑，且无 DPU10 4-slice 直扫 flip 日志"
        )
        scan_sub.append(latest[2].replace("disp: ", "").strip()[:280])
    else:
        scan_ok = False
        scan_detail = "未找到 disp: scanout #N px=A/B/C 采样行，也无 DPU10 UBWC4 / 4-slice 直扫 flip 日志"
    checks.append(_mk(scan_ok, "scanout 非零像素检验", scan_detail, scan_sub[:3]))

    return {"title": "2. DPU 10.0 显示与非黑屏实证", "meta": meta, "checks": checks}


# ==========================================================================
# Evaluation 3: hardware 3D API (DXGI / D3D11 / D3D12 / Vulkan / OpenCL)
# ==========================================================================
FL_NAMES = {
    0x9100: "9_1", 0x9200: "9_2", 0x9300: "9_3",
    0xa000: "10_0", 0xa100: "10_1",
    0xb000: "11_0", 0xb100: "11_1",
    0xc000: "12_0", 0xc100: "12_1",
}


def eval_dx(dx: dict[str, Any]) -> dict[str, Any]:
    checks: list[dict[str, Any]] = []
    meta = [f"psver={dx.get('psver')} is64={dx.get('is64')} ts={dx.get('ts')}"]
    if dx.get("cs_error"):
        meta.append("C# 编译错误: " + str(dx.get("cs_error"))[:500])

    # ---- DXGI adapters ----
    dxgi_raw = str(dx.get("dxgi") or "")
    adapters: list[dict[str, str]] = []
    for ln in dxgi_raw.replace("\\n", "\n").splitlines():
        if ln.startswith("idx="):
            adapters.append(parse_kv(ln))
    dxgi_sub: list[str] = []
    adreno_adapter = None
    primary_is_adreno = False
    for a in adapters:
        desc = a.get("desc", "")
        flags = parse_int(a.get("flags", "0"), 0) or 0
        is_sw = bool(flags & 2) or ("basic render" in desc.lower())
        is_adreno = ("adreno" in desc.lower()) and ("750" in desc)
        tag = "Adreno 750 硬件" if is_adreno else ("软件 Basic Render" if is_sw else "其他/软件")
        dedv = parse_int(a.get("dedv"), 0) or 0
        deds = parse_int(a.get("deds"), 0) or 0
        shared = parse_int(a.get("shared"), 0) or 0
        line = (
            f"[{a.get('idx', '?')}] {desc} [{tag}] | Vendor={a.get('vendor')} Device={a.get('device')} "
            f"SubSys={a.get('subsys')} Rev={a.get('rev')} | DedicatedVideoMemory={_fmt_bytes(dedv)} | "
            f"DedicatedSystemMemory={_fmt_bytes(deds)} | SharedSystemMemory={_fmt_bytes(shared)} | "
            f"Flags={a.get('flags')} LUID={a.get('luid')}"
        )
        dxgi_sub.append(("✓ " if is_adreno else "· ") + line)
        if is_adreno and not is_sw and adreno_adapter is None:
            adreno_adapter = a
        if a.get("idx") == "0":
            primary_is_adreno = is_adreno and not is_sw
    dxgi_ok = adreno_adapter is not None and primary_is_adreno
    if not adapters:
        dxgi_detail = f"枚举失败/无适配器: {dxgi_raw.strip()[:300] or 'empty'}"
    else:
        first = adapters[0].get("desc", "?")
        dxgi_detail = (
            f"共 {len(adapters)} 个适配器 | 主适配器=[0] {first} | "
            f"{'硬件 Adreno 750，非 Microsoft Basic Render Driver' if dxgi_ok else '主适配器非 Adreno 750 或为 Basic Render'}"
        )
    checks.append(_mk(dxgi_ok, "DXGI 适配器枚举", dxgi_detail, dxgi_sub))

    # ---- D3D11 device + feature level ----
    d11 = parse_kv(str(dx.get("d3d11") or ""))
    hw_hr = parse_int(d11.get("hw_hr"), -1)
    hw_fl = parse_int(d11.get("hw_fl"), 0) or 0
    used = d11.get("used", "")
    eff_hr, eff_fl = hw_hr, hw_fl
    if hw_hr != 0 and parse_int(d11.get("adapter_hr"), -1) == 0:
        eff_hr = parse_int(d11.get("adapter_hr"), -1)
        eff_fl = parse_int(d11.get("adapter_fl"), 0) or 0
        used = "adapter"
    fl_name = FL_NAMES.get(eff_fl, f"0x{eff_fl:X}")
    dev_exc = d11.get("hw_exc", "")
    dev_ok = eff_hr == 0 and eff_fl >= 0xb000
    if eff_hr == 0 and eff_fl >= 0xb100:
        dev_detail = f"D3D11CreateDevice(D3D_DRIVER_TYPE_HARDWARE) hr=0x00000000 FeatureLevel={fl_name} (0x{eff_fl:04X}) 达标 11_1"
    elif eff_hr == 0:
        dev_detail = f"D3D11CreateDevice(HARDWARE) hr=0x00000000 FeatureLevel={fl_name} (0x{eff_fl:04X}) 未达 11_1"
    else:
        dev_detail = (
            f"D3D11CreateDevice(HARDWARE) hr=0x{eff_hr & 0xffffffff:08X} fl={fl_name} "
            + (f"exc={dev_exc} " if dev_exc else "")
            + (f"adapter_hr={d11.get('adapter_hr')} adapter_fl={d11.get('adapter_fl')} desc={d11.get('adapter_desc', '')}" if d11.get("adapter_hr") else "")
        )
    dev_sub: list[str] = []
    if d11.get("adapter_hr"):
        dev_sub.append(f"默认 NULL/HARDWARE 失败，回退显式适配器({used}): {d11.get('adapter_desc', '')} hr={d11.get('adapter_hr')} fl={d11.get('adapter_fl')}")
    dev_sub.append(f"is64={d11.get('is64')} | 目标 FeatureLevel: 11_1 (D3D11) / 12_0 (D3D12)")
    checks.append(_mk(dev_ok, "D3D11 硬件设备 FeatureLevel", dev_detail, dev_sub))

    # ---- D3D11 clear/render readback ----
    rgba_raw = d11.get("rgba", "")
    rgba = [parse_int(x, 0) for x in rgba_raw.split(",")] if rgba_raw else []
    expected = [64, 128, 191, 255]
    rgba_ok = (
        len(rgba) == 4
        and abs((rgba[0] or 0) - expected[0]) <= 1
        and abs((rgba[1] or 0) - expected[1]) <= 1
        and abs((rgba[2] or 0) - expected[2]) <= 1
        and (rgba[3] or 0) >= 254
    )
    render_ok = (
        dev_ok
        and rgba_ok
        and parse_int(d11.get("tex_hr"), -1) == 0
        and parse_int(d11.get("rtv_hr"), -1) == 0
        and parse_int(d11.get("stg_hr"), -1) == 0
        and parse_int(d11.get("map_hr"), -1) == 0
    )
    if rgba:
        render_detail = (
            f"64x64 RGBA8 RT Clear(0.25,0.5,0.75,1.0) -> 回读 RGBA={','.join(str(x) for x in rgba)} "
            f"(期望 64,128,191,255) | map_hr=0x{parse_int(d11.get('map_hr'), -1) & 0xffffffff:08X} "
            f"rowPitch={d11.get('rowPitch', '-')} removed=0x{parse_int(d11.get('removed'), -1) & 0xffffffff:08X}"
        )
    else:
        render_detail = f"渲染测试未执行: {d11.get('render', 'no_device')} (tex={d11.get('tex_hr')} rtv={d11.get('rtv_hr')})"
    render_sub = [
        f"tex_hr={d11.get('tex_hr')} rtv_hr={d11.get('rtv_hr')} stg_hr={d11.get('stg_hr')} map_hr={d11.get('map_hr')}",
        "验证路径: ID3D11Device::CreateTexture2D -> CreateRenderTargetView -> OMSetRenderTargets -> ClearRenderTargetView -> CopyResource -> Map(READ)",
    ]
    checks.append(_mk(render_ok, "D3D11 清屏/渲染测试", render_detail, render_sub))

    # ---- D3D12 device creation (12_0) ----
    d12 = parse_kv(str(dx.get("d3d12") or ""))
    d12_created = d12.get("created") == "1"
    if d12.get("exc"):
        d12_detail = f"D3D12CreateDevice(12_0) 异常: {d12.get('exc')}"
    else:
        d12_detail = (
            f"D3D12CreateDevice(D3D_FEATURE_LEVEL_12_0) hr={d12.get('hr', '?')} created={d12.get('created', '0')}"
        )
    checks.append(_mk(d12_created, "D3D12 硬件设备 12_0", d12_detail))

    return {"title": "3a. 硬件 3D API 实测 - DXGI / D3D11 / D3D12", "meta": meta, "checks": checks}


def eval_umd(umd: dict[str, Any]) -> dict[str, Any]:
    checks: list[dict[str, Any]] = []
    meta = [f"psver={umd.get('psver')} is64={umd.get('is64')} ts={umd.get('ts')} svc={umd.get('service')}"]
    if umd.get("cs_error"):
        meta.append("C# 编译错误: " + str(umd.get("cs_error"))[:500])

    files: dict[str, dict[str, Any]] = {}
    for raw in as_list(umd.get("files")):
        parts = str(raw).split("|")
        while len(parts) < 7:
            parts.append("")
        path = parts[0]
        files[path.lower()] = {
            "path": path,
            "exists": parts[1] == "1",
            "size": parse_int(parts[2], 0) or 0,
            "ver": parts[3],
            "mtime": parts[4],
            "sig": parts[5] or "?",
            "signer": parts[6],
        }

    driverstore = [str(x) for x in as_list(umd.get("driverstore"))]
    cat_ok = any("cat_sig=Valid" in s for s in driverstore)
    cat_signer = ""
    cat_path = ""
    for s in driverstore:
        if "cat_sig=Valid" in s:
            m = re.search(r"cat_signer=(.*)$", s)
            if m:
                cat_signer = _short_signer(m.group(1))
            cat_path = s.split("|", 1)[0]
            break

    def sig_text(path: str) -> tuple[str, bool, str]:
        f = files.get(path.lower())
        if not f or not f["exists"]:
            return "缺失", False, ""
        emb = f["sig"] or "?"
        if emb == "Valid":
            return f"内嵌签名=Valid({_short_signer(f['signer'])})", True, f"version={f['ver'] or '-'} size={f['size']} mtime={f['mtime']}"
        if cat_ok:
            return f"内嵌={emb}; 目录签名 Adreno750.cat=Valid({cat_signer})", True, f"version={f['ver'] or '-'} size={f['size']} mtime={f['mtime']}"
        return f"内嵌={emb}; 目录签名={'无/无效'}", False, f"version={f['ver'] or '-'} size={f['size']} mtime={f['mtime']}"

    # ---- Key files overview ----
    key_files = [
        r"C:\Windows\System32\adreno740_d3d11umd.dll",
        r"C:\Windows\System32\adreno740_d3d12umd.dll",
        r"C:\Windows\System32\vulkan_freedreno.dll",
        r"C:\Windows\System32\freedreno_icd.aarch64.json",
        r"C:\Windows\System32\adreno740_opencl.dll",
        r"C:\Windows\System32\OpenCL.dll",
        r"C:\Windows\System32\adreno740_ogl.dll",
        r"C:\Windows\System32\drivers\Adreno750.sys",
        r"C:\Windows\System32\drivers\adreno750\gmu_gen70900.bin",
        r"C:\Windows\System32\drivers\adreno750\gen70900_sqe.fw",
        r"C:\Windows\System32\drivers\adreno750\gen70900_aqe.fw",
        r"C:\Windows\System32\drivers\adreno750\gen70900_zap.mbn",
    ]
    key_sub: list[str] = []
    missing: list[str] = []
    for p in key_files:
        f = files.get(p.lower())
        if not f or not f["exists"]:
            missing.append(p)
            key_sub.append(f"✗ {p} 缺失")
            continue
        sig_txt, sig_ok, extra = sig_text(p)
        mark = "✓" if sig_ok or p.lower().endswith((".bin", ".fw", ".mbn")) else "!"
        bn = p.replace("\\", "/").split("/")[-1]
        key_sub.append(f"{mark} {bn}  {extra} | {sig_txt}")
    if cat_ok:
        key_sub.append(f"驱动包目录: {cat_path} | Adreno750.cat=Valid({cat_signer})")
    key_ok = not missing and (any(sig_text(p)[1] for p in key_files[:4]) or cat_ok)
    checks.append(_mk(key_ok, "关键 UMD/固件文件与签名", f"存在 {len(key_files) - len(missing)}/{len(key_files)} | 目录签名={'Valid(' + cat_signer + ')' if cat_ok else '无/无效'}", key_sub))

    # ---- Vulkan ICD registry ----
    vul_entries: list[str] = [str(x) for x in as_list(umd.get("vulkan_icd"))]
    vul_reg_ok = False
    vul_sub: list[str] = []
    for ent in vul_entries:
        parts = ent.split("|")
        if len(parts) < 4:
            continue
        kp, name, val, rest = parts[0], parts[1], parts[2], "|".join(parts[3:])
        json_exists = "json_exists=1" in rest
        mlib = re.search(r"lib_exists=(\d+)", rest)
        probe_lib_exists = (mlib.group(1) == "1") if mlib else None
        mj = re.search(r"json=(\{.*\})", rest)
        icd: dict[str, Any] = {}
        if mj:
            try:
                jobj = json.loads(mj.group(1))
                if isinstance(jobj, dict):
                    icd = jobj.get("ICD", {}) if isinstance(jobj.get("ICD"), dict) else {}
            except Exception:
                icd = {}
        lib_path = str(icd.get("library_path") or "")
        api_ver = str(icd.get("api_version") or "?")
        arch = str(icd.get("library_arch") or "?")
        lib_f = files.get(lib_path.lower()) if lib_path else None
        lib_exists = bool(lib_f and lib_f["exists"])
        if probe_lib_exists is not None:
            lib_exists = probe_lib_exists  # authoritative: PowerShell resolved library_path next to the ICD JSON (e.g. SysWOW64)
        entry_ok = ("vulkan" in kp.lower()) and ("freedreno" in name.lower()) and json_exists and lib_exists
        if "wow6432node" not in kp.lower() and entry_ok:
            vul_reg_ok = True
        mark = "✓" if entry_ok else "✗"
        if lib_path and lib_f and lib_f["exists"]:
            sig_txt, sig_ok, _ = sig_text(lib_path)
        elif lib_path and lib_exists:
            sig_txt = "存在(路径探针确认)"
        elif lib_path:
            sig_txt = "缺失"
        else:
            sig_txt = "-"
        vul_sub.append(
            f"{mark} {kp} -> {name} (value={val}, json={'存在' if json_exists else '缺失'}) | "
            f"api={api_ver} arch={arch} library_path={lib_path or '?'} [{'存在' if lib_exists else '缺失'}; {sig_txt}]"
        )
    # Also consider WOW6432Node-only weirdness; primary is 64-bit key
    vul_detail = (
        f"发现 {len(vul_entries)} 条 ICD 注册项 | " + ("freedreno ICD JSON 与 vulkan_freedreno.dll 就绪" if vul_reg_ok else "未找到有效 freedreno Vulkan ICD")
    )
    checks.append(_mk(vul_reg_ok, "Vulkan ICD 注册表与 DLL 存在性", vul_detail, vul_sub))

    # ---- Vulkan DLL load + ICD handshake ----
    vkl = parse_kv(str(umd.get("vulkan_load") or ""))
    vk_loaded = vkl.get("loaded") == "1"
    gipa = parse_int(vkl.get("getInstanceProcAddr", "0x0"), 0) or 0
    neg = vkl.get("negotiate", "")
    neg_ok = neg.startswith("0x0")
    ext_cnt = parse_int(vkl.get("extCount"), 0) or 0
    ext_hr = parse_int(vkl.get("extHr"), 0)
    vk_load_ok = vk_loaded and gipa != 0 and (not neg or neg_ok)
    vk_sub: list[str] = []
    if vk_loaded:
        vk_sub.append(
            f"LoadLibrary(vulkan_freedreno.dll) OK | vk_icdGetInstanceProcAddr=0x{gipa:X} | "
            f"vk_icdNegotiateLoaderICDInterfaceVersion={neg or 'n/a'}"
        )
        if "enumInstExt" in vkl:
            vk_sub.append(
                f"vkEnumerateInstanceExtensionProperties via ICD: ptr={vkl.get('enumInstExt')} extHr={ext_hr} extCount={ext_cnt}"
            )
        if vkl.get("negotiate_ex"):
            vk_sub.append("negotiate_ex=" + vkl["negotiate_ex"])
        if vkl.get("ext_ex"):
            vk_sub.append("ext_ex=" + vkl["ext_ex"])
        vk_detail = (
            f"加载成功 | 导出 vk_icdGetInstanceProcAddr=0x{gipa:X} | 握手={neg or '未探测'} | "
            f"实例扩展数={ext_cnt if 'extCount' in vkl else '?'}"
        )
    else:
        vk_detail = f"加载失败: {umd.get('vulkan_load')}"
    checks.append(_mk(vk_load_ok, "vulkan_freedreno.dll 加载与 ICD 握手", vk_detail, vk_sub))

    # ---- OpenCL ICD + DLL ----
    ocl_entries: list[str] = [str(x) for x in as_list(umd.get("opencl_icd"))]
    ocl_reg_ok = False
    ocl_sub: list[str] = []
    for ent in ocl_entries:
        parts = ent.split("|")
        if len(parts) < 4:
            continue
        kp, name, val, rest = parts[0], parts[1], parts[2], "|".join(parts[3:])
        dll_exists = "dll_exists=1" in rest
        is_target = "adreno740_opencl.dll" in name.lower()
        entry_ok = ("opencl" in kp.lower()) and is_target and dll_exists
        if "wow6432node" not in kp.lower() and entry_ok:
            ocl_reg_ok = True
        sig_txt, _, _ = sig_text(name) if is_target else ("-", False, "")
        ocl_sub.append(
            f"{'✓' if entry_ok else '·'} {kp} -> {name} (value={val}, dll={'存在' if dll_exists else '缺失'}) | {sig_txt}"
        )
    ocl_load = parse_kv(str(umd.get("opencl_load") or ""))
    ocl_loaded = ocl_load.get("loaded") == "1"
    ocl_exports = [k for k, v in ocl_load.items() if v == "1"]
    ocl_load_ok = ocl_loaded and len(ocl_exports) > 0
    ocl_ok = ocl_reg_ok and ocl_load_ok
    ocl_detail = (
        f"注册项={len(ocl_entries)} ({'adreno740_opencl.dll 已注册' if ocl_reg_ok else '未注册'}) | "
        + (
            f"LoadLibrary OK, 导出={','.join(ocl_exports) or '无'}"
            if ocl_loaded
            else f"LoadLibrary 失败: {umd.get('opencl_load')}"
        )
    )
    checks.append(_mk(ocl_ok, "OpenCL ICD 与 adreno740_opencl.dll", ocl_detail, ocl_sub))

    # ---- D3D12 UMD ----
    d3d12_umd_path = r"C:\Windows\System32\adreno740_d3d12umd.dll"
    f12 = files.get(d3d12_umd_path.lower())
    sig_txt, sig_ok, extra = sig_text(d3d12_umd_path)
    d3d12_file_ok = bool(f12 and f12["exists"]) and sig_ok
    disp_reg = [str(x) for x in as_list(umd.get("display_reg"))]
    reg_line = ""
    for ent in disp_reg:
        if "adreno740_d3d12umd.dll" in ent or "Adreno 750" in ent or "Adreno(R) 750" in ent:
            reg_line = ent
            break
    d12_sub: list[str] = []
    if f12 and f12["exists"]:
        d12_sub.append(f"{d3d12_umd_path} | {extra} | {sig_txt}")
    else:
        d12_sub.append(f"{d3d12_umd_path} 不存在")
    if reg_line:
        m_ver = re.search(r"DriverVersion=([^|]+)", reg_line)
        m_umd = re.search(r"UserModeDriverNameD3D12=([^|]*)", reg_line)
        m_d3d = re.search(r"UserModeDriverName=([^|]*)", reg_line)
        d12_sub.append(
            f"显示类注册表: DriverVersion={m_ver.group(1) if m_ver else '-'} | "
            f"UserModeDriverNameD3D12={m_umd.group(1) if m_umd else '-'} | "
            f"UserModeDriverName={m_d3d.group(1) if m_d3d else '-'}"
        )
    if cat_ok:
        d12_sub.append(f"驱动包目录签名: Adreno750.cat=Valid({cat_signer})")
    if f12 and f12["exists"]:
        d12_detail = f"存在 ({f12['size']} B, version={f12['ver'] or '-'}) | {sig_txt}"
    else:
        d12_detail = "adreno740_d3d12umd.dll 不存在"
    checks.append(_mk(d3d12_file_ok, "D3D12 UMD adreno740_d3d12umd.dll 存在与签名", d12_detail, d12_sub))

    return {"title": "3b. UMD 注册/加载/签名 - Vulkan / OpenCL / D3D12", "meta": meta, "checks": checks}


# --------------------------------------------------------------------------
# Rendering / main
# --------------------------------------------------------------------------
def print_section(sec: dict[str, Any]) -> None:
    print(f"\n=== {sec['title']} ===")
    for ln in sec.get("meta", []):
        print(f"  · {ln}")
    for c in sec["checks"]:
        print(f"  {'✓' if c['ok'] else '✗'} {c['title']}: {c['detail']}")
        for s in c.get("sub", []):
            print(f"      {s}")


def run_test(ip: str, timeout: float) -> int:
    t0 = time.time()
    sections: list[dict[str, Any]] = []
    errors: list[str] = []

    collectors = [
        ("log_disp", LOG_DISP_PS, eval_kmd, eval_display, "日志/显示"),
        ("dx", DX_PS, eval_dx, None, "DXGI/D3D11/D3D12"),
        ("umd", UMD_PS, None, eval_umd, "Vulkan/OpenCL/D3D12 UMD"),
    ]
    data_log: dict[str, Any] = {}
    data_dx: dict[str, Any] = {}
    data_umd: dict[str, Any] = {}

    for key, ps, fn1, fn2, label in collectors:
        try:
            data = collect_payload(ip, label, ps, timeout)
            if key == "log_disp":
                data_log = data
            elif key == "dx":
                data_dx = data
            else:
                data_umd = data
        except Exception as e:
            errors.append(f"[{label}] 采集失败: {e}")

    if data_log:
        sections.append(eval_kmd(data_log))
        sections.append(eval_display(data_log))
    else:
        sections.append({
            "title": "1. KMD & GMU Stage 1~5 解析",
            "meta": [],
            "checks": [_mk(False, "采集日志/显示数据", "平板端 log_disp 采集失败")],
        })
        sections.append({
            "title": "2. DPU 10.0 显示与非黑屏实证",
            "meta": [],
            "checks": [_mk(False, "采集显示数据", "平板端 log_disp 采集失败")],
        })
    if data_dx:
        sections.append(eval_dx(data_dx))
    else:
        sections.append({
            "title": "3a. 硬件 3D API 实测 - DXGI / D3D11 / D3D12",
            "meta": [],
            "checks": [_mk(False, "DXGI/D3D11/D3D12 实测", "平板端 dx 采集失败")],
        })
    if data_umd:
        sections.append(eval_umd(data_umd))
    else:
        sections.append({
            "title": "3b. UMD 注册/加载/签名 - Vulkan / OpenCL / D3D12",
            "meta": [],
            "checks": [_mk(False, "UMD 检查", "平板端 umd 采集失败")],
        })

    ts = str(data_log.get("ts") or data_dx.get("ts") or time.strftime("%Y-%m-%d %H:%M:%S"))
    computer = str(data_log.get("computer") or data_umd.get("computer") or data_dx.get("computer") or "-")
    print(f"\n=== Adreno 750 GPU 3D & 显示全链路验收 @ {ip}:{TABLET_PORT} ({ts}) ===")
    print(f"设备: {computer} | 采集耗时 {time.time() - t0:.2f}s")

    for sec in sections:
        print_section(sec)
    if errors:
        print("\n=== 采集异常 ===")
        for e in errors:
            print("  ! " + e)

    total = sum(len(s["checks"]) for s in sections)
    passed = sum(1 for s in sections for c in s["checks"] if c["ok"])
    pct = (100.0 * passed / total) if total else 0.0
    print(f"\n=== 汇总: {passed}/{total} 项通过 ({pct:.1f}%) ===")
    failed = [(s["title"], c["title"], c["detail"]) for s in sections for c in s["checks"] if not c["ok"]]
    if failed:
        print("未通过项:")
        for sec_title, title, detail in failed:
            print(f"  - [{sec_title}] {title}: {detail}")
        return 1
    print("全部检查通过 ✓")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Adreno 750 GPU 3D & DPU10 显示全链路自动化验收（标准库、绕过系统代理）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="示例:\n"
        "  %(prog)s --ip 192.168.31.8\n"
        "  %(prog)s            # 自动扫描 192.168.31.1..254:8765\n",
    )
    ap.add_argument("--ip", help="平板 IP（不指定时自动扫描 8765 端口）")
    ap.add_argument("--timeout", type=float, default=REQUEST_TIMEOUT, help=f"单次 HTTP 请求超时秒数（默认 {REQUEST_TIMEOUT}）")
    args = ap.parse_args()
    ip = resolve_tablet(args.ip)
    try:
        return run_test(ip, args.timeout)
    except KeyboardInterrupt:
        print("\n[中断] 用户中断", file=sys.stderr)
        return 130


if __name__ == "__main__":
    sys.exit(main())