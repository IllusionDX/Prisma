namespace Prisma.Engine.Models;

// The two axes a document's pixels are stored on, the same pair the engine's storage and
// its writers keep apart. The values are the engine's own.
public enum ColorMode
{
    Rgb = 0,
    Cmyk = 1
}

public enum ChannelDepth
{
    Int8 = 0,    // eight-bit whole numbers
    Int16 = 1,   // sixteen-bit whole numbers
    Half = 2,    // sixteen-bit float
    Float = 3    // thirty-two-bit float
}

// A document's format: its color mode and the depth of every channel. The New dialog asks
// for one and the status bar shows the one the document is in; the engine owns the names
// and the list of options.
public readonly record struct DocumentFormat(ColorMode Mode, ChannelDepth Depth)
{
    public static readonly DocumentFormat Rgb8 = new(ColorMode.Rgb, ChannelDepth.Int8);

    public string Name => PrismaEngine.FormatName(this);
    public string Id => PrismaEngine.FormatId(this);
}
