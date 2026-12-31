using System.Text;
using Prisma.Engine.Interop;
using Prisma.Engine.Models;

namespace Prisma.Engine;

/// <summary>
/// Owns a native Prisma document handle and exposes focused engine capabilities.
/// </summary>
public sealed class PrismaEngine : IDisposable
{
    private const uint ExpectedAbiVersion = 1;
    private readonly DocumentHandle _handle;
    private bool _disposed;

    private static readonly Lazy<IReadOnlyList<string>> ReadableFormats =
        new(() => QueryFormatList(writable: false));
    private static readonly Lazy<IReadOnlyList<string>> WritableFormats =
        new(() => QueryFormatList(writable: true));
    private static readonly Lazy<string[]> FormatNames = new(() => QueryFormatTexts(byId: false));
    private static readonly Lazy<string[]> FormatIds = new(() => QueryFormatTexts(byId: true));
    private static readonly Lazy<IReadOnlyList<string>> ModeNames = new(() => QueryAxisNames(modes: true));
    private static readonly Lazy<IReadOnlyList<string>> DepthNames = new(() => QueryAxisNames(modes: false));

    public PrismaEngine(int width = 1280, int height = 720, double dpi = 300.0)
    {
        uint abi = NativeMethods.AbiVersion();
        if (abi != ExpectedAbiVersion)
            throw new InvalidOperationException($"Unsupported prisma_native ABI version {abi} (expected {ExpectedAbiVersion}).");

        IntPtr ptr = NativeMethods.Create(width, height, dpi);
        if (ptr == IntPtr.Zero)
            throw new InvalidOperationException($"Failed to create native Prisma document ({width}x{height}).");

        _handle = new DocumentHandle(ptr);
        Layers = new LayerStack(_handle);
        Strokes = new StrokeController(_handle);
        Selection = new SelectionController(_handle);
        Liquify = new LiquifyController(_handle);
        Transform = new TransformController(_handle);
        MagicFill = new MagicFillController(_handle);
        Surface = new CompositeSurface(_handle);
        Exporter = new DocumentExporter(_handle);
    }

    public LayerStack Layers { get; }
    public StrokeController Strokes { get; }
    public SelectionController Selection { get; }
    public LiquifyController Liquify { get; }
    public TransformController Transform { get; }
    public MagicFillController MagicFill { get; }
    public CompositeSurface Surface { get; }
    public DocumentExporter Exporter { get; }

    public int Width => NativeMethods.Width(_handle);
    public int Height => NativeMethods.Height(_handle);
    public double Dpi => NativeMethods.Dpi(_handle);
    public bool IsModified => NativeMethods.IsModified(_handle) != 0;
    public bool CanUndo => NativeMethods.CanUndo(_handle) != 0;
    public bool CanRedo => NativeMethods.CanRedo(_handle) != 0;
    public ulong HistoryBytes => NativeMethods.HistoryBytes(_handle);
    public ulong HistoryBudgetBytes
    {
        get => NativeMethods.GetHistoryBudget(_handle);
        set => NativeMethods.SetHistoryBudget(_handle, value);
    }
    public bool IsDisposed => _disposed;

    // The format the document's pixels are stored in: its color mode and the depth of every
    // channel. Reset sets it, opening a file takes the file's own.
    public DocumentFormat Format
    {
        get
        {
            NativeMethods.DocPixelFormat(_handle, out int mode, out int depth);
            return new DocumentFormat((ColorMode)mode, (ChannelDepth)depth);
        }
    }

    // The image suffixes the engine reads and writes, and which export options a format's
    // writer takes. Process-wide lists, asked of the engine once.
    public static IReadOnlyList<string> ReadableImageFormats => ReadableFormats.Value;
    public static IReadOnlyList<string> WritableImageFormats => WritableFormats.Value;

    public static ImageOption ImageOptionsFor(string format) =>
        (ImageOption)NativeMethods.ImageFormatOptions(format);

    // What a format's writer can keep of a document's format (inks, sixteen-bit whole
    // numbers, floats); the export dialog's notice is that list.
    public static ImageKeep ImageKeepsFor(string format) =>
        (ImageKeep)NativeMethods.ImageFormatKeeps(format);

    // The engine's own names for the two axes of a format and for the formats themselves;
    // the New dialog's lists and the status bar are these.
    public static IReadOnlyList<string> ColorModeNames => ModeNames.Value;
    public static IReadOnlyList<string> ChannelDepthNames => DepthNames.Value;
    public static string FormatName(DocumentFormat format) => FormatNames.Value[FormatIndex(format)];
    public static string FormatId(DocumentFormat format) => FormatIds.Value[FormatIndex(format)];
    public static bool IsFormatSupported(DocumentFormat format) =>
        NativeMethods.PixelFormatSupported((int)format.Mode, (int)format.Depth) != 0;

    private static int FormatIndex(DocumentFormat format) => (int)format.Mode * 4 + (int)format.Depth;

    public void Reset(int width, int height, double dpi = 300.0) =>
        Reset(width, height, dpi, ColorRgba.White, DocumentFormat.Rgb8);

    // A fresh document is one layer, painted with `background`: a white page, or empty when
    // the page is transparent. The paint leaves no undo step.
    public void Reset(int width, int height, double dpi, ColorRgba background) =>
        Reset(width, height, dpi, background, DocumentFormat.Rgb8);

    // A fresh document in the format the New dialog asked for: the background color is laid
    // into the document's own channels, so a page of inks starts with no ink on it.
    public void Reset(int width, int height, double dpi, ColorRgba background, DocumentFormat format) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.ResetWithFormat(_handle, width, height, dpi, (int)format.Mode, (int)format.Depth,
                                          background.ToPackedRgba()),
            nameof(Reset));

    /// <summary>
    /// Replaces the document with a .clip file: the canvas and the layer stack come from the
    /// file, and each layer carries its kind and how much of it this build reproduces. A file
    /// the reader cannot take throws with the reason it gave.
    /// </summary>
    public unsafe void LoadClip(string path)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        const int ErrorLength = 512;
        Span<byte> error = stackalloc byte[ErrorLength];
        error.Clear();
        NativeResult result;
        fixed (byte* errorPtr = error)
        {
            result = NativeMethods.DocLoadClip(_handle, path, errorPtr, ErrorLength);
        }
        if (result != NativeResult.Ok)
            throw new PrismaEngineException(nameof(LoadClip), result, NativeText.From(error));
    }

    /// <summary>
    /// Replaces the document with an Adobe Photoshop .psd/.psb file (layers, groups/folders,
    /// blend modes, opacity, visibility, clipping masks, PackBits RLE / Raw, 8-bit / 16-bit).
    /// </summary>
    public unsafe void LoadPsd(string path)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        const int ErrorLength = 512;
        Span<byte> error = stackalloc byte[ErrorLength];
        error.Clear();
        NativeResult result;
        fixed (byte* errorPtr = error)
        {
            result = NativeMethods.DocLoadPsd(_handle, path, errorPtr, ErrorLength);
        }
        if (result != NativeResult.Ok)
            throw new PrismaEngineException(nameof(LoadPsd), result, NativeText.From(error));
    }

    /// <summary>
    /// Writes the document as a multi-layer Adobe Photoshop .psd file (8-bit or 16-bit),
    /// preserving layers, folders, blend modes, opacity, visibility, clipping, alpha lock,
    /// layer masks, DPI, and a flattened composite image.
    /// </summary>
    public unsafe void SavePsd(string path, bool force8Bit = false)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        const int ErrorLength = 512;
        Span<byte> error = stackalloc byte[ErrorLength];
        error.Clear();
        NativeResult result;
        fixed (byte* errorPtr = error)
        {
            result = NativeMethods.DocSavePsd(_handle, path, force8Bit ? 1 : 0, errorPtr, ErrorLength);
        }
        if (result != NativeResult.Ok)
            throw new PrismaEngineException(nameof(SavePsd), result, NativeText.From(error));
    }

    /// <summary>
    /// Replaces the document with an image file in any format this build reads: the canvas
    /// takes the file's size, resolution and format (its color mode and the depth of every
    /// channel), and one "Background" layer holds the picture. A file the decoder cannot
    /// take throws with the reason it gave.
    /// </summary>
    public unsafe void LoadImage(string path)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        const int ErrorLength = 512;
        Span<byte> error = stackalloc byte[ErrorLength];
        error.Clear();
        NativeResult result;
        fixed (byte* errorPtr = error)
        {
            result = NativeMethods.DocLoadImage(_handle, path, errorPtr, ErrorLength);
        }
        if (result != NativeResult.Ok)
            throw new PrismaEngineException(nameof(LoadImage), result, NativeText.From(error));
    }

    /// <summary>
    /// Replaces the document with a .prisma file: the canvas, its format, its resolution and its
    /// color space and the layer stack come from the file. A file the reader cannot take throws
    /// with the reason it gave and leaves the document as it was.
    /// </summary>
    public unsafe void LoadNative(string path)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        const int ErrorLength = 512;
        Span<byte> error = stackalloc byte[ErrorLength];
        error.Clear();
        NativeResult result;
        fixed (byte* errorPtr = error)
        {
            result = NativeMethods.DocLoadNative(_handle, path, errorPtr, ErrorLength);
        }
        if (result != NativeResult.Ok)
            throw new PrismaEngineException(nameof(LoadNative), result, NativeText.From(error));
    }

    /// <summary>
    /// Writes the whole document as a .prisma file: the layer stack with its format, resolution
    /// and color space, not a flattened picture. Nothing the file is written over is replaced
    /// until the new one is complete; a write that fails throws with the reason it gave.
    /// </summary>
    public unsafe void SaveNative(string path)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        const int ErrorLength = 512;
        Span<byte> error = stackalloc byte[ErrorLength];
        error.Clear();
        NativeResult result;
        fixed (byte* errorPtr = error)
        {
            result = NativeMethods.DocSaveNative(_handle, path, errorPtr, ErrorLength);
        }
        if (result != NativeResult.Ok)
            throw new PrismaEngineException(nameof(SaveNative), result, NativeText.From(error));
    }

    public void MarkSaved() => NativeMethods.MarkSaved(_handle);

    public bool ResizeImage(int newWidth, int newHeight, double newDpi,
                            ResizeInterpolation interpolation = ResizeInterpolation.Lanczos3,
                            bool resamplePixels = true) =>
        NativeMethods.DocResizeImage(_handle, newWidth, newHeight, newDpi,
                                     (int)interpolation, resamplePixels ? 1 : 0) == NativeResult.Ok;

    public bool ResizeCanvas(int newWidth, int newHeight, int offsetX, int offsetY) =>
        NativeMethods.DocResizeCanvas(_handle, newWidth, newHeight, offsetX, offsetY) == NativeResult.Ok;

    public bool CropToSelection() =>
        NativeMethods.DocCropToSelection(_handle) == NativeResult.Ok;

    public bool TransformCanvas(CanvasTransformOp op) =>
        NativeMethods.DocTransformCanvas(_handle, (int)op) == NativeResult.Ok;

    public bool BeginGaussianBlur() =>
        NativeMethods.FilterGaussianBlurBegin(_handle) == NativeResult.Ok;

    public void PreviewGaussianBlur(float radiusPx) =>
        NativeMethods.FilterGaussianBlurPreview(_handle, radiusPx);

    public void CommitGaussianBlur() =>
        NativeMethods.FilterGaussianBlurCommit(_handle);

    public void CancelGaussianBlur() =>
        NativeMethods.FilterGaussianBlurCancel(_handle);
    public void Undo() => NativeMethods.Undo(_handle);
    public void Redo() => NativeMethods.Redo(_handle);
    public void EndEdit() => NativeMethods.EndEdit(_handle);

    public NativeViewport? CreateNativeViewport(
        nint nativeWindowHandle,
        nint nativeDisplayHandle,
        int width,
        int height,
        ViewportBackendKind preferred = ViewportBackendKind.Auto) =>
        _disposed ? null : NativeViewport.TryCreate(_handle, nativeWindowHandle, nativeDisplayHandle, width, height, preferred);

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _handle.Dispose();
    }

    public static void ShutdownNative() => NativeMethods.EngineShutdown();

    private static unsafe IReadOnlyList<string> QueryFormatList(bool writable)
    {
        int needed = writable
            ? NativeMethods.ImageWritableFormats(null, 0)
            : NativeMethods.ImageReadableFormats(null, 0);
        if (needed <= 0) return [];
        byte[] buffer = new byte[needed + 1];
        fixed (byte* ptr = buffer)
        {
            if (writable) NativeMethods.ImageWritableFormats(ptr, buffer.Length);
            else NativeMethods.ImageReadableFormats(ptr, buffer.Length);
        }
        return Encoding.UTF8.GetString(buffer, 0, needed)
            .Split(';', StringSplitOptions.RemoveEmptyEntries);
    }

    // Format names and ids, one per mode x depth pair the engine counts: asked once and kept.
    private static unsafe string[] QueryFormatTexts(bool byId)
    {
        int modes = NativeMethods.ColorModeCount();
        int depths = NativeMethods.ChannelDepthCount();
        string[] texts = new string[modes * depths];
        for (int i = 0; i < texts.Length; i++)
        {
            int mode = i / depths;
            int depth = i % depths;
            int needed = byId
                ? NativeMethods.PixelFormatId(mode, depth, null, 0)
                : NativeMethods.PixelFormatName(mode, depth, null, 0);
            byte[] buffer = new byte[Math.Max(needed, 0) + 1];
            fixed (byte* ptr = buffer)
            {
                if (byId) NativeMethods.PixelFormatId(mode, depth, ptr, buffer.Length);
                else NativeMethods.PixelFormatName(mode, depth, ptr, buffer.Length);
            }
            texts[i] = Encoding.UTF8.GetString(buffer, 0, Math.Max(needed, 0));
        }
        return texts;
    }

    private static IReadOnlyList<string> QueryAxisNames(bool modes)
    {
        int count = modes ? NativeMethods.ColorModeCount() : NativeMethods.ChannelDepthCount();
        string[] names = new string[count];
        for (int i = 0; i < count; i++)
            names[i] = System.Runtime.InteropServices.Marshal.PtrToStringUTF8(
                           modes ? NativeMethods.ColorModeName(i) : NativeMethods.ChannelDepthName(i))
                       ?? string.Empty;
        return names;
    }
}
