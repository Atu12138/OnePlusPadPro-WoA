#!/usr/bin/env python3
"""
build_winpe_bundle.py - Stage a self-contained, unattended SharkyWoA-caihong
Windows 11 ARM64 WinPE installer bundle from a local Windows 11 ARM64 ISO.

Produces:
  dist/winpe_staging/  (~8.1 GiB, FAT32-safe <= 3.5 GiB per file)
    - EFI/Boot/bootaa64.efi + boot/bcd + bootmgr.efi
    - sources/boot.wim          (patched with winpeshl.ini + WinCaihongPeInstall.cmd)
    - sources/install*.swm      (split from install.wim at 3500 MiB chunks for FAT32)
    - WinCaihong/               (all 5 signed ARM64 drivers, cert, unattend.xml, Init scripts)
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def run(cmd: list[str], env=None) -> None:
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, env=env, check=True)


def attach_iso(iso_path: Path) -> Path:
    out = subprocess.check_output(
        ["hdiutil", "attach", "-readonly", "-nobrowse", str(iso_path)],
        text=True,
    )
    for line in out.splitlines():
        parts = line.split("\t")
        if len(parts) >= 3 and parts[-1].startswith("/Volumes/"):
            return Path(parts[-1].strip())
    raise RuntimeError(f"Failed to find mount point in hdiutil output:\n{out}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--iso",
        type=Path,
        default=Path.home() / "Downloads" / "Windows11_Client_arm64_zh-cn_26300_9457.iso",
    )
    ap.add_argument("--out-dir", type=Path, default=ROOT / "dist" / "winpe_staging")
    args = ap.parse_args()

    if not args.iso.is_file():
        raise FileNotFoundError(f"ISO not found: {args.iso}")

    env = os.environ.copy()
    env["PATH"] = "/opt/homebrew/opt/dosfstools/sbin:/opt/homebrew/bin:" + env.get("PATH", "")
    wimlib = shutil.which("wimlib-imagex", path=env["PATH"])
    if not wimlib:
        raise FileNotFoundError("wimlib-imagex not found (brew install wimlib)")

    out = args.out_dir.resolve()
    if out.exists():
        for root_d, dirs, files in os.walk(out):
            os.chmod(root_d, 0o755)
            for d in dirs:
                os.chmod(os.path.join(root_d, d), 0o755)
            for f in files:
                os.chmod(os.path.join(root_d, f), 0o644)
        shutil.rmtree(out)
    out.mkdir(parents=True)

    mnt = attach_iso(args.iso)
    try:
        print(f"[OK] Mounted ISO at {mnt}", flush=True)

        # 1. Copy UEFI/WinPE boot files (excluding huge install.wim)
        for name in ("efi", "boot"):
            shutil.copytree(mnt / name, out / name)
        for name in ("bootmgr.efi", "bootmgfw.efi"):
            src_f = mnt / name
            if src_f.is_file():
                shutil.copy2(src_f, out / name)
        for root_d, dirs, files in os.walk(out):
            os.chmod(root_d, 0o755)
            for d in dirs:
                os.chmod(os.path.join(root_d, d), 0o755)
            for f in files:
                os.chmod(os.path.join(root_d, f), 0o644)

        (out / "sources").mkdir(parents=True, exist_ok=True)

        # 2. Copy boot.wim and inject winpeshl.ini + WinCaihongPeInstall.cmd into BOTH indices (1 & 2)
        boot_wim = out / "sources" / "boot.wim"
        print("[1/4] Copying sources/boot.wim...", flush=True)
        shutil.copy2(mnt / "sources" / "boot.wim", boot_wim)
        os.chmod(boot_wim, 0o644)

        winpeshl = ROOT / "scripts" / "winpeshl.ini"
        pe_cmd = ROOT / "scripts" / "WinCaihongPeInstall.cmd"
        update_cmds = (
            f"add '{winpeshl}' /Windows/System32/winpeshl.ini\n"
            f"add '{pe_cmd}' /WinCaihongPeInstall.cmd\n"
        )
        for idx in ("1", "2"):
            print(f"[2/4] Injecting unattended WinPE hook into boot.wim index {idx}...", flush=True)
            subprocess.run(
                [wimlib, "update", str(boot_wim), idx],
                input=update_cmds,
                text=True,
                env=env,
                check=True,
            )

        # 3. Split install.wim (7.3 GiB) into 3500 MiB FAT32-safe SWM chunks
        print("[3/4] Splitting sources/install.wim into FAT32-safe install*.swm (3500 MiB chunks)...", flush=True)
        run(
            [
                wimlib, "split",
                str(mnt / "sources" / "install.wim"),
                str(out / "sources" / "install.swm"),
                "3500",
            ],
            env=env,
        )

        # 4. Stage WinCaihong drivers, cert, unattend.xml, and FirstLogon scripts
        print("[4/4] Staging WinCaihong drivers, cert, and first-logon scripts...", flush=True)
        wc = out / "WinCaihong"
        wc.mkdir(parents=True, exist_ok=True)
        shutil.copytree(ROOT / "dist" / "drivers", wc / "drivers")
        shutil.copytree(ROOT / "dist" / "cert", wc / "cert")
        shutil.copy2(ROOT / "scripts" / "caihong_unattend.xml", wc / "unattend.xml")
        shutil.copy2(ROOT / "scripts" / "WinCaihongInit.ps1", wc / "WinCaihongInit.ps1")
        shutil.copy2(
            ROOT / "refs" / "SharkyWoA-sheng" / "scripts" / "Configure-GptGuard.ps1",
            wc / "Configure-GptGuard.ps1",
        )
        (wc / "caihong_pe_marker.txt").write_text("SharkyWoA-caihong OPD2404 WinPE Installer\r\n")

    finally:
        subprocess.run(["hdiutil", "detach", str(mnt), "-quiet"], check=False)

    # Summary
    total_bytes = sum(p.stat().st_size for p in out.rglob("*") if p.is_file())
    print(f"\n[OK] WinPE staging bundle ready at {out} ({total_bytes / (1024**3):.2f} GiB)")
    for p in sorted((out / "sources").iterdir()):
        print(f"  sources/{p.name:18s} {p.stat().st_size / (1024**2):8.1f} MiB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
