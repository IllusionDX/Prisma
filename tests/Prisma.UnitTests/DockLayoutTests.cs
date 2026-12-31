using Prisma.Presentation.Dock;
using Xunit;

namespace Prisma.UnitTests;

public sealed class DockLayoutTests
{
    [Fact]
    public void DefaultLayout_HasAllPanels_AndMainSurfaceAlwaysClaimsFill()
    {
        var model = new DockLayoutModel();

        Assert.True(model.IsDocked(DockPanelIds.ToolStrip));
        Assert.True(model.IsDocked(DockPanelIds.SubTools));
        Assert.True(model.IsDocked(DockPanelIds.ToolProperty));
        Assert.True(model.IsDocked(DockPanelIds.BrushSize));
        Assert.True(model.IsDocked(DockPanelIds.Canvas));
        Assert.True(model.IsDocked(DockPanelIds.Navigator));
        Assert.True(model.IsDocked(DockPanelIds.Color));
        Assert.True(model.IsDocked(DockPanelIds.Layers));
        Assert.Empty(model.FloatingPanels);

        var root = Assert.IsType<DockSplitNode>(model.Root);
        Assert.Equal(DockOrientation.Horizontal, root.Orientation);

        // Exactly one child per split claims fill, and the canvas child owns it at root.
        int fillCount = root.Children.Count(c => c.Fill);
        Assert.Equal(1, fillCount);
        var canvasChild = root.Children.Single(c => c.Fill);
        Assert.True(model.HoldsMainSurface(canvasChild));
    }

    [Fact]
    public void DockPanel_Center_MergesIntoTabsAndSelectsNewTab()
    {
        var model = new DockLayoutModel();

        bool changed = model.DockPanel(DockPanelIds.Navigator, DockPanelIds.Color, DockDropRelation.Center);

        Assert.True(changed);
        var group = model.FindGroupOf(DockPanelIds.Color);
        Assert.NotNull(group);
        Assert.Equal([DockPanelIds.Color, DockPanelIds.Navigator], group.Panels);
        Assert.Equal(1, group.Current);
        Assert.Equal(DockPanelIds.Navigator, group.ActivePanelId);

        Assert.True(model.SelectTab(DockPanelIds.Color, 0));
        group = model.FindGroupOf(DockPanelIds.Color);
        Assert.Equal(DockPanelIds.Color, group!.ActivePanelId);
    }

    [Fact]
    public void DockPanel_SameSlotDrop_IsNoOp()
    {
        var model = new DockLayoutModel();
        int revBefore = model.Revision;

        // Navigator is directly above Color in the right vertical split; dropping Navigator
        // on Top of Color is the exact slot it already occupies.
        bool changed = model.DockPanel(DockPanelIds.Navigator, DockPanelIds.Color, DockDropRelation.Top);

        Assert.False(changed);
        Assert.Equal(revBefore, model.Revision);
    }

    [Fact]
    public void Float_Move_Resize_AndRedock_RoundTripsCleanly()
    {
        var model = new DockLayoutModel();

        Assert.True(model.FloatPanel(DockPanelIds.Color, 320, 180, 240, 280));
        Assert.False(model.IsDocked(DockPanelIds.Color));
        Assert.True(model.IsFloating(DockPanelIds.Color));
        Assert.True(model.IsPanelVisible(DockPanelIds.Color));

        model.MoveFloatingPanel(DockPanelIds.Color, 400, 210);
        model.ResizeFloatingPanel(DockPanelIds.Color, 400, 210, 300, 340);
        var state = model.GetFloatingPanel(DockPanelIds.Color);
        Assert.NotNull(state);
        Assert.Equal(400, state.X);
        Assert.Equal(210, state.Y);
        Assert.Equal(300, state.Width);
        Assert.Equal(340, state.Height);

        Assert.True(model.RedockPanel(DockPanelIds.Color));
        Assert.True(model.IsDocked(DockPanelIds.Color));
        Assert.False(model.IsFloating(DockPanelIds.Color));
    }

    [Fact]
    public void HideAndShowPanel_CollapsesDeadSplitsAndRestoresPanel()
    {
        var model = new DockLayoutModel();

        // Non-closable canvas & toolstrip cannot be hidden.
        Assert.False(model.HidePanel(DockPanelIds.Canvas));
        Assert.False(model.HidePanel(DockPanelIds.ToolStrip));

        Assert.True(model.HidePanel(DockPanelIds.Navigator));
        Assert.True(model.HidePanel(DockPanelIds.Color));
        Assert.False(model.IsPanelVisible(DockPanelIds.Navigator));
        Assert.False(model.IsPanelVisible(DockPanelIds.Color));
        Assert.True(model.IsDocked(DockPanelIds.Layers));

        // Layers survived as the sole child of the right split -> collapsed directly into root split.
        var root = Assert.IsType<DockSplitNode>(model.Root);
        Assert.Contains(root.Children, c => c is DockGroupNode g && g.Panels.Contains(DockPanelIds.Layers));

        // Showing Navigator & Color brings them back beside Layers.
        Assert.True(model.ShowPanel(DockPanelIds.Navigator));
        Assert.True(model.ShowPanel(DockPanelIds.Color));
        Assert.True(model.IsDocked(DockPanelIds.Navigator));
        Assert.True(model.IsDocked(DockPanelIds.Color));
    }

    [Fact]
    public void DockAtEdge_WrapsTreeAndPreservesCanvasFill()
    {
        var model = new DockLayoutModel();

        Assert.True(model.DockAtEdge(DockPanelIds.Color, DockDropRelation.Left, 240));
        var root = Assert.IsType<DockSplitNode>(model.Root);
        Assert.Equal(DockOrientation.Horizontal, root.Orientation);
        Assert.Equal(2, root.Children.Count);

        var leftEdge = Assert.IsType<DockGroupNode>(root.Children[0]);
        Assert.Equal([DockPanelIds.Color], leftEdge.Panels);
        Assert.False(leftEdge.Fill);
        Assert.Equal(240, leftEdge.Size);

        Assert.True(root.Children[1].Fill);
        Assert.True(model.HoldsMainSurface(root.Children[1]));

        // Dropping again on the same outer edge is a no-op.
        Assert.False(model.DockAtEdge(DockPanelIds.Color, DockDropRelation.Left, 240));
    }

    [Fact]
    public void NoteSpan_PersistsSplitterSize_AndResetRestoresDefaults()
    {
        var model = new DockLayoutModel();

        // Left column is child index 1 in the default root horizontal split.
        model.NoteSpan([1], 310);
        var leftCol = model.NodeAt([1]);
        Assert.NotNull(leftCol);
        Assert.Equal(310, leftCol.Size);

        // Moving an unrelated panel on the right preserves left column's resized width.
        Assert.True(model.FloatPanel(DockPanelIds.Navigator, 100, 100, 220, 180));
        Assert.Equal(310, model.NodeAt([1])!.Size);

        // Reset restores defaults and closes floating panels.
        model.Reset();
        Assert.Empty(model.FloatingPanels);
        Assert.Equal(222, model.NodeAt([1])!.Size);
    }

    [Fact]
    public void LiveReflowPreview_DoesNotMutateModel_AndPreservesCanvasFill()
    {
        var model = new DockLayoutModel();
        int revBefore = model.Revision;

        var baseTree = model.BuildTreeWithout(DockPanelIds.Color);
        Assert.NotNull(baseTree);
        Assert.Equal(revBefore, model.Revision);
        Assert.True(model.IsDocked(DockPanelIds.Color)); // Original model untouched!

        var preview = model.BuildPreviewTree(baseTree, DockPanelIds.ToolProperty, DockDropRelation.Right, 220, 440);
        var root = Assert.IsType<DockSplitNode>(preview);
        Assert.Equal(1, root.Children.Count(c => c.Fill));
        Assert.True(model.HoldsMainSurface(root.Children.Single(c => c.Fill)));
        Assert.Equal(revBefore, model.Revision);
    }
}
