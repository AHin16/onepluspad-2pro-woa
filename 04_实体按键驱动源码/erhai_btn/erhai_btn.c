// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus Pad 2 Pro (erhai / SM8750) Native Hardware Buttons + Keep-Awake Driver for Windows 11 ARM64
// Polls SPMI PMIC Arbiter v7 Observer channels (read-only):
//   PON   PPID 0x013 reg 0x10: bit 7 (0x80) = Power (active high), bit 6 (0x40) = Volume Up (active high)
//   GPIO6 PPID 0x18D reg 0x10: bit 0 (0x01) = Volume Down (active low)
// Reports standard Windows HID Consumer Control (Vol+/Vol-) + System Control (Power) via VHF,
// and calls PoSetSystemState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) periodically to prevent idle blackout.

#include <ntddk.h>
#include <vhf.h>

#define ERHAI_BTN_TAG       'ntBE'

#define SPMI_CORE_BASE      0x0C400000ULL
#define SPMI_CORE_SIZE      0x00003000UL
#define SPMI_CNFG_BASE      0x0C42D000ULL
#define SPMI_CNFG_SIZE      0x00001000UL
#define SPMI_OBSV_BASE      0x0C440000ULL
#define SPMI_OBSV_SIZE      0x00008000UL

#define SPMI_APID_MAP_OFF   0x2000UL
#define SPMI_MAX_APIDS      1024UL
#define SPMI_OBSV_STRIDE    0x20UL
#define SPMI_REG_CMD        0x00UL
#define SPMI_REG_STATUS     0x08UL
#define SPMI_REG_RDATA0     0x18UL

#define SPMI_OP_EXT_READL   1UL
#define SPMI_ST_DONE        (1UL << 0)
#define SPMI_ST_ERRORS      0x0EUL

#define PPID_PON            0x013U
#define PPID_GPIO6          0x18DU
#define PMIC_REG_RT_STATUS  0x10U

#define REPORT_ID_CONSUMER  1
#define REPORT_ID_SYSCTRL   2

// Standard Windows HID Descriptor: Consumer Control (Vol+/Vol-) + System Control (Power)
static UCHAR g_BtnHidReportDescriptor[] = {
    // Collection 1: Consumer Control (Volume Up / Volume Down)
    0x05, 0x0C,             // Usage Page (Consumer)
    0x09, 0x01,             // Usage (Consumer Control)
    0xA1, 0x01,             // Collection (Application)
    0x85, REPORT_ID_CONSUMER, // Report ID (1)
    0x15, 0x00,             //   Logical Minimum (0)
    0x25, 0x01,             //   Logical Maximum (1)
    0x75, 0x01,             //   Report Size (1)
    0x95, 0x02,             //   Report Count (2)
    0x09, 0xE9,             //   Usage (Volume Increment)
    0x09, 0xEA,             //   Usage (Volume Decrement)
    0x81, 0x02,             //   Input (Data,Var,Abs)
    0x95, 0x06,             //   Report Count (6) - padding
    0x81, 0x03,             //   Input (Const,Var,Abs)
    0xC0,                   // End Collection

    // Collection 2: System Control (Power Button)
    0x05, 0x01,             // Usage Page (Generic Desktop)
    0x09, 0x80,             // Usage (System Control)
    0xA1, 0x01,             // Collection (Application)
    0x85, REPORT_ID_SYSCTRL, // Report ID (2)
    0x15, 0x00,             //   Logical Minimum (0)
    0x25, 0x01,             //   Logical Maximum (1)
    0x75, 0x01,             //   Report Size (1)
    0x95, 0x01,             //   Report Count (1)
    0x09, 0x81,             //   Usage (System Power Down)
    0x81, 0x02,             //   Input (Data,Var,Abs)
    0x95, 0x07,             //   Report Count (7) - padding
    0x81, 0x03,             //   Input (Const,Var,Abs)
    0xC0                    // End Collection
};

#pragma pack(push, 1)
typedef struct _BTN_REPORT {
    UCHAR ReportId;
    UCHAR Bits;
} BTN_REPORT;
#pragma pack(pop)

typedef struct _ERHAI_BTN_EXT {
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT Pdo;
    VHFHANDLE      VhfHandle;
    PVOID          ThreadObj;
    volatile LONG  StopFlag;
    BOOLEAN        Started;
    PVOID          PowerStateHandle;

    volatile ULONG *SpmiCore;
    volatile ULONG *SpmiCnfg;
    volatile ULONG *SpmiObsv;
    LONG            PonApid;
    LONG            GpioApid;

    ULONG           PowerCount;
    ULONG           VolUpCount;
    ULONG           VolDownCount;
    ULONG           KeepAwakeTicks;
} ERHAI_BTN_EXT;

static void SleepMs(ULONG ms) {
    LARGE_INTEGER interval;
    interval.QuadPart = -10000LL * (LONGLONG)ms;
    KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

static void WriteRegDword(PCWSTR name, ULONG value) {
    UNICODE_STRING keyPath, valName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    ULONG disp = 0;
    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\erhai_btn\\Status");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateKey(&hKey, KEY_WRITE, &oa, 0, NULL, REG_OPTION_VOLATILE, &disp))) {
        RtlInitUnicodeString(&valName, name);
        ZwSetValueKey(hKey, &valName, 0, REG_DWORD, &value, sizeof(value));
        ZwClose(hKey);
    }
}

static __inline ULONG RegRd32(volatile ULONG *base, ULONG byteOff) {
    ULONG v = base[byteOff >> 2];
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static __inline void RegWr32(volatile ULONG *base, ULONG byteOff, ULONG val) {
    __asm__ volatile("dsb st" ::: "memory");
    base[byteOff >> 2] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

static LONG SpmiFindApid(ERHAI_BTN_EXT *ext, ULONG count, USHORT ppid) {
    LONG bestApid = -1;
    ULONG bestOwner = 0xFF;
    for (ULONG i = 0; i < count; i++) {
        ULONG map = RegRd32(ext->SpmiCore, SPMI_APID_MAP_OFF + 4 * i);
        if (!map || ((map >> 8) & 0xFFFU) != ppid) continue;
        ULONG owner = RegRd32(ext->SpmiCnfg, 4 * i) & 7U;
        if (bestApid < 0 || (owner == 0 && bestOwner != 0)) {
            bestApid = (LONG)i;
            bestOwner = owner;
        }
    }
    return bestApid;
}

static BOOLEAN SpmiObsvRead8(ERHAI_BTN_EXT *ext, LONG apid, UCHAR reg, UCHAR *outVal) {
    if (apid < 0 || (ULONG)apid >= SPMI_MAX_APIDS || !ext->SpmiObsv) return FALSE;
    ULONG ch = SPMI_OBSV_STRIDE * (ULONG)apid;
    ULONG cmd = (SPMI_OP_EXT_READL << 27) | ((ULONG)reg << 4) | 0UL;

    for (int retry = 0; retry < 3; retry++) {
        RegWr32(ext->SpmiObsv, ch + SPMI_REG_CMD, cmd);
        for (int i = 0; i < 1000; i++) {
            ULONG st = RegRd32(ext->SpmiObsv, ch + SPMI_REG_STATUS);
            if (st & SPMI_ST_DONE) {
                if (!(st & SPMI_ST_ERRORS)) {
                    *outVal = (UCHAR)(RegRd32(ext->SpmiObsv, ch + SPMI_REG_RDATA0) & 0xFFU);
                    return TRUE;
                }
                break;
            }
            KeStallExecutionProcessor(1);
        }
        KeStallExecutionProcessor(200);
    }
    return FALSE;
}

static BOOLEAN SpmiMapAndProbe(ERHAI_BTN_EXT *ext) {
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)SPMI_CORE_BASE;
    ext->SpmiCore = (volatile ULONG *)MmMapIoSpace(pa, SPMI_CORE_SIZE, MmNonCached);
    pa.QuadPart = (LONGLONG)SPMI_CNFG_BASE;
    ext->SpmiCnfg = (volatile ULONG *)MmMapIoSpace(pa, SPMI_CNFG_SIZE, MmNonCached);
    pa.QuadPart = (LONGLONG)SPMI_OBSV_BASE;
    ext->SpmiObsv = (volatile ULONG *)MmMapIoSpace(pa, SPMI_OBSV_SIZE, MmNonCached);

    if (!ext->SpmiCore || !ext->SpmiCnfg || !ext->SpmiObsv) {
        WriteRegDword(L"Stage", 0xE001);
        return FALSE;
    }

    ULONG ver = RegRd32(ext->SpmiCore, 0x00);
    ULONG cnt = RegRd32(ext->SpmiCore, 0x04) & 0x7FFU;
    WriteRegDword(L"SpmiVer", ver);
    WriteRegDword(L"SpmiCount", cnt);

    if (ver < 0x70000000U || ver >= 0x80000000U || cnt == 0 || cnt > SPMI_MAX_APIDS) {
        WriteRegDword(L"Stage", 0xE002);
        return FALSE;
    }

    ext->PonApid  = SpmiFindApid(ext, cnt, PPID_PON);
    ext->GpioApid = SpmiFindApid(ext, cnt, PPID_GPIO6);
    WriteRegDword(L"PonApid",  (ULONG)ext->PonApid);
    WriteRegDword(L"GpioApid", (ULONG)ext->GpioApid);

    if (ext->PonApid < 0 || ext->GpioApid < 0) {
        WriteRegDword(L"Stage", 0xE003);
        return FALSE;
    }

    UCHAR ponRt = 0, gpioRt = 0;
    BOOLEAN okPon  = SpmiObsvRead8(ext, ext->PonApid,  PMIC_REG_RT_STATUS, &ponRt);
    BOOLEAN okGpio = SpmiObsvRead8(ext, ext->GpioApid, PMIC_REG_RT_STATUS, &gpioRt);
    WriteRegDword(L"InitPonOk",  okPon ? 1u : 0u);
    WriteRegDword(L"InitGpioOk", okGpio ? 1u : 0u);
    WriteRegDword(L"LastPonRt",  ponRt);
    WriteRegDword(L"LastGpioRt", gpioRt);
    WriteRegDword(L"Stage", (okPon && okGpio) ? 100u : 0xE004u);
    return (okPon && okGpio);
}

static void SpmiUnmap(ERHAI_BTN_EXT *ext) {
    if (ext->SpmiObsv) { MmUnmapIoSpace((PVOID)ext->SpmiObsv, SPMI_OBSV_SIZE); ext->SpmiObsv = NULL; }
    if (ext->SpmiCnfg) { MmUnmapIoSpace((PVOID)ext->SpmiCnfg, SPMI_CNFG_SIZE); ext->SpmiCnfg = NULL; }
    if (ext->SpmiCore) { MmUnmapIoSpace((PVOID)ext->SpmiCore, SPMI_CORE_SIZE); ext->SpmiCore = NULL; }
}

static void SubmitBtnReport(ERHAI_BTN_EXT *ext, UCHAR reportId, UCHAR bits) {
    if (!ext->VhfHandle) return;
    BTN_REPORT rpt;
    HID_XFER_PACKET pkt;
    rpt.ReportId = reportId;
    rpt.Bits     = bits;
    pkt.reportBuffer    = (PUCHAR)&rpt;
    pkt.reportBufferLen = sizeof(rpt);
    pkt.reportId        = reportId;
    VhfReadReportSubmit(ext->VhfHandle, &pkt);
}

static VOID PollThread(PVOID Context) {
    ERHAI_BTN_EXT *ext = (ERHAI_BTN_EXT *)Context;
    UCHAR stableMask = 0;
    UCHAR pendingMask = 0;
    ULONG stableTicks = 0;
    ULONG keepAwakeCounter = 0;
    BOOLEAN initialized = FALSE;

    // Initial kernel keep-awake signal
    PoSetSystemState(ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    ext->KeepAwakeTicks = 1;
    WriteRegDword(L"KeepAwakeTicks", ext->KeepAwakeTicks);

    while (!ext->StopFlag) {
        UCHAR ponRt = 0, gpioRt = 0;
        BOOLEAN okPon  = SpmiObsvRead8(ext, ext->PonApid,  PMIC_REG_RT_STATUS, &ponRt);
        BOOLEAN okGpio = SpmiObsvRead8(ext, ext->GpioApid, PMIC_REG_RT_STATUS, &gpioRt);

        if (okPon && okGpio) {
            UCHAR curMask = 0;
            if (ponRt & 0x40U)  curMask |= 0x01U; // Volume Up (active high)
            if (!(gpioRt & 0x01U)) curMask |= 0x02U; // Volume Down (active low)
            if (ponRt & 0x80U)  curMask |= 0x04U; // Power (active high)

            if (!initialized) {
                stableMask  = curMask;
                pendingMask = curMask;
                stableTicks = 2;
                initialized = TRUE;
                WriteRegDword(L"InitMask", curMask);
            } else {
                if (curMask == pendingMask) {
                    if (stableTicks < 2) stableTicks++;
                } else {
                    pendingMask = curMask;
                    stableTicks = 1;
                }

                if (stableTicks >= 2 && pendingMask != stableMask) {
                    UCHAR prev = stableMask;
                    UCHAR now  = pendingMask;
                    stableMask = now;

                    // Consumer report (Vol+ / Vol-)
                    if ((prev & 0x03U) != (now & 0x03U)) {
                        if ((now & 0x01U) && !(prev & 0x01U)) {
                            ext->VolUpCount++;
                            WriteRegDword(L"VolUpCount", ext->VolUpCount);
                        }
                        if ((now & 0x02U) && !(prev & 0x02U)) {
                            ext->VolDownCount++;
                            WriteRegDword(L"VolDownCount", ext->VolDownCount);
                        }
                        SubmitBtnReport(ext, REPORT_ID_CONSUMER, now & 0x03U);
                    }

                    // System Control report (Power button)
                    if ((prev & 0x04U) != (now & 0x04U)) {
                        if ((now & 0x04U) && !(prev & 0x04U)) {
                            ext->PowerCount++;
                            WriteRegDword(L"PowerCount", ext->PowerCount);
                        }
                        SubmitBtnReport(ext, REPORT_ID_SYSCTRL, (now & 0x04U) ? 0x01U : 0x00U);
                    }

                    WriteRegDword(L"LastPonRt",  ponRt);
                    WriteRegDword(L"LastGpioRt", gpioRt);
                }
            }
        }

        // Refresh kernel display/system keep-awake every ~15 seconds (750 * 20ms)
        keepAwakeCounter++;
        if (keepAwakeCounter >= 750) {
            keepAwakeCounter = 0;
            PoSetSystemState(ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
            ext->KeepAwakeTicks++;
            WriteRegDword(L"KeepAwakeTicks", ext->KeepAwakeTicks);
        }

        SleepMs(20);
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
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

static NTSTATUS StartDevice(ERHAI_BTN_EXT *ext) {
    if (ext->Started) return STATUS_SUCCESS;

    if (!SpmiMapAndProbe(ext)) {
        return STATUS_SUCCESS;
    }

    VHF_CONFIG cfg;
    VHF_CONFIG_INIT(&cfg, ext->Self, sizeof(g_BtnHidReportDescriptor), g_BtnHidReportDescriptor);
    cfg.VhfClientContext = ext;
    cfg.VendorID         = 0x2A70;
    cfg.ProductID        = 0x0001;
    cfg.VersionNumber    = 0x0100;

    NTSTATUS st = VhfCreate(&cfg, &ext->VhfHandle);
    WriteRegDword(L"VhfCreateStatus", (ULONG)st);
    if (!NT_SUCCESS(st)) return STATUS_SUCCESS;

    st = VhfStart(ext->VhfHandle);
    WriteRegDword(L"VhfStartStatus", (ULONG)st);
    if (!NT_SUCCESS(st)) {
        VhfDelete(ext->VhfHandle, TRUE);
        ext->VhfHandle = NULL;
        return STATUS_SUCCESS;
    }

    // Register continuous kernel display + system keep-awake state
    ext->PowerStateHandle = PoRegisterSystemState(NULL, ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    WriteRegDword(L"PoRegOk", ext->PowerStateHandle ? 1u : 0u);

    ext->StopFlag = 0;
    HANDLE hThread = NULL;
    st = PsCreateSystemThread(&hThread, THREAD_ALL_ACCESS, NULL, NULL, NULL, PollThread, ext);
    if (NT_SUCCESS(st)) {
        ObReferenceObjectByHandle(hThread, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, &ext->ThreadObj, NULL);
        ZwClose(hThread);
    }
    ext->Started = TRUE;
    return STATUS_SUCCESS;
}

static void StopDevice(ERHAI_BTN_EXT *ext) {
    if (!ext->Started) return;
    ext->Started = FALSE;
    InterlockedExchange(&ext->StopFlag, 1);
    if (ext->ThreadObj) {
        KeWaitForSingleObject(ext->ThreadObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(ext->ThreadObj);
        ext->ThreadObj = NULL;
    }
    if (ext->PowerStateHandle) {
        PoUnregisterSystemState(ext->PowerStateHandle);
        ext->PowerStateHandle = NULL;
    }
    if (ext->VhfHandle) {
        VhfDelete(ext->VhfHandle, TRUE);
        ext->VhfHandle = NULL;
    }
    SpmiUnmap(ext);
}

static NTSTATUS DispatchPnp(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_BTN_EXT *ext = (ERHAI_BTN_EXT *)DevObj->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st;

    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        st = ForwardIrpSync(ext->LowerDevice, Irp);
        if (NT_SUCCESS(st)) {
            st = StartDevice(ext);
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    case IRP_MN_REMOVE_DEVICE:
        StopDevice(ext);
        IoSkipCurrentIrpStackLocation(Irp);
        st = IoCallDriver(ext->LowerDevice, Irp);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(DevObj);
        return st;
    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
    case IRP_MN_STOP_DEVICE:
        if (sp->MinorFunction == IRP_MN_SURPRISE_REMOVAL || sp->MinorFunction == IRP_MN_STOP_DEVICE) {
            StopDevice(ext);
        }
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->LowerDevice, Irp);
    default:
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(ext->LowerDevice, Irp);
    }
}

static NTSTATUS DispatchPower(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_BTN_EXT *ext = (ERHAI_BTN_EXT *)DevObj->DeviceExtension;
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS DispatchPassThrough(PDEVICE_OBJECT DevObj, PIRP Irp) {
    ERHAI_BTN_EXT *ext = (ERHAI_BTN_EXT *)DevObj->DeviceExtension;
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(ext->LowerDevice, Irp);
}

static NTSTATUS AddDevice(PDRIVER_OBJECT DriverObject, PDEVICE_OBJECT Pdo) {
    PDEVICE_OBJECT fdo = NULL;
    NTSTATUS st = IoCreateDevice(DriverObject, sizeof(ERHAI_BTN_EXT), NULL, FILE_DEVICE_UNKNOWN, 0, FALSE, &fdo);
    if (!NT_SUCCESS(st)) return st;

    ERHAI_BTN_EXT *ext = (ERHAI_BTN_EXT *)fdo->DeviceExtension;
    RtlZeroMemory(ext, sizeof(*ext));
    ext->Self        = fdo;
    ext->Pdo         = Pdo;
    ext->PonApid     = -1;
    ext->GpioApid    = -1;
    ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, Pdo);
    if (!ext->LowerDevice) {
        IoDeleteDevice(fdo);
        return STATUS_NO_SUCH_DEVICE;
    }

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
    DriverObject->MajorFunction[IRP_MJ_PNP]   = DispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = DispatchPower;
    DriverObject->DriverExtension->AddDevice  = AddDevice;
    DriverObject->DriverUnload                = DriverUnload;
    WriteRegDword(L"DriverEntry", 1);
    return STATUS_SUCCESS;
}
