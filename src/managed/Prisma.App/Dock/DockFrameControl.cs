using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Layout;
using Avalonia.Media;
using Prisma.Presentation.Dock;

namespace Prisma.App.Dock;

/// <summary>
/// Studio-compact 22px dock frame:
/// - Docked: clean header bar with title (or compact tabs) and zero clutter buttons.
///   Drag the header or any tab to tear off / reflow / float.
/// - Floating: subtle shadow, slim 7px close button, and live border/corner resize handles.
/// </summary>
public sealed class DockFrameControl : Panel
{
    private const double HeaderHeight = 22.0;
    private const double DragThreshold = 5.0;
    private const double ResizeGrip = 5.0;

    private static readonly IBrush PanelBg = new SolidColorBrush(Color.Parse("#1E1E1E"));
    private static readonly IBrush HeaderBg = new SolidColorBrush(Color.Parse("#242424"));
    private static readonly IBrush TabHoverBg = new SolidColorBrush(Color.Parse("#2D2D2D"));
    private static readonly IBrush Hairline = new SolidColorBrush(Color.Parse("#2C2C2C"));
    private static readonly IBrush FloatingBorderBrush = new SolidColorBrush(Color.Parse("#3D3D3D"));
    private static readonly IBrush AccentBrush = new SolidColorBrush(Color.Parse("#5B8DD6"));
    private static readonly IBrush ActiveTextBrush = new SolidColorBrush(Color.Parse("#DCDCDC"));
    private static readonly IBrush InactiveTextBrush = new SolidColorBrush(Color.Parse("#9A9A9A"));
    private static readonly IBrush CloseIconBrush = new SolidColorBrush(Color.Parse("#A0A0A0"));
    private static readonly BoxShadows FloatingShadow = new(new BoxShadow
    {
        OffsetX = 0,
        OffsetY = 6,
        Blur = 18,
        Spread = 0,
        Color = Color.FromArgb(150, 0, 0, 0)
    });

    private static readonly Cursor SizeWeCursor = new(StandardCursorType.SizeWestEast);
    private static readonly Cursor SizeNsCursor = new(StandardCursorType.SizeNorthSouth);
    private static readonly Cursor SizeNwSeCursor = new(StandardCursorType.BottomRightCorner);

    private readonly Border _outerBorder;
    private readonly Border _contentHost;
    private readonly List<(string PanelId, TextBlock Label)> _titleLabels = [];

    private bool _pointerDownOnHeader;
    private bool _dragDispatched;
    private int _pressedTabIndex = -1;
    private string _dragPanelId = string.Empty;
    private Point _pressPoint;

    private enum ResizeMode { None, Right, Bottom, BottomRight }
    private ResizeMode _resizeMode = ResizeMode.None;
    private Point _resizeStartPointer;
    private double _resizeStartW;
    private double _resizeStartH;

    public string AnchorId { get; }
    public string ActivePanelId { get; }
    public IReadOnlyList<string> PanelIds { get; }
    public int CurrentIndex { get; }
    public bool IsFloating { get; }
    public bool Frameless { get; }
    public bool Draggable { get; }

    public event Action<int>? TabSelected;
    public event Action? CloseRequested;
    public event Action<DockFrameControl, string, Point, PointerEventArgs>? DragRequested;
    public event Action<string, double, double, double, double>? FloatingResized;
    public event Action<DockFrameControl>? FloatingActivated;

    public DockFrameControl(
        IReadOnlyList<string> panelIds,
        int currentIndex,
        bool isFloating,
        DockPanelDefinition? activeDef,
        Func<string, string> titleResolver,
        bool isDragPreview = false)
    {
        PanelIds = panelIds;
        CurrentIndex = panelIds.Count == 0 ? 0 : Math.Clamp(currentIndex, 0, panelIds.Count - 1);
        AnchorId = panelIds.Count > 0 ? panelIds[0] : string.Empty;
        ActivePanelId = panelIds.Count > 0 ? panelIds[CurrentIndex] : string.Empty;
        IsFloating = isFloating;
        Frameless = !isFloating && activeDef?.Frameless == true;
        Draggable = !isDragPreview && (isFloating || activeDef?.Dockable != false);

        _contentHost = new Border
        {
            Background = Frameless ? Brushes.Transparent : PanelBg,
            ClipToBounds = true
        };

        if (Frameless)
        {
            _outerBorder = new Border
            {
                Background = Brushes.Transparent,
                ClipToBounds = true,
                Child = _contentHost
            };
            Children.Add(_outerBorder);
            return;
        }

        var rootDock = new DockPanel { LastChildFill = true };

        var header = BuildHeader(activeDef, titleResolver, showCloseButton: isFloating && !isDragPreview);
        DockPanel.SetDock(header, Avalonia.Controls.Dock.Top);
        rootDock.Children.Add(header);
        rootDock.Children.Add(_contentHost);

        _outerBorder = new Border
        {
            Background = PanelBg,
            BorderBrush = isFloating ? FloatingBorderBrush : Brushes.Transparent,
            BorderThickness = isFloating ? new Thickness(1) : new Thickness(0),
            CornerRadius = isFloating ? new CornerRadius(3) : new CornerRadius(0),
            BoxShadow = isFloating ? FloatingShadow : default,
            ClipToBounds = true,
            Child = rootDock
        };

        Children.Add(_outerBorder);

        if (isFloating && !isDragPreview)
        {
            AddFloatingResizeHandles();
        }
    }

    public void SetBorderHighlight(bool active)
    {
        if (!IsFloating) return;
        _outerBorder.BorderBrush = active ? AccentBrush : FloatingBorderBrush;
    }

    public void AdoptContent(Control? control)
    {
        if (ReferenceEquals(_contentHost.Child, control))
            return;
        _contentHost.Child = control;
    }

    public void ReleaseContent()
    {
        _contentHost.Child = null;
    }

    public void UpdateTitles(Func<string, string> titleResolver)
    {
        foreach (var (panelId, label) in _titleLabels)
        {
            string next = titleResolver(panelId);
            if (!string.Equals(label.Text, next, StringComparison.Ordinal))
                label.Text = next;
        }
    }

    private Border BuildHeader(
        DockPanelDefinition? activeDef,
        Func<string, string> titleResolver,
        bool showCloseButton)
    {
        var headerDock = new DockPanel { LastChildFill = true };

        // Subtle 7px close button ONLY when the panel is floating.
        if (showCloseButton && activeDef?.Closable != false)
        {
            var closeBtn = CreateCompactCloseButton();
            closeBtn.Margin = new Thickness(2, 0, 4, 0);
            closeBtn.VerticalAlignment = VerticalAlignment.Center;
            closeBtn.Click += (_, _) => CloseRequested?.Invoke();
            DockPanel.SetDock(closeBtn, Avalonia.Controls.Dock.Right);
            headerDock.Children.Add(closeBtn);
        }

        if (PanelIds.Count <= 1)
        {
            var label = new TextBlock
            {
                Text = titleResolver(ActivePanelId),
                FontSize = 10.5,
                FontWeight = FontWeight.Medium,
                Foreground = InactiveTextBrush,
                VerticalAlignment = VerticalAlignment.Center,
                TextTrimming = TextTrimming.CharacterEllipsis,
                Margin = new Thickness(7, 0, 6, 0)
            };
            _titleLabels.Add((ActivePanelId, label));
            headerDock.Children.Add(label);
        }
        else
        {
            var tabStrip = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 0,
                VerticalAlignment = VerticalAlignment.Stretch
            };

            for (int i = 0; i < PanelIds.Count; i++)
            {
                int tabIdx = i;
                string pid = PanelIds[i];
                bool isActive = i == CurrentIndex;

                var label = new TextBlock
                {
                    Text = titleResolver(pid),
                    FontSize = 10.5,
                    FontWeight = isActive ? FontWeight.Medium : FontWeight.Normal,
                    Foreground = isActive ? ActiveTextBrush : InactiveTextBrush,
                    VerticalAlignment = VerticalAlignment.Center,
                    MaxWidth = 118,
                    TextTrimming = TextTrimming.CharacterEllipsis
                };
                _titleLabels.Add((pid, label));

                var tabBorder = new Border
                {
                    Background = isActive ? PanelBg : HeaderBg,
                    BorderBrush = Hairline,
                    BorderThickness = new Thickness(0, 0, 1, 0),
                    Padding = new Thickness(8, 0, 8, 0),
                    Child = new Grid
                    {
                        Children =
                        {
                            new Border
                            {
                                Height = 2.0,
                                VerticalAlignment = VerticalAlignment.Bottom,
                                Margin = new Thickness(-8, 0, -8, 0),
                                Background = isActive ? AccentBrush : Brushes.Transparent
                            },
                            label
                        }
                    }
                };

                tabBorder.PointerEntered += (_, _) =>
                {
                    if (!isActive) tabBorder.Background = TabHoverBg;
                };
                tabBorder.PointerExited += (_, _) =>
                {
                    if (!isActive) tabBorder.Background = HeaderBg;
                };

                tabBorder.PointerPressed += (_, e) =>
                {
                    if (!e.GetCurrentPoint(tabBorder).Properties.IsLeftButtonPressed)
                        return;

                    BeginHeaderDragCandidate(pid, e, tabIdx);
                    e.Handled = true;
                };
                tabBorder.PointerMoved += (_, e) => CheckDragThreshold(e);
                tabBorder.PointerReleased += (_, e) =>
                {
                    CompleteHeaderPointerRelease(e);
                    e.Handled = true;
                };

                tabStrip.Children.Add(tabBorder);
            }

            headerDock.Children.Add(tabStrip);
        }

        var headerBorder = new Border
        {
            Height = HeaderHeight,
            Background = HeaderBg,
            BorderBrush = Hairline,
            BorderThickness = new Thickness(0, 0, 0, 1),
            Child = headerDock
        };

        headerBorder.PointerPressed += (_, e) =>
        {
            if (!e.GetCurrentPoint(headerBorder).Properties.IsLeftButtonPressed)
                return;
            if (e.Source is Button)
                return;
            if (IsFloating)
                FloatingActivated?.Invoke(this);

            BeginHeaderDragCandidate(ActivePanelId, e, -1);
            e.Handled = true;
        };
        headerBorder.PointerMoved += (_, e) => CheckDragThreshold(e);
        headerBorder.PointerReleased += (_, e) =>
        {
            CompleteHeaderPointerRelease(e);
            e.Handled = true;
        };

        return headerBorder;
    }

    private void BeginHeaderDragCandidate(string panelId, PointerPressedEventArgs e, int tabIndex)
    {
        if (!Draggable || string.IsNullOrEmpty(panelId))
            return;

        _pointerDownOnHeader = true;
        _dragDispatched = false;
        _pressedTabIndex = tabIndex;
        _dragPanelId = panelId;
        _pressPoint = e.GetPosition(this);
        e.Pointer.Capture(this);
    }

    private void CheckDragThreshold(PointerEventArgs e)
    {
        if (!_pointerDownOnHeader || _dragDispatched)
            return;

        var pos = e.GetPosition(this);
        double dx = pos.X - _pressPoint.X;
        double dy = pos.Y - _pressPoint.Y;
        if (dx * dx + dy * dy < DragThreshold * DragThreshold)
            return;

        _dragDispatched = true;
        _pointerDownOnHeader = false;
        _pressedTabIndex = -1;
        // Hand off pointer capture to DockAreaControl so live reflow can rebuild frames seamlessly.
        DragRequested?.Invoke(this, _dragPanelId, _pressPoint, e);
    }

    private void CompleteHeaderPointerRelease(PointerReleasedEventArgs e)
    {
        if (!_pointerDownOnHeader)
            return;

        bool startedDrag = _dragDispatched;
        int clickedTab = _pressedTabIndex;
        _pointerDownOnHeader = false;
        _dragDispatched = false;
        _pressedTabIndex = -1;

        if (ReferenceEquals(e.Pointer.Captured, this))
            e.Pointer.Capture(null);

        if (!startedDrag && clickedTab >= 0 && clickedTab != CurrentIndex)
        {
            TabSelected?.Invoke(clickedTab);
        }
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (_pointerDownOnHeader)
        {
            CheckDragThreshold(e);
            return;
        }
        if (_resizeMode != ResizeMode.None)
        {
            UpdateFloatingResize(e);
        }
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (_pointerDownOnHeader)
        {
            CompleteHeaderPointerRelease(e);
            return;
        }
        if (_resizeMode != ResizeMode.None)
        {
            _resizeMode = ResizeMode.None;
            if (ReferenceEquals(e.Pointer.Captured, this))
                e.Pointer.Capture(null);
        }
    }

    protected override void OnPointerCaptureLost(PointerCaptureLostEventArgs e)
    {
        base.OnPointerCaptureLost(e);
        _pointerDownOnHeader = false;
        _pressedTabIndex = -1;
        _resizeMode = ResizeMode.None;
    }

    private void AddFloatingResizeHandles()
    {
        var rightGrip = new Border
        {
            Width = ResizeGrip,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Stretch,
            Margin = new Thickness(0, HeaderHeight, 0, ResizeGrip),
            Background = Brushes.Transparent,
            Cursor = SizeWeCursor
        };
        rightGrip.PointerPressed += (_, e) => BeginFloatingResize(ResizeMode.Right, e);

        var bottomGrip = new Border
        {
            Height = ResizeGrip,
            HorizontalAlignment = HorizontalAlignment.Stretch,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, ResizeGrip, 0),
            Background = Brushes.Transparent,
            Cursor = SizeNsCursor
        };
        bottomGrip.PointerPressed += (_, e) => BeginFloatingResize(ResizeMode.Bottom, e);

        var cornerGrip = new Border
        {
            Width = 10,
            Height = 10,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Bottom,
            Background = Brushes.Transparent,
            Cursor = SizeNwSeCursor
        };
        cornerGrip.PointerPressed += (_, e) => BeginFloatingResize(ResizeMode.BottomRight, e);

        Children.Add(rightGrip);
        Children.Add(bottomGrip);
        Children.Add(cornerGrip);
    }

    private void BeginFloatingResize(ResizeMode mode, PointerPressedEventArgs e)
    {
        if (!IsFloating || !e.GetCurrentPoint(this).Properties.IsLeftButtonPressed)
            return;

        FloatingActivated?.Invoke(this);
        _resizeMode = mode;
        _resizeStartPointer = e.GetPosition(Parent as Visual ?? this);
        _resizeStartW = Bounds.Width > 0 ? Bounds.Width : Width;
        _resizeStartH = Bounds.Height > 0 ? Bounds.Height : Height;
        e.Pointer.Capture(this);
        e.Handled = true;
    }

    private void UpdateFloatingResize(PointerEventArgs e)
    {
        var parent = Parent as Visual;
        var pt = e.GetPosition(parent ?? this);
        double dx = pt.X - _resizeStartPointer.X;
        double dy = pt.Y - _resizeStartPointer.Y;

        double w = _resizeStartW;
        double h = _resizeStartH;
        if (_resizeMode is ResizeMode.Right or ResizeMode.BottomRight)
            w = Math.Max(DockLayoutModel.MinFloatingWidth, Math.Round(_resizeStartW + dx));
        if (_resizeMode is ResizeMode.Bottom or ResizeMode.BottomRight)
            h = Math.Max(DockLayoutModel.MinFloatingHeight, Math.Round(_resizeStartH + dy));

        Width = w;
        Height = h;
        double x = Canvas.GetLeft(this);
        double y = Canvas.GetTop(this);
        FloatingResized?.Invoke(ActivePanelId, double.IsNaN(x) ? 0 : x, double.IsNaN(y) ? 0 : y, w, h);
    }

    private static Button CreateCompactCloseButton()
    {
        var icon = new Avalonia.Controls.Shapes.Path
        {
            Data = Geometry.Parse("M1,1 L7,7 M7,1 L1,7"),
            Stroke = CloseIconBrush,
            StrokeThickness = 1.15,
            StrokeLineCap = PenLineCap.Round,
            Width = 7,
            Height = 7,
            Stretch = Stretch.Uniform,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };

        var btn = new Button
        {
            Classes = { "dock-hdr-btn" },
            Width = 15,
            Height = 15,
            Content = icon
        };
        ToolTip.SetTip(btn, "Hide panel");
        return btn;
    }
}
