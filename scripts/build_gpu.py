#!/usr/bin/env python3
"""
build_gpu.py - Cross-compile, link, sign and catalog the Adreno 750 (SM8650)
WDDM kernel-mode display driver for OnePlus Pad Pro (caihong / OPD2404).

Uses the Windows 11 ARM64 WDK headers/libs in /tmp/wdk_arm64/kits/c (or WDK_ROOT)
with clang + lld-link + llvm-rc + osslsigncode, matching the Sheng KMD build.
"""
from __future__ import annotations

import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DRV_DIR = ROOT / "drivers" / "Adreno750"
SRC_DIR = DRV_DIR / "src"
FW_DIR = DRV_DIR / "firmware"

C_SOURCES = [
    "a740_sched.c", "ddi.c", "disp.c", "disp_mpo.c", "dp.c",
    "eng.c", "hw.c", "log.c", "msm.c",
]
FW_FILES = ["gen70900_sqe.fw", "gen70900_aqe.fw", "gmu_gen70900.bin", "gen70900_zap.mbn"]
UMD_FILES = [
    "adreno740_d3d11umd.dll",
    "vulkan_freedreno.dll",
    "freedreno_icd.aarch64.json",
    "adreno740_ogl.dll",
    "adreno740_ogl_zink.dll",
    "adreno740_ogl_freedreno.dll",
    "adreno740_d3d12umd.dll",
    "adreno740_opencl.dll",
    "OpenCL.dll",
]
# 32-bit x86 WOW64 UMDs (deployed to SysWOW64 / DIRID 16425)
UMD32_FILES = [
    "adreno740_d3d11umd_x86.dll",
    "adreno740_d3d12umd_x86.dll",
    "vulkan_freedreno_x86.dll",
    "adreno740_ogl_x86.dll",
    "adreno740_ogl_freedreno_x86.dll",
    "adreno740_ogl_zink_x86.dll",
    "freedreno_icd.x86.json",
    "adreno740_opencl_x86.dll",
    "OpenCL_x86.dll",
]
WDK_LIBS = ["ntoskrnl.lib", "hal.lib", "displib.lib", "libcntpr.lib", "bufferoverflowfastfailk.lib", "aux_klib.lib"]


def tool(env_name: str, candidates: list[str]) -> str:
    if os.environ.get(env_name):
        return os.environ[env_name]
    for c in candidates:
        p = shutil.which(c)
        if p:
            return p
        if os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    raise FileNotFoundError(f"{env_name} not found; tried {candidates}")


def ensure_cert(cert_dir: Path) -> tuple[Path, Path, Path]:
    key = cert_dir / "wincaihong_test.key"
    pem = cert_dir / "wincaihong_test.pem"
    der = cert_dir / "wincaihong_test.cer"
    if key.is_file() and pem.is_file() and der.is_file():
        return key, pem, der
    cert_dir.mkdir(parents=True, exist_ok=True)
    openssl = tool("OPENSSL", ["openssl", "/opt/homebrew/opt/openssl@4/bin/openssl"])
    cnf = cert_dir / "codesign.cnf"
    cnf.write_text(
        "[req]\ndistinguished_name = dn\nx509_extensions = v3_codesign\nprompt = no\n"
        "[dn]\nCN = WinCaihongTest2026\n"
        "[v3_codesign]\nbasicConstraints = CA:FALSE\nkeyUsage = digitalSignature\n"
        "extendedKeyUsage = codeSigning\n"
    )
    subprocess.check_call([
        openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
        "-keyout", str(key), "-out", str(pem),
        "-not_before", "20200101000000Z", "-not_after", "20500101000000Z",
        "-sha256", "-config", str(cnf),
    ])
    subprocess.check_call([openssl, "x509", "-in", str(pem), "-outform", "DER", "-out", str(der)])
    return key, pem, der


def verify_sys(path: Path) -> tuple[int, int, int]:
    data = path.read_bytes()
    if data[:2] != b"MZ":
        raise ValueError(f"{path}: missing MZ header")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\x00\x00":
        raise ValueError(f"{path}: missing PE signature")
    mach = struct.unpack_from("<H", data, pe + 4)[0]
    sub = struct.unpack_from("<H", data, pe + 24 + 68)[0]
    dllc = struct.unpack_from("<H", data, pe + 24 + 70)[0]
    if mach != 0xAA64 or sub != 1 or dllc != 0x01E0:
        raise ValueError(f"{path}: bad image mach=0x{mach:04x} sub={sub} dllc=0x{dllc:04x}")
    return mach, sub, dllc


def read_driver_ver(inf_path: Path) -> str:
    """Return the version portion (after the date) of the INF DriverVer line."""
    text = inf_path.read_text(encoding="utf-8-sig", errors="replace")
    for line in text.splitlines():
        key, sep, value = line.partition("=")
        if sep and key.strip().lower() == "driverver":
            fields = [part.strip() for part in value.split(",")]
            if len(fields) >= 2 and fields[1]:
                return fields[1]
            raise ValueError(f"{inf_path}: malformed DriverVer line: {line!r}")
    raise ValueError(f"{inf_path}: DriverVer not found")


def main() -> int:
    wdk = Path(os.environ.get("WDK_ROOT", "/tmp/wdk_arm64/kits/c"))
    if not (wdk / "Include").is_dir():
        raise SystemExit(f"WDK not found: {wdk}")
    wdk_ver = sorted((wdk / "Include").iterdir())[0].name
    inc = wdk / "Include" / wdk_ver
    libdir = wdk / "Lib" / wdk_ver / "km" / "arm64"
    driver_ver = read_driver_ver(DRV_DIR / "Adreno750.inf")

    cc = tool("WIN_CC", ["/opt/homebrew/opt/llvm/bin/clang", "clang"])
    lld = tool("WIN_LLD", ["/opt/homebrew/bin/lld-link", "lld-link"])
    rc = tool("WIN_RC", ["/opt/homebrew/opt/llvm/bin/llvm-rc", "llvm-rc"])
    ossl = tool("OSSLSIGNCODE", ["/opt/homebrew/bin/osslsigncode", "osslsigncode"])

    cert_dir = Path.home() / ".wincaihong_test_cert"
    key, pem, der = ensure_cert(cert_dir)

    dist_pkg = ROOT / "dist" / "drivers" / "Adreno750"
    dist_cert = ROOT / "dist" / "cert"
    dist_cert.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="adreno750_") as td:
        out = Path(td)
        objs: list[Path] = []

        cflags = [
            "--target=aarch64-pc-windows-msvc",
            "-fms-extensions", "-fms-compatibility", "-fms-compatibility-version=19.38",
            "-D_ARM64_", "-DARM64", "-D_WIN64", "-D_KERNEL_MODE",
            "-DNTDDI_VERSION=0x0A00000F", "-DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1",
            "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-mno-stack-arg-probe",
            "-O2", "-Wall", "-Wextra",
            "-Wno-unknown-pragmas", "-Wno-microsoft-anon-tag", "-Wno-pragma-pack",
            "-Wno-missing-field-initializers", "-Wno-unused-parameter",
            "-Wno-ignored-attributes", "-Wno-incompatible-pointer-types-discards-qualifiers",
            f"-I{SRC_DIR}", f"-I{DRV_DIR}",
            "-isystem", str(inc / "km"),
            "-isystem", str(inc / "shared"),
            "-isystem", str(inc / "km" / "crt"),
        ]
        for name in C_SOURCES:
            src = SRC_DIR / name
            obj = out / (src.stem + ".obj")
            print(f"[CC] {name}", flush=True)
            subprocess.check_call([cc, *cflags, "-c", str(src), "-o", str(obj)])
            objs.append(obj)

        asm_obj = out / "smc_arm64.obj"
        print("[AS] smc_arm64.S", flush=True)
        subprocess.check_call([cc, "--target=aarch64-pc-windows-msvc", "-c", str(SRC_DIR / "smc_arm64.S"), "-o", str(asm_obj)])
        objs.append(asm_obj)

        res = out / "adreno740.res"
        print("[RC] adreno740.rc", flush=True)
        subprocess.check_call([rc, "-FO", str(res), "--", str(SRC_DIR / "adreno740.rc")])

        unsigned = out / "Adreno750_unsigned.sys"
        signed = out / "Adreno750.sys"
        print("[LD] Adreno750.sys", flush=True)
        subprocess.check_call([
            lld, "/NOLOGO", "/DRIVER", "/SUBSYSTEM:NATIVE,10.00", "/OSVERSION:10.0",
            "/BASE:0x1C0000000", "/DYNAMICBASE", "/HIGHENTROPYVA", "/FIXED:NO",
            "/NXCOMPAT", "/TSAWARE:NO", "/INTEGRITYCHECK", "/INCREMENTAL:NO",
            "/MERGE:.rdata=.text", "/ENTRY:GsDriverEntry",
            f"/OUT:{unsigned}", *[str(o) for o in objs], str(res),
            *[str(libdir / l) for l in WDK_LIBS],
        ])

        print("[SIGN] Adreno750.sys", flush=True)
        subprocess.check_call([
            ossl, "sign", "-certs", str(pem), "-key", str(key), "-h", "sha256",
            "-n", f"WinCaihong Adreno750 WDDM 2.7 KMD v{driver_ver}",
            "-in", str(unsigned), "-out", str(signed),
        ])

        if dist_pkg.exists():
            shutil.rmtree(dist_pkg)
        dist_pkg.mkdir(parents=True)
        shutil.copy2(signed, dist_pkg / "Adreno750.sys")
        shutil.copy2(DRV_DIR / "Adreno750.inf", dist_pkg / "Adreno750.inf")
        for fw in FW_FILES:
            src = FW_DIR / fw
            if not src.is_file():
                raise SystemExit(f"missing firmware: {src}")
            shutil.copy2(src, dist_pkg / fw)
        umd_dir = DRV_DIR / "umd"
        for umd in UMD_FILES + UMD32_FILES:
            src = umd_dir / umd
            if not src.is_file():
                raise SystemExit(f"missing UMD: {src}")
            shutil.copy2(src, dist_pkg / umd)

        make_cat = ROOT / "kit" / "SM8650Kit" / "tools" / "make_cat.py"
        print("[CAT] Adreno750.cat", flush=True)
        subprocess.check_call([sys.executable, str(make_cat), str(dist_pkg), str(dist_pkg / "Adreno750.cat"), str(pem), str(key)])

        shutil.copy2(der, dist_cert / "wincaihong_test.cer")

        sys_path = dist_pkg / "Adreno750.sys"
        mach, sub, dllc = verify_sys(sys_path)
        h = hashlib.sha256(sys_path.read_bytes()).hexdigest()
        print(f"\n=== Adreno 750 WDDM 2.7 KMD v{driver_ver} Build Summary ===")
        print(f"  WDK          : {wdk} ({wdk_ver})")
        print(f"  Package      : {dist_pkg}")
        for f in ["Adreno750.sys", "Adreno750.inf", "Adreno750.cat"]:
            p = dist_pkg / f
            print(f"  {f:14s}: {p.stat().st_size:>9,d} bytes")
        print(f"  Firmware     : {', '.join(FW_FILES)}")
        print(f"  UMD (ARM64)  : {', '.join(UMD_FILES)}")
        print(f"  UMD (WOW64)  : {', '.join(UMD32_FILES)}")
        print(f"  PE verify    : mach=0x{mach:04x} sub={sub} dllc=0x{dllc:04x}")
        print(f"  SHA256(.sys) : {h}")
        print(f"  Test cert    : {dist_cert / 'wincaihong_test.cer'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
