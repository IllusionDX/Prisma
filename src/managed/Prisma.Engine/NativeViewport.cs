using System.Text;
using Prisma.Engine.Interop;

namespace Prisma.Engine;

/// <summary>
/// Managed wrapper around a decoupled native C++ canvas swapchain viewport
/// (Vulkan 1.1 VkSwapchainKHR, with D3D11 / OpenGL 3 slots behind ICanvasViewport).
/// </summary>
public sealed class NativeViewport : IDisposable
{
    private nint _handle;
    private bool _disposed;

    private NativeViewport(nint handle) => _handle = handle;

    public bool IsValid => !_disposed && _handle != 0;

    public ViewportBackendKind BackendKind =>
        IsValid ? (ViewportBackendKind)NativeMethods.ViewportBackendKindGet(_handle) : ViewportBackendKind.Auto;

    public unsafe string BackendName
    {
        get
        {
            if (!IsValid) return "None";
            byte* buf = stackalloc byte[128];
            int len = NativeMethods.ViewportBackendNameGet(_handle, buf, 128);
            if (len <= 0) return "Native";
            return Encoding.UTF8.GetString(buf, Math.Min(len, 127));
        }
    }

    public static bool IsBackendSupported(ViewportBackendKind kind) =>
        NativeMethods.ViewportBackendSupported((int)kind) != 0;

    internal static NativeViewport? TryCreate(
        DocumentHandle doc,
        nint nativeWindowHandle,
        nint nativeDisplayHandle,
        int width,
        int height,
        ViewportBackendKind preferred = ViewportBackendKind.Auto)
    {
        if (nativeWindowHandle == 0) return null;
        nint ptr = NativeMethods.ViewportCreate(
            doc, nativeWindowHandle, nativeDisplayHandle, width, height, (int)preferred);
        return ptr != 0 ? new NativeViewport(ptr) : null;
    }

    public void Resize(int width, int height)
    {
        if (!IsValid) return;
        NativeMethods.ViewportResize(_handle, width, height);
    }

    public void Invalidate()
    {
        if (!IsValid) return;
        NativeMethods.ViewportInvalidate(_handle);
    }

    public unsafe bool Present(in NativeViewportCamera camera, in NativeViewportCursor cursor)
    {
        if (!IsValid) return false;
        var cam = camera;
        var cur = cursor;
        return NativeMethods.ViewportPresent(_handle, &cam, &cur) != 0;
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        if (_handle != 0)
        {
            NativeMethods.ViewportDestroy(_handle);
            _handle = 0;
        }
    }
}
