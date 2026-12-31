using Prisma.Application.Ports;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

// The document's format: a color mode and a depth of every channel, the two axes the engine
// keeps apart and the New dialog asks for apart. What the dialog picks reaches the storage,
// what a file carries is adopted when it is opened, a document keeps its depth through paint
// and save, and what a writer cannot keep is said before anything is written.
public sealed class DocumentFormatTests
{
    private static string TempFile(string suffix) =>
        Path.Combine(Path.GetTempPath(), $"prisma_format_{Guid.NewGuid():N}{suffix}");

    // The bit depth of a PNG, straight from the IHDR chunk (offset 24).
    private static int PngBitDepth(string path) => File.ReadAllBytes(path)[24];

    private static void PaintDab(PrismaEngine engine, ColorRgba color)
    {
        engine.Strokes.ApplyBrush(BrushConfig.Default with { Size = 14f, Hardness = 1f, Color = color });
        engine.Strokes.Begin(8f, 8f, 1.0f, 0f);
        engine.Strokes.Move(8f, 8f, 1.0f, 16f);
        engine.Strokes.End();
        engine.Surface.Recomposite();
    }

    [Fact]
    public void Formats_AreTheEnginesTwoAxes()
    {
        Assert.Equal(["RGB", "CMYK"], PrismaEngine.ColorModeNames);
        Assert.Equal(["8-bit integer", "16-bit integer", "16-bit float", "32-bit float"],
            PrismaEngine.ChannelDepthNames);
        Assert.Equal("RGB 8", DocumentFormat.Rgb8.Name);
        Assert.Equal("rgb8", DocumentFormat.Rgb8.Id);
        var deep = new DocumentFormat(ColorMode.Cmyk, ChannelDepth.Float);
        Assert.Equal("CMYK 32F", deep.Name);
        Assert.Equal("cmyk32f", deep.Id);
        Assert.True(PrismaEngine.IsFormatSupported(deep));

        using var engine = new PrismaEngine(8, 8);
        Assert.Equal(DocumentFormat.Rgb8, engine.Format);
    }

    [Theory]
    [InlineData(ColorMode.Rgb, ChannelDepth.Int8)]
    [InlineData(ColorMode.Rgb, ChannelDepth.Int16)]
    [InlineData(ColorMode.Rgb, ChannelDepth.Half)]
    [InlineData(ColorMode.Rgb, ChannelDepth.Float)]
    [InlineData(ColorMode.Cmyk, ChannelDepth.Int8)]
    [InlineData(ColorMode.Cmyk, ChannelDepth.Int16)]
    [InlineData(ColorMode.Cmyk, ChannelDepth.Half)]
    [InlineData(ColorMode.Cmyk, ChannelDepth.Float)]
    public void Reset_StoresAtTheChosenFormat_AndPaintDrawsThere(ColorMode mode, ChannelDepth depth)
    {
        var format = new DocumentFormat(mode, depth);
        using var engine = new PrismaEngine(32, 24, 72.0);
        engine.Reset(24, 16, 72.0, ColorRgba.Transparent, format);
        Assert.Equal(format, engine.Format);
        Assert.Equal(24, engine.Width);
        Assert.Equal(16, engine.Height);

        PaintDab(engine, new ColorRgba(220, 40, 50, 255));
        ColorRgba dab = engine.Strokes.PickColor(8, 8);
        Assert.True(dab.A == 255 && dab.R > 180, $"dab: {dab}");
        Assert.Equal(format, engine.Format);
    }

    [Fact]
    public void NewDocumentViewModel_RequestCarriesTheFormatTheCombosName()
    {
        var vm = new NewDocumentViewModel(NewDocumentRequest.Default);
        Assert.Equal(0, vm.ColorModeIndex);
        Assert.Equal(0, vm.DepthIndex);
        vm.ColorModeIndex = 1;
        vm.DepthIndex = 3;
        Assert.Equal(new DocumentFormat(ColorMode.Cmyk, ChannelDepth.Float), vm.Format);
        Assert.Equal(new DocumentFormat(ColorMode.Cmyk, ChannelDepth.Float), vm.Request.Format);
        Assert.Equal("CMYK 32F", vm.Request.Format.Name);

        // A request that already has a format opens the dialog on it.
        var seeded = new NewDocumentViewModel(NewDocumentRequest.Default with
        {
            Format = new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16)
        });
        Assert.Equal(0, seeded.ColorModeIndex);
        Assert.Equal(1, seeded.DepthIndex);
    }

    [Fact]
    public async Task NewDocument_InADeepFormat_ShowsItInTheStatus_AndPaintsInIt()
    {
        using var engine = new PrismaEngine(128, 128);
        var prompts = new FakeUserPromptService();
        var format = new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16);
        prompts.NewDocumentAnswers.Enqueue(new NewDocumentRequest(32, 24, 72.0, true, format));
        var vm = TestWorkspace.Create(engine, prompts: prompts);

        await vm.NewDocumentAsync();

        Assert.Equal(format, engine.Format);
        Assert.Contains("RGB 16", vm.Status.DocumentInfo);

        vm.SelectTool(ToolKind.Pen);
        vm.Color.SetColor(new ColorRgba(220, 40, 50, 255));
        vm.Brush.Size = 10;
        vm.BeginCanvasAction(10, 10, 1.0f, 0f, stylusEraser: false);
        vm.MoveCanvasAction(20, 10, 1.0f, 10f);
        vm.EndCanvasAction();
        engine.Surface.Recomposite();
        ColorRgba dab = engine.Strokes.PickColor(12, 10);
        Assert.True(dab.A == 255 && dab.R > 180, $"dab: {dab}");
        Assert.Equal(format, engine.Format);
    }

    [Fact]
    public async Task Save_WritesTheDocumentDepth_UnlessForcedToEightBits()
    {
        string deepPath = TempFile(".png");
        string flatPath = TempFile(".png");
        try
        {
            using var engine = new PrismaEngine(32, 24);
            var dialogs = new FakeFileDialogService();
            var prompts = new FakeUserPromptService();
            prompts.NewDocumentAnswers.Enqueue(new NewDocumentRequest(16, 12, 72.0, true,
                new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16)));
            var vm = TestWorkspace.Create(engine, dialogs: dialogs, prompts: prompts);
            await vm.NewDocumentAsync();

            dialogs.SavePath = deepPath;
            await vm.SaveAsAsync();
            Assert.Equal(16, PngBitDepth(deepPath));
            Assert.Equal(ChannelDepth.Int16, engine.Format.Depth);

            // "Force convert to 8 bits/channel" writes eight bits a channel and leaves the
            // document in its own depth; the file is the only thing that changed.
            dialogs.SavePath = flatPath;
            prompts.ExportAnswers.Enqueue(new ImageExportAnswer(
                DocumentExporter.DefaultOptions() with { Force8Bit = true }, Remember: false));
            await vm.ExportAsync();
            Assert.Equal(8, PngBitDepth(flatPath));
            Assert.Equal(new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16), engine.Format);

            using var reopened = new PrismaEngine(8, 8);
            reopened.LoadImage(deepPath);
            Assert.Equal(new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16), reopened.Format);
            using var flat = new PrismaEngine(8, 8);
            flat.LoadImage(flatPath);
            Assert.Equal(DocumentFormat.Rgb8, flat.Format);
        }
        finally
        {
            File.Delete(deepPath);
            File.Delete(flatPath);
        }
    }

    [Theory]
    [InlineData(ColorMode.Rgb, ChannelDepth.Int16, ".png")]
    [InlineData(ColorMode.Rgb, ChannelDepth.Int16, ".tiff")]
    [InlineData(ColorMode.Rgb, ChannelDepth.Half, ".tiff")]
    [InlineData(ColorMode.Rgb, ChannelDepth.Float, ".tiff")]
    [InlineData(ColorMode.Rgb, ChannelDepth.Int16, ".jxl")]
    [InlineData(ColorMode.Rgb, ChannelDepth.Half, ".jxl")]
    [InlineData(ColorMode.Rgb, ChannelDepth.Float, ".jxl")]
    public void ExportedDeepDocuments_OpenAtTheirOwnDepth(ColorMode mode, ChannelDepth depth, string suffix)
    {
        string path = TempFile(suffix);
        try
        {
            var format = new DocumentFormat(mode, depth);
            using (var engine = new PrismaEngine(16, 16))
            {
                engine.Reset(16, 16, 72.0, ColorRgba.Transparent, format);
                PaintDab(engine, new ColorRgba(40, 160, 220, 255));
                engine.Exporter.ExportImage(path);
            }
            using var opened = new PrismaEngine(8, 8);
            opened.LoadImage(path);
            Assert.Equal(format, opened.Format);
            ColorRgba dab = opened.Strokes.PickColor(8, 8);
            Assert.True(dab.A == 255 && dab.B > 180, $"dab: {dab}");
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Theory]
    [InlineData(ChannelDepth.Int8, ".tiff")]
    [InlineData(ChannelDepth.Int16, ".tiff")]
    [InlineData(ChannelDepth.Int8, ".jpg")]
    public void CmykDocuments_KeepTheirInksInTheFormatsThatCarryThem(ChannelDepth depth, string suffix)
    {
        string path = TempFile(suffix);
        try
        {
            var format = new DocumentFormat(ColorMode.Cmyk, depth);
            using (var engine = new PrismaEngine(16, 16))
            {
                engine.Reset(16, 16, 72.0, ColorRgba.White, format);
                PaintDab(engine, new ColorRgba(220, 40, 50, 255));
                engine.Exporter.ExportImage(path);
            }
            using var opened = new PrismaEngine(8, 8);
            opened.LoadImage(path);
            Assert.Equal(format, opened.Format);
            ColorRgba dab = opened.Strokes.PickColor(8, 8);
            // The inks come back as the color they make (JPEG is lossy, so the check is loose).
            Assert.True(dab.A == 255 && dab.R > 170 && dab.G < 90 && dab.B < 100, $"dab: {dab}");
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task OpenImage_AdoptsTheFilesDepth_AndTheStatusSaysSo()
    {
        string path = TempFile(".png");
        try
        {
            using (var source = new PrismaEngine(16, 12))
            {
                source.Reset(16, 12, 72.0, ColorRgba.White,
                    new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16));
                source.Exporter.ExportImage(path);
            }
            using var engine = new PrismaEngine(64, 64);
            var dialogs = new FakeFileDialogService { OpenPath = path };
            var vm = TestWorkspace.Create(engine, dialogs: dialogs);

            await vm.OpenAsync();

            Assert.Equal(new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16), engine.Format);
            Assert.Contains("RGB 16", vm.Status.DocumentInfo);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public void ExportOptions_ForDeepAndInksDocuments_SayWhatIsConverted()
    {
        var half = new DocumentFormat(ColorMode.Rgb, ChannelDepth.Half);

        // PNG keeps whole numbers only: a floating document is clipped to 16 bits, and the
        // dialog says so before anything is written.
        var png = new ExportOptionsViewModel("png", new ImageExportOptions(), half);
        Assert.True(png.ShowNotice);
        Assert.Equal("PNG has no floating point: the picture is converted to 16-bit whole numbers, and what passes 1.0 is clipped.",
            png.Notice);
        // Indexed PNG is eight bits a channel: it waits for the force, and the note says why.
        Assert.False(png.IndexedAllowed);
        Assert.True(png.IndexedNoteVisible);
        png.EightBit = true;
        Assert.True(png.IndexedAllowed);
        Assert.False(png.IndexedNoteVisible);
        Assert.True(png.ToAnswer().Options.Force8Bit);

        // TIFF keeps every depth: nothing is lost and nothing is said.
        var tiff = new ExportOptionsViewModel("tiff", new ImageExportOptions(), half);
        Assert.False(tiff.ShowNotice);
        Assert.True(tiff.ConvertToSrgbAllowed);

        // A format that only has eight bits says that too.
        var bmp = new ExportOptionsViewModel("bmp", new ImageExportOptions(), half);
        Assert.Equal("BMP stores 8-bit whole numbers: the picture is converted to 8 bits a channel, and what passes 1.0 is clipped.",
            bmp.Notice);
        var jpg = new ExportOptionsViewModel("jpg", new ImageExportOptions(),
            new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16));
        Assert.Equal("JPEG stores 8-bit whole numbers: the picture is converted to 8 bits a channel.", jpg.Notice);

        // A document of inks: the two formats that carry inks lose nothing; the rest go to RGB.
        var inks = new DocumentFormat(ColorMode.Cmyk, ChannelDepth.Int8);
        var pngFromInks = new ExportOptionsViewModel("png", new ImageExportOptions(), inks);
        Assert.Equal("This format has no inks: the picture is converted to RGB.", pngFromInks.Notice);
        Assert.False(pngFromInks.ConvertToSrgbAllowed);
        Assert.True(pngFromInks.ConvertToSrgbNoteVisible);
        var tiffFromInks = new ExportOptionsViewModel("tiff", new ImageExportOptions(), inks);
        Assert.False(tiffFromInks.ShowNotice);
        Assert.False(tiffFromInks.ConvertToSrgbAllowed);
        Assert.True(tiffFromInks.ConvertToSrgbNoteVisible);
        var jpegFromInks = new ExportOptionsViewModel("jpg", new ImageExportOptions(), inks);
        Assert.False(jpegFromInks.ShowNotice);

        // Eight-bit color: nothing to say, every row works.
        var eight = new ExportOptionsViewModel("png", new ImageExportOptions(), DocumentFormat.Rgb8);
        Assert.False(eight.ShowNotice);
        Assert.True(eight.IndexedAllowed);
        Assert.False(eight.IndexedNoteVisible);
        Assert.True(eight.ConvertToSrgbAllowed);
        Assert.False(eight.ToAnswer().Options.Force8Bit);
    }

    [Fact]
    public async Task Export_CarriesTheDocumentsFormatToTheDialog()
    {
        using var engine = new PrismaEngine(32, 24);
        var dialogs = new FakeFileDialogService();
        var prompts = new FakeUserPromptService();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs, prompts: prompts);
        var format = new DocumentFormat(ColorMode.Rgb, ChannelDepth.Float);
        engine.Reset(16, 16, 72.0, ColorRgba.White, format);

        string path = TempFile(".tiff");
        try
        {
            dialogs.SavePath = path;
            await vm.ExportAsync();

            Assert.Equal(format, prompts.LastExportDocument);
            using var opened = new PrismaEngine(8, 8);
            opened.LoadImage(path);
            Assert.Equal(format, opened.Format);
        }
        finally
        {
            File.Delete(path);
        }
    }
}
