// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus Pad 2 Pro (erhai / SM8750) Native Dual KTZ8868 Backlight Driver for Windows 11 ARM64
// Controls both KTZ8868 ICs (addr 0x11) via TLMM GPIO bit-bang I2C: [64,65] and [12,13]

#include <ntddk.h>

#define TLMM_BASE     0x0F100000ULL
#define TLMM_STRIDE   0x1000ULL
#define KTZ_ADDR      0x11u
#define KTZ_SINKS     0x37u   // led_sources = [0,1,2,4,5]

#define IOCTL_ERHAI_BL_SET      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_ERHAI_BL_GET      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_ERHAI_BL_SET_RAW  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _BL_PIN {
    volatile ULONG *Regs;
    ULONG OrigCtl;
    ULONG OrigOut;
    ULONG Released;
} BL_PIN;

typedef struct _BL_LAMP {
    BL_PIN Sda;
    BL_PIN Scl;
} BL_LAMP;

typedef struct _ERHAI_BL_EXT {
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    BL_LAMP        Lamps[2];
    KMUTEX         I2cLock;
    ULONG          LevelPct; // Last successful non-blank setting, retained across RAW 0.
    ULONG          CurrentCode; // 0..2047
    UCHAR          OrigReg08[2]; // KTZ8868 BL_ENABLE (0x08) original value
    UCHAR          OrigReg09[2]; // KTZ8868 LCD_BIAS (0x09) original value
    ULONGLONG      LastRegFlush;
    BOOLEAN        BacklightOn;
    BOOLEAN        Ready;
} ERHAI_BL_EXT;

static void WriteRegDword(PCWSTR name, ULONG value) {
    UNICODE_STRING keyPath, valName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    ULONG disp = 0;
    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\erhai_bl\\Status");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateKey(&hKey, KEY_WRITE, &oa, 0, NULL, REG_OPTION_VOLATILE, &disp))) {
        RtlInitUnicodeString(&valName, name);
        ZwSetValueKey(hKey, &valName, 0, REG_DWORD, &value, sizeof(value));
        ZwClose(hKey);
    }
}

static BOOLEAN PinAcquire(BL_PIN *p, ULONG gpio) {
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)(TLMM_BASE + (ULONGLONG)gpio * TLMM_STRIDE);
    p->Regs = (volatile ULONG *)MmMapIoSpace(pa, (SIZE_T)TLMM_STRIDE, MmNonCached);
    if (!p->Regs) return FALSE;
    p->OrigCtl = p->Regs[0];
    p->OrigOut = p->Regs[1] & 2u;
    if ((p->OrigCtl & (1u << 11)) && !(p->OrigCtl & (1u << 12))) {
        MmUnmapIoSpace((PVOID)p->Regs, (SIZE_T)TLMM_STRIDE);
        p->Regs = NULL;
        return FALSE;
    }
    p->Released = (p->OrigCtl & ~0x23Fu) | 3u; // GPIO func0, pull-up, input (open-drain high)
    p->Regs[0] = p->Released;
    p->Regs[1] = 0;
    __asm__ volatile("dsb sy" ::: "memory");
    return TRUE;
}

static void PinRelease(BL_PIN *p) {
    if (!p->Regs) return;
    p->Regs[0] = p->Released;
    p->Regs[1] = p->OrigOut;
    p->Regs[0] = p->OrigCtl;
    __asm__ volatile("dsb sy" ::: "memory");
    MmUnmapIoSpace((PVOID)p->Regs, (SIZE_T)TLMM_STRIDE);
    p->Regs = NULL;
}

static __inline void LineSet(BL_PIN *p, BOOLEAN high) {
    p->Regs[0] = high ? p->Released : (p->Released | (1u << 9));
    __asm__ volatile("dsb sy" ::: "memory");
}

static __inline BOOLEAN LineHigh(BL_PIN *p) {
    return (p->Regs[1] & 1u) != 0;
}

static BOOLEAN WaitSclHigh(BL_LAMP *l) {
    for (int i = 0; i < 400; i++) {
        if (LineHigh(&l->Scl)) return TRUE;
        KeStallExecutionProcessor(5);
    }
    return FALSE;
}

static BOOLEAN I2cStart(BL_LAMP *l) {
    LineSet(&l->Sda, TRUE);
    LineSet(&l->Scl, TRUE);
    if (!WaitSclHigh(l)) return FALSE;
    KeStallExecutionProcessor(5);
    LineSet(&l->Sda, FALSE);
    KeStallExecutionProcessor(5);
    LineSet(&l->Scl, FALSE);
    KeStallExecutionProcessor(5);
    return TRUE;
}

static void I2cStop(BL_LAMP *l) {
    LineSet(&l->Sda, FALSE);
    KeStallExecutionProcessor(5);
    LineSet(&l->Scl, TRUE);
    WaitSclHigh(l);
    KeStallExecutionProcessor(5);
    LineSet(&l->Sda, TRUE);
    KeStallExecutionProcessor(5);
}

static BOOLEAN I2cWriteByte(BL_LAMP *l, UCHAR b) {
    for (int i = 7; i >= 0; i--) {
        LineSet(&l->Sda, ((b >> i) & 1u) != 0);
        KeStallExecutionProcessor(5);
        LineSet(&l->Scl, TRUE);
        if (!WaitSclHigh(l)) return FALSE;
        KeStallExecutionProcessor(5);
        LineSet(&l->Scl, FALSE);
        KeStallExecutionProcessor(5);
    }
    LineSet(&l->Sda, TRUE); // release for ACK
    KeStallExecutionProcessor(5);
    LineSet(&l->Scl, TRUE);
    if (!WaitSclHigh(l)) return FALSE;
    KeStallExecutionProcessor(5);
    BOOLEAN ack = !LineHigh(&l->Sda);
    LineSet(&l->Scl, FALSE);
    KeStallExecutionProcessor(5);
    return ack;
}

static BOOLEAN I2cReadByte(BL_LAMP *l, UCHAR *out, BOOLEAN sendAck) {
    UCHAR v = 0;
    LineSet(&l->Sda, TRUE);
    for (int i = 7; i >= 0; i--) {
        KeStallExecutionProcessor(5);
        LineSet(&l->Scl, TRUE);
        if (!WaitSclHigh(l)) return FALSE;
        KeStallExecutionProcessor(5);
        if (LineHigh(&l->Sda)) v |= (UCHAR)(1u << i);
        LineSet(&l->Scl, FALSE);
        KeStallExecutionProcessor(5);
    }
    LineSet(&l->Sda, !sendAck);
    KeStallExecutionProcessor(5);
    LineSet(&l->Scl, TRUE);
    if (!WaitSclHigh(l)) return FALSE;
    KeStallExecutionProcessor(5);
    LineSet(&l->Scl, FALSE);
    LineSet(&l->Sda, TRUE);
    *out = v;
    return TRUE;
}

static BOOLEAN KtzWriteReg(BL_LAMP *l, UCHAR reg, UCHAR val) {
    if (!I2cStart(l)) return FALSE;
    BOOLEAN ok = I2cWriteByte(l, (UCHAR)(KTZ_ADDR << 1)) && I2cWriteByte(l, reg) && I2cWriteByte(l, val);
    I2cStop(l);
    return ok;
}

static BOOLEAN KtzReadReg(BL_LAMP *l, UCHAR reg, UCHAR *val) {
    if (!I2cStart(l)) return FALSE;
    BOOLEAN ok = I2cWriteByte(l, (UCHAR)(KTZ_ADDR << 1)) && I2cWriteByte(l, reg) &&
                 I2cStart(l) && I2cWriteByte(l, (UCHAR)((KTZ_ADDR << 1) | 1u)) &&
                 I2cReadByte(l, val, FALSE);
    I2cStop(l);
    return ok;
}

static void LampEnsureOpenDrain(BL_LAMP *l) {
    if (l->Sda.Regs) { l->Sda.Regs[0] = l->Sda.Released; l->Sda.Regs[1] = 0; }
    if (l->Scl.Regs) { l->Scl.Regs[0] = l->Scl.Released; l->Scl.Regs[1] = 0; }
    __asm__ volatile("dsb sy" ::: "memory");
}

/* SET and SET_RAW complete synchronously. A cached code cannot prove that both
 * lamps retained their enable/brightness registers through a power transition. */
static NTSTATUS KtzSetBrightnessCode(ERHAI_BL_EXT *ext, ULONG code, BOOLEAN allowZero) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    if (code > 2047) code = 2047;
    if (!allowZero && code < 40) code = 40; // keep screen visible on percentage slider
    UCHAR lo = (UCHAR)(code & 7u);
    UCHAR hi = (UCHAR)((code >> 3) & 0xFFu);
    BOOLEAN ok = TRUE;
    KeWaitForSingleObject(&ext->I2cLock, Executive, KernelMode, FALSE, NULL);
    if (!ext->Ready) {
        KeReleaseMutex(&ext->I2cLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    BOOLEAN prevOn = ext->BacklightOn;
    if (code == 0 && allowZero) {
        // 真正关闭双 KTZ8868 背光：亮度清零 + 关闭 0x08 (BL_EN & LED1..6_EN)，不触碰 0x09 LCD Bias
        for (int i = 0; i < 2; i++) {
            LampEnsureOpenDrain(&ext->Lamps[i]);
            ok &= KtzWriteReg(&ext->Lamps[i], 0x04, 0);
            ok &= KtzWriteReg(&ext->Lamps[i], 0x05, 0);
            ok &= KtzWriteReg(&ext->Lamps[i], 0x08, 0x00);
        }
    } else {
        BOOLEAN needEnable = (!ext->BacklightOn || ext->CurrentCode == 0);
        for (int i = 0; i < 2; i++) {
            BOOLEAN lampOk = FALSE;
            UCHAR en = ext->OrigReg08[i] ? ext->OrigReg08[i] : (UCHAR)(0x40u | KTZ_SINKS);
            for (int attempt = 0; attempt < 3 && !lampOk; attempt++) {
                LampEnsureOpenDrain(&ext->Lamps[i]);
                BOOLEAN writeEn = needEnable;
                if (!writeEn) {
                    UCHAR cur08 = 0;
                    if (!KtzReadReg(&ext->Lamps[i], 0x08, &cur08) || cur08 == 0) {
                        writeEn = TRUE;
                    }
                }
                BOOLEAN step = TRUE;
                if (writeEn && ext->OrigReg09[i]) {
                    UCHAR cur09 = 0;
                    if (!KtzReadReg(&ext->Lamps[i], 0x09, &cur09) || cur09 == 0) {
                        step &= KtzWriteReg(&ext->Lamps[i], 0x09, ext->OrigReg09[i]);
                    }
                }
                step &= KtzWriteReg(&ext->Lamps[i], 0x04, lo);
                step &= KtzWriteReg(&ext->Lamps[i], 0x05, hi);
                if (writeEn) {
                    step &= KtzWriteReg(&ext->Lamps[i], 0x08, en);
                }
                if (step) {
                    lampOk = TRUE;
                } else {
                    KeStallExecutionProcessor(200);
                }
            }
            ok &= lampOk;
        }
    }
    if (!ok) {
        KeReleaseMutex(&ext->I2cLock, FALSE);
        return STATUS_IO_DEVICE_ERROR;
    }
    BOOLEAN curOn = (code != 0);
    ext->BacklightOn = curOn;
    ext->CurrentCode = code;
    if (curOn) WriteULongRelease(&ext->LevelPct, (code * 100u + 1023u) / 2047u);
    ULONGLONG now = KeQueryInterruptTime();
    BOOLEAN flushReg = (curOn != prevOn) || (code == 0) || (now - ext->LastRegFlush >= 3000000ULL);
    if (flushReg) ext->LastRegFlush = now;
    KeReleaseMutex(&ext->I2cLock, FALSE);
    if (flushReg) {
        WriteRegDword(L"CurrentCode", code);
        WriteRegDword(L"BacklightOn", curOn ? 1u : 0u);
    }
    return STATUS_SUCCESS;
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

static NTSTATUS StartBacklight(ERHAI_BL_EXT *ext) {
    static const ULONG pins[2][2] = { { 64, 65 }, { 12, 13 } };
    if (ext->Ready) return STATUS_SUCCESS;

    for (int i = 0; i < 2; i++) {
        if (!PinAcquire(&ext->Lamps[i].Sda, pins[i][0]) || !PinAcquire(&ext->Lamps[i].Scl, pins[i][1])) {
            WriteRegDword(L"Stage", 0xE001);
            return STATUS_SUCCESS;
        }
    }

    UCHAR lo0 = 0, hi0 = 0, lo1 = 0, hi1 = 0, ctl0 = 0, ctl1 = 0;
    UCHAR r08_0 = 0, r08_1 = 0, r09_0 = 0, r09_1 = 0;
    BOOLEAN ok0 = KtzReadReg(&ext->Lamps[0], 0x01, &ctl0) && KtzReadReg(&ext->Lamps[0], 0x04, &lo0) && KtzReadReg(&ext->Lamps[0], 0x05, &hi0);
    BOOLEAN ok1 = KtzReadReg(&ext->Lamps[1], 0x01, &ctl1) && KtzReadReg(&ext->Lamps[1], 0x04, &lo1) && KtzReadReg(&ext->Lamps[1], 0x05, &hi1);
    KtzReadReg(&ext->Lamps[0], 0x08, &r08_0);
    KtzReadReg(&ext->Lamps[1], 0x08, &r08_1);
    KtzReadReg(&ext->Lamps[0], 0x09, &r09_0);
    KtzReadReg(&ext->Lamps[1], 0x09, &r09_1);
    ext->OrigReg08[0] = r08_0 ? r08_0 : (UCHAR)(0x40u | KTZ_SINKS);
    ext->OrigReg08[1] = r08_1 ? r08_1 : (UCHAR)(0x40u | KTZ_SINKS);
    ext->OrigReg09[0] = r09_0;
    ext->OrigReg09[1] = r09_1;
    ext->BacklightOn = (r08_0 != 0 && r08_1 != 0);
    ULONG code0 = ((ULONG)hi0 << 3) | (lo0 & 7u);
    ULONG code1 = ((ULONG)hi1 << 3) | (lo1 & 7u);
    WriteRegDword(L"Lamp0Ok", ok0 ? 1u : 0u);
    WriteRegDword(L"Lamp1Ok", ok1 ? 1u : 0u);
    WriteRegDword(L"Lamp0Code", code0);
    WriteRegDword(L"Lamp1Code", code1);
    WriteRegDword(L"Lamp0Ctl", ctl0);
    WriteRegDword(L"Lamp1Ctl", ctl1);
    WriteRegDword(L"Lamp0Reg08", r08_0);
    WriteRegDword(L"Lamp1Reg08", r08_1);
    WriteRegDword(L"Lamp0Reg09", r09_0);
    WriteRegDword(L"Lamp1Reg09", r09_1);
    WriteRegDword(L"BacklightOn", ext->BacklightOn ? 1u : 0u);
    ext->CurrentCode = code0;
    ULONG pct = (code0 * 100u) / 2047u;
    WriteULongRelease(&ext->LevelPct, pct ? pct : 50u);
    ext->Ready = (ok0 && ok1);
    WriteRegDword(L"Stage", ext->Ready ? 100u : 0xE002u);
    return STATUS_SUCCESS;
}

static NTSTATUS DispatchCreateClose(PDEVICE_OBJECT DevObj, PIRP Irp) {
    UNREFERENCED_PARAMETER(DevObj);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS DispatchIoctl(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_BL_EXT *ext = (ERHAI_BL_EXT *)DevObj->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    if (sp->Parameters.DeviceIoControl.IoControlCode == IOCTL_ERHAI_BL_SET &&
        sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(ULONG)) {
        ULONG pct = *(ULONG *)Irp->AssociatedIrp.SystemBuffer;
        if (pct > 100) pct = 100;
        if (pct < 5)   pct = 5;
        st = KtzSetBrightnessCode(ext, (pct * 2047u) / 100u, FALSE);
    } else if (sp->Parameters.DeviceIoControl.IoControlCode == IOCTL_ERHAI_BL_SET_RAW &&
               sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(ULONG)) {
        ULONG code = *(ULONG *)Irp->AssociatedIrp.SystemBuffer;
        st = KtzSetBrightnessCode(ext, code, TRUE);
    } else if (sp->Parameters.DeviceIoControl.IoControlCode == IOCTL_ERHAI_BL_GET &&
               sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(ULONG)) {
        *(ULONG *)Irp->AssociatedIrp.SystemBuffer = ReadULongAcquire(&ext->LevelPct);
        info = sizeof(ULONG);
        st = STATUS_SUCCESS;
    }

    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static NTSTATUS DispatchPnp(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_BL_EXT *ext = (ERHAI_BL_EXT *)DevObj->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st;

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        st = ForwardIrpSync(ext->LowerDevice, Irp);
        if (NT_SUCCESS(st)) {
            KeWaitForSingleObject(&ext->I2cLock, Executive, KernelMode, FALSE, NULL);
            StartBacklight(ext);
            KeReleaseMutex(&ext->I2cLock, FALSE);
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    case IRP_MN_REMOVE_DEVICE: {
        UNICODE_STRING sym;
        RtlInitUnicodeString(&sym, L"\\DosDevices\\ErhaiBacklight");
        IoDeleteSymbolicLink(&sym);
        KeWaitForSingleObject(&ext->I2cLock, Executive, KernelMode, FALSE, NULL);
        ext->Ready = FALSE;
        for (int i = 0; i < 2; i++) {
            PinRelease(&ext->Lamps[i].Scl);
            PinRelease(&ext->Lamps[i].Sda);
        }
        KeReleaseMutex(&ext->I2cLock, FALSE);
        IoSkipCurrentIrpStackLocation(Irp);
        st = IoCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(DevObj);
        return st;
    }
    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->LowerDevice, Irp);
    }
}

static NTSTATUS DispatchPower(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_BL_EXT *ext = (ERHAI_BL_EXT *)DevObj->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS DispatchPassThrough(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_BL_EXT *ext = (ERHAI_BL_EXT *)DevObj->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS AddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo) {
    UNICODE_STRING devName, symName;
    PDEVICE_OBJECT fdo = NULL;
    RtlInitUnicodeString(&devName, L"\\Device\\ErhaiBacklight");
    RtlInitUnicodeString(&symName, L"\\DosDevices\\ErhaiBacklight");
    NTSTATUS st = IoCreateDevice(DriverObject, sizeof(ERHAI_BL_EXT), &devName, FILE_DEVICE_UNKNOWN, 0, FALSE, &fdo);
    if (!NT_SUCCESS(st)) return st;

    ERHAI_BL_EXT *ext = (ERHAI_BL_EXT *)fdo->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    KeInitializeMutex(&ext->I2cLock, 0);
    ext->Self = fdo;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, Pdo);
    if (!ext->LowerDevice) {
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    IoCreateSymbolicLink(&symName, &devName);
    fdo->Flags |= DO_POWER_PAGABLE | DO_BUFFERED_IO;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID DriverUnload(PDRIVER_OBJECT DriverObject) {
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    UNREFERENCED_PARAMETER(RegistryPath);
    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) DriverObject->MajorFunction[i] = DispatchPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CREATE]         = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE]          = DispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispatchIoctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]            = DispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]          = DispatchPower;
    DriverObject->DriverExtension->AddDevice           = AddDevice;
    DriverObject->DriverUnload                         = DriverUnload;
    WriteRegDword(L"DriverEntry", 1);
    return STATUS_SUCCESS;
}
