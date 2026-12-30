#pragma once
#include <ntddk.h>

typedef struct _ERHAI_MIC_DIAG {
    ULONG VrmMask;
    NTSTATUS VrmStatus;
    ULONG TxVersion;
    ULONG RxVersion;
    ULONG TxSlave;
    ULONG RxSlave;
    ULONGLONG TxUid;
    ULONGLONG RxUid;
    UCHAR WcdChipId;
    UCHAR WcdEarStatus;
    UCHAR WcdVariant;
    UCHAR Online;
    ULONG LastReg;
    ULONG LastIrq;
    ULONG LastResp;
    ULONG Starts;
    ULONG Stops;
    CHAR Phase[64];
} ERHAI_MIC_DIAG;

#ifdef __cplusplus
extern "C" {
#endif

/* 开始一次非阻塞的麦克风采集硬件启动（在 Capture PRM 时钟已经就绪后调用） */
VOID ErhaiMicHwBeginStart(VOID);

/* 非阻塞推进硬件启动状态机：
 * 返回 TRUE 表示状态机已结束（*StatusOut 为成功或失败原因），返回 FALSE 表示正在等待稳态延时（可继续服务播放/GLINK） */
BOOLEAN ErhaiMicHwStepStart(ULONGLONG NowMs, NTSTATUS *StatusOut);

/* 关闭麦克风采集硬件（在 Capture AudioReach 图停止后、PRM 时钟释放前调用） */
NTSTATUS ErhaiMicHwOff(VOID);

/* 驱动卸载时释放所有映射的 MMIO 资源 */
VOID ErhaiMicCleanup(VOID);

/* 获取最新硬件诊断快照 */
VOID ErhaiMicGetDiag(ERHAI_MIC_DIAG *Out);

#ifdef __cplusplus
}
#endif
