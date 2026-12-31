#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""test_end_to_end_woa.py — 一键端到端验收矩阵 (Win11 WoA on OnePlus Pad Pro / caihong)

对平板 HTTP PowerShell runner (http://<ip>:8765/run, X-Tok) 执行四个验收章节：

  drivers  — Adreno750 / QcomIris / QcomSensors 驱动版本(对照本地 dist INF)、
             PnP 设备 OK + 服务运行、0 WHEA / 0 BugCheck / 0 TDR / 0 Minidump、
             GPU D3D11 Video Machine 环境变量
  sensors  — WinRT Accelerometer / Gyrometer / LightSensor / SimpleOrientationSensor
  video    — \\\\.\\WinQcomIris 硬件编解码：H.264 / HEVC / VP9 / AV1 解码，
             H.264 / HEVC 编码，ID3D11VideoDevice 7 个 DXVA profile，
             零拷贝 (ZC) 环境 + zc=1 探针，ARM64 & WOW64 MFT 枚举 + MFT DLL/PE 校验
  gpu      — D3D11 3D/Compute 满载、D3D12 Clear/Copy/Fence/Readback、Vulkan、
             OpenCL 3.0 快速健康 + adreno750.log (144Hz DFPS、DSPP Gamma、IFPC、
             MPO 状态、903MHz OPP、异常行/crash.log)

输出清晰的 pass/fail 记分表；全部必选检查通过才 exit 0。
deploy_gpu_media_sensors.py 会解析含 "汇总:" 的行与以 "结论:" 开头的行。
"""

from __future__ import annotations

import argparse
import base64
import concurrent.futures
import json
import math
import pathlib
import re
import socket
import sys
import time
import unicodedata
import urllib.error
import urllib.request
from typing import Any

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
DIST_DRIVERS = REPO_ROOT / "dist" / "drivers"
ALL_SECTIONS = ("drivers", "sensors", "video", "gpu")

EXPECTED_RGBA = "64,128,191,255"
# Legacy: "hw: devfreq simple_ondemand busy=15% Tgpu=41C cool=0 -> opp=11 (903MHz)"
DEVFREQ_RE = re.compile(
    r"devfreq simple_ondemand busy=(\d+)% Tgpu=(-?\d+)C cool=(\d+) -> opp=(\d+) \((\d+)MHz"
)
# v1.2.6.x: "hw: devfreq ondemand opp 4(231MHz)->11(903MHz) busy=42% sub=120/50ms Tgpu=33C cool=0 votes=1200"
DEVFREQ_TRANS_RE = re.compile(
    r"devfreq\s+(?:ondemand|wake|idle)\s+opp\s+(\d+)\((\d+)MHz\)->(\d+)\((\d+)MHz\)"
)
DEVFREQ_BUSY_RE = re.compile(r"busy=(\d+)%")
DEVFREQ_COOL_RE = re.compile(r"cool=(\d+)")
DEVFREQ_TGPU_RE = re.compile(r"Tgpu=(-?\d+)(mC|C)?")
BAD_LOG_RE = re.compile(r"TDR|timeout|watchdog|HANG|WHEA|BUGCHECK|ABORT|reset|crash|fault", re.IGNORECASE)


def _norm_mhz(v: int) -> int:
    """Normalize Hz (903000000) -> MHz (903); already-MHz values pass through."""
    v = int(v)
    return v // 1000000 if v >= 1000000 else v


def parse_devfreq_line(line: str) -> dict[str, Any] | None:
    """Parse legacy or v1.2.6.x devfreq line -> {busy, tgpu(C), cool, opp, mhz} (target OPP/MHz)."""
    if "devfreq" not in line:
        return None
    m = DEVFREQ_RE.search(line)
    if m:
        busy, tgpu_raw, cool, opp, mhz = (
            int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)), int(m.group(5)),
        )
    else:
        m = DEVFREQ_TRANS_RE.search(line)
        if not m:
            return None
        opp = int(m.group(3))
        mhz = _norm_mhz(int(m.group(4)))
        busy, tgpu_raw, cool = 0, 0, 0
    b = DEVFREQ_BUSY_RE.search(line)
    if b:
        busy = int(b.group(1))
    c = DEVFREQ_COOL_RE.search(line)
    if c:
        cool = int(c.group(1))
    t = DEVFREQ_TGPU_RE.search(line)
    if t:
        tv = int(t.group(1))
        if (t.group(2) or "").lower() == "mc" or abs(tv) >= 1000:
            tgpu: int | float = round(tv / 1000.0, 1)
        else:
            tgpu = tv
    else:
        tgpu = tgpu_raw
    return {"busy": busy, "tgpu": tgpu, "cool": cool, "opp": opp, "mhz": mhz}

# ---------------------------------------------------------------------------
# Bitstream fixtures (all 128x128, valid single frames):
#   H.264 : drivers/QcomIris/tools/test_h264_128x128.h (734 B Annex-B, x264)
#   HEVC  : same fixture as scripts/test_iris_decode.py (136 B Annex-B, x265)
#   VP9   : 29 B raw frame (libvpx-vp9, keyframe, IVF frame header stripped)
#   AV1   : 37 B raw frame (libaom-av1, keyframe, IVF frame header stripped)
# ---------------------------------------------------------------------------
B64_H264 = (
    "AAAAAWdCwB7aCBGwEQAAAwABAAADADIPFi6gAAAAAWjODyyAAAABBgX//2zcRem95tlIt5Ys2CDZI+7veDI2NCAtIGNvcmUgMTY1IHIzMjIyIGIzNTYwNWEgLSBILjI2NC9NUEVHLTQgQVZDIGNvZGVjIC0gQ29weWxlZnQgMjAwMy0yMDI1IC0gaHR0cDovL3d3dy52aWRlb2xhbi5vcmcveDI2NC5odG1sIC0gb3B0aW9uczogY2FiYWM9MCByZWY9MSBkZWJsb2NrPTE6MDowIGFuYWx5c2U9MHgxOjB4MTExIG1lPWhleCBzdWJtZT03IHBzeT0xIHBzeV9yZD0xLjAwOjAuMDAgbWl4ZWRfcmVmPTAgbWVfcmFuZ2U9MTYgY2hyb21hX21lPTEgdHJlbGxpcz0xIDh4OGRjdD0wIGNxbT0wIGRlYWR6b25lPTIxLDExIGZhc3RfcHNraXA9MSBjaHJvbWFfcXBfb2Zmc2V0PS0yIHRocmVhZHM9NCBsb29rYWhlYWRfdGhyZWFkcz0xIHNsaWNlZF90aHJlYWRzPTAgbnI9MCBkZWNpbWF0ZT0xIGludGVybGFjZWQ9MCBibHVyYXlfY29tcGF0PTAgY29uc3RyYWluZWRfaW50cmE9MCBiZnJhbWVzPTAgd2VpZ2h0cD0wIGtleWludD0yNTAga2V5aW50X21pbj0yNSBzY2VuZWN1dD0wIGludHJhX3JlZnJlc2g9MCByY19sb29rYWhlYWQ9NDAgcmM9Y3JmIG1idHJlZT0xIGNyZj0yMy4wIHFjb21wPTAuNjAgcXBtaW49MCBxcG1heD02OSBxcHN0ZXA9NCBpcF9yYXRpbz0xLjQwIGFxPTE6MS4wMACAAAABZYiECvEYoAAg1xwABDqjgACGPJycnJycnJ111111111111111111111111111111111111111111111111111111114="
)
B64_HEVC = (
    "AAAAAUABDAH//wFgAAADALAAAAMAAAMAHhcCQAAAAAFCAQEBYAAAAwCwAAADAAADAB6gECAgWIF5JFlRAAAAAUQBwHJMFMkAAAABKAGvMi8g9JKM88SlNXqyjcJKZlHHRlzXfXvJqcVMWV6C9ICQGahW0a2YIQD3pT3exfG8K1VyJJ8bWfZXYA=="
)
B64_VP9 = "gkmDQgAH8Af2ADgkHBhCAAAwYAAAE7n2AAE1QgA="
B64_AV1 = "EgAKCgAAAAM3/+bXyAIyFRAAg0ACCCCIAAC0VY+ZaeYxgJru6g=="

# Expected 7 D3D11 Video Decoder Profiles (QcomIrisD3d11Va)
EXPECTED_DXVA_PROFILES = {
    "1b81be68-a0c7-11d3-b984-00c04f2e73c5",  # H264_NOFGT
    "1b81be69-a0c7-11d3-b984-00c04f2e73c5",  # H264_FGT
    "5b11d51b-2f4c-4452-bcc3-09f2a1160cc0",  # HEVC_Main
    "107af0e0-ef1a-4d19-aba8-67a163073d13",  # HEVC_Main10
    "463707f8-a1d0-4585-876d-83aa6d60b89e",  # VP9_Profile0
    "a4c749ef-6ecf-48aa-8448-50a7a1165ff7",  # VP9_10bit_Profile2
    "b8be4ccb-cf53-46ba-8d59-d6b8a6da5d2a",  # AV1_Profile0
}
EXPECTED_ENV_VARS = (
    "ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE",
    "ADRENO_D3D11_VIDEO_ZC",
    "ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA",
)
EXPECTED_DRIVER_FILES = (
    ("Adreno750.sys",),
    ("QcomIris.sys",),
    ("QcomSensors.sys",),
)


# ===========================================================================
# Transport + parsers + scoreboard
# ===========================================================================
def _opener() -> urllib.request.OpenerDirector:
    """LAN-only opener: never use system/env proxies."""
    return urllib.request.build_opener(urllib.request.ProxyHandler({}))


def probe_ip(ip: str, timeout: float = 1.0) -> bool:
    for path in ("/ping", "/"):
        try:
            req = urllib.request.Request(f"http://{ip}:{TABLET_PORT}{path}", method="GET")
            with _opener().open(req, timeout=timeout) as resp:
                return 200 <= int(resp.status) < 500
        except Exception:
            continue
    return False


def pick_ip(explicit: str | None) -> str:
    if explicit:
        return explicit.strip()
    hosts = [f"192.168.31.{i}" for i in range(1, 255)]
    found: list[str] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=64) as pool:
        futs = {pool.submit(probe_ip, h, 0.8): h for h in hosts}
        try:
            for fut in concurrent.futures.as_completed(futs, timeout=6.0):
                try:
                    if fut.result():
                        found.append(futs[fut])
                        if len(found) >= 1:
                            break
                except Exception:
                    pass
        except concurrent.futures.TimeoutError:
            pass
    if found:
        return sorted(found)[0]
    raise SystemExit("未发现在线平板 (192.168.31.0/24:%d)；请用 --ip 指定平板地址" % TABLET_PORT)


def _post_ps(ip: str, path: str, body: bytes, timeout: float) -> str:
    url = f"http://{ip}:{TABLET_PORT}{path}"
    req = urllib.request.Request(
        url,
        data=body,
        headers={
            "Content-Type": "text/plain; charset=utf-8",
            "X-Tok": API_TOKEN,
            "Connection": "close",
        },
        method="POST",
    )
    with _opener().open(req, timeout=timeout) as resp:
        return resp.read().decode("utf-8", errors="replace")


def _is_timeout_error(exc: BaseException) -> bool:
    """True if exc is a socket/URL timeout (including URLError wrapping a timeout)."""
    if isinstance(exc, (TimeoutError, socket.timeout)):
        return True
    if isinstance(exc, urllib.error.URLError) and not isinstance(exc, urllib.error.HTTPError):
        reason = getattr(exc, "reason", None)
        if isinstance(reason, (TimeoutError, socket.timeout)):
            return True
        if isinstance(reason, str) and "timed out" in reason.lower():
            return True
    if isinstance(exc, OSError) and "timed out" in str(exc).lower():
        return True
    return False


def run_ps(ip: str, ps_script: str, marker: str, timeout: float = 180.0) -> dict[str, Any]:
    """POST PowerShell script to /run, decode JSON from base64 marker.

    Fallback to / happens ONLY when /run is absent/unsupported (HTTP 404/405/501)
    or /run answered quickly without the marker. A socket timeout (or any other
    transport failure) on /run raises immediately — never retried on / — so a
    hung request costs 1x timeout instead of 2x.
    """
    body = ps_script.encode("utf-8")
    pattern = re.compile(r"__" + re.escape(marker) + r"_B64__([A-Za-z0-9+/=\s]+?)__END__")

    def _decode(text: str) -> dict[str, Any] | None:
        m = pattern.search(text)
        if not m:
            return None
        raw = re.sub(r"\s+", "", m.group(1))
        decoded = base64.b64decode(raw).decode("utf-8", errors="replace")
        data = json.loads(decoded)
        if not isinstance(data, dict):
            raise RuntimeError(f"{marker} 标记内容不是 JSON object: {type(data).__name__}")
        return data

    def _tail(text: str) -> str:
        return text[-300:].replace("\r", " ").replace("\n", " ")

    # ---- 1. /run ----
    fallback_reason = ""
    t0 = time.monotonic()
    try:
        text = _post_ps(ip, "/run", body, timeout)
    except urllib.error.HTTPError as exc:
        if exc.code not in (404, 405, 501):
            raise RuntimeError(f"HTTP {exc.code} @ /run: {exc.reason}") from exc
        fallback_reason = f"HTTP {exc.code} @ /run"
    except Exception as exc:
        elapsed = time.monotonic() - t0
        if _is_timeout_error(exc):
            raise RuntimeError(
                f"POST /run 超时 ({elapsed:.1f}s / 上限 {timeout:.0f}s)，不回退 / 以免二次超时: {exc}"
            ) from exc
        raise RuntimeError(
            f"POST /run 失败 ({elapsed:.1f}s, {type(exc).__name__}): {exc}"
        ) from exc
    else:
        elapsed = time.monotonic() - t0
        data = _decode(text)
        if data is not None:
            return data
        quick_limit = min(10.0, max(1.0, timeout * 0.5))
        if elapsed >= quick_limit:
            raise RuntimeError(
                f"/run 响应未含 __{marker}_B64__ 标记 (耗时 {elapsed:.1f}s >= {quick_limit:.1f}s，"
                f"不回退 / 以免二次超时): {_tail(text)}"
            )
        fallback_reason = f"/run 快速返回({elapsed:.1f}s)但无 marker"

    # ---- 2. fallback: / ----
    t1 = time.monotonic()
    try:
        text = _post_ps(ip, "/", body, timeout)
    except urllib.error.HTTPError as exc:
        raise RuntimeError(f"HTTP {exc.code} @ / (回退原因: {fallback_reason}): {exc.reason}") from exc
    except Exception as exc:
        elapsed = time.monotonic() - t1
        if _is_timeout_error(exc):
            raise RuntimeError(
                f"POST / 超时 ({elapsed:.1f}s / 上限 {timeout:.0f}s, 回退原因: {fallback_reason}): {exc}"
            ) from exc
        raise RuntimeError(
            f"POST / 失败 ({elapsed:.1f}s, {type(exc).__name__}, 回退原因: {fallback_reason}): {exc}"
        ) from exc
    data = _decode(text)
    if data is not None:
        return data
    raise RuntimeError(f"响应未含 __{marker}_B64__ 标记 (回退原因: {fallback_reason}): {_tail(text)}")


def as_list(v: Any) -> list[Any]:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    if isinstance(v, tuple):
        return list(v)
    return [v]


def as_dict(v: Any) -> dict[str, Any]:
    return v if isinstance(v, dict) else {}


def parse_kv(s: Any) -> dict[str, str]:
    out: dict[str, str] = {}
    for tok in str(s or "").split("|"):
        if "=" not in tok:
            continue
        k, val = tok.split("=", 1)
        k = k.strip()
        if k:
            out[k] = val.strip()
    return out


def parse_int(s: Any, default: int | None = None) -> int | None:
    try:
        txt = str(s).strip().strip('"')
        if not txt:
            return default
        return int(txt, 0) if txt.lower().startswith(("0x", "-0x")) else int(float(txt))
    except Exception:
        return default


def parse_float(s: Any) -> float | None:
    try:
        v = float(str(s).strip())
        return v if math.isfinite(v) else None
    except Exception:
        return None


def is_zero_hex(s: Any) -> bool:
    v = str(s or "").strip().lower()
    if not v.startswith("0x"):
        return parse_int(v, -1) == 0
    try:
        return int(v, 16) == 0
    except ValueError:
        return False


def extract_ver(s: Any) -> str:
    m = re.search(r"\d+(?:\.\d+){1,3}", str(s or ""))
    return m.group(0) if m else ""


def ver_tuple(v: str) -> tuple[int, int, int, int]:
    parts = [int(x) for x in re.findall(r"\d+", v or "")[:4]]
    while len(parts) < 4:
        parts.append(0)
    return parts[0], parts[1], parts[2], parts[3]


def clip(s: Any, n: int = 120) -> str:
    txt = re.sub(r"\s+", " ", str(s or "")).strip()
    if len(txt) <= n:
        return txt
    return txt[: n - 1] + "…"


class Scoreboard:
    def __init__(self) -> None:
        self.rows: list[dict[str, Any]] = []

    def add(self, section: str, check: str, ok: bool, detail: str = "", notes: list[str] | None = None, skip: bool = False) -> None:
        status = "SKIP" if skip else ("PASS" if ok else "FAIL")
        self.rows.append(
            {
                "section": section,
                "check": check,
                "status": status,
                "detail": re.sub(r"\s+", " ", str(detail or "")).strip(),
                "notes": [str(x) for x in (notes or []) if str(x).strip()],
            }
        )

    def counts(self) -> tuple[int, int, int, int]:
        p = sum(1 for r in self.rows if r["status"] == "PASS")
        f = sum(1 for r in self.rows if r["status"] == "FAIL")
        s = sum(1 for r in self.rows if r["status"] == "SKIP")
        return p, f, s, len(self.rows)

    @staticmethod
    def _w(txt: str) -> int:
        w = 0
        for ch in txt:
            w += 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
        return w

    @classmethod
    def _pad(cls, txt: str, width: int) -> str:
        return txt + " " * max(0, width - cls._w(txt))

    @classmethod
    def _clip_w(cls, txt: str, width: int) -> str:
        out: list[str] = []
        w = 0
        for ch in txt:
            cw = 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
            if w + cw > width - 1:
                out.append("…")
                break
            out.append(ch)
            w += cw
        return "".join(out)

    def print_table(self, target: str, elapsed: float) -> None:
        headers = ("#", "Section", "Check", "Status", "Detail")
        rows_txt: list[tuple[str, str, str, str, str]] = []
        for i, r in enumerate(self.rows, 1):
            rows_txt.append((str(i), r["section"], r["check"], r["status"], clip(r["detail"], 118)))
        widths = [len(h) for h in headers]
        for row in rows_txt:
            for i in range(5):
                widths[i] = max(widths[i], self._w(row[i]))
        widths[2] = min(widths[2], 52)
        widths[4] = min(widths[4], 118)
        line = "+" + "+".join("-" * (w + 2) for w in widths) + "+"
        print("=" * 110)
        print(f"  WoA 端到端验收 @ {target}  ({time.strftime('%Y-%m-%d %H:%M:%S')}, 耗时 {elapsed:.1f}s)")
        print("=" * 110)
        print(line)
        print("| " + " | ".join(self._pad(h, w) for h, w in zip(headers, widths)) + " |")
        print(line)
        for row in rows_txt:
            cells = []
            for i, cell in enumerate(row):
                if self._w(cell) > widths[i]:
                    cell = self._clip_w(cell, widths[i])
                cells.append(self._pad(cell, widths[i]))
            print("| " + " | ".join(cells) + " |")
            # failed rows: print nested sub-lines for readability
            if row[3] == "FAIL":
                notes = self.rows[int(row[0]) - 1]["notes"]
                for n in notes[:6]:
                    print(f"     ↳ [{row[0]}] {clip(n, 150)}")
        print(line)
        p, f, s, total = self.counts()
        print(f"汇总: PASS={p} FAIL={f} SKIP={s} TOTAL={total}")
        if f == 0 and total > 0:
            print("结论: 全部检查通过 ✓")
        else:
            print(f"结论: 存在 {f} 项失败 ✗")


# ===========================================================================
# Local expectations (read-only from dist/drivers; never modified)
# ===========================================================================
def parse_inf_driverver(inf_path: pathlib.Path) -> str:
    try:
        txt = inf_path.read_text(encoding="utf-8", errors="ignore")
    except OSError:
        return ""
    m = re.search(r"(?im)^\s*DriverVer\s*=\s*[^,\r\n]+,\s*([0-9][0-9.]*)", txt)
    return m.group(1).strip() if m else ""


def local_expected_drivers() -> dict[str, str]:
    out: dict[str, str] = {}
    for name in ("Adreno750", "QcomIris", "QcomSensors"):
        out[name] = parse_inf_driverver(DIST_DRIVERS / name / f"{name}.inf")
    return out


def local_file_sizes() -> dict[str, int]:
    sizes: dict[str, int] = {}
    rels = {
        "QcomIris.sys": ("QcomIris", "QcomIris.sys"),
        "WinQcomIrisMft.dll": ("QcomIris", "WinQcomIrisMft.dll"),
        "WinQcomIrisMft_x86.dll": ("QcomIris", "WinQcomIrisMft_x86.dll"),
        "vpu33_4v.mbn": ("QcomIris", "vpu33_4v.mbn"),
        "Adreno750.sys": ("Adreno750", "Adreno750.sys"),
        "QcomSensors.sys": ("QcomSensors", "QcomSensors.sys"),
    }
    for key, (d, f) in rels.items():
        try:
            sizes[key] = (DIST_DRIVERS / d / f).stat().st_size
        except OSError:
            pass
    return sizes


# ===========================================================================
# Section 1: drivers
# ===========================================================================
DRIVERS_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.psver = $PSVersionTable.PSVersion.ToString()

  function BriefEvt([string]$s, [int]$n) {
    if (-not $s) { return '' }
    $t = ($s -replace '\s+', ' ').Trim()
    if ($t.Length -gt $n) { return $t.Substring(0, $n) }
    return $t
  }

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

  # ---- WHEA / BugCheck / TDR / Minidump / crash.log since boot ----
  $whea = @()
  try { $whea = @(Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-WHEA-Logger'; StartTime=$boot} -MaxEvents 20 -ErrorAction SilentlyContinue) } catch { }
  $bug = @()
  try { $bug = @(Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='Microsoft-Windows-WER-SystemErrorReporting'; StartTime=$boot} -MaxEvents 20 -ErrorAction SilentlyContinue | Where-Object { $_.Id -eq 1001 -or $_.Id -eq 1018 }) } catch { }
  try { $bug += @(Get-WinEvent -FilterHashtable @{LogName='System'; ProviderName='BugCheck'; StartTime=$boot} -MaxEvents 20 -ErrorAction SilentlyContinue | Where-Object { $_.Id -eq 1001 }) } catch { }
  $tdr = @()
  try { $tdr = @(Get-WinEvent -FilterHashtable @{LogName='System'; Id=4101; StartTime=$boot} -MaxEvents 20 -ErrorAction SilentlyContinue) } catch { }
  $out.whea = @($whea | ForEach-Object { "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$(BriefEvt ([string]$_.Message) 120)" })
  $out.bugcheck = @($bug | ForEach-Object { "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$(BriefEvt ([string]$_.Message) 120)" })
  $out.tdr = @($tdr | ForEach-Object { "$($_.TimeCreated.ToString('MM-dd HH:mm:ss'))|$($_.Id)|$(BriefEvt ([string]$_.Message) 120)" })

  $md = @()
  Get-ChildItem -LiteralPath 'C:\Windows\Minidump' -Filter '*.dmp' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -ge $boot } | ForEach-Object {
    $md += "$($_.Name)|$($_.Length)|$($_.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))"
  }
  $out.minidumps_since_boot = @($md)

  $cr = Get-Item -LiteralPath 'C:\Users\Public\adreno750_crash.log' -ErrorAction SilentlyContinue
  if ($cr) {
    $out.crash_log = "$($cr.Length)|$($cr.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))"
    if ($cr.LastWriteTime -ge $boot) { $out.crash_recent = 1 } else { $out.crash_recent = 0 }
  } else {
    $out.crash_log = ''
    $out.crash_recent = 0
  }

  # ---- Driver files (.sys) ----
  # Resolve each service's actual ImagePath from registry (e.g. QcomIris/QcomSensors use
  # ServiceBinary = %13%\... -> System32\DriverStore\FileRepository\*.inf_arm64_*\*.sys),
  # falling back to System32\drivers\<name>.sys (same logic as test_iris_decode.py).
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
  $out.files = [ordered]@{}
  $pairs = [ordered]@{
    'Adreno750.sys'   = 'Adreno750';
    'QcomIris.sys'    = 'QcomIris';
    'QcomSensors.sys' = 'QcomSensors';
  }
  foreach ($k in $pairs.Keys) {
    $p = Resolve-SysPath ([string]$pairs[$k])
    if (-not $p -or -not (Test-Path -LiteralPath $p)) {
      $alt = Join-Path $env:SystemRoot ('System32\drivers\' + $k)
      if (Test-Path -LiteralPath $alt) { $p = $alt }
      elseif (-not $p) { $p = $alt }
    }
    $o = [ordered]@{ path = $p; exists = 0; size = [int64]0; version = ''; product = ''; mtime = '' }
    try {
      if ($p -and (Test-Path -LiteralPath $p)) {
        $f = Get-Item -LiteralPath $p -ErrorAction Stop
        $o.exists = 1
        $o.size = [int64]$f.Length
        $o.mtime = $f.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
        try { $o.version = [string]$f.VersionInfo.FileVersion } catch { }
        try { $o.product = [string]$f.VersionInfo.ProductVersion } catch { }
      }
    } catch { }
    $out.files[$k] = $o
  }

  # ---- Services ----
  $out.services = [ordered]@{}
  foreach ($sn in @('Adreno750', 'QcomIris', 'QcomSensors')) {
    $s = Get-Service -Name $sn -ErrorAction SilentlyContinue
    if ($s) { $out.services[$sn] = $s.Status.ToString() } else { $out.services[$sn] = 'MISSING' }
  }

  # ---- CaihongPogo telemetry (PogoAttached / SlateMode / KeyboardBattery, informational) ----
  $out.pogo = [ordered]@{
    service = 'MISSING'; state_exists = 0; attached = ''; hall_closed = '';
    slate_mode = ''; attach_seq = ''; keyboard_battery = ''
  }
  $pogoSvc = Get-Service -Name 'CaihongPogo' -ErrorAction SilentlyContinue
  if ($pogoSvc) { $out.pogo.service = $pogoSvc.Status.ToString() }
  $pogoStateKey = 'HKLM:\SYSTEM\CurrentControlSet\Services\CaihongPogo\State'
  if (Test-Path -LiteralPath $pogoStateKey) {
    $out.pogo.state_exists = 1
    try {
      $pst = Get-ItemProperty -LiteralPath $pogoStateKey -ErrorAction Stop
      foreach ($pair in @(
        @('PogoAttached', 'attached'),
        @('HallClosed', 'hall_closed'),
        @('SlateMode', 'slate_mode'),
        @('AttachSeq', 'attach_seq'),
        @('KeyboardBattery', 'keyboard_battery')
      )) {
        $pv = $pst.PSObject.Properties[$pair[0]]
        if ($pv) { $out.pogo[$pair[1]] = [string]$pv.Value }
      }
    } catch { }
  }

  # ---- PnP devices bound to the three services ----
  $pnps = @()
  try {
    $pnps = @(Get-CimInstance Win32_PnPEntity -Filter "Service='Adreno750' OR Service='QcomIris' OR Service='QcomSensors'" -ErrorAction SilentlyContinue)
  } catch { }
  if ($pnps.Count -eq 0) {
    try {
      $pnps = @(Get-CimInstance Win32_PnPEntity -ErrorAction SilentlyContinue | Where-Object {
        $_.Service -in @('Adreno750', 'QcomIris', 'QcomSensors') -or $_.DeviceID -match 'QCOM0750|CAIH000A|CAIH0008|QCOMSENSORS'
      })
    } catch { }
  }
  $out.pnp = @($pnps | ForEach-Object {
    "$([string]$_.Name)|$([string]$_.DeviceID)|$([string]$_.Status)|$([string]$_.ConfigManagerErrorCode)|$([string]$_.Service)"
  })

  # ---- PnP DEVPKEY_Device_DriverVersion / DEVPKEY_Device_DriverInfPath per service ----
  # Some .sys files carry no Win32 .rc FileVersionInfo resource (e.g. QcomSensors.sys),
  # so the authoritative version is the PnP device driver version reported by Windows.
  $out.pnp_drv = [ordered]@{}
  $signedDrvCache = @{ loaded = $false; rows = @() }
  function Get-SignedDrv([string]$inst) {
    if (-not $signedDrvCache.loaded) {
      $signedDrvCache.loaded = $true
      try { $signedDrvCache.rows = @(Get-CimInstance Win32_PnPSignedDriver -ErrorAction SilentlyContinue) } catch { $signedDrvCache.rows = @() }
    }
    foreach ($sd in $signedDrvCache.rows) {
      if (([string]$sd.DeviceID) -ieq $inst) { return $sd }
    }
    return $null
  }
  foreach ($sn in @('Adreno750', 'QcomIris', 'QcomSensors')) {
    $d = [ordered]@{
      service = $sn; count = 0; instance = ''; deviceid = '';
      version = ''; inf = ''; source = ''; all = @()
    }
    $rows = @($pnps | Where-Object { ([string]$_.Service) -ieq $sn })
    $d.count = $rows.Count
    $entries = @()
    foreach ($row in $rows) {
      $inst = [string]$row.PNPDeviceID
      if (-not $inst) { continue }
      $ver = ''
      $inf = ''
      $src = ''
      foreach ($kn in @('DEVPKEY_Device_DriverVersion', 'DEVPKEY_Device_DriverInfPath')) {
        try {
          $pp = Get-PnpDeviceProperty -InstanceId $inst -KeyName $kn -ErrorAction Stop
          if ($pp -and $pp.Data) {
            if ($kn -eq 'DEVPKEY_Device_DriverVersion') { $ver = [string]$pp.Data; $src = 'DEVPKEY' }
            else { $inf = [string]$pp.Data }
          }
        } catch { }
      }
      if (-not $ver -or -not $inf) {
        try {
          $sd = Get-SignedDrv $inst
          if ($sd) {
            if (-not $ver -and $sd.DriverVersion) {
              $ver = [string]$sd.DriverVersion
              if (-not $src) { $src = 'Win32_PnPSignedDriver' }
            }
            if (-not $inf -and $sd.InfName) { $inf = [string]$sd.InfName }
          }
        } catch { }
      }
      $entries += [pscustomobject]@{
        instance = $inst
        deviceid = [string]$row.DeviceID
        version = $ver
        inf = $inf
        source = $src
      }
    }
    $pick = $null
    foreach ($e in $entries) {
      if ($e.version -and -not ($pick -and $pick.version)) { $pick = $e }
      elseif (-not $pick) { $pick = $e }
    }
    if ($pick) {
      $d.instance = [string]$pick.instance
      $d.deviceid = [string]$pick.deviceid
      $d.version = [string]$pick.version
      $d.inf = [string]$pick.inf
      $d.source = [string]$pick.source
    }
    $d.all = @($entries | ForEach-Object { "$($_.deviceid)|$($_.version)|$($_.inf)|$($_.source)" })
    $out.pnp_drv[$sn] = $d
  }

  # ---- GPU PnP binding (Enum -> Control\Class) ----
  $out.gpu = [ordered]@{ driver = ''; inf = ''; driver_version = ''; enum_status = ''; enum_cfg = ''; class_key = '' }
  try {
    $enumKey = 'HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\QCOM0750\0'
    if (Test-Path -LiteralPath $enumKey) {
      $ep = Get-ItemProperty -LiteralPath $enumKey -ErrorAction Stop
      $out.gpu.driver = [string]$ep.Driver
      $out.gpu.enum_status = [string]$ep.ConfigFlags
    }
  } catch { }
  $pnpGpu = $pnps | Where-Object { $_.DeviceID -match 'QCOM0750' } | Select-Object -First 1
  if ($pnpGpu) {
    $out.gpu.enum_status = [string]$pnpGpu.Status
    $out.gpu.enum_cfg = [string]$pnpGpu.ConfigManagerErrorCode
  }
  if ($out.gpu.driver) {
    $clsKey = "HKLM:\SYSTEM\CurrentControlSet\Control\Class\$($out.gpu.driver)"
    $out.gpu.class_key = $clsKey
    try {
      $cp = Get-ItemProperty -LiteralPath $clsKey -ErrorAction Stop
      $out.gpu.inf = [string]$cp.InfPath
      $out.gpu.driver_version = [string]$cp.DriverVersion
    } catch { }
  }

  $out.video = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object {
    "$([string]$_.Name)|$([string]$_.Status)|$([string]$_.ConfigManagerErrorCode)|$([string]$_.DriverVersion)|$($_.CurrentRefreshRate)|$($_.CurrentHorizontalResolution)x$($_.CurrentVerticalResolution)"
  })

  # ---- Machine GPU video environment variables ----
  $out.env = [ordered]@{}
  $envKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment'
  try {
    $epv = Get-ItemProperty -LiteralPath $envKey -ErrorAction Stop
    foreach ($n in @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ZC', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA')) {
      $pv = $epv.PSObject.Properties[$n]
      if ($pv) { $out.env[$n] = [string]$pv.Value } else { $out.env[$n] = '' }
    }
  } catch { }

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__E2E_DRIVERS_B64__' + $b64 + '__END__')
}
'''



def eval_drivers(sb: Scoreboard, data: dict[str, Any], local_expected: dict[str, str]) -> None:
    sec = "drivers"
    files = as_dict(data.get("files"))
    services = as_dict(data.get("services"))
    pnp_raw = [str(x) for x in as_list(data.get("pnp"))]
    pnp_rows: list[dict[str, str]] = []
    for row in pnp_raw:
        parts = row.split("|")
        if len(parts) >= 5:
            pnp_rows.append(
                {
                    "name": "|".join(parts[:-4]),
                    "deviceid": parts[-4],
                    "status": parts[-3],
                    "cfg": parts[-2],
                    "service": parts[-1],
                }
            )
    video_rows = [str(x) for x in as_list(data.get("video"))]

    # ---- 1. PnP OK + services running ----
    ok_svc = True
    sub_pnp: list[str] = []
    summary_parts: list[str] = []
    for svc in ("Adreno750", "QcomIris", "QcomSensors"):
        state = str(services.get(svc, "MISSING"))
        rows = [r for r in pnp_rows if r["service"].lower() == svc.lower()]
        good = [r for r in rows if r["status"].upper() == "OK" and r["cfg"] == "0"]
        if state != "Running" or not good:
            ok_svc = False
            sub_pnp.append(
                f"{svc}: state={state} devices="
                + ("; ".join(f"{r['name']}|{r['deviceid']}|{r['status']}|cfg={r['cfg']}" for r in rows) or "NONE")
            )
        summary_parts.append(f"{svc}={state}/{'OK' if good else 'NO-OK-DEV'}")
    gpu_row = next((v for v in video_rows if "Adreno" in v or "750" in v), "")
    if gpu_row:
        gp = gpu_row.split("|")
        if len(gp) >= 3 and (gp[1].upper() != "OK" or gp[2] != "0"):
            ok_svc = False
            sub_pnp.append(f"Win32_VideoController: {gpu_row}")
    else:
        ok_svc = False
        sub_pnp.append("Win32_VideoController 未找到 Adreno/750 适配器")
    sb.add(
        sec,
        "PnP 设备 OK 且服务运行中 (Adreno750/QcomIris/QcomSensors)",
        ok_svc,
        " ".join(summary_parts) + (f" | GPU={clip(gpu_row.split('|')[0], 28)}" if gpu_row else ""),
        sub_pnp,
    )

    # ---- 2-4. Driver versions vs local dist INF DriverVer ----
    pnp_drv = as_dict(data.get("pnp_drv"))

    def _ver_check(drv: str, file_key: str, extra: str = "") -> None:
        fi = as_dict(files.get(file_key))
        exists = int(fi.get("exists", 0) or 0) == 1
        fsize = parse_int(fi.get("size"), 0) or 0
        pd = as_dict(pnp_drv.get(drv))
        pnp_ver = extract_ver(pd.get("version", ""))
        pnp_inf = str(pd.get("inf", "") or "")
        pnp_src = str(pd.get("source", "") or "DEVPKEY_Device_DriverVersion")
        file_ver = extract_ver(fi.get("version", ""))
        if file_ver:
            fver, ver_src = file_ver, "FileVersion"
        elif pnp_ver:
            # .sys without Win32 .rc FileVersionInfo resource (e.g. QcomSensors.sys):
            # fall back to PnP DEVPKEY_Device_DriverVersion.
            fver, ver_src = pnp_ver, "PnP"
        else:
            fver, ver_src = "", "-"
        ver_disp = f"{fver}(PnP)" if (ver_src == "PnP" and fver) else (fver or "-")
        expected = local_expected.get(drv, "")
        ok_ver = bool(expected) and bool(fver) and ver_tuple(fver) == ver_tuple(expected)
        if not expected:
            ok_ver = bool(fver)
        ok = exists and fsize > 0 and ok_ver
        pnp_extra = ""
        if ver_src == "PnP":
            pnp_extra = f" | PnP Fallback {pnp_src}={fver or '-'} InfPath={pnp_inf or '-'}"
        detail = (
            f"{file_key}: ver={ver_disp} (期望 {expected or '-'}) | {fsize}B | {fi.get('mtime', '') or '-'}"
            + pnp_extra + extra
        )
        notes: list[str] = []
        if not exists:
            fallback_path = "C:\\Windows\\System32\\drivers\\" + file_key
            missing_path = fi.get("path") or fallback_path
            notes.append(
                f"文件不存在: {missing_path} (服务 ImagePath 与 System32\\drivers 均未找到)"
            )
        elif not ok_ver:
            pnp_bits = ""
            if pnp_ver or pnp_inf:
                pnp_bits = f" pnp={pnp_ver or '-'}({pnp_src}) inf={pnp_inf or '-'}"
            notes.append(
                f"版本不匹配: remote={ver_disp or '-'}{pnp_bits} local_INF={expected or '-'} (path={fi.get('path', '') or '-'})"
            )
        sb.add(sec, f"{drv}.sys 驱动版本 == {expected or '非空'}", ok, detail, notes)

    gpu_info = as_dict(data.get("gpu"))
    gpu_extra = f" | GPU绑定 InfPath={gpu_info.get('inf', '') or '-'} DriverVersion={gpu_info.get('driver_version', '') or '-'}"
    _ver_check("Adreno750", "Adreno750.sys", gpu_extra)
    _ver_check("QcomIris", "QcomIris.sys")
    _ver_check("QcomSensors", "QcomSensors.sys")

    # ---- 5. Machine GPU video env vars ----
    envd = as_dict(data.get("env"))
    env_vals = {k: str(envd.get(k, "") or "").strip() for k in EXPECTED_ENV_VARS}
    ok_env = all(v == "1" for v in env_vals.values())
    sb.add(
        sec,
        "GPU Video Machine 环境变量 (3 项 = 1)",
        ok_env,
        " ".join(f"{k.replace('ADRENO_D3D11_VIDEO_', '')}={v or '<unset>'}" for k, v in env_vals.items()),
        [f"{k}={v or '<unset>'}" for k, v in env_vals.items() if v != "1"],
    )

    # ---- 6. Stability since boot: WHEA / BugCheck / TDR / Minidump / crash.log ----
    whea = [str(x) for x in as_list(data.get("whea"))]
    bug = [str(x) for x in as_list(data.get("bugcheck"))]
    tdr = [str(x) for x in as_list(data.get("tdr"))]
    md = [str(x) for x in as_list(data.get("minidumps_since_boot"))]
    crash_recent = parse_int(data.get("crash_recent"), 0) or 0
    ok_stab = not whea and not bug and not tdr and not md and crash_recent == 0
    notes: list[str] = []
    for w in whea[:3]:
        notes.append(f"WHEA: {w}")
    for b in bug[:3]:
        notes.append(f"BugCheck: {b}")
    for t in tdr[:3]:
        notes.append(f"TDR: {t}")
    for m in md[:3]:
        notes.append(f"Minidump: {m}")
    if crash_recent:
        notes.append(f"adreno750_crash.log 自启动后更新: {data.get('crash_log', '')}")
    detail = (
        f"WHEA={len(whea)} BugCheck={len(bug)} TDR={len(tdr)} Minidump={len(md)} "
        f"crash_log={'有更新' if crash_recent else '无'} | boot={data.get('boot', '') or '-'} uptime={data.get('uptime_h', '-')}h"
    )
    sb.add(sec, "稳定性: 0 WHEA / 0 BugCheck / 0 TDR / 0 Minidump / 无新 crash.log", ok_stab, detail, notes)

    # ---- 7. CaihongPogo telemetry (informational, non-blocking: always SKIP, never affects FAIL) ----
    pogo = as_dict(data.get("pogo"))
    pogo_svc = str(pogo.get("service", "MISSING") or "MISSING")
    pogo_state = parse_int(pogo.get("state_exists", 0), 0) or 0
    p_att = parse_int(pogo.get("attached"), None)
    p_hall = parse_int(pogo.get("hall_closed"), None)
    p_slate = parse_int(pogo.get("slate_mode"), None)
    p_seq = parse_int(pogo.get("attach_seq"), None)
    p_batt = parse_int(pogo.get("keyboard_battery"), None)
    if p_batt is None:
        batt_txt = "-"
    elif p_batt < 0 or p_batt > 100:
        # 0xFFFFFFFF (unknown) may surface as -1 (Int32) or 4294967295 (UInt32)
        batt_txt = f"{p_batt}(未知/0xFFFFFFFF)"
    else:
        batt_txt = f"{p_batt}%"
    attached_txt = "-" if p_att is None else ("1(已吸附)" if p_att == 1 else "0(未吸附)")
    slate_txt = "-" if p_slate is None else ("1(Desktop)" if p_slate == 1 else "0(Slate)")
    hall_txt = "-" if p_hall is None else str(p_hall)
    seq_txt = "-" if p_seq is None else str(p_seq)
    pogo_detail = (
        f"service={pogo_svc} state={'OK' if pogo_state else 'MISSING'} "
        f"PogoAttached={attached_txt} SlateMode={slate_txt} "
        f"KeyboardBattery={batt_txt} AttachSeq={seq_txt} HallClosed={hall_txt}"
    )
    pogo_notes: list[str] = []
    if not pogo_state:
        pogo_notes.append("未找到 HKLM\\SYSTEM\\CurrentControlSet\\Services\\CaihongPogo\\State (驱动未装或尚未写入遥测)")
    sb.add(
        sec,
        "CaihongPogo 状态 (信息项, 非阻塞)",
        True,
        pogo_detail,
        pogo_notes,
        skip=True,
    )


# ===========================================================================
# Section 2: sensors (WinRT Accelerometer / Gyrometer / LightSensor / Orientation)
# ===========================================================================
SENSORS_PS = r'''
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
      if ($count -le 0) { return '' }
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

  $drv = Get-Item -LiteralPath 'C:\Windows\System32\drivers\QcomSensors.sys' -ErrorAction SilentlyContinue
  if ($drv) {
    $out.driver_file = "$($drv.VersionInfo.FileVersion)|$($drv.Length)|$($drv.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))"
  } else {
    $out.driver_file = ''
  }
  $sd = Get-CimInstance Win32_SystemDriver -Filter "Name='QcomSensors'" -ErrorAction SilentlyContinue
  if ($sd) { $out.service = "$($sd.State)|$($sd.Status)|$($sd.StartMode)" } else { $out.service = '' }

  $out.sensors_log = Read-FileSharedTail 'C:\Users\Public\caihong_sensors.log' 16384
  $out.sensors_live_log = Read-FileSharedTail 'C:\Users\Public\caihong_sensors_live.log' 16384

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

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__E2E_SENSORS_B64__' + $b64 + '__END__')
}
'''


def eval_sensors(sb: Scoreboard, data: dict[str, Any]) -> None:
    sec = "sensors"

    # Accelerometer (WinRT values are in g; gravity magnitude must be plausible ~0.1..10 g)
    acc = as_dict(data.get("accel"))
    acc_ok = False
    acc_detail = ""
    if acc.get("present") and not acc.get("err"):
        x = parse_float(acc.get("x"))
        y = parse_float(acc.get("y"))
        z = parse_float(acc.get("z"))
        if x is not None and y is not None and z is not None:
            mag = math.sqrt(x * x + y * y + z * z)
            acc_ok = 0.1 <= mag <= 10.0
            acc_detail = f"x={x:.3f} y={y:.3f} z={z:.3f} g | |a|={mag:.3f} g (期望 0.1..10)"
        else:
            acc_detail = f"读数无效: x={acc.get('x')} y={acc.get('y')} z={acc.get('z')}"
    else:
        acc_detail = f"present={acc.get('present')} err={clip(acc.get('err', ''), 80) or '-'}"
    sb.add(sec, "WinRT Accelerometer (加速度计 ±g 幅值)", acc_ok, acc_detail, [] if acc_ok else [str(acc.get("err", ""))])

    # Gyrometer (deg/s; stationary device may read 0; allow |v| <= 5000 deg/s)
    gy = as_dict(data.get("gyro"))
    gy_ok = False
    gy_detail = ""
    if gy.get("present") and not gy.get("err"):
        x = parse_float(gy.get("x"))
        y = parse_float(gy.get("y"))
        z = parse_float(gy.get("z"))
        if x is not None and y is not None and z is not None:
            gy_ok = all(abs(v) <= 5000.0 for v in (x, y, z))
            gy_detail = f"x={x:.3f} y={y:.3f} z={z:.3f} deg/s (期望有限, |v|<=5000)"
        else:
            gy_detail = f"读数无效: x={gy.get('x')} y={gy.get('y')} z={gy.get('z')}"
    else:
        gy_detail = f"present={gy.get('present')} err={clip(gy.get('err', ''), 80) or '-'}"
    sb.add(sec, "WinRT Gyrometer (陀螺仪角速度)", gy_ok, gy_detail, [] if gy_ok else [str(gy.get("err", ""))])

    # LightSensor (lux 0..200000)
    ls = as_dict(data.get("light"))
    ls_ok = False
    ls_detail = ""
    if ls.get("present") and not ls.get("err"):
        lux = parse_float(ls.get("lux"))
        if lux is None:
            ls_detail = f"读数无效: lux={ls.get('lux')}"
        else:
            ls_ok = 0.0 <= lux <= 200000.0
            ls_detail = f"lux={lux:.2f} (期望 0..200000)"
    else:
        ls_detail = f"present={ls.get('present')} err={clip(ls.get('err', ''), 80) or '-'}"
    sb.add(sec, "WinRT LightSensor (环境光 lux)", ls_ok, ls_detail, [] if ls_ok else [str(ls.get("err", ""))])

    # SimpleOrientationSensor (enum 0..5)
    ori = as_dict(data.get("orientation"))
    ori_ok = False
    ori_detail = ""
    if ori.get("present") and not ori.get("err"):
        val = parse_int(ori.get("value"), -1)
        ori_ok = val is not None and 0 <= val <= 5
        ori_detail = f"value={val} ({ori.get('name', '') or '-'}) (期望 0..5)"
    else:
        ori_detail = f"present={ori.get('present')} err={clip(ori.get('err', ''), 80) or '-'}"
    sb.add(sec, "WinRT SimpleOrientationSensor (简单方向 0..5)", ori_ok, ori_detail, [] if ori_ok else [str(ori.get("err", ""))])


# ===========================================================================
# Section 3: video (QcomIris KMD + D3D11VA + MFT)
# ===========================================================================
VIDEO_CS = r'''
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class WoaVideoApi
{
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateFileW(string lpFileName, uint dwDesiredAccess, uint dwShareMode, IntPtr lpSecurityAttributes, uint dwCreationDisposition, uint dwFlagsAndAttributes, IntPtr hTemplateFile);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool DeviceIoControl(IntPtr hDevice, uint dwIoControlCode, byte[] lpInBuffer, int nInBufferSize, byte[] lpOutBuffer, int nOutBufferSize, out int lpBytesReturned, IntPtr lpOverlapped);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool CloseHandle(IntPtr hObject);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryW(string lpLibFileName);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi, SetLastError = true)]
    static extern IntPtr GetProcAddress(IntPtr hModule, string lpProcName);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool FreeLibrary(IntPtr hModule);

    const uint IOCTL_GET_INFO = 0x00222000u;
    const uint IOCTL_OPEN_SESSION = 0x00222004u;
    const uint IOCTL_DECODE_FRAME = 0x00222008u;
    const uint IOCTL_CLOSE_SESSION = 0x00222010u;
    const uint IOCTL_CREATE_ENC_SESSION = 0x00222014u;
    const uint IOCTL_ENC_CONFIGURE = 0x00222018u;
    const uint IOCTL_ENC_SUBMIT_FRAME = 0x0022201Cu;

    static void PutU32(byte[] b, int off, uint v)
    {
        b[off] = (byte)(v & 0xFF);
        b[off + 1] = (byte)((v >> 8) & 0xFF);
        b[off + 2] = (byte)((v >> 16) & 0xFF);
        b[off + 3] = (byte)((v >> 24) & 0xFF);
    }

    static void PutU64(byte[] b, int off, ulong v)
    {
        PutU32(b, off, (uint)(v & 0xFFFFFFFFUL));
        PutU32(b, off + 4, (uint)(v >> 32));
    }

    static uint U32(byte[] b, int off) { return BitConverter.ToUInt32(b, off); }
    static int I32(byte[] b, int off) { return BitConverter.ToInt32(b, off); }

    static IntPtr OpenDev(out string dev, out int err)
    {
        dev = "";
        err = 0;
        string[] names = new string[] { "\\\\.\\WinQcomIris", "\\\\.\\QcomIris" };
        for (int i = 0; i < names.Length; i++)
        {
            IntPtr h = CreateFileW(names[i], 0xC0000000u, 3u, IntPtr.Zero, 3u, 0u, IntPtr.Zero);
            if (h != new IntPtr(-1) && h != IntPtr.Zero)
            {
                dev = names[i];
                err = 0;
                return h;
            }
            err = Marshal.GetLastWin32Error();
        }
        return new IntPtr(-1);
    }

    static bool Ioctl(IntPtr h, uint code, byte[] inBuf, byte[] outBuf, out int got)
    {
        return DeviceIoControl(h, code, inBuf, inBuf.Length, outBuf, outBuf.Length, out got, IntPtr.Zero);
    }

    public static string ProbeInfo()
    {
        string dev;
        int err;
        IntPtr h = OpenDev(out dev, out err);
        if (h == new IntPtr(-1)) return "open=0|dev_err=" + err;
        try
        {
            byte[] ro = new byte[256];
            int got = 0;
            if (!Ioctl(h, IOCTL_GET_INFO, new byte[0], ro, out got))
                return "open=1|dev=" + dev + "|ioctl_err=" + Marshal.GetLastWin32Error();
            string fw = Encoding.ASCII.GetString(ro, 64, 128);
            int nul = fw.IndexOf('\0');
            if (nul >= 0) fw = fw.Substring(0, nul);
            fw = fw.Replace("|", "/").Replace("\r", " ").Replace("\n", " ");
            return "open=1|dev=" + dev +
                   "|abi=0x" + U32(ro, 0).ToString("X8") +
                   "|core_state=" + U32(ro, 4) +
                   "|codec_mask=0x" + U32(ro, 8).ToString("X") +
                   "|smmu_bank=" + U32(ro, 12) +
                   "|smmu_asid=" + U32(ro, 16) +
                   "|output_bits=" + U32(ro, 20) +
                   "|irq_count=" + U32(ro, 24) +
                   "|last_error=" + I32(ro, 32) +
                   "|fw_load_rc=" + I32(ro, 36) +
                   "|videocc_fail=" + U32(ro, 40) +
                   "|init_rc=" + I32(ro, 56) +
                   "|fw_version=" + fw;
        }
        finally { CloseHandle(h); }
    }

    public static string Decode(int codec, string b64)
    {
        byte[] bs = Convert.FromBase64String(b64);
        const int W = 128;
        const int H = 128;
        string dev;
        int err;
        IntPtr h = OpenDev(out dev, out err);
        if (h == new IntPtr(-1)) return "open=0|win32=" + err;
        StringBuilder sb = new StringBuilder();
        sb.Append("dev=").Append(dev).Append("|open=1").Append("|stream_bytes=").Append(bs.Length);
        try
        {
            byte[] ro = new byte[64];
            int got = 0;
            byte[] reqOpen = new byte[16];
            PutU32(reqOpen, 0, (uint)codec);
            PutU32(reqOpen, 4, (uint)W);
            PutU32(reqOpen, 8, (uint)H);
            PutU32(reqOpen, 12, 0u);
            if (!Ioctl(h, IOCTL_OPEN_SESSION, reqOpen, ro, out got))
            {
                sb.Append("|open_err=").Append(Marshal.GetLastWin32Error());
                return sb.ToString();
            }
            int ost = I32(ro, 0);
            uint handle = U32(ro, 4);
            sb.Append("|open_status=").Append(ost).Append("|handle=").Append(handle)
              .Append("|ow=").Append(U32(ro, 8)).Append("|oh=").Append(U32(ro, 12))
              .Append("|obuf=").Append(U32(ro, 20));
            if (ost != 0) return sb.ToString();
            try
            {
                for (int att = 0; att < 3; att++)
                {
                    int inBytes = (att == 0) ? bs.Length : 0;
                    byte[] inBuf = new byte[24 + inBytes];
                    PutU32(inBuf, 0, handle);
                    PutU32(inBuf, 4, 1u); // WIN_IRIS_DECODE_FLAG_DRAIN
                    PutU64(inBuf, 8, 33333UL * (ulong)(att + 1));
                    PutU32(inBuf, 16, (uint)inBytes);
                    PutU32(inBuf, 20, 0u);
                    if (inBytes > 0) Buffer.BlockCopy(bs, 0, inBuf, 24, inBytes);
                    int outCap = 64 + 1024 * 1024;
                    byte[] rd = new byte[outCap];
                    if (!Ioctl(h, IOCTL_DECODE_FRAME, inBuf, rd, out got))
                    {
                        sb.Append("|dec_err").Append(att).Append("=").Append(Marshal.GetLastWin32Error());
                        break;
                    }
                    int st = I32(rd, 0);
                    uint outBytes = U32(rd, 28);
                    uint frames = U32(rd, 40);
                    sb.Append("|st").Append(att).Append("=").Append(st)
                      .Append("|ob").Append(att).Append("=").Append(outBytes)
                      .Append("|fr").Append(att).Append("=").Append(frames);
                    if (st == 0 && outBytes > 0)
                    {
                        int off = 48;
                        if (outBytes > (uint)(outCap - off)) outBytes = (uint)(outCap - off);
                        long nz = 0;
                        long sum = 0;
                        int maxv = 0;
                        for (uint i = 0; i < outBytes; i++)
                        {
                            int v = rd[off + (int)i];
                            if (v != 0) nz++;
                            if (v > maxv) maxv = v;
                            sum += v;
                        }
                        sb.Append("|dw=").Append(U32(rd, 4)).Append("|dh=").Append(U32(rd, 8))
                          .Append("|cw=").Append(U32(rd, 12)).Append("|ch=").Append(U32(rd, 16))
                          .Append("|bd=").Append(U32(rd, 20)).Append("|nz=").Append(nz)
                          .Append("|maxv=").Append(maxv).Append("|sum=").Append(sum);
                        break;
                    }
                    if (st < 0) break;
                }
            }
            finally
            {
                byte[] reqClose = new byte[8];
                PutU32(reqClose, 0, handle);
                byte[] rcOut = new byte[16];
                int g2 = 0;
                Ioctl(h, IOCTL_CLOSE_SESSION, reqClose, rcOut, out g2);
            }
        }
        finally { CloseHandle(h); }
        return sb.ToString();
    }

    static string SubmitOnce(IntPtr h, uint handle, byte[] frame, uint flags, ulong ts, uint bcap)
    {
        byte[] inBuf = new byte[32 + frame.Length];
        PutU32(inBuf, 0, handle);
        PutU32(inBuf, 4, flags);
        PutU64(inBuf, 8, ts);
        PutU32(inBuf, 16, 0u);
        PutU32(inBuf, 20, 0u);
        PutU32(inBuf, 24, (uint)frame.Length);
        PutU32(inBuf, 28, 0u);
        if (frame.Length > 0) Buffer.BlockCopy(frame, 0, inBuf, 32, frame.Length);
        int cap = 1024 * 1024;
        if (bcap > 0 && (long)bcap + 32 < 8L * 1024L * 1024L) cap = (int)bcap + 32;
        if (cap < 1024 * 1024) cap = 1024 * 1024;
        byte[] ro = new byte[cap];
        int got = 0;
        if (!Ioctl(h, IOCTL_ENC_SUBMIT_FRAME, inBuf, ro, out got)) return "submit_err=" + Marshal.GetLastWin32Error();
        int st = I32(ro, 0);
        uint outBytes = U32(ro, 4);
        uint pic = U32(ro, 8);
        uint keyf = U32(ro, 12);
        uint frames = U32(ro, 24);
        int annexb = 0;
        string head = "";
        if (outBytes > 0 && outBytes <= (uint)(cap - 32))
        {
            int off = 32;
            if (outBytes >= 4 && ro[off] == 0 && ro[off + 1] == 0 && ro[off + 2] == 0 && ro[off + 3] == 1) annexb = 1;
            else if (outBytes >= 3 && ro[off] == 0 && ro[off + 1] == 0 && ro[off + 2] == 1) annexb = 1;
            int hn = (int)Math.Min(8u, outBytes);
            for (int i = 0; i < hn; i++) head += ro[off + i].ToString("x2");
        }
        return "submit_status=" + st + "|out_bytes=" + outBytes + "|picture_type=" + pic +
               "|is_keyframe=" + keyf + "|frames_encoded=" + frames +
               "|annexb=" + annexb + "|head=" + head;
    }

    public static string Encode(int codec)
    {
        const int W = 128;
        const int H = 128;
        string dev;
        int err;
        IntPtr h = OpenDev(out dev, out err);
        if (h == new IntPtr(-1)) return "open=0|win32=" + err;
        StringBuilder sb = new StringBuilder();
        sb.Append("dev=").Append(dev).Append("|open=1");
        try
        {
            byte[] reqC = new byte[20];
            PutU32(reqC, 0, (uint)codec);
            PutU32(reqC, 4, (uint)W);
            PutU32(reqC, 8, (uint)H);
            PutU32(reqC, 12, 30u);
            PutU32(reqC, 16, 1u); // PREPEND_SPSPPS
            byte[] roC = new byte[32];
            int got = 0;
            if (!Ioctl(h, IOCTL_CREATE_ENC_SESSION, reqC, roC, out got))
            {
                sb.Append("|create_err=").Append(Marshal.GetLastWin32Error());
                return sb.ToString();
            }
            int cst = I32(roC, 0);
            uint handle = U32(roC, 4);
            uint nv12 = U32(roC, 16);
            uint bcap = U32(roC, 20);
            sb.Append("|create_status=").Append(cst).Append("|handle=").Append(handle)
              .Append("|aligned_stride=").Append(U32(roC, 8))
              .Append("|aligned_scanline=").Append(U32(roC, 12))
              .Append("|nv12_size=").Append(nv12)
              .Append("|bitstream_cap=").Append(bcap);
            if (cst != 0) return sb.ToString();
            try
            {
                byte[] reqCfg = new byte[48];
                PutU32(reqCfg, 0, handle);
                PutU32(reqCfg, 4, (uint)W);
                PutU32(reqCfg, 8, (uint)H);
                PutU32(reqCfg, 12, 0u);
                PutU32(reqCfg, 16, 0u);
                PutU32(reqCfg, 20, 30u);
                PutU32(reqCfg, 24, 2000000u);
                PutU32(reqCfg, 28, 0u);
                PutU32(reqCfg, 32, 30u);
                PutU32(reqCfg, 36, 0xFFFFFFFFu);
                PutU32(reqCfg, 40, 0xFFFFFFFFu);
                PutU32(reqCfg, 44, 1u);
                byte[] roCfg = new byte[32];
                int g2 = 0;
                if (!Ioctl(h, IOCTL_ENC_CONFIGURE, reqCfg, roCfg, out g2))
                {
                    sb.Append("|cfg_err=").Append(Marshal.GetLastWin32Error());
                    return sb.ToString();
                }
                int cfgst = I32(roCfg, 0);
                uint cfgNv12 = U32(roCfg, 12);
                uint cfgBcap = U32(roCfg, 16);
                if (cfgNv12 > 0) nv12 = cfgNv12;
                if (cfgBcap > 0) bcap = cfgBcap;
                sb.Append("|cfg_status=").Append(cfgst)
                  .Append("|cfg_stride=").Append(U32(roCfg, 4))
                  .Append("|cfg_scanline=").Append(U32(roCfg, 8))
                  .Append("|cfg_nv12=").Append(cfgNv12)
                  .Append("|cfg_bs=").Append(cfgBcap);
                if (cfgst != 0) return sb.ToString();

                int ySize = W * H;
                byte[] frame = new byte[ySize + (W / 2) * (H / 2) * 2];
                for (int y = 0; y < H; y++)
                    for (int x = 0; x < W; x++)
                        frame[y * W + x] = (byte)(64 + ((x + y) & 0x3F));
                for (int i = ySize; i < frame.Length; i++) frame[i] = 128;

                string sub = SubmitOnce(h, handle, frame, 1u, 33333UL, bcap);
                sb.Append("|").Append(sub);
                if (sub.IndexOf("submit_status=1") >= 0)
                {
                    string dr = SubmitOnce(h, handle, new byte[0], 2u, 66666UL, bcap);
                    sb.Append("|").Append(dr);
                }
            }
            finally
            {
                byte[] reqClose = new byte[8];
                PutU32(reqClose, 0, handle);
                byte[] rcOut = new byte[16];
                int g3 = 0;
                Ioctl(h, IOCTL_CLOSE_SESSION, reqClose, rcOut, out g3);
            }
        }
        finally { CloseHandle(h); }
        return sb.ToString();
    }

    public static string ZcProbe()
    {
        string dev;
        int err;
        IntPtr h = OpenDev(out dev, out err);
        if (h == new IntPtr(-1)) return "open=0|win32=" + err;
        StringBuilder sb = new StringBuilder();
        sb.Append("dev=").Append(dev).Append("|open=1");
        try
        {
            byte[] reqOpen = new byte[16];
            PutU32(reqOpen, 0, 0u);
            PutU32(reqOpen, 4, 128u);
            PutU32(reqOpen, 8, 128u);
            PutU32(reqOpen, 12, 3u); // DECODE_ORDER(1) | EXTERNAL_OUT_BUFS(2)
            byte[] ro = new byte[64];
            int got = 0;
            if (!Ioctl(h, IOCTL_OPEN_SESSION, reqOpen, ro, out got))
            {
                sb.Append("|open_err=").Append(Marshal.GetLastWin32Error());
                return sb.ToString();
            }
            int st = I32(ro, 0);
            uint handle = U32(ro, 4);
            sb.Append("|status=").Append(st).Append("|handle=").Append(handle).Append("|output_size=").Append(U32(ro, 20));
            if (st == 0 && handle > 0)
            {
                byte[] reqClose = new byte[8];
                PutU32(reqClose, 0, handle);
                byte[] rcOut = new byte[16];
                int g2 = 0;
                Ioctl(h, IOCTL_CLOSE_SESSION, reqClose, rcOut, out g2);
            }
        }
        finally { CloseHandle(h); }
        return sb.ToString();
    }

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int IrisCreateVdFn(out IntPtr ppDev);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate uint GetProfileCountFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetProfileFn(IntPtr self, uint idx, out Guid g);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int CheckFmtFn(IntPtr self, ref Guid g, uint fmt, out int supported);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int IrisReleaseFn(IntPtr self);

    static T Vfn<T>(IntPtr obj, int slot) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    public static string D3d11VaProfiles()
    {
        StringBuilder sb = new StringBuilder();
        IntPtr mod = LoadLibraryW("WinQcomIrisMft.dll");
        if (mod == IntPtr.Zero) mod = LoadLibraryW("C:\\Windows\\System32\\WinQcomIrisMft.dll");
        if (mod == IntPtr.Zero) return "load=0|win32=" + Marshal.GetLastWin32Error();
        sb.Append("load=1");
        try
        {
            IntPtr p = GetProcAddress(mod, "QcomIrisD3d11VaCreateVideoDevice");
            if (p == IntPtr.Zero) { sb.Append("|proc=0"); return sb.ToString(); }
            sb.Append("|proc=1");
            IrisCreateVdFn fn = (IrisCreateVdFn)(object)Marshal.GetDelegateForFunctionPointer(p, typeof(IrisCreateVdFn));
            IntPtr vd = IntPtr.Zero;
            int hr = fn(out vd);
            sb.Append("|hr=0x").Append(hr.ToString("X8")).Append("|ptr=").Append(vd != IntPtr.Zero ? 1 : 0);
            if (hr < 0 || vd == IntPtr.Zero) return sb.ToString();
            try
            {
                uint n = Vfn<GetProfileCountFn>(vd, 11)(vd);
                sb.Append("|count=").Append(n);
                Guid[] profs = new Guid[n < 16u ? (int)n : 16];
                GetProfileFn gpf = Vfn<GetProfileFn>(vd, 12);
                for (uint i = 0; i < (uint)profs.Length; i++)
                {
                    Guid g = Guid.Empty;
                    int h2 = gpf(vd, i, out g);
                    profs[i] = g;
                    sb.Append("|p").Append(i).Append("=").Append(h2 >= 0 ? g.ToString("D") : "err");
                }
                CheckFmtFn cf = Vfn<CheckFmtFn>(vd, 13);
                for (int i = 0; i < profs.Length; i++)
                {
                    Guid gp = profs[i];
                    int supNv12 = -1;
                    int supP010 = -1;
                    if (cf(vd, ref gp, 103u, out supNv12) < 0) supNv12 = -1;
                    if (cf(vd, ref gp, 104u, out supP010) < 0) supP010 = -1;
                    sb.Append("|f").Append(i).Append("=").Append(supNv12).Append("/").Append(supP010);
                }
            }
            finally { Vfn<IrisReleaseFn>(vd, 2)(vd); }
        }
        finally { FreeLibrary(mod); }
        return sb.ToString();
    }
}
'''

MFT_CS = r'''
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class WoaMftApi
{
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFStartup(uint ver, uint flags);
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFShutdown();
    [DllImport("mfplat.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int MFTEnumEx(Guid cat, uint flags, IntPtr inType, IntPtr outType, out IntPtr acts, out uint n);
    [DllImport("ole32.dll", ExactSpelling = true, PreserveSig = true)]
    static extern int CoInitializeEx(IntPtr r, uint init);
    [DllImport("ole32.dll", ExactSpelling = true, PreserveSig = true)]
    static extern void CoUninitialize();
    [DllImport("ole32.dll", ExactSpelling = true)]
    static extern void CoTaskMemFree(IntPtr pv);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int IrisReleaseFn(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetGuidFn(IntPtr self, ref Guid key, out Guid val);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    delegate int GetStrFn(IntPtr self, ref Guid key, out IntPtr pstr, out uint len);

    static T Vfn<T>(IntPtr obj, int slot) where T : class
    {
        IntPtr vtbl = Marshal.ReadIntPtr(obj);
        IntPtr fn = Marshal.ReadIntPtr(vtbl, slot * IntPtr.Size);
        return (T)(object)Marshal.GetDelegateForFunctionPointer(fn, typeof(T));
    }

    static IntPtr AllocTypeInfo(Guid major, Guid sub)
    {
        IntPtr p = Marshal.AllocHGlobal(32);
        byte[] a = major.ToByteArray();
        byte[] b = sub.ToByteArray();
        Marshal.Copy(a, 0, p, 16);
        Marshal.Copy(b, 0, p + 16, 16);
        return p;
    }

    static string Scan(Guid cat, IntPtr inType, IntPtr outType, Guid target, out int count, out string name)
    {
        count = 0;
        name = "";
        IntPtr arr = IntPtr.Zero;
        uint n = 0u;
        int hr = MFTEnumEx(cat, 0x3FU, inType, outType, out arr, out n);
        if (hr < 0 || arr == IntPtr.Zero) return "0";
        count = (int)n;
        string found = "0";
        int idx = 0;
        Guid gk = new Guid("6821c42b-65a4-4e82-99bc-9a88205ecd0c");
        Guid nk = new Guid("314ffbae-5b41-4c95-9c19-4e7d586face3");
        for (uint i = 0; i < n; i++)
        {
            IntPtr act = Marshal.ReadIntPtr(arr, (int)i * IntPtr.Size);
            if (act == IntPtr.Zero) continue;
            try
            {
                Guid gk2 = gk;
                Guid clsid = Guid.Empty;
                int hc = Vfn<GetGuidFn>(act, 10)(act, ref gk2, out clsid);
                if (hc >= 0 && clsid == target)
                {
                    found = "1";
                    if (idx == 0)
                    {
                        IntPtr ps = IntPtr.Zero;
                        uint sl = 0u;
                        Guid nk2 = nk;
                        int hn = Vfn<GetStrFn>(act, 13)(act, ref nk2, out ps, out sl);
                        if (hn >= 0 && ps != IntPtr.Zero)
                        {
                            name = Marshal.PtrToStringUni(ps);
                            if (name == null) name = "";
                            name = name.Replace("|", "/").Replace("\r", " ").Replace("\n", " ");
                            CoTaskMemFree(ps);
                        }
                    }
                    idx++;
                }
            }
            finally { Vfn<IrisReleaseFn>(act, 2)(act); }
        }
        CoTaskMemFree(arr);
        return found;
    }

    public static string EnumerateSummary()
    {
        StringBuilder sb = new StringBuilder();
        sb.Append("is64=").Append(IntPtr.Size == 8 ? "1" : "0").Append("|ptr=").Append(IntPtr.Size);
        int hrCo = CoInitializeEx(IntPtr.Zero, 0U);
        int hrMf = MFStartup(0x00020070U, 0U);
        sb.Append("|co=0x").Append(hrCo.ToString("X8")).Append("|mf=0x").Append(hrMf.ToString("X8"));
        try
        {
            Guid catDec = new Guid("d6c02d4b-6833-45b4-971a-05a4b04bab91");
            Guid catEnc = new Guid("f79eac7d-e545-4387-bdee-d647d7bde42a");
            Guid decClsid = new Guid("7a85501d-3c14-4f90-b217-5348454e4701");
            Guid encClsid = new Guid("7a85501d-3c14-4f90-b217-5348454e4702");
            int decAllN = 0;
            string decName = "";
            string decAll = Scan(catDec, IntPtr.Zero, IntPtr.Zero, decClsid, out decAllN, out decName);
            int encAllN = 0;
            string encName = "";
            string encAll = Scan(catEnc, IntPtr.Zero, IntPtr.Zero, encClsid, out encAllN, out encName);
            sb.Append("|dec_all_n=").Append(decAllN).Append("|dec_all_match=").Append(decAll).Append("|dec_name=").Append(decName);
            sb.Append("|enc_all_n=").Append(encAllN).Append("|enc_all_match=").Append(encAll).Append("|enc_name=").Append(encName);
            string[] codecNames = new string[] { "H264", "HEVC", "VP9", "AV1" };
            string[] codecGuids = new string[] {
                "34363248-0000-0010-8000-00aa00389b71",
                "43564548-0000-0010-8000-00aa00389b71",
                "30395056-0000-0010-8000-00aa00389b71",
                "31305641-0000-0010-8000-00aa00389b71"
            };
            Guid vVideo = new Guid("73646976-0000-0010-8000-00aa00389b71");
            for (int i = 0; i < 4; i++)
            {
                IntPtr ti = AllocTypeInfo(vVideo, new Guid(codecGuids[i]));
                int cnt = 0;
                string nm = "";
                string mt = Scan(catDec, ti, IntPtr.Zero, decClsid, out cnt, out nm);
                sb.Append("|dec_").Append(codecNames[i]).Append("_n=").Append(cnt).Append("|dec_").Append(codecNames[i]).Append("_match=").Append(mt);
                Marshal.FreeHGlobal(ti);
            }
            for (int i = 0; i < 2; i++)
            {
                IntPtr ti2 = AllocTypeInfo(vVideo, new Guid(codecGuids[i]));
                int cnt2 = 0;
                string nm2 = "";
                string mt2 = Scan(catEnc, IntPtr.Zero, ti2, encClsid, out cnt2, out nm2);
                sb.Append("|enc_").Append(codecNames[i]).Append("_n=").Append(cnt2).Append("|enc_").Append(codecNames[i]).Append("_match=").Append(mt2);
                Marshal.FreeHGlobal(ti2);
            }
        }
        catch (Exception ex)
        {
            sb.Append("|exc=").Append(ex.GetType().Name).Append(":").Append(ex.Message.Replace("|", "/"));
        }
        finally
        {
            MFShutdown();
            CoUninitialize();
        }
        return sb.ToString();
    }
}
'''

VIDEO_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.is64 = [int][Environment]::Is64BitProcess
  $out.psver = $PSVersionTable.PSVersion.ToString()
  $out.addtype_err = ''

  $csVideo = @'
__VIDEO_CS__
'@
  $csMft = @'
__MFT_CS__
'@

  try {
    if (-not ('WoaVideoApi' -as [type])) { Add-Type -TypeDefinition $csVideo -Language CSharp -ErrorAction Stop }
    if (-not ('WoaMftApi' -as [type])) { Add-Type -TypeDefinition $csMft -Language CSharp -ErrorAction Stop }
  } catch { $out.addtype_err = $_.Exception.Message }

  if ($out.addtype_err -eq '') {
    $out.info = [WoaVideoApi]::ProbeInfo()
    $out.decode_h264 = [WoaVideoApi]::Decode(0, '__B64_H264__')
    $out.decode_hevc = [WoaVideoApi]::Decode(1, '__B64_HEVC__')
    $out.decode_vp9 = [WoaVideoApi]::Decode(2, '__B64_VP9__')
    $out.decode_av1 = [WoaVideoApi]::Decode(3, '__B64_AV1__')
    $out.encode_h264 = [WoaVideoApi]::Encode(0)
    $out.encode_hevc = [WoaVideoApi]::Encode(1)
    $out.profiles = [WoaVideoApi]::D3d11VaProfiles()
    $out.zc = [WoaVideoApi]::ZcProbe()
  } else {
    $out.info = ''
    $out.decode_h264 = ''
    $out.decode_hevc = ''
    $out.decode_vp9 = ''
    $out.decode_av1 = ''
    $out.encode_h264 = ''
    $out.encode_hevc = ''
    $out.profiles = ''
    $out.zc = ''
  }
  Start-Sleep -Milliseconds 300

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

  # ---- Machine GPU video env vars (ZC / IRIS decode / AV1 DXVA) ----
  $out.env = [ordered]@{}
  $envKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment'
  try {
    $epv = Get-ItemProperty -LiteralPath $envKey -ErrorAction Stop
    foreach ($n in @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ZC', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA')) {
      $pv = $epv.PSObject.Properties[$n]
      if ($pv) { $out.env[$n] = [string]$pv.Value } else { $out.env[$n] = '' }
    }
  } catch { }

  # ---- KMD iris log (zc=1 open / ZC attach evidence) ----
  $irisLog = 'C:\Users\Public\winsheng_iris.log'
  $out.iris_log_path = $irisLog
  $out.iris_log_exists = [int](Test-Path -LiteralPath $irisLog)
  $irisTxt = Read-TailShared $irisLog 262144
  $irisLines = @($irisTxt -split "`r?`n")
  $zcOpen = @($irisLines | Where-Object { $_ -match 'IRIS_OPEN: slot=\d+ codec=\d+ \d+x\d+ dec_order=\d+ zc=1' })
  $zcAttach = @($irisLines | Where-Object { $_ -match 'IRIS_ZC_ATTACH: slot=\d+ n=\d+ sz=\d+ rc=' })
  if ($zcOpen.Count -gt 6) { $zcOpen = $zcOpen[($zcOpen.Count - 6)..($zcOpen.Count - 1)] }
  if ($zcAttach.Count -gt 6) { $zcAttach = $zcAttach[($zcAttach.Count - 6)..($zcAttach.Count - 1)] }
  $out.zc_open_lines = @($zcOpen)
  $out.zc_attach_lines = @($zcAttach)
  $out.iris_open_all = @($irisLines | Where-Object { $_ -match 'IRIS_OPEN:' } | Select-Object -Last 12)

  # ---- UMD D3D11VA log ----
  $umdLog = 'C:\Users\Public\adreno_d3d11_umd.log'
  $out.umd_log_exists = [int](Test-Path -LiteralPath $umdLog)
  $umdTxt = Read-TailShared $umdLog 131072
  $out.umd_video_lines = @(($umdTxt -split "`r?`n") | Where-Object { $_ -match 'd3d11video:|ZERO-COPY|IRIS|zc=' } | Select-Object -Last 16)

  # ---- MFT DLL / firmware files: size, version, PE machine ----
  # QcomIris service uses ServiceBinary = %13%\QcomIris.sys (DriverStore\FileRepository\qcomiris.inf_arm64_*\QcomIris.sys),
  # so resolve the running service ImagePath from registry first, then fall back to System32\drivers (like test_iris_decode.py).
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
  function FilePe([string]$p) {
    $o = [ordered]@{ path = $p; exists = 0; size = [int64]0; version = ''; machine = ''; mtime = '' }
    try {
      if ($p -and (Test-Path -LiteralPath $p)) {
        $it = Get-Item -LiteralPath $p -ErrorAction Stop
        $o.exists = 1
        $o.size = [int64]$it.Length
        $o.mtime = $it.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss')
        try { $o.version = [string]([System.Diagnostics.FileVersionInfo]::GetVersionInfo($p)).FileVersion } catch { }
        $fs = [System.IO.File]::Open($p, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
        $buf = New-Object byte[] 4096
        $n = $fs.Read($buf, 0, 4096)
        $fs.Close()
        if ($n -ge 0x40) {
          $peOff = [int][BitConverter]::ToInt32($buf, 0x3C)
          if ($peOff -gt 0 -and ($peOff + 6) -lt $n) {
            $sig = [BitConverter]::ToUInt32($buf, $peOff)
            if ($sig -eq 0x00004550) {
              $mach = [BitConverter]::ToUInt16($buf, $peOff + 4)
              $o.machine = ('0x{0:X4}' -f $mach)
            }
          }
        }
      }
    } catch { }
    return $o
  }
  $out.files = [ordered]@{}
  $out.files.mft_native = FilePe (Join-Path $env:SystemRoot 'System32\WinQcomIrisMft.dll')
  $out.files.mft_x86 = FilePe (Join-Path $env:SystemRoot 'SysWOW64\WinQcomIrisMft_x86.dll')
  $out.files.vpu_fw = FilePe (Join-Path $env:SystemRoot 'System32\drivers\qcomiris\vpu33_4v.mbn')
  $irisSysPath = Resolve-SysPath 'QcomIris'
  if (-not $irisSysPath -or -not (Test-Path -LiteralPath $irisSysPath)) {
    $altIris = Join-Path $env:SystemRoot 'System32\drivers\QcomIris.sys'
    if (Test-Path -LiteralPath $altIris) { $irisSysPath = $altIris }
    elseif (-not $irisSysPath) { $irisSysPath = $altIris }
  }
  $out.qcomiris_sys_path = [string]$irisSysPath
  $out.files.qcomiris_sys = FilePe $irisSysPath

  # ---- MFT registry snapshot (native + WOW64 both views) ----
  $out.reg = [ordered]@{}
  $regKeys = @(
    @{ n = 'native_dec_clsid'; p = 'HKLM:\SOFTWARE\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}\InprocServer32' },
    @{ n = 'native_enc_clsid'; p = 'HKLM:\SOFTWARE\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4702}\InprocServer32' },
    @{ n = 'native_dec_mf'; p = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4701}' },
    @{ n = 'native_enc_mf'; p = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4702}' },
    @{ n = 'native_dec_cat'; p = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\Categories\{D6C02D4B-6833-45B4-971A-05A4B04BAB91}\{7a85501d-3c14-4f90-b217-5348454e4701}' },
    @{ n = 'native_enc_cat'; p = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\Categories\{F79EAC7D-E545-4387-BDEE-D647D7BDE42A}\{7a85501d-3c14-4f90-b217-5348454e4702}' },
    @{ n = 'wow6432_dec_clsid'; p = 'HKLM:\SOFTWARE\WOW6432Node\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4701}\InprocServer32' },
    @{ n = 'wow6432_enc_clsid'; p = 'HKLM:\SOFTWARE\WOW6432Node\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E4702}\InprocServer32' },
    @{ n = 'wow6432_dec_mf'; p = 'HKLM:\SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4701}' },
    @{ n = 'wow6432_enc_mf'; p = 'HKLM:\SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4702}' },
    @{ n = 'wow_sw_dec_mf'; p = 'HKLM:\SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4701}' },
    @{ n = 'wow_sw_enc_mf'; p = 'HKLM:\SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\{7a85501d-3c14-4f90-b217-5348454e4702}' }
  )
  foreach ($k in $regKeys) {
    $e = [ordered]@{ exists = 0; default = '' }
    try {
      if (Test-Path -LiteralPath $k.p) {
        $e.exists = 1
        $item = Get-ItemProperty -LiteralPath $k.p -ErrorAction Stop
        $def = $item.PSObject.Properties['(default)']
        if ($def) { $e.default = [string]$def.Value }
      }
    } catch { }
    $out.reg[$k.n] = $e
  }

  # ---- Native ARM64 MFTEnumEx ----
  $out.mft = ''
  $out.mft_err = ''
  if ($out.addtype_err -eq '') {
    try { $out.mft = [WoaMftApi]::EnumerateSummary() } catch { $out.mft_err = $_.Exception.Message }
  } else { $out.mft_err = $out.addtype_err }

  # ---- WOW64 (32-bit SysWOW64 powershell subprocess) MFTEnumEx ----
  # Use System.Diagnostics.Process with async stdout/stderr drain + strict 25s timeout:
  # `& $wowExe ... 2>&1` can block forever on WoA if the 32-bit process wedges or the
  # pipe-buffer fills, which also used to trigger a /run -> / second full timeout.
  $wowExe = Join-Path $env:SystemRoot 'SysWOW64\WindowsPowerShell\v1.0\powershell.exe'
  $out.wow_exe_exists = [int](Test-Path -LiteralPath $wowExe)
  $out.wow_raw = ''
  $out.wow_err = ''
  $out.wow_timed_out = 0
  if ((Test-Path -LiteralPath $wowExe) -and ($out.addtype_err -eq '')) {
    $wowTail = @'
  $cs2 = $csW
  try { Add-Type -TypeDefinition $cs2 -Language CSharp -ErrorAction Stop } catch { }
  $txt = ''
  try { $txt = [WoaMftApi]::EnumerateSummary() } catch { $txt = 'exc=' + $_.Exception.Message }
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes([string]$txt))
  Write-Output ('__E2E_WOW64_B64__' + $b64 + '__END__')
'@
    $wowScript = "& {`n  `$ErrorActionPreference = 'SilentlyContinue'`n  `$csW = @'`n" + $csMft + "`n'@`n" + $wowTail + "`n}`n"
    $wowEnc = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($wowScript))
    $procW = $null
    try {
      $psiW = New-Object System.Diagnostics.ProcessStartInfo
      $psiW.FileName = $wowExe
      $psiW.Arguments = '-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand ' + $wowEnc
      $psiW.UseShellExecute = $false
      $psiW.RedirectStandardInput = $true
      $psiW.RedirectStandardOutput = $true
      $psiW.RedirectStandardError = $true
      $psiW.CreateNoWindow = $true
      $procW = New-Object System.Diagnostics.Process
      $procW.StartInfo = $psiW
      $startedW = $procW.Start()
      if ($startedW) {
        try { $procW.StandardInput.Close() } catch { }
        # Async reads start immediately: avoids the child blocking on a full stdout/stderr pipe.
        $tOutW = $procW.StandardOutput.ReadToEndAsync()
        $tErrW = $procW.StandardError.ReadToEndAsync()
        $exitedW = $procW.WaitForExit(25000)
        if (-not $exitedW) {
          $out.wow_err = 'timeout 25s'
          $out.wow_timed_out = 1
          try { $procW.Kill() } catch { }
          try { [void]$procW.WaitForExit(1500) } catch { }
        }
        $soW = ''
        $seW = ''
        try { if ($tOutW.Wait(2000)) { $soW = [string]$tOutW.Result } } catch { }
        try { if ($tErrW.Wait(2000)) { $seW = [string]$tErrW.Result } } catch { }
        if (-not $exitedW) {
          if (-not $out.wow_err) { $out.wow_err = 'timeout 25s' }
        } elseif ($procW.ExitCode -ne 0 -and -not $out.wow_err) {
          $out.wow_err = "exit_code=$($procW.ExitCode)"
        }
        $out.wow_raw = (($soW + "`n" + $seW).Trim())
      } else {
        $out.wow_err = 'process start failed'
      }
    } catch {
      $out.wow_err = $_.Exception.Message
    } finally {
      if ($procW) { try { $procW.Dispose() } catch { } }
    }
  }

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64out = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__E2E_VIDEO_B64__' + $b64out + '__END__')
}
'''



def _decode_ok(raw: Any) -> tuple[bool, str, list[str]]:
    kv = parse_kv(raw)
    if kv.get("open", "0") != "1":
        return False, f"设备打开失败: {clip(raw, 100)}", [str(raw)]
    if parse_int(kv.get("open_status"), -1) != 0:
        return False, f"OPEN_SESSION status={kv.get('open_status')} handle={kv.get('handle', '-')}", [str(raw)]
    win_att = None
    st_bits: list[str] = []
    for att in range(3):
        st = parse_int(kv.get(f"st{att}"), None)
        ob = parse_int(kv.get(f"ob{att}"), 0) or 0
        fr = parse_int(kv.get(f"fr{att}"), 0) or 0
        if st is not None:
            st_bits.append(f"att{att}:st={st}/ob={ob}/fr={fr}")
        if st == 0 and ob > 0 and fr >= 1:
            win_att = att
            break
    if win_att is None:
        return False, " ".join(st_bits) or f"无解码响应: {clip(raw, 100)}", [str(raw)]
    ob = parse_int(kv.get(f"ob{win_att}"), 0) or 0
    fr = parse_int(kv.get(f"fr{win_att}"), 0) or 0
    nz = parse_int(kv.get("nz"), 0) or 0
    ok = ob > 0 and fr >= 1 and nz > 0
    detail = (
        f"dev={kv.get('dev', '-')} | {kv.get('dw', '?')}x{kv.get('dh', '?')} crop {kv.get('cw', '?')}x{kv.get('ch', '?')} "
        f"bd={kv.get('bd', '?')} | frames={fr} out={ob}B nz={nz} max={kv.get('maxv', '?')} | 附: {clip(raw, 150)}"
    )
    notes = [] if ok else [f"解码输出无效: out={ob} frames={fr} nonzero={nz}", clip(raw, 160)]
    return ok, detail, notes


def _encode_ok(raw: Any) -> tuple[bool, str, list[str]]:
    kv = parse_kv(raw)
    if kv.get("open", "0") != "1":
        return False, f"设备打开失败: {clip(raw, 100)}", [str(raw)]
    cst = parse_int(kv.get("create_status"), -1)
    cfgst = parse_int(kv.get("cfg_status"), -1)
    sst = parse_int(kv.get("submit_status"), -1)
    ob = parse_int(kv.get("out_bytes"), 0) or 0
    keyf = parse_int(kv.get("is_keyframe"), 0) or 0
    annexb = parse_int(kv.get("annexb"), 0) or 0
    frames = parse_int(kv.get("frames_encoded"), 0) or 0
    ok = cst == 0 and cfgst == 0 and sst == 0 and ob > 0 and keyf >= 1 and annexb == 1
    detail = (
        f"create={cst} cfg={cfgst} submit={sst} | out={ob}B frames={frames} key={keyf} "
        f"annexb={annexb} head={kv.get('head', '')} | stride={kv.get('cfg_stride', kv.get('aligned_stride', '?'))} "
        f"scanline={kv.get('cfg_scanline', kv.get('aligned_scanline', '?'))}"
    )
    notes = [] if ok else [f"编码结果不合格: {clip(raw, 160)}"]
    return ok, detail, notes


def eval_video(sb: Scoreboard, data: dict[str, Any], local_sizes: dict[str, int]) -> None:
    sec = "video"
    addtype_err = str(data.get("addtype_err", "") or "")
    if addtype_err:
        sb.add(sec, "远端 C# Add-Type 编译", False, f"异常: {clip(addtype_err, 140)}", [addtype_err])
        # still evaluate file/registry checks below; API-dependent checks will fail naturally
    else:
        sb.add(sec, "远端 C# Add-Type 编译", True, "WoaVideoApi + WoaMftApi 编译成功")

    # ---- 1. KMD device info ----
    raw_info = str(data.get("info", "") or "")
    kv = parse_kv(raw_info)
    core_state = parse_int(kv.get("core_state"), -1)
    codec_mask_raw = kv.get("codec_mask", "")
    try:
        codec_mask = int(codec_mask_raw, 0)
    except ValueError:
        codec_mask = -1
    ok_info = (
        kv.get("open") == "1"
        and core_state == 2
        and codec_mask == 0xF
        and (parse_int(kv.get("fw_load_rc"), 0) or 0) == 0
        and (parse_int(kv.get("init_rc"), 0) or 0) == 0
    )
    sb.add(
        sec,
        "\\\\.\\WinQcomIris GET_INFO: core ready + codec_mask 0xF",
        ok_info,
        f"dev={kv.get('dev', '-')} abi={kv.get('abi', '-')} core_state={core_state} codec_mask={codec_mask_raw or '-'} "
        f"fw_load_rc={kv.get('fw_load_rc', '-')} init_rc={kv.get('init_rc', '-')} last_error={kv.get('last_error', '-')} "
        f"fw={clip(kv.get('fw_version', ''), 40)}",
        [] if ok_info else [f"期望 core_state=2, codec_mask=0xF, fw_load_rc=0, init_rc=0 | raw={clip(raw_info, 160)}"],
    )

    # ---- 2-5. Decode H.264 / HEVC / VP9 / AV1 ----
    for name, key in (("H.264", "decode_h264"), ("HEVC", "decode_hevc"), ("VP9", "decode_vp9"), ("AV1", "decode_av1")):
        ok, detail, notes = _decode_ok(data.get(key, ""))
        sb.add(sec, f"硬件解码 {name} 128x128 (\\\\.\\WinQcomIris)", ok, detail, notes)

    # ---- 6-7. Encode H.264 / HEVC ----
    for name, key in (("H.264", "encode_h264"), ("HEVC", "encode_hevc")):
        ok, detail, notes = _encode_ok(data.get(key, ""))
        sb.add(sec, f"硬件编码 {name} 128x128 (Annex-B + keyframe)", ok, detail, notes)

    # ---- 8. ID3D11VideoDevice 7 DXVA profiles ----
    raw_prof = str(data.get("profiles", "") or "")
    pkv = parse_kv(raw_prof)
    count = parse_int(pkv.get("count"), 0) or 0
    prof_found: list[str] = []
    for i in range(count):
        g = str(pkv.get(f"p{i}", "") or "").strip().lower()
        if g and g != "err":
            prof_found.append(g)
    set_found = set(prof_found)
    missing = sorted(EXPECTED_DXVA_PROFILES - set_found)
    extra = sorted(set_found - EXPECTED_DXVA_PROFILES)
    fmt_ok = True
    fmt_bad: list[str] = []
    for i in range(len(prof_found)):
        f = str(pkv.get(f"f{i}", "") or "")
        parts = f.split("/")
        sup_nv12 = parse_int(parts[0], -1) if len(parts) >= 1 else -1
        sup_p010 = parse_int(parts[1], -1) if len(parts) >= 2 else -1
        if sup_nv12 != 1 and sup_p010 != 1:
            fmt_ok = False
            fmt_bad.append(f"p{i} fmt={f or '-'}")
    ok_prof = (
        pkv.get("load") == "1"
        and pkv.get("proc") == "1"
        and is_zero_hex(pkv.get("hr", "0x0"))
        and pkv.get("ptr") == "1"
        and count == 7
        and not missing
        and not extra
        and fmt_ok
    )
    prof_names = {
        "1b81be68-a0c7-11d3-b984-00c04f2e73c5": "H264",
        "1b81be69-a0c7-11d3-b984-00c04f2e73c5": "H264_FGT",
        "5b11d51b-2f4c-4452-bcc3-09f2a1160cc0": "HEVC",
        "107af0e0-ef1a-4d19-aba8-67a163073d13": "HEVC10",
        "463707f8-a1d0-4585-876d-83aa6d60b89e": "VP9",
        "a4c749ef-6ecf-48aa-8448-50a7a1165ff7": "VP9_10b",
        "b8be4ccb-cf53-46ba-8d59-d6b8a6da5d2a": "AV1",
    }
    prof_summary = ",".join(prof_names.get(g, g[:8]) for g in prof_found)
    notes: list[str] = []
    if not ok_prof:
        notes.append(f"count={count} found={len(prof_found)} missing={len(missing)} extra={len(extra)}")
        if missing:
            notes.append("missing: " + ", ".join(missing))
        if extra:
            notes.append("extra: " + ", ".join(extra))
        if fmt_bad:
            notes.append("无支持格式: " + "; ".join(fmt_bad))
        notes.append(f"raw: {clip(raw_prof, 160)}")
    sb.add(
        sec,
        "ID3D11VideoDevice 7 个 DXVA profile (NV12/P010)",
        ok_prof,
        f"load={pkv.get('load', '-')} proc={pkv.get('proc', '-')} hr={pkv.get('hr', '-')} count={count} "
        f"profiles=[{prof_summary}] NV12/P010={'OK' if fmt_ok else 'BAD'}",
        notes,
    )

    # ---- 9. Zero-copy (env + zc=1 open probe + log/attach evidence) ----
    envd = as_dict(data.get("env"))
    raw_zc = str(data.get("zc", "") or "")
    zv = parse_kv(raw_zc)
    zc_probe_ok = zv.get("open") == "1" and parse_int(zv.get("status"), -1) == 0 and (parse_int(zv.get("handle"), 0) or 0) > 0
    zc_open_lines = [str(x) for x in as_list(data.get("zc_open_lines"))]
    zc_attach_lines = [str(x) for x in as_list(data.get("zc_attach_lines"))]
    zc_log_ok = len(zc_open_lines) > 0
    attach_ok_count = 0
    attach_last_rc = ""
    for ln in zc_attach_lines:
        m = re.search(r"rc=(0x[0-9A-Fa-f]+)", ln)
        if m:
            attach_last_rc = m.group(1)
            if int(m.group(1), 16) == 0:
                attach_ok_count += 1
    env_missing = [f"{k}={envd.get(k, '') or '<unset>'}" for k in EXPECTED_ENV_VARS if str(envd.get(k, '') or '').strip() != "1"]
    env_ok = not env_missing
    ok_zc = zc_probe_ok and env_ok
    detail_zc = (
        f"probe: status={zv.get('status', '-')} handle={zv.get('handle', '-')} | "
        f"zc=1 log={'有' if zc_log_ok else '未捕获(计数器/环形日志)'} | "
        f"ZC_ATTACH rc=0x00000000 x{attach_ok_count}"
        + (f" (last {attach_last_rc})" if attach_last_rc else " (历史无 attach，仅证据)")
        + f" | env={'3/3' if env_ok else '缺失: ' + ','.join(env_missing)}"
    )
    notes_zc: list[str] = []
    if not zc_probe_ok:
        notes_zc.append(f"ZC OPEN_SESSION(flags=3) 探针失败: {clip(raw_zc, 160)}")
    if env_missing:
        notes_zc.append("环境变量未设置: " + ", ".join(env_missing))
    if zc_log_ok:
        notes_zc.append("IRIS_OPEN zc=1: " + clip(zc_open_lines[-1], 140))
    sb.add(sec, "零拷贝 ZC zc=1 (env 3项 + OPEN flags=3 探针 + 日志证据)", ok_zc, detail_zc, notes_zc)

    # ---- 10-11. MFT enum native ARM64 + WOW64 ----
    raw_mft = str(data.get("mft", "") or "")
    mkv = parse_kv(raw_mft)

    def _mft_ok(kv: dict[str, str], is64_expect: str, raw_txt: str, err_txt: str) -> tuple[bool, str, list[str]]:
        ok = (
            kv.get("is64") == is64_expect
            and is_zero_hex(kv.get("mf", "0x0"))
            and kv.get("dec_all_match") == "1"
            and kv.get("enc_all_match") == "1"
            and all(kv.get(f"dec_{c}_match") == "1" for c in ("H264", "HEVC", "VP9", "AV1"))
            and all(kv.get(f"enc_{c}_match") == "1" for c in ("H264", "HEVC"))
        )
        dec_hit = sum(1 for c in ("H264", "HEVC", "VP9", "AV1") if kv.get(f"dec_{c}_match") == "1")
        enc_hit = sum(1 for c in ("H264", "HEVC") if kv.get(f"enc_{c}_match") == "1")
        det = (
            f"is64={kv.get('is64', '-')} ptr={kv.get('ptr', '-')} mf={kv.get('mf', '-')} | "
            f"dec_all={kv.get('dec_all_n', '-')}(match={kv.get('dec_all_match', '-')}) "
            f"enc_all={kv.get('enc_all_n', '-')}(match={kv.get('enc_all_match', '-')}) | "
            f"dec H264/HEVC/VP9/AV1={dec_hit}/4 enc H264/HEVC={enc_hit}/2 | "
            f"name={clip(kv.get('dec_name', '') or '-', 40)}"
        )
        nts = [] if ok else [f"raw: {clip(raw_txt, 180) or '<empty>'}", f"err: {clip(err_txt, 100) or '-'}"]
        return ok, det, nts

    ok_mft, det_mft, notes_mft = _mft_ok(mkv, "1", raw_mft, str(data.get("mft_err", "") or ""))
    sb.add(sec, "ARM64 原生 MFTEnumEx (解码 H264/HEVC/VP9/AV1 + 编码 H264/HEVC)", ok_mft, det_mft, notes_mft)

    # WOW64 result lives in wow_raw marker
    wow_raw = str(data.get("wow_raw", "") or "")
    wow_kv: dict[str, str] = {}
    wow_decoded_txt = ""
    m_wow = re.search(r"__E2E_WOW64_B64__([A-Za-z0-9+/=\s]+?)__END__", wow_raw)
    if m_wow:
        try:
            wb = re.sub(r"\s+", "", m_wow.group(1))
            wow_decoded_txt = base64.b64decode(wb).decode("utf-8", errors="replace")
            wow_kv = parse_kv(wow_decoded_txt)
        except Exception as exc:
            wow_decoded_txt = f"decode_exc={exc}"
            wow_kv = {}
    ok_wow, det_wow, notes_wow = _mft_ok(wow_kv, "0", wow_decoded_txt, str(data.get("wow_err", "") or ""))
    if not m_wow:
        wow_err_s = str(data.get("wow_err", "") or "")
        if data.get("wow_timed_out") or "timeout 25s" in wow_err_s:
            det_wow = "WOW64 枚举超时 (25s 强杀, marker 缺失)"
        else:
            det_wow = "WOW64 枚举无输出 (marker 缺失)"
        notes_wow = [
            f"wow_exe_exists={data.get('wow_exe_exists', '-')} wow_err={clip(wow_err_s, 80) or '-'}",
            f"wow_raw: {clip(wow_raw, 140) or '<empty>'}",
        ]
    sb.add(sec, "WOW64 (SysWOW64 32 位) MFTEnumEx (解码 4 codec + 编码 2 codec)", ok_wow, det_wow, notes_wow)

    # ---- 12. MFT DLL/firmware files: presence + PE machine + size vs local dist ----
    files = as_dict(data.get("files"))
    f_nat = as_dict(files.get("mft_native"))
    f_x86 = as_dict(files.get("mft_x86"))
    f_fw = as_dict(files.get("vpu_fw"))
    f_sys = as_dict(files.get("qcomiris_sys"))

    def _fsize(fd: dict[str, Any], key: str) -> tuple[bool, str]:
        ex = int(fd.get("exists", 0) or 0) == 1
        sz = parse_int(fd.get("size"), 0) or 0
        exp = local_sizes.get(key, 0)
        size_ok = (sz == exp) if exp > 0 else (sz > 0)
        return ex and size_ok, f"{sz}B/{exp or '?'}B"

    nat_sz_ok, nat_sz = _fsize(f_nat, "WinQcomIrisMft.dll")
    x86_sz_ok, x86_sz = _fsize(f_x86, "WinQcomIrisMft_x86.dll")
    fw_sz_ok, fw_sz = _fsize(f_fw, "vpu33_4v.mbn")
    sys_ok, sys_sz = _fsize(f_sys, "QcomIris.sys")
    nat_pe = str(f_nat.get("machine", "") or "").lower()
    x86_pe = str(f_x86.get("machine", "") or "").lower()
    ok_files = (
        nat_sz_ok and x86_sz_ok and fw_sz_ok and sys_ok
        and nat_pe == "0xaa64" and x86_pe in ("0x14c", "0x014c")
    )
    notes_files: list[str] = []
    if not ok_files:
        notes_files.append(
            f"native: exists={f_nat.get('exists')} size={nat_sz} pe={nat_pe or '-'} | "
            f"x86: exists={f_x86.get('exists')} size={x86_sz} pe={x86_pe or '-'} | "
            f"fw: exists={f_fw.get('exists')} size={fw_sz} | sys: exists={f_sys.get('exists')} size={sys_sz} "
            f"path={f_sys.get('path', '') or data.get('qcomiris_sys_path', '') or '-'}"
        )
    # registry keys (both native + WOW64 views)
    reg = as_dict(data.get("reg"))
    reg_need_native = ("native_dec_clsid", "native_enc_clsid", "native_dec_mf", "native_enc_mf")
    reg_need_wow = ("wow6432_dec_clsid", "wow6432_enc_clsid", "wow6432_dec_mf", "wow6432_enc_mf", "wow_sw_dec_mf", "wow_sw_enc_mf")
    reg_missing = [k for k in reg_need_native + reg_need_wow if int(as_dict(reg.get(k)).get("exists", 0) or 0) != 1]
    ok_files2 = ok_files and not reg_missing
    if reg_missing:
        notes_files.append("MFT 注册键缺失: " + ", ".join(reg_missing))
    detail_files = (
        f"Mft.dll {nat_sz} {nat_pe or '-'} | Mft_x86.dll {x86_sz} {x86_pe or '-'} | "
        f"vpu33_4v.mbn {fw_sz} | QcomIris.sys {sys_sz} | MFT reg(native+WOW64)="
        f"{'OK' if not reg_missing else '缺 ' + str(len(reg_missing))}"
    )
    sb.add(sec, "QcomIris MFT DLL/固件文件 (大小+PE架构) & 注册表项", ok_files2, detail_files, notes_files)


# ===========================================================================
# Section 4: gpu (3D/Compute/D3D12/Vulkan/OpenCL + adreno750.log)
# ===========================================================================
GPU_CS = r'''
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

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
'''


GPU_PS = r'''
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
  $out.computer = $env:COMPUTERNAME
  $out.psver = $PSVersionTable.PSVersion.ToString()
  $out.addtype_err = ''
  $out.boost = 'ERR'
  $out.d3d12 = 'ERR'
  $out.vulkan = 'ERR'
  $out.opencl = 'ERR'

  $cs = @'
__GPU_CS__
'@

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

  # ---- adreno750.log snapshot BEFORE load ----
  $logPath = 'C:\Users\Public\adreno750.log'
  if (-not (Test-Path -LiteralPath $logPath)) {
    $alt = Join-Path $env:SystemRoot 'Temp\adreno750.log'
    if (Test-Path -LiteralPath $alt) { $logPath = $alt }
  }
  $out.log_path = $logPath
  $out.log_exists = [int](Test-Path -LiteralPath $logPath)
  $preText = Read-TailShared $logPath 262144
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
  $out.pre_devfreq = @($preDev)

  $cr0 = Get-Item -LiteralPath 'C:\Users\Public\adreno750_crash.log' -ErrorAction SilentlyContinue
  if ($cr0) { $out.crash_log_before = "$($cr0.Length)|$($cr0.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))" } else { $out.crash_log_before = '' }

  $out.video = @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object {
    "$([string]$_.Name)|$([string]$_.Status)|$([string]$_.ConfigManagerErrorCode)|$([string]$_.CurrentRefreshRate)|$($_.CurrentHorizontalResolution)x$($_.CurrentVerticalResolution)"
  })

  # ---- compile proven GPU test classes ----
  try {
    if (-not ('GpuFsV1BoostApi' -as [type])) { Add-Type -TypeDefinition $cs -Language CSharp -ErrorAction Stop }
  } catch { $out.addtype_err = $_.Exception.Message }

  if ($out.addtype_err -eq '') {
    # 1) D3D11 heavy load (~1.5s, Compute preferred / Clear fallback)
    try { $out.boost = [GpuFsV1BoostApi]::Run(1500) } catch { $out.boost = 'exc=' + $_.Exception.Message }
    # 2) D3D12 Clear -> Barrier -> CopyTextureRegion -> Fence -> Readback
    try { $out.d3d12 = [GpuFsV1D3D12Api]::TestD3D12() } catch { $out.d3d12 = 'exc=' + $_.Exception.Message }
    # 3) Vulkan (vulkan_freedreno.dll)
    try { $out.vulkan = [GpuFsV1VkApi]::Probe() } catch { $out.vulkan = 'exc=' + $_.Exception.Message }
    # 4) OpenCL (OpenCL.dll ICD loader)
    try { $out.opencl = [GpuFsV1ClApi]::Probe() } catch { $out.opencl = 'exc=' + $_.Exception.Message }
  }

  # ---- wait for Adreno750 ring-buffer flush (every 2s) and diff new lines ----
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
      $hit903 = @($newLines | Where-Object { $_ -match 'opp=11\s*\(903(?:000000)?MHz|->11\(903(?:000000)?MHz\)' })
      if ($hit903.Count -gt 0) { break }
    }
  }
  $out.waited_ms = $waited
  $out.new_lines = @($newLines)
  $out.new_bytes = 0
  if ($postText) { $out.new_bytes = $postText.Length }

  $lines = @($postText -split "`r?`n")
  $out.dfps_lines = @($lines | Where-Object { $_ -match 'HW DFPS switch|CommitVidPn[^\r\n]*hz=\d+' } | Select-Object -Last 12)
  $out.dspp_lines = @($lines | Where-Object { $_ -match 'DSPP.*gamma|gamma.*DSPP' } | Select-Object -Last 10)
  $out.ifpc_lines = @($lines | Where-Object { $_ -match 'FEATURE_IFPC|ifpc_fw=|runtime_ifpc=|IFPC GX collapse' } | Select-Object -Last 10)
  $out.mpo_lines = @($lines | Where-Object { $_ -match 'MPO3 state active=|MPO3 HW commit|CheckMPO3 ACCEPT|d10Mpo=' } | Select-Object -Last 12)
  $out.display_lines = @($lines | Where-Object { $_ -match 'DPU10 4-slice VERIFIED|DPU10 CTL1 .* LIVE \d+x\d+@\d+Hz|HW DFPS switch' } | Select-Object -Last 12)
  $out.log_error_lines = @($lines | Where-Object { $_ -match 'TDR|timeout|watchdog|HANG|WHEA|BUGCHECK|ABORT ' } | Select-Object -Last 12)

  $cr1 = Get-Item -LiteralPath 'C:\Users\Public\adreno750_crash.log' -ErrorAction SilentlyContinue
  if ($cr1) { $out.crash_log_after = "$($cr1.Length)|$($cr1.LastWriteTime.ToString('yyyy-MM-dd HH:mm:ss'))" } else { $out.crash_log_after = '' }

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__E2E_GPU_B64__' + $b64 + '__END__')
}
'''


def _lines(data: dict[str, Any], key: str) -> list[str]:
    return [str(x) for x in as_list(data.get(key))]


def eval_gpu(sb: Scoreboard, data: dict[str, Any]) -> None:
    sec = "gpu"
    addtype_err = str(data.get("addtype_err", "") or "")
    if addtype_err:
        sb.add(sec, "远端 GPU C# Add-Type 编译", False, f"异常: {clip(addtype_err, 140)}", [addtype_err])

    # ---- 1. D3D11 heavy load (Compute preferred / Clear fallback) ----
    raw = str(data.get("boost", "") or "")
    kv = parse_kv(raw)
    mode = kv.get("mode", "none")
    hr = kv.get("hr", "")
    removed = kv.get("removed", "")
    n = parse_int(kv.get("dispatch_count"), 0) or 0
    elapsed = parse_int(kv.get("elapsed_ms"), 0) or 0
    ok_boost = mode in ("compute", "clear") and is_zero_hex(hr) and is_zero_hex(removed) and elapsed >= 1200 and n > 0
    detail = (
        f"mode={mode} adapter={clip(kv.get('adapter', ''), 32) or '-'} used={kv.get('used', '-')} "
        f"dispatches={n} elapsed={elapsed}ms readback={kv.get('readback', '-')} hr={hr or '-'} "
        f"DeviceRemovedReason={removed or '-'} FL={kv.get('fl', '-')}"
    )
    notes: list[str] = []
    if not ok_boost:
        notes.append(f"raw: {clip(raw, 200) or '<empty>'}")
    if kv.get("exc"):
        notes.append(f"exc: {clip(kv.get('exc'), 120)}")
    if kv.get("note"):
        notes.append(f"note: {clip(kv.get('note'), 120)}")
    sb.add(sec, "D3D11 3D/Compute 满载 (~1.5s, Compute 优先/Clear 回退)", ok_boost, detail, notes)

    # ---- 2. D3D12 pipeline: Clear -> Barrier -> CopyTextureRegion -> Fence -> Readback ----
    raw = str(data.get("d3d12", "") or "")
    kv = parse_kv(raw)
    created = kv.get("created") == "1"
    hexkeys = (
        "dev_hr", "queue_hr", "alloc_hr", "list_hr", "heap_hr", "rt_res_hr",
        "rb_res_hr", "close_hr", "fence_hr", "signal_hr", "map_hr", "removed",
    )
    hr_bad = {k: kv.get(k, "") for k in hexkeys if not is_zero_hex(kv.get(k, ""))}
    fence_completed = parse_int(kv.get("fence_completed"), 0) or 0
    rgba = kv.get("rgba", "")
    ok_d3d12 = created and not hr_bad and kv.get("rtv") == "1" and fence_completed >= 1 and rgba == EXPECTED_RGBA
    detail = (
        f"created={kv.get('created', '-')} adapter={clip(kv.get('adapter', ''), 28) or '-'} min_fl={kv.get('min_fl', '-')} "
        f"fence_completed={fence_completed} in {kv.get('fence_wait_ms', '-')}ms rgba={rgba or '-'} (期望 {EXPECTED_RGBA}) "
        f"removed={kv.get('removed', '-')}"
    )
    notes = []
    if not ok_d3d12:
        if hr_bad:
            notes.append("非零 HRESULT: " + " ".join(f"{k}={v or '-'}" for k, v in hr_bad.items()))
        notes.append(f"raw: {clip(raw, 200) or '<empty>'}")
    if kv.get("exc"):
        notes.append(f"exc: {clip(kv.get('exc'), 120)}")
    sb.add(sec, "D3D12 Clear→Barrier→CopyTextureRegion→Fence→Readback", ok_d3d12, detail, notes)

    # ---- 3. Vulkan ----
    raw = str(data.get("vulkan", "") or "")
    kv = parse_kv(raw)
    loaded = kv.get("loaded") == "1"
    dev_count = parse_int(kv.get("dev_count"), 0) or 0
    name = kv.get("name", "")
    ok_vk_load = (
        loaded
        and is_zero_hex(kv.get("create", ""))
        and is_zero_hex(kv.get("enum1", ""))
        and is_zero_hex(kv.get("enum2", ""))
        and dev_count >= 1
        and bool(name)
    )
    sb.add(
        sec,
        "Vulkan 加载 + vkCreateInstance + vkEnumeratePhysicalDevices",
        ok_vk_load,
        f"loaded={int(loaded)} create={kv.get('create', '-')} enum={kv.get('enum1', '-')}/{kv.get('enum2', '-')} "
        f"dev_count={dev_count} deviceName={clip(name, 40) or '-'}",
        [] if ok_vk_load else [f"raw: {clip(raw, 200)}", f"exc: {clip(kv.get('exc', ''), 100)}"],
    )
    api = kv.get("api", "")
    nums = [int(x) for x in re.findall(r"\d+", api)[:3]] + [0, 0, 0]
    maj, mn = nums[0], nums[1]
    ok_api = (maj == 1 and mn >= 4) or maj > 1
    qfam_count = parse_int(kv.get("qfam_count"), 0) or 0
    q_graphics = parse_int(kv.get("q_graphics"), 0) or 0
    ok_vk_dev = ("Adreno" in name or "750" in name) and ok_api and qfam_count >= 1 and q_graphics >= 1
    sb.add(
        sec,
        "Vulkan 设备名 / apiVersion 1.4.x / 图形队列族",
        ok_vk_dev,
        f"deviceName={clip(name, 40) or '-'} api={api or '-'} vendor={kv.get('vendor', '-')} device={kv.get('device', '-')} "
        f"qfam_count={qfam_count} graphicsFamilies={q_graphics} totalQueues={kv.get('q_total', '-')}",
        [] if ok_vk_dev else [f"期望 Adreno/750, api>=1.4, graphics family>=1 | raw: {clip(raw, 180)}"],
    )

    # ---- 4. OpenCL ----
    raw = str(data.get("opencl", "") or "")
    kv = parse_kv(raw)
    loaded = kv.get("loaded") == "1"
    plat_count = parse_int(kv.get("plat_count"), 0) or 0
    dev_count = parse_int(kv.get("dev_count"), 0) or 0
    ok_cl_enum = (
        loaded
        and is_zero_hex(kv.get("plat_hr", ""))
        and is_zero_hex(kv.get("dev_hr", ""))
        and is_zero_hex(kv.get("dev_hr2", ""))
        and plat_count >= 1
        and dev_count >= 1
    )
    sb.add(
        sec,
        "OpenCL 平台/设备枚举 (OpenCL.dll ICD loader)",
        ok_cl_enum,
        f"loaded={int(loaded)} platforms={plat_count} devices={dev_count} "
        f"platform={clip(kv.get('plat_name', ''), 34) or '-'} device={clip(kv.get('dev_name', ''), 34) or '-'}",
        [] if ok_cl_enum else [f"raw: {clip(raw, 200)}", f"exc: {clip(kv.get('exc', ''), 100)}"],
    )
    dev_name = kv.get("dev_name", "")
    plat_name = kv.get("plat_name", "")
    dev_version = kv.get("dev_version", "")
    plat_version = kv.get("plat_version", "")
    compute_units = parse_int(kv.get("compute_units"), 0) or 0
    cl_name_ok = ("Adreno" in dev_name or "Adreno" in plat_name) and "750" in (dev_name + plat_name)
    cl_ver_ok = any("OpenCL 3.0" in v or "OpenCL 3.1" in v for v in (dev_version, plat_version))
    ok_cl_dev = cl_name_ok and cl_ver_ok and compute_units >= 1
    sb.add(
        sec,
        "OpenCL 3.0/3.1 设备版本 & Compute Units",
        ok_cl_dev,
        f"dev_version={clip(dev_version, 32) or '-'} OpenCL_C={clip(kv.get('clc_version', ''), 26) or '-'} "
        f"compute_units={compute_units} max_clock={kv.get('max_clock_mhz', '-')}MHz global_mem={kv.get('global_mem_mb', '-')}MiB",
        [] if ok_cl_dev else [f"期望 Adreno 750 + OpenCL 3.0/3.1 + CU>=1 | raw: {clip(raw, 180)}"],
    )

    # ---- 5. adreno750.log: 144Hz DFPS ----
    dfps_lines = _lines(data, "dfps_lines")
    new_lines = _lines(data, "new_lines")
    hit_dfps = next((l for l in dfps_lines + new_lines if re.search(r"HW DFPS switch -> 144 Hz|@144Hz", l)), "")
    video_rows = _lines(data, "video")
    wmi_144 = ""
    for v in video_rows:
        parts = v.split("|")
        if len(parts) >= 4 and parts[2] == "0" and parts[3] == "144":
            wmi_144 = v
            break
    ok_dfps = bool(hit_dfps) or bool(wmi_144)
    if hit_dfps:
        detail = clip(hit_dfps, 120)
    elif wmi_144:
        detail = f"日志尾部未见 DFPS 行; WMI 当前刷新率=144Hz ({clip(wmi_144, 70)})"
    else:
        detail = "日志尾部无 144Hz DFPS 行, WMI 亦未显示 144Hz"
    sb.add(sec, "adreno750.log: 144Hz DFPS (HW DFPS switch -> 144 Hz)", ok_dfps, detail, [] if ok_dfps else [f"dfps_lines={len(dfps_lines)} new_lines={len(new_lines)}"])

    # ---- 6. adreno750.log: DSPP Gamma (HW LUT) ----
    dspp_lines = _lines(data, "dspp_lines")
    hit_dspp = next(
        (l for l in reversed(dspp_lines) if re.search(r"DSPP GC HW gamma ready|HW DSPP gamma re-applied|HW DSPP GC apply|DSPP.*gamma|gamma.*DSPP", l, re.IGNORECASE)),
        "",
    )
    ok_dspp = bool(hit_dspp)
    sb.add(
        sec,
        "adreno750.log: DSPP Gamma (HW LUT pre/post gamma)",
        ok_dspp,
        clip(hit_dspp, 120) if hit_dspp else f"未在日志尾部找到 DSPP gamma 行 (dspp_lines={len(dspp_lines)})",
        [] if ok_dspp else ["期望匹配: DPU10 DSPP GC HW gamma ready / HW DSPP gamma re-applied / HW DSPP GC apply"],
    )

    # ---- 7. adreno750.log: IFPC ----
    ifpc_lines = _lines(data, "ifpc_lines")
    hit_ifpc = next((l for l in reversed(ifpc_lines) if re.search(r"HFI FEATURE_IFPC send|ifpc_fw=1|IFPC GX collapse", l)), "")
    skipped_ifpc = next((l for l in reversed(ifpc_lines) if "FEATURE_IFPC skipped" in l), "")
    ok_ifpc = bool(hit_ifpc) and "FEATURE_IFPC skipped" not in hit_ifpc
    detail = clip(hit_ifpc, 120) if hit_ifpc else (
        f"仅见 IFPC skipped: {clip(skipped_ifpc, 90)}" if skipped_ifpc else f"未在日志尾部找到 IFPC 行 (ifpc_lines={len(ifpc_lines)})"
    )
    sb.add(sec, "adreno750.log: IFPC (HFI FEATURE_IFPC + ifpc_fw=1 / GX collapse)", ok_ifpc, detail, [] if ok_ifpc else [f"ifpc_lines={len(ifpc_lines)}"])

    # ---- 8. adreno750.log: MPO3 status ----
    mpo_lines = _lines(data, "mpo_lines")
    last_state = ""
    last_d10 = ""
    last_commit = ""
    saw_accept = False
    for ln in mpo_lines:
        m = re.search(r"MPO3 state active=(\d+) commits=(\d+) iflips=(\d+) multi=(\d+)", ln)
        if m:
            last_state = f"active={m.group(1)} commits={m.group(2)} iflips={m.group(3)} multi={m.group(4)}"
        m2 = re.search(r"d10Mpo=(\d+)", ln)
        if m2:
            last_d10 = m2.group(1)
        m3 = re.search(r"MPO3 HW commit #(\d+)", ln)
        if m3:
            last_commit = m3.group(1)
        if "CheckMPO3 ACCEPT" in ln:
            saw_accept = True
    mpo_ev = bool(last_state) or bool(last_d10) or bool(last_commit) or saw_accept or bool(mpo_lines)
    ok_mpo = mpo_ev
    detail = (
        f"MPO3: {last_state or 'state 未见'} | d10Mpo={last_d10 or '-'} | HW commit=#{last_commit or '-'} | "
        f"ACCEPT multi-plane={'是' if saw_accept else '否'} | mpo_lines={len(mpo_lines)}"
    )
    sb.add(sec, "adreno750.log: MPO3 状态 (active / d10Mpo / HW commit)", ok_mpo, detail, [] if ok_mpo else ["日志尾部无任何 MPO3/MPO 行"])

    # ---- 9. adreno750.log: devfreq 903MHz OPP ----
    pre_dev_raw = _lines(data, "pre_devfreq")
    entries: list[dict[str, Any]] = []
    for l in new_lines:
        e = parse_devfreq_line(l)
        if e:
            entries.append(e)
    pre_parsed: list[dict[str, Any]] = []
    for l in pre_dev_raw:
        e = parse_devfreq_line(l)
        if e:
            pre_parsed.append(e)
    chosen: dict[str, Any] | None = None
    chosen_src = ""
    if entries:
        chosen = max(entries, key=lambda x: x["mhz"])
        chosen_src = "测试期间新增"
    elif pre_parsed:
        chosen = pre_parsed[-1]
        chosen_src = "测试前最新行"
    if chosen is None:
        ok_dev = False
        detail = "未在 adreno750.log 找到 devfreq 行 (legacy simple_ondemand 或 v1.2.6.x ondemand/wake/idle)"
        notes_dev = [f"new_lines={len(new_lines)} pre_devfreq={len(pre_dev_raw)}"]
    else:
        tgpu = chosen["tgpu"]
        temp_ok = -40 <= tgpu <= 130
        boost_ok = chosen["mhz"] >= 900 or chosen["opp"] >= 11
        ok_dev = boost_ok and temp_ok
        detail = (
            f"opp={chosen['opp']} ({chosen['mhz']}MHz) busy={chosen['busy']}% Tgpu={tgpu:g}C cool={chosen['cool']} "
            f"来源={chosen_src}"
        )
        notes_dev = []
        if not boost_ok:
            notes_dev.append(f"未升到 903MHz: 当前 {chosen['mhz']}MHz (opp={chosen['opp']})，新增 devfreq 行={len(entries)}")
        if not temp_ok:
            notes_dev.append(f"Tgpu 温度异常: {tgpu}C")
    sb.add(sec, "adreno750.log: devfreq 903MHz OPP (opp=11)", ok_dev, detail, notes_dev)

    # ---- 10. adreno750.log: no abnormal lines + crash.log unchanged ----
    bad_lines = [l for l in new_lines if BAD_LOG_RE.search(l) and "GPU inactive" not in l]
    crash_before = str(data.get("crash_log_before", "") or "")
    crash_after = str(data.get("crash_log_after", "") or "")
    crash_unchanged = crash_before == crash_after
    ok_clean = not bad_lines and crash_unchanged
    detail = f"测试期间异常行={len(bad_lines)} | crash.log={'未更新' if crash_unchanged else '发生变化'} (before={crash_before or '无'} after={crash_after or '无'})"
    notes_clean: list[str] = []
    for l in bad_lines[:4]:
        notes_clean.append(f"bad: {clip(l, 140)}")
    if not crash_unchanged:
        notes_clean.append(f"adreno750_crash.log 更新: {crash_before or '无'} -> {crash_after or '无'}")
    log_err_lines = _lines(data, "log_error_lines")
    if not ok_clean and log_err_lines:
        notes_clean.append("尾部错误行示例: " + clip(log_err_lines[-1], 120))
    sb.add(sec, "adreno750.log: 测试期间无 TDR/timeout/watchdog/WHEA/crash 且 crash.log 未更新", ok_clean, detail, notes_clean)


# ===========================================================================
# Main
# ===========================================================================
def parse_sections(value: str | None) -> list[str]:
    if value is None:
        return list(ALL_SECTIONS)
    tokens = [t.strip().lower() for t in value.split(",") if t.strip()]
    if not tokens:
        raise SystemExit(f"--only 不能为空（可选: {', '.join(ALL_SECTIONS)}）")
    unknown = [t for t in tokens if t not in ALL_SECTIONS]
    if unknown:
        raise SystemExit(f"--only 未知章节: {', '.join(unknown)}（可选: {', '.join(ALL_SECTIONS)}）")
    return [s for s in ALL_SECTIONS if s in tokens]


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="WoA 一键端到端验收: 驱动/传感器/硬件视频编解码/GPU + adreno750.log"
    )
    ap.add_argument("--ip", default=None, help="平板 IP（省略时扫描 192.168.31.0/24:8765）")
    ap.add_argument("--only", default=None, help="仅运行指定章节，逗号分隔: drivers,sensors,video,gpu")
    ap.add_argument("--timeout", type=float, default=180.0, help="单章节远程 PowerShell 超时秒数（默认 180）")
    args = ap.parse_args(argv)

    sections = parse_sections(args.only)
    ip = pick_ip(args.ip)
    local_expected = local_expected_drivers()
    local_sizes = local_file_sizes()
    sb = Scoreboard()
    t0 = time.time()
    print(
        f"[E2E] 目标 {ip}:{TABLET_PORT} | 章节: {', '.join(sections)} | "
        f"本地期望: Adreno750={local_expected.get('Adreno750') or '?'} "
        f"QcomIris={local_expected.get('QcomIris') or '?'} QcomSensors={local_expected.get('QcomSensors') or '?'}",
        flush=True,
    )

    total_secs = len(sections)
    idx = 0

    def _step(label: str) -> None:
        nonlocal idx
        idx += 1
        print(f"[{idx}/{total_secs}] {label} ...", flush=True)

    if "drivers" in sections:
        _step("drivers: 驱动版本 / PnP OK / 服务 / 稳定性事件 / GPU Video 环境变量")
        try:
            data = run_ps(ip, DRIVERS_PS, "E2E_DRIVERS", timeout=min(args.timeout, 90.0))
            eval_drivers(sb, data, local_expected)
        except Exception as exc:
            sb.add("drivers", "远程采集 drivers", False, f"{type(exc).__name__}: {clip(exc, 140)}", [str(exc)])

    if "sensors" in sections:
        _step("sensors: WinRT Accelerometer / Gyrometer / LightSensor / SimpleOrientationSensor")
        try:
            data = run_ps(ip, SENSORS_PS, "E2E_SENSORS", timeout=min(args.timeout, 60.0))
            eval_sensors(sb, data)
        except Exception as exc:
            sb.add("sensors", "远程采集 sensors", False, f"{type(exc).__name__}: {clip(exc, 140)}", [str(exc)])

    if "video" in sections:
        _step("video: WinQcomIris 解码(H264/HEVC/VP9/AV1) + 编码(H264/HEVC) + DXVA 7 profiles + ZC + MFT enum")
        try:
            ps = VIDEO_PS
            ps = ps.replace("__VIDEO_CS__", VIDEO_CS.strip())
            ps = ps.replace("__MFT_CS__", MFT_CS.strip())
            ps = ps.replace("__B64_H264__", B64_H264)
            ps = ps.replace("__B64_HEVC__", B64_HEVC)
            ps = ps.replace("__B64_VP9__", B64_VP9)
            ps = ps.replace("__B64_AV1__", B64_AV1)
            data = run_ps(ip, ps, "E2E_VIDEO", timeout=args.timeout)
            eval_video(sb, data, local_sizes)
        except Exception as exc:
            sb.add("video", "远程采集 video", False, f"{type(exc).__name__}: {clip(exc, 140)}", [str(exc)])

    if "gpu" in sections:
        _step("gpu: D3D11 满载 / D3D12 / Vulkan / OpenCL + adreno750.log (144Hz/DSPP/IFPC/MPO/903MHz)")
        try:
            ps = GPU_PS.replace("__GPU_CS__", GPU_CS.strip())
            data = run_ps(ip, ps, "E2E_GPU", timeout=args.timeout)
            eval_gpu(sb, data)
        except Exception as exc:
            sb.add("gpu", "远程采集 gpu", False, f"{type(exc).__name__}: {clip(exc, 140)}", [str(exc)])

    elapsed = time.time() - t0
    sb.print_table(f"{ip}:{TABLET_PORT}", elapsed)
    _, fails, _, total = sb.counts()
    if total == 0:
        return 1
    return 0 if fails == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
