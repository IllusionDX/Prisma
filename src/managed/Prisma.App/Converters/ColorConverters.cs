using System.Globalization;
using Avalonia.Data.Converters;
using Avalonia.Media;
using Prisma.Engine.Models;

namespace Prisma.App.Converters;

public sealed class ColorRgbaToBrushConverter : IValueConverter
{
    public static readonly ColorRgbaToBrushConverter Instance = new();

    public object Convert(object? value, Type targetType, object? parameter, CultureInfo culture)
    {
        if (value is ColorRgba c)
            return new SolidColorBrush(Color.FromArgb(c.A, c.R, c.G, c.B));
        if (value is string hex && ColorRgba.TryParseHex(hex, out var parsed))
            return new SolidColorBrush(Color.FromArgb(parsed.A, parsed.R, parsed.G, parsed.B));
        return Brushes.Transparent;
    }

    public object ConvertBack(object? value, Type targetType, object? parameter, CultureInfo culture) =>
        throw new NotSupportedException();
}
