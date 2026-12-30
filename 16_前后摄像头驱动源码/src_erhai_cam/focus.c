#include "cam.h"

/* erhai 后置 SC1300CS 搭配 ChipNext CN3927 (DW9714 兼容 10-bit VCM)，位于 GPIO 115/116 总线地址 0x0C */
static NTSTATUS Cn3927Write(CAM *c,UCHAR msb,UCHAR lsb) {
    UCHAR data[2]={msb,lsb};
    return CamRearI2cWriteRaw(c,0x0c,data,2);
}

static NTSTATUS Position(CAM *c,ULONG position) {
    if(position>1023)position=1023;
    UCHAR msb=(UCHAR)((position>>4)&0x3f);
    UCHAR lsb=(UCHAR)(((position&0x0f)<<4)|0x0f);
    NTSTATUS status=Cn3927Write(c,msb,lsb);
    if(NT_SUCCESS(status)){c->FocusPosition=position;c->FocusVerified=TRUE;}
    c->FocusStatus=status;
    return status;
}

NTSTATUS CamFocusInit(CAM *c) {
    /* 退出省电并平滑移至中位 480；若马达无响应则降级为定焦，绝不阻断相机点亮 */
    c->LensReady=FALSE;
    c->FocusPosition=480;
    c->FocusTarget=480;
    c->FocusFlags=QCAM_FOCUS_AUTO|QCAM_FOCUS_CONTINUOUS;
    c->FocusComplete=TRUE;
    c->FocusVerified=TRUE;
    c->FocusStatus=STATUS_SUCCESS;
    c->FocusCalibration.Valid=FALSE;

    NTSTATUS status=Cn3927Write(c,0xec,0xa3); /* 高级模式解锁（若支持） */
    if(NT_SUCCESS(status)) {
        Cn3927Write(c,0xa1,0x0d); /* DLC 模式 */
        Cn3927Write(c,0xf2,0x00); /* T_SRC */
        Cn3927Write(c,0xdc,0x51); /* 保护锁定 */
        status=Position(c,480);
    } else {
        /* 尝试标准 DW9714 直接定位 */
        status=Position(c,480);
    }
    if(NT_SUCCESS(status)) {
        c->LensReady=TRUE;
        c->FocusTarget=480;
    } else {
        /* 非致命降级 */
        c->FocusStatus=STATUS_SUCCESS;
    }
    return STATUS_SUCCESS;
}

NTSTATUS CamFocusStop(CAM *c) {
    if(!c->LensReady)return STATUS_SUCCESS;
    /* 平滑回零后待机，防止掉电撞击音圈 */
    while(c->FocusPosition>64) {
        if(!NT_SUCCESS(Position(c,c->FocusPosition-64)))break;
        CamDelay(4000);
    }
    Position(c,0);
    CamDelay(3000);
    Cn3927Write(c,0x80,0x00); /* Power-down */
    c->LensReady=FALSE;
    c->FocusWait=0;
    return STATUS_SUCCESS;
}

NTSTATUS CamFocusSet(CAM *c,const QCAM_FOCUS_OPTIONS *options) {
    BOOLEAN automatic=options->Flags==QCAM_FOCUS_AUTO||options->Flags==(QCAM_FOCUS_AUTO|QCAM_FOCUS_CONTINUOUS)||options->Flags==(QCAM_FOCUS_AUTO|QCAM_FOCUS_LOCK);
    if(!automatic&&options->Flags!=QCAM_FOCUS_MANUAL&&options->Flags!=QCAM_FOCUS_LOCK)return STATUS_NOT_SUPPORTED;
    if(options->Flags==QCAM_FOCUS_MANUAL&&(options->Position<QCAM_FOCUS_MIN||options->Position>QCAM_FOCUS_MAX))return STATUS_INVALID_PARAMETER;
    c->FocusFlags=options->Flags;
    c->FocusStatus=STATUS_SUCCESS;
    if(options->Flags==QCAM_FOCUS_MANUAL&&c->LensReady) {
        c->FocusTarget=options->Position;
        c->FocusComplete=FALSE;
    } else {
        /* 无 PDAF，自动/锁定模式直接收敛完成，保障系统相机 App 顺利出图 */
        c->FocusTarget=c->FocusPosition;
        c->FocusComplete=TRUE;
    }
    c->FocusVerified=TRUE;
    c->FocusWait=0;
    return STATUS_SUCCESS;
}

VOID CamFocusFrame(CAM *c) {
    if(!c->LensReady||!NT_SUCCESS(c->FocusStatus))return;
    if(c->FocusPosition!=c->FocusTarget) {
        LONG delta=(LONG)c->FocusTarget-(LONG)c->FocusPosition;
        ULONG position=(ULONG)((LONG)c->FocusPosition+(delta>48?48:delta<-48?-48:delta));
        Position(c,position);
        if(c->FocusPosition==c->FocusTarget)c->FocusComplete=TRUE;
    }
}

ULONG CamFocusState(CAM *c) {
    if(!c->LensReady)return 3; /* 定焦视为已合焦 */
    if(!NT_SUCCESS(c->FocusStatus))return 4;
    if(c->FocusPosition!=c->FocusTarget)return 2;
    return 3;
}
