using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Controls;

/// <summary>
/// Custom HSV Color Wheel (Hue ring + Saturation/Value square), matching the exact
/// geometry of Prisma's ColorWheel.qml (yellow at top, blue at bottom, -150 deg origin).
/// </summary>
public sealed class ColorWheelControl : Control
{
    private const double RingThickness = 15.0;
    private const double RingGap = 6.0;
    private const double StartAngleRad = -150.0 * Math.PI / 180.0;

    private static readonly Pen OuterMarkerPen = new(new SolidColorBrush(Color.Parse("#F5F5F5")), 2.0);
    private static readonly Pen InnerMarkerPen = new(new SolidColorBrush(Color.Parse("#99000000")), 1.0);
    private static readonly Pen SquareBorderPen = new(new SolidColorBrush(Color.Parse("#3D3D3D")), 1.0);

    private WriteableBitmap? _ringBitmap;
    private int _ringPixelSize;
    private ColorViewModel? _vm;
    private DragTarget _dragTarget = DragTarget.None;

    private enum DragTarget { None, Ring, Square }

    public ColorWheelControl()
    {
        MinWidth = 140;
        MinHeight = 140;
        Cursor = new Cursor(StandardCursorType.Cross);
    }

    protected override void OnDataContextChanged(EventArgs e)
    {
        base.OnDataContextChanged(e);
        if (_vm is not null) _vm.PropertyChanged -= OnVmPropertyChanged;
        _vm = DataContext as ColorViewModel;
        if (_vm is not null) _vm.PropertyChanged += OnVmPropertyChanged;
        InvalidateVisual();
    }

    protected override void OnAttachedToVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnAttachedToVisualTree(e);
        if (_vm is not null)
        {
            _vm.PropertyChanged -= OnVmPropertyChanged;
            _vm.PropertyChanged += OnVmPropertyChanged;
        }
        InvalidateVisual();
    }

    protected override void OnDetachedFromVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnDetachedFromVisualTree(e);
        if (_vm is not null) _vm.PropertyChanged -= OnVmPropertyChanged;
        _ringBitmap?.Dispose();
        _ringBitmap = null;
    }

    private void OnVmPropertyChanged(object? sender, System.ComponentModel.PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(ColorViewModel.Hue)
            or nameof(ColorViewModel.Saturation)
            or nameof(ColorViewModel.Value)
            or nameof(ColorViewModel.ActiveColor))
        {
            InvalidateVisual();
        }
    }

    private (double Cx, double Cy, double Outer, double Inner, Rect Square) ComputeGeometry()
    {
        double w = Bounds.Width;
        double h = Bounds.Height;
        double side = Math.Max(20.0, Math.Min(w, h) - 4.0);
        double outer = side * 0.5;
        double inner = Math.Max(8.0, outer - RingThickness);
        double half = Math.Max(6.0, (inner - RingGap) * 0.7071067811865476);
        double cx = w * 0.5;
        double cy = h * 0.5;
        return (cx, cy, outer, inner, new Rect(cx - half, cy - half, half * 2.0, half * 2.0));
    }

    public override void Render(DrawingContext context)
    {
        // Transparent hit-test fill across bounds so pointer events never fall through gaps.
        context.FillRectangle(Brushes.Transparent, new Rect(Bounds.Size));

        var (cx, cy, outer, inner, square) = ComputeGeometry();
        int bmpSize = Math.Max(32, (int)Math.Ceiling(outer * 2.0 * 2.0)); // 2x supersampled crisp ring
        EnsureRingBitmap(bmpSize, outer, inner);

        if (_ringBitmap is not null)
        {
            context.DrawImage(_ringBitmap, new Rect(cx - outer, cy - outer, outer * 2.0, outer * 2.0));
        }

        double hue = _vm?.Hue ?? 0.0;
        double sat = _vm?.Saturation ?? 0.0;
        double val = _vm?.Value ?? 0.0;

        var (hr, hg, hb) = ColorViewModel.HsvToRgb(hue, 1.0, 1.0);
        var roundedSq = new RoundedRect(square, 3.0);

        // Pure hue base + white-to-transparent left-right + transparent-to-black top-bottom
        context.DrawRectangle(new SolidColorBrush(Color.FromRgb(hr, hg, hb)), null, roundedSq);

        var satGrad = new LinearGradientBrush
        {
            StartPoint = new RelativePoint(0, 0.5, RelativeUnit.Relative),
            EndPoint = new RelativePoint(1, 0.5, RelativeUnit.Relative),
            GradientStops =
            [
                new GradientStop(Colors.White, 0.0),
                new GradientStop(Color.FromArgb(0, 255, 255, 255), 1.0)
            ]
        };
        context.DrawRectangle(satGrad, null, roundedSq);

        var valGrad = new LinearGradientBrush
        {
            StartPoint = new RelativePoint(0.5, 0, RelativeUnit.Relative),
            EndPoint = new RelativePoint(0.5, 1, RelativeUnit.Relative),
            GradientStops =
            [
                new GradientStop(Color.FromArgb(0, 0, 0, 0), 0.0),
                new GradientStop(Colors.Black, 1.0)
            ]
        };
        context.DrawRectangle(valGrad, SquareBorderPen, roundedSq);

        // Hue ring marker
        double midR = (inner + outer) * 0.5;
        double angle = StartAngleRad + hue * 2.0 * Math.PI;
        var huePos = new Point(cx + Math.Cos(angle) * midR, cy + Math.Sin(angle) * midR);
        double hueMarkerR = Math.Max(4.0, (outer - inner) * 0.36);
        context.DrawEllipse(null, OuterMarkerPen, huePos, hueMarkerR, hueMarkerR);
        context.DrawEllipse(null, InnerMarkerPen, huePos, Math.Max(1.0, hueMarkerR - 1.5), Math.Max(1.0, hueMarkerR - 1.5));

        // SV marker
        var svPos = new Point(
            square.X + Math.Clamp(sat, 0, 1) * square.Width,
            square.Y + (1.0 - Math.Clamp(val, 0, 1)) * square.Height);
        context.DrawEllipse(null, OuterMarkerPen, svPos, 5.5, 5.5);
        context.DrawEllipse(null, InnerMarkerPen, svPos, 4.0, 4.0);
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (_vm is null) return;
        var pt = e.GetCurrentPoint(this);
        if (!pt.Properties.IsLeftButtonPressed) return;

        var (cx, cy, outer, inner, square) = ComputeGeometry();
        double dx = pt.Position.X - cx;
        double dy = pt.Position.Y - cy;
        double dist = Math.Sqrt(dx * dx + dy * dy);

        if (square.Contains(pt.Position))
        {
            _dragTarget = DragTarget.Square;
            UpdateSquare(pt.Position, square);
        }
        else if (dist >= inner - 4 && dist <= outer + 4)
        {
            _dragTarget = DragTarget.Ring;
            UpdateRing(dx, dy);
        }
        else
        {
            return;
        }

        e.Pointer.Capture(this);
        e.Handled = true;
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (_vm is null || _dragTarget == DragTarget.None) return;

        var pos = e.GetPosition(this);
        var (cx, cy, _, _, square) = ComputeGeometry();

        if (_dragTarget == DragTarget.Ring)
            UpdateRing(pos.X - cx, pos.Y - cy);
        else if (_dragTarget == DragTarget.Square)
            UpdateSquare(pos, square);

        e.Handled = true;
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (_dragTarget == DragTarget.None) return;
        _dragTarget = DragTarget.None;
        e.Pointer.Capture(null);
        e.Handled = true;
    }

    private void UpdateRing(double dx, double dy)
    {
        if (_vm is null) return;
        double angle = Math.Atan2(dy, dx) - StartAngleRad;
        double hue = ((angle / (2.0 * Math.PI)) % 1.0 + 1.0) % 1.0;
        _vm.SetHsv(hue, _vm.Saturation, _vm.Value);
        InvalidateVisual();
    }

    private void UpdateSquare(Point pos, Rect square)
    {
        if (_vm is null || square.Width <= 0 || square.Height <= 0) return;
        double s = Math.Clamp((pos.X - square.X) / square.Width, 0.0, 1.0);
        double v = Math.Clamp(1.0 - (pos.Y - square.Y) / square.Height, 0.0, 1.0);
        _vm.SetHsv(_vm.Hue, s, v);
        InvalidateVisual();
    }

    private void EnsureRingBitmap(int pixelSize, double outerDip, double innerDip)
    {
        if (_ringBitmap is not null && Math.Abs(_ringPixelSize - pixelSize) < 4)
            return;

        _ringBitmap?.Dispose();
        _ringPixelSize = pixelSize;
        _ringBitmap = new WriteableBitmap(
            new PixelSize(pixelSize, pixelSize),
            new Vector(96, 96),
            PixelFormat.Bgra8888,
            AlphaFormat.Premul);

        double scale = pixelSize / (outerDip * 2.0);
        double rOuter = outerDip * scale - 1.5;
        double rInner = innerDip * scale;
        double half = pixelSize * 0.5;

        using var fb = _ringBitmap.Lock();
        int stride = fb.RowBytes;
        byte[] pixels = new byte[stride * pixelSize];

        for (int y = 0; y < pixelSize; y++)
        {
            int rowOffset = y * stride;
            double dy = y + 0.5 - half;
            for (int x = 0; x < pixelSize; x++)
            {
                double dx = x + 0.5 - half;
                double dist = Math.Sqrt(dx * dx + dy * dy);
                double aaOuter = Math.Clamp(rOuter - dist + 0.75, 0.0, 1.0);
                double aaInner = Math.Clamp(dist - rInner + 0.75, 0.0, 1.0);
                double alpha = aaOuter * aaInner;

                if (alpha <= 0.0) continue;

                double angle = Math.Atan2(dy, dx) - StartAngleRad;
                double hue = ((angle / (2.0 * Math.PI)) % 1.0 + 1.0) % 1.0;
                var (r, g, b) = ColorViewModel.HsvToRgb(hue, 1.0, 1.0);
                byte a = (byte)Math.Round(alpha * 255.0);
                int idx = rowOffset + x * 4;
                pixels[idx + 0] = (byte)((b * a + 127) / 255);
                pixels[idx + 1] = (byte)((g * a + 127) / 255);
                pixels[idx + 2] = (byte)((r * a + 127) / 255);
                pixels[idx + 3] = a;
            }
        }

        Marshal.Copy(pixels, 0, fb.Address, pixels.Length);
    }
}
