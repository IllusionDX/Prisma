using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;
using Prisma.Engine;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Controls;

/// <summary>
/// Live multi-stop gradient preview bar (Ink Studio style) over a checkerboard backdrop
/// so transparent stops read clearly.
/// </summary>
public sealed class GradientBarControl : Control
{
    public static readonly StyledProperty<WorkspaceViewModel?> WorkspaceProperty =
        AvaloniaProperty.Register<GradientBarControl, WorkspaceViewModel?>(nameof(Workspace));

    public static readonly StyledProperty<int> RevisionProperty =
        AvaloniaProperty.Register<GradientBarControl, int>(nameof(Revision));

    private static readonly IBrush CheckerA = new SolidColorBrush(Color.Parse("#3A3A3E"));
    private static readonly IBrush CheckerB = new SolidColorBrush(Color.Parse("#2B2B2F"));
    private static readonly Pen BorderPen = new(new SolidColorBrush(Color.Parse("#55555B")), 1.0);
    private static readonly Pen MarkerOuter = new(new SolidColorBrush(Color.Parse("#18181A")), 1.5);
    private static readonly Pen MarkerInner = new(new SolidColorBrush(Color.Parse("#F0F0F4")), 1.0);

    static GradientBarControl()
    {
        AffectsRender<GradientBarControl>(WorkspaceProperty, RevisionProperty);
    }

    public WorkspaceViewModel? Workspace
    {
        get => GetValue(WorkspaceProperty);
        set => SetValue(WorkspaceProperty, value);
    }

    public int Revision
    {
        get => GetValue(RevisionProperty);
        set => SetValue(RevisionProperty, value);
    }

    public override void Render(DrawingContext context)
    {
        var rect = new Rect(Bounds.Size);
        if (rect.Width <= 2 || rect.Height <= 2) return;

        var inner = rect.Deflate(0.5);
        var clipGeo = new RectangleGeometry(inner, 3.0, 3.0);

        using (context.PushGeometryClip(clipGeo))
        {
            // Checkerboard backdrop for transparency preview
            const double cell = 5.0;
            int cols = (int)Math.Ceiling(inner.Width / cell);
            int rows = (int)Math.Ceiling(inner.Height / cell);
            for (int r = 0; r < rows; r++)
            {
                for (int c = 0; c < cols; c++)
                {
                    context.FillRectangle(
                        ((r + c) & 1) == 0 ? CheckerA : CheckerB,
                        new Rect(inner.X + c * cell, inner.Y + r * cell, cell, cell));
                }
            }

            if (Workspace is { } vm)
            {
                var stops = vm.BuildEffectiveGradientStops();
                bool reverse = vm.GradientReverse;
                var pairs = new (double Offset, Color Color)[stops.Length];
                for (int i = 0; i < stops.Length; i++)
                {
                    var s = stops[i];
                    double offset = Math.Clamp(reverse ? (1.0 - s.Position) : s.Position, 0.0, 1.0);
                    pairs[i] = (offset, Color.FromArgb(s.Color.A, s.Color.R, s.Color.G, s.Color.B));
                }
                Array.Sort(pairs, (a, b) => a.Offset.CompareTo(b.Offset));
                var avStops = new Avalonia.Media.GradientStops();
                foreach (var p in pairs)
                    avStops.Add(new Avalonia.Media.GradientStop(p.Color, p.Offset));

                var brush = new LinearGradientBrush
                {
                    StartPoint = new RelativePoint(0, 0.5, RelativeUnit.Relative),
                    EndPoint = new RelativePoint(1, 0.5, RelativeUnit.Relative),
                    GradientStops = avStops
                };
                context.FillRectangle(brush, inner);

                // Subtle stop position ticks along bottom edge
                for (int i = 0; i < stops.Length; i++)
                {
                    double pos = reverse ? (1.0 - stops[i].Position) : stops[i].Position;
                    double x = inner.X + Math.Clamp(pos, 0.0, 1.0) * inner.Width;
                    var p0 = new Point(x, inner.Bottom - 5);
                    var p1 = new Point(x, inner.Bottom);
                    context.DrawLine(MarkerOuter, p0, p1);
                    context.DrawLine(MarkerInner, p0, p1);
                }
            }
        }

        context.DrawRectangle(null, BorderPen, inner, 3.0, 3.0);
    }
}
