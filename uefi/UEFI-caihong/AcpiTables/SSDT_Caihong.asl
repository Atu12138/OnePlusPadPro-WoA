/*
 * SSDT_Caihong.asl - Board-specific Windows 11 ARM64 SSDT for OnePlus Pad Pro (caihong / OPD2404, SM8650).
 * All MMIO windows and GSIVs verified from live OPD2404 FDT.
 */
DefinitionBlock ("", "SSDT", 2, "ONEPLS", "CAIHWIN ", 0x00000001)
{
    Scope (\_SB)
    {
        /* Adreno 750v2 (GEN7_9_1, chipid 0x43051401) + MDSS/DPU */
        Device (GPU0)
        {
            Name (_HID, "QCOM0750")
            Name (_CID, "CAIH0750")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Name (_S0W, 0x03)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x03D00000, 0x00040000) /* KGSL 3D0 registers */
                Memory32Fixed (ReadWrite, 0x03D68000, 0x00037000) /* Gen7 GMU registers */
                Memory32Fixed (ReadWrite, 0x03DA0000, 0x00040000) /* KGSL SMMU */
                Memory32Fixed (ReadWrite, 0x0AE00000, 0x000B0000) /* MDSS + DPU + DSI0/1 */
                Memory32Fixed (ReadWrite, 0x0AF00000, 0x00020000) /* DISP_CC */
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x0000014C, /* KGSL 3D0 IRQ (GIC_SPI 0x12C + 32) */
                }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x00000150, /* GMU HFI IRQ (GIC_SPI 0x130 + 32) */
                }
            })
        }

        /* SM8650 4-domain EPSS CPU DVFS + TSENS Thermal Controller */
        Device (PERF)
        {
            Name (_HID, "CAIH0001")
            Name (_UID, Zero)
            Name (_S0W, 0x04)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x17D91000, 0x00004000) /* EPSS domains 0..3 */
                Memory32Fixed (ReadWrite, 0x0C222000, 0x00009000) /* TSENS0..2 SROT + TM */
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x0000003E, /* DCVSH0 (SPI 0x1E + 32) */
                    0x0000003F, /* DCVSH1 (SPI 0x1F + 32) */
                    0x00000033, /* DCVSH2 (SPI 0x13 + 32) */
                    0x00000302, /* DCVSH3 (SPI 0x2E2 + 32) */
                }
            })
        }

        /* Novatek NT36532 Touch & Stylus on QUP1 SE4 (spi@00A90000, IRQ GPIO 162, RST GPIO 161) */
        Device (TPL0)
        {
            Name (_HID, "NVTK3653")
            Name (_CID, "CAIH3653")
            Name (_UID, Zero)
            Name (_S0W, 0x04)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00A90000, 0x00004000) /* QUP1 SE4 SPI */
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, ,, )
                {
                    0x000000F0, /* TLMM summary IRQ (GIC_SPI 0xD0 + 32) */
                }
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x00000185, /* QUP1 SE4 SPI IRQ (GIC_SPI 0x165 + 32) */
                }
            })
        }

        /* Physical Power & Volume Buttons (SPMI PMK8550 PON + PM8550 GPIO6, PDC Pin 1 -> GSIV 0x201) */
        Device (KEYS)
        {
            Name (_HID, "CAIH0002")
            Name (_UID, Zero)
            Name (_S0W, 0x03)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_CRS, ResourceTemplate ()
            {
                Interrupt (ResourceConsumer, Level, ActiveHigh, ExclusiveAndWake, ,, )
                {
                    0x00000201, /* PDC Pin 1 -> GIC_SPI 481 + 32 = 513 (0x201) */
                }
            })
        }

        /* Battery Miniclass Device (9510 mAh, ADSP PMIC GLINK + adsp_apps Audio Bridge) */
        Device (BATT)
        {
            Name (_HID, "CAIH0003")
            Name (_UID, Zero)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
        }

        /* Official OnePlus Pogo Magnetic Keyboard & Precision Touchpad (QUP1 SE7 UART, GIC SPI 579 -> GSIV 0x263) */
        Device (POGO)
        {
            Name (_HID, "CAIH0004")
            Name (_UID, Zero)
            Name (_S0W, 0x04)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00A9C000, 0x00004000) /* QUP1 SE7 UART */
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x00000263, /* QUP1 SE7 IRQ (GIC_SPI 579 + 32 = 611) */
                }
            })
        }

        /* 6-Speaker AudioReach Secondary TDM + 6x AW88261 Smart Amps */
        Device (AUD0)
        {
            Name (_HID, "CAIH0005")
            Name (_UID, Zero)
            Name (_S0W, 0x04)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
        }

        /* SM8650 USB-C Companion (OPD2404 DWC3 quirks + PM8550B eUSB2 repeater Host recovery) */
        Device (USB1)
        {
            Name (_HID, "CAIH0006")
            Name (_UID, Zero)
            Name (_S0W, 0x03)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }
        }

        /* WCN7850 Bluetooth 5.3 over QUP2 SE6 UART (GIC SPI 461 -> GSIV 0x1ED) */
        Device (BTH0)
        {
            Name (_HID, "CAIH0007")
            Name (_CID, "QCOM85B0")
            Name (_UID, Zero)
            Name (_S0W, 0x03)
            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x00898000, 0x00004000) /* QUP2 SE6 UART */
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive, ,, )
                {
                    0x000001ED, /* QUP2 SE6 IRQ (GIC_SPI 461 + 32 = 493) */
                }
            })
        }

        /* PCIe0 WCN7850 placeholder (disabled: native PCI0 + qcwlanhmt8380 owns WCN7850) */
        Device (WCN0)
        {
            Name (_HID, "QCOM7850")
            Name (_UID, Zero)
            Name (_S0W, 0x03)
            Method (_STA, 0, NotSerialized) { Return (Zero) }
        }

        /* PCIe0 DBI + ATU + ECAM reservation (0x60000000..0x601FFFFF) */
        Device (RES0)
        {
            Name (_HID, EisaId ("PNP0C02"))
            Name (_UID, 0x50)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x60000000, 0x00200000)
            })
        }

        /* SM8650 PCIe0 Root Bridge (Bus 1 -> WCN7850 17CB:1107, SPI 0x95..0x98 -> GSIV 0xB5..0xB8) */
        Device (PCI0)
        {
            Name (_HID, EisaId ("PNP0A08"))
            Name (_CID, EisaId ("PNP0A03"))
            Name (_UID, Zero)
            Name (_SEG, Zero)
            Name (_BBN, One)
            Name (_CCA, One)

            Method (_STA, 0, NotSerialized) { Return (0x0F) }

            Name (_PRT, Package (0x04)
            {
                Package (0x04) { 0x0000FFFF, 0x00, Zero, 0x000000B5 },
                Package (0x04) { 0x0000FFFF, 0x01, Zero, 0x000000B6 },
                Package (0x04) { 0x0000FFFF, 0x02, Zero, 0x000000B7 },
                Package (0x04) { 0x0000FFFF, 0x03, Zero, 0x000000B8 }
            })

            Name (_CRS, ResourceTemplate ()
            {
                WordBusNumber (ResourceProducer, MinFixed, MaxFixed, PosDecode,
                    0x0000,
                    0x0001,
                    0x0001,
                    0x0000,
                    0x0001,
                    ,, )
                DWordMemory (ResourceProducer, PosDecode, MinFixed, MaxFixed, NonCacheable, ReadWrite,
                    0x00000000,
                    0x60300000,
                    0x63FFFFFF,
                    0x00000000,
                    0x03D00000,
                    ,, , AddressRangeMemory, TypeStatic)
            })

            Method (_OSC, 4, NotSerialized)
            {
                CreateDWordField (Arg3, Zero, CDW1)
                If ((Arg0 == ToUUID ("33db4d5b-1ff7-401c-9657-7441c03dd766")))
                {
                    If ((Arg1 != One))
                    {
                        CDW1 |= 0x08
                    }
                    Else
                    {
                        CreateDWordField (Arg3, 0x08, CDW3)
                        If (((CDW3 & 0xFFFFFFFB) != Zero))
                        {
                            CDW3 &= 0x04
                            CDW1 |= 0x10
                        }
                    }
                }
                Else
                {
                    CDW1 |= 0x04
                }
                Return (Arg3)
            }

            Method (_DSM, 4, Serialized)
            {
                If ((Arg0 == ToUUID ("e5c937d0-3553-4d7a-9117-ea4d19c3434d")))
                {
                    If ((Arg2 == Zero)) { Return (Buffer () { 0x21 }) }
                    If ((Arg2 == 0x05)) { Return (One) }
                }
                Return (Buffer () { Zero })
            }
        }

    }
}
