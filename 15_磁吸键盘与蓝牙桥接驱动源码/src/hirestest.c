#include <assert.h>
#include <stdio.h>
#include "link.h"
static Link l;
static int vertical,horizontal,reports,small;
static void sink(void *ctx,const Byte *p,unsigned n){
    (void)ctx;
    assert(n==6&&p[0]==2);
    int w=(int8_t)p[4],h=(int8_t)p[5];
    vertical+=w;horizontal+=h;
    if(w||h){reports++;if((w&&w<15&&w> -15)||(h&&h<15&&h> -15))small++;}
}
static unsigned timeMs;
static void frame(int x,int y){
    Byte p[12]={3,(Byte)x,(Byte)(x>>8),(Byte)y,(Byte)(y>>8),
        19,(Byte)(x+100),(Byte)((x+100)>>8),(Byte)y,(Byte)(y>>8),2,0};
    l.last=timeMs+=8;touch(&l,p,sizeof(p),sink,0);
}
static void end(void){Byte p[2]={0};l.last=timeMs+=8;touch(&l,p,2,sink,0);}
int main(void){
    setWheelMode(&l,5);
    frame(500,300);
    for(int y=301;y<=340;y++)frame(500,y);
    assert(vertical>0&&reports>10&&small>10);
    int before=vertical;
    for(int y=339;y>=310;y--)frame(500,y);
    assert(vertical<before);
    end();vertical=horizontal=reports=small=0;
    frame(500,300);
    for(int x=501;x<=540;x++)frame(x,300);
    assert(horizontal<0&&reports>10&&small>10);
    end();setWheelMode(&l,0);vertical=horizontal=reports=small=0;
    frame(500,300);
    for(int y=301;y<=310;y++)frame(500,y);
    assert(!reports);
    for(int y=311;y<=380;y++)frame(500,y);
    assert(vertical>0&&reports<10);
    end();setWheelMode(&l,1);
    assert(l.wheelMode==1&&!l.scrollAxis&&!l.fineScroll);
    puts("PASS high-resolution slow vertical/horizontal, reversal, fallback and mode reset");
    return 0;
}
