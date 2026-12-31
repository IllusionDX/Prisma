using Prisma.Application.Ports;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Infrastructure.Persistence;
using Prisma.Presentation.ViewModels;

namespace Prisma.UnitTests;

// Test doubles for the services the workspace asks: file dialogs, user prompts and the recent
// files list. They record what was picked, what was asked and what was remembered.
internal sealed class FakeFileDialogService : IFileDialogService
{
    public string? OpenPath { get; set; }
    public string? SavePath { get; set; }
    public string? LastSuggestedName { get; private set; }
    public string? LastTitle { get; private set; }
    public bool? LastSaveNativeDocument { get; private set; }
    public List<string> AskedTitles { get; } = [];

    public Task<string?> PickOpenPathAsync() => Task.FromResult(OpenPath);

    public Task<string?> PickSavePathAsync(string suggestedFileName, string title, bool nativeDocument)
    {
        LastSuggestedName = suggestedFileName;
        LastTitle = title;
        LastSaveNativeDocument = nativeDocument;
        AskedTitles.Add(title);
        return Task.FromResult(SavePath);
    }
}

internal sealed class FakeUserPromptService : IUserPromptService
{
    public Queue<NewDocumentRequest?> NewDocumentAnswers { get; } = new();
    public Queue<UnsavedChangesChoice> UnsavedAnswers { get; } = new();
    public Queue<ImageExportAnswer?> ExportAnswers { get; } = new();
    public int UnsavedAsked { get; private set; }
    public int ExportAsked { get; private set; }
    public string? LastAskedName { get; private set; }
    public string? LastExportFormat { get; private set; }
    public ImageExportOptions? LastExportInitial { get; private set; }
    public bool? LastExportRemember { get; private set; }
    public DocumentFormat LastExportDocument { get; private set; }

    public Task<NewDocumentRequest?> AskNewDocumentAsync(NewDocumentRequest initial) =>
        Task.FromResult(NewDocumentAnswers.Count > 0 ? NewDocumentAnswers.Dequeue() : initial);

    public Task<UnsavedChangesChoice> AskUnsavedChangesAsync(string documentName)
    {
        UnsavedAsked++;
        LastAskedName = documentName;
        return Task.FromResult(UnsavedAnswers.Count > 0 ? UnsavedAnswers.Dequeue()
                                                       : UnsavedChangesChoice.Cancel);
    }

    // With nothing queued the answer is what pressing OK without touching anything means: the
    // options the dialog was opened with, remembered as they were.
    public Task<ImageExportAnswer?> AskImageExportOptionsAsync(string format, ImageExportOptions initial,
        bool remember, DocumentFormat document)
    {
        ExportAsked++;
        LastExportFormat = format;
        LastExportInitial = initial;
        LastExportRemember = remember;
        LastExportDocument = document;
        ImageExportAnswer? answer = ExportAnswers.Count > 0 ? ExportAnswers.Dequeue()
                                                            : new ImageExportAnswer(initial, remember);
        return Task.FromResult(answer);
    }
}

internal sealed class FakeRecentFiles : IRecentFiles
{
    private readonly List<string> _paths = [];

    public IReadOnlyList<RecentFile> List() => _paths.Select(p => new RecentFile(p)).ToList();

    public void Add(string path)
    {
        _paths.RemoveAll(p => string.Equals(p, path, StringComparison.OrdinalIgnoreCase));
        _paths.Insert(0, path);
    }

    public void Forget(string path) =>
        _paths.RemoveAll(p => string.Equals(p, path, StringComparison.OrdinalIgnoreCase));

    public void Clear() => _paths.Clear();
}

internal static class TestWorkspace
{
    public static WorkspaceViewModel Create(PrismaEngine engine,
        FakeFileDialogService? dialogs = null, FakeUserPromptService? prompts = null,
        FakeRecentFiles? recent = null, PresetStore? presets = null) =>
        new(engine, new NativeDocumentPersistence(engine), dialogs ?? new FakeFileDialogService(),
            prompts ?? new FakeUserPromptService(), recent ?? new FakeRecentFiles(),
            presets ?? new PresetStore(TempPresetRoot()));

    // Each workspace gets its own empty preset folder: the factory .ptl presets are always
    // there (they are embedded) and nothing a test saves leaks into the next one.
    public static string TempPresetRoot() =>
        Path.Combine(Path.GetTempPath(), "prisma_presets_" + Guid.NewGuid().ToString("N"));
}
