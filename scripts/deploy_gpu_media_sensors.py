#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
deploy_gpu_media_sensors.py - Super clean, safe, one-click deployer &
post-reboot verifier for ONLY the 3 upgraded drivers below + WinCaihongRemoteDbg v2:

    * Adreno750   -> ACPI\\QCOM0750                       (WDDM 2.7 KMD + DPU10 + UMD stack)
    * QcomSensors -> ACPI\\CAIH0008 / ROOT\\QcomSensors   (ADSP SSC HID sensor hub)
    * QcomIris    -> ACPI\\CAIH000A / ROOT\\QcomIris       (VPU3.3 decode/encode KMD + MFT)

STRICT SCOPE GUARANTEE: this tool only ever touches the three driver packages
listed above (or only the subset selected via --only) and the WinCaihongRemoteDbg
v2 listener. It NEVER touches CaihongAudio, QcomUsb, NovatekTouch, QcomCamera,
QcomPower, QcomBt7850, SM8550Perf, ShengKeys, CaihongPogo, WinShengGptGuard or
any other driver.

CLI:
    python3 scripts/deploy_gpu_media_sensors.py --ip <IP> [--only gpu,iris,sensors]
                                                 [--no-reboot] [--verify-only]
                                                 [--enable-ifpc]

    --ip <IP>       Tablet IP (e.g. 192.168.31.8)
    --only <list>   Comma-separated subset of: gpu, iris, sensors (default: all 3).
                    Only the selected components are synced, staged, installed and
                    verified; unselected components are left completely untouched
                    (their files, devices, services and env vars are not modified).
                    HKLM ADRENO_D3D11_VIDEO_* env vars are applied only when `gpu`
                    is part of the selection.
    --no-reboot     Stage/install/env only; skip reboot + post-reboot verification
    --verify-only   Skip deploy; run the unified verification suite against --ip
    --enable-ifpc   Also set HKLM EnableRuntimeIfpc=1 (in addition to the 3 ADRENO_* vars)

All HTTP calls to the tablet explicitly use urllib.request.ProxyHandler({})
(NEVER proxy LAN traffic) with header ``X-Tok: c41h0ng``; POST goes to /run and
falls back to / automatically (supports both v1 and v2 listeners).

What each step does:
  1. WinCaihongRemoteDbg v2: if GET /ping does not already return 200 "OK", run
     scripts/deploy_remote_dbg_v2.py --ip <IP> (which pushes remote_dbg_8765_v2.ps1).
  2. Safe staging of the selected drivers:
       * A temporary local HTTP server on this Mac's LAN IP serves
         dist/drivers/<selected drivers>.
       * The tablet downloads only missing / size-or-hash-changed files into
         C:\\WinCaihong\\stage\\<Driver> and verifies SHA-256 for every file.
       * QcomSensors + QcomIris (when selected): `pnputil /add-driver <Inf>
         /install` (HIDClass / MEDIA class -> online install is safe), then create
         ROOT\\QcomSensors / ROOT\\QcomIris and bind via SetupAPI if no device node
         exists, or rebind when the existing node is not OK.
       * Adreno750 (when selected): see "SAFE GPU UPDATE FLOW" below.
       * When `gpu` is selected, sets HKLM\\SYSTEM\\CurrentControlSet\\Control\\
         Session Manager\\Environment: ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE=1,
         ADRENO_D3D11_VIDEO_ZC=1, ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA=1
         (+ EnableRuntimeIfpc=1 when --enable-ifpc).
       * Unless --no-reboot: sends ``shutdown /r /t 2`` (via shutdown.exe /r /t 2 /f)
         and polls GET /ping (first wait for offline, then 200 OK) up to 120s.
  3. Unified post-reboot verification: runs scripts/test_end_to_end_woa.py with --ip
     (restricted to the matching sections when --only is used), streaming its
     output and printing one unified summary table.

SAFE GPU UPDATE FLOW (exact, derived from Windows PnP / SetupAPI semantics):
  Why staging alone is not enough:
    ``pnputil /add-driver Adreno750.inf`` only imports/publishes the package into
    the DriverStore (as oemNN.inf). It does NOT touch the binding of the already
    bound device ACPI\\QCOM0750\\0, so a plain reboot keeps loading the OLD
    driver. Rebinding requires either ``/install`` or a device install.
  Why ``/install`` is never used for Adreno750:
    ``pnputil /add-driver <inf> /install`` calls UpdateDriverForPlugAndPlayDevices,
    which sends IRP_MN_QUERY_REMOVE_DEVICE and, when accepted, STOPs/STARTs the
    display adapter immediately (live GPU hot-restart). For this custom KMD that
    is exactly the path that can hard-hang / bugcheck (WHEA 0x124). Even
    ``pnputil /add-driver <inf> /install /reboot`` performs the online device
    update BEFORE the reboot, so it carries the same hazard.
  ALWAYS (no opt-in override) = "stage now + clean deferred install at next boot":
    1) ``pnputil /add-driver C:\\WinCaihong\\stage\\Adreno750\\Adreno750.inf``
       -> DriverStore staging only (never /install); resolve published oemNN.inf.
    2) Call SetupAPI DIF_INSTALLDEVICE on ACPI\\QCOM0750\\0 via
       SetupDiCallClassInstaller with SP_DEVINSTALL_PARAMS.Flags containing:
           DI_NEEDREBOOT (0x100) | DI_DONOTCALLCONFIGMG (0x20000) |
           DI_QUIETINSTALL (0x800000) | DI_ENUMSINGLEINF (0x10000)
       and DriverPath = C:\\Windows\\INF\\oemNN.inf (the newly staged, higher
       version package is selected). Per SetupDiInstallDevice documentation,
       Windows then writes the new driver key/binding (InfPath / DriverVersion)
       and copies or queues package files (PendingFileRenameOperations) for
       replacement, but DOES NOT start the device - the running KMD is never
       stopped or restarted. The new binding is verified immediately via
       Enum\\ACPI\\QCOM0750\\0\\Driver -> Control\\Class\\{display}\\000X.
    3) Reboot: at next boot PnP loads the newly bound Adreno750 package once,
       cleanly, in boot context - no live GPU stop/start, no hot-restart crash.
    If the deferred install fails, the deployer aborts BEFORE rebooting and
    reports the exact error. There is no hot-install fallback.
"""

from __future__ import annotations

import argparse
import base64
import functools
import hashlib
import http.server
import json
import re
import socket
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

# --------------------------------------------------------------------------
# Paths & constants
# --------------------------------------------------------------------------
SCRIPTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPTS_DIR.parent
DIST_DRIVERS = REPO_ROOT / "dist" / "drivers"

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"

# STRICT WHITELIST - this deployer touches nothing outside these three packages.
DRIVERS = ("Adreno750", "QcomSensors", "QcomIris")
GPU_DRIVER = "Adreno750"

# --only component tokens -> driver package names (canonical order for selection).
COMPONENT_TO_DRIVER = {
    "gpu": "Adreno750",
    "iris": "QcomIris",
    "sensors": "QcomSensors",
}
COMPONENT_ORDER = ("gpu", "iris", "sensors")
ALL_VERIFY_SECTIONS = ("drivers", "sensors", "video", "gpu")

STAGE_ROOT_WIN = r"C:\WinCaihong\stage"
WIN_ENV_KEY = r"HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment"
GPU_INSTANCE_ID = r"ACPI\QCOM0750\0"
GPU_ENUM_KEY = r"HKLM:\SYSTEM\CurrentControlSet\Enum\ACPI\QCOM0750\0"

BASE_ENV_VARS = (
    ("ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE", "1"),
    ("ADRENO_D3D11_VIDEO_ZC", "1"),
    ("ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA", "1"),
)
IFPC_ENV_VAR = ("EnableRuntimeIfpc", "1")

# Unified one-command acceptance verifier (covers drivers/WinRT sensors/IRIS video/GPU).
UNIFIED_VERIFY_SCRIPT = "test_end_to_end_woa.py"
UNIFIED_VERIFY_DESC = "端到端统一验收（驱动+传感器+硬件视频编解码+GPU/adreno750.log）"

PING_WAIT_SECS = 120.0


def parse_only(value: str | None) -> list[str]:
    """Parse --only gpu,iris,sensors -> ordered driver package names.

    Returns the full whitelist when value is None/empty. Raises ValueError on
    unknown or empty tokens so typos never silently widen or narrow the scope.
    """
    if value is None:
        return list(DRIVERS)
    tokens = [t.strip().lower() for t in value.split(",") if t.strip()]
    if not tokens:
        raise ValueError("--only 不能为空，可选值: gpu, iris, sensors")
    unknown = [t for t in tokens if t not in COMPONENT_TO_DRIVER]
    if unknown:
        raise ValueError(
            f"--only 含未知组件: {', '.join(unknown)}（可选值: {', '.join(COMPONENT_ORDER)}）"
        )
    selected = {COMPONENT_TO_DRIVER[t] for t in tokens}
    return [d for d in DRIVERS if d in selected]


def only_tokens_for(selected_drivers: list[str]) -> list[str]:
    """Inverse of parse_only: ordered component tokens for the selected drivers."""
    names = set(selected_drivers)
    return [tok for tok in COMPONENT_ORDER if COMPONENT_TO_DRIVER[tok] in names]


def verify_sections_for(selected_drivers: list[str]) -> list[str]:
    """Map selected driver packages -> test_end_to_end_woa.py section names."""
    names = set(selected_drivers)
    wanted: set[str] = set()
    if "Adreno750" in names:
        wanted.update(("drivers", "gpu"))
    if "QcomSensors" in names:
        wanted.add("sensors")
    if "QcomIris" in names:
        wanted.add("video")
    return [s for s in ALL_VERIFY_SECTIONS if s in wanted]

SYNC_MARKER_RE = re.compile(r"__DGM_SYNC_B64__([A-Za-z0-9+/=\s]+?)__END__")
DEPLOY_MARKER_RE = re.compile(r"__DGM_DEPLOY_B64__([A-Za-z0-9+/=\s]+?)__END__")
REBOOT_MARKER_RE = re.compile(r"__DGM_REBOOT_B64__([A-Za-z0-9+/=\s]+?)__END__")


# --------------------------------------------------------------------------
# HTTP helpers (NEVER proxied; X-Tok supported; /run -> / fallback)
# --------------------------------------------------------------------------
def _opener() -> urllib.request.OpenerDirector:
    """LAN-only opener: explicitly disable every proxy (system/env/registry)."""
    return urllib.request.build_opener(urllib.request.ProxyHandler({}))


def http_get(ip: str, path: str = "/ping", timeout: float = 3.0) -> tuple[int, str]:
    url = f"http://{ip}:{TABLET_PORT}{path}"
    req = urllib.request.Request(url, method="GET")
    try:
        with _opener().open(req, timeout=timeout) as resp:
            body = resp.read().decode("utf-8", errors="replace")
            return int(resp.status), body
    except urllib.error.HTTPError as exc:
        try:
            body = exc.read().decode("utf-8", errors="replace")
        except Exception:
            body = ""
        return int(exc.code), body


def ping_status(ip: str, timeout: float = 2.5) -> tuple[bool, str]:
    try:
        code, body = http_get(ip, "/ping", timeout=timeout)
        if code == 200 and body.strip() == "OK":
            return True, "200 OK"
        return False, f"HTTP {code} body={body.strip()[:80]!r}"
    except Exception as exc:  # URLError, socket.timeout, ConnectionError...
        return False, f"{type(exc).__name__}: {exc}"


def ping_ok(ip: str, timeout: float = 2.5) -> bool:
    ok, _ = ping_status(ip, timeout=timeout)
    return ok


def _post_raw(ip: str, path: str, script_text: str, timeout: float) -> tuple[int, str]:
    url = f"http://{ip}:{TABLET_PORT}{path}"
    data = script_text.encode("utf-8")
    req = urllib.request.Request(
        url,
        data=data,
        method="POST",
        headers={
            "Content-Type": "text/plain; charset=utf-8",
            "X-Tok": API_TOKEN,
        },
    )
    try:
        with _opener().open(req, timeout=timeout) as resp:
            return int(resp.status), resp.read().decode("utf-8", errors="replace")
    except urllib.error.HTTPError as exc:
        try:
            body = exc.read().decode("utf-8", errors="replace")
        except Exception:
            body = ""
        return int(exc.code), body


def tablet_post(ip: str, script_text: str, timeout: float = 120.0,
                marker_re: re.Pattern[str] | None = None) -> str:
    """POST a PowerShell script to /run, falling back to / (v1 listener)."""
    last_err = ""
    for path in ("/run", "/"):
        try:
            code, body = _post_raw(ip, path, script_text, timeout)
        except Exception as exc:
            last_err = f"{path}: {type(exc).__name__}: {exc}"
            continue
        if code in (404, 405, 501):
            last_err = f"{path}: HTTP {code}"
            continue
        if code == 403:
            raise RuntimeError(f"HTTP 403 Forbidden on {path} (X-Tok mismatch?)")
        if code != 200:
            last_err = f"{path}: HTTP {code} body={body.strip()[:160]!r}"
            continue
        if marker_re is not None and not marker_re.search(body):
            last_err = f"{path}: response missing expected result marker"
            continue
        return body
    raise RuntimeError(f"tablet POST failed ({last_err or 'no endpoint accepted request'})")


def parse_b64_marker(raw: str, marker_re: re.Pattern[str]) -> dict | None:
    m = marker_re.search(raw)
    if not m:
        return None
    try:
        blob = re.sub(r"\s+", "", m.group(1))
        text = base64.b64decode(blob).decode("utf-8", errors="replace")
        obj = json.loads(text)
        return obj if isinstance(obj, dict) else None
    except Exception:
        return None


# --------------------------------------------------------------------------
# Local driver manifests (SHA-256 + INF DriverVer)
# --------------------------------------------------------------------------
def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def parse_inf_driverver(inf_path: Path) -> str:
    """Return 'a.b.c.d' from the INF [Version] DriverVer line, or 'unknown'."""
    try:
        text = inf_path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return "unknown"
    m = re.search(r"(?im)^\s*DriverVer\s*=\s*[^,\r\n]+,\s*([0-9]+(?:\.[0-9]+){1,3})", text)
    return m.group(1) if m else "unknown"


def build_driver_manifest(driver: str) -> dict:
    """Enumerate local package files for one whitelisted driver."""
    pkg_dir = DIST_DRIVERS / driver
    if not pkg_dir.is_dir():
        raise FileNotFoundError(f"driver package directory missing: {pkg_dir}")
    inf_path = pkg_dir / f"{driver}.inf"
    if not inf_path.is_file():
        raise FileNotFoundError(f"driver INF missing: {inf_path}")

    files = []
    for p in sorted(pkg_dir.rglob("*")):
        if not p.is_file():
            continue
        if p.name == ".DS_Store" or p.name.endswith(".pyc"):
            continue
        rel = p.relative_to(pkg_dir).as_posix()
        files.append({
            "name": p.name,
            "rel": rel,
            "size": p.stat().st_size,
            "sha": sha256_file(p),
            "path": str(p),
        })
    if not files:
        raise RuntimeError(f"driver package directory is empty: {pkg_dir}")

    return {
        "driver": driver,
        "version": parse_inf_driverver(inf_path),
        "dir": str(pkg_dir),
        "files": files,
        "total_bytes": sum(f["size"] for f in files),
    }


def build_manifests(selected_drivers: list[str] | None = None) -> list[dict]:
    """Build manifests only for the selected whitelist drivers (default: all 3)."""
    names = list(DRIVERS) if selected_drivers is None else list(selected_drivers)
    for name in names:
        if name not in DRIVERS:
            raise ValueError(f"driver not in whitelist: {name!r}")
    manifests = []
    for name in names:
        manifests.append(build_driver_manifest(name))
    return manifests


# --------------------------------------------------------------------------
# Step 1: ensure WinCaihongRemoteDbg v2
# --------------------------------------------------------------------------
def ensure_remote_dbg(ip: str) -> bool:
    print("=" * 78)
    print("[1/3] 检查 WinCaihongRemoteDbg v2 (GET /ping -> 200 OK)")
    print("=" * 78)
    ok, detail = ping_status(ip)
    if ok:
        print(f"  [+] {ip}:{TABLET_PORT}/ping -> 200 OK，调试服务已就绪（无需升级）")
        return True

    print(f"  [*] GET /ping 未返回 200 OK ({detail})")
    deployer = SCRIPTS_DIR / "deploy_remote_dbg_v2.py"
    if not deployer.is_file():
        print(f"  [FAIL] 缺少 {deployer}，无法自动升级 RemoteDbg v2", file=sys.stderr)
        return False

    print(f"  [*] 调用 {deployer.name} 推送 remote_dbg_8765_v2.ps1 ...")
    rc = subprocess.call([sys.executable, str(deployer), "--ip", ip])
    if rc != 0:
        print(f"  [FAIL] deploy_remote_dbg_v2.py 退出码 {rc}", file=sys.stderr)
        return False

    for _ in range(10):
        ok, detail = ping_status(ip, timeout=2.0)
        if ok:
            print("  [+] 升级完成：GET /ping -> 200 OK")
            return True
        time.sleep(1.0)
    print(f"  [FAIL] RemoteDbg v2 升级后 /ping 仍不可用: {detail}", file=sys.stderr)
    return False


# --------------------------------------------------------------------------
# Step 2: serve dist/drivers over a temporary LAN HTTP server + sync files
# --------------------------------------------------------------------------
class _QuietHTTPRequestHandler(http.server.SimpleHTTPRequestHandler):
    """Serves the driver files without per-request console noise."""

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003
        pass

    def log_error(self, fmt: str, *args) -> None:
        pass


class _LocalDriverServer:
    def __init__(self, root: Path):
        handler = functools.partial(_QuietHTTPRequestHandler, directory=str(root))
        self.httpd = http.server.ThreadingHTTPServer(("0.0.0.0", 0), handler)
        self.port = self.httpd.server_address[1]
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)

    def __enter__(self) -> "_LocalDriverServer":
        self.thread.start()
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        try:
            self.httpd.shutdown()
        finally:
            self.httpd.server_close()


def local_ip_for(target_ip: str) -> str:
    """Pick the Mac LAN IP used to route packets to the tablet."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((target_ip, TABLET_PORT))
        return s.getsockname()[0]
    finally:
        s.close()


SYNC_PS_TEMPLATE = r"""
& {
  $ErrorActionPreference = 'Stop'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{
    ok = 0
    driver = '@@DRIVER@@'
    stage_dir = '@@STAGEDIR@@'
    version = '@@VERSION@@'
    downloaded = @()
    skipped = @()
    verified = 0
    total = 0
    error = ''
    elapsed_ms = 0
  }
  $sw = [System.Diagnostics.Stopwatch]::StartNew()
  try {
    $stageDir = '@@STAGEDIR@@'
    if (-not (Test-Path -LiteralPath $stageDir)) {
      New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
    }
    $files = @'
@@FILES_JSON@@
'@ | ConvertFrom-Json
    foreach ($f in @($files)) {
      $rel = [string]$f.rel
      $size = [int64]$f.size
      $sha = ([string]$f.sha).ToLowerInvariant()
      $dst = Join-Path $stageDir ($rel -replace '/', '\')
      $dstDir = Split-Path -Parent $dst
      if ($dstDir -and (-not (Test-Path -LiteralPath $dstDir))) {
        New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
      }
      $need = $true
      if (Test-Path -LiteralPath $dst) {
        try {
          $fi = Get-Item -LiteralPath $dst -Force -ErrorAction Stop
          if ([int64]$fi.Length -eq $size) {
            $h = (Get-FileHash -LiteralPath $dst -Algorithm SHA256 -ErrorAction Stop).Hash.ToLowerInvariant()
            if ($h -eq $sha) { $need = $false }
          }
        } catch { $need = $true }
      }
      if ($need) {
        $tmp = $dst + '.part'
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue }
        $wc = New-Object System.Net.WebClient
        $wc.Proxy = $null
        try {
          $wc.DownloadFile([string]$f.url, $tmp)
        } finally {
          try { $wc.Dispose() } catch { }
        }
        $gotSize = [int64](Get-Item -LiteralPath $tmp -Force).Length
        $gotSha = (Get-FileHash -LiteralPath $tmp -Algorithm SHA256).Hash.ToLowerInvariant()
        if (($gotSize -ne $size) -or ($gotSha -ne $sha)) {
          Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
          throw ('SHA-256 verify failed for ' + $rel + ' size=' + $gotSize + '/' + $size + ' sha=' + $gotSha + '/' + $sha)
        }
        if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Force -ErrorAction SilentlyContinue }
        Move-Item -LiteralPath $tmp -Destination $dst -Force
        $out.downloaded += $rel
      } else {
        $out.skipped += $rel
      }
      $out.verified++
    }
    $out.total = @($files).Count
    $out.ok = 1
  } catch {
    $out.error = $_.Exception.Message
  }
  $sw.Stop()
  $out.elapsed_ms = [int64]$sw.ElapsedMilliseconds
  $json = ConvertTo-Json -InputObject $out -Depth 4 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__DGM_SYNC_B64__' + $b64 + '__END__')
}
"""


def build_sync_ps(manifest: dict, stage_dir: str, base_url: str) -> str:
    files = []
    for f in manifest["files"]:
        files.append({
            "rel": f["rel"],
            "size": f["size"],
            "sha": f["sha"],
            "url": f"{base_url}/{manifest['driver']}/{urllib.parse.quote(f['rel'])}",
        })
    files_json = json.dumps(files, ensure_ascii=True, separators=(",", ":"))
    ps = SYNC_PS_TEMPLATE
    ps = ps.replace("@@DRIVER@@", manifest["driver"])
    ps = ps.replace("@@STAGEDIR@@", stage_dir)
    ps = ps.replace("@@VERSION@@", manifest["version"])
    ps = ps.replace("@@FILES_JSON@@", files_json)
    return ps


def sync_all_drivers(ip: str, manifests: list[dict]) -> bool:
    lan_ip = local_ip_for(ip)
    names = [m["driver"] for m in manifests]
    print("=" * 78)
    print(f"[2/3] 安全暂存 {len(names)} 个驱动 (仅 {', '.join(names)})")
    print("=" * 78)

    all_ok = True
    with _LocalDriverServer(DIST_DRIVERS) as srv:
        base_url = f"http://{lan_ip}:{srv.port}"
        print(f"  [*] 临时本地 HTTP 服务: {base_url}/ -> {DIST_DRIVERS}")
        print(f"  [*] 平板目标目录: {STAGE_ROOT_WIN}\\{{{','.join(names)}}}")
        for m in manifests:
            stage_dir = f"{STAGE_ROOT_WIN}\\{m['driver']}"
            print(f"\n  --- {m['driver']} v{m['version']} ({len(m['files'])} 个文件, "
                  f"{m['total_bytes'] / (1024 * 1024):.2f} MiB) ---")
            ps = build_sync_ps(m, stage_dir, base_url)
            try:
                raw = tablet_post(ip, ps, timeout=600.0, marker_re=SYNC_MARKER_RE)
                info = parse_b64_marker(raw, SYNC_MARKER_RE)
            except Exception as exc:
                print(f"  [FAIL] {m['driver']} 同步请求失败: {exc}", file=sys.stderr)
                all_ok = False
                continue
            if not info:
                print(f"  [FAIL] {m['driver']} 同步返回无法解析: {raw[:200]!r}", file=sys.stderr)
                all_ok = False
                continue
            if not info.get("ok"):
                print(f"  [FAIL] {m['driver']} 同步失败: {info.get('error')}", file=sys.stderr)
                all_ok = False
                continue
            dl = info.get("downloaded") or []
            sk = info.get("skipped") or []
            if isinstance(dl, str):
                dl = [dl]
            if isinstance(sk, str):
                sk = [sk]
            verified = int(info.get("verified") or 0)
            total = int(info.get("total") or 0)
            ms = int(info.get("elapsed_ms") or 0)
            if verified != len(m["files"]) or total != len(m["files"]):
                print(f"  [FAIL] {m['driver']} 文件校验计数异常: verified={verified} total={total} "
                      f"expected={len(m['files'])}", file=sys.stderr)
                all_ok = False
                continue
            print(f"  [PASS] {m['driver']} 同步完成: {verified}/{total} 文件 SHA-256 校验通过 "
                  f"(下载 {len(dl)}，跳过 {len(sk)}，耗时 {ms / 1000:.1f}s)")
            for rel in dl[:8]:
                print(f"           ↓ {rel}")
            if len(dl) > 8:
                print(f"           ↓ ... 共 {len(dl)} 个文件")
    if not all_ok:
        print("\n  [FAIL] 驱动暂存阶段存在失败，终止（不会下发任何安装/重启命令）", file=sys.stderr)
    return all_ok


# --------------------------------------------------------------------------
# Step 2b: remote Staging/Install + HKLM env + safe deferred GPU install
# --------------------------------------------------------------------------
DEPLOY_PS_TEMPLATE = r"""
& {
  $ErrorActionPreference = 'Continue'
  $ProgressPreference = 'SilentlyContinue'

  $selected = @(@@SELECTED_DRIVERS@@)
  $out = [ordered]@{
    ok = 0
    error = ''
    selected = @($selected)
    enable_ifpc = (@@ENABLE_IFPC@@ -eq 1)
    drivers = [ordered]@{}
    env = [ordered]@{ ok = 0; applied = 0; error = ''; values = [ordered]@{} }
  }

  $stageRoot = '@@STAGE_ROOT@@'
  $sysRoot = $env:SystemRoot
  $pnputil = Join-Path $sysRoot 'System32\pnputil.exe'
  $infDir = Join-Path $sysRoot 'Inf'

  function Invoke-Pnp {
    param([string[]]$PArgs)
    $raw = (& $pnputil @PArgs 2>&1 | Out-String)
    $rc = $LASTEXITCODE
    $txt = (($raw -replace '\s+', ' ').Trim())
    if ($txt.Length -gt 600) { $txt = $txt.Substring(0, 600) }
    return @{ rc = [int]$rc; text = $txt }
  }

  function Find-OemInf {
    param([string]$Tag, [string]$Version, [string]$Published)
    if ($Published) {
      $p = Join-Path $infDir $Published
      if (Test-Path -LiteralPath $p) { return $Published }
    }
    foreach ($c in @(Get-ChildItem -LiteralPath $infDir -Filter 'oem*.inf' -ErrorAction SilentlyContinue)) {
      try {
        $txt = Get-Content -LiteralPath $c.FullName -Raw -ErrorAction Stop
        if (($txt -match ('(?i)DriverVer\s*=\s*[^,\r\n]+,\s*' + [regex]::Escape($Version))) -and
            ($txt -match ('(?i)' + [regex]::Escape($Tag)))) {
          return $c.Name
        }
      } catch { }
    }
    return ''
  }

  function Get-PnpSnapshot {
    try { return @(Get-CimInstance Win32_PnPEntity -ErrorAction Stop) } catch { return @() }
  }

  function Find-PnpByPrefixes {
    param($Snapshot, [string[]]$Prefixes)
    foreach ($d in @($Snapshot)) {
      $id = ''
      try {
        $id = [string]$d.DeviceID
        if (-not $id) { $id = [string]$d.PNPDeviceID }
      } catch { $id = '' }
      if (-not $id) { continue }
      $up = $id.ToUpperInvariant()
      foreach ($pfx in $Prefixes) {
        if ($up.StartsWith($pfx.ToUpperInvariant())) {
          $code = 0
          try { $code = [int]$d.ConfigManagerErrorCode } catch { $code = 0 }
          $svc = ''
          try { $svc = [string]$d.Service } catch { $svc = '' }
          $nm = ''
          try { $nm = [string]$d.Name } catch { $nm = '' }
          return @{ DeviceId = $id; Status = [string]$d.Status; Code = $code; Name = $nm; Service = $svc }
        }
      }
    }
    return $null
  }

  function Read-GpuBinding {
    $r = @{ instance = '@@GPU_INSTANCE@@'; driver_key = ''; inf_path = ''; driver_version = '' }
    try {
      $rel = (Get-ItemProperty -LiteralPath '@@GPU_ENUM_KEY@@' -Name 'Driver' -ErrorAction Stop).Driver
      if ($rel) {
        $r.driver_key = [string]$rel
        $kp = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\' + [string]$rel
        $props = Get-ItemProperty -LiteralPath $kp -ErrorAction Stop
        if ($props.InfPath) { $r.inf_path = [string]$props.InfPath }
        if ($props.DriverVersion) { $r.driver_version = [string]$props.DriverVersion }
      }
    } catch { }
    return $r
  }

  if (-not ('CaihongDeploy.Native' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;

namespace CaihongDeploy {
    public static class Native {
        public const uint DI_NEEDREBOOT = 0x00000100;
        public const uint DI_ENUMSINGLEINF = 0x00010000;
        public const uint DI_DONOTCALLCONFIGMG = 0x00020000;
        public const uint DI_QUIETINSTALL = 0x00800000;
        public const uint DIF_INSTALLDEVICE = 0x00000002;
        public const uint SPDIT_COMPATDRIVER = 0x00000002;
        public const uint DIF_REGISTERDEVICE = 0x00000019;

        [StructLayout(LayoutKind.Sequential)]
        public struct SP_DEVINFO_DATA {
            public uint cbSize;
            public Guid ClassGuid;
            public uint DevInst;
            public IntPtr Reserved;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        public struct SP_DRVINFO_DATA_V2 {
            public uint cbSize;
            public uint DriverType;
            public IntPtr Reserved;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string Description;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string MfgName;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)] public string ProviderName;
            public System.Runtime.InteropServices.ComTypes.FILETIME DriverDate;
            public ulong DriverVersion;
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        public struct SP_DEVINSTALL_PARAMS {
            public uint cbSize;
            public uint Flags;
            public uint FlagsEx;
            public IntPtr hwndParent;
            public IntPtr InstallMsgHandler;
            public IntPtr InstallMsgHandlerContext;
            public IntPtr FileQueue;
            public UIntPtr ClassInstallReserved;
            public uint Reserved;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string DriverPath;
        }

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid classGuid, IntPtr hwndParent);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiOpenDeviceInfoW(IntPtr deviceInfoSet, string deviceInstanceId, IntPtr hwndParent, uint openFlags, ref SP_DEVINFO_DATA deviceInfoData);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiGetDeviceInstallParamsW(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, ref SP_DEVINSTALL_PARAMS deviceInstallParams);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiSetDeviceInstallParamsW(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, ref SP_DEVINSTALL_PARAMS deviceInstallParams);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiBuildDriverInfoList(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, uint driverType);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiEnumDriverInfoW(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, uint driverType, uint memberIndex, ref SP_DRVINFO_DATA_V2 driverInfoData);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiSetSelectedDriverW(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, ref SP_DRVINFO_DATA_V2 driverInfoData);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiCallClassInstaller(uint installFunction, IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiDestroyDriverInfoList(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, uint driverType);

        [DllImport("setupapi.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiDestroyDeviceInfoList(IntPtr deviceInfoSet);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiCreateDeviceInfoW(IntPtr deviceInfoSet, string deviceName, ref Guid classGuid, string deviceDescription, IntPtr hwndParent, uint creationFlags, ref SP_DEVINFO_DATA deviceInfoData);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, uint property, byte[] propertyBuffer, uint propertyBufferSize);

        [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwndParent, string hardwareId, string fullInfPath, uint installFlags, out int rebootRequired);

        // Deferred display driver install: writes the new binding and queues files
        // for next boot WITHOUT stopping/starting/loading the device right now.
        public static string DeferredDisplayInstall(string instanceId, string infPath) {
            try {
                if (string.IsNullOrEmpty(instanceId) || string.IsNullOrEmpty(infPath)) return "ERR|bad arguments";
                if (!System.IO.File.Exists(infPath)) return "ERR|INF not found: " + infPath;
                Guid classGuid = new Guid("4d36e968-e325-11ce-bfc1-08002be10318");
                IntPtr set = SetupDiCreateDeviceInfoList(ref classGuid, IntPtr.Zero);
                if (set == IntPtr.Zero || set == new IntPtr(-1)) return "ERR|CreateDeviceInfoList win32=" + Marshal.GetLastWin32Error();
                SP_DEVINFO_DATA did = new SP_DEVINFO_DATA();
                did.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVINFO_DATA));
                bool built = false;
                try {
                    if (!SetupDiOpenDeviceInfoW(set, instanceId, IntPtr.Zero, 0, ref did))
                        return "ERR|OpenDeviceInfo win32=" + Marshal.GetLastWin32Error();
                    SP_DEVINSTALL_PARAMS p = new SP_DEVINSTALL_PARAMS();
                    p.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVINSTALL_PARAMS));
                    if (!SetupDiGetDeviceInstallParamsW(set, ref did, ref p))
                        return "ERR|GetDeviceInstallParams win32=" + Marshal.GetLastWin32Error();
                    p.Flags |= DI_NEEDREBOOT | DI_DONOTCALLCONFIGMG | DI_QUIETINSTALL | DI_ENUMSINGLEINF;
                    p.DriverPath = infPath;
                    if (!SetupDiSetDeviceInstallParamsW(set, ref did, ref p))
                        return "ERR|SetDeviceInstallParams win32=" + Marshal.GetLastWin32Error();
                    if (!SetupDiBuildDriverInfoList(set, ref did, SPDIT_COMPATDRIVER))
                        return "ERR|BuildDriverInfoList win32=" + Marshal.GetLastWin32Error();
                    built = true;
                    SP_DRVINFO_DATA_V2 best = new SP_DRVINFO_DATA_V2();
                    bool found = false;
                    for (uint i = 0; i < 32; i++) {
                        SP_DRVINFO_DATA_V2 cur = new SP_DRVINFO_DATA_V2();
                        cur.cbSize = (uint)Marshal.SizeOf(typeof(SP_DRVINFO_DATA_V2));
                        if (!SetupDiEnumDriverInfoW(set, ref did, SPDIT_COMPATDRIVER, i, ref cur)) break;
                        if (!found || cur.DriverVersion > best.DriverVersion) { best = cur; found = true; }
                    }
                    if (!found) return "ERR|no compatible driver entry in " + infPath;
                    if (!SetupDiSetSelectedDriverW(set, ref did, ref best))
                        return "ERR|SetSelectedDriver win32=" + Marshal.GetLastWin32Error();
                    if (!SetupDiCallClassInstaller(DIF_INSTALLDEVICE, set, ref did))
                        return "ERR|CallClassInstaller(DIF_INSTALLDEVICE) win32=" + Marshal.GetLastWin32Error();
                    ulong v = best.DriverVersion;
                    string ver = ((v >> 48) & 0xFFFF).ToString() + "." + ((v >> 32) & 0xFFFF).ToString() + "." + ((v >> 16) & 0xFFFF).ToString() + "." + (v & 0xFFFF).ToString();
                    return "OK|" + ver + "|" + (best.ProviderName ?? "") + "|DEFERRED_TO_BOOT";
                } finally {
                    if (built) { try { SetupDiDestroyDriverInfoList(set, ref did, SPDIT_COMPATDRIVER); } catch { } }
                    SetupDiDestroyDeviceInfoList(set);
                }
            } catch (Exception ex) {
                return "ERR|exception: " + ex.Message;
            }
        }

        public static string CreateRootDevice(string classGuid, string rootId, string description, string infPath) {
            try {
                Guid g = new Guid(classGuid);
                IntPtr set = SetupDiCreateDeviceInfoList(ref g, IntPtr.Zero);
                if (set == IntPtr.Zero || set == new IntPtr(-1)) return "ERR|CreateDeviceInfoList win32=" + Marshal.GetLastWin32Error();
                SP_DEVINFO_DATA did = new SP_DEVINFO_DATA();
                did.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVINFO_DATA));
                try {
                    if (!SetupDiCreateDeviceInfoW(set, rootId, ref g, description, IntPtr.Zero, 1u, ref did))
                        return "ERR|CreateDeviceInfo win32=" + Marshal.GetLastWin32Error();
                    byte[] hwid = System.Text.Encoding.Unicode.GetBytes(rootId + "\0\0");
                    if (!SetupDiSetDeviceRegistryPropertyW(set, ref did, 0x00000001u, hwid, (uint)hwid.Length))
                        return "ERR|SetRegistryProperty(HARDWAREID) win32=" + Marshal.GetLastWin32Error();
                    if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, ref did))
                        return "ERR|CallClassInstaller(DIF_REGISTERDEVICE) win32=" + Marshal.GetLastWin32Error();
                } finally {
                    SetupDiDestroyDeviceInfoList(set);
                }
                int reboot = 0;
                if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, rootId, infPath, 1u, out reboot))
                    return "ERR|UpdateDriver(create) win32=" + Marshal.GetLastWin32Error();
                return reboot != 0 ? "OK|REBOOT" : "OK";
            } catch (Exception ex) {
                return "ERR|exception: " + ex.Message;
            }
        }

        public static string BindDevice(string hardwareId, string infPath) {
            try {
                int reboot = 0;
                if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, infPath, 1u, out reboot))
                    return "ERR|UpdateDriver win32=" + Marshal.GetLastWin32Error();
                return reboot != 0 ? "OK|REBOOT" : "OK";
            } catch (Exception ex) {
                return "ERR|exception: " + ex.Message;
            }
        }
    }
}
'@ -Language CSharp -ErrorAction Stop
  }

  # ---------------- QcomSensors / QcomIris: /install + root node bind (selected only) ----------------
  $serviceDrivers = @()
  if ($selected -contains 'QcomSensors') {
    $serviceDrivers += @{ Name = 'QcomSensors'; Inf = '@@SENSORS_INF@@'; Version = '@@SENSORS_VERSION@@'; ClassGuid = '745a17a0-74d3-11d0-b6fe-00a0c90f57da'; RootId = 'ROOT\QcomSensors'; RootDesc = 'OnePlus Pad Pro Sensor Hub (OPD2404 ADSP ALS + Accel + Gyro HID)'; AcpiId = 'ACPI\CAIH0008'; Prefixes = @('ACPI\CAIH0008', 'ROOT\QCOMSENSORS') }
  }
  if ($selected -contains 'QcomIris') {
    $serviceDrivers += @{ Name = 'QcomIris'; Inf = '@@IRIS_INF@@'; Version = '@@IRIS_VERSION@@'; ClassGuid = '4d36e96c-e325-11ce-bfc1-08002be10318'; RootId = 'ROOT\QcomIris'; RootDesc = 'Qualcomm SM8650 Iris v3.3 Hardware Video Decoder & Encoder'; AcpiId = 'ACPI\CAIH000A'; Prefixes = @('ACPI\CAIH000A', 'ROOT\QCOMIRIS') }
  }
  foreach ($sd in $serviceDrivers) {
    $res = [ordered]@{ driver = $sd.Name; ok = 0; version = $sd.Version; pnputil = [ordered]@{}; published = ''; binding = ''; device = $null; error = '' }
    try {
      $p1 = Invoke-Pnp -PArgs @('/add-driver', $sd.Inf, '/install')
      $res.pnputil = [ordered]@{ rc = $p1.rc; text = $p1.text }
      if (-not (@(0, 259, 3010, 1641) -contains $p1.rc)) {
        throw ('pnputil /add-driver /install failed rc=' + $p1.rc + ': ' + $p1.text)
      }
      $m = [regex]::Match($p1.text, '(?i)(oem[0-9]+\.inf)')
      if ($m.Success) { $res.published = $m.Groups[1].Value.ToLowerInvariant() }
      if (-not $res.published) { $res.published = Find-OemInf $sd.Name $sd.Version '' }

      $snap = Get-PnpSnapshot
      $dev = Find-PnpByPrefixes $snap $sd.Prefixes
      if ($null -eq $dev) {
        $cr = [CaihongDeploy.Native]::CreateRootDevice($sd.ClassGuid, $sd.RootId, $sd.RootDesc, $sd.Inf)
        $res.binding = 'create-root:' + $cr
        if ($cr -notlike 'OK*') { throw ('CreateRootDevice failed: ' + $cr) }
      } elseif (($dev.Status -ne 'OK') -or ([int]$dev.Code -ne 0)) {
        $hw = $sd.AcpiId
        if ($dev.DeviceId.ToUpperInvariant().StartsWith('ROOT\')) { $hw = $sd.RootId }
        $br = [CaihongDeploy.Native]::BindDevice($hw, $sd.Inf)
        $res.binding = 'rebind:' + $hw + ':' + $br
        if ($br -notlike 'OK*') { throw ('BindDevice failed: ' + $br) }
      } else {
        $res.binding = 'existing-ok:' + $dev.DeviceId
      }
      Start-Sleep -Milliseconds 600
      $snap2 = Get-PnpSnapshot
      $dev2 = Find-PnpByPrefixes $snap2 $sd.Prefixes
      if ($dev2) { $res.device = $dev2 }
      $res.ok = 1
    } catch {
      $res.error = $_.Exception.Message
    }
    $out.drivers[$sd.Name] = $res
  }

  # ---------------- Adreno750: stage-only + deferred clean boot install (ALWAYS) ----------------
  # Adreno750 is NEVER installed with pnputil /install while Windows is running.
  # The only path is: stage into DriverStore -> SetupAPI DIF_INSTALLDEVICE with
  # DI_NEEDREBOOT|DI_DONOTCALLCONFIGMG (writes binding, queues files for next boot,
  # never stops/starts the live GPU) -> clean load at next boot.
  if ($selected -contains 'Adreno750') {
    $gpu = [ordered]@{ driver = 'Adreno750'; ok = 0; mode = ''; version = '@@GPU_VERSION@@'; pnputil = [ordered]@{}; published = ''; deferred = ''; binding_before = $null; binding_after = $null; device = $null; error = '' }
    try {
      $gpuInf = '@@GPU_INF@@'
      $snapG = Get-PnpSnapshot
      $gpuDev = Find-PnpByPrefixes $snapG @('ACPI\QCOM0750')
      if ($null -eq $gpuDev) { throw 'GPU device ACPI\QCOM0750 not present; refusing to install Adreno750' }
      $gpu.device = $gpuDev
      $gpu.binding_before = Read-GpuBinding

      # Step A: DriverStore staging ONLY - never /install while Windows is running.
      $gp = Invoke-Pnp -PArgs @('/add-driver', $gpuInf)
      $gpu.pnputil = [ordered]@{ rc = $gp.rc; text = $gp.text }
      if (-not (@(0, 259) -contains $gp.rc)) {
        throw ('pnputil /add-driver (stage) failed rc=' + $gp.rc + ': ' + $gp.text)
      }
      $m = [regex]::Match($gp.text, '(?i)(oem[0-9]+\.inf)')
      if ($m.Success) { $gpu.published = $m.Groups[1].Value.ToLowerInvariant() }
      if (-not $gpu.published) { $gpu.published = Find-OemInf 'Adreno750' $gpu.version '' }
      if (-not $gpu.published) { throw 'staged Adreno750.inf but could not resolve published oemNN.inf' }
      $pubFull = Join-Path $infDir $gpu.published
      if (-not (Test-Path -LiteralPath $pubFull)) { throw ('published INF missing: ' + $pubFull) }

      # Step B: deferred clean install - SetupAPI DIF_INSTALLDEVICE with
      # DI_NEEDREBOOT | DI_DONOTCALLCONFIGMG | DI_QUIETINSTALL | DI_ENUMSINGLEINF.
      # Writes the new binding + queues package files for next boot, without
      # stopping, starting or loading the GPU in this Windows session.
      $gpu.mode = 'deferred-boot-install'
      $dr = [CaihongDeploy.Native]::DeferredDisplayInstall('@@GPU_INSTANCE@@', $pubFull)
      if ($dr -notlike 'OK*') {
        # Fallback: retry with the DriverStore FileRepository INF copy.
        $repoRoot = Join-Path $sysRoot 'System32\DriverStore\FileRepository'
        $cands = @(Get-ChildItem -LiteralPath $repoRoot -Directory -Filter 'adreno750.inf_*' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending)
        foreach ($c in $cands) {
          $ci = Join-Path $c.FullName 'Adreno750.inf'
          if (Test-Path -LiteralPath $ci) {
            $dr2 = [CaihongDeploy.Native]::DeferredDisplayInstall('@@GPU_INSTANCE@@', $ci)
            if ($dr2 -like 'OK*') { $dr = $dr2; $pubFull = $ci; break }
          }
        }
      }
      $gpu.deferred = $dr
      if ($dr -notlike 'OK*') { throw ('deferred display install failed: ' + $dr) }

      $gpu.binding_after = Read-GpuBinding
      $ba = $gpu.binding_after
      $infLeaf = ''
      if ($ba.inf_path) { $infLeaf = [System.IO.Path]::GetFileName([string]$ba.inf_path).ToLowerInvariant() }
      $verOk = ([string]$ba.driver_version -eq $gpu.version)
      $infOk = ($infLeaf -and ($infLeaf -eq $gpu.published))
      if (-not ($verOk -or $infOk)) {
        throw ('deferred install did not update device binding (inf=' + [string]$ba.inf_path + ' ver=' + [string]$ba.driver_version + ')')
      }
      $gpu.ok = 1
      Start-Sleep -Milliseconds 300
      $snapG2 = Get-PnpSnapshot
      $gpuDev2 = Find-PnpByPrefixes $snapG2 @('ACPI\QCOM0750')
      if ($gpuDev2) { $gpu.device = $gpuDev2 }
    } catch {
      $gpu.error = $_.Exception.Message
    }
    $out.drivers['Adreno750'] = $gpu
  }

  # ---------------- HKLM Session Manager Environment vars (gpu selection only) ----------------
  if ($selected -contains 'Adreno750') {
    $out.env.applied = 1
    try {
      $envKey = '@@ENV_KEY@@'
      $vars = @@BASE_ENV_VARS@@
      if ($out.enable_ifpc) { $vars['EnableRuntimeIfpc'] = '1' }
      foreach ($k in @($vars.Keys)) {
        $v = [string]$vars[$k]
        New-ItemProperty -LiteralPath $envKey -Name $k -Value $v -PropertyType String -Force | Out-Null
        $item = Get-ItemProperty -LiteralPath $envKey -Name $k -ErrorAction Stop
        $got = [string]$item.PSObject.Properties[$k].Value
        $out.env.values[$k] = $got
      }
      $allGood = $true
      foreach ($k in @($vars.Keys)) {
        if ($out.env.values[$k] -ne [string]$vars[$k]) { $allGood = $false }
      }
      $out.env.ok = if ($allGood) { 1 } else { 0 }
    } catch {
      $out.env.ok = 0
      $out.env.error = $_.Exception.Message
    }
  } else {
    $out.env.ok = 1
    $out.env.applied = 0
    $out.env.error = ''
  }

  $allDriversOk = $true
  foreach ($n in @($selected)) {
    $d = $out.drivers[$n]
    if ($null -eq $d -or (-not $d.ok)) { $allDriversOk = $false }
  }
  $out.ok = if ($allDriversOk -and $out.env.ok) { 1 } else { 0 }
  if (-not $out.ok -and -not $out.error) {
    $fails = @()
    foreach ($n in @($selected)) {
      $d = $out.drivers[$n]
      if ($null -eq $d -or (-not $d.ok)) { $fails += ($n + ':' + [string]$d.error) }
    }
    if (-not $out.env.ok) { $fails += ('env:' + [string]$out.env.error) }
    $out.error = ($fails -join ' | ')
  }

  $json = ConvertTo-Json -InputObject $out -Depth 8 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__DGM_DEPLOY_B64__' + $b64 + '__END__')
}
"""


def build_deploy_ps(manifests: list[dict], selected_drivers: list[str], enable_ifpc: bool) -> str:
    by_name = {m["driver"]: m for m in manifests}
    unknown = [n for n in selected_drivers if n not in DRIVERS]
    if unknown or not selected_drivers:
        raise ValueError(f"invalid selected drivers: {selected_drivers!r}")
    missing = [n for n in selected_drivers if n not in by_name]
    if missing:
        raise ValueError(f"selected drivers missing from manifests: {missing!r}")

    selected_literal = ", ".join("'" + n + "'" for n in selected_drivers)
    base_env_lines = ["[ordered]@{"]
    for k, v in BASE_ENV_VARS:
        base_env_lines.append(f"      '{k}' = '{v}'")
    base_env_lines.append("    }")
    base_env_table = "\n".join(base_env_lines)

    ps = DEPLOY_PS_TEMPLATE
    ps = ps.replace("@@SELECTED_DRIVERS@@", selected_literal)
    ps = ps.replace("@@ENABLE_IFPC@@", "1" if enable_ifpc else "0")
    ps = ps.replace("@@BASE_ENV_VARS@@", base_env_table)
    ps = ps.replace("@@STAGE_ROOT@@", STAGE_ROOT_WIN)
    ps = ps.replace("@@GPU_INF@@", f"{STAGE_ROOT_WIN}\\Adreno750\\Adreno750.inf")
    ps = ps.replace("@@SENSORS_INF@@", f"{STAGE_ROOT_WIN}\\QcomSensors\\QcomSensors.inf")
    ps = ps.replace("@@IRIS_INF@@", f"{STAGE_ROOT_WIN}\\QcomIris\\QcomIris.inf")
    ps = ps.replace("@@GPU_VERSION@@", by_name.get("Adreno750", {}).get("version", "0.0.0.0"))
    ps = ps.replace("@@SENSORS_VERSION@@", by_name.get("QcomSensors", {}).get("version", "0.0.0.0"))
    ps = ps.replace("@@IRIS_VERSION@@", by_name.get("QcomIris", {}).get("version", "0.0.0.0"))
    ps = ps.replace("@@GPU_INSTANCE@@", GPU_INSTANCE_ID)
    ps = ps.replace("@@GPU_ENUM_KEY@@", GPU_ENUM_KEY)
    ps = ps.replace("@@ENV_KEY@@", WIN_ENV_KEY)
    return ps


def print_deploy_report(info: dict, selected_drivers: list[str]) -> None:
    sel_txt = ", ".join(selected_drivers)
    print(f"\n=== Step 2 部署结果（选定 {len(selected_drivers)} 个驱动: {sel_txt} + HKLM 环境变量）===")
    drivers = info.get("drivers") or {}
    for name in selected_drivers:
        d = drivers.get(name) or {}
        ok = bool(d.get("ok"))
        mode = d.get("mode") or ("install" if name != GPU_DRIVER else "-")
        print(f"\n  [{'PASS' if ok else 'FAIL'}] {name}  v{d.get('version', '-')}  mode={mode}")
        if name == GPU_DRIVER:
            bb = d.get("binding_before") or {}
            ba = d.get("binding_after") or {}
            if bb:
                print(f"         binding before: inf={bb.get('inf_path') or '-'} ver={bb.get('driver_version') or '-'}")
            if d.get("deferred"):
                print(f"         deferred: {d.get('deferred')}")
            if d.get("published"):
                print(f"         published: {d.get('published')}")
            if ba:
                print(f"         binding after : inf={ba.get('inf_path') or '-'} ver={ba.get('driver_version') or '-'}")
        else:
            if d.get("published"):
                print(f"         published: {d.get('published')}  binding: {d.get('binding') or '-'}")
        dev = d.get("device") or {}
        if dev:
            svc = f" Service={dev.get('Service')}" if dev.get("Service") else ""
            print(f"         device: {dev.get('DeviceId')} Status={dev.get('Status')} Code={dev.get('Code')}{svc}")
        pn = d.get("pnputil") or {}
        if pn:
            print(f"         pnputil rc={pn.get('rc')}: {str(pn.get('text', ''))[:220]}")
        if d.get("error"):
            print(f"         error: {d.get('error')}")

    env = info.get("env") or {}
    vals = env.get("values") or {}
    applied = bool(env.get("applied"))
    if applied:
        print(f"\n  [{'PASS' if env.get('ok') else 'FAIL'}] HKLM Session Manager Environment")
        for k, v in vals.items():
            print(f"         {k}={v}")
    else:
        print("\n  [SKIP] HKLM Session Manager Environment（本次 --only 未包含 gpu，不改动环境变量）")
    if env.get("error"):
        print(f"         error: {env.get('error')}")
    print(f"\n  => 部署总体: {'OK' if info.get('ok') else 'FAILED'}")
    if info.get("error"):
        print(f"     error: {info.get('error')}")


# --------------------------------------------------------------------------
# Step 2c: reboot trigger + /ping wait
# --------------------------------------------------------------------------
REBOOT_PS_TEMPLATE = r"""
& {
  $out = [ordered]@{ ok = 0; error = ''; when = (Get-Date).ToString('s') }
  try {
    & (Join-Path $env:SystemRoot 'System32\shutdown.exe') /r /t 2 /f 2>&1 | Out-Null
    $out.ok = 1
  } catch {
    $out.error = $_.Exception.Message
  }
  $json = ConvertTo-Json -InputObject $out -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__DGM_REBOOT_B64__' + $b64 + '__END__')
}
"""


def trigger_reboot(ip: str) -> None:
    print("\n[*] 下发 shutdown /r /t 2 ...")
    try:
        raw = tablet_post(ip, REBOOT_PS_TEMPLATE, timeout=8.0, marker_re=REBOOT_MARKER_RE)
        info = parse_b64_marker(raw, REBOOT_MARKER_RE) or {}
        if info.get("ok"):
            print(f"  [+] 重启命令已接受 (tablet time={info.get('when', '-')})")
        else:
            print(f"  [WARN] 重启命令返回异常: {info}")
    except Exception as exc:
        # Expected: HTTP connection drops immediately when the tablet resets.
        print(f"  [*] 重启请求已发送（连接随重启断开: {type(exc).__name__}）")


def wait_for_reboot(ip: str, wait_secs: float = PING_WAIT_SECS) -> bool:
    """Wait until the tablet goes offline (reboot started) then answers /ping 200 OK."""
    print(f"[*] 等待平板重启上线（GET /ping，最长 {wait_secs:.0f}s）...", flush=True)
    t0 = time.time()

    # Phase 1: wait for the listener to go offline so we don't mistake the old
    # session's /ping for the post-reboot one.
    down_seen = False
    down_deadline = t0 + 30.0
    while time.time() < down_deadline:
        ok, _ = ping_status(ip, timeout=1.5)
        if not ok:
            down_seen = True
            print(f"  [*] 平板已离线（{time.time() - t0:.1f}s），等待重新上线 ...", flush=True)
            break
        time.sleep(0.4)
    if not down_seen:
        print("  [WARN] 30s 内未观察到离线窗口（可能重启很快完成），继续轮询 /ping ...", flush=True)

    # Phase 2: wait for /ping 200 OK, up to wait_secs.
    deadline = time.time() + wait_secs
    detail = ""
    while time.time() < deadline:
        ok, detail = ping_status(ip, timeout=2.0)
        if ok:
            print(f"  [+] GET /ping -> 200 OK，平板已重新上线（累计 {time.time() - t0:.1f}s）")
            return True
        time.sleep(1.0)
    print(f"  [FAIL] 等待平板上线超时（{wait_secs:.0f}s）: {detail}", file=sys.stderr)
    return False


# --------------------------------------------------------------------------
# Step 3: unified post-reboot verification
# --------------------------------------------------------------------------
def _extract_suite_summary(text: str) -> tuple[str, str, str]:
    summary = ""
    conclusion = ""
    last_line = ""
    for raw in text.splitlines():
        s = raw.strip()
        if not s:
            continue
        last_line = s
        if "汇总:" in s:
            summary = s.strip("= ").strip()
        elif s.startswith("结论:"):
            conclusion = s
        elif s == "全部检查通过 ✓":
            conclusion = s
    return summary, conclusion, last_line


def run_verify_suites(ip: str, selected_drivers: list[str] | None = None) -> list[dict]:
    selected = list(DRIVERS) if selected_drivers is None else list(selected_drivers)
    sections = verify_sections_for(selected)
    full = all(s in sections for s in ALL_VERIFY_SECTIONS)
    extra_args = [] if full else ["--only", ",".join(sections)]
    print("=" * 78)
    print(f"[3/3] 重启后统一验证（{UNIFIED_VERIFY_SCRIPT}）")
    print(f"      组件: {', '.join(selected)} | 验收章节: {', '.join(sections) or '-'}")
    print("=" * 78)

    fname = UNIFIED_VERIFY_SCRIPT
    desc = UNIFIED_VERIFY_DESC
    path = SCRIPTS_DIR / fname
    print("\n" + "-" * 78)
    print(f"[verify 1/1] {fname} — {desc}")
    print("-" * 78, flush=True)
    if not path.is_file():
        print(f"[FAIL] 找不到脚本: {path}", file=sys.stderr)
        results = [{
            "script": fname, "desc": desc, "ok": False, "rc": -1,
            "elapsed": 0.0, "summary": "脚本缺失", "conclusion": "",
            "last_line": "脚本缺失",
        }]
        print_unified_summary(ip, results)
        return results

    cmd = [sys.executable, str(path), "--ip", ip] + extra_args
    t0 = time.time()
    try:
        proc = subprocess.Popen(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            bufsize=1,
        )
    except OSError as exc:
        print(f"[FAIL] 启动失败: {exc}", file=sys.stderr)
        results = [{
            "script": fname, "desc": desc, "ok": False, "rc": -1,
            "elapsed": 0.0, "summary": f"启动失败: {exc}", "conclusion": "",
            "last_line": f"启动失败: {exc}",
        }]
        print_unified_summary(ip, results)
        return results

    lines: list[str] = []
    if proc.stdout is not None:
        for line in proc.stdout:
            sys.stdout.write(line)
            sys.stdout.flush()
            lines.append(line.rstrip("\n"))
    rc = proc.wait()
    elapsed = time.time() - t0
    summary, conclusion, last_line = _extract_suite_summary("\n".join(lines))
    results = [{
        "script": fname, "desc": desc, "ok": (rc == 0), "rc": rc,
        "elapsed": elapsed, "summary": summary, "conclusion": conclusion,
        "last_line": last_line,
    }]
    print_unified_summary(ip, results)
    return results


def print_unified_summary(ip: str, results: list[dict]) -> None:
    passed = sum(1 for r in results if r["ok"])
    total = len(results)
    print("\n" + "=" * 78)
    print(f"统一验证汇总 @ {ip}  ({time.strftime('%Y-%m-%d %H:%M:%S')})")
    print("-" * 78)
    for r in results:
        mark = "PASS" if r["ok"] else "FAIL"
        detail = r["summary"] or r["last_line"] or "-"
        if r.get("conclusion") and r["conclusion"] not in detail:
            detail = f"{detail} | {r['conclusion']}"
        print(f"  [{mark}] {r['script']:<24} rc={r['rc']:<3} ({r['elapsed']:6.1f}s)  {detail}")
        if not r["ok"] and r.get("last_line") and r["last_line"] not in detail:
            print(f"         最后输出: {r['last_line'][:160]}")
    print("-" * 78)
    print(f"总结果: {passed}/{total} 套件通过" + ("" if passed == total else "  << 存在未通过项"))
    print("=" * 78)


# --------------------------------------------------------------------------
# Main
# --------------------------------------------------------------------------
def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="deploy_gpu_media_sensors.py",
        description=(
            "一键安全部署并重启后验证：Adreno750 + QcomSensors + QcomIris + "
            "WinCaihongRemoteDbg v2（严格不触碰其它任何驱动；可用 --only 只部署其中部分组件）。"
        ),
        epilog=(
            "示例:\n"
            "  python3 scripts/deploy_gpu_media_sensors.py --ip 192.168.31.8\n"
            "  python3 scripts/deploy_gpu_media_sensors.py --ip 192.168.31.8 --only gpu,iris\n"
            "  python3 scripts/deploy_gpu_media_sensors.py --ip 192.168.31.8 --only sensors --no-reboot\n"
            "  python3 scripts/deploy_gpu_media_sensors.py --ip 192.168.31.8 --enable-ifpc\n"
            "  python3 scripts/deploy_gpu_media_sensors.py --ip 192.168.31.8 --verify-only\n"
            "\n"
            "Adreno750（唯一路径，无热安装开关）:\n"
            "  pnputil /add-driver <inf> 仅入 DriverStore → SetupAPI\n"
            "  DIF_INSTALLDEVICE(DI_NEEDREBOOT|DI_DONOTCALLCONFIGMG) 延迟绑定 →\n"
            "  重启时干净加载新驱动，绝不在线启停/热重启正在运行的 GPU。"
        ),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("--ip", required=True, help="目标平板 IP（如 192.168.31.8）")
    parser.add_argument("--only", default=None, metavar="gpu,iris,sensors",
                        help="只部署并验证指定组件（逗号分隔，可选: gpu / iris / sensors；默认全部 3 个）")
    parser.add_argument("--no-reboot", action="store_true",
                        help="仅完成 Step 1/2 暂存、安装与绑定，不触发重启、不运行验证")
    parser.add_argument("--verify-only", action="store_true",
                        help="跳过部署，仅运行 Step 3 统一验收（test_end_to_end_woa.py）并输出汇总")
    parser.add_argument("--enable-ifpc", action="store_true",
                        help="额外设置 HKLM EnableRuntimeIfpc=1（默认仅设置 3 个 ADRENO_D3D11_VIDEO_* 变量，且仅在包含 gpu 时写入）")
    # Removed dangerous switch: keep a hidden flag so stale invocations fail with a clear reason.
    parser.add_argument("--hot-gpu", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    ip = args.ip.strip()
    if not ip:
        parser.error("--ip 不能为空")
    if args.hot_gpu:
        parser.error("--hot-gpu 已永久移除：Adreno750 始终使用 DriverStore 暂存 + SetupAPI 延迟绑定，绝不在线热重启 GPU。")

    try:
        selected = parse_only(args.only)
    except ValueError as exc:
        parser.error(str(exc))

    # Whitelist sanity check (defense in depth: never widen scope silently).
    if tuple(DRIVERS) != ("Adreno750", "QcomSensors", "QcomIris"):
        raise RuntimeError(f"unexpected DRIVERS whitelist: {DRIVERS!r}")
    if not selected or any(d not in DRIVERS for d in selected):
        raise RuntimeError(f"invalid selection after --only parsing: {selected!r}")

    if args.verify_only:
        ok, detail = ping_status(ip)
        if not ok:
            print(f"[FAIL] 平板 {ip}:{TABLET_PORT} /ping 不可用: {detail}", file=sys.stderr)
            return 1
        results = run_verify_suites(ip, selected)
        return 0 if all(r["ok"] for r in results) else 1

    sel_tokens = only_tokens_for(selected)
    skipped = [d for d in DRIVERS if d not in selected]
    print("#" * 78)
    print("# Caihong WoA Safe Deployer (GPU / Media / Sensors)")
    print(f"#   目标平板 : {ip}:{TABLET_PORT}")
    print(f"#   本次范围 : {', '.join(selected)}  [--only {','.join(sel_tokens)}]")
    if skipped:
        print(f"#   保持不动 : {', '.join(skipped)}（未选中：不同步 / 不安装 / 不改环境变量 / 不绑定设备）")
    else:
        print("#   白名单   : Adreno750, QcomSensors, QcomIris + WinCaihongRemoteDbg v2")
    print("#   不改动   : CaihongAudio / QcomUsb / NovatekTouch / QcomCamera / QcomPower / 其它一切驱动")
    print("#   GPU 流程 : DriverStore 暂存 -> SetupAPI 延迟绑定 -> 重启干净加载（绝不热重启在线 GPU）")
    print(f"#   模式     : {'NO-REBOOT' if args.no_reboot else 'DEPLOY+REBOOT+VERIFY'}"
          f" | enable-ifpc={bool(args.enable_ifpc)} | only={','.join(sel_tokens)}")
    print("#" * 78, flush=True)

    # Local packages + versions (fail fast before touching the tablet)
    try:
        manifests = build_manifests(selected)
    except Exception as exc:
        print(f"[FAIL] 本地驱动包检查失败: {exc}", file=sys.stderr)
        return 1
    for m in manifests:
        print(f"  [local] {m['driver']:<12} v{m['version']:<10} {len(m['files']):>2} files  "
              f"{m['total_bytes'] / (1024 * 1024):6.2f} MiB")

    # Step 1
    if not ensure_remote_dbg(ip):
        return 1

    # Step 2a: incremental, SHA-256 verified file sync
    if not sync_all_drivers(ip, manifests):
        return 1

    # Step 2b: install/bind + (gpu only) env vars
    print("\n" + "=" * 78)
    print(f"[2/3] 提交驱动绑定与 HKLM 环境变量（{', '.join(selected)}）")
    print("=" * 78)
    if GPU_DRIVER in selected:
        print("  [*] Adreno750 安全流程: pnputil /add-driver 仅暂存 -> SetupAPI")
        print("      DI_NEEDREBOOT|DI_DONOTCALLCONFIGMG 延迟绑定 -> 重启时干净加载（不在线启停 GPU）")
    else:
        print("  [*] 未选择 gpu：跳过 Adreno750 安装/绑定与 HKLM ADRENO_D3D11_VIDEO_* 环境变量")
    ps = build_deploy_ps(manifests, selected, enable_ifpc=bool(args.enable_ifpc))
    try:
        raw = tablet_post(ip, ps, timeout=420.0, marker_re=DEPLOY_MARKER_RE)
        info = parse_b64_marker(raw, DEPLOY_MARKER_RE)
    except Exception as exc:
        print(f"  [FAIL] 部署请求失败: {exc}", file=sys.stderr)
        return 1
    if not info:
        print(f"  [FAIL] 部署返回无法解析: {raw[:300]!r}", file=sys.stderr)
        return 1
    print_deploy_report(info, selected)
    if not info.get("ok"):
        print("\n[FAIL] 部署阶段未全部成功，已终止（不会触发重启/验证）。", file=sys.stderr)
        return 1

    if args.no_reboot:
        print("\n[*] --no-reboot: 已跳过重启与验证。")
        print(f"[*] 手动重启平板后运行: python3 scripts/deploy_gpu_media_sensors.py --ip {ip} --verify-only"
              + ("" if not args.only else f" --only {','.join(sel_tokens)}"))
        return 0

    # Step 2c: reboot + wait for /ping
    trigger_reboot(ip)
    if not wait_for_reboot(ip, wait_secs=PING_WAIT_SECS):
        return 1

    # Step 3: unified verification
    results = run_verify_suites(ip, selected)
    return 0 if all(r["ok"] for r in results) else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print("\n[!] 已中断", file=sys.stderr)
        sys.exit(130)