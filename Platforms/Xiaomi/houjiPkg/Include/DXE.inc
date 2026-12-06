  INF MdeModulePkg/Core/Dxe/DxeMain.inf
  INF MdeModulePkg/Universal/PCD/Dxe/Pcd.inf

  INF MdeModulePkg/Universal/ReportStatusCodeRouter/RuntimeDxe/ReportStatusCodeRouterRuntimeDxe.inf
  INF MdeModulePkg/Universal/StatusCodeHandler/RuntimeDxe/StatusCodeHandlerRuntimeDxe.inf
  INF MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
  INF ArmPkg/Drivers/CpuDxe/CpuDxe.inf
  INF ArmPkg/Drivers/ArmGicDxe/ArmGicDxe.inf
  INF EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf
  INF ArmPkg/Drivers/TimerDxe/TimerDxe.inf

  #
  # Architectural protocol producers (were missing after the minimal-firmware
  # experiment, causing "XX Arch Protocol not present!!" and DxeCore ASSERT)
  #
  INF MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf
  INF MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf
  INF MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
  INF MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf
  INF EmbeddedPkg/EmbeddedMonotonicCounter/EmbeddedMonotonicCounter.inf
  INF MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf
  INF EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf
  INF MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf
  INF MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf

  #
  # Display / console (SimpleFbDxe provides GOP on the ABL framebuffer)
  #
  INF SiliciumPkg/Drivers/SimpleFbDxe/SimpleFbDxe.inf
  INF EmbeddedPkg/SimpleTextInOutSerial/SimpleTextInOutSerial.inf
  INF MdeModulePkg/Universal/PrintDxe/PrintDxe.inf
  INF MdeModulePkg/Universal/Console/ConPlatformDxe/ConPlatformDxe.inf
  INF MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
  INF MdeModulePkg/Universal/Console/GraphicsConsoleDxe/GraphicsConsoleDxe.inf

  #
  # Storage / filesystem
  #
  INF MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  INF MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf
  INF FatPkg/EnhancedFatDxe/Fat.inf
  INF MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf

  #
  # BDS (boot manager)
  #
  INF MdeModulePkg/Universal/BdsDxe/BdsDxe.inf

  # UniXNU firmware boot chain: register Boot####, expose the Darwin loader,
  # and include the UniXNU application in the firmware volume.
  INF UniXNUPkg/Driver/UniXNUDxe/UniXNUDxe.inf
  INF houjiPkg/Drivers/HoujiInitrdDxe/HoujiInitrdDxe.inf
  INF UniXNUPkg/Driver/DarwinBoot/DarwinBoot.inf
  INF UniXNUPkg/Application/UniXNU/UniXNU.inf

#
# Qualcomm binary drivers in EXACT stock APRIORI dispatch order (91 entries
# from the stock DXEFV; DxeCore and QcomBds excluded - we use Mu BdsDxe).
# Ordering is critical: producer drivers (Smem/DALSys/HWIO/CmdDb/Rpmh/Npa/
# Clock) must dispatch before consumers (UFSDxe etc).
#
  INF Binaries/houji/QcomPkg/Drivers/EnvDxeEnhanced/EnvDxeEnhanced.inf
  INF Binaries/houji/QcomPkg/Drivers/SmemDxe/SmemDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/DALSys/DALSys.inf
  INF Binaries/houji/QcomPkg/Drivers/HWIODxeDriver/HWIODxeDriver.inf
  INF Binaries/houji/QcomPkg/Drivers/ChipInfo/ChipInfo.inf
  INF Binaries/houji/QcomPkg/Drivers/PlatformInfoDxeDriver/PlatformInfoDxeDriver.inf
  INF Binaries/houji/QcomPkg/Drivers/ProjectInfoDxe/ProjectInfoDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/HALIOMMU/HALIOMMU.inf
  INF Binaries/houji/QcomPkg/Drivers/ULogDxe/ULogDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/IPCCDxe/IPCCDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/Smp2pDxe/Smp2pDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/SSRDxe/SSRDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/CmdDbDxe/CmdDbDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/PwrUtilsDxe/PwrUtilsDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/RpmhDxe/RpmhDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/NpaDxe/NpaDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/VcsDxe/VcsDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/ClockDxe/ClockDxe.inf
  INF houjiPkg/Drivers/HoujiGpuPowerDxe/HoujiGpuPowerDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/ICBDxe/ICBDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/ShmBridgeDxeLA/ShmBridgeDxeLA.inf
  INF Binaries/houji/QcomPkg/Drivers/ScmDxeCompat/ScmDxeCompat.inf
  INF Binaries/houji/QcomPkg/Drivers/DALTLMM/DALTLMM.inf
  INF Binaries/houji/QcomPkg/Drivers/I2C/I2C.inf
  # disabled: SPMI/PmicDxe external abort at 0x0C775008 on houji; INF Binaries/houji/QcomPkg/Drivers/SPMI/SPMI.inf
  # disabled: SPMI/PmicDxe external abort at 0x0C775008 on houji; INF Binaries/houji/QcomPkg/Drivers/PmicDxe/PmicDxe.inf
  # UFS experiment: enable storage protocol after the complete Qualcomm
  # producer chain above. Sdcc remains disabled; houji uses UFS.
  INF Binaries/houji/QcomPkg/Drivers/UFSDxe/UFSDxe.inf
  # PmicDxe disabled: direct SPMI access aborts at 0x0C775008 on houji


  INF Binaries/houji/QcomPkg/Drivers/TzDxeLA/TzDxeLA.inf
  INF Binaries/houji/QcomPkg/Drivers/DDRInfoDxe/DDRInfoDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/ConfigWordsDxe/ConfigWordsDxe.inf
  # FeatureEnablerDxe disabled: Keymaster partition not available

  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/DisplayDxe/DisplayDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/PILProxyDxe/PILProxyDxe.inf
  # PILDxe disabled: no PIL target partition is needed for UniXNU first entry
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/SPSSDxe/SPSSDxe.inf
  # disabled: causes houji interrupt storm before UniXNU menu
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/SPI/SPI.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/HSUART/HSUART.inf
  # disabled: causes houji interrupt storm before UniXNU menu
  # Full Qualcomm USB stack. UsbConfigDxe's start callback needs the
  # QcomUsbConfig peripheral handle installed by UsbDeviceDxe/UsbfnDwc3Dxe;
  # without it host mode never gets configured. UsbInit/UsbMsd complete the
  # peripheral protocols, then XhciPciEmulation switches the core to host mode
  # for XhciDxe -> UsbBus -> MassStorage -> Fat -> USB stick.
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/QcomChargerDxeLA/QcomChargerDxeLA.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/ChargerExDxe/ChargerExDxe.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/UsbPwrCtrlDxe/UsbPwrCtrlDxe.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/UsbConfigDxe/UsbConfigDxe.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/UsbDeviceDxe/UsbDeviceDxe.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/UsbfnDwc3Dxe/UsbfnDwc3Dxe.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/UsbInitDxe/UsbInitDxe.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/UsbMsdDxe/UsbMsdDxe.inf
  # disabled: USB stack; INF houjiPkg/Drivers/HoujiMsdRamDxe/HoujiMsdRamDxe.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/XhciPciEmulation/XhciPciEmulation.inf
  # disabled: USB stack translation fault on houji; INF Binaries/houji/QcomPkg/Drivers/XhciDxe/XhciDxe.inf
  INF Binaries/houji/QcomPkg/Drivers/ButtonsDxe/ButtonsDxe.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/TsensDxe/TsensDxe.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/CPRDxe/CPRDxe.inf
  # disabled: causes houji interrupt storm before UniXNU menu
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/UCDxe/UCDxe.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/RngDxe/RngDxe.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/SecRSADxe/SecRSADxe.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/VerifiedBootDxe/VerifiedBootDxe.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/RscDxe/RscDxe.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/RmVmDxe/RmVmDxe.inf
  # minimal UEFI isolation: INF Binaries/houji/QcomPkg/Drivers/QRKSDxe/QRKSDxe.inf

