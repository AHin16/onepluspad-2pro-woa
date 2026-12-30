#ifndef ERHAI_WINDOWS_KERNEL_PATCH_LIB_H
#define ERHAI_WINDOWS_KERNEL_PATCH_LIB_H

#include <Uefi.h>

VOID
SetErhaiRootPatchEnabled (
  IN BOOLEAN Enable
  );

EFI_STATUS
InstallWindowsKernelPatch (VOID);

VOID
UninstallWindowsKernelPatch (VOID);

#endif
