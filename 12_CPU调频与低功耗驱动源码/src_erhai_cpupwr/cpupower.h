#pragma once
#include <ntifs.h>
#define PEP_KERNEL_INFORMATION_VERSION 3
#include <pepfx.h>
#include "policy.h"

#define SM_PSCI_VERSION          0x84000000u
#define SM_CPU_SUSPEND           0xC4000001u
#define SM_PSCI_FEATURES         0x8400000Au
#define SM_PSCI_SET_SUSPEND_MODE 0x8400000Fu
#define SM_PSCI_STATE_RET        0x00000004u /* 单核保留 (小核560us / 大核686us) */
#define SM_PSCI_STATE_CL5        0x01000054u /* 集群深睡 (9.1ms, 需 OSI) */
#define SM_PSCI_STATE_SS3        0x0200C354u /* CPU子系统深睡 (10.1ms, 需 OSI + LLCC ISLAND1) */
#define SM_INPUT_BOOST_100NS     1000000ULL  /* 100 ms Touch Boost */
#define SM_BOOST_LEVEL_D0        9u          /* 2227.2 MHz on Domain 0 */
#define SM_BOOST_LEVEL_D1        5u          /* 2246.4 MHz on Domain 1 */

typedef struct { ULONG Number; } SM_CORE;

typedef struct _SM_FDO_EXT {
    ULONG          Magic;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT Lower;
} SM_FDO_EXT;
#define SM_FDO_MAGIC 'odfS'

typedef struct _SM_FASTCHAN {
    BOOLEAN   Available;
    BOOLEAN   HasDoorbell;
    PUCHAR    ChanPage;
    ULONG     ChanOffset;
    PUCHAR    DbPage;
    ULONG     DbOffset;
    ULONGLONG DbSetMask;
    ULONGLONG DbPreserveMask;
    ULONG     RateLimitUs;
} SM_FASTCHAN;

typedef struct {
    PUCHAR Mailbox, Doorbell;
    ULONG Token;
    SM_FASTCHAN Fast[2];
    SM_FASTCHAN FastGet[2];
    KSPIN_LOCK FastLock;
    SM_CORE Core[8];
    volatile LONG RegisteredMask, Fault, Stopping, Retention;
    ULONG NominalKhz[2];
    volatile LONG Applied[2];
    volatile LONG Requested[2];
    volatile LONG HwLevel[2];
    volatile LONG FastGetLevel[2];
    volatile LONG PrimeIdleState;
    volatile LONGLONG InputBoostUntil;
    PCALLBACK_OBJECT BoostCbObj;
    PVOID BoostCbReg;
    KEVENT Wake;
    PETHREAD Thread;
    PDEVICE_OBJECT ControlDevice;
    BOOLEAN ShutdownRegistered;
    PUCHAR Thermal[4]; /* TSENS0..3 */
    PCALLBACK_OBJECT TsensCbObj;
    PVOID TsensCbReg;
    PCALLBACK_OBJECT ThermalEvents;
    LONG CpuNotifiedTemp;
    volatile LONG ThermalLimit[2], TemperatureAverage[2], TemperatureLast[4];
    ULONGLONG ThermalAt[2];
    PUCHAR Gicr[8];
    ULONG GicrBootMask, GicrWakeFixes, GicrLastMask;
    BOOLEAN GicrDiagWritten;
    /* PSCI / LLCC / AOP 硬件深睡探测与遥测 */
    LONG PsciVersion, PsciSuspendFeatures, PsciSetModeFeatures, PsciOsiResult;
    BOOLEAN PsciOsiEnabled, LlccIslandOk;
    ULONG LlccReserved, LlccBonus;
    PUCHAR AopStats;
    volatile LONG IdleMaxLevel;
    volatile LONG IdleCoreMask;
    volatile LONG UpIdleMask;
    volatile LONG DisplayOff;
    volatile LONG Cl5Disabled;
    volatile LONG RetFailStreak;
    PCALLBACK_OBJECT DisplayPwrCb;
    PVOID DisplayPwrCbReg;
    volatile LONG64 IdleEntries[4];
    volatile LONG IdleDenied[4];
    volatile LONG IdleRejected[4];
} SM_CONTEXT;
extern SM_CONTEXT Sm;

NTSTATUS SmScmiInitialize(VOID);
VOID SmScmiClose(VOID);
NTSTATUS SmScmiSet(ULONG domain, ULONG index);
BOOLEAN SmScmiSetFast(ULONG domain, ULONG index);
LONG SmScmiReadFastGet(ULONG domain);
NTSTATUS SmScmiGetHwLevel(ULONG domain, ULONG *outLevel);
ULONG SmCurrentRealLevel(ULONG domain);
VOID SmGicrWakeCore(ULONG core);
LONG SmPsci(ULONG function, ULONG state);
VOID SmRequestLevel(ULONG domain, ULONG level);
VOID SmThermalInitialize(VOID);
VOID SmThermalClose(VOID);
VOID SmThermalUpdate(VOID);
ULONG SmEffectiveCeiling(ULONG domain);
PEPCALLBACKNOTIFYDPM SmDeviceNotification;
PEPCALLBACKNOTIFYPPM SmProcessorNotification;
