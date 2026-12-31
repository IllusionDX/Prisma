namespace Prisma.Engine.Models;

// How much color a JPEG keeps: less of it costs fewer bytes.
public enum JpegSubsampling
{
    Full = 0,     // 4:4:4
    Half = 1,     // 4:2:2
    Quarter = 2   // 4:2:0
}

public enum TiffCompression
{
    None = 0,
    Lzw = 1,
    PackBits = 2
}

// What a format's writer takes beyond the options every export shares: a mask, so the
// export dialog knows which rows a format has without keeping a table of its own.
[Flags]
public enum ImageOption
{
    None = 0,
    Compression = 1 << 0,        // PNG zlib level 0..9
    CompressionChoice = 1 << 1,  // TIFF codec: none, lzw, packbits
    Quality = 1 << 2,            // 0..100
    Progressive = 1 << 3,        // JPEG
    Optimized = 1 << 4,          // JPEG
    Subsampling = 1 << 5,        // JPEG: 4:4:4, 4:2:2 or 4:2:0
    Indexed = 1 << 6,            // PNG palette
    Interlaced = 1 << 7,         // PNG
    EmbedProfile = 1 << 8,
    ConvertToSrgb = 1 << 9,
    Metadata = 1 << 10
}

// What a format's writer can keep of the document it is given: its inks, its sixteen-bit
// whole numbers, its floats. What it cannot keep is converted and the dialog says so.
[Flags]
public enum ImageKeep
{
    None = 0,
    Inks = 1 << 0,
    Int16 = 1 << 1,
    Float = 1 << 2
}

// How an image file is written: one field per option the writers take. The defaults are the
// values the export dialog opens on.
public sealed record ImageExportOptions
{
    public int Quality { get; init; } = 90;
    public int Compression { get; init; } = 3;               // PNG zlib level, 0..9
    public bool Progressive { get; init; }
    public bool Optimized { get; init; } = true;
    public JpegSubsampling Subsampling { get; init; } = JpegSubsampling.Quarter;
    public TiffCompression TiffCompression { get; init; } = TiffCompression.Lzw;
    public bool Indexed { get; init; }
    public bool Interlaced { get; init; }
    public bool KeepAlpha { get; init; } = true;
    // What goes under the picture when transparency is not written: the "transparent color"
    // a format with no alpha channel shows instead.
    public ColorRgba AlphaFill { get; init; } = ColorRgba.White;
    public bool EmbedProfile { get; init; } = true;
    public bool ConvertToSrgb { get; init; }
    public bool Metadata { get; init; } = true;
    // "Force convert to 8 bits/channel": write eight bits a channel even when the document
    // is deeper and the format could carry it.
    public bool Force8Bit { get; init; }
}
