using System;
using System.Text;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
public static class MouseBridge {
 [StructLayout(LayoutKind.Sequential)] struct IFACE { public int cbSize; public Guid guid; public int flags; public IntPtr reserved; }
 [StructLayout(LayoutKind.Sequential)] struct DEV { public int cbSize; public Guid guid; public int devInst; public IntPtr reserved; }
 [StructLayout(LayoutKind.Sequential)] struct CAPS {
  public ushort Usage,UsagePage,InputLength,OutputLength,FeatureLength;
  [MarshalAs(UnmanagedType.ByValArray,SizeConst=17)] public ushort[] Reserved;
  public ushort LinkNodes,InputButtons,InputValues,InputIndices,OutputButtons,OutputValues,OutputIndices,FeatureButtons,FeatureValues,FeatureIndices;
 }
 [DllImport("hid.dll")] static extern void HidD_GetHidGuid(out Guid g);
 [DllImport("setupapi.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern IntPtr SetupDiGetClassDevs(ref Guid g,IntPtr e,IntPtr p,int flags);
 [DllImport("setupapi.dll",SetLastError=true)] static extern bool SetupDiEnumDeviceInterfaces(IntPtr h,IntPtr d,ref Guid g,int i,ref IFACE f);
 [DllImport("setupapi.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool SetupDiGetDeviceInterfaceDetail(IntPtr h,ref IFACE f,IntPtr detail,int size,out int required,ref DEV d);
 [DllImport("setupapi.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool SetupDiGetDeviceInstanceId(IntPtr h,ref DEV d,StringBuilder s,int n,out int required);
 [DllImport("setupapi.dll")] static extern bool SetupDiDestroyDeviceInfoList(IntPtr h);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern SafeFileHandle CreateFile(string p,uint access,uint share,IntPtr sec,uint creation,uint flags,IntPtr template);
 [DllImport("hid.dll",SetLastError=true)] static extern bool HidD_GetPreparsedData(SafeFileHandle h,out IntPtr p);
 [DllImport("hid.dll")] static extern bool HidD_FreePreparsedData(IntPtr p);
 [DllImport("hid.dll")] static extern int HidP_GetCaps(IntPtr p,out CAPS c);

 [DllImport("hid.dll")] static extern int HidP_GetButtonCaps(int type,IntPtr caps,ref ushort count,IntPtr p);

 [DllImport("hid.dll")] static extern int HidP_GetValueCaps(int type,IntPtr caps,ref ushort count,IntPtr p);
 [DllImport("hid.dll")] static extern int HidP_GetUsageValue(int type,ushort page,ushort link,ushort usage,out uint value,IntPtr p,byte[] report,uint length);

 [DllImport("hid.dll")] static extern int HidP_GetUsages(int type,ushort page,ushort link,[Out] ushort[] usages,ref uint count,IntPtr p,byte[] report,uint length);
 [DllImport("user32.dll")] static extern short GetAsyncKeyState(int key);
 [StructLayout(LayoutKind.Sequential)] struct MI {public int dx,dy;public uint data,flags,time;public IntPtr extra;}
 [StructLayout(LayoutKind.Explicit,Size=40)] struct INPUT {[FieldOffset(0)] public uint type;[FieldOffset(8)] public MI mouse;}
 [DllImport("user32.dll",SetLastError=true)] static extern uint SendInput(uint n,INPUT[] inputs,int size);
 static void Send(int dx,int dy,uint flags,int data){
  INPUT x=new INPUT();x.type=0;x.mouse.dx=dx;x.mouse.dy=dy;x.mouse.flags=flags;x.mouse.data=unchecked((uint)data);
  SendInput(1,new INPUT[]{x},40);
 }
 static bool Has(IntPtr p,byte[] data,int len,ushort page,ushort link,ushort usage){
  ushort[] u=new ushort[64];uint n=64;
  int s=HidP_GetUsages(0,page,link,u,ref n,p,data,(uint)len);
  if(s!=0x00110000)return false;
  for(int i=0;i<n&&i<u.Length;i++)if(u[i]==usage)return true;
  return false;
 }
 [DllImport("kernel32.dll")] static extern ulong GetTickCount64();
 [DllImport("kernel32.dll", SetLastError=true)] static extern bool CancelIoEx(SafeFileHandle file,IntPtr overlapped);
 internal static bool IsFreshOpenGate(byte[] sample,uint now) {
  if(sample==null || sample.Length!=12 || BitConverter.ToUInt32(sample,0)!=1
     || BitConverter.ToUInt32(sample,4)!=1)return false;
  int age=unchecked((int)(now-BitConverter.ToUInt32(sample,8)));
  return age>=-32 && age<=1000;
 }
 static bool Allowed(string key) {
  try {
   using(var k=Microsoft.Win32.Registry.LocalMachine.OpenSubKey(key,false)){
    var sample=k==null?null:k.GetValue("PogoBridgeGateV1") as byte[];
    return IsFreshOpenGate(sample,unchecked((uint)GetTickCount64()));
   }
  }catch{return false;}
 } public static bool CanRun(string key){return Allowed(key);}
 public static string Run(string[] ids,int seconds,string key,string[] keyboards){
  if(!Allowed(key))return "contact gate closed";
  Guid g;HidD_GetHidGuid(out g);IntPtr h=SetupDiGetClassDevs(ref g,IntPtr.Zero,IntPtr.Zero,0x12);
  if(h==new IntPtr(-1))return "enumeration failed";
  try{
   for(int i=0;i<4096;i++){
    IFACE f=new IFACE();f.cbSize=Marshal.SizeOf(typeof(IFACE));
    if(!SetupDiEnumDeviceInterfaces(h,IntPtr.Zero,ref g,i,ref f))break;
    DEV d=new DEV();d.cbSize=Marshal.SizeOf(typeof(DEV));int size;
    SetupDiGetDeviceInterfaceDetail(h,ref f,IntPtr.Zero,0,out size,ref d);
    if(size<8)continue;
    IntPtr buf=Marshal.AllocHGlobal(size);
    try{
     Marshal.WriteInt32(buf,IntPtr.Size==8?8:6);
     if(!SetupDiGetDeviceInterfaceDetail(h,ref f,buf,size,out size,ref d))continue;
     var id=new StringBuilder(1024);int needed;
     if(!SetupDiGetDeviceInstanceId(h,ref d,id,id.Capacity,out needed))continue;
     if(Array.FindIndex(ids,x=>String.Equals(x,id.ToString(),StringComparison.OrdinalIgnoreCase))<0)continue;
     string path=Marshal.PtrToStringUni(IntPtr.Add(buf,4));
     using(var file=CreateFile(path,0x80000000,3,IntPtr.Zero,3,0x40000000,IntPtr.Zero)){
      if(file.IsInvalid)return "open failed";
      IntPtr p;if(!HidD_GetPreparsedData(file,out p))return "preparsed failed";
      try{
       CAPS c;if(HidP_GetCaps(p,out c)!=0x00110000||c.UsagePage!=13||c.Usage!=5)return "not touchpad";
       var links=new System.Collections.Generic.List<ushort>();
       IntPtr caps=Marshal.AllocHGlobal(Math.Max(1,(int)c.InputValues)*72);
       try{
        ushort n=c.InputValues;
        if(HidP_GetValueCaps(0,caps,ref n,p)==0x00110000)
         for(int j=0;j<n;j++){IntPtr b=IntPtr.Add(caps,j*72);
          ushort link=(ushort)Marshal.ReadInt16(b,6);
          if((ushort)Marshal.ReadInt16(b,0)==13&&(ushort)Marshal.ReadInt16(b,56)==0x51&&!links.Contains(link))
           links.Add(link);
         }
       }finally{Marshal.FreeHGlobal(caps);}
       if(links.Count<1)return "no contact links";
       bool supportsSwipe=links.Count>=4 && links.Count<=32;
       var swipe=new FourFingerSwipe(supportsSwipe?links.Count:0);
       var slotX=new int[supportsSwipe?links.Count:0];
       var desktops=new DesktopSwitch();
       int peakContacts=0,leftSwipes=0,rightSwipes=0,created=0,skippedSwipes=0;
       bool previous=false,tap=false,mechanical=false;
       int held=0,px=0,py=0,oldCount=0,peak=0,travel=0;
       int taps=0,presses=0,axis=0,velocity=0,rawX=0,rawY=0; double rx=0,ry=0,scroll=0,pan=0; long scrollTime=0;
       long start=0;int reports=0;string reason="finished";
       var watch=System.Diagnostics.Stopwatch.StartNew();
       try{
        using(var topRow=TopRow.Start(keyboards,key))
        using(var stream=new System.IO.FileStream(file,System.IO.FileAccess.Read,c.InputLength,true)){
         byte[] data=new byte[c.InputLength];
         var read=stream.ReadAsync(data,0,data.Length);
         try{
         FnMapper.Start(key);
         while(seconds==0 || watch.ElapsedMilliseconds<(long)seconds*1000){
          if((GetAsyncKeyState(0x11)&0x8000)!=0 && (GetAsyncKeyState(0x10)&0x8000)!=0 && (GetAsyncKeyState(0x7b)&0x8000)!=0){reason="paused";break;}
          if(!Allowed(key)){reason="gate closed";break;}
          if(!read.Wait(10))continue;
          if(!Allowed(key)){reason="gate closed";break;}
          int len=read.Result;if(len<=0){reason="HID stream ended";break;}reports++;
          int count=0,x=0,y=0,mask=0;
          for(int slot=0;slot<links.Count;slot++){
           ushort link=links[slot];
           if(!Has(p,data,len,13,link,0x42))continue;
           uint xx,yy;
           if(HidP_GetUsageValue(0,1,link,0x30,out xx,p,data,(uint)len)!=0x00110000 ||
              HidP_GetUsageValue(0,1,link,0x31,out yy,p,data,(uint)len)!=0x00110000)continue;
           x+=(int)xx;y+=(int)yy;count++;
           if(supportsSwipe){slotX[slot]=(int)xx;mask|=1<<slot;}
          }
          if(count>0){x/=count;y/=count;}
          long now=watch.ElapsedMilliseconds;
          bool b1=Has(p,data,len,9,0,1),b2=Has(p,data,len,9,0,2);
          bool button=b1||b2;
          if(button && !mechanical){
           mechanical=true;tap=false;presses++;
           held=(b2||count==2)?2:count>=3?3:1;
           Send(0,0,held==1?2u:held==2?8u:0x20u,0);
          }else if(!button && mechanical){
           Send(0,0,held==1?4u:held==2?16u:0x40u,0);
           held=0;mechanical=false;
          }
          if(oldCount==0 && count>0){
           start=now;peak=count;travel=0;tap=!mechanical;rx=ry=scroll=pan=0;axis=velocity=rawX=rawY=0;scrollTime=now;
          }
          if(count>peak)peak=count;
          if(count>peakContacts)peakContacts=count;
          if(supportsSwipe){
           int direction=swipe.Update(count,mask,x,y,slotX,now,mechanical||axis!=0);
           if(direction!=0){
            string action=desktops.Switch(direction,now,key);
            if(action=="next")leftSwipes++;
            else if(action=="previous")rightSwipes++;
            else if(action=="create")created++;
            else skippedSwipes++;
           }
          }
          if(mechanical || peak>3)tap=false;
          if(count!=oldCount)previous=false;
          if(count>0 && previous && !swipe.OwnsGesture){
           int dx=x-px,dy=y-py;
           travel+=Math.Abs(dx)+Math.Abs(dy);
           if(travel>45)tap=false;
           if(Math.Abs(dx)<500 && Math.Abs(dy)<500){
            if(count==1 && !mechanical){
             rx+=dx*0.65;ry+=dy*0.65;
             int mx=(int)rx,my=(int)ry;rx-=mx;ry-=my;
             if(mx!=0||my!=0)Send(mx,my,1,0);
            }else if(count==2 && !mechanical){
             // R11 speed curve, Q8 smoothing and dominant-axis lock.
             int dt=(int)Math.Max(4,Math.Min(50,now-scrollTime));
             scrollTime=now;
             int speed=Math.Max(Math.Abs(dx),Math.Abs(dy))*256/dt;
             velocity=velocity==0?speed:(3*velocity+speed)/4;
             int gain=velocity<=128?128:velocity<512?128+(velocity-128)*128/384:
                      velocity<1024?256+(velocity-512)*38/512:294;
             rawX+=dx;rawY+=dy;
             scroll+=dy*gain/256.0*120/55;
             pan-=dx*gain/256.0*120/55;
             if(axis==0 && (Math.Abs(rawX)>=8 || Math.Abs(rawY)>=8)){
              int ax=Math.Abs(rawX),ay=Math.Abs(rawY);
              if(ax*2>=ay*3)axis=1;
              else if(ay*2>=ax*3)axis=2;
              else if(ax+ay>=80)axis=ax>ay?1:2;
             }
             if(axis!=0){
              tap=false;
              if(axis==1){
               int units=(int)pan;pan-=units;scroll=0;
               if(units!=0)Send(0,0,0x1000,Math.Max(-480,Math.Min(480,units)));
              }else{
               int units=(int)scroll;scroll-=units;pan=0;
               if(units!=0)Send(0,0,0x800,Math.Max(-480,Math.Min(480,units)));
              }
             }
            }
           }
          }
          if(count==0 && oldCount>0){
           if(tap && !mechanical && now-start<=300 && travel<=45){
            taps++;
            if(peak==1){Send(0,0,2,0);Send(0,0,4,0);}
            else if(peak==2){Send(0,0,8,0);Send(0,0,16,0);}
            else if(peak==3){Send(0,0,0x80,1);Send(0,0,0x100,1);}
           }
           tap=false;peak=0;
          }
          px=x;py=y;oldCount=count;previous=count>0;
          read=stream.ReadAsync(data,0,data.Length);
         }
         }finally{
          if(!read.IsCompleted)CancelIoEx(file,IntPtr.Zero);
          FnMapper.Stop();
         }
        }
       }finally{if(held!=0)Send(0,0,held==1?4u:held==2?16u:0x40u,0);}
       return reason+" reports="+reports+" taps="+taps+" presses="+presses+
              " maxContacts="+peakContacts+" next="+leftSwipes+" previous="+rightSwipes+
              " created="+created+" skipped="+skippedSwipes;
      }finally{HidD_FreePreparsedData(p);}
     }
    }finally{Marshal.FreeHGlobal(buf);}
   }
  }finally{SetupDiDestroyDeviceInfoList(h);}
  return "target absent";
 }
}









