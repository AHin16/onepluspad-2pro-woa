#include "cam.h"
#include "csiphy-regs.h"
#include "dphy-regs.h"
#include "dma-address.h"
#include "dma-ready.h"
#include "csid-commit.h"
#include "../platform/lock.h"
#include "smmu-fault.h"
#include "smmu-route-check.h"
#include "dma-idle.h"
#include "rdi-frame.h"
#include "frame-map-table.h"
#include "tbu-translate.h"
ULONGLONG CamCpuTranslate(PVOID address);

static NTSTATUS NativeContextCheck(CAM *c,BOOLEAN running) {
    if(!c->RawGpuStream||!c->FrameMapped||!c->FrameDomain||
       c->FrameMapBank>=16||!c->FrameTables)return STATUS_DEVICE_NOT_READY;
    PLATFORM_LOCK_GUARD guard={0};NTSTATUS status=PlatformLockAcquire(&guard,TRUE);
    if(status!=STATUS_SUCCESS)return status;
    PUCHAR base=c->Base[CamSmmu];ULONG bank=c->FrameMapBank,slot=c->FrameRouteSlot,context=0x80000+bank*4096;
    const ULONG offsets[]={0,4,0x10,0x20,0x24,0x28,0x2c,0x30,0x38,0x3c};
    ULONG values[RTL_NUMBER_OF(offsets)];
    if(!CamSmmuExactRoute(base,0x1c00,slot,bank|0x300u))status=STATUS_DEVICE_BUSY;
    else {
        for(ULONG i=0;i<RTL_NUMBER_OF(offsets);i++)values[i]=CamRead(base,context+offsets[i]);
        ULONGLONG table=c->FrameTableAddress.QuadPart,root=((PULONGLONG)c->FrameTables)[63];
        ULONG leaf=(ULONG)((PULONGLONG)c->FrameTables)[1025]&4095,attribute=(ULONG)(CamCpuTranslate(c->FrameTables)>>56);
        if(values[0]!=(running?0x0a5f0067u:0x0a5f00e7u)||values[1]!=1||
           values[2]!=0x38071||values[7]!=0x80351c||
           values[8]!=0xf404ff44u||values[9]!=MAXULONG||
           values[3]!=(ULONG)table||(values[4]&65535)!=(table>>32)||
           values[5]||(values[6]&65535)||
           !(values[4]>>16)||(values[4]>>16)!=(values[6]>>16)||
           CamRead(base,0x1000+bank*4)!=0x1f300||CamRead(base,0x1800+bank*4)!=1||
           leaf!=0xf47||attribute!=255||root!=((table+4096)|3))status=STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    NTSTATUS released=PlatformLockRelease(&guard);if(NT_SUCCESS(status))status=released;
    return status;
}

static NTSTATUS FrameMap(CAM *c) {
    if(c->FrameMapped||c->FrameDomain||c->DmaActive||c->RxActive||c->ScmPending||c->TbuPending)
        return STATUS_DEVICE_BUSY;
    if(!c->RawGpuStream)return STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONGLONG iova=CAM_FRAME_MAP_NATIVE_IOVA;
    if(!c->FrameTables) {
        PHYSICAL_ADDRESS lowest={0},highest,boundary={0};highest.QuadPart=MAXULONG;
        c->FrameTables=MmAllocateContiguousMemorySpecifyCache(CAM_FRAME_MAP_TABLE_BYTES,lowest,highest,boundary,MmCached);
        if(!c->FrameTables)return STATUS_INSUFFICIENT_RESOURCES;
        c->FrameTableAddress=MmGetPhysicalAddress(c->FrameTables);
    }
    if(!CamFrameMapTable(c->FrameTables,c->FrameTableAddress.QuadPart,
       MmGetPhysicalAddress(c->FrameAllocation).QuadPart,QCAM_ARENA_BYTES))return STATUS_DEVICE_CONFIGURATION_ERROR;
    const QCOM_SMMU_STREAM streams[]={{0x1c00,0}};QCOM_SMMU_REPLY reply;
    KeMemoryBarrier();
    NTSTATUS status=QcomSmmuCreatePolicy('FMAC',c->FrameTableAddress.QuadPart,1,streams,QCOM_SMMU_CAMERA_NATIVE,&reply);
    c->FrameDomain=reply.domain;
    if(!NT_SUCCESS(status))return status;
    if(!reply.domain||reply.count!=1||reply.bank>=16||reply.slots[0]>=128||
       reply.control!=(reply.bank|0x300u))return STATUS_DEVICE_PROTOCOL_ERROR;
    c->FrameMapBank=reply.bank;c->FrameMapped=TRUE;
    c->FrameRouteSlot=reply.slots[0];
    PUCHAR base=c->Base[CamSmmu];ULONG bank=reply.bank,context=0x80000+bank*4096;
    for(ULONG attempt=0;attempt<3;attempt++) {
        c->TbuPending=TRUE;
        status=CamTbuTranslateImage(c->Base[CamHfTbu],iova+4096,
            MmGetPhysicalAddress(c->Frame).QuadPart);
        if(status!=STATUS_DEVICE_BUSY)c->TbuPending=FALSE;
        if(CamSmmuFault(CamRead(base,context+0x58))) {
            NTSTATUS cleared=QcomSmmuDomain('FMAC',c->FrameDomain,QCOM_SMMU_CONTROL,QCOM_SMMU_CLEAR_FAULT);
            if(!NT_SUCCESS(cleared))return cleared;
        }
        if(NT_SUCCESS(status)||c->TbuPending)break;
    }
    NTSTATUS stalled=QcomSmmuDomain('FMAC',c->FrameDomain,QCOM_SMMU_CONTROL,QCOM_SMMU_STALL);
    if(!NT_SUCCESS(stalled))return stalled;
    if(c->TbuPending)return STATUS_DEVICE_BUSY;
    if(!NT_SUCCESS(status))return status;
    c->FrameAddress.QuadPart=iova+4096;
    return NativeContextCheck(c,FALSE);
}

static NTSTATUS FrameUnmap(CAM *c) {
    if(!c->FrameDomain)return STATUS_SUCCESS;
    if(c->DmaActive||c->RxActive||c->BusOn||c->ScmPending||c->TbuPending)return STATUS_DEVICE_BUSY;
    NTSTATUS status=QcomSmmuDomain('FMAC',c->FrameDomain,QCOM_SMMU_RELEASE,0);
    if(NT_SUCCESS(status)) {
        c->FrameDomain=0;c->FrameMapped=FALSE;
        c->FrameAddress=MmGetPhysicalAddress(c->Frame);
    }
    return status;
}

static NTSTATUS Allocate(CAM *c) {
    if(c->Frame)return STATUS_SUCCESS;
    PHYSICAL_ADDRESS lowest={0},highest,boundary={0};highest.QuadPart=0xfffffffffULL;
    c->FrameAllocation=MmAllocateContiguousMemorySpecifyCache(QCAM_ARENA_BYTES,lowest,highest,boundary,MmCached);
    if(!c->FrameAllocation)return STATUS_INSUFFICIENT_RESOURCES;
    c->Frame=(PUCHAR)c->FrameAllocation+4096;
    c->FrameAddress=MmGetPhysicalAddress(c->Frame);
    for(ULONG i=0;i<RTL_NUMBER_OF(c->FrameMdl);i++) {
        c->FrameMdl[i]=IoAllocateMdl((PUCHAR)c->Frame+i*QCAM_FRAME_BYTES+(i>=2?256:0),QCAM_FRAME_BYTES,FALSE,FALSE,NULL);
        if(!c->FrameMdl[i])return STATUS_INSUFFICIENT_RESOURCES;
        MmBuildMdlForNonPagedPool(c->FrameMdl[i]);
    }
    if(!c->FrameAddress.QuadPart||(c->FrameAddress.QuadPart&511)||
       (ULONGLONG)c->FrameAddress.QuadPart+QCAM_FRAME_BYTES*4+255>0xfffffffffULL)return STATUS_DEVICE_CONFIGURATION_ERROR;
    return STATUS_SUCCESS;
}

static NTSTATUS Map(CAM *c) {
    PUCHAR b=c->Base[CamSmmu];ULONG id0=CamRead(b,0x20);
    ULONG slots=min(id0&255,128u);
    ULONG global=CamRead(b,0);
    if(global&1)return STATUS_DEVICE_NOT_READY;
    if(!(id0&(1u<<27))||(id0&0x100)||!slots)return STATUS_NOT_SUPPORTED;
    if(c->ReceiverOnly)return STATUS_SUCCESS;
    return FrameMap(c);
}

VOID CamDmaFree(CAM *c) {
    if(c->RawGpuLeased||c->RawGpuMapped)return;
    if(c->DmaActive||c->RxActive||c->BusOn||c->ScmPending||c->TbuPending||c->FrameMapped||c->FrameDomain)return;
    if(c->FrameTables){MmFreeContiguousMemory(c->FrameTables);c->FrameTables=NULL;}
    for(ULONG i=0;i<RTL_NUMBER_OF(c->FrameMdl);i++)if(c->FrameMdl[i]){IoFreeMdl(c->FrameMdl[i]);c->FrameMdl[i]=NULL;}
    if(c->FrameAllocation){MmFreeContiguousMemory(c->FrameAllocation);c->FrameAllocation=NULL;}
    c->Frame=NULL;
    c->FrameAllocation=NULL;
    c->FrameAddress.QuadPart=0;
}

static VOID Table(CAM *c,const CAM_REG *table,ULONG count) {
    for(ULONG i=0;i<count;i++) {
        CamWrite(CamPhyBase(c),table[i].Address,table[i].Value);
        if(table[i].Delay)CamDelay(table[i].Delay);
    }
}

/* erhai 两摄均为 4-lane D-PHY (mask = 0xd5) */
static NTSTATUS Phy(CAM *c) {
    PUCHAR b=CamPhyBase(c);
    ULONG mask=0xd5;
    CamWrite(b,0x1014,0);Table(c,PhyReset,RTL_NUMBER_OF(PhyReset));
    CamWrite(b,0x01e0,CamRead(b,0x01e0)&~0x101u);CamWrite(b,0x01e4,CamRead(b,0x01e4)&~0x101u);
    CamWrite(b,0x1084,0);CamWrite(b,0x108c,0);CamWrite(b,0x101c,0x7a);CamWrite(b,0x1018,1);
    Table(c,PhyDphy,RTL_NUMBER_OF(PhyDphy));
    CamWrite(b,0x1000,2);CamDelay(3000);
    for(ULONG i=0;i<22;i++)CamWrite(b,0x102c+4*i,0);
    CamWrite(b,0x1014,mask);c->PhyOn=TRUE;return STATUS_SUCCESS;
}

VOID CamSnapshot(CAM *c) {
    if(!c->Powered)return;
    PUCHAR s=c->Base[CamCsid];
    c->Info.CsidRxIrq|=CamRead(s,0xb4);
    c->Info.TfeBusIrq|=CamRead(s,0xa4);
    c->Info.Packets=CamRead(s,0x440);
}

static NTSTATUS ResetCsid(CAM *c) {
    PUCHAR s=c->Base[CamCsid];
    CamWrite(s,0x88,0);CamWrite(s,0x8c,1);CamWrite(s,0x14,1);
    CamWrite(s,0xc,0x11);CamWrite(s,0x10,1);
    NTSTATUS status=CamWait(s,0x84,1,1,50000);
    if(NT_SUCCESS(status)){CamWrite(s,0x8c,1);CamWrite(s,0x14,1);}
    return status;
}

NTSTATUS CamCaptureStart(CAM *c) {
    if(c->DmaActive||c->RxActive)return STATUS_DEVICE_BUSY;
    if(c->RawGpuStream&&!c->ReceiverVerified)return STATUS_DEVICE_NOT_READY;
    c->PdafEnabled=FALSE; /* SC1300CS / SC820CS 均无独立 PDAF 虚通道 */

    NTSTATUS status=c->ReceiverOnly?STATUS_SUCCESS:Allocate(c);
    if(!NT_SUCCESS(status)){CamDmaFree(c);return status;}
    ULONG exposure=c->Info.Exposure,gain=c->Info.Gain;
    status=CamPowerOn(c);if(!NT_SUCCESS(status))return status;

    c->DiagStage=11;
    if(exposure) {
        status=CamSensorExposure(c,min(exposure,c->Info.FrameLength-48),gain);
        if(!NT_SUCCESS(status))return status;
    }

    c->DiagStage=12;
    PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
    c->Info.CsidVersion=CamRead(s,0);c->Info.TfeVersion=CamRead(t,0);
    if(c->Info.CsidVersion!=0x30000006)return STATUS_REVISION_MISMATCH;
    if(c->Info.TfeVersion!=0x10000000)return STATUS_REVISION_MISMATCH;
    if(!CamDmaResourcesIdle(s,t))return STATUS_DEVICE_BUSY;

    c->DiagStage=13;
    status=CamBusOn(c);if(!NT_SUCCESS(status))return status;
    if(!c->ReceiverOnly) {
        c->DiagStage=14;
        status=CamEnsureStaticQos(c);if(!NT_SUCCESS(status))return status;
    }
    c->DiagStage=15;
    status=ResetCsid(c);if(!NT_SUCCESS(status))return status;
    c->DiagStage=16;
    status=Map(c);if(!NT_SUCCESS(status))return status;
    c->Info.Flags&=~QCAM_FRAME_VALID;c->Info.CsidRxIrq=0;c->Info.TfeBusIrq=0;
    if(!c->ReceiverOnly)RtlZeroMemory(c->FrameAllocation,QCAM_ARENA_BYTES);
    for(ULONG i=0;i<RTL_NUMBER_OF(c->FrameMdl);i++)if(c->FrameMdl[i])KeFlushIoBuffers(c->FrameMdl[i],FALSE,TRUE);KeMemoryBarrier();
    RtlZeroMemory(&c->PdafInfo,sizeof(c->PdafInfo));c->PdafStamp=0;c->PdafPending=FALSE;c->PdafSource=NULL;c->PdafFocusCopied=FALSE;

    c->DiagStage=17;
    status=Phy(c);if(!NT_SUCCESS(status))return status;
    ULONG height=c->Info.Height,width=c->Info.Width;
    if(c->RawGpuStream) {
        if(!CamControlDmaReady(c))return STATUS_DEVICE_NOT_READY;
        status=CamSave(c,t,0x1ec,3);if(!NT_SUCCESS(status))return status;
        if(CamRead(t,0x1ec)!=3)return STATUS_IO_DEVICE_ERROR;
        if(!c->FrameDomain)return STATUS_DEVICE_NOT_READY;
        status=QcomSmmuDomain('FMAC',c->FrameDomain,QCOM_SMMU_CONTROL,0);
        if(NT_SUCCESS(status))status=NativeContextCheck(c,TRUE);
        if(!NT_SUCCESS(status))return status;
    }
    CamWrite(s,0x88,0);CamWrite(s,0x98,0);CamWrite(s,0xa8,0);CamWrite(s,0xb8,0);CamWrite(s,0xc8,0);CamWrite(s,0x118,0);
    CamWrite(s,0x8c,MAXULONG);CamWrite(s,0x9c,MAXULONG);CamWrite(s,0xac,MAXULONG);
    CamWrite(s,0xbc,MAXULONG);CamWrite(s,0xcc,MAXULONG);CamWrite(s,0x11c,MAXULONG);CamWrite(s,0x14,1);

    /* erhai: Sensor 0 接 CSIPHY4 (PHY_SEL=5 -> 0x00532103)；Sensor 1 接 CSIPHY5 (PHY_SEL=6 -> 0x00632103) */
    CamWrite(s,0x400,c->Sensor==0?0x00532103u:0x00632103u);
    CamWrite(s,0x404,0x2445);
    CamWrite(s,0x408,0x02b002b5);
    if(c->ReceiverOnly) {
        CamWrite(s,0xe04,0);CamWrite(s,0xe00,CamRead(s,0xe00)&~0x80000000u);
        c->RxActive=TRUE;
        c->DiagStage=18;
        status=CamSensorStream(c,TRUE);
        return status;
    }
    CamWrite(s,0xe0c,0);CamWrite(s,0xe10,0x8011);CamWrite(s,0xe14,0);
    CamWrite(s,0xe48,0);CamWrite(s,0xe4c,1);CamWrite(s,0xe50,1);CamWrite(s,0xe54,0);
    CamWrite(s,0xe58,(width-1)<<16);CamWrite(s,0xe5c,(height-1)<<16);
    CamWrite(s,0xe60,0);CamWrite(s,0xe64,0);CamWrite(s,0xe68,0);CamWrite(s,0xe6c,0);
    CamWrite(s,0xe88,3);CamWrite(s,0xe8c,(height<<16)|width);
    CamWrite(s,0xe00,0x802b2260);
    CamWrite(t,0x80,0);CamWrite(t,0x818,0);CamWrite(t,0x81c,0);
    CamWrite(t,0x84,MAXULONG);CamWrite(t,0x7c,1);CamWrite(t,0x820,MAXULONG);CamWrite(t,0x824,MAXULONG);CamWrite(t,0x830,1);
    CamWrite(s,0xa8,0x10000);
    CamWrite(t,0x808,0x7ffffff);CamWrite(t,0x924,0);CamWrite(t,0x858,0x1036);
    CamWrite(t,0x240c,(height<<16)|(width*5/64));
    CamWrite(t,0x2410,0);CamWrite(t,0x2414,QCAM_STRIDE);
    CamWrite(t,0x2418,0);CamWrite(t,0x2408,0);CamWrite(t,0x2428,0);
    CamWrite(t,0x247c,11<<8);
    CamWrite(t,0x2430,0);CamWrite(t,0x2434,1);CamWrite(t,0x2438,0);CamWrite(t,0x243c,1);
    CamWrite(t,0x2460,1);
    CamWrite(t,0x2464,MAXULONG);
    CamWrite(t,0x2468,0);CamWrite(t,0x2470,0);CamWrite(t,0x2478,0);

    CamWrite(t,0x2404,CamDmaImageAddress(c->FrameAddress.QuadPart));CamWrite(t,0x2400,1);
    {
        const ULONG csid[]={0xe0c,0xe10,0xe14,0xe48,0xe4c,0xe50,0xe54,0xe58,0xe5c,0xe60,0xe64,0xe68,0xe6c,0xe88,0xe8c,0xe00};
        const ULONG writer[]={0x2408,0x240c,0x2410,0x2414,0x2418,0x2428,0x2430,0x2434,0x2438,0x243c,0x2460,0x2464,0x2468,0x2470,0x2478,0x247c};
        for(ULONG i=0;i<RTL_NUMBER_OF(csid);i++)CamWrite(s,csid[i]+0x200,CamRead(s,csid[i]));
        CamWrite(s,0x1010,CamRead(s,0x1010)&~1u);
        for(ULONG i=0;i<RTL_NUMBER_OF(writer);i++)CamWrite(t,writer[i]+0x100,CamRead(t,writer[i]));
        CamWrite(t,0x2504,CamDmaImageAddress(c->FrameAddress.QuadPart+QCAM_FRAME_BYTES*2+256));
        CamWrite(t,0x2500,1);CamWrite(s,0xa8,0x30000);
        CamWrite(s,0x128,0);CamWrite(s,0x12c,MAXULONG);CamWrite(s,0x14,1);
    }
    c->DmaActive=TRUE;

    CamWrite(s,0x28,0x11);CamWrite(s,0xe04,1);
    CamWrite(s,0x1004,1);
    CamCsidCommit(s,0x300);

    c->RxActive=TRUE;
    c->DiagStage=19;
    status=CamSensorStream(c,TRUE);
    return status;
}

NTSTATUS CamPdafFrame(CAM *c) {UNREFERENCED_PARAMETER(c);return STATUS_SUCCESS;}
NTSTATUS CamPdafPrepare(CAM *c) {UNREFERENCED_PARAMETER(c);return STATUS_NOT_SUPPORTED;}

BOOLEAN CamCapturePoll(CAM *c,NTSTATUS *status) {
    c->FramePollCount++;
    if(c->StreamFile&&
       (CamRead(c->Base[CamCsid],0xa4)&0x30000)!=0x30000&&(c->FramePollCount&31))return FALSE;
    CamSnapshot(c);

    if(c->Info.CsidRxIrq&0x25fff000u) {*status=STATUS_DATA_ERROR;return TRUE;}
    ULONG overflow=CamRead(c->Base[CamTfe],0x868),size=CamRead(c->Base[CamTfe],0x870);
    if(overflow||size) {*status=STATUS_DATA_ERROR;return TRUE;}
    ULONG rdiIrq=CamRead(c->Base[CamCsid],0x114);
    if(rdiIrq&CAM_RDI_FATAL_IRQ){*status=STATUS_DATA_ERROR;return TRUE;}
    if(CamRdiFrameCompleteHeight(c->Info.Packets,c->StreamFile?1u:c->Info.Height,rdiIrq,c->Info.TfeBusIrq)) {
        if(!c->ReceiverOnly) {
            if(CamRead(c->Base[CamCsid],0x124)&CAM_RDI_FATAL_IRQ){*status=STATUS_DATA_ERROR;return TRUE;}
            ULONGLONG eof0=CamRead64(c->Base[CamCsid],0xeb0),eof1=CamRead64(c->Base[CamCsid],0x10b0);
            ULONGLONG sof0=CamRead64(c->Base[CamCsid],0xea0),sof1=CamRead64(c->Base[CamCsid],0x10a0);
            if((c->Info.TfeBusIrq&0x30000)!=0x30000||eof0!=eof1||
               (c->RawGpuStream&&(!eof0||sof0!=sof1||sof0>eof0))) {
                return FALSE;
            }
        }
        ULONGLONG eof=CamRead64(c->Base[CamCsid],0xeb0),sof=CamRead64(c->Base[CamCsid],0xea0);
        ULONG stamp=(ULONG)eof;
        if(c->StreamFile&&stamp==c->FrameStamp)return FALSE;
        if(c->StreamFile&&sof>eof)return FALSE;
        if(c->StreamFile) {
            ULONG dropped=0;
            if(c->FrameTime.Sequence&&sof>c->FrameTime.Sof) {
                ULONGLONG elapsed=sof-c->FrameTime.Sof,period=QCAM_SENSOR_CLOCK/30;
                if(elapsed>period*3/2)dropped=(ULONG)((elapsed+period/2)/period-1);
            }
            c->FrameTime.Size=sizeof(c->FrameTime);c->FrameTime.Abi=QCAM_ABI;c->FrameTime.ClockHz=QCAM_SENSOR_CLOCK;
            c->FrameTime.Sequence++;c->FrameTime.Dropped+=dropped;c->FrameTime.Sof=sof;c->FrameTime.Eof=eof;
            ULONGLONG qpc;c->FrameTime.Captured=KeQueryInterruptTimePrecise(&qpc);
        }
        c->FrameStamp=stamp;
        *status=STATUS_SUCCESS;
        return TRUE;
    }
    return FALSE;
}

NTSTATUS CamCaptureStop(CAM *c) {
    if(c->RawGpuLeased||c->RawGpuMapped)return STATUS_DEVICE_BUSY;
    if(c->TbuPending)return STATUS_DEVICE_BUSY;
    if(c->ScmPending)return STATUS_DEVICE_BUSY;
    NTSTATUS status=STATUS_SUCCESS;

    if(c->DmaActive||c->RxActive) {
        CamSnapshot(c);
        status=CamSensorStream(c,FALSE);
        NTSTATUS reset=CamReset(c,FALSE);
        if(!NT_SUCCESS(status)&&!NT_SUCCESS(reset))return status;
        CamDelay(1000);
        PUCHAR s=c->Base[CamCsid],t=c->Base[CamTfe];
        CamWrite(s,0xe04,0);CamWrite(s,0xe00,CamRead(s,0xe00)&~0x80000000u);
        if(!c->ReceiverOnly){CamWrite(s,0x1004,0);CamWrite(s,0x1000,CamRead(s,0x1000)&~0x80000000u);}
        if(c->DmaActive) {
            CamWrite(t,0x2400,0);
            if(!c->ReceiverOnly)CamWrite(t,0x2500,0);
            NTSTATUS disabled=CamWait(t,0x2400,1,0,50000);
            if(NT_SUCCESS(disabled)&&!c->ReceiverOnly)disabled=CamWait(t,0x2500,1,0,50000);
            if(!NT_SUCCESS(disabled)){c->Faulted=TRUE;return disabled;}
        }
        CamWrite(CamPhyBase(c),0x1014,0);c->PhyOn=FALSE;
        NTSTATUS idle=CamWait(s,0xe74,1,1,50000);
        if(NT_SUCCESS(idle)&&!c->ReceiverOnly)idle=CamWait(s,0x1074,1,1,50000);
        if(!NT_SUCCESS(idle))idle=ResetCsid(c);
        if(!NT_SUCCESS(idle)){c->Faulted=TRUE;return idle;}
        idle=CamBusOff(c);if(!NT_SUCCESS(idle))return idle;
        for(ULONG i=0;i<RTL_NUMBER_OF(c->FrameMdl);i++)if(c->FrameMdl[i])KeFlushIoBuffers(c->FrameMdl[i],TRUE,TRUE);KeMemoryBarrier();

        c->DrainStatus=CamDmaDrain(c->Base[CamCpas],s,t,c->Base[CamHfTbu],c->Base[CamSfTbu],50000);
        if(c->DmaActive&&!NT_SUCCESS(c->DrainStatus)){c->Faulted=TRUE;return c->DrainStatus;}
        c->DmaActive=FALSE;c->RxActive=FALSE;c->Configured=FALSE;
        KeMemoryBarrier();
    }
    if(c->PhyOn){CamWrite(CamPhyBase(c),0x1014,0);c->PhyOn=FALSE;}
    NTSTATUS bus=CamBusOff(c);if(!NT_SUCCESS(bus))return bus;
    NTSTATUS unmapped=FrameUnmap(c);if(!NT_SUCCESS(unmapped))return unmapped;
    if(NT_SUCCESS(status)){c->StreamFile=NULL;c->PdafEnabled=FALSE;c->PdafPending=FALSE;c->PdafInfo.FrameBytes=0;c->PdafSource=NULL;}
    return status;
}
