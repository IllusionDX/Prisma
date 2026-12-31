using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

internal static partial class NativeMethods
{
    private const string Library = "prisma_native";

    [LibraryImport(Library, EntryPoint = "prisma_abi_version")]
    internal static partial uint AbiVersion();

    [LibraryImport(Library, EntryPoint = "prisma_engine_shutdown")]
    internal static partial void EngineShutdown();

    [LibraryImport(Library, EntryPoint = "prisma_doc_create")]
    internal static partial IntPtr Create(int width, int height, double dpi);

    [LibraryImport(Library, EntryPoint = "prisma_doc_destroy")]
    internal static partial void Destroy(IntPtr doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_reset")]
    internal static partial NativeResult Reset(DocumentHandle doc, int width, int height, double dpi);

    [LibraryImport(Library, EntryPoint = "prisma_doc_reset_with_background")]
    internal static partial NativeResult ResetWithBackground(DocumentHandle doc, int width, int height, double dpi, uint backgroundRgba);

    // Resets with a format: the color mode and the depth every layer's pixels are stored in.
    [LibraryImport(Library, EntryPoint = "prisma_doc_reset_with_format")]
    internal static partial NativeResult ResetWithFormat(DocumentHandle doc, int width, int height, double dpi,
        int mode, int depth, uint backgroundRgba);

    [LibraryImport(Library, EntryPoint = "prisma_doc_pixel_format")]
    internal static partial NativeResult DocPixelFormat(DocumentHandle doc, out int mode, out int depth);

    [LibraryImport(Library, EntryPoint = "prisma_color_mode_count")]
    internal static partial int ColorModeCount();

    // The engine's names are static strings it owns: the pointer is read with
    // Marshal.PtrToStringUTF8, the shape the rest of this ABI uses for text it returns.
    [LibraryImport(Library, EntryPoint = "prisma_color_mode_name")]
    internal static partial IntPtr ColorModeName(int mode);

    [LibraryImport(Library, EntryPoint = "prisma_channel_depth_count")]
    internal static partial int ChannelDepthCount();

    [LibraryImport(Library, EntryPoint = "prisma_channel_depth_name")]
    internal static partial IntPtr ChannelDepthName(int depth);

    [LibraryImport(Library, EntryPoint = "prisma_pixel_format_supported")]
    internal static partial int PixelFormatSupported(int mode, int depth);

    [LibraryImport(Library, EntryPoint = "prisma_pixel_format_name")]
    internal static unsafe partial int PixelFormatName(int mode, int depth, byte* outBuf, int bufLen);

    [LibraryImport(Library, EntryPoint = "prisma_pixel_format_id")]
    internal static unsafe partial int PixelFormatId(int mode, int depth, byte* outBuf, int bufLen);

    [LibraryImport(Library, EntryPoint = "prisma_doc_width")]
    internal static partial int Width(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_height")]
    internal static partial int Height(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_dpi")]
    internal static partial double Dpi(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_is_modified")]
    internal static partial int IsModified(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_mark_saved")]
    internal static partial void MarkSaved(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_can_undo")]
    internal static partial int CanUndo(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_can_redo")]
    internal static partial int CanRedo(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_undo")]
    internal static partial void Undo(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_redo")]
    internal static partial void Redo(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_end_edit")]
    internal static partial void EndEdit(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_history_bytes")]
    internal static partial ulong HistoryBytes(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_get_history_budget")]
    internal static partial ulong GetHistoryBudget(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_set_history_budget")]
    internal static partial void SetHistoryBudget(DocumentHandle doc, ulong bytes);

    [LibraryImport(Library, EntryPoint = "prisma_doc_load_clip", StringMarshalling = StringMarshalling.Utf8)]
    internal static unsafe partial NativeResult DocLoadClip(DocumentHandle doc, string pathUtf8, byte* errorBuf, int errorLen);

    [LibraryImport(Library, EntryPoint = "prisma_doc_load_psd", StringMarshalling = StringMarshalling.Utf8)]
    internal static unsafe partial NativeResult DocLoadPsd(DocumentHandle doc, string pathUtf8, byte* errorBuf, int errorLen);

    [LibraryImport(Library, EntryPoint = "prisma_doc_save_psd", StringMarshalling = StringMarshalling.Utf8)]
    internal static unsafe partial NativeResult DocSavePsd(DocumentHandle doc, string pathUtf8, int force8Bit, byte* errorBuf, int errorLen);

    [LibraryImport(Library, EntryPoint = "prisma_doc_resize_image")]
    internal static partial NativeResult DocResizeImage(DocumentHandle doc, int newW, int newH,
        double newDpi, int interp, int resamplePixels);

    [LibraryImport(Library, EntryPoint = "prisma_doc_resize_canvas")]
    internal static partial NativeResult DocResizeCanvas(DocumentHandle doc, int newW, int newH,
        int offsetX, int offsetY);

    [LibraryImport(Library, EntryPoint = "prisma_doc_crop_to_selection")]
    internal static partial NativeResult DocCropToSelection(DocumentHandle doc);

    [LibraryImport(Library, EntryPoint = "prisma_doc_transform_canvas")]
    internal static partial NativeResult DocTransformCanvas(DocumentHandle doc, int op);
}
