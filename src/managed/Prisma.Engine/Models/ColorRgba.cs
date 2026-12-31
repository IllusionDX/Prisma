using System.Globalization;

namespace Prisma.Engine.Models;

public readonly record struct ColorRgba(byte R, byte G, byte B, byte A = 255)
{
    public static ColorRgba Black => new(0, 0, 0, 255);
    public static ColorRgba White => new(255, 255, 255, 255);
    public static ColorRgba Transparent => new(0, 0, 0, 0);

    public uint ToPackedRgba() =>
        (uint)R | ((uint)G << 8) | ((uint)B << 16) | ((uint)A << 24);

    public static ColorRgba FromPackedRgba(uint packed) => new(
        (byte)(packed & 0xFFu),
        (byte)((packed >> 8) & 0xFFu),
        (byte)((packed >> 16) & 0xFFu),
        (byte)((packed >> 24) & 0xFFu));

    public string ToHex(bool includeAlpha = false) =>
        includeAlpha ? $"#{R:X2}{G:X2}{B:X2}{A:X2}" : $"#{R:X2}{G:X2}{B:X2}";

    public static bool TryParseHex(string? text, out ColorRgba color)
    {
        color = Black;
        if (string.IsNullOrWhiteSpace(text)) return false;
        ReadOnlySpan<char> s = text.AsSpan().Trim();
        if (s.StartsWith("#")) s = s[1..];
        if (s.Length is not (6 or 8)) return false;

        if (!byte.TryParse(s[0..2], NumberStyles.HexNumber, CultureInfo.InvariantCulture, out byte r) ||
            !byte.TryParse(s[2..4], NumberStyles.HexNumber, CultureInfo.InvariantCulture, out byte g) ||
            !byte.TryParse(s[4..6], NumberStyles.HexNumber, CultureInfo.InvariantCulture, out byte b))
        {
            return false;
        }

        byte a = 255;
        if (s.Length == 8 && !byte.TryParse(s[6..8], NumberStyles.HexNumber, CultureInfo.InvariantCulture, out a))
            return false;

        color = new ColorRgba(r, g, b, a);
        return true;
    }
}
