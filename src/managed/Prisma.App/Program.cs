using System.Diagnostics;
using System.Runtime.InteropServices;
using Avalonia;
using Prisma.App.Services;
using Prisma.Application.Settings;
using Prisma.Engine;
using Prisma.Infrastructure.Persistence;
using Prisma.Presentation.ViewModels;

namespace Prisma.App;

internal sealed record StartupPrewarm(
    JsonAppSettingsStore SettingsStore,
    AppSettings Settings,
    PrismaEngine Engine,
    AvaloniaFileDialogService Dialogs,
    AvaloniaUserPromptService Prompts,
    WorkspaceViewModel Workspace);

public static partial class Program
{
    internal static readonly Stopwatch StartupClock = Stopwatch.StartNew();
    internal static readonly bool ProfileStartup =
        string.Equals(Environment.GetEnvironmentVariable("PRISMA_PROFILE_STARTUP"), "1", StringComparison.Ordinal);

    internal static Task<StartupPrewarm>? PrewarmTask;

    internal static void MarkStartup(string phase)
    {
        if (ProfileStartup)
            Console.Error.WriteLine($"[STARTUP +{StartupClock.ElapsedMilliseconds,4}ms] {phase}");
    }

    [LibraryImport("winmm.dll")]
    private static partial uint timeBeginPeriod(uint uPeriod);

    [LibraryImport("winmm.dll")]
    private static partial uint timeEndPeriod(uint uPeriod);

    [STAThread]
    public static void Main(string[] args)
    {
        MarkStartup("Main() enter");
        bool highResTimer = OperatingSystem.IsWindows() && timeBeginPeriod(1) == 0;

        // Overlap C++ engine DLL load, VulkanComputeDevice warm-up, disk settings/presets,
        // and WorkspaceViewModel construction with Avalonia platform + XAML initialization.
        PrewarmTask = Task.Run(() =>
        {
            var settingsStore = new JsonAppSettingsStore();
            var settings = settingsStore.Load();
            var engine = new PrismaEngine(width: 1280, height: 720, dpi: 300.0);
            var persistence = new NativeDocumentPersistence(engine);
            var dialogs = new AvaloniaFileDialogService();
            var prompts = new AvaloniaUserPromptService();
            var recent = new RecentFilesStore(RecentFilesStore.DefaultPath);
            var presets = new PresetStore(PresetStore.DefaultRoot);
            var brushLibrary = new JsonBrushLibraryStore();
            var workspace = new WorkspaceViewModel(engine, persistence, dialogs, prompts, recent, presets, brushLibrary);
            workspace.ApplyAppSettings(settings);
            MarkStartup("PrewarmTask done (bg)");
            return new StartupPrewarm(settingsStore, settings, engine, dialogs, prompts, workspace);
        });

        try
        {
            BuildAvaloniaApp().StartWithClassicDesktopLifetime(args);
        }
        finally
        {
            PrismaEngine.ShutdownNative();
            if (highResTimer)
                timeEndPeriod(1);
        }
    }

    public static Win32PlatformOptions CreateWin32PlatformOptions() => new()
    {
        // GPU-composited UI (ANGLE D3D11 + DirectComposition) eliminates full-window Software GDI
        // blanking during live horizontal GridSplitter drags alongside NativeCanvasHost, while
        // keeping Software as an automatic fallback on PCs without a compatible GPU.
        RenderingMode = [Win32RenderingMode.AngleEgl, Win32RenderingMode.Wgl, Win32RenderingMode.Software]
    };

    public static AppBuilder BuildAvaloniaApp()
    {
        var builder = AppBuilder.Configure<App>()
            .UsePlatformDetect()
            .With(CreateWin32PlatformOptions())
            .With(new X11PlatformOptions
            {
                RenderingMode = [X11RenderingMode.Vulkan, X11RenderingMode.Glx, X11RenderingMode.Egl, X11RenderingMode.Software]
            });

#if DEBUG
        builder = builder.LogToTrace();
#endif
        return builder;
    }
}
