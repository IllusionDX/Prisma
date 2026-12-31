using Prisma.Application.Ports;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

// Opening pictures and writing them back in the format their name asks for: the flows the
// File menu drives, with the export options dialog standing where the user stands.
public sealed class ImageFlowTests
{
    private static string TempFile(string suffix) =>
        Path.Combine(Path.GetTempPath(), $"prisma_flow_{Guid.NewGuid():N}{suffix}");

    private static void DrawStroke(WorkspaceViewModel vm)
    {
        vm.SelectTool(ToolKind.Pen);
        vm.Color.SetColor(ColorRgba.Black);
        vm.Brush.Size = 16;
        vm.BeginCanvasAction(20, 20, 1.0f, 0f, stylusEraser: false);
        vm.MoveCanvasAction(50, 20, 1.0f, 16f);
        vm.EndCanvasAction();
    }

    private static void MakePictureFile(string path)
    {
        using var engine = new PrismaEngine(16, 12, 150.0);
        engine.Reset(16, 12, 150.0, ColorRgba.Transparent);
        engine.Strokes.ApplyBrush(BrushConfig.Default with { Size = 14f, Hardness = 1f, Color = new ColorRgba(220, 40, 50, 255) });
        engine.Strokes.Begin(5f, 6f, 1.0f, 0f);
        engine.Strokes.Move(5f, 6f, 1.0f, 16f);
        engine.Strokes.End();
        engine.Exporter.ExportImage(path);
    }

    [Fact]
    public void ExportOptionsViewModel_ShowsTheRowsTheFormatTakes()
    {
        var png = new ExportOptionsViewModel("png", new ImageExportOptions(), DocumentFormat.Rgb8);
        Assert.Equal("PNG Options", png.Header);
        Assert.True(png.ShowCompression);
        Assert.False(png.ShowQuality);
        Assert.True(png.ShowInterlaced);
        Assert.True(png.ShowIndexed);
        Assert.True(png.ShowEmbedProfile);
        Assert.True(png.ShowConvertToSrgb);
        Assert.True(png.ShowMetadata);
        Assert.False(png.ShowProgressive);
        Assert.False(png.ShowSubsampling);
        Assert.True(png.ShowKeepAlpha);
        Assert.False(png.ShowAlphaFill);   // alpha is stored, so nothing goes under it

        var jpg = new ExportOptionsViewModel("jpg", new ImageExportOptions(), DocumentFormat.Rgb8);
        Assert.Equal("JPEG Options", jpg.Header);
        Assert.False(jpg.ShowCompression);
        Assert.True(jpg.ShowQuality);
        Assert.True(jpg.ShowProgressive);
        Assert.True(jpg.ShowOptimized);
        Assert.True(jpg.ShowSubsampling);
        Assert.False(jpg.ShowInterlaced);
        Assert.False(jpg.ShowKeepAlpha);
        Assert.True(jpg.ShowAlphaFill);    // no alpha channel: the fill color is what there is

        var tiff = new ExportOptionsViewModel("tiff", new ImageExportOptions(), DocumentFormat.Rgb8);
        Assert.Equal("TIFF Options", tiff.Header);
        Assert.True(tiff.ShowCompressionChoice);
        Assert.False(tiff.ShowCompression);
        Assert.False(tiff.ShowQuality);

        var bmp = new ExportOptionsViewModel("bmp", new ImageExportOptions(), DocumentFormat.Rgb8);
        Assert.False(bmp.ShowCompression || bmp.ShowQuality || bmp.ShowEmbedProfile || bmp.ShowMetadata);
        Assert.True(bmp.ShowKeepAlpha);
    }

    [Fact]
    public void ExportOptionsViewModel_MapsTheControlsBackToTheEnginesOptions()
    {
        var vm = new ExportOptionsViewModel("png", new ImageExportOptions(), DocumentFormat.Rgb8)
        {
            Compression = 9.4,       // a slider lands between ticks; the option is whole
            Quality = 13.6,
            Interlaced = true,
            Indexed = true,
            EmbedProfile = false,
            ConvertToSrgb = true,
            KeepAlpha = false,
            AlphaFillHex = "#112233",
            Remember = true
        };
        Assert.True(vm.ShowAlphaFill);    // without alpha, the fill color is a question
        ImageExportAnswer answer = vm.ToAnswer();
        Assert.True(answer.Remember);
        Assert.Equal(9, answer.Options.Compression);
        Assert.Equal(14, answer.Options.Quality);
        Assert.True(answer.Options.Interlaced);
        Assert.True(answer.Options.Indexed);
        Assert.False(answer.Options.EmbedProfile);
        Assert.True(answer.Options.ConvertToSrgb);
        Assert.False(answer.Options.KeepAlpha);
        Assert.Equal(new ColorRgba(0x11, 0x22, 0x33, 255), answer.Options.AlphaFill);

        // A field halfway through being typed keeps the last color that was one.
        vm.AlphaFillHex = "#12";
        Assert.Equal(new ColorRgba(0x11, 0x22, 0x33, 255), vm.AlphaFill);
        vm.AlphaFillHex = "#AABBCC";
        Assert.Equal(new ColorRgba(0xAA, 0xBB, 0xCC, 255), vm.AlphaFill);

        // Values off the controls' range are brought back into it rather than handed on.
        var wild = new ExportOptionsViewModel("jpg", new ImageExportOptions(), DocumentFormat.Rgb8) { Quality = 500, Subsampling = 9 };
        Assert.Equal(100, wild.ToAnswer().Options.Quality);
        Assert.Equal(JpegSubsampling.Quarter, wild.ToAnswer().Options.Subsampling);
    }

    [Fact]
    public async Task OpenImage_AdoptsTheFile_AndSaveWritesThatFormatBack()
    {
        string path = TempFile(".png");
        try
        {
            MakePictureFile(path);
            using var engine = new PrismaEngine(64, 64);
            var dialogs = new FakeFileDialogService { OpenPath = path };
            var recent = new FakeRecentFiles();
            var vm = TestWorkspace.Create(engine, dialogs: dialogs, recent: recent);

            await vm.OpenAsync();

            Assert.Equal(16, engine.Width);
            Assert.Equal(12, engine.Height);
            Assert.Equal(path, vm.DocumentPath);
            Assert.Equal(Path.GetFileName(path), vm.DocumentName);
            Assert.False(vm.IsModified);
            Assert.False(vm.Status.HasNotice);
            Assert.Equal(path, Assert.Single(vm.RecentFiles).Path);
            Assert.Equal(0, vm.Engine.Layers.ActiveIndex);

            ColorRgba openedDab = vm.Engine.Strokes.PickColor(5, 6);
            Assert.True(openedDab.A == 255 && openedDab.R > 150, $"opened dab: {openedDab}");
            // Saving writes back to the same file, in the format the name asks for.
            vm.ClearActiveLayer();
            vm.Engine.Surface.Recomposite();
            ColorRgba clearedDab = vm.Engine.Strokes.PickColor(5, 6);
            Assert.True(clearedDab.A == 0, $"cleared dab: {clearedDab}");
            Assert.True(vm.IsModified);
            await vm.SaveAsync();
            Assert.False(vm.IsModified);
            Assert.Equal(path, vm.DocumentPath);

            using var reloaded = new PrismaEngine(8, 8);
            reloaded.LoadImage(path);
            Assert.Equal(16, reloaded.Width);
            Assert.Equal(12, reloaded.Height);
            // The dab was cleared, so the file holds what was painted, not the file that was opened.
            Assert.Equal(0, reloaded.Strokes.PickColor(5, 6).A);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task OpenImage_InAFormatOtherThanPng_SavesBackInThatFormat()
    {
        string pngPath = TempFile(".png");
        string bmpPath = TempFile(".bmp");
        try
        {
            MakePictureFile(pngPath);
            using (var source = new PrismaEngine(8, 8))
            {
                source.LoadImage(pngPath);
                source.Exporter.ExportImage(bmpPath, "bmp");
            }
            byte[] original = File.ReadAllBytes(bmpPath);

            using var engine = new PrismaEngine(64, 64);
            var dialogs = new FakeFileDialogService { OpenPath = bmpPath };
            var vm = TestWorkspace.Create(engine, dialogs: dialogs);
            await vm.OpenAsync();
            Assert.Equal(bmpPath, vm.DocumentPath);

            vm.ClearActiveLayer();
            await vm.SaveAsync();

            byte[] saved = File.ReadAllBytes(bmpPath);
            Assert.Equal((byte)'B', saved[0]);
            Assert.Equal((byte)'M', saved[1]);
            Assert.False(original.AsSpan().SequenceEqual(saved));
        }
        finally
        {
            File.Delete(pngPath);
            File.Delete(bmpPath);
        }
    }

    [Fact]
    public async Task SaveAs_WritesTheFormatTheDialogNameAsksFor()
    {
        using var engine = new PrismaEngine(48, 32);
        var dialogs = new FakeFileDialogService();
        var prompts = new FakeUserPromptService();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs, prompts: prompts);
        DrawStroke(vm);

        string path = TempFile(".bmp");
        try
        {
            dialogs.SavePath = path;
            await vm.SaveAsAsync();

            Assert.True(File.Exists(path));
            Assert.Equal("bmp", prompts.LastExportFormat);
            Assert.Equal(1, prompts.ExportAsked);
            byte[] bytes = File.ReadAllBytes(path);
            Assert.Equal((byte)'B', bytes[0]);
            Assert.Equal((byte)'M', bytes[1]);
            Assert.Equal(path, vm.DocumentPath);
            Assert.Equal(Path.GetFileName(path), vm.DocumentName);
            Assert.False(vm.IsModified);
            Assert.Equal(path, Assert.Single(vm.RecentFiles).Path);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task SaveAs_WithNoSuffix_WritesAPrismaDocument()
    {
        using var engine = new PrismaEngine(48, 32);
        var dialogs = new FakeFileDialogService();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs);
        DrawStroke(vm);

        string stem = TempFile("");
        string path = stem + ".prisma";
        try
        {
            dialogs.SavePath = stem;
            await vm.SaveAsAsync();

            Assert.True(File.Exists(path));
            byte[] bytes = File.ReadAllBytes(path);
            Assert.Equal("PRISMA\r\n"u8.ToArray(), bytes[..8]);
            Assert.Equal(path, vm.DocumentPath);
            // The suggested name keeps the document's stem and asks for the document's own
            // suffix: Save As writes the document, not a flattened picture.
            Assert.Equal("Untitled.prisma", dialogs.LastSuggestedName);
        }
        finally
        {
            File.Delete(path);
            File.Delete(stem);
        }
    }

    [Fact]
    public async Task Export_CancelledOptionsDialog_WritesNothing()
    {
        using var engine = new PrismaEngine(48, 32);
        var dialogs = new FakeFileDialogService();
        var prompts = new FakeUserPromptService();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs, prompts: prompts);
        DrawStroke(vm);

        string path = TempFile(".jpg");
        try
        {
            dialogs.SavePath = path;
            prompts.ExportAnswers.Enqueue(null);
            await vm.ExportAsync();

            Assert.Equal(1, prompts.ExportAsked);
            Assert.Equal("jpg", prompts.LastExportFormat);
            Assert.False(File.Exists(path));
            Assert.Null(vm.DocumentPath);
            Assert.True(vm.IsModified);
            Assert.Empty(vm.RecentFiles);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task Export_KeepsTheOptionsOnlyWhenRememberWasChecked()
    {
        using var engine = new PrismaEngine(48, 32);
        var dialogs = new FakeFileDialogService();
        var prompts = new FakeUserPromptService();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs, prompts: prompts);
        DrawStroke(vm);

        string first = TempFile(".jpg");
        string second = TempFile(".jpg");
        string third = TempFile(".jpg");
        string fourth = TempFile(".jpg");
        try
        {
            dialogs.SavePath = first;
            prompts.ExportAnswers.Enqueue(new ImageExportAnswer(
                new ImageExportOptions { Quality = 40, Progressive = true }, Remember: true));
            await vm.ExportAsync();

            Assert.True(File.Exists(first));
            byte[] jpeg = File.ReadAllBytes(first);
            Assert.Equal(new byte[] { 0xFF, 0xD8, 0xFF }, jpeg[..3]);

            // The next dialog opens on what was remembered.
            dialogs.SavePath = second;
            await vm.ExportAsync();
            Assert.Equal(40, prompts.LastExportInitial!.Quality);
            Assert.True(prompts.LastExportInitial.Progressive);
            Assert.True(prompts.LastExportRemember);

            // An answer that was not to be remembered writes this file but leaves the dialog's
            // starting point where it was.
            prompts.ExportAnswers.Enqueue(new ImageExportAnswer(
                new ImageExportOptions { Quality = 10 }, Remember: false));
            dialogs.SavePath = third;
            await vm.ExportAsync();
            dialogs.SavePath = fourth;
            await vm.ExportAsync();
            Assert.Equal(40, prompts.LastExportInitial!.Quality);
            Assert.False(prompts.LastExportRemember);
        }
        finally
        {
            foreach (string file in new[] { first, second, third, fourth }) File.Delete(file);
        }
    }

    [Fact]
    public async Task Open_UnreadablePicture_LeavesTheDocumentAlone_AndSaysWhy()
    {
        string path = TempFile(".png");
        try
        {
            File.WriteAllText(path, "definitely not a picture");
            using var engine = new PrismaEngine(64, 48);
            var dialogs = new FakeFileDialogService { OpenPath = path };
            var vm = TestWorkspace.Create(engine, dialogs: dialogs);

            await vm.OpenAsync();

            Assert.True(vm.Status.HasNotice);
            Assert.Contains("Cannot open", vm.Status.NoticeText);
            Assert.Equal(64, engine.Width);
            Assert.Equal(48, engine.Height);
            Assert.Null(vm.DocumentPath);
            Assert.Equal("Untitled", vm.DocumentName);
        }
        finally
        {
            File.Delete(path);
        }
    }
}
