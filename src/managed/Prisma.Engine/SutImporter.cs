using System.Runtime.InteropServices;
using System.Text;
using Prisma.Engine.Interop;

namespace Prisma.Engine;

public sealed record SutImportResult(
    string Name,
    int ToolOp,
    float Size,
    float Hardness,
    float Opacity,
    float Flow,
    float Spacing,
    int Antialias,
    float AngleTurns,
    int BlendMode,
    bool UseIn,
    float InLength,
    bool UseOut,
    float OutLength,
    bool PressureSize,
    float PressureSizeMin,
    float[]? SizeCurveXy,
    bool SpeedSize,
    float SizeJitter,
    bool PressureOpacity,
    float PressureOpacityMin,
    float[]? OpacityCurveXy,
    bool SpeedOpacity,
    float OpacityJitter,
    bool AngleFollowDirection,
    float AngleJitter,
    float ScatterPercent,
    byte[]? TipAlpha,
    int TipWidth,
    int TipHeight,
    bool HasTexture,
    byte[]? TextureAlpha,
    int TextureWidth,
    int TextureHeight,
    float TextureScale,
    float TextureAngleTurns,
    float TextureDensity,
    float TextureBrightness,
    float TextureContrast,
    int TextureMode);

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeSutBrushData
{
    public byte* NameUtf8;
    public int ToolOp;
    public float Size;
    public float Hardness;
    public float Opacity;
    public float Flow;
    public float Spacing;
    public int Antialias;
    public float Angle;
    public int BlendMode;

    public int UseIn;
    public float InLength;
    public int UseOut;
    public float OutLength;

    public int PressureSize;
    public float PressureSizeMin;
    public float* SizeCurveXy;
    public int SizeCurvePoints;
    public int SpeedSize;
    public float SizeJitter;

    public int PressureOpacity;
    public float PressureOpacityMin;
    public float* OpacityCurveXy;
    public int OpacityCurvePoints;
    public int SpeedOpacity;
    public float OpacityJitter;

    public int AngleFollowDirection;
    public float AngleJitter;
    public float ScatterPercent;

    public byte* TipAlpha;
    public int TipWidth;
    public int TipHeight;

    public int HasTexture;
    public byte* TextureAlpha;
    public int TextureWidth;
    public int TextureHeight;
    public float TextureScale;
    public float TextureAngle;
    public float TextureDensity;
    public float TextureBrightness;
    public float TextureContrast;
    public int TextureMode;
}

internal static partial class NativeSutMethods
{
    private const string Library = "prisma_native";

    [LibraryImport(Library, EntryPoint = "prisma_sut_import")]
    internal static unsafe partial NativeResult SutImport(
        byte* pathUtf8, NativeSutBrushData* outData, byte* errorBuf, int errorLen);

    [LibraryImport(Library, EntryPoint = "prisma_sut_free")]
    internal static unsafe partial void SutFree(NativeSutBrushData* data);
}

public static class SutImporter
{
    public static unsafe bool TryImport(string path, out SutImportResult? result, out string error)
    {
        result = null;
        error = string.Empty;
        if (string.IsNullOrWhiteSpace(path))
        {
            error = "Empty .sut path.";
            return false;
        }

        byte[] pathUtf8 = Encoding.UTF8.GetBytes(path + '\0');
        byte* errBuf = stackalloc byte[512];
        errBuf[0] = 0;

        NativeSutBrushData native = default;
        NativeResult res;
        fixed (byte* pPath = pathUtf8)
        {
            res = NativeSutMethods.SutImport(pPath, &native, errBuf, 512);
        }

        try
        {
            if (res != NativeResult.Ok)
            {
                error = Marshal.PtrToStringUTF8((nint)errBuf) ?? $"Import failed ({res}).";
                return false;
            }

            string name = native.NameUtf8 != null
                ? (Marshal.PtrToStringUTF8((nint)native.NameUtf8) ?? "Imported Brush")
                : "Imported Brush";

            float[]? sizeCurve = CopyFloatPairs(native.SizeCurveXy, native.SizeCurvePoints);
            float[]? opacityCurve = CopyFloatPairs(native.OpacityCurveXy, native.OpacityCurvePoints);
            byte[]? tipAlpha = CopyBytes(native.TipAlpha, native.TipWidth, native.TipHeight);
            byte[]? texAlpha = CopyBytes(native.TextureAlpha, native.TextureWidth, native.TextureHeight);

            result = new SutImportResult(
                Name: name,
                ToolOp: native.ToolOp,
                Size: native.Size,
                Hardness: native.Hardness,
                Opacity: native.Opacity,
                Flow: native.Flow,
                Spacing: native.Spacing,
                Antialias: native.Antialias,
                AngleTurns: native.Angle,
                BlendMode: native.BlendMode,
                UseIn: native.UseIn != 0,
                InLength: native.InLength,
                UseOut: native.UseOut != 0,
                OutLength: native.OutLength,
                PressureSize: native.PressureSize != 0,
                PressureSizeMin: native.PressureSizeMin,
                SizeCurveXy: sizeCurve,
                SpeedSize: native.SpeedSize != 0,
                SizeJitter: native.SizeJitter,
                PressureOpacity: native.PressureOpacity != 0,
                PressureOpacityMin: native.PressureOpacityMin,
                OpacityCurveXy: opacityCurve,
                SpeedOpacity: native.SpeedOpacity != 0,
                OpacityJitter: native.OpacityJitter,
                AngleFollowDirection: native.AngleFollowDirection != 0,
                AngleJitter: native.AngleJitter,
                ScatterPercent: native.ScatterPercent,
                TipAlpha: tipAlpha,
                TipWidth: tipAlpha is not null ? native.TipWidth : 0,
                TipHeight: tipAlpha is not null ? native.TipHeight : 0,
                HasTexture: native.HasTexture != 0 && texAlpha is not null,
                TextureAlpha: texAlpha,
                TextureWidth: texAlpha is not null ? native.TextureWidth : 0,
                TextureHeight: texAlpha is not null ? native.TextureHeight : 0,
                TextureScale: native.TextureScale,
                TextureAngleTurns: native.TextureAngle,
                TextureDensity: native.TextureDensity,
                TextureBrightness: native.TextureBrightness,
                TextureContrast: native.TextureContrast,
                TextureMode: native.TextureMode);
            return true;
        }
        finally
        {
            NativeSutMethods.SutFree(&native);
        }
    }

    private static unsafe float[]? CopyFloatPairs(float* ptr, int pointCount)
    {
        if (ptr == null || pointCount < 2) return null;
        int len = pointCount * 2;
        var arr = new float[len];
        new ReadOnlySpan<float>(ptr, len).CopyTo(arr);
        return arr;
    }

    private static unsafe byte[]? CopyBytes(byte* ptr, int w, int h)
    {
        if (ptr == null || w <= 1 || h <= 1) return null;
        int len = w * h;
        var arr = new byte[len];
        new ReadOnlySpan<byte>(ptr, len).CopyTo(arr);
        return arr;
    }
}
