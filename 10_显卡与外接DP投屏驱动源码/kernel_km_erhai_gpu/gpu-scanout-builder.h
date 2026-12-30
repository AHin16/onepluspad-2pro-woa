#pragma once
static inline unsigned A830CopyPacket(unsigned op,unsigned count) {
    unsigned a=op,b=count;a^=a>>4;a^=a>>2;a^=a>>1;
    b^=b>>8;b^=b>>4;b^=b>>2;b^=b>>1;
    return 0x70000000u|(op<<16)|count|((~a&1)<<23)|((~b&1)<<15);
}
/* Adreno 830 SQE CP_MEMCPY (0x75) 单包严禁超过 256 KiB (65536 dwords)，
   否则单包巨型搬运（如 31MiB 整帧）会直接卡死 CP 微码触发连环 TDR。 */
#define A830_CP_MEMCPY_MAX_DWORDS 65536u
static inline unsigned A830BuildGpuCopy(unsigned *commands,unsigned capacity,
    unsigned long long source,unsigned long long sourceBytes,unsigned sourcePitch,
    unsigned long long destination,unsigned long long destinationBytes,unsigned destinationPitch,
    unsigned width,unsigned height) {
    if(!commands || !width || !height || width>0x3fffffffu ||
       ((source|destination|sourcePitch|destinationPitch)&3u) ||
       sourcePitch<width*4u || destinationPitch<width*4u || height>(0xffffffffu-8u)/6u)return 0;
    unsigned long long srcNeed=(unsigned long long)(height-1)*sourcePitch+width*4u;
    unsigned long long dstNeed=(unsigned long long)(height-1)*destinationPitch+width*4u;
    if(srcNeed>sourceBytes || dstNeed>destinationBytes ||
       source+srcNeed<source || destination+dstNeed<destination ||
       (source<destination+dstNeed && destination<source+srcNeed))return 0;
    unsigned totalChunks=0;
    unsigned contiguous=(sourcePitch==destinationPitch && srcNeed/4<=0xffffffffu);
    if(contiguous) {
        unsigned long long totalDwords=srcNeed/4;
        totalChunks=(unsigned)((totalDwords+A830_CP_MEMCPY_MAX_DWORDS-1)/A830_CP_MEMCPY_MAX_DWORDS);
    } else {
        unsigned rowChunks=(width+A830_CP_MEMCPY_MAX_DWORDS-1)/A830_CP_MEMCPY_MAX_DWORDS;
        if(height>(0xffffffffu-8u)/(6u*rowChunks))return 0;
        totalChunks=height*rowChunks;
    }
    unsigned words=totalChunks*6u+8u;
    if(capacity<words)return 0;
    unsigned at=0;
    commands[at++]=A830CopyPacket(0x17,1);commands[at++]=1; /* BR only */
    commands[at++]=A830CopyPacket(0x26,0); /* GPU-side WFI, no host wait */
    if(contiguous) {
        unsigned long long rem=srcNeed/4;
        unsigned long long off=0;
        while(rem) {
            unsigned chunk=(rem>A830_CP_MEMCPY_MAX_DWORDS)?A830_CP_MEMCPY_MAX_DWORDS:(unsigned)rem;
            unsigned long long src=source+off;
            unsigned long long dst=destination+off;
            commands[at++]=A830CopyPacket(0x75,5);commands[at++]=chunk;
            commands[at++]=(unsigned)src;commands[at++]=(unsigned)(src>>32);
            commands[at++]=(unsigned)dst;commands[at++]=(unsigned)(dst>>32);
            off+=(unsigned long long)chunk*4u;
            rem-=chunk;
        }
    } else {
        for(unsigned y=0;y<height;y++) {
            unsigned long long rowSrc=source+(unsigned long long)y*sourcePitch;
            unsigned long long rowDst=destination+(unsigned long long)y*destinationPitch;
            unsigned rem=width,off=0;
            while(rem) {
                unsigned chunk=(rem>A830_CP_MEMCPY_MAX_DWORDS)?A830_CP_MEMCPY_MAX_DWORDS:rem;
                unsigned long long src=rowSrc+off;
                unsigned long long dst=rowDst+off;
                commands[at++]=A830CopyPacket(0x75,5);commands[at++]=chunk;
                commands[at++]=(unsigned)src;commands[at++]=(unsigned)(src>>32);
                commands[at++]=(unsigned)dst;commands[at++]=(unsigned)(dst>>32);
                off+=chunk*4u;
                rem-=chunk;
            }
        }
    }
    commands[at++]=A830CopyPacket(0x12,0); /* CP_WAIT_MEM_WRITES */
    commands[at++]=A830CopyPacket(0x17,1);commands[at++]=3;
    /* Two CP_NOP payload dwords keep an even, stable packet tail. */
    commands[at++]=A830CopyPacket(0x10,1);commands[at++]=0;
    return at;
}
