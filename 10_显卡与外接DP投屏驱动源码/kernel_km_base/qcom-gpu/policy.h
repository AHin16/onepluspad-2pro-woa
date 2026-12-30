#pragma once

static inline ULONG GpuChooseLevel(const ULONG *khz,ULONG maximum,ULONG desired) {
    ULONG level=1;
    while(level<maximum && khz[level]<desired)++level;
    return level;
}
static inline ULONG GpuBusyLevel(const ULONG *khz,ULONG current,ULONG busy,ULONG avgBusy,ULONG ceiling) {
    /* 升频看 4ms 瞬时 busy（重载/游戏毫秒级秒冲 1100MHz）；降频看滑动平均 avgBusy（免疫 60/120/144Hz 帧脉冲毛刺） */
    if(busy>=45)return min(current+6,ceiling);
    if(avgBusy<=DVFS_IDLE_PERCENT)return 1u;
    ULONG desired=GpuChooseLevel(khz,ceiling,khz[current]*avgBusy/40);
    if(avgBusy>=30)return max(current,desired);
    return current>1 && desired<current-1?current-1:desired;
}
static inline ULONG GpuResponsiveDemand(const ULONG *khz,ULONG current,ULONG busy,ULONG avgBusy,ULONG ceiling,BOOLEAN slow,BOOLEAN hold) {
    ULONG level=GpuBusyLevel(khz,current,busy,avgBusy,ceiling);
    if(slow)level=max(level,min(current+4,ceiling));
    if(hold)level=max(level,min(current,ceiling));
    return min(level,ceiling);
}
