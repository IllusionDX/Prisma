using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

public enum MagicFillLinesSource
{
    Auto = 0,
    Reference = 1,
    AllLayers = 2,
    LayerAbove = 3
}

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_magic_fill_begin")]
    internal static partial void MagicFillBegin(
        DocumentHandle doc,
        int linesFrom,
        int tolerance,
        int gapClosing,
        int underLines,
        int eraseMode,
        uint colorRgba);

    [LibraryImport(Library, EntryPoint = "prisma_magic_fill_dab")]
    internal static partial void MagicFillDab(
        DocumentHandle doc,
        float x,
        float y,
        float prevX,
        float prevY,
        float radius);

    [LibraryImport(Library, EntryPoint = "prisma_magic_fill_end")]
    internal static partial void MagicFillEnd(DocumentHandle doc);
}
