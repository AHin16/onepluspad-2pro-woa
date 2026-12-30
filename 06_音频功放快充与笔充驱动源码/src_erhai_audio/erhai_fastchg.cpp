/* 一加 Pad 2 Pro (erhai) 原生安全快充引擎
 * 集成：
 *  1) ADSP PMIC GLINK (BatteryBattmgr + UCSI/ERHAI_READ_PDOS + ChargeModel)
 *  2) 双 SouthChip SC8547A 电荷泵 + VOOCPHY v5 / PPS 会话引擎 (PumpSession + TimedI2c)
 *  3) WCD9395 USB-SS Type-C D+/D- 切换开关 (I2C 0x0E on GPIO 44/45)
 *  4) PMK8550 SPMI VADC 真实连接器热敏电阻测温 (battery-connector 0x74c / usb-connector 0x747)
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>

#include "erhai_fastchg.h"
#include "erhai_penchg.h"
#include "erhai_torch.h"
extern "C" BOOLEAN SiaUsbHostPortLive(VOID);
#include "ar/BatteryBattmgr.h"
#include "ar/BatteryText.h"
#include "power/BatteryWire.h"
#include "power/ChargeContract.h"
#include "power/UsbcPan.h"
#include "power/ChargeModel.h"
#include "power/PumpSession.h"
#include "power/TimedI2c.h"
#include "power/PmicAdc.h"
#include "power/UsbssSwitch.h"

/* 内核无标准 <new>，仅提供 placement new */
inline void *operator new(size_t, void *p) noexcept { return p; }

namespace {

using namespace erhaipower;
using namespace erhaipump;
using namespace pianothermal;

/* ---- 板级硬件常量 (来源: erhai_live.dtb / board.toml) ---- */
constexpr uint64_t kTlmmBase = 0x0f100000ULL;
constexpr uint8_t  kPumpAddress = 0x6f;
constexpr unsigned kPumpPins[2][2] = { {206, 207}, {68, 69} };
constexpr unsigned kIrqGpio = 163;
constexpr unsigned kUsbssPins[2] = { 44, 45 };
constexpr uint8_t  kUsbssAddress = 0x0e;
constexpr Session::Config kSessionConfig = { 4850000u, 4500000u };

constexpr uint32_t kFixedPdMv = 9000u;
constexpr uint32_t kMaxInputUa = 3000000u;
constexpr uint32_t kPumpSourceUa = 2000000u;
constexpr uint8_t  kUcsiConnector = 1u;
constexpr uint64_t kPumpPeriodMs = 250u;

/* 一加 Pad 2 Pro 原厂 OTG 5V 升压常量 (来自 oplus-chg-erhai-common.dtsi / qcom_battmgr.c) */
constexpr uint32_t kOtgBoostCurrMa = 1250u;
constexpr uint32_t kNotifOplusOtgEnable = 0x50u;
constexpr uint32_t kNotifOplusOtgDisable = 0x51u;

/* 连接器 NTC 通道 (0=battery-connector, 1=usb-connector) */
constexpr adc::ChannelDesc kConnectorCh[2] = {
    { "battery-connector", "batt_con_therm_adc", "batt-con", 0x74c, adc::Gen::gen4, 340, 200, adc::Role::connector },
    { "usb-connector",     "usb_con_therm_adc",  "usb-con",  0x747, adc::Gen::gen4, 340, 200, adc::Role::connector2 },
};

/* TLMM 寄存器位定义 */
constexpr uint32_t kCtlPullUp = 3u;
constexpr uint32_t kCtlFunction = 0xfu << 2;
constexpr uint32_t kCtlConfig = 0x3ffu;
constexpr uint32_t kCtlOutputEnable = 1u << 9;
constexpr uint32_t kCtlEgpioPresent = 1u << 11;
constexpr uint32_t kCtlEgpioEnable = 1u << 12;

constexpr uint32_t kCfgEnable = 1u << 0;
constexpr uint32_t kCfgPolarity = 1u << 1;
constexpr uint32_t kCfgDetectShift = 2u;
constexpr uint32_t kCfgDetectMask = 3u << 2;
constexpr uint32_t kCfgRawStatus = 1u << 4;
constexpr uint32_t kCfgWakeupEnable = 1u << 7;
constexpr uint32_t kCfgTargetShift = 8u;
constexpr uint32_t kCfgTargetMask = 7u << 8;
constexpr uint32_t kTargetKpss = 3u;
constexpr uint32_t kCfgOwned = kCfgEnable | kCfgPolarity | kCfgDetectMask |
                               kCfgRawStatus | kCfgWakeupEnable | kCfgTargetMask;

/* WCD939x USB-SS 开关常量 */
constexpr uint8_t kSwitchDpAux = 0x60;
constexpr uint8_t kSwitchDeviceEnable = 0x80;
constexpr uint8_t kSwitchDpdmOn = 0x98;
constexpr uint8_t kSelectPump = 0x28;
constexpr uint8_t kSelectSoc = 0x14;
constexpr uint8_t kUsbSsUsbMode = 0x0d;
constexpr uint8_t kRxDataDone = 0x02;

constexpr uint32_t kStretchNs = 1000000u;

/* ---- 单调时钟与硬件计数器 ---- */
inline uint64_t UptimeMs() {
    return (uint64_t)KeQueryInterruptTime() / 10000ULL;
}
inline uint64_t UptimeUs() {
    return (uint64_t)KeQueryInterruptTime() / 10ULL;
}
inline uint64_t ReadCntvct() {
    return __builtin_arm_rsr64("cntvct_el0");
}
inline uint64_t ReadCntfrq() {
    uint64_t f = __builtin_arm_rsr64("cntfrq_el0");
    return f ? f : 19200000ULL;
}
inline uint64_t NsToTicks(uint32_t ns, uint64_t freq) {
    return ((uint64_t)ns * freq + 999999999ULL) / 1000000000ULL;
}
inline I2cTiming MakeI2cTiming(const uint32_t (&ns)[8], uint64_t freq) {
    uint64_t t[8];
    for (unsigned i = 0; i < 8; ++i) t[i] = NsToTicks(ns[i], freq) + 2;
    return { t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7], NsToTicks(kStretchNs, freq) };
}

/* ---- TLMM GPIO 与软 I2C 总线 ---- */
struct TlmmPin {
    volatile uint32_t *regs = nullptr;
    unsigned number = 0;
    uint32_t origCtl = 0, origIo = 0, origIntrCfg = 0;

    bool Open(unsigned n) {
        if (regs) return true;
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)(kTlmmBase + (uint64_t)n * 0x1000ULL);
        regs = (volatile uint32_t *)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        if (!regs) return false;
        number = n;
        return true;
    }
    void Snapshot() {
        origCtl = regs[0];
        origIo = regs[1];
        origIntrCfg = regs[2];
    }
    bool IsIsland() const {
        return (origCtl & kCtlEgpioPresent) && !(origCtl & kCtlEgpioEnable);
    }
    bool ReadHigh() const {
        return (regs[1] & 1u) != 0;
    }
    void WriteReg(unsigned idx, uint32_t val) {
        regs[idx] = val;
        __builtin_arm_dsb(0xf);
    }
    void Close() {
        if (regs) {
            MmUnmapIoSpace((PVOID)regs, PAGE_SIZE);
            regs = nullptr;
        }
    }
};

inline uint32_t ReleasedCtl(uint32_t ctl) {
    ctl = (ctl & ~(kCtlFunction | kCtlOutputEnable | 3u)) | kCtlPullUp;
    return (ctl & kCtlEgpioPresent) ? (ctl | kCtlEgpioEnable) : ctl;
}

struct SwI2cBus {
    TlmmPin sda, scl;
    TimedI2c io;
    uint32_t sdaFree = 0, sclFree = 0;
    bool taken = false;
    unsigned idle = 0;
    uint32_t errors = 0;
    int last = 0;

    bool Map(const unsigned pins[2]) {
        return sda.Open(pins[0]) && scl.Open(pins[1]);
    }
    void Take(const I2cTiming &t) {
        sda.Snapshot();
        scl.Snapshot();
        sdaFree = ReleasedCtl(sda.origCtl);
        sclFree = ReleasedCtl(scl.origCtl);
        sda.WriteReg(0, sdaFree);
        sda.WriteReg(1, 0);
        scl.WriteReg(0, sclFree);
        scl.WriteReg(1, 0);
        taken = true;
        io.configure({ this,
            [](void *ctx, bool rel) {
                auto *b = (SwI2cBus *)ctx;
                b->sda.WriteReg(0, rel ? b->sdaFree : (b->sdaFree | kCtlOutputEnable));
            },
            [](void *ctx, bool rel) {
                auto *b = (SwI2cBus *)ctx;
                b->scl.WriteReg(0, rel ? b->sclFree : (b->sclFree | kCtlOutputEnable));
            },
            [](void *ctx) { return ((SwI2cBus *)ctx)->sda.ReadHigh(); },
            [](void *ctx) { return ((SwI2cBus *)ctx)->scl.ReadHigh(); },
            [](void *) { return ReadCntvct(); }
        }, t);
        KeStallExecutionProcessor(10);
        idle = (sda.ReadHigh() ? 1u : 0u) | (scl.ReadHigh() ? 2u : 0u);
    }
    void Give() {
        if (!taken) return;
        sda.WriteReg(0, sdaFree);
        sda.WriteReg(1, sda.origIo & 2u);
        sda.WriteReg(0, sda.origCtl);
        scl.WriteReg(0, sclFree);
        scl.WriteReg(1, scl.origIo & 2u);
        scl.WriteReg(0, scl.origCtl);
        taken = false;
    }
    void Close() {
        Give();
        sda.Close();
        scl.Close();
    }
    int Count(int r) {
        last = r;
        if (r) ++errors;
        return r;
    }
    int Read(uint8_t addr, uint8_t reg, uint8_t *data, unsigned n) {
        KIRQL oldIrql;
        KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
        int r = io.writeRead(addr, &reg, 1, data, n);
        KeLowerIrql(oldIrql);
        return Count(r);
    }
    int Write(uint8_t addr, const uint8_t *bytes, unsigned n) {
        KIRQL oldIrql;
        KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
        int r = io.write(addr, bytes, n);
        KeLowerIrql(oldIrql);
        return Count(r);
    }
    /* 已处于 DISPATCH_LEVEL 时（帧中断处理中）直接执行 */
    int ReadAtDispatch(uint8_t addr, uint8_t reg, uint8_t *data, unsigned n) {
        return Count(io.writeRead(addr, &reg, 1, data, n));
    }
    int WriteAtDispatch(uint8_t addr, const uint8_t *bytes, unsigned n) {
        return Count(io.write(addr, bytes, n));
    }
};

/* ---- PMK8550 SPMI VADC 连接器测温 ---- */
struct ConnectorAdc {
    volatile uint8_t *core = nullptr;
    volatile uint8_t *cnfg = nullptr;
    volatile uint8_t *obsv = nullptr;
    volatile uint8_t *chnl = nullptr;
    adc::Adc dev;
    bool ready = false;
    adc::Err initErr = adc::Err::none;
    int32_t lastMc[2] = { 0, 0 };
    int lastRes[2] = { kENODATA, kENODATA };

    static uint32_t Rd(void *ctx, adc::Win w, uint32_t off) {
        auto *self = (ConnectorAdc *)ctx;
        volatile uint8_t *base = (w == adc::Win::core) ? self->core :
                                 (w == adc::Win::cnfg) ? self->cnfg :
                                 (w == adc::Win::obsv) ? self->obsv : self->chnl;
        if (!base) return 0;
        return READ_REGISTER_ULONG((volatile ULONG *)(base + off));
    }
    static void Wr(void *ctx, adc::Win w, uint32_t off, uint32_t val) {
        auto *self = (ConnectorAdc *)ctx;
        volatile uint8_t *base = (w == adc::Win::core) ? self->core :
                                 (w == adc::Win::cnfg) ? self->cnfg :
                                 (w == adc::Win::obsv) ? self->obsv : self->chnl;
        if (!base) return;
        WRITE_REGISTER_ULONG((volatile ULONG *)(base + off), val);
    }
    static void DelayUs(void *, uint32_t us) {
        if (us <= 50 || KeGetCurrentIrql() >= DISPATCH_LEVEL) {
            KeStallExecutionProcessor(us);
        } else if (us < 1000) {
            KeStallExecutionProcessor(us);
        } else {
            LARGE_INTEGER iv;
            iv.QuadPart = -(LONGLONG)us * 10LL;
            KeDelayExecutionThread(KernelMode, FALSE, &iv);
        }
    }
    static uint64_t NowUs(void *) { return UptimeUs(); }

    void Init() {
        PHYSICAL_ADDRESS pa;
        pa.QuadPart = (LONGLONG)adc::kSpmiCore;
        core = (volatile uint8_t *)MmMapIoSpaceEx(pa, adc::kCoreBytes, PAGE_READWRITE | PAGE_NOCACHE);
        pa.QuadPart = (LONGLONG)adc::kSpmiCnfg;
        cnfg = (volatile uint8_t *)MmMapIoSpaceEx(pa, adc::kCnfgBytes, PAGE_READWRITE | PAGE_NOCACHE);
        pa.QuadPart = (LONGLONG)adc::kSpmiObsv;
        obsv = (volatile uint8_t *)MmMapIoSpaceEx(pa, adc::kObsvBytes, PAGE_READWRITE | PAGE_NOCACHE);
        if (!core || !cnfg || !obsv) {
            initErr = adc::Err::notArbiterV7;
            return;
        }
        adc::Io io = { this, Rd, Wr, DelayUs, NowUs };
        initErr = dev.find(io);
        if (initErr != adc::Err::none || dev.where.apid < 0) return;

        pa.QuadPart = (LONGLONG)(adc::kSpmiChnls + (uint64_t)adc::kChnlStride * (uint64_t)dev.where.apid);
        chnl = (volatile uint8_t *)MmMapIoSpaceEx(pa, adc::kChnlBytes, PAGE_READWRITE | PAGE_NOCACHE);
        if (!chnl) {
            initErr = adc::Err::noApid;
            return;
        }
        dev.enableWrites();
        ready = true;
    }

    static bool IsTransientAdcErr(adc::Err e) {
        return e == adc::Err::spmiFailed ||
               e == adc::Err::spmiTimeout ||
               e == adc::Err::handshake ||
               e == adc::Err::eocStuck ||
               e == adc::Err::faultStuck ||
               e == adc::Err::configMismatch;
    }

    int ReadTemp(unsigned which, int *mc) {
        which &= 1u;
        if (!ready) {
            lastRes[which] = kENODATA;
            return kENODATA;
        }
        /* 若上次因 PMIC SDAM/PBS 偶发并发冲突触发瞬态停机，允许下次采样自动恢复，避免整次开机永久锁死快充 */
        if (IsTransientAdcErr(dev.stopped)) {
            dev.stopped = adc::Err::none;
        }
        adc::Reading r;
        adc::Err e = dev.convert(kConnectorCh[which], r);
        for (int attempt = 0; attempt < 3 && e != adc::Err::none; ++attempt) {
            if (!adc::isGlobal(e) || IsTransientAdcErr(e)) {
                if (IsTransientAdcErr(e)) dev.stopped = adc::Err::none;
                DelayUs(this, 2000u << attempt); /* 2ms, 4ms, 8ms 退避错开 ADSP/PBS 共享总线窗口 */
                e = dev.convert(kConnectorCh[which], r);
            } else {
                break;
            }
        }
        if (e != adc::Err::none) {
            if (IsTransientAdcErr(e)) dev.stopped = adc::Err::none;
            lastRes[which] = -((int)e);
            return kEIO;
        }
        if (r.milliC < adc::kMinMilliC || r.milliC > adc::kMaxMilliC) {
            lastRes[which] = kERANGE;
            return kERANGE;
        }
        lastMc[which] = r.milliC;
        lastRes[which] = 0;
        *mc = r.milliC;
        return 0;
    }

    void Cleanup() {
        ready = false;
        if (chnl) { MmUnmapIoSpace((PVOID)chnl, adc::kChnlBytes); chnl = nullptr; }
        if (obsv) { MmUnmapIoSpace((PVOID)obsv, adc::kObsvBytes); obsv = nullptr; }
        if (cnfg) { MmUnmapIoSpace((PVOID)cnfg, adc::kCnfgBytes); cnfg = nullptr; }
        if (core) { MmUnmapIoSpace((PVOID)core, adc::kCoreBytes); core = nullptr; }
    }
};

/* ---- 共享状态与环形 TX 队列 ---- */
constexpr unsigned kTxSlots = 16;
struct TxPacket {
    uint32_t len;
    uint8_t  data[PIANO_CONTRACT_REQUEST_MAX];
};

struct PumpFeedWin {
    PumpWant want;
    bool gaugeKnown;
    int32_t soc, temp, mv, ma;
    uint32_t gaugeAgeMs;
    int32_t fastChgType, realType;
    bool isolateDcp;
};

struct FastChgState {
    BOOLEAN started;
    BOOLEAN stopping;
    volatile LONG systemSuspending;
    KSPIN_LOCK lock;
    KSPIN_LOCK usbssLock;
    KEVENT pumpWakeEvent;
    HANDLE pumpThreadHandle;
    KEVENT adcWakeEvent;
    HANDLE adcThreadHandle;

    /* GLINK TX 队列 (PowerEngine 生产 -> SiaUsbPoll 消费) */
    TxPacket txQ[kTxSlots];
    uint32_t txHead, txCount;

    /* PowerEngine (仅在 SiaWorker 线程访问) */
    bool channelUp;
    bool subscribe, awaitingSub, readingPdos, attemptedPdos;
    bool cyclesKnown, authKnown, usbDecided;
    int32_t cycles, auth, hmac;
    uint32_t completed, decided, decideAfter, setDone, relinks;
    uint64_t deadline, refresh, slowRefresh, contractRefresh, relinkAt, relinkMs;
    uint64_t readAt[PbmFields];
    uint64_t lastDiagWriteMs;
    PbmState battery;
    PianoChargeContract contract;
    UsbcPanState port;
    ChargeModel model;

    /* OTG 5V 对外供电状态现已完全收口进 ChargeModel (otgBoostMa/otgRequest/otgReady/otgVbus) */
    uint32_t otgNotifOn, otgNotifOff;
    uint32_t chargeLimitPct;
    uint64_t lastLimitCheckMs;

    /* USBC_PAN (0x800c) 最近一次 Type-C Alt Mode 通知快照 */
    bool panSeen;
    uint8_t panPort, panOrient, panMux, panPin, panHpd, panIrq;
    uint16_t panSvid;
    bool dpHpdLatched;
    uint32_t dpPlugs, dpIrqs;
    uint8_t dpAuxRouted;
    uint64_t pdConnSinceMs;
    uint64_t dcpConnSinceMs;
    bool sharedDockActive;
    bool lastNotifiedUsbOnline;
    PCALLBACK_OBJECT powerStateCb;
    PCALLBACK_OBJECT usbcDpCb;

    /* PowerEngine <-> PumpEngine 共享桥 (lock 保护) */
    PumpStatus sharedStatus;
    bool sharedRecheck;
    PumpFeedWin sharedFeed;
    uint64_t sharedGaugeAt;
    int32_t sharedPumpVbusMv, sharedPumpVbatMv, sharedPumpIbus[2];
    uint32_t sharedPumpWatts;
    uint32_t sharedFrames, sharedRxErr, sharedTxErr, sharedMissed, sharedRehandshakes, sharedExits;
    int32_t sharedModelVer;
    uint32_t sharedReqCode, sharedTargetCode, sharedCurveIdx, sharedAskCurr;
    int32_t sharedAdapterVbat;
    int32_t sharedPpsRearmDiff, sharedPpsRearmIbus;
    uint32_t sharedPpsRearmMv;
    bool sharedSwAck, sharedIrqOk, sharedPumpReady, sharedPpsReady, sharedDpdmIsolated;
    uint8_t sharedSwEn, sharedSwSel;
    uint8_t sharedWantAux;
    bool sharedAuxRepublish;
    uint32_t sharedSwHealCount;
    uint32_t sharedI2cErr[3];
    int32_t sharedConnMc[2], sharedConnRes[2];
    uint64_t sharedConnAtMs[2];
    bool sharedAdcDone, sharedUsbOnline;
    int32_t sharedAdcInitErr, sharedAdcApid;
    char sharedLastExit[48];
    char sharedLastRetry[48];

    /* PumpEngine 独占成员 (仅在 PumpThread 访问) */
    SwI2cBus pumps[2];
    SwI2cBus usbss;
    TlmmPin irqPin;
    ConnectorAdc adc;
    alignas(Session) uint8_t sessionStorage[sizeof(Session)];
    Session *pumpSession;
    bool pumpUsable, pumpReady, irqAttached, switchPresent;
    bool inFrameDispatch;
    uint32_t pumpAttachment;
    uint64_t rngState;
    int32_t localIbus[2], localVbusMv, localVbatMv;
    uint32_t localFrames;
    uint64_t lastFrameTickMs;
    PumpStatus localStatus;
};

static FastChgState *g = nullptr;

inline int ScaledAdc(const sc8547a::Adc &a, const uint8_t d[2]) {
    return (int)(((uint32_t)(d[0] & a.highMask) << 8 | d[1]) * a.num / a.den);
}

static bool EnqueueTx(const uint8_t *data, uint32_t len) {
    if (!g || !data || !len || len > PIANO_CONTRACT_REQUEST_MAX) return false;
    KIRQL irql;
    KeAcquireSpinLock(&g->lock, &irql);
    bool ok = false;
    if (g->txCount < kTxSlots) {
        TxPacket &slot = g->txQ[(g->txHead + g->txCount) % kTxSlots];
        slot.len = len;
        RtlCopyMemory(slot.data, data, len);
        ++g->txCount;
        ok = true;
    }
    KeReleaseSpinLock(&g->lock, irql);
    return ok;
}

/* ---- WCD9395 USB-SS 访问与 D+/D- & DP SBU 线程安全切换 ---- */
static int SwitchPageLocked(FastChgState *s, uint16_t reg) {
    uint8_t page = 0;
    int ret = s->usbss.ReadAtDispatch(kUsbssAddress, usbss::kPageSelect, &page, 1);
    if (!ret && page != (uint8_t)(reg >> 8)) {
        const uint8_t tx[2] = { usbss::kPageSelect, (uint8_t)(reg >> 8) };
        ret = s->usbss.WriteAtDispatch(kUsbssAddress, tx, 2);
    }
    return ret;
}
static int SwitchReadLocked(FastChgState *s, uint16_t reg, uint8_t *val) {
    int ret = SwitchPageLocked(s, reg);
    return ret ? ret : s->usbss.ReadAtDispatch(kUsbssAddress, (uint8_t)reg, val, 1);
}
static int SwitchWriteLocked(FastChgState *s, uint16_t reg, uint8_t val) {
    int ret = SwitchPageLocked(s, reg);
    const uint8_t tx[2] = { (uint8_t)reg, val };
    return ret ? ret : s->usbss.WriteAtDispatch(kUsbssAddress, tx, 2);
}
static int SwitchRead(FastChgState *s, uint16_t reg, uint8_t *val) {
    KIRQL irql;
    KeAcquireSpinLock(&s->usbssLock, &irql);
    int ret = SwitchReadLocked(s, reg, val);
    KeReleaseSpinLock(&s->usbssLock, irql);
    return ret;
}
static usbss::UsbssIo MakeUsbssIo(FastChgState *s) {
    return {
        s,
        [](void *ctx, uint16_t reg, uint8_t *val) { return SwitchReadLocked((FastChgState *)ctx, reg, val); },
        [](void *ctx, uint16_t reg, uint8_t val) { return SwitchWriteLocked((FastChgState *)ctx, reg, val); },
        [](void *, uint32_t us) { KeStallExecutionProcessor(us); }
    };
}
static int RouteDpdm(FastChgState *s, bool toPump) {
    if (!s->usbss.taken) return usbss::kErrNoDev;
    if (toPump) {
        KIRQL irql;
        bool dockActive = false;
        KeAcquireSpinLock(&s->lock, &irql);
        dockActive = s->sharedDockActive;
        KeReleaseSpinLock(&s->lock, irql);
        if (dockActive || SiaUsbHostPortLive()) return usbss::kErrBusy;
    }
    KIRQL uIrql;
    KeAcquireSpinLock(&s->usbssLock, &uIrql);
    int ret = usbss::routeDpdm(MakeUsbssIo(s), toPump);
    KeReleaseSpinLock(&s->usbssLock, uIrql);
    return ret;
}
static int RouteAux(FastChgState *s, uint8_t auxMode) {
    if (!s->usbss.taken) return usbss::kErrNoDev;
    KIRQL uIrql;
    KeAcquireSpinLock(&s->usbssLock, &uIrql);
    int ret = usbss::routeAux(MakeUsbssIo(s), auxMode);
    KeReleaseSpinLock(&s->usbssLock, uIrql);
    return ret;
}

typedef struct _ERHAI_USBC_DP_STATE {
    uint32_t Version;
    uint8_t  Lanes;       /* 0 / 2 / 4 */
    uint8_t  Orientation; /* 0 normal, 1 reverse */
    uint8_t  Hpd;         /* 0 / 1 */
    uint8_t  Mux;
    uint8_t  Pin;
    uint8_t  AuxRouted;   /* 0=off, 1=normal, 2=reverse */
    uint16_t Svid;
    uint32_t Plugs;
    uint32_t Irqs;
} ERHAI_USBC_DP_STATE;

static void PublishUsbcDpState(FastChgState *s) {
    uint8_t lanes = 0;
    if (s->panOrient <= 1u && s->panSvid == 0xFF01u) {
        if (s->panMux == 2u && (s->panPin == 3u || s->panPin == 5u)) lanes = 4u;
        else if (s->panMux == 3u && (s->panPin == 4u || s->panPin == 6u)) lanes = 2u;
    }
    uint8_t wantAux = lanes ? (s->panOrient ? usbss::kSelectSbuReverse : usbss::kSelectSbuNormal) : 0u;
    {
        KIRQL aIrql;
        KeAcquireSpinLock(&s->lock, &aIrql);
        s->sharedWantAux = wantAux;
        KeReleaseSpinLock(&s->lock, aIrql);
    }
    if (RouteAux(s, wantAux) == 0) {
        s->dpAuxRouted = lanes ? (s->panOrient ? 2u : 1u) : 0u;
    } else if (wantAux) {
        KeSetEvent(&s->pumpWakeEvent, IO_NO_INCREMENT, FALSE);
    }
    bool high = (s->panMux != 0u) && (s->panHpd != 0u);
    if (high && !s->dpHpdLatched) s->dpPlugs++;
    if (high && s->panIrq) s->dpIrqs++;
    s->dpHpdLatched = high;

    ERHAI_USBC_DP_STATE st = {};
    st.Version     = 1u;
    st.Lanes       = lanes;
    st.Orientation = lanes ? s->panOrient : 0u;
    st.Hpd         = (lanes && high) ? 1u : 0u;
    st.Mux         = s->panMux;
    st.Pin         = s->panPin;
    st.AuxRouted   = s->dpAuxRouted;
    st.Svid        = s->panSvid;
    st.Plugs       = s->dpPlugs;
    st.Irqs        = s->dpIrqs;

    if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
        UNICODE_STRING keyPath, valName;
        OBJECT_ATTRIBUTES oa;
        HANDLE hKey = nullptr;
        RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\sia9177\\UsbcDpStatus");
        InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
        if (NT_SUCCESS(ZwCreateKey(&hKey, KEY_WRITE, &oa, 0, nullptr, REG_OPTION_VOLATILE, nullptr))) {
            RtlInitUnicodeString(&valName, L"StateV1");
            ZwSetValueKey(hKey, &valName, 0, REG_BINARY, &st, sizeof(st));
            ZwClose(hKey);
        }
    }
    if (s->usbcDpCb) {
        ExNotifyCallback(s->usbcDpCb, &st, nullptr);
    }
}

static int IsolateDpdm(FastChgState *s) {
    if (!s->usbss.taken) return usbss::kErrNoDev;
    KIRQL irql;
    bool dockActive = false;
    KeAcquireSpinLock(&s->lock, &irql);
    dockActive = s->sharedDockActive;
    KeReleaseSpinLock(&s->lock, irql);
    if (dockActive || SiaUsbHostPortLive()) return usbss::kErrBusy;
    KIRQL uIrql;
    KeAcquireSpinLock(&s->usbssLock, &uIrql);
    int ret = usbss::isolateDpdm(MakeUsbssIo(s));
    KeReleaseSpinLock(&s->usbssLock, uIrql);
    return ret;
}

/* ---- PumpSession Hardware 回调 ---- */
static int HwRead8(void *ctx, unsigned chip, uint8_t reg, uint8_t *val) {
    auto *s = (FastChgState *)ctx;
    auto &b = s->pumps[chip & 1u];
    return s->inFrameDispatch ? b.ReadAtDispatch(kPumpAddress, reg, val, 1)
                              : b.Read(kPumpAddress, reg, val, 1);
}
static int HwWrite8(void *ctx, unsigned chip, uint8_t reg, uint8_t val) {
    auto *s = (FastChgState *)ctx;
    auto &b = s->pumps[chip & 1u];
    const uint8_t tx[2] = { reg, val };
    return s->inFrameDispatch ? b.WriteAtDispatch(kPumpAddress, tx, 2)
                              : b.Write(kPumpAddress, tx, 2);
}
static int HwRead16(void *ctx, unsigned chip, uint8_t reg, uint16_t *val) {
    auto *s = (FastChgState *)ctx;
    auto &b = s->pumps[chip & 1u];
    uint8_t d[2] = { 0, 0 };
    int ret = s->inFrameDispatch ? b.ReadAtDispatch(kPumpAddress, reg, d, 2)
                                 : b.Read(kPumpAddress, reg, d, 2);
    if (ret) return ret;
    *val = (uint16_t)(d[0] | ((uint16_t)d[1] << 8));
    if (reg == sc8547a::kIbus.reg) s->localIbus[chip & 1u] = ScaledAdc(sc8547a::kIbus, d);
    else if (chip == 0 && reg == sc8547a::kVbus.reg) s->localVbusMv = ScaledAdc(sc8547a::kVbus, d);
    else if (chip == 0 && reg == sc8547a::kVbat.reg) s->localVbatMv = ScaledAdc(sc8547a::kVbat, d);
    else if (chip == 0 && reg == sc8547a::kRxBuffer && (d[1] & kRxDataDone)) {
        ++s->localFrames;
        s->lastFrameTickMs = UptimeMs();
    }
    return 0;
}
static int HwWrite16(void *ctx, unsigned chip, uint8_t reg, uint16_t val) {
    auto *s = (FastChgState *)ctx;
    auto &b = s->pumps[chip & 1u];
    const uint8_t tx[3] = { reg, (uint8_t)val, (uint8_t)(val >> 8) };
    return s->inFrameDispatch ? b.WriteAtDispatch(kPumpAddress, tx, 3)
                              : b.Write(kPumpAddress, tx, 3);
}
static int HwRouteDpdm(void *ctx, bool pump) {
    auto *s = (FastChgState *)ctx;
    if (!pump) {
        KIRQL irql;
        bool iso = false;
        KeAcquireSpinLock(&s->lock, &irql);
        iso = s->sharedFeed.isolateDcp;
        KeReleaseSpinLock(&s->lock, irql);
        if (iso) {
            int r = IsolateDpdm(s);
            if (!r) {
                KeAcquireSpinLock(&s->lock, &irql);
                s->sharedDpdmIsolated = true;
                KeReleaseSpinLock(&s->lock, irql);
            }
            return r;
        }
    }
    int r = RouteDpdm(s, pump);
    if (!r) {
        KIRQL irql;
        KeAcquireSpinLock(&s->lock, &irql);
        s->sharedDpdmIsolated = false;
        KeReleaseSpinLock(&s->lock, irql);
    }
    return r;
}
static int HwConnectorTemp(void *ctx, unsigned which, int *mc) {
    auto *s = (FastChgState *)ctx;
    unsigned w = which & 1u;
    uint64_t now = UptimeMs();
    KIRQL irql;
    bool done = false;
    int32_t val = 0, res = kENODATA;
    uint64_t at = 0;
    KeAcquireSpinLock(&s->lock, &irql);
    done = s->sharedAdcDone;
    val = s->sharedConnMc[w];
    res = s->sharedConnRes[w];
    at = s->sharedConnAtMs[w];
    KeReleaseSpinLock(&s->lock, irql);
    if (!done) return kENODATA;
    /* 若本次偶发 ADC 读失败，但 15 秒内已有有效常温读数 (<70°C)，沿用有效读数防瞬态毛刺误中断快充 */
    if (res != 0) {
        if (at && now >= at && (now - at) <= 15000ULL && val > adc::kMinMilliC && val < 70000) {
            *mc = val;
            return 0;
        }
        return res < 0 ? res : kEIO;
    }
    if (!at || now < at || (now - at) > 15000ULL) return kENODATA;
    *mc = val;
    return 0;
}
static uint64_t HwNowMs(void *) {
    return UptimeMs();
}
static uint16_t HwRandom(void *ctx) {
    auto *s = (FastChgState *)ctx;
    uint64_t x = s->rngState ^ ReadCntvct();
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    s->rngState = x;
    return (uint16_t)((x * 0x2545F4914F6CDD1DULL) >> 48);
}

static void CopyStrSafe(char *dst, size_t dstLen, const char *src) {
    if (!dst || !dstLen) return;
    if (!src) { dst[0] = 0; return; }
    size_t i = 0;
    while (i + 1 < dstLen && src[i]) { dst[i] = src[i]; ++i; }
    dst[i] = 0;
}

static void PumpSyncShared(FastChgState *s, const PumpStatus &st, bool recheck, PumpFeedWin *outFeed) {
    KIRQL irql;
    uint64_t now = UptimeMs();
    KeAcquireSpinLock(&s->lock, &irql);
    if (recheck || st != s->sharedStatus) {
        s->sharedRecheck = true;
    }
    s->sharedStatus = st;
    s->sharedPumpReady = s->pumpReady;
    s->sharedPpsReady = st.ppsReady;
    s->sharedSwAck = s->switchPresent;
    s->sharedIrqOk = s->irqAttached;
    s->sharedPumpVbusMv = s->localVbusMv;
    s->sharedPumpVbatMv = s->localVbatMv;
    s->sharedPumpIbus[0] = s->localIbus[0];
    s->sharedPumpIbus[1] = s->localIbus[1];
    s->sharedFrames = s->localFrames;
    s->sharedI2cErr[0] = s->pumps[0].errors;
    s->sharedI2cErr[1] = s->pumps[1].errors;
    s->sharedI2cErr[2] = s->usbss.errors;
    if (s->pumpSession) {
        s->sharedRxErr = s->pumpSession->rxErrors;
        s->sharedTxErr = s->pumpSession->txErrors;
        s->sharedMissed = s->pumpSession->missedAsks;
        s->sharedRehandshakes = s->pumpSession->rehandshakes;
        s->sharedExits = s->pumpSession->exits;
        s->sharedModelVer = s->pumpSession->model();
        s->sharedReqCode = s->pumpSession->requestCode();
        s->sharedTargetCode = s->pumpSession->targetCode();
        s->sharedCurveIdx = s->pumpSession->curveIndex();
        s->sharedAskCurr = s->pumpSession->askCurrCount;
        s->sharedAdapterVbat = s->pumpSession->adapterVbat();
        s->sharedPpsRearmDiff = s->pumpSession->rearmDiffMv;
        s->sharedPpsRearmIbus = s->pumpSession->rearmIbusMa;
        s->sharedPpsRearmMv = s->pumpSession->rearmSetMv;
        s->sharedPumpWatts = st.delivering ? s->pumpSession->adapterWatts() : 0;
        CopyStrSafe(s->sharedLastExit, sizeof(s->sharedLastExit), s->pumpSession->lastExit);
        CopyStrSafe(s->sharedLastRetry, sizeof(s->sharedLastRetry), s->pumpSession->lastRetry);
    }
    if (outFeed) {
        *outFeed = s->sharedFeed;
        if (outFeed->gaugeKnown) {
            uint64_t age = (now >= s->sharedGaugeAt) ? (now - s->sharedGaugeAt) : 0;
            outFeed->gaugeAgeMs = age < UINT32_MAX ? (uint32_t)age : UINT32_MAX;
        } else {
            outFeed->gaugeAgeMs = UINT32_MAX;
        }
    }
    KeReleaseSpinLock(&s->lock, irql);
}

static bool IrqLatchedOrLow(const FastChgState *s) {
    if (!s->irqAttached || !s->irqPin.regs) return false;
    uint32_t st = s->irqPin.regs[3];
    if (st & 1u) return true;
    /* SC8547A INT 为开漏低电平有效，双保险防漏沿 */
    return (s->irqPin.regs[1] & 1u) == 0;
}

static void IrqClearLatch(FastChgState *s) {
    if (s->irqAttached && s->irqPin.regs) {
        s->irqPin.WriteReg(3, 0u);
    }
}

static VOID PumpPollTimerCb(PEX_TIMER Timer, PVOID Context) {
    UNREFERENCED_PARAMETER(Timer);
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
}

/* ---- 独立 PMK8550 SPMI VADC 测温线程（彻底解耦出电荷泵实时帧线程，避免 2~5ms 阻塞造成 txErr） ---- */
static VOID AdcThreadMain(PVOID Context) {
    auto *s = (FastChgState *)Context;
    s->adc.Init();
    {
        KIRQL irql;
        KeAcquireSpinLock(&s->lock, &irql);
        s->sharedAdcInitErr = (int32_t)s->adc.initErr;
        s->sharedAdcApid = s->adc.dev.where.apid;
        KeReleaseSpinLock(&s->lock, irql);
    }

    while (!s->stopping) {
        for (unsigned ch = 0; ch < 2 && !s->stopping; ++ch) {
            int mc = 0;
            int rc = s->adc.ReadTemp(ch, &mc);
            uint64_t ts = UptimeMs();
            KIRQL irql;
            KeAcquireSpinLock(&s->lock, &irql);
            if (rc == 0) {
                s->sharedConnMc[ch] = mc;
                s->sharedConnRes[ch] = 0;
                s->sharedConnAtMs[ch] = ts;
            } else {
                s->sharedConnRes[ch] = s->adc.lastRes[ch] ? s->adc.lastRes[ch] : rc;
            }
            KeReleaseSpinLock(&s->lock, irql);
        }
        {
            KIRQL irql;
            KeAcquireSpinLock(&s->lock, &irql);
            s->sharedAdcDone = true;
            bool online = s->sharedUsbOnline;
            KeReleaseSpinLock(&s->lock, irql);
            if (s->stopping) break;
            LARGE_INTEGER iv;
            iv.QuadPart = online ? -5000000LL : -20000000LL; /* 在线 500ms / 离线 2000ms */
            KeWaitForSingleObject(&s->adcWakeEvent, Executive, KernelMode, FALSE, &iv);
        }
    }

    s->adc.Cleanup();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- 电荷泵独立高优先级内核线程 ---- */
static VOID PumpThreadMain(PVOID Context) {
    auto *s = (FastChgState *)Context;
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY + 8);

    const uint64_t freq = ReadCntfrq();
    const I2cTiming fastT = MakeI2cTiming(kFastModeNs, freq);
    const I2cTiming stdT = MakeI2cTiming(kStandardModeNs, freq);
    s->rngState = ReadCntvct() ^ KeQueryInterruptTime() ^ 0x9E3779B97F4A7C15ULL;

    /* 1) 初始化 3 条 TLMM 软 I2C 总线 */
    if (s->pumps[0].Map(kPumpPins[0])) s->pumps[0].Take(fastT);
    if (s->pumps[1].Map(kPumpPins[1])) s->pumps[1].Take(fastT);
    if (s->usbss.Map(kUsbssPins))      s->usbss.Take(stdT);

    /* 2) 配置 GPIO 163 下降沿纯硬件锁存 (RAW_STATUS=1, INTR_ENABLE=0 不干扰 GIC) */
    if (s->irqPin.Open(kIrqGpio)) {
        s->irqPin.Snapshot();
        if (!s->irqPin.IsIsland()) {
            s->irqPin.WriteReg(0, (s->irqPin.origCtl & ~kCtlConfig) | kCtlPullUp);
            uint32_t cfg = (s->irqPin.origIntrCfg & ~kCfgOwned) |
                           kCfgPolarity | (2u << kCfgDetectShift) |
                           kCfgRawStatus | (kTargetKpss << kCfgTargetShift);
            s->irqPin.WriteReg(2, cfg);
            s->irqPin.WriteReg(3, 0u);
            s->irqAttached = true;
        }
    }

    /* 3) PMK8550 SPMI VADC 测温已移至独立 AdcThreadMain，避免阻塞 VOOCPHY 帧应答 */

    /* 4) 探测 WCD9395 USB-SS 开关，如上次残留切在电荷泵则先归还给 SoC */
    if (s->usbss.taken) {
        uint8_t en = 0, sel = 0;
        s->switchPresent = !SwitchRead(s, usbss::kSwitchEnable, &en) &&
                           !SwitchRead(s, usbss::kSwitchSelect0, &sel);
        if (s->switchPresent) {
            unsigned dnl = (sel >> 4) & 3u, dpr = (sel >> 2) & 3u;
            bool on = (en & kSwitchDpdmOn) == kSwitchDpdmOn;
            if (on && dnl == 2 && dpr == 2) (void)RouteDpdm(s, false);
            /* 防开机竞态：若 GLINK 在 usbss.Take() 之前已收到 USBC_PAN，立即补切 WCD9395 DP AUX 开关 */
            uint8_t earlyAux = 0;
            {
                KIRQL aIrql;
                KeAcquireSpinLock(&s->lock, &aIrql);
                earlyAux = s->sharedWantAux;
                KeReleaseSpinLock(&s->lock, aIrql);
            }
            if (earlyAux && RouteAux(s, earlyAux) == 0) {
                KIRQL aIrql;
                KeAcquireSpinLock(&s->lock, &aIrql);
                s->sharedAuxRepublish = true;
                KeReleaseSpinLock(&s->lock, aIrql);
            }
        }
    }

    /* 5) 探测主从 SC8547A 芯片并初始化 Session */
    if (s->pumps[0].taken && s->pumps[1].taken) {
        Hardware hw = { s, HwRead8, HwWrite8, HwRead16, HwWrite16, HwRouteDpdm, HwConnectorTemp, HwNowMs, HwRandom };
        s->pumpSession = new (s->sessionStorage) Session(hw, kSessionConfig);
        s->pumpReady = s->pumpSession->probe(s->irqAttached, s->switchPresent);
        s->localStatus = s->pumpSession->step(Input{}).status;
    }
    s->pumpUsable = s->pumpReady || s->localStatus.ppsReady;
    s->localStatus.ready = s->pumpReady;

    PumpFeedWin feed = {};
    PumpSyncShared(s, s->localStatus, true, &feed);

    PEX_TIMER hiTimer = ExAllocateTimer(PumpPollTimerCb, &s->pumpWakeEvent, EX_TIMER_HIGH_RESOLUTION);
    uint64_t nextStepMs = UptimeMs();
    bool stepDue = true;
    PumpWant lastWant = {};
    uint64_t lastSwCheckMs = 0;

    while (!s->stopping) {
        /* 优先处理主 SC8547A VOOCPHY 帧中断 (最多连收 8 帧防饿死 step) */
        if (s->pumpReady && s->localStatus.end == PumpStatus::Running) {
            for (unsigned burst = 0; burst < 8 && IrqLatchedOrLow(s); ++burst) {
                IrqClearLatch(s);
                uint64_t arrived = UptimeMs();
                KIRQL oldIrql;
                KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
                s->inFrameDispatch = true;
                bool needStep = s->pumpSession->irq(arrived);
                s->inFrameDispatch = false;
                KeLowerIrql(oldIrql);
                if (needStep) {
                    stepDue = true;
                    break;
                }
            }
        }

        PumpSyncShared(s, s->localStatus, false, &feed);
        if (feed.want != lastWant) {
            lastWant = feed.want;
            stepDue = true;
        }

        uint64_t now = UptimeMs();
        if (s->pumpUsable && (stepDue || (nextStepMs && now >= nextStepMs))) {
            Input in;
            in.want = feed.want;
            in.gauge = { feed.gaugeKnown, feed.soc, feed.temp, feed.mv, feed.ma, feed.gaugeAgeMs };
            in.fastChgType = feed.fastChgType;
            in.realType = feed.realType;
            in.irqPendingSinceMs = IrqLatchedOrLow(s) ? now : 0;
            const Output out = s->pumpSession->step(in);
            s->pumpAttachment = in.want.attachment;
            s->localStatus = out.status;
            stepDue = false;
            nextStepMs = (out.nextMs == Session::kIdle) ? 0 : (UptimeMs() + out.nextMs);
            PumpSyncShared(s, s->localStatus, out.recheck, &feed);
        }

        if (s->stopping) break;

        /* WCD9395 D+/D- 开关守护与自愈：
         * 1) 仅当纯 SuperVOOC 墙插满电空载时允许隔离，拔线或扩展坞插入立即归还 SoC；
         * 2) 每 1 秒巡检芯片真实寄存器，若非电荷泵/非隔离态下 D+/D- 意外断开，立即自动自愈接回 SoC */
        if (s->switchPresent) {
            bool pumpBusy = (s->localStatus.end == PumpStatus::Running || feed.want.session);
            bool curIso = false;
            {
                KIRQL i2;
                KeAcquireSpinLock(&s->lock, &i2);
                curIso = s->sharedDpdmIsolated;
                KeReleaseSpinLock(&s->lock, i2);
            }
            if (!pumpBusy) {
                if (feed.isolateDcp && !curIso) {
                    if (!IsolateDpdm(s)) {
                        KIRQL i2; KeAcquireSpinLock(&s->lock, &i2); s->sharedDpdmIsolated = true; KeReleaseSpinLock(&s->lock, i2);
                        curIso = true;
                    }
                } else if ((!feed.isolateDcp || SiaUsbHostPortLive()) && curIso) {
                    if (!RouteDpdm(s, false)) {
                        KIRQL i2; KeAcquireSpinLock(&s->lock, &i2); s->sharedDpdmIsolated = false; KeReleaseSpinLock(&s->lock, i2);
                        curIso = false;
                    }
                }
            }
            if (!lastSwCheckMs || now >= lastSwCheckMs + 1000ULL) {
                lastSwCheckMs = now;
                uint8_t swEn = 0, swSel = 0;
                if (!SwitchRead(s, usbss::kSwitchEnable, &swEn) &&
                    !SwitchRead(s, usbss::kSwitchSelect0, &swSel)) {
                    uint8_t wantAuxNow = 0;
                    {
                        KIRQL aIrql;
                        KeAcquireSpinLock(&s->lock, &aIrql);
                        wantAuxNow = s->sharedWantAux;
                        KeReleaseSpinLock(&s->lock, aIrql);
                    }
                    constexpr uint8_t kSbuMask = usbss::kSelectSbuNormal | usbss::kSelectSbuReverse;
                    bool auxBad = wantAuxNow
                        ? (!((swEn & usbss::kSwitchDeviceEnable) && ((swEn & usbss::kSwitchDpAux) == usbss::kSwitchDpAux)) ||
                           ((swSel & kSbuMask) != (wantAuxNow & kSbuMask)))
                        : ((swEn & usbss::kSwitchDpAux) != 0);
                    if (auxBad && !RouteAux(s, wantAuxNow)) {
                        (void)SwitchRead(s, usbss::kSwitchEnable, &swEn);
                        (void)SwitchRead(s, usbss::kSwitchSelect0, &swSel);
                        KIRQL aIrql;
                        KeAcquireSpinLock(&s->lock, &aIrql);
                        s->sharedAuxRepublish = true;
                        KeReleaseSpinLock(&s->lock, aIrql);
                    }
                    bool needHeal = !pumpBusy && !curIso && !feed.isolateDcp &&
                                    !((swEn & usbss::kSwitchDeviceEnable) &&
                                      ((swEn & usbss::kSwitchDpdmMask) == usbss::kSwitchDpdmMask) &&
                                      ((swSel & usbss::kSelectDpdmMask) == usbss::kSelectSoc));
                    if (needHeal && !RouteDpdm(s, false)) {
                        (void)SwitchRead(s, usbss::kSwitchEnable, &swEn);
                        (void)SwitchRead(s, usbss::kSwitchSelect0, &swSel);
                        KIRQL i2; KeAcquireSpinLock(&s->lock, &i2);
                        s->sharedSwHealCount++;
                        s->sharedDpdmIsolated = false;
                        KeReleaseSpinLock(&s->lock, i2);
                    }
                    KIRQL i2;
                    KeAcquireSpinLock(&s->lock, &i2);
                    s->sharedSwEn = swEn;
                    s->sharedSwSel = swSel;
                    KeReleaseSpinLock(&s->lock, i2);
                }
            }
        }

        if (stepDue) continue;

        /* 计算下一轮等待时长：
         * - SuperVOOC 运行中：用高精度定时器 200~400us 轮询 GPIO163 锁存器
         * - PPS 或空闲：按 nextStepMs 休眠，0% CPU 占用 */
        now = UptimeMs();
        bool svoocRunning = s->pumpReady && s->localStatus.end == PumpStatus::Running &&
                            feed.want.kind == PumpWant::Svooc;
        if (svoocRunning) {
            if (IrqLatchedOrLow(s)) continue;
            bool recentFrame = s->lastFrameTickMs && (now - s->lastFrameTickMs <= 100);
            LONGLONG wait100ns = recentFrame ? -1000LL : -3000LL; /* 100us / 300us */
            if (hiTimer) {
                ExSetTimer(hiTimer, wait100ns, 0, NULL);
                KeWaitForSingleObject(&s->pumpWakeEvent, Executive, KernelMode, FALSE, NULL);
                ExCancelTimer(hiTimer, NULL);
            } else {
                LARGE_INTEGER iv;
                iv.QuadPart = -10000LL;
                KeWaitForSingleObject(&s->pumpWakeEvent, Executive, KernelMode, FALSE, &iv);
            }
        } else {
            LARGE_INTEGER iv;
            uint64_t waitMs = 1000;
            if (nextStepMs) waitMs = (nextStepMs > now) ? (nextStepMs - now) : 1;
            if (waitMs > 1000) waitMs = 1000;
            iv.QuadPart = -(LONGLONG)waitMs * 10000LL;
            KeWaitForSingleObject(&s->pumpWakeEvent, Executive, KernelMode, FALSE, &iv);
        }
    }

    if (hiTimer) ExDeleteTimer(hiTimer, TRUE, TRUE, NULL);

    /* 安全退出：先关闭两颗 SC8547A 电荷泵并归还 WCD9395 D+/D- 到 SoC */
    if (s->pumpUsable && s->pumpSession) {
        Input in;
        in.want.attachment = s->pumpAttachment + 1;
        for (unsigned i = 0; i < 4; ++i) {
            const Output out = s->pumpSession->step(in);
            if (out.status.end != PumpStatus::Running) break;
            LARGE_INTEGER iv;
            uint32_t d = out.nextMs < 1100 ? (out.nextMs ? out.nextMs : 1) : 1100;
            iv.QuadPart = -(LONGLONG)d * 10000LL;
            KeDelayExecutionThread(KernelMode, FALSE, &iv);
        }
    }
    if (s->switchPresent) (void)RouteDpdm(s, false);

    /* 恢复 GPIO 与释放 MMIO */
    if (s->irqPin.regs) {
        s->irqPin.WriteReg(2, s->irqPin.origIntrCfg);
        s->irqPin.WriteReg(0, s->irqPin.origCtl);
        s->irqPin.Close();
    }
    s->pumps[0].Close();
    s->pumps[1].Close();
    s->usbss.Close();
    if (s->pumpSession) {
        s->pumpSession->~Session();
        s->pumpSession = nullptr;
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- PowerEngine 辅助函数 ---- */
static const char *PathName(Supply::Path p) {
    switch (p) {
        case Supply::Base:   return "Base";
        case Supply::Fixed9: return "Fixed9";
        case Supply::Pump:   return "SuperVOOC";
        case Supply::Pps:    return "PPS";
        case Supply::Qc9:    return "QC9";
    }
    return "?";
}
static const char *EndName(PumpStatus::End e) {
    switch (e) {
        case PumpStatus::Running:  return "Run";
        case PumpStatus::Idle:     return "Idle";
        case PumpStatus::Declined: return "Declined";
        case PumpStatus::Tail:     return "Tail";
        case PumpStatus::Failed:   return "Failed";
    }
    return "?";
}

static Facts BuildFacts(FastChgState *s, uint64_t now) {
    const PbmState &b = s->battery;
    const PianoChargeContract &c = s->contract;
    const int32_t *v = b.value;
    auto has = [&](int field) { return pagani_bm_has(&b, field) != 0; };

    Facts f;
    if (has(PbmCycles)) { s->cycles = v[PbmCycles]; s->cyclesKnown = true; }
    if (has(PbmAuth) && has(PbmHmac)) { s->auth = v[PbmAuth]; s->hmac = v[PbmHmac]; s->authKnown = true; }

    f.battery.known = has(PbmVoltage) && has(PbmCurrent) && has(PbmTemperature) && has(PbmCapacity) &&
        s->cyclesKnown && s->authKnown &&
        v[PbmVoltage] > 0 && v[PbmCapacity] >= 0 && v[PbmCapacity] <= 10000 && v[PbmCurrent] != INT32_MIN;
    f.battery.mv = v[PbmVoltage] / 1000;
    f.battery.ma = -v[PbmCurrent] / 1000;   /* 充电为正 */
    f.battery.temp = v[PbmTemperature] / 10; /* 0.1 C */
    f.battery.capacity = (uint32_t)v[PbmCapacity];
    f.battery.cycles = s->cycles;
    f.battery.qualified = (s->auth == 1 && s->hmac == 1);
    f.battery.enableKnown = has(PbmChargeEnable);
    f.battery.enable = (uint32_t)v[PbmChargeEnable];
    f.battery.fccKnown = has(PbmChargeLimit);
    f.battery.fccUA = (uint32_t)v[PbmChargeLimit];
    f.battery.fccMaxKnown = has(PbmChargeLimitMax) && v[PbmChargeLimitMax] > 0;
    f.battery.fccMaxUA = (uint32_t)v[PbmChargeLimitMax];

    f.usb.known = has(PbmUsbOnline) && has(PbmUsbVoltage) && has(PbmUsbAdapter) && has(PbmUsbInputLimit);
    f.usb.online = v[PbmUsbOnline] != 0;
    f.usb.vbusUV = (uint32_t)v[PbmUsbVoltage];
    f.usb.adapterType = (uint32_t)v[PbmUsbAdapter];
    f.usb.iclUA = (uint32_t)v[PbmUsbInputLimit];
    f.usb.ibusKnown = has(PbmUsbCurrent);
    f.usb.ibusUA = v[PbmUsbCurrent];
    f.usb.realKnown = has(PbmUsbRealType);
    f.usb.realType = (uint32_t)v[PbmUsbRealType];
    f.usb.cidKnown = has(PbmUsbCid);
    f.usb.cid = (uint32_t)v[PbmUsbCid];
    f.usb.maxKnown = has(PbmUsbCurrentMax) && v[PbmUsbCurrentMax] > 0;
    f.usb.maxUA = (uint32_t)v[PbmUsbCurrentMax];
    f.usb.ppsMaxKnown = has(PbmUsbPpsMax);
    f.usb.ppsMaxMa = v[PbmUsbPpsMax] > 0 ? (uint32_t)v[PbmUsbPpsMax] : 0;

    KIRQL irql;
    KeAcquireSpinLock(&s->lock, &irql);
    f.pump = s->sharedStatus;
    KeReleaseSpinLock(&s->lock, irql);

    f.port.known = piano_contract_status_fresh(&c, now) != 0;
    if (f.port.known) {
        f.port.connected = c.connected != 0;
        f.port.sink = c.sink != 0;
        f.port.pd = c.pd != 0;
        f.port.pdos = c.pdos < 7 ? c.pdos : 7;
        for (unsigned i = 0; i < f.port.pdos; ++i) f.port.pdo[i] = c.source_pdo[i];
    }
    f.limit = s->chargeLimitPct;
    f.stop = (s->stopping != FALSE) || (InterlockedCompareExchange(&s->systemSuspending, 0, 0) != 0);
    return f;
}

static void FeedPumpFromPower(FastChgState *s, uint64_t now) {
    const PbmState &b = s->battery;
    const int32_t *v = b.value;
    auto has = [&](int field) { return pagani_bm_has(&b, field) != 0; };

    PumpFeedWin feed = {};
    feed.want = s->model.pumpWant;
    feed.gaugeKnown = s->channelUp && has(PbmCapacity) && has(PbmVoltage) && has(PbmCurrent) &&
        has(PbmTemperature) && v[PbmVoltage] > 0 && v[PbmCapacity] >= 0 && v[PbmCapacity] <= 10000 &&
        v[PbmCurrent] != INT32_MIN;
    uint64_t at = now;
    if (feed.gaugeKnown) {
        int32_t t = v[PbmTemperature];
        feed.soc = v[PbmCapacity] / 100;
        feed.temp = t >= 0 ? (t + 5) / 10 : (t - 5) / 10;
        feed.mv = v[PbmVoltage] / 1000;
        feed.ma = (int32_t)(-(int64_t)v[PbmCurrent] / 1000);
        const int gfields[4] = { PbmCapacity, PbmVoltage, PbmCurrent, PbmTemperature };
        for (int gf : gfields) if (s->readAt[gf] < at) at = s->readAt[gf];
    }
    feed.fastChgType = has(PbmUsbFastType) ? v[PbmUsbFastType] : -1;
    feed.realType = has(PbmUsbRealType) ? v[PbmUsbRealType] : -1;

    KIRQL irql;
    bool changed = false;
    bool usbOnline = pagani_bm_has(&b, PbmUsbOnline) && b.value[PbmUsbOnline] != 0;
    uint32_t adap = has(PbmUsbAdapter) ? (uint32_t)v[PbmUsbAdapter] : 0u;
    uint32_t real = has(PbmUsbRealType) ? (uint32_t)v[PbmUsbRealType] : 0u;
    const bool usbHostLive = (SiaUsbHostPortLive() != FALSE);
    /* 严控 D+/D- 物理隔离条件：彻底不对标准 PD/DCP/扩展坞做隔离（防止反复拔插后切断扩展坞 USB Hub）；
     * 仅针对确认为纯 VOOC/SuperVOOC 墙插（非 PD、非扩展坞、无 USB 在线外设且稳定超 5 秒）的满电空载场景启用隔离 */
    const auto &pc = s->contract;
    bool pdActive = piano_contract_status_fresh(&pc, now) && pc.connected && pc.sink && pc.pd;
    bool isSvoocWallNow = usbOnline && !s->model.otgRequest && !pdActive && !usbHostLive &&
                          ((adap >= 0x80u && adap <= 0x82u) || (real >= 0x80u && real <= 0x82u));
    if (isSvoocWallNow) {
        if (!s->dcpConnSinceMs) s->dcpConnSinceMs = now;
    } else {
        s->dcpConnSinceMs = 0;
    }
    bool isSvoocWall = isSvoocWallNow && s->dcpConnSinceMs && (now - s->dcpConnSinceMs >= 5000ULL);
    s->pdConnSinceMs = 0;
    bool onlineChanged = false;
    KeAcquireSpinLock(&s->lock, &irql);
    feed.isolateDcp = isSvoocWall && !s->sharedDockActive && !usbHostLive &&
                      !(feed.want.session && feed.want.kind == PumpWant::Svooc);
    changed = (feed.want != s->sharedFeed.want) || (feed.isolateDcp != s->sharedFeed.isolateDcp);
    onlineChanged = (usbOnline != s->sharedUsbOnline);
    s->sharedUsbOnline = usbOnline;
    s->sharedFeed = feed;
    s->sharedGaugeAt = at;
    KeReleaseSpinLock(&s->lock, irql);
    /* 拔掉充电器瞬间立刻唤醒泵线程，第一时间把 WCD9395 D+/D- 归还 SoC，绝不拖延到下次插扩展坞 */
    if (changed || (!usbOnline && onlineChanged)) KeSetEvent(&s->pumpWakeEvent, IO_NO_INCREMENT, FALSE);
    if (onlineChanged) KeSetEvent(&s->adcWakeEvent, IO_NO_INCREMENT, FALSE);
}

static void ReadChargeLimitFromRegistry(FastChgState *s, uint64_t now) {
    if (s->stopping || InterlockedCompareExchange(&s->systemSuspending, 0, 0)) return;
    if (s->lastLimitCheckMs && now < s->lastLimitCheckMs + 10000ULL) return;
    s->lastLimitCheckMs = now;
    ULONG val = 0, defVal = 0;
    RTL_QUERY_REGISTRY_TABLE q[2];
    RtlZeroMemory(q, sizeof(q));
    q[0].Flags = RTL_QUERY_REGISTRY_DIRECT;
    q[0].Name = const_cast<PWSTR>(L"ChargeLimit");
    q[0].EntryContext = &val;
    q[0].DefaultType = REG_DWORD;
    q[0].DefaultData = &defVal;
    q[0].DefaultLength = sizeof(defVal);
    if (NT_SUCCESS(RtlQueryRegistryValues(RTL_REGISTRY_SERVICES, L"sia9177", q, NULL, NULL))) {
        s->chargeLimitPct = ChargeModel::validLimit(val) ? val : 0u;
    }
}

static void WriteDiagToRegistry(FastChgState *s, uint64_t now) {
    if (s->stopping || InterlockedCompareExchange(&s->systemSuspending, 0, 0)) return;
    if (now < s->lastDiagWriteMs + 2500) return;
    s->lastDiagWriteMs = now;

    const PbmState &b = s->battery;
    const ChargeModel &m = s->model;
    const PianoChargeContract &c = s->contract;

    KIRQL irql;
    PumpStatus pst;
    int32_t pvbus, pvbat, pibus0, pibus1, modelVer, connMc0, connMc1, connRes0, connRes1, adcErr, adcApid, avbat;
    int32_t ppsDiff, ppsIbus;
    uint32_t pwatts, frames, rxErr, txErr, missed, rehs, exits, reqCode, targetCode, curveIdx, askCurr, i2c0, i2c1, i2c2, ppsMv;
    bool pready, ppsReady, swAck, irqOk, dpdmIso;
    uint8_t swEn = 0, swSel = 0;
    uint32_t swHeal = 0;
    char exitStr[48], retryStr[48];
    KeAcquireSpinLock(&s->lock, &irql);
    pst = s->sharedStatus;
    pvbus = s->sharedPumpVbusMv; pvbat = s->sharedPumpVbatMv;
    pibus0 = s->sharedPumpIbus[0]; pibus1 = s->sharedPumpIbus[1];
    pwatts = s->sharedPumpWatts;
    frames = s->sharedFrames; rxErr = s->sharedRxErr; txErr = s->sharedTxErr;
    missed = s->sharedMissed; rehs = s->sharedRehandshakes; exits = s->sharedExits;
    modelVer = s->sharedModelVer; reqCode = s->sharedReqCode;
    targetCode = s->sharedTargetCode; curveIdx = s->sharedCurveIdx;
    askCurr = s->sharedAskCurr; avbat = s->sharedAdapterVbat;
    ppsDiff = s->sharedPpsRearmDiff; ppsIbus = s->sharedPpsRearmIbus; ppsMv = s->sharedPpsRearmMv;
    pready = s->sharedPumpReady; ppsReady = s->sharedPpsReady;
    swAck = s->sharedSwAck; irqOk = s->sharedIrqOk; dpdmIso = s->sharedDpdmIsolated;
    swEn = s->sharedSwEn; swSel = s->sharedSwSel; swHeal = s->sharedSwHealCount;
    i2c0 = s->sharedI2cErr[0]; i2c1 = s->sharedI2cErr[1]; i2c2 = s->sharedI2cErr[2];
    connMc0 = s->sharedConnMc[0]; connMc1 = s->sharedConnMc[1];
    connRes0 = s->sharedConnRes[0]; connRes1 = s->sharedConnRes[1];
    adcErr = s->sharedAdcInitErr; adcApid = s->sharedAdcApid;
    CopyStrSafe(exitStr, sizeof(exitStr), s->sharedLastExit);
    CopyStrSafe(retryStr, sizeof(retryStr), s->sharedLastRetry);
    KeReleaseSpinLock(&s->lock, irql);

    WCHAR buf[960];
    RtlStringCchPrintfW(buf, ARRAYSIZE(buf),
        L"ADSP cyc=%u soc=%d.%02d vbat=%dmV ibat=%dmA temp=%d auth=%d/%d on=%d vbus=%dmV ibus=%dmA icl=%duA adap=%u real=%d fast=%d ppsMax=%d pdos=%u(st=%u) | "
        L"MODEL path=%S rsn=%u cell=%u lim=%u want=%u/%u lastW=(%u/%u=%u->%d) | "
        L"PUMP rdy=%u/%u sw=%u(%02X/%02X,h%u) iso=%u irq=%u end=%S resp=%u deliv=%u bOff=%u bRdy=%u blk=%u flt=%u mod=%d W=%u req=%u/%u(c%u,a%u) avb=%d vb=%d/%d ib=%d+%d frm=%u err=%u/%u/%u rhs=%u ex=%u i2c=%u/%u/%u pps=(%d,%d,%u) exit=%S rty=%S | "
        L"ADC err=%d apid=%d batt=%dmC(%d) usb=%dmC(%d) | "
        L"OTG rdy=%u req=%u vbus=%u n=%u/%u | "
        L"PAN seen=%u p=%u ori=%u mux=%u svid=%04X pin=%u hpd=%u",
        b.cycles_done,
        b.value[PbmCapacity] / 100, b.value[PbmCapacity] % 100,
        b.value[PbmVoltage] / 1000, -b.value[PbmCurrent] / 1000, b.value[PbmTemperature],
        s->auth, s->hmac,
        b.value[PbmUsbOnline], b.value[PbmUsbVoltage] / 1000, b.value[PbmUsbCurrent] / 1000,
        b.value[PbmUsbInputLimit], (unsigned)b.value[PbmUsbAdapter],
        pagani_bm_has(&b, PbmUsbRealType) ? b.value[PbmUsbRealType] : -1,
        pagani_bm_has(&b, PbmUsbFastType) ? b.value[PbmUsbFastType] : -1,
        pagani_bm_has(&b, PbmUsbPpsMax) ? b.value[PbmUsbPpsMax] : -1,
        c.pdos, c.stage,
        PathName(m.supply.path), (unsigned)m.supply.reason, (unsigned)m.cell.phase, s->chargeLimitPct,
        m.pumpWant.session ? 1u : 0u, (unsigned)m.pumpWant.kind,
        (unsigned)leverAddress[m.last.lever].opcode, (unsigned)leverAddress[m.last.lever].property,
        (unsigned)m.last.value, m.lastResult,
        pready ? 1u : 0u, ppsReady ? 1u : 0u, swAck ? 1u : 0u, (unsigned)swEn, (unsigned)swSel, swHeal, dpdmIso ? 1u : 0u, irqOk ? 1u : 0u,
        EndName(pst.end), pst.responded ? 1u : 0u, pst.delivering ? 1u : 0u,
        pst.needsBuckOff ? 1u : 0u, pst.buckReady ? 1u : 0u, pst.blocked ? 1u : 0u, pst.faulted ? 1u : 0u,
        modelVer, pwatts, reqCode, targetCode, curveIdx, askCurr, avbat, pvbus, pvbat, pibus0, pibus1,
        frames, rxErr, txErr, missed, rehs, exits, i2c0, i2c1, i2c2,
        ppsDiff, ppsIbus, ppsMv,
        exitStr[0] ? exitStr : "-", retryStr[0] ? retryStr : "-",
        adcErr, adcApid, connMc0, connRes0, connMc1, connRes1,
        m.otgReady ? 1u : 0u, m.otgRequest ? 1u : 0u, m.otgVbus ? 1u : 0u,
        s->otgNotifOn, s->otgNotifOff,
        s->panSeen ? 1u : 0u, (unsigned)s->panPort, (unsigned)s->panOrient,
        (unsigned)s->panMux, (unsigned)s->panSvid, (unsigned)s->panPin, (unsigned)s->panHpd);

    size_t lenChars = 0;
    if (NT_SUCCESS(RtlStringCchLengthW(buf, ARRAYSIZE(buf), &lenChars))) {
        RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, L"sia9177", L"ErhaiChargeDiag",
                              REG_SZ, buf, (ULONG)((lenChars + 1) * sizeof(WCHAR)));
    }
}

static void EmitSnapshot(FastChgState *s, uint64_t now, ERHAI_EMIT_SNAP_FN emitFn, PVOID emitCtx) {
    if (!emitFn) return;
    const PbmState &b = s->battery;
    ERHAI_BATT_SNAPSHOT snap;
    RtlZeroMemory(&snap, sizeof(snap));
    snap.SampleTimeMs = now;
    const bool rawOnline = pagani_bm_has(&b, PbmUsbOnline) && (b.value[PbmUsbOnline] != 0) &&
                           !(s->model.otgBoostMa && s->model.otgRequest);
    /* SuperVOOC 重握手/切换瞬间适配器会切断 VBUS 约 1.15s，在 ChargeModel 的 3s 宽限期内保持在线态，防止 Windows 电源显示闪断 */
    const bool modelHold = s->model.online && s->model.holdSince != 0 && !s->model.unpowered(now);
    const bool pumpActive = s->model.online && (s->model.supply.pump.open || s->model.supply.pump.closing);
    const bool effOnline = rawOnline || modelHold || pumpActive;
    snap.Present = pagani_bm_has(&b, PbmPresent) ? (b.value[PbmPresent] != 0) : 1u;
    snap.Online = effOnline ? 1u : 0u;
    const ULONG rawStatus = pagani_bm_has(&b, PbmStatus) ? (ULONG)b.value[PbmStatus] : 0u;
    if (effOnline && !rawOnline && rawStatus == 2u) {
        snap.Status = (s->model.full() || (pagani_bm_has(&b, PbmCapacity) && b.value[PbmCapacity] >= 9950)) ? 4u : 1u;
    } else {
        snap.Status = rawStatus;
    }
    snap.CapacityHundredths = pagani_bm_has(&b, PbmCapacity) ? (ULONG)b.value[PbmCapacity] : 0u;
    snap.VoltageUv = pagani_bm_has(&b, PbmVoltage) ? (ULONG)b.value[PbmVoltage] : 0u;
    const LONG rawCurr = pagani_bm_has(&b, PbmCurrent) ? (LONG)b.value[PbmCurrent] : 0L;
    snap.CurrentUa = (effOnline && !rawOnline && rawCurr > 0) ? 0L : rawCurr;
    snap.TempHundredthsC = pagani_bm_has(&b, PbmTemperature) ? (LONG)b.value[PbmTemperature] : 2500L;
    snap.DesignUah = pagani_bm_has(&b, PbmDesign) ? (ULONG)b.value[PbmDesign] : 0u;
    snap.FullUah = pagani_bm_has(&b, PbmFull) ? (ULONG)b.value[PbmFull] : 0u;
    snap.ChargeCounterUah = pagani_bm_has(&b, PbmChargeCounter) ? (ULONG)b.value[PbmChargeCounter] : 0u;
    snap.Cycles = pagani_bm_has(&b, PbmCycles) ? (ULONG)b.value[PbmCycles] : 0u;
    snap.UsbVoltageUv = pagani_bm_has(&b, PbmUsbVoltage) ? (ULONG)b.value[PbmUsbVoltage] : 0u;
    snap.UsbCurrentUa = pagani_bm_has(&b, PbmUsbCurrent) ? (ULONG)b.value[PbmUsbCurrent] : 0u;
    snap.Valid = (pagani_bm_has(&b, PbmCapacity) && pagani_bm_has(&b, PbmVoltage) && snap.VoltageUv > 2500000u) ? 1u : 0u;
    emitFn(&snap, emitCtx);
}

static void ResetProtocolSession(FastChgState *s, bool up) {
    s->channelUp = up;
    s->model.transportReset();
    s->subscribe = up;
    s->awaitingSub = false;
    s->readingPdos = false;
    s->attemptedPdos = false;
    s->deadline = 0;
    s->refresh = 0;
    s->slowRefresh = 0;
    s->contractRefresh = 0;
    s->relinkAt = 0;
    s->completed = 0;
    s->decided = 0;
    s->decideAfter = 0;
    s->setDone = 0;
    RtlZeroMemory(s->readAt, sizeof(s->readAt));
    erhai_battery_init(&s->battery);
    piano_contract_init(&s->contract);
    piano_contract_allow_firmware_pdos(&s->contract, 1);
    piano_contract_link(&s->contract, up ? 1 : 0);
    s->contract.connector = kUcsiConnector;
    RtlZeroMemory(&s->port, sizeof(s->port));
    s->port.enable = up ? 1 : 0;
    s->pdConnSinceMs = 0;
    s->dcpConnSinceMs = 0;
    {
        KIRQL rIrql;
        KeAcquireSpinLock(&s->lock, &rIrql);
        s->sharedDockActive = false;
        KeReleaseSpinLock(&s->lock, rIrql);
    }
}

}  // namespace

/* ---- 对外 C 接口实现 ---- */
extern "C" {

VOID ErhaiFastChgStart(VOID) {
    if (g) return;
    g = (FastChgState *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(FastChgState), 'gChE');
    if (!g) return;
    RtlZeroMemory(g, sizeof(FastChgState));
    new (&g->model) ChargeModel();
    new (&g->adc) ConnectorAdc();
    new (&g->pumps[0]) SwI2cBus();
    new (&g->pumps[1]) SwI2cBus();
    new (&g->usbss) SwI2cBus();
    new (&g->irqPin) TlmmPin();

    g->model.fixedMv = kFixedPdMv;
    g->model.maxInputUA = kMaxInputUa;
    g->model.pumpSourceUA = kPumpSourceUa;
    g->model.otgBoostMa = kOtgBoostCurrMa;

    KeInitializeSpinLock(&g->lock);
    KeInitializeSpinLock(&g->usbssLock);
    KeInitializeEvent(&g->pumpWakeEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&g->adcWakeEvent, SynchronizationEvent, FALSE);
    g->started = TRUE;
    g->stopping = FALSE;

    ResetProtocolSession(g, false);

    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    (void)PsCreateSystemThread(&g->adcThreadHandle, THREAD_ALL_ACCESS, &oa, NULL, NULL, AdcThreadMain, g);
    (void)PsCreateSystemThread(&g->pumpThreadHandle, THREAD_ALL_ACCESS, &oa, NULL, NULL, PumpThreadMain, g);

    {
        UNICODE_STRING pName;
        OBJECT_ATTRIBUTES pOa;
        RtlInitUnicodeString(&pName, L"\\Callback\\ErhaiPowerState");
        InitializeObjectAttributes(&pOa, &pName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        (void)ExCreateCallback(&g->powerStateCb, &pOa, TRUE, TRUE);
    }
    {
        UNICODE_STRING dpName;
        OBJECT_ATTRIBUTES dpOa;
        RtlInitUnicodeString(&dpName, L"\\Callback\\ErhaiUsbcDp");
        InitializeObjectAttributes(&dpOa, &dpName, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL, NULL);
        (void)ExCreateCallback(&g->usbcDpCb, &dpOa, TRUE, TRUE);
    }

    ErhaiPenChgStart();
    ErhaiTorchStart();
}

VOID ErhaiFastChgStop(VOID) {
    if (!g) return;
    ErhaiTorchStop();
    ErhaiPenChgStop();
    g->stopping = TRUE;
    KeSetEvent(&g->pumpWakeEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&g->adcWakeEvent, IO_NO_INCREMENT, FALSE);
    if (g->pumpThreadHandle) {
        PVOID obj = NULL;
        if (NT_SUCCESS(ObReferenceObjectByHandle(g->pumpThreadHandle, SYNCHRONIZE, *PsThreadType, KernelMode, &obj, NULL))) {
            KeWaitForSingleObject(obj, Executive, KernelMode, FALSE, NULL);
            ObDereferenceObject(obj);
        }
        ZwClose(g->pumpThreadHandle);
        g->pumpThreadHandle = NULL;
    }
    if (g->adcThreadHandle) {
        PVOID obj = NULL;
        if (NT_SUCCESS(ObReferenceObjectByHandle(g->adcThreadHandle, SYNCHRONIZE, *PsThreadType, KernelMode, &obj, NULL))) {
            KeWaitForSingleObject(obj, Executive, KernelMode, FALSE, NULL);
            ObDereferenceObject(obj);
        }
        ZwClose(g->adcThreadHandle);
        g->adcThreadHandle = NULL;
    }
    if (g->usbcDpCb) {
        ObDereferenceObject(g->usbcDpCb);
        g->usbcDpCb = NULL;
    }
    if (g->powerStateCb) {
        ObDereferenceObject(g->powerStateCb);
        g->powerStateCb = NULL;
    }
    ExFreePoolWithTag(g, 'gChE');
    g = nullptr;
}

VOID ErhaiFastChgOnLinkReset(BOOLEAN ChannelUp) {
    if (!g) return;
    KIRQL irql;
    KeAcquireSpinLock(&g->lock, &irql);
    g->txHead = g->txCount = 0;
    KeReleaseSpinLock(&g->lock, irql);
    ResetProtocolSession(g, ChannelUp != FALSE);
    ErhaiPenChgOnLinkReset(ChannelUp);
}

VOID ErhaiFastChgOnRx(const UCHAR *Data, ULONG Len) {
    if (!g || !g->channelUp || !Data || Len < 12) return;
    uint64_t now = UptimeMs();
    uint32_t owner = pbat_le32(Data);
    if (owner == 0x8011u) {
        ErhaiPenChgOnGlinkRx(Data, Len);
        return;
    }
    if (owner == USBC_PAN_OWNER) {
        if (usbc_pan_receive(&g->port, Data, Len) == UsbcPanNotified) {
            if (Len >= 21) {
                uint32_t op = pbat_le32(Data + 8);
                uint16_t svid = (uint16_t)(op >> 16);
                g->panSeen = true;
                g->panPort = Data[12];
                g->panOrient = Data[13];
                g->panMux = Data[14];
                g->panSvid = svid;
                KIRQL panIrql;
                KeAcquireSpinLock(&g->lock, &panIrql);
                g->sharedDockActive = (g->panMux != 0);
                if (g->sharedDockActive) g->sharedFeed.isolateDcp = false;
                KeReleaseSpinLock(&g->lock, panIrql);
                if (g->panMux != 0) {
                    KeSetEvent(&g->pumpWakeEvent, IO_NO_INCREMENT, FALSE);
                    /* 扩展坞插入时幂等校验 WCD9395：若已连接 SoC 则零写入无扰返回，若因隔离/残态断开则立即无损接回（保留 DP AUX） */
                    if (!RouteDpdm(g, false)) {
                        KeAcquireSpinLock(&g->lock, &panIrql);
                        g->sharedDpdmIsolated = false;
                        KeReleaseSpinLock(&g->lock, panIrql);
                    }
                }
                if (svid == 0xff01u) {
                    g->panPin = Data[20] & 0x3fu;
                    g->panHpd = (Data[20] >> 6) & 1u;
                    g->panIrq = (Data[20] >> 7) & 1u;
                } else {
                    g->panPin = 0;
                    g->panHpd = 0;
                    g->panIrq = 0;
                }
                PublishUsbcDpState(g);
            }
            piano_contract_refresh(&g->contract);
        }
        return;
    }
    if (owner == PIANO_CONTRACT_OWNER) {
        int chg = piano_contract_receive(&g->contract, now, Data, Len);
        if (chg == 2 && g->contract.valid && !(g->contract.features & 16u) && g->contract.pdos) {
            g->contract.pdo_origin = PIANO_CONTRACT_PDO_FIRMWARE;
        }
        return;
    }
    if (owner == PBM_OWNER && pbat_le32(Data + 8) == ERHAI_READ_PDOS) {
        if (g->readingPdos) {
            g->readingPdos = false;
            if (g->contract.stage == PianoContractVerify && !g->contract.wire) {
                g->contract.stage_pdos = (uint8_t)erhai_source_pdos(Data, Len, g->contract.stage_pdo);
            }
        }
        return;
    }
    if (owner == PBM_OWNER) {
        PbmState &b = g->battery;
        unsigned asked = b.in_flight ? b.cursor : PbmFields;
        int res = erhai_battery_receive(&b, Data, Len);
        if (asked < PbmFields && (res == PbmAnswer || res == PbmCycleDone) && pagani_bm_has(&b, (int)asked)) {
            g->readAt[asked] = now;
        }
        if (res == PbmEnabled) g->awaitingSub = false;
        if (res == PbmNotified) {
            if (b.last_notification == kNotifOplusOtgEnable) {
                g->model.otgRequest = true;
                ++g->otgNotifOn;
                g->refresh = 0;
            } else if (b.last_notification == kNotifOplusOtgDisable) {
                g->model.otgRequest = false;
                ++g->otgNotifOff;
                g->refresh = 0;
            }
            pagani_bm_refresh(&b, 0);
        }
    }
}

ULONG ErhaiFastChgPopTx(UCHAR *OutBuf, ULONG MaxLen) {
    if (!g || !OutBuf || !MaxLen) return 0;
    /* 优先泵发 CPS8601 笔充 hboost GLINK 消息（极低频且单包 16B） */
    ULONG penLen = ErhaiPenChgPopTx(OutBuf, MaxLen);
    if (penLen) return penLen;
    KIRQL irql;
    ULONG outLen = 0;
    KeAcquireSpinLock(&g->lock, &irql);
    if (g->txCount) {
        TxPacket &slot = g->txQ[g->txHead];
        if (slot.len <= MaxLen) {
            RtlCopyMemory(OutBuf, slot.data, slot.len);
            outLen = slot.len;
        }
        g->txHead = (g->txHead + 1) % kTxSlots;
        --g->txCount;
    }
    KeReleaseSpinLock(&g->lock, irql);
    return outLen;
}

VOID ErhaiFastChgTick(BOOLEAN ChannelReady, ERHAI_EMIT_SNAP_FN EmitFn, PVOID EmitCtx) {
    if (!g) return;
    if (!ChannelReady) {
        if (g->channelUp) {
            ResetProtocolSession(g, false);
            ErhaiPenChgOnLinkReset(FALSE);
        }
        return;
    }
    if (!g->channelUp) {
        ResetProtocolSession(g, true);
        ErhaiPenChgOnLinkReset(TRUE);
    }

    uint64_t now = UptimeMs();
    PbmState &b = g->battery;
    PianoChargeContract &c = g->contract;
    ChargeModel &m = g->model;
    uint8_t bytes[PIANO_CONTRACT_REQUEST_MAX];

    KIRQL irql;
    KeAcquireSpinLock(&g->lock, &irql);
    bool recheck = g->sharedRecheck;
    bool auxRepublish = g->sharedAuxRepublish;
    bool pumping = m.pumpWant.session || g->sharedStatus.end == PumpStatus::Running;
    g->sharedRecheck = false;
    g->sharedAuxRepublish = false;
    KeReleaseSpinLock(&g->lock, irql);

    if (auxRepublish && g->panSeen) PublishUsbcDpState(g);
    if (recheck) g->refresh = 0;

    /* 1) USBC PAN 通道启用/应答 */
    {
        uint8_t pend = g->port.pending, en = g->port.enable;
        unsigned n = usbc_pan_next(&g->port, bytes);
        if (n && !EnqueueTx(bytes, n)) {
            g->port.in_flight = 0;
            g->port.pending = pend;
            g->port.enable = en;
        }
    }

    /* 2) 订阅 ADSP 电池通知 */
    if (g->subscribe) {
        unsigned sz = pagani_bm_enable_request(bytes);
        if (EnqueueTx(bytes, sz)) {
            g->subscribe = false;
            g->awaitingSub = true;
            g->deadline = now + 1000;
        }
        return;
    }
    if (g->awaitingSub) {
        if (now < g->deadline) return;
        g->awaitingSub = false;
    }

    /* 3) 触发电池与 USB 属性刷新周期 */
    if (now >= g->refresh || !pagani_bm_has(&b, PbmDesign) || !pagani_bm_has(&b, PbmFull) || !g->authKnown) {
        bool slow = now >= g->slowRefresh || !pagani_bm_has(&b, PbmDesign) || !pagani_bm_has(&b, PbmFull) || !g->authKnown;
        pagani_bm_refresh(&b, slow ? 1 : 0);
        bool online = pagani_bm_has(&b, PbmUsbOnline) && b.value[PbmUsbOnline] != 0;
        uint64_t period = pumping ? kPumpPeriodMs : m.rising(BuildFacts(g, now)) ? 1000 : online ? cellPeriodMs : 3000;
        g->refresh = now + period;
        if (slow) g->slowRefresh = now + 60000;
    }

    /* 4) 触发 UCSI 合同刷新与隔离恢复 */
    if (now >= g->contractRefresh) {
        piano_contract_refresh(&c);
        g->contractRefresh = now + 5000;
    }
    if (c.quarantined) {
        if (!g->relinkAt) {
            g->relinkMs = g->relinkMs ? (g->relinkMs * 2 < 480000 ? g->relinkMs * 2 : 480000) : 30000;
            g->relinkAt = now + g->relinkMs;
        }
        if (now >= g->relinkAt) {
            piano_contract_link(&c, 1);
            c.connector = kUcsiConnector;
            ++g->relinks;
            g->relinkAt = 0;
        }
    } else if (piano_contract_status_fresh(&c, now)) {
        g->relinkMs = 0;
    }

    /* 5) 超时检查 */
    if (g->deadline && now >= g->deadline) {
        if (g->readingPdos) g->readingPdos = false;
        else if (pagani_bm_busy(&b)) pagani_bm_timeout(&b);
        g->deadline = 0;
    }

    /* 6) 决策状态机 (ChargeModel::decide) */
    bool completed = (b.cycles_done != g->completed);
    g->completed = b.cycles_done;

    if (b.last_set_done != g->setDone) {
        g->setDone = b.last_set_done;
        const PbmSet &w = b.last_set;
        const LeverAddress &a = leverAddress[m.levers.pending.lever];
        bool ours = m.levers.inFlight && w.tag == m.levers.pending.lever + 1u &&
                    w.opcode == a.opcode && w.property == a.property && w.value == m.levers.pending.value;
        if (ours) m.ack(b.last_set_result, now);
        g->decideAfter = b.cycles_done + (b.refresh_wanted ? 2u : 1u);
    }

    ReadChargeLimitFromRegistry(g, now);

    if (!m.levers.inFlight && !b.queued && !b.set_in_flight && !g->readingPdos &&
        b.cycles_done != g->decided && b.cycles_done >= g->decideAfter) {
        g->decided = b.cycles_done;
        const Facts f = BuildFacts(g, now);
        const Write w = m.decide(f, now);
        if (f.usb.known) g->usbDecided = true;
        if (w.valid) {
            const LeverAddress &a = leverAddress[w.lever];
            if (pagani_bm_set(&b, a.opcode, a.property, w.value, w.lever + 1u)) {
                m.ack(-1, now);
            }
        }
    }

    if (completed) {
        EmitSnapshot(g, now, EmitFn, EmitCtx);
    }

    /* 7) UCSI 备用 PDO 读取 (ERHAI_READ_PDOS) 与下发下一条请求 */
    bool verify = (c.stage == PianoContractVerify) && !c.wire && !c.in_flight && !(c.features & 16u);
    if (!verify) g->attemptedPdos = false;
    if (verify && !g->attemptedPdos && !pagani_bm_busy(&b)) {
        pbat_put32(bytes, PBM_OWNER);
        pbat_put32(bytes + 4, PBM_TYPE_REQUEST);
        pbat_put32(bytes + 8, ERHAI_READ_PDOS);
        pbat_put32(bytes + 12, 512u);
        g->attemptedPdos = true;
        if (EnqueueTx(bytes, 16)) {
            g->readingPdos = true;
            g->deadline = now + 1000;
        }
    }
    if (!g->readingPdos && (!verify || g->attemptedPdos)) {
        unsigned n = piano_contract_next(&c, now, bytes);
        if (n && !EnqueueTx(bytes, n)) piano_contract_timeout(&c, now);
    }
    if (!g->readingPdos && (!verify || g->attemptedPdos)) {
        unsigned n = pagani_bm_next(&b, bytes);
        if (n) {
            if (!EnqueueTx(bytes, n)) {
                pagani_bm_timeout(&b);
            } else {
                g->deadline = now + (b.set_in_flight ? 2500 : 1000);
            }
        }
    }

    /* 8) 同步最新目标与电量计读数给电荷泵线程，广播插电状态并更新诊断注册表 */
    FeedPumpFromPower(g, now);
    if (g->powerStateCb) {
        bool onlineNow = pagani_bm_has(&b, PbmUsbOnline) && (b.value[PbmUsbOnline] != 0);
        if (onlineNow != g->lastNotifiedUsbOnline) {
            g->lastNotifiedUsbOnline = onlineNow;
            ExNotifyCallback(g->powerStateCb, (PVOID)(ULONG_PTR)(onlineNow ? 1 : 0), NULL);
        }
    }
    WriteDiagToRegistry(g, now);
}

BOOLEAN ErhaiFastChgNeedFastPoll(VOID) {
    if (!g || !g->channelUp) return FALSE;
    if (ErhaiPenChgNeedFastPoll()) return TRUE;
    if (g->txCount || g->battery.in_flight || g->battery.set_in_flight || g->readingPdos) return TRUE;
    if (g->contract.stage != PianoContractIdle) return TRUE;
    if (g->model.pumpWant.session || g->sharedStatus.end == PumpStatus::Running) return TRUE;
    if (!g->model.otgReady || g->model.otgRequest != g->model.otgVbus) return TRUE;
    return FALSE;
}

BOOLEAN ErhaiFastChgIsOtgActive(VOID) {
    if (!g || !g->channelUp) return FALSE;
    return (g->model.otgVbus || g->model.otgRequest) ? TRUE : FALSE;
}

BOOLEAN ErhaiFastChgIsUsbHostSafe(VOID) {
    if (!g) return TRUE;
    KIRQL irql;
    BOOLEAN svoocActive = FALSE;
    KeAcquireSpinLock(&g->lock, &irql);
    svoocActive = ((g->sharedStatus.end == PumpStatus::Running || g->sharedFeed.want.session) &&
                   g->sharedFeed.want.kind == PumpWant::Svooc) ? TRUE : FALSE;
    KeReleaseSpinLock(&g->lock, irql);
    return svoocActive ? FALSE : TRUE;
}

BOOLEAN ErhaiFastChgIsDockAttached(VOID) {
    if (!g) return FALSE;
    KIRQL irql;
    BOOLEAN dock = FALSE;
    KeAcquireSpinLock(&g->lock, &irql);
    dock = g->sharedDockActive ? TRUE : FALSE;
    KeReleaseSpinLock(&g->lock, irql);
    return dock;
}

VOID ErhaiFastChgOnSystemPower(BOOLEAN Suspending) {
    if (!g) return;
    ErhaiTorchOnSystemPower(Suspending);
    ErhaiPenChgOnSystemPower(Suspending);
    if (Suspending) {
        InterlockedExchange(&g->systemSuspending, 1);
        g->refresh = 0;
        KeSetEvent(&g->pumpWakeEvent, IO_NO_INCREMENT, FALSE);
    } else {
        InterlockedExchange(&g->systemSuspending, 0);
        g->model.wake();
        g->refresh = 0;
        KeSetEvent(&g->pumpWakeEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&g->adcWakeEvent, IO_NO_INCREMENT, FALSE);
    }
}

INT ErhaiFastChgSetDpMode(BOOLEAN Dp, BOOLEAN Usb, UCHAR Orientation) {
    if (!g || !g->usbss.taken) return usbss::kErrNoDev;
    KIRQL irql;
    bool svoocActive = false;
    KeAcquireSpinLock(&g->lock, &irql);
    svoocActive = (g->sharedStatus.end == PumpStatus::Running || g->sharedFeed.want.session) &&
                  g->sharedFeed.want.kind == PumpWant::Svooc;
    KeReleaseSpinLock(&g->lock, irql);
    KIRQL uIrql;
    KeAcquireSpinLock(&g->usbssLock, &uIrql);
    int ret = usbss::applyDpMode(MakeUsbssIo(g), Dp != FALSE, Usb != FALSE, Orientation, svoocActive);
    KeReleaseSpinLock(&g->usbssLock, uIrql);
    return ret;
}

}  // extern "C"
