using Prisma.Engine;
using Prisma.Engine.Models;
using Xunit;

namespace Prisma.UnitTests;

// The image formats the engine reads and writes: the lists it says it has, the options each
// writer takes, and pictures going out through the ABI and coming back with their pixels.
public sealed class ImageFormatTests
{
    private static string TempFile(string suffix) =>
        Path.Combine(Path.GetTempPath(), $"prisma_img_{Guid.NewGuid():N}{suffix}");

    private static readonly ColorRgba Red = new(220, 40, 50, 255);

    // A transparent canvas with one red dab where the picture's middle is: alpha and color
    // both have something to say on every format.
    private static PrismaEngine MakePicture()
    {
        var engine = new PrismaEngine(16, 12, 150.0);
        engine.Reset(16, 12, 150.0, ColorRgba.Transparent);
        engine.Strokes.ApplyBrush(BrushConfig.Default with { Size = 14f, Hardness = 1f, Color = Red });
        engine.Strokes.Begin(5f, 6f, 1.0f, 0f);
        engine.Strokes.Move(5f, 6f, 1.0f, 16f);
        engine.Strokes.End();
        engine.Surface.Recomposite();
        return engine;
    }

    private static bool Contains(byte[] bytes, string needle)
    {
        byte[] pattern = System.Text.Encoding.ASCII.GetBytes(needle);
        for (int i = 0; i + pattern.Length <= bytes.Length; ++i)
        {
            bool hit = true;
            for (int j = 0; j < pattern.Length && hit; ++j)
                if (bytes[i + j] != pattern[j]) hit = false;
            if (hit) return true;
        }
        return false;
    }

    [Fact]
    public void FormatLists_AreWhatTheCodecsServe()
    {
        IReadOnlyList<string> readable = PrismaEngine.ReadableImageFormats;
        IReadOnlyList<string> writable = PrismaEngine.WritableImageFormats;

        foreach (string suffix in new[] { "png", "jpg", "jpeg", "jfif", "jpe", "jif", "jfi", "tif", "tiff", "jxl",
                     "bmp", "ico", "cur", "pbm", "pgm", "ppm", "xbm", "xpm" })
            Assert.Contains(suffix, writable);

        foreach (string suffix in new[] { "png", "jpeg", "tif", "jxl", "bmp", "gif", "ico", "cur", "pbm", "ppm", "xbm", "xpm" })
            Assert.Contains(suffix, readable);

        // GIF is read and not written, like the reader that had it.
        Assert.Contains("gif", readable);
        Assert.DoesNotContain("gif", writable);
        Assert.Equal(writable.Count + 1, readable.Count);
    }

    [Fact]
    public void OptionMasks_AreTheRowsEachWriterTakes()
    {
        const ImageOption common = ImageOption.EmbedProfile | ImageOption.ConvertToSrgb;

        Assert.Equal(ImageOption.Compression | ImageOption.Indexed | ImageOption.Interlaced | ImageOption.Metadata | common,
            PrismaEngine.ImageOptionsFor("png"));
        Assert.Equal(ImageOption.Quality | ImageOption.Progressive | ImageOption.Optimized | ImageOption.Subsampling | ImageOption.Metadata | common,
            PrismaEngine.ImageOptionsFor("jpg"));
        Assert.Equal(ImageOption.Quality | ImageOption.Progressive | ImageOption.Optimized | ImageOption.Subsampling | ImageOption.Metadata | common,
            PrismaEngine.ImageOptionsFor("jpeg"));
        Assert.Equal(ImageOption.CompressionChoice | ImageOption.Metadata | common,
            PrismaEngine.ImageOptionsFor("tiff"));
        Assert.Equal(common, PrismaEngine.ImageOptionsFor("jxl"));
        Assert.Equal(ImageOption.None, PrismaEngine.ImageOptionsFor("bmp"));
        Assert.Equal(ImageOption.None, PrismaEngine.ImageOptionsFor("gif"));
        Assert.Equal(ImageOption.None, PrismaEngine.ImageOptionsFor("nope"));
    }

    [Fact]
    public void DefaultOptions_AreTheEnginesOwnDefaults()
    {
        ImageExportOptions defaults = DocumentExporter.DefaultOptions();
        Assert.Equal(90, defaults.Quality);
        Assert.Equal(3, defaults.Compression);
        Assert.False(defaults.Progressive);
        Assert.True(defaults.Optimized);
        Assert.Equal(JpegSubsampling.Quarter, defaults.Subsampling);
        Assert.Equal(TiffCompression.Lzw, defaults.TiffCompression);
        Assert.False(defaults.Indexed);
        Assert.False(defaults.Interlaced);
        Assert.True(defaults.KeepAlpha);
        Assert.Equal(ColorRgba.White, defaults.AlphaFill);
        Assert.True(defaults.EmbedProfile);
        Assert.False(defaults.ConvertToSrgb);
        Assert.True(defaults.Metadata);
        // The record's own defaults are the same list: a reader of the code sees what a dialog
        // opens on without asking the engine.
        Assert.Equal(defaults, new ImageExportOptions());
    }

    [Fact]
    public void EveryWritableFormat_WritesAFileThatLoadsBack()
    {
        ColorRgba red = MakePicture().Strokes.PickColor(5, 6);
        Assert.True(red.R > 190 && red.A == 255, $"the dab should be red and opaque: {red}");

        foreach (string suffix in PrismaEngine.WritableImageFormats)
        {
            string path = TempFile("." + suffix);
            try
            {
                using (PrismaEngine source = MakePicture())
                {
                    source.Exporter.ExportImage(path);
                }
                Assert.True(File.Exists(path), $"no file for .{suffix}");
                Assert.True(new FileInfo(path).Length > 0, $"empty file for .{suffix}");

                using var loaded = new PrismaEngine(32, 32);
                loaded.LoadImage(path);
                Assert.Equal(16, loaded.Width);
                Assert.Equal(12, loaded.Height);
                Assert.Equal(1, loaded.Layers.Count);
                Assert.Equal("Background", loaded.Layers.GetName(0));
                Assert.False(loaded.IsModified);
                Assert.Equal(0, loaded.Layers.ActiveIndex);

                // Formats that hold color: the dab comes back the color it went out as, within
                // what the format can carry (JPEG is lossy; the one-bit ones are black or white).
                if (suffix is "png" or "tif" or "tiff" or "jxl" or "bmp" or "ico" or "cur" or "ppm" or "xpm")
                {
                    ColorRgba got = loaded.Strokes.PickColor(5, 6);
                    Assert.True(Math.Abs(got.R - red.R) <= 2 && Math.Abs(got.G - red.G) <= 2
                                && Math.Abs(got.B - red.B) <= 2 && got.A == 255,
                        $".{suffix} color {got} vs {red}");
                }

                // And transparency survives where the format keeps an alpha channel.
                if (suffix is "png" or "tif" or "tiff" or "jxl" or "bmp" or "ico" or "cur" or "xpm")
                {
                    ColorRgba corner = loaded.Strokes.PickColor(15, 0);
                    Assert.True(corner.A == 0, $".{suffix} lost transparency: {corner}");
                }
            }
            finally
            {
                File.Delete(path);
            }
        }
    }

    [Fact]
    public void Gif_IsReadWhatOtherWritersMade()
    {
        // A 2x2 GIF in the test's own bytes: red, green, a transparent index and red again.
        byte[] gif =
        [
            0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x02, 0x00, 0x02, 0x00, 0x91, 0x00, 0x00,
            0xFF, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x21,
            0xF9, 0x04, 0x01, 0x00, 0x00, 0x02, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x02,
            0x00, 0x02, 0x00, 0x00, 0x02, 0x04, 0x04, 0x43, 0x11, 0x05, 0x00, 0x3B
        ];
        string path = TempFile(".gif");
        try
        {
            File.WriteAllBytes(path, gif);
            using var engine = new PrismaEngine(16, 16);
            engine.LoadImage(path);
            Assert.Equal(2, engine.Width);
            Assert.Equal(2, engine.Height);
            ColorRgba corner = engine.Strokes.PickColor(0, 1);
            Assert.True(corner.A == 0, $"the GIF's transparent index should stay see-through: {corner}");
            ColorRgba red = engine.Strokes.PickColor(0, 0);
            Assert.True(red.R == 255 && red.G == 0 && red.A == 255, $"the GIF's first pixel is red: {red}");
            ColorRgba green = engine.Strokes.PickColor(1, 0);
            Assert.True(green.G == 255 && green.R == 0 && green.A == 255, $"the GIF's second pixel is green: {green}");
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public void ExportImage_HonoursTheOptionsItIsGiven()
    {
        string png = TempFile(".png");
        string jpeg = TempFile(".jpg");
        string tiff = TempFile(".tiff");
        try
        {
            using PrismaEngine engine = MakePicture();

            // PNG: the zlib level trades size for time, and indexed writes a palette file.
            engine.Exporter.ExportImage(png, "png", new ImageExportOptions { Compression = 0 });
            byte[] fast = File.ReadAllBytes(png);
            engine.Exporter.ExportImage(png, "png", new ImageExportOptions { Compression = 9 });
            byte[] press = File.ReadAllBytes(png);
            Assert.True(press.Length < fast.Length, $"level 9 ({press.Length}) should be smaller than level 0 ({fast.Length})");

            // The picture keeps alpha, so the color type is the alpha one (6); without it, (2),
            // and what was see-through is laid over the fill color.
            Assert.Equal(6, fast[25]);
            engine.Exporter.ExportImage(png, "png", new ImageExportOptions
            {
                KeepAlpha = false,
                AlphaFill = new ColorRgba(0, 255, 0, 255)
            });
            byte[] opaque = File.ReadAllBytes(png);
            Assert.Equal(2, opaque[25]);
            using (var loaded = new PrismaEngine(8, 8))
            {
                loaded.LoadImage(png);
                ColorRgba fill = loaded.Strokes.PickColor(15, 0);
                Assert.Equal(new ColorRgba(0, 255, 0, 255), fill);
            }

            // Indexed PNG: the IHDR's color type says palette (3), and it still loads back.
            engine.Exporter.ExportImage(png, "png", new ImageExportOptions { Indexed = true });
            byte[] indexed = File.ReadAllBytes(png);
            Assert.Equal(3, indexed[25]);
            using (var loaded = new PrismaEngine(8, 8))
            {
                loaded.LoadImage(png);
                Assert.Equal(16, loaded.Width);
                ColorRgba dab = loaded.Strokes.PickColor(5, 6);
                Assert.True(Math.Abs(dab.R - Red.R) <= 2 && dab.A == 255, $"indexed PNG color: {dab}");
            }

            // Metadata is the XMP packet, which the file carries only when asked.
            Assert.True(Contains(fast, "xmpmeta"), "the XMP packet should be in the file");
            engine.Exporter.ExportImage(png, "png", new ImageExportOptions { Metadata = false });
            Assert.False(Contains(File.ReadAllBytes(png), "xmpmeta"), "no metadata means no packet");

            // JPEG: quality is the size, and a format with no alpha channel writes every pixel opaque.
            engine.Exporter.ExportImage(jpeg, "jpg", new ImageExportOptions { Quality = 95 });
            byte[] high = File.ReadAllBytes(jpeg);
            engine.Exporter.ExportImage(jpeg, "jpg", new ImageExportOptions { Quality = 10 });
            byte[] low = File.ReadAllBytes(jpeg);
            Assert.True(low.Length < high.Length, $"quality 10 ({low.Length}) should be smaller than 95 ({high.Length})");
            using (var loaded = new PrismaEngine(8, 8))
            {
                loaded.LoadImage(jpeg);
                ColorRgba dab = loaded.Strokes.PickColor(5, 6);
                Assert.True(dab.A == 255 && dab.R > 150, $"JPEG has no alpha: {dab}");
                ColorRgba corner = loaded.Strokes.PickColor(15, 0);
                Assert.True(corner.A == 255, $"JPEG has no alpha: {corner}");
            }

            // TIFF: no compression is the plain bytes; LZW and PackBits are smaller.
            engine.Exporter.ExportImage(tiff, "tiff", new ImageExportOptions { TiffCompression = TiffCompression.None });
            long plain = new FileInfo(tiff).Length;
            engine.Exporter.ExportImage(tiff, "tiff", new ImageExportOptions { TiffCompression = TiffCompression.Lzw });
            long lzw = new FileInfo(tiff).Length;
            engine.Exporter.ExportImage(tiff, "tiff", new ImageExportOptions { TiffCompression = TiffCompression.PackBits });
            long pack = new FileInfo(tiff).Length;
            Assert.True(lzw < plain, $"LZW ({lzw}) should be smaller than none ({plain})");
            Assert.True(pack < plain, $"PackBits ({pack}) should be smaller than none ({plain})");
        }
        finally
        {
            foreach (string file in new[] { png, jpeg, tiff }) File.Delete(file);
        }
    }

    [Fact]
    public void LoadImage_TakesTheCanvasAndTheResolutionFromTheFile()
    {
        string path = TempFile(".png");
        try
        {
            using (PrismaEngine source = MakePicture())
            {
                source.Exporter.ExportImage(path);
            }
            using var loaded = new PrismaEngine(64, 64, 72.0);
            loaded.LoadImage(path);
            Assert.Equal(150.0, loaded.Dpi, 1);
            Assert.True(loaded.Layers.SnapshotTopDown()[0].Visible);
            Assert.True(loaded.Layers.SnapshotTopDown()[0].Opacity > 0.99f);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public void LoadImage_RefusesAFileThatIsNotAnImage_AndLeavesTheDocumentAlone()
    {
        string path = TempFile(".png");
        try
        {
            File.WriteAllText(path, "this is not a picture");
            using var engine = new PrismaEngine(64, 48);
            PrismaEngineException ex = Assert.Throws<PrismaEngineException>(() => engine.LoadImage(path));
            Assert.Contains("not an image", ex.Message, StringComparison.OrdinalIgnoreCase);
            Assert.Equal(64, engine.Width);
            Assert.Equal(48, engine.Height);
            Assert.Equal(1, engine.Layers.Count);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public void ExportImage_RefusesASuffixNoWriterHas()
    {
        string path = TempFile(".xyz");
        try
        {
            using PrismaEngine engine = MakePicture();
            PrismaEngineException ex = Assert.Throws<PrismaEngineException>(() => engine.Exporter.ExportImage(path));
            Assert.Contains("no writer", ex.Message, StringComparison.OrdinalIgnoreCase);
            Assert.False(File.Exists(path));
        }
        finally
        {
            File.Delete(path);
        }
    }
}
