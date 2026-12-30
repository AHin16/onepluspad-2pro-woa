#pragma once
#include "../qcom-smmu/client.h"

#define IRIS_IOVA_START 0x25800000u
#define IRIS_IOVA_END 0x80000000u
#define IRIS_IOVA_PAGES ((IRIS_IOVA_END-IRIS_IOVA_START)/4096u)
#define IRIS_BITMAP_WORDS ((IRIS_IOVA_PAGES+63u)/64u)
#define IRIS_MEMORY_BYTES ((5+(IRIS_IOVA_END-IRIS_IOVA_START)/0x200000)*4096u)
typedef struct {
    GPU_BO Tables;
    PULONGLONG Bitmap;
    ULONG FreePages;
    ULONG NextHint;
    ULONG Domain,Tag;
    NTSTATUS Error;
    BOOLEAN Owned,Route;
} IRIS_MEMORY;
static PULONGLONG IrisMemoryLeafAtPage(IRIS_MEMORY *m,ULONG page) {
    return (PULONGLONG)m->Tables.Cpu+5*512+page;
}
static PULONGLONG IrisMemoryLeaf(IRIS_MEMORY *m,ULONG address) {
    return IrisMemoryLeafAtPage(m,(address-IRIS_IOVA_START)>>12);
}
static VOID IrisBitmapUpdate(IRIS_MEMORY *m,ULONG start,ULONG pages,BOOLEAN set) {
    if(!m->Bitmap || !pages)return;
    ULONG p=start,end=start+pages;
    while(p<end && (p&63u)) {
        if(set)m->Bitmap[p>>6]|=(1ULL<<(p&63u));
        else m->Bitmap[p>>6]&=~(1ULL<<(p&63u));
        p++;
    }
    ULONGLONG fill=set?~0ULL:0ULL;
    while(p+64u<=end){m->Bitmap[p>>6]=fill;p+=64u;}
    while(p<end) {
        if(set)m->Bitmap[p>>6]|=(1ULL<<(p&63u));
        else m->Bitmap[p>>6]&=~(1ULL<<(p&63u));
        p++;
    }
    if(set) {
        m->FreePages-=pages;
        m->NextHint=(end<IRIS_IOVA_PAGES)?end:0u;
    } else {
        m->FreePages+=pages;
        if(start<m->NextHint)m->NextHint=start;
    }
}
static BOOLEAN IrisBitmapScan(const ULONGLONG *bm,ULONG pages,ULONG startWord,ULONG endWord,PULONG outPage) {
    ULONG run=0;
    for(ULONG wi=startWord;wi<endWord;wi++) {
        ULONGLONG w=bm[wi];
        if(w==0ULL) {
            run+=64u;
            if(run>=pages) {
                ULONG base=(wi+1u)*64u-run;
                if(base+pages<=IRIS_IOVA_PAGES){*outPage=base;return TRUE;}
            }
        } else if(w==~0ULL) {
            run=0;
        } else {
            for(ULONG b=0;b<64u;b++) {
                if(!(w&(1ULL<<b))) {
                    if(++run==pages) {
                        ULONG base=wi*64u+b+1u-pages;
                        if(base+pages<=IRIS_IOVA_PAGES){*outPage=base;return TRUE;}
                    }
                } else {
                    run=0;
                }
            }
        }
    }
    return FALSE;
}
static BOOLEAN IrisMemoryFindRange(IRIS_MEMORY *m,ULONG pages,PULONG outPage) {
    if(!m->Bitmap || !pages || pages>m->FreePages)return FALSE;
    ULONG hintWord=m->NextHint>>6;
    if(hintWord<IRIS_BITMAP_WORDS && IrisBitmapScan(m->Bitmap,pages,hintWord,IRIS_BITMAP_WORDS,outPage))return TRUE;
    if(hintWord>0 && IrisBitmapScan(m->Bitmap,pages,0,IRIS_BITMAP_WORDS,outPage))return TRUE;
    return FALSE;
}
static BOOLEAN IrisMemoryHasSpace(IRIS_MEMORY *m,ULONG pages) {
    ULONG dummy=0;
    return IrisMemoryFindRange(m,pages,&dummy);
}
static NTSTATUS IrisMemorySync(IRIS_MEMORY *m) {
    NTSTATUS status=QcomSmmuDomain(m->Tag,m->Domain,QCOM_SMMU_SYNC,0);
    if(!NT_SUCCESS(status))m->Error=status;
    return status;
}
static NTSTATUS IrisMemoryStop(IRIS_MEMORY *m) {
    if(m->Domain) {
        NTSTATUS status=QcomSmmuDomain(m->Tag,m->Domain,QCOM_SMMU_RELEASE,0);
        if(!NT_SUCCESS(status))return status;
        m->Domain=0;
    }
    if(m->Bitmap){ExFreePoolWithTag(m->Bitmap,GPU_TAG);m->Bitmap=NULL;}
    m->FreePages=0;m->NextHint=0;
    m->Owned=m->Route=FALSE;GpuFree(&m->Tables);return STATUS_SUCCESS;
}
static NTSTATUS IrisMemoryStart(IRIS_MEMORY *m,ULONG stream) {
    PPHYSICAL_MEMORY_RANGE ranges=MmGetPhysicalMemoryRanges();
    if(!ranges)return STATUS_INSUFFICIENT_RESOURCES;
    BOOLEAN conflict=FALSE;
    for(ULONG i=0;ranges[i].NumberOfBytes.QuadPart;i++)
        if(ranges[i].BaseAddress.QuadPart<IRIS_IOVA_END&&
           ranges[i].BaseAddress.QuadPart+ranges[i].NumberOfBytes.QuadPart>IRIS_IOVA_START)conflict=TRUE;
    ExFreePool(ranges);if(conflict)return STATUS_DEVICE_CONFIGURATION_ERROR;
    NTSTATUS status=GpuAllocateContiguous(&m->Tables,IRIS_MEMORY_BYTES,MmNonCached,0xdfffffff,0);
    if(!NT_SUCCESS(status))return status;
    m->Bitmap=(PULONGLONG)ExAllocatePool2(POOL_FLAG_NON_PAGED,IRIS_BITMAP_WORDS*sizeof(ULONGLONG),GPU_TAG);
    if(!m->Bitmap){GpuFree(&m->Tables);return STATUS_INSUFFICIENT_RESOURCES;}
    m->FreePages=IRIS_IOVA_PAGES;m->NextHint=0;
    PULONGLONG table=(PULONGLONG)m->Tables.Cpu;ULONGLONG physical=m->Tables.Physical;
    for(ULONG i=0;i<4;i++)table[i]=(physical+(i+1)*4096)|3;
    for(ULONG i=0;i<2048;i++) {
        ULONG address=i*0x200000u;
        table[512+i]=address>=IRIS_IOVA_START&&address<IRIS_IOVA_END?
            (physical+(5+(address-IRIS_IOVA_START)/0x200000)*4096)|3:(ULONGLONG)address|0xe41;
    }
    KeMemoryBarrier();
    const QCOM_SMMU_STREAM streams[]={{stream,0}};QCOM_SMMU_REPLY reply;
    m->Tag=0x49520000u|stream;status=QcomSmmuCreate(m->Tag,physical,1,streams,&reply);
    m->Domain=reply.domain;m->Owned=m->Domain!=0;m->Route=NT_SUCCESS(status);
    if(!NT_SUCCESS(status)&&!m->Domain) {
        ExFreePoolWithTag(m->Bitmap,GPU_TAG);m->Bitmap=NULL;m->FreePages=0;m->NextHint=0;
        GpuFree(&m->Tables);
    }
    return status;
}
static NTSTATUS IrisMemoryAllocate(IRIS_MEMORY *m,GPU_BO *bo,ULONG bytes,BOOLEAN cached) {
    if(!m->Owned || !m->Route || !NT_SUCCESS(m->Error) || !bytes || bytes>GPU_BUFFER_LIMIT || bo->Mdl)return STATUS_INVALID_DEVICE_STATE;
    bytes=(bytes+4095)&~4095u;
    ULONG pages=bytes>>12,startPage=0;
    if(!IrisMemoryFindRange(m,pages,&startPage))return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status=cached?GpuAllocateCached(bo,bytes):GpuAllocate(bo,bytes);if(!NT_SUCCESS(status))return status;
    PPFN_NUMBER pfns=MmGetMdlPfnArray(bo->Mdl);
    PULONGLONG leaf=IrisMemoryLeafAtPage(m,startPage);
    ULONGLONG attr=cached?0xe47ULL:0xe43ULL;
    for(ULONG i=0;i<pages;i++)leaf[i]=((ULONGLONG)pfns[i]<<12)|attr;
    KeMemoryBarrier();
    IrisBitmapUpdate(m,startPage,pages,TRUE);
    bo->Address=IRIS_IOVA_START+(startPage<<12);
    return IrisMemorySync(m);
}
static NTSTATUS IrisMemoryBorrow(IRIS_MEMORY *m,GPU_BO *target,GPU_BO *source,ULONG offset,ULONG chroma,ULONG luma,ULONG bytes) {
    if(!m->Owned || !m->Route || !NT_SUCCESS(m->Error) || !source->Mdl || target->Mdl ||
       !bytes || ((offset|chroma|luma|bytes)&4095) || luma>bytes || offset>source->Size || luma>source->Size-offset ||
       chroma>source->Size || bytes-luma>source->Size-chroma)return STATUS_INVALID_PARAMETER;
    ULONG pages=bytes>>12,startPage=0;
    if(!IrisMemoryFindRange(m,pages,&startPage))return STATUS_INSUFFICIENT_RESOURCES;
    PVOID virtualAddress=(PVOID)((ULONG_PTR)MmGetMdlVirtualAddress(source->Mdl)+offset);
    PMDL mdl=IoAllocateMdl(virtualAddress,bytes,FALSE,FALSE,NULL);
    if(!mdl)return STATUS_INSUFFICIENT_RESOURCES;
    /* GPU arrays may group all luma layers before all chroma layers. Present
       their two page runs as one contiguous Iris IOVA without copying pixels. */
    mdl->MdlFlags|=MDL_PARTIAL;
    PPFN_NUMBER original=MmGetMdlPfnArray(source->Mdl),pfns=MmGetMdlPfnArray(mdl);
    ULONG lumaPages=luma>>12,offPage=offset>>12,chromaPage=chroma>>12;
    for(ULONG i=0;i<lumaPages;i++)pfns[i]=original[offPage+i];
    for(ULONG i=lumaPages;i<pages;i++)pfns[i]=original[chromaPage+(i-lumaPages)];
    target->Mdl=mdl;target->Size=bytes;target->Address=IRIS_IOVA_START+(startPage<<12);target->Cached=source->Cached;
    PULONGLONG leaf=IrisMemoryLeafAtPage(m,startPage);
    ULONGLONG attr=source->Cached?0xe47ULL:0xe43ULL;
    for(ULONG i=0;i<pages;i++)leaf[i]=((ULONGLONG)pfns[i]<<12)|attr;
    KeMemoryBarrier();
    IrisBitmapUpdate(m,startPage,pages,TRUE);
    return IrisMemorySync(m);
}
static VOID IrisMemoryReturnNoSync(IRIS_MEMORY *m,GPU_BO *bo,PBOOLEAN needSync) {
    if(bo->Address && m->Owned) {
        ULONG page=((ULONG)bo->Address-IRIS_IOVA_START)>>12;
        ULONG pages=bo->Size>>12;
        RtlZeroMemory(IrisMemoryLeafAtPage(m,page),(SIZE_T)pages*sizeof(ULONGLONG));
        IrisBitmapUpdate(m,page,pages,FALSE);
        if(needSync)*needSync=TRUE;
    }
    if(bo->Mdl)IoFreeMdl(bo->Mdl);
    RtlZeroMemory(bo,sizeof(*bo));
}
static NTSTATUS IrisMemoryReturn(IRIS_MEMORY *m,GPU_BO *bo) {
    BOOLEAN needSync=FALSE;
    IrisMemoryReturnNoSync(m,bo,&needSync);
    if(needSync) {
        KeMemoryBarrier();
        return IrisMemorySync(m);
    }
    return STATUS_SUCCESS;
}
static NTSTATUS IrisMemoryFree(IRIS_MEMORY *m,GPU_BO *bo) {
    if(bo->Address && m->Owned) {
        ULONG page=((ULONG)bo->Address-IRIS_IOVA_START)>>12;
        ULONG pages=bo->Size>>12;
        RtlZeroMemory(IrisMemoryLeafAtPage(m,page),(SIZE_T)pages*sizeof(ULONGLONG));
        IrisBitmapUpdate(m,page,pages,FALSE);
        KeMemoryBarrier();
        NTSTATUS status=IrisMemorySync(m);if(!NT_SUCCESS(status))return status;
    }
    GpuFree(bo);return STATUS_SUCCESS;
}
