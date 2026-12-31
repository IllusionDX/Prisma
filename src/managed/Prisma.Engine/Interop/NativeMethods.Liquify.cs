using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

public enum LiquifyMode
{
    Push = 0,
    Expand = 1,
    Pinch = 2,
    TwirlCW = 3,
    TwirlCCW = 4,
    Reconstruct = 5
}

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_liquify_begin")]
    internal static partial void LiquifyBegin(DocumentHandle doc, int multiLayer);

    [LibraryImport(Library, EntryPoint = "prisma_liquify_dab")]
    internal static partial void LiquifyDab(
        DocumentHandle doc,
        float x,
        float y,
        float prevX,
        float prevY,
        float radius,
        float strength,
        float hardness,
        int mode,
        float pressure);

    [LibraryImport(Library, EntryPoint = "prisma_liquify_end")]
    internal static partial void LiquifyEnd(DocumentHandle doc);
}
