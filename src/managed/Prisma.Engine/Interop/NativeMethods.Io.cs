using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

internal static partial class NativeMethods
{
    [LibraryImport(Library, EntryPoint = "prisma_doc_export_png", StringMarshalling = StringMarshalling.Utf8)]
    internal static partial NativeResult ExportPng(DocumentHandle doc, string pathUtf8);

    // The flattened picture written as whatever format the suffix of the path (or the format
    // name, when given) asks for.
    [LibraryImport(Library, EntryPoint = "prisma_doc_export_image", StringMarshalling = StringMarshalling.Utf8)]
    internal static unsafe partial NativeResult DocExportImage(DocumentHandle doc, string pathUtf8,
        string? formatUtf8, in NativeImageExportOptions options, byte* errorBuf, int errorLen);

    // An image file decoded and made the whole document: one layer with the picture.
    [LibraryImport(Library, EntryPoint = "prisma_doc_load_image", StringMarshalling = StringMarshalling.Utf8)]
    internal static unsafe partial NativeResult DocLoadImage(DocumentHandle doc, string pathUtf8,
        byte* errorBuf, int errorLen);

    // The program's own document file (.prisma): the whole stack with its format, not a picture.
    [LibraryImport(Library, EntryPoint = "prisma_doc_save_native", StringMarshalling = StringMarshalling.Utf8)]
    internal static unsafe partial NativeResult DocSaveNative(DocumentHandle doc, string pathUtf8,
        byte* errorBuf, int errorLen);

    [LibraryImport(Library, EntryPoint = "prisma_doc_load_native", StringMarshalling = StringMarshalling.Utf8)]
    internal static unsafe partial NativeResult DocLoadNative(DocumentHandle doc, string pathUtf8,
        byte* errorBuf, int errorLen);

    [LibraryImport(Library, EntryPoint = "prisma_image_readable_formats")]
    internal static unsafe partial int ImageReadableFormats(byte* outBuf, int bufLen);

    [LibraryImport(Library, EntryPoint = "prisma_image_writable_formats")]
    internal static unsafe partial int ImageWritableFormats(byte* outBuf, int bufLen);

    [LibraryImport(Library, EntryPoint = "prisma_image_format_options", StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int ImageFormatOptions(string? formatUtf8);

    [LibraryImport(Library, EntryPoint = "prisma_image_format_keeps", StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int ImageFormatKeeps(string? formatUtf8);

    [LibraryImport(Library, EntryPoint = "prisma_image_export_defaults")]
    internal static partial void ImageExportDefaults(out NativeImageExportOptions options);
}
