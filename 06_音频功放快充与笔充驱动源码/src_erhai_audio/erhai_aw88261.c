/* 一加 Pad 2 Pro (erhai) 6 颗 Awinic AW88261 功放驱动（驱动全部 8 个物理扬声器）
 * 硬件映射（来自实机 erhai_live.dtb 与原厂 mixer_paths.xml）：
 *   I2C Bus 0 (GPIO 72 SDA / GPIO 73 SCL): 0x34=Amp3, 0x35=Amp1, 0x36=Amp5
 *   I2C Bus 1 (GPIO 80 SDA / GPIO 81 SCL): 0x34=Amp0, 0x35=Amp2, 0x36=Amp6
 *   TDM 引脚: GPIO 121..124 (8 时隙 × 32-bit @ 48 kHz = 12.288 MHz)
 * 注意：I2C Hub 0 同时挂载背光等设备，仅在 I2C 传输期间临时复用 GPIO 72/73/80/81，传输完成立刻恢复原 pinmux。
 */
#include <ntifs.h>
#include "ar/ErhaiAudioBoard.h"
#include "ar/AwRegisters.h"
#include "ar/AwProfile.h"

typedef struct _ERHAI_PIN {
    PUCHAR Reg;
    ULONG  Ctl;
    ULONG  Io;
    BOOLEAN Mapped;
} ERHAI_PIN;

typedef struct _ERHAI_BUS {
    ERHAI_PIN Sda;
    ERHAI_PIN Scl;
} ERHAI_BUS;

static ERHAI_BUS gBus[2];
static ERHAI_PIN gTdm[4];
static BOOLEAN gForcePwm[6];
static BOOLEAN gBusMuxed = FALSE;
static BOOLEAN gTdmEnabled = FALSE;
static ULONG gIdentified = 0;

static __inline ULONG PinRd(ERHAI_PIN *p, ULONG off) {
    return READ_REGISTER_ULONG((volatile ULONG *)(p->Reg + off));
}
static __inline VOID PinWr(ERHAI_PIN *p, ULONG off, ULONG val) {
    WRITE_REGISTER_ULONG((volatile ULONG *)(p->Reg + off), val);
}

static VOID AwSleepMs(ULONG ms) {
    LARGE_INTEGER it;
    it.QuadPart = -10000LL * (LONGLONG)ms;
    KeDelayExecutionThread(KernelMode, FALSE, &it);
}

static VOID AwDelayUs(ULONG us) {
    KeStallExecutionProcessor(us);
}

static BOOLEAN PinForeign(ULONG ctl) {
    return ((ctl & (1u << 11)) != 0) && ((ctl & (1u << 12)) == 0);
}

static ULONG I2cCtl(ULONG found, BOOLEAN low) {
    return (found & ~0x23fu) | 3u | (low ? 0x200u : 0u);
}

static BOOLEAN MapPin(ERHAI_PIN *pin, ULONG number) {
    PHYSICAL_ADDRESS phys;
    if (pin->Mapped) return TRUE;
    phys.QuadPart = (LONGLONG)ERHAI_AUDIO_TLMM + (LONGLONG)number * 0x1000LL;
    pin->Reg = (PUCHAR)MmMapIoSpaceEx(phys, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!pin->Reg) return FALSE;
    pin->Ctl = PinRd(pin, 0);
    pin->Io = PinRd(pin, 4);
    if (PinForeign(pin->Ctl)) {
        MmUnmapIoSpace(pin->Reg, 0x1000);
        pin->Reg = NULL;
        return FALSE;
    }
    pin->Mapped = TRUE;
    return TRUE;
}

static VOID RestorePin(ERHAI_PIN *pin) {
    if (!pin->Mapped) return;
    PinWr(pin, 4, pin->Io & 2u);
    PinWr(pin, 0, pin->Ctl);
    MmUnmapIoSpace(pin->Reg, 0x1000);
    pin->Reg = NULL;
    pin->Mapped = FALSE;
}

static VOID SetLine(ERHAI_PIN *pin, BOOLEAN releaseHigh) {
    PinWr(pin, 0, I2cCtl(pin->Ctl, !releaseHigh));
}

static BOOLEAN ReadLine(ERHAI_PIN *pin) {
    return (PinRd(pin, 4) & 1u) != 0;
}

static VOID EnsureMuxed(VOID) {
    if (gBusMuxed) return;
    for (ULONG i = 0; i < 2; i++) {
        PinWr(&gBus[i].Sda, 4, 0);
        PinWr(&gBus[i].Scl, 4, 0);
        SetLine(&gBus[i].Sda, TRUE);
        SetLine(&gBus[i].Scl, TRUE);
    }
    gBusMuxed = TRUE;
    AwDelayUs(12);
}

static VOID FinishBurst(VOID) {
    if (!gBusMuxed) return;
    for (ULONG i = 0; i < 2; i++) {
        if (gBus[i].Sda.Mapped) {
            PinWr(&gBus[i].Sda, 4, gBus[i].Sda.Io & 2u);
            PinWr(&gBus[i].Sda, 0, gBus[i].Sda.Ctl);
        }
        if (gBus[i].Scl.Mapped) {
            PinWr(&gBus[i].Scl, 4, gBus[i].Scl.Io & 2u);
            PinWr(&gBus[i].Scl, 0, gBus[i].Scl.Ctl);
        }
    }
    gBusMuxed = FALSE;
}

/* ---- 软件开漏 Bit-Bang I2C (3 us 半周期 ≈ 160 kHz，支持时钟延展) ---- */
static BOOLEAN SclHigh(ERHAI_BUS *b) {
    SetLine(&b->Scl, TRUE);
    for (ULONG waited = 0; !ReadLine(&b->Scl); waited += 5) {
        if (waited >= 2000) return FALSE;
        AwDelayUs(5);
    }
    return TRUE;
}

static VOID I2cStop(ERHAI_BUS *b) {
    SetLine(&b->Sda, FALSE);
    AwDelayUs(3);
    SclHigh(b);
    AwDelayUs(3);
    SetLine(&b->Sda, TRUE);
    AwDelayUs(3);
}

static BOOLEAN I2cRecover(ERHAI_BUS *b) {
    SetLine(&b->Sda, TRUE);
    for (ULONG i = 0; i < 9 && !ReadLine(&b->Sda); i++) {
        SetLine(&b->Scl, FALSE);
        AwDelayUs(3);
        if (!SclHigh(b)) return FALSE;
        AwDelayUs(3);
    }
    I2cStop(b);
    return ReadLine(&b->Sda) && ReadLine(&b->Scl);
}

static BOOLEAN I2cStart(ERHAI_BUS *b) {
    SetLine(&b->Sda, TRUE);
    AwDelayUs(3);
    if (!SclHigh(b)) return FALSE;
    AwDelayUs(3);
    if (!ReadLine(&b->Sda)) return FALSE;
    SetLine(&b->Sda, FALSE);
    AwDelayUs(3);
    SetLine(&b->Scl, FALSE);
    AwDelayUs(3);
    return TRUE;
}

static BOOLEAN I2cBit(ERHAI_BUS *b, BOOLEAN release, BOOLEAN *ok) {
    SetLine(&b->Sda, release);
    AwDelayUs(3);
    if (!SclHigh(b)) { *ok = FALSE; return FALSE; }
    AwDelayUs(3);
    BOOLEAN lvl = ReadLine(&b->Sda);
    SetLine(&b->Scl, FALSE);
    return lvl;
}

static BOOLEAN I2cWriteByte(ERHAI_BUS *b, UCHAR byte) {
    BOOLEAN ok = TRUE;
    for (int i = 7; i >= 0; --i) {
        I2cBit(b, ((byte >> i) & 1) != 0, &ok);
        if (!ok) return FALSE;
    }
    BOOLEAN nack = I2cBit(b, TRUE, &ok);
    return ok && !nack;
}

static BOOLEAN I2cReadByte(ERHAI_BUS *b, UCHAR *out, BOOLEAN ack) {
    BOOLEAN ok = TRUE;
    UCHAR v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (UCHAR)((v << 1) | (I2cBit(b, TRUE, &ok) ? 1 : 0));
        if (!ok) return FALSE;
    }
    I2cBit(b, !ack, &ok);
    *out = v;
    return ok;
}

static BOOLEAN I2cXfer(ERHAI_BUS *b, UCHAR addr, const UCHAR *w, ULONG wn, UCHAR *r, ULONG rn) {
    BOOLEAN ok = TRUE;
    if ((!ReadLine(&b->Sda) || !ReadLine(&b->Scl)) && !I2cRecover(b)) return FALSE;
    if (wn || !rn) {
        if (!I2cStart(b)) { ok = FALSE; goto end; }
        if (!I2cWriteByte(b, (UCHAR)(addr << 1))) { ok = FALSE; goto end; }
        for (ULONG i = 0; i < wn; i++) {
            if (!I2cWriteByte(b, w[i])) { ok = FALSE; goto end; }
        }
    }
    if (rn) {
        if (!I2cStart(b)) { ok = FALSE; goto end; }
        if (!I2cWriteByte(b, (UCHAR)((addr << 1) | 1))) { ok = FALSE; goto end; }
        for (ULONG i = 0; i < rn; i++) {
            if (!I2cReadByte(b, &r[i], i + 1 < rn)) { ok = FALSE; goto end; }
        }
    }
end:
    I2cStop(b);
    AwDelayUs(10);
    return ok;
}

/* ---- AW88261 寄存器读写与校准配置 ---- */
static BOOLEAN AwRead(ULONG n, ULONG reg, ULONG *val) {
    EnsureMuxed();
    UCHAR cmd = (UCHAR)reg;
    UCHAR bytes[2] = {0, 0};
    if (!I2cXfer(&gBus[n / 3], (UCHAR)(0x34 + (n % 3)), &cmd, 1, bytes, 2)) return FALSE;
    *val = ((ULONG)bytes[0] << 8) | bytes[1];
    return TRUE;
}

static BOOLEAN AwWrite(ULONG n, ULONG reg, ULONG val) {
    EnsureMuxed();
    UCHAR bytes[3] = { (UCHAR)reg, (UCHAR)(val >> 8), (UCHAR)val };
    return I2cXfer(&gBus[n / 3], (UCHAR)(0x34 + (n % 3)), bytes, 3, NULL, 0);
}

static BOOLEAN AwUpdate(ULONG n, ULONG reg, ULONG keep, ULONG val) {
    ULONG cur = 0;
    return AwRead(n, reg, &cur) && AwWrite(n, reg, (cur & keep) | val);
}

static LONG Signed10(ULONG v) {
    return (LONG)(v & 0x1ffu) - (LONG)(v & 0x200u);
}

static BOOLEAN AwPreset(ULONG n) {
    ULONG dbg = 0;
    ULONG ch = erhai_amp_channels[n];
    ULONG count = (ULONG)(sizeof(profile[0]) / sizeof(profile[0][0]));
    for (ULONG i = 0; i < count; i++) {
        ULONG reg = profile[ch][i].reg;
        ULONG val = profile[ch][i].value;
        switch (reg) {
        case AW88261_VSNTM1_REG: continue;
        case AW88261_SYSCTRL_REG: val |= 0x4103u; break;
        case AW88261_I2SCTRL3_REG: val &= AW88261_I2STXEN_MASK; break;
        case AW88261_DBGCTRL_REG: dbg = val; break;
        default: break;
        }
        if (!AwWrite(n, reg, val)) return FALSE;
    }
    ULONG hi = 0, lo = 0, vhi = 0, vlo = 0;
    if (!AwRead(n, AW88261_EFRH4_REG, &hi) || !AwRead(n, AW88261_EFRL4_REG, &lo) ||
        !AwRead(n, AW88261_EFRH3_REG, &vhi) || !AwRead(n, AW88261_EFRL3_REG, &vlo)) return FALSE;
    gForcePwm[n] = ((((dbg & AW88261_OR_VALUE) ? (vhi | vlo) : (vhi & vlo)) & ~AW88261_TEMH_MASK) == 0);
    LONG iVal = 1000 + Signed10(hi & lo);
    LONG vVal = 1000 + Signed10(vhi & vlo);
    if (vVal == 0) return FALSE;
    return AwWrite(n, AW88261_VSNTM1_REG, (ULONG)(8192 * iVal / vVal));
}

static BOOLEAN AwConfigureTdm(ULONG n) {
    ULONG ch = erhai_amp_channels[n];
    return AwUpdate(n, AW88261_I2SCTRL2_REG,
            AW88261_SLOT_NUM_MASK & AW88261_I2S_TX_SLOTVLD_MASK &
            AW88261_I2S_RXL_SLOTVLD_MASK & AW88261_I2S_RXR_SLOTVLD_MASK,
            AW88261_SLOT_NUM_TDM8S_VALUE |
            (ch << AW88261_I2S_TX_SLOTVLD_START_BIT) |
            (ch << AW88261_I2S_RXL_SLOTVLD_START_BIT) |
            (ch << AW88261_I2S_RXR_SLOTVLD_START_BIT)) &&
        AwUpdate(n, AW88261_PLLCTRL1_REG, AW88261_CCO_MUX_MASK, AW88261_CCO_MUX_BYPASS_VALUE) &&
        AwUpdate(n, AW88261_I2SCTRL1_REG,
            AW88261_I2SSR_MASK & AW88261_I2SBCK_MASK & AW88261_I2SFS_MASK & AW88261_I2SMD_MASK,
            AW88261_I2SSR_48KHZ_VALUE | AW88261_I2SBCK_64FS_VALUE |
            AW88261_I2SFS_32_BITS_VALUE | AW88261_I2SMD_MSB_JUSTIFIED_VALUE) &&
        AwUpdate(n, AW88261_SYSCTRL_REG, AW88261_BCKINV_MASK, AW88261_BCKINV_INVERTED_VALUE);
}

static BOOLEAN AwBoost(ULONG n) {
    if (!gForcePwm[n]) return TRUE;
    return AwUpdate(n, AW88261_BSTCTRL3_REG, AW88261_FORCE_PWM_MASK, AW88261_FORCE_PWM_FORCEMINUS_PWM_VALUE) &&
        AwUpdate(n, AW88261_BSTCTRL5_REG, AW88261_BST_OS_WIDTH_MASK, AW88261_BST_OS_WIDTH_50NS_VALUE) &&
        AwUpdate(n, AW88261_BSTCTRL6_REG, AW88261_BST_LOOPR_MASK, AW88261_BST_LOOPR_340K_VALUE) &&
        AwUpdate(n, AW88261_BSTCTRL7_REG, AW88261_RSQN_DLY_MASK, AW88261_RSQN_DLY_35NS_VALUE) &&
        AwUpdate(n, AW88261_BSTCTRL8_REG, AW88261_BURST_SSMODE_MASK, AW88261_BURST_SSMODE_FAST_VALUE) &&
        AwUpdate(n, AW88261_BSTCTRL9_REG, AW88261_BST_BURST_MASK, AW88261_BST_BURST_30MA_VALUE);
}

static BOOLEAN AwStatus(ULONG n, BOOLEAN settling) {
    ULONG val = 0;
    for (ULONG i = 0; i < (settling ? 10u : 1u); i++) {
        if (!AwRead(n, AW88261_SYSST_REG, &val)) return FALSE;
        if (val & ((1u << 14) | (1u << 11) | (1u << 3) | (1u << 1))) break;
        if ((val & (AW88261_BIT_PLL_CHECK | (1u << 5))) == AW88261_BIT_PLL_CHECK) return TRUE;
        if (settling) AwSleepMs(2);
    }
    return FALSE;
}

BOOLEAN ErhaiTdmPins(BOOLEAN enable) {
    if (!enable) {
        for (ULONG i = 0; i < 4; i++) RestorePin(&gTdm[i]);
        gTdmEnabled = FALSE;
        return TRUE;
    }
    if (gTdmEnabled) return TRUE;
    for (ULONG i = 0; i < 4; i++) {
        if (!MapPin(&gTdm[i], erhai_tdm_pins[i])) {
            ErhaiTdmPins(FALSE);
            return FALSE;
        }
        ULONG cfg = (gTdm[i].Ctl & ~0x3ffu) | (2u << 6) | (1u << 2) | (i == 3 ? 1u : 0u);
        PinWr(&gTdm[i], 0, cfg);
        if (PinRd(&gTdm[i], 0) != cfg) {
            ErhaiTdmPins(FALSE);
            return FALSE;
        }
    }
    gTdmEnabled = TRUE;
    return TRUE;
}

int ErhaiAmpsOff(void *ctx) {
    UNREFERENCED_PARAMETER(ctx);
    BOOLEAN ok = TRUE;
    for (ULONG n = 0; n < gIdentified; n++) {
        BOOLEAN muted = AwUpdate(n, AW88261_SYSCTRL_REG, ~0x4100u, 0x4100u);
        BOOLEAN fb = AwUpdate(n, AW88261_I2SCTRL3_REG, AW88261_I2STXEN_MASK, 0);
        AwSleepMs(1);
        BOOLEAN off = AwUpdate(n, AW88261_SYSCTRL_REG, ~3u, 3u);
        ok = ok && muted && fb && off;
    }
    FinishBurst();
    return ok ? 0 : -1;
}

NTSTATUS ErhaiAmpsProbe(VOID) {
    BOOLEAN programmed = FALSE;
    if (gIdentified == 6) return STATUS_SUCCESS;
    for (ULONG i = 0; i < 2; i++) {
        if (!MapPin(&gBus[i].Sda, erhai_i2c_pins[2 * i]) ||
            !MapPin(&gBus[i].Scl, erhai_i2c_pins[2 * i + 1])) goto failed;
    }
    gIdentified = 0;
    for (ULONG n = 0; n < 6; n++) {
        ULONG id = 0;
        if (!AwRead(n, AW88261_ID_REG, &id) || id != 0x2113u) goto failed;
        gIdentified++;
    }
    programmed = TRUE;
    for (ULONG n = 0; n < 6; n++) {
        if (!AwWrite(n, AW88261_ID_REG, AW88261_SOFT_RESET_VALUE)) goto failed;
        AwSleepMs(2);
        if (!AwPreset(n)) goto failed;
    }
    FinishBurst();
    return STATUS_SUCCESS;
failed:
    if (programmed) ErhaiAmpsOff(NULL);
    FinishBurst();
    for (ULONG i = 0; i < 2; i++) {
        RestorePin(&gBus[i].Sda);
        RestorePin(&gBus[i].Scl);
    }
    gIdentified = 0;
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

int ErhaiAmpsOn(void *ctx) {
    UNREFERENCED_PARAMETER(ctx);
    if (gIdentified != 6) return -1;
    for (ULONG n = 0; n < gIdentified; n++) {
        if (!AwUpdate(n, AW88261_SYSCTRL_REG, ~1u, 0)) goto fail;
        AwSleepMs(2);
        if (!AwConfigureTdm(n) || !AwStatus(n, TRUE) ||
            !AwUpdate(n, AW88261_SYSCTRL_REG, ~2u, 0)) goto fail;
        AwSleepMs(1);
        if (!AwStatus(n, TRUE) || !AwBoost(n) ||
            !AwUpdate(n, AW88261_I2SCTRL3_REG, AW88261_I2STXEN_MASK, AW88261_I2STXEN_ENABLE_VALUE)) goto fail;
    }
    for (ULONG n = 0; n < gIdentified; n++) {
        if (!AwUpdate(n, AW88261_SYSCTRL_REG, ~0x4100u, 0)) goto fail;
    }
    FinishBurst();
    return 0;
fail:
    ErhaiAmpsOff(NULL);
    return -1;
}

BOOLEAN ErhaiAmpsHealthy(VOID) {
    BOOLEAN ok = (gIdentified == 6);
    for (ULONG n = 0; ok && n < gIdentified; n++) {
        if (!AwStatus(n, FALSE)) ok = FALSE;
    }
    FinishBurst();
    return ok;
}

VOID ErhaiAmpsCleanup(VOID) {
    if (gIdentified) ErhaiAmpsOff(NULL);
    FinishBurst();
    for (ULONG i = 0; i < 2; i++) {
        RestorePin(&gBus[i].Sda);
        RestorePin(&gBus[i].Scl);
    }
    gIdentified = 0;
    ErhaiTdmPins(FALSE);
}
