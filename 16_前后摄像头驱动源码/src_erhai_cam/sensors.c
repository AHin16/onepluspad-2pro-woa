#include "cam.h"
#include "sc1300cs-regs.h"
#include "sc820cs-regs.h"

/* 通用 TLMM 开漏软件 I2C（支持前置 GPIO 4/5 及后置 GPIO 115/116） */
static VOID LinePin(CAM *c,ULONG pin,BOOLEAN high) {
    PUCHAR b=c->Base[CamTlmm]+pin*0x1000;
    CamWrite(b,0,(CamRead(b,0)&~0x200u)|(high?0:0x200u));KeStallExecutionProcessor(5);
}

static NTSTATUS ClockPin(CAM *c,ULONG scl,BOOLEAN high) {
    LinePin(c,scl,high);
    if(high)for(ULONG i=0;!(CamRead(c->Base[CamTlmm],scl*0x1000+4)&1);i++) {
        if(i==1000)return STATUS_IO_TIMEOUT;KeStallExecutionProcessor(5);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS BytePin(CAM *c,ULONG sda,ULONG scl,UCHAR *value,BOOLEAN read,BOOLEAN last) {
    NTSTATUS status=STATUS_SUCCESS;UCHAR result=0;
    for(ULONG i=0;i<8&&NT_SUCCESS(status);i++) {
        LinePin(c,sda,read||((*value&(0x80u>>i))!=0));status=ClockPin(c,scl,TRUE);
        if(read)result=(UCHAR)((result<<1)|(CamRead(c->Base[CamTlmm],sda*0x1000+4)&1));ClockPin(c,scl,FALSE);
    }
    LinePin(c,sda,read?last:TRUE);
    if(NT_SUCCESS(status))status=ClockPin(c,scl,TRUE);
    if(NT_SUCCESS(status)&&!read&&((CamRead(c->Base[CamTlmm],sda*0x1000+4)&1)!=0))status=STATUS_NO_SUCH_DEVICE;
    ClockPin(c,scl,FALSE);LinePin(c,sda,TRUE);if(read)*value=result;return status;
}

static NTSTATUS BitBangTransferPin(CAM *c,ULONG sda,ULONG scl,UCHAR slave7,USHORT address,UCHAR *data,ULONG count,BOOLEAN read) {
    LinePin(c,sda,TRUE);NTSTATUS status=ClockPin(c,scl,TRUE);
    if(NT_SUCCESS(status)&&!(CamRead(c->Base[CamTlmm],sda*0x1000+4)&1))status=STATUS_DEVICE_BUSY;
    LinePin(c,sda,FALSE);ClockPin(c,scl,FALSE);UCHAR value=(UCHAR)(slave7<<1);
    if(NT_SUCCESS(status))status=BytePin(c,sda,scl,&value,FALSE,FALSE);
    value=(UCHAR)(address>>8);if(NT_SUCCESS(status))status=BytePin(c,sda,scl,&value,FALSE,FALSE);
    value=(UCHAR)address;if(NT_SUCCESS(status))status=BytePin(c,sda,scl,&value,FALSE,FALSE);
    if(read&&NT_SUCCESS(status)) {
        LinePin(c,sda,TRUE);status=ClockPin(c,scl,TRUE);LinePin(c,sda,FALSE);ClockPin(c,scl,FALSE);
        value=(UCHAR)((slave7<<1)|1u);if(NT_SUCCESS(status))status=BytePin(c,sda,scl,&value,FALSE,FALSE);
    }
    for(ULONG i=0;i<count&&NT_SUCCESS(status);i++)status=BytePin(c,sda,scl,data+i,read,i+1==count);
    LinePin(c,sda,FALSE);ClockPin(c,scl,TRUE);LinePin(c,sda,TRUE);return status;
}

NTSTATUS CamRearI2cWriteRaw(CAM *c,UCHAR slave7,const UCHAR *data,ULONG count) {
    LinePin(c,115,TRUE);NTSTATUS status=ClockPin(c,116,TRUE);
    if(NT_SUCCESS(status)&&!(CamRead(c->Base[CamTlmm],115*0x1000+4)&1))status=STATUS_DEVICE_BUSY;
    LinePin(c,115,FALSE);ClockPin(c,116,FALSE);UCHAR value=(UCHAR)(slave7<<1);
    if(NT_SUCCESS(status))status=BytePin(c,115,116,&value,FALSE,FALSE);
    for(ULONG i=0;i<count&&NT_SUCCESS(status);i++){value=data[i];status=BytePin(c,115,116,&value,FALSE,FALSE);}
    LinePin(c,115,FALSE);ClockPin(c,116,TRUE);LinePin(c,115,TRUE);return status;
}

static NTSTATUS SensorRead(CAM *c,USHORT reg,UCHAR *value,ULONG bytes) {
    if(c->Sensor==1)return BitBangTransferPin(c,4,5,0x10,reg,value,bytes,TRUE);
    return BitBangTransferPin(c,115,116,0x36,reg,value,bytes,TRUE);
}

static NTSTATUS SensorWrite(CAM *c,USHORT reg,UCHAR value) {
    if(c->Sensor==1)return BitBangTransferPin(c,4,5,0x10,reg,&value,1,FALSE);
    return BitBangTransferPin(c,115,116,0x36,reg,&value,1,FALSE);
}

static NTSTATUS SensorTable(CAM *c,const CAM_REG *regs,ULONG count) {
    for(ULONG i=0;i<count;i++) {
        NTSTATUS status=SensorWrite(c,(USHORT)regs[i].Address,(UCHAR)regs[i].Value);
        if(!NT_SUCCESS(status))return status;
        if(regs[i].Delay)CamDelay(regs[i].Delay*1000);
    }
    return STATUS_SUCCESS;
}

NTSTATUS CamSensorInit(CAM *c) {
    NTSTATUS status=STATUS_SUCCESS;
    /* 后置接管 TLMM GPIO 115/116，前置接管 TLMM GPIO 4/5 做开漏软件 I2C */
    ULONG sdaPin=c->Sensor==0?115u:4u;
    for(ULONG pin=sdaPin;pin<=sdaPin+1&&NT_SUCCESS(status);pin++) {
        status=CamSave(c,c->Base[CamTlmm],pin*0x1000+4,0);
        if(NT_SUCCESS(status))status=CamSave(c,c->Base[CamTlmm],pin*0x1000,0x1003);
    }
    if(!NT_SUCCESS(status))return status;
    CamDelay(50);

    c->RearBitBang=(c->Sensor==0);
    RtlZeroMemory(c->GainRegs,sizeof(c->GainRegs));
    UCHAR id[2]={0};
    status=SensorRead(c,0x3107,id,2);
    if(!NT_SUCCESS(status))return status;
    c->Info.SensorId=((ULONG)id[0]<<8)|id[1];
    ULONG expected=c->Sensor==0?0xc658u:0xd154u;
    if(c->Info.SensorId!=expected)return STATUS_NO_SUCH_DEVICE;

    /* 写入工厂初始化表 */
    status=c->Sensor==0
        ?SensorTable(c,Sc1300csInit,RTL_NUMBER_OF(Sc1300csInit))
        :SensorTable(c,Sc820csInit,RTL_NUMBER_OF(Sc820csInit));
    if(!NT_SUCCESS(status))return status;

    /* 读取当前 VTS 与默认 1x 增益寄存器（0x3e06..0x3e09）供精确曝光控制 */
    UCHAR vts[2]={0};
    if(NT_SUCCESS(SensorRead(c,0x320e,vts,2))) {
        ULONG fl=((ULONG)vts[0]<<8)|vts[1];
        c->Info.FrameLength=(fl>=512&&fl<=32768)?fl:(c->Sensor==0?3200u:2500u);
    } else {
        c->Info.FrameLength=c->Sensor==0?3200u:2500u;
    }
    RtlZeroMemory(c->GainRegs,sizeof(c->GainRegs));
    SensorRead(c,0x3e06,c->GainRegs,4);

    c->Configured=TRUE;
    c->Info.Flags|=QCAM_INITIALIZED;
    c->Info.Exposure=min(1500u,c->Info.FrameLength-48);
    c->Info.Gain=0;

    if(c->Sensor==0) {
        /* 后置 CN3927 对焦马达初始化失败不阻断拍照 */
        CamFocusInit(c);
    } else {
        c->FocusFlags=QCAM_FOCUS_LOCK;
        c->FocusComplete=TRUE;
        c->FocusCalibration.Valid=FALSE;
    }
    return STATUS_SUCCESS;
}

NTSTATUS CamSensorStream(CAM *c,BOOLEAN on) {
    if(!c->Configured)return on?STATUS_INVALID_DEVICE_STATE:STATUS_SUCCESS;
    return SensorWrite(c,0x0100,on?1:0);
}

/* SmartSens 通用曝光与增益写入：
   - 曝光：0x3e00..0x3e02，单位半行 (half_lines = lines * 2)
   - 增益：根据芯片复位默认 1x 基准（0x3e06/0x3e07 数字增益 0x00/0x80，0x3e08/0x3e09 模拟增益）做无毛刺分段映射 */
NTSTATUS CamSensorExposure(CAM *c,ULONG lines,ULONG gain) {
    if(!c->Configured||!lines||lines>c->Info.FrameLength-48||gain>0x3fff)return STATUS_INVALID_PARAMETER;

    ULONG maxHalf=(c->Info.FrameLength-8)*2;
    ULONG half=min(lines*2,maxHalf);
    if(half<4)half=4;

    /* 线性放大倍数 Q8（1x = 256，范围 256..16384 即 1x..64x） */
    ULONG mult256=(ULONG)min((256ULL*16384)/(16384-gain),16384ULL);

    /* 默认保持芯片出厂 1x 增益基值，若符合 SmartSens 标准 0x3e09==0x40 (1/64 步进) 与 0x3e07==0x80 (1/128 步进) 则启用完整模拟+数字增益 */
    UCHAR dCoarse=c->GainRegs[0],dFine=c->GainRegs[1],aCoarse=c->GainRegs[2],aFine=c->GainRegs[3];
    BOOLEAN stdAnalog=(c->GainRegs[3]==0x40&&(c->GainRegs[2]==0x00||c->GainRegs[2]==0x03));
    BOOLEAN stdDigital=(c->GainRegs[0]==0x00&&c->GainRegs[1]==0x80);

    ULONG rem256=mult256;
    if(stdAnalog) {
        /* 模拟粗调最高 16x：0x00=1x, 0x01=2x, 0x03=4x, 0x07=8x, 0x0f=16x（若基准为 0x03 则用 0x03/0x07/0x0f/0x1f） */
        ULONG shift=0;
        ULONG maxShift=(c->GainRegs[2]==0x03)?3u:4u;
        while(shift<maxShift&&rem256>=512){rem256>>=1;shift++;}
        if(c->GainRegs[2]==0x03) {
            static const UCHAR tbl[]={0x03,0x07,0x0f,0x1f};
            aCoarse=tbl[shift];
        } else {
            aCoarse=(UCHAR)((1u<<shift)-1u);
        }
        ULONG fine=min(max((rem256*64+128)/256,64u),127u);
        aFine=(UCHAR)fine;
        rem256=(mult256*64)/(fine<<shift);
        if(rem256<256)rem256=256;
    }
    if(stdDigital) {
        /* SmartSens 0x3e06/0x3e07 标准数字增益：coarse=0x00/0x01/0x03/0x07/0x0f (1x..16x) * fine=(0x80..0xff)/128 (最高 ~32x) */
        ULONG dShift=0;
        while(dShift<4&&rem256>=512){rem256>>=1;dShift++;}
        dCoarse=(UCHAR)((1u<<dShift)-1u);
        dFine=(UCHAR)min(max((rem256*128+128)/256,128u),255u);
    }

    NTSTATUS status=SensorWrite(c,0x3812,0x00); /* Group Hold 开始 */
    if(NT_SUCCESS(status))status=SensorWrite(c,0x3e00,(UCHAR)((half>>12)&0x0f));
    if(NT_SUCCESS(status))status=SensorWrite(c,0x3e01,(UCHAR)((half>>4)&0xff));
    if(NT_SUCCESS(status))status=SensorWrite(c,0x3e02,(UCHAR)((half&0x0f)<<4));
    if(stdAnalog) {
        if(NT_SUCCESS(status))status=SensorWrite(c,0x3e08,aCoarse);
        if(NT_SUCCESS(status))status=SensorWrite(c,0x3e09,aFine);
    }
    if(stdDigital) {
        if(NT_SUCCESS(status))status=SensorWrite(c,0x3e06,dCoarse);
        if(NT_SUCCESS(status))status=SensorWrite(c,0x3e07,dFine);
    }
    NTSTATUS released=SensorWrite(c,0x3812,0x30); /* Group Hold 提交 */
    if(NT_SUCCESS(status))status=released;
    if(NT_SUCCESS(status)){c->Info.Exposure=lines;c->Info.Gain=gain;}
    return status;
}
