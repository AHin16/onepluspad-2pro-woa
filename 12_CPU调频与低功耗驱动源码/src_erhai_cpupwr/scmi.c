#include "cpupower.h"
typedef struct { ULONG Count, Words[120]; } SM_REPLY;

static ULONG Read(ULONG offset) {
    return READ_REGISTER_ULONG((PULONG)(Sm.Mailbox + offset));
}
static VOID Write(ULONG offset, ULONG value) {
    WRITE_REGISTER_ULONG((PULONG)(Sm.Mailbox + offset), value);
}

static NTSTATUS SmScmiRequest(ULONG command, ULONG domain, ULONG index, SM_REPLY *reply) {
    ULONG bytes, header, status, i;
    LARGE_INTEGER begin, frequency, now, delay;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || domain >= 2) return STATUS_INVALID_PARAMETER;
    switch (command) {
    case 0: case 1: bytes = 0; break;
    case 3: bytes = 4; break;
    case 4: bytes = 8; if (index >= SM_LEVEL_COUNT) return STATUS_INVALID_PARAMETER; break;
    case 7: bytes = 8; if (index >= SM_LEVEL_COUNT) return STATUS_ACCESS_DENIED; break;
    case 8: bytes = 4; break; /* PERF_LEVEL_GET(domain) -> 硬件真实当前 P-State */
    case 0x0b: bytes = 8; break; /* PERF_DESCRIBE_FASTCHANNEL(domain, msg_id) */
    default: return STATUS_ACCESS_DENIED;
    }
    status = Read(4);
    if (!(status & 1) || (status & 2)) return STATUS_DEVICE_BUSY;
    header = command | (0x13u << 10) | ((++Sm.Token & 1023u) << 18);
    Write(4, 0); Write(16, 0); Write(20, 4 + bytes); Write(24, header);
    if (bytes >= 4) Write(28, domain);
    if (bytes == 8) Write(32, index);
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG((PULONG)(Sm.Doorbell + 0x104), header);
    begin = KeQueryPerformanceCounter(&frequency);
    delay.QuadPart = -1000;
    for (;;) {
        status = Read(4);
        if (status & 3) break;
        now = KeQueryPerformanceCounter(NULL);
        if (now.QuadPart - begin.QuadPart > frequency.QuadPart / 10) return STATUS_IO_TIMEOUT;
        if (now.QuadPart - begin.QuadPart < frequency.QuadPart / 10000) KeStallExecutionProcessor(5);
        else KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
    KeMemoryBarrier();
    bytes = Read(20);
    if ((status & 2) || Read(24) != header || bytes < 8 || bytes > 488 || (bytes & 3))
        return STATUS_DEVICE_PROTOCOL_ERROR;
    if ((LONG)Read(28) != 0) return STATUS_UNSUCCESSFUL;
    reply->Count = (bytes - 8) / 4;
    for (i = 0; i < reply->Count; i++) reply->Words[i] = Read(32 + i * 4);
    return STATUS_SUCCESS;
}

static VOID SmScmiProbeFastChannel(ULONG domain) {
    SM_REPLY reply;
    NTSTATUS status = SmScmiRequest(0x0b, domain, 7u, &reply);
    if (!NT_SUCCESS(status) || reply.Count < 5) return;

    ULONG attr = reply.Words[0];
    ULONG rateLimit = reply.Words[1];
    ULONGLONG chanAddr = ((ULONGLONG)reply.Words[3] << 32) | reply.Words[2];
    ULONG chanSize = reply.Words[4];
    if (!chanAddr || chanSize < 4u) return;

    PHYSICAL_ADDRESS pa;
    ULONGLONG pageBase = chanAddr & ~0xFFFULL;
    ULONG pageOff = (ULONG)(chanAddr & 0xFFFULL);
    if (pageOff + 4u > PAGE_SIZE) return;
    pa.QuadPart = (LONGLONG)pageBase;
    PUCHAR chanPage = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!chanPage) return;

    SM_FASTCHAN *fc = &Sm.Fast[domain];
    fc->ChanPage = chanPage;
    fc->ChanOffset = pageOff;
    fc->RateLimitUs = rateLimit;

    if ((attr & 1u) && reply.Count >= 11) {
        ULONGLONG dbAddr = ((ULONGLONG)reply.Words[6] << 32) | reply.Words[5];
        if (dbAddr) {
            ULONGLONG dbBase = dbAddr & ~0xFFFULL;
            ULONG dbOff = (ULONG)(dbAddr & 0xFFFULL);
            if (dbOff + 4u <= PAGE_SIZE) {
                pa.QuadPart = (LONGLONG)dbBase;
                fc->DbPage = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
                if (fc->DbPage) {
                    fc->DbOffset = dbOff;
                    fc->DbSetMask = ((ULONGLONG)reply.Words[8] << 32) | reply.Words[7];
                    fc->DbPreserveMask = ((ULONGLONG)reply.Words[10] << 32) | reply.Words[9];
                    fc->HasDoorbell = TRUE;
                }
            }
        }
    }
    fc->Available = TRUE;
}

static VOID SmScmiProbeGetFastChannel(ULONG domain) {
    SM_REPLY reply;
    NTSTATUS status = SmScmiRequest(0x0b, domain, 8u, &reply);
    if (!NT_SUCCESS(status) || reply.Count < 5) return;

    ULONGLONG chanAddr = ((ULONGLONG)reply.Words[3] << 32) | reply.Words[2];
    ULONG chanSize = reply.Words[4];
    if (!chanAddr || chanSize < 4u) return;

    PHYSICAL_ADDRESS pa;
    ULONGLONG pageBase = chanAddr & ~0xFFFULL;
    ULONG pageOff = (ULONG)(chanAddr & 0xFFFULL);
    if (pageOff + 4u > PAGE_SIZE) return;
    pa.QuadPart = (LONGLONG)pageBase;
    PUCHAR chanPage = (PUCHAR)MmMapIoSpaceEx(pa, PAGE_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    if (!chanPage) return;

    SM_FASTCHAN *fc = &Sm.FastGet[domain];
    fc->ChanPage = chanPage;
    fc->ChanOffset = pageOff;
    fc->RateLimitUs = reply.Words[1];
    fc->Available = TRUE;
}

/* 任意 IRQL 安全读取 CPUCP Perf-Get FastChannel (反映 OLTJ/LMPST 限频后的实时 P-State) */
LONG SmScmiReadFastGet(ULONG domain) {
    if (domain >= 2) return -1;
    SM_FASTCHAN *fc = &Sm.FastGet[domain];
    if (!fc->Available || !fc->ChanPage) return -1;
    ULONG val = READ_REGISTER_ULONG((PULONG)(fc->ChanPage + fc->ChanOffset));
    if (val >= SM_LEVEL_COUNT) return -1;
    return (LONG)val;
}

/* PASSIVE_LEVEL 调用 SCMI PERF_LEVEL_GET (cmd 0x08)，由 CPUCP 直接读取硬件 NCC DVFS_STS */
NTSTATUS SmScmiGetHwLevel(ULONG domain, ULONG *outLevel) {
    SM_REPLY reply;
    if (domain >= 2 || !outLevel) return STATUS_INVALID_PARAMETER;
    NTSTATUS status = SmScmiRequest(8u, domain, 0u, &reply);
    if (!NT_SUCCESS(status)) return status;
    if (reply.Count < 1 || reply.Words[0] >= SM_LEVEL_COUNT) return STATUS_DEVICE_PROTOCOL_ERROR;
    *outLevel = reply.Words[0];
    return STATUS_SUCCESS;
}

/* 综合返回真实硬件主频档位，供任务管理器 PEP Feedback 使用 */
ULONG SmCurrentRealLevel(ULONG domain) {
    if (domain >= 2) return 0;
    LONG applied = InterlockedCompareExchange(&Sm.Applied[domain], 0, 0);
    if (applied < 0 || applied >= SM_LEVEL_COUNT) applied = 0;
    LONG hw = InterlockedCompareExchange(&Sm.HwLevel[domain], 0, 0);
    LONG fg = SmScmiReadFastGet(domain);
    if (fg >= 0 && fg < SM_LEVEL_COUNT) {
        InterlockedExchange(&Sm.FastGetLevel[domain], fg);
    }
    if (hw >= 0 && hw < SM_LEVEL_COUNT) {
        if (fg >= 0 && fg < hw) return (ULONG)fg;
        return (ULONG)hw;
    }
    if (fg >= 0 && fg < SM_LEVEL_COUNT) return (ULONG)fg;
    return (ULONG)applied;
}

/* 可在 <= DISPATCH_LEVEL 无阻塞调用的 SCMI FastChannel 调频 */
BOOLEAN SmScmiSetFast(ULONG domain, ULONG index) {
    if (domain >= 2 || index >= SM_LEVEL_COUNT) return FALSE;
    SM_FASTCHAN *fc = &Sm.Fast[domain];
    if (!fc->Available || !fc->ChanPage) return FALSE;

    KIRQL irql;
    KeAcquireSpinLock(&Sm.FastLock, &irql);
    WRITE_REGISTER_ULONG((PULONG)(fc->ChanPage + fc->ChanOffset), index);
    __dsb(_ARM64_BARRIER_SY);
    if (fc->HasDoorbell && fc->DbPage) {
        ULONG cur = READ_REGISTER_ULONG((PULONG)(fc->DbPage + fc->DbOffset));
        ULONG next = (cur & (ULONG)fc->DbPreserveMask) | (ULONG)fc->DbSetMask;
        WRITE_REGISTER_ULONG((PULONG)(fc->DbPage + fc->DbOffset), next);
        __dsb(_ARM64_BARRIER_SY);
    }
    InterlockedExchange(&Sm.Applied[domain], (LONG)index);
    KeReleaseSpinLock(&Sm.FastLock, irql);
    return TRUE;
}

NTSTATUS SmScmiSet(ULONG domain, ULONG index) {
    SM_REPLY reply;
    NTSTATUS status;
    if (domain >= 2 || index >= SM_LEVEL_COUNT) return STATUS_INVALID_PARAMETER;
    if (SmScmiSetFast(domain, index)) return STATUS_SUCCESS;
    status = SmScmiRequest(7, domain, index, &reply);
    InterlockedExchange(&Sm.Applied[domain], NT_SUCCESS(status) ? (LONG)index : -1);
    return status;
}

NTSTATUS SmScmiInitialize(VOID) {
    PHYSICAL_ADDRESS address;
    SM_REPLY reply;
    ULONG domain, index;
    NTSTATUS status;
    KeInitializeSpinLock(&Sm.FastLock);
    address.QuadPart = 0x17b4e000;
    Sm.Mailbox = (PUCHAR)MmMapIoSpaceEx(address, 4096, PAGE_READWRITE | PAGE_NOCACHE);
    address.QuadPart = 0x17830000;
    Sm.Doorbell = (PUCHAR)MmMapIoSpaceEx(address, 4096, PAGE_READWRITE | PAGE_NOCACHE);
    if (!Sm.Mailbox || !Sm.Doorbell) return STATUS_INSUFFICIENT_RESOURCES;
    status = SmScmiRequest(0, 0, 0, &reply);
    if (!NT_SUCCESS(status) || !reply.Count || reply.Words[0] != 0x40000) return STATUS_NOT_SUPPORTED;
    status = SmScmiRequest(1, 0, 0, &reply);
    if (!NT_SUCCESS(status) || !reply.Count || (reply.Words[0] & 65535) != 2) return STATUS_NOT_SUPPORTED;
    for (domain = 0; domain < 2; domain++) {
        status = SmScmiRequest(3, domain, 0, &reply);
        if (!NT_SUCCESS(status) || reply.Count < 4 || (reply.Words[0] & 0x42000000) != 0x42000000)
            return STATUS_NOT_SUPPORTED;
        Sm.NominalKhz[domain] = reply.Words[2];
        if (Sm.NominalKhz[domain] < SmFrequencyKhz[domain][0] ||
            Sm.NominalKhz[domain] > SmFrequencyKhz[domain][SM_LEVEL_COUNT - 1]) return STATUS_NOT_SUPPORTED;
        for (index = 0; index < SM_LEVEL_COUNT; index++) {
            status = SmScmiRequest(4, domain, index, &reply);
            if (!NT_SUCCESS(status) || reply.Count < 6 || !(reply.Words[0] & 0xfff) ||
                reply.Words[4] != SmFrequencyKhz[domain][index] || reply.Words[5] != index)
                return STATUS_NOT_SUPPORTED;
        }
        SmScmiProbeFastChannel(domain);
        SmScmiProbeGetFastChannel(domain);
        Sm.Applied[domain] = -1;
        Sm.HwLevel[domain] = -1;
        Sm.FastGetLevel[domain] = -1;
        status = SmScmiSet(domain, 0);
        if (!NT_SUCCESS(status)) return status;
        ULONG hwLv = 0;
        if (NT_SUCCESS(SmScmiGetHwLevel(domain, &hwLv))) {
            Sm.HwLevel[domain] = (LONG)hwLv;
        }
    }
    return STATUS_SUCCESS;
}

VOID SmScmiClose(VOID) {
    for (ULONG d = 0; d < 2; d++) {
        Sm.Fast[d].Available = FALSE;
        if (Sm.Fast[d].ChanPage) { MmUnmapIoSpace(Sm.Fast[d].ChanPage, PAGE_SIZE); Sm.Fast[d].ChanPage = NULL; }
        if (Sm.Fast[d].DbPage) { MmUnmapIoSpace(Sm.Fast[d].DbPage, PAGE_SIZE); Sm.Fast[d].DbPage = NULL; }
        Sm.FastGet[d].Available = FALSE;
        if (Sm.FastGet[d].ChanPage) { MmUnmapIoSpace(Sm.FastGet[d].ChanPage, PAGE_SIZE); Sm.FastGet[d].ChanPage = NULL; }
    }
    if (Sm.Mailbox) MmUnmapIoSpace(Sm.Mailbox, 4096);
    if (Sm.Doorbell) MmUnmapIoSpace(Sm.Doorbell, 4096);
    Sm.Mailbox = Sm.Doorbell = NULL;
}
