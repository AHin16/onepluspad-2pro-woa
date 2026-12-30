#include "cpupower.h"
#include "tsens.h"

/* SM8750 TSENS0..3 映射与 erhai-v1.0.2 step_wise 闭环温控：
 *  - TSENS0 (0x0c228000) s1..12 -> CPU Domain 0 (Silver/Gold 6核)
 *  - TSENS1 (0x0c229000) s1..4  -> CPU Domain 1 (Prime 2核)
 *  - TSENS2 (0x0c22a000) s1..8  -> GPU 结温监控
 *  - TSENS3 (0x0c22b000) s0..8  -> 全芯片 125°C Critical 保护
 *  - CPU 阈值：118°C 触发逐档降频，110°C 迟滞逐档恢复（250ms 周期）；125°C 硬件安全急降 0 档
 */
static const ULONGLONG kTsensBase[4] = {
    0x0c228000ULL, 0x0c229000ULL, 0x0c22a000ULL, 0x0c22b000ULL
};
static const ULONG kTsensStart[4] = { 1u, 1u, 1u, 0u };
static const ULONG kTsensEnd[4]   = { 12u, 4u, 8u, 8u };

#define SM_CPU_PASSIVE_DC    1200   /* 120.0 °C 激进跑分温控墙 (deci-C) */
#define SM_CPU_HYST_DC       1140   /* 114.0 °C 快速迟滞释放 */
#define SM_CPU_CRIT_DC       1250   /* 125.0 °C 硬件安全熔断红线 */
#define SM_THERMAL_STEP_100NS 1500000ULL /* 150 ms 快速回升步进 */

/* Linux tsens_read_temp 3 次重读校验，消除硬件刷新瞬间 VALID 位拉低引发的误读 */
static BOOLEAN ReadTsensSensor(PUCHAR base, ULONG idx, LONG *outDeciC) {
    ULONG off = 0xa0u + 4u * idx;
    ULONG r0 = READ_REGISTER_ULONG((PULONG)(base + off));
    if (r0 != MAXULONG && (r0 & 0x200000u)) {
        LONG v = (LONG)(r0 << 20) >> 20;
        if (v >= -400 && v <= 2000) { *outDeciC = v; return TRUE; }
    }
    ULONG r1 = READ_REGISTER_ULONG((PULONG)(base + off));
    if (r1 != MAXULONG && ((r1 & 0x200000u) || r1 == r0)) {
        LONG v = (LONG)(r1 << 20) >> 20;
        if (v >= -400 && v <= 2000) { *outDeciC = v; return TRUE; }
    }
    ULONG r2 = READ_REGISTER_ULONG((PULONG)(base + off));
    if (r2 != MAXULONG && ((r2 & 0x200000u) || r2 == r1)) {
        LONG v = (LONG)(r2 << 20) >> 20;
        if (v >= -400 && v <= 2000) { *outDeciC = v; return TRUE; }
    }
    return FALSE;
}

static VOID QueryCpuTsens(PVOID context, PVOID result, PVOID data) {
    UNREFERENCED_PARAMETER(context);
    TSENS_PEAKS *peaks = (TSENS_PEAKS *)result;
    if (!peaks) return;
    peaks->Cpu[0] = TsensScan(Sm.Thermal[0], 14, 14, (LONG *)data, NULL);
    peaks->Cpu[1] = TsensScan(Sm.Thermal[1], 6, 6, data ? ((LONG *)data + 15) : NULL, NULL);
}

VOID SmThermalInitialize(VOID) {
    for (ULONG i = 0; i < 4; i++) {
        Sm.TemperatureLast[i] = MINLONG;
        PHYSICAL_ADDRESS p;
        p.QuadPart = (LONGLONG)kTsensBase[i];
        Sm.Thermal[i] = (PUCHAR)MmMapIoSpaceEx(p, PAGE_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    }
    for (ULONG d = 0; d < 2; d++) {
        Sm.TemperatureAverage[d] = MINLONG;
        Sm.ThermalLimit[d] = SM_LEVEL_COUNT - 1;
        Sm.ThermalAt[d] = 0;
    }
    Sm.CpuNotifiedTemp = MINLONG;
    if (NT_SUCCESS(TsensChannel(&Sm.TsensCbObj))) {
        Sm.TsensCbReg = ExRegisterCallback(Sm.TsensCbObj, QueryCpuTsens, NULL);
    }
    TsensEvents(&Sm.ThermalEvents);
}

VOID SmThermalClose(VOID) {
    if (Sm.ThermalEvents) {
        ObDereferenceObject(Sm.ThermalEvents);
        Sm.ThermalEvents = NULL;
    }
    if (Sm.TsensCbReg) {
        ExUnregisterCallback(Sm.TsensCbReg);
        Sm.TsensCbReg = NULL;
    }
    if (Sm.TsensCbObj) {
        ObDereferenceObject(Sm.TsensCbObj);
        Sm.TsensCbObj = NULL;
    }
    for (ULONG i = 0; i < 4; i++) {
        if (Sm.Thermal[i]) {
            MmUnmapIoSpace(Sm.Thermal[i], PAGE_SIZE);
            Sm.Thermal[i] = NULL;
        }
    }
}

VOID SmThermalUpdate(VOID) {
    ULONGLONG now = KeQueryInterruptTime();
    LONG maxAll = MINLONG;
    LONG bankMax[4] = { MINLONG, MINLONG, MINLONG, MINLONG };

    for (ULONG b = 0; b < 4; b++) {
        if (!Sm.Thermal[b]) continue;
        for (ULONG i = kTsensStart[b]; i <= kTsensEnd[b]; i++) {
            LONG v = 0;
            if (ReadTsensSensor(Sm.Thermal[b], i, &v)) {
                if (v > bankMax[b]) bankMax[b] = v;
                if (v > maxAll) maxAll = v;
            }
        }
        if (bankMax[b] != MINLONG) {
            InterlockedExchange(&Sm.TemperatureLast[b], bankMax[b]);
        }
    }

    {
        LONG cpuPeak = (bankMax[0] == MINLONG) ? bankMax[1]
                     : (bankMax[1] == MINLONG ? bankMax[0] : max(bankMax[0], bankMax[1]));
        if (cpuPeak != MINLONG &&
            (Sm.CpuNotifiedTemp == MINLONG ||
             cpuPeak - Sm.CpuNotifiedTemp >= 5 ||
             Sm.CpuNotifiedTemp - cpuPeak >= 5)) {
            Sm.CpuNotifiedTemp = cpuPeak;
            TsensSignal(Sm.ThermalEvents, CpuChanged);
        }
    }

    BOOLEAN critical = (maxAll != MINLONG && maxAll >= SM_CPU_CRIT_DC);

    for (ULONG d = 0; d < 2; d++) {
        LONG temperature = bankMax[d];
        if (temperature == MINLONG) {
            /* 单次采样失效保留上一次有效限频，避免错误将 CPU 锁死在最低档 */
            if (critical) {
                InterlockedExchange(&Sm.ThermalLimit[d], 0);
                Sm.ThermalAt[d] = now;
            }
            continue;
        }
        LONG average = DvfsTemperatureAverage(Sm.TemperatureAverage[d], temperature);
        InterlockedExchange(&Sm.TemperatureAverage[d], average);

        ULONG limit = (ULONG)InterlockedCompareExchange(&Sm.ThermalLimit[d], 0, 0);
        if (critical || temperature >= SM_CPU_CRIT_DC) {
            limit = 0;
            Sm.ThermalAt[d] = now;
        } else if (temperature >= SM_CPU_PASSIVE_DC || (average / 8) >= SM_CPU_PASSIVE_DC) {
            if (limit > 0 && (!Sm.ThermalAt[d] || now - Sm.ThermalAt[d] >= SM_THERMAL_STEP_100NS)) {
                limit--;
                Sm.ThermalAt[d] = now;
            }
        } else if (temperature <= SM_CPU_HYST_DC && (average / 8) <= SM_CPU_HYST_DC) {
            if (limit < SM_LEVEL_COUNT - 1 && (!Sm.ThermalAt[d] || now - Sm.ThermalAt[d] >= SM_THERMAL_STEP_100NS)) {
                limit++;
                Sm.ThermalAt[d] = now;
            }
        }
        InterlockedExchange(&Sm.ThermalLimit[d], (LONG)limit);
    }
}

ULONG SmEffectiveCeiling(ULONG domain) {
    if (domain >= 2 || Sm.Fault) return 0;
    return (ULONG)InterlockedCompareExchange(&Sm.ThermalLimit[domain], 0, 0);
}
