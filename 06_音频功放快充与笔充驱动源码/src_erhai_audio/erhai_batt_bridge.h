#pragma once
#include <ntddk.h>

/* 音频枢纽驱动 (sia9177.sys) 通过 ADSP PMIC_RTR_ADSP_APPS GLINK 读取 OPLUS 电池状态后，
 * 使用此内部 IOCTL 将实时电池快照推送给一加 Pad 2 Pro 电池驱动 (erhai_batt.sys)。 */
#define ERHAI_BATT_PUSH CTL_CODE(FILE_DEVICE_BATTERY, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define ERHAI_BATT_MAX_AGE_MS 15000ull

typedef struct _ERHAI_BATT_SNAPSHOT {
    ULONGLONG SampleTimeMs;
    ULONG Valid;
    ULONG Online;             /* USB / 充电器在线 */
    ULONG Status;             /* Linux POWER_SUPPLY_STATUS: 1=Charging, 2=Discharging, 3=NotCharging, 4=Full */
    ULONG Present;            /* 电池在位 */
    ULONG CapacityHundredths; /* 0..10000 (百分之一百分点) */
    ULONG VoltageUv;          /* 电池电压 uV */
    LONG  CurrentUa;          /* 电池电流 uA (OPLUS: 放电为正, 充电为负) */
    LONG  TempHundredthsC;    /* 电池温度 0.01 C */
    ULONG DesignUah;          /* 设计容量 uAh */
    ULONG FullUah;            /* 充满容量 uAh */
    ULONG ChargeCounterUah;   /* 当前剩余电荷量 uAh */
    ULONG Cycles;             /* 循环次数 */
    ULONG UsbVoltageUv;       /* USB 输入电压 uV */
    ULONG UsbCurrentUa;       /* USB 输入电流 uA */
    ULONG Reserved;
} ERHAI_BATT_SNAPSHOT;
