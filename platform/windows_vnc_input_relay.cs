using System;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.IO;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

// Windows owns the physical keyboard and pointer while MobaXterm displays an
// RFB desktop.  This helper reads that real state, confines the Windows cursor,
// and sends only a small fixed input frame to the user's Orange Pi game.
public sealed class BoundaryVncInputRelay : NativeWindow, IDisposable {
    [StructLayout(LayoutKind.Sequential)] struct Device { public ushort Page, Usage; public uint Flags; public IntPtr Window; }
    [StructLayout(LayoutKind.Sequential)] struct Header { public uint Type, Size; public IntPtr Device; public UIntPtr Param; }
    [StructLayout(LayoutKind.Explicit, Size = 24)] struct Mouse {
        [FieldOffset(0)] public ushort Flags;
        [FieldOffset(4)] public ushort ButtonFlags;
        [FieldOffset(12)] public int X;
        [FieldOffset(16)] public int Y;
    }
    [StructLayout(LayoutKind.Sequential)] struct Rect {
        public int Left, Top, Right, Bottom;
        public bool Same(Rect o) { return Left == o.Left && Top == o.Top && Right == o.Right && Bottom == o.Bottom; }
    }
    [StructLayout(LayoutKind.Sequential)] struct Point { public int X, Y; }
    [DllImport("user32.dll", SetLastError = true)] static extern bool RegisterRawInputDevices(Device[] d, uint n, uint size);
    [DllImport("user32.dll")] static extern uint GetRawInputData(IntPtr h, uint command, IntPtr data, ref uint size, uint header);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out Rect r);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr h, ref Point p);
    [DllImport("user32.dll")] static extern bool ClipCursor(ref Rect r);
    [DllImport("user32.dll")] static extern bool GetClipCursor(out Rect r);
    [DllImport("user32.dll")] static extern short GetAsyncKeyState(int key);
    [DllImport("user32.dll")] static extern int ShowCursor(bool show);
    [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr value);

    readonly TcpClient client = new TcpClient();
    readonly System.Windows.Forms.Timer timer = new System.Windows.Forms.Timer();
    readonly IntPtr buffer = Marshal.AllocHGlobal(4096);
    readonly uint headerSize = (uint)Marshal.SizeOf(typeof(Header));
    readonly string titleNeedle;
    StreamWriter writer;
    StreamReader reader;
    readonly ConcurrentQueue<string> incoming = new ConcurrentQueue<string>();
    IntPtr viewer;
    Rect previousClip, ourClip;
    bool locked, registered, ownsClip, leftDown, rightDown, disposed;
    bool f8WasDown, releaseWasDown;
    int hideCalls;
    long dx, dy;
    ulong sequence;

    BoundaryVncInputRelay(string host, int port, string title) {
        titleNeedle = title ?? "";
        CreateHandle(new CreateParams { Caption = "Boundary FPS VNC input relay", Parent = new IntPtr(-3) });
        client.NoDelay = true;
        client.Connect(host, port);
        writer = new StreamWriter(client.GetStream(), new UTF8Encoding(false));
        writer.NewLine = "\n";
        writer.AutoFlush = true;
        reader = new StreamReader(client.GetStream(), new UTF8Encoding(false));
        var receive = new Thread(delegate() {
            try {
                string line;
                while ((line = reader.ReadLine()) != null) incoming.Enqueue(line.Trim());
            } catch (IOException) { }
            finally { incoming.Enqueue("DISCONNECTED"); }
        });
        receive.IsBackground = true;
        receive.Start();
        Send("HELLO BOUNDARY_INPUT 1");
        timer.Interval = 8;
        timer.Tick += delegate { Tick(); };
    }
    void Send(string line) {
        try { writer.WriteLine(line); }
        catch (IOException) { Unlock(false); Application.ExitThread(); }
    }
    bool Register(bool enable) {
        var d = new Device[] { new Device { Page = 1, Usage = 2, Flags = enable ? 0x100u : 1u,
                                            Window = enable ? Handle : IntPtr.Zero } };
        bool ok = RegisterRawInputDevices(d, 1, (uint)Marshal.SizeOf(typeof(Device)));
        if (ok) registered = enable;
        return ok;
    }
    bool TitleMatches(IntPtr window) {
        var title = new StringBuilder(2048);
        GetWindowText(window, title, title.Capacity);
        return titleNeedle.Length == 0 || title.ToString().IndexOf(titleNeedle, StringComparison.OrdinalIgnoreCase) >= 0;
    }
    void Lock() {
        Unlock(false);
        var window = GetForegroundWindow();
        Rect clientRect;
        var origin = new Point();
        if (window == IntPtr.Zero || !TitleMatches(window) || !GetClientRect(window, out clientRect) ||
            !ClientToScreen(window, ref origin) || clientRect.Right - clientRect.Left < 400 ||
            clientRect.Bottom - clientRect.Top < 300 || !GetClipCursor(out previousClip)) {
            Console.WriteLine("无法捕获：请先点击 MobaXterm 的 VNC 画面，再按 F8。");
            return;
        }
        int x = origin.X + (clientRect.Right - clientRect.Left) / 2;
        int y = origin.Y + (clientRect.Bottom - clientRect.Top) / 2;
        ourClip = new Rect { Left = x, Top = y, Right = x + 1, Bottom = y + 1 };
        if (!Register(true) || !ClipCursor(ref ourClip)) {
            if (registered) Register(false);
            Console.WriteLine("Windows Raw Input 或 ClipCursor 失败。");
            return;
        }
        viewer = window;
        ownsClip = true;
        hideCalls = 0;
        while (hideCalls < 8) { ++hideCalls; if (ShowCursor(false) < 0) break; }
        dx = dy = 0;
        sequence = 0;
        leftDown = rightDown = false;
        locked = true;
        Send("CAPTURE");
        Console.WriteLine("已捕获：WASD 可同时按下；Alt、Esc 或 F10 释放。");
    }
    void Unlock(bool notify) {
        bool was = locked;
        locked = false;
        dx = dy = 0;
        if (ownsClip) {
            Rect current;
            if (GetClipCursor(out current) && current.Same(ourClip)) ClipCursor(ref previousClip);
            ownsClip = false;
        }
        while (hideCalls > 0) { ShowCursor(true); --hideCalls; }
        if (registered) Register(false);
        leftDown = rightDown = false;
        if (was && notify) { Send("RELEASE"); Console.WriteLine("已释放鼠标。"); }
    }
    static bool Down(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }
    int KeyMask() {
        int m = 0;
        if (Down('W') || Down(0x26)) m |= 1;
        if (Down('S') || Down(0x28)) m |= 2;
        if (Down('A') || Down(0x25)) m |= 4;
        if (Down('D') || Down(0x27)) m |= 8;
        if (Down('Q')) m |= 16;
        if (Down('E')) m |= 32;
        if (Down(0x20)) m |= 64;
        return m;
    }
    protected override void WndProc(ref Message message) {
        if (message.Msg == 0xff && locked) {
            uint size = 4096;
            uint read = GetRawInputData(message.LParam, 0x10000003, buffer, ref size, headerSize);
            if (read != UInt32.MaxValue && read >= headerSize + 24) {
                var header = (Header)Marshal.PtrToStructure(buffer, typeof(Header));
                if (header.Type == 0) {
                    var mouse = (Mouse)Marshal.PtrToStructure(IntPtr.Add(buffer, (int)headerSize), typeof(Mouse));
                    if ((mouse.Flags & 1) == 0 && Math.Abs((long)mouse.X) < 1000000 && Math.Abs((long)mouse.Y) < 1000000) {
                        dx += mouse.X; dy += mouse.Y;
                    }
                    if ((mouse.ButtonFlags & 1) != 0) leftDown = true;
                    if ((mouse.ButtonFlags & 2) != 0) leftDown = false;
                    if ((mouse.ButtonFlags & 4) != 0) rightDown = true;
                    if ((mouse.ButtonFlags & 8) != 0) rightDown = false;
                }
            }
        }
        base.WndProc(ref message);
    }
    void Tick() {
        string command;
        while (incoming.TryDequeue(out command)) {
            if (command == "RELEASE") Unlock(false);
            else if (command == "DISCONNECTED") { Unlock(false); Application.ExitThread(); return; }
        }
        bool f8 = Down(0x77);
        bool release = Down(0x12) || Down(0x1b) || Down(0x79);
        if (!locked && f8 && !f8WasDown) Lock();
        if (locked && release && !releaseWasDown) Unlock(true);
        f8WasDown = f8;
        releaseWasDown = release;
        if (!locked) return;
        if (GetForegroundWindow() != viewer) { Unlock(true); return; }
        long x = Math.Max(-32768, Math.Min(32767, dx));
        long y = Math.Max(-32768, Math.Min(32767, dy));
        dx -= x; dy -= y;
        int buttons = (leftDown ? 1 : 0) | (rightDown ? 2 : 0);
        Send("STATE " + (++sequence) + " " + KeyMask() + " " + x + " " + y + " " + buttons);
    }
    public void Dispose() {
        if (disposed) return;
        disposed = true;
        Unlock(true);
        timer.Stop(); timer.Dispose();
        if (writer != null) writer.Dispose();
        if (reader != null) reader.Dispose();
        client.Close();
        DestroyHandle();
        Marshal.FreeHGlobal(buffer);
    }
    public static void Run(string host, int port, string title) {
        SetThreadDpiAwarenessContext(new IntPtr(-4));
        Console.OutputEncoding = new UTF8Encoding(false);
        using (var relay = new BoundaryVncInputRelay(host, port, title)) {
            Console.WriteLine("已连接 " + host + ":" + port + "。切回 MobaXterm VNC 后按 F8 捕获。");
            relay.timer.Start();
            Application.Run();
        }
    }
}
