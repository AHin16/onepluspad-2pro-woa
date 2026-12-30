#include <Uefi.h>
#include <PiPei.h>
#include <Guid/Fdt.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MsBootPolicyLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/WindowsKernelPatchLib.h>
#include <Protocol/EFIUsbMsd.h>
#include <Protocol/EFIClock.h>
#include <Protocol/AcpiTable.h>
#include <Protocol/AcpiSystemDescriptionTable.h>
#include <Protocol/BlockIo.h>
#include <Protocol/UsbFunctionIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/GraphicsOutput.h>
#include <LinuxPayload.h>
#include "Pcie0.h"
#include "CcBanner.h"

VOID ErhaiUpdateCpuSmbios (EFI_HANDLE ImageHandle);
EFI_STATUS ErhaiStartAdspFromModem (IN EFI_HANDLE *FileSystems, IN UINTN FileSystemCount);
VOID ErhaiStartCdspAndGpuZap (IN EFI_HANDLE *FileSystems, IN UINTN FileSystemCount);

STATIC EFI_GUID mQcomSpmiGuid = { 0xfa5f306b, 0xf47d, 0x4ac4, { 0xa4, 0x7d, 0x88, 0x2f, 0x82, 0x04, 0xec, 0x30 } };
typedef struct {
  UINT64 Revision;
  INT32 (EFIAPI *Read)(VOID *This, UINT32 Bus, UINT32 Sid, UINT32 Prio, UINT32 Addr, UINT8 *Data, UINT32 Len, UINT32 *Got);
  INT32 (EFIAPI *Write)(VOID *This, UINT32 Bus, UINT32 Sid, UINT32 Prio, UINT32 Addr, CONST UINT8 *Data, UINT32 Len);
} ERHAI_SPMI_PROTOCOL;

STATIC EFI_GUID mUsbPwrCtrlGuid = { 0xe07df17e, 0xe79e, 0x4150, { 0x93, 0x78, 0x50, 0x62, 0x3a, 0x14, 0x99, 0x4a } };
typedef EFI_STATUS (EFIAPI *USB_PWR_GET)(UINT8 Port, VOID *Out);
typedef EFI_STATUS (EFIAPI *USB_PWR_SET)(UINT8 Port, BOOLEAN On);
typedef struct {
  UINT64 Revision;
  VOID *Init;
  USB_PWR_GET GetVbusDetect, GetVbusSourceOk, GetPortType, GetUsbId, GetTypeC, GetPd;
  VOID *SetSnkMax, *SetSrcMax;
  USB_PWR_SET SetVbusEn, SetVconnEn;
} ERHAI_USBPWR_PROTOCOL;

STATIC VOID
ConfigureEusb2RepeaterHost (VOID)
{
  ERHAI_SPMI_PROTOCOL *Spmi = NULL;
  UINT8 Val, Status = 0, En5 = 0, Val5 = 0;
  UINT32 Got = 0;
  STATIC CONST UINT8 TuneRegs[4] = { 0x51, 0x53, 0x54, 0x57 };
  STATIC CONST UINT8 TuneVals[4] = { 0x0b, 0x07, 0x04, 0x03 };
  UINTN i;

  if (EFI_ERROR (gBS->LocateProtocol (&mQcomSpmiGuid, NULL, (VOID **)&Spmi)) || Spmi == NULL) {
    return;
  }

  /* PMIH0108 (SID 7) eUSB2 repeater @ 0xFD00: enable + erhai board tuning + Host 19.2MHz clock */
  Val = 0x80;
  Spmi->Write (Spmi, 0, 7, 0, 0xFD46, &Val, 1);
  for (i = 0; i < 4; i++) {
    Val = TuneVals[i];
    Spmi->Write (Spmi, 0, 7, 0, 0xFD00 + TuneRegs[i], &Val, 1);
  }
  Val = 0x40;
  Spmi->Write (Spmi, 0, 7, 0, 0xFDE8, &Val, 1); /* EUSB2_FORCE_EN_5: F_CLK_19P2M_EN */
  Spmi->Write (Spmi, 0, 7, 0, 0xFDED, &Val, 1); /* EUSB2_FORCE_VAL_5: V_CLK_19P2M_EN */

  Spmi->Read (Spmi, 0, 7, 0, 0xFD08, &Status, 1, &Got);
  Spmi->Read (Spmi, 0, 7, 0, 0xFDE8, &En5, 1, &Got);
  Spmi->Read (Spmi, 0, 7, 0, 0xFDED, &Val5, 1, &Got);
  (VOID)Status;
  (VOID)En5;
  (VOID)Val5;
}

STATIC VOID
EnableUsbHostForWindows (VOID)
{
  EFI_USBFN_IO_PROTOCOL *Usb = NULL;
  EFI_CLOCK_PROTOCOL *Clock = NULL;
  ERHAI_USBPWR_PROTOCOL *Pwr = NULL;
  UINTN B = 0x0A600000;
  UINTN Phy = 0x088E3000;
  UINTN Op, i, Id;
  STATIC CONST CHAR8 *ClkNames[] = {
    "gcc_usb30_prim_master_clk", "gcc_usb30_prim_mock_utmi_clk", "gcc_usb30_prim_sleep_clk",
    "gcc_aggre_usb3_prim_axi_clk", "gcc_cfg_noc_usb3_prim_axi_clk",
    "gcc_usb3_prim_phy_aux_clk", "gcc_usb3_prim_phy_com_aux_clk", "gcc_usb3_prim_phy_pipe_clk"
  };

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiUsbfnIoProtocolGuid, NULL, (VOID **)&Usb)) && Usb != NULL) {
    Usb->StopController (Usb);
  }

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiClockProtocolGuid, NULL, (VOID **)&Clock)) && Clock != NULL) {
    Id = 0;
    if (!EFI_ERROR (Clock->GetClockPowerDomainID (Clock, "gcc_usb30_prim_gdsc", &Id))) {
      Clock->EnableClockPowerDomain (Clock, Id);
    }
    for (i = 0; i < ARRAY_SIZE (ClkNames); i++) {
      Id = 0;
      if (!EFI_ERROR (Clock->GetClockID (Clock, ClkNames[i], &Id))) {
        Clock->EnableClock (Clock, Id);
      }
    }
  }

  /* 1. Put PMIH0108 eUSB2 repeater into Host mode (19.2MHz ref clock forced on) */
  ConfigureEusb2RepeaterHost ();

  /* 2. Soft-reset and re-initialize M31 eUSB2 PHY @ 0x088E3000 */
  MmioAnd32 (B + 0xC704, (UINT32)~BIT31);
  gBS->Stall (20000);
  MmioOr32 (B + 0xC110, BIT11); /* GCTL CoreSoftReset */
  MmioOr32 (B + 0xC200, BIT31); /* GUSB2PHYCFG PHYSoftRst */
  if (Clock != NULL) {
    Id = 0;
    if (!EFI_ERROR (Clock->GetClockID (Clock, "gcc_qusb2phy_prim_bcr", &Id))) {
      Clock->ResetClock (Clock, Id, EFI_CLOCK_RESET_ASSERT);
      gBS->Stall (100);
      Clock->ResetClock (Clock, Id, EFI_CLOCK_RESET_DEASSERT);
      gBS->Stall (100);
    }
  }
  MmioWrite32 (Phy + 0x94, 0x02); MemoryFence ();
  MmioWrite32 (Phy + 0x50, 0x02); MemoryFence (); gBS->Stall (10);
  MmioWrite32 (Phy + 0x154, 0x01); MemoryFence ();
  MmioWrite32 (Phy + 0xB8, 0x01); MemoryFence ();
  MmioWrite32 (Phy + 0x54, 0x69); MemoryFence ();
  MmioWrite32 (Phy + 0x16C, 0x00); MemoryFence ();
  MmioWrite32 (Phy + 0x17C, 0x07); MemoryFence ();
  MmioWrite32 (Phy + 0x168, 0x00); MemoryFence ();
  MmioWrite32 (Phy + 0x15C, 0x00); MemoryFence ();
  MmioWrite32 (Phy + 0x64, 0x0F); MemoryFence ();
  MmioWrite32 (Phy + 0x3C, 0x01); MemoryFence ();
  MmioWrite32 (Phy + 0x54, 0x6B); MemoryFence ();
  MmioWrite32 (Phy + 0x50, 0x00); MemoryFence ();
  MmioWrite32 (Phy + 0x64, 0x07); MemoryFence ();
  MmioWrite32 (Phy + 0x94, 0x00); MemoryFence (); gBS->Stall (20);
  gBS->Stall (50000);
  MmioAnd32 (B + 0xC200, (UINT32)~BIT31);
  gBS->Stall (50000);
  MmioAnd32 (B + 0xC110, (UINT32)~BIT11);
  gBS->Stall (50000);

  /* 3. Program DWC3 Host registers (matches SM8750 PianoUsbHost / dwc3-qcom) */
  MmioAnd32 (B + 0xF8810, (UINT32)~(BIT20 | BIT28));
  MmioAnd32 (B + 0xF8830, (UINT32)~BIT24);
  MmioAnd32 (B + 0xC200, (UINT32)~(BIT6 | BIT8));
  MmioAnd32 (B + 0xC2C0, (UINT32)~BIT17);
  MmioOr32 (B + 0xC104, 0x1E00);
  MmioOr32 (B + 0xC10C, 0x04630000);
  MmioOr32 (B + 0xC11C, 0x600000);
  MmioOr32 (B + 0xC60C, BIT16);
  MmioOr32 (B + 0xC12C, BIT14);
  MmioWrite32 (B + 0xC110, (MmioRead32 (B + 0xC110) & ~(3U << 12)) | (1U << 12) | BIT2 | BIT0);
  MemoryFence ();
  gBS->Stall (100000);

  /* 4. Try enabling 5V VBUS if no external VBUS (charger/PC) is present */
  if (!EFI_ERROR (gBS->LocateProtocol (&mUsbPwrCtrlGuid, NULL, (VOID **)&Pwr)) &&
      Pwr != NULL && Pwr->Revision == 0x10003) {
    UINT32 VbusDet[4] = {0};
    if (!EFI_ERROR (Pwr->GetVbusDetect (0, VbusDet)) && (VbusDet[0] & 0xFF) == 0) {
      Pwr->SetVbusEn (0, TRUE);
    }
  }

  /* 5. Reset and start xHCI root ports */
  Op = MmioRead32 (B) & 0xFF;
  if (Op >= 0x20 && Op < 0x100) {
    MmioWrite32 (B + Op, MmioRead32 (B + Op) | BIT1);
    for (i = 0; i < 500 && (MmioRead32 (B + Op) & BIT1); i++) {
      gBS->Stall (1000);
    }
    MmioWrite32 (B + Op, MmioRead32 (B + Op) | BIT0);
    gBS->Stall (20000);
    MmioWrite32 (B + Op + 0x400, BIT9);
    MmioWrite32 (B + Op + 0x410, BIT9);
  }
}

STATIC VOID
EnableWcnSleepClk (VOID)
{
  ERHAI_SPMI_PROTOCOL *Spmi = NULL;
  UINT8 Type = 0;
  UINT32 Got = 0;
  STATIC CONST UINT8 Reg[6] = { 0x40, 0x41, 0x42, 0x44, 0x45, 0x46 };
  STATIC CONST UINT8 Val[6] = { 0x01, 0x00, 0x05, 0x02, 0x03, 0x80 };
  if (EFI_ERROR (gBS->LocateProtocol (&mQcomSpmiGuid, NULL, (VOID **)&Spmi)) || Spmi == NULL) return;
  Spmi->Read (Spmi, 0, 0, 0, 0xBA04, &Type, 1, &Got);
  if (Type != 0x10) return;
  for (UINTN i = 0; i < 6; i++) {
    UINT8 V = Val[i];
    Spmi->Write (Spmi, 0, 0, 0, 0xBA00 + Reg[i], &V, 1);
  }
}

STATIC VOID __attribute__((unused))
ConfigurePcie0SmmuAndAcpi (VOID)
{
  EFI_ACPI_SDT_PROTOCOL   *Sdt = NULL;
  EFI_ACPI_TABLE_PROTOCOL *Acpi = NULL;
  EFI_ACPI_SDT_HEADER     *Table;
  EFI_ACPI_TABLE_VERSION  Version;
  UINTN Key, NewKey = 0, i;

  /* 1. PARF BDF->SID (bus 1 dev 0 -> SID 0x1400/0x1401) + share UFS identity CB0 in Apps SMMU */
  MmioWrite32 (0x01C02C00, 0);
  MmioWrite32 (0x01C02054, 0x01000100);
  {
    UINTN Smmu = 0x15000000;
    UINT32 NumSmr = MmioRead32 (Smmu + 0x20) & 0xFF;
    UINT32 UfsS2cr = 0, FreeSlot = 0xFFFFFFFF;
    BOOLEAN Found = FALSE;
    if (NumSmr > 128) NumSmr = 128;
    for (i = 0; i < NumSmr; i++) {
      UINT32 Smr = MmioRead32 (Smmu + 0x800 + 4 * i);
      if ((Smr & BIT31) != 0) {
        if ((Smr & 0xFFFF) == 0x60) {
          UfsS2cr = MmioRead32 (Smmu + 0xC00 + 4 * i);
          Found = TRUE;
        }
        if ((Smr & 0xFFFF) == 0x1400) {
          FreeSlot = (UINT32)i;
        }
      } else if (FreeSlot == 0xFFFFFFFF) {
        FreeSlot = (UINT32)i;
      }
    }
    if (Found && FreeSlot != 0xFFFFFFFF) {
      MmioWrite32 (Smmu + 0xC00 + 4 * FreeSlot, UfsS2cr);
      MmioWrite32 (Smmu + 0x800 + 4 * FreeSlot, BIT31 | (1u << 16) | 0x1400u);
      MemoryFence ();
    }
  }

  /* 2. Install MCFG (ECAM 0x40000000, seg 0, bus 1..1) */
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi)) ||
      EFI_ERROR (gBS->LocateProtocol (&gEfiAcpiSdtProtocolGuid, NULL, (VOID **)&Sdt))) {
    return;
  }
  {
    UINT8 Mcfg[60] = {
      'M','C','F','G', 60,0,0,0, 1, 0,
      'O','N','E','P','L','S', 'E','R','H','A','I',' ',' ',' ',
      1,0,0,0, 'I','N','T','L', 1,0,0,0,
      0,0,0,0, 0,0,0,0,
      0x00,0x00,0x00,0x40, 0,0,0,0,
      0,0, 1, 1, 0,0,0,0
    };
    UINT8 Sum = 0;
    for (i = 0; i < sizeof (Mcfg); i++) Sum = (UINT8)(Sum + Mcfg[i]);
    Mcfg[9] = (UINT8)(0 - Sum);
    Acpi->InstallAcpiTable (Acpi, Mcfg, sizeof (Mcfg), &NewKey);
  }

  /* 3. Append GICv2m MSI Frame (INTID 178) to MADT + wire DWC iMSI receiver */
  for (i = 0; i < 64; i++) {
    if (EFI_ERROR (Sdt->GetAcpiTable (i, &Table, &Version, &Key)) || Table == NULL) break;
    if (Table->Signature == SIGNATURE_32 ('A', 'P', 'I', 'C')) {
      EFI_PHYSICAL_ADDRESS Frame = 0xFFFFF000ULL;
      if (!EFI_ERROR (gBS->AllocatePages (AllocateMaxAddress, EfiACPIMemoryNVS, 1, &Frame)) && Frame <= 0xFFFFF000ULL) {
        UINTN OldLen = Table->Length;
        UINT8 *NewMadt = AllocateZeroPool (OldLen + 24);
        if (NewMadt != NULL) {
          UINT8 *E = NewMadt + OldLen;
          UINT8 Sum = 0;
          ZeroMem ((VOID *)(UINTN)Frame, EFI_PAGE_SIZE);
          *(volatile UINT32 *)(UINTN)(Frame + 0x008) = (178u << 16) | 1u;
          for (UINTN off = 0; off < EFI_PAGE_SIZE; off += 64) {
            __asm__ volatile ("dc cvac, %0" :: "r"((UINTN)Frame + off) : "memory");
          }
          __asm__ volatile ("dsb sy" ::: "memory");
          CopyMem (NewMadt, Table, OldLen);
          E[0] = 13; E[1] = 24;
          WriteUnaligned32 ((UINT32 *)(E + 8), (UINT32)Frame);
          WriteUnaligned32 ((UINT32 *)(E + 16), 1);
          E[20] = 1; E[22] = 178;
          WriteUnaligned32 ((UINT32 *)(NewMadt + 4), (UINT32)(OldLen + 24));
          NewMadt[9] = 0;
          for (UINTN j = 0; j < OldLen + 24; j++) Sum = (UINT8)(Sum + NewMadt[j]);
          NewMadt[9] = (UINT8)(0 - Sum);
          if (!EFI_ERROR (Acpi->UninstallAcpiTable (Acpi, Key))) {
            Acpi->InstallAcpiTable (Acpi, NewMadt, OldLen + 24, &NewKey);
          }
          FreePool (NewMadt);
          /* Clear all 8 iMSI banks first, then wire INTID 178 -> bank 5 bit 18 */
          for (UINTN bk = 0; bk < 8; bk++) {
            MmioWrite32 (0x40000828 + bk * 12 + 0, 0);
            MmioWrite32 (0x40000828 + bk * 12 + 4, 0xFFFFFFFF);
            MmioWrite32 (0x40000828 + bk * 12 + 8, 0xFFFFFFFF);
          }
          MmioWrite32 (0x40000820, (UINT32)Frame + 0x40);
          MmioWrite32 (0x40000824, 0);
          MmioWrite32 (0x40000828 + 5 * 12 + 4, ~(1u << 18));
          MmioWrite32 (0x40000828 + 5 * 12 + 8, 0xFFFFFFFF);
          MmioWrite32 (0x40000828 + 5 * 12 + 0, 1u << 18);
        }
      }
      break;
    }
  }

  /* 4. Set \_SB.PCIE = 1 in DSDT */
  for (i = 0; i < 64; i++) {
    if (EFI_ERROR (Sdt->GetAcpiTable (i, &Table, &Version, &Key)) || Table == NULL) break;
    if (Table->Signature == SIGNATURE_32 ('D', 'S', 'D', 'T')) {
      EFI_ACPI_HANDLE Root = NULL, Node = NULL;
      if (!EFI_ERROR (Sdt->OpenSdt (Key, &Root)) && Root != NULL) {
        if (!EFI_ERROR (Sdt->FindPath (Root, "\\_SB_.PCIE", &Node)) && Node != NULL) {
          UINT8 One = 1;
          Sdt->SetOption (Node, 2, &One, sizeof (One));
          Sdt->Close (Node);
        }
        Sdt->Close (Root);
      }
      break;
    }
  }
}

STATIC VOID
ShowCcBanner (VOID)
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Graphics = NULL;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Black;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *BltBuf;
  UINTN                         TotalPixels;
  UINTN                         SrcIdx;
  UINTN                         DstIdx;
  UINTN                         Run;
  UINT8                         Val;
  UINTN                         HorizRes;
  UINTN                         VertRes;
  UINTN                         DrawW;
  UINTN                         DrawH;
  UINTN                         DstX;
  UINTN                         DstY;
  UINTN                         Cols = 80;
  UINTN                         Rows = 25;

  if (gST->ConOut != NULL) {
    gST->ConOut->EnableCursor (gST->ConOut, FALSE);
    gST->ConOut->SetAttribute (gST->ConOut, EFI_WHITE | EFI_BACKGROUND_BLACK);
    gST->ConOut->ClearScreen (gST->ConOut);
  }

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Graphics)) &&
      (Graphics != NULL) && (Graphics->Mode != NULL) && (Graphics->Mode->Info != NULL))
  {
    HorizRes = Graphics->Mode->Info->HorizontalResolution;
    VertRes  = Graphics->Mode->Info->VerticalResolution;
    ZeroMem (&Black, sizeof (Black));
    Graphics->Blt (Graphics, &Black, EfiBltVideoFill, 0, 0, 0, 0, HorizRes, VertRes, 0);

    TotalPixels = (UINTN)CC_BANNER_WIDTH * (UINTN)CC_BANNER_HEIGHT;
    BltBuf      = AllocatePool (TotalPixels * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
    if (BltBuf != NULL) {
      DstIdx = 0;
      for (SrcIdx = 0; (SrcIdx + 1) < CC_BANNER_RLE_SIZE && DstIdx < TotalPixels; SrcIdx += 2) {
        Run = mCcBannerRle[SrcIdx];
        Val = mCcBannerRle[SrcIdx + 1];
        if (DstIdx + Run > TotalPixels) {
          Run = TotalPixels - DstIdx;
        }
        while (Run-- > 0) {
          BltBuf[DstIdx].Blue     = Val;
          BltBuf[DstIdx].Green    = Val;
          BltBuf[DstIdx].Red      = Val;
          BltBuf[DstIdx].Reserved = 0;
          DstIdx++;
        }
      }
      while (DstIdx < TotalPixels) {
        BltBuf[DstIdx++] = Black;
      }

      DrawW = (HorizRes > CC_BANNER_WIDTH) ? CC_BANNER_WIDTH : HorizRes;
      DrawH = (VertRes > CC_BANNER_HEIGHT) ? CC_BANNER_HEIGHT : VertRes;
      DstX  = (HorizRes > DrawW) ? (HorizRes - DrawW) / 2 : 0;
      DstY  = (VertRes > DrawH) ? (VertRes - DrawH) / 2 : 0;
      Graphics->Blt (
        Graphics,
        BltBuf,
        EfiBltBufferToVideo,
        0,
        0,
        DstX,
        DstY,
        DrawW,
        DrawH,
        CC_BANNER_WIDTH * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
        );
      FreePool (BltBuf);
      return;
    }
  }

  if (gST->ConOut != NULL) {
    if (!EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Cols, &Rows))) {
      UINTN Col = (Cols > 2) ? (Cols - 2) / 2 : 0;
      UINTN Row = Rows / 2;
      gST->ConOut->SetCursorPosition (gST->ConOut, Col, Row);
    }
    Print (L"Cc");
  }
}

STATIC VOID
EnableWcn7860ForWindows (VOID)
{
  EnableWcnSleepClk ();
  (VOID)Pcie0Initialize ();
}

STATIC BOOLEAN
ShouldEnableErhaiRootPatch (
  IN EFI_HANDLE FileSystemHandle
  )
{
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
  EFI_FILE_PROTOCOL               *Root = NULL;
  EFI_FILE_PROTOCOL               *FlagFile = NULL;
  EFI_INPUT_KEY                    Key;

  /* 1. Check keyboard / volume key safety bypass (ESC or SCAN_DOWN disables RootPatch) */
  if (gST->ConIn != NULL) {
    while (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      if (Key.ScanCode == SCAN_ESC || Key.ScanCode == SCAN_DOWN) {
        return FALSE;
      }
    }
  }

  /* 2. Check optional ESP disable flag file: \EFI\Erhai\disable_root_patch */
  if (!EFI_ERROR (gBS->HandleProtocol (FileSystemHandle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs)) &&
      Fs != NULL && !EFI_ERROR (Fs->OpenVolume (Fs, &Root)) && Root != NULL) {
    if (!EFI_ERROR (Root->Open (Root, &FlagFile, L"\\EFI\\Erhai\\disable_root_patch", EFI_FILE_MODE_READ, 0))) {
      FlagFile->Close (FlagFile);
      Root->Close (Root);
      return FALSE;
    }
    Root->Close (Root);
  }

  return TRUE;
}

STATIC
EFI_STATUS
BootWindowsPath (
  IN EFI_HANDLE ImageHandle,
  IN EFI_HANDLE FileSystemHandle,
  IN CHAR16 *LoaderPath
  )
{
  EFI_STATUS Status;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_HANDLE Child;
  BOOLEAN EnableRootPatch;

  Path = FileDevicePath (FileSystemHandle, LoaderPath);
  if (Path == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Status = gBS->LoadImage (TRUE, ImageHandle, Path, NULL, 0, &Child);
  FreePool (Path);
  if (!EFI_ERROR (Status)) {
    EnableRootPatch = ShouldEnableErhaiRootPatch (FileSystemHandle);
    SetErhaiRootPatchEnabled (EnableRootPatch);
    ShowCcBanner ();
    Status = InstallWindowsKernelPatch ();
    if (!EFI_ERROR (Status)) {
      gBS->SetWatchdogTimer (0, 0, 0, NULL);
      ErhaiUpdateCpuSmbios (ImageHandle);
      Status = gBS->StartImage (Child, NULL, NULL);
      if (EFI_ERROR (Status) && gST->ConOut != NULL) {
        Print (L"\r\nCc: %r\r\n", Status);
        gBS->Stall (3000000);
      }
    } else if (gST->ConOut != NULL) {
      Print (L"\r\nCc: %r\r\n", Status);
      gBS->Stall (3000000);
    }
    UninstallWindowsKernelPatch ();
    gBS->UnloadImage (Child);
  }
  return Status;
}

EFI_STATUS
EFIAPI
WindowsBootEntry (
  IN EFI_HANDLE ImageHandle,
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  EFI_STATUS Status;
  EFI_USB_MSD_PROTOCOL *Msd;
  EFI_HANDLE *Handles;
  UINTN Count;
  UINTN Index;
  UINTN Candidate;
  STATIC CHAR16 *CONST LoaderPaths[] = {
    L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
    L"\\EFI\\BYDJPE\\BOOTAA64.EFI",
    L"\\EFI\\BOOT\\BOOTAA64.EFI"
  };

  Status = gBS->LocateProtocol (&gEfiUsbMsdProtocolGuid, NULL, (VOID **)&Msd);
  if (!EFI_ERROR (Status) && Msd->StopDevice != NULL) {
    Msd->StopDevice (Msd);
  }

  EfiEventGroupSignal (&gUsbControllerInitGuid);

  Status = gBS->LocateHandleBuffer (
    ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < Count; Index++) {
      gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
    }
    FreePool (Handles);
  }

  ShowCcBanner ();
  EnableUsbHostForWindows ();

  Status = gBS->LocateHandleBuffer (
    ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  (VOID)ErhaiStartAdspFromModem (Handles, Count);
  ErhaiStartCdspAndGpuZap (Handles, Count);

  EnableWcn7860ForWindows ();
  gBS->Stall (1500000);

  Status = EFI_NOT_FOUND;
  for (Candidate = 0; Candidate < ARRAY_SIZE (LoaderPaths); Candidate++) {
    for (Index = 0; Index < Count; Index++) {
      Status = BootWindowsPath (ImageHandle, Handles[Index], LoaderPaths[Candidate]);
      if (!EFI_ERROR (Status)) {
        FreePool (Handles);
        return Status;
      }
    }
  }

  FreePool (Handles);
  return Status;
}
