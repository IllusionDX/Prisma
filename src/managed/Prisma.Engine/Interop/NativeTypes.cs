using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

internal enum NativeResult : int
{
    Ok = 0,
    InvalidArg = -1,
    OutOfRange = -2,
    Io = -3,
    Unsupported = -4,
    Internal = -5
}

[StructLayout(LayoutKind.Sequential)]
internal struct NativeBrushParams
{
    public float Size;
    public float Hardness;
    public float Opacity;
    public float Flow;
    public float Spacing;
    public int Antialias;
    public int Stabilizer;
    public int Taper;
    public int AdjustBySpeed;
    public int BlendMode;
    public int Erase;
    public int WashMode;
    public uint ColorRgba;
    public int PressureSize;
    public float PressureSizeMin;
    public int PressureOpacity;
    public float PressureOpacityMin;
    public int SplineKind;
    public float Angle;
    public float Scatter;
}

[StructLayout(LayoutKind.Sequential)]
internal struct NativeDirtyRect
{
    public int X;
    public int Y;
    public int Width;
    public int Height;
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeStrokeSample
{
    public float X;
    public float Y;
    public float Pressure;
    public float TimeMs;
}

internal enum NativeGpuHandleKind : int
{
    None = 0,
    VulkanWin32Nt = 1,
    VulkanPosixFd = 2
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeGpuPresentInfo
{
    public int HandleKind;
    public int Width;
    public int Height;
    public int VkImageLayout;
    public int IsDedicated;
    public int Reserved0;
    public ulong MemorySize;
    public long ImageHandle;
    public long RenderCompleteSem;
    public long PresentDoneSem;
    public fixed byte DeviceUuid[16];
}

// One field per option the image writers take; the layout is the C struct's, in the same order.
[StructLayout(LayoutKind.Sequential)]
internal struct NativeImageExportOptions
{
    public int Quality;
    public int Compression;
    public int Progressive;
    public int Optimized;
    public int Subsampling;
    public int TiffCompression;
    public int Indexed;
    public int Interlaced;
    public int KeepAlpha;
    public uint AlphaFillRgba;
    public int EmbedProfile;
    public int ConvertToSrgb;
    public int Metadata;
    public int Force8Bit;
}
