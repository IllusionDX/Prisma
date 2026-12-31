using System.Globalization;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;

namespace Prisma.App.Controls;

/// <summary>
/// Clip Studio / Ink Studio-style variable-width S-curve stroke preview.
/// Supports both compact row preview and CSP's split light/dark banner preview.
/// </summary>
public sealed class StrokePreviewControl : Control
{
    public static readonly StyledProperty<double> StrokeSizeProperty =
        AvaloniaProperty.Register<StrokePreviewControl, double>(nameof(StrokeSize), 16.0);

    public static readonly StyledProperty<double> HardnessProperty =
        AvaloniaProperty.Register<StrokePreviewControl, double>(nameof(Hardness), 1.0);

    public static readonly StyledProperty<double> StrokeOpacityProperty =
        AvaloniaProperty.Register<StrokePreviewControl, double>(nameof(StrokeOpacity), 1.0);

    public static readonly StyledProperty<bool> PressureTaperProperty =
        AvaloniaProperty.Register<StrokePreviewControl, bool>(nameof(PressureTaper), true);

    public static readonly StyledProperty<double> MinSizeFractionProperty =
        AvaloniaProperty.Register<StrokePreviewControl, double>(nameof(MinSizeFraction), 0.0);

    public static readonly StyledProperty<bool> ShowFrameProperty =
        AvaloniaProperty.Register<StrokePreviewControl, bool>(nameof(ShowFrame), false);

    public static readonly StyledProperty<bool> SplitBackdropProperty =
        AvaloniaProperty.Register<StrokePreviewControl, bool>(nameof(SplitBackdrop), false);

    public static readonly StyledProperty<string?> SubToolLabelProperty =
        AvaloniaProperty.Register<StrokePreviewControl, string?>(nameof(SubToolLabel));

    private static readonly IBrush FrameBg = new SolidColorBrush(Color.Parse("#161616"));
    private static readonly IBrush LightHalfBg = new SolidColorBrush(Color.Parse("#B4B4B4"));
    private static readonly IBrush DarkHalfBg = new SolidColorBrush(Color.Parse("#444444"));
    private static readonly IBrush LabelBadgeBg = new SolidColorBrush(Color.FromArgb(145, 32, 32, 32));
    private static readonly IBrush LabelFg = new SolidColorBrush(Color.Parse("#E6E6E6"));
    private static readonly Pen FrameBorder = new(new SolidColorBrush(Color.Parse("#2D2D2D")), 1.0);

    static StrokePreviewControl()
    {
        AffectsRender<StrokePreviewControl>(
            StrokeSizeProperty, HardnessProperty, StrokeOpacityProperty,
            PressureTaperProperty, MinSizeFractionProperty,
            ShowFrameProperty, SplitBackdropProperty, SubToolLabelProperty);
    }

    public double StrokeSize { get => GetValue(StrokeSizeProperty); set => SetValue(StrokeSizeProperty, value); }
    public double Hardness { get => GetValue(HardnessProperty); set => SetValue(HardnessProperty, value); }
    public double StrokeOpacity { get => GetValue(StrokeOpacityProperty); set => SetValue(StrokeOpacityProperty, value); }
    public bool PressureTaper { get => GetValue(PressureTaperProperty); set => SetValue(PressureTaperProperty, value); }
    public double MinSizeFraction { get => GetValue(MinSizeFractionProperty); set => SetValue(MinSizeFractionProperty, value); }
    public bool ShowFrame { get => GetValue(ShowFrameProperty); set => SetValue(ShowFrameProperty, value); }
    public bool SplitBackdrop { get => GetValue(SplitBackdropProperty); set => SetValue(SplitBackdropProperty, value); }
    public string? SubToolLabel { get => GetValue(SubToolLabelProperty); set => SetValue(SubToolLabelProperty, value); }

    public override void Render(DrawingContext context)
    {
        double w = Bounds.Width;
        double h = Bounds.Height;
        if (w <= 8 || h <= 6) return;

        if (SplitBackdrop)
        {
            double half = Math.Floor(w * 0.5);
            context.FillRectangle(LightHalfBg, new Rect(0, 0, half, h));
            context.FillRectangle(DarkHalfBg, new Rect(half, 0, w - half, h));
            if (ShowFrame)
                context.DrawRectangle(null, FrameBorder, new Rect(0.5, 0.5, w - 1, h - 1));
        }
        else if (ShowFrame)
        {
            context.DrawRectangle(FrameBg, FrameBorder, new RoundedRect(new Rect(0.5, 0.5, w - 1, h - 1), 2));
        }

        double padX = SplitBackdrop ? Math.Max(14.0, w * 0.08) : (ShowFrame ? 10.0 : 4.0);
        double usableW = Math.Max(4.0, w - padX * 2.0);
        double midY = h * 0.5;
        double amp = (h - 8.0) * (SplitBackdrop ? 0.27 : 0.28);

        double maxRadius = Math.Clamp(
            Math.Log2(Math.Max(1.0, StrokeSize) + 1.0) * (SplitBackdrop ? 1.35 : 1.15),
            1.2,
            Math.Min(h * 0.30, SplitBackdrop ? 9.5 : 7.5));
        double opacity = Math.Clamp(StrokeOpacity, 0.15, 1.0);
        double hardness = Math.Clamp(Hardness, 0.0, 1.0);
        double minFrac = Math.Clamp(MinSizeFraction, 0.0, 1.0);

        byte inkChannel = SplitBackdrop ? (byte)16 : (byte)232;
        const int steps = 112;

        if (hardness < 0.85)
        {
            byte haloAlpha = (byte)Math.Round(opacity * (1.0 - hardness) * 70.0);
            var haloBrush = new SolidColorBrush(Color.FromArgb(haloAlpha, inkChannel, inkChannel, inkChannel));
            for (int i = 0; i <= steps; i++)
            {
                double t = i / (double)steps;
                double x = padX + t * usableW;
                double y = midY - Math.Sin(t * Math.PI * 2.0) * amp;
                double env = PressureTaper ? Math.Pow(Math.Sin(t * Math.PI), 1.1) : 1.0;
                double frac = PressureTaper ? (minFrac + (1.0 - minFrac) * env) : 1.0;
                double r = Math.Max(0.5, maxRadius * frac * (1.35 - 0.35 * hardness));
                context.DrawEllipse(haloBrush, null, new Point(x, y), r, r);
            }
        }

        byte coreAlpha = (byte)Math.Round(opacity * (0.55 + 0.45 * hardness) * 240.0);
        var coreBrush = new SolidColorBrush(Color.FromArgb(coreAlpha, inkChannel, inkChannel, inkChannel));
        for (int i = 0; i <= steps; i++)
        {
            double t = i / (double)steps;
            double x = padX + t * usableW;
            double y = midY - Math.Sin(t * Math.PI * 2.0) * amp;
            double env = PressureTaper ? Math.Pow(Math.Sin(t * Math.PI), 1.15) : 1.0;
            double frac = PressureTaper ? (minFrac + (1.0 - minFrac) * env) : 1.0;
            double r = Math.Max(0.25, maxRadius * frac);
            context.DrawEllipse(coreBrush, null, new Point(x, y), r, r);
        }

        if (SplitBackdrop && !string.IsNullOrWhiteSpace(SubToolLabel))
        {
            var ft = new FormattedText(
                SubToolLabel,
                CultureInfo.InvariantCulture,
                FlowDirection.LeftToRight,
                new Typeface("Segoe UI", FontStyle.Normal, FontWeight.Normal),
                10.5,
                LabelFg);
            var badgeRect = new Rect(3, 3, ft.Width + 10, ft.Height + 2);
            context.DrawRectangle(LabelBadgeBg, null, new RoundedRect(badgeRect, 2));
            context.DrawText(ft, new Point(8, 4));
        }
    }
}
