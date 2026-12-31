using CommunityToolkit.Mvvm.ComponentModel;
using Prisma.Application.Ports;
using Prisma.Engine;
using Prisma.Engine.Models;

namespace Prisma.Presentation.ViewModels;

// The export dialog's rows: which ones exist is what the format's writer says it takes, and
// the values are the options the dialog was opened with. The document's format is what the
// rows that talk about conversions are about: what the writer cannot keep is said before the
// file is written. Numbers live here in the shapes the controls bind to; ToAnswer() puts
// them back together as the engine's option record.
public sealed partial class ExportOptionsViewModel : ObservableObject
{
    private readonly ImageOption _takes;
    private readonly bool _carriesAlpha;
    private readonly DocumentFormat _document;
    private readonly ImageKeep _keeps;

    private string _alphaFillHex = "#FFFFFF";
    private ColorRgba _alphaFill = ColorRgba.White;

    public ExportOptionsViewModel(string format, ImageExportOptions initial, DocumentFormat document)
    {
        Format = format.ToLowerInvariant();
        Name = ImageFormats.DisplayName(Format);
        _takes = PrismaEngine.ImageOptionsFor(Format);
        _carriesAlpha = ImageFormats.CarriesAlpha(Format);
        _document = document;
        _keeps = PrismaEngine.ImageKeepsFor(Format);
        Notice = NoticeFor(Name, _document, _keeps);

        Quality = initial.Quality;
        Compression = initial.Compression;
        TiffCompression = (int)initial.TiffCompression;
        Progressive = initial.Progressive;
        Optimized = initial.Optimized;
        Subsampling = (int)initial.Subsampling;
        Indexed = initial.Indexed;
        Interlaced = initial.Interlaced;
        KeepAlpha = initial.KeepAlpha;
        _alphaFill = initial.AlphaFill;
        _alphaFillHex = initial.AlphaFill.ToHex();
        EmbedProfile = initial.EmbedProfile;
        ConvertToSrgb = initial.ConvertToSrgb;
        Metadata = initial.Metadata;
        EightBit = initial.Force8Bit;
    }

    public string Format { get; }
    public string Name { get; }
    public string Header => $"{Name} Options";

    public IReadOnlyList<string> CompressionNames { get; } = ["None", "LZW", "PackBits"];
    public IReadOnlyList<string> SubsamplingNames { get; } = ["4:4:4", "4:2:2", "4:2:0"];

    public bool ShowCompression => _takes.HasFlag(ImageOption.Compression);
    public bool ShowCompressionChoice => _takes.HasFlag(ImageOption.CompressionChoice);
    // Quality is what a format takes instead of a compression level, never both.
    public bool ShowQuality => !ShowCompression && _takes.HasFlag(ImageOption.Quality);
    public bool ShowProgressive => _takes.HasFlag(ImageOption.Progressive);
    public bool ShowOptimized => _takes.HasFlag(ImageOption.Optimized);
    public bool ShowSubsampling => _takes.HasFlag(ImageOption.Subsampling);
    public bool ShowInterlaced => _takes.HasFlag(ImageOption.Interlaced);
    public bool ShowIndexed => _takes.HasFlag(ImageOption.Indexed);
    public bool ShowEmbedProfile => _takes.HasFlag(ImageOption.EmbedProfile);
    public bool ShowConvertToSrgb => _takes.HasFlag(ImageOption.ConvertToSrgb);
    public bool ShowMetadata => _takes.HasFlag(ImageOption.Metadata);
    public bool ShowKeepAlpha => _carriesAlpha;
    // What goes under the picture is only a question when transparency is not stored.
    public bool ShowAlphaFill => !_carriesAlpha || !KeepAlpha;

    // "Force convert to 8 bits/channel": write eight bits a channel even when the document
    // is deeper and the format could carry it.
    public bool ShowEightBit => true;

    // What the writer will convert away, said before the file is written: one sentence for
    // the inks it cannot keep, one for the depth it cannot carry. Empty when nothing is lost.
    public string Notice { get; }
    public bool ShowNotice => Notice.Length > 0;

    // An indexed PNG is eight bits a channel: the row only works on an eight-bit picture,
    // which a deeper document becomes when "Force convert to 8 bits" is on.
    public bool IndexedAllowed => EightBit || _document.Depth == ChannelDepth.Int8;
    public bool IndexedNoteVisible => ShowIndexed && !IndexedAllowed;

    // Converting to sRGB is a question of a profile of color; inks have no sRGB to go to.
    public bool ConvertToSrgbAllowed => _document.Mode != ColorMode.Cmyk;
    public bool ConvertToSrgbNoteVisible => ShowConvertToSrgb && !ConvertToSrgbAllowed;

    [ObservableProperty] private double _quality;
    [ObservableProperty] private double _compression;
    [ObservableProperty] private int _tiffCompression;
    [ObservableProperty] private bool _progressive;
    [ObservableProperty] private bool _optimized;
    [ObservableProperty] private int _subsampling;
    [ObservableProperty] private bool _indexed;
    [ObservableProperty] private bool _interlaced;
    [ObservableProperty] private bool _keepAlpha;
    [ObservableProperty] private bool _embedProfile;
    [ObservableProperty] private bool _convertToSrgb;
    [ObservableProperty] private bool _metadata;
    [ObservableProperty] private bool _eightBit;
    [ObservableProperty] private bool _remember;

    partial void OnKeepAlphaChanged(bool value) => OnPropertyChanged(nameof(ShowAlphaFill));

    partial void OnEightBitChanged(bool value)
    {
        OnPropertyChanged(nameof(IndexedAllowed));
        OnPropertyChanged(nameof(IndexedNoteVisible));
    }

    // The hex field as typed: what it says becomes the color only when it parses, so a field
    // halfway through being edited keeps the last color that was one.
    public string AlphaFillHex
    {
        get => _alphaFillHex;
        set
        {
            if (!SetProperty(ref _alphaFillHex, value)) return;
            if (ColorRgba.TryParseHex(value, out ColorRgba color)) _alphaFill = color;
            OnPropertyChanged(nameof(AlphaFill));
        }
    }

    public ColorRgba AlphaFill => _alphaFill;

    // What the controls add up to: the engine's options plus the dialog's own "remember this".
    public ImageExportAnswer ToAnswer() => new(new ImageExportOptions
    {
        Quality = (int)Math.Round(Math.Clamp(Quality, 0, 100)),
        Compression = (int)Math.Round(Math.Clamp(Compression, 0, 9)),
        Progressive = Progressive,
        Optimized = Optimized,
        Subsampling = (JpegSubsampling)Math.Clamp(Subsampling, 0, 2),
        TiffCompression = (TiffCompression)Math.Clamp(TiffCompression, 0, 2),
        Indexed = Indexed,
        Interlaced = Interlaced,
        KeepAlpha = KeepAlpha,
        AlphaFill = AlphaFill,
        EmbedProfile = EmbedProfile,
        ConvertToSrgb = ConvertToSrgb,
        Metadata = Metadata,
        Force8Bit = EightBit
    }, Remember);

    // The notice's sentences, in the words the Qt dialog used: what the format has no room
    // for is named, and what happens to the picture instead.
    private static string NoticeFor(string name, DocumentFormat document, ImageKeep keeps)
    {
        var parts = new List<string>();
        if (document.Mode == ColorMode.Cmyk && !keeps.HasFlag(ImageKeep.Inks))
            parts.Add("This format has no inks: the picture is converted to RGB.");
        switch (document.Depth)
        {
            case ChannelDepth.Int16 when !keeps.HasFlag(ImageKeep.Int16):
                parts.Add($"{name} stores 8-bit whole numbers: the picture is converted to 8 bits a channel.");
                break;
            case ChannelDepth.Half or ChannelDepth.Float when !keeps.HasFlag(ImageKeep.Float):
                parts.Add(keeps.HasFlag(ImageKeep.Int16)
                    ? $"{name} has no floating point: the picture is converted to 16-bit whole numbers, and what passes 1.0 is clipped."
                    : $"{name} stores 8-bit whole numbers: the picture is converted to 8 bits a channel, and what passes 1.0 is clipped.");
                break;
        }
        return string.Join(" ", parts);
    }
}
