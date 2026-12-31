#!/usr/bin/env python3
"""Unit/integration tests for caihong single-slot dualboot BootShim + packer.

Covers:
  1. Building BootShim.Dualboot.bin via make and validating size, ARM64 branch
     encoding, header offsets/magics (_StackBase/_StackSize/_KernelSize),
     SPMI v7 PMK8550 SDAM mailbox instructions, cache maintenance + br x5.
  2. Full patch -> verify -> disassemble _KernelStart target -> unpatch round trip
     against the real device_dump/partitions/boot_a.img and
     uefi/UEFI-caihong/out/SILICIUM_UEFI.fd, comparing SHA-256 byte-for-byte
     with the stock boot_a.img.
  3. Re-patching an already-packed image to upgrade SILICIUM_UEFI.fd.
  4. Consistency with SharkySlotCore.h SharkyClassifyBootImage() (returns
     SharkyBootImgDualboot for the patched image, SharkyBootImgHyperOs for stock).
  5. Error-input protections: corrupted boot header, gzip kernel, oversized
     partition budget, bad shim, bad FD, corrupted image/backup, unpatch on
     non-dualboot image.
"""

from __future__ import annotations

import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
UEFI_DIR = ROOT / "uefi" / "UEFI-caihong"
SHIM_DIR = UEFI_DIR / "BootShim"
SHIM_BIN = SHIM_DIR / "BootShim.Dualboot.bin"
PACKER = UEFI_DIR / "scripts" / "pack_single_slot_boot.py"
STOCK_BOOT = ROOT / "device_dump" / "partitions" / "boot_a.img"
FD_FILE = UEFI_DIR / "out" / "SILICIUM_UEFI.fd"
SHARKY_SLOT_CORE_H = UEFI_DIR / "Include" / "SharkySlotCore.h"

FD_BASE = 0xA7100000
FD_SIZE = 0x00400000
SHIM_MAX_BYTES = 4096
SHIM_HEADER_SIZE = 0x68

MAKE_RESULT = None


def setUpModule():
    global MAKE_RESULT
    # Force a clean rebuild of BootShim.Dualboot.bin from the .S source.
    MAKE_RESULT = subprocess.run(
        ["make", "-C", str(SHIM_DIR), "clean", "all"],
        capture_output=True,
        text=True,
    )
    if MAKE_RESULT.returncode != 0:
        raise AssertionError(
            "make -C BootShim failed:\nSTDOUT:\n%s\nSTDERR:\n%s"
            % (MAKE_RESULT.stdout, MAKE_RESULT.stderr)
        )


def u32(buf: bytes, off: int) -> int:
    return struct.unpack_from("<I", buf, off)[0]


def u64(buf: bytes, off: int) -> int:
    return struct.unpack_from("<Q", buf, off)[0]


def is_arm64_b(insn: int) -> bool:
    return (insn & 0xFC000000) == 0x14000000


def decode_arm64_b(insn: int, pc: int) -> int:
    assert is_arm64_b(insn), f"{insn:#010x} is not an ARM64 B instruction"
    imm26 = insn & 0x03FFFFFF
    if imm26 & 0x02000000:
        imm26 -= 0x04000000
    return pc + imm26 * 4


def encode_arm64_b(pc: int, target: int) -> int:
    assert (target - pc) % 4 == 0
    imm26 = (target - pc) // 4
    return 0x14000000 | (imm26 & 0x03FFFFFF)


def read_slice(path: Path, off: int, length: int) -> bytes:
    with open(path, "rb") as f:
        f.seek(off)
        return f.read(length)


def file_sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def files_equal(a: Path, b: Path) -> bool:
    with open(a, "rb") as fa, open(b, "rb") as fb:
        while True:
            ca = fa.read(1 << 20)
            cb = fb.read(1 << 20)
            if ca != cb:
                return False
            if not ca:
                return True


def run_packer(*args) -> subprocess.CompletedProcess:
    return subprocess.run(
        [sys.executable, str(PACKER), *[str(a) for a in args]],
        capture_output=True,
        text=True,
    )


def find_llvm_tool(name: str):
    candidates = [
        Path("/opt/homebrew/opt/llvm/bin") / name,
        Path("/usr/local/opt/llvm/bin") / name,
    ]
    for c in candidates:
        if c.exists():
            return str(c)
    return shutil.which(name)


def disassemble_words_objdump(words, tmp_dir: Path = None):
    """Disassemble a list of 32-bit ARM64 words with llvm-objdump via .inst.

    Returns the objdump text, or None if llvm clang/objdump are unavailable.
    """
    clang = find_llvm_tool("clang")
    objdump = find_llvm_tool("llvm-objdump")
    if not clang or not objdump:
        return None
    own_tmp = None
    if tmp_dir is None:
        own_tmp = tempfile.TemporaryDirectory(prefix="disasm_check_")
        tmp_dir = Path(own_tmp.name)
    src = tmp_dir / "disasm_check.S"
    obj = tmp_dir / "disasm_check.o"
    lines = [".text", ".globl _start", "_start:"]
    lines += [f".inst 0x{w:08x}" for w in words]
    src.write_text("\n".join(lines) + "\n")
    try:
        cc = subprocess.run(
            [clang, "--target=aarch64-none-elf", "-c", "-o", str(obj), str(src)],
            capture_output=True,
            text=True,
        )
        if cc.returncode != 0:
            return None
        od = subprocess.run([objdump, "-d", str(obj)], capture_output=True, text=True)
        if od.returncode != 0:
            return None
        return od.stdout
    finally:
        if own_tmp is not None:
            own_tmp.cleanup()


class TestBootShimAssembly(unittest.TestCase):
    def setUp(self):
        self.assertTrue(MAKE_RESULT is not None and MAKE_RESULT.returncode == 0)
        self.assertTrue(SHIM_BIN.exists())
        self.shim = SHIM_BIN.read_bytes()

    def test_bootshim_size_within_4k_budget(self):
        self.assertGreaterEqual(len(self.shim), SHIM_HEADER_SIZE)
        self.assertLessEqual(len(self.shim), SHIM_MAX_BYTES)
        self.assertEqual(len(self.shim) % 4, 0)
        self.assertIn("bytes", MAKE_RESULT.stdout)
        self.assertIn("OK", MAKE_RESULT.stdout)

    def test_header_layout_matches_sharky_slot_core(self):
        s = self.shim
        # +0x00 code0 is B to _Start (+0x68); +0x04 placeholder B for _KernelStart.
        code0 = u32(s, 0x00)
        self.assertTrue(is_arm64_b(code0))
        self.assertEqual(decode_arm64_b(code0, 0), 0x68)
        self.assertEqual(code0, encode_arm64_b(0, 0x68))
        code1 = u32(s, 0x04)
        self.assertTrue(is_arm64_b(code1))

        # +0x08 text_offset, +0x10 image_size placeholder, +0x18 flags.
        self.assertEqual(u64(s, 0x08), 0)
        self.assertEqual(u64(s, 0x10), 0x0BADFACE)
        self.assertEqual(u64(s, 0x18), 0xA)

        # +0x20 _StackBase, +0x28 _StackSize, +0x30 _KernelSize placeholder.
        self.assertEqual(u64(s, 0x20), FD_BASE)
        self.assertEqual(u64(s, 0x28), FD_SIZE)
        self.assertEqual(u64(s, 0x30), 0xDEADBEEF)

        # +0x38 ARM\x64, +0x3C res5=0, +0x40 EDK2-MSM, +0x60 SHKYDB01.
        self.assertEqual(s[0x38:0x3C], b"ARM\x64")
        self.assertEqual(u32(s, 0x3C), 0)
        self.assertEqual(s[0x40:0x48], b"EDK2-MSM")
        self.assertEqual(s[0x48:0x50], b"\x00" * 8)  # orig_image_size placeholder
        self.assertEqual(s[0x50:0x58], b"\x00" * 8)  # orig_code0_code1 placeholder
        self.assertEqual(s[0x58:0x60], b"\x00" * 8)  # orig raw ksize|res5 placeholder
        self.assertEqual(s[0x60:0x68], b"SHKYDB01")

        # SharkyKernelPageIsDualboot() compatibility check at page +0 / +0x38 / +0x40.
        self.assertEqual(s[0x38:0x3C], b"ARM\x64")
        self.assertEqual(s[0x40:0x48], b"EDK2-MSM")

    def test_arm64_code_encoding_spmi_cache_and_branch(self):
        s = self.shim
        code = s[SHIM_HEADER_SIZE:]
        words = [struct.unpack_from("<I", code, i)[0] for i in range(0, len(code) - 3, 4)]

        # Literal magic "SHKY" (0x594B4853 LE) is present in the code section.
        self.assertIn(struct.pack("<I", 0x594B4853), code)

        # Key SPMI Arbiter v7 / PMK8550 SDAM2 instructions (verified by llvm-objdump):
        #   movz x4, #0x0C40, lsl #16   (core = 0x0C400000)
        #   movz x5, #0x0C44, lsl #16   (obsrvr = 0x0C440000)
        #   movk x11, #0x0C42, lsl #16  (cnfg = 0x0C42D000)
        #   movz x5, #0x0C50, lsl #16   (chnls = 0x0C500000)
        #   mov  w9, #0x085             (PPID = 0x085)
        #   movz w6, #0x0703; movk w6, #0x0800, lsl #16  (EXT_READL, byte 0x70, 4 bytes)
        #   dc cvac, x8 ; dsb sy ; ic iallu ; isb ; br x5
        expected_words = {
            0xD2A18804: "movz x4, #0x0C40, lsl #16",
            0xD2A18885: "movz x5, #0x0C44, lsl #16",
            0xF2A1884B: "movk x11, #0x0C42, lsl #16",
            0xD2A18A05: "movz x5, #0x0C50, lsl #16",
            0x528010A9: "mov w9, #0x085",
            0x5280E066: "movz w6, #0x0703",
            0x72A10006: "movk w6, #0x0800, lsl #16",
            0xD50B7A28: "dc cvac, x8",
            0xD508751F: "ic iallu",
            0xD5033F9F: "dsb sy",
            0xD5033FDF: "isb",
            0xD61F00A0: "br x5",
        }
        for word, desc in expected_words.items():
            self.assertIn(word, words, f"missing ARM64 instruction: {desc} ({word:#010x})")

        # Cache clean loop must iterate over the whole [FD_BASE, FD_BASE+FD_SIZE) range
        # using CTR_EL0 cache line size: mrs x9, ctr_el0 / ubfx x9,x9,#16,#4 / lsl #4.
        self.assertIn(0xD53B0029, words)  # mrs x9, CTR_EL0
        self.assertIn(0xD3504D29, words)  # ubfx x9, x9, #16, #4

        # Verify actual disassembly of the SPMI/cache code with llvm-objdump if present.
        dis = disassemble_words_objdump(words)
        if dis is not None:
            self.assertRegex(dis, r"mov\s+x4, #0xc400000")
            self.assertRegex(dis, r"mov\s+x5, #0xc440000")
            self.assertRegex(dis, r"movk\s+x11, #0xc42, lsl #16")
            self.assertRegex(dis, r"mov\s+x5, #0xc500000")
            self.assertRegex(dis, r"dc\s+cvac, x8")
            self.assertRegex(dis, r"ic\s+iallu")
            self.assertRegex(dis, r"br\s+x5")


class TestPackSingleSlotBoot(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.assertTrueShimBuilt()
        cls.tmp_obj = tempfile.TemporaryDirectory(prefix="caihong_dualboot_test_")
        cls.tmp = Path(cls.tmp_obj.name)
        cls.patched = cls.tmp / "boot_a_tripleboot.img"
        cls.patch_result = run_packer(
            "patch",
            "--stock-boot", STOCK_BOOT,
            "--shim", SHIM_BIN,
            "--fd", FD_FILE,
            "--out", cls.patched,
        )
        if cls.patch_result.returncode != 0:
            raise AssertionError(
                "initial patch failed:\nSTDOUT:\n%s\nSTDERR:\n%s"
                % (cls.patch_result.stdout, cls.patch_result.stderr)
            )
        cls.stock_sha = file_sha256(STOCK_BOOT)

    @classmethod
    def tearDownClass(cls):
        cls.tmp_obj.cleanup()

    @staticmethod
    def assertTrueShimBuilt():
        if not SHIM_BIN.exists():
            raise AssertionError("BootShim.Dualboot.bin missing; make failed")

    def test_patch_verify_and_header_fields(self):
        self.assertIn("output sha256", self.patch_result.stdout)
        self.assertIn("+0x1c1aeb8", self.patch_result.stdout)

        stock_hdr = read_slice(STOCK_BOOT, 0, 4096)
        patched_hdr = read_slice(self.patched, 0, 4096)
        self.assertEqual(patched_hdr[:8], b"ANDROID!")
        self.assertEqual(u32(patched_hdr, 40), 4)
        self.assertEqual(u32(patched_hdr, 20), 1584)
        self.assertEqual(u32(patched_hdr, 12), 0)  # ramdisk_size
        self.assertEqual(u32(stock_hdr, 8), 35699200)
        self.assertEqual(u32(patched_hdr, 8), 0x260C000)  # 0x220c000 + 0x400000

        # Verify command with and without --fd.
        v1 = run_packer("verify", "--boot", self.patched, "--fd", FD_FILE)
        self.assertEqual(v1.returncode, 0, v1.stderr)
        self.assertIn("PASS", v1.stdout)
        v2 = run_packer("verify", "--boot", self.patched)
        self.assertEqual(v2.returncode, 0, v2.stderr)
        self.assertIn("PASS", v2.stdout)

        # Read patched BootShim header page (first 4096 bytes of kernel payload).
        kpage = read_slice(self.patched, 0x1000, 0x1000)
        stock_kpage = read_slice(STOCK_BOOT, 0x1000, 0x1000)
        self.assertEqual(kpage[0x38:0x3C], b"ARM\x64")
        self.assertEqual(kpage[0x40:0x48], b"EDK2-MSM")
        self.assertEqual(kpage[0x60:0x68], b"SHKYDB01")
        self.assertEqual(u64(kpage, 0x20), FD_BASE)
        self.assertEqual(u64(kpage, 0x28), FD_SIZE)
        self.assertEqual(u64(kpage, 0x30), 0x220C000)
        self.assertEqual(u64(kpage, 0x10), 0x2800000)
        self.assertEqual(u64(kpage, 0x08), 0)
        self.assertEqual(u64(kpage, 0x18), 0xA)
        self.assertEqual(u32(kpage, 0x3C), 0)

        # Lossless metadata fields saved in header.
        self.assertEqual(u64(kpage, 0x48), 0x023C0000)  # orig_image_size
        self.assertEqual(u64(kpage, 0x50), (0x14706BAD << 32) | 0xFA405A4D)
        self.assertEqual(u64(kpage, 0x58), (0x40 << 32) | 35699200)
        self.assertEqual(u32(kpage, 0x00), 0x1400001A)  # b +0x68 (_Start)

        # _KernelStart must be exact original stock code1 branch (b +0x1c1aeb8).
        self.assertEqual(u32(stock_kpage, 0x04), 0x14706BAD)
        self.assertEqual(u32(kpage, 0x04), 0x14706BAD)
        target = decode_arm64_b(u32(kpage, 0x04), 4)
        self.assertEqual(target, 0x1C1AEB8)
        self.assertEqual(target, decode_arm64_b(u32(stock_kpage, 0x04), 4))

        # Disassemble the patched code0/code1 words and assert branch target text.
        dis = disassemble_words_objdump(
            [u32(kpage, 0x00), u32(kpage, 0x04)], self.tmp
        )
        if dis is not None:
            self.assertRegex(dis, r"\bb\s+0x68\b")
            self.assertRegex(dis, r"\bb\s+0x1c1aeb8\b")
        else:
            # Pure-Python fallback is already asserted above.
            self.assertEqual(target, 0x1C1AEB8)

        # SILICIUM_UEFI.fd must sit exactly at boot kernel payload + _KernelSize.
        fd_region = read_slice(self.patched, 0x1000 + 0x220C000, FD_SIZE)
        self.assertEqual(hashlib.sha256(fd_region).hexdigest(),
                         file_sha256(FD_FILE))

        # Real stock kernel code (e.g., +0x10000 and entry +0x1c1aeb8) untouched.
        for off in (0x10000, 0x1C1AEB8, 0x2000000):
            self.assertEqual(
                read_slice(self.patched, 0x1000 + off, 64),
                read_slice(STOCK_BOOT, 0x1000 + off, 64),
                f"stock kernel bytes changed at +{off:#x}",
            )
        # Overwritten shim bytes after PE header are still stock NOP sled originally.
        self.assertEqual(stock_kpage[0x148:0x200], bytes.fromhex("1f2003d5") * (0xB8 // 4))

        # Backup block magic present right after the merged kernel payload.
        backup = read_slice(self.patched, 0x1000 + 0x260C000, 104)
        self.assertEqual(backup[:8], b"SHKYBAK1")

        # Relocated AVBf footer + AVB0 metadata must cover the full merged payload
        # (0x260D000 = kernel + 4 MiB FD) so Qualcomm ABL chained AVB2 loads FD intact.
        avbf = read_slice(self.patched, self.patched.stat().st_size - 64, 64)
        fmag, fmaj, fmin, f_orig_sz, f_vb_off, f_vb_sz = struct.unpack_from(">4sIIQQQ", avbf, 0)
        self.assertEqual(fmag, b"AVBf")
        self.assertEqual((fmaj, fmin), (1, 0))
        self.assertEqual(f_orig_sz, 0x260D000)
        self.assertEqual(f_vb_off, 0xBFFF000)
        self.assertEqual(f_vb_sz, 0x9C0)
        self.assertEqual(read_slice(self.patched, f_vb_off, 4), b"AVB0")

    def test_unpatch_restores_stock_sha256_byte_exact(self):
        restored = self.tmp / "restored_boot_a.img"
        try:
            res = run_packer("unpatch", "--boot", self.patched, "--out", restored)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("PASS", res.stdout)
            self.assertEqual(restored.stat().st_size, STOCK_BOOT.stat().st_size)
            self.assertEqual(file_sha256(restored), self.stock_sha)
            self.assertTrue(files_equal(restored, STOCK_BOOT))
        finally:
            restored.unlink(missing_ok=True)

    def test_repatch_upgrade_fd_and_idempotent(self):
        # Prepare a distinct 4 MiB FD (flip one byte) for upgrade testing.
        fd_data = bytearray(FD_FILE.read_bytes())
        fd_data[0x2000] ^= 0x5A
        fd2 = self.tmp / "SILICIUM_UEFI_v2.fd"
        fd2.write_bytes(fd_data)
        patched2 = self.tmp / "boot_a_tripleboot_v2.img"
        restored2 = self.tmp / "restored_boot_a_v2.img"
        try:
            res = run_packer(
                "patch",
                "--stock-boot", self.patched,
                "--shim", SHIM_BIN,
                "--fd", fd2,
                "--out", patched2,
            )
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("already a single-slot dualboot image", res.stdout)
            self.assertIn("SHA-256 verified", res.stdout)

            v2 = run_packer("verify", "--boot", patched2, "--fd", fd2)
            self.assertEqual(v2.returncode, 0, v2.stderr)
            self.assertIn("PASS", v2.stdout)

            # Old FD must NOT verify against upgraded image.
            vold = run_packer("verify", "--boot", patched2, "--fd", FD_FILE)
            self.assertNotEqual(vold.returncode, 0)
            self.assertIn("does not match --fd", vold.stderr)

            # FD region updated with new FD bytes.
            fd_at = read_slice(patched2, 0x220D000 + 0x2000, 1)
            self.assertEqual(fd_at, bytes([fd_data[0x2000]]))
            # Header metadata survives upgrade unchanged (orig_sha256 restores stock).
            kpage = read_slice(patched2, 0x1000, 0x68)
            self.assertEqual(u64(kpage, 0x30), 0x220C000)
            self.assertEqual(u64(kpage, 0x58), (0x40 << 32) | 35699200)

            u2 = run_packer("unpatch", "--boot", patched2, "--out", restored2)
            self.assertEqual(u2.returncode, 0, u2.stderr)
            self.assertEqual(file_sha256(restored2), self.stock_sha)
            self.assertTrue(files_equal(restored2, STOCK_BOOT))

            # Re-patching with the same original FD must be deterministic.
            patched_same = self.tmp / "boot_a_tripleboot_same.img"
            try:
                rs = run_packer(
                    "patch",
                    "--stock-boot", self.patched,
                    "--shim", SHIM_BIN,
                    "--fd", FD_FILE,
                    "--out", patched_same,
                )
                self.assertEqual(rs.returncode, 0, rs.stderr)
                self.assertEqual(file_sha256(patched_same), file_sha256(self.patched))
            finally:
                patched_same.unlink(missing_ok=True)
        finally:
            fd2.unlink(missing_ok=True)
            patched2.unlink(missing_ok=True)
            restored2.unlink(missing_ok=True)

    def test_sharky_classify_boot_image_consistency(self):
        compiler = shutil.which("clang") or shutil.which("cc")
        if not compiler:
            self.skipTest("no host C compiler available for SharkySlotCore.h test")
        c_src = self.tmp / "classify_check.c"
        exe = self.tmp / "classify_check"
        c_src.write_text(
            "#include <stdio.h>\n"
            "#include <stdint.h>\n"
            '#include "SharkySlotCore.h"\n'
            "int main(int argc, char **argv) {\n"
            "  FILE *f = fopen(argv[1], \"rb\");\n"
            "  if (!f) return 2;\n"
            "  sharky_u8 p0[4096], p1[4096];\n"
            "  if (fread(p0, 1, 4096, f) != 4096) return 3;\n"
            "  if (fread(p1, 1, 4096, f) != 4096) return 4;\n"
            "  fclose(f);\n"
            "  SHARKY_BOOTIMG_KIND k = SharkyClassifyBootImage(p0, p1);\n"
            "  printf(\"%d %u %u\\n\", (int)k, SharkyKernelPageIsDualboot(p1), "
            "SharkyReadLe32(p0 + 8));\n"
            "  return 0;\n"
            "}\n"
        )
        cc = subprocess.run(
            [compiler, "-I", str(UEFI_DIR / "Include"), "-o", str(exe), str(c_src)],
            capture_output=True,
            text=True,
        )
        if cc.returncode != 0:
            self.skipTest(f"host compile of SharkySlotCore.h failed: {cc.stderr}")
        try:
            r_patched = subprocess.run([str(exe), str(self.patched)],
                                       capture_output=True, text=True)
            self.assertEqual(r_patched.returncode, 0)
            kind, is_db, ksize = [int(x) for x in r_patched.stdout.split()]
            self.assertEqual(kind, 3)  # SharkyBootImgDualboot
            self.assertEqual(is_db, 1)
            self.assertEqual(ksize, 0x260C000)

            r_stock = subprocess.run([str(exe), str(STOCK_BOOT)],
                                     capture_output=True, text=True)
            self.assertEqual(r_stock.returncode, 0)
            kind_s, is_db_s, ksize_s = [int(x) for x in r_stock.stdout.split()]
            self.assertEqual(kind_s, 2)  # SharkyBootImgHyperOs
            self.assertEqual(is_db_s, 0)
            self.assertEqual(ksize_s, 35699200)
        finally:
            exe.unlink(missing_ok=True)

    # ------------------------------------------------------------------
    # Error-input protection tests
    # ------------------------------------------------------------------

    def test_rejects_corrupted_boot_headers(self):
        # Bad magic.
        bad_magic = self.tmp / "bad_magic.img"
        bad_magic.write_bytes(b"\x00" * 4096)
        r = run_packer("patch", "--stock-boot", bad_magic, "--shim", SHIM_BIN,
                       "--fd", FD_FILE, "--out", self.tmp / "o1.img")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("invalid Android boot magic", r.stderr)

        # Unsupported header version.
        v3 = bytearray(4096)
        v3[:8] = b"ANDROID!"
        struct.pack_into("<I", v3, 40, 3)
        struct.pack_into("<I", v3, 8, 0x1000)
        struct.pack_into("<I", v3, 20, 1584)
        bad_ver = self.tmp / "bad_ver.img"
        bad_ver.write_bytes(v3)
        r = run_packer("patch", "--stock-boot", bad_ver, "--shim", SHIM_BIN,
                       "--fd", FD_FILE, "--out", self.tmp / "o2.img")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("boot header version 3", r.stderr)

        # Non-zero ramdisk_size.
        v4 = bytearray(4096)
        v4[:8] = b"ANDROID!"
        struct.pack_into("<I", v4, 40, 4)
        struct.pack_into("<I", v4, 8, 0x1000)
        struct.pack_into("<I", v4, 12, 0x2000)
        struct.pack_into("<I", v4, 20, 1584)
        bad_rd = self.tmp / "bad_ramdisk.img"
        bad_rd.write_bytes(v4)
        r = run_packer("patch", "--stock-boot", bad_rd, "--shim", SHIM_BIN,
                       "--fd", FD_FILE, "--out", self.tmp / "o3.img")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("ramdisk_size", r.stderr)
        for p in (bad_magic, bad_ver, bad_rd, self.tmp / "o1.img",
                  self.tmp / "o2.img", self.tmp / "o3.img"):
            p.unlink(missing_ok=True)

    def test_rejects_gzip_compressed_kernel_clearly(self):
        stock_page0 = read_slice(STOCK_BOOT, 0, 4096)
        gz = self.tmp / "gzip_boot.img"
        with open(gz, "wb") as f:
            f.write(stock_page0)
            f.seek(0x1000)
            f.write(b"\x1f\x8b\x08\x00")
            f.truncate(0x1000 + 35699200)
        try:
            r = run_packer("patch", "--stock-boot", gz, "--shim", SHIM_BIN,
                           "--fd", FD_FILE, "--out", self.tmp / "gz_out.img")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("gzip", r.stderr.lower())
            self.assertIn("uncompressed", r.stderr.lower())
        finally:
            gz.unlink(missing_ok=True)
            (self.tmp / "gz_out.img").unlink(missing_ok=True)

    def test_rejects_oversized_partition_budget(self):
        # Sparse truncated stock boot image (header + first 0x3000 bytes of kernel)
        # so the only failing constraint is the partition capacity check.
        sparse = self.tmp / "sparse_boot.img"
        with open(sparse, "wb") as f:
            f.write(read_slice(STOCK_BOOT, 0, 0x3000))
            f.truncate(0x1000 + 35699200)
        try:
            r = run_packer(
                "patch",
                "--stock-boot", sparse,
                "--shim", SHIM_BIN,
                "--fd", FD_FILE,
                "--out", self.tmp / "over_out.img",
                "--max-partition-bytes", hex(0x2400000),
            )
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("exceeds", r.stderr)
            self.assertFalse((self.tmp / "over_out.img").exists())
        finally:
            sparse.unlink(missing_ok=True)

    def test_rejects_bad_shim_and_bad_fd(self):
        # 1) Wrong FD size.
        small_fd = self.tmp / "small.fd"
        small_fd.write_bytes(b"\x00" * 1024)
        r = run_packer("patch", "--stock-boot", STOCK_BOOT, "--shim", SHIM_BIN,
                       "--fd", small_fd, "--out", self.tmp / "x.img")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("FD size mismatch", r.stderr)

        # 2) Shim with corrupted EDK2-MSM magic.
        shim = bytearray(SHIM_BIN.read_bytes())
        shim[0x40:0x48] = b"BAD-MSM!"
        bad_shim = self.tmp / "bad_shim.bin"
        bad_shim.write_bytes(shim)
        r = run_packer("patch", "--stock-boot", STOCK_BOOT, "--shim", bad_shim,
                       "--fd", FD_FILE, "--out", self.tmp / "x.img")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("EDK2-MSM", r.stderr)

        # 3) Oversized shim (> 4096 bytes).
        big_shim = self.tmp / "big_shim.bin"
        big_shim.write_bytes(b"\x00" * 4097)
        r = run_packer("patch", "--stock-boot", STOCK_BOOT, "--shim", big_shim,
                       "--fd", FD_FILE, "--out", self.tmp / "x.img")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("too large", r.stderr)
        self.assertFalse((self.tmp / "x.img").exists())
        for p in (small_fd, bad_shim, big_shim):
            p.unlink(missing_ok=True)

    def test_verify_and_unpatch_reject_invalid_or_corrupt_images(self):
        # Verify stock (unpatched) fails at EDK2-MSM signature check.
        r = run_packer("verify", "--boot", STOCK_BOOT)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("EDK2-MSM", r.stderr)

        # Unpatch on stock fails clearly.
        out = self.tmp / "should_not_exist.img"
        r = run_packer("unpatch", "--boot", STOCK_BOOT, "--out", out)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("does not contain a BootShim.Dualboot header", r.stderr)
        self.assertFalse(out.exists())

        # Corrupted shim magic in a copy of the patched image.
        corrupt = self.tmp / "corrupt_shim.img"
        shutil.copyfile(self.patched, corrupt)
        try:
            with open(corrupt, "r+b") as f:
                f.seek(0x1000 + 0x40)
                f.write(b"XXXX")
            r = run_packer("verify", "--boot", corrupt)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("EDK2-MSM", r.stderr)
        finally:
            corrupt.unlink(missing_ok=True)

        # Corrupted backup block body -> verify & unpatch both reject.
        corrupt2 = self.tmp / "corrupt_backup.img"
        shutil.copyfile(self.patched, corrupt2)
        try:
            with open(corrupt2, "r+b") as f:
                f.seek(0x260D000 + 104 + 16)  # backup body data
                f.write(b"\xff")
            rv = run_packer("verify", "--boot", corrupt2)
            self.assertNotEqual(rv.returncode, 0)
            self.assertIn("backup", rv.stderr.lower())
            ru = run_packer("unpatch", "--boot", corrupt2, "--out", out)
            self.assertNotEqual(ru.returncode, 0)
            self.assertIn("backup", ru.stderr.lower())
            self.assertFalse(out.exists())
        finally:
            corrupt2.unlink(missing_ok=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
