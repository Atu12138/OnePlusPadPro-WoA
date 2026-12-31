#!/usr/bin/env python3
"""
build_all_drivers.py - OnePlus Pad Pro (OPD2404 / caihong, SM8650) WoA
13 个核心驱动统一构建与交叉校验入口。

功能：
  --list                     扫描 scripts/build_*.py 与 dist/drivers/，列出 13 个核心驱动、
                             当前 INF 版本、硬件 ID、主构建脚本以及额外/外部驱动目录。
  --only name1,name2         只构建指定驱动（按驱动映射调用对应 build_*.py）。
  --all                      通过 6 个构建脚本构建全部 13 个核心驱动并全量校验。
  --verify-only              不构建，只对全部 13 个驱动执行统一校验：
                               * .sys / .cat Authenticode 签名（测试证书链）
                               * .sys PE32+ ARM64 原生头与证书表
                               * .inf 签名声明、CatalogFile、DriverVer 格式、与源码 INF 一致
                               * .cat 目录覆盖包内全部文件（.sys/.dll Authenticode 摘要 + 其他文件 SHA-256）
                               * 版本号递增一致性：INF DriverVer == 源码/RC/构建脚本最高版本标记
                                 == PE FileVersion/ProductVersion（若存在），且不低于当前基线
仅使用 Python 标准库，签名校验依赖系统 osslsigncode / openssl。
"""
from __future__ import annotations

import argparse
import datetime as _dt
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS_DIR = ROOT / "scripts"
DIST_DRIVERS = ROOT / "dist" / "drivers"
DIST_CERT = ROOT / "dist" / "cert" / "wincaihong_test.cer"

# 与 scripts/deploy_woa_suite.py 的 DRIVER_ORDER 保持一致
CORE_DRIVERS = [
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

PHASE2_DRIVERS = {
    "WinShengGptGuard",
    "NovatekTouch",
    "SM8550Perf",
    "QcomPower",
    "ShengKeys",
    "QcomUsb",
    "CaihongPogo",
    "QcomBt7850",
}

DRIVER_BUILDERS = [
    "build_drivers.py",
    "build_audio.py",
    "build_sensors.py",
    "build_camera.py",
    "build_iris.py",
    "build_gpu.py",
]

# 驱动元数据：源 INF、版本标记扫描路径、主构建脚本、最低基线版本（防版本回退）
DRIVER_META: dict[str, dict] = {
    "SM8550Perf": {
        "src_inf": "drivers/SM8550Perf/SM8550Perf.inf",
        "version_scan": ["drivers/SM8550Perf/src", "scripts/build_drivers.py"],
        "builder": "build_drivers.py",
        "floor": "2.3.5.0",
        "summary": "SM8650 EPSS 4 域 DVFS + 15x TSENS 热控 + sleep 快照",
    },
    "ShengKeys": {
        "src_inf": "drivers/QcomPower/ShengKeys.inf",
        "version_scan": ["drivers/QcomPower/src/ShengKeys.c", "scripts/build_drivers.py"],
        "builder": "build_drivers.py",
        "floor": "2.3.1.3",
        "summary": "SPMI PDC 物理按键 HID（电源/音量）",
    },
    "QcomPower": {
        "src_inf": "drivers/QcomPower/QcomPower.inf",
        "version_scan": ["drivers/QcomPower/src", "scripts/build_drivers.py"],
        "builder": "build_drivers.py",
        "floor": "2.3.6.0",
        "summary": "ADSP 启动 + PMIC GLINK 电量/充电 + 传感器/DP AltMode 转发",
    },
    "CaihongPogo": {
        "src_inf": "drivers/CaihongPogo/CaihongPogo.inf",
        "version_scan": ["drivers/CaihongPogo/src", "scripts/build_drivers.py"],
        "builder": "build_drivers.py",
        "floor": "1.2.0.0",
        "summary": "Pogo 键盘/触控板/Hall + S0ix 0Hz 唤醒",
    },
    "CaihongAudio": {
        "src_inf": "drivers/CaihongAudio/CaihongAudio.inf",
        "version_scan": ["drivers/CaihongAudio/src", "scripts/build_audio.py"],
        "builder": "build_audio.py",
        "floor": "1.2.4.0",
        "summary": "6x AW88261 + AudioReach TDM 播放与双麦采集",
    },
    "QcomUsb": {
        "src_inf": "drivers/QcomUsb/QcomUsb.inf",
        "version_scan": ["drivers/QcomUsb/src", "scripts/build_drivers.py"],
        "builder": "build_drivers.py",
        "floor": "2.6.1.0",
        "summary": "USB-C Host / eUSB2 / DP AltMode 协作 + S0ix",
    },
    "QcomBt7850": {
        "src_inf": "drivers/QcomBt7850/QcomBt7850.inf",
        "version_scan": ["drivers/QcomBt7850/src", "scripts/build_drivers.py"],
        "builder": "build_drivers.py",
        "floor": "2.2.3.0",
        "summary": "WCN7850 Bluetooth 5.3 BTHX 传输过滤器 + LPE 0Hz",
    },
    "NovatekTouch": {
        "src_inf": "drivers/NovatekTouch/NovatekTouch.inf",
        "version_scan": ["drivers/NovatekTouch/src", "scripts/build_drivers.py"],
        "builder": "build_drivers.py",
        "floor": "2.8.0.0",
        "summary": "NT36532 3000x2120 10 指 + 14B 笔子报告 + 0Hz 待机",
    },
    "WinShengGptGuard": {
        "src_inf": "drivers/GptGuard/WinShengGptGuard.inf",
        "version_scan": ["drivers/GptGuard/src"],
        "builder": "build_drivers.py",
        "floor": "1.0.0.0",
        "allow_no_hwid": True,
        "hwid_override": "N/A (DiskDrive UpperFilter)",
        "summary": "DiskDrive GPT 过滤器（防跨区写入）",
    },
    "QcomSensors": {
        "src_inf": "drivers/QcomSensors/QcomSensors.inf",
        "version_scan": ["drivers/QcomSensors/src"],
        "builder": "build_sensors.py",
        "floor": "3.0.0.0",
        "summary": "ADSP SEE SSC + FastRPC：ALS / 加速度计 / 陀螺仪",
    },
    "QcomCamera": {
        "src_inf": "drivers/QcomCamera/QcomCamera.inf",
        "version_scan": ["drivers/QcomCamera/src", "scripts/build_camera.py"],
        "builder": "build_camera.py",
        "floor": "5.0.2.0",
        "summary": "SM8650 CAMSS/CCI v2：SC1320CS 后摄 + SC820CS 前摄",
    },
    "QcomIris": {
        "src_inf": "drivers/QcomIris/kmd/QcomIris.inf",
        "version_scan": ["drivers/QcomIris/kmd", "drivers/QcomIris/src", "scripts/build_iris.py"],
        "builder": "build_iris.py",
        "floor": "2.6.4.0",
        "summary": "Iris VPU3.3 硬件视频编解码（vpu33_4v.mbn + MFT）",
    },
    "Adreno750": {
        "src_inf": "drivers/Adreno750/Adreno750.inf",
        "version_scan": ["drivers/Adreno750/src", "scripts/build_gpu.py"],
        "builder": "build_gpu.py",
        "floor": "1.1.5.0",
        "summary": "Adreno 750 WDDM 2.7 KMD + DPU10.0 显示 + 24 个 UMD DLL",
    },
}

HWID_PREFIXES = ("ACPI\\", "PCI\\", "HID\\", "USB\\", "ROOT\\", "SWD\\", "BTH\\", "NANO8030\\")


# ---------------------------------------------------------------------------
# 通用解析工具
# ---------------------------------------------------------------------------
def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_inf(inf_path: Path) -> tuple[str, str]:
    """返回 (DriverVer 日期, DriverVer 版本号)。"""
    text = inf_path.read_text(errors="replace")
    m = re.search(r"(?im)^\s*DriverVer\s*=\s*([^,\r\n]+?)\s*,\s*([0-9][0-9.]+)\s*$", text)
    if not m:
        raise ValueError(f"未找到 DriverVer: {inf_path}")
    return m.group(1).strip(), m.group(2).strip()


def parse_inf_hwids(inf_path: Path) -> list[str]:
    hwids: list[str] = []
    for line in inf_path.read_text(errors="replace").splitlines():
        s = line.strip()
        if not s or s.startswith(";"):
            continue
        su = s.upper()
        if any(p in su for p in HWID_PREFIXES):
            for part in s.split(","):
                p = part.strip()
                if p.upper().startswith(HWID_PREFIXES) and p not in hwids:
                    hwids.append(p)
    return hwids


def version_tuple(v: str) -> tuple[int, int, int, int]:
    parts = v.split(".")
    if len(parts) != 4 or not all(p.isdigit() for p in parts):
        raise ValueError(f"非法四段版本号: {v}")
    nums = tuple(int(p) for p in parts)
    if any(n > 65535 for n in nums):
        raise ValueError(f"版本号段超出 0..65535: {v}")
    return nums  # type: ignore[return-value]


def parse_pe_header(sys_path: Path) -> dict:
    data = sys_path.read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("缺少 MZ 头")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\x00\x00":
        raise ValueError("缺少 PE 签名")
    machine = struct.unpack_from("<H", data, pe + 4)[0]
    num_sec = struct.unpack_from("<H", data, pe + 6)[0]
    opt_sz = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    dll_chars = struct.unpack_from("<H", data, opt + 70)[0]
    size_image = struct.unpack_from("<I", data, opt + 56)[0]
    dd_off = opt + (112 if magic == 0x20B else 96)
    cert_off, cert_sz = struct.unpack_from("<II", data, dd_off + 4 * 8)
    return {
        "machine": machine,
        "magic": magic,
        "subsystem": subsystem,
        "dll_chars": dll_chars,
        "size_image": size_image,
        "num_sections": num_sec,
        "opt_header_size": opt_sz,
        "cert_off": cert_off,
        "cert_sz": cert_sz,
    }


def pe_authenticode_digest(path: Path, algo: str = "sha256") -> bytes:
    """与 kit/SM8650Kit/tools/make_cat.py 完全一致的 Authenticode 镜像摘要。"""
    data = path.read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        return hashlib.new(algo, data).digest()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\x00\x00":
        return hashlib.new(algo, data).digest()
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    checksum_off = opt + 64
    if magic == 0x20B:
        dd_off = opt + 112
    elif magic == 0x10B:
        dd_off = opt + 96
    else:
        return hashlib.new(algo, data).digest()
    cert_dd_off = dd_off + 4 * 8
    cert_off, cert_sz = struct.unpack_from("<II", data, cert_dd_off)
    num_sec = struct.unpack_from("<H", data, pe + 6)[0]
    opt_sz = struct.unpack_from("<H", data, pe + 20)[0]
    size_of_headers = struct.unpack_from("<I", data, opt + 60)[0]
    h = hashlib.new(algo)
    h.update(data[:checksum_off])
    h.update(data[checksum_off + 4:cert_dd_off])
    h.update(data[cert_dd_off + 8:size_of_headers])
    sec_table = opt + opt_sz
    sections = []
    for i in range(num_sec):
        s_off = sec_table + i * 40
        raw_sz, raw_ptr = struct.unpack_from("<II", data, s_off + 16)
        if raw_sz > 0:
            sections.append((raw_ptr, raw_sz))
    sections.sort(key=lambda x: x[0])
    sum_hashed = size_of_headers
    for raw_ptr, raw_sz in sections:
        h.update(data[raw_ptr:raw_ptr + raw_sz])
        sum_hashed = max(sum_hashed, raw_ptr + raw_sz)
    end_excl_cert = len(data) - cert_sz if (cert_off > 0 and cert_sz > 0 and cert_off + cert_sz == len(data)) else len(data)
    if end_excl_cert > sum_hashed:
        h.update(data[sum_hashed:end_excl_cert])
    return h.digest()


def parse_catalog_hashes(cat_path: Path) -> set[bytes]:
    """递归解析 DER，收集目录 TrustedSubjects 中的摘要（含 32 字节 SHA-256）。"""
    buf = cat_path.read_bytes()
    hashes: set[bytes] = set()

    def tlv(off: int) -> tuple[int, int, int, int]:
        tag = buf[off]
        b1 = buf[off + 1]
        if b1 < 0x80:
            hl, vl = 2, b1
        else:
            n = b1 & 0x7F
            hl = 2 + n
            vl = int.from_bytes(buf[off + 2:off + 2 + n], "big")
        return tag, hl, vl, off + hl + vl

    def walk(start: int, end: int) -> None:
        off = start
        while off + 2 <= end:
            try:
                tag, hl, vl, nxt = tlv(off)
            except (IndexError, ValueError):
                break
            if nxt > end or hl > end - off:
                break
            if tag == 0x04 and vl in (20, 32):
                hashes.add(buf[off + hl:off + hl + vl])
            if tag & 0x20 and vl > 0:
                walk(off + hl, off + hl + vl)
            off = nxt

    walk(0, len(buf))
    return hashes


def extract_pe_version_strings(sys_path: Path) -> dict[str, str]:
    """从 PE 版本资源 UTF-16 字符串表中提取 FileVersion / ProductVersion（若存在）。"""
    data = sys_path.read_bytes()
    strs = [m.group(0).decode("utf-16le", "ignore")
            for m in re.finditer(rb"(?:[ -~]\x00){3,}", data)]
    out: dict[str, str] = {}
    for key in ("FileVersion", "ProductVersion"):
        for i, s in enumerate(strs):
            if s == key and i + 1 < len(strs) and re.fullmatch(r"\d+\.\d+\.\d+\.\d+", strs[i + 1]):
                out[key] = strs[i + 1]
                break
    return out


def scan_version_markers(driver: str) -> set[str]:
    versions: set[str] = set()
    roots = [ROOT / p for p in DRIVER_META[driver]["version_scan"]]
    files: list[Path] = []
    for p in roots:
        if p.is_dir():
            for f in p.rglob("*"):
                if not f.is_file():
                    continue
                if f.suffix.lower() not in (".c", ".cpp", ".h", ".rc", ".py"):
                    continue
                if any(part in ("tests", "wdk", "umd_patches", "__pycache__") for part in f.parts):
                    continue
                files.append(f)
        elif p.is_file():
            files.append(p)
    pat = re.compile(
        r'(?:v|VERSION\s*"\s*,\s*"|FileVersion"\s*,\s*"|ProductVersion"\s*,\s*")(\d+\.\d+\.\d+\.\d+)'
    )
    for f in files:
        try:
            text = f.read_text(errors="ignore")
        except OSError:
            continue
        for m in pat.finditer(text):
            v = m.group(1)
            parts = v.split(".")
            if parts[0] in ("0", "10"):
                continue
            try:
                if any(int(x) > 65535 for x in parts):
                    continue
            except ValueError:
                continue
            versions.add(v)
    return versions


# ---------------------------------------------------------------------------
# 扫描 scripts/build_*.py 与 dist/drivers/
# ---------------------------------------------------------------------------
def scan_build_scripts() -> tuple[list[Path], list[Path], dict[str, list[str]]]:
    all_scripts = sorted(p for p in SCRIPTS_DIR.glob("build_*.py") if p.name != Path(__file__).name)
    driver_scripts: list[Path] = []
    helper_scripts: list[Path] = []
    mentions: dict[str, list[str]] = {d: [] for d in CORE_DRIVERS}
    for s in all_scripts:
        if s.name in DRIVER_BUILDERS:
            driver_scripts.append(s)
        else:
            helper_scripts.append(s)
        text = s.read_text(errors="ignore")
        for d in CORE_DRIVERS:
            if re.search(rf"\b{re.escape(d)}\b", text):
                mentions[d].append(s.name)
    return driver_scripts, helper_scripts, mentions


def scan_dist_dirs() -> tuple[list[str], list[str]]:
    if not DIST_DRIVERS.is_dir():
        return [], []
    names = sorted(p.name for p in DIST_DRIVERS.iterdir() if p.is_dir())
    core = [n for n in names if n in DRIVER_META]
    extra = [n for n in names if n not in DRIVER_META]
    return core, extra


# ---------------------------------------------------------------------------
# --list
# ---------------------------------------------------------------------------
def cmd_list() -> int:
    driver_scripts, helper_scripts, mentions = scan_build_scripts()
    core_dirs, extra_dirs = scan_dist_dirs()

    print("OnePlus Pad Pro (OPD2404 / caihong, SM8650) WoA 13 核心驱动总览")
    print(f"仓库: {ROOT}")
    print(f"扫描 scripts/build_*.py: 共 {len(driver_scripts) + len(helper_scripts)} 个 "
          f"(驱动构建器 {len(driver_scripts)}: {', '.join(p.name for p in driver_scripts)}; "
          f"辅助脚本 {len(helper_scripts)}: {', '.join(p.name for p in helper_scripts) or '无'})")
    external_note = ", ".join(extra_dirs) if extra_dirs else "无"
    print(f"扫描 dist/drivers/: 核心驱动目录 {len(core_dirs)}/13；额外/外部目录: {external_note}")
    if extra_dirs:
        print("  [i] 额外目录为预编译外部包（无 scripts/build_*.py 构建入口），不纳入 13 核心驱动构建与校验。")
    print()
    hdr = f"{'#':<3} {'驱动':<18} {'版本':<10} {'DriverVer日期':<12} {'构建脚本':<16} {'硬件 ID':<36} 功能摘要"
    print(hdr)
    print("-" * len(hdr))
    for idx, name in enumerate(CORE_DRIVERS, 1):
        pkg = DIST_DRIVERS / name
        inf = pkg / f"{name}.inf"
        version, date_s, hwids = "MISSING", "-", "-"
        if inf.is_file():
            try:
                date_s, version = parse_inf(inf)
                date_s = date_s.replace("/", "/")
            except Exception as e:  # noqa: BLE001
                version = f"ERR:{e}"
            hwids = ", ".join(parse_inf_hwids(inf)) or DRIVER_META[name].get("hwid_override", "-")
        meta = DRIVER_META[name]
        builder = meta["builder"]
        scanned = ", ".join(mentions.get(name, [])) or "-"
        print(f"{idx:<3} {name:<18} {version:<10} {date_s:<12} {builder:<16} {hwids:<36} {meta['summary']}")
        if scanned and scanned != builder:
            print(f"    └ 脚本引用: {scanned} (主构建脚本: {builder})")
    print()
    print("提示: 运行 python3 scripts/build_all_drivers.py --verify-only 校验全部产物；"
          "python3 scripts/build_all_drivers.py --all 全量构建；"
          "--only name1,name2 选择性构建。")
    return 0


# ---------------------------------------------------------------------------
# 校验
# ---------------------------------------------------------------------------
def _verify_sig_with_osslsigncode(osslsigncode: str, ca_pem: Path, target: Path) -> tuple[bool, str]:
    try:
        cp = subprocess.run(
            [osslsigncode, "verify", "-CAfile", str(ca_pem), "-in", str(target)],
            capture_output=True, text=True, timeout=90,
        )
    except FileNotFoundError:
        return False, "未找到 osslsigncode"
    except subprocess.TimeoutExpired:
        return False, "osslsigncode 校验超时"
    out = (cp.stdout or "") + (cp.stderr or "")
    ok = cp.returncode == 0 and ("Succeeded" in out or "Signature verification: ok" in out)
    if ok:
        return True, "OK"
    tail = " | ".join(line.strip() for line in out.splitlines() if line.strip())[-240:]
    return False, f"校验失败 (rc={cp.returncode}): {tail}"


def verify_driver(name: str, osslsigncode: str | None, ca_pem: Path | None) -> dict:
    meta = DRIVER_META[name]
    pkg = DIST_DRIVERS / name
    res = {
        "name": name, "version": "-", "date": "-", "inf_version": "-",
        "pe_ok": False, "sys_sig": False, "cat_sig": False,
        "members_ok": False, "version_ok": False, "inf_ok": False,
        "errors": [], "notes": [],
    }
    err = res["errors"]

    sys_path = pkg / f"{name}.sys"
    inf_path = pkg / f"{name}.inf"
    cat_path = pkg / f"{name}.cat"
    for p in (sys_path, inf_path, cat_path):
        if not p.is_file():
            err.append(f"缺少产物: {p.relative_to(ROOT)}")
    if err:
        return res

    # 1. INF 检查 + DriverVer
    try:
        inf_text = inf_path.read_text(errors="replace")
        date_s, version = parse_inf(inf_path)
        res["version"], res["date"], res["inf_version"] = version, date_s, version
        version_tuple(version)
        _dt.datetime.strptime(date_s, "%m/%d/%Y")
        floor = meta["floor"]
        if version_tuple(version) < version_tuple(floor):
            err.append(f"版本回退: INF={version} < 基线 {floor}")
        if not re.search(r"(?im)^\s*Signature\s*=\s*\"?\$Windows NT\$\"?\s*$", inf_text):
            err.append("INF 缺少 Signature=\"$Windows NT$\"")
        catalogs = re.findall(r"(?im)^\s*CatalogFile(?:\.[A-Za-z0-9_]+)?\s*=\s*([^\s;]+)", inf_text)
        if not catalogs or all(c.strip('"').lower() != cat_path.name.lower() for c in catalogs):
            err.append(f"INF CatalogFile 未指向 {cat_path.name} (实际: {catalogs})")
        if not meta.get("allow_no_hwid") and not parse_inf_hwids(inf_path):
            err.append("INF 未解析到硬件 ID")
        src_inf = ROOT / meta["src_inf"]
        if not src_inf.is_file():
            err.append(f"缺少源码 INF: {meta['src_inf']}")
        else:
            norm = lambda b: b.replace(b"\r\n", b"\n").rstrip()
            if norm(inf_path.read_bytes()) != norm(src_inf.read_bytes()):
                err.append("dist INF 与源码 INF 内容不一致（源码/产物未同步）")
        res["inf_ok"] = not err
    except Exception as e:  # noqa: BLE001
        err.append(f"INF 解析失败: {e}")
        return res

    # 2. PE32+ ARM64 原生头
    try:
        pe = parse_pe_header(sys_path)
        if pe["machine"] != 0xAA64:
            err.append(f"PE Machine=0x{pe['machine']:04X} 不是 ARM64(0xAA64)")
        if pe["magic"] != 0x20B:
            err.append(f"PE Optional Magic=0x{pe['magic']:03X} 不是 PE32+(0x20B)")
        if pe["subsystem"] != 1:
            err.append(f"PE Subsystem={pe['subsystem']} 不是 Native(1)")
        if pe["size_image"] <= 0 or pe["num_sections"] <= 0:
            err.append("PE SizeOfImage/Sections 非法")
        if pe["cert_sz"] <= 0:
            err.append("PE 缺少证书表（未签名）")
        res["pe_ok"] = not any("PE " in x for x in err)
    except Exception as e:  # noqa: BLE001
        err.append(f"PE 头解析失败: {e}")

    # 3. .sys 内嵌签名
    if not osslsigncode or not ca_pem:
        err.append("缺少 osslsigncode 或测试证书 PEM，无法校验签名")
    else:
        ok, msg = _verify_sig_with_osslsigncode(osslsigncode, ca_pem, sys_path)
        res["sys_sig"] = ok
        if not ok:
            err.append(f".sys 签名非法: {msg}")
        ok, msg = _verify_sig_with_osslsigncode(osslsigncode, ca_pem, cat_path)
        res["cat_sig"] = ok
        if not ok:
            err.append(f".cat 签名非法: {msg}")

    # 4. 测试证书：dist/cert 必须存在；包内若附带 .cer 则要求与 dist/cert 一致
    if not DIST_CERT.is_file():
        err.append(f"缺少测试证书: {DIST_CERT.relative_to(ROOT)}")
    else:
        cert_hash = sha256_bytes(DIST_CERT.read_bytes())
        pkg_cers = list(pkg.glob("*.cer"))
        if not pkg_cers:
            res["notes"].append("包内未附带 .cer，使用 dist/cert/wincaihong_test.cer")
        for c in pkg_cers:
            if sha256_bytes(c.read_bytes()) != cert_hash:
                err.append(f"包内证书与 dist/cert 不一致: {c.name}")

    # 5. .cat 覆盖包内全部文件（含 .inf 与 .sys）
    try:
        cat_hashes = parse_catalog_hashes(cat_path)
        payloads = [
            p for p in sorted(pkg.iterdir())
            if p.is_file() and not p.name.startswith("._") and p.name != ".DS_Store"
            and p.suffix.lower() not in (".cat", ".cer", ".pnf")
        ]
        missing = []
        for p in payloads:
            if p.suffix.lower() in (".sys", ".dll", ".exe"):
                dg = pe_authenticode_digest(p)
            else:
                dg = hashlib.sha256(p.read_bytes()).digest()
            if dg not in cat_hashes:
                missing.append(p.name)
        if missing:
            err.append(f".cat 未覆盖文件: {', '.join(missing)}")
        inf_dg = hashlib.sha256(inf_path.read_bytes()).digest()
        if inf_dg not in cat_hashes:
            err.append(".cat 未包含 .inf 的 SHA-256 摘要")
        if pe_authenticode_digest(sys_path) not in cat_hashes:
            err.append(".cat 未包含 .sys 的 Authenticode 摘要")
        res["members_ok"] = not missing and res["cat_sig"] and not any(".cat 未" in x for x in err)
    except Exception as e:  # noqa: BLE001
        err.append(f".cat 成员解析失败: {e}")

    # 6. 版本号递增一致性：INF == 源码/RC/构建脚本最高标记 == PE 版本资源
    try:
        markers = scan_version_markers(name)
        if markers:
            max_marker = max(markers, key=version_tuple)
            if version_tuple(max_marker) != version_tuple(version):
                err.append(f"版本不一致: INF={version} 但源码/构建脚本最高版本标记={max_marker}")
        else:
            res["notes"].append("无源码版本标记，仅校验 INF/PE")
        pe_versions = extract_pe_version_strings(sys_path)
        for key, pv in pe_versions.items():
            if pv != version:
                err.append(f"PE {key}={pv} 与 INF={version} 不一致")
        res["version_ok"] = not any("版本" in x for x in err)
    except Exception as e:  # noqa: BLE001
        err.append(f"版本一致性检查失败: {e}")

    return res


def verify_drivers(names: list[str]) -> int:
    print(f"[verify] 开始校验 {len(names)} 个驱动产物（签名 / PE32+ ARM64 / INF / CAT 覆盖 / 版本一致性）")
    osslsigncode = shutil.which("osslsigncode")
    ca_pem: Path | None = None
    tmp_dir: str | None = None
    if osslsigncode and DIST_CERT.is_file():
        tmp_dir = tempfile.mkdtemp(prefix="caihong_verify_")
        ca_pem = Path(tmp_dir) / "wincaihong_ca.pem"
        openssl = shutil.which("openssl") or "openssl"
        cp = subprocess.run(
            [openssl, "x509", "-inform", "DER", "-in", str(DIST_CERT), "-out", str(ca_pem)],
            capture_output=True, text=True,
        )
        if cp.returncode != 0 or not ca_pem.is_file():
            print(f"[WARN] 测试证书转 PEM 失败: {cp.stderr.strip()}")
            ca_pem = None

    results = []
    try:
        for name in names:
            results.append(verify_driver(name, osslsigncode, ca_pem))
    finally:
        if tmp_dir:
            shutil.rmtree(tmp_dir, ignore_errors=True)

    print()
    hdr = f"{'驱动':<18} {'版本':<10} {'PE32+/ARM64':<12} {'SYS签名':<8} {'CAT签名':<8} {'CAT覆盖':<8} {'版本一致':<8} 结果"
    print(hdr)
    print("-" * 96)
    passed = 0
    for r in results:
        ok = not r["errors"]
        if ok:
            passed += 1
        yn = lambda b: "PASS" if b else "FAIL"  # noqa: E731
        print(f"{r['name']:<18} {r['version']:<10} {yn(r['pe_ok']):<12} {yn(r['sys_sig']):<8} "
              f"{yn(r['cat_sig']):<8} {yn(r['members_ok']):<8} {yn(r['version_ok']):<8} "
              f"{'PASS' if ok else 'FAIL'}")
        for note in r["notes"]:
            print(f"    [i] {note}")
        for e in r["errors"]:
            print(f"    [x] {e}")
    print()
    if passed == len(results):
        print(f"[PASS] {passed}/{len(results)} 个驱动通过全部校验。")
        return 0
    print(f"[FAIL] {passed}/{len(results)} 个驱动通过，{len(results) - passed} 个失败。")
    return 1


# ---------------------------------------------------------------------------
# 构建
# ---------------------------------------------------------------------------
def build_plan(selected: list[str]) -> list[tuple[list[str], set[str]]]:
    """根据所选驱动生成构建步骤：[(脚本参数列表, 该步骤覆盖的驱动集合)]。"""
    sel = set(selected)
    steps: list[tuple[list[str], set[str]]] = []
    if sel & PHASE2_DRIVERS:
        steps.append((["build_drivers.py"], set(PHASE2_DRIVERS)))
    if "CaihongAudio" in sel:
        steps.append((["build_audio.py"], {"CaihongAudio"}))
    if "QcomSensors" in sel:
        # --sensors-only 只重建 QcomSensors，避免覆盖 build_drivers.py 刚构建的 QcomPower
        steps.append((["build_sensors.py", "--sensors-only"], {"QcomSensors"}))
    if "QcomCamera" in sel:
        steps.append((["build_camera.py"], {"QcomCamera"}))
    if "QcomIris" in sel:
        steps.append((["build_iris.py"], {"QcomIris"}))
    if "Adreno750" in sel:
        steps.append((["build_gpu.py"], {"Adreno750"}))
    return steps


def preflight(selected: list[str]) -> bool:
    ok = True
    steps = build_plan(selected)
    for argv, _ in steps:
        script = SCRIPTS_DIR / argv[0]
        if not script.is_file():
            print(f"[ERROR] 构建脚本不存在: {script}", file=sys.stderr)
            ok = False
    if not DIST_CERT.is_file():
        print(f"[ERROR] 测试证书不存在: {DIST_CERT}", file=sys.stderr)
        ok = False
    if "QcomIris" in selected:
        sheng_zip = Path("/tmp/sheng_umd/SharkyWoA-sheng-installer-v2.1.4.2.zip")
        fw_candidates = [
            Path("/Volumes/CaihongWork/tablet-dump/vpu33_4v.mbn"),
            Path("/Volumes/CaihongWork/UniXNU-caihong/out/power-caihong/oneplus/vpu33_4v.mbn"),
        ]
        if not sheng_zip.is_file():
            print(f"[ERROR] QcomIris 依赖缺失: {sheng_zip}", file=sys.stderr)
            ok = False
        if not any(p.is_file() for p in fw_candidates):
            print("[ERROR] QcomIris 依赖缺失: vpu33_4v.mbn（未在 CaihongWork 找到）", file=sys.stderr)
            ok = False
    return ok


def run_build(selected: list[str]) -> int:
    if not preflight(selected):
        return 2
    steps = build_plan(selected)
    print(f"[build] 目标 {len(selected)} 个驱动，共 {len(steps)} 个构建步骤")
    for i, (argv, covered) in enumerate(steps, 1):
        cmd = [sys.executable, str(SCRIPTS_DIR / argv[0]), *argv[1:]]
        print(f"\n[{i}/{len(steps)}] {' '.join(cmd)}  (覆盖: {', '.join(sorted(covered))})", flush=True)
        cp = subprocess.run(cmd, cwd=str(ROOT))
        if cp.returncode != 0:
            print(f"[ERROR] 构建失败 (exit={cp.returncode}): {argv[0]}", file=sys.stderr)
            return cp.returncode or 1
        extra = covered & set(selected)
        if set(covered) - set(selected) and argv[0] == "build_drivers.py":
            print("  [i] build_drivers.py 按整包方式构建 8 个 Phase-2 驱动（包含所选驱动）。")
    print("\n[build] 全部构建步骤完成，开始校验。")
    return verify_drivers(selected)


def resolve_selection(raw: str) -> list[str]:
    names = [x.strip() for x in raw.split(",") if x.strip()]
    if not names:
        raise ValueError("--only 需要逗号分隔的驱动名")
    if names == ["all"]:
        return list(CORE_DRIVERS)
    unknown = [n for n in names if n not in DRIVER_META]
    if unknown:
        raise ValueError(f"未知驱动: {', '.join(unknown)}；可选: {', '.join(CORE_DRIVERS)}")
    deduped: list[str] = []
    for n in names:
        if n not in deduped:
            deduped.append(n)
    return deduped


def main() -> int:
    ap = argparse.ArgumentParser(
        description="OnePlus Pad Pro (OPD2404 / caihong) 13 个 WoA 驱动统一构建与校验工具",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="示例:\n"
        "  python3 scripts/build_all_drivers.py --list\n"
        "  python3 scripts/build_all_drivers.py --verify-only\n"
        "  python3 scripts/build_all_drivers.py --only QcomCamera,Adreno750\n"
        "  python3 scripts/build_all_drivers.py --all\n",
    )
    grp = ap.add_mutually_exclusive_group(required=True)
    grp.add_argument("--list", action="store_true", help="列出 13 个驱动版本、硬件 ID、构建脚本及扫描结果")
    grp.add_argument("--only", metavar="NAME1,NAME2", help="逗号分隔的驱动名（仅构建并校验所选驱动）")
    grp.add_argument("--all", action="store_true", help="构建全部 13 个驱动并全量校验")
    grp.add_argument("--verify-only", action="store_true", help="不构建，只校验全部 13 个驱动产物")
    args = ap.parse_args()

    if args.list:
        return cmd_list()
    if args.verify_only:
        return verify_drivers(list(CORE_DRIVERS))
    if args.all:
        return run_build(list(CORE_DRIVERS))
    try:
        selected = resolve_selection(args.only)
    except ValueError as e:
        ap.error(str(e))
    return run_build(selected)


if __name__ == "__main__":
    raise SystemExit(main())