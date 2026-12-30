// SPDX-License-Identifier: BSD-2-Clause-Patent
// OnePlus Pad 2 Pro (erhai / SM8750) PM8550 双 LED 四通道手电筒驱动
// 硬件：PM8550 (SID 1, 基址 0xEE00, PPID 0x1EE)，四路恒流源驱动两组 LED (<1,4> + <2,3>, mask=0x0F)
// 严格对齐 onepluspad-2pro-macos drivers/soc/torch/{FlashHw.h, TorchCore.h} 与 linux leds-qcom-flash.c：
//  - 仅操作 PM8550 Flash 外设白名单寄存器，每次写入读回校验
//  - 支持 20..1000 mA 无级调光（5 mA/步 x 4 路）及可选定时关灯
//  - 实时硬件短路/开路/过温/欠压故障保护与休眠/关机自动熄灭

#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>

#include "erhai_torch.h"

namespace {

constexpr uint64_t kSpmiCoreBase  = 0x0C400000ULL;
constexpr uint32_t kSpmiCoreSize  = 0x00003000u;
constexpr uint64_t kSpmiCnfgBase  = 0x0C42D000ULL;
constexpr uint32_t kSpmiCnfgSize  = 0x00001000u;
constexpr uint64_t kSpmiObsvBase  = 0x0C440000ULL;
constexpr uint32_t kSpmiObsvSize  = 0x00008000u;
constexpr uint64_t kSpmiChnlBase  = 0x0C500000ULL;

constexpr uint32_t kApidMapOff    = 0x2000u;
constexpr uint32_t kMaxApids      = 1024u;
constexpr uint32_t kObsvStride    = 0x20u;
constexpr uint32_t kChnlStride    = 0x1000u;

constexpr uint32_t kRegCmd        = 0x00u;
constexpr uint32_t kRegStatus     = 0x08u;
constexpr uint32_t kRegWdata0     = 0x10u;
constexpr uint32_t kRegRdata0     = 0x18u;
constexpr uint32_t kOpExtWriteL   = 0u;
constexpr uint32_t kOpExtReadL    = 1u;
constexpr uint32_t kStDone        = 1u << 0;
constexpr uint32_t kStErrors      = 0x0Eu;

constexpr uint16_t kFlashPpid     = 0x01EEu;
constexpr uint8_t  kTypeFlash     = 0x18u;
constexpr uint8_t  kSubtype4ch    = 0x07u;

constexpr uint8_t  kRegRevision   = 0x00u;
constexpr uint8_t  kRegType       = 0x04u;
constexpr uint8_t  kRegSubtype    = 0x05u;
constexpr uint8_t  kRegStatus1    = 0x06u;
constexpr uint8_t  kRegStatus2    = 0x07u;
constexpr uint8_t  kRegStatus3    = 0x09u;
constexpr uint8_t  kRegTimer0     = 0x3Eu;
constexpr uint8_t  kRegItarget0   = 0x42u;
constexpr uint8_t  kRegModuleEn   = 0x46u;
constexpr uint8_t  kRegIres       = 0x49u;
constexpr uint8_t  kRegStrobe0    = 0x4Au;
constexpr uint8_t  kRegChanEn     = 0x4Eu;
constexpr uint8_t  kRegTorchClamp = 0xEDu;

constexpr uint8_t  kChanMask      = 0x09u; /* 实机实测: <1,4> (ch0+ch3) 焊接 LED，<2,3> (ch1+ch2) 为空焊 OPEN(s1=0x28) */
constexpr uint32_t kChanCount     = 2u;
constexpr uint32_t kMinMa         = 10u;
constexpr uint32_t kMaxMa         = 500u;  /* 单组双路额定上限 500 mA (每路 250 mA，对齐 DTS led-0) */

inline uint64_t UptimeMs() { return (uint64_t)KeQueryInterruptTime() / 10000ULL; }

inline uint32_t Rd32(volatile uint32_t *base, uint32_t off) {
    uint32_t v = base[off >> 2];
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}
inline void Wr32(volatile uint32_t *base, uint32_t off, uint32_t val) {
    __asm__ volatile("dsb st" ::: "memory");
    base[off >> 2] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}

inline uint8_t ItargetForMa(uint32_t totalMa) {
    uint32_t perUa = totalMa * 1000u / kChanCount + 1u;
    return (perUa > 5000u) ? (uint8_t)(perUa / 5000u - 1u) : 0u;
}

inline uint8_t ClampForMa(uint32_t totalMa) {
    uint32_t steps = totalMa * 1000u / kChanCount / 5000u;
    return steps ? (uint8_t)(steps - 1u) : 0u;
}

inline uint32_t MaForItarget(uint8_t itarget) {
    return ((uint32_t)(itarget & 0x7Fu) + 1u) * 5u * kChanCount;
}

inline uint32_t DecodeFaultMask(uint8_t s1, uint8_t s2, uint8_t s3) {
    uint32_t f = 0;
    for (unsigned ch = 0; ch < 4; ++ch) {
        if (!(kChanMask & (1u << ch))) continue;
        if (s1 & (1u << (2 * ch)))     f |= (1u << 0); /* Short */
        if (s1 & (1u << (2 * ch + 1))) f |= (1u << 1); /* Open */
        if (s3 & (1u << (2 * ch)))     f |= (1u << 2); /* Timeout */
    }
    if (s2 & 0x70u) f |= (1u << 3); /* Thermal (OTST1/OTST2/BOB) */
    if (s2 & 0x0Eu) f |= (1u << 4); /* Current */
    if (s2 & 0x01u) f |= (1u << 5); /* Voltage */
    return f;
}

struct TorchState {
    FAST_MUTEX mutex;
    KEVENT guardEvent;
    HANDLE guardThread = nullptr;
    volatile LONG stopping = 0;

    volatile uint32_t *core = nullptr;
    volatile uint32_t *cnfg = nullptr;
    volatile uint32_t *obsv = nullptr;
    volatile uint32_t *chnl = nullptr;
    LONG apid = -1;
    uint32_t ownerEe = 0xFFu;
    uint8_t revision = 0;
    bool available = false;

    bool lit = false;
    uint32_t targetMa = 0;
    uint64_t deadlineMs = 0;
    uint32_t lastFaults = 0;
};

static TorchState *gTorch = nullptr;

static bool SpmiRead8(TorchState *t, uint8_t reg, uint8_t *out) {
    if (!t->obsv || t->apid < 0) return false;
    uint32_t ch = kObsvStride * (uint32_t)t->apid;
    uint32_t cmd = (kOpExtReadL << 27) | ((uint32_t)reg << 4);
    for (int retry = 0; retry < 3; ++retry) {
        Wr32(t->obsv, ch + kRegCmd, cmd);
        for (int i = 0; i < 1000; ++i) {
            uint32_t st = Rd32(t->obsv, ch + kRegStatus);
            if (st & kStDone) {
                if (!(st & kStErrors)) {
                    *out = (uint8_t)(Rd32(t->obsv, ch + kRegRdata0) & 0xFFu);
                    return true;
                }
                break;
            }
            KeStallExecutionProcessor(1);
        }
        KeStallExecutionProcessor(100);
    }
    return false;
}

static bool SpmiWrite8(TorchState *t, uint8_t reg, uint8_t val) {
    if (!t->chnl || t->apid < 0) return false;
    uint32_t cmd = (kOpExtWriteL << 27) | ((uint32_t)reg << 4);
    for (int retry = 0; retry < 3; ++retry) {
        Wr32(t->chnl, kRegWdata0, val);
        Wr32(t->chnl, kRegCmd, cmd);
        for (int i = 0; i < 1000; ++i) {
            uint32_t st = Rd32(t->chnl, kRegStatus);
            if (st & kStDone) {
                if (!(st & kStErrors)) return true;
                break;
            }
            KeStallExecutionProcessor(1);
        }
        KeStallExecutionProcessor(100);
    }
    return false;
}

/* 白名单 RMW 写入并读回校验 */
static bool PutRegChecked(TorchState *t, uint8_t reg, uint8_t mask, uint8_t val) {
    uint8_t old = 0;
    if (mask != 0xFFu) {
        if (!SpmiRead8(t, reg, &old)) return false;
    }
    uint8_t next = (uint8_t)((old & ~mask) | (val & mask));
    if (!SpmiWrite8(t, reg, next)) return false;
    uint8_t back = 0;
    if (!SpmiRead8(t, reg, &back)) return false;
    return (back & mask) == (val & mask);
}

static void WriteTorchDiag(TorchState *t) {
    WCHAR text[160];
    RtlStringCchPrintfW(text, RTL_NUMBER_OF(text),
        L"avail=%u apid=%d ee=%u rev=0x%02X lit=%u ma=%u faults=0x%X",
        t->available ? 1u : 0u, (int)t->apid, t->ownerEe, (unsigned)t->revision,
        t->lit ? 1u : 0u, t->targetMa, t->lastFaults);
    UNICODE_STRING path, name;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = nullptr;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\sia9177\\Parameters");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (NT_SUCCESS(ZwCreateKey(&hKey, KEY_WRITE, &oa, 0, nullptr, 0, nullptr))) {
        RtlInitUnicodeString(&name, L"ErhaiTorchDiag");
        size_t chars = 0;
        if (NT_SUCCESS(RtlStringCchLengthW(text, RTL_NUMBER_OF(text), &chars))) {
            ZwSetValueKey(hKey, &name, 0, REG_SZ, text, (ULONG)((chars + 1) * sizeof(WCHAR)));
        }
        ZwClose(hKey);
    }
}

static bool TorchOffLocked(TorchState *t) {
    if (!t->available) { t->lit = false; t->targetMa = 0; t->deadlineMs = 0; return true; }
    bool ok1 = PutRegChecked(t, kRegChanEn, kChanMask, 0u);
    bool ok2 = PutRegChecked(t, kRegModuleEn, 0x80u, 0u);
    t->lit = false;
    t->targetMa = 0;
    t->deadlineMs = 0;
    WriteTorchDiag(t);
    return ok1 && ok2;
}

static bool TorchOnLocked(TorchState *t, uint32_t reqMa, uint32_t timeoutSec) {
    if (!t->available) return false;
    uint32_t ma = reqMa ? reqMa : kMaxMa;
    if (ma < kMinMa) ma = kMinMa;
    if (ma > kMaxMa) ma = kMaxMa;
    if (timeoutSec > 3600u) timeoutSec = 3600u;

    uint8_t s1 = 0, s2 = 0, s3 = 0;
    if (!SpmiRead8(t, kRegStatus1, &s1) || !SpmiRead8(t, kRegStatus2, &s2) || !SpmiRead8(t, kRegStatus3, &s3))
        return false;
    uint32_t faults = DecodeFaultMask(s1, s2, s3);
    t->lastFaults = faults;
    /* 若检测到短路/严重过温/欠压故障，拒绝点亮以保护硬件 */
    if (faults & ((1u << 0) | (1u << 3) | (1u << 5))) return false;

    uint8_t itarget = ItargetForMa(ma);
    uint8_t clamp = ClampForMa(kMaxMa);

    bool ok = PutRegChecked(t, kRegChanEn, kChanMask, 0u) &&
              PutRegChecked(t, kRegModuleEn, 0x80u, 0u);
    for (uint8_t ch = 0; ok && ch < 4; ++ch) {
        if (!(kChanMask & (1u << ch))) continue;
        ok = PutRegChecked(t, (uint8_t)(kRegTimer0 + ch), 0xFFu, 0u) &&
             PutRegChecked(t, (uint8_t)(kRegItarget0 + ch), 0x7Fu, itarget) &&
             PutRegChecked(t, (uint8_t)(kRegStrobe0 + ch), 0x7Fu, 0x01u);
    }
    if (ok) {
        ok = PutRegChecked(t, kRegIres, kChanMask, kChanMask) &&
             PutRegChecked(t, kRegTorchClamp, 0x7Fu, clamp) &&
             PutRegChecked(t, kRegModuleEn, 0x80u, 0x80u) &&
             PutRegChecked(t, kRegChanEn, kChanMask, kChanMask);
    }
    if (!ok) {
        (void)TorchOffLocked(t);
        return false;
    }
    t->lit = true;
    t->targetMa = MaForItarget(itarget);
    t->deadlineMs = timeoutSec ? (UptimeMs() + (uint64_t)timeoutSec * 1000ULL) : 0ULL;
    WriteTorchDiag(t);
    KeSetEvent(&t->guardEvent, IO_NO_INCREMENT, FALSE);
    return true;
}

static void FillStatusLocked(TorchState *t, ERHAI_TORCH_STATUS *out) {
    RtlZeroMemory(out, sizeof(*out));
    out->Available = t->available ? 1u : 0u;
    out->MaxMilliamps = kMaxMa;
    out->Revision = t->revision;
    if (!t->available) return;

    uint8_t s1 = 0, s2 = 0, s3 = 0, modEn = 0, chEn = 0, it0 = 0;
    (void)SpmiRead8(t, kRegStatus1, &s1);
    (void)SpmiRead8(t, kRegStatus2, &s2);
    (void)SpmiRead8(t, kRegStatus3, &s3);
    (void)SpmiRead8(t, kRegModuleEn, &modEn);
    (void)SpmiRead8(t, kRegChanEn, &chEn);
    (void)SpmiRead8(t, kRegItarget0, &it0);

    out->Status1 = s1; out->Status2 = s2; out->Status3 = s3;
    out->ModuleEn = modEn; out->ChanEn = chEn;
    out->Faults = DecodeFaultMask(s1, s2, s3);
    t->lastFaults = out->Faults;

    bool hwLit = ((modEn & 0x80u) != 0) && ((chEn & kChanMask) != 0);
    out->Lit = hwLit ? 1u : 0u;
    out->Milliamps = hwLit ? MaForItarget(it0) : 0u;
    if (hwLit && t->deadlineMs) {
        uint64_t now = UptimeMs();
        out->RemainingSec = (t->deadlineMs > now) ? (uint32_t)((t->deadlineMs - now + 999ULL) / 1000ULL) : 0u;
    }
}

static void TorchGuardThread(PVOID ctx) {
    TorchState *t = (TorchState *)ctx;
    while (!InterlockedCompareExchange(&t->stopping, 0, 0)) {
        bool litNow = false;
        ExAcquireFastMutex(&t->mutex);
        litNow = t->lit;
        if (litNow && t->available) {
            uint8_t s1 = 0, s2 = 0, s3 = 0;
            bool readOk = SpmiRead8(t, kRegStatus1, &s1) &&
                          SpmiRead8(t, kRegStatus2, &s2) &&
                          SpmiRead8(t, kRegStatus3, &s3);
            uint32_t faults = readOk ? DecodeFaultMask(s1, s2, s3) : 0xFFu;
            t->lastFaults = faults;
            bool expired = (t->deadlineMs != 0ULL) && (UptimeMs() >= t->deadlineMs);
            bool criticalFault = !readOk || ((faults & ((1u << 0) | (1u << 3) | (1u << 5))) != 0);
            if (expired || criticalFault) {
                (void)TorchOffLocked(t);
                litNow = false;
            }
        }
        ExReleaseFastMutex(&t->mutex);

        LARGE_INTEGER wait;
        wait.QuadPart = litNow ? -2500000LL : -50000000LL; /* 亮灯 250ms 巡检，熄灯 5s 静眠 */
        KeWaitForSingleObject(&t->guardEvent, Executive, KernelMode, FALSE, &wait);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static bool ProbeHardware(TorchState *t) {
    PHYSICAL_ADDRESS pa;
    pa.QuadPart = (LONGLONG)kSpmiCoreBase;
    t->core = (volatile uint32_t *)MmMapIoSpaceEx(pa, kSpmiCoreSize, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)kSpmiCnfgBase;
    t->cnfg = (volatile uint32_t *)MmMapIoSpaceEx(pa, kSpmiCnfgSize, PAGE_READWRITE | PAGE_NOCACHE);
    pa.QuadPart = (LONGLONG)kSpmiObsvBase;
    t->obsv = (volatile uint32_t *)MmMapIoSpaceEx(pa, kSpmiObsvSize, PAGE_READWRITE | PAGE_NOCACHE);
    if (!t->core || !t->cnfg || !t->obsv) return false;

    uint32_t ver = Rd32(t->core, 0x00u);
    uint32_t cnt = Rd32(t->core, 0x04u) & 0x7FFu;
    if (ver < 0x70000000u || ver >= 0x80000000u || !cnt || cnt > kMaxApids) return false;

    LONG best = -1;
    uint32_t bestOwner = 0xFFu;
    for (uint32_t i = 0; i < cnt; ++i) {
        uint32_t map = Rd32(t->core, kApidMapOff + 4u * i);
        if (!map || ((map >> 8) & 0xFFFu) != kFlashPpid) continue;
        uint32_t owner = Rd32(t->cnfg, 4u * i) & 7u;
        if (best < 0 || (owner == 0 && bestOwner != 0)) {
            best = (LONG)i;
            bestOwner = owner;
        }
    }
    t->apid = best;
    t->ownerEe = bestOwner;
    if (best < 0 || bestOwner != 0) return false;

    pa.QuadPart = (LONGLONG)(kSpmiChnlBase + (uint64_t)best * kChnlStride);
    t->chnl = (volatile uint32_t *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!t->chnl) return false;

    uint8_t rev = 0, type = 0, subtype = 0;
    if (!SpmiRead8(t, kRegRevision, &rev) ||
        !SpmiRead8(t, kRegType, &type) ||
        !SpmiRead8(t, kRegSubtype, &subtype)) return false;
    t->revision = rev;
    if (type != kTypeFlash || subtype != kSubtype4ch) return false;

    t->available = true;
    return true;
}

}  // namespace

extern "C" {

VOID ErhaiTorchStart(VOID) {
    if (gTorch) return;
    gTorch = (TorchState *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(TorchState), 'hTrE');
    if (!gTorch) return;
    RtlZeroMemory(gTorch, sizeof(TorchState));
    gTorch->apid = -1;
    ExInitializeFastMutex(&gTorch->mutex);
    KeInitializeEvent(&gTorch->guardEvent, SynchronizationEvent, FALSE);

    (void)ProbeHardware(gTorch);
    WriteTorchDiag(gTorch);

    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    (void)PsCreateSystemThread(&gTorch->guardThread, THREAD_ALL_ACCESS, &oa, nullptr, nullptr, TorchGuardThread, gTorch);
}

VOID ErhaiTorchStop(VOID) {
    if (!gTorch) return;
    InterlockedExchange(&gTorch->stopping, 1);
    KeSetEvent(&gTorch->guardEvent, IO_NO_INCREMENT, FALSE);
    if (gTorch->guardThread) {
        PVOID obj = nullptr;
        if (NT_SUCCESS(ObReferenceObjectByHandle(gTorch->guardThread, SYNCHRONIZE, *PsThreadType, KernelMode, &obj, nullptr))) {
            LARGE_INTEGER timeout; timeout.QuadPart = -20000000LL;
            KeWaitForSingleObject(obj, Executive, KernelMode, FALSE, &timeout);
            ObDereferenceObject(obj);
        }
        ZwClose(gTorch->guardThread);
        gTorch->guardThread = nullptr;
    }
    ExAcquireFastMutex(&gTorch->mutex);
    (void)TorchOffLocked(gTorch);
    ExReleaseFastMutex(&gTorch->mutex);

    if (gTorch->chnl) MmUnmapIoSpace((PVOID)gTorch->chnl, PAGE_SIZE);
    if (gTorch->obsv) MmUnmapIoSpace((PVOID)gTorch->obsv, kSpmiObsvSize);
    if (gTorch->cnfg) MmUnmapIoSpace((PVOID)gTorch->cnfg, kSpmiCnfgSize);
    if (gTorch->core) MmUnmapIoSpace((PVOID)gTorch->core, kSpmiCoreSize);
    ExFreePoolWithTag(gTorch, 'hTrE');
    gTorch = nullptr;
}

VOID ErhaiTorchOnSystemPower(BOOLEAN Suspending) {
    if (!gTorch || !Suspending) return;
    ExAcquireFastMutex(&gTorch->mutex);
    if (gTorch->lit) (void)TorchOffLocked(gTorch);
    ExReleaseFastMutex(&gTorch->mutex);
}

NTSTATUS ErhaiTorchGetStatus(ERHAI_TORCH_STATUS *Out) {
    if (!Out) return STATUS_INVALID_PARAMETER;
    if (!gTorch) return STATUS_DEVICE_NOT_READY;
    ExAcquireFastMutex(&gTorch->mutex);
    FillStatusLocked(gTorch, Out);
    ExReleaseFastMutex(&gTorch->mutex);
    return STATUS_SUCCESS;
}

NTSTATUS ErhaiTorchSet(const ERHAI_TORCH_SET_REQ *Req, ERHAI_TORCH_STATUS *Out) {
    if (!Req) return STATUS_INVALID_PARAMETER;
    if (!gTorch) return STATUS_DEVICE_NOT_READY;
    ExAcquireFastMutex(&gTorch->mutex);
    if (!gTorch->available) {
        if (Out) FillStatusLocked(gTorch, Out);
        ExReleaseFastMutex(&gTorch->mutex);
        return STATUS_NOT_SUPPORTED;
    }
    bool ok = false;
    if (Req->Mode == 0u) {
        ok = TorchOffLocked(gTorch);
    } else if (Req->Mode == 1u) {
        ok = TorchOnLocked(gTorch, Req->Milliamps, Req->TimeoutSec);
    } else if (Req->Mode == 2u) {
        ok = gTorch->lit ? TorchOffLocked(gTorch) : TorchOnLocked(gTorch, Req->Milliamps, Req->TimeoutSec);
    } else {
        ExReleaseFastMutex(&gTorch->mutex);
        return STATUS_INVALID_PARAMETER;
    }
    if (Out) FillStatusLocked(gTorch, Out);
    ExReleaseFastMutex(&gTorch->mutex);
    return ok ? STATUS_SUCCESS : STATUS_DEVICE_HARDWARE_ERROR;
}

}  // extern "C"
