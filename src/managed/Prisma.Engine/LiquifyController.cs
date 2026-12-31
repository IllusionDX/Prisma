using Prisma.Engine.Interop;

namespace Prisma.Engine;

public sealed class LiquifyController
{
    private readonly DocumentHandle _handle;

    internal LiquifyController(DocumentHandle handle) => _handle = handle;

    public void Begin(bool multiLayer) =>
        NativeMethods.LiquifyBegin(_handle, multiLayer ? 1 : 0);

    public void Dab(float x, float y, float prevX, float prevY,
                    float radius, float strength, float hardness,
                    LiquifyMode mode, float pressure = 1.0f) =>
        NativeMethods.LiquifyDab(_handle, x, y, prevX, prevY, radius, strength, hardness, (int)mode, pressure);

    public void End() => NativeMethods.LiquifyEnd(_handle);
}
