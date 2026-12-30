using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;
using Microsoft.Win32;

internal sealed class FourFingerSwipe
{
    private readonly int[] initialX;
    private long start;
    private int group, centerX, centerY;
    private bool consumed;
    public bool OwnsGesture { get { return group != 0; } }

    public FourFingerSwipe(int slots) { initialX = new int[slots]; }

    // Negative = swipe left, positive = swipe right.
    public int Update(int count, int mask, int x, int y, int[] slotsX, long now, bool blocked)
    {
        if (count == 0)
        {
            group = 0;
            consumed = false;
            return 0;
        }
        if (blocked || count > 4 || (group != 0 && mask != group)) consumed = true;
        if (count != 4 || consumed) return 0;
        if (group == 0)
        {
            group = mask;
            centerX = x;
            centerY = y;
            start = now;
            Array.Copy(slotsX, initialX, initialX.Length);
            return 0;
        }
        int dx = x - centerX, dy = y - centerY;
        int ax = Math.Abs(dx), ay = Math.Abs(dy);
        if (now - start > 1100 || (ay >= 190 && ay > ax))
        {
            consumed = true;
            return 0;
        }
        if (ax < 220 || ax * 2 < ay * 3) return 0;

        int direction = Math.Sign(dx), together = 0;
        for (int i = 0; i < slotsX.Length; i++)
            if ((group & (1 << i)) != 0 && (slotsX[i] - initialX[i]) * direction >= 105)
                together++;
        if (together < 3) return 0;

        consumed = true;
        return direction;
    }
}

internal sealed class DesktopSwitch
{
    private const string Settings = @"Software\Microsoft\Windows\CurrentVersion\Explorer\VirtualDesktops";
    private static readonly int[] Modifiers = { 0x10, 0x11, 0x12, 0x5b, 0x5c };
    private long lastAction = -620, lastCreate = -1200;

    [StructLayout(LayoutKind.Sequential)]
    private struct Key { public ushort Vk, Scan; public uint Flags, Time; public IntPtr Extra; }
    [StructLayout(LayoutKind.Explicit, Size = 40)]
    private struct Input { [FieldOffset(0)] public uint Type; [FieldOffset(8)] public Key Keyboard; }
    [DllImport("user32.dll")] private static extern short GetAsyncKeyState(int key);
    [DllImport("user32.dll")] private static extern IntPtr GetShellWindow();
    [DllImport("user32.dll")] private static extern uint SendInput(uint count, Input[] input, int size);

    internal static bool TryLastDesktop(byte[] ids, byte[] current, out Guid last, out int count)
    {
        last = Guid.Empty;
        count = 0;
        if (ids == null || current == null || current.Length != 16 ||
            ids.Length < 16 || ids.Length > 4096 || ids.Length % 16 != 0) return false;
        var unique = new HashSet<Guid>();
        var buffer = new byte[16];
        for (int i = 0; i < ids.Length; i += 16)
        {
            Array.Copy(ids, i, buffer, 0, 16);
            last = new Guid(buffer);
            if (last == Guid.Empty || !unique.Add(last)) return false;
        }
        count = unique.Count;
        return last == new Guid(current);
    }

    private static bool ReadLastDesktop(out Guid last, out int count)
    {
        last = Guid.Empty;
        count = 0;
        try
        {
            using (var key = Registry.CurrentUser.OpenSubKey(Settings))
            {
                if (key == null) return false;
                var ids = key.GetValue("VirtualDesktopIDs") as byte[];
                var current = key.GetValue("CurrentVirtualDesktop") as byte[];
                if (ids == null && current == null)
                {
                    using (var desktops = key.OpenSubKey("Desktops"))
                    {
                        if (desktops != null && desktops.SubKeyCount == 1)
                        {
                            string[] entries = desktops.GetSubKeyNames();
                            if (entries.Length == 1 && Guid.TryParse(entries[0], out last) && last != Guid.Empty)
                            {
                                count = 1;
                                return true;
                            }
                        }
                    }
                    return false;
                }
                return TryLastDesktop(ids, current, out last, out count);
            }
        }
        catch (System.IO.IOException) { return false; }
        catch (UnauthorizedAccessException) { return false; }
        catch (System.Security.SecurityException) { return false; }
    }

    public string Switch(int direction, long now, string gateKey)
    {
        IntPtr shell = GetShellWindow();
        if (shell == IntPtr.Zero || now - lastAction < 620) return "skipped";
        bool create = false;
        if (direction < 0)
        {
            Guid first, second;
            int firstCount, secondCount;
            if (ReadLastDesktop(out first, out firstCount))
            {
                Thread.Sleep(35);
                create = ReadLastDesktop(out second, out secondCount) &&
                         first == second && firstCount == secondCount;
            }
        }
        if (create && now - lastCreate < 1200) return "skipped";
        foreach (int modifier in Modifiers)
            if ((GetAsyncKeyState(modifier) & 0x8000) != 0) return "skipped";
        if (GetShellWindow() != shell || !MouseBridge.CanRun(gateKey)) return "skipped";

        ushort action = direction > 0 ? (ushort)0x25 : create ? (ushort)0x44 : (ushort)0x27;
        ushort[] keys = { 0x5b, 0xa2, action, action, 0xa2, 0x5b };
        var input = new Input[keys.Length];
        for (int i = 0; i < keys.Length; i++)
        {
            input[i].Type = 1;
            input[i].Keyboard.Vk = keys[i];
            input[i].Keyboard.Flags = (keys[i] == 0x5b || keys[i] == 0x25 || keys[i] == 0x27 ? 1u : 0u)
                                      | (i >= 3 ? 2u : 0u);
        }
        int size = Marshal.SizeOf(typeof(Input));
        uint sent = SendInput((uint)input.Length, input, size);
        if (sent != input.Length)
        {
            if (sent > 0) SendInput(3, new[] { input[3], input[4], input[5] }, size);
            return "injection failed";
        }
        lastAction = now;
        if (create) lastCreate = now;
        return create ? "create" : direction < 0 ? "next" : "previous";
    }
}
