/* 一加 Pad 2 Pro (erhai) ADSP PMIC GLINK 电池小端口驱动
 * WDM/battc 调度框架与原版 SM8750 电池驱动 100% 对齐，仅将底层数据源替换为 ADSP PMIC GLINK 推送快照。 */
#include <ntifs.h>
#include "battery.h"

DRIVER_INITIALIZE DriverEntry;
DRIVER_ADD_DEVICE BatAddDevice;

static NTSTATUS BatCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatInternalControl(PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatPower(PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatUnsupported(PDEVICE_OBJECT DeviceObject, PIRP Irp);
static NTSTATUS BatComplete(PIRP Irp, NTSTATUS Status);
static DRIVER_UNLOAD BatUnload;
static DRIVER_DISPATCH BatSystemControl;
static WMI_QUERY_REGINFO_CALLBACK BatWmiInfo;
static WMI_QUERY_DATABLOCK_CALLBACK BatWmiData;
static UNICODE_STRING DriverPath;

VOID BatSnapshotGet(_In_ PBAT_DEVICE Dev, _Out_ ERHAI_BATT_SNAPSHOT *Snapshot) {
    KIRQL OldIrql;
    KeAcquireSpinLock(&Dev->Lock, &OldIrql);
    *Snapshot = Dev->Now;
    ULONGLONG Now = KeQueryInterruptTime() / 10000ULL;
    if (Snapshot->SampleTimeMs > Now || Now - Snapshot->SampleTimeMs > ERHAI_BATT_MAX_AGE_MS) {
        Snapshot->Valid = 0;
    }
    KeReleaseSpinLock(&Dev->Lock, OldIrql);
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath) {
    DriverPath.MaximumLength = RegistryPath->Length + sizeof(WCHAR);
    DriverPath.Buffer = (PWCH)ExAllocatePool2(POOL_FLAG_NON_PAGED, DriverPath.MaximumLength, 'tBrE');
    if (!DriverPath.Buffer) return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyUnicodeString(&DriverPath, RegistryPath);

    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
        DriverObject->MajorFunction[i] = BatUnsupported;
    }
    DriverObject->MajorFunction[IRP_MJ_CREATE] = BatCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = BatCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BatCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = BatDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = BatInternalControl;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = BatSystemControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = BatPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = BatPower;
    DriverObject->DriverExtension->AddDevice = BatAddDevice;
    DriverObject->DriverUnload = BatUnload;
    return STATUS_SUCCESS;
}

static VOID BatUnload(PDRIVER_OBJECT DriverObject) {
    UNREFERENCED_PARAMETER(DriverObject);
    if (DriverPath.Buffer) ExFreePoolWithTag(DriverPath.Buffer, 'tBrE');
}

NTSTATUS BatAddDevice(_In_ PDRIVER_OBJECT DriverObject, _In_ PDEVICE_OBJECT PhysicalDeviceObject) {
    PDEVICE_OBJECT DeviceObject = NULL;
    NTSTATUS Status = IoCreateDevice(DriverObject, sizeof(BAT_DEVICE), NULL, FILE_DEVICE_BATTERY,
                                     FILE_DEVICE_SECURE_OPEN, FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status)) return Status;

    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    RtlZeroMemory(Dev, sizeof(*Dev));
    Dev->Self = DeviceObject;
    Dev->Pdo = PhysicalDeviceObject;
    KeInitializeSpinLock(&Dev->Lock);

    Dev->Lower = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (!Dev->Lower) {
        IoDeleteDevice(DeviceObject);
        return STATUS_DEVICE_REMOVED;
    }

    DeviceObject->Flags |= DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;

    Status = BatMiniportInit(Dev);
    if (!NT_SUCCESS(Status)) {
        IoDetachDevice(Dev->Lower);
        IoDeleteDevice(DeviceObject);
        return Status;
    }
    Dev->Wmi.QueryWmiRegInfo = BatWmiInfo;
    Dev->Wmi.QueryWmiDataBlock = BatWmiData;
    Dev->WmiRegistered = NT_SUCCESS(IoWMIRegistrationControl(DeviceObject, WMIREG_ACTION_REGISTER));
    return STATUS_SUCCESS;
}

static NTSTATUS BatCreateClose(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    UNREFERENCED_PARAMETER(DeviceObject);
    return BatComplete(Irp, STATUS_SUCCESS);
}

static NTSTATUS BatWmiInfo(PDEVICE_OBJECT object, PULONG flags, PUNICODE_STRING instance, PUNICODE_STRING *path,
                           PUNICODE_STRING mof, PDEVICE_OBJECT *pdo) {
    UNREFERENCED_PARAMETER(instance); UNREFERENCED_PARAMETER(mof);
    *flags = WMIREG_FLAG_INSTANCE_PDO;
    *path = &DriverPath;
    *pdo = ((PBAT_DEVICE)object->DeviceExtension)->Pdo;
    return STATUS_SUCCESS;
}

static NTSTATUS BatWmiData(PDEVICE_OBJECT object, PIRP irp, ULONG guid, ULONG index, ULONG count,
                           PULONG lengths, ULONG size, PUCHAR buffer) {
    PBAT_DEVICE dev = (PBAT_DEVICE)object->DeviceExtension;
    if (index || count != 1) return WmiCompleteRequest(object, irp, STATUS_WMI_INSTANCE_NOT_FOUND, 0, IO_NO_INCREMENT);
    NTSTATUS status = BatteryClassQueryWmiDataBlock(dev->ClassData, object, irp, guid, lengths, size, buffer);
    return status == STATUS_WMI_GUID_NOT_FOUND ? WmiCompleteRequest(object, irp, status, 0, IO_NO_INCREMENT) : status;
}

static NTSTATUS BatSystemControl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    SYSCTL_IRP_DISPOSITION Disposition = IrpForward;
    NTSTATUS Status = STATUS_NOT_SUPPORTED;
    if (Dev->ClassData) {
        Status = BatteryClassSystemControl(Dev->ClassData, &Dev->Wmi, DeviceObject, Irp, &Disposition);
    }
    if (Disposition == IrpProcessed) return Status;
    if (Disposition == IrpNotCompleted) {
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Dev->Lower, Irp);
}

static NTSTATUS BatDeviceControl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    NTSTATUS Status = STATUS_NOT_SUPPORTED;

    if ((Code >> 16) == FILE_DEVICE_BATTERY) {
        if (Dev->ClassData) {
            Status = BatteryClassIoctl(Dev->ClassData, Irp);
        }
        if (Status != STATUS_NOT_SUPPORTED) {
            return Status;
        }
        return BatComplete(Irp, STATUS_INVALID_DEVICE_REQUEST);
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Dev->Lower, Irp);
}

static NTSTATUS BatInternalControl(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;

    if (Stack->Parameters.DeviceIoControl.IoControlCode == ERHAI_BATT_PUSH &&
        Irp->RequestorMode == KernelMode &&
        Stack->Parameters.DeviceIoControl.InputBufferLength >= sizeof(ERHAI_BATT_SNAPSHOT)) {
        ERHAI_BATT_SNAPSHOT *In = (ERHAI_BATT_SNAPSHOT *)Irp->AssociatedIrp.SystemBuffer;
        KIRQL Irql;
        BOOLEAN Changed;
        KeAcquireSpinLock(&Dev->Lock, &Irql);
        Changed = (Dev->Now.Valid != In->Valid) ||
                  (Dev->Now.Online != In->Online) ||
                  (Dev->Now.Status != In->Status) ||
                  (Dev->Now.CapacityHundredths / 100u != In->CapacityHundredths / 100u);
        Dev->Now = *In;
        KeReleaseSpinLock(&Dev->Lock, Irql);
        if (Changed && Dev->ClassData) {
            (VOID)BatteryClassStatusNotify(Dev->ClassData);
        }
        Status = STATUS_SUCCESS;
    }
    return BatComplete(Irp, Status);
}

static NTSTATUS BatPnp(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    switch (Stack->MinorFunction) {
    case IRP_MN_START_DEVICE:
        if (!IoForwardIrpSynchronously(Dev->Lower, Irp)) return BatComplete(Irp, STATUS_UNSUCCESSFUL);
        return BatComplete(Irp, Irp->IoStatus.Status);
    case IRP_MN_STOP_DEVICE:
        break;
    case IRP_MN_REMOVE_DEVICE:
        BatMiniportStop(Dev);
        IoSkipCurrentIrpStackLocation(Irp);
        Status = IoCallDriver(Dev->Lower, Irp);
        IoDetachDevice(Dev->Lower);
        IoDeleteDevice(DeviceObject);
        return Status;
    case IRP_MN_SURPRISE_REMOVAL:
        BatMiniportStop(Dev);
        break;
    default:
        break;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Dev->Lower, Irp);
}

static NTSTATUS BatPower(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    PBAT_DEVICE Dev = (PBAT_DEVICE)DeviceObject->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Dev->Lower, Irp);
}

static NTSTATUS BatUnsupported(PDEVICE_OBJECT DeviceObject, PIRP Irp) {
    UNREFERENCED_PARAMETER(DeviceObject);
    return BatComplete(Irp, STATUS_INVALID_DEVICE_REQUEST);
}

static NTSTATUS BatComplete(PIRP Irp, NTSTATUS Status) {
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}
