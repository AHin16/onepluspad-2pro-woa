#pragma once
#define DVFS_SAMPLE_100NS 90000
#define DVFS_IDLE_PERCENT 9

static inline LONG DvfsTemperatureAverage(LONG average,LONG temperature) {
    return average==MINLONG?temperature*8:average+temperature-average/8;
}
static inline BOOLEAN DvfsHold(ULONGLONG now,ULONGLONG raised,int pending,ULONGLONG last) {
    return raised && now-raised<900000 && (pending || (last && now-last<=1800000));
}
static inline ULONG DvfsDelayDown(ULONG target,ULONG current,ULONG busy,ULONG ceiling,ULONG *samples) {
    /* 空闲/轻载均采用滞回防抖降频：空闲连续 8 次采样(32ms，跨过 60fps 帧间隙)或轻载 10 次(40ms)才降 1 档，
       确保游戏帧间隙不掉频、退出游戏/待机约 0.4 秒内平滑落回 222 MHz 最低省电档。 */
    if(target<current && current<=ceiling) {
        ULONG need=(busy<=DVFS_IDLE_PERCENT)?8u:10u;
        if(++*samples<need)return current;
        if(target+1<current)target=current-1;
    }
    *samples=0;return target;
}
