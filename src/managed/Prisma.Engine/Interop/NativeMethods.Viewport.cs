using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

public enum ViewportBackendKind
{
    Auto = 0,
    Vulkan = 1,
    D3D11 = 2,
    OpenGL3 = 3
}

public enum ViewportCursorKind
{
    None = 0,
    BrushRing = 1,
    ZoomIn = 2,
    ZoomOut = 3
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeViewportCamera
{
    public float PanX;
    public float PanY;
    public float Zoom;
    public float RotationRad;
    public float Dpr;
    public int FlipFlags;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeViewportCursor
{
    public float X;
    public float Y;
    public float RadiusPx;
    public int Kind;
    public float LineGuideX0;
    public float LineGuideY0;
    public float LineGuideX1;
    public float LineGuideY1;
}

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_viewport_backend_supported")]
    internal static partial int ViewportBackendSupported(int backendKind);

    [LibraryImport(Library, EntryPoint = "prisma_viewport_create")]
    internal static partial nint ViewportCreate(
        DocumentHandle doc,
        nint nativeWindowHandle,
        nint nativeDisplayHandle,
        int width,
        int height,
        int preferredBackend);

    [LibraryImport(Library, EntryPoint = "prisma_viewport_destroy")]
    internal static partial void ViewportDestroy(nint vp);

    [LibraryImport(Library, EntryPoint = "prisma_viewport_resize")]
    internal static partial void ViewportResize(nint vp, int width, int height);

    [LibraryImport(Library, EntryPoint = "prisma_viewport_invalidate")]
    internal static partial void ViewportInvalidate(nint vp);

    [LibraryImport(Library, EntryPoint = "prisma_viewport_present")]
    internal static unsafe partial int ViewportPresent(
        nint vp,
        NativeViewportCamera* camera,
        NativeViewportCursor* cursor);

    [LibraryImport(Library, EntryPoint = "prisma_viewport_backend_kind")]
    internal static partial int ViewportBackendKindGet(nint vp);

    [LibraryImport(Library, EntryPoint = "prisma_viewport_backend_name")]
    internal static unsafe partial int ViewportBackendNameGet(nint vp, byte* outBuf, int bufLen);
}
