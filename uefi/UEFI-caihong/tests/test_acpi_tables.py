#!/usr/bin/env python3
"""Unit tests validating generated SM8650 / OnePlus Pad Pro (OPD2404) ACPI tables."""
from pathlib import Path
import struct
import unittest

ACPI_DIR = Path(__file__).resolve().parents[1] / "AcpiTables"


def check_checksum(data: bytes) -> bool:
    return len(data) >= 36 and (sum(data) % 256) == 0


class TestCaihongAcpiTables(unittest.TestCase):
    def test_all_tables_present_and_valid_checksum(self):
        expected = [
            "FACP.aml",
            "APIC.aml",
            "APIC_Gicv2m.aml",
            "GTDT.aml",
            "PPTT.aml",
            "DSDT_Caihong.aml",
            "SSDT_Caihong.aml",
            "MCFG_Caihong.aml",
        ]
        for name in expected:
            data = (ACPI_DIR / name).read_bytes()
            self.assertTrue(check_checksum(data), f"{name} bad checksum")
            length = struct.unpack_from("<I", data, 4)[0]
            self.assertEqual(length, len(data), f"{name} length mismatch")

    def test_facp_arm64_psci_hw_reduced(self):
        data = (ACPI_DIR / "FACP.aml").read_bytes()
        self.assertEqual(data[:4], b"FACP")
        self.assertEqual(data[45], 0x08)  # Tablet PM profile
        flags = struct.unpack_from("<I", data, 112)[0]
        self.assertTrue(flags & (1 << 20), "HW_REDUCED_ACPI must be set")
        self.assertTrue(flags & (1 << 21), "LOW_POWER_S0_IDLE_CAPABLE must be set")
        arm_flags = struct.unpack_from("<H", data, 129)[0]
        self.assertTrue(arm_flags & 1, "PSCI_COMPLIANT must be set")

    def test_apic_sm8650_8cores_gicv3(self):
        data = (ACPI_DIR / "APIC.aml").read_bytes()
        self.assertEqual(data[:4], b"APIC")
        off = 44
        mpidrs = []
        effs = []
        gicd_base = None
        gicr_base = None
        while off < len(data):
            t, l = struct.unpack_from("<BB", data, off)
            if t == 0x0B:  # GICC
                self.assertEqual(l, 80)
                mpidr = struct.unpack_from("<Q", data, off + 68)[0]
                eff = data[off + 76]
                mpidrs.append(mpidr)
                effs.append(eff)
            elif t == 0x0C:  # GICD
                gicd_base = struct.unpack_from("<Q", data, off + 8)[0]
            elif t == 0x0E:  # GICR
                gicr_base = struct.unpack_from("<Q", data, off + 4)[0]
            off += l
        self.assertEqual(mpidrs, [i << 8 for i in range(8)])
        self.assertEqual(effs, [0, 0, 1, 1, 1, 1, 1, 2])
        self.assertEqual(gicd_base, 0x17100000)
        self.assertEqual(gicr_base, 0x17180000)

    def test_apic_gicv2m_msi_frame(self):
        data = (ACPI_DIR / "APIC_Gicv2m.aml").read_bytes()
        off = 44
        found = None
        while off < len(data):
            t, l = struct.unpack_from("<BB", data, off)
            if t == 0x0D:
                found = struct.unpack_from("<IQIHH", data, off + 4)
            off += l
        self.assertEqual(found, (0, 0x17110000, 1, 32, 800))

    def test_gtdt_sm8650_memtimer(self):
        data = (ACPI_DIR / "GTDT.aml").read_bytes()
        self.assertEqual(data[:4], b"GTDT")
        sec_el1, _, nsec_el1, _, virt, _, nsec_el2, _ = struct.unpack_from("<8I", data, 48)
        self.assertEqual((sec_el1, nsec_el1, virt, nsec_el2), (0x1D, 0x1E, 0x1B, 0x1A))
        gt_addr = struct.unpack_from("<Q", data, 0x64)[0]
        self.assertEqual(gt_addr, 0x17420000)

    def test_dsdt_lpi_gated_no_pep0(self):
        data = (ACPI_DIR / "DSDT_Caihong.aml").read_bytes()
        self.assertEqual(data[:4], b"DSDT")
        # 1 SYSM + 4 clusters + 8 CPUs all expose _LPI
        self.assertEqual(data.count(b"_LPI"), 13)
        for token in (b"platform.SS1", b"platform.SS2", b"platform.DRIPS",
                      b"NCC.C1", b"NCC.C4"):
            self.assertIn(token, data, f"DSDT missing {token!r}")
        for i in range(4):
            self.assertIn(f"Cluster{i}.CL4".encode(), data)
            self.assertIn(f"Cluster{i}.CL5".encode(), data)
        # Align with SharkyWoA-sheng stable DSDT: no PEP0 device, no PEP _DSM handshake
        for token in (b"PEP0", b"QCOM0C17", bytes.fromhex("4ca35c8d83ae2a4a9dd1a74ffead548b")):
            self.assertNotIn(token, data, f"DSDT must not expose {token!r}")
        # PEPI Name + 5 If (PEPI) gates (SYSM + 4 clusters); no assignment can ever set PEPI=1
        self.assertEqual(data.count(b"PEPI"), 6)

    def test_ssdt_wake_attributes(self):
        data = (ACPI_DIR / "SSDT_Caihong.aml").read_bytes()
        self.assertEqual(data[:4], b"SSDT")
        irqs = []
        for i in range(len(data) - 10):
            if data[i:i + 3] == b"\x89\x06\x00" and data[i + 4] == 0x01:
                flags = data[i + 3]
                vec = struct.unpack_from("<I", data, i + 5)[0]
                irqs.append((flags, vec))
        # KEYS 0x201 = SharedAndWake (0x11) matching sheng KEY0; POGO SE7 IRQ 0x263 stays Exclusive
        self.assertIn((0x11, 0x201), irqs, "KEYS must be SharedAndWake on GSIV 0x201")
        self.assertIn((0x01, 0x263), irqs, "POGO SE7 IRQ 0x263 must remain Exclusive")
        # Regression guards: POGO must not claim TPL0's shared TLMM summary IRQ 0xF0 with SharedAndWake flags
        self.assertNotIn((0x19, 0xF0), irqs, "POGO must not declare SharedAndWake on TPL0 TLMM IRQ 0xF0")
        # Regression guards: no new CAIH0008/0009/000A devices (CAM0 forced QcomCamera onto ACPI GIC IRQ path)
        for token in (b"CAIH0008", b"CAIH0009", b"CAIH000A", b"IRIS"):
            self.assertNotIn(token, data, f"SSDT must not expose {token!r}")

    def test_ssdt_key_devices_intact(self):
        data = (ACPI_DIR / "SSDT_Caihong.aml").read_bytes()
        self.assertEqual(data[:4], b"SSDT")
        # Original stable device HIDs / IDs must remain intact
        for token in (b"QCOM0750", b"CAIH0001", b"NVTK3653", b"CAIH0002", b"CAIH0003",
                      b"CAIH0004", b"CAIH0005", b"CAIH0006", b"CAIH0007", b"QCOM7850",
                      bytes.fromhex("41d00c02"), bytes.fromhex("41d00a08")):
            self.assertIn(token, data, f"SSDT missing original device {token!r}")
        # TPL0 SPI (QUP1 SE4 0x00A90000 / 0x4000) and POGO UART (0x00A9C000 / 0x4000) MMIO intact
        for base, length in ((0x00A90000, 0x00004000), (0x00A9C000, 0x00004000)):
            desc = b"\x86" + struct.pack("<HBII", 9, 0x01, base, length)
            self.assertIn(desc, data, f"missing Memory32Fixed {base:#x}/{length:#x}")

    def test_ssdt_s0w_values(self):
        # Parse _S0W byte values by scanning for Name(_S0W, X) opcode: 08 5F 53 30 57 0A XX
        data = (ACPI_DIR / "SSDT_Caihong.aml").read_bytes()
        pat = b"\x08_S0W\x0a"
        vals = [data[i + len(pat)] for i in range(len(data)) if data[i:i + len(pat)] == pat]
        # GPU0=3, PERF=4, TPL0=4, KEYS=3, POGO=4, AUD0=4, USB1=3, BTH0=3, WCN0=3
        self.assertEqual(vals.count(3), 5)
        self.assertEqual(vals.count(4), 4)


if __name__ == "__main__":
    unittest.main()
