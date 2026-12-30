#pragma once

static inline ULONG GpuChooseLevel(const ULONG *khz,ULONG maximum,ULONG desired) {
    ULONG level=1;
    while(level<maximum && khz[level]<desired)++level;
    return level;
}
static inline ULONG GpuBusyLevel(const ULONG *khz,ULONG current,ULONG busy,ULONG avgBusy,ULONG ceiling) {
    /* 区分真重载与 4ms 短帧脉冲：
     * - 真游戏/3D 跑分：滑动平均 avgBusy >=55%（或瞬时 >=80% 且 avgBusy >=40%），8ms 内直冲满血 1100MHz；
     * - 中载稳步提频：avgBusy >=42% 或瞬时 >=70% 且 avgBusy >=32%，按需缓升不卡顿；
     * - 轻载桌面/动态壁纸/普通视频：按 avgBusy 目标维持 40%~55% 高能效区间，避免单帧 4ms 毛刺把 GPU 锁死在 1100MHz TURBO_L1。 */
    if(avgBusy>=55 || (busy>=80 && avgBusy>=40))return min(current+6,ceiling);
    if(avgBusy>=42 || (busy>=70 && avgBusy>=32))return min(current+1,ceiling);
    if(avgBusy<=DVFS_IDLE_PERCENT)return 1u;
    ULONG desired=GpuChooseLevel(khz,ceiling,khz[current]*avgBusy/52);
    if(avgBusy>=34)return max(current,desired);
    return current>1 && desired<current-1?current-1:desired;
}
static inline ULONG GpuResponsiveDemand(const ULONG *khz,ULONG current,ULONG busy,ULONG avgBusy,ULONG ceiling,BOOLEAN slow,BOOLEAN hold) {
    ULONG level=GpuBusyLevel(khz,current,busy,avgBusy,ceiling);
    if(slow)level=max(level,min(current+4,ceiling));
    if(hold)level=max(level,min(current,ceiling));
    return min(level,ceiling);
}
