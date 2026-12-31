using Prisma.Application.Tools;

namespace Prisma.Application.Presets;

// Per-SubTool eye-toggle visibility flags controlling which parameters appear in the main
// Tool Property palette (Clip Studio Paint Sub Tool Detail style). A .ptl preset carries
// these with its numbers.
public sealed record SubToolVisibility(
    bool Size = true,
    bool Opacity = true,
    bool Antialias = true,
    bool Hardness = false,
    bool Flow = false,
    bool Spacing = false,
    bool Stabilizer = true,
    bool AdjustBySpeed = true,
    bool Taper = false,
    bool PressureSize = false,
    bool MinSize = false,
    bool PressureOpacity = false,
    bool BlendTipsDarken = false,
    bool Angle = false,
    bool Scatter = false)
{
    public static SubToolVisibility PenDefault => new(
        Size: true, Opacity: true, Antialias: true,
        Stabilizer: true, AdjustBySpeed: true);

    public static SubToolVisibility TaperedPenDefault => new(
        Size: true, Opacity: true, Antialias: true,
        Stabilizer: true, Taper: true, AdjustBySpeed: true);

    public static SubToolVisibility PencilDefault => new(
        Size: true, Opacity: true, Hardness: true, Antialias: true,
        Stabilizer: true, Taper: true);

    public static SubToolVisibility BrushDefault => new(
        Size: true, Opacity: true, Hardness: true, Flow: true,
        Antialias: true, Stabilizer: true);

    public static SubToolVisibility EraserDefault => new(
        Size: true, Opacity: true, Hardness: true, Antialias: true);

    // What a preset written without a visibility block shows: the rows its tool usually has.
    public static SubToolVisibility DefaultFor(ToolKind tool) => tool switch
    {
        ToolKind.Pencil => PencilDefault,
        ToolKind.Brush => BrushDefault,
        ToolKind.Eraser => EraserDefault,
        _ => PenDefault
    };
}
