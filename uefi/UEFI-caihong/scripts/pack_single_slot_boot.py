#!/usr/bin/env python3
"""Lossless single-slot multi-OS Android Boot Image v4 packer for OnePlus Pad Pro
(caihong / OPD2404 / Qualcomm SM8650).

Purpose
-------
Turns a stock Android Boot v4 ``boot_a.img`` (uncompressed ARM64 Linux Image +
BootShim.Dualboot.S + SILICIUM_UEFI.fd) into a single-slot multi-OS boot image:

    boot page 0 (4096 B): Android Boot v4 header, only kernel_size is updated
    kernel payload @ +0x1000:
        +0x0000                  patched BootShim.Dualboot header/code
                                 (IN-PLACE over Linux Image header + PE/EFI stub
                                 header + NOP sled; real stock .text untouched)
        +ksize_aligned (4 KiB)   SILICIUM_UEFI.fd (4 MiB) -> copied to 0xA7100000
    backup block @ align_up(0x1000 + new_kernel_size, 4096):
        original boot page 0, original kernel prefix, original 4 MiB bytes that
        were replaced by the FD, plus original-file SHA-256.

The backup block lives in unused zero space of the 192 MiB partition and is
self-contained: ``unpatch`` restores the original partition byte-for-byte
(SHA-256 verified).  ``patch`` can also be run on an already-patched image to
upgrade SILICIUM_UEFI.fd: it first restores the original stock bytes in memory
and then applies a fresh lossless patch.

Hardware constants (OPD2404 live.dts / device_dump verification):
    FD_BASE = 0xA7100000, FD_SIZE = 0x00400000 (4 MiB)
    Stock boot_a.img: Boot v4, header_size=1584, kernel_size=0x220ba00,
    uncompressed ARM64 Image (code0=0xfa405a4d "MZ", code1=0x14706bad -> b +0x1c1aeb4
    from +0x04 => entry +0x1c1aeb8; PE/EFI stub header at +0x40..+0x147; NOP sled
    +0x148..+0xffff; real .text from +0x10000), ramdisk_size=0.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple

BOOT_IMAGE_MAGIC = b"ANDROID!"
BOOT_HEADER_PAGE_SIZE = 4096
BOOT_HEADER_MIN_SIZE = 1580
BOOT_HEADER_V4_SIZE = 1584
BOOT_HEADER_VERSION_V4 = 4
DEFAULT_MAX_PARTITION_BYTES = 192 * 1024 * 1024  # 201326592 B

FD_BASE = 0xA7100000
FD_SIZE = 0x00400000  # 4 MiB

SHIM_HEADER_SIZE = 0x68
SHIM_MAX_BYTES = 4096
ARM64_IMAGE_MAGIC = b"ARM\x64"
EDK2_MSM_MAGIC = b"EDK2-MSM"
SHKYDB01_MAGIC = b"SHKYDB01"

BACKUP_MAGIC = b"SHKYBAK1"
BACKUP_VERSION = 1
# magic(8) version(4) n_entries(4) orig_file_size(8) backup_offset(8)
# backup_total_size(8) orig_sha256(32) body_sha256(32)
BACKUP_HEADER_FMT = "<8sIIQQQ32s32s"
BACKUP_HEADER_SIZE = struct.calcsize(BACKUP_HEADER_FMT)  # 104
ENTRY_HEADER_FMT = "<QQ"
ENTRY_HEADER_SIZE = struct.calcsize(ENTRY_HEADER_FMT)  # 16
KERNEL_PAGE_SIZE = 4096
NOP_WORD = 0xD503201F


class PackError(Exception):
    """Fatal packing/verification/unpacking error."""


# ---------------------------------------------------------------------------
# Little-endian / alignment / ARM64 branch helpers
# ---------------------------------------------------------------------------

def _u32(buf: bytes, off: int) -> int:
    return struct.unpack_from("<I", buf, off)[0]


def _u64(buf: bytes, off: int) -> int:
    return struct.unpack_from("<Q", buf, off)[0]


def _w32(buf: bytearray, off: int, value: int) -> None:
    struct.pack_into("<I", buf, off, value & 0xFFFFFFFF)


def _w64(buf: bytearray, off: int, value: int) -> None:
    struct.pack_into("<Q", buf, off, value & 0xFFFFFFFFFFFFFFFF)


def align_up(value: int, alignment: int) -> int:
    if alignment <= 0 or (alignment & (alignment - 1)) != 0:
        raise ValueError("alignment must be a power of two")
    return (value + alignment - 1) // alignment * alignment


def align_up_2m(value: int) -> int:
    return align_up(value, 2 * 1024 * 1024)


def is_arm64_branch(insn: int) -> bool:
    """True for ARM64 unconditional B (opc 000101, imm26)."""
    return (insn & 0xFC000000) == 0x14000000


def decode_arm64_b(insn: int, pc: int) -> int:
    if not is_arm64_branch(insn):
        raise PackError(f"instruction {insn:#010x} at {pc:#x} is not an ARM64 B branch")
    imm26 = insn & 0x03FFFFFF
    if imm26 & 0x02000000:
        imm26 -= 0x04000000
    return pc + imm26 * 4


def encode_arm64_b(pc: int, target: int) -> int:
    delta = target - pc
    if delta % 4 != 0:
        raise PackError(f"branch target {target:#x} from {pc:#x} is not 4-byte aligned")
    imm26 = delta // 4
    if not (-(1 << 25) <= imm26 < (1 << 25)):
        raise PackError(f"branch target {target:#x} from {pc:#x} out of ARM64 B range (+/-128 MiB)")
    return 0x14000000 | (imm26 & 0x03FFFFFF)


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


# ---------------------------------------------------------------------------
# Stock boot image / kernel analysis
# ---------------------------------------------------------------------------

def parse_boot_v4_header(data: bytes, max_partition_bytes: int) -> Dict[str, int]:
    if len(data) < BOOT_HEADER_PAGE_SIZE:
        raise PackError(f"boot image too small ({len(data)} bytes < {BOOT_HEADER_PAGE_SIZE})")
    if data[:8] != BOOT_IMAGE_MAGIC:
        raise PackError(
            f"invalid Android boot magic {data[:8]!r} (expected {BOOT_IMAGE_MAGIC!r})"
        )
    kernel_size = _u32(data, 8)
    ramdisk_size = _u32(data, 12)
    os_version = _u32(data, 16)
    header_size = _u32(data, 20)
    header_version = _u32(data, 40)

    if header_version != BOOT_HEADER_VERSION_V4:
        raise PackError(
            f"unsupported boot header version {header_version} (requires Boot Image v4)"
        )
    if not (BOOT_HEADER_MIN_SIZE <= header_size <= BOOT_HEADER_PAGE_SIZE):
        raise PackError(f"invalid boot header_size {header_size} (expected 1584 for v4)")
    if kernel_size == 0:
        raise PackError("boot image kernel_size is 0")
    if ramdisk_size != 0:
        raise PackError(
            f"boot image has ramdisk_size={ramdisk_size}; single-slot packer requires "
            "ramdisk_size=0 (stock OPD2404 boot_a layout) so the kernel payload can grow in place"
        )
    if len(data) > max_partition_bytes:
        raise PackError(
            f"boot image length {len(data):#x} exceeds max partition bytes {max_partition_bytes:#x}"
        )
    return {
        "kernel_size": kernel_size,
        "ramdisk_size": ramdisk_size,
        "os_version": os_version,
        "header_size": header_size,
        "header_version": header_version,
    }


def analyze_stock_kernel(kernel: bytes, orig_ksize: int) -> Dict[str, object]:
    if len(kernel) < max(SHIM_HEADER_SIZE, 0x100):
        raise PackError(f"stock kernel payload too small ({len(kernel)} bytes)")
    if kernel[:2] == b"\x1f\x8b":
        raise PackError(
            "gzip-compressed kernel detected; pack_single_slot_boot.py requires an "
            "uncompressed ARM64 Linux Image (decompress the kernel image first)"
        )
    if len(kernel) < 0x40 or kernel[0x38:0x3C] != ARM64_IMAGE_MAGIC:
        raise PackError(
            "kernel payload is not an uncompressed ARM64 Linux Image: missing "
            "'ARM\\x64' magic at +0x38 (compressed kernels are not supported in-place)"
        )

    code0 = _u32(kernel, 0x00)
    code1 = _u32(kernel, 0x04)
    text_offset = _u64(kernel, 0x08)
    image_size = _u64(kernel, 0x10)
    flags = _u64(kernel, 0x18)
    res5 = _u32(kernel, 0x3C)

    if text_offset != 0:
        raise PackError(
            f"unsupported ARM64 Image text_offset={text_offset:#x} (OPD2404 stock is 0)"
        )
    if image_size == 0:
        raise PackError("invalid ARM64 Image image_size=0")

    if is_arm64_branch(code0):
        entry = decode_arm64_b(code0, 0)
        entry_source = "code0"
    elif is_arm64_branch(code1):
        if (code0 & 0xFFFF) != 0x5A4D:  # 'MZ' little-endian (EFI stub add x13,x18,#0x16)
            raise PackError(
                f"unexpected ARM64 Image code0={code0:#010x} "
                "(expected 'MZ' EFI-stub instruction or B branch)"
            )
        entry = decode_arm64_b(code1, 4)
        entry_source = "code1"
    else:
        raise PackError(
            f"stock kernel has neither code0 ({code0:#010x}) nor code1 ({code1:#010x}) "
            "ARM64 B branch instruction"
        )

    if entry % 4 != 0 or entry < SHIM_MAX_BYTES or entry >= orig_ksize:
        raise PackError(
            f"decoded stock kernel entry {entry:#x} (from {entry_source}) is outside "
            f"the safe kernel code range [{SHIM_MAX_BYTES:#x}, {orig_ksize:#x})"
        )

    # Locate the end of the PE/EFI stub header (stock OPD2404: +0x40..+0x147).
    pe_header_end: Optional[int] = None
    pe_stub = False
    if res5 != 0 and res5 + 24 <= len(kernel) and kernel[res5:res5 + 4] == b"PE\x00\x00":
        pe_stub = True
        _machine, nsec, _ts, _pst, _nsym, optsz, _chars = struct.unpack_from(
            "<HHIIIHH", kernel, res5 + 4
        )
        cand = res5 + 24 + optsz + nsec * 40
        if nsec <= 32 and optsz <= 0x1000 and res5 < cand <= len(kernel):
            pe_header_end = cand

    return {
        "code0": code0,
        "code1": code1,
        "text_offset": text_offset,
        "image_size": image_size,
        "flags": flags,
        "res5": res5,
        "entry": entry,
        "entry_source": entry_source,
        "pe_stub": pe_stub,
        "pe_header_end": pe_header_end,
    }


def analyze_shim(shim: bytes) -> Dict[str, int]:
    if len(shim) < SHIM_HEADER_SIZE:
        raise PackError(f"BootShim binary too small ({len(shim)} bytes < {SHIM_HEADER_SIZE})")
    if len(shim) > SHIM_MAX_BYTES:
        raise PackError(
            f"BootShim binary too large ({len(shim)} bytes > {SHIM_MAX_BYTES} bytes ARM64 Image header budget)"
        )
    if len(shim) % 4 != 0:
        raise PackError(f"BootShim binary length {len(shim)} is not 4-byte aligned")
    if shim[0x38:0x3C] != ARM64_IMAGE_MAGIC:
        raise PackError("BootShim missing 'ARM\\x64' magic at +0x38")
    if shim[0x40:0x48] != EDK2_MSM_MAGIC:
        raise PackError("BootShim missing 'EDK2-MSM' magic at +0x40")
    if shim[0x60:0x68] != SHKYDB01_MAGIC:
        raise PackError("BootShim missing 'SHKYDB01' magic at +0x60")

    code0 = _u32(shim, 0)
    if not is_arm64_branch(code0):
        raise PackError(f"BootShim code0 at +0x00 is not an ARM64 B branch: {code0:#010x}")
    start_target = decode_arm64_b(code0, 0)
    if not (SHIM_HEADER_SIZE <= start_target < len(shim)):
        raise PackError(
            f"BootShim code0 branch target {start_target:#x} is outside shim "
            f"[{SHIM_HEADER_SIZE:#x}, {len(shim):#x})"
        )

    stack_base = _u64(shim, 0x20)
    stack_size = _u64(shim, 0x28)
    if stack_base != FD_BASE:
        raise PackError(
            f"BootShim _StackBase={stack_base:#x} does not match OPD2404 FD_BASE={FD_BASE:#x}"
        )
    if stack_size != FD_SIZE:
        raise PackError(
            f"BootShim _StackSize={stack_size:#x} does not match OPD2404 FD_SIZE={FD_SIZE:#x}"
        )
    return {
        "start_target": start_target,
        "stack_base": stack_base,
        "stack_size": stack_size,
    }


def ensure_shim_overwrite_safe(kernel: bytes, shim_len: int, kinfo: Dict[str, object]) -> None:
    """Refuse to overwrite any stock kernel code/data beyond the Image + PE header.

    OPD2404 stock kernel: Linux Image header + PE/EFI stub header occupy
    +0x00..+0x147; +0x148..+0xffff is a pure NOP sled (0xd503201f) and real
    .text starts at +0x10000.  A <= 4096-byte BootShim therefore only ever
    replaces headers/NOP padding, never live code.
    """
    header_end = kinfo["pe_header_end"]
    if header_end is None:
        header_end = 0x40
    assert isinstance(header_end, int)
    header_end = align_up(header_end, 4)
    if shim_len <= header_end:
        return
    if shim_len > len(kernel):
        raise PackError("BootShim larger than stock kernel payload")
    for off in range(header_end, shim_len, 4):
        if off + 4 > len(kernel):
            raise PackError(f"BootShim overwrite extends beyond stock kernel at +{off:#x}")
        word = _u32(kernel, off)
        if word != NOP_WORD:
            raise PackError(
                f"refusing in-place overwrite of stock kernel at +{off:#x}: "
                f"found {word:#010x}, expected NOP {NOP_WORD:#010x}"
            )


# ---------------------------------------------------------------------------
# Backup block (self-contained lossless restore metadata)
# ---------------------------------------------------------------------------

def build_backup_block(
    entries: List[Tuple[int, bytes]],
    orig_file_size: int,
    backup_offset: int,
    orig_sha256: bytes,
) -> bytes:
    body = bytearray()
    for off, payload in entries:
        body += struct.pack(ENTRY_HEADER_FMT, off, len(payload))
        body += payload
    total_size = BACKUP_HEADER_SIZE + len(body)
    header = struct.pack(
        BACKUP_HEADER_FMT,
        BACKUP_MAGIC,
        BACKUP_VERSION,
        len(entries),
        orig_file_size,
        backup_offset,
        total_size,
        orig_sha256,
        hashlib.sha256(body).digest(),
    )
    return header + bytes(body)


def parse_backup_block(data: bytes, backup_offset: int, max_partition_bytes: int) -> Dict[str, object]:
    if backup_offset < 0 or backup_offset + BACKUP_HEADER_SIZE > len(data):
        raise PackError(
            f"backup block offset {backup_offset:#x} out of range (file length {len(data):#x})"
        )
    (
        magic,
        version,
        n_entries,
        orig_file_size,
        stored_offset,
        total_size,
        orig_sha256,
        body_sha256,
    ) = struct.unpack_from(BACKUP_HEADER_FMT, data, backup_offset)

    if magic != BACKUP_MAGIC:
        raise PackError(
            f"backup block magic {magic!r} not found at {backup_offset:#x} "
            f"(expected {BACKUP_MAGIC!r}); image is not a lossless single-slot dualboot image"
        )
    if version != BACKUP_VERSION:
        raise PackError(f"unsupported backup block version {version}")
    if stored_offset != backup_offset:
        raise PackError(
            f"backup block stored offset {stored_offset:#x} != expected {backup_offset:#x}"
        )
    if n_entries == 0 or n_entries > 32:
        raise PackError(f"invalid backup entry count {n_entries}")
    if orig_file_size == 0 or orig_file_size > max_partition_bytes:
        raise PackError(f"invalid backup orig_file_size {orig_file_size:#x}")
    if total_size < BACKUP_HEADER_SIZE or backup_offset + total_size > len(data):
        raise PackError(
            f"invalid backup total_size {total_size:#x} at {backup_offset:#x} "
            f"(file length {len(data):#x})"
        )
    if backup_offset + total_size > max_partition_bytes:
        raise PackError("backup block exceeds max partition bytes")

    body_start = backup_offset + BACKUP_HEADER_SIZE
    body = data[body_start:backup_offset + total_size]
    if hashlib.sha256(body).digest() != body_sha256:
        raise PackError("backup block body SHA-256 mismatch (corrupted backup)")

    entries: List[Tuple[int, bytes]] = []
    pos = 0
    for i in range(n_entries):
        if pos + ENTRY_HEADER_SIZE > len(body):
            raise PackError(f"backup entry {i} header truncated")
        off, length = struct.unpack_from(ENTRY_HEADER_FMT, body, pos)
        pos += ENTRY_HEADER_SIZE
        if pos + length > len(body):
            raise PackError(f"backup entry {i} data truncated")
        if off + length > orig_file_size:
            raise PackError(
                f"backup entry {i} range [{off:#x}, {off + length:#x}) exceeds "
                f"orig_file_size {orig_file_size:#x}"
            )
        entries.append((off, body[pos:pos + length]))
        pos += length
    if pos != len(body):
        raise PackError(f"backup block has {len(body) - pos} trailing bytes")

    entries_sorted = sorted(entries, key=lambda e: e[0])
    for i in range(1, len(entries_sorted)):
        prev_off, prev_data = entries_sorted[i - 1]
        cur_off, _ = entries_sorted[i]
        if prev_off + len(prev_data) > cur_off:
            raise PackError("backup block entries overlap")

    return {
        "orig_file_size": orig_file_size,
        "orig_sha256": orig_sha256,
        "entries": entries,
        "total_size": total_size,
        "backup_offset": backup_offset,
    }


def is_dualboot_image(data: bytes) -> bool:
    if len(data) < BOOT_HEADER_PAGE_SIZE + SHIM_HEADER_SIZE:
        return False
    k = data[BOOT_HEADER_PAGE_SIZE:BOOT_HEADER_PAGE_SIZE + SHIM_HEADER_SIZE]
    return (
        k[0x38:0x3C] == ARM64_IMAGE_MAGIC
        and k[0x40:0x48] == EDK2_MSM_MAGIC
        and k[0x60:0x68] == SHKYDB01_MAGIC
    )


def restore_stock_bytes(data: bytes, max_partition_bytes: int) -> Tuple[bytes, Dict[str, object]]:
    """Restore original stock boot image bytes from the embedded backup block."""
    if not is_dualboot_image(data):
        raise PackError("input does not contain a BootShim.Dualboot header (EDK2-MSM / SHKYDB01)")
    hdr = parse_boot_v4_header(data, max_partition_bytes)
    backup_offset = align_up(
        BOOT_HEADER_PAGE_SIZE + hdr["kernel_size"], KERNEL_PAGE_SIZE
    )
    info = parse_backup_block(data, backup_offset, max_partition_bytes)
    orig_size = int(info["orig_file_size"])

    restored = bytearray(data[:orig_size])
    if len(restored) < orig_size:
        restored.extend(b"\x00" * (orig_size - len(restored)))

    for off, payload in info["entries"]:  # type: ignore[union-attr]
        if off + len(payload) > orig_size:
            raise PackError(f"backup restore slice {off:#x}+{len(payload):#x} exceeds original size")
        restored[off:off + len(payload)] = payload

    # The backup block itself was stored in an originally-zero area of the partition.
    b_start = int(info["backup_offset"])
    b_end = b_start + int(info["total_size"])
    if b_start < orig_size:
        z_end = min(b_end, orig_size)
        restored[b_start:z_end] = b"\x00" * (z_end - b_start)

    digest = hashlib.sha256(restored).digest()
    if digest != info["orig_sha256"]:
        raise PackError(
            "unpatch restore SHA-256 mismatch: backup block is corrupt or the patched "
            f"partition was modified (got {digest.hex()}, expected {bytes(info['orig_sha256']).hex()})"
        )
    return bytes(restored), info


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

def _zero_range(buf: bytes, off: int, length: int) -> bool:
    if off < len(buf):
        seg = buf[off:min(off + length, len(buf))]
        if any(seg):
            return False
    return True


def _orig_slice(stock: bytes, off: int, length: int) -> bytes:
    chunk = stock[off:off + length]
    if len(chunk) < length:
        chunk += b"\x00" * (length - len(chunk))
    return chunk


def cmd_patch(args: argparse.Namespace) -> int:
    max_bytes = args.max_partition_bytes
    if max_bytes <= 0:
        raise PackError("--max-partition-bytes must be positive")

    stock = Path(args.stock_boot).read_bytes()
    shim = Path(args.shim).read_bytes()
    fd = Path(args.fd).read_bytes()

    if len(fd) != FD_SIZE:
        raise PackError(
            f"FD size mismatch: expected {FD_SIZE:#x} ({FD_SIZE} bytes, BootShim FD_SIZE), "
            f"got {len(fd):#x} ({len(fd)} bytes)"
        )
    if len(stock) > max_bytes:
        raise PackError(
            f"stock boot image length {len(stock):#x} exceeds max partition bytes {max_bytes:#x}"
        )

    repatched_from_backup = False
    if is_dualboot_image(stock):
        stock, _old_info = restore_stock_bytes(stock, max_bytes)
        repatched_from_backup = True
        print(
            "[patch] input is already a single-slot dualboot image; restored original "
            "stock bytes from embedded backup (SHA-256 verified) before re-patching"
        )

    hdr = parse_boot_v4_header(stock, max_bytes)
    orig_ksize = hdr["kernel_size"]
    kernel_off = BOOT_HEADER_PAGE_SIZE
    if kernel_off + orig_ksize > max_bytes:
        raise PackError(
            f"stock kernel payload end {kernel_off + orig_ksize:#x} exceeds partition budget {max_bytes:#x}"
        )
    if kernel_off + orig_ksize > len(stock):
        raise PackError(
            f"stock boot image is truncated: kernel ends at {kernel_off + orig_ksize:#x}, "
            f"file length is {len(stock):#x}"
        )
    kernel = stock[kernel_off:kernel_off + orig_ksize]
    kinfo = analyze_stock_kernel(kernel, orig_ksize)
    sinfo = analyze_shim(shim)
    ensure_shim_overwrite_safe(kernel, len(shim), kinfo)

    ksize_aligned = align_up(orig_ksize, KERNEL_PAGE_SIZE)
    new_ksize = ksize_aligned + FD_SIZE
    new_image_size = align_up_2m(max(int(kinfo["image_size"]), ksize_aligned + FD_SIZE))
    payload_end = kernel_off + new_ksize
    fd_file_off = kernel_off + ksize_aligned
    if fd_file_off + FD_SIZE > max_bytes:
        raise PackError(
            f"FD region end {fd_file_off + FD_SIZE:#x} exceeds partition budget {max_bytes:#x}"
        )
    if payload_end > max_bytes:
        raise PackError(
            f"merged kernel payload end {payload_end:#x} ({payload_end} bytes) exceeds "
            f"partition capacity {max_bytes:#x} ({max_bytes} bytes)"
        )

    # Patch the BootShim header fields while preserving its code + magics.
    shim_patch = bytearray(shim)
    _w32(shim_patch, 0x00, _u32(shim, 0x00))  # code0: b _Start (unchanged)
    _w32(shim_patch, 0x04, encode_arm64_b(4, int(kinfo["entry"])))
    _w64(shim_patch, 0x08, int(kinfo["text_offset"]))
    _w64(shim_patch, 0x10, new_image_size)
    _w64(shim_patch, 0x18, int(kinfo["flags"]))
    _w64(shim_patch, 0x20, FD_BASE)
    _w64(shim_patch, 0x28, FD_SIZE)
    _w64(shim_patch, 0x30, ksize_aligned)
    _w32(shim_patch, 0x3C, 0)  # res5 = 0: ABL boots raw ARM64 Image
    shim_patch[0x40:0x48] = EDK2_MSM_MAGIC
    _w64(shim_patch, 0x48, int(kinfo["image_size"]))
    _w64(
        shim_patch,
        0x50,
        (int(kinfo["code1"]) << 32) | int(kinfo["code0"]),
    )
    _w64(
        shim_patch,
        0x58,
        (int(kinfo["res5"]) << 32) | (orig_ksize & 0xFFFFFFFF),
    )
    shim_patch[0x60:0x68] = SHKYDB01_MAGIC

    if decode_arm64_b(_u32(shim_patch, 0x04), 4) != int(kinfo["entry"]):
        raise PackError("internal error: patched _KernelStart branch mismatch")

    # Check for stock AVBf footer + AVB0 vbmeta block (OPD2404 vbmeta_a chains to boot_a,
    # so Qualcomm ABL libavb REQUIRES a structurally valid AVBf -> AVB0 -> AvbHashDescriptor
    # whose image_size covers the full merged payload [0, align_up(payload_end, 4096));
    # missing or overwritten AVB0 returns ERROR_INVALID_METADATA even when unlocked!).
    new_avb_img_sz = align_up(payload_end, KERNEL_PAGE_SIZE)
    avb_footer_off: Optional[int] = None
    orig_avb0: Optional[bytes] = None
    reloc_vb_off: Optional[int] = None
    orig_vb_sz: int = 0
    if len(stock) >= 64 and stock[-64:-60] == b"AVBf":
        avb_footer_off = len(stock) - 64
        _fmag, _fmaj, _fmin, _forig_sz, orig_vb_off, orig_vb_sz = struct.unpack_from(
            ">4sIIQQQ", stock, avb_footer_off
        )
        if (
            orig_vb_sz < 256
            or orig_vb_off + orig_vb_sz > avb_footer_off
            or stock[orig_vb_off:orig_vb_off + 4] != b"AVB0"
        ):
            raise PackError(
                f"stock AVBf footer points to invalid AVB0 metadata at {orig_vb_off:#x}+{orig_vb_sz:#x}"
            )
        orig_avb0 = bytes(stock[orig_vb_off:orig_vb_off + orig_vb_sz])
        reloc_vb_off = ((avb_footer_off - orig_vb_sz) // KERNEL_PAGE_SIZE) * KERNEL_PAGE_SIZE
        if reloc_vb_off < new_avb_img_sz:
            raise PackError(
                f"no room to relocate AVB0 ({orig_vb_sz:#x} bytes) before AVBf footer"
            )

    # Backup entries captured from the pristine stock image before overwriting.
    entries: List[Tuple[int, bytes]] = [
        (0, _orig_slice(stock, 0, BOOT_HEADER_PAGE_SIZE)),
        (kernel_off, _orig_slice(stock, kernel_off, len(shim))),
        (fd_file_off, _orig_slice(stock, fd_file_off, FD_SIZE)),
    ]
    if avb_footer_off is not None and reloc_vb_off is not None:
        entries.append((reloc_vb_off, _orig_slice(stock, reloc_vb_off, orig_vb_sz)))
        entries.append((avb_footer_off, bytes(stock[avb_footer_off:])))
    orig_sha256 = hashlib.sha256(stock).digest()
    backup_body_len = sum(ENTRY_HEADER_SIZE + len(p) for _, p in entries)
    backup_total = BACKUP_HEADER_SIZE + backup_body_len
    backup_offset = align_up(payload_end, KERNEL_PAGE_SIZE)
    while not _zero_range(stock, backup_offset, backup_total):
        backup_offset += KERNEL_PAGE_SIZE
    backup_limit = reloc_vb_off if reloc_vb_off is not None else max_bytes
    if backup_offset + backup_total > backup_limit:
        raise PackError(
            f"no free zero region in partition for {backup_total:#x}-byte lossless backup block "
            f"(limit {backup_limit:#x})"
        )
    backup_block = build_backup_block(entries, len(stock), backup_offset, orig_sha256)
    if len(backup_block) != backup_total:
        raise PackError("internal error: backup block size mismatch")

    out_len = max(len(stock), backup_offset + backup_total)
    if out_len > max_bytes:
        raise PackError(
            f"patched boot image length {out_len:#x} exceeds partition capacity {max_bytes:#x}"
        )
    out = bytearray(stock)
    if len(out) < out_len:
        out.extend(b"\x00" * (out_len - len(out)))

    # 1. Android Boot v4 header: extend kernel_size to include aligned kernel + FD.
    _w32(out, 8, new_ksize)
    # 2. In-place BootShim header/code over stock kernel Image/PE header + NOP sled.
    out[kernel_off:kernel_off + len(shim)] = shim_patch
    # 3. SILICIUM_UEFI.fd at _Head + _KernelSize (kernel payload offset ksize_aligned).
    out[fd_file_off:fd_file_off + FD_SIZE] = fd
    # 4. Self-contained lossless backup block in unused partition zero space.
    out[backup_offset:backup_offset + backup_total] = backup_block
    # 5. Relocate AVB0 vbmeta & update AvbHashDescriptor.image_size/digest + AVBf footer
    #    so Qualcomm ABL libavb loads the full merged image (kernel + FD) without hitting
    #    ERROR_INVALID_METADATA on chained boot_a!
    if avb_footer_off is not None and reloc_vb_off is not None and orig_avb0 is not None:
        reloc_avb0 = bytearray(orig_avb0)
        (
            _m, _rmaj, _rmin, auth_sz, _aux_sz, _algo,
            _hoff, _hsz, _soff, _ssz, _pkoff, _pksz, _pmoff, _pmsz,
            desc_off, desc_sz, _rb, _flags,
        ) = struct.unpack_from(">4sIIQQIQQQQQQQQQQQI", reloc_avb0, 0)
        pos = 256 + auth_sz + desc_off
        end = pos + desc_sz
        updated_hash_desc = False
        while pos + 16 <= end:
            tag, nb = struct.unpack_from(">QQ", reloc_avb0, pos)
            if tag == 2:  # AVB_DESCRIPTOR_TAG_HASH
                _old_isz, halgo, plen, slen, dlen, _dflags = struct.unpack_from(
                    ">Q32sIIII", reloc_avb0, pos + 16
                )
                struct.pack_into(">Q", reloc_avb0, pos + 16, new_avb_img_sz)
                base_d = pos + 132
                salt = bytes(reloc_avb0[base_d + plen:base_d + plen + slen])
                algo_name = halgo.split(b"\x00", 1)[0].decode("ascii", errors="ignore")
                if algo_name == "sha256" and dlen == 32:
                    digest = hashlib.sha256(salt + bytes(out[:new_avb_img_sz])).digest()
                    reloc_avb0[base_d + plen + slen:base_d + plen + slen + dlen] = digest
                elif algo_name == "sha512" and dlen == 64:
                    digest = hashlib.sha512(salt + bytes(out[:new_avb_img_sz])).digest()
                    reloc_avb0[base_d + plen + slen:base_d + plen + slen + dlen] = digest
                updated_hash_desc = True
                break
            pos += 16 + nb
        if not updated_hash_desc:
            raise PackError("stock AVB0 vbmeta block does not contain an AvbHashDescriptor")
        out[reloc_vb_off:reloc_vb_off + orig_vb_sz] = reloc_avb0
        new_footer = bytearray(64)
        struct.pack_into(
            ">4sIIQQQ", new_footer, 0,
            b"AVBf", 1, 0, new_avb_img_sz, reloc_vb_off, orig_vb_sz,
        )
        out[avb_footer_off:avb_footer_off + 64] = new_footer

    Path(args.out).write_bytes(out)
    print("[patch] single-slot dualboot boot image written:")
    print(f"  output              : {args.out}")
    print(f"  output size         : {len(out)} bytes ({len(out):#x})")
    print(f"  output sha256       : {sha256_hex(out)}")
    print(f"  shim size           : {len(shim)} bytes (overlaid at kernel +0x0, "
          f"{'in-place on header/NOP sled' if not repatched_from_backup else 'fresh overlay'})")
    print(f"  stock entry target  : +{int(kinfo['entry']):#x} (from {kinfo['entry_source']}, "
          f"{'PE/EFI stub header' if kinfo['pe_stub'] else 'raw Image header'})")
    print(f"  stock kernel size   : {orig_ksize:#x} ({orig_ksize} bytes)")
    print(f"  ksize_aligned       : {ksize_aligned:#x} (= _KernelSize, FD offset in kernel payload)")
    print(f"  new boot kernel_size: {new_ksize:#x} ({new_ksize} bytes)")
    print(f"  new image_size      : {new_image_size:#x} (orig {int(kinfo['image_size']):#x})")
    print(f"  FD file offset      : {fd_file_off:#x} (boot kernel payload + {ksize_aligned:#x})")
    print(f"  backup block offset : {backup_offset:#x} ({backup_total} bytes)")
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    max_bytes = args.max_partition_bytes
    data = Path(args.boot).read_bytes()
    hdr = parse_boot_v4_header(data, max_bytes)
    kernel_off = BOOT_HEADER_PAGE_SIZE
    if len(data) < kernel_off + SHIM_HEADER_SIZE:
        raise PackError("boot image too small to contain BootShim header")

    kpage = data[kernel_off:kernel_off + SHIM_HEADER_SIZE]
    if kpage[0x38:0x3C] != ARM64_IMAGE_MAGIC:
        raise PackError("kernel +0x38 does not contain 'ARM\\x64' magic")
    if kpage[0x40:0x48] != EDK2_MSM_MAGIC:
        raise PackError("kernel +0x40 does not contain 'EDK2-MSM' dualboot signature")
    if kpage[0x60:0x68] != SHKYDB01_MAGIC:
        raise PackError("kernel +0x60 does not contain 'SHKYDB01' extended metadata magic")

    stack_base = _u64(kpage, 0x20)
    stack_size = _u64(kpage, 0x28)
    if stack_base != FD_BASE:
        raise PackError(
            f"_StackBase {stack_base:#x} != expected FD_BASE {FD_BASE:#x}"
        )
    if stack_size != FD_SIZE:
        raise PackError(
            f"_StackSize {stack_size:#x} != expected FD_SIZE {FD_SIZE:#x}"
        )

    kernel_size_rel = _u64(kpage, 0x30)
    if kernel_size_rel == 0 or kernel_size_rel % KERNEL_PAGE_SIZE != 0:
        raise PackError(
            f"_KernelSize {kernel_size_rel:#x} is not a non-zero 4 KiB-aligned offset"
        )
    if hdr["kernel_size"] != kernel_size_rel + FD_SIZE:
        raise PackError(
            f"boot header kernel_size {hdr['kernel_size']:#x} != _KernelSize + FD_SIZE "
            f"({kernel_size_rel + FD_SIZE:#x})"
        )
    payload_end = kernel_off + hdr["kernel_size"]
    if payload_end > len(data) or payload_end > max_bytes:
        raise PackError(
            f"kernel payload end {payload_end:#x} exceeds file/partition bounds"
        )

    code0 = _u32(kpage, 0x00)
    if not is_arm64_branch(code0):
        raise PackError(f"shim code0 at +0x00 is not an ARM64 B branch: {code0:#010x}")
    shim_start = decode_arm64_b(code0, 0)
    if not (SHIM_HEADER_SIZE <= shim_start < SHIM_MAX_BYTES):
        raise PackError(
            f"shim code0 branch target {shim_start:#x} outside shim code range"
        )

    ks_word = _u32(kpage, 0x04)
    if not is_arm64_branch(ks_word):
        raise PackError(f"_KernelStart at +0x04 is not an ARM64 B branch: {ks_word:#010x}")
    ks_target = decode_arm64_b(ks_word, 4)
    if ks_target % 4 != 0 or ks_target < SHIM_MAX_BYTES or ks_target >= kernel_size_rel:
        raise PackError(
            f"_KernelStart target {ks_target:#x} outside stock kernel code range"
        )

    orig_pair = _u64(kpage, 0x50)
    orig_code0 = orig_pair & 0xFFFFFFFF
    orig_code1 = orig_pair >> 32
    if is_arm64_branch(orig_code0):
        orig_entry = decode_arm64_b(orig_code0, 0)
    elif is_arm64_branch(orig_code1):
        orig_entry = decode_arm64_b(orig_code1, 4)
    else:
        raise PackError("stored orig_code0_code1 contains no ARM64 B branch")
    if ks_target != orig_entry:
        raise PackError(
            f"_KernelStart target {ks_target:#x} does not match original kernel entry "
            f"{orig_entry:#x} decoded from stored orig_code0_code1"
        )

    text_offset = _u64(kpage, 0x08)
    image_size = _u64(kpage, 0x10)
    flags = _u64(kpage, 0x18)
    res5 = _u32(kpage, 0x3C)
    orig_image_size = _u64(kpage, 0x48)
    if text_offset != 0:
        raise PackError(f"shim text_offset {text_offset:#x} != 0")
    if res5 != 0:
        raise PackError(f"shim res5 {res5:#x} != 0 (must boot raw ARM64 Image)")
    if orig_image_size == 0:
        raise PackError("shim orig_image_size is 0")
    min_image_size = align_up_2m(max(orig_image_size, kernel_size_rel + FD_SIZE))
    if image_size < min_image_size:
        raise PackError(
            f"shim image_size {image_size:#x} < required align_up_2MiB(max(orig_image_size, "
            f"ksize_aligned + fd_size)) = {min_image_size:#x}"
        )

    orig_meta = _u64(kpage, 0x58)
    orig_ksize = orig_meta & 0xFFFFFFFF
    orig_res5 = orig_meta >> 32
    if orig_ksize == 0:
        raise PackError("shim orig_raw_kernel_size is 0")
    if align_up(orig_ksize, KERNEL_PAGE_SIZE) != kernel_size_rel:
        raise PackError(
            f"_KernelSize {kernel_size_rel:#x} != align_up_4KiB(orig_kernel_size {orig_ksize:#x})"
        )

    fd_off = kernel_off + kernel_size_rel
    if fd_off + FD_SIZE > len(data) or fd_off + FD_SIZE > max_bytes:
        raise PackError("FD region exceeds boot image / partition bounds")
    fd_region = data[fd_off:fd_off + FD_SIZE]
    if not any(fd_region):
        raise PackError(f"FD region at {fd_off:#x} is all zero")
    if args.fd is not None:
        fd = Path(args.fd).read_bytes()
        if len(fd) != FD_SIZE:
            raise PackError(
                f"FD size mismatch: expected {FD_SIZE:#x}, got {len(fd):#x}"
            )
        if fd_region != fd:
            raise PackError(
                f"FD region at {fd_off:#x} does not match --fd {args.fd}"
            )

    backup_offset = align_up(payload_end, KERNEL_PAGE_SIZE)
    binfo = parse_backup_block(data, backup_offset, max_bytes)
    entry_map: Dict[int, bytes] = {}
    for off, payload in binfo["entries"]:  # type: ignore[union-attr]
        entry_map[off] = payload

    if 0 not in entry_map or len(entry_map[0]) != BOOT_HEADER_PAGE_SIZE:
        raise PackError("backup block missing original 4096-byte boot header page")
    orig_page0 = entry_map[0]
    if orig_page0[:8] != BOOT_IMAGE_MAGIC:
        raise PackError("backup original boot header magic is invalid")
    if _u32(orig_page0, 40) != BOOT_HEADER_VERSION_V4:
        raise PackError("backup original boot header is not v4")
    if _u32(orig_page0, 8) != orig_ksize:
        raise PackError(
            f"backup original kernel_size {_u32(orig_page0, 8):#x} != shim orig_raw_kernel_size {orig_ksize:#x}"
        )
    if _u32(orig_page0, 12) != 0:
        raise PackError("backup original boot header has non-zero ramdisk_size")

    if kernel_off not in entry_map:
        raise PackError("backup block missing original kernel prefix entry")
    prefix = entry_map[kernel_off]
    if not (0x40 <= len(prefix) <= SHIM_MAX_BYTES):
        raise PackError(f"backup kernel prefix length {len(prefix):#x} is invalid")
    if _u32(prefix, 0x00) != orig_code0 or _u32(prefix, 0x04) != orig_code1:
        raise PackError("backup kernel prefix code0/code1 mismatch with shim metadata")
    if _u64(prefix, 0x08) != text_offset:
        raise PackError("backup kernel prefix text_offset mismatch with shim")
    if _u64(prefix, 0x10) != orig_image_size:
        raise PackError("backup kernel prefix image_size mismatch with shim orig_image_size")
    if _u64(prefix, 0x18) != flags:
        raise PackError("backup kernel prefix flags mismatch with shim")
    if prefix[0x38:0x3C] != ARM64_IMAGE_MAGIC:
        raise PackError("backup kernel prefix missing ARM\\x64 magic")
    if _u32(prefix, 0x3C) != orig_res5:
        raise PackError("backup kernel prefix res5 mismatch with shim orig_pe_res5")

    if fd_off not in entry_map or len(entry_map[fd_off]) != FD_SIZE:
        raise PackError(
            f"backup block missing original {FD_SIZE:#x}-byte FD-region entry at {fd_off:#x}"
        )

    # Validate relocated AVBf + AVB0 metadata if present (required on chained AVB2 devices).
    avb_summary = "none"
    if len(data) >= 64 and data[-64:-60] == b"AVBf":
        ftr_off = len(data) - 64
        _fmag, fmaj, fmin, f_orig_sz, f_vb_off, f_vb_sz = struct.unpack_from(
            ">4sIIQQQ", data, ftr_off
        )
        req_avb_sz = align_up(payload_end, KERNEL_PAGE_SIZE)
        if fmaj != 1 or fmin != 0:
            raise PackError(f"invalid AVBf footer version {fmaj}.{fmin}")
        if f_orig_sz < req_avb_sz:
            raise PackError(
                f"AVBf original_image_size {f_orig_sz:#x} < merged payload end {req_avb_sz:#x} "
                "(ABL would truncate SILICIUM_UEFI.fd)"
            )
        if f_vb_off < f_orig_sz or f_vb_off + f_vb_sz > ftr_off:
            raise PackError(
                f"AVBf vbmeta_offset/size {f_vb_off:#x}+{f_vb_sz:#x} invalid"
            )
        vb = data[f_vb_off:f_vb_off + f_vb_sz]
        if vb[:4] != b"AVB0":
            raise PackError(f"AVBf points to non-AVB0 data at {f_vb_off:#x}")
        (
            _m, _rmaj, _rmin, auth_sz, _aux_sz, _algo,
            _hoff, _hsz, _soff, _ssz, _pkoff, _pksz, _pmoff, _pmsz,
            desc_off, desc_sz, _rb, _flags,
        ) = struct.unpack_from(">4sIIQQIQQQQQQQQQQQI", vb, 0)
        pos = 256 + auth_sz + desc_off
        end = pos + desc_sz
        found_hash = False
        while pos + 16 <= end:
            tag, nb = struct.unpack_from(">QQ", vb, pos)
            if tag == 2:
                h_isz, halgo, plen, slen, dlen, _df = struct.unpack_from(">Q32sIIII", vb, pos + 16)
                if h_isz != f_orig_sz:
                    raise PackError(
                        f"AVB0 hash descriptor image_size {h_isz:#x} != AVBf original_image_size {f_orig_sz:#x}"
                    )
                base_d = pos + 132
                salt = vb[base_d + plen:base_d + plen + slen]
                stored_dig = vb[base_d + plen + slen:base_d + plen + slen + dlen]
                algo_name = halgo.split(b"\x00", 1)[0].decode("ascii", errors="ignore")
                if algo_name == "sha256" and dlen == 32:
                    calc = hashlib.sha256(salt + data[:h_isz]).digest()
                    if calc != stored_dig:
                        raise PackError("AVB0 AvbHashDescriptor SHA-256 digest mismatch")
                found_hash = True
                break
            pos += 16 + nb
        if not found_hash:
            raise PackError("relocated AVB0 missing AvbHashDescriptor")
        avb_summary = f"AVB0 @ {f_vb_off:#x} ({f_vb_sz:#x} B), image_size={f_orig_sz:#x} OK"
    elif (len(data) - 64) in entry_map:
        raise PackError("stock image had AVBf footer but patched image is missing relocated AVBf")

    print("[verify] PASS: single-slot dualboot boot image is valid")
    print(f"  boot image          : {args.boot} ({len(data)} bytes, sha256 {sha256_hex(data)})")
    print(f"  boot header         : v4, header_size={hdr['header_size']}, "
          f"kernel_size={hdr['kernel_size']:#x}, ramdisk_size=0")
    print(f"  BootShim header     : ARM\\x64 + EDK2-MSM + SHKYDB01 OK, "
          f"shim code0 -> +{shim_start:#x}")
    print(f"  _StackBase/_StackSize: {stack_base:#x} / {stack_size:#x}")
    print(f"  _KernelStart        : +0x04 -> +{ks_target:#x} (matches original kernel entry)")
    print(f"  _KernelSize         : {kernel_size_rel:#x} (FD offset; orig kernel {orig_ksize:#x})")
    print(f"  image_size          : {image_size:#x} (>= {min_image_size:#x} OK)")
    print(f"  FD region           : {fd_off:#x}..{fd_off + FD_SIZE:#x} "
          f"({'matches --fd' if args.fd is not None else 'present, non-zero'})")
    print(f"  AVB2 metadata       : {avb_summary}")
    print(f"  backup block        : {backup_offset:#x} ({binfo['total_size']} bytes, "
          f"orig file {binfo['orig_file_size']} bytes, sha256 {bytes(binfo['orig_sha256']).hex()})")
    return 0


def cmd_unpatch(args: argparse.Namespace) -> int:
    data = Path(args.boot).read_bytes()
    restored, info = restore_stock_bytes(data, args.max_partition_bytes)
    Path(args.out).write_bytes(restored)
    digest = sha256_hex(restored)
    expected = bytes(info["orig_sha256"]).hex()
    print("[unpatch] PASS: original stock boot image restored byte-for-byte")
    print(f"  output              : {args.out}")
    print(f"  output size         : {len(restored)} bytes")
    print(f"  output sha256       : {digest} (matches backup orig_sha256 {expected})")
    print(f"  restored entries    : {len(info['entries'])} from backup @ {info['backup_offset']:#x}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Lossless single-slot multi-OS boot packer for OnePlus Pad Pro (caihong/OPD2404)",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_patch = sub.add_parser("patch", help="patch stock boot v4 + BootShim + UEFI FD")
    p_patch.add_argument("--stock-boot", required=True, help="stock boot_a.img (or already-patched image to upgrade FD)")
    p_patch.add_argument("--shim", required=True, help="BootShim.Dualboot.bin (<= 4096 bytes)")
    p_patch.add_argument("--fd", required=True, help="SILICIUM_UEFI.fd (4 MiB)")
    p_patch.add_argument("--out", required=True, help="output patched boot_a_tripleboot.img")
    p_patch.add_argument(
        "--max-partition-bytes",
        type=lambda s: int(s, 0),
        default=DEFAULT_MAX_PARTITION_BYTES,
        help=f"partition capacity in bytes (default {DEFAULT_MAX_PARTITION_BYTES})",
    )
    p_patch.set_defaults(func=cmd_patch)

    p_verify = sub.add_parser("verify", help="verify a patched single-slot dualboot boot image")
    p_verify.add_argument("--boot", required=True, help="patched boot_a_tripleboot.img")
    p_verify.add_argument("--fd", help="optional SILICIUM_UEFI.fd to compare byte-for-byte")
    p_verify.add_argument(
        "--max-partition-bytes",
        type=lambda s: int(s, 0),
        default=DEFAULT_MAX_PARTITION_BYTES,
    )
    p_verify.set_defaults(func=cmd_verify)

    p_unpatch = sub.add_parser("unpatch", help="restore original stock boot_a.img from backup")
    p_unpatch.add_argument("--boot", required=True, help="patched boot_a_tripleboot.img")
    p_unpatch.add_argument("--out", required=True, help="output restored boot_a.img")
    p_unpatch.add_argument(
        "--max-partition-bytes",
        type=lambda s: int(s, 0),
        default=DEFAULT_MAX_PARTITION_BYTES,
    )
    p_unpatch.set_defaults(func=cmd_unpatch)
    return parser


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        return int(args.func(args))
    except PackError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    except OSError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
