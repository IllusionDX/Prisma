using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Media;

namespace Prisma.App.Controls;

/// <summary>
/// Custom theme-aware Studio titlebar replacing the default Win32 caption bar on all Prisma windows.
/// Preserves native resize borders, drop shadows, Aero Snap, drag-to-move, and double-click maximize.
/// </summary>
public partial class StudioTitleBar : UserControl
{
    public static readonly StyledProperty<string?> TitleProperty =
        AvaloniaProperty.Register<StudioTitleBar, string?>(nameof(Title));

    public static readonly StyledProperty<bool> ShowMinimizeProperty =
        AvaloniaProperty.Register<StudioTitleBar, bool>(nameof(ShowMinimize), false);

    public static readonly StyledProperty<bool> ShowMaximizeProperty =
        AvaloniaProperty.Register<StudioTitleBar, bool>(nameof(ShowMaximize), false);

    public static readonly StyledProperty<bool> ShowAppBadgeProperty =
        AvaloniaProperty.Register<StudioTitleBar, bool>(nameof(ShowAppBadge), false);

    private static readonly Geometry MaximizeGeo = Geometry.Parse("M 0.5,0.5 L 8.5,0.5 L 8.5,8.5 L 0.5,8.5 Z");
    private static readonly Geometry RestoreGeo = Geometry.Parse("M 0.5,2.5 L 6.5,2.5 L 6.5,8.5 L 0.5,8.5 Z M 2.5,2.5 L 2.5,0.5 L 8.5,0.5 L 8.5,6.5 L 6.5,6.5");

    private Window? _hostWindow;

    public string? Title
    {
        get => GetValue(TitleProperty);
        set => SetValue(TitleProperty, value);
    }

    public bool ShowMinimize
    {
        get => GetValue(ShowMinimizeProperty);
        set => SetValue(ShowMinimizeProperty, value);
    }

    public bool ShowMaximize
    {
        get => GetValue(ShowMaximizeProperty);
        set => SetValue(ShowMaximizeProperty, value);
    }

    public bool ShowAppBadge
    {
        get => GetValue(ShowAppBadgeProperty);
        set => SetValue(ShowAppBadgeProperty, value);
    }

    public StudioTitleBar()
    {
        InitializeComponent();
        SyncVisuals();
    }

    protected override void OnPropertyChanged(AvaloniaPropertyChangedEventArgs change)
    {
        base.OnPropertyChanged(change);
        if (change.Property == TitleProperty ||
            change.Property == ShowMinimizeProperty ||
            change.Property == ShowMaximizeProperty ||
            change.Property == ShowAppBadgeProperty)
        {
            SyncVisuals();
        }
    }

    private void SyncVisuals()
    {
        if (TitleBlock is not null)
            TitleBlock.Text = Title ?? _hostWindow?.Title ?? string.Empty;
        if (MinButton is not null)
            MinButton.IsVisible = ShowMinimize;
        if (MaxButton is not null)
            MaxButton.IsVisible = ShowMaximize;
        if (AppBadge is not null)
            AppBadge.IsVisible = ShowAppBadge;
    }

    protected override void OnAttachedToVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnAttachedToVisualTree(e);
        if (_hostWindow is not null)
            _hostWindow.PropertyChanged -= OnHostWindowPropertyChanged;

        _hostWindow = TopLevel.GetTopLevel(this) as Window;
        if (_hostWindow is not null)
        {
            _hostWindow.PropertyChanged += OnHostWindowPropertyChanged;
            Prisma.App.Theme.ThemeManager.ApplyWindowFrame(_hostWindow);
            UpdateMaximizeState(_hostWindow);
            SyncVisuals();
        }
    }

    protected override void OnDetachedFromVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnDetachedFromVisualTree(e);
        if (_hostWindow is not null)
        {
            _hostWindow.PropertyChanged -= OnHostWindowPropertyChanged;
            _hostWindow = null;
        }
    }

    private void OnHostWindowPropertyChanged(object? sender, AvaloniaPropertyChangedEventArgs e)
    {
        if (sender is not Window win) return;
        if (e.Property == Window.WindowStateProperty || e.Property == Window.OffScreenMarginProperty)
            UpdateMaximizeState(win);
        else if (e.Property == Window.TitleProperty && string.IsNullOrEmpty(Title))
            SyncVisuals();
    }

    private void UpdateMaximizeState(Window win)
    {
        bool maximized = win.WindowState == WindowState.Maximized;
        if (MaxGlyph is not null)
            MaxGlyph.Data = maximized ? RestoreGeo : MaximizeGeo;
        // Prevent Windows maximized border overhang from clipping titlebar & status bar.
        win.Padding = maximized ? win.OffScreenMargin : default;
    }

    private void OnTitlePointerPressed(object? sender, PointerPressedEventArgs e)
    {
        if (_hostWindow is null) return;
        if (e.GetCurrentPoint(this).Properties.IsLeftButtonPressed)
            _hostWindow.BeginMoveDrag(e);
    }

    private void OnTitleDoubleTapped(object? sender, TappedEventArgs e)
    {
        if (_hostWindow is null || !ShowMaximize || !_hostWindow.CanResize) return;
        _hostWindow.WindowState = _hostWindow.WindowState == WindowState.Maximized
            ? WindowState.Normal
            : WindowState.Maximized;
    }

    private void OnMinimizeClick(object? sender, RoutedEventArgs e)
    {
        if (_hostWindow is not null)
            _hostWindow.WindowState = WindowState.Minimized;
    }

    private void OnMaximizeClick(object? sender, RoutedEventArgs e)
    {
        if (_hostWindow is null || !_hostWindow.CanResize) return;
        _hostWindow.WindowState = _hostWindow.WindowState == WindowState.Maximized
            ? WindowState.Normal
            : WindowState.Maximized;
    }

    private void OnCloseClick(object? sender, RoutedEventArgs e)
    {
        _hostWindow?.Close();
    }
}
