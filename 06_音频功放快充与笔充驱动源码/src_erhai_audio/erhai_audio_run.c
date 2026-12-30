/* 一加 Pad 2 Pro (erhai) AudioReach 全双工音频引擎
 *   - 播放通路 (Dev->Stream[0], bit 0):
 *       WaveRT 48kHz/24-bit 立体声 -> 48kHz/16-bit 4ch [L,R,L,R] -> AudioReach 8-slot TDM -> 6×AW88261 (8 扬声器)
 *   - 录音通路 (Dev->Stream[1], bit 1):
 *       WCD9390/WCD9395 (AMIC1/AMIC5 -> ADC1/ADC4 -> SoundWire TX) -> LPASS TX Macro DEC0/DEC1
 *       -> AudioReach LPAIF_RXTX CODEC_TX3 -> WaveRT 48kHz/16-bit 立体声
 *   - 两个方向各自拥有独立的 256 KiB DMA 窗口、独立的 GPR 数据端口与令牌段，支持独立启停及同时全双工运行。
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include "sia9177.h"
#include "../qcom-smmu/client.h"
#include "ar/AudioSequence.h"
#include "ar/PianoGpr.h"
#include "erhai_mic.h"

#define ERHAI_SHM_SIZE              0x80000u /* 512 KiB 总窗口 */
#define ERHAI_HALF_SHM_SIZE         0x40000u /* 播放 [0..256K), 录音 [256K..512K) */
#define ERHAI_PERIOD_FRAMES         240u     /* 5 ms @ 48 kHz */
#define ERHAI_PLAY_PERIOD_BYTES     (ERHAI_PERIOD_FRAMES * 4u * 2u) /* 4ch * 16bit = 1920 bytes */
#define ERHAI_WAVERT_PLAY_BYTES     (ERHAI_PERIOD_FRAMES * SIA_PCM_FRAME) /* 2ch * 24bit = 1440 bytes */
#define ERHAI_CAP_PERIOD_BYTES      (ERHAI_PERIOD_FRAMES * SIA_CAPTURE_FRAME) /* 2ch * 16bit = 960 bytes */
#define ERHAI_PUMP_SLOTS            16u
#define ERHAI_PUMP_DEPTH            4u
#define ERHAI_AR_PORT_CAP_DATA      (AR_PORT_DATA + 1u)
#define ERHAI_CMD_TIMEOUT_MS        5000ULL
#define ERHAI_AUDIO_TAG             'rErA'

/* 由 erhai_aw88261.c 提供 */
extern BOOLEAN ErhaiTdmPins(BOOLEAN enable);
extern NTSTATUS ErhaiAmpsProbe(VOID);
extern int ErhaiAmpsOn(void *ctx);
extern int ErhaiAmpsOff(void *ctx);
extern BOOLEAN ErhaiAmpsHealthy(VOID);
extern VOID ErhaiAmpsCleanup(VOID);

static ULONG gPlayGen = 0;
static ULONG gCapGen = 1;

static ULONGLONG ErhaiNowMs(VOID) {
    return KeQueryInterruptTime() / 10000ULL;
}

/* 保留给 charge.c / wavert.cpp 调用的兼容接口 */
VOID SiaVoiceInit(PDRIVER_OBJECT Driver) { UNREFERENCED_PARAMETER(Driver); }
VOID SiaVoiceBind(PSIA_DEVICE Dev) { UNREFERENCED_PARAMETER(Dev); }
NTSTATUS SiaVoiceControl(PIRP Irp, PULONG Bytes) { UNREFERENCED_PARAMETER(Irp); *Bytes = 0; return STATUS_NOT_SUPPORTED; }
NTSTATUS SiaRecordControl(PIRP Irp, PULONG Bytes) { UNREFERENCED_PARAMETER(Irp); *Bytes = 0; return STATUS_NOT_SUPPORTED; }
NTSTATUS SiaRecordDiagnostics(PIRP Irp, PULONG Bytes) { UNREFERENCED_PARAMETER(Irp); *Bytes = 0; return STATUS_NOT_SUPPORTED; }
VOID SiaRecordDetach(PFILE_OBJECT File) { UNREFERENCED_PARAMETER(File); }

NTSTATUS SiaDspMemoryAcquire(VOID) {
    const QCOM_SMMU_STREAM streams[] = { { 0x1001, 0x80 }, { 0x1041, 0x20 } };
    QCOM_SMMU_REPLY reply;
    return QcomSmmuRoute('ODUA', 2, streams, &reply);
}

typedef enum _CAP_PHASE {
    CapIdle = 0,
    CapClockUp,
    CapHwOn,
    CapGraph,
    CapHwOff,
    CapClockDown
} CAP_PHASE;

typedef struct _PLAY_STATE {
    BOOLEAN Active;
    BOOLEAN Streaming;
    BOOLEAN ReadySignaled;
    ArSpeakerPlan Plan;
    ArSeq Seq;
    ArPump Pump;
    ULONGLONG CmdDeadline;
    ULONGLONG HealthDeadline;
    NTSTATUS LastStatus;
    UCHAR Raw[ERHAI_WAVERT_PLAY_BYTES];
} PLAY_STATE;

typedef struct _CAP_STATE {
    CAP_PHASE Phase;
    BOOLEAN Streaming;
    BOOLEAN ReadySignaled;
    ULONG TokenBase;
    ArMicPlan Plan;
    ArSeq Clocks;
    ArSeq Graph;
    ArPump Pump;
    ULONGLONG CmdDeadline;
    ULONGLONG LastDiagMs;
    NTSTATUS LastStatus;
    LONG PeakSample;
    ULONG TotalPeriods;
    ULONGLONG TotalBytes;
    CHAR LastFailStep[48];
    LONG LastArErr;
    ULONG LastDspStatus;
    NTSTATUS LastSendStatus;
    ULONG RxCount;
    ULONG LastRxOp;
    ULONG LastRxDstPort;
    ULONG LastRxTok;
} CAP_STATE;

typedef struct _ERHAI_AUDIO_CTX {
    PLAY_STATE Play;
    CAP_STATE Cap;
    SIA_GPR_PACKET Rx;
    UCHAR Tx[SIA_GPR_MAX];
} ERHAI_AUDIO_CTX;

static const CHAR *CapPhaseName(CAP_PHASE p) {
    switch (p) {
    case CapIdle:      return "Idle";
    case CapClockUp:   return "ClockUp";
    case CapHwOn:      return "HwOn";
    case CapGraph:     return "Graph";
    case CapHwOff:     return "HwOff";
    case CapClockDown: return "ClockDown";
    default:           return "?";
    }
}

/* 将麦克风采集状态与电平写入注册表便于实时诊断 */
static VOID ErhaiWriteMicDiag(const CAP_STATE *Cap) {
    ERHAI_MIC_DIAG Hw;
    CHAR Buf[384];
    WCHAR WBuf[384];
    UNICODE_STRING KeyPath, ValName;
    OBJECT_ATTRIBUTES ObjAttr;
    HANDLE hKey = NULL;

    ErhaiMicGetDiag(&Hw);
    RtlStringCbPrintfA(Buf, sizeof(Buf),
        "phase=%s stream=%u st=0x%08X txSt=0x%08X rx=%u(op=0x%X,p=%u,t=0x%X) | vrm=0x%X(0x%08X) tx=%u(v0x%X) rx=%u(v0x%X) wcd=0x%02X/v%u hw=%s | arErr=%d dsp=0x%X step=%s | ret=%u bytes=%llu peak=%d",
        CapPhaseName(Cap->Phase),
        Cap->Streaming ? 1u : 0u,
        (ULONG)Cap->LastStatus,
        (ULONG)Cap->LastSendStatus,
        Cap->RxCount, Cap->LastRxOp, Cap->LastRxDstPort, Cap->LastRxTok,
        Hw.VrmMask, (ULONG)Hw.VrmStatus,
        Hw.TxSlave, Hw.TxVersion,
        Hw.RxSlave, Hw.RxVersion,
        Hw.WcdChipId, Hw.WcdVariant,
        Hw.Phase[0] ? Hw.Phase : "-",
        Cap->LastArErr, Cap->LastDspStatus,
        Cap->LastFailStep[0] ? Cap->LastFailStep : "-",
        Cap->TotalPeriods,
        (unsigned long long)Cap->TotalBytes,
        Cap->PeakSample);

    ULONG Len = 0;
    while (Buf[Len] && Len + 1 < RTL_NUMBER_OF(WBuf)) {
        WBuf[Len] = (WCHAR)(UCHAR)Buf[Len];
        Len++;
    }
    WBuf[Len] = L'\0';

    RtlInitUnicodeString(&KeyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\sia9177\\Parameters");
    InitializeObjectAttributes(&ObjAttr, &KeyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateKey(&hKey, KEY_SET_VALUE, &ObjAttr, 0, NULL, REG_OPTION_NON_VOLATILE, NULL))) {
        RtlInitUnicodeString(&ValName, L"ErhaiMicDiag");
        ZwSetValueKey(hKey, &ValName, 0, REG_SZ, WBuf, (Len + 1) * sizeof(WCHAR));
        ZwClose(hKey);
    }
}

/* 将 WaveRT 播放环形缓冲里的 24-bit 立体声读取、应用音量/静音增益并打包为 16-bit 4ch 写入 ADSP DMA 槽 */
static VOID ErhaiFillPlaySlot(PSIA_DEVICE Dev, PUCHAR Shm, ULONG Slot, UCHAR *Raw) {
    PSIA_PCM Pcm = &Dev->Stream[0];
    SHORT *Dst = (SHORT *)(Shm + Slot * ERHAI_PLAY_PERIOD_BYTES);
    LONG Gains[2];

    for (ULONG c = 0; c < 2; c++) {
        Gains[c] = InterlockedCompareExchange(&Dev->Muted[c], 0, 0)
            ? 0 : InterlockedCompareExchange(&Dev->Gain[c], 0, 0);
    }

    if (!Pcm->Pcm || !Pcm->PcmSize) {
        RtlZeroMemory(Dst, ERHAI_PLAY_PERIOD_BYTES);
        return;
    }

    ULONG First = min(ERHAI_WAVERT_PLAY_BYTES, Pcm->PcmSize - Pcm->ReadOffset);
    KeMemoryBarrier();
    RtlCopyMemory(Raw, Pcm->Pcm + Pcm->ReadOffset, First);
    if (First < ERHAI_WAVERT_PLAY_BYTES) {
        RtlCopyMemory(Raw + First, Pcm->Pcm, ERHAI_WAVERT_PLAY_BYTES - First);
    }
    Pcm->ReadOffset = (Pcm->ReadOffset + ERHAI_WAVERT_PLAY_BYTES) % Pcm->PcmSize;

    for (ULONG f = 0; f < ERHAI_PERIOD_FRAMES; f++) {
        const UCHAR *p = Raw + f * 6u;
        LONG sL = (LONG)(((ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16)) << 8) >> 8;
        LONG sR = (LONG)(((ULONG)p[3] | ((ULONG)p[4] << 8) | ((ULONG)p[5] << 16)) << 8) >> 8;
        sL = (LONG)(((LONGLONG)sL * Gains[0]) / SIA_GAIN_ONE) >> 8;
        sR = (LONG)(((LONGLONG)sR * Gains[1]) / SIA_GAIN_ONE) >> 8;
        if (sL > 32767) sL = 32767; else if (sL < -32768) sL = -32768;
        if (sR > 32767) sR = 32767; else if (sR < -32768) sR = -32768;
        Dst[f * 4 + 0] = (SHORT)sL;
        Dst[f * 4 + 1] = (SHORT)sR;
        Dst[f * 4 + 2] = (SHORT)sL;
        Dst[f * 4 + 3] = (SHORT)sR;
    }
    KeMemoryBarrier();
}

static VOID ErhaiAdvanceStream(PSIA_PCM Pcm, ULONG Bytes) {
    if (!Pcm->PcmSize || !Bytes) return;
    KIRQL Irql;
    ULONGLONG Before = (ULONGLONG)InterlockedExchangeAdd64(&Pcm->PlayedBytes, (LONGLONG)Bytes);
    KeAcquireSpinLock(&Pcm->NotifyLock, &Irql);
    if (Pcm->NotifyEvent && Pcm->NotifyBytes &&
        Before / Pcm->NotifyBytes != (Before + Bytes) / Pcm->NotifyBytes) {
        KeSetEvent(Pcm->NotifyEvent, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&Pcm->NotifyLock, Irql);
}

/* 将 ADSP 采集回来的 48kHz/16-bit 立体声写入 WaveRT 录音环形缓冲区并推进游标 */
static VOID ErhaiDeliverCaptureSlot(PSIA_DEVICE Dev, CAP_STATE *Cap, PUCHAR CapShm, ULONG Slot, ULONG Offset, ULONG DataBytes) {
    PSIA_PCM Pcm = &Dev->Stream[1];
    if (!DataBytes || (DataBytes & 3u)) return;
    if (Offset + DataBytes > ERHAI_CAP_PERIOD_BYTES) return;

    const SHORT *Src = (const SHORT *)(CapShm + Slot * ERHAI_CAP_PERIOD_BYTES + Offset);
    ULONG Samples = DataBytes / sizeof(SHORT);
    KeMemoryBarrier();

    /* 麦克风音量缩放：SIA_MIC_VOLUME_MAX(100% 滑块) -> 1024 (1.0x 硬件原厂标定增益)，最低步静音 */
    LONG MicVol = InterlockedCompareExchange(&Dev->MicVolume, 0, 0);
    LONG ScaleQ10 = (MicVol <= SIA_MIC_VOLUME_STEP) ? 0 : (MicVol * 1024L) / SIA_MIC_VOLUME_MAX;
    if (ScaleQ10 > 1024L) ScaleQ10 = 1024L;

    SHORT Tmp[ERHAI_PERIOD_FRAMES * 2];
    LONG Peak = 0;
    for (ULONG i = 0; i < Samples; i++) {
        LONG v = (LONG)Src[i];
        if (ScaleQ10 != 1024L) {
            v = (v * ScaleQ10) >> 10;
        }
        if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
        LONG absV = (v < 0) ? -v : v;
        if (absV > Peak) Peak = absV;
        Tmp[i] = (SHORT)v;
    }

    Cap->PeakSample = Peak;
    Cap->TotalPeriods++;
    Cap->TotalBytes += DataBytes;

    if (!Pcm->Pcm || !Pcm->PcmSize) return;

    ULONG First = min(DataBytes, Pcm->PcmSize - Pcm->ReadOffset);
    RtlCopyMemory(Pcm->Pcm + Pcm->ReadOffset, Tmp, First);
    if (First < DataBytes) {
        RtlCopyMemory(Pcm->Pcm, ((const UCHAR *)Tmp) + First, DataBytes - First);
    }
    Pcm->ReadOffset = (Pcm->ReadOffset + DataBytes) % Pcm->PcmSize;
    KeMemoryBarrier();
    ErhaiAdvanceStream(Pcm, DataBytes);
}

static VOID PlayFailEarly(PSIA_DEVICE Dev, NTSTATUS Status) {
    Dev->Stream[0].Status = Status;
    InterlockedAnd(&Dev->Running, ~1L);
    KeSetEvent(&Dev->Stream[0].ReadyEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Dev->Stream[0].IdleEvent, IO_NO_INCREMENT, FALSE);
}

static VOID CapFinishIdle(PSIA_DEVICE Dev, CAP_STATE *Cap, BOOLEAN Failed) {
    if (Failed) {
        if (NT_SUCCESS(Cap->LastStatus)) Cap->LastStatus = STATUS_IO_DEVICE_ERROR;
        Dev->Stream[1].Status = Cap->LastStatus;
        InterlockedAnd(&Dev->Running, ~2L);
    }
    Cap->Phase = CapIdle;
    Cap->Streaming = FALSE;
    ErhaiWriteMicDiag(Cap);
    KeSetEvent(&Dev->Stream[1].ReadyEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Dev->Stream[1].IdleEvent, IO_NO_INCREMENT, FALSE);
}

static VOID CapRecordSeqFailure(CAP_STATE *Cap, const ArSeq *Seq) {
    Cap->LastArErr = Seq->error;
    Cap->LastDspStatus = Seq->error_status;
    RtlStringCbCopyA(Cap->LastFailStep, sizeof(Cap->LastFailStep), ar_seq_step_name(Seq, Seq->failed_step));
    if (NT_SUCCESS(Cap->LastStatus)) Cap->LastStatus = STATUS_IO_DEVICE_ERROR;
}

VOID SiaAudioRun(PSIA_DEVICE Dev) {
    PUCHAR Shm = NULL;
    PHYSICAL_ADDRESS ShmPhys = { 0 };
    ERHAI_AUDIO_CTX *Ctx = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Dev->Running || Dev->Stopping) return;

    Status = SiaDspMemoryAcquire();
    if (!NT_SUCCESS(Status)) goto fail_init;

    PHYSICAL_ADDRESS Low = { 0 }, High = { 0 }, Boundary = { 0 };
    High.QuadPart = 0xFFFFFFFFLL;
    Shm = (PUCHAR)MmAllocateContiguousMemorySpecifyCache(ERHAI_SHM_SIZE, Low, High, Boundary, MmNonCached);
    if (!Shm) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto fail_init;
    }
    ShmPhys = MmGetPhysicalAddress(Shm);
    if (ShmPhys.HighPart || (ULONGLONG)ShmPhys.QuadPart + ERHAI_SHM_SIZE > 0x100000000ULL) {
        Status = STATUS_CONFLICTING_ADDRESSES;
        goto fail_init;
    }
    RtlZeroMemory(Shm, ERHAI_SHM_SIZE);

    Ctx = (ERHAI_AUDIO_CTX *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*Ctx), ERHAI_AUDIO_TAG);
    if (!Ctx) {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto fail_init;
    }
    RtlZeroMemory(Ctx, sizeof(*Ctx));

    for (;;) {
        ULONGLONG Now = ErhaiNowMs();
        LONG RunBits = InterlockedCompareExchange(&Dev->Running, 0, 0);
        BOOLEAN WantPlay = ((RunBits & 1L) != 0) && !Dev->Stopping;
        BOOLEAN WantCap  = ((RunBits & 2L) != 0) && !Dev->Stopping;

        if (!Ctx->Play.Active && Ctx->Cap.Phase == CapIdle && !WantPlay && !WantCap) {
            break;
        }

        /* ---- 0. 按需启动播放或录音子状态机 ---- */
        if (WantPlay && !Ctx->Play.Active) {
            NTSTATUS PlaySt = ErhaiAmpsProbe();
            if (NT_SUCCESS(PlaySt) && !ErhaiTdmPins(TRUE)) {
                PlaySt = STATUS_DEVICE_CONFIGURATION_ERROR;
            }
            if (!NT_SUCCESS(PlaySt)) {
                ErhaiAmpsOff(NULL);
                ErhaiTdmPins(FALSE);
                PlayFailEarly(Dev, PlaySt);
            } else {
                RtlZeroMemory(&Ctx->Play, sizeof(Ctx->Play));
                ar_speaker_defaults(&Ctx->Play.Plan);
                Ctx->Play.Plan.buffer_phys = (ULONGLONG)ShmPhys.LowPart;
                Ctx->Play.Plan.buffer_bytes = ERHAI_HALF_SHM_SIZE;
                Ctx->Play.Plan.amps_on = ErhaiAmpsOn;
                Ctx->Play.Plan.amps_off = ErhaiAmpsOff;

                unsigned StepCount = 0;
                const ArStep *Steps = ar_speaker_steps_held(0, 0, &StepCount);
                ar_seq_init(&Ctx->Play.Seq, Steps, StepCount, AR_PORT_APM, AR_PORT_PRM,
                            0x1000u + ((gPlayGen++) % 255u) * 0x200u, &Ctx->Play.Plan);
                Ctx->Play.Active = TRUE;
                Ctx->Play.LastStatus = STATUS_SUCCESS;
            }
        }

        if (WantCap && Ctx->Cap.Phase == CapIdle) {
            RtlZeroMemory(&Ctx->Cap, sizeof(Ctx->Cap));
            ar_mic_defaults(&Ctx->Cap.Plan);
            Ctx->Cap.Plan.buffer_phys = (ULONGLONG)ShmPhys.LowPart + ERHAI_HALF_SHM_SIZE;
            Ctx->Cap.Plan.buffer_bytes = ERHAI_HALF_SHM_SIZE;
            Ctx->Cap.TokenBase = 0x20000000u | (((gCapGen++) & 0x1FFFFu) << 10);
            Ctx->Cap.LastStatus = STATUS_SUCCESS;

            unsigned ClockCount = 0;
            const ArStep *ClockSteps = ar_capture_clock_steps(&ClockCount);
            ar_seq_init(&Ctx->Cap.Clocks, ClockSteps, ClockCount, AR_PORT_APM, AR_PORT_PRM,
                        Ctx->Cap.TokenBase, &Ctx->Cap.Plan);
            Ctx->Cap.Phase = CapClockUp;
            Ctx->Cap.LastDiagMs = Now;
            ErhaiWriteMicDiag(&Ctx->Cap);
        }

        /* ---- 1. 轮询 GLINK 并分发所有 ADSP GPR 回包，同时守护 USB Host 物理链路 ---- */
        SiaLinkPoll(Dev);
        SiaUsbPhyGuard(Dev);

        while (SiaGprPop(Dev, &Ctx->Rx)) {
            ArAnswer Ans;
            RtlZeroMemory(&Ans, sizeof(Ans));
            int Kind = ar_parse(Ctx->Rx.Data, Ctx->Rx.Length, &Ans);
            Ctx->Cap.RxCount++;
            Ctx->Cap.LastRxOp = Ans.opcode;
            Ctx->Cap.LastRxDstPort = Ans.dst_port;
            Ctx->Cap.LastRxTok = Ans.token;
            if (Ans.src_domain != GPR_DOMAIN_ADSP || Ans.dst_domain != GPR_DOMAIN_APPS) continue;

            /* 播放控制应答 */
            if (Ctx->Play.Active && Ctx->Play.Seq.state == ArSeqWaiting &&
                Ans.token == Ctx->Play.Seq.pending_token && Ans.dst_port == Ctx->Play.Seq.pending_port) {
                ar_seq_receive(&Ctx->Play.Seq, Ctx->Rx.Data, Ctx->Rx.Length);
            }

            /* 播放数据泵 WRITE_DONE */
            if (Ctx->Play.Streaming && Ans.opcode == AR_OP_WRITE_DONE && Ans.dst_port == AR_PORT_DATA &&
                Ans.token >= Ctx->Play.Pump.token_base && Ans.token - Ctx->Play.Pump.token_base < ERHAI_PUMP_SLOTS) {
                if (Kind != ArWriteDone || ar_pump_done(&Ctx->Play.Pump, &Ans) < 0) {
                    ar_seq_abort(&Ctx->Play.Seq, ArSeqErrAnswer, 0);
                    Ctx->Play.Streaming = FALSE;
                } else {
                    ErhaiAdvanceStream(&Dev->Stream[0], ERHAI_WAVERT_PLAY_BYTES);
                }
            }

            /* 录音控制应答 */
            ArSeq *CapSeq = NULL;
            if (Ctx->Cap.Phase == CapClockUp || Ctx->Cap.Phase == CapClockDown) CapSeq = &Ctx->Cap.Clocks;
            else if (Ctx->Cap.Phase == CapGraph) CapSeq = &Ctx->Cap.Graph;
            if (CapSeq && CapSeq->state == ArSeqWaiting &&
                Ans.token == CapSeq->pending_token && Ans.dst_port == CapSeq->pending_port) {
                ar_seq_receive(CapSeq, Ctx->Rx.Data, Ctx->Rx.Length);
            }

            /* 录音数据泵 READ_DONE */
            if (Ctx->Cap.Phase == CapGraph && Ctx->Cap.Streaming &&
                Ans.opcode == AR_OP_READ_DONE && Ans.dst_port == ERHAI_AR_PORT_CAP_DATA &&
                Ans.token >= Ctx->Cap.Pump.token_base && Ans.token - Ctx->Cap.Pump.token_base < ERHAI_PUMP_SLOTS) {
                if (Kind != ArReadDone || ar_pump_done(&Ctx->Cap.Pump, &Ans) < 0) {
                    ar_seq_abort(&Ctx->Cap.Graph, ArSeqErrAnswer, 0);
                    Ctx->Cap.Streaming = FALSE;
                } else {
                    ErhaiDeliverCaptureSlot(Dev, &Ctx->Cap, Shm + ERHAI_HALF_SHM_SIZE,
                                            Ctx->Cap.Pump.last_slot, Ans.offset, Ans.data_bytes);
                }
            }
        }

        /* 控制命令串行协调：避免播放和录音同时有未应答的 APM/PRM 控制命令 */
        BOOLEAN CapCmdPending =
            ((Ctx->Cap.Phase == CapClockUp || Ctx->Cap.Phase == CapClockDown) && Ctx->Cap.Clocks.state == ArSeqWaiting) ||
            (Ctx->Cap.Phase == CapGraph && Ctx->Cap.Graph.state == ArSeqWaiting);
        BOOLEAN PlayCmdPending = Ctx->Play.Active && (Ctx->Play.Seq.state == ArSeqWaiting);

        /* ---- 2. 推进播放状态机与数据泵 ---- */
        if (Ctx->Play.Active) {
            if (Ctx->Play.Seq.state == ArSeqWaiting && Now >= Ctx->Play.CmdDeadline) {
                ar_seq_timeout(&Ctx->Play.Seq);
            }
            if (Ctx->Play.Seq.state == ArSeqUp && !WantPlay && (!Ctx->Play.Streaming || !Ctx->Play.Pump.in_flight)) {
                ar_seq_stop(&Ctx->Play.Seq);
                Ctx->Play.Streaming = FALSE;
            }
            if (Ctx->Play.Seq.state == ArSeqUp && !WantPlay && Ctx->Play.Streaming) {
                if (ar_pump_check(&Ctx->Play.Pump, (uint32_t)Now)) {
                    ar_seq_abort(&Ctx->Play.Seq, ArSeqErrTimeout, 0);
                    Ctx->Play.Streaming = FALSE;
                }
            }

            if (!CapCmdPending) {
                uint32_t TxLen = ar_seq_next(&Ctx->Play.Seq, Ctx->Tx, sizeof(Ctx->Tx));
                if (TxLen) {
                    if (!NT_SUCCESS(SiaGprSendRaw(Dev, Ctx->Tx, TxLen))) {
                        ar_seq_timeout(&Ctx->Play.Seq);
                    }
                    Ctx->Play.CmdDeadline = Now + ERHAI_CMD_TIMEOUT_MS;
                    PlayCmdPending = (Ctx->Play.Seq.state == ArSeqWaiting);
                }
            }

            if (Ctx->Play.Seq.state == ArSeqUp && !Ctx->Play.Streaming && WantPlay) {
                uint64_t DspAddr = 0;
                if (ar_dsp_address(Ctx->Play.Plan.buffer_phys, Ctx->Play.Plan.stream_id, &DspAddr) ||
                    ar_pump_init(&Ctx->Play.Pump, DspAddr, Ctx->Play.Seq.handle, AR_PORT_DATA,
                                 ERHAI_PUMP_SLOTS, ERHAI_PLAY_PERIOD_BYTES, ERHAI_PUMP_DEPTH, 500)) {
                    ar_seq_abort(&Ctx->Play.Seq, ArSeqErrBuild, 0);
                } else {
                    Ctx->Play.Pump.token_base = 0x4000u + (((gPlayGen - 1u) & 0xFFu) * ERHAI_PUMP_SLOTS);
                    Ctx->Play.Streaming = TRUE;
                    Ctx->Play.ReadySignaled = TRUE;
                    Ctx->Play.HealthDeadline = Now + 2000ULL;
                    Dev->Stream[0].Status = STATUS_SUCCESS;
                    KeSetEvent(&Dev->Stream[0].ReadyEvent, IO_NO_INCREMENT, FALSE);
                }
            }

            if (Ctx->Play.Streaming) {
                while (WantPlay) {
                    int Slot = ar_pump_free_slot(&Ctx->Play.Pump);
                    if (Slot < 0) break;
                    ErhaiFillPlaySlot(Dev, Shm, (ULONG)Slot, Ctx->Play.Raw);
                    uint32_t WLen = ar_pump_write(&Ctx->Play.Pump, Ctx->Tx, sizeof(Ctx->Tx), (uint32_t)Now);
                    if (!WLen || !NT_SUCCESS(SiaGprSendRaw(Dev, Ctx->Tx, WLen))) {
                        ar_seq_abort(&Ctx->Play.Seq, ArSeqErrAnswer, 0);
                        Ctx->Play.Streaming = FALSE;
                        break;
                    }
                }
                if (Ctx->Play.Streaming && ar_pump_check(&Ctx->Play.Pump, (uint32_t)Now)) {
                    ar_seq_abort(&Ctx->Play.Seq, ArSeqErrTimeout, 0);
                    Ctx->Play.Streaming = FALSE;
                }
                if (Ctx->Play.Streaming && Now >= Ctx->Play.HealthDeadline) {
                    Ctx->Play.HealthDeadline = Now + 2000ULL;
                    if (!ErhaiAmpsHealthy()) {
                        ar_seq_abort(&Ctx->Play.Seq, ArSeqErrLocal, 0);
                        Ctx->Play.Streaming = FALSE;
                    }
                }
            }

            if (Ctx->Play.Seq.state == ArSeqDown || Ctx->Play.Seq.state == ArSeqFailed) {
                BOOLEAN Failed = (Ctx->Play.Seq.state == ArSeqFailed);
                ErhaiAmpsOff(NULL);
                ErhaiTdmPins(FALSE);
                Ctx->Play.Active = FALSE;
                Ctx->Play.Streaming = FALSE;
                PlayCmdPending = FALSE;
                if (Failed) {
                    Dev->Stream[0].Status = STATUS_IO_DEVICE_ERROR;
                    InterlockedAnd(&Dev->Running, ~1L);
                }
                KeSetEvent(&Dev->Stream[0].ReadyEvent, IO_NO_INCREMENT, FALSE);
                KeSetEvent(&Dev->Stream[0].IdleEvent, IO_NO_INCREMENT, FALSE);
            }
        }

        /* ---- 3. 推进麦克风录音状态机与数据泵 ---- */
        switch (Ctx->Cap.Phase) {
        case CapIdle:
            break;

        case CapClockUp:
            if (!WantCap && Ctx->Cap.Clocks.state == ArSeqIdle) {
                ar_seq_abort(&Ctx->Cap.Clocks, ArSeqErrAbort, 0);
            }
            if (Ctx->Cap.Clocks.state == ArSeqWaiting && Now >= Ctx->Cap.CmdDeadline) {
                ar_seq_timeout(&Ctx->Cap.Clocks);
            }
            if (!PlayCmdPending) {
                uint32_t TxLen = ar_seq_next(&Ctx->Cap.Clocks, Ctx->Tx, sizeof(Ctx->Tx));
                if (TxLen) {
                    NTSTATUS SendSt = SiaGprSendRaw(Dev, Ctx->Tx, TxLen);
                    Ctx->Cap.LastSendStatus = SendSt;
                    if (!NT_SUCCESS(SendSt)) {
                        ar_seq_timeout(&Ctx->Cap.Clocks);
                    }
                    Ctx->Cap.CmdDeadline = Now + ERHAI_CMD_TIMEOUT_MS;
                }
            }
            if (Ctx->Cap.Clocks.state == ArSeqUp) {
                if (WantCap) {
                    ErhaiMicHwBeginStart();
                    Ctx->Cap.Phase = CapHwOn;
                    ErhaiWriteMicDiag(&Ctx->Cap);
                } else {
                    ar_seq_stop(&Ctx->Cap.Clocks);
                    Ctx->Cap.Phase = CapClockDown;
                }
            } else if (Ctx->Cap.Clocks.state == ArSeqFailed || Ctx->Cap.Clocks.state == ArSeqDown) {
                BOOLEAN Failed = (Ctx->Cap.Clocks.state == ArSeqFailed && Ctx->Cap.Clocks.error != ArSeqErrAbort);
                if (Failed) CapRecordSeqFailure(&Ctx->Cap, &Ctx->Cap.Clocks);
                CapFinishIdle(Dev, &Ctx->Cap, Failed);
            }
            break;

        case CapHwOn: {
            if (!WantCap) {
                Ctx->Cap.Phase = CapHwOff;
                break;
            }
            NTSTATUS HwSt = STATUS_SUCCESS;
            if (ErhaiMicHwStepStart(Now, &HwSt)) {
                if (NT_SUCCESS(HwSt) && WantCap) {
                    unsigned GraphCount = 0;
                    const ArStep *GraphSteps = ar_capture_graph_steps(&GraphCount);
                    ar_seq_init(&Ctx->Cap.Graph, GraphSteps, GraphCount, AR_PORT_APM, AR_PORT_PRM,
                                Ctx->Cap.TokenBase + 0x200u, &Ctx->Cap.Plan);
                    Ctx->Cap.Streaming = FALSE;
                    Ctx->Cap.Phase = CapGraph;
                    ErhaiWriteMicDiag(&Ctx->Cap);
                } else {
                    if (!NT_SUCCESS(HwSt)) Ctx->Cap.LastStatus = HwSt;
                    Ctx->Cap.Phase = CapHwOff;
                    ErhaiWriteMicDiag(&Ctx->Cap);
                }
            }
            break;
        }

        case CapGraph:
            if (!WantCap && Ctx->Cap.Graph.state == ArSeqIdle) {
                ar_seq_abort(&Ctx->Cap.Graph, ArSeqErrAbort, 0);
            }
            if (Ctx->Cap.Graph.state == ArSeqWaiting && Now >= Ctx->Cap.CmdDeadline) {
                ar_seq_timeout(&Ctx->Cap.Graph);
            }
            if (Ctx->Cap.Graph.state == ArSeqUp && !WantCap && (!Ctx->Cap.Streaming || !Ctx->Cap.Pump.in_flight)) {
                ar_seq_stop(&Ctx->Cap.Graph);
                Ctx->Cap.Streaming = FALSE;
            }
            if (Ctx->Cap.Graph.state == ArSeqUp && !WantCap && Ctx->Cap.Streaming) {
                if (ar_pump_check(&Ctx->Cap.Pump, (uint32_t)Now)) {
                    ar_seq_abort(&Ctx->Cap.Graph, ArSeqErrTimeout, 0);
                    Ctx->Cap.Streaming = FALSE;
                }
            }
            if (!PlayCmdPending) {
                uint32_t TxLen = ar_seq_next(&Ctx->Cap.Graph, Ctx->Tx, sizeof(Ctx->Tx));
                if (TxLen) {
                    if (!NT_SUCCESS(SiaGprSendRaw(Dev, Ctx->Tx, TxLen))) {
                        ar_seq_timeout(&Ctx->Cap.Graph);
                    }
                    Ctx->Cap.CmdDeadline = Now + ERHAI_CMD_TIMEOUT_MS;
                }
            }
            if (Ctx->Cap.Graph.state == ArSeqUp && !Ctx->Cap.Streaming && WantCap) {
                uint64_t DspAddr = 0;
                if (ar_dsp_address(Ctx->Cap.Plan.buffer_phys, Ctx->Cap.Plan.stream_id, &DspAddr) ||
                    ar_pump_init_capture(&Ctx->Cap.Pump, DspAddr, Ctx->Cap.Graph.handle, ERHAI_AR_PORT_CAP_DATA,
                                         ERHAI_PUMP_SLOTS, ERHAI_CAP_PERIOD_BYTES, ERHAI_PUMP_DEPTH, 500)) {
                    ar_seq_abort(&Ctx->Cap.Graph, ArSeqErrBuild, 0);
                } else {
                    Ctx->Cap.Pump.token_base = 0x60000000u | (((gCapGen - 1u) & 0xFFFFFu) << 4);
                    Ctx->Cap.Streaming = TRUE;
                    Ctx->Cap.ReadySignaled = TRUE;
                    Dev->Stream[1].Status = STATUS_SUCCESS;
                    KeSetEvent(&Dev->Stream[1].ReadyEvent, IO_NO_INCREMENT, FALSE);
                    Ctx->Cap.LastDiagMs = Now;
                    ErhaiWriteMicDiag(&Ctx->Cap);
                }
            }
            if (Ctx->Cap.Streaming && Ctx->Cap.Graph.state == ArSeqUp) {
                while (WantCap) {
                    int Slot = ar_pump_free_slot(&Ctx->Cap.Pump);
                    if (Slot < 0) break;
                    uint32_t RLen = ar_pump_write(&Ctx->Cap.Pump, Ctx->Tx, sizeof(Ctx->Tx), (uint32_t)Now);
                    if (!RLen || !NT_SUCCESS(SiaGprSendRaw(Dev, Ctx->Tx, RLen))) {
                        ar_seq_abort(&Ctx->Cap.Graph, ArSeqErrAnswer, 0);
                        Ctx->Cap.Streaming = FALSE;
                        break;
                    }
                }
                if (Ctx->Cap.Streaming && ar_pump_check(&Ctx->Cap.Pump, (uint32_t)Now)) {
                    ar_seq_abort(&Ctx->Cap.Graph, ArSeqErrTimeout, 0);
                    Ctx->Cap.Streaming = FALSE;
                }
                if (Ctx->Cap.Streaming && (Now - Ctx->Cap.LastDiagMs >= 2000ULL)) {
                    Ctx->Cap.LastDiagMs = Now;
                    ErhaiWriteMicDiag(&Ctx->Cap);
                }
            }
            if (Ctx->Cap.Graph.state == ArSeqDown || Ctx->Cap.Graph.state == ArSeqFailed) {
                if (Ctx->Cap.Graph.error && Ctx->Cap.Graph.error != ArSeqErrAbort) {
                    CapRecordSeqFailure(&Ctx->Cap, &Ctx->Cap.Graph);
                }
                Ctx->Cap.Streaming = FALSE;
                Ctx->Cap.Phase = CapHwOff;
            }
            break;

        case CapHwOff:
            ErhaiMicHwOff();
            ar_seq_stop(&Ctx->Cap.Clocks);
            Ctx->Cap.Phase = CapClockDown;
            break;

        case CapClockDown:
            if (Ctx->Cap.Clocks.state == ArSeqWaiting && Now >= Ctx->Cap.CmdDeadline) {
                ar_seq_timeout(&Ctx->Cap.Clocks);
            }
            if (!PlayCmdPending) {
                uint32_t TxLen = ar_seq_next(&Ctx->Cap.Clocks, Ctx->Tx, sizeof(Ctx->Tx));
                if (TxLen) {
                    NTSTATUS SendSt = SiaGprSendRaw(Dev, Ctx->Tx, TxLen);
                    Ctx->Cap.LastSendStatus = SendSt;
                    if (!NT_SUCCESS(SendSt)) {
                        ar_seq_timeout(&Ctx->Cap.Clocks);
                    }
                    Ctx->Cap.CmdDeadline = Now + ERHAI_CMD_TIMEOUT_MS;
                }
            }
            if (Ctx->Cap.Clocks.state == ArSeqDown || Ctx->Cap.Clocks.state == ArSeqFailed) {
                BOOLEAN Failed = (!NT_SUCCESS(Ctx->Cap.LastStatus)) ||
                                 (Ctx->Cap.Clocks.state == ArSeqFailed && Ctx->Cap.Clocks.error != ArSeqErrAbort);
                if (Ctx->Cap.Clocks.state == ArSeqFailed && Ctx->Cap.Clocks.error != ArSeqErrAbort) {
                    CapRecordSeqFailure(&Ctx->Cap, &Ctx->Cap.Clocks);
                }
                CapFinishIdle(Dev, &Ctx->Cap, Failed);
            }
            break;
        }

        SiaSleep(1);
    }

    if (Ctx) ExFreePoolWithTag(Ctx, ERHAI_AUDIO_TAG);
    if (Shm) MmFreeContiguousMemorySpecifyCache(Shm, ERHAI_SHM_SIZE, MmNonCached);
    return;

fail_init:
    if (Ctx) ExFreePoolWithTag(Ctx, ERHAI_AUDIO_TAG);
    if (Shm) MmFreeContiguousMemorySpecifyCache(Shm, ERHAI_SHM_SIZE, MmNonCached);
    LONG Bits = InterlockedExchange(&Dev->Running, 0);
    for (ULONG i = 0; i < 2; i++) {
        if (Bits & (1L << i)) {
            Dev->Stream[i].Status = Status;
            KeSetEvent(&Dev->Stream[i].ReadyEvent, IO_NO_INCREMENT, FALSE);
            KeSetEvent(&Dev->Stream[i].IdleEvent, IO_NO_INCREMENT, FALSE);
        }
    }
}
