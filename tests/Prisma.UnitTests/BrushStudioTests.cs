using Prisma.Application.Presets;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Infrastructure.Persistence;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

public sealed class BrushStudioTests
{
    [Fact]
    public void BrushTextureCAbi_ModulatesPaintedStrokePixels()
    {
        using var untextured = new PrismaEngine(128, 128, 72.0);
        using var textured = new PrismaEngine(128, 128, 72.0);
        untextured.Strokes.RasterBackend = RasterBackendKind.Scalar;
        textured.Strokes.RasterBackend = RasterBackendKind.Scalar;

        var brush = new BrushConfig
        {
            Size = 40f,
            Hardness = 1.0f,
            Opacity = 1.0f,
            Flow = 1.0f,
            Spacing = 0.25f,
            Antialias = 2,
            Color = new ColorRgba(20, 20, 20, 255)
        };

        untextured.Strokes.ApplyBrush(brush);
        untextured.Strokes.SetBrushTexture([], 0, 0, 1f, 0f, 0f, false);
        untextured.Strokes.Begin(64f, 64f, 1.0f, 0f);
        untextured.Strokes.End();
        untextured.Surface.Recomposite();

        var rough = BuiltInBrushTextures.Find("rough-paper");
        Assert.NotNull(rough);
        textured.Strokes.ApplyBrush(brush);
        textured.Strokes.SetBrushTexture(rough!.Alpha, rough.Width, rough.Height, 1.0f, 0f, 0.9f, false);
        textured.Strokes.Begin(64f, 64f, 1.0f, 0f);
        textured.Strokes.End();
        textured.Surface.Recomposite();

        byte[] bufA = new byte[128 * 128 * 4];
        byte[] bufB = new byte[128 * 128 * 4];
        untextured.Surface.ReadRgba8(new PixelRect(0, 0, 128, 128), bufA, 128 * 4);
        textured.Surface.ReadRgba8(new PixelRect(0, 0, 128, 128), bufB, 128 * 4);

        int diffPixels = 0;
        for (int i = 0; i < bufA.Length; i += 4)
        {
            if (Math.Abs(bufA[i] - bufB[i]) > 8)
                diffPixels++;
        }

        Assert.True(diffPixels > 50, $"Expected rough-paper texture to modulate >50 pixels, got {diffPixels}.");
    }

    [Fact]
    public void PresetStore_RoundTripsClassicBrushStudioFields()
    {
        string tempDir = Path.Combine(Path.GetTempPath(), "prisma_brush_studio_" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(tempDir);
        try
        {
            var store = new PresetStore(tempDir);
            var original = new BrushPreset(
                Id: "test-acrylic",
                Name: "Studio Acrylic Test",
                Tool: ToolKind.Brush,
                Order: 99,
                Size: 42,
                Hardness: 0.72,
                Opacity: 0.85,
                Flow: 0.65,
                Spacing: 0.12,
                Stabilizer: 5,
                Taper: 2,
                Antialias: 2,
                AdjustBySpeed: true,
                WashMode: false,
                FillTolerance: 32,
                PressureSize: true,
                PressureSizeMin: 0.15,
                PressureOpacity: true,
                PressureOpacityMin: 0.25,
                AngleDegrees: 45,
                ScatterPercent: 30,
                CentripetalSpline: true,
                PressureSizeCurve: [0f, 0f, 0.35f, 0.2f, 1f, 1f],
                Visibility: SubToolVisibility.BrushDefault,
                BlendMode: 1, // Multiply
                SpeedSize: true,
                SizeJitter: 18,
                PressureOpacityCurve: [0f, 0f, 0.5f, 0.7f, 1f, 1f],
                SpeedOpacity: true,
                OpacityJitter: 12,
                AngleFollowDirection: true,
                AngleJitter: 25,
                PressureScatter: true,
                ScatterJitter: 40,
                TextureId: "canvas-weave",
                TextureDepth: 0.65,
                TextureScale: 1.5,
                TextureAngle: 30,
                TextureInvert: true);

            store.Save(original);
            var loaded = store.Load().FirstOrDefault(p => p.Id == "test-acrylic");
            Assert.NotNull(loaded);
            Assert.Equal(1, loaded!.BlendMode);
            Assert.True(loaded.SpeedSize);
            Assert.Equal(18, loaded.SizeJitter);
            Assert.True(loaded.SpeedOpacity);
            Assert.Equal(12, loaded.OpacityJitter);
            Assert.True(loaded.AngleFollowDirection);
            Assert.Equal(25, loaded.AngleJitter);
            Assert.True(loaded.PressureScatter);
            Assert.Equal(40, loaded.ScatterJitter);
            Assert.Equal("canvas-weave", loaded.TextureId);
            Assert.Equal(0.65, loaded.TextureDepth, 3);
            Assert.Equal(1.5, loaded.TextureScale, 3);
            Assert.Equal(30, loaded.TextureAngle, 3);
            Assert.True(loaded.TextureInvert);
            Assert.NotNull(loaded.PressureOpacityCurve);
            Assert.Equal(6, loaded.PressureOpacityCurve!.Length);
        }
        finally
        {
            if (Directory.Exists(tempDir))
                Directory.Delete(tempDir, recursive: true);
        }
    }

    [Fact]
    public void BrushViewModel_ApplyTo_AppliesFullClassicDynamicsAndTexture()
    {
        string tempDir = Path.Combine(Path.GetTempPath(), "prisma_brush_vm_" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(tempDir);
        try
        {
            var vm = new BrushViewModel(new PresetStore(tempDir));
            vm.BlendMode = 1;
            vm.TextureId = "charcoal-noise";
            vm.TextureDepth = 0.8;
            vm.TextureScale = 1.25;
            vm.SpeedSize = true;
            vm.SizeJitter = 20;
            vm.PressureOpacity = true;
            vm.OpacityJitter = 15;
            vm.AngleFollowDirection = true;
            vm.AngleJitter = 10;
            vm.ScatterPercent = 35;
            vm.PressureScatter = true;
            vm.ScatterJitter = 20;

            using var engine = new PrismaEngine(128, 128, 72.0);
            engine.Strokes.RasterBackend = RasterBackendKind.Scalar;
            vm.ApplyTo(engine.Strokes, new ColorRgba(20, 20, 20, 255), erase: false);

            engine.Strokes.Begin(20f, 64f, 0.5f, 0f);
            engine.Strokes.Move(64f, 64f, 1.0f, 16f);
            engine.Strokes.Move(108f, 64f, 0.3f, 32f);
            engine.Strokes.End();
            engine.Surface.Recomposite();

            // Verify ink landed on canvas without throwing.
            var mid = engine.Strokes.PickColor(64, 64);
            Assert.True(mid.R < 250, $"Expected dark ink stroke near center, got R={mid.R}");
        }
        finally
        {
            if (Directory.Exists(tempDir))
                Directory.Delete(tempDir, recursive: true);
        }
    }

    [Fact]
    public void ColorJitterPerDab_ProducesDistinctColorsAlongSingleStroke()
    {
        using var engine = new PrismaEngine(256, 64, 72.0);
        engine.Strokes.RasterBackend = RasterBackendKind.Scalar;

        var brush = new BrushConfig
        {
            Size = 18f,
            Hardness = 1.0f,
            Opacity = 1.0f,
            Flow = 1.0f,
            Spacing = 0.8f,
            Antialias = 1,
            Color = new ColorRgba(220, 60, 60, 255)
        };
        engine.Strokes.ApplyBrush(brush);
        engine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with
        {
            ColorJitterPerDab = true,
            JitterHue = 1.0f
        });

        engine.Strokes.Begin(16f, 32f, 1.0f, 0f);
        engine.Strokes.Move(240f, 32f, 1.0f, 40f);
        engine.Strokes.End();
        engine.Surface.Recomposite();

        var distinctColors = new HashSet<uint>();
        for (int x = 16; x <= 240; x += 14)
        {
            var c = engine.Strokes.PickColor(x, 32);
            if (c.R != 255 || c.G != 255 || c.B != 255)
                distinctColors.Add(c.ToPackedRgba());
        }

        Assert.True(distinctColors.Count >= 3,
            $"Expected Color Jitter per dab to paint >=3 distinct hues along stroke, got {distinctColors.Count}.");
    }

    [Fact]
    public void TipThicknessAndMaterialTip_AlterStampedDabGeometry()
    {
        using var roundEngine = new PrismaEngine(128, 128, 72.0);
        using var flatEngine = new PrismaEngine(128, 128, 72.0);
        using var materialEngine = new PrismaEngine(128, 128, 72.0);
        roundEngine.Strokes.RasterBackend = RasterBackendKind.Scalar;
        flatEngine.Strokes.RasterBackend = RasterBackendKind.Scalar;
        materialEngine.Strokes.RasterBackend = RasterBackendKind.Scalar;

        var cfg = new BrushConfig
        {
            Size = 60f,
            Hardness = 1.0f,
            Opacity = 1.0f,
            Flow = 1.0f,
            Spacing = 0.25f,
            Antialias = 1,
            Color = new ColorRgba(20, 20, 20, 255)
        };

        roundEngine.Strokes.ApplyBrush(cfg);
        roundEngine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with { Thickness = 1.0f });
        roundEngine.Strokes.Begin(64f, 64f, 1.0f, 0f);
        roundEngine.Strokes.End();
        roundEngine.Surface.Recomposite();

        flatEngine.Strokes.ApplyBrush(cfg);
        flatEngine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with { Thickness = 0.25f });
        flatEngine.Strokes.Begin(64f, 64f, 1.0f, 0f);
        flatEngine.Strokes.End();
        flatEngine.Surface.Recomposite();

        var chisel = BuiltInBrushTips.Find("flat-chisel");
        Assert.NotNull(chisel);
        materialEngine.Strokes.ApplyBrush(cfg);
        materialEngine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with { Thickness = 1.0f });
        materialEngine.Strokes.SetBrushTip(chisel!.Alpha, chisel.Width, chisel.Height);
        materialEngine.Strokes.Begin(64f, 64f, 1.0f, 0f);
        materialEngine.Strokes.End();
        materialEngine.Surface.Recomposite();

        // At (64, 42) — 22px above center: inside 60px round dab, outside 25% flat dab!
        Assert.True(roundEngine.Strokes.PickColor(64, 42).R < 50);
        Assert.True(flatEngine.Strokes.PickColor(64, 42).R > 240);
        // Center of chisel material tip should be inked.
        Assert.True(materialEngine.Strokes.PickColor(64, 64).R < 50);
    }

    [Fact]
    public void ColorMixingPerceptual_BlendsCanvasPaintWithForeground()
    {
        using var engine = new PrismaEngine(128, 128, 72.0);
        engine.Strokes.RasterBackend = RasterBackendKind.Scalar;

        // 1. Lay down bright yellow paint on the active layer.
        var yellowBrush = new BrushConfig
        {
            Size = 50f, Hardness = 1.0f, Opacity = 1.0f, Flow = 1.0f, Spacing = 0.2f, Antialias = 1,
            Color = new ColorRgba(250, 230, 20, 255)
        };
        engine.Strokes.ApplyBrush(yellowBrush);
        engine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default);
        engine.Strokes.Begin(64f, 64f, 1.0f, 0f);
        engine.Strokes.End();

        // 2. Stroke pure blue across it with Perceptual OKLab Color Mixing.
        var blueMix = yellowBrush with { Size = 24f, Color = new ColorRgba(30, 60, 240, 255) };
        engine.Strokes.ApplyBrush(blueMix);
        engine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with
        {
            ColorMixing = true,
            ColorMixingMode = 0,
            AmountOfPaint = 0.45f,
            DensityOfPaint = 0.90f,
            ColorStretch = 0.50f,
            PerceptualMixing = true
        });
        engine.Strokes.Begin(50f, 64f, 1.0f, 0f);
        engine.Strokes.Move(78f, 64f, 1.0f, 20f);
        engine.Strokes.End();
        engine.Surface.Recomposite();

        var mixed = engine.Strokes.PickColor(64, 64);
        // Mixed blue (30,60,240) + yellow (250,230,20) in OKLab raises G significantly above pure blue's 60.
        Assert.True(mixed.G > 90 && mixed.B > 70 && mixed.B < 235,
            $"Expected perceptual blue+yellow mix with strong G & moderated B, got ({mixed.R},{mixed.G},{mixed.B}).");
    }

    [Fact]
    public void SprayingEffect_SpawnsMultipleDispersedParticles()
    {
        using var engine = new PrismaEngine(128, 128, 72.0);
        engine.Strokes.RasterBackend = RasterBackendKind.Scalar;

        var spray = new BrushConfig
        {
            Size = 70f, Hardness = 1.0f, Opacity = 1.0f, Flow = 1.0f, Spacing = 0.25f, Antialias = 1,
            Color = new ColorRgba(20, 20, 20, 255)
        };
        engine.Strokes.ApplyBrush(spray);
        engine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with
        {
            SprayingEnabled = true,
            ParticleSize = 6f,
            ParticleDensity = 10,
            SprayDeviation = 0.6f
        });
        engine.Strokes.Begin(64f, 64f, 1.0f, 0f);
        engine.Strokes.Move(72f, 64f, 1.0f, 16f);
        engine.Strokes.End();
        engine.Surface.Recomposite();

        int inked = 0;
        for (int y = 24; y < 104; y += 2)
            for (int x = 24; x < 104; x += 2)
                if (engine.Strokes.PickColor(x, y).R < 200)
                    inked++;

        Assert.True(inked >= 10 && inked < 800,
            $"Expected discrete sprayed particles across disk, got {inked} sampled inked pixels.");
    }

    [Fact]
    public void WatercolorEdge_DarkensRimAndUndoesAtomically()
    {
        using var engine = new PrismaEngine(128, 128, 72.0);
        engine.Strokes.RasterBackend = RasterBackendKind.Scalar;

        var wc = new BrushConfig
        {
            Size = 56f, Hardness = 1.0f, Opacity = 0.65f, Flow = 1.0f, Spacing = 0.2f, Antialias = 1,
            Color = new ColorRgba(120, 160, 220, 255)
        };
        engine.Strokes.ApplyBrush(wc);
        engine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with
        {
            WatercolorEdge = true,
            WatercolorRange = 4f,
            WatercolorOpacity = 0.90f,
            WatercolorDarkness = 0.80f
        });
        engine.Strokes.Begin(64f, 64f, 1.0f, 0f);
        engine.Strokes.End();
        engine.Surface.Recomposite();

        var center = engine.Strokes.PickColor(64, 64);
        var rim = engine.Strokes.PickColor(64 + 26, 64);
        // Rim should be noticeably darker (lower luminance) than the interior!
        int centerLum = center.R + center.G + center.B;
        int rimLum = rim.R + rim.G + rim.B;
        Assert.True(rimLum < centerLum - 20,
            $"Expected watercolor rim ({rim.R},{rim.G},{rim.B}) darker than center ({center.R},{center.G},{center.B}).");

        // Single Undo must remove BOTH body and watercolor edge cleanly.
        engine.Undo();
        engine.Surface.Recomposite();
        var afterUndo = engine.Strokes.PickColor(64 + 26, 64);
        Assert.Equal(255, afterUndo.R);
        Assert.Equal(255, afterUndo.G);
        Assert.Equal(255, afterUndo.B);
    }

    [Fact]
    public void DualBrush_ModulatesPrimaryStrokeWithSecondaryTip()
    {
        using var single = new PrismaEngine(128, 128, 72.0);
        using var dual = new PrismaEngine(128, 128, 72.0);
        single.Strokes.RasterBackend = RasterBackendKind.Scalar;
        dual.Strokes.RasterBackend = RasterBackendKind.Scalar;

        var cfg = new BrushConfig
        {
            Size = 50f, Hardness = 1.0f, Opacity = 1.0f, Flow = 1.0f, Spacing = 0.2f, Antialias = 1,
            Color = new ColorRgba(20, 20, 20, 255)
        };

        single.Strokes.ApplyBrush(cfg);
        single.Strokes.ApplyClassicExtras(BrushClassicExtras.Default);
        single.Strokes.Begin(64f, 64f, 1.0f, 0f);
        single.Strokes.End();
        single.Surface.Recomposite();

        var chalk = BuiltInBrushTips.Find("chalk-dab");
        Assert.NotNull(chalk);
        dual.Strokes.ApplyBrush(cfg);
        dual.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with
        {
            DualBrushEnabled = true,
            DualBrushMode = 0, // Multiply
            DualLinkMainSize = true
        });
        dual.Strokes.SetDualBrushTip(chalk!.Alpha, chalk.Width, chalk.Height);
        dual.Strokes.Begin(64f, 64f, 1.0f, 0f);
        dual.Strokes.End();
        dual.Surface.Recomposite();

        byte[] a = new byte[128 * 128 * 4];
        byte[] b = new byte[128 * 128 * 4];
        single.Surface.ReadRgba8(new PixelRect(0, 0, 128, 128), a, 128 * 4);
        dual.Surface.ReadRgba8(new PixelRect(0, 0, 128, 128), b, 128 * 4);

        int diffs = 0;
        for (int i = 0; i < a.Length; i += 4)
            if (Math.Abs(a[i] - b[i]) > 15) diffs++;

        Assert.True(diffs > 80, $"Expected Dual Brush chalk tip to modulate >80 pixels, got {diffs}.");
    }

    [Fact]
    public void AntiOverflow_BlocksPaintFromCrossingReferenceLayerLine()
    {
        using var engine = new PrismaEngine(128, 128, 72.0);
        engine.Strokes.RasterBackend = RasterBackendKind.Scalar;

        // Add a Reference line-art layer and draw a solid vertical wall at x = 64.
        int lineLayer = engine.Layers.Add("LineArt");
        engine.Layers.ActiveIndex = lineLayer;
        engine.Layers.SetReference(lineLayer, true);
        Assert.True(engine.Layers.IsReference(lineLayer));

        var wallBrush = new BrushConfig
        {
            Size = 8f, Hardness = 1.0f, Opacity = 1.0f, Flow = 1.0f, Spacing = 0.15f, Antialias = 0,
            Color = new ColorRgba(0, 0, 0, 255)
        };
        engine.Strokes.ApplyBrush(wallBrush);
        engine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default);
        engine.Strokes.Begin(64f, 0f, 1.0f, 0f);
        engine.Strokes.Move(64f, 127f, 1.0f, 20f);
        engine.Strokes.End();

        // Add a Color layer and stroke across x = 35 -> x = 95 with Anti-overflow enabled!
        int colorLayer = engine.Layers.Add("Color");
        engine.Layers.ActiveIndex = colorLayer;

        var paintBrush = new BrushConfig
        {
            Size = 24f, Hardness = 1.0f, Opacity = 1.0f, Flow = 1.0f, Spacing = 0.2f, Antialias = 1,
            Color = new ColorRgba(220, 40, 40, 255)
        };
        engine.Strokes.ApplyBrush(paintBrush);
        engine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with
        {
            AntiOverflow = true,
            AntiOverflowTolerance = 32
        });
        engine.Strokes.Begin(35f, 64f, 1.0f, 0f);
        engine.Strokes.Move(95f, 64f, 1.0f, 25f);
        engine.Strokes.End();
        engine.Surface.Recomposite();

        // Left side (x = 42) must be painted red; right side (x = 85) across the wall must stay white!
        var leftSide = engine.Strokes.PickColor(42, 64);
        var rightSide = engine.Strokes.PickColor(85, 64);
        Assert.True(leftSide.R > 180 && leftSide.G < 80, $"Expected red paint on start side, got ({leftSide.R},{leftSide.G},{leftSide.B}).");
        Assert.True(rightSide.R == 255 && rightSide.G == 255 && rightSide.B == 255,
            $"Expected Anti-overflow to keep opposite side white, got ({rightSide.R},{rightSide.G},{rightSide.B}).");
    }

    [Fact]
    public void EraseAllLayers_ErasesAcrossAllVisibleLayers()
    {
        using var engine = new PrismaEngine(128, 128, 72.0);
        engine.Reset(128, 128, 72.0, new ColorRgba(0, 0, 0, 0));
        engine.Strokes.RasterBackend = RasterBackendKind.Scalar;

        int layer1 = engine.Layers.Add("Layer A");
        engine.Layers.Fill(layer1, new ColorRgba(200, 40, 40, 255));
        int layer2 = engine.Layers.Add("Layer B");
        engine.Layers.Fill(layer2, new ColorRgba(40, 80, 200, 255));
        engine.Layers.ActiveIndex = layer2;

        var eraser = new BrushConfig
        {
            Size = 36f, Hardness = 1.0f, Opacity = 1.0f, Flow = 1.0f, Spacing = 0.2f, Antialias = 1,
            Erase = true, Color = ColorRgba.Black
        };
        engine.Strokes.ApplyBrush(eraser);
        engine.Strokes.ApplyClassicExtras(BrushClassicExtras.Default with { EraseAllLayers = true });
        engine.Strokes.Begin(64f, 64f, 1.0f, 0f);
        engine.Strokes.End();
        engine.Surface.Recomposite();

        // Center pixel should be completely transparent (alpha == 0) because BOTH layers were erased!
        var center = engine.Strokes.PickColor(64, 64);
        Assert.Equal(0, center.A);
    }

    [Fact]
    public void BrushFolders_FolderAndBrushShortcutsMoveAndPersistCleanly()
    {
        string tempDir = Path.Combine(Path.GetTempPath(), $"prisma-folders-{Guid.NewGuid():N}");
        string libFile = Path.Combine(tempDir, "brush-library.json");
        try
        {
            var presetStore = new PresetStore(tempDir);
            var libStore = new JsonBrushLibraryStore(libFile);
            var vm = new BrushViewModel(presetStore, libStore);

            // Default Airbrush folder comes pre-bound to 'A' and activates its brush immediately!
            var airFolder = vm.Folders.FirstOrDefault(f => f.Id == "airbrush");
            Assert.NotNull(airFolder);
            Assert.Equal("A", airFolder!.ShortcutKey);
            Assert.True(vm.TryActivateShortcut("A"));
            Assert.Contains(vm.ActiveSubTool!, airFolder.Brushes);

            // Create custom folder "Skin", bind 'S', move a brush into it, and verify 'S' activates it!
            var skinFolder = vm.CreateFolder("Skin", "S");
            var penFolder = vm.Folders.First(f => f.Id == "pen");
            var movedBrush = penFolder.Brushes[0];
            vm.MoveBrushToFolder(movedBrush, skinFolder);
            Assert.Contains(movedBrush, skinFolder.Brushes);
            Assert.DoesNotContain(movedBrush, penFolder.Brushes);

            // Assign individual shortcut '1' to movedBrush and toggle favorite.
            vm.SetBrushShortcut(movedBrush, "1");
            vm.ToggleFavorite(movedBrush);
            Assert.True(vm.TryActivateShortcut("1"));
            Assert.Same(movedBrush, vm.ActiveSubTool);

            // Switch away via 'A', then jump back via folder shortcut 'S'!
            Assert.True(vm.TryActivateShortcut("A"));
            Assert.NotSame(movedBrush, vm.ActiveSubTool);
            Assert.True(vm.TryActivateShortcut("S"));
            Assert.Same(movedBrush, vm.ActiveSubTool);

            // Reload from disk and verify custom folder, shortcuts, move, and favorite persisted!
            var vm2 = new BrushViewModel(presetStore, new JsonBrushLibraryStore(libFile));
            var skin2 = vm2.Folders.FirstOrDefault(f => f.Name == "Skin");
            Assert.NotNull(skin2);
            Assert.Equal("S", skin2!.ShortcutKey);
            var brush2 = skin2.Brushes.FirstOrDefault(b => b.Id == movedBrush.Id);
            Assert.NotNull(brush2);
            Assert.Equal("1", brush2!.ShortcutKey);
            Assert.True(brush2.IsFavorite);
        }
        finally
        {
            if (Directory.Exists(tempDir))
                Directory.Delete(tempDir, recursive: true);
        }
    }
}
