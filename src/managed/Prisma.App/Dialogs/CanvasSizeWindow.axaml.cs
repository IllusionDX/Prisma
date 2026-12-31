using System.Globalization;
using Avalonia.Controls;
using Avalonia.Interactivity;

namespace Prisma.App.Dialogs;

public sealed record CanvasSizeResult(int WidthPx, int HeightPx, int OffsetX, int OffsetY);

public partial class CanvasSizeWindow : Window
{
    private readonly int _origW;
    private readonly int _origH;
    private readonly double _dpi;
    private readonly Button[] _anchorButtons;

    private int _widthPx;
    private int _heightPx;
    private int _anchorX = 1; // 0=Left, 1=Center, 2=Right
    private int _anchorY = 1; // 0=Top, 1=Middle, 2=Bottom
    private int _unitIndex;   // 0=px, 1=mm, 2=cm, 3=in
    private bool _syncing;

    private static readonly string[] Units = ["px", "mm", "cm", "in"];

    public CanvasSizeWindow() : this(1500, 1500, 300.0) { }

    public CanvasSizeWindow(int currentW, int currentH, double currentDpi)
    {
        InitializeComponent();
        _origW = Math.Max(1, currentW);
        _origH = Math.Max(1, currentH);
        _dpi = currentDpi > 0 ? currentDpi : 300.0;
        _widthPx = _origW;
        _heightPx = _origH;

        _anchorButtons =
        [
            Anchor00, Anchor10, Anchor20,
            Anchor01, Anchor11, Anchor21,
            Anchor02, Anchor12, Anchor22
        ];

        _syncing = true;
        UnitBox.ItemsSource = Units;
        UnitBox.SelectedIndex = 0;
        _syncing = false;

        RefreshFields();
        UpdateAnchorHighlight();
    }

    private double PxToUnit(int px) => _unitIndex switch
    {
        1 => px * 25.4 / _dpi,
        2 => px * 2.54 / _dpi,
        3 => px / _dpi,
        _ => px
    };

    private int UnitToPx(double value) => _unitIndex switch
    {
        1 => Math.Clamp((int)Math.Round(value * _dpi / 25.4), 1, 16384),
        2 => Math.Clamp((int)Math.Round(value * _dpi / 2.54), 1, 16384),
        3 => Math.Clamp((int)Math.Round(value * _dpi), 1, 16384),
        _ => Math.Clamp((int)Math.Round(value), 1, 16384)
    };

    private string FormatDim(int px) =>
        _unitIndex == 0
            ? px.ToString(CultureInfo.InvariantCulture)
            : PxToUnit(px).ToString("0.00", CultureInfo.InvariantCulture);

    private void RefreshFields()
    {
        _syncing = true;
        WidthBox.Text = FormatDim(_widthPx);
        HeightBox.Text = FormatDim(_heightPx);
        _syncing = false;
    }

    private void UpdateAnchorHighlight()
    {
        int active = _anchorY * 3 + _anchorX;
        for (int i = 0; i < _anchorButtons.Length; i++)
        {
            _anchorButtons[i].Classes.Set("selected", i == active);
        }
    }

    private static bool TryParsePositive(string? text, out double val)
    {
        val = 0;
        if (string.IsNullOrWhiteSpace(text)) return false;
        return double.TryParse(text.Trim().Replace(',', '.'), NumberStyles.Float, CultureInfo.InvariantCulture, out val)
               && val > 0;
    }

    private void OnWidthLostFocus(object? sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        if (TryParsePositive(WidthBox.Text, out double v))
            _widthPx = UnitToPx(v);
        RefreshFields();
    }

    private void OnHeightLostFocus(object? sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        if (TryParsePositive(HeightBox.Text, out double v))
            _heightPx = UnitToPx(v);
        RefreshFields();
    }

    private void OnUnitChanged(object? sender, SelectionChangedEventArgs e)
    {
        if (_syncing) return;
        _unitIndex = Math.Clamp(UnitBox.SelectedIndex, 0, Units.Length - 1);
        RefreshFields();
    }

    private void OnAnchorClick(object? sender, RoutedEventArgs e)
    {
        if (sender is Button btn && btn.Tag is string tag)
        {
            var parts = tag.Split(',');
            if (parts.Length == 2 &&
                int.TryParse(parts[0], out int ax) &&
                int.TryParse(parts[1], out int ay))
            {
                _anchorX = Math.Clamp(ax, 0, 2);
                _anchorY = Math.Clamp(ay, 0, 2);
                UpdateAnchorHighlight();
            }
        }
    }

    private void OnReset(object? sender, RoutedEventArgs e)
    {
        _widthPx = _origW;
        _heightPx = _origH;
        _anchorX = 1;
        _anchorY = 1;
        RefreshFields();
        UpdateAnchorHighlight();
    }

    private void OnCancel(object? sender, RoutedEventArgs e) => Close(null);

    private void OnOk(object? sender, RoutedEventArgs e)
    {
        int offsetX = _anchorX switch
        {
            0 => 0,
            1 => (_widthPx - _origW) / 2,
            _ => _widthPx - _origW
        };
        int offsetY = _anchorY switch
        {
            0 => 0,
            1 => (_heightPx - _origH) / 2,
            _ => _heightPx - _origH
        };
        Close(new CanvasSizeResult(_widthPx, _heightPx, offsetX, offsetY));
    }
}
