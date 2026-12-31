#!/usr/bin/env python3
"""End-to-end native builder for SharkyWoA-caihong UEFI (OnePlus Pad Pro / OPD2404, SM8650).

Produces:
  - out/SILICIUM_UEFI.fd & out/UEFI-caihong.img         (Daily Android Boot Image v4)
  - out/SILICIUM_UEFI_TEST.fd & out/UEFI-caihong-test.img (Safe test build w/ WDT + fastboot fallback)
"""
import argparse
import gzip
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

SCRIPT_DIR = Path(__file__).resolve().parent
UEFI_CAIHONG = SCRIPT_DIR.parent
REPO_ROOT = UEFI_CAIHONG.parents[1]
UEFI_SRC = REPO_ROOT / "uefi-src"
REFS_UNIXNU = REPO_ROOT / "refs/UniXNU-caihong"
OUT_DIR = UEFI_CAIHONG / "out"

FD_BASE = 0xA7100000
FD_SIZE = 0x00400000
FD_BLOCKS = FD_SIZE // 4096


def ensure_clang_bin_dir() -> Path:
    """Create a unified LLVM bin directory containing clang, lld-link, llvm-lib, llvm-rc, llvm-objcopy."""
    bin_dir = REPO_ROOT / ".toolchain/bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    search_dirs = [
        Path("/opt/homebrew/opt/llvm/bin"),
        Path("/opt/homebrew/bin"),
        Path("/usr/local/bin"),
        Path("/usr/bin"),
    ]
    tools = ["clang", "clang++", "lld-link", "llvm-lib", "llvm-ar", "llvm-objcopy", "llvm-rc", "nasm", "iasl"]
    for tool in tools:
        dst = bin_dir / tool
        if dst.exists() or dst.is_symlink():
            dst.unlink()
        found = None
        for d in search_dirs:
            cand = d / tool
            if cand.exists():
                found = cand
                break
        if found is None:
            raise SystemExit(f"Required tool not found: {tool}")
        dst.symlink_to(found)
    return bin_dir


def run(cmd, cwd=None, env=None):
    print("+", " ".join(str(c) for c in cmd))
    subprocess.run(cmd, cwd=cwd, env=env, check=True)


def apply_git_patch_if_needed(repo: Path, patch_path: Path, check_file: Path, marker: str):
    if marker in check_file.read_text(errors="replace"):
        return
    # Normalize CRLF in target files touched by patch
    for m in re.finditer(r"^\+\+\+ b/(.+)$", patch_path.read_text(), re.M):
        target = repo / m.group(1).strip()
        if target.is_file():
            raw = target.read_bytes()
            if b"\r\n" in raw:
                target.write_bytes(raw.replace(b"\r\n", b"\n"))
    run(["git", "apply", str(patch_path)], cwd=repo)


def apply_mu_basecore_patches():
    mu_base = UEFI_SRC / "Mu_Basecore"
    patches_dir = UEFI_SRC / "Resources/MuPatches"
    for name in ("Auth-Service.patch", "Boot-Manager.patch", "Timer.patch", "Usb-Bus.patch"):
        p = patches_dir / name
        if not p.is_file():
            continue
        # Test if already applied via reverse-check
        rev = subprocess.run(["git", "apply", "--check", "-R", str(p)], cwd=mu_base,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if rev.returncode == 0:
            continue
        fwd = subprocess.run(["git", "apply", "--check", str(p)], cwd=mu_base,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if fwd.returncode == 0:
            run(["git", "apply", str(p)], cwd=mu_base)
        else:
            print(f"[WARN] Mu_Basecore patch {name} did not cleanly match; skipping")


def sync_and_patch_uefi_src(diag: bool = False):
    # 1. Generate/compile ACPI tables
    run([sys.executable, str(SCRIPT_DIR / "gen_acpi.py")])

    # 2. Materialize Platforms/OnePlus/caihongPkg inside uefi-src
    pkg = UEFI_SRC / "Platforms/OnePlus/caihongPkg"
    if pkg.exists():
        shutil.rmtree(pkg)
    shutil.copytree(UEFI_CAIHONG / "Platforms/OnePlus/caihongPkg", pkg, dirs_exist_ok=True)
    shutil.copytree(UEFI_CAIHONG / "AcpiTables", pkg / "AcpiTables", dirs_exist_ok=True)
    shutil.copytree(UEFI_CAIHONG / "Drivers", pkg / "Drivers", dirs_exist_ok=True)
    shutil.copytree(UEFI_CAIHONG / "Include", pkg / "Include", dirs_exist_ok=True)
    shutil.copytree(UEFI_CAIHONG / "Library", pkg / "Library", dirs_exist_ok=True)

    # 2b. Triple-boot third-party packages (UniXNUPkg + DarwinBootPkg) -> uefi-src/ThirdParty.
    #     PACKAGES_PATH includes "ThirdParty", so caihong.dsc can name DarwinBootPkg/... directly.
    tp_src = UEFI_CAIHONG / "ThirdParty"
    tp_dst = UEFI_SRC / "ThirdParty"
    if tp_src.is_dir():
        if tp_dst.exists():
            shutil.rmtree(tp_dst)
        shutil.copytree(tp_src, tp_dst, dirs_exist_ok=True)
        print(f"[OK] Synced ThirdParty -> {tp_dst}")
    else:
        print(f"[WARN] {tp_src} not found; keeping existing {tp_dst} (if any)")

    # Config & DTB
    (UEFI_SRC / "Resources/Configs").mkdir(parents=True, exist_ok=True)
    (UEFI_SRC / "Resources/DTBs").mkdir(parents=True, exist_ok=True)
    shutil.copy2(UEFI_CAIHONG / "Resources/Configs/caihong.toml", UEFI_SRC / "Resources/Configs/caihong.toml")
    shutil.copy2(UEFI_CAIHONG / "Resources/DTBs/caihong.dtb", UEFI_SRC / "Resources/DTBs/caihong.dtb")

    # 3. Preserve ABL incoming x0 (FDT pointer) into gSecEntryArg0 + BootShim full image size
    mep = UEFI_SRC / "Silicon/Silicium/SiliciumPkg/Sec/AArch64/ModuleEntryPoint.S"
    mtxt = mep.read_text().replace("\r\n", "\n")
    if "gSecEntryArg0" not in mtxt:
        mtxt = mtxt.replace(
            "ASM_FUNC (_ModuleEntryPoint)\n",
            "ASM_FUNC (_ModuleEntryPoint)\n"
            "  // Preserve the Android bootloader's FDT pointer before platform code uses x0.\n"
            "  adr   x1, ASM_PFX (gSecEntryArg0)\n"
            "  str   x0, [x1]\n"
            "  dc    cvac, x1\n"
            "  dsb   sy\n\n",
            1,
        )
        mtxt += "\n  .align 3\n  .global ASM_PFX (gSecEntryArg0)\nASM_PFX (gSecEntryArg0):\n  .quad 0\n"
        mep.write_text(mtxt)

    sdec = UEFI_SRC / "Silicon/Silicium/SiliciumPkg/SiliciumPkg.dec"
    sdtxt = sdec.read_text().replace("\r\n", "\n")
    if "gSiliciumEntryArgHobGuid" not in sdtxt:
        sdtxt = sdtxt.replace(
            "[Guids]\n",
            "[Guids]\n  gSiliciumEntryArgHobGuid            = { 0xDAEE82E6, 0x8090, 0x4E72, { 0xBF, 0xB9, 0x78, 0xC1, 0x3C, 0xD4, 0xE3, 0x59 } }\n",
            1,
        )
        sdec.write_text(sdtxt)

    sinf = UEFI_SRC / "Silicon/Silicium/SiliciumPkg/Sec/Sec.inf"
    sitxt = sinf.read_text().replace("\r\n", "\n")
    if "gSiliciumEntryArgHobGuid" not in sitxt:
        sitxt = sitxt.replace("[Guids]\n", "[Guids]\n  gSiliciumEntryArgHobGuid\n", 1)
        sinf.write_text(sitxt)

    sc = UEFI_SRC / "Silicon/Silicium/SiliciumPkg/Sec/Sec.c"
    sctxt = sc.read_text().replace("\r\n", "\n")
    if "gSecEntryArg0" not in sctxt:
        sctxt = sctxt.replace('#include "Sec.h"\n', '#include "Sec.h"\n\nextern UINT64 gSecEntryArg0;\n', 1)
        sctxt = sctxt.replace(
            "  // Run Library Cconstructors\n",
            "  BuildGuidDataHob (&gSiliciumEntryArgHobGuid, &gSecEntryArg0, sizeof (gSecEntryArg0));\n\n"
            "  // Run Library Cconstructors\n",
            1,
        )
        sc.write_text(sctxt)

    bs = UEFI_SRC / "BootShim/BootShim.S"
    bstxt = bs.read_text().replace("\r\n", "\n")
    if "FD_SIZE + (_Payload - _Head)" not in bstxt:
        bstxt = bstxt.replace(".quad FD_SIZE         /* Image Size */", ".quad FD_SIZE + (_Payload - _Head) /* Full uncompressed image size */", 1)
        bs.write_text(bstxt)

    # 4. Apply Mu_Basecore upstream patches
    apply_mu_basecore_patches()

    # 5. Patch UfsPassThru.c for ABL-initialized UFS 4.0 (SkipLinkStartup -> SSU Active wake)
    ufs_pt = UEFI_SRC / "Mu_Basecore/MdeModulePkg/Bus/Ufs/UfsPassThruDxe/UfsPassThru.c"
    utxt = ufs_pt.read_text().replace("\r\n", "\n")
    old_init = (
        "  Status = UfsFinishDeviceInitialization (Private);\n"
        "  if (EFI_ERROR (Status)) {\n"
        '    DEBUG ((DEBUG_ERROR, "Device failed to finish initialization, Status = %r\\n", Status));\n'
        "    goto Error;\n"
        "  }"
    )
    new_init = (
        "  if ((mUfsHcPlatform == NULL) || !mUfsHcPlatform->SkipLinkStartup) {\n"
        "    Status = UfsFinishDeviceInitialization (Private);\n"
        "    if (EFI_ERROR (Status)) {\n"
        '      DEBUG ((DEBUG_ERROR, "Device failed to finish initialization, Status = %r\\n", Status));\n'
        "      goto Error;\n"
        "    }\n"
        "  } else {\n"
        "    EFI_EXT_SCSI_PASS_THRU_SCSI_REQUEST_PACKET SsuPkt;\n"
        "    UINT8 SsuCdb[6] = { 0x1B, 0x00, 0x00, 0x00, 0x10, 0x00 };\n"
        "    UINT8 SsuSense[32];\n"
        "    ZeroMem (&SsuPkt, sizeof (SsuPkt));\n"
        "    ZeroMem (SsuSense, sizeof (SsuSense));\n"
        "    SsuPkt.Timeout         = UFS_TIMEOUT;\n"
        "    SsuPkt.Cdb             = SsuCdb;\n"
        "    SsuPkt.CdbLength       = sizeof (SsuCdb);\n"
        "    SsuPkt.DataDirection   = EFI_EXT_SCSI_DATA_DIRECTION_READ;\n"
        "    SsuPkt.SenseData       = SsuSense;\n"
        "    SsuPkt.SenseDataLength = sizeof (SsuSense);\n"
        "    Status = UfsExecScsiCmds (Private, UFS_WLUN_UFS_DEV, &SsuPkt, NULL);\n"
        '    DEBUG ((DEBUG_ERROR, "UfsPassThru: SSU(Active, 0xD0) -> %r TargetSt=%x SK=%x ASC=%x\\n", Status, SsuPkt.TargetStatus, SsuSense[2], SsuSense[12]));\n'
        "  }"
    )
    if "SkipLinkStartup" not in utxt:
        assert old_init in utxt, "Failed to locate UfsFinishDeviceInitialization in UfsPassThru.c"
        ufs_pt.write_text(utxt.replace(old_init, new_init, 1))

    # 6. Patch UfsPassThruHci.c to use SIMPLE task attribute
    ufs_hci = UEFI_SRC / "Mu_Basecore/MdeModulePkg/Bus/Ufs/UfsPassThruDxe/UfsPassThruHci.c"
    htxt = ufs_hci.read_text().replace("\r\n", "\n")
    htxt = htxt.replace("Flags = BIT0 | BIT6;", "Flags = BIT6;")
    htxt = htxt.replace("Flags = BIT0 | BIT5;", "Flags = BIT5;")
    htxt = htxt.replace("Flags = BIT0;", "Flags = 0;")
    ufs_hci.write_text(htxt)

    # 7. Patch ScsiDisk.c to cap transfer length to 2 MiB
    scsi_disk = UEFI_SRC / "Mu_Basecore/MdeModulePkg/Bus/Scsi/ScsiDiskDxe/ScsiDisk.c"
    stxt = scsi_disk.read_text().replace("\r\n", "\n")
    old_maxblk = (
        "  if (!ScsiDiskDevice->Cdb16Byte) {\n"
        "    MaxBlock = 0xFFFF;\n"
        "  } else {\n"
        "    MaxBlock = 0xFFFFFFFF;\n"
        "  }"
    )
    new_maxblk = old_maxblk + (
        "\n  if (BlockSize != 0 && MaxBlock > (0x200000U / BlockSize)) {\n"
        "    MaxBlock = 0x200000U / BlockSize;\n"
        "  }"
    )
    if "0x200000U / BlockSize" not in stxt:
        assert stxt.count(old_maxblk) >= 2, "Expected MaxBlock blocks in ScsiDisk.c"
        scsi_disk.write_text(stxt.replace(old_maxblk, new_maxblk))

    # 8. Mirror FrameBufferSerialPortLib logs to 0xA7605000 ring buffer.
    # Keep screen silent in clean builds so Sharky Boot Menu renders cleanly without console overlay;
    # pass --diag to draw serial logs onto the framebuffer during bring-up debugging.
    fb_ser = UEFI_SRC / "Silicon/Silicium/SiliciumPkg/Library/FrameBufferSerialPortLib/FrameBufferSerialPortLib.c"
    if fb_ser.is_file():
        ftxt = fb_ser.read_text().replace("\r\n", "\n")
        if "0x474C4853U" not in ftxt:
            mirror = (
                "  {\n"
                "    volatile UINT32 *LogHdr = (volatile UINT32 *)(UINTN)0xA7605000ULL;\n"
                "    UINT8 *LogRing = (UINT8 *)(UINTN)0xA7605010ULL;\n"
                "    if (LogHdr[0] != 0x474C4853U) { LogHdr[0] = 0x474C4853U; LogHdr[1] = 0; }\n"
                "    UINT32 Pos = LogHdr[1];\n"
                "    for (UINTN k = 0; k < NumberOfBytes; k++) { LogRing[Pos % 0x6FF0U] = Buffer[k]; Pos++; }\n"
                "    LogHdr[1] = Pos;\n"
                "    WriteBackDataCacheRange ((VOID *)(UINTN)0xA7605000ULL, 0x7000U);\n"
                "  }\n\n"
                "  // Write Debug Message to Frame Buffer"
            )
            assert "  // Write Debug Message to Frame Buffer" in ftxt
            ftxt = ftxt.replace("  // Write Debug Message to Frame Buffer", mirror, 1)
        if diag:
            ftxt = ftxt.replace(
                "    WriteBackDataCacheRange ((VOID *)(UINTN)0xA7605000ULL, 0x7000U);\n  }\n  return NumberOfBytes;\n",
                "    WriteBackDataCacheRange ((VOID *)(UINTN)0xA7605000ULL, 0x7000U);\n  }\n",
            )
        else:
            if "  }\n  return NumberOfBytes;\n" not in ftxt:
                ftxt = ftxt.replace(
                    "    WriteBackDataCacheRange ((VOID *)(UINTN)0xA7605000ULL, 0x7000U);\n  }\n",
                    "    WriteBackDataCacheRange ((VOID *)(UINTN)0xA7605000ULL, 0x7000U);\n  }\n  return NumberOfBytes;\n",
                    1,
                )
        fb_ser.write_text(ftxt)

    # 9. Patch KernelErrataPatcherLib (Germanium RO|XP + MAX_LOADER_RANGES=256)
    kep_dir = UEFI_SRC / "Silicon/Silicium/SiliciumPkg/Library/KernelErrataPatcherLib"
    ma_c = kep_dir / "MemoryAttribute.c"
    if ma_c.is_file():
        mtxt = ma_c.read_text().replace("\r\n", "\n")
        old_ma = (
            "  UINTN WinloadLength = ALIGN_VALUE ((mWinloadEnd - mWinloadBase), EFI_PAGE_SIZE);\n\n"
            "  // Set / Clear Read-Only Memory Attribute\n"
            "  return Enable ? mMemoryAttributeProtocol->SetMemoryAttributes   (mMemoryAttributeProtocol, mWinloadBase, WinloadLength, EFI_MEMORY_RO)\n"
            "                : mMemoryAttributeProtocol->ClearMemoryAttributes (mMemoryAttributeProtocol, mWinloadBase, WinloadLength, EFI_MEMORY_RO);"
        )
        new_ma = (
            "  EFI_PHYSICAL_ADDRESS PatchBase = (mWinloadBase >= EFI_PAGE_SIZE) ? (mWinloadBase - EFI_PAGE_SIZE) : mWinloadBase;\n"
            "  UINTN WinloadLength = ALIGN_VALUE ((mWinloadEnd - PatchBase), EFI_PAGE_SIZE);\n\n"
            "  return Enable ? mMemoryAttributeProtocol->SetMemoryAttributes   (mMemoryAttributeProtocol, PatchBase, WinloadLength, EFI_MEMORY_RO)\n"
            "                : mMemoryAttributeProtocol->ClearMemoryAttributes (mMemoryAttributeProtocol, PatchBase, WinloadLength, EFI_MEMORY_RO | EFI_MEMORY_XP);"
        )
        if "PatchBase" not in mtxt and old_ma in mtxt:
            ma_c.write_text(mtxt.replace(old_ma, new_ma, 1))
    kh = kep_dir / "KernelErrataPatcherLib.h"
    if kh.is_file():
        kh.write_text(kh.read_text().replace("#define MAX_LOADER_RANGES 64", "#define MAX_LOADER_RANGES 256"))

    # 10. Wire CaihongAutoBoot + SharkyBootMenu into PlatformBootManagerLib
    pbm_dir = UEFI_SRC / "Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib"
    pbm_inf = pbm_dir / "PlatformBootManagerLib.inf"
    pbm_c = pbm_dir / "PlatformBootManager.c"
    itxt = pbm_inf.read_text().replace("\r\n", "\n")
    if "MdeModulePkg/MdeModulePkg.dec" not in itxt:
        itxt = itxt.replace("[Packages]\n", "[Packages]\n  MdeModulePkg/MdeModulePkg.dec\n", 1)
    if "UniXNUPkg/UniXNUPkg.dec" not in itxt:
        if "[Packages]\n" in itxt:
            itxt = itxt.replace("[Packages]\n", "[Packages]\n  UniXNUPkg/UniXNUPkg.dec\n", 1)
        else:
            itxt += "\n[Packages]\n  UniXNUPkg/UniXNUPkg.dec\n"
    for lib in ("DevicePathLib", "MemoryAllocationLib", "PrintLib", "UefiLib", "CacheMaintenanceLib"):
        if lib not in itxt:
            itxt = itxt.replace("[LibraryClasses]\n", f"[LibraryClasses]\n  {lib}\n", 1)
    needed_protos = [
        "gEfiSimpleFileSystemProtocolGuid",
        "gEfiBlockIoProtocolGuid",
        "gEfiExtScsiPassThruProtocolGuid",
        "gEdkiiUfsHostControllerProtocolGuid",
        "gEfiUfsDeviceConfigProtocolGuid",
        "gEfiSimpleTextInProtocolGuid",
        "gEfiGraphicsOutputProtocolGuid",
        "gUniXNULoaderProtocolGuid",
    ]
    if "[Protocols]" not in itxt:
        itxt += "\n[Protocols]\n" + "".join(f"  {p}\n" for p in needed_protos)
    else:
        for p in needed_protos:
            if p not in itxt:
                itxt = itxt.replace("[Protocols]\n", f"[Protocols]\n  {p}\n", 1)
    if "gEfiGlobalVariableGuid" not in itxt:
        if "[Guids]\n" in itxt:
            itxt = itxt.replace("[Guids]\n", "[Guids]\n  gEfiGlobalVariableGuid\n", 1)
        else:
            itxt += "\n[Guids]\n  gEfiGlobalVariableGuid\n"
    pbm_inf.write_text(itxt)

    for hdr in ("CaihongBootGuard.h", "BootResetCore.h", "SharkyBootMenuFont.h",
                "SharkyBootMenu.h", "SharkyBootConfig.h", "SharkySlotCore.h"):
        shutil.copy2(UEFI_CAIHONG / "Include" / hdr, pbm_dir / hdr)

    # Deferred hardware-prep protocol headers consumed by CaihongAutoBoot.c.
    # CaihongWindowsPrep.h (Worker B) and CaihongMacOsPrep.h (Worker C) may live in
    # Include/ or next to their DXE driver; sync the first matching copy into pbm_dir.
    header_candidates = [
        ("CaihongWindowsPrep.h", [UEFI_CAIHONG / "Include",
                                  UEFI_CAIHONG / "Drivers/CaihongPcie0Dxe"]),
        ("CaihongMacOsPrep.h", [UEFI_CAIHONG / "Include",
                                UEFI_CAIHONG / "Drivers/CaihongMacOsPrepDxe"]),
    ]
    for hdr, cand_dirs in header_candidates:
        found = None
        for d in cand_dirs:
            cand = d / hdr
            if cand.is_file():
                found = cand
                break
        if found is None:
            raise SystemExit(f"[ERR] Required header {hdr} not found in: {[str(d) for d in cand_dirs]}")
        shutil.copy2(found, pbm_dir / hdr)
        print(f"[OK] Synced {hdr} from {found.parent}")

    # Optional brand header (if present, copy alongside SharkyBootMenu.h).
    brand_hdr = UEFI_CAIHONG / "Include/SharkyBootMenuBrand.h"
    if brand_hdr.is_file():
        shutil.copy2(brand_hdr, pbm_dir / "SharkyBootMenuBrand.h")

    ctxt = pbm_c.read_text().replace("\r\n", "\n")
    helper = "/* CAIHONG_AB_START */\n" + (UEFI_CAIHONG / "Include/CaihongAutoBoot.c").read_text() + "\n/* CAIHONG_AB_END */"
    if "/* CAIHONG_AB_START */" in ctxt:
        ctxt = re.sub(r"/\* CAIHONG_AB_START \*/.*?/\* CAIHONG_AB_END \*/", lambda _: helper, ctxt, flags=re.S)
    else:
        assert "#include <Library/RfsProtectionLib.h>\n" in ctxt, "Missing RfsProtectionLib.h in PlatformBootManager.c"
        ctxt = ctxt.replace(
            "#include <Library/RfsProtectionLib.h>\n",
            "#include <Library/RfsProtectionLib.h>\n" + helper + "\n",
            1,
        )
        assert "  // Init SD Card\n  gBS->SignalEvent (InitEvent);\n  gBS->CloseEvent  (InitEvent);\n\n  return NULL;" in ctxt
        ctxt = ctxt.replace(
            "  // Init SD Card\n  gBS->SignalEvent (InitEvent);\n  gBS->CloseEvent  (InitEvent);\n\n  return NULL;",
            "  // Init SD Card\n  gBS->SignalEvent (InitEvent);\n  gBS->CloseEvent  (InitEvent);\n\n  ShengTryBootFromAllFs ();\n  return NULL;",
            1,
        )
        ctxt = ctxt.replace(
            "VOID\nEFIAPI\nDeviceBootManagerUnableToBoot ()\n{\n  return;\n}",
            "VOID\nEFIAPI\nDeviceBootManagerUnableToBoot ()\n{\n  ShengTryBootFromAllFs ();\n  return;\n}",
            1,
        )
    pbm_c.write_text(ctxt)
    assert pbm_c.read_text().count("ShengTryBootFromAllFs") == 3
    print("[OK] Synced & patched uefi-src cleanly for caihong Windows 11 ARM64")


def make_edk2_env(bin_dir: Path) -> dict:
    env = os.environ.copy()
    basetools_root = UEFI_SRC / "Mu_Basecore/BaseTools"
    basetools_c_bin = basetools_root / "Source/C/bin"
    basetools_wrappers = basetools_root / "BinWrappers/PosixLike"
    venv_bin = REPO_ROOT / ".venv/bin"

    env["PATH"] = ":".join([
        str(bin_dir),
        str(venv_bin),
        str(basetools_c_bin),
        str(basetools_wrappers),
        "/opt/homebrew/bin",
        "/usr/local/bin",
        "/usr/bin",
        "/bin",
    ])
    env["CLANG_BIN"] = str(bin_dir) + "/"
    env["WORKSPACE"] = str(UEFI_SRC)
    env["EDK_TOOLS_PATH"] = str(basetools_root)
    env["BASE_TOOLS_PATH"] = str(basetools_root)
    env["CONF_PATH"] = str(UEFI_SRC / "Conf")
    env["PYTHON_COMMAND"] = str(venv_bin / "python")
    env["PYTHONPATH"] = str(basetools_root / "Source/Python")
    env["PACKAGES_PATH"] = ":".join(str(UEFI_SRC / p) for p in (
        "Platforms/OnePlus",
        "ThirdParty",
        "Common/Mu",
        "Common/Mu_OEM_Sample",
        "Mu_Basecore",
        "Silicon/Qualcomm",
        "Silicon/Silicium",
        "Silicium-ACPI",
        "Silicium-ACPI/Platforms/OnePlus",
        "Silicium-ACPI/Silicon/Qualcomm",
    ))
    return env


def ensure_conf_files():
    conf = UEFI_SRC / "Conf"
    conf.mkdir(parents=True, exist_ok=True)
    tmpl = UEFI_SRC / "Mu_Basecore/BaseTools/Conf"
    for name in ("build_rule", "tools_def", "target"):
        dst = conf / f"{name}.txt"
        if not dst.exists():
            shutil.copy2(tmpl / f"{name}.template", dst)


def build_edk2(env: dict, target: str = "DEBUG", extra_defines=None) -> Path:
    ensure_conf_files()
    cmd = [
        "build",
        "-p", "caihongPkg/caihong.dsc",
        "-a", "AARCH64",
        "-t", "CLANGPDB",
        "-b", target,
        "-n", str(os.cpu_count() or 8),
        "-D", "DEVICE_MODEL=0",
        "-D", "ENABLE_SECUREBOOT=0",
        "-D", f"FD_BASE=0x{FD_BASE:X}",
        "-D", f"FD_SIZE=0x{FD_SIZE:X}",
        "-D", f"FD_BLOCKS=0x{FD_BLOCKS:X}",
        "-D", "MEMORY_PROTECTION=TRUE",
        "-D", "SHIP_MODE=FALSE",
        "-D", "BUILDID_STRING=SharkyWoA-caihong",
    ]
    for d in (extra_defines or []):
        cmd.extend(["-D", d])
    run(cmd, cwd=UEFI_SRC, env=env)
    fd = UEFI_SRC / f"Build/caihongPkg/{target}_CLANGPDB/FV/SILICIUM_UEFI.fd"
    assert fd.is_file(), f"Missing built FD: {fd}"
    return fd


def pack_android_v4(bootshim_bin: Path, fd_path: Path, dtb_path: Path, out_img: Path):
    payload_gz = gzip.compress(bootshim_bin.read_bytes() + fd_path.read_bytes(), compresslevel=9)
    kernel_blob = payload_gz + dtb_path.read_bytes()
    psize = 4096

    def pad(b: bytes) -> bytes:
        rem = len(b) % psize
        return b + (b"\x00" * (psize - rem) if rem else b"")

    # Android Boot Image v4 header (1584 bytes padded to 4096) — required by OPD2404 Android 16 ABL!
    # Encode os_version = 16.0.0, os_patch_level = 2026-08:
    #   os_ver = ((16 << 14) | (0 << 7) | 0) << 11 | (((2026 - 2000) << 4) | 8)
    os_ver = ((16 << 14) << 11) | ((26 << 4) | 8)
    hdr = bytearray(psize)
    struct.pack_into("<8sIIII", hdr, 0, b"ANDROID!", len(kernel_blob), 0, os_ver, 1584)
    struct.pack_into("<I", hdr, 40, 4)  # header_version = 4
    out_bytes = bytes(hdr) + pad(kernel_blob)
    out_img.write_bytes(out_bytes)
    print(f"[OK] Packaged v4 {out_img.name} ({len(out_bytes)} bytes, FD={fd_path.stat().st_size} bytes)")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--diag", action="store_true", help="Enable visible framebuffer serial log overlay for bring-up diagnostics")
    args = ap.parse_args()

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    bin_dir = ensure_clang_bin_dir()
    sync_and_patch_uefi_src(diag=args.diag)
    env = make_edk2_env(bin_dir)

    # Build BootShim
    run([
        "make", "-C", str(UEFI_SRC / "BootShim"),
        "REQUIRES_KERNEL_HEADER=1",
        f"FD_BASE=0x{FD_BASE:X}",
        f"FD_SIZE=0x{FD_SIZE:X}",
    ], env=env)
    bootshim_bin = UEFI_SRC / "BootShim/BootShim.bin"
    assert bootshim_bin.is_file()
    shutil.copy2(bootshim_bin, OUT_DIR / "BootShim.bin")

    # Build standalone single-slot BootShim.Dualboot.bin (Phase 3 OSEP/LUN4 shim)
    dual_dir = UEFI_CAIHONG / "BootShim"
    if (dual_dir / "Makefile").is_file():
        run([
            "make", "-C", str(dual_dir),
            f"FD_BASE=0x{FD_BASE:X}",
            f"FD_SIZE=0x{FD_SIZE:X}",
        ], env=env)
        dual_bin = dual_dir / "BootShim.Dualboot.bin"
        assert dual_bin.is_file(), f"Missing built BootShim.Dualboot.bin: {dual_bin}"
        shutil.copy2(dual_bin, OUT_DIR / "BootShim.Dualboot.bin")
        print(f"[OK] Built BootShim.Dualboot.bin ({dual_bin.stat().st_size} bytes)")
    else:
        print(f"[WARN] {dual_dir}/Makefile not found; skipping BootShim.Dualboot.bin build")

    dtb_path = UEFI_CAIHONG / "Resources/DTBs/caihong.dtb"

    # 1. Build Daily UEFI-caihong.img
    fd_daily = build_edk2(env, target="DEBUG")
    shutil.copy2(fd_daily, OUT_DIR / "SILICIUM_UEFI.fd")
    pack_android_v4(bootshim_bin, fd_daily, dtb_path, OUT_DIR / "UEFI-caihong.img")

    # 2. Build Safe Test UEFI-caihong-test.img (Gunyah WDT + automatic fastboot fallback)
    bg_h1 = UEFI_SRC / "Platforms/OnePlus/caihongPkg/Include/CaihongBootGuard.h"
    bg_h2 = UEFI_SRC / "Silicon/Qualcomm/QcomPkg/Library/PlatformBootManagerLib/CaihongBootGuard.h"
    orig_h1 = bg_h1.read_text()
    try:
        test_hdr = "#define CAIHONG_FASTBOOT_TEST_BUILD 1\n" + orig_h1
        bg_h1.write_text(test_hdr)
        bg_h2.write_text(test_hdr)
        fd_test = build_edk2(env, target="DEBUG")
        shutil.copy2(fd_test, OUT_DIR / "SILICIUM_UEFI_TEST.fd")
        pack_android_v4(bootshim_bin, fd_test, dtb_path, OUT_DIR / "UEFI-caihong-test.img")
    finally:
        bg_h1.write_text(orig_h1)
        bg_h2.write_text(orig_h1)

    print("=== BUILD COMPLETE ===")
    for p in sorted(OUT_DIR.iterdir()):
        print(f"  {p.name:28s} {p.stat().st_size:10d} bytes")


if __name__ == "__main__":
    main()
