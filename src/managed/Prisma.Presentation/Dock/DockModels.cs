namespace Prisma.Presentation.Dock;

public enum DockOrientation
{
    Horizontal,
    Vertical
}

public enum DockDropRelation
{
    None,
    Center,
    Left,
    Right,
    Top,
    Bottom
}

public static class DockPanelIds
{
    public const string ToolStrip = "toolstrip";
    public const string SubTools = "subtools";
    public const string ToolProperty = "toolproperty";
    public const string BrushSize = "brushsize";
    public const string Canvas = "canvas";
    public const string Navigator = "navigator";
    public const string Color = "color";
    public const string Layers = "layers";
    public const string DropPlaceholder = "__drop_placeholder__";
}

public sealed record DockPanelDefinition(
    string Id,
    string Title,
    bool Frameless = false,
    bool Closable = true,
    bool Dockable = true,
    bool Poppable = true,
    bool IsMainSurface = false,
    double MinSize = 120.0,
    double DefaultSize = 220.0,
    double Padding = 0.0);

public abstract record DockNode(double? Size, bool Fill, double Min)
{
    public abstract DockNode WithPlacement(double? size, bool fill, double min);
}

public sealed record DockSplitNode(
    DockOrientation Orientation,
    IReadOnlyList<DockNode> Children,
    double? Size = null,
    bool Fill = false,
    double Min = 0.0) : DockNode(Size, Fill, Min)
{
    public override DockNode WithPlacement(double? size, bool fill, double min) =>
        this with { Size = size, Fill = fill, Min = min };
}

public sealed record DockGroupNode(
    IReadOnlyList<string> Panels,
    int Current = 0,
    double? Size = null,
    bool Fill = false,
    double Min = 0.0) : DockNode(Size, Fill, Min)
{
    public int ClampedCurrent => Panels.Count == 0 ? 0 : Math.Clamp(Current, 0, Panels.Count - 1);
    public string ActivePanelId => Panels.Count == 0 ? string.Empty : Panels[ClampedCurrent];
    public string AnchorId => Panels.Count == 0 ? string.Empty : Panels[0];

    public override DockNode WithPlacement(double? size, bool fill, double min) =>
        this with { Size = size, Fill = fill, Min = min };
}

public sealed record FloatingPanelState(
    string Id,
    double X,
    double Y,
    double Width,
    double Height);
