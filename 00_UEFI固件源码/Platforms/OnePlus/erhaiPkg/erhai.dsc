##
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

[Defines]
  PLATFORM_NAME                  = erhai
  PLATFORM_GUID                  = 7C4E1F52-3B8D-4A61-9E27-5D0C8B41A6E3
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/erhaiPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = erhaiPkg/erhai.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0

  SOC_TYPE                       = 0

!include PakalaPkg/PakalaPkg.dsc.inc

[PcdsFixedAtBuild]
  gQcomPkgTokenSpaceGuid.PcdMassStorageFile|{ 0x35, 0x1F, 0xC9, 0x72, 0x94, 0x18, 0x2C, 0x4E, 0x84, 0x76, 0x66, 0xC7, 0x27, 0x51, 0x48, 0xD5 }

  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000

  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xA760D000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"OnePlus"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Pad 2 Pro"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"erhai"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"OPD2413"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"24926"
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVendor|L"Cc"
  gEfiMdeModulePkgTokenSpaceGuid.PcdAcpiDefaultCreatorId|0x20204343

  # erhai panel: CSOT XN242_P_D_A0024_dsc_vid (3392x2400 32bpp)
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|3392
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2400
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

  gQcomPkgTokenSpaceGuid.PcdPlatformType|"LA"

!if $(TARGET) == DEBUG
  gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask|0x0E
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x8007EE0F
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferDelay|0
!endif


[LibraryClasses]
  MemoryMapLib|erhaiPkg/Library/MemoryMapLib/MemoryMapLib.inf
  ConfigurationMapLib|erhaiPkg/Library/ConfigurationMapLib/ConfigurationMapLib.inf
  DeviceBootManagerLib|erhaiPkg/Library/DeviceBootManagerLib/DeviceBootManagerLib.inf
  PlatformBootOptionsLib|erhaiPkg/Library/PlatformBootOptionsLib/PlatformBootOptionsLib.inf
  WindowsKernelPatchLib|erhaiPkg/Library/WindowsKernelPatchLib/WindowsKernelPatchLib.inf
  ResetSystemLib|erhaiPkg/Library/ResetSystemLib/ResetSystemLib.inf
  HwResetSystemLib|erhaiPkg/Library/ResetSystemLib/ResetSystemLib.inf

[Components]
  ArmPkg/Drivers/CpuDxe/CpuDxe.inf {
    <LibraryClasses>
      CpuExceptionHandlerLib|erhaiPkg/Library/CpuExceptionHandlerLib/CpuExceptionHandlerLib.inf
  }
  ArmPkg/Drivers/ArmGicDxe/ArmGicDxe.inf {
    <BuildOptions>
      *_CLANGPDB_AARCH64_CC_FLAGS = -DERHAI_GIC_MASK_UNHANDLED
  }
  erhaiPkg/Applications/MassStorage/MassStorage.inf
  erhaiPkg/Applications/InternalStorageMenu/InternalStorageMenu.inf
  erhaiPkg/Applications/LinuxBoot/LinuxBoot.inf
  erhaiPkg/Applications/WindowsBoot/WindowsBoot.inf
  erhaiPkg/AcpiTables/AcpiTables.inf
  Binaries/erhai/External/NtfsDxe/NtfsDxe.inf
