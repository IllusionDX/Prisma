using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Prisma.Presentation.Dock;

namespace Prisma.App.Dock;

/// <summary>
/// Hosts Prisma's immutable DockLayoutModel tree in Avalonia 12 (zero reflection / NativeAOT-safe)
/// with Krita-style dynamic live reflow during drag-and-drop AND airspace-free top-level
/// floating palette windows so dragged/floating panels float cleanly above native Vulkan HWNDs.
/// </summary>
public sealed partial class DockAreaControl : Panel
{
    private const double EdgeBand = 16.0;
    private const double SplitterThickness = 3.0;
    private const int GWL_EXSTYLE = -20;
    private const nint WS_EX_TRANSPARENT = 0x00000020;
    private const nint WS_EX_NOACTIVATE = 0x08000000;
    private const nint WS_EX_TOOLWINDOW = 0x00000080;

    [LibraryImport("user32.dll", EntryPoint = "GetWindowLongPtrW")]
    private static partial nint GetWindowLongPtr(nint hWnd, int nIndex);

    [LibraryImport("user32.dll", EntryPoint = "SetWindowLongPtrW")]
    private static partial nint SetWindowLongPtr(nint hWnd, int nIndex, nint dwNewLong);

    private static readonly IBrush PlaceholderFillBrush = new SolidColorBrush(Color.Parse("#2A5B8DD6"));
    private static readonly IBrush PlaceholderBorderBrush = new SolidColorBrush(Color.Parse("#5B8DD6"));
    private static readonly IBrush TabMergeFillBrush = new SolidColorBrush(Color.Parse("#305B8DD6"));

    private readonly Border _treeHost;
    private readonly Canvas _dragOverlay;
    private readonly Border _tabMergeIndicator;

    private readonly Dictionary<string, Control> _contentPool = new(StringComparer.Ordinal);
    private readonly List<DockFrameControl> _frames = [];
    private readonly Dictionary<string, Window> _floatingWindows = new(StringComparer.Ordinal);

    private DockLayoutModel? _model;
    private Func<string, string>? _titleResolver;
    private bool _rebuilding;

    // Live drag & drop state (pointer capture owned by DockAreaControl!)
    // Uses a click-through top-level preview Window so the live workspace Grid and native
    // Vulkan HWND never reparent or thrash VkSwapchainKHR during drag.
    private bool _dragging;
    private string _dragPanelId = string.Empty;
    private DockFrameControl? _liveDragFrame;
    private Window? _liveDragWindow;
    private Window? _dropPreviewWindow;
    private Border? _dropPreviewBorder;
    private Rect _previewStartRect;
    private Rect _previewCurrentRect;
    private Rect _previewTargetRect;
    private bool _previewHasRect;
    private bool _previewTargetVisible;
    private double _previewStartOpacity;
    private double _previewCurrentOpacity;
    private double _previewTargetOpacity;
    private Avalonia.Threading.DispatcherTimer? _reflowTimer;
    private System.Diagnostics.Stopwatch _reflowClock = new();
    private const double ReflowDurationMs = 140.0;
    private double _dragW;
    private double _dragH;
    private bool _dragFromFloating;
    private Point _grabOffset;
    private Point _pointerInArea;
    private string _dropAnchor = string.Empty;
    private DockDropRelation _dropRelation = DockDropRelation.None;
    private double _dropLimit;

    public DockLayoutModel? Model => _model;

    public DockAreaControl()
    {
        ClipToBounds = true;
        Background = null;

        _treeHost = new Border { Background = null };

        _tabMergeIndicator = new Border
        {
            IsVisible = false,
            Background = TabMergeFillBrush,
            BorderBrush = PlaceholderBorderBrush,
            BorderThickness = new Thickness(1.5),
            CornerRadius = new CornerRadius(2),
            IsHitTestVisible = false
        };

        _dragOverlay = new Canvas
        {
            IsHitTestVisible = false,
            Background = null
        };
        _dragOverlay.Children.Add(_tabMergeIndicator);

        Children.Add(_treeHost);
        Children.Add(_dragOverlay);
    }

    public void Initialize(DockLayoutModel model, Func<string, string>? titleResolver = null)
    {
        if (_model is not null)
            _model.LayoutChanged -= OnModelLayoutChanged;

        _model = model;
        _titleResolver = titleResolver;
        _model.LayoutChanged += OnModelLayoutChanged;
        Rebuild();
    }

    public void RegisterContent(string panelId, Control content)
    {
        _contentPool[panelId] = content;
    }

    public void RefreshTitles()
    {
        foreach (var frame in _frames)
            frame.UpdateTitles(ResolveTitle);
        _liveDragFrame?.UpdateTitles(ResolveTitle);
    }

    public bool CancelActiveDrag()
    {
        if (!_dragging) return false;
        CleanupDragState();
        Rebuild();
        return true;
    }

    public void CloseFloatingWindows()
    {
        CleanupDragState();
        CloseAllFloatingPopupWindows();
    }

    private string ResolveTitle(string panelId)
    {
        if (_titleResolver is not null)
        {
            string resolved = _titleResolver(panelId);
            if (!string.IsNullOrEmpty(resolved))
                return resolved;
        }
        return _model?.GetDefinition(panelId)?.Title ?? panelId;
    }

    private void OnModelLayoutChanged() => Rebuild();

    private void ReleaseTreeAndFloatingContents()
    {
        foreach (var frame in _frames)
        {
            frame.ReleaseContent();
        }
    }

    private void CloseAllFloatingPopupWindows()
    {
        foreach (var win in _floatingWindows.Values)
        {
            win.Content = null;
            win.Close();
        }
        _floatingWindows.Clear();
    }

    public void Rebuild()
    {
        if (_model is null)
            return;

        RebuildTreeAndFloating(_model.Root, excludeFloatingId: null, recordSpans: true);
    }

    private void RebuildTreeAndFloating(DockNode? rootNode, string? excludeFloatingId, bool recordSpans)
    {
        if (_model is null)
            return;

        _rebuilding = true;
        try
        {
            ReleaseTreeAndFloatingContents();
            CloseAllFloatingPopupWindows();
            _frames.Clear();
            _treeHost.Child = null;

            if (rootNode is not null)
            {
                _treeHost.Child = BuildNode(rootNode, [], recordSpans);
            }

            var ownerWin = TopLevel.GetTopLevel(this) as Window;
            foreach (var floating in _model.FloatingPanels)
            {
                if (excludeFloatingId is not null &&
                    string.Equals(floating.Id, excludeFloatingId, StringComparison.Ordinal))
                {
                    continue;
                }

                var def = _model.GetDefinition(floating.Id);
                var frame = CreateFrame([floating.Id], 0, isFloating: true, def);
                frame.Width = floating.Width;
                frame.Height = floating.Height;

                var popup = CreateTopLevelPopup(floating.Width, floating.Height, clickThrough: false);
                popup.Content = frame;
                PositionPopupInAreaCoords(popup, floating.X, floating.Y);
                if (ownerWin is not null && ownerWin.IsVisible)
                    popup.Show(ownerWin);
                else
                    popup.Show();

                _floatingWindows[floating.Id] = popup;
            }
        }
        finally
        {
            _rebuilding = false;
        }
    }

    private Window CreateTopLevelPopup(double width, double height, bool clickThrough)
    {
        var win = new Window
        {
            WindowDecorations = WindowDecorations.None,
            ShowInTaskbar = false,
            CanResize = false,
            ShowActivated = !clickThrough,
            Width = width,
            Height = height,
            Background = Brushes.Transparent,
            TransparencyLevelHint = [WindowTransparencyLevel.Transparent],
            WindowStartupLocation = WindowStartupLocation.Manual
        };

        win.Opened += (_, _) =>
        {
            if (OperatingSystem.IsWindows() && win.TryGetPlatformHandle()?.Handle is { } hwnd && hwnd != 0)
            {
                nint ex = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
                ex |= WS_EX_TOOLWINDOW;
                if (clickThrough)
                    ex |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
                SetWindowLongPtr(hwnd, GWL_EXSTYLE, ex);
            }
        };

        return win;
    }

    private void PositionPopupInAreaCoords(Window popup, double areaX, double areaY)
    {
        var screenPt = this.PointToScreen(new Point(areaX, areaY));
        popup.Position = screenPt;
    }

    private Control BuildNode(DockNode node, int[] path, bool recordSpans)
    {
        if (node is DockGroupNode group)
        {
            var activeDef = _model!.GetDefinition(group.ActivePanelId);
            return CreateFrame(group.Panels, group.ClampedCurrent, isFloating: false, activeDef);
        }

        if (node is not DockSplitNode split)
            return new Border();

        var grid = new Grid();
        bool horizontal = split.Orientation == DockOrientation.Horizontal;
        int count = split.Children.Count;

        for (int i = 0; i < count; i++)
        {
            var child = split.Children[i];
            int gridIndex = i * 2;
            var childPath = AppendPath(path, i);

            double targetSpan = child.Size ?? 220.0;
            var length = child.Fill
                ? new GridLength(1, GridUnitType.Star)
                : new GridLength(targetSpan, GridUnitType.Pixel);

            if (horizontal)
            {
                grid.ColumnDefinitions.Add(new ColumnDefinition(length)
                {
                    MinWidth = child.Min > 0 ? child.Min : 40
                });
            }
            else
            {
                grid.RowDefinitions.Add(new RowDefinition(length)
                {
                    MinHeight = child.Min > 0 ? child.Min : 40
                });
            }

            var childControl = BuildNode(child, childPath, recordSpans);
            if (recordSpans && !child.Fill)
            {
                bool trackHorizontal = horizontal;
                childControl.SizeChanged += (_, e) =>
                {
                    if (_rebuilding || _dragging || _model is null) return;
                    double span = trackHorizontal ? e.NewSize.Width : e.NewSize.Height;
                    if (span >= 20.0)
                        _model.NoteSpan(childPath, span);
                };
            }

            if (horizontal)
                Grid.SetColumn(childControl, gridIndex);
            else
                Grid.SetRow(childControl, gridIndex);
            grid.Children.Add(childControl);

            if (i + 1 < count)
            {
                int splitterIndex = gridIndex + 1;
                if (horizontal)
                    grid.ColumnDefinitions.Add(new ColumnDefinition(SplitterThickness, GridUnitType.Pixel));
                else
                    grid.RowDefinitions.Add(new RowDefinition(SplitterThickness, GridUnitType.Pixel));

                var splitter = new GridSplitter
                {
                    ResizeDirection = horizontal ? GridResizeDirection.Columns : GridResizeDirection.Rows,
                    ResizeBehavior = GridResizeBehavior.PreviousAndNext
                };
                splitter.Classes.Add(horizontal ? "dock-splitter-col" : "dock-splitter-row");

                if (horizontal)
                    Grid.SetColumn(splitter, splitterIndex);
                else
                    Grid.SetRow(splitter, splitterIndex);
                grid.Children.Add(splitter);
            }
        }

        return grid;
    }

    private DockFrameControl CreateFrame(
        IReadOnlyList<string> panelIds,
        int currentIndex,
        bool isFloating,
        DockPanelDefinition? activeDef)
    {
        var frame = new DockFrameControl(
            panelIds,
            currentIndex,
            isFloating,
            activeDef,
            ResolveTitle);

        if (_contentPool.TryGetValue(frame.ActivePanelId, out var content))
        {
            frame.AdoptContent(content);
        }

        frame.TabSelected += idx => _model?.SelectTab(frame.AnchorId, idx);
        frame.CloseRequested += () => _model?.HidePanel(frame.ActivePanelId);
        frame.DragRequested += OnFrameDragRequested;
        frame.FloatingResized += (id, x, y, w, h) =>
        {
            if (_floatingWindows.TryGetValue(id, out var popup))
            {
                popup.Width = w;
                popup.Height = h;
                var localOrigin = this.PointToClient(popup.Position);
                _model?.ResizeFloatingPanel(id, localOrigin.X, localOrigin.Y, w, h);
            }
            else
            {
                _model?.ResizeFloatingPanel(id, x, y, w, h);
            }
        };

        _frames.Add(frame);
        return frame;
    }

    // ---- Krita-style live reflow drag & drop (airspace-free top-level drag window!) ----

    private void OnFrameDragRequested(DockFrameControl sourceFrame, string panelId, Point localGrab, PointerEventArgs e)
    {
        if (_model is null || string.IsNullOrEmpty(panelId))
            return;

        // Convert pointer into DockAreaControl DIPs whether sourceFrame is docked or in a floating Window.
        var screenPt = sourceFrame.PointToScreen(e.GetPosition(sourceFrame));
        var areaPt = this.PointToClient(screenPt);

        _dragging = true;
        _dragPanelId = panelId;
        _dragFromFloating = sourceFrame.IsFloating;
        _dragW = Math.Max(DockLayoutModel.MinFloatingWidth, sourceFrame.Bounds.Width);
        _dragH = Math.Max(DockLayoutModel.MinFloatingHeight, sourceFrame.Bounds.Height);
        _grabOffset = new Point(
            Math.Clamp(localGrab.X, 12, Math.Max(12, _dragW - 12)),
            Math.Clamp(localGrab.Y, 4, 18));
        _pointerInArea = areaPt;
        _dropAnchor = string.Empty;
        _dropRelation = DockDropRelation.None;
        _dropLimit = 0;

        var ownerWin = TopLevel.GetTopLevel(this) as Window;

        if (_dragFromFloating)
        {
            // Floating panel lift: close only its own floating popup so the docked tree & Vulkan HWND never rebuild.
            if (_floatingWindows.Remove(panelId, out var existingPopup))
            {
                if (existingPopup.Content is DockFrameControl existingFrame)
                {
                    existingFrame.ReleaseContent();
                    _frames.Remove(existingFrame);
                }
                existingPopup.Content = null;
                existingPopup.Close();
            }
        }
        else
        {
            var baseTree = _model.BuildTreeWithout(panelId);
            RebuildTreeAndFloating(baseTree, excludeFloatingId: panelId, recordSpans: false);
        }

        // Create a single fixed-size click-through overlay Window matching DockAreaControl bounds
        // FIRST so it stays above the native Vulkan HWND and underneath _liveDragWindow in Z-order.
        // Moving _dropPreviewBorder inside a Canvas avoids Win32 Window resize/min-track clipping!
        _dropPreviewBorder = new Border
        {
            Background = PlaceholderFillBrush,
            BorderBrush = PlaceholderBorderBrush,
            BorderThickness = new Thickness(1.5),
            CornerRadius = new CornerRadius(3),
            Opacity = 0.0,
            IsVisible = false,
            IsHitTestVisible = false
        };
        var previewCanvas = new Canvas
        {
            ClipToBounds = true,
            Background = null,
            IsHitTestVisible = false
        };
        previewCanvas.Children.Add(_dropPreviewBorder);

        double overlayW = Math.Max(1.0, Bounds.Width);
        double overlayH = Math.Max(1.0, Bounds.Height);
        _dropPreviewWindow = CreateTopLevelPopup(overlayW, overlayH, clickThrough: true);
        _dropPreviewWindow.Content = previewCanvas;
        PositionPopupInAreaCoords(_dropPreviewWindow, 0, 0);
        if (ownerWin is not null && ownerWin.IsVisible)
            _dropPreviewWindow.Show(ownerWin);
        else
            _dropPreviewWindow.Show();

        // Mount the REAL live panel inside an airspace-free click-through top-level popup!
        var def = _model.GetDefinition(panelId);
        _liveDragFrame = new DockFrameControl([panelId], 0, isFloating: true, def, ResolveTitle, isDragPreview: true)
        {
            Width = _dragW,
            Height = _dragH,
            Opacity = 0.92,
            IsHitTestVisible = false
        };
        if (_contentPool.TryGetValue(panelId, out var liveContent))
        {
            _liveDragFrame.AdoptContent(liveContent);
        }

        _liveDragWindow = CreateTopLevelPopup(_dragW, _dragH, clickThrough: true);
        _liveDragWindow.Content = _liveDragFrame;
        PositionLiveDragFrame(areaPt);

        if (ownerWin is not null && ownerWin.IsVisible)
            _liveDragWindow.Show(ownerWin);
        else
            _liveDragWindow.Show();

        e.Pointer.Capture(this);
        UpdateLiveReflow(areaPt);
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (!_dragging) return;

        var pt = e.GetPosition(this);
        _pointerInArea = pt;
        PositionLiveDragFrame(pt);
        UpdateLiveReflow(pt);
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (!_dragging) return;

        if (ReferenceEquals(e.Pointer.Captured, this))
            e.Pointer.Capture(null);

        CommitDrag();
    }

    protected override void OnPointerCaptureLost(PointerCaptureLostEventArgs e)
    {
        base.OnPointerCaptureLost(e);
        if (!_dragging) return;
        CommitDrag();
    }

    private void PositionLiveDragFrame(Point areaPt)
    {
        if (_liveDragWindow is null) return;
        PositionPopupInAreaCoords(_liveDragWindow, areaPt.X - _grabOffset.X, areaPt.Y - _grabOffset.Y);
    }

    private void UpdateLiveReflow(Point pt)
    {
        if (_model is null) return;

        double areaW = Bounds.Width;
        double areaH = Bounds.Height;
        string nextAnchor = string.Empty;
        DockDropRelation nextRelation = DockDropRelation.None;
        double nextLimit = 0;
        Rect nextPreviewRect = default;

        // Outside MainWindow dock bounds -> free float (supports dragging onto a 2nd monitor!).
        bool insideArea = pt.X >= 0 && pt.Y >= 0 && pt.X <= areaW && pt.Y <= areaH;
        if (insideArea && (pt.X < EdgeBand || pt.X > areaW - EdgeBand))
        {
            nextAnchor = string.Empty;
            nextRelation = pt.X < EdgeBand ? DockDropRelation.Left : DockDropRelation.Right;
            nextLimit = 0;
            double span = EdgeSpan(nextRelation);
            nextPreviewRect = nextRelation == DockDropRelation.Left
                ? new Rect(0, 0, span, areaH)
                : new Rect(Math.Max(0, areaW - span), 0, span, areaH);
        }
        else if (insideArea)
        {
            var under = FindDockedFrameAt(pt);
            if (under is not null)
            {
                nextRelation = ComputeZoneFor(under, pt);
                if (nextRelation != DockDropRelation.None)
                {
                    nextAnchor = under.ActivePanelId;
                    nextLimit = nextRelation is DockDropRelation.Left or DockDropRelation.Right
                        ? under.Bounds.Width
                        : under.Bounds.Height;
                    var o = under.TranslatePoint(new Point(0, 0), this);
                    if (o is not null)
                    {
                        var frameRect = new Rect(o.Value, under.Bounds.Size);
                        nextPreviewRect = ComputePreviewRect(frameRect, nextRelation, nextAnchor);
                    }
                }
            }
        }

        bool targetChanged = !string.Equals(nextAnchor, _dropAnchor, StringComparison.Ordinal) ||
                             nextRelation != _dropRelation;

        if (!targetChanged)
            return;

        _dropAnchor = nextAnchor;
        _dropRelation = nextRelation;
        _dropLimit = nextLimit;

        if (nextRelation != DockDropRelation.None && nextPreviewRect.Width > 1 && nextPreviewRect.Height > 1)
        {
            nextPreviewRect = ClampAndInsetPreviewRect(nextPreviewRect, areaW, areaH);
            if (!_previewHasRect || _previewCurrentOpacity < 0.05)
            {
                _previewStartRect = InitialAnimatedRect(nextPreviewRect, nextRelation);
                _previewCurrentRect = _previewStartRect;
            }
            else
            {
                _previewStartRect = _previewCurrentRect;
            }

            _previewTargetRect = nextPreviewRect;
            _previewStartOpacity = _previewCurrentOpacity;
            _previewTargetOpacity = 1.0;
            _previewTargetVisible = true;
            _previewHasRect = true;
            _liveDragFrame?.SetBorderHighlight(true);
            ApplyPreviewBorder(_previewCurrentRect, _previewCurrentOpacity, visible: true);
            StartReflowAnimation();
        }
        else
        {
            _liveDragFrame?.SetBorderHighlight(false);
            if (_previewHasRect && _previewCurrentOpacity > 0.01)
            {
                _previewStartRect = _previewCurrentRect;
                _previewTargetRect = _previewCurrentRect;
                _previewStartOpacity = _previewCurrentOpacity;
                _previewTargetOpacity = 0.0;
                _previewTargetVisible = false;
                StartReflowAnimation();
            }
        }
    }

    private Rect ComputePreviewRect(Rect frameRect, DockDropRelation relation, string anchorId)
    {
        switch (relation)
        {
            case DockDropRelation.Center:
                return frameRect;
            case DockDropRelation.Left:
            {
                double w = PreviewSplitSpan(relation, anchorId, frameRect.Width);
                return new Rect(frameRect.X, frameRect.Y, w, frameRect.Height);
            }
            case DockDropRelation.Right:
            {
                double w = PreviewSplitSpan(relation, anchorId, frameRect.Width);
                return new Rect(frameRect.Right - w, frameRect.Y, w, frameRect.Height);
            }
            case DockDropRelation.Top:
            {
                double h = PreviewSplitSpan(relation, anchorId, frameRect.Height);
                return new Rect(frameRect.X, frameRect.Y, frameRect.Width, h);
            }
            case DockDropRelation.Bottom:
            {
                double h = PreviewSplitSpan(relation, anchorId, frameRect.Height);
                return new Rect(frameRect.X, frameRect.Bottom - h, frameRect.Width, h);
            }
            default:
                return default;
        }
    }

    private double PreviewSplitSpan(DockDropRelation relation, string anchorId, double frameExtent)
    {
        double asked = SpanFor(relation, anchorId);
        double desired = asked > 0 ? asked : frameExtent * 0.5;
        double maxSpan = Math.Max(DockLayoutModel.MinSpan, frameExtent * 0.5);
        return Math.Clamp(desired, Math.Min(DockLayoutModel.MinSpan, frameExtent), maxSpan);
    }

    private static Rect InitialAnimatedRect(Rect target, DockDropRelation relation)
    {
        const double seed = 24.0;
        return relation switch
        {
            DockDropRelation.Left => new Rect(target.X, target.Y, Math.Min(seed, target.Width), target.Height),
            DockDropRelation.Right => new Rect(target.Right - Math.Min(seed, target.Width), target.Y, Math.Min(seed, target.Width), target.Height),
            DockDropRelation.Top => new Rect(target.X, target.Y, target.Width, Math.Min(seed, target.Height)),
            DockDropRelation.Bottom => new Rect(target.X, target.Bottom - Math.Min(seed, target.Height), target.Width, Math.Min(seed, target.Height)),
            DockDropRelation.Center => target.Width > 16 && target.Height > 16 ? target.Deflate(6) : target,
            _ => target
        };
    }

    private void StartReflowAnimation()
    {
        if (_dropPreviewWindow is null || _dropPreviewBorder is null)
            return;

        _reflowClock.Restart();
        if (_reflowTimer is null)
        {
            _reflowTimer = new Avalonia.Threading.DispatcherTimer(
                TimeSpan.FromMilliseconds(8),
                Avalonia.Threading.DispatcherPriority.Render,
                OnReflowTick);
        }
        _reflowTimer.Start();
    }

    private void StopReflowAnimation()
    {
        _reflowTimer?.Stop();
    }

    private static Rect ClampAndInsetPreviewRect(Rect rect, double areaW, double areaH)
    {
        const double inset = 2.0;
        double x = rect.X + inset;
        double y = rect.Y + inset;
        double right = rect.Right - inset;
        double bottom = rect.Bottom - inset;

        x = Math.Clamp(x, inset, Math.Max(inset, areaW - inset));
        y = Math.Clamp(y, inset, Math.Max(inset, areaH - inset));
        right = Math.Clamp(right, x + 2.0, Math.Max(x + 2.0, areaW - inset));
        bottom = Math.Clamp(bottom, y + 2.0, Math.Max(y + 2.0, areaH - inset));

        return new Rect(x, y, Math.Max(2.0, right - x), Math.Max(2.0, bottom - y));
    }

    private void ApplyPreviewBorder(Rect rect, double opacity, bool visible)
    {
        if (_dropPreviewBorder is null) return;
        Canvas.SetLeft(_dropPreviewBorder, Math.Round(rect.X));
        Canvas.SetTop(_dropPreviewBorder, Math.Round(rect.Y));
        _dropPreviewBorder.Width = Math.Max(2.0, Math.Round(rect.Width));
        _dropPreviewBorder.Height = Math.Max(2.0, Math.Round(rect.Height));
        _dropPreviewBorder.Opacity = opacity;
        _dropPreviewBorder.IsVisible = visible;
    }

    private void OnReflowTick(object? sender, EventArgs e)
    {
        if (!_dragging || _dropPreviewBorder is null)
        {
            StopReflowAnimation();
            return;
        }

        double t = Math.Clamp(_reflowClock.Elapsed.TotalMilliseconds / ReflowDurationMs, 0.0, 1.0);
        // Smooth cubic ease-out gliding the drop-zone overlay without touching the native Vulkan HWND.
        double eased = 1.0 - Math.Pow(1.0 - t, 3.0);

        double x = _previewStartRect.X + (_previewTargetRect.X - _previewStartRect.X) * eased;
        double y = _previewStartRect.Y + (_previewTargetRect.Y - _previewStartRect.Y) * eased;
        double w = Math.Max(2.0, _previewStartRect.Width + (_previewTargetRect.Width - _previewStartRect.Width) * eased);
        double h = Math.Max(2.0, _previewStartRect.Height + (_previewTargetRect.Height - _previewStartRect.Height) * eased);
        double opacity = _previewStartOpacity + (_previewTargetOpacity - _previewStartOpacity) * eased;

        _previewCurrentRect = new Rect(x, y, w, h);
        _previewCurrentOpacity = opacity;

        bool keepVisible = _previewTargetVisible || opacity > 0.01;
        ApplyPreviewBorder(_previewCurrentRect, opacity, visible: keepVisible);

        if (t >= 1.0)
        {
            if (!_previewTargetVisible)
            {
                _previewHasRect = false;
                _dropPreviewBorder.IsVisible = false;
            }
            StopReflowAnimation();
        }
    }

    private void CommitDrag()
    {
        if (!_dragging || _model is null)
            return;

        string id = _dragPanelId;
        string anchor = _dropAnchor;
        var relation = _dropRelation;
        double span = SpanFor(relation, anchor);
        double limit = _dropLimit;
        double x = _pointerInArea.X - _grabOffset.X;
        double y = _pointerInArea.Y - _grabOffset.Y;
        double w = _dragW;
        double h = _dragH;

        CleanupDragState();

        if (string.IsNullOrEmpty(id))
        {
            Rebuild();
            return;
        }

        bool mutated;
        if (!string.IsNullOrEmpty(anchor) && relation != DockDropRelation.None)
        {
            mutated = _model.DockPanel(id, anchor, relation, span, limit);
        }
        else if (relation != DockDropRelation.None)
        {
            mutated = _model.DockAtEdge(id, relation, EdgeSpan(relation));
        }
        else
        {
            mutated = _model.FloatPanel(id, Math.Max(0, x), Math.Max(0, y), w, h);
        }

        if (!mutated)
            Rebuild();
    }

    private void CleanupDragState()
    {
        if (_liveDragFrame is not null)
        {
            _liveDragFrame.ReleaseContent();
            _liveDragFrame = null;
        }
        if (_liveDragWindow is not null)
        {
            _liveDragWindow.Content = null;
            _liveDragWindow.Close();
            _liveDragWindow = null;
        }

        if (_dropPreviewWindow is not null)
        {
            _dropPreviewWindow.Content = null;
            _dropPreviewWindow.Close();
            _dropPreviewWindow = null;
        }
        _dropPreviewBorder = null;

        StopReflowAnimation();
        _tabMergeIndicator.IsVisible = false;
        _previewHasRect = false;
        _previewTargetVisible = false;
        _previewCurrentOpacity = 0.0;
        _dragging = false;
        _dragPanelId = string.Empty;
        _dropAnchor = string.Empty;
        _dropRelation = DockDropRelation.None;
        _dropLimit = 0;
    }

    private void ShowTabMergeRect(Rect rect)
    {
        if (rect.Width <= 1 || rect.Height <= 1)
        {
            _tabMergeIndicator.IsVisible = false;
            return;
        }
        Canvas.SetLeft(_tabMergeIndicator, rect.X);
        Canvas.SetTop(_tabMergeIndicator, rect.Y);
        _tabMergeIndicator.Width = rect.Width;
        _tabMergeIndicator.Height = rect.Height;
        _tabMergeIndicator.IsVisible = true;
    }

    private DockFrameControl? FindDockedFrameAt(Point areaPt)
    {
        for (int i = _frames.Count - 1; i >= 0; i--)
        {
            var f = _frames[i];
            if (!f.IsVisible || f.IsFloating) continue;
            var origin = f.TranslatePoint(new Point(0, 0), this);
            if (origin is null) continue;
            var rect = new Rect(origin.Value, f.Bounds.Size);
            if (rect.Contains(areaPt))
                return f;
        }
        return null;
    }

    private DockDropRelation ComputeZoneFor(DockFrameControl frame, Point areaPt)
    {
        var origin = frame.TranslatePoint(new Point(0, 0), this);
        if (origin is null) return DockDropRelation.None;

        double lx = areaPt.X - origin.Value.X;
        double ly = areaPt.Y - origin.Value.Y;
        double w = frame.Bounds.Width;
        double h = frame.Bounds.Height;
        if (w <= 0 || h <= 0) return DockDropRelation.None;

        var def = _model?.GetDefinition(frame.ActivePanelId);
        bool dockable = def?.Dockable != false;

        double band = Math.Max(28.0, Math.Min(w, h) * 0.25);
        bool inside = lx >= band && lx <= w - band && ly >= band && ly <= h - band;
        if (inside)
            return dockable ? DockDropRelation.Center : DockDropRelation.None;

        double dLeft = lx;
        double dRight = w - lx;
        double dTop = ly;
        double dBottom = h - ly;

        var side = DockDropRelation.Left;
        double best = dLeft;
        if (dRight < best) { best = dRight; side = DockDropRelation.Right; }
        if (dTop < best) { best = dTop; side = DockDropRelation.Top; }
        if (dBottom < best) { side = DockDropRelation.Bottom; }

        bool horizontal = side is DockDropRelation.Left or DockDropRelation.Right;
        double along = horizontal ? w : h;
        double across = horizontal ? h : w;
        if (along < 2 * DockLayoutModel.MinSpan || across < DockLayoutModel.MinSpan)
            return DockDropRelation.None;

        return side;
    }

    private double SpanFor(DockDropRelation relation, string? anchorId = null)
    {
        bool horizontal = relation is DockDropRelation.Left or DockDropRelation.Right;
        if (_dragFromFloating)
            return horizontal ? _dragW : _dragH;

        if (!string.IsNullOrEmpty(anchorId) && _model?.IsMainSurface(anchorId) == true)
        {
            return horizontal
                ? Math.Clamp(_dragW, DockLayoutModel.MinSpan, 280.0)
                : Math.Clamp(_dragH, DockLayoutModel.MinSpan, 240.0);
        }

        return 0.0;
    }

    private double EdgeSpan(DockDropRelation relation)
    {
        bool horizontal = relation is DockDropRelation.Left or DockDropRelation.Right;
        double asked = SpanFor(relation);
        double desired = asked > 0 ? asked : (horizontal ? 230.0 : 200.0);
        double maxHalf = (horizontal ? Bounds.Width : Bounds.Height) * 0.5;
        return Math.Max(DockLayoutModel.MinSpan, Math.Min(desired, Math.Max(DockLayoutModel.MinSpan, maxHalf)));
    }

    private static int[] AppendPath(int[] path, int next)
    {
        var copy = new int[path.Length + 1];
        Array.Copy(path, copy, path.Length);
        copy[path.Length] = next;
        return copy;
    }
}
