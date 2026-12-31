#!/usr/bin/env python3
"""
build_drivers.py - Cross-compile, PE32+ verify, catalog, and Authenticode-sign
Phase-2 Windows 11 ARM64 drivers for OnePlus Pad Pro (caihong / OPD2404, SM8650)
natively on macOS/Linux using Clang + lld-link + llvm-dlltool + osslsigncode.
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

# (package_name, driver_dir, inf_name, source_files, extra_import_libs)
PHASE2_DRIVERS = [
    (
        "WinShengGptGuard",
        ROOT / "drivers" / "GptGuard",
        "WinShengGptGuard.inf",
        ["src/WinShengGptGuard.c"],
        [
            "ntoskrnl.exe:IoBuildDeviceIoControlRequest,IoBuildSynchronousFsdRequest,IoAllocateMdl,IoFreeMdl,MmBuildMdlForNonPagedPool,MmMapLockedPagesSpecifyCache",
            "HAL.dll:KeGetCurrentIrql",
        ],
    ),
    (
        "NovatekTouch",
        ROOT / "drivers" / "NovatekTouch",
        "NovatekTouch.inf",
        ["src/CaihongTouch.c", "src/NvtProtocol.c"],
        [
            "ntoskrnl.exe:ExCreateCallback,ExRegisterCallback,ExUnregisterCallback,ObDereferenceObject",
            "hidclass.sys:HidRegisterMinidriver",
        ],
    ),
    (
        "SM8550Perf",
        ROOT / "drivers" / "SM8550Perf",
        "SM8550Perf.inf",
        ["src/SM8550Perf.c"],
        [
            "ntoskrnl.exe:ZwOpenKey,ZwQueryValueKey,ZwCreateKey,ZwSetValueKey",
            "HAL.dll:KeGetCurrentIrql",
        ],
    ),
    (
        "QcomPower",
        ROOT / "drivers" / "QcomPower",
        "QcomPower.inf",
        ["src/QcomPower.c", "src/QcomSmem.c", "src/QcomGlink.c", "src/ShengBattmgr.c", "src/CaihongAdspOtg.c", "src/CaihongBacklight.c", "src/CaihongSc8547.c"],
        [
            "ntoskrnl.exe:MmAllocateContiguousMemorySpecifyCache,MmFreeContiguousMemorySpecifyCache,MmGetPhysicalAddress,KeQueryPerformanceCounter,KeGetCurrentThread,KeSetPriorityThread,ZwReadFile,PoRegisterPowerSettingCallback,PoUnregisterPowerSettingCallback,IoCreateSymbolicLink,IoDeleteSymbolicLink",
            "ntoskrnl.exe:ZwCreateKey,ZwOpenKey,ZwQueryValueKey,ZwSetValueKey",
            "battc.sys:BatteryClassInitializeDevice,BatteryClassUpdateData,BatteryClassIoctl,BatteryClassStatusNotify,BatteryClassSystemControl,BatteryClassQueryWmiDataBlock,BatteryClassUnload",
            "wmilib.sys:WmiCompleteRequest",
        ],
    ),
    (
        "ShengKeys",
        ROOT / "drivers" / "QcomPower",
        "ShengKeys.inf",
        ["src/ShengKeys.c"],
        [
            "hidclass.sys:HidRegisterMinidriver",
        ],
    ),
    (
        "QcomUsb",
        ROOT / "drivers" / "QcomUsb",
        "QcomUsb.inf",
        ["src/QcomUsb.c"],
        [
            "ntoskrnl.exe:KeWaitForMultipleObjects,PoRegisterPowerSettingCallback,PoUnregisterPowerSettingCallback",
        ],
    ),
    (
        "CaihongPogo",
        ROOT / "drivers" / "CaihongPogo",
        "CaihongPogo.inf",
        ["src/CaihongPogo.c"],
        [
            "ntoskrnl.exe:ZwOpenKey,ZwQueryValueKey,ZwCreateKey,ZwSetValueKey,ZwClose,ExCreateCallback,ExNotifyCallback",
            "hidclass.sys:HidRegisterMinidriver",
        ],
    ),
    (
        "QcomBt7850",
        ROOT / "drivers" / "QcomBt7850",
        "QcomBt7850.inf",
        ["src/QcomBt7850.c"],
        [
            "ntoskrnl.exe:IoInitializeRemoveLockEx,IoAcquireRemoveLockEx,IoReleaseRemoveLockEx,IoReleaseRemoveLockAndWaitEx,KeWaitForMultipleObjects,KeQueryPerformanceCounter,KeGetCurrentThread,KeSetPriorityThread,PoRegisterPowerSettingCallback,PoUnregisterPowerSettingCallback,ZwReadFile,ZwWriteFile",
        ],
    ),
]


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dist-dir", type=Path, default=ROOT / "dist")
    ap.add_argument("--cert-dir", type=Path, default=Path.home() / ".wincaihong_test_cert")
    ap.add_argument("--no-sign", action="store_true")
    args = ap.parse_args()

    env = os.environ.copy()
    env["PATH"] = "/opt/homebrew/opt/llvm/bin:/opt/homebrew/bin:" + env.get("PATH", "")

    dist_drivers = args.dist_dir / "drivers"
    dist_drivers.mkdir(parents=True, exist_ok=True)
    cert_out = args.dist_dir / "cert"
    cert_out.mkdir(parents=True, exist_ok=True)

    summary = []
    with tempfile.TemporaryDirectory(prefix="caihong_drv_") as tmp:
        tmp_path = Path(tmp)
        for name, drv_dir, inf_name, srcs, imports in PHASE2_DRIVERS:
            print(f"\n=== Building {name} ===", flush=True)
            out_dir = tmp_path / name
            cmd = [
                sys.executable,
                str(KIT_TOOL),
                "--name", name,
                "--out-dir", str(out_dir),
                "--cert-dir", str(args.cert_dir),
                "--include", str(drv_dir / "src"),
                "--inf", str(drv_dir / inf_name),
            ]
            if args.no_sign:
                cmd.append("--no-sign")
            for s in srcs:
                cmd.extend(["--src", str(drv_dir / s)])
            for imp in imports:
                cmd.extend(["--import-lib", imp])

            subprocess.run(cmd, env=env, check=True)

            pkg_src = out_dir / "pkg"
            pkg_dst = dist_drivers / name
            if pkg_dst.exists():
                shutil.rmtree(pkg_dst)
            shutil.copytree(pkg_src, pkg_dst)

            sys_path = pkg_dst / f"{name}.sys"
            cat_path = pkg_dst / f"{Path(inf_name).stem}.cat"
            summary.append((name, sys_path.stat().st_size, sha256_file(sys_path)[:16], cat_path.is_file()))

    cer = args.cert_dir / "wincaihong_test.cer"
    if cer.is_file():
        shutil.copy2(cer, cert_out / "wincaihong_test.cer")

    print("\n=== Phase-2 ARM64 Driver Build Summary ===")
    for name, sz, h16, has_cat in summary:
        print(f"  {name:18s} {sz:8,d} bytes  sha256={h16}...  cat={'OK' if has_cat else 'MISSING'}")
    if cer.is_file():
        print(f"  Test Cert: {cert_out / 'wincaihong_test.cer'} (sha256={sha256_file(cer)[:16]}...)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
