using System.Text.Json;
using Prisma.Application.Presets;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Infrastructure.Persistence;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

// The brush sub-tools are .ptl preset files: the factory ones embedded in the app and the
// user's own copies in the data folder. The catalog the app shows comes from them, and
// "save as default" writes the user's copy.
public sealed class PresetTests
{
    private static string TempRoot() =>
        Path.Combine(Path.GetTempPath(), "prisma_presets_test_" + Guid.NewGuid().ToString("N"));

    [Fact]
    public void FactoryPresets_ComeFromTheEmbeddedPtlFiles()
    {
        var store = new PresetStore(TempRoot());
        IReadOnlyList<BrushPreset> presets = store.Load();

        Assert.Equal(14, presets.Count);
        Assert.Equal(["G-Pen", "Mapping Pen", "Turnip Pen"],
            presets.Where(p => p.Tool == ToolKind.Pen).Select(p => p.Name));
        Assert.Equal(["Pencil", "Darker Pencil", "Rough Pencil"],
            presets.Where(p => p.Tool == ToolKind.Pencil).Select(p => p.Name));
        Assert.Equal(["Soft Brush", "Flat Marker", "Round Brush"],
            presets.Where(p => p.Tool == ToolKind.Brush).Select(p => p.Name));
        Assert.Equal(["Hard Eraser", "Soft Eraser", "Kneaded Eraser"],
            presets.Where(p => p.Tool == ToolKind.Eraser).Select(p => p.Name));
        Assert.Equal(["Bucket", "Exact Match"],
            presets.Where(p => p.Tool == ToolKind.Fill).Select(p => p.Name));

        BrushPreset gpen = presets.First(p => p.Name == "G-Pen");
        Assert.Equal("pen.gpen", gpen.Id);
        Assert.Equal(24, gpen.Size);
        Assert.Equal(0.1, gpen.Spacing);
        Assert.Equal(4, gpen.Stabilizer);
        Assert.Equal([0f, 0f, 0.25f, 0.12f, 0.55f, 0.42f, 1f, 1f], gpen.PressureSizeCurve);
        Assert.Equal(SubToolVisibility.PenDefault, gpen.Visibility);

        BrushPreset mapping = presets.First(p => p.Name == "Mapping Pen");
        Assert.Equal(SubToolVisibility.TaperedPenDefault, mapping.Visibility);

        BrushPreset hardEraser = presets.First(p => p.Name == "Hard Eraser");
        Assert.False(hardEraser.AdjustBySpeed);
        Assert.Equal(SubToolVisibility.EraserDefault, hardEraser.Visibility);

        BrushPreset bucket = presets.First(p => p.Name == "Bucket");
        Assert.Equal(32, bucket.FillTolerance);
        Assert.Equal(2, bucket.Antialias);
    }

    [Fact]
    public void BrushViewModel_CatalogIsThePresetFiles()
    {
        using var engine = new PrismaEngine(64, 64);
        var vm = TestWorkspace.Create(engine);

        Assert.Equal("G-Pen", vm.Brush.ActiveSubToolName);
        Assert.Equal(["G-Pen", "Mapping Pen", "Turnip Pen"],
            vm.Brush.CurrentSubTools.Select(s => s.Name));

        vm.SelectTool(ToolKind.Brush);
        Assert.Equal("Soft Brush", vm.Brush.ActiveSubToolName);
        Assert.Equal(3, vm.Brush.CurrentSubTools.Count);

        vm.SelectTool(ToolKind.Fill);
        Assert.Equal(["Bucket", "Exact Match"], vm.Brush.CurrentSubTools.Select(s => s.Name));
    }

    [Fact]
    public void Save_WritesAPtlThatShadowsTheFactoryPreset()
    {
        string root = TempRoot();
        var store = new PresetStore(root);
        BrushPreset gpen = store.Load().First(p => p.Name == "G-Pen");

        store.Save(gpen with
        {
            Size = 77,
            WashMode = true,
            Visibility = gpen.Visibility with { Spacing = true }
        });

        string file = Path.Combine(root, "pen", "G-Pen.ptl");
        Assert.True(File.Exists(file));
        string text = File.ReadAllText(file);
        Assert.Contains("\"name\": \"G-Pen\"", text);
        Assert.DoesNotContain("\"version\"", text);
        using (JsonDocument json = JsonDocument.Parse(text))
        {
            Assert.Equal(77, json.RootElement.GetProperty("size").GetDouble());
            Assert.True(json.RootElement.GetProperty("visibility").GetProperty("spacing").GetBoolean());
        }

        IReadOnlyList<BrushPreset> reloaded = new PresetStore(root).Load();
        Assert.Equal(14, reloaded.Count);
        BrushPreset again = reloaded.First(p => p.Name == "G-Pen");
        Assert.Equal(77, again.Size);
        Assert.True(again.WashMode);
        Assert.True(again.Visibility.Spacing);
        Assert.Equal(0, again.Order);
        Assert.Equal(9, reloaded.First(p => p.Name == "Mapping Pen").Size);
    }

    [Fact]
    public void SaveActiveSubToolDefault_PersistsTheUserPtl_SoANewWorkspaceLoadsIt()
    {
        string root = TempRoot();
        using (var engine = new PrismaEngine(64, 64))
        {
            var vm = TestWorkspace.Create(engine, presets: new PresetStore(root));
            vm.SelectTool(ToolKind.Pen);
            vm.Brush.Size = 36;
            vm.Brush.ShowSpacing = true;
            vm.Brush.SaveActiveSubToolDefault();
        }
        Assert.True(File.Exists(Path.Combine(root, "pen", "G-Pen.ptl")));

        using var engine2 = new PrismaEngine(64, 64);
        var reopened = TestWorkspace.Create(engine2, presets: new PresetStore(root));
        Assert.Equal(36, reopened.Brush.Size);
        Assert.True(reopened.Brush.ShowSpacing);
        reopened.Brush.Size = 99;
        reopened.Brush.ResetActiveSubTool();
        Assert.Equal(36, reopened.Brush.Size);
        Assert.True(reopened.Brush.ShowSpacing);
    }

    [Fact]
    public void AHandWrittenPtl_TakesDefaultsForMissingKeys_AndSortsAfterTheFactoryOnes()
    {
        string root = TempRoot();
        Directory.CreateDirectory(Path.Combine(root, "fill"));
        File.WriteAllText(Path.Combine(root, "fill", "My Fill.ptl"),
            """{"tool": "fill", "name": "My Fill", "fillTolerance": 7, "nonsense": 1}""");

        IReadOnlyList<BrushPreset> presets = new PresetStore(root).Load();
        BrushPreset mine = presets.First(p => p.Name == "My Fill");
        Assert.Equal(ToolKind.Fill, mine.Tool);
        Assert.Equal(7, mine.FillTolerance);
        Assert.Equal(24, mine.Size);
        Assert.Equal(1.0, mine.Hardness);
        Assert.True(mine.PressureSize);
        Assert.True(mine.CentripetalSpline);
        Assert.Null(mine.Order);
        Assert.Equal("fill.myfill", mine.Id);
        Assert.Equal(SubToolVisibility.PenDefault, mine.Visibility);
        Assert.Equal(["Bucket", "Exact Match", "My Fill"],
            presets.Where(p => p.Tool == ToolKind.Fill).Select(p => p.Name));
    }

    [Fact]
    public void ABrokenPtl_IsSkipped_AndTheOthersStay()
    {
        string root = TempRoot();
        Directory.CreateDirectory(Path.Combine(root, "pen"));
        File.WriteAllText(Path.Combine(root, "pen", "Broken.ptl"), "{ not json");
        File.WriteAllText(Path.Combine(root, "pen", "Wrong tool.ptl"),
            """{"tool": "wacom", "name": "Wrong tool"}""");

        Assert.Equal(14, new PresetStore(root).Load().Count);
    }
}
