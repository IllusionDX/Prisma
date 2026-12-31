using Avalonia;
using Avalonia.Controls;
using Avalonia.Data;
using Avalonia.Input;
using Avalonia.Media;

namespace Prisma.App.Controls;

/// <summary>
/// Clip Studio Paint 4-step Antialias segmented selector (None / Weak / Middle / Strong).
/// </summary>
public sealed class AntialiasStripControl : Control
{
    public static readonly StyledProperty<int> LevelProperty =
        AvaloniaProperty.Register<AntialiasStripControl, int>(
            nameof(Level), 2, defaultBindingMode: BindingMode.TwoWay);

    private static readonly IBrush Bg = new SolidColorBrush(Color.Parse("#161616"));
    private static readonly IBrush HoverBg = new SolidColorBrush(Color.Parse("#2B2B2B"));
    private static readonly IBrush SelectedBg = new SolidColorBrush(Color.Parse("#2C466D"));
    private static readonly Pen BorderPen = new(new SolidColorBrush(Color.Parse("#323232")), 1.0);
    private static readonly Pen DividerPen = new(new SolidColorBrush(Color.Parse("#2A2A2A")), 1.0);

    private int _hover = -1;

    static AntialiasStripControl()
    {
        AffectsRender<AntialiasStripControl>(LevelProperty);
    }

    public AntialiasStripControl()
    {
        Height = 20;
        Cursor = new Cursor(StandardCursorType.Hand);
    }

    public int Level { get => GetValue(LevelProperty); set => SetValue(LevelProperty, value); }

    public override void Render(DrawingContext context)
    {
        double w = Bounds.Width;
        double h = Bounds.Height;
        if (w <= 8 || h <= 4) return;

        var outer = new RoundedRect(new Rect(0.5, 0.5, w - 1, h - 1), 2);
        context.DrawRectangle(Bg, BorderPen, outer);

        double cellW = (w - 2) / 4.0;
        using (context.PushClip(outer))
        {
            for (int i = 0; i < 4; i++)
            {
                var cell = new Rect(1 + i * cellW, 1, cellW, h - 2);
                if (i == Level)
                    context.FillRectangle(SelectedBg, cell);
                else if (i == _hover)
                    context.FillRectangle(HoverBg, cell);

                if (i > 0)
                    context.DrawLine(DividerPen, new Point(cell.X, 1), new Point(cell.X, h - 1));

                // Draw visual cue: 0 = crisp pixelated square, 1..3 = progressively softer circles
                var center = new Point(cell.X + cell.Width * 0.5, cell.Y + cell.Height * 0.5);
                if (i == 0)
                {
                    context.FillRectangle(Brushes.LightGray, new Rect(center.X - 4, center.Y - 4, 8, 8));
                }
                else
                {
                    double haloR = 4.2 + i * 1.1;
                    byte haloA = (byte)(35 + i * 22);
                    context.DrawEllipse(new SolidColorBrush(Color.FromArgb(haloA, 220, 220, 220)), null, center, haloR, haloR);
                    context.DrawEllipse(Brushes.LightGray, null, center, 3.6 - i * 0.35, 3.6 - i * 0.35);
                }
            }
        }
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        int idx = Math.Clamp((int)(e.GetPosition(this).X / Math.Max(1.0, Bounds.Width / 4.0)), 0, 3);
        if (idx != _hover) { _hover = idx; InvalidateVisual(); }
    }

    protected override void OnPointerExited(PointerEventArgs e)
    {
        base.OnPointerExited(e);
        if (_hover != -1) { _hover = -1; InvalidateVisual(); }
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (!e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
        Level = Math.Clamp((int)(e.GetPosition(this).X / Math.Max(1.0, Bounds.Width / 4.0)), 0, 3);
        e.Handled = true;
    }
}
