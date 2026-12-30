/* 一加 Pad 2 Pro (erhai) 内置双模拟麦克风采集硬件驱动
 * 硬件链路：
 *   PMIC VRM (bobb1, ldob15=1800mV, ldoi2=1200mV)
 *   -> WCD9390/WCD9395 Codec (TLMM GPIO 101 Reset, SoundWire TX uid=3 / RX uid=4)
 *   -> AMIC1 -> ADC1 (MICBIAS1 2.7V) -> SoundWire TX DP1 -> LPASS TX Macro DEC0
 *   -> AMIC5 -> ADC4 (MICBIAS3 2.7V) -> SoundWire TX DP1 -> LPASS TX Macro DEC1
 *   -> AudioReach LPAIF_RXTX CODEC_TX3 (48kHz / 16-bit / Stereo)
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include "erhai_mic.h"
#include "ar/ErhaiAudioBoard.h"

/* ---- 主板硬件常量 (erhai / OnePlus Pad 2 Pro) ---- */
#define MIC_TLMM_PHYS           0x0F100000ULL
#define MIC_RESET_PIN           101u
#define MIC_LPI_PHYS            0x07760000ULL
#define MIC_LPI_SIZE            0x20000u
#define MIC_VA_MACRO_PHYS       0x07660000ULL
#define MIC_VA_MACRO_SIZE       0x2000u
#define MIC_TX_MACRO_PHYS       0x06AE0000ULL
#define MIC_TX_MACRO_SIZE       0x1000u
#define MIC_RX_MACRO_PHYS       0x06AC0000ULL
#define MIC_RX_MACRO_SIZE       0x1000u
#define MIC_TX_MASTER_PHYS      0x07630000ULL
#define MIC_RX_MASTER_PHYS      0x06AD0000ULL
#define MIC_MASTER_SIZE         0x10000u

#define MIC_TX_CLK_PIN          0u
#define MIC_RX_CLK_PIN          3u
#define MIC_TX_UID              3u
#define MIC_RX_UID              4u
#define MIC_MANUFACTURER        0x0217u
#define MIC_PART                0x010Eu
#define MIC_MICBIAS_MV          2700u
#define MIC_ADC_GAIN            13u
#define MIC_DEC_GAIN_DB         28u

/* SoundWire v2 寄存器偏移 */
#define SWR_IRQ_STATUS          0x5000u
#define SWR_IRQ_ENABLE          0x5004u
#define SWR_IRQ_CLEAR           0x5008u
#define SWR_FIFO_STATUS         0x5050u
#define SWR_BROADCAST_DONE      (1u << 10)
#define SWR_TX_ERRORS           ((1u << 4) | (1u << 5) | (1u << 6) | (1u << 7) | (1u << 9) | (1u << 19))
#define SWR_FRAME_CTRL          0x0Fu /* 50 rows, 16 columns */

/* WCD9390 模拟/数字寄存器 */
#define WCD_ANA_BIAS            0x3001u
#define WCD_ANA_CLOCK           0x3408u
#define WCD_DIGITAL_CLOCK       0x3409u
#define WCD_TX_BIAS_CLOCK       0x3417u
#define WCD_REQ                 0x3457u
#define WCD_SWR_RATE            0x3405u

typedef struct _MIC_PATH {
    ULONG Amic;
    ULONG Adc;
    ULONG Bias;
    ULONG Dec;
} MIC_PATH;

typedef struct _WCD_CHANNEL {
    ULONG Mux;
    ULONG MuxShift;
    ULONG Mode;
    ULONG ModeShift;
    ULONG Init;
    ULONG InitBit;
    UCHAR Select[6];
} WCD_CHANNEL;

typedef struct _SDW_BUS {
    PUCHAR Master;
    ULONG Version;
    ULONG Slave;
    ULONG WriteDepth;
    ULONG ReadId;
    ULONG WriteId;
    ULONGLONG Identifier;
    ULONG LastReg;
    ULONG LastIrq;
    ULONG LastResp;
} SDW_BUS;

typedef struct _CLK_GATE {
    PUCHAR *Region;
    ULONG Offset;
    ULONG Mask;
    ULONG Before;
} CLK_GATE;

typedef enum _MIC_HW_STAGE {
    MicHwIdle = 0,
    MicHwInit,
    MicHwPrecharge,
    MicHwRoute,
    MicHwDecGain,
    MicHwDecUnmute,
    MicHwDecHpf,
    MicHwDone
} MIC_HW_STAGE;

static const ULONG kTxDataPins[3] = { 1u, 2u, 14u };
static const ULONG kRxDataPins[2] = { 4u, 5u };
static const ULONG kTxPortMapping[4] = { 2u, 2u, 3u, 4u };
static const ULONG kTxLane[5] = { 255u, 1u, 2u, 0u, 0u };
static const ULONG kTxOffset1[5] = { 0u, 0u, 0u, 1u, 1u };
static const ULONG kTxOffset2[5] = { 0u, 0u, 0u, 0u, 0u };
static const ULONG kTxSampleInterval[5] = { 0u, 1u, 1u, 3u, 3u };
static const MIC_PATH kMicPaths[2] = {
    { 1u, 1u, 1u, 0u }, /* AMIC1 -> ADC1 -> MICBIAS1 -> DEC0 */
    { 5u, 4u, 3u, 1u }  /* AMIC5 -> ADC4 -> MICBIAS3 -> DEC1 */
};
static const ULONG kBiasControl[4] = { 0x3022u, 0x3023u, 0x3025u, 0x3026u };
static const ULONG kGainReg[4]     = { 0x300Eu, 0x300Fu, 0x3010u, 0x3011u };
static const WCD_CHANNEL kWcdChannels[4] = {
    { 0x3127u, 0u, 0x3410u, 0u, 0x300Fu, 6u, { 0, 1, 2, 3, 4, 5 } },
    { 0x3127u, 3u, 0x3410u, 4u, 0x300Fu, 5u, { 0, 1, 2, 3, 4, 5 } },
    { 0x3128u, 0u, 0x3411u, 0u, 0x3011u, 6u, { 0, 1, 0, 2, 3, 4 } },
    { 0x3128u, 3u, 0x3411u, 4u, 0x3011u, 5u, { 0, 1, 0, 2, 3, 4 } }
};

static PUCHAR gResetPin = NULL;
static PUCHAR gLpi = NULL;
static PUCHAR gVaMacro = NULL;
static PUCHAR gTxMacro = NULL;
static PUCHAR gRxMacro = NULL;
static SDW_BUS gTxBus = { 0 };
static SDW_BUS gRxBus = { 0 };

static BOOLEAN gRailsOn = FALSE;
static BOOLEAN gResetReleased = FALSE;
static BOOLEAN gCodecPrepared = FALSE;
static BOOLEAN gClocksOn = FALSE;
static BOOLEAN gControlsTouched = FALSE;
static BOOLEAN gPortTouched = FALSE;
static BOOLEAN gDecimatorsOn = FALSE;
static BOOLEAN gOnline = FALSE;

static MIC_HW_STAGE gStage = MicHwIdle;
static ULONGLONG gStageNextMs = 0;
static ERHAI_MIC_DIAG gDiag = { 0 };

static CLK_GATE gGates[14] = {
    { &gVaMacro, 0x000u, 0x01u, 0 },
    { &gVaMacro, 0x004u, 0x03u, 0 },
    { &gVaMacro, 0x080u, 0x02u, 0 },
    { &gVaMacro, 0x0D0u, 0xEEu, 0 },
    { &gVaMacro, 0x0D4u, 0xEEu, 0 },
    { &gVaMacro, 0x0D8u, 0xEEu, 0 },
    { &gVaMacro, 0x008u, 0x03u, 0 },
    { &gTxMacro, 0x090u, 0x01u, 0 },
    { &gTxMacro, 0x000u, 0x01u, 0 },
    { &gTxMacro, 0x004u, 0x01u, 0 },
    { &gTxMacro, 0x008u, 0x03u, 0 },
    { &gRxMacro, 0x100u, 0x03u, 0 },
    { &gRxMacro, 0x104u, 0x03u, 0 },
    { &gRxMacro, 0x108u, 0x03u, 0 }
};

static __inline ULONG MicRd32(PUCHAR Base, ULONG Off) {
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Off));
}
static __inline VOID MicWr32(PUCHAR Base, ULONG Off, ULONG Val) {
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Off), Val);
}
static __inline VOID MicBits(PUCHAR Base, ULONG Off, ULONG Mask, ULONG Val) {
    MicWr32(Base, Off, (MicRd32(Base, Off) & ~Mask) | (Val & Mask));
}
static __inline ULONGLONG MicNowMs(VOID) {
    return KeQueryInterruptTime() / 10000ULL;
}
static __inline VOID MicSleepMs(ULONG Ms) {
    LARGE_INTEGER it;
    it.QuadPart = -10000LL * (LONGLONG)Ms;
    KeDelayExecutionThread(KernelMode, FALSE, &it);
}
static __inline VOID MicSetPhase(const CHAR *Text) {
    RtlStringCbCopyA(gDiag.Phase, sizeof(gDiag.Phase), Text ? Text : "");
}

/* ---- 跨驱动 APPS RSC 互斥锁（与 GPU / Camera 共享，严防并发写 TCS） ---- */
typedef struct _MIC_RSC_LOCK {
    HANDLE Handle;
    PKEVENT Event;
    BOOLEAN Owned;
} MIC_RSC_LOCK;

static NTSTATUS MicRscLockAcquire(MIC_RSC_LOCK *Lock) {
    UNICODE_STRING Name;
    LARGE_INTEGER Timeout;
    RtlZeroMemory(Lock, sizeof(*Lock));
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_INVALID_DEVICE_STATE;
    RtlInitUnicodeString(&Name, L"\\Device\\AnyLaySys.AppsRsc.Drv2.Serialization.v1");
    KeEnterCriticalRegion();
    Lock->Event = IoCreateSynchronizationEvent(&Name, &Lock->Handle);
    if (!Lock->Event) {
        KeLeaveCriticalRegion();
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Timeout.QuadPart = -500LL * 10000LL; /* 500 ms */
    NTSTATUS St = KeWaitForSingleObject(Lock->Event, Executive, KernelMode, FALSE, &Timeout);
    if (St != STATUS_SUCCESS) {
        ZwClose(Lock->Handle);
        Lock->Handle = NULL;
        Lock->Event = NULL;
        KeLeaveCriticalRegion();
        return (St == STATUS_TIMEOUT) ? STATUS_IO_TIMEOUT : St;
    }
    Lock->Owned = TRUE;
    return STATUS_SUCCESS;
}

static VOID MicRscLockRelease(MIC_RSC_LOCK *Lock) {
    if (!Lock->Owned) return;
    KeSetEvent(Lock->Event, IO_NO_INCREMENT, FALSE);
    ZwClose(Lock->Handle);
    Lock->Handle = NULL;
    Lock->Event = NULL;
    Lock->Owned = FALSE;
    KeLeaveCriticalRegion();
}

static USHORT CmdDbRead16(PUCHAR Db, ULONG Off) {
    return (USHORT)(MicRd32(Db, Off & ~3u) >> (8u * (Off & 3u)));
}

static NTSTATUS CmdDbFind(PUCHAR Db, const CHAR *Name, ULONG *AddressOut) {
    ULONG Key[2] = { 0, 0 };
    for (ULONG i = 0; i < 8 && Name[i]; i++) {
        Key[i / 4] |= ((ULONG)(UCHAR)Name[i]) << (8u * (i & 3u));
    }
    if (MicRd32(Db, 4) != 0x0C0330DBu) return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (ULONG h = 0; h < 8; h++) {
        ULONG sh = 8u + h * 16u;
        ULONG slv = CmdDbRead16(Db, sh);
        ULONG cnt = CmdDbRead16(Db, sh + 6u);
        ULONG start = 144u + CmdDbRead16(Db, sh + 2u);
        if (!slv || cnt > 2048u || start + cnt * 24u > ERHAI_ADSP_CMD_DB_SIZE) continue;
        for (ULONG i = 0; i < cnt; i++) {
            ULONG e = start + i * 24u;
            if (MicRd32(Db, e) == Key[0] && MicRd32(Db, e + 4u) == Key[1]) {
                ULONG addr = MicRd32(Db, e + 16u);
                if (!addr) return STATUS_DATA_ERROR;
                *AddressOut = addr;
                return STATUS_SUCCESS;
            }
        }
    }
    return STATUS_NOT_FOUND;
}

static BOOLEAN RpmhSameResource(ULONG A, ULONG B) {
    return (A == B) || ((((A >> 16) & 0xFu) == 4u) && (((A ^ B) & 0xFFFFFFF0u) == 0u));
}

static NTSTATUS RpmhWriteVrmBatch(PUCHAR Rsc, const ULONG *Addrs, const ULONG *Vals, ULONG Count) {
    if (!Count || Count > 3) return STATUS_INVALID_PARAMETER;
    MIC_RSC_LOCK Lock;
    NTSTATUS Status = MicRscLockAcquire(&Lock);
    if (!NT_SUCCESS(Status)) return Status;

    ULONG Major = (MicRd32(Rsc, 0) >> 16) & 0xFFu;
    ULONG Config = MicRd32(Rsc, 0x0Cu);
    ULONG MaxCmds = (Config >> 27) & 31u;
    if ((Major != 2u && Major != 3u) || ((Config >> 12) & 63u) < 3u || MaxCmds < Count) {
        MicRscLockRelease(&Lock);
        return STATUS_REVISION_MISMATCH;
    }

    ULONG WaitOff = (Major == 3u) ? 0x20u : 0x10u;
    ULONG CtrlOff = WaitOff + 4u;
    ULONG StateOff = WaitOff + 8u;
    ULONG EnOff = WaitOff + 12u;
    ULONG MsgOff = (Major == 3u) ? 0x34u : 0x30u;
    ULONG Stride = (Major == 3u) ? 24u : 20u;
    ULONG TcsOff = (ULONG)ERHAI_ADSP_RSC_TCS_OFFSET;
    ULONG IrqEn = MicRd32(Rsc, TcsOff + 0u);
    ULONG Slot = MAXULONG;

    for (ULONG i = 0; i < 3u; i++) {
        ULONG b = TcsOff + i * 0x2A0u;
        ULONG en = MicRd32(Rsc, b + EnOff);
        for (ULONG j = 0; j < MaxCmds; j++) {
            if (en & (1u << j)) {
                ULONG pending = MicRd32(Rsc, b + MsgOff + 4u + j * Stride);
                if (RpmhSameResource(Addrs[0], pending)) {
                    MicRscLockRelease(&Lock);
                    return STATUS_DEVICE_BUSY;
                }
            }
        }
    }

    for (ULONG i = 0; i < 3u; i++) {
        ULONG b = TcsOff + i * 0x2A0u;
        if (!MicRd32(Rsc, b + CtrlOff) && !MicRd32(Rsc, b + EnOff) && !MicRd32(Rsc, b + WaitOff) &&
            (MicRd32(Rsc, b + StateOff) & 1u) && !(MicRd32(Rsc, TcsOff + 4u) & (1u << i))) {
            Slot = i;
            break;
        }
    }
    if (Slot == MAXULONG) {
        MicRscLockRelease(&Lock);
        return STATUS_DEVICE_BUSY;
    }

    ULONG Base = TcsOff + Slot * 0x2A0u;
    ULONG Mask = (1u << Count) - 1u;
    BOOLEAN Triggered = FALSE, Done = FALSE;

    MicWr32(Rsc, TcsOff + 0u, IrqEn & ~(1u << Slot));
    for (ULONG i = 0; i < Count; i++) {
        ULONG off = Base + MsgOff + i * Stride;
        MicWr32(Rsc, off, 0x10108u); /* write + response_req + len=8 */
        MicWr32(Rsc, off + 4u, Addrs[i]);
        MicWr32(Rsc, off + 8u, Vals[i]);
    }
    MicWr32(Rsc, Base + WaitOff, Mask);
    MicWr32(Rsc, Base + EnOff, Mask);
    MicWr32(Rsc, Base + CtrlOff, 0x10000u);
    for (ULONG i = 0; i < Count; i++) {
        if (MicRd32(Rsc, Base + MsgOff + 12u + i * Stride) & 0x10100u) {
            Status = STATUS_IO_DEVICE_ERROR;
            goto cleanup;
        }
    }
    Triggered = TRUE;
    MicWr32(Rsc, Base + CtrlOff, 0x1010000u); /* AMC_MODE_ENABLE(bit16) | AMC_MODE_TRIGGER(bit24) */

    ULONGLONG Deadline = KeQueryInterruptTime() + 1000000ULL; /* 100 ms */
    do {
        Done = TRUE;
        for (ULONG i = 0; i < Count; i++) {
            if ((MicRd32(Rsc, Base + MsgOff + 12u + i * Stride) & 0x10100u) != 0x10100u) {
                Done = FALSE;
            }
        }
        ULONG st = MicRd32(Rsc, Base + StateOff);
        if (Done && st && st != MAXULONG) break;
        Done = FALSE;
        KeStallExecutionProcessor(100);
    } while (KeQueryInterruptTime() < Deadline);

    Status = Done ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;

cleanup:
    if (!Triggered || Done) {
        MicWr32(Rsc, Base + CtrlOff, 0x10000u);
        MicWr32(Rsc, Base + CtrlOff, 0u);
        MicWr32(Rsc, Base + EnOff, 0u);
        MicWr32(Rsc, Base + WaitOff, 0u);
        MicWr32(Rsc, TcsOff + 8u, 1u << Slot);
        ULONGLONG ClearDeadline = KeQueryInterruptTime() + 100000ULL; /* 10 ms */
        while ((MicRd32(Rsc, TcsOff + 4u) & (1u << Slot)) && KeQueryInterruptTime() < ClearDeadline) {
            KeStallExecutionProcessor(20);
        }
        MicWr32(Rsc, TcsOff + 0u, IrqEn);
    }
    MicRscLockRelease(&Lock);
    return Status;
}

static NTSTATUS EnableCodecRails(VOID) {
    static const CHAR *const kSupplyNames[3] = { "bobb1", "ldob15", "ldoi2" };
    static const ULONG kSupplyMv[3] = { 0u, 1800u, 1200u };
    PHYSICAL_ADDRESS Pa;
    PUCHAR Db = NULL, Rsc = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (gRailsOn) return STATUS_SUCCESS;

    Pa.QuadPart = (LONGLONG)ERHAI_ADSP_CMD_DB;
    Db = (PUCHAR)MmMapIoSpaceEx(Pa, ERHAI_ADSP_CMD_DB_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!Db) return STATUS_INSUFFICIENT_RESOURCES;

    Pa.QuadPart = (LONGLONG)ERHAI_ADSP_RSC_DRV;
    Rsc = (PUCHAR)MmMapIoSpaceEx(Pa, 0x10000u, PAGE_READWRITE | PAGE_NOCACHE);
    if (!Rsc) {
        MmUnmapIoSpace(Db, ERHAI_ADSP_CMD_DB_SIZE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    gDiag.VrmMask = 0;
    for (ULONG i = 0; i < 3u; i++) {
        ULONG Addr = 0;
        Status = CmdDbFind(Db, kSupplyNames[i], &Addr);
        if (!NT_SUCCESS(Status)) break;
        if (((Addr >> 16) & 7u) != 4u) {
            Status = STATUS_DEVICE_CONFIGURATION_ERROR;
            break;
        }
        ULONG Addrs[3] = { Addr, Addr + 8u, Addr + 4u };
        ULONG Vals[3]  = { kSupplyMv[i], 7u, 1u };
        ULONG First = kSupplyMv[i] ? 0u : 1u;
        for (ULONG Try = 0; Try < 5u; Try++) {
            Status = RpmhWriteVrmBatch(Rsc, Addrs + First, Vals + First, 3u - First);
            if (Status != STATUS_DEVICE_BUSY) break;
            MicSleepMs(2);
        }
        if (!NT_SUCCESS(Status)) break;
        gDiag.VrmMask |= (1u << i);
        KeStallExecutionProcessor(500);
    }

    MmUnmapIoSpace(Rsc, 0x10000u);
    MmUnmapIoSpace(Db, ERHAI_ADSP_CMD_DB_SIZE);
    gDiag.VrmStatus = Status;
    if (NT_SUCCESS(Status)) {
        gRailsOn = TRUE;
    }
    return Status;
}

/* ---- MMIO 映射与 LPI/Macro 时钟管理 ---- */
static BOOLEAN MapRegion(PUCHAR *Slot, ULONGLONG Phys, ULONG Size) {
    if (*Slot) return TRUE;
    PHYSICAL_ADDRESS Pa;
    Pa.QuadPart = (LONGLONG)Phys;
    *Slot = (PUCHAR)MmMapIoSpaceEx(Pa, Size, PAGE_READWRITE | PAGE_NOCACHE);
    return (*Slot != NULL);
}

static BOOLEAN MapAllRegisters(VOID) {
    return MapRegion(&gResetPin, MIC_TLMM_PHYS + (ULONGLONG)MIC_RESET_PIN * 0x1000ULL, 0x1000u) &&
           MapRegion(&gLpi, MIC_LPI_PHYS, MIC_LPI_SIZE) &&
           MapRegion(&gVaMacro, MIC_VA_MACRO_PHYS, MIC_VA_MACRO_SIZE) &&
           MapRegion(&gTxMacro, MIC_TX_MACRO_PHYS, MIC_TX_MACRO_SIZE) &&
           MapRegion(&gRxMacro, MIC_RX_MACRO_PHYS, MIC_RX_MACRO_SIZE) &&
           MapRegion(&gTxBus.Master, MIC_TX_MASTER_PHYS, MIC_MASTER_SIZE) &&
           MapRegion(&gRxBus.Master, MIC_RX_MASTER_PHYS, MIC_MASTER_SIZE);
}

static BOOLEAN ConfigLpiPin(ULONG PinNum, BOOLEAN IsData) {
    const ULONG Mask = (3u << 11) | 0x3FFu;
    const ULONG Val = (1u << 11) | (1u << 2) | (IsData ? 2u : 0u);
    MicBits(gLpi, PinNum * 0x1000u, Mask, Val);
    return (MicRd32(gLpi, PinNum * 0x1000u) & Mask) == Val;
}

static BOOLEAN ConfigAllPins(VOID) {
    if (!ConfigLpiPin(MIC_TX_CLK_PIN, FALSE) || !ConfigLpiPin(MIC_RX_CLK_PIN, FALSE)) return FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(kTxDataPins); i++) {
        if (!ConfigLpiPin(kTxDataPins[i], TRUE)) return FALSE;
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(kRxDataPins); i++) {
        if (!ConfigLpiPin(kRxDataPins[i], TRUE)) return FALSE;
    }
    return TRUE;
}

static VOID StartBusClock(PUCHAR Base, ULONG Reg) {
    MicBits(Base, Reg, 2u, 2u);
    MicBits(Base, Reg, 1u, 1u);
    MicBits(Base, Reg, 2u, 0u);
}

static VOID EnableMacroClocks(VOID) {
    for (ULONG i = 0; i < RTL_NUMBER_OF(gGates); i++) {
        gGates[i].Before = MicRd32(*gGates[i].Region, gGates[i].Offset) & gGates[i].Mask;
    }
    gClocksOn = TRUE;
    MicBits(gVaMacro, 0x000u, 1u, 1u);
    MicBits(gVaMacro, 0x004u, 3u, 3u);
    MicBits(gVaMacro, 0x004u, 3u, 1u);
    MicBits(gVaMacro, 0x080u, 2u, 2u);
    for (ULONG reg = 0x0D0u; reg <= 0x0D8u; reg += 4u) {
        MicBits(gVaMacro, reg, 0xEEu, 0xCCu);
    }
    StartBusClock(gVaMacro, 0x008u);
    MicBits(gTxMacro, 0x090u, 1u, 1u);
    MicBits(gTxMacro, 0x000u, 1u, 1u);
    MicBits(gTxMacro, 0x004u, 1u, 1u);
    StartBusClock(gTxMacro, 0x008u);
    MicBits(gRxMacro, 0x100u, 3u, 3u);
    MicBits(gRxMacro, 0x104u, 3u, 1u);
    StartBusClock(gRxMacro, 0x108u);
}

static VOID RestoreMacroClocks(VOID) {
    if (!gClocksOn) return;
    for (ULONG i = RTL_NUMBER_OF(gGates); i > 0; i--) {
        CLK_GATE *g = &gGates[i - 1u];
        MicBits(*g->Region, g->Offset, g->Mask, g->Before);
    }
    gClocksOn = FALSE;
}

/* ---- SoundWire v2 总线驱动 ---- */
static ULONG SdwNextCmdId(ULONG *Last) {
    if (++(*Last) == 15u) *Last = 0u;
    return *Last;
}

static BOOLEAN SdwWaitBits(PUCHAR Base, ULONG Off, ULONG Mask, ULONG Val, ULONG TimeoutMs) {
    ULONGLONG Until = MicNowMs() + TimeoutMs;
    do {
        if ((MicRd32(Base, Off) & Mask) == Val) return TRUE;
        KeStallExecutionProcessor(20);
    } while (MicNowMs() < Until);
    return FALSE;
}

static ULONGLONG SdwReadDeviceId(PUCHAR Base, ULONG DevIdx) {
    ULONG a = MicRd32(Base, 0x530u + 8u * DevIdx);
    ULONG b = MicRd32(Base, 0x534u + 8u * DevIdx);
    ULONG aSwap = ((a & 0x000000FFu) << 24) | ((a & 0x0000FF00u) << 8) |
                  ((a & 0x00FF0000u) >> 8)  | ((a & 0xFF000000u) >> 24);
    USHORT bSwap = (USHORT)(((b & 0x00FFu) << 8) | ((b & 0xFF00u) >> 8));
    return (((ULONGLONG)aSwap) << 16) | (ULONGLONG)bSwap;
}

static BOOLEAN SdwStart(SDW_BUS *Bus, ULONG ExpectedUid) {
    Bus->Slave = 0;
    Bus->ReadId = 0;
    Bus->WriteId = 0;
    Bus->Identifier = 0;
    Bus->Version = MicRd32(Bus->Master, 0x000u);
    if ((Bus->Version >> 24) != 2u) return FALSE;

    MicWr32(Bus->Master, 0x008u, 1u); /* COMP_SW_RESET */
    MicSleepMs(1);
    MicWr32(Bus->Master, 0x101Cu, SWR_FRAME_CTRL);
    MicWr32(Bus->Master, 0x500u, 1u);
    MicWr32(Bus->Master, 0x1048u, (MicRd32(Bus->Master, 0x1048u) & ~(31u << 17)) | (31u << 17));
    MicWr32(Bus->Master, 0x018u, 1u); /* CPU EE */
    MicWr32(Bus->Master, 0x5060u, 1u);
    MicWr32(Bus->Master, 0x314u, 7u | (1u << 31));
    MicWr32(Bus->Master, 0x004u, 1u);
    MicWr32(Bus->Master, 0x004u, 2u);
    MicWr32(Bus->Master, SWR_IRQ_CLEAR, ~0u);
    MicWr32(Bus->Master, SWR_IRQ_ENABLE, SWR_BROADCAST_DONE | SWR_TX_ERRORS);
    MicWr32(Bus->Master, 0x004u, 3u);

    if (!SdwWaitBits(Bus->Master, 0x5064u, 1u, 1u, 100u)) return FALSE;
    Bus->WriteDepth = (MicRd32(Bus->Master, 0x100u) >> 10) & 31u;
    if (!Bus->WriteDepth) return FALSE;

    ULONGLONG Until = MicNowMs() + 2000ULL;
    do {
        ULONG Devices = MicRd32(Bus->Master, 0x1090u);
        for (ULONG n = 1u; n <= 11u; n++) {
            ULONG State = (Devices >> (2u * n)) & 3u;
            if (State != 1u && State != 2u) continue;
            ULONGLONG Id = SdwReadDeviceId(Bus->Master, n);
            Bus->Identifier = Id;
            if (((ULONG)((Id >> 40) & 0xFu) == ExpectedUid) &&
                ((USHORT)(Id >> 24) == MIC_MANUFACTURER) &&
                ((USHORT)(Id >> 8) == MIC_PART)) {
                Bus->Slave = n;
                return TRUE;
            }
        }
        MicSleepMs(1);
    } while (MicNowMs() < Until);
    return FALSE;
}

static BOOLEAN SdwFifoRoom(SDW_BUS *Bus) {
    ULONGLONG Until = MicNowMs() + 100ULL;
    do {
        Bus->LastIrq = MicRd32(Bus->Master, SWR_IRQ_STATUS);
        if (Bus->LastIrq & SWR_TX_ERRORS) return FALSE;
        if (((MicRd32(Bus->Master, SWR_FIFO_STATUS) >> 8) & 31u) < Bus->WriteDepth) return TRUE;
        KeStallExecutionProcessor(20);
    } while (MicNowMs() < Until);
    return FALSE;
}

static BOOLEAN SdwCommand(SDW_BUS *Bus, ULONG Target, ULONG Id, ULONG Reg, ULONG Data, BOOLEAN IsRead) {
    Bus->LastReg = Reg;
    if (!SdwFifoRoom(Bus)) return FALSE;
    ULONG Packet = (Data << 24) | (Target << 20) | (Id << 16) | Reg;
    MicWr32(Bus->Master, IsRead ? 0x5024u : 0x5020u, Packet);
    return TRUE;
}

static BOOLEAN SdwWrite(SDW_BUS *Bus, ULONG Reg, UCHAR Val) {
    return SdwCommand(Bus, Bus->Slave, SdwNextCmdId(&Bus->WriteId), Reg, Val, FALSE);
}

static BOOLEAN SdwRead(SDW_BUS *Bus, ULONG Reg, UCHAR *ValOut) {
    ULONG Id = SdwNextCmdId(&Bus->ReadId);
    if (!SdwCommand(Bus, Bus->Slave, Id, Reg, 1u, TRUE)) return FALSE;
    ULONGLONG Until = MicNowMs() + 100ULL;
    do {
        Bus->LastIrq = MicRd32(Bus->Master, SWR_IRQ_STATUS);
        if (Bus->LastIrq & SWR_TX_ERRORS) return FALSE;
        if ((MicRd32(Bus->Master, SWR_FIFO_STATUS) >> 16) & 31u) {
            ULONG Ans = MicRd32(Bus->Master, 0x5040u);
            if (((Ans >> 8) & 15u) != Id) return FALSE;
            Bus->LastResp = Ans & 0xFFu;
            *ValOut = (UCHAR)Ans;
            return TRUE;
        }
        KeStallExecutionProcessor(20);
    } while (MicNowMs() < Until);
    return FALSE;
}

static BOOLEAN SdwVerify(SDW_BUS *Bus, ULONG Reg, ULONG Mask, ULONG Val) {
    UCHAR Actual = 0;
    return SdwRead(Bus, Reg, &Actual) && ((Actual & Mask) == (Val & Mask));
}

static BOOLEAN SdwUpdate(SDW_BUS *Bus, ULONG Reg, ULONG Mask, ULONG Val) {
    UCHAR Cur = 0;
    if (!SdwRead(Bus, Reg, &Cur)) return FALSE;
    UCHAR Desired = (UCHAR)((Cur & ~Mask) | (Val & Mask));
    return (Cur == Desired) || SdwWrite(Bus, Reg, Desired);
}

static BOOLEAN SdwSwitchBank(SDW_BUS *Bus, ULONG Bank) {
    MicWr32(Bus->Master, 0x101Cu + 0x40u * Bank, SWR_FRAME_CTRL);
    MicWr32(Bus->Master, SWR_IRQ_CLEAR, SWR_BROADCAST_DONE);
    if (!SdwCommand(Bus, 15u, 15u, 0x60u + 0x10u * Bank, SWR_FRAME_CTRL, FALSE)) return FALSE;
    if (!SdwWaitBits(Bus->Master, SWR_IRQ_STATUS, SWR_BROADCAST_DONE, SWR_BROADCAST_DONE, 100u)) return FALSE;
    MicWr32(Bus->Master, SWR_IRQ_CLEAR, SWR_BROADCAST_DONE);
    return SdwWaitBits(Bus->Master, 0x104Cu, 1u, Bank, 100u);
}

static BOOLEAN SdwDataBank(SDW_BUS *Bus, ULONG Bank, ULONG Mask) {
    const ULONG SlavePort = 1u;
    const ULONG Port = kTxPortMapping[SlavePort - 1u];
    const ULONG Idx = Port - 1u;
    const ULONG SlaveBase = 0x100u * SlavePort;
    const ULONG b = 0x10u * Bank;
    const ULONG MasterBase = 0x1124u + 0x100u * Idx;
    const ULONG mb = 0x40u * Bank;
    const ULONG Interval = kTxSampleInterval[Idx];
    const ULONG Lane = kTxLane[Idx];

    if (!SdwWrite(Bus, 0xE0u + b, 1u) ||
        !SdwWrite(Bus, SlaveBase + 0x22u + b, (UCHAR)Interval) ||
        !SdwWrite(Bus, SlaveBase + 0x24u + b, (UCHAR)kTxOffset1[Idx]) ||
        !SdwWrite(Bus, SlaveBase + 0x28u + b, (UCHAR)Lane) ||
        !SdwWrite(Bus, SlaveBase + 0x20u + b, (UCHAR)Mask)) {
        return FALSE;
    }

    const ULONG Cfg = (Mask << 24) | (kTxOffset2[Idx] << 16) | (kTxOffset1[Idx] << 8) | Interval;
    MicWr32(Bus->Master, MasterBase + mb, Cfg);
    MicWr32(Bus->Master, MasterBase + 4u + mb, Lane);
    MicWr32(Bus->Master, MasterBase + 16u + mb, 0xF0u);
    return (MicRd32(Bus->Master, MasterBase + mb) == Cfg) &&
           SdwVerify(Bus, SlaveBase + 0x20u + b, 255u, Mask);
}

static BOOLEAN SdwStream(SDW_BUS *Bus, BOOLEAN Enable) {
    ULONG Mask = 0;
    for (ULONG i = 0; i < RTL_NUMBER_OF(kMicPaths); i++) {
        Mask |= (1u << (kMicPaths[i].Adc - 1u));
    }
    const ULONG Sp = 0x100u;
    const ULONG Port = kTxPortMapping[0];
    ULONG Bank = 1u ^ (MicRd32(Bus->Master, 0x104Cu) & 1u);
    if (Enable) {
        MicWr32(Bus->Master, 0x112Cu + 0x100u * (Port - 1u), 0u);
        if (!SdwUpdate(Bus, Sp + 2u, 15u, 0u) ||
            !SdwWrite(Bus, Sp + 3u, 0u) ||
            !SdwDataBank(Bus, Bank, 0u) ||
            !SdwSwitchBank(Bus, Bank)) {
            return FALSE;
        }
        Bank ^= 1u;
    }
    return SdwDataBank(Bus, Bank, Enable ? Mask : 0u) && SdwSwitchBank(Bus, Bank);
}

/* ---- WCD9390 模拟通路与 LPASS TX Macro 抽取器 ---- */
static BOOLEAN FinishPrepareWcd(SDW_BUS *Bus) {
    if (!SdwUpdate(Bus, WCD_ANA_BIAS, 0x40u, 0u) ||
        !SdwUpdate(Bus, 0x31E1u, 0xFFu, 0x14u) ||
        !SdwUpdate(Bus, 0x31DFu, 0x1Fu, 8u) ||
        !SdwUpdate(Bus, 0x308Fu, 1u, 0u)) {
        return FALSE;
    }
    for (ULONG i = 0; i < 4u; i++) {
        ULONG Test1 = 0x306Bu + 3u * i;
        if (!SdwUpdate(Bus, Test1, 0xE0u, 0xE0u) ||
            !SdwUpdate(Bus, kBiasControl[i], 0x3Fu, (MIC_MICBIAS_MV - 1000u) / 50u)) {
            return FALSE;
        }
    }
    return TRUE;
}

static BOOLEAN SetWcdCapture(SDW_BUS *Bus, BOOLEAN Enable) {
    BOOLEAN Ok = TRUE;
    if (Enable) {
        if (!SdwUpdate(Bus, WCD_DIGITAL_CLOCK, 0xF0u, 0xF0u) ||
            !SdwUpdate(Bus, WCD_ANA_CLOCK, 0x18u, 0x18u) ||
            !SdwUpdate(Bus, WCD_TX_BIAS_CLOCK, 1u, 1u) ||
            !SdwUpdate(Bus, WCD_REQ, 3u, 2u)) {
            return FALSE;
        }
        for (ULONG i = 0; i < 4u; i++) {
            if (!SdwUpdate(Bus, 0x306Cu + 3u * i, 7u, 1u)) return FALSE;
        }
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(kMicPaths); i++) {
        const MIC_PATH *p = &kMicPaths[i];
        const ULONG n = p->Adc - 1u;
        const WCD_CHANNEL *c = &kWcdChannels[n];
        const ULONG MuxMask = 7u << c->MuxShift;
        const ULONG ModeMask = 15u << c->ModeShift;
        const ULONG ClockBit = 1u << (n + 4u);
        if (Enable) {
            if (!SdwUpdate(Bus, kBiasControl[p->Bias - 1u], 0xC0u, 0x40u) ||
                !SdwUpdate(Bus, c->Mux, MuxMask, ((ULONG)c->Select[p->Amic]) << c->MuxShift) ||
                !SdwUpdate(Bus, c->Init, 1u << c->InitBit, 1u << c->InitBit) ||
                !SdwUpdate(Bus, c->Mode, ModeMask, 1u << c->ModeShift) ||
                !SdwUpdate(Bus, WCD_DIGITAL_CLOCK, ClockBit, ClockBit) ||
                !SdwUpdate(Bus, c->Init, 1u << c->InitBit, 0u) ||
                !SdwUpdate(Bus, kGainReg[n], 31u, MIC_ADC_GAIN)) {
                return FALSE;
            }
            if (!SdwVerify(Bus, c->Mux, MuxMask, ((ULONG)c->Select[p->Amic]) << c->MuxShift) ||
                !SdwVerify(Bus, c->Mode, ModeMask, 1u << c->ModeShift) ||
                !SdwVerify(Bus, kBiasControl[p->Bias - 1u], 0xFFu, 0x40u | ((MIC_MICBIAS_MV - 1000u) / 50u))) {
                return FALSE;
            }
        } else {
            Ok = SdwUpdate(Bus, c->Mode, ModeMask, 0u) && Ok;
            Ok = SdwUpdate(Bus, c->Mux, MuxMask, 0u) && Ok;
            Ok = SdwUpdate(Bus, kBiasControl[p->Bias - 1u], 0xC0u, 0u) && Ok;
        }
    }
    if (Enable) {
        KeStallExecutionProcessor(1000); /* MICBIAS POST_PMU settling */
        return SdwUpdate(Bus, WCD_SWR_RATE, 0xFFu, 0u) && SdwVerify(Bus, WCD_SWR_RATE, 0xFFu, 0u);
    }
    Ok = SdwUpdate(Bus, WCD_DIGITAL_CLOCK, 0xF0u, 0u) && Ok;
    Ok = SdwUpdate(Bus, WCD_ANA_CLOCK, 0x18u, 0u) && Ok;
    Ok = SdwUpdate(Bus, WCD_TX_BIAS_CLOCK, 1u, 0u) && Ok;
    return SdwVerify(Bus, WCD_ANA_CLOCK, 0x18u, 0u) && Ok;
}

static VOID SetDecHpf(ULONG Reg, ULONG Val) {
    MicBits(gTxMacro, Reg + 4u, 0x60u, Val << 5);
    MicBits(gTxMacro, Reg + 0x18u, 3u, 2u);
    MicBits(gTxMacro, Reg + 0x18u, 3u, 1u);
}

static VOID DisableDecimators(VOID) {
    if (!gDecimatorsOn) return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(kMicPaths); i++) {
        const ULONG Reg = 0x400u + 0x80u * kMicPaths[i].Dec;
        const ULONG Mux = 0x100u + 8u * kMicPaths[i].Dec;
        MicBits(gTxMacro, Reg, 16u, 16u);
        MicBits(gTxMacro, Reg, 32u, 0u);
        MicBits(gTxMacro, Mux, 15u, 0u);
        MicBits(gTxMacro, Mux + 4u, 3u, 0u);
        MicBits(gTxMacro, Reg, 16u, 0u);
    }
    gDecimatorsOn = FALSE;
}

static VOID CaptureDiagBus(VOID) {
    gDiag.TxVersion = gTxBus.Version;
    gDiag.RxVersion = gRxBus.Version;
    gDiag.TxSlave = gTxBus.Slave;
    gDiag.RxSlave = gRxBus.Slave;
    gDiag.TxUid = gTxBus.Identifier;
    gDiag.RxUid = gRxBus.Identifier;
    gDiag.LastReg = gTxBus.LastReg;
    gDiag.LastIrq = gTxBus.LastIrq;
    gDiag.LastResp = gTxBus.LastResp;
    gDiag.Online = gOnline ? 1 : 0;
}

/* ---- 对外接口 ---- */
VOID ErhaiMicHwBeginStart(VOID) {
    gStage = gOnline ? MicHwDone : MicHwInit;
    gStageNextMs = 0;
}

BOOLEAN ErhaiMicHwStepStart(ULONGLONG NowMs, NTSTATUS *StatusOut) {
    if (gStage == MicHwDone) {
        *StatusOut = STATUS_SUCCESS;
        return TRUE;
    }
    if (gStageNextMs && NowMs < gStageNextMs) {
        return FALSE;
    }

    switch (gStage) {
    case MicHwInit: {
        if (gClocksOn) {
            MicSetPhase("clocks_already_on");
            *StatusOut = STATUS_DEVICE_BUSY;
            gStage = MicHwIdle;
            return TRUE;
        }
        if (!MapAllRegisters()) {
            MicSetPhase("map_registers_failed");
            *StatusOut = STATUS_INSUFFICIENT_RESOURCES;
            gStage = MicHwIdle;
            return TRUE;
        }
        NTSTATUS VrmSt = EnableCodecRails();
        if (!NT_SUCCESS(VrmSt)) {
            MicSetPhase("vrm_supply_vote_failed");
            *StatusOut = VrmSt;
            gStage = MicHwIdle;
            return TRUE;
        }
        if (!gResetReleased) {
            MicBits(gResetPin, 4u, 2u, 0u);
            MicBits(gResetPin, 0u, 0x3FFu, (1u << 9) | (2u << 6)); /* GPIO output, 6mA */
            KeStallExecutionProcessor(20);
            MicBits(gResetPin, 4u, 2u, 2u);
            KeStallExecutionProcessor(20);
            gResetReleased = TRUE;
        }
        if (!ConfigAllPins()) {
            MicSetPhase("lpi_pin_config_failed");
            *StatusOut = STATUS_DEVICE_CONFIGURATION_ERROR;
            gStage = MicHwIdle;
            return TRUE;
        }
        EnableMacroClocks();
        BOOLEAN TxOk = SdwStart(&gTxBus, MIC_TX_UID);
        BOOLEAN RxOk = SdwStart(&gRxBus, MIC_RX_UID);
        CaptureDiagBus();
        if (!TxOk) {
            MicSetPhase("sdw_tx_enum_failed");
            *StatusOut = STATUS_DEVICE_NOT_CONNECTED;
            gStage = MicHwIdle;
            return TRUE;
        }
        UCHAR Chip = 0, Ear = 0, Efuse = 0;
        if (!SdwRead(&gTxBus, 0x3402u, &Chip) ||
            !SdwRead(&gTxBus, 0x30EFu, &Ear) ||
            !SdwRead(&gTxBus, 0x34B0u, &Efuse)) {
            CaptureDiagBus();
            MicSetPhase("wcd_id_failed");
            *StatusOut = STATUS_IO_DEVICE_ERROR;
            gStage = MicHwIdle;
            return TRUE;
        }
        gDiag.WcdChipId = Chip;
        gDiag.WcdEarStatus = Ear;
        gDiag.WcdVariant = (UCHAR)((Efuse >> 1) & 15u);
        if (!RxOk) {
            MicSetPhase("sdw_rx_enum_failed");
            *StatusOut = STATUS_DEVICE_NOT_CONNECTED;
            gStage = MicHwIdle;
            return TRUE;
        }
        UCHAR AnalogBias = 0;
        if (!SdwRead(&gTxBus, WCD_ANA_BIAS, &AnalogBias)) {
            CaptureDiagBus();
            MicSetPhase("wcd_bias_read_failed");
            *StatusOut = STATUS_IO_DEVICE_ERROR;
            gStage = MicHwIdle;
            return TRUE;
        }
        if (!gCodecPrepared || !(AnalogBias & 0x80u)) {
            if (!SdwUpdate(&gTxBus, WCD_ANA_BIAS, 0xC0u, 0xC0u)) {
                CaptureDiagBus();
                MicSetPhase("wcd_bias_precharge_failed");
                *StatusOut = STATUS_IO_DEVICE_ERROR;
                gStage = MicHwIdle;
                return TRUE;
            }
            MicSetPhase("wcd_bias_precharging");
            gStageNextMs = NowMs + 10ULL;
            gStage = MicHwPrecharge;
            return FALSE;
        }
        gStageNextMs = 0;
        gStage = MicHwRoute;
        return FALSE;
    }

    case MicHwPrecharge:
        if (!FinishPrepareWcd(&gTxBus)) {
            CaptureDiagBus();
            MicSetPhase("wcd_prepare_failed");
            *StatusOut = STATUS_IO_DEVICE_ERROR;
            gStage = MicHwIdle;
            return TRUE;
        }
        gCodecPrepared = TRUE;
        gStageNextMs = 0;
        gStage = MicHwRoute;
        return FALSE;

    case MicHwRoute:
        gControlsTouched = TRUE;
        if (!SetWcdCapture(&gTxBus, TRUE)) {
            CaptureDiagBus();
            MicSetPhase("wcd_capture_route_failed");
            *StatusOut = STATUS_IO_DEVICE_ERROR;
            gStage = MicHwIdle;
            return TRUE;
        }
        gPortTouched = TRUE;
        if (!SdwStream(&gTxBus, TRUE)) {
            CaptureDiagBus();
            MicSetPhase("sdw_capture_port_failed");
            *StatusOut = STATUS_IO_DEVICE_ERROR;
            gStage = MicHwIdle;
            return TRUE;
        }
        gDecimatorsOn = TRUE;
        for (ULONG i = 0; i < RTL_NUMBER_OF(kMicPaths); i++) {
            const ULONG Reg = 0x400u + 0x80u * kMicPaths[i].Dec;
            const ULONG Mux = 0x100u + 8u * kMicPaths[i].Dec;
            MicBits(gTxMacro, Mux, 15u, kMicPaths[i].Adc);
            MicBits(gTxMacro, Mux + 4u, 3u, 1u);
            MicBits(gTxMacro, Reg + 4u, 6u, 0u);     /* ADC_DEFAULT */
            MicBits(gTxMacro, Reg, 0x3Fu, 0x34u);    /* 48 kHz, muted, clock enabled */
            SetDecHpf(Reg, 2u);
        }
        MicSetPhase("decimator_hpf_gate");
        gStageNextMs = NowMs + 6ULL;
        gStage = MicHwDecGain;
        return FALSE;

    case MicHwDecGain:
        for (ULONG i = 0; i < RTL_NUMBER_OF(kMicPaths); i++) {
            MicWr32(gTxMacro, 0x40Cu + 0x80u * kMicPaths[i].Dec, MIC_DEC_GAIN_DB);
        }
        MicSetPhase("decimator_settling");
        gStageNextMs = NowMs + 94ULL;
        gStage = MicHwDecUnmute;
        return FALSE;

    case MicHwDecUnmute:
        for (ULONG i = 0; i < RTL_NUMBER_OF(kMicPaths); i++) {
            MicBits(gTxMacro, 0x400u + 0x80u * kMicPaths[i].Dec, 16u, 0u);
        }
        MicSetPhase("decimator_hpf_cutoff");
        gStageNextMs = NowMs + 200ULL;
        gStage = MicHwDecHpf;
        return FALSE;

    case MicHwDecHpf:
        for (ULONG i = 0; i < RTL_NUMBER_OF(kMicPaths); i++) {
            const ULONG Reg = 0x400u + 0x80u * kMicPaths[i].Dec;
            const ULONG Mux = 0x100u + 8u * kMicPaths[i].Dec;
            SetDecHpf(Reg, 1u); /* 75 Hz cutoff */
            if (((MicRd32(gTxMacro, Reg) & 0x3Fu) != 0x24u) ||
                ((MicRd32(gTxMacro, Mux) & 15u) != kMicPaths[i].Adc) ||
                ((MicRd32(gTxMacro, Mux + 4u) & 3u) != 1u) ||
                ((MicRd32(gTxMacro, Reg + 4u) & 0x60u) != 0x20u) ||
                ((MicRd32(gTxMacro, Reg + 12u) & 255u) != MIC_DEC_GAIN_DB)) {
                CaptureDiagBus();
                MicSetPhase("decimator_readback_failed");
                *StatusOut = STATUS_IO_DEVICE_ERROR;
                gStage = MicHwIdle;
                return TRUE;
            }
        }
        gOnline = TRUE;
        gDiag.Starts++;
        CaptureDiagBus();
        MicSetPhase("adc1_adc4_dec0_dec1_active");
        gStage = MicHwDone;
        *StatusOut = STATUS_SUCCESS;
        return TRUE;

    default:
        *StatusOut = STATUS_INVALID_DEVICE_STATE;
        return TRUE;
    }
}

NTSTATUS ErhaiMicHwOff(VOID) {
    NTSTATUS Status = STATUS_SUCCESS;
    gStage = MicHwIdle;
    gStageNextMs = 0;
    if (!gClocksOn) return STATUS_SUCCESS;

    if (gDecimatorsOn) {
        DisableDecimators();
    }
    if (gPortTouched) {
        if (!SdwStream(&gTxBus, FALSE)) {
            MicSetPhase("sdw_port_disable_failed");
            Status = STATUS_IO_DEVICE_ERROR;
        }
        gPortTouched = FALSE;
    }
    if (gControlsTouched) {
        if (!SetWcdCapture(&gTxBus, FALSE)) {
            MicSetPhase("wcd_capture_disable_failed");
            Status = STATUS_IO_DEVICE_ERROR;
        }
        gControlsTouched = FALSE;
    }
    if (gTxBus.Master && ((gTxBus.Version >> 24) == 2u)) {
        MicWr32(gTxBus.Master, SWR_IRQ_ENABLE, 0u);
    }
    if (gRxBus.Master && ((gRxBus.Version >> 24) == 2u)) {
        MicWr32(gRxBus.Master, SWR_IRQ_ENABLE, 0u);
    }
    RestoreMacroClocks();
    if (gOnline) {
        gOnline = FALSE;
        gDiag.Stops++;
        MicSetPhase("idle");
    }
    CaptureDiagBus();
    return Status;
}

VOID ErhaiMicCleanup(VOID) {
    ErhaiMicHwOff();
    if (gResetPin)     { MmUnmapIoSpace(gResetPin, 0x1000u); gResetPin = NULL; }
    if (gLpi)          { MmUnmapIoSpace(gLpi, MIC_LPI_SIZE); gLpi = NULL; }
    if (gVaMacro)      { MmUnmapIoSpace(gVaMacro, MIC_VA_MACRO_SIZE); gVaMacro = NULL; }
    if (gTxMacro)      { MmUnmapIoSpace(gTxMacro, MIC_TX_MACRO_SIZE); gTxMacro = NULL; }
    if (gRxMacro)      { MmUnmapIoSpace(gRxMacro, MIC_RX_MACRO_SIZE); gRxMacro = NULL; }
    if (gTxBus.Master) { MmUnmapIoSpace(gTxBus.Master, MIC_MASTER_SIZE); gTxBus.Master = NULL; }
    if (gRxBus.Master) { MmUnmapIoSpace(gRxBus.Master, MIC_MASTER_SIZE); gRxBus.Master = NULL; }
    gResetReleased = FALSE;
    gCodecPrepared = FALSE;
    gRailsOn = FALSE;
}

VOID ErhaiMicGetDiag(ERHAI_MIC_DIAG *Out) {
    if (!Out) return;
    CaptureDiagBus();
    *Out = gDiag;
}
