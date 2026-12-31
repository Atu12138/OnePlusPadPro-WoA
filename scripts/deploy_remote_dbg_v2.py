#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
deploy_remote_dbg_v2.py - 部署加固版远程调试监听器 v2 到 OnePlus Pad Pro (OPD2404) 平板.

流程（纯 Python 3 标准库，强制绕过系统代理 ProxyHandler({})）:
  1. 本机起临时 HTTP 服务，把 scripts/remote_dbg_8765_v2.ps1 推送给平板；
  2. 通过现有 8765 端口 HTTP PowerShell 服务（POST /run，失败回退 POST /）执行部署脚本：
       - 下载并校验 SHA-256，保存为 C:\\WinCaihong\\remote_dbg_8765.ps1
       - 更新/重建 SYSTEM + AtStartup 计划任务 WinCaihongRemoteDbg：
           RestartCount=999 / RestartInterval=1m / ExecutionTimeLimit=0
       - 启动独立 watchdog 进程：等待 2s 后结束旧监听器进程并 Start-ScheduledTask，
         使新 v2 监听器立即接管 8765 端口
  3. 校验 GET http://<ip>:8765/ping -> 200 "OK"，并用 POST /run 校验：
       磁盘文件 SHA-256、计划任务设置/主体/启动触发器、remote_dbg.log 中 v2 启动标记.

用法:
  python3 scripts/deploy_remote_dbg_v2.py --ip 192.168.31.8
  python3 scripts/deploy_remote_dbg_v2.py                # 自动扫描 192.168.31.1..254:8765
  python3 scripts/deploy_remote_dbg_v2.py --ip 192.168.31.8 --wait 90
"""
from __future__ import annotations

import argparse
import base64
import concurrent.futures
import functools
import hashlib
import http.server
import json
import re
import secrets
import socket
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LOCAL_PS1 = Path(__file__).resolve().parent / "remote_dbg_8765_v2.ps1"

TABLET_PORT = 8765
API_TOKEN = "c41h0ng"
SUBNET_PREFIX = "192.168.31."
SCAN_TIMEOUT = 0.35
PROBE_MARKER = "WDRDBG_PROBE_OK"

DST_PATH = r"C:\WinCaihong\remote_dbg_8765.ps1"
TASK_NAME = "WinCaihongRemoteDbg"
LOG_PATH = r"C:\WinCaihong\remote_dbg.log"

DEPLOY_MARKER_RE = re.compile(r"__WDRDEPLOY_B64__([A-Za-z0-9+/=\s]+?)__END__")
VERIFY_MARKER_RE = re.compile(r"__WDRVERIFY_B64__([A-Za-z0-9+/=\s]+?)__END__")


# --------------------------------------------------------------------------
# HTTP helpers (all requests force ProxyHandler({}))
# --------------------------------------------------------------------------
def _opener() -> urllib.request.OpenerDirector:
    return urllib.request.build_opener(urllib.request.ProxyHandler({}))


def _http_get(ip: str, path: str, timeout: float = 3.0) -> tuple[int, str]:
    url = f"http://{ip}:{TABLET_PORT}{path}"
    req = urllib.request.Request(url, method="GET", headers={"Connection": "close"})
    with _opener().open(req, timeout=timeout) as resp:
        return int(getattr(resp, "status", resp.getcode())), resp.read().decode("utf-8", errors="replace")


def _post_path(ip: str, path: str, ps_script: str, timeout: float) -> tuple[int, str]:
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
        return int(getattr(resp, "status", resp.getcode())), resp.read().decode("utf-8", errors="replace")


def tablet_post(ip: str, ps_script: str, timeout: float = 120.0,
                want_marker: re.Pattern[str] | None = None) -> str:
    """POST /run；404/405/501 或未看到期望标记时回退 POST /（兼容旧版仅暴露 / 的服务）。"""
    last_err: Exception | None = None
    for idx, path in enumerate(("/run", "/")):
        try:
            _status, raw = _post_path(ip, path, ps_script, timeout)
        except urllib.error.HTTPError as e:
            last_err = e
            if e.code in (404, 405, 501) and idx == 0:
                continue
            raise
        if want_marker is not None and not want_marker.search(raw) and idx == 0:
            last_err = RuntimeError(f"no expected marker from {path}: {raw[:200]!r}")
            continue
        return raw
    if last_err is not None:
        raise last_err
    raise RuntimeError("no reachable HTTP path")


def probe_tablet(ip: str, timeout: float = 4.0) -> bool:
    script = f"& {{ Write-Output '{PROBE_MARKER}' }}\n"
    try:
        raw = tablet_post(ip, script, timeout=timeout, want_marker=re.compile(PROBE_MARKER))
    except Exception:
        return False
    return PROBE_MARKER in raw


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


# --------------------------------------------------------------------------
# Remote PowerShell scripts
# --------------------------------------------------------------------------
DEPLOY_PS_TEMPLATE = r"""
& {
  $ErrorActionPreference = 'Stop'
  $ProgressPreference = 'SilentlyContinue'
  $out = [ordered]@{ stage = 'init'; ok = 0; msg = ''; sha = ''; size = [int64]0; task = ''; pid = $PID }
  try {
    $dst = '@@DST@@'
    $dstDir = Split-Path -Parent $dst
    New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
    $tmp = $dst + '.new'
    if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
    $wc = New-Object System.Net.WebClient
    $wc.Proxy = $null
    $wc.DownloadFile('@@URL@@', $tmp)
    $got = (Get-FileHash -LiteralPath $tmp -Algorithm SHA256).Hash.ToLower()
    if ($got -ne '@@SHA@@') { throw ('sha256 mismatch: ' + $got) }
    $size = (Get-Item -LiteralPath $tmp).Length
    Copy-Item -LiteralPath $tmp -Destination $dst -Force
    Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
    $out.stage = 'uploaded'
    $out.sha = $got
    $out.size = [int64]$size

    $taskName = '@@TASK@@'
    $psExe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $action = New-ScheduledTaskAction -Execute $psExe -Argument ('-NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File "' + $dst + '"')
    $trigger = New-ScheduledTaskTrigger -AtStartup
    $principal = New-ScheduledTaskPrincipal -UserId 'S-1-5-18' -LogonType ServiceAccount -RunLevel Highest
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 1) -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew
    Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force -ErrorAction Stop | Out-Null
    $out.stage = 'task-registered'
    $out.task = $taskName

    $swap = Join-Path $dstDir 'remote_dbg_swap.ps1'
    $swapBody = @'
$ErrorActionPreference = 'SilentlyContinue'
Start-Sleep -Seconds 2
$me = $PID
$pids = @()
try { $pids += @(Get-NetTCPConnection -LocalPort 8765 -State Listen -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess) } catch { }
try { $pids += @(Get-CimInstance Win32_Process -Filter "Name='powershell.exe' OR Name='pwsh.exe'" | Where-Object { $_.CommandLine -match 'remote_dbg_8765\.ps1' } | Select-Object -ExpandProperty ProcessId) } catch { }
if ($pids.Count -eq 0) {
  try {
    $ns = (& netstat -ano 2>$null | Out-String)
    foreach ($m in [regex]::Matches($ns, ':8765\s+\S+\s+LISTENING\s+(\d+)')) { $pids += [int]$m.Groups[1].Value }
  } catch { }
}
foreach ($x in ($pids | Sort-Object -Unique)) {
  if ($x -and ([int]$x -ne [int]$me)) { try { Stop-Process -Id ([int]$x) -Force -ErrorAction SilentlyContinue } catch { } }
}
Start-Sleep -Milliseconds 800
try { Start-ScheduledTask -TaskName '@@TASK@@' -ErrorAction SilentlyContinue } catch { }
'@
    Set-Content -LiteralPath $swap -Value $swapBody -Encoding ASCII -Force
    Start-Process -FilePath $psExe -ArgumentList @('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-WindowStyle','Hidden','-File',('"' + $swap + '"')) -WindowStyle Hidden | Out-Null
    $out.stage = 'swap-scheduled'
    $out.ok = 1
  } catch {
    $out.msg = $_.Exception.Message
  }
  $json = ConvertTo-Json -InputObject $out -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__WDRDEPLOY_B64__' + $b64 + '__END__')
}
"""

VERIFY_PS_TEMPLATE = r"""
& {
  $ErrorActionPreference = 'SilentlyContinue'
  $out = [ordered]@{}
  $out.pid = $PID
  $out.psver = $PSVersionTable.PSVersion.ToString()
  $p = '@@DST@@'
  $out.file_exists = 0
  $out.file_size = [int64]0
  $out.file_sha = ''
  if (Test-Path -LiteralPath $p) {
    $out.file_exists = 1
    $out.file_size = [int64](Get-Item -LiteralPath $p).Length
    $out.file_sha = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLower()
  }
  $lp = '@@LOG@@'
  $out.log_exists = 0
  $out.log_tail = @()
  if (Test-Path -LiteralPath $lp) {
    $out.log_exists = 1
    try { $out.log_tail = @(Get-Content -LiteralPath $lp -Tail 12 -ErrorAction Stop) } catch { }
  }
  $name = '@@TASK@@'
  $t = Get-ScheduledTask -TaskName $name -ErrorAction SilentlyContinue
  if ($t) {
    $out.task_exists = 1
    $out.task_state = [string]($t.State)
    $out.task_user = [string]($t.Principal.UserId)
    $out.task_runlevel = [string]($t.Principal.RunLevel)
    $s = $t.Settings
    $out.restart_count = [int]($s.RestartCount)
    $out.restart_interval = [string]($s.RestartInterval)
    $out.exec_time_limit = [string]($s.ExecutionTimeLimit)
    $out.multiple_instances = [string]($s.MultipleInstances)
    $out.trigger_types = @($t.Triggers | ForEach-Object { [string]($_.CimClass.CimClassName) })
    $out.action_exec = @($t.Actions | ForEach-Object { [string]($_.Execute) }) -join ' ; '
    $out.action_args = @($t.Actions | ForEach-Object { [string]($_.Arguments) }) -join ' ; '
  } else {
    $out.task_exists = 0
  }
  $json = ConvertTo-Json -InputObject $out -Depth 6 -Compress
  $b64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($json))
  Write-Output ('__WDRVERIFY_B64__' + $b64 + '__END__')
}
"""


def build_deploy_ps(url: str, sha256: str) -> str:
    return (
        DEPLOY_PS_TEMPLATE.replace("@@DST@@", DST_PATH)
        .replace("@@URL@@", url)
        .replace("@@SHA@@", sha256)
        .replace("@@TASK@@", TASK_NAME)
        .strip()
        + "\n"
    )


def build_verify_ps() -> str:
    return (
        VERIFY_PS_TEMPLATE.replace("@@DST@@", DST_PATH)
        .replace("@@LOG@@", LOG_PATH)
        .replace("@@TASK@@", TASK_NAME)
        .strip()
        + "\n"
    )


def parse_b64_marker(raw: str, marker: re.Pattern[str]) -> dict | None:
    m = marker.search(raw or "")
    if not m:
        return None
    try:
        b64 = re.sub(r"\s+", "", m.group(1))
        data = json.loads(base64.b64decode(b64).decode("utf-8", errors="replace"))
    except Exception:
        return None
    return data if isinstance(data, dict) else None


# --------------------------------------------------------------------------
# Validation helpers
# --------------------------------------------------------------------------
def _as_list(v) -> list:
    if v is None:
        return []
    if isinstance(v, list):
        return v
    return [v]


def _norm_dur(v) -> str:
    return str(v or "").strip().upper()


def _interval_is_1m(v) -> bool:
    s = _norm_dur(v)
    return s in ("PT1M", "PT60S", "00:01:00", "1:00", "0:01:00")


def _limit_is_zero(v) -> bool:
    s = _norm_dur(v)
    return s in ("", "PT0S", "00:00:00", "0:00:00", "0")


def _user_is_system(v) -> bool:
    s = str(v or "").strip().lower()
    return s in ("system", "s-1-5-18", "nt authority\\system", "nt authority/system")


def _trigger_is_boot(types: list) -> bool:
    for t in types:
        s = str(t or "").lower()
        if "boot" in s or "startup" in s:
            return True
    return False


# --------------------------------------------------------------------------
# Deploy flow
# --------------------------------------------------------------------------
def cmd_deploy(ip: str, wait_secs: float) -> int:
    if not LOCAL_PS1.is_file():
        print(f"[ERROR] 找不到本地脚本: {LOCAL_PS1}", file=sys.stderr)
        return 1
    local_bytes = LOCAL_PS1.read_bytes()
    local_sha = hashlib.sha256(local_bytes).hexdigest()
    print(f"[*] 本地脚本: {LOCAL_PS1.name} ({len(local_bytes)} B, sha256={local_sha[:16]}…)")
    print(f"[*] 目标平板: {ip}:{TABLET_PORT} | 任务: {TASK_NAME} | 目标文件: {DST_PATH}")

    with tempfile.TemporaryDirectory(prefix="wdr_v2_") as td:
        td_path = Path(td)
        token = secrets.token_hex(4)
        dl_dir = td_path / token
        dl_dir.mkdir(parents=True, exist_ok=True)
        (dl_dir / LOCAL_PS1.name).write_bytes(local_bytes)

        lan_ip = local_ip_for(ip)
        handler = functools.partial(_QuietHTTPRequestHandler, directory=str(td_path))
        httpd = http.server.ThreadingHTTPServer(("0.0.0.0", 0), handler)
        port = httpd.server_address[1]
        th = threading.Thread(target=httpd.serve_forever, daemon=True)
        th.start()
        url = f"http://{lan_ip}:{port}/{token}/{LOCAL_PS1.name}"
        print(f"[*] 临时 HTTP 推送服务: {url} (绑定 0.0.0.0:{port})", flush=True)

        deploy_ps = build_deploy_ps(url, local_sha)
        try:
            raw = tablet_post(ip, deploy_ps, timeout=120.0, want_marker=DEPLOY_MARKER_RE)
        except Exception as e:
            print(f"[FAIL] 发送部署脚本失败: {type(e).__name__}: {e}", file=sys.stderr)
            return 1
        finally:
            httpd.shutdown()
            httpd.server_close()

    info = parse_b64_marker(raw, DEPLOY_MARKER_RE)
    if info is None:
        snippet = (raw or "").strip().replace("\r", " ").replace("\n", " | ")[:400]
        print(f"[FAIL] 无法解析部署返回: {snippet}", file=sys.stderr)
        return 1
    print(f"[*] 远端阶段: stage={info.get('stage')} ok={info.get('ok')} sha={str(info.get('sha', ''))[:16]} size={info.get('size')} msg={info.get('msg', '') or '-'}")
    if not info.get("ok"):
        print(f"[FAIL] 远端部署失败: {info.get('msg', '')}", file=sys.stderr)
        return 1
    if str(info.get("sha", "")).lower() != local_sha or int(info.get("size", 0) or 0) != len(local_bytes):
        print("[FAIL] 远端上传校验不一致 (SHA-256/size)", file=sys.stderr)
        return 1
    print("[+] 上传 + 计划任务更新 + watchdog 切换已触发", flush=True)

    # --- wait for /ping ---
    print(f"[*] 等待新监听器接管（最长 {wait_secs:.0f}s）: GET /ping ...", flush=True)
    deadline = time.time() + wait_secs
    ping_ok = False
    last_err = ""
    while time.time() < deadline:
        try:
            st, body = _http_get(ip, "/ping", timeout=2.0)
            if st == 200 and body.strip() == "OK":
                ping_ok = True
                break
            last_err = f"HTTP {st} body={body[:80]!r}"
        except Exception as e:
            last_err = f"{type(e).__name__}: {e}"
        time.sleep(1.0)
    if not ping_ok:
        print(f"[FAIL] /ping 未恢复: {last_err}", file=sys.stderr)
        return 1
    print("[+] GET /ping -> 200 OK")

    # --- verify file / task / log through v2 POST /run ---
    verify_ps = build_verify_ps()
    vinfo: dict | None = None
    verr = ""
    vdeadline = time.time() + min(30.0, max(10.0, wait_secs))
    while time.time() < vdeadline:
        try:
            _st, vraw = _post_path(ip, "/run", verify_ps, timeout=15.0)
            data = parse_b64_marker(vraw, VERIFY_MARKER_RE)
            if data is None:
                verr = f"no verify marker: {vraw[:160]!r}"
            else:
                tail = "\n".join(str(x) for x in _as_list(data.get("log_tail")))
                if "remote_dbg_8765_v2 start" in tail:
                    vinfo = data
                    break
                verr = f"log_tail 缺少 v2 启动标记: {tail[-200:]!r}"
        except Exception as e:
            verr = f"{type(e).__name__}: {e}"
        time.sleep(1.0)
    if vinfo is None:
        print(f"[FAIL] v2 监听器校验失败: {verr}", file=sys.stderr)
        return 1

    results: list[tuple[str, bool, str]] = []

    def add(name: str, ok: bool, detail: str) -> None:
        results.append((name, bool(ok), detail))

    f_sha = str(vinfo.get("file_sha", "")).lower()
    add("磁盘文件 C:\\WinCaihong\\remote_dbg_8765.ps1 存在且 SHA-256 一致",
        int(vinfo.get("file_exists", 0) or 0) == 1 and f_sha == local_sha and int(vinfo.get("file_size", 0) or 0) == len(local_bytes),
        f"exists={vinfo.get('file_exists')} size={vinfo.get('file_size')} sha256={f_sha[:16]}… (期望 {local_sha[:16]}…)")

    add("计划任务 WinCaihongRemoteDbg 存在",
        int(vinfo.get("task_exists", 0) or 0) == 1,
        f"state={vinfo.get('task_state', '-')} user={vinfo.get('task_user', '-')} runlevel={vinfo.get('task_runlevel', '-')}")

    try:
        rc = int(vinfo.get("restart_count", -1))
    except (TypeError, ValueError):
        rc = -1
    add("任务设置 RestartCount=999", rc == 999, f"RestartCount={vinfo.get('restart_count')}")

    add("任务设置 RestartInterval=1m", _interval_is_1m(vinfo.get("restart_interval")),
        f"RestartInterval={vinfo.get('restart_interval')!r}")

    add("任务设置 ExecutionTimeLimit=0 (不限时)", _limit_is_zero(vinfo.get("exec_time_limit")),
        f"ExecutionTimeLimit={vinfo.get('exec_time_limit')!r}")

    trig = _as_list(vinfo.get("trigger_types"))
    add("任务触发器 = AtStartup (BootTrigger)", _trigger_is_boot(trig), f"triggers={trig}")

    add("任务主体 = SYSTEM (S-1-5-18)", _user_is_system(vinfo.get("task_user")),
        f"user={vinfo.get('task_user')!r} runlevel={vinfo.get('task_runlevel')!r}")

    action_args = str(vinfo.get("action_args", ""))
    add("任务动作运行 C:\\WinCaihong\\remote_dbg_8765.ps1",
        "remote_dbg_8765.ps1" in action_args.lower(),
        f"exec={vinfo.get('action_exec', '-')} args={action_args}")

    log_tail = "\n".join(str(x) for x in _as_list(vinfo.get("log_tail")))
    add("remote_dbg.log 出现 remote_dbg_8765_v2 启动标记",
        "remote_dbg_8765_v2 start" in log_tail,
        f"pid={vinfo.get('pid')} ps={vinfo.get('psver')} log_exists={vinfo.get('log_exists')}")

    print("\n=== 部署校验 ===")
    for name, ok, detail in results:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}")
        print(f"         {detail}")
    passed = sum(1 for _, ok, _ in results if ok)
    print(f"\n结果: {passed}/{len(results)} 项通过 | GET /ping -> 200 OK")
    return 0 if passed == len(results) else 1


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="部署加固版远程调试监听器 v2 (remote_dbg_8765_v2.ps1) 到平板并校验 /ping 与计划任务设置"
    )
    ap.add_argument("--ip", default=None, help=f"平板 IP（省略则扫描 {SUBNET_PREFIX}1..254:{TABLET_PORT}）")
    ap.add_argument("--wait", type=float, default=60.0, help="切换后等待新监听器就绪的最长秒数（默认 60）")
    args = ap.parse_args(argv)

    ip = resolve_tablet(args.ip)
    return cmd_deploy(ip, args.wait)


if __name__ == "__main__":
    sys.exit(main())