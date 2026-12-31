using Avalonia;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Markup.Xaml;
using Prisma.App.Input;
using Prisma.App.Services;
using Prisma.App.Shell;
using Prisma.App.Theme;
using Prisma.Engine;
using Prisma.Infrastructure.Persistence;
using Prisma.Presentation.ViewModels;

namespace Prisma.App;

public sealed class App : Avalonia.Application
{
    private PrismaEngine? _engine;
    private WinTabBridge? _winTab;

    public override void Initialize()
    {
        Program.MarkStartup("App.Initialize() enter");
        AvaloniaXamlLoader.Load(this);
        Program.MarkStartup("App.Initialize() XAML loaded");
    }

    public override void OnFrameworkInitializationCompleted()
    {
        Program.MarkStartup("OnFrameworkInitializationCompleted() enter");
        if (ApplicationLifetime is IClassicDesktopStyleApplicationLifetime desktop)
        {
            // Direct, zero-reflection composition root (NativeAOT-friendly & parallel prewarmed).
            var pre = Program.PrewarmTask?.GetAwaiter().GetResult();
            JsonAppSettingsStore settingsStore;
            Application.Settings.AppSettings settings;
            AvaloniaFileDialogService dialogs;
            AvaloniaUserPromptService prompts;
            WorkspaceViewModel workspace;

            if (pre is not null)
            {
                settingsStore = pre.SettingsStore;
                settings = pre.Settings;
                _engine = pre.Engine;
                dialogs = pre.Dialogs;
                prompts = pre.Prompts;
                workspace = pre.Workspace;
            }
            else
            {
                settingsStore = new JsonAppSettingsStore();
                settings = settingsStore.Load();
                _engine = new PrismaEngine(width: 1280, height: 720, dpi: 300.0);
                var persistence = new NativeDocumentPersistence(_engine);
                dialogs = new AvaloniaFileDialogService();
                prompts = new AvaloniaUserPromptService();
                var recent = new RecentFilesStore(RecentFilesStore.DefaultPath);
                var presets = new PresetStore(PresetStore.DefaultRoot);
                var brushLibrary = new JsonBrushLibraryStore();
                workspace = new WorkspaceViewModel(_engine, persistence, dialogs, prompts, recent, presets, brushLibrary);
                workspace.ApplyAppSettings(settings);
            }

            ThemeManager.Apply(settings.ThemeId, settings.AccentId);
            _winTab = new WinTabBridge();
            Program.MarkStartup("Prewarm + Theme + WinTabBridge ready");

            var mainWindow = new MainWindow(workspace, _winTab, settings, settingsStore);
            Program.MarkStartup("new MainWindow() done");
            mainWindow.Opened += (_, _) => Program.MarkStartup("MainWindow.Opened");

            dialogs.AttachOwner(mainWindow);
            prompts.AttachOwner(mainWindow);
            desktop.MainWindow = mainWindow;
            desktop.ShutdownRequested += (_, _) =>
            {
                _winTab?.Dispose();
                _engine?.Dispose();
            };
        }

        base.OnFrameworkInitializationCompleted();
        Program.MarkStartup("OnFrameworkInitializationCompleted() exit");
    }
}
