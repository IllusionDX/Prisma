using System.Globalization;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Data;
using Avalonia.Input;
using Avalonia.Media;

namespace Prisma.App.Controls;

/// <summary>
/// Clip Studio Paint / Ink Studio-style Brush Size preset dot grid.
/// Click any circle to snap brush diameter immediately.
/// </summary>
public sealed class BrushSizeGridControl : Control
{
    public static readonly StyledProperty<double> SelectedSizeProperty =
        AvaloniaProperty.Register<BrushSizeGridControl, double>(
            nameof(SelectedSize), 24.0, defaultBindingMode: BindingMode.TwoWay);

    private static readonly double[] Sizes =
        [1, 2, 4, 7, 10, 14, 20, 28, 40, 60, 90, 140, 200, 300, 400];

    private const int Columns = 5;
    private const double CellHeight = 32.0;

    private static readonly IBrush HoverBg = new SolidColorBrush(Color.Parse("#2B2B2B"));
    private static readonly IBrush SelectedBg = new SolidColorBrush(Color.Parse("#2C466D"));
    private static readonly Pen SelectedBorder = new(new SolidColorBrush(Color.Parse("#5B8DD6")), 1.0);
    private static readonly IBrush DotBrush = new SolidColorBrush(Color.Parse("#DFDFDF"));
    private static readonly IBrush LabelBrush = new SolidColorBrush(Color.Parse("#8A8A8A"));
    private static readonly IBrush SelectedLabelBrush = new SolidColorBrush(Color.Parse("#ECECEC"));
    private static readonly Typeface UiTypeface = new("Inter, Segoe UI, sans-serif");

    private int _hoverIndex = -1;

    static BrushSizeGridControl()
    {
        AffectsRender<BrushSizeGridControl>(SelectedSizeProperty);
    }

    public BrushSizeGridControl()
    {
        Cursor = new Cursor(StandardCursorType.Hand);
        int rows = (Sizes.Length + Columns - 1) / Columns;
        MinHeight = rows * CellHeight;
    }

    public double SelectedSize
    {
        get => GetValue(SelectedSizeProperty);
        set => SetValue(SelectedSizeProperty, value);
    }

    public override void Render(DrawingContext context)
    {
        double w = Bounds.Width;
        if (w <= 10) return;

        double cellW = w / Columns;
        for (int i = 0; i < Sizes.Length; i++)
        {
            int col = i % Columns;
            int row = i / Columns;
            var rect = new Rect(col * cellW + 1, row * CellHeight + 1, cellW - 2, CellHeight - 2);
            double sz = Sizes[i];
            bool selected = Math.Abs(SelectedSize - sz) < 0.6;

            if (selected)
                context.DrawRectangle(SelectedBg, SelectedBorder, new RoundedRect(rect, 2));
            else if (i == _hoverIndex)
                context.DrawRectangle(HoverBg, null, new RoundedRect(rect, 2));

            // Proportional dot radius (log-scaled like CSP so 1px is tiny and 400px fills the cell)
            double norm = Math.Log(sz + 1.0) / Math.Log(401.0);
            double radius = Math.Clamp(0.8 + norm * 7.8, 0.9, 8.8);
            var dotCenter = new Point(rect.X + rect.Width * 0.5, rect.Y + 10.5);
            context.DrawEllipse(DotBrush, null, dotCenter, radius, radius);

            string txt = sz.ToString("0", CultureInfo.InvariantCulture);
            var ft = new FormattedText(txt, CultureInfo.InvariantCulture, FlowDirection.LeftToRight,
                UiTypeface, 9.5, selected ? SelectedLabelBrush : LabelBrush);
            context.DrawText(ft, new Point(rect.X + (rect.Width - ft.Width) * 0.5, rect.Bottom - ft.Height - 1));
        }
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        int idx = HitTestCell(e.GetPosition(this));
        if (idx != _hoverIndex)
        {
            _hoverIndex = idx;
            InvalidateVisual();
        }
    }

    protected override void OnPointerExited(PointerEventArgs e)
    {
        base.OnPointerExited(e);
        if (_hoverIndex != -1)
        {
            _hoverIndex = -1;
            InvalidateVisual();
        }
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (!e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
        int idx = HitTestCell(e.GetPosition(this));
        if (idx >= 0 && idx < Sizes.Length)
        {
            SelectedSize = Sizes[idx];
            e.Handled = true;
        }
    }

    private int HitTestCell(Point p)
    {
        if (Bounds.Width <= 0 || p.X < 0 || p.Y < 0 || p.X >= Bounds.Width) return -1;
        int col = (int)(p.X / (Bounds.Width / Columns));
        int row = (int)(p.Y / CellHeight);
        int idx = row * Columns + col;
        return idx >= 0 && idx < Sizes.Length ? idx : -1;
    }
}
