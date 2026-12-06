##
#
#  houji (Xiaomi 14, SM8650/pineapple) Platform DSC
#  模板: OnePlus giuliaPkg (同 SoC), 内存布局按 houji live DTB 重写
#  详见: uefi-houji/analysis/houji-memory-map.txt
#
#  SPDX-License-Identifier: BSD-2-Clause-Patent
#
##

################################################################################
#
# Defines Section - statements that will be processed to create a Makefile.
#
################################################################################
[Defines]
  PLATFORM_NAME                  = houji
  PLATFORM_GUID                  = e5f66113-c0a0-4785-8568-a1e09cf0e033
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/houjiPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = houjiPkg/houji.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0

  #
  # 0 = SM8650-AA
  # 1 = SM8650-Q-AA
  # 2 = SM8650-AB
  # 3 = SM8650-Q-AB
  # 4 = SM8650-AC
  # houji: vb_dtb_0 = msm-id 0x22d 0x20000 (SM8650 v2), 与 giulia 同为 -AB
  #
  SOC_TYPE                       = 2

!include LanaiPkg/LanaiPkg.dsc.inc

[PcdsFixedAtBuild]
  #
  # DDR Memory
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  #
  # UEFI Stack
  # houji UEFI 工作区平移至 0xA2C00000 段 (避开 ramoops@0xA7000000),
  # UEFI_Stack = 0xA320D000 (0x40000)
  #
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA320D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  #
  # SMBIOS
  #
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Xiaomi"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"houji"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Xiaomi 14"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"23127PN0CC"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"houji"

  #
  # Simple Frame Buffer
  # 预点亮 splash 帧缓冲 (ABL 交接): 0xFC400000, 1200x2670
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2670
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  #
  # Platform PEI
  #
  gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"

[LibraryClasses]
  #
  # Memory Libraries
  #
  MemoryMapLib|houjiPkg/Library/MemoryMapLib/MemoryMapLib.inf
  UniXNULib|UniXNUPkg/Library/UniXNULib/UniXNULib.inf

  #
  # QCOM Libraries
  #
  ConfigurationMapLib|houjiPkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf

[Components]
  #
  # ACPI Tables
  #
  #houji/AcpiTables.inf

  #
  # houji bring-up diagnostics
  #
  houjiPkg/PaintDxe/PaintDxe.inf
  houjiPkg/PaintDxe2/PaintDxe2.inf
  UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf
  houjiPkg/Drivers/HoujiInitrdDxe/HoujiInitrdDxe.inf
  houjiPkg/Drivers/HoujiGpuPowerDxe/HoujiGpuPowerDxe.inf
  houjiPkg/Drivers/HoujiMsdRamDxe/HoujiMsdRamDxe.inf
  UniXNUPkg/Driver/DarwinBoot/DarwinBoot.inf
  UniXNUPkg/Application/UniXNU/UniXNU.inf

  houjiPkg/Test/HoujiPayloadCheck/HoujiPayloadCheck.inf
