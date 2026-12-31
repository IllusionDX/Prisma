using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_doc_set_brush")]
    internal static unsafe partial NativeResult SetBrush(DocumentHandle doc, NativeBrushParams* brush);

    [LibraryImport(Library, EntryPoint = "prisma_doc_set_brush_classic_extras")]
    internal static unsafe partial NativeResult SetBrushClassicExtras(
        DocumentHandle doc, NativeBrushClassicExtras* extras);

    [LibraryImport(Library, EntryPoint = "prisma_doc_set_brush_tip")]
    internal static unsafe partial NativeResult SetBrushTip(
        DocumentHandle doc, byte* alphaBytes, int width, int height);

    [LibraryImport(Library, EntryPoint = "prisma_doc_set_dual_brush_tip")]
    internal static unsafe partial NativeResult SetDualBrushTip(
        DocumentHandle doc, byte* alphaBytes, int width, int height);

    [LibraryImport(Library, EntryPoint = "prisma_doc_set_brush_texture")]
    internal static unsafe partial NativeResult SetBrushTexture(
        DocumentHandle doc, byte* alphaBytes, int width, int height,
        float scale, float angle, float depth, int invert);

    [LibraryImport(Library, EntryPoint = "prisma_doc_dynamics_clear")]
    internal static partial NativeResult DynamicsClear(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_dynamics_add_curve")]
    internal static unsafe partial NativeResult DynamicsAddCurve(
        DocumentHandle doc, int dynParam, int sensor, float* xyPairs, int pointCount, float range);

    [LibraryImport(Library, EntryPoint = "prisma_doc_set_pressure_curve")]
    internal static unsafe partial NativeResult SetPressureCurve(
        DocumentHandle doc, float* xyPairs, int pointCount);

    [LibraryImport(Library, EntryPoint = "prisma_stroke_begin")]
    internal static partial void StrokeBegin(DocumentHandle doc, float x, float y, float pressure, float timeMs);

    [LibraryImport(Library, EntryPoint = "prisma_stroke_move")]
    internal static partial void StrokeMove(DocumentHandle doc, float x, float y, float pressure, float timeMs);

    [LibraryImport(Library, EntryPoint = "prisma_stroke_move_batch")]
    internal static unsafe partial void StrokeMoveBatch(DocumentHandle doc, NativeStrokeSample* samples, int count);

    [LibraryImport(Library, EntryPoint = "prisma_stroke_lift")]
    internal static partial void StrokeLift(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_stroke_is_releasing")]
    internal static partial int StrokeIsReleasing(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_stroke_finish")]
    internal static partial void StrokeFinish(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_stroke_end")]
    internal static partial void StrokeEnd(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_flood_fill")]
    internal static partial NativeResult FloodFill(
        DocumentHandle doc, int x, int y, int tolerance, float antialias, uint colorRgba);

    [StructLayout(LayoutKind.Sequential)]
    internal struct NativeGradientStop
    {
        public float Position;
        public uint ColorRgba;
    }

    [LibraryImport(Library, EntryPoint = "prisma_paint_gradient")]
    internal static unsafe partial NativeResult PaintGradient(
        DocumentHandle doc, float x0, float y0, float x1, float y1,
        NativeGradientStop* stops, int stopCount,
        int shape, int repeat, int blendMode, int colorSpace,
        float opacity, int reverse, int dither);

    [LibraryImport(Library, EntryPoint = "prisma_doc_pick_pixel_rgba")]
    internal static partial uint PickPixelRgba(DocumentHandle doc, int x, int y);

    [LibraryImport(Library, EntryPoint = "prisma_doc_set_raster_backend")]
    internal static partial NativeResult SetRasterBackend(DocumentHandle doc, int backendKind);

    [LibraryImport(Library, EntryPoint = "prisma_doc_get_raster_backend")]
    internal static partial int GetRasterBackend(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_get_raster_backend_name")]
    internal static unsafe partial int GetRasterBackendName(DocumentHandle doc, byte* outBuf, int bufLen);

    [LibraryImport(Library, EntryPoint = "prisma_raster_backend_supported")]
    internal static partial int RasterBackendSupported(int backendKind);
}
