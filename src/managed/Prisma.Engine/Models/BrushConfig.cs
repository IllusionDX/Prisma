namespace Prisma.Engine.Models;

public enum SplineKind
{
    Uniform = 0,
    Centripetal = 1
}

public enum RasterBackendKind
{
    Auto = 0,
    Scalar = 1,
    Avx2 = 2,
    VulkanCompute = 3,
    D3D11Compute = 4,
    Sse2 = 5
}

public enum DynParam
{
    Size = 0,
    Opacity = 1,
    Angle = 2,
    Scatter = 3
}

public enum DynSensor
{
    Pressure = 0,
    Speed = 1,
    TiltX = 2,
    TiltY = 3,
    Rotation = 4,
    Wheel = 5,
    Distance = 6,
    Time = 7,
    Direction = 8,
    Random = 9
}

public readonly record struct BrushConfig
{
    public float Size { get; init; }
    public float Hardness { get; init; }
    public float Opacity { get; init; }
    public float Flow { get; init; }
    public float Spacing { get; init; }
    public int Antialias { get; init; }
    public int Stabilizer { get; init; }
    public int Taper { get; init; }
    public bool AdjustBySpeed { get; init; }
    public int BlendMode { get; init; }
    public bool Erase { get; init; }
    public bool WashMode { get; init; }
    public ColorRgba Color { get; init; }
    public bool PressureSize { get; init; }
    public float PressureSizeMin { get; init; }
    public bool PressureOpacity { get; init; }
    public float PressureOpacityMin { get; init; }
    public SplineKind Spline { get; init; }
    public float Angle { get; init; }
    public float Scatter { get; init; }

    public static BrushConfig Default => new()
    {
        Size = 24f,
        Hardness = 1.0f,
        Opacity = 1.0f,
        Flow = 1.0f,
        Spacing = 0.15f,
        Antialias = 2,
        Stabilizer = 2,
        Taper = 0,
        AdjustBySpeed = true,
        BlendMode = 0,
        Erase = false,
        WashMode = false,
        Color = new ColorRgba(24, 24, 28, 255),
        PressureSize = true,
        PressureSizeMin = 0.15f,
        PressureOpacity = true,
        PressureOpacityMin = 0.10f,
        Spline = SplineKind.Centripetal,
        Angle = 0f,
        Scatter = 0f
    };
}
