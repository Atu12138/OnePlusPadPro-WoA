##
# Windows 11 ARM64 Mu-Silicium Platform DSC for OnePlus Pad Pro (caihong / OPD2404, SM8650).
# SPDX-License-Identifier: BSD-2-Clause-Patent
##

[Defines]
  PLATFORM_NAME                  = caihong
  PLATFORM_GUID                  = 3E5A7C91-8B2D-4F46-9A15-C7D0E62F4B83
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/caihongPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = caihongPkg/caihong.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0

  # 2 = SM8650-AB (Snapdragon 8 Gen 3 @ 3.30 GHz)
  SOC_TYPE                       = 2

!include LanaiPkg/LanaiPkg.dsc.inc

[PcdsFixedAtBuild]
  # DDR Memory
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  # UEFI Stack (verified on OPD2404)
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  # SMBIOS
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVendor|L"OnePlus"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"OnePlus"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"OnePlus Pad Pro"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"OnePlus Pad Pro"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"OPD2404"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"OPD2404"

  # Simple Frame Buffer (CSOT NT36532 Dual-DSI DSC 3000x2120x32)
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|3000
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2120
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  # Platform PEI (Windows Platform)
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"WP"

[LibraryClasses]
  FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf
  UefiScsiLib|MdePkg/Library/UefiScsiLib/UefiScsiLib.inf
  PlatformSecLib|caihongPkg/Library/CaihongPlatformSecLib/CaihongPlatformSecLib.inf
  MemoryMapLib|caihongPkg/Library/MemoryMapLib/MemoryMapLib.inf
  ConfigurationMapLib|caihongPkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf

[Components]
  # Open-Source SM8650 UFS + SCSI Storage Stack & USB-C/PCIe0 Bring-up
  caihongPkg/Drivers/CaihongUfsHcDxe/CaihongUfsHcDxe.inf
  caihongPkg/Drivers/CaihongPcie0Dxe/CaihongPcie0Dxe.inf
  caihongPkg/Drivers/CaihongBootGuardDxe/CaihongBootGuardDxe.inf
  # macOS 27 support: open-source FULL_ADSP/display prep + direct UniXNU DarwinBoot loader
  caihongPkg/Drivers/CaihongMacOsPrepDxe/CaihongMacOsPrepDxe.inf
  DarwinBootPkg/Driver/DarwinBoot.inf
  MdeModulePkg/Bus/Ufs/UfsPassThruDxe/UfsPassThruDxe.inf
  MdeModulePkg/Bus/Scsi/ScsiBusDxe/ScsiBusDxe.inf
  MdeModulePkg/Bus/Scsi/ScsiDiskDxe/ScsiDiskDxe.inf

  # ACPI
  MdeModulePkg/Universal/Acpi/AcpiTableDxe/AcpiTableDxe.inf
  MdeModulePkg/Universal/Acpi/AcpiPlatformDxe/AcpiPlatformDxe.inf
