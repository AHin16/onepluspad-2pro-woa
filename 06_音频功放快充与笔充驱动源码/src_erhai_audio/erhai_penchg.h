#pragma once
#include <ntddk.h>
#include "erhai_ctrl_ioctl.h"

#ifdef __cplusplus
extern "C" {
#endif

VOID ErhaiPenChgStart(VOID);
VOID ErhaiPenChgStop(VOID);
VOID ErhaiPenChgOnLinkReset(BOOLEAN ChannelUp);
VOID ErhaiPenChgOnGlinkRx(const UCHAR *Data, ULONG Len);
ULONG ErhaiPenChgPopTx(UCHAR *OutBuf, ULONG MaxLen);
BOOLEAN ErhaiPenChgNeedFastPoll(VOID);
VOID ErhaiPenChgOnSystemPower(BOOLEAN Suspending);

NTSTATUS ErhaiPenChgGetStatus(ERHAI_PENCHG_STATUS *Out);
NTSTATUS ErhaiPenChgCommand(ULONG Command);

#ifdef __cplusplus
}
#endif
