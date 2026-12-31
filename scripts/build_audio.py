#!/usr/bin/env python3
"""
build_audio.py - Cross-compile, PE32+ verify, catalog, and Authenticode-sign
CaihongAudio.sys (Windows 11 ARM64 PortCls WaveRT Speaker + Dual-Mic Array)
natively on macOS using Clang + lld-link + WDK 10.0.26100.6584 headers/libs.
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DRV_DIR = ROOT / "drivers" / "CaihongAudio"
POWER_INC = ROOT / "drivers" / "QcomPower" / "src"
WDK_ROOT = Path("/tmp/wdk_arm64/kits/c")
WDK_VER = "10.0.26100.0"
CERT_DIR = Path.home() / ".wincaihong_test_cert"
DIST_OUT = ROOT / "dist" / "drivers" / "CaihongAudio"
LLVM_BIN = "/opt/homebrew/opt/llvm/bin"


def main() -> int:
    inc_km = WDK_ROOT / "Include" / WDK_VER / "km"
    inc_sh = WDK_ROOT / "Include" / WDK_VER / "shared"
    inc_crt = WDK_ROOT / "Include" / WDK_VER / "km" / "crt"
    lib_km = WDK_ROOT / "Lib" / WDK_VER / "km" / "arm64"
    if not (inc_km / "portcls.h").is_file():
        print(f"[ERR] WDK headers not found at {inc_km}", file=sys.stderr)
        return 1

    env = os.environ.copy()
    env["PATH"] = f"{LLVM_BIN}:/opt/homebrew/bin:" + env.get("PATH", "")

    common_flags = [
        "--target=aarch64-pc-windows-msvc",
        "-fms-extensions", "-fms-compatibility", "-fms-compatibility-version=19.38",
        "-fno-builtin", "-fno-stack-protector", "-mno-stack-arg-probe", "-O2",
        "-D_ARM64_", "-D_M_ARM64", "-D_KERNEL_MODE", "-DPOOL_NX_OPTIN=1",
        "-DWINNT=1", "-D_WIN32_WINNT=0x0A00", "-DNTDDI_VERSION=0x0A00000C",
        "-w", "-Wno-invalid-token-paste",
        f"-I{DRV_DIR / 'src'}",
        f"-I{POWER_INC}",
        f"-isystem{inc_km}",
        f"-isystem{inc_sh}",
        f"-isystem{inc_crt}",
    ]

    with tempfile.TemporaryDirectory(prefix="caihong_aud_") as tmp:
        t = Path(tmp)
        objs = []
        for src in ["src/CaihongAudio.cpp", "src/CaihongAudHw.c", "src/CaihongAw88261.c"]:
            sp = DRV_DIR / src
            obj = t / (sp.stem + ".obj")
            is_cpp = sp.suffix == ".cpp"
            compiler = f"{LLVM_BIN}/clang++" if is_cpp else f"{LLVM_BIN}/clang"
            cmd = [compiler] + common_flags
            if is_cpp:
                cmd += ["-std=c++17", "-fno-exceptions", "-fno-rtti"]
            cmd += ["-c", str(sp), "-o", str(obj)]
            print(f"Compiling {src}...", flush=True)
            subprocess.run(cmd, env=env, check=True)
            objs.append(str(obj))

        sys_out = t / "CaihongAudio.sys"
        lld = shutil.which("lld-link", path=env["PATH"]) or "/opt/homebrew/bin/lld-link"
        link_cmd = [
            lld,
            "/NOLOGO", "/DRIVER:WDM", "/SUBSYSTEM:NATIVE,10.00", "/OSVERSION:10.0",
            "/MACHINE:ARM64", "/BASE:0x1C0000000", "/DYNAMICBASE", "/HIGHENTROPYVA",
            "/FIXED:NO", "/NXCOMPAT", "/TSAWARE:NO", "/INTEGRITYCHECK",
            "/INCREMENTAL:NO", "/NODEFAULTLIB", "/OPT:REF", "/OPT:ICF",
            "/ENTRY:DriverEntry",
            f"/OUT:{sys_out}",
            *objs,
            str(lib_km / "portcls.lib"),
            str(lib_km / "ntoskrnl.lib"),
            str(lib_km / "hal.lib"),
            str(lib_km / "ks.lib"),
        ]
        print("Linking CaihongAudio.sys...", flush=True)
        subprocess.run(link_cmd, env=env, check=True)

        pkg = t / "pkg"
        pkg.mkdir()
        shutil.copy2(DRV_DIR / "CaihongAudio.inf", pkg / "CaihongAudio.inf")
        signed_sys = pkg / "CaihongAudio.sys"

        sys.path.insert(0, str(ROOT / "kit" / "SM8650Kit" / "tools"))
        import win_arm64_build as wb
        wb.verify_pe_arm64_sys(sys_out)
        key, pem, der = wb.ensure_test_cert(CERT_DIR)
        subprocess.run([
            "/opt/homebrew/bin/osslsigncode", "sign",
            "-certs", str(pem), "-key", str(key),
            "-h", "sha256", "-n", "WinCaihong CaihongAudio Driver",
            "-in", str(sys_out), "-out", str(signed_sys),
        ], env=env, check=True)
        shutil.copy2(der, pkg / "wincaihong_test.cer")

        make_cat = ROOT / "kit" / "SM8650Kit" / "tools" / "make_cat.py"
        subprocess.run([
            sys.executable, str(make_cat),
            str(pkg), str(pkg / "CaihongAudio.cat"), str(pem), str(key),
        ], env=env, check=True)

        if DIST_OUT.exists():
            shutil.rmtree(DIST_OUT)
        shutil.copytree(pkg, DIST_OUT)
        print(f"[OK] Packaged CaihongAudio at {DIST_OUT} ({signed_sys.stat().st_size:,d} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
