using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.Rendering.Composition;
using Prisma.Engine;
using EngineRect = Prisma.Engine.Models.PixelRect;

namespace Prisma.App.Controls;

/// <summary>
/// Sparse 1024x1024 region display presenter (Avalonia equivalent of Qt's CanvasRenderer).
/// Only allocates WriteableBitmaps for regions that are actually visible or painted,
/// and updates only dirty 64x64 tile rectangles inside their owning regions.
/// </summary>
public sealed class CanvasBitmapPresenter : ICanvasPresenter
{
    public const int RegionSize = 1024;
    public bool IsGpuDirect => false;
    public string PresenterLabel => "CPU Sparse Bitmap";
    public CompositionDrawingSurface? SharedGpuSurface => null;
    public event Action? ModeChanged { add { } remove { } }
    public event Action? OverviewInvalidated;

    public void AttachHost(Control hostControl, PrismaEngine engine) { }
    public void FlushGpuPresent(PrismaEngine engine) { }
    public void UpdateViewport(double panX, double panY, double zoom, int docWidth, int docHeight,
                               double rotationRad = 0.0, bool flipH = false, bool flipV = false,
                               double viewportW = 0.0, double viewportH = 0.0) { }

    private sealed class RegionSurface : IDisposable
    {
        public EngineRect DocBounds { get; }
        public WriteableBitmap Bitmap { get; }

        public RegionSurface(EngineRect docBounds)
        {
            DocBounds = docBounds;
            Bitmap = new WriteableBitmap(
                new PixelSize(docBounds.Width, docBounds.Height),
                new Vector(96, 96),
                PixelFormat.Bgra8888,
                AlphaFormat.Premul);
        }

        public void Dispose() => Bitmap.Dispose();
    }

    private readonly Dictionary<(int rx, int ry), RegionSurface> _regions = new();
    private int _docWidth;
    private int _docHeight;

    public int Width => _docWidth;
    public int Height => _docHeight;
    public int AllocatedRegionCount => _regions.Count;

    public void EnsureSize(int width, int height)
    {
        if (width <= 0 || height <= 0) return;
        if (_docWidth == width && _docHeight == height) return;

        ClearRegions();
        _docWidth = width;
        _docHeight = height;
    }

    public void RefreshFull(PrismaEngine engine)
    {
        // Sparse invalidation: drop cached region surfaces so visible regions lazily
        // re-read fresh composited pixels on the next Render() without ever allocating
        // off-screen regions on gigantic canvases.
        ClearRegions();
        _docWidth = engine.Width;
        _docHeight = engine.Height;
        OverviewInvalidated?.Invoke();
    }

    public void RefreshRects(PrismaEngine engine, IReadOnlyList<EngineRect> rects)
    {
        if (rects.Count == 0) return;
        if (_docWidth != engine.Width || _docHeight != engine.Height)
        {
            RefreshFull(engine);
            return;
        }

        // Group dirty 64x64 tile clips by owning 1024x1024 region so each region locks once.
        Dictionary<(int rx, int ry), List<EngineRect>>? perRegion = null;
        foreach (var rect in rects)
        {
            if (rect.IsEmpty) continue;
            int x0 = Math.Clamp(rect.X, 0, _docWidth);
            int y0 = Math.Clamp(rect.Y, 0, _docHeight);
            int x1 = Math.Clamp(rect.X + rect.Width, 0, _docWidth);
            int y1 = Math.Clamp(rect.Y + rect.Height, 0, _docHeight);
            if (x1 <= x0 || y1 <= y0) continue;

            int rx0 = x0 / RegionSize;
            int rx1 = (x1 - 1) / RegionSize;
            int ry0 = y0 / RegionSize;
            int ry1 = (y1 - 1) / RegionSize;

            for (int ry = ry0; ry <= ry1; ry++)
            {
                for (int rx = rx0; rx <= rx1; rx++)
                {
                    if (!_regions.ContainsKey((rx, ry))) continue;

                    int bx0 = rx * RegionSize;
                    int by0 = ry * RegionSize;
                    int cx0 = Math.Max(x0, bx0);
                    int cy0 = Math.Max(y0, by0);
                    int cx1 = Math.Min(x1, Math.Min(bx0 + RegionSize, _docWidth));
                    int cy1 = Math.Min(y1, Math.Min(by0 + RegionSize, _docHeight));
                    if (cx1 <= cx0 || cy1 <= cy0) continue;

                    perRegion ??= new();
                    if (!perRegion.TryGetValue((rx, ry), out var list))
                    {
                        list = [];
                        perRegion[(rx, ry)] = list;
                    }
                    list.Add(new EngineRect(cx0, cy0, cx1 - cx0, cy1 - cy0));
                }
            }
        }

        if (perRegion is null) return;

        foreach (var (key, clippedRects) in perRegion)
        {
            if (!_regions.TryGetValue(key, out var region)) continue;
            using var fb = region.Bitmap.Lock();
            int stride = fb.RowBytes;
            IntPtr baseAddr = fb.Address;

            foreach (var r in clippedRects)
            {
                int localX = r.X - region.DocBounds.X;
                int localY = r.Y - region.DocBounds.Y;
                IntPtr dst = baseAddr + localY * stride + localX * 4;
                engine.Surface.ReadBgra8Premul(r, dst, stride);
            }
        }
        OverviewInvalidated?.Invoke();
    }

    /// <summary>
    /// Draws only the sparse 1024x1024 regions intersecting the current viewport,
    /// lazily materializing visible regions on first encounter.
    /// </summary>
    public void DrawVisibleRegions(
        DrawingContext context,
        PrismaEngine engine,
        double visibleDocX,
        double visibleDocY,
        double visibleDocW,
        double visibleDocH,
        double panX,
        double panY,
        double zoom)
    {
        EnsureSize(engine.Width, engine.Height);
        if (_docWidth <= 0 || _docHeight <= 0 || zoom <= 0) return;

        int x0 = Math.Clamp((int)Math.Floor(visibleDocX), 0, _docWidth);
        int y0 = Math.Clamp((int)Math.Floor(visibleDocY), 0, _docHeight);
        int x1 = Math.Clamp((int)Math.Ceiling(visibleDocX + visibleDocW), 0, _docWidth);
        int y1 = Math.Clamp((int)Math.Ceiling(visibleDocY + visibleDocH), 0, _docHeight);
        if (x1 <= x0 || y1 <= y0) return;

        int rx0 = x0 / RegionSize;
        int rx1 = (x1 - 1) / RegionSize;
        int ry0 = y0 / RegionSize;
        int ry1 = (y1 - 1) / RegionSize;

        for (int ry = ry0; ry <= ry1; ry++)
        {
            for (int rx = rx0; rx <= rx1; rx++)
            {
                var region = GetOrCreateRegion(engine, rx, ry);
                var b = region.DocBounds;
                var dest = new Rect(
                    panX + b.X * zoom,
                    panY + b.Y * zoom,
                    b.Width * zoom,
                    b.Height * zoom);
                context.DrawImage(region.Bitmap, dest);
            }
        }
    }

    /// <summary>
    /// Draws a full-document overview (used by Navigator) reusing existing sparse regions.
    /// </summary>
    public void DrawOverview(DrawingContext context, PrismaEngine engine, Rect imgRect, double fit)
    {
        EnsureSize(engine.Width, engine.Height);
        if (_docWidth <= 0 || _docHeight <= 0 || fit <= 0) return;

        bool materializeAll = (long)_docWidth * _docHeight <= 16_777_216L; // <= 4096x4096
        if (materializeAll)
        {
            int cols = (_docWidth + RegionSize - 1) / RegionSize;
            int rows = (_docHeight + RegionSize - 1) / RegionSize;
            for (int ry = 0; ry < rows; ry++)
            {
                for (int rx = 0; rx < cols; rx++)
                {
                    var region = GetOrCreateRegion(engine, rx, ry);
                    DrawRegionOverview(context, region, imgRect, fit);
                }
            }
        }
        else
        {
            foreach (var region in _regions.Values)
            {
                DrawRegionOverview(context, region, imgRect, fit);
            }
        }
    }

    private static void DrawRegionOverview(DrawingContext context, RegionSurface region, Rect imgRect, double fit)
    {
        var b = region.DocBounds;
        var dest = new Rect(
            imgRect.X + b.X * fit,
            imgRect.Y + b.Y * fit,
            b.Width * fit,
            b.Height * fit);
        context.DrawImage(region.Bitmap, dest);
    }

    private RegionSurface GetOrCreateRegion(PrismaEngine engine, int rx, int ry)
    {
        if (_regions.TryGetValue((rx, ry), out var existing))
            return existing;

        int x0 = rx * RegionSize;
        int y0 = ry * RegionSize;
        int w = Math.Min(RegionSize, _docWidth - x0);
        int h = Math.Min(RegionSize, _docHeight - y0);
        var bounds = new EngineRect(x0, y0, w, h);

        var region = new RegionSurface(bounds);
        using (var fb = region.Bitmap.Lock())
        {
            engine.Surface.ReadBgra8Premul(bounds, fb.Address, fb.RowBytes);
        }

        _regions[(rx, ry)] = region;
        return region;
    }

    private void ClearRegions()
    {
        foreach (var r in _regions.Values) r.Dispose();
        _regions.Clear();
    }

    public void Dispose()
    {
        ClearRegions();
        _docWidth = 0;
        _docHeight = 0;
    }
}
