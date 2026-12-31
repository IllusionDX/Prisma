using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Documents;
using Avalonia.Media;

namespace Prisma.App.Controls;

public enum PrismaIconKind
{
    Pen,
    Pencil,
    Brush,
    Airbrush,
    Eraser,
    Fill,
    Gradient,
    MagicFill,
    Eyedropper,
    Hand,
    SelectRect,
    SelectLasso,
    SelectWand,
    Liquify,
    Star,
    Plus,
    Trash,
    Clip,
    Lock,
    AlphaLock,
    Adjustment,
    Copy,
    MergeDown,
    Reference,
    LayerMask,
    Eye,
    EyeOff,
    ZoomIn,
    ZoomOut,
    Fit,
    RotateLeft,
    RotateRight,
    RotateReset,
    FlipHorizontal,
    FlipVertical,
    Undo,
    Redo,
    ChevronUp,
    ChevronDown,
    ChevronRight,
    Folder,
    FolderPlus,
    Swap,
    Sliders,
    Wrench,
    Monitor,
    Tablet,
    Gauge,
    User,
    Palette
}

/// <summary>
/// Crisp 24x24 Lucide stroke vector icon ported from src/ui/icons/*.svg.
/// Inherits Foreground from its parent button or control.
/// </summary>
public sealed class PrismaIcon : Control
{
    public static readonly StyledProperty<PrismaIconKind> KindProperty =
        AvaloniaProperty.Register<PrismaIcon, PrismaIconKind>(nameof(Kind));

    public static readonly StyledProperty<double> SizeProperty =
        AvaloniaProperty.Register<PrismaIcon, double>(nameof(Size), 16.0);

    public static readonly StyledProperty<double> StrokeThicknessProperty =
        AvaloniaProperty.Register<PrismaIcon, double>(nameof(StrokeThickness), 1.85);

    private static readonly Dictionary<PrismaIconKind, Geometry[]> GeometryCache = BuildCache();

    static PrismaIcon()
    {
        AffectsRender<PrismaIcon>(KindProperty, SizeProperty, StrokeThicknessProperty, TextElement.ForegroundProperty);
        AffectsMeasure<PrismaIcon>(SizeProperty);
    }

    public PrismaIconKind Kind
    {
        get => GetValue(KindProperty);
        set => SetValue(KindProperty, value);
    }

    public double Size
    {
        get => GetValue(SizeProperty);
        set => SetValue(SizeProperty, value);
    }

    public double StrokeThickness
    {
        get => GetValue(StrokeThicknessProperty);
        set => SetValue(StrokeThicknessProperty, value);
    }

    protected override Size MeasureOverride(Size availableSize) => new(Size, Size);

    public override void Render(DrawingContext context)
    {
        if (!GeometryCache.TryGetValue(Kind, out var geometries)) return;

        IBrush brush = TextElement.GetForeground(this) ?? Brushes.LightGray;
        double scale = Math.Min(Bounds.Width, Bounds.Height) / 24.0;
        if (scale <= 0) return;

        double offsetX = (Bounds.Width - 24.0 * scale) * 0.5;
        double offsetY = (Bounds.Height - 24.0 * scale) * 0.5;

        var pen = new Pen(brush, StrokeThickness, lineCap: PenLineCap.Round, lineJoin: PenLineJoin.Round);
        using (context.PushTransform(Matrix.CreateScale(scale, scale) * Matrix.CreateTranslation(offsetX, offsetY)))
        {
            foreach (var geo in geometries)
                context.DrawGeometry(null, pen, geo);
        }
    }

    private static Geometry[] Parse(params string[] paths) =>
        paths.Select(Geometry.Parse).ToArray();

    private static Dictionary<PrismaIconKind, Geometry[]> BuildCache() => new()
    {
        // Rotate View Left (CCW)
        [PrismaIconKind.RotateLeft] = Parse(
            "M3 12a9 9 0 1 0 3-6.7L3 8",
            "M3 3v5h5"),

        // Rotate View Right (CW)
        [PrismaIconKind.RotateRight] = Parse(
            "M21 12a9 9 0 1 1-3-6.7L21 8",
            "M21 3v5h-5"),

        // Reset Rotation (clock/compass 0°)
        [PrismaIconKind.RotateReset] = Parse(
            "M12 22a10 10 0 1 0 0-20 10 10 0 0 0 0 20z",
            "M12 6v6l4 2"),

        // Flip View Horizontal (CSP mirror arrows around vertical axis)
        [PrismaIconKind.FlipHorizontal] = Parse(
            "M12 3v18",
            "M8 6l-5 6 5 6V6z",
            "M16 6l5 6-5 6V6z"),

        // Flip View Vertical (CSP mirror arrows around horizontal axis)
        [PrismaIconKind.FlipVertical] = Parse(
            "M3 12h18",
            "M6 8l6-5 6 5H6z",
            "M6 16l6 5 6-5H6z"),

        // Magic Wand selection tool (wand + sparkles)
        [PrismaIconKind.SelectWand] = Parse(
            "M15 4V2",
            "M15 16v-2",
            "M8 9h2",
            "M20 9h2",
            "M17.8 11.8L19 13",
            "M15 9h0",
            "M17.8 6.2L19 5",
            "M3 21l9-9",
            "M12.2 6.2L11 5"),

        // Lock Layer (padlock)
        [PrismaIconKind.Lock] = Parse(
            "M7 11V7a5 5 0 0 1 10 0v4",
            "M5 11h14a2 2 0 0 1 2 2v7a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-7a2 2 0 0 1 2-2z"),

        // Lock Transparent Pixels / Alpha Lock (checkerboard + mini padlock)
        [PrismaIconKind.AlphaLock] = Parse(
            "M3 3h5v5H3z",
            "M13 3h5v5h-5z",
            "M8 8h5v5H8z",
            "M14 15v-2a3 3 0 0 1 6 0v2",
            "M13 15h8v6h-8z"),

        // Correction / Adjustment Layer (half-contrast circle, CSP / Photoshop style)
        [PrismaIconKind.Adjustment] = Parse(
            "M12 3a9 9 0 1 0 0 18a9 9 0 1 0 0-18z",
            "M12 3v18",
            "M12 7l5 5",
            "M12 12l4 4",
            "M12 16l2 2"),

        // Duplicate Layer (overlapping sheets)
        [PrismaIconKind.Copy] = Parse(
            "M9 9h10a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H9a2 2 0 0 1-2-2V11a2 2 0 0 1 2-2z",
            "M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"),

        // Merge Down (arrow down onto layer bar)
        [PrismaIconKind.MergeDown] = Parse(
            "M12 3v12",
            "M8 11l4 4 4-4",
            "M4 19h16"),

        // Reference Layer (lighthouse beacon, CSP style)
        [PrismaIconKind.Reference] = Parse(
            "M12 3l3 3v3H9V6l3-3z",
            "M9 9l-2 12h10L15 9",
            "M5 21h14",
            "M3 7h2",
            "M19 7h2"),

        // Layer Mask (rectangle with centered circle, CSP / Photoshop style)
        [PrismaIconKind.LayerMask] = Parse(
            "M4 4h16a1 1 0 0 1 1 1v14a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V5a1 1 0 0 1 1-1z",
            "M12 8a4 4 0 1 0 0 8a4 4 0 1 0 0-8z"),

        // Gradient Tool (frame with graduated density bars)
        [PrismaIconKind.Gradient] = Parse(
            "M3 4h18v16H3z",
            "M7 4v16",
            "M10 4v16",
            "M14 4v16"),

        // Magic Fill Brush (brush + sparkles, Moko style)
        [PrismaIconKind.MagicFill] = Parse(
            "M15 4l5 5-9.5 9.5c-1.1 1.1-2.6 1.5-4.1 1.2L3 20l.3-3.4c-.3-1.5.1-3 1.2-4.1L15 4z",
            "M12.5 6.5l5 5",
            "M5 3v4",
            "M3 5h4",
            "M19 15v4",
            "M17 17h4"),

        // Fountain pen nib (Clip Studio Pen tool)
        [PrismaIconKind.Pen] = Parse(
            "M12 19l7-7 3 3-7 7-3-3z",
            "M18 13l-1.5-7.5L2 2l3.5 14.5L13 18l5-5z",
            "M2 2l7.586 7.586",
            "M11 11m-2 0a2 2 0 1 0 4 0a2 2 0 1 0 -4 0"),

        // src/ui/icons/pencil-line.svg
        [PrismaIconKind.Pencil] = Parse(
            "M13 21h8",
            "M15 5l4 4",
            "M21.174 6.812a1 1 0 0 0-3.986-3.987L3.842 16.174a2 2 0 0 0-.5.83l-1.321 4.352a.5.5 0 0 0 .623.622l4.353-1.32a2 2 0 0 0 .83-.497z"),

        // src/ui/icons/brush.svg
        [PrismaIconKind.Brush] = Parse(
            "M11 10l3 3",
            "M6.5 21A3.5 3.5 0 1 0 3 17.5a2.62 2.62 0 0 1-.708 1.792A1 1 0 0 0 3 21z",
            "M9.969 17.031L21.378 5.624a1 1 0 0 0-3.002-3.002L6.967 14.031"),

        // src/ui/icons/eraser.svg
        [PrismaIconKind.Eraser] = Parse(
            "M21 21H8a2 2 0 0 1-1.42-.587l-3.994-3.999a2 2 0 0 1 0-2.828l10-10a2 2 0 0 1 2.829 0l5.999 6a2 2 0 0 1 0 2.828L12.834 21",
            "M5.082 11.09l8.828 8.828"),

        // src/ui/icons/paint-bucket.svg
        [PrismaIconKind.Fill] = Parse(
            "M11 7L6 2",
            "M18.992 12H2.041",
            "M21.145 18.38A3.34 3.34 0 0 1 20 16.5a3.3 3.3 0 0 1-1.145 1.88c-.575.46-.855 1.02-.855 1.595A2 2 0 0 0 20 22a2 2 0 0 0 2-2.025c0-.58-.285-1.13-.855-1.595",
            "M8.5 4.5l2.148-2.148a1.205 1.205 0 0 1 1.704 0l7.296 7.296a1.205 1.205 0 0 1 0 1.704l-7.592 7.592a3.615 3.615 0 0 1-5.112 0l-3.888-3.888a3.615 3.615 0 0 1 0-5.112L5.67 7.33"),

        // src/ui/icons/pipette.svg
        [PrismaIconKind.Eyedropper] = Parse(
            "M12 9l-8.414 8.414A2 2 0 0 0 3 18.828v1.344a2 2 0 0 1-.586 1.414A2 2 0 0 1 3.828 21h1.344a2 2 0 0 0 1.414-.586L15 12",
            "M18 9l.4.4a1 1 0 1 1-3 3l-3.8-3.8a1 1 0 1 1 3-3l.4.4 3.4-3.4a1 1 0 1 1 3 3z",
            "M2 22l.414-.414"),

        // Lucide hand (pan tool)
        [PrismaIconKind.Hand] = Parse(
            "M18 11V6a2 2 0 0 0-4 0v0",
            "M14 10V4a2 2 0 0 0-4 0v2",
            "M10 10.5V6a2 2 0 0 0-4 0v8",
            "M18 8a2 2 0 1 1 4 0v6a8 8 0 0 1-8 8h-2c-2.8 0-4.5-.86-5.99-2.34l-3.6-3.6a2 2 0 0 1 2.83-2.82L7 15"),

        // src/ui/icons/plus.svg
        [PrismaIconKind.Plus] = Parse("M5 12h14", "M12 5v14"),

        // src/ui/icons/trash.svg
        [PrismaIconKind.Trash] = Parse(
            "M10 11v6", "M14 11v6",
            "M19 6v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6",
            "M3 6h18",
            "M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2"),

        // src/ui/icons/layers-intersect.svg
        [PrismaIconKind.Clip] = Parse(
            "M8 6a2 2 0 0 1 2-2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2h-8a2 2 0 0 1-2-2z",
            "M4 10a2 2 0 0 1 2-2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2z"),

        // src/ui/icons/eye.svg
        [PrismaIconKind.Eye] = Parse(
            "M2.062 12.348a1 1 0 0 1 0-.696 10.75 10.75 0 0 1 19.876 0 1 1 0 0 1 0 .696 10.75 10.75 0 0 1-19.876 0",
            "M12 12m-3 0a3 3 0 1 0 6 0a3 3 0 1 0 -6 0"),

        // src/ui/icons/eye-off.svg
        [PrismaIconKind.EyeOff] = Parse(
            "M10.733 5.076a10.744 10.744 0 0 1 11.205 6.575 1 1 0 0 1 0 .696 10.747 10.747 0 0 1-1.444 2.49",
            "M14.084 14.158a3 3 0 0 1-4.242-4.242",
            "M17.479 17.499a10.75 10.75 0 0 1-15.417-5.151 1 1 0 0 1 0-.696 10.75 10.75 0 0 1 4.446-5.143",
            "M2 2l20 20"),

        // src/ui/icons/zoom-in.svg
        [PrismaIconKind.ZoomIn] = Parse(
            "M11 11m-8 0a8 8 0 1 0 16 0a8 8 0 1 0 -16 0",
            "M21 21l-4.35-4.35", "M11 8v6", "M8 11h6"),

        // src/ui/icons/zoom-out.svg
        [PrismaIconKind.ZoomOut] = Parse(
            "M11 11m-8 0a8 8 0 1 0 16 0a8 8 0 1 0 -16 0",
            "M21 21l-4.35-4.35", "M8 11h6"),

        // src/ui/icons/maximize.svg
        [PrismaIconKind.Fit] = Parse(
            "M8 3H5a2 2 0 0 0-2 2v3",
            "M21 8V5a2 2 0 0 0-2-2h-3",
            "M3 16v3a2 2 0 0 0 2 2h3",
            "M16 21h3a2 2 0 0 0 2-2v-3"),

        // src/ui/icons/undo-2.svg & mirrored redo
        [PrismaIconKind.Undo] = Parse(
            "M9 14L4 9l5-5",
            "M4 9h10.5a5.5 5.5 0 0 1 5.5 5.5a5.5 5.5 0 0 1-5.5 5.5H11"),

        [PrismaIconKind.Redo] = Parse(
            "M15 14l5-5-5-5",
            "M20 9H9.5A5.5 5.5 0 0 0 4 14.5A5.5 5.5 0 0 0 9.5 20H13"),

        [PrismaIconKind.ChevronUp] = Parse("M18 15l-6-6-6 6"),
        [PrismaIconKind.ChevronDown] = Parse("M6 9l6 6 6-6"),
        [PrismaIconKind.ChevronRight] = Parse("M9 18l6-6-6-6"),

        [PrismaIconKind.Folder] = Parse(
            "M4 20h16a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.93a2 2 0 0 1-1.66-.9l-.82-1.2A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13c0 1.1.9 2 2 2Z"),

        [PrismaIconKind.FolderPlus] = Parse(
            "M4 20h16a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.93a2 2 0 0 1-1.66-.9l-.82-1.2A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13c0 1.1.9 2 2 2Z",
            "M12 10v6", "M9 13h6"),

        [PrismaIconKind.Swap] = Parse(
            "M16 3l4 4-4 4", "M20 7H4",
            "M8 21l-4-4 4-4", "M4 17h16"),

        // src/ui/icons/sliders-horizontal.svg
        [PrismaIconKind.Sliders] = Parse(
            "M21 4h-7", "M10 4H3", "M21 12h-9", "M8 12H3",
            "M21 20h-5", "M12 20H3", "M14 2v4", "M8 10v4", "M16 18v4"),

        // src/ui/icons/wrench.svg
        [PrismaIconKind.Wrench] = Parse(
            "M14.7 6.3a1 1 0 0 0 0 1.4l1.6 1.6a1 1 0 0 0 1.4 0l3.106-3.105c.32-.322.863-.22.983.218a6 6 0 0 1-8.259 7.057l-7.91 7.91a1 1 0 0 1-2.999-3l7.91-7.91a6 6 0 0 1 7.057-8.259c.438.12.54.662.219.984z"),

        [PrismaIconKind.Monitor] = Parse(
            "M4 4h16a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2Z",
            "M8 21h8", "M12 17v4"),

        [PrismaIconKind.Tablet] = Parse(
            "M4 5a2 2 0 0 1 2-2h12a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V5Z",
            "M12 18h.01"),

        [PrismaIconKind.Gauge] = Parse(
            "M12 14l4-4",
            "M3.34 19a10 10 0 1 1 17.32 0"),

        [PrismaIconKind.User] = Parse(
            "M19 21v-2a4 4 0 0 0-4-4H9a4 4 0 0 0-4 4v2",
            "M12 11a4 4 0 1 0 0-8a4 4 0 0 0 0 8Z"),

        [PrismaIconKind.Palette] = Parse(
            "M12 22a10 10 0 1 1 10-10c0 2.2-1.8 3.5-3.5 3.5h-1.8a1.7 1.7 0 0 0-1.7 1.7c0 .4.15.8.4 1.1c.28.32.4.7.4 1.1A2.6 2.6 0 0 1 13.2 22H12Z",
            "M7.5 11.5h.01", "M10.5 7.5h.01", "M15.5 7.5h.01", "M17.5 11.5h.01"),

        // Dashed marquee rectangle
        [PrismaIconKind.SelectRect] = Parse(
            "M5 3a2 2 0 0 0-2 2",
            "M19 3a2 2 0 0 1 2 2",
            "M21 19a2 2 0 0 1-2 2",
            "M5 21a2 2 0 0 1-2-2",
            "M9 3h1", "M9 21h1", "M14 3h1", "M14 21h1",
            "M3 9v1", "M21 9v1", "M3 14v1", "M21 14v1"),

        // Freehand lasso loop
        [PrismaIconKind.SelectLasso] = Parse(
            "M7 22a5 5 0 0 1-2-4",
            "M3.3 14A6.8 6.8 0 0 1 2 10c0-4.4 4.5-8 10-8s10 3.6 10 8-4.5 8-10 8a12 12 0 0 1-5-1",
            "M5 18a2 2 0 1 0 0-4 2 2 0 0 0 0 4Z"),

        // Airbrush spray cone
        [PrismaIconKind.Airbrush] = Parse(
            "M3 3h.01", "M7 5h.01", "M11 7h.01", "M3 7h.01", "M7 9h.01", "M3 11h.01",
            "M15 5h4v4h-4Z",
            "M19 9l2 2v10a1 1 0 0 1-1 1h-6a1 1 0 0 1-1-1V11l2-2"),

        // Liquify swirl/droplet
        [PrismaIconKind.Liquify] = Parse(
            "M12 2.69l5.66 5.66a8 8 0 1 1-11.31 0z",
            "M9.5 14.5c1 1.2 3.5 1.2 4.5 0s.5-3-1.5-3.5"),

        // Favorite star
        [PrismaIconKind.Star] = Parse(
            "M12 2l3.09 6.26L22 9.27l-5 4.87 1.18 6.88L12 17.77l-6.18 3.25L7 14.14 2 9.27l6.91-1.01L12 2z")
    };
}
