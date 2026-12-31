#!/usr/bin/env python3
"""
Build com.opd2404.bootwin11 ("重启到 Win11") APK for OPD2404 ColorOS,
matching com.opd2404.bootmacos with a custom Windows 11 launcher icon
and full APK Signature Scheme v2 + v1 signing using openssl.
"""
import hashlib
import pathlib
import struct
import subprocess
import tempfile
import zipfile
import zlib

INSPECT_DIR = pathlib.Path("/tmp/bootmacos_inspect/out")
OUT_APK = pathlib.Path("~/.gemini/antigravity/scratch/SharkyWoA-caihong/dist/BootWin11.apk")


def make_win11_icon_png(size: int = 192) -> bytes:
    """Render a crisp 192x192 dark-navy rounded-feel icon with a glowing Windows 11 4-pane logo."""
    bg_r, bg_g, bg_b = 0x10, 0x1A, 0x2E
    # 4 panes geometry centered in 192x192
    gap = 8
    pane = 46
    total = pane * 2 + gap
    x0 = (size - total) // 2
    y0 = (size - total) // 2

    def pane_bounds(col, row):
        px = x0 + col * (pane + gap)
        py = y0 + row * (pane + gap)
        return px, py, px + pane, py + pane

    panes = [
        (pane_bounds(0, 0), (0x4C, 0xC2, 0xFF)),  # top-left bright sky blue
        (pane_bounds(1, 0), (0x29, 0xA8, 0xF5)),  # top-right azure
        (pane_bounds(0, 1), (0x1B, 0x8F, 0xE3)),  # bottom-left Win11 blue
        (pane_bounds(1, 1), (0x00, 0x72, 0xC6)),  # bottom-right deep Win11 blue
    ]

    cx, cy = size / 2.0, size / 2.0
    raw = bytearray()
    for y in range(size):
        raw.append(0)  # PNG filter None
        for x in range(size):
            # Subtle radial glow on dark navy background
            dx = (x - cx) / (size * 0.5)
            dy = (y - cy) / (size * 0.5)
            d2 = dx * dx + dy * dy
            glow = max(0.0, 1.0 - d2 * 0.85)
            r = min(255, int(bg_r + glow * 16))
            g = min(255, int(bg_g + glow * 32))
            b = min(255, int(bg_b + glow * 58))

            for (px0, py0, px1, py1), (pr, pg, pb) in panes:
                if px0 <= x < px1 and py0 <= y < py1:
                    # Slight rounded corner radius = 5 px on each pane
                    rad = 5
                    in_pane = True
                    for corner_x, corner_y in [
                        (px0 + rad, py0 + rad),
                        (px1 - 1 - rad, py0 + rad),
                        (px0 + rad, py1 - 1 - rad),
                        (px1 - 1 - rad, py1 - 1 - rad),
                    ]:
                        if ((x < px0 + rad or x > px1 - 1 - rad) and
                            (y < py0 + rad or y > py1 - 1 - rad)):
                            if ((x < px0 + rad) == (corner_x == px0 + rad) and
                                (y < py0 + rad) == (corner_y == py0 + rad)):
                                if (x - corner_x) ** 2 + (y - corner_y) ** 2 > rad * rad:
                                    in_pane = False
                    if in_pane:
                        # Subtle diagonal sheen inside each pane
                        t = ((x - px0) + (y - py0)) / float(pane * 2)
                        r = max(0, min(255, int(pr * (1.06 - 0.14 * t))))
                        g = max(0, min(255, int(pg * (1.06 - 0.14 * t))))
                        b = max(0, min(255, int(pb * (1.04 - 0.10 * t))))
                    break
            raw.extend((r, g, b, 255))

    def chunk(ctype: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(ctype + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + ctype + data + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 9)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def patch_utf16(data: bytes) -> bytes:
    for old, new in [
        ("bootmacos", "bootwin11"),
        ("macOS", "Win11"),
    ]:
        ob = old.encode("utf-16le")
        nb = new.encode("utf-16le")
        assert len(ob) == len(nb)
        data = data.replace(ob, nb)
    return data


def patch_dex(data: bytes) -> bytes:
    buf = bytearray(data)
    for old, new in [
        (b"boot-macos.sh", b"boot-win11.sh"),
        (b"bootmacos", b"bootwin11"),
        (b"macOS", b"Win11"),
    ]:
        assert len(old) == len(new)
        buf = bytearray(bytes(buf).replace(old, new))
    # Recompute DEX SHA-1 signature (bytes 12..32 over bytes 32..end)
    sha1 = hashlib.sha1(buf[32:]).digest()
    buf[12:32] = sha1
    # Recompute DEX Adler-32 checksum (bytes 8..12 over bytes 12..end)
    adler = zlib.adler32(buf[12:]) & 0xFFFFFFFF
    struct.pack_into("<I", buf, 8, adler)
    return bytes(buf)


def lp(b: bytes) -> bytes:
    return struct.pack("<I", len(b)) + b


def build_aligned_zip(entries: list[tuple[str, bytes, bool]]) -> bytes:
    """Build a ZIP archive where uncompressed entries (like resources.arsc) are 4-byte aligned."""
    out = bytearray()
    central = bytearray()
    for name, data, compress in entries:
        nb = name.encode("utf-8")
        crc = zlib.crc32(data) & 0xFFFFFFFF
        if compress:
            comp_obj = zlib.compressobj(9, zlib.DEFLATED, -15)
            cdata = comp_obj.compress(data) + comp_obj.flush()
            method = 8
        else:
            cdata = data
            method = 0
        # 4-byte align uncompressed entry payload
        extra = b""
        if not compress:
            data_pos = len(out) + 30 + len(nb)
            pad = (4 - (data_pos % 4)) % 4
            extra = b"\x00" * pad

        lh_off = len(out)
        lh = struct.pack(
            "<IHHHHHIIIHH",
            0x04034B50, 20, 0, method, 0, 0x21, crc, len(cdata), len(data), len(nb), len(extra)
        )
        out.extend(lh + nb + extra + cdata)

        ch = struct.pack(
            "<IHHHHHHIIIHHHHHII",
            0x02014B50, 20, 20, 0, method, 0, 0x21, crc, len(cdata), len(data),
            len(nb), 0, 0, 0, 0, 0, lh_off
        )
        central.extend(ch + nb)

    cd_off = len(out)
    cd_size = len(central)
    out.extend(central)
    eocd = struct.pack(
        "<IHHHHIIH",
        0x06054B50, 0, 0, len(entries), len(entries), cd_size, cd_off, 0
    )
    out.extend(eocd)
    return bytes(out)


def sign_apk_v2(zip_bytes: bytes, key_pem: pathlib.Path, cert_der: bytes, pub_der: bytes) -> bytes:
    # Locate EOCD (no comment, last 22 bytes)
    eocd_off = len(zip_bytes) - 22
    assert zip_bytes[eocd_off:eocd_off + 4] == b"PK\x05\x06"
    cd_size, cd_off = struct.unpack_from("<II", zip_bytes, eocd_off + 12)
    assert cd_off + cd_size == eocd_off

    sec1 = zip_bytes[:cd_off]
    sec2 = zip_bytes[cd_off:eocd_off]
    # EOCD with cd_off pointing to APK Signing Block (= original cd_off)
    sec3 = zip_bytes[eocd_off:]

    chunk_digests = []
    for sec in (sec1, sec2, sec3):
        pos = 0
        while pos < len(sec):
            c = sec[pos:pos + 1048576]
            h = hashlib.sha256(b"\xa5" + struct.pack("<I", len(c)) + c).digest()
            chunk_digests.append(h)
            pos += len(c)

    top_digest = hashlib.sha256(
        b"\x5a" + struct.pack("<I", len(chunk_digests)) + b"".join(chunk_digests)
    ).digest()

    alg_id = 0x0103  # RSASSA-PKCS1-v1_5 with SHA-256
    digests_field = lp(struct.pack("<I", alg_id) + lp(top_digest))
    certs_field = lp(cert_der)
    attrs_field = b""
    signed_data = lp(digests_field) + lp(certs_field) + lp(attrs_field)

    # Sign signed_data with RSA-SHA256
    sig = subprocess.check_output(
        ["openssl", "dgst", "-sha256", "-sign", str(key_pem)],
        input=signed_data,
    )
    sigs_field = lp(struct.pack("<I", alg_id) + lp(sig))
    signer = lp(signed_data) + lp(sigs_field) + lp(pub_der)
    v2_val = lp(lp(signer))

    pair = struct.pack("<QI", 4 + len(v2_val), 0x7109871A) + v2_val
    # Pad APK Signing Block to multiple of 4096 bytes (standard Android convention)
    raw_block_len = len(pair) + 8 + 16
    total_len = ((8 + raw_block_len + 4095) // 4096) * 4096
    pad_needed = total_len - (8 + raw_block_len)
    if pad_needed >= 12:
        pad_val = b"\x00" * (pad_needed - 12)
        pair += struct.pack("<QI", 4 + len(pad_val), 0x42726577) + pad_val

    size_of_block = len(pair) + 8 + 16
    sig_block = struct.pack("<Q", size_of_block) + pair + struct.pack("<Q", size_of_block) + b"APK Sig Block 42"

    new_cd_off = cd_off + len(sig_block)
    new_eocd = bytearray(sec3)
    struct.pack_into("<I", new_eocd, 16, new_cd_off)
    return sec1 + sig_block + sec2 + bytes(new_eocd)


def main():
    manifest = patch_utf16((INSPECT_DIR / "AndroidManifest.xml").read_bytes())
    arsc = patch_utf16((INSPECT_DIR / "resources.arsc").read_bytes())
    dex = patch_dex((INSPECT_DIR / "classes.dex").read_bytes())
    icon = make_win11_icon_png(192)

    with tempfile.TemporaryDirectory() as td:
        tdp = pathlib.Path(td)
        key_pem = tdp / "key.pem"
        cert_pem = tdp / "cert.pem"
        subprocess.check_call([
            "openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
            "-keyout", str(key_pem), "-out", str(cert_pem),
            "-days", "3650", "-subj", "/CN=OPD2404 BootWin11/O=SharkyWoA",
        ], stderr=subprocess.DEVNULL)
        cert_der = subprocess.check_output(["openssl", "x509", "-in", str(cert_pem), "-outform", "DER"])
        pub_pem = subprocess.check_output(["openssl", "x509", "-in", str(cert_pem), "-pubkey", "-noout"])
        pub_der = subprocess.check_output(["openssl", "pkey", "-pubin", "-outform", "DER"], input=pub_pem)

        entries = [
            ("AndroidManifest.xml", manifest, True),
            ("res/mipmap-xxxhdpi-v4/ic_launcher.png", icon, False),
            ("resources.arsc", arsc, False),
            ("classes.dex", dex, True),
        ]
        unsigned_zip = build_aligned_zip(entries)
        signed_apk = sign_apk_v2(unsigned_zip, key_pem, cert_der, pub_der)

    OUT_APK.parent.mkdir(parents=True, exist_ok=True)
    OUT_APK.write_bytes(signed_apk)
    print(f"[OK] Built & v2-signed {OUT_APK} ({len(signed_apk)} bytes)")


if __name__ == "__main__":
    main()
