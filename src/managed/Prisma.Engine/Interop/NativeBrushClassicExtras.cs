using System.Runtime.InteropServices;

namespace Prisma.Engine.Interop;

[StructLayout(LayoutKind.Sequential)]
internal struct NativeBrushClassicExtras
{
    public int AtLeastOnePixel;
    public float Thickness;
    public int ThicknessDirection;
    public int FlipHorizontal;
    public int FlipVertical;
    public int AdjustDensityByGap;

    public uint SubColorRgba;
    public int ColorJitterPerDab;
    public float JitterHue;
    public float JitterSaturation;
    public float JitterLuminosity;
    public float JitterSubColor;
    public int ColorJitterPerStroke;
    public float StrokeJitterHue;
    public float StrokeJitterSaturation;
    public float StrokeJitterLuminosity;
    public float StrokeJitterSubColor;

    public int StartEndTarget;
    public int StartEnabled;
    public float StartLength;
    public int EndEnabled;
    public float EndLength;
    public int StartEndBySpeed;

    public float TextureBrightness;
    public float TextureContrast;
    public int TextureEmphasizeDensity;
    public int TextureMode;
    public int TextureApplyPerPlot;

    public int ColorMixing;
    public int ColorMixingMode;
    public float AmountOfPaint;
    public float DensityOfPaint;
    public float ColorStretch;
    public int PerceptualMixing;

    public int SprayingEnabled;
    public float ParticleSize;
    public int ParticleSizeLinkBrush;
    public int ParticleDensity;
    public float SprayDeviation;
    public int ParticleDirectionRandom;

    public int WatercolorEdge;
    public float WatercolorRange;
    public float WatercolorOpacity;
    public float WatercolorDarkness;

    public int DualBrushEnabled;
    public int DualBrushMode;
    public float DualBrushSize;
    public int DualLinkMainSize;
    public float DualHardness;
    public float DualThickness;
    public float DualAngle;
    public float DualSpacing;
    public float DualScatter;

    public int EraseAllLayers;
    public int AntiOverflow;
    public int AntiOverflowTolerance;
    public int SharpAngles;
    public int PostCorrection;
    public int PostCorrectionStrength;
}
