#pragma once
#include <ntddk.h>
#include "erhai_ctrl_ioctl.h"

#ifdef __cplusplus
extern "C" {
#endif

VOID ErhaiTorchStart(VOID);
VOID ErhaiTorchStop(VOID);
VOID ErhaiTorchOnSystemPower(BOOLEAN Suspending);

NTSTATUS ErhaiTorchGetStatus(ERHAI_TORCH_STATUS *Out);
NTSTATUS ErhaiTorchSet(const ERHAI_TORCH_SET_REQ *Req, ERHAI_TORCH_STATUS *Out);

#ifdef __cplusplus
}
#endif
