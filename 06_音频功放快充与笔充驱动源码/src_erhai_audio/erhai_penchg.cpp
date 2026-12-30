// SPDX-License-Identifier: GPL-2.0-only
// OnePlus Pad 2 Pro (erhai / SM8750) CPS8601 手写笔磁吸无线充电器驱动
// 严格对齐 yzddmr6/linux-sm8750 drivers/power/supply/cps8601.c (v1.0.2 原厂上电顺序)
// 硬件：i2c_hub_3 (SDA=GPIO70, SCL=GPIO71, addr=0x41) + INT=172, SLEEP=106, SCAN=56, OFF_STATE=107, SW_EN=105
// 供电：ADSP PMIC GLINK owner=0x8011, opcode=0x10007 (DEFAULT=100/7V, ATTACH=160/10.01V, OFF=0)

#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>

#include "erhai_penchg.h"
#include "power/TimedI2c.h"
#include "power/Cps8601Fw.h"

inline void *operator new(size_t, void *p) noexcept { return p; }

namespace {

using namespace erhaipump;

constexpr uint64_t kTlmmBase = 0x0F100000ULL;
constexpr unsigned kI2cPins[2] = { 70u, 71u }; /* i2c_hub_3: SDA=70, SCL=71 */
constexpr uint8_t  kCpsAddr = 0x41u;

constexpr unsigned kGpioInt      = 172u; /* 输入, 上拉, 下降沿/低有效 */
constexpr unsigned kGpioSleep    = 106u; /* GP_0: 高=唤醒 */
constexpr unsigned kGpioScan     = 56u;  /* GP_1: 高=扫描线圈 */
constexpr unsigned kGpioOffState = 107u; /* GP_3: 高=禁止充电, 低=允许充电 */
constexpr unsigned kGpioSwEn     = 105u; /* GP_2: 高=MCU供电 */

constexpr uint16_t kRegChipId    = 0x00u;
constexpr uint16_t kRegFwVer     = 0x02u;
constexpr uint16_t kRegIrqClear  = 0x05u;
constexpr uint16_t kRegIrqStatus = 0x07u;
constexpr uint16_t kRegIrqAck    = 0x09u;
constexpr uint16_t kRegCtrl      = 0x0Bu;
constexpr uint16_t kRegPingWidth = 0x11u;
constexpr uint16_t kRegQCaliRes  = 0x13u;
constexpr uint16_t kRegQCaliMode = 0x15u;
constexpr uint16_t kRegOcpTh     = 0x28u;
constexpr uint16_t kRegOvpTh     = 0x2Au;
constexpr uint16_t kRegLvpTh     = 0x2Cu;
constexpr uint16_t kRegFodTh     = 0x2Fu;
constexpr uint16_t kRegTxVolt    = 0x34u;
constexpr uint16_t kRegTxCurr    = 0x38u;
constexpr uint16_t kRegChgStatus = 0x3Eu;
constexpr uint16_t kRegRxFrame   = 0x40u;

constexpr uint16_t kChipIdExpect = 0x8601u;
constexpr uint16_t kOcpThresh    = 500u;
constexpr uint16_t kOvpThresh    = 12000u;
constexpr uint16_t kLvpThresh    = 4000u;
constexpr uint16_t kFodThresh    = 400u;

constexpr uint16_t kIrqTxWakeup   = 1u << 0;
constexpr uint16_t kIrqPingOk     = 1u << 1;
constexpr uint16_t kIrqRxFrame    = 1u << 5;
constexpr uint16_t kIrqChgState   = 1u << 6;
constexpr uint16_t kIrqRxAttach   = 1u << 9;
constexpr uint16_t kIrqRxDetach   = 1u << 10;
constexpr uint16_t kIrqQCali      = 1u << 12;
constexpr uint16_t kIrqMislocated = 1u << 13;

/* 32-bit 编程空间寄存器 */
constexpr uint32_t kProgEn        = 0xFFFFFF00u;
constexpr uint32_t kProgKey       = 0x40040030u;
constexpr uint32_t kProgCfg       = 0x40040070u;
constexpr uint32_t kProgMode      = 0x40040008u;
constexpr uint32_t kProgMask      = 0x40040048u;
constexpr uint32_t kProgAux       = 0x4000E000u;
constexpr uint32_t kProgBootLatch = 0x40040014u;

constexpr uint32_t kSramBootBase  = 0x20000000u;
constexpr uint32_t kSramStatus    = 0x200009F8u;
constexpr uint32_t kSramCmd       = 0x200009FCu;
constexpr uint32_t kSramWindowA   = 0x20000A00u;
constexpr uint32_t kSramWindowB   = 0x20000B00u;

constexpr uint32_t kBootCmdPutA   = 0x10u;
constexpr uint32_t kBootCmdPutB   = 0x20u;
constexpr uint32_t kBootCmdErase  = 0x70u;
constexpr uint32_t kBootCmdCommit = 0x80u;
constexpr uint32_t kBootCmdVerify = 0x90u;
constexpr uint32_t kBootCmdCrcSrm = 0xB0u;

/* ADSP PMIC GLINK HBoost 消息 */
constexpr uint32_t kHboostOwner   = 0x8011u;
constexpr uint32_t kHboostReqType = 1u;
constexpr uint32_t kHboostOpcode  = 0x10007u;
constexpr uint8_t  kHboostDefault = 100u; /* 7000 mV */
constexpr uint8_t  kHboostAttach  = 160u; /* 10010 mV */

constexpr uint32_t kCtlPullUp       = 3u;
constexpr uint32_t kCtlFunction     = 0xFu << 2;
constexpr uint32_t kCtlOutputEnable = 1u << 9;
constexpr uint32_t kCtlEgpioPresent = 1u << 11;
constexpr uint32_t kCtlEgpioEnable  = 1u << 12;

inline uint64_t UptimeMs() { return (uint64_t)KeQueryInterruptTime() / 10000ULL; }
inline uint64_t ReadCntvct() { return __builtin_arm_rsr64("cntvct_el0"); }
inline uint64_t ReadCntfrq() { uint64_t f = __builtin_arm_rsr64("cntfrq_el0"); return f ? f : 19200000ULL; }
inline uint64_t NsToTicks(uint32_t ns, uint64_t freq) { return ((uint64_t)ns * freq + 999999999ULL) / 1000000000ULL; }

inline uint32_t Le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline void PutLe32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

struct PenPin {
    volatile uint32_t *regs = nullptr;
    uint32_t origCtl = 0, origIo = 0;

    bool Open(unsigned n) {
        if (regs) return true;
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)(kTlmmBase + (uint64_t)n * 0x1000ULL);
        regs = (volatile uint32_t *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (!regs) return false;
        origCtl = regs[0];
        origIo = regs[1];
        return true;
    }
    void ConfigInput(uint32_t bias) {
        if (!regs) return;
        uint32_t c = (origCtl & ~(kCtlFunction | kCtlOutputEnable | 3u)) | (bias & 3u);
        if (c & kCtlEgpioPresent) c |= kCtlEgpioEnable;
        regs[0] = c;
        __builtin_arm_dsb(0xf);
    }
    void ConfigOutput(bool high) {
        if (!regs) return;
        regs[1] = high ? 2u : 0u;
        uint32_t c = (origCtl & ~(kCtlFunction | 3u)) | kCtlOutputEnable;
        if (c & kCtlEgpioPresent) c |= kCtlEgpioEnable;
        regs[0] = c;
        __builtin_arm_dsb(0xf);
    }
    void Set(bool high) {
        if (!regs) return;
        regs[1] = high ? 2u : 0u;
        __builtin_arm_dsb(0xf);
    }
    bool ReadHigh() const { return regs ? ((regs[1] & 1u) != 0) : true; }
    void Close(bool restore) {
        if (!regs) return;
        if (restore) {
            regs[1] = origIo & 2u;
            regs[0] = origCtl;
            __builtin_arm_dsb(0xf);
        }
        MmUnmapIoSpace((PVOID)regs, PAGE_SIZE);
        regs = nullptr;
    }
};

struct PenI2c {
    PenPin sda, scl;
    TimedI2c io;
    uint32_t sdaFree = 0, sclFree = 0;
    bool taken = false;
    uint32_t errors = 0;

    bool Map() { return sda.Open(kI2cPins[0]) && scl.Open(kI2cPins[1]); }
    void Take() {
        auto relCtl = [](uint32_t ctl) {
            ctl = (ctl & ~(kCtlFunction | kCtlOutputEnable | 3u)) | kCtlPullUp;
            return (ctl & kCtlEgpioPresent) ? (ctl | kCtlEgpioEnable) : ctl;
        };
        sdaFree = relCtl(sda.origCtl);
        sclFree = relCtl(scl.origCtl);
        sda.regs[0] = sdaFree; sda.regs[1] = 0;
        scl.regs[0] = sclFree; scl.regs[1] = 0;
        __builtin_arm_dsb(0xf);
        uint64_t freq = ReadCntfrq();
        I2cTiming t;
        uint64_t ns[8];
        for (unsigned i = 0; i < 8; ++i) ns[i] = NsToTicks(kStandardModeNs[i], freq) + 2;
        t = { ns[0], ns[1], ns[2], ns[3], ns[4], ns[5], ns[6], ns[7], NsToTicks(2000000u, freq) };
        io.configure({ this,
            [](void *ctx, bool rel) {
                auto *b = (PenI2c *)ctx;
                b->sda.regs[0] = rel ? b->sdaFree : (b->sdaFree | kCtlOutputEnable);
                __builtin_arm_dsb(0xf);
            },
            [](void *ctx, bool rel) {
                auto *b = (PenI2c *)ctx;
                b->scl.regs[0] = rel ? b->sclFree : (b->sclFree | kCtlOutputEnable);
                __builtin_arm_dsb(0xf);
            },
            [](void *ctx) { return ((PenI2c *)ctx)->sda.ReadHigh(); },
            [](void *ctx) { return ((PenI2c *)ctx)->scl.ReadHigh(); },
            [](void *) { return ReadCntvct(); }
        }, t);
        taken = true;
        KeStallExecutionProcessor(20);
    }
    void Close() {
        if (taken) {
            sda.regs[0] = sdaFree; scl.regs[0] = sclFree;
            __builtin_arm_dsb(0xf);
            taken = false;
        }
        sda.Close(true);
        scl.Close(true);
    }

    int ReadReg16(uint16_t reg, uint8_t *out, unsigned len) {
        if (!taken) return -19;
        uint8_t addr[2] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFFu) };
        KIRQL irql;
        KeRaiseIrql(DISPATCH_LEVEL, &irql);
        int r = io.writeRead(kCpsAddr, addr, 2, out, len);
        KeLowerIrql(irql);
        if (r) ++errors;
        return r;
    }
    int WriteReg16Byte(uint16_t reg, uint8_t val) {
        if (!taken) return -19;
        uint8_t buf[3] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFFu), val };
        KIRQL irql;
        KeRaiseIrql(DISPATCH_LEVEL, &irql);
        int r = io.write(kCpsAddr, buf, 3);
        KeLowerIrql(irql);
        if (r) ++errors;
        return r;
    }
    int Read16(uint16_t reg, uint16_t *val) {
        uint8_t lo = 0, hi = 0;
        int r = ReadReg16(reg, &lo, 1);
        if (!r) r = ReadReg16((uint16_t)(reg + 1u), &hi, 1);
        if (!r) *val = (uint16_t)lo | ((uint16_t)hi << 8);
        return r;
    }
    int Write16(uint16_t reg, uint16_t val) {
        int r = WriteReg16Byte(reg, (uint8_t)(val & 0xFFu));
        if (!r) r = WriteReg16Byte((uint16_t)(reg + 1u), (uint8_t)(val >> 8));
        return r;
    }
    int ProgWriteRaw(uint32_t reg, const uint8_t *data, unsigned len) {
        if (!taken || len > 32u) return -22;
        uint8_t buf[36];
        buf[0] = (uint8_t)(reg >> 24); buf[1] = (uint8_t)(reg >> 16);
        buf[2] = (uint8_t)(reg >> 8);  buf[3] = (uint8_t)(reg);
        RtlCopyMemory(buf + 4, data, len);
        KIRQL irql;
        KeRaiseIrql(DISPATCH_LEVEL, &irql);
        int r = io.write(kCpsAddr, buf, 4u + len);
        KeLowerIrql(irql);
        if (r) ++errors;
        return r;
    }
    int ProgReadWord(uint32_t reg, uint32_t *val) {
        if (!taken) return -19;
        uint8_t addr[4] = { (uint8_t)(reg >> 24), (uint8_t)(reg >> 16), (uint8_t)(reg >> 8), (uint8_t)(reg) };
        uint8_t d[4] = { 0 };
        KIRQL irql;
        KeRaiseIrql(DISPATCH_LEVEL, &irql);
        int r = io.writeRead(kCpsAddr, addr, 4, d, 4);
        KeLowerIrql(irql);
        if (r) { ++errors; return r; }
        *val = Le32(d);
        return 0;
    }
    int ProgWriteWord(uint32_t reg, uint32_t val) {
        uint8_t d[4];
        PutLe32(d, val);
        return ProgWriteRaw(reg, d, 4);
    }
    int ProgWriteSram(uint32_t addr, const uint8_t *buf, unsigned len) {
        while (len > 32u) {
            int r = ProgWriteRaw(addr, buf, 32u);
            if (r) return r;
            addr += 32u; buf += 32u; len -= 32u;
        }
        return len ? ProgWriteRaw(addr, buf, len) : 0;
    }
};

struct PenChgState {
    KSPIN_LOCK lock;
    KEVENT wakeEvent;
    KEVENT hboostEvent;
    HANDLE threadHandle = nullptr;
    volatile LONG stopping = 0;
    volatile LONG suspending = 0;
    volatile LONG channelUp = 0;
    volatile LONG pendingCmd = 0; /* 1=scan, 2=fsk, 3=qcali, 4=reinit */

    /* GLINK TX 单槽缓冲（供 erhai_fastchg.cpp 顺带泵发） */
    uint8_t txBuf[16] = { 0 };
    uint32_t txLen = 0;
    uint32_t hboostRet = 0xFFFFFFFFu;
    bool hboostAcked = false;
    bool hboostActive = false;
    uint8_t hboostCode = 0;

    PenI2c i2c;
    PenPin pinInt, pinSleep, pinScan, pinOffState, pinSwEn;

    bool ready = false;
    bool present = false;
    uint16_t chipId = 0;
    uint16_t fwVer = 0;
    int32_t penSoc = -1;
    uint64_t penAddr = 0;
    uint64_t frameAddr = 0;
    uint32_t frameCheck = 0;
    bool haveCheck = false;
    uint16_t txVolt = 0;
    uint16_t txCurr = 0;
    uint32_t chgStatus = 0;
    uint32_t irqCount = 0;
    uint32_t stage = 0;
    uint32_t initRetries = 0;
    uint64_t nextRetryMs = 0;
    uint64_t lastDiagMs = 0;
    bool prevIntLow = false;
};

static PenChgState *gPen = nullptr;

/* 可被 stop / suspend 立即打断的睡眠，绝不阻塞关机 */
static bool InterruptibleSleep(PenChgState *s, uint32_t ms) {
    uint64_t deadline = UptimeMs() + ms;
    while (UptimeMs() < deadline) {
        if (InterlockedCompareExchange(&s->stopping, 0, 0) ||
            InterlockedCompareExchange(&s->suspending, 0, 0)) return false;
        uint64_t rem = deadline - UptimeMs();
        uint32_t chunk = (rem > 50ULL) ? 50u : (uint32_t)rem;
        if (!chunk) break;
        LARGE_INTEGER d;
        d.QuadPart = -(LONGLONG)chunk * 10000LL;
        KeWaitForSingleObject(&s->wakeEvent, Executive, KernelMode, FALSE, &d);
    }
    return !InterlockedCompareExchange(&s->stopping, 0, 0) &&
           !InterlockedCompareExchange(&s->suspending, 0, 0);
}

static void RawSleepMs(uint32_t ms) {
    LARGE_INTEGER d;
    d.QuadPart = -(LONGLONG)ms * 10000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &d);
}

static uint16_t CpsCrc16(const uint8_t *buf, size_t len) {
    uint16_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)buf[i] << 8;
        for (int b = 0; b < 8; ++b)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}

static void WriteDiagReg(PenChgState *s, bool force) {
    uint64_t now = UptimeMs();
    if (!force && (now - s->lastDiagMs < 3000ULL)) return;
    s->lastDiagMs = now;
    WCHAR text[256];
    RtlStringCchPrintfW(text, RTL_NUMBER_OF(text),
        L"rdy=%u stg=%u id=0x%04X fw=0x%04X hb=%u(ret=0x%X,act=%u) pres=%u soc=%d mac=%012llX v=%umV i=%umA chg=0x%X irq=%u i2cErr=%u",
        s->ready ? 1u : 0u, s->stage, (unsigned)s->chipId, (unsigned)s->fwVer,
        (unsigned)s->hboostCode, s->hboostRet, s->hboostActive ? 1u : 0u,
        s->present ? 1u : 0u, s->penSoc, (unsigned long long)s->penAddr,
        (unsigned)s->txVolt, (unsigned)s->txCurr, s->chgStatus, s->irqCount, s->i2c.errors);
    UNICODE_STRING path, name;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = nullptr;
    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\sia9177\\Parameters");
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (NT_SUCCESS(ZwCreateKey(&hKey, KEY_WRITE, &oa, 0, nullptr, 0, nullptr))) {
        RtlInitUnicodeString(&name, L"ErhaiPenChgDiag");
        size_t chars = 0;
        if (NT_SUCCESS(RtlStringCchLengthW(text, RTL_NUMBER_OF(text), &chars))) {
            ZwSetValueKey(hKey, &name, 0, REG_SZ, text, (ULONG)((chars + 1) * sizeof(WCHAR)));
        }
        ZwClose(hKey);
    }
    /* 同步易失状态供用户态 ErhaiPenBridge 实时联动磁吸吸附/取下事件 */
    UNICODE_STRING stPath;
    OBJECT_ATTRIBUTES stOa;
    HANDLE hSt = nullptr;
    RtlInitUnicodeString(&stPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\sia9177\\PenChargerStatus");
    InitializeObjectAttributes(&stOa, &stPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    if (NT_SUCCESS(ZwCreateKey(&hSt, KEY_WRITE, &stOa, 0, nullptr, REG_OPTION_VOLATILE, nullptr))) {
        ULONG vReady = s->ready ? 1u : 0u;
        ULONG vAttached = s->present ? 1u : 0u;
        ULONG vSoc = (s->penSoc >= 0 && s->penSoc <= 100) ? (ULONG)s->penSoc : 0xFFFFFFFFu;
        UNICODE_STRING n1 = RTL_CONSTANT_STRING(L"Ready");
        UNICODE_STRING n2 = RTL_CONSTANT_STRING(L"Attached");
        UNICODE_STRING n3 = RTL_CONSTANT_STRING(L"PenSoc");
        ZwSetValueKey(hSt, &n1, 0, REG_DWORD, &vReady, sizeof(vReady));
        ZwSetValueKey(hSt, &n2, 0, REG_DWORD, &vAttached, sizeof(vAttached));
        ZwSetValueKey(hSt, &n3, 0, REG_DWORD, &vSoc, sizeof(vSoc));
        ZwClose(hSt);
    }
}

/* 发送 ADSP PMIC GLINK hboost 请求（ACK 门控，最多 60 轮 x 512ms） */
static bool HboostReq(PenChgState *s, uint8_t code) {
    uint32_t rounds = code ? 60u : 1u;
    for (uint32_t i = 0; i < rounds; ++i) {
        if (code && (InterlockedCompareExchange(&s->stopping, 0, 0) ||
                     InterlockedCompareExchange(&s->suspending, 0, 0))) return false;
        if (!InterlockedCompareExchange(&s->channelUp, 0, 0)) {
            if (!code) return false;
            if (!InterruptibleSleep(s, 300)) return false;
            continue;
        }
        KIRQL irql;
        KeAcquireSpinLock(&s->lock, &irql);
        PutLe32(s->txBuf + 0, kHboostOwner);
        PutLe32(s->txBuf + 4, kHboostReqType);
        PutLe32(s->txBuf + 8, kHboostOpcode);
        s->txBuf[12] = code;
        s->txBuf[13] = 0; s->txBuf[14] = 0; s->txBuf[15] = 0;
        s->txLen = 16u;
        s->hboostAcked = false;
        s->hboostRet = 0xFFFFFFFFu;
        KeClearEvent(&s->hboostEvent);
        KeReleaseSpinLock(&s->lock, irql);

        LARGE_INTEGER timeout;
        timeout.QuadPart = -5120000LL; /* 512ms */
        KeWaitForSingleObject(&s->hboostEvent, Executive, KernelMode, FALSE, &timeout);

        KeAcquireSpinLock(&s->lock, &irql);
        bool ack = s->hboostAcked;
        uint32_t ret = s->hboostRet;
        KeReleaseSpinLock(&s->lock, irql);

        if (ack && ret == 0) {
            s->hboostCode = code;
            s->hboostActive = (code != 0);
            return true;
        }
        if (code && ack && ret != 0) {
            if (!InterruptibleSleep(s, 500)) return false;
        }
    }
    return false;
}

static bool PowerOnMcu(PenChgState *s) {
    /* v1.0.2 原厂/社区实测 20/20 必应答顺序：wake 领先 sw_en 20ms，再等 2500ms */
    s->pinSleep.Set(true);
    if (!InterruptibleSleep(s, 20)) return false;
    s->pinSwEn.Set(true);
    return InterruptibleSleep(s, 2500);
}

static void HwResetMcu(PenChgState *s) {
    s->pinSwEn.Set(false);
    RawSleepMs(50);
    s->pinSwEn.Set(true);
    RawSleepMs(50);
}

static void PowerOffMcu(PenChgState *s) {
    /* 严禁写 vendor shutdown 寄存器锁死 MCU；仅按原厂逆序撤回控制线 */
    s->pinSwEn.Set(false);
    s->pinSleep.Set(false);
    s->pinScan.Set(false);
    s->pinOffState.Set(false);
}

static bool BootWaitDone(PenChgState *s) {
    for (int tries = 0; tries < 3001; ++tries) {
        if (InterlockedCompareExchange(&s->stopping, 0, 0)) return false;
        uint32_t st = 0;
        if (s->i2c.ProgReadWord(kSramStatus, &st) != 0) return false;
        st &= 0xF0u;
        if (st == 0x20u) return true;
        if (st != 0x10u) return false;
        RawSleepMs(1);
    }
    return false;
}

static bool LoadBootloader(PenChgState *s) {
    const uint32_t blLen = (uint32_t)sizeof(kCps8601Bl);
    if (s->i2c.ProgWriteWord(kProgEn, 0x0Eu)) return false;
    RawSleepMs(110);
    if (s->i2c.ProgWriteWord(kProgKey, 0xFFFFFFFFu) ||
        s->i2c.ProgWriteWord(kProgCfg, 0xA061u) ||
        s->i2c.ProgWriteWord(kProgMode, 0x08u) ||
        s->i2c.ProgWriteWord(kProgAux, 0u) ||
        s->i2c.ProgWriteWord(kProgMask, 0xFFFu) ||
        s->i2c.ProgWriteWord(kProgKey, 0u)) return false;

    if (s->i2c.ProgWriteSram(kSramBootBase, kCps8601Bl, blLen)) return false;

    if (s->i2c.ProgWriteWord(kProgKey, 0xFFFFFFFFu) ||
        s->i2c.ProgWriteWord(kProgBootLatch, 1u) ||
        s->i2c.ProgWriteWord(kProgMode, 0x20u)) return false;
    RawSleepMs(10);

    if (s->i2c.ProgWriteWord(kProgEn, 0x0Eu)) return false;
    RawSleepMs(110);
    uint32_t crc = 0;
    if (s->i2c.ProgWriteWord(kProgKey, 0xFFFFFFFFu) ||
        s->i2c.ProgWriteWord(kProgCfg, 0xA061u) ||
        s->i2c.ProgWriteWord(kSramWindowA, blLen) ||
        s->i2c.ProgWriteWord(kSramCmd, kBootCmdCrcSrm) ||
        !BootWaitDone(s) ||
        s->i2c.ProgReadWord(kSramWindowA, &crc)) return false;
    return crc == CpsCrc16(kCps8601Bl, blLen);
}

static bool DoFwUpdate(PenChgState *s) {
    const uint32_t fwLen = (uint32_t)sizeof(kCps8601Fw);
    for (int retry = 0; retry < 5; ++retry) {
        if (InterlockedCompareExchange(&s->stopping, 0, 0)) return false;
        if (!LoadBootloader(s)) continue;
        if (s->i2c.ProgWriteWord(kProgEn, 0x0Eu)) continue;
        RawSleepMs(110);
        if (s->i2c.ProgWriteWord(kProgKey, 0xFFFFFFFFu) ||
            s->i2c.ProgWriteWord(kSramCmd, kBootCmdErase)) continue;
        RawSleepMs(10);
        if (!BootWaitDone(s)) continue;

        bool ok = true;
        for (uint32_t off = 0; off < fwLen; off += 0x100u) {
            uint32_t n = (fwLen - off > 0x100u) ? 0x100u : (fwLen - off);
            bool winB = (off & 0x100u) != 0;
            if (s->i2c.ProgWriteSram(winB ? kSramWindowB : kSramWindowA, kCps8601Fw + off, n)) { ok = false; break; }
            if (off && !BootWaitDone(s)) { ok = false; break; }
            if (s->i2c.ProgWriteWord(kSramCmd, winB ? kBootCmdPutB : kBootCmdPutA)) { ok = false; break; }
        }
        if (!ok || !BootWaitDone(s)) continue;

        uint32_t crc = 0;
        if (s->i2c.ProgWriteWord(kSramWindowA, fwLen) ||
            s->i2c.ProgWriteWord(kSramCmd, kBootCmdVerify) ||
            !BootWaitDone(s) ||
            s->i2c.ProgReadWord(kSramWindowA, &crc)) continue;
        if (crc != CpsCrc16(kCps8601Fw, fwLen)) continue;

        if (s->i2c.ProgWriteWord(kSramCmd, kBootCmdCommit) || !BootWaitDone(s)) continue;
        if (s->i2c.ProgWriteWord(kProgEn, 0x0Eu)) continue;
        RawSleepMs(100);
        if (s->i2c.ProgWriteWord(kProgKey, 0xFFFFFFFFu) ||
            s->i2c.ProgWriteWord(kProgCfg, 0xA061u) ||
            s->i2c.ProgWriteWord(kProgMode, 0x01u) ||
            s->i2c.ProgWriteWord(kProgCfg, 0u) ||
            s->i2c.ProgWriteWord(kProgKey, 0u) ||
            s->i2c.ProgWriteWord(kProgEn, 0u)) continue;
        return true;
    }
    return false;
}

static void CheckAndUpdateFw(PenChgState *s) {
    uint16_t sysVer = 0;
    if (s->i2c.Read16(kRegFwVer, &sysVer) == 0 && sysVer == kCps8601FwBinVer) {
        s->fwVer = sysVer;
        return; /* 已是 0x011e 原厂最新固件，零擦写 */
    }
    (void)DoFwUpdate(s);
}

static void HandlePenAddress(PenChgState *s, const uint8_t *frame) {
    if (frame[1] == 0xC1u) {
        s->frameCheck = (uint32_t)frame[2] | ((uint32_t)frame[3] << 8) | ((uint32_t)frame[4] << 16);
        s->haveCheck = true;
    } else if (frame[1] == 0xB6u && frame[5] == 0x48u && frame[6] == 0xB7u) {
        uint64_t addr = 0;
        for (unsigned i = 0; i < 3; ++i) {
            uint8_t a = frame[2 + i], b = frame[7 + i];
            addr |= (uint64_t)(uint8_t)((a << 4) | (b >> 4)) << (8 * i);
            addr |= (uint64_t)(uint8_t)((b << 4) | (a >> 4)) << (24 + 8 * i);
        }
        s->frameAddr = addr;
    } else {
        return;
    }
    uint64_t addr = s->frameAddr;
    if (s->present && addr && addr != 0xFFFFFFFFFFFFULL && s->haveCheck &&
        (((addr >> 24) ^ addr) & 0xFFFFFFULL) == s->frameCheck) {
        s->penAddr = addr;
    }
}

static void HandleRxFrame(PenChgState *s) {
    uint8_t frame[11] = { 0 };
    for (unsigned i = 0; i < 11; ++i) {
        if (s->i2c.ReadReg16((uint16_t)(kRegRxFrame + i), &frame[i], 1) != 0) return;
    }
    if (frame[0] == 0x28u && frame[1] == 0x17u) {
        s->penSoc = (int32_t)frame[2];
    } else if (frame[0] == 0x48u) {
        HandlePenAddress(s, frame);
    }
}

static void ServiceCpsIrq(PenChgState *s) {
    uint16_t st = 0;
    s->irqCount++;
    (void)s->i2c.Write16(kRegIrqClear, 0xFFFFu);
    if (s->i2c.Read16(kRegIrqStatus, &st) != 0) return;
    (void)s->i2c.Write16(kRegIrqAck, st);

    if (st & kIrqRxAttach) {
        uint16_t pw = 0;
        (void)s->i2c.Read16(kRegPingWidth, &pw);
        s->frameAddr = 0; s->haveCheck = false; s->penAddr = 0;
        s->present = true;
        /* 检测到笔吸附：立刻通过 GLINK 升压至 10.01V (code=160) 启动无线充 */
        (void)HboostReq(s, kHboostAttach);
        WriteDiagReg(s, true);
    }
    if (st & kIrqRxDetach) {
        s->present = false;
        s->penSoc = -1;
        s->frameAddr = 0; s->haveCheck = false; s->penAddr = 0;
        WriteDiagReg(s, true);
    }
    if (st & kIrqRxFrame) {
        HandleRxFrame(s);
        WriteDiagReg(s, true);
    }
    if (st & kIrqChgState) {
        uint8_t chg = 0;
        if (s->i2c.ReadReg16(kRegChgStatus, &chg, 1) == 0) s->chgStatus = chg;
    }
}

static bool InitSequence(PenChgState *s) {
    s->ready = false;
    s->stage = 10;
    WriteDiagReg(s, true);

    /* 1. 向 ADSP 请求 hboost 默认电压 7V (code=100) */
    if (!HboostReq(s, kHboostDefault)) {
        s->stage = 0xE010;
        WriteDiagReg(s, true);
        return false;
    }
    s->stage = 20;

    /* 2. 允许充电 (off_state=0)，并按原厂顺序唤醒上电 (wake 领先 sw_en 20ms, 等 2500ms) */
    s->pinOffState.Set(false);
    if (!PowerOnMcu(s)) return false;
    s->stage = 30;

    /* 3. 先校验/补刷应用固件，再硬件复位进入应用态并再等 2500ms */
    CheckAndUpdateFw(s);
    HwResetMcu(s);
    if (!InterruptibleSleep(s, 2500)) return false;
    s->stage = 40;

    /* 4. 读取并校验 Chip ID == 0x8601 (最多 5 次 x 100ms) */
    uint16_t id = 0;
    for (int tries = 0; tries < 5; ++tries) {
        if (s->i2c.Read16(kRegChipId, &id) == 0 && id == kChipIdExpect) break;
        if (!InterruptibleSleep(s, 100)) return false;
    }
    s->chipId = id;
    if (id != kChipIdExpect) {
        s->stage = 0xE040;
        PowerOffMcu(s);
        (void)HboostReq(s, 0);
        WriteDiagReg(s, true);
        return false;
    }
    s->stage = 50;

    /* 5. 读取固件版本并写入原厂保护阈值 */
    uint16_t ver = 0;
    if (s->i2c.Read16(kRegFwVer, &ver) != 0 ||
        s->i2c.Write16(kRegOcpTh, kOcpThresh) != 0 ||
        s->i2c.Write16(kRegLvpTh, kLvpThresh) != 0 ||
        s->i2c.Write16(kRegOvpTh, kOvpThresh) != 0 ||
        s->i2c.Write16(kRegFodTh, kFodThresh) != 0) {
        s->stage = 0xE050;
        PowerOffMcu(s);
        (void)HboostReq(s, 0);
        WriteDiagReg(s, true);
        return false;
    }
    s->fwVer = ver;
    s->stage = 60;

    /* 6. 原厂收尾顺序：scan=1 -> off_state=1 -> 武装轮询 -> off_state=0 -> sleep=0 -> hw_reset */
    s->pinScan.Set(true);
    s->pinOffState.Set(true);
    s->prevIntLow = !s->pinInt.ReadHigh();
    s->pinOffState.Set(false);
    s->pinSleep.Set(false);
    HwResetMcu(s);

    s->ready = true;
    s->stage = 100;
    s->initRetries = 0;
    WriteDiagReg(s, true);
    return true;
}

static void RunQCali(PenChgState *s) {
    if (!s->ready) return;
    s->pinSleep.Set(true);
    if (!InterruptibleSleep(s, 2500)) { s->pinSleep.Set(false); return; }
    (void)s->i2c.Write16(kRegIrqClear, 0xFFFFu);
    if (s->i2c.WriteReg16Byte(kRegQCaliMode, 0xAAu) == 0) {
        s->pinScan.Set(true);
        uint8_t ctrl = 0;
        (void)s->i2c.ReadReg16(kRegCtrl, &ctrl, 1);
        (void)s->i2c.WriteReg16Byte(kRegCtrl, (uint8_t)(ctrl | 0x40u));
        for (int i = 0; i < 200; ++i) {
            if (!InterruptibleSleep(s, 25)) break;
            uint16_t flag = 0;
            if (s->i2c.Read16(kRegIrqStatus, &flag) == 0 && (flag & kIrqQCali)) break;
        }
        (void)s->i2c.WriteReg16Byte(kRegQCaliMode, 0xFFu);
    }
    s->pinSleep.Set(false);
}

static void PenChgThreadMain(PVOID ctx) {
    PenChgState *s = (PenChgState *)ctx;
    s->stage = 1;
    if (!s->i2c.Map() ||
        !s->pinInt.Open(kGpioInt) || !s->pinSleep.Open(kGpioSleep) ||
        !s->pinScan.Open(kGpioScan) || !s->pinOffState.Open(kGpioOffState) ||
        !s->pinSwEn.Open(kGpioSwEn)) {
        s->stage = 0xE001;
        WriteDiagReg(s, true);
        PsTerminateSystemThread(STATUS_SUCCESS);
        return;
    }

    s->pinInt.ConfigInput(kCtlPullUp);
    s->pinSleep.ConfigOutput(false);
    s->pinScan.ConfigOutput(false);
    s->pinOffState.ConfigOutput(false);
    s->pinSwEn.ConfigOutput(false);
    s->i2c.Take();
    s->stage = 5;
    WriteDiagReg(s, true);

    bool wasSuspended = false;
    while (!InterlockedCompareExchange(&s->stopping, 0, 0)) {
        if (InterlockedCompareExchange(&s->suspending, 0, 0)) {
            if (!wasSuspended) {
                wasSuspended = true;
                s->ready = false;
                s->present = false;
                s->penSoc = -1;
                s->penAddr = 0;
                PowerOffMcu(s);
                if (s->hboostActive) (void)HboostReq(s, 0);
                WriteDiagReg(s, true);
            }
            LARGE_INTEGER d; d.QuadPart = -1000000LL;
            KeWaitForSingleObject(&s->wakeEvent, Executive, KernelMode, FALSE, &d);
            continue;
        }
        if (wasSuspended) {
            wasSuspended = false;
            s->initRetries = 0;
            s->nextRetryMs = 0;
        }

        if (!s->ready) {
            if (!InterlockedCompareExchange(&s->channelUp, 0, 0)) {
                InterruptibleSleep(s, 250);
                continue;
            }
            uint64_t now = UptimeMs();
            if (s->nextRetryMs && now < s->nextRetryMs) {
                InterruptibleSleep(s, 250);
                continue;
            }
            if (!InitSequence(s)) {
                if (s->initRetries < 3) {
                    s->initRetries++;
                    s->nextRetryMs = UptimeMs() + 15000ULL;
                } else {
                    s->nextRetryMs = UptimeMs() + 120000ULL; /* 之后低频保底重试 */
                }
            }
            continue;
        }

        /* 处理用户态控制命令 */
        LONG cmd = InterlockedExchange(&s->pendingCmd, 0);
        if (cmd == 1) {
            s->pinScan.Set(true); RawSleepMs(50); s->pinScan.Set(false);
        } else if (cmd == 2) {
            /* FSK 唤醒广播包 {0x1f, 0xac} 唤醒笔端 BLE 广播 */
            if (s->i2c.WriteReg16Byte(0x4Bu, 0x1Fu) == 0 && s->i2c.WriteReg16Byte(0x4Cu, 0xACu) == 0) {
                uint8_t ctrl = 0;
                (void)s->i2c.ReadReg16(kRegCtrl, &ctrl, 1);
                (void)s->i2c.WriteReg16Byte(kRegCtrl, (uint8_t)(ctrl | 0x10u));
            }
        } else if (cmd == 3) {
            RunQCali(s);
        } else if (cmd == 4) {
            s->ready = false;
            PowerOffMcu(s);
            if (s->hboostActive) (void)HboostReq(s, 0);
            s->initRetries = 0;
            s->nextRetryMs = 0;
            continue;
        }

        /* 监听 INT (GPIO 172) 下降沿 / 低电平 */
        bool intLow = !s->pinInt.ReadHigh();
        if (intLow) {
            ServiceCpsIrq(s);
        }
        s->prevIntLow = intLow;

        /* 笔吸附期间定期采样 TX 电压电流用于诊断 */
        if (s->present && (UptimeMs() - s->lastDiagMs >= 2000ULL)) {
            (void)s->i2c.Read16(kRegTxVolt, &s->txVolt);
            (void)s->i2c.Read16(kRegTxCurr, &s->txCurr);
            WriteDiagReg(s, true);
        } else {
            WriteDiagReg(s, false);
        }

        LARGE_INTEGER d;
        d.QuadPart = -250000LL; /* 25ms */
        KeWaitForSingleObject(&s->wakeEvent, Executive, KernelMode, FALSE, &d);
    }

    s->ready = false;
    PowerOffMcu(s);
    if (s->hboostActive) (void)HboostReq(s, 0);
    s->i2c.Close();
    s->pinInt.Close(true);
    s->pinSleep.Close(true);
    s->pinScan.Close(true);
    s->pinOffState.Close(true);
    s->pinSwEn.Close(true);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

}  // namespace

extern "C" {

VOID ErhaiPenChgStart(VOID) {
    if (gPen) return;
    gPen = (PenChgState *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(PenChgState), 'cPnE');
    if (!gPen) return;
    RtlZeroMemory(gPen, sizeof(PenChgState));
    new (gPen) PenChgState();
    KeInitializeSpinLock(&gPen->lock);
    KeInitializeEvent(&gPen->wakeEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&gPen->hboostEvent, NotificationEvent, FALSE);

    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    (void)PsCreateSystemThread(&gPen->threadHandle, THREAD_ALL_ACCESS, &oa, nullptr, nullptr, PenChgThreadMain, gPen);
}

VOID ErhaiPenChgStop(VOID) {
    if (!gPen) return;
    InterlockedExchange(&gPen->stopping, 1);
    KeSetEvent(&gPen->wakeEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&gPen->hboostEvent, IO_NO_INCREMENT, FALSE);
    if (gPen->threadHandle) {
        PVOID obj = nullptr;
        if (NT_SUCCESS(ObReferenceObjectByHandle(gPen->threadHandle, SYNCHRONIZE, *PsThreadType, KernelMode, &obj, nullptr))) {
            LARGE_INTEGER timeout;
            timeout.QuadPart = -30000000LL; /* 3s 安全上限绝不阻塞关机 */
            KeWaitForSingleObject(obj, Executive, KernelMode, FALSE, &timeout);
            ObDereferenceObject(obj);
        }
        ZwClose(gPen->threadHandle);
        gPen->threadHandle = nullptr;
    }
    ExFreePoolWithTag(gPen, 'cPnE');
    gPen = nullptr;
}

VOID ErhaiPenChgOnLinkReset(BOOLEAN ChannelUp) {
    if (!gPen) return;
    InterlockedExchange(&gPen->channelUp, ChannelUp ? 1 : 0);
    if (ChannelUp) KeSetEvent(&gPen->wakeEvent, IO_NO_INCREMENT, FALSE);
}

VOID ErhaiPenChgOnGlinkRx(const UCHAR *Data, ULONG Len) {
    if (!gPen || !Data || Len < 16) return;
    if (Le32(Data + 0) != kHboostOwner || Le32(Data + 8) != kHboostOpcode) return;
    KIRQL irql;
    KeAcquireSpinLock(&gPen->lock, &irql);
    gPen->hboostRet = Le32(Data + 12);
    gPen->hboostAcked = true;
    KeReleaseSpinLock(&gPen->lock, irql);
    KeSetEvent(&gPen->hboostEvent, IO_NO_INCREMENT, FALSE);
}

ULONG ErhaiPenChgPopTx(UCHAR *OutBuf, ULONG MaxLen) {
    if (!gPen || !OutBuf || MaxLen < 16) return 0;
    KIRQL irql;
    ULONG n = 0;
    KeAcquireSpinLock(&gPen->lock, &irql);
    if (gPen->txLen && gPen->txLen <= MaxLen) {
        RtlCopyMemory(OutBuf, gPen->txBuf, gPen->txLen);
        n = gPen->txLen;
        gPen->txLen = 0;
    }
    KeReleaseSpinLock(&gPen->lock, irql);
    return n;
}

BOOLEAN ErhaiPenChgNeedFastPoll(VOID) {
    if (!gPen) return FALSE;
    return (gPen->txLen != 0) ? TRUE : FALSE;
}

VOID ErhaiPenChgOnSystemPower(BOOLEAN Suspending) {
    if (!gPen) return;
    InterlockedExchange(&gPen->suspending, Suspending ? 1 : 0);
    KeSetEvent(&gPen->wakeEvent, IO_NO_INCREMENT, FALSE);
    if (Suspending) KeSetEvent(&gPen->hboostEvent, IO_NO_INCREMENT, FALSE);
}

NTSTATUS ErhaiPenChgGetStatus(ERHAI_PENCHG_STATUS *Out) {
    if (!Out) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Out, sizeof(*Out));
    if (!gPen) return STATUS_DEVICE_NOT_READY;
    Out->Ready       = gPen->ready ? 1u : 0u;
    Out->Present     = gPen->present ? 1u : 0u;
    Out->ChipId      = gPen->chipId;
    Out->FwVer       = gPen->fwVer;
    Out->PenSoc      = gPen->penSoc;
    Out->PenAddr     = gPen->penAddr;
    Out->TxVoltageMv = gPen->txVolt;
    Out->TxCurrentMa = gPen->txCurr;
    Out->HboostCode  = gPen->hboostCode;
    Out->HboostRet   = gPen->hboostRet;
    Out->I2cErrors   = gPen->i2c.errors;
    Out->IrqCount    = gPen->irqCount;
    Out->Stage       = gPen->stage;
    Out->ChgStatus   = gPen->chgStatus;
    return STATUS_SUCCESS;
}

NTSTATUS ErhaiPenChgCommand(ULONG Command) {
    if (!gPen) return STATUS_DEVICE_NOT_READY;
    if (Command < 1u || Command > 4u) return STATUS_INVALID_PARAMETER;
    InterlockedExchange(&gPen->pendingCmd, (LONG)Command);
    KeSetEvent(&gPen->wakeEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

}  // extern "C"
