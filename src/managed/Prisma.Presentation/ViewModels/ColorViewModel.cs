using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Engine.Models;

namespace Prisma.Presentation.ViewModels;

public sealed partial class ColorViewModel : ObservableObject
{
    private bool _syncing;

    [ObservableProperty] private double _hue;          // 0..1
    [ObservableProperty] private double _saturation;   // 0..1
    [ObservableProperty] private double _value = 0.11; // 0..1
    [ObservableProperty] private byte _red = 24;
    [ObservableProperty] private byte _green = 24;
    [ObservableProperty] private byte _blue = 28;
    [ObservableProperty] private string _hexText = "#18181C";
    [ObservableProperty] private ColorRgba _backgroundColor = ColorRgba.White;

    public IReadOnlyList<string> Swatches { get; } =
    [
        "#18181C", "#FFFFFF", "#D94A4A", "#E6863B",
        "#E5C245", "#4FB477", "#3CA6B8", "#5B8DD6",
        "#8A6CD9", "#D1649A", "#9E9E9E", "#4A4D55"
    ];

    public ColorRgba ActiveColor => new(Red, Green, Blue, 255);

    public event Action<ColorRgba>? ColorChanged;

    public ColorViewModel()
    {
        SetColor(new ColorRgba(24, 24, 28, 255));
    }

    partial void OnRedChanged(byte value) => SyncFromRgb();
    partial void OnGreenChanged(byte value) => SyncFromRgb();
    partial void OnBlueChanged(byte value) => SyncFromRgb();

    partial void OnHexTextChanged(string value)
    {
        if (_syncing) return;
        if (ColorRgba.TryParseHex(value, out var parsed))
            SetColor(parsed, updateHex: false);
    }

    public void SetHsv(double h, double s, double v)
    {
        h = ((h % 1.0) + 1.0) % 1.0;
        s = Math.Clamp(s, 0.0, 1.0);
        v = Math.Clamp(v, 0.0, 1.0);

        var (r, g, b) = HsvToRgb(h, s, v);
        _syncing = true;
        try
        {
            Hue = h;
            Saturation = s;
            Value = v;
            Red = r;
            Green = g;
            Blue = b;
            HexText = ActiveColor.ToHex();
        }
        finally
        {
            _syncing = false;
        }
        OnPropertyChanged(nameof(ActiveColor));
        ColorChanged?.Invoke(ActiveColor);
    }

    [RelayCommand]
    public void SelectSwatch(string hex)
    {
        if (ColorRgba.TryParseHex(hex, out var parsed))
            SetColor(parsed);
    }

    [RelayCommand]
    public void SwapColors()
    {
        var fg = ActiveColor;
        var bg = BackgroundColor;
        BackgroundColor = fg;
        SetColor(bg);
    }

    [RelayCommand]
    public void ResetColors()
    {
        BackgroundColor = ColorRgba.White;
        SetColor(ColorRgba.Black);
    }

    public void SetColor(ColorRgba color, bool updateHex = true)
    {
        var (h, s, v) = RgbToHsv(color.R, color.G, color.B);
        _syncing = true;
        try
        {
            Red = color.R;
            Green = color.G;
            Blue = color.B;
            if (s > 1e-4) Hue = h;
            Saturation = s;
            Value = v;
            if (updateHex)
                HexText = color.ToHex();
        }
        finally
        {
            _syncing = false;
        }
        OnPropertyChanged(nameof(ActiveColor));
        ColorChanged?.Invoke(ActiveColor);
    }

    private void SyncFromRgb()
    {
        if (_syncing) return;
        var (h, s, v) = RgbToHsv(Red, Green, Blue);
        _syncing = true;
        try
        {
            if (s > 1e-4) Hue = h;
            Saturation = s;
            Value = v;
            HexText = ActiveColor.ToHex();
        }
        finally
        {
            _syncing = false;
        }
        OnPropertyChanged(nameof(ActiveColor));
        ColorChanged?.Invoke(ActiveColor);
    }

    public static (byte R, byte G, byte B) HsvToRgb(double h, double s, double v)
    {
        double h6 = (((h % 1.0) + 1.0) % 1.0) * 6.0;
        int sector = (int)Math.Floor(h6) % 6;
        double f = h6 - Math.Floor(h6);
        double p = v * (1.0 - s);
        double q = v * (1.0 - f * s);
        double t = v * (1.0 - (1.0 - f) * s);

        (double r, double g, double b) = sector switch
        {
            0 => (v, t, p),
            1 => (q, v, p),
            2 => (p, v, t),
            3 => (p, q, v),
            4 => (t, p, v),
            _ => (v, p, q)
        };

        return (
            (byte)Math.Clamp((int)Math.Round(r * 255.0), 0, 255),
            (byte)Math.Clamp((int)Math.Round(g * 255.0), 0, 255),
            (byte)Math.Clamp((int)Math.Round(b * 255.0), 0, 255));
    }

    public static (double H, double S, double V) RgbToHsv(byte rByte, byte gByte, byte bByte)
    {
        double r = rByte / 255.0;
        double g = gByte / 255.0;
        double b = bByte / 255.0;
        double max = Math.Max(r, Math.Max(g, b));
        double min = Math.Min(r, Math.Min(g, b));
        double delta = max - min;

        double h = 0.0;
        if (delta > 1e-6)
        {
            if (Math.Abs(max - r) < 1e-9)
                h = ((g - b) / delta) % 6.0;
            else if (Math.Abs(max - g) < 1e-9)
                h = (b - r) / delta + 2.0;
            else
                h = (r - g) / delta + 4.0;
            h /= 6.0;
            if (h < 0) h += 1.0;
        }

        double s = max > 1e-6 ? delta / max : 0.0;
        return (h, s, max);
    }
}
