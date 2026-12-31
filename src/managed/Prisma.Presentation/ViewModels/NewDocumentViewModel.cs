using CommunityToolkit.Mvvm.ComponentModel;
using Prisma.Application.Ports;
using Prisma.Engine;
using Prisma.Engine.Models;

namespace Prisma.Presentation.ViewModels;

// The New document dialog's numbers. The fields are read in whichever unit is chosen and
// converted here, so the document's own values (pixels and pixels per inch) are the only ones
// kept: switching the unit re-reads the same document in another unit instead of letting two
// sets of numbers drift apart. The format is the engine's pair: a color mode and a depth.
public sealed partial class NewDocumentViewModel : ObservableObject
{
    public const int MaxPixels = 40000;
    public const double MaxDpi = 4000.0;

    public static readonly IReadOnlyList<string> SizeUnits = ["px", "cm", "mm", "in"];
    public static readonly IReadOnlyList<string> ResolutionUnits = ["px/in", "px/cm"];
    // The engine's own names and order: the combo indices are the enum values underneath.
    public static readonly IReadOnlyList<string> ColorModes = PrismaEngine.ColorModeNames;
    public static readonly IReadOnlyList<string> ChannelDepths = PrismaEngine.ChannelDepthNames;

    [ObservableProperty] private int _widthPixels = 1600;
    [ObservableProperty] private int _heightPixels = 1200;
    [ObservableProperty] private double _dpi = 300.0;
    [ObservableProperty] private bool _whitePage = true;
    [ObservableProperty] private int _colorModeIndex;
    [ObservableProperty] private int _depthIndex;

    [ObservableProperty] private int _sizeUnitIndex;
    [ObservableProperty] private int _resolutionUnitIndex;
    [ObservableProperty] private double _widthValue = 1600.0;
    [ObservableProperty] private double _heightValue = 1200.0;
    [ObservableProperty] private double _resolutionValue = 300.0;

    public NewDocumentViewModel() : this(NewDocumentRequest.Default)
    {
    }

    public NewDocumentViewModel(NewDocumentRequest initial)
    {
        WidthPixels = Math.Clamp(initial.Width, 1, MaxPixels);
        HeightPixels = Math.Clamp(initial.Height, 1, MaxPixels);
        Dpi = Math.Clamp(initial.Dpi, 1.0, MaxDpi);
        WhitePage = initial.WhitePage;
        ColorModeIndex = Math.Clamp((int)initial.Format.Mode, 0, ColorModes.Count - 1);
        DepthIndex = Math.Clamp((int)initial.Format.Depth, 0, ChannelDepths.Count - 1);
        ShowSize();
        ShowResolution();
    }

    // The format the combo choices name.
    public DocumentFormat Format => new(
        (ColorMode)Math.Clamp(ColorModeIndex, 0, ColorModes.Count - 1),
        (ChannelDepth)Math.Clamp(DepthIndex, 0, ChannelDepths.Count - 1));

    // Pixels per unit of the size fields, which is what the resolution is for.
    public double SizeScale => SizeUnitIndex switch
    {
        1 => Dpi / 2.54,   // cm
        2 => Dpi / 25.4,   // mm
        3 => Dpi,          // in
        _ => 1.0           // px
    };

    public int ResolutionDecimals => ResolutionUnitIndex == 0 ? 0 : 2;

    public NewDocumentRequest Request => new(WidthPixels, HeightPixels, Dpi, WhitePage, Format);

    // The size fields were edited: the document follows in the unit in force.
    public void AdoptSize()
    {
        double scale = SizeScale;
        WidthPixels = Math.Clamp((int)Math.Round(WidthValue * scale), 1, MaxPixels);
        HeightPixels = Math.Clamp((int)Math.Round(HeightValue * scale), 1, MaxPixels);
    }

    public void AdoptResolution() =>
        Dpi = Math.Clamp(ResolutionUnitIndex == 0 ? ResolutionValue : ResolutionValue * 2.54, 1.0, MaxDpi);

    // The document's own numbers as the fields show them.
    public void ShowSize()
    {
        double scale = SizeScale;
        WidthValue = WidthPixels / scale;
        HeightValue = HeightPixels / scale;
    }

    public void ShowResolution() => ResolutionValue = ResolutionUnitIndex == 0 ? Dpi : Dpi / 2.54;

    // Reading the same size in another unit: adopt where we are, move, show it again.
    public void ChooseSizeUnit(int index)
    {
        AdoptSize();
        SizeUnitIndex = index;
        ShowSize();
    }

    public void ChooseResolutionUnit(int index)
    {
        AdoptResolution();
        ResolutionUnitIndex = index;
        ShowResolution();
        // With the size read in cm or inches the same physical size is a different number of
        // pixels: that is what a resolution means.
        AdoptSize();
        ShowSize();
    }
}
