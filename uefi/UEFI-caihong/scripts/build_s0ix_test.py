#!/usr/bin/env python3
"""Rebuild only dist/UEFI-caihong-s0ix-test.img from the current caihong ACPI tables.

Never touches dist/UEFI-caihong.img or the stable outputs under uefi/UEFI-caihong/out/.
Workflow: gen_acpi.py -> sync AcpiTables into uefi-src caihongPkg -> EDK2 DEBUG build
-> package BootShim + SILICIUM_UEFI.fd + caihong.dtb as Android boot image v4.
"""
import shutil
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import build_uefi_caihong as b  # noqa: E402


def main():
    # 1. Generate/compile all ACPI tables (iasl)
    b.run([sys.executable, str(SCRIPT_DIR / "gen_acpi.py")])

    # 2. Sync only AcpiTables into uefi-src caihongPkg (leave all other pkg sources untouched)
    pkg_acpi = b.UEFI_SRC / "Platforms/OnePlus/caihongPkg/AcpiTables"
    if pkg_acpi.exists():
        shutil.rmtree(pkg_acpi)
    shutil.copytree(b.UEFI_CAIHONG / "AcpiTables", pkg_acpi)

    # 3. Incremental EDK2 build (same flags as build_uefi_caihong.py stable daily build)
    bin_dir = b.ensure_clang_bin_dir()
    env = b.make_edk2_env(bin_dir)
    fd_path = b.build_edk2(env, target="DEBUG")

    # 4. Pack dist/UEFI-caihong-s0ix-test.img only
    bootshim_bin = b.OUT_DIR / "BootShim.bin"
    assert bootshim_bin.is_file(), f"Missing BootShim.bin: {bootshim_bin}"
    dtb_path = b.UEFI_CAIHONG / "Resources/DTBs/caihong.dtb"
    out_img = b.REPO_ROOT / "dist/UEFI-caihong-s0ix-test.img"
    b.pack_android_v4(bootshim_bin, fd_path, dtb_path, out_img)
    print(f"[OK] Built {out_img} ({out_img.stat().st_size} bytes)")


if __name__ == "__main__":
    main()