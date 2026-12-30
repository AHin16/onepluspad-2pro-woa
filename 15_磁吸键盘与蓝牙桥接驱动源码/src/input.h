/* Scroll gain in Q8, speed in coordinate units/ms multiplied by 256. */
static int scrollGain(int v){
    return v<=128?128:v<512?128+(v-128)*128/384:
        v<1024?256+(v-512)*38/512:294;
}
/* Keep a signed wheel phase across direction changes. The first
 * detent uses a start threshold; subsequent boundaries have a small
 * hysteresis of 5 coordinate units (55 - 2 * 25). */
static int wheelPhase(int *phase,int *started){
    int value=*phase,mag=value<0?-value:value;
    int threshold=*started?30:32;
    if(mag<threshold)return 0;
    int ticks=1+(mag-threshold)/55;
    ticks=clampMove(ticks);
    if(value<0)ticks=-ticks;
    *phase-=ticks*55;*started=1;
    return ticks;
}
/* High resolution HID units: 120 per normal detent. */
static int fineWheel(int *phase){
    int ticks=clampMove(*phase/55);
    *phase-=ticks*55;
    return ticks;
}
static void setWheelMode(Link *l,unsigned mode){
    if(l->wheelMode==mode)return;
    l->wheelMode=mode;
    l->pan=l->scroll=l->finePan=l->fineScroll=0;
    l->scrollAxis=l->scrollStarted=0;
    l->rawPan=l->rawScroll=l->fracPan=l->fracScroll=l->velocity=0;
}
/* R8, OPD2413. Called serially by the receive loop. No external input hooks. */
static void mouse(Link *l,Sink out,void *ctx,int button,int dx,int dy,int wheel){
    Byte r[6]={2,(Byte)button,(Byte)clampMove(dx),(Byte)clampMove(dy),(Byte)clampMove(wheel),0};
    out(ctx,r,6);
    if(button==4&&l->click!=4)l->gestures.middleDown++;
    if(l->click==4&&button!=4)l->gestures.middleUp++;
    l->click=button;
}
static void cancelPad(Link *l,Sink out,void *ctx){
    if(l->click)mouse(l,out,ctx,0,0,0,0);
    l->mask=0;l->mode=l->scroll=l->tap=l->peak=l->remX=l->remY=0;
    l->swipeMask=l->swipeDone=l->desktop=0;
    l->pan=l->scrollAxis=l->scrollStarted=0;
    l->finePan=l->fineScroll=0;
    l->rawPan=l->rawScroll=l->fracPan=l->fracScroll=l->velocity=0;
}
static void lift(Link *l,Sink out,void *ctx) {
    /* 仅在确实存在未释放按键/鼠标/媒体键状态时才提交清零 HID 报告，
     * 避免空闲探测超时周期性发送全零鼠标包导致系统从现代待机/息屏被 Input Mouse 唤醒。 */
    int keyDown=l->mods||((l->actions&8)!=0);
    for(unsigned i=0;i<6;i++)if(l->mapped[i]){keyDown=1;break;}
    if(keyDown){const Byte k[9]={1};out(ctx,k,9);}
    if(l->click){
        const Byte m[6]={2};
        out(ctx,m,6);
        if(l->click==4)l->gestures.middleUp++;
        l->click=0;
    }
    if(l->consumer){const Byte c[3]={3};out(ctx,c,3);}
    cancelPad(l,out,ctx);
    for(unsigned i=0;i<6;i++)l->held[i]=l->mapped[i]=0;
    l->mods=l->actions=l->consumer=l->media[0]=l->media[1]=0;
    l->active=l->wake=l->awake=0;l->head=l->pos=l->need=0;
    l->ledStatus=l->hasHeartbeat=0;
}
static int contains(const Byte *p,Byte k){
    for(int i=0;i<6;i++)if(p[i]==k)return 1;
    return 0;
}
static int hasMedia(Link *l,unsigned k){return l->media[0]==k||l->media[1]==k;}
static int fnMedia(Link *l){return hasMedia(l,0x1d0)||hasMedia(l,0x393);}
static int fnKey(const Byte *p){return contains(p,0x72);}
static int numberIndex(Byte k){
    if(k>=0x1e&&k<=0x27)return k-0x1e;
    return k==0x2d?10:k==0x2e?11:-1;
}
static void inputKeys(Link *l,const Byte *d,unsigned len,int media,Sink out,void *ctx){
    int wasFn=fnKey(l->held)||fnMedia(l);
    if(media){
        if(len!=2&&len<4){l->badInput++;return;}
        l->media[0]=d[0]+256u*d[1];l->media[1]=len>=4?d[2]+256u*d[3]:0;
        l->events.media++;
    }else{
        if(len<8){l->badInput++;return;}
        l->key++;
        int fn=fnKey(d+2)||fnMedia(l);
        Byte next[6]={0};
        for(int i=0;i<6;i++){
            Byte raw=d[i+2];
            if(raw<=3||raw>0xe7||raw==0x72||raw==0x68||raw==0x6b||raw==0x6c||raw==0x73)continue;
            int num=numberIndex(raw);
            next[i]=raw;
            if(num<0)continue;
            /* The first down fixes the output until release, even if Fn
             * is released first or firmware reorders the six slots. */
            int j=0;
            while(j<6&&l->held[j]!=raw)j++;
            if(j<6)next[i]=l->mapped[j];
            else if(fn){next[i]=(Byte)(0x3a+num);l->events.fnCombo++;}
        }
        for(int i=0;i<6;i++){l->held[i]=d[i+2];l->mapped[i]=next[i];}
        l->mods=d[0];
    }
    if(!wasFn&&(fnKey(l->held)||fnMedia(l)))l->events.fnDown++;
    /* Firmware can send special keys on either page. F16/F17 already
     * switch the pad on this model: don't toggle it a second time. */
    unsigned actions=0;
    if(contains(l->held,0x68)||hasMedia(l,0x391))actions|=1;
    if(contains(l->held,0x73)||hasMedia(l,0x38e))actions|=2;
    if(contains(l->held,0x6b)||contains(l->held,0x6c)||hasMedia(l,0x392))actions|=4;
    if(hasMedia(l,0x224))actions|=8;
    unsigned press=actions&~l->actions,change=actions^l->actions;
    l->actions=actions;
    if(press&4){cancelPad(l,out,ctx);l->events.padSwitch++;}
    if(press&8)l->events.back++;
    Byte r[9]={1,l->mods,0};
    int j=3;
    for(int i=0;i<6;i++)if(l->mapped[i]&&!contains(r+3,l->mapped[i]))r[j++]=l->mapped[i];
    if((actions&8)&&j<9&&!contains(r+3,0x29))r[j++]=0x29;
    if(!media||(change&8))out(ctx,r,9);
    /* Pulse shortcuts only on a clean keyboard. Never hold Win or Alt
     * while the user types subsequent keys or replace an existing chord. */
    if(j==3&&!l->mods&&((press&3)==1||(press&3)==2)){
        int mic=(press&3)==1;
        if(mic)l->events.mic++;else l->events.lock++;
        r[1]=mic?0x0c:0x08;
        out(ctx,r,9);r[3]=mic?0x0e:0x0f;out(ctx,r,9);
        r[3]=0;out(ctx,r,9);r[1]=0;out(ctx,r,9);
    }
    unsigned usage=0;
    for(int i=0;i<2;i++){
        unsigned v=l->media[i];
        if(v==0x6f||v==0x70||v==0xb5||v==0xb6||v==0xcd||v==0xe2||v==0xe9||v==0xea){
            usage=v;
            if(v==l->consumer)break;
        }
    }
    if(usage!=l->consumer){
        Byte c[3]={3,0,0};
        if(l->consumer)out(ctx,c,3);
        if(usage){c[1]=(Byte)usage;out(ctx,c,3);l->events.consumerDown++;}
        l->consumer=usage;
    }
}
/* One horizontal swipe per uninterrupted contact group. The HID mouse
 * remains separate from desktop handling, including on firmware lifts. */
static void swipe(Link *l,int n,int x,int y,int blocked){
    if(blocked||n>4||(l->swipeMask&&l->swipeMask!=l->mask))l->swipeDone=1;
    if(n!=4||l->swipeDone)return;
    if(!l->swipeMask){
        l->swipeMask=l->mask;l->swipeX=x;l->swipeY=y;l->swipeStart=l->last;
        for(unsigned i=0;i<5;i++)if(l->mask&(1u<<i))l->startX[i]=l->x[i];
        l->gestures.four++;
        return;
    }
    int dx=x-l->swipeX,dy=y-l->swipeY;
    int ax=dx<0?-dx:dx,ay=dy<0?-dy:dy;
    if(l->last-l->swipeStart>1100||(ay>=190&&ay>ax)){l->swipeDone=1;return;}
    if(ax<220||ax*2<ay*3)return;
    unsigned together=0;
    for(unsigned i=0;i<5;i++)if(l->mask&(1u<<i)){
        int delta=l->x[i]-l->startX[i];
        if((dx<0?-delta:delta)>=105)together++;
    }
    if(together<3)return;
    l->swipeDone=1;
    if(dx<0){l->desktop=1;l->gestures.leftSwipe++;}
    else {l->desktop=2;l->gestures.rightSwipe++;}
}
static void touch(Link *l,const Byte *d,unsigned len,Sink out,void *ctx) {
    if(len<2||d[len-2]>5||5u*d[len-2]+2>len){l->badInput++;cancelPad(l,out,ctx);return;}
    unsigned num=d[len-2],seen=0,now=l->last;
    int palm=0;
    for(unsigned i=0;i<num;i++){
        const Byte *p=d+5*i;
        unsigned id=p[0]>>4;
        if(id>=5||(seen&(1u<<id))||((p[0]&3)==3&&
          ((p[1]+256*p[2])>2764||(p[3]+256*p[4])>1630))){
            l->badInput++;cancelPad(l,out,ctx);return;
        }
        if((p[0]&3)==2)palm=1;
        seen|=1u<<id;
    }
    if(now-l->lastPad>350&&!l->click&&l->mask)cancelPad(l,out,ctx);
    l->lastPad=now;l->pad++;
    unsigned old=l->mask;
    int moved=0;
    if(!num)l->mask=0;
    for(unsigned i=0;i<num;i++){
        const Byte *p=d+5*i;
        unsigned id=p[0]>>4,bit=1u<<id;
        if((p[0]&3)==3){
            int x=p[1]+256*p[2],y=p[3]+256*p[4];
            if(!(old&bit)){l->startX[id]=x;l->startY[id]=y;}
            int a=x-l->startX[id],b=y-l->startY[id];
            if(a*a+b*b>38*38)moved=1;
            l->mask|=bit;l->x[id]=x;l->y[id]=y;
        }else l->mask&=~bit;
    }
    int x=0,y=0,n=0,dx=0,dy=0,wheel=0,pan=0;
    for(unsigned id=0;id<5;id++)if(l->mask&(1u<<id)){n++;x+=l->x[id];y+=l->y[id];}
    if(n){x/=n;y/=n;}
    int physical=d[len-1]&3;
    if(!old&&n){l->tap=1;l->peak=n;l->started=now;l->swipeMask=l->swipeDone=0;}
    if(n>l->peak)l->peak=n;
    if(n==2&&l->mode!=2)l->events.two++;
    if(n==3&&l->mode!=3)l->gestures.three++;
    swipe(l,n,x,y,physical||l->click||palm||l->mods||l->actions||l->consumer);
    if(physical||l->click||palm||n>3||moved||now-l->started>(l->peak==3?300u:240u)||
       (old&&l->mask&&!(old&l->mask)))l->tap=0;
    int btn=0;
    if(physical){
        /* Decide once at the hardware down edge. Dropping a finger while
         * dragging must not turn middle into a right or left click. */
        if(l->click)btn=l->click;
        else if(l->peak==3&&(n==3||l->mode==3)&&!palm)btn=4;
        else if(n==2||l->mode==2||(physical&2)){btn=2;l->events.right++;}
        else {btn=1;l->events.left++;}
    }
    if(old==l->mask&&l->mode==n){
        if((n==1&&(l->peak==1||btn))||(btn==4&&l->click==4&&n>=2&&n<=3)){
            l->remX+=x-l->prevx;l->remY+=y-l->prevy;
            dx=l->remX/2;dy=l->remY/2;l->remX-=2*dx;l->remY-=2*dy;
        }
        if(n==2&&!btn&&!l->click&&l->peak==2){
            int mx=x-l->prevx,my=y-l->prevy;
            unsigned dt=now-l->scrollTime;
            if(dt<4)dt=4;
            if(dt>50)dt=50;
            int speed=mx<0?-mx:mx;
            int sy=my<0?-my:my;
            if(sy>speed)speed=sy;
            speed=speed*256/(int)dt;
            l->velocity=l->velocity?(3*l->velocity+speed)/4:speed;
            int v=l->velocity;
            /* Q8 gain: 0.5x low, 1x at 2 units/ms, max 1.15x. */
            int gain=scrollGain(v);
            if(l->scrollAxis==1)my=0;
            else if(l->scrollAxis==2)mx=0;
            l->rawPan+=mx;l->rawScroll+=my;
            l->fracPan+=mx*gain;l->fracScroll+=my*gain;
            int sx=l->fracPan/256,sy2=l->fracScroll/256;
            l->fracPan%=256;l->fracScroll%=256;
            l->pan+=sx;l->scroll+=sy2;
            if(l->wheelMode&4u)l->finePan+=sx*120;
            if(l->wheelMode&1u)l->fineScroll+=sy2*120;
            int ax=l->rawPan<0?-l->rawPan:l->rawPan,ay=l->rawScroll<0?-l->rawScroll:l->rawScroll;
            if(!l->scrollAxis && (ax>=(l->wheelMode?8:32)||ay>=(l->wheelMode?8:32))){
                if(ax*2>=ay*3)l->scrollAxis=1;
                else if(ay*2>=ax*3)l->scrollAxis=2;
                else if(ax+ay>=80)l->scrollAxis=ax>ay?1:2;
            }
            if(l->scrollAxis){
                int horizontal=l->scrollAxis==1;
                int fine=(l->wheelMode & (horizontal?4u:1u))!=0;
                int ticks=fine?fineWheel(horizontal?&l->finePan:&l->fineScroll):
                    wheelPhase(horizontal?&l->pan:&l->scroll,&l->scrollStarted);
                if(fine){if(horizontal)l->pan=0;else l->scroll=0;}
                if(ticks){
                    if(l->scrollAxis==1)pan=-ticks;else wheel=ticks;
                    l->tap=0;l->swipeDone=1;l->events.wheels++;
                }
                if(l->scrollAxis==1){l->scroll=0;l->fineScroll=0;}
                else {l->pan=0;l->finePan=0;}
            }
        }
    }else {l->scroll=l->remX=l->remY=0;l->pan=l->scrollAxis=l->scrollStarted=0;
        l->finePan=l->fineScroll=0;
        l->rawPan=l->rawScroll=l->fracPan=l->fracScroll=l->velocity=0;
    }
    l->scrollTime=now;
    l->mode=n;l->prevx=x;l->prevy=y;
    if(dx||dy)l->events.motion++;
    if(pan){
        Byte r[6]={2,(Byte)btn,(Byte)clampMove(dx),(Byte)clampMove(dy),(Byte)clampMove(wheel),(Byte)pan};
        out(ctx,r,6);l->click=btn;
    }else if(btn!=l->click||dx||dy||wheel)mouse(l,out,ctx,btn,dx,dy,wheel);
    if(!n){
        if(old&&l->tap&&l->peak>=1&&l->peak<=3){
            if(l->peak==3)l->gestures.tap3++;
            else if(l->peak==2)l->events.tap2++;else l->events.tap1++;
            mouse(l,out,ctx,l->peak==3?8:l->peak,0,0,0);mouse(l,out,ctx,0,0,0,0);
        }
        l->tap=0;l->peak=0;
    }
}
