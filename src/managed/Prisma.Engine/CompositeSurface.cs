using Prisma.Engine.Interop;
using Prisma.Engine.Models;

namespace Prisma.Engine;

public enum GpuExternalHandleKind
{
    None = 0,
    VulkanWin32Nt = 1,
    VulkanPosixFd = 2
}

public sealed record GpuPresentSurfaceInfo(
    GpuExternalHandleKind HandleKind,
    int Width,
    int Height,
    int VkImageLayout,
    bool IsDedicatedAllocation,
    ulong MemorySize,
    nint ImageHandle,
    nint RenderCompleteSemaphore,
    nint PresentDoneSemaphore,
    byte[] DeviceUuid);

public sealed class CompositeSurface
{
    private readonly DocumentHandle _handle;

    internal CompositeSurface(DocumentHandle handle) => _handle = handle;

    public static bool IsGpuDirectPresentSupported => NativeMethods.GpuPresentSupported() != 0;

    public void Recomposite() => NativeMethods.Recomposite(_handle);

    public unsafe bool TryAcquireGpuPresentSurface(out GpuPresentSurfaceInfo? info, int slotIndex = 0)
    {
        info = null;
        NativeGpuPresentInfo native = default;
        if (NativeMethods.GpuPresentAcquireSlot(_handle, slotIndex, &native) != NativeResult.Ok)
            return false;

        var uuid = new byte[16];
        for (int i = 0; i < 16; i++) uuid[i] = native.DeviceUuid[i];

        info = new GpuPresentSurfaceInfo(
            (GpuExternalHandleKind)native.HandleKind,
            native.Width,
            native.Height,
            native.VkImageLayout,
            native.IsDedicated != 0,
            native.MemorySize,
            (nint)native.ImageHandle,
            (nint)native.RenderCompleteSem,
            (nint)native.PresentDoneSem,
            uuid);
        return true;
    }

    public unsafe bool TryFlushGpuPresent(bool waitForPresentDone, out int presentedTiles, int slotIndex = 0)
    {
        int count = 0;
        var res = NativeMethods.GpuPresentFlushSlot(_handle, slotIndex, waitForPresentDone ? 1 : 0, &count);
        presentedTiles = count;
        return res == NativeResult.Ok;
    }

    public void ReleaseGpuPresentSurface() => NativeMethods.GpuPresentRelease(_handle);

    public unsafe IReadOnlyList<PixelRect> TakeDirtyRects()
    {
        int count = NativeMethods.TakeDirtyRects(_handle, null, 0);
        if (count <= 0) return Array.Empty<PixelRect>();

        var native = new NativeDirtyRect[count];
        int written;
        fixed (NativeDirtyRect* ptr = native)
        {
            written = NativeMethods.TakeDirtyRects(_handle, ptr, count);
        }

        if (written <= 0) return Array.Empty<PixelRect>();
        var result = new PixelRect[written];
        for (int i = 0; i < written; i++)
        {
            result[i] = new PixelRect(native[i].X, native[i].Y, native[i].Width, native[i].Height);
        }
        return result;
    }

    public unsafe void ReadBgra8Premul(PixelRect rect, IntPtr destination, int strideBytes)
    {
        if (rect.IsEmpty) return;
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.ReadBgra8Premul(_handle, rect.X, rect.Y, rect.Width, rect.Height,
                (byte*)destination, strideBytes),
            nameof(ReadBgra8Premul));
    }

    public unsafe void ReadRgba8(PixelRect rect, Span<byte> destination, int strideBytes)
    {
        if (rect.IsEmpty) return;
        if (destination.Length < strideBytes * rect.Height)
            throw new ArgumentException("Destination buffer is too small.", nameof(destination));

        fixed (byte* ptr = destination)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.ReadRgba8(_handle, rect.X, rect.Y, rect.Width, rect.Height, ptr, strideBytes),
                nameof(ReadRgba8));
        }
    }
}
