// SPDX-License-Identifier: GPL-2.0-only
// WCD939x-USBSS switch sequence adapted from drivers/usb/typec/mux/wcd939x-usbss.c
// in yzddmr6/linux-sm8750@91cf63eb6f80c6dec942f7bdc95cb6b031677387.
// Copyright (c) 2022 Qualcomm Innovation Center, Inc. All rights reserved.
// Copyright (C) 2023 Linaro Ltd.
#pragma once
#include <stdint.h>
#include "PumpRegisters.h"

namespace erhaipump::usbss {

constexpr uint8_t kSwitchDeviceEnable = 0x80;
constexpr uint8_t kSwitchDpdmMask = 0x18;      // DNL bit 4, DPR bit 3
constexpr uint8_t kSwitchDpdmOn = 0x98;        // device enable | DNL | DPR
constexpr uint8_t kSwitchDpAux = 0x60;         // DP_AUXP/AUXM to SBU bits 6:5
constexpr uint8_t kSelectSoc = 0x14;           // DNL=1, DPR=1 (SoC)
constexpr uint8_t kSelectPump = 0x28;          // DNL=2, DPR=2 (charge pump)
constexpr uint8_t kSelectDpdmMask = 0x3c;      // DNL bits 5:4, DPR bits 3:2
constexpr uint8_t kSelectSbuNormal = 0x40;     // SBU1/SBU2 normal orientation
constexpr uint8_t kSelectSbuReverse = 0x80;    // SBU1/SBU2 flipped orientation
constexpr uint8_t kUsbSsModeMask = 0x07;
constexpr uint8_t kUsbSsModeUsb = 0x05;
constexpr uint8_t kUsbSsUsbModeFull = 0x0d;    // RCO_EN | USB mode, never standby

constexpr uint16_t kRegSbu1 = 0x25;
constexpr uint16_t kRegSbu2 = 0x29;
constexpr uint16_t kRegDpCtrl0 = 0x80;
constexpr uint16_t kRegDpCtrl1 = 0x81;
constexpr uint16_t kRegEqualizer1 = 0x415;
constexpr uint16_t kRegAudioFsmStart = 0x433;

// wcd939x-usbss.c wcd939x_usbss_switch_update settling windows: usleep_range(35, 45)
// after opening switches and usleep_range(15, 25) after closing the new route.
constexpr uint32_t kSwitchOffDelayUs = 35;
constexpr uint32_t kSwitchOnDelayUs = 15;

constexpr int kErrBusy = -16;
constexpr int kErrNoDev = -19;
constexpr int kErrInval = -22;
constexpr int kErrTimedOut = -110;

struct UsbssIo {
    void *ctx;
    int (*read)(void *ctx, uint16_t reg, uint8_t *value);
    int (*write)(void *ctx, uint16_t reg, uint8_t value);
    void (*delayUs)(void *ctx, uint32_t us);
};

inline bool isPumpRouted(uint8_t enable, uint8_t select0)
{
    return (enable & kSwitchDpdmMask) == kSwitchDpdmMask &&
           (select0 & kSelectDpdmMask) == kSelectPump;
}

inline int updateBits(const UsbssIo &io, uint16_t reg, uint8_t mask, uint8_t value)
{
    if (mask == 0xff) return io.write(io.ctx, reg, value);
    uint8_t cur = 0;
    const int ret = io.read(io.ctx, reg, &cur);
    if (ret) return ret;
    return io.write(io.ctx, reg, uint8_t((cur & ~mask) | (value & mask)));
}

// wcd939x_usbss_dpdm_switch_fast_charge: refuses pump routing while DisplayPort holds
// the SBU/AUX switch; returning to SoC preserves DP AUX/SBU bits and is idempotent when
// D+/D- are already routed to SoC (never pulsing switches off on a live USB hub).
inline int routeDpdm(const UsbssIo &io, bool pump)
{
    uint8_t enable = 0, select0 = 0;
    int ret = io.read(io.ctx, kSwitchEnable, &enable);
    if (ret) return ret;
    ret = io.read(io.ctx, kSwitchSelect0, &select0);
    if (ret) return ret;
    if (pump) {
        if (enable & kSwitchDpAux) return kErrBusy;
        if (isPumpRouted(enable, select0)) return 0;
        ret = io.write(io.ctx, kSwitchEnable, kSwitchDeviceEnable);
        if (!ret) ret = io.write(io.ctx, kSwitchSelect0, kSelectPump);
        if (!ret) ret = io.write(io.ctx, kSwitchEnable, kSwitchDpdmOn);
        if (!ret) ret = io.write(io.ctx, kUsbSsCntl, kUsbSsUsbModeFull);
        return ret;
    }
    const bool socConnected = (enable & kSwitchDeviceEnable) &&
                              ((enable & kSwitchDpdmMask) == kSwitchDpdmMask) &&
                              ((select0 & kSelectDpdmMask) == kSelectSoc);
    if (socConnected) return 0;
    const uint8_t keepDp = uint8_t(enable & kSwitchDpAux);
    const uint8_t keepSbu = uint8_t(select0 & (kSelectSbuNormal | kSelectSbuReverse));
    ret = io.write(io.ctx, kSwitchEnable, uint8_t(kSwitchDeviceEnable | keepDp));
    if (!ret) ret = io.write(io.ctx, kSwitchSelect0, uint8_t(keepSbu | kSelectSoc));
    if (!ret) ret = io.write(io.ctx, kSwitchEnable, uint8_t(kSwitchDpdmOn | keepDp));
    if (!ret) ret = io.write(io.ctx, kUsbSsCntl, kUsbSsUsbModeFull);
    return ret;
}

// 满电连接纯墙插充电器（DCP/VOOC）时将 D+/D- 与 SoC 物理断开隔离，防止充电器脉冲触发 Windows xHCI 反复弹 Code 43
inline int isolateDpdm(const UsbssIo &io)
{
    uint8_t enable = 0;
    int ret = io.read(io.ctx, kSwitchEnable, &enable);
    if (ret) return ret;
    if (enable & kSwitchDpAux) return 0;
    ret = io.write(io.ctx, kSwitchEnable, kSwitchDeviceEnable);
    if (!ret) ret = io.write(io.ctx, kUsbSsCntl, kUsbSsUsbModeFull);
    return ret;
}

// Best-effort recovery to safe SoC USB-only routing if an I2C transfer fails mid-sequence
// after the switches were opened, so D+/D- are not left disconnected.
inline void rollbackToSocUsb(const UsbssIo &io)
{
    (void)io.write(io.ctx, kSwitchEnable, kSwitchDeviceEnable);
    io.delayUs(io.ctx, kSwitchOffDelayUs);
    (void)updateBits(io, kSwitchSelect1, 0x01, 0);
    (void)io.write(io.ctx, kSwitchSelect0, kSelectSoc);
    (void)updateBits(io, kUsbSsCntl, kUsbSsModeMask, kUsbSsModeUsb);
    (void)io.write(io.ctx, kSwitchEnable, kSwitchDpdmOn);
    io.delayUs(io.ctx, kSwitchOnDelayUs);
}

// wcd939x_usbss_switch_update: switches WCD939x-USBSS between normal USB and DP Alt-Mode.
// Refuses switching with -EBUSY while SUPERVOOC holds D+/D- on the charge pump.
inline int applyDpMode(const UsbssIo &io, bool dp, bool usb, uint8_t orientation, bool supervoocActive)
{
    if (orientation > 1) return kErrInval;

    uint8_t enable = 0, select0 = 0;
    int ret = io.read(io.ctx, kSwitchEnable, &enable);
    if (ret) return ret;
    ret = io.read(io.ctx, kSwitchSelect0, &select0);
    if (ret) return ret;

    const bool pumpHolds = supervoocActive || isPumpRouted(enable, select0);
    if (pumpHolds && (dp || !(enable & kSwitchDpAux))) return kErrBusy;

    const uint8_t nextSelect = uint8_t((usb ? kSelectSoc : 0) |
                                       (dp ? (orientation ? kSelectSbuReverse : kSelectSbuNormal) : 0));
    const uint8_t nextEnable = uint8_t(kSwitchDeviceEnable |
                                       (usb ? kSwitchDpdmMask : 0) |
                                       (dp ? kSwitchDpAux : 0));
    // Short-circuit unchanged notifications (e.g. HPD pulses or UCSI status polls) without opening live switches.
    if (enable == nextEnable && select0 == nextSelect) return 0;

    ret = io.write(io.ctx, kSwitchEnable, kSwitchDeviceEnable);
    if (ret) return ret;

    auto fail = [&](int err) {
        rollbackToSocUsb(io);
        return err;
    };

    if ((ret = io.write(io.ctx, kSwitchSelect0, 0))) return fail(ret);
    if ((ret = updateBits(io, kSwitchSelect1, 0x01, 0))) return fail(ret);
    if ((ret = updateBits(io, kRegSbu1, 0x08, 0x08))) return fail(ret);
    if ((ret = updateBits(io, kRegSbu2, 0x08, 0x08))) return fail(ret);
    if ((ret = updateBits(io, kRegEqualizer1, 0x80, 0))) return fail(ret);
    if ((ret = updateBits(io, kRegAudioFsmStart, 0x01, 0x01))) return fail(ret);
    io.delayUs(io.ctx, kSwitchOffDelayUs);

    if ((ret = updateBits(io, kUsbSsCntl, 0x1fu, kUsbSsUsbModeFull))) return fail(ret);
    if (usb && (ret = updateBits(io, kRegEqualizer1, 0x80, 0x80))) return fail(ret);
    if (dp) {
        if ((ret = updateBits(io, kRegDpCtrl1, 0x07, 0x05))) return fail(ret);
        if ((ret = updateBits(io, kRegDpCtrl0, 0xe0, 0xe0))) return fail(ret);
    }

    if ((ret = io.write(io.ctx, kSwitchSelect0, nextSelect))) return fail(ret);
    if ((ret = io.write(io.ctx, kSwitchEnable, nextEnable))) return fail(ret);
    io.delayUs(io.ctx, kSwitchOnDelayUs);
    return 0;
}

// 1:1 移植自 yzddmr6/onepluspad-2pro-macos v0.16.0 drivers/common/usbss/UsbssSwitch.h:
// 仅切换 SBU1/SBU2 <-> DP AUX，绝不动 D+/D-，避免打断正在工作的 USB 2/3 扩展坞。
// auxMode: 0=off, kSelectSbuNormal(0x40)=正插, kSelectSbuReverse(0x80)=反插。
inline int routeAux(const UsbssIo &io, uint8_t auxMode)
{
    const uint8_t want = uint8_t(auxMode & (kSelectSbuNormal | kSelectSbuReverse));
    uint8_t enable = 0, select0 = 0;
    int ret = io.read(io.ctx, kSwitchEnable, &enable);
    if (!ret) ret = io.read(io.ctx, kSwitchSelect0, &select0);
    if (ret) return ret;
    const uint8_t sbuMask = uint8_t(kSelectSbuNormal | kSelectSbuReverse);
    if ((enable & kSwitchDpAux) == (want ? kSwitchDpAux : 0u) && (select0 & sbuMask) == want) return 0;
    const uint8_t rest = uint8_t((enable & ~kSwitchDpAux) | kSwitchDeviceEnable);
    ret = io.write(io.ctx, kSwitchEnable, rest);
    if (want) {
        if (!ret) ret = updateBits(io, kSwitchSelect1, 0x01, 0);
        if (!ret) ret = updateBits(io, kRegSbu1, 0x08, 0x08);
        if (!ret) ret = updateBits(io, kRegSbu2, 0x08, 0x08);
        if (!ret) ret = updateBits(io, kRegDpCtrl1, 0x07, 0x05);
        if (!ret) ret = updateBits(io, kRegDpCtrl0, 0xe0, 0xe0);
    }
    if (!ret) ret = io.write(io.ctx, kSwitchSelect0, uint8_t((select0 & ~sbuMask) | want));
    if (!ret && want) ret = io.write(io.ctx, kSwitchEnable, uint8_t(rest | kSwitchDpAux));
    return ret;
}

}  // namespace erhaipump::usbss
