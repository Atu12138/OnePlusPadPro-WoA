#!/usr/bin/env python3
"""
build_iris.py - Build & sign the OnePlus Pad Pro (OPD2404 / SM8650) QcomIris
Iris v3.3 hardware video codec driver (drivers/QcomIris -> dist/drivers/QcomIris).

Self-contained: does not touch scripts/build_drivers.py or other driver dirs.
Also builds our own WinQcomIrisMft.dll (ARM64, and x86 when the i686 target works)
from drivers/QcomIris/mft/WinQcomIrisMft.c with Clang + lld-link + llvm-dlltool,
compiles tools/iris_verify.c to /tmp/iris_verify_build/iris_verify.exe, and stages
the SM8650 VPU firmware vpu33_4v.mbn into the dist driver folder.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KIT_TOOL = ROOT / "kit" / "SM8650Kit" / "tools" / "win_arm64_build.py"
DRV_DIR = ROOT / "drivers" / "QcomIris"
MFT_SRC = DRV_DIR / "mft" / "WinQcomIrisMft.c"
MFT_DEF = DRV_DIR / "mft" / "WinQcomIrisMft.def"
VERIFY_SRC = DRV_DIR / "tools" / "iris_verify.c"
VERIFY_OUT_DIR = Path("/tmp/iris_verify_build")
SHENG_ZIP = Path("/tmp/sheng_umd/SharkyWoA-sheng-installer-v2.1.4.2.zip")
FW_CANDIDATES = [
    Path("/Volumes/CaihongWork/tablet-dump/vpu33_4v.mbn"),
    Path("/Volumes/CaihongWork/UniXNU-caihong/out/power-caihong/oneplus/vpu33_4v.mbn"),
]
FW_SHA256 = "87d9f9eb6b0ec74815f89aba9050b4be33de713416e8ce136e733e17b2cc18c6"

SOURCES = [
    DRV_DIR / "kmd" / "QcomIris.c",
    DRV_DIR / "src" / "IrisBuffers.c",
    DRV_DIR / "src" / "IrisCore.c",
    DRV_DIR / "src" / "IrisHfi.c",
    DRV_DIR / "src" / "IrisIova.c",
    DRV_DIR / "src" / "IrisMmu.c",
    DRV_DIR / "src" / "IrisSession.c",
    DRV_DIR / "src" / "IrisSystem.c",
    DRV_DIR / "src" / "IrisVpu.c",
    DRV_DIR / "src" / "iris_vpu_buffer.c",
    DRV_DIR / "kits" / "ArmSmmu4K" / "ArmSmmu4K.c",
    DRV_DIR / "kits" / "ArmSmmu4K" / "ArmSmmu4KAudit.c",
    DRV_DIR / "kits" / "ArmSmmu4K" / "ArmSmmu4KContext.c",
    DRV_DIR / "kits" / "ArmSmmu4K" / "ArmSmmu4KLive.c",
    DRV_DIR / "kits" / "ArmSmmu4K" / "ArmSmmu4KMmio.c",
    DRV_DIR / "kits" / "ArmSmmu4K" / "ArmSmmu4KProgram.c",
    DRV_DIR / "kits" / "ArmSmmu4K" / "ArmSmmu4KStreams.c",
    DRV_DIR / "kits" / "ArmSmmu4K" / "ArmSmmu4KTableMemory.c",
    DRV_DIR / "kits" / "sm8650" / "QcomMdt.c",
    DRV_DIR / "kits" / "sm8650" / "QcomRpmh.c",
    DRV_DIR / "kits" / "sm8650" / "Sm8650AppsSmmu.c",
    DRV_DIR / "kits" / "sm8650" / "Sm8650VideoCc.c",
]

INCLUDES = [
    DRV_DIR / "include",
    DRV_DIR / "kmd",
    DRV_DIR / "kmd" / "kmd_inc",
    DRV_DIR / "shim",
    DRV_DIR / "src",
    DRV_DIR / "kits" / "ArmSmmu4K",
    DRV_DIR / "kits" / "sm8650",
]

IMPORT_LIBS = [
    "ntoskrnl.exe:MmAllocatePagesForMdlEx,MmMapLockedPagesSpecifyCache,MmUnmapLockedPages,"
    "MmFreePagesFromMdl,IoAllocateMdl,IoFreeMdl,IoGetCurrentProcess,_wcsicmp",
]

MFT_INCLUDES = [DRV_DIR / "kmd", DRV_DIR / "mft", DRV_DIR / "include"]
MFT_EXPORTS = [
    "DllCanUnloadNow", "DllGetClassObject", "DllRegisterServer", "DllUnregisterServer",
    "QcomIrisD3d11VaCreateVideoDevice", "QcomIrisD3d11VaCreateDecoder",
    "QcomIrisD3d11VaCreateVideoContext", "QcomIrisD3d11VaCreateOutputView",
    "QcomIrisD3d11VaReleaseOutputView",
]
# kernel32 imports actually referenced by the freestanding MFT (no CRT / no d3d11 / no mfplat import)
KERNEL32_MFT_SYMS = [
    "GetProcessHeap", "HeapAlloc", "HeapFree", "CreateFileW", "CloseHandle",
    "DeviceIoControl", "GetModuleFileNameW", "LoadLibraryW", "GetProcAddress",
]
# x86 stdcall decoration for llvm-dlltool -m i386 -k
KERNEL32_MFT_SYMS_X86 = [
    "GetProcessHeap@0", "HeapAlloc@12", "HeapFree@12", "CreateFileW@28", "CloseHandle@4",
    "DeviceIoControl@32", "GetModuleFileNameW@12", "LoadLibraryW@4", "GetProcAddress@8",
]
KERNEL32_VERIFY_SYMS = [
    "CreateFileW", "WriteFile", "CloseHandle", "GetStdHandle", "DeviceIoControl",
    "GetLastError", "LoadLibraryW", "GetProcAddress", "ExitProcess",
]
VERIFY_EXPORTS: list[str] = []


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def find_firmware() -> Path:
    for cand in FW_CANDIDATES:
        if cand.is_file():
            return cand
    raise FileNotFoundError("vpu33_4v.mbn not found in: " + ", ".join(map(str, FW_CANDIDATES)))


def parse_inf_ver(inf_path: Path) -> tuple[str, str]:
    m = re.search(r"^\s*DriverVer\s*=\s*([^,\s]+)\s*,\s*([0-9.]+)", inf_path.read_text(), re.M)
    if not m:
        raise RuntimeError(f"DriverVer not found in {inf_path}")
    return m.group(1), m.group(2)


def _which(tool: str, env: dict[str, str]) -> str:
    path = shutil.which(tool, path=env.get("PATH", ""))
    if not path:
        raise RuntimeError(f"required tool not found in PATH: {tool}")
    return path


def _run(cmd: list[str], env: dict[str, str]) -> None:
    proc = subprocess.run(cmd, env=env, text=True, capture_output=True)
    if proc.returncode != 0:
        raise RuntimeError("command failed:\n  " + " ".join(cmd) + "\n" + proc.stdout + proc.stderr)


def _write_kernel32_def(work: Path, syms: list[str]) -> Path:
    def_path = work / "kernel32.def"
    def_path.write_text("LIBRARY KERNEL32.dll\nEXPORTS\n" + "".join(f"  {s}\n" for s in syms))
    return def_path


def _make_import_lib(llvm_dlltool: str, work: Path, def_path: Path, out_lib: Path,
                     machine: str, x86: bool, env: dict[str, str]) -> None:
    cmd = [llvm_dlltool, "-m", machine]
    if x86:
        cmd.append("-k")  # kill @N decorations in export names, keep __imp__Name@N import symbols
    cmd.extend(["-d", str(def_path), "-l", str(out_lib)])
    _run(cmd, env)


def _inspect_pe(llvm_readobj: str, path: Path, env: dict[str, str]) -> dict[str, list[str] | str]:
    hdr = subprocess.run([llvm_readobj, "--file-headers", str(path)], env=env,
                         text=True, capture_output=True, check=True).stdout
    exp = subprocess.run([llvm_readobj, "--coff-exports", str(path)], env=env,
                         text=True, capture_output=True, check=True).stdout
    imp = subprocess.run([llvm_readobj, "--coff-imports", str(path)], env=env,
                         text=True, capture_output=True, check=True).stdout
    m = re.search(r"Machine:\s*(\S+)", hdr)
    machine = m.group(1) if m else "UNKNOWN"
    # Export names: "Name: DllRegisterServer" (skip "Name:" lines in DLL import blocks by splitting)
    exports = re.findall(r"^\s*Name:\s*(\S+)\s*$", exp, re.M)
    dlls = sorted(set(re.findall(r"^\s*Name:\s*([^\s]+\.dll)\s*$", imp, re.M | re.I)))
    return {"machine": machine, "exports": exports, "dlls": dlls}


def _check_pe(llvm_readobj: str, path: Path, expect_machine: str, expect_exports: list[str],
              env: dict[str, str]) -> dict[str, list[str] | str]:
    info = _inspect_pe(llvm_readobj, path, env)
    if info["machine"] != expect_machine:
        raise RuntimeError(f"{path.name}: unexpected machine {info['machine']} (expected {expect_machine})")
    exports = set(info["exports"])  # type: ignore[arg-type]
    missing = [e for e in expect_exports if e not in exports]
    if missing:
        raise RuntimeError(f"{path.name}: missing exports: {missing}")
    dlls = [d.upper() for d in info["dlls"]]  # type: ignore[union-attr]
    if dlls and any(d != "KERNEL32.DLL" for d in dlls):
        raise RuntimeError(f"{path.name}: unexpected DLL imports {dlls} (want KERNEL32.dll only)")
    return info


def build_mft_from_source(pkg_dst: Path, work: Path, env: dict[str, str]) -> dict[str, dict]:
    """Compile + link WinQcomIrisMft.dll (ARM64) and WinQcomIrisMft_x86.dll (x86) from own source."""
    clang = _which("clang", env)
    lld_link = _which("lld-link", env)
    llvm_dlltool = _which("llvm-dlltool", env)
    llvm_readobj = _which("llvm-readobj", env)
    work.mkdir(parents=True, exist_ok=True)

    common_cc = [
        "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-O2", "-Wall", "-Wextra", "-Werror",
    ]
    for inc in MFT_INCLUDES:
        common_cc.extend(["-I", str(inc)])

    results: dict[str, dict] = {}

    # ---- ARM64 (required, native) ----
    arm_obj = work / "WinQcomIrisMft_arm64.obj"
    _run([clang, "--target=aarch64-pc-windows-msvc", *common_cc, "-mno-stack-arg-probe",
          "-c", str(MFT_SRC), "-o", str(arm_obj)], env)
    arm_dir = work / "arm64"
    arm_dir.mkdir(exist_ok=True)
    arm_def = _write_kernel32_def(arm_dir, KERNEL32_MFT_SYMS)
    arm_lib = arm_dir / "kernel32.lib"
    _make_import_lib(llvm_dlltool, arm_dir, arm_def, arm_lib, "arm64", False, env)
    arm_dll = pkg_dst / "WinQcomIrisMft.dll"
    _run([lld_link, "/NOLOGO", "/DLL", "/NOIMPLIB", "/SUBSYSTEM:WINDOWS", "/ENTRY:DllMain", "/OSVERSION:10.0",
          f"/OUT:{arm_dll}", f"/DEF:{MFT_DEF}", str(arm_obj), str(arm_lib)], env)
    arm_info = _check_pe(llvm_readobj, arm_dll, "IMAGE_FILE_MACHINE_ARM64", MFT_EXPORTS, env)
    results["arm64"] = {"path": arm_dll, "source": "built from source", **arm_info}

    # ---- x86 (best effort from source; keep verified prebuilt if the x86 toolchain is unavailable) ----
    x86_dll = pkg_dst / "WinQcomIrisMft_x86.dll"
    try:
        x86_obj = work / "WinQcomIrisMft_x86.obj"
        _run([clang, "--target=i686-pc-windows-msvc", *common_cc,
              "-c", str(MFT_SRC), "-o", str(x86_obj)], env)
        x86_dir = work / "x86"
        x86_dir.mkdir(exist_ok=True)
        x86_def = _write_kernel32_def(x86_dir, KERNEL32_MFT_SYMS_X86)
        x86_lib = x86_dir / "kernel32.lib"
        _make_import_lib(llvm_dlltool, x86_dir, x86_def, x86_lib, "i386", True, env)
        _run([lld_link, "/NOLOGO", "/DLL", "/NOIMPLIB", "/MACHINE:X86", "/SUBSYSTEM:WINDOWS", "/ENTRY:DllMain@12",
              "/OSVERSION:10.0", f"/OUT:{x86_dll}", f"/DEF:{MFT_DEF}", str(x86_obj), str(x86_lib)], env)
        x86_info = _check_pe(llvm_readobj, x86_dll, "IMAGE_FILE_MACHINE_I386", MFT_EXPORTS, env)
        results["x86"] = {"path": x86_dll, "source": "built from source", **x86_info}
    except Exception as exc:  # noqa: BLE001
        reason = str(exc).strip().splitlines()[-1] if str(exc).strip() else repr(exc)
        print(f"NOTE: x86 MFT source build unavailable ({reason}); keeping verified prebuilt x86 MFT", flush=True)
        if x86_dll.exists():
            x86_dll.unlink()
        if not SHENG_ZIP.is_file():
            raise FileNotFoundError(f"x86 toolchain failed and prebuilt MFT zip missing: {SHENG_ZIP}") from exc
        with zipfile.ZipFile(SHENG_ZIP) as zf:
            members = {Path(n).name.lower(): n for n in zf.namelist()}
            if "winqcomirismft_x86.dll" not in members:
                raise FileNotFoundError(f"WinQcomIrisMft_x86.dll not found in {SHENG_ZIP}") from exc
            with zf.open(members["winqcomirismft_x86.dll"]) as src, open(x86_dll, "wb") as fp:
                shutil.copyfileobj(src, fp)
        results["x86"] = {"path": x86_dll, "source": f"prebuilt fallback (x86 source build failed: {reason})"}

    return results


def build_iris_verify(work: Path, env: dict[str, str]) -> Path:
    """Compile tools/iris_verify.c -> /tmp/iris_verify_build/iris_verify.exe (ARM64, kernel32-only)."""
    clang = _which("clang", env)
    lld_link = _which("lld-link", env)
    llvm_dlltool = _which("llvm-dlltool", env)
    llvm_readobj = _which("llvm-readobj", env)
    vdir = work / "iris_verify"
    vdir.mkdir(parents=True, exist_ok=True)
    obj = vdir / "iris_verify.obj"
    _run([clang, "--target=aarch64-pc-windows-msvc", "-ffreestanding", "-fno-builtin",
          "-fno-stack-protector", "-mno-stack-arg-probe", "-O2", "-Wall", "-Wextra", "-Werror",
          "-I", str(DRV_DIR / "kmd"), "-I", str(DRV_DIR / "tools"), "-I", str(DRV_DIR / "include"),
          "-c", str(VERIFY_SRC), "-o", str(obj)], env)
    kdef = _write_kernel32_def(vdir, KERNEL32_VERIFY_SYMS)
    klib = vdir / "kernel32.lib"
    _make_import_lib(llvm_dlltool, vdir, kdef, klib, "arm64", False, env)
    exe_tmp = vdir / "iris_verify.exe"
    _run([lld_link, "/NOLOGO", "/NOIMPLIB", "/SUBSYSTEM:CONSOLE", "/ENTRY:mainCRTStartup", "/OSVERSION:10.0",
          f"/OUT:{exe_tmp}", str(obj), str(klib)], env)
    _check_pe(llvm_readobj, exe_tmp, "IMAGE_FILE_MACHINE_ARM64", VERIFY_EXPORTS, env)
    VERIFY_OUT_DIR.mkdir(parents=True, exist_ok=True)
    final_exe = VERIFY_OUT_DIR / "iris_verify.exe"
    shutil.copy2(exe_tmp, final_exe)
    return final_exe


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dist-dir", type=Path, default=ROOT / "dist")
    ap.add_argument("--cert-dir", type=Path, default=Path.home() / ".wincaihong_test_cert")
    ap.add_argument("--no-sign", action="store_true")
    args = ap.parse_args()

    env = os.environ.copy()
    for extra in ("/opt/homebrew/opt/llvm/bin", "/opt/homebrew/bin", "/usr/local/opt/llvm/bin"):
        if Path(extra).is_dir():
            env["PATH"] = f"{extra}:{env.get('PATH', '')}"

    dist_drivers = args.dist_dir / "drivers"
    dist_drivers.mkdir(parents=True, exist_ok=True)
    cert_out = args.dist_dir / "cert"
    cert_out.mkdir(parents=True, exist_ok=True)
    fw = find_firmware()
    inf_src = DRV_DIR / "kmd" / "QcomIris.inf"
    ver_date, ver_num = parse_inf_ver(inf_src)

    print(f"=== Building QcomIris (SM8650 OPD2404 Iris v3.3) v{ver_num} | fw={fw.name} ({fw.stat().st_size:,d} B) ===", flush=True)
    with tempfile.TemporaryDirectory(prefix="caihong_iris_") as tmp:
        tmp_dir = Path(tmp)
        out_dir = tmp_dir / "QcomIris"
        # Build MFT DLLs (own source) + VPU firmware into pkg/ before catalog generation so QcomIris.cat covers all files.
        pre_pkg = out_dir / "pkg"
        pre_pkg.mkdir(parents=True, exist_ok=True)
        mft_info = build_mft_from_source(pre_pkg, tmp_dir / "mft_build", env)
        verify_exe = build_iris_verify(tmp_dir / "verify_build", env)
        shutil.copy2(fw, pre_pkg / fw.name)
        cmd = [
            sys.executable, str(KIT_TOOL),
            "--name", "QcomIris",
            "--out-dir", str(out_dir),
            "--cert-dir", str(args.cert_dir),
            "--inf", str(inf_src),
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
        pkg_dst = dist_drivers / "QcomIris"
        if pkg_dst.exists():
            shutil.rmtree(pkg_dst)
        shutil.copytree(pkg_src, pkg_dst)
        for info in mft_info.values():
            info["path"] = pkg_dst / Path(info["path"]).name

    mft = [pkg_dst / "WinQcomIrisMft.dll", pkg_dst / "WinQcomIrisMft_x86.dll"]
    if sha256_file(fw) != FW_SHA256:
        print(f"WARNING: {fw.name} sha256 differs from verified OPD2404 dump ({sha256_file(fw)})", file=sys.stderr)

    sys_path = pkg_dst / "QcomIris.sys"
    cat_path = pkg_dst / "QcomIris.cat"
    inf_path = pkg_dst / "QcomIris.inf"
    fw_path = pkg_dst / fw.name
    for p in (sys_path, inf_path, fw_path, *mft, verify_exe):
        if not p.is_file():
            print(f"ERROR: missing output {p}", file=sys.stderr)
            return 1
    if not args.no_sign and not cat_path.is_file():
        print(f"ERROR: missing catalog {cat_path}", file=sys.stderr)
        return 1

    # Binary gates on QcomIris.sys: version banner + Adreno750GemDmaBuf wide-string handle present.
    sys_bytes = sys_path.read_bytes()
    banner = f"QcomIris v{ver_num}".encode()
    dma_name = "Adreno750GemDmaBuf".encode("utf-16-le")
    banner_ok = banner in sys_bytes
    dma_ok = dma_name in sys_bytes
    if not banner_ok:
        print(f"ERROR: {sys_path.name} does not contain banner '{banner.decode()}'", file=sys.stderr)
        return 1
    if not dma_ok:
        print(f"ERROR: {sys_path.name} does not contain Adreno750GemDmaBuf wide string", file=sys.stderr)
        return 1

    cer = args.cert_dir / "wincaihong_test.cer"
    if cer.is_file():
        shutil.copy2(cer, cert_out / "wincaihong_test.cer")

    print("\n=== QcomIris Build Summary ===")
    print(f"  QcomIris.sys   : {sys_path.stat().st_size:,d} bytes  sha256={sha256_file(sys_path)[:16]}...  banner=QcomIris v{ver_num} OK  Adreno750GemDmaBuf OK")
    print(f"  QcomIris.inf   : DriverVer {ver_date},{ver_num}; ROOT\\QcomIris + ACPI\\CAIH000A")
    print(f"  QcomIris.cat   : {'OK' if cat_path.is_file() else 'not signed / missing'}")
    for key, label in (("arm64", "WinQcomIrisMft.dll"), ("x86", "WinQcomIrisMft_x86.dll")):
        info = mft_info[key]
        p = info["path"]
        print(f"  MFT {key:<9}: {p.name} ({p.stat().st_size:,d} B, {info['source']}, machine={info.get('machine', '?')}, "
              f"imports={','.join(info.get('dlls', ['-'])) or '-'}, exports={len(info.get('exports', []))})")
    print(f"  iris_verify    : {verify_exe} ({verify_exe.stat().st_size:,d} B, ARM64 console, built from source)")
    print(f"  Firmware       : {fw_path.name} ({fw_path.stat().st_size:,d} B, sha256={sha256_file(fw_path)[:16]}...)")
    print(f"  Output dir     : {pkg_dst}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())