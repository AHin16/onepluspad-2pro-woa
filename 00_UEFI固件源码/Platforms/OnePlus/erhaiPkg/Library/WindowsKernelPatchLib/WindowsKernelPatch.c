#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/WindowsKernelPatchLib.h>
#include "../../../../../Silicon/Silicium/SiliciumPkg/Library/KernelErrataPatcherLib/KernelErrataPatcherLib.h"
#include "ErhaiRootCertData.h"

extern UINT8 ErhaiAmuPatchStart[];
extern UINT8 ErhaiAmuPatchEnd[];
extern UINT8 ErhaiRootPatchFlag[];

#define ERHAI_MAX_BIG_RANGES    256
#define ERHAI_MIN_WINLOAD_PAGES 256

STATIC EFI_ALLOCATE_PAGES     mOrigAllocatePages;
STATIC EFI_EXIT_BOOT_SERVICES mExitBootServices;
STATIC UINT64                 mMemoryMap[8192];
STATIC EFI_LOADER_RANGE       mLoaderRange[ERHAI_MAX_BIG_RANGES];
STATIC UINTN                  mLoaderCount;
STATIC EFI_PHYSICAL_ADDRESS   mWinloadBase;
STATIC UINTN                  mWinloadLength;
STATIC BOOLEAN                mRootPatchEnabled = TRUE;
STATIC BOOLEAN                mWinloadRootPatched;
STATIC UINT8                  mShellCodeBuf[2048];

STATIC EFI_GUID mQcomSpmiGuid = { 0xfa5f306b, 0xf47d, 0x4ac4, { 0xa4, 0x7d, 0x88, 0x2f, 0x82, 0x04, 0xec, 0x30 } };
typedef struct {
  UINT64 Revision;
  INT32 (EFIAPI *Read)(VOID *This, UINT32 Bus, UINT32 Sid, UINT32 Prio, UINT32 Addr, UINT8 *Data, UINT32 Len, UINT32 *Got);
  INT32 (EFIAPI *Write)(VOID *This, UINT32 Bus, UINT32 Sid, UINT32 Prio, UINT32 Addr, CONST UINT8 *Data, UINT32 Len);
} ERHAI_SPMI_EBS_PROTOCOL;
STATIC ERHAI_SPMI_EBS_PROTOCOL *mSpmi;

#define OEM2017_NAME_LEN        0x91ULL
#define OEM2017_SPKI_LEN        0x226ULL
#define OEM2017_FLAGS_RID       0x0000001500002000ULL /* Flags=0x2000, RootId=21 */
#define WINLOAD_MS2010_FLG_RID  0x0000000600000902ULL /* Flags=0x0902, RootId=6  */
#define OEM2017_MAGIC_WIN       0x2073776F646E6957ULL /* "Windows " */
#define OEM2017_MAGIC_EST       0x594C4E4F20545345ULL /* "EST ONLY" */

VOID
SetErhaiRootPatchEnabled (
  IN BOOLEAN Enable
  )
{
  mRootPatchEnabled = Enable;
}

STATIC VOID
DrawDiagBar (IN UINT32 Color, IN UINTN Band)
{
  (VOID)Color;
  (VOID)Band;
}

/*
 * Locate and replace the unused "Windows OEM Root 2017 (TEST ONLY)" entry
 * inside winload.efi's in-memory RootTable with ErhaiWoA-RootCA (Microsoft Root 2010 flags).
 * Caller must have already unprotected [Base, Base + Length).
 */
STATIC BOOLEAN
PatchWinloadRootTable (
  IN EFI_PHYSICAL_ADDRESS Base,
  IN UINTN                Length
  )
{
  UINTN  Off;
  UINT64 Start = (UINT64)Base;
  UINT64 End   = Start + (UINT64)Length;

  if (Length < 40 || End < Start) {
    return FALSE;
  }

  for (Off = 0; Off + 40 <= Length; Off += 8) {
    UINT64 *Entry = (UINT64 *)(UINTN)(Start + Off);
    UINT64 NameLen;
    UINT64 NamePtr;
    UINT64 SpkiLen;
    UINT64 SpkiPtr;
    UINT64 FlagsRid;

    NameLen = Entry[0];
    if (NameLen != OEM2017_NAME_LEN) {
      continue;
    }
    SpkiLen = Entry[2];
    if (SpkiLen != OEM2017_SPKI_LEN) {
      continue;
    }
    FlagsRid = Entry[4];
    if (FlagsRid != OEM2017_FLAGS_RID) {
      continue;
    }

    NamePtr = Entry[1];
    SpkiPtr = Entry[3];
    if (NamePtr < Start || NamePtr + OEM2017_NAME_LEN > End ||
        SpkiPtr < Start || SpkiPtr + OEM2017_SPKI_LEN > End) {
      continue;
    }

    if (ReadUnaligned64 ((CONST UINT64 *)(UINTN)(NamePtr + 0x70)) != OEM2017_MAGIC_WIN ||
        ReadUnaligned64 ((CONST UINT64 *)(UINTN)(NamePtr + 0x88)) != OEM2017_MAGIC_EST) {
      continue;
    }

    /* Exact match: unprotect only now, overwrite Name DER, SPKI DER, lengths, and elevate Flags/RootId */
    if (EFI_ERROR (SetWinloadProtection (Base, Length, FALSE))) {
      return FALSE;
    }
    CopyMem ((VOID *)(UINTN)NamePtr, gErhaiRootSubjectDer, ERHAI_ROOT_SUBJECT_DER_LEN);
    Entry[0] = (UINT64)ERHAI_ROOT_SUBJECT_DER_LEN;
    CopyMem ((VOID *)(UINTN)SpkiPtr, gErhaiRootSpkiDer, ERHAI_ROOT_SPKI_DER_LEN);
    Entry[2] = (UINT64)ERHAI_ROOT_SPKI_DER_LEN;
    Entry[4] = WINLOAD_MS2010_FLG_RID;

    WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)NamePtr, ERHAI_ROOT_SUBJECT_DER_LEN);
    WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)SpkiPtr, ERHAI_ROOT_SPKI_DER_LEN);
    WriteBackInvalidateDataCacheRange (Entry, 40);
    SetWinloadProtection (Base, Length, TRUE);
    return TRUE;
  }

  return FALSE;
}

STATIC VOID
RestoreAllocatePagesHook (VOID)
{
  if (mOrigAllocatePages != NULL && gBS->AllocatePages != mOrigAllocatePages) {
    gBS->AllocatePages = mOrigAllocatePages;
    gBS->Hdr.CRC32 = 0;
    gBS->CalculateCrc32 (gBS, sizeof (*gBS), &gBS->Hdr.CRC32);
  }
}

STATIC EFI_STATUS EFIAPI
ErhaiAllocatePagesHook (
  IN     EFI_ALLOCATE_TYPE     Type,
  IN     EFI_MEMORY_TYPE       MemoryType,
  IN     UINTN                 Pages,
  IN OUT EFI_PHYSICAL_ADDRESS *Memory
  )
{
  EFI_STATUS Status;
  UINTN      i;

  Status = mOrigAllocatePages (Type, MemoryType, Pages, Memory);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((MemoryType == EfiLoaderCode ||
       MemoryType == EfiLoaderData ||
       MemoryType == EfiBootServicesCode) &&
      Pages >= ERHAI_MIN_WINLOAD_PAGES) {
    UINTN Len = EFI_PAGES_TO_SIZE (Pages);
    BOOLEAN Found = FALSE;
    for (i = 0; i < mLoaderCount; i++) {
      if (mLoaderRange[i].Base == *Memory) {
        mLoaderRange[i].Length = Len;
        Found = TRUE;
        break;
      }
    }
    if (!Found && mLoaderCount < ERHAI_MAX_BIG_RANGES) {
      mLoaderRange[mLoaderCount].Base   = *Memory;
      mLoaderRange[mLoaderCount].Length = Len;
      mLoaderCount++;
    }
  }

  if (mRootPatchEnabled && !mWinloadRootPatched) {
    for (i = mLoaderCount; i > 0; i--) {
      EFI_PHYSICAL_ADDRESS CandBase = mLoaderRange[i - 1].Base;
      UINTN                CandLen  = mLoaderRange[i - 1].Length;
      if (IsWinloadMemory (CandBase, CandLen)) {
        mWinloadRootPatched = PatchWinloadRootTable (CandBase, CandLen);
        if (mWinloadRootPatched) {
          mWinloadBase   = CandBase;
          mWinloadLength = CandLen;
          RestoreAllocatePagesHook ();
          break;
        }
      }
    }
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
PrepareAndInstallShellCode (VOID)
{
  UINTN ShellSize = (UINTN)(ErhaiAmuPatchEnd - ErhaiAmuPatchStart);
  UINTN FlagOff   = (UINTN)(ErhaiRootPatchFlag - ErhaiAmuPatchStart);

  if (ShellSize == 0 || ShellSize > sizeof (mShellCodeBuf) || FlagOff + sizeof (UINT32) > ShellSize) {
    return EFI_BUFFER_TOO_SMALL;
  }

  CopyMem (mShellCodeBuf, ErhaiAmuPatchStart, ShellSize);
  WriteUnaligned32 ((UINT32 *)(mShellCodeBuf + FlagOff), mRootPatchEnabled ? 1U : 0U);
  return InstallTransferToKernelPatch (mShellCodeBuf, ShellSize);
}

STATIC EFI_STATUS EFIAPI
ExitWindowsBootServices (
  IN EFI_HANDLE ImageHandle,
  IN UINTN      MapKey
  )
{
  EFI_MEMORY_DESCRIPTOR *Descriptor;
  EFI_STATUS Status;
  UINTN Size = sizeof (mMemoryMap);
  UINTN Key;
  UINTN Stride;
  UINTN Offset;
  UINT32 Version;

  RestoreAllocatePagesHook ();
  DrawDiagBar (0x0000FF00, 0);

  /* Lock PMIH0108 eUSB2 repeater + DWC3 into xHCI Host mode right before ExitBootServices (zero allocations) */
  if (mSpmi != NULL) {
    UINT8 V = 0x40;
    mSpmi->Write (mSpmi, 0, 7, 0, 0xFDE8, &V, 1);
    mSpmi->Write (mSpmi, 0, 7, 0, 0xFDED, &V, 1);
  }
  MmioAnd32 (0x0A60C704, (UINT32)~BIT31);
  MmioAnd32 (0x0A60F8810, (UINT32)~(BIT20 | BIT28));
  MmioAnd32 (0x0A60F8830, (UINT32)~BIT24);
  MmioWrite32 (0x0A60C110, (MmioRead32 (0x0A60C110) & ~(3U << 12)) | (1U << 12) | BIT2 | BIT0);

  Status = gBS->GetMemoryMap (&Size, (EFI_MEMORY_DESCRIPTOR *)mMemoryMap,
    &Key, &Stride, &Version);
  if (EFI_ERROR (Status)) {
    DrawDiagBar (0x00FF0000, 1);
    return Status;
  }

  for (Offset = 0; Offset < Size; Offset += Stride) {
    Descriptor = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)mMemoryMap + Offset);
    if ((Descriptor->Type != EfiLoaderCode && Descriptor->Type != EfiLoaderData) ||
        !IsWinloadMemory (Descriptor->PhysicalStart,
          EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages))) {
      continue;
    }
    if (mRootPatchEnabled && !mWinloadRootPatched) {
      mWinloadRootPatched = PatchWinloadRootTable (
        Descriptor->PhysicalStart,
        EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages));
    }
    Status = SetWinloadProtection (Descriptor->PhysicalStart,
      EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages), FALSE);
    if (EFI_ERROR (Status)) {
      DrawDiagBar (0x00FF0000, 1);
      return Status;
    }
    Status = PrepareAndInstallShellCode ();
    if (EFI_ERROR (Status)) {
      SetWinloadProtection (Descriptor->PhysicalStart,
        EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages), TRUE);
      DrawDiagBar (0x00FF0000, 2);
      return Status;
    }
    Status = SetWinloadProtection (Descriptor->PhysicalStart,
      EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages), TRUE);
    if (EFI_ERROR (Status)) {
      DrawDiagBar (0x00FF0000, 3);
      return Status;
    }
    DrawDiagBar (0x0000FFFF, 1);
    UninstallWindowsKernelPatch ();
    return gBS->ExitBootServices (ImageHandle, MapKey);
  }

  DrawDiagBar (0x00FFFF00, 1);
  UninstallWindowsKernelPatch ();
  return gBS->ExitBootServices (ImageHandle, MapKey);
}

EFI_STATUS
InstallWindowsKernelPatch (VOID)
{
  LocateMemoryAttributeProtocol ();
  gBS->LocateProtocol (&mQcomSpmiGuid, NULL, (VOID **)&mSpmi);

  mLoaderCount        = 0;
  mWinloadBase        = 0;
  mWinloadLength      = 0;
  mWinloadRootPatched = FALSE;
  ZeroMem (mLoaderRange, sizeof (mLoaderRange));

  mOrigAllocatePages    = gBS->AllocatePages;
  mExitBootServices     = gBS->ExitBootServices;
  if (mRootPatchEnabled) {
    gBS->AllocatePages  = ErhaiAllocatePagesHook;
  }
  gBS->ExitBootServices = ExitWindowsBootServices;
  gBS->Hdr.CRC32        = 0;
  return gBS->CalculateCrc32 (gBS, sizeof (*gBS), &gBS->Hdr.CRC32);
}

VOID
UninstallWindowsKernelPatch (VOID)
{
  if (mOrigAllocatePages != NULL) {
    gBS->AllocatePages = mOrigAllocatePages;
  }
  if (mExitBootServices != NULL) {
    gBS->ExitBootServices = mExitBootServices;
  }
  gBS->Hdr.CRC32 = 0;
  gBS->CalculateCrc32 (gBS, sizeof (*gBS), &gBS->Hdr.CRC32);
}
