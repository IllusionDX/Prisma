using System.Diagnostics;
using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Controls;

public enum ScratchpadBackdrop
{
    LightPaper,
    DarkSlate,
    Checkerboard
}

/// <summary>
/// Ink Studio-style interactive live brush scratchpad backed by an isolated PrismaEngine instance.
/// Lets artists test strokes with real pen pressure right inside Brush Studio without touching the active document.
/// </summary>
public sealed class BrushScratchpadControl : Control, IDisposable
{
    private const int CanvasWidth = 360;
    private const int CanvasHeight = 360;

    private PrismaEngine? _engine;
    private WriteableBitmap? _bitmap;
    private byte[]? _rgbaScratch;
    private BrushViewModel? _brushVm;
    private ColorRgba _inkColor = new(24, 24, 30, 255);
    private ScratchpadBackdrop _backdrop = ScratchpadBackdrop.LightPaper;
    private bool _drawing;
    private bool _disposed;
    private readonly Stopwatch _clock = Stopwatch.StartNew();

    private static readonly IBrush LightPaperBrush = new SolidColorBrush(Color.Parse("#F4F4F4"));
    private static readonly IBrush DarkSlateBrush = new SolidColorBrush(Color.Parse("#2B2B2E"));
    private static readonly IBrush CheckerLight = new SolidColorBrush(Color.Parse("#CCCCCC"));
    private static readonly IBrush CheckerDark = new SolidColorBrush(Color.Parse("#999999"));
    private static readonly Pen BorderPen = new(new SolidColorBrush(Color.Parse("#3A3A3D")), 1.0);

    public ScratchpadBackdrop Backdrop
    {
        get => _backdrop;
        set
        {
            if (_backdrop == value) return;
            _backdrop = value;
            InvalidateVisual();
        }
    }

    public ColorRgba InkColor
    {
        get => _inkColor;
        set => _inkColor = value;
    }

    public BrushScratchpadControl()
    {
        Cursor = new Cursor(StandardCursorType.Cross);
        ClipToBounds = true;
    }

    public void Attach(BrushViewModel brushVm, ColorRgba initialColor)
    {
        _brushVm = brushVm;
        _inkColor = initialColor;
        EnsureEngine();
        Clear();
    }

    public void Clear()
    {
        if (_disposed || _engine is null) return;
        _engine.Reset(CanvasWidth, CanvasHeight, 72.0, new ColorRgba(0, 0, 0, 0));
        BlitFull();
    }

    private void EnsureEngine()
    {
        if (_engine is not null || _disposed) return;
        _engine = new PrismaEngine(CanvasWidth, CanvasHeight, 72.0);
        _engine.Strokes.RasterBackend = StrokeController.IsRasterBackendSupported(RasterBackendKind.Avx2)
            ? RasterBackendKind.Avx2
            : RasterBackendKind.Scalar;
        _bitmap = new WriteableBitmap(
            new PixelSize(CanvasWidth, CanvasHeight),
            new Vector(96, 96),
            PixelFormat.Bgra8888,
            AlphaFormat.Premul);
        _rgbaScratch = new byte[CanvasWidth * CanvasHeight * 4];
    }

    private Point ToCanvas(Point local)
    {
        double w = Math.Max(1.0, Bounds.Width);
        double h = Math.Max(1.0, Bounds.Height);
        return new Point(local.X * CanvasWidth / w, local.Y * CanvasHeight / h);
    }

    private static float ReadPressure(PointerPoint pt)
    {
        float p = pt.Properties.Pressure;
        // Mouse pointer reports 0.5 or 0.0 on some platforms; treat mouse as 1.0 full pressure,
        // and pen/stylus with real pressure [0..1] directly.
        if (pt.Pointer.Type == PointerType.Mouse)
            return 1.0f;
        return p > 0.0001f ? Math.Clamp(p, 0.0f, 1.0f) : 0.75f;
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (_disposed || _engine is null || _brushVm is null) return;

        var pt = e.GetCurrentPoint(this);
        if (!pt.Properties.IsLeftButtonPressed) return;

        bool erase = _brushVm.ActiveSubTool?.IsEraser == true;
        _brushVm.ApplyTo(_engine.Strokes, _inkColor, erase);

        var c = ToCanvas(pt.Position);
        _drawing = true;
        e.Pointer.Capture(this);
        _engine.Strokes.Begin((float)c.X, (float)c.Y, ReadPressure(pt), (float)_clock.Elapsed.TotalMilliseconds);
        BlitFull();
        e.Handled = true;
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (!_drawing || _disposed || _engine is null) return;

        var pt = e.GetCurrentPoint(this);
        var c = ToCanvas(pt.Position);
        _engine.Strokes.Move((float)c.X, (float)c.Y, ReadPressure(pt), (float)_clock.Elapsed.TotalMilliseconds);
        BlitFull();
        e.Handled = true;
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (!_drawing || _disposed || _engine is null) return;

        _drawing = false;
        e.Pointer.Capture(null);
        _engine.Strokes.End();
        BlitFull();
        e.Handled = true;
    }

    private void BlitFull()
    {
        if (_engine is null || _bitmap is null) return;
        _engine.Surface.Recomposite();
        using (var fb = _bitmap.Lock())
        {
            _engine.Surface.ReadBgra8Premul(new Prisma.Engine.Models.PixelRect(0, 0, CanvasWidth, CanvasHeight), fb.Address, fb.RowBytes);
        }
        InvalidateVisual();
    }

    public override void Render(DrawingContext context)
    {
        double w = Bounds.Width;
        double h = Bounds.Height;
        if (w <= 4 || h <= 4) return;

        var rect = new Rect(0, 0, w, h);
        switch (_backdrop)
        {
            case ScratchpadBackdrop.LightPaper:
                context.FillRectangle(LightPaperBrush, rect);
                break;
            case ScratchpadBackdrop.DarkSlate:
                context.FillRectangle(DarkSlateBrush, rect);
                break;
            case ScratchpadBackdrop.Checkerboard:
                context.FillRectangle(CheckerLight, rect);
                const double cell = 10.0;
                for (double y = 0; y < h; y += cell)
                {
                    int row = (int)(y / cell);
                    for (double x = (row & 1) * cell; x < w; x += cell * 2)
                        context.FillRectangle(CheckerDark, new Rect(x, y, Math.Min(cell, w - x), Math.Min(cell, h - y)));
                }
                break;
        }

        if (_bitmap is not null)
            context.DrawImage(_bitmap, new Rect(0, 0, CanvasWidth, CanvasHeight), rect);

        context.DrawRectangle(null, BorderPen, new Rect(0.5, 0.5, w - 1, h - 1));
    }

    protected override void OnDetachedFromVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnDetachedFromVisualTree(e);
        Dispose();
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _bitmap?.Dispose();
        _bitmap = null;
        _engine?.Dispose();
        _engine = null;
        _brushVm = null;
    }
}
