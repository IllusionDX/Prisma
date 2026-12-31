using Prisma.Application.Ports;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

// The program's own document file (.prisma): the layer stack with its format, written by Save
// As and read back by Open. A picture cannot carry a stack or a depth the same way; this file
// is the document itself.
public sealed class NativeDocumentTests
{
    private static string TempFile(string suffix) =>
        Path.Combine(Path.GetTempPath(), $"prisma_doc_{Guid.NewGuid():N}{suffix}");

    private static void PaintDab(PrismaEngine engine, ColorRgba color)
    {
        engine.Strokes.ApplyBrush(BrushConfig.Default with { Size = 14f, Hardness = 1f, Color = color });
        engine.Strokes.Begin(8f, 8f, 1.0f, 0f);
        engine.Strokes.Move(8f, 8f, 1.0f, 16f);
        engine.Strokes.End();
        engine.Surface.Recomposite();
    }

    private static void DrawStroke(WorkspaceViewModel vm)
    {
        vm.SelectTool(ToolKind.Pen);
        vm.Color.SetColor(ColorRgba.Black);
        vm.Brush.Size = 16;
        vm.BeginCanvasAction(20, 20, 1.0f, 0f, stylusEraser: false);
        vm.MoveCanvasAction(50, 20, 1.0f, 16f);
        vm.EndCanvasAction();
    }

    [Theory]
    [InlineData(ColorMode.Rgb, ChannelDepth.Int8)]
    [InlineData(ColorMode.Rgb, ChannelDepth.Int16)]
    [InlineData(ColorMode.Rgb, ChannelDepth.Half)]
    [InlineData(ColorMode.Rgb, ChannelDepth.Float)]
    [InlineData(ColorMode.Cmyk, ChannelDepth.Int8)]
    [InlineData(ColorMode.Cmyk, ChannelDepth.Int16)]
    [InlineData(ColorMode.Cmyk, ChannelDepth.Float)]
    public void SaveNative_RoundTripsTheDocumentInItsOwnFormat(ColorMode mode, ChannelDepth depth)
    {
        string path = TempFile(".prisma");
        try
        {
            var format = new DocumentFormat(mode, depth);
            byte[] magic;
            using (var source = new PrismaEngine(48, 32, 150.0))
            {
                source.Reset(40, 30, 150.0, ColorRgba.Transparent, format);
                PaintDab(source, new ColorRgba(220, 40, 50, 255));
                source.SaveNative(path);
                magic = File.ReadAllBytes(path)[..8];
            }
            Assert.Equal("PRISMA\r\n"u8.ToArray(), magic);

            using var opened = new PrismaEngine(8, 8);
            opened.LoadNative(path);
            Assert.Equal(format, opened.Format);
            Assert.Equal(40, opened.Width);
            Assert.Equal(30, opened.Height);
            Assert.Equal(150.0, opened.Dpi);
            Assert.False(opened.IsModified);
            ColorRgba dab = opened.Strokes.PickColor(8, 8);
            Assert.True(dab.A == 255 && dab.R > 170 && dab.G < 100 && dab.B < 110, $"dab: {dab}");
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public void SaveNative_KeepsTheStackAndItsSettings()
    {
        string path = TempFile(".prisma");
        try
        {
            int multiply = LayerStack.GetBlendModeNames().ToList().IndexOf("multiply");
            Assert.True(multiply > 0);
            using (var source = new PrismaEngine(64, 48, 300.0))
            {
                source.Reset(64, 48, 300.0, ColorRgba.White, DocumentFormat.Rgb8);
                source.Layers.Rename(0, "Paper");
                int ink = source.Layers.Add("Ink");
                source.Layers.SetBlendMode(ink, multiply);
                source.Layers.SetOpacity(ink, 0.5f);
                source.Layers.SetClipped(ink, true);
                source.Layers.SetVisible(ink, false);
                source.Layers.Fill(ink, new ColorRgba(30, 60, 200, 255));
                source.SaveNative(path);
            }

            using var opened = new PrismaEngine(8, 8);
            opened.LoadNative(path);
            Assert.Equal(2, opened.Layers.Count);
            Assert.Equal(1, opened.Layers.ActiveIndex);
            var top = opened.Layers.SnapshotTopDown()[0];
            Assert.Equal("Ink", top.Name);
            Assert.Equal(multiply, top.BlendMode);
            Assert.Equal(0.5f, top.Opacity);
            Assert.True(top.Clipped);
            Assert.False(top.Visible);
            Assert.True(top.IsActive);
            var bottom = opened.Layers.SnapshotTopDown()[1];
            Assert.Equal("Paper", bottom.Name);
            Assert.True(bottom.Visible);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task SaveAs_DefaultsToThePrismaDocument_AndSaveWritesItWhole()
    {
        string path = TempFile(".prisma");
        try
        {
            using var engine = new PrismaEngine(64, 48);
            var dialogs = new FakeFileDialogService { SavePath = path };
            var prompts = new FakeUserPromptService();
            var vm = TestWorkspace.Create(engine, dialogs: dialogs, prompts: prompts);

            DrawStroke(vm);
            await vm.SaveAsAsync();

            Assert.True(File.Exists(path));
            Assert.Equal("PRISMA\r\n"u8.ToArray(), File.ReadAllBytes(path)[..8]);
            Assert.Equal("Untitled.prisma", dialogs.LastSuggestedName);
            Assert.True(dialogs.LastSaveNativeDocument);
            Assert.Equal(0, prompts.ExportAsked);
            Assert.Equal(path, vm.DocumentPath);
            Assert.Equal(Path.GetFileName(path), vm.DocumentName);
            Assert.False(vm.IsModified);
            Assert.Equal(path, Assert.Single(vm.RecentFiles).Path);

            // Save goes back to the same file without asking for a name or a format.
            DrawStroke(vm);
            Assert.True(vm.IsModified);
            int asked = dialogs.AskedTitles.Count;
            await vm.SaveAsync();
            Assert.Equal(asked, dialogs.AskedTitles.Count);
            Assert.Equal(0, prompts.ExportAsked);
            Assert.False(vm.IsModified);

            using var reopened = new PrismaEngine(8, 8);
            reopened.LoadNative(path);
            Assert.Equal(64, reopened.Width);
            Assert.Equal(48, reopened.Height);
            ColorRgba stroke = reopened.Strokes.PickColor(35, 20);
            Assert.True(stroke.A == 255, $"stroke: {stroke}");
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task OpenPrisma_AdoptsTheDocumentItsFormatAndItsPath()
    {
        string path = TempFile(".prisma");
        try
        {
            var format = new DocumentFormat(ColorMode.Rgb, ChannelDepth.Int16);
            using (var source = new PrismaEngine(64, 48))
            {
                var dialogs = new FakeFileDialogService { SavePath = path };
                var prompts = new FakeUserPromptService();
                prompts.NewDocumentAnswers.Enqueue(new NewDocumentRequest(64, 48, 150.0, true, format));
                var vm = TestWorkspace.Create(source, dialogs: dialogs, prompts: prompts);
                await vm.NewDocumentAsync();
                source.Layers.Add("Ink");
                await vm.SaveAsAsync();
            }

            using var engine = new PrismaEngine(16, 16);
            var openDialogs = new FakeFileDialogService { OpenPath = path };
            var opened = TestWorkspace.Create(engine, dialogs: openDialogs);
            await opened.OpenAsync();

            Assert.Equal(format, engine.Format);
            Assert.Equal(64, engine.Width);
            Assert.Equal(48, engine.Height);
            Assert.Equal(150.0, engine.Dpi);
            Assert.Equal(2, engine.Layers.Count);
            Assert.Equal(path, opened.DocumentPath);
            Assert.Equal(Path.GetFileName(path), opened.DocumentName);
            Assert.False(opened.IsModified);
            Assert.Contains("RGB 16", opened.Status.DocumentInfo);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task OpenPrisma_OfADamagedFile_SaysWhy_AndLeavesTheDocumentAlone()
    {
        string path = TempFile(".prisma");
        try
        {
            File.WriteAllText(path, "this is not a Prisma document");
            using var engine = new PrismaEngine(32, 24);
            var dialogs = new FakeFileDialogService { OpenPath = path };
            var vm = TestWorkspace.Create(engine, dialogs: dialogs);

            await vm.OpenAsync();

            Assert.True(vm.Status.HasNotice);
            Assert.Contains("Cannot open", vm.Status.NoticeText);
            Assert.Equal(32, engine.Width);
            Assert.Equal("Untitled", vm.DocumentName);
            Assert.Null(vm.DocumentPath);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task Export_DoesNotWriteAPrismaDocument()
    {
        string path = TempFile(".prisma");
        try
        {
            using var engine = new PrismaEngine(48, 32);
            var dialogs = new FakeFileDialogService { SavePath = path };
            var prompts = new FakeUserPromptService();
            var vm = TestWorkspace.Create(engine, dialogs: dialogs, prompts: prompts);
            DrawStroke(vm);

            await vm.ExportAsync();

            Assert.False(File.Exists(path));
            Assert.True(vm.Status.HasNotice);
            Assert.Contains("Save As", vm.Status.NoticeText);
            Assert.Equal(0, prompts.ExportAsked);
            Assert.Null(vm.DocumentPath);
            Assert.False(dialogs.LastSaveNativeDocument);
        }
        finally
        {
            File.Delete(path);
        }
    }
}
