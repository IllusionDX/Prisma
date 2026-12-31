using Prisma.Application.Ports;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Infrastructure.Persistence;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

public sealed class WorkspaceViewModelTests
{
    [Fact]
    public void PaintingAndLayers_WorkHeadlesslyThroughViewModel()
    {
        using var engine = new PrismaEngine(256, 256);
        var vm = TestWorkspace.Create(engine);

        vm.Color.SelectSwatch("#5B8DD6");
        Assert.Equal(new ColorRgba(0x5B, 0x8D, 0xD6, 0xFF), vm.Color.ActiveColor);

        vm.SelectTool(ToolKind.Pen);
        vm.Brush.Size = 20;
        vm.Brush.Hardness = 1.0;

        int dirtyEvents = 0;
        vm.DirtyRectsAvailable += _ => dirtyEvents++;

        vm.BeginCanvasAction(64, 64, 1.0f, 0f, stylusEraser: false);
        vm.MoveCanvasAction(96, 64, 1.0f, 16f);
        vm.EndCanvasAction();

        Assert.True(dirtyEvents > 0);
        Assert.True(vm.CanUndo);
        Assert.StartsWith("Untitled *", vm.Status.WindowTitle);

        vm.Layers.AddLayer();
        Assert.Equal(2, vm.Layers.Items.Count);

        vm.Undo();
        Assert.Equal(1, vm.Layers.Items.Count);
    }

    [Fact]
    public void CspSeparateTools_RememberIndependentSubToolAndSettings()
    {
        using var engine = new PrismaEngine(128, 128);
        var vm = TestWorkspace.Create(engine);

        vm.SelectTool(ToolKind.Pen);
        vm.Brush.Size = 42;

        vm.SelectTool(ToolKind.Eraser);
        Assert.NotEqual(42, vm.Brush.Size);
        vm.Brush.Size = 80;

        vm.SelectTool(ToolKind.Pen);
        Assert.Equal(42, vm.Brush.Size);

        vm.SelectTool(ToolKind.Eraser);
        Assert.Equal(80, vm.Brush.Size);
    }

    [Fact]
    public void UndoRightAfterLift_WithStabilizerAndTaper_UndoesLatestStrokeImmediately()
    {
        using var engine = new PrismaEngine(256, 256);
        var vm = TestWorkspace.Create(engine);

        vm.SelectTool(ToolKind.Pen);
        vm.Color.SetColor(ColorRgba.Black);
        vm.Brush.Size = 24;
        vm.Brush.Stabilizer = 6;
        vm.Brush.Taper = 4;

        // Draw stroke 1, lift with hover release still pending, then immediately hit Ctrl+Z!
        vm.BeginCanvasAction(80, 128, 1.0f, 0f, stylusEraser: false);
        vm.MoveCanvasAction(140, 128, 1.0f, 16f);
        vm.LiftCanvasAction(allowHoverRelease: true);

        Assert.True(vm.CanUndo);
        vm.UndoCommand.Execute(null);

        engine.Surface.Recomposite();
        Assert.Equal(ColorRgba.White, engine.Strokes.PickColor(110, 128));
        Assert.False(vm.CanUndo);
        Assert.True(vm.CanRedo);
    }

    [Fact]
    public void UndoRightAfterLift_WithTaperZero_UndoesFirstStrokeImmediately()
    {
        using var engine = new PrismaEngine(256, 256);
        var vm = TestWorkspace.Create(engine);

        // Default G-Pen has Stabilizer=4, Taper=0
        vm.SelectTool(ToolKind.Pen);
        vm.Color.SetColor(ColorRgba.Black);
        Assert.Equal(0, vm.Brush.Taper);

        vm.BeginCanvasAction(80, 128, 1.0f, 0f, stylusEraser: false);
        vm.MoveCanvasAction(140, 128, 1.0f, 16f);
        vm.LiftCanvasAction(allowHoverRelease: true);

        // First stroke must already be committed and immediately undoable!
        Assert.False(vm.IsStrokeInFlight);
        Assert.True(engine.CanUndo);
        Assert.True(vm.CanUndo);

        vm.UndoCommand.Execute(null);
        engine.Surface.Recomposite();
        Assert.Equal(ColorRgba.White, engine.Strokes.PickColor(110, 128));
        Assert.False(vm.CanUndo);
        Assert.True(vm.CanRedo);
    }

    [Fact]
    public async Task MultiDocumentTabs_CreateSwitchCameraUndoAndClose_WorkIndependently()
    {
        using var engine = new PrismaEngine(128, 128);
        using var vm = TestWorkspace.Create(engine);

        Assert.Single(vm.Tabs);
        var tab1 = vm.ActiveTab!;
        Assert.Equal(128, vm.DocumentWidth);

        // Paint on tab 1 and set custom camera zoom/rotation
        vm.Viewport.SetZoom(2.5);
        vm.Viewport.SetRotation(30.0);
        vm.Layers.AddLayer();
        Assert.Equal(2, vm.Layers.Items.Count);
        Assert.True(tab1.IsModified);

        // Open a second tab with different dimensions (256x192)
        var tab2 = vm.CreateDocumentInNewTab(new NewDocumentRequest(256, 192, 300.0, true, DocumentFormat.Rgb8));
        Assert.Equal(2, vm.Tabs.Count);
        Assert.Same(tab2, vm.ActiveTab);
        Assert.Equal(256, vm.DocumentWidth);
        Assert.Equal(192, vm.DocumentHeight);
        Assert.Single(vm.Layers.Items);
        Assert.Equal(0.0, vm.Viewport.RotationDegrees);

        // Switch back to tab 1 -> restores 128x128, 2 layers, and 30° / 2.5x camera!
        vm.SwitchToTab(tab1);
        Assert.Same(tab1, vm.ActiveTab);
        Assert.Equal(128, vm.DocumentWidth);
        Assert.Equal(2, vm.Layers.Items.Count);
        Assert.Equal(2.5, vm.Viewport.Zoom, 3);
        Assert.Equal(30.0, vm.Viewport.RotationDegrees, 3);

        // NextTab cycles to tab 2; closing unmodified tab 2 returns to tab 1 cleanly
        vm.NextTab();
        Assert.Same(tab2, vm.ActiveTab);
        await vm.CloseTabAsync(tab2);
        Assert.Single(vm.Tabs);
        Assert.Same(tab1, vm.ActiveTab);

        // Closing the last remaining tab leaves zero open documents
        tab1.Engine.MarkSaved();
        await vm.CloseTabAsync(tab1);
        Assert.Empty(vm.Tabs);
        Assert.False(vm.HasOpenDocument);
        Assert.Empty(vm.Layers.Items);

        // Creating a new document from the empty workspace restores active document + layers cleanly
        var tab3 = vm.CreateDocumentInNewTab(new NewDocumentRequest(320, 240, 300.0, true, DocumentFormat.Rgb8));
        Assert.Single(vm.Tabs);
        Assert.Same(tab3, vm.ActiveTab);
        Assert.True(vm.HasOpenDocument);
        Assert.Equal(320, vm.DocumentWidth);
        Assert.Single(vm.Layers.Items);
    }

    [Fact]
    public void SubToolDetail_PerSubToolEyeVisibilityAndResetSaveDefaultsWork()
    {
        using var engine = new PrismaEngine(128, 128);
        var vm = TestWorkspace.Create(engine);

        vm.SelectTool(ToolKind.Pen);
        Assert.Equal("G-Pen", vm.Brush.ActiveSubToolName);
        Assert.False(vm.Brush.ShowBlendTipsDarken);

        // Pin BlendTipsDarken and change size on G-Pen
        vm.Brush.ShowBlendTipsDarken = true;
        vm.Brush.Size = 77;

        // Switching to Mapping Pen must keep Mapping Pen's own visibility independent
        var mappingPen = vm.Brush.CurrentSubTools.First(s => s.Name == "Mapping Pen");
        vm.Brush.SelectSubTool(mappingPen);
        Assert.False(vm.Brush.ShowBlendTipsDarken);

        // Switching back to G-Pen restores its pinned eye + size
        var gPen = vm.Brush.CurrentSubTools.First(s => s.Name == "G-Pen");
        vm.Brush.SelectSubTool(gPen);
        Assert.True(vm.Brush.ShowBlendTipsDarken);
        Assert.Equal(77, vm.Brush.Size);

        // Reset restores factory defaults
        vm.Brush.ResetActiveSubTool();
        Assert.False(vm.Brush.ShowBlendTipsDarken);
        Assert.Equal(24, vm.Brush.Size);

        // Save as default updates the reset baseline
        vm.Brush.Size = 36;
        vm.Brush.ShowSpacing = true;
        vm.Brush.SaveActiveSubToolDefault();

        vm.Brush.Size = 99;
        vm.Brush.ShowSpacing = false;
        vm.Brush.ResetActiveSubTool();
        Assert.Equal(36, vm.Brush.Size);
        Assert.True(vm.Brush.ShowSpacing);
    }
}
