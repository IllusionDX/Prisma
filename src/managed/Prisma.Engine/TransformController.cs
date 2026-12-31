using Prisma.Engine.Interop;
using Prisma.Engine.Models;

namespace Prisma.Engine;

public sealed class TransformController
{
    private readonly DocumentHandle _handle;

    internal TransformController(DocumentHandle handle) => _handle = handle;

    public bool IsActive => NativeMethods.TransformIsActive(_handle) != 0;

    public unsafe bool Begin(out PixelRect bounds)
    {
        int* xywh = stackalloc int[4];
        int ok = NativeMethods.TransformBegin(_handle, xywh);
        if (ok == 0)
        {
            bounds = default;
            return false;
        }
        bounds = new PixelRect(xywh[0], xywh[1], xywh[2], xywh[3]);
        return true;
    }

    public unsafe void Update(ReadOnlySpan<float> quadXy8, TransformInterpolation interp,
                              float pivotX, float pivotY, int hoverHandle = -1)
    {
        if (quadXy8.Length < 8) return;
        fixed (float* ptr = quadXy8)
        {
            NativeMethods.TransformUpdate(_handle, ptr, (int)interp, pivotX, pivotY, hoverHandle);
        }
    }

    public unsafe void SetOverlay(ReadOnlySpan<float> quadXy8, float pivotX, float pivotY, int hoverHandle = -1)
    {
        if (quadXy8.Length < 8) return;
        fixed (float* ptr = quadXy8)
        {
            NativeMethods.TransformSetOverlay(_handle, ptr, pivotX, pivotY, hoverHandle);
        }
    }

    public void Commit() => NativeMethods.TransformCommit(_handle);
    public void Cancel() => NativeMethods.TransformCancel(_handle);
}
