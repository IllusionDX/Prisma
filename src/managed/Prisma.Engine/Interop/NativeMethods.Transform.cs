using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

public enum TransformInterpolation
{
    Bilinear = 0,
    Bicubic = 1,
    Nearest = 2
}

public enum FreeTransformMode
{
    FreeTransform = 0,
    ScaleRotate = 1,
    Skew = 2,
    Perspective = 3
}

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_transform_begin")]
    internal static unsafe partial int TransformBegin(DocumentHandle doc, int* outBoundsXywh);

    [LibraryImport(Library, EntryPoint = "prisma_transform_update")]
    internal static unsafe partial void TransformUpdate(
        DocumentHandle doc,
        float* quadXy8,
        int interpMode,
        float pivotX,
        float pivotY,
        int hoverHandle);

    [LibraryImport(Library, EntryPoint = "prisma_transform_set_overlay")]
    internal static unsafe partial void TransformSetOverlay(
        DocumentHandle doc,
        float* quadXy8,
        float pivotX,
        float pivotY,
        int hoverHandle);

    [LibraryImport(Library, EntryPoint = "prisma_transform_commit")]
    internal static partial void TransformCommit(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_transform_cancel")]
    internal static partial void TransformCancel(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_transform_is_active")]
    internal static partial int TransformIsActive(DocumentHandle doc);
}
