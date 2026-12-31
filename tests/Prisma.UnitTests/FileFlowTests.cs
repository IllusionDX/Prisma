using Prisma.Application.Ports;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;
using Xunit;

namespace Prisma.UnitTests;

public sealed class FileFlowTests
{
    private static string FixturePath =>
        Path.Combine(AppContext.BaseDirectory, "fixtures", "layers.clip");

    private static void DrawStroke(WorkspaceViewModel vm)
    {
        vm.SelectTool(ToolKind.Pen);
        vm.Color.SetColor(ColorRgba.Black);
        vm.Brush.Size = 16;
        vm.BeginCanvasAction(20, 20, 1.0f, 0f, stylusEraser: false);
        vm.MoveCanvasAction(50, 20, 1.0f, 16f);
        vm.EndCanvasAction();
    }

    private static string TempFile(string suffix) =>
        Path.Combine(Path.GetTempPath(), $"prisma_{Guid.NewGuid():N}{suffix}");

    [Fact]
    public void NewDocumentViewModel_ConvertsUnitsAroundItsOwnPixelsAndDpi()
    {
        var vm = new NewDocumentViewModel();   // 1600 x 1200 at 300 dpi
        Assert.Equal(1600, vm.WidthPixels);
        Assert.Equal(1200, vm.HeightPixels);
        Assert.Equal(300.0, vm.Dpi);

        vm.ChooseSizeUnit(1);   // cm
        Assert.Equal(1600.0 / (300.0 / 2.54), vm.WidthValue, 6);
        vm.WidthValue = 10.0;
        vm.AdoptSize();
        Assert.Equal((int)Math.Round(10.0 * 300.0 / 2.54), vm.WidthPixels);

        vm.ChooseResolutionUnit(1);   // px/cm
        Assert.Equal(300.0 / 2.54, vm.ResolutionValue, 6);
        vm.ResolutionValue = 100.0;
        vm.AdoptResolution();
        Assert.Equal(254.0, vm.Dpi, 6);   // 100 px/cm is 254 px/in
        vm.AdoptSize();                    // the physical size holds, the pixels follow
        Assert.Equal(1000, vm.WidthPixels);

        vm.ChooseSizeUnit(0);   // px
        Assert.Equal(vm.WidthPixels, vm.WidthValue);
        Assert.Equal(vm.HeightPixels, vm.HeightValue);
        vm.ChooseResolutionUnit(0);   // px/in
        Assert.Equal(vm.Dpi, vm.ResolutionValue, 6);
    }

    [Fact]
    public async Task NewDocument_WithWhitePage_IsCleanAndWhite()
    {
        using var engine = new PrismaEngine(128, 128);
        var prompts = new FakeUserPromptService();
        prompts.NewDocumentAnswers.Enqueue(new NewDocumentRequest(64, 48, 150.0, true, DocumentFormat.Rgb8));
        var vm = TestWorkspace.Create(engine, prompts: prompts);

        await vm.NewDocumentAsync();

        Assert.Equal(64, engine.Width);
        Assert.Equal(48, engine.Height);
        Assert.Equal(150.0, engine.Dpi);
        Assert.Equal(1, engine.Layers.Count);
        Assert.Equal("Background", engine.Layers.SnapshotTopDown()[0].Name);
        Assert.False(engine.IsModified);
        Assert.False(vm.CanUndo);
        Assert.Null(vm.DocumentPath);
        Assert.Equal("Untitled", vm.DocumentName);
        Assert.StartsWith("Untitled (", vm.Status.WindowTitle);
        engine.Surface.Recomposite();
        Assert.Equal(ColorRgba.White, engine.Strokes.PickColor(10, 10));
    }

    [Fact]
    public async Task NewDocument_Transparent_LeavesTheBottomLayerEmpty()
    {
        using var engine = new PrismaEngine(128, 128);
        var prompts = new FakeUserPromptService();
        prompts.NewDocumentAnswers.Enqueue(new NewDocumentRequest(64, 48, 72.0, false, DocumentFormat.Rgb8));
        var vm = TestWorkspace.Create(engine, prompts: prompts);

        await vm.NewDocumentAsync();

        Assert.False(engine.IsModified);
        engine.Surface.Recomposite();
        Assert.Equal(ColorRgba.Transparent, engine.Strokes.PickColor(10, 10));
    }

    [Fact]
    public async Task NewDocument_Cancelled_LeavesTheDocumentAlone()
    {
        using var engine = new PrismaEngine(96, 64, 150.0);
        var prompts = new FakeUserPromptService();
        prompts.NewDocumentAnswers.Enqueue(null);
        var vm = TestWorkspace.Create(engine, prompts: prompts);

        await vm.NewDocumentAsync();

        Assert.Equal(96, engine.Width);
        Assert.Equal(64, engine.Height);
        Assert.Equal(150.0, engine.Dpi);
        Assert.Equal(0, prompts.UnsavedAsked);
    }

    [Fact]
    public async Task NewDocument_WithUnsavedChanges_OpensNewTabAndCloseAsksBeforeDiscarding()
    {
        using var engine = new PrismaEngine(128, 128);
        var prompts = new FakeUserPromptService();
        using var vm = TestWorkspace.Create(engine, prompts: prompts);
        DrawStroke(vm);
        Assert.True(vm.IsModified);
        var firstTab = vm.ActiveTab!;

        // Multi-document: New opens a second tab without disturbing the modified first tab.
        prompts.NewDocumentAnswers.Enqueue(new NewDocumentRequest(40, 30, 300.0, false, DocumentFormat.Rgb8));
        await vm.NewDocumentAsync();
        Assert.Equal(2, vm.Tabs.Count);
        Assert.Equal(40, vm.Engine.Width);
        Assert.False(vm.IsModified);

        // Switching back to the modified first tab and attempting to close asks, and Cancel keeps it.
        vm.SwitchToTab(firstTab);
        prompts.UnsavedAnswers.Enqueue(UnsavedChangesChoice.Cancel);
        await vm.CloseActiveTabAsync();
        Assert.Equal(1, prompts.UnsavedAsked);
        Assert.Equal("Untitled", prompts.LastAskedName);
        Assert.Equal(2, vm.Tabs.Count);
        Assert.True(vm.IsModified);

        // Discard closes the modified tab cleanly.
        prompts.UnsavedAnswers.Enqueue(UnsavedChangesChoice.Discard);
        await vm.CloseActiveTabAsync();
        Assert.Single(vm.Tabs);
        Assert.Equal(40, vm.Engine.Width);
    }

    [Fact]
    public async Task SaveAs_AdoptsTheFile_MarksSaved_AndRemembersIt()
    {
        using var engine = new PrismaEngine(48, 32);
        var dialogs = new FakeFileDialogService();
        var recent = new FakeRecentFiles();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs, recent: recent);
        DrawStroke(vm);
        Assert.True(vm.IsModified);

        string path = TempFile(".png");
        try
        {
            dialogs.SavePath = path;
            await vm.SaveAsAsync();

            Assert.True(File.Exists(path));
            Assert.Equal("Save As", dialogs.LastTitle);
            Assert.Equal("Untitled.prisma", dialogs.LastSuggestedName);
            Assert.True(dialogs.LastSaveNativeDocument);
            Assert.Equal(path, vm.DocumentPath);
            Assert.Equal(Path.GetFileName(path), vm.DocumentName);
            Assert.False(vm.IsModified);
            Assert.StartsWith(Path.GetFileName(path) + " (", vm.Status.WindowTitle);
            Assert.False(vm.Status.HasNotice);
            Assert.Equal(path, Assert.Single(vm.RecentFiles).Path);

            // Save goes back to the same file without asking for a name.
            DrawStroke(vm);
            Assert.True(vm.IsModified);
            int asked = dialogs.AskedTitles.Count;
            await vm.SaveAsync();
            Assert.Equal(asked, dialogs.AskedTitles.Count);
            Assert.False(vm.IsModified);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task Export_WritesTheFile_WithoutAdoptingItOrCountingAsSave()
    {
        using var engine = new PrismaEngine(48, 32);
        var dialogs = new FakeFileDialogService();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs);
        DrawStroke(vm);

        string path = TempFile(".png");
        try
        {
            dialogs.SavePath = path;
            await vm.ExportAsync();

            Assert.True(File.Exists(path));
            Assert.Equal("Export", dialogs.LastTitle);
            Assert.Null(vm.DocumentPath);
            Assert.Equal("Untitled", vm.DocumentName);
            Assert.True(vm.IsModified);
            Assert.Empty(vm.RecentFiles);
            Assert.StartsWith("Untitled *", vm.Status.WindowTitle);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public async Task OpenClip_TitlesWithTheFileName_AndRemembersTheFile()
    {
        using var engine = new PrismaEngine(128, 128);
        var dialogs = new FakeFileDialogService { OpenPath = FixturePath };
        var recent = new FakeRecentFiles();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs, recent: recent);

        await vm.OpenAsync();

        Assert.Equal("layers.clip", vm.DocumentName);
        Assert.Null(vm.DocumentPath);
        Assert.StartsWith("layers.clip (", vm.Status.WindowTitle);
        Assert.True(vm.HasRecentFiles);
        var entry = Assert.Single(vm.RecentFiles);
        Assert.Equal(FixturePath, entry.Path);
        Assert.Equal("layers.clip", entry.Name);
        Assert.False(vm.IsModified);
    }

    [Fact]
    public async Task OpenRecent_MissingFile_IsSaidOutLoud_AndClearForgetsTheList()
    {
        using var engine = new PrismaEngine(128, 128);
        var recent = new FakeRecentFiles();
        recent.Add(FixturePath);
        var vm = TestWorkspace.Create(engine, recent: recent);
        Assert.True(vm.HasRecentFiles);

        await vm.OpenRecentAsync(TempFile(".clip"));
        Assert.True(vm.Status.HasNotice);
        Assert.Contains("not there anymore", vm.Status.NoticeText);

        await vm.OpenRecentAsync(FixturePath);
        Assert.Equal(320, engine.Width);
        Assert.Equal("layers.clip", vm.DocumentName);
        Assert.False(vm.Status.HasNotice);

        vm.ClearRecentFiles();
        Assert.False(vm.HasRecentFiles);
        Assert.Empty(vm.RecentFiles);
        Assert.Empty(recent.List());
    }

    [Fact]
    public async Task ConfirmLeave_WithSaveChoice_WritesTheFileFirst()
    {
        using var engine = new PrismaEngine(48, 32);
        var dialogs = new FakeFileDialogService();
        var prompts = new FakeUserPromptService();
        var vm = TestWorkspace.Create(engine, dialogs: dialogs, prompts: prompts);
        DrawStroke(vm);

        string path = TempFile(".png");
        try
        {
            dialogs.SavePath = path;
            prompts.UnsavedAnswers.Enqueue(UnsavedChangesChoice.Save);
            Assert.True(await vm.ConfirmLeaveAsync());
            Assert.True(File.Exists(path));
            Assert.False(vm.IsModified);
            Assert.Equal("Save As", dialogs.LastTitle);
        }
        finally
        {
            File.Delete(path);
        }

        // A save that was cancelled is not an answer to leave on: a document with no file yet
        // asks for a name, and cancelling that keeps it.
        using var other = new PrismaEngine(48, 32);
        var otherDialogs = new FakeFileDialogService();
        var otherPrompts = new FakeUserPromptService();
        var otherVm = TestWorkspace.Create(other, dialogs: otherDialogs, prompts: otherPrompts);
        DrawStroke(otherVm);
        otherDialogs.SavePath = null;
        otherPrompts.UnsavedAnswers.Enqueue(UnsavedChangesChoice.Save);
        Assert.False(await otherVm.ConfirmLeaveAsync());
        Assert.True(otherVm.IsModified);
    }
}
