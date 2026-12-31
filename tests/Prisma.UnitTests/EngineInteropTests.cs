using Prisma.Engine;
using Prisma.Engine.Models;
using Xunit;

namespace Prisma.UnitTests;

public sealed class EngineInteropTests
{
    [Fact]
    public void NewDocument_IsOneWhiteLayer_AndClean()
    {
        using var engine = new PrismaEngine(256, 256, 300.0);

        Assert.Equal(256, engine.Width);
        Assert.Equal(256, engine.Height);
        Assert.Equal(300.0, engine.Dpi);
        Assert.Equal(1, engine.Layers.Count);
        Assert.Equal("Background", engine.Layers.GetName(0));
        Assert.Equal(0, engine.Layers.ActiveIndex);
        Assert.False(engine.IsModified);

        var center = engine.Strokes.PickColor(128, 128);
        Assert.Equal(ColorRgba.White, center);
    }

    [Fact]
    public void Reset_WithTransparentBackground_LeavesTheOneLayerEmpty()
    {
        using var engine = new PrismaEngine(64, 64, 300.0);
        engine.Reset(64, 64, 300.0, ColorRgba.Transparent);

        Assert.Equal(1, engine.Layers.Count);
        Assert.Equal("Background", engine.Layers.GetName(0));
        Assert.False(engine.IsModified);
        Assert.Equal(ColorRgba.Transparent, engine.Strokes.PickColor(32, 32));
    }

    [Fact]
    public void LayerThumbnail_ShowsTheLayersOwnPixels_NotAPlaceholder()
    {
        using var engine = new PrismaEngine(64, 64, 300.0);

        // The white page: every thumbnail pixel is the white the layer holds.
        var white = engine.Layers.GetThumbnail(0, 8, 8)!;
        Assert.Equal(8, white.Width);
        Assert.Equal(8, white.Height);
        for (int i = 0; i < white.Rgba.Length; i += 4)
            Assert.Equal((byte)255, white.Rgba[i + 3]);
        Assert.Equal((byte)255, white.Rgba[(2 * 8 + 2) * 4]);

        // A transparent page: the thumbnail says so instead of showing white paper.
        engine.Reset(64, 64, 300.0, ColorRgba.Transparent);
        var empty = engine.Layers.GetThumbnail(0, 8, 8)!;
        for (int i = 3; i < empty.Rgba.Length; i += 4)
            Assert.Equal((byte)0, empty.Rgba[i]);

        // What was painted into the layer is what the preview shows.
        var red = new ColorRgba(220, 40, 50, 255);
        engine.Strokes.ApplyBrush(BrushConfig.Default with { Size = 40f, Hardness = 1f, Color = red });
        engine.Strokes.Begin(16f, 16f, 1.0f, 0f);
        engine.Strokes.Move(48f, 16f, 1.0f, 32f);
        engine.Strokes.End();
        var painted = engine.Layers.GetThumbnail(0, 8, 8)!;
        int redPixels = 0;
        for (int i = 0; i < painted.Rgba.Length; i += 4)
        {
            if (painted.Rgba[i + 3] > 128 && painted.Rgba[i] > 150) redPixels++;
        }
        Assert.True(redPixels > 0);
        Assert.Null(engine.Layers.GetThumbnail(99, 8, 8));
    }

    [Fact]
    public void Stroke_PaintsPixels_EmitsDirtyRects_AndSupportsUndoRedo()
    {
        using var engine = new PrismaEngine(256, 256);
        var red = new ColorRgba(220, 40, 50, 255);
        engine.Strokes.ApplyBrush(BrushConfig.Default with { Size = 24f, Hardness = 1f, Color = red });

        engine.Strokes.Begin(100f, 100f, 1.0f, 0f);
        engine.Strokes.Move(140f, 100f, 1.0f, 16f);
        engine.Strokes.End();

        var dirty = engine.Surface.TakeDirtyRects();
        Assert.NotEmpty(dirty);

        var painted = engine.Strokes.PickColor(120, 100);
        Assert.Equal(red.R, painted.R);
        Assert.Equal(red.G, painted.G);
        Assert.Equal(red.B, painted.B);
        Assert.True(engine.CanUndo);
        Assert.True(engine.IsModified);

        engine.Undo();
        engine.Surface.Recomposite();
        Assert.Equal(ColorRgba.White, engine.Strokes.PickColor(120, 100));
        Assert.True(engine.CanRedo);

        engine.Redo();
        engine.Surface.Recomposite();
        Assert.Equal(red, engine.Strokes.PickColor(120, 100));
    }

    [Fact]
    public void PressureSizeDynamic_LightTouchPaintsThinnerThanFullPressure()
    {
        using var engine = new PrismaEngine(256, 256);
        var black = ColorRgba.Black;
        engine.Strokes.ApplyBrush(BrushConfig.Default with
        {
            Size = 40f,
            Hardness = 1.0f,
            Color = black,
            PressureSize = true,
            PressureSizeMin = 0.05f,
            PressureOpacity = false
        });

        // Light pressure dot at (64, 128) -> radius ~ 4px (at x=64, y=128+12 should stay white!)
        engine.Strokes.Begin(64f, 128f, 0.15f, 0f);
        engine.Strokes.End();

        // Full pressure dot at (192, 128) -> radius ~ 20px (at x=192, y=128+12 must be black!)
        engine.Strokes.Begin(192f, 128f, 1.0f, 100f);
        engine.Strokes.End();

        engine.Surface.Recomposite();
        Assert.Equal(black, engine.Strokes.PickColor(64, 128));
        Assert.Equal(ColorRgba.White, engine.Strokes.PickColor(64, 140));
        Assert.Equal(black, engine.Strokes.PickColor(192, 140));
    }

    [Fact]
    public void CatmullRomAndTaperHoverRelease_CommitsCleanly()
    {
        using var engine = new PrismaEngine(256, 256);
        engine.Strokes.ApplyBrush(BrushConfig.Default with
        {
            Size = 20f,
            Hardness = 1.0f,
            Color = ColorRgba.Black,
            Stabilizer = 4,
            Taper = 4,
            Spline = SplineKind.Centripetal
        });

        engine.Strokes.Begin(40f, 128f, 0.8f, 0f);
        engine.Strokes.Move(80f, 110f, 0.9f, 8f);
        engine.Strokes.Move(120f, 140f, 1.0f, 16f);
        engine.Strokes.Move(160f, 128f, 0.7f, 24f);
        engine.Strokes.Lift();

        // Feed hover samples while releasing taper tail
        for (int i = 1; i <= 10 && engine.Strokes.IsReleasing; i++)
        {
            engine.Strokes.Move(160f + i * 4f, 128f, 0f, 24f + i * 8f);
        }
        engine.Strokes.Finish();

        Assert.False(engine.Strokes.IsReleasing);
        Assert.True(engine.CanUndo);
        Assert.NotEmpty(engine.Surface.TakeDirtyRects());
    }

    [Fact]
    public void OpaquePenAntialiasLevels_PreserveSmoothEdgeGradientWithDarkenTipsOff()
    {
        static int CountSoftEdgePixels(int antialias)
        {
            using var engine = new PrismaEngine(128, 128);
            engine.Strokes.ApplyBrush(BrushConfig.Default with
            {
                Size = 12f,
                Hardness = 1.0f,
                Opacity = 1.0f,
                Flow = 1.0f,
                Spacing = 0.10f,
                Antialias = antialias,
                WashMode = false,
                Color = ColorRgba.Black,
                PressureSize = false,
                PressureOpacity = false
            });

            engine.Strokes.Begin(20f, 36f, 1.0f, 0f);
            engine.Strokes.Move(108f, 76f, 1.0f, 16f);
            engine.Strokes.End();
            engine.Surface.Recomposite();

            int soft = 0;
            for (int y = 20; y <= 96; y++)
            {
                for (int x = 25; x <= 103; x++)
                {
                    byte r = engine.Strokes.PickColor(x, y).R;
                    if (r is > 20 and < 235) soft++;
                }
            }
            return soft;
        }

        int aa0 = CountSoftEdgePixels(0);
        int aa1 = CountSoftEdgePixels(1);
        int aa2 = CountSoftEdgePixels(2);
        int aa3 = CountSoftEdgePixels(3);

        Assert.Equal(0, aa0);
        Assert.True(aa1 > 0, $"Expected crisp AA=1 edge pixels, got {aa1}");
        Assert.True(aa2 > aa1, $"Expected AA=2 ({aa2}) smoother than AA=1 ({aa1})");
        Assert.True(aa3 > aa2, $"Expected AA=3 ({aa3}) smoother than AA=2 ({aa2})");
    }

    [Fact]
    public void RasterBackends_SwitchCleanlyAndProduceEquivalentStrokes()
    {
        static byte[] RenderStroke(RasterBackendKind kind)
        {
            using var engine = new PrismaEngine(256, 256);
            engine.Strokes.RasterBackend = kind;
            Assert.False(string.IsNullOrWhiteSpace(engine.Strokes.GetRasterBackendDescription()));

            engine.Strokes.ApplyBrush(BrushConfig.Default with
            {
                Size = 48f,
                Hardness = 0.75f,
                Opacity = 1.0f,
                Flow = 1.0f,
                Spacing = 0.12f,
                Antialias = 2,
                Stabilizer = 3,
                Taper = 0,
                WashMode = false,
                Color = new ColorRgba(24, 24, 32, 255),
                PressureSize = true,
                PressureSizeMin = 0.0f,
                PressureOpacity = false
            });

            engine.Strokes.Begin(32f, 128f, 0.1f, 0f);
            for (int i = 1; i <= 24; i++)
            {
                float t = i / 24f;
                engine.Strokes.Move(32f + t * 192f, 128f + MathF.Sin(t * 6.283185f) * 48f,
                    MathF.Sin(t * MathF.PI), i * 8f);
            }
            engine.Strokes.End();
            engine.Surface.Recomposite();

            byte[] pixels = new byte[256 * 256 * 4];
            var pin = System.Runtime.InteropServices.GCHandle.Alloc(pixels, System.Runtime.InteropServices.GCHandleType.Pinned);
            try
            {
                engine.Surface.ReadBgra8Premul(new PixelRect(0, 0, 256, 256), pin.AddrOfPinnedObject(), 256 * 4);
            }
            finally
            {
                pin.Free();
            }
            return pixels;
        }

        byte[] scalar = RenderStroke(RasterBackendKind.Scalar);
        byte[] sse2 = RenderStroke(RasterBackendKind.Sse2);
        byte[] avx2 = RenderStroke(RasterBackendKind.Avx2);
        byte[] gpu = RenderStroke(RasterBackendKind.VulkanCompute);
        byte[] d3d11 = RenderStroke(RasterBackendKind.D3D11Compute);
        byte[] auto = RenderStroke(RasterBackendKind.Auto);

        Assert.True(StrokeController.IsRasterBackendSupported(RasterBackendKind.Sse2));
        Assert.Equal(scalar, sse2);
        Assert.Equal(scalar, avx2);

        int maxGpuDiff = 0;
        for (int i = 0; i < scalar.Length; i++)
            maxGpuDiff = Math.Max(maxGpuDiff, Math.Abs(scalar[i] - gpu[i]));
        Assert.True(maxGpuDiff <= 1, $"GPU Compute max channel diff vs Scalar was {maxGpuDiff}");

        int maxD3D11Diff = 0;
        for (int i = 0; i < scalar.Length; i++)
            maxD3D11Diff = Math.Max(maxD3D11Diff, Math.Abs(scalar[i] - d3d11[i]));
        Assert.True(maxD3D11Diff <= 1, $"D3D11 Compute max channel diff vs Scalar was {maxD3D11Diff}");

        int maxAutoDiff = 0;
        for (int i = 0; i < scalar.Length; i++)
            maxAutoDiff = Math.Max(maxAutoDiff, Math.Abs(scalar[i] - auto[i]));
        Assert.True(maxAutoDiff <= 1, $"Auto backend max channel diff vs Scalar was {maxAutoDiff}");
    }

    [Fact]
    public async Task ConcurrentEngines_D3D11ComputeStrokesNeverInterfere()
    {
        if (!OperatingSystem.IsWindows()) return;
        Assert.True(StrokeController.IsRasterBackendSupported(RasterBackendKind.D3D11Compute));

        const int workers = 4;
        var colors = new ColorRgba[]
        {
            new(220, 30, 40, 255),
            new(30, 190, 50, 255),
            new(35, 70, 230, 255),
            new(210, 140, 20, 255),
        };

        static byte[] RenderForWorker(int workerId, ColorRgba color, RasterBackendKind kind, Barrier? sync)
        {
            using var engine = new PrismaEngine(256, 256);
            engine.Strokes.RasterBackend = kind;
            if (kind == RasterBackendKind.D3D11Compute)
            {
                Assert.Equal(RasterBackendKind.D3D11Compute, engine.Strokes.RasterBackend);
                Assert.Contains("D3D11", engine.Strokes.GetRasterBackendDescription(), StringComparison.OrdinalIgnoreCase);
            }

            engine.Strokes.ApplyBrush(BrushConfig.Default with
            {
                Size = 48f,
                Hardness = 0.75f,
                Opacity = 1.0f,
                Flow = 1.0f,
                Spacing = 0.12f,
                Antialias = 2,
                Stabilizer = 2,
                Taper = 0,
                WashMode = false,
                Color = color,
                PressureSize = true,
                PressureSizeMin = 0.1f,
                PressureOpacity = false
            });

            float yBase = 48f + workerId * 48f;
            engine.Strokes.Begin(28f, yBase, 0.5f, 0f);
            sync?.SignalAndWait();
            for (int i = 1; i <= 20; i++)
            {
                float t = i / 20f;
                engine.Strokes.Move(28f + t * 200f, yBase + MathF.Sin(t * 6.283185f + workerId) * 24f,
                    0.4f + 0.6f * MathF.Sin(t * MathF.PI), i * 8f);
                if (i == 10) sync?.SignalAndWait();
            }
            sync?.SignalAndWait();
            engine.Strokes.End();
            engine.Surface.Recomposite();

            byte[] pixels = new byte[256 * 256 * 4];
            var pin = System.Runtime.InteropServices.GCHandle.Alloc(pixels, System.Runtime.InteropServices.GCHandleType.Pinned);
            try
            {
                engine.Surface.ReadBgra8Premul(new PixelRect(0, 0, 256, 256), pin.AddrOfPinnedObject(), 256 * 4);
            }
            finally
            {
                pin.Free();
            }
            return pixels;
        }

        var refs = new byte[workers][];
        for (int w = 0; w < workers; w++)
            refs[w] = RenderForWorker(w, colors[w], RasterBackendKind.Scalar, null);

        var d3dResults = new byte[workers][];
        using var barrier = new Barrier(workers);
        var tasks = new Task[workers];
        for (int w = 0; w < workers; w++)
        {
            int id = w;
            tasks[w] = Task.Run(() =>
                d3dResults[id] = RenderForWorker(id, colors[id], RasterBackendKind.D3D11Compute, barrier));
        }
        await Task.WhenAll(tasks);

        for (int w = 0; w < workers; w++)
        {
            int maxDiff = 0;
            for (int i = 0; i < refs[w].Length; i++)
                maxDiff = Math.Max(maxDiff, Math.Abs(refs[w][i] - d3dResults[w][i]));
            Assert.True(maxDiff <= 1, $"Concurrent D3D11 engine {w} max channel diff vs Scalar was {maxDiff}");
        }
    }

    [Fact]
    public async Task ConcurrentEngines_GpuComputeStrokesNeverInterfere()
    {
        const int workers = 4;
        var colors = new ColorRgba[]
        {
            new(220, 30, 40, 255),
            new(30, 190, 50, 255),
            new(35, 70, 230, 255),
            new(210, 140, 20, 255),
        };

        static byte[] RenderForWorker(int workerId, ColorRgba color, RasterBackendKind kind, Barrier? sync)
        {
            using var engine = new PrismaEngine(256, 256);
            engine.Strokes.RasterBackend = kind;
            engine.Strokes.ApplyBrush(BrushConfig.Default with
            {
                Size = 42f,
                Hardness = 0.8f,
                Opacity = 1.0f,
                Flow = 1.0f,
                Spacing = 0.12f,
                Antialias = 2,
                Stabilizer = 2,
                Taper = 0,
                WashMode = false,
                Color = color,
                PressureSize = true,
                PressureSizeMin = 0.1f,
                PressureOpacity = false
            });

            float yBase = 48f + workerId * 48f;
            engine.Strokes.Begin(28f, yBase, 0.5f, 0f);
            sync?.SignalAndWait();
            for (int i = 1; i <= 20; i++)
            {
                float t = i / 20f;
                engine.Strokes.Move(28f + t * 200f, yBase + MathF.Sin(t * 6.283185f + workerId) * 24f,
                    0.4f + 0.6f * MathF.Sin(t * MathF.PI), i * 8f);
                if (i == 10) sync?.SignalAndWait();
            }
            sync?.SignalAndWait();
            engine.Strokes.End();
            engine.Surface.Recomposite();

            byte[] pixels = new byte[256 * 256 * 4];
            var pin = System.Runtime.InteropServices.GCHandle.Alloc(pixels, System.Runtime.InteropServices.GCHandleType.Pinned);
            try
            {
                engine.Surface.ReadBgra8Premul(new PixelRect(0, 0, 256, 256), pin.AddrOfPinnedObject(), 256 * 4);
            }
            finally
            {
                pin.Free();
            }
            return pixels;
        }

        // Reference strokes rendered sequentially on Scalar.
        var refs = new byte[workers][];
        for (int w = 0; w < workers; w++)
            refs[w] = RenderForWorker(w, colors[w], RasterBackendKind.Scalar, null);

        // Concurrent GPU Compute strokes synchronized mid-stroke with a Barrier so all 4
        // documents have active GPU stroke pools at the exact same instant.
        var gpuResults = new byte[workers][];
        using var barrier = new Barrier(workers);
        var tasks = new Task[workers];
        for (int w = 0; w < workers; w++)
        {
            int id = w;
            tasks[w] = Task.Run(() =>
                gpuResults[id] = RenderForWorker(id, colors[id], RasterBackendKind.VulkanCompute, barrier));
        }
        await Task.WhenAll(tasks);

        for (int w = 0; w < workers; w++)
        {
            int maxDiff = 0;
            for (int i = 0; i < refs[w].Length; i++)
                maxDiff = Math.Max(maxDiff, Math.Abs(refs[w][i] - gpuResults[w][i]));
            Assert.True(maxDiff <= 1, $"Concurrent GPU engine {w} max channel diff vs Scalar was {maxDiff}");
        }
    }

    [Fact]
    public void ExportPng_WritesValidPngSignature()
    {
        using var engine = new PrismaEngine(64, 64);
        string tempPath = Path.Combine(Path.GetTempPath(), $"prisma-unit-{Guid.NewGuid():N}.png");
        try
        {
            engine.Exporter.ExportPng(tempPath);
            byte[] bytes = File.ReadAllBytes(tempPath);
            Assert.True(bytes.Length > 32);
            // PNG magic header: 89 50 4E 47 0D 0A 1A 0A
            Assert.Equal(0x89, bytes[0]);
            Assert.Equal(0x50, bytes[1]);
            Assert.Equal(0x4E, bytes[2]);
            Assert.Equal(0x47, bytes[3]);
        }
        finally
        {
            if (File.Exists(tempPath)) File.Delete(tempPath);
        }
    }

    [System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
    private static extern IntPtr CreateWindowExW(
        uint dwExStyle, string lpClassName, string lpWindowName, uint dwStyle,
        int x, int y, int nWidth, int nHeight,
        IntPtr hWndParent, IntPtr hMenu, IntPtr hInstance, IntPtr lpParam);

    [System.Runtime.InteropServices.DllImport("user32.dll")]
    [return: System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.Bool)]
    private static extern bool DestroyWindow(IntPtr hWnd);

    [Fact]
    public void NativeViewport_D3D11BackendInitializesPresentsAndResizesOnWindows()
    {
        if (!OperatingSystem.IsWindows()) return;

        Assert.True(NativeViewport.IsBackendSupported(Prisma.Engine.Interop.ViewportBackendKind.D3D11));
        Assert.True(NativeViewport.IsBackendSupported(Prisma.Engine.Interop.ViewportBackendKind.Auto));

        IntPtr hwnd = CreateWindowExW(0, "STATIC", "PrismaD3D11Test", 0, 0, 0, 256, 256,
            IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
        Assert.NotEqual(IntPtr.Zero, hwnd);

        try
        {
            using var engine = new PrismaEngine(256, 256);
            using var vp = engine.CreateNativeViewport(hwnd, IntPtr.Zero, 256, 256,
                Prisma.Engine.Interop.ViewportBackendKind.D3D11);
            Assert.NotNull(vp);
            Assert.True(vp!.IsValid);
            Assert.Equal(Prisma.Engine.Interop.ViewportBackendKind.D3D11, vp.BackendKind);
            Assert.StartsWith("D3D11 FL", vp.BackendName);

            // Paint a stroke so dirty-tile UpdateSubresource path is exercised.
            engine.Strokes.Begin(128, 128, 1f, 0f);
            engine.Strokes.Move(160, 140, 1f, 10f);
            engine.Strokes.End();

            var cam = new Prisma.Engine.Interop.NativeViewportCamera { PanX = 0, PanY = 0, Zoom = 1f, Dpr = 1f };
            var cur = new Prisma.Engine.Interop.NativeViewportCursor { X = 128, Y = 128, RadiusPx = 12f, Kind = 1 };
            Assert.True(vp.Present(cam, cur));

            vp.Resize(320, 240);
            Assert.True(vp.Present(cam, cur));
        }
        finally
        {
            DestroyWindow(hwnd);
        }
    }

    [Fact]
    public void NativeViewport_OpenGL3BackendInitializesPresentsAndResizesOnWindows()
    {
        if (!OperatingSystem.IsWindows()) return;

        Assert.True(NativeViewport.IsBackendSupported(Prisma.Engine.Interop.ViewportBackendKind.OpenGL3));

        IntPtr hwnd = CreateWindowExW(0, "STATIC", "PrismaOpenGL3Test", 0, 0, 0, 256, 256,
            IntPtr.Zero, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
        Assert.NotEqual(IntPtr.Zero, hwnd);

        try
        {
            using var engine = new PrismaEngine(256, 256);
            using var vp = engine.CreateNativeViewport(hwnd, IntPtr.Zero, 256, 256,
                Prisma.Engine.Interop.ViewportBackendKind.OpenGL3);
            Assert.NotNull(vp);
            Assert.True(vp!.IsValid);
            Assert.Equal(Prisma.Engine.Interop.ViewportBackendKind.OpenGL3, vp.BackendKind);
            Assert.StartsWith("OpenGL ", vp.BackendName);

            engine.Strokes.Begin(128, 128, 1f, 0f);
            engine.Strokes.Move(160, 140, 1f, 10f);
            engine.Strokes.End();

            var cam = new Prisma.Engine.Interop.NativeViewportCamera { PanX = 0, PanY = 0, Zoom = 1f, Dpr = 1f };
            var cur = new Prisma.Engine.Interop.NativeViewportCursor { X = 128, Y = 128, RadiusPx = 12f, Kind = 1 };
            Assert.True(vp.Present(cam, cur));

            vp.Resize(320, 240);
            Assert.True(vp.Present(cam, cur));
        }
        finally
        {
            DestroyWindow(hwnd);
        }
    }

    [Fact]
    public void Selection_RectLassoAndBooleanOpsMaskPaintingAndFill()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, ColorRgba.White);

        // 1) Rectangle selection [20..60, 20..60]: fill red -> inside is red, outside stays white.
        engine.Selection.SelectRect(20, 20, 40, 40, Prisma.Engine.Interop.SelectionOp.Replace);
        Assert.True(engine.Selection.HasSelection);
        engine.Selection.Fill(new ColorRgba(220, 20, 20, 255));
        engine.Surface.Recomposite();

        var inside = engine.Strokes.PickColor(40, 40);
        var outside = engine.Strokes.PickColor(10, 10);
        Assert.Equal(220, inside.R);
        Assert.Equal(255, outside.R);
        Assert.Equal(255, outside.G);

        // 2) Lasso triangle selection: paint a huge brush across whole canvas -> clips strictly to triangle.
        engine.Reset(128, 128, 300.0, ColorRgba.White);
        float[] tri = [64f, 10f, 114f, 110f, 14f, 110f];
        engine.Selection.SelectLasso(tri, Prisma.Engine.Interop.SelectionOp.Replace);
        Assert.True(engine.Selection.HasSelection);

        engine.Strokes.ApplyBrush(new BrushConfig
        {
            Size = 180f,
            Hardness = 1f,
            Opacity = 1f,
            Flow = 1f,
            Spacing = 0.2f,
            Color = new ColorRgba(20, 40, 220, 255)
        });
        engine.Strokes.Begin(64, 64, 1f, 0f);
        engine.Strokes.End();
        engine.Surface.Recomposite();

        var inTri = engine.Strokes.PickColor(64, 80);   // centroid inside triangle
        var outTri = engine.Strokes.PickColor(15, 15);  // top-left corner outside triangle
        Assert.Equal(220, inTri.B);
        Assert.Equal(20, inTri.R);
        Assert.Equal(255, outTri.R);
        Assert.Equal(255, outTri.G);

        // 3) Invert + Clear -> clears outside, keeps inside untouched.
        engine.Selection.Invert();
        Assert.True(engine.Selection.HasSelection);
        engine.Selection.Clear();
        Assert.False(engine.Selection.HasSelection);
    }

    [Fact]
    public void Liquify_MultiLayerPushWarpsBothLayersAndUndoesAtomically()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, ColorRgba.Transparent);

        // Layer 0: red dot at (40, 64)
        engine.Strokes.ApplyBrush(new BrushConfig
        {
            Size = 20f, Hardness = 1f, Opacity = 1f, Flow = 1f, Spacing = 0.2f,
            Color = new ColorRgba(240, 20, 20, 255)
        });
        engine.Strokes.Begin(40, 64, 1f, 0f);
        engine.Strokes.End();

        // Layer 1: blue dot at (40, 64)
        engine.Layers.Add("Top");
        engine.Strokes.ApplyBrush(new BrushConfig
        {
            Size = 14f, Hardness = 1f, Opacity = 1f, Flow = 1f, Spacing = 0.2f,
            Color = new ColorRgba(20, 40, 240, 255)
        });
        engine.Strokes.Begin(40, 64, 1f, 0f);
        engine.Strokes.End();
        engine.Surface.Recomposite();

        // Before liquify: (70, 64) is transparent.
        Assert.Equal(0, engine.Strokes.PickColor(70, 64).A);

        // Multi-layer Push from (40, 64) -> (76, 64) across both visible layers!
        engine.Liquify.Begin(multiLayer: true);
        float px = 40f;
        for (int i = 1; i <= 6; i++)
        {
            float nx = 40f + i * 6f;
            engine.Liquify.Dab(nx, 64f, px, 64f, radius: 36f, strength: 0.9f, hardness: 0.4f,
                Prisma.Engine.Interop.LiquifyMode.Push, 1f);
            px = nx;
        }
        engine.Liquify.End();
        engine.Surface.Recomposite();

        // Both layers warped: blue (top layer) reached (70, 64), and hiding Layer 1 reveals red (layer 0) also moved!
        var topAt70 = engine.Strokes.PickColor(70, 64);
        Assert.True(topAt70.A > 150 && topAt70.B > 150, $"Expected blue on top layer at (70,64), got {topAt70}");

        engine.Layers.SetVisible(1, false);
        engine.Surface.Recomposite();
        var botAt70 = engine.Strokes.PickColor(70, 64);
        Assert.True(botAt70.A > 150 && botAt70.R > 150, $"Expected red on bottom layer at (70,64), got {botAt70}");

        // Show layer 1 again and verify ONE single Undo restores BOTH layers atomically!
        engine.Layers.SetVisible(1, true);
        engine.Undo(); // undo SetVisible(1, true)
        engine.Undo(); // undo SetVisible(1, false)
        engine.Undo(); // ONE atomic MultiTileEdit undo for Liquify!
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(70, 64).A);
    }

    [Fact]
    public void LoadPsd_ReadsLayersBlendModesClippingAndPixels()
    {
        // Construct a minimal, spec-compliant 2-layer RGB8 PSD in memory (raw channels + 300 DPI).
        string tmp = Path.Combine(Path.GetTempPath(), $"prisma-test-{Guid.NewGuid():N}.psd");
        try
        {
            using var ms = new MemoryStream();
            void WriteU16(ushort v) { ms.WriteByte((byte)(v >> 8)); ms.WriteByte((byte)v); }
            void WriteU32(uint v) { ms.WriteByte((byte)(v >> 24)); ms.WriteByte((byte)(v >> 16)); ms.WriteByte((byte)(v >> 8)); ms.WriteByte((byte)v); }
            void WriteAscii(string s) { foreach (char c in s) ms.WriteByte((byte)c); }

            // Header (26 bytes): 8BPS, v1, 6 zero bytes, 4 channels, 16x16, 8-bit, RGB(3)
            WriteAscii("8BPS");
            WriteU16(1);
            for (int i = 0; i < 6; i++) ms.WriteByte(0);
            WriteU16(4);
            WriteU32(16);
            WriteU32(16);
            WriteU16(8);
            WriteU16(3);

            // Color Mode Data (0)
            WriteU32(0);

            // Image Resources: 1005 ResolutionInfo (300 DPI = 300 << 16)
            using (var res = new MemoryStream())
            {
                void RU16(ushort v) { res.WriteByte((byte)(v >> 8)); res.WriteByte((byte)v); }
                void RU32(uint v) { res.WriteByte((byte)(v >> 24)); res.WriteByte((byte)(v >> 16)); res.WriteByte((byte)(v >> 8)); res.WriteByte((byte)v); }
                foreach (char c in "8BIM") res.WriteByte((byte)c);
                RU16(1005);
                res.WriteByte(0); res.WriteByte(0); // empty pascal name padded to 2 bytes
                RU32(16);
                RU32(300u << 16); // hRes
                RU16(1); RU16(1);
                RU32(300u << 16); // vRes
                RU16(1); RU16(1);
                byte[] rb = res.ToArray();
                WriteU32((uint)rb.Length);
                ms.Write(rb);
            }

            // Layer and Mask Info: 2 layers (Bottom "Base" red 16x16, Top "Shade" Multiply+Clipped blue 8x8 at (4,4))
            using (var li = new MemoryStream())
            {
                void LU16(ushort v) { li.WriteByte((byte)(v >> 8)); li.WriteByte((byte)v); }
                void LI16(short v) => LU16((ushort)v);
                void LU32(uint v) { li.WriteByte((byte)(v >> 24)); li.WriteByte((byte)(v >> 16)); li.WriteByte((byte)(v >> 8)); li.WriteByte((byte)v); }
                void LI32(int v) => LU32((uint)v);
                void LAscii(string s) { foreach (char c in s) li.WriteByte((byte)c); }

                LI16(2); // 2 layers

                void WriteLayerRec(int top, int left, int bottom, int right, string blend, byte opacity, byte clip, string name)
                {
                    int w = right - left, h = bottom - top;
                    uint chLen = (uint)(2 + w * h);
                    LI32(top); LI32(left); LI32(bottom); LI32(right);
                    LU16(4); // A, R, G, B
                    LI16(-1); LU32(chLen);
                    LI16(0); LU32(chLen);
                    LI16(1); LU32(chLen);
                    LI16(2); LU32(chLen);
                    LAscii("8BIM");
                    LAscii(blend);
                    li.WriteByte(opacity);
                    li.WriteByte(clip);
                    li.WriteByte(0); // visible
                    li.WriteByte(0);
                    int nameTotal = 1 + name.Length;
                    int namePad = (4 - (nameTotal & 3)) & 3;
                    LU32((uint)(4 + 4 + nameTotal + namePad));
                    LU32(0); // mask data
                    LU32(0); // blend ranges
                    li.WriteByte((byte)name.Length);
                    LAscii(name);
                    for (int p = 0; p < namePad; p++) li.WriteByte(0);
                }

                WriteLayerRec(0, 0, 16, 16, "norm", 255, 0, "Base");
                WriteLayerRec(4, 4, 12, 12, "mul ", 128, 1, "Shade");

                void WriteSolidChannel(int count, byte val)
                {
                    LU16(0); // raw
                    for (int i = 0; i < count; i++) li.WriteByte(val);
                }
                // Layer 0 ("Base"): RGBA = (200, 100, 50, 255)
                WriteSolidChannel(16 * 16, 255);
                WriteSolidChannel(16 * 16, 200);
                WriteSolidChannel(16 * 16, 100);
                WriteSolidChannel(16 * 16, 50);
                // Layer 1 ("Shade"): RGBA = (128, 128, 255, 255)
                WriteSolidChannel(8 * 8, 255);
                WriteSolidChannel(8 * 8, 128);
                WriteSolidChannel(8 * 8, 128);
                WriteSolidChannel(8 * 8, 255);

                byte[] lib = li.ToArray();
                uint pad = (uint)(lib.Length & 1);
                WriteU32((uint)(4 + lib.Length + pad));
                WriteU32((uint)lib.Length);
                ms.Write(lib);
                if (pad == 1) ms.WriteByte(0);
            }

            // Image Data Section (empty raw)
            WriteU16(0);
            for (int i = 0; i < 16 * 16 * 4; i++) ms.WriteByte(0);

            File.WriteAllBytes(tmp, ms.ToArray());

            using var engine = new PrismaEngine(8, 8);
            engine.LoadPsd(tmp);

            Assert.Equal(16, engine.Width);
            Assert.Equal(16, engine.Height);
            Assert.Equal(300.0, engine.Dpi, 1);
            Assert.Equal(2, engine.Layers.Count);

            var snaps = engine.Layers.SnapshotTopDown();
            var snap1 = snaps[0]; // top layer ("Shade")
            var snap0 = snaps[1]; // bottom layer ("Base")
            Assert.Equal("Base", snap0.Name);
            Assert.Equal("Shade", snap1.Name);
            Assert.True(snap1.Clipped);
            Assert.Equal(2 /* Multiply */, snap1.BlendMode);

            // Pixel outside Shade (1,1) = pure Base (200, 100, 50)
            var pOut = engine.Strokes.PickColor(1, 1);
            Assert.Equal(200, pOut.R);
            Assert.Equal(100, pOut.G);
            Assert.Equal(50, pOut.B);

            // Pixel inside Shade (6,6) = Base darkened by 50% Multiply Shade
            var pIn = engine.Strokes.PickColor(6, 6);
            Assert.True(pIn.R < pOut.R, $"Expected Multiply to darken R ({pIn.R} < {pOut.R})");
        }
        finally
        {
            if (File.Exists(tmp)) File.Delete(tmp);
        }
    }

    [Fact]
    public void FreeTransform_ProjectiveWarpCommitUndoAndCancel()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, new ColorRgba(0, 0, 0, 0));

        // Paint a solid red square [16..48, 16..48] via Selection Fill.
        engine.Selection.SelectRect(16, 16, 32, 32, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(240, 30, 40, 255));
        engine.Selection.Clear();
        engine.Surface.Recomposite();

        Assert.Equal(240, engine.Strokes.PickColor(32, 32).R);
        Assert.Equal(0, engine.Strokes.PickColor(96, 96).A);

        // 1) Begin Free Transform and translate +64px in X and Y, then Cancel -> restores original.
        Assert.True(engine.Transform.Begin(out PixelRect bounds));
        Assert.Equal(16, bounds.X);
        Assert.Equal(16, bounds.Y);
        Assert.Equal(32, bounds.Width);
        Assert.Equal(32, bounds.Height);
        Assert.True(engine.Transform.IsActive);

        float[] movedQuad = [80f, 80f, 112f, 80f, 112f, 112f, 80f, 112f];
        engine.Transform.Update(movedQuad, Prisma.Engine.Interop.TransformInterpolation.Bilinear, 96f, 96f);
        engine.Surface.Recomposite();
        Assert.Equal(240, engine.Strokes.PickColor(96, 96).R);
        Assert.Equal(0, engine.Strokes.PickColor(32, 32).A);

        engine.Transform.Cancel();
        Assert.False(engine.Transform.IsActive);
        engine.Surface.Recomposite();
        Assert.Equal(240, engine.Strokes.PickColor(32, 32).R);
        Assert.Equal(0, engine.Strokes.PickColor(96, 96).A);

        // 2) Begin Free Transform, warp with Bicubic + perspective trapezoid, Commit, then Undo.
        Assert.True(engine.Transform.Begin(out _));
        float[] perspQuad = [64f, 64f, 120f, 70f, 116f, 118f, 60f, 110f];
        engine.Transform.Update(perspQuad, Prisma.Engine.Interop.TransformInterpolation.Bicubic, 90f, 90f);
        engine.Transform.Commit();
        Assert.False(engine.Transform.IsActive);
        engine.Surface.Recomposite();

        Assert.True(engine.Strokes.PickColor(90, 90).R > 200);
        Assert.Equal(0, engine.Strokes.PickColor(32, 32).A);

        // Atomic Undo reverts the entire transform in one step.
        Assert.True(engine.CanUndo);
        engine.Undo();
        engine.Surface.Recomposite();
        Assert.Equal(240, engine.Strokes.PickColor(32, 32).R);
        Assert.Equal(0, engine.Strokes.PickColor(90, 90).A);
    }

    [Fact]
    public void MagicFillBrush_FillsEnclosedLineartRegionsWithGapClosingAndAtomicUndo()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, new ColorRgba(0, 0, 0, 0));

        // Layer 0 = Color layer (empty), Layer 1 = Lineart layer above with two adjacent boxes
        // separated by a vertical wall, and a wide 12px open gap in the top wall of box 1!
        int lineIdx = engine.Layers.Add("Lineart", 1);
        engine.Layers.ActiveIndex = lineIdx;

        // Outer border [16..112, 16..80] and middle divider at x=64, leaving a 12px open gap at (34..45, 16..17).
        var ink = new ColorRgba(10, 10, 10, 255);
        void DrawRect(int x, int y, int w, int h)
        {
            engine.Selection.SelectRect(x, y, w, h, Prisma.Engine.Interop.SelectionOp.Replace);
            engine.Selection.Fill(ink);
        }
        DrawRect(16, 16, 18, 2);   // top-left segment (12px gap at 34..45!)
        DrawRect(46, 16, 66, 2);   // top-right segment
        DrawRect(16, 78, 96, 2);   // bottom wall
        DrawRect(16, 16, 2, 64);   // left wall
        DrawRect(64, 16, 2, 64);   // middle divider
        DrawRect(110, 16, 2, 64);  // right wall
        engine.Selection.Clear();

        // Switch to Color layer (index 0) below Lineart and brush across both boxes in one pass.
        engine.Layers.ActiveIndex = 0;
        var fillRed = new ColorRgba(225, 45, 85, 255);
        engine.MagicFill.Begin(Prisma.Engine.Interop.MagicFillLinesSource.Auto,
            tolerance: 64, gapClosing: 3, underLines: true, eraseMode: false, color: fillRed);
        engine.MagicFill.Dab(35f, 45f, 35f, 45f, 12f);
        engine.MagicFill.Dab(85f, 45f, 35f, 45f, 12f);
        engine.MagicFill.End();
        engine.Surface.Recomposite();

        // Both boxes are filled red; outside (4, 4) remained transparent (Watershed bottleneck sealed the 12px gap!).
        Assert.Equal(225, engine.Strokes.PickColor(30, 45).R);
        Assert.Equal(225, engine.Strokes.PickColor(90, 45).R);
        Assert.Equal(0, engine.Strokes.PickColor(4, 4).A);

        // One atomic Ctrl+Z undoes the entire multi-region Magic Fill pass.
        engine.Undo();
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(30, 45).A);
        Assert.Equal(0, engine.Strokes.PickColor(90, 45).A);

        // LazyBrush Soft Scribble / Rule of Majority (Sýkora 2009 Fig. 3C):
        // A sloppy brush stroke inside the left box that overshoots 5px PAST the outer left wall (x=16)
        // into the exterior background (x=11..15) must STILL cut cleanly along the wall and NOT flood the exterior!
        engine.MagicFill.Begin(Prisma.Engine.Interop.MagicFillLinesSource.Auto,
            tolerance: 64, gapClosing: 3, underLines: true, eraseMode: false, color: fillRed);
        engine.MagicFill.Dab(45f, 45f, 25f, 45f, 14f); // extends to x=11 (5px OUTSIDE left wall at x=16!)
        engine.MagicFill.End();
        engine.Surface.Recomposite();

        Assert.Equal(225, engine.Strokes.PickColor(35, 45).R);
        Assert.Equal(0, engine.Strokes.PickColor(4, 4).A);   // Exterior stayed clean despite 5px overshoot & 12px top gap!
        Assert.Equal(0, engine.Strokes.PickColor(90, 45).A); // Right box stayed untouched!
    }

    [Fact]
    public void FreeTransform_EdgeCases_OffCanvasBowtieSelectionFloatAndUndoSafety()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, new ColorRgba(0, 0, 0, 0));

        // Paint two squares: red [16..48, 16..48] and blue [80..112, 16..48]
        engine.Selection.SelectRect(16, 16, 32, 32, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(230, 30, 40, 255));
        engine.Selection.SelectRect(80, 16, 32, 32, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(30, 60, 230, 255));

        // 1) Selection-clipped float: only the blue square [80..112, 16..48] is selected.
        Assert.True(engine.Transform.Begin(out PixelRect b));
        Assert.Equal(80, b.X);
        Assert.Equal(16, b.Y);

        // 2) Edge case: move quad completely OFF-CANVAS -> blue pixels disappear cleanly, red stays untouched!
        float[] offCanvas = [-200f, -200f, -168f, -200f, -168f, -168f, -200f, -168f];
        engine.Transform.Update(offCanvas, Prisma.Engine.Interop.TransformInterpolation.Bilinear, -184f, -184f);
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(96, 32).A);
        Assert.Equal(230, engine.Strokes.PickColor(32, 32).R);

        // 3) Edge case: degenerate/bowtie self-intersecting quad -> must NOT crash or spray ghost pixels at (64, 110)!
        float[] bowtie = [80f, 16f, 112f, 48f, 112f, 16f, 80f, 48f];
        engine.Transform.Update(bowtie, Prisma.Engine.Interop.TransformInterpolation.Bilinear, 96f, 32f);
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(64, 110).A);

        // 4) Edge case: rotate 90 deg around (96, 80) and bring back onto canvas at [80..112, 80..112], Commit -> clears stale selection!
        float[] movedDown = [80f, 80f, 112f, 80f, 112f, 112f, 80f, 112f];
        engine.Transform.Update(movedDown, Prisma.Engine.Interop.TransformInterpolation.Nearest, 96f, 96f);
        engine.Transform.Commit();
        engine.Surface.Recomposite();
        Assert.False(engine.Selection.HasSelection);
        Assert.Equal(230, engine.Strokes.PickColor(96, 96).B);
        Assert.Equal(230, engine.Strokes.PickColor(32, 32).R);

        // 5) Edge case: calling Undo while a new transform session is active cancels cleanly without corrupting layer.
        Assert.True(engine.Transform.Begin(out _));
        engine.Transform.Update(offCanvas, Prisma.Engine.Interop.TransformInterpolation.Bilinear, -184f, -184f);
        engine.Undo();
        Assert.False(engine.Transform.IsActive);
        engine.Surface.Recomposite();
        Assert.Equal(230, engine.Strokes.PickColor(96, 96).B);
    }

    [Fact]
    public void ViewportRotationFlipAndActionRegistry_RoundTripAndRebindCleanly()
    {
        var vp = new Prisma.Application.Viewport.ViewportState();
        vp.FitToViewport(800, 600, 1000, 500);
        vp.SetRotation(37.5);
        vp.ToggleFlipHorizontal();
        vp.ToggleFlipVertical();

        var (sx, sy) = vp.DocumentToScreen(250.0, 125.0);
        var (dx, dy) = vp.ScreenToDocument(sx, sy);
        Assert.InRange(Math.Abs(dx - 250.0), 0.0, 1e-6);
        Assert.InRange(Math.Abs(dy - 125.0), 0.0, 1e-6);
        Assert.Equal(3, vp.FlipFlags);

        vp.ResetRotationAndFlip();
        Assert.Equal(0.0, vp.RotationDegrees);
        Assert.Equal(0, vp.FlipFlags);

        // ActionRegistry rebind & conflict resolution
        var reg = new Prisma.Application.Actions.ActionRegistry();
        int hits = 0;
        reg.Register("view.flip_horizontal", "View", "Flip Horizontal", "Shift+H", () => hits += 1);
        Assert.True(reg.TryExecuteChord("H", Prisma.Application.Actions.KeyModFlags.Shift));
        Assert.Equal(1, hits);

        Assert.True(reg.Rebind("view.flip_horizontal", "Ctrl+F"));
        Assert.False(reg.TryExecuteChord("H", Prisma.Application.Actions.KeyModFlags.Shift));
        Assert.True(reg.TryExecuteChord("F", Prisma.Application.Actions.KeyModFlags.Ctrl));
        Assert.Equal(2, hits);
    }

    [Fact]
    public void SelectionWandExpandFeatherAndCopyCutPaste_WorkCleanly()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, new ColorRgba(0, 0, 0, 0));

        // Paint a solid green square [20..52, 20..52]
        engine.Selection.SelectRect(20, 20, 32, 32, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(30, 210, 60, 255));
        engine.Selection.Clear();
        engine.Surface.Recomposite();

        // 1) Magic Wand inside the green square selects it
        engine.Selection.MagicWand(36, 36, tolerance: 16, sampleAllLayers: true);
        Assert.True(engine.Selection.HasSelection);

        // 2) Expand by 4px and verify Fill reaches (17, 36) which was outside [20..52]
        engine.Selection.Expand(4);
        engine.Selection.Fill(new ColorRgba(30, 210, 60, 255));
        engine.Surface.Recomposite();
        Assert.Equal(210, engine.Strokes.PickColor(17, 36).G);

        // 3) Contract by 4px and Feather by 2px (no crash, selection stays valid)
        engine.Selection.Expand(-4);
        engine.Selection.Feather(2);
        Assert.True(engine.Selection.HasSelection);

        // 4) Select exact square, Cut -> clears active layer, Paste -> creates new layer with green pixels!
        engine.Selection.SelectRect(16, 16, 40, 40, Prisma.Engine.Interop.SelectionOp.Replace);
        Assert.True(engine.Selection.Cut());
        Assert.True(SelectionController.HasClipboardData);
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(36, 36).A);

        int countBefore = engine.Layers.Count;
        Assert.True(engine.Selection.PasteToNewLayer());
        Assert.Equal(countBefore + 1, engine.Layers.Count);
        engine.Surface.Recomposite();
        Assert.Equal(210, engine.Strokes.PickColor(36, 36).G);
    }

    [Fact]
    public void LayerOps_DuplicateLockMergeDownMergeVisibleAndFlatten_WorkWithUndo()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, new ColorRgba(0, 0, 0, 0));

        // Base layer (index 0): fill red [10..40, 10..40]
        engine.Selection.SelectRect(10, 10, 30, 30, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(220, 30, 30, 255));
        engine.Selection.Clear();

        // 1) Lock layer 0 -> painting/filling must be blocked; unlock restores painting
        engine.Layers.SetLocked(0, true);
        Assert.True(engine.Layers.IsLocked(0));
        engine.Selection.SelectRect(60, 60, 20, 20, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(30, 220, 30, 255));
        engine.Selection.Clear();
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(70, 70).A);

        engine.Layers.SetLocked(0, false);
        Assert.False(engine.Layers.IsLocked(0));

        // 2) Duplicate layer 0 -> 2 layers, copy has red pixels, undo removes copy
        int dupIdx = engine.Layers.Duplicate(0);
        Assert.Equal(1, dupIdx);
        Assert.Equal(2, engine.Layers.Count);
        Assert.Contains("Copy", engine.Layers.GetName(1));

        // Paint blue on layer 1 at [60..80, 60..80]
        engine.Selection.SelectRect(60, 60, 20, 20, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(30, 60, 220, 255));
        engine.Selection.Clear();

        // 3) Merge Down layer 1 into layer 0 -> 1 layer with both red and blue pixels; Undo restores 2 layers
        Assert.True(engine.Layers.CanMergeDown(1));
        Assert.True(engine.Layers.MergeDown(1));
        Assert.Equal(1, engine.Layers.Count);
        engine.Surface.Recomposite();
        Assert.Equal(220, engine.Strokes.PickColor(20, 20).R);
        Assert.Equal(220, engine.Strokes.PickColor(70, 70).B);

        engine.Undo();
        Assert.Equal(2, engine.Layers.Count);

        // 4) Add a hidden layer 2 -> MergeVisible merges layers 0+1 into "Merged" and keeps hidden layer
        int hiddenIdx = engine.Layers.Add("HiddenNote");
        engine.Layers.SetVisible(hiddenIdx, false);
        Assert.True(engine.Layers.MergeVisible());
        Assert.Equal(2, engine.Layers.Count);
        Assert.Equal("Merged", engine.Layers.GetName(1));

        // 5) FlattenImage collapses all layers (including hidden) into a single "Background" layer; Undo restores
        Assert.True(engine.Layers.FlattenImage());
        Assert.Equal(1, engine.Layers.Count);
        Assert.Equal("Background", engine.Layers.GetName(0));
        engine.Surface.Recomposite();
        Assert.Equal(220, engine.Strokes.PickColor(70, 70).B);

        engine.Undo();
        Assert.Equal(2, engine.Layers.Count);
    }

    [Fact]
    public void LayerMask_CreatePaintHideRevealInvertDisableApplyAndUndo_WorkCleanly()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, new ColorRgba(220, 40, 40, 255)); // solid red layer 0
        engine.Surface.Recomposite();
        Assert.Equal(220, engine.Strokes.PickColor(64, 64).R);

        // 1) Create mask from active selection [20..60, 20..60] -> inside stays red, outside becomes transparent!
        engine.Selection.SelectRect(20, 20, 40, 40, Prisma.Engine.Interop.SelectionOp.Replace);
        Assert.True(engine.Layers.CreateMask(0, hideAll: false));
        Assert.True(engine.Layers.HasMask(0));
        Assert.True(engine.Layers.EditingMask(0));
        engine.Surface.Recomposite();
        Assert.Equal(255, engine.Strokes.PickColor(40, 40).A);
        Assert.Equal(0, engine.Strokes.PickColor(90, 90).A);

        // 2) Paint white on mask at (90, 90) -> reveals red pixels non-destructively!
        engine.Strokes.ApplyBrush(new BrushConfig
        {
            Size = 20f,
            Hardness = 1f,
            Opacity = 1f,
            Flow = 1f,
            Spacing = 0.2f,
            Color = ColorRgba.White
        });
        engine.Strokes.Begin(90, 90, 1f, 0f);
        engine.Strokes.End();
        engine.Surface.Recomposite();
        Assert.Equal(220, engine.Strokes.PickColor(90, 90).R);
        Assert.Equal(255, engine.Strokes.PickColor(90, 90).A);

        // Undo mask stroke -> (90, 90) hidden again!
        engine.Undo();
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(90, 90).A);

        // 3) Disable mask temporarily -> whole canvas is red again; re-enable restores mask
        engine.Layers.SetMaskEnabled(0, false);
        engine.Surface.Recomposite();
        Assert.Equal(255, engine.Strokes.PickColor(90, 90).A);
        engine.Layers.SetMaskEnabled(0, true);
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(90, 90).A);

        // 4) Invert mask -> (40, 40) becomes hidden, (90, 90) becomes visible
        Assert.True(engine.Layers.InvertMask(0));
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(40, 40).A);
        Assert.Equal(255, engine.Strokes.PickColor(90, 90).A);

        // 5) Mask thumbnail works and returns valid RGBA bytes
        var thumb = engine.Layers.GetMaskThumbnail(0, 16, 16);
        Assert.NotNull(thumb);
        Assert.Equal(16 * 16 * 4, thumb!.Rgba.Length);

        // 6) Apply Layer Mask -> bakes mask into layer alpha and removes mask; Undo restores mask
        Assert.True(engine.Layers.ApplyMask(0));
        Assert.False(engine.Layers.HasMask(0));
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(40, 40).A);
        Assert.Equal(255, engine.Strokes.PickColor(90, 90).A);

        engine.Undo();
        Assert.True(engine.Layers.HasMask(0));
    }

    [Fact]
    public void LayerMask_WorksAcrossAllBitDepthsAndColorModes()
    {
        var formats = new[]
        {
            new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int8),
            new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16),
            new DocumentFormat(ColorMode.Rgb, ChannelDepth.Half),
            new DocumentFormat(ColorMode.Rgb, ChannelDepth.Float),
            new DocumentFormat(ColorMode.Cmyk, ChannelDepth.Int8),
            new DocumentFormat(ColorMode.Cmyk, ChannelDepth.Int16),
        };

        foreach (var fmt in formats)
        {
            using var engine = new PrismaEngine(64, 64);
            engine.Reset(64, 64, 300.0, new ColorRgba(200, 50, 80, 255), fmt);
            engine.Surface.Recomposite();
            Assert.Equal(255, engine.Strokes.PickColor(32, 32).A);

            // Create Reveal-All mask and paint black at (32, 32) -> hides pixel at native depth
            Assert.True(engine.Layers.CreateMask(0, hideAll: false));
            engine.Strokes.ApplyBrush(new BrushConfig
            {
                Size = 18f,
                Hardness = 1f,
                Opacity = 1f,
                Flow = 1f,
                Spacing = 0.2f,
                Color = ColorRgba.Black
            });
            engine.Strokes.Begin(32, 32, 1f, 0f);
            engine.Strokes.End();
            engine.Surface.Recomposite();
            Assert.Equal(0, engine.Strokes.PickColor(32, 32).A);
            Assert.Equal(255, engine.Strokes.PickColor(4, 4).A);

            // Invert -> (32, 32) visible, (4, 4) hidden; Apply -> bakes into alpha cleanly
            Assert.True(engine.Layers.InvertMask(0));
            engine.Surface.Recomposite();
            Assert.Equal(255, engine.Strokes.PickColor(32, 32).A);
            Assert.Equal(0, engine.Strokes.PickColor(4, 4).A);

            Assert.True(engine.Layers.ApplyMask(0));
            Assert.False(engine.Layers.HasMask(0));
            engine.Surface.Recomposite();
            Assert.Equal(255, engine.Strokes.PickColor(32, 32).A);
            Assert.Equal(0, engine.Strokes.PickColor(4, 4).A);
        }

        // Round-trip .prisma save/load preserving 16-bit mask, reference, and locked flags
        string tmpPath = Path.Combine(Path.GetTempPath(), $"prisma_mask_rt_{Guid.NewGuid():N}.prisma");
        try
        {
            using (var saveEng = new PrismaEngine(64, 64))
            {
                saveEng.Reset(64, 64, 300.0, new ColorRgba(40, 180, 220, 255),
                              new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16));
                Assert.True(saveEng.Layers.CreateMask(0, hideAll: false));
                saveEng.Strokes.ApplyBrush(new BrushConfig
                {
                    Size = 18f, Hardness = 1f, Opacity = 1f, Flow = 1f, Spacing = 0.2f,
                    Color = ColorRgba.Black
                });
                saveEng.Strokes.Begin(32, 32, 1f, 0f);
                saveEng.Strokes.End();
                saveEng.Layers.SetReference(0, true);
                saveEng.Layers.SetLocked(0, true);
                saveEng.SaveNative(tmpPath);
            }

            using (var loadEng = new PrismaEngine(16, 16))
            {
                loadEng.LoadNative(tmpPath);
                Assert.Equal(ChannelDepth.Int16, loadEng.Format.Depth);
                Assert.True(loadEng.Layers.HasMask(0));
                Assert.True(loadEng.Layers.IsReference(0));
                Assert.True(loadEng.Layers.IsLocked(0));
                loadEng.Surface.Recomposite();
                Assert.Equal(0, loadEng.Strokes.PickColor(32, 32).A);
                Assert.Equal(255, loadEng.Strokes.PickColor(4, 4).A);
            }
        }
        finally
        {
            if (File.Exists(tmpPath)) File.Delete(tmpPath);
        }
    }

    [Fact]
    public void CanvasGeometry_ResizeImageResizeCanvasCropAndRotateFlip_WorkWithUndo()
    {
        using var engine = new PrismaEngine(100, 60);
        engine.Reset(100, 60, 300.0, new ColorRgba(0, 0, 0, 0),
                     new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16));

        // Paint a solid red rectangle [10..30, 10..30] and create a mask
        engine.Selection.SelectRect(10, 10, 20, 20, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(230, 30, 30, 255));
        engine.Selection.Clear();
        Assert.True(engine.Layers.CreateMask(0, hideAll: false));

        // 1) Resize Image 2x with Lanczos3 + new DPI
        Assert.True(engine.ResizeImage(200, 120, 600.0, ResizeInterpolation.Lanczos3, resamplePixels: true));
        Assert.Equal(200, engine.Width);
        Assert.Equal(120, engine.Height);
        Assert.Equal(600.0, engine.Dpi);
        engine.Surface.Recomposite();
        Assert.Equal(230, engine.Strokes.PickColor(40, 40).R); // scaled center of [20..60, 20..60]

        // Undo restores 100x60 @ 300 DPI!
        engine.Undo();
        Assert.Equal(100, engine.Width);
        Assert.Equal(60, engine.Height);
        Assert.Equal(300.0, engine.Dpi);

        // 2) Resize Canvas to 120x80 shifted by (+10, +10) -> red rect moves to [20..40, 20..40]
        Assert.True(engine.ResizeCanvas(120, 80, 10, 10));
        Assert.Equal(120, engine.Width);
        Assert.Equal(80, engine.Height);
        engine.Surface.Recomposite();
        Assert.Equal(230, engine.Strokes.PickColor(30, 30).R);
        Assert.Equal(0, engine.Strokes.PickColor(12, 12).A);

        // 3) Crop to Selection [20..40, 20..40] -> canvas becomes 20x20 full red
        engine.Selection.SelectRect(20, 20, 20, 20, Prisma.Engine.Interop.SelectionOp.Replace);
        Assert.True(engine.CropToSelection());
        Assert.Equal(20, engine.Width);
        Assert.Equal(20, engine.Height);
        engine.Surface.Recomposite();
        Assert.Equal(230, engine.Strokes.PickColor(10, 10).R);

        // Undo Crop -> back to 120x80
        engine.Undo();
        Assert.Equal(120, engine.Width);
        Assert.Equal(80, engine.Height);

        // 4) Rotate 90° CW -> swaps 120x80 to 80x120; Flip Horizontal preserves dimensions; Undo restores 120x80
        Assert.True(engine.TransformCanvas(CanvasTransformOp.Rotate90CW));
        Assert.Equal(80, engine.Width);
        Assert.Equal(120, engine.Height);
        Assert.True(engine.TransformCanvas(CanvasTransformOp.FlipHorizontal));
        Assert.Equal(80, engine.Width);
        Assert.Equal(120, engine.Height);
        engine.Undo();
        engine.Undo();
        Assert.Equal(120, engine.Width);
        Assert.Equal(80, engine.Height);
    }

    [Fact]
    public void GradientTool_LinearRadialMaskSelectionAndUndo_WorkCleanly()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, new ColorRgba(0, 0, 0, 0),
                     new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16));

        // 1) Linear Red -> Blue across x=[0..128]
        Assert.True(engine.Strokes.ApplyGradient(
            0f, 64f, 128f, 64f,
            new ColorRgba(255, 0, 0, 255),
            new ColorRgba(0, 0, 255, 255),
            GradientShape.Linear, opacity: 1f, reverse: false, dither: false));
        engine.Surface.Recomposite();
        var left = engine.Strokes.PickColor(2, 64);
        var mid = engine.Strokes.PickColor(64, 64);
        var right = engine.Strokes.PickColor(126, 64);
        Assert.True(left.R > 235 && left.B < 20);
        Assert.True(mid.R > 100 && mid.B > 100);
        Assert.True(right.B > 235 && right.R < 20);

        // Undo clears the gradient cleanly
        engine.Undo();
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(64, 64).A);

        // 2) Gradient onto 16-bit Layer Mask (Black -> White): left hidden, right visible!
        engine.Selection.SelectAll();
        engine.Selection.Fill(new ColorRgba(20, 220, 40, 255));
        engine.Selection.Clear();
        Assert.True(engine.Layers.CreateMask(0, hideAll: false));
        Assert.True(engine.Strokes.ApplyGradient(
            0f, 64f, 128f, 64f,
            ColorRgba.Black, ColorRgba.White,
            GradientShape.Linear, opacity: 1f, reverse: false, dither: false));
        engine.Surface.Recomposite();
        Assert.True(engine.Strokes.PickColor(1, 64).A < 15);
        Assert.True(engine.Strokes.PickColor(64, 64).A is > 110 and < 145);
        Assert.True(engine.Strokes.PickColor(126, 64).A > 240);

        // 3) Multi-stop (Red -> Green -> Blue) + Mirror repeat + Oklab + BlendMode
        ReadOnlySpan<GradientStop> triStops =
        [
            new GradientStop(0.0f, new ColorRgba(255, 0, 0, 255)),
            new GradientStop(0.5f, new ColorRgba(0, 255, 0, 255)),
            new GradientStop(1.0f, new ColorRgba(0, 0, 255, 255))
        ];
        engine.Layers.DeleteMask(0);
        Assert.True(engine.Strokes.ApplyGradient(
            0f, 64f, 128f, 64f, triStops,
            GradientShape.Linear, GradientRepeat.Mirror,
            blendMode: 0, GradientColorSpace.Oklab,
            opacity: 1f, reverse: false, dither: false));
        engine.Surface.Recomposite();
        var midTri = engine.Strokes.PickColor(64, 64);
        Assert.True(midTri.G > 220 && midTri.R < 30 && midTri.B < 30);

        // 4) Radial, Reflected, Conical shapes all execute cleanly
        Assert.True(engine.Strokes.ApplyGradient(64f, 64f, 120f, 64f, ColorRgba.White, ColorRgba.Black, GradientShape.Radial));
        Assert.True(engine.Strokes.ApplyGradient(64f, 64f, 120f, 64f, ColorRgba.White, ColorRgba.Black, GradientShape.Reflected));
        Assert.True(engine.Strokes.ApplyGradient(64f, 64f, 120f, 64f, ColorRgba.White, ColorRgba.Black, GradientShape.Conical));
    }

    [Fact]
    public void AlphaLockCorrectionLayersAndGaussianBlur_WorkAcrossDepthsWithUndo()
    {
        using var engine = new PrismaEngine(128, 128);
        engine.Reset(128, 128, 300.0, new ColorRgba(0, 0, 0, 0),
                     new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16));

        // Paint solid red square [20..60, 20..60]
        engine.Selection.SelectRect(20, 20, 40, 40, Prisma.Engine.Interop.SelectionOp.Replace);
        engine.Selection.Fill(new ColorRgba(220, 30, 30, 255));
        engine.Selection.Clear();

        // 1) Alpha Lock: painting blue across whole canvas only recolors [20..60] and leaves outside transparent!
        engine.Layers.SetAlphaLock(0, true);
        Assert.True(engine.Layers.IsAlphaLocked(0));
        engine.Selection.SelectAll();
        engine.Selection.Fill(new ColorRgba(30, 80, 230, 255));
        engine.Selection.Clear();
        engine.Surface.Recomposite();
        Assert.Equal(230, engine.Strokes.PickColor(40, 40).B);
        Assert.Equal(0, engine.Strokes.PickColor(5, 5).A);

        // 2) Non-destructive Correction Layer (Invert): turns blue [30,80,230] into [225,175,25], reversible!
        int corrIdx = engine.Layers.AddCorrectionLayer(CorrectionParams.DefaultFor(CorrectionKind.Invert));
        Assert.Equal(1, corrIdx);
        engine.Surface.Recomposite();
        var inverted = engine.Strokes.PickColor(40, 40);
        Assert.True(inverted.R > 210 && inverted.B < 40);

        // Toggle visibility off -> original blue returns untouched!
        engine.Layers.SetVisible(corrIdx, false);
        engine.Surface.Recomposite();
        Assert.Equal(230, engine.Strokes.PickColor(40, 40).B);

        // 3) Destructive Gaussian Blur on layer 0 (with Alpha Lock off): softens edge [60] into [62]
        engine.Layers.ActiveIndex = 0;
        engine.Layers.SetAlphaLock(0, false);
        Assert.True(engine.BeginGaussianBlur());
        engine.PreviewGaussianBlur(8.0f);
        engine.CommitGaussianBlur();
        engine.Surface.Recomposite();
        Assert.True(engine.Strokes.PickColor(62, 40).A > 0);

        // Undo blur -> sharp edge restored (62, 40) is transparent again!
        engine.Undo();
        engine.Surface.Recomposite();
        Assert.Equal(0, engine.Strokes.PickColor(62, 40).A);
    }

    [Fact]
    public void PsdExport_RoundTripMultiLayerFoldersBlendModesClipAndMasks_8BitAnd16Bit()
    {
        string psd8 = Path.Combine(Path.GetTempPath(), $"prisma_export8_{Guid.NewGuid():N}.psd");
        string psd16 = Path.Combine(Path.GetTempPath(), $"prisma_export16_{Guid.NewGuid():N}.psd");
        try
        {
            // 1) Build an 8-bit multi-layer document with a folder, clipped Multiply shadow, UTF-8 name, and mask
            using (var src = new PrismaEngine(96, 64, 300.0))
            {
                src.Reset(96, 64, 300.0, ColorRgba.White, DocumentFormat.Rgb8);
                int folderIdx = src.Layers.AddFolder("Personaje / キャラ");
                int baseIdx = src.Layers.Add("Base Color");
                src.Selection.SelectRect(10, 10, 40, 40, Prisma.Engine.Interop.SelectionOp.Replace);
                src.Selection.Fill(new ColorRgba(240, 80, 60, 255));
                src.Selection.Clear();
                Assert.True(src.Layers.CreateMask(baseIdx, hideAll: false));

                int shadeIdx = src.Layers.Add("Sombra");
                src.Layers.SetClipped(shadeIdx, true);
                src.Layers.SetBlendMode(shadeIdx, 2); // Multiply
                src.Layers.SetOpacity(shadeIdx, 0.5f);
                src.Selection.SelectRect(20, 20, 20, 20, Prisma.Engine.Interop.SelectionOp.Replace);
                src.Selection.Fill(new ColorRgba(100, 100, 180, 255));
                src.Selection.Clear();
                Assert.True(folderIdx >= 0);

                src.SavePsd(psd8, force8Bit: true);
            }

            // Reload 8-bit PSD and verify structure, UTF-8 folder name, clipping, blend mode, DPI, and pixels
            using (var dst = new PrismaEngine(16, 16))
            {
                dst.LoadPsd(psd8);
                Assert.Equal(96, dst.Width);
                Assert.Equal(64, dst.Height);
                Assert.Equal(300.0, dst.Dpi, 1);

                var snaps = dst.Layers.SnapshotTopDown();
                Assert.Equal(4, snaps.Count); // Folder + Sombra + Base Color + Background
                Assert.Contains(snaps, s => s.IsFolder && s.Name == "Personaje / キャラ");
                var sombra = snaps.First(s => s.Name == "Sombra");
                Assert.True(sombra.Clipped);
                Assert.Equal(2, sombra.BlendMode);
                Assert.InRange(sombra.Opacity, 0.48f, 0.52f);

                dst.Surface.Recomposite();
                var basePx = dst.Strokes.PickColor(14, 14);
                Assert.True(basePx.R > 220 && basePx.G < 100);
            }

            // 2) Export a 16-bit PSD and verify valid 16-bit header + reload cleanly
            using (var src16 = new PrismaEngine(64, 48, 350.0))
            {
                src16.Reset(64, 48, 350.0, new ColorRgba(40, 160, 220, 255),
                            new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16));
                src16.SavePsd(psd16, force8Bit: false);
            }
            byte[] header = File.ReadAllBytes(psd16);
            Assert.Equal((byte)'8', header[0]);
            Assert.Equal((byte)'B', header[1]);
            Assert.Equal((byte)'P', header[2]);
            Assert.Equal((byte)'S', header[3]);
            Assert.Equal(16, (header[22] << 8) | header[23]); // 16-bit depth in PSD header!

            using (var dst16 = new PrismaEngine(16, 16))
            {
                dst16.LoadPsd(psd16);
                Assert.Equal(64, dst16.Width);
                Assert.Equal(48, dst16.Height);
                dst16.Surface.Recomposite();
                var px = dst16.Strokes.PickColor(20, 20);
                Assert.True(px.B > 200 && px.R < 60);
            }
        }
        finally
        {
            if (File.Exists(psd8)) File.Delete(psd8);
            if (File.Exists(psd16)) File.Delete(psd16);
        }
    }
}
