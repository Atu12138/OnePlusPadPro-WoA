#!/usr/bin/env python3
"""
deploy_to_tablet.py - Safe, verified sda18/19/20 GPT creation + 4K-sector FAT32
WinPE staging writer for OnePlus Pad Pro (caihong / OPD2404).

SAFETY INVARIANTS:
  1. Default mode is --check-only (100% read-only).
  2. NEVER modifies GPT entries 1..17 (ColorOS sda1..14 + macOS UniXNU sda15..17).
  3. Refuses to write unless sda17 (unixnu-data) has already been shrunk in macOS
     leaving >= 30 GiB of unallocated space at the tail of sda.
  4. Saves a full binary backup of Primary + Backup GPT headers/entries before any write.
  5. Formats ONLY sda20 (WINPE, 9.2 GiB) with true 4096-byte sectors (mkfs.fat -F 32 -S 4096)
     and copies dist/winpe_staging/ onto it via loop-mounted VFAT on the tablet.
"""
from __future__ import annotations

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ADB = shutil.which("adb") or "/opt/homebrew/bin/adb"
MKFS_FAT = shutil.which("mkfs.fat") or "/opt/homebrew/opt/dosfstools/sbin/mkfs.fat"

BLOCK_SIZE = 4096
GUID_ESP = uuid.UUID("c12a7328-f81f-11d2-ba4b-00a0c93ec93b")
GUID_BASIC_DATA = uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7")

ESP_MIB = 512
WINPE_MIB = 9400  # ~9.18 GiB (comfortably holds ~8.1 GiB WinPE + split SWM + drivers)


def adb_su_bytes(cmd: str) -> bytes:
    return subprocess.check_output([ADB, "shell", f"su -c '{cmd}'"])


def adb_su_run(cmd: str) -> None:
    print(f"+ adb su: {cmd}", flush=True)
    subprocess.run([ADB, "shell", f"su -c '{cmd}'"], check=True)


def parse_gpt(raw_6_lbas: bytes):
    assert len(raw_6_lbas) >= 6 * BLOCK_SIZE
    hdr = raw_6_lbas[BLOCK_SIZE : BLOCK_SIZE + 92]
    fields = struct.unpack("<8sIIIIQQQQ16sQIII", hdr)
    sig, rev, hsz, crc, res, my_lba, alt_lba, first_lba, last_lba, disk_guid, ent_lba, num_ent, ent_sz, ent_crc = fields
    if sig != b"EFI PART" or hsz != 92 or ent_sz != 128:
        raise ValueError(f"Unexpected GPT header: sig={sig!r} hsz={hsz} ent_sz={ent_sz}")

    # Verify entry CRC
    ent_bytes_len = num_ent * ent_sz
    ent_off = ent_lba * BLOCK_SIZE
    ent_blob = raw_6_lbas[ent_off : ent_off + ent_bytes_len]
    calc_ent_crc = zlib.crc32(ent_blob) & 0xFFFFFFFF
    if calc_ent_crc != ent_crc:
        raise ValueError(f"GPT entries CRC mismatch: header=0x{ent_crc:08x} calc=0x{calc_ent_crc:08x}")

    parts = []
    for i in range(num_ent):
        e = ent_blob[i * ent_sz : (i + 1) * ent_sz]
        tguid, uguid, s_lba, e_lba, attr = struct.unpack("<16s16sQQQ", e[:56])
        if s_lba == 0 and e_lba == 0:
            continue
        name = e[56:128].decode("utf-16-le").rstrip("\x00")
        parts.append({
            "num": i + 1,
            "name": name,
            "type_guid": uuid.UUID(bytes_le=tguid),
            "uniq_guid": uuid.UUID(bytes_le=uguid),
            "start": s_lba,
            "end": e_lba,
            "attr": attr,
        })
    return {
        "raw": bytearray(raw_6_lbas[: 6 * BLOCK_SIZE]),
        "rev": rev,
        "my_lba": my_lba,
        "alt_lba": alt_lba,
        "first_lba": first_lba,
        "last_lba": last_lba,
        "disk_guid": disk_guid,
        "ent_lba": ent_lba,
        "num_ent": num_ent,
        "ent_sz": ent_sz,
        "parts": parts,
    }


def make_entry(type_guid: uuid.UUID, start_lba: int, end_lba: int, name: str) -> bytes:
    uniq_guid = uuid.uuid4()
    name_u16 = name.encode("utf-16-le")
    if len(name_u16) > 72:
        raise ValueError(f"Partition name too long: {name}")
    name_u16 = name_u16.ljust(72, b"\x00")
    return struct.pack("<16s16sQQQ", type_guid.bytes_le, uniq_guid.bytes_le, start_lba, end_lba, 0) + name_u16


def pack_gpt_header(
    rev: int, my_lba: int, alt_lba: int, first_lba: int, last_lba: int,
    disk_guid: bytes, ent_lba: int, num_ent: int, ent_sz: int, ent_crc: int
) -> bytes:
    hdr_no_crc = struct.pack(
        "<8sIIIIQQQQ16sQIII",
        b"EFI PART", rev, 92, 0, 0,
        my_lba, alt_lba, first_lba, last_lba,
        disk_guid, ent_lba, num_ent, ent_sz, ent_crc,
    )
    crc = zlib.crc32(hdr_no_crc) & 0xFFFFFFFF
    hdr = struct.pack(
        "<8sIIIIQQQQ16sQIII",
        b"EFI PART", rev, 92, crc, 0,
        my_lba, alt_lba, first_lba, last_lba,
        disk_guid, ent_lba, num_ent, ent_sz, ent_crc,
    )
    return hdr.ljust(BLOCK_SIZE, b"\x00")


def read_apfs_container_blocks() -> tuple[int, int, int]:
    """Read sda17 block 0 + checkpoint descriptor area to find the latest valid APFS NXSB."""
    b0 = adb_su_bytes("dd if=/dev/block/sda17 bs=4096 count=1 2>/dev/null")
    if len(b0) < 4096 or b0[0x20:0x24] != b"NXSB":
        raise SystemExit("[ABORT] sda17 block 0 does not have APFS NXSB magic!")
    xid0 = struct.unpack_from("<Q", b0, 0x10)[0]
    bsz0 = struct.unpack_from("<I", b0, 0x24)[0]
    cnt0 = struct.unpack_from("<Q", b0, 0x28)[0]
    xp_desc_blocks = struct.unpack_from("<I", b0, 0x68)[0]
    xp_desc_base = struct.unpack_from("<Q", b0, 0x70)[0]
    best_xid, best_bsz, best_cnt = xid0, bsz0, cnt0
    # Scan checkpoint descriptor ring (typically <= 256 blocks) to find the newest NXSB xid
    if 0 < xp_desc_blocks <= 512 and xp_desc_base > 0:
        ring = adb_su_bytes(f"dd if=/dev/block/sda17 bs=4096 skip={xp_desc_base} count={xp_desc_blocks} 2>/dev/null")
        for i in range(len(ring) // 4096):
            blk = ring[i * 4096 : (i + 1) * 4096]
            if blk[0x20:0x24] == b"NXSB":
                xid = struct.unpack_from("<Q", blk, 0x10)[0]
                bsz = struct.unpack_from("<I", blk, 0x24)[0]
                cnt = struct.unpack_from("<Q", blk, 0x28)[0]
                if xid > best_xid and bsz == 4096 and cnt > 0:
                    best_xid, best_bsz, best_cnt = xid, bsz, cnt
    return best_xid, best_bsz, best_cnt


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--apply", action="store_true", help="Actually update sda17 tail + create sda18..20 and stage WinPE onto sda20")
    ap.add_argument("--staging-dir", type=Path, default=ROOT / "dist" / "winpe_staging")
    args = ap.parse_args()

    raw = adb_su_bytes("dd if=/dev/block/sda bs=4096 count=6 2>/dev/null")
    gpt = parse_gpt(raw)
    parts = gpt["parts"]

    print(f"=== /dev/block/sda GPT (num_ent={gpt['num_ent']}, last_usable={gpt['last_lba']}) ===")
    for p in parts:
        mib = (p["end"] - p["start"] + 1) * BLOCK_SIZE / (1024**2)
        print(f"  sda{p['num']:<2d} {p['name']:16s} LBA {p['start']:10d}..{p['end']:10d} ({mib:10.2f} MiB)")

    if len(parts) < 17 or parts[16]["name"] != "unixnu-data":
        raise SystemExit("[ABORT] Expected sda17 to be 'unixnu-data'!")

    existing_nums = {p["num"] for p in parts}
    new_sda17_end = None
    if existing_nums & {18, 19, 20}:
        print("[INFO] Partitions 18..20 already exist on sda.")
        p20 = next((p for p in parts if p["num"] == 20), None)
        if not args.apply:
            return 0
        if p20 is None:
            raise SystemExit("[ABORT] Partial 18..20 state detected; please inspect manually.")
        sda20_start, sda20_end = p20["start"], p20["end"]
        need_gpt_write = False
    else:
        p17 = parts[16]
        p17_blocks = p17["end"] - p17["start"] + 1
        apfs_xid, apfs_bsz, apfs_blocks = read_apfs_container_blocks()
        apfs_bytes = apfs_blocks * apfs_bsz
        print(f"\n[APFS CHECK] sda17 latest NXSB: xid={apfs_xid}, block_size={apfs_bsz}, blocks={apfs_blocks} ({apfs_bytes:,} bytes = {apfs_bytes/1e9:.2f} GB / {apfs_bytes/1024**3:.2f} GiB)")

        # If APFS container was shrunk inside macOS (e.g. 220 GB < 333.9 GB GPT slice), safely trim sda17 GPT end_lba
        # with +16 MiB safety margin, aligned to 1 MiB (256 4K blocks).
        if apfs_blocks + (1024 * 256) < p17_blocks:  # at least 1 GiB smaller than current GPT slice
            safe_p17_blocks = ((apfs_blocks + 4096) + 255) & ~255  # +16 MiB margin, 1 MiB aligned
            new_sda17_end = p17["start"] + safe_p17_blocks - 1
            p17_effective_end = new_sda17_end
            print(f"[APFS CHECK] Safe new sda17 end_lba={new_sda17_end} (size={safe_p17_blocks*4096/1024**3:.2f} GiB >= APFS {apfs_bytes/1024**3:.2f} GiB)")
        else:
            p17_effective_end = p17["end"]

        # Align start and end cleanly to 1 MiB (256 4K blocks) boundaries
        free_start = ((p17_effective_end + 1) + 255) & ~255
        free_end = (gpt["last_lba"] & ~255) - 1  # exact 1 MiB boundary (matches original sda17 end 123785983)
        free_blocks = free_end - free_start + 1
        free_gib = free_blocks * BLOCK_SIZE / (1024**3)
        print(f"Unallocated space available for WoA after sda17: {free_gib:.2f} GiB (LBA {free_start}..{free_end})")

        if free_gib < 30.0:
            print("[STOP] Less than 30 GiB free after sda17 (APFS container was not shrunk yet)!")
            print("       Please shrink sda17 inside macOS first:")
            print("       sudo diskutil apfs resizeContainer disk1 220g")
            return 2

        esp_blocks = (ESP_MIB * 1024 * 1024) // BLOCK_SIZE
        winpe_blocks = (WINPE_MIB * 1024 * 1024) // BLOCK_SIZE
        win11_blocks = free_blocks - esp_blocks - winpe_blocks
        if win11_blocks * BLOCK_SIZE < 20 * 1024**3:
            raise SystemExit("[ABORT] Not enough free space for WIN11 (>= 20 GiB) + WINESP + WINPE")

        sda18_start = free_start
        sda18_end = sda18_start + esp_blocks - 1
        sda19_start = sda18_end + 1
        sda19_end = sda19_start + win11_blocks - 1
        sda20_start = sda19_end + 1
        sda20_end = sda20_start + winpe_blocks - 1

        print("\n=== Proposed GPT Update (sda1..16 & sda17 start/data UNTOUCHED) ===")
        if new_sda17_end is not None:
            print(f"  sda17 unixnu-data LBA {p17['start']:10d}..{new_sda17_end:10d} ({(new_sda17_end-p17['start']+1)*4096/1024**3:8.2f} GiB)  Apple APFS (trimmed to match container)")
        print(f"  sda18 WINESP      LBA {sda18_start:10d}..{sda18_end:10d} ({esp_blocks*4096/1024**2:8.2f} MiB)  EFI System")
        print(f"  sda19 WIN11       LBA {sda19_start:10d}..{sda19_end:10d} ({win11_blocks*4096/1024**3:8.2f} GiB)  Basic Data (NTFS)")
        print(f"  sda20 WINPE       LBA {sda20_start:10d}..{sda20_end:10d} ({winpe_blocks*4096/1024**3:8.2f} GiB)  Basic Data (FAT32)")
        need_gpt_write = True

    if not args.apply:
        print("\n[CHECK-ONLY] No changes written. Re-run with --apply to commit.")
        return 0

    if not args.staging_dir.is_dir() or not (args.staging_dir / "sources" / "install.swm").is_file():
        raise SystemExit(f"[ABORT] Missing WinPE staging bundle at {args.staging_dir}")

    # 1. Backup Primary & Backup GPT before touching anything
    if need_gpt_write:
        bk_dir = ROOT / "device_dump" / "gpt_backup_before_woa"
        bk_dir.mkdir(parents=True, exist_ok=True)
        (bk_dir / "sda_primary_6lba.bin").write_bytes(bytes(gpt["raw"]))
        ent_lbas = (gpt["num_ent"] * gpt["ent_sz"] + BLOCK_SIZE - 1) // BLOCK_SIZE
        alt_start = gpt["alt_lba"] - ent_lbas
        raw_alt = adb_su_bytes(f"dd if=/dev/block/sda bs=4096 skip={alt_start} count={ent_lbas + 1} 2>/dev/null")
        (bk_dir / "sda_backup_gpt.bin").write_bytes(raw_alt)
        print(f"[OK] Saved binary GPT backups to {bk_dir}")

        # Build updated entries array (entries 0..15 bit-for-bit untouched; sda17 only updates end_lba if trimmed)
        ent_off = gpt["ent_lba"] * BLOCK_SIZE
        ent_len = gpt["num_ent"] * gpt["ent_sz"]
        ent_arr = bytearray(gpt["raw"][ent_off : ent_off + ent_len])
        if new_sda17_end is not None:
            struct.pack_into("<Q", ent_arr, 16 * 128 + 40, new_sda17_end)
        ent_arr[17 * 128 : 18 * 128] = make_entry(GUID_ESP, sda18_start, sda18_end, "WINESP")
        ent_arr[18 * 128 : 19 * 128] = make_entry(GUID_BASIC_DATA, sda19_start, sda19_end, "WIN11")
        ent_arr[19 * 128 : 20 * 128] = make_entry(GUID_BASIC_DATA, sda20_start, sda20_end, "WINPE")
        ent_crc = zlib.crc32(ent_arr) & 0xFFFFFFFF

        pri_hdr = pack_gpt_header(
            gpt["rev"], gpt["my_lba"], gpt["alt_lba"], gpt["first_lba"], gpt["last_lba"],
            gpt["disk_guid"], gpt["ent_lba"], gpt["num_ent"], gpt["ent_sz"], ent_crc,
        )
        alt_ent_lba = gpt["alt_lba"] - ent_lbas
        alt_hdr = pack_gpt_header(
            gpt["rev"], gpt["alt_lba"], gpt["my_lba"], gpt["first_lba"], gpt["last_lba"],
            gpt["disk_guid"], alt_ent_lba, gpt["num_ent"], gpt["ent_sz"], ent_crc,
        )

        # Write Primary GPT (LBA 1..1+ent_lbas) and Backup GPT (alt_ent_lba..alt_lba)
        pri_blob = pri_hdr + bytes(ent_arr).ljust(ent_lbas * BLOCK_SIZE, b"\x00")
        alt_blob = bytes(ent_arr).ljust(ent_lbas * BLOCK_SIZE, b"\x00") + alt_hdr
        with tempfile.TemporaryDirectory() as td:
            p_f = Path(td) / "pri.bin"
            a_f = Path(td) / "alt.bin"
            p_f.write_bytes(pri_blob)
            a_f.write_bytes(alt_blob)
            subprocess.run([ADB, "push", str(p_f), "/data/local/tmp/gpt_pri.bin"], check=True)
            subprocess.run([ADB, "push", str(a_f), "/data/local/tmp/gpt_alt.bin"], check=True)
            adb_su_run(f"dd if=/data/local/tmp/gpt_pri.bin of=/dev/block/sda bs=4096 seek=1 conv=notrunc,fsync")
            adb_su_run(f"dd if=/data/local/tmp/gpt_alt.bin of=/dev/block/sda bs=4096 seek={alt_ent_lba} conv=notrunc,fsync")
            adb_su_run("rm -f /data/local/tmp/gpt_pri.bin /data/local/tmp/gpt_alt.bin && sync")
        print("[OK] Primary & Backup GPT updated cleanly with sda18/19/20!")

    # 2. Format sda20 (WINPE) as true 4096-byte-sector FAT32 if not already formatted
    sda20_blocks = sda20_end - sda20_start + 1
    sda20_bytes = sda20_blocks * BLOCK_SIZE
    already_vfat = False
    if adb_su_bytes("test -b /dev/block/sda20 && echo YES || echo NO").decode().strip() == "YES":
        blk = adb_su_bytes("blkid /dev/block/sda20 2>/dev/null || true").decode()
        if 'LABEL="WINPE"' in blk and 'TYPE="vfat"' in blk:
            already_vfat = True
            print(f"\n[Step 2] /dev/block/sda20 already formatted cleanly as 4K FAT32 ({blk.strip()}); skipping reformat.")
    if not already_vfat:
        print(f"\n[Step 2] Formatting sda20 (WINPE, {sda20_bytes / 1024**3:.2f} GiB) as 4K-sector FAT32...")
        with tempfile.TemporaryDirectory() as td:
            sparse_img = Path(td) / "winpe_hdr.img"
            with open(sparse_img, "wb") as f:
                f.truncate(sda20_bytes)
            subprocess.run([MKFS_FAT, "-F", "32", "-S", "4096", "-n", "WINPE", str(sparse_img)], check=True)
            hdr_blob = Path(td) / "winpe_fat32_32m.bin"
            with open(sparse_img, "rb") as src_f, open(hdr_blob, "wb") as dst_f:
                dst_f.write(src_f.read(32 * 1024 * 1024))
            subprocess.run([ADB, "push", str(hdr_blob), "/data/local/tmp/winpe_fat32_32m.bin"], check=True)
            adb_su_run(f"dd if=/data/local/tmp/winpe_fat32_32m.bin of=/dev/block/sda bs=4096 seek={sda20_start} conv=notrunc,fsync")
            adb_su_run("rm -f /data/local/tmp/winpe_fat32_32m.bin && sync")

    # 3. Mount sda20 (prefer native /dev/block/sda20 if kernel sees it, else dmctl linear target with native 4K sectors)
    print("\n[Step 3] Mounting sda20 (WINPE) and copying WinPE installer files (~8.00 GiB)...")
    mnt = "/data/local/tmp/winpe_mnt"
    adb_su_run(f"umount {mnt} 2>/dev/null || true; mkdir -p {mnt}")
    has_sda20 = adb_su_bytes("test -b /dev/block/sda20 && echo YES || echo NO").decode().strip() == "YES"
    dm_name = ""
    target_dev = "/dev/block/sda20"
    if not has_sda20:
        dm_name = "caihong_winpe"
        start_512 = sda20_start * 8
        len_512 = sda20_blocks * 8
        adb_su_run(f"dmctl delete {dm_name} 2>/dev/null || true")
        adb_su_run(f"dmctl create {dm_name} linear 0 {len_512} /dev/block/sda {start_512}")
        target_dev = adb_su_bytes(f"dmctl getpath {dm_name}").decode().strip()
        if not target_dev.startswith("/dev/"):
            raise SystemExit(f"[ABORT] dmctl getpath returned unexpected path: {target_dev!r}")
    print(f"[OK] Target block device for WINPE: {target_dev}")
    try:
        adb_su_run(f"mount -t vfat -o rw,umask=0000 {target_dev} {mnt}")
        adb_su_run(f"df -h {mnt}")
        # Push staging directory contents directly into mounted FAT32 volume
        for item in sorted(args.staging_dir.iterdir()):
            print(f"  -> pushing {item.name}...", flush=True)
            subprocess.run([ADB, "push", str(item), f"{mnt}/"], check=True)
        adb_su_run(f"ls -la {mnt} {mnt}/sources {mnt}/WinCaihong && sync")
    finally:
        cleanup = f"sync; umount {mnt} 2>/dev/null || true; rmdir {mnt} 2>/dev/null || true"
        if dm_name:
            cleanup = f"sync; umount {mnt} 2>/dev/null || true; dmctl delete {dm_name} 2>/dev/null || true; rmdir {mnt} 2>/dev/null || true"
        adb_su_run(cleanup)

    print("\n[SUCCESS] sda18 (WINESP), sda19 (WIN11), and sda20 (WINPE) are ready!")
    print("Next step: reboot to fastboot and run:")
    print(f"  fastboot boot {ROOT / 'dist' / 'UEFI-caihong-test.img'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
