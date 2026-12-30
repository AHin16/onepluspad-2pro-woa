/* 一加 Pad 2 Pro (erhai) 电池类小端口回调（将 OPLUS ADSP PMIC GLINK 快照转换为 Windows battc 指标） */
#include "battery.h"

/* 一加 Pad 2 Pro 电池标称：12140 mAh 典型值 / 3.91V 单串等效（约 47.4 Wh = 47400 mWh）。
 * 优先采用 ADSP 实时上报的 DesignUah / FullUah 与 VoltageUv 折算 mWh，
 * 若 ADSP 偶发返回异常值（超出 20000..65000 mWh 合理范围，例如误报 3533 mWh）则自动回退标称值。 */
#define BAT_DEFAULT_MWH         47400u
#define BAT_MIN_VALID_MWH       20000u
#define BAT_MAX_VALID_MWH       65000u

static ULONG ErhaiComputeNominalMv(const ERHAI_BATT_SNAPSHOT *S) {
    ULONG vMv = S->VoltageUv / 1000u;
    if (vMv >= 6000u && vMv <= 10000u) return 7740u; /* 双电芯串联 */
    return 3910u; /* 单电芯并联 */
}

static ULONG ErhaiDesignMwh(const ERHAI_BATT_SNAPSHOT *S) {
    ULONG nom = ErhaiComputeNominalMv(S);
    ULONG uah = S->DesignUah ? S->DesignUah : (S->FullUah ? S->FullUah : 12140000u);
    ULONG mwh = (ULONG)(((ULONGLONG)uah * nom) / 1000000ULL);
    if (mwh < BAT_MIN_VALID_MWH || mwh > BAT_MAX_VALID_MWH) return BAT_DEFAULT_MWH;
    return mwh;
}

static ULONG ErhaiFullMwh(const ERHAI_BATT_SNAPSHOT *S) {
    ULONG nom = ErhaiComputeNominalMv(S);
    ULONG uah = S->FullUah ? S->FullUah : (S->DesignUah ? S->DesignUah : 12140000u);
    ULONG mwh = (ULONG)(((ULONGLONG)uah * nom) / 1000000ULL);
    if (mwh < BAT_MIN_VALID_MWH || mwh > BAT_MAX_VALID_MWH) return ErhaiDesignMwh(S);
    return mwh;
}

static NTSTATUS BatQueryTag(_In_ PVOID Context, _Out_ PULONG BatteryTag) {
    ERHAI_BATT_SNAPSHOT S;
    BatSnapshotGet((PBAT_DEVICE)Context, &S);
    *BatteryTag = S.Valid ? BAT_BATTERY_TAG : 0;
    return S.Valid ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

static NTSTATUS BatQueryStatus(_In_ PVOID Context, _In_ ULONG BatteryTag, _Out_ PBATTERY_STATUS Status) {
    UNREFERENCED_PARAMETER(BatteryTag);
    ERHAI_BATT_SNAPSHOT S;
    RtlZeroMemory(Status, sizeof(*Status));
    BatSnapshotGet((PBAT_DEVICE)Context, &S);

    Status->PowerState = S.Online ? BATTERY_POWER_ON_LINE : 0;
    if (!S.Valid) {
        Status->Capacity = BATTERY_UNKNOWN_CAPACITY;
        Status->Rate = BATTERY_UNKNOWN_CURRENT;
        return STATUS_SUCCESS;
    }

    ULONG fullMwh = ErhaiFullMwh(&S);
    ULONG capPct100 = S.CapacityHundredths > 10000u ? 10000u : S.CapacityHundredths;
    Status->Capacity = (ULONG)(((ULONGLONG)fullMwh * capPct100) / 10000ULL);
    Status->Voltage = S.VoltageUv / 1000u;

    /* Windows Rate 单位 mW：充电为正，放电为负（与 OPLUS CurrentUa 符号相反）。
     * 严格按实时电流方向对齐 PowerState 与 Rate 符号，杜绝 Charging=True 却报高额 DischargeRate 的矛盾。 */
    LONGLONG powerMw = -((LONGLONG)S.CurrentUa * (LONGLONG)Status->Voltage) / 1000000LL;
    if (S.CurrentUa < -50000L) {
        Status->PowerState |= BATTERY_CHARGING;
        Status->Rate = (LONG)(powerMw > 0 ? powerMw : 0);
    } else if (S.CurrentUa > 50000L) {
        Status->PowerState |= BATTERY_DISCHARGING;
        Status->Rate = (LONG)(powerMw < 0 ? powerMw : 0);
    } else if (S.Status == 1u && S.CapacityHundredths < 9900u) {
        Status->PowerState |= BATTERY_CHARGING;
        Status->Rate = (LONG)(powerMw > 0 ? powerMw : 0);
    } else {
        Status->Rate = 0;
    }
    if (S.CapacityHundredths <= 500u) {
        Status->PowerState |= BATTERY_CRITICAL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS BatQueryInformation(
    _In_ PVOID Context, _In_ ULONG BatteryTag, _In_ BATTERY_QUERY_INFORMATION_LEVEL Level,
    _In_ LONG AtRate, _Out_writes_bytes_to_(BufferLength, *ReturnedLength) PVOID Buffer,
    _In_ ULONG BufferLength, _Out_ PULONG ReturnedLength)
{
    static const WCHAR DeviceName[] = BAT_DEVICE_NAME;
    static const WCHAR Manufacturer[] = L"OnePlus";
    static const WCHAR UniqueId[] = L"ACPI\\HMRB0001\\0";
    static const WCHAR SerialNum[] = L"ERHAI-8750";
    ERHAI_BATT_SNAPSHOT S;
    UNREFERENCED_PARAMETER(BatteryTag);
    UNREFERENCED_PARAMETER(AtRate);

    *ReturnedLength = 0;
    BatSnapshotGet((PBAT_DEVICE)Context, &S);
    if (!S.Valid) return STATUS_NO_SUCH_DEVICE;

    switch (Level) {
    case BatteryInformation: {
        if (BufferLength < sizeof(BATTERY_INFORMATION)) return STATUS_BUFFER_TOO_SMALL;
        PBATTERY_INFORMATION Info = (PBATTERY_INFORMATION)Buffer;
        RtlZeroMemory(Info, sizeof(*Info));
        Info->Capabilities = BATTERY_SYSTEM_BATTERY;
        Info->Technology = 1;
        Info->Chemistry[0] = 'L'; Info->Chemistry[1] = 'I'; Info->Chemistry[2] = 'O'; Info->Chemistry[3] = 'N';
        Info->DesignedCapacity = ErhaiDesignMwh(&S);
        Info->FullChargedCapacity = ErhaiFullMwh(&S);
        Info->DefaultAlert1 = Info->DesignedCapacity / 10;
        Info->DefaultAlert2 = Info->DesignedCapacity / 20;
        Info->CycleCount = S.Cycles;
        *ReturnedLength = sizeof(*Info);
        return STATUS_SUCCESS;
    }
    case BatteryGranularityInformation: {
        if (BufferLength < sizeof(BATTERY_REPORTING_SCALE)) return STATUS_BUFFER_TOO_SMALL;
        PBATTERY_REPORTING_SCALE Scale = (PBATTERY_REPORTING_SCALE)Buffer;
        Scale->Granularity = 1;
        Scale->Capacity = ErhaiFullMwh(&S);
        *ReturnedLength = sizeof(*Scale);
        return STATUS_SUCCESS;
    }
    case BatteryTemperature: {
        if (BufferLength < sizeof(ULONG)) return STATUS_BUFFER_TOO_SMALL;
        LONG deciK = 2732 + S.TempHundredthsC / 10;
        *(PULONG)Buffer = (ULONG)(deciK > 0 ? deciK : 2982);
        *ReturnedLength = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    case BatteryEstimatedTime: {
        if (BufferLength < sizeof(ULONG)) return STATUS_BUFFER_TOO_SMALL;
        *(PULONG)Buffer = BATTERY_UNKNOWN_TIME;
        *ReturnedLength = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    case BatteryManufactureDate: {
        if (BufferLength < sizeof(BATTERY_MANUFACTURE_DATE)) return STATUS_BUFFER_TOO_SMALL;
        PBATTERY_MANUFACTURE_DATE Date = (PBATTERY_MANUFACTURE_DATE)Buffer;
        Date->Day = 1;
        Date->Month = 1;
        Date->Year = 2025;
        *ReturnedLength = sizeof(*Date);
        return STATUS_SUCCESS;
    }
    case BatteryDeviceName:
    case BatteryManufactureName:
    case BatteryUniqueID:
    case BatterySerialNumber: {
        const WCHAR *val = Level == BatteryDeviceName ? DeviceName :
                           Level == BatteryManufactureName ? Manufacturer :
                           Level == BatteryUniqueID ? UniqueId : SerialNum;
        ULONG bytes = (ULONG)((wcslen(val) + 1) * sizeof(WCHAR));
        if (BufferLength < bytes) return STATUS_BUFFER_TOO_SMALL;
        RtlCopyMemory(Buffer, val, bytes);
        *ReturnedLength = bytes;
        return STATUS_SUCCESS;
    }
    default:
        return STATUS_NOT_SUPPORTED;
    }
}

static NTSTATUS BatSetInformation(_In_ PVOID Context, _In_ ULONG BatteryTag,
                                  _In_ BATTERY_SET_INFORMATION_LEVEL Level, _In_opt_ PVOID Buffer) {
    UNREFERENCED_PARAMETER(Context); UNREFERENCED_PARAMETER(BatteryTag); UNREFERENCED_PARAMETER(Buffer);
    return Level == BatteryCriticalBias ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
}

static NTSTATUS BatSetStatusNotify(_In_ PVOID Context, _In_ ULONG BatteryTag, _In_ PBATTERY_NOTIFY Notify) {
    UNREFERENCED_PARAMETER(Context); UNREFERENCED_PARAMETER(BatteryTag); UNREFERENCED_PARAMETER(Notify);
    return STATUS_SUCCESS;
}

static NTSTATUS BatDisableStatusNotify(_In_ PVOID Context) {
    UNREFERENCED_PARAMETER(Context);
    return STATUS_SUCCESS;
}

NTSTATUS BatMiniportInit(_In_ PBAT_DEVICE Dev) {
    RtlZeroMemory(&Dev->Info, sizeof(Dev->Info));
    Dev->Info.MajorVersion = BATTERY_CLASS_MAJOR_VERSION;
    Dev->Info.MinorVersion = BATTERY_CLASS_MINOR_VERSION_1;
    Dev->Info.Context = Dev;
    Dev->Info.QueryTag = BatQueryTag;
    Dev->Info.QueryInformation = BatQueryInformation;
    Dev->Info.SetInformation = BatSetInformation;
    Dev->Info.QueryStatus = BatQueryStatus;
    Dev->Info.SetStatusNotify = BatSetStatusNotify;
    Dev->Info.DisableStatusNotify = BatDisableStatusNotify;
    Dev->Info.Pdo = Dev->Pdo;
    Dev->Info.Fdo = Dev->Self;
    Dev->Info.DeviceName = NULL;
    return BatteryClassInitializeDevice((PBATTERY_MINIPORT_INFO)&Dev->Info, &Dev->ClassData);
}

VOID BatMiniportStop(_In_ PBAT_DEVICE Dev) {
    if (Dev->ClassData) {
        if (Dev->WmiRegistered) {
            (VOID)IoWMIRegistrationControl(Dev->Self, WMIREG_ACTION_DEREGISTER);
            Dev->WmiRegistered = FALSE;
        }
        (VOID)BatteryClassUnload(Dev->ClassData);
        Dev->ClassData = NULL;
    }
}
