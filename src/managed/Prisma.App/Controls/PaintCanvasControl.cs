using System.Diagnostics;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Threading;
using Prisma.App.Input;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Interop;
using Prisma.Presentation.ViewModels;
using EngineRect = Prisma.Engine.Models.PixelRect;

namespace Prisma.App.Controls;

/// <summary>
/// Interactive painting canvas host.
/// Primary path: decoupled native OS child window (NativeCanvasHost) running Prisma's C++
/// ICanvasViewport swapchain (Vulkan 1.1 MAILBOX/FIFO, 2 frames-in-flight, 0 Avalonia/Skia overhead).
/// Fallback path: Avalonia ICanvasPresenter (VulkanGpuCanvasPresenter / sparse WriteableBitmap).
/// </summary>
public sealed class PaintCanvasControl : Panel
{
    private static readonly IBrush CanvasBackdrop = new SolidColorBrush(Color.Parse("#121212"));
    private static readonly IBrush CheckerLight = new SolidColorBrush(Color.Parse("#CFCFCF"));
    private static readonly IBrush CheckerDark = new SolidColorBrush(Color.Parse("#ADADAD"));
    private static readonly Pen CanvasBorder = new(new SolidColorBrush(Color.Parse("#2E2E2E")), 1.0);
    private static readonly Pen CursorOuter = new(new SolidColorBrush(Color.Parse("#BB000000")), 2.0);
    private static readonly Pen CursorInner = new(new SolidColorBrush(Color.Parse("#EEFFFFFF")), 1.0);
    private static readonly IBrush ZoomLensFill = new SolidColorBrush(Color.Parse("#2EFFFFFF"));
    private static readonly Pen ZoomOuterPen = new(new SolidColorBrush(Color.Parse("#DD000000")), 3.2, lineCap: PenLineCap.Round);
    private static readonly Pen ZoomInnerPen = new(new SolidColorBrush(Color.Parse("#F5FFFFFF")), 1.6, lineCap: PenLineCap.Round);
    private static readonly Pen ZoomGlyphOuterPen = new(new SolidColorBrush(Color.Parse("#CC000000")), 2.6, lineCap: PenLineCap.Round);
    private static readonly Pen ZoomGlyphInnerPen = new(new SolidColorBrush(Color.Parse("#F5FFFFFF")), 1.3, lineCap: PenLineCap.Round);

    private sealed class CanvasBackdropControl : Control
    {
        private readonly PaintCanvasControl _owner;
        public CanvasBackdropControl(PaintCanvasControl owner) { _owner = owner; IsHitTestVisible = false; }
        public override void Render(DrawingContext context) => _owner.RenderBackdrop(context);
    }

    private sealed class CanvasOverlayControl : Control
    {
        private readonly PaintCanvasControl _owner;
        public CanvasOverlayControl(PaintCanvasControl owner) { _owner = owner; IsHitTestVisible = false; }
        public override void Render(DrawingContext context) => _owner.RenderOverlay(context);
    }

    private static readonly Cursor HandCursor = new(StandardCursorType.Hand);
    private static readonly Cursor CrossCursor = new(StandardCursorType.Cross);
    private static readonly Cursor NoneCursor = new(StandardCursorType.None);

    private readonly bool _useNativeViewport;
    private readonly NativeCanvasHost? _nativeHost;
    private readonly CanvasBitmapPresenter _overviewPresenter = new();
    private readonly VulkanGpuCanvasPresenter? _avaloniaPresenter;
    private readonly CanvasBackdropControl? _backdrop;
    private readonly Border? _gpuSurfaceHost;
    private readonly CanvasOverlayControl? _overlay;
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private readonly DispatcherTimer _releaseWatchdog;

    public ICanvasPresenter Presenter => _useNativeViewport ? _overviewPresenter : _avaloniaPresenter!;
    public bool IsNativeViewportActive => _useNativeViewport && _nativeHost is { IsViewportActive: true };

    private WorkspaceViewModel? _vm;
    private WinTabBridge? _winTab;
    private readonly DispatcherTimer _marchingAntsTimer;
    private bool _hasFittedOnce;
    private bool _attached;
    private bool _panning;
    private bool _scrubZooming;
    private bool _mouseLeftHeld;
    private bool _spaceHeld;
    private bool _ctrlHeld;
    private bool _shiftHeld;
    private bool _rotateKeyHeld;
    private bool _viewRotating;
    private double _viewRotateStartAngle;
    private double _viewRotateBaseDeg;
    private bool _brushResizing;
    private bool _winTabBrushResizing;
    private Point _brushResizeAnchor;
    private double _brushResizeStartSize;
    private bool _winTabStrokeActive;
    private bool _winTabStraightLineConsumed;
    private bool _winTabPanning;
    private bool _winTabZooming;
    private bool _flushScheduled;
    private Point _lastPanPoint;
    private Point _zoomAnchorPoint;
    private double _lastZoomY;
    private int _zoomDirection; // +1 = zoom in (up), -1 = zoom out (down), 0 = neutral
    private Point? _cursorScreenPos;
    private long _lastOverviewSyncTicks;
    private static readonly long OverviewThrottleTicks = Stopwatch.Frequency / 10; // ~10 Hz lazy navigator refresh

    // Free Transform interactive drag state
    private int _transformDragHandle = -1; // -1=none, 0..3=corners, 4..7=edges, 8=pivot, 9=move, 10=rotate
    private double _tfStartDocX;
    private double _tfStartDocY;
    private readonly float[] _tfStartQuad = new float[8];
    private float _tfStartPivotX;
    private float _tfStartPivotY;

    public event Action<IReadOnlyList<string>>? NativeFilesDropped;

    public PaintCanvasControl()
    {
        ClipToBounds = true;
        Focusable = true;
        Background = Brushes.Transparent;

        // Native OS child viewport for zero-latency direct swapchain presentation (Vulkan/D3D11/OpenGL3),
        // falling back to integrated Avalonia presenter on platforms without native viewport support.
        _useNativeViewport = OperatingSystem.IsWindows() &&
                             NativeViewport.IsBackendSupported(ViewportBackendKind.Auto);

        if (_useNativeViewport)
        {
            _nativeHost = new NativeCanvasHost();
            _nativeHost.ViewportReady += OnNativeViewportReady;
            _nativeHost.RenderRequested += PresentNativeImmediate;
            _nativeHost.NativeMouseDown += OnNativeMouseDown;
            _nativeHost.NativeMouseMove += OnNativeMouseMove;
            _nativeHost.NativeMouseUp += OnNativeMouseUp;
            _nativeHost.NativeMouseWheel += OnNativeMouseWheel;
            _nativeHost.NativeMouseLeave += OnNativeMouseLeave;
            _nativeHost.NativeCaptureLost += OnNativeCaptureLost;
            _nativeHost.NativeFilesDropped += files => NativeFilesDropped?.Invoke(files);
            _nativeHost.QueryHideSystemCursor += ShouldHideNativeSystemCursor;
            _nativeHost.QueryHandCursor += () => _spaceHeld || _panning || _winTabPanning || _vm?.ActiveTool == ToolKind.Hand;
            _nativeHost.QueryCrossCursor += () => _vm is { IsSelectionTool: true };
            Children.Add(_nativeHost);
        }
        else
        {
            _avaloniaPresenter = new VulkanGpuCanvasPresenter();
            _backdrop = new CanvasBackdropControl(this);
            _gpuSurfaceHost = new Border { IsHitTestVisible = false, ClipToBounds = true, Background = Brushes.Transparent };
            _overlay = new CanvasOverlayControl(this);
            Children.Add(_backdrop);
            Children.Add(_gpuSurfaceHost);
            Children.Add(_overlay);
            _avaloniaPresenter.ModeChanged += OnPresenterModeChanged;
        }

        _releaseWatchdog = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(45) };
        _releaseWatchdog.Tick += (_, _) =>
        {
            _releaseWatchdog.Stop();
            if (_vm is { IsStrokeInFlight: true } && !_winTabStrokeActive)
            {
                _vm.FinishCanvasAction();
                PresentOrInvalidate(refreshOverview: true);
            }
        };

        // Lightweight 30Hz animation pulse ONLY while a selection mask is active on screen.
        _marchingAntsTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(33) };
        _marchingAntsTimer.Tick += (_, _) =>
        {
            if (_vm is null || !_vm.Engine.Selection.HasActiveSelection)
            {
                _marchingAntsTimer.Stop();
                return;
            }
            if (_useNativeViewport) PresentNativeImmediate();
            else _overlay?.InvalidateVisual();
        };
    }

    [System.Runtime.InteropServices.DllImport("user32.dll")]
    private static extern short GetKeyState(int nVirtKey);

    private SelectionOp ReadSelectionModifierOp()
    {
        if (OperatingSystem.IsWindows())
        {
            bool shift = (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0;
            bool alt = (GetKeyState(0x12 /* VK_MENU */) & 0x8000) != 0;
            if (shift && alt) return SelectionOp.Intersect;
            if (shift) return SelectionOp.Add;
            if (alt) return SelectionOp.Subtract;
        }
        return _vm?.DefaultSelectionOp ?? SelectionOp.Replace;
    }

    private void SyncMarchingAntsTimer()
    {
        if (_attached && _vm is not null && _vm.Engine.Selection.HasActiveSelection)
        {
            if (!_marchingAntsTimer.IsEnabled) _marchingAntsTimer.Start();
        }
        else if (_marchingAntsTimer.IsEnabled)
        {
            _marchingAntsTimer.Stop();
        }
    }

    public Task ShutdownGpuAsync()
    {
        _nativeHost?.ShutdownViewport();
        return _avaloniaPresenter is not null ? _avaloniaPresenter.ShutdownGpuAsync() : Task.CompletedTask;
    }

    public void SetViewportBackend(ViewportBackendKind backend)
    {
        _nativeHost?.SwitchBackend(backend);
    }

    private void OnNativeViewportReady()
    {
        if (_vm is null || _nativeHost is null) return;
        _vm.DirectGpuPresentActive = true;
        string shortBadge = _nativeHost.ActiveBackendKind switch
        {
            ViewportBackendKind.D3D11 => "D3D11",
            ViewportBackendKind.OpenGL3 => "OpenGL3",
            _ => "VkSwapchain"
        };
        _vm.Status.UpdatePresenter(true, _nativeHost.BackendName, shortBadge);
        PresentNativeImmediate();
    }

    private bool ShouldHideNativeSystemCursor()
    {
        if (IsZoomModifierActive || _scrubZooming || _winTabZooming)
            return true;
        if (_spaceHeld || _panning || _winTabPanning)
            return false;
        if (_vm is { IsTransformActive: true })
            return false;
        return _vm is { IsStrokeTool: true } || _vm is { IsLiquifyTool: true } || _vm is { IsMagicFillTool: true };
    }

    private void OnPresenterModeChanged()
    {
        if (_vm is not null && _avaloniaPresenter is not null)
        {
            _vm.DirectGpuPresentActive = _avaloniaPresenter.IsGpuDirect;
            _vm.Status.UpdatePresenter(_avaloniaPresenter.IsGpuDirect, _avaloniaPresenter.PresenterLabel);
            SyncViewportToPresenter();
        }
        InvalidateCanvasVisuals();
    }

    private void InvalidateCanvasVisuals()
    {
        if (_useNativeViewport)
        {
            PresentNativeImmediate();
            return;
        }
        _backdrop?.InvalidateVisual();
        _overlay?.InvalidateVisual();
    }

    private void PresentOrInvalidate(bool refreshOverview = false)
    {
        if (_useNativeViewport)
        {
            PresentNativeImmediate();
            if (refreshOverview)
                RefreshNavigatorOverview(force: true);
        }
        else
        {
            InvalidateCanvasVisuals();
        }
    }

    private void RefreshNavigatorOverview(bool force)
    {
        if (!_useNativeViewport || _vm is null) return;
        long now = Stopwatch.GetTimestamp();
        if (!force && now - _lastOverviewSyncTicks < OverviewThrottleTicks)
            return;
        _lastOverviewSyncTicks = now;

        _overviewPresenter.RefreshFull(_vm.Engine);
    }

    private double GetRenderScale()
    {
        var tl = TopLevel.GetTopLevel(this);
        return tl is { RenderScaling: > 0 } ? tl.RenderScaling : 1.0;
    }

    private void PresentNativeImmediate()
    {
        if (!_useNativeViewport || _nativeHost is not { IsViewportActive: true } || _vm is null)
            return;

        double scale = GetRenderScale();
        var vp = _vm.Viewport;
        var cam = new NativeViewportCamera
        {
            PanX = (float)(vp.PanX * scale),
            PanY = (float)(vp.PanY * scale),
            Zoom = (float)(vp.Zoom * scale),
            RotationRad = (float)vp.RotationRadians,
            Dpr = (float)scale,
            FlipFlags = vp.FlipFlags
        };

        NativeViewportCursor cur = default;
        if (_brushResizing || _winTabBrushResizing)
        {
            double diameter = GetActiveResizableToolSize();
            cur.X = (float)(_brushResizeAnchor.X * scale);
            cur.Y = (float)(_brushResizeAnchor.Y * scale);
            cur.Kind = (int)ViewportCursorKind.BrushRing;
            cur.RadiusPx = (float)Math.Max(2.0 * scale, diameter * 0.5 * vp.Zoom * scale);
        }
        else if (_cursorScreenPos is { } pos)
        {
            cur.X = (float)(pos.X * scale);
            cur.Y = (float)(pos.Y * scale);
            if (IsZoomModifierActive || _scrubZooming || _winTabZooming)
            {
                cur.Kind = (int)(_zoomDirection < 0 ? ViewportCursorKind.ZoomOut : ViewportCursorKind.ZoomIn);
            }
            else if (!_spaceHeld && !_panning && !_winTabPanning && !_vm.IsTransformActive && (_vm.IsStrokeTool || _vm.IsLiquifyTool || _vm.IsMagicFillTool))
            {
                double diameter = _vm.IsLiquifyTool ? _vm.LiquifySize
                    : _vm.IsMagicFillTool ? _vm.MagicFillSize
                    : _vm.Brush.Size;
                cur.Kind = (int)ViewportCursorKind.BrushRing;
                cur.RadiusPx = (float)Math.Max(2.0 * scale, diameter * 0.5 * vp.Zoom * scale);

                if (IsShiftStraightLineActive() && _vm.LastStrokeEndDoc is { } start)
                {
                    var (sx0, sy0) = vp.DocumentToScreen(start.X, start.Y);
                    cur.LineGuideX0 = (float)(sx0 * scale);
                    cur.LineGuideY0 = (float)(sy0 * scale);
                    cur.LineGuideX1 = cur.X;
                    cur.LineGuideY1 = cur.Y;
                }
            }
            else if (_vm.IsGradientDragging)
            {
                var (sx0, sy0) = vp.DocumentToScreen(_vm.GradientStartDoc.X, _vm.GradientStartDoc.Y);
                var (sx1, sy1) = vp.DocumentToScreen(_vm.GradientEndDoc.X, _vm.GradientEndDoc.Y);
                cur.Kind = (int)ViewportCursorKind.None;
                cur.LineGuideX0 = (float)(sx0 * scale);
                cur.LineGuideY0 = (float)(sy0 * scale);
                cur.LineGuideX1 = (float)(sx1 * scale);
                cur.LineGuideY1 = (float)(sy1 * scale);
            }
        }

        _nativeHost.Present(cam, cur);
    }

    private void SyncViewportToPresenter()
    {
        if (_vm is null) return;
        var vp = _vm.Viewport;
        if (_useNativeViewport)
        {
            PresentNativeImmediate();
            return;
        }
        _avaloniaPresenter?.UpdateViewport(
            vp.PanX, vp.PanY, vp.Zoom,
            _vm.Engine.Width, _vm.Engine.Height,
            vp.RotationRadians, vp.FlipHorizontal, vp.FlipVertical,
            Bounds.Width, Bounds.Height);
    }

    public void AttachWinTab(WinTabBridge winTab)
    {
        if (_winTab is not null)
        {
            _winTab.StateChanged -= OnWinTabStateChanged;
            _winTab.PacketsReceived -= OnWinTabPacketBatch;
            _winTab.ProximityChanged -= OnWinTabProximityChanged;
        }
        _winTab = winTab;
        _winTab.StateChanged += OnWinTabStateChanged;
        _winTab.PacketsReceived += OnWinTabPacketBatch;
        _winTab.ProximityChanged += OnWinTabProximityChanged;
    }

    private bool IsZoomModifierActive => _spaceHeld && _ctrlHeld;

    private bool IsBrushResizeModifierActive()
    {
        if (_vm is null || _spaceHeld || _rotateKeyHeld || _vm.IsTransformActive) return false;
        if (!(_vm.IsStrokeTool || _vm.IsLiquifyTool || _vm.IsMagicFillTool)) return false;
        if (OperatingSystem.IsWindows())
        {
            bool ctrl = _ctrlHeld || (GetKeyState(0x11 /* VK_CONTROL */) & 0x8000) != 0;
            bool alt = (GetKeyState(0x12 /* VK_MENU */) & 0x8000) != 0;
            return ctrl && alt;
        }
        return false;
    }

    private double GetActiveResizableToolSize()
    {
        if (_vm is null) return 12.0;
        if (_vm.IsLiquifyTool) return _vm.LiquifySize;
        if (_vm.IsMagicFillTool) return _vm.MagicFillSize;
        return _vm.Brush.Size;
    }

    private void ApplyInteractiveBrushResize(double currentScreenX)
    {
        if (_vm is null) return;
        double dxScreen = currentScreenX - _brushResizeAnchor.X;
        double zoom = Math.Max(0.05, _vm.Viewport.Zoom);
        // 2x factor maps horizontal drag distance directly to diameter change (radius follows cursor 1:1).
        double next = _brushResizeStartSize + (dxScreen * 2.0) / zoom;
        if (_vm.IsLiquifyTool)
            _vm.LiquifySize = Math.Clamp(Math.Round(next), 10.0, 600.0);
        else if (_vm.IsMagicFillTool)
            _vm.MagicFillSize = Math.Clamp(Math.Round(next), 4.0, 300.0);
        else
            _vm.Brush.Size = Math.Clamp(Math.Round(next, 1), 1.0, 400.0);
    }

    private bool IsShiftStraightLineActive()
    {
        if (_vm is null || !_vm.IsStrokeTool || _vm.IsTransformActive || _vm.IsStrokeInFlight) return false;
        if (_spaceHeld || _panning || _winTabPanning || _rotateKeyHeld || _viewRotating) return false;
        bool shift = _shiftHeld || (OperatingSystem.IsWindows() && (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0);
        return shift && _vm.LastStrokeEndDoc is not null;
    }

    public void SetShiftHeld(bool held)
    {
        if (_shiftHeld == held) return;
        _shiftHeld = held;
        if (_useNativeViewport) PresentNativeImmediate();
        else _overlay?.InvalidateVisual();
    }

    public void SetNavigationModifiers(bool spaceHeld, bool ctrlHeld, bool rotateKeyHeld = false)
    {
        if (_spaceHeld == spaceHeld && _ctrlHeld == ctrlHeld && _rotateKeyHeld == rotateKeyHeld) return;
        _spaceHeld = spaceHeld;
        _ctrlHeld = ctrlHeld;
        _rotateKeyHeld = rotateKeyHeld;
        if (!rotateKeyHeld) _viewRotating = false;
        if (!IsZoomModifierActive && !_scrubZooming && !_winTabZooming)
            _zoomDirection = 0;
        UpdateNavigationCursor();
        if (_useNativeViewport)
            PresentNativeImmediate();
        else
            _overlay?.InvalidateVisual();
    }

    public void SetSpacePan(bool held) => SetNavigationModifiers(held, _ctrlHeld);

    private void UpdateNavigationCursor()
    {
        if (IsZoomModifierActive || _scrubZooming || _winTabZooming)
            Cursor = NoneCursor;
        else if (_spaceHeld || _panning || _winTabPanning || _vm?.ActiveTool == ToolKind.Hand)
            Cursor = HandCursor;
        else if (_vm is { IsTransformActive: true })
            Cursor = Cursor.Default;
        else if (_vm is { IsSelectionTool: true })
            Cursor = CrossCursor;
        else if (_vm is { IsStrokeTool: true } || _vm is { IsLiquifyTool: true } || _vm is { IsMagicFillTool: true })
            Cursor = NoneCursor;
        else
            Cursor = Cursor.Default;

        _nativeHost?.RefreshCursorNow();
    }

    protected override void OnDataContextChanged(EventArgs e)
    {
        base.OnDataContextChanged(e);
        if (_vm is not null)
        {
            _vm.DirtyRectsAvailable -= OnDirtyRects;
            _vm.GpuPresentRequested -= OnGpuPresentRequested;
            _vm.FullRefreshRequested -= OnFullRefresh;
            _vm.ViewportFitRequested -= OnFitRequested;
            _vm.ViewportChanged -= OnViewportChanged;
            _vm.ActiveEngineChanged -= OnActiveEngineChanged;
            _vm.PropertyChanged -= OnVmPropertyChanged;
        }

        _vm = DataContext as WorkspaceViewModel;
        if (_vm is not null)
        {
            _vm.DirtyRectsAvailable += OnDirtyRects;
            _vm.GpuPresentRequested += OnGpuPresentRequested;
            _vm.FullRefreshRequested += OnFullRefresh;
            _vm.ViewportFitRequested += OnFitRequested;
            _vm.ViewportChanged += OnViewportChanged;
            _vm.ActiveEngineChanged += OnActiveEngineChanged;
            _vm.PropertyChanged += OnVmPropertyChanged;

            if (_useNativeViewport)
            {
                _vm.DirectGpuPresentActive = true;
                _nativeHost?.BindEngine(_vm.Engine);
                _overviewPresenter.RefreshFull(_vm.Engine);
                if (_nativeHost is { IsViewportActive: true })
                    _vm.Status.UpdatePresenter(true, _nativeHost.BackendName, "VkSwapchain");
            }
            else if (_avaloniaPresenter is not null)
            {
                _vm.DirectGpuPresentActive = _avaloniaPresenter.IsGpuDirect;
                _avaloniaPresenter.RefreshFull(_vm.Engine);
                if (_attached && _gpuSurfaceHost is not null)
                    _avaloniaPresenter.AttachHost(_gpuSurfaceHost, _vm.Engine);
            }

            _hasFittedOnce = false;
            SyncViewportToPresenter();
            InvalidateCanvasVisuals();
        }
    }

    protected override void OnAttachedToVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnAttachedToVisualTree(e);
        _attached = true;
        if (_vm is not null)
        {
            if (_useNativeViewport)
            {
                _nativeHost?.BindEngine(_vm.Engine);
                PresentNativeImmediate();
            }
            else if (_avaloniaPresenter is not null && !_avaloniaPresenter.IsGpuDirect && _gpuSurfaceHost is not null)
            {
                _avaloniaPresenter.AttachHost(_gpuSurfaceHost, _vm.Engine);
            }
            SyncViewportToPresenter();
            InvalidateCanvasVisuals();
        }
    }

    protected override void OnDetachedFromVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnDetachedFromVisualTree(e);
        _attached = false;
    }

    protected override void OnSizeChanged(SizeChangedEventArgs e)
    {
        base.OnSizeChanged(e);
        if (_vm is null) return;
        _vm.Viewport.SetViewportSize(e.NewSize.Width, e.NewSize.Height);
        if (!_hasFittedOnce && e.NewSize.Width > 1 && e.NewSize.Height > 1)
        {
            _hasFittedOnce = true;
            FitToViewport();
        }
        else
        {
            _vm.NotifyViewportChanged();
        }
    }

    public void FitToViewport()
    {
        if (_vm is null || Bounds.Width < 2 || Bounds.Height < 2) return;
        _vm.Viewport.FitToViewport(Bounds.Width, Bounds.Height, _vm.Engine.Width, _vm.Engine.Height, margin: 36.0);
        _vm.NotifyViewportChanged();
    }

    // ---- Native Win32 HWND direct mouse path (zero Avalonia Dispatcher latency!) ----

    private void OnNativeMouseDown(double dipX, double dipY, bool isLeft, bool isMiddle)
    {
        if (_vm is null || WinTabOwnsInput()) return;

        Focus();
        var pos = new Point(dipX, dipY);
        _cursorScreenPos = pos;

        if (_spaceHeld && _ctrlHeld && isLeft)
        {
            _scrubZooming = true;
            _zoomAnchorPoint = pos;
            _lastZoomY = pos.Y;
            _zoomDirection = 0;
            PresentNativeImmediate();
            return;
        }

        bool isPan = isMiddle ||
                     (_spaceHeld && isLeft) ||
                     (_vm.ActiveTool == ToolKind.Hand && isLeft);
        if (_rotateKeyHeld && isLeft)
        {
            _viewRotating = true;
            double cx = Bounds.Width * 0.5, cy = Bounds.Height * 0.5;
            _viewRotateStartAngle = Math.Atan2(pos.Y - cy, pos.X - cx);
            _viewRotateBaseDeg = _vm.Viewport.RotationDegrees;
            PresentNativeImmediate();
            return;
        }
        if (isPan)
        {
            _panning = true;
            _lastPanPoint = pos;
            PresentNativeImmediate();
            return;
        }

        if (isLeft && IsBrushResizeModifierActive())
        {
            _brushResizing = true;
            _brushResizeAnchor = pos;
            _brushResizeStartSize = GetActiveResizableToolSize();
            PresentNativeImmediate();
            return;
        }

        if (!isLeft) return;

        _mouseLeftHeld = true;
        var (docX, docY) = _vm.Viewport.ScreenToDocument(pos.X, pos.Y);
        if (_vm.IsTransformActive)
        {
            BeginTransformDrag(pos.X, pos.Y, docX, docY);
            PresentNativeImmediate();
            return;
        }
        if (_vm.IsSelectionTool)
        {
            if (_vm.IsSelectWandTool)
            {
                _vm.SelectMagicWandAt(docX, docY, ReadSelectionModifierOp());
                SyncMarchingAntsTimer();
                PresentNativeImmediate();
                return;
            }
            _vm.BeginSelectionDrag(docX, docY, ReadSelectionModifierOp());
            SyncMarchingAntsTimer();
            PresentNativeImmediate();
            return;
        }
        if (_vm.IsGradientTool)
        {
            _vm.BeginGradientDrag(docX, docY);
            PresentNativeImmediate();
            return;
        }
        if (IsShiftStraightLineActive())
        {
            _vm.StrokeStraightLineTo(docX, docY, 1.0f, (float)_clock.Elapsed.TotalMilliseconds, stylusEraser: false);
            PresentOrInvalidate(refreshOverview: true);
            return;
        }
        _vm.BeginCanvasAction(docX, docY, 1.0f, (float)_clock.Elapsed.TotalMilliseconds, stylusEraser: false);
        PresentNativeImmediate();
    }

    private void OnNativeMouseMove(double dipX, double dipY, bool isLeftPressed)
    {
        if (_vm is null || WinTabOwnsInput()) return;

        var pos = new Point(dipX, dipY);
        _cursorScreenPos = pos;

        if (_scrubZooming)
        {
            ApplyScrubZoom(pos.Y);
            return;
        }

        if (_brushResizing)
        {
            ApplyInteractiveBrushResize(pos.X);
            PresentNativeImmediate();
            return;
        }

        if (_viewRotating)
        {
            double cx = Bounds.Width * 0.5, cy = Bounds.Height * 0.5;
            double curAngle = Math.Atan2(pos.Y - cy, pos.X - cx);
            double deltaDeg = (curAngle - _viewRotateStartAngle) * (180.0 / Math.PI);
            double nextDeg = _viewRotateBaseDeg + deltaDeg;
            if (OperatingSystem.IsWindows() && (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0)
                nextDeg = Math.Round(nextDeg / 15.0) * 15.0;
            _vm.Viewport.SetRotation(nextDeg);
            _vm.NotifyViewportChanged();
            PresentNativeImmediate();
            return;
        }

        if (_panning)
        {
            var delta = pos - _lastPanPoint;
            _lastPanPoint = pos;
            _vm.Viewport.PanBy(delta.X, delta.Y);
            _vm.NotifyViewportChanged();
            return;
        }

        var (docX, docY) = _vm.Viewport.ScreenToDocument(pos.X, pos.Y);
        if (_vm.IsTransformActive)
        {
            if (_transformDragHandle >= 0 && isLeftPressed)
            {
                ApplyTransformDrag(docX, docY);
                PresentNativeImmediate();
            }
            else
            {
                int hit = HitTestTransformHandle(pos.X, pos.Y);
                int hoverVis = (hit <= 8 || hit == 11) ? hit : -1;
                if (_vm.TransformHoverHandle != hoverVis)
                {
                    _vm.TransformHoverHandle = hoverVis;
                    _vm.ApplyTransformOverlayOnly();
                    PresentNativeImmediate();
                }
            }
            return;
        }
        if (_vm.IsSelectionDragging)
        {
            _vm.MoveSelectionDrag(docX, docY);
            SyncMarchingAntsTimer();
            PresentNativeImmediate();
            return;
        }
        if (_vm.IsGradientDragging)
        {
            bool snap = _shiftHeld || (OperatingSystem.IsWindows() && (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0);
            _vm.UpdateGradientDrag(docX, docY, snap);
            PresentNativeImmediate();
            return;
        }
        float nowMs = (float)_clock.Elapsed.TotalMilliseconds;
        _vm.MoveCanvasAction(docX, docY, isLeftPressed ? 1.0f : 0f, nowMs, flushNow: false);
        PresentNativeImmediate();
    }

    private void OnNativeMouseUp(double dipX, double dipY, bool isLeft, bool isMiddle)
    {
        if (_vm is null || WinTabOwnsInput()) return;

        if (_scrubZooming)
        {
            _scrubZooming = false;
            _zoomDirection = 0;
            PresentNativeImmediate();
            return;
        }

        if (_brushResizing)
        {
            _brushResizing = false;
            PresentNativeImmediate();
            return;
        }

        if (_viewRotating)
        {
            _viewRotating = false;
            PresentNativeImmediate();
            return;
        }

        if (_panning)
        {
            _panning = false;
            PresentNativeImmediate();
            return;
        }

        if (isLeft)
        {
            _mouseLeftHeld = false;
            if (_transformDragHandle >= 0)
            {
                _transformDragHandle = -1;
                PresentOrInvalidate(refreshOverview: true);
                return;
            }
            if (_vm.IsSelectionDragging)
            {
                _vm.EndSelectionDrag();
                SyncMarchingAntsTimer();
                PresentNativeImmediate();
                return;
            }
            if (_vm.IsGradientDragging)
            {
                _vm.CommitGradientDrag();
                PresentOrInvalidate(refreshOverview: true);
                return;
            }
            _vm.LiftCanvasAction(allowHoverRelease: false);
            if (_vm.IsStrokeInFlight) { _releaseWatchdog.Stop(); _releaseWatchdog.Start(); }
            PresentOrInvalidate(refreshOverview: true);
        }
    }

    private void OnNativeMouseWheel(double dipX, double dipY, int wheelDelta)
    {
        if (_vm is null) return;
        double factor = wheelDelta > 0 ? 1.15 : 1.0 / 1.15;
        _vm.Viewport.ZoomAt(factor, dipX, dipY);
        _vm.NotifyViewportChanged();
    }

    private void OnNativeMouseLeave()
    {
        if (_winTab is { InProximity: true }) return;
        if (_mouseLeftHeld || _panning || _scrubZooming) return;
        _cursorScreenPos = null;
        PresentNativeImmediate();
    }

    private void OnNativeCaptureLost()
    {
        _mouseLeftHeld = false;
        _panning = false;
        _scrubZooming = false;
        _brushResizing = false;
        _zoomDirection = 0;
        _transformDragHandle = -1;
        if (_vm is { IsStrokeInFlight: true } && !_winTabStrokeActive)
        {
            _vm.FinishCanvasAction();
            PresentOrInvalidate(refreshOverview: true);
            return;
        }
        PresentNativeImmediate();
    }

    // ---- Fallback Avalonia rendering (non-Windows / no-Vulkan fallback) ----

    private Matrix BuildViewTransformMatrix()
    {
        if (_vm is null) return Matrix.Identity;
        var vp = _vm.Viewport;
        if (Math.Abs(vp.RotationDegrees) <= 1e-6 && !vp.FlipHorizontal && !vp.FlipVertical)
            return Matrix.Identity;
        double cx = Bounds.Width * 0.5;
        double cy = Bounds.Height * 0.5;
        return Matrix.CreateTranslation(-cx, -cy)
             * Matrix.CreateScale(vp.FlipHorizontal ? -1.0 : 1.0, vp.FlipVertical ? -1.0 : 1.0)
             * Matrix.CreateRotation(vp.RotationRadians)
             * Matrix.CreateTranslation(cx, cy);
    }

    private void RenderBackdrop(DrawingContext context)
    {
        context.FillRectangle(CanvasBackdrop, new Rect(Bounds.Size));
        if (_vm is null || _avaloniaPresenter is null) return;

        var vp = _vm.Viewport;
        var destRect = new Rect(vp.PanX, vp.PanY, _vm.Engine.Width * vp.Zoom, _vm.Engine.Height * vp.Zoom);
        var viewMatrix = BuildViewTransformMatrix();

        using (viewMatrix != Matrix.Identity ? context.PushTransform(viewMatrix) : default)
        {
            DrawCheckerboard(context, destRect);

            if (!_avaloniaPresenter.IsGpuDirect)
            {
                var (vx, vy, vw, vh) = vp.VisibleDocumentRect();
                var interp = vp.Zoom >= 4.0 ? BitmapInterpolationMode.None : BitmapInterpolationMode.HighQuality;
                using (context.PushRenderOptions(new RenderOptions { BitmapInterpolationMode = interp }))
                {
                    _avaloniaPresenter.DrawVisibleRegions(context, _vm.Engine, vx, vy, vw, vh, vp.PanX, vp.PanY, vp.Zoom);
                }
            }
        }
    }

    private void RenderOverlay(DrawingContext context)
    {
        if (_vm is null) return;
        var vp = _vm.Viewport;
        var destRect = new Rect(vp.PanX, vp.PanY, _vm.Engine.Width * vp.Zoom, _vm.Engine.Height * vp.Zoom);
        var viewMatrix = BuildViewTransformMatrix();
        using (viewMatrix != Matrix.Identity ? context.PushTransform(viewMatrix) : default)
        {
            context.DrawRectangle(null, CanvasBorder, destRect);
        }
        if (_vm.IsTransformActive)
            DrawTransformOverlay(context);
        DrawCursorOverlay(context);
    }

    // ---- Free Transform interactive hit-testing & CSP-style projective math ----

    private (bool shift, bool ctrl, bool alt) ReadTransformModifiers()
    {
        if (!OperatingSystem.IsWindows()) return (false, false, false);
        bool shift = (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0;
        bool ctrl = (GetKeyState(0x11 /* VK_CONTROL */) & 0x8000) != 0;
        bool alt = (GetKeyState(0x12 /* VK_MENU */) & 0x8000) != 0;
        return (shift, ctrl, alt);
    }

    private int HitTestTransformHandle(double dipX, double dipY)
    {
        if (_vm is null || !_vm.IsTransformActive) return -1;
        var vp = _vm.Viewport;
        float[] q = _vm.TransformQuad;

        // 8 = movable pivot crosshair
        var (pvX, pvY) = vp.DocumentToScreen(_vm.TransformPivotX, _vm.TransformPivotY);
        double pvDx = dipX - pvX, pvDy = dipY - pvY;
        if (Math.Sqrt(pvDx * pvDx + pvDy * pvDy) <= 10.0)
            return 8;

        // 0..3 = corners (TL, TR, BR, BL)
        double[] sx = new double[4];
        double[] sy = new double[4];
        for (int i = 0; i < 4; i++)
        {
            (sx[i], sy[i]) = vp.DocumentToScreen(q[i * 2], q[i * 2 + 1]);
        }

        // 11 = dedicated Rotation lollipop handle (22px outward from top edge midpoint N)
        {
            double topMidX = 0.5 * (sx[0] + sx[1]);
            double topMidY = 0.5 * (sy[0] + sy[1]);
            double tx = sx[1] - sx[0], ty = sy[1] - sy[0];
            double tLen = Math.Sqrt(tx * tx + ty * ty);
            double nx = tLen > 1e-3 ? ty / tLen : 0.0;
            double ny = tLen > 1e-3 ? -tx / tLen : -1.0;
            double qcx = 0.25 * (sx[0] + sx[1] + sx[2] + sx[3]);
            double qcy = 0.25 * (sy[0] + sy[1] + sy[2] + sy[3]);
            if (nx * (topMidX - qcx) + ny * (topMidY - qcy) < 0.0) { nx = -nx; ny = -ny; }
            double rotX = topMidX + nx * 22.0;
            double rotY = topMidY + ny * 22.0;
            double rdx = dipX - rotX, rdy = dipY - rotY;
            if (Math.Sqrt(rdx * rdx + rdy * rdy) <= 10.0)
                return 11;
        }

        for (int i = 0; i < 4; i++)
        {
            if (Math.Abs(dipX - sx[i]) <= 9.0 && Math.Abs(dipY - sy[i]) <= 9.0)
                return i;
        }

        // 4..7 = edge midpoints (N, E, S, W)
        for (int i = 0; i < 4; i++)
        {
            int j = (i + 1) & 3;
            double mx = 0.5 * (sx[i] + sx[j]);
            double my = 0.5 * (sy[i] + sy[j]);
            if (Math.Abs(dipX - mx) <= 8.5 && Math.Abs(dipY - my) <= 8.5)
                return 4 + i;
        }

        // 9 = inside quad (Move), 10 = outside quad (Rotate)
        return IsPointInQuad(dipX, dipY, sx, sy) ? 9 : 10;
    }

    private static bool IsPointInQuad(double x, double y, double[] qx, double[] qy)
    {
        bool inside = false;
        for (int i = 0, j = 3; i < 4; j = i++)
        {
            if (((qy[i] > y) != (qy[j] > y)) &&
                (x < (qx[j] - qx[i]) * (y - qy[i]) / (qy[j] - qy[i] + 1e-9) + qx[i]))
            {
                inside = !inside;
            }
        }
        return inside;
    }

    private void BeginTransformDrag(double dipX, double dipY, double docX, double docY)
    {
        if (_vm is null || !_vm.IsTransformActive) return;
        _transformDragHandle = HitTestTransformHandle(dipX, dipY);
        _vm.TransformHoverHandle = (_transformDragHandle <= 8 || _transformDragHandle == 11) ? _transformDragHandle : -1;
        _tfStartDocX = docX;
        _tfStartDocY = docY;
        Array.Copy(_vm.TransformQuad, _tfStartQuad, 8);
        _tfStartPivotX = _vm.TransformPivotX;
        _tfStartPivotY = _vm.TransformPivotY;
        _vm.ApplyTransformOverlayOnly();
    }

    private void ApplyTransformDrag(double docX, double docY)
    {
        if (_vm is null || !_vm.IsTransformActive || _transformDragHandle < 0) return;

        var (shift, ctrl, alt) = ReadTransformModifiers();
        float[] q = _vm.TransformQuad;
        Array.Copy(_tfStartQuad, q, 8);
        _vm.TransformPivotX = _tfStartPivotX;
        _vm.TransformPivotY = _tfStartPivotY;

        float dx = (float)(docX - _tfStartDocX);
        float dy = (float)(docY - _tfStartDocY);
        var mode = _vm.TransformMode;

        if (_transformDragHandle == 8)
        {
            // Move rotation/scale pivot
            _vm.TransformPivotX = (float)docX;
            _vm.TransformPivotY = (float)docY;
            _vm.ApplyTransformOverlayOnly();
            return;
        }

        if (_transformDragHandle == 9)
        {
            // Move interior (Shift constrains to H/V/45°)
            if (shift)
            {
                if (MathF.Abs(dx) >= MathF.Abs(dy) * 2f) dy = 0f;
                else if (MathF.Abs(dy) >= MathF.Abs(dx) * 2f) dx = 0f;
                else { float m = 0.5f * (MathF.Abs(dx) + MathF.Abs(dy)); dx = MathF.CopySign(m, dx); dy = MathF.CopySign(m, dy); }
            }
            for (int i = 0; i < 4; i++) { q[i * 2] += dx; q[i * 2 + 1] += dy; }
            _vm.TransformPivotX += dx;
            _vm.TransformPivotY += dy;
            _vm.ApplyTransformUpdate();
            return;
        }

        if (_transformDragHandle == 10 || _transformDragHandle == 11)
        {
            // Rotate around pivot (Shift snaps TOTAL angle to 15° increments!)
            float a0 = MathF.Atan2((float)_tfStartDocY - _tfStartPivotY, (float)_tfStartDocX - _tfStartPivotX);
            float a1 = MathF.Atan2((float)docY - _tfStartPivotY, (float)docX - _tfStartPivotX);
            float delta = a1 - a0;
            if (shift)
            {
                float baseAngle = MathF.Atan2(_tfStartQuad[3] - _tfStartQuad[1], _tfStartQuad[2] - _tfStartQuad[0]);
                const float step = MathF.PI / 12f; // 15°
                float snappedTotal = MathF.Round((baseAngle + delta) / step) * step;
                delta = snappedTotal - baseAngle;
            }
            float c = MathF.Cos(delta), s = MathF.Sin(delta);
            for (int i = 0; i < 4; i++)
            {
                float vx = _tfStartQuad[i * 2] - _tfStartPivotX;
                float vy = _tfStartQuad[i * 2 + 1] - _tfStartPivotY;
                q[i * 2] = _tfStartPivotX + vx * c - vy * s;
                q[i * 2 + 1] = _tfStartPivotY + vx * s + vy * c;
            }
            _vm.ApplyTransformUpdate();
            return;
        }

        if (_transformDragHandle is >= 0 and <= 3)
        {
            int ci = _transformDragHandle;
            int opp = (ci + 2) & 3;

            bool freeCorner = (mode == FreeTransformMode.FreeTransform && !shift) || (mode == FreeTransformMode.ScaleRotate && ctrl);
            if (mode == FreeTransformMode.Perspective)
            {
                // Symmetric perspective pinch/flare along dominant edge
                int adjH = (ci == 0) ? 1 : (ci == 1) ? 0 : (ci == 2) ? 3 : 2;
                int adjV = (ci == 0) ? 3 : (ci == 3) ? 0 : (ci == 1) ? 2 : 1;
                q[ci * 2] += dx;
                q[ci * 2 + 1] += dy;
                if (MathF.Abs(dx) >= MathF.Abs(dy))
                {
                    q[adjH * 2] -= dx;
                    q[adjH * 2 + 1] += dy;
                }
                else
                {
                    q[adjV * 2] += dx;
                    q[adjV * 2 + 1] -= dy;
                }
            }
            else if (freeCorner)
            {
                q[ci * 2] += dx;
                q[ci * 2 + 1] += dy;
                if (alt)
                {
                    q[opp * 2] -= dx;
                    q[opp * 2 + 1] -= dy;
                }
            }
            else
            {
                // Scale relative to opposite corner (or pivot if Alt held)
                float anchorX = alt ? _tfStartPivotX : _tfStartQuad[opp * 2];
                float anchorY = alt ? _tfStartPivotY : _tfStartQuad[opp * 2 + 1];

                // Local axes along top edge (u) and left edge (v)
                float ux = _tfStartQuad[2] - _tfStartQuad[0], uy = _tfStartQuad[3] - _tfStartQuad[1];
                float vx = _tfStartQuad[6] - _tfStartQuad[0], vy = _tfStartQuad[7] - _tfStartQuad[1];
                float uLen = MathF.Max(1e-3f, MathF.Sqrt(ux * ux + uy * uy));
                float vLen = MathF.Max(1e-3f, MathF.Sqrt(vx * vx + vy * vy));
                ux /= uLen; uy /= uLen;
                vx /= vLen; vy /= vLen;

                float startRelX = _tfStartQuad[ci * 2] - anchorX;
                float startRelY = _tfStartQuad[ci * 2 + 1] - anchorY;
                float curRelX = (_tfStartQuad[ci * 2] + dx) - anchorX;
                float curRelY = (_tfStartQuad[ci * 2 + 1] + dy) - anchorY;

                float su0 = startRelX * ux + startRelY * uy;
                float sv0 = startRelX * vx + startRelY * vy;
                float su1 = curRelX * ux + curRelY * uy;
                float sv1 = curRelX * vx + curRelY * vy;

                float sx = MathF.Abs(su0) > 1e-3f ? su1 / su0 : 1f;
                float sy = MathF.Abs(sv0) > 1e-3f ? sv1 / sv0 : 1f;
                if (shift)
                {
                    float uni = MathF.Abs(sx - 1f) >= MathF.Abs(sy - 1f) ? sx : sy;
                    sx = uni;
                    sy = uni;
                }

                for (int i = 0; i < 4; i++)
                {
                    float rx = _tfStartQuad[i * 2] - anchorX;
                    float ry = _tfStartQuad[i * 2 + 1] - anchorY;
                    float lu = (rx * ux + ry * uy) * sx;
                    float lv = (rx * vx + ry * vy) * sy;
                    q[i * 2] = anchorX + lu * ux + lv * vx;
                    q[i * 2 + 1] = anchorY + lu * uy + lv * vy;
                }
                if (!alt)
                {
                    float rx = _tfStartPivotX - anchorX;
                    float ry = _tfStartPivotY - anchorY;
                    float lu = (rx * ux + ry * uy) * sx;
                    float lv = (rx * vx + ry * vy) * sy;
                    _vm.TransformPivotX = anchorX + lu * ux + lv * vx;
                    _vm.TransformPivotY = anchorY + lu * uy + lv * vy;
                }
            }
            _vm.ApplyTransformUpdate();
            return;
        }

        if (_transformDragHandle is >= 4 and <= 7)
        {
            int ei = _transformDragHandle - 4; // 0=N(0-1), 1=E(1-2), 2=S(2-3), 3=W(3-0)
            int a = ei;
            int b = (ei + 1) & 3;
            int oa = (ei + 3) & 3;
            int ob = (ei + 2) & 3;

            float ex = _tfStartQuad[b * 2] - _tfStartQuad[a * 2];
            float ey = _tfStartQuad[b * 2 + 1] - _tfStartQuad[a * 2 + 1];
            float eLen = MathF.Max(1e-3f, MathF.Sqrt(ex * ex + ey * ey));
            float tx = ex / eLen, ty = ey / eLen; // tangent along edge

            bool doSkew = (mode == FreeTransformMode.Skew) || ctrl;
            if (doSkew)
            {
                // Project drag onto edge tangent for crisp parallel Skew
                float proj = dx * tx + dy * ty;
                q[a * 2] += tx * proj; q[a * 2 + 1] += ty * proj;
                q[b * 2] += tx * proj; q[b * 2 + 1] += ty * proj;
                if (alt)
                {
                    q[oa * 2] -= tx * proj; q[oa * 2 + 1] -= ty * proj;
                    q[ob * 2] -= tx * proj; q[ob * 2 + 1] -= ty * proj;
                }
            }
            else
            {
                // Scale perpendicular to edge (normal)
                float nx = -ty, ny = tx;
                float proj = dx * nx + dy * ny;
                q[a * 2] += nx * proj; q[a * 2 + 1] += ny * proj;
                q[b * 2] += nx * proj; q[b * 2 + 1] += ny * proj;
                if (alt)
                {
                    q[oa * 2] -= nx * proj; q[oa * 2 + 1] -= ny * proj;
                    q[ob * 2] -= nx * proj; q[ob * 2 + 1] -= ny * proj;
                }
            }
            _vm.ApplyTransformUpdate();
        }
    }

    private void DrawTransformOverlay(DrawingContext context)
    {
        if (_vm is null || !_vm.IsTransformActive) return;
        var vp = _vm.Viewport;
        float[] q = _vm.TransformQuad;
        var pts = new Point[4];
        for (int i = 0; i < 4; i++)
        {
            var (tx, ty) = vp.DocumentToScreen(q[i * 2], q[i * 2 + 1]);
            pts[i] = new Point(tx, ty);
        }

        for (int i = 0; i < 4; i++)
        {
            context.DrawLine(CursorOuter, pts[i], pts[(i + 1) & 3]);
            context.DrawLine(CursorInner, pts[i], pts[(i + 1) & 3]);
        }

        var accentFill = new SolidColorBrush(Color.Parse("#3B82F6"));
        var whiteFill = Brushes.White;
        for (int i = 0; i < 8; i++)
        {
            Point hp = i < 4
                ? pts[i]
                : new Point(0.5 * (pts[i - 4].X + pts[(i - 3) & 3].X), 0.5 * (pts[i - 4].Y + pts[(i - 3) & 3].Y));
            var r = new Rect(hp.X - 4, hp.Y - 4, 8, 8);
            context.DrawRectangle(_vm.TransformHoverHandle == i ? accentFill : whiteFill, CursorOuter, r);
        }

        var (pvSx, pvSy) = vp.DocumentToScreen(_vm.TransformPivotX, _vm.TransformPivotY);
        var pv = new Point(pvSx, pvSy);
        context.DrawEllipse(null, CursorOuter, pv, 5.5, 5.5);
        context.DrawEllipse(null, CursorInner, pv, 5.5, 5.5);

        // Dedicated Rotation lollipop handle (handle 11)
        var topMid = new Point(0.5 * (pts[0].X + pts[1].X), 0.5 * (pts[0].Y + pts[1].Y));
        double rtx = pts[1].X - pts[0].X, rty = pts[1].Y - pts[0].Y;
        double rtLen = Math.Sqrt(rtx * rtx + rty * rty);
        double rnx = rtLen > 1e-3 ? rty / rtLen : 0.0;
        double rny = rtLen > 1e-3 ? -rtx / rtLen : -1.0;
        double qcx = 0.25 * (pts[0].X + pts[1].X + pts[2].X + pts[3].X);
        double qcy = 0.25 * (pts[0].Y + pts[1].Y + pts[2].Y + pts[3].Y);
        if (rnx * (topMid.X - qcx) + rny * (topMid.Y - qcy) < 0.0) { rnx = -rnx; rny = -rny; }
        var rotPt = new Point(topMid.X + rnx * 22.0, topMid.Y + rny * 22.0);
        context.DrawLine(CursorOuter, topMid, rotPt);
        context.DrawLine(CursorInner, topMid, rotPt);
        context.DrawEllipse(_vm.TransformHoverHandle == 11 ? accentFill : whiteFill, CursorOuter, rotPt, 5.0, 5.0);
    }

    // ---- WinTab 200Hz direct stylus handling (bypasses Avalonia Dispatcher when NativeViewport active!) ----

    private void OnWinTabStateChanged()
    {
        if (_vm is null || _winTab is null) return;
        string name = string.IsNullOrWhiteSpace(_winTab.DeviceName) ? "WinTab" : _winTab.DeviceName;
        string label = _winTab.InProximity ? $"{name}{(_winTab.IsEraser ? " (Eraser)" : "")}" : $"{name} (idle)";
        _vm.Status.UpdateTablet(label, _winTab.Pressure);
    }

    private void OnWinTabProximityChanged(bool entering)
    {
        if (!entering)
        {
            if (_winTabStrokeActive || (_vm is { IsStrokeInFlight: true }))
            {
                _winTabStrokeActive = false;
                _releaseWatchdog.Stop();
                _vm?.FinishCanvasAction();
                PresentOrInvalidate(refreshOverview: true);
            }
            _winTabPanning = false;
            _cursorScreenPos = null;
            if (_useNativeViewport) PresentNativeImmediate();
            else _overlay?.InvalidateVisual();
        }
        OnWinTabStateChanged();
    }

    private bool TryMapScreenToLocal(double screenX, double screenY, Window window, out Point localPos)
    {
        if (_useNativeViewport && _nativeHost is not null &&
            _nativeHost.TryScreenToLocalDip(screenX, screenY, out localPos))
        {
            return true;
        }

        int ix = (int)Math.Floor(screenX);
        int iy = (int)Math.Floor(screenY);
        double scale = window.RenderScaling > 0 ? window.RenderScaling : 1.0;
        Point localBase = this.PointToClient(new PixelPoint(ix, iy));
        localPos = new Point(localBase.X + (screenX - ix) / scale, localBase.Y + (screenY - iy) / scale);
        return true;
    }

    private void OnWinTabPacketBatch(ReadOnlySpan<WinTabSample> batch)
    {
        if (batch.IsEmpty || _vm is null || !_attached) return;
        if (TopLevel.GetTopLevel(this) is not Window window) return;

        // Fast path: active stroke + all packets in contact -> ONE C++ batch + ONE GPU swapchain present!
        if (_winTabStrokeActive && !_winTabPanning && !_winTabZooming)
        {
            bool allContact = true;
            for (int i = 0; i < batch.Length; i++)
            {
                if (!batch[i].IsContact) { allContact = false; break; }
            }

            if (allContact)
            {
                Span<NativeStrokeSample> samples = batch.Length <= 128
                    ? stackalloc NativeStrokeSample[batch.Length]
                    : new NativeStrokeSample[batch.Length];
                Point lastLocal = default;
                bool lastInside = false;

                for (int i = 0; i < batch.Length; i++)
                {
                    ref readonly var s = ref batch[i];
                    TryMapScreenToLocal(s.ScreenX, s.ScreenY, window, out lastLocal);
                    lastInside = lastLocal.X >= 0 && lastLocal.Y >= 0 && lastLocal.X <= Bounds.Width && lastLocal.Y <= Bounds.Height;
                    var (dx, dy) = _vm.Viewport.ScreenToDocument(lastLocal.X, lastLocal.Y);
                    samples[i] = new NativeStrokeSample { X = (float)dx, Y = (float)dy, Pressure = s.Pressure, TimeMs = s.TimeMs };
                }

                _cursorScreenPos = lastInside ? lastLocal : null;
                _vm.MoveCanvasActionBatch(samples, flushNow: false);
                if (_useNativeViewport)
                    PresentNativeImmediate();
                else
                    ScheduleFrameFlush();
                return;
            }
        }

        for (int i = 0; i < batch.Length; i++)
            OnWinTabPacket(batch[i]);
    }

    private void OnWinTabPacket(WinTabSample sample)
    {
        if (_vm is null || !_attached) return;
        if (TopLevel.GetTopLevel(this) is not Window window) return;

        TryMapScreenToLocal(sample.ScreenX, sample.ScreenY, window, out Point localPos);
        bool inside = localPos.X >= 0 && localPos.Y >= 0 && localPos.X <= Bounds.Width && localPos.Y <= Bounds.Height;

        if (!inside && !_winTabStrokeActive && !_winTabPanning && !_winTabZooming && !_vm.IsStrokeInFlight)
            return;

        _cursorScreenPos = inside ? localPos : null;

        if (_winTabZooming)
        {
            if (sample.IsContact)
            {
                ApplyScrubZoom(localPos.Y);
            }
            else
            {
                _winTabZooming = false;
                _zoomDirection = 0;
                UpdateNavigationCursor();
                InvalidateCanvasVisuals();
            }
            return;
        }

        if (_winTabPanning)
        {
            if (sample.IsContact)
            {
                var delta = localPos - _lastPanPoint;
                _lastPanPoint = localPos;
                _vm.Viewport.PanBy(delta.X, delta.Y);
                _vm.NotifyViewportChanged();
                InvalidateCanvasVisuals();
            }
            else
            {
                _winTabPanning = false;
                UpdateNavigationCursor();
            }
            return;
        }

        var (docX, docY) = _vm.Viewport.ScreenToDocument(localPos.X, localPos.Y);

        if (_vm.IsTransformActive)
        {
            if (sample.IsContact)
            {
                if (_transformDragHandle < 0)
                {
                    if (!inside) return;
                    if (IsZoomModifierActive)
                    {
                        _winTabZooming = true;
                        _zoomAnchorPoint = localPos;
                        _lastZoomY = localPos.Y;
                        _zoomDirection = 0;
                        InvalidateCanvasVisuals();
                        return;
                    }
                    if (_spaceHeld)
                    {
                        _winTabPanning = true;
                        _lastPanPoint = localPos;
                        return;
                    }
                    BeginTransformDrag(localPos.X, localPos.Y, docX, docY);
                }
                else
                {
                    ApplyTransformDrag(docX, docY);
                }
                InvalidateCanvasVisuals();
            }
            else
            {
                if (_transformDragHandle >= 0)
                {
                    _transformDragHandle = -1;
                    PresentOrInvalidate(refreshOverview: true);
                }
                else if (inside)
                {
                    int hit = HitTestTransformHandle(localPos.X, localPos.Y);
                    int hoverVis = (hit <= 8 || hit == 11) ? hit : -1;
                    if (_vm.TransformHoverHandle != hoverVis)
                    {
                        _vm.TransformHoverHandle = hoverVis;
                        _vm.ApplyTransformOverlayOnly();
                        InvalidateCanvasVisuals();
                    }
                }
            }
            return;
        }

        if (sample.IsContact)
        {
            if (!_winTabStrokeActive)
            {
                if (!inside) return;
                if (IsZoomModifierActive)
                {
                    _winTabZooming = true;
                    _zoomAnchorPoint = localPos;
                    _lastZoomY = localPos.Y;
                    _zoomDirection = 0;
                    UpdateNavigationCursor();
                    InvalidateCanvasVisuals();
                    return;
                }
                if (_spaceHeld || _vm.ActiveTool == ToolKind.Hand)
                {
                    _winTabPanning = true;
                    _lastPanPoint = localPos;
                    UpdateNavigationCursor();
                    return;
                }

                if (IsBrushResizeModifierActive())
                {
                    _winTabBrushResizing = true;
                    _brushResizeAnchor = localPos;
                    _brushResizeStartSize = GetActiveResizableToolSize();
                    if (_useNativeViewport) PresentNativeImmediate();
                    else InvalidateCanvasVisuals();
                    return;
                }

                if (IsShiftStraightLineActive())
                {
                    if (!_winTabStraightLineConsumed)
                    {
                        _winTabStraightLineConsumed = true;
                        _vm.StrokeStraightLineTo(docX, docY, sample.Pressure, sample.TimeMs, sample.IsEraser);
                        PresentOrInvalidate(refreshOverview: true);
                    }
                    return;
                }

                if (_vm.IsGradientTool)
                {
                    _winTabStrokeActive = true;
                    _vm.BeginGradientDrag(docX, docY);
                    if (_useNativeViewport) PresentNativeImmediate();
                    else InvalidateCanvasVisuals();
                    return;
                }

                _winTabStrokeActive = true;
                _vm.BeginCanvasAction(docX, docY, sample.Pressure, sample.TimeMs, sample.IsEraser);
                if (_useNativeViewport) PresentNativeImmediate();
                else ScheduleFrameFlush();
                return;
            }

            if (_winTabBrushResizing)
            {
                ApplyInteractiveBrushResize(localPos.X);
                if (_useNativeViewport) PresentNativeImmediate();
                else InvalidateCanvasVisuals();
                return;
            }

            if (_vm.IsGradientDragging)
            {
                bool snap = _shiftHeld || (OperatingSystem.IsWindows() && (GetKeyState(0x10 /* VK_SHIFT */) & 0x8000) != 0);
                _vm.UpdateGradientDrag(docX, docY, snap);
                if (_useNativeViewport) PresentNativeImmediate();
                else InvalidateCanvasVisuals();
                return;
            }

            _vm.MoveCanvasAction(docX, docY, sample.Pressure, sample.TimeMs, flushNow: false);
            if (_useNativeViewport) PresentNativeImmediate();
            else ScheduleFrameFlush();
        }
        else
        {
            _winTabStraightLineConsumed = false;
            if (_winTabBrushResizing)
            {
                _winTabBrushResizing = false;
                if (_useNativeViewport) PresentNativeImmediate();
                else InvalidateCanvasVisuals();
                return;
            }
            if (_winTabStrokeActive)
            {
                _winTabStrokeActive = false;
                if (_vm.IsGradientDragging)
                {
                    _vm.CommitGradientDrag();
                    PresentOrInvalidate(refreshOverview: true);
                    return;
                }
                _vm.LiftCanvasAction(allowHoverRelease: true);
                if (_vm.IsStrokeInFlight) { _releaseWatchdog.Stop(); _releaseWatchdog.Start(); }
                if (_useNativeViewport) PresentOrInvalidate(refreshOverview: !_vm.IsStrokeInFlight);
                else ScheduleFrameFlush();
            }
            else if (_vm.IsStrokeInFlight)
            {
                _vm.MoveCanvasAction(docX, docY, 0f, sample.TimeMs, flushNow: false);
                if (_vm.IsStrokeInFlight) { _releaseWatchdog.Stop(); _releaseWatchdog.Start(); }
                else _releaseWatchdog.Stop();
                if (_useNativeViewport) PresentOrInvalidate(refreshOverview: !_vm.IsStrokeInFlight);
                else ScheduleFrameFlush();
            }
            else
            {
                _vm.Status.UpdatePointer(docX, docY, sample.Pressure);
                if (_useNativeViewport) PresentNativeImmediate();
                else _overlay?.InvalidateVisual();
            }
        }
    }

    // ---- Avalonia pointer events (fallback when NativeViewport is not active) ----

    private bool WinTabOwnsInput() =>
        _winTabStrokeActive || _winTabPanning || _winTabZooming || (_winTab is { InProximity: true });

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (_useNativeViewport || _vm is null || WinTabOwnsInput()) return;

        var point = e.GetCurrentPoint(this);
        Focus();
        var props = point.Properties;
        _cursorScreenPos = point.Position;

        bool ctrlNow = _ctrlHeld || e.KeyModifiers.HasFlag(KeyModifiers.Control);
        if (_spaceHeld && ctrlNow && props.IsLeftButtonPressed)
        {
            _ctrlHeld = true;
            _scrubZooming = true;
            _zoomAnchorPoint = point.Position;
            _lastZoomY = point.Position.Y;
            _zoomDirection = 0;
            UpdateNavigationCursor();
            _overlay?.InvalidateVisual();
            e.Pointer.Capture(this);
            e.Handled = true;
            return;
        }

        if (_rotateKeyHeld && props.IsLeftButtonPressed)
        {
            _viewRotating = true;
            double cx = Bounds.Width * 0.5, cy = Bounds.Height * 0.5;
            _viewRotateStartAngle = Math.Atan2(point.Position.Y - cy, point.Position.X - cx);
            _viewRotateBaseDeg = _vm.Viewport.RotationDegrees;
            e.Pointer.Capture(this);
            e.Handled = true;
            return;
        }

        bool isPan = props.IsMiddleButtonPressed ||
                     (_spaceHeld && props.IsLeftButtonPressed) ||
                     (_vm.ActiveTool == ToolKind.Hand && props.IsLeftButtonPressed);

        if (isPan)
        {
            _panning = true;
            _lastPanPoint = point.Position;
            UpdateNavigationCursor();
            e.Pointer.Capture(this);
            e.Handled = true;
            return;
        }

        if (props.IsLeftButtonPressed && IsBrushResizeModifierActive())
        {
            _brushResizing = true;
            _brushResizeAnchor = point.Position;
            _brushResizeStartSize = GetActiveResizableToolSize();
            _overlay?.InvalidateVisual();
            e.Pointer.Capture(this);
            e.Handled = true;
            return;
        }

        if (!props.IsLeftButtonPressed) return;

        _mouseLeftHeld = true;
        var (docX, docY) = _vm.Viewport.ScreenToDocument(point.Position.X, point.Position.Y);
        if (_vm.IsTransformActive)
        {
            BeginTransformDrag(point.Position.X, point.Position.Y, docX, docY);
            _overlay?.InvalidateVisual();
            e.Pointer.Capture(this);
            e.Handled = true;
            return;
        }
        if (_vm.IsSelectionTool)
        {
            if (_vm.IsSelectWandTool)
            {
                _vm.SelectMagicWandAt(docX, docY, ReadSelectionModifierOp());
                SyncMarchingAntsTimer();
                InvalidateCanvasVisuals();
                e.Handled = true;
                return;
            }
            _vm.BeginSelectionDrag(docX, docY, ReadSelectionModifierOp());
            SyncMarchingAntsTimer();
            _overlay?.InvalidateVisual();
            e.Pointer.Capture(this);
            e.Handled = true;
            return;
        }
        if (_vm.IsGradientTool)
        {
            _vm.BeginGradientDrag(docX, docY);
            _overlay?.InvalidateVisual();
            e.Pointer.Capture(this);
            e.Handled = true;
            return;
        }
        var (pressure, isEraser) = ReadPointerStylus(point);
        if (IsShiftStraightLineActive())
        {
            _vm.StrokeStraightLineTo(docX, docY, pressure, (float)_clock.Elapsed.TotalMilliseconds, isEraser);
            ScheduleFrameFlush();
            e.Handled = true;
            return;
        }
        _vm.BeginCanvasAction(docX, docY, pressure, (float)_clock.Elapsed.TotalMilliseconds, isEraser);
        ScheduleFrameFlush();
        e.Pointer.Capture(this);
        e.Handled = true;
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (_useNativeViewport || _vm is null || WinTabOwnsInput()) return;

        var point = e.GetCurrentPoint(this);
        _cursorScreenPos = point.Position;

        if (_scrubZooming)
        {
            ApplyScrubZoom(point.Position.Y);
            e.Handled = true;
            return;
        }

        if (_brushResizing)
        {
            ApplyInteractiveBrushResize(point.Position.X);
            _overlay?.InvalidateVisual();
            e.Handled = true;
            return;
        }

        if (_viewRotating)
        {
            double cx = Bounds.Width * 0.5, cy = Bounds.Height * 0.5;
            double curAngle = Math.Atan2(point.Position.Y - cy, point.Position.X - cx);
            double deltaDeg = (curAngle - _viewRotateStartAngle) * (180.0 / Math.PI);
            double nextDeg = _viewRotateBaseDeg + deltaDeg;
            if (e.KeyModifiers.HasFlag(KeyModifiers.Shift))
                nextDeg = Math.Round(nextDeg / 15.0) * 15.0;
            _vm.Viewport.SetRotation(nextDeg);
            _vm.NotifyViewportChanged();
            e.Handled = true;
            return;
        }

        if (_panning)
        {
            var delta = point.Position - _lastPanPoint;
            _lastPanPoint = point.Position;
            _vm.Viewport.PanBy(delta.X, delta.Y);
            _vm.NotifyViewportChanged();
            e.Handled = true;
            return;
        }

        bool pressed = point.Properties.IsLeftButtonPressed;
        var (docX, docY) = _vm.Viewport.ScreenToDocument(point.Position.X, point.Position.Y);

        if (_vm.IsTransformActive)
        {
            if (_transformDragHandle >= 0 && pressed)
            {
                ApplyTransformDrag(docX, docY);
                InvalidateCanvasVisuals();
            }
            else
            {
                int hit = HitTestTransformHandle(point.Position.X, point.Position.Y);
                int hoverVis = (hit <= 8 || hit == 11) ? hit : -1;
                if (_vm.TransformHoverHandle != hoverVis)
                {
                    _vm.TransformHoverHandle = hoverVis;
                    _vm.ApplyTransformOverlayOnly();
                    _overlay?.InvalidateVisual();
                }
            }
            e.Handled = true;
            return;
        }

        if (_vm.IsSelectionDragging)
        {
            _vm.MoveSelectionDrag(docX, docY);
            SyncMarchingAntsTimer();
            _overlay?.InvalidateVisual();
            e.Handled = true;
            return;
        }

        if (_vm.IsGradientDragging)
        {
            bool snap = _shiftHeld || e.KeyModifiers.HasFlag(KeyModifiers.Shift);
            _vm.UpdateGradientDrag(docX, docY, snap);
            _overlay?.InvalidateVisual();
            e.Handled = true;
            return;
        }

        float nowMs = (float)_clock.Elapsed.TotalMilliseconds;

        if (pressed)
        {
            var intermediates = e.GetIntermediatePoints(this);
            if (intermediates.Count > 1)
            {
                int n = intermediates.Count;
                Span<NativeStrokeSample> batch = n <= 128
                    ? stackalloc NativeStrokeSample[n]
                    : new NativeStrokeSample[n];
                for (int i = 0; i < n; i++)
                {
                    var p = intermediates[i];
                    var (ix, iy) = _vm.Viewport.ScreenToDocument(p.Position.X, p.Position.Y);
                    var (ip, _) = ReadPointerStylus(p);
                    batch[i] = new NativeStrokeSample { X = (float)ix, Y = (float)iy, Pressure = ip, TimeMs = nowMs };
                }
                _vm.MoveCanvasActionBatch(batch, flushNow: false);
                ScheduleFrameFlush();
                return;
            }
        }

        float pressure = pressed ? ReadPointerStylus(point).Pressure : 0f;
        _vm.MoveCanvasAction(docX, docY, pressure, nowMs, flushNow: false);

        if (pressed || _vm.IsStrokeInFlight)
            ScheduleFrameFlush();
        else
            _overlay?.InvalidateVisual();
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (_useNativeViewport || _vm is null || WinTabOwnsInput()) return;

        var point = e.GetCurrentPoint(this);

        if (_scrubZooming)
        {
            _scrubZooming = false;
            _zoomDirection = 0;
            UpdateNavigationCursor();
            _overlay?.InvalidateVisual();
            e.Pointer.Capture(null);
            e.Handled = true;
            return;
        }

        if (_brushResizing)
        {
            _brushResizing = false;
            _overlay?.InvalidateVisual();
            e.Pointer.Capture(null);
            e.Handled = true;
            return;
        }

        if (_viewRotating)
        {
            _viewRotating = false;
            e.Pointer.Capture(null);
            e.Handled = true;
            return;
        }

        if (_panning)
        {
            _panning = false;
            UpdateNavigationCursor();
            e.Pointer.Capture(null);
            e.Handled = true;
            return;
        }

        _mouseLeftHeld = false;
        if (_transformDragHandle >= 0)
        {
            _transformDragHandle = -1;
            InvalidateCanvasVisuals();
            e.Pointer.Capture(null);
            e.Handled = true;
            return;
        }
        if (_vm.IsSelectionDragging)
        {
            _vm.EndSelectionDrag();
            SyncMarchingAntsTimer();
            InvalidateCanvasVisuals();
            e.Pointer.Capture(null);
            e.Handled = true;
            return;
        }
        if (_vm.IsGradientDragging)
        {
            _vm.CommitGradientDrag();
            ScheduleFrameFlush();
            e.Pointer.Capture(null);
            e.Handled = true;
            return;
        }

        bool isPen = point.Pointer.Type == PointerType.Pen;
        _vm.LiftCanvasAction(allowHoverRelease: isPen);
        if (_vm.IsStrokeInFlight) { _releaseWatchdog.Stop(); _releaseWatchdog.Start(); }
        ScheduleFrameFlush();
        e.Pointer.Capture(null);
        e.Handled = true;
    }

    protected override void OnPointerExited(PointerEventArgs e)
    {
        base.OnPointerExited(e);
        if (_useNativeViewport || _winTab is { InProximity: true }) return;
        _cursorScreenPos = null;
        if (_vm is { IsStrokeInFlight: true })
            _vm.FinishCanvasAction();
        _overlay?.InvalidateVisual();
    }

    protected override void OnPointerWheelChanged(PointerWheelEventArgs e)
    {
        base.OnPointerWheelChanged(e);
        if (_useNativeViewport || _vm is null) return;

        var pos = e.GetPosition(this);
        double factor = e.Delta.Y > 0 ? 1.15 : 1.0 / 1.15;
        _vm.Viewport.ZoomAt(factor, pos.X, pos.Y);
        _vm.NotifyViewportChanged();
        InvalidateVisual();
        e.Handled = true;
    }

    private (float Pressure, bool IsEraser) ReadPointerStylus(PointerPoint point)
    {
        if (point.Pointer.Type == PointerType.Pen)
        {
            float p = Math.Clamp(point.Properties.Pressure, 0.01f, 1.0f);
            _vm?.Status.UpdateTablet("Pen (Windows Ink)", p);
            return (p, point.Properties.IsEraser);
        }

        float raw = point.Properties.Pressure;
        if (raw > 0f && Math.Abs(raw - 0.5f) > 0.002f && raw < 0.999f)
        {
            _vm?.Status.UpdateTablet("Stylus", raw);
            return (Math.Clamp(raw, 0.01f, 1.0f), point.Properties.IsEraser);
        }

        return (1.0f, false);
    }

    private void ScheduleFrameFlush()
    {
        if (_avaloniaPresenter is { IsGpuDirect: true })
        {
            // VulkanGpuCanvasPresenter already coalesces presents via _presentInFlight/_presentPending;
            // flushing directly avoids an extra UIThread.Post roundtrip that halves effective FPS.
            _vm?.FlushPendingComposite();
            _overlay?.InvalidateVisual();
            return;
        }
        if (_flushScheduled) return;
        _flushScheduled = true;
        Dispatcher.UIThread.Post(() =>
        {
            _flushScheduled = false;
            _vm?.FlushPendingComposite();
            _overlay?.InvalidateVisual();
            if (_avaloniaPresenter is { IsGpuDirect: false })
                _backdrop?.InvalidateVisual();
        }, DispatcherPriority.Render);
    }

    private void OnDirtyRects(IReadOnlyList<EngineRect> rects)
    {
        if (_vm is null) return;
        if (_useNativeViewport)
        {
            PresentNativeImmediate();
            RefreshNavigatorOverview(force: false);
            return;
        }
        _avaloniaPresenter?.RefreshRects(_vm.Engine, rects);
        InvalidateCanvasVisuals();
    }

    private void OnVmPropertyChanged(object? sender, System.ComponentModel.PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(WorkspaceViewModel.ActiveTool))
        {
            UpdateNavigationCursor();
            if (_useNativeViewport) PresentNativeImmediate();
            else _overlay?.InvalidateVisual();
        }
    }

    private void OnGpuPresentRequested()
    {
        if (_vm is null) return;
        SyncMarchingAntsTimer();
        if (_useNativeViewport)
        {
            PresentNativeImmediate();
            if (!_vm.IsStrokeInFlight)
                RefreshNavigatorOverview(force: true);
            return;
        }
        _avaloniaPresenter?.FlushGpuPresent(_vm.Engine);
        _overlay?.InvalidateVisual();
    }

    private void OnActiveEngineChanged()
    {
        if (_vm is null) return;
        if (_useNativeViewport)
        {
            _nativeHost?.BindEngine(_vm.Engine);
            _overviewPresenter.RefreshFull(_vm.Engine);
            SyncMarchingAntsTimer();
            PresentNativeImmediate();
        }
        else if (_avaloniaPresenter is not null)
        {
            _avaloniaPresenter.RefreshFull(_vm.Engine);
            if (_attached && _gpuSurfaceHost is not null)
                _avaloniaPresenter.AttachHost(_gpuSurfaceHost, _vm.Engine);
            SyncViewportToPresenter();
            InvalidateCanvasVisuals();
        }
    }

    private void OnFullRefresh()
    {
        if (_vm is null) return;
        if (_useNativeViewport)
        {
            _nativeHost?.InvalidateCanvas();
            PresentNativeImmediate();
            _overviewPresenter.RefreshFull(_vm.Engine);
            return;
        }
        _avaloniaPresenter?.RefreshFull(_vm.Engine);
        SyncViewportToPresenter();
        InvalidateCanvasVisuals();
    }

    private void OnFitRequested() => FitToViewport();

    private void OnViewportChanged()
    {
        SyncViewportToPresenter();
        if (!_useNativeViewport)
            InvalidateCanvasVisuals();
    }

    private static void DrawCheckerboard(DrawingContext context, Rect rect)
    {
        const double cell = 10.0;
        context.FillRectangle(CheckerLight, rect);

        using (context.PushClip(rect))
        {
            int cols = (int)Math.Ceiling(rect.Width / cell);
            int rows = (int)Math.Ceiling(rect.Height / cell);
            if (cols * rows > 12000) return;

            for (int r = 0; r < rows; r++)
            {
                for (int c = (r & 1); c < cols; c += 2)
                {
                    context.FillRectangle(CheckerDark,
                        new Rect(rect.X + c * cell, rect.Y + r * cell, cell, cell));
                }
            }
        }
    }

    private void ApplyScrubZoom(double currentY)
    {
        if (_vm is null) return;
        double dy = currentY - _lastZoomY;
        _lastZoomY = currentY;
        if (Math.Abs(dy) < 0.01) return;

        // Drag Up (dy < 0) => Zoom In, Drag Down (dy > 0) => Zoom Out, anchored at press point.
        _zoomDirection = dy < 0 ? 1 : -1;
        double factor = Math.Exp(-dy * 0.008);
        _vm.Viewport.ZoomAt(factor, _zoomAnchorPoint.X, _zoomAnchorPoint.Y);
        _vm.NotifyViewportChanged();
        if (_useNativeViewport) PresentNativeImmediate();
        else _overlay?.InvalidateVisual();
    }

    private void DrawCursorOverlay(DrawingContext context)
    {
        if (_vm is null) return;

        if (_brushResizing || _winTabBrushResizing)
        {
            double resizeRadius = Math.Max(2.0, GetActiveResizableToolSize() * 0.5 * _vm.Viewport.Zoom);
            context.DrawEllipse(null, CursorOuter, _brushResizeAnchor, resizeRadius, resizeRadius);
            context.DrawEllipse(null, CursorInner, _brushResizeAnchor, resizeRadius, resizeRadius);
            return;
        }

        if (_cursorScreenPos is null) return;

        if (IsZoomModifierActive || _scrubZooming || _winTabZooming)
        {
            DrawZoomCursor(context, _cursorScreenPos.Value);
            return;
        }

        if (_spaceHeld || _panning || _winTabPanning || _vm.IsTransformActive) return;
        if (_vm.IsGradientDragging)
        {
            var (sx0, sy0) = _vm.Viewport.DocumentToScreen(_vm.GradientStartDoc.X, _vm.GradientStartDoc.Y);
            var (sx1, sy1) = _vm.Viewport.DocumentToScreen(_vm.GradientEndDoc.X, _vm.GradientEndDoc.Y);
            var p0 = new Point(sx0, sy0);
            var p1 = new Point(sx1, sy1);
            context.DrawLine(CursorOuter, p0, p1);
            context.DrawLine(CursorInner, p0, p1);
            return;
        }
        if (!(_vm.IsStrokeTool || _vm.IsLiquifyTool || _vm.IsMagicFillTool)) return;

        double diameter = _vm.IsLiquifyTool ? _vm.LiquifySize
            : _vm.IsMagicFillTool ? _vm.MagicFillSize
            : _vm.Brush.Size;
        double radius = Math.Max(2.0, diameter * 0.5 * _vm.Viewport.Zoom);
        if (_vm.IsStrokeTool && IsShiftStraightLineActive() && _vm.LastStrokeEndDoc is { } start)
        {
            var (sx0, sy0) = _vm.Viewport.DocumentToScreen(start.X, start.Y);
            var p0 = new Point(sx0, sy0);
            context.DrawLine(CursorOuter, p0, _cursorScreenPos.Value);
            context.DrawLine(CursorInner, p0, _cursorScreenPos.Value);
        }
        context.DrawEllipse(null, CursorOuter, _cursorScreenPos.Value, radius, radius);
        context.DrawEllipse(null, CursorInner, _cursorScreenPos.Value, radius, radius);
    }

    private void DrawZoomCursor(DrawingContext context, Point pos)
    {
        // Vector magnifying glass cursor centered at the pointer with +/- indicator.
        const double r = 7.5;
        var center = new Point(pos.X - 2.0, pos.Y - 2.0);
        var handleStart = new Point(center.X + r * 0.72, center.Y + r * 0.72);
        var handleEnd = new Point(handleStart.X + 6.5, handleStart.Y + 6.5);

        context.DrawLine(ZoomOuterPen, handleStart, handleEnd);
        context.DrawLine(ZoomInnerPen, handleStart, handleEnd);

        context.DrawEllipse(ZoomLensFill, ZoomOuterPen, center, r, r);
        context.DrawEllipse(null, ZoomInnerPen, center, r, r);

        const double g = 3.2;
        var h0 = new Point(center.X - g, center.Y);
        var h1 = new Point(center.X + g, center.Y);
        context.DrawLine(ZoomGlyphOuterPen, h0, h1);
        if (_zoomDirection >= 0)
        {
            var v0 = new Point(center.X, center.Y - g);
            var v1 = new Point(center.X, center.Y + g);
            context.DrawLine(ZoomGlyphOuterPen, v0, v1);
            context.DrawLine(ZoomGlyphInnerPen, v0, v1);
        }
        context.DrawLine(ZoomGlyphInnerPen, h0, h1);
    }
}
