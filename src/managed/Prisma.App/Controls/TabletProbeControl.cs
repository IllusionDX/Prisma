using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;

namespace Prisma.App.Controls;

/// <summary>
/// Live stylus pressure probe bar displaying raw hardware pressure vs curve-mapped output.
/// </summary>
public sealed class TabletProbeControl : Control
{
    private float _rawPressure;
    private float _mappedPressure;

    public TabletProbeControl()
    {
        Height = 26;
        ClipToBounds = true;
    }

    public void UpdatePressure(float raw, float mapped)
    {
        raw = Math.Clamp(raw, 0f, 1f);
        mapped = Math.Clamp(mapped, 0f, 1f);
        if (MathF.Abs(raw - _rawPressure) < 0.002f && MathF.Abs(mapped - _mappedPressure) < 0.002f)
            return;
        _rawPressure = raw;
        _mappedPressure = mapped;
        InvalidateVisual();
    }

    private Color ResolveColor(string key, Color fallback)
    {
        if (this.TryFindResource(key, ActualThemeVariant, out var val) && val is Color c)
            return c;
        return fallback;
    }

    public override void Render(DrawingContext context)
    {
        var bg = ResolveColor("Color.InputBg", Color.Parse("#161616"));
        var border = ResolveColor("Color.InputBorder", Color.Parse("#363636"));
        var accent = ResolveColor("Color.Accent", Color.Parse("#5B8DD6"));
        var muted = ResolveColor("Color.Muted", Color.Parse("#8A8A8A"));

        double w = Math.Max(0, Bounds.Width);
        double h = Math.Max(0, Bounds.Height);
        var outer = new RoundedRect(new Rect(0.5, 0.5, Math.Max(0, w - 1), Math.Max(0, h - 1)), 3);
        context.DrawRectangle(new SolidColorBrush(bg), new Pen(new SolidColorBrush(border), 1), outer);

        double innerW = Math.Max(0, w - 4);
        // Top bar: raw pressure (muted)
        if (_rawPressure > 0.001f)
        {
            context.FillRectangle(
                new SolidColorBrush(Color.FromArgb(130, muted.R, muted.G, muted.B)),
                new Rect(2, 3, innerW * _rawPressure, 7));
        }

        // Bottom bar: curve-mapped pressure (accent)
        if (_mappedPressure > 0.001f)
        {
            context.FillRectangle(
                new SolidColorBrush(accent),
                new Rect(2, 13, innerW * _mappedPressure, 10));
        }
    }
}
