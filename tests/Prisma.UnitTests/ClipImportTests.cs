using Prisma.Application.Ports;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Infrastructure.Persistence;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

public sealed class ClipImportTests
{
    private static string FixturePath =>
        Path.Combine(AppContext.BaseDirectory, "fixtures", "layers.clip");

    private static LayerSnapshot Find(IReadOnlyList<LayerSnapshot> layers, string name) =>
        Assert.Single(layers, layer => layer.Name == name);

    [Fact]
    public void LoadClip_RebuildsTheDocumentAndClassifiesEachLayer()
    {
        using var engine = new PrismaEngine(64, 64);
        engine.LoadClip(FixturePath);

        Assert.Equal(320, engine.Width);
        Assert.Equal(200, engine.Height);
        Assert.Equal(300.0, engine.Dpi);
        Assert.False(engine.IsModified);
        Assert.Equal(15, engine.Layers.Count);
        Assert.Equal(14, engine.Layers.ActiveIndex);

        var layers = engine.Layers.SnapshotTopDown();
        Assert.Equal(15, layers.Count);
        Assert.Equal("Folder A", layers[0].Name);
        Assert.Equal("Inside", layers[1].Name);
        Assert.Equal("Weird", layers[2].Name);
        Assert.Equal("Paper", layers[^1].Name);

        var folder = Find(layers, "Folder A");
        Assert.Equal(LayerKind.Folder, folder.Kind);
        Assert.Equal(LayerSupport.Partial, folder.Support);
        Assert.Equal("grouping is flattened", folder.SupportNote);

        var raster = Find(layers, "Raster");
        Assert.Equal(LayerKind.Raster, raster.Kind);
        Assert.Equal(LayerSupport.Full, raster.Support);
        Assert.Equal(string.Empty, raster.SupportNote);
        Assert.Equal(0.5f, raster.Opacity);
        Assert.Equal(7, raster.BlendMode); // the file stores Clip Studio's 14; Prisma's Overlay is 7

        var masked = Find(layers, "Masked");
        Assert.Equal(LayerKind.Raster, masked.Kind);
        Assert.Equal(LayerSupport.Partial, masked.Support);
        Assert.Equal("mask not implemented", masked.SupportNote);
        Assert.Equal(LayerKind.VectorStroke, Find(layers, "Stroke").Kind);
        Assert.Equal(LayerKind.VectorBalloon, Find(layers, "Balloon").Kind);
        Assert.Equal(LayerKind.VectorFill, Find(layers, "Fill").Kind);
        Assert.Equal(LayerKind.Text, Find(layers, "Text").Kind);
        Assert.Equal(LayerKind.GradientFill, Find(layers, "Gradient").Kind);
        Assert.Equal(LayerKind.Correction, Find(layers, "Tone 3").Kind);
        Assert.Equal("correction kind 3 not implemented", Find(layers, "Tone 3").SupportNote);
        Assert.Equal(LayerKind.ImageMaterial, Find(layers, "Material").Kind);
        Assert.Equal(LayerKind.Unknown, Find(layers, "Weird").Kind);
        Assert.Equal("unknown layer type 77", Find(layers, "Weird").SupportNote);
        Assert.False(Find(layers, "Hidden").Visible);

        var glow = Find(layers, "Glow");
        Assert.Equal(0, glow.BlendMode);
        Assert.Equal(LayerSupport.Partial, glow.Support);
        Assert.Equal("blend mode 10 has no equivalent", glow.SupportNote);

        // The pixels are in the document: Inside is opaque over the top-left corner, Raster's
        // first pixel lands at its offset (3, 2) plus the offscreen's (1, -1) = (4, 1), and the
        // hidden layer's pixels are read but not drawn.
        Assert.Equal(new ColorRgba(50, 60, 70, 255), engine.Strokes.PickColor(0, 0));
        Assert.Equal(new ColorRgba(60, 70, 70, 255), engine.Strokes.PickColor(1, 1));
        Assert.True(engine.Strokes.PickColor(4, 1).A > 0);
        Assert.Equal(0, engine.Strokes.PickColor(3, 1).A);
        Assert.Equal(0, engine.Strokes.PickColor(200, 100).A);
    }

    [Fact]
    public void LoadClip_LeavesTheDocumentAloneWhenTheFileCannotBeRead()
    {
        using var engine = new PrismaEngine(64, 64);

        var missing = Assert.Throws<PrismaEngineException>(() => engine.LoadClip(FixturePath + ".missing"));
        Assert.Contains("cannot open", missing.Message);
        Assert.Equal(64, engine.Width);
        Assert.Equal(1, engine.Layers.Count);

        string path = Path.Combine(Path.GetTempPath(), $"prisma_clip_test_{Guid.NewGuid():N}.clip");
        File.WriteAllText(path, "not a clip file");
        try
        {
            var notAContainer = Assert.Throws<PrismaEngineException>(() => engine.LoadClip(path));
            Assert.Contains("not a CSFCHUNK container", notAContainer.Message);
            Assert.Equal(64, engine.Width);
            Assert.Equal(1, engine.Layers.Count);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task OpenClip_ThroughTheWorkspace_MarksTheSupportOnEachLayer()
    {
        using var engine = new PrismaEngine(128, 128);
        var dialogs = new FakeFileDialogService { OpenPath = FixturePath };
        var vm = TestWorkspace.Create(engine, dialogs: dialogs);

        await vm.OpenAsync();

        Assert.Equal(320, vm.Engine.Width);
        Assert.Equal(15, vm.Layers.Items.Count);
        Assert.Equal("12 of 15 layers are not fully supported", vm.Layers.SupportNotice);
        Assert.True(vm.Layers.HasSupportNotice);
        Assert.False(vm.Status.HasNotice);

        var top = vm.Layers.Items[0];
        Assert.Equal("Folder A", top.Name);
        Assert.Equal(LayerKind.Folder, top.Kind);
        Assert.Equal("partial", top.SupportBadge);
        Assert.Equal("grouping is flattened", top.SupportTooltip);

        var raster = vm.Layers.Items.First(item => item.Name == "Raster");
        Assert.Equal(string.Empty, raster.SupportBadge);
        Assert.Equal(string.Empty, raster.SupportTooltip);
        Assert.Equal(1.0, raster.ContentOpacity);
        Assert.Equal("unsupported", vm.Layers.Items.First(item => item.Name == "Paper").SupportBadge);

        // The opened layers are not paint targets: the stroke is refused and the notice says why.
        Assert.Equal("Folder A", vm.Layers.SelectedLayer?.Name);
        int dirtyEvents = 0;
        vm.DirtyRectsAvailable += _ => dirtyEvents++;
        vm.BeginCanvasAction(10, 10, 1.0f, 0f, stylusEraser: false);
        vm.MoveCanvasAction(20, 10, 1.0f, 8f);
        vm.EndCanvasAction();
        Assert.Equal(0, dirtyEvents);
        Assert.False(vm.CanUndo);
        Assert.True(vm.Status.HasNotice);
        Assert.Contains("not supported yet", vm.Status.NoticeText);
    }
}
