#!/usr/bin/env python3
"""
test_woa_live.py - OnePlus Pad Pro (caihong / OPD2404) WoA 实机全功能自动验收.

Python 3 标准库、强制绕过系统代理（ProxyHandler({})），复用平板 8765 端口
HTTP PowerShell 服务（X-Tok: c41h0ng）。默认自动扫描 192.168.31.1..254:8765。

用法:
  python3 scripts/test_woa_live.py --ip 192.168.31.8
  python3 scripts/test_woa_live.py --ip 192.168.31.8 --verbose
  python3 scripts/test_woa_live.py            # 自动扫描

安全约束:
  * 相机：仅查询 PnP 设备与静态日志，绝不打开相机流/不发送 START/PIN_CREATE。
  * 音频：通过 Core Audio 实际执行一次音量写入/回读与静音切换，随后恢复原值。
  * 其余子系统只读查询（服务/PnP/WMI/注册表/日志），不重启、不部署、不改配置。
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
import unicodedata
import urllib.request
from typing import Any

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
SUBNET_PREFIX = "192.168.31."
SCAN_TIMEOUT = 0.35
REQUEST_TIMEOUT = 120
PROBE_MARKER = "WQC_LIVE_PROBE_OK"
LIVE_MARKER_RE = re.compile(r"__WQC_LIVE_B64__([A-Za-z0-9+/=]+)__END__")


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


# --------------------------------------------------------------------------
# Remote PowerShell collector (single round-trip, JSON+base64 marker)
# --------------------------------------------------------------------------
PROBE_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME

  $svcNames = 'SM8550Perf,ShengKeys,QcomPower,CaihongPogo,CaihongAudio,QcomUsb,QcomBt7850,NovatekTouch,QcomSensors,QcomCamera,QcomIris,Adreno750,qcwlan'.Split(',')
  $svcOut = @()
  foreach ($sn in $svcNames) {
    $s = Get-Service -Name $sn -ErrorAction SilentlyContinue
    if ($s) { $svcOut += ($sn + '=' + $s.Status.ToString()) } else { $svcOut += ($sn + '=MISSING') }
  }
  $out.services = $svcOut

  $out.pnp = @(Get-CimInstance Win32_PnPEntity | Where-Object {
      $_.DeviceID -match '^(ACPI\\(CAIH000[1-9]|QCOM0750|NVTK3653)|ROOT\\(QCOMSENSORS|QCOMCAMERA|QCOMIRIS)|HID\\(NVTK3653|CAIH0004|CAIH0002|QCOMSENSORS)|PCI\\VEN_17CB&DEV_1107)' -or
      $_.PNPClass -eq 'AudioEndpoint' -or $_.PNPClass -eq 'Sensor'
    } | Sort-Object PNPClass, DeviceID | ForEach-Object {
      "$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.PNPClass)|$($_.Service)|$($_.Name)|$($_.DeviceID)"
    })

  $out.sound = @(Get-CimInstance Win32_SoundDevice | ForEach-Object {
    "$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.Name)|$($_.DeviceID)"
  })
  $out.video = @(Get-CimInstance Win32_VideoController | ForEach-Object {
    "$($_.Status)|$($_.ConfigManagerErrorCode)|$($_.CurrentHorizontalResolution)|$($_.CurrentVerticalResolution)|$($_.CurrentRefreshRate)|$($_.DriverVersion)|$($_.Name)"
  })

  $out.battery_win32 = @(Get-CimInstance Win32_Battery | ForEach-Object {
    "$($_.Name)|$($_.BatteryStatus)|$($_.EstimatedChargeRemaining)|$($_.DesignVoltage)|$($_.Availability)"
  })
  $out.battery_status = @(Get-CimInstance -Namespace root\wmi -ClassName BatteryStatus | ForEach-Object {
    "PowerOnline=$($_.PowerOnline)|Charging=$($_.Charging)|Discharging=$($_.Discharging)|Voltage=$($_.Voltage)|ChargeRate=$($_.ChargeRate)|DischargeRate=$($_.DischargeRate)|RemainingCapacity=$($_.RemainingCapacity)|Critical=$($_.Critical)"
  })
  $out.battery_full = @(Get-CimInstance -Namespace root\wmi -ClassName BatteryFullChargedCapacity | ForEach-Object {
    "FullChargedCapacity=$($_.FullChargedCapacity)|Active=$($_.Active)|InstanceName=$($_.InstanceName)"
  })
  $out.battery_temp = @(Get-CimInstance -Namespace root\wmi -ClassName BatteryTemperature | ForEach-Object {
    "Temperature=$($_.Temperature)|InstanceName=$($_.InstanceName)"
  })
  $out.battery_cycle = @(Get-CimInstance -Namespace root\wmi -ClassName BatteryCycleCount | ForEach-Object {
    "CycleCount=$($_.CycleCount)"
  })

  $out.net = @(Get-NetAdapter | ForEach-Object {
    "$($_.Name)|$($_.Status)|$($_.InterfaceDescription)|$($_.LinkSpeed)"
  })

  # ---- Core Audio IAudioEndpointVolume read/write/mute toggle (restores original) ----
  $audioCode = @"
using System;
using System.Globalization;
using System.Runtime.InteropServices;
public static class WoaLiveAudioProbeV2 {
    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class MMDeviceEnumeratorComObject { }
    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDeviceEnumerator {
        [PreserveSig] int EnumAudioEndpoints(int dataFlow, int stateMask, out IMMDeviceCollection devices);
        [PreserveSig] int GetDefaultAudioEndpoint(int dataFlow, int role, out IMMDevice endpoint);
        [PreserveSig] int GetDevice(string id, out IMMDevice device);
        [PreserveSig] int RegisterEndpointNotificationCallback(IntPtr cb);
        [PreserveSig] int UnregisterEndpointNotificationCallback(IntPtr cb);
    }
    [ComImport, Guid("0BD7A1BE-7A1A-44DB-8397-CC5392387B5E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDeviceCollection {
        [PreserveSig] int GetCount(out int count);
        [PreserveSig] int Item(int index, out IMMDevice device);
    }
    [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IMMDevice {
        [PreserveSig] int Activate(ref Guid iid, int clsCtx, IntPtr activationParams, [MarshalAs(UnmanagedType.IUnknown)] out object iface);
        [PreserveSig] int OpenPropertyStore(int access, out IntPtr store);
        [PreserveSig] int GetId([MarshalAs(UnmanagedType.LPWStr)] out string id);
        [PreserveSig] int GetState(out int state);
    }
    [ComImport, Guid("5CDF2C82-841E-4546-9722-0CF74078229A"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IAudioEndpointVolume {
        [PreserveSig] int RegisterControlChangeNotify(IntPtr n);
        [PreserveSig] int UnregisterControlChangeNotify(IntPtr n);
        [PreserveSig] int GetChannelCount(out uint count);
        [PreserveSig] int SetMasterVolumeLevel(float db, ref Guid ctx);
        [PreserveSig] int SetMasterVolumeLevelScalar(float level, ref Guid ctx);
        [PreserveSig] int GetMasterVolumeLevel(out float db);
        [PreserveSig] int GetMasterVolumeLevelScalar(out float level);
        [PreserveSig] int SetChannelVolumeLevel(uint ch, float db, ref Guid ctx);
        [PreserveSig] int SetChannelVolumeLevelScalar(uint ch, float level, ref Guid ctx);
        [PreserveSig] int GetChannelVolumeLevel(uint ch, out float db);
        [PreserveSig] int GetChannelVolumeLevelScalar(uint ch, out float level);
        [PreserveSig] int SetMute([MarshalAs(UnmanagedType.Bool)] bool mute, ref Guid ctx);
        [PreserveSig] int GetMute([MarshalAs(UnmanagedType.Bool)] out bool mute);
        [PreserveSig] int GetVolumeStepInfo(out uint step, out uint stepCount);
        [PreserveSig] int VolumeStepUp(ref Guid ctx);
        [PreserveSig] int VolumeStepDown(ref Guid ctx);
        [PreserveSig] int QueryHardwareSupport(out uint mask);
        [PreserveSig] int GetVolumeRange(out float min, out float max, out float inc);
    }
    public static int CountEndpoints(int flow) {
        try {
            var en = (IMMDeviceEnumerator)new MMDeviceEnumeratorComObject();
            IMMDeviceCollection col;
            int hr = en.EnumAudioEndpoints(flow, 1, out col);
            if (hr != 0 || col == null) return -1;
            int count; col.GetCount(out count);
            return count;
        } catch { return -1; }
    }
    public static string TestRender(int index, float testScalar) {
        IAudioEndpointVolume vol = null;
        float orig = 0f; bool origMute = false; bool haveOrig = false;
        try {
            var en = (IMMDeviceEnumerator)new MMDeviceEnumeratorComObject();
            IMMDeviceCollection col;
            int hr = en.EnumAudioEndpoints(0, 1, out col);
            if (hr != 0 || col == null) return "ERR enum 0x" + hr.ToString("X8");
            int count; col.GetCount(out count);
            if (index < 0 || index >= count) return "ERR index " + index + "/" + count;
            IMMDevice dev; col.Item(index, out dev);
            string id; dev.GetId(out id);
            Guid iid = typeof(IAudioEndpointVolume).GUID;
            object o; hr = dev.Activate(ref iid, 23, IntPtr.Zero, out o);
            if (hr != 0 || o == null) return "ERR activate 0x" + hr.ToString("X8") + " id=" + id;
            vol = (IAudioEndpointVolume)o;
            uint ch; vol.GetChannelCount(out ch);
            vol.GetMasterVolumeLevelScalar(out orig);
            vol.GetMute(out origMute);
            haveOrig = true;
            Guid ctx = Guid.Empty;
            int hrSet = vol.SetMasterVolumeLevelScalar(testScalar, ref ctx);
            float after; vol.GetMasterVolumeLevelScalar(out after);
            bool flip = !origMute;
            int hrMute = vol.SetMute(flip, ref ctx);
            bool gotMute; vol.GetMute(out gotMute);
            vol.SetMute(origMute, ref ctx);
            vol.SetMasterVolumeLevelScalar(orig, ref ctx);
            float restored; vol.GetMasterVolumeLevelScalar(out restored);
            bool restoredMute; vol.GetMute(out restoredMute);
            haveOrig = false;
            return string.Format(CultureInfo.InvariantCulture,
                "OK|{0}|count={1}|ch={2}|orig={3:F4}|origMute={4}|setScalar={5:F4}|hrSet=0x{6:X8}|after={7:F4}|flip={8}|hrMute=0x{9:X8}|gotMute={10}|restored={11:F4}|restoredMute={12}",
                id, count, ch, orig, origMute, testScalar, hrSet, after, flip, hrMute, gotMute, restored, restoredMute);
        } catch (Exception ex) {
            return "ERR " + ex.GetType().Name + ": " + ex.Message;
        } finally {
            if (haveOrig && vol != null) {
                try { Guid ctx2 = Guid.Empty; vol.SetMute(origMute, ref ctx2); vol.SetMasterVolumeLevelScalar(orig, ref ctx2); } catch { }
            }
        }
    }
}
"@
  $out.audio_test = [ordered]@{ ok = $false; render_count = -1; capture_count = -1; results = @(); err = '' }
  try {
    if (-not ('WoaLiveAudioProbeV2' -as [type])) { Add-Type -TypeDefinition $audioCode -Language CSharp }
    $out.audio_test.render_count = [WoaLiveAudioProbeV2]::CountEndpoints(0)
    $out.audio_test.capture_count = [WoaLiveAudioProbeV2]::CountEndpoints(1)
    $res = @()
    $lim = [Math]::Min([Math]::Max($out.audio_test.render_count, 0), 4)
    for ($ai = 0; $ai -lt $lim; $ai++) {
      $res += [WoaLiveAudioProbeV2]::TestRender($ai, 0.35)
    }
    $out.audio_test.results = $res
    $out.audio_test.ok = $true
  } catch {
    $out.audio_test.err = $_.Exception.Message
  }

  # ---- Public logs: head + filtered marks + tail ----
  $logNames = 'caihong_audio.log,caihong_audio_vol.txt,winsheng_pwr.log,caihong_sensors.log,caihong_sensors_live.log,winsheng_bt.log,winsheng_touch.log,caihong_pogo.log,winsheng_keys.log,winsheng_iris.log,adreno750.log,adreno750_crash.log,adreno750.prev.log,sm8550_perf.log,sm8550_sleep.log,caihong_cam.log,caihong_cam_stream.log,caihong_adsp_otg.log,caihong_backlight.log'.Split(',')
  $logs = [ordered]@{}
  foreach ($n in $logNames) {
    $p = Join-Path 'C:\Users\Public' $n
    if (-not (Test-Path -LiteralPath $p)) {
      $logs[$n] = [ordered]@{ exists = $false }
      continue
    }
    $fi = Get-Item -LiteralPath $p
    $entry = [ordered]@{ exists = $true; size = $fi.Length; mtime = $fi.LastWriteTime.ToString('MM-dd HH:mm:ss'); head = @(); marks = @(); tail = @() }
    if ($n -eq 'caihong_audio_vol.txt') {
      try { $entry.tail = @([IO.File]::ReadAllText($p).Trim()) } catch { }
      $logs[$n] = $entry
      continue
    }
    try {
      $b = [IO.File]::ReadAllBytes($p)
      if ($b.Length -gt 1048576) { $b = $b[($b.Length - 1048576)..($b.Length - 1)] }
      $t = ''
      if ($b.Length -ge 2 -and (($b[0] -eq 0xFF -and $b[1] -eq 0xFE) -or ($b[0] -ne 0 -and $b[1] -eq 0))) {
        $t = [Text.Encoding]::Unicode.GetString($b)
      } else {
        $t = [Text.Encoding]::UTF8.GetString($b)
      }
      $lines = @($t -split "`r?`n" | Where-Object { $_.Trim() -ne '' } | ForEach-Object {
        $s = $_.TrimEnd()
        if ($s.Length -gt 240) { $s = $s.Substring(0, 240) }
        $s
      })
      $headN = 12; $tailN = 50
      if ($n -eq 'winsheng_pwr.log') { $tailN = 40 }
      if ($n -eq 'adreno750.log' -or $n -eq 'adreno750.prev.log') { $tailN = 25 }
      if ($lines.Count -gt 0) {
        $entry.head = @($lines[0..([Math]::Min($headN - 1, $lines.Count - 1))])
        $entry.tail = @($lines[([Math]::Max(0, $lines.Count - $tailN))..($lines.Count - 1)])
      }
      if ($n -eq 'caihong_audio.log') {
        $entry.marks = @($lines | Where-Object { $_ -match 'CaihongAudio v|\[AMP\] AW88261|\[ADSP\]|AudioReach 8ch|\[AR\] cmd|\[MUTE\] set|\[VOL\] set|AttachRing|SetState|ERR' } | Select-Object -Last 80)
      }
      if ($n -eq 'winsheng_pwr.log') {
        $entry.marks = @($lines | Where-Object { $_ -match 'QcomPower v|battc OK|\[BATT\]' } | Select-Object -Last 20)
      }
    } catch {
      $entry.err = $_.Exception.Message
    }
    $logs[$n] = $entry
  }
  $out.logs = $logs

  # ---- Adreno750 GMU stage evidence (full log filtered, latest cycles kept) ----
  $adreno = [ordered]@{ exists = $false; stages = @(); alt_exists = $false }
  $ap = 'C:\Users\Public\adreno750.log'
  if (Test-Path -LiteralPath $ap) {
    $adreno.exists = $true
    try {
      $ab = [IO.File]::ReadAllBytes($ap)
      $at = [Text.Encoding]::UTF8.GetString($ab)
      $al = @($at -split "`r?`n" | Where-Object { $_.Trim() -ne '' } | ForEach-Object {
        $s = $_.TrimEnd(); if ($s.Length -gt 260) { $s = $s.Substring(0, 260) }; $s
      })
      $adreno.stages = @($al | Where-Object { $_ -match 'stage|\[gate\]|GMU|DCVS|READY|FAILED|CM3_FAULT|ZAP|SQE|AQE|timeout|StartDevice|StopDevice|RemoveDevice|DriverUnload|Adreno 750 WDDM' } | Select-Object -Last 200)
    } catch { }
  }
  $adreno.alt_exists = Test-Path -LiteralPath 'C:\Windows\System32\drivers\adreno750\adreno750.log'
  $out.adreno = $adreno

  # ---- QcomIris MFT registration / files ----
  $iris = [ordered]@{}
  $decClsid = '{7A85501D-3C14-4F90-B217-5348454E4701}'
  $encClsid = '{7A85501D-3C14-4F90-B217-5348454E4702}'
  $iris.dec_inproc = Test-Path ('HKLM:\SOFTWARE\Classes\CLSID\' + $decClsid + '\InprocServer32')
  $iris.enc_inproc = Test-Path ('HKLM:\SOFTWARE\Classes\CLSID\' + $encClsid + '\InprocServer32')
  $iris.dec_inproc_wow = Test-Path ('HKLM:\SOFTWARE\WOW6432Node\Classes\CLSID\' + $decClsid + '\InprocServer32')
  $iris.enc_inproc_wow = Test-Path ('HKLM:\SOFTWARE\WOW6432Node\Classes\CLSID\' + $encClsid + '\InprocServer32')
  $iris.dec_inproc_path = [string](Get-ItemProperty ('HKLM:\SOFTWARE\Classes\CLSID\' + $decClsid + '\InprocServer32') -ErrorAction SilentlyContinue).'(default)'
  $iris.enc_inproc_path = [string](Get-ItemProperty ('HKLM:\SOFTWARE\Classes\CLSID\' + $encClsid + '\InprocServer32') -ErrorAction SilentlyContinue).'(default)'
  $iris.dec_transforms = Test-Path ('HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\' + $decClsid.ToLower())
  $iris.enc_transforms = Test-Path ('HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\' + $encClsid.ToLower())
  $iris.dec_transforms_wow = Test-Path ('HKLM:\SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\' + $decClsid.ToLower())
  $iris.enc_transforms_wow = Test-Path ('HKLM:\SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\' + $encClsid.ToLower())
  $iris.files = @('C:\Windows\System32\WinQcomIrisMft.dll', 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll', 'C:\Windows\System32\drivers\qcomiris\vpu33_4v.mbn') | ForEach-Object {
    $f = Get-Item -LiteralPath $_ -ErrorAction SilentlyContinue
    if ($f) { "$_|$($f.Length)" } else { "$_|MISSING" }
  }
  $out.iris = $iris

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__WQC_LIVE_B64__' + $b64 + '__END__')
}
'''


# --------------------------------------------------------------------------
# Parsing / scoring helpers
# --------------------------------------------------------------------------
def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    return [v]


def int_safe(v: Any) -> int | None:
    try:
        return int(str(v).strip())
    except (TypeError, ValueError):
        return None


def float_safe(v: Any) -> float | None:
    try:
        return float(str(v).strip())
    except (TypeError, ValueError):
        return None


def parse_pnp(raw: Any) -> list[dict[str, str]]:
    out: list[dict[str, str]] = []
    for s in as_list(raw):
        if not isinstance(s, str):
            continue
        parts = s.split("|", 5)
        if len(parts) < 6:
            continue
        status, err, cls, svc, name, devid = parts
        out.append({"status": status, "err": err, "cls": cls, "svc": svc, "name": name, "id": devid})
    return out


def is_ok(dev: dict[str, str]) -> bool:
    return dev.get("status") == "OK" and dev.get("err") in ("0", "CM_PROB_NONE", "")


def parse_kv(raw: Any) -> dict[str, str]:
    d: dict[str, str] = {}
    for s in as_list(raw):
        if not isinstance(s, str):
            continue
        for part in s.split("|"):
            if "=" in part:
                k, v = part.split("=", 1)
                d[k.strip()] = v.strip()
    return d


def log_entry(data: dict[str, Any], name: str) -> dict[str, Any]:
    logs = data.get("logs") or {}
    e = logs.get(name) if isinstance(logs, dict) else None
    if not isinstance(e, dict) or not e.get("exists"):
        return {"exists": False, "size": 0, "mtime": "", "head": [], "marks": [], "tail": [],
                "lines": [], "text": ""}
    head = [x for x in as_list(e.get("head")) if isinstance(x, str)]
    marks = [x for x in as_list(e.get("marks")) if isinstance(x, str)]
    tail = [x for x in as_list(e.get("tail")) if isinstance(x, str)]
    lines = head + marks + tail
    return {
        "exists": True,
        "size": int_safe(e.get("size")) or 0,
        "mtime": str(e.get("mtime") or ""),
        "head": head,
        "marks": marks,
        "tail": tail,
        "lines": lines,
        "text": "\n".join(lines),
    }


def pnp_brief(devs: list[dict[str, str]]) -> str:
    if not devs:
        return "MISSING"
    return ", ".join(f"{d['status']}/{d['err'] or '0'}" for d in devs)


def new_section(title: str) -> dict[str, Any]:
    return {"title": title, "checks": [], "summary": ""}


def add_check(sec: dict[str, Any], name: str, ok: bool, detail: str = "", weight: int = 1) -> None:
    sec["checks"].append({"name": name, "ok": bool(ok), "detail": detail, "weight": weight})


def sec_totals(sec: dict[str, Any]) -> tuple[int, int]:
    earned = sum(c["weight"] for c in sec["checks"] if c["ok"])
    total = sum(c["weight"] for c in sec["checks"])
    return earned, total


def hex0(v: Any) -> bool:
    s = str(v or "").strip().lower()
    if not s.startswith("0x"):
        return False
    try:
        return int(s, 16) == 0
    except ValueError:
        return False


# --------------------------------------------------------------------------
# Subsystem evaluators
# --------------------------------------------------------------------------
def eval_audio(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("音频 CaihongAudio")
    devs = [p for p in pnp if p["id"].upper().startswith("ACPI\\CAIH0005")]
    add_check(sec, "服务/设备", svc.get("CaihongAudio") == "Running" and any(is_ok(p) for p in devs),
              f"svc={svc.get('CaihongAudio', 'MISSING')} dev={pnp_brief(devs)}", 2)

    eps = [p for p in pnp if p["cls"] == "AudioEndpoint"]
    aeps = [p for p in eps if any(k in p["name"] for k in ("OnePlus", "Caihong", "AudioReach"))]
    render_ep = [p for p in aeps if "{0.0.0." in p["id"]]
    capture_ep = [p for p in aeps if "{0.0.1." in p["id"]]
    eps_ok = bool(render_ep) and bool(capture_ep) and all(is_ok(p) for p in render_ep + capture_ep)
    add_check(sec, "音频端点注册", eps_ok,
              f"render={len(render_ep)} capture={len(capture_ep)} "
              f"{'/'.join(sorted({p['status'] for p in aeps})) or 'NONE'}", 2)

    atest = data.get("audio_test") or {}
    raw_results = as_list(atest.get("results"))
    parsed: list[dict[str, str]] = []
    for s in raw_results:
        if not isinstance(s, str) or not s.startswith("OK|"):
            continue
        parts = s.split("|")
        d: dict[str, str] = {"id": parts[1] if len(parts) > 1 else ""}
        for part in parts[2:]:
            if "=" in part:
                k, v = part.split("=", 1)
                d[k] = v
        parsed.append(d)
    ep_ids = {p["id"].replace("SWD\\MMDEVAPI\\", "").lower() for p in render_ep}
    chosen = next((r for r in parsed if r.get("id", "").lower() in ep_ids), None)
    if chosen is None and parsed:
        chosen = parsed[0]

    vol_ok = mute_ok = restore_ok = False
    vol_txt = mute_txt = "未执行"
    if chosen:
        orig = float_safe(chosen.get("orig"))
        after = float_safe(chosen.get("after"))
        restored = float_safe(chosen.get("restored"))
        target = float_safe(chosen.get("setScalar"))
        orig_m = str(chosen.get("origMute", "")).lower()
        flip_m = str(chosen.get("flip", "")).lower()
        got_m = str(chosen.get("gotMute", "")).lower()
        rest_m = str(chosen.get("restoredMute", "")).lower()
        hr_set_ok = hex0(chosen.get("hrSet"))
        hr_mute_ok = hex0(chosen.get("hrMute"))
        vol_ok = hr_set_ok and orig is not None and after is not None and target is not None and abs(after - target) <= 0.02
        mute_ok = hr_mute_ok and got_m == flip_m
        restore_ok = (orig is not None and restored is not None and abs(restored - orig) <= 0.01
                      and rest_m == orig_m)
        if orig is not None and after is not None and restored is not None:
            vol_txt = f"{orig:.2f}→{after:.2f}→{restored:.2f}"
        else:
            vol_txt = str(chosen)
        mute_txt = f"{orig_m}→{got_m}→{rest_m}"
        if not hex0(chosen.get("hrSet")):
            vol_txt += f" (hrSet={chosen.get('hrSet')})"
        if not hex0(chosen.get("hrMute")):
            mute_txt += f" (hrMute={chosen.get('hrMute')})"
    else:
        err_raw = next((s for s in raw_results if isinstance(s, str)), "")
        vol_txt = mute_txt = str(atest.get("err") or err_raw or "无可用渲染端点")
    add_check(sec, "音量写入/回读", vol_ok, vol_txt, 2)
    add_check(sec, "静音切换/回读", mute_ok, mute_txt, 2)
    add_check(sec, "原音量/静音恢复", restore_ok, f"restored={vol_txt.split('→')[-1] if '→' in vol_txt else '-'} mute={mute_txt.split('→')[-1] if '→' in mute_txt else '-'}", 1)

    la = log_entry(data, "caihong_audio.log")
    text = la["text"]
    has_amp = "AW88261 probe" in text
    has_graph = "AudioReach 8ch TDM graph OPEN OK" in text
    adsp_hits = re.findall(r"\[ADSP\] GLink bridge status a=0x([0-9a-fA-F]+)", text)
    adsp_ready = bool(adsp_hits) and int(adsp_hits[-1], 16) != 0
    recent_timeouts = sum(1 for ln in dict.fromkeys(la["tail"] + la["marks"]) if "[AR] cmd timeout" in ln)
    recent_timeouts = min(recent_timeouts, 99)
    log_ok = la["exists"] and has_amp and has_graph and adsp_ready and recent_timeouts == 0
    add_check(sec, "驱动日志与 ADSP 桥", log_ok,
              f"log={'OK' if la['exists'] else 'MISSING'} AMP={'OK' if has_amp else '缺'} "
              f"Graph={'OK' if has_graph else '缺'} ADSP桥={'ready' if adsp_ready else 'not-ready'} "
              f"AR_timeout={recent_timeouts}", 1)
    sec["summary"] = (f"端点 {len(aeps)} 个({len(render_ep)}R/{len(capture_ep)}C); 音量 {vol_txt}; "
                      f"静音 {mute_txt}; ADSP桥={'ready' if adsp_ready else 'not-ready'}; "
                      f"AR_timeout={recent_timeouts}")
    return sec


def eval_battery(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("电池与快充 QcomPower")
    devs = [p for p in pnp if p["id"].upper().startswith("ACPI\\CAIH0003")]
    add_check(sec, "服务/设备", svc.get("QcomPower") == "Running" and any(is_ok(p) for p in devs),
              f"svc={svc.get('QcomPower', 'MISSING')} dev={pnp_brief(devs)}", 1)

    bw = as_list(data.get("battery_win32"))
    pct = design_v = None
    if bw and isinstance(bw[0], str):
        parts = bw[0].split("|")
        if len(parts) >= 4:
            pct = int_safe(parts[2])
            design_v = int_safe(parts[3])
    win32_ok = pct is not None and 0 <= pct <= 100 and design_v is not None and 2500 <= design_v <= 10000
    add_check(sec, "Win32_Battery SOC/电压", win32_ok,
              f"soc={pct}% designVoltage={design_v}mV", 2)

    bs = parse_kv(data.get("battery_status"))
    voltage = int_safe(bs.get("Voltage"))
    online = bs.get("PowerOnline")
    charging = bs.get("Charging")
    discharging = bs.get("Discharging")
    bs_ok = voltage is not None and voltage > 0 and online in ("True", "False")
    add_check(sec, "root\\wmi BatteryStatus 电压/状态", bs_ok,
              f"PowerOnline={online} Charging={charging} Discharging={discharging} Voltage={voltage}mV", 2)

    bf = parse_kv(data.get("battery_full"))
    bt = parse_kv(data.get("battery_temp"))
    full_cap = int_safe(bf.get("FullChargedCapacity"))
    temp_dk = int_safe(bt.get("Temperature"))
    temp_c = (temp_dk / 10.0 - 273.15) if temp_dk is not None else None
    temp_ok = temp_c is not None and 0 <= temp_c <= 80
    add_check(sec, "满充容量/电池温度", full_cap is not None and full_cap > 0 and temp_ok and temp_ok,
              f"FullChargedCapacity={full_cap}mWh Temp={temp_c:.1f}C" if temp_c is not None else f"FullChargedCapacity={full_cap} Temp=MISSING", 1)

    lp = log_entry(data, "winsheng_pwr.log")
    batt_line = ""
    for ln in reversed(lp["tail"] + lp["marks"]):
        if "[BATT]" in ln:
            batt_line = ln
            break
    fields = {k: v for k, v in re.findall(r"([A-Za-z0-9_]+)=([^\s]+)", batt_line)}
    need = ("soc", "mv", "ma", "mw", "T", "usb", "uv", "ua", "umw", "ct", "pmax")
    log_ok = lp["exists"] and bool(batt_line) and all(k in fields for k in need)
    soc_log = int_safe(str(fields.get("soc", "")).rstrip("%"))
    mv_log = int_safe(fields.get("mv"))
    ma_log = int_safe(fields.get("ma"))
    mw_log = int_safe(fields.get("mw"))
    usb_log = int_safe(fields.get("usb"))
    uv_log = int_safe(fields.get("uv"))
    ua_log = int_safe(fields.get("ua"))
    ct_log = int_safe(fields.get("ct"))
    pmax_log = fields.get("pmax", "-")
    add_check(sec, "QcomPower 日志 [BATT]", log_ok,
              (f"soc={soc_log}% mv={mv_log}mV ma={ma_log}mA mw={mw_log}mW "
               f"usb={usb_log} uv={uv_log} ua={ua_log} ct={ct_log} pmax={pmax_log}")
              if batt_line else f"log={'OK' if lp['exists'] else 'MISSING'} 无[BATT]行", 2)

    battc = bool(re.search(r"battc OK wmi/cb=\s*0x[0-9a-fA-F]+\s+0x[0-9a-fA-F]+", lp["text"]))
    add_check(sec, "battc WMI 回调注册", battc,
              next((ln for ln in lp["lines"] if "battc OK" in ln), "未找到 battc OK 标记"), 1)

    cons_ok = (pct is not None and soc_log is not None and abs(pct - soc_log) <= 5
               and voltage is not None and mv_log is not None and abs(voltage - mv_log) <= 200)
    add_check(sec, "WMI/日志一致性", cons_ok,
              f"pct={pct}% vs log soc={soc_log}%; V={voltage}mV vs log mv={mv_log}mV", 1)

    if usb_log == 1:
        chg_txt = f"USB uv={uv_log} ua={ua_log} ct={ct_log} pmax={pmax_log}"
    else:
        chg_txt = f"USB未接入(usb={usb_log})"
    sec["summary"] = (f"SOC {pct}%/{soc_log}% V={voltage}/{mv_log}mV I={ma_log}mA P={mw_log}mW; "
                      f"{chg_txt}; T={temp_c:.1f}C" if temp_c is not None
                      else f"SOC {pct}%/{soc_log}% V={voltage}/{mv_log}mV; {chg_txt}")
    return sec


def eval_sensors(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("传感器 QcomSensors")
    parent = [p for p in pnp if p["id"].upper().startswith("ROOT\\QCOMSENSORS")]
    add_check(sec, "服务/父设备", svc.get("QcomSensors") == "Running" and any(is_ok(p) for p in parent),
              f"svc={svc.get('QcomSensors', 'MISSING')} dev={pnp_brief(parent)}", 2)

    def hid_ok(col: str) -> bool:
        return any(is_ok(p) for p in pnp if p["id"].upper().startswith(f"HID\\QCOMSENSORS&{col}"))

    def sensor_class(pat: str) -> bool:
        return any(is_ok(p) and re.search(pat, p["name"], re.I) for p in pnp if p["cls"] == "Sensor")

    als_ok = hid_ok("COL01") and sensor_class(r"环境光|Ambient|Light")
    acc_ok = hid_ok("COL02") and sensor_class(r"加速度|Accel")
    gyr_ok = hid_ok("COL03") and sensor_class(r"陀螺|Gyro")
    add_check(sec, "环境光 ALS 在线", als_ok, f"HID COL01={'OK' if hid_ok('COL01') else 'FAIL'} SensorClass={'OK' if sensor_class(r'环境光|Ambient|Light') else 'FAIL'}", 1)
    add_check(sec, "3D 加速度计在线", acc_ok, f"HID COL02={'OK' if hid_ok('COL02') else 'FAIL'} SensorClass={'OK' if sensor_class(r'加速度|Accel') else 'FAIL'}", 1)
    add_check(sec, "3D 陀螺仪在线", gyr_ok, f"HID COL03={'OK' if hid_ok('COL03') else 'FAIL'} SensorClass={'OK' if sensor_class(r'陀螺|Gyro') else 'FAIL'}", 1)

    l1 = log_entry(data, "caihong_sensors.log")
    l2 = log_entry(data, "caihong_sensors_live.log")
    text = l1["text"] + "\n" + l2["text"]
    sns_start = "CaihongSnsStart=1" in text and "[SNS] SSC 0x190 found" in text
    add_check(sec, "SnsStart / SSC 0x190", sns_start,
              f"CaihongSnsStart={'1' if 'CaihongSnsStart=1' in text else '缺'} SSC={'found' if '[SNS] SSC 0x190 found' in text else '缺'}", 2)

    fr_attach = bool(re.search(r"\[SNS\] FastRPC attach a=0\b", text))
    fr_init = bool(re.search(r"\[SNS\] FastRPC init2 a=0\b", text))
    add_check(sec, "FastRPC attach/init2 rc=0", fr_attach and fr_init,
              f"attach={'OK' if fr_attach else 'FAIL'} init2={'OK' if fr_init else 'FAIL'}", 1)

    mq = re.search(r"\[SNS\] QRTR stats rx/tx/fail a=(\d+) b=(\d+) c=(\d+)", text)
    rx = int(mq.group(1)) if mq else None
    tx = int(mq.group(2)) if mq else None
    fail = int(mq.group(3)) if mq else None
    qrtr_ok = mq is not None and rx is not None and tx is not None and rx > 0 and tx > 0
    add_check(sec, "QRTR rx/tx 计数", qrtr_ok,
              f"rx={rx} tx={tx} fail={fail}" if mq else "未找到 QRTR stats 行", 2)

    live_hits = [k for k in ("ALS_IPC_LIVE", "ACCEL_IPC_LIVE", "GYRO_LIVE") if k in text]
    sec["summary"] = (f"ALS/Accel/Gyro={'OK/OK/OK' if (als_ok and acc_ok and gyr_ok) else '缺项'}; "
                      f"QRTR rx={rx} tx={tx} fail={fail}; SnsStart+SSC={'OK' if sns_start else 'FAIL'}; "
                      f"FastRPC={'OK' if (fr_attach and fr_init) else 'FAIL'}; live样本={','.join(live_hits) if live_hits else '无'}")
    return sec


def eval_bt_wifi(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("蓝牙与 Wi-Fi")
    bt_devs = [p for p in pnp if p["id"].upper().startswith("ACPI\\CAIH0007")]
    add_check(sec, "QcomBt7850 服务/设备", svc.get("QcomBt7850") == "Running" and any(is_ok(p) for p in bt_devs),
              f"svc={svc.get('QcomBt7850', 'MISSING')} dev={pnp_brief(bt_devs)}", 2)

    lb = log_entry(data, "winsheng_bt.log")
    bt_txt = lb["text"]
    fw_ok = lb["exists"] and all(k in bt_txt for k in ("hmtbtfw20.tlv", "hmtnv20.bin", "BT 5.3 FW ACTIVE"))
    add_check(sec, "BT 固件下载/激活", fw_ok,
              f"hmtbtfw20.tlv={'OK' if 'hmtbtfw20.tlv' in bt_txt else '缺'} "
              f"hmtnv20.bin={'OK' if 'hmtnv20.bin' in bt_txt else '缺'} "
              f"FW_ACTIVE={'OK' if 'BT 5.3 FW ACTIVE' in bt_txt else '缺'}", 2)
    start_ok = lb["exists"] and "START_DEVICE complete" in bt_txt
    add_check(sec, "BT START_DEVICE", start_ok, "START_DEVICE complete" if start_ok else "日志未见完成标记", 1)

    wifi_devs = [p for p in pnp if p["id"].upper().startswith("PCI\\VEN_17CB&DEV_1107")]
    add_check(sec, "WCN7850 Wi-Fi 设备", any(is_ok(p) for p in wifi_devs),
              f"dev={pnp_brief(wifi_devs)} {wifi_devs[0]['name'] if wifi_devs else ''}".strip(), 2)
    add_check(sec, "qcwlan 服务", svc.get("qcwlan") == "Running", f"qcwlan={svc.get('qcwlan', 'MISSING')}", 1)

    net_entries: list[dict[str, str]] = []
    for s in as_list(data.get("net")):
        if isinstance(s, str):
            parts = s.split("|")
            if len(parts) >= 4:
                net_entries.append({"name": parts[0], "status": parts[1], "desc": parts[2], "speed": parts[3]})
    wlan = next((n for n in net_entries if n["name"].upper().startswith("WLAN") and n["status"] == "Up"), None)
    if wlan is None:
        wlan = next((n for n in net_entries if n["name"].upper().startswith("WLAN")), None)
    wifi_up = bool(wlan and wlan["status"] == "Up")
    add_check(sec, "WLAN 适配器状态", wifi_up,
              f"{wlan['name']}={wlan['status']} {wlan['speed']}" if wlan else "未找到 WLAN 适配器", 2)

    bt_ver = ""
    mv = re.search(r"QcomBt7850\.sys v(\d+\.\d+\.\d+\.\d+)", bt_txt)
    if mv:
        bt_ver = mv.group(1)
    sec["summary"] = (f"BT v{bt_ver or '-'} FW={'ACTIVE' if fw_ok else 'FAIL'} START={'OK' if start_ok else 'FAIL'}; "
                      f"WCN7850={'OK' if any(is_ok(p) for p in wifi_devs) else 'FAIL'} qcwlan={svc.get('qcwlan', 'MISSING')} "
                      f"WLAN={wlan['status'] if wlan else 'MISSING'} {wlan['speed'] if wlan else ''}".strip())
    return sec


def eval_touch_keys(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("触摸与键盘")
    # NovatekTouch
    nt = [p for p in pnp if p["id"].upper().startswith("ACPI\\NVTK3653")]
    add_check(sec, "NovatekTouch 服务/设备", svc.get("NovatekTouch") == "Running" and any(is_ok(p) for p in nt),
              f"svc={svc.get('NovatekTouch', 'MISSING')} dev={pnp_brief(nt)}", 2)
    nt_hid = [p for p in pnp if p["id"].upper().startswith("HID\\NVTK3653&COL")]
    nt_ok = any(is_ok(p) and "COL01" in p["id"].upper() for p in nt_hid) and \
            any(is_ok(p) and "COL02" in p["id"].upper() for p in nt_hid)
    add_check(sec, "Touch/笔 HID 集合", nt_ok,
              "COL01(触摸屏)=" + ("OK" if any(is_ok(p) and "COL01" in p["id"].upper() for p in nt_hid) else "FAIL")
              + " COL02(手写笔)=" + ("OK" if any(is_ok(p) and "COL02" in p["id"].upper() for p in nt_hid) else "FAIL"), 2)
    lt = log_entry(data, "winsheng_touch.log")
    touch_txt = lt["text"]
    touch_ready = bool(re.search(r"CaihongTouch:\s*READY\s*\(3000x2120", touch_txt))
    tvers = re.findall(r"CaihongTouch v(\d+\.\d+\.\d+\.\d+)", touch_txt)
    hr_fail = touch_txt.count("high-response cmd failed")
    add_check(sec, "NovatekTouch 日志 READY", touch_ready,
              f"v{tvers[-1] if tvers else '-'} READY(3000x2120)={'OK' if touch_ready else 'FAIL'} high_resp_fail={hr_fail}", 1)

    # CaihongPogo
    pg = [p for p in pnp if p["id"].upper().startswith("ACPI\\CAIH0004")]
    add_check(sec, "CaihongPogo 服务/设备", svc.get("CaihongPogo") == "Running" and any(is_ok(p) for p in pg),
              f"svc={svc.get('CaihongPogo', 'MISSING')} dev={pnp_brief(pg)}", 2)
    pg_hid = [p for p in pnp if p["id"].upper().startswith("HID\\CAIH0004&COL")]
    pg_kbd = any(is_ok(p) and "COL01" in p["id"].upper() for p in pg_hid)
    pg_tp = any(is_ok(p) and "COL03" in p["id"].upper() for p in pg_hid)
    add_check(sec, "Pogo 键盘/触控板 HID", pg_kbd and pg_tp,
              f"COL01(键盘)={'OK' if pg_kbd else 'FAIL'} COL03(触控板)={'OK' if pg_tp else 'FAIL'}", 2)
    lp = log_entry(data, "caihong_pogo.log")
    pogo_txt = lp["text"]
    p_ready = "CaihongPogo: ready a=" in pogo_txt
    pvers = re.findall(r"CaihongPogo v(\d+\.\d+\.\d+\.\d+)", pogo_txt)
    covers = re.findall(r"cover (ATTACHED|DETACHED)", pogo_txt)
    add_check(sec, "CaihongPogo 日志 ready", p_ready,
              f"v{pvers[-1] if pvers else '-'} ready={'OK' if p_ready else 'FAIL'} cover={covers[-1] if covers else '-'}", 1)

    # ShengKeys
    sk = [p for p in pnp if p["id"].upper().startswith("ACPI\\CAIH0002")]
    add_check(sec, "ShengKeys 服务/设备", svc.get("ShengKeys") == "Running" and any(is_ok(p) for p in sk),
              f"svc={svc.get('ShengKeys', 'MISSING')} dev={pnp_brief(sk)}", 1)
    sk_hid = [p for p in pnp if p["id"].upper().startswith("HID\\CAIH0002&COL") and is_ok(p)]
    add_check(sec, "ShengKeys HID 集合", len(sk_hid) >= 4, f"OK集合数={len(sk_hid)}", 1)
    lk = log_entry(data, "winsheng_keys.log")
    keys_txt = lk["text"]
    kvers = re.findall(r"KeysStart v(\d+\.\d+\.\d+\.\d+): OK", keys_txt)
    keys_ok = bool(kvers)
    add_check(sec, "ShengKeys 日志 KeysStart OK", keys_ok, f"v{kvers[-1] if kvers else '-'} OK={'YES' if keys_ok else 'NO'}", 1)

    sec["summary"] = (f"Touch v{tvers[-1] if tvers else '-'} READY={'OK' if touch_ready else 'FAIL'} hr_fail={hr_fail}; "
                      f"Pogo v{pvers[-1] if pvers else '-'} kb/tp={'OK' if (pg_kbd and pg_tp) else 'FAIL'} cover={covers[-1] if covers else '-'}; "
                      f"Keys v{kvers[-1] if kvers else '-'} HID={len(sk_hid)}")
    return sec


def eval_iris(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("视频硬解 QcomIris")
    devs = [p for p in pnp if p["id"].upper().startswith(("ROOT\\QCOMIRIS", "ACPI\\CAIH000A"))]
    add_check(sec, "服务/设备", svc.get("QcomIris") == "Running" and any(is_ok(p) for p in devs),
              f"svc={svc.get('QcomIris', 'MISSING')} dev={pnp_brief(devs)}", 2)

    iris = data.get("iris") or {}
    fmap: dict[str, int] = {}
    for s in as_list(iris.get("files")):
        if isinstance(s, str) and "|" in s:
            p, sz = s.rsplit("|", 1)
            fmap[p.lower()] = int_safe(sz) or -1
    dll64 = fmap.get(r"c:\windows\system32\winqcomirismft.dll", -1) > 0
    dll32 = fmap.get(r"c:\windows\syswow64\winqcomirismft_x86.dll", -1) > 0
    fw = fmap.get(r"c:\windows\system32\drivers\qcomiris\vpu33_4v.mbn", -1) > 0
    add_check(sec, "MFT DLL 文件", dll64 and dll32,
              f"WinQcomIrisMft.dll(64)={'OK' if dll64 else 'MISSING'} WinQcomIrisMft_x86.dll(32)={'OK' if dll32 else 'MISSING'}", 1)

    dec_inproc = bool(iris.get("dec_inproc") or iris.get("dec_inproc_wow"))
    enc_inproc = bool(iris.get("enc_inproc") or iris.get("enc_inproc_wow"))
    add_check(sec, "MFT CLSID InprocServer32 注册", dec_inproc and enc_inproc,
              f"decoder={iris.get('dec_inproc')} encoder={iris.get('enc_inproc')} "
              f"wow64={iris.get('dec_inproc_wow')}/{iris.get('enc_inproc_wow')}", 2)
    dec_tr = bool(iris.get("dec_transforms") or iris.get("dec_transforms_wow"))
    enc_tr = bool(iris.get("enc_transforms") or iris.get("enc_transforms_wow"))
    add_check(sec, "MFT Transforms 枚举注册", dec_tr and enc_tr,
              f"decoder={dec_tr} encoder={enc_tr}", 1)

    li = log_entry(data, "winsheng_iris.log")
    text = li["text"]
    hfi_ok = bool(re.search(r"IRIS_HFI_INIT:\s*rc=0x0+\s+state=2\b", text))
    core_ok = bool(re.search(r"IRIS_CORE_INIT:\s*rc=0x0+\s+state=2\b", text))
    add_check(sec, "HFI state=2", hfi_ok,
              next((ln[:120] for ln in li["tail"] if "IRIS_HFI_INIT" in ln), "未找到 IRIS_HFI_INIT"), 2)
    add_check(sec, "CORE_INIT state=2", core_ok,
              next((ln[:120] for ln in li["tail"] if "IRIS_CORE_INIT" in ln), "未找到 IRIS_CORE_INIT"), 1)
    pas_ok = (fw and "IRIS_PAS: pas_auth_and_reset rc=0x00000000" in text
              and "IRIS_FW_LOAD: rc=0x00000000" in text)
    add_check(sec, "固件/PAS 认证", pas_ok,
              f"fw={'OK' if fw else 'MISSING'} pas_auth={'OK' if 'pas_auth_and_reset rc=0x00000000' in text else 'FAIL'} "
              f"fw_load={'OK' if 'IRIS_FW_LOAD: rc=0x00000000' in text else 'FAIL'}", 1)

    mft_state = "已注册" if (dec_inproc and enc_inproc and dec_tr and enc_tr) else "未完整注册"
    sec["summary"] = (f"HFI state=2={'OK' if hfi_ok else 'FAIL'} CORE state=2={'OK' if core_ok else 'FAIL'} "
                      f"FW/PAS={'OK' if pas_ok else 'FAIL'}; MFT文件={'OK' if (dll64 and dll32) else 'FAIL'} "
                      f"MFT注册={mft_state}")
    return sec


def eval_gpu(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("GPU 显示 Adreno750")
    devs = [p for p in pnp if p["id"].upper().startswith("ACPI\\QCOM0750")]
    add_check(sec, "服务/设备", svc.get("Adreno750") == "Running" and any(is_ok(p) for p in devs),
              f"svc={svc.get('Adreno750', 'MISSING')} dev={pnp_brief(devs)}", 2)

    vw = vw_h = v_refresh = v_status = v_err = v_drv = v_name = None
    for s in as_list(data.get("video")):
        if not isinstance(s, str):
            continue
        parts = s.split("|", 6)
        if len(parts) < 7:
            continue
        if "adreno" in parts[6].lower() or "qualcomm" in parts[6].lower():
            v_status, v_err = parts[0], parts[1]
            vw, vh = int_safe(parts[2]), int_safe(parts[3])
            v_refresh = float_safe(parts[4])
            v_drv, v_name = parts[5], parts[6]
            break
    if v_name is None and as_list(data.get("video")):
        s0 = str(as_list(data.get("video"))[0])
        parts = s0.split("|", 6)
        if len(parts) >= 7:
            v_status, v_err = parts[0], parts[1]
            vw, vh = int_safe(parts[2]), int_safe(parts[3])
            v_refresh = float_safe(parts[4])
            v_drv, v_name = parts[5], parts[6]

    video_ok = v_status == "OK"
    res_ok = video_ok and vw == 3000 and vh == 2120
    add_check(sec, "分辨率 3000x2120", res_ok,
              f"{vw}x{vh} status={v_status}/{v_err}" if video_ok else f"status={v_status}/{v_err} 无分辨率", 2)
    refresh_ok = video_ok and v_refresh is not None and v_refresh >= 120
    add_check(sec, "刷新率 >=120Hz", refresh_ok,
              f"{v_refresh:g}Hz" if v_refresh else "无刷新率", 1)
    drv_ok = bool(v_drv)
    add_check(sec, "驱动版本", drv_ok, f"{v_drv or '-'}", 1)

    adreno = data.get("adreno") or {}
    stages = [str(x) for x in as_list(adreno.get("stages")) if isinstance(x, str)]
    start_idx = 0
    for i, ln in enumerate(stages):
        if "[gate] entry GmuStageMax" in ln or "Adreno 750 WDDM" in ln:
            start_idx = i
    cycle = stages[start_idx:]
    cyc_text = "\n".join(cycle)

    s1 = "stage1 end" in cyc_text
    s2 = "stage2 end" in cyc_text or "SMMU identity OK" in cyc_text
    s3 = "stage3 end" in cyc_text or "GMU FW/CM3/HFI_INIT ready" in cyc_text
    s4 = "stage4 end" in cyc_text or "HFI/OOB/GX OK" in cyc_text
    s5 = "stage5 end" in cyc_text or "ZAP/SQE/AQE ready" in cyc_text or "Adreno 750 READY" in cyc_text
    fault = ("DCVS_VOTE FAILED" in cyc_text) or ("CM3_FAULT" in cyc_text)
    crash = log_entry(data, "adreno750_crash.log")

    def stage_detail(ok: bool, pass_marker: str, fail_hint: str) -> str:
        if ok:
            return pass_marker
        return fail_hint

    add_check(sec, "GMU Stage 1 时钟/CX_AXI", s1, stage_detail(s1, "stage1 end OK", "未完成/超时"), 1)
    add_check(sec, "GMU Stage 2 SMMU", s2, stage_detail(s2, "SMMU identity OK", "未完成"), 1)
    add_check(sec, "GMU Stage 3 GMU FW/CM3", s3, stage_detail(s3, "stage3 end OK", "未完成"), 1)
    add_check(sec, "GMU Stage 4 HFI/OOB/GX", s4,
              stage_detail(s4, "stage4 end OK",
                           "DCVS_VOTE FAILED/CM3_FAULT" if fault else ("stage4 begin 未见 end" if "stage4 begin" in cyc_text else "未到达")), 1)
    add_check(sec, "GMU Stage 5 ZAP/SQE/AQE", s5,
              stage_detail(s5, "stage5 end OK", "未到达（前序 Stage4 失败）" if (s4 is False and "stage4 begin" in cyc_text) else "未到达"), 1)
    gmu_ok = (not fault) and (not crash["exists"])
    add_check(sec, "无 GMU 故障/crash 日志", gmu_ok,
              f"fault={'DCVS_VOTE FAILED' if fault else '无'} crash={'存在' if crash['exists'] else '无'}", 1)

    stage_bits = [("1", s1), ("2", s2), ("3", s3), ("4", s4), ("5", s5)]
    prog = "".join(f"{n}✓" if ok else f"{n}✗" for n, ok in stage_bits)
    sec["summary"] = (f"视频={v_status or '-'}/{v_err or '-'} {vw or '-'}x{vh or '-'}@{v_refresh or '-'}Hz v{v_drv or '-'}; "
                      f"GMU[{prog}] ({sum(1 for _, ok in stage_bits if ok)}/5)"
                      + (" DCVS_VOTE FAILED" if fault else ""))
    return sec


def eval_cpu_perf(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("CPU 调频温控 SM8550Perf")
    devs = [p for p in pnp if p["id"].upper().startswith("ACPI\\CAIH0001")]
    add_check(sec, "服务/设备", svc.get("SM8550Perf") == "Running" and any(is_ok(p) for p in devs),
              f"svc={svc.get('SM8550Perf', 'MISSING')} dev={pnp_brief(devs)}", 2)

    lp = log_entry(data, "sm8550_perf.log")
    text = lp["text"]
    sample_re = re.compile(
        r"\[SM8550Perf\]\s+Tmax=(\d+)C\s+cool=(\d+)/(\d+)/(\d+)/(\d+)\s+.*?"
        r"D0=(\d+)MHz\((\d+)%\)\s+D1=(\d+)MHz\((\d+)%\)\s+D2=(\d+)MHz\((\d+)%\)\s+"
        r"D3=(\d+)MHz\((\d+)%\)\s+D4=(\d+)MHz\((\d+)%\)"
    )
    matches = list(sample_re.finditer(text))
    m = matches[-1] if matches else None
    tmax = int(m.group(1)) if m else None
    cools = [int(m.group(i)) for i in range(2, 6)] if m else []
    doms = [int(m.group(i)) for i in (6, 8, 10, 12, 14)] if m else []
    tmax_ok = tmax is not None and 0 <= tmax <= 120
    add_check(sec, "温度 Tmax", tmax_ok, f"Tmax={tmax}C" if tmax is not None else "未找到 Tmax 采样行", 2)
    cool_ok = len(cools) == 4 and all(0 <= v <= 10 for v in cools)
    add_check(sec, "集群温控状态 cool", cool_ok,
              "cool=" + "/".join(str(v) for v in cools) if cools else "未找到 cool=", 2)
    dom_ok = len(doms) == 5 and all(v > 0 for v in doms)
    add_check(sec, "D0-D4 频率域", dom_ok,
              " ".join(f"D{i}={v}MHz" for i, v in enumerate(doms)) if doms else "未找到 D0-D4", 2)
    topo_ok = ("D1=A520(0-1)" in text and "D2=A720L(5-6)" in text and "D3=X4(7)" in text
               and "D4=A720H(2-4)" in text and "LUT=" in text)
    add_check(sec, "EPSS 拓扑/LUT", topo_ok, "D1 A520 / D2 A720L / D3 X4 / D4 A720H + LUT" if topo_ok else "拓扑/LUT 标记缺失", 1)

    ls = log_entry(data, "sm8550_sleep.log")
    sleep_ok = ls["exists"] and ("[S0ix] BOOT" in ls["text"] or "[S0ix] EXIT" in ls["text"])
    sleep_line = next((ln[:150] for ln in reversed(ls["tail"]) if "[S0ix]" in ln), "")
    add_check(sec, "睡眠快照 sm8550_sleep.log", sleep_ok, sleep_line or "缺失", 1)

    vers = re.findall(r"\[SM8550Perf\] v(\d+\.\d+\.\d+\.\d+)", text)
    sec["summary"] = (f"v{vers[-1] if vers else '-'} Tmax={tmax}C cool={'/'.join(str(v) for v in cools) if cools else '-'} "
                      f"D=[{'/'.join(str(v) for v in doms) if doms else '-'}]MHz sleep={'OK' if sleep_ok else 'FAIL'}")
    return sec


def eval_camera_static(data: dict[str, Any], pnp: list[dict[str, str]], svc: dict[str, str]) -> dict[str, Any]:
    sec = new_section("相机（仅静态，不打开流）")
    devs = [p for p in pnp if p["id"].upper().startswith(("ROOT\\QCOMCAMERA", "ACPI\\CAIH0009"))]
    add_check(sec, "服务/设备", svc.get("QcomCamera") == "Running" and any(is_ok(p) for p in devs),
              f"svc={svc.get('QcomCamera', 'MISSING')} dev={pnp_brief(devs)}", 2)

    lc = log_entry(data, "caihong_cam.log")
    text = lc["text"]
    rear = bool(re.search(r"REAR_SC1320CS.*probed=1", text))
    front = bool(re.search(r"FRONT_SC820CS.*probed=1", text))
    add_check(sec, "前后摄 probe（仅静态日志）", rear and front,
              f"后摄SC1320CS={'probed' if rear else 'FAIL'} 前摄SC820CS={'probed' if front else 'FAIL'}", 2)
    filters = "AVSTREAM_FILTERS" in text and "REGISTERED" in text
    add_check(sec, "AVStream 滤镜注册", filters, "REGISTERED" if filters else "未找到 AVSTREAM_FILTERS REGISTERED", 1)
    idle_line = next((ln[:140] for ln in reversed(lc["tail"]) if "CAM_IDLE_STATE" in ln), "")
    ls = log_entry(data, "caihong_cam_stream.log")
    stream_last = ls["tail"][-1][:120] if ls["tail"] else "无"
    add_check(sec, "静态 IDLE 状态（未开流）", bool(idle_line), idle_line or "未找到 CAM_IDLE_STATE", 1)

    sec["summary"] = (f"后摄={'probed' if rear else 'FAIL'} 前摄={'probed' if front else 'FAIL'} "
                      f"AVStream={'REGISTERED' if filters else 'FAIL'}; 仅查静态日志未开流; 历史stream尾: {stream_last[:60]}")
    return sec


# --------------------------------------------------------------------------
# Main flow / rendering
# --------------------------------------------------------------------------
def collect_live(ip: str) -> dict[str, Any]:
    raw = tablet_post(ip, PROBE_PS, timeout=REQUEST_TIMEOUT)
    m = LIVE_MARKER_RE.search(raw)
    if not m:
        snippet = raw.strip().replace("\r", " ").replace("\n", " | ")[:600]
        raise RuntimeError(f"平板返回无法解析: {snippet}")
    data = json.loads(base64.b64decode(m.group(1)).decode("utf-8"))
    if not isinstance(data, dict):
        raise RuntimeError("平板返回 JSON 结构异常")
    return data


def cell_width(s: str) -> int:
    return sum(2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1 for ch in s)


def pad_cell(s: str, width: int) -> str:
    return s + " " * max(0, width - cell_width(s))


def clip_cell(s: str, width: int) -> str:
    if cell_width(s) <= width:
        return s
    out = ""
    w = 0
    for ch in s:
        cw = 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
        if w + cw > width - 1:
            break
        out += ch
        w += cw
    return out + "…"


def run_test(ip: str, verbose: bool = False) -> int:
    t0 = time.time()
    try:
        data = collect_live(ip)
    except Exception as e:
        print(f"[ERROR] 采集实机数据失败 @ {ip}:{TABLET_PORT}: {e}", file=sys.stderr)
        return 1
    elapsed = time.time() - t0

    pnp = parse_pnp(data.get("pnp"))
    svc: dict[str, str] = {}
    for s in as_list(data.get("services")):
        if isinstance(s, str) and "=" in s:
            k, v = s.split("=", 1)
            svc[k] = v

    sections = [
        eval_audio(data, pnp, svc),
        eval_battery(data, pnp, svc),
        eval_sensors(data, pnp, svc),
        eval_bt_wifi(data, pnp, svc),
        eval_touch_keys(data, pnp, svc),
        eval_iris(data, pnp, svc),
        eval_gpu(data, pnp, svc),
        eval_cpu_perf(data, pnp, svc),
        eval_camera_static(data, pnp, svc),
    ]

    ts = str(data.get("ts") or time.strftime("%Y-%m-%d %H:%M:%S"))
    computer = str(data.get("computer") or "-")
    print(f"\n=== WoA 实机全功能验收 @ {ip}:{TABLET_PORT} ({ts}) ===")
    print(f"设备: {computer} | 采集耗时 {elapsed:.2f}s | 相机: 仅静态查询未开流 | 音频: 测试后已恢复原值")
    print("\n=== 评分汇总 ===")
    headers = ["子系统", "得分", "状态", "关键结果"]
    widths = [26, 8, 8, 112]
    print("  ".join(pad_cell(clip_cell(h, w), w) for h, w in zip(headers, widths)).rstrip())
    print("  ".join("-" * w for w in widths))

    total_earned = 0
    total_weight = 0
    failures: list[str] = []
    for sec in sections:
        earned, total = sec_totals(sec)
        total_earned += earned
        total_weight += total
        pct = (100.0 * earned / total) if total else 0.0
        status = "PASS" if earned == total else ("PARTIAL" if earned > 0 else "FAIL")
        print("  ".join([
            pad_cell(clip_cell(sec["title"], widths[0]), widths[0]),
            pad_cell(f"{earned}/{total}", widths[1]),
            pad_cell(status, widths[2]),
            clip_cell(sec["summary"], widths[3]),
        ]).rstrip())
        for c in sec["checks"]:
            if not c["ok"]:
                failures.append(f"[{sec['title']}] {c['name']}: {c['detail']}")
        if verbose:
            print(f"    -- {sec['title']} 明细 --")
            for c in sec["checks"]:
                print(f"    {'✓' if c['ok'] else '✗'} ({c['weight']}分) {c['name']}: {c['detail']}")

    total_pct = (100.0 * total_earned / total_weight) if total_weight else 0.0
    if total_pct >= 90:
        grade = "优秀"
    elif total_pct >= 75:
        grade = "良好"
    elif total_pct >= 60:
        grade = "部分通过"
    else:
        grade = "未通过"
    print(f"\n总分: {total_earned}/{total_weight} ({total_pct:.1f}%) -> {grade}")
    if failures:
        print("\n未通过项:")
        for f in failures:
            print("  - " + f)
    else:
        print("\n未通过项: 无")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="OnePlus Pad Pro WoA 实机全功能自动化验收（标准库、绕过系统代理）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="示例:\n"
        "  %(prog)s --ip 192.168.31.8\n"
        "  %(prog)s --ip 192.168.31.8 --verbose\n"
        "  %(prog)s            # 自动扫描 192.168.31.1..254:8765\n",
    )
    ap.add_argument("--ip", help="平板 IP（不指定时自动扫描 8765 端口）")
    ap.add_argument("--verbose", action="store_true", help="输出每个子系统全部检查项明细")
    args = ap.parse_args()
    ip = resolve_tablet(args.ip)
    return run_test(ip, verbose=args.verbose)


if __name__ == "__main__":
    raise SystemExit(main())