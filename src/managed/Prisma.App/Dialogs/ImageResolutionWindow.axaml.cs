using System.Globalization;
using Avalonia.Controls;
using Avalonia.Interactivity;
using Prisma.Engine;

namespace Prisma.App.Dialogs;

public sealed record ImageResolutionResult(
    int WidthPx,
    int HeightPx,
    double Dpi,
    ResizeInterpolation Interpolation,
    bool ResamplePixels);

public partial class ImageResolutionWindow : Window
{
    private readonly int _origW;
    private readonly int _origH;
    private readonly double _origDpi;

    private int _widthPx;
    private int _heightPx;
    private double _dpi;
    private int _unitIndex; // 0=px, 1=mm, 2=cm, 3=in
    private bool _syncing;

    private static readonly string[] Units = ["px", "mm", "cm", "in"];
    private static readonly int[] DpiPresets = [72, 150, 300, 350, 600];
    private static readonly string[] InterpLabels =
    [
        "High accuracy (Lanczos-3 / Area)",
        "Smooth edges (Bicubic)",
        "Bilinear",
        "Hard edges (Nearest Neighbor)"
    ];
    private static readonly ResizeInterpolation[] InterpValues =
    [
        ResizeInterpolation.Lanczos3,
        ResizeInterpolation.Bicubic,
        ResizeInterpolation.Bilinear,
        ResizeInterpolation.Nearest
    ];

    public ImageResolutionWindow() : this(1500, 1500, 300.0) { }

    public ImageResolutionWindow(int currentW, int currentH, double currentDpi)
    {
        InitializeComponent();
        _origW = Math.Max(1, currentW);
        _origH = Math.Max(1, currentH);
        _origDpi = currentDpi > 0 ? currentDpi : 300.0;
        _widthPx = _origW;
        _heightPx = _origH;
        _dpi = _origDpi;

        _syncing = true;
        InterpBox.ItemsSource = InterpLabels;
        InterpBox.SelectedIndex = 0;

        DpiPresetBox.ItemsSource = DpiPresets.Select(d => d.ToString(CultureInfo.InvariantCulture)).ToArray();
        int presetIdx = Array.IndexOf(DpiPresets, (int)Math.Round(_dpi));
        if (presetIdx >= 0) DpiPresetBox.SelectedIndex = presetIdx;

        UnitBox.ItemsSource = Units;
        UnitBox.SelectedIndex = 0;
        _syncing = false;

        RefreshFields();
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
        double scale = (double)_widthPx / _origW;
        ScaleBox.Text = scale.ToString("0.00", CultureInfo.InvariantCulture);
        DpiBox.Text = Math.Round(_dpi).ToString(CultureInfo.InvariantCulture);
        _syncing = false;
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
        {
            _widthPx = UnitToPx(v);
            double ratio = (double)_widthPx / _origW;
            _heightPx = Math.Clamp((int)Math.Round(_origH * ratio), 1, 16384);
        }
        RefreshFields();
    }

    private void OnHeightLostFocus(object? sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        if (TryParsePositive(HeightBox.Text, out double v))
        {
            _heightPx = UnitToPx(v);
            double ratio = (double)_heightPx / _origH;
            _widthPx = Math.Clamp((int)Math.Round(_origW * ratio), 1, 16384);
        }
        RefreshFields();
    }

    private void OnScaleLostFocus(object? sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        if (TryParsePositive(ScaleBox.Text, out double s))
        {
            s = Math.Clamp(s, 0.01, 20.0);
            _widthPx = Math.Clamp((int)Math.Round(_origW * s), 1, 16384);
            _heightPx = Math.Clamp((int)Math.Round(_origH * s), 1, 16384);
        }
        RefreshFields();
    }

    private void OnDpiLostFocus(object? sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        if (TryParsePositive(DpiBox.Text, out double d))
        {
            _dpi = Math.Clamp(d, 1.0, 2400.0);
        }
        RefreshFields();
    }

    private void OnDpiPresetChanged(object? sender, SelectionChangedEventArgs e)
    {
        if (_syncing) return;
        int idx = DpiPresetBox.SelectedIndex;
        if (idx >= 0 && idx < DpiPresets.Length)
        {
            _dpi = DpiPresets[idx];
            RefreshFields();
        }
    }

    private void OnUnitChanged(object? sender, SelectionChangedEventArgs e)
    {
        if (_syncing) return;
        _unitIndex = Math.Clamp(UnitBox.SelectedIndex, 0, Units.Length - 1);
        RefreshFields();
    }

    private void OnDontResampleChanged(object? sender, RoutedEventArgs e)
    {
        bool keepPixels = DontResampleBox.IsChecked == true;
        WidthBox.IsEnabled = !keepPixels;
        HeightBox.IsEnabled = !keepPixels;
        ScaleBox.IsEnabled = !keepPixels;
        InterpBox.IsEnabled = !keepPixels;
        if (keepPixels)
        {
            _widthPx = _origW;
            _heightPx = _origH;
            RefreshFields();
        }
    }

    private void OnCancel(object? sender, RoutedEventArgs e) => Close(null);

    private void OnOk(object? sender, RoutedEventArgs e)
    {
        bool resample = DontResampleBox.IsChecked != true;
        int interpIdx = Math.Clamp(InterpBox.SelectedIndex, 0, InterpValues.Length - 1);
        Close(new ImageResolutionResult(
            resample ? _widthPx : _origW,
            resample ? _heightPx : _origH,
            _dpi,
            InterpValues[interpIdx],
            resample));
    }
}
