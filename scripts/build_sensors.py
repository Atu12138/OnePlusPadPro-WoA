#!/usr/bin/env python3
"""
build_sensors.py - Build and sign the OnePlus Pad Pro (OPD2404 / SM8650) sensor
stack:
  1) QcomSensors.sys  (HID sensor minidriver: ALS / 3D Accel / 3D Gyro, QRTR/SSC
                       + FastRPC reverse tunnel, embedded OPD2404 registry)
  2) QcomPower.sys    (v2.3.5.0: ADSP owner + IPCRTR / fastrpcglink-apps-dsp
                       relay bridge required by QcomSensors)

Outputs to dist/drivers/QcomSensors/ and dist/drivers/QcomPower/, plus the
test certificate to dist/cert/. Does not modify scripts/build_drivers.py.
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


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


BUILD_TARGETS = [
    (
        "QcomSensors",
        ROOT / "drivers" / "QcomSensors",
        "QcomSensors.inf",
        [
            ROOT / "drivers" / "QcomSensors" / "src" / "QcomSensors.c",
            ROOT / "drivers" / "QcomSensors" / "src" / "caihong_sensors.c",
            ROOT / "drivers" / "QcomSensors" / "src" / "qcom_adsp" / "QcomQrtr.c",
            ROOT / "drivers" / "QcomSensors" / "src" / "caihong_shim.c",
        ],
        [
            ROOT / "drivers" / "QcomSensors" / "src",
            ROOT / "drivers" / "QcomSensors" / "src" / "qcom_adsp",
            ROOT / "drivers" / "QcomPower" / "src",
        ],
        [
            "hidclass.sys:HidRegisterMinidriver",
        ],
    ),
    (
        "QcomPower",
        ROOT / "drivers" / "QcomPower",
        "QcomPower.inf",
        [
            ROOT / "drivers" / "QcomPower" / "src" / "QcomPower.c",
            ROOT / "drivers" / "QcomPower" / "src" / "QcomSmem.c",
            ROOT / "drivers" / "QcomPower" / "src" / "QcomGlink.c",
            ROOT / "drivers" / "QcomPower" / "src" / "ShengBattmgr.c",
            ROOT / "drivers" / "QcomPower" / "src" / "CaihongAdspOtg.c",
            ROOT / "drivers" / "QcomPower" / "src" / "CaihongBacklight.c",
        ],
        [
            ROOT / "drivers" / "QcomPower" / "src",
        ],
        [
            "ntoskrnl.exe:MmAllocateContiguousMemorySpecifyCache,MmFreeContiguousMemorySpecifyCache,MmGetPhysicalAddress,"
            "KeQueryPerformanceCounter,KeGetCurrentThread,KeSetPriorityThread,ZwReadFile,"
            "PoRegisterPowerSettingCallback,PoUnregisterPowerSettingCallback,IoCreateSymbolicLink,IoDeleteSymbolicLink",
            "battc.sys:BatteryClassInitializeDevice,BatteryClassIoctl,BatteryClassStatusNotify,"
            "BatteryClassSystemControl,BatteryClassQueryWmiDataBlock,BatteryClassUnload",
            "wmilib.sys:WmiCompleteRequest",
        ],
    ),
]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dist-dir", type=Path, default=ROOT / "dist")
    ap.add_argument("--cert-dir", type=Path, default=Path.home() / ".wincaihong_test_cert")
    ap.add_argument("--no-sign", action="store_true")
    ap.add_argument("--sensors-only", action="store_true", help="Skip rebuilding QcomPower")
    args = ap.parse_args()

    env = os.environ.copy()
    for extra in ("/opt/homebrew/opt/llvm/bin", "/opt/homebrew/bin", "/usr/local/opt/llvm/bin"):
        if Path(extra).is_dir():
            env["PATH"] = f"{extra}:{env.get('PATH', '')}"

    dist_drivers = args.dist_dir / "drivers"
    dist_drivers.mkdir(parents=True, exist_ok=True)
    cert_out = args.dist_dir / "cert"
    cert_out.mkdir(parents=True, exist_ok=True)

    summary = []
    with tempfile.TemporaryDirectory(prefix="caihong_sensors_") as tmp:
        tmp_path = Path(tmp)
        targets = BUILD_TARGETS[:1] if args.sensors_only else BUILD_TARGETS
        for name, drv_dir, inf_name, srcs, includes, imports in targets:
            print(f"\n=== Building {name} ===", flush=True)
            out_dir = tmp_path / name
            cmd = [
                sys.executable,
                str(KIT_TOOL),
                "--name", name,
                "--out-dir", str(out_dir),
                "--cert-dir", str(args.cert_dir),
                "--inf", str(drv_dir / inf_name),
            ]
            if args.no_sign:
                cmd.append("--no-sign")
            for inc in includes:
                cmd.extend(["--include", str(inc)])
            for src in srcs:
                cmd.extend(["--src", str(src)])
            for imp in imports:
                cmd.extend(["--import-lib", imp])
            subprocess.run(cmd, env=env, check=True)

            pkg_src = out_dir / "pkg"
            if not pkg_src.is_dir():
                print(f"ERROR: {name} package dir missing: {pkg_src}", file=sys.stderr)
                return 1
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

    print("\n=== Sensor Stack Build Summary ===")
    for name, sz, h16, has_cat in summary:
        print(f"  {name:14s} {sz:8,d} bytes  sha256={h16}...  cat={'OK' if has_cat else 'MISSING'}")
    if cer.is_file():
        print(f"  Test Cert: {cert_out / 'wincaihong_test.cer'} (sha256={sha256_file(cer)[:16]}...)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())