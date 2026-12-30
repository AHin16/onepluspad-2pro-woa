using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;
public static class FnMapper {
 delegate IntPtr Hook(int code,IntPtr w,IntPtr l);
 static Hook callback=Handle;
 static IntPtr hook;
 static uint threadId;
 static Thread thread;
 static ManualResetEvent ready=new ManualResetEvent(false);
 static bool fn,ok;
 static string contactKey;
 static Dictionary<int,int> held=new Dictionary<int,int>();
 [StructLayout(LayoutKind.Sequential)] struct K {public ushort vk,scan;public uint flags,time;public IntPtr extra;}
 [StructLayout(LayoutKind.Explicit,Size=40)] struct IN { [FieldOffset(0)]public uint type;[FieldOffset(8)]public K key;}
 [StructLayout(LayoutKind.Sequential)] struct LL {public uint vk,scan,flags,time;public IntPtr extra;}
 [StructLayout(LayoutKind.Sequential)] struct MSG {public IntPtr hwnd;public uint message;public UIntPtr w;public IntPtr l;public uint time;public int x,y;public uint priv;}
 [DllImport("user32.dll",SetLastError=true)] static extern IntPtr SetWindowsHookEx(int id,Hook cb,IntPtr module,uint tid);
 [DllImport("user32.dll")] static extern bool UnhookWindowsHookEx(IntPtr h);
 [DllImport("user32.dll")] static extern IntPtr CallNextHookEx(IntPtr h,int c,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] static extern int GetMessage(out MSG m,IntPtr h,uint a,uint b);
 [DllImport("user32.dll")] static extern bool PostThreadMessage(uint id,uint msg,UIntPtr w,IntPtr l);
 [DllImport("kernel32.dll")] static extern uint GetCurrentThreadId();
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode)] static extern IntPtr GetModuleHandle(string s);
 [DllImport("user32.dll",EntryPoint="SendInput",SetLastError=true)] static extern uint SendInput(uint n,IN[] inputs,int size);
 public static int Map(int k){
  if(k>=0x31&&k<=0x39)return 0x70+k-0x31;
  if(k==0x30)return 0x79;
  if(k==0xBD)return 0x7A;
  if(k==0xBB)return 0x7B;
  return 0;
 }
 static void Send(int k,bool up){
  IN v=new IN();v.type=1;v.key.vk=(ushort)k;v.key.flags=up?2u:0u;
  SendInput(1,new IN[]{v},40);
 }
 static IntPtr Handle(int code,IntPtr w,IntPtr l){
  if(code>=0 && MouseBridge.CanRun(contactKey)){
   LL e=(LL)Marshal.PtrToStructure(l,typeof(LL));
   if(e.vk==0xA6){
    int message=w.ToInt32();bool release=message==0x101||message==0x105;
    Send(0x1B,release);return new IntPtr(1);
   }
   if((e.flags&0x10)==0){
    int k=(int)e.vk;int msg=w.ToInt32();bool up=msg==0x101||msg==0x105;
    if(k==0x86){fn=!up;return new IntPtr(1);}
    int mapped;
    if(held.TryGetValue(k,out mapped)){
     Send(mapped,up);if(up)held.Remove(k);return new IntPtr(1);
    }
    if(fn&&!up&&(mapped=Map(k))!=0){
     held[k]=mapped;Send(mapped,false);return new IntPtr(1);
    }
   }
  }
  return CallNextHookEx(hook,code,w,l);
 }
 static void Loop(){
  threadId=GetCurrentThreadId();hook=SetWindowsHookEx(13,callback,GetModuleHandle(null),0);
  ok=hook!=IntPtr.Zero;ready.Set();
  if(!ok)return;
  try{MSG m;while(GetMessage(out m,IntPtr.Zero,0,0)>0){}}
  finally{UnhookWindowsHookEx(hook);hook=IntPtr.Zero;foreach(int k in held.Values)Send(k,true);held.Clear();fn=false;}
 }
 public static bool Start(string key){
  if(thread!=null&&thread.IsAlive)return ok;
  contactKey=key;
  ready.Reset();ok=false;thread=new Thread(Loop);thread.IsBackground=true;thread.SetApartmentState(ApartmentState.STA);thread.Start();ready.WaitOne(3000);return ok;
 }
 public static void Stop(){if(thread!=null&&thread.IsAlive){PostThreadMessage(threadId,0x12,UIntPtr.Zero,IntPtr.Zero);thread.Join(3000);}}
}

