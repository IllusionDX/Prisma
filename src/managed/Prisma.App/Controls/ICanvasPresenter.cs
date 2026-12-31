using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;
using Avalonia.Rendering.Composition;
using Prisma.Engine;
using EngineRect = Prisma.Engine.Models.PixelRect;

namespace Prisma.App.Controls;

/// <summary>
/// Platform-agnostic canvas presentation bridge.
/// Primary path uses Avalonia's ICompositionGpuInterop (Vulkan external image + binary semaphores
/// on Windows and Linux) with zero PCIe readback; automatic fallback uses sparse 1024x1024
/// WriteableBitmaps when running on ANGLE, Software, macOS, or headless environments.
/// </summary>
public interface ICanvasPresenter : IDisposable
{
    bool IsGpuDirect { get; }
    string PresenterLabel { get; }
    CompositionDrawingSurface? SharedGpuSurface { get; }

    event Action? ModeChanged;
    event Action? OverviewInvalidated;

    void AttachHost(Control hostControl, PrismaEngine engine);
    void EnsureSize(int width, int height);
    void RefreshFull(PrismaEngine engine);
    void RefreshRects(PrismaEngine engine, IReadOnlyList<EngineRect> rects);
    void FlushGpuPresent(PrismaEngine engine);
    void UpdateViewport(double panX, double panY, double zoom, int docWidth, int docHeight,
                        double rotationRad = 0.0, bool flipH = false, bool flipV = false,
                        double viewportW = 0.0, double viewportH = 0.0);
    void DrawVisibleRegions(
        DrawingContext context,
        PrismaEngine engine,
        double visibleDocX,
        double visibleDocY,
        double visibleDocW,
        double visibleDocH,
        double panX,
        double panY,
        double zoom);
    void DrawOverview(DrawingContext context, PrismaEngine engine, Rect imgRect, double fit);
}
