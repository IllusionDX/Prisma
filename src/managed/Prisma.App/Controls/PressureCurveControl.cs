using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Prisma.Application.Settings;

namespace Prisma.App.Controls;

/// <summary>
/// Interactive monotone Fritsch-Carlson pressure curve editor (matching prisma::Curve in C++).
/// Click on curve to add a point, drag to shape, right-click or double-click an interior point
/// to remove it. Displays a live stylus pressure indicator line while drawing with WinTab.
/// </summary>
public sealed class PressureCurveControl : Control
{
    private const double Pad = 14.0;
    private const double HitRadius = 9.0;
    private const double HandleRadius = 4.5;
    private const int MaxPoints = 10;

    private List<CurveControlPoint> _points = AppSettings.LinearCurve();
    private int _dragIndex = -1;
    private int _hoverIndex = -1;
    private float _livePressure = -1f;

    public IReadOnlyList<CurveControlPoint> Points => _points;
    public event Action<IReadOnlyList<CurveControlPoint>>? CurveChanged;

    public PressureCurveControl()
    {
        MinWidth = 220;
        MinHeight = 190;
        ClipToBounds = true;
        Cursor = new Cursor(StandardCursorType.Cross);
    }

    public void SetPoints(IEnumerable<CurveControlPoint> points)
    {
        var list = points
            .Select(p => new CurveControlPoint(Math.Clamp(p.X, 0f, 1f), Math.Clamp(p.Y, 0f, 1f)))
            .OrderBy(p => p.X)
            .ToList();
        if (list.Count < 2) list = AppSettings.LinearCurve();
        list[0] = new CurveControlPoint(0f, list[0].Y);
        list[^1] = new CurveControlPoint(1f, list[^1].Y);
        _points = list;
        _dragIndex = -1;
        _hoverIndex = -1;
        InvalidateVisual();
    }

    public void SetLivePressure(float rawPressure)
    {
        float next = rawPressure > 0f ? Math.Clamp(rawPressure, 0f, 1f) : -1f;
        if (MathF.Abs(next - _livePressure) < 0.002f) return;
        _livePressure = next;
        InvalidateVisual();
    }

    private Rect PlotRect() => new(
        Pad, Pad,
        Math.Max(10, Bounds.Width - Pad * 2),
        Math.Max(10, Bounds.Height - Pad * 2));

    private Point ToScreen(CurveControlPoint p, Rect plot) => new(
        plot.X + p.X * plot.Width,
        plot.Bottom - p.Y * plot.Height);

    private CurveControlPoint FromScreen(Point screen, Rect plot) => new(
        (float)Math.Clamp((screen.X - plot.X) / plot.Width, 0.0, 1.0),
        (float)Math.Clamp((plot.Bottom - screen.Y) / plot.Height, 0.0, 1.0));

    private int HitTestPoint(Point pos, Rect plot)
    {
        int best = -1;
        double bestDist = HitRadius * HitRadius;
        for (int i = 0; i < _points.Count; i++)
        {
            var sp = ToScreen(_points[i], plot);
            double dx = pos.X - sp.X;
            double dy = pos.Y - sp.Y;
            double d2 = dx * dx + dy * dy;
            if (d2 <= bestDist)
            {
                bestDist = d2;
                best = i;
            }
        }
        return best;
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        var props = e.GetCurrentPoint(this).Properties;
        var pos = e.GetPosition(this);
        var plot = PlotRect();
        int hit = HitTestPoint(pos, plot);

        if (props.IsRightButtonPressed)
        {
            if (hit > 0 && hit < _points.Count - 1)
            {
                _points.RemoveAt(hit);
                _hoverIndex = -1;
                InvalidateVisual();
                CurveChanged?.Invoke(_points);
                e.Handled = true;
            }
            return;
        }

        if (!props.IsLeftButtonPressed) return;

        if (e.ClickCount >= 2 && hit > 0 && hit < _points.Count - 1)
        {
            _points.RemoveAt(hit);
            _dragIndex = -1;
            _hoverIndex = -1;
            InvalidateVisual();
            CurveChanged?.Invoke(_points);
            e.Handled = true;
            return;
        }

        if (hit >= 0)
        {
            _dragIndex = hit;
            e.Pointer.Capture(this);
            InvalidateVisual();
            e.Handled = true;
            return;
        }

        if (plot.Contains(pos) && _points.Count < MaxPoints)
        {
            var pt = FromScreen(pos, plot);
            if (pt.X > 0.03f && pt.X < 0.97f)
            {
                int insertAt = 1;
                while (insertAt < _points.Count && _points[insertAt].X < pt.X)
                    insertAt++;
                _points.Insert(insertAt, pt);
                _dragIndex = insertAt;
                e.Pointer.Capture(this);
                InvalidateVisual();
                CurveChanged?.Invoke(_points);
                e.Handled = true;
            }
        }
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        var pos = e.GetPosition(this);
        var plot = PlotRect();

        if (_dragIndex >= 0)
        {
            var pt = FromScreen(pos, plot);
            if (_dragIndex == 0)
            {
                _points[0] = new CurveControlPoint(0f, pt.Y);
            }
            else if (_dragIndex == _points.Count - 1)
            {
                _points[_dragIndex] = new CurveControlPoint(1f, pt.Y);
            }
            else
            {
                float minX = _points[_dragIndex - 1].X + 0.025f;
                float maxX = _points[_dragIndex + 1].X - 0.025f;
                _points[_dragIndex] = new CurveControlPoint(Math.Clamp(pt.X, minX, maxX), pt.Y);
            }
            InvalidateVisual();
            CurveChanged?.Invoke(_points);
            e.Handled = true;
            return;
        }

        int h = HitTestPoint(pos, plot);
        if (h != _hoverIndex)
        {
            _hoverIndex = h;
            InvalidateVisual();
        }
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (_dragIndex >= 0)
        {
            _dragIndex = -1;
            e.Pointer.Capture(null);
            InvalidateVisual();
            e.Handled = true;
        }
    }

    protected override void OnPointerExited(PointerEventArgs e)
    {
        base.OnPointerExited(e);
        if (_hoverIndex != -1 && _dragIndex < 0)
        {
            _hoverIndex = -1;
            InvalidateVisual();
        }
    }

    private Color ResolveColor(string key, Color fallback)
    {
        if (this.TryFindResource(key, ActualThemeVariant, out var val) && val is Color c)
            return c;
        return fallback;
    }

    public override void Render(DrawingContext context)
    {
        var bgColor = ResolveColor("Color.InputBg", Color.Parse("#161616"));
        var borderColor = ResolveColor("Color.InputBorder", Color.Parse("#363636"));
        var gridColor = ResolveColor("Color.Border", Color.Parse("#2C2C2C"));
        var accentColor = ResolveColor("Color.Accent", Color.Parse("#5B8DD6"));
        var textColor = ResolveColor("Color.Text", Color.Parse("#DCDCDC"));
        var mutedColor = ResolveColor("Color.Muted", Color.Parse("#8A8A8A"));

        var outer = new RoundedRect(new Rect(0.5, 0.5, Math.Max(0, Bounds.Width - 1), Math.Max(0, Bounds.Height - 1)), 4);
        context.DrawRectangle(new SolidColorBrush(bgColor), new Pen(new SolidColorBrush(borderColor), 1), outer);

        var plot = PlotRect();

        // 4x4 grid lines
        var gridPen = new Pen(new SolidColorBrush(gridColor), 1);
        for (int i = 0; i <= 4; i++)
        {
            double gx = plot.X + plot.Width * (i / 4.0);
            double gy = plot.Y + plot.Height * (i / 4.0);
            context.DrawLine(gridPen, new Point(gx, plot.Y), new Point(gx, plot.Bottom));
            context.DrawLine(gridPen, new Point(plot.X, gy), new Point(plot.Right, gy));
        }

        // Reference diagonal (identity)
        var diagPen = new Pen(
            new SolidColorBrush(Color.FromArgb(90, mutedColor.R, mutedColor.G, mutedColor.B)),
            1,
            new DashStyle([4, 4], 0));
        context.DrawLine(diagPen, new Point(plot.X, plot.Bottom), new Point(plot.Right, plot.Y));

        // Sample monotone curve
        const int steps = 96;
        var fillGeo = new StreamGeometry();
        var strokeGeo = new StreamGeometry();
        using (var fc = fillGeo.Open())
        using (var sc = strokeGeo.Open())
        {
            for (int i = 0; i <= steps; i++)
            {
                float x = i / (float)steps;
                float y = AppSettings.EvaluateCurve(_points, x);
                var pt = ToScreen(new CurveControlPoint(x, y), plot);
                if (i == 0)
                {
                    fc.BeginFigure(new Point(plot.X, plot.Bottom), isFilled: true);
                    fc.LineTo(pt);
                    sc.BeginFigure(pt, isFilled: false);
                }
                else
                {
                    fc.LineTo(pt);
                    sc.LineTo(pt);
                }
            }
            fc.LineTo(new Point(plot.Right, plot.Bottom));
            fc.EndFigure(isClosed: true);
            sc.EndFigure(isClosed: false);
        }

        var fillBrush = new LinearGradientBrush
        {
            StartPoint = new RelativePoint(0, 0, RelativeUnit.Relative),
            EndPoint = new RelativePoint(0, 1, RelativeUnit.Relative),
            GradientStops =
            {
                new GradientStop(Color.FromArgb(64, accentColor.R, accentColor.G, accentColor.B), 0),
                new GradientStop(Color.FromArgb(8, accentColor.R, accentColor.G, accentColor.B), 1),
            }
        };
        context.DrawGeometry(fillBrush, null, fillGeo);
        context.DrawGeometry(null, new Pen(new SolidColorBrush(accentColor), 2.0, lineCap: PenLineCap.Round), strokeGeo);

        // Live stylus pressure crosshair
        if (_livePressure >= 0f)
        {
            float mapped = AppSettings.EvaluateCurve(_points, _livePressure);
            var livePt = ToScreen(new CurveControlPoint(_livePressure, mapped), plot);
            var livePen = new Pen(new SolidColorBrush(Color.FromArgb(140, accentColor.R, accentColor.G, accentColor.B)), 1);
            context.DrawLine(livePen, new Point(livePt.X, plot.Y), new Point(livePt.X, plot.Bottom));
            context.DrawLine(livePen, new Point(plot.X, livePt.Y), new Point(plot.Right, livePt.Y));
            context.DrawEllipse(new SolidColorBrush(accentColor), new Pen(new SolidColorBrush(textColor), 1.2), livePt, 4.0, 4.0);
        }

        // Control point handles
        var handleFill = new SolidColorBrush(bgColor);
        var handleActiveFill = new SolidColorBrush(accentColor);
        var handlePen = new Pen(new SolidColorBrush(textColor), 1.6);
        var handleHoverPen = new Pen(new SolidColorBrush(accentColor), 2.0);
        for (int i = 0; i < _points.Count; i++)
        {
            var sp = ToScreen(_points[i], plot);
            bool active = i == _dragIndex || i == _hoverIndex;
            double r = active ? HandleRadius + 1.2 : HandleRadius;
            context.DrawEllipse(active ? handleActiveFill : handleFill, active ? handleHoverPen : handlePen, sp, r, r);
        }
    }
}
