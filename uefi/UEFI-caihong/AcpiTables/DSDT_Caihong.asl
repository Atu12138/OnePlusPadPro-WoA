/*
 * DSDT_Caihong.asl - Minimal Windows 11 ARM64 DSDT for OnePlus Pad Pro (caihong / OPD2404, SM8650).
 * Hardware topology verified against live OPD2404 FDT (Android 16, SM8650 / pineapple):
 *   - 4-cluster 8-core CPU topology: CLS0 (2x A520), CLS1 (3x A720), CLS2 (2x A720), CLS3 (1x X4)
 *   - UFS0 (QCOM24A5) @ 0x01D84000, GIC_SPI 0x109 -> GSIV 0x129
 *   - URS0/USB0/UFN0 (QCOM0C8B / DWC3) @ 0x0A600000, GIC_SPI 0x85 -> GSIV 0xA5, PWR SPI 0x82 -> GSIV 0xA2
 * S0ix / Modern Standby (aligned with SharkyWoA-sheng stable DSDT):
 *   - No PEP0 (QCOM0C17) device: avoids Windows loading a vendor PEP driver that gates QUP/PCIe/GLink clocks early
 *   - SYSM / CLS0..3 _LPI methods are guarded by If (PEPI); PEPI stays 0 (no PEP handshake sets it), so cluster/system LPI states are never exposed to Windows
 *   - CPU0..7 static Name (_LPI) packages (NCC.C1 / NCC.C4) match sheng's stable processor idle topology
 */
DefinitionBlock ("", "DSDT", 2, "ONEPLS", "CAIH8650", 0x00000001)
{
    Scope (\_SB)
    {
        Name (PSUB, "MTP08650")
        Name (PEPI, Zero)

        Device (SYSM)
        {
            Name (_HID, "ACPI0010")
            Name (_UID, 0x04)

            Method (_LPI, 0, NotSerialized)
            {
                If (PEPI)
                {
                    Return (Package (0x06)
                {
                    Zero,
                    0x02000000,
                    0x03,
                    Package (0x0A)
                    {
                        0x1D4C,
                        0x01F4,
                        One,
                        Zero,
                        Zero,
                        Zero,
                        0x0100,
                        Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                        Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                        "platform.SS1"
                    },
                    Package (0x0A)
                    {
                        0x1F40,
                        0x0BB8,
                        One,
                        Zero,
                        Zero,
                        Zero,
                        0x0200,
                        Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                        Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                        "platform.SS2"
                    },
                    Package (0x0A)
                    {
                        0x2328,
                        0x1388,
                        One,
                        0x20,
                        Zero,
                        Zero,
                        0xC300,
                        Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                        Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                        "platform.DRIPS"
                    }
                })
                }
            }

            /* Cluster 0: 2x Cortex-A520 (CPU0, CPU1) */
            Device (CLS0)
            {
                Name (_HID, "ACPI0010")
                Name (_UID, Zero)
                Method (_STA, 0, NotSerialized) { Return (0x0F) }

                Method (_LPI, 0, NotSerialized)
                {
                    If (PEPI)
                {
                    Return (Package (0x05)
                    {
                        Zero,
                        0x01000000,
                        0x02,
                        Package (0x0A)
                        {
                            0x23B8,
                            0x092E,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            0x40,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "Cluster0.CL4"
                        },
                        Package (0x0A)
                        {
                            0x27A6,
                            0x1130,
                            One,
                            Zero,
                            Zero,
                            0x03,
                            0x50,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "Cluster0.CL5"
                        }
                    })
                }

                }

                Device (CPU0)
                {
                    Name (_HID, "ACPI0007")
                    Name (_UID, Zero)
                    Method (_STA, 0, NotSerialized) { Return (0x0F) }

                    Name (_LPI, Package (0x05)
                    {
                        Zero,
                        Zero,
                        0x02,
                        Package (0x0A)
                        {
                            Zero,
                            Zero,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C1"
                        },
                        Package (0x0A)
                        {
                            0x0258,
                            0x01F4,
                            Zero,
                            Zero,
                            Zero,
                            0x02,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C4"
                        }
                    })
                }

                Device (CPU1)
                {
                    Name (_HID, "ACPI0007")
                    Name (_UID, One)
                    Method (_STA, 0, NotSerialized) { Return (0x0F) }

                    Name (_LPI, Package (0x05)
                    {
                        Zero,
                        Zero,
                        0x02,
                        Package (0x0A)
                        {
                            Zero,
                            Zero,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C1"
                        },
                        Package (0x0A)
                        {
                            0x0258,
                            0x01F4,
                            Zero,
                            Zero,
                            Zero,
                            0x02,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C4"
                        }
                    })
                }
            }

            /* Cluster 1: 3x Cortex-A720 (CPU2, CPU3, CPU4) */
            Device (CLS1)
            {
                Name (_HID, "ACPI0010")
                Name (_UID, One)
                Method (_STA, 0, NotSerialized) { Return (0x0F) }

                Method (_LPI, 0, NotSerialized)
                {
                    If (PEPI)
                {
                    Return (Package (0x05)
                    {
                        Zero,
                        0x01000000,
                        0x02,
                        Package (0x0A)
                        {
                            0x23B8,
                            0x092E,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            0x40,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "Cluster1.CL4"
                        },
                        Package (0x0A)
                        {
                            0x27A6,
                            0x1130,
                            One,
                            Zero,
                            Zero,
                            0x03,
                            0x50,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "Cluster1.CL5"
                        }
                    })
                }

                }

                Device (CPU2)
                {
                    Name (_HID, "ACPI0007")
                    Name (_UID, 0x02)
                    Method (_STA, 0, NotSerialized) { Return (0x0F) }

                    Name (_LPI, Package (0x05)
                    {
                        Zero,
                        Zero,
                        0x02,
                        Package (0x0A)
                        {
                            Zero,
                            Zero,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C1"
                        },
                        Package (0x0A)
                        {
                            0x0258,
                            0x01F4,
                            Zero,
                            Zero,
                            Zero,
                            0x02,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C4"
                        }
                    })
                }

                Device (CPU3)
                {
                    Name (_HID, "ACPI0007")
                    Name (_UID, 0x03)
                    Method (_STA, 0, NotSerialized) { Return (0x0F) }

                    Name (_LPI, Package (0x05)
                    {
                        Zero,
                        Zero,
                        0x02,
                        Package (0x0A)
                        {
                            Zero,
                            Zero,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C1"
                        },
                        Package (0x0A)
                        {
                            0x0258,
                            0x01F4,
                            Zero,
                            Zero,
                            Zero,
                            0x02,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C4"
                        }
                    })
                }

                Device (CPU4)
                {
                    Name (_HID, "ACPI0007")
                    Name (_UID, 0x04)
                    Method (_STA, 0, NotSerialized) { Return (0x0F) }

                    Name (_LPI, Package (0x05)
                    {
                        Zero,
                        Zero,
                        0x02,
                        Package (0x0A)
                        {
                            Zero,
                            Zero,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C1"
                        },
                        Package (0x0A)
                        {
                            0x0258,
                            0x01F4,
                            Zero,
                            Zero,
                            Zero,
                            0x02,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C4"
                        }
                    })
                }
            }

            /* Cluster 2: 2x Cortex-A720 (CPU5, CPU6) */
            Device (CLS2)
            {
                Name (_HID, "ACPI0010")
                Name (_UID, 0x02)
                Method (_STA, 0, NotSerialized) { Return (0x0F) }

                Method (_LPI, 0, NotSerialized)
                {
                    If (PEPI)
                {
                    Return (Package (0x05)
                    {
                        Zero,
                        0x01000000,
                        0x02,
                        Package (0x0A)
                        {
                            0x23B8,
                            0x092E,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            0x40,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "Cluster2.CL4"
                        },
                        Package (0x0A)
                        {
                            0x27A6,
                            0x1130,
                            One,
                            Zero,
                            Zero,
                            0x03,
                            0x50,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "Cluster2.CL5"
                        }
                    })
                }

                }

                Device (CPU5)
                {
                    Name (_HID, "ACPI0007")
                    Name (_UID, 0x05)
                    Method (_STA, 0, NotSerialized) { Return (0x0F) }

                    Name (_LPI, Package (0x05)
                    {
                        Zero,
                        Zero,
                        0x02,
                        Package (0x0A)
                        {
                            Zero,
                            Zero,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C1"
                        },
                        Package (0x0A)
                        {
                            0x0258,
                            0x01F4,
                            Zero,
                            Zero,
                            Zero,
                            0x02,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C4"
                        }
                    })
                }

                Device (CPU6)
                {
                    Name (_HID, "ACPI0007")
                    Name (_UID, 0x06)
                    Method (_STA, 0, NotSerialized) { Return (0x0F) }

                    Name (_LPI, Package (0x05)
                    {
                        Zero,
                        Zero,
                        0x02,
                        Package (0x0A)
                        {
                            Zero,
                            Zero,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C1"
                        },
                        Package (0x0A)
                        {
                            0x0258,
                            0x01F4,
                            Zero,
                            Zero,
                            Zero,
                            0x02,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C4"
                        }
                    })
                }
            }

            /* Cluster 3: 1x Cortex-X4 (CPU7) */
            Device (CLS3)
            {
                Name (_HID, "ACPI0010")
                Name (_UID, 0x03)
                Method (_STA, 0, NotSerialized) { Return (0x0F) }

                Method (_LPI, 0, NotSerialized)
                {
                    If (PEPI)
                {
                    Return (Package (0x05)
                    {
                        Zero,
                        0x01000000,
                        0x02,
                        Package (0x0A)
                        {
                            0x23B8,
                            0x092E,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            0x40,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "Cluster3.CL4"
                        },
                        Package (0x0A)
                        {
                            0x27A6,
                            0x1130,
                            One,
                            Zero,
                            Zero,
                            0x03,
                            0x50,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "Cluster3.CL5"
                        }
                    })
                }

                }

                Device (CPU7)
                {
                    Name (_HID, "ACPI0007")
                    Name (_UID, 0x07)
                    Method (_STA, 0, NotSerialized) { Return (0x0F) }

                    Name (_LPI, Package (0x05)
                    {
                        Zero,
                        Zero,
                        0x02,
                        Package (0x0A)
                        {
                            Zero,
                            Zero,
                            One,
                            Zero,
                            Zero,
                            Zero,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C1"
                        },
                        Package (0x0A)
                        {
                            0x0258,
                            0x01F4,
                            Zero,
                            Zero,
                            Zero,
                            0x02,
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x7F, 0x20, 0x00, 0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            Buffer (0x11) { 0x82, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x79, 0x00 },
                            "NCC.C4"
                        }
                    })
                }
            }
        }

        /* Internal UFS 4.0 Host Controller (SM8650 ufshc@1d84000, GIC_SPI 0x109 = GSIV 0x129) */
        Device (UFS0)
        {
            Name (_HID, "QCOM24A5")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x01D84000, 0x00015000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x00000129,
                }
            })

            Device (DEV0)
            {
                Method (_ADR, 0, NotSerialized) { Return (0x08) }
                Method (_RMV, 0, NotSerialized) { Return (Zero) }
            }
        }

        /* USB-C DWC3 Role-Switch Controller (SM8650 usb@a600000, DWC3 SPI 0x85 -> GSIV 0xA5) */
        Name (CCST, Buffer (One) { 0x02 })
        Name (HSFL, Buffer (One) { 0x00 })

        Device (UUPC)
        {
            Name (_HID, EisaId ("PNP0A05"))
            Name (_UID, "USB _UPC Object Container")
            Name (UPCC, Package (0x04) { One, 0x09, Zero, Zero })
        }

        Device (URS0)
        {
            Name (_HID, "QCOM0C8B")
            Name (_CID, Package (0x02) { "PNP0CA1", "QCOMFFE1" })
            Alias (PSUB, _SUB)
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0A600000, 0x000FFFFF)
            })

            Device (USB0)
            {
                Name (_ADR, Zero)
                Name (_S0W, 0x03)
                Method (_STA, 0, NotSerialized) { Return (0x0F) }
                Method (_UPC, 0, NotSerialized) { Return (^^^UUPC.UPCC) }
                Method (CCVL, 0, NotSerialized) { Return (CCST) }
                Method (HSEN, 0, NotSerialized) { Return (HSFL) }

                Name (_CRS, ResourceTemplate ()
                {
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, ,, )
                    {
                        0x000000A5, /* DWC3 core interrupt (GIC_SPI 0x85 + 32) */
                    }
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, ,, )
                    {
                        0x000000A2, /* USB power event interrupt (GIC_SPI 0x82 + 32) */
                    }
                })

                Method (_DSM, 4, Serialized)
                {
                    If ((Arg0 == ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899")))
                    {
                        Switch (ToInteger (Arg2))
                        {
                            Case (Zero)
                            {
                                If ((ToInteger (Arg1) == Zero)) { Return (Buffer (One) { 0x1D }) }
                                Return (Buffer (One) { 0x01 })
                            }
                            Case (0x02) { Return (Zero) }
                            Case (0x03) { Return (Zero) }
                            Case (0x04) { Return (0x02) }
                        }
                    }
                    Return (Buffer (One) { 0x00 })
                }

                Method (PHYC, 0, NotSerialized)
                {
                    Name (CFG0, Package (0x00) {})
                    Return (CFG0)
                }
            }

            Device (UFN0)
            {
                Name (_ADR, One)
                Name (_S0W, 0x03)
                Method (_STA, 0, NotSerialized) { Return (0x0F) }
                Method (_UPC, 0, NotSerialized) { Return (^^^UUPC.UPCC) }
                Method (CCVL, 0, NotSerialized) { Return (CCST) }

                Name (_CRS, ResourceTemplate ()
                {
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, ,, )
                    {
                        0x000000A5,
                    }
                    Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, ,, )
                    {
                        0x000000A2,
                    }
                })

                Method (PHYC, 0, NotSerialized)
                {
                    Name (CFG0, Package (0x00) {})
                    Return (CFG0)
                }
            }
        }
    }
}