using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_doc_recomposite")]
    internal static partial void Recomposite(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_take_dirty_rects")]
    internal static unsafe partial int TakeDirtyRects(DocumentHandle doc, NativeDirtyRect* outRects, int maxRects);

    [LibraryImport(Library, EntryPoint = "prisma_doc_read_rgba8")]
    internal static unsafe partial NativeResult ReadRgba8(
        DocumentHandle doc, int x, int y, int width, int height, byte* outBuf, int outStrideBytes);

    [LibraryImport(Library, EntryPoint = "prisma_doc_read_bgra8_premul")]
    internal static unsafe partial NativeResult ReadBgra8Premul(
        DocumentHandle doc, int x, int y, int width, int height, byte* outBuf, int outStrideBytes);

    [LibraryImport(Library, EntryPoint = "prisma_gpu_present_supported")]
    internal static partial int GpuPresentSupported();

    [LibraryImport(Library, EntryPoint = "prisma_doc_gpu_present_acquire")]
    internal static unsafe partial NativeResult GpuPresentAcquire(
        DocumentHandle doc, NativeGpuPresentInfo* outInfo);

    [LibraryImport(Library, EntryPoint = "prisma_doc_gpu_present_acquire_slot")]
    internal static unsafe partial NativeResult GpuPresentAcquireSlot(
        DocumentHandle doc, int slotIndex, NativeGpuPresentInfo* outInfo);

    [LibraryImport(Library, EntryPoint = "prisma_doc_gpu_present_flush")]
    internal static unsafe partial NativeResult GpuPresentFlush(
        DocumentHandle doc, int waitForPresentDone, int* outPresentedTiles);

    [LibraryImport(Library, EntryPoint = "prisma_doc_gpu_present_flush_slot")]
    internal static unsafe partial NativeResult GpuPresentFlushSlot(
        DocumentHandle doc, int slotIndex, int waitForPresentDone, int* outPresentedTiles);

    [LibraryImport(Library, EntryPoint = "prisma_doc_gpu_present_release")]
    internal static partial void GpuPresentRelease(DocumentHandle doc);
}
