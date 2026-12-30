/**
  Copyright (c) Cc. All rights reserved.

  SPDX-License-Identifier: MIT
**/

#include <Library/ErrataPatchesLib.h>

VOID
ApplyPlatformErrataPatches (
  IN EFI_PHYSICAL_ADDRESS Base,
  IN UINTN                Length)
{
  return;
}

VOID
GetPlatformShellCode (
  OUT UINT8 **ShellCode,
  OUT UINTN  *ShellCodeSize)
{
  // Pass Shell Code Data
  *ShellCode     = NULL;
  *ShellCodeSize = 0;
}
