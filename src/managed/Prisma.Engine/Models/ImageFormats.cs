namespace Prisma.Engine.Models;

// What the suffix of an image file means to the rest of the program: the title a format goes
// by, whether it can keep transparency, and the patterns the file dialogs list.
public static class ImageFormats
{
    public static readonly string[] DocumentFormats = ["prisma", "psd", "psb", "clip"];
    public static readonly string[] BrushFormats = ["sut"];

    private static readonly string[] NoAlpha =
        ["jpeg", "jpg", "jfif", "jpe", "jif", "jfi", "pbm", "pgm", "ppm", "xbm"];

    // The suffix after the last dot of the file name, lowercased; empty when there is none.
    public static string SuffixOf(string? path)
    {
        if (string.IsNullOrEmpty(path)) return string.Empty;
        string name = Path.GetFileName(path);
        int dot = name.LastIndexOf('.');
        return dot < 0 ? string.Empty : name[(dot + 1)..].ToLowerInvariant();
    }

    public static bool IsDocumentFormat(string suffix) =>
        DocumentFormats.Contains(suffix.ToLowerInvariant(), StringComparer.Ordinal);

    public static bool IsBrushFormat(string suffix) =>
        BrushFormats.Contains(suffix.ToLowerInvariant(), StringComparer.Ordinal);

    public static bool IsSupportedImageFormat(string suffix, IReadOnlyList<string> engineFormats)
    {
        if (string.IsNullOrEmpty(suffix)) return false;
        string lower = suffix.ToLowerInvariant();
        for (int i = 0; i < engineFormats.Count; i++)
        {
            if (string.Equals(engineFormats[i], lower, StringComparison.OrdinalIgnoreCase))
                return true;
        }
        return false;
    }

    public static bool IsOpenablePath(string? path, IReadOnlyList<string> readableImageFormats)
    {
        string suffix = SuffixOf(path);
        return IsDocumentFormat(suffix) || IsSupportedImageFormat(suffix, readableImageFormats);
    }

    public static bool IsDropSupportedPath(string? path, IReadOnlyList<string> readableImageFormats)
    {
        string suffix = SuffixOf(path);
        return IsDocumentFormat(suffix)
            || IsBrushFormat(suffix)
            || IsSupportedImageFormat(suffix, readableImageFormats);
    }

    public static IReadOnlyList<string> OpenablePatterns(IReadOnlyList<string> readableImageFormats) =>
        [.. Patterns(DocumentFormats), .. Patterns(readableImageFormats)];

    public static bool IsJpeg(string format) =>
        format is "jpeg" or "jpg" or "jfif" or "jpe" or "jif" or "jfi";

    // Whether a format can store an alpha channel: the ones that cannot get the transparency
    // laid over the fill color instead.
    public static bool CarriesAlpha(string format) =>
        !NoAlpha.Contains(format.ToLowerInvariant(), StringComparer.Ordinal);

    // "JPEG", "JPEG XL", "TIFF"; anything else is its suffix in capitals.
    public static string DisplayName(string format)
    {
        string lower = format.ToLowerInvariant();
        if (IsJpeg(lower)) return "JPEG";
        return lower switch
        {
            "jxl" => "JPEG XL",
            "tif" or "tiff" => "TIFF",
            _ => lower.ToUpperInvariant()
        };
    }

    // A path the name as typed asks for: no suffix at all means the default one.
    public static string WithSuffix(string path, string defaultFormat) =>
        SuffixOf(path).Length == 0 ? path + "." + defaultFormat : path;

    public static IReadOnlyList<string> Patterns(IEnumerable<string> formats) =>
        formats.Select(f => "*." + f).ToList();
}
