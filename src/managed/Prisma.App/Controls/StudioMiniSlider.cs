using Avalonia;
using Avalonia.Controls;
using Avalonia.Data;
using Avalonia.Input;
using Avalonia.Media;

namespace Prisma.App.Controls;

/// <summary>
/// Compact 16px Clip Studio Paint-style studio slider (dark recessed track, subtle
/// ramp/wave graphic, thin vertical neutral thumb, double-click to reset).
/// </summary>
public sealed class StudioMiniSlider : Control
{
    public static readonly StyledProperty<double> MinimumProperty =
        AvaloniaProperty.Register<StudioMiniSlider, double>(nameof(Minimum), 0.0);

    public static readonly StyledProperty<double> MaximumProperty =
        AvaloniaProperty.Register<StudioMiniSlider, double>(nameof(Maximum), 1.0);

    public static readonly StyledProperty<double> ValueProperty =
        AvaloniaProperty.Register<StudioMiniSlider, double>(
            nameof(Value), 0.0, defaultBindingMode: BindingMode.TwoWay);

    public static readonly StyledProperty<double> DefaultValueProperty =
        AvaloniaProperty.Register<StudioMiniSlider, double>(nameof(DefaultValue), 0.0);

    public static readonly StyledProperty<bool> IsCenteredProperty =
        AvaloniaProperty.Register<StudioMiniSlider, bool>(nameof(IsCentered), false);

    private static readonly IBrush TrackBg = new SolidColorBrush(Color.Parse("#19191B"));
    private static readonly IBrush RampFill = new SolidColorBrush(Color.Parse("#2B2B2F"));
    private static readonly Pen TrackBorder = new(new SolidColorBrush(Color.Parse("#36363A")), 1.0);
    private static readonly IBrush ThumbIdle = new SolidColorBrush(Color.Parse("#8E8E93"));
    private static readonly IBrush ThumbActive = new SolidColorBrush(Color.Parse("#DCDCE0"));
    private static readonly Pen ThumbOutline = new(new SolidColorBrush(Color.Parse("#121214")), 1.0);

    private bool _dragging;
    private bool _hovered;

    static StudioMiniSlider()
    {
        AffectsRender<StudioMiniSlider>(MinimumProperty, MaximumProperty, ValueProperty, IsCenteredProperty);
    }

    public StudioMiniSlider()
    {
        Height = 16;
        MinWidth = 48;
        Cursor = new Cursor(StandardCursorType.SizeWestEast);
    }

    public double Minimum { get => GetValue(MinimumProperty); set => SetValue(MinimumProperty, value); }
    public double Maximum { get => GetValue(MaximumProperty); set => SetValue(MaximumProperty, value); }
    public double Value { get => GetValue(ValueProperty); set => SetValue(ValueProperty, value); }
    public double DefaultValue { get => GetValue(DefaultValueProperty); set => SetValue(DefaultValueProperty, value); }
    public bool IsCentered { get => GetValue(IsCenteredProperty); set => SetValue(IsCenteredProperty, value); }

    public override void Render(DrawingContext context)
    {
        double w = Bounds.Width;
        double h = Bounds.Height;
        if (w < 8 || h < 6) return;

        double trackTop = 2.5;
        double trackH = Math.Max(8, h - 5.0);
        var trackRect = new Rect(0.5, trackTop, w - 1.0, trackH);

        context.DrawRectangle(TrackBg, TrackBorder, trackRect, 1.5, 1.5);

        // Subtle CSP-style inner graphic: rising ramp for Zoom, symmetric dip/wave for Rotation.
        var rampGeo = new StreamGeometry();
        using (var ctx = rampGeo.Open())
        {
            double x0 = trackRect.X + 1;
            double x1 = trackRect.Right - 1;
            double yTop = trackRect.Y + 1;
            double yBot = trackRect.Bottom - 1;
            if (!IsCentered)
            {
                ctx.BeginFigure(new Point(x0, yBot), isFilled: true);
                ctx.LineTo(new Point(x1, yTop));
                ctx.LineTo(new Point(x1, yBot));
                ctx.EndFigure(isClosed: true);
            }
            else
            {
                double xm = 0.5 * (x0 + x1);
                ctx.BeginFigure(new Point(x0, yTop + 1), isFilled: true);
                ctx.QuadraticBezierTo(new Point(xm, yBot), new Point(x1, yTop + 1));
                ctx.LineTo(new Point(x1, yBot));
                ctx.LineTo(new Point(x0, yBot));
                ctx.EndFigure(isClosed: true);
            }
        }
        context.DrawGeometry(RampFill, null, rampGeo);

        double span = Maximum - Minimum;
        double t = span > 1e-9 ? Math.Clamp((Value - Minimum) / span, 0.0, 1.0) : 0.0;
        double thumbW = 4.5;
        double thumbX = 2.0 + t * Math.Max(0, w - 4.0 - thumbW);
        var thumbRect = new Rect(thumbX, 0.5, thumbW, h - 1.0);
        context.DrawRectangle(_dragging || _hovered ? ThumbActive : ThumbIdle, ThumbOutline, thumbRect, 1.0, 1.0);
    }

    protected override void OnPointerEntered(PointerEventArgs e)
    {
        base.OnPointerEntered(e);
        _hovered = true;
        InvalidateVisual();
    }

    protected override void OnPointerExited(PointerEventArgs e)
    {
        base.OnPointerExited(e);
        _hovered = false;
        InvalidateVisual();
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        var pt = e.GetCurrentPoint(this);
        if (!pt.Properties.IsLeftButtonPressed) return;

        if (e.ClickCount >= 2)
        {
            Value = Math.Clamp(DefaultValue, Minimum, Maximum);
            e.Handled = true;
            return;
        }

        _dragging = true;
        e.Pointer.Capture(this);
        UpdateFromX(pt.Position.X);
        e.Handled = true;
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (!_dragging) return;
        UpdateFromX(e.GetPosition(this).X);
        e.Handled = true;
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (!_dragging) return;
        _dragging = false;
        e.Pointer.Capture(null);
        InvalidateVisual();
        e.Handled = true;
    }

    private void UpdateFromX(double x)
    {
        double w = Math.Max(1.0, Bounds.Width - 6.0);
        double t = Math.Clamp((x - 3.0) / w, 0.0, 1.0);
        Value = Minimum + t * (Maximum - Minimum);
    }
}
