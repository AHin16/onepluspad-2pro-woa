/* 一加 Pad 2 Pro (erhai) ADSP PMIC_RTR_ADSP_APPS GLINK 桥接模块
 * 承载 OPLUS BatteryBattmgr + UCSI + ChargeModel + 双 SC8547A 电荷泵安全快充引擎。 */
#include "erhai_batt_bridge.h"
#include "erhai_fastchg.h"

extern VOID ErhaiPushBatterySnapshot(const ERHAI_BATT_SNAPSHOT *Snap);

static ULONG gErhaiExtraIid = 100u;
static ULONGLONG gErhaiLastIntentReqMs = 0;

static BOOLEAN ErhaiPmicSendRaw(PSIA_LINK L, const UCHAR *Data, ULONG Len) {
    SIA_USB *U = &L->Usb;
    ULONG I;
    UCHAR Msg[16 + 600];
    if (!U->Acked || !U->Rcid || Len > 600) return FALSE;
    for (I = 0; I < U->Count && !(U->Free[I] && U->Size[I] >= Len); I++);
    if (I == U->Count) {
        ULONGLONG Now = KeQueryInterruptTime() / 10000;
        if (Now >= gErhaiLastIntentReqMs + 200) {
            gErhaiLastIntentReqMs = Now;
            SiaGlinkCmd(L, GLINK_CMD_RX_INTENT_REQ, SIA_USB_LCID, max(Len, 544u));
        }
        return FALSE;
    }
    *(USHORT UNALIGNED *)(Msg + 0) = GLINK_CMD_TX_DATA;
    *(USHORT UNALIGNED *)(Msg + 2) = SIA_USB_LCID;
    *(ULONG UNALIGNED *)(Msg + 4) = U->Iid[I];
    *(ULONG UNALIGNED *)(Msg + 8) = Len;
    *(ULONG UNALIGNED *)(Msg + 12) = 0;
    RtlCopyMemory(Msg + 16, Data, Len);
    if (SiaGlinkSend(L, Msg, 16 + Len)) {
        U->Free[I] = FALSE;
        return TRUE;
    }
    return FALSE;
}

static VOID ErhaiEmitSnapBridge(const ERHAI_BATT_SNAPSHOT *Snap, PVOID Ctx) {
    PSIA_LINK L = (PSIA_LINK)Ctx;
    if (!Snap || !L) return;
    L->Charge.UsbOnline = Snap->Online;
    L->Charge.OnlineAt = Snap->SampleTimeMs;
    L->Charge.UsbVoltage = Snap->UsbVoltageUv;
    L->Charge.VoltageAt = Snap->SampleTimeMs;
    L->Charge.PackVoltage = Snap->VoltageUv / 1000u;
    L->Charge.PackCurrent = (ULONG)(Snap->CurrentUa / 1000);
    L->Charge.Soc = Snap->CapacityHundredths / 100u;
    L->Charge.Temperature = (ULONG)(2732 + Snap->TempHundredthsC / 10);
    L->Charge.SampleTimeMs = Snap->SampleTimeMs;
    L->Charge.BatteryValid = Snap->Valid != 0;
    QchPublish(&L->Charge);
    if (Snap->Valid) {
        ErhaiPushBatterySnapshot(Snap);
    }
}

static VOID SiaUsbOpen(PSIA_LINK L) {
    const CHAR Name[] = "PMIC_RTR_ADSP_APPS";
    UCHAR M[8 + sizeof(Name)];
    if (!L->VersionReady || L->Usb.Opening) return;
    *(USHORT UNALIGNED *)M = GLINK_CMD_OPEN;
    *(USHORT UNALIGNED *)(M + 2) = SIA_USB_LCID;
    *(ULONG UNALIGNED *)(M + 4) = sizeof(Name);
    RtlCopyMemory(M + 8, Name, sizeof(Name));
    L->Usb.Opening = SiaGlinkSend(L, M, sizeof(M));
}

static VOID SiaUsbGrant(PSIA_LINK L, ULONG Iid, ULONG Size) {
    ULONG M[] = { GLINK_CMD_INTENT | (SIA_USB_LCID << 16), 1, Size, Iid };
    SiaGlinkSend(L, (UCHAR *)M, sizeof(M));
}

static VOID SiaUsbActivate(PSIA_LINK L) {
    SIA_USB *U = &L->Usb;
    if (!L->VersionReady || !U->Rcid || U->Granted) return;
    ErhaiFastChgStart();
    SiaGlinkCmd(L, GLINK_CMD_OPEN_ACK, (USHORT)U->Rcid, 0);
    SiaUsbOpen(L);
    for (ULONG I = 1; I <= 8; I++) SiaUsbGrant(L, I, 1024u);
    U->Granted = TRUE;
    SiaGlinkCmd(L, GLINK_CMD_RX_INTENT_REQ, SIA_USB_LCID, 544u);
}

static VOID SiaUsbResetPeer(SIA_USB *U) {
    RtlZeroMemory(U, sizeof(*U));
    ErhaiFastChgOnLinkReset(FALSE);
}

static BOOLEAN SiaUsbHandle(PSIA_LINK L, USHORT Cmd, USHORT P1, ULONG P2, ULONG Tail, const ULONG *Frame) {
    SIA_USB *U = &L->Usb;
    UCHAR Data[64];
    if (Cmd == GLINK_CMD_OPEN) {
        RtlZeroMemory(Data, sizeof(Data));
        SiaFifoRead(L, Tail + 8, Data, min(P2 & 0xffff, 63u));
        if (strcmp((CHAR *)Data, "PMIC_RTR_ADSP_APPS")) return FALSE;
        if (U->Rcid) SiaUsbResetPeer(U);
        U->Rcid = P1;
        SiaUsbActivate(L);
        return TRUE;
    }
    if (Cmd == GLINK_CMD_OPEN_ACK && P1 == SIA_USB_LCID) {
        U->Acked = TRUE;
        SiaGlinkCmd(L, GLINK_CMD_RX_INTENT_REQ, SIA_USB_LCID, 544u);
        return TRUE;
    }
    if (Cmd == GLINK_CMD_CLOSE_ACK && P1 == SIA_USB_LCID) {
        U->Acked = FALSE;
        ErhaiFastChgOnLinkReset(FALSE);
        return TRUE;
    }
    if (!U->Rcid || P1 != U->Rcid) return FALSE;
    if (Cmd == GLINK_CMD_INTENT) {
        for (ULONG I = 0; I < P2; I++) {
            SiaFifoRead(L, Tail + 8 + I * 8, Data, 8);
            ULONG Size = *(ULONG UNALIGNED *)Data, Iid = *(ULONG UNALIGNED *)(Data + 4), J;
            for (J = 0; J < U->Count && U->Iid[J] != Iid; J++);
            if (J < SIA_USB_INTENTS) {
                U->Iid[J] = Iid; U->Size[J] = Size; U->Free[J] = TRUE;
                U->Count = max(U->Count, J + 1);
            }
        }
        return TRUE;
    }
    if (Cmd == GLINK_CMD_RX_DONE || Cmd == GLINK_CMD_RX_DONE_REUSE) {
        for (ULONG I = 0; I < U->Count; I++) {
            if (U->Iid[I] == P2) {
                U->Free[I] = (Cmd == GLINK_CMD_RX_DONE_REUSE);
                if (!U->Free[I]) U->Size[I] = 0;
                break;
            }
        }
        return TRUE;
    }
    if (Cmd == GLINK_CMD_RX_INTENT_REQ) {
        BOOLEAN Ok = (P2 <= 1024u);
        SiaGlinkCmd(L, GLINK_CMD_INTENT_REQ_ACK, SIA_USB_LCID, Ok ? 1u : 0u);
        if (Ok) SiaUsbGrant(L, gErhaiExtraIid++, max(P2, 1024u));
        return TRUE;
    }
    if (Cmd == GLINK_CMD_TX_DATA || Cmd == GLINK_CMD_TX_DATA_CONT) {
        if (Cmd == GLINK_CMD_TX_DATA && !Frame[1] && Frame[0] <= 1024u) {
            static UCHAR gPbmPayload[1024];
            SiaFifoRead(L, Tail + 16, gPbmPayload, Frame[0]);
            ErhaiFastChgOnRx(gPbmPayload, Frame[0]);
        }
        if (!Frame[1]) SiaGlinkCmd(L, GLINK_CMD_RX_DONE_REUSE, SIA_USB_LCID, P2);
        return TRUE;
    }
    if (Cmd == GLINK_CMD_CLOSE) {
        SiaGlinkCmd(L, GLINK_CMD_CLOSE_ACK, P1, 0);
        SiaUsbResetPeer(U);
        return TRUE;
    }
    return FALSE;
}

static VOID SiaUsbPoll(PSIA_LINK L) {
    SIA_USB *U = &L->Usb;
    static UCHAR TxPending[600];
    static ULONG TxPendingLen = 0;
    SiaUsbOpen(L);
    SiaUsbActivate(L);
    BOOLEAN Ready = (U->Acked && U->Rcid && U->Count) ? TRUE : FALSE;
    ErhaiFastChgTick(Ready, ErhaiEmitSnapBridge, L);
    if (!Ready) {
        TxPendingLen = 0;
        return;
    }
    for (ULONG n = 0; n < 8; n++) {
        if (!TxPendingLen) {
            TxPendingLen = ErhaiFastChgPopTx(TxPending, sizeof(TxPending));
            if (!TxPendingLen) break;
        }
        if (!ErhaiPmicSendRaw(L, TxPending, TxPendingLen)) {
            break; /* 保留本帧待下次有空闲 TX Intent 再发 */
        }
        TxPendingLen = 0;
    }
}

/* 驱动停止或卸载时：立即安全关闭电荷泵并归还 D+/D- 开关 */
static VOID QchScRelease(PSIA_LINK L) {
    UNREFERENCED_PARAMETER(L);
    ErhaiFastChgStop();
}
static VOID QchOff(PSIA_LINK L) {
    UNREFERENCED_PARAMETER(L);
    ErhaiFastChgStop();
}
