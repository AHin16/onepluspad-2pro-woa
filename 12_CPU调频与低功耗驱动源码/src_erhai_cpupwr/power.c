#include "cpupower.h"
SM_CONTEXT Sm;

#define SM_GICR_BASE        0x16080000ULL
#define SM_GICR_STRIDE      0x40000ULL
#define SM_GICR_WAKER       0x14u
#define SM_AOP_STATS_BASE   0x0C3F0000ULL
#define SM_AOP_STATS_OFFSET 0x48u
#define SM_LLCC_TRP_BASE    0x26841000ULL
#define SM_LLCC_ISLAND1     12u

static const ULONG kBoostLevel[2] = { SM_BOOST_LEVEL_D0, SM_BOOST_LEVEL_D1 };

static ULONGLONG SmReadReg64(volatile ULONG *p) {
    ULONG hi, lo;
    do {
        hi = p[1];
        lo = p[0];
    } while (p[1] != hi);
    return ((ULONGLONG)hi << 32) | lo;
}

static LONG SmReadIdleLevelReg(LONG defVal) {
    UNICODE_STRING keyPath, valName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 8];
    ULONG resLen = 0;
    LONG result = defVal;
    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\qcom_cpupwr");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&hKey, KEY_QUERY_VALUE, &oa))) {
        RtlInitUnicodeString(&valName, L"ErhaiIdleLevel");
        if (NT_SUCCESS(ZwQueryValueKey(hKey, &valName, KeyValuePartialInformation, buf, sizeof(buf), &resLen))) {
            PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
            if (info->Type == REG_DWORD && info->DataLength == sizeof(ULONG)) {
                ULONG v = *(ULONG *)info->Data;
                if (v <= 3u) result = (LONG)v;
            }
        }
        ZwClose(hKey);
    }
    return result;
}

static VOID SmPmProbe(VOID) {
    Sm.PsciVersion = SmPsci(SM_PSCI_VERSION, 0);
    Sm.PsciSuspendFeatures = SmPsci(SM_PSCI_FEATURES, SM_CPU_SUSPEND);
    Sm.PsciSetModeFeatures = SmPsci(SM_PSCI_FEATURES, SM_PSCI_SET_SUSPEND_MODE);
    Sm.PsciOsiResult = 1;
    Sm.PsciOsiEnabled = FALSE;
    Sm.Retention = (Sm.PsciSuspendFeatures >= 0) ? 1 : 0;

    /* 读取 LLCC ISLAND1 (SCID 12) 预留方式（只读），作为 ss3 CX 电源塌缩安全门控 */
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)SM_LLCC_TRP_BASE;
    PUCHAR trp = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READONLY | PAGE_NOCACHE);
    if (trp) {
        Sm.LlccReserved = READ_REGISTER_ULONG((PULONG)(trp + SM_LLCC_ISLAND1 * 64u));
        Sm.LlccBonus = READ_REGISTER_ULONG((PULONG)(trp + SM_LLCC_ISLAND1 * 64u + 8u));
        Sm.LlccIslandOk = (Sm.LlccReserved == 0x7FFFFFFFu && Sm.LlccBonus == 0u);
        MmUnmapIoSpace(trp, 0x1000);
    }

    /* 映射 AOP RPMh 硬件睡眠计数器（aosd / cxsd / ddr @ 0x0C3F0048） */
    pa.QuadPart = (LONGLONG)SM_AOP_STATS_BASE;
    Sm.AopStats = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READONLY | PAGE_NOCACHE);

    /* 默认开启 Level 2 (OSI + 单核 ret 0x4 + 集群深睡 cl5 0x01000054)；可通过注册表 ErhaiIdleLevel 热切换 0/1/2/3 */
    LONG reqLv = SmReadIdleLevelReg(2);
    if (reqLv >= 2 && Sm.PsciSuspendFeatures >= 0 && (Sm.PsciSuspendFeatures & 1) && Sm.PsciSetModeFeatures >= 0) {
        Sm.PsciOsiResult = SmPsci(SM_PSCI_SET_SUSPEND_MODE, 1);
        Sm.PsciOsiEnabled = (Sm.PsciOsiResult == 0);
    }
    if (reqLv >= 3 && !Sm.LlccIslandOk) reqLv = 2;
    if (reqLv >= 2 && !Sm.PsciOsiEnabled) reqLv = 1;
    InterlockedExchange(&Sm.IdleMaxLevel, reqLv);
}

static VOID SmPmClose(VOID) {
    if (Sm.AopStats) {
        MmUnmapIoSpace(Sm.AopStats, 0x1000);
        Sm.AopStats = NULL;
    }
}

static VOID SmGicrWriteDiag(VOID) {
    if (Sm.Stopping) return;
    ULONG bootMask = Sm.GicrBootMask;
    ULONG fixes = Sm.GicrWakeFixes;
    ULONG nowMask = Sm.GicrLastMask;
    ULONG fastMask = (Sm.Fast[0].Available ? 1u : 0u) | (Sm.Fast[1].Available ? 2u : 0u);
    ULONG fastGetMask = (Sm.FastGet[0].Available ? 1u : 0u) | (Sm.FastGet[1].Available ? 2u : 0u);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiGicrBootMask", REG_DWORD, &bootMask, sizeof(bootMask));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiGicrFixes", REG_DWORD, &fixes, sizeof(fixes));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiGicrMaskNow", REG_DWORD, &nowMask, sizeof(nowMask));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiScmiFastMask", REG_DWORD, &fastMask, sizeof(fastMask));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiFastGetMask", REG_DWORD, &fastGetMask, sizeof(fastGetMask));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD0NominalKhz", REG_DWORD, &Sm.NominalKhz[0], sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD1NominalKhz", REG_DWORD, &Sm.NominalKhz[1], sizeof(ULONG));
}

static VOID SmWriteTelemetry(VOID) {
    if (Sm.Stopping) return;
    ULONG d0App = (ULONG)InterlockedCompareExchange(&Sm.Applied[0], 0, 0);
    ULONG d1App = (ULONG)InterlockedCompareExchange(&Sm.Applied[1], 0, 0);
    ULONG d0Hw  = (ULONG)InterlockedCompareExchange(&Sm.HwLevel[0], 0, 0);
    ULONG d1Hw  = (ULONG)InterlockedCompareExchange(&Sm.HwLevel[1], 0, 0);
    ULONG d0Fg  = (ULONG)InterlockedCompareExchange(&Sm.FastGetLevel[0], 0, 0);
    ULONG d1Fg  = (ULONG)InterlockedCompareExchange(&Sm.FastGetLevel[1], 0, 0);
    ULONG d0Lim = (ULONG)InterlockedCompareExchange(&Sm.ThermalLimit[0], 0, 0);
    ULONG d1Lim = (ULONG)InterlockedCompareExchange(&Sm.ThermalLimit[1], 0, 0);
    ULONG t0 = (ULONG)InterlockedCompareExchange(&Sm.TemperatureLast[0], 0, 0);
    ULONG t1 = (ULONG)InterlockedCompareExchange(&Sm.TemperatureLast[1], 0, 0);
    ULONG t2 = (ULONG)InterlockedCompareExchange(&Sm.TemperatureLast[2], 0, 0);
    ULONG t3 = (ULONG)InterlockedCompareExchange(&Sm.TemperatureLast[3], 0, 0);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD0Applied", REG_DWORD, &d0App, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD1Applied", REG_DWORD, &d1App, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD0HwLevel", REG_DWORD, &d0Hw, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD1HwLevel", REG_DWORD, &d1Hw, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD0FastGet", REG_DWORD, &d0Fg, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD1FastGet", REG_DWORD, &d1Fg, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD0ThermalLim", REG_DWORD, &d0Lim, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiD1ThermalLim", REG_DWORD, &d1Lim, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiTempD0", REG_DWORD, &t0, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiTempD1", REG_DWORD, &t1, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiTempGpu", REG_DWORD, &t2, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiTempSoc", REG_DWORD, &t3, sizeof(ULONG));
    ULONG pv = (ULONG)Sm.PsciVersion, pf = (ULONG)Sm.PsciSuspendFeatures, ps = (ULONG)Sm.PsciSetModeFeatures;
    ULONG po = (ULONG)Sm.PsciOsiResult, poe = Sm.PsciOsiEnabled ? 1u : 0u;
    ULONG retOn = (ULONG)InterlockedCompareExchange(&Sm.Retention, 0, 0);
    ULONG idleLv = (ULONG)InterlockedCompareExchange(&Sm.IdleMaxLevel, 0, 0);
    ULONG llccOk = Sm.LlccIslandOk ? 1u : 0u;
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiPsciVersion", REG_DWORD, &pv, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiPsciFeatures", REG_DWORD, &pf, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiPsciSetMode", REG_DWORD, &ps, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiPsciOsiRes", REG_DWORD, &po, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiPsciOsiOn", REG_DWORD, &poe, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiRetentionOn", REG_DWORD, &retOn, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiIdleActiveLv", REG_DWORD, &idleLv, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiLlccRes", REG_DWORD, &Sm.LlccReserved, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiLlccBonus", REG_DWORD, &Sm.LlccBonus, sizeof(ULONG));
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiLlccOk", REG_DWORD, &llccOk, sizeof(ULONG));
    ULONGLONG idlePack[12];
    for (ULONG i = 0; i < 4; i++) {
        idlePack[i] = (ULONGLONG)InterlockedCompareExchange64(&Sm.IdleEntries[i], 0, 0);
        idlePack[4 + i] = (ULONGLONG)(ULONG)InterlockedCompareExchange(&Sm.IdleDenied[i], 0, 0);
        idlePack[8 + i] = (ULONGLONG)(ULONG)InterlockedCompareExchange(&Sm.IdleRejected[i], 0, 0);
    }
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiIdleStats", REG_BINARY, idlePack, sizeof(idlePack));
    if (Sm.AopStats) {
        ULONGLONG aopPack[9];
        for (ULONG r = 0; r < 3; r++) {
            volatile ULONG *rec = (volatile ULONG *)(Sm.AopStats + SM_AOP_STATS_OFFSET + r * 32u);
            aopPack[r * 3 + 0] = (ULONGLONG)rec[0]; /* ASCII tag: aosd / cxsd / ddr */
            aopPack[r * 3 + 1] = (ULONGLONG)rec[1]; /* count */
            aopPack[r * 3 + 2] = SmReadReg64(rec + 6) / 19200ULL; /* accumulated ms */
        }
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"qcom_cpupwr", L"ErhaiAopStats", REG_BINARY, aopPack, sizeof(aopPack));
    }
}

static VOID SmPollPrimeIdleReg(VOID) {
    LONG curLv = InterlockedCompareExchange(&Sm.IdleMaxLevel, 0, 0);
    LONG nextLv = SmReadIdleLevelReg(curLv);
    if (nextLv >= 3 && !Sm.LlccIslandOk) nextLv = 2;
    if (nextLv >= 2 && !Sm.PsciOsiEnabled) nextLv = 1;
    if (nextLv != curLv) {
        InterlockedExchange(&Sm.IdleMaxLevel, nextLv);
    }
}

VOID SmGicrWakeCore(ULONG core) {
    if (core >= 8 || !Sm.Gicr[core]) return;
    volatile ULONG *waker = (volatile ULONG *)(Sm.Gicr[core] + SM_GICR_WAKER);
    ULONG v = *waker;
    if (v & 2u) {
        *waker = v & ~2u;
        __dsb(_ARM64_BARRIER_SY);
        for (ULONG t = 0; t < 100000u; t++) {
            if (!(*waker & 4u)) break;
        }
        InterlockedIncrement((volatile LONG *)&Sm.GicrWakeFixes);
    }
}

static BOOLEAN SmGicrWakeAll(BOOLEAN recordBoot) {
    ULONG maskBefore = 0, maskAfter = 0;
    BOOLEAN fixed = FALSE;
    for (ULONG c = 0; c < 8; c++) {
        if (!Sm.Gicr[c]) continue;
        volatile ULONG *waker = (volatile ULONG *)(Sm.Gicr[c] + SM_GICR_WAKER);
        ULONG v = *waker;
        if (v & 2u) {
            maskBefore |= (1u << c);
            *waker = v & ~2u;
            __dsb(_ARM64_BARRIER_SY);
            for (ULONG t = 0; t < 100000u; t++) {
                if (!(*waker & 4u)) break;
            }
            Sm.GicrWakeFixes++;
            fixed = TRUE;
        }
        if (*waker & 2u) maskAfter |= (1u << c);
    }
    if (recordBoot) Sm.GicrBootMask = maskBefore;
    Sm.GicrLastMask = maskAfter;
    return fixed;
}

static VOID SmGicrInitialize(VOID) {
    for (ULONG c = 0; c < 8; c++) {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)(SM_GICR_BASE + (ULONGLONG)c * SM_GICR_STRIDE);
        Sm.Gicr[c] = (PUCHAR)MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    SmGicrWakeAll(TRUE);
}

static VOID SmGicrClose(VOID) {
    for (ULONG c = 0; c < 8; c++) {
        if (Sm.Gicr[c]) {
            MmUnmapIoSpace(Sm.Gicr[c], 0x1000);
            Sm.Gicr[c] = NULL;
        }
    }
}

static ULONG SmComputeTarget(ULONG domain, LONGLONG now) {
    ULONG req = (ULONG)InterlockedCompareExchange(&Sm.Requested[domain], 0, 0);
    LONGLONG boostUntil = InterlockedCompareExchange64(&Sm.InputBoostUntil, 0, 0);
    if (boostUntil > now && kBoostLevel[domain] > req) {
        req = kBoostLevel[domain];
    }
    ULONG ceil = SmEffectiveCeiling(domain);
    return (req < ceil) ? req : ceil;
}

VOID SmRequestLevel(ULONG domain, ULONG level) {
    LONG prev = InterlockedExchange(&Sm.Requested[domain], (LONG)level);
    if (Sm.Stopping || Sm.Fault || Sm.RegisteredMask != 255) return;
    if (Sm.Fast[domain].Available) {
        ULONG target = SmComputeTarget(domain, (LONGLONG)KeQueryInterruptTime());
        if ((LONG)target != InterlockedCompareExchange(&Sm.Applied[domain], 0, 0)) {
            SmScmiSetFast(domain, target);
        }
        return;
    }
    if (prev != (LONG)level && KeGetCurrentIrql() <= DISPATCH_LEVEL) {
        KeSetEvent(&Sm.Wake, 0, FALSE);
    }
}

/* 100ms Touch/Input Boost 跨驱动回调 (\Callback\ErhaiInputBoost) */
static VOID SmInputBoostCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    UNREFERENCED_PARAMETER(CallbackContext);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    if (Sm.Stopping || Sm.Fault || Sm.RegisteredMask != 255) return;

    LONGLONG now = (LONGLONG)KeQueryInterruptTime();
    LONGLONG until = now + (LONGLONG)SM_INPUT_BOOST_100NS;
    for (;;) {
        LONGLONG cur = InterlockedCompareExchange64(&Sm.InputBoostUntil, 0, 0);
        if (cur >= until) break;
        if (InterlockedCompareExchange64(&Sm.InputBoostUntil, until, cur) == cur) break;
    }

    BOOLEAN needWake = FALSE;
    for (ULONG d = 0; d < 2; d++) {
        ULONG target = SmComputeTarget(d, now);
        LONG applied = InterlockedCompareExchange(&Sm.Applied[d], 0, 0);
        if ((LONG)target > applied) {
            if (Sm.Fast[d].Available) {
                SmScmiSetFast(d, target);
            } else {
                needWake = TRUE;
            }
        }
    }
    if ((needWake || Sm.Fast[0].Available || Sm.Fast[1].Available) && KeGetCurrentIrql() <= DISPATCH_LEVEL) {
        KeSetEvent(&Sm.Wake, 0, FALSE);
    }
}

static VOID SmDisplayPowerCallback(PVOID CallbackContext, PVOID Argument1, PVOID Argument2) {
    UNREFERENCED_PARAMETER(CallbackContext);
    UNREFERENCED_PARAMETER(Argument2);
    LONG off = (Argument1 == NULL) ? 1L : 0L;
    LONG prev = InterlockedExchange(&Sm.DisplayOff, off);
    if (prev != off && !Sm.Stopping && KeGetCurrentIrql() <= DISPATCH_LEVEL) {
        KeSetEvent(&Sm.Wake, 0, FALSE);
    }
}

static VOID Worker(PVOID context) {
    LARGE_INTEGER timeout;
    PLARGE_INTEGER wait = NULL;
    ULONGLONG lastThermal = 0;
    ULONGLONG lastHwPoll = 0;
    ULONGLONG lastTelemetry = 0;
    UNREFERENCED_PARAMETER(context);
    for (;;) {
        KeWaitForSingleObject(&Sm.Wake, Executive, KernelMode, FALSE, wait);
        wait = NULL;
        if (Sm.Stopping) break;
        if (Sm.RegisteredMask != 255 || Sm.Fault) continue;

        ULONGLONG now = KeQueryInterruptTime();
        if (now - lastThermal >= DVFS_SAMPLE_100NS || !Sm.GicrDiagWritten) {
            if (now - lastThermal >= DVFS_SAMPLE_100NS) {
                SmThermalUpdate();
                lastThermal = now;
            }
            BOOLEAN fixed = SmGicrWakeAll(FALSE);
            if (fixed || !Sm.GicrDiagWritten) {
                SmGicrWriteDiag();
                Sm.GicrDiagWritten = TRUE;
            }
        }

        for (ULONG d = 0; d < 2; d++) {
            ULONG target = SmComputeTarget(d, (LONGLONG)now);
            if ((LONG)target == InterlockedCompareExchange(&Sm.Applied[d], 0, 0)) continue;
            if (!NT_SUCCESS(SmScmiSet(d, target))) InterlockedExchange(&Sm.Fault, 1);
        }
        if (Sm.Fault) break;

        BOOLEAN dispOff = (InterlockedCompareExchange(&Sm.DisplayOff, 0, 0) != 0);
        ULONGLONG hwInterval = dispOff ? 10000000ULL : 500000ULL;
        ULONGLONG telInterval = dispOff ? 20000000ULL : 5000000ULL;

        /* 亮屏每 50ms / 息屏每 1000ms 读取真实硬件 PLL P-State，避免息屏频繁捅醒 CPU 集群 */
        if (now - lastHwPoll >= hwInterval) {
            for (ULONG d = 0; d < 2; d++) {
                ULONG hwLv = 0;
                if (NT_SUCCESS(SmScmiGetHwLevel(d, &hwLv))) {
                    InterlockedExchange(&Sm.HwLevel[d], (LONG)hwLv);
                }
                LONG fg = SmScmiReadFastGet(d);
                if (fg >= 0 && fg < SM_LEVEL_COUNT) {
                    InterlockedExchange(&Sm.FastGetLevel[d], fg);
                }
            }
            lastHwPoll = now;
        }

        /* 亮屏每 500ms / 息屏每 2000ms 刷新注册表实时遥测与热开关 */
        if (now - lastTelemetry >= telInterval) {
            SmWriteTelemetry();
            SmPollPrimeIdleReg();
            lastTelemetry = now;
        }

        LONGLONG boostUntil = InterlockedCompareExchange64(&Sm.InputBoostUntil, 0, 0);
        LONGLONG baseWait = dispOff ? 10000000LL : 500000LL; /* 息屏 1000ms 让集群长驻 cl5，亮屏 50ms 敏捷巡检 */
        if (boostUntil > (LONGLONG)now) {
            LONGLONG rem = boostUntil - (LONGLONG)now + 10000LL;
            if (rem < baseWait) baseWait = rem;
        }
        timeout.QuadPart = -baseWait;
        wait = &timeout;
    }
    for (ULONG d = 0; d < 2; d++) {
        if (Sm.Applied[d] != 0) SmScmiSet(d, 0);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- 标准 WDM PnP / Power 支持：彻底消除 ROOT\QCOM_CPUPWR 的 DN_LEGACY_DRIVER (Degraded) ---- */
static BOOLEAN IsFdo(PDEVICE_OBJECT device) {
    if (!device || device == Sm.ControlDevice || !device->DeviceExtension) return FALSE;
    return ((SM_FDO_EXT *)device->DeviceExtension)->Magic == SM_FDO_MAGIC;
}

static NTSTATUS ForwardSyncCompletion(PDEVICE_OBJECT DevObj, PIRP Irp, PVOID Ctx) {
    UNREFERENCED_PARAMETER(DevObj);
    if (Irp->PendingReturned) KeSetEvent((PKEVENT)Ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS ForwardIrpSync(PDEVICE_OBJECT Lower, PIRP Irp) {
    KEVENT ev;
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, ForwardSyncCompletion, &ev, TRUE, TRUE, TRUE);
    NTSTATUS st = IoCallDriver(Lower, Irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
        st = Irp->IoStatus.Status;
    }
    return st;
}

static NTSTATUS SmAddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo) {
    PDEVICE_OBJECT fdo = NULL;
    NTSTATUS st = IoCreateDevice(DriverObject, sizeof(SM_FDO_EXT), NULL,
                                 FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &fdo);
    if (!NT_SUCCESS(st)) return st;

    SM_FDO_EXT *ext = (SM_FDO_EXT *)fdo->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Magic = SM_FDO_MAGIC;
    ext->Pdo = Pdo;
    ext->Lower = IoAttachDeviceToDeviceStack(fdo, Pdo);
    if (!ext->Lower) {
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    fdo->Flags |= DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS SmPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    if (!IsFdo(DeviceObject)) {
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    SM_FDO_EXT *ext = (SM_FDO_EXT *)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st;

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        st = ForwardIrpSync(ext->Lower, Irp);
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;

    case IRP_MN_QUERY_PNP_DEVICE_STATE:
        st = ForwardIrpSync(ext->Lower, Irp);
        if (NT_SUCCESS(st)) {
            Irp->IoStatus.Information |= PNP_DEVICE_NOT_DISABLEABLE;
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;

    case IRP_MN_QUERY_CAPABILITIES:
        st = ForwardIrpSync(ext->Lower, Irp);
        if (NT_SUCCESS(st) && sp->Parameters.DeviceCapabilities.Capabilities) {
            sp->Parameters.DeviceCapabilities.Capabilities->Removable = FALSE;
            sp->Parameters.DeviceCapabilities.Capabilities->SurpriseRemovalOK = FALSE;
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;

    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
        Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_UNSUCCESSFUL;

    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->Lower, Irp);

    case IRP_MN_REMOVE_DEVICE:
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        st = IoCallDriver(ext->Lower, Irp);
        IoDetachDevice(ext->Lower);
        IoDeleteDevice(DeviceObject);
        return st;

    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->Lower, Irp);
    }
}

static NTSTATUS SmPower(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    if (!IsFdo(DeviceObject)) {
        PoStartNextPowerIrp(Irp);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    SM_FDO_EXT *ext = (SM_FDO_EXT *)DeviceObject->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->Lower, Irp);
}

static NTSTATUS Shutdown(PDEVICE_OBJECT device, PIRP irp) {
    UNREFERENCED_PARAMETER(device);
    InterlockedExchange(&Sm.Stopping, 1);
    KeSetEvent(&Sm.Wake, 0, FALSE);
    if (Sm.Thread) {
        LARGE_INTEGER to;
        to.QuadPart = -30000000LL; /* 3s 保护防阻塞关机 */
        KeWaitForSingleObject(Sm.Thread, Executive, KernelMode, FALSE, &to);
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IoCompleteRequest(irp, 0);
    return STATUS_SUCCESS;
}

static VOID Unload(PDRIVER_OBJECT driver) {
    UNREFERENCED_PARAMETER(driver);
    InterlockedExchange(&Sm.Stopping, 1);
    if (Sm.DisplayPwrCbReg) { ExUnregisterCallback(Sm.DisplayPwrCbReg); Sm.DisplayPwrCbReg = NULL; }
    if (Sm.DisplayPwrCb) { ObDereferenceObject(Sm.DisplayPwrCb); Sm.DisplayPwrCb = NULL; }
    if (Sm.BoostCbReg) { ExUnregisterCallback(Sm.BoostCbReg); Sm.BoostCbReg = NULL; }
    if (Sm.BoostCbObj) { ObDereferenceObject(Sm.BoostCbObj); Sm.BoostCbObj = NULL; }
    KeSetEvent(&Sm.Wake, 0, FALSE);
    if (Sm.Thread) {
        LARGE_INTEGER to;
        to.QuadPart = -30000000LL;
        KeWaitForSingleObject(Sm.Thread, Executive, KernelMode, FALSE, &to);
        ObDereferenceObject(Sm.Thread);
        Sm.Thread = NULL;
    }
    if (Sm.ShutdownRegistered && Sm.ControlDevice) {
        IoUnregisterShutdownNotification(Sm.ControlDevice);
        Sm.ShutdownRegistered = FALSE;
    }
    if (Sm.ControlDevice) {
        IoDeleteDevice(Sm.ControlDevice);
        Sm.ControlDevice = NULL;
    }
    SmScmiClose();
    SmThermalClose();
    SmGicrClose();
    SmPmClose();
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path) {
    UNREFERENCED_PARAMETER(path);
    ULONG midr = (ULONG)_ReadStatusReg(ARM64_SYSREG(3, 0, 0, 0, 0));
    if ((midr != 0x513f0014 && midr != 0x514f0014) || KeQueryActiveProcessorCountEx(0) != 8)
        return STATUS_NOT_SUPPORTED;

    KeInitializeEvent(&Sm.Wake, SynchronizationEvent, FALSE);
    for (ULONG c = 0; c < 8; c++) Sm.Core[c].Number = c;

    driver->DriverExtension->AddDevice = SmAddDevice;
    driver->MajorFunction[IRP_MJ_PNP] = SmPnp;
    driver->MajorFunction[IRP_MJ_POWER] = SmPower;
    driver->MajorFunction[IRP_MJ_SHUTDOWN] = Shutdown;

    SmThermalInitialize();
    SmGicrInitialize();
    SmPmProbe();

    NTSTATUS status = SmScmiInitialize();
    if (!NT_SUCCESS(status)) goto fail;
    SmThermalUpdate();

    PDEVICE_OBJECT device = NULL;
    HANDLE thread = NULL;
    status = IoCreateDevice(driver, 0, NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &device);
    if (!NT_SUCCESS(status)) goto fail;
    Sm.ControlDevice = device;
    status = IoRegisterShutdownNotification(device);
    if (!NT_SUCCESS(status)) goto fail;
    Sm.ShutdownRegistered = TRUE;

    /* 注册跨驱动 100ms Touch/Input Boost 回调 */
    {
        UNICODE_STRING cbName;
        OBJECT_ATTRIBUTES cbOa;
        RtlInitUnicodeString(&cbName, L"\\Callback\\ErhaiInputBoost");
        InitializeObjectAttributes(&cbOa, &cbName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        if (NT_SUCCESS(ExCreateCallback(&Sm.BoostCbObj, &cbOa, TRUE, TRUE))) {
            Sm.BoostCbReg = ExRegisterCallback(Sm.BoostCbObj, SmInputBoostCallback, NULL);
        }
    }
    /* 注册跨驱动息屏/亮屏回调 (\Callback\ErhaiDisplayPower) 以放宽息屏轮询 */
    {
        UNICODE_STRING dpName;
        OBJECT_ATTRIBUTES dpOa;
        RtlInitUnicodeString(&dpName, L"\\Callback\\ErhaiDisplayPower");
        InitializeObjectAttributes(&dpOa, &dpName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        if (NT_SUCCESS(ExCreateCallback(&Sm.DisplayPwrCb, &dpOa, TRUE, TRUE))) {
            Sm.DisplayPwrCbReg = ExRegisterCallback(Sm.DisplayPwrCb, SmDisplayPowerCallback, NULL);
        }
    }

    status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, Worker, NULL);
    if (!NT_SUCCESS(status)) goto fail;
    status = ObReferenceObjectByHandle(thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Sm.Thread, NULL);
    if (!NT_SUCCESS(status)) {
        InterlockedExchange(&Sm.Stopping, 1);
        KeSetEvent(&Sm.Wake, 0, FALSE);
        ZwWaitForSingleObject(thread, FALSE, NULL);
        ZwClose(thread);
        goto fail;
    }
    ZwClose(thread);

    PEP_INFORMATION info = { 0 };
    PEP_KERNEL_INFORMATION kernel = { 0 };
    info.Version = PEP_INFORMATION_VERSION;
    info.Size = sizeof(info);
    info.AcceptDeviceNotification = SmDeviceNotification;
    info.AcceptProcessorNotification = SmProcessorNotification;
    kernel.Version = PEP_KERNEL_INFORMATION_VERSION;
    kernel.Size = sizeof(kernel);
    status = PoFxRegisterPlugin(&info, &kernel);
    if (!NT_SUCCESS(status)) goto fail;

    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;

fail:
    Unload(driver);
    return status;
}
