using System.Globalization;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Data;
using Avalonia.Input;
using Avalonia.Media;

namespace Prisma.App.Controls;

/// <summary>
/// Ultra-compact 20px Clip Studio / Ink Studio scrubbable value bar:
/// flat 2px radius, #161616 dark track, subtle accent fill with crisp 1px tick line,
/// optional checkerboard backdrop (for Opacity bars), Shift for fine drag, wheel stepping.
/// </summary>
public sealed class ScrubBar : Control
{
    public static readonly StyledProperty<double> MinimumProperty =
        AvaloniaProperty.Register<ScrubBar, double>(nameof(Minimum), 0.0);

    public static readonly StyledProperty<double> MaximumProperty =
        AvaloniaProperty.Register<ScrubBar, double>(nameof(Maximum), 100.0);

    public static readonly StyledProperty<double> ValueProperty =
        AvaloniaProperty.Register<ScrubBar, double>(
            nameof(Value), 0.0, defaultBindingMode: BindingMode.TwoWay);

    public static readonly StyledProperty<double> StepProperty =
        AvaloniaProperty.Register<ScrubBar, double>(nameof(Step), 1.0);

    public static readonly StyledProperty<string> LabelProperty =
        AvaloniaProperty.Register<ScrubBar, string>(nameof(Label), string.Empty);

    public static readonly StyledProperty<string> SuffixProperty =
        AvaloniaProperty.Register<ScrubBar, string>(nameof(Suffix), string.Empty);

    public static readonly StyledProperty<int> DecimalsProperty =
        AvaloniaProperty.Register<ScrubBar, int>(nameof(Decimals), 0);

    public static readonly StyledProperty<bool> ShowCheckerboardProperty =
        AvaloniaProperty.Register<ScrubBar, bool>(nameof(ShowCheckerboard), false);

    private static readonly IBrush TrackBg = new SolidColorBrush(Color.Parse("#161616"));
    private static readonly IBrush TrackHoverBg = new SolidColorBrush(Color.Parse("#1C1C1C"));
    private static readonly IBrush CheckerA = new SolidColorBrush(Color.Parse("#232323"));
    private static readonly IBrush CheckerB = new SolidColorBrush(Color.Parse("#191919"));
    private static readonly IBrush FillBrush = new SolidColorBrush(Color.Parse("#2A4366"));
    private static readonly IBrush FillHoverBrush = new SolidColorBrush(Color.Parse("#33527D"));
    private static readonly IBrush AccentEdge = new SolidColorBrush(Color.Parse("#5B8DD6"));
    private static readonly Pen BorderPen = new(new SolidColorBrush(Color.Parse("#303030")), 1.0);
    private static readonly Pen BorderHoverPen = new(new SolidColorBrush(Color.Parse("#5B8DD6")), 1.0);
    private static readonly IBrush LabelBrush = new SolidColorBrush(Color.Parse("#B0B0B0"));
    private static readonly IBrush ValueBrush = new SolidColorBrush(Color.Parse("#E6E6E6"));
    private static readonly Typeface UiTypeface = new("Inter, Segoe UI, sans-serif");

    private bool _dragging;
    private bool _hovered;
    private double _dragStartX;
    private double _dragStartValue;

    public event Action? EditEnded;

    static ScrubBar()
    {
        AffectsRender<ScrubBar>(
            MinimumProperty, MaximumProperty, ValueProperty,
            LabelProperty, SuffixProperty, DecimalsProperty, ShowCheckerboardProperty);
    }

    public ScrubBar()
    {
        Height = 20;
        Cursor = new Cursor(StandardCursorType.SizeWestEast);
    }

    public double Minimum { get => GetValue(MinimumProperty); set => SetValue(MinimumProperty, value); }
    public double Maximum { get => GetValue(MaximumProperty); set => SetValue(MaximumProperty, value); }
    public double Value { get => GetValue(ValueProperty); set => SetValue(ValueProperty, value); }
    public double Step { get => GetValue(StepProperty); set => SetValue(StepProperty, value); }
    public string Label { get => GetValue(LabelProperty); set => SetValue(LabelProperty, value); }
    public string Suffix { get => GetValue(SuffixProperty); set => SetValue(SuffixProperty, value); }
    public int Decimals { get => GetValue(DecimalsProperty); set => SetValue(DecimalsProperty, value); }
    public bool ShowCheckerboard { get => GetValue(ShowCheckerboardProperty); set => SetValue(ShowCheckerboardProperty, value); }

    public override void Render(DrawingContext context)
    {
        double w = Bounds.Width;
        double h = Bounds.Height;
        if (w <= 2 || h <= 2) return;

        var outer = new RoundedRect(new Rect(0.5, 0.5, w - 1, h - 1), 2.0);
        context.DrawRectangle(_hovered || _dragging ? TrackHoverBg : TrackBg, null, outer);

        double span = Maximum - Minimum;
        double frac = span > 0 ? Math.Clamp((Value - Minimum) / span, 0.0, 1.0) : 0.0;
        double fillW = Math.Round((w - 2) * frac);

        using (context.PushClip(outer))
        {
            if (ShowCheckerboard)
            {
                const double cell = 5.0;
                int cols = (int)Math.Ceiling(w / cell);
                int rows = (int)Math.Ceiling(h / cell);
                for (int r = 0; r < rows; r++)
                    for (int c = 0; c < cols; c++)
                        context.FillRectangle(((r + c) & 1) == 0 ? CheckerA : CheckerB,
                            new Rect(1 + c * cell, 1 + r * cell, cell, cell));
            }

            if (fillW > 0)
            {
                if (ShowCheckerboard)
                {
                    var grad = new LinearGradientBrush
                    {
                        StartPoint = new RelativePoint(0, 0.5, RelativeUnit.Relative),
                        EndPoint = new RelativePoint(1, 0.5, RelativeUnit.Relative),
                        GradientStops =
                        [
                            new GradientStop(Color.Parse("#222A4366"), 0.0),
                            new GradientStop(Color.Parse("#D833527D"), 1.0)
                        ]
                    };
                    context.FillRectangle(grad, new Rect(1, 1, fillW, h - 2));
                }
                else
                {
                    context.FillRectangle(_hovered || _dragging ? FillHoverBrush : FillBrush,
                        new Rect(1, 1, fillW, h - 2));
                }

                if (fillW < w - 2)
                    context.FillRectangle(AccentEdge, new Rect(1 + fillW - 1, 1, 1.25, h - 2));
            }
        }

        context.DrawRectangle(null, _dragging || _hovered ? BorderHoverPen : BorderPen, outer);

        string valueStr = FormatValue(Value);
        var valText = new FormattedText(
            valueStr, CultureInfo.InvariantCulture, FlowDirection.LeftToRight,
            UiTypeface, 10.5, ValueBrush);

        if (string.IsNullOrEmpty(Label))
        {
            context.DrawText(valText, new Point((w - valText.Width) * 0.5, (h - valText.Height) * 0.5));
        }
        else
        {
            var lblText = new FormattedText(
                Label, CultureInfo.InvariantCulture, FlowDirection.LeftToRight,
                UiTypeface, 10.5, LabelBrush);
            context.DrawText(lblText, new Point(6, (h - lblText.Height) * 0.5));
            context.DrawText(valText, new Point(w - valText.Width - 6, (h - valText.Height) * 0.5));
        }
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

        _dragging = true;
        _dragStartX = pt.Position.X;
        e.Pointer.Capture(this);

        if (e.KeyModifiers.HasFlag(KeyModifiers.Shift))
        {
            _dragStartValue = Value;
        }
        else
        {
            SetFromAbsoluteX(pt.Position.X);
            _dragStartValue = Value;
        }

        InvalidateVisual();
        e.Handled = true;
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (!_dragging) return;

        double x = e.GetPosition(this).X;
        if (e.KeyModifiers.HasFlag(KeyModifiers.Shift) && Bounds.Width > 0)
        {
            double deltaFrac = (x - _dragStartX) / Bounds.Width * 0.2;
            ApplyValue(_dragStartValue + deltaFrac * (Maximum - Minimum));
        }
        else
        {
            SetFromAbsoluteX(x);
            _dragStartX = x;
            _dragStartValue = Value;
        }
        e.Handled = true;
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (!_dragging) return;
        _dragging = false;
        e.Pointer.Capture(null);
        InvalidateVisual();
        EditEnded?.Invoke();
        e.Handled = true;
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        base.OnPointerWheelChanged(e);
        double step = Step > 0 ? Step : (Maximum - Minimum) / 50.0;
        ApplyValue(Value + (e.Delta.Y > 0 ? step : -step));
        EditEnded?.Invoke();
        e.Handled = true;
    }

    private void SetFromAbsoluteX(double x)
    {
        double t = Bounds.Width > 0 ? Math.Clamp(x / Bounds.Width, 0.0, 1.0) : 0.0;
        ApplyValue(Minimum + t * (Maximum - Minimum));
    }

    private void ApplyValue(double raw)
    {
        double v = raw;
        if (Step > 0)
            v = Math.Round((v - Minimum) / Step) * Step + Minimum;
        v = Math.Clamp(v, Minimum, Maximum);
        if (Math.Abs(v - Value) > 1e-9)
            Value = v;
    }

    private string FormatValue(double v)
    {
        string num = Decimals <= 0
            ? Math.Round(v).ToString(CultureInfo.InvariantCulture)
            : v.ToString($"F{Decimals}", CultureInfo.InvariantCulture);
        return num + Suffix;
    }
}
