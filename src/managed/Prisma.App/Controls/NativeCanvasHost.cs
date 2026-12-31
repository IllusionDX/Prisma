using System.Collections.Concurrent;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Platform;
using Prisma.Engine;
using Prisma.Engine.Interop;

namespace Prisma.App.Controls;

/// <summary>
/// NativeOS child-window host (HWND on Windows) backed by Prisma's C++ ICanvasViewport
/// swapchain (Vulkan 1.1 MAILBOX/FIFO, decoupled from Avalonia's Skia/UI compositor).
///
/// Routes Win32 pointer messages straight from the child HWND's WndProc so strokes and camera
/// transforms present synchronously at full display refresh rate (144/240 Hz) with zero
/// Dispatcher.UIThread.Post roundtrips!
/// </summary>
public sealed unsafe partial class NativeCanvasHost : NativeControlHost
{
    private const uint WS_CHILD = 0x40000000;
    private const uint WS_VISIBLE = 0x10000000;
    private const uint WS_CLIPSIBLINGS = 0x04000000;
    private const uint WS_CLIPCHILDREN = 0x02000000;
    private const uint WS_EX_ACCEPTFILES = 0x00000010;
    private const uint CS_OWNDC = 0x0020;
    private const uint CS_DBLCLKS = 0x0008;

    private const uint WM_SIZE = 0x0005;
    private const uint WM_PAINT = 0x000F;
    private const uint WM_ERASEBKGND = 0x0014;
    private const uint WM_SETCURSOR = 0x0020;
    private const uint WM_MOUSEMOVE = 0x0200;
    private const uint WM_LBUTTONDOWN = 0x0201;
    private const uint WM_LBUTTONUP = 0x0202;
    private const uint WM_MBUTTONDOWN = 0x0207;
    private const uint WM_MBUTTONUP = 0x0208;
    private const uint WM_MOUSEWHEEL = 0x020A;
    private const uint WM_CAPTURECHANGED = 0x0215;
    private const uint WM_DROPFILES = 0x0233;
    private const uint WM_MOUSELEAVE = 0x02A3;
    private const uint TME_LEAVE = 0x00000002;

    private static readonly nint IDC_ARROW = 32512;
    private static readonly nint IDC_CROSS = 32515;
    private static readonly nint IDC_HAND = 32649;

    private static readonly ConcurrentDictionary<nint, NativeCanvasHost> Hosts = new();
    private static bool s_classRegistered;
    private static readonly object s_classLock = new();
    private const string WndClassName = "PrismaNativeCanvasViewport";

    [StructLayout(LayoutKind.Sequential)]
    private struct WNDCLASSEXW
    {
        public uint cbSize;
        public uint style;
        public delegate* unmanaged[Stdcall]<nint, uint, nuint, nint, nint> lpfnWndProc;
        public int cbClsExtra;
        public int cbWndExtra;
        public nint hInstance;
        public nint hIcon;
        public nint hCursor;
        public nint hbrBackground;
        public ushort* lpszMenuName;
        public ushort* lpszClassName;
        public nint hIconSm;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct PAINTSTRUCT
    {
        public nint hdc;
        public int fErase;
        public int rcLeft, rcTop, rcRight, rcBottom;
        public int fRestore;
        public int fIncUpdate;
        public fixed byte rgbReserved[32];
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct TRACKMOUSEEVENT
    {
        public uint cbSize;
        public uint dwFlags;
        public nint hwndTrack;
        public uint dwHoverTime;
    }

    [LibraryImport("kernel32.dll", StringMarshalling = StringMarshalling.Utf16)]
    private static partial nint GetModuleHandleW(string? lpModuleName);

    [LibraryImport("user32.dll")]
    private static partial ushort RegisterClassExW(WNDCLASSEXW* lpwcx);

    [LibraryImport("user32.dll", StringMarshalling = StringMarshalling.Utf16)]
    private static partial nint CreateWindowExW(
        uint dwExStyle, string lpClassName, string lpWindowName, uint dwStyle,
        int x, int y, int nWidth, int nHeight,
        nint hWndParent, nint hMenu, nint hInstance, nint lpParam);

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool DestroyWindow(nint hWnd);

    [LibraryImport("user32.dll")]
    private static partial nint DefWindowProcW(nint hWnd, uint msg, nuint wParam, nint lParam);

    [LibraryImport("user32.dll")]
    private static partial nint BeginPaint(nint hWnd, PAINTSTRUCT* lpPaint);

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool EndPaint(nint hWnd, PAINTSTRUCT* lpPaint);

    [LibraryImport("user32.dll")]
    private static partial nint SetCapture(nint hWnd);

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool ReleaseCapture();

    [LibraryImport("user32.dll")]
    private static partial nint LoadCursorW(nint hInstance, nint lpCursorName);

    [LibraryImport("user32.dll")]
    private static partial nint SetCursor(nint hCursor);

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool GetCursorPos(int* lpPoint);

    [LibraryImport("user32.dll")]
    private static partial nint WindowFromPoint(long point);

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool TrackMouseEvent(TRACKMOUSEEVENT* lpEventTrack);

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool ScreenToClient(nint hWnd, int* lpPoint);

    [LibraryImport("user32.dll")]
    private static partial nint SetFocus(nint hWnd);

    [LibraryImport("user32.dll")]
    private static partial nint GetAncestor(nint hWnd, uint gaFlags);

    [LibraryImport("shell32.dll")]
    private static partial void DragAcceptFiles(nint hWnd, [MarshalAs(UnmanagedType.Bool)] bool fAccept);

    [LibraryImport("shell32.dll")]
    private static partial uint DragQueryFileW(nint hDrop, uint iFile, char* lpszFile, uint cch);

    [LibraryImport("shell32.dll")]
    private static partial void DragFinish(nint hDrop);

    private nint _hwnd;
    private NativeViewport? _viewport;
    private PrismaEngine? _engine;
    private bool _trackingLeave;
    private bool _captured;
    private int _physW;
    private int _physH;

    public nint NativeHandle => _hwnd;
    public bool IsViewportActive => _viewport is { IsValid: true };
    public string BackendName => _viewport?.BackendName ?? "Fallback";

    public event Action? ViewportReady;
    public event Action<double, double, bool, bool>? NativeMouseDown;   // dipX, dipY, isLeft, isMiddle
    public event Action<double, double, bool>? NativeMouseMove;         // dipX, dipY, isLeftPressed
    public event Action<double, double, bool, bool>? NativeMouseUp;     // dipX, dipY, isLeft, isMiddle
    public event Action<double, double, int>? NativeMouseWheel;         // dipX, dipY, wheelDelta
    public event Action? NativeMouseLeave;
    public event Action? NativeCaptureLost;
    public event Action<IReadOnlyList<string>>? NativeFilesDropped;
    public event Func<bool>? QueryHideSystemCursor;
    public event Func<bool>? QueryHandCursor;
    public event Func<bool>? QueryCrossCursor;
    public event Action? RenderRequested;

    /// <summary>
    /// Immediately updates the Win32 system cursor when keyboard modifiers (Space, Ctrl) or
    /// the active tool change while the pointer is stationary over the canvas HWND.
    /// </summary>
    public void RefreshCursorNow()
    {
        if (_hwnd == 0 || !OperatingSystem.IsWindows()) return;
        if (!_captured)
        {
            int* pt = stackalloc int[2];
            if (!GetCursorPos(pt)) return;
            long packed = ((long)pt[1] << 32) | (uint)pt[0];
            if (WindowFromPoint(packed) != _hwnd) return;
        }
        ApplyCursorNow();
    }

    private void ApplyCursorNow()
    {
        if (QueryHideSystemCursor?.Invoke() == true)
        {
            SetCursor(0);
            return;
        }
        if (QueryHandCursor?.Invoke() == true)
        {
            SetCursor(LoadCursorW(0, IDC_HAND));
            return;
        }
        if (QueryCrossCursor?.Invoke() == true)
        {
            SetCursor(LoadCursorW(0, IDC_CROSS));
            return;
        }
        SetCursor(LoadCursorW(0, IDC_ARROW));
    }

    public ViewportBackendKind PreferredBackend { get; set; } = ViewportBackendKind.Auto;
    public ViewportBackendKind ActiveBackendKind => _viewport?.BackendKind ?? ViewportBackendKind.Auto;

    public void BindEngine(PrismaEngine engine)
    {
        if (ReferenceEquals(_engine, engine) && _viewport is { IsValid: true })
            return;
        _engine = engine;
        _viewport?.Dispose();
        _viewport = null;
        TryCreateViewport();
    }

    public void SwitchBackend(ViewportBackendKind backend)
    {
        if (PreferredBackend == backend && _viewport is { IsValid: true })
            return;
        PreferredBackend = backend;
        _viewport?.Dispose();
        _viewport = null;
        TryCreateViewport();
    }

    public void InvalidateCanvas() => _viewport?.Invalidate();

    public bool Present(in NativeViewportCamera camera, in NativeViewportCursor cursor)
    {
        if (_viewport is not { IsValid: true })
            return false;
        return _viewport.Present(camera, cursor);
    }

    public void ShutdownViewport()
    {
        _viewport?.Dispose();
        _viewport = null;
    }

    public bool TryScreenToLocalDip(double screenX, double screenY, out Point localDip)
    {
        localDip = default;
        if (_hwnd == 0 || !OperatingSystem.IsWindows()) return false;
        int ix = (int)Math.Floor(screenX);
        int iy = (int)Math.Floor(screenY);
        int* pt = stackalloc int[2];
        pt[0] = ix;
        pt[1] = iy;
        if (!ScreenToClient(_hwnd, pt)) return false;

        double scale = GetRenderScale();
        localDip = new Point((pt[0] + (screenX - ix)) / scale, (pt[1] + (screenY - iy)) / scale);
        return true;
    }

    private double GetRenderScale()
    {
        var tl = TopLevel.GetTopLevel(this);
        return tl is { RenderScaling: > 0 } ? tl.RenderScaling : 1.0;
    }

    protected override IPlatformHandle CreateNativeControlCore(IPlatformHandle parent)
    {
        if (!OperatingSystem.IsWindows())
            return base.CreateNativeControlCore(parent);

        EnsureWindowClassRegistered();

        double scale = GetRenderScale();
        _physW = Math.Max(1, (int)Math.Round(Bounds.Width * scale));
        _physH = Math.Max(1, (int)Math.Round(Bounds.Height * scale));

        nint hInst = GetModuleHandleW(null);
        _hwnd = CreateWindowExW(
            WS_EX_ACCEPTFILES,
            WndClassName,
            string.Empty,
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
            0, 0, _physW, _physH,
            parent.Handle,
            0,
            hInst,
            0);

        if (_hwnd != 0)
        {
            DragAcceptFiles(_hwnd, true);
            Hosts[_hwnd] = this;
            TryCreateViewport();
        }

        return new PlatformHandle(_hwnd, "HWND");
    }

    protected override void DestroyNativeControlCore(IPlatformHandle control)
    {
        if (_hwnd != 0)
        {
            Hosts.TryRemove(_hwnd, out _);
            _viewport?.Dispose();
            _viewport = null;
            DestroyWindow(_hwnd);
            _hwnd = 0;
        }
        else
        {
            base.DestroyNativeControlCore(control);
        }
    }

    private void TryCreateViewport()
    {
        if (_hwnd == 0 || _engine is null || _engine.IsDisposed || _viewport is { IsValid: true })
            return;

        ViewportBackendKind requested = PreferredBackend;
        if (requested == ViewportBackendKind.Auto)
        {
            string? env = Environment.GetEnvironmentVariable("PRISMA_VIEWPORT");
            if (string.Equals(env, "d3d11", StringComparison.OrdinalIgnoreCase))
                requested = ViewportBackendKind.D3D11;
            else if (string.Equals(env, "vulkan", StringComparison.OrdinalIgnoreCase))
                requested = ViewportBackendKind.Vulkan;
            else if (string.Equals(env, "opengl3", StringComparison.OrdinalIgnoreCase) ||
                     string.Equals(env, "opengl", StringComparison.OrdinalIgnoreCase) ||
                     string.Equals(env, "gl", StringComparison.OrdinalIgnoreCase))
                requested = ViewportBackendKind.OpenGL3;
        }

        _viewport = _engine.CreateNativeViewport(_hwnd, 0, _physW, _physH, requested);
        if (_viewport is not { IsValid: true } && requested != ViewportBackendKind.Auto)
        {
            _viewport = _engine.CreateNativeViewport(_hwnd, 0, _physW, _physH, ViewportBackendKind.Auto);
        }

        if (_viewport is { IsValid: true })
        {
            ViewportReady?.Invoke();
            RenderRequested?.Invoke();
        }
    }

    private static void EnsureWindowClassRegistered()
    {
        if (s_classRegistered) return;
        lock (s_classLock)
        {
            if (s_classRegistered) return;
            fixed (char* cls = WndClassName)
            {
                WNDCLASSEXW wc = default;
                wc.cbSize = (uint)sizeof(WNDCLASSEXW);
                wc.style = CS_OWNDC | CS_DBLCLKS;
                wc.lpfnWndProc = &StaticWndProc;
                wc.hInstance = GetModuleHandleW(null);
                wc.hCursor = LoadCursorW(0, IDC_ARROW);
                wc.hbrBackground = 0;
                wc.lpszClassName = (ushort*)cls;
                RegisterClassExW(&wc);
            }
            s_classRegistered = true;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvStdcall)])]
    private static nint StaticWndProc(nint hWnd, uint msg, nuint wParam, nint lParam)
    {
        if (Hosts.TryGetValue(hWnd, out var host))
        {
            return host.HandleWndProc(hWnd, msg, wParam, lParam);
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    private nint HandleWndProc(nint hWnd, uint msg, nuint wParam, nint lParam)
    {
        switch (msg)
        {
            case WM_ERASEBKGND:
                return 1;

            case WM_SIZE:
            {
                int w = (int)(lParam.ToInt64() & 0xFFFF);
                int h = (int)((lParam.ToInt64() >> 16) & 0xFFFF);
                _physW = Math.Max(0, w);
                _physH = Math.Max(0, h);
                _viewport?.Resize(_physW, _physH);
                RenderRequested?.Invoke();
                return 0;
            }

            case WM_PAINT:
            {
                PAINTSTRUCT ps;
                BeginPaint(hWnd, &ps);
                EndPaint(hWnd, &ps);
                RenderRequested?.Invoke();
                return 0;
            }

            case WM_SETCURSOR:
            {
                if ((lParam.ToInt64() & 0xFFFF) == 1 /* HTCLIENT */)
                {
                    ApplyCursorNow();
                    return 1;
                }
                break;
            }

            case WM_DROPFILES:
            {
                nint hDrop = (nint)wParam;
                uint count = DragQueryFileW(hDrop, 0xFFFFFFFF, null, 0);
                var paths = new List<string>((int)count);
                for (uint i = 0; i < count; i++)
                {
                    uint len = DragQueryFileW(hDrop, i, null, 0);
                    if (len == 0) continue;
                    char[] buf = new char[len + 1];
                    fixed (char* pBuf = buf)
                    {
                        uint written = DragQueryFileW(hDrop, i, pBuf, (uint)buf.Length);
                        if (written > 0)
                            paths.Add(new string(pBuf, 0, (int)written));
                    }
                }
                DragFinish(hDrop);
                if (paths.Count > 0)
                    NativeFilesDropped?.Invoke(paths);
                return 0;
            }

            case WM_LBUTTONDOWN:
            case WM_MBUTTONDOWN:
            {
                // Keep keyboard focus on the top-level Avalonia window so Space/Ctrl/shortcuts stay active!
                nint root = GetAncestor(hWnd, 2 /* GA_ROOT */);
                if (root != 0) SetFocus(root);
                _captured = true;
                SetCapture(hWnd);
                var (x, y) = ExtractDipPoint(lParam);
                NativeMouseDown?.Invoke(x, y, msg == WM_LBUTTONDOWN, msg == WM_MBUTTONDOWN);
                return 0;
            }

            case WM_MOUSEMOVE:
            {
                if (!_trackingLeave)
                {
                    TRACKMOUSEEVENT tme = new()
                    {
                        cbSize = (uint)sizeof(TRACKMOUSEEVENT),
                        dwFlags = TME_LEAVE,
                        hwndTrack = hWnd
                    };
                    TrackMouseEvent(&tme);
                    _trackingLeave = true;
                }
                var (x, y) = ExtractDipPoint(lParam);
                bool leftDown = (wParam.ToUInt64() & 0x0001 /* MK_LBUTTON */) != 0;
                NativeMouseMove?.Invoke(x, y, leftDown);
                return 0;
            }

            case WM_LBUTTONUP:
            case WM_MBUTTONUP:
            {
                _captured = false;
                ReleaseCapture();
                var (x, y) = ExtractDipPoint(lParam);
                NativeMouseUp?.Invoke(x, y, msg == WM_LBUTTONUP, msg == WM_MBUTTONUP);
                return 0;
            }

            case WM_CAPTURECHANGED:
            {
                if (_captured && lParam != hWnd)
                {
                    _captured = false;
                    NativeCaptureLost?.Invoke();
                }
                return 0;
            }

            case WM_MOUSEWHEEL:
            {
                int delta = (short)((wParam.ToUInt64() >> 16) & 0xFFFF);
                int sx = (short)(lParam.ToInt64() & 0xFFFF);
                int sy = (short)((lParam.ToInt64() >> 16) & 0xFFFF);
                if (TryScreenToLocalDip(sx, sy, out var dip))
                {
                    NativeMouseWheel?.Invoke(dip.X, dip.Y, delta);
                }
                return 0;
            }

            case WM_MOUSELEAVE:
            {
                _trackingLeave = false;
                NativeMouseLeave?.Invoke();
                return 0;
            }
        }

        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    private (double DipX, double DipY) ExtractDipPoint(nint lParam)
    {
        int px = (short)(lParam.ToInt64() & 0xFFFF);
        int py = (short)((lParam.ToInt64() >> 16) & 0xFFFF);
        double scale = GetRenderScale();
        return (px / scale, py / scale);
    }
}
