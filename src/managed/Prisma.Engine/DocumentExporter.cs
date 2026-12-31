using Prisma.Engine.Interop;
using Prisma.Engine.Models;

namespace Prisma.Engine;

public sealed class DocumentExporter
{
    private readonly DocumentHandle _handle;

    internal DocumentExporter(DocumentHandle handle) => _handle = handle;

    public void ExportPng(string path)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        PrismaEngineException.ThrowIfFailed(NativeMethods.ExportPng(_handle, path), nameof(ExportPng));
    }

    // Writes the flattened picture as the image format the path's suffix (or `format`, when
    // given) asks for, with the options the dialog collected. The document is left as it was:
    // the file's name and whether it counts as saved are the caller's to remember.
    public unsafe void ExportImage(string path, string? format = null, ImageExportOptions? options = null)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        NativeImageExportOptions native = ToNative(options ?? new ImageExportOptions());
        const int ErrorLength = 512;
        Span<byte> error = stackalloc byte[ErrorLength];
        error.Clear();
        NativeResult result;
        fixed (byte* errorPtr = error)
        {
            result = NativeMethods.DocExportImage(_handle, path, format, in native, errorPtr, ErrorLength);
        }
        if (result == NativeResult.Ok) return;
        throw new PrismaEngineException(nameof(ExportImage), result, NativeText.From(error));
    }

    // What the export dialog opens on: the engine's own defaults, so there is one list of them.
    public static ImageExportOptions DefaultOptions()
    {
        NativeMethods.ImageExportDefaults(out NativeImageExportOptions native);
        return FromNative(native);
    }

    internal static NativeImageExportOptions ToNative(ImageExportOptions options) => new()
    {
        Quality = options.Quality,
        Compression = options.Compression,
        Progressive = options.Progressive ? 1 : 0,
        Optimized = options.Optimized ? 1 : 0,
        Subsampling = (int)options.Subsampling,
        TiffCompression = (int)options.TiffCompression,
        Indexed = options.Indexed ? 1 : 0,
        Interlaced = options.Interlaced ? 1 : 0,
        KeepAlpha = options.KeepAlpha ? 1 : 0,
        AlphaFillRgba = options.AlphaFill.ToPackedRgba(),
        EmbedProfile = options.EmbedProfile ? 1 : 0,
        ConvertToSrgb = options.ConvertToSrgb ? 1 : 0,
        Metadata = options.Metadata ? 1 : 0,
        Force8Bit = options.Force8Bit ? 1 : 0
    };

    private static ImageExportOptions FromNative(NativeImageExportOptions native) => new()
    {
        Quality = native.Quality,
        Compression = native.Compression,
        Progressive = native.Progressive != 0,
        Optimized = native.Optimized != 0,
        Subsampling = (JpegSubsampling)Math.Clamp(native.Subsampling, 0, 2),
        TiffCompression = (TiffCompression)Math.Clamp(native.TiffCompression, 0, 2),
        Indexed = native.Indexed != 0,
        Interlaced = native.Interlaced != 0,
        KeepAlpha = native.KeepAlpha != 0,
        AlphaFill = ColorRgba.FromPackedRgba(native.AlphaFillRgba),
        EmbedProfile = native.EmbedProfile != 0,
        ConvertToSrgb = native.ConvertToSrgb != 0,
        Metadata = native.Metadata != 0,
        Force8Bit = native.Force8Bit != 0
    };
}
