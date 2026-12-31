using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Application.Presets;

namespace Prisma.Presentation.ViewModels;

public sealed partial class BrushViewModel
{
    [ObservableProperty] private SubToolDetailCategory _selectedDetailCategory = SubToolDetailCategory.BrushSize;
    [ObservableProperty] private string _helpTitle = "About parameter help";
    [ObservableProperty] private string _helpDescription = "Move cursor over any parameter to see its description.";

    public bool IsBrushSizeCategory => SelectedDetailCategory == SubToolDetailCategory.BrushSize;
    public bool IsInkCategory => SelectedDetailCategory == SubToolDetailCategory.Ink;
    public bool IsColorJitterCategory => SelectedDetailCategory == SubToolDetailCategory.ColorJitter;
    public bool IsAntiAliasingCategory => SelectedDetailCategory == SubToolDetailCategory.AntiAliasing;
    public bool IsBrushTipCategory => SelectedDetailCategory == SubToolDetailCategory.BrushTip;
    public bool IsSprayingCategory => SelectedDetailCategory == SubToolDetailCategory.Spraying;
    public bool IsStrokeCategory => SelectedDetailCategory == SubToolDetailCategory.Stroke;
    public bool IsTextureCategory => SelectedDetailCategory == SubToolDetailCategory.Texture;
    public bool IsDualBrushCategory => SelectedDetailCategory == SubToolDetailCategory.DualBrush;
    public bool IsWatercolorEdgeCategory => SelectedDetailCategory == SubToolDetailCategory.WatercolorEdge;
    public bool IsEraseCategory => SelectedDetailCategory == SubToolDetailCategory.Erase;
    public bool IsCorrectionCategory => SelectedDetailCategory == SubToolDetailCategory.Correction;
    public bool IsStartingAndEndingCategory => SelectedDetailCategory == SubToolDetailCategory.StartingAndEnding;
    public bool IsAntiOverflowCategory => SelectedDetailCategory == SubToolDetailCategory.AntiOverflow;

    public string CategoryDescription => SelectedDetailCategory switch
    {
        SubToolDetailCategory.BrushSize => "Settings for tool size (line width) and per-brush pressure/speed/jitter dynamics.",
        SubToolDetailCategory.Ink => "Settings for ink opacity, density flow, blending mode, and opacity dynamics.",
        SubToolDetailCategory.ColorJitter => "Vary drawing color per brush tip (dab) or per stroke across Hue, Saturation, Luminosity, and Sub Color.",
        SubToolDetailCategory.AntiAliasing => "Controls edge smoothing strength along the rim of every stroke.",
        SubToolDetailCategory.BrushTip => "Tip shape (Circle / Material), hardness, thickness/flatness, rotation, flip, and density compensation.",
        SubToolDetailCategory.Spraying => "Settings for spraying/scattering brush tips away from the stroke centerline.",
        SubToolDetailCategory.Stroke => "Controls dab interval (gap), overlapping tip blending, and Catmull-Rom curve interpolation.",
        SubToolDetailCategory.Texture => "Applies seamless paper grain contrast, blend modes, and per-plot modulation to every stroke.",
        SubToolDetailCategory.DualBrush => "Combines a second brush tip and mask onto the main brush (Multiply, Darken, Subtract, Height, Overlay).",
        SubToolDetailCategory.WatercolorEdge => "Adds a wet darkened pigment rim around the boundary of every stroke (combine with Texture for watercolor).",
        SubToolDetailCategory.Erase => "Settings for erasing across the active layer or all visible layers simultaneously.",
        SubToolDetailCategory.Correction => "Stabilization, speed compensation, sharp angles, post correction, and hover release taper.",
        SubToolDetailCategory.StartingAndEnding => "Progressive fade-in and fade-out envelope at the start and end of every stroke.",
        SubToolDetailCategory.AntiOverflow => "Prevents brush strokes from crossing line art on layers marked as Reference Layer.",
        _ => string.Empty
    };

    public static IReadOnlyList<string> BrushBlendModes { get; } =
    [
        "Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten",
        "Color Dodge", "Color Burn", "Hard Light", "Soft Light", "Add", "Subtract"
    ];

    public IReadOnlyList<string> BuiltInTipNames =>
        BuiltInBrushTips.All.Select(t => t.DisplayName).ToArray();

    public static IReadOnlyList<string> ThicknessDirections { get; } = ["Horizontal", "Vertical"];
    public static IReadOnlyList<string> FlipModes { get; } = ["Off", "Random", "Reverse (Alternate)"];
    public static IReadOnlyList<string> TextureBlendModes { get; } = ["Normal", "Multiply", "Subtract", "Compare density", "Height"];
    public static IReadOnlyList<string> StartEndTargets { get; } = ["None", "Brush size", "Opacity", "Brush size & Opacity"];
    public static IReadOnlyList<string> ColorMixingModes { get; } = ["Blend", "Running color", "Smear"];
    public static IReadOnlyList<string> MixingColorSpaces { get; } = ["Standard (sRGB)", "Perceptual (OKLab)"];
    public static IReadOnlyList<string> DualBrushModes { get; } = ["Multiply", "Darken", "Subtract", "Height", "Overlay"];

    public int SelectedDualTipIndex
    {
        get
        {
            var all = BuiltInBrushTips.All;
            for (int i = 0; i < all.Count; i++)
                if (string.Equals(all[i].Id, DualTipId, StringComparison.OrdinalIgnoreCase))
                    return i;
            return 0;
        }
        set
        {
            var all = BuiltInBrushTips.All;
            if (value >= 0 && value < all.Count)
                DualTipId = all[value].Id;
        }
    }

    public double DualHardnessPercent
    {
        get => Math.Round(DualHardness * 100.0);
        set => DualHardness = Math.Clamp(value / 100.0, 0.0, 1.0);
    }

    public double DualThicknessPercent
    {
        get => Math.Round(DualThickness * 100.0);
        set => DualThickness = Math.Clamp(value / 100.0, 0.05, 1.0);
    }

    public int SelectedMixingSpaceIndex
    {
        get => PerceptualMixing ? 1 : 0;
        set => PerceptualMixing = value == 1;
    }

    public bool IsCircleTip => string.Equals(TipId, BuiltInBrushTips.CircleId, StringComparison.OrdinalIgnoreCase);
    public bool IsMaterialTip => !IsCircleTip;
    public bool HasStartEnd => StartEndTarget != 0;

    public int SelectedTipIndex
    {
        get
        {
            var all = BuiltInBrushTips.All;
            for (int i = 0; i < all.Count; i++)
                if (string.Equals(all[i].Id, TipId, StringComparison.OrdinalIgnoreCase))
                    return i;
            return 0;
        }
        set
        {
            var all = BuiltInBrushTips.All;
            if (value >= 0 && value < all.Count)
                TipId = all[value].Id;
        }
    }

    public double ThicknessPercent
    {
        get => Math.Round(Thickness * 100.0);
        set => Thickness = Math.Clamp(value / 100.0, 0.05, 1.0);
    }

    public IReadOnlyList<string> BuiltInTextureNames =>
        BuiltInBrushTextures.All.Select(t => t.DisplayName).ToArray();

    public bool HasTexture => !string.Equals(TextureId, BuiltInBrushTextures.NoneId, StringComparison.OrdinalIgnoreCase);

    public int SelectedTextureIndex
    {
        get
        {
            var all = BuiltInBrushTextures.All;
            for (int i = 0; i < all.Count; i++)
                if (string.Equals(all[i].Id, TextureId, StringComparison.OrdinalIgnoreCase))
                    return i;
            return 0;
        }
        set
        {
            var all = BuiltInBrushTextures.All;
            if (value >= 0 && value < all.Count)
                TextureId = all[value].Id;
        }
    }

    public double TextureDepthPercent
    {
        get => Math.Round(TextureDepth * 100.0);
        set => TextureDepth = Math.Clamp(value / 100.0, 0.0, 1.0);
    }

    public double TextureScalePercent
    {
        get => Math.Round(TextureScale * 100.0);
        set => TextureScale = Math.Clamp(value / 100.0, 0.25, 4.0);
    }

    public double PressureOpacityMinPercent
    {
        get => Math.Round(PressureOpacityMin * 100.0);
        set => PressureOpacityMin = Math.Clamp(value / 100.0, 0.0, 1.0);
    }

    partial void OnSelectedDetailCategoryChanged(SubToolDetailCategory value)
    {
        OnPropertyChanged(nameof(IsBrushSizeCategory));
        OnPropertyChanged(nameof(IsInkCategory));
        OnPropertyChanged(nameof(IsColorJitterCategory));
        OnPropertyChanged(nameof(IsAntiAliasingCategory));
        OnPropertyChanged(nameof(IsBrushTipCategory));
        OnPropertyChanged(nameof(IsSprayingCategory));
        OnPropertyChanged(nameof(IsStrokeCategory));
        OnPropertyChanged(nameof(IsTextureCategory));
        OnPropertyChanged(nameof(IsDualBrushCategory));
        OnPropertyChanged(nameof(IsWatercolorEdgeCategory));
        OnPropertyChanged(nameof(IsEraseCategory));
        OnPropertyChanged(nameof(IsCorrectionCategory));
        OnPropertyChanged(nameof(IsStartingAndEndingCategory));
        OnPropertyChanged(nameof(IsAntiOverflowCategory));
        OnPropertyChanged(nameof(CategoryDescription));
    }

    [RelayCommand]
    public void SelectDetailCategory(SubToolDetailCategory category) => SelectedDetailCategory = category;

    public void SetParameterHelp(string title, string description)
    {
        HelpTitle = title;
        HelpDescription = description;
    }

    public void ClearParameterHelp()
    {
        HelpTitle = "About parameter help";
        HelpDescription = "Move cursor over any parameter to see its description.";
    }

    [RelayCommand]
    public void ResetActiveSubTool()
    {
        if (ActiveSubTool is null) return;
        ActiveSubTool.ResetToDefault();
        LoadSubTool(ActiveSubTool);
    }

    [RelayCommand]
    public void SaveActiveSubToolDefault()
    {
        if (ActiveSubTool is null) return;
        ActiveSubTool.SaveCurrentAsDefault();
        try
        {
            // The default is the user's own .ptl: what is saved is what a restart loads.
            _presets.Save(ActiveSubTool.ToPreset());
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            SetParameterHelp("Not saved", $"{ActiveSubToolName} keeps this session's settings only: {ex.Message}");
            return;
        }
        SetParameterHelp("Saved as default", $"Saved current settings and visibility as default for {ActiveSubToolName}.");
    }

    // ---- Per-SubTool Eye-Toggle Visibility (Show in Tool Property) ----

    private SubToolVisibility Vis => ActiveSubTool?.Visibility ?? SubToolVisibility.PenDefault;

    private void UpdateVis(Func<SubToolVisibility, SubToolVisibility> mutate, string propName)
    {
        if (ActiveSubTool is null) return;
        ActiveSubTool.Visibility = mutate(ActiveSubTool.Visibility);
        OnPropertyChanged(propName);
    }

    public bool ShowSize
    {
        get => Vis.Size;
        set => UpdateVis(v => v with { Size = value }, nameof(ShowSize));
    }

    public bool ShowOpacity
    {
        get => Vis.Opacity;
        set => UpdateVis(v => v with { Opacity = value }, nameof(ShowOpacity));
    }

    public bool ShowAntialias
    {
        get => Vis.Antialias;
        set => UpdateVis(v => v with { Antialias = value }, nameof(ShowAntialias));
    }

    public bool ShowHardness
    {
        get => Vis.Hardness;
        set => UpdateVis(v => v with { Hardness = value }, nameof(ShowHardness));
    }

    public bool ShowFlow
    {
        get => Vis.Flow;
        set => UpdateVis(v => v with { Flow = value }, nameof(ShowFlow));
    }

    public bool ShowSpacing
    {
        get => Vis.Spacing;
        set => UpdateVis(v => v with { Spacing = value }, nameof(ShowSpacing));
    }

    public bool ShowStabilizer
    {
        get => Vis.Stabilizer;
        set => UpdateVis(v => v with { Stabilizer = value }, nameof(ShowStabilizer));
    }

    public bool ShowAdjustBySpeed
    {
        get => Vis.AdjustBySpeed;
        set => UpdateVis(v => v with { AdjustBySpeed = value }, nameof(ShowAdjustBySpeed));
    }

    public bool ShowTaper
    {
        get => Vis.Taper;
        set => UpdateVis(v => v with { Taper = value }, nameof(ShowTaper));
    }

    public bool ShowPressureSize
    {
        get => Vis.PressureSize;
        set => UpdateVis(v => v with { PressureSize = value }, nameof(ShowPressureSize));
    }

    public bool ShowMinSize
    {
        get => Vis.MinSize;
        set => UpdateVis(v => v with { MinSize = value }, nameof(ShowMinSize));
    }

    public bool ShowPressureOpacity
    {
        get => Vis.PressureOpacity;
        set => UpdateVis(v => v with { PressureOpacity = value }, nameof(ShowPressureOpacity));
    }

    public bool ShowBlendTipsDarken
    {
        get => Vis.BlendTipsDarken;
        set => UpdateVis(v => v with { BlendTipsDarken = value }, nameof(ShowBlendTipsDarken));
    }

    public bool ShowAngle
    {
        get => Vis.Angle;
        set => UpdateVis(v => v with { Angle = value }, nameof(ShowAngle));
    }

    public bool ShowScatter
    {
        get => Vis.Scatter;
        set => UpdateVis(v => v with { Scatter = value }, nameof(ShowScatter));
    }

    private void NotifyVisibilityChanged()
    {
        OnPropertyChanged(nameof(ShowSize));
        OnPropertyChanged(nameof(ShowOpacity));
        OnPropertyChanged(nameof(ShowAntialias));
        OnPropertyChanged(nameof(ShowHardness));
        OnPropertyChanged(nameof(ShowFlow));
        OnPropertyChanged(nameof(ShowSpacing));
        OnPropertyChanged(nameof(ShowStabilizer));
        OnPropertyChanged(nameof(ShowAdjustBySpeed));
        OnPropertyChanged(nameof(ShowTaper));
        OnPropertyChanged(nameof(ShowPressureSize));
        OnPropertyChanged(nameof(ShowMinSize));
        OnPropertyChanged(nameof(ShowPressureOpacity));
        OnPropertyChanged(nameof(ShowBlendTipsDarken));
        OnPropertyChanged(nameof(ShowAngle));
        OnPropertyChanged(nameof(ShowScatter));
    }
}
