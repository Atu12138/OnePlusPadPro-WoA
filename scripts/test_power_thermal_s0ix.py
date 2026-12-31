#!/usr/bin/env python3
"""
test_power_thermal_s0ix.py - OnePlus Pad Pro (caihong / OPD2404) WoA
Power, Battery, Thermal, GPU Power-Management & S0ix Telemetry Verifier.

Read-only verifier talking to the tablet's 8765 HTTP PowerShell service
(POST http://<ip>:8765/run, header X-Tok: c41h0ng, forced ProxyHandler({})):
  1. Battery & charging telemetry:
       Win32_Battery + root\\WMI BatteryStatus / BatteryFullChargedCapacity /
       BatteryStaticData -> SOC, AC/charging/discharging, voltage (mV),
       charge/discharge rate (mW), remaining capacity/runtime, and flags for
       stuck-charging or abnormal idle drain (> 15 W).
  2. GPU power & thermal telemetry:
       C:\\Users\\Public\\adreno750.log (256 KiB ring-safe tail read) ->
       latest Tgpu (C), PoFx F0<->F2 transition counts, EnableRuntimeIfpc /
       IFPC GX collapse counts, EnableDpu10Mpo / MPO3 commit counts, latest
       devfreq OPP & MHz (231..903 MHz, legacy + v1.2.6.1 formats), and
       S0ix warm-wake count + health.
       C:\\Users\\Public\\winsheng_iris.log -> VPU 3.3 IRIS_CORE_DEINIT idle
       power-off verification (0 leaked power when idle).
  3. System stability & standby:
       powercfg /a (Modern Standby / S0 Low Power Idle), System event log
       since boot (WHEA, BugCheck, Display TDR, Kernel-Power), minidumps, and
       a human-readable scorecard table.

Usage:
  python3 scripts/test_power_thermal_s0ix.py --self-test
  python3 scripts/test_power_thermal_s0ix.py --ip 192.168.31.8
  python3 scripts/test_power_thermal_s0ix.py --ip 192.168.31.8 --verbose
  python3 scripts/test_power_thermal_s0ix.py            # default IP, then scan

Safety:
  * Strictly read-only: WMI queries, file tail reads, powercfg /a, event log.
  * Never restarts, writes files/registry, deploys drivers, or touches hardware.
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
ENDPOINT_PATH = "/run"
DEFAULT_IP = "192.168.31.8"
SUBNET_PREFIX = "192.168.31."
SCAN_TIMEOUT = 0.35
REQUEST_TIMEOUT = 120
LOG_TAIL_BYTES = 262144
DRAIN_IDLE_LIMIT_MW = 15000
IDLE_CPU_LOAD_PCT = 25.0
PROBE_MARKER = "WQPWR_PROBE_OK"
RESULT_MARKER_RE = re.compile(r"__WQPWR_B64__([A-Za-z0-9+/=]+)__END__")

# SM8650 OPD2404 PERF_TBL15 OPP table (indices 0..11), 231..903 MHz.
OPP_MHZ = [231, 310, 366, 422, 500, 578, 629, 680, 720, 770, 834, 903]
OPP_MIN_MHZ = OPP_MHZ[0]
OPP_MAX_MHZ = OPP_MHZ[-1]
TGPD_TRIP_C = 95
DRIVER_PARAM_KEY = r"HKLM:\SYSTEM\CurrentControlSet\Services\Adreno750\Parameters"


# ---------------------------------------------------------------------------
# HTTP helpers (force ProxyHandler({}))
# ---------------------------------------------------------------------------
def _opener() -> urllib.request.OpenerDirector:
    return urllib.request.build_opener(urllib.request.ProxyHandler({}))


def tablet_post(ip: str, ps_script: str, path: str = ENDPOINT_PATH,
                timeout: float = REQUEST_TIMEOUT) -> str:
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


def probe_tablet(ip: str, timeout: float = 3.0) -> bool:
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
        print(f"[+] Tablet reachable at default IP {DEFAULT_IP}:{TABLET_PORT}", flush=True)
        return DEFAULT_IP
    print(f"[*] Default IP unreachable, scanning {SUBNET_PREFIX}1..254:{TABLET_PORT} ...", flush=True)
    found = scan_tablets()
    if not found:
        raise SystemExit(
            f"[ERROR] No tablet found on {SUBNET_PREFIX}1..254:{TABLET_PORT} (use --ip to specify)"
        )
    print(f"[+] Found tablet: {', '.join(found)}", flush=True)
    return found[0]


# ---------------------------------------------------------------------------
# Remote PowerShell collector (single round-trip, JSON + base64 marker)
# Strictly read-only: WMI, registry read, file tail reads, powercfg /a, events.
# ---------------------------------------------------------------------------
COLLECT_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME

  # ---- Boot time / uptime ----
  $boot = (Get-Date).AddHours(-2)
  try {
    $os = Get-CimInstance Win32_OperatingSystem -ErrorAction Stop
    if ($os.LastBootUpTime) { $boot = [datetime]$os.LastBootUpTime }
  } catch { }
  $out.boot_time = $boot.ToString('yyyy-MM-dd HH:mm:ss')
  $out.uptime_h = [math]::Round(((Get-Date) - $boot).TotalHours, 2)

  # ---- Battery telemetry ----
  $out.battery_win32 = @(Get-CimInstance Win32_Battery | ForEach-Object {
    "$($_.DeviceID)|$($_.Name)|$($_.BatteryStatus)|$($_.EstimatedChargeRemaining)|$($_.DesignVoltage)|$($_.EstimatedRunTime)|$($_.TimeToFullCharge)|$($_.Availability)"
  })
  function Get-BattStatusRow {
    $rows = @(Get-CimInstance -Namespace root\wmi -ClassName BatteryStatus | ForEach-Object {
      $inst = ''
      try { $inst = [string]$_.InstanceName } catch { }
      "InstanceName=$inst|PowerOnline=$($_.PowerOnline)|Charging=$($_.Charging)|Discharging=$($_.Discharging)|Voltage=$($_.Voltage)|ChargeRate=$($_.ChargeRate)|DischargeRate=$($_.DischargeRate)|RemainingCapacity=$($_.RemainingCapacity)|Critical=$($_.Critical)|Rate=$($_.Rate)"
    })
    return $rows
  }
  $out.battery_status = @(Get-BattStatusRow)
  $out.battery_full = @(Get-CimInstance -Namespace root\wmi -ClassName BatteryFullChargedCapacity | ForEach-Object {
    "FullChargedCapacity=$($_.FullChargedCapacity)|Active=$($_.Active)|InstanceName=$($_.InstanceName)"
  })
  $out.battery_static = @(Get-CimInstance -Namespace root\wmi -ClassName BatteryStaticData | ForEach-Object {
    "DesignedCapacity=$($_.DesignedCapacity)|DesignedVoltage=$($_.DesignedVoltage)|DeviceName=$($_.DeviceName)|Manufacturer=$($_.Manufacturer)|Chemistry=$($_.Chemistry)|SerialNumber=$($_.SerialNumber)"
  })
  $out.cpu_load = -1
  try {
    $cl = (Get-CimInstance Win32_Processor | Measure-Object -Property LoadPercentage -Average).Average
    if ($null -ne $cl) { $out.cpu_load = [math]::Round([double]$cl, 1) }
  } catch { }

  # Second battery sample ~1.5s later to catch stuck-charging (no SOC/charge delta).
  Start-Sleep -Milliseconds 1500
  $out.sample_gap_ms = 1500
  $out.battery_status2 = @(Get-BattStatusRow)
  $out.battery_win32_2 = @(Get-CimInstance Win32_Battery | ForEach-Object {
    "$($_.DeviceID)|$($_.EstimatedChargeRemaining)|$($_.BatteryStatus)"
  })

  # ---- Adreno750 registry parameters (current control set, read-only) ----
  $reg = [ordered]@{ EnableRuntimeIfpc = -1; EnableDpu10Mpo = -1 }
  foreach ($rn in @('EnableRuntimeIfpc', 'EnableDpu10Mpo')) {
    try {
      $item = Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Services\Adreno750\Parameters' -Name $rn -ErrorAction Stop
      $pv = $item.PSObject.Properties[$rn]
      if ($pv) { $reg[$rn] = [int]$pv.Value }
    } catch { }
  }
  $out.reg = $reg

  # ---- Shared-read tail reader (256 KiB ring-safe, drops partial first line) ----
  function Read-TailShared {
    param([string]$Path, [int]$MaxBytes)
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

  # ---- adreno750.log tail (256 KiB) ----
  $adPath = 'C:\Users\Public\adreno750.log'
  $ad = [ordered]@{ exists = 0; size = [int64]0; mtime = ''; text = '' }
  if (Test-Path -LiteralPath $adPath) {
    $ad.exists = 1
    try {
      $fi = Get-Item -LiteralPath $adPath -ErrorAction Stop
      $ad.size = [int64]$fi.Length
      $ad.mtime = $fi.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
    } catch { }
    $ad.text = Read-TailShared $adPath 262144
  }
  $out.adreno = $ad

  # ---- winsheng_iris.log tail (256 KiB; keep IRIS_/power lines) ----
  $irPath = 'C:\Users\Public\winsheng_iris.log'
  $ir = [ordered]@{ exists = 0; size = [int64]0; mtime = ''; text = '' }
  if (Test-Path -LiteralPath $irPath) {
    $ir.exists = 1
    try {
      $fi2 = Get-Item -LiteralPath $irPath -ErrorAction Stop
      $ir.size = [int64]$fi2.Length
      $ir.mtime = $fi2.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
    } catch { }
    $irRaw = Read-TailShared $irPath 262144
    $irl = @($irRaw -split "`r?`n" | Where-Object { $_ -and ($_ -match 'IRIS_|deinit|idle|power|FAIL|ERR') } | Select-Object -Last 500 | ForEach-Object {
      $s = $_.TrimEnd()
      if ($s.Length -gt 240) { $s = $s.Substring(0, 240) }
      $s
    })
    $ir.text = ($irl -join "`n")
  }
  $out.iris = $ir

  # ---- powercfg /a ----
  $out.powercfg_a = @()
  try {
    $pcfg = Join-Path $env:SystemRoot 'System32\powercfg.exe'
    $out.powercfg_a = @((& $pcfg /a 2>&1) | ForEach-Object { ([string]$_).TrimEnd() })
  } catch { }

  # ---- System event log since boot ----
  function BriefEvt([string]$s) {
    if ($null -eq $s) { return '' }
    $x = ($s -replace "\s+", ' ').Trim()
    if ($x.Length -gt 160) { $x = $x.Substring(0, 160) }
    return $x
  }

  $whea = @()
  try {
    $whea = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-WHEA-Logger'; StartTime = $boot } -MaxEvents 20 -ErrorAction SilentlyContinue)
  } catch { }
  $out.whea = @($whea | ForEach-Object {
    "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$($_.ProviderName)|$(BriefEvt ([string]$_.Message))"
  })

  $bugEvents = @()
  try {
    $bugEvents += @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-WER-SystemErrorReporting'; StartTime = $boot } -MaxEvents 20 -ErrorAction SilentlyContinue | Where-Object { $_.Id -eq 1001 -or $_.Id -eq 1018 })
  } catch { }
  try {
    $bugEvents += @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'BugCheck'; StartTime = $boot } -MaxEvents 20 -ErrorAction SilentlyContinue | Where-Object { $_.Id -eq 1001 })
  } catch { }
  $bugSeen = @{}
  $bugOut = @()
  foreach ($ev in $bugEvents) {
    $k = "$($ev.TimeCreated.Ticks)|$($ev.Id)|$($ev.ProviderName)"
    if (-not $bugSeen.ContainsKey($k)) {
      $bugSeen[$k] = 1
      $bugOut += "$($ev.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($ev.Id)|$($ev.ProviderName)|$(BriefEvt ([string]$ev.Message))"
    }
  }
  $out.bugcheck = @($bugOut)

  $tdr = @()
  try {
    $tdr = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; Id = 4101; StartTime = $boot } -MaxEvents 20 -ErrorAction SilentlyContinue)
  } catch { }
  $out.tdr = @($tdr | ForEach-Object {
    "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$($_.ProviderName)|$(BriefEvt ([string]$_.Message))"
  })

  $kp = @()
  try {
    $kp = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Kernel-Power'; StartTime = $boot } -MaxEvents 40 -ErrorAction SilentlyContinue)
  } catch { }
  $out.kernel_power = @($kp | ForEach-Object {
    "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$(BriefEvt ([string]$_.Message))"
  })
  $out.kernel_power_count = @($kp).Count

  $md = @()
  try {
    $md = @(Get-ChildItem -LiteralPath 'C:\Windows\Minidump' -Filter '*.dmp' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $boot } | ForEach-Object {
      "$($_.Name)|$($_.Length)|$($_.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))"
    })
  } catch { }
  $out.minidumps_since_boot = @($md)

  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__WQPWR_B64__' + $b64 + '__END__')
}
'''


# ---------------------------------------------------------------------------
# Generic parsing helpers
# ---------------------------------------------------------------------------
def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    return [v]


def int_safe(v: Any) -> int | None:
    if v is None or isinstance(v, bool):
        return None
    try:
        s = str(v).strip()
        if s == "":
            return None
        return int(s)
    except (TypeError, ValueError):
        try:
            return int(float(str(v).strip()))
        except (TypeError, ValueError):
            return None


def float_safe(v: Any) -> float | None:
    if v is None or isinstance(v, bool):
        return None
    try:
        s = str(v).strip()
        if s == "":
            return None
        return float(s)
    except (TypeError, ValueError):
        return None


def parse_bool(v: Any) -> bool | None:
    if isinstance(v, bool):
        return v
    if v is None:
        return None
    s = str(v).strip().lower()
    if s in ("true", "1", "yes", "on"):
        return True
    if s in ("false", "0", "no", "off"):
        return False
    return None


def parse_kv(raw: Any) -> dict[str, str]:
    """Parse one or more 'k=v|k=v' rows; first non-empty occurrence wins."""
    d: dict[str, str] = {}
    for row in as_list(raw):
        if not isinstance(row, str):
            continue
        for part in row.split("|"):
            if "=" in part:
                k, v = part.split("=", 1)
                k = k.strip()
                if k and k not in d:
                    d[k] = v.strip()
    return d


def parse_kv_rows(raw: Any) -> list[dict[str, str]]:
    out: list[dict[str, str]] = []
    for row in as_list(raw):
        if not isinstance(row, str) or "=" not in row:
            continue
        d: dict[str, str] = {}
        for part in row.split("|"):
            if "=" in part:
                k, v = part.split("=", 1)
                d[k.strip()] = v.strip()
        if d:
            out.append(d)
    return out


def log_lines(text: Any) -> list[str]:
    if isinstance(text, (list, tuple)):
        raw = "\n".join(str(x) for x in text)
    else:
        raw = str(text or "")
    raw = raw.replace("\r\n", "\n").replace("\r", "\n")
    return [ln.rstrip() for ln in raw.split("\n") if ln.strip()]


def decode_log_bytes(buf: bytes, truncated: bool = False) -> str:
    """Reference decoder matching the remote Read-TailShared helper."""
    if len(buf) >= 2 and ((buf[0] == 0xFF and buf[1] == 0xFE) or (buf[0] != 0 and buf[1] == 0)):
        text = buf.decode("utf-16-le", errors="replace")
    else:
        text = buf.decode("utf-8", errors="replace")
    if truncated:
        idx = text.find("\n")
        text = text[idx + 1:] if idx >= 0 else ""
    return text


def ring_tail_bytes(data: bytes, limit: int = LOG_TAIL_BYTES) -> tuple[str, bool]:
    """Reference 256 KiB ring tail: drop partial first line if truncated."""
    truncated = len(data) > limit
    chunk = data[-limit:] if truncated else data
    return decode_log_bytes(chunk, truncated=truncated), truncated


# ---------------------------------------------------------------------------
# Battery telemetry parser / evaluator
# ---------------------------------------------------------------------------
WIN32_BATT_STATUS = {
    1: "Other", 2: "Unknown", 3: "FullyCharged", 4: "Low", 5: "Critical",
    6: "Charging", 7: "ChargingHigh", 8: "ChargingLow", 9: "ChargingCritical",
    10: "Undefined", 11: "PartiallyCharged",
}


def parse_battery(data: dict[str, Any]) -> dict[str, Any]:
    win32_rows: list[dict[str, str]] = []
    for row in as_list(data.get("battery_win32")):
        if not isinstance(row, str) or not row.strip():
            continue
        parts = row.split("|", 7)
        while len(parts) < 8:
            parts.append("")
        win32_rows.append({
            "device_id": parts[0], "name": parts[1], "status": parts[2],
            "pct": parts[3], "design_voltage": parts[4], "est_runtime": parts[5],
            "time_to_full": parts[6], "availability": parts[7],
        })
    w = win32_rows[0] if win32_rows else {}
    st_rows = parse_kv_rows(data.get("battery_status"))
    st2_rows = parse_kv_rows(data.get("battery_status2"))
    st = st_rows[0] if st_rows else {}
    st2 = st2_rows[0] if st2_rows else {}
    full = parse_kv(data.get("battery_full"))
    static = parse_kv(data.get("battery_static"))

    pct = int_safe(w.get("pct"))
    pct2 = None
    for row in as_list(data.get("battery_win32_2")):
        parts = str(row).split("|")
        if len(parts) >= 2:
            pct2 = int_safe(parts[1])
            break

    ac_online = parse_bool(st.get("PowerOnline"))
    charging = parse_bool(st.get("Charging"))
    discharging = parse_bool(st.get("Discharging"))
    critical = parse_bool(st.get("Critical"))
    voltage_mv = int_safe(st.get("Voltage"))
    if voltage_mv is None:
        voltage_mv = int_safe(w.get("design_voltage"))
    charge_rate_mw = int_safe(st.get("ChargeRate"))
    discharge_rate_mw = int_safe(st.get("DischargeRate"))
    rate_mw = int_safe(st.get("Rate"))
    remaining_mwh = int_safe(st.get("RemainingCapacity"))
    remaining_mwh2 = int_safe(st2.get("RemainingCapacity"))
    full_mwh = int_safe(full.get("FullChargedCapacity"))
    design_mwh = int_safe(static.get("DesignedCapacity"))
    design_voltage_mv = int_safe(static.get("DesignedVoltage")) or int_safe(w.get("design_voltage"))
    win32_status = int_safe(w.get("status"))
    est_runtime_win32 = int_safe(w.get("est_runtime"))
    time_to_full = int_safe(w.get("time_to_full"))

    if pct is None and remaining_mwh is not None and full_mwh and full_mwh > 0:
        pct = int(round(100.0 * remaining_mwh / full_mwh))
    if remaining_mwh is None and pct is not None and full_mwh and full_mwh > 0:
        remaining_mwh = int(round(full_mwh * pct / 100.0))
    if pct2 is None and remaining_mwh2 is not None and full_mwh and full_mwh > 0:
        pct2 = int(round(100.0 * remaining_mwh2 / full_mwh))

    health_pct = None
    if full_mwh and design_mwh and design_mwh > 0:
        health_pct = 100.0 * full_mwh / design_mwh

    # Estimated remaining runtime (minutes) when discharging.
    runtime_min: float | None = None
    if discharging and remaining_mwh and discharge_rate_mw and discharge_rate_mw > 0:
        runtime_min = (remaining_mwh / float(discharge_rate_mw)) * 60.0
    elif est_runtime_win32 is not None and 0 < est_runtime_win32 < 10000:
        runtime_min = float(est_runtime_win32)

    sample_gap_s = (float_safe(data.get("sample_gap_ms")) or 1500.0) / 1000.0
    d_remaining = None
    if remaining_mwh is not None and remaining_mwh2 is not None:
        d_remaining = remaining_mwh2 - remaining_mwh
    d_pct = None
    if pct is not None and pct2 is not None:
        d_pct = pct2 - pct

    cpu_load = float_safe(data.get("cpu_load"))
    if cpu_load is not None and cpu_load < 0:
        cpu_load = None

    # ---- Stuck-charging detection ----
    stuck_charging = False
    stuck_reason = ""
    charging_ok = False
    ac_not_charging = False
    if ac_online and charging:
        if pct is not None and pct >= 98:
            stuck_charging = False
            stuck_reason = f"AC on, charging flag set, SOC={pct}% (near full)"
        else:
            rate_ok = charge_rate_mw is not None and charge_rate_mw > 0
            cap_rising = d_remaining is not None and d_remaining > 0
            pct_rising = d_pct is not None and d_pct > 0
            if rate_ok or cap_rising or pct_rising:
                charging_ok = True
                stuck_reason = (
                    f"AC=on Charging=True SOC={pct}% ChargeRate={charge_rate_mw}mW "
                    f"dRemaining={d_remaining}mWh dSOC={d_pct}% over {sample_gap_s:.1f}s"
                )
            else:
                stuck_charging = True
                stuck_reason = (
                    f"stuck-charging suspect: AC=on Charging=True SOC={pct}% (<98%) "
                    f"ChargeRate={charge_rate_mw}mW DischargeRate={discharge_rate_mw}mW "
                    f"dRemaining={d_remaining}mWh dSOC={d_pct}% over {sample_gap_s:.1f}s"
                )
    elif ac_online and not charging and not discharging:
        if pct is not None and pct < 95:
            ac_not_charging = True
            stuck_reason = f"AC=on but Charging=False/Discharging=False at SOC={pct}% (charge limit or stall)"
        elif pct is not None:
            stuck_reason = f"AC=on, fully charged / not charging (SOC={pct}%)"
    elif ac_online is False:
        stuck_reason = "AC offline (not charging state)"

    # ---- Abnormal drain detection (> 15 W) ----
    abnormal_drain = False
    idle_drain = False
    high_load_drain = False
    drain_detail = "discharge rate unavailable"
    if discharging:
        drain_mw = abs(discharge_rate_mw) if discharge_rate_mw is not None else None
        if drain_mw is None and rate_mw is not None:
            drain_mw = abs(rate_mw)
        if drain_mw is None:
            drain_detail = "discharging but DischargeRate/Rate missing"
        elif drain_mw > DRAIN_IDLE_LIMIT_MW:
            abnormal_drain = True
            if cpu_load is not None and cpu_load <= IDLE_CPU_LOAD_PCT:
                idle_drain = True
                drain_detail = (
                    f"abnormal idle drain: {drain_mw}mW > {DRAIN_IDLE_LIMIT_MW}mW "
                    f"at CPU load {cpu_load:.1f}% (<= {IDLE_CPU_LOAD_PCT:.0f}%)"
                )
            elif cpu_load is not None:
                high_load_drain = True
                drain_detail = (
                    f"high-load drain: {drain_mw}mW > {DRAIN_IDLE_LIMIT_MW}mW "
                    f"with CPU load {cpu_load:.1f}% (not idle)"
                )
            else:
                drain_detail = (
                    f"drain {drain_mw}mW > {DRAIN_IDLE_LIMIT_MW}mW "
                    f"(CPU load unknown; verify idle state)"
                )
        else:
            drain_detail = f"discharge {drain_mw}mW <= {DRAIN_IDLE_LIMIT_MW}mW"
    else:
        drain_detail = "not discharging (AC online/charging or idle)"

    coherent = True
    incoherent_reason = ""
    if charging is True and discharging is True:
        coherent = False
        incoherent_reason = "Charging=True and Discharging=True simultaneously"
    elif charging is True and ac_online is False:
        coherent = False
        incoherent_reason = "Charging=True while PowerOnline=False"
    elif discharging is True and ac_online is True:
        coherent = False
        incoherent_reason = "Discharging=True while PowerOnline=True"

    return {
        "win32": w, "win32_count": len(win32_rows), "win32_status": win32_status,
        "win32_status_text": WIN32_BATT_STATUS.get(win32_status, "-") if win32_status is not None else "-",
        "status_field": st, "status2_field": st2,
        "pct": pct, "pct2": pct2, "d_pct": d_pct,
        "ac_online": ac_online, "charging": charging, "discharging": discharging,
        "critical": critical, "coherent": coherent, "incoherent_reason": incoherent_reason,
        "voltage_mv": voltage_mv, "design_voltage_mv": design_voltage_mv,
        "charge_rate_mw": charge_rate_mw, "discharge_rate_mw": discharge_rate_mw, "rate_mw": rate_mw,
        "remaining_mwh": remaining_mwh, "remaining_mwh2": remaining_mwh2, "d_remaining_mwh": d_remaining,
        "full_mwh": full_mwh, "design_mwh": design_mwh, "health_pct": health_pct,
        "runtime_min": runtime_min, "est_runtime_win32": est_runtime_win32,
        "time_to_full": time_to_full, "sample_gap_s": sample_gap_s, "cpu_load": cpu_load,
        "stuck_charging": stuck_charging, "charging_ok": charging_ok,
        "ac_not_charging": ac_not_charging, "stuck_reason": stuck_reason,
        "abnormal_drain": abnormal_drain, "idle_drain": idle_drain,
        "high_load_drain": high_load_drain, "drain_detail": drain_detail,
        "static": static, "full": full,
    }


def eval_battery(data: dict[str, Any], b: dict[str, Any], rows: list[dict[str, Any]]) -> None:
    cat = "Battery & Charging"
    present_ok = bool(b["win32"] or b["status_field"] or b["full"])
    soc_ok = b["pct"] is not None and 0 <= b["pct"] <= 100
    volt_ok = b["voltage_mv"] is not None and 2000 <= b["voltage_mv"] <= 12000
    if not present_ok:
        add_row(rows, cat, "battery_present", "FAIL", "no Win32_Battery / root\\wmi Battery* data")
    else:
        st = "PASS" if soc_ok and volt_ok else "FAIL"
        add_row(
            rows, cat, "battery_present", st,
            f"Win32_Battery x{b['win32_count']} status={b['win32_status_text']} "
            f"SOC={b['pct']}% V={b['voltage_mv']}mV designV={b['design_voltage_mv']}mV",
        )

    if b["ac_online"] is None and b["charging"] is None and b["discharging"] is None:
        add_row(rows, cat, "battery_state", "FAIL", "root\\wmi BatteryStatus flags missing")
    else:
        st = "PASS" if b["coherent"] else "WARN"
        detail = (
            f"AC={'on' if b['ac_online'] else 'off' if b['ac_online'] is False else '?'} "
            f"charging={b['charging']} discharging={b['discharging']} "
            f"critical={b['critical']} rawStatus={b['status_field'].get('PowerOnline', '-')}/"
            f"{b['status_field'].get('Charging', '-')}/{b['status_field'].get('Discharging', '-')}"
        )
        if b["incoherent_reason"]:
            detail += f" [{b['incoherent_reason']}]"
        add_row(rows, cat, "battery_state", st, detail)

    rate_known = b["charge_rate_mw"] is not None or b["discharge_rate_mw"] is not None or b["rate_mw"] is not None
    if not present_ok or not rate_known:
        add_row(rows, cat, "battery_power", "WARN" if present_ok else "FAIL",
                "charge/discharge rate (mW) unavailable in root\\wmi BatteryStatus")
    else:
        net_mw = 0
        if b["charging"] and b["charge_rate_mw"] is not None:
            net_mw = b["charge_rate_mw"]
        elif b["discharging"] and b["discharge_rate_mw"] is not None:
            net_mw = -abs(b["discharge_rate_mw"])
        add_row(
            rows, cat, "battery_power", "PASS",
            f"charge={b['charge_rate_mw']}mW discharge={b['discharge_rate_mw']}mW "
            f"rate={b['rate_mw']}mW net={net_mw}mW ({net_mw / 1000.0:+.2f}W)",
        )

    if b["full_mwh"] or b["design_mwh"] or b["remaining_mwh"] is not None:
        cap_st = "PASS" if (b["full_mwh"] and b["full_mwh"] > 0) else "WARN"
        health = f"{b['health_pct']:.1f}%" if b["health_pct"] is not None else "-"
        runtime = f"{b['runtime_min']:.0f}min" if b["runtime_min"] is not None else "-"
        detail = (
            f"remaining={b['remaining_mwh']}mWh full={b['full_mwh']}mWh "
            f"design={b['design_mwh']}mWh health={health} estRuntime={runtime}"
        )
        if b["time_to_full"] is not None:
            detail += f" timeToFull={b['time_to_full']}min"
        add_row(rows, cat, "battery_capacity", cap_st, detail)
    else:
        add_row(rows, cat, "battery_capacity", "WARN", "capacity fields missing")

    if not present_ok:
        add_row(rows, cat, "stuck_charging", "WARN", "battery telemetry missing")
    elif b["stuck_charging"]:
        add_row(rows, cat, "stuck_charging", "FAIL", b["stuck_reason"])
    elif b["ac_not_charging"]:
        add_row(rows, cat, "stuck_charging", "WARN", b["stuck_reason"])
    else:
        add_row(rows, cat, "stuck_charging", "PASS", b["stuck_reason"] or "not in charging state")

    if not present_ok:
        add_row(rows, cat, "idle_drain", "WARN", "battery telemetry missing")
    elif b["idle_drain"]:
        add_row(rows, cat, "idle_drain", "FAIL", b["drain_detail"])
    elif b["abnormal_drain"]:
        add_row(rows, cat, "idle_drain", "WARN", b["drain_detail"])
    elif b["discharging"] and b["discharge_rate_mw"] is None and b["rate_mw"] is None:
        add_row(rows, cat, "idle_drain", "WARN", b["drain_detail"])
    else:
        add_row(rows, cat, "idle_drain", "PASS", b["drain_detail"])


# ---------------------------------------------------------------------------
# adreno750.log parser
# ---------------------------------------------------------------------------
RE_DRIVER_VERSION = re.compile(r"Adreno 750 WDDM\s+[\d.]+\s+KMD\s+v(\d+\.\d+\.\d+\.\d+)")
RE_TGPU = re.compile(r"Tgpu=(-?\d+)C")

# Legacy (pre-v1.2.6) format from test_end_to_end_woa.py:
#   hw: devfreq simple_ondemand busy=15% Tgpu=41C cool=0 -> opp=11 (903MHz)
RE_DEVFREQ_LEGACY = re.compile(
    r"devfreq\s+simple_ondemand\b.*?\bbusy=(\d+)%.*?\bTgpu=(-?\d+)C\b.*?\bcool=(\d+)\b"
    r".*?->\s*opp=(\d+)\s*\((\d+)\s*MHz\)",
    re.IGNORECASE,
)
# v1.2.6.0 / v1.2.6.1 format (hw.c HwDcvsLogOppLocked):
#   hw: devfreq ondemand opp 1(310MHz)->11(903MHz) busy=72% sub=5/50ms Tgpu=47C cool=0 votes=33
RE_DEVFREQ_NEW = re.compile(
    r"devfreq\s+([A-Za-z0-9_]+)\s+opp\s+(\d+)\((\d+)MHz\)->(\d+)\((\d+)MHz\)"
    r"\s+busy=(\d+)%\s+sub=(\d+)/(\d+)ms\s+Tgpu=(-?\d+)C\s+cool=(\d+)\s+votes=(\d+)",
    re.IGNORECASE,
)
# hw: thermal throttle Tgpu=52C cool=1 -> opp=10 (834MHz)
RE_THERMAL_THROTTLE = re.compile(
    r"thermal throttle\s+Tgpu=(-?\d+)C\s+cool=(\d+)\s+->\s+opp=(\d+)\s+\((\d+)MHz\)",
    re.IGNORECASE,
)
# hw: GPU inactive (612ms) -> 231MHz bw=1 Tgpu=45C cool=1 drops=1
RE_GPU_INACTIVE = re.compile(
    r"GPU inactive\s+\((\d+)ms\)\s+->\s+(\d+)MHz\s+bw=(\d+)\s+Tgpu=(-?\d+)C\s+cool=(\d+)\s+drops=(\d+)",
    re.IGNORECASE,
)
# hw: PoFx F2 -> GMU DCVS(gpu=1 bw=1 freq=231MHz ifpc=1 count=1)
RE_POFX = re.compile(
    r"PoFx\s+F(\d+)\s+->\s+GMU DCVS\(\s*gpu=(\d+)\s+bw=(\d+)\s+freq=(\d+)MHz"
    r"\s+ifpc=(\d+)\s+count=(\d+)\s*\)",
    re.IGNORECASE,
)
RE_POFX_FAIL = re.compile(r"PoFx F2 vote failed|F2 IRQ masked \+ SPI332 disabled", re.IGNORECASE)

RE_IFPC_REG_LOG = re.compile(r"EnableRuntimeIfpc=(\d+)")
RE_IFPC_FW = re.compile(r"\bifpc_fw=(\d+)", re.IGNORECASE)
RE_IFPC_RUNTIME_LOG = re.compile(r"\bruntime_ifpc=(\d+)", re.IGNORECASE)
RE_IFPC_ACCEPT_PAIR = re.compile(r"\bifpc=(\d+)\(accepted=(\d+)\)", re.IGNORECASE)
RE_IFPC_READY = re.compile(r"Adreno 750 READY\b.*?\bifpc=(\d+)", re.IGNORECASE)
RE_IFPC_COLLAPSE = re.compile(
    r"IFPC GX collapse count=(\d+)\s+\(\+(\d+)\)\s+hold=(\d+)\s+isrDefer=(-?\d+)\s+fenceErrClr=(-?\d+)",
    re.IGNORECASE,
)
RE_IFPC_SEND = re.compile(r"HFI FEATURE_IFPC send", re.IGNORECASE)
RE_IFPC_SKIPPED = re.compile(r"FEATURE_IFPC skipped", re.IGNORECASE)
RE_IFPC_DECLINED = re.compile(r"FEATURE_IFPC declined", re.IGNORECASE)
RE_IFPC_TEARDOWN = re.compile(r"IFPC teardown", re.IGNORECASE)
RE_IFPC_OOB_DEFER = re.compile(r"IFPC OOB_GPU release deferred", re.IGNORECASE)

RE_DPU10_VERIFIED = re.compile(r"DPU10 4-slice VERIFIED\b.*?\bd10Mpo=(\d+)", re.IGNORECASE)
RE_MPO_STATE = re.compile(
    r"MPO3 state active=(-?\d+)\s+commits=(\d+)\s+iflips=(\d+)\s+multi=(\d+)",
    re.IGNORECASE,
)
RE_MPO_HW_COMMIT = re.compile(r"MPO3 HW commit #(\d+)", re.IGNORECASE)
RE_MPO_ACCEPT = re.compile(r"CheckMPO3 ACCEPT multi-plane cnt=(\d+)", re.IGNORECASE)
RE_MPO_REJECT = re.compile(r"CheckMPO3 REJECT\b", re.IGNORECASE)

RE_S0IX_LP = re.compile(r"S0ix low-power:", re.IGNORECASE)
RE_S0IX_RESUME = re.compile(r"S0ix resume: GPU->F0", re.IGNORECASE)
RE_S0IX_WARM = re.compile(
    r"S0ix warm wake: DPU10 live \(intfEn=(\d+)/(\d+)\s+(\d+)x(\d+)\s+ctlAct=([0-9a-fA-F]+)\)",
    re.IGNORECASE,
)
RE_S0IX_COLD = re.compile(r"S0ix COLD WAKE:\s*DPU10 lost", re.IGNORECASE)
RE_S0IX_RECOVERY_OK = re.compile(r"S0ix DPU10 recovery OK\b", re.IGNORECASE)
RE_S0IX_FAIL = re.compile(
    r"S0ix .*(?:STILL LOST|recovery aborted|power_on FAILED|enable readback FAILED"
    r"|recovery post-check STILL LOST)",
    re.IGNORECASE,
)
RE_S0IX_SKIPPED = re.compile(r"S0ix .*recovery skipped|DPU10 recovery skipped", re.IGNORECASE)

RE_BAD_LOG = re.compile(
    r"\bTDR\b|timeout|watchdog|\bHANG\b|\bWHEA\b|\bBUGCHECK\b|\bABORT\b|\bcrash\b|\bfault\b"
    r"|vote failed|STILL LOST",
    re.IGNORECASE,
)


def parse_adreno_log(text: Any) -> dict[str, Any]:
    lines = log_lines(text)
    res: dict[str, Any] = {
        "lines": len(lines),
        "driver_version": None,
        "version_banner": None,
        "latest_tgpu_c": None,
        "latest_tgpu_source": None,
        "latest_cool": None,
        "devfreq_new_count": 0,
        "devfreq_legacy_count": 0,
        "devfreq_format": "none",
        "latest_devfreq": None,
        "devfreq_mhz_seen": [],
        "thermal_throttle_count": 0,
        "gpu_inactive_count": 0,
        "pofx": {
            "events": 0,
            "fstate_counts": {"0": 0, "1": 0, "2": 0},
            "transitions": {},
            "f0_to_f2": 0,
            "f2_to_f0": 0,
            "f0_to_f1": 0,
            "f1_to_f0": 0,
            "f1_to_f2": 0,
            "f2_to_f1": 0,
            "driver_transition_count": 0,
            "vote_failed_count": 0,
            "last_fstate": None,
            "last_freq_mhz": None,
            "last_ifpc": None,
            "last_count": None,
        },
        "ifpc": {
            "reg_log_value": None,
            "ifpc_fw_value": None,
            "runtime_log_value": None,
            "accepted_value": None,
            "ready_ifpc_value": None,
            "send_count": 0,
            "skipped_count": 0,
            "declined_count": 0,
            "teardown_count": 0,
            "oob_defer_count": 0,
            "collapse_events": 0,
            "collapse_count": 0,
            "collapse_delta_sum": 0,
            "collapse_hold": None,
            "isr_defer": None,
            "fence_err_clr": None,
            "last_collapse_line": "",
            "fw_accepted": None,
        },
        "mpo": {
            "d10mpo_log_value": None,
            "verified_count": 0,
            "state": None,
            "hw_commit_latest": None,
            "hw_commit_events": 0,
            "accept_count": 0,
            "accept_last_cnt": None,
            "reject_count": 0,
            "last_reject_line": "",
        },
        "s0ix": {
            "low_power_count": 0,
            "resume_count": 0,
            "warm_wake_count": 0,
            "cold_wake_count": 0,
            "recovery_ok_count": 0,
            "failure_count": 0,
            "skipped_count": 0,
            "last_warm": None,
            "last_failure_line": "",
            "state": None,
        },
        "bad_lines": [],
        "evidence": {
            "devfreq": [],
            "pofx": [],
            "ifpc": [],
            "mpo": [],
            "s0ix": [],
            "errors": [],
        },
    }
    latest_dev = res["latest_devfreq"]
    pofx = res["pofx"]
    ifpc = res["ifpc"]
    mpo = res["mpo"]
    s0ix = res["s0ix"]

    def add_ev(key: str, ln: str, keep: int = 10) -> None:
        arr = res["evidence"][key]
        arr.append(ln)
        if len(arr) > keep:
            del arr[:-keep]

    for ln in lines:
        src = None

        mv = RE_DRIVER_VERSION.search(ln)
        if mv:
            res["driver_version"] = mv.group(1)
            res["version_banner"] = ln[:160]

        m_leg = RE_DEVFREQ_LEGACY.search(ln)
        if m_leg:
            busy, tgpu, cool, opp, mhz = map(int, m_leg.groups())
            res["devfreq_legacy_count"] += 1
            latest_dev = {
                "format": "legacy", "tag": "simple_ondemand",
                "old_opp": opp, "old_mhz": mhz, "opp": opp, "mhz": mhz,
                "busy_pct": busy, "tgpu_c": tgpu, "cool": cool, "votes": None,
                "line": ln,
            }
            res["latest_devfreq"] = latest_dev
            res["latest_cool"] = cool
            src = "devfreq_legacy"
            add_ev("devfreq", ln, 8)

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
            tgpu = int(m_new.group(9))
            cool = int(m_new.group(10))
            votes = int(m_new.group(11))
            res["devfreq_new_count"] += 1
            latest_dev = {
                "format": "v1.2.6.1", "tag": tag,
                "old_opp": old_opp, "old_mhz": old_mhz,
                "opp": new_opp, "mhz": new_mhz, "busy_pct": busy,
                "sub_cnt": sub_cnt, "sub_ms": sub_ms,
                "tgpu_c": tgpu, "cool": cool, "votes": votes, "line": ln,
            }
            res["latest_devfreq"] = latest_dev
            res["latest_cool"] = cool
            src = "devfreq_v1.2.6.1"
            add_ev("devfreq", ln, 8)

        m_th = RE_THERMAL_THROTTLE.search(ln)
        if m_th:
            tgpu, cool, opp, mhz = map(int, m_th.groups())
            res["thermal_throttle_count"] += 1
            latest_dev = {
                "format": "thermal", "tag": "thermal_throttle", "opp": opp, "mhz": mhz,
                "old_opp": None, "old_mhz": None, "busy_pct": None,
                "tgpu_c": tgpu, "cool": cool, "votes": None, "line": ln,
            }
            res["latest_devfreq"] = latest_dev
            res["latest_cool"] = cool
            src = "thermal_throttle"
            add_ev("devfreq", ln, 8)

        m_in = RE_GPU_INACTIVE.search(ln)
        if m_in:
            idle_ms, mhz, bw, tgpu, cool, drops = map(int, m_in.groups())
            res["gpu_inactive_count"] += 1
            opp_idx = OPP_MHZ.index(mhz) if mhz in OPP_MHZ else 0
            latest_dev = {
                "format": "inactive", "tag": "gpu_inactive", "opp": opp_idx, "mhz": mhz,
                "old_opp": None, "old_mhz": None, "busy_pct": 0,
                "idle_ms": idle_ms, "bw": bw, "drops": drops,
                "tgpu_c": tgpu, "cool": cool, "votes": None, "line": ln,
            }
            res["latest_devfreq"] = latest_dev
            res["latest_cool"] = cool
            src = "gpu_inactive"
            add_ev("devfreq", ln, 8)

        m_pofx = RE_POFX.search(ln)
        if m_pofx:
            fstate = int(m_pofx.group(1))
            freq = int(m_pofx.group(4))
            ifpc_flag = int(m_pofx.group(5))
            count = int(m_pofx.group(6))
            pofx["events"] += 1
            pofx["fstate_counts"][str(fstate)] = pofx["fstate_counts"].get(str(fstate), 0) + 1
            prev = pofx["last_fstate"]
            if prev is not None and prev != fstate:
                key = f"F{prev}->F{fstate}"
                pofx["transitions"][key] = pofx["transitions"].get(key, 0) + 1
                if prev == 0 and fstate == 2:
                    pofx["f0_to_f2"] += 1
                elif prev == 2 and fstate == 0:
                    pofx["f2_to_f0"] += 1
                elif prev == 0 and fstate == 1:
                    pofx["f0_to_f1"] += 1
                elif prev == 1 and fstate == 0:
                    pofx["f1_to_f0"] += 1
                elif prev == 1 and fstate == 2:
                    pofx["f1_to_f2"] += 1
                elif prev == 2 and fstate == 1:
                    pofx["f2_to_f1"] += 1
            pofx["last_fstate"] = fstate
            pofx["last_freq_mhz"] = freq
            pofx["last_ifpc"] = ifpc_flag
            pofx["last_count"] = count
            pofx["driver_transition_count"] = max(pofx["driver_transition_count"], count)
            add_ev("pofx", ln, 10)

        if RE_POFX_FAIL.search(ln):
            pofx["vote_failed_count"] += 1
            add_ev("pofx", ln, 10)

        # ---- IFPC ----
        m_reg = RE_IFPC_REG_LOG.search(ln)
        if m_reg:
            ifpc["reg_log_value"] = int(m_reg.group(1))
        m_fw = RE_IFPC_FW.search(ln)
        if m_fw:
            ifpc["ifpc_fw_value"] = int(m_fw.group(1))
            add_ev("ifpc", ln, 10)
        m_rt = RE_IFPC_RUNTIME_LOG.search(ln)
        if m_rt:
            ifpc["runtime_log_value"] = int(m_rt.group(1))
            add_ev("ifpc", ln, 10)
        m_acc = RE_IFPC_ACCEPT_PAIR.search(ln)
        if m_acc:
            ifpc["accepted_value"] = int(m_acc.group(2))
            add_ev("ifpc", ln, 10)
        m_ready = RE_IFPC_READY.search(ln)
        if m_ready:
            ifpc["ready_ifpc_value"] = int(m_ready.group(1))
            add_ev("ifpc", ln, 10)
        if RE_IFPC_SEND.search(ln):
            ifpc["send_count"] += 1
            add_ev("ifpc", ln, 10)
        if RE_IFPC_SKIPPED.search(ln):
            ifpc["skipped_count"] += 1
            add_ev("ifpc", ln, 10)
        if RE_IFPC_DECLINED.search(ln):
            ifpc["declined_count"] += 1
            add_ev("ifpc", ln, 10)
        if RE_IFPC_TEARDOWN.search(ln):
            ifpc["teardown_count"] += 1
            add_ev("ifpc", ln, 10)
        if RE_IFPC_OOB_DEFER.search(ln):
            ifpc["oob_defer_count"] += 1
            add_ev("ifpc", ln, 10)
        m_col = RE_IFPC_COLLAPSE.search(ln)
        if m_col:
            count, delta, hold, isr_def, fence_clr = map(int, m_col.groups())
            ifpc["collapse_events"] += 1
            ifpc["collapse_count"] = max(ifpc["collapse_count"], count)
            ifpc["collapse_delta_sum"] += delta
            ifpc["collapse_hold"] = hold
            ifpc["isr_defer"] = isr_def
            ifpc["fence_err_clr"] = fence_clr
            ifpc["last_collapse_line"] = ln[:200]
            add_ev("ifpc", ln, 10)

        # ---- DPU10 MPO ----
        m_ver = RE_DPU10_VERIFIED.search(ln)
        if m_ver:
            mpo["d10mpo_log_value"] = int(m_ver.group(1))
            mpo["verified_count"] += 1
            add_ev("mpo", ln, 10)
        m_st = RE_MPO_STATE.search(ln)
        if m_st:
            active, commits, iflips, multi = map(int, m_st.groups())
            mpo["state"] = {
                "active": active, "commits": commits, "iflips": iflips, "multi": multi,
                "line": ln,
            }
            add_ev("mpo", ln, 10)
        m_hw = RE_MPO_HW_COMMIT.search(ln)
        if m_hw:
            num = int(m_hw.group(1))
            mpo["hw_commit_latest"] = num if mpo["hw_commit_latest"] is None else max(mpo["hw_commit_latest"], num)
            mpo["hw_commit_events"] += 1
            add_ev("mpo", ln, 10)
        m_ac = RE_MPO_ACCEPT.search(ln)
        if m_ac:
            mpo["accept_count"] += 1
            mpo["accept_last_cnt"] = int(m_ac.group(1))
            add_ev("mpo", ln, 10)
        if RE_MPO_REJECT.search(ln):
            mpo["reject_count"] += 1
            mpo["last_reject_line"] = ln[:200]
            add_ev("mpo", ln, 10)

        # ---- S0ix ----
        if RE_S0IX_LP.search(ln):
            s0ix["low_power_count"] += 1
            s0ix["state"] = "F2"
            add_ev("s0ix", ln, 12)
        if RE_S0IX_RESUME.search(ln):
            s0ix["resume_count"] += 1
            s0ix["state"] = "F0"
            add_ev("s0ix", ln, 12)
        m_warm = RE_S0IX_WARM.search(ln)
        if m_warm:
            s0ix["warm_wake_count"] += 1
            s0ix["last_warm"] = {
                "intf1_en": int(m_warm.group(1)),
                "intf2_en": int(m_warm.group(2)),
                "width": int(m_warm.group(3)),
                "height": int(m_warm.group(4)),
                "ctl_act": m_warm.group(5),
            }
            add_ev("s0ix", ln, 12)
        if RE_S0IX_COLD.search(ln):
            s0ix["cold_wake_count"] += 1
            add_ev("s0ix", ln, 12)
        if RE_S0IX_RECOVERY_OK.search(ln):
            s0ix["recovery_ok_count"] += 1
            add_ev("s0ix", ln, 12)
        if RE_S0IX_FAIL.search(ln):
            s0ix["failure_count"] += 1
            s0ix["last_failure_line"] = ln[:220]
            add_ev("s0ix", ln, 12)
        if RE_S0IX_SKIPPED.search(ln):
            s0ix["skipped_count"] += 1
            add_ev("s0ix", ln, 12)

        # ---- Generic Tgpu (latest wins) ----
        mt = RE_TGPU.search(ln)
        if mt:
            res["latest_tgpu_c"] = int(mt.group(1))
            res["latest_tgpu_source"] = src or ("pofx" if m_pofx else "other")

        # ---- Driver error lines ----
        if RE_BAD_LOG.search(ln):
            res["bad_lines"].append(ln[:220])
            add_ev("errors", ln[:220], 10)

    new_cnt = res["devfreq_new_count"]
    leg_cnt = res["devfreq_legacy_count"]
    if new_cnt and leg_cnt:
        res["devfreq_format"] = "mixed"
    elif new_cnt:
        res["devfreq_format"] = "v1.2.6.1"
    elif leg_cnt:
        res["devfreq_format"] = "legacy"
    else:
        res["devfreq_format"] = "none"
    if latest_dev and latest_dev.get("mhz") in OPP_MHZ:
        res["devfreq_mhz_seen"] = sorted({d for d in [latest_dev.get("mhz")] if d})

    # Effective IFPC firmware acceptance from latest evidence.
    if ifpc["ifpc_fw_value"] is not None:
        ifpc["fw_accepted"] = bool(ifpc["ifpc_fw_value"])
    elif ifpc["accepted_value"] is not None:
        ifpc["fw_accepted"] = bool(ifpc["accepted_value"])
    elif ifpc["declined_count"] > 0:
        ifpc["fw_accepted"] = False
    elif ifpc["skipped_count"] > 0 and ifpc["send_count"] == 0:
        ifpc["fw_accepted"] = False
    else:
        ifpc["fw_accepted"] = None
    if ifpc["ready_ifpc_value"] is not None and ifpc["fw_accepted"] is None:
        ifpc["fw_accepted"] = bool(ifpc["ready_ifpc_value"])

    return res


# ---------------------------------------------------------------------------
# winsheng_iris.log parser
# ---------------------------------------------------------------------------
RE_IRIS_CORE_INIT = re.compile(r"IRIS_CORE_INIT:\s*rc=0x([0-9a-fA-F]+)\s+state=(\d+)")
RE_IRIS_HFI_INIT = re.compile(r"IRIS_HFI_INIT:\s*rc=0x([0-9a-fA-F]+)\s+state=(\d+)")
RE_IRIS_DEINIT = re.compile(r"IRIS_CORE_DEINIT:\s*idle power-off ok")
RE_IRIS_OPEN = re.compile(r"IRIS_OPEN:")
RE_IRIS_POWER_D3 = re.compile(r"IRIS_POWER:\s*entered D3", re.IGNORECASE)
RE_IRIS_POWER_D0 = re.compile(r"IRIS_POWER:\s*resumed D0", re.IGNORECASE)


def parse_iris_log(text: Any) -> dict[str, Any]:
    lines = log_lines(text)
    res: dict[str, Any] = {
        "lines": len(lines),
        "core_init_count": 0,
        "core_init_ok_count": 0,
        "core_init_fail_count": 0,
        "hfi_init_count": 0,
        "hfi_init_ok_count": 0,
        "core_deinit_count": 0,
        "open_count": 0,
        "power_d3_count": 0,
        "power_d0_count": 0,
        "last_core_event": None,
        "last_core_line": "",
        "errors": [],
    }
    for ln in lines:
        m = RE_IRIS_CORE_INIT.search(ln)
        if m:
            rc = int(m.group(1), 16)
            res["core_init_count"] += 1
            if rc == 0:
                res["core_init_ok_count"] += 1
            else:
                res["core_init_fail_count"] += 1
            res["last_core_event"] = "INIT"
            res["last_core_line"] = ln[:200]
        mh = RE_IRIS_HFI_INIT.search(ln)
        if mh:
            rc = int(mh.group(1), 16)
            res["hfi_init_count"] += 1
            if rc == 0:
                res["hfi_init_ok_count"] += 1
        if RE_IRIS_DEINIT.search(ln):
            res["core_deinit_count"] += 1
            res["last_core_event"] = "DEINIT"
            res["last_core_line"] = ln[:200]
        if RE_IRIS_OPEN.search(ln):
            res["open_count"] += 1
        if RE_IRIS_POWER_D3.search(ln):
            res["power_d3_count"] += 1
        if RE_IRIS_POWER_D0.search(ln):
            res["power_d0_count"] += 1
        if re.search(r"MMIO map failed|IRIS_START:.*failed", ln):
            res["errors"].append(ln[:200])
    init_n = res["core_init_count"]
    deinit_n = res["core_deinit_count"]
    res["leaked_core_count"] = max(0, init_n - deinit_n)
    res["idle_power_off"] = bool(res["last_core_event"] == "DEINIT" and deinit_n >= 1)
    res["currently_powered_off"] = bool(
        res["idle_power_off"] and not (res["power_d0_count"] > res["power_d3_count"] and res["last_core_event"] == "INIT")
    )
    return res


def eval_iris(meta: dict[str, Any], parsed: dict[str, Any], rows: list[dict[str, Any]]) -> None:
    cat = "VPU Iris Idle Power"
    exists = bool(meta.get("exists"))
    size = int_safe(meta.get("size")) or 0
    mtime = str(meta.get("mtime") or "-")
    if not exists:
        add_row(rows, cat, "iris_idle_power_off", "WARN",
                "winsheng_iris.log missing (cannot verify VPU 3.3 idle power-off)")
        return
    base = (f"log_size={size} mtime={mtime} init={parsed['core_init_count']} "
            f"deinit={parsed['core_deinit_count']} hfi={parsed['hfi_init_count']} "
            f"D3={parsed['power_d3_count']} D0={parsed['power_d0_count']} "
            f"last={parsed['last_core_event'] or '-'} leaked={parsed['leaked_core_count']}")
    if parsed["lines"] == 0 or (parsed["core_init_count"] == 0 and parsed["core_deinit_count"] == 0):
        add_row(rows, cat, "iris_idle_power_off", "INFO",
                base + " (no IRIS core init/deinit events in 256KB tail)")
        return
    if parsed["core_init_fail_count"] > 0 or parsed["errors"]:
        detail = base + (f" errors={parsed['core_init_fail_count']}"
                         f"/{len(parsed['errors'])}")
        add_row(rows, cat, "iris_idle_power_off", "FAIL", detail)
        return
    if parsed["last_core_event"] == "DEINIT" and parsed["core_deinit_count"] >= 1:
        if parsed["core_init_count"] > parsed["core_deinit_count"]:
            add_row(rows, cat, "iris_idle_power_off", "WARN",
                    base + " idle power-off reached, window init>deinit (ring truncation?)")
        else:
            add_row(rows, cat, "iris_idle_power_off", "PASS",
                    base + " idle power-off ok (0 leaked power)")
        return
    # Last event is INIT -> core is still initialized.
    add_row(rows, cat, "iris_idle_power_off", "FAIL",
            base + " VPU core remains INIT (idle power-off not reached; power possibly leaked)")


# ---------------------------------------------------------------------------
# GPU / thermal / power-management evaluator
# ---------------------------------------------------------------------------
def add_row(rows: list[dict[str, Any]], category: str, item: str, status: str,
            detail: str, weight: int = 1) -> None:
    status = status.upper()
    if status not in ("PASS", "WARN", "FAIL", "INFO"):
        status = "INFO"
    rows.append({
        "category": category, "item": item, "status": status,
        "detail": detail, "weight": weight,
    })


def _reg_dword(reg: Any, name: str) -> int | None:
    if not isinstance(reg, dict):
        return None
    v = int_safe(reg.get(name))
    if v is None or v < 0:
        return None
    return v


def eval_gpu_thermal(meta: dict[str, Any], parsed: dict[str, Any],
                     reg: Any, rows: list[dict[str, Any]]) -> None:
    cat = "GPU Power & Thermal"
    exists = bool(meta.get("exists"))
    size = int_safe(meta.get("size")) or 0
    mtime = str(meta.get("mtime") or "-")
    ver = parsed.get("driver_version") or "?"

    # 1) Log presence / driver version
    if not exists:
        add_row(rows, cat, "adreno750_log", "FAIL",
                "C:\\Users\\Public\\adreno750.log missing")
    elif parsed["lines"] == 0:
        add_row(rows, cat, "adreno750_log", "FAIL",
                f"size={size} mtime={mtime} tail is empty")
    else:
        add_row(rows, cat, "adreno750_log", "PASS",
                f"KMD v{ver} size={size} mtime={mtime} tail_lines={parsed['lines']}")

    # 2) Tgpu
    tgpu = parsed.get("latest_tgpu_c")
    cool = parsed.get("latest_cool")
    if tgpu is None:
        add_row(rows, cat, "gpu_temp_tgpu", "WARN",
                "no Tgpu=...C sample in 256KB adreno750.log tail")
    else:
        src = parsed.get("latest_tgpu_source") or "-"
        detail = (f"Tgpu={tgpu}C source={src} cool={cool} "
                  f"(valid -40..130C, trip {TGPD_TRIP_C}C)")
        if tgpu < -40 or tgpu > 130:
            add_row(rows, cat, "gpu_temp_tgpu", "FAIL", detail)
        elif tgpu >= TGPD_TRIP_C:
            add_row(rows, cat, "gpu_temp_tgpu", "WARN", detail + " [at/above thermal trip]")
        else:
            add_row(rows, cat, "gpu_temp_tgpu", "PASS", detail)

    # 3) Latest devfreq OPP & MHz 231..903
    dev = parsed.get("latest_devfreq")
    if not dev:
        add_row(rows, cat, "devfreq_opp_mhz", "WARN",
                f"no devfreq/DCVS sample in 256KB tail (format={parsed['devfreq_format']})")
    else:
        opp = dev.get("opp")
        mhz = dev.get("mhz")
        fmt = dev.get("format") or "-"
        tag = dev.get("tag") or "-"
        busy = dev.get("busy_pct")
        detail = (
            f"format={fmt}/{parsed['devfreq_format']} tag={tag} opp={opp} ({mhz}MHz) "
            f"busy={busy}% cool={dev.get('cool')} Tgpu={dev.get('tgpu_c')}C "
            f"range={OPP_MIN_MHZ}..{OPP_MAX_MHZ}MHz"
        )
        if dev.get("votes") is not None:
            detail += f" votes={dev.get('votes')}"
        if mhz is None or not (OPP_MIN_MHZ <= int(mhz) <= OPP_MAX_MHZ) or (opp is not None and not (0 <= int(opp) < len(OPP_MHZ))):
            add_row(rows, cat, "devfreq_opp_mhz", "FAIL", detail + " [out of range]")
        elif opp is not None and int(opp) < len(OPP_MHZ) and OPP_MHZ[int(opp)] != int(mhz):
            add_row(rows, cat, "devfreq_opp_mhz", "WARN", detail + " [OPP/MHz table mismatch]")
        else:
            add_row(rows, cat, "devfreq_opp_mhz", "PASS", detail)

    # 4) PoFx F0 <-> F2 transitions
    pofx = parsed["pofx"]
    if pofx["vote_failed_count"] > 0:
        st = "FAIL"
    elif pofx["events"] == 0:
        st = "INFO"
    else:
        st = "PASS"
    detail = (
        f"PoFx lines={pofx['events']} F0->F2={pofx['f0_to_f2']} F2->F0={pofx['f2_to_f0']} "
        f"total={pofx['f0_to_f2'] + pofx['f2_to_f0']} "
        f"driver_count={pofx['driver_transition_count']} "
        f"states={pofx['fstate_counts']['0']}/{pofx['fstate_counts']['1']}/{pofx['fstate_counts']['2']} "
        f"last_F={pofx['last_fstate']} vote_failed={pofx['vote_failed_count']}"
    )
    if pofx["last_freq_mhz"] is not None:
        detail += f" last_freq={pofx['last_freq_mhz']}MHz"
    add_row(rows, cat, "pofx_f0_f2_transitions", st, detail)

    # 5) IFPC status / collapse count
    ifpc = parsed["ifpc"]
    reg_ifpc = _reg_dword(reg, "EnableRuntimeIfpc")
    if reg_ifpc is not None:
        ifpc_enabled: bool | None = bool(reg_ifpc)
        ifpc_src = f"reg={reg_ifpc}"
    elif ifpc["reg_log_value"] is not None:
        ifpc_enabled = bool(ifpc["reg_log_value"])
        ifpc_src = f"log={ifpc['reg_log_value']}"
    else:
        ifpc_enabled = None
        ifpc_src = "unknown"
    ifpc_detail = (
        f"EnableRuntimeIfpc {ifpc_src} (log={ifpc['reg_log_value']}) accepted={ifpc['fw_accepted']} "
        f"fw={ifpc['ifpc_fw_value']} send={ifpc['send_count']} skip={ifpc['skipped_count']} "
        f"decl={ifpc['declined_count']} collapse={ifpc['collapse_count']} "
        f"(+{ifpc['collapse_delta_sum']}/{ifpc['collapse_events']}ev) hold={ifpc['collapse_hold']} "
        f"isrD={ifpc['isr_defer']} fErr={ifpc['fence_err_clr']}"
    )
    if ifpc_enabled is True:
        if ifpc["declined_count"] > 0 or (ifpc["fw_accepted"] is False and ifpc["send_count"] > 0):
            add_row(rows, cat, "ifpc_runtime", "FAIL", ifpc_detail + " [IFPC ON but GMU declined/not accepted]")
        elif ifpc["fw_accepted"] is True:
            bad_counters = (ifpc["isr_defer"] or 0) > 0 or (ifpc["fence_err_clr"] or 0) > 0
            add_row(rows, cat, "ifpc_runtime", "WARN" if bad_counters else "PASS",
                    ifpc_detail + (" [collapse touched ISR/fence error counters]" if bad_counters else " [GMU accepted]"))
        elif ifpc["skipped_count"] > 0 and ifpc["send_count"] == 0:
            add_row(rows, cat, "ifpc_runtime", "WARN", ifpc_detail + " [enabled in reg but log shows skipped]")
        else:
            add_row(rows, cat, "ifpc_runtime", "WARN",
                    ifpc_detail + " [no ifpc_fw acceptance evidence in tail]")
    elif ifpc_enabled is False:
        if ifpc["collapse_count"] > 0 and ifpc["skipped_count"] == 0:
            add_row(rows, cat, "ifpc_runtime", "WARN",
                    ifpc_detail + " [registry OFF but collapse log present in ring]")
        else:
            add_row(rows, cat, "ifpc_runtime", "PASS",
                    ifpc_detail + " [IFPC OFF default/stable]")
    else:
        add_row(rows, cat, "ifpc_runtime", "WARN", ifpc_detail + " [setting unknown]")

    # 6) DPU10 MPO / commit counts
    mpo = parsed["mpo"]
    reg_mpo = _reg_dword(reg, "EnableDpu10Mpo")
    if reg_mpo is not None:
        mpo_enabled: bool | None = bool(reg_mpo)
        mpo_src = f"reg={reg_mpo}"
    elif mpo["d10mpo_log_value"] is not None:
        mpo_enabled = bool(mpo["d10mpo_log_value"])
        mpo_src = f"log={mpo['d10mpo_log_value']}"
    else:
        mpo_enabled = None
        mpo_src = "unknown"
    state = mpo.get("state") or {}
    commits = state.get("commits")
    hw_ev = mpo["hw_commit_events"]
    hw_latest = mpo["hw_commit_latest"]
    mpo_detail = (
        f"EnableDpu10Mpo {mpo_src} (d10Mpo={mpo['d10mpo_log_value']}) "
        f"state_active={state.get('active')} commits={commits} iflips={state.get('iflips')} "
        f"multi={state.get('multi')} HW_commits={hw_ev} (last=#{hw_latest}) "
        f"ACCEPT={mpo['accept_count']} (last_cnt={mpo['accept_last_cnt']}) REJECT={mpo['reject_count']}"
    )
    if mpo_enabled is True:
        if mpo["d10mpo_log_value"] == 0:
            add_row(rows, cat, "dpu10_mpo", "WARN",
                    mpo_detail + " [registry ON but DPU10 VERIFIED d10Mpo=0]")
        elif state or hw_ev > 0 or mpo["accept_count"] > 0:
            st = "WARN" if (mpo["reject_count"] > 0 and mpo["accept_count"] == 0 and not (state or hw_ev)) else "PASS"
            add_row(rows, cat, "dpu10_mpo", st, mpo_detail)
        else:
            add_row(rows, cat, "dpu10_mpo", "INFO",
                    mpo_detail + " [MPO enabled, no commit events in ring yet]")
    elif mpo_enabled is False:
        if mpo["d10mpo_log_value"] == 1:
            add_row(rows, cat, "dpu10_mpo", "WARN",
                    mpo_detail + " [registry OFF but d10Mpo=1 in log (stale ring?)]")
        else:
            add_row(rows, cat, "dpu10_mpo", "PASS",
                    mpo_detail + " [MPO OFF default 4-slice single-plane]")
    else:
        add_row(rows, cat, "dpu10_mpo", "WARN", mpo_detail + " [setting unknown]")

    # 7) S0ix warm wake + health
    s0 = parsed["s0ix"]
    warm = s0["warm_wake_count"]
    cold = s0["cold_wake_count"]
    rec_ok = s0["recovery_ok_count"]
    fails = s0["failure_count"]
    lp = s0["low_power_count"]
    rs = s0["resume_count"]
    last_warm = s0.get("last_warm") or {}
    s0_health = ""
    if fails > 0:
        s0_st = "FAIL"
        s0_health = f"[FAIL: {s0['last_failure_line']}]"
    elif warm > 0 and cold == 0:
        s0_st = "PASS"
        if last_warm and (last_warm["intf1_en"] == 0 or last_warm["intf2_en"] == 0):
            s0_st = "WARN"
            s0_health = "[warm wake with interface disabled]"
        elif last_warm and (last_warm["width"] != 3000 or last_warm["height"] != 2120):
            s0_st = "WARN"
            s0_health = "[warm wake resolution != 3000x2120]"
        else:
            s0_health = "[warm-wake healthy]"
    elif cold > 0 and fails == 0:
        s0_st = "PASS" if rec_ok >= cold else "WARN"
        s0_health = f"[cold wake recovered {rec_ok}/{cold}]"
    elif lp > 0 and rs < lp:
        s0_st = "INFO"
        s0_health = "[currently in S0ix low-power / no wake yet]"
    elif lp > 0 and rs > 0 and warm == 0 and cold == 0:
        s0_st = "WARN"
        s0_health = "[wake logged without warm-wake fast path]"
    else:
        s0_st = "INFO"
        s0_health = "[no S0ix wake event in 256KB ring]"
    s0_detail = (
        f"S0ix warm={warm} cold={cold} recOK={rec_ok} fail={fails} LP/RESUME={lp}/{rs} "
        f"state={s0.get('state') or '-'} {s0_health}"
    )
    if last_warm:
        s0_detail += (
            f" last_warm=intfEn {last_warm['intf1_en']}/{last_warm['intf2_en']} "
            f"{last_warm['width']}x{last_warm['height']} ctlAct={last_warm['ctl_act']}"
        )
    add_row(rows, cat, "s0ix_warm_wake", s0_st, s0_detail)

    # 8) Error lines in adreno log
    bad = parsed["bad_lines"]
    if bad:
        severe = any(re.search(r"\bTDR\b|\bWHEA\b|\bBUGCHECK\b|STILL LOST|vote failed", b, re.IGNORECASE) for b in bad)
        add_row(rows, cat, "adreno_log_errors", "FAIL" if severe else "WARN",
                f"bad_lines={len(bad)} last={bad[-1]}")
    else:
        add_row(rows, cat, "adreno_log_errors", "PASS",
                "0 TDR/timeout/watchdog/WHEA/vote-failed lines in 256KB tail")


# ---------------------------------------------------------------------------
# powercfg /a parser
# ---------------------------------------------------------------------------
RE_S0_LPI = re.compile(
    r"S0\s*(?:Low\s+Power\s+Idle|低电量待机|低功耗待机|低功耗空闲|低功耗|现代待机)",
    re.IGNORECASE,
)


def parse_powercfg_a(raw: Any) -> dict[str, Any]:
    lines = [str(x).rstrip() for x in as_list(raw) if str(x).strip() != ""]
    avail_idx = -1
    unavail_idx = len(lines)
    for i, ln in enumerate(lines):
        low = ln.lower()
        if ("sleep states are not available" in low or "没有以下睡眠状态" in ln
                or ("以下睡眠状态" in ln and "没有" not in ln and "不可用" in ln)):
            unavail_idx = min(unavail_idx, i)
        if ("sleep states are available" in low or "上有以下睡眠状态" in ln
                or ("以下睡眠状态" in ln and "没有" not in ln)):
            avail_idx = i if avail_idx < 0 else min(avail_idx, i)
    s0_avail: bool | None = None
    s0_line = ""
    for i, ln in enumerate(lines):
        if RE_S0_LPI.search(ln):
            in_unavail = i > unavail_idx
            if not in_unavail:
                s0_avail = True
                s0_line = ln.strip()
                break
            if s0_avail is None:
                s0_avail = False
                s0_line = ln.strip()
    network = bool(re.search(r"Network\s+Connected|网络已连接|网络连接", s0_line, re.IGNORECASE))
    return {
        "lines": lines,
        "s0_lpi_available": s0_avail,
        "s0_line": s0_line,
        "network_connected": network,
        "available_idx": avail_idx,
        "unavailable_idx": unavail_idx,
    }


def eval_powercfg(pcfg: dict[str, Any], rows: list[dict[str, Any]]) -> None:
    cat = "System Stability & Standby"
    avail = pcfg.get("s0_lpi_available")
    if avail is True:
        detail = f"S0 Low Power Idle available: {pcfg['s0_line']}"
        if pcfg["network_connected"]:
            detail += " [network connected]"
        add_row(rows, cat, "modern_standby_s0_lpi", "PASS", detail)
    elif avail is False:
        add_row(rows, cat, "modern_standby_s0_lpi", "FAIL",
                f"S0 Low Power Idle NOT available: {pcfg['s0_line'] or 'not listed'}")
    else:
        sample = " | ".join(pcfg.get("lines", [])[:4])
        add_row(rows, cat, "modern_standby_s0_lpi", "WARN",
                f"S0 Low Power Idle status not found in powercfg /a ({sample[:120]})")


# ---------------------------------------------------------------------------
# System event log parser / evaluator
# ---------------------------------------------------------------------------
def _parse_event_row(row: Any) -> dict[str, Any] | None:
    if not isinstance(row, str) or not row.strip():
        return None
    parts = row.split("|", 3)
    if len(parts) < 2:
        return None
    ev = {
        "time": parts[0],
        "id": int_safe(parts[1]),
        "provider": parts[2] if len(parts) >= 3 else "",
        "message": parts[3] if len(parts) >= 4 else (parts[2] if len(parts) == 3 else ""),
        "raw": row,
    }
    return ev


def parse_events(data: dict[str, Any]) -> dict[str, Any]:
    whea = [e for e in (_parse_event_row(r) for r in as_list(data.get("whea"))) if e]
    bug = [e for e in (_parse_event_row(r) for r in as_list(data.get("bugcheck"))) if e]
    tdr = [e for e in (_parse_event_row(r) for r in as_list(data.get("tdr"))) if e]
    kp = [e for e in (_parse_event_row(r) for r in as_list(data.get("kernel_power"))) if e]
    minidumps = [str(x) for x in as_list(data.get("minidumps_since_boot")) if str(x).strip()]
    kp_ids = [e["id"] for e in kp if e["id"] is not None]
    kp41 = sum(1 for i in kp_ids if i == 41)
    kp_sleep = sum(1 for i in kp_ids if i in (42, 506))
    kp_resume = sum(1 for i in kp_ids if i in (107, 507))
    kp_reported = int_safe(data.get("kernel_power_count"))
    return {
        "whea": whea, "bugcheck": bug, "tdr": tdr, "kernel_power": kp,
        "minidumps": minidumps,
        "kernel_power_count_reported": kp_reported if kp_reported is not None else len(kp),
        "kp41": kp41, "kp_sleep": kp_sleep, "kp_resume": kp_resume,
    }


def eval_events(ev: dict[str, Any], rows: list[dict[str, Any]]) -> None:
    cat = "System Stability & Standby"
    for key, item in (("whea", "system_whea"), ("bugcheck", "system_bugcheck"), ("tdr", "display_tdr")):
        arr = ev[key]
        if not arr:
            add_row(rows, cat, item, "PASS", "count=0 since boot")
        else:
            last = arr[-1]["raw"][:140]
            add_row(rows, cat, item, "FAIL", f"count={len(arr)} last={last}")

    kp = ev["kernel_power"]
    if ev["kp41"] > 0:
        last41 = next((e["raw"] for e in reversed(kp) if e["id"] == 41), "")
        add_row(rows, cat, "kernel_power", "FAIL",
                f"events={len(kp)} unexpected_shutdown(KP41)={ev['kp41']} last={last41[:120]}")
    elif not kp:
        add_row(rows, cat, "kernel_power", "INFO",
                f"events=0 since boot (reported={ev['kernel_power_count_reported']})")
    else:
        last = kp[-1]["raw"][:120]
        add_row(rows, cat, "kernel_power", "PASS",
                f"events={len(kp)} sleep(42/506)={ev['kp_sleep']} resume(107/507)={ev['kp_resume']} "
                f"unexpected(KP41)=0 last={last}")

    md = ev["minidumps"]
    if not md:
        add_row(rows, cat, "minidump", "PASS", "count=0 since boot")
    else:
        add_row(rows, cat, "minidump", "FAIL", f"count={len(md)} last={md[-1]}")


# ---------------------------------------------------------------------------
# Analysis / scorecard
# ---------------------------------------------------------------------------
def analyze_payload(data: dict[str, Any]) -> dict[str, Any]:
    rows: list[dict[str, Any]] = []
    battery = parse_battery(data)
    eval_battery(data, battery, rows)

    ad_meta = data.get("adreno") if isinstance(data.get("adreno"), dict) else {}
    ad_parsed = parse_adreno_log(ad_meta.get("text") if ad_meta else "")
    reg = data.get("reg") if isinstance(data.get("reg"), dict) else {}
    eval_gpu_thermal(ad_meta, ad_parsed, reg, rows)

    iris_meta = data.get("iris") if isinstance(data.get("iris"), dict) else {}
    iris_parsed = parse_iris_log(iris_meta.get("text") if iris_meta else "")
    eval_iris(iris_meta, iris_parsed, rows)

    pcfg = parse_powercfg_a(data.get("powercfg_a"))
    eval_powercfg(pcfg, rows)

    events = parse_events(data)
    eval_events(events, rows)

    summary = summarize(rows)
    return {
        "rows": rows, "summary": summary,
        "battery": battery, "adreno": ad_parsed, "iris": iris_parsed,
        "powercfg": pcfg, "events": events, "payload": data,
    }


def summarize(rows: list[dict[str, Any]]) -> dict[str, Any]:
    counts = {"PASS": 0, "WARN": 0, "FAIL": 0, "INFO": 0}
    weight = {"PASS": 0, "WARN": 0, "FAIL": 0}
    for r in rows:
        st = r.get("status", "INFO")
        counts[st] = counts.get(st, 0) + 1
        if st in weight:
            weight[st] += int(r.get("weight", 1))
    graded = weight["PASS"] + weight["WARN"] + weight["FAIL"]
    score = (100.0 * weight["PASS"] / graded) if graded else 0.0
    if counts["FAIL"] > 0:
        overall = "FAIL"
    elif counts["WARN"] > 0:
        overall = "WARN"
    else:
        overall = "PASS"
    return {
        "counts": counts, "weights": weight, "score_pct": score, "overall": overall,
        "total_rows": len(rows),
    }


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
    return out + "..."


def render_scorecard(result: dict[str, Any], meta: dict[str, Any] | None = None,
                     verbose: bool = False) -> str:
    rows = result["rows"]
    sm = result["summary"]
    lines: list[str] = []
    lines.append("=== Power / Battery / Thermal / S0ix Scorecard ===")
    if meta:
        lines.append(
            f"Tablet: {meta.get('ip', '-')}:{TABLET_PORT} | host={meta.get('computer', '-')} | "
            f"ts={meta.get('ts', '-')} | boot={meta.get('boot_time', '-')} | "
            f"uptime={meta.get('uptime_h', '-')}h | elapsed={meta.get('elapsed_s', 0):.2f}s"
        )
    headers = ["Category", "Check", "Status", "Detail"]
    widths = [26, 25, 6, 132]
    lines.append("  ".join(pad_cell(clip_cell(h, w), w) for h, w in zip(headers, widths)).rstrip())
    lines.append("  ".join("-" * w for w in widths))
    for r in rows:
        lines.append("  ".join([
            pad_cell(clip_cell(r["category"], widths[0]), widths[0]),
            pad_cell(clip_cell(r["item"], widths[1]), widths[1]),
            pad_cell(r["status"], widths[2]),
            clip_cell(r["detail"], widths[3]),
        ]).rstrip())
    lines.append("")
    c = sm["counts"]
    lines.append(
        f"Overall: {sm['overall']} | PASS={c['PASS']} WARN={c['WARN']} FAIL={c['FAIL']} "
        f"INFO={c['INFO']} | score={sm['score_pct']:.1f}% (graded weight {sm['weights']['PASS']}/"
        f"{sm['weights']['PASS'] + sm['weights']['WARN'] + sm['weights']['FAIL']})"
    )
    issues = [r for r in rows if r["status"] in ("FAIL", "WARN")]
    if issues:
        lines.append("Issues:")
        for r in issues:
            lines.append(f"  - [{r['status']}] {r['category']} / {r['item']}: {r['detail']}")
    else:
        lines.append("Issues: none")
    if verbose:
        lines.append("")
        lines.append("=== Verbose details ===")
        for r in rows:
            lines.append(f"[{r['status']}] {r['category']} / {r['item']}: {r['detail']}")
        ad = result.get("adreno") or {}
        ev = ad.get("evidence") or {}
        for key in ("devfreq", "pofx", "ifpc", "mpo", "s0ix", "errors"):
            arr = ev.get(key) or []
            if arr:
                lines.append(f"-- adreno750.log {key} (last {len(arr)}) --")
                for ln in arr:
                    lines.append("  " + str(ln)[:260])
        iris = result.get("iris") or {}
        if iris.get("last_core_line"):
            lines.append("-- winsheng_iris.log last core line --")
            lines.append("  " + iris["last_core_line"])
        pcfg = result.get("powercfg") or {}
        if pcfg.get("lines"):
            lines.append("-- powercfg /a --")
            for ln in pcfg["lines"]:
                lines.append("  " + str(ln))
        evs = result.get("events") or {}
        for key in ("whea", "bugcheck", "tdr", "kernel_power"):
            arr = evs.get(key) or []
            if arr:
                lines.append(f"-- System events {key} ({len(arr)}) --")
                for e in arr[-5:]:
                    lines.append("  " + str(e.get("raw", ""))[:220])
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Live run
# ---------------------------------------------------------------------------
def collect_live(ip: str) -> dict[str, Any]:
    raw = tablet_post(ip, COLLECT_PS, timeout=REQUEST_TIMEOUT)
    m = RESULT_MARKER_RE.search(raw)
    if not m:
        snippet = raw.strip().replace("\r", " ").replace("\n", " | ")[:600]
        raise RuntimeError(f"Unparseable tablet response: {snippet}")
    data = json.loads(base64.b64decode(m.group(1)).decode("utf-8"))
    if not isinstance(data, dict):
        raise RuntimeError("Tablet response JSON is not an object")
    return data


def run_live(ip: str, verbose: bool = False) -> int:
    t0 = time.time()
    try:
        data = collect_live(ip)
    except Exception as e:
        print(f"[ERROR] Failed to collect telemetry @ {ip}:{TABLET_PORT}{ENDPOINT_PATH}: {e}",
              file=sys.stderr)
        return 1
    elapsed = time.time() - t0
    result = analyze_payload(data)
    meta = {
        "ip": ip,
        "computer": data.get("computer", "-"),
        "ts": data.get("ts", "-"),
        "boot_time": data.get("boot_time", "-"),
        "uptime_h": data.get("uptime_h", "-"),
        "elapsed_s": elapsed,
    }
    print()
    print(render_scorecard(result, meta=meta, verbose=verbose))
    return 0 if result["summary"]["overall"] != "FAIL" else 1


# ---------------------------------------------------------------------------
# Self-test (offline synthetic data)
# ---------------------------------------------------------------------------
def _assert(cond: bool, label: str) -> None:
    if not cond:
        raise AssertionError(label)


def _assert_eq(actual: Any, expected: Any, label: str) -> None:
    if actual != expected:
        raise AssertionError(f"{label}: got {actual!r}, expected {expected!r}")


def _row_status(result: dict[str, Any], item: str) -> str:
    for r in result["rows"]:
        if r["item"] == item:
            return r["status"]
    raise AssertionError(f"scorecard row not found: {item}")


def _synthetic_payload() -> dict[str, Any]:
    adreno_text = "\n".join([
        "==== Adreno 750 WDDM 2.7 KMD v1.2.6.1 (SM8650 OPD2404 DPU10 + UMD) ====",
        "hw: [gate] entry GmuStageMax=5 (0=skip,1=clk/CX_AXI,2=+SMMU,3=+GMU/CM3,4=+HFI/OOB/GX,5=+ZAP/SQE/AQE) EnableRuntimeIfpc=1",
        "hw: Runtime IFPC registry EnableRuntimeIfpc=1 (default 0/OFF)",
        "hw: HFI FEATURE_IFPC send {9,1,1680}",
        "hw: stage 20 A750 GMU/START/DCVS/OOB/GX OK gx_cfg=1 gx_gds=2 cb1=0 ifpc_fw=1 runtime_ifpc=1",
        "hw: Adreno 750 READY (CHIP_ID=43051401 CB0(A)+CB1+GMU+SQE+ZAP hw_rings=4 preempt=4x4208KB prr=1 ifpc=1 llcc=1/1 gic332=1/1/1 ctlr=0x1 grp=1 prio=0x2 cfg=1 router=0x1)",
        "hw: devfreq simple_ondemand busy=12% Tgpu=43C cool=0 -> opp=1 (310MHz)",
        "hw: devfreq ondemand opp 1(310MHz)->11(903MHz) busy=74% sub=4/50ms Tgpu=48C cool=0 votes=17",
        "hw: devfreq submit opp 11(903MHz)->5(578MHz) busy=20% sub=1/50ms Tgpu=49C cool=1 votes=18",
        "hw: GPU inactive (612ms) -> 231MHz bw=1 Tgpu=45C cool=1 drops=1",
        "hw: thermal throttle Tgpu=52C cool=2 -> opp=10 (834MHz)",
        "hw: devfreq submit opp 10(834MHz)->11(903MHz) busy=66% sub=6/50ms Tgpu=47C cool=0 votes=21",
        "hw: devfreq ondemand opp 11(903MHz)->1(310MHz) busy=3% sub=0/50ms Tgpu=44C cool=0 votes=22",
        "hw: PoFx F0 -> GMU DCVS(gpu=12 bw=9 freq=903MHz ifpc=1 count=1)",
        "hw: PoFx F2 -> GMU DCVS(gpu=1 bw=1 freq=231MHz ifpc=1 count=2)",
        "hw: PoFx F0 -> GMU DCVS(gpu=12 bw=9 freq=903MHz ifpc=1 count=3)",
        "hw: PoFx F2 -> GMU DCVS(gpu=1 bw=1 freq=231MHz ifpc=1 count=4)",
        "hw: PoFx F0 -> GMU DCVS(gpu=12 bw=9 freq=903MHz ifpc=1 count=5)",
        "disp: S0ix low-power: VSync paused, timer res released, GPU->F2",
        "disp: S0ix resume: GPU->F0",
        "disp: S0ix warm wake: DPU10 live (intfEn=1/1 3000x2120 ctlAct=3f) untouched",
        "hw: IFPC GX collapse count=12 (+12) hold=0 isrDefer=1 fenceErrClr=1",
        "disp: DPU10 4-slice VERIFIED ctl=0x1 fetch=0x2 dsc=0x3 intfMux=0x4/0x5 fb=0x6 fmt=0x7 unpack=0x8 d10Mpo=1",
        "disp: MPO3 state active=1 commits=25 iflips=10 multi=4 stages=4 pipes=3 vsync0=1",
        "disp: MPO3 HW commit #25 stages=4 pipes=3 sc=1 ubwc=0x1(tot=1 err=0) iflip=1(tot=1) reconfig=1 multiTot=4",
        "disp: CheckMPO3 ACCEPT multi-plane cnt=2 L0=(0,0,100,50 fmt=0x1 a=1 wc=1) L1=(0,50,100,50 fmt=0x1 a=1 wc=1)",
        "disp: CheckMPO3 REJECT cnt=1 failL=1 fmt=0x2 opt=0 cs=0 src=(0,0,0,0) dst=(0,0,0,0) rot=0 alpha=0 fl=0x0",
        "hw: IFPC GX collapse count=100 (+88) hold=1 isrDefer=0 fenceErrClr=0",
        "disp: S0ix low-power: VSync paused, timer res released, GPU->F2",
        "disp: S0ix resume: GPU->F0",
        "disp: S0ix warm wake: DPU10 live (intfEn=1/1 3000x2120 ctlAct=3f) untouched",
        "hw: devfreq submit opp 1(310MHz)->11(903MHz) busy=69% sub=5/50ms Tgpu=49C cool=1 votes=33",
        "hw: GPU inactive (701ms) -> 231MHz bw=1 Tgpu=46C cool=1 drops=2",
        "hw: devfreq ondemand opp 0(231MHz)->11(903MHz) busy=81% sub=7/50ms Tgpu=50C cool=0 votes=34",
        "hw: devfreq submit opp 11(903MHz)->11(903MHz) busy=77% sub=2/50ms Tgpu=51C cool=0 votes=35",
        "hw: devfreq ondemand opp 11(903MHz)->10(834MHz) busy=25% sub=1/50ms Tgpu=52C cool=0 votes=36",
        "hw: devfreq submit opp 10(834MHz)->11(903MHz) busy=72% sub=3/50ms Tgpu=53C cool=0 votes=37",
        "hw: devfreq ondemand opp 11(903MHz)->11(903MHz) busy=60% sub=1/50ms Tgpu=54C cool=0 votes=38",
    ])
    iris_text = "\n".join([
        "IRIS_FW_FILE: vpu33_4v.mbn size=0x1000",
        "IRIS_CORE_INIT: rc=0x00000000 state=2 fw=1.0.0 irqs=1 passes=1 polls=0",
        "IRIS_HFI_INIT: rc=0x00000000 state=2 fw=1.0.0",
        "IRIS_OPEN: slot=1 codec=0 1920x1080 dec_order=1 zc=1",
        "IRIS_ZC_ATTACH: slot=1 n=1 sz=12345 rc=0",
        "IRIS_CORE_DEINIT: idle power-off ok",
        "IRIS_POWER: entered D3 (VPU powered off)",
        "IRIS_CORE_INIT: rc=0x00000000 state=2 fw=1.0.0 irqs=1 passes=1 polls=0",
        "IRIS_HFI_INIT: rc=0x00000000 state=2 fw=1.0.0",
        "IRIS_CORE_DEINIT: idle power-off ok",
        "IRIS_POWER: resumed D0 (SMMU re-route & core re-init queued)",
        "IRIS_POWER: entered D3 (VPU powered off)",
    ])
    return {
        "ts": "2026-12-29 22:45:00",
        "computer": "CAIHONG-TEST",
        "boot_time": "2026-12-29 20:00:00",
        "uptime_h": 2.75,
        "battery_win32": [
            "BAT1|Dual-cell Battery|6|55|3800|71582788|42|2",
        ],
        "battery_status": [
            "InstanceName=ACPI\\PNP0C0A\\0|PowerOnline=True|Charging=True|Discharging=False|"
            "Voltage=4125|ChargeRate=18500|DischargeRate=0|RemainingCapacity=2840|Critical=False|Rate=18500",
        ],
        "battery_status2": [
            "InstanceName=ACPI\\PNP0C0A\\0|PowerOnline=True|Charging=True|Discharging=False|"
            "Voltage=4130|ChargeRate=18500|DischargeRate=0|RemainingCapacity=2850|Critical=False|Rate=18500",
        ],
        "battery_win32_2": ["BAT1|55|6"],
        "battery_full": ["FullChargedCapacity=5160|Active=True|InstanceName=ACPI\\PNP0C0A\\0"],
        "battery_static": [
            "DesignedCapacity=5200|DesignedVoltage=3800|DeviceName=OPD2404|Manufacturer=OnePlus|"
            "Chemistry=Li-Ion|SerialNumber=SN123",
        ],
        "cpu_load": 11.5,
        "sample_gap_ms": 1500,
        "reg": {"EnableRuntimeIfpc": 1, "EnableDpu10Mpo": 1},
        "adreno": {
            "exists": 1, "size": 123456, "mtime": "2026-12-29 22:44:55", "text": adreno_text,
        },
        "iris": {
            "exists": 1, "size": 45678, "mtime": "2026-12-29 22:44:50", "text": iris_text,
        },
        "powercfg_a": [
            "The following sleep states are available on this system:",
            "    Standby (S0 Low Power Idle) Network Connected",
            "    Hibernate",
            "The following sleep states are not available on this system:",
            "    Standby (S1)",
        ],
        "whea": [],
        "bugcheck": [],
        "tdr": [],
        "kernel_power": [
            "12-29 20:05:00|42|The system is entering sleep.",
            "12-29 20:05:12|107|The system has resumed from sleep.",
            "12-29 21:10:00|42|The system is entering sleep.",
            "12-29 21:10:09|107|The system has resumed from sleep.",
        ],
        "kernel_power_count": 4,
        "minidumps_since_boot": [],
    }


def run_self_test() -> int:
    print("[self-test] Power / Battery / Thermal / S0ix verifier offline tests")
    # 0) HTTP/collector contract sanity
    _assert(ENDPOINT_PATH == "/run", "endpoint path /run")
    _assert("Win32_Battery" in COLLECT_PS, "collector Win32_Battery")
    _assert("BatteryStatus" in COLLECT_PS, "collector BatteryStatus")
    _assert("BatteryFullChargedCapacity" in COLLECT_PS, "collector BatteryFullChargedCapacity")
    _assert("BatteryStaticData" in COLLECT_PS, "collector BatteryStaticData")
    _assert("Read-TailShared" in COLLECT_PS and "262144" in COLLECT_PS, "collector 256KB ring tail")
    print("  [1/12] collector contract (WMI classes, /run, 256KB ring) ... OK")

    # 1) 256 KiB ring tail handling
    filler = ("hw: filler line no useful fields\n" * 12000).encode("utf-8")
    full = b"partial-garbage Tgpu=99C\n" + filler + b"hw: devfreq simple_ondemand busy=10% Tgpu=42C cool=0 -> opp=11 (903MHz)\n"
    _assert(len(full) > LOG_TAIL_BYTES, "synthetic ring exceeds 256KB")
    tail_text, truncated = ring_tail_bytes(full, LOG_TAIL_BYTES)
    _assert(truncated, "ring tail marked truncated")
    _assert("partial-garbage" not in tail_text, "partial first line dropped")
    parsed_ring = parse_adreno_log(tail_text)
    _assert_eq(parsed_ring["latest_tgpu_c"], 42, "ring latest Tgpu")
    _assert_eq(parsed_ring["latest_devfreq"]["mhz"], 903, "ring latest devfreq mhz")
    # UTF-16LE BOM decode path
    u16 = b"\xff\xfe" + "hw: devfreq simple_ondemand busy=5% Tgpu=40C cool=0 -> opp=0 (231MHz)\r\n".encode("utf-16-le")
    _assert("Tgpu=40C" in decode_log_bytes(u16), "UTF-16LE decode")
    print("  [2/12] 256 KiB ring tail + UTF-16 decode ... OK")

    # 2) adreno750.log parser: v1.2.6.1 happy synthetic
    payload = _synthetic_payload()
    ad = parse_adreno_log(payload["adreno"]["text"])
    _assert_eq(ad["driver_version"], "1.2.6.1", "driver version")
    _assert_eq(ad["devfreq_new_count"], 10, "new devfreq count")
    _assert_eq(ad["devfreq_legacy_count"], 1, "legacy devfreq count")
    _assert_eq(ad["devfreq_format"], "mixed", "devfreq format mixed")
    _assert_eq(ad["latest_devfreq"]["format"], "v1.2.6.1", "latest devfreq format")
    _assert_eq(ad["latest_devfreq"]["opp"], 11, "latest devfreq opp")
    _assert_eq(ad["latest_devfreq"]["mhz"], 903, "latest devfreq mhz")
    _assert_eq(ad["latest_tgpu_c"], 54, "latest Tgpu")
    _assert_eq(ad["latest_tgpu_source"], "devfreq_v1.2.6.1", "latest Tgpu source")
    _assert_eq(ad["pofx"]["events"], 5, "PoFx lines")
    _assert_eq(ad["pofx"]["f0_to_f2"], 2, "PoFx F0->F2")
    _assert_eq(ad["pofx"]["f2_to_f0"], 2, "PoFx F2->F0")
    _assert_eq(ad["pofx"]["driver_transition_count"], 5, "PoFx driver count")
    _assert_eq(ad["pofx"]["vote_failed_count"], 0, "PoFx vote fail count")
    _assert_eq(ad["ifpc"]["reg_log_value"], 1, "IFPC reg log")
    _assert_eq(ad["ifpc"]["ifpc_fw_value"], 1, "IFPC fw")
    _assert(ad["ifpc"]["fw_accepted"] is True, "IFPC fw accepted")
    _assert_eq(ad["ifpc"]["collapse_count"], 100, "IFPC collapse count")
    _assert_eq(ad["ifpc"]["collapse_delta_sum"], 100, "IFPC collapse delta sum")
    _assert_eq(ad["ifpc"]["collapse_events"], 2, "IFPC collapse events")
    _assert_eq(ad["ifpc"]["isr_defer"], 0, "IFPC isrDefer (latest)")
    _assert_eq(ad["ifpc"]["fence_err_clr"], 0, "IFPC fenceErrClr (latest)")
    col_nz = parse_adreno_log(
        "hw: IFPC GX collapse count=5 (+5) hold=0 isrDefer=3 fenceErrClr=4\n"
    )
    _assert_eq(col_nz["ifpc"]["isr_defer"], 3, "IFPC isrDefer nonzero parse")
    _assert_eq(col_nz["ifpc"]["fence_err_clr"], 4, "IFPC fenceErrClr nonzero parse")
    _assert_eq(ad["mpo"]["d10mpo_log_value"], 1, "d10Mpo log")
    _assert_eq(ad["mpo"]["state"]["commits"], 25, "MPO commits")
    _assert_eq(ad["mpo"]["state"]["iflips"], 10, "MPO iflips")
    _assert_eq(ad["mpo"]["state"]["multi"], 4, "MPO multi")
    _assert_eq(ad["mpo"]["hw_commit_latest"], 25, "MPO HW commit latest")
    _assert_eq(ad["mpo"]["hw_commit_events"], 1, "MPO HW commit events")
    _assert_eq(ad["mpo"]["accept_count"], 1, "MPO accept")
    _assert_eq(ad["mpo"]["accept_last_cnt"], 2, "MPO accept cnt")
    _assert_eq(ad["mpo"]["reject_count"], 1, "MPO reject")
    _assert_eq(ad["s0ix"]["warm_wake_count"], 2, "S0ix warm wake count")
    _assert_eq(ad["s0ix"]["low_power_count"], 2, "S0ix low-power count")
    _assert_eq(ad["s0ix"]["resume_count"], 2, "S0ix resume count")
    _assert_eq(ad["s0ix"]["cold_wake_count"], 0, "S0ix cold wake")
    _assert_eq(ad["bad_lines"], [], "no bad log lines")
    print("  [3/12] adreno750 parser v1.2.6.1 (devfreq/PoFx/IFPC/MPO/S0ix) ... OK")

    # 3) legacy devfreq parser (v1.2.5-style only)
    legacy_text = (
        "==== Adreno 750 WDDM 2.7 KMD v1.2.5.0 ====\n"
        "hw: devfreq simple_ondemand busy=15% Tgpu=39C cool=0 -> opp=11 (903MHz)\n"
    )
    leg = parse_adreno_log(legacy_text)
    _assert_eq(leg["devfreq_format"], "legacy", "legacy format")
    _assert_eq(leg["devfreq_legacy_count"], 1, "legacy count")
    _assert_eq(leg["latest_devfreq"]["opp"], 11, "legacy opp")
    _assert_eq(leg["latest_devfreq"]["mhz"], 903, "legacy mhz")
    _assert_eq(leg["latest_tgpu_c"], 39, "legacy Tgpu")
    print("  [4/12] legacy devfreq parser ... OK")

    # 4) IFPC off + skipped parser/eval
    ifpc_off_text = (
        "==== Adreno 750 WDDM 2.7 KMD v1.2.6.1 (SM8650 OPD2404 DPU10 + UMD) ====\n"
        "hw: [gate] entry GmuStageMax=5 (0=skip,...) EnableRuntimeIfpc=0\n"
        "hw: Runtime IFPC registry EnableRuntimeIfpc=0 (default 0/OFF)\n"
        "hw: HFI FEATURE_IFPC skipped (g_IfpcEnabled=FALSE, GMU IFPC stays disabled)\n"
        "hw: Adreno 750 READY (CHIP_ID=43051401 CB0(A)+CB1+GMU+SQE+ZAP hw_rings=4 ifpc=0)\n"
        "hw: devfreq simple_ondemand busy=2% Tgpu=41C cool=0 -> opp=0 (231MHz)\n"
    )
    parsed_off = parse_adreno_log(ifpc_off_text)
    _assert_eq(parsed_off["ifpc"]["skipped_count"], 1, "IFPC skipped count")
    _assert(parsed_off["ifpc"]["fw_accepted"] is False, "IFPC fw accepted false when skipped")
    res_off = analyze_payload({
        **_synthetic_payload(),
        "reg": {"EnableRuntimeIfpc": 0, "EnableDpu10Mpo": 0},
        "adreno": {"exists": 1, "size": 100, "mtime": "t", "text": ifpc_off_text + "\n" + payload["adreno"]["text"]},
    })
    _assert_eq(_row_status(res_off, "ifpc_runtime"), "PASS", "IFPC off eval PASS")
    # IFPC on but declined -> FAIL
    declined_text = (
        "hw: Runtime IFPC registry EnableRuntimeIfpc=1 (default 0/OFF)\n"
        "hw: HFI FEATURE_IFPC send {9,1,1680}\n"
        "hw: A750 HFI FEATURE_IFPC declined, continuing without IFPC\n"
        "hw: stage 20 A750 GMU/START/DCVS/OOB/GX OK ifpc_fw=0 runtime_ifpc=0\n"
    )
    parsed_dec = parse_adreno_log(declined_text)
    _assert(parsed_dec["ifpc"]["fw_accepted"] is False, "declined not accepted")
    res_dec2 = analyze_payload({
        **_synthetic_payload(),
        "reg": {"EnableRuntimeIfpc": 1, "EnableDpu10Mpo": 1},
        "adreno": {"exists": 1, "size": 100, "mtime": "t", "text": declined_text},
    })
    _assert_eq(_row_status(res_dec2, "ifpc_runtime"), "FAIL", "IFPC declined eval FAIL")
    print("  [5/12] IFPC on/off/declined parser + evaluator ... OK")

    # 5) S0ix warm wake health: warm PASS, cold recovered PASS/WARN, failure FAIL
    res_happy = analyze_payload(payload)
    _assert_eq(_row_status(res_happy, "s0ix_warm_wake"), "PASS", "S0ix warm PASS")
    cold_text = (
        payload["adreno"]["text"] + "\n"
        "disp: S0ix low-power: VSync paused, timer res released, GPU->F2\n"
        "disp: S0ix COLD WAKE: DPU10 lost ctlAct=0 fetch=0 dsc=0 master=0 intfEn=0/0 mux=0/0 htot=0/0 vtot=0/0\n"
        "disp: S0ix COLD WAKE diag vigSz=0/0/0/0 vigFmt=0/0/0/0 lmSz=0/0/0/0 dscFlow=0/0 split=0\n"
        "disp: S0ix COLD WAKE: re-powering DSI0/1 PHY/PLL/hosts (120Hz-class snapshot)\n"
        "disp: S0ix DPU10 recovery OK hz=120 htotal=100 vtotal=50 dsi=1 pps=1 hwGamma=1\n"
        "disp: S0ix resume: GPU->F0\n"
    )
    _assert_eq(parse_adreno_log(cold_text)["s0ix"]["cold_wake_count"], 1, "S0ix cold wake unique count")
    res_cold = analyze_payload({
        **payload, "adreno": {"exists": 1, "size": 200, "mtime": "t", "text": cold_text},
    })
    _assert_eq(_row_status(res_cold, "s0ix_warm_wake"), "PASS", "S0ix cold recovered PASS")
    fail_text = (
        payload["adreno"]["text"] + "\n"
        "disp: S0ix COLD WAKE: DPU10 lost ctlAct=0 fetch=0 dsc=0 master=0 intfEn=0/0 mux=0/0 htot=0/0 vtot=0/0\n"
        "disp: S0ix DPU10 recovery post-check STILL LOST ctlAct=0 fetch=0 intfEn=0/0 htot=0 vtot=0\n"
    )
    parsed_fail = parse_adreno_log(fail_text)
    _assert_eq(parsed_fail["s0ix"]["failure_count"], 1, "S0ix failure count")
    res_fail = analyze_payload({
        **payload, "adreno": {"exists": 1, "size": 200, "mtime": "t", "text": fail_text},
    })
    _assert_eq(_row_status(res_fail, "s0ix_warm_wake"), "FAIL", "S0ix failure FAIL")
    print("  [6/12] S0ix warm/cold/failure health logic ... OK")

    # 6) Iris idle power-off parser/eval
    ip = parse_iris_log(payload["iris"]["text"])
    _assert_eq(ip["core_init_count"], 2, "iris init count")
    _assert_eq(ip["core_deinit_count"], 2, "iris deinit count")
    _assert(ip["idle_power_off"] is True, "iris idle power off")
    _assert_eq(ip["leaked_core_count"], 0, "iris leaked")
    _assert_eq(_row_status(res_happy, "iris_idle_power_off"), "PASS", "iris eval PASS")
    active_iris = (
        "IRIS_CORE_INIT: rc=0x00000000 state=2 fw=1.0.0\n"
        "IRIS_HFI_INIT: rc=0x00000000 state=2 fw=1.0.0\n"
        "IRIS_CORE_DEINIT: idle power-off ok\n"
        "IRIS_CORE_INIT: rc=0x00000000 state=2 fw=1.0.0\n"
        "IRIS_OPEN: slot=1 codec=0 1920x1080 zc=1\n"
    )
    act = parse_iris_log(active_iris)
    _assert_eq(act["last_core_event"], "INIT", "iris last init")
    _assert_eq(act["leaked_core_count"], 1, "iris leaked 1")
    res_act = analyze_payload({
        **payload, "iris": {"exists": 1, "size": 100, "mtime": "t", "text": active_iris},
    })
    _assert_eq(_row_status(res_act, "iris_idle_power_off"), "FAIL", "iris active FAIL")
    res_noiris = analyze_payload({
        **payload, "iris": {"exists": 0, "size": 0, "mtime": "", "text": ""},
    })
    _assert_eq(_row_status(res_noiris, "iris_idle_power_off"), "WARN", "iris missing WARN")
    print("  [7/12] Iris VPU idle power-off parser/evaluator ... OK")

    # 7) Battery telemetry: healthy charging / stuck / full / abnormal drain
    b = res_happy["battery"]
    _assert_eq(b["pct"], 55, "battery pct")
    _assert(b["ac_online"] is True and b["charging"] is True and b["discharging"] is False, "battery state flags")
    _assert_eq(b["voltage_mv"], 4125, "battery voltage")
    _assert_eq(b["charge_rate_mw"], 18500, "battery charge rate")
    _assert_eq(b["discharge_rate_mw"], 0, "battery discharge rate")
    _assert_eq(b["remaining_mwh"], 2840, "battery remaining")
    _assert_eq(b["full_mwh"], 5160, "battery full")
    _assert_eq(b["design_mwh"], 5200, "battery design")
    _assert(b["stuck_charging"] is False and b["charging_ok"] is True, "healthy charging not stuck")
    _assert_eq(_row_status(res_happy, "stuck_charging"), "PASS", "stuck PASS healthy")
    _assert_eq(_row_status(res_happy, "idle_drain"), "PASS", "drain PASS healthy")

    stuck_payload = {
        **payload,
        "battery_win32": ["BAT1|Dual-cell Battery|6|60|3800|300|0|2"],
        "battery_status": [
            "PowerOnline=True|Charging=True|Discharging=False|Voltage=4100|ChargeRate=0|"
            "DischargeRate=0|RemainingCapacity=3100|Critical=False|Rate=0",
        ],
        "battery_status2": [
            "PowerOnline=True|Charging=True|Discharging=False|Voltage=4100|ChargeRate=0|"
            "DischargeRate=0|RemainingCapacity=3100|Critical=False|Rate=0",
        ],
        "battery_win32_2": ["BAT1|60|6"],
    }
    res_stuck = analyze_payload(stuck_payload)
    _assert(res_stuck["battery"]["stuck_charging"] is True, "stuck charging detected")
    _assert_eq(_row_status(res_stuck, "stuck_charging"), "FAIL", "stuck check FAIL")

    full_payload = {
        **payload,
        "battery_win32": ["BAT1|Dual-cell Battery|3|100|3800|71582788|0|2"],
        "battery_status": [
            "PowerOnline=True|Charging=False|Discharging=False|Voltage=4350|ChargeRate=0|"
            "DischargeRate=0|RemainingCapacity=5160|Critical=False|Rate=0",
        ],
        "battery_status2": [
            "PowerOnline=True|Charging=False|Discharging=False|Voltage=4350|ChargeRate=0|"
            "DischargeRate=0|RemainingCapacity=5160|Critical=False|Rate=0",
        ],
        "battery_win32_2": ["BAT1|100|3"],
    }
    res_full = analyze_payload(full_payload)
    _assert_eq(_row_status(res_full, "stuck_charging"), "PASS", "full AC not stuck")

    drain_payload = {
        **payload,
        "battery_win32": ["BAT1|Dual-cell Battery|1|70|3800|120|0|1"],
        "battery_status": [
            "PowerOnline=False|Charging=False|Discharging=True|Voltage=3900|ChargeRate=0|"
            "DischargeRate=18000|RemainingCapacity=3600|Critical=False|Rate=-18000",
        ],
        "battery_status2": [
            "PowerOnline=False|Charging=False|Discharging=True|Voltage=3895|ChargeRate=0|"
            "DischargeRate=18000|RemainingCapacity=3590|Critical=False|Rate=-18000",
        ],
        "battery_win32_2": ["BAT1|69|1"],
        "cpu_load": 8.0,
    }
    res_drain = analyze_payload(drain_payload)
    _assert(res_drain["battery"]["abnormal_drain"] is True, "abnormal drain detected")
    _assert(res_drain["battery"]["idle_drain"] is True, "idle drain detected")
    _assert_eq(_row_status(res_drain, "idle_drain"), "FAIL", "idle drain FAIL")

    highload_payload = {**drain_payload, "cpu_load": 65.0}
    res_highload = analyze_payload(highload_payload)
    _assert(res_highload["battery"]["high_load_drain"] is True, "high load drain flagged")
    _assert_eq(_row_status(res_highload, "idle_drain"), "WARN", "high load drain WARN")

    moderate_payload = {
        **drain_payload,
        "battery_status": [
            "PowerOnline=False|Charging=False|Discharging=True|Voltage=3900|ChargeRate=0|"
            "DischargeRate=6000|RemainingCapacity=3600|Critical=False|Rate=-6000",
        ],
        "battery_status2": [
            "PowerOnline=False|Charging=False|Discharging=True|Voltage=3898|ChargeRate=0|"
            "DischargeRate=6000|RemainingCapacity=3595|Critical=False|Rate=-6000",
        ],
    }
    res_mod = analyze_payload(moderate_payload)
    _assert(res_mod["battery"]["abnormal_drain"] is False, "moderate drain not flagged")
    _assert_eq(_row_status(res_mod, "idle_drain"), "PASS", "moderate drain PASS")
    print("  [8/12] battery telemetry (charging/stuck/full/drain) ... OK")

    # 8) powercfg /a English + Chinese available/unavailable
    en_avail = parse_powercfg_a(payload["powercfg_a"])
    _assert(en_avail["s0_lpi_available"] is True, "powercfg EN available")
    _assert(en_avail["network_connected"] is True, "powercfg network connected")
    en_unavail = parse_powercfg_a([
        "The following sleep states are available on this system:",
        "    Hibernate",
        "The following sleep states are not available on this system:",
        "    Standby (S0 Low Power Idle)",
        "    Standby (S1)",
    ])
    _assert(en_unavail["s0_lpi_available"] is False, "powercfg EN unavailable")
    zh_avail = parse_powercfg_a([
        "此系统上有以下睡眠状态:",
        "    待机 (S0 低电量待机)",
        "    休眠",
        "此系统上没有以下睡眠状态:",
        "    待机 (S1)",
    ])
    _assert(zh_avail["s0_lpi_available"] is True, "powercfg ZH available")
    zh_unavail = parse_powercfg_a([
        "此系统上有以下睡眠状态:",
        "    休眠",
        "此系统上没有以下睡眠状态:",
        "    待机 (S0 低电量待机)",
    ])
    _assert(zh_unavail["s0_lpi_available"] is False, "powercfg ZH unavailable")
    print("  [9/12] powercfg /a parser (EN/ZH available/unavailable) ... OK")

    # 9) System events parser/evaluator
    ev_happy = parse_events(payload)
    _assert_eq(len(ev_happy["kernel_power"]), 4, "KP rows")
    _assert_eq(ev_happy["kp_sleep"], 2, "KP sleep")
    _assert_eq(ev_happy["kp_resume"], 2, "KP resume")
    _assert_eq(_row_status(res_happy, "modern_standby_s0_lpi"), "PASS", "S0 LPI PASS")
    _assert_eq(_row_status(res_happy, "system_whea"), "PASS", "WHEA PASS")
    _assert_eq(_row_status(res_happy, "kernel_power"), "PASS", "KP PASS")
    bad_events = {
        **payload,
        "whea": ["12-29 21:00:00|18|Microsoft-Windows-WHEA-Logger|A fatal hardware error has occurred."],
        "bugcheck": ["12-29 21:01:00|1001|Microsoft-Windows-WER-SystemErrorReporting|The computer restarted after a bugcheck."],
        "tdr": ["12-29 21:02:00|4101|Display|Display driver stopped responding and has recovered."],
        "kernel_power": ["12-29 21:03:00|41|The system has rebooted without cleanly shutting down first."],
        "minidumps_since_boot": ["122926-12345-01.dmp|1048576|2026-12-29 21:01:05"],
    }
    res_bad_ev = analyze_payload(bad_events)
    _assert_eq(_row_status(res_bad_ev, "system_whea"), "FAIL", "WHEA FAIL")
    _assert_eq(_row_status(res_bad_ev, "system_bugcheck"), "FAIL", "BugCheck FAIL")
    _assert_eq(_row_status(res_bad_ev, "display_tdr"), "FAIL", "TDR FAIL")
    _assert_eq(_row_status(res_bad_ev, "kernel_power"), "FAIL", "KP41 FAIL")
    _assert_eq(_row_status(res_bad_ev, "minidump"), "FAIL", "minidump FAIL")
    print("  [10/12] System event log (WHEA/BugCheck/TDR/Kernel-Power) ... OK")

    # 10) End-to-end summary / scorecard
    sm = res_happy["summary"]
    _assert_eq(sm["overall"], "PASS", "happy overall PASS")
    _assert_eq(sm["counts"]["FAIL"], 0, "happy no FAIL")
    _assert_eq(sm["counts"]["WARN"], 0, "happy no WARN")
    _assert(sm["score_pct"] == 100.0, "happy score 100")
    table = render_scorecard(res_happy, meta={"ip": "192.168.31.8", "computer": "CAIHONG-TEST",
                                              "ts": "t", "boot_time": "b", "uptime_h": 1.0,
                                              "elapsed_s": 0.1}, verbose=True)
    _assert("Power / Battery / Thermal / S0ix Scorecard" in table, "table header")
    _assert("Overall: PASS" in table, "table overall")
    _assert("devfreq_opp_mhz" in table and "s0ix_warm_wake" in table, "table rows")
    _assert("Issues: none" in table, "table no issues")
    _assert(render_scorecard(res_drain, verbose=False).find("Issues:") >= 0, "issues rendered")
    print("  [11/12] summary/scorecard render + status aggregation ... OK")

    # 11) Degraded payload scorecard still renders and marks WARN/FAIL
    degraded = {
        **payload,
        "reg": {"EnableRuntimeIfpc": 1, "EnableDpu10Mpo": 0},
        "adreno": {"exists": 1, "size": 100, "mtime": "t", "text": "hw: PoFx F2 vote failed -> latched F2 MMIO guard\n"},
        "iris": {"exists": 1, "size": 100, "mtime": "t", "text": active_iris},
        "powercfg_a": ["The following sleep states are not available on this system:", "    Standby (S0 Low Power Idle)"],
    }
    res_deg = analyze_payload(degraded)
    _assert_eq(res_deg["summary"]["overall"], "FAIL", "degraded overall FAIL")
    deg_table = render_scorecard(res_deg, meta={"ip": "x"}, verbose=False)
    _assert("Overall: FAIL" in deg_table, "degraded overlay")
    _assert("FAIL" in deg_table and "WARN" in deg_table, "degraded has WARN/FAIL")
    print("  [12/12] degraded payload scorecard ... OK")

    print("[self-test] ALL 12 checks PASSED")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="OnePlus Pad Pro WoA Power/Battery/Thermal/S0ix verifier (stdlib, proxy bypass)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Examples:\n"
            "  %(prog)s --self-test\n"
            "  %(prog)s --ip 192.168.31.8\n"
            "  %(prog)s --ip 192.168.31.8 --verbose\n"
            "  %(prog)s            # try default 192.168.31.8, then auto-scan\n"
        ),
    )
    ap.add_argument("--ip", help="tablet IP (default: try 192.168.31.8, then scan 192.168.31.1..254:8765)")
    ap.add_argument("--verbose", action="store_true", help="print full details and raw log/event evidence")
    ap.add_argument("--self-test", action="store_true", help="run offline synthetic parser/evaluator tests")
    args = ap.parse_args()
    if args.self_test:
        return run_self_test()
    ip = resolve_tablet(args.ip)
    return run_live(ip, verbose=args.verbose)


if __name__ == "__main__":
    raise SystemExit(main())