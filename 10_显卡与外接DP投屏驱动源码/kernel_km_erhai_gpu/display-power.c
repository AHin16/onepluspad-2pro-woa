#include "adapter.h"

/*
 * OnePlus Pad 2 Pro (erhai) Display Power & Backlight Bridge
 * 桥接 Windows 原生 DXGK_BRIGHTNESS_INTERFACE 到双 KTZ8868 背光驱动 (\Device\ErhaiBacklight)
 */

#define A830_BRIGHTNESS_DURATION_MS 180u
#define A830_BRIGHTNESS_INTERVAL_MS 9u
#define A830_BRIGHTNESS_MAX_ADVANCE_MS 18u

#define IOCTL_ERHAI_BL_SET_RAW CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)

static USHORT ErhaiBacklightCode(UCHAR pct) {
    if (pct == 0) return 45u; // 最低可见亮度，避免手滑拉黑
    if (pct >= 100) return 2047u;
    ULONG p = pct;
    ULONG code = 45u + (p * p * 1402u + p * 60000u) / 10000u;
    if (code > 2047u) code = 2047u;
    return (USHORT)code;
}

static NTSTATUS ErhaiSetBacklightRaw(ULONG code) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_SUCCESS;
    if (code > 2047u) code = 2047u;

    UNICODE_STRING devName = RTL_CONSTANT_STRING(L"\\Device\\ErhaiBacklight");
    PFILE_OBJECT fileObj = NULL;
    PDEVICE_OBJECT devObj = NULL;
    NTSTATUS status = IoGetDeviceObjectPointer(&devName, FILE_ALL_ACCESS, &fileObj, &devObj);
    if (!NT_SUCCESS(status)) {
        // 开机极早期 erhai_bl 尚未就绪时不阻断显示驱动启动
        return STATUS_SUCCESS;
    }

    KEVENT ev;
    IO_STATUS_BLOCK iosb = {0};
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    PIRP irp = IoBuildDeviceIoControlRequest(
        IOCTL_ERHAI_BL_SET_RAW, devObj,
        &code, sizeof(code), NULL, 0, FALSE, &ev, &iosb);
    if (!irp) {
        ObDereferenceObject(fileObj);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    status = IoCallDriver(devObj, irp);
    if (status == STATUS_PENDING) {
        LARGE_INTEGER timeout;
        timeout.QuadPart = -5000000LL; /* 500ms 保护，防止关机时背光驱动已停止导致无限阻塞 */
        if (KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, &timeout) == STATUS_TIMEOUT) {
            IoCancelIrp(irp);
            LARGE_INTEGER cancelTo;
            cancelTo.QuadPart = -5000000LL; /* 取消后同样加 500ms 兜底防永久阻塞 */
            KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, &cancelTo);
            status = STATUS_IO_TIMEOUT;
        } else {
            status = iosb.Status;
        }
    }
    ObDereferenceObject(fileObj);
    return status;
}

static NTSTATUS Send(UCHAR command, USHORT brightness) {
    if (command == 0x51) {
        return ErhaiSetBacklightRaw((ULONG)brightness);
    }
    if (command == 0x28) {
        // 熄屏：关闭双 KTZ8868 背光
        return ErhaiSetBacklightRaw(0u);
    }
    // 0x29 亮屏：由后续 QueueFade 平滑恢复亮度
    return STATUS_SUCCESS;
}

static NTSTATUS Panel(A830_ADAPTER *a, BOOLEAN on) {
    if (a->PanelOn == on) return STATUS_SUCCESS;
    LONG act = ReadAcquire(&a->LastPowerAction);
    BOOLEAN isShutdown = (act == PowerActionShutdown || act == PowerActionShutdownReset || act == PowerActionShutdownOff);
    NTSTATUS status = STATUS_SUCCESS;
    if (!on) {
        /* 熄屏：先关双 KTZ8868 背光 -> 面板双路 DCS 休眠与双 INTF 停扫 -> 释放 0.5ms 全局时钟拉升 -> 降 GPU Host 轨 */
        status = Send(0x28, 0);
        if (NT_SUCCESS(status)) {
            a->PanelOn = FALSE;
            a->PanelBrightness = 0;
            if (!isShutdown && !a->Stopping) {
                BOOLEAN extAlive = (ReadAcquire(&a->ExtPathActive) != 0) || A830DpuExtIsRunning(a);
                if (a->DisplayPowerCb) ExNotifyCallback(a->DisplayPowerCb, NULL, NULL);
                (VOID)A830DpuPanelPower(a, FALSE);
                /* 仅当无外接显示器运行时才释放 0.5ms 全局定时并拉低 GPU/Host 轨压，避免“仅第二屏”或合盖外接投屏时掉电/卡顿 */
                if (!extAlive) {
                    if (a->TimerResActual) {
                        ExSetTimerResolution(0, FALSE);
                        a->TimerResActual = 0;
                    }
                    a->Hardware.DisplayInactive = TRUE;
                    a->Hardware.PanelEnginesStopped = A830DpuEnginesStopped(a);
                    GpuHostRailsSet(&a->Hardware, a->Hardware.PanelEnginesStopped ? 2 : 1);
                } else {
                    a->Hardware.DisplayInactive = FALSE;
                    a->Hardware.PanelEnginesStopped = FALSE;
                }
            }
        }
    } else {
        /* 亮屏：先恢复 0.5ms 时钟精度与 Host 满压 -> 唤醒面板双路与双 INTF -> 广播唤醒外设 -> 再由 QueueFade 恢复背光 */
        if (!a->TimerResActual && !a->Stopping) {
            a->TimerResActual = ExSetTimerResolution(5000, TRUE);
        }
        a->Hardware.DisplayInactive = FALSE;
        a->Hardware.PanelEnginesStopped = FALSE;
        GpuHostRailsSet(&a->Hardware, 0);
        (VOID)A830DpuPanelPower(a, TRUE);
        if (a->DisplayPowerCb && !isShutdown && !a->Stopping) ExNotifyCallback(a->DisplayPowerCb, (PVOID)1, NULL);
        status = Send(0x29, 0);
        if (NT_SUCCESS(status)) {
            a->PanelOn = TRUE;
        }
    }
    return status;
}

NTSTATUS A830PanelRefresh(ULONG hz) {
    UNREFERENCED_PARAMETER(hz);
    return STATUS_SUCCESS;
}

static VOID Reference(PVOID context) { UNREFERENCED_PARAMETER(context); }

static NTSTATUS Levels(PVOID context, ULONG bytes, PUCHAR count, PUCHAR levels) {
    UNREFERENCED_PARAMETER(context);
    *count = 101;
    if (bytes < 101) return STATUS_BUFFER_TOO_SMALL;
    for (ULONG i = 0; i < 101; i++) levels[i] = (UCHAR)i;
    return STATUS_SUCCESS;
}

static NTSTATUS Get(PVOID context, PUCHAR brightness) {
    *brightness = ((A830_ADAPTER *)context)->Brightness;
    return STATUS_SUCCESS;
}

static USHORT Target(A830_ADAPTER *a) {
    return ReadAcquire(&a->DisplayBlanked) || ReadAcquire(&a->DisplayOverrides)
        ? 0u
        : ErhaiBacklightCode(a->Brightness);
}

static NTSTATUS Adjust(A830_ADAPTER *a, BOOLEAN off) {
    LONGLONG position = 0, origin = 0;
    ULONGLONG tick = 0;
    ULONG elapsed = 0, failures = 0;
    USHORT previous = MAXUSHORT;
    NTSTATUS status = STATUS_SUCCESS;
    PEX_TIMER timer = NULL;
    BOOLEAN timerAttempted = FALSE;

    for (;;) {
        USHORT target = off ? 0u : Target(a);
        if (!a->PanelOn || (!off && (a->Stopping || !a->AdapterOn || !a->MonitorOn)) || a->PanelBrightness == target) break;
        ULONGLONG now = KeQueryInterruptTime();
        if (!tick) position = (LONGLONG)a->PanelBrightness * 65536;
        if (previous != target) { origin = position; elapsed = 0; previous = target; }
        ULONGLONG dt = tick ? (now - tick) / 10000 : A830_BRIGHTNESS_INTERVAL_MS;
        tick = now;
        elapsed = (ULONG)min(elapsed + min(max(dt, 1ULL), (ULONGLONG)A830_BRIGHTNESS_MAX_ADVANCE_MS), (ULONGLONG)A830_BRIGHTNESS_DURATION_MS);
        LONGLONG t = (LONGLONG)elapsed * 65536 / A830_BRIGHTNESS_DURATION_MS;
        LONGLONG s = t * t / 65536 * (196608 - 2 * t) / 65536;
        position = origin + ((LONGLONG)target * 65536 - origin) * s / 65536;
        USHORT next = (USHORT)((position + 32768) / 65536);
        if (next != a->PanelBrightness) {
            status = Send(0x51, next);
            if (NT_SUCCESS(status)) { a->PanelBrightness = next; failures = 0; }
            else {
                if (status != STATUS_DEVICE_BUSY || ++failures >= 3) break;
                position = (LONGLONG)a->PanelBrightness * 65536;
                previous = MAXUSHORT;
            }
        }
        if (!timerAttempted) { timer = ExAllocateTimer(NULL, NULL, EX_TIMER_HIGH_RESOLUTION); timerAttempted = TRUE; }
        if (!off) KeReleaseMutex(&a->DisplayPowerLock, FALSE);
        if (timer) {
            ExSetTimer(timer, -(LONGLONG)A830_BRIGHTNESS_INTERVAL_MS * 10000, 0, NULL);
            KeWaitForSingleObject(timer, Executive, KernelMode, FALSE, NULL);
        } else {
            LARGE_INTEGER pause;
            pause.QuadPart = -(LONGLONG)A830_BRIGHTNESS_INTERVAL_MS * 10000;
            KeDelayExecutionThread(KernelMode, FALSE, &pause);
        }
        if (!off) {
            KeWaitForSingleObject(&a->DisplayPowerLock, Executive, KernelMode, FALSE, NULL);
            if (a->PanelBrightness != next) { tick = 0; previous = MAXUSHORT; }
        }
    }
    if (timer) ExDeleteTimer(timer, TRUE, TRUE, NULL);
    return status;
}

static VOID Fade(PDEVICE_OBJECT device, PVOID context) {
    UNREFERENCED_PARAMETER(device);
    A830_ADAPTER *a = context;
    KeWaitForSingleObject(&a->DisplayPowerLock, Executive, KernelMode, FALSE, NULL);
    Adjust(a, FALSE);
    a->BrightnessQueued = FALSE;
    KeSetEvent(&a->BrightnessIdle, IO_NO_INCREMENT, FALSE);
    KeReleaseMutex(&a->DisplayPowerLock, FALSE);
    A830WakeDisplay(a);
}

VOID A830BrightnessStop(A830_ADAPTER *a) {
    KeWaitForSingleObject(&a->BrightnessIdle, Executive, KernelMode, FALSE, NULL);
    KeWaitForSingleObject(&a->DisplayPowerLock, Executive, KernelMode, FALSE, NULL);
    KeReleaseMutex(&a->DisplayPowerLock, FALSE);
}

NTSTATUS A830DisplayRelease(A830_ADAPTER *a) {
    KeWaitForSingleObject(&a->DisplayPowerLock, Executive, KernelMode, FALSE, NULL);
    InterlockedExchange(&a->DisplayBlanked, 0);
    NTSTATUS status = Panel(a, TRUE);
    USHORT brightness = ErhaiBacklightCode(a->Brightness);
    if (NT_SUCCESS(status)) status = Send(0x51, brightness);
    if (NT_SUCCESS(status)) a->PanelBrightness = brightness;
    KeReleaseMutex(&a->DisplayPowerLock, FALSE);
    return status;
}

static VOID QueueFade(A830_ADAPTER *a) {
    if (a->PanelOn && a->AdapterOn && a->MonitorOn && !a->Stopping && !a->BrightnessQueued && a->PanelBrightness != Target(a)) {
        a->BrightnessQueued = TRUE;
        KeClearEvent(&a->BrightnessIdle);
        IoQueueWorkItem(a->BrightnessWork, Fade, DelayedWorkQueue, a);
    }
}

VOID A830BrightnessUpdate(A830_ADAPTER *a) {
    if (!a->PanelOn || a->BrightnessQueued || a->PanelBrightness == Target(a)) return;
    /* 零超时试锁：绝不让 A830Worker 调度线程阻塞在熄屏/亮屏背光渐变 I2C 锁上 */
    LARGE_INTEGER zero = {0};
    if (KeWaitForSingleObject(&a->DisplayPowerLock, Executive, KernelMode, FALSE, &zero) != STATUS_SUCCESS) return;
    QueueFade(a);
    KeReleaseMutex(&a->DisplayPowerLock, FALSE);
}

static NTSTATUS Set(PVOID context, UCHAR brightness) {
    A830_ADAPTER *a = context;
    if (brightness > 100) return STATUS_INVALID_PARAMETER;
    KeWaitForSingleObject(&a->DisplayPowerLock, Executive, KernelMode, FALSE, NULL);
    a->Brightness = brightness;
    QueueFade(a);
    KeReleaseMutex(&a->DisplayPowerLock, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS A830BrightnessInterface(PVOID context, PQUERY_INTERFACE query) {
    static const GUID guid = {0xfde5bba4, 0xb3f9, 0x46fb, {0xbd, 0xaa, 0x07, 0x28, 0xce, 0x31, 0x00, 0xb4}};
    if (!RtlEqualMemory(query->InterfaceType, &guid, sizeof(guid)) || query->Version != 1) return STATUS_NOT_SUPPORTED;
    if (query->Size < sizeof(DXGK_BRIGHTNESS_INTERFACE) || !query->Interface) return STATUS_INVALID_PARAMETER;
    DXGK_BRIGHTNESS_INTERFACE value = {sizeof(value), 1, context, Reference, Reference, Levels, Set, Get};
    *(DXGK_BRIGHTNESS_INTERFACE *)query->Interface = value;
    return STATUS_SUCCESS;
}

NTSTATUS A830DisplayPower(A830_ADAPTER *a, ULONG uid, BOOLEAN on) {
    if (uid && uid != DISPLAY_ADAPTER_HW_ID) return STATUS_SUCCESS;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    KeWaitForSingleObject(&a->DisplayPowerLock, Executive, KernelMode, FALSE, NULL);
    NTSTATUS status = STATUS_SUCCESS;
    if (uid) a->AdapterOn = on; else a->MonitorOn = on;
    on = a->AdapterOn && a->MonitorOn;
    /* 亮屏恢复时清除之前熄屏遗留的 DisplayBlanked，避免 DWM 尚未翻页前背光卡死在 0 */
    if (on) InterlockedExchange(&a->DisplayBlanked, 0);
    LONG act = ReadAcquire(&a->LastPowerAction);
    BOOLEAN isShutdown = (act == PowerActionShutdown || act == PowerActionShutdownReset || act == PowerActionShutdownOff);
    if (a->PanelOn != on && !on && !isShutdown) status = Adjust(a, TRUE);
    if (NT_SUCCESS(status)) status = Panel(a, on);
    if (on && NT_SUCCESS(status)) QueueFade(a);
    KeReleaseMutex(&a->DisplayPowerLock, FALSE);
    return status;
}
