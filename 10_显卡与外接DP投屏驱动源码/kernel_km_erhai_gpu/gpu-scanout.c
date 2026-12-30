#include "adapter.h"
#include "gpu-scanout.h"
#include "gpu-scanout-builder.h"

/*
 * erhai (OnePlus Pad 2 Pro) 安全扫描输出实现：
 * 在未启用硬件 DPU 翻页（!A830DpuEnabled）的回退路径下，绝不将 UEFI
 * Display_Reserved (0xFC800000) 映射到 Adreno 830 GPU SMMU，也不通过 GPU
 * CP_MEMCPY 写入 0xFC800000（避免 SM8750 XPU 违规导致整机硬件死锁）。
 * 改为等待 GPU 渲染 Fence 完成后，由 CPU 直接写入 MmMapIoSpaceEx(WriteCombined)
 * 映射的 UEFI GOP 帧缓冲；3D/2D/DWM 合成依然 100% 由 Adreno 830 GPU 执行。
 */

#define COPY_ADDRESS 0x4c000000ULL
#define COPY_BYTES 0x20000u

typedef struct {
    A830_ALLOCATION *Allocation;
    PUCHAR CpuSource;
    ULONGLONG Source,Address;
    ULONGLONG PresentId;
    ULONGLONG Fence;            /* 入队时已提交的 GPU 序号，拷贝前等待其完成 */
    ULONG Size,Pitch,Format,SrcWidth,SrcHeight;
    BOOLEAN Valid,Hdr,Blank;
    BOOLEAN Partial;            /* TRUE: 仅拷贝 Dirty 包围盒（DWM MPO3 脏区） */
    BOOLEAN Cached;             /* 源 BO 为 MmCached，读前需失效 D-Cache */
    RECT Dirty;
} COPY_REQUEST;

/* 呈帧统计（每 2 秒写入 HKLM\SYSTEM\CurrentControlSet\Services\qcom_gpu\ErhaiScanoutStats） */
enum { ST_FRAMES,ST_PARTIAL,ST_BYTES,ST_COPY100NS,ST_MAXCOPY,ST_DROPPED,ST_FENCE100NS,ST_HINTS,ST_WAIT100NS,ST_QUEUED100NS,ST_COUNT };

/* CPU 回退呈帧：独立拷贝线程 + 辅助线程并行拷贝，不再阻塞 GPU 调度线程 */
#define COPY_HELPERS 3
typedef struct {
    PUCHAR Dst,Src;
    SIZE_T DstPitch,SrcPitch,RowBytes;
    ULONG Y0,Y1;
    BOOLEAN Fill;
    BOOLEAN Cached;     /* 源为 MmCached：CPU 读前必须失效 D-Cache */
} COPY_SLICE;

/* DPU 非原生分辨率事件驱动异步缩放（3 线程并行条带 + 游程放大，全员 Prio 9 隔离在 Core 0..5，绝不触碰 Core 6/7） */
#define SCALE_HELPERS 2
typedef struct {
    ULONG XMap[4096];
    UCHAR XRun[4096];
    ULONG XMapSrcW,XMapOutW;
    BOOLEAN XRunValid;
    ULONG SrcRowBuf[SCALE_HELPERS+1][4096];
    ULONG LineBuf[SCALE_HELPERS+1][4096];
} SCALE_CTX;

typedef struct {
    PUCHAR Dst;
    PCUCHAR Src;
    ULONG DstPitch,SrcPitch,DstW,SrcW,SrcH,OutW,OutH,OffX,OffY,Y0,Y1;
    BOOLEAN SrcCached,UseRun;
} SCALE_SLICE;

typedef struct {
    PUCHAR FrameCpu;
    SIZE_T FrameBytes;
    GPU_BO Blank,Commands,Staging[2];
    ULONG StagingIndex;
    ULONG StagingScaledW[2],StagingScaledH[2],StagingScaledMode[2];
    BOOLEAN StagingMapped;
    ULONGLONG Fence,BlankDeadline;
    BOOLEAN Pending;
    volatile LONG Barrier;
    COPY_REQUEST Queued,Active;
    /* DPU 非原生分辨率事件驱动异步缩放通道 */
    COPY_REQUEST ScaleQueued;
    volatile LONG ScaleStop,ScalePendingKick,ScaleEpoch;
    volatile LONG64 ScaleWaitFence;
    KEVENT ScaleWake,ScaleFenceEvent,ScaleStageEvent;
    PKTHREAD ScaleThread;
    PKTHREAD ScaleHelper[SCALE_HELPERS];
    KEVENT ScaleHelperGo[SCALE_HELPERS],ScaleHelperDone[SCALE_HELPERS];
    SCALE_SLICE ScaleSlice[SCALE_HELPERS+1];
    SCALE_CTX *ScaleCtx;
    /* CPU 回退模式（!A830DpuEnabled）专用 */
    BOOLEAN CpuMode;
    volatile LONG CopyStop;
    KEVENT CopyWake;
    PKTHREAD CopyThread;
    PKTHREAD Helper[COPY_HELPERS];
    KEVENT HelperGo[COPY_HELPERS],HelperDone[COPY_HELPERS];
    COPY_SLICE Slice[COPY_HELPERS+1];
    /* 脏区提示：OverlayAddress3 写入，紧随其后的 QcomGpuScanoutQueue 读取 */
    RECT HintRect;
    BOOLEAN HintValid;
    BOOLEAN ForceFull;
    volatile ULONGLONG Stat[ST_COUNT];
    ULONGLONG StatFlushTime;
    /* 脏区原始统计：用来判定 DWM 是否真的只提交小矩形 */
    volatile LONG64 DirtyRects,DirtyBytes;
} GPU_SCANOUT;

typedef struct { A830_ADAPTER *Adapter; COPY_REQUEST Request; BOOLEAN Take,Release,IsScale,CancelScale; } REQUEST_ACCESS;
typedef struct { A830_ADAPTER *Adapter; GPU_BO *Frame; ULONGLONG Address; ULONG Format; BOOLEAN Hdr; NTSTATUS Status; ULONGLONG PresentId; } DPU_COPY_ACCESS;

static BOOLEAN QueueCopiedFrame(PVOID context) {
    DPU_COPY_ACCESS *access=context;
    access->Status=A830DpuQueue(access->Adapter,access->Frame->Physical,
        (access->Adapter->DisplayInfo.Width*4+255)&~255u,access->Address,access->Format,access->Hdr,access->PresentId);
    return TRUE;
}

static VOID DropRequest(COPY_REQUEST *r) {
    if(r->Valid && r->Allocation)InterlockedDecrement(&r->Allocation->ScanoutReferences);
    RtlZeroMemory(r,sizeof(*r));
}

/* Dxgkrnl calls MMIO flips under the display interrupt lock. All other
   producer and consumer access uses SynchronizeExecution on that same lock. */
static BOOLEAN AccessRequest(PVOID context) {
    REQUEST_ACCESS *access=context;
    A830_ADAPTER *a=access->Adapter;
    GPU_SCANOUT *s=a->GpuScanout;
    if(access->CancelScale) {
        InterlockedIncrement(&s->ScaleEpoch);
        DropRequest(&s->ScaleQueued);
        return TRUE;
    }
    if(access->IsScale) {
        if(access->Take) {
            access->Request=s->ScaleQueued;
            RtlZeroMemory(&s->ScaleQueued,sizeof(s->ScaleQueued));
        } else {
            if(s->ScaleQueued.Valid)s->Stat[ST_DROPPED]++;
            DropRequest(&s->ScaleQueued);
            s->ScaleQueued=access->Request;
            InterlockedExchange(&a->DisplayBlanked,0);
            InterlockedExchange(&s->ScalePendingKick,1);
        }
        return TRUE;
    }
    if(access->Take) {
        access->Request=s->Queued;
        RtlZeroMemory(&s->Queued,sizeof(s->Queued));
    } else if(access->Release) {
        if(!s->Queued.Valid && !s->Pending && !s->Active.Valid && InterlockedExchange(&s->Barrier,0))
            InterlockedDecrement(&a->CpuBarriers);
    } else {
        InterlockedIncrement(&s->ScaleEpoch);
        DropRequest(&s->ScaleQueued);
        COPY_REQUEST *old=&s->Queued;
        if(old->Valid) {
            /* 被覆盖的旧帧未上屏：其脏区必须并入新帧，否则屏幕残留旧内容 */
            s->Stat[ST_DROPPED]++;
            if(!old->Blank && !access->Request.Blank && access->Request.Partial) {
                if(!old->Partial)access->Request.Partial=FALSE;
                else {
                    RECT *d=&access->Request.Dirty;
                    d->left=min(d->left,old->Dirty.left);d->top=min(d->top,old->Dirty.top);
                    d->right=max(d->right,old->Dirty.right);d->bottom=max(d->bottom,old->Dirty.bottom);
                }
            }
        }
        DropRequest(&s->Queued);
        s->Queued=access->Request;
        InterlockedExchange(&a->DisplayBlanked,access->Request.Blank?1:0);
        /* CPU 回退模式下不设全局 CPU 屏障，GPU 渲染与 CPU 拷贝并行 */
        if(!s->CpuMode && !InterlockedExchange(&s->Barrier,1))InterlockedIncrement(&a->CpuBarriers);
    }
    return TRUE;
}

static NTSTATUS SynchronizeRequest(REQUEST_ACCESS *access) {
    if(KeGetCurrentIrql()>DISPATCH_LEVEL){AccessRequest(access);return STATUS_SUCCESS;}
    BOOLEAN result=FALSE;
    A830_ADAPTER *a=access->Adapter;
    return a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,AccessRequest,access,0,&result);
}

NTSTATUS QcomGpuScanoutQueue(PVOID context,PVOID allocation,ULONGLONG offset,ULONG pitch,ULONGLONG address,ULONGLONG presentId) {
    A830_ADAPTER *a=context;
    A830_ALLOCATION *bo=allocation;
    if(!a->GpuScanout)return STATUS_DEVICE_NOT_READY;
    REQUEST_ACCESS access={0};
    access.Adapter=a;
    access.Request.Allocation=bo;
    access.Request.Pitch=pitch;
    access.Request.Address=address;
    access.Request.Valid=TRUE;
    access.Request.Blank=FALSE;
    access.Request.PresentId=presentId;
    ULONG defW=(ULONG)ReadAcquire(&a->SourceWidth);if(!defW || defW>a->DisplayInfo.Width)defW=a->DisplayInfo.Width;
    ULONG defH=(ULONG)ReadAcquire(&a->SourceHeight);if(!defH || defH>a->DisplayInfo.Height)defH=a->DisplayInfo.Height;
    access.Request.Format=bo?bo->Resource.Format:a->SourceFormat;
    access.Request.SrcWidth=bo?bo->Resource.Width:defW;
    access.Request.SrcHeight=bo?bo->Resource.Height:defH;
    access.Request.Hdr=a->HdrEnabled!=0;
    /* DxgKrnl 在调用 MPO3 SetVidPnSourceAddress (presentId!=0) 前已由 VidSch 完成当前主表面
       GPU 渲染 Fence 同步（与原生直扫路径一致）；若捕获全局 a->Hardware.Submitted，会错误等待
       后续已排队帧 N+1/N+2，造成 +15~20ms 跨帧卡顿并把 56fps 砍半成 28fps。 */
    access.Request.Fence=presentId?0:a->Hardware.Submitted;
    {
        GPU_SCANOUT *s=a->GpuScanout;
        if(s->HintValid){access.Request.Partial=TRUE;access.Request.Dirty=s->HintRect;s->Stat[ST_HINTS]++;}
        s->HintValid=FALSE;
    }
    if(bo && bo->Buffer.Mdl) {
        access.Request.Source=bo->Buffer.Address;
        access.Request.CpuSource=bo->Buffer.Cpu;access.Request.Cached=bo->Buffer.Cached;
        access.Request.Size=bo->Buffer.Size;
        InterlockedIncrement(&bo->ScanoutReferences);
    } else {
        access.Request.Allocation=NULL;
        access.Request.Source=a->Memory.Segment.Address+offset;
        access.Request.CpuSource=a->Memory.Segment.Cpu+(SIZE_T)offset;
        access.Request.Size=(ULONG)(A830_SEGMENT_BYTES-offset);
    }
    {
        GPU_SCANOUT *s=a->GpuScanout;
        if(A830DpuEnabled(a) && s->ScaleThread && s->ScaleCtx && s->StagingMapped &&
           (access.Request.SrcWidth!=a->DisplayInfo.Width || access.Request.SrcHeight!=a->DisplayInfo.Height)) {
            access.IsScale=TRUE;
        }
    }
    NTSTATUS status=SynchronizeRequest(&access);
    if(!NT_SUCCESS(status))DropRequest(&access.Request);
    else A830WakeDisplay(a);
    return status;
}

VOID QcomGpuScanoutCancelScale(PVOID context) {
    A830_ADAPTER *a=context;
    if(!a || !a->GpuScanout)return;
    REQUEST_ACCESS access={0};
    access.Adapter=a;
    access.CancelScale=TRUE;
    SynchronizeRequest(&access);
}

/* 由 OverlayAddress3 在 SetAddress 之前调用；rects==NULL/count==0 表示整屏 */
VOID QcomGpuScanoutHintDirty(PVOID context,const RECT *rects,UINT count) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return;
    s->HintValid=FALSE;
    if(!rects || !count || count>4096)return;
    RECT u={MAXLONG,MAXLONG,MINLONG,MINLONG};
    ULONGLONG rawBytes=0;ULONG valid=0;
    for(UINT i=0;i<count;i++) {
        const RECT *r=rects+i;
        if(r->right<=r->left || r->bottom<=r->top)continue;
        u.left=min(u.left,r->left);u.top=min(u.top,r->top);
        u.right=max(u.right,r->right);u.bottom=max(u.bottom,r->bottom);
        rawBytes+=(ULONGLONG)(r->right-r->left)*(ULONGLONG)(r->bottom-r->top)*4ULL;
        valid++;
    }
    InterlockedIncrement64(&s->DirtyRects);
    InterlockedAdd64((volatile LONG64 *)&s->DirtyRects,(LONG64)valid-1);
    InterlockedAdd64(&s->DirtyBytes,(LONG64)rawBytes);
    if(u.right<=u.left || u.bottom<=u.top)return;   /* 全部为空：保守按整屏处理 */
    s->HintRect=u;
    s->HintValid=TRUE;
}

NTSTATUS QcomGpuScanoutQueueBlank(PVOID context,ULONGLONG presentId) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return STATUS_DEVICE_NOT_READY;
    REQUEST_ACCESS access={0};
    access.Adapter=a;
    access.Request.Blank=TRUE;
    access.Request.Source=s->Blank.Address;
    access.Request.Size=(ULONG)a->FramebufferSize;
    access.Request.Pitch=a->DisplayInfo.Pitch;
    access.Request.Format=a->DisplayInfo.ColorFormat;
    access.Request.PresentId=presentId;
    access.Request.Valid=TRUE;
    NTSTATUS status=SynchronizeRequest(&access);
    if(NT_SUCCESS(status))A830WakeDisplay(a);
    return status;
}

BOOLEAN QcomGpuScanoutStagingReady(PVOID context) {
    GPU_SCANOUT *s=((A830_ADAPTER *)context)->GpuScanout;
    return s && s->StagingMapped && s->Staging[0].Address && s->Staging[1].Address;
}

NTSTATUS QcomGpuScanoutReserveStaging(PVOID context) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a->GpuScanout;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    if(s && s->StagingMapped)return STATUS_SUCCESS;
    if(s && s->Pending) {
        NTSTATUS status=QcomGpuScanoutRetire(a);
        if(status!=STATUS_SUCCESS)return status;
        DropRequest(&s->Active);
    }
    GPU_BO buffers[2]={0};
    NTSTATUS status=A830BridgeReserveDisplay(a,buffers);
    if(!NT_SUCCESS(status))return status;
    if(!s)return STATUS_DEVICE_NOT_READY;
    s->Staging[0]=buffers[0];
    s->Staging[1]=buffers[1];
    KeMemoryBarrier();
    s->StagingMapped=TRUE;
    return STATUS_SUCCESS;
}

BOOLEAN QcomGpuScanoutBusy(PVOID context) {
    GPU_SCANOUT *s=((A830_ADAPTER *)context)->GpuScanout;
    return s && InterlockedCompareExchange(&s->Barrier,0,0)!=0;
}

BOOLEAN QcomGpuScanoutEnabled(PVOID context) {
    return ((A830_ADAPTER *)context)->GpuScanout!=NULL;
}

NTSTATUS QcomGpuScanoutRemap(PVOID context) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return STATUS_DEVICE_NOT_READY;
    if(s->Pending && a->Hardware.Submitted)return STATUS_DEVICE_BUSY;
    if(!a->Hardware.Submitted){s->Pending=FALSE;s->Fence=0;}
    NTSTATUS status=STATUS_SUCCESS;
    if(s->Commands.Mdl)status=GpuMap(&a->Hardware,0,&s->Commands,COPY_ADDRESS);
    if(NT_SUCCESS(status) && s->StagingMapped) {
        for(ULONG i=0;NT_SUCCESS(status) && i<2;i++)
            status=GpuMap(&a->Hardware,0,s->Staging+i,A830_STAGING_ADDRESS+A830_STAGING_STEP*i);
    }
    return status;
}

NTSTATUS QcomGpuScanoutAfterReset(PVOID context) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return STATUS_SUCCESS;
    REQUEST_ACCESS access={0};
    access.Adapter=a;
    access.CancelScale=TRUE;
    SynchronizeRequest(&access);
    RtlZeroMemory(&access,sizeof(access));
    access.Adapter=a;
    access.Take=TRUE;
    NTSTATUS status=SynchronizeRequest(&access);
    if(!NT_SUCCESS(status))return status;
    DropRequest(&access.Request);
    DropRequest(&s->Active);
    s->Pending=FALSE;
    s->Fence=0;
    access.Take=FALSE;
    access.Release=TRUE;
    status=SynchronizeRequest(&access);
    if(!NT_SUCCESS(status))return status;
    s->Commands.Address=0;
    for(ULONG i=0;i<2;i++)s->Staging[i].Address=0;
    return QcomGpuScanoutRemap(a);
}

/* ---------------- CPU 回退呈帧：独立拷贝线程 ---------------- */
static VOID CopySlice(const COPY_SLICE *c) {
    if(c->Y1<=c->Y0)return;
    if(c->Fill) {
        for(ULONG y=c->Y0;y<c->Y1;y++)RtlFillMemoryUlong(c->Dst+(SIZE_T)y*c->DstPitch,c->RowBytes,0xff000000u);
        return;
    }
    PCUCHAR start=c->Src+(SIZE_T)c->Y0*c->SrcPitch;
    /* 失效统一在 ParallelCopy 入口做一次整帧，避免 4 个线程各自广播 DC CIVAC
       造成的跨核争用与切片边界伪共享（那会把长尾拉到数十毫秒）。 */
    if(c->DstPitch==c->SrcPitch && c->RowBytes*8>=c->DstPitch*7) {
        SIZE_T bytes=(SIZE_T)(c->Y1-c->Y0-1)*c->DstPitch+c->RowBytes;
        RtlCopyMemory(c->Dst+(SIZE_T)c->Y0*c->DstPitch,start,bytes);
        return;
    }
    for(ULONG y=c->Y0;y<c->Y1;y++)
        RtlCopyMemory(c->Dst+(SIZE_T)y*c->DstPitch,c->Src+(SIZE_T)y*c->SrcPitch,c->RowBytes);
}

typedef struct { GPU_SCANOUT *Scanout; ULONG Index; } HELPER_START;
static HELPER_START HelperStarts[COPY_HELPERS];

static VOID HelperThread(PVOID context) {
    HELPER_START *h=context;GPU_SCANOUT *s=h->Scanout;ULONG i=h->Index;
    KeSetPriorityThread(KeGetCurrentThread(),12);
    for(;;) {
        KeWaitForSingleObject(&s->HelperGo[i],Executive,KernelMode,FALSE,NULL);
        if(InterlockedCompareExchange(&s->CopyStop,0,0))break;
        CopySlice(&s->Slice[i+1]);
        KeSetEvent(&s->HelperDone[i],IO_NO_INCREMENT,FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID ParallelCopy(GPU_SCANOUT *s,PUCHAR dst,PUCHAR src,SIZE_T dstPitch,SIZE_T srcPitch,SIZE_T rowBytes,ULONG height,BOOLEAN fill,BOOLEAN cached) {
    /* 源为 MmCached 时，Adreno 经 DRAM 写回而不嗅探 CPU cache，CPU 读前必须作废。
       全帧只在本入口做一次，先于任何 helper 唤醒；顺序上此时 GPU fence 已在上层等待完成。 */
    if(cached && src && !fill && height) {
        SIZE_T span=(SIZE_T)(height-1)*srcPitch+rowBytes;
        if(span)KeInvalidateRangeAllCaches((PVOID)src,(ULONG)span);
    }
    if(height<96) {
        /* 小脏区：单线程直接拷贝，避免辅助线程唤醒开销 */
        COPY_SLICE c={dst,src,dstPitch,srcPitch,rowBytes,0,height,fill,cached};
        CopySlice(&c);
        return;
    }
    ULONG parts=1;
    for(ULONG i=0;i<COPY_HELPERS;i++)if(s->Helper[i])parts++;
    ULONG step=(height+parts-1)/parts,y=0,n=0;
    for(ULONG i=0;i<parts;i++) {
        COPY_SLICE *c=&s->Slice[i];
        c->Dst=dst;c->Src=src;c->DstPitch=dstPitch;c->SrcPitch=srcPitch;c->RowBytes=rowBytes;c->Fill=fill;c->Cached=cached;
        c->Y0=y;c->Y1=min(height,y+step);y=c->Y1;
    }
    PVOID done[COPY_HELPERS];
    for(ULONG i=0;i<COPY_HELPERS;i++)if(s->Helper[i]) {
        KeSetEvent(&s->HelperGo[i],IO_NO_INCREMENT,FALSE);done[n++]=&s->HelperDone[i];
    }
    CopySlice(&s->Slice[0]);
    if(n)KeWaitForMultipleObjects(n,done,WaitAll,Executive,KernelMode,FALSE,NULL,NULL);
}

static BOOLEAN RenderComplete(A830_ADAPTER *a,ULONGLONG fence) {
    if(!a->Hardware.Online || !a->Hardware.Memory.Cpu)return TRUE;
    KeMemoryBarrier();
    return (ULONGLONG)*(volatile ULONG *)a->Hardware.Memory.Cpu>=(ULONG)fence;
}

static VOID CopyThread(PVOID context) {
    A830_ADAPTER *a=context;GPU_SCANOUT *s=a->GpuScanout;
    KeSetPriorityThread(KeGetCurrentThread(),12);
    LARGE_INTEGER shortWait;shortWait.QuadPart=-2500;  /* 250us */
    for(;;) {
        ULONGLONG wake=KeQueryInterruptTime();
        KeWaitForSingleObject(&s->CopyWake,Executive,KernelMode,FALSE,NULL);
        /* 从被唤醒到真正拿到帧的延迟：反映生产端供给速率，而非拷贝能力 */
        s->Stat[ST_WAIT100NS]+=KeQueryInterruptTime()-wake;
        while(!InterlockedCompareExchange(&s->CopyStop,0,0)) {
            REQUEST_ACCESS access={0};access.Adapter=a;access.Take=TRUE;
            if(!NT_SUCCESS(SynchronizeRequest(&access)) || !access.Request.Valid)break;
            COPY_REQUEST *r=&access.Request;
            if(r->Blank) {
                /* 延迟熄屏：300ms 内若有新帧则取消（避免闪黑） */
                ULONGLONG deadline=KeQueryInterruptTime()+3000000;
                BOOLEAN superseded=FALSE;
                while(a->PanelOn && a->PanelBrightness && KeQueryInterruptTime()<deadline) {
                    if(s->Queued.Valid || InterlockedCompareExchange(&s->CopyStop,0,0)){superseded=TRUE;break;}
                    LARGE_INTEGER w;w.QuadPart=-50000;KeDelayExecutionThread(KernelMode,FALSE,&w);
                }
                if(!superseded) {
                    ParallelCopy(s,s->FrameCpu,NULL,a->DisplayInfo.Pitch,0,(SIZE_T)a->DisplayInfo.Pitch,
                                 (ULONG)(s->FrameBytes/a->DisplayInfo.Pitch),TRUE,FALSE);
                    s->ForceFull=TRUE;   /* 熄屏后下一帧必须整屏重绘 */
                }
            } else {
                /* 等待该帧对应的 GPU 渲染完成（最多 100ms） */
                ULONGLONG fenceStart=KeQueryInterruptTime();
                ULONGLONG limit=fenceStart+1000000;
                while(!RenderComplete(a,r->Fence) && KeQueryInterruptTime()<limit &&
                      !a->Hardware.Fault && !InterlockedCompareExchange(&s->CopyStop,0,0))
                    KeDelayExecutionThread(KernelMode,FALSE,&shortWait);
                ULONG width=a->DisplayInfo.Width,height=a->DisplayInfo.Height;
                SIZE_T rowBytes=(SIZE_T)width*4u,srcPitch=r->Pitch,dstPitch=a->DisplayInfo.Pitch;
                BOOLEAN ok=width && height && r->CpuSource && srcPitch>=rowBytes && dstPitch>=rowBytes &&
                    (SIZE_T)(height-1)*srcPitch+rowBytes<=r->Size && (SIZE_T)(height-1)*dstPitch+rowBytes<=s->FrameBytes;
                ULONGLONG copyStart=KeQueryInterruptTime();
                s->Stat[ST_FENCE100NS]+=copyStart-fenceStart;
                if(ok) {
                    ULONG x0=0,y0=0,x1=width,y1=height;
                    BOOLEAN partial=r->Partial && !s->ForceFull;
                    if(partial) {
                        LONG l=max(r->Dirty.left,0),t=max(r->Dirty.top,0);
                        LONG rr=min(r->Dirty.right,(LONG)width),b=min(r->Dirty.bottom,(LONG)height);
                        if(rr<=l || b<=t){x0=x1=0;y0=y1=0;}
                        else {
                            x0=(ULONG)l&~15u;x1=min(width,((ULONG)rr+15u)&~15u);
                            y0=(ULONG)t;y1=(ULONG)b;
                        }
                        s->Stat[ST_PARTIAL]++;
                    }
                    if(x1>x0 && y1>y0) {
                        SIZE_T row=(SIZE_T)(x1-x0)*4u;
                        ParallelCopy(s,s->FrameCpu+(SIZE_T)y0*dstPitch+(SIZE_T)x0*4u,
                                     r->CpuSource+(SIZE_T)y0*srcPitch+(SIZE_T)x0*4u,
                                     dstPitch,srcPitch,row,y1-y0,FALSE,r->Cached);
                        s->Stat[ST_BYTES]+=row*(y1-y0);
                    }
                    if(!partial)s->ForceFull=FALSE;
                }
                ULONGLONG spent=KeQueryInterruptTime()-copyStart;
                s->Stat[ST_FRAMES]++;
                s->Stat[ST_COPY100NS]+=spent;
                if(spent>s->Stat[ST_MAXCOPY])s->Stat[ST_MAXCOPY]=spent;
            }
            KeMemoryBarrier();
            InterlockedExchange64((volatile LONG64 *)&a->ScanoutAddress,(LONG64)r->Address);
            InterlockedExchange64((volatile LONG64 *)&a->ScanoutPresentId,(LONG64)r->PresentId);
            DropRequest(r);
            ULONGLONG now=KeQueryInterruptTime();
            if(now-s->StatFlushTime>20000000) {
                ULONGLONG snap[ST_COUNT];
                for(ULONG i=0;i<ST_COUNT;i++)snap[i]=s->Stat[i];
                s->StatFlushTime=now;
                RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"qcom_gpu",L"ErhaiScanoutStats",REG_BINARY,snap,sizeof(snap));
                {
                    /* vsync 节拍遥测：tick 应≈119/s；若远低于此则说明等待粒度或相位
                       推进有问题；Notify 应与 tick 基本相等（被 ScanoutPitch 挡下会记
                       Suppressed）。 */
                    ULONGLONG vs[8];
                    vs[0]=(ULONGLONG)InterlockedCompareExchange64(&a->StatWakeCount,0,0);
                    vs[1]=(ULONGLONG)InterlockedCompareExchange64(&a->StatTickCount,0,0);
                    vs[2]=(ULONGLONG)InterlockedCompareExchange64(&a->StatNotifyCount,0,0);
                    vs[3]=(ULONGLONG)InterlockedCompareExchange64(&a->StatNotifySuppressed,0,0);
                    vs[4]=(ULONGLONG)(ULONG)InterlockedCompareExchange(&a->VsyncEnabled,0,0);
                    vs[5]=(ULONGLONG)a->TimerResActual;
                    vs[6]=(ULONGLONG)(ULONG)InterlockedCompareExchange(&a->RefreshRate,0,0);
                    vs[7]=now;
                    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"qcom_gpu",L"ErhaiVsyncStats",REG_BINARY,vs,sizeof(vs));
                    ULONGLONG ds[2];
                    ds[0]=(ULONGLONG)InterlockedCompareExchange64(&s->DirtyRects,0,0);
                    ds[1]=(ULONGLONG)InterlockedCompareExchange64(&s->DirtyBytes,0,0);
                    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES,L"qcom_gpu",L"ErhaiDirtyStats",REG_BINARY,ds,sizeof(ds));
                }
            }
        }
        if(InterlockedCompareExchange(&s->CopyStop,0,0))break;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static PKTHREAD StartThread(PKSTART_ROUTINE routine,PVOID context) {
    HANDLE h;PKTHREAD t=NULL;
    if(!NT_SUCCESS(PsCreateSystemThread(&h,THREAD_ALL_ACCESS,NULL,NULL,NULL,routine,context)))return NULL;
    if(!NT_SUCCESS(ObReferenceObjectByHandle(h,THREAD_ALL_ACCESS,*PsThreadType,KernelMode,(PVOID *)&t,NULL)))t=NULL;
    ZwClose(h);return t;
}

static VOID StopCopyThreads(GPU_SCANOUT *s) {
    if(!s->CpuMode)return;
    InterlockedExchange(&s->CopyStop,1);
    KeSetEvent(&s->CopyWake,IO_NO_INCREMENT,FALSE);
    if(s->CopyThread) {
        KeWaitForSingleObject(s->CopyThread,Executive,KernelMode,FALSE,NULL);
        ObDereferenceObject(s->CopyThread);s->CopyThread=NULL;
    }
    for(ULONG i=0;i<COPY_HELPERS;i++)if(s->Helper[i]) {
        KeSetEvent(&s->HelperGo[i],IO_NO_INCREMENT,FALSE);
        KeWaitForSingleObject(s->Helper[i],Executive,KernelMode,FALSE,NULL);
        ObDereferenceObject(s->Helper[i]);s->Helper[i]=NULL;
    }
}

static VOID StartCopyThreads(A830_ADAPTER *a,GPU_SCANOUT *s) {
    KeInitializeEvent(&s->CopyWake,SynchronizationEvent,FALSE);
    for(ULONG i=0;i<COPY_HELPERS;i++) {
        KeInitializeEvent(&s->HelperGo[i],SynchronizationEvent,FALSE);
        KeInitializeEvent(&s->HelperDone[i],SynchronizationEvent,FALSE);
        HelperStarts[i].Scanout=s;HelperStarts[i].Index=i;
        s->Helper[i]=StartThread(HelperThread,&HelperStarts[i]);
    }
    s->CopyThread=StartThread(CopyThread,a);
}

/* ---------------- DPU 非原生分辨率事件驱动异步缩放 ---------------- */
static VOID PinToPerfCores(VOID) {
    if(KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS)>=8) {
        KeSetSystemAffinityThreadEx((KAFFINITY)0x3Fu);
    }
}

VOID QcomGpuScanoutNotifyFence(PVOID context) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a?a->GpuScanout:NULL;
    if(!s || !s->ScaleThread)return;
    LONG64 want=ReadAcquire64(&s->ScaleWaitFence);
    if(want && RenderComplete(a,(ULONGLONG)want)) {
        if(InterlockedCompareExchange64(&s->ScaleWaitFence,0,want)==want)
            KeSetEvent(&s->ScaleFenceEvent,IO_NO_INCREMENT,FALSE);
    }
}

VOID QcomGpuScanoutNotifyStage(PVOID context) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a?a->GpuScanout:NULL;
    if(s && s->ScaleThread)KeSetEvent(&s->ScaleStageEvent,IO_NO_INCREMENT,FALSE);
}

enum { SCALE_MODE_STRETCH=0,SCALE_MODE_ASPECT=1,SCALE_MODE_CENTER=2 };

static ULONG ResolveScaleMode(const A830_ADAPTER *a) {
    LONG ov=ReadAcquire(&a->ScalingMode);
    if(ov==2)return SCALE_MODE_ASPECT;
    if(ov==1) {
        LONG s=ReadAcquire(&a->SourceScaling);
        if(s==D3DKMDT_VPPS_ASPECTRATIOCENTEREDMAX)return SCALE_MODE_ASPECT;
        if(s==D3DKMDT_VPPS_CENTERED)return SCALE_MODE_CENTER;
        return SCALE_MODE_STRETCH;
    }
    /* 默认全屏拉伸铺满（Stretched），彻底消除非原生分辨率上下/左右黑边 */
    return SCALE_MODE_STRETCH;
}

static VOID ComputeScaleRect(ULONG dstW,ULONG dstH,ULONG srcW,ULONG srcH,ULONG mode,
                             ULONG *outW,ULONG *outH,ULONG *offX,ULONG *offY) {
    ULONG w=dstW,h=dstH;
    if(mode==SCALE_MODE_ASPECT) {
        if((ULONGLONG)srcW*dstH>(ULONGLONG)dstW*srcH) {
            h=(ULONG)(((ULONGLONG)dstW*srcH)/srcW);
            if(!h)h=1;
        } else {
            w=(ULONG)(((ULONGLONG)dstH*srcW)/srcH);
            if(!w)w=1;
        }
    } else if(mode==SCALE_MODE_CENTER) {
        w=min(srcW,dstW);
        h=min(srcH,dstH);
    }
    *outW=w;*outH=h;
    *offX=(dstW-w)/2u;*offY=(dstH-h)/2u;
}

/* 零查表源像素游程放大（遵守 ARM64 4 字节对齐，无浮点/NEON 依赖）：
   对 1024/1280/1920 -> 3392 等放大场景，把循环次数从 outW 降至 srcW 并彻底消除间接寻址 */
static __forceinline VOID ScaleRow32Run(ULONG *outPtr,const ULONG *sRow,const UCHAR *xRun,ULONG srcW) {
    ULONG *dst=outPtr;
    for(ULONG sx=0;sx<srcW;sx++) {
        ULONG p=sRow[sx];
        ULONG r=xRun[sx];
        if(r==3u) {
            dst[0]=p;dst[1]=p;dst[2]=p;dst+=3;
        } else if(r==4u) {
            dst[0]=p;dst[1]=p;dst[2]=p;dst[3]=p;dst+=4;
        } else if(r==2u) {
            dst[0]=p;dst[1]=p;dst+=2;
        } else if(r==1u) {
            dst[0]=p;dst+=1;
        } else {
            while(r--)*dst++=p;
        }
    }
}

static __forceinline VOID ScaleRow32(ULONG *outPtr,const ULONG *sRow,const ULONG *xMap,ULONG srcW,ULONG outW) {
    ULONG dx=0;
    if(outW==srcW*2u && (((ULONG_PTR)outPtr)&7u)==0) {
        ULONGLONG *o64=(ULONGLONG *)outPtr;
        ULONG sx=0;
        for(;sx+4u<=srcW;sx+=4u) {
            ULONGLONG p0=sRow[sx+0],p1=sRow[sx+1],p2=sRow[sx+2],p3=sRow[sx+3];
            o64[sx+0]=p0|(p0<<32);
            o64[sx+1]=p1|(p1<<32);
            o64[sx+2]=p2|(p2<<32);
            o64[sx+3]=p3|(p3<<32);
        }
        for(;sx<srcW;sx++){ULONGLONG p=sRow[sx];o64[sx]=p|(p<<32);}
        return;
    }
    if((((ULONG_PTR)outPtr)&7u)==0) {
        ULONGLONG *o64=(ULONGLONG *)outPtr;
        for(;dx+8u<=outW;dx+=8u) {
            o64[(dx>>1)+0]=(ULONGLONG)sRow[xMap[dx+0]]|((ULONGLONG)sRow[xMap[dx+1]]<<32);
            o64[(dx>>1)+1]=(ULONGLONG)sRow[xMap[dx+2]]|((ULONGLONG)sRow[xMap[dx+3]]<<32);
            o64[(dx>>1)+2]=(ULONGLONG)sRow[xMap[dx+4]]|((ULONGLONG)sRow[xMap[dx+5]]<<32);
            o64[(dx>>1)+3]=(ULONGLONG)sRow[xMap[dx+6]]|((ULONGLONG)sRow[xMap[dx+7]]<<32);
        }
    }
    for(;dx<outW;dx++)outPtr[dx]=sRow[xMap[dx]];
}

static VOID ScaleSliceRun(SCALE_CTX *ctx,ULONG slot,const SCALE_SLICE *sl) {
    if(sl->Y1<=sl->Y0)return;
    ULONG *lineBuf=ctx->LineBuf[slot];
    ULONG *srcRowBuf=ctx->SrcRowBuf[slot];
    if(sl->OffX>0)RtlFillMemoryUlong(lineBuf,(SIZE_T)sl->OffX*4u,0xff000000u);
    if(sl->OffX+sl->OutW<sl->DstW)RtlFillMemoryUlong(lineBuf+sl->OffX+sl->OutW,(SIZE_T)(sl->DstW-sl->OffX-sl->OutW)*4u,0xff000000u);
    ULONG prevSy=MAXULONG;
    ULONG *outPtr=lineBuf+sl->OffX;
    const ULONG *xMap=ctx->XMap;
    const UCHAR *xRun=ctx->XRun;
    for(ULONG oy=sl->Y0;oy<sl->Y1;oy++) {
        ULONG sy=(ULONG)(((ULONGLONG)oy*sl->SrcH)/sl->OutH);
        if(sy>=sl->SrcH)sy=sl->SrcH-1;
        PUCHAR dRow=sl->Dst+(SIZE_T)(sl->OffY+oy)*sl->DstPitch;
        if(sy!=prevSy) {
            const ULONG *sRow=(const ULONG *)(sl->Src+(SIZE_T)sy*sl->SrcPitch);
            if(!sl->SrcCached) {
                RtlCopyMemory(srcRowBuf,sRow,(SIZE_T)sl->SrcW*4u);
                sRow=srcRowBuf;
            }
            if(sl->UseRun)ScaleRow32Run(outPtr,sRow,xRun,sl->SrcW);
            else ScaleRow32(outPtr,sRow,xMap,sl->SrcW,sl->OutW);
            prevSy=sy;
        }
        RtlCopyMemory(dRow,lineBuf,(SIZE_T)sl->DstW*4u);
    }
}

typedef struct { GPU_SCANOUT *Scanout; ULONG Index; } SCALE_HELPER_START;
static SCALE_HELPER_START ScaleHelperStarts[SCALE_HELPERS];

static VOID ScaleHelperThread(PVOID context) {
    SCALE_HELPER_START *h=context;GPU_SCANOUT *s=h->Scanout;ULONG i=h->Index;
    PinToPerfCores();
    KeSetPriorityThread(KeGetCurrentThread(),9);
    for(;;) {
        KeWaitForSingleObject(&s->ScaleHelperGo[i],Executive,KernelMode,FALSE,NULL);
        if(InterlockedCompareExchange(&s->ScaleStop,0,0))break;
        ScaleSliceRun(s->ScaleCtx,i+1u,&s->ScaleSlice[i+1u]);
        KeSetEvent(&s->ScaleHelperDone[i],IO_NO_INCREMENT,FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID AsyncScaleSurface(GPU_SCANOUT *s,PUCHAR dst,ULONG dstPitch,ULONG dstW,ULONG dstH,
                              PCUCHAR src,ULONG srcPitch,ULONG srcW,ULONG srcH,
                              ULONG scaleMode,BOOLEAN srcCached,BOOLEAN clearBorders) {
    SCALE_CTX *ctx=s?s->ScaleCtx:NULL;
    if(!ctx || !dst || !src || !dstW || !dstH || !srcW || !srcH || dstW>4096 || srcW>4096)return;
    if(srcCached) {
        SIZE_T span=(SIZE_T)(srcH-1)*srcPitch+(SIZE_T)srcW*4u;
        if(span)KeInvalidateRangeAllCaches((PVOID)src,(ULONG)span);
    }
    ULONG outW=dstW,outH=dstH,offX=0,offY=0;
    ComputeScaleRect(dstW,dstH,srcW,srcH,scaleMode,&outW,&outH,&offX,&offY);
    if(ctx->XMapSrcW!=srcW || ctx->XMapOutW!=outW) {
        BOOLEAN canRun=(outW>srcW && outW<srcW*200u);
        if(canRun)RtlZeroMemory(ctx->XRun,srcW);
        for(ULONG dx=0;dx<outW;dx++) {
            ULONG sx=(ULONG)(((ULONGLONG)dx*srcW)/outW);
            if(sx>=srcW)sx=srcW-1;
            ctx->XMap[dx]=sx;
            if(canRun) {
                if(ctx->XRun[sx]==255u)canRun=FALSE;
                else ctx->XRun[sx]++;
            }
        }
        ctx->XMapSrcW=srcW;ctx->XMapOutW=outW;ctx->XRunValid=canRun;
    }
    if(clearBorders) {
        for(ULONG y=0;y<offY;y++)RtlFillMemoryUlong(dst+(SIZE_T)y*dstPitch,(SIZE_T)dstW*4u,0xff000000u);
        for(ULONG y=offY+outH;y<dstH;y++)RtlFillMemoryUlong(dst+(SIZE_T)y*dstPitch,(SIZE_T)dstW*4u,0xff000000u);
    }
    ULONG parts=1;
    if(outH>=256) {
        for(ULONG i=0;i<SCALE_HELPERS;i++)if(s->ScaleHelper[i])parts++;
    }
    ULONG step=(outH+parts-1u)/parts,y=0,n=0;
    for(ULONG i=0;i<parts;i++) {
        SCALE_SLICE *sl=&s->ScaleSlice[i];
        sl->Dst=dst;sl->Src=src;sl->DstPitch=dstPitch;sl->SrcPitch=srcPitch;
        sl->DstW=dstW;sl->SrcW=srcW;sl->SrcH=srcH;sl->OutW=outW;sl->OutH=outH;
        sl->OffX=offX;sl->OffY=offY;sl->SrcCached=srcCached;sl->UseRun=ctx->XRunValid;
        sl->Y0=y;sl->Y1=min(outH,y+step);y=sl->Y1;
    }
    PVOID done[SCALE_HELPERS];
    if(parts>1) {
        for(ULONG i=0;i<SCALE_HELPERS;i++)if(s->ScaleHelper[i]) {
            KeSetEvent(&s->ScaleHelperGo[i],IO_NO_INCREMENT,FALSE);
            done[n++]=&s->ScaleHelperDone[i];
        }
    }
    ScaleSliceRun(ctx,0,&s->ScaleSlice[0]);
    if(n)KeWaitForMultipleObjects(n,done,WaitAll,Executive,KernelMode,FALSE,NULL,NULL);
}

static VOID DpuScaleThread(PVOID context) {
    A830_ADAPTER *a=context;GPU_SCANOUT *s=a->GpuScanout;
    PinToPerfCores();
    /* 优先级 9：不抢占 Core 0..5 上 Prio 10 的游戏工作线程，绝不触碰 Core 6/7 超大核 */
    KeSetPriorityThread(KeGetCurrentThread(),9);
    for(;;) {
        KeWaitForSingleObject(&s->ScaleWake,Executive,KernelMode,FALSE,NULL);
        while(!InterlockedCompareExchange(&s->ScaleStop,0,0)) {
            LONG epoch=ReadAcquire(&s->ScaleEpoch);
            REQUEST_ACCESS access={0};access.Adapter=a;access.Take=TRUE;access.IsScale=TRUE;
            if(!NT_SUCCESS(SynchronizeRequest(&access)) || !access.Request.Valid)break;
            COPY_REQUEST *r=&access.Request;

            /* 零轮询休眠：硬件 IRQ 在 A830Retire 完成当帧 Fence 时立即触发 ScaleFenceEvent */
            if(!RenderComplete(a,r->Fence) && !a->Hardware.Fault &&
               !InterlockedCompareExchange(&s->ScaleStop,0,0) && epoch==ReadAcquire(&s->ScaleEpoch)) {
                KeClearEvent(&s->ScaleFenceEvent);
                InterlockedExchange64(&s->ScaleWaitFence,(LONG64)r->Fence);
                if(!RenderComplete(a,r->Fence)) {
                    LARGE_INTEGER to;to.QuadPart=-500000LL; /* 50ms 安全兜底 */
                    KeWaitForSingleObject(&s->ScaleFenceEvent,Executive,KernelMode,FALSE,&to);
                }
                InterlockedExchange64(&s->ScaleWaitFence,0);
            }

            if(epoch==ReadAcquire(&s->ScaleEpoch) && A830DpuEnabled(a) && s->StagingMapped &&
               !a->Hardware.Fault && !InterlockedCompareExchange(&s->ScaleStop,0,0)) {
                ULONG index=2;
                for(ULONG attempt=0;attempt<2;attempt++) {
                    for(ULONG k=0;k<2;k++)if(!A830DpuReferences(a,s->Staging[k].Physical)){index=k;break;}
                    if(index<2 || attempt==1)break;
                    KeClearEvent(&s->ScaleStageEvent);
                    for(ULONG k=0;k<2;k++)if(!A830DpuReferences(a,s->Staging[k].Physical)){index=k;break;}
                    if(index<2)break;
                    LARGE_INTEGER to;to.QuadPart=-200000LL; /* 20ms 安全兜底，正常由 DPU 翻页完成事件秒级唤醒 */
                    KeWaitForSingleObject(&s->ScaleStageEvent,Executive,KernelMode,FALSE,&to);
                }
                if(index<2) {
                    ULONG dstW=a->DisplayInfo.Width,dstH=a->DisplayInfo.Height;
                    ULONG srcW=r->SrcWidth?r->SrcWidth:dstW;
                    ULONG srcH=r->SrcHeight?r->SrcHeight:dstH;
                    ULONG dstPitch=(dstW*4+255)&~255u;
                    GPU_BO *frame=s->Staging+index;
                    if(r->CpuSource && r->Pitch>=srcW*4u &&
                       (SIZE_T)(srcH-1)*r->Pitch+(SIZE_T)srcW*4u<=r->Size &&
                       (SIZE_T)dstPitch*dstH<=frame->Size) {
                        ULONG scaleMode=ResolveScaleMode(a);
                        BOOLEAN needBorders=(s->StagingScaledW[index]!=srcW || s->StagingScaledH[index]!=srcH || s->StagingScaledMode[index]!=scaleMode);
                        AsyncScaleSurface(s,frame->Cpu,dstPitch,dstW,dstH,
                                          r->CpuSource,r->Pitch,srcW,srcH,scaleMode,r->Cached,needBorders);
                        s->StagingScaledW[index]=srcW;s->StagingScaledH[index]=srcH;s->StagingScaledMode[index]=scaleMode;
                        KeMemoryBarrier();
                        if(epoch==ReadAcquire(&s->ScaleEpoch)) {
                            DPU_COPY_ACCESS dpuAcc={a,frame,r->Address,r->Format,r->Hdr,STATUS_UNSUCCESSFUL,r->PresentId};
                            BOOLEAN res=FALSE;
                            a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,QueueCopiedFrame,&dpuAcc,0,&res);
                        }
                    }
                }
            }
            DropRequest(r);
        }
        if(InterlockedCompareExchange(&s->ScaleStop,0,0))break;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID StopScaleThreads(GPU_SCANOUT *s) {
    if(!s->ScaleThread && !s->ScaleCtx)return;
    InterlockedExchange(&s->ScaleStop,1);
    if(s->ScaleThread) {
        KeSetEvent(&s->ScaleFenceEvent,IO_NO_INCREMENT,FALSE);
        KeSetEvent(&s->ScaleStageEvent,IO_NO_INCREMENT,FALSE);
        KeSetEvent(&s->ScaleWake,IO_NO_INCREMENT,FALSE);
        KeWaitForSingleObject(s->ScaleThread,Executive,KernelMode,FALSE,NULL);
        ObDereferenceObject(s->ScaleThread);s->ScaleThread=NULL;
    }
    for(ULONG i=0;i<SCALE_HELPERS;i++)if(s->ScaleHelper[i]) {
        KeSetEvent(&s->ScaleHelperGo[i],IO_NO_INCREMENT,FALSE);
        KeWaitForSingleObject(s->ScaleHelper[i],Executive,KernelMode,FALSE,NULL);
        ObDereferenceObject(s->ScaleHelper[i]);s->ScaleHelper[i]=NULL;
    }
    if(s->ScaleCtx){ExFreePoolWithTag(s->ScaleCtx,GPU_TAG);s->ScaleCtx=NULL;}
}

static VOID StartScaleThreads(A830_ADAPTER *a,GPU_SCANOUT *s) {
    s->ScaleCtx=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(SCALE_CTX),GPU_TAG);
    if(!s->ScaleCtx)return;
    KeInitializeEvent(&s->ScaleWake,SynchronizationEvent,FALSE);
    KeInitializeEvent(&s->ScaleFenceEvent,NotificationEvent,FALSE);
    KeInitializeEvent(&s->ScaleStageEvent,NotificationEvent,FALSE);
    for(ULONG i=0;i<SCALE_HELPERS;i++) {
        KeInitializeEvent(&s->ScaleHelperGo[i],SynchronizationEvent,FALSE);
        KeInitializeEvent(&s->ScaleHelperDone[i],SynchronizationEvent,FALSE);
        ScaleHelperStarts[i].Scanout=s;ScaleHelperStarts[i].Index=i;
        s->ScaleHelper[i]=StartThread(ScaleHelperThread,&ScaleHelperStarts[i]);
    }
    s->ScaleThread=StartThread(DpuScaleThread,a);
    if(!s->ScaleThread)StopScaleThreads(s);
}

NTSTATUS QcomGpuScanoutStart(PVOID context) {
    A830_ADAPTER *a=context;
    if(a->GpuScanout || !a->Hardware.Online)return STATUS_NOT_SUPPORTED;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    if(!a->DisplayInfo.PhysicAddress.QuadPart || !a->FramebufferSize)return STATUS_INVALID_PARAMETER;

    GPU_SCANOUT *s=ExAllocatePool2(POOL_FLAG_NON_PAGED,sizeof(*s),GPU_TAG);
    if(!s)return STATUS_INSUFFICIENT_RESOURCES;

    /* CPU-only WriteCombined mapping for UEFI GOP Display_Reserved (never mapped to GPU SMMU) */
    s->FrameCpu=(PUCHAR)MmMapIoSpaceEx(a->DisplayInfo.PhysicAddress,a->FramebufferSize,PAGE_READWRITE|PAGE_WRITECOMBINE);
    if(!s->FrameCpu) {
        ExFreePoolWithTag(s,GPU_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    s->FrameBytes=a->FramebufferSize;
    s->ForceFull=TRUE;

    if(A830ScanoutStagingReady(a)) {
        if(!NT_SUCCESS(A830ScanoutStaging(a,0,s->Staging)) || !NT_SUCCESS(A830ScanoutStaging(a,1,s->Staging+1))) {
            MmUnmapIoSpace(s->FrameCpu,s->FrameBytes);
            ExFreePoolWithTag(s,GPU_TAG);
            return STATUS_DEVICE_NOT_READY;
        }
        s->StagingMapped=TRUE;
    }
    a->GpuScanout=s;
    StartScaleThreads(a,s);
    NTSTATUS status=GpuAllocate(&s->Commands,COPY_BYTES);
    if(NT_SUCCESS(status))status=QcomGpuScanoutRemap(a);
    if(!NT_SUCCESS(status)){QcomGpuScanoutStop(a);return status;}
    return STATUS_SUCCESS;
}
VOID QcomGpuScanoutStartCpu(PVOID context) {
    A830_ADAPTER *a=context;GPU_SCANOUT *s=a->GpuScanout;
    if(!s || s->CpuMode || A830DpuEnabled(a))return;
    s->CpuMode=TRUE;
    StartCopyThreads(a,s);
    if(!s->CopyThread){StopCopyThreads(s);s->CpuMode=FALSE;InterlockedExchange(&s->CopyStop,0);}
}

/* 非原生源分辨率缩放至原生扫描缓冲（默认全屏铺满零黑边，支持热切换等比/居中）：
   - 源为 MmCached 时失效 D-Cache 后直接 L1/L2 高速读取；
   - 源为 MmWriteCombined 时每条唯一源行仅做一次整行 RtlCopyMemory（64B SIMD 突发读），
     彻底杜绝逐像素 4B 非缓存读造成的 1300ms/帧 灾难性停顿。 */
static VOID ScaleSurfaceToNative(PUCHAR dst,ULONG dstPitch,ULONG dstW,ULONG dstH,
                                 PCUCHAR src,ULONG srcPitch,ULONG srcW,ULONG srcH,
                                 ULONG scaleMode,BOOLEAN srcCached,BOOLEAN clearBorders) {
    if(!dst || !src || !dstW || !dstH || !srcW || !srcH || dstW>4096 || srcW>4096)return;
    if(srcCached) {
        SIZE_T span=(SIZE_T)(srcH-1)*srcPitch+(SIZE_T)srcW*4u;
        if(span)KeInvalidateRangeAllCaches((PVOID)src,(ULONG)span);
    }
    ULONG outW=dstW,outH=dstH,offX=0,offY=0;
    ComputeScaleRect(dstW,dstH,srcW,srcH,scaleMode,&outW,&outH,&offX,&offY);

    static ULONG s_xMap[4096];
    static ULONG s_srcRowBuf[4096];
    static ULONG s_lineBuf[4096];
    static ULONG s_cachedSrcW=0,s_cachedOutW=0;
    if(s_cachedSrcW!=srcW || s_cachedOutW!=outW) {
        for(ULONG dx=0;dx<outW;dx++) {
            ULONG sx=(ULONG)(((ULONGLONG)dx*srcW)/outW);
            s_xMap[dx]=(sx<srcW)?sx:(srcW-1);
        }
        s_cachedSrcW=srcW;s_cachedOutW=outW;
    }

    if(clearBorders) {
        for(ULONG y=0;y<offY;y++)
            RtlFillMemoryUlong(dst+(SIZE_T)y*dstPitch,(SIZE_T)dstW*4u,0xff000000u);
    }

    if(offX>0)RtlFillMemoryUlong(s_lineBuf,(SIZE_T)offX*4u,0xff000000u);
    if(offX+outW<dstW)RtlFillMemoryUlong(s_lineBuf+offX+outW,(SIZE_T)(dstW-offX-outW)*4u,0xff000000u);

    ULONG prevSy=MAXULONG;
    for(ULONG oy=0;oy<outH;oy++) {
        ULONG dy=offY+oy;
        ULONG sy=(ULONG)(((ULONGLONG)oy*srcH)/outH);
        if(sy>=srcH)sy=srcH-1;
        PUCHAR dRow=dst+(SIZE_T)dy*dstPitch;
        if(sy!=prevSy) {
            const ULONG *sRow=(const ULONG *)(src+(SIZE_T)sy*srcPitch);
            if(!srcCached) {
                RtlCopyMemory(s_srcRowBuf,sRow,(SIZE_T)srcW*4u);
                sRow=s_srcRowBuf;
            }
            ULONG *outPtr=s_lineBuf+offX;
            ScaleRow32(outPtr,sRow,s_xMap,srcW,outW);
            prevSy=sy;
        }
        RtlCopyMemory(dRow,s_lineBuf,(SIZE_T)dstW*4u);
    }

    if(clearBorders) {
        for(ULONG y=offY+outH;y<dstH;y++)
            RtlFillMemoryUlong(dst+(SIZE_T)y*dstPitch,(SIZE_T)dstW*4u,0xff000000u);
    }
}

static NTSTATUS IssueCpuFallback(A830_ADAPTER *a) {
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s || !s->FrameCpu)return STATUS_DEVICE_NOT_READY;
    if(!a->Hardware.Online || !a->Hardware.Memory.Cpu)return STATUS_DEVICE_NOT_READY;
    if(a->Hardware.Fault)return (NTSTATUS)a->Hardware.Fault;

    /* 等待 GPU 渲染完成后再读取帧像素 */
    KeMemoryBarrier();
    if(a->Hardware.Submitted>(ULONGLONG)*(volatile ULONG *)a->Hardware.Memory.Cpu)
        return STATUS_DEVICE_BUSY;

    if(s->Active.Blank) {
        RtlFillMemoryUlong(s->FrameCpu,s->FrameBytes,0xff000000u);
    } else {
        ULONG width=a->DisplayInfo.Width,height=a->DisplayInfo.Height;
        ULONG srcW=s->Active.SrcWidth?s->Active.SrcWidth:width;
        ULONG srcH=s->Active.SrcHeight?s->Active.SrcHeight:height;
        ULONG srcPitch=s->Active.Pitch,dstPitch=a->DisplayInfo.Pitch;
        if(!width || !height || !s->Active.CpuSource || srcPitch<srcW*4u || dstPitch<width*4u)
            return STATUS_INVALID_PARAMETER;
        SIZE_T srcNeed=(SIZE_T)(srcH-1)*srcPitch+(SIZE_T)srcW*4u;
        SIZE_T dstNeed=(SIZE_T)(height-1)*dstPitch+(SIZE_T)width*4u;
        if(srcNeed>s->Active.Size || dstNeed>s->FrameBytes)
            return STATUS_INVALID_PARAMETER;

        if(srcW!=width || srcH!=height) {
            ScaleSurfaceToNative(s->FrameCpu,dstPitch,width,height,
                                 s->Active.CpuSource,srcPitch,srcW,srcH,ResolveScaleMode(a),s->Active.Cached,TRUE);
        } else if(srcPitch==dstPitch) {
            RtlCopyMemory(s->FrameCpu,s->Active.CpuSource,dstNeed);
        } else {
            for(ULONG y=0;y<height;y++) {
                RtlCopyMemory(s->FrameCpu+(SIZE_T)y*dstPitch,
                              s->Active.CpuSource+(SIZE_T)y*srcPitch,
                              (SIZE_T)width*4u);
            }
        }
    }
    KeMemoryBarrier();
    InterlockedExchange64((volatile LONG64 *)&a->ScanoutAddress,(LONG64)s->Active.Address);
    InterlockedExchange64((volatile LONG64 *)&a->ScanoutPresentId,(LONG64)s->Active.PresentId);
    return STATUS_SUCCESS;
}

static NTSTATUS IssueDpuStaging(A830_ADAPTER *a) {
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s->StagingMapped)return STATUS_DEVICE_NOT_READY;
    /* Blank 填黑纯由 CPU 写入 Staging，无需依赖 GPU 渲染空闲，防止熄屏阶段阻塞调度器 */
    if(s->Active.Blank) {
        ULONG index=0;
        while(index<2 && A830DpuReferences(a,s->Staging[index].Physical))index++;
        if(index==2)return STATUS_DEVICE_BUSY;
        s->StagingIndex=index;
        s->StagingScaledW[index]=0;s->StagingScaledH[index]=0;s->StagingScaledMode[index]=0;
        GPU_BO *frame=s->Staging+index;
        RtlFillMemoryUlong(frame->Cpu,frame->Size,0xff000000u);
        KeMemoryBarrier();
        DPU_COPY_ACCESS access={a,frame,s->Active.Address,s->Active.Format,s->Active.Hdr,STATUS_UNSUCCESSFUL,s->Active.PresentId};
        BOOLEAN result=FALSE;
        NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,QueueCopiedFrame,&access,0,&result);
        if(!NT_SUCCESS(status))return status;
        if(!NT_SUCCESS(access.Status))return access.Status;
        return STATUS_SUCCESS;
    }
    if(!a->Hardware.Online || !a->Hardware.Memory.Cpu)return STATUS_DEVICE_NOT_READY;
    if(a->Hardware.Fault)return (NTSTATUS)a->Hardware.Fault;
    if(a->Hardware.Submitted>(ULONGLONG)*(volatile ULONG *)a->Hardware.Memory.Cpu)return STATUS_DEVICE_BUSY;
    ULONG index=0;
    while(index<2 && A830DpuReferences(a,s->Staging[index].Physical))index++;
    if(index==2)return STATUS_DEVICE_BUSY;
    s->StagingIndex=index;
    ULONG dstW=a->DisplayInfo.Width,dstH=a->DisplayInfo.Height;
    ULONG srcW=s->Active.SrcWidth?s->Active.SrcWidth:dstW;
    ULONG srcH=s->Active.SrcHeight?s->Active.SrcHeight:dstH;
    ULONG destinationPitch=(dstW*4+255)&~255u;
    if(srcW!=dstW || srcH!=dstH) {
        /* 非原生分辨率安全缩放：等比居中写入 WriteCombined Staging 后直接由 DPU 原子扫描 */
        GPU_BO *frame=s->Staging+index;
        if(!s->Active.CpuSource || s->Active.Pitch<srcW*4u ||
           (SIZE_T)(srcH-1)*s->Active.Pitch+(SIZE_T)srcW*4u>s->Active.Size ||
           (SIZE_T)destinationPitch*dstH>frame->Size)
            return STATUS_INVALID_PARAMETER;
        ULONG scaleMode=ResolveScaleMode(a);
        BOOLEAN needBorders=(s->StagingScaledW[index]!=srcW || s->StagingScaledH[index]!=srcH || s->StagingScaledMode[index]!=scaleMode);
        ScaleSurfaceToNative(frame->Cpu,destinationPitch,dstW,dstH,
                             s->Active.CpuSource,s->Active.Pitch,srcW,srcH,scaleMode,s->Active.Cached,needBorders);
        s->StagingScaledW[index]=srcW;s->StagingScaledH[index]=srcH;s->StagingScaledMode[index]=scaleMode;
        KeMemoryBarrier();
        DPU_COPY_ACCESS access={a,frame,s->Active.Address,s->Active.Format,s->Active.Hdr,STATUS_UNSUCCESSFUL,s->Active.PresentId};
        BOOLEAN result=FALSE;
        NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,QueueCopiedFrame,&access,0,&result);
        if(!NT_SUCCESS(status))return status;
        if(!NT_SUCCESS(access.Status))return access.Status;
        return STATUS_SUCCESS;
    }
    s->StagingScaledW[index]=0;s->StagingScaledH[index]=0;s->StagingScaledMode[index]=0;
    /* 彻底消除 Adreno 830 CP_MEMCPY 整帧搬运挂死风险：
       原生分辨率回退（如 Segment 落在 >4GiB 或离散主表面）直接由 CPU 整行/整块写入
       <4GiB WriteCombined Staging 后立即原子翻页给 DPU，完全不占用 GPU 环形队列，
       既杜绝单包巨型 CP_MEMCPY 触发连环 TDR，又避免开机转圈阶段卡死。 */
    GPU_BO *frame=s->Staging+index;
    if(!s->Active.CpuSource || s->Active.Pitch<dstW*4u ||
       (SIZE_T)(dstH-1)*s->Active.Pitch+(SIZE_T)dstW*4u>s->Active.Size ||
       (SIZE_T)destinationPitch*dstH>frame->Size)
        return STATUS_INVALID_PARAMETER;
    if(s->Active.Cached) {
        SIZE_T span=(SIZE_T)(dstH-1)*s->Active.Pitch+(SIZE_T)dstW*4u;
        if(span)KeInvalidateRangeAllCaches((PVOID)s->Active.CpuSource,(ULONG)span);
    }
    if(s->Active.Pitch==destinationPitch) {
        RtlCopyMemory(frame->Cpu,s->Active.CpuSource,(SIZE_T)destinationPitch*dstH);
    } else {
        SIZE_T rowBytes=(SIZE_T)dstW*4u;
        for(ULONG y=0;y<dstH;y++) {
            RtlCopyMemory(frame->Cpu+(SIZE_T)y*destinationPitch,
                          s->Active.CpuSource+(SIZE_T)y*s->Active.Pitch,
                          rowBytes);
        }
    }
    KeMemoryBarrier();
    DPU_COPY_ACCESS access={a,frame,s->Active.Address,s->Active.Format,s->Active.Hdr,STATUS_UNSUCCESSFUL,s->Active.PresentId};
    BOOLEAN result=FALSE;
    NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,QueueCopiedFrame,&access,0,&result);
    if(!NT_SUCCESS(status))return status;
    if(!NT_SUCCESS(access.Status))return access.Status;
    return STATUS_SUCCESS;
}

NTSTATUS QcomGpuScanoutRetire(PVOID context) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return STATUS_DEVICE_NOT_READY;
    if(!s->Pending)return STATUS_SUCCESS;
    if(!a->Hardware.Online || !a->Hardware.Memory.Cpu)return STATUS_DEVICE_NOT_READY;
    if(a->Hardware.Fault)return (NTSTATUS)a->Hardware.Fault;
    KeMemoryBarrier();
    if((ULONGLONG)*(volatile ULONG *)a->Hardware.Memory.Cpu<s->Fence)return STATUS_PENDING;
    if(A830DpuEnabled(a)) {
        GPU_BO *frame=s->Staging+s->StagingIndex;
        DPU_COPY_ACCESS access={a,frame,s->Active.Address,s->Active.Format,s->Active.Hdr,STATUS_UNSUCCESSFUL,s->Active.PresentId};
        BOOLEAN result=FALSE;
        NTSTATUS status=a->Dxgk.DxgkCbSynchronizeExecution(a->Dxgk.DeviceHandle,QueueCopiedFrame,&access,0,&result);
        if(!NT_SUCCESS(status))return status;
        if(!NT_SUCCESS(access.Status))return access.Status;
    } else {
        InterlockedExchange64((volatile LONG64 *)&a->ScanoutAddress,(LONG64)s->Active.Address);
        InterlockedExchange64((volatile LONG64 *)&a->ScanoutPresentId,(LONG64)s->Active.PresentId);
    }
    s->Pending=FALSE;
    return STATUS_SUCCESS;
}

ULONGLONG QcomGpuScanoutDeadline(PVOID context) {
    GPU_SCANOUT *s=((A830_ADAPTER *)context)->GpuScanout;
    if(s && s->CpuMode)return 0;
    return s && s->Active.Valid && !s->Pending?s->BlankDeadline:0;
}

BOOLEAN QcomGpuScanoutPump(PVOID context) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return FALSE;
    A830BrightnessUpdate(a);
    if(s->ScaleThread && InterlockedExchange(&s->ScalePendingKick,0)) {
        KeSetEvent(&s->ScaleWake,IO_NO_INCREMENT,FALSE);
    }
    if(s->CpuMode && !A830DpuEnabled(a)) {
        /* 仅唤醒独立拷贝线程，调度线程立即继续派发 GPU 任务 */
        if(s->Queued.Valid)KeSetEvent(&s->CopyWake,IO_NO_INCREMENT,FALSE);
        return FALSE;
    }
    if(!s->Pending && !s->Active.Valid && !InterlockedCompareExchange(&s->Barrier,0,0))return FALSE;
    if(s->Pending) {
        NTSTATUS retired=QcomGpuScanoutRetire(a);
        if(retired==STATUS_PENDING)return TRUE;
        if(!NT_SUCCESS(retired)){A830SetFailure(a,retired);return TRUE;}
        DropRequest(&s->Active);
    }
    if(!s->Active.Valid) {
        REQUEST_ACCESS access={0};
        access.Adapter=a;
        access.Take=TRUE;
        NTSTATUS status=SynchronizeRequest(&access);
        if(!NT_SUCCESS(status)){A830SetFailure(a,status);return TRUE;}
        s->Active=access.Request;
        s->BlankDeadline=s->Active.Blank?KeQueryInterruptTime()+3000000:0;
    }
    if(s->Active.Valid) {
        if(a->PanelOn && a->MonitorOn && a->AdapterOn && a->PanelBrightness && KeQueryInterruptTime()<s->BlankDeadline)return TRUE;
        s->BlankDeadline=0;
        if(A830DpuEnabled(a)) {
            NTSTATUS status=IssueDpuStaging(a);
            if(status==STATUS_DEVICE_BUSY)return TRUE;
            if(status==STATUS_INVALID_PARAMETER){DropRequest(&s->Active);}
            else if(!NT_SUCCESS(status)){A830SetFailure(a,status);DropRequest(&s->Active);return TRUE;}
            else if(!s->Pending)DropRequest(&s->Active);
            else return TRUE;
        } else {
            NTSTATUS status=IssueCpuFallback(a);
            if(status==STATUS_DEVICE_BUSY)return TRUE;
            if(!NT_SUCCESS(status)){A830SetFailure(a,status);DropRequest(&s->Active);return TRUE;}
            DropRequest(&s->Active);
            /* 继续向下尝试释放 Barrier，使 A830Worker 能立即调度后续 GPU 渲染 */
        }
    }
    REQUEST_ACCESS access={0};
    access.Adapter=a;
    access.Release=TRUE;
    NTSTATUS status=SynchronizeRequest(&access);
    if(!NT_SUCCESS(status)){A830SetFailure(a,status);return TRUE;}
    return InterlockedCompareExchange(&s->Barrier,0,0)!=0;
}

NTSTATUS QcomGpuScanoutStop(PVOID context) {
    A830_ADAPTER *a=context;
    GPU_SCANOUT *s=a->GpuScanout;
    if(!s)return STATUS_SUCCESS;
    if(KeGetCurrentIrql()!=PASSIVE_LEVEL)return STATUS_INVALID_DEVICE_STATE;
    StopScaleThreads(s);
    StopCopyThreads(s);
    if(a->Hardware.Online) {
        NTSTATUS status=GpuWait(&a->Hardware,a->Hardware.Submitted,10000000);
        if(!NT_SUCCESS(status))return status;
        if(s->Commands.Address)GpuUnmap(&a->Hardware,0,&s->Commands);
        if(s->Blank.Address)GpuUnmap(&a->Hardware,0,&s->Blank);
        for(ULONG i=0;i<2;i++)if(s->Staging[i].Address)GpuUnmap(&a->Hardware,0,s->Staging+i);
    }
    REQUEST_ACCESS access={0};
    access.Adapter=a;
    access.CancelScale=TRUE;
    SynchronizeRequest(&access);
    RtlZeroMemory(&access,sizeof(access));
    access.Adapter=a;
    access.Take=TRUE;
    NTSTATUS synchronized=SynchronizeRequest(&access);
    if(!NT_SUCCESS(synchronized))return synchronized;
    DropRequest(&access.Request);
    DropRequest(&s->Active);
    s->Pending=FALSE;
    access.Take=FALSE;
    access.Release=TRUE;
    synchronized=SynchronizeRequest(&access);
    if(!NT_SUCCESS(synchronized))return synchronized;
    GpuFree(&s->Commands);
    GpuFree(&s->Blank);
    if(s->FrameCpu){MmUnmapIoSpace(s->FrameCpu,s->FrameBytes);s->FrameCpu=NULL;}
    KIRQL old;
    KeAcquireSpinLock(&a->QueueLock,&old);
    a->GpuScanout=NULL;
    KeReleaseSpinLock(&a->QueueLock,old);
    ExFreePoolWithTag(s,GPU_TAG);
    return STATUS_SUCCESS;
}
