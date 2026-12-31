using System.Diagnostics;
using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.Rendering.Composition;
using Avalonia.Threading;
using Prisma.Engine;
using EngineRect = Prisma.Engine.Models.PixelRect;

namespace Prisma.App.Controls;

/// <summary>
/// Zero-copy Vulkan 1.1 direct GPU canvas presenter built on Avalonia 12's cross-platform
/// ICompositionGpuInterop + CompositionDrawingSurface with real hardware Vulkan binary
/// semaphore synchronization (renderComplete -> Avalonia -> presentDone).
///
/// Automatically falls back to sparse WriteableBitmap presentation whenever Avalonia is not
/// running on a matching Vulkan GPU (e.g. ANGLE, Software, macOS, or headless tests).
/// </summary>
public sealed partial class VulkanGpuCanvasPresenter : ICanvasPresenter
{
    private readonly CanvasBitmapPresenter _fallback = new();

    private const int SlotCount = 2;

    private sealed class PresentSlot
    {
        public int Index;
        public ICompositionImportedGpuImage? Image;
        public ICompositionImportedGpuSemaphore? RenderCompleteSem;
        public ICompositionImportedGpuSemaphore? PresentDoneSem;
        public bool InFlight;
        public bool HasPresentedOnce;
        public Task? InFlightTask;
    }

    private Control? _hostControl;
    private PrismaEngine? _engine;
    private PrismaEngine? _gpuEngine;
    private Compositor? _compositor;
    private ICompositionGpuInterop? _interop;
    private CompositionDrawingSurface? _drawingSurface;
    private CompositionSurfaceVisual? _surfaceVisual;
    private readonly PresentSlot[] _slots = [new() { Index = 0 }, new() { Index = 1 }];
    private int _nextSlot;

    private bool _gpuActive;
    private bool _initInFlight;
    private bool _presentPending;
    private bool _disposed;
    private Task? _shutdownTask;
    private int _surfaceWidth;
    private int _surfaceHeight;
    private int _initGeneration;

    private double _panX;
    private double _panY;
    private double _zoom = 1.0;
    private double _rotationRad;
    private bool _flipH;
    private bool _flipV;
    private double _viewportW;
    private double _viewportH;

    public bool IsGpuDirect => _gpuActive;
    public string PresenterLabel => _gpuActive ? "Vulkan 1.1 Zero-Copy GPU" : _fallback.PresenterLabel;
    public CompositionDrawingSurface? SharedGpuSurface => _gpuActive ? _drawingSurface : null;

    public event Action? ModeChanged;
    public event Action? OverviewInvalidated
    {
        add => _fallback.OverviewInvalidated += value;
        remove => _fallback.OverviewInvalidated -= value;
    }

    [LibraryImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool CloseHandle(nint handle);

    [LibraryImport("libc", EntryPoint = "close")]
    private static partial int PosixClose(int fd);

    private static void CloseOsHandle(GpuExternalHandleKind kind, nint handle)
    {
        if (handle == 0) return;
        try
        {
            if (kind == GpuExternalHandleKind.VulkanWin32Nt && OperatingSystem.IsWindows())
                CloseHandle(handle);
            else if (kind == GpuExternalHandleKind.VulkanPosixFd && !OperatingSystem.IsWindows())
                PosixClose((int)handle);
        }
        catch
        {
            // Best-effort cleanup of duplicated kernel handle.
        }
    }

    public void AttachHost(Control hostControl, PrismaEngine engine)
    {
        _hostControl = hostControl;
        _engine = engine;
        _fallback.AttachHost(hostControl, engine);
        BeginInitializeGpu();
    }

    public void EnsureSize(int width, int height)
    {
        _fallback.EnsureSize(width, height);
        if (_gpuActive && (width != _surfaceWidth || height != _surfaceHeight) && width > 0 && height > 0)
        {
            BeginInitializeGpu();
        }
    }

    public void RefreshFull(PrismaEngine engine)
    {
        _engine = engine;
        _fallback.RefreshFull(engine);

        if (_gpuActive)
        {
            if (engine.Width != _surfaceWidth || engine.Height != _surfaceHeight)
            {
                BeginInitializeGpu();
                return;
            }
            // Queue a full GPU present into the shared VkImage.
            FlushGpuPresent(engine);
        }
        else if (_hostControl is not null && !_initInFlight)
        {
            BeginInitializeGpu();
        }
    }

    public void RefreshRects(PrismaEngine engine, IReadOnlyList<EngineRect> rects)
    {
        _engine = engine;
        if (_gpuActive)
        {
            FlushGpuPresent(engine);
            return;
        }
        _fallback.RefreshRects(engine, rects);
    }

    public void FlushGpuPresent(PrismaEngine engine)
    {
        _engine = engine;
        if (_disposed || !_gpuActive || _drawingSurface is null)
        {
            return;
        }

        if (_interop is { IsLost: true } ||
            _slots[0].Image is null || _slots[0].Image!.IsLost ||
            _slots[1].Image is null || _slots[1].Image!.IsLost)
        {
            BeginInitializeGpu();
            return;
        }

        if (engine.Width != _surfaceWidth || engine.Height != _surfaceHeight)
        {
            BeginInitializeGpu();
            return;
        }

        // Pick a free ping-pong slot so C++ can submit frame N+1 while Avalonia presents frame N.
        PresentSlot? slot = null;
        for (int attempt = 0; attempt < SlotCount; attempt++)
        {
            int idx = (_nextSlot + attempt) % SlotCount;
            if (!_slots[idx].InFlight)
            {
                slot = _slots[idx];
                _nextSlot = (idx + 1) % SlotCount;
                break;
            }
        }

        if (slot is null)
        {
            _presentPending = true;
            return;
        }

        if (!engine.Surface.TryFlushGpuPresent(waitForPresentDone: slot.HasPresentedOnce, out int presentedTiles, slotIndex: slot.Index))
        {
            FallbackToBitmap("TryFlushGpuPresent failed");
            return;
        }

        if (presentedTiles <= 0)
        {
            return;
        }

        slot.InFlight = true;
        slot.HasPresentedOnce = true;
        slot.InFlightTask = SubmitPresentToAvaloniaAsync(
            engine, _drawingSurface, slot, slot.Image!, slot.RenderCompleteSem!, slot.PresentDoneSem!);
    }

    private static readonly string? LogPath = Environment.GetEnvironmentVariable("PRISMA_PRESENT_LOG");

    private static void LogPresent(string msg)
    {
        Debug.WriteLine($"[Prisma GPU Present] {msg}");
        if (!string.IsNullOrEmpty(LogPath))
        {
            try { File.AppendAllText(LogPath, $"[{DateTime.UtcNow:HH:mm:ss.fff}] {msg}{Environment.NewLine}"); }
            catch { }
        }
    }

    private async Task SubmitPresentToAvaloniaAsync(
        PrismaEngine engine,
        CompositionDrawingSurface surface,
        PresentSlot slot,
        ICompositionImportedGpuImage image,
        ICompositionImportedGpuSemaphore waitSem,
        ICompositionImportedGpuSemaphore signalSem)
    {
        try
        {
            await surface.UpdateWithSemaphoresAsync(image, waitSem, signalSem);
            LogPresent($"UpdateWithSemaphoresAsync slot={slot.Index} completed OK");
        }
        catch (Exception ex)
        {
            LogPresent($"UpdateWithSemaphoresAsync slot={slot.Index} failed: {ex.GetType().Name}: {ex.Message}");
            Dispatcher.UIThread.Post(() => FallbackToBitmap(ex.Message));
            return;
        }
        finally
        {
            void OnComplete()
            {
                slot.InFlight = false;
                if (!_disposed && _gpuActive && _presentPending)
                {
                    _presentPending = false;
                    FlushGpuPresent(engine);
                }
            }

            if (Dispatcher.UIThread.CheckAccess())
                OnComplete();
            else
                Dispatcher.UIThread.Post(OnComplete, DispatcherPriority.Render);
        }
    }

    public void UpdateViewport(double panX, double panY, double zoom, int docWidth, int docHeight,
                               double rotationRad = 0.0, bool flipH = false, bool flipV = false,
                               double viewportW = 0.0, double viewportH = 0.0)
    {
        _panX = panX;
        _panY = panY;
        _zoom = zoom;
        _rotationRad = rotationRad;
        _flipH = flipH;
        _flipV = flipV;
        _viewportW = viewportW;
        _viewportH = viewportH;
        _fallback.UpdateViewport(panX, panY, zoom, docWidth, docHeight, rotationRad, flipH, flipV, viewportW, viewportH);

        if (_gpuActive && _surfaceVisual is not null && docWidth > 0 && docHeight > 0 && zoom > 0)
        {
            _surfaceVisual.Offset = new Vector3D(panX, panY, 0);
            _surfaceVisual.Size = new Vector(docWidth * zoom, docHeight * zoom);
            var interp = zoom >= 4.0 ? BitmapInterpolationMode.None : BitmapInterpolationMode.HighQuality;
            _surfaceVisual.RenderOptions = new RenderOptions { BitmapInterpolationMode = interp };

            if (_hostControl is not null)
            {
                bool hasViewTransform = Math.Abs(rotationRad) > 1e-6 || flipH || flipV;
                if (!hasViewTransform || viewportW <= 0 || viewportH <= 0)
                {
                    _hostControl.RenderTransform = null;
                }
                else
                {
                    double cx = viewportW * 0.5;
                    double cy = viewportH * 0.5;
                    var m = Matrix.CreateTranslation(-cx, -cy)
                          * Matrix.CreateScale(flipH ? -1.0 : 1.0, flipV ? -1.0 : 1.0)
                          * Matrix.CreateRotation(rotationRad)
                          * Matrix.CreateTranslation(cx, cy);
                    _hostControl.RenderTransformOrigin = RelativePoint.TopLeft;
                    _hostControl.RenderTransform = new MatrixTransform(m);
                }
            }
        }
    }

    public void DrawVisibleRegions(
        DrawingContext context,
        PrismaEngine engine,
        double visibleDocX,
        double visibleDocY,
        double visibleDocW,
        double visibleDocH,
        double panX,
        double panY,
        double zoom)
    {
        if (_gpuActive) return;
        _fallback.DrawVisibleRegions(context, engine, visibleDocX, visibleDocY, visibleDocW, visibleDocH, panX, panY, zoom);
    }

    public void DrawOverview(DrawingContext context, PrismaEngine engine, Rect imgRect, double fit)
    {
        if (_gpuActive) return;
        _fallback.DrawOverview(context, engine, imgRect, fit);
    }

    private void BeginInitializeGpu()
    {
        if (_disposed || _hostControl is null || _engine is null) return;
        if (!CompositeSurface.IsGpuDirectPresentSupported) return;

        int gen = ++_initGeneration;
        _initInFlight = true;
        _ = InitializeGpuAsync(_hostControl, _engine, gen);
    }

    private async Task InitializeGpuAsync(Control hostControl, PrismaEngine engine, int generation)
    {
        var infos = new GpuPresentSurfaceInfo?[SlotCount];
        var imgs = new ICompositionImportedGpuImage?[SlotCount];
        var rSems = new ICompositionImportedGpuSemaphore?[SlotCount];
        var dSems = new ICompositionImportedGpuSemaphore?[SlotCount];
        CompositionDrawingSurface? drawingSurface = null;

        try
        {
            CompositionVisual? hostVisual = null;
            for (int attempt = 0; attempt < 10; attempt++)
            {
                hostVisual = ElementComposition.GetElementVisual(hostControl);
                if (hostVisual is not null) break;
                await Task.Delay(20);
                if (_disposed || generation != _initGeneration) return;
            }
            if (hostVisual is null) { LogPresent("hostVisual is null after waiting"); return; }

            var compositor = hostVisual.Compositor;
            var interop = await compositor.TryGetCompositionGpuInterop();
            if (interop is null || interop.IsLost)
            {
                LogPresent($"TryGetCompositionGpuInterop returned null/lost (interop={interop != null})");
                return;
            }

            LogPresent($"Interop ready: imgTypes=[{string.Join(",", interop.SupportedImageHandleTypes)}] semTypes=[{string.Join(",", interop.SupportedSemaphoreTypes)}]");

            string? expectedImgType = null;
            string? expectedSemType = null;
            if (OperatingSystem.IsWindows())
            {
                expectedImgType = KnownPlatformGraphicsExternalImageHandleTypes.VulkanOpaqueNtHandle;
                expectedSemType = KnownPlatformGraphicsExternalSemaphoreHandleTypes.VulkanOpaqueNtHandle;
            }
            else if (OperatingSystem.IsLinux())
            {
                expectedImgType = KnownPlatformGraphicsExternalImageHandleTypes.VulkanOpaquePosixFileDescriptor;
                expectedSemType = KnownPlatformGraphicsExternalSemaphoreHandleTypes.VulkanOpaquePosixFileDescriptor;
            }

            if (expectedImgType is null || expectedSemType is null) return;
            if (!interop.SupportedImageHandleTypes.Contains(expectedImgType) ||
                !interop.SupportedSemaphoreTypes.Contains(expectedSemType))
            {
                LogPresent($"Missing required handle type ({expectedImgType}/{expectedSemType})");
                return;
            }

            await ReleaseGpuResourcesAsync(releaseNative: false);
            if (_disposed || generation != _initGeneration) return;

            var importTasks = new List<Task>(SlotCount * 3);
            for (int s = 0; s < SlotCount; s++)
            {
                if (!engine.Surface.TryAcquireGpuPresentSurface(out var info, slotIndex: s) || info is null)
                {
                    LogPresent($"TryAcquireGpuPresentSurface(slot={s}) returned false");
                    for (int j = 0; j < s; j++)
                    {
                        if (infos[j] is not null) CloseExportedHandles(infos[j]!);
                        await DisposeImportedAsync(imgs[j], rSems[j], dSems[j]);
                    }
                    return;
                }
                infos[s] = info;

                if (interop.DeviceUuid is { Length: 16 } avUuid &&
                    !avUuid.AsSpan().SequenceEqual(info.DeviceUuid))
                {
                    LogPresent("Device UUID mismatch between Avalonia and Vulkan Compute; using bitmap fallback.");
                    for (int j = 0; j <= s; j++)
                    {
                        if (infos[j] is not null) CloseExportedHandles(infos[j]!);
                        await DisposeImportedAsync(imgs[j], rSems[j], dSems[j]);
                    }
                    return;
                }

                var imgProps = new PlatformGraphicsExternalImageProperties
                {
                    Width = info.Width,
                    Height = info.Height,
                    Format = PlatformGraphicsExternalImageFormat.R8G8B8A8UNorm,
                    MemorySize = info.MemorySize,
                    MemoryOffset = 0,
                    TopLeftOrigin = true,
                    VulkanProperties = new PlatformGraphicsExternalImageVulkanProperties
                    {
                        Layout = info.VkImageLayout,
                        IsDedicatedAllocation = info.IsDedicatedAllocation
                    }
                };

                imgs[s] = interop.ImportImage(new PlatformHandle(info.ImageHandle, expectedImgType), imgProps);
                rSems[s] = interop.ImportSemaphore(new PlatformHandle(info.RenderCompleteSemaphore, expectedSemType));
                dSems[s] = interop.ImportSemaphore(new PlatformHandle(info.PresentDoneSemaphore, expectedSemType));
                importTasks.Add(imgs[s]!.ImportCompleted);
                importTasks.Add(rSems[s]!.ImportCompleted);
                importTasks.Add(dSems[s]!.ImportCompleted);
            }

            await Task.WhenAll(importTasks);

            for (int s = 0; s < SlotCount; s++)
            {
                if (infos[s] is not null)
                {
                    CloseExportedHandles(infos[s]!);
                    infos[s] = null;
                }
            }

            if (_disposed || generation != _initGeneration)
            {
                for (int s = 0; s < SlotCount; s++)
                    await DisposeImportedAsync(imgs[s], rSems[s], dSems[s]);
                return;
            }

            drawingSurface = compositor.CreateDrawingSurface();
            var surfaceVisual = compositor.CreateSurfaceVisual();
            surfaceVisual.Surface = drawingSurface;
            ElementComposition.SetElementChildVisual(hostControl, surfaceVisual);

            _compositor = compositor;
            _interop = interop;
            _gpuEngine = engine;
            for (int s = 0; s < SlotCount; s++)
            {
                _slots[s].Image = imgs[s];
                _slots[s].RenderCompleteSem = rSems[s];
                _slots[s].PresentDoneSem = dSems[s];
                _slots[s].InFlight = false;
                _slots[s].HasPresentedOnce = false;
                _slots[s].InFlightTask = null;
            }
            _nextSlot = 0;
            _drawingSurface = drawingSurface;
            _surfaceVisual = surfaceVisual;
            _surfaceWidth = engine.Width;
            _surfaceHeight = engine.Height;
            _presentPending = false;
            _gpuActive = true;

            LogPresent($"ACTIVE! Vulkan 1.1 Zero-Copy 2-slot ping-pong GPU presentation ({_surfaceWidth}x{_surfaceHeight})");
            UpdateViewport(_panX, _panY, _zoom, _surfaceWidth, _surfaceHeight, _rotationRad, _flipH, _flipV, _viewportW, _viewportH);
            ModeChanged?.Invoke();
            FlushGpuPresent(engine);
        }
        catch (Exception ex)
        {
            LogPresent($"Initialization fell back to WriteableBitmap: {ex.GetType().Name}: {ex.Message}");
            for (int s = 0; s < SlotCount; s++)
            {
                if (infos[s] is not null) CloseExportedHandles(infos[s]!);
                await DisposeImportedAsync(imgs[s], rSems[s], dSems[s]);
            }
            drawingSurface?.Dispose();
            FallbackToBitmap(ex.Message);
        }
        finally
        {
            if (generation == _initGeneration)
                _initInFlight = false;
        }
    }

    private static void CloseExportedHandles(GpuPresentSurfaceInfo info)
    {
        CloseOsHandle(info.HandleKind, info.ImageHandle);
        CloseOsHandle(info.HandleKind, info.RenderCompleteSemaphore);
        CloseOsHandle(info.HandleKind, info.PresentDoneSemaphore);
    }

    private static async Task DisposeImportedAsync(
        ICompositionImportedGpuImage? img,
        ICompositionImportedGpuSemaphore? s1,
        ICompositionImportedGpuSemaphore? s2)
    {
        try
        {
            if (img is not null) await img.DisposeAsync();
            if (s1 is not null) await s1.DisposeAsync();
            if (s2 is not null) await s2.DisposeAsync();
        }
        catch
        {
            // Ignore cleanup errors on lost graphics device.
        }
    }

    private void FallbackToBitmap(string reason)
    {
        Debug.WriteLine($"[Prisma GPU Present] Falling back to WriteableBitmap ({reason}).");
        bool wasActive = _gpuActive;
        _gpuActive = false;
        _presentPending = false;
        foreach (var s in _slots)
        {
            s.InFlight = false;
            s.HasPresentedOnce = false;
        }

        if (_hostControl is not null)
        {
            ElementComposition.SetElementChildVisual(_hostControl, null);
        }

        _ = ReleaseGpuResourcesAsync(releaseNative: true);
        if (wasActive)
        {
            if (_engine is not null) _fallback.RefreshFull(_engine);
            ModeChanged?.Invoke();
        }
    }

    private async Task ReleaseGpuResourcesAsync(bool releaseNative)
    {
        for (int s = 0; s < SlotCount; s++)
        {
            var pending = _slots[s].InFlightTask;
            _slots[s].InFlightTask = null;
            _slots[s].InFlight = false;
            _slots[s].HasPresentedOnce = false;
            if (pending is not null && !pending.IsCompleted)
            {
                try { await Task.WhenAny(pending, Task.Delay(500)); }
                catch { }
            }
        }

        var visual = _surfaceVisual;
        var surf = _drawingSurface;
        var imgs = new ICompositionImportedGpuImage?[SlotCount];
        var rSems = new ICompositionImportedGpuSemaphore?[SlotCount];
        var dSems = new ICompositionImportedGpuSemaphore?[SlotCount];

        for (int s = 0; s < SlotCount; s++)
        {
            imgs[s] = _slots[s].Image;
            rSems[s] = _slots[s].RenderCompleteSem;
            dSems[s] = _slots[s].PresentDoneSem;
            _slots[s].Image = null;
            _slots[s].RenderCompleteSem = null;
            _slots[s].PresentDoneSem = null;
        }

        _drawingSurface = null;
        _surfaceVisual = null;

        if (visual is not null)
            visual.Surface = null;

        surf?.Dispose();
        for (int s = 0; s < SlotCount; s++)
            await DisposeImportedAsync(imgs[s], rSems[s], dSems[s]);

        LogPresent($"ReleaseGpuResourcesAsync imported disposed (releaseNative={releaseNative})");
        var prevEngine = _gpuEngine;
        _gpuEngine = null;
        if (releaseNative && prevEngine is { IsDisposed: false })
        {
            try
            {
                prevEngine.Surface.ReleaseGpuPresentSurface();
                LogPresent("ReleaseGpuPresentSurface OK");
            }
            catch (ObjectDisposedException)
            {
                // Engine already torn down during application shutdown.
            }
        }
    }

    /// <summary>
    /// Synchronously detaches visuals and awaits Avalonia's Vulkan render thread to release
    /// imported external images/semaphores before the window and native engine tear down.
    /// </summary>
    public Task ShutdownGpuAsync()
    {
        if (_shutdownTask is not null)
            return _shutdownTask;

        _disposed = true;
        _gpuActive = false;
        _presentPending = false;
        _initGeneration++;

        if (_surfaceVisual is not null)
            _surfaceVisual.Surface = null;
        if (_hostControl is not null)
            ElementComposition.SetElementChildVisual(_hostControl, null);

        _shutdownTask = ReleaseGpuResourcesAsync(releaseNative: true);
        return _shutdownTask;
    }

    public void Dispose()
    {
        if (_shutdownTask is null)
        {
            _ = ShutdownGpuAsync();
        }
        _fallback.Dispose();
    }
}
