using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Application.Ports;
using Prisma.Application.Presets;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Models;

namespace Prisma.Presentation.ViewModels;

public sealed partial class SubToolItem : ObservableObject
{
    public string Id { get; }
    public string Name { get; }
    public ToolKind Tool { get; }
    // Its place in the tool's list as the preset file says (null: after the ordered ones).
    public int? Order { get; }
    /// <summary>
    /// Optional normalized (x, y) control points in [0, 1] shaping Pressure -&gt; Size
    /// via the engine's monotone cubic spline (e.g. Clip Studio G-Pen needle curve).
    /// </summary>
    public float[]? PressureSizeCurve { get; set; }
    public float[]? PressureOpacityCurve { get; set; }

    [ObservableProperty] private double _size;
    [ObservableProperty] private double _hardness;
    [ObservableProperty] private double _opacity;
    [ObservableProperty] private double _flow;
    [ObservableProperty] private double _spacing;
    [ObservableProperty] private int _stabilizer;
    [ObservableProperty] private int _taper;
    [ObservableProperty] private int _antialias;
    [ObservableProperty] private bool _adjustBySpeed;
    [ObservableProperty] private bool _washMode;
    [ObservableProperty] private int _fillTolerance;
    [ObservableProperty] private bool _pressureSize;
    [ObservableProperty] private double _pressureSizeMin;
    [ObservableProperty] private bool _pressureOpacity;
    [ObservableProperty] private double _pressureOpacityMin;
    [ObservableProperty] private double _angleDegrees;
    [ObservableProperty] private double _scatterPercent;
    [ObservableProperty] private SplineKind _spline;
    [ObservableProperty] private SubToolVisibility _visibility;
    [ObservableProperty] private int _blendMode;
    [ObservableProperty] private bool _speedSize;
    [ObservableProperty] private double _sizeJitter;
    [ObservableProperty] private bool _speedOpacity;
    [ObservableProperty] private double _opacityJitter;
    [ObservableProperty] private bool _angleFollowDirection;
    [ObservableProperty] private double _angleJitter;
    [ObservableProperty] private bool _pressureScatter;
    [ObservableProperty] private double _scatterJitter;
    [ObservableProperty] private string _textureId = BuiltInBrushTextures.NoneId;
    [ObservableProperty] private double _textureDepth = 0.5;
    [ObservableProperty] private double _textureScale = 1.0;
    [ObservableProperty] private double _textureAngle;
    [ObservableProperty] private bool _textureInvert;
    [ObservableProperty] private bool _atLeastOnePixel;
    [ObservableProperty] private string _tipId = BuiltInBrushTips.CircleId;
    [ObservableProperty] private double _thickness = 1.0;
    [ObservableProperty] private int _thicknessDirection;
    [ObservableProperty] private int _flipHorizontal;
    [ObservableProperty] private int _flipVertical;
    [ObservableProperty] private bool _adjustDensityByGap;
    [ObservableProperty] private bool _colorJitterPerDab;
    [ObservableProperty] private double _jitterHue;
    [ObservableProperty] private double _jitterSaturation;
    [ObservableProperty] private double _jitterLuminosity;
    [ObservableProperty] private double _jitterSubColor;
    [ObservableProperty] private bool _colorJitterPerStroke;
    [ObservableProperty] private double _strokeJitterHue;
    [ObservableProperty] private double _strokeJitterSaturation;
    [ObservableProperty] private double _strokeJitterLuminosity;
    [ObservableProperty] private double _strokeJitterSubColor;
    [ObservableProperty] private int _startEndTarget;
    [ObservableProperty] private bool _startEnabled;
    [ObservableProperty] private double _startLength = 40.0;
    [ObservableProperty] private bool _endEnabled;
    [ObservableProperty] private double _endLength = 40.0;
    [ObservableProperty] private bool _startEndBySpeed;
    [ObservableProperty] private double _textureBrightness;
    [ObservableProperty] private double _textureContrast;
    [ObservableProperty] private bool _textureEmphasizeDensity;
    [ObservableProperty] private int _textureMode = 1;
    [ObservableProperty] private bool _textureApplyPerPlot;
    [ObservableProperty] private bool _colorMixing;
    [ObservableProperty] private int _colorMixingMode;
    [ObservableProperty] private double _amountOfPaint = 75.0;
    [ObservableProperty] private double _densityOfPaint = 50.0;
    [ObservableProperty] private double _colorStretch = 35.0;
    [ObservableProperty] private bool _perceptualMixing = true;
    [ObservableProperty] private bool _sprayingEnabled;
    [ObservableProperty] private double _particleSize = 8.0;
    [ObservableProperty] private bool _particleSizeLinkBrush;
    [ObservableProperty] private int _particleDensity = 3;
    [ObservableProperty] private double _sprayDeviation = 50.0;
    [ObservableProperty] private bool _particleDirectionRandom = true;
    [ObservableProperty] private bool _watercolorEdge;
    [ObservableProperty] private double _watercolorRange = 3.0;
    [ObservableProperty] private double _watercolorOpacity = 55.0;
    [ObservableProperty] private double _watercolorDarkness = 45.0;
    [ObservableProperty] private bool _dualBrushEnabled;
    [ObservableProperty] private int _dualBrushMode;
    [ObservableProperty] private double _dualBrushSize = 24.0;
    [ObservableProperty] private bool _dualLinkMainSize = true;
    [ObservableProperty] private string _dualTipId = BuiltInBrushTips.CircleId;
    [ObservableProperty] private double _dualHardness = 0.8;
    [ObservableProperty] private double _dualThickness = 1.0;
    [ObservableProperty] private double _dualAngleDegrees;
    [ObservableProperty] private double _dualSpacing = 0.25;
    [ObservableProperty] private double _dualScatterPercent;
    [ObservableProperty] private bool _eraseAllLayers;
    [ObservableProperty] private bool _antiOverflow;
    [ObservableProperty] private int _antiOverflowTolerance = 32;
    [ObservableProperty] private bool _sharpAngles;
    [ObservableProperty] private bool _postCorrection;
    [ObservableProperty] private int _postCorrectionStrength = 2;
    [ObservableProperty] private bool _isAirbrush;
    [ObservableProperty] private string? _shortcutKey;
    [ObservableProperty] private bool _isFavorite;
    [ObservableProperty] private string _folderId = string.Empty;
    [ObservableProperty] private bool _isSelected;

    public bool HasShortcut => !string.IsNullOrWhiteSpace(ShortcutKey);
    public string ShortcutBadge => string.IsNullOrWhiteSpace(ShortcutKey) ? string.Empty : ShortcutKey;

    partial void OnShortcutKeyChanged(string? value)
    {
        OnPropertyChanged(nameof(HasShortcut));
        OnPropertyChanged(nameof(ShortcutBadge));
    }

    public bool IsImported => Id.StartsWith("sut-", StringComparison.OrdinalIgnoreCase);

    internal static bool DetectAirbrush(string id, string name, double hardness)
    {
        if (id.Contains("airbrush", StringComparison.OrdinalIgnoreCase) ||
            name.Contains("airbrush", StringComparison.OrdinalIgnoreCase) ||
            name.Contains("aerograf", StringComparison.OrdinalIgnoreCase) ||
            name.Contains("aerógraf", StringComparison.OrdinalIgnoreCase) ||
            name.Contains("spray", StringComparison.OrdinalIgnoreCase))
            return true;
        return hardness < 0.35 && name.Contains("soft", StringComparison.OrdinalIgnoreCase);
    }

    public SubToolSnapshot DefaultSnapshot { get; private set; }

    public SubToolItem(
        string id,
        string name,
        ToolKind tool,
        double size = 24,
        double hardness = 1.0,
        double opacity = 1.0,
        double flow = 1.0,
        double spacing = 0.15,
        int stabilizer = 3,
        int taper = 0,
        int antialias = 2,
        bool adjustBySpeed = true,
        bool washMode = false,
        int fillTolerance = 32,
        bool pressureSize = true,
        double pressureSizeMin = 0.0,
        bool pressureOpacity = false,
        double pressureOpacityMin = 0.10,
        double angleDegrees = 0.0,
        double scatterPercent = 0.0,
        SplineKind spline = SplineKind.Centripetal,
        float[]? pressureSizeCurve = null,
        SubToolVisibility? visibility = null,
        int? order = null,
        int blendMode = 0,
        bool speedSize = false,
        double sizeJitter = 0.0,
        float[]? pressureOpacityCurve = null,
        bool speedOpacity = false,
        double opacityJitter = 0.0,
        bool angleFollowDirection = false,
        double angleJitter = 0.0,
        bool pressureScatter = false,
        double scatterJitter = 0.0,
        string textureId = BuiltInBrushTextures.NoneId,
        double textureDepth = 0.5,
        double textureScale = 1.0,
        double textureAngle = 0.0,
        bool textureInvert = false,
        bool atLeastOnePixel = false,
        string tipId = BuiltInBrushTips.CircleId,
        double thickness = 1.0,
        int thicknessDirection = 0,
        int flipHorizontal = 0,
        int flipVertical = 0,
        bool adjustDensityByGap = false,
        bool colorJitterPerDab = false,
        double jitterHue = 0.0,
        double jitterSaturation = 0.0,
        double jitterLuminosity = 0.0,
        double jitterSubColor = 0.0,
        bool colorJitterPerStroke = false,
        double strokeJitterHue = 0.0,
        double strokeJitterSaturation = 0.0,
        double strokeJitterLuminosity = 0.0,
        double strokeJitterSubColor = 0.0,
        int startEndTarget = 0,
        bool startEnabled = false,
        double startLength = 40.0,
        bool endEnabled = false,
        double endLength = 40.0,
        bool startEndBySpeed = false,
        double textureBrightness = 0.0,
        double textureContrast = 0.0,
        bool textureEmphasizeDensity = false,
        int textureMode = 1,
        bool textureApplyPerPlot = false,
        bool colorMixing = false,
        int colorMixingMode = 0,
        double amountOfPaint = 75.0,
        double densityOfPaint = 50.0,
        double colorStretch = 35.0,
        bool perceptualMixing = true,
        bool sprayingEnabled = false,
        double particleSize = 8.0,
        bool particleSizeLinkBrush = false,
        int particleDensity = 3,
        double sprayDeviation = 50.0,
        bool particleDirectionRandom = true,
        bool watercolorEdge = false,
        double watercolorRange = 3.0,
        double watercolorOpacity = 55.0,
        double watercolorDarkness = 45.0,
        bool dualBrushEnabled = false,
        int dualBrushMode = 0,
        double dualBrushSize = 24.0,
        bool dualLinkMainSize = true,
        string dualTipId = BuiltInBrushTips.CircleId,
        double dualHardness = 0.8,
        double dualThickness = 1.0,
        double dualAngleDegrees = 0.0,
        double dualSpacing = 0.25,
        double dualScatterPercent = 0.0,
        bool eraseAllLayers = false,
        bool antiOverflow = false,
        int antiOverflowTolerance = 32,
        bool sharpAngles = false,
        bool postCorrection = false,
        int postCorrectionStrength = 2)
    {
        Id = id;
        Name = name;
        Tool = tool;
        Order = order;
        PressureSizeCurve = pressureSizeCurve?.ToArray();
        PressureOpacityCurve = pressureOpacityCurve?.ToArray();
        _size = size;
        _hardness = hardness;
        _opacity = opacity;
        _flow = flow;
        _spacing = spacing;
        _stabilizer = stabilizer;
        _taper = taper;
        _antialias = antialias;
        _adjustBySpeed = adjustBySpeed;
        _washMode = washMode;
        _fillTolerance = fillTolerance;
        _pressureSize = pressureSize;
        _pressureSizeMin = pressureSizeMin;
        _pressureOpacity = pressureOpacity;
        _pressureOpacityMin = pressureOpacityMin;
        _angleDegrees = angleDegrees;
        _scatterPercent = scatterPercent;
        _spline = spline;
        _visibility = visibility ?? SubToolVisibility.PenDefault;
        _blendMode = blendMode;
        _speedSize = speedSize;
        _sizeJitter = sizeJitter;
        _speedOpacity = speedOpacity;
        _opacityJitter = opacityJitter;
        _angleFollowDirection = angleFollowDirection;
        _angleJitter = angleJitter;
        _pressureScatter = pressureScatter;
        _scatterJitter = scatterJitter;
        _textureId = string.IsNullOrWhiteSpace(textureId) ? BuiltInBrushTextures.NoneId : textureId;
        _textureDepth = textureDepth;
        _textureScale = textureScale;
        _textureAngle = textureAngle;
        _textureInvert = textureInvert;
        _atLeastOnePixel = atLeastOnePixel;
        _tipId = string.IsNullOrWhiteSpace(tipId) ? BuiltInBrushTips.CircleId : tipId;
        _thickness = thickness;
        _thicknessDirection = thicknessDirection;
        _flipHorizontal = flipHorizontal;
        _flipVertical = flipVertical;
        _adjustDensityByGap = adjustDensityByGap;
        _colorJitterPerDab = colorJitterPerDab;
        _jitterHue = jitterHue;
        _jitterSaturation = jitterSaturation;
        _jitterLuminosity = jitterLuminosity;
        _jitterSubColor = jitterSubColor;
        _colorJitterPerStroke = colorJitterPerStroke;
        _strokeJitterHue = strokeJitterHue;
        _strokeJitterSaturation = strokeJitterSaturation;
        _strokeJitterLuminosity = strokeJitterLuminosity;
        _strokeJitterSubColor = strokeJitterSubColor;
        _startEndTarget = startEndTarget;
        _startEnabled = startEnabled;
        _startLength = startLength;
        _endEnabled = endEnabled;
        _endLength = endLength;
        _startEndBySpeed = startEndBySpeed;
        _textureBrightness = textureBrightness;
        _textureContrast = textureContrast;
        _textureEmphasizeDensity = textureEmphasizeDensity;
        _textureMode = textureMode;
        _textureApplyPerPlot = textureApplyPerPlot;
        _colorMixing = colorMixing;
        _colorMixingMode = colorMixingMode;
        _amountOfPaint = amountOfPaint;
        _densityOfPaint = densityOfPaint;
        _colorStretch = colorStretch;
        _perceptualMixing = perceptualMixing;
        _sprayingEnabled = sprayingEnabled;
        _particleSize = particleSize;
        _particleSizeLinkBrush = particleSizeLinkBrush;
        _particleDensity = particleDensity;
        _sprayDeviation = sprayDeviation;
        _particleDirectionRandom = particleDirectionRandom;
        _watercolorEdge = watercolorEdge;
        _watercolorRange = watercolorRange;
        _watercolorOpacity = watercolorOpacity;
        _watercolorDarkness = watercolorDarkness;
        _dualBrushEnabled = dualBrushEnabled;
        _dualBrushMode = dualBrushMode;
        _dualBrushSize = dualBrushSize;
        _dualLinkMainSize = dualLinkMainSize;
        _dualTipId = string.IsNullOrWhiteSpace(dualTipId) ? BuiltInBrushTips.CircleId : dualTipId;
        _dualHardness = dualHardness;
        _dualThickness = dualThickness;
        _dualAngleDegrees = dualAngleDegrees;
        _dualSpacing = dualSpacing;
        _dualScatterPercent = dualScatterPercent;
        _eraseAllLayers = eraseAllLayers;
        _antiOverflow = antiOverflow;
        _antiOverflowTolerance = antiOverflowTolerance;
        _sharpAngles = sharpAngles;
        _postCorrection = postCorrection;
        _postCorrectionStrength = postCorrectionStrength;
        DefaultSnapshot = CaptureSnapshot();
    }

    public SubToolSnapshot CaptureSnapshot() => new(
        Size, Hardness, Opacity, Flow, Spacing, Stabilizer, Taper, Antialias,
        AdjustBySpeed, WashMode, FillTolerance, PressureSize, PressureSizeMin,
        PressureOpacity, PressureOpacityMin, AngleDegrees, ScatterPercent, Visibility,
        BlendMode, PressureSizeCurve?.ToArray(), SpeedSize, SizeJitter,
        PressureOpacityCurve?.ToArray(), SpeedOpacity, OpacityJitter,
        AngleFollowDirection, AngleJitter, PressureScatter, ScatterJitter,
        TextureId, TextureDepth, TextureScale, TextureAngle, TextureInvert,
        AtLeastOnePixel, TipId, Thickness, ThicknessDirection, FlipHorizontal, FlipVertical,
        AdjustDensityByGap, ColorJitterPerDab, JitterHue, JitterSaturation, JitterLuminosity,
        JitterSubColor, ColorJitterPerStroke, StrokeJitterHue, StrokeJitterSaturation,
        StrokeJitterLuminosity, StrokeJitterSubColor, StartEndTarget, StartEnabled, StartLength,
        EndEnabled, EndLength, StartEndBySpeed, TextureBrightness, TextureContrast,
        TextureEmphasizeDensity, TextureMode, TextureApplyPerPlot,
        ColorMixing, ColorMixingMode, AmountOfPaint, DensityOfPaint, ColorStretch, PerceptualMixing,
        SprayingEnabled, ParticleSize, ParticleSizeLinkBrush, ParticleDensity, SprayDeviation,
        ParticleDirectionRandom, WatercolorEdge, WatercolorRange, WatercolorOpacity, WatercolorDarkness,
        DualBrushEnabled, DualBrushMode, DualBrushSize, DualLinkMainSize, DualTipId, DualHardness,
        DualThickness, DualAngleDegrees, DualSpacing, DualScatterPercent, EraseAllLayers, AntiOverflow,
        AntiOverflowTolerance, SharpAngles, PostCorrection, PostCorrectionStrength);

    public void SaveCurrentAsDefault() => DefaultSnapshot = CaptureSnapshot();

    public void ResetToDefault()
    {
        var s = DefaultSnapshot;
        Size = s.Size;
        Hardness = s.Hardness;
        Opacity = s.Opacity;
        Flow = s.Flow;
        Spacing = s.Spacing;
        Stabilizer = s.Stabilizer;
        Taper = s.Taper;
        Antialias = s.Antialias;
        AdjustBySpeed = s.AdjustBySpeed;
        WashMode = s.BlendTipsDarken;
        FillTolerance = s.FillTolerance;
        PressureSize = s.PressureSize;
        PressureSizeMin = s.PressureSizeMin;
        PressureOpacity = s.PressureOpacity;
        PressureOpacityMin = s.PressureOpacityMin;
        AngleDegrees = s.AngleDegrees;
        ScatterPercent = s.ScatterPercent;
        Visibility = s.Visibility;
        BlendMode = s.BlendMode;
        PressureSizeCurve = s.PressureSizeCurve?.ToArray();
        SpeedSize = s.SpeedSize;
        SizeJitter = s.SizeJitter;
        PressureOpacityCurve = s.PressureOpacityCurve?.ToArray();
        SpeedOpacity = s.SpeedOpacity;
        OpacityJitter = s.OpacityJitter;
        AngleFollowDirection = s.AngleFollowDirection;
        AngleJitter = s.AngleJitter;
        PressureScatter = s.PressureScatter;
        ScatterJitter = s.ScatterJitter;
        TextureId = s.TextureId;
        TextureDepth = s.TextureDepth;
        TextureScale = s.TextureScale;
        TextureAngle = s.TextureAngle;
        TextureInvert = s.TextureInvert;
        AtLeastOnePixel = s.AtLeastOnePixel;
        TipId = s.TipId;
        Thickness = s.Thickness;
        ThicknessDirection = s.ThicknessDirection;
        FlipHorizontal = s.FlipHorizontal;
        FlipVertical = s.FlipVertical;
        AdjustDensityByGap = s.AdjustDensityByGap;
        ColorJitterPerDab = s.ColorJitterPerDab;
        JitterHue = s.JitterHue;
        JitterSaturation = s.JitterSaturation;
        JitterLuminosity = s.JitterLuminosity;
        JitterSubColor = s.JitterSubColor;
        ColorJitterPerStroke = s.ColorJitterPerStroke;
        StrokeJitterHue = s.StrokeJitterHue;
        StrokeJitterSaturation = s.StrokeJitterSaturation;
        StrokeJitterLuminosity = s.StrokeJitterLuminosity;
        StrokeJitterSubColor = s.StrokeJitterSubColor;
        StartEndTarget = s.StartEndTarget;
        StartEnabled = s.StartEnabled;
        StartLength = s.StartLength;
        EndEnabled = s.EndEnabled;
        EndLength = s.EndLength;
        StartEndBySpeed = s.StartEndBySpeed;
        TextureBrightness = s.TextureBrightness;
        TextureContrast = s.TextureContrast;
        TextureEmphasizeDensity = s.TextureEmphasizeDensity;
        TextureMode = s.TextureMode;
        TextureApplyPerPlot = s.TextureApplyPerPlot;
        ColorMixing = s.ColorMixing;
        ColorMixingMode = s.ColorMixingMode;
        AmountOfPaint = s.AmountOfPaint;
        DensityOfPaint = s.DensityOfPaint;
        ColorStretch = s.ColorStretch;
        PerceptualMixing = s.PerceptualMixing;
        SprayingEnabled = s.SprayingEnabled;
        ParticleSize = s.ParticleSize;
        ParticleSizeLinkBrush = s.ParticleSizeLinkBrush;
        ParticleDensity = s.ParticleDensity;
        SprayDeviation = s.SprayDeviation;
        ParticleDirectionRandom = s.ParticleDirectionRandom;
        WatercolorEdge = s.WatercolorEdge;
        WatercolorRange = s.WatercolorRange;
        WatercolorOpacity = s.WatercolorOpacity;
        WatercolorDarkness = s.WatercolorDarkness;
        DualBrushEnabled = s.DualBrushEnabled;
        DualBrushMode = s.DualBrushMode;
        DualBrushSize = s.DualBrushSize;
        DualLinkMainSize = s.DualLinkMainSize;
        DualTipId = s.DualTipId;
        DualHardness = s.DualHardness;
        DualThickness = s.DualThickness;
        DualAngleDegrees = s.DualAngleDegrees;
        DualSpacing = s.DualSpacing;
        DualScatterPercent = s.DualScatterPercent;
        EraseAllLayers = s.EraseAllLayers;
        AntiOverflow = s.AntiOverflow;
        AntiOverflowTolerance = s.AntiOverflowTolerance;
        SharpAngles = s.SharpAngles;
        PostCorrection = s.PostCorrection;
        PostCorrectionStrength = s.PostCorrectionStrength;
    }

    public bool IsStrokeTool => Tool is ToolKind.Pen or ToolKind.Pencil or ToolKind.Brush or ToolKind.Eraser;
    public bool IsEraser => Tool == ToolKind.Eraser;

    // A sub-tool built from the .ptl preset that describes it.
    public static SubToolItem FromPreset(BrushPreset preset) => new(
        preset.Id, preset.Name, preset.Tool,
        size: preset.Size, hardness: preset.Hardness, opacity: preset.Opacity, flow: preset.Flow,
        spacing: preset.Spacing, stabilizer: preset.Stabilizer, taper: preset.Taper,
        antialias: preset.Antialias, adjustBySpeed: preset.AdjustBySpeed, washMode: preset.WashMode,
        fillTolerance: preset.FillTolerance, pressureSize: preset.PressureSize,
        pressureSizeMin: preset.PressureSizeMin, pressureOpacity: preset.PressureOpacity,
        pressureOpacityMin: preset.PressureOpacityMin, angleDegrees: preset.AngleDegrees,
        scatterPercent: preset.ScatterPercent,
        spline: preset.CentripetalSpline ? SplineKind.Centripetal : SplineKind.Uniform,
        pressureSizeCurve: preset.PressureSizeCurve, visibility: preset.Visibility, order: preset.Order,
        blendMode: preset.BlendMode, speedSize: preset.SpeedSize, sizeJitter: preset.SizeJitter,
        pressureOpacityCurve: preset.PressureOpacityCurve, speedOpacity: preset.SpeedOpacity,
        opacityJitter: preset.OpacityJitter, angleFollowDirection: preset.AngleFollowDirection,
        angleJitter: preset.AngleJitter, pressureScatter: preset.PressureScatter,
        scatterJitter: preset.ScatterJitter, textureId: preset.TextureId,
        textureDepth: preset.TextureDepth, textureScale: preset.TextureScale,
        textureAngle: preset.TextureAngle, textureInvert: preset.TextureInvert,
        atLeastOnePixel: preset.AtLeastOnePixel, tipId: preset.TipId, thickness: preset.Thickness,
        thicknessDirection: preset.ThicknessDirection, flipHorizontal: preset.FlipHorizontal,
        flipVertical: preset.FlipVertical, adjustDensityByGap: preset.AdjustDensityByGap,
        colorJitterPerDab: preset.ColorJitterPerDab, jitterHue: preset.JitterHue,
        jitterSaturation: preset.JitterSaturation, jitterLuminosity: preset.JitterLuminosity,
        jitterSubColor: preset.JitterSubColor, colorJitterPerStroke: preset.ColorJitterPerStroke,
        strokeJitterHue: preset.StrokeJitterHue, strokeJitterSaturation: preset.StrokeJitterSaturation,
        strokeJitterLuminosity: preset.StrokeJitterLuminosity, strokeJitterSubColor: preset.StrokeJitterSubColor,
        startEndTarget: preset.StartEndTarget, startEnabled: preset.StartEnabled, startLength: preset.StartLength,
        endEnabled: preset.EndEnabled, endLength: preset.EndLength, startEndBySpeed: preset.StartEndBySpeed,
        textureBrightness: preset.TextureBrightness, textureContrast: preset.TextureContrast,
        textureEmphasizeDensity: preset.TextureEmphasizeDensity, textureMode: preset.TextureMode,
        textureApplyPerPlot: preset.TextureApplyPerPlot,
        colorMixing: preset.ColorMixing, colorMixingMode: preset.ColorMixingMode,
        amountOfPaint: preset.AmountOfPaint, densityOfPaint: preset.DensityOfPaint,
        colorStretch: preset.ColorStretch, perceptualMixing: preset.PerceptualMixing,
        sprayingEnabled: preset.SprayingEnabled, particleSize: preset.ParticleSize,
        particleSizeLinkBrush: preset.ParticleSizeLinkBrush, particleDensity: preset.ParticleDensity,
        sprayDeviation: preset.SprayDeviation, particleDirectionRandom: preset.ParticleDirectionRandom,
        watercolorEdge: preset.WatercolorEdge, watercolorRange: preset.WatercolorRange,
        watercolorOpacity: preset.WatercolorOpacity, watercolorDarkness: preset.WatercolorDarkness,
        dualBrushEnabled: preset.DualBrushEnabled, dualBrushMode: preset.DualBrushMode,
        dualBrushSize: preset.DualBrushSize, dualLinkMainSize: preset.DualLinkMainSize,
        dualTipId: preset.DualTipId, dualHardness: preset.DualHardness,
        dualThickness: preset.DualThickness, dualAngleDegrees: preset.DualAngleDegrees,
        dualSpacing: preset.DualSpacing, dualScatterPercent: preset.DualScatterPercent,
        eraseAllLayers: preset.EraseAllLayers, antiOverflow: preset.AntiOverflow,
        antiOverflowTolerance: preset.AntiOverflowTolerance, sharpAngles: preset.SharpAngles,
        postCorrection: preset.PostCorrection, postCorrectionStrength: preset.PostCorrectionStrength);

    // The sub-tool as the .ptl file keeps it: what is saved as default is what is written.
    public BrushPreset ToPreset() => new(
        Id, Name, Tool, Order, Size, Hardness, Opacity, Flow, Spacing, Stabilizer, Taper, Antialias,
        AdjustBySpeed, WashMode, FillTolerance, PressureSize, PressureSizeMin, PressureOpacity,
        PressureOpacityMin, AngleDegrees, ScatterPercent, Spline == SplineKind.Centripetal,
        PressureSizeCurve?.ToArray(), Visibility, BlendMode, SpeedSize, SizeJitter,
        PressureOpacityCurve?.ToArray(), SpeedOpacity, OpacityJitter,
        AngleFollowDirection, AngleJitter, PressureScatter, ScatterJitter,
        TextureId, TextureDepth, TextureScale, TextureAngle, TextureInvert,
        AtLeastOnePixel, TipId, Thickness, ThicknessDirection, FlipHorizontal, FlipVertical,
        AdjustDensityByGap, ColorJitterPerDab, JitterHue, JitterSaturation, JitterLuminosity,
        JitterSubColor, ColorJitterPerStroke, StrokeJitterHue, StrokeJitterSaturation,
        StrokeJitterLuminosity, StrokeJitterSubColor, StartEndTarget, StartEnabled, StartLength,
        EndEnabled, EndLength, StartEndBySpeed, TextureBrightness, TextureContrast,
        TextureEmphasizeDensity, TextureMode, TextureApplyPerPlot,
        ColorMixing, ColorMixingMode, AmountOfPaint, DensityOfPaint, ColorStretch, PerceptualMixing,
        SprayingEnabled, ParticleSize, ParticleSizeLinkBrush, ParticleDensity, SprayDeviation,
        ParticleDirectionRandom, WatercolorEdge, WatercolorRange, WatercolorOpacity, WatercolorDarkness,
        DualBrushEnabled, DualBrushMode, DualBrushSize, DualLinkMainSize, DualTipId, DualHardness,
        DualThickness, DualAngleDegrees, DualSpacing, DualScatterPercent, EraseAllLayers, AntiOverflow,
        AntiOverflowTolerance, SharpAngles, PostCorrection, PostCorrectionStrength);
}

/// <summary>
/// Clip Studio Paint-style per-tool Sub Tool &amp; Tool Property state. The catalog is the
/// .ptl preset files: the factory ones the app ships and the user's copies in the data folder.
/// </summary>
public sealed partial class BrushViewModel : ObservableObject
{
    private readonly IPresetStore _presets;
    private readonly Dictionary<ToolKind, List<SubToolItem>> _catalog;
    private readonly Dictionary<ToolKind, SubToolItem> _activeByTool = new();
    private bool _syncing;

    public ObservableCollection<SubToolItem> CurrentSubTools { get; } = [];
    /// <summary>
    /// Always-visible unified brush list filtered by BrushCategoryFilter (All / Pen / Pencil / Brush / Airbrush / Imported).
    /// </summary>
    public ObservableCollection<SubToolItem> FilteredBrushes { get; } = [];

    private SubToolItem? _lastGeneralBrush;
    private SubToolItem? _lastAirbrush;

    [ObservableProperty] private string _brushCategoryFilter = "All";
    public bool IsFilterAll => BrushCategoryFilter == "All";
    public bool IsFilterPen => BrushCategoryFilter == "Pen";
    public bool IsFilterPencil => BrushCategoryFilter == "Pencil";
    public bool IsFilterBrush => BrushCategoryFilter == "Brush";
    public bool IsFilterAirbrush => BrushCategoryFilter == "Airbrush";
    public bool IsFilterImported => BrushCategoryFilter == "Imported";

    public event Action<SubToolItem>? BrushPicked;

    [ObservableProperty] private SubToolItem? _activeSubTool;
    [ObservableProperty] private string _activeSubToolName = "G-Pen";
    [ObservableProperty] private double _size = 24.0;
    [ObservableProperty] private double _hardness = 1.0;
    [ObservableProperty] private double _opacity = 1.0;
    [ObservableProperty] private double _flow = 1.0;
    [ObservableProperty] private double _spacing = 0.15;
    [ObservableProperty] private int _stabilizer = 4;
    [ObservableProperty] private int _taper = 0;
    [ObservableProperty] private int _antialias = 2;
    [ObservableProperty] private bool _adjustBySpeed = true;
    [ObservableProperty] private bool _washMode;
    [ObservableProperty] private int _fillTolerance = 32;
    [ObservableProperty] private bool _pressureSize = true;
    [ObservableProperty] private double _pressureSizeMin = 0.0;
    [ObservableProperty] private bool _pressureOpacity = false;
    [ObservableProperty] private double _pressureOpacityMin = 0.10;
    [ObservableProperty] private double _angleDegrees;
    [ObservableProperty] private double _scatterPercent;
    [ObservableProperty] private bool _centripetalSpline = true;
    [ObservableProperty] private int _blendMode;
    [ObservableProperty] private bool _speedSize;
    [ObservableProperty] private double _sizeJitter;
    [ObservableProperty] private bool _speedOpacity;
    [ObservableProperty] private double _opacityJitter;
    [ObservableProperty] private bool _angleFollowDirection;
    [ObservableProperty] private double _angleJitter;
    [ObservableProperty] private bool _pressureScatter;
    [ObservableProperty] private double _scatterJitter;
    [ObservableProperty] private string _textureId = BuiltInBrushTextures.NoneId;
    [ObservableProperty] private double _textureDepth = 0.5;
    [ObservableProperty] private double _textureScale = 1.0;
    [ObservableProperty] private double _textureAngle;
    [ObservableProperty] private bool _textureInvert;
    [ObservableProperty] private bool _atLeastOnePixel;
    [ObservableProperty] private string _tipId = BuiltInBrushTips.CircleId;
    [ObservableProperty] private double _thickness = 1.0;
    [ObservableProperty] private int _thicknessDirection;
    [ObservableProperty] private int _flipHorizontal;
    [ObservableProperty] private int _flipVertical;
    [ObservableProperty] private bool _adjustDensityByGap;
    [ObservableProperty] private bool _colorJitterPerDab;
    [ObservableProperty] private double _jitterHue;
    [ObservableProperty] private double _jitterSaturation;
    [ObservableProperty] private double _jitterLuminosity;
    [ObservableProperty] private double _jitterSubColor;
    [ObservableProperty] private bool _colorJitterPerStroke;
    [ObservableProperty] private double _strokeJitterHue;
    [ObservableProperty] private double _strokeJitterSaturation;
    [ObservableProperty] private double _strokeJitterLuminosity;
    [ObservableProperty] private double _strokeJitterSubColor;
    [ObservableProperty] private int _startEndTarget;
    [ObservableProperty] private bool _startEnabled;
    [ObservableProperty] private double _startLength = 40.0;
    [ObservableProperty] private bool _endEnabled;
    [ObservableProperty] private double _endLength = 40.0;
    [ObservableProperty] private bool _startEndBySpeed;
    [ObservableProperty] private double _textureBrightness;
    [ObservableProperty] private double _textureContrast;
    [ObservableProperty] private bool _textureEmphasizeDensity;
    [ObservableProperty] private int _textureMode = 1;
    [ObservableProperty] private bool _textureApplyPerPlot;
    [ObservableProperty] private bool _colorMixing;
    [ObservableProperty] private int _colorMixingMode;
    [ObservableProperty] private double _amountOfPaint = 75.0;
    [ObservableProperty] private double _densityOfPaint = 50.0;
    [ObservableProperty] private double _colorStretch = 35.0;
    [ObservableProperty] private bool _perceptualMixing = true;
    [ObservableProperty] private bool _sprayingEnabled;
    [ObservableProperty] private double _particleSize = 8.0;
    [ObservableProperty] private bool _particleSizeLinkBrush;
    [ObservableProperty] private int _particleDensity = 3;
    [ObservableProperty] private double _sprayDeviation = 50.0;
    [ObservableProperty] private bool _particleDirectionRandom = true;
    [ObservableProperty] private bool _watercolorEdge;
    [ObservableProperty] private double _watercolorRange = 3.0;
    [ObservableProperty] private double _watercolorOpacity = 55.0;
    [ObservableProperty] private double _watercolorDarkness = 45.0;
    [ObservableProperty] private bool _dualBrushEnabled;
    [ObservableProperty] private int _dualBrushMode;
    [ObservableProperty] private double _dualBrushSize = 24.0;
    [ObservableProperty] private bool _dualLinkMainSize = true;
    [ObservableProperty] private string _dualTipId = BuiltInBrushTips.CircleId;
    [ObservableProperty] private double _dualHardness = 0.8;
    [ObservableProperty] private double _dualThickness = 1.0;
    [ObservableProperty] private double _dualAngleDegrees;
    [ObservableProperty] private double _dualSpacing = 0.25;
    [ObservableProperty] private double _dualScatterPercent;
    [ObservableProperty] private bool _eraseAllLayers;
    [ObservableProperty] private bool _antiOverflow;
    [ObservableProperty] private int _antiOverflowTolerance = 32;
    [ObservableProperty] private bool _sharpAngles;
    [ObservableProperty] private bool _postCorrection;
    [ObservableProperty] private int _postCorrectionStrength = 2;

    /// <summary>Raised whenever any active brush parameter or curve changes.</summary>
    public event Action? BrushParametersChanged;

    private void RaiseBrushChanged() => BrushParametersChanged?.Invoke();

    public BrushViewModel(IPresetStore presets, IBrushLibraryStore? libraryStore = null)
    {
        _presets = presets;
        // The sub-tools are the .ptl presets: the factory ones the app ships and the user's
        // copies in the data folder, each tool's list in the preset order.
        _catalog = [];
        foreach (var group in presets.Load().GroupBy(preset => preset.Tool))
        {
            List<SubToolItem> list = group.Select(p =>
            {
                var item = SubToolItem.FromPreset(p);
                item.IsAirbrush = SubToolItem.DetectAirbrush(item.Id, item.Name, item.Hardness);
                return item;
            }).ToList();
            if (list.Count == 0) continue;
            _catalog[group.Key] = list;
            _activeByTool[group.Key] = list[0];
        }

        // Seed remembered last general brush and last airbrush from loaded presets.
        var allBrushes = EnumerateAllStrokeBrushes().ToList();
        _lastGeneralBrush = allBrushes.FirstOrDefault(b => !b.IsAirbrush && b.Tool != ToolKind.Eraser)
                            ?? allBrushes.FirstOrDefault();
        _lastAirbrush = allBrushes.FirstOrDefault(b => b.IsAirbrush);

        SwitchToTool(ToolKind.Pen);
        InitializeFolders(libraryStore);
        RefreshFilteredBrushes();
    }

    private IEnumerable<SubToolItem> EnumerateAllStrokeBrushes()
    {
        ToolKind[] order = [ToolKind.Pen, ToolKind.Pencil, ToolKind.Brush, ToolKind.Eraser];
        foreach (var tk in order)
        {
            if (!_catalog.TryGetValue(tk, out var list)) continue;
            foreach (var item in list)
            {
                if (item.Tool == ToolKind.Eraser && !item.IsImported) continue;
                yield return item;
            }
        }
    }

    private SubToolItem CreateSafetyFallbackBrush() => new("fallback-brush", "Basic Round", ToolKind.Brush)
    {
        Size = 20.0, Hardness = 0.85, Opacity = 1.0, Flow = 1.0, Spacing = 0.15,
        Antialias = 2, Stabilizer = 2, PressureSize = true, PressureSizeMin = 0.1
    };

    private SubToolItem CreateSafetyFallbackAirbrush() => new("fallback-airbrush", "Soft Airbrush", ToolKind.Brush)
    {
        Size = 80.0, Hardness = 0.05, Opacity = 0.75, Flow = 0.25, Spacing = 0.12,
        Antialias = 2, Stabilizer = 2, PressureSize = false, PressureOpacity = true,
        PressureOpacityMin = 0.05, IsAirbrush = true
    };

    [RelayCommand]
    public void SetBrushCategoryFilter(string? category)
    {
        string next = string.IsNullOrWhiteSpace(category) ? "All" : category;
        if (BrushCategoryFilter == next) return;
        BrushCategoryFilter = next;
        OnPropertyChanged(nameof(IsFilterAll));
        OnPropertyChanged(nameof(IsFilterPen));
        OnPropertyChanged(nameof(IsFilterPencil));
        OnPropertyChanged(nameof(IsFilterBrush));
        OnPropertyChanged(nameof(IsFilterAirbrush));
        OnPropertyChanged(nameof(IsFilterImported));
        RefreshFilteredBrushes();
    }

    public void RefreshFilteredBrushes()
    {
        FilteredBrushes.Clear();
        foreach (var item in EnumerateAllStrokeBrushes())
        {
            bool match = BrushCategoryFilter switch
            {
                "Pen" => item.Tool == ToolKind.Pen && !item.IsAirbrush,
                "Pencil" => item.Tool == ToolKind.Pencil && !item.IsAirbrush,
                "Brush" => item.Tool == ToolKind.Brush && !item.IsAirbrush,
                "Airbrush" => item.IsAirbrush,
                "Imported" => item.IsImported,
                _ => true
            };
            if (!match) continue;
            item.IsSelected = ReferenceEquals(item, ActiveSubTool);
            FilteredBrushes.Add(item);
        }
    }

    [RelayCommand]
    public void PickBrush(SubToolItem? item)
    {
        if (item is null) return;
        SelectSubTool(item);
        if (item.IsAirbrush) _lastAirbrush = item;
        else _lastGeneralBrush = item;
        RecordBrushUsedInFolder(item);
        RefreshFilteredBrushes();
        BrushPicked?.Invoke(item);
    }

    [RelayCommand]
    public void ToggleAirbrushTag(SubToolItem? item)
    {
        if (item is null) return;
        item.IsAirbrush = !item.IsAirbrush;
        if (item.IsAirbrush) _lastAirbrush = item;
        RefreshFilteredBrushes();
    }

    public SubToolItem SelectLastGeneralBrush()
    {
        var chosen = _lastGeneralBrush
                     ?? EnumerateAllStrokeBrushes().FirstOrDefault(b => !b.IsAirbrush)
                     ?? CreateSafetyFallbackBrush();
        _lastGeneralBrush = chosen;
        SelectSubTool(chosen);
        RefreshFilteredBrushes();
        return chosen;
    }

    public SubToolItem SelectLastAirbrush()
    {
        var chosen = (_lastAirbrush is { IsAirbrush: true } ? _lastAirbrush : null)
                     ?? EnumerateAllStrokeBrushes().FirstOrDefault(b => b.IsAirbrush)
                     ?? CreateSafetyFallbackAirbrush();
        _lastAirbrush = chosen;
        SelectSubTool(chosen);
        RefreshFilteredBrushes();
        return chosen;
    }

    public double OpacityPercent
    {
        get => Math.Round(Opacity * 100.0);
        set => Opacity = Math.Clamp(value / 100.0, 0.01, 1.0);
    }

    public double HardnessPercent
    {
        get => Math.Round(Hardness * 100.0);
        set => Hardness = Math.Clamp(value / 100.0, 0.0, 1.0);
    }

    public double FlowPercent
    {
        get => Math.Round(Flow * 100.0);
        set => Flow = Math.Clamp(value / 100.0, 0.01, 1.0);
    }

    public double PressureSizeMinPercent
    {
        get => Math.Round(PressureSizeMin * 100.0);
        set => PressureSizeMin = Math.Clamp(value / 100.0, 0.0, 1.0);
    }

    public void SwitchToTool(ToolKind tool)
    {
        CurrentSubTools.Clear();
        if (!_catalog.TryGetValue(tool, out var list) || list.Count == 0)
        {
            ActiveSubTool = null;
            return;
        }

        var chosen = _activeByTool.TryGetValue(tool, out var prev) ? prev : list[0];
        foreach (var item in list)
        {
            item.IsSelected = ReferenceEquals(item, chosen);
            CurrentSubTools.Add(item);
        }

        LoadSubTool(chosen);
    }

    [RelayCommand]
    public void SelectSubTool(SubToolItem? item)
    {
        if (item is null) return;
        _activeByTool[item.Tool] = item;
        foreach (var st in CurrentSubTools)
            st.IsSelected = ReferenceEquals(st, item);
        foreach (var st in FilteredBrushes)
            st.IsSelected = ReferenceEquals(st, item);
        SyncFolderSelectionFlags();
        LoadSubTool(item);
    }

    /// <summary>
    /// Imports a Clip Studio Paint .sut brush file, registers any embedded custom bitmap tip
    /// and paper texture, persists it as a user .ptl preset, and adds it to the sub-tool catalog.
    /// </summary>
    public bool TryImportSutFile(string path, out SubToolItem? imported, out string error)
    {
        imported = null;
        if (!SutImporter.TryImport(path, out var sut, out error) || sut is null)
            return false;

        ToolKind tool = sut.ToolOp switch
        {
            12 => ToolKind.Eraser,
            11 => ToolKind.Brush,
            _ => ToolKind.Pen
        };

        string baseName = string.IsNullOrWhiteSpace(sut.Name)
            ? Path.GetFileNameWithoutExtension(path)
            : sut.Name.Trim();
        string slug = MakeSlug(baseName);
        string id = $"sut-{slug}";

        string tipId = BuiltInBrushTips.CircleId;
        if (sut.TipAlpha is { Length: > 0 } tipBytes && sut.TipWidth > 1 && sut.TipHeight > 1)
        {
            tipId = $"sut-tip-{slug}";
            _presets.SaveCustomMaterial(tipId, $"{baseName} (Tip)", isTip: true, sut.TipWidth, sut.TipHeight, tipBytes);
            OnPropertyChanged(nameof(BuiltInTipNames));
        }

        string texId = BuiltInBrushTextures.NoneId;
        if (sut.HasTexture && sut.TextureAlpha is { Length: > 0 } texBytes && sut.TextureWidth > 1 && sut.TextureHeight > 1)
        {
            texId = $"sut-tex-{slug}";
            _presets.SaveCustomMaterial(texId, $"{baseName} (Texture)", isTip: false, sut.TextureWidth, sut.TextureHeight, texBytes);
            OnPropertyChanged(nameof(BuiltInTextureNames));
        }

        int startEndTarget = (sut.UseIn || sut.UseOut) ? 1 : 0;
        var preset = new BrushPreset(
            Id: id,
            Name: baseName,
            Tool: tool,
            Order: null,
            Size: Math.Clamp(sut.Size, 1.0, 1000.0),
            Hardness: Math.Clamp(sut.Hardness, 0.0, 1.0),
            Opacity: Math.Clamp(sut.Opacity, 0.01, 1.0),
            Flow: Math.Clamp(sut.Flow, 0.01, 1.0),
            Spacing: Math.Clamp(sut.Spacing, 0.02, 2.0),
            Stabilizer: tool == ToolKind.Eraser ? 0 : 3,
            Taper: 0,
            Antialias: Math.Clamp(sut.Antialias, 0, 3),
            AdjustBySpeed: true,
            WashMode: false,
            FillTolerance: 32,
            PressureSize: sut.PressureSize,
            PressureSizeMin: Math.Clamp(sut.PressureSizeMin, 0.0, 1.0),
            PressureOpacity: sut.PressureOpacity,
            PressureOpacityMin: Math.Clamp(sut.PressureOpacityMin, 0.0, 1.0),
            AngleDegrees: ((sut.AngleTurns % 1.0) + 1.0) % 1.0 * 360.0,
            ScatterPercent: Math.Clamp(sut.ScatterPercent, 0.0, 200.0),
            CentripetalSpline: true,
            PressureSizeCurve: sut.SizeCurveXy,
            Visibility: SubToolVisibility.DefaultFor(tool),
            BlendMode: Math.Clamp(sut.BlendMode, 0, 11),
            SpeedSize: sut.SpeedSize,
            SizeJitter: Math.Clamp(sut.SizeJitter, 0.0, 100.0),
            PressureOpacityCurve: sut.OpacityCurveXy,
            SpeedOpacity: sut.SpeedOpacity,
            OpacityJitter: Math.Clamp(sut.OpacityJitter, 0.0, 100.0),
            AngleFollowDirection: sut.AngleFollowDirection,
            AngleJitter: Math.Clamp(sut.AngleJitter, 0.0, 100.0),
            TextureId: texId,
            TextureDepth: sut.HasTexture ? Math.Clamp(sut.TextureDensity, 0.0, 1.0) : 0.5,
            TextureScale: sut.HasTexture ? Math.Clamp(sut.TextureScale, 0.25, 4.0) : 1.0,
            TextureAngle: sut.HasTexture ? ((sut.TextureAngleTurns % 1.0) + 1.0) % 1.0 * 360.0 : 0.0,
            TipId: tipId,
            StartEndTarget: startEndTarget,
            StartEnabled: sut.UseIn,
            StartLength: sut.InLength > 0f ? Math.Clamp(sut.InLength, 2.0, 300.0) : 40.0,
            EndEnabled: sut.UseOut,
            EndLength: sut.OutLength > 0f ? Math.Clamp(sut.OutLength, 2.0, 300.0) : 40.0,
            TextureBrightness: Math.Clamp(sut.TextureBrightness, -100.0, 100.0),
            TextureContrast: Math.Clamp(sut.TextureContrast, -100.0, 100.0),
            TextureMode: Math.Clamp(sut.TextureMode, 0, 4));

        try
        {
            _presets.Save(preset);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            // Keep imported brush in current session even if user folder is read-only.
            error = ex.Message;
        }

        var item = SubToolItem.FromPreset(preset);
        if (!_catalog.TryGetValue(tool, out var list))
        {
            list = [];
            _catalog[tool] = list;
        }

        int existingIdx = list.FindIndex(s => string.Equals(s.Name, item.Name, StringComparison.OrdinalIgnoreCase));
        if (existingIdx >= 0) list[existingIdx] = item;
        else list.Add(item);

        _activeByTool[tool] = item;
        imported = item;
        return true;
    }

    private static string MakeSlug(string text)
    {
        var chars = new List<char>(text.Length);
        foreach (char c in text.ToLowerInvariant())
        {
            if (char.IsLetterOrDigit(c)) chars.Add(c);
            else if (chars.Count > 0 && chars[^1] != '-') chars.Add('-');
        }
        string s = new string(chars.ToArray()).Trim('-');
        return string.IsNullOrEmpty(s) ? "brush" : s;
    }

    private void LoadSubTool(SubToolItem item)
    {
        _syncing = true;
        try
        {
            ActiveSubTool = item;
            ActiveSubToolName = item.Name;
            Size = item.Size;
            Hardness = item.Hardness;
            Opacity = item.Opacity;
            Flow = item.Flow;
            Spacing = item.Spacing;
            Stabilizer = item.Stabilizer;
            Taper = item.Taper;
            Antialias = item.Antialias;
            AdjustBySpeed = item.AdjustBySpeed;
            WashMode = item.WashMode;
            FillTolerance = item.FillTolerance;
            PressureSize = item.PressureSize;
            PressureSizeMin = item.PressureSizeMin;
            PressureOpacity = item.PressureOpacity;
            PressureOpacityMin = item.PressureOpacityMin;
            AngleDegrees = item.AngleDegrees;
            ScatterPercent = item.ScatterPercent;
            CentripetalSpline = item.Spline == SplineKind.Centripetal;
            BlendMode = item.BlendMode;
            SpeedSize = item.SpeedSize;
            SizeJitter = item.SizeJitter;
            SpeedOpacity = item.SpeedOpacity;
            OpacityJitter = item.OpacityJitter;
            AngleFollowDirection = item.AngleFollowDirection;
            AngleJitter = item.AngleJitter;
            PressureScatter = item.PressureScatter;
            ScatterJitter = item.ScatterJitter;
            TextureId = item.TextureId;
            TextureDepth = item.TextureDepth;
            TextureScale = item.TextureScale;
            TextureAngle = item.TextureAngle;
            TextureInvert = item.TextureInvert;
            AtLeastOnePixel = item.AtLeastOnePixel;
            TipId = item.TipId;
            Thickness = item.Thickness;
            ThicknessDirection = item.ThicknessDirection;
            FlipHorizontal = item.FlipHorizontal;
            FlipVertical = item.FlipVertical;
            AdjustDensityByGap = item.AdjustDensityByGap;
            ColorJitterPerDab = item.ColorJitterPerDab;
            JitterHue = item.JitterHue;
            JitterSaturation = item.JitterSaturation;
            JitterLuminosity = item.JitterLuminosity;
            JitterSubColor = item.JitterSubColor;
            ColorJitterPerStroke = item.ColorJitterPerStroke;
            StrokeJitterHue = item.StrokeJitterHue;
            StrokeJitterSaturation = item.StrokeJitterSaturation;
            StrokeJitterLuminosity = item.StrokeJitterLuminosity;
            StrokeJitterSubColor = item.StrokeJitterSubColor;
            StartEndTarget = item.StartEndTarget;
            StartEnabled = item.StartEnabled;
            StartLength = item.StartLength;
            EndEnabled = item.EndEnabled;
            EndLength = item.EndLength;
            StartEndBySpeed = item.StartEndBySpeed;
            TextureBrightness = item.TextureBrightness;
            TextureContrast = item.TextureContrast;
            TextureEmphasizeDensity = item.TextureEmphasizeDensity;
            TextureMode = item.TextureMode;
            TextureApplyPerPlot = item.TextureApplyPerPlot;
            ColorMixing = item.ColorMixing;
            ColorMixingMode = item.ColorMixingMode;
            AmountOfPaint = item.AmountOfPaint;
            DensityOfPaint = item.DensityOfPaint;
            ColorStretch = item.ColorStretch;
            PerceptualMixing = item.PerceptualMixing;
            SprayingEnabled = item.SprayingEnabled;
            ParticleSize = item.ParticleSize;
            ParticleSizeLinkBrush = item.ParticleSizeLinkBrush;
            ParticleDensity = item.ParticleDensity;
            SprayDeviation = item.SprayDeviation;
            ParticleDirectionRandom = item.ParticleDirectionRandom;
            WatercolorEdge = item.WatercolorEdge;
            WatercolorRange = item.WatercolorRange;
            WatercolorOpacity = item.WatercolorOpacity;
            WatercolorDarkness = item.WatercolorDarkness;
            DualBrushEnabled = item.DualBrushEnabled;
            DualBrushMode = item.DualBrushMode;
            DualBrushSize = item.DualBrushSize;
            DualLinkMainSize = item.DualLinkMainSize;
            DualTipId = item.DualTipId;
            DualHardness = item.DualHardness;
            DualThickness = item.DualThickness;
            DualAngleDegrees = item.DualAngleDegrees;
            DualSpacing = item.DualSpacing;
            DualScatterPercent = item.DualScatterPercent;
            EraseAllLayers = item.EraseAllLayers;
            AntiOverflow = item.AntiOverflow;
            AntiOverflowTolerance = item.AntiOverflowTolerance;
            SharpAngles = item.SharpAngles;
            PostCorrection = item.PostCorrection;
            PostCorrectionStrength = item.PostCorrectionStrength;
        }
        finally
        {
            _syncing = false;
        }
        OnPropertyChanged(nameof(OpacityPercent));
        OnPropertyChanged(nameof(HardnessPercent));
        OnPropertyChanged(nameof(FlowPercent));
        OnPropertyChanged(nameof(PressureSizeMinPercent));
        OnPropertyChanged(nameof(PressureOpacityMinPercent));
        OnPropertyChanged(nameof(TextureDepthPercent));
        OnPropertyChanged(nameof(TextureScalePercent));
        OnPropertyChanged(nameof(HasTexture));
        OnPropertyChanged(nameof(SelectedTextureIndex));
        OnPropertyChanged(nameof(ThicknessPercent));
        OnPropertyChanged(nameof(SelectedTipIndex));
        OnPropertyChanged(nameof(IsCircleTip));
        OnPropertyChanged(nameof(IsMaterialTip));
        OnPropertyChanged(nameof(HasStartEnd));
        OnPropertyChanged(nameof(SelectedMixingSpaceIndex));
        OnPropertyChanged(nameof(SelectedDualTipIndex));
        OnPropertyChanged(nameof(DualHardnessPercent));
        OnPropertyChanged(nameof(DualThicknessPercent));
        NotifyVisibilityChanged();
        RaiseBrushChanged();
    }

    partial void OnSizeChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Size = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnHardnessChanged(double value)
    {
        OnPropertyChanged(nameof(HardnessPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Hardness = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnOpacityChanged(double value)
    {
        OnPropertyChanged(nameof(OpacityPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Opacity = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnFlowChanged(double value)
    {
        OnPropertyChanged(nameof(FlowPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Flow = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnSpacingChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Spacing = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnStabilizerChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Stabilizer = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTaperChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Taper = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAntialiasChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Antialias = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAdjustBySpeedChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AdjustBySpeed = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnWashModeChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.WashMode = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnFillToleranceChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.FillTolerance = value; }
    partial void OnPressureSizeChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.PressureSize = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnPressureSizeMinChanged(double value)
    {
        OnPropertyChanged(nameof(PressureSizeMinPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.PressureSizeMin = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnPressureOpacityChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.PressureOpacity = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnPressureOpacityMinChanged(double value)
    {
        OnPropertyChanged(nameof(PressureOpacityMinPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.PressureOpacityMin = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnAngleDegreesChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AngleDegrees = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnScatterPercentChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ScatterPercent = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnCentripetalSplineChanged(bool value)
    {
        if (!_syncing && ActiveSubTool is not null)
            ActiveSubTool.Spline = value ? SplineKind.Centripetal : SplineKind.Uniform;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnBlendModeChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.BlendMode = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnSpeedSizeChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.SpeedSize = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnSizeJitterChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.SizeJitter = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnSpeedOpacityChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.SpeedOpacity = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnOpacityJitterChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.OpacityJitter = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAngleFollowDirectionChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AngleFollowDirection = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAngleJitterChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AngleJitter = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnPressureScatterChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.PressureScatter = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnScatterJitterChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ScatterJitter = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTextureIdChanged(string value)
    {
        OnPropertyChanged(nameof(HasTexture));
        OnPropertyChanged(nameof(SelectedTextureIndex));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureId = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnTextureDepthChanged(double value)
    {
        OnPropertyChanged(nameof(TextureDepthPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureDepth = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnTextureScaleChanged(double value)
    {
        OnPropertyChanged(nameof(TextureScalePercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureScale = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnTextureAngleChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureAngle = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTextureInvertChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureInvert = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAtLeastOnePixelChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AtLeastOnePixel = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTipIdChanged(string value)
    {
        OnPropertyChanged(nameof(SelectedTipIndex));
        OnPropertyChanged(nameof(IsCircleTip));
        OnPropertyChanged(nameof(IsMaterialTip));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TipId = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnThicknessChanged(double value)
    {
        OnPropertyChanged(nameof(ThicknessPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.Thickness = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnThicknessDirectionChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ThicknessDirection = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnFlipHorizontalChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.FlipHorizontal = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnFlipVerticalChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.FlipVertical = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAdjustDensityByGapChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AdjustDensityByGap = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnColorJitterPerDabChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ColorJitterPerDab = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnJitterHueChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.JitterHue = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnJitterSaturationChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.JitterSaturation = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnJitterLuminosityChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.JitterLuminosity = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnJitterSubColorChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.JitterSubColor = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnColorJitterPerStrokeChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ColorJitterPerStroke = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnStrokeJitterHueChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.StrokeJitterHue = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnStrokeJitterSaturationChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.StrokeJitterSaturation = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnStrokeJitterLuminosityChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.StrokeJitterLuminosity = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnStrokeJitterSubColorChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.StrokeJitterSubColor = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnStartEndTargetChanged(int value)
    {
        OnPropertyChanged(nameof(HasStartEnd));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.StartEndTarget = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnStartEnabledChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.StartEnabled = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnStartLengthChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.StartLength = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnEndEnabledChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.EndEnabled = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnEndLengthChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.EndLength = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnStartEndBySpeedChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.StartEndBySpeed = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTextureBrightnessChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureBrightness = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTextureContrastChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureContrast = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTextureEmphasizeDensityChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureEmphasizeDensity = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTextureModeChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureMode = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnTextureApplyPerPlotChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.TextureApplyPerPlot = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnColorMixingChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ColorMixing = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnColorMixingModeChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ColorMixingMode = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAmountOfPaintChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AmountOfPaint = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnDensityOfPaintChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DensityOfPaint = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnColorStretchChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ColorStretch = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnPerceptualMixingChanged(bool value)
    {
        OnPropertyChanged(nameof(SelectedMixingSpaceIndex));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.PerceptualMixing = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnSprayingEnabledChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.SprayingEnabled = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnParticleSizeChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ParticleSize = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnParticleSizeLinkBrushChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ParticleSizeLinkBrush = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnParticleDensityChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ParticleDensity = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnSprayDeviationChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.SprayDeviation = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnParticleDirectionRandomChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.ParticleDirectionRandom = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnWatercolorEdgeChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.WatercolorEdge = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnWatercolorRangeChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.WatercolorRange = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnWatercolorOpacityChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.WatercolorOpacity = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnWatercolorDarknessChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.WatercolorDarkness = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnDualBrushEnabledChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualBrushEnabled = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnDualBrushModeChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualBrushMode = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnDualBrushSizeChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualBrushSize = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnDualLinkMainSizeChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualLinkMainSize = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnDualTipIdChanged(string value)
    {
        OnPropertyChanged(nameof(SelectedDualTipIndex));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualTipId = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnDualHardnessChanged(double value)
    {
        OnPropertyChanged(nameof(DualHardnessPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualHardness = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnDualThicknessChanged(double value)
    {
        OnPropertyChanged(nameof(DualThicknessPercent));
        if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualThickness = value;
        if (!_syncing) RaiseBrushChanged();
    }
    partial void OnDualAngleDegreesChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualAngleDegrees = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnDualSpacingChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualSpacing = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnDualScatterPercentChanged(double value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.DualScatterPercent = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnEraseAllLayersChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.EraseAllLayers = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAntiOverflowChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AntiOverflow = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnAntiOverflowToleranceChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.AntiOverflowTolerance = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnSharpAnglesChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.SharpAngles = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnPostCorrectionChanged(bool value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.PostCorrection = value; if (!_syncing) RaiseBrushChanged(); }
    partial void OnPostCorrectionStrengthChanged(int value) { if (!_syncing && ActiveSubTool is not null) ActiveSubTool.PostCorrectionStrength = value; if (!_syncing) RaiseBrushChanged(); }

    public void SetPressureSizeCurve(float[]? xyPairs)
    {
        if (ActiveSubTool is null) return;
        ActiveSubTool.PressureSizeCurve = xyPairs?.ToArray();
        RaiseBrushChanged();
    }

    public void SetPressureOpacityCurve(float[]? xyPairs)
    {
        if (ActiveSubTool is null) return;
        ActiveSubTool.PressureOpacityCurve = xyPairs?.ToArray();
        RaiseBrushChanged();
    }

    public BrushConfig BuildConfig(ColorRgba color, bool erase) => new()
    {
        Size = (float)Math.Clamp(Size, 0.5, 1000.0),
        Hardness = (float)Math.Clamp(Hardness, 0.0, 1.0),
        Opacity = (float)Math.Clamp(Opacity, 0.01, 1.0),
        Flow = (float)Math.Clamp(Flow, 0.01, 1.0),
        Spacing = (float)Math.Clamp(Spacing, 0.02, 2.0),
        Antialias = Math.Clamp(Antialias, 0, 3),
        Stabilizer = Math.Clamp(Stabilizer, 0, 15),
        Taper = Math.Clamp(Taper, 0, 8),
        AdjustBySpeed = AdjustBySpeed,
        BlendMode = Math.Clamp(BlendMode, 0, 11),
        Erase = erase,
        WashMode = WashMode,
        Color = color,
        PressureSize = PressureSize,
        PressureSizeMin = (float)Math.Clamp(PressureSizeMin, 0.0, 1.0),
        PressureOpacity = PressureOpacity,
        PressureOpacityMin = (float)Math.Clamp(PressureOpacityMin, 0.0, 1.0),
        Spline = CentripetalSpline ? SplineKind.Centripetal : SplineKind.Uniform,
        Angle = (float)(AngleDegrees / 360.0),
        Scatter = (float)Math.Clamp(ScatterPercent / 100.0, 0.0, 3.0)
    };

    public BrushClassicExtras BuildClassicExtras(ColorRgba subColor) => new()
    {
        AtLeastOnePixel = AtLeastOnePixel,
        Thickness = (float)Math.Clamp(Thickness, 0.05, 1.0),
        ThicknessDirection = ThicknessDirection,
        FlipHorizontal = Math.Clamp(FlipHorizontal, 0, 2),
        FlipVertical = Math.Clamp(FlipVertical, 0, 2),
        AdjustDensityByGap = AdjustDensityByGap,
        SubColor = subColor,
        ColorJitterPerDab = ColorJitterPerDab,
        JitterHue = (float)Math.Clamp(JitterHue / 100.0, 0.0, 1.0),
        JitterSaturation = (float)Math.Clamp(JitterSaturation / 100.0, 0.0, 1.0),
        JitterLuminosity = (float)Math.Clamp(JitterLuminosity / 100.0, 0.0, 1.0),
        JitterSubColor = (float)Math.Clamp(JitterSubColor / 100.0, 0.0, 1.0),
        ColorJitterPerStroke = ColorJitterPerStroke,
        StrokeJitterHue = (float)Math.Clamp(StrokeJitterHue / 100.0, 0.0, 1.0),
        StrokeJitterSaturation = (float)Math.Clamp(StrokeJitterSaturation / 100.0, 0.0, 1.0),
        StrokeJitterLuminosity = (float)Math.Clamp(StrokeJitterLuminosity / 100.0, 0.0, 1.0),
        StrokeJitterSubColor = (float)Math.Clamp(StrokeJitterSubColor / 100.0, 0.0, 1.0),
        StartEndTarget = Math.Clamp(StartEndTarget, 0, 3),
        StartEnabled = StartEnabled,
        StartLength = (float)Math.Clamp(StartLength, 0.0, 400.0),
        EndEnabled = EndEnabled,
        EndLength = (float)Math.Clamp(EndLength, 0.0, 400.0),
        StartEndBySpeed = StartEndBySpeed,
        TextureBrightness = (float)Math.Clamp(TextureBrightness / 100.0, -1.0, 1.0),
        TextureContrast = (float)Math.Clamp(TextureContrast / 100.0, -1.0, 1.0),
        TextureEmphasizeDensity = TextureEmphasizeDensity,
        TextureMode = Math.Clamp(TextureMode, 0, 4),
        TextureApplyPerPlot = TextureApplyPerPlot,
        ColorMixing = ColorMixing,
        ColorMixingMode = Math.Clamp(ColorMixingMode, 0, 2),
        AmountOfPaint = (float)Math.Clamp(AmountOfPaint / 100.0, 0.0, 1.0),
        DensityOfPaint = (float)Math.Clamp(DensityOfPaint / 100.0, 0.02, 1.0),
        ColorStretch = (float)Math.Clamp(ColorStretch / 100.0, 0.0, 0.98),
        PerceptualMixing = PerceptualMixing,
        SprayingEnabled = SprayingEnabled,
        ParticleSize = (float)Math.Clamp(ParticleSize, 1.0, 200.0),
        ParticleSizeLinkBrush = ParticleSizeLinkBrush,
        ParticleDensity = Math.Clamp(ParticleDensity, 1, 12),
        SprayDeviation = (float)Math.Clamp(SprayDeviation / 100.0, 0.0, 1.0),
        ParticleDirectionRandom = ParticleDirectionRandom,
        WatercolorEdge = WatercolorEdge,
        WatercolorRange = (float)Math.Clamp(WatercolorRange, 1.0, 12.0),
        WatercolorOpacity = (float)Math.Clamp(WatercolorOpacity / 100.0, 0.0, 1.0),
        WatercolorDarkness = (float)Math.Clamp(WatercolorDarkness / 100.0, 0.0, 1.0),
        DualBrushEnabled = DualBrushEnabled,
        DualBrushMode = Math.Clamp(DualBrushMode, 0, 4),
        DualBrushSize = (float)Math.Clamp(DualBrushSize, 1.0, 500.0),
        DualLinkMainSize = DualLinkMainSize,
        DualHardness = (float)Math.Clamp(DualHardness, 0.0, 1.0),
        DualThickness = (float)Math.Clamp(DualThickness, 0.05, 1.0),
        DualAngle = (float)(DualAngleDegrees / 360.0),
        DualSpacing = (float)Math.Clamp(DualSpacing, 0.02, 2.0),
        DualScatter = (float)Math.Clamp(DualScatterPercent / 100.0, 0.0, 3.0),
        EraseAllLayers = EraseAllLayers,
        AntiOverflow = AntiOverflow,
        AntiOverflowTolerance = Math.Clamp(AntiOverflowTolerance, 0, 255),
        SharpAngles = SharpAngles,
        PostCorrection = PostCorrection,
        PostCorrectionStrength = Math.Clamp(PostCorrectionStrength, 1, 5)
    };

    /// <summary>
    /// Applies all Classic brush settings, bitmap tip, multi-sensor dynamics curves, and paper textures to the native engine.
    /// </summary>
    public void ApplyTo(StrokeController strokes, ColorRgba color, bool erase, ColorRgba? subColor = null)
    {
        var config = BuildConfig(color, erase);
        strokes.ApplyBrush(config);
        strokes.ApplyClassicExtras(BuildClassicExtras(subColor ?? ColorRgba.White));

        // Apply bitmap material tip (or clear to parametric Circle).
        var tip = BuiltInBrushTips.Find(TipId);
        if (tip is not null && tip.Width > 1 && tip.Height > 1)
            strokes.SetBrushTip(tip.Alpha, tip.Width, tip.Height);
        else
            strokes.SetBrushTip([], 0, 0);

        var dualTip = BuiltInBrushTips.Find(DualTipId);
        if (DualBrushEnabled && dualTip is not null && dualTip.Width > 1 && dualTip.Height > 1)
            strokes.SetDualBrushTip(dualTip.Alpha, dualTip.Width, dualTip.Height);
        else
            strokes.SetDualBrushTip([], 0, 0);

        // Apply paper texture (or clear if None).
        var tex = BuiltInBrushTextures.Find(TextureId);
        if (tex is not null && TextureDepth > 0.001)
        {
            strokes.SetBrushTexture(
                tex.Alpha, tex.Width, tex.Height,
                (float)Math.Clamp(TextureScale, 0.1, 8.0),
                (float)(TextureAngle / 360.0),
                (float)Math.Clamp(TextureDepth, 0.0, 1.0),
                TextureInvert);
        }
        else
        {
            strokes.SetBrushTexture([], 0, 0, 1f, 0f, 0f, false);
        }

        // Rebuild full multi-sensor dynamics table cleanly.
        strokes.ClearDynamics();

        // Size dynamics
        if (PressureSize)
        {
            float minSize = (float)Math.Clamp(PressureSizeMin, 0.0, 1.0);
            var curve = ActiveSubTool?.PressureSizeCurve;
            if (curve is { Length: >= 4 })
            {
                Span<float> shaped = stackalloc float[curve.Length];
                for (int i = 0; i < curve.Length; i += 2)
                {
                    shaped[i] = curve[i];
                    shaped[i + 1] = minSize + (1.0f - minSize) * curve[i + 1];
                }
                strokes.AddDynamicCurve(DynParam.Size, DynSensor.Pressure, shaped);
            }
            else
            {
                ReadOnlySpan<float> lin = [0f, minSize, 1f, 1f];
                strokes.AddDynamicCurve(DynParam.Size, DynSensor.Pressure, lin);
            }
        }
        if (SpeedSize)
        {
            ReadOnlySpan<float> speedCurve = [0f, 1f, 1f, 0.35f];
            strokes.AddDynamicCurve(DynParam.Size, DynSensor.Speed, speedCurve);
        }
        if (SizeJitter > 0.5)
        {
            float floor = (float)Math.Clamp(1.0 - SizeJitter / 100.0, 0.05, 1.0);
            ReadOnlySpan<float> randCurve = [0f, floor, 1f, 1f];
            strokes.AddDynamicCurve(DynParam.Size, DynSensor.Random, randCurve);
        }

        // Opacity dynamics
        if (PressureOpacity)
        {
            float minOp = (float)Math.Clamp(PressureOpacityMin, 0.0, 1.0);
            var opCurve = ActiveSubTool?.PressureOpacityCurve;
            if (opCurve is { Length: >= 4 })
            {
                Span<float> shaped = stackalloc float[opCurve.Length];
                for (int i = 0; i < opCurve.Length; i += 2)
                {
                    shaped[i] = opCurve[i];
                    shaped[i + 1] = minOp + (1.0f - minOp) * opCurve[i + 1];
                }
                strokes.AddDynamicCurve(DynParam.Opacity, DynSensor.Pressure, shaped);
            }
            else
            {
                ReadOnlySpan<float> lin = [0f, minOp, 1f, 1f];
                strokes.AddDynamicCurve(DynParam.Opacity, DynSensor.Pressure, lin);
            }
        }
        if (SpeedOpacity)
        {
            ReadOnlySpan<float> speedCurve = [0f, 1f, 1f, 0.40f];
            strokes.AddDynamicCurve(DynParam.Opacity, DynSensor.Speed, speedCurve);
        }
        if (OpacityJitter > 0.5)
        {
            float floor = (float)Math.Clamp(1.0 - OpacityJitter / 100.0, 0.05, 1.0);
            ReadOnlySpan<float> randCurve = [0f, floor, 1f, 1f];
            strokes.AddDynamicCurve(DynParam.Opacity, DynSensor.Random, randCurve);
        }

        // Angle dynamics
        if (AngleFollowDirection)
        {
            ReadOnlySpan<float> dirCurve = [0f, 0f, 1f, 1f];
            strokes.AddDynamicCurve(DynParam.Angle, DynSensor.Direction, dirCurve);
        }
        if (AngleJitter > 0.5)
        {
            float amt = (float)Math.Clamp(AngleJitter / 100.0, 0.0, 1.0);
            ReadOnlySpan<float> randAngle = [0f, 0f, 1f, amt];
            strokes.AddDynamicCurve(DynParam.Angle, DynSensor.Random, randAngle);
        }

        // Scatter dynamics
        if (ScatterPercent > 0.5)
        {
            if (PressureScatter)
            {
                ReadOnlySpan<float> pScat = [0f, 0.1f, 1f, 1f];
                strokes.AddDynamicCurve(DynParam.Scatter, DynSensor.Pressure, pScat);
            }
            if (ScatterJitter > 0.5)
            {
                float floor = (float)Math.Clamp(1.0 - ScatterJitter / 100.0, 0.0, 1.0);
                ReadOnlySpan<float> rScat = [0f, floor, 1f, 1f];
                strokes.AddDynamicCurve(DynParam.Scatter, DynSensor.Random, rScat);
            }
        }
    }
}
