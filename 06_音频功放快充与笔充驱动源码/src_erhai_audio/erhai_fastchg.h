#pragma once
#include <ntddk.h>
#include "erhai_batt_bridge.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef VOID (*ERHAI_EMIT_SNAP_FN)(const ERHAI_BATT_SNAPSHOT *Snap, PVOID Ctx);

/* 启动/停止快充引擎（含双 SC8547A 电荷泵线程、WCD9395 DP/DM 开关、PMK8550 连接器测温） */
VOID ErhaiFastChgStart(VOID);
VOID ErhaiFastChgStop(VOID);

/* PMIC_RTR_ADSP_APPS GLINK 通道状态变化与收包入口 */
VOID ErhaiFastChgOnLinkReset(BOOLEAN ChannelUp);
VOID ErhaiFastChgOnRx(const UCHAR *Data, ULONG Len);

/* 取出待发送至 PMIC_RTR_ADSP_APPS 的下一条消息（返回 0 表示队列为空） */
ULONG ErhaiFastChgPopTx(UCHAR *OutBuf, ULONG MaxLen);

/* 推进充电决策状态机、电池轮询与 UCSI PDO 查询；并在新快照产生时回调 EmitFn */
VOID ErhaiFastChgTick(BOOLEAN ChannelReady, ERHAI_EMIT_SNAP_FN EmitFn, PVOID EmitCtx);

/* 判断当前是否处于需要高频率轮询 GLINK 的状态（写入在途、UCSI 握手、OTG 切换或电荷泵运行中） */
BOOLEAN ErhaiFastChgNeedFastPoll(VOID);

/* 判断当前是否处于 USB OTG 5V 对外供电活跃态（供驱动维持 USB Host 时钟） */
BOOLEAN ErhaiFastChgIsOtgActive(VOID);

/* 判断当前是否允许维持 USB Host eUSB2 中继器时钟与 DWC3 防挂起（覆盖带 PD 供电扩展坞与无供电 OTG，仅在 SuperVOOC 独占 D+/D- 时让路） */
BOOLEAN ErhaiFastChgIsUsbHostSafe(VOID);

/* 判断当前 Type-C 扩展坞（USBC_PAN mux!=0）是否处于接入态，供 USB PHY 热拔插自愈参考 */
BOOLEAN ErhaiFastChgIsDockAttached(VOID);

/* 系统进入真正休眠/关机(Suspending=TRUE)时暂停快充并归还 D+/D-；普通息屏不触发，唤醒(FALSE)后无缝恢复 */
VOID ErhaiFastChgOnSystemPower(BOOLEAN Suspending);

/* 切换 WCD9395 USB-SS 至 DP Alt Mode / 普通 USB（与 SuperVOOC 严格互斥，失败自动回滚 SoC USB） */
INT ErhaiFastChgSetDpMode(BOOLEAN Dp, BOOLEAN Usb, UCHAR Orientation);

#ifdef __cplusplus
}
#endif
