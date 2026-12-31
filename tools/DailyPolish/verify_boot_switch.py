#!/usr/bin/env python3
"""
verify_boot_switch.py
Comprehensive static + algorithmic verification suite for CaihongBootSwitch v1.1.0:
  1. tools/DailyPolish/CaihongBootSwitch.cs
     - exists, valid UTF-8, pure ASCII, zero NUL bytes
     - strict C# 5.0 / .NET 4.0 syntax (no C# 6+ constructs, no '=>', no '$"',
       no '?.', no 'nameof', no 'out var', no '??', etc.)
     - lexer-aware balanced braces / parens / brackets
     - mscorlib-only build (no System.Diagnostics / Process / LINQ)
     - required P/Invoke signatures, Win32 constants, GPT layout constants,
       pinned SHA-256, verified image size, CLI flags (incl. --direct-slot-a)
     - structural safety invariants:
         * --inspect is 100% read-only (no writable disk handle, no log writes)
         * --to-android / --to-macos require Administrator and validate both
           Primary + Backup GPT CRCs before touching anything
         * --to-android defaults to Qualcomm Native XBL Rollback
           (boot_b -> 0x07, boot_a -> 0x7B), with a zero-change NO-OP fast
           path that returns BEFORE any writable handle / GPT write
         * --to-android split-slot heal: boot_a active=1 & boot_b active=0
           auto-syncs all _a/_b sibling partitions to slot _a
         * --direct-slot-a forces boot_a=0x7F, boot_b=0x01 and implies
           --sync-all-ab; rejected outside --to-android
         * --dry-run returns before any writable handle / write call
         * WriteGptUpdate order: Backup entries -> Backup header -> Flush ->
           Primary entries -> Primary header -> Flush
         * PhysicalDrive0 / WIN11 / WINESP / WINPE / userdata / unixnu-*
           hard-forbidden guards in target selection and every write helper
         * boot_b payload bounds guard (offset >= boot_b_start,
           offset + len <= boot_b_end, never overlaps boot_a, disk != Disk0)
         * --to-macos order: image validation (ANDROID! + size + SHA-256) ->
           payload write -> boot_b readback SHA-256 verify -> GPT update ->
           GPT re-read/verify -> reboot; readback mismatch aborts BEFORE GPT
           update and BEFORE reboot
         * shutdown.exe /r /t 2 /f launched via CreateProcessW
         * default image SHA-256 pinned to tools/dualboot/boot-macos.sh
  2. Algorithmic tests (Python reference model mirroring the C# logic):
     - IEEE 802.3 CRC32 test vector "123456789" == 0xCBF43926 + zlib cross-check
     - Qualcomm A/B attribute bitmath for 0x7B, 0x7F, 0x0F, 0x01, 0x07 +
       one-shot formula (0x03 | 0x04 | ((tries & 7) << 3)), bits outside
       48..55 kept, IsValidFallbackBootA semantics (0x7A/0x7B valid)
     - synthetic 4K-sector GPT disk (boot_a idx=12 LBA=121734..170885,
       boot_b idx=47 LBA=533991..583142) covering:
         * to-android default Native XBL Rollback (boot_b active tries>0 ->
           boot_b=0x07, boot_a=0x7B; siblings/payload untouched; CRCs valid)
         * to-android NO-OP fast path when boot_b already 0x07 + boot_a valid
           fallback (0x7A/0x7B) -> ZERO GPT writes, straight to clean reboot
         * to-android split-slot healing when boot_a already active=1 ->
           auto-syncs mismatched _a/_b sibling pairs to slot _a
         * --direct-slot-a forces boot_a=0x7F, boot_b=0x01 and implies
           --sync-all-ab (preserving bits 0..47 and 56..63)
         * to-android dry-run (zero writes) and live (write order, CRCs,
           payload bytes untouched)
         * to-macos dry-run (zero writes), live (payload strictly inside
           boot_b, boot_a sentinels untouched, zero padding, readback SHA-256,
           boot_a -> 0x7B fallback, boot_b -> 0x0F for tries=1 / 0x1F tries=3)
         * corrupt-write readback failure aborts before GPT update & reboot
         * Disk0 / WIN11 / userdata / unixnu-data target refusal
         * Primary/Backup GPT header CRC + entry array CRC + mirror mismatch
           corruption refusal before any write
         * ANDROID! magic, size bounds, SHA-256 mismatch refusals
         * boot_a overlap / boot_b out-of-bounds / Disk0 write refusals
         * --tries range validation (0 and 8 refused)

Exit code 0 only when all checks pass; prints 100% PASS summary.
"""

from __future__ import annotations

import argparse
import hashlib
import random
import re
import struct
import sys
import zlib
from pathlib import Path
from typing import Dict, List, Optional, Tuple


# =============================================================================
# Result collector
# =============================================================================

class Checker:
    def __init__(self) -> None:
        self.rows: List[Tuple[str, bool, str]] = []

    def section(self, name: str) -> None:
        print("\n[%s]" % name)

    def check(self, section: str, condition: bool, name: str, detail: str = "") -> bool:
        ok = bool(condition)
        self.rows.append((section, ok, name))
        if ok:
            print("  [PASS] %s" % name)
        else:
            msg = "  [FAIL] %s" % name
            if detail:
                msg += "  -- " + detail
            print(msg)
        return ok

    def summary(self) -> int:
        total = len(self.rows)
        passed = sum(1 for _, ok, _ in self.rows if ok)
        failed = [r for r in self.rows if not r[1]]
        print("\n" + "=" * 72)
        if failed:
            print("RESULT: FAIL  (%d/%d checks passed, %d failed)" % (passed, total, len(failed)))
            for sec, _, name in failed:
                print("  FAILED [%s] %s" % (sec, name))
            return 1
        print("RESULT: PASS  (%d/%d checks passed) -- 100%% PASS" % (passed, total))
        return 0


# =============================================================================
# C# lexer / structure helpers
# =============================================================================

def lex_csharp(src: str) -> Tuple[str, int, List[str]]:
    """Blank comments, strings and char literals (preserving newlines/length)."""
    masked = list(src)
    n = len(src)
    i = 0
    errors: List[str] = []
    strings = 0

    def blank(k: int) -> None:
        if masked[k] != "\n":
            masked[k] = " "

    while i < n:
        c = src[i]
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            while i < n and src[i] != "\n":
                blank(i)
                i += 1
            continue
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            start = i
            blank(i)
            blank(i + 1)
            i += 2
            closed = False
            while i < n:
                if src[i] == "*" and i + 1 < n and src[i + 1] == "/":
                    blank(i)
                    blank(i + 1)
                    i += 2
                    closed = True
                    break
                blank(i)
                i += 1
            if not closed:
                errors.append("unterminated block comment at line %d" % (src[:start].count("\n") + 1))
            continue
        if c == "@" and i + 1 < n and src[i + 1] == '"':
            start = i
            strings += 1
            blank(i)
            blank(i + 1)
            i += 2
            closed = False
            while i < n:
                if src[i] == '"':
                    if i + 1 < n and src[i + 1] == '"':
                        blank(i)
                        blank(i + 1)
                        i += 2
                        continue
                    blank(i)
                    i += 1
                    closed = True
                    break
                blank(i)
                i += 1
            if not closed:
                errors.append("unterminated verbatim string at line %d" % (src[:start].count("\n") + 1))
            continue
        if c == '"':
            start = i
            strings += 1
            blank(i)
            i += 1
            closed = False
            while i < n:
                if src[i] == "\n":
                    errors.append("newline inside normal string at line %d" % (src[:start].count("\n") + 1))
                    break
                if src[i] == "\\":
                    blank(i)
                    if i + 1 < n:
                        blank(i + 1)
                        i += 2
                    else:
                        i += 1
                    continue
                if src[i] == '"':
                    blank(i)
                    i += 1
                    closed = True
                    break
                blank(i)
                i += 1
            if not closed and not errors:
                errors.append("unterminated string at line %d" % (src[:start].count("\n") + 1))
            continue
        if c == "'":
            start = i
            blank(i)
            i += 1
            closed = False
            while i < n:
                if src[i] == "\n":
                    errors.append("newline inside char literal at line %d" % (src[:start].count("\n") + 1))
                    break
                if src[i] == "\\":
                    blank(i)
                    if i + 1 < n:
                        blank(i + 1)
                        i += 2
                    else:
                        i += 1
                    continue
                if src[i] == "'":
                    blank(i)
                    i += 1
                    closed = True
                    break
                blank(i)
                i += 1
            if not closed and not errors:
                errors.append("unterminated char literal at line %d" % (src[:start].count("\n") + 1))
            continue
        i += 1
    return "".join(masked), strings, errors


def bracket_analysis(masked: str) -> List[str]:
    stack: List[Tuple[str, int]] = []
    pairs = {"{": "}", "(": ")", "[": "]"}
    close_to_open = {"}": "{", ")": "(", "]": "["}
    errors: List[str] = []
    line = 1
    for ch in masked:
        if ch == "\n":
            line += 1
            continue
        if ch in pairs:
            stack.append((ch, line))
        elif ch in close_to_open:
            if not stack:
                errors.append("unexpected closing '%s' at line %d" % (ch, line))
                continue
            open_ch, open_line = stack.pop()
            if pairs[open_ch] != ch:
                errors.append("mismatched '%s' (line %d) closed by '%s' (line %d)" % (open_ch, open_line, ch, line))
    for ch, ln in stack[:6]:
        errors.append("unclosed '%s' from line %d" % (ch, ln))
    return errors


def mask_param_lists(code: str) -> str:
    chars = list(code)
    decl_rx = re.compile(
        r"(?:public|private|internal|protected)\s+(?:static\s+|extern\s+|override\s+|virtual\s+)*"
        r"[\w\.<>\[\],\s]+?\s+(\w+)\s*\(")
    for m in decl_rx.finditer(code):
        if m.group(1) in ("if", "while", "for", "foreach", "switch", "using", "lock"):
            continue
        start = m.end() - 1
        depth = 0
        for k in range(start, len(chars)):
            if chars[k] == "(":
                depth += 1
            elif chars[k] == ")":
                depth -= 1
                if depth == 0:
                    for j in range(start, k + 1):
                        if chars[j] != "\n":
                            chars[j] = " "
                    break
    ctor_rx = re.compile(r"(?:public|private|internal|protected)\s+(?:static\s+)?(\w+)\s*\(")
    for m in ctor_rx.finditer(code):
        start = m.end() - 1
        depth = 0
        for k in range(start, len(chars)):
            if chars[k] == "(":
                depth += 1
            elif chars[k] == ")":
                depth -= 1
                if depth == 0:
                    for j in range(start, k + 1):
                        if chars[j] != "\n":
                            chars[j] = " "
                    break
    return "".join(chars)


def find_method_span(masked: str, name: str) -> Optional[Tuple[int, int]]:
    rx = re.compile(r"\b" + re.escape(name) + r"\s*\(")
    for m in rx.finditer(masked):
        i = m.end() - 1
        depth = 0
        while i < len(masked):
            if masked[i] == "(":
                depth += 1
            elif masked[i] == ")":
                depth -= 1
                if depth == 0:
                    j = i + 1
                    while j < len(masked) and masked[j] in " \t\r\n":
                        j += 1
                    if j < len(masked) and masked[j] == "{":
                        k = j
                        bdepth = 0
                        while k < len(masked):
                            if masked[k] == "{":
                                bdepth += 1
                            elif masked[k] == "}":
                                bdepth -= 1
                                if bdepth == 0:
                                    return (j, k + 1)
                            k += 1
                    break
            i += 1
    return None


def method_body(masked: str, raw: str, name: str) -> Tuple[str, str]:
    span = find_method_span(masked, name)
    if span is None:
        return "", ""
    s, e = span
    return masked[s:e], raw[s:e]


def extract_int_const(src: str, name: str) -> Optional[int]:
    m = re.search(r"\b" + re.escape(name) + r"\s*=\s*(0x[0-9A-Fa-f]+|\d+)[uUlL]*\s*;", src)
    if not m:
        return None
    return int(m.group(1), 0)


def extract_str_const(src: str, name: str) -> Optional[str]:
    m = re.search(r"\b" + re.escape(name) + r"\s*=\s*@?\"([^\"]*)\"\s*;", src)
    return m.group(1) if m else None


# =============================================================================
# Algorithmic reference model (mirrors CaihongBootSwitch.cs)
# =============================================================================

class BootError(Exception):
    pass


AB_ANDROID_BOOT_A = 0x7F
AB_ANDROID_BOOT_B = 0x01
AB_FALLBACK_BOOT_A = 0x7B
AB_ROLLBACK_BOOT_B = 0x07
VERIFIED_IMAGE_SIZE = 2338816
SECTOR = 4096
TOTAL_SECTORS = 950000
ENTRY_COUNT = 128
ENTRY_SIZE = 128
FIRST_USABLE = 6

BOOT_A_SPEC = (12, "boot_a", 121734, 170885, 0x007B000000000000)
BOOT_B_SPEC = (47, "boot_b", 533991, 583142, 0x007F000000000000)
MODEM_A_SPEC = (1, "modem_a", 6, 100, 0x107B000000000000)
MODEM_B_SPEC = (2, "modem_b", 101, 200, 0x107F000000000000)
DTBO_A_SPEC = (3, "dtbo_a", 201, 300, 0x007B000000000000)
DTBO_B_SPEC = (4, "dtbo_b", 301, 400, 0x007F000000000000)


def crc32_bitwise(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xEDB88320
            else:
                crc >>= 1
    return crc ^ 0xFFFFFFFF


def ab_priority(ab: int) -> int:
    return ab & 0x03


def ab_active(ab: int) -> bool:
    return (ab & 0x04) != 0


def ab_tries(ab: int) -> int:
    return (ab >> 3) & 0x07


def ab_successful(ab: int) -> bool:
    return (ab & 0x40) != 0


def ab_unbootable(ab: int) -> bool:
    return (ab & 0x80) != 0


def ab_decode(ab: int) -> Tuple[int, bool, int, bool, bool]:
    return (ab_priority(ab), ab_active(ab), ab_tries(ab), ab_successful(ab), ab_unbootable(ab))


def ab_one_shot_boot_b(tries: int) -> int:
    if tries < 1 or tries > 7:
        raise BootError("tries must be in range 1..7 (got %d)" % tries)
    return 0x03 | 0x04 | ((tries & 7) << 3)


def is_valid_fallback_boot_a(ab: int) -> bool:
    return (not ab_active(ab)) and ab_successful(ab) and (not ab_unbootable(ab)) and ab_tries(ab) >= 1


def is_native_rollback_satisfied(boot_a: Part, boot_b: Part) -> bool:
    return boot_b.ab_byte == AB_ROLLBACK_BOOT_B and is_valid_fallback_boot_a(boot_a.ab_byte)


def get_ab_byte(attrs: int) -> int:
    return (attrs >> 48) & 0xFF


def set_ab_byte(attrs: int, ab: int) -> int:
    cleared = attrs & ~(0xFF << 48)
    return cleared | ((ab & 0xFF) << 48)


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def make_synthetic_image(size: int = VERIFIED_IMAGE_SIZE) -> bytes:
    out = bytearray(size)
    out[0:8] = b"ANDROID!"
    seed = b"CaihongBootSwitch verify_boot_switch.py synthetic v4 image "
    pos = 8
    ctr = 0
    while pos < size:
        block = hashlib.sha256(seed + ctr.to_bytes(4, "little")).digest()
        take = min(len(block), size - pos)
        out[pos:pos + take] = block[:take]
        pos += take
        ctr += 1
    return bytes(out)


class Part:
    def __init__(self, index: int, entry_offset: int, name: str, first_lba: int, last_lba: int, attributes: int) -> None:
        self.index = index
        self.entry_offset = entry_offset
        self.name = name
        self.first_lba = first_lba
        self.last_lba = last_lba
        self.attributes = attributes
        self.ab_byte = get_ab_byte(attributes)
        self.priority = ab_priority(self.ab_byte)
        self.active = ab_active(self.ab_byte)
        self.tries_remaining = ab_tries(self.ab_byte)
        self.successful_boot = ab_successful(self.ab_byte)
        self.unbootable = ab_unbootable(self.ab_byte)

    @property
    def sector_count(self) -> int:
        return self.last_lba - self.first_lba + 1

    def byte_offset(self, sector: int) -> int:
        return self.first_lba * sector

    def byte_size(self, sector: int) -> int:
        return (self.last_lba - self.first_lba + 1) * sector

    def byte_end(self, sector: int) -> int:
        return (self.last_lba + 1) * sector


class GptInfo:
    def __init__(self) -> None:
        self.disk_index = 0
        self.sector_size = SECTOR
        self.total_sectors = 0
        self.entry_sectors = 0
        self.table_bytes = 0
        self.primary: Dict = {}
        self.backup: Dict = {}
        self.primary_entries_raw = b""
        self.backup_entries_raw = b""
        self.parts: List[Part] = []

    def find(self, name: str) -> Optional[Part]:
        for p in self.parts:
            if p.name == name:
                return p
        return None

    def by_index(self, idx: int) -> Optional[Part]:
        for p in self.parts:
            if p.index == idx:
                return p
        return None

    def has_forbidden(self) -> bool:
        return any(p.name in FORBIDDEN_NAMES for p in self.parts)


FORBIDDEN_NAMES = {
    "WIN11", "WINESP", "WINPE", "userdata", "unixnu-boot", "unixnu-data", "unixnu-root"
}


class DiskModel:
    """Sparse 4K-sector disk model with write operation logging."""

    def __init__(self, total_sectors: int, disk_index: int = 4, sector_size: int = SECTOR,
                 writable: bool = True, unbuffered: bool = True) -> None:
        self.total_sectors = total_sectors
        self.disk_index = disk_index
        self.sector_size = sector_size
        self.writable = writable
        self.unbuffered = unbuffered
        self.sectors: Dict[int, bytearray] = {}
        self.write_ops: List[Tuple[int, int]] = []
        self.op_log: List[Tuple] = []

    def read_bytes(self, offset: int, length: int) -> bytes:
        s = self.sector_size
        if offset < 0 or offset % s != 0 or length % s != 0:
            raise BootError("Unaligned raw read")
        if offset + length > self.total_sectors * s:
            raise BootError("Raw read past end of disk")
        out = bytearray(length)
        lba0 = offset // s
        for i in range(length // s):
            out[i * s:(i + 1) * s] = self.sectors.get(lba0 + i, bytes(s))
        out_bytes = bytes(out)
        return out_bytes

    def write_bytes(self, offset: int, data: bytes) -> None:
        s = self.sector_size
        if not self.writable:
            raise BootError("RawDisk was opened read-only")
        if offset < 0 or offset % s != 0 or len(data) % s != 0:
            raise BootError("Unaligned raw write")
        if offset + len(data) > self.total_sectors * s:
            raise BootError("Raw write past end of disk")
        self.write_ops.append((offset, len(data)))
        self.op_log.append(("write", offset, len(data)))
        lba0 = offset // s
        for i in range(len(data) // s):
            self.sectors[lba0 + i] = bytearray(data[i * s:(i + 1) * s])

    def flush(self) -> None:
        self.op_log.append(("flush",))

    def snapshot(self) -> Dict[int, bytes]:
        return {k: bytes(v) for k, v in self.sectors.items()}


def build_gpt_header(current_lba: int, alternate_lba: int, first_usable: int, last_usable: int,
                     disk_guid: bytes, entry_lba: int, entry_count: int, entry_size: int,
                     entries_crc: int) -> bytes:
    sec = bytearray(SECTOR)
    sec[0:8] = b"EFI PART"
    struct.pack_into("<I", sec, 8, 0x00010000)
    struct.pack_into("<I", sec, 12, 92)
    struct.pack_into("<I", sec, 16, 0)
    struct.pack_into("<I", sec, 20, 0)
    struct.pack_into("<Q", sec, 24, current_lba)
    struct.pack_into("<Q", sec, 32, alternate_lba)
    struct.pack_into("<Q", sec, 40, first_usable)
    struct.pack_into("<Q", sec, 48, last_usable)
    sec[56:72] = disk_guid
    struct.pack_into("<Q", sec, 72, entry_lba)
    struct.pack_into("<I", sec, 80, entry_count)
    struct.pack_into("<I", sec, 84, entry_size)
    struct.pack_into("<I", sec, 88, entries_crc)
    hcrc = crc32_bitwise(bytes(sec[:92]))
    struct.pack_into("<I", sec, 16, hcrc)
    return bytes(sec)


def build_gpt_disk(parts_specs: List[Tuple[int, str, int, int, int]],
                   total_sectors: int = TOTAL_SECTORS, disk_index: int = 4,
                   entry_count: int = ENTRY_COUNT, entry_size: int = ENTRY_SIZE,
                   first_usable: int = FIRST_USABLE) -> DiskModel:
    disk = DiskModel(total_sectors, disk_index=disk_index, sector_size=SECTOR)
    entry_sectors = (entry_count * entry_size + SECTOR - 1) // SECTOR
    backup_header_lba = total_sectors - 1
    backup_entries_lba = backup_header_lba - entry_sectors
    last_usable = backup_entries_lba - 1
    primary_entries_lba = 2

    table = bytearray(entry_count * entry_size)
    for idx, name, first_lba, last_lba, attrs in parts_specs:
        if idx < 0 or idx >= entry_count:
            raise BootError("bad partition index")
        if first_lba > last_lba or first_lba < first_usable or last_lba > last_usable:
            raise BootError("partition LBA outside usable area: " + name)
        off = idx * entry_size
        table[off:off + 16] = bytes([0xAB, idx & 0xFF]) + b"\x00" * 14
        table[off + 16:off + 32] = bytes([0xCD, idx & 0xFF]) + b"\x00" * 14
        struct.pack_into("<QQQ", table, off + 32, first_lba, last_lba, attrs)
        nm = name.encode("utf-16le")[:72]
        table[off + 56:off + 56 + len(nm)] = nm

    entries_raw = bytearray(entry_sectors * SECTOR)
    entries_raw[:len(table)] = table
    entries_crc = crc32_bitwise(bytes(table))
    disk_guid = bytes(range(16))
    primary_hdr = build_gpt_header(1, backup_header_lba, first_usable, last_usable,
                                   disk_guid, primary_entries_lba, entry_count, entry_size, entries_crc)
    backup_hdr = build_gpt_header(backup_header_lba, 1, first_usable, last_usable,
                                  disk_guid, backup_entries_lba, entry_count, entry_size, entries_crc)

    mbr = bytearray(SECTOR)
    mbr[446 + 4] = 0xEE
    mbr[510] = 0x55
    mbr[511] = 0xAA
    disk.sectors[0] = mbr
    disk.sectors[1] = bytearray(primary_hdr)
    for i in range(entry_sectors):
        disk.sectors[primary_entries_lba + i] = bytearray(entries_raw[i * SECTOR:(i + 1) * SECTOR])
    disk.sectors[backup_header_lba] = bytearray(backup_hdr)
    for i in range(entry_sectors):
        disk.sectors[backup_entries_lba + i] = bytearray(entries_raw[i * SECTOR:(i + 1) * SECTOR])
    return disk


def parse_header_sector(sector: bytes, sector_size: int, label: str) -> Dict:
    if len(sector) < sector_size or sector_size < 512:
        raise BootError(label + ": sector buffer invalid")
    if sector[0:8] != b"EFI PART":
        raise BootError(label + ": bad GPT signature (expected EFI PART)")
    revision = struct.unpack_from("<I", sector, 8)[0]
    if revision != 0x00010000:
        raise BootError(label + ": unsupported GPT revision 0x%08X" % revision)
    header_size = struct.unpack_from("<I", sector, 12)[0]
    if header_size < 92 or header_size > sector_size:
        raise BootError(label + ": invalid GPT header size %d" % header_size)
    stored_crc = struct.unpack_from("<I", sector, 16)[0]
    cur = struct.unpack_from("<Q", sector, 24)[0]
    alt = struct.unpack_from("<Q", sector, 32)[0]
    first_usable = struct.unpack_from("<Q", sector, 40)[0]
    last_usable = struct.unpack_from("<Q", sector, 48)[0]
    disk_guid = sector[56:72]
    entry_lba = struct.unpack_from("<Q", sector, 72)[0]
    entry_count = struct.unpack_from("<I", sector, 80)[0]
    entry_size = struct.unpack_from("<I", sector, 84)[0]
    stored_entry_crc = struct.unpack_from("<I", sector, 88)[0]
    if entry_count < 1 or entry_count > 4096:
        raise BootError(label + ": invalid partition entry count %d" % entry_count)
    if entry_size < 128 or entry_size > 4096 or entry_size % 128 != 0:
        raise BootError(label + ": invalid partition entry size %d" % entry_size)
    copy = bytearray(sector[:header_size])
    copy[16:20] = b"\x00\x00\x00\x00"
    computed_crc = crc32_bitwise(bytes(copy))
    if computed_crc != stored_crc:
        raise BootError(label + ": GPT header CRC32 mismatch (stored=0x%08X computed=0x%08X)" % (stored_crc, computed_crc))
    return {
        "sector": bytes(sector[:sector_size]),
        "header_size": header_size,
        "stored_header_crc": stored_crc,
        "computed_header_crc": computed_crc,
        "current_lba": cur,
        "alternate_lba": alt,
        "first_usable": first_usable,
        "last_usable": last_usable,
        "disk_guid": disk_guid,
        "entry_lba": entry_lba,
        "entry_count": entry_count,
        "entry_size": entry_size,
        "stored_entry_crc": stored_entry_crc,
    }


def load_and_validate_gpt(disk: DiskModel, disk_index: int) -> GptInfo:
    s = disk.sector_size
    total = disk.total_sectors
    if total < 68:
        raise BootError("Disk too small to hold a GPT")
    mbr = disk.read_bytes(0, s)
    if mbr[510] != 0x55 or mbr[511] != 0xAA:
        raise BootError("Protective MBR signature 0x55AA missing")
    if not any(mbr[446 + i * 16 + 4] == 0xEE for i in range(4)):
        raise BootError("Protective MBR partition type 0xEE missing")

    p = parse_header_sector(disk.read_bytes(s, s), s, "Primary GPT")
    if p["current_lba"] != 1:
        raise BootError("Primary GPT CurrentLba must be 1")
    if p["alternate_lba"] != total - 1:
        raise BootError("Primary GPT AlternateLba mismatch")
    if p["first_usable"] < 2 or p["last_usable"] < p["first_usable"] or p["last_usable"] >= p["alternate_lba"]:
        raise BootError("Primary GPT usable LBA range invalid")
    if p["entry_lba"] < 2:
        raise BootError("Primary GPT PartitionEntryLba invalid")
    table_bytes_long = p["entry_count"] * p["entry_size"]
    if table_bytes_long > 16 * 1024 * 1024:
        raise BootError("Partition entry table too large")
    table_bytes = table_bytes_long
    entry_sectors = (table_bytes + s - 1) // s
    if p["entry_lba"] + entry_sectors > p["first_usable"]:
        raise BootError("Primary GPT entry array overlaps first usable LBA")
    raw_entry_bytes = entry_sectors * s
    p_entries = disk.read_bytes(p["entry_lba"] * s, raw_entry_bytes)
    p_entry_crc = crc32_bitwise(p_entries[:table_bytes])
    if p_entry_crc != p["stored_entry_crc"]:
        raise BootError("Primary GPT entry array CRC32 mismatch (stored=0x%08X computed=0x%08X)" % (p["stored_entry_crc"], p_entry_crc))

    b = parse_header_sector(disk.read_bytes(p["alternate_lba"] * s, s), s, "Backup GPT")
    if b["current_lba"] != p["alternate_lba"]:
        raise BootError("Backup GPT CurrentLba mismatch")
    if b["alternate_lba"] != 1:
        raise BootError("Backup GPT AlternateLba must be 1")
    if b["entry_count"] != p["entry_count"] or b["entry_size"] != p["entry_size"]:
        raise BootError("Backup GPT entry geometry differs from Primary")
    if b["first_usable"] != p["first_usable"] or b["last_usable"] != p["last_usable"]:
        raise BootError("Backup GPT usable LBA range differs from Primary")
    if b["disk_guid"] != p["disk_guid"]:
        raise BootError("Backup GPT DiskGUID differs from Primary")
    if b["entry_lba"] <= b["last_usable"] or b["entry_lba"] + entry_sectors > b["current_lba"]:
        raise BootError("Backup GPT entry array outside backup area")
    b_entries = disk.read_bytes(b["entry_lba"] * s, raw_entry_bytes)
    b_entry_crc = crc32_bitwise(b_entries[:table_bytes])
    if b_entry_crc != b["stored_entry_crc"]:
        raise BootError("Backup GPT entry array CRC32 mismatch (stored=0x%08X computed=0x%08X)" % (b["stored_entry_crc"], b_entry_crc))
    if p_entry_crc != b_entry_crc:
        raise BootError("Primary and Backup GPT entry array CRC32 differ")
    if p_entries[:table_bytes] != b_entries[:table_bytes]:
        for i in range(table_bytes):
            if p_entries[i] != b_entries[i]:
                raise BootError("Primary and Backup GPT entry arrays are not identical at byte %d" % i)

    info = GptInfo()
    info.disk_index = disk_index
    info.sector_size = s
    info.total_sectors = total
    info.entry_sectors = entry_sectors
    info.table_bytes = table_bytes
    p["computed_entry_crc"] = p_entry_crc
    b["computed_entry_crc"] = b_entry_crc
    info.primary = p
    info.backup = b
    info.primary_entries_raw = p_entries
    info.backup_entries_raw = b_entries

    entry_size = p["entry_size"]
    count = table_bytes // entry_size
    for i in range(count):
        off = i * entry_size
        if all(x == 0 for x in p_entries[off:off + 16]):
            continue
        first_lba, last_lba, attrs = struct.unpack_from("<QQQ", p_entries, off + 32)
        if first_lba > last_lba:
            raise BootError("Partition %d: firstLba > lastLba" % i)
        if first_lba < p["first_usable"] or last_lba > p["last_usable"]:
            raise BootError("Partition %d: LBA range outside usable area" % i)
        raw_name = p_entries[off + 56:off + 56 + 72].decode("utf-16le", errors="replace")
        nul = raw_name.find("\x00")
        if nul >= 0:
            raw_name = raw_name[:nul]
        if raw_name:
            if any(existing.name == raw_name for existing in info.parts):
                raise BootError("Duplicate partition name: " + raw_name)
        info.parts.append(Part(i, off, raw_name, first_lba, last_lba, attrs))

    ba = info.find("boot_a")
    bb = info.find("boot_b")
    if ba is not None and bb is not None:
        if not (ba.last_lba < bb.first_lba or bb.last_lba < ba.first_lba):
            raise BootError("boot_a and boot_b partition ranges overlap")
    return info


def validate_eligible_target(info: GptInfo) -> None:
    if info.disk_index == 0:
        raise BootError("Hard guard: PhysicalDrive0 is forbidden")
    if info.has_forbidden():
        raise BootError("Hard guard: disk contains protected partition names (WIN11/userdata/unixnu-*/WINESP/WINPE)")
    ba = info.find("boot_a")
    bb = info.find("boot_b")
    if ba is None or bb is None:
        raise BootError("Target disk must contain both boot_a and boot_b")
    if ba.byte_size(info.sector_size) < 4096 or bb.byte_size(info.sector_size) < 4096:
        raise BootError("boot_a/boot_b partition smaller than one sector")
    if not (ba.last_lba < bb.first_lba or bb.last_lba < ba.first_lba):
        raise BootError("boot_a and boot_b overlap")


def make_change(p: Part, new_ab: int) -> Dict:
    return {
        "part": p,
        "old_attributes": p.attributes,
        "old_ab": p.ab_byte,
        "new_ab": new_ab,
        "new_attributes": set_ab_byte(p.attributes, new_ab),
    }


def android_direct_mode(info: GptInfo, sync_all_ab: bool = False, direct_slot_a: bool = False) -> bool:
    boot_a = info.find("boot_a")
    boot_b = info.find("boot_b")
    if boot_a is None or boot_b is None:
        raise BootError("Required partition missing: boot_a/boot_b")
    if direct_slot_a or sync_all_ab:
        return True
    return ab_active(boot_a.ab_byte) and not ab_active(boot_b.ab_byte)


def plan_android_changes(info: GptInfo, sync_all_ab: bool = False,
                         direct_slot_a: bool = False) -> List[Dict]:
    boot_a = info.find("boot_a")
    boot_b = info.find("boot_b")
    if boot_a is None or boot_b is None:
        raise BootError("Required partition missing: boot_a/boot_b")
    changes: List[Dict] = []

    def add_if_different(p: Part, target_ab: int) -> None:
        if p.ab_byte != target_ab:
            changes.append(make_change(p, target_ab))

    if android_direct_mode(info, sync_all_ab, direct_slot_a):
        # Direct slot _a state (explicit --direct-slot-a / --sync-all-ab, or
        # split-slot heal when boot_a is already the active slot).
        add_if_different(boot_a, AB_ANDROID_BOOT_A)
        add_if_different(boot_b, AB_ANDROID_BOOT_B)
        for p in info.parts:
            if p.index in (boot_a.index, boot_b.index):
                continue
            if p.name.endswith("_a"):
                add_if_different(p, AB_ANDROID_BOOT_A)
            elif p.name.endswith("_b"):
                add_if_different(p, AB_ANDROID_BOOT_B)
    else:
        # Qualcomm Native XBL Rollback: boot_b active=1 tries=0 successful=0
        # (0x07), boot_a valid inactive fallback (0x7B). If boot_b is ALREADY
        # 0x07 and boot_a is ALREADY valid fallback (0x7A/0x7B), leave empty
        # so the caller skips the GPT write entirely (NO-OP fast path).
        if not is_native_rollback_satisfied(boot_a, boot_b):
            add_if_different(boot_a, AB_FALLBACK_BOOT_A)
            add_if_different(boot_b, AB_ROLLBACK_BOOT_B)
    changes.sort(key=lambda c: c["part"].index)
    return changes


def plan_macos_changes(info: GptInfo, tries: int = 1, sync_all_ab: bool = False) -> List[Dict]:
    boot_a = info.find("boot_a")
    boot_b = info.find("boot_b")
    if boot_a is None or boot_b is None:
        raise BootError("Required partition missing: boot_a/boot_b")
    one_shot = ab_one_shot_boot_b(tries)
    changes = [make_change(boot_a, AB_FALLBACK_BOOT_A), make_change(boot_b, one_shot)]
    if sync_all_ab:
        for p in info.parts:
            if p.index in (boot_a.index, boot_b.index):
                continue
            if p.name.endswith("_a"):
                changes.append(make_change(p, AB_FALLBACK_BOOT_A))
            elif p.name.endswith("_b"):
                changes.append(make_change(p, one_shot))
    changes.sort(key=lambda c: c["part"].index)
    return changes


def build_updated_header(old_sector: bytes, header_size: int, new_entry_crc: int) -> Tuple[bytes, int]:
    sec = bytearray(old_sector)
    struct.pack_into("<I", sec, 88, new_entry_crc)
    sec[16:20] = b"\x00\x00\x00\x00"
    crc = crc32_bitwise(bytes(sec[:header_size]))
    struct.pack_into("<I", sec, 16, crc)
    return bytes(sec), crc


def prepare_gpt_update(info: GptInfo, changes: List[Dict]) -> Dict:
    new_p = bytearray(info.primary_entries_raw)
    new_b = bytearray(info.backup_entries_raw)
    for ch in changes:
        p = ch["part"]
        old_attr = struct.unpack_from("<Q", info.primary_entries_raw, p.entry_offset + 48)[0]
        if old_attr != ch["old_attributes"]:
            raise BootError("Attribute drift for %s before planning" % p.name)
        new_attr = ch["new_attributes"]
        if get_ab_byte(new_attr) != ch["new_ab"]:
            raise BootError("Internal error: A/B byte mismatch for %s" % p.name)
        if (old_attr & ~(0xFF << 48)) != (new_attr & ~(0xFF << 48)):
            raise BootError("Internal error: bits outside 48..55 would change for %s" % p.name)
        struct.pack_into("<Q", new_p, p.entry_offset + 48, new_attr)
        struct.pack_into("<Q", new_b, p.entry_offset + 48, new_attr)
        for b in range(8):
            before = info.primary_entries_raw[p.entry_offset + 48 + b]
            after = new_p[p.entry_offset + 48 + b]
            after_b = new_b[p.entry_offset + 48 + b]
            if b == 6:
                if after != ch["new_ab"] or after_b != ch["new_ab"]:
                    raise BootError("Internal error: attr byte patch mismatch for %s" % p.name)
            elif before != after or before != after_b:
                raise BootError("Internal error: bits outside 48..55 changed for %s" % p.name)
    new_entry_crc = crc32_bitwise(bytes(new_p[:info.table_bytes]))
    new_p_hdr, new_p_crc = build_updated_header(info.primary["sector"], info.primary["header_size"], new_entry_crc)
    new_b_hdr, new_b_crc = build_updated_header(info.backup["sector"], info.backup["header_size"], new_entry_crc)
    return {
        "changes": changes,
        "new_primary_entries_raw": bytes(new_p),
        "new_backup_entries_raw": bytes(new_b),
        "new_primary_header_sector": new_p_hdr,
        "new_backup_header_sector": new_b_hdr,
        "new_entry_array_crc": new_entry_crc,
        "new_primary_header_crc": new_p_crc,
        "new_backup_header_crc": new_b_crc,
    }


def write_gpt_update(disk: DiskModel, info: GptInfo, upd: Dict,
                     writable: bool = True, unbuffered: bool = True) -> None:
    if info.disk_index == 0 or disk.disk_index == 0:
        raise BootError("Hard guard: refusing GPT write to PhysicalDrive0")
    if not writable or not unbuffered or not disk.writable or not disk.unbuffered:
        raise BootError("Refusing GPT write: raw disk handle is not writable unbuffered")
    s = disk.sector_size
    entry_raw_bytes = info.entry_sectors * s
    assert len(upd["new_backup_entries_raw"]) == entry_raw_bytes
    assert len(upd["new_primary_entries_raw"]) == entry_raw_bytes
    assert len(upd["new_backup_header_sector"]) == s
    assert len(upd["new_primary_header_sector"]) == s
    # Order MUST match C# WriteGptUpdate:
    # backup entries -> backup header -> flush -> primary entries -> primary header -> flush
    disk.write_bytes(info.backup["entry_lba"] * s, upd["new_backup_entries_raw"])
    disk.write_bytes(info.backup["current_lba"] * s, upd["new_backup_header_sector"])
    disk.flush()
    disk.write_bytes(info.primary["entry_lba"] * s, upd["new_primary_entries_raw"])
    disk.write_bytes(1 * s, upd["new_primary_header_sector"])
    disk.flush()


def verify_gpt_after_write(after: GptInfo, before: GptInfo, upd: Dict) -> None:
    if after.primary["computed_header_crc"] != upd["new_primary_header_crc"]:
        raise BootError("Post-write Primary GPT header CRC32 mismatch")
    if after.backup["computed_header_crc"] != upd["new_backup_header_crc"]:
        raise BootError("Post-write Backup GPT header CRC32 mismatch")
    if after.primary["stored_header_crc"] != upd["new_primary_header_crc"]:
        raise BootError("Post-write Primary GPT stored header CRC32 mismatch")
    if after.backup["stored_header_crc"] != upd["new_backup_header_crc"]:
        raise BootError("Post-write Backup GPT stored header CRC32 mismatch")
    if after.primary["computed_entry_crc"] != upd["new_entry_array_crc"]:
        raise BootError("Post-write Primary GPT entry array CRC32 mismatch")
    if after.backup["computed_entry_crc"] != upd["new_entry_array_crc"]:
        raise BootError("Post-write Backup GPT entry array CRC32 mismatch")
    if after.primary["sector"][:after.primary["header_size"]] != upd["new_primary_header_sector"][:after.primary["header_size"]]:
        raise BootError("Post-write Primary GPT header bytes differ")
    if after.backup["sector"][:after.backup["header_size"]] != upd["new_backup_header_sector"][:after.backup["header_size"]]:
        raise BootError("Post-write Backup GPT header bytes differ")
    changed_idx = set()
    for ch in upd["changes"]:
        p_after = after.by_index(ch["part"].index)
        if p_after is None:
            raise BootError("Post-write partition disappeared: " + ch["part"].name)
        if p_after.attributes != ch["new_attributes"]:
            raise BootError("Post-write attribute mismatch for " + ch["part"].name)
        if p_after.ab_byte != ch["new_ab"]:
            raise BootError("Post-write A/B byte mismatch for " + ch["part"].name)
        changed_idx.add(ch["part"].index)
    for p_old in before.parts:
        p_new = after.by_index(p_old.index)
        if p_new is None:
            raise BootError("Post-write partition missing: " + p_old.name)
        if p_old.index not in changed_idx and p_new.attributes != p_old.attributes:
            raise BootError("Post-write unexpected attribute change on " + p_old.name)


def assert_boot_b_payload_range(disk_index: int, offset: int, length: int,
                                boot_b_start: int, boot_b_end: int,
                                boot_a_start: int, boot_a_end: int) -> None:
    if disk_index == 0:
        raise BootError("Hard guard: PhysicalDrive0 (Disk0) is forbidden for any write")
    if length <= 0 or offset < boot_b_start or offset + length > boot_b_end:
        raise BootError("Hard guard: write [%d, %d) outside boot_b [%d, %d)" % (offset, offset + length, boot_b_start, boot_b_end))
    overlaps_boot_a = not (offset + length <= boot_a_start or offset >= boot_a_end)
    if overlaps_boot_a:
        raise BootError("Hard guard: write [%d, %d) overlaps boot_a [%d, %d)" % (offset, offset + length, boot_a_start, boot_a_end))


def validate_image(data: Optional[bytes], expected_sha: str, max_bytes: int, sector_size: int) -> Dict:
    if data is None:
        raise BootError("Boot image path is empty")
    size = len(data)
    if size < 4096:
        raise BootError("Boot image too small: %d bytes (minimum 4096)" % size)
    if size > max_bytes:
        raise BootError("Boot image too large: %d bytes > boot_b size %d bytes" % (size, max_bytes))
    if data[:8] != b"ANDROID!":
        raise BootError("Boot image magic mismatch: expected ANDROID! at offset 0")
    actual = sha256_hex(data)
    if actual.lower() != expected_sha.lower():
        raise BootError("Boot image SHA-256 mismatch: got %s, expected %s" % (actual, expected_sha))
    padded = ((size + sector_size - 1) // sector_size) * sector_size
    return {"data": data, "size": size, "padded_size": padded, "sha256": actual}


def write_boot_b_payload(disk: DiskModel, info: GptInfo, boot_b: Part, boot_a: Part,
                         img: Dict, corrupt_write: bool = False) -> None:
    if info.disk_index == 0 or disk.disk_index == 0:
        raise BootError("Hard guard: refusing payload write to PhysicalDrive0")
    if not disk.writable or not disk.unbuffered:
        raise BootError("Refusing payload write: raw handle is not writable unbuffered")
    s = disk.sector_size
    boot_a_start = boot_a.byte_offset(s)
    boot_a_end = boot_a.byte_end(s)
    boot_b_start = boot_b.byte_offset(s)
    boot_b_end = boot_b.byte_end(s)
    offset = boot_b_start
    expected_padded = ((img["size"] + s - 1) // s) * s
    if img["padded_size"] != expected_padded:
        raise BootError("Internal error: padded size mismatch")
    assert_boot_b_payload_range(info.disk_index, offset, img["padded_size"], boot_b_start, boot_b_end, boot_a_start, boot_a_end)
    chunk_max = (1024 * 1024 // s) * s
    data = img["data"]
    src_pos = 0
    dst = offset
    while src_pos < img["size"]:
        want = min(chunk_max, img["size"] - src_pos)
        aligned = ((want + s - 1) // s) * s
        chunk = bytearray(aligned)
        chunk[:want] = data[src_pos:src_pos + want]
        if corrupt_write and src_pos + want >= img["size"]:
            chunk[0] ^= 0x5A
        assert_boot_b_payload_range(info.disk_index, dst, aligned, boot_b_start, boot_b_end, boot_a_start, boot_a_end)
        disk.write_bytes(dst, bytes(chunk))
        src_pos += want
        dst += aligned
    disk.flush()


def readback_boot_b_sha256(disk: DiskModel, info: GptInfo, boot_b: Part, img: Dict) -> str:
    s = disk.sector_size
    boot_b_start = boot_b.byte_offset(s)
    boot_b_end = boot_b.byte_end(s)
    chunk_max = (1024 * 1024 // s) * s
    h = hashlib.sha256()
    consumed = 0
    while consumed < img["padded_size"]:
        want = min(chunk_max, img["padded_size"] - consumed)
        pos = boot_b_start + consumed
        if pos < boot_b_start or pos + want > boot_b_end:
            raise BootError("Readback range outside boot_b")
        buf = disk.read_bytes(pos, want)
        take = 0
        if consumed < img["size"]:
            take = min(want, img["size"] - consumed)
            h.update(buf[:take])
        for z in range(take, want):
            if buf[z] != 0:
                raise BootError("Readback padding non-zero at boot_b byte %d" % (consumed + z))
        consumed += want
    return h.hexdigest()


def simulate_to_android(disk: DiskModel, disk_index: int = 4, dry_run: bool = False,
                        sync_all_ab: bool = False, direct_slot_a: bool = False,
                        no_reboot: bool = False,
                        writable: bool = True, unbuffered: bool = True) -> Dict:
    info = load_and_validate_gpt(disk, disk_index)
    validate_eligible_target(info)
    direct_mode = android_direct_mode(info, sync_all_ab, direct_slot_a)
    changes = plan_android_changes(info, sync_all_ab, direct_slot_a)
    if len(changes) == 0:
        # NO-OP fast path: target state already satisfied -> zero GPT writes.
        return {
            "wrote": False, "no_op": True, "direct_mode": direct_mode,
            "upd": None, "changes": changes, "info": info, "before": info, "after": info,
            "dry_run": dry_run, "rebooted": (not dry_run and not no_reboot),
        }
    upd = prepare_gpt_update(info, changes)
    if dry_run:
        return {
            "wrote": False, "no_op": False, "direct_mode": direct_mode,
            "upd": upd, "changes": changes, "info": info, "rebooted": False, "dry_run": True,
        }
    write_gpt_update(disk, info, upd, writable=writable, unbuffered=unbuffered)
    after = load_and_validate_gpt(disk, disk_index)
    verify_gpt_after_write(after, info, upd)
    return {
        "wrote": True, "no_op": False, "direct_mode": direct_mode,
        "upd": upd, "changes": changes, "before": info, "after": after,
        "rebooted": (not no_reboot), "dry_run": False,
    }


def simulate_to_macos(disk: DiskModel, image_bytes: Optional[bytes], expected_sha: str,
                      tries: int = 1, sync_all_ab: bool = False, dry_run: bool = False,
                      corrupt_write: bool = False, no_reboot: bool = False,
                      disk_index: int = 4, writable: bool = True, unbuffered: bool = True) -> Dict:
    info = load_and_validate_gpt(disk, disk_index)
    validate_eligible_target(info)
    boot_a = info.find("boot_a")
    boot_b = info.find("boot_b")
    assert boot_a is not None and boot_b is not None
    one_shot = ab_one_shot_boot_b(tries)
    s = disk.sector_size
    boot_a_start = boot_a.byte_offset(s)
    boot_a_end = boot_a.byte_end(s)
    boot_b_start = boot_b.byte_offset(s)
    boot_b_end = boot_b.byte_end(s)
    img = validate_image(image_bytes, expected_sha, boot_b.byte_size(s), s)
    assert_boot_b_payload_range(disk_index, boot_b_start, img["padded_size"], boot_b_start, boot_b_end, boot_a_start, boot_a_end)
    changes = plan_macos_changes(info, tries, sync_all_ab)
    upd = prepare_gpt_update(info, changes)
    if dry_run:
        return {"wrote": False, "upd": upd, "info": info, "img": img, "one_shot": one_shot, "rebooted": False}
    write_boot_b_payload(disk, info, boot_b, boot_a, img, corrupt_write=corrupt_write)
    readback_sha = readback_boot_b_sha256(disk, info, boot_b, img)
    if readback_sha.lower() != expected_sha.lower():
        raise BootError("boot_b READBACK SHA-256 MISMATCH: got %s, expected %s; ABORTING without updating GPT or rebooting" % (readback_sha, expected_sha))
    write_gpt_update(disk, info, upd, writable=writable, unbuffered=unbuffered)
    after = load_and_validate_gpt(disk, disk_index)
    verify_gpt_after_write(after, info, upd)
    final_sha = readback_boot_b_sha256(disk, after, boot_b, img)
    if final_sha.lower() != expected_sha.lower():
        raise BootError("Final boot_b SHA-256 re-check mismatch: " + final_sha)
    return {
        "wrote": True, "upd": upd, "before": info, "after": after, "img": img,
        "readback_sha": readback_sha, "final_sha": final_sha, "one_shot": one_shot,
        "rebooted": (not no_reboot),
    }


# =============================================================================
# Static verification of CaihongBootSwitch.cs
# =============================================================================

ALLOWED_USINGS = {
    "System",
    "System.Collections.Generic",
    "System.Globalization",
    "System.IO",
    "System.Runtime.InteropServices",
    "System.Security.Cryptography",
    "System.Security.Principal",
    "System.Text",
}


def verify_csharp(chk: Checker, path: Path) -> Tuple[bool, str, str]:
    sec = "FILES / ENCODING"
    chk.section(sec)
    exists = path.is_file()
    chk.check(sec, exists, "%s exists" % path.name, str(path))
    if not exists:
        return False, "", ""
    raw_bytes = path.read_bytes()
    try:
        src = raw_bytes.decode("utf-8")
        chk.check(sec, True, "C# source is valid UTF-8", "%d bytes" % len(raw_bytes))
    except UnicodeDecodeError as e:
        chk.check(sec, False, "C# source is valid UTF-8", str(e))
        return False, "", ""
    chk.check(sec, b"\x00" not in raw_bytes, "No NUL bytes in C# source")
    non_ascii = [i for i, ch in enumerate(src) if ord(ch) > 127]
    chk.check(sec, len(non_ascii) == 0, "C# source is pure ASCII (csc /noconfig codepage safe)",
              ("%d non-ASCII chars" % len(non_ascii)) if non_ascii else "")
    chk.check(sec, len(raw_bytes) >= 40000, "C# source is substantial", "%d bytes, %d lines" % (len(raw_bytes), src.count("\n") + 1))

    sec = "C# LEXER / BALANCE"
    chk.section(sec)
    masked, string_count, lex_errors = lex_csharp(src)
    chk.check(sec, len(lex_errors) == 0, "Strings / chars / comments terminate cleanly",
              "; ".join(lex_errors[:6]) if lex_errors else "%d string literals" % string_count)
    bal_errors = bracket_analysis(masked)
    chk.check(sec, len(bal_errors) == 0, "() [] {} balanced (comments/strings masked)",
              "; ".join(bal_errors[:6]) if bal_errors else "all brackets matched")

    sec = "C# 5.0 COMPATIBILITY (csc.exe 4.0.30319 / .NET 4.0)"
    chk.section(sec)
    raw_c6 = [
        ("interpolated string ($\")", r'\$@?"|\$@"|@\$"'),
        ("arrow token (=>)", r"=>"),
        ("null-coalescing (??)", r"\?\?"),
        ("null-conditional (?. or ?[)", r"\?\.|\?\["),
    ]
    for label, pat in raw_c6:
        hits = [m.start() for m in re.finditer(pat, src)]
        chk.check(sec, len(hits) == 0, "Raw source free of %s" % label,
                  ("found %d at lines %s" % (len(hits), [src[:h].count("\n") + 1 for h in hits[:4]])) if hits else "")

    masked_no_params = mask_param_lists(masked)
    c6_patterns = [
        ("nameof(...)", r"\bnameof\s*\(", masked),
        ("using static", r"\busing\s+static\b", masked),
        ("async / await", r"\b(?:async|await)\b", masked),
        ("inline out variable declaration", r"\bout\s+(?:var|int|long|bool|string|double|float|uint|ulong|ushort|short|byte|object|Guid)\s+[A-Za-z_]\w*", masked_no_params),
        ("catch filter / when(", r"\bwhen\s*\(", masked),
        ("pattern matching is not", r"\bis\s+not\b", masked),
        ("target-typed new()", r"\bnew\s*\(\s*\)", masked),
        ("records", r"\brecord\s+[A-Z]", masked),
        ("init accessor", r"\binit\s*;", masked),
        ("??= operator", r"\?\?=", masked),
        ("switch expression", r"\bswitch\s*\{", masked),
        ("range operator digits..digits", r"\d+\s*\.\.\s*\d+", masked),
        ("index from end [^", r"\[\s*\^", masked),
        ("tuple type", r"\(\s*(?:int|string|bool|double|float|uint|long)\s+\w+\s*,\s*(?:int|string|bool|double|float|uint|long)\s+\w+\s*\)", masked_no_params),
        ("out _ discard", r"\bout\s+_", masked),
        ("throw expression ?? throw", r"\?\?\s*throw\b", masked),
        ("auto-property initializer", r"\{\s*get;\s*set;\s*\}\s*=", masked),
        ("index initializer [key] =", r"\[\s*\"[^\"]+\"\s*\]\s*=", masked),
        ("default literal", r"return\s+default\s*;", masked),
        ("global using", r"\bglobal\s+using\b", masked),
        ("local functions / static lambda token", r"\bstatic\s+=>|\bvar\s+\w+\s*=\s*\(", masked),
    ]
    for label, pat, hay in c6_patterns:
        hits = re.findall(pat, hay)
        chk.check(sec, len(hits) == 0, "Forbidden C# 6+ feature absent: " + label,
                  ("found %d: %s" % (len(hits), hits[:3])) if hits else "")

    # mscorlib-only build: no System.dll / System.Core.dll dependencies
    usings = re.findall(r"^\s*using\s+([\w\.]+)\s*;", masked, re.M)
    bad_usings = [u for u in usings if u not in ALLOWED_USINGS]
    chk.check(sec, len(bad_usings) == 0, "Only mscorlib usings (no System.dll / System.Core.dll)",
              "unexpected: %s" % bad_usings if bad_usings else ", ".join(sorted(set(usings))))
    for forbidden_dep in ("System.Diagnostics", "ProcessStartInfo", "Process.Start", "System.Linq", "System.Windows.Forms", "System.Drawing"):
        chk.check(sec, forbidden_dep not in masked, "No dependency token: " + forbidden_dep)

    compile_hdr = [
        ("Framework64 csc.exe path", r"Microsoft\.NET\\Framework64\\v4\.0\.30319\\csc\.exe"),
        ("csc /noconfig", r"/noconfig"),
        ("csc /target:exe", r"/target:exe"),
        ("csc /optimize+", r"/optimize\+"),
        ("csc /r:mscorlib.dll", r"/r:mscorlib\.dll"),
        ("version 1.1.0 in header", r"Version 1\.1\.0"),
    ]
    for label, pat in compile_hdr:
        chk.check(sec, re.search(pat, src) is not None, "Build header: " + label)

    sec = "WIN32 P/INVOKE / CONSTANTS / CLI"
    chk.section(sec)
    required_pinvoke = {
        "CreateFileW": r"extern\s+IntPtr\s+CreateFileW\s*\(\s*string\s+lpFileName\s*,\s*uint\s+dwDesiredAccess\s*,\s*uint\s+dwShareMode\s*,\s*IntPtr\s+lpSecurityAttributes\s*,\s*uint\s+dwCreationDisposition\s*,\s*uint\s+dwFlagsAndAttributes\s*,\s*IntPtr\s+hTemplateFile\s*\)",
        "DeviceIoControl": r"extern\s+bool\s+DeviceIoControl\s*\(\s*IntPtr\s+hDevice\s*,\s*uint\s+dwIoControlCode\s*,\s*IntPtr\s+lpInBuffer\s*,\s*uint\s+nInBufferSize\s*,\s*IntPtr\s+lpOutBuffer\s*,\s*uint\s+nOutBufferSize\s*,\s*out\s+uint\s+lpBytesReturned\s*,\s*IntPtr\s+lpOverlapped\s*\)",
        "SetFilePointerEx": r"extern\s+bool\s+SetFilePointerEx\s*\(\s*IntPtr\s+hFile\s*,\s*long\s+liDistanceToMove\s*,\s*out\s+long\s+lpNewFilePointer\s*,\s*uint\s+dwMoveMethod\s*\)",
        "ReadFile": r"extern\s+bool\s+ReadFile\s*\(\s*IntPtr\s+hFile\s*,\s*IntPtr\s+lpBuffer\s*,\s*uint\s+nNumberOfBytesToRead\s*,\s*out\s+uint\s+lpNumberOfBytesRead\s*,\s*IntPtr\s+lpOverlapped\s*\)",
        "WriteFile": r"extern\s+bool\s+WriteFile\s*\(\s*IntPtr\s+hFile\s*,\s*IntPtr\s+lpBuffer\s*,\s*uint\s+nNumberOfBytesToWrite\s*,\s*out\s+uint\s+lpNumberOfBytesWritten\s*,\s*IntPtr\s+lpOverlapped\s*\)",
        "FlushFileBuffers": r"extern\s+bool\s+FlushFileBuffers\s*\(\s*IntPtr\s+hFile\s*\)",
        "CloseHandle": r"extern\s+bool\s+CloseHandle\s*\(\s*IntPtr\s+hObject\s*\)",
        "VirtualAlloc": r"extern\s+IntPtr\s+VirtualAlloc\s*\(\s*IntPtr\s+lpAddress\s*,\s*UIntPtr\s+dwSize\s*,\s*uint\s+flAllocationType\s*,\s*uint\s+flProtect\s*\)",
        "VirtualFree": r"extern\s+bool\s+VirtualFree\s*\(\s*IntPtr\s+lpAddress\s*,\s*UIntPtr\s+dwSize\s*,\s*uint\s+dwFreeType\s*\)",
        "CreateProcessW": r"extern\s+bool\s+CreateProcessW\s*\(\s*string\s+lpApplicationName\s*,\s*StringBuilder\s+lpCommandLine\s*,\s*IntPtr\s+lpProcessAttributes\s*,\s*IntPtr\s+lpThreadAttributes\s*,\s*bool\s+bInheritHandles\s*,\s*uint\s+dwCreationFlags\s*,\s*IntPtr\s+lpEnvironment\s*,\s*string\s+lpCurrentDirectory\s*,\s*ref\s+STARTUPINFO\s+lpStartupInfo\s*,\s*out\s+PROCESS_INFORMATION\s+lpProcessInformation\s*\)",
    }
    for name, pat in required_pinvoke.items():
        chk.check(sec, re.search(pat, src) is not None, "P/Invoke signature: " + name)

    for struct_name in ("DISK_GEOMETRY_EX", "STARTUPINFO", "PROCESS_INFORMATION", "GptHeader", "GptPartition", "GptDisk", "AttrChange", "GptUpdate", "RawDisk", "ImageInfo"):
        chk.check(sec, re.search(r"(?:struct|class)\s+" + struct_name + r"\b", src) is not None, "Type defined: " + struct_name)

    const_checks = [
        ("ToolVersion 1.1.0", r'ToolVersion\s*=\s*"1\.1\.0"'),
        ("DefaultImagePath", r'DefaultImagePath\s*=\s*@"C:\\WinCaihong\\boot_imgs\\boot329_boot\.img"'),
        ("DefaultImageSha256 pinned", r'DefaultImageSha256\s*=\s*"50d96b71ab79ea3abd803b59430943c040050dcff824dfd1474b899925d408f8"'),
        ("VerifiedImageSize 2338816", r"VerifiedImageSize\s*=\s*2338816L"),
        ("DefaultLogPath", r'DefaultLogPath\s*=\s*@"C:\\WinCaihong\\CaihongBootSwitch\.log"'),
        ("AndroidBootMagic ANDROID!", r'AndroidBootMagic\s*=\s*"ANDROID!"'),
        ("ForbiddenDiskIndex = 0", r"ForbiddenDiskIndex\s*=\s*0\s*;"),
        ("MaxDiskIndex = 15", r"MaxDiskIndex\s*=\s*15\s*;"),
        ("FILE_FLAG_WRITE_THROUGH 0x80000000", r"FILE_FLAG_WRITE_THROUGH\s*=\s*0x80000000u"),
        ("FILE_FLAG_NO_BUFFERING 0x20000000", r"FILE_FLAG_NO_BUFFERING\s*=\s*0x20000000u"),
        ("GENERIC_READ 0x80000000", r"GENERIC_READ\s*=\s*0x80000000u"),
        ("GENERIC_WRITE 0x40000000", r"GENERIC_WRITE\s*=\s*0x40000000u"),
        ("IOCTL_DISK_GET_DRIVE_GEOMETRY_EX", r"IOCTL_DISK_GET_DRIVE_GEOMETRY_EX\s*=\s*0x000700A0u"),
        ("AbAndroidBootA 0x7F", r"AbAndroidBootA\s*=\s*0x7F\s*;"),
        ("AbAndroidBootB 0x01", r"AbAndroidBootB\s*=\s*0x01\s*;"),
        ("AbFallbackBootA 0x7B", r"AbFallbackBootA\s*=\s*0x7B\s*;"),
        ("AbRollbackBootB 0x07", r"AbRollbackBootB\s*=\s*0x07\s*;"),
        ("CRC32 polynomial 0xEDB88320", r"0xEDB88320u"),
        ("CRC32 init/xor 0xFFFFFFFF", r"0xFFFFFFFFu"),
        ("SetAbByte mask bits 48..55", r"attributes\s*&\s*~\(0xFFUL\s*<<\s*48\)"),
        ("SetAbByte shift 48", r"\(ulong\)ab\s*<<\s*48"),
        ("GetAbByte shift 48", r"\(attributes\s*>>\s*48\)\s*&\s*0xFFUL"),
        ("One-shot formula 0x03|0x04|tries<<3", r"\(byte\)\(0x03\s*\|\s*0x04\s*\|\s*\(\(tries\s*&\s*7\)\s*<<\s*3\)\)"),
        ("One-shot tries range 1..7", r"tries\s*<\s*1\s*\|\|\s*tries\s*>\s*7"),
    ]
    for label, pat in const_checks:
        chk.check(sec, re.search(pat, src) is not None, "Constant/pinned check: " + label)

    forbidden_names_present = all(('"%s"' % nm) in src for nm in ("WIN11", "WINESP", "WINPE", "userdata", "unixnu-boot", "unixnu-data", "unixnu-root"))
    chk.check(sec, forbidden_names_present, "Forbidden partition names list complete (WIN11/WINESP/WINPE/userdata/unixnu-*)")

    cli_flags = ["--inspect", "--to-android", "--to-macos", "--backup-boot-b", "--dry-run",
                 "--no-reboot", "--sync-all-ab", "--direct-slot-a", "--img", "--sha256",
                 "--tries", "--disk", "--backup-bytes", "--help", "--version"]
    missing_flags = [f for f in cli_flags if ('"%s"' % f) not in src]
    chk.check(sec, len(missing_flags) == 0, "CLI flags all present: " + ", ".join(cli_flags),
              "missing: %s" % missing_flags if missing_flags else "")
    chk.check(sec, "shutdown.exe" in src and "/r /t 2 /f" in src, "Reboot command shutdown.exe /r /t 2 /f present")
    chk.check(sec, '"EFI PART"' in src and "0x00010000u" in src, "GPT signature EFI PART + revision 1.0 present")

    sec = "STRUCTURAL SAFETY INVARIANTS"
    chk.section(sec)
    bodies: Dict[str, Tuple[str, str]] = {}
    for mname in (
        "RawDisk", "QueryGeometry", "ReadExact", "WriteExact", "Flush", "AllocAligned",
        "Crc32", "ParseGptHeaderSector", "LoadAndValidateGpt", "ParsePartitions",
        "RequirePartition", "FindTargetDisk", "ValidateEligibleTarget",
        "AddAttrChange", "AddAttrChangeIfDifferent", "IsValidFallbackBootA",
        "PlanAndroidChanges", "PlanMacosChanges", "BuildUpdatedHeaderSector",
        "PrepareGptUpdate", "WriteGptUpdate", "VerifyGptAfterWrite", "AssertBootBPayloadRange",
        "WriteBootBPayload", "ReadbackBootBSha256", "ValidateImageFile", "ResolveExpectedSha256",
        "IsForbiddenPartitionName", "IsAndroidBootMagic", "NormalizeSha256", "IsAdministrator",
        "RequireAdministrator", "PrintImageInspect", "PrintInspectDetail", "PrintPartitionLine", "PrintPlan",
        "PrintWriteLbas", "TriggerReboot", "LogLine", "RunInspect", "RunToAndroid",
        "RunToMacos", "RunBackupBootB", "Main",
    ):
        mb, rb = method_body(masked, src, mname)
        bodies[mname] = (mb, rb)
        chk.check(sec, len(mb) > 0, "Method body extracted: " + mname)

    def body(name: str) -> str:
        return bodies[name][0]

    def raw_body(name: str) -> str:
        return bodies[name][1]

    # RawDisk unbuffered flags + alignment
    rd = body("RawDisk")
    chk.check(sec, "FILE_FLAG_WRITE_THROUGH | FILE_FLAG_NO_BUFFERING" in rd, "RawDisk uses FILE_FLAG_WRITE_THROUGH | FILE_FLAG_NO_BUFFERING when unbuffered")
    chk.check(sec, "GENERIC_WRITE" in rd and "GENERIC_READ" in rd, "RawDisk requests GENERIC_READ and opt-in GENERIC_WRITE")
    chk.check(sec, "QueryGeometry();" in rd and "DeviceIoControl(Handle, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX" in body("QueryGeometry"), "RawDisk queries disk geometry via IOCTL_DISK_GET_DRIVE_GEOMETRY_EX in QueryGeometry()")
    re_b = body("ReadExact")
    we_b = body("WriteExact")
    chk.check(sec, "(byteOffset % (long)SectorSize) != 0L" in re_b and "(count % SectorSize) != 0" in re_b, "ReadExact enforces sector alignment")
    chk.check(sec, "(byteOffset % (long)SectorSize) != 0L" in we_b and "(count % SectorSize) != 0" in we_b, "WriteExact enforces sector alignment")
    chk.check(sec, "AllocAligned(chunkMax, SectorSize)" in re_b and "AllocAligned(chunkMax, SectorSize)" in we_b, "ReadExact/WriteExact use sector-aligned buffers")
    chk.check(sec, "if (!Writable)" in we_b, "WriteExact refuses read-only RawDisk")
    chk.check(sec, "FlushFileBuffers(Handle)" in body("Flush"), "Flush calls FlushFileBuffers")

    # CRC32 body
    cb = body("Crc32")
    chk.check(sec, "0xFFFFFFFFu" in cb and "0xEDB88320u" in cb and "crc ^ 0xFFFFFFFFu" in cb, "Crc32 implements IEEE 802.3 bitwise CRC32")

    # GPT header parse / load & validate
    ph = raw_body("ParseGptHeaderSector")
    chk.check(sec, 'AsciiBytes("EFI PART")' in ph and "0x00010000u" in ph, "ParseGptHeaderSector checks EFI PART + revision 0x00010000")
    chk.check(sec, "headerSize < 92u || headerSize > (uint)sectorSize" in ph, "ParseGptHeaderSector bounds headerSize 92..sectorSize")
    chk.check(sec, "copy[16] = 0" in ph and "copy[17] = 0" in ph and "copy[18] = 0" in ph and "copy[19] = 0" in ph, "Header CRC computed with HeaderCRC32 field zeroed")
    chk.check(sec, "h.ComputedHeaderCrc != h.StoredHeaderCrc" in ph, "Header CRC mismatch throws")

    lv = raw_body("LoadAndValidateGpt")
    chk.check(sec, 'mbr[510] != 0x55 || mbr[511] != 0xAA' in lv and 'mbr[446 + i * 16 + 4] == 0xEE' in lv, "Protective MBR 0x55AA + 0xEE validated")
    chk.check(sec, 'ParseGptHeaderSector(pSector, sectorSize, "Primary GPT")' in lv and 'ParseGptHeaderSector(bSector, sectorSize, "Backup GPT")' in lv, "Both Primary and Backup GPT headers parsed & CRC-checked")
    chk.check(sec, "p.ComputedEntryArrayCrc != p.StoredEntryArrayCrc" in lv and "b.ComputedEntryArrayCrc != b.StoredEntryArrayCrc" in lv, "Both Primary and Backup entry array CRCs validated")
    chk.check(sec, "p.ComputedEntryArrayCrc != b.ComputedEntryArrayCrc" in lv, "Primary vs Backup entry array CRC cross-checked")
    chk.check(sec, "pEntries[i] != bEntries[i]" in lv, "Primary vs Backup entry arrays must be byte-identical")
    chk.check(sec, "p.AlternateLba != totalSectors - 1L" in lv, "AlternateLba must equal last LBA")
    chk.check(sec, "b.EntryLba <= b.LastUsableLba || b.EntryLba + (long)entrySectors > b.CurrentLba" in lv, "Backup entry array bounds validated")
    chk.check(sec, "p.EntryLba + (long)entrySectors > p.FirstUsableLba" in lv, "Primary entry array overlap validated")

    pp = body("ParsePartitions")
    chk.check(sec, "firstLba > lastLba" in pp and "firstLba < firstUsable || lastLba > lastUsable" in pp, "Partition LBA ranges validated")
    chk.check(sec, "if (!noOverlap)" in pp, "boot_a / boot_b overlap rejected at parse time")

    ft = body("FindTargetDisk")
    vet = body("ValidateEligibleTarget")
    chk.check(sec, "diskOverride == ForbiddenDiskIndex" in ft and "PhysicalDrive0 (sda: WIN11/userdata/unixnu-*) is hard-forbidden" in raw_body("FindTargetDisk"), "FindTargetDisk refuses --disk 0")
    chk.check(sec, "if (i == ForbiddenDiskIndex) continue;" in ft and "if (d.HasForbiddenPartition()) continue;" in ft, "Auto-scan skips Disk0 and disks with protected partitions")
    chk.check(sec, "hasA && hasB" in ft or "if (!hasA || !hasB) continue;" in ft, "Auto-scan requires both boot_a and boot_b")
    chk.check(sec, "d.DiskIndex == ForbiddenDiskIndex" in vet and "d.HasForbiddenPartition()" in vet, "ValidateEligibleTarget enforces Disk0 + protected-partition refusal")
    chk.check(sec, 'd.FindPartition("boot_a")' in raw_body("ValidateEligibleTarget") and 'd.FindPartition("boot_b")' in raw_body("ValidateEligibleTarget"), "ValidateEligibleTarget requires boot_a + boot_b")

    fn = body("IsForbiddenPartitionName")
    chk.check(sec, "ForbiddenPartitionNames" in fn, "IsForbiddenPartitionName scans ForbiddenPartitionNames list")

    # PrepareGptUpdate / WriteGptUpdate / VerifyGptAfterWrite
    pg = body("PrepareGptUpdate")
    chk.check(sec, "oldAttr & ~(0xFFUL << 48)" in pg and "maskedOld != maskedNew" in pg, "PrepareGptUpdate enforces bits outside 48..55 unchanged")
    chk.check(sec, "b == 6" in pg and "after != ch.NewAb || afterBackup != ch.NewAb" in pg, "PrepareGptUpdate patches ONLY attr byte (+6) in both Primary & Backup entries")
    chk.check(sec, "BuildUpdatedHeaderSector(disk.PrimaryHeaderSector" in pg and "BuildUpdatedHeaderSector(disk.BackupHeaderSector" in pg, "PrepareGptUpdate recomputes Primary + Backup header CRCs")
    chk.check(sec, "Crc32(upd.NewPrimaryEntriesRaw, 0, disk.EntryTableBytes)" in pg, "PrepareGptUpdate recomputes entry array CRC32")

    wg = raw_body("WriteGptUpdate")
    chk.check(sec, "disk.DiskIndex == ForbiddenDiskIndex" in wg and "Hard guard: refusing GPT write to PhysicalDrive0" in wg, "WriteGptUpdate hard-refuses PhysicalDrive0")
    chk.check(sec, "if (!raw.Writable || !raw.Unbuffered)" in wg, "WriteGptUpdate requires writable unbuffered handle")
    i_be = wg.find("raw.WriteExact(bkEntriesOff, upd.NewBackupEntriesRaw")
    i_bh = wg.find("raw.WriteExact(bkHeaderOff, upd.NewBackupHeaderSector")
    i_f1 = wg.find("raw.Flush()")
    i_pe = wg.find("raw.WriteExact(prEntriesOff, upd.NewPrimaryEntriesRaw")
    i_ph = wg.find("raw.WriteExact(prHeaderOff, upd.NewPrimaryHeaderSector")
    i_f2 = wg.find("raw.Flush()", i_f1 + 1) if i_f1 >= 0 else -1
    order_ok = (0 <= i_be < i_bh < i_f1 < i_pe < i_ph < i_f2)
    chk.check(sec, order_ok, "WriteGptUpdate order: Backup entries -> Backup header -> Flush -> Primary entries -> Primary header -> Flush",
              "idx be=%d bh=%d f1=%d pe=%d ph=%d f2=%d" % (i_be, i_bh, i_f1, i_pe, i_ph, i_f2))

    vg = body("VerifyGptAfterWrite")
    chk.check(sec, "after.PrimaryHeader.ComputedHeaderCrc != upd.NewPrimaryHeaderCrc" in vg and "after.BackupHeader.ComputedHeaderCrc != upd.NewBackupHeaderCrc" in vg, "VerifyGptAfterWrite checks Primary + Backup header CRCs")
    chk.check(sec, "after.PrimaryHeader.StoredHeaderCrc != upd.NewPrimaryHeaderCrc" in vg and "after.BackupHeader.StoredHeaderCrc != upd.NewBackupHeaderCrc" in vg, "VerifyGptAfterWrite checks stored header CRCs")
    chk.check(sec, "after.PrimaryHeader.ComputedEntryArrayCrc != upd.NewEntryArrayCrc" in vg and "after.BackupHeader.ComputedEntryArrayCrc != upd.NewEntryArrayCrc" in vg, "VerifyGptAfterWrite checks Primary + Backup entry array CRCs")
    chk.check(sec, "after.PrimaryHeader.Sector[i] != upd.NewPrimaryHeaderSector[i]" in vg and "after.BackupHeader.Sector[i] != upd.NewBackupHeaderSector[i]" in vg, "VerifyGptAfterWrite compares header bytes")
    chk.check(sec, "pAfter.Attributes != ch.NewAttributes" in vg and "pAfter.AbByte != ch.NewAb" in vg, "VerifyGptAfterWrite checks every planned attr change")
    chk.check(sec, "!wasChanged && pNew.Attributes != pOld.Attributes" in vg, "VerifyGptAfterWrite checks untouched partitions stayed identical")

    # Payload safety guards
    ab = body("AssertBootBPayloadRange")
    chk.check(sec, "diskIndex == ForbiddenDiskIndex" in ab and "PhysicalDrive0 (Disk0) is forbidden" in raw_body("AssertBootBPayloadRange"), "AssertBootBPayloadRange refuses Disk0")
    chk.check(sec, "offset < bootBStart" in ab and "offset + length > bootBEnd" in ab, "AssertBootBPayloadRange enforces offset >= boot_b_start && offset + len <= boot_b_end")
    chk.check(sec, "!(offset + length <= bootAStart || offset >= bootAEnd)" in ab, "AssertBootBPayloadRange refuses any boot_a overlap")
    wb = body("WriteBootBPayload")
    chk.check(sec, wb.count("AssertBootBPayloadRange(") >= 2, "WriteBootBPayload calls range guard before write AND per chunk")
    chk.check(sec, "raw.WriteExact(dstOffset, chunk, 0, aligned)" in wb, "WriteBootBPayload writes ONLY via dstOffset (boot_b base) chunk writes")
    chk.check(sec, "for (int z = want; z < aligned; z++) chunk[z] = 0;" in wb, "WriteBootBPayload zero-pads final chunk to sector boundary")
    chk.check(sec, "raw.Flush()" in wb, "WriteBootBPayload flushes after payload write")
    chk.check(sec, "disk.DiskIndex == ForbiddenDiskIndex" in wb, "WriteBootBPayload hard-refuses Disk0")
    rb = body("ReadbackBootBSha256")
    chk.check(sec, "new RawDisk(disk.DevicePath, false, false)" in rb, "ReadbackBootBSha256 re-opens disk read-only fresh handle")
    chk.check(sec, "raw.ReadExact(pos, buf, 0, want)" in rb and "sha.TransformBlock(buf, 0, take, null, 0)" in rb, "ReadbackBootBSha256 reads boot_b and hashes image bytes")
    chk.check(sec, "if (buf[z] != 0)" in rb, "ReadbackBootBSha256 verifies zero padding")
    chk.check(sec, "return ToHexLower(sha.Hash);" in rb, "ReadbackBootBSha256 returns SHA-256")

    vi = body("ValidateImageFile")
    chk.check(sec, "size < 4096L" in vi and "size > maxBytes" in vi, "ValidateImageFile enforces size >= 4096 and <= boot_b size")
    chk.check(sec, "if (!IsAndroidBootMagic(magic))" in vi and "expected ANDROID!" in raw_body("ValidateImageFile"), "ValidateImageFile checks ANDROID! magic")
    chk.check(sec, "ComputeFileSha256(path)" in vi and "!string.Equals(actualSha, expectedSha, StringComparison.OrdinalIgnoreCase)" in vi, "ValidateImageFile checks SHA-256 == expected before any write")
    chk.check(sec, "img.PaddedSize = ((size + (long)sectorSize - 1L) / (long)sectorSize) * (long)sectorSize;" in vi, "ValidateImageFile computes 4K zero-padded size")
    chk.check(sec, "img.Size = size;" in vi, "ValidateImageFile keeps exact image size for SHA-256 readback")

    reb = raw_body("TriggerReboot")
    chk.check(sec, "CreateProcessW" in reb and "shutdown.exe" in reb and "/r /t 2 /f" in reb, "TriggerReboot launches shutdown.exe /r /t 2 /f via CreateProcessW")
    chk.check(sec, "Path.Combine(Environment.SystemDirectory, \"shutdown.exe\")" in reb, "TriggerReboot resolves shutdown.exe from System32")

    # Mode: RunInspect
    ri = body("RunInspect")
    ri_raw = raw_body("RunInspect")
    chk.check(sec, "_logToFile = false;" in ri, "RunInspect disables log file writes (100% read-only)")
    chk.check(sec, re.search(r"new\s+RawDisk\s*\([^;]*?,\s*true\s*,", ri) is None, "RunInspect never opens a writable RawDisk handle")
    chk.check(sec, "File.AppendAllText" not in ri, "RunInspect performs zero file writes")
    chk.check(sec, "for (int i = MinDiskIndex; i <= MaxDiskIndex; i++)" in ri, "RunInspect scans PhysicalDrive0..15")
    chk.check(sec, "LoadAndValidateGpt(raw, i)" in ri, "RunInspect validates Primary+Backup GPT CRCs on each disk")
    chk.check(sec, "PrintInspectDetail(target)" in ri and "PrintImageInspect()" in body("PrintInspectDetail"), "RunInspect prints target detail + macOS boot image status")
    pdetail_raw = raw_body("PrintInspectDetail")
    chk.check(sec, 'PrintPartitionLine("boot_a"' in pdetail_raw and 'PrintPartitionLine("boot_b"' in pdetail_raw, "RunInspect prints boot_a and boot_b LBA + A/B decode")
    ppl_raw = raw_body("PrintPartitionLine")
    chk.check(sec, 'prio=' in ppl_raw and 'active=' in ppl_raw and 'tries=' in ppl_raw and 'successful=' in ppl_raw and 'unbootable=' in ppl_raw, "RunInspect decodes prio/active/tries/successful/unbootable for boot_a/boot_b")
    chk.check(sec, 'FormatAb(p.AbByte)' in raw_body("PrintInspectDetail"), "RunInspect prints FormatAb decode for A/B pairs")
    chk.check(sec, "Native XBL Rollback" in pdetail_raw and "AbRollbackBootB" in pdetail_raw and "--direct-slot-a" in pdetail_raw,
              "PrintInspectDetail displays Native XBL Rollback default + --direct-slot-a mode")
    pii = body("PrintImageInspect")
    chk.check(sec, "File.Exists(DefaultImagePath)" in pii and "ComputeFileSha256(DefaultImagePath)" in pii and "IsAndroidBootMagic(hdr)" in pii, "PrintImageInspect checks default image presence, magic, SHA-256")

    # Android planning helpers
    acd = body("AddAttrChangeIfDifferent")
    chk.check(sec, "if (p.AbByte == newAb)" in acd and "AddAttrChange(list, p, newAb)" in acd,
              "AddAttrChangeIfDifferent skips unchanged partitions (supports zero-write NO-OP)")
    ifb = body("IsValidFallbackBootA")
    chk.check(sec, "!AbActive(ab) && AbSuccessful(ab) && !AbUnbootable(ab) && AbTries(ab) >= 1" in ifb,
              "IsValidFallbackBootA requires active=0 successful=1 unbootable=0 tries>=1")
    pa = body("PlanAndroidChanges")
    pa_raw = raw_body("PlanAndroidChanges")
    chk.check(sec, "AbActive(bootA.AbByte) && !AbActive(bootB.AbByte)" in pa and "directSlotA || syncAllAb || slotAOnly" in pa,
              "PlanAndroidChanges: direct mode only for --direct-slot-a, --sync-all-ab, or boot_a active & boot_b inactive")
    chk.check(sec, "AddAttrChangeIfDifferent(list, bootB, AbRollbackBootB)" in pa and "AddAttrChangeIfDifferent(list, bootA, AbFallbackBootA)" in pa,
              "PlanAndroidChanges default Native XBL Rollback: boot_b -> 0x07, boot_a -> 0x7B")
    chk.check(sec, "bootB.AbByte == AbRollbackBootB && IsValidFallbackBootA(bootA.AbByte)" in pa,
              "PlanAndroidChanges rollback NO-OP check: boot_b already 0x07 AND boot_a valid fallback -> empty change list")
    chk.check(sec, 'EndsWith("_a", StringComparison.Ordinal)' in pa_raw and 'EndsWith("_b", StringComparison.Ordinal)' in pa_raw,
              "PlanAndroidChanges direct/heal mode syncs all _a/_b sibling partitions")
    chk.check(sec, "AddAttrChangeIfDifferent(list, bootA, AbAndroidBootA)" in pa and "AddAttrChangeIfDifferent(list, bootB, AbAndroidBootB)" in pa,
              "PlanAndroidChanges direct mode forces boot_a=0x7F, boot_b=0x01")
    chk.check(sec, "bool directMode = directSlotA || syncAllAb || slotAOnly;" in pa,
              "PlanAndroidChanges computes slotAOnly from boot_a/boot_b active bits (split-slot heal)")

    # Mode: RunToAndroid
    ra = raw_body("RunToAndroid")
    ra_raw = ra
    chk.check(sec, 'RequireAdministrator("--to-android")' in ra, "RunToAndroid verifies Administrator")
    chk.check(sec, "FindTargetDisk(diskOverride)" in ra, "RunToAndroid locates & validates target disk")
    chk.check(sec, "PlanAndroidChanges(disk, syncAllAb, directSlotA)" in ra and "PrepareGptUpdate(disk, changes)" in ra,
              "RunToAndroid plans Native XBL rollback / direct slot _a / split-heal changes and CRCs")
    chk.check(sec, "AbActive(bootA.AbByte) && !AbActive(bootB.AbByte)" in ra and "directSlotA || syncAllAb || slotAOnly" in ra,
              "RunToAndroid labels direct/heal vs default Native XBL rollback mode")
    chk.check(sec, "Qualcomm Native XBL Rollback" in ra_raw and "[NO-OP]" in ra_raw,
              "RunToAndroid has Native XBL Rollback target label and NO-OP fast path")
    i_plan = ra.find("PlanAndroidChanges(disk, syncAllAb, directSlotA)")
    i_noop = ra.find("if (changes.Count == 0)")
    i_prep = ra.find("PrepareGptUpdate(disk, changes)")
    i_dry = ra.find("[DRY-RUN] No bytes written to disk")
    i_ret = ra.find("return 0;", i_dry) if i_dry >= 0 else -1
    i_open = ra.find("new RawDisk(disk.DevicePath, true, true)")
    i_wg = ra.find("WriteGptUpdate(raw, disk, upd)")
    i_reopen = ra.find("LoadAndValidateGpt(verifyRaw, disk.DiskIndex)")
    i_ver = ra.find("VerifyGptAfterWrite(after, disk, upd)")
    i_reb = ra.find("TriggerReboot()")
    chk.check(sec, 0 <= i_plan < i_noop < i_prep < i_dry,
              "RunToAndroid order: plan -> zero-change NO-OP check -> PrepareGptUpdate -> dry-run plan",
              "plan=%d noop=%d prep=%d dry=%d" % (i_plan, i_noop, i_prep, i_dry))
    noop_seg = ra[i_noop:i_prep] if (i_noop >= 0 and i_prep > i_noop) else ""
    chk.check(sec, "return 0;" in noop_seg and "new RawDisk" not in noop_seg and "WriteGptUpdate" not in noop_seg and "PrepareGptUpdate" not in noop_seg,
              "RunToAndroid NO-OP fast path returns BEFORE any writable handle / PrepareGptUpdate / GPT write (zero disk wear)",
              noop_seg[:140])
    chk.check(sec, "zero disk wear" in ra_raw and "zero bytes written to disk" in ra_raw,
              "RunToAndroid NO-OP path documents zero disk wear / zero writes")
    chk.check(sec, 0 <= i_dry < i_ret < i_open, "RunToAndroid --dry-run returns BEFORE opening writable handle",
              "dry=%d ret=%d open=%d" % (i_dry, i_ret, i_open))
    chk.check(sec, 0 <= i_open < i_wg < i_reopen < i_ver < i_reb, "RunToAndroid live order: write -> reopen verify -> TriggerReboot")
    chk.check(sec, "boot_a / boot_b payloads untouched" in ra_raw, "RunToAndroid asserts partition payloads untouched")
    chk.check(sec, "WriteExact" not in ra, "RunToAndroid contains no direct WriteExact payload writes")
    chk.check(sec, "if (!noReboot)" in ra and "TriggerReboot();" in ra, "RunToAndroid honors --no-reboot (write and NO-OP paths)")

    # Mode: RunToMacos
    rm = raw_body("RunToMacos")
    rm_raw = rm
    chk.check(sec, 'RequireAdministrator("--to-macos")' in rm, "RunToMacos verifies Administrator")
    chk.check(sec, "FindTargetDisk(diskOverride)" in rm and "disk.DiskIndex == ForbiddenDiskIndex" in rm, "RunToMacos locates target and re-checks Disk0 guard")
    chk.check(sec, "ResolveExpectedSha256(imgPath, shaOverride, true)" in rm, "RunToMacos resolves SHA-256 (--sha256 > sidecar > pinned default)")
    chk.check(sec, "ValidateImageFile(imgPath, expectedSha, bootBPartBytes, disk.SectorSize)" in rm, "RunToMacos validates image magic/size/SHA-256 before writes")
    chk.check(sec, "AssertBootBPayloadRange(disk.DiskIndex, bootBStart, img.PaddedSize, bootBStart, bootBEnd, bootAStart, bootAEnd)" in rm, "RunToMacos hard-checks boot_b range before writes")
    chk.check(sec, "PlanMacosChanges(disk, tries, syncAllAb)" in rm and "PrepareGptUpdate(disk, changes)" in rm, "RunToMacos plans boot_a=0x7B + boot_b one-shot and CRCs")
    i_m_dry = rm.find("[DRY-RUN] No bytes written to disk")
    i_m_ret = rm.find("return 0;", i_m_dry) if i_m_dry >= 0 else -1
    i_payload_open = rm.find("new RawDisk(disk.DevicePath, true, true)")
    i_payload = rm.find("WriteBootBPayload(raw, disk, bootB, bootA, img)")
    i_rb1 = rm.find("ReadbackBootBSha256(disk, bootB, img)")
    i_mismatch = rm.find("boot_b READBACK SHA-256 MISMATCH")
    i_abort_ret = rm.find("return 1;", i_mismatch) if i_mismatch >= 0 else -1
    i_wg2 = rm.find("WriteGptUpdate(raw, disk, upd)")
    i_reopen2 = rm.find("LoadAndValidateGpt(verifyRaw, disk.DiskIndex)")
    i_ver2 = rm.find("VerifyGptAfterWrite(after, disk, upd)")
    i_rb2 = rm.find("finalSha = ReadbackBootBSha256(disk, bootB, img)")
    i_reb2 = rm.find("TriggerReboot()")
    chk.check(sec, 0 <= i_m_dry < i_m_ret < i_payload_open, "RunToMacos --dry-run returns BEFORE opening writable handle",
              "dry=%d ret=%d open=%d" % (i_m_dry, i_m_ret, i_payload_open))
    chk.check(sec, 0 <= i_payload_open < i_payload < i_rb1 < i_mismatch < i_abort_ret < i_wg2,
              "RunToMacos order: payload write -> readback SHA -> mismatch abort(return 1) -> GPT write",
              "open=%d payload=%d rb1=%d mismatch=%d ret=%d wg=%d" % (i_payload_open, i_payload, i_rb1, i_mismatch, i_abort_ret, i_wg2))
    chk.check(sec, 0 <= i_wg2 < i_reopen2 < i_ver2 < i_rb2 < i_reb2, "RunToMacos order: GPT write -> reopen/verify GPT -> final SHA re-check -> reboot")
    chk.check(sec, "ABORTING without updating GPT or rebooting" in rm_raw, "RunToMacos readback failure explicitly aborts without GPT update/reboot")
    chk.check(sec, "if (!noReboot)" in rm and "TriggerReboot();" in rm, "RunToMacos honors --no-reboot")

    # Main CLI guards
    mn = body("Main")
    mn_raw = raw_body("Main")
    chk.check(sec, "if (dv == ForbiddenDiskIndex)" in mn and "--disk 0 (PhysicalDrive0) is hard-forbidden; refusing." in mn_raw, "Main refuses --disk 0")
    chk.check(sec, "if (tv < 1 || tv > 7)" in mn, "Main validates --tries in 1..7")
    chk.check(sec, 'if (mode == "--to-android")' in mn_raw and 'if (mode == "--to-macos")' in mn_raw and 'if (mode == "--inspect")' in mn_raw and 'if (mode == "--backup-boot-b")' in mn_raw, "Main dispatches all 4 modes")
    chk.check(sec, "backupBytes > 0L" in mn and "--backup-bytes" in mn_raw, "Main parses --backup-bytes")
    chk.check(sec, "--backup-boot-b requires <outPath>" in mn_raw, "Main requires <outPath> for --backup-boot-b")
    chk.check(sec, 'a == "--direct-slot-a"' in mn_raw and "directSlotA = true;" in mn and "RunToAndroid(diskOverride, syncAllAb, directSlotA, dryRun, noReboot)" in mn,
              "Main parses --direct-slot-a and passes it to RunToAndroid")
    chk.check(sec, "--direct-slot-a is only valid with --to-android" in mn_raw,
              "Main rejects --direct-slot-a with --to-macos")
    chk.check(sec, "dryRun || noReboot || syncAllAb || directSlotA || imgPath != null || shaOverride != null" in mn,
              "Main rejects --direct-slot-a with --inspect / --backup-boot-b")

    # Backup mode
    bk = body("RunBackupBootB")
    bk_raw = raw_body("RunBackupBootB")
    chk.check(sec, 'StartsWith("\\\\\\\\.\\\\"' in bk_raw and "Refusing raw device path as backup output" in bk_raw, "RunBackupBootB refuses raw device path as output")
    chk.check(sec, "File.Exists(outPath)" in bk and "File.Move(tmpPath, outPath)" in bk, "RunBackupBootB refuses existing output, writes temp then atomically moves")
    chk.check(sec, "ComputeFileSha256(outPath)" in bk and "streamSha" in bk, "RunBackupBootB computes & verifies backup SHA-256")
    chk.check(sec, "raw.ReadExact(baseOffset + written, buf, 0, want)" in bk and "sha.TransformBlock(buf, 0, toWrite, null, 0)" in bk, "RunBackupBootB streams boot_b header+payload and logs SHA-256")
    chk.check(sec, "AsciiBytes(AndroidBootMagic)" in body("IsAndroidBootMagic"), "IsAndroidBootMagic compares bytes against ASCII ANDROID!")

    return True, masked, src


# =============================================================================
# Cross-reference boot-macos.sh
# =============================================================================

def verify_dual_boot_reference(chk: Checker, root: Path, cs_src: str) -> None:
    sec = "DUALBOOT REFERENCE (tools/dualboot/boot-macos.sh)"
    chk.section(sec)
    sh_path = root / "tools" / "dualboot" / "boot-macos.sh"
    chk.check(sec, sh_path.is_file(), "tools/dualboot/boot-macos.sh exists")
    if not sh_path.is_file():
        return
    sh = sh_path.read_text(encoding="utf-8", errors="replace")
    m = re.search(r'WANT_SHA="([0-9a-f]{64})"', sh)
    chk.check(sec, m is not None, "boot-macos.sh pins WANT_SHA")
    want_sha = m.group(1) if m else ""
    cs_sha = extract_str_const(cs_src, "DefaultImageSha256")
    chk.check(sec, cs_sha == want_sha and want_sha == "50d96b71ab79ea3abd803b59430943c040050dcff824dfd1474b899925d408f8",
              "C# pinned SHA-256 equals boot-macos.sh WANT_SHA",
              "cs=%s sh=%s" % (cs_sha, want_sha))
    chk.check(sec, "Never touches recovery_a or boot_a" in sh, "boot-macos.sh invariant: never touches boot_a")
    chk.check(sec, "both Primary & Backup GPT" in sh, "boot-macos.sh invariant: updates both Primary & Backup GPT")
    chk.check(sec, "tools/dualboot/boot-macos.sh" in cs_src, "C# header references tools/dualboot/boot-macos.sh")
    chk.check(sec, "boot_b" in sh and "boot_a" in sh, "boot-macos.sh uses boot_b one-shot with boot_a fallback")


# =============================================================================
# Algorithmic test sections
# =============================================================================

def verify_crc32(chk: Checker) -> None:
    sec = "IEEE CRC32 TEST VECTORS"
    chk.section(sec)
    vec = crc32_bitwise(b"123456789")
    chk.check(sec, vec == 0xCBF43926, "crc32('123456789') == 0xCBF43926", "got 0x%08X" % vec)
    zvec = zlib.crc32(b"123456789") & 0xFFFFFFFF
    chk.check(sec, zvec == 0xCBF43926, "zlib.crc32('123456789') == 0xCBF43926", "got 0x%08X" % zvec)
    rng = random.Random(20261230)
    lengths = [0, 1, 7, 92, 512, 4096, 16384, 65536]
    mismatches = []
    for n in lengths:
        data = rng.getrandbits(8 * n).to_bytes(n, "little") if n > 0 else b""
        if crc32_bitwise(data) != (zlib.crc32(data) & 0xFFFFFFFF):
            mismatches.append(n)
    chk.check(sec, len(mismatches) == 0, "Bitwise CRC32 matches zlib across 8 lengths (0..65536)",
              "mismatch at: %s" % mismatches if mismatches else "all matched")


def verify_ab_bitmath(chk: Checker, cs_src: str) -> None:
    sec = "QUALCOMM A/B ATTRIBUTE BITMATH"
    chk.section(sec)
    global AB_ANDROID_BOOT_A, AB_ANDROID_BOOT_B, AB_FALLBACK_BOOT_A, AB_ROLLBACK_BOOT_B
    a = extract_int_const(cs_src, "AbAndroidBootA")
    b = extract_int_const(cs_src, "AbAndroidBootB")
    c = extract_int_const(cs_src, "AbFallbackBootA")
    r = extract_int_const(cs_src, "AbRollbackBootB")
    chk.check(sec, a == 0x7F, "C# AbAndroidBootA == 0x7F", "got %s" % a)
    chk.check(sec, b == 0x01, "C# AbAndroidBootB == 0x01", "got %s" % b)
    chk.check(sec, c == 0x7B, "C# AbFallbackBootA == 0x7B", "got %s" % c)
    chk.check(sec, r == 0x07, "C# AbRollbackBootB == 0x07", "got %s" % r)
    AB_ANDROID_BOOT_A = a if a is not None else 0x7F
    AB_ANDROID_BOOT_B = b if b is not None else 0x01
    AB_FALLBACK_BOOT_A = c if c is not None else 0x7B
    AB_ROLLBACK_BOOT_B = r if r is not None else 0x07

    d7b = ab_decode(0x7B)
    chk.check(sec, d7b == (3, False, 7, True, False), "decode 0x7B == prio=3 active=0 tries=7 successful=1 unbootable=0", str(d7b))
    d7f = ab_decode(0x7F)
    chk.check(sec, d7f == (3, True, 7, True, False), "decode 0x7F == prio=3 active=1 tries=7 successful=1 unbootable=0", str(d7f))
    d01 = ab_decode(0x01)
    chk.check(sec, d01 == (1, False, 0, False, False), "decode 0x01 == prio=1 active=0 tries=0 successful=0 unbootable=0", str(d01))
    d0f = ab_decode(0x0F)
    chk.check(sec, d0f == (3, True, 1, False, False), "decode 0x0F == prio=3 active=1 tries=1 successful=0 unbootable=0", str(d0f))
    d07 = ab_decode(0x07)
    chk.check(sec, d07 == (3, True, 0, False, False), "decode 0x07 == prio=3 active=1 tries=0 successful=0 unbootable=0 (XBL rollback trigger)", str(d07))
    d7a = ab_decode(0x7A)
    chk.check(sec, d7a == (2, False, 7, True, False), "decode 0x7A == prio=2 active=0 tries=7 successful=1 unbootable=0 (valid fallback)", str(d7a))
    chk.check(sec, is_valid_fallback_boot_a(0x7B) and is_valid_fallback_boot_a(0x7A),
              "IsValidFallbackBootA accepts 0x7B and 0x7A (active=0 successful=1 unbootable=0 tries>=1)")
    bad_fb = [0x7F, 0x01, 0x07, 0xFB, 0x43, 0x3B]
    chk.check(sec, all(not is_valid_fallback_boot_a(x) for x in bad_fb),
              "IsValidFallbackBootA rejects %s" % ", ".join("0x%02X" % x for x in bad_fb))
    chk.check(sec, ab_one_shot_boot_b(1) == 0x0F, "one-shot tries=1 == 0x0F", "got 0x%02X" % ab_one_shot_boot_b(1))
    chk.check(sec, ab_one_shot_boot_b(3) == 0x1F, "one-shot tries=3 == 0x1F", "got 0x%02X" % ab_one_shot_boot_b(3))
    chk.check(sec, ab_one_shot_boot_b(7) == 0x3F, "one-shot tries=7 == 0x3F", "got 0x%02X" % ab_one_shot_boot_b(7))
    all_ok = True
    for t in range(1, 8):
        if ab_decode(ab_one_shot_boot_b(t)) != (3, True, t, False, False):
            all_ok = False
    chk.check(sec, all_ok, "one-shot tries 1..7 decode as prio=3 active=1 tries=N successful=0 unbootable=0")
    r0 = r8 = False
    try:
        ab_one_shot_boot_b(0)
    except BootError:
        r0 = True
    try:
        ab_one_shot_boot_b(8)
    except BootError:
        r8 = True
    chk.check(sec, r0 and r8, "one-shot tries=0 and tries=8 refused")

    # set_ab_byte keeps bits 0..47 and 56..63 untouched
    old_modem_a = 0x107B000000000000
    new_modem_a = set_ab_byte(old_modem_a, 0x7F)
    chk.check(sec, new_modem_a == 0x107F000000000000, "set_ab_byte preserves upper byte 0x10 (0x107B.. -> 0x107F..)", "got 0x%016X" % new_modem_a)
    new_modem_b = set_ab_byte(0x107F000000000000, 0x01)
    chk.check(sec, new_modem_b == 0x1001000000000000, "set_ab_byte preserves upper byte 0x10 (0x107F.. -> 0x1001..)", "got 0x%016X" % new_modem_b)
    chk.check(sec, (new_modem_a & ~(0xFF << 48)) == (old_modem_a & ~(0xFF << 48)), "bits 0..47 and 56..63 identical after set_ab_byte")
    chk.check(sec, get_ab_byte(0x007B000000000000) == 0x7B, "real live boot_a attrs 0x007B000000000000 decode ab=0x7B", "got 0x%02X" % get_ab_byte(0x007B000000000000))
    chk.check(sec, get_ab_byte(0x007F000000000000) == 0x7F, "real live boot_b attrs 0x007F000000000000 decode ab=0x7F", "got 0x%02X" % get_ab_byte(0x007F000000000000))
    chk.check(sec, set_ab_byte(0x007B000000000000, 0x7F) == 0x007F000000000000, "boot_a 0x007B.. -> 0x007F..")
    chk.check(sec, set_ab_byte(0x007F000000000000, 0x01) == 0x0001000000000000, "boot_b 0x007F.. -> 0x0001..")
    chk.check(sec, set_ab_byte(0x007B000000000000, 0x0F) == 0x000F000000000000, "boot_b one-shot 0x0F attr encoding")


def sentinel_fill(disk: DiskModel, lbas: List[int], base: int) -> None:
    for i, lba in enumerate(lbas):
        disk.sectors[lba] = bytearray([(base + i * 17) & 0xFF]) * SECTOR


def snapshot_subset(disk: DiskModel, lbas: List[int]) -> Dict[int, bytes]:
    return {lba: bytes(disk.sectors.get(lba, bytes(SECTOR))) for lba in lbas}


def make_android_disk(disk_index: int = 4) -> DiskModel:
    return build_gpt_disk([MODEM_A_SPEC, MODEM_B_SPEC, DTBO_A_SPEC, DTBO_B_SPEC, BOOT_A_SPEC, BOOT_B_SPEC], disk_index=disk_index)


def make_android_disk_with_ab(boot_a_ab: int, boot_b_ab: int,
                              modem_a_ab: int = 0x7B, modem_b_ab: int = 0x7F,
                              dtbo_a_ab: int = 0x7B, dtbo_b_ab: int = 0x7F,
                              disk_index: int = 4) -> DiskModel:
    specs = [
        (1, "modem_a", 6, 100, (0x10 << 56) | (modem_a_ab << 48)),
        (2, "modem_b", 101, 200, (0x10 << 56) | (modem_b_ab << 48)),
        (3, "dtbo_a", 201, 300, (dtbo_a_ab << 48)),
        (4, "dtbo_b", 301, 400, (dtbo_b_ab << 48)),
        (12, "boot_a", 121734, 170885, (boot_a_ab << 48)),
        (47, "boot_b", 533991, 583142, (boot_b_ab << 48)),
    ]
    return build_gpt_disk(specs, disk_index=disk_index)


def verify_to_android_model(chk: Checker) -> None:
    sec = "SYNTHETIC GPT: PRE-CHECK & TO-ANDROID"
    chk.section(sec)
    boot_a_lbas = [121734, 146309, 170885]
    boot_b_lbas = [533991, 558566, 583142]

    # Initial disk validation
    disk = make_android_disk(4)
    sentinel_fill(disk, boot_a_lbas, 0xA1)
    sentinel_fill(disk, boot_b_lbas, 0xB2)
    sentinel_fill(disk, [100000, 300000, 800000], 0xC3)
    info = load_and_validate_gpt(disk, 4)
    chk.check(sec, info.find("boot_a") is not None and info.find("boot_b") is not None, "Synthetic GPT parsed: boot_a + boot_b present")
    ba = info.find("boot_a")
    bb = info.find("boot_b")
    chk.check(sec, ba.index == 12 and ba.first_lba == 121734 and ba.last_lba == 170885, "boot_a idx=12 LBA 121734..170885", "idx=%d %d..%d" % (ba.index, ba.first_lba, ba.last_lba))
    chk.check(sec, bb.index == 47 and bb.first_lba == 533991 and bb.last_lba == 583142, "boot_b idx=47 LBA 533991..583142", "idx=%d %d..%d" % (bb.index, bb.first_lba, bb.last_lba))
    chk.check(sec, ba.sector_count == 49152 and bb.sector_count == 49152, "boot_a/boot_b are 49152 sectors = 192 MiB each", "%d / %d" % (ba.sector_count, bb.sector_count))
    chk.check(sec, ba.ab_byte == 0x7B and ba.priority == 3 and not ba.active and ba.tries_remaining == 7 and ba.successful_boot, "Initial boot_a attr 0x7B decoded (prio 3 active 0 tries 7 successful 1)")
    chk.check(sec, bb.ab_byte == 0x7F and bb.priority == 3 and bb.active and bb.tries_remaining == 7 and bb.successful_boot, "Initial boot_b attr 0x7F decoded (prio 3 active 1 tries 7 successful 1)")
    chk.check(sec, info.primary["stored_header_crc"] == info.primary["computed_header_crc"], "Initial Primary header CRC32 OK")
    chk.check(sec, info.backup["stored_header_crc"] == info.backup["computed_header_crc"], "Initial Backup header CRC32 OK")
    chk.check(sec, info.primary["computed_entry_crc"] == info.backup["computed_entry_crc"], "Initial Primary == Backup entry array CRC32")

    # Dry-run guarantee (default = Native XBL Rollback because boot_b is active)
    snap = disk.snapshot()
    res_dry = simulate_to_android(disk, disk_index=4, dry_run=True, sync_all_ab=False)
    chk.check(sec, res_dry["wrote"] is False and res_dry["rebooted"] is False, "to-android --dry-run reports no write / no reboot")
    chk.check(sec, disk.write_ops == [] and disk.op_log == [], "to-android --dry-run performs ZERO writes (write_ops/op_log empty)")
    chk.check(sec, disk.snapshot() == snap, "to-android --dry-run disk snapshot byte-identical before/after")
    chk.check(sec, res_dry["direct_mode"] is False and res_dry["no_op"] is False,
              "to-android default with boot_b active selects Native XBL Rollback (not direct slot _a)")
    dry_changes = {ch["part"].name: ch for ch in res_dry["upd"]["changes"]}
    chk.check(sec, set(dry_changes.keys()) == {"boot_b"} and dry_changes["boot_b"]["new_ab"] == 0x07,
              "to-android default plan: boot_b -> 0x07; boot_a already 0x7B fallback unchanged",
              "changes=%s" % sorted(dry_changes.keys()))
    chk.check(sec, dry_changes["boot_b"]["new_attributes"] == 0x0007000000000000,
              "to-android default planned boot_b attr 0x0007000000000000")
    chk.check(sec, res_dry["upd"]["new_entry_array_crc"] != info.primary["computed_entry_crc"], "to-android plan recomputes entry array CRC32")
    chk.check(sec, res_dry["upd"]["new_primary_header_crc"] != info.primary["stored_header_crc"] and res_dry["upd"]["new_backup_header_crc"] != info.backup["stored_header_crc"], "to-android plan recomputes Primary + Backup header CRCs")

    # Live to-android (default Native XBL Rollback)
    disk = make_android_disk(4)
    sentinel_fill(disk, boot_a_lbas, 0xA1)
    sentinel_fill(disk, boot_b_lbas, 0xB2)
    sentinel_fill(disk, [100000, 300000, 800000], 0xC3)
    sent_before = snapshot_subset(disk, boot_a_lbas + boot_b_lbas + [100000, 300000, 800000])
    res = simulate_to_android(disk, disk_index=4, dry_run=False, sync_all_ab=False)
    chk.check(sec, res["wrote"] is True and res["no_op"] is False and res["direct_mode"] is False,
              "to-android default Native XBL rollback live completed")
    # op_log: w(backup entries) w(backup header) flush w(primary entries) w(primary header) flush
    types = [op[0] for op in disk.op_log]
    chk.check(sec, types == ["write", "write", "flush", "write", "write", "flush"], "to-android write order: backup entries, backup header, flush, primary entries, primary header, flush", str(types))
    ok_offsets = (
        len(disk.write_ops) == 4
        and disk.write_ops[0][0] == info.backup["entry_lba"] * SECTOR and disk.write_ops[0][1] == info.entry_sectors * SECTOR
        and disk.write_ops[1][0] == info.backup["current_lba"] * SECTOR and disk.write_ops[1][1] == SECTOR
        and disk.write_ops[2][0] == info.primary["entry_lba"] * SECTOR and disk.write_ops[2][1] == info.entry_sectors * SECTOR
        and disk.write_ops[3][0] == 1 * SECTOR and disk.write_ops[3][1] == SECTOR
    )
    chk.check(sec, ok_offsets, "to-android writes ONLY the 4 GPT areas (Backup entries/header, Primary entries/header)", str(disk.write_ops))
    overlap_boot = False
    for off, ln in disk.write_ops:
        for (s, e) in ((ba.byte_offset(SECTOR), ba.byte_end(SECTOR)), (bb.byte_offset(SECTOR), bb.byte_end(SECTOR))):
            if not (off + ln <= s or off >= e):
                overlap_boot = True
    chk.check(sec, not overlap_boot, "to-android writes NEVER overlap boot_a or boot_b payload ranges")
    chk.check(sec, snapshot_subset(disk, boot_a_lbas + boot_b_lbas + [100000, 300000, 800000]) == sent_before, "to-android leaves boot_a/boot_b payload sentinels byte-identical")
    after = res["after"]
    chk.check(sec, after.find("boot_a").attributes == 0x007B000000000000,
              "to-android Native XBL rollback after state: boot_a stays 0x007B000000000000")
    chk.check(sec, after.find("boot_a").ab_byte == 0x7B and not after.find("boot_a").active and after.find("boot_a").tries_remaining == 7 and after.find("boot_a").successful_boot and not after.find("boot_a").unbootable,
              "to-android boot_a decode: prio=3 active=0 tries=7 successful=1 unbootable=0")
    chk.check(sec, after.find("boot_b").attributes == 0x0007000000000000 and after.find("boot_b").ab_byte == 0x07,
              "to-android Native XBL rollback after state: boot_b=0x0007000000000000 (0x07)")
    chk.check(sec, after.find("boot_b").priority == 3 and after.find("boot_b").active and after.find("boot_b").tries_remaining == 0 and not after.find("boot_b").successful_boot and not after.find("boot_b").unbootable,
              "to-android boot_b decode: prio=3 active=1 tries=0 successful=0 unbootable=0 (XBL native rollback trigger)")
    chk.check(sec, after.primary["computed_header_crc"] == res["upd"]["new_primary_header_crc"] and after.backup["computed_header_crc"] == res["upd"]["new_backup_header_crc"], "to-android post-write Primary+Backup header CRCs match computed")
    chk.check(sec, after.primary["computed_entry_crc"] == res["upd"]["new_entry_array_crc"] and after.backup["computed_entry_crc"] == res["upd"]["new_entry_array_crc"], "to-android post-write Primary+Backup entry array CRCs match computed")
    chk.check(sec, after.find("modem_a").attributes == 0x107B000000000000 and after.find("modem_b").attributes == 0x107F000000000000, "to-android default leaves modem_a/modem_b attrs untouched (XBL flips siblings natively)")
    chk.check(sec, after.find("dtbo_a").attributes == 0x007B000000000000 and after.find("dtbo_b").attributes == 0x007F000000000000, "to-android default leaves dtbo_a/dtbo_b attrs untouched")

    # Idempotent second run -> NO-OP fast path: ZERO additional GPT writes
    ops_before = list(disk.write_ops)
    log_before = list(disk.op_log)
    snap_after_first = disk.snapshot()
    res2 = simulate_to_android(disk, disk_index=4, dry_run=False, sync_all_ab=False)
    chk.check(sec, res2["wrote"] is False and res2["no_op"] is True,
              "to-android second run is a NO-OP (boot_b already 0x07, boot_a already 0x7B)")
    chk.check(sec, disk.write_ops == ops_before and disk.op_log == log_before and disk.snapshot() == snap_after_first,
              "to-android NO-OP second run performs ZERO additional disk writes (zero disk wear)")
    chk.check(sec, res2["after"].find("boot_a").ab_byte == 0x7B and res2["after"].find("boot_b").ab_byte == 0x07,
              "to-android NO-OP second run keeps target state boot_a=0x7B boot_b=0x07")
    chk.check(sec, res2["rebooted"] is True, "to-android NO-OP live run still proceeds to clean reboot")

    # --direct-slot-a flag implies --sync-all-ab
    disk = make_android_disk(4)
    res_direct = simulate_to_android(disk, disk_index=4, dry_run=False, sync_all_ab=False, direct_slot_a=True)
    after = res_direct["after"]
    chk.check(sec, res_direct["wrote"] is True and res_direct["direct_mode"] is True,
              "--direct-slot-a selects direct slot _a mode")
    chk.check(sec, after.find("boot_a").attributes == 0x007F000000000000 and after.find("boot_b").attributes == 0x0001000000000000,
              "--direct-slot-a forces boot_a=0x007F000000000000, boot_b=0x0001000000000000")
    chk.check(sec, after.find("boot_a").ab_byte == 0x7F and after.find("boot_a").active and after.find("boot_a").tries_remaining == 7
              and after.find("boot_b").ab_byte == 0x01 and not after.find("boot_b").active and after.find("boot_b").tries_remaining == 0,
              "--direct-slot-a decode: boot_a prio=3 active=1 tries=7; boot_b prio=1 active=0 tries=0")
    chk.check(sec, after.find("modem_a").attributes == 0x107F000000000000 and after.find("modem_b").attributes == 0x1001000000000000,
              "--direct-slot-a implies --sync-all-ab: modem_a/b synced while preserving top byte 0x10")
    chk.check(sec, after.find("dtbo_a").attributes == 0x007F000000000000 and after.find("dtbo_b").attributes == 0x0001000000000000,
              "--direct-slot-a implies --sync-all-ab: dtbo_a/dtbo_b synced")
    for pname in ("modem_a", "modem_b", "dtbo_a", "dtbo_b"):
        old_attr = info.find(pname).attributes
        new_attr = after.find(pname).attributes
        if (old_attr & ~(0xFF << 48)) != (new_attr & ~(0xFF << 48)):
            chk.check(sec, False, "--direct-slot-a preserves non-A/B bits for " + pname)
            break
    else:
        chk.check(sec, True, "--direct-slot-a preserves bits 0..47 and 56..63 on every A/B partition")
    chk.check(sec, after.primary["computed_header_crc"] == res_direct["upd"]["new_primary_header_crc"] and after.backup["computed_header_crc"] == res_direct["upd"]["new_backup_header_crc"],
              "--direct-slot-a post-write Primary+Backup header CRCs OK")
    chk.check(sec, after.primary["computed_entry_crc"] == res_direct["upd"]["new_entry_array_crc"] and after.backup["computed_entry_crc"] == res_direct["upd"]["new_entry_array_crc"],
              "--direct-slot-a post-write Primary+Backup entry array CRCs OK")

    # --direct-slot-a --dry-run plans all 6 partitions and writes ZERO bytes
    disk_dry = make_android_disk(4)
    snap_dry = disk_dry.snapshot()
    res_direct_dry = simulate_to_android(disk_dry, disk_index=4, dry_run=True, sync_all_ab=False, direct_slot_a=True)
    chk.check(sec, disk_dry.write_ops == [] and disk_dry.op_log == [] and disk_dry.snapshot() == snap_dry,
              "--direct-slot-a --dry-run performs ZERO writes")
    chk.check(sec, res_direct_dry["direct_mode"] is True and {c["part"].name for c in res_direct_dry["changes"]} == {"boot_a", "boot_b", "modem_a", "modem_b", "dtbo_a", "dtbo_b"},
              "--direct-slot-a --dry-run plans boot_a/boot_b + all _a/_b siblings")

    # Explicit --sync-all-ab also yields direct slot _a state + synced siblings
    disk = make_android_disk(4)
    res_sync = simulate_to_android(disk, disk_index=4, dry_run=False, sync_all_ab=True)
    after = res_sync["after"]
    chk.check(sec, res_sync["direct_mode"] is True and after.find("boot_a").ab_byte == 0x7F and after.find("boot_b").ab_byte == 0x01,
              "explicit --sync-all-ab yields direct slot _a boot_a=0x7F boot_b=0x01")
    chk.check(sec, after.find("modem_a").attributes == 0x107F000000000000 and after.find("modem_b").attributes == 0x1001000000000000, "sync-all-ab updates modem_a/b while preserving top byte 0x10")
    chk.check(sec, after.find("dtbo_a").attributes == 0x007F000000000000 and after.find("dtbo_b").attributes == 0x0001000000000000, "sync-all-ab updates dtbo_a/dtbo_b slot bytes")
    chk.check(sec, after.find("boot_a").ab_byte == 0x7F and after.find("boot_b").ab_byte == 0x01, "sync-all-ab still yields boot_a=0x7F boot_b=0x01")
    for pname in ("modem_a", "modem_b", "dtbo_a", "dtbo_b"):
        old_attr = info.find(pname).attributes
        new_attr = after.find(pname).attributes
        if (old_attr & ~(0xFF << 48)) != (new_attr & ~(0xFF << 48)):
            chk.check(sec, False, "sync-all-ab preserves non-A/B bits for " + pname)
            break
    else:
        chk.check(sec, True, "sync-all-ab preserves bits 0..47 and 56..63 on every A/B partition")
    chk.check(sec, after.primary["computed_header_crc"] == res_sync["upd"]["new_primary_header_crc"] and after.backup["computed_header_crc"] == res_sync["upd"]["new_backup_header_crc"], "sync-all-ab post-write Primary+Backup header CRCs OK")
    chk.check(sec, after.primary["computed_entry_crc"] == res_sync["upd"]["new_entry_array_crc"], "sync-all-ab post-write entry array CRC OK")


def verify_native_rollback_and_heal(chk: Checker) -> None:
    sec = "NATIVE XBL ROLLBACK, NO-OP FAST PATH & SPLIT-SLOT HEAL"
    chk.section(sec)
    boot_a_lbas = [121734, 146309, 170885]
    boot_b_lbas = [533991, 558566, 583142]

    # 1. Native XBL rollback from boot_b active with tries>0:
    #    boot_a=0x7A (prio 2, active 0, tries 7, successful 1) -> 0x7B
    #    boot_b=0x0F (prio 3, active 1, tries 1, successful 0) -> 0x07
    disk = make_android_disk_with_ab(boot_a_ab=0x7A, boot_b_ab=0x0F)
    sentinel_fill(disk, boot_a_lbas, 0x91)
    sentinel_fill(disk, boot_b_lbas, 0x92)
    sent_before = snapshot_subset(disk, boot_a_lbas + boot_b_lbas)
    snap = disk.snapshot()
    res_dry = simulate_to_android(disk, disk_index=4, dry_run=True)
    chk.check(sec, res_dry["wrote"] is False and res_dry["no_op"] is False and res_dry["direct_mode"] is False,
              "rollback dry-run (boot_b tries=1 active) selects Native XBL Rollback (not direct)")
    chk.check(sec, disk.write_ops == [] and disk.op_log == [] and disk.snapshot() == snap,
              "rollback dry-run performs ZERO writes (byte-identical)")
    dry_ch = {c["part"].name: c for c in res_dry["changes"]}
    chk.check(sec, set(dry_ch.keys()) == {"boot_a", "boot_b"} and dry_ch["boot_b"]["new_ab"] == 0x07 and dry_ch["boot_a"]["new_ab"] == 0x7B,
              "rollback dry-run plan: boot_b 0x0F -> 0x07, boot_a 0x7A -> 0x7B", str(sorted(dry_ch.keys())))

    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    after = res["after"]
    chk.check(sec, res["wrote"] is True and res["no_op"] is False, "rollback live write completed for boot_b tries=1")
    chk.check(sec, after.find("boot_b").ab_byte == 0x07 and after.find("boot_b").attributes == 0x0007000000000000,
              "rollback after: boot_b=0x07 (prio=3 active=1 tries=0 successful=0)")
    chk.check(sec, after.find("boot_b").priority == 3 and after.find("boot_b").active and after.find("boot_b").tries_remaining == 0
              and not after.find("boot_b").successful_boot and not after.find("boot_b").unbootable,
              "rollback boot_b decode: prio=3 active=1 tries=0 successful=0 unbootable=0")
    chk.check(sec, after.find("boot_a").ab_byte == 0x7B and after.find("boot_a").attributes == 0x007B000000000000,
              "rollback after: boot_a=0x7B (prio=3 active=0 tries=7 successful=1)")
    chk.check(sec, after.find("boot_a").priority == 3 and not after.find("boot_a").active and after.find("boot_a").tries_remaining == 7
              and after.find("boot_a").successful_boot and not after.find("boot_a").unbootable,
              "rollback boot_a decode: prio=3 active=0 tries=7 successful=1 unbootable=0")
    chk.check(sec, snapshot_subset(disk, boot_a_lbas + boot_b_lbas) == sent_before,
              "rollback live leaves boot_a/boot_b payload sentinels byte-identical")
    chk.check(sec, after.find("modem_a").attributes == 0x107B000000000000 and after.find("modem_b").attributes == 0x107F000000000000
              and after.find("dtbo_a").attributes == 0x007B000000000000 and after.find("dtbo_b").attributes == 0x007F000000000000,
              "rollback live leaves ALL sibling _a/_b partitions untouched (XBL flips them natively)")
    chk.check(sec, after.primary["computed_header_crc"] == res["upd"]["new_primary_header_crc"]
              and after.backup["computed_header_crc"] == res["upd"]["new_backup_header_crc"]
              and after.primary["computed_entry_crc"] == res["upd"]["new_entry_array_crc"]
              and after.backup["computed_entry_crc"] == res["upd"]["new_entry_array_crc"],
              "rollback post-write Primary+Backup header/entry CRCs match")
    types = [op[0] for op in disk.op_log]
    chk.check(sec, types == ["write", "write", "flush", "write", "write", "flush"],
              "rollback write order: Backup entries/header -> flush -> Primary entries/header -> flush", str(types))

    # boot_b active with tries=7 (0x7F) and boot_a already 0x7B -> ONLY boot_b changes
    disk = make_android_disk_with_ab(boot_a_ab=0x7B, boot_b_ab=0x7F)
    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    chk.check(sec, res["wrote"] is True and {c["part"].name for c in res["changes"]} == {"boot_b"},
              "rollback from boot_b 0x7F (tries=7) changes ONLY boot_b (boot_a already 0x7B)")
    chk.check(sec, res["after"].find("boot_b").ab_byte == 0x07 and res["after"].find("boot_a").ab_byte == 0x7B,
              "rollback from boot_b 0x7F -> boot_b=0x07, boot_a=0x7B")

    # Neither slot active (boot_a 0x7B inactive, boot_b 0x01 inactive) -> Native XBL Rollback default
    disk = make_android_disk_with_ab(boot_a_ab=0x7B, boot_b_ab=0x01)
    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    chk.check(sec, res["direct_mode"] is False and res["after"].find("boot_b").ab_byte == 0x07 and res["after"].find("boot_a").ab_byte == 0x7B,
              "neither slot active -> Native XBL Rollback (boot_b=0x07, boot_a=0x7B), NOT direct slot _a")

    # Both slots active -> Native XBL Rollback (boot_a deactivated, boot_b 0x07)
    disk = make_android_disk_with_ab(boot_a_ab=0x7F, boot_b_ab=0x7F)
    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    chk.check(sec, res["direct_mode"] is False and res["after"].find("boot_a").ab_byte == 0x7B and res["after"].find("boot_b").ab_byte == 0x07,
              "both slots active -> Native XBL Rollback (boot_a deactivated 0x7B, boot_b 0x07)")

    # boot_b=0x07 but boot_a invalid fallback (0x43: active=0 successful=1 tries=0) -> fix only boot_a
    disk = make_android_disk_with_ab(boot_a_ab=0x43, boot_b_ab=0x07)
    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    chk.check(sec, res["wrote"] is True and {c["part"].name for c in res["changes"]} == {"boot_a"},
              "boot_b already 0x07 + invalid boot_a fallback -> changes ONLY boot_a")
    chk.check(sec, res["after"].find("boot_a").ab_byte == 0x7B and res["after"].find("boot_b").ab_byte == 0x07,
              "invalid boot_a fallback normalized to 0x7B while boot_b stays 0x07")

    # 2. NO-OP fast path: boot_b already 0x07 + boot_a already valid fallback (0x7A or 0x7B)
    for fallback_ab in (0x7B, 0x7A):
        disk = make_android_disk_with_ab(boot_a_ab=fallback_ab, boot_b_ab=0x07)
        snap = disk.snapshot()
        res_dry = simulate_to_android(disk, disk_index=4, dry_run=True)
        chk.check(sec, res_dry["wrote"] is False and res_dry["no_op"] is True and res_dry["rebooted"] is False
                  and disk.write_ops == [] and disk.op_log == [] and disk.snapshot() == snap,
                  "NO-OP fast path (boot_a=0x%02X, boot_b=0x07) --dry-run: zero writes, no reboot" % fallback_ab)
        res_live = simulate_to_android(disk, disk_index=4, dry_run=False)
        chk.check(sec, res_live["wrote"] is False and res_live["no_op"] is True and res_live["rebooted"] is True
                  and disk.write_ops == [] and disk.op_log == [] and disk.snapshot() == snap,
                  "NO-OP fast path (boot_a=0x%02X, boot_b=0x07) live: ZERO GPT writes, proceeds straight to clean reboot" % fallback_ab)
        chk.check(sec, res_live["after"].find("boot_a").ab_byte == fallback_ab and res_live["after"].find("boot_b").ab_byte == 0x07,
                  "NO-OP fast path leaves disk state byte-identical (boot_a=0x%02X, boot_b=0x07)" % fallback_ab)
    # NO-OP with --no-reboot
    disk = make_android_disk_with_ab(boot_a_ab=0x7B, boot_b_ab=0x07)
    res_noreb = simulate_to_android(disk, disk_index=4, dry_run=False, no_reboot=True)
    chk.check(sec, res_noreb["no_op"] is True and res_noreb["rebooted"] is False and disk.write_ops == [],
              "NO-OP fast path honors --no-reboot (zero writes, no reboot)")

    # 3. Split-slot healing when boot_a is already active=1 and boot_b inactive
    disk = make_android_disk_with_ab(boot_a_ab=0x7F, boot_b_ab=0x01, modem_a_ab=0x7B, modem_b_ab=0x7F, dtbo_a_ab=0x7B, dtbo_b_ab=0x7F)
    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    after = res["after"]
    chk.check(sec, res["direct_mode"] is True and res["wrote"] is True,
              "split-slot heal: boot_a active=1 / boot_b active=0 auto-selects direct slot _a mode")
    chk.check(sec, {c["part"].name for c in res["changes"]} == {"modem_a", "modem_b", "dtbo_a", "dtbo_b"},
              "split-slot heal: boot_a/boot_b already 0x7F/0x01 unchanged; ONLY mismatched siblings synced",
              str(sorted(c["part"].name for c in res["changes"])))
    chk.check(sec, after.find("boot_a").ab_byte == 0x7F and after.find("boot_b").ab_byte == 0x01,
              "split-slot heal keeps boot_a=0x7F, boot_b=0x01")
    chk.check(sec, after.find("modem_a").attributes == 0x107F000000000000 and after.find("modem_b").attributes == 0x1001000000000000,
              "split-slot heal syncs modem_a -> 0x107F.. and modem_b -> 0x1001.. (top byte preserved)")
    chk.check(sec, after.find("dtbo_a").attributes == 0x007F000000000000 and after.find("dtbo_b").attributes == 0x0001000000000000,
              "split-slot heal syncs dtbo_a -> 0x007F.. and dtbo_b -> 0x0001..")
    chk.check(sec, after.find("modem_a").active and after.find("dtbo_a").active and not after.find("modem_b").active and not after.find("dtbo_b").active,
              "split-slot heal leaves ALL _a siblings active and ALL _b siblings inactive (no split-slot FastBoot)")
    chk.check(sec, after.primary["computed_header_crc"] == res["upd"]["new_primary_header_crc"] and after.backup["computed_header_crc"] == res["upd"]["new_backup_header_crc"]
              and after.primary["computed_entry_crc"] == res["upd"]["new_entry_array_crc"],
              "split-slot heal post-write Primary+Backup GPT CRCs OK")

    # Split-slot heal with partially synced siblings: only mismatched pair is changed
    disk = make_android_disk_with_ab(boot_a_ab=0x7F, boot_b_ab=0x01, modem_a_ab=0x7F, modem_b_ab=0x01, dtbo_a_ab=0x7B, dtbo_b_ab=0x7F)
    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    after = res["after"]
    chk.check(sec, {c["part"].name for c in res["changes"]} == {"dtbo_a", "dtbo_b"},
              "split-slot heal partial: only mismatched dtbo_a/dtbo_b changed (already-synced modem pair skipped)")
    chk.check(sec, after.find("modem_a").attributes == 0x107F000000000000 and after.find("modem_b").attributes == 0x1001000000000000
              and after.find("dtbo_a").attributes == 0x007F000000000000 and after.find("dtbo_b").attributes == 0x0001000000000000,
              "split-slot heal partial: all siblings end up synced to slot _a")

    # Split-slot direct state fully synced -> NO-OP (zero writes, straight to clean reboot)
    disk = make_android_disk_with_ab(boot_a_ab=0x7F, boot_b_ab=0x01, modem_a_ab=0x7F, modem_b_ab=0x01, dtbo_a_ab=0x7F, dtbo_b_ab=0x01)
    snap = disk.snapshot()
    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    chk.check(sec, res["no_op"] is True and res["wrote"] is False and res["direct_mode"] is True
              and disk.write_ops == [] and disk.op_log == [] and disk.snapshot() == snap and res["rebooted"] is True,
              "split-slot heal fully synced direct state is a NO-OP (zero writes, clean reboot)")

    # boot_a active but non-canonical byte (0x7D prio=1) -> normalized to 0x7F during heal
    disk = make_android_disk_with_ab(boot_a_ab=0x7D, boot_b_ab=0x01)
    res = simulate_to_android(disk, disk_index=4, dry_run=False)
    chk.check(sec, res["direct_mode"] is True and res["after"].find("boot_a").ab_byte == 0x7F and res["after"].find("boot_b").ab_byte == 0x01,
              "split-slot heal normalizes active boot_a 0x7D -> 0x7F, boot_b=0x01")


def verify_to_macos_model(chk: Checker) -> None:
    sec = "SYNTHETIC GPT: TO-MACOS PAYLOAD + ONE-SHOT SLOT"
    chk.section(sec)
    img = make_synthetic_image(VERIFIED_IMAGE_SIZE)
    img_sha = sha256_hex(img)
    chk.check(sec, len(img) == VERIFIED_IMAGE_SIZE and len(img) % 4096 == 0, "Synthetic image is exactly 2,338,816 bytes (571 sectors)")
    chk.check(sec, img[:8] == b"ANDROID!", "Synthetic image starts with ANDROID!")
    chk.check(sec, img_sha != "50d96b71ab79ea3abd803b59430943c040050dcff824dfd1474b899925d408f8", "Synthetic image uses test SHA-256 override (pinned hash reserved for real boot329_boot.img)")

    boot_a_lbas = [121734, 146309, 170885]
    boot_b_lbas = [533991, 558566, 583142]
    boot_b_start = 533991 * SECTOR
    boot_b_end = (583142 + 1) * SECTOR
    boot_a_start = 121734 * SECTOR
    boot_a_end = (170885 + 1) * SECTOR

    # Dry-run
    disk = make_android_disk(4)
    sentinel_fill(disk, boot_a_lbas, 0xD4)
    sentinel_fill(disk, boot_b_lbas, 0xE5)
    snap = disk.snapshot()
    res_dry = simulate_to_macos(disk, img, img_sha, tries=1, dry_run=True, disk_index=4)
    chk.check(sec, res_dry["wrote"] is False and res_dry["rebooted"] is False, "to-macos --dry-run reports no write / no reboot")
    chk.check(sec, disk.write_ops == [] and disk.op_log == [], "to-macos --dry-run performs ZERO writes")
    chk.check(sec, disk.snapshot() == snap, "to-macos --dry-run disk snapshot byte-identical before/after")
    dry_ch = {ch["part"].name: ch for ch in res_dry["upd"]["changes"]}
    chk.check(sec, res_dry["one_shot"] == 0x0F and dry_ch["boot_b"]["new_ab"] == 0x0F and dry_ch["boot_a"]["new_ab"] == 0x7B, "to-macos --dry-run plan: boot_a -> 0x7B, boot_b -> 0x0F (tries=1)")
    chk.check(sec, dry_ch["boot_b"]["new_attributes"] == 0x000F000000000000, "to-macos planned boot_b attr 0x000F000000000000")

    # Live tries=1
    disk = make_android_disk(4)
    sentinel_fill(disk, boot_a_lbas, 0xD4)
    sentinel_fill(disk, boot_b_lbas, 0xE5)
    sentinel_fill(disk, [100000, 300000, 800000], 0xF6)
    sent_before = snapshot_subset(disk, boot_a_lbas + [558566, 583142, 100000, 300000, 800000])
    res = simulate_to_macos(disk, img, img_sha, tries=1, dry_run=False, disk_index=4)
    chk.check(sec, res["wrote"] is True, "to-macos live completed")
    chk.check(sec, res["readback_sha"] == img_sha and res["final_sha"] == img_sha, "boot_b readback + final re-check SHA-256 == expected")
    # payload write ops strictly inside boot_b, never overlapping boot_a
    payload_ops = disk.write_ops[:3]  # 2 x 1MiB chunks + 1 x remainder = 3 chunks
    chk.check(sec, len(payload_ops) >= 3, "to-macos payload written in sector-aligned chunks", "ops=%d" % len(payload_ops))
    payload_ok = True
    payload_total = 0
    for off, ln in payload_ops:
        payload_total += ln
        if off < boot_b_start or off + ln > boot_b_end:
            payload_ok = False
        if not (off + ln <= boot_a_start or off >= boot_a_end):
            payload_ok = False
        if off % SECTOR != 0 or ln % SECTOR != 0:
            payload_ok = False
    chk.check(sec, payload_ok, "ALL payload writes satisfy offset >= boot_b_start && offset+len <= boot_b_end && no boot_a overlap")
    chk.check(sec, payload_total == 2338816, "Payload write total == 2,338,816 bytes (571 sectors)", "got %d" % payload_total)
    chk.check(sec, disk.read_bytes(boot_b_start, 4096)[:8] == b"ANDROID!", "boot_b now starts with ANDROID!")
    chk.check(sec, disk.read_bytes(boot_b_start, len(img)) == img, "boot_b payload bytes byte-identical to source image")
    # tail padding zeros within last written chunk
    last_op_off, last_op_len = payload_ops[-1]
    pad_start = last_op_off + (len(img) - payload_ops[0][1] - payload_ops[1][1])
    chk.check(sec, pad_start == boot_b_start + len(img), "exact padding offset matches image end")
    # GPT write ops after payload
    gpt_ops = disk.write_ops[3:]
    chk.check(sec, len(gpt_ops) == 4, "to-macos performs 4 GPT sector writes after payload", str(gpt_ops))
    if len(gpt_ops) == 4:
        info0 = res["before"]
        chk.check(sec, gpt_ops[0] == (info0.backup["entry_lba"] * SECTOR, info0.entry_sectors * SECTOR), "GPT write 1: Backup entry array")
        chk.check(sec, gpt_ops[1] == (info0.backup["current_lba"] * SECTOR, SECTOR), "GPT write 2: Backup header")
        chk.check(sec, gpt_ops[2] == (info0.primary["entry_lba"] * SECTOR, info0.entry_sectors * SECTOR), "GPT write 3: Primary entry array")
        chk.check(sec, gpt_ops[3] == (1 * SECTOR, SECTOR), "GPT write 4: Primary header")
    # op_log: 3 payload writes, flush, backup entries, backup header, flush, primary entries, primary header, flush
    types = [op[0] for op in disk.op_log]
    chk.check(sec, types == ["write", "write", "write", "flush", "write", "write", "flush", "write", "write", "flush"],
              "to-macos op order: payload writes -> flush -> Backup entries/header -> flush -> Primary entries/header -> flush", str(types))
    chk.check(sec, snapshot_subset(disk, boot_a_lbas + [558566, 583142, 100000, 300000, 800000]) == sent_before, "to-macos leaves boot_a payload + trailing boot_b sentinels byte-identical")
    after = res["after"]
    chk.check(sec, after.find("boot_a").attributes == 0x007B000000000000 and after.find("boot_a").ab_byte == 0x7B, "to-macos after state: boot_a stays 0x7B fallback (prio=3 active=0 tries=7 successful=1)")
    chk.check(sec, after.find("boot_b").attributes == 0x000F000000000000 and after.find("boot_b").ab_byte == 0x0F, "to-macos after state: boot_b=0x0F one-shot")
    chk.check(sec, after.find("boot_b").priority == 3 and after.find("boot_b").active and after.find("boot_b").tries_remaining == 1 and not after.find("boot_b").successful_boot and not after.find("boot_b").unbootable, "to-macos boot_b decode: prio=3 active=1 tries=1 successful=0 unbootable=0")
    chk.check(sec, after.primary["computed_header_crc"] == res["upd"]["new_primary_header_crc"] and after.backup["computed_header_crc"] == res["upd"]["new_backup_header_crc"], "to-macos post-write Primary+Backup header CRC32 OK")
    chk.check(sec, after.primary["computed_entry_crc"] == res["upd"]["new_entry_array_crc"] and after.backup["computed_entry_crc"] == res["upd"]["new_entry_array_crc"], "to-macos post-write Primary+Backup entry array CRC32 OK")
    chk.check(sec, after.find("modem_a").attributes == 0x107B000000000000 and after.find("modem_b").attributes == 0x107F000000000000, "to-macos default leaves modem_a/b attrs untouched")
    chk.check(sec, res["rebooted"] is True, "to-macos would reboot by default (no --no-reboot)")

    # tries=3 and --no-reboot
    disk = make_android_disk(4)
    res3 = simulate_to_macos(disk, img, img_sha, tries=3, dry_run=False, no_reboot=True, disk_index=4)
    chk.check(sec, res3["after"].find("boot_b").ab_byte == 0x1F and res3["after"].find("boot_b").tries_remaining == 3, "to-macos --tries 3 -> boot_b byte 0x1F (tries=3)")
    chk.check(sec, res3["rebooted"] is False, "to-macos --no-reboot suppresses reboot")

    # Non-4K-multiple image gets zero padded & readback hashes exact size
    img_odd = make_synthetic_image(2338817)
    img_odd_sha = sha256_hex(img_odd)
    disk = make_android_disk(4)
    res_odd = simulate_to_macos(disk, img_odd, img_odd_sha, tries=1, dry_run=False, disk_index=4)
    chk.check(sec, res_odd["wrote"] is True and res_odd["readback_sha"] == img_odd_sha, "non-4K-multiple image is zero-padded and readback SHA-256 matches exact image size")
    chk.check(sec, res_odd["img"]["padded_size"] == ((2338817 + 4095) // 4096) * 4096, "non-4K image padded size rounded up to sector boundary")
    pad_tail = disk.read_bytes(boot_b_start + 2338816, 4096)
    chk.check(sec, pad_tail[1:4096] == b"\x00" * 4095, "padding bytes after non-4K image are zero")

    # Corrupt write -> readback mismatch -> abort BEFORE GPT update and reboot
    disk = make_android_disk(4)
    sentinel_fill(disk, boot_a_lbas, 0xD4)
    corrupt_base_info = load_and_validate_gpt(disk, 4)
    caught = None
    try:
        simulate_to_macos(disk, img, img_sha, tries=1, dry_run=False, corrupt_write=True, disk_index=4)
    except BootError as ex:
        caught = str(ex)
    chk.check(sec, caught is not None and "READBACK SHA-256 MISMATCH" in caught and "ABORTING without updating GPT" in caught, "Corrupt write triggers readback mismatch abort", caught or "no error raised")
    # Only payload writes inside boot_b (no GPT writes: none of the ops touch the 4 GPT areas)
    gpt_areas = [
        (corrupt_base_info.backup["entry_lba"] * SECTOR, corrupt_base_info.entry_sectors * SECTOR),
        (corrupt_base_info.backup["current_lba"] * SECTOR, SECTOR),
        (corrupt_base_info.primary["entry_lba"] * SECTOR, corrupt_base_info.entry_sectors * SECTOR),
        (1 * SECTOR, SECTOR),
    ]
    wrote_gpt = False
    for off, ln in disk.write_ops:
        for ga_off, ga_len in gpt_areas:
            if not (off + ln <= ga_off or off >= ga_off + ga_len):
                wrote_gpt = True
    chk.check(sec, not wrote_gpt, "Readback mismatch aborts BEFORE any GPT write")
    try:
        post_info = load_and_validate_gpt(disk, 4)
        attrs_untouched = (post_info.find("boot_a").ab_byte == 0x7B and post_info.find("boot_b").ab_byte == 0x7F)
    except BootError:
        attrs_untouched = False
    chk.check(sec, attrs_untouched, "Readback mismatch leaves GPT attrs untouched (boot_a=0x7B, boot_b=0x7F) and GPT still valid")
    ok_payload_only = all(
        (off >= boot_b_start and off + ln <= boot_b_end) for off, ln in disk.write_ops
    )
    chk.check(sec, ok_payload_only, "Readback failure path only ever wrote inside boot_b")

    # Image validation refusals happen before any writes
    for label, bad_img, sha in (
        ("magic mismatch", b"NOTANDR!" + img[8:], sha256_hex(b"NOTANDR!" + img[8:])),
        ("SHA-256 mismatch", img, "0" * 64),
        ("image < 4096 bytes", b"ANDROID!" + b"\x00" * 100, sha256_hex(b"ANDROID!" + b"\x00" * 100)),
        ("image > boot_b size", img + b"\x00" * (192 * 1024 * 1024), "0" * 64),
    ):
        disk = make_android_disk(4)
        snap = disk.snapshot()
        raised = False
        try:
            simulate_to_macos(disk, bad_img, sha, tries=1, dry_run=False, disk_index=4)
        except BootError:
            raised = True
        chk.check(sec, raised and disk.write_ops == [] and disk.op_log == [] and disk.snapshot() == snap,
                  "Pre-write refusal (%s): zero disk writes" % label)

    # tries validation
    r_bad = []
    for bad_t in (0, 8, -1):
        try:
            ab_one_shot_boot_b(bad_t)
            r_bad.append(False)
        except BootError:
            r_bad.append(True)
    chk.check(sec, all(r_bad), "tries=0 / tries=8 / tries=-1 refused")


def verify_guards_and_corruption(chk: Checker) -> None:
    sec = "HARD SAFETY GUARDS: DISK0 / PROTECTED / OVERLAP / GPT CORRUPTION"
    chk.section(sec)

    # Disk0 rejection
    disk0 = make_android_disk(0)
    info0 = load_and_validate_gpt(disk0, 0)
    raised = False
    try:
        validate_eligible_target(info0)
    except BootError:
        raised = True
    chk.check(sec, raised, "Disk0 with boot_a/boot_b rejected by validate_eligible_target")
    # direct write helpers refuse disk 0
    raised_w = False
    try:
        res_changes = plan_android_changes(info0, False)
        upd = prepare_gpt_update(info0, res_changes)
        write_gpt_update(disk0, info0, upd)
    except BootError:
        raised_w = True
    chk.check(sec, raised_w and disk0.write_ops == [], "write_gpt_update hard-refuses PhysicalDrive0 (zero writes)")
    img = make_synthetic_image(VERIFIED_IMAGE_SIZE)
    img_sha = sha256_hex(img)
    raised_p = False
    try:
        boot_a = info0.find("boot_a")
        boot_b = info0.find("boot_b")
        assert boot_a is not None and boot_b is not None
        img_info = validate_image(img, img_sha, boot_b.byte_size(SECTOR), SECTOR)
        write_boot_b_payload(disk0, info0, boot_b, boot_a, img_info)
    except BootError:
        raised_p = True
    chk.check(sec, raised_p and disk0.write_ops == [], "write_boot_b_payload hard-refuses PhysicalDrive0 (zero writes)")

    # Protected partition names on a non-Disk0 target
    for bad_name in ("WIN11", "WINESP", "WINPE", "userdata", "unixnu-boot", "unixnu-data", "unixnu-root"):
        specs = [BOOT_A_SPEC, BOOT_B_SPEC, (5, bad_name, 6, 100, 0x0000000000000000)]
        disk = build_gpt_disk(specs, disk_index=4)
        info = load_and_validate_gpt(disk, 4)
        chk.check(sec, info.has_forbidden(), "Forbidden partition detected: " + bad_name)
        raised = False
        try:
            validate_eligible_target(info)
        except BootError:
            raised = True
        chk.check(sec, raised, "Target with %s rejected by validate_eligible_target" % bad_name)
        raised_flow = False
        try:
            simulate_to_android(disk, disk_index=4, dry_run=False)
        except BootError:
            raised_flow = True
        chk.check(sec, raised_flow and disk.write_ops == [], "to-android flow with %s aborts before any write" % bad_name)

    # Missing boot_a / boot_b
    disk_only_a = build_gpt_disk([BOOT_A_SPEC], disk_index=4)
    info_a = load_and_validate_gpt(disk_only_a, 4)
    raised = False
    try:
        validate_eligible_target(info_a)
    except BootError:
        raised = True
    chk.check(sec, raised, "Disk with only boot_a (no boot_b) rejected")
    disk_only_b = build_gpt_disk([BOOT_B_SPEC], disk_index=4)
    info_b = load_and_validate_gpt(disk_only_b, 4)
    raised = False
    try:
        validate_eligible_target(info_b)
    except BootError:
        raised = True
    chk.check(sec, raised, "Disk with only boot_b (no boot_a) rejected")

    # boot_a / boot_b overlap rejected at parse time
    overlap_specs = [
        (12, "boot_a", 121734, 170885, 0x007B000000000000),
        (47, "boot_b", 170000, 200000, 0x007F000000000000),
    ]
    disk_ov = build_gpt_disk(overlap_specs, disk_index=4)
    raised = False
    try:
        load_and_validate_gpt(disk_ov, 4)
    except BootError as ex:
        raised = "overlap" in str(ex).lower()
    chk.check(sec, raised, "Overlapping boot_a/boot_b rejected by GPT parser")

    # AssertBootBPayloadRange direct unit tests
    bstart = 533991 * SECTOR
    bend = (583142 + 1) * SECTOR
    astart = 121734 * SECTOR
    aend = (170885 + 1) * SECTOR
    ok_range = True
    try:
        assert_boot_b_payload_range(4, bstart, 2338816, bstart, bend, astart, aend)
    except BootError:
        ok_range = False
    chk.check(sec, ok_range, "AssertBootBPayloadRange accepts valid boot_b write")
    refused_cases = [
        ("Disk0 write", lambda: assert_boot_b_payload_range(0, bstart, 4096, bstart, bend, astart, aend)),
        ("offset before boot_b_start", lambda: assert_boot_b_payload_range(4, bstart - 4096, 4096, bstart, bend, astart, aend)),
        ("offset+len past boot_b_end", lambda: assert_boot_b_payload_range(4, bend - 4096, 8192, bstart, bend, astart, aend)),
        ("zero length", lambda: assert_boot_b_payload_range(4, bstart, 0, bstart, bend, astart, aend)),
        ("boot_a overlap (inside boot_a)", lambda: assert_boot_b_payload_range(4, astart, 4096, astart, aend + 4096, astart, aend)),
        ("boot_a overlap spanning boundary", lambda: assert_boot_b_payload_range(4, astart - 4096, 8192, astart - 8192, aend + 8192, astart, aend)),
    ]
    for label, fn in refused_cases:
        raised = False
        try:
            fn()
        except BootError:
            raised = True
        chk.check(sec, raised, "AssertBootBPayloadRange refuses: " + label)

    # GPT corruption cases: every one refused with ZERO disk writes
    def fresh_disk() -> DiskModel:
        return make_android_disk(4)

    def corrupt_header_crc(disk: DiskModel, which: str) -> None:
        lba = 1 if which == "primary" else disk.total_sectors - 1
        sec = bytearray(disk.sectors[lba])
        sec[16] ^= 0xFF
        disk.sectors[lba] = sec

    def corrupt_entries_crc(disk: DiskModel, which: str) -> None:
        lba = 2 if which == "primary" else (disk.total_sectors - 1 - 4)
        sec = bytearray(disk.sectors[lba])
        sec[56] ^= 0xFF  # touches partition 0 name byte, entry array CRC becomes invalid
        disk.sectors[lba] = sec

    def rebuild_primary_header_crc(disk: DiskModel) -> None:
        sec = bytearray(disk.sectors[1])
        sec[16:20] = b"\x00\x00\x00\x00"
        crc = crc32_bitwise(bytes(sec[:92]))
        struct.pack_into("<I", sec, 16, crc)
        disk.sectors[1] = sec

    def mirror_mismatch(disk: DiskModel) -> None:
        # modify primary entries byte 0x56 (boot_a? index 0 is modem_a name byte), then fix
        # primary header entry CRC + header CRC, leaving backup untouched -> mirror differs.
        p_entries = bytearray()
        for i in range(4):
            p_entries.extend(disk.sectors[2 + i])
        p_entries[1 * 128 + 56] ^= 0x01
        new_crc = crc32_bitwise(bytes(p_entries[:16384]))
        for i in range(4):
            disk.sectors[2 + i] = p_entries[i * 4096:(i + 1) * 4096]
        sec = bytearray(disk.sectors[1])
        struct.pack_into("<I", sec, 88, new_crc)
        sec[16:20] = b"\x00\x00\x00\x00"
        struct.pack_into("<I", sec, 16, crc32_bitwise(bytes(sec[:92])))
        disk.sectors[1] = sec

    corruption_tests = [
        ("corrupt Primary header CRC", lambda d: corrupt_header_crc(d, "primary")),
        ("corrupt Backup header CRC", lambda d: corrupt_header_crc(d, "backup")),
        ("corrupt Primary entry array CRC", lambda d: corrupt_entries_crc(d, "primary")),
        ("corrupt Backup entry array CRC", lambda d: corrupt_entries_crc(d, "backup")),
        ("Primary/Backup mirror mismatch", mirror_mismatch),
    ]
    for label, mutator in corruption_tests:
        disk = fresh_disk()
        mutator(disk)
        snap = disk.snapshot()
        raised = False
        try:
            simulate_to_android(disk, disk_index=4, dry_run=False)
        except BootError:
            raised = True
        chk.check(sec, raised and disk.write_ops == [] and disk.op_log == [] and disk.snapshot() == snap,
                  "GPT pre-check refuses %s with ZERO disk writes" % label)
    # same for to-macos: corrupt GPT refused before payload write
    disk = fresh_disk()
    corrupt_header_crc(disk, "backup")
    snap = disk.snapshot()
    raised = False
    try:
        simulate_to_macos(disk, img, img_sha, tries=1, dry_run=False, disk_index=4)
    except BootError:
        raised = True
    chk.check(sec, raised and disk.write_ops == [] and disk.snapshot() == snap, "to-macos aborts on corrupt Backup GPT header CRC before payload write")

    # Corrupt MBR
    disk = fresh_disk()
    disk.sectors[0][510] = 0x00
    raised = False
    try:
        load_and_validate_gpt(disk, 4)
    except BootError:
        raised = True
    chk.check(sec, raised, "Bad protective MBR signature refused")

    # Read-only / buffered handles refused for writes
    disk = fresh_disk()
    info = load_and_validate_gpt(disk, 4)
    upd = prepare_gpt_update(info, plan_android_changes(info, False))
    r_ro = r_buf = False
    try:
        write_gpt_update(disk, info, upd, writable=False, unbuffered=True)
    except BootError:
        r_ro = True
    try:
        write_gpt_update(disk, info, upd, writable=True, unbuffered=False)
    except BootError:
        r_buf = True
    chk.check(sec, r_ro and r_buf and disk.write_ops == [], "write_gpt_update refuses read-only or buffered handles")


def verify_dry_run_and_constants(chk: Checker, cs_src: str) -> None:
    sec = "PINNED CONSTANTS & --dry-run NO-WRITE GUARANTEE"
    chk.section(sec)
    img_path = extract_str_const(cs_src, "DefaultImagePath")
    chk.check(sec, img_path == r"C:\WinCaihong\boot_imgs\boot329_boot.img", "DefaultImagePath == C:\\WinCaihong\\boot_imgs\\boot329_boot.img", str(img_path))
    log_path = extract_str_const(cs_src, "DefaultLogPath")
    chk.check(sec, log_path == r"C:\WinCaihong\CaihongBootSwitch.log", "DefaultLogPath == C:\\WinCaihong\\CaihongBootSwitch.log", str(log_path))
    img_sha = extract_str_const(cs_src, "DefaultImageSha256")
    chk.check(sec, img_sha == "50d96b71ab79ea3abd803b59430943c040050dcff824dfd1474b899925d408f8", "DefaultImageSha256 matches verified boot329 hash", str(img_sha))
    size = extract_int_const(cs_src, "VerifiedImageSize")
    chk.check(sec, size == 2338816 and size % 4096 == 0, "VerifiedImageSize == 2,338,816 (4K-aligned = 571 sectors)", str(size))
    # default image size must fit boot_b (192 MiB)
    chk.check(sec, 2338816 <= 49152 * 4096, "Verified image size fits inside live boot_b (192 MiB)")
    # dry run static + model cross-check
    chk.check(sec, re.search(r"--dry-run", cs_src) is not None, "--dry-run CLI flag documented")
    chk.check(sec, re.search(r"DRY-RUN\] No bytes written to disk", cs_src) is not None, "Dry-run prints explicit zero-write guarantee")
    chk.check(sec, cs_src.count("No bytes written to disk") >= 2, "Both --to-android and --to-macos dry-run paths state zero writes")
    # Model-level combined dry-run guarantee (fresh disks, snapshot equality)
    for mode in ("android", "macos"):
        disk = make_android_disk(4)
        snap = disk.snapshot()
        if mode == "android":
            simulate_to_android(disk, disk_index=4, dry_run=True)
        else:
            img = make_synthetic_image(VERIFIED_IMAGE_SIZE)
            simulate_to_macos(disk, img, sha256_hex(img), tries=1, dry_run=True, disk_index=4)
        chk.check(sec, disk.write_ops == [] and disk.op_log == [] and disk.snapshot() == snap,
                  "Model dry-run (%s) leaves disk byte-identical with zero writes" % mode)


# =============================================================================
# Main
# =============================================================================

def main() -> int:
    parser = argparse.ArgumentParser(description="Verify CaihongBootSwitch C# tool + boot switch safety logic")
    default_root = Path(__file__).resolve().parents[2]
    parser.add_argument("--root", default=str(default_root), help="Repository root (SharkyWoA-caihong)")
    args = parser.parse_args()
    root = Path(args.root)
    cs_path = root / "tools" / "DailyPolish" / "CaihongBootSwitch.cs"

    chk = Checker()
    ok, masked, src = verify_csharp(chk, cs_path)
    if not ok:
        return chk.summary()
    verify_dual_boot_reference(chk, root, src)
    verify_crc32(chk)
    verify_ab_bitmath(chk, src)
    verify_to_android_model(chk)
    verify_native_rollback_and_heal(chk)
    verify_to_macos_model(chk)
    verify_guards_and_corruption(chk)
    verify_dry_run_and_constants(chk, src)
    return chk.summary()


if __name__ == "__main__":
    sys.exit(main())
