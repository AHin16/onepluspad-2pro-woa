#include "adapter.h"
#include "dpu.h"

static volatile LONG gAllowLowHzGame=0;
static volatile LONG gDisableHwScale=0;

static VOID LoadScalingMode(A830_ADAPTER *a) {
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return;
    LONG mode=0; /* 默认 0：非原生分辨率一律全屏铺满（零黑边）；1=遵循 VidPN；2=强制等比居中 */
    LONG allowLowHz=0;
    LONG disableHwScale=0;
    UNICODE_STRING path;RtlInitUnicodeString(&path,L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu");
    OBJECT_ATTRIBUTES attributes;InitializeObjectAttributes(&attributes,&path,OBJ_KERNEL_HANDLE|OBJ_CASE_INSENSITIVE,NULL,NULL);
    HANDLE key;
    if(NT_SUCCESS(ZwOpenKey(&key,KEY_QUERY_VALUE,&attributes))) {
        UNICODE_STRING name;RtlInitUnicodeString(&name,L"ScalingMode");ULONG length=0;
        UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION)+sizeof(ULONG)];
        PKEY_VALUE_PARTIAL_INFORMATION info=(PVOID)buffer;
        if(NT_SUCCESS(ZwQueryValueKey(key,&name,KeyValuePartialInformation,buffer,sizeof(buffer),&length)) &&
           info->Type==REG_DWORD && info->DataLength==sizeof(ULONG)) {
            ULONG v=*(PULONG)info->Data;
            if(v<=2u)mode=(LONG)v;
        }
        RtlInitUnicodeString(&name,L"AllowLowHzGame");length=0;
        if(NT_SUCCESS(ZwQueryValueKey(key,&name,KeyValuePartialInformation,buffer,sizeof(buffer),&length)) &&
           info->Type==REG_DWORD && info->DataLength==sizeof(ULONG)) {
            allowLowHz=(*(PULONG)info->Data)?1:0;
        }
        RtlInitUnicodeString(&name,L"DisableHwScale");length=0;
        if(NT_SUCCESS(ZwQueryValueKey(key,&name,KeyValuePartialInformation,buffer,sizeof(buffer),&length)) &&
           info->Type==REG_DWORD && info->DataLength==sizeof(ULONG)) {
            disableHwScale=(*(PULONG)info->Data)?1:0;
        }
        ZwClose(key);
    }
    InterlockedExchange(&a->ScalingMode,mode);
    InterlockedExchange(&gAllowLowHzGame,allowLowHz);
    InterlockedExchange(&gDisableHwScale,disableHwScale);
}
BOOLEAN A830DisplayWantHwScale(const A830_ADAPTER *a) {
    if(!a || ReadAcquire(&gDisableHwScale) || ReadAcquire(&a->DisplayRotation)!=1)return FALSE;
    LONG ovScale=ReadAcquire(&a->ScalingMode);
    if(ovScale==0)return TRUE;
    if(ovScale==1) {
        LONG ss=ReadAcquire(&a->SourceScaling);
        return ss!=D3DKMDT_VPPS_ASPECTRATIOCENTEREDMAX && ss!=D3DKMDT_VPPS_CENTERED;
    }
    return FALSE;
}
typedef struct _ERHAI_POST_DISPLAY_CACHE {
    ULONG Width;
    ULONG Height;
    ULONG Pitch;
    ULONG ColorFormat;
    ULONGLONG PhysAddr;
} ERHAI_POST_DISPLAY_CACHE;

static VOID SavePostDisplayCache(const DXGK_DISPLAY_INFORMATION *d) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !d || !d->Width || !d->Height || !d->PhysicAddress.QuadPart) return;
    ERHAI_POST_DISPLAY_CACHE c = { d->Width, d->Height, d->Pitch, (ULONG)d->ColorFormat, (ULONGLONG)d->PhysicAddress.QuadPart };
    UNICODE_STRING path; RtlInitUnicodeString(&path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu");
    OBJECT_ATTRIBUTES attr; InitializeObjectAttributes(&attr, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    HANDLE key = NULL;
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_SET_VALUE, &attr))) {
        UNICODE_STRING name; RtlInitUnicodeString(&name, L"ErhaiLastPostDisplay");
        ZwSetValueKey(key, &name, 0, REG_BINARY, &c, sizeof(c));
        ZwClose(key);
    }
}

static BOOLEAN LoadPostDisplayCache(DXGK_DISPLAY_INFORMATION *d) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !d) return FALSE;
    UNICODE_STRING path; RtlInitUnicodeString(&path, L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcom_gpu");
    OBJECT_ATTRIBUTES attr; InitializeObjectAttributes(&attr, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    HANDLE key = NULL;
    BOOLEAN ok = FALSE;
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &attr))) {
        UNICODE_STRING name; RtlInitUnicodeString(&name, L"ErhaiLastPostDisplay");
        ULONG len = 0;
        UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ERHAI_POST_DISPLAY_CACHE)];
        PKEY_VALUE_PARTIAL_INFORMATION info = (PVOID)buf;
        if (NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, buf, sizeof(buf), &len)) &&
            info->Type == REG_BINARY && info->DataLength == sizeof(ERHAI_POST_DISPLAY_CACHE)) {
            const ERHAI_POST_DISPLAY_CACHE *c = (const ERHAI_POST_DISPLAY_CACHE *)info->Data;
            if (c->Width && c->Height && c->Pitch >= c->Width * 4 && c->PhysAddr) {
                d->Width = c->Width;
                d->Height = c->Height;
                d->Pitch = c->Pitch;
                d->ColorFormat = (D3DDDIFORMAT)c->ColorFormat;
                d->PhysicAddress.QuadPart = (LONGLONG)c->PhysAddr;
                d->TargetId = 0;
                d->AcpiId = 0;
                ok = TRUE;
            }
        }
        ZwClose(key);
    }
    return ok;
}

static BOOLEAN ProbeDpuPostDisplayFallback(DXGK_DISPLAY_INFORMATION *d) {
    /* 若热重启或异常重启后 dxgkrnl 未提供 POST 帧缓冲信息，尝试从正在扫屏的 DPU SSPP 硬件寄存器读取当前物理基址 */
    if (!d) return FALSE;
    PHYSICAL_ADDRESS p; p.QuadPart = 0xAE05000ULL; /* VIG0 / DMA0 SSPP 基址区 */
    PUCHAR m = MmMapIoSpaceEx(p, 0x2000, PAGE_READONLY | PAGE_NOCACHE);
    ULONGLONG fbPhys = 0;
    if (m) {
        ULONG addr0 = READ_REGISTER_ULONG((PULONG)(m + 0x14));
        if (addr0 && addr0 != MAXULONG && (addr0 & 0xFFF) == 0) fbPhys = addr0;
        MmUnmapIoSpace(m, 0x2000);
    }
    if (!fbPhys) fbPhys = 0xCF0E8000ULL; /* OnePlus Pad 2 Pro UEFI GOP 默认帧缓冲物理地址兜底 */
    d->Width = 3392;
    d->Height = 2400;
    d->Pitch = 3392 * 4;
    d->ColorFormat = D3DDDIFMT_A8R8G8B8;
    d->PhysicAddress.QuadPart = (LONGLONG)fbPhys;
    d->TargetId = 0;
    d->AcpiId = 0;
    return TRUE;
}

NTSTATUS A830DisplayStart(A830_ADAPTER *a) {
    NTSTATUS status=a->Dxgk.DxgkCbAcquirePostDisplayOwnership(a->Dxgk.DeviceHandle,&a->DisplayInfo);
    DXGK_DISPLAY_INFORMATION *d=&a->DisplayInfo;
    if(!NT_SUCCESS(status) || !NT_SUCCESS(A830DisplayLayout(d,&a->FramebufferSize))) {
        /* 热重启设备、重装驱动或强制断电后 dxgkrnl 可能返回空 DisplayInfo (Width=0/Phys=0)，回退上次有效 GOP 布局 */
        if(!LoadPostDisplayCache(d) || !NT_SUCCESS(A830DisplayLayout(d,&a->FramebufferSize))) {
            ProbeDpuPostDisplayFallback(d);
        }
        status=A830DisplayLayout(d,&a->FramebufferSize);
        if(!NT_SUCCESS(status))return status;
    } else {
        SavePostDisplayCache(d);
    }

    a->SourceFormat=d->ColorFormat;
    InterlockedExchange(&a->SourceWidth,(LONG)d->Width);
    InterlockedExchange(&a->SourceHeight,(LONG)d->Height);
    InterlockedExchange(&a->SourceScaling,(LONG)D3DKMDT_VPPS_IDENTITY);
    LoadScalingMode(a);
    InterlockedExchange(&a->HdrEnabled,0);InterlockedExchange(&a->RefreshRate,120);
    InterlockedExchange(&a->DisplayBlanked,0);
    a->PanelOn=a->AdapterOn=a->MonitorOn=TRUE;return STATUS_SUCCESS;
}
VOID A830DisplayStop(A830_ADAPTER *a) {
    if(!NT_SUCCESS(A830DpuStop(a)))return;
    a->FramebufferSize=0;
}
static NTSTATUS Interface(A830_ADAPTER *a,D3DKMDT_HVIDPN h,const DXGK_VIDPN_INTERFACE **v) {
    return a->Dxgk.DxgkCbQueryVidPnInterface(h,DXGK_VIDPN_INTERFACE_VERSION_V1,v);
}
static ULONG SignalRate(A830_ADAPTER *a,const D3DKMDT_VIDEO_SIGNAL_INFO *s) {
    if(s->ActiveSize.cx!=a->DisplayInfo.Width || s->ActiveSize.cy!=a->DisplayInfo.Height || !s->VSyncFreq.Denominator)return 0;
    ULONGLONG n=s->VSyncFreq.Numerator,d=s->VSyncFreq.Denominator;
    for(ULONG i=0;i<(A830DpuCanRefresh(a)?RTL_NUMBER_OF(A830RefreshRates):1u);i++) {
        ULONG hz=A830RefreshRates[i];ULONGLONG expected=hz*d,error=n>expected?n-expected:expected-n;
        if(error*100<=d)return hz;
    }
    return 0;
}
static D3DKMDT_VIDEO_SIGNAL_INFO ExtModeSignal(const A830_DP_MODE *m) {
    D3DKMDT_VIDEO_SIGNAL_INFO s={0};
    ULONG htotal=m->Width+m->Hfp+m->Hsync+m->Hbp;
    ULONG vtotal=m->Height+m->Vfp+m->Vsync+m->Vbp;
    s.VideoStandard=D3DKMDT_VSS_OTHER;
    s.ActiveSize.cx=m->Width;s.ActiveSize.cy=m->Height;
    s.TotalSize.cx=htotal;s.TotalSize.cy=vtotal;
    s.PixelRate=(UINT64)m->PixelKhz*1000ULL;
    s.VSyncFreq.Numerator=(UINT)s.PixelRate;s.VSyncFreq.Denominator=htotal*vtotal;
    s.HSyncFreq.Numerator=(UINT)s.PixelRate;s.HSyncFreq.Denominator=htotal;
    s.ScanLineOrdering=D3DDDI_VSSLO_PROGRESSIVE;
    return s;
}
static BOOLEAN ExtSignalValid(const A830_DP_SNAPSHOT *sn,const D3DKMDT_VIDEO_SIGNAL_INFO *s,ULONG *outHz) {
    if(!sn || !sn->Connected || !s->VSyncFreq.Denominator)return FALSE;
    ULONG hz=(ULONG)(((ULONGLONG)s->VSyncFreq.Numerator+s->VSyncFreq.Denominator/2)/s->VSyncFreq.Denominator);
    for(ULONG i=0;i<sn->ModeCount;i++) {
        ULONG mhz=(sn->Modes[i].Refresh16_16+32768u)>>16;
        if(sn->Modes[i].Width==s->ActiveSize.cx && sn->Modes[i].Height==s->ActiveSize.cy &&
           mhz+2u>=hz && mhz<=hz+2u) {
            if(outHz)*outHz=mhz;
            return TRUE;
        }
    }
    return FALSE;
}
static BOOLEAN SourceModeValidFor(const A830_ADAPTER *a,ULONG sourceId,const D3DKMDT_VIDPN_SOURCE_MODE *m) {
    if(m->Type!=D3DKMDT_RMT_GRAPHICS)return FALSE;
    const D3DKMDT_GRAPHICS_RENDERING_FORMAT *g=&m->Format.Graphics;
    ULONG maxW=(sourceId==0)?a->DisplayInfo.Width:3840u;
    ULONG maxH=(sourceId==0)?a->DisplayInfo.Height:2400u;
    return g->PrimSurfSize.cx>=640 && g->PrimSurfSize.cy>=400 &&
        g->PrimSurfSize.cx<=maxW && g->PrimSurfSize.cy<=maxH &&
        g->VisibleRegionSize.cx==g->PrimSurfSize.cx && g->VisibleRegionSize.cy==g->PrimSurfSize.cy &&
        g->Stride>=g->PrimSurfSize.cx*4 && g->Stride<=A830_SEGMENT_BYTES/g->PrimSurfSize.cy &&
        A830ScanoutFormat(g->PixelFormat);
}
static BOOLEAN PathValid(const A830_ADAPTER *a,const D3DKMDT_VIDPN_PRESENT_PATH *path,BOOLEAN unpinned) {
    if(path->VidPnSourceId>1 || path->VidPnTargetId>1)return FALSE;
    if(path->VidPnTargetId==1 && !A830DpIsConnected((PVOID)a))return FALSE;
    D3DKMDT_VIDPN_PRESENT_PATH_SCALING scaling=path->ContentTransformation.Scaling;
    BOOLEAN scalingOk=scaling==D3DKMDT_VPPS_IDENTITY ||
                      scaling==D3DKMDT_VPPS_CENTERED ||
                      scaling==D3DKMDT_VPPS_STRETCHED ||
                      scaling==D3DKMDT_VPPS_ASPECTRATIOCENTEREDMAX ||
                      (unpinned && scaling==D3DKMDT_VPPS_UNPINNED);
    BOOLEAN rotOk=(path->VidPnTargetId==0)
        ? (A830RotationSupported(path->ContentTransformation.Rotation) ||
           (unpinned && path->ContentTransformation.Rotation==D3DKMDT_VPPR_UNPINNED))
        : (path->ContentTransformation.Rotation==D3DKMDT_VPPR_IDENTITY ||
           (unpinned && path->ContentTransformation.Rotation==D3DKMDT_VPPR_UNPINNED));
    return rotOk && scalingOk;
}
static BOOLEAN IsNonNativeSourcePinned(A830_ADAPTER *a,D3DKMDT_HVIDPN h,const DXGK_VIDPN_INTERFACE *v) {
    D3DKMDT_HVIDPNSOURCEMODESET set;const DXGK_VIDPNSOURCEMODESET_INTERFACE *i;
    if(!NT_SUCCESS(v->pfnAcquireSourceModeSet(h,0,&set,&i)))return FALSE;
    const D3DKMDT_VIDPN_SOURCE_MODE *pinned=NULL;
    BOOLEAN nonNative=FALSE;
    if(NT_SUCCESS(i->pfnAcquirePinnedModeInfo(set,&pinned)) && pinned) {
        if(pinned->Type==D3DKMDT_RMT_GRAPHICS &&
           (pinned->Format.Graphics.PrimSurfSize.cx<a->DisplayInfo.Width ||
            pinned->Format.Graphics.PrimSurfSize.cy<a->DisplayInfo.Height)) {
            nonNative=TRUE;
        }
        i->pfnReleaseModeInfo(set,pinned);
    }
    v->pfnReleaseSourceModeSet(h,set);
    return nonNative;
}
static ULONG PinnedTargetRate(A830_ADAPTER *a,D3DKMDT_HVIDPN h,const DXGK_VIDPN_INTERFACE *v) {
    D3DKMDT_HVIDPNTARGETMODESET set;const DXGK_VIDPNTARGETMODESET_INTERFACE *i;
    if(!NT_SUCCESS(v->pfnAcquireTargetModeSet(h,0,&set,&i)))return 0;
    const D3DKMDT_VIDPN_TARGET_MODE *pinned=NULL;
    ULONG hz=0;
    if(NT_SUCCESS(i->pfnAcquirePinnedModeInfo(set,&pinned)) && pinned) {
        hz=SignalRate(a,&pinned->VideoSignalInfo);
        i->pfnReleaseModeInfo(set,pinned);
    }
    v->pfnReleaseTargetModeSet(h,set);
    return hz;
}
static NTSTATUS SourceModes(A830_ADAPTER *a,D3DKMDT_HVIDPN h,const DXGK_VIDPN_INTERFACE *v,ULONG sourceId) {
    if(sourceId==1) {
        A830_DP_SNAPSHOT sn;
        if(!A830DpGetSnapshot(a,&sn) || !sn.ModeCount)return STATUS_SUCCESS;
        D3DKMDT_HVIDPNSOURCEMODESET set;const DXGK_VIDPNSOURCEMODESET_INTERFACE *i;
        NTSTATUS acquired=v->pfnAcquireSourceModeSet(h,1,&set,&i);
        if(NT_SUCCESS(acquired)) {
            const D3DKMDT_VIDPN_SOURCE_MODE *pinned=NULL;NTSTATUS ps=i->pfnAcquirePinnedModeInfo(set,&pinned);
            if(NT_SUCCESS(ps) && pinned) {
                BOOLEAN valid=SourceModeValidFor(a,1,pinned);
                i->pfnReleaseModeInfo(set,pinned);v->pfnReleaseSourceModeSet(h,set);
                return valid?STATUS_SUCCESS:STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE;
            }
            v->pfnReleaseSourceModeSet(h,set);
            if(!NT_SUCCESS(ps))return ps;
        }
        NTSTATUS status=v->pfnCreateNewSourceModeSet(h,1,&set,&i);if(!NT_SUCCESS(status))return status;
        ULONG fmts[]={D3DDDIFMT_A8R8G8B8,D3DDDIFMT_A8B8G8R8};
        for(ULONG k=0;NT_SUCCESS(status) && k<sn.ModeCount;k++) {
            ULONG w=sn.Modes[k].Width,ht=sn.Modes[k].Height;
            for(ULONG f=0;NT_SUCCESS(status) && f<RTL_NUMBER_OF(fmts);f++) {
                D3DKMDT_VIDPN_SOURCE_MODE *m=NULL;status=i->pfnCreateNewModeInfo(set,&m);if(!NT_SUCCESS(status))break;
                m->Type=D3DKMDT_RMT_GRAPHICS;m->Format.Graphics.PrimSurfSize.cx=w;m->Format.Graphics.PrimSurfSize.cy=ht;
                m->Format.Graphics.VisibleRegionSize=m->Format.Graphics.PrimSurfSize;
                m->Format.Graphics.Stride=(w*4+255)&~255u;m->Format.Graphics.PixelFormat=fmts[f];
                m->Format.Graphics.ColorBasis=D3DKMDT_CB_SRGB;m->Format.Graphics.PixelValueAccessMode=D3DKMDT_PVAM_DIRECT;
                status=i->pfnAddMode(set,m);if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(set,m);
                if(status==STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)status=STATUS_SUCCESS;
            }
        }
        if(NT_SUCCESS(status))status=v->pfnAssignSourceModeSet(h,1,set);
        if(!NT_SUCCESS(status))v->pfnReleaseSourceModeSet(h,set);
        return status;
    }
    BOOLEAN blockNonNative=A830DpuCanRefresh(a) && !ReadAcquire(&gAllowLowHzGame);
    if(blockNonNative) {
        ULONG pinnedHz=PinnedTargetRate(a,h,v);
        blockNonNative=(pinnedHz!=0 && pinnedHz<120);
    }
    D3DKMDT_HVIDPNSOURCEMODESET set;const DXGK_VIDPNSOURCEMODESET_INTERFACE *i;
    NTSTATUS acquired=v->pfnAcquireSourceModeSet(h,0,&set,&i);
    if(NT_SUCCESS(acquired)) {
        const D3DKMDT_VIDPN_SOURCE_MODE *pinned=NULL;NTSTATUS pinnedStatus=i->pfnAcquirePinnedModeInfo(set,&pinned);
        if(NT_SUCCESS(pinnedStatus) && pinned) {
            BOOLEAN valid=SourceModeValidFor(a,0,pinned);
            if(valid && blockNonNative &&
               (pinned->Format.Graphics.PrimSurfSize.cx<a->DisplayInfo.Width ||
                pinned->Format.Graphics.PrimSurfSize.cy<a->DisplayInfo.Height)) {
                valid=FALSE;
            }
            i->pfnReleaseModeInfo(set,pinned);v->pfnReleaseSourceModeSet(h,set);
            return valid?STATUS_SUCCESS:STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE;
        }
        v->pfnReleaseSourceModeSet(h,set);
        if(!NT_SUCCESS(pinnedStatus))return pinnedStatus;
    }
    NTSTATUS status=v->pfnCreateNewSourceModeSet(h,0,&set,&i);if(!NT_SUCCESS(status))return status;
    ULONG dpuFormats[]={D3DDDIFMT_A8R8G8B8,D3DDDIFMT_A8B8G8R8,D3DDDIFMT_A2B10G10R10,D3DDDIFMT_A2R10G10B10};
    ULONG fallbackFormats[]={D3DDDIFMT_A8R8G8B8,D3DDDIFMT_X8R8G8B8};
    const ULONG *formats=A830DpuEnabled(a)?dpuFormats:fallbackFormats;
    ULONG count=A830DpuEnabled(a)?RTL_NUMBER_OF(dpuFormats):RTL_NUMBER_OF(fallbackFormats);
    for(ULONG n=0;NT_SUCCESS(status) && n<count;n++) {
        D3DKMDT_VIDPN_SOURCE_MODE *m=NULL;status=i->pfnCreateNewModeInfo(set,&m);if(!NT_SUCCESS(status))break;
        m->Type=D3DKMDT_RMT_GRAPHICS;m->Format.Graphics.PrimSurfSize.cx=a->DisplayInfo.Width;
        m->Format.Graphics.PrimSurfSize.cy=a->DisplayInfo.Height;m->Format.Graphics.VisibleRegionSize=m->Format.Graphics.PrimSurfSize;
        m->Format.Graphics.Stride=(a->DisplayInfo.Width*4+255)&~255u;m->Format.Graphics.PixelFormat=formats[n];
        m->Format.Graphics.ColorBasis=D3DKMDT_CB_SCRGB;m->Format.Graphics.PixelValueAccessMode=D3DKMDT_PVAM_DIRECT;
        status=i->pfnAddMode(set,m);if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(set,m);
    }
    /* 追加全系统通用多分辨率：
       1) 严格原生 106:75 (7:5) 同比例档位（与 3392x2400 零误差：零黑边且零画面变形，
          其中 1696x1200 / 848x600 为 2x/4x 整数点对点清晰缩放）；
       2) 常用 16:10 / 16:9 / 4:3 档位（默认经 KMD 全屏铺满零黑边）。 */
    static const struct { ULONG W,H; } ExtraModes[]={
        {2968,2100},{2544,1800},{2120,1500},{1696,1200},{1272,900},{848,600},
        {2560,1600},{2560,1440},
        {1920,1440},{1920,1200},{1920,1080},
        {1680,1050},{1600,1200},{1600,900},
        {1440,900},{1366,768},{1280,800},{1280,720},
        {1024,768},{800,600},{800,450}
    };
    ULONG extraFormats[]={D3DDDIFMT_A8R8G8B8,D3DDDIFMT_A8B8G8R8};
    ULONG extraFmtCount=A830DpuEnabled(a)?2u:1u;
    for(ULONG e=0;!blockNonNative && NT_SUCCESS(status) && e<RTL_NUMBER_OF(ExtraModes);e++) {
        ULONG ew=ExtraModes[e].W,eh=ExtraModes[e].H;
        if(ew>=a->DisplayInfo.Width && eh>=a->DisplayInfo.Height)continue;
        if(ew>a->DisplayInfo.Width || eh>a->DisplayInfo.Height)continue;
        for(ULONG n=0;NT_SUCCESS(status) && n<extraFmtCount;n++) {
            D3DKMDT_VIDPN_SOURCE_MODE *m=NULL;status=i->pfnCreateNewModeInfo(set,&m);if(!NT_SUCCESS(status))break;
            m->Type=D3DKMDT_RMT_GRAPHICS;m->Format.Graphics.PrimSurfSize.cx=ew;
            m->Format.Graphics.PrimSurfSize.cy=eh;m->Format.Graphics.VisibleRegionSize=m->Format.Graphics.PrimSurfSize;
            m->Format.Graphics.Stride=(ew*4+255)&~255u;m->Format.Graphics.PixelFormat=extraFormats[n];
            m->Format.Graphics.ColorBasis=D3DKMDT_CB_SCRGB;m->Format.Graphics.PixelValueAccessMode=D3DKMDT_PVAM_DIRECT;
            status=i->pfnAddMode(set,m);if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(set,m);
            if(status==STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)status=STATUS_SUCCESS;
        }
    }
    if(NT_SUCCESS(status))status=v->pfnAssignSourceModeSet(h,0,set);
    if(!NT_SUCCESS(status))v->pfnReleaseSourceModeSet(h,set);return status;
}
static NTSTATUS TargetModes(A830_ADAPTER *a,D3DKMDT_HVIDPN h,const DXGK_VIDPN_INTERFACE *v,ULONG targetId) {
    if(targetId==1) {
        A830_DP_SNAPSHOT sn;
        if(!A830DpGetSnapshot(a,&sn) || !sn.ModeCount)return STATUS_SUCCESS;
        D3DKMDT_HVIDPNTARGETMODESET set;const DXGK_VIDPNTARGETMODESET_INTERFACE *i;
        NTSTATUS acquired=v->pfnAcquireTargetModeSet(h,1,&set,&i);
        if(NT_SUCCESS(acquired)) {
            const D3DKMDT_VIDPN_TARGET_MODE *pinned=NULL;NTSTATUS ps=i->pfnAcquirePinnedModeInfo(set,&pinned);
            if(NT_SUCCESS(ps) && pinned) {
                BOOLEAN valid=ExtSignalValid(&sn,&pinned->VideoSignalInfo,NULL);
                i->pfnReleaseModeInfo(set,pinned);v->pfnReleaseTargetModeSet(h,set);
                return valid?STATUS_SUCCESS:STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET_MODE;
            }
            v->pfnReleaseTargetModeSet(h,set);
            if(!NT_SUCCESS(ps))return ps;
        }
        NTSTATUS status=v->pfnCreateNewTargetModeSet(h,1,&set,&i);if(!NT_SUCCESS(status))return status;
        for(ULONG n=0;NT_SUCCESS(status) && n<sn.ModeCount;n++) {
            D3DKMDT_VIDPN_TARGET_MODE *m=NULL;status=i->pfnCreateNewModeInfo(set,&m);if(!NT_SUCCESS(status))break;
            m->VideoSignalInfo=ExtModeSignal(&sn.Modes[n]);
            m->Preference=(n==sn.CurrentMode)?D3DKMDT_MP_PREFERRED:D3DKMDT_MP_NOTPREFERRED;
            m->WireFormatAndPreference.Rgb=D3DKMDT_BITS_PER_COMPONENT_08;
            status=i->pfnAddMode(set,m);if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(set,m);
            if(status==STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)status=STATUS_SUCCESS;
        }
        if(NT_SUCCESS(status))status=v->pfnAssignTargetModeSet(h,1,set);
        if(!NT_SUCCESS(status))v->pfnReleaseTargetModeSet(h,set);
        return status;
    }
    /* 非原生游戏分辨率（如 1600x900 全屏）默认仅暴露 >=120Hz（首选 120Hz = 60FPS 黄金 2 倍频 + 144Hz），
       防止全屏游戏锁死 60Hz 网格把 18~24ms 轻度波动放大成 33~57ms 断崖掉帧，同时避免 90Hz 的 3:2 抖动；
       桌面原生 3392x2400 保持 120/144/90/60Hz 全档位不变；设 AllowLowHzGame=1 可随时放开。 */
    BOOLEAN highHzOnly=A830DpuCanRefresh(a) && !ReadAcquire(&gAllowLowHzGame) && IsNonNativeSourcePinned(a,h,v);
    D3DKMDT_HVIDPNTARGETMODESET set;const DXGK_VIDPNTARGETMODESET_INTERFACE *i;
    NTSTATUS acquired=v->pfnAcquireTargetModeSet(h,0,&set,&i);
    if(NT_SUCCESS(acquired)) {
        const D3DKMDT_VIDPN_TARGET_MODE *pinned=NULL;NTSTATUS pinnedStatus=i->pfnAcquirePinnedModeInfo(set,&pinned);
        if(NT_SUCCESS(pinnedStatus) && pinned) {
            ULONG hz=SignalRate(a,&pinned->VideoSignalInfo);
            BOOLEAN valid=(hz!=0) && (!highHzOnly || hz>=120);
            i->pfnReleaseModeInfo(set,pinned);v->pfnReleaseTargetModeSet(h,set);
            return valid?STATUS_SUCCESS:STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET_MODE;
        }
        v->pfnReleaseTargetModeSet(h,set);
        if(!NT_SUCCESS(pinnedStatus))return pinnedStatus;
    }
    NTSTATUS status=v->pfnCreateNewTargetModeSet(h,0,&set,&i);if(!NT_SUCCESS(status))return status;
    ULONG added=0;
    for(ULONG n=0;NT_SUCCESS(status) && n<(A830DpuCanRefresh(a)?RTL_NUMBER_OF(A830RefreshRates):1u);n++) {
        ULONG hz=A830RefreshRates[n];
        if(highHzOnly && hz<120)continue;
        D3DKMDT_VIDPN_TARGET_MODE *m=NULL;status=i->pfnCreateNewModeInfo(set,&m);if(!NT_SUCCESS(status))break;
        m->VideoSignalInfo=A830SignalAtRate(a,hz);m->Preference=added?D3DKMDT_MP_NOTPREFERRED:D3DKMDT_MP_PREFERRED;
        m->WireFormatAndPreference.Rgb=D3DKMDT_BITS_PER_COMPONENT_08|(A830DpuEnabled(a)?D3DKMDT_BITS_PER_COMPONENT_10:0);
        status=i->pfnAddMode(set,m);if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(set,m);
        else added++;
    }
    if(NT_SUCCESS(status))status=v->pfnAssignTargetModeSet(h,0,set);
    if(!NT_SUCCESS(status))v->pfnReleaseTargetModeSet(h,set);return status;
}
static NTSTATUS APIENTRY Supported(HANDLE adapter,DXGKARG_ISSUPPORTEDVIDPN *p) {
    A830_ADAPTER *a=adapter;p->IsVidPnSupported=FALSE;if(!p->hDesiredVidPn){p->IsVidPnSupported=TRUE;return STATUS_SUCCESS;}
    const DXGK_VIDPN_INTERFACE *v;NTSTATUS status=Interface(a,p->hDesiredVidPn,&v);if(!NT_SUCCESS(status))return status;
    D3DKMDT_HVIDPNTOPOLOGY topology;const DXGK_VIDPNTOPOLOGY_INTERFACE *t;
    status=v->pfnGetTopology(p->hDesiredVidPn,&topology,&t);if(!NT_SUCCESS(status))return status;
    SIZE_T count=0;status=t->pfnGetNumPaths(topology,&count);if(!NT_SUCCESS(status))return status;
    if(!count){p->IsVidPnSupported=TRUE;return STATUS_SUCCESS;}
    if(count>2)return STATUS_SUCCESS;
    const D3DKMDT_VIDPN_PRESENT_PATH *path=NULL;
    status=t->pfnAcquireFirstPathInfo(topology,&path);if(!NT_SUCCESS(status))return status;
    ULONG targetMask=0;
    BOOLEAN ok=TRUE;
    while(path) {
        if(!PathValid(a,path,TRUE) || (targetMask&(1u<<path->VidPnTargetId))){ok=FALSE;}
        else targetMask|=1u<<path->VidPnTargetId;
        const D3DKMDT_VIDPN_PRESENT_PATH *next=NULL;
        NTSTATUS ns=t->pfnAcquireNextPathInfo(topology,path,&next);
        t->pfnReleasePathInfo(topology,path);
        path=(ns==STATUS_SUCCESS)?next:NULL;
    }
    p->IsVidPnSupported=ok;
    return STATUS_SUCCESS;
}
static NTSTATUS CofuncModes(HANDLE adapter,const DXGKARG_ENUMVIDPNCOFUNCMODALITY *p) {
    A830_ADAPTER *a=adapter;const DXGK_VIDPN_INTERFACE *v;
    NTSTATUS status=Interface(a,p->hConstrainingVidPn,&v);if(!NT_SUCCESS(status))return status;
    D3DKMDT_HVIDPNTOPOLOGY topology;const DXGK_VIDPNTOPOLOGY_INTERFACE *t;
    status=v->pfnGetTopology(p->hConstrainingVidPn,&topology,&t);if(!NT_SUCCESS(status))return status;
    ULONG srcMask=0,tgtMask=0;
    const D3DKMDT_VIDPN_PRESENT_PATH *path=NULL;
    status=t->pfnAcquireFirstPathInfo(topology,&path);
    if(status==STATUS_GRAPHICS_NO_MORE_ELEMENTS_IN_DATASET || status==STATUS_GRAPHICS_DATASET_IS_EMPTY)return STATUS_SUCCESS;
    if(!NT_SUCCESS(status))return status;
    while(path) {
        if(path->VidPnSourceId<=1)srcMask|=1u<<path->VidPnSourceId;
        if(path->VidPnTargetId<=1)tgtMask|=1u<<path->VidPnTargetId;
        D3DKMDT_VIDPN_PRESENT_PATH supported=*path;
        if(A830PathSupport(&supported,p)) {
            if(supported.VidPnTargetId==1) {
                RtlZeroMemory(&supported.ContentTransformation.RotationSupport,sizeof(supported.ContentTransformation.RotationSupport));
                supported.ContentTransformation.RotationSupport.Identity=1;
                supported.ContentTransformation.RotationSupport.Offset0=1;
            }
            (VOID)t->pfnUpdatePathSupportInfo(topology,&supported);
        }
        const D3DKMDT_VIDPN_PRESENT_PATH *next=NULL;
        NTSTATUS ns=t->pfnAcquireNextPathInfo(topology,path,&next);
        t->pfnReleasePathInfo(topology,path);
        path=(ns==STATUS_SUCCESS)?next:NULL;
    }
    for(ULONG s=0;NT_SUCCESS(status) && s<2;s++) {
        if(!(srcMask&(1u<<s)))continue;
        if(p->EnumPivotType==D3DKMDT_EPT_VIDPNSOURCE && p->EnumPivot.VidPnSourceId==s)continue;
        status=SourceModes(a,p->hConstrainingVidPn,v,s);
    }
    for(ULONG tg=0;NT_SUCCESS(status) && tg<2;tg++) {
        if(!(tgtMask&(1u<<tg)))continue;
        if(p->EnumPivotType==D3DKMDT_EPT_VIDPNTARGET && p->EnumPivot.VidPnTargetId==tg)continue;
        status=TargetModes(a,p->hConstrainingVidPn,v,tg);
    }
    return status;
}
static NTSTATUS APIENTRY Cofunc(HANDLE adapter,const DXGKARG_ENUMVIDPNCOFUNCMODALITY *p) {
    NTSTATUS status=CofuncModes(adapter,p);return status;
}
static NTSTATUS APIENTRY Recommend(HANDLE adapter,const DXGKARG_RECOMMENDFUNCTIONALVIDPN *p) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(p);return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}
static NTSTATUS APIENTRY Commit(HANDLE adapter,const DXGKARG_COMMITVIDPN *p) {
    A830_ADAPTER *a=adapter;
    if(p->AffectedVidPnSourceId>1 && p->AffectedVidPnSourceId!=D3DDDI_ID_ALL)return STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE;
    const DXGK_VIDPN_INTERFACE *v;NTSTATUS status=Interface(a,p->hFunctionalVidPn,&v);if(!NT_SUCCESS(status))return status;
    D3DKMDT_HVIDPNTOPOLOGY topology;const DXGK_VIDPNTOPOLOGY_INTERFACE *t;
    status=v->pfnGetTopology(p->hFunctionalVidPn,&topology,&t);if(!NT_SUCCESS(status))return status;
    SIZE_T count=0;status=t->pfnGetNumPaths(topology,&count);if(!NT_SUCCESS(status))return status;

    if(!count){
        a->ScanoutPitch=0;
        InterlockedExchange(&a->PrimaryPathActive,0);
        InterlockedExchange(&a->ExtPathActive,0);
        A830DpSetActive(a,FALSE);
        return STATUS_SUCCESS;
    }
    if(count>2)return STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED;
    BOOLEAN hasPrim=FALSE,hasExt=FALSE;
    ULONG primSrc=0,extSrc=1;
    D3DKMDT_VIDPN_PRESENT_PATH_SCALING primScaling=D3DKMDT_VPPS_IDENTITY;
    const D3DKMDT_VIDPN_PRESENT_PATH *path=NULL;
    status=t->pfnAcquireFirstPathInfo(topology,&path);if(!NT_SUCCESS(status))return status;
    BOOLEAN valid=TRUE;
    while(path) {
        if(!PathValid(a,path,FALSE)){valid=FALSE;}
        else if(path->VidPnTargetId==0){hasPrim=TRUE;primSrc=path->VidPnSourceId;primScaling=path->ContentTransformation.Scaling;}
        else if(path->VidPnTargetId==1){hasExt=TRUE;extSrc=path->VidPnSourceId;}
        const D3DKMDT_VIDPN_PRESENT_PATH *next=NULL;
        NTSTATUS ns=t->pfnAcquireNextPathInfo(topology,path,&next);
        t->pfnReleasePathInfo(topology,path);
        path=(ns==STATUS_SUCCESS)?next:NULL;
    }
    if(!valid)return STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED;

    InterlockedExchange(&a->PrimaryPathActive,hasPrim?1:0);
    InterlockedExchange(&a->PrimarySourceId,(LONG)primSrc);
    InterlockedExchange(&a->ExtPathActive,hasExt?1:0);
    InterlockedExchange(&a->ExtSourceId,(LONG)extSrc);
    A830DpSetActive(a,hasExt);
    if(hasExt)A830WakeDisplay(a);

    if(hasPrim) {
        InterlockedExchange(&a->SourceScaling,(LONG)primScaling);
        LoadScalingMode(a);
        D3DKMDT_HVIDPNSOURCEMODESET set;const DXGK_VIDPNSOURCEMODESET_INTERFACE *i;
        status=v->pfnAcquireSourceModeSet(p->hFunctionalVidPn,primSrc,&set,&i);if(!NT_SUCCESS(status))return status;
        const D3DKMDT_VIDPN_SOURCE_MODE *m=NULL;status=i->pfnAcquirePinnedModeInfo(set,&m);
        if(status==STATUS_GRAPHICS_MODE_NOT_PINNED && !m)status=STATUS_SUCCESS;
        if(NT_SUCCESS(status) && m) {
            if(!SourceModeValidFor(a,primSrc,m))status=STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE;
            if(NT_SUCCESS(status)) {
                a->SourceFormat=m->Format.Graphics.PixelFormat;
                InterlockedExchange(&a->SourceWidth,(LONG)m->Format.Graphics.PrimSurfSize.cx);
                InterlockedExchange(&a->SourceHeight,(LONG)m->Format.Graphics.PrimSurfSize.cy);
            }
            i->pfnReleaseModeInfo(set,m);
        }
        v->pfnReleaseSourceModeSet(p->hFunctionalVidPn,set);if(!NT_SUCCESS(status))return status;
        D3DKMDT_HVIDPNTARGETMODESET target;const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
        status=v->pfnAcquireTargetModeSet(p->hFunctionalVidPn,0,&target,&ti);if(!NT_SUCCESS(status))return status;
        const D3DKMDT_VIDPN_TARGET_MODE *tm=NULL;status=ti->pfnAcquirePinnedModeInfo(target,&tm);
        if(NT_SUCCESS(status) && tm) {
            ULONG hz=SignalRate(a,&tm->VideoSignalInfo);
            status=hz?A830DpuSetRefresh(a,hz):STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET_MODE;
            ti->pfnReleaseModeInfo(target,tm);
        } else if(status==STATUS_GRAPHICS_MODE_NOT_PINNED)status=STATUS_SUCCESS;
        v->pfnReleaseTargetModeSet(p->hFunctionalVidPn,target);if(!NT_SUCCESS(status))return status;
    }

    if(hasExt) {
        D3DKMDT_HVIDPNSOURCEMODESET set;const DXGK_VIDPNSOURCEMODESET_INTERFACE *i;
        status=v->pfnAcquireSourceModeSet(p->hFunctionalVidPn,extSrc,&set,&i);if(!NT_SUCCESS(status))return status;
        const D3DKMDT_VIDPN_SOURCE_MODE *m=NULL;status=i->pfnAcquirePinnedModeInfo(set,&m);
        if(status==STATUS_GRAPHICS_MODE_NOT_PINNED && !m)status=STATUS_SUCCESS;
        if(NT_SUCCESS(status) && m) {
            if(!SourceModeValidFor(a,extSrc,m))status=STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE;
            else {
                a->ExtFormat=m->Format.Graphics.PixelFormat;
                InterlockedExchange(&a->ExtWidth,(LONG)m->Format.Graphics.PrimSurfSize.cx);
                InterlockedExchange(&a->ExtHeight,(LONG)m->Format.Graphics.PrimSurfSize.cy);
            }
            i->pfnReleaseModeInfo(set,m);
        }
        v->pfnReleaseSourceModeSet(p->hFunctionalVidPn,set);if(!NT_SUCCESS(status))return status;

        D3DKMDT_HVIDPNTARGETMODESET target;const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
        status=v->pfnAcquireTargetModeSet(p->hFunctionalVidPn,1,&target,&ti);if(!NT_SUCCESS(status))return status;
        const D3DKMDT_VIDPN_TARGET_MODE *tm=NULL;status=ti->pfnAcquirePinnedModeInfo(target,&tm);
        if(NT_SUCCESS(status) && tm) {
            A830_DP_SNAPSHOT sn;
            ULONG extHz=60;
            if(!A830DpGetSnapshot(a,&sn) || !ExtSignalValid(&sn,&tm->VideoSignalInfo,&extHz)) {
                status=STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET_MODE;
            } else {
                A830DpSelectMode(a,tm->VideoSignalInfo.ActiveSize.cx,tm->VideoSignalInfo.ActiveSize.cy,extHz);
            }
            ti->pfnReleaseModeInfo(target,tm);
        } else if(status==STATUS_GRAPHICS_MODE_NOT_PINNED)status=STATUS_SUCCESS;
        v->pfnReleaseTargetModeSet(p->hFunctionalVidPn,target);
    }
    return status;
}
static NTSTATUS APIENTRY Timings(HANDLE adapter,DXGKARG_SETTIMINGSFROMVIDPN *p) {
    if(!p->pResultsFlags || p->PathCount>2 || (p->PathCount && !p->pSetTimingPathInfo))return STATUS_INVALID_PARAMETER;
    A830_ADAPTER *a=adapter;
    BOOLEAN hdr=a->HdrEnabled!=0;
    for(UINT idx=0;idx<p->PathCount;idx++) {
        DXGK_SET_TIMING_PATH_INFO *path=&p->pSetTimingPathInfo[idx];
        if(path->VidPnTargetId>1)return STATUS_INVALID_PARAMETER;
        if(path->VidPnTargetId==0 && path->Input.Active && !path->Input.PreserveInherited) {
            hdr=path->OutputWireColorSpace==D3DDDI_OUTPUT_WIRE_COLOR_SPACE_G2084_P2020;
            if(hdr && !A830DpuEnabled(a))return STATUS_NOT_SUPPORTED;
            if(!hdr && path->OutputWireColorSpace!=D3DDDI_OUTPUT_WIRE_COLOR_SPACE_G22_P709 &&
               path->OutputWireColorSpace!=D3DDDI_OUTPUT_WIRE_COLOR_SPACE_G22_P709_WCG)return STATUS_NOT_SUPPORTED;
            UINT bits=path->SelectedWireFormat.Rgb;
            if((bits!=D3DKMDT_BITS_PER_COMPONENT_08 && (bits!=D3DKMDT_BITS_PER_COMPONENT_10 || !A830DpuEnabled(a))) ||
               (hdr && bits!=D3DKMDT_BITS_PER_COMPONENT_10) ||
               path->SelectedWireFormat.YCbCr444 || path->SelectedWireFormat.YCbCr422 ||
               path->SelectedWireFormat.YCbCr420 || path->SelectedWireFormat.Intensity)return STATUS_NOT_SUPPORTED;
        }
    }
    DXGKARG_COMMITVIDPN commit={0};commit.hFunctionalVidPn=p->hFunctionalVidPn;commit.AffectedVidPnSourceId=D3DDDI_ID_ALL;
    NTSTATUS status=Commit(a,&commit);if(!NT_SUCCESS(status))return status;
    for(UINT idx=0;idx<p->PathCount;idx++) {
        DXGK_SET_TIMING_PATH_INFO *path=&p->pSetTimingPathInfo[idx];
        if(path->VidPnTargetId==0) {
            status=A830DisplayPower(a,0,path->Input.Active!=0);if(!NT_SUCCESS(status))return status;
        } else {
            A830DpSetActive(a,path->Input.Active!=0);
        }
    }
    InterlockedExchange(&a->HdrEnabled,hdr);p->pResultsFlags->Value=0;
    for(UINT idx=0;idx<p->PathCount;idx++) {
        DXGK_SET_TIMING_PATH_INFO *path=&p->pSetTimingPathInfo[idx];
        path->OutputFlags=0;
        RtlZeroMemory(&path->TargetState,sizeof(path->TargetState));path->TargetState.ConnectionChangeId=1;
        path->TargetState.ConnectionStatus=LinkConfigurationSucceeded;
        path->GlitchCause=DXGK_GLITCH_CAUSE_NONE;path->GlitchEffect=DXGK_GLITCH_EFFECT_SEAMLESS;
        path->GlitchDuration=DXGK_GLITCH_DURATION_NONE;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Colorimetry(HANDLE adapter,UINT target,DXGK_COLORIMETRY color) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(color);return target>1?STATUS_INVALID_PARAMETER:STATUS_SUCCESS;
}
static BOOLEAN CompatibleFallbackFormat(ULONG format,ULONG displayFormat) {
    if(format==displayFormat)return TRUE;
    return (format==D3DDDIFMT_A8R8G8B8 || format==D3DDDIFMT_X8R8G8B8) &&
           (displayFormat==D3DDDIFMT_A8R8G8B8 || displayFormat==D3DDDIFMT_X8R8G8B8);
}
static NTSTATUS SetAddress(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEADDRESS *p,ULONGLONG presentId);
VOID QcomGpuScanoutHintDirty(PVOID context,const RECT *rects,UINT count);
VOID QcomGpuScanoutCancelScale(PVOID context);
static VOID PushFrameToExtDp(A830_ADAPTER *a,A830_ALLOCATION *allocation,ULONGLONG address,ULONGLONG physical,ULONG pitch,ULONG srcW,ULONG srcH,ULONG format,ULONGLONG presentId) {
    if(!ReadAcquire(&a->ExtPathActive) || !A830DpuExtIsRunning(a))return;
    /* 快路径：物理连续 <4GiB 且分辨率与外接输出一致时，在显示中断锁下直接 0 拷贝无锁锁存 DMA0/DMA1 地址 */
    if((!allocation || allocation->Buffer.Contiguous) && physical && physical<=MAXULONG) {
        if(NT_SUCCESS(A830DpuExtFlip(a,physical,pitch,srcW,srcH,format,address,presentId)))return;
    }
    /* 回退路径（离散 BO 或镜像缩放）：严禁在 DIRQL 下做自旋锁/映射/整帧拷贝，投递至 PASSIVE_LEVEL 异步拷贝线程 */
    ULONGLONG segOff=address;
    if(segOff>=A830_SEGMENT_ADDRESS)segOff-=A830_SEGMENT_ADDRESS;
    (VOID)A830DpuExtQueueCopy(a,allocation,segOff,pitch,srcW,srcH,format,address,presentId);
}
static NTSTATUS SetAddress(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEADDRESS *p,ULONGLONG presentId) {
    A830_ADAPTER *a=adapter;
    if(p->VidPnSourceId>1 || !a->FramebufferSize || !a->Memory.Segment.Cpu)return STATUS_INVALID_PARAMETER;
    A830_ALLOCATION *allocation=p->hAllocation;
    BOOLEAN isPrim=ReadAcquire(&a->PrimaryPathActive) && ((ULONG)ReadAcquire(&a->PrimarySourceId)==p->VidPnSourceId);
    BOOLEAN isExt=ReadAcquire(&a->ExtPathActive) && ((ULONG)ReadAcquire(&a->ExtSourceId)==p->VidPnSourceId);
    if(!isPrim && isExt) {
        ULONG defW=(ULONG)ReadAcquire(&a->ExtWidth);if(!defW)defW=1920;
        ULONG defH=(ULONG)ReadAcquire(&a->ExtHeight);if(!defH)defH=1080;
        ULONG srcW=allocation?allocation->Resource.Width:defW;
        ULONG srcH=allocation?allocation->Resource.Height:defH;
        ULONG pitch=allocation?allocation->Resource.Pitch:((srcW*4+255)&~255u);
        ULONG format=allocation?allocation->Resource.Format:(a->ExtFormat?a->ExtFormat:D3DDDIFMT_A8R8G8B8);
        ULONGLONG address=(ULONGLONG)p->PrimaryAddress.QuadPart,physical=0;
        if(allocation && allocation->Buffer.Mdl) {
            physical=allocation->Buffer.Physical;
        } else {
            ULONGLONG offset=address;
            if(offset>=A830_SEGMENT_ADDRESS)offset-=A830_SEGMENT_ADDRESS;
            if(p->PrimarySegment==1 && offset<=A830_SEGMENT_BYTES)physical=a->Memory.Segment.Physical+offset;
        }
        PushFrameToExtDp(a,allocation,address,physical,pitch,srcW,srcH,format,presentId);
        return STATUS_SUCCESS;
    }
    BOOLEAN dpu=A830DpuEnabled(a);
    ULONG format=allocation?allocation->Resource.Format:a->SourceFormat;
    if(!A830ScanoutFormat(format) || (!dpu && !CompatibleFallbackFormat(format,(ULONG)a->DisplayInfo.ColorFormat)))return STATUS_NOT_SUPPORTED;
    ULONG defW=(ULONG)ReadAcquire(&a->SourceWidth);if(!defW || defW>a->DisplayInfo.Width)defW=a->DisplayInfo.Width;
    ULONG defH=(ULONG)ReadAcquire(&a->SourceHeight);if(!defH || defH>a->DisplayInfo.Height)defH=a->DisplayInfo.Height;
    BOOLEAN nativeSize=allocation?
        (allocation->Resource.Width==a->DisplayInfo.Width && allocation->Resource.Height==a->DisplayInfo.Height):
        (defW==a->DisplayInfo.Width && defH==a->DisplayInfo.Height);
    if(allocation) {
        if(allocation->Resource.Width<640 || allocation->Resource.Height<400 ||
           allocation->Resource.Width>a->DisplayInfo.Width || allocation->Resource.Height>a->DisplayInfo.Height ||
           allocation->Resource.Pitch<allocation->Resource.Width*4 ||
           allocation->Resource.Size<(SIZE_T)allocation->Resource.Pitch*allocation->Resource.Height) {
            return STATUS_INVALID_PARAMETER;
        }
    }
    ULONG srcW=allocation?allocation->Resource.Width:defW;
    ULONG srcH=allocation?allocation->Resource.Height:defH;
    ULONG pitch=allocation?allocation->Resource.Pitch:(defW*4+255)&~255u;
    SIZE_T bytes=(SIZE_T)pitch*srcH;
    ULONGLONG address=(ULONGLONG)p->PrimaryAddress.QuadPart,offset=0,physical;
    if(allocation && allocation->Buffer.Mdl) {
        physical=allocation->Buffer.Physical;
    } else {
        allocation=NULL;offset=address;
        if(offset>=A830_SEGMENT_ADDRESS)offset-=A830_SEGMENT_ADDRESS;
        if(p->PrimarySegment!=1 || offset>A830_SEGMENT_BYTES || bytes>A830_SEGMENT_BYTES-offset)return STATUS_INVALID_PARAMETER;
        physical=a->Memory.Segment.Physical+offset;
    }
    /* 判断是否允许走 DPU QSEED4 零拷贝无黑边硬件缩放（全屏铺满且未旋转、物理连续 <4GiB，可通过 DisableHwScale=1 回退） */
    BOOLEAN hwScaleOk=!nativeSize && A830DpuCanScale(a) && A830DisplayWantHwScale(a) &&
                      srcW>=640 && srcH>=400 && srcW<=a->DisplayInfo.Width && srcH<=a->DisplayInfo.Height;
    NTSTATUS status;
    if(dpu && (nativeSize || hwScaleOk) && !QcomGpuScanoutBusy(a) && (!allocation || allocation->Buffer.Contiguous) &&
       physical<=MAXULONG && bytes-1<=MAXULONG-physical) {
        QcomGpuScanoutCancelScale(a);
        if(allocation)InterlockedIncrement(&allocation->ScanoutReferences);
        status=A830DpuQueueScaled(a,physical,pitch,address,format,a->HdrEnabled!=0,presentId,srcW,srcH);
        if(allocation)InterlockedDecrement(&allocation->ScanoutReferences);
    } else {
        if(!QcomGpuScanoutEnabled(a))return STATUS_DEVICE_NOT_READY;
        if(!dpu)a->ScanoutPitch=pitch;
        status=QcomGpuScanoutQueue(a,allocation,offset,pitch,address,presentId);
    }
    if(isExt) {
        PushFrameToExtDp(a,allocation,address,physical,pitch,srcW,srcH,format,presentId);
    }
    if(NT_SUCCESS(status) && InterlockedExchange(&a->DisplayBlanked,0))A830WakeDisplay(a);
    return status;
}
static NTSTATUS APIENTRY Address(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEADDRESS *p) {
    return SetAddress(adapter,p,0);
}
static NTSTATUS APIENTRY OverlayAddress(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY *p) {
    if(p->VidPnSourceId>1 || p->PlaneCount>1 || (p->PlaneCount && (!p->pPlanes || p->pPlanes[0].LayerIndex)))return STATUS_INVALID_PARAMETER;
    if(!p->PlaneCount || !p->pPlanes[0].Enabled)return STATUS_SUCCESS;
    const DXGK_MULTIPLANE_OVERLAY_PLANE *plane=p->pPlanes;
    DXGKARG_SETVIDPNSOURCEADDRESS address={0};address.VidPnSourceId=p->VidPnSourceId;
    address.PrimarySegment=plane->AllocationSegment;
    address.PrimaryAddress=plane->AllocationAddress;address.hAllocation=plane->hAllocation;
    return Address(adapter,&address);
}
static NTSTATUS APIENTRY OverlayAddress2(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY2 *p) {
    if(p->VidPnSourceId>1 || p->PlaneCount>1 || (p->PlaneCount && (!p->pPlanes || p->pPlanes[0].LayerIndex)))return STATUS_INVALID_PARAMETER;
    if(!p->PlaneCount || !p->pPlanes[0].Enabled)return STATUS_SUCCESS;
    const DXGK_MULTIPLANE_OVERLAY_PLANE2 *plane=p->pPlanes;
    DXGKARG_SETVIDPNSOURCEADDRESS address={0};address.VidPnSourceId=p->VidPnSourceId;
    address.PrimarySegment=plane->AllocationSegment;
    address.PrimaryAddress=plane->AllocationAddress;address.hAllocation=plane->hAllocation;address.Flags=p->Flags;
    return Address(adapter,&address);
}
static NTSTATUS APIENTRY OverlayAddress3(HANDLE adapter,DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY3 *p) {
    p->OutputFlags.Value=0;
    if(p->VidPnSourceId>1 || (p->PlaneCount && !p->ppPlanes))return STATUS_INVALID_PARAMETER;
    if(!p->PlaneCount)return STATUS_SUCCESS;
    DXGK_MULTIPLANE_OVERLAY_PLANE3 *active=NULL;
    DXGK_MULTIPLANE_OVERLAY_PLANE3 *first=NULL;
    for(UINT i=0;i<p->PlaneCount;i++) {
        DXGK_MULTIPLANE_OVERLAY_PLANE3 *pl=p->ppPlanes[i];
        if(!pl)continue;
        pl->OutputFlags.Value=0;
        if(!first)first=pl;
        if(pl->InputFlags.Enabled) {
            if(!active || pl->LayerIndex==0)active=pl;
        }
    }
    if(!first)return STATUS_INVALID_PARAMETER;
    if(!active) {
        A830_ADAPTER *a=adapter;
        if(p->VidPnSourceId==1)return STATUS_SUCCESS;
        NTSTATUS status=QcomGpuScanoutQueueBlank(a,first->PresentId);
        if(NT_SUCCESS(status))InterlockedExchange(&a->VsyncNotificationType,DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2);
        return status;
    }
    DXGK_MULTIPLANE_OVERLAY_PLANE3 *plane=active;
    if(!plane->ContextCount || !plane->ppContextData || !plane->ppContextData[0])return STATUS_INVALID_PARAMETER;
    const DXGK_PRIMARYCONTEXTDATA *primary=plane->ppContextData[0];
    DXGKARG_SETVIDPNSOURCEADDRESS address={0};address.VidPnSourceId=p->VidPnSourceId;
    address.PrimarySegment=primary->SegmentId;
    address.PrimaryAddress=primary->SegmentAddress;address.hAllocation=primary->hAllocation;
    address.Flags.FlipImmediate=plane->InputFlags.FlipImmediate;address.Flags.FlipOnNextVSync=plane->InputFlags.FlipOnNextVSync;
    if(p->VidPnSourceId==0) {
        A830_ADAPTER *ad=adapter;
        const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES3 *pa=&plane->PlaneAttributes;
        LONG w=(LONG)ad->DisplayInfo.Width,h=(LONG)ad->DisplayInfo.Height;
        BOOLEAN identity=pa->SrcRect.left==0 && pa->SrcRect.top==0 && pa->SrcRect.right==w && pa->SrcRect.bottom==h &&
            pa->DstRect.left==0 && pa->DstRect.top==0 && pa->DstRect.right==w && pa->DstRect.bottom==h &&
            (pa->Rotation==D3DDDI_ROTATION_IDENTITY || pa->Rotation==0);
        QcomGpuScanoutHintDirty(ad,identity?pa->pDirtyRects:NULL,identity?pa->DirtyRectCnt:0);
    }
    NTSTATUS status=SetAddress(adapter,&address,plane->PresentId);
    if(NT_SUCCESS(status))InterlockedExchange(&((A830_ADAPTER *)adapter)->VsyncNotificationType,
        DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2);
    return status;
}
static NTSTATUS APIENTRY OverlayCaps(HANDLE adapter,DXGKARG_GETMULTIPLANEOVERLAYCAPS *p) {
    UNREFERENCED_PARAMETER(adapter);if(p->VidPnSourceId>1)return STATUS_INVALID_PARAMETER;
    p->MaxPlanes=p->MaxRGBPlanes=1;p->MaxYUVPlanes=0;p->OverlayCaps.Value=0;
    p->OverlayCaps.Shared=1;
    ULONG one=0x3f800000u;RtlCopyMemory(&p->MaxStretchFactor,&one,sizeof(one));
    RtlCopyMemory(&p->MaxShrinkFactor,&one,sizeof(one));return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY PostCompositionCaps(HANDLE adapter,DXGKARG_GETPOSTCOMPOSITIONCAPS *p) {
    UNREFERENCED_PARAMETER(adapter);if(p->VidPnSourceId>1)return STATUS_INVALID_PARAMETER;
    ULONG one=0x3f800000u;RtlCopyMemory(&p->MaxStretchFactor,&one,sizeof(one));
    RtlCopyMemory(&p->MaxShrinkFactor,&one,sizeof(one));return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY OverlaySupport(HANDLE adapter,DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT *p) {
    UNREFERENCED_PARAMETER(adapter);p->Supported=FALSE;p->ReturnInfo.Value=0;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY OverlaySupport2(HANDLE adapter,DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT2 *p) {
    UNREFERENCED_PARAMETER(adapter);p->Supported=FALSE;p->ReturnInfo.Value=0;return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY OverlaySupport3(HANDLE adapter,DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT3 *p) {
    A830_ADAPTER *ad=adapter;
    p->Supported=FALSE;p->ReturnInfo.Value=0;
    if(p->PlaneCount==1 && p->ppPlanes && p->ppPlanes[0] &&
       p->ppPlanes[0]->VidPnSourceId<=1 && p->ppPlanes[0]->LayerIndex==0) {
        const DXGK_MULTIPLANE_OVERLAY_PLANE_WITH_SOURCE2 *plane=p->ppPlanes[0];
        const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES3 *a=&plane->PlaneAttributes;
        LONG sw=a->SrcRect.right-a->SrcRect.left,sh=a->SrcRect.bottom-a->SrcRect.top;
        LONG dw=a->DstRect.right-a->DstRect.left,dh=a->DstRect.bottom-a->DstRect.top;
        ULONG maxW=(plane->VidPnSourceId==0)?ad->DisplayInfo.Width:3840u;
        ULONG maxH=(plane->VidPnSourceId==0)?ad->DisplayInfo.Height:2400u;
        LONG pw=(LONG)maxW,ph=(LONG)maxH;
        BOOLEAN allocOk=TRUE;
        if(plane->hAllocation) {
            A830_ALLOCATION *al=plane->hAllocation;
            BOOLEAN dpu=A830DpuEnabled(ad);
            pw=(LONG)al->Resource.Width;ph=(LONG)al->Resource.Height;
            allocOk=al->Resource.Width>=640 && al->Resource.Height>=400 &&
                    al->Resource.Width<=maxW && al->Resource.Height<=maxH &&
                    al->Resource.Pitch>=al->Resource.Width*4 &&
                    al->Resource.Size>=(SIZE_T)al->Resource.Pitch*al->Resource.Height &&
                    A830ScanoutFormat(al->Resource.Format) &&
                    (dpu || CompatibleFallbackFormat(al->Resource.Format,(ULONG)ad->DisplayInfo.ColorFormat));
        }
        BOOLEAN postOk=TRUE;
        if(p->PostCompositionCount) {
            if(!p->ppPostComposition)postOk=FALSE;
            else for(UINT i=0;i<p->PostCompositionCount;i++) {
                const DXGK_MULTIPLANE_OVERLAY_POST_COMPOSITION_WITH_SOURCE *pc=p->ppPostComposition[i];
                if(!pc){postOk=FALSE;break;}
                const DXGK_MULTIPLANE_OVERLAY_POST_COMPOSITION *c=&pc->PostComposition;
                LONG psw=c->SrcRect.right-c->SrcRect.left,psh=c->SrcRect.bottom-c->SrcRect.top;
                LONG pdw=c->DstRect.right-c->DstRect.left,pdh=c->DstRect.bottom-c->DstRect.top;
                if((c->Rotation!=D3DDDI_ROTATION_IDENTITY && c->Rotation!=0) ||
                   psw!=pw || psh!=ph || pdw!=pw || pdh!=ph){postOk=FALSE;break;}
            }
        }
        if(allocOk && postOk &&
           (a->Rotation==D3DDDI_ROTATION_IDENTITY || a->Rotation==0) &&
           sw==pw && sh==ph && dw==pw && dh==ph)
            p->Supported=TRUE;
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Visible(HANDLE adapter,const DXGKARG_SETVIDPNSOURCEVISIBILITY *p) {
    UNREFERENCED_PARAMETER(adapter);
    return p->VidPnSourceId>1 && p->VidPnSourceId!=D3DDDI_ID_ALL?STATUS_INVALID_PARAMETER:STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Update(HANDLE adapter,const DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH *p) {
    A830_ADAPTER *a=adapter;
    if(p->VidPnPresentPathInfo.VidPnSourceId>1 || p->VidPnPresentPathInfo.VidPnTargetId>1)return STATUS_INVALID_PARAMETER;
    if(!PathValid(a,&p->VidPnPresentPathInfo,FALSE))return STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED;
    if(p->VidPnPresentPathInfo.VidPnTargetId==0) {
        InterlockedExchange(&a->SourceScaling,(LONG)p->VidPnPresentPathInfo.ContentTransformation.Scaling);
        LoadScalingMode(a);
    }
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY MonitorModes(HANDLE adapter,const DXGKARG_RECOMMENDMONITORMODES *p) {
    A830_ADAPTER *a=adapter;if(p->VideoPresentTargetId>1)return STATUS_INVALID_PARAMETER;
    const DXGK_MONITORSOURCEMODESET_INTERFACE *i=p->pMonitorSourceModeSetInterface;
    NTSTATUS status=STATUS_SUCCESS;
    if(p->VideoPresentTargetId==1) {
        A830_DP_SNAPSHOT sn;
        if(!A830DpGetSnapshot(a,&sn) || !sn.ModeCount)return STATUS_SUCCESS;
        for(ULONG n=0;NT_SUCCESS(status) && n<sn.ModeCount;n++) {
            D3DKMDT_MONITOR_SOURCE_MODE *m=NULL;status=i->pfnCreateNewModeInfo(p->hMonitorSourceModeSet,&m);if(!NT_SUCCESS(status))break;
            m->VideoSignalInfo=ExtModeSignal(&sn.Modes[n]);m->Origin=D3DKMDT_MCO_DRIVER;
            m->Preference=(n==sn.CurrentMode)?D3DKMDT_MP_PREFERRED:D3DKMDT_MP_NOTPREFERRED;
            m->ColorBasis=D3DKMDT_CB_SRGB;m->ColorCoeffDynamicRanges.FirstChannel=8;m->ColorCoeffDynamicRanges.SecondChannel=8;
            m->ColorCoeffDynamicRanges.ThirdChannel=8;m->ColorCoeffDynamicRanges.FourthChannel=0;
            status=i->pfnAddMode(p->hMonitorSourceModeSet,m);
            if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(p->hMonitorSourceModeSet,m);
            if(status==STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)status=STATUS_SUCCESS;
        }
        return status;
    }
    ULONG bits=A830DpuEnabled(a)?10u:8u;
    for(ULONG n=0;NT_SUCCESS(status) && n<(A830DpuCanRefresh(a)?RTL_NUMBER_OF(A830RefreshRates):1u);n++) {
        D3DKMDT_MONITOR_SOURCE_MODE *m=NULL;status=i->pfnCreateNewModeInfo(p->hMonitorSourceModeSet,&m);if(!NT_SUCCESS(status))break;
        m->VideoSignalInfo=A830SignalAtRate(a,A830RefreshRates[n]);m->Origin=D3DKMDT_MCO_DRIVER;
        m->Preference=n?D3DKMDT_MP_NOTPREFERRED:D3DKMDT_MP_PREFERRED;
        m->ColorBasis=D3DKMDT_CB_SRGB;m->ColorCoeffDynamicRanges.FirstChannel=bits;m->ColorCoeffDynamicRanges.SecondChannel=bits;
        m->ColorCoeffDynamicRanges.ThirdChannel=bits;m->ColorCoeffDynamicRanges.FourthChannel=0;
        status=i->pfnAddMode(p->hMonitorSourceModeSet,m);
        if(!NT_SUCCESS(status))i->pfnReleaseModeInfo(p->hMonitorSourceModeSet,m);
        if(status==STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)status=STATUS_SUCCESS;
    }
    return status;
}
static NTSTATUS APIENTRY HardwareCaps(HANDLE adapter,DXGKARG_QUERYVIDPNHWCAPABILITY *p) {
    UNREFERENCED_PARAMETER(adapter);if(p->SourceId>1 || p->TargetId>1)return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(&p->VidPnHWCaps,sizeof(p->VidPnHWCaps));
    p->VidPnHWCaps.DriverRotation=(p->TargetId==0);
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY Palette(HANDLE adapter,const DXGKARG_SETPALETTE *p) {
    UNREFERENCED_PARAMETER(adapter);UNREFERENCED_PARAMETER(p);return STATUS_NOT_SUPPORTED;
}
static NTSTATUS APIENTRY PointerPosition(HANDLE adapter,const DXGKARG_SETPOINTERPOSITION *p) {
    if(!p || p->VidPnSourceId>1)return STATUS_INVALID_PARAMETER;
    if(p->VidPnSourceId==1)return STATUS_SUCCESS;
    return A830DpuSetPointerPosition(adapter,p);
}
static NTSTATUS APIENTRY PointerShape(HANDLE adapter,const DXGKARG_SETPOINTERSHAPE *p) {
    if(!p || p->VidPnSourceId>1)return STATUS_INVALID_PARAMETER;
    if(p->VidPnSourceId==1)return STATUS_NOT_SUPPORTED;
    return A830DpuSetPointerShape(adapter,p);
}
static NTSTATUS APIENTRY ScanLine(HANDLE adapter,DXGKARG_GETSCANLINE *p) {
    UNREFERENCED_PARAMETER(adapter);
    if(p->VidPnTargetId>1)return STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_TARGET;
    return STATUS_NOT_SUPPORTED;
}
static NTSTATUS StopOwnership(PVOID context,D3DDDI_VIDEO_PRESENT_TARGET_ID target,DXGK_DISPLAY_INFORMATION *display) {
    A830_ADAPTER *a=context;if(target>1 && target!=D3DDDI_ID_UNINITIALIZED)return STATUS_INVALID_PARAMETER;
    *display=a->DisplayInfo;return A830AdapterStop(a);
}
VOID A830DisplayDdi(DRIVER_INITIALIZATION_DATA *d) {
    d->DxgkDdiSetPalette=Palette;d->DxgkDdiSetPointerPosition=PointerPosition;d->DxgkDdiSetPointerShape=PointerShape;
    d->DxgkDdiGetScanLine=ScanLine;
    d->DxgkDdiIsSupportedVidPn=Supported;d->DxgkDdiRecommendFunctionalVidPn=Recommend;
    d->DxgkDdiEnumVidPnCofuncModality=Cofunc;d->DxgkDdiCommitVidPn=Commit;
    d->DxgkDdiSetTimingsFromVidPn=Timings;d->DxgkDdiSetTargetAdjustedColorimetry=Colorimetry;
    d->DxgkDdiSetVidPnSourceAddress=Address;d->DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay=OverlayAddress;d->DxgkDdiSetVidPnSourceVisibility=Visible;
    d->DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay2=OverlayAddress2;d->DxgkDdiSetVidPnSourceAddressWithMultiPlaneOverlay3=OverlayAddress3;
    d->DxgkDdiGetMultiPlaneOverlayCaps=OverlayCaps;d->DxgkDdiGetPostCompositionCaps=PostCompositionCaps;
    d->DxgkDdiCheckMultiPlaneOverlaySupport=OverlaySupport;
    d->DxgkDdiCheckMultiPlaneOverlaySupport2=OverlaySupport2;d->DxgkDdiCheckMultiPlaneOverlaySupport3=OverlaySupport3;
    d->DxgkDdiUpdateActiveVidPnPresentPath=Update;d->DxgkDdiRecommendMonitorModes=MonitorModes;
    d->DxgkDdiQueryVidPnHWCapability=HardwareCaps;d->DxgkDdiStopDeviceAndReleasePostDisplayOwnership=StopOwnership;
}
