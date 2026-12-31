namespace Prisma.Engine.Models;

/// <summary>
/// Extended Classic-engine brush parameters (tip geometry, color jitter, starting/ending, texture modes).
/// </summary>
public readonly record struct BrushClassicExtras
{
    public bool AtLeastOnePixel { get; init; }
    public float Thickness { get; init; }
    public int ThicknessDirection { get; init; }
    public int FlipHorizontal { get; init; }
    public int FlipVertical { get; init; }
    public bool AdjustDensityByGap { get; init; }

    public ColorRgba SubColor { get; init; }
    public bool ColorJitterPerDab { get; init; }
    public float JitterHue { get; init; }
    public float JitterSaturation { get; init; }
    public float JitterLuminosity { get; init; }
    public float JitterSubColor { get; init; }
    public bool ColorJitterPerStroke { get; init; }
    public float StrokeJitterHue { get; init; }
    public float StrokeJitterSaturation { get; init; }
    public float StrokeJitterLuminosity { get; init; }
    public float StrokeJitterSubColor { get; init; }

    public int StartEndTarget { get; init; }
    public bool StartEnabled { get; init; }
    public float StartLength { get; init; }
    public bool EndEnabled { get; init; }
    public float EndLength { get; init; }
    public bool StartEndBySpeed { get; init; }

    public float TextureBrightness { get; init; }
    public float TextureContrast { get; init; }
    public bool TextureEmphasizeDensity { get; init; }
    public int TextureMode { get; init; }
    public bool TextureApplyPerPlot { get; init; }

    public bool ColorMixing { get; init; }
    public int ColorMixingMode { get; init; }
    public float AmountOfPaint { get; init; }
    public float DensityOfPaint { get; init; }
    public float ColorStretch { get; init; }
    public bool PerceptualMixing { get; init; }

    public bool SprayingEnabled { get; init; }
    public float ParticleSize { get; init; }
    public bool ParticleSizeLinkBrush { get; init; }
    public int ParticleDensity { get; init; }
    public float SprayDeviation { get; init; }
    public bool ParticleDirectionRandom { get; init; }

    public bool WatercolorEdge { get; init; }
    public float WatercolorRange { get; init; }
    public float WatercolorOpacity { get; init; }
    public float WatercolorDarkness { get; init; }

    public bool DualBrushEnabled { get; init; }
    public int DualBrushMode { get; init; }
    public float DualBrushSize { get; init; }
    public bool DualLinkMainSize { get; init; }
    public float DualHardness { get; init; }
    public float DualThickness { get; init; }
    public float DualAngle { get; init; }
    public float DualSpacing { get; init; }
    public float DualScatter { get; init; }

    public bool EraseAllLayers { get; init; }
    public bool AntiOverflow { get; init; }
    public int AntiOverflowTolerance { get; init; }
    public bool SharpAngles { get; init; }
    public bool PostCorrection { get; init; }
    public int PostCorrectionStrength { get; init; }

    public static BrushClassicExtras Default => new()
    {
        Thickness = 1.0f,
        SubColor = ColorRgba.White,
        StartLength = 40.0f,
        EndLength = 40.0f,
        TextureMode = 1,
        AmountOfPaint = 0.75f,
        DensityOfPaint = 0.50f,
        ColorStretch = 0.35f,
        PerceptualMixing = true,
        ParticleSize = 8.0f,
        ParticleDensity = 3,
        SprayDeviation = 0.5f,
        ParticleDirectionRandom = true,
        WatercolorRange = 3.0f,
        WatercolorOpacity = 0.55f,
        WatercolorDarkness = 0.45f,
        DualBrushSize = 24.0f,
        DualLinkMainSize = true,
        DualHardness = 0.8f,
        DualThickness = 1.0f,
        DualSpacing = 0.25f,
        AntiOverflowTolerance = 32,
        PostCorrectionStrength = 2
    };
}
