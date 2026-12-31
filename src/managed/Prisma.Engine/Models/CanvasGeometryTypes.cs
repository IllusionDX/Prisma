namespace Prisma.Engine;

public enum ResizeInterpolation
{
    Nearest = 0,
    Bilinear = 1,
    Bicubic = 2,
    Lanczos3 = 3
}

public enum CanvasTransformOp
{
    Rotate90CW = 0,
    Rotate180 = 1,
    Rotate90CCW = 2,
    FlipHorizontal = 3,
    FlipVertical = 4
}

public enum GradientShape
{
    Linear = 0,
    Radial = 1,
    Reflected = 2,
    Conical = 3
}

public enum GradientRepeat
{
    None = 0,
    Repeat = 1,
    Mirror = 2
}

public enum GradientColorSpace
{
    Rgb = 0,
    Oklab = 1
}

public readonly record struct GradientStop(float Position, Models.ColorRgba Color);

public enum CorrectionKind
{
    None = 0,
    HueSaturation = 1,
    BrightnessContrast = 2,
    Levels = 3,
    Invert = 4
}

public readonly record struct CorrectionParams(
    CorrectionKind Kind,
    float P0 = 0f,
    float P1 = 0f,
    float P2 = 0f,
    float P3 = 0f,
    float P4 = 1f)
{
    public static CorrectionParams DefaultFor(CorrectionKind kind) => kind switch
    {
        CorrectionKind.HueSaturation => new(kind, 0f, 0f, 0f, 0f, 1f),
        CorrectionKind.BrightnessContrast => new(kind, 0f, 0f, 0f, 0f, 1f),
        CorrectionKind.Levels => new(kind, 0f, 1f, 1f, 0f, 1f),
        CorrectionKind.Invert => new(kind, 0f, 0f, 0f, 0f, 1f),
        _ => new(CorrectionKind.None)
    };
}
