using Prisma.Engine.Interop;
using Prisma.Engine.Models;

namespace Prisma.Engine;

public sealed class MagicFillController
{
    private readonly DocumentHandle _handle;

    internal MagicFillController(DocumentHandle handle) => _handle = handle;

    public void Begin(MagicFillLinesSource linesFrom, int tolerance, int gapClosing,
                      bool underLines, bool eraseMode, ColorRgba color) =>
        NativeMethods.MagicFillBegin(_handle, (int)linesFrom, tolerance, gapClosing,
            underLines ? 1 : 0, eraseMode ? 1 : 0, color.ToPackedRgba());

    public void Dab(float x, float y, float prevX, float prevY, float radius) =>
        NativeMethods.MagicFillDab(_handle, x, y, prevX, prevY, radius);

    public void End() => NativeMethods.MagicFillEnd(_handle);
}
