using System.Text;
using Prisma.Engine.Interop;
using Prisma.Engine.Models;

namespace Prisma.Engine;

public sealed class StrokeController
{
    private readonly DocumentHandle _handle;

    internal StrokeController(DocumentHandle handle) => _handle = handle;

    public bool IsReleasing => NativeMethods.StrokeIsReleasing(_handle) != 0;

    public unsafe void ApplyBrush(in BrushConfig brush)
    {
        var native = new NativeBrushParams
        {
            Size = brush.Size,
            Hardness = brush.Hardness,
            Opacity = brush.Opacity,
            Flow = brush.Flow,
            Spacing = brush.Spacing,
            Antialias = brush.Antialias,
            Stabilizer = brush.Stabilizer,
            Taper = brush.Taper,
            AdjustBySpeed = brush.AdjustBySpeed ? 1 : 0,
            BlendMode = brush.BlendMode,
            Erase = brush.Erase ? 1 : 0,
            WashMode = brush.WashMode ? 1 : 0,
            ColorRgba = brush.Color.ToPackedRgba(),
            PressureSize = brush.PressureSize ? 1 : 0,
            PressureSizeMin = brush.PressureSizeMin,
            PressureOpacity = brush.PressureOpacity ? 1 : 0,
            PressureOpacityMin = brush.PressureOpacityMin,
            SplineKind = (int)brush.Spline,
            Angle = brush.Angle,
            Scatter = brush.Scatter
        };

        PrismaEngineException.ThrowIfFailed(NativeMethods.SetBrush(_handle, &native), nameof(ApplyBrush));
    }

    public unsafe void ApplyClassicExtras(in BrushClassicExtras extras)
    {
        var native = new NativeBrushClassicExtras
        {
            AtLeastOnePixel = extras.AtLeastOnePixel ? 1 : 0,
            Thickness = extras.Thickness <= 0f ? 1.0f : extras.Thickness,
            ThicknessDirection = extras.ThicknessDirection,
            FlipHorizontal = extras.FlipHorizontal,
            FlipVertical = extras.FlipVertical,
            AdjustDensityByGap = extras.AdjustDensityByGap ? 1 : 0,
            SubColorRgba = extras.SubColor.ToPackedRgba(),
            ColorJitterPerDab = extras.ColorJitterPerDab ? 1 : 0,
            JitterHue = extras.JitterHue,
            JitterSaturation = extras.JitterSaturation,
            JitterLuminosity = extras.JitterLuminosity,
            JitterSubColor = extras.JitterSubColor,
            ColorJitterPerStroke = extras.ColorJitterPerStroke ? 1 : 0,
            StrokeJitterHue = extras.StrokeJitterHue,
            StrokeJitterSaturation = extras.StrokeJitterSaturation,
            StrokeJitterLuminosity = extras.StrokeJitterLuminosity,
            StrokeJitterSubColor = extras.StrokeJitterSubColor,
            StartEndTarget = extras.StartEndTarget,
            StartEnabled = extras.StartEnabled ? 1 : 0,
            StartLength = extras.StartLength,
            EndEnabled = extras.EndEnabled ? 1 : 0,
            EndLength = extras.EndLength,
            StartEndBySpeed = extras.StartEndBySpeed ? 1 : 0,
            TextureBrightness = extras.TextureBrightness,
            TextureContrast = extras.TextureContrast,
            TextureEmphasizeDensity = extras.TextureEmphasizeDensity ? 1 : 0,
            TextureMode = extras.TextureMode,
            TextureApplyPerPlot = extras.TextureApplyPerPlot ? 1 : 0,
            ColorMixing = extras.ColorMixing ? 1 : 0,
            ColorMixingMode = extras.ColorMixingMode,
            AmountOfPaint = extras.AmountOfPaint,
            DensityOfPaint = extras.DensityOfPaint,
            ColorStretch = extras.ColorStretch,
            PerceptualMixing = extras.PerceptualMixing ? 1 : 0,
            SprayingEnabled = extras.SprayingEnabled ? 1 : 0,
            ParticleSize = extras.ParticleSize,
            ParticleSizeLinkBrush = extras.ParticleSizeLinkBrush ? 1 : 0,
            ParticleDensity = extras.ParticleDensity,
            SprayDeviation = extras.SprayDeviation,
            ParticleDirectionRandom = extras.ParticleDirectionRandom ? 1 : 0,
            WatercolorEdge = extras.WatercolorEdge ? 1 : 0,
            WatercolorRange = extras.WatercolorRange,
            WatercolorOpacity = extras.WatercolorOpacity,
            WatercolorDarkness = extras.WatercolorDarkness,
            DualBrushEnabled = extras.DualBrushEnabled ? 1 : 0,
            DualBrushMode = extras.DualBrushMode,
            DualBrushSize = extras.DualBrushSize <= 0f ? 24f : extras.DualBrushSize,
            DualLinkMainSize = extras.DualLinkMainSize ? 1 : 0,
            DualHardness = extras.DualHardness,
            DualThickness = extras.DualThickness <= 0f ? 1f : extras.DualThickness,
            DualAngle = extras.DualAngle,
            DualSpacing = extras.DualSpacing <= 0f ? 0.25f : extras.DualSpacing,
            DualScatter = extras.DualScatter,
            EraseAllLayers = extras.EraseAllLayers ? 1 : 0,
            AntiOverflow = extras.AntiOverflow ? 1 : 0,
            AntiOverflowTolerance = extras.AntiOverflowTolerance,
            SharpAngles = extras.SharpAngles ? 1 : 0,
            PostCorrection = extras.PostCorrection ? 1 : 0,
            PostCorrectionStrength = extras.PostCorrectionStrength
        };
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.SetBrushClassicExtras(_handle, &native), nameof(ApplyClassicExtras));
    }

    public unsafe void SetBrushTip(ReadOnlySpan<byte> alphaBytes, int width, int height)
    {
        if (alphaBytes.IsEmpty || width <= 1 || height <= 1)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.SetBrushTip(_handle, null, 0, 0), nameof(SetBrushTip));
            return;
        }
        if (alphaBytes.Length < width * height)
            throw new ArgumentException("Tip buffer is smaller than width * height.", nameof(alphaBytes));

        fixed (byte* ptr = alphaBytes)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.SetBrushTip(_handle, ptr, width, height), nameof(SetBrushTip));
        }
    }

    public unsafe void SetDualBrushTip(ReadOnlySpan<byte> alphaBytes, int width, int height)
    {
        if (alphaBytes.IsEmpty || width <= 1 || height <= 1)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.SetDualBrushTip(_handle, null, 0, 0), nameof(SetDualBrushTip));
            return;
        }
        if (alphaBytes.Length < width * height)
            throw new ArgumentException("Dual tip buffer is smaller than width * height.", nameof(alphaBytes));

        fixed (byte* ptr = alphaBytes)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.SetDualBrushTip(_handle, ptr, width, height), nameof(SetDualBrushTip));
        }
    }

    public unsafe void SetBrushTexture(
        ReadOnlySpan<byte> alphaBytes, int width, int height,
        float scale, float angle, float depth, bool invert = false)
    {
        if (alphaBytes.IsEmpty || width <= 0 || height <= 0 || depth <= 0f)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.SetBrushTexture(_handle, null, 0, 0, 1f, 0f, 0f, 0),
                nameof(SetBrushTexture));
            return;
        }
        if (alphaBytes.Length < width * height)
            throw new ArgumentException("Texture buffer is smaller than width * height.", nameof(alphaBytes));

        fixed (byte* ptr = alphaBytes)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.SetBrushTexture(_handle, ptr, width, height, scale, angle, depth, invert ? 1 : 0),
                nameof(SetBrushTexture));
        }
    }

    public void ClearDynamics() =>
        PrismaEngineException.ThrowIfFailed(NativeMethods.DynamicsClear(_handle), nameof(ClearDynamics));

    public unsafe void AddDynamicCurve(DynParam param, DynSensor sensor, ReadOnlySpan<float> xyPairs, float range = 0f)
    {
        if (xyPairs.Length < 4 || (xyPairs.Length & 1) != 0)
            throw new ArgumentException("Curve requires at least 2 (x, y) pairs.", nameof(xyPairs));

        fixed (float* ptr = xyPairs)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.DynamicsAddCurve(_handle, (int)param, (int)sensor, ptr, xyPairs.Length / 2, range),
                nameof(AddDynamicCurve));
        }
    }

    public unsafe void SetGlobalPressureCurve(ReadOnlySpan<float> xyPairs)
    {
        if (xyPairs.Length < 4)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.SetPressureCurve(_handle, null, 0), nameof(SetGlobalPressureCurve));
            return;
        }

        fixed (float* ptr = xyPairs)
        {
            PrismaEngineException.ThrowIfFailed(
                NativeMethods.SetPressureCurve(_handle, ptr, xyPairs.Length / 2), nameof(SetGlobalPressureCurve));
        }
    }

    public void Begin(float x, float y, float pressure, float timeMs) =>
        NativeMethods.StrokeBegin(_handle, x, y, pressure, timeMs);

    public void Move(float x, float y, float pressure, float timeMs) =>
        NativeMethods.StrokeMove(_handle, x, y, pressure, timeMs);

    public unsafe void MoveBatch(ReadOnlySpan<NativeStrokeSample> samples)
    {
        if (samples.IsEmpty) return;
        fixed (NativeStrokeSample* ptr = samples)
        {
            NativeMethods.StrokeMoveBatch(_handle, ptr, samples.Length);
        }
    }

    public void Lift() => NativeMethods.StrokeLift(_handle);
    public void Finish() => NativeMethods.StrokeFinish(_handle);
    public void End() => NativeMethods.StrokeEnd(_handle);

    public void FloodFill(int x, int y, int tolerance, float antialias, ColorRgba color) =>
        PrismaEngineException.ThrowIfFailed(
            NativeMethods.FloodFill(_handle, x, y, tolerance, antialias, color.ToPackedRgba()),
            nameof(FloodFill));

    public unsafe bool ApplyGradient(float x0, float y0, float x1, float y1,
                                     ReadOnlySpan<GradientStop> stops,
                                     GradientShape shape,
                                     GradientRepeat repeat = GradientRepeat.None,
                                     int blendMode = 0,
                                     GradientColorSpace colorSpace = GradientColorSpace.Rgb,
                                     float opacity = 1f,
                                     bool reverse = false,
                                     bool dither = true)
    {
        if (stops.Length < 2) return false;
        int n = Math.Min(stops.Length, 64);
        Span<NativeMethods.NativeGradientStop> native = stackalloc NativeMethods.NativeGradientStop[n];
        for (int i = 0; i < n; i++)
        {
            native[i] = new NativeMethods.NativeGradientStop
            {
                Position = Math.Clamp(stops[i].Position, 0f, 1f),
                ColorRgba = stops[i].Color.ToPackedRgba()
            };
        }
        fixed (NativeMethods.NativeGradientStop* ptr = native)
        {
            return NativeMethods.PaintGradient(
                _handle, x0, y0, x1, y1, ptr, n,
                (int)shape, (int)repeat, blendMode, (int)colorSpace,
                Math.Clamp(opacity, 0f, 1f),
                reverse ? 1 : 0, dither ? 1 : 0) == NativeResult.Ok;
        }
    }

    public bool ApplyGradient(float x0, float y0, float x1, float y1,
                              ColorRgba startColor, ColorRgba endColor,
                              GradientShape shape, float opacity = 1f,
                              bool reverse = false, bool dither = true)
    {
        ReadOnlySpan<GradientStop> stops =
        [
            new GradientStop(0f, startColor),
            new GradientStop(1f, endColor)
        ];
        return ApplyGradient(x0, y0, x1, y1, stops, shape,
                             GradientRepeat.None, 0, GradientColorSpace.Rgb,
                             opacity, reverse, dither);
    }

    public ColorRgba PickColor(int x, int y) =>
        ColorRgba.FromPackedRgba(NativeMethods.PickPixelRgba(_handle, x, y));

    public RasterBackendKind RasterBackend
    {
        get => (RasterBackendKind)NativeMethods.GetRasterBackend(_handle);
        set => PrismaEngineException.ThrowIfFailed(
            NativeMethods.SetRasterBackend(_handle, (int)value), nameof(RasterBackend));
    }

    public unsafe string GetRasterBackendDescription()
    {
        byte* buf = stackalloc byte[256];
        int len = NativeMethods.GetRasterBackendName(_handle, buf, 256);
        if (len <= 0) return "Scalar";
        return Encoding.UTF8.GetString(buf, Math.Min(len, 255));
    }

    public static bool IsRasterBackendSupported(RasterBackendKind kind) =>
        NativeMethods.RasterBackendSupported((int)kind) != 0;
}
