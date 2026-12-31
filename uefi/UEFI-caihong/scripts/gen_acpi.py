#!/usr/bin/env python3
"""Generate verified SM8650 / OnePlus Pad Pro (caihong / OPD2404) ACPI tables.

Builds:
  - FACP.aml  (FADT v5: HW-Reduced, Low-Power S0 Idle, PSCI Compliant, Tablet PM Profile)
  - APIC.aml  (MADT v5: 8x GICC 2+3+2+1, GICD 0x17100000, GICR 0x17180000)
  - GTDT.aml  (Generic Timer v2: Arch timers + MemTimer 0x17420000 Frame0)
  - PPTT.aml  (Processor Properties Topology v2: SM8650 4-cluster 2xA520 + 3xA720 + 2xA720 + 1xX4)
  - MCFG_Caihong.aml (PCIe0 ECAM 0x60000000 Bus 1..1, reserved for Phase 3 PCIe0 bring-up)
  - DSDT_Caihong.aml & SSDT_Caihong.aml (compiled via iasl)
"""
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
ACPI_DIR = ROOT / "AcpiTables"

OEM_ID = b"ONEPLS"
OEM_TABLE_ID = b"CAIH8650"
OEM_REV = 0x00008650
CREATOR_ID = b"CAIH"
CREATOR_REV = 1


def finalize_acpi_table(buf: bytearray) -> bytes:
    struct.pack_into("<I", buf, 4, len(buf))
    buf[9] = 0
    buf[9] = (-sum(buf)) & 0xFF
    assert sum(buf) % 256 == 0
    return bytes(buf)


def acpi_header(sig: bytes, rev: int, oem_table_id: bytes = OEM_TABLE_ID) -> bytearray:
    assert len(sig) == 4 and len(OEM_ID) == 6 and len(oem_table_id) == 8 and len(CREATOR_ID) == 4
    return bytearray(struct.pack(
        "<4sIBB6s8sI4sI",
        sig, 0, rev, 0, OEM_ID, oem_table_id, OEM_REV, CREATOR_ID, CREATOR_REV
    ))


def build_facp() -> bytes:
    # ACPI 5.1 FADT (length 0x10C = 268 bytes, clean revision 5 without length warning)
    buf = bytearray(268)
    hdr = acpi_header(b"FACP", 5)
    buf[0:36] = hdr
    buf[45] = 0x08  # Preferred_PM_Profile = 8 (Tablet)
    # IA-PC Boot Architecture Flags (offset 109): PCIe ASPM not supported = 0x0010
    struct.pack_into("<H", buf, 109, 0x0010)
    # Flags (offset 112): HW_REDUCED_ACPI (BIT20) | LOW_POWER_S0_IDLE_CAPABLE (BIT21) = 0x00300000
    struct.pack_into("<I", buf, 112, 0x00300000)
    # ARM Boot Architecture Flags (offset 129): PSCI_COMPLIANT (BIT0) = 0x0001
    struct.pack_into("<H", buf, 129, 0x0001)
    # FADT Minor Version (offset 131): 1 (ACPI 5.1)
    buf[131] = 1
    return finalize_acpi_table(buf)


def build_apic(include_its: bool = False, include_gicv2m: bool = False) -> bytes:
    buf = acpi_header(b"APIC", 5)
    # Local Interrupt Controller Address (0) + Flags (0)
    buf.extend(struct.pack("<II", 0, 0))

    # SM8650 8 cores: 2x Cortex-A520 (eff=0), 5x Cortex-A720 (eff=1), 1x Cortex-X4 (eff=2)
    eff_classes = [0, 0, 1, 1, 1, 1, 1, 2]
    for i in range(8):
        mpidr = i << 8
        gicr_base = 0x17180000 + i * 0x40000
        # MADT GICC (Type 0x0B, Length 80 = 0x50)
        gicc = struct.pack(
            "<BBHIIIIIQQQQIQQBBH",
            0x0B,        # Type = GICC
            80,          # Length
            0,           # Reserved
            i,           # CPU Interface Number
            i,           # ACPI Processor UID
            1,           # Flags: Enabled
            0,           # Parking Protocol Version
            0x17,        # Performance Interrupt GSIV (PPI 7 + 16 = 23)
            0,           # Parked Address
            0,           # Physical Base Address (GICv3 sysreg -> 0)
            0,           # GICV
            0,           # GICH
            0x19,        # VGIC Maintenance Interrupt (PPI 9 + 16 = 25)
            gicr_base,   # GICR Base Address
            mpidr,       # MPIDR
            eff_classes[i],  # Processor Power Efficiency Class
            0,           # Reserved
            0,           # SPE Overflow Interrupt
        )
        assert len(gicc) == 80
        buf.extend(gicc)

    # GIC Distributor (Type 0x0C, Length 24 = 0x18)
    gicd = struct.pack(
        "<BBHIQIB3s",
        0x0C, 24, 0,
        0,           # GIC ID
        0x17100000,  # Physical Base Address
        0,           # System Vector Base
        3,           # GIC Version = 3
        b"\x00\x00\x00",
    )
    assert len(gicd) == 24
    buf.extend(gicd)

    # GIC Redistributor (Type 0x0E, Length 16 = 0x10)
    gicr = struct.pack(
        "<BBHQI",
        0x0E, 16, 0,
        0x17180000,  # Discovery Range Base Address
        0x00200000,  # Discovery Range Length (2 MiB)
    )
    assert len(gicr) == 16
    buf.extend(gicr)

    if include_gicv2m:
        # GIC MSI Frame (Type 0x0D, Length 24 = 0x18): 0x17110000, SPI_COUNT_BASE_SELECT=1, 32 SPIs @ 800
        v2m = struct.pack(
            "<BBHIQIHH",
            0x0D, 24, 0,
            0,           # GIC MSI Frame ID
            0x17110000,  # Physical Base Address
            0x00000001,  # Flags: SPI Count/Base Select override
            32,          # SPI Count
            800,         # SPI Base
        )
        assert len(v2m) == 24
        buf.extend(v2m)

    if include_its:
        # GIC ITS (Type 0x0F, Length 20 = 0x14)
        its = struct.pack("<BBHIQI", 0x0F, 20, 0, 0, 0x17140000, 0)
        assert len(its) == 20
        buf.extend(its)

    return finalize_acpi_table(buf)


def build_gtdt() -> bytes:
    buf = acpi_header(b"GTDT", 2)
    # CNTControlBase = -1 (not provided), Reserved = 0
    # Arch Timer GSIVs: SecEL1=0x1D, NonSecEL1=0x1E, Virt=0x1B, NonSecEL2=0x1A (flags=0x04 Always-On)
    # CNTReadBase = -1, PlatformTimerCount = 1, PlatformTimerOffset = 0x60
    buf.extend(struct.pack(
        "<QIIIIIIIIIQII",
        0xFFFFFFFFFFFFFFFF, 0,
        0x1D, 0x04,
        0x1E, 0x04,
        0x1B, 0x04,
        0x1A, 0x04,
        0xFFFFFFFFFFFFFFFF,
        1, 0x60,
    ))
    assert len(buf) == 0x60

    # Platform Timer: GT Block (Type 0x00, Length 0x3C = 60, 1 timer frame)
    # Verified from live.dts memtimer@17420000 / frame@17421000 / EL0 @17422000 / SPI 8 (0x28) / SPI 6 (0x26)
    gt_block = struct.pack(
        "<BHBQII",
        0x00, 0x3C, 0,  # Type, Length, Reserved
        0x17420000,     # GT Block Physical Address
        1,              # GT Block Timer Count
        0x14,           # GT Block Timer Offset (20)
    )
    gt_frame = struct.pack(
        "<B3sQQIIIII",
        0, b"\x00\x00\x00",
        0x17421000,     # CNTBaseN
        0x17422000,     # CNTEL0BaseN
        0x28, 0,        # Physical Timer GSIV (SPI 8 + 32 = 40), Flags
        0x26, 0,        # Virtual Timer GSIV (SPI 6 + 32 = 38), Flags
        0x02,           # Common Flags: Always-On
    )
    assert len(gt_block) + len(gt_frame) == 0x3C
    buf.extend(gt_block)
    buf.extend(gt_frame)
    return finalize_acpi_table(buf)


def build_pptt() -> bytes:
    """Build SM8650 (Snapdragon 8 Gen 3) 4-cluster 2+3+2+1 PPTT v2.

    Verified topology from live OPD2404 /sys/devices/system/cpu/cpu*/cache/index*/shared_cpu_list:
      - Shared L3 (cpu0-7): 12 MiB (12-way, 16384 sets, 64B line)
      - Cluster 0 (cpu0-1, 2x Cortex-A520): L1D 32 KiB + L1I 32 KiB private, L2 512 KiB shared (cpu0-1)
      - Cluster 1 (cpu2-4, 3x Cortex-A720): L1D 64 KiB + L1I 64 KiB private, L2 512 KiB private
      - Cluster 2 (cpu5-6, 2x Cortex-A720): L1D 64 KiB + L1I 64 KiB private, L2 512 KiB private
      - Cluster 3 (cpu7,   1x Cortex-X4):   L1D 64 KiB + L1I 64 KiB private, L2 2 MiB private
    """
    buf = acpi_header(b"PPTT", 2)

    def add_proc(flags: int, parent: int, uid: int, *resources: int) -> int:
        off = len(buf)
        cnt = len(resources)
        buf.extend(struct.pack("<BBH4I" + "I" * cnt, 0, 20 + 4 * cnt, 0, flags, parent, uid, cnt, *resources))
        return off

    def add_cache(size: int, ways: int, line: int, attrs: int, next_level: int = 0) -> int:
        off = len(buf)
        sets, rem = divmod(size, ways * line)
        assert sets > 0 and rem == 0
        # Flags: all valid bits (0x7F)
        buf.extend(struct.pack("<BBHIIIIBBH", 1, 24, 0, 0x7F, next_level, size, sets, ways, attrs, line))
        return off

    # Attributes: 0x0A = WriteBack Unified, 0x02 = WriteBack Data, 0x04 = WriteBack Instruction
    l3 = add_cache(12 * 1024 * 1024, 12, 64, 0x0A, 0)
    # Package node (SYSM _UID = 4): Physical Package (BIT0) | ACPI Processor ID valid (BIT1) = 0x03
    pkg = add_proc(0x03, 0, 4, l3)

    # Cluster 0 owns the shared 512 KiB L2 for cpu0 & cpu1
    l2_c0 = add_cache(512 * 1024, 8, 64, 0x0A, 0)
    cls0 = add_proc(0x02, pkg, 0, l2_c0)
    cls1 = add_proc(0x02, pkg, 1)
    cls2 = add_proc(0x02, pkg, 2)
    cls3 = add_proc(0x02, pkg, 3)

    # Leaf CPU flags: ACPI Processor ID valid (BIT1) | Leaf (BIT3) = 0x0A
    for i in range(2):
        l1d = add_cache(32 * 1024, 4, 64, 0x02, 0)
        l1i = add_cache(32 * 1024, 4, 64, 0x04, 0)
        add_proc(0x0A, cls0, i, l1d, l1i)

    for i in (2, 3, 4):
        l2 = add_cache(512 * 1024, 8, 64, 0x0A, 0)
        l1d = add_cache(64 * 1024, 4, 64, 0x02, l2)
        l1i = add_cache(64 * 1024, 4, 64, 0x04, l2)
        add_proc(0x0A, cls1, i, l1d, l1i)

    for i in (5, 6):
        l2 = add_cache(512 * 1024, 8, 64, 0x0A, 0)
        l1d = add_cache(64 * 1024, 4, 64, 0x02, l2)
        l1i = add_cache(64 * 1024, 4, 64, 0x04, l2)
        add_proc(0x0A, cls2, i, l1d, l1i)

    l2_x4 = add_cache(2 * 1024 * 1024, 16, 64, 0x0A, 0)
    l1d_x4 = add_cache(64 * 1024, 4, 64, 0x02, l2_x4)
    l1i_x4 = add_cache(64 * 1024, 4, 64, 0x04, l2_x4)
    add_proc(0x0A, cls3, 7, l1d_x4, l1i_x4)

    return finalize_acpi_table(buf)


def build_mcfg() -> bytes:
    buf = acpi_header(b"MCFG", 1, b"CAIHWIN ")
    buf.extend(struct.pack("<Q", 0))  # Reserved
    # PCIe0 ECAM Base 0x60000000, Segment 0, Bus 1..1
    buf.extend(struct.pack("<QHBBI", 0x60000000, 0, 1, 1, 0))
    return finalize_acpi_table(buf)


def main():
    ACPI_DIR.mkdir(parents=True, exist_ok=True)
    tables = {
        "FACP.aml": build_facp(),
        "APIC.aml": build_apic(include_its=False),
        "APIC_Gicv2m.aml": build_apic(include_its=False, include_gicv2m=True),
        "APIC_Its.aml": build_apic(include_its=True),
        "GTDT.aml": build_gtdt(),
        "PPTT.aml": build_pptt(),
        "MCFG_Caihong.aml": build_mcfg(),
    }
    for name, data in tables.items():
        (ACPI_DIR / name).write_bytes(data)
        print(f"[OK] Generated {name:18s} ({len(data):4d} bytes, checksum=0x{data[9]:02x})")

    iasl = shutil.which("iasl") or "/opt/homebrew/bin/iasl"
    for asl in ("DSDT_Caihong.asl", "SSDT_Caihong.asl"):
        src = ACPI_DIR / asl
        out_prefix = ACPI_DIR / src.stem
        subprocess.run([iasl, "-p", str(out_prefix), str(src)], check=True)
        aml = ACPI_DIR / f"{src.stem}.aml"
        print(f"[OK] Compiled  {aml.name:18s} ({aml.stat().st_size:4d} bytes)")


if __name__ == "__main__":
    main()
