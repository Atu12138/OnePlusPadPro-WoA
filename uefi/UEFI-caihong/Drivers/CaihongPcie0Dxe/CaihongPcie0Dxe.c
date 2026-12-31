/** @file
  CaihongPcie0Dxe.c - Qualcomm SM8650 USB-C Host + PCIe0 RC (WCN7850) ECAM Bring-up DXE
  for OnePlus Pad Pro (caihong / OPD2404).

  DXE entry installs CAIHONG_WINDOWS_PREP_PROTOCOL without touching ANY hardware.
  CaihongAutoBoot invokes PrepareForWindows() only after the user selects Windows 11,
  so macOS 27 boots with pristine apps_smmu / PCIe0 / WCN7850 / USB0 state.

  PrepareForWindows() performs the complete Windows 11 preparation:
  0. Routes Windows-only apps_smmu bypass SIDs for USB0 DWC3 (0x0040) and QUP1/QUP2
     DMA (0x00A3, 0x00B6, 0x0423, 0x0436) on a safe idle context bank, preserving
     MDSS/MDP display streams and UFS 0x0060.
  1. Enables PMK8550 GPIO3 32.768 kHz sleep clock + OPD2404 RPMh rails for WCN7850 & USB0
     + SN7 (PCIe0 NoC) + SN2 (USB0 NoC) + xo.lvl.
  2. Brings up OPD2404 USB-C Host (SM8650 TCSR 0x01FF1000, PM8550B eUSB2 repeater PPID 0x7FD,
     SNPS eUSB2 HS PHY @0x088E3000, SM8650 QMP USB3-DP Combo PHY @0x088E8000 using hardware
     GPIO29 usb_phy orientation, DWC3 @0x0A600000 in Host mode) so Windows inbox
     urssynopsys.sys + usbxhci.sys enumerate USB 2.0/3.0 devices cleanly.
  3. Brings up onboard WCN7850 (FastConnect 7800, PCI\VEN_17CB&DEV_1107) on PCIe0 to L0
     (GPIO16 WLAN_EN, GPIO94 PERST#, GPIO95 CLKREQ#, SM8650 GCC_COLLAPSE=0x5214C,
     TCSR_CLKREF=0x01FF1000+0x100, OPD2404 115-entry qcom,phy-sequence @0x01C06000),
     configures 3-slot hardware ECAM iATU + PARF CRC-8 SID hash + Apps SMMU coherent
     identity override (SIDs 0x1401 & 0x1400), and disables ASPM/CLKPM/L1SS on RC & EP
     so Windows 11 ARM64 native pci.sys + official Qualcomm qcwlanhmt8380.sys take over.
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include "../../Include/CaihongWindowsPrep.h"

#define PA_GCC                  0x00100000ULL
#define PA_PCIE0_PARF           0x01C00000ULL
#define PA_PCIE0_PHY            0x01C06000ULL
#define PA_TCSR_CLKREF          0x01FF1000ULL  /* SM8650 TCSR clkref (+0x100 PCIe0, +0x108 USB3, +0x118 USB2) */
#define PA_EUSB2_PHY            0x088E3000ULL
#define PA_QMP_USB3_PHY         0x088E8000ULL
#define PA_USB0_DWC3            0x0A600000ULL
#define PA_USB0_QSCRATCH        0x0A6F8800ULL
#define PA_SPMI_CORE            0x0C400000ULL
#define PA_SPMI_CNFG            0x0C42D000ULL
#define PA_SPMI_OBSRVR          0x0C440000ULL
#define PA_SPMI_CHNLS           0x0C500000ULL
#define PA_TLMM                 0x0F100000ULL
#define PA_SMMU                 0x15000000ULL
#define PA_GICD                 0x17100000ULL
#define PA_GICV2M               0x17110000ULL
#define PA_GIC_ITS              0x17140000ULL
#define PA_APPS_RSC             0x17A20000ULL
#define PA_PCIE0_DBI            0x60000000ULL
#define PA_PCIE0_ELBI           0x60000F20ULL
#define PA_PCIE0_ATU            0x60001000ULL
#define PA_PCIE0_CFG            0x60100000ULL
#define PA_PCIE0_MEM            0x60300000ULL
#define PA_CMD_DB               0x81C60000ULL

/* Verified OPD2404 GPIOs from live.dts */
#define GPIO_WLAN_EN            16U
#define GPIO_USB_PHY_SEL        29U
#define GPIO_PCIE0_PERST        94U
#define GPIO_PCIE0_CLKREQ       95U
#define GPIO_PCIE0_WAKE         96U
#define TLMM_GPIO_STRIDE        0x1000U

/* SM8650 GCC PCIe0 offsets (verified from OPD2404 live.dts & PadWifiPower.inc) */
#define GCC_VOTE_0              0x52000U
#define GCC_VOTE_8              0x52008U
#define GCC_COLLAPSE            0x5214CU  /* SM8650 (differs from SM8550 0x52020) */
#define GCC_PCIE0_BCR           0x6B000U
#define GCC_PCIE0_GDSC          0x6B004U
#define GCC_PCIE0_RCHNG_RCG     0x6B058U
#define GCC_PCIE0_PIPE_MUX      0x6B070U
#define GCC_PCIE0_AUX_RCG       0x6B074U
#define GCC_PCIE0_PHY_GDSC      0x6C000U
#define GCC_PCIE0_PHY_BCR       0x6C01CU
#define GCC_VOTE8_BITS          0x7FU
#define GCC_VOTE0_BITS          ((1U << 12) | (1U << 19) | (1U << 22))

/* PARF 2.7.0 offsets */
#define PARF_SYS_CTRL           0x0000U
#define PARF_PM_CTRL            0x0020U
#define PARF_PHY_CTRL           0x0040U
#define PARF_MHI_CLK_RST        0x0174U
#define PARF_AXI_HALT           0x01A8U
#define PARF_LTSSM              0x01B0U
#define PARF_DBI_BASE           0x0350U
#define PARF_DBI_BASE_HI        0x0354U
#define PARF_SLV_SPACE          0x0358U
#define PARF_SLV_SPACE_HI       0x035CU
#define PARF_DEVICE_TYPE        0x1000U
#define PARF_SID_HASH_BASE      0x2000U
#define PARF_SID_BYPASS         0x2C00U

/* DesignWare DBI offsets */
#define DBI_COMMAND             0x0004U
#define DBI_BUS_NUMBERS         0x0018U
#define DBI_MEM_BASE_LIMIT      0x0020U
#define DBI_LINK_CTRL_STAT      0x0080U
#define DBI_PORT_DEBUG0         0x0728U
#define DBI_PORT_DEBUG1         0x072CU
#define DBI_MISC_CTRL_1         0x08BCU

#define WIFI_PHY_PCS_STATUS1    0x0214U

typedef struct {
  UINT16 Offset;
  UINT8  Value;
  UINT8  DelayMs;
} PCIE_PHY_SEQ;

typedef struct {
  UINT16 Offset;
  UINT8  Mask;
  UINT8  Value;
} EUSB2_MASKED_WRITE;

typedef struct {
  UINT16 Offset;
  UINT8  Value;
} USB_QMP_INIT;

/* Exact 115-entry OPD2404 PCIe0 qcom,phy-sequence from live.dts (pcie@1c00000) */
STATIC CONST PCIE_PHY_SEQ mOpd2404PciePhySeq[] = {
  { 0x0240, 0x03, 0 }, { 0x00C0, 0x01, 0 }, { 0x00CC, 0x62, 0 }, { 0x00D0, 0x02, 0 },
  { 0x0060, 0xF8, 0 }, { 0x0064, 0x01, 0 }, { 0x0000, 0x93, 0 }, { 0x0004, 0x01, 0 },
  { 0x00E0, 0x90, 0 }, { 0x00E4, 0x82, 0 }, { 0x00F4, 0x07, 0 }, { 0x0070, 0x02, 0 },
  { 0x0010, 0x02, 0 }, { 0x0074, 0x16, 0 }, { 0x0014, 0x16, 0 }, { 0x0078, 0x36, 0 },
  { 0x0018, 0x36, 0 }, { 0x0110, 0x08, 0 }, { 0x00BC, 0x0A, 0 }, { 0x0120, 0x42, 0 },
  { 0x0080, 0x04, 0 }, { 0x0084, 0x0D, 0 }, { 0x0020, 0x0A, 0 }, { 0x0024, 0x1A, 0 },
  { 0x0088, 0x41, 0 }, { 0x0028, 0x34, 0 }, { 0x0090, 0xAB, 0 }, { 0x0094, 0xAA, 0 },
  { 0x0098, 0x01, 0 }, { 0x0030, 0x55, 0 }, { 0x0034, 0x55, 0 }, { 0x0038, 0x01, 0 },
  { 0x0140, 0x14, 0 }, { 0x0164, 0x34, 0 }, { 0x003C, 0x01, 0 }, { 0x001C, 0x04, 0 },
  { 0x0174, 0x16, 0 }, { 0x01BC, 0x0F, 0 }, { 0x0170, 0xA0, 0 }, { 0x11A4, 0x38, 0 },
  { 0x10DC, 0x11, 0 }, { 0x1160, 0xBF, 0 }, { 0x1164, 0xBF, 0 }, { 0x1168, 0xB7, 0 },
  { 0x116C, 0xEA, 0 }, { 0x115C, 0x3F, 0 }, { 0x1174, 0x5C, 0 }, { 0x1178, 0x9C, 0 },
  { 0x117C, 0x1A, 0 }, { 0x1180, 0x89, 0 }, { 0x1170, 0xDC, 0 }, { 0x1188, 0x94, 0 },
  { 0x118C, 0x5B, 0 }, { 0x1190, 0x1A, 0 }, { 0x1194, 0x89, 0 }, { 0x10CC, 0x00, 0 },
  { 0x1008, 0x09, 0 }, { 0x1014, 0x05, 0 }, { 0x104C, 0x08, 0 }, { 0x1050, 0x08, 0 },
  { 0x10D8, 0x0F, 0 }, { 0x1118, 0x1C, 0 }, { 0x10F8, 0x07, 0 }, { 0x11F8, 0x08, 0 },
  { 0x1600, 0x00, 0 }, { 0x0E84, 0x15, 0 }, { 0x0E90, 0x3F, 0 }, { 0x0EE4, 0x02, 0 },
  { 0x0E40, 0x09, 0 }, { 0x0E3C, 0x15, 0 }, { 0x19A4, 0x38, 0 }, { 0x18DC, 0x11, 0 },
  { 0x1960, 0xBF, 0 }, { 0x1964, 0xBF, 0 }, { 0x1968, 0xB7, 0 }, { 0x196C, 0xEA, 0 },
  { 0x195C, 0x3F, 0 }, { 0x1974, 0x5C, 0 }, { 0x1978, 0x9C, 0 }, { 0x197C, 0x1A, 0 },
  { 0x1980, 0x89, 0 }, { 0x1970, 0xDC, 0 }, { 0x1988, 0x94, 0 }, { 0x198C, 0x5B, 0 },
  { 0x1990, 0x1A, 0 }, { 0x1994, 0x89, 0 }, { 0x18CC, 0x00, 0 }, { 0x1808, 0x09, 0 },
  { 0x1814, 0x05, 0 }, { 0x184C, 0x08, 0 }, { 0x1850, 0x08, 0 }, { 0x18D8, 0x0F, 0 },
  { 0x1918, 0x1C, 0 }, { 0x18F8, 0x07, 0 }, { 0x19F8, 0x08, 0 }, { 0x1684, 0x15, 0 },
  { 0x1690, 0x3F, 0 }, { 0x16E4, 0x02, 0 }, { 0x1640, 0x09, 0 }, { 0x163C, 0x15, 0 },
  { 0x02DC, 0x05, 0 }, { 0x0388, 0x77, 0 }, { 0x0398, 0x0B, 0 }, { 0x06A4, 0x1E, 0 },
  { 0x06F4, 0x27, 0 }, { 0x03E0, 0x0F, 0 }, { 0x060C, 0x1D, 0 }, { 0x0614, 0x07, 0 },
  { 0x0620, 0xC1, 0 }, { 0x0694, 0x00, 0 }, { 0x03D0, 0x8C, 0 }, { 0x0368, 0x17, 0 },
  { 0x0370, 0x2E, 0 }, { 0x0200, 0x00, 0 }, { 0x0244, 0x03, 0 },
};

/* Exact OPD2404 SNPS eUSB2 HS PHY table (38.4 MHz TCSR_USB2_CLKREF_EN) */
STATIC CONST EUSB2_MASKED_WRITE mOpd2404Eusb2Init[] = {
  { 0x0094, 0x02, 0x02 }, { 0x0050, 0x02, 0x02 }, { 0x0054, 0x09, 0x09 },
  { 0x0130, 0x04, 0x04 }, { 0x0098, 0x40, 0x00 }, { 0x00B8, 0x01, 0x01 },
  { 0x0054, 0x70, 0x40 }, { 0x005C, 0xFF, 0xC8 }, { 0x0060, 0x0F, 0x00 },
  { 0x0060, 0xF0, 0x00 }, { 0x0058, 0xFE, 0x00 }, { 0x0068, 0xFC, 0x20 },
  { 0x0068, 0x03, 0x01 }, { 0x006C, 0x1F, 0x10 }, { 0x0070, 0x07, 0x00 },
  { 0x006C, 0xC0, 0x40 }, { 0x0064, 0x10, 0x10 }, { 0x007C, 0x07, 0x00 },
  { 0x007C, 0x60, 0x40 }, { 0x007C, 0x18, 0x08 }, { 0x0078, 0x38, 0x18 },
  { 0x0078, 0xC0, 0x00 }, { 0x0064, 0x0C, 0x0C }, { 0x003C, 0x01, 0x01 },
  { 0x0054, 0x02, 0x02 }, { 0x0054, 0x04, 0x00 }, { 0x0050, 0x02, 0x00 },
  { 0x0064, 0x08, 0x00 }, { 0x0094, 0x02, 0x00 },
};

/* Exact 165-entry OPD2404 SM8650 QMP USB3-DP Combo PHY init sequence (@0x088E8000) */
STATIC CONST USB_QMP_INIT mOpd2404QmpUsb3Init[] = {
  { 0x1000, 0xC0 }, { 0x1004, 0x01 }, { 0x1010, 0x02 }, { 0x1014, 0x16 },
  { 0x1018, 0x36 }, { 0x101C, 0x04 }, { 0x1020, 0x16 }, { 0x1024, 0x41 },
  { 0x1028, 0x41 }, { 0x102C, 0x00 }, { 0x1030, 0x55 }, { 0x1034, 0x75 },
  { 0x1038, 0x01 }, { 0x103C, 0x01 }, { 0x1048, 0x25 }, { 0x104C, 0x02 },
  { 0x1050, 0x5C }, { 0x1054, 0x0F }, { 0x1058, 0x5C }, { 0x105C, 0x0F },
  { 0x1060, 0xC0 }, { 0x1064, 0x01 }, { 0x1070, 0x02 }, { 0x1074, 0x16 },
  { 0x1078, 0x36 }, { 0x1080, 0x08 }, { 0x1084, 0x1A }, { 0x1088, 0x41 },
  { 0x108C, 0x00 }, { 0x1090, 0x55 }, { 0x1094, 0x75 }, { 0x1098, 0x01 },
  { 0x10A8, 0x25 }, { 0x10AC, 0x02 }, { 0x10BC, 0x0A }, { 0x10C0, 0x01 },
  { 0x10CC, 0x62 }, { 0x10D0, 0x02 }, { 0x10E8, 0x0C }, { 0x1110, 0x1A },
  { 0x1124, 0x14 }, { 0x1140, 0x04 }, { 0x1170, 0x20 }, { 0x1174, 0x16 },
  { 0x11A4, 0xB6 }, { 0x11A8, 0x4B }, { 0x11AC, 0x37 }, { 0x11B4, 0x0C },
  { 0x1234, 0x00 }, { 0x1238, 0x00 }, { 0x123C, 0x1F }, { 0x1240, 0x09 },
  { 0x1284, 0xF5 }, { 0x128C, 0x3F }, { 0x1290, 0x3F }, { 0x1294, 0x5F },
  { 0x12A4, 0x12 }, { 0x12E4, 0x21 }, { 0x1408, 0x0A }, { 0x1414, 0x06 },
  { 0x1430, 0x2F }, { 0x1434, 0x7F }, { 0x143C, 0xFF }, { 0x1440, 0x0F },
  { 0x1444, 0x99 }, { 0x144C, 0x08 }, { 0x1450, 0x08 }, { 0x1454, 0x00 },
  { 0x1458, 0x0A }, { 0x1460, 0xA0 }, { 0x14D4, 0x54 }, { 0x14D8, 0x0F },
  { 0x14DC, 0x13 }, { 0x14EC, 0x0F }, { 0x14F0, 0x4A }, { 0x14F4, 0x0A },
  { 0x14F8, 0x07 }, { 0x14FC, 0x00 }, { 0x1510, 0x47 }, { 0x151C, 0x04 },
  { 0x1524, 0x0E }, { 0x155C, 0x3F }, { 0x1560, 0xBF }, { 0x1564, 0xFF },
  { 0x1568, 0xDF }, { 0x156C, 0xED }, { 0x1570, 0xDC }, { 0x1574, 0x5C },
  { 0x1578, 0x9F }, { 0x157C, 0x1D }, { 0x1580, 0x3D }, { 0x15A0, 0x04 },
  { 0x15A4, 0x38 }, { 0x15A8, 0x0C }, { 0x15B0, 0x10 }, { 0x15E4, 0x14 },
  { 0x15F8, 0x08 }, { 0x1634, 0x00 }, { 0x1638, 0x00 }, { 0x163C, 0x1F },
  { 0x1640, 0x09 }, { 0x1684, 0xF5 }, { 0x168C, 0x3F }, { 0x1690, 0x3F },
  { 0x1694, 0x5F }, { 0x16A4, 0x12 }, { 0x16E4, 0x05 }, { 0x1808, 0x0A },
  { 0x1814, 0x06 }, { 0x1830, 0x2F }, { 0x1834, 0x7F }, { 0x183C, 0xFF },
  { 0x1840, 0x0F }, { 0x1844, 0x99 }, { 0x184C, 0x08 }, { 0x1850, 0x08 },
  { 0x1854, 0x00 }, { 0x1858, 0x0A }, { 0x1860, 0xA0 }, { 0x18D4, 0x54 },
  { 0x18D8, 0x0F }, { 0x18DC, 0x13 }, { 0x18EC, 0x0F }, { 0x18F0, 0x4A },
  { 0x18F4, 0x0A }, { 0x18F8, 0x07 }, { 0x18FC, 0x00 }, { 0x1910, 0x47 },
  { 0x191C, 0x04 }, { 0x1924, 0x0E }, { 0x195C, 0xBF }, { 0x1960, 0xBF },
  { 0x1964, 0xBF }, { 0x1968, 0xDF }, { 0x196C, 0xFD }, { 0x1970, 0xDC },
  { 0x1974, 0x5C }, { 0x1978, 0x9F }, { 0x197C, 0x1D }, { 0x1980, 0x3D },
  { 0x19A0, 0x04 }, { 0x19A4, 0x38 }, { 0x19A8, 0x0C }, { 0x19B0, 0x10 },
  { 0x19E4, 0x14 }, { 0x19F8, 0x08 }, { 0x1CC4, 0xC4 }, { 0x1CC8, 0x89 },
  { 0x1CCC, 0x20 }, { 0x1CD8, 0x13 }, { 0x1CDC, 0x21 }, { 0x1D88, 0x99 },
  { 0x1D90, 0xE7 }, { 0x1D94, 0x03 }, { 0x1DB0, 0x0A }, { 0x1DC0, 0x88 },
  { 0x1DC4, 0x13 }, { 0x1DD0, 0x0C }, { 0x1DDC, 0x4B }, { 0x1DEC, 0x10 },
  { 0x1F00, 0x68 }, { 0x1F18, 0xF8 }, { 0x1F3C, 0x07 }, { 0x1F40, 0x40 },
  { 0x1F44, 0x00 },
};

STATIC UINT8 mCmdDbCopy[0x20000U];

STATIC VOID
StallMs (UINT32 Ms)
{
  gBS->Stall ((UINTN)Ms * 1000U);
}

STATIC VOID
TlmmCfg (UINT32 Pin, UINT32 Func, UINT32 Drv, UINT32 Pull, BOOLEAN Oe)
{
  UINT32 Val = (Pull & 3U) | ((Func & 0xFU) << 2) | ((Drv & 7U) << 6) | (Oe ? (1U << 9) : 0U);
  MmioWrite32 ((UINTN)(PA_TLMM + Pin * TLMM_GPIO_STRIDE), Val);
}

STATIC VOID
TlmmWrite (UINT32 Pin, BOOLEAN High)
{
  UINTN Reg = (UINTN)(PA_TLMM + Pin * TLMM_GPIO_STRIDE + 4U);
  UINT32 Val = MmioRead32 (Reg);
  if (High) { Val |= 2U; } else { Val &= ~2U; }
  MmioWrite32 (Reg, Val);
}

STATIC VOID
MmioRmw32 (UINTN Addr, UINT32 Mask, UINT32 Val)
{
  UINT32 Reg = (MmioRead32 (Addr) & ~Mask) | (Val & Mask);
  MmioWrite32 (Addr, Reg);
  (VOID)MmioRead32 (Addr);
}

STATIC BOOLEAN
SpmiObsRd8 (UINT32 Apid, UINT8 Reg, UINT8 *Out)
{
  UINTN Base = (UINTN)(PA_SPMI_OBSRVR + Apid * 0x20U);
  MmioWrite32 (Base + 0x00U, (1U << 27) | ((UINT32)Reg << 4));
  for (UINT32 i = 0; i < 1000U; i++) {
    UINT32 St = MmioRead32 (Base + 0x08U);
    if (St & 1U) {
      if (St & 0xEU) { return FALSE; }
      *Out = (UINT8)(MmioRead32 (Base + 0x18U) & 0xFFU);
      return TRUE;
    }
    gBS->Stall (2);
  }
  return FALSE;
}

STATIC BOOLEAN
SpmiChnWr8 (UINT32 Apid, UINT8 Reg, UINT8 Val)
{
  UINTN Base = (UINTN)(PA_SPMI_CHNLS + Apid * 0x1000U);
  MmioWrite32 (Base + 0x10U, (UINT32)Val);
  MmioWrite32 (Base + 0x00U, ((UINT32)Reg << 4));
  for (UINT32 i = 0; i < 1000U; i++) {
    UINT32 St = MmioRead32 (Base + 0x08U);
    if (St & 1U) { return (St & 0xEU) == 0U; }
    gBS->Stall (2);
  }
  return FALSE;
}

STATIC INT32
SpmiFindApid (UINT32 Ppid, INT32 *OutOwner)
{
  UINT32 Ver = MmioRead32 ((UINTN)PA_SPMI_CORE);
  UINT32 Apids = MmioRead32 ((UINTN)(PA_SPMI_CORE + 0x04U)) & 0x7FFU;
  INT32 Found = -1, Owner = -1;
  if ((Ver & 0xF0000000U) == 0x70000000U && Apids > 0U && Apids <= 1024U) {
    for (UINT32 i = 0; i < Apids; i++) {
      UINT32 m = MmioRead32 ((UINTN)(PA_SPMI_CORE + 0x2000U + 4U * i));
      if (!m || (((m >> 8) & 0xFFFU) != Ppid)) { continue; }
      INT32 o = (INT32)(MmioRead32 ((UINTN)(PA_SPMI_CNFG + 4U * i)) & 7U);
      if (Found < 0 || o == 0) { Found = (INT32)i; Owner = o; }
    }
  }
  if (OutOwner != NULL) { *OutOwner = Owner; }
  return Found;
}

STATIC UINT16 RdLe16 (CONST UINT8 *p) { return (UINT16)(p[0] | ((UINT16)p[1] << 8)); }
STATIC UINT32 RdLe32 (CONST UINT8 *p) { return (UINT32)RdLe16 (p) | ((UINT32)RdLe16 (p + 2) << 16); }

typedef struct {
  UINT32 Address;
  UINT16 Levels[16];
  UINT32 LevelCount;
} RPMH_RES;

STATIC BOOLEAN
CmdDbFind (CONST UINT8 *Db, UINTN Bytes, CONST CHAR8 *Name, RPMH_RES *Out)
{
  if (Bytes < 144 || RdLe32 (Db + 4) != 0x0c0330dbU) { return FALSE; }
  CHAR8 Id[8];
  ZeroMem (Id, sizeof (Id));
  for (UINTN i = 0; i < 8 && Name[i]; i++) { Id[i] = Name[i]; }
  for (UINTN s = 0; s < 8; s++) {
    CONST UINT8 *Slave = Db + 8 + 16 * s;
    if (!RdLe16 (Slave)) { break; }
    UINTN Heads = 144U + RdLe16 (Slave + 2);
    UINTN Data  = 144U + RdLe16 (Slave + 4);
    UINTN Count = RdLe16 (Slave + 6);
    if (Heads + Count * 24 > Bytes) { return FALSE; }
    for (UINTN e = 0; e < Count; e++) {
      CONST UINT8 *Entry = Db + Heads + 24 * e;
      if (CompareMem (Entry, Id, 8) != 0) { continue; }
      ZeroMem (Out, sizeof (*Out));
      Out->Address = RdLe32 (Entry + 16);
      UINTN Len = RdLe16 (Entry + 20);
      UINTN At  = Data + RdLe16 (Entry + 22);
      if (!Out->Address || At + Len > Bytes) { return FALSE; }
      for (UINTN l = 0; l + 1 < Len && Out->LevelCount < 16; l += 2) {
        UINT16 Lv = RdLe16 (Db + At + l);
        if (Out->LevelCount && !Lv) { break; }
        Out->Levels[Out->LevelCount++] = Lv;
      }
      return TRUE;
    }
  }
  return FALSE;
}

STATIC VOID
RpmhSendOne (UINT32 DrvMajor, UINT32 Addr, UINT32 Val)
{
  UINTN Base = (UINTN)(PA_APPS_RSC + 0x0D00U);
  UINT32 IrqClr = 0x08U;
  UINT32 Wait   = (DrvMajor >= 3U) ? 0x20U : 0x10U;
  UINT32 Ctrl   = (DrvMajor >= 3U) ? 0x24U : 0x14U;
  UINT32 CmdEn  = (DrvMajor >= 3U) ? 0x2CU : 0x1CU;
  UINT32 MsgId  = (DrvMajor >= 3U) ? 0x34U : 0x30U;
  UINT32 CAddr  = (DrvMajor >= 3U) ? 0x38U : 0x34U;
  UINT32 CData  = (DrvMajor >= 3U) ? 0x3CU : 0x38U;

  MmioWrite32 (Base + Ctrl, 0U);
  MmioWrite32 (Base + IrqClr, 1U);
  MmioWrite32 (Base + MsgId, 8U | (1U << 8) | (1U << 16));
  MmioWrite32 (Base + CAddr, Addr);
  MmioWrite32 (Base + CData, Val);
  MmioWrite32 (Base + Wait, 1U);
  MmioWrite32 (Base + CmdEn, 1U);
  MmioWrite32 (Base + Ctrl, 1U << 16);
  MmioWrite32 (Base + Ctrl, (1U << 16) | (1U << 24));
  StallMs (2);
  MmioWrite32 (Base + IrqClr, 1U);
  MmioWrite32 (Base + Ctrl, 0U);
  MmioWrite32 (Base + CmdEn, 0U);
}

STATIC UINT32
RpmhVoteBcm (UINT32 DrvMajor, CONST CHAR8 *Name)
{
  RPMH_RES Bcm;
  if (!CmdDbFind (mCmdDbCopy, sizeof (mCmdDbCopy), Name, &Bcm)) { return 0U; }
  UINT32 Vote = 0x400U;
  UINT64 Unit = (UINT64)Bcm.Levels[0] | ((UINT64)Bcm.Levels[1] << 16);
  if (Bcm.LevelCount >= 3U && Unit && Bcm.Levels[2]) {
    UINT64 Scaled = (2000000ULL * Bcm.Levels[2] + 15ULL) / 16ULL;
    UINT64 X = (Scaled * 1000ULL + Unit - 1ULL) / Unit;
    Vote = (X < 1ULL) ? 1U : ((X > 0x3FFFULL) ? 0x3FFFU : (UINT32)X);
  }
  RpmhSendOne (DrvMajor, Bcm.Address, (1U << 30) | (1U << 29) | (Vote << 14) | Vote);
  return Vote;
}

STATIC VOID
EnableSleepClkAndRails (VOID)
{
  /* 1. PMK8550 GPIO3 32.768 kHz sleep clock (SPMI v7 PPID 0x0BA) */
  INT32 Owner = -1;
  INT32 FoundApid = SpmiFindApid (0x0BAU, &Owner);
  if (FoundApid >= 0 && Owner == 0) {
    SpmiChnWr8 ((UINT32)FoundApid, 0x40U, 0x01U); /* MODE_CTL: OUTPUT */
    SpmiChnWr8 ((UINT32)FoundApid, 0x41U, 0x00U); /* DIG_VIN_CTL: power-source 0 */
    SpmiChnWr8 ((UINT32)FoundApid, 0x42U, 0x05U); /* DIG_PULL_CTL: NO_PULL */
    SpmiChnWr8 ((UINT32)FoundApid, 0x44U, 0x02U); /* DIG_OUT_SRC_CTL: func1 32.768kHz sleep_clk */
    SpmiChnWr8 ((UINT32)FoundApid, 0x45U, 0x03U); /* DIG_OUT_DRV_CTL: high drive */
    SpmiChnWr8 ((UINT32)FoundApid, 0x46U, 0x80U); /* EN_CTL: PERPH_EN = 1 */
    UINT8 r44 = 0, r46 = 0;
    SpmiObsRd8 ((UINT32)FoundApid, 0x44U, &r44);
    SpmiObsRd8 ((UINT32)FoundApid, 0x46U, &r46);
    DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: PMK8550 GPIO3 sleep_clk apid=%d 44=%02x 46=%02x\n",
            FoundApid, r44, r46));
  }

  /* 2. Copy CMD_DB from AOP SRAM (0x81C60000, 128 KiB) */
  for (UINT32 Off = 0; Off < sizeof (mCmdDbCopy); Off += 4U) {
    UINT32 w = MmioRead32 ((UINTN)(PA_CMD_DB + Off));
    mCmdDbCopy[Off + 0] = (UINT8)(w & 0xFFU);
    mCmdDbCopy[Off + 1] = (UINT8)((w >> 8) & 0xFFU);
    mCmdDbCopy[Off + 2] = (UINT8)((w >> 16) & 0xFFU);
    mCmdDbCopy[Off + 3] = (UINT8)((w >> 24) & 0xFFU);
  }
  UINT32 DrvMajor = (MmioRead32 ((UINTN)PA_APPS_RSC) >> 16) & 0xFFU;
  MmioWrite32 ((UINTN)(PA_APPS_RSC + 0x0D00U), 7U);

  /* Exact OPD2404 VRM rails from live.dts (7 WCN7850 rails + 4 USB0 PHY rails) */
  STATIC CONST struct { CONST CHAR8 *Name; UINT32 Mv; } Rails[11] = {
    { "ldob15", 1800U },  /* vdd-wlan-io + eUSB2 1.8V */
    { "ldoc3",  1200U },  /* vdd-wlan-io12 */
    { "smpi4",   940U },  /* vdd-wlan */
    { "smpc2",   976U },  /* vdd-wlan-aon */
    { "smpc3",   916U },  /* vdd-wlan-dig */
    { "smpc6",  1864U },  /* vdd-wlan-rfa1 */
    { "smpc1",  1316U },  /* vdd-wlan-rfa2 */
    { "ldoi1",   880U },  /* USB0/QMP 0.88V */
    { "ldoi3",  1200U },  /* USB0/QMP 1.2V */
    { "ldog3",   912U },  /* eUSB2 0.912V */
    { "ldob5",  3104U },  /* eUSB2 3.1V */
  };
  UINT32 VotedMask = 0U;
  for (UINT32 i = 0; i < ARRAY_SIZE (Rails); i++) {
    RPMH_RES Res;
    if (!CmdDbFind (mCmdDbCopy, sizeof (mCmdDbCopy), Rails[i].Name, &Res)) { continue; }
    RpmhSendOne (DrvMajor, Res.Address + 8U, 7U);
    RpmhSendOne (DrvMajor, Res.Address,      Rails[i].Mv);
    RpmhSendOne (DrvMajor, Res.Address + 4U, 1U);
    VotedMask |= (1U << i);
  }

  /* Vote XO ARC level 3 + SN7 (PCIe0 NoC) + SN2 (USB0 NoC) */
  RPMH_RES Xo;
  BOOLEAN XoOk = FALSE;
  if (CmdDbFind (mCmdDbCopy, sizeof (mCmdDbCopy), "xo.lvl", &Xo)) {
    RpmhSendOne (DrvMajor, Xo.Address, 3U);
    XoOk = TRUE;
  }
  UINT32 Sn7 = RpmhVoteBcm (DrvMajor, "SN7");
  UINT32 Sn2 = RpmhVoteBcm (DrvMajor, "SN2");
  DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: RPMh rails=%03x xo=%u SN7=%x SN2=%x\n",
          VotedMask, XoOk ? 1U : 0U, Sn7, Sn2));
  StallMs (20);
}

STATIC UINT8
PcieCrc8 (UINT16 Bdf)
{
  UINT8 Crc = 0U;
  UINT8 Bytes[2] = { (UINT8)(Bdf >> 8), (UINT8)(Bdf & 0xFFU) };
  for (UINTN i = 0; i < 2U; i++) {
    Crc ^= Bytes[i];
    for (UINTN Bit = 0; Bit < 8U; Bit++) {
      Crc = (Crc & 0x80U) ? (UINT8)((Crc << 1) ^ 7U) : (UINT8)(Crc << 1);
    }
  }
  return Crc;
}

STATIC VOID
SetupPcie0SmmuCoherentIdentity (VOID)
{
  CONST UINTN SmmuBase = (UINTN)PA_SMMU;
  CONST UINT16 Pcie0Streams[2] = { 0x1401U, 0x1400U };
  UINT32 Idr0 = MmioRead32 (SmmuBase + 0x20U);
  UINT32 Idr1 = MmioRead32 (SmmuBase + 0x24U);
  UINT32 SmrCount = Idr0 & 0xFFU;
  UINT32 Banks = Idr1 & 0xFFU;
  UINT32 PageSize = (Idr1 & (1U << 31)) ? 0x10000U : 0x1000U;
  UINT32 Pages = 1U << (((Idr1 >> 28) & 7U) + 1U);

  if (!(Idr0 & (1U << 30)) || SmrCount == 0U || SmrCount > 128U || Banks < 4U || Banks > 128U) {
    DEBUG ((DEBUG_ERROR, "[SMMU] PCIe0 abort: idr0=%08x idr1=%08x\n", Idr0, Idr1));
    return;
  }

  BOOLEAN UsedCb[128];
  ZeroMem (UsedCb, sizeof (UsedCb));
  UINT32 Slots[2] = { 0xFFFFFFFFU, 0xFFFFFFFFU };
  UINT32 FoundSlots = 0U;

  for (UINT32 i = 0; i < SmrCount; i++) {
    UINT32 Smr  = MmioRead32 (SmmuBase + 0x800U + 4U * i);
    UINT32 S2cr = MmioRead32 (SmmuBase + 0xC00U + 4U * i);
    if ((Smr & 0x80000000U) && (((S2cr >> 16) & 3U) == 0U)) {
      UINT32 Cb = S2cr & 0xFFU;
      if (Cb < Banks) { UsedCb[Cb] = TRUE; }
    }
    if ((Smr & 0x80000000U) == 0U && FoundSlots < 2U) {
      Slots[FoundSlots++] = i;
    }
  }

  /* Pick 2 clean inactive CBs (skip CB0 and CB4; prefer ACTLR==3 in pass 0, any in pass 1; never touch ACTLR) */
  UINT32 SelCb[2] = { 0xFFFFFFFFU, 0xFFFFFFFFU };
  UINT32 FoundCbs = 0U;
  for (UINT32 Pass = 0; Pass < 2U && FoundCbs < 2U; Pass++) {
    for (UINT32 cb = 1U; cb < Banks && FoundCbs < 2U; cb++) {
      if (cb == 4U || UsedCb[cb]) { continue; }
      if (FoundCbs == 1U && SelCb[0] == cb) { continue; }
      UINTN CbAddr = SmmuBase + (UINTN)(Pages + cb) * PageSize;
      UINT32 Sctlr = MmioRead32 (CbAddr + 0x00U);
      UINT32 Actlr = MmioRead32 (CbAddr + 0x04U);
      UINT32 Fsr   = MmioRead32 (CbAddr + 0x58U);
      UINT32 Cbar  = MmioRead32 (SmmuBase + PageSize + 4U * cb);
      UINT32 Cba2r = MmioRead32 (SmmuBase + PageSize + 0x800U + 4U * cb);
      if ((Sctlr & 0x61U) == 0U && Fsr == 0U && Cbar == 0U && Cba2r == 0U &&
          (Pass == 1U || Actlr == 3U)) {
        SelCb[FoundCbs++] = cb;
      }
    }
  }

  if (FoundSlots < 2U || FoundCbs < 2U) {
    DEBUG ((DEBUG_ERROR, "[SMMU] PCIe0 abort: slots=%u cbs=%u\n", FoundSlots, FoundCbs));
    return;
  }

  for (UINT32 k = 0; k < 2U; k++) {
    UINT32 Cb   = SelCb[k];
    UINT32 Slot = Slots[k];
    UINT16 Sid  = Pcie0Streams[k];
    UINTN  CbAddr = SmmuBase + (UINTN)(Pages + Cb) * PageSize;

    MmioWrite32 (CbAddr + 0x00U, 0U);
    MmioWrite32 (SmmuBase + PageSize + 0x800U + 4U * Cb, 1U);       /* CBA2R = AArch64 */
    MmioWrite32 (SmmuBase + PageSize + 4U * Cb, 0x0001F300U);       /* CBAR = S1+S2-bypass WB-RWA */
    MmioWrite32 (CbAddr + 0x10U, 0x00000060U);                      /* TCR2 = TBI1|TBI0 */
    MmioWrite32 (CbAddr + 0x20U, 0U);
    MmioWrite32 (CbAddr + 0x24U, 0U);
    MmioWrite32 (CbAddr + 0x28U, 0U);
    MmioWrite32 (CbAddr + 0x2CU, 0U);
    MmioWrite32 (CbAddr + 0x30U, 0x80A000A0U);                      /* TCR = 4K, walks disabled */
    MmioWrite32 (CbAddr + 0x34U, 0U);
    MmioWrite32 (CbAddr + 0x38U, 0U);
    MmioWrite32 (CbAddr + 0x3CU, 0U);
    MmioWrite32 (CbAddr + 0x00U, 0x0A5F00E0U);                      /* SCTLR = coherent M=0 override */
    MemoryFence ();
    MmioWrite32 (SmmuBase + 0xC00U + 4U * Slot, Cb);
    MemoryFence ();
    MmioWrite32 (SmmuBase + 0x800U + 4U * Slot, 0x80000000U | Sid);
    MemoryFence ();
  }

  MmioWrite32 (SmmuBase + 0x70U, 0U);
  for (UINT32 n = 0; n < 100000U; n++) {
    if ((MmioRead32 (SmmuBase + 0x74U) & 1U) == 0U) { break; }
  }
  DEBUG ((DEBUG_ERROR, "[SMMU] PCIe0 OK: 0x1401->CB%u(S%u) 0x1400->CB%u(S%u) GFSR=%08x\n",
          SelCb[0], Slots[0], SelCb[1], Slots[1], MmioRead32 (SmmuBase + 0x48U)));
}

STATIC VOID
CaihongUsb3ColdBootInit (VOID)
{
  UINTN Gcc = (UINTN)PA_GCC;

  /* 1. USB30_PRIM GDSC, RCGs, and branch clocks */
  MmioRmw32 (Gcc + 0x39004U, 1U, 0U); /* USB30_PRIM_GDSC: clear SW_COLLAPSE */
  for (UINT32 t = 0; t < 200U; t++) {
    if (MmioRead32 (Gcc + 0x39004U) & (1U << 31)) { break; }
    gBS->Stall (10);
  }
  MmioRmw32 (Gcc + 0x39030U, 0x71FU, (1U << 8) | 5U); /* MASTER_RCG: GPLL0 / 6 = 200 MHz */
  MmioRmw32 (Gcc + 0x3902CU, 1U, 1U);
  MmioRmw32 (Gcc + 0x39048U, 0x71FU, 0U);             /* MOCK_UTMI_RCG: XO */
  MmioRmw32 (Gcc + 0x39044U, 1U, 1U);
  MmioRmw32 (Gcc + 0x39074U, 0x71FU, 0U);             /* AUX_RCG: XO */
  MmioRmw32 (Gcc + 0x39070U, 1U, 1U);
  for (UINT32 t = 0; t < 200U; t++) {
    if (((MmioRead32 (Gcc + 0x3902CU) | MmioRead32 (Gcc + 0x39044U) | MmioRead32 (Gcc + 0x39070U)) & 1U) == 0U) {
      break;
    }
    gBS->Stall (10);
  }

  STATIC CONST UINT32 UsbCbcr[7] = {
    0x39088U, 0x3908CU, 0x39018U, 0x39024U, 0x39028U, 0x39060U, 0x39064U
  };
  for (UINTN i = 0; i < ARRAY_SIZE (UsbCbcr); i++) {
    MmioRmw32 (Gcc + UsbCbcr[i], 1U, 1U);
  }
  MmioRmw32 (Gcc + 0x50018U, 1U, 0U); /* USB3_PHY_GDSC */
  for (UINT32 t = 0; t < 200U; t++) {
    if ((MmioRead32 (Gcc + 0x39018U) & (1U << 31)) == 0U) { break; }
    gBS->Stall (10);
  }

  /* 2. SM8650 TCSR 38.4 MHz USB2 (+0x118) + USB3 (+0x108) PHY reference clocks */
  MmioRmw32 ((UINTN)(PA_TCSR_CLKREF + 0x118U), 1U, 1U);
  MmioRmw32 ((UINTN)(PA_TCSR_CLKREF + 0x108U), 1U, 1U);
  gBS->Stall (200);

  /* 3. PM8550B eUSB2 Repeater (SPMI v7 PPID 0x7FD) Host-mode tuning (OPD2404 live.dts) */
  UINT8 RptrSts = 0;
  INT32 RptrOwner = -1;
  INT32 RptrApid = SpmiFindApid (0x7FDU, &RptrOwner);
  if (RptrApid >= 0 && RptrOwner == 0) {
    SpmiChnWr8 ((UINT32)RptrApid, 0x46U, 0x80U); /* RPTR_EN */
    SpmiChnWr8 ((UINT32)RptrApid, 0x51U, 0x0DU); /* OPD2404 host tuning */
    SpmiChnWr8 ((UINT32)RptrApid, 0x53U, 0x06U);
    SpmiChnWr8 ((UINT32)RptrApid, 0x54U, 0x04U);
    SpmiChnWr8 ((UINT32)RptrApid, 0x57U, 0x03U);
    SpmiChnWr8 ((UINT32)RptrApid, 0xE8U, 0x40U); /* Host 19.2MHz force enable */
    SpmiChnWr8 ((UINT32)RptrApid, 0xEDU, 0x40U); /* Host 19.2MHz force value */
    gBS->Stall (50);
    SpmiObsRd8 ((UINT32)RptrApid, 0x08U, &RptrSts);
  }

  /* 4. SNPS eUSB2 HS PHY (0x088E3000) */
  MmioRmw32 (Gcc + 0x12000U, 1U, 1U);
  gBS->Stall (20);
  MmioRmw32 (Gcc + 0x12000U, 1U, 0U);
  gBS->Stall (20);
  UINTN Eusb = (UINTN)PA_EUSB2_PHY;
  for (UINTN i = 0; i < ARRAY_SIZE (mOpd2404Eusb2Init); i++) {
    MmioRmw32 (Eusb + mOpd2404Eusb2Init[i].Offset,
               mOpd2404Eusb2Init[i].Mask,
               mOpd2404Eusb2Init[i].Value);
  }
  gBS->Stall (50);

  /* 5. SM8650 QMP USB3-DP Combo PHY (0x088E8000, hardware GPIO29 usb_phy orientation, no PS5169) */
  UINT32 Gpio29Cfg = MmioRead32 ((UINTN)(PA_TLMM + GPIO_USB_PHY_SEL * TLMM_GPIO_STRIDE));
  MmioRmw32 (Gcc + 0x50000U, 1U, 1U);
  MmioRmw32 (Gcc + 0x50008U, 1U, 1U);
  gBS->Stall (20);
  MmioRmw32 (Gcc + 0x50000U, 1U, 0U);
  MmioRmw32 (Gcc + 0x50008U, 1U, 0U);
  gBS->Stall (20);

  MmioRmw32 (Gcc + 0x3906CU, 3U, 0U); /* PIPE_MUX = 0 (PHY pipe clk) */
  MmioRmw32 (Gcc + 0x39068U, 1U, 1U); /* PIPE_CBCR enable */

  UINTN Qmp = (UINTN)PA_QMP_USB3_PHY;
  MmioRmw32 (Qmp + 0x0008U, 1U, 1U);     /* COM_POWER_DOWN_CTRL */
  MmioRmw32 (Qmp + 0x001CU, 0xFU, 0xFU); /* COM_RESET_OVRD */
  MmioWrite32 (Qmp + 0x0010U, 0U);       /* COM_TYPEC: SW_PORTSELECT_MUX=0 -> follow hardware GPIO29 */
  MmioWrite32 (Qmp + 0x0000U, 3U);       /* COM_MODE: USB3_MODE | DP_MODE concurrent combo PHY */
  MmioRmw32 (Qmp + 0x001CU, 0xFU, 0U);
  MmioRmw32 (Qmp + 0x000CU, 3U, 0U);     /* COM_SWI */
  MmioRmw32 (Qmp + 0x0004U, 1U, 0U);     /* COM_SW_RESET */
  MmioRmw32 (Qmp + 0x1C40U, 1U, 1U);     /* USB3_PCS_POWER_DOWN_CONTROL */
  for (UINTN i = 0; i < ARRAY_SIZE (mOpd2404QmpUsb3Init); i++) {
    MmioWrite32 (Qmp + mOpd2404QmpUsb3Init[i].Offset, mOpd2404QmpUsb3Init[i].Value);
  }
  MmioRmw32 (Qmp + 0x1C00U, 1U, 0U);     /* USB3_PCS_SW_RESET */
  MmioRmw32 (Qmp + 0x1C44U, 3U, 3U);     /* USB3_PCS_START_CONTROL */
  BOOLEAN QmpOk = FALSE;
  for (UINT32 t = 0; t < 200U; t++) {
    if ((MmioRead32 (Qmp + 0x1C14U) & (1U << 6)) == 0U) { QmpOk = TRUE; break; }
    gBS->Stall (200);
  }

  /* 6. QSCRATCH + DWC31 Host mode init (no CORESOFTRESET on DWC31 >= 1.90a; GFLADJ=0xA0 for UTMI HS SOF) */
  MmioRmw32 ((UINTN)(PA_USB0_QSCRATCH + 0x08U), (1U << 0) | (1U << 3) | (1U << 8), 0U);
  MmioRmw32 ((UINTN)(PA_USB0_QSCRATCH + 0x10U), (1U << 20) | (1U << 28), 0U); /* Clear HS VBUS SW override */
  MmioRmw32 ((UINTN)(PA_USB0_QSCRATCH + 0x30U), (1U << 24), 0U);              /* Clear SS VBUS SW override */
  UINTN Dwc = (UINTN)PA_USB0_DWC3;
  MmioWrite32 (Dwc + 0xC630U, 0x000000A0U); /* GFLADJ: 30MHz UTMI SDBND_SEL | 0x20, clear REFCLK_LPM_SEL */
  MmioRmw32 (Dwc + 0xC200U, (1U << 6) | (1U << 8), 0U);
  MmioRmw32 (Dwc + 0xC2C0U, (1U << 17) | (1U << 27), 0U);
  MmioRmw32 (Dwc + 0xC11CU, (1U << 17) | (1U << 16), (1U << 17) | (1U << 16));
  MmioRmw32 (Dwc + 0xD024U, (1U << 10), (1U << 10));
  /* PRTCAPDIR = HOST (01 in bits 13:12) + OPD2404 snps,disable-clk-gating (bit 0) */
  MmioRmw32 (Dwc + 0xC110U, (3U << 12) | 1U, (1U << 12) | 1U);
  StallMs (20);

  UINT32 UsbSts = 0xFFFFFFFFU;
  for (UINT32 t = 0; t < 200U; t++) {
    UsbSts = MmioRead32 (Dwc + 0x24U);
    if ((UsbSts & (1U << 11)) == 0U) { break; }
    StallMs (5);
  }
  DEBUG ((DEBUG_ERROR,
          "CaihongUsb3ColdBoot: gdsc=%08x mstr=%08x pipe=%08x rptr=%02x qmp=%u g29=%04x sts=%08x id=%08x\n",
          MmioRead32 (Gcc + 0x39004U), MmioRead32 (Gcc + 0x39018U), MmioRead32 (Gcc + 0x39068U),
          RptrSts, QmpOk ? 1U : 0U, Gpio29Cfg & 0xFFFFU, UsbSts, MmioRead32 (Dwc + 0xC120U)));
}

/**
  Full SM8650 USB-C Host + PCIe0 RC (WCN7850) ECAM hardware bring-up.
  Only ever invoked from CaihongPrepareForWindows() after the user selects
  Windows 11 (never at DXE entry, never on the macOS 27 boot path).
**/
STATIC VOID
CaihongPcie0HardwareBringUp (VOID)
{
  DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: Bringing up SM8650 USB-C Host + PCIe0 RC (WCN7850) ECAM\n"));

  EnableSleepClkAndRails ();
  CaihongUsb3ColdBootInit ();

  /* TLMM: PERST# (GPIO94) LOW, CLKREQ# (GPIO95) fn1, WAKE# (GPIO96) PU, power-cycle WLAN_EN (GPIO16) */
  TlmmWrite (GPIO_PCIE0_PERST, FALSE);
  TlmmCfg   (GPIO_PCIE0_PERST, 0U, 0U, 1U, TRUE);
  TlmmCfg   (GPIO_PCIE0_CLKREQ, 1U, 0U, 3U, FALSE);
  TlmmCfg   (GPIO_PCIE0_WAKE, 0U, 0U, 3U, FALSE);
  TlmmWrite (GPIO_WLAN_EN, FALSE);
  TlmmCfg   (GPIO_WLAN_EN, 0U, 7U, 3U, TRUE);
  StallMs (100);
  TlmmWrite (GPIO_WLAN_EN, TRUE);
  StallMs (80);

  /* SM8650 GCC PCIe0 + PHY GDSCs */
  MmioRmw32 ((UINTN)(PA_GCC + GCC_COLLAPSE), 9U, 0U);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_GDSC), 1U, 0U);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_GDSC), 1U, 0U);
  for (UINT32 i = 0; i < 2000U; i++) {
    if ((MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_GDSC)) & (1U << 31)) &&
        (MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_GDSC)) & (1U << 31))) {
      break;
    }
    gBS->Stall (10);
  }
  UINT32 GdscOk = ((MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_GDSC)) >> 31) & 1U) |
                  (((MmioRead32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_GDSC)) >> 31) & 1U) << 1);
  if (GdscOk != 3U) {
    DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: GDSC fail=%x\n", GdscOk));
    return;
  }

  /* SM8650 GCC RCGs (Aux=XO, Rchng=GPLL0-even/3), Pipe Mux=TCXO(2), Branch Votes, TCSR CLKREF */
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_AUX_RCG + 4U), 0x71FU, 0U);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_AUX_RCG), 1U, 1U);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_RCHNG_RCG + 4U), 0x71FU, 0x605U);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_RCHNG_RCG), 1U, 1U);
  gBS->Stall (500);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_PIPE_MUX), 3U, 2U);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_VOTE_8), GCC_VOTE8_BITS, GCC_VOTE8_BITS);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_VOTE_0), GCC_VOTE0_BITS, GCC_VOTE0_BITS);
  MmioRmw32 ((UINTN)(PA_TCSR_CLKREF + 0x100U), 1U, 1U);
  gBS->Stall (200);

  STATIC CONST UINT32 CoreBranches[4] = { 0x6B020U, 0x6B02CU, 0x6B038U, 0x6B03CU };
  UINT32 ClksOn = 0U;
  for (UINT32 i = 0; i < 4U; i++) {
    for (UINT32 t = 0; t < 1000U; t++) {
      if ((MmioRead32 ((UINTN)(PA_GCC + CoreBranches[i])) & (1U << 31)) == 0U) {
        ClksOn |= (1U << i);
        break;
      }
      gBS->Stall (10);
    }
  }
  if (ClksOn != 0xFU) {
    DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: GCC clocks=%x aborting\n", ClksOn));
    return;
  }

  /* Assert & deassert BCR resets */
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_BCR), 1U, 1U);
  StallMs (1);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_BCR), 1U, 0U);
  StallMs (1);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_BCR), 1U, 1U);
  StallMs (1);
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_PHY_BCR), 1U, 0U);
  StallMs (1);

  /* PARF 2.7.0 init (keep REQ_NOT_ENTR_L1 bit 5 SET so RC never drops into L1/L1SS) */
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + PARF_LTSSM), (1U << 8), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_DEVICE_TYPE), 4U);
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + PARF_PM_CTRL), (1U << 5), (1U << 5));
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + PARF_PHY_CTRL), 1U, 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_DBI_BASE), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_DBI_BASE_HI), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SYS_CTRL), 0x0000365EU);
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + PARF_MHI_CLK_RST), (1U << 4), (1U << 4));
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + 0x022CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + 0x0508U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SLV_SPACE), 0x04000000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SLV_SPACE_HI), 0U);
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + PARF_AXI_HALT), (1U << 31), (1U << 31));

  /* Program exact 115-entry OPD2404 SM8650 QMP PCIe0 PHY sequence (includes POWER_DOWN, SW_RESET, START) */
  for (UINTN i = 0; i < ARRAY_SIZE (mOpd2404PciePhySeq); i++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PHY + mOpd2404PciePhySeq[i].Offset), mOpd2404PciePhySeq[i].Value);
    MemoryFence ();
    if (mOpd2404PciePhySeq[i].DelayMs) {
      StallMs (mOpd2404PciePhySeq[i].DelayMs);
    }
  }

  BOOLEAN PhyReady = FALSE;
  for (UINT32 p = 0; p < 2000U; p++) {
    if ((MmioRead32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_PCS_STATUS1)) & (1U << 6)) == 0U) {
      PhyReady = TRUE;
      break;
    }
    gBS->Stall (10);
  }
  if (!PhyReady) {
    DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: PHY timeout pcs_st1=%08x\n",
            MmioRead32 ((UINTN)(PA_PCIE0_PHY + WIFI_PHY_PCS_STATUS1))));
    return;
  }

  /* Switch PIPE_MUX to PHY pipe clock (0) and wait for pipe clock active */
  MmioRmw32 ((UINTN)(PA_GCC + GCC_PCIE0_PIPE_MUX), 3U, 0U);
  BOOLEAN PipeOk = FALSE;
  for (UINT32 t = 0; t < 1000U; t++) {
    if ((MmioRead32 ((UINTN)(PA_GCC + 0x6B048U)) & (1U << 31)) == 0U) {
      PipeOk = TRUE;
      break;
    }
    gBS->Stall (10);
  }
  UINT32 RootId = MmioRead32 ((UINTN)PA_PCIE0_DBI);
  if (!PipeOk || (RootId & 0xFFFFU) != 0x17CBU) {
    DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: pipe=%u root=%08x aborting\n", PipeOk ? 1U : 0U, RootId));
    return;
  }

  /* Pre-PERST EQ + release PERST# (GPIO 94 HIGH) */
  UINT32 RootLinkCap = MmioRead32 ((UINTN)(PA_PCIE0_DBI + 0x007CU));
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + 0x02C4U), 1U, 0U);
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + 0x02C4U), (1U << 8), (1U << 8));
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x0714U), (1U << 5), (1U << 5));

  StallMs (20);
  TlmmWrite (GPIO_PCIE0_PERST, TRUE);
  StallMs (20);

  /* Gen3/Gen4 EQ presets + 4 KiB Max Read Request */
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x080CU), 0x1F00U, (1U << 8));
  for (UINT32 Gen = 3U; Gen <= (RootLinkCap & 15U) && Gen <= 4U; Gen++) {
    MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x0890U), (3U << 24), ((Gen - 3U) << 24));
    MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x08A8U), 0xFFFF00U, 0U);
    MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x0890U), 1U, 0U);
    MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x08ACU), 0x1FU, 0U);
  }
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), 1U, 1U);
  if ((RootLinkCap & 15U) >= 3U) { MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0154U), 0x55555555U); }
  if ((RootLinkCap & 15U) >= 4U) { MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0188U), 0x55555555U); }
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), 1U, 0U);
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x00A0U), 15U, 1U);
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x0078U), 0x7000U, 0x5000U);

  /* Enable LTSSM and wait for L0 */
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + PARF_LTSSM), (1U << 8), (1U << 8));
  UINT32 LinkMs = 0U, ElbiSt = 0U, Lnk = 0U, Dbg0 = 0U, Dbg1 = 0U;
  for (; LinkMs < 1000U; LinkMs++) {
    ElbiSt = MmioRead32 ((UINTN)(PA_PCIE0_ELBI + 0x08U));
    Lnk    = MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_LINK_CTRL_STAT));
    Dbg0   = MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_PORT_DEBUG0));
    Dbg1   = MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_PORT_DEBUG1));
    if (((Dbg0 & 0x3FU) == 0x11U && (Dbg1 & 0x10U)) ||
        ((ElbiSt & 0x400U) && (Lnk & (1U << 29)))) {
      break;
    }
    StallMs (1);
  }
  DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: LinkMs=%u Elbi=%08x LnkSta=%08x Dbg=%02x/%02x\n",
          LinkMs, ElbiSt, Lnk, Dbg0 & 0x3FU, Dbg1 & 0xFFU));
  if (LinkMs >= 1000U) {
    return;
  }

  /* Post-link DBI tuning + hidden Root Port bridge setup (Bus 0->1..1, MEM 0x60300000..0x63FFFFFF) */
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x070CU), (1U << 15), (1U << 15));
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + 0x0B40U), 20U);
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + DBI_BUS_NUMBERS), 0x00FFFFFFU, 0x00010100U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_MEM_BASE_LIMIT), 0x63F06030U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_COMMAND),
               (MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_COMMAND)) & 0xFFFFU) | 0x0006U);

  /* 3-Slot Outbound iATU at 0x60001000:
   *   Slot 0 (+0x000): CFG0 | CFG_SHIFT  0x60100000..0x60107FFF -> target 0x0 (Bus 1 Dev 0 Fn 0..7)
   *   Slot 1 (+0x200): CFG1 sink         0x60108000..0x601FFFFF -> target 0xFF000000
   *   Slot 2 (+0x400): MEM 1:1           0x60300000..0x63FFFFFF -> target 0x60300000 */
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x004U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x000U), 4U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x008U), 0x60100000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x00CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x010U), 0x60107FFFU);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x014U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x018U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x004U), (1U << 31) | (1U << 28));

  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x204U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x200U), 5U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x208U), 0x60108000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x20CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x210U), 0x601FFFFFU);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x214U), 0xFF000000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x218U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x204U), (1U << 31));

  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x404U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x400U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x408U), 0x60300000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x40CU), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x410U), 0x63FFFFFFU);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x414U), 0x60300000U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x418U), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_ATU + 0x404U), (1U << 31));
  StallMs (1);

  /* Probe endpoint ID only (let Windows pci.sys own BAR0/BME) */
  UINT32 Ep00 = 0xFFFFFFFFU;
  for (UINT32 n = 0; n < 200U; n++) {
    Ep00 = MmioRead32 ((UINTN)PA_PCIE0_CFG);
    if (Ep00 != 0U && Ep00 != 0xFFFFFFFFU) { break; }
    StallMs (1);
  }
  UINT32 EpCmd  = MmioRead32 ((UINTN)(PA_PCIE0_CFG + 0x04U));
  UINT32 Subsys = MmioRead32 ((UINTN)(PA_PCIE0_CFG + 0x2CU));

  /* Hard-disable ASPM (L0s/L1), CLKPM, and L1SS on both RC and EP */
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), 1U, 1U);
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + 0x007CU), (3U << 10) | (1U << 18), 0U);
  MmioWrite32 ((UINTN)(PA_PCIE0_DBI + DBI_LINK_CTRL_STAT),
               (MmioRead32 ((UINTN)(PA_PCIE0_DBI + DBI_LINK_CTRL_STAT)) & 0xFFFFU) & ~0x0103U);
  UINT32 ExtOff = 0x100U;
  for (UINT32 g = 0; g < 32U && ExtOff >= 0x100U && ExtOff < 0x1000U; g++) {
    UINT32 Hdr = MmioRead32 ((UINTN)(PA_PCIE0_DBI + ExtOff));
    if (Hdr == 0U || Hdr == 0xFFFFFFFFU) { break; }
    if ((Hdr & 0xFFFFU) == 0x001EU) {
      MmioRmw32 ((UINTN)(PA_PCIE0_DBI + ExtOff + 0x04U), 0x1FU, 0U);
      MmioRmw32 ((UINTN)(PA_PCIE0_DBI + ExtOff + 0x08U), 0x0FU, 0U);
      break;
    }
    ExtOff = (Hdr >> 20) & 0xFFCU;
  }
  MmioRmw32 ((UINTN)(PA_PCIE0_DBI + DBI_MISC_CTRL_1), 1U, 0U);

  if (Ep00 != 0U && Ep00 != 0xFFFFFFFFU) {
    UINT32 Cap = MmioRead32 ((UINTN)(PA_PCIE0_CFG + 0x34U)) & 0xFCU;
    for (UINT32 g = 0; g < 48U && Cap >= 0x40U && Cap < 0x100U; g++) {
      UINT32 W = MmioRead32 ((UINTN)(PA_PCIE0_CFG + Cap));
      if (W == 0U || W == 0xFFFFFFFFU) { break; }
      if ((W & 0xFFU) == 0x10U) {
        UINT32 Lc = MmioRead32 ((UINTN)(PA_PCIE0_CFG + Cap + 0x10U));
        MmioWrite32 ((UINTN)(PA_PCIE0_CFG + Cap + 0x10U), (Lc & 0xFFFFU) & ~0x0103U);
        break;
      }
      Cap = (W >> 8) & 0xFCU;
    }
    ExtOff = 0x100U;
    for (UINT32 g = 0; g < 32U && ExtOff >= 0x100U && ExtOff < 0x1000U; g++) {
      UINT32 Hdr = MmioRead32 ((UINTN)(PA_PCIE0_CFG + ExtOff));
      if (Hdr == 0U || Hdr == 0xFFFFFFFFU) { break; }
      if ((Hdr & 0xFFFFU) == 0x001EU) {
        MmioRmw32 ((UINTN)(PA_PCIE0_CFG + ExtOff + 0x08U), 0x0FU, 0U);
        break;
      }
      ExtOff = (Hdr >> 20) & 0xFFCU;
    }
  }
  MmioRmw32 ((UINTN)(PA_PCIE0_PARF + PARF_PM_CTRL), (1U << 5), (1U << 5));

  /* PARF CRC-8 SID hash: map BDF 01:00.0 -> relSID 1 (SID 0x1401) */
  UINT32 SidCfg = MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_BYPASS));
  if (!(SidCfg & 1U)) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_BYPASS), SidCfg | 1U);
    MemoryFence ();
  }
  for (UINT32 i = 0; i < 256U; i++) {
    MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_HASH_BASE + 4U * i), 0U);
  }
  UINT8 h1 = PcieCrc8 (0x0100U);
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_HASH_BASE + 4U * h1), 0x01000100U);
  MemoryFence ();
  MmioWrite32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_BYPASS), SidCfg & ~1U);
  MemoryFence ();

  /* Disable GIC-600 ITS (0x17140000) and log GICv2m (0x17110000) hardware ID/TYPER */
  UINT32 ItsCtlr = MmioRead32 ((UINTN)PA_GIC_ITS);
  if (ItsCtlr & 1U) {
    MmioWrite32 ((UINTN)PA_GIC_ITS, ItsCtlr & ~1U);
    for (UINT32 q = 0; q < 1000U; q++) {
      if (MmioRead32 ((UINTN)PA_GIC_ITS) & (1U << 31)) { break; }
      gBS->Stall (10);
    }
  }
  UINT32 GicdIidr  = MmioRead32 ((UINTN)(PA_GICD + 0x0008U));
  UINT32 V2mTyper  = MmioRead32 ((UINTN)(PA_GICV2M + 0x0008U));

  DEBUG ((DEBUG_ERROR,
          "CaihongPcie0Dxe: OK EP=%08x CMD=%08x SUB=%08x h1=%02x sid=%08x gicd=%08x v2m=%08x\n",
          Ep00, EpCmd, Subsys, h1, MmioRead32 ((UINTN)(PA_PCIE0_PARF + PARF_SID_BYPASS)),
          GicdIidr, V2mTyper));

  SetupPcie0SmmuCoherentIdentity ();
  return;
}

/**
  Configure a safe idle apps_smmu context bank (top of bank range) with S1 bypass
  for Windows 11-only streams (USB0 DWC3 0x0040 + QUP1/QUP2 DMA). Existing active
  streams (MDSS/MDP display 0x1C00..0x2C01 and UFS 0x0060) are never modified:
  only free SMR slots are populated and an active context bank is never touched.
  Ported verbatim from CaihongPlatformSecLib.c (formerly executed in SEC).
**/
STATIC VOID
CaihongConfigureSmmuBypassEx (
  CONST UINT16  *Streams,
  UINTN         Count,
  UINT32        BankFromTop,
  UINT32        TargetSctlr
  )
{
  CONST UINTN SmmuBase = (UINTN)PA_SMMU;
  UINT32 Idr0 = MmioRead32 (SmmuBase + 0x20U);
  UINT32 Idr1 = MmioRead32 (SmmuBase + 0x24U);
  UINT32 Idr2 = MmioRead32 (SmmuBase + 0x28U);
  UINT32 SmrCount = Idr0 & 0xFFU;
  UINT32 Banks = Idr1 & 0xFFU;
  UINT32 Pages = 1U << (((Idr1 >> 28) & 7U) + 1U);

  if (!(Idr0 & (1U << 30)) || !(Idr2 & (1U << 12))) { return; }
  if ((Idr1 >> 31) || SmrCount == 0U || Pages > 128U || Banks < (BankFromTop + 2U) || Banks > 128U) { return; }
  if (SmrCount > 128U) { SmrCount = 128U; }

  UINT32 Bank = Banks - 1U - BankFromTop;
  UINTN  CbOff = (UINTN)(Pages + Bank) * 4096U;
  UINT32 Sctlr = MmioRead32 (SmmuBase + CbOff);
  if (Sctlr & 1U) { return; } /* Never disturb an active context bank */

  MmioWrite32 (SmmuBase + CbOff, TargetSctlr & ~1U);
  MmioWrite32 (SmmuBase + 0x1800U + 4U * Bank, 1U);       /* CBA2R.VA64 = 1 */
  MmioWrite32 (SmmuBase + 0x1000U + 4U * Bank, 0x10000U); /* CBAR.TYPE = S1_TRANS_S2_BYPASS */
  MemoryFence ();

  if ((MmioRead32 (SmmuBase + CbOff) & 1U) != 0U ||
      MmioRead32 (SmmuBase + 0x1800U + 4U * Bank) != 1U ||
      MmioRead32 (SmmuBase + 0x1000U + 4U * Bank) != 0x10000U) {
    return;
  }

  for (UINTN K = 0; K < Count; K++) {
    UINT16 Sid = Streams[K];
    UINT32 FreeSlot = 0xFFFFFFFFU;
    BOOLEAN Matched = FALSE;
    for (UINT32 I = 0; I < SmrCount; I++) {
      UINT32 Smr = MmioRead32 (SmmuBase + 0x800U + 4U * I);
      if (!(Smr & 0x80000000U)) {
        if (FreeSlot == 0xFFFFFFFFU) { FreeSlot = I; }
        continue;
      }
      UINT32 Mask = (Smr >> 16) & 0x7FFFU;
      if (((Smr ^ Sid) & 0xFFFFU & ~Mask) == 0U) {
        Matched = TRUE;
        break;
      }
    }
    if (!Matched && FreeSlot != 0xFFFFFFFFU) {
      MmioWrite32 (SmmuBase + 0xC00U + 4U * FreeSlot, Bank);
      MemoryFence ();
      MmioWrite32 (SmmuBase + 0x800U + 4U * FreeSlot, 0x80000000U | Sid);
      MemoryFence ();
    }
  }

  DEBUG ((DEBUG_ERROR, "[SMMU] WindowsPrep bypass bank=CB%u streams=%u smr=%u\n",
          Bank, (UINT32)Count, SmrCount));
}

STATIC BOOLEAN mPrepared = FALSE;

/**
  Deferred Windows 11 hardware preparation (CAIHONG_WINDOWS_PREP_PROTOCOL).
  Invoked by CaihongAutoBoot only after the user chooses Windows 11 / WinPE.
  1. Routes the apps_smmu USB0/QUP bypass SIDs that used to be set in SEC.
  2. Runs the complete USB-C Host + PCIe0/WCN7850 bring-up formerly done at DXE entry.
**/
STATIC
EFI_STATUS
EFIAPI
CaihongPrepareForWindows (
  IN CAIHONG_WINDOWS_PREP_PROTOCOL  *This
  )
{
  STATIC CONST UINT16 BypassStreams[] = {
    0x0040,                                                  /* USB0 DWC3 */
    0x00A3, 0x00B6, 0x0423, 0x0436                           /* QUP1 & QUP2 DMA */
  };

  (VOID)This;

  if (mPrepared) {
    DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: WindowsPrep already executed, skipping\n"));
    return EFI_SUCCESS;
  }
  mPrepared = TRUE;

  DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: Deferred WindowsPrep start\n"));

  /* 1. apps_smmu USB0/QUP bypass (safe idle bank; MDSS/UFS preserved) */
  CaihongConfigureSmmuBypassEx (BypassStreams, ARRAY_SIZE (BypassStreams), 0U, 0U);

  /* 2. Full USB-C Host + PCIe0 RC / WCN7850 ECAM bring-up */
  CaihongPcie0HardwareBringUp ();

  DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: Deferred WindowsPrep complete\n"));
  return EFI_SUCCESS;
}

STATIC CAIHONG_WINDOWS_PREP_PROTOCOL mWindowsPrepProtocol = {
  CAIHONG_WINDOWS_PREP_REVISION,
  CaihongPrepareForWindows
};

/**
  DXE entry: installs CAIHONG_WINDOWS_PREP_PROTOCOL only. No hardware registers,
  PMIC/RPMh, USB0, PCIe0, apps_smmu or GIC-ITS are touched here, so a macOS 27
  boot sees pristine apps_smmu / PCIe0 / WCN7850 / USB0 state.
**/
EFI_STATUS
EFIAPI
CaihongPcie0DxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_GUID   PrepGuid = CAIHONG_WINDOWS_PREP_PROTOCOL_GUID;
  EFI_STATUS Status;

  (VOID)SystemTable;

  Status = gBS->InstallProtocolInterface (
                  &ImageHandle,
                  &PrepGuid,
                  EFI_NATIVE_INTERFACE,
                  &mWindowsPrepProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "CaihongPcie0Dxe: install WindowsPrep protocol failed: %r\n", Status));
    return Status;
  }

  DEBUG ((DEBUG_ERROR,
          "CaihongPcie0Dxe: WindowsPrep protocol installed (rev=%08x); hardware untouched until Windows is chosen\n",
          CAIHONG_WINDOWS_PREP_REVISION));
  return EFI_SUCCESS;
}
