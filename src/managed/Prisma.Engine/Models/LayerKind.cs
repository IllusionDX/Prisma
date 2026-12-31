namespace Prisma.Engine.Models;

/// <summary>What a layer is, mirrored by value from the engine's <c>LayerKind</c>.</summary>
public enum LayerKind
{
    Raster = 0,
    GradientFill = 1,
    ImageMaterial = 2,
    VectorStroke = 3,
    VectorFill = 4,
    VectorBalloon = 5,
    Text = 6,
    Correction = 7,
    Paper = 8,
    Folder = 9,
    Unknown = 10,
}

/// <summary>How much of a layer this build reproduces, mirrored from the engine's <c>LayerSupport</c>.</summary>
public enum LayerSupport
{
    Full = 0,
    Partial = 1,
    None = 2,
}
