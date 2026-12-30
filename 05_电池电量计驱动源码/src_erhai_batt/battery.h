#pragma once
#include <ntddk.h>
#include <batclass.h>
#include <wmilib.h>
#include <wmistr.h>
#include "../src_erhai_audio/erhai_batt_bridge.h"

#define BAT_BATTERY_TAG         1u
#define BAT_DEVICE_NAME         L"OnePlus Pad 2 Pro Battery"
#define BAT_NOMINAL_MV          3910u /* 单串等效标称电压（OPLUS dual-cell 约 7.74V 或单串 3.91V，按实际 VoltageUv 动态折算） */

typedef struct _BAT_DEVICE {
    PDEVICE_OBJECT             Self;
    PDEVICE_OBJECT             Lower;
    PDEVICE_OBJECT             Pdo;
    PVOID                      ClassData;
    BATTERY_MINIPORT_INFO_V1_1 Info;
    WMILIB_CONTEXT             Wmi;
    BOOLEAN                    WmiRegistered;
    KSPIN_LOCK                 Lock;
    ERHAI_BATT_SNAPSHOT        Now;
} BAT_DEVICE, *PBAT_DEVICE;

VOID BatSnapshotGet(_In_ PBAT_DEVICE Dev, _Out_ ERHAI_BATT_SNAPSHOT *Snapshot);
NTSTATUS BatMiniportInit(_In_ PBAT_DEVICE Dev);
VOID BatMiniportStop(_In_ PBAT_DEVICE Dev);
