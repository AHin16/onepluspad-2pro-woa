using System;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

internal sealed class TopRow : Form
{
    [StructLayout(LayoutKind.Sequential)] private struct Registration
    {
        public ushort Page, Usage;
        public uint Flags;
        public IntPtr Window;
    }
    [StructLayout(LayoutKind.Sequential)] private struct Header
    {
        public uint Type, Size;
        public IntPtr Device, Parameter;
    }
    [StructLayout(LayoutKind.Sequential)] private struct Keyboard
    {
        public ushort MakeCode, Flags, Reserved, Key;
        public uint Message, Extra;
    }
    [DllImport("user32.dll")] private static extern bool RegisterRawInputDevices(Registration[] devices,uint count,uint size);
    [DllImport("user32.dll")] private static extern uint GetRawInputData(IntPtr handle,uint command,IntPtr data,ref uint size,uint headerSize);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern uint GetRawInputDeviceInfo(IntPtr handle,uint command,StringBuilder name,ref uint size);
    [DllImport("user32.dll")] private static extern bool LockWorkStation();
    private static readonly uint HeaderSize = (uint)Marshal.SizeOf(typeof(Header));
    private static readonly int KeyboardSize = Marshal.SizeOf(typeof(Keyboard));
    private readonly string[] keyboardIds;
    private readonly string gateKey;
    private IntPtr pressedDevice;
    private bool registered;

    private TopRow(string[] keyboardIds,string gateKey)
    {
        this.keyboardIds = keyboardIds;
        this.gateKey = gateKey;
        ShowInTaskbar = false;
    }

    internal static IDisposable Start(string[] keyboardIds,string gateKey)
    {
        if (keyboardIds == null || keyboardIds.Length == 0) return null;
        var session = new Lifetime(keyboardIds,gateKey);
        return session;
    }

    protected override void OnHandleCreated(EventArgs args)
    {
        base.OnHandleCreated(args);
        registered = RegisterRawInputDevices(
            new[] { new Registration { Page=1, Usage=6, Flags=0x100, Window=Handle } },
            1,(uint)Marshal.SizeOf(typeof(Registration)));
    }

    protected override void OnHandleDestroyed(EventArgs args)
    {
        if (registered)
            RegisterRawInputDevices(new[] { new Registration { Page=1, Usage=6, Flags=1 } },
                                    1,(uint)Marshal.SizeOf(typeof(Registration)));
        base.OnHandleDestroyed(args);
    }

    internal static bool MatchesKeyboard(string path,string[] ids)
    {
        if (string.IsNullOrEmpty(path) || !path.StartsWith(@"\\?\",StringComparison.Ordinal)) return false;
        foreach (string id in ids)
            if (!string.IsNullOrEmpty(id) &&
                path.StartsWith(@"\\?\"+id.Replace('\\','#')+"#{",StringComparison.OrdinalIgnoreCase))
                return true;
        return false;
    }

    private bool IsTarget(IntPtr device)
    {
        if (device == IntPtr.Zero) return false;
        uint n = 0;
        if (GetRawInputDeviceInfo(device,0x20000007,null,ref n) == uint.MaxValue || n == 0 || n > 4096) return false;
        var name = new StringBuilder((int)n);
        return GetRawInputDeviceInfo(device,0x20000007,name,ref n) != uint.MaxValue &&
               MatchesKeyboard(name.ToString(),keyboardIds);
    }

    protected override void WndProc(ref Message message)
    {
        if (message.Msg == 0xff)
        {
            uint n=0;
            if (GetRawInputData(message.LParam,0x10000003,IntPtr.Zero,ref n,HeaderSize) != uint.MaxValue &&
                n>=HeaderSize+KeyboardSize && n<=128)
            {
                IntPtr data = Marshal.AllocHGlobal((int)n);
                try
                {
                    if (GetRawInputData(message.LParam,0x10000003,data,ref n,HeaderSize) == n)
                    {
                        var header = (Header)Marshal.PtrToStructure(data,typeof(Header));
                        if (header.Type == 1)
                        {
                            var key = (Keyboard)Marshal.PtrToStructure(IntPtr.Add(data,(int)HeaderSize),typeof(Keyboard));
                            if (key.Key == 0x87)
                            {
                                if ((key.Flags&1)==0)
                                    pressedDevice = MouseBridge.CanRun(gateKey) && IsTarget(header.Device) ? header.Device : IntPtr.Zero;
                                else if (pressedDevice != IntPtr.Zero && pressedDevice == header.Device)
                                {
                                    pressedDevice = IntPtr.Zero;
                                    if (MouseBridge.CanRun(gateKey)) LockWorkStation();
                                }
                            }
                        }
                    }
                }
                finally { Marshal.FreeHGlobal(data); }
            }
        }
        base.WndProc(ref message);
    }

    private sealed class Lifetime : IDisposable
    {
        private readonly Thread thread;
        private TopRow window;
        private bool disposed;
        private readonly object sync = new object();

        public Lifetime(string[] keyboardIds,string gateKey)
        {
            thread = new Thread(() => {
                using (var form = new TopRow(keyboardIds,gateKey))
                {
                    lock(sync)
                    {
                        if (disposed) return;
                        var handle = form.Handle;
                        window = form;
                    }
                    Application.Run();
                    lock(sync) { window = null; }
                }
            });
            thread.IsBackground = true;
            thread.SetApartmentState(ApartmentState.STA);
            thread.Start();
        }

        public void Dispose()
        {
            lock(sync)
            {
                disposed=true;
                if (window != null)
                {
                    try { window.BeginInvoke(new Action(Application.ExitThread)); }
                    catch (InvalidOperationException) { }
                }
            }
            thread.Join(1000);
        }
    }
}
