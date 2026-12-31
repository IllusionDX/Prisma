using System.Diagnostics;
using System.Runtime.InteropServices;
using Avalonia.Controls;

namespace Prisma.App.Input;

public readonly record struct WinTabSample(
    double ScreenX,
    double ScreenY,
    float Pressure,
    bool IsContact,
    bool IsEraser,
    float TimeMs);

/// <summary>
/// NativeAOT-clean Windows WinTab (wintab32.dll) bridge attached to an Avalonia Window's WndProc.
/// Uses purely blittable structs and unmanaged[Stdcall] function pointers (zero reflection / runtime stubs).
/// </summary>
public sealed unsafe partial class WinTabBridge : IDisposable
{
    private const uint WTI_DEFSYSCTX = 4;
    private const uint WTI_DEVICES = 100;
    private const uint DVC_NAME = 1;
    private const uint DVC_NPRESSURE = 15;

    private const uint CXO_SYSTEM = 0x0001;
    private const uint CXO_MESSAGES = 0x0004;

    private const uint PK_STATUS = 0x0002;
    private const uint PK_TIME = 0x0004;
    private const uint PK_CURSOR = 0x0020;
    private const uint PK_BUTTONS = 0x0040;
    private const uint PK_X = 0x0080;
    private const uint PK_Y = 0x0100;
    private const uint PK_NORMAL_PRESSURE = 0x0400;
    private const uint PacketDataMask =
        PK_STATUS | PK_TIME | PK_CURSOR | PK_BUTTONS | PK_X | PK_Y | PK_NORMAL_PRESSURE;

    private const uint TPS_INVERT = 0x0010;

    private const uint WT_DEFBASE = 0x7FF0;
    private const uint WT_PACKET = WT_DEFBASE + 0;
    private const uint WT_PROXIMITY = WT_DEFBASE + 5;
    private const uint WM_ACTIVATE = 0x0006;

    private const int SM_XVIRTUALSCREEN = 76;
    private const int SM_YVIRTUALSCREEN = 77;
    private const int SM_CXVIRTUALSCREEN = 78;
    private const int SM_CYVIRTUALSCREEN = 79;

    [LibraryImport("user32.dll")]
    private static partial int GetSystemMetrics(int nIndex);

    [StructLayout(LayoutKind.Sequential)]
    private struct Axis
    {
        public int Min;
        public int Max;
        public uint Units;
        public uint Resolution;
    }

    // 100% blittable WinTab 1.4 LOGCONTEXTW layout (212 bytes, identical x86 & x64).
    [StructLayout(LayoutKind.Sequential)]
    private struct LogContextW
    {
        public fixed ushort Name[40];
        public uint Options;
        public uint Status;
        public uint Locks;
        public uint MsgBase;
        public uint Device;
        public uint PktRate;
        public uint PktData;
        public uint PktMode;
        public uint MoveMask;
        public uint BtnDnMask;
        public uint BtnUpMask;
        public int InOrgX, InOrgY, InOrgZ;
        public int InExtX, InExtY, InExtZ;
        public int OutOrgX, OutOrgY, OutOrgZ;
        public int OutExtX, OutExtY, OutExtZ;
        public uint SensX, SensY, SensZ;
        public int SysMode;
        public int SysOrgX, SysOrgY;
        public int SysExtX, SysExtY;
        public uint SysSensX, SysSensY;
    }

    // Ordered strictly by PK_* bit value in WinTab spec (28 bytes).
    [StructLayout(LayoutKind.Sequential)]
    private struct WinTabPacket
    {
        public uint Status;
        public uint Time;
        public uint Cursor;
        public uint Buttons;
        public int X;
        public int Y;
        public uint NormalPressure;
    }

    private readonly Stopwatch _clock = Stopwatch.StartNew();

    private IntPtr _dllHandle;
    private IntPtr _hCtx;
    private Window? _attachedWindow;
    private Win32Properties.CustomWndProcHookCallback? _hookCallback;

    private delegate* unmanaged[Stdcall]<uint, uint, void*, uint> _wtInfoW;
    private delegate* unmanaged[Stdcall]<IntPtr, LogContextW*, int, IntPtr> _wtOpenW;
    private delegate* unmanaged[Stdcall]<IntPtr, int> _wtClose;
    private delegate* unmanaged[Stdcall]<IntPtr, uint, WinTabPacket*, int> _wtPacket;
    private delegate* unmanaged[Stdcall]<IntPtr, int, WinTabPacket*, int> _wtPacketsGet;
    private delegate* unmanaged[Stdcall]<IntPtr, int, int> _wtQueueSizeSet;
    private delegate* unmanaged[Stdcall]<IntPtr, int, int> _wtOverlap;

    private readonly WinTabSample[] _batchBuffer = new WinTabSample[128];

    private int _pressureMin;
    private int _pressureMax = 1024;
    private int _inOrgX, _inOrgY, _inExtX, _inExtY;
    private int _sysOrgX, _sysOrgY, _sysExtX, _sysExtY;
    private uint _msgBase = WT_DEFBASE;

    public bool IsAvailable { get; private set; }
    public bool InProximity { get; private set; }
    public bool IsInContact { get; private set; }
    public float Pressure { get; private set; }
    public bool IsEraser { get; private set; }
    public string DeviceName { get; private set; } = string.Empty;

    public delegate void PacketBatchHandler(ReadOnlySpan<WinTabSample> samples);
    public event Action<WinTabSample>? PacketReceived;
    public event PacketBatchHandler? PacketsReceived;
    public event Action<bool>? ProximityChanged;
    public event Action? StateChanged;

    public void Attach(Window window)
    {
        if (!OperatingSystem.IsWindows()) return;
        if (_hCtx != IntPtr.Zero) return;

        var hwnd = window.TryGetPlatformHandle()?.Handle ?? IntPtr.Zero;
        if (hwnd == IntPtr.Zero) return;

        if (!TryLoadLibrary()) return;

        try
        {
            LogContextW lc = default;
            if (_wtInfoW(WTI_DEFSYSCTX, 0, &lc) == 0)
                return;

            ReadPressureAxis();
            DeviceName = ReadDeviceName();

            _inOrgX = lc.InOrgX;
            _inOrgY = lc.InOrgY;
            _inExtX = lc.InExtX != 0 ? lc.InExtX : 1;
            _inExtY = lc.InExtY != 0 ? lc.InExtY : 1;

            _sysOrgX = lc.SysExtX != 0 ? lc.SysOrgX : GetSystemMetrics(SM_XVIRTUALSCREEN);
            _sysOrgY = lc.SysExtY != 0 ? lc.SysOrgY : GetSystemMetrics(SM_YVIRTUALSCREEN);
            _sysExtX = lc.SysExtX != 0 ? lc.SysExtX : GetSystemMetrics(SM_CXVIRTUALSCREEN);
            _sysExtY = lc.SysExtY != 0 ? lc.SysExtY : GetSystemMetrics(SM_CYVIRTUALSCREEN);

            WriteContextName(ref lc, "Prisma");
            lc.Options |= CXO_SYSTEM | CXO_MESSAGES;
            lc.PktData = PacketDataMask;
            lc.PktMode = 0;
            lc.MoveMask = PacketDataMask;
            lc.BtnUpMask = lc.BtnDnMask;
            lc.OutOrgX = lc.InOrgX;
            lc.OutOrgY = lc.InOrgY;
            lc.OutExtX = lc.InExtX;
            lc.OutExtY = lc.InExtY;

            _hCtx = _wtOpenW(hwnd, &lc, 1);
            if (_hCtx == IntPtr.Zero) return;

            if (_wtQueueSizeSet != null)
                _wtQueueSizeSet(_hCtx, 128);

            _msgBase = lc.MsgBase != 0 ? lc.MsgBase : WT_DEFBASE;
            IsAvailable = true;
            _attachedWindow = window;
            _hookCallback = WndProcHook;
            Win32Properties.AddWndProcHookCallback(window, _hookCallback);
            StateChanged?.Invoke();
        }
        catch
        {
            CleanupContext();
        }
    }

    private IntPtr WndProcHook(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (_hCtx == IntPtr.Zero) return IntPtr.Zero;

        if (msg == _msgBase + (WT_PACKET - WT_DEFBASE))
        {
            if (lParam != _hCtx)
                return IntPtr.Zero;

            int count = 0;
            WinTabPacket* rawBuf = stackalloc WinTabPacket[128];
            if (_wtPacketsGet != null)
            {
                count = _wtPacketsGet(_hCtx, 128, rawBuf);
            }
            else if (_wtPacket != null && _wtPacket(_hCtx, (uint)wParam.ToInt64(), &rawBuf[0]) != 0)
            {
                count = 1;
            }

            if (count > 0)
            {
                int span = Math.Max(1, _pressureMax - _pressureMin);
                float nowMs = (float)_clock.Elapsed.TotalMilliseconds;
                bool prevProx = InProximity;
                bool prevContact = IsInContact;
                bool prevEraser = IsEraser;

                int clamped = Math.Min(count, _batchBuffer.Length);
                for (int i = 0; i < clamped; i++)
                {
                    ref readonly var pkt = ref rawBuf[i];
                    float pressure = Math.Clamp((float)((int)pkt.NormalPressure - _pressureMin) / span, 0f, 1f);
                    bool isContact = (pkt.Buttons & 1u) != 0 || pressure > 0.0005f;
                    bool isEraser = (pkt.Status & TPS_INVERT) != 0;

                    double fx = (pkt.X - _inOrgX) / (double)_inExtX;
                    double fy = 1.0 - (pkt.Y - _inOrgY) / (double)_inExtY;
                    double screenX = _sysOrgX + fx * _sysExtX;
                    double screenY = _sysOrgY + fy * _sysExtY;

                    _batchBuffer[i] = new WinTabSample(screenX, screenY, pressure, isContact, isEraser, nowMs);
                }

                ref readonly var last = ref _batchBuffer[clamped - 1];
                Pressure = last.Pressure;
                IsInContact = last.IsContact;
                IsEraser = last.IsEraser;
                InProximity = true;

                if (PacketsReceived is not null)
                {
                    PacketsReceived.Invoke(_batchBuffer.AsSpan(0, clamped));
                }
                else if (PacketReceived is not null)
                {
                    for (int i = 0; i < clamped; i++)
                        PacketReceived.Invoke(_batchBuffer[i]);
                }

                // Only fire StateChanged on state transitions (not at 200 Hz per packet!).
                if (!prevProx || prevContact != IsInContact || prevEraser != IsEraser)
                    StateChanged?.Invoke();
            }
            return IntPtr.Zero;
        }

        if (msg == _msgBase + (WT_PROXIMITY - WT_DEFBASE))
        {
            if (wParam == _hCtx)
            {
                bool entering = (lParam.ToInt64() & 0xFFFF) != 0;
                InProximity = entering;
                if (!entering)
                {
                    IsInContact = false;
                    Pressure = 0f;
                    IsEraser = false;
                }
                ProximityChanged?.Invoke(entering);
                StateChanged?.Invoke();
            }
            return IntPtr.Zero;
        }

        if (msg == WM_ACTIVATE && _wtOverlap != null)
        {
            int active = (wParam.ToInt64() & 0xFFFF) != 0 ? 1 : 0;
            _wtOverlap(_hCtx, active);
        }

        return IntPtr.Zero;
    }

    private bool TryLoadLibrary()
    {
        if (_dllHandle != IntPtr.Zero) return true;
        if (!NativeLibrary.TryLoad("wintab32.dll", out _dllHandle))
            return false;

        if (!NativeLibrary.TryGetExport(_dllHandle, "WTInfoW", out IntPtr pInfo) ||
            !NativeLibrary.TryGetExport(_dllHandle, "WTOpenW", out IntPtr pOpen) ||
            !NativeLibrary.TryGetExport(_dllHandle, "WTClose", out IntPtr pClose) ||
            !NativeLibrary.TryGetExport(_dllHandle, "WTPacket", out IntPtr pPacket))
        {
            NativeLibrary.Free(_dllHandle);
            _dllHandle = IntPtr.Zero;
            return false;
        }

        _wtInfoW = (delegate* unmanaged[Stdcall]<uint, uint, void*, uint>)pInfo;
        _wtOpenW = (delegate* unmanaged[Stdcall]<IntPtr, LogContextW*, int, IntPtr>)pOpen;
        _wtClose = (delegate* unmanaged[Stdcall]<IntPtr, int>)pClose;
        _wtPacket = (delegate* unmanaged[Stdcall]<IntPtr, uint, WinTabPacket*, int>)pPacket;

        if (NativeLibrary.TryGetExport(_dllHandle, "WTPacketsGet", out IntPtr pPacketsGet))
            _wtPacketsGet = (delegate* unmanaged[Stdcall]<IntPtr, int, WinTabPacket*, int>)pPacketsGet;
        if (NativeLibrary.TryGetExport(_dllHandle, "WTQueueSizeSet", out IntPtr pQueueSizeSet))
            _wtQueueSizeSet = (delegate* unmanaged[Stdcall]<IntPtr, int, int>)pQueueSizeSet;
        if (NativeLibrary.TryGetExport(_dllHandle, "WTOverlap", out IntPtr pOverlap))
            _wtOverlap = (delegate* unmanaged[Stdcall]<IntPtr, int, int>)pOverlap;

        return true;
    }

    private void ReadPressureAxis()
    {
        Axis axis = default;
        if (_wtInfoW(WTI_DEVICES, DVC_NPRESSURE, &axis) > 0)
        {
            _pressureMin = axis.Min;
            _pressureMax = axis.Max > axis.Min ? axis.Max : 1024;
        }
    }

    private string ReadDeviceName()
    {
        uint bytes = _wtInfoW(WTI_DEVICES, DVC_NAME, null);
        if (bytes == 0 || bytes > 512) return "WinTab";

        int chars = (int)(bytes / 2);
        char* buf = stackalloc char[chars + 1];
        buf[chars] = '\0';
        if (_wtInfoW(WTI_DEVICES, DVC_NAME, buf) > 0)
            return new string(buf).Trim();
        return "WinTab";
    }

    private static void WriteContextName(ref LogContextW lc, string text)
    {
        int len = Math.Min(text.Length, 39);
        for (int i = 0; i < len; i++) lc.Name[i] = text[i];
        lc.Name[len] = 0;
    }

    private void CleanupContext()
    {
        if (_attachedWindow is not null && _hookCallback is not null)
        {
            Win32Properties.RemoveWndProcHookCallback(_attachedWindow, _hookCallback);
            _attachedWindow = null;
            _hookCallback = null;
        }

        if (_hCtx != IntPtr.Zero)
        {
            if (_wtClose != null) _wtClose(_hCtx);
            _hCtx = IntPtr.Zero;
        }

        IsAvailable = false;
        InProximity = false;
        IsInContact = false;
        Pressure = 0f;
    }

    public void Dispose()
    {
        CleanupContext();
        if (_dllHandle != IntPtr.Zero)
        {
            NativeLibrary.Free(_dllHandle);
            _dllHandle = IntPtr.Zero;
        }
    }
}
