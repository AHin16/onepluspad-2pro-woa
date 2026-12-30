static BOOLEAN UsbClockByte(PUCHAR Base,UCHAR Address,BOOLEAN Write,UCHAR *Value)
{
    KIRQL OldIrql;
    BOOLEAN Ok=FALSE;
    if(!Base||!Value)return FALSE;
    KeRaiseIrql(DISPATCH_LEVEL,&OldIrql);
    KeMemoryBarrier();
    if(Write)SiaWrite32(Base,0x10,*Value);
    KeMemoryBarrier();
    SiaWrite32(Base,0,((Write?0u:1u)<<27)|((ULONG)Address<<4));
    KeMemoryBarrier();
    for(ULONG I=0;I<1000;I++){
        ULONG Status=SiaRead32(Base,8);
        if(Status&1){
            if(!(Status&14)){
                if(!Write)*Value=(UCHAR)SiaRead32(Base,0x18);
                Ok=TRUE;
            }
            break;
        }
        KeStallExecutionProcessor(1);
    }
    KeLowerIrql(OldIrql);
    return Ok;
}
static BOOLEAN UsbClockMap(PSIA_DEVICE Dev)
{
    PHYSICAL_ADDRESS P;P.QuadPart=0x0c400000;
    PUCHAR Core=MmMapIoSpaceEx(P,0x3000,PAGE_READWRITE|PAGE_NOCACHE);
    P.QuadPart=0x0c42d000;PUCHAR Owners=MmMapIoSpaceEx(P,0x1000,PAGE_READWRITE|PAGE_NOCACHE);
    ULONG Apid=MAXULONG;
    if(Core&&Owners){
        ULONG Version=SiaRead32(Core,0),Count=SiaRead32(Core,4)&0x7ff;
        if(Version>=0x70000000&&Version<0x80000000&&Count<=1024)
            for(ULONG I=0;I<Count;I++)if(((SiaRead32(Core,0x2000+I*4)>>8)&0xfff)==0x7fd&&!(SiaRead32(Owners,I*4)&7)){Apid=I;break;}
    }
    if(Core)MmUnmapIoSpace(Core,0x3000);if(Owners)MmUnmapIoSpace(Owners,0x1000);
    if(Apid==MAXULONG)return FALSE;
    P.QuadPart=0x0c440000+0x20ull*Apid;Dev->UsbRead=MmMapIoSpaceEx(P,0x20,PAGE_READWRITE|PAGE_NOCACHE);
    P.QuadPart=0x0c500000+0x1000ull*Apid;Dev->UsbWrite=MmMapIoSpaceEx(P,0x20,PAGE_READWRITE|PAGE_NOCACHE);
    if(Dev->UsbRead&&Dev->UsbWrite)return TRUE;
    if(Dev->UsbRead)MmUnmapIoSpace(Dev->UsbRead,0x20);if(Dev->UsbWrite)MmUnmapIoSpace(Dev->UsbWrite,0x20);
    Dev->UsbRead=Dev->UsbWrite=NULL;return FALSE;
}
static VOID UsbDwc3Map(PSIA_DEVICE Dev)
{
    PHYSICAL_ADDRESS P;
    if(!Dev->UsbUclk){
        P.QuadPart=0x00139000ull;
        Dev->UsbUclk=MmMapIoSpaceEx(P,0x100,PAGE_READWRITE|PAGE_NOCACHE);
    }
    if(!Dev->UsbXhci){
        P.QuadPart=0x0A600000ull;
        Dev->UsbXhci=MmMapIoSpaceEx(P,0x600,PAGE_READWRITE|PAGE_NOCACHE);
    }
    if(!Dev->UsbDwc3){
        P.QuadPart=0x0A60C100ull;
        Dev->UsbDwc3=MmMapIoSpaceEx(P,0x200,PAGE_READWRITE|PAGE_NOCACHE);
    }
}
static volatile LONG gUsbHostPortLive = 0;
static volatile LONG64 gUsbHostPedSeenMs = 0;
static ULONGLONG gUsbLastSoftResetAt = 0;
static ULONGLONG gUsbStuckSinceMs = 0;
static BOOLEAN   gUsbStuckRetried = FALSE;
static ULONGLONG gUsbDockDeadSinceMs = 0;
static ULONGLONG gUsbDockLastRetryMs = 0;
static ULONGLONG gUsbPortLiveSinceMs = 0;
static ULONG     gUsbDockRetryCount = 0;
static ULONG     gUsbSpmiGlitches = 0;
static UCHAR     gUsbLastBad08 = 0, gUsbLastBadE8 = 0, gUsbLastBadED = 0;

BOOLEAN SiaUsbHostPortLive(VOID)
{
    if (InterlockedCompareExchange(&gUsbHostPortLive, 0, 0) != 0) return TRUE;
    LONG64 lastMs = InterlockedCompareExchange64(&gUsbHostPedSeenMs, 0, 0);
    if (lastMs > 0) {
        ULONGLONG now = KeQueryInterruptTime() / 10000;
        if (now >= (ULONGLONG)lastMs && (now - (ULONGLONG)lastMs) < 5000ull) return TRUE;
    }
    return FALSE;
}

static BOOLEAN UsbRepeaterSoftReset(PSIA_DEVICE Dev, UCHAR *Reg08, UCHAR *Reg46, UCHAR *RegE8, UCHAR *RegED)
{
    static const UCHAR TuneRegs[4] = {0x51, 0x53, 0x54, 0x57};
    static const UCHAR TuneVals[4] = {0x0b, 0x07, 0x04, 0x03};
    UCHAR TargetE8 = Dev->UsbClock ? Dev->UsbClockSaved[0] : 0x40u;
    UCHAR TargetED = Dev->UsbClock ? Dev->UsbClockSaved[1] : 0x40u;
    UCHAR OffVal = (UCHAR)(*Reg46 & ~0x80u);
    UCHAR OnVal = (UCHAR)(*Reg46 | 0x80u);
    if (!Dev->UsbWrite || !UsbClockByte(Dev->UsbWrite, 0x46, TRUE, &OffVal)) return FALSE;
    KeStallExecutionProcessor(1000);
    if (!UsbClockByte(Dev->UsbWrite, 0x46, TRUE, &OnVal)) return FALSE;
    *Reg46 = OnVal;
    for (ULONG I = 0; I < 4; I++) {
        UCHAR V = TuneVals[I];
        UsbClockByte(Dev->UsbWrite, TuneRegs[I], TRUE, &V);
    }
    if (UsbClockByte(Dev->UsbWrite, 0xe8, TRUE, &TargetE8)) *RegE8 = TargetE8;
    if (UsbClockByte(Dev->UsbWrite, 0xed, TRUE, &TargetED)) *RegED = TargetED;
    if (Dev->UsbRead) {
        for (ULONG W = 0; W < 50; W++) {
            if (UsbClockByte(Dev->UsbRead, 0x08, FALSE, Reg08) && (*Reg08 & 0x80u)) break;
            KeStallExecutionProcessor(100);
        }
    }
    return TRUE;
}

static VOID UsbClockPoll(PSIA_DEVICE Dev,BOOLEAN Host)
{
    ULONGLONG Now=KeQueryInterruptTime()/10000;
    if(Now<Dev->UsbClockAt)return;
    Dev->UsbClockAt=Now+500;

    /* 0. 先采样 SM8750 DWC3 / xHCI 根端口在线态（USB2 P1 / USB3 P2 的 CCS=1 && PED=1），
          供 PMIH0108 防误重置与快充模块 WCD9395 D+/D- 墙插隔离防误切共享 */
    ULONG ClkOk=0,Gctl=0,G2=0,G3=0,Guctl1=0,Usbsts=0,P1sc=0,P1pmsc=0,P2sc=0,Op=0;
    BOOLEAN PortActive=FALSE;
    UsbDwc3Map(Dev);
    if(Dev->UsbUclk&&Dev->UsbDwc3&&Dev->UsbXhci){
        ULONG Pwup=(SiaRead32(Dev->UsbUclk,0x08)>>16)&1u;
        ULONG Chlt=(SiaRead32(Dev->UsbUclk,0x18)>>31)&1u;
        ULONG Ahlt=(SiaRead32(Dev->UsbUclk,0x8C)>>31)&1u;
        if(Pwup&&!Chlt&&!Ahlt){
            ClkOk=1;
            Op=SiaRead32(Dev->UsbXhci,0)&0xFFu;
            if(Op>=0x20u&&Op<=0x100u){
                Usbsts=SiaRead32(Dev->UsbXhci,Op+4u);
                P1sc=SiaRead32(Dev->UsbXhci,Op+0x400u);
                P1pmsc=SiaRead32(Dev->UsbXhci,Op+0x404u);
                P2sc=SiaRead32(Dev->UsbXhci,Op+0x410u);
                PortActive=(((P1sc&3u)==3u)||((P2sc&3u)==3u))?TRUE:FALSE;
            }
        }
    }
    InterlockedExchange(&gUsbHostPortLive, PortActive?1:0);
    if(PortActive)InterlockedExchange64(&gUsbHostPedSeenMs, (LONG64)Now);

    if(!Host)return;

    BOOLEAN Fixed=FALSE;
    UCHAR Reg08=0,Reg46=0,RegE8=0,RegED=0;
    BOOLEAN SpmiOk=FALSE;

    /* 1. 守护 PMIH0108 (SID 7 @ 0xFD00) eUSB2 Repeater 使能、板级调优与 19.2MHz Host 参考时钟 */
    if(Dev->UsbRead||UsbClockMap(Dev)){
        SpmiOk=UsbClockByte(Dev->UsbRead,0x08,FALSE,&Reg08)&&
               UsbClockByte(Dev->UsbRead,0x46,FALSE,&Reg46)&&
               UsbClockByte(Dev->UsbRead,0xe8,FALSE,&RegE8)&&
               UsbClockByte(Dev->UsbRead,0xed,FALSE,&RegED);
        if(SpmiOk){
            static const UCHAR TuneRegs[4]={0x51,0x53,0x54,0x57};
            static const UCHAR TuneVals[4]={0x0b,0x07,0x04,0x03};
            BOOLEAN ForceDirty=(((RegE8&~RegED)!=0u)||((RegE8&~0x41u)!=0u));
            BOOLEAN ClockMissing=(!(RegE8&0x40u)||!(RegED&0x40u));
            BOOLEAN RepeaterReady=((Reg08&0x80u)!=0u);
            BOOLEAN AnyBad=(!RepeaterReady || ForceDirty || ClockMissing || !(Reg46&0x80u));
            if(AnyBad){
                UCHAR First08=Reg08,FirstE8=RegE8,FirstED=RegED;
                KeStallExecutionProcessor(200);
                SpmiOk=UsbClockByte(Dev->UsbRead,0x08,FALSE,&Reg08)&&
                       UsbClockByte(Dev->UsbRead,0x46,FALSE,&Reg46)&&
                       UsbClockByte(Dev->UsbRead,0xe8,FALSE,&RegE8)&&
                       UsbClockByte(Dev->UsbRead,0xed,FALSE,&RegED);
                if(SpmiOk){
                    ForceDirty=(((RegE8&~RegED)!=0u)||((RegE8&~0x41u)!=0u));
                    ClockMissing=(!(RegE8&0x40u)||!(RegED&0x40u));
                    RepeaterReady=((Reg08&0x80u)!=0u);
                    AnyBad=(!RepeaterReady || ForceDirty || ClockMissing || !(Reg46&0x80u));
                    if(!AnyBad){
                        gUsbLastBad08=First08;gUsbLastBadE8=FirstE8;gUsbLastBadED=FirstED;
                        gUsbSpmiGlitches++;
                    } else {
                        gUsbLastBad08=Reg08;gUsbLastBadE8=RegE8;gUsbLastBadED=RegED;
                    }
                }
            }
            if(SpmiOk){
                if(!Dev->UsbClock && !ForceDirty && !ClockMissing){
                    Dev->UsbClockSaved[0]=RegE8;Dev->UsbClockSaved[1]=RegED;
                    Dev->UsbClock=TRUE;
                }
                UCHAR TargetE8=Dev->UsbClock?Dev->UsbClockSaved[0]:0x40u;
                UCHAR TargetED=Dev->UsbClock?Dev->UsbClockSaved[1]:0x40u;
                /* 仅当当前无已使能的在线 USB 设备 (!PortActive) 且二次确认中继器/时钟异常时，才对 0x46 做 1ms 软重启；
                   当扩展坞/键鼠正在线 (PortActive=TRUE) 时严禁断电拉低 0x46 扯断总线，仅原地无损补写使能/时钟位 */
                if(!PortActive && (!RepeaterReady || ForceDirty || ClockMissing) && (Now>=gUsbLastSoftResetAt+2000ull)){
                    if(UsbRepeaterSoftReset(Dev,&Reg08,&Reg46,&RegE8,&RegED)){
                        gUsbLastSoftResetAt=Now;
                        Dev->UsbRepeaterFixes++;
                        Dev->UsbClockFixes++;
                        Fixed=TRUE;
                    }
                } else {
                    if(!(Reg46&0x80u)){
                        UCHAR EnVal=(UCHAR)(Reg46|0x80u);
                        if(UsbClockByte(Dev->UsbWrite,0x46,TRUE,&EnVal)){
                            Reg46=EnVal;
                            for(ULONG I=0;I<4;I++){UCHAR V=TuneVals[I];UsbClockByte(Dev->UsbWrite,TuneRegs[I],TRUE,&V);}
                            Dev->UsbRepeaterFixes++;
                            Fixed=TRUE;
                        }
                    }
                    if(ForceDirty || ClockMissing){
                        if(UsbClockByte(Dev->UsbWrite,0xe8,TRUE,&TargetE8)){RegE8=TargetE8;Dev->UsbClockFixes++;Fixed=TRUE;}
                        if(UsbClockByte(Dev->UsbWrite,0xed,TRUE,&TargetED)){RegED=TargetED;Dev->UsbClockFixes++;Fixed=TRUE;}
                    }
                }
            }
        }
    }

    /* 2. 守护 SM8750 DWC3 硬件防挂起与禁 USB2 LPM 位（已确认 GCC_USB30_PRIM 上电且未 halt） */
    if(ClkOk){
            G2=SiaRead32(Dev->UsbDwc3,0x100); /* 0x0A60C200 GUSB2PHYCFG */
            if(G2&((1u<<6)|(1u<<8))){
                G2&=~((1u<<6)|(1u<<8));
                SiaWrite32(Dev->UsbDwc3,0x100,G2);
                Dev->UsbDwc3Fixes++;Fixed=TRUE;
            }
            G3=SiaRead32(Dev->UsbDwc3,0x1C0); /* 0x0A60C2C0 GUSB3PIPECTL */
            if(G3&(1u<<17)){
                G3&=~(1u<<17);
                SiaWrite32(Dev->UsbDwc3,0x1C0,G3);
                Dev->UsbDwc3Fixes++;Fixed=TRUE;
            }
            Gctl=SiaRead32(Dev->UsbDwc3,0x10); /* 0x0A60C110 GCTL */
            if(!(Gctl&1u)){
                Gctl|=1u;
                SiaWrite32(Dev->UsbDwc3,0x10,Gctl);
                Dev->UsbDwc3Fixes++;Fixed=TRUE;
            }
            Guctl1=SiaRead32(Dev->UsbDwc3,0x1C); /* 0x0A60C11C GUCTL1 */
            if((Guctl1&0x600000u)!=0x600000u){
                Guctl1|=0x600000u;
                SiaWrite32(Dev->UsbDwc3,0x1C,Guctl1);
                Dev->UsbDwc3Fixes++;Fixed=TRUE;
            }
            if(Op>=0x20u&&Op<=0x100u){
                /* 对齐实机设备树 snps,usb2-lpm-disable：清除 USB2 根端口 PORTPMSC.HLE (BIT3)，防止进入 L1 后 eUSB2 PHY 冻死 */
                if(P1pmsc&(1u<<3)){
                    P1pmsc&=~(1u<<3);
                    SiaWrite32(Dev->UsbXhci,Op+0x404u,P1pmsc);
                    Dev->UsbLpmFixes++;Fixed=TRUE;
                }
                /* 热拔插自愈 1：若 USB2 根端口卡死在 CCS=1, PED=0, PR=1 (0x6F1) 超 2 秒，软重启 PMIH0108 eUSB2 中继器解除握手死锁 */
                /* 热拔插自愈 2：若 Type-C 扩展坞已在物理接入态 (PAN mux!=0) 但 USB2/USB3 均未见任何设备 (PortActive=FALSE)，
                   3 秒首次触发，随后按 15 秒退避最多重试 3 次；设备稳定在线超 5 秒后自动复位重试计数 */
                {
                    BOOLEAN DockNow = ErhaiFastChgIsDockAttached();
                    BOOLEAN DoRepeaterReset = FALSE;
                    if(!DockNow){
                        gUsbDockDeadSinceMs = 0;
                        gUsbDockRetryCount = 0;
                        gUsbPortLiveSinceMs = 0;
                    } else if(PortActive){
                        gUsbDockDeadSinceMs = 0;
                        if(!gUsbPortLiveSinceMs) gUsbPortLiveSinceMs = Now;
                        if(Now >= gUsbPortLiveSinceMs + 5000ull) gUsbDockRetryCount = 0;
                    } else {
                        gUsbPortLiveSinceMs = 0;
                        if(!gUsbDockDeadSinceMs) gUsbDockDeadSinceMs = Now;
                        if((gUsbDockRetryCount == 0 && Now >= gUsbDockDeadSinceMs + 3000ull) ||
                           (gUsbDockRetryCount > 0 && gUsbDockRetryCount < 3u && Now >= gUsbDockLastRetryMs + 15000ull)){
                            if(Now >= gUsbLastSoftResetAt + 2000ull){
                                DoRepeaterReset = TRUE;
                                gUsbDockRetryCount++;
                                gUsbDockLastRetryMs = Now;
                            }
                        }
                    }
                    if(!(P1sc & 1u) || (P1sc & 2u)){
                        gUsbStuckSinceMs = 0;
                        gUsbStuckRetried = FALSE;
                    } else if((P1sc & 0x13u) == 0x11u){
                        if(!gUsbStuckSinceMs) gUsbStuckSinceMs = Now;
                        if(!gUsbStuckRetried && Now >= gUsbStuckSinceMs + 2000ull && Now >= gUsbLastSoftResetAt + 2000ull){
                            gUsbStuckRetried = TRUE;
                            gUsbStuckSinceMs = 0;
                            DoRepeaterReset = TRUE;
                        }
                    } else {
                        gUsbStuckSinceMs = 0;
                    }
                    if(DoRepeaterReset && SpmiOk && Dev->UsbWrite){
                        if(UsbRepeaterSoftReset(Dev,&Reg08,&Reg46,&RegE8,&RegED)){
                            gUsbLastSoftResetAt = Now;
                            Dev->UsbRepeaterFixes++;
                            Fixed = TRUE;
                        }
                    }
                }
            }
    }

    if((Fixed||Now>=Dev->UsbDiagAt)&&!Dev->Stopping){
        Dev->UsbDiagAt=Now+10000;
        WCHAR Buf[256];
        size_t Len=0;
        if(NT_SUCCESS(RtlStringCchPrintfW(Buf,RTL_NUMBER_OF(Buf),
            L"spmi=%u r08=%02X r46=%02X e8=%02X ed=%02X | clk=%u gctl=%08X g2=%08X g3=%08X gu1=%08X | sts=%08X p1=%08X pm=%08X p2=%08X live=%u | fix=%u/%u/%u/%u | bad=%02X/%02X/%02X gl=%u dr=%u",
            SpmiOk?1u:0u,(ULONG)Reg08,(ULONG)Reg46,(ULONG)RegE8,(ULONG)RegED,
            ClkOk,Gctl,G2,G3,Guctl1,Usbsts,P1sc,P1pmsc,P2sc,PortActive?1u:0u,
            Dev->UsbRepeaterFixes,Dev->UsbClockFixes,Dev->UsbDwc3Fixes,Dev->UsbLpmFixes,
            (ULONG)gUsbLastBad08,(ULONG)gUsbLastBadE8,(ULONG)gUsbLastBadED,gUsbSpmiGlitches,gUsbDockRetryCount))&&
           NT_SUCCESS(RtlStringCchLengthW(Buf,RTL_NUMBER_OF(Buf),&Len))){
            RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"sia9177",L"ErhaiUsbPhyDiag",
                REG_SZ,Buf,(ULONG)((Len+1)*sizeof(WCHAR)));
        }
    }
}
static VOID UsbClockStop(PSIA_DEVICE Dev)
{
    InterlockedExchange(&gUsbHostPortLive, 0);
    InterlockedExchange64(&gUsbHostPedSeenMs, 0);
    gUsbLastSoftResetAt = 0;
    gUsbStuckSinceMs = 0;
    gUsbStuckRetried = FALSE;
    gUsbDockDeadSinceMs = 0;
    gUsbDockLastRetryMs = 0;
    gUsbPortLiveSinceMs = 0;
    gUsbDockRetryCount = 0;
    gUsbSpmiGlitches = 0;
    gUsbLastBad08 = gUsbLastBadE8 = gUsbLastBadED = 0;
    if(Dev->UsbRead)MmUnmapIoSpace(Dev->UsbRead,0x20);
    if(Dev->UsbWrite)MmUnmapIoSpace(Dev->UsbWrite,0x20);
    if(Dev->UsbUclk)MmUnmapIoSpace(Dev->UsbUclk,0x100);
    if(Dev->UsbXhci)MmUnmapIoSpace(Dev->UsbXhci,0x600);
    if(Dev->UsbDwc3)MmUnmapIoSpace(Dev->UsbDwc3,0x200);
    Dev->UsbRead=Dev->UsbWrite=Dev->UsbUclk=Dev->UsbXhci=Dev->UsbDwc3=NULL;
    Dev->UsbClock=FALSE;
}
