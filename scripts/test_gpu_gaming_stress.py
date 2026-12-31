#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
test_gpu_gaming_stress.py - Adreno 750 GPU 3D gaming stress suite.

Python 3 stdlib only, forced proxy bypass (ProxyHandler({})), talks to the
tablet's 8765 HTTP PowerShell runner (POST http://<ip>:8765/run, X-Tok: c41h0ng;
falls back to / on older listeners).

Sections:
  1. D3D12 Real-World Frame-Pacing & 1% Low FPS Benchmark:
       Offscreen 1920x1080 render target, per-frame ClearRenderTargetView +
       fullscreen heavy compute dispatch (240x135x8x8 = 1920x1080 threads) +
       GPU Fence signal/wait for every continuous frame for --duration seconds.
       Computes Avg FPS, Median / P95 / P99 frame time, 1% Low FPS, Max hitch
       and verifies 0 DeviceRemoved / 0 fence timeout / 0 TDR.
  2. Sustained 903 MHz Thermal & Devfreq Curve:
       Incremental samples of C:\\Users\\Public\\adreno750.log before, during
       and after the sustained load; reports peak OPP / MHz (expects 903 MHz /
       opp=11), peak Tgpu (C), thermal throttling (cool > 0) events, and
       post-load idle drop back to 231 MHz (opp=0).
  3. DPU 10.0 MPO3 Hardware Commit & Stability Verification:
       Parses MPO3 HW commit #N, ubwc=0xf(... err=0), iflip/tot, top0Udr=0x0,
       MPO3 state, UBWC fault lines, plus System event log WHEA / BugCheck /
       TDR (4101) and adreno750_crash.log metadata; verifies 0 underflow /
       0 UBWC error / 0 WHEA / 0 TDR during the heavy 3D load.
  4. Offline --self-test: frame-time percentile math, log parsers, thermal and
       MPO3 stability evaluators + degraded/synthetic payloads (no network).

Usage:
  python3 scripts/test_gpu_gaming_stress.py --ip 192.168.31.8 --duration 15
  python3 scripts/test_gpu_gaming_stress.py --ip 192.168.31.8 --duration 15 --verbose
  python3 scripts/test_gpu_gaming_stress.py --self-test
"""
from __future__ import annotations

import argparse
import base64
import concurrent.futures
import inspect
import json
import math
import re
import socket
import sys
import time
import urllib.error
import urllib.request
from collections import Counter
from typing import Any

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
ENDPOINT_PATH = "/run"
FALLBACK_PATH = "/"
DEFAULT_IP = "192.168.31.8"
SUBNET_PREFIX = "192.168.31."
SCAN_TIMEOUT = 0.35
REQUEST_TIMEOUT = 240.0
PROBE_MARKER = "GPUST_PROBE_OK"
RESULT_MARKER_RE = re.compile(r"__GPUST_B64__([A-Za-z0-9+/=\s]+?)__GPUST_END__")

DEFAULT_DURATION_S = 15.0
DEFAULT_ITERS = 1024
LOG_TAIL_BYTES = 262144

# SM8650 OPD2404 PERF_TBL15 OPP table (indices 0..11), 231..903 MHz.
OPP_MHZ = [231, 310, 366, 422, 500, 578, 629, 680, 720, 770, 834, 903]
EXPECTED_PEAK_MHZ = 903
EXPECTED_PEAK_OPP = 11
EXPECTED_IDLE_MHZ = 231
EXPECTED_IDLE_OPP = 0
TGPD_TRIP_C = 95


# ==========================================================================
# Remote PowerShell + inline C# (C# 5 / Windows PowerShell 5.1 compatible)
# ==========================================================================
STRESS_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $startTime = Get-Date
  $out = [ordered]@{}
  $out.ts = $startTime.ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.is64 = [int][Environment]::Is64BitProcess
  $out.psver = $PSVersionTable.PSVersion.ToString()
  $out.duration_s = __DURATION_S__
  $out.iters = __ITERS__

  function Read-TailShared([string]$Path, [int]$MaxBytes) {
    if (-not (Test-Path -LiteralPath $Path)) { return '' }
    $fs = $null
    try {
      $fs = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, ([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
      $len = $fs.Length
      $start = [int64]0
      if ($len -gt $MaxBytes) { $start = $len - $MaxBytes }
      [void]$fs.Seek($start, [IO.SeekOrigin]::Begin)
      $want = [int]($len - $start)
      if ($want -le 0) { return '' }
      $buf = New-Object byte[] $want
      $read = 0
      while ($read -lt $want) {
        $n = $fs.Read($buf, $read, $want - $read)
        if ($n -le 0) { break }
        $read += $n
      }
      if ($read -le 0) { return '' }
      if ($read -lt $want) {
        $b = New-Object byte[] $read
        [Array]::Copy($buf, $b, $read)
        $buf = $b
      }
      $t = ''
      if ($buf.Length -ge 2 -and (($buf[0] -eq 0xFF -and $buf[1] -eq 0xFE) -or ($buf[0] -ne 0 -and $buf[1] -eq 0))) {
        $t = [Text.Encoding]::Unicode.GetString($buf)
      } else {
        $t = [Text.Encoding]::UTF8.GetString($buf)
      }
      if ($start -gt 0) {
        $nl = $t.IndexOf("`n")
        if ($nl -ge 0) { $t = $t.Substring($nl + 1) } else { $t = '' }
      }
      return $t
    } catch {
      return ''
    } finally {
      if ($fs) { try { $fs.Close() } catch { } }
    }
  }

  function Get-LogMeta([string]$p) {
    $li = Get-Item -LiteralPath $p -ErrorAction SilentlyContinue
    if ($li) {
      return @{ exists = 1; size = [int64]$li.Length; mtime = $li.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'); path = $li.FullName }
    }
    return @{ exists = 0; size = [int64]0; mtime = ''; path = $p }
  }

  function ConvertTo-CountMap([string]$txt) {
    $map = @{}
    if ($txt) {
      foreach ($ln in ($txt -split "`r?`n")) {
        if (-not $ln) { continue }
        $t = $ln.Trim()
        if (-not $t) { continue }
        if ($map.ContainsKey($t)) { $map[$t] = [int]$map[$t] + 1 } else { $map[$t] = 1 }
      }
    }
    return $map
  }

  function Get-LogDiff([string]$txt, [hashtable]$prev, [ref]$next) {
    $nextMap = @{}
    $new = New-Object 'System.Collections.Generic.List[string]'
    if ($txt) {
      foreach ($ln in ($txt -split "`r?`n")) {
        if (-not $ln) { continue }
        $t = $ln.Trim()
        if (-not $t) { continue }
        $c = 0
        if ($prev.ContainsKey($t)) { $c = [int]$prev[$t] }
        if ($c -gt 0) {
          $prev[$t] = $c - 1
        } else {
          $new.Add($t)
        }
        if ($nextMap.ContainsKey($t)) { $nextMap[$t] = [int]$nextMap[$t] + 1 } else { $nextMap[$t] = 1 }
      }
    }
    $next.Value = $nextMap
    return $new.ToArray()
  }

  $filterRe = 'devfreq |GPU inactive|thermal throttle|MPO3|CheckMPO3|SSPP_UBWC|Adreno 750 WDDM|\bTDR\b|timeout|watchdog|\bHANG\b|\bWHEA\b|BUGCHECK|\bABORT\b|\bcrash\b|\bfault\b|reset|DEVICE_REMOVED'

  # ---- log path & video controller context ----
  $logPath = 'C:\Users\Public\adreno750.log'
  if (-not (Test-Path -LiteralPath $logPath)) {
    $alt = Join-Path $env:SystemRoot 'Temp\adreno750.log'
    if (Test-Path -LiteralPath $alt) { $logPath = $alt }
  }
  $out.log_path = $logPath
  $out.video = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object {
    "$($_.Name)|$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.DriverVersion)|$($_.CurrentRefreshRate)"
  })
  $svc = Get-Service -Name Adreno750 -ErrorAction SilentlyContinue
  if ($svc) { $out.service = $svc.Status.ToString() } else { $out.service = 'MISSING' }

  $crashPath = 'C:\Users\Public\adreno750_crash.log'
  $out.crash_before = Get-LogMeta $crashPath

  # ---- PRE snapshot ----
  $preMeta = Get-LogMeta $logPath
  $out.pre = [ordered]@{ exists = $preMeta.exists; size = $preMeta.size; mtime = $preMeta.mtime; lines = @() }
  $preText = ''
  if ($preMeta.exists -eq 1) {
    $preText = Read-TailShared $logPath 262144
    $preLines = @()
    if ($preText) {
      $preLines = @(($preText -split "`r?`n") | Where-Object { $_ -and ($_ -match $filterRe) } | ForEach-Object { $_.Trim() } | Select-Object -Last 500)
    }
    $out.pre.lines = @($preLines)
  }
  $counts = ConvertTo-CountMap $preText

  # ---- inline C#: D3D12 frame-pacing benchmark ----
  $cs = @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class GpuStressV1Api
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

    [DllImport("d3d12.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int D3D12SerializeRootSignature(IntPtr pRootSignature, int Version, out IntPtr ppBlob, out IntPtr ppErrorBlob);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryW(string lpLibFileName);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    static extern IntPtr GetProcAddress(IntPtr hModule, string lpProcName);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool FreeLibrary(IntPtr hModule);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateQueueFn(IntPtr dev, IntPtr desc, ref Guid riid, out IntPtr queue);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateAllocFn(IntPtr dev, int type, ref Guid riid, out IntPtr alloc);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateListFn(IntPtr dev, uint nodeMask, int type, IntPtr alloc, IntPtr pso, ref Guid riid, out IntPtr cl);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateHeapFn(IntPtr dev, IntPtr desc, ref Guid riid, out IntPtr heap);
    /* ID3D12DescriptorHeap::GetCPUDescriptorHandleForHeapStart returns D3D12_CPU_DESCRIPTOR_HANDLE
       by value. Under the Windows ARM64/x64 COM C++ ABI the callee writes that struct through a
       hidden out pointer passed in the first parameter slot after this; declaring the delegate as
       returning IntPtr let the callee write through a garbage register -> 0xC0000005. Use the
       silicon-proven out IntPtr signature from test_gpu_full_suite.py. */
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void GetHeapStartFn(IntPtr heap, out IntPtr handle);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateRootSigFn(IntPtr dev, uint nodeMask, IntPtr pBlob, UIntPtr blobLen, ref Guid riid, out IntPtr rootSig);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void CreateRtvFn(IntPtr dev, IntPtr res, IntPtr desc, IntPtr handle);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateResourceFn(IntPtr dev, IntPtr heapProps, uint heapFlags, IntPtr resDesc, int initialState, IntPtr optClear, ref Guid riid, out IntPtr res);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateFenceFn(IntPtr dev, ulong initial, uint flags, ref Guid riid, out IntPtr fence);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CreateComputePsoFn(IntPtr dev, IntPtr desc, ref Guid riid, out IntPtr pso);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void ExecuteListsFn(IntPtr queue, uint num, IntPtr ppLists);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int SignalFn(IntPtr queue, IntPtr fence, ulong value);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate ulong GetFenceValueFn(IntPtr fence);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetHeapsFn(IntPtr cl, uint num, IntPtr ppHeaps);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int ResetAllocFn(IntPtr alloc);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int ResetListFn(IntPtr cl, IntPtr alloc, IntPtr pso);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int CloseFn(IntPtr cl);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void DispatchFn(IntPtr cl, uint x, uint y, uint z);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void OMSetRtvFn(IntPtr cl, uint num, IntPtr pRtvs, int singleRange, IntPtr pDsv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void ClearRtvFn(IntPtr cl, IntPtr rtvHandle, IntPtr color, uint numRects, IntPtr pRects);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void BarrierFn(IntPtr cl, uint num, IntPtr pBarriers);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void CopyTexFn(IntPtr cl, IntPtr pDst, uint dx, uint dy, uint dz, IntPtr pSrc, IntPtr pSrcBox);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetPipelineStateFn(IntPtr cl, IntPtr pso);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetComputeRootSigFn(IntPtr cl, IntPtr rootSig);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void SetComputeRootUavFn(IntPtr cl, uint rootIndex, ulong gpuVa);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate ulong GetGpuVaFn(IntPtr res);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int MapFn(IntPtr res, uint sub, IntPtr pRange, out IntPtr ppData);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate void UnmapFn(IntPtr res, uint sub, IntPtr pRange);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int GetRemovedFn(IntPtr dev);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate uint ReleaseFn(IntPtr p);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int D3DCompileFn(IntPtr pSrcData, UIntPtr SrcDataSize, [MarshalAs(UnmanagedType.LPStr)] string pSourceName, IntPtr pDefines, IntPtr pInclude, [MarshalAs(UnmanagedType.LPStr)] string pEntrypoint, [MarshalAs(UnmanagedType.LPStr)] string pTarget, uint Flags1, uint Flags2, out IntPtr ppCode, out IntPtr ppErrorMsgs);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate IntPtr BlobPtrFn(IntPtr blob);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate UIntPtr BlobSizeFn(IntPtr blob);

    static volatile bool g_Done = false;
    static string g_Result = "";
    static int g_DurMs = 15000;
    static int g_Iters = 1024;
    static volatile string g_Stage = "init";
    static string g_StagePath = "C:\\Users\\Public\\gpu_stress_stage.txt";

    public static string GetStage() { return g_Stage ?? ""; }

    /* Persist each setup checkpoint to disk before the native call so a hard child-process
       crash (e.g. 0xC0000005 before GetResult is ever written) still leaves the exact call
       that faulted on the tablet. */
    static void StageFile(string s)
    {
        g_Stage = s;
        try { System.IO.File.WriteAllText(g_StagePath, s); } catch { }
    }

    static void StageMem(string s) { g_Stage = s; }

    public static void Start(int durationMs, int iters)
    {
        g_Done = false;
        g_Result = "";
        g_DurMs = durationMs;
        g_Iters = iters;
        StageFile("bench_start");
        Thread t = new Thread(new ThreadStart(BenchThread));
        t.IsBackground = true;
        t.Start();
    }

    static void BenchThread()
    {
        string r = "";
        try { r = RunCore(g_DurMs, g_Iters); }
        catch (Exception ex) { r = "fatal=1|mode=exc|exc=" + Clean(ex.GetType().Name + ":" + ex.Message) + "|stage=" + Clean(g_Stage); }
        g_Result = r;
        Thread.MemoryBarrier();
        g_Done = true;
    }

    public static bool IsFinished() { return g_Done; }
    public static string GetResult() { return g_Result ?? ""; }
    public static string RunSync(int durationMs, int iters) { return RunCore(durationMs, iters); }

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

    static string Hx(int hr) { return "0x" + hr.ToString("X8"); }

    static int CreateDev(out IntPtr dev, out string adesc, out string used, out uint minFl)
    {
        dev = IntPtr.Zero; adesc = ""; used = ""; minFl = 0xC000;
        Guid iid = new Guid("189819f1-1db6-4b57-be54-1821339b85f7");
        /* Proven order from test_gpu_full_suite.py: try the default adapter at 12_0 first. */
        StageFile("create_device_default_12_0");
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
                        string nm = Clean(d.Description ?? "");
                        bool isAdreno = (d.VendorId == 0x5143) || (nm.IndexOf("Adreno", StringComparison.OrdinalIgnoreCase) >= 0);
                        if (adesc == "" || isAdreno) adesc = nm;
                        IntPtr ap = Marshal.GetComInterfaceForObject(ad, typeof(IDXGIAdapter1));
                        try {
                            StageFile(isAdreno ? "create_device_adreno_12_0" : "create_device_adapter_12_0");
                            minFl = 0xC000;
                            hr = D3D12CreateDevice(ap, 0xC000, ref iid, out dev);
                            if ((hr != 0 || dev == IntPtr.Zero) && isAdreno) {
                                Rel(dev); dev = IntPtr.Zero;
                                minFl = 0xB000;
                                StageFile("create_device_adreno_11_0");
                                hr = D3D12CreateDevice(ap, 0xB000, ref iid, out dev);
                            }
                        } finally {
                            if (ap != IntPtr.Zero) Rel(ap);
                        }
                        Marshal.ReleaseComObject(ad);
                        if (hr == 0 && dev != IntPtr.Zero) {
                            used = isAdreno ? "adreno_adapter" : "adapter";
                            break;
                        }
                        Rel(dev);
                        dev = IntPtr.Zero;
                        continue;
                    }
                    Marshal.ReleaseComObject(ad);
                }
            }
        } catch (Exception ex) { adesc = "exc:" + ex.GetType().Name; }
        if (fac != null) { try { Marshal.ReleaseComObject(fac); } catch { } }
        if (hr != 0 || dev == IntPtr.Zero) {
            Rel(dev); dev = IntPtr.Zero;
            minFl = 0xB000;
            StageFile("create_device_default_11_0");
            hr = D3D12CreateDevice(IntPtr.Zero, 0xB000, ref iid, out dev);
            if (hr == 0 && dev != IntPtr.Zero) used = "default";
        }
        return hr;
    }

    static string RunCore(int durationMs, int iters)
    {
        IntPtr dev = IntPtr.Zero, queue = IntPtr.Zero, alloc = IntPtr.Zero, cl = IntPtr.Zero;
        IntPtr heap = IntPtr.Zero, rtRes = IntPtr.Zero, rbRes = IntPtr.Zero, fence = IntPtr.Zero;
        IntPtr uavRes = IntPtr.Zero, rootSig = IntPtr.Zero, csPso = IntPtr.Zero;
        IntPtr qDesc = IntPtr.Zero, hpDef = IntPtr.Zero, hpRb = IntPtr.Zero, rdRt = IntPtr.Zero, rdRb = IntPtr.Zero, rdUav = IntPtr.Zero;
        IntPtr heapDesc = IntPtr.Zero, rtvArr = IntPtr.Zero, colorBuf = IntPtr.Zero, barrierBuf = IntPtr.Zero;
        IntPtr dstLoc = IntPtr.Zero, srcLoc = IntPtr.Zero, srcBox = IntPtr.Zero, clBuf = IntPtr.Zero;
        IntPtr pRootParam = IntPtr.Zero, pRootDesc = IntPtr.Zero, pPsoDesc = IntPtr.Zero;
        IntPtr pSrcHlsl = IntPtr.Zero, pCode = IntPtr.Zero, pErr = IntPtr.Zero, pSigBlob = IntPtr.Zero, pSigErr = IntPtr.Zero;
        IntPtr hComp = IntPtr.Zero;

        string adesc = "", used = "", exc = "", mode = "failed", note = "";
        int hrDev = -1, hrQ = -1, hrA = -1, hrL = -1, hrH = -1, hrRt = -1, hrRb = -1, hrFence = -1, hrUavRes = -1;
        uint minFl = 0;
        int compileHr = -1, sigHr = -1, rootHr = -1, psoHr = -1, rtvOk = 0;
        int removed = 0, removedSeen = 0, fenceTimeout = 0, timeouts = 0, lastHr = 0;
        int frames = 0, warmup = 0, readbackOk = 0;
        string readbackRgba = "-";
        double wallMs = 0;
        List<long> frameUs = new List<long>();
        int warmupTarget = 3;
        int maxFrames = 150000;

        try {
            StageFile("run_core_start");
            hrDev = CreateDev(out dev, out adesc, out used, out minFl);
            if (hrDev == 0 && dev != IntPtr.Zero) {
                StageFile("create_command_queue");
                qDesc = ZeroBuf(16); Put32(qDesc, 0, 0);
                Guid iidQueue = new Guid("0ec870a6-5d7e-4c22-8cfc-5baae07616ed");
                hrQ = GetFn<CreateQueueFn>(dev, 8)(dev, qDesc, ref iidQueue, out queue);

                StageFile("create_command_allocator");
                Guid iidAlloc = new Guid("6102dee4-af59-4b09-b999-b44d73f09b24");
                hrA = GetFn<CreateAllocFn>(dev, 9)(dev, 0, ref iidAlloc, out alloc);

                StageFile("create_command_list");
                Guid iidList = new Guid("5b160d0f-ac1b-4185-8ba8-b3ae42a5a455");
                hrL = GetFn<CreateListFn>(dev, 12)(dev, 0u, 0, alloc, IntPtr.Zero, ref iidList, out cl);

                StageFile("create_descriptor_heap");
                heapDesc = ZeroBuf(16); Put32(heapDesc, 0, 2); Put32(heapDesc, 4, 1);
                Guid iidHeap = new Guid("8efb471d-616c-4f49-90f7-127bb763fa51");
                hrH = GetFn<CreateHeapFn>(dev, 14)(dev, heapDesc, ref iidHeap, out heap);

                /* Silicon-proven ABI (test_gpu_full_suite.py): GetCPUDescriptorHandleForHeapStart
                   returns D3D12_CPU_DESCRIPTOR_HANDLE through an out pointer, not in a register. */
                IntPtr rtvHandle = IntPtr.Zero;
                StageFile("get_cpu_descriptor_handle_for_heap_start");
                if (hrH == 0 && heap != IntPtr.Zero)
                    GetFn<GetHeapStartFn>(heap, 9)(heap, out rtvHandle);

                hpDef = ZeroBuf(20); Put32(hpDef, 0, 1);
                hpRb = ZeroBuf(20); Put32(hpRb, 0, 3);

                /* 1920x1080 offscreen render target (R8G8B8A8_UNORM, ALLOW_RENDER_TARGET) */
                rdRt = ZeroBuf(56);
                Put32(rdRt, 0, 3);
                Put64(rdRt, 16, 1920);
                Put32(rdRt, 24, 1080);
                Put16(rdRt, 28, 1);
                Put16(rdRt, 30, 1);
                Put32(rdRt, 32, 28);
                Put32(rdRt, 36, 1);
                Put32(rdRt, 44, 0);
                Put32(rdRt, 48, 1);

                /* 64x64 readback buffer: 64 rows * 256 bytes/row */
                rdRb = ZeroBuf(56);
                Put32(rdRb, 0, 1);
                Put64(rdRb, 16, 16384);
                Put32(rdRb, 24, 1);
                Put16(rdRb, 28, 1);
                Put16(rdRb, 30, 1);
                Put32(rdRb, 32, 0);
                Put32(rdRb, 36, 1);
                Put32(rdRb, 44, 1);
                Put32(rdRb, 48, 0);

                /* 1920x1080 uint structured buffer (8,294,400 bytes) for fullscreen compute */
                long uavBytes = (long)1920 * (long)1080 * 4L;
                rdUav = ZeroBuf(56);
                Put32(rdUav, 0, 1);
                Put64(rdUav, 16, uavBytes);
                Put32(rdUav, 24, 1);
                Put16(rdUav, 28, 1);
                Put16(rdUav, 30, 1);
                Put32(rdUav, 32, 0);
                Put32(rdUav, 36, 1);
                Put32(rdUav, 44, 1);
                Put32(rdUav, 48, 4); /* D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS */

                Guid iidRes = new Guid("696442be-a72e-4059-bc79-5b5c98040fad");
                StageFile("create_rt_resource");
                hrRt = GetFn<CreateResourceFn>(dev, 27)(dev, hpDef, 0u, rdRt, 4, IntPtr.Zero, ref iidRes, out rtRes);
                StageFile("create_rb_resource");
                hrRb = GetFn<CreateResourceFn>(dev, 27)(dev, hpRb, 0u, rdRb, 0x400, IntPtr.Zero, ref iidRes, out rbRes);
                StageFile("create_uav_resource");
                hrUavRes = GetFn<CreateResourceFn>(dev, 27)(dev, hpDef, 0u, rdUav, 0, IntPtr.Zero, ref iidRes, out uavRes);

                StageFile("create_render_target_view");
                if (hrRt == 0 && rtRes != IntPtr.Zero && hrH == 0 && heap != IntPtr.Zero && rtvHandle != IntPtr.Zero) {
                    GetFn<CreateRtvFn>(dev, 20)(dev, rtRes, IntPtr.Zero, rtvHandle);
                    rtvOk = 1;
                }

                StageFile("create_fence");
                Guid iidFence = new Guid("0a753dcf-c4d8-4b91-adf6-be5a60d95a76");
                hrFence = GetFn<CreateFenceFn>(dev, 36)(dev, 0UL, 0u, ref iidFence, out fence);

                bool ready = (hrQ == 0 && hrA == 0 && hrL == 0 && queue != IntPtr.Zero && alloc != IntPtr.Zero &&
                              cl != IntPtr.Zero && rtvOk == 1 && hrFence == 0 && fence != IntPtr.Zero);

                /* ---- try D3D12 fullscreen compute pipeline (root UAV, descriptor-heap free) ---- */
                if (ready && IntPtr.Size == 8 && hrUavRes == 0 && uavRes != IntPtr.Zero) {
                    /* Isolate compute bring-up: if d3dcompiler_47.dll or D3D12SerializeRootSignature
                       is unavailable, fall back cleanly to clear_only instead of aborting the run. */
                    try {
                        StageFile("compute_load_d3dcompiler47");
                        hComp = LoadLibraryW("d3dcompiler_47.dll");
                        if (hComp == IntPtr.Zero) {
                            note = "compute_fallback=no_d3dcompiler_47";
                        } else {
                            IntPtr pComp = GetProcAddress(hComp, "D3DCompile");
                            if (pComp == IntPtr.Zero) {
                                note = "compute_fallback=no_D3DCompile_export";
                            } else {
                                D3DCompileFn compile = (D3DCompileFn)(object)Marshal.GetDelegateForFunctionPointer(pComp, typeof(D3DCompileFn));
                                string hlsl =
                                    "RWStructuredBuffer<uint> g_out : register(u0);\n" +
                                    "[numthreads(8,8,1)]\n" +
                                    "void main(uint3 tid : SV_DispatchThreadID)\n" +
                                    "{\n" +
                                    "    uint v = tid.x * 747796405u + tid.y * 2891336453u + 2654435769u;\n" +
                                    "    for (uint i = 0u; i < " + iters.ToString(CultureInfo.InvariantCulture) + "u; i++) {\n" +
                                    "        v = v * 1664525u + 1013904223u;\n" +
                                    "        v ^= (v >> 13);\n" +
                                    "        v = v * 2246822519u;\n" +
                                    "    }\n" +
                                    "    g_out[tid.y * 1920u + tid.x] = v;\n" +
                                    "}\n";
                                pSrcHlsl = Marshal.StringToHGlobalAnsi(hlsl);
                                StageFile("compute_d3d_compile");
                                compileHr = compile(pSrcHlsl, (UIntPtr)hlsl.Length, "gpu_stress_d3d12.hlsl", IntPtr.Zero, IntPtr.Zero,
                                                    "main", "cs_5_0", 0u, 0u, out pCode, out pErr);
                                if (compileHr != 0 || pCode == IntPtr.Zero) {
                                    note = "compute_fallback=compile_hr_" + Hx(compileHr);
                                } else {
                                    IntPtr codePtr = GetFn<BlobPtrFn>(pCode, 3)(pCode);
                                    UIntPtr codeLen = GetFn<BlobSizeFn>(pCode, 4)(pCode);

                                    /* D3D12_ROOT_PARAMETER (8-byte aligned, x64/ARM64):
                                       ParameterType=4 (UAV) @0; union @8: ShaderRegister @8, RegisterSpace @12;
                                       ShaderVisibility=ALL(0) @24; sizeof=32 (allocate 40 for safety). */
                                    pRootParam = ZeroBuf(40);
                                    Put32(pRootParam, 0, 4);
                                    Put32(pRootParam, 8, 0);
                                    Put32(pRootParam, 12, 0);
                                    Put32(pRootParam, 24, 0);
                                    pRootDesc = ZeroBuf(40);
                                    Put32(pRootDesc, 0, 1);
                                    Put64(pRootDesc, 8, pRootParam.ToInt64());
                                    Put32(pRootDesc, 16, 0);
                                    Put64(pRootDesc, 24, 0);
                                    Put32(pRootDesc, 32, 0);

                                    StageFile("serialize_root_signature");
                                    sigHr = D3D12SerializeRootSignature(pRootDesc, 1, out pSigBlob, out pSigErr);
                                    if (sigHr != 0 || pSigBlob == IntPtr.Zero) {
                                        note = "compute_fallback=sig_hr_" + Hx(sigHr);
                                    } else {
                                        IntPtr sigPtr = GetFn<BlobPtrFn>(pSigBlob, 3)(pSigBlob);
                                        UIntPtr sigLen = GetFn<BlobSizeFn>(pSigBlob, 4)(pSigBlob);
                                        Guid iidRoot = new Guid("c54a6b66-72df-4ee8-8be5-a946a1429214");
                                        StageFile("create_root_signature");
                                        rootHr = GetFn<CreateRootSigFn>(dev, 16)(dev, 0u, sigPtr, sigLen, ref iidRoot, out rootSig);
                                        if (rootHr != 0 || rootSig == IntPtr.Zero) {
                                            note = "compute_fallback=root_hr_" + Hx(rootHr);
                                        } else {
                                            pPsoDesc = ZeroBuf(56);
                                            Put64(pPsoDesc, 0, rootSig.ToInt64());
                                            Put64(pPsoDesc, 8, codePtr.ToInt64());
                                            Put64(pPsoDesc, 16, (long)codeLen.ToUInt64());
                                            Put32(pPsoDesc, 24, 0);
                                            Put64(pPsoDesc, 32, 0);
                                            Put64(pPsoDesc, 40, 0);
                                            Put32(pPsoDesc, 48, 0);
                                            Guid iidPso = new Guid("765a30f3-f624-4c6f-a828-ace948622445");
                                            StageFile("create_compute_pipeline_state");
                                            psoHr = GetFn<CreateComputePsoFn>(dev, 11)(dev, pPsoDesc, ref iidPso, out csPso);
                                            if (psoHr == 0 && csPso != IntPtr.Zero) { mode = "compute"; }
                                            else { note = "compute_fallback=pso_hr_" + Hx(psoHr); }
                                        }
                                    }
                                }
                            }
                        }
                    } catch (Exception exC) {
                        note = "compute_fallback=exc_" + Clean(exC.GetType().Name + ":" + exC.Message);
                        if (csPso != IntPtr.Zero) { Rel(csPso); csPso = IntPtr.Zero; }
                        if (rootSig != IntPtr.Zero) { Rel(rootSig); rootSig = IntPtr.Zero; }
                        mode = "failed";
                    }
                }
                if (mode != "compute" && ready) mode = "clear_only";

                /* ---- continuous per-frame loop with GPU fence wait per frame ---- */
                if ((mode == "compute" || mode == "clear_only") && ready) {
                    bool useCompute = (mode == "compute");
                    ulong gpuVa = 0UL;
                    if (useCompute) gpuVa = GetFn<GetGpuVaFn>(uavRes, 11)(uavRes);
                    /* cache hot-path delegates once so per-frame timing has no marshaling/delegate alloc overhead */
                    ResetAllocFn fnResetAlloc = GetFn<ResetAllocFn>(alloc, 8);
                    ResetListFn fnResetList = GetFn<ResetListFn>(cl, 10);
                    OMSetRtvFn fnOmSet = GetFn<OMSetRtvFn>(cl, 46);
                    ClearRtvFn fnClear = GetFn<ClearRtvFn>(cl, 48);
                    CloseFn fnClose = GetFn<CloseFn>(cl, 9);
                    ExecuteListsFn fnExec = GetFn<ExecuteListsFn>(queue, 10);
                    SignalFn fnSignal = GetFn<SignalFn>(queue, 14);
                    GetFenceValueFn fnGetFence = GetFn<GetFenceValueFn>(fence, 8);
                    GetRemovedFn fnGetRemoved = GetFn<GetRemovedFn>(dev, 37);
                    BarrierFn fnBarrier = GetFn<BarrierFn>(cl, 26);
                    SetComputeRootSigFn fnSetRoot = null;
                    SetPipelineStateFn fnSetPso = null;
                    SetComputeRootUavFn fnSetUav = null;
                    DispatchFn fnDispatch = null;
                    if (useCompute) {
                        fnSetRoot = GetFn<SetComputeRootSigFn>(cl, 29);
                        fnSetPso = GetFn<SetPipelineStateFn>(cl, 25);
                        fnSetUav = GetFn<SetComputeRootUavFn>(cl, 41);
                        fnDispatch = GetFn<DispatchFn>(cl, 14);
                    }
                    rtvArr = ZeroBuf(IntPtr.Size);
                    Marshal.WriteIntPtr(rtvArr, 0, rtvHandle);
                    colorBuf = ZeroBuf(16);
                    clBuf = ZeroBuf(IntPtr.Size);
                    barrierBuf = ZeroBuf(32);
                    Put32(barrierBuf, 0, 0);
                    Put32(barrierBuf, 4, 0);
                    Marshal.WriteIntPtr(barrierBuf, 8, uavRes);
                    Put32(barrierBuf, 16, 0);
                    Put32(barrierBuf, 20, 0);
                    Put32(barrierBuf, 24, 8);

                    long freq = Stopwatch.Frequency;
                    double durMs = (double)durationMs;
                    ulong fenceVal = 0UL;
                    long loopStart = 0;
                    int totalFrames = 0;
                    bool uavTransitioned = !useCompute;
                    bool aborted = false;
                    float[] cols = new float[4];
                    float lastR = 0.25f, lastG = 0.5f, lastB = 0.75f;
                    StageFile("frame_loop_enter");
                    /* CreateCommandList opens cl in recording state; close once before first Reset(alloc/cl). */
                    fnClose(cl);

                    while (!aborted) {
                        bool isTimed = (totalFrames >= warmupTarget);
                        if (isTimed && loopStart == 0) loopStart = Stopwatch.GetTimestamp();
                        long t0 = Stopwatch.GetTimestamp();

                        StageMem("frame_reset_alloc");
                        int hr = fnResetAlloc(alloc);
                        if (hr != 0) { lastHr = hr; aborted = true; break; }
                        StageMem("frame_reset_list");
                        hr = fnResetList(cl, alloc, useCompute ? csPso : IntPtr.Zero);
                        if (hr != 0) { lastHr = hr; aborted = true; break; }

                        StageMem("frame_om_set_rtv");
                        fnOmSet(cl, 1u, rtvArr, 0, IntPtr.Zero);
                        float r = 0.20f + ((totalFrames & 7) * 0.08f);
                        float g = 0.35f + ((totalFrames & 3) * 0.10f);
                        float b = 0.60f + ((totalFrames & 1) * 0.15f);
                        if (useCompute) {
                            if (!uavTransitioned) {
                                StageMem("frame_barrier_uav_transition");
                                fnBarrier(cl, 1u, barrierBuf);
                                uavTransitioned = true;
                            }
                            cols[0] = r; cols[1] = g; cols[2] = b; cols[3] = 1.0f;
                            Marshal.Copy(cols, 0, colorBuf, 4);
                            StageMem("frame_clear_rtv");
                            fnClear(cl, rtvHandle, colorBuf, 0u, IntPtr.Zero);
                            StageMem("frame_set_root_signature");
                            fnSetRoot(cl, rootSig);
                            StageMem("frame_set_pipeline_state");
                            fnSetPso(cl, csPso);
                            StageMem("frame_set_root_uav");
                            fnSetUav(cl, 0u, gpuVa);
                            StageMem("frame_dispatch");
                            fnDispatch(cl, 240u, 135u, 1u);
                            lastR = r; lastG = g; lastB = b;
                        } else {
                            for (int p = 0; p < 24; p++) {
                                float cr = r + (p & 7) * 0.01f;
                                float cg = g + (p & 3) * 0.01f;
                                float cb = b + (p & 1) * 0.01f;
                                cols[0] = cr; cols[1] = cg; cols[2] = cb; cols[3] = 1.0f;
                                Marshal.Copy(cols, 0, colorBuf, 4);
                                StageMem("frame_clear_rtv");
                                fnClear(cl, rtvHandle, colorBuf, 0u, IntPtr.Zero);
                                lastR = cr; lastG = cg; lastB = cb;
                            }
                        }

                        StageMem("frame_close");
                        hr = fnClose(cl);
                        if (hr != 0) { lastHr = hr; aborted = true; break; }
                        Marshal.WriteIntPtr(clBuf, 0, cl);
                        StageMem("frame_execute_lists");
                        fnExec(queue, 1u, clBuf);

                        fenceVal++;
                        StageMem("frame_signal");
                        hr = fnSignal(queue, fence, fenceVal);
                        if (hr != 0) { lastHr = hr; aborted = true; break; }

                        StageMem("frame_wait_fence");
                        long waitStart = Stopwatch.GetTimestamp();
                        bool okFence = false;
                        while (true) {
                            ulong cv = fnGetFence(fence);
                            if (cv >= fenceVal) { okFence = true; break; }
                            if ((Stopwatch.GetTimestamp() - waitStart) * 1000.0 / freq > 3000.0) {
                                fenceTimeout = 1;
                                timeouts++;
                                break;
                            }
                            Thread.SpinWait(16);
                        }
                        if (!okFence) { aborted = true; break; }

                        long t1 = Stopwatch.GetTimestamp();
                        double us = (t1 - t0) * 1000000.0 / freq;
                        if (totalFrames < warmupTarget) {
                            warmup++;
                        } else {
                            if (frameUs.Count < maxFrames) frameUs.Add((long)Math.Round(us));
                            frames++;
                            if ((frames & 31) == 0) {
                                int rem = fnGetRemoved(dev);
                                if (rem != 0) { removed = rem; removedSeen = 1; aborted = true; break; }
                            }
                        }
                        totalFrames++;
                        if (isTimed) {
                            double elMs = (Stopwatch.GetTimestamp() - loopStart) * 1000.0 / freq;
                            wallMs = elMs;
                            if (elMs >= durMs || frameUs.Count >= maxFrames) break;
                        }
                        if (totalFrames > 400000) break;
                    }

                    /* ---- post-loop 64x64 readback sanity check ---- */
                    StageFile("post_loop_readback");
                    if (!aborted && hrRb == 0 && rbRes != IntPtr.Zero) {
                        int hr = fnResetAlloc(alloc);
                        if (hr == 0) hr = fnResetList(cl, alloc, IntPtr.Zero);
                        if (hr == 0) {
                            IntPtr b2 = ZeroBuf(32);
                            Put32(b2, 0, 0); Put32(b2, 4, 0);
                            Marshal.WriteIntPtr(b2, 8, rtRes);
                            Put32(b2, 16, 0); Put32(b2, 20, 4); Put32(b2, 24, 0x800);
                            StageMem("readback_barrier");
                            fnBarrier(cl, 1u, b2);

                            dstLoc = ZeroBuf(48);
                            Marshal.WriteIntPtr(dstLoc, 0, rbRes);
                            Put32(dstLoc, 8, 1);
                            Put64(dstLoc, 16, 0);
                            Put32(dstLoc, 24, 28);
                            Put32(dstLoc, 28, 64);
                            Put32(dstLoc, 32, 64);
                            Put32(dstLoc, 36, 1);
                            Put32(dstLoc, 40, 256);

                            srcLoc = ZeroBuf(48);
                            Marshal.WriteIntPtr(srcLoc, 0, rtRes);
                            Put32(srcLoc, 8, 0);
                            Put32(srcLoc, 16, 0);

                            srcBox = ZeroBuf(24);
                            Put32(srcBox, 0, 0); Put32(srcBox, 4, 0); Put32(srcBox, 8, 0);
                            Put32(srcBox, 12, 64); Put32(srcBox, 16, 64); Put32(srcBox, 20, 1);

                            StageMem("readback_copy_texture_region");
                            GetFn<CopyTexFn>(cl, 16)(cl, dstLoc, 0u, 0u, 0u, srcLoc, srcBox);
                            StageMem("readback_close");
                            int hrC = fnClose(cl);
                            if (hrC == 0) {
                                Marshal.WriteIntPtr(clBuf, 0, cl);
                                StageMem("readback_execute_lists");
                                fnExec(queue, 1u, clBuf);
                                fenceVal++;
                                StageMem("readback_signal");
                                if (fnSignal(queue, fence, fenceVal) == 0) {
                                    StageMem("readback_wait_fence");
                                    long ws = Stopwatch.GetTimestamp();
                                    bool ok = false;
                                    while (true) {
                                        ulong cv = fnGetFence(fence);
                                        if (cv >= fenceVal) { ok = true; break; }
                                        if ((Stopwatch.GetTimestamp() - ws) * 1000.0 / freq > 3000.0) break;
                                        Thread.SpinWait(16);
                                    }
                                    if (ok) {
                                        IntPtr data = IntPtr.Zero;
                                        StageMem("readback_map");
                                        int hrMap = GetFn<MapFn>(rbRes, 8)(rbRes, 0u, IntPtr.Zero, out data);
                                        if (hrMap == 0 && data != IntPtr.Zero) {
                                            int b0 = Marshal.ReadByte(data, 0);
                                            int b1 = Marshal.ReadByte(data, 1);
                                            int b2v = Marshal.ReadByte(data, 2);
                                            int b3 = Marshal.ReadByte(data, 3);
                                            readbackRgba = b0 + "," + b1 + "," + b2v + "," + b3;
                                            StageMem("readback_unmap");
                                            GetFn<UnmapFn>(rbRes, 9)(rbRes, 0u, IntPtr.Zero);
                                            int er = (int)(lastR * 255.0f + 0.5f);
                                            int eg = (int)(lastG * 255.0f + 0.5f);
                                            int eb = (int)(lastB * 255.0f + 0.5f);
                                            if (b3 >= 253 && Math.Abs(b0 - er) <= 4 && Math.Abs(b1 - eg) <= 4 && Math.Abs(b2v - eb) <= 4)
                                                readbackOk = 1;
                                        }
                                    }
                                }
                            }
                            FreeIf(b2);
                        }
                    }
                    StageMem("get_device_removed_reason");
                    removed = fnGetRemoved(dev);
                    if (removed != 0) removedSeen = 1;
                }
            }
        } catch (Exception ex) {
            exc = ex.GetType().Name + ":" + Clean(ex.Message);
        }

        string stageReport = g_Stage;
        StageFile("cleanup_release");
        Rel(rbRes); Rel(rtRes); Rel(uavRes); Rel(rootSig); Rel(csPso);
        Rel(cl); Rel(alloc); Rel(queue); Rel(heap); Rel(fence); Rel(dev);
        Rel(pCode); Rel(pErr); Rel(pSigBlob); Rel(pSigErr);
        if (hComp != IntPtr.Zero) { try { FreeLibrary(hComp); } catch { } }
        FreeIf(qDesc); FreeIf(hpDef); FreeIf(hpRb); FreeIf(rdRt); FreeIf(rdRb); FreeIf(rdUav);
        FreeIf(heapDesc); FreeIf(rtvArr); FreeIf(colorBuf); FreeIf(barrierBuf);
        FreeIf(dstLoc); FreeIf(srcLoc); FreeIf(srcBox); FreeIf(clBuf);
        FreeIf(pRootParam); FreeIf(pRootDesc); FreeIf(pPsoDesc); FreeIf(pSrcHlsl);
        StageFile("bench_done");

        StringBuilder fr = new StringBuilder();
        for (int i = 0; i < frameUs.Count; i++) {
            if (i > 0) fr.Append(',');
            fr.Append(frameUs[i].ToString(CultureInfo.InvariantCulture));
        }
        return "mode=" + mode +
               "|device_hr=" + Hx(hrDev) + "|min_fl=0x" + ((uint)minFl).ToString("X4") +
               "|used=" + used + "|adapter=" + Clean(adesc) +
               "|queue_hr=" + Hx(hrQ) + "|alloc_hr=" + Hx(hrA) + "|list_hr=" + Hx(hrL) +
               "|heap_hr=" + Hx(hrH) + "|rt_res_hr=" + Hx(hrRt) + "|rb_res_hr=" + Hx(hrRb) +
               "|uav_res_hr=" + Hx(hrUavRes) + "|rtv=" + rtvOk + "|fence_hr=" + Hx(hrFence) +
               "|compile_hr=" + Hx(compileHr) + "|sig_hr=" + Hx(sigHr) + "|root_hr=" + Hx(rootHr) +
               "|pso_hr=" + Hx(psoHr) +
               "|warmup=" + warmup + "|frames=" + frames +
               "|wall_ms=" + wallMs.ToString("F1", CultureInfo.InvariantCulture) +
               "|fence_timeout=" + fenceTimeout + "|timeouts=" + timeouts +
               "|removed_hr=" + Hx(removed) + "|removed_seen=" + removedSeen +
               "|readback_rgba=" + Clean(readbackRgba) + "|readback_ok=" + readbackOk +
               "|last_hr=" + Hx(lastHr) + "|stage=" + Clean(stageReport) +
               "|exc=" + Clean(exc) + "|note=" + Clean(note) +
               "|frame_us=" + fr.ToString();
    }
}
'@

  $out.cs_compile_ok = 0
  $out.cs_compile_err = ''
  try {
    if (-not ('GpuStressV1Api' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp }
    $out.cs_compile_ok = 1
  } catch {
    $out.cs_compile_err = $_.Exception.Message
  }

  # ---- run benchmark asynchronously while sampling log DURING load ----
  $durationMs = [int](__DURATION_S__ * 1000)
  $iters = [int]__ITERS__
  $benchRaw = 'ERR'
  $duringSamples = New-Object 'System.Collections.Generic.List[object]'
  $duringLinesAll = New-Object 'System.Collections.Generic.List[string]'
  $benchStarted = Get-Date
  $stagePath = 'C:\Users\Public\gpu_stress_stage.txt'
  $out.stage_file = ''
  try { if (Test-Path -LiteralPath $stagePath) { Remove-Item -LiteralPath $stagePath -Force -ErrorAction SilentlyContinue } } catch { }

  if ($out.cs_compile_ok -eq 1) {
    try {
      [GpuStressV1Api]::Start($durationMs, $iters)
      $maxWaitMs = $durationMs + 45000
      while (-not [GpuStressV1Api]::IsFinished()) {
        Start-Sleep -Milliseconds 800
        $el = [int]((Get-Date) - $benchStarted).TotalMilliseconds
        $txt = Read-TailShared $logPath 262144
        $nextMap = @{}
        $newLines = @(Get-LogDiff $txt $counts ([ref]$nextMap))
        $counts = $nextMap
        $rel = @($newLines | Where-Object { $_ -match $filterRe })
        foreach ($ln in $rel) { $duringLinesAll.Add($ln) }
        if ($rel.Count -gt 0) {
          $take = @($rel | Select-Object -Last 80)
          $duringSamples.Add([ordered]@{ t_ms = $el; size = (Get-LogMeta $logPath).size; lines = @($take) })
        }
        if ($el -gt $maxWaitMs) { $benchRaw = 'fatal=1|mode=timeout|exc=timeout_waiting_benchmark'; break }
      }
      if ($benchRaw -eq 'ERR') { $benchRaw = [string][GpuStressV1Api]::GetResult() }
    } catch {
      $benchRaw = 'fatal=1|mode=exc|exc=' + $_.Exception.Message
    }
  } else {
    $benchRaw = 'fatal=1|mode=cs_compile_failed|exc=cs_compile_failed'
  }
  $out.bench = $benchRaw
  try {
    if (Test-Path -LiteralPath $stagePath) {
      $out.stage_file = ([IO.File]::ReadAllText($stagePath, [Text.Encoding]::UTF8)).Trim()
    }
  } catch { }
  $out.during = [ordered]@{ samples = @($duringSamples.ToArray()); lines = @($duringLinesAll.ToArray()) }

  # ---- immediate post-load snapshot (still part of load window) ----
  $postLoadLines = New-Object 'System.Collections.Generic.List[string]'
  $postTxt = Read-TailShared $logPath 262144
  $nextMapPost = @{}
  $postNew = @(Get-LogDiff $postTxt $counts ([ref]$nextMapPost))
  $counts = $nextMapPost
  foreach ($ln in $postNew) {
    if ($ln -match $filterRe) { $postLoadLines.Add($ln) }
  }
  $out.post_load = [ordered]@{ lines = @($postLoadLines.ToArray()) }

  # ---- POST-LOAD idle wait: verify devfreq drop back to 231MHz ----
  $afterSamples = New-Object 'System.Collections.Generic.List[object]'
  $afterLinesAll = New-Object 'System.Collections.Generic.List[string]'
  $idleSeen = 0
  $idleWaitMs = 0
  $loadEnd = Get-Date
  $maxIdleMs = 12000
  while ($true) {
    Start-Sleep -Milliseconds 500
    $elIdle = [int]((Get-Date) - $loadEnd).TotalMilliseconds
    $txt = Read-TailShared $logPath 262144
    $nextMap = @{}
    $newLines = @(Get-LogDiff $txt $counts ([ref]$nextMap))
    $counts = $nextMap
    $rel = @($newLines | Where-Object { $_ -match $filterRe })
    foreach ($ln in $rel) { $afterLinesAll.Add($ln) }
    if ($rel.Count -gt 0) {
      $take = @($rel | Select-Object -Last 80)
      $afterSamples.Add([ordered]@{ t_ms = $elIdle; size = (Get-LogMeta $logPath).size; lines = @($take) })
    }
    if ($idleSeen -eq 0) {
      foreach ($ln in $rel) {
        if ($ln -match '231MHz') { $idleSeen = 1; $idleWaitMs = $elIdle; break }
      }
    }
    if ($idleSeen -eq 1) { break }
    if ($elIdle -ge $maxIdleMs) { $idleWaitMs = $elIdle; break }
  }
  $out.idle_seen_ps = $idleSeen
  $out.idle_wait_ms_ps = $idleWaitMs
  $out.after = [ordered]@{ samples = @($afterSamples.ToArray()); lines = @($afterLinesAll.ToArray()); idle_231_seen = $idleSeen; idle_wait_ms = $idleWaitMs }

  # ---- crash log metadata after load ----
  $out.crash_after = Get-LogMeta $crashPath

  # ---- System events since test start (WHEA / BugCheck / Display TDR) ----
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
  $out.events_since = @($evF | ForEach-Object {
    "$($_.TimeCreated.ToString('yyyy-MM-dd HH:mm:ss'))|$($_.Id)|$($_.Level)|$($_.ProviderName)|$(BriefEvt ([string]$_.Message) 160)"
  })

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__GPUST_B64__' + $b64 + '__GPUST_END__')
}
'''


def build_remote_script(duration_s: float, iters: int) -> str:
    """Instantiate the remote PowerShell/C# stress script with numeric params."""
    dur = float(duration_s)
    it = int(iters)
    if not math.isfinite(dur) or dur <= 0:
        raise ValueError("duration_s must be > 0")
    if it < 1:
        raise ValueError("iters must be >= 1")
    return (
        STRESS_PS
        .replace("__DURATION_S__", f"{dur:.3f}")
        .replace("__ITERS__", str(it))
    )


# ==========================================================================
# HTTP helpers (force ProxyHandler({}))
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


def tablet_post(ip: str, ps_script: str, timeout: float = REQUEST_TIMEOUT,
                want_marker: bool = False) -> str:
    """POST to /run, falling back to / for older listeners."""
    last_err: Exception | None = None
    for path in (ENDPOINT_PATH, FALLBACK_PATH):
        try:
            raw = _post_path(ip, path, ps_script, timeout)
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code in (404, 405, 501):
                continue
            raise
        if want_marker and not RESULT_MARKER_RE.search(raw) and path == ENDPOINT_PATH:
            last_err = RuntimeError("no payload marker from /run")
            continue
        return raw
    if last_err is not None:
        raise last_err
    raise RuntimeError("no reachable HTTP path")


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
    if probe_tablet(DEFAULT_IP):
        return DEFAULT_IP
    print(f"[*] {DEFAULT_IP}:{TABLET_PORT} unreachable, scanning {SUBNET_PREFIX}1..254 ...", flush=True)
    found = scan_tablets()
    if not found:
        raise SystemExit(
            f"[ERROR] No tablet found on {SUBNET_PREFIX}1..254:{TABLET_PORT} (use --ip to specify)"
        )
    print(f"[+] Found tablet: {', '.join(found)}", flush=True)
    return found[0]


def collect_payload(ip: str, duration_s: float, iters: int,
                    timeout: float) -> dict[str, Any]:
    raw = tablet_post(ip, build_remote_script(duration_s, iters), timeout=timeout, want_marker=True)
    m = RESULT_MARKER_RE.search(raw)
    if not m:
        snippet = raw.strip().replace("\r", " ").replace("\n", " | ")[:600]
        # Hard native crash (e.g. REMOTE_DBG_CHILD_EXIT=0xC0000005) kills the child before JSON is
        # printed; read the on-tablet stage checkpoint file to report the exact faulting call.
        stage_hint = ""
        try:
            st = tablet_post(
                ip,
                "if (Test-Path -LiteralPath 'C:\\Users\\Public\\gpu_stress_stage.txt') "
                "{ [IO.File]::ReadAllText('C:\\Users\\Public\\gpu_stress_stage.txt') }\n",
                timeout=5,
            )
            st = " ".join(st.split())[-120:]
            if st:
                stage_hint = f" | last_stage_file={st}"
        except Exception:
            pass
        raise RuntimeError(f"stress payload unparseable: {snippet}{stage_hint}")
    b64 = re.sub(r"\s+", "", m.group(1))
    data = json.loads(base64.b64decode(b64).decode("utf-8"))
    if not isinstance(data, dict):
        raise RuntimeError("stress payload JSON is not an object")
    return data


# ==========================================================================
# Small parsing helpers
# ==========================================================================
def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    return [v]


def int_safe(v: Any, base: int = 10) -> int | None:
    if v is None:
        return None
    if isinstance(v, bool):
        return int(v)
    if isinstance(v, int):
        return v
    s = str(v).strip()
    if not s:
        return None
    try:
        if s.lower().startswith("0x"):
            return int(s, 16)
        return int(s, base)
    except Exception:
        return None


def parse_hex(v: Any) -> int | None:
    if v is None:
        return None
    s = str(v).strip()
    if not s:
        return None
    try:
        if s.lower().startswith("0x"):
            return int(s, 16)
        return int(s, 16)
    except Exception:
        return None


def is_zero_hex(v: Any) -> bool:
    h = parse_hex(v)
    return h == 0


def parse_kv(raw: str) -> dict[str, str]:
    d: dict[str, str] = {}
    for part in str(raw or "").split("|"):
        if "=" in part:
            k, v = part.split("=", 1)
            d[k.strip()] = v.strip()
    return d


def _extract_lines(section: Any) -> list[str]:
    """Extract log lines from a payload section (dict/lines/samples/list/str)."""
    if section is None:
        return []
    if isinstance(section, str):
        return [ln.strip() for ln in section.splitlines() if ln.strip()]
    if isinstance(section, dict):
        out: list[str] = []
        for ln in as_list(section.get("lines")):
            if isinstance(ln, str) and ln.strip():
                out.append(ln.strip())
        if not out:
            for smp in as_list(section.get("samples")):
                if isinstance(smp, dict):
                    for ln in as_list(smp.get("lines")):
                        if isinstance(ln, str) and ln.strip():
                            out.append(ln.strip())
        return out
    if isinstance(section, list):
        return [str(x).strip() for x in section if str(x).strip()]
    return []


# ==========================================================================
# Frame-time math (Avg / Median / P95 / P99 / 1% Low / Max hitch)
# ==========================================================================
def percentile_linear(sorted_vals: list[float], p: float) -> float:
    """Linear-interpolated percentile (numpy/Excel PERCENTILE.INC style), p in [0, 100]."""
    n = len(sorted_vals)
    if n <= 0:
        raise ValueError("percentile requires non-empty list")
    if n == 1:
        return float(sorted_vals[0])
    rank = (n - 1) * (p / 100.0)
    lo = int(math.floor(rank))
    hi = int(math.ceil(rank))
    if lo == hi:
        return float(sorted_vals[lo])
    frac = rank - lo
    return float(sorted_vals[lo] + (sorted_vals[hi] - sorted_vals[lo]) * frac)


def compute_frame_stats(frame_ms: list[float]) -> dict[str, Any] | None:
    """Compute Avg FPS, Median/P95/P99 frame time, 1% Low FPS and Max hitch."""
    vals = [float(x) for x in frame_ms if x is not None and math.isfinite(float(x)) and float(x) > 0.0]
    if not vals:
        return None
    vals.sort()
    n = len(vals)
    total = sum(vals)
    avg_ms = total / n
    median_ms = percentile_linear(vals, 50.0)
    p95_ms = percentile_linear(vals, 95.0)
    p99_ms = percentile_linear(vals, 99.0)
    max_hitch_ms = vals[-1]
    slow_k = max(1, int(math.ceil(n * 0.01)))
    slow_mean = sum(vals[-slow_k:]) / slow_k
    hitches50 = sum(1 for x in vals if x > 50.0)
    return {
        "n": n,
        "avg_ms": avg_ms,
        "avg_fps": 1000.0 / avg_ms if avg_ms > 0 else 0.0,
        "median_ms": median_ms,
        "p95_ms": p95_ms,
        "p95_fps": 1000.0 / p95_ms if p95_ms > 0 else 0.0,
        "p99_ms": p99_ms,
        "one_pct_low_fps": 1000.0 / p99_ms if p99_ms > 0 else 0.0,
        "one_pct_low_avg_fps": 1000.0 / slow_mean if slow_mean > 0 else 0.0,
        "max_hitch_ms": max_hitch_ms,
        "min_ms": vals[0],
        "slowest_1pct_n": slow_k,
        "hitches_gt_50ms": hitches50,
    }


def extract_frame_ms(us_csv: Any) -> list[float]:
    if us_csv is None:
        return []
    if isinstance(us_csv, (list, tuple)):
        items = us_csv
    else:
        items = str(us_csv).split(",")
    out: list[float] = []
    for it in items:
        s = str(it).strip()
        if not s:
            continue
        try:
            us = float(s)
        except Exception:
            continue
        if us > 0 and math.isfinite(us):
            out.append(us / 1000.0)
    return out


def parse_bench_result(raw: Any) -> dict[str, Any]:
    kv = parse_kv(str(raw or ""))
    frame_ms = extract_frame_ms(kv.get("frame_us"))
    return {
        "raw": str(raw or ""),
        "kv": kv,
        "mode": kv.get("mode", "failed") or "failed",
        "fatal": kv.get("fatal", "0") == "1",
        "adapter": kv.get("adapter", ""),
        "used": kv.get("used", ""),
        "min_fl": kv.get("min_fl", ""),
        "device_hr": kv.get("device_hr", ""),
        "device_ok": is_zero_hex(kv.get("device_hr")),
        "queue_hr": kv.get("queue_hr", ""),
        "alloc_hr": kv.get("alloc_hr", ""),
        "list_hr": kv.get("list_hr", ""),
        "heap_hr": kv.get("heap_hr", ""),
        "rt_res_hr": kv.get("rt_res_hr", ""),
        "rb_res_hr": kv.get("rb_res_hr", ""),
        "uav_res_hr": kv.get("uav_res_hr", ""),
        "rtv": int_safe(kv.get("rtv")) or 0,
        "fence_hr": kv.get("fence_hr", ""),
        "compile_hr": kv.get("compile_hr", ""),
        "sig_hr": kv.get("sig_hr", ""),
        "root_hr": kv.get("root_hr", ""),
        "pso_hr": kv.get("pso_hr", ""),
        "warmup": int_safe(kv.get("warmup")) or 0,
        "frames": int_safe(kv.get("frames")) or 0,
        "wall_ms": float(kv.get("wall_ms") or 0.0) if _is_float(kv.get("wall_ms")) else 0.0,
        "fence_timeout": int_safe(kv.get("fence_timeout")) or 0,
        "timeouts": int_safe(kv.get("timeouts")) or 0,
        "removed_hr": kv.get("removed_hr", ""),
        "removed_hr_int": parse_hex(kv.get("removed_hr")) or 0,
        "removed_seen": int_safe(kv.get("removed_seen")) or 0,
        "readback_rgba": kv.get("readback_rgba", "-"),
        "readback_ok": int_safe(kv.get("readback_ok")) or 0,
        "last_hr": kv.get("last_hr", ""),
        "last_hr_int": parse_hex(kv.get("last_hr")) or 0,
        "stage": kv.get("stage", ""),
        "exc": kv.get("exc", ""),
        "note": kv.get("note", ""),
        "frame_ms": frame_ms,
        "stats": compute_frame_stats(frame_ms),
    }


def _is_float(v: Any) -> bool:
    try:
        float(str(v).strip())
        return True
    except Exception:
        return False


# ==========================================================================
# adreno750.log parser (devfreq / thermal / MPO3 / stability)
# ==========================================================================
RE_DRIVER_VERSION = re.compile(r"Adreno\s+750\s+WDDM\b.*?KMD\s+v(\d+(?:\.\d+)+)", re.IGNORECASE)
RE_TGPU_GEN = re.compile(r"Tgpu=(-?\d+)(mC|C)?", re.IGNORECASE)

# Legacy: "hw: devfreq simple_ondemand busy=15% Tgpu=41C cool=0 -> opp=11 (903MHz)"
RE_DEVFREQ_LEGACY = re.compile(
    r"devfreq\s+simple_ondemand\b.*?\bbusy=(\d+)%.*?\bTgpu=(-?\d+)(mC|C)?\b.*?\bcool=(\d+)\b"
    r".*?->\s*opp=(\d+)\s*\((\d+)\s*MHz\)",
    re.IGNORECASE,
)
# v1.2.6.x: "hw: devfreq ondemand opp 1(310MHz)->11(903MHz) busy=72% sub=5/50ms Tgpu=47C cool=0 votes=33"
RE_DEVFREQ_NEW = re.compile(
    r"devfreq\s+([A-Za-z0-9_]+)\s+opp\s+(\d+)\((\d+)MHz\)->(\d+)\((\d+)MHz\)"
    r"\s+busy=(\d+)%\s+sub=(\d+)/(\d+)ms\s+Tgpu=(-?\d+)(mC|C)?\s+cool=(\d+)\s+votes=(\d+)",
    re.IGNORECASE,
)
# "hw: thermal throttle Tgpu=52C cool=1 -> opp=10 (834MHz)"
RE_THERMAL_THROTTLE = re.compile(
    r"thermal throttle\s+Tgpu=(-?\d+)(mC|C)?\s+cool=(\d+)\s+->\s+opp=(\d+)\s+\((\d+)MHz\)",
    re.IGNORECASE,
)
# "hw: GPU inactive (612ms) -> 231MHz bw=1 Tgpu=45C cool=1 drops=1"
RE_GPU_INACTIVE = re.compile(
    r"GPU inactive\s+\((\d+)ms\)\s+->\s+(\d+)MHz\s+bw=(\d+)\s+Tgpu=(-?\d+)(mC|C)?\s+cool=(\d+)\s+drops=(\d+)",
    re.IGNORECASE,
)

RE_MPO_STATE = re.compile(
    r"MPO3 state active=(-?\d+)\s+commits=(\d+)\s+iflips=(\d+)\s+multi=(\d+)",
    re.IGNORECASE,
)
RE_MPO_HW_COMMIT = re.compile(r"MPO3 HW commit #(\d+)", re.IGNORECASE)
RE_MPO_UBWC_PAREN = re.compile(r"ubwc=0x([0-9a-fA-F]+)\s*\(tot=(\d+)\s+err=(\d+)\)", re.IGNORECASE)
RE_MPO_UBWC_PLAIN = re.compile(r"ubwc=0x([0-9a-fA-F]+)\b.*?\berr=(\d+)\b", re.IGNORECASE)
RE_MPO_IFLIP = re.compile(r"iflip=(\d+)\s*\(tot=(\d+)\)", re.IGNORECASE)
RE_MPO_TOP0UDR = re.compile(r"top0Udr=0x([0-9a-fA-F]+)", re.IGNORECASE)
RE_MPO_STAGES = re.compile(r"\bstages=(\d+)", re.IGNORECASE)
RE_MPO_PIPES = re.compile(r"\bpipes=(\d+)", re.IGNORECASE)
RE_MPO_SC = re.compile(r"\bsc=(\d+)", re.IGNORECASE)
RE_MPO_RECONFIG = re.compile(r"\breconfig=(\d+)", re.IGNORECASE)
RE_MPO_MULTITOT = re.compile(r"\bmultiTot=(\d+)", re.IGNORECASE)
RE_MPO_SW = re.compile(r"\bsw=(-?\d+)\(sk=(-?\d+)\s+to=(-?\d+)\s+wrTo=(-?\d+)\)", re.IGNORECASE)
RE_UBWC_FAULT = re.compile(
    r"SSPP_UBWC_ERROR_STATUS fault!\s*new=(\d+)\s+total=(\d+)\s+last=0x([0-9a-fA-F]+)\s+lockedOut=(\d+)",
    re.IGNORECASE,
)
RE_UNDERFLOW_TEXT = re.compile(r"\bunderflow\b", re.IGNORECASE)
RE_BAD_LOG = re.compile(
    r"\bTDR\b|\btimeout\b|\bwatchdog\b|\bHANG\b|\bWHEA\b|\bBUGCHECK\b|\bABORT\b|\bcrash\b|\bfault\b"
    r"|DEVICE_REMOVED|DeviceRemoved",
    re.IGNORECASE,
)


def _norm_tgpu(val_s: str, unit: str | None) -> int | float:
    v = float(val_s)
    if unit and unit.lower() == "mc":
        v = v / 1000.0
    rv = round(v)
    if abs(v - rv) < 1e-6:
        return int(rv)
    return round(v, 2)


def log_lines(text: Any) -> list[str]:
    if text is None:
        return []
    if isinstance(text, list):
        raw = [str(x) for x in text]
    else:
        raw = str(text).splitlines()
    return [ln.strip() for ln in raw if ln and ln.strip()]


def parse_adreno_log(text: Any) -> dict[str, Any]:
    lines = log_lines(text)
    res: dict[str, Any] = {
        "lines": len(lines),
        "driver_version": None,
        "devfreq_samples": [],
        "latest_devfreq": None,
        "latest_tgpu_c": None,
        "peak_mhz": None,
        "peak_opp": None,
        "peak_tgpu_c": None,
        "thermal_throttle_count": 0,
        "cool_gt0_events": 0,
        "inactive_count": 0,
        "mpo3_commits": [],
        "mpo3_states": [],
        "mpo3_max_commit": None,
        "latest_mpo3": None,
        "ubwc_fault_count": 0,
        "ubwc_fault_total": 0,
        "ubwc_fault_last": None,
        "underflow_text_count": 0,
        "bad_lines": [],
    }
    latest_dev: dict[str, Any] | None = None
    for ln in lines:
        mv = RE_DRIVER_VERSION.search(ln)
        if mv and res["driver_version"] is None:
            res["driver_version"] = mv.group(1)

        m_leg = RE_DEVFREQ_LEGACY.search(ln)
        if m_leg:
            busy = int(m_leg.group(1))
            tgpu = _norm_tgpu(m_leg.group(2), m_leg.group(3))
            cool = int(m_leg.group(4))
            opp = int(m_leg.group(5))
            mhz = int(m_leg.group(6))
            sample = {
                "kind": "legacy",
                "tag": "simple_ondemand",
                "old_opp": opp,
                "old_mhz": mhz,
                "opp": opp,
                "mhz": mhz,
                "busy_pct": busy,
                "tgpu_c": tgpu,
                "cool": cool,
                "votes": None,
                "line": ln,
            }
            res["devfreq_samples"].append(sample)
            latest_dev = sample

        m_new = RE_DEVFREQ_NEW.search(ln)
        if m_new:
            tag = m_new.group(1)
            old_opp = int(m_new.group(2))
            old_mhz = int(m_new.group(3))
            new_opp = int(m_new.group(4))
            new_mhz = int(m_new.group(5))
            busy = int(m_new.group(6))
            sub_cnt = int(m_new.group(7))
            sub_ms = int(m_new.group(8))
            tgpu = _norm_tgpu(m_new.group(9), m_new.group(10))
            cool = int(m_new.group(11))
            votes = int(m_new.group(12))
            sample = {
                "kind": "ondemand",
                "tag": tag,
                "old_opp": old_opp,
                "old_mhz": old_mhz,
                "opp": new_opp,
                "mhz": new_mhz,
                "busy_pct": busy,
                "sub_cnt": sub_cnt,
                "sub_ms": sub_ms,
                "tgpu_c": tgpu,
                "cool": cool,
                "votes": votes,
                "line": ln,
            }
            res["devfreq_samples"].append(sample)
            latest_dev = sample

        m_th = RE_THERMAL_THROTTLE.search(ln)
        if m_th:
            tgpu = _norm_tgpu(m_th.group(1), m_th.group(2))
            cool = int(m_th.group(3))
            opp = int(m_th.group(4))
            mhz = int(m_th.group(5))
            sample = {
                "kind": "throttle",
                "tag": "thermal_throttle",
                "old_opp": None,
                "old_mhz": None,
                "opp": opp,
                "mhz": mhz,
                "busy_pct": None,
                "tgpu_c": tgpu,
                "cool": cool,
                "votes": None,
                "line": ln,
            }
            res["devfreq_samples"].append(sample)
            res["thermal_throttle_count"] += 1
            latest_dev = sample

        m_in = RE_GPU_INACTIVE.search(ln)
        if m_in:
            idle_ms = int(m_in.group(1))
            mhz = int(m_in.group(2))
            bw = int(m_in.group(3))
            tgpu = _norm_tgpu(m_in.group(4), m_in.group(5))
            cool = int(m_in.group(6))
            drops = int(m_in.group(7))
            opp_idx = OPP_MHZ.index(mhz) if mhz in OPP_MHZ else None
            sample = {
                "kind": "inactive",
                "tag": "gpu_inactive",
                "old_opp": None,
                "old_mhz": None,
                "opp": opp_idx,
                "mhz": mhz,
                "busy_pct": 0,
                "idle_ms": idle_ms,
                "bw": bw,
                "drops": drops,
                "tgpu_c": tgpu,
                "cool": cool,
                "votes": None,
                "line": ln,
            }
            res["devfreq_samples"].append(sample)
            res["inactive_count"] += 1
            latest_dev = sample

        # ---- MPO3 state ----
        m_st = RE_MPO_STATE.search(ln)
        if m_st:
            active, commits, iflips, multi = map(int, m_st.groups())
            res["mpo3_states"].append({
                "active": active, "commits": commits, "iflips": iflips, "multi": multi, "line": ln,
            })

        # ---- MPO3 HW commit ----
        m_hw = RE_MPO_HW_COMMIT.search(ln)
        if m_hw:
            commit_no = int(m_hw.group(1))
            m_ub = RE_MPO_UBWC_PAREN.search(ln)
            if m_ub:
                ubwc_mask = int(m_ub.group(1), 16)
                ubwc_tot = int(m_ub.group(2))
                ubwc_err = int(m_ub.group(3))
            else:
                m_up = RE_MPO_UBWC_PLAIN.search(ln)
                ubwc_mask = int(m_up.group(1), 16) if m_up else None
                ubwc_tot = None
                ubwc_err = int(m_up.group(2)) if m_up else None
            m_if = RE_MPO_IFLIP.search(ln)
            iflip = int(m_if.group(1)) if m_if else None
            iflip_tot = int(m_if.group(2)) if m_if else None
            m_u = RE_MPO_TOP0UDR.search(ln)
            top0_udr = int(m_u.group(1), 16) if m_u else None
            m_sw = RE_MPO_SW.search(ln)
            sw_sk = int(m_sw.group(2)) if m_sw else None
            sw_to = int(m_sw.group(3)) if m_sw else None
            sw_wr_to = int(m_sw.group(4)) if m_sw else None
            commit = {
                "commit_no": commit_no,
                "stages": int(RE_MPO_STAGES.search(ln).group(1)) if RE_MPO_STAGES.search(ln) else None,
                "pipes": int(RE_MPO_PIPES.search(ln).group(1)) if RE_MPO_PIPES.search(ln) else None,
                "sc": int(RE_MPO_SC.search(ln).group(1)) if RE_MPO_SC.search(ln) else None,
                "ubwc_mask": ubwc_mask,
                "ubwc_tot": ubwc_tot,
                "ubwc_err": ubwc_err,
                "iflip": iflip,
                "iflip_tot": iflip_tot,
                "reconfig": int(RE_MPO_RECONFIG.search(ln).group(1)) if RE_MPO_RECONFIG.search(ln) else None,
                "multi_tot": int(RE_MPO_MULTITOT.search(ln).group(1)) if RE_MPO_MULTITOT.search(ln) else None,
                "top0_udr": top0_udr,
                "sw_sk": sw_sk,
                "sw_to": sw_to,
                "sw_wr_to": sw_wr_to,
                "line": ln,
            }
            res["mpo3_commits"].append(commit)
            if res["mpo3_max_commit"] is None or commit_no > res["mpo3_max_commit"]:
                res["mpo3_max_commit"] = commit_no
                res["latest_mpo3"] = commit

        # ---- UBWC fault line ----
        m_uf = RE_UBWC_FAULT.search(ln)
        if m_uf:
            res["ubwc_fault_count"] += 1
            tot = int(m_uf.group(2))
            if tot > res["ubwc_fault_total"]:
                res["ubwc_fault_total"] = tot
            res["ubwc_fault_last"] = int(m_uf.group(3), 16)

        if RE_UNDERFLOW_TEXT.search(ln):
            res["underflow_text_count"] += 1

        # ---- Generic Tgpu (latest wins) ----
        mt = RE_TGPU_GEN.search(ln)
        if mt:
            res["latest_tgpu_c"] = _norm_tgpu(mt.group(1), mt.group(2))

        if RE_BAD_LOG.search(ln):
            res["bad_lines"].append(ln[:220])

    res["latest_devfreq"] = latest_dev
    if res["devfreq_samples"]:
        valid = [s for s in res["devfreq_samples"] if s.get("mhz") is not None]
        if valid:
            best = max(valid, key=lambda s: (int(s["mhz"]), int(s.get("opp") if s.get("opp") is not None else -1)))
            res["peak_mhz"] = int(best["mhz"])
            res["peak_opp"] = best.get("opp")
        tgs = [s["tgpu_c"] for s in res["devfreq_samples"] if s.get("tgpu_c") is not None]
        if tgs:
            res["peak_tgpu_c"] = max(tgs)
        res["cool_gt0_events"] = sum(
            1 for s in res["devfreq_samples"]
            if s.get("cool") is not None and int(s["cool"]) > 0
        )
    if res["latest_tgpu_c"] is None and res["peak_tgpu_c"] is not None:
        res["latest_tgpu_c"] = res["peak_tgpu_c"]
    return res


# ==========================================================================
# Payload analysis & scorecard
# ==========================================================================
def _mk_check(section: str, item: str, status: str, detail: str) -> dict[str, Any]:
    st = status.upper()
    if st not in ("PASS", "WARN", "FAIL", "INFO"):
        st = "INFO"
    return {"section": section, "item": item, "status": st, "detail": detail}


def _fmt_num(v: Any, nd: int = 2, dash: str = "-") -> str:
    if v is None:
        return dash
    try:
        return f"{float(v):.{nd}f}"
    except Exception:
        return str(v)


def analyze_payload(data: dict[str, Any]) -> dict[str, Any]:
    # ---- log phases ----
    pre_lines = _extract_lines(data.get("pre"))
    during_lines = _extract_lines(data.get("during"))
    post_load_lines = _extract_lines(data.get("post_load"))
    idle_lines = _extract_lines(data.get("after"))

    pre_parsed = parse_adreno_log("\n".join(pre_lines))
    load_parsed = parse_adreno_log("\n".join(during_lines + post_load_lines))
    idle_only_parsed = parse_adreno_log("\n".join(idle_lines))
    idle_parsed = parse_adreno_log("\n".join(post_load_lines + idle_lines))

    # ---- benchmark ----
    bench = parse_bench_result(data.get("bench"))
    bstats = bench["stats"]
    mode = bench["mode"]
    fatal = bench["fatal"]
    device_ok = (mode in ("compute", "clear_only")) and bench["device_ok"] and not fatal
    pipeline_ok = device_ok and bench["last_hr_int"] == 0 and not bench["exc"]
    if mode == "compute":
        pipeline_ok = pipeline_ok and is_zero_hex(bench["pso_hr"]) and is_zero_hex(bench["root_hr"])

    # ---- thermal curve ----
    dev_samples = load_parsed["devfreq_samples"]
    peak_mhz = load_parsed["peak_mhz"]
    peak_opp = load_parsed["peak_opp"]
    peak_tgpu = load_parsed["peak_tgpu_c"]
    cool_gt0_events = load_parsed["cool_gt0_events"]
    throttle_events = load_parsed["thermal_throttle_count"]

    base_dev = pre_parsed["latest_devfreq"]
    # Include the active OPP entering the load window (and transition source opp_from/mhz_from)
    # when GPU stayed pinned at 903MHz during load without logging an upward transition.
    if dev_samples:
        for s in dev_samples:
            fm = s.get("from_mhz")
            fo = s.get("from_opp")
            if fm is not None and (peak_mhz is None or int(fm) > int(peak_mhz)):
                peak_mhz = int(fm)
                if fo is not None:
                    peak_opp = int(fo)
    if base_dev and base_dev.get("mhz") is not None and (dev_samples or bench["frames"] > 0):
        bm = int(base_dev["mhz"])
        if peak_mhz is None or bm > int(peak_mhz):
            peak_mhz = bm
            if base_dev.get("opp") is not None:
                peak_opp = int(base_dev["opp"])
    baseline = {
        "mhz": base_dev.get("mhz") if base_dev else None,
        "opp": base_dev.get("opp") if base_dev else None,
        "tgpu_c": pre_parsed["latest_tgpu_c"],
        "cool": base_dev.get("cool") if base_dev else None,
    }
    idle_samples = idle_parsed["devfreq_samples"]
    post_idle_mhz = None
    for s in reversed(idle_samples):
        if s.get("mhz") is not None:
            post_idle_mhz = int(s["mhz"])
            break
    idle_231_drop = any(s.get("mhz") == EXPECTED_IDLE_MHZ for s in idle_samples)
    after_obj = data.get("after") if isinstance(data.get("after"), dict) else {}
    idle_flag = bool(int_safe(after_obj.get("idle_231_seen")) or 0)
    idle_wait_ms = int_safe(after_obj.get("idle_wait_ms"))
    if idle_wait_ms is None:
        idle_wait_ms = int_safe(data.get("idle_wait_ms_ps"))
    idle_ok = idle_231_drop or idle_flag or (post_idle_mhz == EXPECTED_IDLE_MHZ)

    thermal = {
        "peak_mhz": peak_mhz,
        "peak_opp": peak_opp,
        "peak_tgpu_c": peak_tgpu,
        "thermal_throttle_count": throttle_events,
        "cool_gt0_events": cool_gt0_events,
        "devfreq_samples_load": len(dev_samples),
        "baseline": baseline,
        "post_idle_mhz": post_idle_mhz,
        "idle_231_drop": idle_ok,
        "idle_wait_ms": idle_wait_ms,
        "timeline": [
            {
                "phase": "load",
                "kind": s.get("kind"),
                "opp": s.get("opp"),
                "mhz": s.get("mhz"),
                "busy_pct": s.get("busy_pct"),
                "tgpu_c": s.get("tgpu_c"),
                "cool": s.get("cool"),
            }
            for s in dev_samples
        ],
    }

    # ---- MPO3 & DPU 10.0 ----
    pre_c = pre_parsed["mpo3_commits"]
    load_c = load_parsed["mpo3_commits"]
    idle_c = idle_only_parsed["mpo3_commits"]
    all_c = []
    seen_commit: set[tuple[int, str]] = set()
    for c in pre_c + load_c + idle_c:
        key = (int(c["commit_no"]), str(c.get("line", "")))
        if key not in seen_commit:
            seen_commit.add(key)
            all_c.append(c)
    latest_c = max(all_c, key=lambda c: c["commit_no"]) if all_c else None
    pre_max = max((c["commit_no"] for c in pre_c), default=None)
    commit_no = latest_c["commit_no"] if latest_c else None
    commit_delta = (commit_no - pre_max) if (commit_no is not None and pre_max is not None) else None
    # Only count underflows during the stress+idle window (exclude boot reconfig commit #1 in pre_c)
    active_c = [c for c in (load_c + idle_c) if int(c.get("commit_no") or 0) > 1]
    udr_src = active_c if active_c else [c for c in all_c if int(c.get("commit_no") or 0) > 1]
    max_ubwc_err = max((int(c.get("ubwc_err") or 0) for c in all_c), default=0)
    max_top0_udr = max((int(c.get("top0_udr") or 0) for c in udr_src), default=0)
    underflow_events = sum(
        1 for c in udr_src
        if c.get("top0_udr") is not None and int(c["top0_udr"]) != 0
    ) + int(load_parsed["underflow_text_count"]) + int(idle_only_parsed["underflow_text_count"])
    ubwc_fault_count = int(load_parsed["ubwc_fault_count"]) + int(idle_only_parsed["ubwc_fault_count"])
    ubwc_fault_total = max(int(load_parsed["ubwc_fault_total"]), int(idle_only_parsed["ubwc_fault_total"]))

    states = pre_parsed["mpo3_states"] + load_parsed["mpo3_states"] + idle_only_parsed["mpo3_states"]
    state_latest = states[-1] if states else None
    latest_mask = latest_c.get("ubwc_mask") if latest_c else None
    latest_err = latest_c.get("ubwc_err") if latest_c else None
    latest_top0 = latest_c.get("top0_udr") if latest_c else None
    latest_iflip = latest_c.get("iflip") if latest_c else None
    latest_iflip_tot = latest_c.get("iflip_tot") if latest_c else None
    iflip_seen = (latest_iflip is not None) or (state_latest is not None) or any(
        c.get("iflip_tot") is not None for c in all_c
    )
    mpo3_seen = latest_c is not None

    mpo3 = {
        "seen": mpo3_seen,
        "latest_commit": commit_no,
        "pre_max_commit": pre_max,
        "commit_delta": commit_delta,
        "commit_events": len(all_c),
        "load_commit_events": len(load_c),
        "ubwc_mask": latest_mask,
        "ubwc_err": latest_err,
        "max_ubwc_err": max_ubwc_err,
        "ubwc_fault_count": ubwc_fault_count,
        "ubwc_fault_total": ubwc_fault_total,
        "top0_udr": latest_top0,
        "max_top0_udr": max_top0_udr,
        "underflow_events": underflow_events,
        "iflip": latest_iflip,
        "iflip_tot": latest_iflip_tot,
        "iflip_seen": iflip_seen,
        "state": state_latest,
        "latest": latest_c,
    }

    # ---- system stability ----
    events = as_list(data.get("events_since"))
    ev_strings = [str(e) for e in events]
    whea_events = [e for e in ev_strings if "WHEA" in e.upper()]
    tdr_events = [
        e for e in ev_strings
        if re.search(r"\|4101\|", e) or ("display" in e.lower() and "stopped responding" in e.lower())
    ]
    bugcheck_events = [
        e for e in ev_strings
        if "bugcheck" in e.lower() or "wer-systemerrorreporting" in e.lower() or "|1001|" in e
    ]

    new_bad_raw = load_parsed["bad_lines"] + idle_only_parsed["bad_lines"]
    new_bad: list[str] = []
    seen_bad: set[str] = set()
    for ln in new_bad_raw:
        if ln not in seen_bad:
            seen_bad.add(ln)
            new_bad.append(ln)
    log_whea = [ln for ln in new_bad if re.search(r"\bWHEA\b", ln, re.IGNORECASE)]
    log_tdr = [ln for ln in new_bad if re.search(r"\bTDR\b", ln, re.IGNORECASE)]
    log_bugcheck = [ln for ln in new_bad if re.search(r"\bBUGCHECK\b|\bcrash\b", ln, re.IGNORECASE)]

    cr_b = data.get("crash_before") if isinstance(data.get("crash_before"), dict) else {}
    cr_a = data.get("crash_after") if isinstance(data.get("crash_after"), dict) else {}
    cr_b_exists = bool(int_safe(cr_b.get("exists")) or 0)
    cr_a_exists = bool(int_safe(cr_a.get("exists")) or 0)
    crash_changed = bool(
        cr_a_exists and (
            not cr_b_exists
            or str(cr_a.get("mtime", "")) != str(cr_b.get("mtime", ""))
            or int_safe(cr_a.get("size")) != int_safe(cr_b.get("size"))
        )
    )
    removed_ok = (bench["removed_hr_int"] == 0 and bench["removed_seen"] == 0)
    fence_timeout_ok = (bench["fence_timeout"] == 0 and bench["timeouts"] == 0)
    whea_total = len(whea_events) + len(log_whea)
    tdr_total = len(tdr_events) + len(log_tdr)
    bugcheck_total = len(bugcheck_events) + len(log_bugcheck)

    stability = {
        "whea_events": len(whea_events),
        "whea_log": len(log_whea),
        "whea_total": whea_total,
        "tdr_events": len(tdr_events),
        "tdr_log": len(log_tdr),
        "tdr_total": tdr_total,
        "bugcheck_total": bugcheck_total,
        "bad_log_lines": new_bad,
        "bad_log_count": len(new_bad),
        "crash_changed": crash_changed,
        "device_removed_ok": removed_ok,
        "removed_hr": bench["removed_hr"],
        "removed_seen": bench["removed_seen"],
        "fence_timeout_ok": fence_timeout_ok,
        "fence_timeout": bench["fence_timeout"],
        "timeouts": bench["timeouts"],
    }

    # ---- checks ----
    checks: list[dict[str, Any]] = []
    # 1) D3D12 frame pacing
    dev_detail = (
        f"mode={mode} adapter={bench['adapter'] or '-'} used={bench['used'] or '-'} "
        f"min_fl={bench['min_fl'] or '-'} dev_hr={bench['device_hr'] or '-'}"
    )
    if bench.get("stage"):
        dev_detail += f" stage={bench['stage']}"
    if mode == "compute":
        dev_detail += (
            f" compile={bench['compile_hr']} sig={bench['sig_hr']} root={bench['root_hr']} pso={bench['pso_hr']}"
        )
    if bench["exc"]:
        dev_detail += f" exc={bench['exc']}"
    checks.append(_mk_check("D3D12", "d3d12_device_pipeline", "PASS" if pipeline_ok else "FAIL", dev_detail))

    if bstats is not None:
        stat_detail = (
            f"N={bstats['n']} frames | Avg={bstats['avg_fps']:.1f} FPS | "
            f"Median={bstats['median_ms']:.2f}ms | P95={bstats['p95_ms']:.2f}ms | "
            f"P99={bstats['p99_ms']:.2f}ms | 1%Low={bstats['one_pct_low_fps']:.1f} FPS | "
            f"MaxHitch={bstats['max_hitch_ms']:.2f}ms"
        )
        frames_ok = (
            not fatal and bench["frames"] >= 1 and bstats["n"] >= 1
            and bstats["avg_ms"] > 0 and bstats["median_ms"] > 0
            and bstats["p95_ms"] >= bstats["median_ms"]
            and bstats["p99_ms"] >= bstats["p95_ms"]
            and bstats["max_hitch_ms"] >= bstats["p99_ms"]
        )
        checks.append(_mk_check("D3D12", "frame_pacing_1pct_low", "PASS" if frames_ok else "FAIL",
                                stat_detail + f" | wall={bench['wall_ms']:.0f}ms warmup={bench['warmup']}"))
    else:
        checks.append(_mk_check("D3D12", "frame_pacing_1pct_low", "FAIL",
                                f"no frame times (mode={mode} frames={bench['frames']} exc={bench['exc'] or '-'})"))

    rb_ok = (bench["readback_ok"] == 1)
    if rb_ok:
        rb_status = "PASS"
    elif bench["readback_rgba"] and bench["readback_rgba"] != "-":
        rb_status = "WARN"
    else:
        rb_status = "WARN"
    checks.append(_mk_check("D3D12", "d3d12_offscreen_readback", rb_status,
                            f"rgba={bench['readback_rgba'] or '-'} ok={bench['readback_ok']}"))

    checks.append(_mk_check("D3D12", "zero_deviceremoved", "PASS" if removed_ok else "FAIL",
                            f"removed_hr={bench['removed_hr']} removed_seen={bench['removed_seen']}"))
    checks.append(_mk_check("D3D12", "zero_fence_timeout", "PASS" if fence_timeout_ok else "FAIL",
                            f"fence_timeout={bench['fence_timeout']} timeouts={bench['timeouts']}"))

    # 2) Sustained 903MHz thermal & devfreq curve
    peak_ok = (peak_mhz == EXPECTED_PEAK_MHZ)
    if peak_ok:
        checks.append(_mk_check(
            "Thermal", "devfreq_peak_903mhz", "PASS",
            f"peak opp={peak_opp} ({peak_mhz}MHz) | samples={len(dev_samples)}",
        ))
    else:
        checks.append(_mk_check(
            "Thermal", "devfreq_peak_903mhz", "FAIL",
            f"peak opp={peak_opp} ({peak_mhz if peak_mhz is not None else '-'}MHz), expected opp={EXPECTED_PEAK_OPP} (903MHz)"
            f" | samples={len(dev_samples)}",
        ))

    if peak_tgpu is None:
        checks.append(_mk_check("Thermal", "tgpu_peak", "WARN", "no Tgpu sample in load-window devfreq lines"))
    else:
        tg_status = "FAIL" if float(peak_tgpu) >= TGPD_TRIP_C else "PASS"
        checks.append(_mk_check(
            "Thermal", "tgpu_peak", tg_status,
            f"peak Tgpu={peak_tgpu}C (valid -40..130C, trip {TGPD_TRIP_C}C)",
        ))

    checks.append(_mk_check(
        "Thermal", "thermal_throttle_cool_gt0", "INFO",
        f"cool>0 events={cool_gt0_events} | thermal throttle lines={throttle_events}",
    ))
    idle_detail = (
        f"post-load idle 231MHz={post_idle_mhz if post_idle_mhz is not None else '-'}MHz "
        f"seen={int(bool(idle_ok))} wait={idle_wait_ms if idle_wait_ms is not None else '-'}ms"
    )
    checks.append(_mk_check("Thermal", "post_load_idle_231mhz", "PASS" if idle_ok else "FAIL", idle_detail))

    # 3) DPU 10.0 MPO3 hardware commit & stability
    if mpo3_seen:
        delta_txt = f"+{commit_delta}" if commit_delta is not None else "n/a"
        lat = latest_c or {}
        checks.append(_mk_check(
            "MPO3", "mpo3_hw_commit", "PASS",
            f"MPO3 HW commit #{commit_no} (delta {delta_txt}) stages={lat.get('stages')} "
            f"pipes={lat.get('pipes')} sc={lat.get('sc')} events={len(all_c)}",
        ))
    else:
        checks.append(_mk_check("MPO3", "mpo3_hw_commit", "WARN",
                                "no MPO3 HW commit lines in sampled 256KB adreno750.log tail"))

    ubwc_ok = mpo3_seen and int(max_ubwc_err or 0) == 0 and ubwc_fault_count == 0
    if not mpo3_seen:
        ubwc_status = "WARN"
    else:
        ubwc_status = "PASS" if ubwc_ok else "FAIL"
    checks.append(_mk_check(
        "MPO3", "mpo3_ubwc_err", ubwc_status,
        f"ubwc=0x{latest_mask:x} (expected 0xf) err={latest_err} tot={latest_c.get('ubwc_tot') if latest_c else '-'}"
        if (mpo3_seen and latest_mask is not None) else
        f"ubwc_counter_missing=1 faults={ubwc_fault_count}",
    ))

    mask_ok = mpo3_seen and latest_mask is not None and (int(latest_mask) & 0xF) == 0xF
    mask_status = "PASS" if mask_ok else ("WARN" if mpo3_seen else "WARN")
    checks.append(_mk_check(
        "MPO3", "mpo3_ubwc_mask_0xf", mask_status,
        f"ubwc=0x{latest_mask:x} (expected 0xf)" if latest_mask is not None else "ubwc mask missing",
    ))

    if mpo3_seen and latest_top0 is not None:
        udr_ok = (int(max_top0_udr) == 0 and underflow_events == 0)
        checks.append(_mk_check(
            "MPO3", "mpo3_zero_underflow", "PASS" if udr_ok else "FAIL",
            f"top0Udr=0x{int(latest_top0):x} max_top0Udr=0x{int(max_top0_udr):x} underflow_events={underflow_events}",
        ))
    elif mpo3_seen:
        checks.append(_mk_check("MPO3", "mpo3_zero_underflow", "WARN",
                                "MPO3 HW commit lines lack top0Udr field"))
    else:
        checks.append(_mk_check("MPO3", "mpo3_zero_underflow", "WARN", "no MPO3 commit data"))

    iflip_state = state_latest.get("iflips") if state_latest else None
    checks.append(_mk_check(
        "MPO3", "mpo3_iflip", "PASS" if iflip_seen else "WARN",
        f"iflip={latest_iflip} tot={latest_iflip_tot} state_iflips={iflip_state}",
    ))

    checks.append(_mk_check(
        "Stability", "zero_whea", "PASS" if whea_total == 0 else "FAIL",
        f"WHEA=0 (events={len(whea_events)} log_lines={len(log_whea)})" if whea_total == 0
        else f"WHEA={whea_total} (events={len(whea_events)} log_lines={len(log_whea)})",
    ))
    checks.append(_mk_check(
        "Stability", "zero_tdr", "PASS" if tdr_total == 0 else "FAIL",
        f"TDR=0 (events={len(tdr_events)} log_lines={len(log_tdr)})" if tdr_total == 0
        else f"TDR={tdr_total} (events={len(tdr_events)} log_lines={len(log_tdr)})",
    ))
    checks.append(_mk_check(
        "Stability", "zero_bugcheck", "PASS" if bugcheck_total == 0 else "FAIL",
        f"BugCheck=0" if bugcheck_total == 0 else f"BugCheck={bugcheck_total}",
    ))
    log_clean = (len(new_bad) == 0 and not crash_changed)
    bad_preview = ""
    if new_bad:
        bad_preview = " | first=" + new_bad[0][:120]
    checks.append(_mk_check(
        "Stability", "log_clean_crash_unchanged", "PASS" if log_clean else "FAIL",
        f"new_bad_log_lines={len(new_bad)} crash_changed={int(crash_changed)}{bad_preview}",
    ))

    counts = Counter(c["status"] for c in checks)
    if counts.get("FAIL", 0) > 0:
        overall = "FAIL"
    elif counts.get("WARN", 0) > 0:
        overall = "WARN"
    else:
        overall = "PASS"
    passed_total = counts.get("PASS", 0) + counts.get("FAIL", 0) + counts.get("WARN", 0)
    summary = {
        "counts": {
            "PASS": counts.get("PASS", 0),
            "WARN": counts.get("WARN", 0),
            "FAIL": counts.get("FAIL", 0),
            "INFO": counts.get("INFO", 0),
        },
        "passed": counts.get("PASS", 0),
        "total": passed_total,
        "overall": overall,
    }

    return {
        "meta": {
            "ts": data.get("ts", ""),
            "computer": data.get("computer", ""),
            "is64": data.get("is64"),
            "log_path": data.get("log_path", ""),
            "video": as_list(data.get("video")),
            "service": data.get("service", ""),
            "cs_compile_ok": data.get("cs_compile_ok"),
            "cs_compile_err": data.get("cs_compile_err", ""),
            "idle_seen_ps": data.get("idle_seen_ps"),
            "idle_wait_ms_ps": data.get("idle_wait_ms_ps"),
            "stage_file": data.get("stage_file", ""),
        },
        "bench": bench,
        "frame_stats": bstats,
        "phases": {
            "pre": pre_parsed,
            "load": load_parsed,
            "idle": idle_parsed,
        },
        "thermal": thermal,
        "mpo3": mpo3,
        "stability": stability,
        "checks": checks,
        "summary": summary,
    }


def render_report(res: dict[str, Any], ip: str, verbose: bool = False) -> str:
    lines: list[str] = []
    meta = res["meta"]
    bench = res["bench"]
    stats = res["frame_stats"]
    thermal = res["thermal"]
    mpo3 = res["mpo3"]
    stab = res["stability"]
    summary = res["summary"]

    lines.append(f"=== Adreno 750 GPU Gaming Stress @ {ip}:{TABLET_PORT} ({meta.get('ts') or '-'}) ===")
    lines.append(
        f"Host: {meta.get('computer') or '-'} | service={meta.get('service') or '-'} | "
        f"is64={meta.get('is64')} | log={meta.get('log_path') or '-'}"
    )
    if meta.get("video"):
        lines.append("Video: " + " ; ".join(str(v) for v in meta["video"]))
    if not meta.get("cs_compile_ok"):
        lines.append(f"C# compile error: {meta.get('cs_compile_err') or 'unknown'}")
    if meta.get("stage_file"):
        lines.append(f"Stage checkpoint (gpu_stress_stage.txt): {meta.get('stage_file')}")

    lines.append("")
    lines.append("[1] D3D12 Real-World Frame-Pacing & 1% Low FPS")
    lines.append(
        f"  mode={bench['mode']} adapter={bench['adapter'] or '-'} used={bench['used'] or '-'} "
        f"min_fl={bench['min_fl'] or '-'} | frames={bench['frames']} wall={bench['wall_ms']:.0f}ms warmup={bench['warmup']}"
    )
    if bench.get("stage"):
        lines.append(f"  stage={bench['stage']}")
    if stats is not None:
        lines.append(
            f"  Avg FPS: {stats['avg_fps']:.1f} | Median: {stats['median_ms']:.2f} ms | "
            f"P95: {stats['p95_ms']:.2f} ms | P99: {stats['p99_ms']:.2f} ms | "
            f"1% Low FPS: {stats['one_pct_low_fps']:.1f} | Max hitch: {stats['max_hitch_ms']:.2f} ms"
        )
        lines.append(
            f"  frames={stats['n']} (avg={stats['avg_ms']:.2f}ms p95_fps={stats['p95_fps']:.1f} "
            f"1%low_avg={stats['one_pct_low_avg_fps']:.1f} fps slowest_n={stats['slowest_1pct_n']} "
            f"hitches>50ms={stats['hitches_gt_50ms']})"
        )
    else:
        lines.append(f"  no frame times recorded (exc={bench['exc'] or '-'})")
    lines.append(
        f"  DeviceRemoved: {bench['removed_hr']} (seen={bench['removed_seen']}) | "
        f"fence_timeout={bench['fence_timeout']} timeouts={bench['timeouts']} | "
        f"readback={bench['readback_rgba']} ok={bench['readback_ok']}"
    )

    lines.append("")
    lines.append("[2] Sustained 903 MHz Thermal & Devfreq Curve")
    base = thermal["baseline"]
    lines.append(
        f"  Peak OPP: {thermal['peak_opp']} ({thermal['peak_mhz'] if thermal['peak_mhz'] is not None else '-'} MHz, "
        f"expected opp={EXPECTED_PEAK_OPP}/903MHz) | Peak Tgpu: "
        f"{thermal['peak_tgpu_c'] if thermal['peak_tgpu_c'] is not None else '-'} C | "
        f"thermal throttle (cool>0): {thermal['cool_gt0_events']} cool>0 / {thermal['thermal_throttle_count']} throttle lines"
    )
    lines.append(
        f"  Curve: base opp={base['opp']} ({base['mhz'] if base['mhz'] is not None else '-'}MHz, "
        f"Tgpu={base['tgpu_c'] if base['tgpu_c'] is not None else '-'}C) -> "
        f"load peak opp={thermal['peak_opp']} ({thermal['peak_mhz'] if thermal['peak_mhz'] is not None else '-'}MHz, "
        f"Tgpu={thermal['peak_tgpu_c'] if thermal['peak_tgpu_c'] is not None else '-'}C, "
        f"samples={thermal['devfreq_samples_load']}) -> "
        f"idle {thermal['post_idle_mhz'] if thermal['post_idle_mhz'] is not None else '-'}MHz "
        f"(231MHz seen={int(bool(thermal['idle_231_drop']))}, wait={thermal['idle_wait_ms'] if thermal['idle_wait_ms'] is not None else '-'}ms)"
    )

    lines.append("")
    lines.append("[3] DPU 10.0 MPO3 Hardware Commit & Stability")
    if mpo3["seen"]:
        lat = mpo3["latest"] or {}
        mask_txt = f"0x{mpo3['ubwc_mask']:x}" if mpo3["ubwc_mask"] is not None else "-"
        err_txt = mpo3["ubwc_err"] if mpo3["ubwc_err"] is not None else "-"
        top0_txt = f"0x{int(mpo3['top0_udr']):x}" if mpo3["top0_udr"] is not None else "-"
        lines.append(
            f"  MPO3 HW commit #{mpo3['latest_commit']} (delta={mpo3['commit_delta']} events={mpo3['commit_events']}) | "
            f"ubwc={mask_txt} (tot={lat.get('ubwc_tot')} err={err_txt}) | "
            f"top0Udr={top0_txt} | iflip={mpo3['iflip']}(tot={mpo3['iflip_tot']})"
        )
        if mpo3["state"]:
            st = mpo3["state"]
            lines.append(
                f"  MPO3 state: active={st['active']} commits={st['commits']} iflips={st['iflips']} multi={st['multi']}"
            )
    else:
        lines.append("  no MPO3 HW commit lines in sampled adreno750.log tail")
    lines.append(
        f"  underflow_events={mpo3['underflow_events']} | ubwc_faults={mpo3['ubwc_fault_count']} "
        f"(total={mpo3['ubwc_fault_total']}) | WHEA={stab['whea_total']} | TDR={stab['tdr_total']} | "
        f"BugCheck={stab['bugcheck_total']} | bad_log_lines={stab['bad_log_count']} | crash_changed={int(stab['crash_changed'])}"
    )

    lines.append("")
    lines.append("[4] Checks")
    for c in res["checks"]:
        lines.append(f"  [{c['status']:4s}] {c['section']}/{c['item']}: {c['detail']}")

    if verbose:
        lines.append("")
        lines.append("[verbatim] D3D12 bench raw:")
        lines.append("  " + (res["bench"]["raw"] or "-")[:4000])
        lines.append("[verbatim] Thermal timeline (load window):")
        for s in thermal["timeline"][-30:]:
            lines.append(
                f"  kind={s['kind']} opp={s['opp']} mhz={s['mhz']} busy={s['busy_pct']} "
                f"Tgpu={s['tgpu_c']}C cool={s['cool']}"
            )
        lines.append("[verbatim] Pre log lines (last 20):")
        for ln in res["phases"]["pre"]["devfreq_samples"][-5:]:
            lines.append("  " + str(ln.get("line", ""))[:240])
        if mpo3["seen"] and mpo3["latest"]:
            lines.append("  " + str(mpo3["latest"].get("line", ""))[:300])
        if res["stability"]["bad_log_lines"]:
            lines.append("[verbatim] New bad log lines:")
            for ln in res["stability"]["bad_log_lines"][-20:]:
                lines.append("  " + ln[:240])

    lines.append("")
    lines.append(
        f"=== Summary: {summary['overall']} | PASS={summary['counts']['PASS']} "
        f"WARN={summary['counts']['WARN']} FAIL={summary['counts']['FAIL']} INFO={summary['counts']['INFO']} ==="
    )
    return "\n".join(lines)


# ==========================================================================
# Live runner
# ==========================================================================
def run_live(ip: str, duration_s: float, iters: int, timeout: float, verbose: bool) -> int:
    print(
        f"[*] D3D12 gaming stress -> http://{ip}:{TABLET_PORT}{ENDPOINT_PATH} "
        f"(duration={duration_s:g}s, iters={iters}, timeout={timeout:g}s)",
        flush=True,
    )
    t0 = time.time()
    data = collect_payload(ip, duration_s, iters, timeout)
    res = analyze_payload(data)
    report = render_report(res, ip, verbose=verbose)
    print(report)
    print(f"[*] elapsed {time.time() - t0:.1f}s")
    return 0 if res["summary"]["overall"] != "FAIL" else 1


# ==========================================================================
# Offline self-test (no network, no tablet)
# ==========================================================================
def _assert(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)


def _assert_eq(actual: Any, expected: Any, msg: str) -> None:
    if actual != expected:
        raise AssertionError(f"{msg}: expected {expected!r}, got {actual!r}")


def _assert_close(actual: float, expected: float, msg: str, tol: float = 1e-6) -> None:
    if abs(actual - expected) > tol:
        raise AssertionError(f"{msg}: expected {expected!r}, got {actual!r}")


def _synthetic_payload() -> dict[str, Any]:
    pre_lines = [
        "==== Adreno 750 WDDM 2.7 KMD v1.2.6.1 (SM8650 OPD2404 DPU10 + UMD) ====",
        "hw: devfreq simple_ondemand busy=5% Tgpu=40C cool=0 -> opp=3 (422MHz)",
        "disp: MPO3 state active=1 commits=120 iflips=88 multi=4 stages=4 pipes=4 vsync0=1",
        "disp: MPO3 HW commit #120 stages=4 pipes=4 sc=1 ubwc=0xf(tot=119 err=0) iflip=0(tot=88) reconfig=0 multiTot=77 fetch=0xf flush=0x1 top0Udr=0x0 sw=0(sk=0 to=0 wrTo=0) bf=0(fc=0 ll=0 lf=0)",
    ]
    during_lines = [
        "hw: devfreq ondemand opp 3(422MHz)->11(903MHz) busy=68% sub=40/50ms Tgpu=46C cool=0 votes=12",
        "disp: MPO3 HW commit #121 stages=4 pipes=4 sc=1 ubwc=0xf(tot=120 err=0) iflip=1(tot=89) reconfig=0 multiTot=77 fetch=0xf flush=0x1 top0Udr=0x0 sw=0(sk=0 to=0 wrTo=0) bf=1(fc=0 ll=0 lf=0)",
        "hw: devfreq ondemand opp 11(903MHz)->11(903MHz) busy=82% sub=41/50ms Tgpu=54C cool=0 votes=25",
    ]
    post_load_lines = [
        "hw: devfreq ondemand opp 11(903MHz)->11(903MHz) busy=79% sub=39/50ms Tgpu=58C cool=1 votes=30",
        "hw: thermal throttle Tgpu=58C cool=2 -> opp=10 (834MHz)",
        "disp: MPO3 HW commit #122 stages=4 pipes=4 sc=1 ubwc=0xf(tot=121 err=0) iflip=1(tot=90) reconfig=0 multiTot=77 fetch=0xf flush=0x1 top0Udr=0x0 sw=0(sk=0 to=0 wrTo=0) bf=1(fc=0 ll=0 lf=0)",
    ]
    idle_lines = [
        "hw: GPU inactive (612ms) -> 231MHz bw=1 Tgpu=53C cool=1 drops=1",
    ]
    bench = (
        "mode=compute|device_hr=0x00000000|min_fl=0xC000|used=adreno_adapter|adapter=Qualcomm(R) Adreno(TM) 750|"
        "queue_hr=0x00000000|alloc_hr=0x00000000|list_hr=0x00000000|heap_hr=0x00000000|rt_res_hr=0x00000000|"
        "rb_res_hr=0x00000000|uav_res_hr=0x00000000|rtv=1|fence_hr=0x00000000|compile_hr=0x00000000|sig_hr=0x00000000|"
        "root_hr=0x00000000|pso_hr=0x00000000|warmup=3|frames=4|wall_ms=15000.0|fence_timeout=0|timeouts=0|"
        "removed_hr=0x00000000|removed_seen=0|readback_rgba=51,89,166,255|readback_ok=1|last_hr=0x00000000|stage=bench_done|exc=|note=|"
        "frame_us=10000,12000,11000,90000"
    )
    return {
        "ts": "2026-12-30 10:00:00",
        "computer": "CAIHONG-TEST",
        "is64": 1,
        "cs_compile_ok": 1,
        "stage_file": "bench_done",
        "log_path": r"C:\Users\Public\adreno750.log",
        "service": "Running",
        "video": ["Qualcomm(R) Adreno(TM) 750|OK|0|1.2.6.1|120"],
        "pre": {"exists": 1, "size": 1000, "mtime": "t0", "lines": pre_lines},
        "during": {"samples": [], "lines": during_lines},
        "post_load": {"lines": post_load_lines},
        "after": {"samples": [], "lines": idle_lines, "idle_231_seen": 1, "idle_wait_ms": 1500},
        "bench": bench,
        "crash_before": {"exists": 0, "size": 0, "mtime": ""},
        "crash_after": {"exists": 0, "size": 0, "mtime": ""},
        "events_since": [],
    }


def _status_of(res: dict[str, Any], item: str) -> str | None:
    for c in res["checks"]:
        if c["item"] == item:
            return c["status"]
    return None


def run_self_test() -> int:
    print("[self-test] Adreno 750 GPU gaming stress offline checks")
    # 0) HTTP/template contract
    _assert_eq(TABLET_PORT, 8765, "tablet port")
    _assert_eq(API_TOKEN, "c41h0ng", "api token")
    _assert_eq(ENDPOINT_PATH, "/run", "endpoint path")
    _assert_eq(DEFAULT_IP, "192.168.31.8", "default ip")
    src = inspect.getsource(sys.modules[__name__])
    _assert("ProxyHandler({})" in src, "forced empty ProxyHandler present")
    _assert("url = f\"http://{ip}:{TABLET_PORT}{path}\"" in src, "HTTP URL builder contract")
    ps = build_remote_script(15, 1024)
    _assert("__DURATION_S__" not in ps and "__ITERS__" not in ps, "template placeholders substituted")
    _assert("15.000" in ps and "1024" in ps, "duration/iters substituted")
    _assert("GpuStressV1Api" in ps, "C# class present")
    _assert("D3D12CreateDevice" in ps and "D3D12SerializeRootSignature" in ps, "D3D12 P/Invoke present")
    _assert("D3D12SerializeRootSignature" in ps and "D3DCompile" in ps, "compute compile path present")
    _assert("ClearRtvFn" in ps and "SignalFn" in ps and "GetFenceValueFn" in ps, "Clear + Fence path present")
    _assert("adreno750.log" in ps and "MPO3" in ps, "log sampling path present")
    _assert("Read-TailShared" in ps and "262144" in ps and "Unicode.GetString" in ps, "256KB UTF-16/UTF-8 ring tail")
    _assert("GpuStressV1Api" in ps and "IsFinished" in ps and "GetResult" in ps, "async bench interface present")
    # ARM64 COM ABI fix: GetCPUDescriptorHandleForHeapStart must use the proven out-pointer pattern.
    _assert("delegate void GetHeapStartFn(IntPtr heap, out IntPtr handle)" in ps,
            "GetHeapStartFn uses out IntPtr (ARM64 COM struct-return ABI)")
    _assert("GetFn<GetHeapStartFn>(heap, 9)(heap, out rtvHandle)" in ps,
            "GetHeapStartFn callsite passes out rtvHandle")
    _assert("delegate IntPtr GetHeapStartFn" not in ps, "legacy by-value GetHeapStartFn removed")
    _assert("c54a6b66-72df-4ee8-8be5-a946a1429214" in ps, "IID_ID3D12RootSignature used for CreateRootSignature")
    _assert("Put32(rdUav, 48, 4)" in ps, "UAV buffer uses D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS")
    # Step-by-step stage trace checkpoints persisted before each D3D12 call.
    _assert("StageFile(" in ps and "gpu_stress_stage.txt" in ps, "stage trace file checkpoint present")
    _assert("|stage=" in ps and "stage_file" in ps, "stage reported in bench result + PS payload")
    for stage_txt in [
        "create_device_default_12_0",
        "create_command_queue",
        "create_command_allocator",
        "create_command_list",
        "create_descriptor_heap",
        "get_cpu_descriptor_handle_for_heap_start",
        "create_rt_resource",
        "create_rb_resource",
        "create_uav_resource",
        "create_render_target_view",
        "create_fence",
        "compute_d3d_compile",
        "serialize_root_signature",
        "create_root_signature",
        "create_compute_pipeline_state",
        "frame_loop_enter",
        "post_loop_readback",
        "cleanup_release",
        "bench_done",
    ]:
        _assert(stage_txt in ps, f"stage checkpoint: {stage_txt}")
    for slot_txt in [
        "GetFn<CreateQueueFn>(dev, 8)",
        "GetFn<CreateComputePsoFn>(dev, 11)",
        "GetFn<CreateRootSigFn>(dev, 16)",
        "GetFn<CreateRtvFn>(dev, 20)",
        "GetFn<CreateResourceFn>(dev, 27)",
        "GetFn<CreateFenceFn>(dev, 36)",
        "GetFn<GetRemovedFn>(dev, 37)",
        "GetFn<GetHeapStartFn>(heap, 9)",
        "GetFn<ResetAllocFn>(alloc, 8)",
        "GetFn<ResetListFn>(cl, 10)",
        "GetFn<CloseFn>(cl, 9)",
        "GetFn<GetGpuVaFn>(uavRes, 11)",
        "GetFn<DispatchFn>(cl, 14)",
        "GetFn<CopyTexFn>(cl, 16)",
        "GetFn<SetPipelineStateFn>(cl, 25)",
        "GetFn<BarrierFn>(cl, 26)",
        "GetFn<SetComputeRootSigFn>(cl, 29)",
        "GetFn<SetComputeRootUavFn>(cl, 41)",
        "GetFn<OMSetRtvFn>(cl, 46)",
        "GetFn<ClearRtvFn>(cl, 48)",
        "GetFn<ExecuteListsFn>(queue, 10)",
        "GetFn<SignalFn>(queue, 14)",
        "GetFn<GetFenceValueFn>(fence, 8)",
        "GetFn<MapFn>(rbRes, 8)",
        "GetFn<UnmapFn>(rbRes, 9)",
    ]:
        _assert(slot_txt in ps, f"vtable slot contract: {slot_txt}")
    print("  [1/9] HTTP / shell template / C# contract ... OK")

    # 1) percentile math
    _assert_eq(percentile_linear([10.0], 50), 10.0, "single value p50")
    _assert_close(percentile_linear([1.0, 2.0, 3.0, 4.0], 50), 2.5, "even median")
    _assert_close(percentile_linear([1.0, 2.0, 3.0, 4.0], 95), 3.85, "p95 linear")
    _assert_close(percentile_linear([1.0, 2.0, 3.0, 4.0], 99), 3.97, "p99 linear")
    seq = [float(x) for x in range(1, 101)]
    st = compute_frame_stats(seq)
    _assert(st is not None, "stats exists for 1..100")
    _assert_eq(st["n"], 100, "n=100")
    _assert_close(st["avg_ms"], 50.5, "avg ms")
    _assert_close(st["avg_fps"], 1000.0 / 50.5, "avg fps")
    _assert_close(st["median_ms"], 50.5, "median 1..100")
    _assert_close(st["p95_ms"], 95.05, "p95 1..100")
    _assert_close(st["p99_ms"], 99.01, "p99 1..100")
    _assert_close(st["one_pct_low_fps"], 1000.0 / 99.01, "1% low fps = 1000/p99")
    _assert_close(st["one_pct_low_avg_fps"], 1000.0 / 100.0, "slowest-1% avg fps")
    _assert_close(st["max_hitch_ms"], 100.0, "max hitch")
    _assert_eq(st["slowest_1pct_n"], 1, "slowest 1% count n=100")
    # 99 normal frames + 1 hitch
    hitch_seq = [5.0] * 99 + [100.0]
    hs = compute_frame_stats(hitch_seq)
    _assert_close(hs["median_ms"], 5.0, "hitch median")
    _assert_close(hs["p99_ms"], 5.95, "hitch p99 linear")
    _assert_close(hs["max_hitch_ms"], 100.0, "hitch max")
    _assert_close(hs["one_pct_low_fps"], 1000.0 / 5.95, "hitch 1% low")
    _assert_eq(hs["hitches_gt_50ms"], 1, "hitch >50ms count")
    _assert_eq(compute_frame_stats([]), None, "empty stats None")
    _assert_eq(compute_frame_stats([0.0, -1.0]), None, "non-positive ignored")
    s1 = compute_frame_stats([7.5])
    _assert_close(s1["median_ms"], 7.5, "single median")
    _assert_close(s1["p99_ms"], 7.5, "single p99")
    print("  [2/9] frame-time percentile math (Avg/Median/P95/P99/1% Low/Max) ... OK")

    # 2) bench result parser
    b = parse_bench_result(
        "mode=compute|device_hr=0x00000000|frames=3|wall_ms=1500.5|removed_hr=0x00000000|removed_seen=0|"
        "fence_timeout=0|timeouts=0|readback_ok=1|last_hr=0x00000000|stage=frame_wait_fence|exc=|frame_us=1000,2000,3000"
    )
    _assert_eq(b["mode"], "compute", "bench mode")
    _assert(b["device_ok"], "bench device ok")
    _assert_close(b["frame_ms"][0], 1.0, "frame ms parse")
    _assert_eq(b["stats"]["n"], 3, "bench stats n")
    _assert_close(b["wall_ms"], 1500.5, "wall ms parse")
    _assert_eq(b["stage"], "frame_wait_fence", "bench stage parse")
    _assert_eq(extract_frame_ms(""), [], "empty frame csv")
    _assert_eq(extract_frame_ms("bad,0,-5,2500"), [2.5], "filter bad frame csv")
    print("  [3/9] bench result + frame CSV parser ... OK")

    # 3) adreno750.log parser (devfreq legacy/new, throttle, inactive)
    log_text = "\n".join([
        "==== Adreno 750 WDDM 2.7 KMD v1.2.6.1 (SM8650 OPD2404 DPU10 + UMD) ====",
        "hw: devfreq simple_ondemand busy=15% Tgpu=41C cool=0 -> opp=11 (903MHz)",
        "hw: devfreq ondemand opp 1(310MHz)->11(903MHz) busy=72% sub=5/50ms Tgpu=47C cool=0 votes=33",
        "hw: thermal throttle Tgpu=52C cool=2 -> opp=10 (834MHz)",
        "hw: GPU inactive (612ms) -> 231MHz bw=1 Tgpu=45C cool=1 drops=1",
    ])
    ad = parse_adreno_log(log_text)
    _assert_eq(ad["driver_version"], "1.2.6.1", "driver version")
    _assert_eq(len(ad["devfreq_samples"]), 4, "devfreq samples")
    _assert_eq(ad["peak_mhz"], 903, "peak mhz")
    _assert_eq(ad["peak_opp"], 11, "peak opp")
    _assert_eq(ad["peak_tgpu_c"], 52, "peak tgpu")
    _assert_eq(ad["thermal_throttle_count"], 1, "thermal throttle count")
    _assert_eq(ad["cool_gt0_events"], 2, "cool>0 events")
    _assert_eq(ad["latest_devfreq"]["mhz"], 231, "latest sample inactive 231")
    _assert_eq(ad["inactive_count"], 1, "inactive count")
    # mC normalization
    mc = parse_adreno_log("hw: devfreq simple_ondemand busy=5% Tgpu=33000mC cool=0 -> opp=0 (231MHz)\n")
    _assert_eq(mc["peak_tgpu_c"], 33, "mC Tgpu normalized")
    _assert_eq(mc["peak_mhz"], 231, "legacy 231 mhz")
    print("  [4/9] adreno750.log devfreq/thermal parser ... OK")

    # 4) MPO3 parser happy + fault
    mpo_text = "\n".join([
        "disp: MPO3 state active=1 commits=25 iflips=10 multi=4 stages=4 pipes=3 vsync0=1",
        "disp: MPO3 HW commit #25 stages=4 pipes=4 sc=1 ubwc=0xf(tot=1 err=0) iflip=1(tot=7) reconfig=1 multiTot=4 fetch=0xf flush=0x1 top0Udr=0x0 sw=0(sk=0 to=0 wrTo=0) bf=0(fc=0 ll=0 lf=0)",
        "disp: CheckMPO3 ACCEPT multi-plane cnt=2 L0=(0,0,100,50 fmt=0x1 a=1 wc=1) L1=(0,50,100,50 fmt=0x1 a=1 wc=1)",
    ])
    mp = parse_adreno_log(mpo_text)
    _assert_eq(mp["mpo3_max_commit"], 25, "mpo3 max commit")
    _assert_eq(mp["latest_mpo3"]["ubwc_mask"], 0xF, "mpo3 ubwc mask 0xf")
    _assert_eq(mp["latest_mpo3"]["ubwc_tot"], 1, "mpo3 ubwc tot")
    _assert_eq(mp["latest_mpo3"]["ubwc_err"], 0, "mpo3 ubwc err 0")
    _assert_eq(mp["latest_mpo3"]["iflip"], 1, "mpo3 iflip")
    _assert_eq(mp["latest_mpo3"]["iflip_tot"], 7, "mpo3 iflip_tot")
    _assert_eq(mp["latest_mpo3"]["top0_udr"], 0, "mpo3 top0Udr 0")
    _assert_eq(mp["mpo3_states"][0]["iflips"], 10, "mpo3 state iflips")
    _assert_eq(mp["underflow_text_count"], 0, "no underflow text")
    _assert_eq(mp["ubwc_fault_count"], 0, "no ubwc fault")

    # alternate plain ubwc=0xf err=0 format
    mp_plain = parse_adreno_log(
        "disp: MPO3 HW commit #9 stages=2 pipes=2 sc=0 ubwc=0xf err=0 iflip=0(tot=3) top0Udr=0x0\n"
    )
    _assert_eq(mp_plain["latest_mpo3"]["ubwc_mask"], 0xF, "plain ubwc mask")
    _assert_eq(mp_plain["latest_mpo3"]["ubwc_err"], 0, "plain ubwc err")

    bad_mpo_text = "\n".join([
        "disp: MPO3 HW commit #30 stages=4 pipes=4 sc=1 ubwc=0xf(tot=3 err=2) iflip=0(tot=7) reconfig=0 multiTot=4 top0Udr=0x14000000",
        "disp: SSPP_UBWC_ERROR_STATUS fault! new=1 total=2 last=0x00000001 lockedOut=1",
        "hw: TDR timeout watchdog fired",
    ])
    bmp = parse_adreno_log(bad_mpo_text)
    _assert_eq(bmp["latest_mpo3"]["ubwc_err"], 2, "bad ubwc err parsed")
    _assert_eq(bmp["latest_mpo3"]["top0_udr"], 0x14000000, "bad top0Udr parsed")
    _assert_eq(bmp["ubwc_fault_count"], 1, "ubwc fault count")
    _assert_eq(bmp["ubwc_fault_total"], 2, "ubwc fault total")
    _assert(len(bmp["bad_lines"]) >= 2, "bad lines captured")
    print("  [5/9] MPO3 HW commit / UBWC / top0Udr / fault parser ... OK")

    # 5) thermal curve extraction happy + degraded
    payload = _synthetic_payload()
    res = analyze_payload(payload)
    th = res["thermal"]
    _assert_eq(th["peak_mhz"], 903, "thermal peak mhz 903")
    _assert_eq(th["peak_opp"], 11, "thermal peak opp 11")
    _assert_eq(th["peak_tgpu_c"], 58, "thermal peak tgpu 58")
    _assert_eq(th["thermal_throttle_count"], 1, "thermal throttle count 1")
    _assert(th["cool_gt0_events"] >= 1, "cool>0 events >= 1")
    _assert(th["baseline"]["mhz"] == 422, "baseline 422")
    _assert(th["post_idle_mhz"] == 231, "post idle 231")
    _assert(th["idle_231_drop"] is True, "idle 231 drop true")
    _assert_eq(_status_of(res, "devfreq_peak_903mhz"), "PASS", "peak check PASS")
    _assert_eq(_status_of(res, "post_load_idle_231mhz"), "PASS", "idle check PASS")

    no903 = dict(payload)
    no903["during"] = {"lines": [
        "hw: devfreq ondemand opp 3(422MHz)->10(834MHz) busy=70% sub=40/50ms Tgpu=48C cool=0 votes=5",
    ]}
    no903["post_load"] = {"lines": []}
    res_no903 = analyze_payload(no903)
    _assert_eq(res_no903["thermal"]["peak_mhz"], 834, "degraded peak 834")
    _assert_eq(_status_of(res_no903, "devfreq_peak_903mhz"), "FAIL", "peak check FAIL on 834")
    no_idle = dict(payload)
    no_idle["after"] = {"samples": [], "lines": [], "idle_231_seen": 0, "idle_wait_ms": 12000}
    res_noidle = analyze_payload(no_idle)
    _assert_eq(_status_of(res_noidle, "post_load_idle_231mhz"), "FAIL", "idle check FAIL when no 231")
    print("  [6/9] sustained 903MHz thermal & idle 231MHz curve analysis ... OK")

    # 6) full happy payload / scorecard
    _assert_eq(res["summary"]["overall"], "PASS", "happy overall PASS")
    _assert_eq(res["summary"]["counts"]["FAIL"], 0, "happy no FAIL")
    _assert_eq(_status_of(res, "zero_whea"), "PASS", "happy WHEA PASS")
    _assert_eq(_status_of(res, "zero_tdr"), "PASS", "happy TDR PASS")
    _assert_eq(_status_of(res, "mpo3_ubwc_err"), "PASS", "happy ubwc err PASS")
    _assert_eq(_status_of(res, "mpo3_ubwc_mask_0xf"), "PASS", "happy ubwc mask PASS")
    _assert_eq(_status_of(res, "mpo3_zero_underflow"), "PASS", "happy underflow PASS")
    _assert_eq(_status_of(res, "zero_deviceremoved"), "PASS", "happy DeviceRemoved PASS")
    _assert_eq(res["mpo3"]["commit_delta"], 2, "commit delta +2")
    report = render_report(res, "192.168.31.8", verbose=False)
    _assert("Avg FPS:" in report and "1% Low FPS:" in report, "report frame metrics")
    _assert("Peak OPP:" in report and "231MHz" in report, "report thermal")
    _assert("MPO3 HW commit #122" in report, "report MPO3")
    _assert("Overall" not in report or "Summary: PASS" in report, "report summary")
    _assert("stage=bench_done" in report, "report stage checkpoint")
    _assert("Stage checkpoint (gpu_stress_stage.txt): bench_done" in report, "report stage_file")
    _assert_eq(res["bench"]["stage"], "bench_done", "synthetic bench stage")
    print("  [7/9] happy payload evaluation + report render ... OK")

    # 7) degraded stability payloads
    def _clean_fail_case(**overrides: Any) -> dict[str, Any]:
        p = json.loads(json.dumps(payload))
        p.update(overrides)
        return p

    p_removed = _clean_fail_case(bench=payload["bench"].replace(
        "removed_hr=0x00000000|removed_seen=0", "removed_hr=0x887A0005|removed_seen=1"))
    r_rem = analyze_payload(p_removed)
    _assert_eq(_status_of(r_rem, "zero_deviceremoved"), "FAIL", "removed FAIL")
    _assert_eq(r_rem["summary"]["overall"], "FAIL", "removed overall FAIL")

    p_tdr = _clean_fail_case(events_since=[
        "12-30 10:00:05|4101|2|Display|Display driver amdkmd stopped responding and has successfully recovered."
    ])
    r_tdr = analyze_payload(p_tdr)
    _assert_eq(_status_of(r_tdr, "zero_tdr"), "FAIL", "TDR FAIL")
    _assert_eq(r_tdr["summary"]["overall"], "FAIL", "TDR overall FAIL")

    p_whea = _clean_fail_case(events_since=[
        "12-30 10:00:06|18|2|Microsoft-Windows-WHEA-Logger|A fatal hardware error has occurred."
    ])
    r_whea = analyze_payload(p_whea)
    _assert_eq(_status_of(r_whea, "zero_whea"), "FAIL", "WHEA FAIL")
    _assert_eq(r_whea["summary"]["overall"], "FAIL", "WHEA overall FAIL")

    p_ubwc = _clean_fail_case(during={"lines": payload["during"]["lines"] + [
        "disp: MPO3 HW commit #123 stages=4 pipes=4 sc=1 ubwc=0xf(tot=122 err=3) iflip=0(tot=90) top0Udr=0x14000000",
        "disp: SSPP_UBWC_ERROR_STATUS fault! new=1 total=3 last=0x1 lockedOut=1",
    ]})
    r_ubwc = analyze_payload(p_ubwc)
    _assert_eq(_status_of(r_ubwc, "mpo3_ubwc_err"), "FAIL", "ubwc err FAIL")
    _assert_eq(_status_of(r_ubwc, "mpo3_zero_underflow"), "FAIL", "underflow FAIL")
    _assert_eq(_status_of(r_ubwc, "log_clean_crash_unchanged"), "FAIL", "bad log FAIL")

    p_to = _clean_fail_case(bench=payload["bench"].replace(
        "fence_timeout=0|timeouts=0", "fence_timeout=1|timeouts=1"))
    r_to = analyze_payload(p_to)
    _assert_eq(_status_of(r_to, "zero_fence_timeout"), "FAIL", "fence timeout FAIL")
    print("  [8/9] degraded stability evaluators (Removed/TDR/WHEA/UBWC/timeout) ... OK")

    # 8) no MPO3 lines -> WARN not crash; crash.log changed -> FAIL
    p_nompo = json.loads(json.dumps(payload))
    p_nompo["pre"]["lines"] = [ln for ln in p_nompo["pre"]["lines"] if "MPO3 HW commit" not in ln]
    p_nompo["during"]["lines"] = [ln for ln in p_nompo["during"]["lines"] if "MPO3 HW commit" not in ln]
    p_nompo["post_load"]["lines"] = [ln for ln in p_nompo["post_load"]["lines"] if "MPO3 HW commit" not in ln]
    r_nompo = analyze_payload(p_nompo)
    _assert_eq(_status_of(r_nompo, "mpo3_hw_commit"), "WARN", "no MPO3 WARN")
    _assert_eq(r_nompo["summary"]["overall"], "WARN", "no MPO3 overall WARN")

    p_crash = json.loads(json.dumps(payload))
    p_crash["crash_after"] = {"exists": 1, "size": 4096, "mtime": "2026-12-30 10:00:07"}
    r_crash = analyze_payload(p_crash)
    _assert_eq(_status_of(r_crash, "log_clean_crash_unchanged"), "FAIL", "crash changed FAIL")
    print("  [9/9] missing-MPO3 WARN + crash.log change handling ... OK")

    print("[self-test] ALL 9 checks PASSED")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Adreno 750 GPU 3D gaming stress suite (stdlib, forced proxy bypass)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Examples:\n"
            "  %(prog)s --self-test\n"
            "  %(prog)s --ip 192.168.31.8 --duration 15\n"
            "  %(prog)s --ip 192.168.31.8 --duration 15 --verbose\n"
        ),
    )
    ap.add_argument("--ip", default=None, help=f"tablet IP (default: try {DEFAULT_IP}, then scan subnet)")
    ap.add_argument("--duration", type=float, default=DEFAULT_DURATION_S,
                    help=f"sustained D3D12 benchmark duration in seconds (default {DEFAULT_DURATION_S:g})")
    ap.add_argument("--iters", type=int, default=DEFAULT_ITERS,
                    help=f"per-pixel compute loop iterations (default {DEFAULT_ITERS})")
    ap.add_argument("--timeout", type=float, default=REQUEST_TIMEOUT,
                    help=f"HTTP request timeout seconds (default {REQUEST_TIMEOUT:g})")
    ap.add_argument("--verbose", action="store_true", help="print raw benchmark/log evidence")
    ap.add_argument("--self-test", action="store_true", help="run offline math/parser/evaluator tests")
    args = ap.parse_args()
    if args.self_test:
        return run_self_test()
    if args.duration <= 0 or not math.isfinite(args.duration):
        raise SystemExit("[ERROR] --duration must be > 0")
    if args.iters < 1:
        raise SystemExit("[ERROR] --iters must be >= 1")
    ip = resolve_tablet(args.ip)
    try:
        return run_live(ip, args.duration, args.iters, args.timeout, args.verbose)
    except KeyboardInterrupt:
        print("\n[interrupted]", file=sys.stderr)
        return 130


if __name__ == "__main__":
    raise SystemExit(main())