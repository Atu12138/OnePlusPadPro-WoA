#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
adb_fix_ifpc_and_pull_logs.py - OnePlus Pad Pro (OPD2404 / caihong, SM8650) WoA
离线 IFPC 蓝屏修复 + 崩溃日志拉取工具（纯 Python 3 标准库，单文件）。

背景:
  Adreno750 驱动在 EnableRuntimeIfpc=1 时会触发 GPU IFPC / GMU 相关硬件卡死或
  WHEA_UNCORRECTABLE_ERROR(0x124)；需要回到 Android 后离线挂载 WoA NTFS 分区
  (sda19 / by-name/win)，把 SYSTEM hive 中
    ControlSet001\\Services\\Adreno750\\Parameters\\EnableRuntimeIfpc
  (以及 ControlSet002 / Select\\Current 指向的控制集，如存在)
  的 DWORD 从 1 改回 0，同时拉取 adreno750.log / adreno750_crash.log 供分析。

用法（用户从 Windows 回到 Android 并接上 USB 后，一条命令完成全部操作）:
  python3 scripts/adb_fix_ifpc_and_pull_logs.py
  python3 scripts/adb_fix_ifpc_and_pull_logs.py --serial <SERIAL>
  python3 scripts/adb_fix_ifpc_and_pull_logs.py --self-test   # 仅本地单元测试，不调用 adb

一条命令做的事:
  1. 定位 adb（PATH -> ~/Library/Android/sdk/platform-tools/adb -> /opt/homebrew/bin/adb），
     确认目标设备处于 device 状态且 `su -c` 可用（root）。
  2. 挂载 WoA NTFS 分区（优先 /dev/block/by-name/win，回退 /dev/block/sda19）到
     /data/local/tmp/woa_mnt（rw）：依次尝试 ntfs3（含 force / nohibernate，兼容脏卷与
     Windows 快速启动休眠卷）、内核 ntfs、ntfs-3g、fuse.ntfs，并用真实写入探针确认可写。
  3. 拉取 Users/Public/adreno750.log 与 Users/Public/adreno750_crash.log 到
     /tmp/ifpc_crash_adreno750.log 与 /tmp/ifpc_crash_adreno750_crash.log，
     并打印 adreno750.log 最后 40 行。
  4. 拉取 Windows/System32/config/SYSTEM 到 /tmp/woa_SYSTEM_current；
     首次运行时把原始未修改副本另存为 /tmp/woa_SYSTEM_orig（已存在则绝不覆盖）。
  5. 纯 Python regf 二进制 hive 解析/修补:
       - 完整遍历 nk 键节点 -> 子键列表 lf / lh / li / ri -> vk 值节点；
       - 支持 REG_DWORD 内联存储(DataLength 高位 0x80000000，数据在 DataOffset 字段)
         与外置数据单元两种布局；
       - 只修改 4 字节 DWORD 数据（1 -> 0），不改任何其它 hive 内容；
       - regf header 0x04/0x08 的 Sequence1 / Sequence2 同步 +1（标记 hive 干净）；
       - 按 XOR-32 重算 0x000..0x1FB 的 header 校验和写入 0x1FC
         （0xFFFFFFFF -> 0xFFFFFFFE，0 -> 1 哨兵归一化）；
       - 写回前重新解析校验 + 字节差异白名单校验（只允许 DWORD、序列号、校验和变化）。
  6. 回写平板（原子安全流程）:
       - 上传补丁文件到 /data/local/tmp/SYSTEM.ifpc_patched；
       - 平板端备份 SYSTEM -> SYSTEM.bak_ifpc（首次，原样保留）；
       - 把非空的 SYSTEM.LOG1 / SYSTEM.LOG2 / SYSTEM.LOG 改名为 .bak_ifpc（避免 Windows
         用旧事务日志回放覆盖我们的修改；空日志留在原处无事务可回放）；
       - 用 dd conv=notrunc,fsync 原地覆盖 SYSTEM（保持原 inode / NTFS ACL / 文件大小不变，
         失败回退 cat 覆盖），设备端 sha256sum / size / "regf" magic 校验一致；
       - sync 后干净 umount /data/local/tmp/woa_mnt，清理临时文件。
  7. 打印摘要；补丁后的 hive 同时留存在 /tmp/woa_SYSTEM_patched 供参考。

安全约束:
  - 本工具绝不修改 GPT / 其它分区 / 其它文件；只改 SYSTEM hive 中目标 DWORD 与 header
    序列号/校验和，并在设备端留下 SYSTEM.bak_ifpc 备份。
  - --self-test 完全本地运行（只在 /tmp 构造测试 hive），不会调用 adb、不碰 USB/网络/平板。
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

# --------------------------------------------------------------------------
# Constants
# --------------------------------------------------------------------------
ROOT = Path(__file__).resolve().parents[1]

DEFAULT_MOUNT_POINT = "/data/local/tmp/woa_mnt"
DEVICE_CANDIDATES = ("/dev/block/by-name/win", "/dev/block/sda19")

LOG_REL = "Users/Public/adreno750.log"
CRASH_LOG_REL = "Users/Public/adreno750_crash.log"
HIVE_REL = "Windows/System32/config/SYSTEM"

LOCAL_LOG = Path("/tmp/ifpc_crash_adreno750.log")
LOCAL_CRASH_LOG = Path("/tmp/ifpc_crash_adreno750_crash.log")
LOCAL_SYSTEM_ORIG = Path("/tmp/woa_SYSTEM_orig")
LOCAL_SYSTEM_CURRENT = Path("/tmp/woa_SYSTEM_current")
LOCAL_SYSTEM_PATCHED = Path("/tmp/woa_SYSTEM_patched")

REMOTE_TMP_PATCHED = "/data/local/tmp/SYSTEM.ifpc_patched"
REMOTE_TMP_PULL = "/data/local/tmp/woa_SYSTEM_pull.tmp"
REMOTE_TMP_APPLY = "/data/local/tmp/ifpc_apply.sh"

# --------------------------------------------------------------------------
# regf (Windows registry hive) low-level constants
# --------------------------------------------------------------------------
REGF_HEADER_SIZE = 0x1000
REGF_MAGIC = b"regf"
REGF_CHECKSUM_OFFSET = 0x1FC
REGF_CHECKSUM_SPAN = 0x1FC  # 127 x 32-bit dwords = 508 bytes

REG_DWORD = 4

# nk flags
KEY_COMP_NAME = 0x0020
# vk flags
VALUE_COMP_NAME = 0x0001
# vk DataLength high bit: data stored inline inside the DataOffset field
VK_DATA_INLINE_FLAG = 0x80000000

NO_CELL = 0xFFFFFFFF


class RegfError(Exception):
    """Base error for regf hive parsing / patching failures."""


class RegfHeaderError(RegfError):
    """Invalid or unsupported regf base block."""


class RegfCellError(RegfError):
    """Malformed or out-of-bounds hive cell."""


# --------------------------------------------------------------------------
# Pure-Python regf hive parser / patcher
# --------------------------------------------------------------------------
def regf_checksum(data: bytes | bytearray | memoryview) -> int:
    """Compute the regf base-block checksum.

    XOR of the 127 little-endian DWORDs covering bytes 0x000..0x1FB (508 bytes).
    Windows kernel sentinel normalization:
      * XOR == 0xFFFFFFFF -> 0xFFFFFFFE
      * XOR == 0x00000000 -> 0x00000001
    """
    if len(data) < REGF_CHECKSUM_SPAN:
        raise RegfHeaderError(
            f"buffer too small for regf checksum: {len(data)} bytes (need >= {REGF_CHECKSUM_SPAN})"
        )
    csum = 0
    for off in range(0, REGF_CHECKSUM_SPAN, 4):
        csum ^= struct.unpack_from("<I", data, off)[0]
    if csum == 0xFFFFFFFF:
        csum = 0xFFFFFFFE
    elif csum == 0:
        csum = 1
    return csum


class RegfHive:
    """Minimal read/write parser for Windows regf primary hive files.

    All cell offsets stored inside hive structures (nk/vk/subkey lists) are
    relative to the start of the hive bins region (file offset 0x1000).
    """

    def __init__(self, data: bytes | bytearray):
        self.data = bytearray(data)
        self.warnings: list[str] = []
        self._validate_header()
        self.root_nk = self.parse_nk(self.root_offset)

    # -- header ------------------------------------------------------------
    def _validate_header(self) -> None:
        d = self.data
        if len(d) < REGF_HEADER_SIZE:
            raise RegfHeaderError(
                f"hive file too small: {len(d)} bytes (need >= {REGF_HEADER_SIZE})"
            )
        if bytes(d[0:4]) != REGF_MAGIC:
            raise RegfHeaderError(
                f"bad regf signature: {bytes(d[0:4])!r} (expected b'regf')"
            )
        major, minor = struct.unpack_from("<II", d, 0x14)
        if major != 1:
            raise RegfHeaderError(f"unsupported regf major version: {major}")
        if minor < 3:
            raise RegfHeaderError(f"unsupported regf minor version: {minor}")
        file_type = struct.unpack_from("<I", d, 0x1C)[0]
        if file_type != 0:
            raise RegfHeaderError(
                f"not a primary hive file (type={file_type}, expected 0)"
            )
        fmt = struct.unpack_from("<I", d, 0x20)[0]
        if fmt != 1:
            raise RegfHeaderError(f"unsupported regf format field: {fmt}")
        cluster = struct.unpack_from("<I", d, 0x2C)[0]
        if cluster != 1:
            raise RegfHeaderError(f"unsupported regf clustering factor: {cluster}")

        self.root_offset = struct.unpack_from("<I", d, 0x24)[0]
        self.bins_size = struct.unpack_from("<I", d, 0x28)[0]
        if self.bins_size < 0x20:
            raise RegfHeaderError(f"invalid hive bins size: 0x{self.bins_size:x}")
        if REGF_HEADER_SIZE + self.bins_size > len(d):
            raise RegfHeaderError(
                f"truncated hive: bins size 0x{self.bins_size:x} + 0x1000 exceeds "
                f"file size 0x{len(d):x}"
            )
        if REGF_HEADER_SIZE + self.bins_size < len(d):
            self.warnings.append(
                f"hive has {len(d) - REGF_HEADER_SIZE - self.bins_size} trailing bytes "
                f"beyond declared bins size 0x{self.bins_size:x}"
            )

        self.checksum_stored = struct.unpack_from("<I", d, REGF_CHECKSUM_OFFSET)[0]
        self.checksum_calc = regf_checksum(d)
        self.checksum_valid = self.checksum_stored == self.checksum_calc

    @property
    def sequence1(self) -> int:
        return struct.unpack_from("<I", self.data, 0x04)[0]

    @property
    def sequence2(self) -> int:
        return struct.unpack_from("<I", self.data, 0x08)[0]

    # -- cell layer --------------------------------------------------------
    def cell_pos(self, offset: int) -> int:
        if offset < 0 or offset >= self.bins_size:
            raise RegfCellError(
                f"cell offset 0x{offset:x} outside hive bins (size 0x{self.bins_size:x})"
            )
        pos = REGF_HEADER_SIZE + offset
        if pos + 4 > len(self.data):
            raise RegfCellError(f"cell offset 0x{offset:x} beyond end of file")
        return pos

    def cell_size(self, offset: int) -> int:
        """Return allocated length (bytes, including 4-byte size prefix)."""
        pos = self.cell_pos(offset)
        raw = struct.unpack_from("<i", self.data, pos)[0]
        if raw >= 0:
            raise RegfCellError(
                f"cell at 0x{offset:x} is free or invalid (size={raw})"
            )
        alloc = -raw
        if alloc < 4 or alloc % 4 != 0:
            raise RegfCellError(f"cell at 0x{offset:x} has invalid allocated size {alloc}")
        if pos + alloc > len(self.data) or offset + alloc > self.bins_size:
            raise RegfCellError(
                f"cell at 0x{offset:x} (size {alloc}) exceeds hive bounds"
            )
        return alloc

    def cell_payload(self, offset: int) -> bytes:
        pos = self.cell_pos(offset)
        alloc = self.cell_size(offset)
        return bytes(self.data[pos + 4 : pos + alloc])

    # -- nk (key node) -----------------------------------------------------
    def parse_nk(self, offset: int) -> dict:
        payload = self.cell_payload(offset)
        if len(payload) < 0x4C or payload[0:2] != b"nk":
            raise RegfCellError(f"cell at 0x{offset:x} is not an 'nk' key node")
        flags = struct.unpack_from("<H", payload, 0x02)[0]
        num_subkeys = struct.unpack_from("<I", payload, 0x14)[0]
        subkeys_offset = struct.unpack_from("<I", payload, 0x1C)[0]
        num_values = struct.unpack_from("<I", payload, 0x24)[0]
        values_offset = struct.unpack_from("<I", payload, 0x28)[0]
        name_len = struct.unpack_from("<H", payload, 0x48)[0]
        if 0x4C + name_len > len(payload):
            raise RegfCellError(
                f"nk at 0x{offset:x}: name length {name_len} exceeds cell payload "
                f"({len(payload)} bytes)"
            )
        raw_name = payload[0x4C : 0x4C + name_len]
        if flags & KEY_COMP_NAME:
            name = raw_name.decode("latin-1")
        else:
            if name_len % 2 != 0:
                raise RegfCellError(
                    f"nk at 0x{offset:x}: UTF-16LE name has odd byte length {name_len}"
                )
            name = raw_name.decode("utf-16-le")
        return {
            "offset": offset,
            "flags": flags,
            "name": name,
            "num_subkeys": num_subkeys,
            "subkeys_offset": subkeys_offset,
            "num_values": num_values,
            "values_offset": values_offset,
        }

    # -- subkey lists: lf / lh / li / ri -----------------------------------
    def iter_subkey_offsets(self, list_offset: int, depth: int = 0):
        if depth > 8:
            raise RegfCellError(f"subkey list nesting too deep at 0x{list_offset:x}")
        payload = self.cell_payload(list_offset)
        if len(payload) < 4:
            raise RegfCellError(f"subkey list cell 0x{list_offset:x} too small")
        sig = payload[0:2]
        count = struct.unpack_from("<H", payload, 0x02)[0]
        if sig in (b"lf", b"lh"):
            # leaf: count * (u32 nk_offset, u32 hash)
            need = 4 + count * 8
            if need > len(payload):
                raise RegfCellError(
                    f"{sig.decode()} list at 0x{list_offset:x}: {count} entries need {need} bytes, "
                    f"cell has {len(payload)}"
                )
            for i in range(count):
                yield struct.unpack_from("<I", payload, 4 + i * 8)[0]
        elif sig == b"li":
            # index leaf: count * u32 nk_offset
            need = 4 + count * 4
            if need > len(payload):
                raise RegfCellError(
                    f"li list at 0x{list_offset:x}: {count} entries need {need} bytes, "
                    f"cell has {len(payload)}"
                )
            for i in range(count):
                yield struct.unpack_from("<I", payload, 4 + i * 4)[0]
        elif sig == b"ri":
            # index root: count * u32 subkey-list offset (lf/lh/li)
            need = 4 + count * 4
            if need > len(payload):
                raise RegfCellError(
                    f"ri list at 0x{list_offset:x}: {count} lists need {need} bytes, "
                    f"cell has {len(payload)}"
                )
            for i in range(count):
                sub_list_off = struct.unpack_from("<I", payload, 4 + i * 4)[0]
                yield from self.iter_subkey_offsets(sub_list_off, depth + 1)
        elif sig == b"nk":
            # Defensive fallback: single child stored directly (not used by NT hives).
            yield list_offset
        else:
            raise RegfCellError(
                f"unsupported subkey list signature {sig!r} at 0x{list_offset:x}"
            )

    def find_subkey(self, nk: dict, name: str) -> dict | None:
        if nk["num_subkeys"] == 0:
            return None
        off = nk["subkeys_offset"]
        if off in (0, NO_CELL):
            return None
        needle = name.casefold()
        matches: list[dict] = []
        seen: set[int] = set()
        for nk_off in self.iter_subkey_offsets(off):
            if nk_off in seen:
                continue
            seen.add(nk_off)
            child = self.parse_nk(nk_off)
            if child["name"].casefold() == needle:
                matches.append(child)
        if len(matches) > 1:
            raise RegfCellError(f"duplicate subkey name {name!r} under key {nk['name']!r}")
        return matches[0] if matches else None

    def find_path(self, parts: list[str], start: dict | None = None) -> dict | None:
        node = start if start is not None else self.root_nk
        for part in parts:
            node = self.find_subkey(node, part)
            if node is None:
                return None
        return node

    # -- values: vk --------------------------------------------------------
    def iter_values(self, nk: dict):
        count = nk["num_values"]
        if count == 0:
            return
        off = nk["values_offset"]
        if off in (0, NO_CELL):
            raise RegfCellError(
                f"key {nk['name']!r} claims {count} values but values offset is 0x{off:x}"
            )
        payload = self.cell_payload(off)
        if count * 4 > len(payload):
            raise RegfCellError(
                f"key {nk['name']!r}: value list cell 0x{off:x} has {len(payload)} bytes, "
                f"need {count * 4} for {count} values"
            )
        for i in range(count):
            vk_off = struct.unpack_from("<I", payload, i * 4)[0]
            yield self.parse_vk(vk_off)

    def parse_vk(self, offset: int) -> dict:
        payload = self.cell_payload(offset)
        if len(payload) < 0x14 or payload[0:2] != b"vk":
            raise RegfCellError(f"cell at 0x{offset:x} is not a 'vk' value node")
        name_len = struct.unpack_from("<H", payload, 0x02)[0]
        data_len_raw = struct.unpack_from("<I", payload, 0x04)[0]
        data_offset = struct.unpack_from("<I", payload, 0x08)[0]
        data_type = struct.unpack_from("<I", payload, 0x0C)[0]
        flags = struct.unpack_from("<H", payload, 0x10)[0]
        if 0x14 + name_len > len(payload):
            raise RegfCellError(
                f"vk at 0x{offset:x}: name length {name_len} exceeds cell payload "
                f"({len(payload)} bytes)"
            )
        raw_name = payload[0x14 : 0x14 + name_len]
        if flags & VALUE_COMP_NAME:
            name = raw_name.decode("latin-1")
        else:
            if name_len % 2 != 0:
                raise RegfCellError(
                    f"vk at 0x{offset:x}: UTF-16LE name has odd byte length {name_len}"
                )
            name = raw_name.decode("utf-16-le")
        inline = bool(data_len_raw & VK_DATA_INLINE_FLAG)
        data_len = data_len_raw & ~VK_DATA_INLINE_FLAG
        return {
            "offset": offset,
            "name": name,
            "flags": flags,
            "data_len_raw": data_len_raw,
            "data_len": data_len,
            "inline": inline,
            "data_offset": data_offset,
            "data_type": data_type,
        }

    def find_value(self, nk: dict, name: str) -> dict | None:
        needle = name.casefold()
        matches = [vk for vk in self.iter_values(nk) if vk["name"].casefold() == needle]
        if len(matches) > 1:
            raise RegfCellError(f"duplicate value name {name!r} under key {nk['name']!r}")
        return matches[0] if matches else None

    def read_value_bytes(self, vk: dict) -> bytes:
        if vk["inline"]:
            if vk["data_len"] > 4:
                raise RegfCellError(
                    f"value {vk['name']!r}: inline data length {vk['data_len']} > 4"
                )
            # Inline data is stored in the 4-byte DataOffset field. Re-packing the
            # little-endian DWORD reproduces the exact on-disk bytes.
            return struct.pack("<I", vk["data_offset"])[: vk["data_len"]]
        if vk["data_len"] == 0:
            return b""
        off = vk["data_offset"]
        if off in (0, NO_CELL):
            raise RegfCellError(
                f"value {vk['name']!r}: data length {vk['data_len']} but invalid offset 0x{off:x}"
            )
        payload = self.cell_payload(off)
        if payload[:2] == b"db":
            raise RegfCellError(
                f"value {vk['name']!r} uses a big-data ('db') cell (unsupported here)"
            )
        if len(payload) < vk["data_len"]:
            raise RegfCellError(
                f"value {vk['name']!r}: data cell 0x{off:x} has {len(payload)} bytes, "
                f"need {vk['data_len']}"
            )
        return payload[: vk["data_len"]]


class HivePatcher:
    """Collect byte edits against a RegfHive, then apply sequence + checksum."""

    def __init__(self, hive: RegfHive):
        self.hive = hive
        # (file_offset, old_bytes, new_bytes, label)
        self.edits: list[tuple[int, bytes, bytes, str]] = []

    def _add_edit(self, file_offset: int, old: bytes, new: bytes, label: str) -> None:
        if len(old) != len(new):
            raise RegfError(f"internal error: edit length mismatch for {label}")
        cur = bytes(self.hive.data[file_offset : file_offset + len(old)])
        if cur != old:
            raise RegfError(
                f"internal edit check failed for {label} at 0x{file_offset:x}: "
                f"current={cur.hex()} expected={old.hex()}"
            )
        self.edits.append((file_offset, old, new, label))

    def patch_dword(self, path: list[str], value_name: str, new_value: int = 0) -> dict:
        """Patch a REG_DWORD value under key path to new_value.

        Returns a status dict:
          status: 'patched' | 'already_zero' | 'already_set' | 'missing_key' | 'missing_value'
        """
        target = "\\".join(path + [value_name])
        result: dict = {"target": target, "status": "unknown"}
        key = self.hive.find_path(path)
        if key is None:
            result["status"] = "missing_key"
            return result
        vk = self.hive.find_value(key, value_name)
        if vk is None:
            result["status"] = "missing_value"
            return result
        if vk["data_type"] != REG_DWORD:
            raise RegfError(
                f"{target}: expected REG_DWORD (type {REG_DWORD}), got type {vk['data_type']}"
            )
        if vk["data_len"] != 4:
            raise RegfError(
                f"{target}: REG_DWORD must have data length 4, got {vk['data_len']}"
            )
        old_bytes = self.hive.read_value_bytes(vk)
        old_value = struct.unpack("<I", old_bytes)[0]
        result["old_value"] = old_value
        result["new_value"] = new_value
        result["inline"] = vk["inline"]
        if old_value == new_value:
            result["status"] = "already_zero" if new_value == 0 else "already_set"
            return result

        new_bytes = struct.pack("<I", new_value)
        if vk["inline"]:
            # vk cell payload starts at 0x1000 + cell_offset + 4; DataOffset at +0x08.
            file_off = REGF_HEADER_SIZE + vk["offset"] + 4 + 0x08
        else:
            data_off = vk["data_offset"]
            if data_off in (0, NO_CELL):
                raise RegfCellError(
                    f"{target}: out-of-line DWORD has invalid data offset 0x{data_off:x}"
                )
            alloc_len = self.hive.cell_size(data_off)
            if alloc_len - 4 < 4:
                raise RegfCellError(
                    f"{target}: data cell 0x{data_off:x} too small ({alloc_len} bytes)"
                )
            # data cell payload starts at 0x1000 + data_offset + 4.
            file_off = REGF_HEADER_SIZE + data_off + 4

        self._add_edit(file_off, old_bytes, new_bytes, target)
        result["status"] = "patched"
        result["file_offset"] = file_off
        return result

    def apply(self) -> tuple[bytes, dict]:
        """Apply edits + increment Sequence1/Sequence2 identically + fix checksum."""
        if not self.edits:
            return bytes(self.hive.data), {
                "new_sequence": self.hive.sequence1,
                "new_checksum": self.hive.checksum_stored,
                "old_sequence": [self.hive.sequence1, self.hive.sequence2],
            }
        out = bytearray(self.hive.data)
        for file_off, old, new, label in self.edits:
            if bytes(out[file_off : file_off + len(new)]) != old:
                raise RegfError(
                    f"overlapping or inconsistent edits at file offset 0x{file_off:x} ({label})"
                )
            out[file_off : file_off + len(new)] = new

        seq1 = struct.unpack_from("<I", out, 0x04)[0]
        seq2 = struct.unpack_from("<I", out, 0x08)[0]
        new_seq = (max(seq1, seq2) + 1) & 0xFFFFFFFF
        if new_seq == 0:
            new_seq = 1
        struct.pack_into("<II", out, 0x04, new_seq, new_seq)
        new_csum = regf_checksum(out)
        struct.pack_into("<I", out, REGF_CHECKSUM_OFFSET, new_csum)
        return bytes(out), {
            "new_sequence": new_seq,
            "new_checksum": new_csum,
            "old_sequence": [seq1, seq2],
        }


def assert_only_ranges_changed(
    orig: bytes, patched: bytes, allowed_spans: list[tuple[int, int]]
) -> None:
    """Raise RegfError unless every changed byte lies inside allowed_spans."""
    if len(orig) != len(patched):
        raise RegfError(f"patched hive size changed: {len(orig)} -> {len(patched)}")
    spans = sorted(
        (max(0, s), min(len(orig), e)) for s, e in allowed_spans if e > s
    )
    merged: list[tuple[int, int]] = []
    for s, e in spans:
        if merged and s <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], e))
        else:
            merged.append((s, e))
    cursor = 0
    for s, e in merged:
        if cursor < s and orig[cursor:s] != patched[cursor:s]:
            # Locate first differing byte for a helpful diagnostic.
            first = next(
                (i for i in range(cursor, s) if orig[i] != patched[i]), cursor
            )
            raise RegfError(
                f"unexpected byte change outside allowed ranges at offset 0x{first:x}"
            )
        cursor = max(cursor, e)
    if cursor < len(orig) and orig[cursor:] != patched[cursor:]:
        first = next(
            (i for i in range(cursor, len(orig)) if orig[i] != patched[i]), cursor
        )
        raise RegfError(
            f"unexpected byte change outside allowed ranges at offset 0x{first:x}"
        )


def diff_byte_ranges(a: bytes, b: bytes) -> list[tuple[int, int]]:
    """Return contiguous differing byte ranges [(start, end_exclusive), ...]."""
    if len(a) != len(b):
        raise ValueError(f"length mismatch: {len(a)} vs {len(b)}")
    if a == b:
        return []
    ranges: list[tuple[int, int]] = []
    n = len(a)
    i = 0
    while i < n:
        if a[i] != b[i]:
            j = i + 1
            while j < n and a[j] != b[j]:
                j += 1
            ranges.append((i, j))
            i = j
        else:
            i += 1
    return ranges


def verify_patched_hive(
    orig: bytes,
    patched: bytes,
    expectations: list[dict],
    allowed_spans: list[tuple[int, int]],
) -> None:
    """Re-parse a patched hive and verify values, sequence, checksum and diff whitelist."""
    if len(orig) != len(patched):
        raise RegfError(f"patched hive size changed: {len(orig)} -> {len(patched)}")
    hive = RegfHive(patched)
    if not hive.checksum_valid:
        raise RegfError(
            f"patched hive checksum invalid: stored=0x{hive.checksum_stored:08x} "
            f"calc=0x{hive.checksum_calc:08x}"
        )
    if hive.sequence1 != hive.sequence2:
        raise RegfError(
            f"patched hive Sequence1/Sequence2 mismatch: {hive.sequence1} != {hive.sequence2}"
        )
    orig_hive = RegfHive(orig)
    expect_seq = (max(orig_hive.sequence1, orig_hive.sequence2) + 1) & 0xFFFFFFFF
    if expect_seq == 0:
        expect_seq = 1
    if hive.sequence1 != expect_seq:
        raise RegfError(
            f"patched hive sequence {hive.sequence1} != expected {expect_seq}"
        )
    for exp in expectations:
        key = hive.find_path(exp["path"])
        if key is None:
            exp_path = "\\".join(exp["path"])
            raise RegfError(
                f"verification failed: key path missing after patch: {exp_path}"
            )
        vk = hive.find_value(key, exp["value"])
        if vk is None:
            raise RegfError(
                f"verification failed: value {exp['value']!r} missing after patch"
            )
        if vk["data_type"] != REG_DWORD or vk["data_len"] != 4:
            raise RegfError(
                f"verification failed: {exp['value']!r} type/len changed after patch"
            )
        val = struct.unpack("<I", hive.read_value_bytes(vk))[0]
        if val != exp["expected"]:
            raise RegfError(
                f"verification failed: {exp['value']!r} = {val}, expected {exp['expected']}"
            )
    assert_only_ranges_changed(orig, patched, allowed_spans)


def patch_system_hive(data: bytes) -> tuple[bytes, dict]:
    """Patch EnableRuntimeIfpc DWORD -> 0 in a Windows SYSTEM hive.

    Targets:
      ControlSet001\\Services\\Adreno750\\Parameters\\EnableRuntimeIfpc  (required to exist)
      ControlSet002\\Services\\Adreno750\\Parameters\\EnableRuntimeIfpc  (if present)
      + ControlSetNNN from Select\\Current if it points outside {001, 002}.

    Returns (patched_bytes, report). When no value needs changing, returns the
    original bytes untouched with report['changed'] == False.
    """
    hive = RegfHive(data)
    patcher = HivePatcher(hive)
    report: dict = {
        "changed": False,
        "orig_size": len(data),
        "orig_sequence": [hive.sequence1, hive.sequence2],
        "orig_checksum": hive.checksum_stored,
        "orig_checksum_valid": hive.checksum_valid,
        "warnings": list(hive.warnings),
        "targets": [],
        "edits": [],
        "new_sequence": None,
        "new_checksum": None,
        "patched_size": len(data),
    }
    if not hive.checksum_valid:
        report["warnings"].append(
            f"original hive header checksum mismatch "
            f"(stored=0x{hive.checksum_stored:08x}, calc=0x{hive.checksum_calc:08x})"
        )
    if hive.sequence1 != hive.sequence2:
        report["warnings"].append(
            f"original hive sequence numbers differ "
            f"(Sequence1={hive.sequence1}, Sequence2={hive.sequence2}); "
            f"hive was not cleanly flushed, logs will be moved aside and sequence unified"
        )

    # Candidate control sets: ControlSet001, ControlSet002, plus Select\Current if different.
    targets = ["ControlSet001", "ControlSet002"]
    select_key = hive.find_path(["Select"])
    if select_key is not None:
        cur_vk = hive.find_value(select_key, "Current")
        if cur_vk is not None and cur_vk["data_type"] == REG_DWORD and cur_vk["data_len"] == 4:
            cur_val = struct.unpack("<I", hive.read_value_bytes(cur_vk))[0]
            dyn = f"ControlSet{cur_val:03d}"
            if dyn not in targets:
                targets.append(dyn)

    expectations: list[dict] = []
    for cs in targets:
        path = [cs, "Services", "Adreno750", "Parameters"]
        res = patcher.patch_dword(path, "EnableRuntimeIfpc", new_value=0)
        report["targets"].append(res)
        if res["status"] == "patched":
            expectations.append({"path": path, "value": "EnableRuntimeIfpc", "expected": 0})

    if not patcher.edits:
        return data, report

    patched, meta = patcher.apply()
    allowed_spans: list[tuple[int, int]] = [
        (0x04, 0x0C),  # Sequence1 + Sequence2
        (REGF_CHECKSUM_OFFSET, REGF_CHECKSUM_OFFSET + 4),  # header checksum
    ]
    edits_report: list[dict] = []
    for file_off, old, new, label in patcher.edits:
        allowed_spans.append((file_off, file_off + len(new)))
        edits_report.append(
            {
                "offset": file_off,
                "offset_hex": f"0x{file_off:x}",
                "label": label,
                "old": old.hex(),
                "new": new.hex(),
            }
        )
    verify_patched_hive(data, patched, expectations, allowed_spans)
    report.update(
        {
            "changed": True,
            "patched_size": len(patched),
            "new_sequence": meta["new_sequence"],
            "new_checksum": meta["new_checksum"],
            "edits": edits_report,
        }
    )
    return patched, report


# --------------------------------------------------------------------------
# Local self-test hive builder + unit tests (no adb / no USB / no network)
# --------------------------------------------------------------------------
def _align8(n: int) -> int:
    return (n + 7) & ~7


def _cell_total(payload_len: int) -> int:
    return _align8(4 + payload_len)


def _pack_cell(payload: bytes) -> bytes:
    total = _cell_total(len(payload))
    return struct.pack("<i", -total) + payload.ljust(total - 4, b"\x00")


def _nk_payload(
    name: str,
    num_subkeys: int,
    subkeys_off: int,
    num_values: int,
    values_off: int,
) -> bytes:
    raw = name.encode("latin-1")
    p = bytearray(0x4C)
    p[0:2] = b"nk"
    struct.pack_into("<H", p, 0x02, KEY_COMP_NAME)
    struct.pack_into("<Q", p, 0x04, 0x01DC000000000000)
    struct.pack_into("<I", p, 0x14, num_subkeys)
    struct.pack_into("<I", p, 0x1C, subkeys_off)
    struct.pack_into("<I", p, 0x24, num_values)
    struct.pack_into("<I", p, 0x28, values_off)
    struct.pack_into("<H", p, 0x48, len(raw))
    return bytes(p) + raw


def _lf_lh_payload(sig: bytes, targets: list[int], hash_val: int) -> bytes:
    p = bytearray(4 + 8 * len(targets))
    p[0:2] = sig
    struct.pack_into("<H", p, 0x02, len(targets))
    for i, off in enumerate(targets):
        struct.pack_into("<II", p, 4 + i * 8, off, hash_val)
    return bytes(p)


def _li_ri_payload(sig: bytes, targets: list[int]) -> bytes:
    p = bytearray(4 + 4 * len(targets))
    p[0:2] = sig
    struct.pack_into("<H", p, 0x02, len(targets))
    for i, off in enumerate(targets):
        struct.pack_into("<I", p, 4 + i * 4, off)
    return bytes(p)


def _vk_payload(
    name: str,
    value: int,
    *,
    out_of_line: bool = False,
    data_cell_off: int = 0,
) -> bytes:
    raw = name.encode("latin-1")
    p = bytearray(0x14 + len(raw))
    p[0:2] = b"vk"
    struct.pack_into("<H", p, 0x02, len(raw))
    if out_of_line:
        struct.pack_into("<I", p, 0x04, 4)  # data length (not inline)
        struct.pack_into("<I", p, 0x08, data_cell_off)
    else:
        struct.pack_into("<I", p, 0x04, VK_DATA_INLINE_FLAG | 4)
        struct.pack_into("<I", p, 0x08, value)  # inline data bytes (LE DWORD)
    struct.pack_into("<I", p, 0x0C, REG_DWORD)
    struct.pack_into("<H", p, 0x10, VALUE_COMP_NAME)
    p[0x14:] = raw
    return bytes(p)


def build_test_hive_bytes(
    *, out_of_line_cs2: bool = True, initial_value: int = 1, bin_size: int = 0x1000
) -> tuple[bytes, dict[str, int]]:
    """Build a minimal but structurally valid regf SYSTEM-like hive.

    Layout exercises every subkey list type (lf, lh, li, ri), ControlSet001 and
    ControlSet002, an extra Select\\Current key, inline and out-of-line DWORDs.
    Returns (hive_bytes, cell_offsets).
    """
    slots = [
        "root",
        "lf_root",
        "cs1",
        "lh_cs1",
        "svc1",
        "li_svc1",
        "adreno1",
        "ri_adreno1",
        "lf_param1",
        "param1",
        "vals1",
        "vk_ifpc1",
        "vk_probe1",
        "cs2",
        "lh_cs2",
        "svc2",
        "li_svc2",
        "adreno2",
        "ri_adreno2",
        "lf_param2",
        "param2",
        "vals2",
        "vk_ifpc2",
        "vk_probe2",
        "data_ifpc2",
        "select",
        "vals_select",
        "vk_current",
    ]

    def make_payloads(off: dict[str, int]) -> dict[str, bytes]:
        p: dict[str, bytes] = {}
        p["root"] = _nk_payload("ROOT", 3, off["lf_root"], 0, NO_CELL)
        p["lf_root"] = _lf_lh_payload(
            b"lf", [off["cs1"], off["cs2"], off["select"]], 0x11111111
        )

        p["cs1"] = _nk_payload("ControlSet001", 1, off["lh_cs1"], 0, NO_CELL)
        p["lh_cs1"] = _lf_lh_payload(b"lh", [off["svc1"]], 0x22222222)
        p["svc1"] = _nk_payload("Services", 1, off["li_svc1"], 0, NO_CELL)
        p["li_svc1"] = _li_ri_payload(b"li", [off["adreno1"]])
        p["adreno1"] = _nk_payload("Adreno750", 1, off["ri_adreno1"], 0, NO_CELL)
        p["ri_adreno1"] = _li_ri_payload(b"ri", [off["lf_param1"]])
        p["lf_param1"] = _lf_lh_payload(b"lf", [off["param1"]], 0x33333333)
        p["param1"] = _nk_payload("Parameters", 0, NO_CELL, 2, off["vals1"])
        p["vals1"] = struct.pack("<II", off["vk_ifpc1"], off["vk_probe1"])
        p["vk_ifpc1"] = _vk_payload("EnableRuntimeIfpc", initial_value, out_of_line=False)
        p["vk_probe1"] = _vk_payload("ProbeGmuOnce", 1, out_of_line=False)

        p["cs2"] = _nk_payload("ControlSet002", 1, off["lh_cs2"], 0, NO_CELL)
        p["lh_cs2"] = _lf_lh_payload(b"lh", [off["svc2"]], 0x44444444)
        p["svc2"] = _nk_payload("Services", 1, off["li_svc2"], 0, NO_CELL)
        p["li_svc2"] = _li_ri_payload(b"li", [off["adreno2"]])
        p["adreno2"] = _nk_payload("Adreno750", 1, off["ri_adreno2"], 0, NO_CELL)
        p["ri_adreno2"] = _li_ri_payload(b"ri", [off["lf_param2"]])
        p["lf_param2"] = _lf_lh_payload(b"lf", [off["param2"]], 0x55555555)
        p["param2"] = _nk_payload("Parameters", 0, NO_CELL, 2, off["vals2"])
        p["vals2"] = struct.pack("<II", off["vk_ifpc2"], off["vk_probe2"])
        p["vk_ifpc2"] = _vk_payload(
            "EnableRuntimeIfpc",
            initial_value,
            out_of_line=out_of_line_cs2,
            data_cell_off=off["data_ifpc2"] if out_of_line_cs2 else 0,
        )
        p["vk_probe2"] = _vk_payload("ProbeGmuOnce", 1, out_of_line=False)
        p["data_ifpc2"] = struct.pack("<I", initial_value)

        p["select"] = _nk_payload("Select", 0, NO_CELL, 1, off["vals_select"])
        p["vals_select"] = struct.pack("<I", off["vk_current"])
        p["vk_current"] = _vk_payload("Current", 1, out_of_line=False)
        return p

    # Pass 1: compute cell layout offsets (payload sizes don't depend on offset values).
    zero_off = {name: 0 for name in slots}
    first_pass = make_payloads(zero_off)
    offsets: dict[str, int] = {}
    cursor = 0x20  # after 32-byte hbin header
    for name in slots:
        offsets[name] = cursor
        cursor += _cell_total(len(first_pass[name]))

    if cursor + 8 > bin_size or (bin_size - cursor) % 8 != 0:
        raise AssertionError(
            f"self-test hive layout does not fit: used={cursor} bin={bin_size}"
        )

    # Pass 2: build real payloads with actual offsets and serialize cells.
    payloads = make_payloads(offsets)
    bins = bytearray()
    hbin_hdr = bytearray(0x20)
    hbin_hdr[0:4] = b"hbin"
    struct.pack_into("<I", hbin_hdr, 0x04, 0)  # offset relative to first bin
    struct.pack_into("<I", hbin_hdr, 0x08, bin_size)
    bins += hbin_hdr
    for name in slots:
        cell = _pack_cell(payloads[name])
        assert len(cell) == _cell_total(len(payloads[name]))
        bins += cell
    free_len = bin_size - len(bins)
    bins += struct.pack("<i", free_len) + b"\x00" * (free_len - 4)
    assert len(bins) == bin_size

    # Base block (4096 bytes).
    hdr = bytearray(REGF_HEADER_SIZE)
    hdr[0:4] = REGF_MAGIC
    struct.pack_into("<II", hdr, 0x04, 0x1234, 0x1234)  # Sequence1 == Sequence2
    struct.pack_into("<Q", hdr, 0x0C, 0x01DC000000000000)
    struct.pack_into("<I", hdr, 0x14, 1)  # Major
    struct.pack_into("<I", hdr, 0x18, 5)  # Minor
    struct.pack_into("<I", hdr, 0x1C, 0)  # primary hive
    struct.pack_into("<I", hdr, 0x20, 1)  # Format
    struct.pack_into("<I", hdr, 0x24, offsets["root"])
    struct.pack_into("<I", hdr, 0x28, len(bins))  # hive bins data size
    struct.pack_into("<I", hdr, 0x2C, 1)  # Cluster factor
    fname = r"\SystemRoot\System32\Config\SYSTEM"[:32].encode("utf-16-le")
    hdr[0x30 : 0x30 + len(fname)] = fname
    struct.pack_into("<I", hdr, REGF_CHECKSUM_OFFSET, regf_checksum(hdr))

    return bytes(hdr) + bytes(bins), offsets


def _read_dword_at_path(hive: RegfHive, path: list[str], value_name: str) -> int:
    key = hive.find_path(path)
    if key is None:
        joined = "\\".join(path)
        raise AssertionError(f"key path not found: {joined}")
    vk = hive.find_value(key, value_name)
    if vk is None:
        raise AssertionError(f"value not found: {value_name}")
    return struct.unpack("<I", hive.read_value_bytes(vk))[0]


def run_self_test() -> int:
    """Local-only unit tests: builds a regf hive in /tmp, patches it, verifies everything."""
    print("[self-test] 开始本地 regf hive 解析/修补单元测试（不会调用 adb / 不碰 USB / 平板）")
    workdir = Path(tempfile.mkdtemp(prefix="ifpc_selftest_", dir="/tmp"))

    # 1) Checksum algorithm: XOR32 + sentinel normalization.
    zero508 = b"\x00" * REGF_CHECKSUM_SPAN
    assert regf_checksum(zero508) == 1, "XOR=0 must normalize to 1"
    ff = bytearray(REGF_CHECKSUM_SPAN)
    struct.pack_into("<I", ff, 0, 0xFFFFFFFF)
    assert regf_checksum(ff) == 0xFFFFFFFE, "XOR=0xFFFFFFFF must normalize to 0xFFFFFFFE"
    assert regf_checksum(zero508 + b"\xff" * 16) == 1, "checksum must only cover 0x000..0x1FB"
    print("[self-test] 1/8 regf XOR-32 校验和与哨兵归一化 (0->1, 0xFFFFFFFF->0xFFFFFFFE) ... OK")

    # 2) Build a minimal valid hive (inline CS1, out-of-line CS2, all list types).
    hive_bytes, offsets = build_test_hive_bytes(out_of_line_cs2=True, initial_value=1)
    hive_path = workdir / "SYSTEM_selftest.hiv"
    hive_path.write_bytes(hive_bytes)
    assert len(hive_bytes) == 0x2000
    for slot, sig in (
        ("lf_root", b"lf"),
        ("lh_cs1", b"lh"),
        ("li_svc1", b"li"),
        ("ri_adreno1", b"ri"),
        ("lf_param1", b"lf"),
        ("lh_cs2", b"lh"),
        ("li_svc2", b"li"),
        ("ri_adreno2", b"ri"),
    ):
        cell_start = 0x1000 + offsets[slot] + 4
        assert hive_bytes[cell_start : cell_start + 2] == sig
    print(
        f"[self-test] 2/8 构造最小合法 SYSTEM hive ({len(hive_bytes)} B, "
        f"lf/lh/li/ri + inline/out-of-line DWORD) 写入 {hive_path} ... OK"
    )

    # 3) Parse original hive and verify initial values.
    hive = RegfHive(hive_bytes)
    assert hive.checksum_valid, "original hive checksum should be valid"
    assert hive.sequence1 == hive.sequence2 == 0x1234
    assert hive.root_nk["name"] == "ROOT"
    p1 = ["ControlSet001", "Services", "Adreno750", "Parameters"]
    p2 = ["ControlSet002", "Services", "Adreno750", "Parameters"]
    assert _read_dword_at_path(hive, p1, "EnableRuntimeIfpc") == 1
    assert _read_dword_at_path(hive, p2, "EnableRuntimeIfpc") == 1
    assert _read_dword_at_path(hive, p1, "ProbeGmuOnce") == 1
    assert _read_dword_at_path(hive, p2, "ProbeGmuOnce") == 1
    assert _read_dword_at_path(hive, ["Select"], "Current") == 1
    vk1 = hive.find_value(hive.find_path(p1), "EnableRuntimeIfpc")
    vk2 = hive.find_value(hive.find_path(p2), "EnableRuntimeIfpc")
    assert vk1["inline"] is True and vk1["data_len"] == 4
    assert vk2["inline"] is False and vk2["data_len"] == 4
    print("[self-test] 3/8 解析原始 hive: 两种 ControlSet 的 EnableRuntimeIfpc=1 (inline + out-of-line) ... OK")

    # 4) Patch: 1 -> 0 in ControlSet001 + ControlSet002.
    patched, report = patch_system_hive(hive_bytes)
    assert report["changed"] is True, f"expected changed=True, got {report}"
    statuses = {t["target"]: t for t in report["targets"]}
    t1 = "ControlSet001\\Services\\Adreno750\\Parameters\\EnableRuntimeIfpc"
    t2 = "ControlSet002\\Services\\Adreno750\\Parameters\\EnableRuntimeIfpc"
    assert statuses[t1]["status"] == "patched" and statuses[t1]["old_value"] == 1, statuses[t1]
    assert statuses[t2]["status"] == "patched" and statuses[t2]["old_value"] == 1, statuses[t2]
    assert report["new_sequence"] == 0x1235
    assert len(report["edits"]) == 2
    print("[self-test] 4/8 修补 ControlSet001 + ControlSet002 EnableRuntimeIfpc: 1 -> 0 ... OK")

    # 5) Verify patched bytes: re-parse, checksum, sequence, untouched values, diff whitelist.
    hive_p = RegfHive(patched)
    assert hive_p.checksum_valid
    assert hive_p.sequence1 == hive_p.sequence2 == 0x1235
    assert struct.unpack_from("<I", patched, 0x1FC)[0] == regf_checksum(patched)
    assert _read_dword_at_path(hive_p, p1, "EnableRuntimeIfpc") == 0
    assert _read_dword_at_path(hive_p, p2, "EnableRuntimeIfpc") == 0
    assert _read_dword_at_path(hive_p, p1, "ProbeGmuOnce") == 1
    assert _read_dword_at_path(hive_p, p2, "ProbeGmuOnce") == 1
    assert _read_dword_at_path(hive_p, ["Select"], "Current") == 1
    diffs = diff_byte_ranges(hive_bytes, patched)
    allowed_spans = [
        (0x04, 0x0C),
        (REGF_CHECKSUM_OFFSET, REGF_CHECKSUM_OFFSET + 4),
        (report["edits"][0]["offset"], report["edits"][0]["offset"] + 4),
        (report["edits"][1]["offset"], report["edits"][1]["offset"] + 4),
    ]
    for start, end in diffs:
        assert any(s <= start and end <= e for s, e in allowed_spans), (
            f"unexpected diff range 0x{start:x}..0x{end:x}"
        )
    assert_only_ranges_changed(hive_bytes, patched, allowed_spans)
    patched_path = workdir / "SYSTEM_selftest_patched.hiv"
    patched_path.write_bytes(patched)
    assert patched_path.read_bytes() == patched
    print(
        f"[self-test] 5/8 复核修补: 值=0 / 其它值不变 / 序列号 0x1234->0x1235 / "
        f"校验和 0x{report['new_checksum']:08x} / 差异仅 {sum(e - s for s, e in diffs)} 字节 ... OK"
    )

    # 6) Idempotency: patching the patched hive is a no-op with identical bytes.
    patched2, report2 = patch_system_hive(patched)
    assert report2["changed"] is False, report2
    assert patched2 == patched, "second patch must not change already-zero hive"
    assert all(t["status"] == "already_zero" for t in report2["targets"]), report2["targets"]
    # A hive built with initial_value=0 is untouched as well.
    zero_hive_bytes, _ = build_test_hive_bytes(out_of_line_cs2=False, initial_value=0)
    zero_patched, zero_report = patch_system_hive(zero_hive_bytes)
    assert zero_report["changed"] is False and zero_patched == zero_hive_bytes
    print("[self-test] 6/8 幂等性: 已是 0 的 hive 再次修补 -> changed=False 字节完全一致 ... OK")

    # 7) Negative / error-path tests.
    # 7a) Bad magic rejected.
    try:
        RegfHive(b"NOPE" + hive_bytes[4:])
        raise AssertionError("bad magic should raise RegfHeaderError")
    except RegfHeaderError:
        pass
    # 7b) Truncated hive rejected.
    try:
        RegfHive(hive_bytes[:0x800])
        raise AssertionError("truncated hive should raise RegfHeaderError")
    except RegfHeaderError:
        pass
    # 7c) Corrupted header checksum is detected and reported, then fixed by patching.
    corrupt = bytearray(hive_bytes)
    corrupt[0x10] ^= 0x01  # flip a byte inside checksummed header region (not seq/checksum)
    try:
        bad_hive = RegfHive(bytes(corrupt))
        assert bad_hive.checksum_valid is False
    except RegfError:
        pass
    corrupt_patched, corrupt_report = patch_system_hive(bytes(corrupt))
    assert corrupt_report["changed"] is True
    assert any("checksum" in w for w in corrupt_report["warnings"]), corrupt_report["warnings"]
    assert RegfHive(corrupt_patched).checksum_valid
    # 7d) Missing key path returns missing_key without edits.
    patcher_missing = HivePatcher(RegfHive(hive_bytes))
    res_missing = patcher_missing.patch_dword(
        ["ControlSet001", "Services", "NoSuchService", "Parameters"], "EnableRuntimeIfpc", 0
    )
    assert res_missing["status"] == "missing_key" and not patcher_missing.edits
    # 7e) Unexpected byte change outside allowed spans is caught.
    tampered = bytearray(patched)
    tampered[0x200] ^= 0xFF  # body byte far away from any allowed edit
    try:
        assert_only_ranges_changed(hive_bytes, bytes(tampered), allowed_spans)
        raise AssertionError("tampered hive should raise RegfError")
    except RegfError:
        pass
    # 7f) Missing value returns missing_value.
    patcher_missing_val = HivePatcher(RegfHive(hive_bytes))
    res_mv = patcher_missing_val.patch_dword(p1, "DoesNotExist", 0)
    assert res_mv["status"] == "missing_value"
    print("[self-test] 7/8 异常场景: 坏魔数/截断/校验和损坏告警+修复/缺失键值/越界修改检测 ... OK")

    # 8) Device apply-script generator syntax check (local `sh -n`, never run on device).
    script_text = build_apply_script(
        mount_point=DEFAULT_MOUNT_POINT,
        expected_sha256="0" * 64,
        expected_size=123456,
    )
    script_path = workdir / "ifpc_apply_selftest.sh"
    script_path.write_text(script_text, encoding="utf-8", newline="\n")
    sh_bin = shutil.which("sh")
    if sh_bin:
        chk = subprocess.run([sh_bin, "-n", str(script_path)], capture_output=True, text=True)
        assert chk.returncode == 0, f"apply script syntax error: {chk.stderr}"
        print("[self-test] 8/8 设备端回写脚本生成 + 本地 `sh -n` 语法检查 ... OK")
    else:
        print("[self-test] 8/8 设备端回写脚本生成 OK（未找到本地 sh，跳过 sh -n）")

    print(f"[self-test] ALL PASSED (测试产物目录: {workdir})")
    return 0


# --------------------------------------------------------------------------
# Device-side shell script generator
# --------------------------------------------------------------------------
def build_apply_script(*, mount_point: str, expected_sha256: str, expected_size: int) -> str:
    """Generate the on-device (Android /system/bin/sh) apply script."""
    cfg = f"{mount_point}/Windows/System32/config"
    return f"""#!/system/bin/sh
# Generated by scripts/adb_fix_ifpc_and_pull_logs.py — executed via `su -c 'sh ...'`
set -u
CFG="{cfg}"
TMP_IN="{REMOTE_TMP_PATCHED}"
EXPECTED_SHA="{expected_sha256}"
EXPECTED_SIZE="{expected_size}"

fail() {{
  echo "IFPC_FAIL:$1"
  exit "$2"
}}

[ -d "$CFG" ] || fail "config_dir_missing" 20
[ -f "$CFG/SYSTEM" ] || fail "system_hive_missing" 21
[ -f "$TMP_IN" ] || fail "patched_tmp_missing" 22

got_sha=$(sha256sum "$TMP_IN" | awk '{{print $1}}')
[ "$got_sha" = "$EXPECTED_SHA" ] || fail "tmp_sha_mismatch:$got_sha" 23

got_size=$(stat -c %s "$TMP_IN" 2>/dev/null || wc -c < "$TMP_IN" | tr -d ' ')
[ "$got_size" = "$EXPECTED_SIZE" ] || fail "tmp_size_mismatch:$got_size" 24

# 1) Pristine backup of original SYSTEM (first run only; never overwrite).
if [ ! -e "$CFG/SYSTEM.bak_ifpc" ]; then
  cp "$CFG/SYSTEM" "$CFG/SYSTEM.bak_ifpc" || fail "backup_system_failed" 25
  echo "IFPC_INFO:backup_created=SYSTEM.bak_ifpc"
else
  echo "IFPC_INFO:backup_exists=SYSTEM.bak_ifpc"
fi

# 2) Move non-empty registry transaction logs out of the way so Windows cannot
#    replay stale transactions over the patched primary hive.
for lg in SYSTEM.LOG1 SYSTEM.LOG2 SYSTEM.LOG; do
  f="$CFG/$lg"
  if [ -s "$f" ]; then
    bak="$f.bak_ifpc"
    if [ -e "$bak" ]; then
      bak="$f.bak_ifpc.$(date +%s)"
    fi
    mv "$f" "$bak" || fail "rename_log_failed:$lg" 26
    echo "IFPC_INFO:moved_log=$lg->$(basename "$bak")"
  elif [ -e "$f" ]; then
    echo "IFPC_INFO:empty_log_left=$lg"
  fi
done

# 3) Overwrite SYSTEM in place (keeps inode / NTFS ACLs; patched size == original size).
if ! dd if="$TMP_IN" of="$CFG/SYSTEM" bs=4096 conv=notrunc,fsync 2>/dev/null; then
  cat "$TMP_IN" > "$CFG/SYSTEM" || fail "write_system_failed" 27
  sync
fi

# 4) Verify on-device sha256 + size + regf magic.
new_sha=$(sha256sum "$CFG/SYSTEM" | awk '{{print $1}}')
[ "$new_sha" = "$EXPECTED_SHA" ] || fail "verify_sha_mismatch:$new_sha" 28
new_size=$(stat -c %s "$CFG/SYSTEM" 2>/dev/null || wc -c < "$CFG/SYSTEM" | tr -d ' ')
[ "$new_size" = "$EXPECTED_SIZE" ] || fail "verify_size_mismatch:$new_size" 29
magic=$(head -c 4 "$CFG/SYSTEM" 2>/dev/null)
[ "$magic" = "regf" ] || fail "verify_magic_failed" 30

sync
echo "IFPC_INFO:new_sha256=$new_sha"
echo "IFPC_INFO:new_size=$new_size"
echo "IFPC_APPLY_OK"
exit 0
"""


# --------------------------------------------------------------------------
# adb helpers (only used by run_live, never by --self-test)
# --------------------------------------------------------------------------
def find_adb() -> str:
    """Locate adb: PATH, then ~/Library/Android/sdk/platform-tools/adb, then /opt/homebrew/bin/adb."""
    candidates: list[str] = []
    w = shutil.which("adb")
    if w:
        candidates.append(w)
    candidates.extend(
        [
            str(Path.home() / "Library" / "Android" / "sdk" / "platform-tools" / "adb"),
            "/opt/homebrew/bin/adb",
            "/usr/local/bin/adb",
        ]
    )
    seen: set[str] = set()
    for cand in candidates:
        if not cand or cand in seen:
            continue
        seen.add(cand)
        p = Path(cand)
        if p.is_file() and os.access(p, os.X_OK):
            return str(p)
    raise SystemExit(
        "[ERROR] 未找到 adb。已查找: PATH, ~/Library/Android/sdk/platform-tools/adb, "
        "/opt/homebrew/bin/adb, /usr/local/bin/adb。请先安装 Android platform-tools。"
    )


def list_adb_devices(adb: str) -> list[tuple[str, str, str]]:
    """Return [(serial, state, model)] from `adb devices -l`."""
    res = subprocess.run(
        [adb, "devices", "-l"], capture_output=True, text=True, timeout=30
    )
    if res.returncode != 0:
        raise SystemExit(f"[ERROR] adb devices 失败 (rc={res.returncode}): {res.stderr.strip()}")
    devices: list[tuple[str, str, str]] = []
    for line in res.stdout.splitlines():
        line = line.strip()
        if not line or line.startswith("List of devices") or line.startswith("*"):
            continue
        parts = line.split()
        if len(parts) >= 2:
            serial, state = parts[0], parts[1]
            model = ""
            for token in parts[2:]:
                if token.startswith("model:"):
                    model = token.split(":", 1)[1]
            devices.append((serial, state, model))
    return devices


def select_device(adb: str, requested_serial: str) -> str:
    devices = list_adb_devices(adb)
    if requested_serial:
        for serial, state, _model in devices:
            if serial == requested_serial:
                if state != "device":
                    raise SystemExit(
                        f"[ERROR] 设备 {serial} 当前状态为 '{state}'（需要 'device'）。"
                        "请解锁平板并在弹窗中允许 USB 调试。"
                    )
                return serial
        raise SystemExit(
            f"[ERROR] 未找到 serial={requested_serial} 的设备。当前设备: "
            + (", ".join(f"{s}({st})" for s, st, _ in devices) or "无")
        )
    ready = [serial for serial, state, _model in devices if state == "device"]
    if len(ready) == 1:
        return ready[0]
    if len(ready) == 0:
        detail = ", ".join(f"{s}({st})" for s, st, _ in devices) or "无"
        raise SystemExit(
            f"[ERROR] 没有处于 device 状态的 adb 设备。当前: {detail}\n"
            "       请确认 USB 已连接、平板上已允许 USB 调试，必要时执行 `adb devices` 查看。"
        )
    raise SystemExit(
        "[ERROR] 检测到多个在线设备，请用 --serial 指定目标: "
        + ", ".join(ready)
    )


class AdbClient:
    """Thin adb wrapper for a specific device serial, always running via `su -c`."""

    def __init__(self, adb: str, serial: str):
        self.adb = adb
        self.serial = serial

    def shell(self, command: str, timeout: int = 60) -> subprocess.CompletedProcess:
        """Run a raw device shell command line (adb shell propagates exit code)."""
        return subprocess.run(
            [self.adb, "-s", self.serial, "shell", command],
            capture_output=True,
            text=True,
            errors="replace",
            timeout=timeout,
        )

    def su(self, command: str, timeout: int = 120) -> subprocess.CompletedProcess:
        """Run `su -c <command>` on device; command is shell-quoted for mksh."""
        return self.shell(f"su -c {shlex.quote(command)}", timeout=timeout)

    def su_checked(self, command: str, timeout: int = 120, what: str = "") -> str:
        res = self.su(command, timeout=timeout)
        if res.returncode != 0:
            detail = (res.stderr or res.stdout or "").strip().replace("\n", " | ")[:400]
            label = f" ({what})" if what else ""
            raise RuntimeError(
                f"设备命令失败{label} rc={res.returncode}: {command}\n  {detail}"
            )
        return res.stdout

    def push(self, local_path: Path, remote_path: str, timeout: int = 300) -> None:
        res = subprocess.run(
            [self.adb, "-s", self.serial, "push", str(local_path), remote_path],
            capture_output=True,
            text=True,
            errors="replace",
            timeout=timeout,
        )
        if res.returncode != 0:
            raise RuntimeError(
                f"adb push {local_path} -> {remote_path} 失败 (rc={res.returncode}): "
                f"{(res.stderr or res.stdout).strip()[:400]}"
            )

    def pull_remote_file(
        self, remote_path: str, local_path: Path, tmp_name: str, label: str
    ) -> bool:
        """Copy remote_path to /data/local/tmp/<tmp_name>, verify sha256, then adb pull.

        Returns True on success, False if remote_path does not exist.
        Uses a .part file + os.replace for atomic local updates and verifies
        SHA-256 between device and host.
        """
        q = shlex.quote(remote_path)
        exists = self.su_checked(
            f"if [ -f {q} ]; then echo EXISTS; else echo MISSING; fi",
            what=f"check {label}",
        ).strip()
        if exists != "EXISTS":
            return False

        tmp_remote = f"/data/local/tmp/{tmp_name}"
        self.su_checked(
            f"cp {q} {shlex.quote(tmp_remote)} && chmod 644 {shlex.quote(tmp_remote)} && sync",
            what=f"stage {label}",
        )
        sha_out = self.su_checked(f"sha256sum {shlex.quote(tmp_remote)}", what=f"sha256 {label}")
        expected = sha_out.strip().split()[0].lower() if sha_out.strip() else ""
        if len(expected) != 64:
            raise RuntimeError(f"无法解析设备端 sha256sum 输出 ({label}): {sha_out!r}")

        local_path.parent.mkdir(parents=True, exist_ok=True)
        part_path = local_path.with_name(local_path.name + ".part")
        if part_path.exists():
            part_path.unlink()
        res = subprocess.run(
            [self.adb, "-s", self.serial, "pull", tmp_remote, str(part_path)],
            capture_output=True,
            text=True,
            errors="replace",
            timeout=600,
        )
        # Always clean up device temp file.
        self.su(f"rm -f {shlex.quote(tmp_remote)}")
        if res.returncode != 0:
            raise RuntimeError(
                f"adb pull {tmp_remote} 失败 (rc={res.returncode}): "
                f"{(res.stderr or res.stdout).strip()[:400]}"
            )
        actual = sha256_file(part_path)
        if actual != expected:
            try:
                part_path.unlink()
            except OSError:
                pass
            raise RuntimeError(
                f"拉取 {label} 校验失败: 设备 sha256={expected} 本地={actual}"
            )
        os.replace(part_path, local_path)
        return True


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


# --------------------------------------------------------------------------
# Mounting / pulling / patching / applying (live flow)
# --------------------------------------------------------------------------
def detect_block_device(client: AdbClient) -> str:
    for cand in DEVICE_CANDIDATES:
        out = client.su_checked(
            f"if [ -b {cand} ]; then echo YES; else echo NO; fi", what=f"probe {cand}"
        ).strip()
        if out == "YES":
            return cand
    raise SystemExit(
        "[ERROR] 平板上未找到 WoA NTFS 分区块设备（已检查: "
        + ", ".join(DEVICE_CANDIDATES)
        + "）"
    )


def find_ntfs3g(client: AdbClient) -> str | None:
    for cand in (
        "/system/bin/ntfs-3g",
        "/vendor/bin/ntfs-3g",
        "/system/xbin/ntfs-3g",
        "/sbin/ntfs-3g",
        "/data/local/tmp/ntfs-3g",
        "/system/bin/mount.ntfs-3g",
    ):
        out = client.su_checked(
            f"if [ -x {cand} ]; then echo YES; else echo NO; fi", what=f"probe {cand}"
        ).strip()
        if out == "YES":
            return cand
    # Also resolve via PATH inside su shell (command -v).
    res = client.su("command -v ntfs-3g 2>/dev/null || true")
    path = (res.stdout or "").strip().splitlines()
    if path and path[0].startswith("/"):
        return path[0].strip()
    return None


def mount_woa_partition(client: AdbClient, dev: str, mnt: str) -> str:
    """Mount the WoA NTFS partition rw at mnt; returns the mount method label."""
    # Clean up stale mountpoint state.
    client.su(f"umount {mnt} 2>/dev/null || umount -l {mnt} 2>/dev/null || true")
    client.su_checked(f"mkdir -p {mnt}", what="mkdir mountpoint")

    # If ColorOS/vold auto-mounted the same partition elsewhere, unmount it first.
    canon_out = client.su_checked(f"readlink -f {dev} 2>/dev/null || echo {dev}")
    canon = canon_out.strip().splitlines()[0] if canon_out.strip() else dev
    mounts_out = client.su_checked("cat /proc/mounts")
    for line in mounts_out.splitlines():
        fields = line.split()
        if len(fields) < 2:
            continue
        src, target = fields[0], fields[1]
        if src in (dev, canon) and target != mnt:
            print(f"      [i] 发现已有挂载 {src} -> {target}，先卸载 ...")
            client.su(
                f"umount {shlex.quote(target)} 2>/dev/null || "
                f"umount -l {shlex.quote(target)} 2>/dev/null || true"
            )

    attempts: list[tuple[str, str]] = [
        ("ntfs3 (clean rw)", f"mount -t ntfs3 -o rw,umask=0000,iocharset=utf8 {dev} {mnt}"),
        (
            "ntfs3 (force+nohibernate)",
            f"mount -t ntfs3 -o rw,umask=0000,iocharset=utf8,force,nohibernate {dev} {mnt}",
        ),
        ("ntfs3 (force)", f"mount -t ntfs3 -o rw,umask=0000,force {dev} {mnt}"),
        ("ntfs3 (nohibernate)", f"mount -t ntfs3 -o rw,umask=0000,nohibernate {dev} {mnt}"),
        ("ntfs3 (minimal)", f"mount -t ntfs3 -o rw,umask=0000 {dev} {mnt}"),
        (
            "ntfs (kernel legacy)",
            f"mount -t ntfs -o rw,iocharset=utf8,umask=0000 {dev} {mnt}",
        ),
    ]
    ntfs3g = find_ntfs3g(client)
    if ntfs3g:
        attempts.append(
            (
                f"ntfs-3g ({ntfs3g})",
                f"{ntfs3g} -o rw,umask=0000,big_writes {dev} {mnt}",
            )
        )
    attempts.append(
        ("fuse.ntfs", f"mount -t fuse.ntfs -o rw,umask=0000 {dev} {mnt}")
    )

    errors: list[str] = []
    probe_file = f"{mnt}/.ifpc_rw_probe"
    for label, cmd in attempts:
        res = client.su(cmd, timeout=60)
        if res.returncode != 0:
            detail = (res.stderr or res.stdout or "").strip().replace("\n", " | ")[:200]
            errors.append(f"{label}: rc={res.returncode} {detail}")
            client.su(f"umount {mnt} 2>/dev/null || true")
            continue
        chk = client.su(
            f"touch {probe_file} 2>/dev/null && rm -f {probe_file} 2>/dev/null && echo RW_OK"
        )
        if chk.returncode == 0 and "RW_OK" in chk.stdout:
            print(f"[OK] 已读写挂载 {dev} -> {mnt}（方式: {label}）")
            return label
        errors.append(
            f"{label}: mount rc=0 但写入探针失败（可能被挂载为只读或卷被锁定）"
        )
        client.su(f"umount {mnt} 2>/dev/null || umount -l {mnt} 2>/dev/null || true")

    raise SystemExit(
        "[ERROR] 挂载 WoA NTFS 分区失败（全部方式均不可写或不可挂载）:\n  "
        + "\n  ".join(errors)
    )


def unmount_woa_partition(client: AdbClient, mnt: str) -> None:
    client.su(
        f"sync; umount {mnt} 2>/dev/null || umount -l {mnt} 2>/dev/null || true; "
        f"rmdir {mnt} 2>/dev/null || true"
    )
    res = client.su("cat /proc/mounts")
    still_mounted = any(
        len(line.split()) >= 2 and line.split()[1] == mnt
        for line in (res.stdout or "").splitlines()
    )
    if still_mounted:
        print(f"[WARN] {mnt} 仍出现在 /proc/mounts 中，请手动检查")
    else:
        print(f"[OK] 已卸载 {mnt}")


def print_log_tail(path: Path, lines: int = 40) -> None:
    text = path.read_text(encoding="utf-8", errors="replace")
    all_lines = text.splitlines()
    print(f"----- {path} 最后 {lines} 行（共 {len(all_lines)} 行，{path.stat().st_size} B）-----")
    if not all_lines:
        print("  <空文件>")
    else:
        for ln in all_lines[-lines:]:
            print("  " + ln)
    if not text.endswith("\n") and all_lines:
        print("  <末尾无换行>")
    print("----- 日志结束 -----")


def print_patch_report(report: dict) -> None:
    print(
        f"      原始序列号: Sequence1={report['orig_sequence'][0]} "
        f"Sequence2={report['orig_sequence'][1]} | "
        f"原校验和=0x{report['orig_checksum']:08x} "
        f"({'有效' if report['orig_checksum_valid'] else '不匹配'})"
    )
    for w in report.get("warnings", []):
        print(f"      [WARN] {w}")
    for t in report.get("targets", []):
        st = t["status"]
        if st == "patched":
            print(
                f"      [PATCH] {t['target']}: {t['old_value']} -> {t['new_value']} "
                f"({'inline' if t.get('inline') else 'out-of-line'}, "
                f"offset=0x{t.get('file_offset', 0):x})"
            )
        elif st == "already_zero":
            print(f"      [OK]    {t['target']}: 已是 0")
        elif st == "missing_key":
            print(f"      [WARN]  未找到键路径: {t['target']}（跳过）")
        elif st == "missing_value":
            print(f"      [WARN]  键存在但未找到值: {t['target']}（跳过）")
        else:
            print(f"      [INFO]  {t['target']}: {st}")
    if report.get("changed"):
        print(
            f"      新序列号: Sequence1=Sequence2={report['new_sequence']} | "
            f"新校验和=0x{report['new_checksum']:08x} | "
            f"大小={report['patched_size']:,} B（不变）"
        )
        for e in report.get("edits", []):
            print(f"      修改字节: {e['offset_hex']} [{e['label']}] {e['old']} -> {e['new']}")
    else:
        print("      无需修改 SYSTEM hive（无 EnableRuntimeIfpc=1 需要改 0）")


def run_live(args: argparse.Namespace) -> int:
    mnt = DEFAULT_MOUNT_POINT
    adb = find_adb()
    print(f"[1/7] adb: {adb}")
    serial = select_device(adb, args.serial)
    print(f"      目标设备: {serial}")
    client = AdbClient(adb, serial)

    id_res = client.su("id")
    if id_res.returncode != 0 or "uid=0" not in (id_res.stdout or ""):
        raise SystemExit(
            "[ERROR] 设备 `su -c id` 未返回 uid=0（需要 root / su 权限）。"
            f" rc={id_res.returncode} out={id_res.stdout!r} err={id_res.stderr!r}"
        )
    print(f"[2/7] root 检查 OK: {(id_res.stdout or '').strip()}")

    dev = args.device or detect_block_device(client)
    print(f"      WoA 分区块设备: {dev}")

    mounted = False
    try:
        print(f"[3/7] 以读写方式挂载 {dev} -> {mnt} ...")
        mount_woa_partition(client, dev, mnt)
        mounted = True

        # ---- 4) Pull logs ----
        print("[4/7] 拉取 adreno750 日志 ...")
        log_paths = [
            (f"{mnt}/{LOG_REL}", LOCAL_LOG, "woa_pull_adreno750.log", "adreno750.log"),
            (
                f"{mnt}/{CRASH_LOG_REL}",
                LOCAL_CRASH_LOG,
                "woa_pull_adreno750_crash.log",
                "adreno750_crash.log",
            ),
        ]
        pulled_logs: list[Path] = []
        for remote, local, tmp_name, label in log_paths:
            ok = client.pull_remote_file(remote, local, tmp_name, label)
            if ok:
                print(f"      [OK] {label} -> {local} ({local.stat().st_size:,} B)")
                pulled_logs.append(local)
            else:
                print(f"      [WARN] 平板上不存在 {label}（{remote}），跳过")
        if LOCAL_LOG in pulled_logs:
            print_log_tail(LOCAL_LOG, lines=40)
        elif LOCAL_CRASH_LOG in pulled_logs:
            print_log_tail(LOCAL_CRASH_LOG, lines=40)

        # ---- 5) Pull SYSTEM hive ----
        print("[5/7] 拉取 Windows/System32/config/SYSTEM ...")
        remote_hive = f"{mnt}/{HIVE_REL}"
        ok = client.pull_remote_file(
            remote_hive, LOCAL_SYSTEM_CURRENT, "woa_SYSTEM_pull.tmp", "SYSTEM hive"
        )
        if not ok:
            raise SystemExit(f"[ERROR] 平板上找不到 SYSTEM hive: {remote_hive}")

        orig_bytes = LOCAL_SYSTEM_CURRENT.read_bytes()
        if len(orig_bytes) < REGF_HEADER_SIZE or orig_bytes[:4] != REGF_MAGIC:
            raise SystemExit(
                f"[ERROR] 拉取到的 SYSTEM 不是合法 regf hive: size={len(orig_bytes)}, "
                f"magic={orig_bytes[:4]!r}"
            )
        print(f"      [OK] 已拉取 {local_size_label(len(orig_bytes))} -> {LOCAL_SYSTEM_CURRENT}")

        if LOCAL_SYSTEM_ORIG.exists():
            print(
                f"      [i] 保留既有首次原始备份 {LOCAL_SYSTEM_ORIG} "
                f"({LOCAL_SYSTEM_ORIG.stat().st_size:,} B)，不覆盖"
            )
            if LOCAL_SYSTEM_ORIG.read_bytes() == orig_bytes:
                print("      [i] 本次拉取的 SYSTEM 与首次原始备份完全一致")
        else:
            LOCAL_SYSTEM_ORIG.write_bytes(orig_bytes)
            print(f"      [OK] 已保存首次原始备份 -> {LOCAL_SYSTEM_ORIG}（绝不覆盖）")

        # ---- 6) Patch locally ----
        print("[6/7] 纯 Python regf 解析并修补 EnableRuntimeIfpc 1 -> 0 ...")
        try:
            patched_bytes, report = patch_system_hive(orig_bytes)
        except RegfError as exc:
            raise SystemExit(f"[ERROR] SYSTEM hive 修补失败: {exc}")
        print_patch_report(report)

        if not report["changed"]:
            print(
                "[OK] 未找到需要从 1 改回 0 的 EnableRuntimeIfpc（或已是 0）；"
                "SYSTEM 保持原样，未回写。"
            )
            return 0

        LOCAL_SYSTEM_PATCHED.write_bytes(patched_bytes)
        patched_sha = hashlib.sha256(patched_bytes).hexdigest()
        print(
            f"      [OK] 已生成补丁文件 {LOCAL_SYSTEM_PATCHED} "
            f"({len(patched_bytes):,} B, sha256={patched_sha[:16]}...)"
        )

        # ---- 7) Push & apply on device ----
        print("[7/7] 上传补丁并回写平板 SYSTEM（备份 + 处理 LOG1/LOG2 + 校验 + sync）...")
        client.push(LOCAL_SYSTEM_PATCHED, REMOTE_TMP_PATCHED)

        apply_script = build_apply_script(
            mount_point=mnt,
            expected_sha256=patched_sha,
            expected_size=len(patched_bytes),
        )
        script_fd, script_name = tempfile.mkstemp(prefix="ifpc_apply_", suffix=".sh")
        os.close(script_fd)
        local_script = Path(script_name)
        try:
            local_script.write_bytes(apply_script.replace("\r\n", "\n").encode("utf-8"))
            client.push(local_script, REMOTE_TMP_APPLY)
        finally:
            try:
                local_script.unlink()
            except OSError:
                pass

        res = client.su(f"sh {REMOTE_TMP_APPLY}", timeout=300)
        out_text = (res.stdout or "").strip()
        err_text = (res.stderr or "").strip()
        for line in out_text.splitlines():
            line = line.strip()
            if line.startswith("IFPC_INFO:"):
                k, _, v = line[len("IFPC_INFO:") :].partition("=")
                print(f"      [{k}] {v}")
            elif line.startswith("IFPC_") and not line.startswith("IFPC_INFO:"):
                print(f"      {line}")
        if res.returncode != 0 or "IFPC_APPLY_OK" not in out_text:
            raise SystemExit(
                f"[ERROR] 回写平板 SYSTEM 失败 (rc={res.returncode})。\n"
                f"  stdout: {out_text[-800:]}\n  stderr: {err_text[-400:]}"
            )
        print("[OK] 平板端已校验 sha256 / size / regf magic 一致并 sync 完成")
        print(
            "[SUCCESS] EnableRuntimeIfpc 已在 SYSTEM hive 中置 0；"
            "重新启动 Windows 后 IFPC 应保持关闭。"
        )
        print(f"          日志: {LOCAL_LOG} / {LOCAL_CRASH_LOG}")
        print(
            f"          SYSTEM 备份: {LOCAL_SYSTEM_ORIG}（首次原始） / "
            f"{LOCAL_SYSTEM_PATCHED}（本次补丁）；"
            "平板端备份: SYSTEM.bak_ifpc（及 SYSTEM.LOG*.bak_ifpc）"
        )
    finally:
        if mounted:
            unmount_woa_partition(client, mnt)
        # Best-effort cleanup of temporary push files on device.
        try:
            client.su(
                f"rm -f {REMOTE_TMP_APPLY} {REMOTE_TMP_PATCHED} "
                f"/data/local/tmp/woa_pull_adreno750.log "
                f"/data/local/tmp/woa_pull_adreno750_crash.log "
                f"/data/local/tmp/woa_SYSTEM_pull.tmp"
            )
        except Exception:
            pass
    return 0


def local_size_label(n: int) -> str:
    return f"{n:,} B ({n / (1024 * 1024):.2f} MiB)"


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------
def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description=(
            "OnePlus Pad Pro (OPD2404 / caihong) WoA 离线 IFPC 修复 + 崩溃日志拉取工具"
            "（纯 Python 3 标准库）"
        ),
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "示例:\n"
            "  python3 scripts/adb_fix_ifpc_and_pull_logs.py\n"
            "  python3 scripts/adb_fix_ifpc_and_pull_logs.py --serial <SERIAL>\n"
            "  python3 scripts/adb_fix_ifpc_and_pull_logs.py --self-test\n"
        ),
    )
    ap.add_argument(
        "--self-test",
        action="store_true",
        help="仅本地单元测试（/tmp 构造 regf hive 并验证解析/修补/校验和），不调用 adb、不碰设备",
    )
    ap.add_argument("--serial", default="", help="多设备时指定 adb serial")
    ap.add_argument(
        "--device",
        default="",
        help="指定 WoA NTFS 分区块设备（默认自动: /dev/block/by-name/win -> /dev/block/sda19）",
    )
    args = ap.parse_args(argv)
    if args.self_test:
        return run_self_test()
    return run_live(args)


if __name__ == "__main__":
    raise SystemExit(main())
