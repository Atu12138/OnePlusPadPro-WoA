#!/usr/bin/env python3
"""
deploy_woa_suite.py - OnePlus Pad Pro (caihong / OPD2404) WoA driver health
self-check and batch deployment helper (Python 3 stdlib only, proxy bypassed).

Tablet side: the HTTP service on port 8765 accepts a raw PowerShell script as
the POST body and requires the header `X-Tok: c41h0ng`.

Usage:
  python3 scripts/deploy_woa_suite.py --scan
  python3 scripts/deploy_woa_suite.py --status [--ip 192.168.31.8]
  python3 scripts/deploy_woa_suite.py --deploy safe-all
  python3 scripts/deploy_woa_suite.py --deploy QcomUsb,NovatekTouch --ip 192.168.31.8

Safety guardrails (defaults):
  * QcomPower: if the service is running, NEVER run online `/install` hot
    restart. The package is only staged (extracted + pnputil /add-driver
    without /install) and a reboot is requested to take effect.
  * Adreno750: if the device is disabled / not OK, it is NOT overwritten;
    deployment is skipped with the exact Device Status/ProblemCode.
  * WinShengGptGuard: boot-start DiskDrive GPT filter, cannot be hot-restarted;
    staged only with a reboot reminder.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import functools
import hashlib
import http.server
import json
import os
import re
import secrets
import socket
import sys
import tempfile
import threading
import time
import unicodedata
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DIST_DRIVERS = ROOT / "dist" / "drivers"

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
SUBNET_PREFIX = "192.168.31."
SCAN_TIMEOUT = 0.35
STATUS_TIMEOUT = 60
DEPLOY_TIMEOUT = 300

DRIVER_ORDER = [
    "SM8550Perf",
    "ShengKeys",
    "QcomPower",
    "CaihongPogo",
    "CaihongAudio",
    "QcomUsb",
    "QcomBt7850",
    "NovatekTouch",
    "WinShengGptGuard",
    "QcomSensors",
    "QcomCamera",
    "QcomIris",
    "Adreno750",
]

DRIVER_SPECS = {
    "SM8550Perf": {
        "device": r"ACPI\CAIH0001\0",
        "logs": ["sm8550_perf.log", "sm8550_sleep.log"],
    },
    "ShengKeys": {
        "device": r"ACPI\CAIH0002\0",
        "logs": ["winsheng_keys.log"],
    },
    "QcomPower": {
        "device": r"ACPI\CAIH0003\0",
        "logs": ["winsheng_pwr.log", "caihong_adsp_otg.log", "caihong_backlight.log"],
    },
    "CaihongPogo": {
        "device": r"ACPI\CAIH0004\0",
        "logs": ["caihong_pogo.log"],
    },
    "CaihongAudio": {
        "device": r"ACPI\CAIH0005\0",
        "logs": ["caihong_audio.log"],
    },
    "QcomUsb": {
        "device": r"ACPI\CAIH0006\0",
        "logs": ["winsheng_usb.log"],
    },
    "QcomBt7850": {
        "device": r"ACPI\CAIH0007\0",
        "logs": ["winsheng_bt.log"],
    },
    "NovatekTouch": {
        "device": r"ACPI\NVTK3653\0",
        "logs": ["winsheng_touch.log"],
    },
    "WinShengGptGuard": {
        "device": None,
        "logs": [],
    },
    "QcomSensors": {
        "device": r"ROOT\QCOMSENSORS\0000",
        "logs": ["caihong_sensors.log", "caihong_sensors_live.log"],
    },
    "QcomCamera": {
        "device": r"ROOT\QCOMCAMERA\0000",
        "logs": ["caihong_cam.log", "winsheng_cam.log"],
    },
    "QcomIris": {
        "device": r"ROOT\QCOMIRIS\0000",
        "logs": ["winsheng_iris.log"],
    },
    "Adreno750": {
        "device": r"ACPI\QCOM0750\0",
        "logs": [r"C:\Users\Public\adreno750.log", "adreno750_crash.log", "adreno750.prev.log"],
    },
}

STATUS_MARKER_RE = re.compile(r"__WQC_STATUS_B64__([A-Za-z0-9+/=]+)__END__")
DEPLOY_MARKER_RE = re.compile(r"__WQC_DEPLOY_B64__([A-Za-z0-9+/=]+)__END__")
PROBE_MARKER = "WQC_PROBE_OK"

PROBLEM_SYMBOLS = {
    0: "CM_PROB_NONE",
    1: "CM_PROB_NOT_CONFIGURED",
    3: "CM_PROB_OUT_OF_MEMORY",
    10: "CM_PROB_FAILED_START",
    14: "CM_PROB_NEED_RESTART",
    18: "CM_PROB_REINSTALL",
    22: "CM_PROB_DISABLED",
    28: "CM_PROB_FAILED_INSTALL",
    31: "CM_PROB_FAILED_ADD",
    37: "CM_PROB_FAILED_DRIVER_ENTRY",
    39: "CM_PROB_DRIVER_FAILED_LOAD",
    43: "CM_PROB_DRIVER_FAILED_PRIOR_UNLOAD",
    52: "CM_PROB_UNSIGNED_DRIVER",
}


def problem_label(problem) -> str:
    if problem is None:
        return "-"
    s = str(problem).strip()
    if not s:
        return "-"
    if s in ("FILTER_OK", "FILTER_MISSING", "NO_PNP_NODE"):
        return s
    if s.startswith("CM_PROB_"):
        return s
    try:
        num = int(s, 0)
    except ValueError:
        return s
    return PROBLEM_SYMBOLS.get(num, f"CODE_{num}")


# --------------------------------------------------------------------------
# HTTP helpers (all requests force ProxyHandler({}) to bypass system proxies)
# --------------------------------------------------------------------------
def _opener() -> urllib.request.OpenerDirector:
    return urllib.request.build_opener(urllib.request.ProxyHandler({}))


def tablet_post(ip: str, ps_script: str, timeout: float = 60) -> str:
    url = f"http://{ip}:{TABLET_PORT}/"
    data = ps_script.encode("utf-8")
    req = urllib.request.Request(
        url,
        data=data,
        method="POST",
        headers={
            "X-Tok": API_TOKEN,
            "Content-Type": "text/plain; charset=utf-8",
            "Connection": "close",
        },
    )
    with _opener().open(req, timeout=timeout) as resp:
        raw = resp.read()
    return raw.decode("utf-8", errors="replace")


def probe_tablet(ip: str, timeout: float = 4.0) -> bool:
    script = "& { Write-Output '%s' }" % PROBE_MARKER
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
        results = list(ex.map(lambda ip: (ip, probe_tablet(ip, timeout=4.0)), open_hosts))
    for ip, ok in results:
        if ok:
            alive.append(ip)
    return alive


def resolve_tablet(ip_arg: str | None, verbose: bool = True) -> str:
    if ip_arg:
        return ip_arg
    if verbose:
        print(f"[*] 扫描 {SUBNET_PREFIX}1..254:{TABLET_PORT} ...", flush=True)
    found = scan_tablets()
    if not found:
        raise SystemExit(
            f"[ERROR] 未在 {SUBNET_PREFIX}1..254:{TABLET_PORT} 发现可用平板（可先 --scan 或 --ip 指定）"
        )
    if verbose:
        print(f"[+] 发现平板: {', '.join(found)}", flush=True)
    return found[0]


# --------------------------------------------------------------------------
# Local dist metadata
# --------------------------------------------------------------------------
def parse_inf_driverver(inf_path: Path) -> str:
    try:
        text = inf_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""
    m = re.search(r"(?im)^\s*DriverVer\s*=\s*[^,\r\n]+,\s*([0-9][0-9.]*)", text)
    return m.group(1).strip() if m else ""


def local_driver_info(name: str) -> dict | None:
    d = DIST_DRIVERS / name
    if not d.is_dir():
        return None
    infs = sorted(d.glob("*.inf"))
    syss = sorted(d.glob("*.sys"))
    if not infs:
        return None
    return {
        "dir": d,
        "inf": infs[0],
        "version": parse_inf_driverver(infs[0]),
        "sys": syss[0] if syss else None,
    }


def ver_tuple(v: str) -> tuple[int, ...]:
    parts = [int(x) for x in re.findall(r"\d+", v or "")][:4]
    while len(parts) < 4:
        parts.append(0)
    return tuple(parts)


def compare_versions(online: str, local: str) -> str:
    if not online or not local:
        return "UNKNOWN"
    a, b = ver_tuple(online), ver_tuple(local)
    if a == b:
        return "SAME"
    return "LOCAL_NEW" if b > a else "ONLINE_NEW"


# --------------------------------------------------------------------------
# Tablet-status PowerShell (fast path: registry + Get-Service + single CIM PnP
# query + log tails; avoids slow Win32_SystemDriver / per-device CIM queries)
# --------------------------------------------------------------------------
STATUS_PS_TEMPLATE = r"""
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $wqcNames = @(@@NAMES@@)
  $wqcIds = @{
@@IDS@@
  }
  $wqcLogs = @{
@@LOGS@@
  }
  $wqcPnp = @{}
  foreach ($wqcE in @(Get-CimInstance Win32_PnPEntity)) {
    if ($wqcE.DeviceID) { $wqcPnp[[string]$wqcE.DeviceID] = $wqcE }
  }
  $wqcUpper = ''
  try {
    $wqcCls = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}'
    $wqcUpper = @($wqcCls.UpperFilters) -join ','
  } catch {}
  $wqcOut = @()
  foreach ($wqcN in $wqcNames) {
    $wqcSvc = Get-Service -Name $wqcN -ErrorAction SilentlyContinue
    $wqcState = if ($wqcSvc) { $wqcSvc.Status.ToString() } else { 'MISSING' }
    $wqcReg = Get-ItemProperty ('HKLM:\SYSTEM\CurrentControlSet\Services\' + $wqcN) -ErrorAction SilentlyContinue
    $wqcImage = ''
    if ($wqcReg -and $wqcReg.ImagePath) { $wqcImage = [string]$wqcReg.ImagePath }
    $wqcResolved = $wqcImage -replace '^\\SystemRoot\\','C:\Windows\' -replace '^SystemRoot\\','C:\Windows\' -replace '^\\\?\?\\',''
    if ($wqcResolved -and ($wqcResolved -notmatch '^[A-Za-z]:')) { $wqcResolved = 'C:\Windows\' + $wqcResolved }
    $wqcVer = ''
    $wqcVsrc = ''
    if ($wqcResolved -and (-not (Test-Path -LiteralPath $wqcResolved))) { $wqcVsrc = 'bin-missing' }
    if ($wqcResolved -and (Test-Path -LiteralPath $wqcResolved)) {
      $wqcDir = Split-Path -Parent $wqcResolved
      $wqcInf = Get-ChildItem -LiteralPath $wqcDir -Filter *.inf -ErrorAction SilentlyContinue | Select-Object -First 1
      if ($wqcInf) {
        $wqcM = Select-String -LiteralPath $wqcInf.FullName -Pattern 'DriverVer\s*=\s*[^,]+,\s*([0-9][0-9.]*)' | Select-Object -First 1
        if ($wqcM) { $wqcVer = $wqcM.Matches[0].Groups[1].Value; $wqcVsrc = 'active-inf' }
      }
      if (-not $wqcVer) {
        $wqcLeaf = Split-Path -Leaf $wqcResolved
        $wqcRoot = 'C:\Windows\System32\DriverStore\FileRepository'
        $wqcHash = ''
        try { $wqcHash = (Get-FileHash -LiteralPath $wqcResolved -Algorithm SHA256).Hash } catch {}
        $wqcCands = @(Get-ChildItem -LiteralPath $wqcRoot -Directory -Filter ($wqcN.ToLower() + '.inf_*') -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending)
        foreach ($wqcC in $wqcCands) {
          $wqcCsys = Join-Path $wqcC.FullName $wqcLeaf
          if (Test-Path -LiteralPath $wqcCsys) {
            $wqcH = ''
            try { $wqcH = (Get-FileHash -LiteralPath $wqcCsys -Algorithm SHA256).Hash } catch {}
            if ($wqcHash -and $wqcH -and ($wqcH -eq $wqcHash)) {
              $wqcCi = Get-ChildItem -LiteralPath $wqcC.FullName -Filter *.inf -ErrorAction SilentlyContinue | Select-Object -First 1
              if ($wqcCi) {
                $wqcM = Select-String -LiteralPath $wqcCi.FullName -Pattern 'DriverVer\s*=\s*[^,]+,\s*([0-9][0-9.]*)' | Select-Object -First 1
                if ($wqcM) { $wqcVer = $wqcM.Matches[0].Groups[1].Value; $wqcVsrc = 'store-hash-match' }
              }
              break
            }
          }
        }
        if (-not $wqcVer) {
          try {
            $wqcFv = (Get-Item -LiteralPath $wqcResolved).VersionInfo.FileVersion
            if ($wqcFv) {
              $wqcVer = (($wqcFv -replace '\s+', '.') -replace '\.+$', '').Trim('.')
              $wqcVsrc = 'file-version'
            }
          } catch {}
        }
        if (-not $wqcVer -and $wqcCands.Count -gt 0) {
          $wqcCi = Get-ChildItem -LiteralPath $wqcCands[0].FullName -Filter *.inf -ErrorAction SilentlyContinue | Select-Object -First 1
          if ($wqcCi) {
            $wqcM = Select-String -LiteralPath $wqcCi.FullName -Pattern 'DriverVer\s*=\s*[^,]+,\s*([0-9][0-9.]*)' | Select-Object -First 1
            if ($wqcM) { $wqcVer = $wqcM.Matches[0].Groups[1].Value; $wqcVsrc = 'store-newest' }
          }
        }
      }
    }
    $wqcDevId = ''
    if ($wqcIds.ContainsKey($wqcN)) { $wqcDevId = [string]$wqcIds[$wqcN] }
    $wqcStatus = ''
    $wqcProblem = ''
    $wqcDevName = ''
    if ($wqcDevId -and $wqcPnp.ContainsKey($wqcDevId)) {
      $wqcE = $wqcPnp[$wqcDevId]
      $wqcStatus = [string]$wqcE.Status
      $wqcProblem = [string]$wqcE.ConfigManagerErrorCode
      $wqcDevName = [string]$wqcE.Name
    } elseif ($wqcN -eq 'WinShengGptGuard') {
      $wqcInFilter = @($wqcUpper -split ',' | Where-Object { $_ -eq 'WinShengGptGuard' }).Count -gt 0
      if ($wqcInFilter -and $wqcState -eq 'Running') { $wqcStatus = 'OK' }
      elseif ($wqcInFilter) { $wqcStatus = $wqcState }
      else { $wqcStatus = 'Error' }
      $wqcProblem = if ($wqcInFilter) { 'FILTER_OK' } else { 'FILTER_MISSING' }
      $wqcDevName = 'DiskDrive class upper filter'
    } else {
      $wqcStatus = if ($wqcState -eq 'Running') { 'OK' } else { $wqcState }
      $wqcProblem = 'NO_PNP_NODE'
    }
    $wqcLogOut = @()
    if ($wqcLogs.ContainsKey($wqcN)) {
      foreach ($wqcL in @($wqcLogs[$wqcN])) {
        if ($wqcL -match '^[A-Za-z]:') { $wqcLp = $wqcL } else { $wqcLp = Join-Path 'C:\Users\Public' $wqcL }
        if (Test-Path -LiteralPath $wqcLp) {
          $wqcFi = Get-Item -LiteralPath $wqcLp
          $wqcLast = ''
          $wqcText = ''
          try {
            $wqcBytes = [IO.File]::ReadAllBytes($wqcLp)
            if ($wqcBytes.Length -ge 2 -and (($wqcBytes[0] -eq 0xFF -and $wqcBytes[1] -eq 0xFE) -or ($wqcBytes[0] -ne 0 -and $wqcBytes[1] -eq 0))) {
              $wqcText = [Text.Encoding]::Unicode.GetString($wqcBytes)
            } else {
              $wqcText = [Text.Encoding]::UTF8.GetString($wqcBytes)
            }
          } catch { $wqcText = '' }
          $wqcAll = @($wqcText -split "`r?`n")
          $wqcTake = @()
          if ($wqcAll.Count -gt 400) { $wqcTake = $wqcAll[($wqcAll.Count - 400)..($wqcAll.Count - 1)] } else { $wqcTake = $wqcAll }
          $wqcPrintable = 0; $wqcTotal = 0
          foreach ($wqcLine in $wqcTake) {
            foreach ($wqcCh in ([string]$wqcLine).ToCharArray()) {
              $wqcCode = [int]$wqcCh
              $wqcTotal++
              if (($wqcCode -ge 32 -and $wqcCode -lt 127) -or $wqcCode -eq 9) { $wqcPrintable++ }
            }
          }
          $wqcRatio = if ($wqcTotal -gt 0) { $wqcPrintable / $wqcTotal } else { 1.0 }
          if ($wqcRatio -lt 0.85) {
            $wqcLast = '(binary/non-text log; inspect manually)'
          } else {
            for ($wqcI = $wqcTake.Count - 1; $wqcI -ge 0; $wqcI--) {
              $wqcT = (([string]$wqcTake[$wqcI]) -replace '\s+', ' ').Trim()
              if ($wqcT) { $wqcLast = $wqcT; break }
            }
          }
          if ($wqcLast.Length -gt 180) { $wqcLast = $wqcLast.Substring(0, 180) + '...' }
          $wqcLogOut += [PSCustomObject]@{ name = $wqcL; size = $wqcFi.Length; mtime = $wqcFi.LastWriteTime.ToString('MM-dd HH:mm'); line = $wqcLast }
        } else {
          $wqcLogOut += [PSCustomObject]@{ name = $wqcL; size = -1; mtime = ''; line = 'MISSING' }
        }
      }
    }
    $wqcOut += [PSCustomObject]@{
      name = $wqcN
      state = $wqcState
      version = $wqcVer
      vsrc = $wqcVsrc
      image = $wqcImage
      device_id = $wqcDevId
      device_name = $wqcDevName
      status = $wqcStatus
      problem = $wqcProblem
      upper_filters = $wqcUpper
      logs = $wqcLogOut
    }
  }
  $wqcJson = ConvertTo-Json -InputObject @($wqcOut) -Depth 6 -Compress
  $wqcB64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($wqcJson))
  Write-Output ('__WQC_STATUS_B64__' + $wqcB64 + '__END__')
}
"""


def build_status_script() -> str:
    names = ",".join("'" + n + "'" for n in DRIVER_ORDER)
    ids_lines = []
    logs_lines = []
    for n in DRIVER_ORDER:
        spec = DRIVER_SPECS[n]
        if spec["device"]:
            ids_lines.append(f"    '{n}' = '{spec['device']}'")
        logs = ",".join("'" + x + "'" for x in spec["logs"])
        logs_lines.append(f"    '{n}' = @({logs})")
    script = STATUS_PS_TEMPLATE
    script = script.replace("@@NAMES@@", names)
    script = script.replace("@@IDS@@", "\n".join(ids_lines))
    script = script.replace("@@LOGS@@", "\n".join(logs_lines))
    return script.strip() + "\n"


def fetch_status(ip: str) -> list[dict]:
    raw = tablet_post(ip, build_status_script(), timeout=STATUS_TIMEOUT)
    m = STATUS_MARKER_RE.search(raw)
    if not m:
        snippet = raw.strip().replace("\r", " ").replace("\n", " | ")[:500]
        raise RuntimeError(f"平板返回无法解析的状态输出: {snippet}")
    import base64

    data = json.loads(base64.b64decode(m.group(1)).decode("utf-8"))
    if isinstance(data, dict):
        data = [data]
    return data


# --------------------------------------------------------------------------
# Status rendering
# --------------------------------------------------------------------------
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


def pick_log(row: dict) -> tuple[str, str]:
    logs = row.get("logs") or []
    if not logs:
        return "-", "-"
    chosen = None
    for lg in logs:
        if lg.get("size", -1) >= 0 and lg.get("line") not in ("", "MISSING"):
            chosen = lg
            break
    if chosen is None:
        chosen = logs[0]
    extra = ""
    if chosen.get("size", -1) >= 0 and chosen.get("line") == "":
        line = "(empty)"
    else:
        line = chosen.get("line") or "(empty)"
    # mention crash log if present for Adreno750
    for lg in logs:
        if "crash" in lg.get("name", "") and lg.get("size", -1) >= 0:
            extra = " [+crash.log]"
            break
    name = chosen.get("name", "-")
    if chosen.get("size", -1) >= 0:
        head = f"{name} ({chosen.get('size')}B {chosen.get('mtime')})"
    else:
        head = f"{name} MISSING"
    return head, line + extra


def render_status(rows: list[dict], ip: str) -> dict:
    by_name = {r["name"]: r for r in rows}
    local_info = {n: local_driver_info(n) for n in DRIVER_ORDER}
    print(f"\n=== WoA 驱动健康自检 @ {ip}:{TABLET_PORT} ({time.strftime('%Y-%m-%d %H:%M:%S')}) ===")
    headers = ["驱动", "在线版本", "本地版本", "服务", "设备状态/ProblemCode", "判定", "关键日志摘要"]
    widths = [17, 10, 10, 8, 34, 11, 74]

    def line(cols: list[str]) -> str:
        return "  ".join(pad_cell(clip_cell(c, w), w) for c, w in zip(cols, widths)).rstrip()

    print(line(headers))
    print("  ".join("-" * w for w in widths))

    ok_svc = 0
    ok_dev = 0
    same_cnt = 0
    updates: list[str] = []
    problems: list[str] = []

    for n in DRIVER_ORDER:
        row = by_name.get(n, {})
        li = local_info[n]
        local_v = li["version"] if li else "MISSING"
        online_v = row.get("version") or "-"
        if not row.get("version") and row.get("vsrc") == "bin-missing":
            online_v = "BIN_MISS"
        state = row.get("state") or "MISSING"
        status = row.get("status") or "-"
        problem = problem_label(row.get("problem"))
        if state == "Running":
            ok_svc += 1
        dev_ok = (status == "OK") and (problem in ("CM_PROB_NONE", "FILTER_OK", "0"))
        if dev_ok:
            ok_dev += 1
        else:
            problems.append(f"{n}({status}/{problem})")
        cmp = compare_versions("" if online_v in ("-", "BIN_MISS") else online_v, local_v)
        if cmp == "SAME":
            same_cnt += 1
            verdict = "UP-TO-DATE"
        elif cmp == "LOCAL_NEW":
            verdict = "LOCAL-NEW"
            updates.append(f"{n} {online_v}->{local_v}")
        elif cmp == "ONLINE_NEW":
            verdict = "ONLINE-NEW"
        elif state == "MISSING":
            verdict = "NO-SERVICE"
        else:
            verdict = "VER-UNKNOWN"
        if state != "Running" and n not in ("WinShengGptGuard",) and "NO-SERVICE" not in verdict:
            verdict = "SVC-" + state.upper()

        log_head, log_line = pick_log(row)
        dev_text = f"{status}/{problem}"
        cols = [
            n,
            online_v,
            local_v,
            state,
            dev_text,
            verdict,
            clip_cell(f"{log_head}: {log_line}", widths[6]),
        ]
        print(line(cols))

    print(
        f"\n汇总: 服务运行 {ok_svc}/{len(DRIVER_ORDER)} | 设备状态 OK {ok_dev}/{len(DRIVER_ORDER)}"
        f" | 版本一致 {same_cnt}/{len(DRIVER_ORDER)}"
    )
    if updates:
        print("待更新: " + ", ".join(updates))
    if problems:
        print("异常设备: " + ", ".join(problems))
    return {"ok_svc": ok_svc, "ok_dev": ok_dev, "same": same_cnt, "updates": updates}


# --------------------------------------------------------------------------
# Deploy: package -> temporary local HTTP server -> tablet download+stage/install
# --------------------------------------------------------------------------
DEPLOY_PS_TEMPLATE = r"""
& {
  $wqcDriver = '@@DRIVER@@'
  $wqcMode = '@@MODE@@'
  $wqcUrl = '@@URL@@'
  $wqcSha = '@@SHA@@'
  $wqcStageRoot = 'C:\WinCaihong\staging'
  $wqcStageDir = Join-Path $wqcStageRoot $wqcDriver
  $wqcZip = Join-Path $env:TEMP ($wqcDriver + '_wqc.zip')
  $wqcResult = ''
  try {
    New-Item -ItemType Directory -Force -Path $wqcStageRoot | Out-Null
    if (Test-Path -LiteralPath $wqcStageDir) { Remove-Item -LiteralPath $wqcStageDir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $wqcStageDir | Out-Null
    $wqcWc = New-Object System.Net.WebClient
    $wqcWc.Proxy = $null
    $wqcWc.DownloadFile($wqcUrl, $wqcZip)
    $wqcGot = (Get-FileHash -LiteralPath $wqcZip -Algorithm SHA256).Hash.ToLower()
    if ($wqcGot -ne $wqcSha) { throw ('sha256 mismatch: ' + $wqcGot) }
    Expand-Archive -LiteralPath $wqcZip -DestinationPath $wqcStageDir -Force
    $wqcInf = Get-ChildItem -LiteralPath $wqcStageDir -Filter *.inf -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $wqcInf) { throw 'no .inf file found after extract' }
    $wqcPArgs = @('/add-driver', $wqcInf.FullName)
    if ($wqcMode -eq 'install') { $wqcPArgs += '/install' }
    $wqcOut = (& "$env:SystemRoot\System32\pnputil.exe" @wqcPArgs 2>&1 | Out-String)
    $wqcRc = $LASTEXITCODE
    $wqcText = (($wqcOut -replace '\s+', ' ').Trim())
    if ($wqcText.Length -gt 500) { $wqcText = $wqcText.Substring(0, 500) }
    $wqcResult = 'OK|' + $wqcDriver + '|' + $wqcMode + '|' + $wqcRc + '|' + $wqcText
  } catch {
    $wqcMsg = (($_.Exception.Message -replace '\s+', ' ').Trim())
    $wqcResult = 'ERR|' + $wqcDriver + '|' + $wqcMode + '|1|' + $wqcMsg
  } finally {
    Remove-Item -LiteralPath $wqcZip -Force -ErrorAction SilentlyContinue
  }
  $wqcB64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($wqcResult))
  Write-Output ('__WQC_DEPLOY_B64__' + $wqcB64 + '__END__')
}
"""


def build_deploy_script(driver: str, mode: str, url: str, sha256: str) -> str:
    return (
        DEPLOY_PS_TEMPLATE.replace("@@DRIVER@@", driver)
        .replace("@@MODE@@", mode)
        .replace("@@URL@@", url)
        .replace("@@SHA@@", sha256)
        .strip()
        + "\n"
    )


def parse_deploy_result(raw: str) -> tuple[str, str, str, str, str]:
    import base64

    m = DEPLOY_MARKER_RE.search(raw)
    if not m:
        snippet = raw.strip().replace("\r", " ").replace("\n", " | ")[:400]
        return "ERR", "?", "?", "1", f"无法解析平板返回: {snippet}"
    text = base64.b64decode(m.group(1)).decode("utf-8", errors="replace")
    parts = text.split("|", 4)
    while len(parts) < 5:
        parts.append("")
    return parts[0], parts[1], parts[2], parts[3], parts[4]


def parse_deploy_targets(spec: str) -> list[str]:
    raw = spec.strip()
    if raw.lower() == "safe-all":
        return list(DRIVER_ORDER)
    name_map = {n.lower(): n for n in DRIVER_ORDER}
    out: list[str] = []
    unknown: list[str] = []
    for part in raw.split(","):
        p = part.strip()
        if not p:
            continue
        canon = name_map.get(p.lower())
        if canon is None:
            unknown.append(p)
        elif canon not in out:
            out.append(canon)
    if unknown:
        raise SystemExit(
            f"[ERROR] 未知驱动: {', '.join(unknown)}\n可用驱动: {', '.join(DRIVER_ORDER)} 或 safe-all"
        )
    if not out:
        raise SystemExit("[ERROR] --deploy 需要驱动列表或 safe-all")
    return out


def local_ip_for(target_ip: str) -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((target_ip, TABLET_PORT))
        return s.getsockname()[0]
    finally:
        s.close()


class _QuietHTTPRequestHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, fmt, *args):  # silence per-request logs
        pass


def build_package_zip(driver: str, driver_dir: Path, out_zip: Path) -> tuple[int, str]:
    total = 0
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for p in sorted(driver_dir.rglob("*")):
            if not p.is_file():
                continue
            if p.name == ".DS_Store":
                continue
            rel = p.relative_to(driver_dir).as_posix()
            zf.write(p, rel)
            total += p.stat().st_size
    digest = hashlib.sha256(out_zip.read_bytes()).hexdigest()
    return total, digest


def choose_deploy_mode(name: str, row: dict, args: argparse.Namespace) -> tuple[str, str]:
    state = row.get("state", "MISSING")
    status = row.get("status", "")
    problem = str(row.get("problem", ""))
    if name == "QcomPower":
        if state == "Running" and not args.allow_hot_qcompower:
            return "stage", (
                "运行中的 QcomPower 仅 stage（pnputil /add-driver 不带 /install），"
                "绝不执行在线 /install 热重启；重启平板后生效"
            )
        return "install", ""
    if name == "Adreno750":
        prob = problem_label(problem)
        disabled = (status != "OK") or ("DISABLED" in prob.upper()) or (str(problem) == "22")
        if disabled and not args.force_disabled_adreno:
            return "skip", (
                f"Adreno750 当前 Device Status={status or '-'} / ProblemCode={prob}，"
                "禁用/异常状态不自动覆盖（已跳过；确认后可用 --force-disabled-adreno 覆盖）"
            )
        return "install", ""
    if name == "WinShengGptGuard":
        return "stage", "WinShengGptGuard 为 Boot 启动磁盘 GPT 过滤驱动，不支持在线热重启；仅 stage，重启后生效"
    return "install", ""


def cmd_deploy(args: argparse.Namespace) -> int:
    targets = parse_deploy_targets(args.deploy)
    missing: list[str] = []
    for name in targets:
        li = local_driver_info(name)
        if li is None or li["sys"] is None:
            missing.append(name)
    if missing:
        raise SystemExit(f"[ERROR] 本地 dist/drivers/ 缺少驱动包: {', '.join(missing)}")

    ip = resolve_tablet(args.ip)
    print(f"[*] 目标平板: {ip}:{TABLET_PORT}")
    print("[*] 预检在线状态（护栏判定）...", flush=True)
    try:
        rows = fetch_status(ip)
    except Exception as e:
        print(f"[ERROR] 读取平板状态失败: {e}", file=sys.stderr)
        return 1
    by_name = {r["name"]: r for r in rows}

    plans: list[tuple[str, str, str]] = []
    for name in targets:
        mode, note = choose_deploy_mode(name, by_name.get(name, {}), args)
        plans.append((name, mode, note))

    print(f"[*] 本次计划 ({len(plans)} 项):")
    for name, mode, note in plans:
        tag = {"install": "INSTALL", "stage": "STAGE", "skip": "SKIP"}[mode]
        print(f"    - {name:17s} [{tag}] {note}".rstrip())

    stage_targets = [p for p in plans if p[1] != "skip"]
    if not stage_targets:
        print("[*] 没有可执行的部署项。")
        return 0

    with tempfile.TemporaryDirectory(prefix="wqc_suite_") as td:
        td_path = Path(td)
        token = secrets.token_hex(4)
        serve_root = td_path / "www"
        dl_dir = serve_root / token
        dl_dir.mkdir(parents=True, exist_ok=True)

        print(f"\n[*] 打包 {len(stage_targets)} 个驱动包 ...", flush=True)
        packages: dict[str, tuple[Path, str, int]] = {}
        for name, _, _ in stage_targets:
            li = local_driver_info(name)
            zpath = dl_dir / f"{name}.zip"
            raw_size, digest = build_package_zip(name, li["dir"], zpath)
            packages[name] = (zpath, digest, raw_size)
            print(f"    {name:17s} v{li['version']:8s} raw={raw_size/1024:8.1f} KiB zip={zpath.stat().st_size/1024:8.1f} KiB sha256={digest[:12]}")

        lan_ip = local_ip_for(ip)
        handler = functools.partial(_QuietHTTPRequestHandler, directory=str(serve_root))
        httpd = http.server.ThreadingHTTPServer(("0.0.0.0", 0), handler)
        port = httpd.server_address[1]
        th = threading.Thread(target=httpd.serve_forever, daemon=True)
        th.start()
        base_url = f"http://{lan_ip}:{port}/{token}"
        print(f"\n[*] 本机临时 HTTP 推送服务: {base_url}/<Driver>.zip (绑定 0.0.0.0:{port})", flush=True)

        results: list[tuple[str, str, int, str]] = []
        up_to_date_names: list[str] = []
        try:
            for name, mode, note in plans:
                if mode == "skip":
                    print(f"\n[SKIP] {name}: {note}")
                    results.append((name, "skip", 0, note))
                    continue
                zpath, digest, _ = packages[name]
                url = f"{base_url}/{zpath.name}"
                print(f"\n[*] {name}: 推送 {zpath.name} ({zpath.stat().st_size/1024:.1f} KiB) -> 平板 ...", flush=True)
                script = build_deploy_script(name, mode, url, digest)
                try:
                    raw = tablet_post(ip, script, timeout=DEPLOY_TIMEOUT)
                    kind, drv, got_mode, rc_s, text = parse_deploy_result(raw)
                except Exception as e:
                    print(f"[FAIL] {name}: 请求失败: {e}")
                    results.append((name, mode, 1, str(e)))
                    continue
                try:
                    rc = int(rc_s)
                except ValueError:
                    rc = 1
                up_to_date = (kind == "OK" and rc == 259)
                ok = (kind == "OK" and rc in (0, 259))
                if up_to_date:
                    print(f"[UP-TO-DATE] {name}: 设备上的驱动程序包已是最新 (rc=259, ERROR_NO_MORE_ITEMS)")
                    up_to_date_names.append(name)
                elif ok and got_mode == "stage":
                    print(f"[STAGED] {name}: 已解压到 C:\\WinCaihong\\staging\\{name} 并加入 DriverStore（未 /install）")
                    print(f"         {note or '重启平板后生效'}")
                elif ok:
                    print(f"[OK] {name}: pnputil /add-driver /install 成功 (rc=0)")
                else:
                    print(f"[FAIL] {name}: {kind} mode={got_mode} rc={rc_s}")
                if text:
                    print(f"         {clip_cell(text, 300)}")
                results.append((name, got_mode or mode, 0 if ok else rc or 1, text))
        finally:
            httpd.shutdown()
            httpd.server_close()

    ok_n = sum(1 for _, m, rc, _ in results if rc == 0 and m in ("install", "stage"))
    staged = [n for n, m, rc, _ in results if rc == 0 and m == "stage"]
    installed = [n for n, m, rc, _ in results if rc == 0 and m == "install" and n not in up_to_date_names]
    failed = [n for n, m, rc, _ in results if rc != 0]
    skipped = [n for n, m, rc, _ in results if m == "skip"]
    print("\n=== 部署汇总 ===")
    print(f"已安装: {', '.join(installed) if installed else '无'}")
    print(f"仅 stage: {', '.join(staged) if staged else '无'}")
    if up_to_date_names:
        print(f"已是最新: {', '.join(up_to_date_names)}")
    if staged:
        print("提示: stage 的驱动需要重启平板后生效（QcomPower 默认不热重启）。")
    if skipped:
        print(f"已跳过: {', '.join(skipped)}")
    if failed:
        print(f"失败: {', '.join(failed)}")
        return 1

    # Post-deploy concise verification
    try:
        print("\n[*] 部署后状态复核 ...", flush=True)
        rows_after = fetch_status(ip)
        render_status(rows_after, ip)
    except Exception as e:
        print(f"[WARN] 部署后状态复核失败: {e}")
    return 0


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------
def main() -> int:
    ap = argparse.ArgumentParser(
        description="OnePlus Pad Pro WoA 驱动健康自检与批量部署工具（纯标准库、绕过系统代理）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="示例:\n"
        "  %(prog)s --scan\n"
        "  %(prog)s --status --ip 192.168.31.8\n"
        "  %(prog)s --deploy safe-all\n"
        "  %(prog)s --deploy QcomPower,Adreno750 --ip 192.168.31.8",
    )
    ap.add_argument("--scan", action="store_true", help=f"扫描 {SUBNET_PREFIX}1..254 的 {TABLET_PORT} 端口并探测平板")
    ap.add_argument("--ip", help="手动指定平板 IP（不指定时自动扫描发现）")
    ap.add_argument("--status", action="store_true", help="输出 13 个核心驱动的在线/本地版本、设备状态与 ProblemCode、关键日志摘要")
    ap.add_argument("--deploy", metavar="DRIVERS", help="部署驱动：逗号分隔驱动名，或 safe-all")
    ap.add_argument(
        "--allow-hot-qcompower",
        action="store_true",
        help="危险覆盖：允许对运行中的 QcomPower 执行在线 /install 热重启（默认禁止，仅 stage）",
    )
    ap.add_argument(
        "--force-disabled-adreno",
        action="store_true",
        help="危险覆盖：允许覆盖处于禁用/异常状态的 Adreno750（默认跳过）",
    )
    args = ap.parse_args()

    if args.status and args.deploy:
        ap.error("--status 与 --deploy 不能同时使用")

    if args.scan and not args.status and not args.deploy:
        print(f"[*] 扫描 {SUBNET_PREFIX}1..254:{TABLET_PORT} ...", flush=True)
        found = scan_tablets()
        if found:
            print("[+] 发现可用平板: " + ", ".join(found))
            return 0
        print("[-] 未发现可用平板")
        return 1

    if args.status:
        ip = resolve_tablet(args.ip)
        try:
            rows = fetch_status(ip)
        except Exception as e:
            print(f"[ERROR] 读取平板状态失败: {e}", file=sys.stderr)
            return 1
        render_status(rows, ip)
        return 0

    if args.deploy:
        return cmd_deploy(args)

    ap.print_help()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
