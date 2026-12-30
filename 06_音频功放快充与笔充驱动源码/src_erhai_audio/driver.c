#include <ntifs.h>
#include <ntstrsafe.h>
#include "sia9177.h"
#include "erhai_fastchg.h"
#include "erhai_mic.h"
#include "usb-phy.inc"

VOID SiaUsbPhyGuard (PSIA_DEVICE Dev)
{
    if (!Dev || Dev->Stopping) return;
    UsbClockPoll (Dev, ErhaiFastChgIsUsbHostSafe ());
}

extern VOID ErhaiAmpsCleanup(VOID);

PUCHAR SiaPin(PSIA_DEVICE Dev,ULONG pin){ UNREFERENCED_PARAMETER(Dev); UNREFERENCED_PARAMETER(pin); return NULL; }

VOID
SiaSleep (
    _In_ ULONG Milliseconds
    )
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread (KernelMode, FALSE, &Interval);
}

NTSTATUS
SiaAmpsProbe (PSIA_DEVICE Dev)
{
    UNREFERENCED_PARAMETER(Dev);
    return STATUS_SUCCESS;
}

static VOID SiaRpcPollTimer(PEX_TIMER Timer, PVOID Context)
{
    UNREFERENCED_PARAMETER(Timer);
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
}

static VOID
SiaWorker (PVOID Context)
{
    PSIA_DEVICE Dev = Context;
    BOOLEAN LinkReady = FALSE, TimerHeld = FALSE;
    NTSTATUS Status;
    LARGE_INTEGER Wait;
    PEX_TIMER RpcTimer = ExAllocateTimer(SiaRpcPollTimer, &Dev->WorkEvent, EX_TIMER_HIGH_RESOLUTION);
    for (;;) {
        BOOLEAN RpcFast = Dev->Link && QcomRpcFast();
        BOOLEAN Fast=Dev->Link && (QCH_FAST_POLL(&Dev->Link->Charge) || RpcFast || ErhaiFastChgNeedFastPoll());
        if(Fast && !TimerHeld){ExSetTimerResolution(10000,TRUE);TimerHeld=TRUE;}
        if(!Fast && TimerHeld){ExSetTimerResolution(0,FALSE);TimerHeld=FALSE;}
        Wait.QuadPart = Fast?-10000LL:-200000LL;
        if (RpcFast && RpcTimer) ExSetTimer(RpcTimer, -5000LL, 0, NULL);
        KeWaitForSingleObject (&Dev->WorkEvent, Executive, KernelMode, FALSE,
            RpcFast && RpcTimer ? NULL : &Wait);
        if (RpcFast && RpcTimer) ExCancelTimer(RpcTimer, NULL);
        if (Dev->Stopping) break;
        if(!TimerHeld)ExSetTimerResolution (10000, TRUE);
        Status = STATUS_SUCCESS;
        if (!LinkReady) {
            Status = SiaLinkStart (Dev);
            LinkReady = NT_SUCCESS (Status);
            if (!LinkReady) SiaLinkStop (Dev);
        }
        if (NT_SUCCESS (Status)) {
            SiaLinkPoll (Dev);
            SiaUsbPhyGuard (Dev);
            if (InterlockedCompareExchange (&Dev->Running, 0, 0)) SiaAudioRun (Dev);
            /* 根除流启停竞态死锁：若 SiaStreamStart 清零 IdleEvent 后旋即被 SiaStreamStop 清零 Running 位，
             * SiaAudioRun 不会被调用，此处兜底为所有未运行流置位 IdleEvent，防止 portcls/audiosrv 永久阻塞。 */
            {
                LONG CurRun = InterlockedCompareExchange (&Dev->Running, 0, 0);
                for (ULONG Index = 0; Index < 2; Index++) {
                    if (!(CurRun & (1L << Index))) {
                        KeSetEvent (&Dev->Stream[Index].IdleEvent, IO_NO_INCREMENT, FALSE);
                    }
                }
            }
        }
        if (!NT_SUCCESS(Status)) {
            InterlockedExchange (&Dev->Running, 0);
            for (ULONG Index = 0; Index < 2; Index++) {
                Dev->Stream[Index].Status = Status;
                KeSetEvent (&Dev->Stream[Index].ReadyEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent (&Dev->Stream[Index].IdleEvent, IO_NO_INCREMENT, FALSE);
            }
        }
        if(!TimerHeld)ExSetTimerResolution (0, FALSE);
    }
    if (RpcTimer) ExDeleteTimer(RpcTimer, TRUE, TRUE, NULL);
    if(TimerHeld)ExSetTimerResolution(0,FALSE);
    SiaLinkStop (Dev);
    for (ULONG Index = 0; Index < 2; Index++) {
        KeSetEvent (&Dev->Stream[Index].ReadyEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent (&Dev->Stream[Index].IdleEvent, IO_NO_INCREMENT, FALSE);
    }
    PsTerminateSystemThread (STATUS_SUCCESS);
}

NTSTATUS
SiaHardwareStart (PSIA_DEVICE Dev,PDEVICE_OBJECT Device,PCM_PARTIAL_RESOURCE_DESCRIPTOR Resource)
{
    PHYSICAL_ADDRESS Physical;
    OBJECT_ATTRIBUTES Attributes;
    RtlZeroMemory (Dev, sizeof (*Dev));
    Dev->Pdo=IoGetDeviceAttachmentBaseRef(Device);
    Dev->Gain[0]=Dev->Gain[1]=SIA_GAIN_ONE;
    Dev->MicVolume=SIA_MIC_VOLUME_MAX;
    KeInitializeEvent (&Dev->WorkEvent, SynchronizationEvent, TRUE);
    KeInitializeEvent (&Dev->VoiceDone, NotificationEvent, FALSE);
    KeInitializeEvent (&Dev->RecordDone, NotificationEvent, FALSE);
    KeInitializeSpinLock (&Dev->RecordLock);
    for (ULONG Index = 0; Index < 2; Index++) {
        KeInitializeEvent (&Dev->Stream[Index].IdleEvent, NotificationEvent, TRUE);
        KeInitializeEvent (&Dev->Stream[Index].ReadyEvent, NotificationEvent, FALSE);
        KeInitializeSpinLock (&Dev->Stream[Index].NotifyLock);
    }
    if (Resource && Resource->u.Memory.Length) {
        Dev->SeSize = Resource->u.Memory.Length;
        Dev->Se = MmMapIoSpaceEx (Resource->u.Memory.Start, Dev->SeSize, PAGE_READWRITE | PAGE_NOCACHE);
    }
    InitializeObjectAttributes (&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS Status = PsCreateSystemThread (&Dev->Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, SiaWorker, Dev);
    if (NT_SUCCESS(Status)) SiaVoiceBind(Dev);
    return Status;
}

VOID
SiaStreamStop (PSIA_DEVICE Dev, BOOLEAN Capture)
{
    PSIA_PCM Pcm = &Dev->Stream[Capture != FALSE];
    InterlockedAnd (&Dev->Running, ~(1L << (Capture != FALSE)));
    KeSetEvent (&Dev->WorkEvent, IO_NO_INCREMENT, FALSE);
    if (Dev->Thread) {
        /* 3 秒有界等待，防止极端音频/ADSP 异常下无限期阻塞 portcls SetState 导致扬声器失效并拖死桌面 */
        LARGE_INTEGER Timeout;
        Timeout.QuadPart = -30000000LL;
        (VOID)KeWaitForSingleObject (&Pcm->IdleEvent, Executive, KernelMode, FALSE, &Timeout);
    }
    if (Pcm->PcmSize) Pcm->ReadOffset = (ULONG)((ULONGLONG)Pcm->PlayedBytes % Pcm->PcmSize);
}

NTSTATUS
SiaStreamStart (PSIA_DEVICE Dev, BOOLEAN Capture)
{
    PSIA_PCM Pcm = &Dev->Stream[Capture != FALSE];
    LONG Bit = 1L << (Capture != FALSE);
    if (Dev->Stopping || !Dev->Thread || !Pcm->Pcm || !Pcm->PcmSize || Dev->RetainedDma) return STATUS_DEVICE_NOT_READY;
    if (InterlockedCompareExchange (&Dev->Running, 0, 0) & Bit) return STATUS_SUCCESS;
    Pcm->Status = STATUS_PENDING;
    KeClearEvent (&Pcm->IdleEvent);
    KeClearEvent (&Pcm->ReadyEvent);
    InterlockedOr (&Dev->Running, Bit);
    KeSetEvent (&Dev->WorkEvent, IO_NO_INCREMENT, FALSE);
    if(Capture) {
        LARGE_INTEGER Timeout;Timeout.QuadPart=-100000000LL;
        NTSTATUS Status=KeWaitForSingleObject(&Pcm->ReadyEvent,Executive,KernelMode,FALSE,&Timeout);
        if(Status!=STATUS_SUCCESS){SiaStreamStop(Dev,Capture);return STATUS_IO_TIMEOUT;}
        return Pcm->Status;
    }
    return STATUS_SUCCESS;
}

VOID
SiaHardwareStop (PSIA_DEVICE Dev)
{
    PVOID ThreadObject;
    InterlockedExchange (&Dev->Stopping, 1);
    KeSetEvent(&Dev->VoiceDone, IO_NO_INCREMENT, FALSE);
    InterlockedExchange (&Dev->RecordRequested, 0);
    KeSetEvent(&Dev->RecordDone, IO_NO_INCREMENT, FALSE);
    SiaVoiceBind(NULL);
    InterlockedExchange (&Dev->Running, 0);
    if (Dev->Thread) {
        KeSetEvent (&Dev->WorkEvent, IO_NO_INCREMENT, FALSE);
        if (NT_SUCCESS (ObReferenceObjectByHandle (Dev->Thread, SYNCHRONIZE, *PsThreadType, KernelMode, &ThreadObject, NULL))) {
            KeWaitForSingleObject (ThreadObject, Executive, KernelMode, FALSE, NULL);
            ObDereferenceObject (ThreadObject);
        }
        ZwClose (Dev->Thread);
        Dev->Thread = NULL;
    }
    UsbClockStop (Dev);
    ErhaiMicCleanup();
    ErhaiAmpsCleanup();
    if (Dev->Se) MmUnmapIoSpace (Dev->Se, Dev->SeSize);
    Dev->Se = Dev->Gcc = NULL;
    if(Dev->Pdo){ObDereferenceObject(Dev->Pdo);Dev->Pdo=NULL;}
}
