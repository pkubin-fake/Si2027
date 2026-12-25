// WSLg adapter for this game's own window. No driver, hook, network socket or service.
// Only relative mouse packets are forwarded, and only during an acknowledged capture.
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;

public sealed class FpsRawMouseBridge : NativeWindow, IDisposable {
    [StructLayout(LayoutKind.Sequential)] struct Device {
        public ushort Page, Usage;
        public uint Flags;
        public IntPtr Window;
    }
    [StructLayout(LayoutKind.Sequential)] struct Header {
        public uint Type, Size;
        public IntPtr Device;
        public UIntPtr Param;
    }
    [StructLayout(LayoutKind.Explicit, Size = 24)] struct Mouse {
        [FieldOffset(0)] public ushort Flags;
        [FieldOffset(4)] public ushort ButtonFlags;
        [FieldOffset(6)] public ushort ButtonData;
        [FieldOffset(12)] public int X;
        [FieldOffset(16)] public int Y;
    }
    [StructLayout(LayoutKind.Sequential)] struct Rect {
        public int Left, Top, Right, Bottom;
        public bool Same(Rect other) {
            return Left == other.Left && Top == other.Top && Right == other.Right && Bottom == other.Bottom;
        }
    }
    [StructLayout(LayoutKind.Sequential)] struct Point { public int X, Y; }
    [DllImport("user32.dll", SetLastError = true)] static extern bool RegisterRawInputDevices(Device[] devices, uint count, uint size);
    [DllImport("user32.dll")] static extern uint GetRawInputData(IntPtr raw, uint command, IntPtr data, ref uint size, uint headerSize);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowText(IntPtr window, StringBuilder title, int count);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr window, ref Point point);
    [DllImport("user32.dll")] static extern bool ClipCursor(ref Rect rect);
    [DllImport("user32.dll")] static extern bool GetClipCursor(out Rect rect);
    [DllImport("user32.dll")] static extern short GetAsyncKeyState(int key);
    [DllImport("user32.dll")] static extern int ShowCursor(bool show);
    [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr value);

    readonly string token;
    readonly ConcurrentQueue<string> commands = new ConcurrentQueue<string>();
    readonly System.Windows.Forms.Timer timer = new System.Windows.Forms.Timer();
    readonly Stopwatch clock = Stopwatch.StartNew();
    readonly IntPtr buffer = Marshal.AllocHGlobal(4096);
    readonly uint headerSize = (uint)Marshal.SizeOf(typeof(Header));
    IntPtr gameWindow;
    Rect previousClip, ourClip;
    bool locked, registered, ownsClip, disposed;
    int hideCalls;
    ulong generation;
    long lastPing, dx, dy;

    FpsRawMouseBridge(string windowToken) {
        token = windowToken;
        CreateHandle(new CreateParams { Caption = "BoundaryFPS raw mouse IPC", Parent = new IntPtr(-3) });
        timer.Interval = 8;
        timer.Tick += delegate { Tick(); };
    }
    static void Emit(string line) {
        try { Console.Out.WriteLine(line); Console.Out.Flush(); }
        catch (System.IO.IOException) { Application.ExitThread(); }
    }
    bool Register(bool enable) {
        var devices = new Device[] { new Device {
            Page = 1, Usage = 2, Flags = enable ? 0x100u : 1u,
            Window = enable ? Handle : IntPtr.Zero
        }};
        bool ok = RegisterRawInputDevices(devices, 1, (uint)Marshal.SizeOf(typeof(Device)));
        if (ok) registered = enable;
        return ok;
    }
    void Lock(ulong id) {
        Unlock(false);
        generation = id;
        var window = GetForegroundWindow();
        var title = new StringBuilder(2048);
        GetWindowText(window, title, title.Capacity);
        if (token.Length < 12 || title.ToString().IndexOf(token, StringComparison.Ordinal) < 0) {
            Emit("ERROR " + id + " Game_window_not_foreground_click_the_game_and_retry");
            return;
        }
        Rect client;
        var origin = new Point();
        if (!GetClientRect(window, out client) || !ClientToScreen(window, ref origin) ||
            client.Right - client.Left < 100 || client.Bottom - client.Top < 100 || !GetClipCursor(out previousClip)) {
            Emit("ERROR " + id + " Cannot_read_game_window_bounds");
            return;
        }
        gameWindow = window;
        int x = origin.X + (client.Right - client.Left) / 2;
        int y = origin.Y + (client.Bottom - client.Top) / 2;
        ourClip = new Rect { Left = x, Top = y, Right = x + 1, Bottom = y + 1 };
        if (!Register(true)) {
            Emit("ERROR " + id + " RegisterRawInputDevices_failed");
            return;
        }
        if (!ClipCursor(ref ourClip)) {
            Register(false);
            Emit("ERROR " + id + " ClipCursor_failed");
            return;
        }
        ownsClip = true;
        // Balanced on every exit path; never change system cursor files/settings.
        hideCalls = 0;
        while (hideCalls < 8) {
            ++hideCalls;
            if (ShowCursor(false) < 0) break;
        }
        dx = dy = 0;
        lastPing = clock.ElapsedMilliseconds;
        locked = true;
        Emit("LOCKED " + id);
    }
    void Unlock(bool notify) {
        bool was = locked;
        locked = false;
        dx = dy = 0;
        if (ownsClip) {
            Rect current;
            // Do not undo a newer clip installed by another application.
            if (GetClipCursor(out current) && current.Same(ourClip)) ClipCursor(ref previousClip);
            ownsClip = false;
        }
        while (hideCalls > 0) { ShowCursor(true); --hideCalls; }
        if (registered) Register(false);
        if (was && notify) Emit("RELEASED " + generation);
    }
    static bool Relative(Mouse mouse) {
        // Absolute packets use 0..65535 display coordinates, never relative counts.
        return (mouse.Flags & 1) == 0 && Math.Abs((long)mouse.X) < 1000000 && Math.Abs((long)mouse.Y) < 1000000;
    }
    void FlushMotion() {
        if (locked && (dx != 0 || dy != 0)) {
            Emit("MOVE " + generation + " " + dx + " " + dy);
            dx = dy = 0;
        }
    }
    static string[] ButtonLines(ushort flags, ulong capture) {
        var lines = new List<string>();
        if ((flags & 1) != 0) lines.Add("BUTTON " + capture + " 1");
        if ((flags & 2) != 0) lines.Add("BUTTON " + capture + " 0");
        if ((flags & 4) != 0) lines.Add("RIGHT " + capture + " 1");
        if ((flags & 8) != 0) lines.Add("RIGHT " + capture + " 0");
        return lines.ToArray();
    }
    protected override void WndProc(ref Message message) {
        if (message.Msg == 0xff && locked) {
            if (GetForegroundWindow() != gameWindow) {
                Unlock(true);
            } else {
                uint size = 4096;
                uint read = GetRawInputData(message.LParam, 0x10000003, buffer, ref size, headerSize);
                if (read != UInt32.MaxValue && read >= headerSize + 24) {
                    var header = (Header)Marshal.PtrToStructure(buffer, typeof(Header));
                    if (header.Type == 0) {
                        var mouse = (Mouse)Marshal.PtrToStructure(IntPtr.Add(buffer, (int)headerSize), typeof(Mouse));
                        if (Relative(mouse)) { dx += mouse.X; dy += mouse.Y; }
                        if (mouse.ButtonFlags != 0) FlushMotion();
                        foreach (string line in ButtonLines(mouse.ButtonFlags, generation)) Emit(line);
                    }
                }
            }
        }
        base.WndProc(ref message);
    }
    void Tick() {
        string command;
        for (int i = 0; i < 128 && commands.TryDequeue(out command); ++i) {
            string[] parts = command.Split(' ');
            ulong id;
            if (parts.Length == 2 && UInt64.TryParse(parts[1], out id)) {
                if (parts[0] == "CAPTURE") Lock(id);
                else if (parts[0] == "RELEASE" && id == generation) Unlock(true);
            } else if (command == "PING") lastPing = clock.ElapsedMilliseconds;
            else if (command == "QUIT") { Unlock(false); Application.ExitThread(); return; }
        }
        if (!locked) return;
        if (GetForegroundWindow() != gameWindow || clock.ElapsedMilliseconds - lastPing > 2000) {
            Unlock(true);
            return;
        }
        // Only query these two keys while THIS game owns the capture. No keyboard hook/log.
        if ((GetAsyncKeyState(0x12) & 0x8000) != 0) {
            FlushMotion();
            Emit("ALT " + generation);
            Unlock(false);
            return;
        }
        if ((GetAsyncKeyState(0x1b) & 0x8000) != 0) { Unlock(true); return; }
        FlushMotion();
    }
    public void Dispose() {
        if (disposed) return;
        disposed = true;
        Unlock(false);
        timer.Stop();
        timer.Dispose();
        DestroyHandle();
        Marshal.FreeHGlobal(buffer);
    }
    public static void Run(string windowToken) {
        if (windowToken == null || windowToken.Length < 12) throw new ArgumentException("Window token required");
        Console.OutputEncoding = new UTF8Encoding(false);
        SetThreadDpiAwarenessContext(new IntPtr(-4));
        using (var bridge = new FpsRawMouseBridge(windowToken)) {
            var reader = new Thread(delegate() {
                try {
                    string line;
                    while ((line = Console.ReadLine()) != null) {
                        if (line.Length > 100 || bridge.commands.Count > 1024) break;
                        bridge.commands.Enqueue(line.Trim());
                    }
                } catch (System.IO.IOException) {
                    // Parent process/pipe disappeared. Normal cleanup must still run.
                } finally { bridge.commands.Enqueue("QUIT"); }
            });
            reader.IsBackground = true;
            reader.Start();
            bridge.timer.Start();
            Emit("READY 1");
            Application.Run();
        }
    }
    public static void SelfTest() {
        int expectedHeader = IntPtr.Size == 8 ? 24 : 16;
        if (Marshal.SizeOf(typeof(Header)) != expectedHeader || Marshal.SizeOf(typeof(Mouse)) != 24 ||
            Marshal.OffsetOf(typeof(Mouse), "X").ToInt32() != 12) throw new Exception("RAWINPUT layout");
        if (!Relative(new Mouse { X = 5000, Y = -10 }) || Relative(new Mouse { Flags = 1, X = 32767, Y = 65535 }))
            throw new Exception("absolute pointer must never become a delta");
        var buttons = ButtonLines(15, 7);
        if (buttons.Length != 4 || buttons[0] != "BUTTON 7 1" || buttons[1] != "BUTTON 7 0" ||
            buttons[2] != "RIGHT 7 1" || buttons[3] != "RIGHT 7 0") throw new Exception("mouse button flags");
        using (var bridge = new FpsRawMouseBridge("fps-selftest-not-a-game-window")) {
            if (!bridge.Register(true) || !bridge.Register(false)) throw new Exception("raw input registration");
        }
        Emit("Windows Raw Input self-test PASS (layout, relative/absolute filter, left/right buttons, registration; no cursor capture)");
    }
}
