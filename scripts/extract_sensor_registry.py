#!/usr/bin/env python3
"""
extract_sensor_registry.py - Extract the complete OPD2404 / SM8650 sensor
registry set from the in-driver C tables into a Windows TFTP-ready
`sheng_persist` directory tree (for C:\\Windows\\System32\\drivers\\sheng_persist).

Sources (cross-checked; the two headers carry the same 152,846-byte blob):
  * refs/UniXNU-caihong/package/PadSensorsRegistryData.h  (primary)
  * drivers/QcomSensors/src/CaihongSensorsRegistry.h     (in-driver mirror)

Output layout (all paths resolve through sns_adsp_hw.c g_FsRoots/g_FsStrip/g_FsSubs):
  sensors/registry/registry/<410 persist registry files>
  sensors/registry/sns_reg_version
  sensors/registry/parsed_file_list.csv
  sensors/registry/registry/sns_reg_version            (mirror for /registry/registry request)
  sensors/registry/registry/parsed_file_list.csv       (mirror)
  sensors/sns_reg_config                               (/vendor/etc/sensors/sns_reg_config)
  sensors/config/json.lst                              (/vendor/etc/sensors/config/json.lst)
  sensors/config/<70 vendor stub JSONs>                (/vendor/etc/sensors/config/*.json)
  sensors/config/json_list + lanai_mtp_*.json          (mirror for vendor/config fallback)
  odm/etc/sensor/config/json_list + lanai_mtp_*.json   (/odm/etc/sensor/config/*)

The script also writes a manifest (relative path, size, sha256, stock mtime)
outside the tree for the LAN push/verification step.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_HEADER = ROOT / "refs" / "UniXNU-caihong" / "package" / "PadSensorsRegistryData.h"
MIRROR_HEADER = ROOT / "drivers" / "QcomSensors" / "src" / "CaihongSensorsRegistry.h"
SENSORS_SRC = ROOT / "drivers" / "QcomSensors" / "src" / "caihong_sensors.c"
DEFAULT_OUT = ROOT / "dist" / "firmware" / "sheng_persist"
DEFAULT_MANIFEST = ROOT / "dist" / "firmware" / "sheng_persist_manifest.json"

VENDOR_STUB_MTIME = 1785921179


class HeaderData:
    def __init__(self, path: Path):
        self.path = path
        text = path.read_text(encoding="utf-8")
        blob_match = re.search(
            r"k\w*Blob\s*\[\s*(\d+)\s*\][^{=]*=\s*\{(.*?)\};", text, re.S)
        if not blob_match:
            raise ValueError(f"{path}: registry blob array not found")
        self.blob = bytes(int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]{2}", blob_match.group(2)))
        declared = int(blob_match.group(1))
        if declared != len(self.blob):
            raise ValueError(f"{path}: blob declared {declared} bytes, parsed {len(self.blob)}")

        def parse_table(decl_regex: str, label: str):
            m = re.search(decl_regex, text, re.S)
            if not m:
                raise ValueError(f"{path}: {label} table not found")
            count = int(m.group(1))
            body = m.group(2)
            rows = []
            for em in re.finditer(
                r'\{\s*"([^"]+)"\s*,\s*(\d+)u\s*,\s*(\d+)u\s*,\s*(-?\d+)(?:LL|ULL)?\s*\}', body):
                rows.append((em.group(1), int(em.group(2)), int(em.group(3)), int(em.group(4))))
            if len(rows) != count:
                raise ValueError(f"{path}: {label} declared {count} entries, parsed {len(rows)}")
            for name, off, size, mtime in rows:
                if not name or "/" in name or "\\" in name or name in (".", ".."):
                    raise ValueError(f"{path}: unsafe entry name {name!r}")
                if off < 0 or size < 0 or off + size > len(self.blob):
                    raise ValueError(f"{path}: entry {name!r} out of blob bounds")
            return rows

        self.registry = parse_table(
            r"k\w*RegEntries\s*\[\s*(\d+)\s*\][^{=]*=\s*\{(.*?)\};", "registry")
        self.extra = parse_table(
            r"k\w*Extra\w*\s*\[\s*(\d+)\s*\][^{=]*=\s*\{(.*?)\};", "extra")

    def content(self, entry):
        _, off, size, _ = entry
        return self.blob[off:off + size]

    def extra_by_name(self, name: str):
        for e in self.extra:
            if e[0] == name:
                return e
        raise KeyError(name)


def header_fingerprint(h: HeaderData):
    return (hashlib.sha256(h.blob).hexdigest(), h.registry, h.extra)


def extract_sns_reg_config(src: Path) -> bytes:
    """Decode kVendorSnsRegCfg[] C string literal from caihong_sensors.c."""
    text = src.read_text(encoding="utf-8")
    m = re.search(r"static\s+const\s+char\s+kVendorSnsRegCfg\s*\[\s*\]\s*=\s*(.*?);", text, re.S)
    if not m:
        raise ValueError(f"{src}: kVendorSnsRegCfg not found")
    parts = []
    for seg in re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1)):
        parts.append(bytes(seg, "utf-8").decode("unicode_escape"))
    data = "".join(parts).encode("ascii")
    if not data.startswith(b"version=3\n") or b"file=output=/mnt/vendor/persist/sensors/registry/registry\n" not in data:
        raise ValueError("unexpected sns_reg_config content")
    return data


def write_file(out_root: Path, rel_path: str, data: bytes, mtime: int, records: list):
    dst = out_root / rel_path
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(data)
    records.append({
        "path": rel_path.replace("\\", "/"),
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "mtime": int(mtime),
    })


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--header", type=Path, default=DEFAULT_HEADER,
                    help="PadSensorsRegistryData.h (default) or CaihongSensorsRegistry.h")
    ap.add_argument("--mirror-header", type=Path, default=MIRROR_HEADER)
    ap.add_argument("--sensors-src", type=Path, default=SENSORS_SRC)
    ap.add_argument("--out-dir", type=Path, default=DEFAULT_OUT)
    ap.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST)
    ap.add_argument("--keep", action="store_true", help="Do not clean out-dir before extracting")
    args = ap.parse_args()

    hdr = HeaderData(args.header)
    if args.mirror_header and args.mirror_header.is_file() and args.mirror_header.resolve() != args.header.resolve():
        mir = HeaderData(args.mirror_header)
        if header_fingerprint(hdr) != header_fingerprint(mir):
            raise SystemExit(f"ERROR: {args.header} and {args.mirror_header} differ; refusing to extract")
        print(f"[ok] cross-checked {args.mirror_header.relative_to(ROOT)} (identical blob + tables)")

    if not args.keep and args.out_dir.exists():
        shutil.rmtree(args.out_dir)
    args.out_dir.mkdir(parents=True, exist_ok=True)

    records = []
    reg = hdr.registry
    extra = hdr.extra
    extra_names = [e[0] for e in extra]

    # 1) Core persist registry: /mnt/vendor/persist/sensors/registry/registry/*
    for e in reg:
        write_file(args.out_dir, f"sensors/registry/registry/{e[0]}", hdr.content(e), e[3], records)

    # 2) Persist metadata next to registry/ (sns_reg_version + parsed_file_list.csv)
    meta_names = ["sns_reg_version", "parsed_file_list.csv"]
    for name in meta_names:
        e = extra[extra_names.index(name)]
        data = hdr.content(e)
        write_file(args.out_dir, f"sensors/registry/{name}", data, e[3], records)
        # mirror: g_FsSubs also probes sensors\registry\registry\<rel>
        write_file(args.out_dir, f"sensors/registry/registry/{name}", data, e[3], records)

    # 3) /vendor/etc/sensors/sns_reg_config (g_FsStrip vendor/etc/ -> sensors/sns_reg_config)
    cfg = extract_sns_reg_config(args.sensors_src)
    write_file(args.out_dir, "sensors/sns_reg_config", cfg, VENDOR_STUB_MTIME, records)

    # 4) /vendor/etc/sensors/config/json.lst + 70 vendor JSON stubs ("{}\n", stock mtime)
    e_lst = extra[extra_names.index("json.lst")]
    lst_data = hdr.content(e_lst)
    write_file(args.out_dir, "sensors/config/json.lst", lst_data, e_lst[3], records)
    json_list_names = [ln.strip() for ln in lst_data.decode("utf-8").splitlines() if ln.strip()]
    for name in json_list_names:
        if not name.endswith(".json") or "/" in name or "\\" in name:
            raise ValueError(f"bad json.lst line {name!r}")
        write_file(args.out_dir, f"sensors/config/{name}", b"{}\n", VENDOR_STUB_MTIME, records)

    # 5) /odm/etc/sensor/config/json_list + ODM JSONs (real content); mirror under sensors/config
    e_jl = extra[extra_names.index("json_list")]
    jl_data = hdr.content(e_jl)
    odm_names = [ln.strip() for ln in jl_data.decode("utf-8").splitlines() if ln.strip()]
    for name in odm_names:
        if name not in extra_names:
            raise ValueError(f"json_list references missing extra entry {name!r}")
    odm_files = [("json_list", jl_data, e_jl[3])]
    for name in odm_names:
        e = extra[extra_names.index(name)]
        odm_files.append((name, hdr.content(e), e[3]))
    for name, data, mtime in odm_files:
        write_file(args.out_dir, f"odm/etc/sensor/config/{name}", data, mtime, records)
        # mirror for a /vendor/etc/sensors/config/<name> request path
        write_file(args.out_dir, f"sensors/config/{name}", data, mtime, records)

    # 6) Ensure every extra entry was placed somewhere (json.lst/json_list/meta/odm).
    used = {"json.lst", "json_list", *meta_names, *odm_names}
    missing_extra = [n for n in extra_names if n not in used]
    if missing_extra:
        raise SystemExit(f"ERROR: unplaced extra entries: {missing_extra}")

    total_bytes = sum(r["size"] for r in records)
    manifest = {
        "source_header": str(args.header.resolve().relative_to(ROOT)),
        "blob_sha256": hashlib.sha256(hdr.blob).hexdigest(),
        "out_dir": str(args.out_dir.resolve().relative_to(ROOT)),
        "file_count": len(records),
        "total_bytes": total_bytes,
        "registry_entries": len(reg),
        "extra_entries": len(extra),
        "vendor_stub_jsons": len(json_list_names),
        "odm_jsons": len(odm_names),
        "files": records,
    }
    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text(json.dumps(manifest, indent=1) + "\n", encoding="utf-8")

    print(f"[ok] blob {len(hdr.blob)} bytes sha256={manifest['blob_sha256'][:16]}...")
    print(f"[ok] extracted {len(records)} files ({total_bytes} bytes) -> {args.out_dir}")
    print(f"     registry/registry: {len(reg)} files (+2 mirrors)")
    print(f"     persist metadata : {', '.join(meta_names)}")
    print(f"     vendor config    : sns_reg_config + json.lst + {len(json_list_names)} stub JSONs")
    print(f"     odm config       : json_list + {len(odm_names)} JSONs (mirrored under sensors/config)")
    print(f"[ok] manifest -> {args.manifest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())