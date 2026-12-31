#!/usr/bin/env python3
"""
build_camera.py - Build & sign the OnePlus Pad Pro (OPD2404 / SM8650) QcomCamera
driver (drivers/QcomCamera -> dist/drivers/QcomCamera).

Self-contained: does not touch scripts/build_drivers.py or other driver dirs.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KIT_TOOL = ROOT / "kit" / "SM8650Kit" / "tools" / "win_arm64_build.py"
DRV_DIR = ROOT / "drivers" / "QcomCamera"

SOURCES = [
    DRV_DIR / "src" / "QcomCamera.c",
]

INCLUDES = [
    DRV_DIR / "src" / "wdk",
    DRV_DIR / "src",
]

IMPORT_LIBS = [
    "ntoskrnl.exe:MmMapIoSpaceEx,IoConnectInterrupt,IoDisconnectInterrupt,"
    "KeInitializeMutex,KeReleaseMutex,KeQueryInterruptTimePrecise,KeSynchronizeExecution,"
    "ExReInitializeRundownProtection,RtlCompareMemory,_vsnprintf",
    "HAL.dll:KeGetCurrentIrql",
    "ks.sys:KsInitializeDriver,KsPinGetParentFilter,KsPinAttemptProcessing,"
    "KsPinGetLeadingEdgeStreamPointer,KsStreamPointerUnlock,"
    "KsStreamPointerAdvanceOffsetsAndUnlock",
]


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dist-dir", type=Path, default=ROOT / "dist")
    ap.add_argument("--cert-dir", type=Path, default=Path.home() / ".wincaihong_test_cert")
    ap.add_argument("--no-sign", action="store_true")
    ap.add_argument("--no-verify", action="store_true")
    args = ap.parse_args()

    env = os.environ.copy()
    for extra in ("/opt/homebrew/opt/llvm/bin", "/opt/homebrew/bin", "/usr/local/opt/llvm/bin"):
        if Path(extra).is_dir():
            env["PATH"] = f"{extra}:{env.get('PATH', '')}"

    dist_drivers = args.dist_dir / "drivers"
    dist_drivers.mkdir(parents=True, exist_ok=True)
    cert_out = args.dist_dir / "cert"
    cert_out.mkdir(parents=True, exist_ok=True)

    print("=== Building QcomCamera (SM8650 OPD2404) ===", flush=True)
    with tempfile.TemporaryDirectory(prefix="caihong_camera_") as tmp:
        out_dir = Path(tmp) / "QcomCamera"
        cmd = [
            sys.executable,
            str(KIT_TOOL),
            "--name", "QcomCamera",
            "--out-dir", str(out_dir),
            "--cert-dir", str(args.cert_dir),
            "--inf", str(DRV_DIR / "QcomCamera.inf"),
        ]
        if args.no_sign:
            cmd.append("--no-sign")
        for inc in INCLUDES:
            cmd.extend(["--include", str(inc)])
        for src in SOURCES:
            cmd.extend(["--src", str(src)])
        for imp in IMPORT_LIBS:
            cmd.extend(["--import-lib", imp])
        subprocess.run(cmd, env=env, check=True)

        pkg_src = out_dir / "pkg"
        if not pkg_src.is_dir():
            print(f"ERROR: package dir missing: {pkg_src}", file=sys.stderr)
            return 1
        pkg_dst = dist_drivers / "QcomCamera"
        if pkg_dst.exists():
            shutil.rmtree(pkg_dst)
        shutil.copytree(pkg_src, pkg_dst)

    sys_path = pkg_dst / "QcomCamera.sys"
    cat_path = pkg_dst / "QcomCamera.cat"
    inf_path = pkg_dst / "QcomCamera.inf"
    for p in (sys_path, inf_path):
        if not p.is_file():
            print(f"ERROR: missing output {p}", file=sys.stderr)
            return 1
    if not args.no_sign and not cat_path.is_file():
        print(f"ERROR: missing catalog {cat_path}", file=sys.stderr)
        return 1

    cer = args.cert_dir / "wincaihong_test.cer"
    if cer.is_file():
        shutil.copy2(cer, cert_out / "wincaihong_test.cer")

    print("\n=== QcomCamera Build Summary ===")
    print(f"  QcomCamera.sys : {sys_path.stat().st_size:,d} bytes  sha256={sha256_file(sys_path)[:16]}...")
    print(f"  QcomCamera.inf : {inf_path}  (DriverVer 12/29/2026,5.0.2.0; ACPI\\CAIH0009 + ROOT\\QcomCamera)")
    print(f"  QcomCamera.cat : {'OK' if cat_path.is_file() else 'not signed / missing'}")
    print(f"  Output dir     : {pkg_dst}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())