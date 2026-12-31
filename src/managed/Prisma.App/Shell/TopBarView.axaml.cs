using System.Collections.Specialized;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Media;
using Avalonia.VisualTree;
using Prisma.Application.Ports;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Shell;

public partial class TopBarView : UserControl
{
    private static readonly Geometry MaximizeGeo = Geometry.Parse("M 0.5,0.5 L 8.5,0.5 L 8.5,8.5 L 0.5,8.5 Z");
    private static readonly Geometry RestoreGeo = Geometry.Parse("M 0.5,2.5 L 6.5,2.5 L 6.5,8.5 L 0.5,8.5 Z M 2.5,2.5 L 2.5,0.5 L 8.5,0.5 L 8.5,6.5 L 6.5,6.5");

    private WorkspaceViewModel? _vm;
    private Window? _hostWindow;

    public TopBarView()
    {
        InitializeComponent();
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
        if (sender is Window win &&
            (e.Property == Window.WindowStateProperty || e.Property == Window.OffScreenMarginProperty))
        {
            UpdateMaximizeState(win);
        }
    }

    private void UpdateMaximizeState(Window win)
    {
        bool maximized = win.WindowState == WindowState.Maximized;
        if (MaxGlyph is not null)
            MaxGlyph.Data = maximized ? RestoreGeo : MaximizeGeo;
        win.Padding = maximized ? win.OffScreenMargin : default;
    }

    private static bool IsInteractiveOrigin(object? source)
    {
        for (Visual? v = source as Visual; v is not null; v = v.GetVisualParent())
        {
            if (v is Button or MenuItem or Menu or TextBox or Slider or ComboBox or Controls.ScrubBar)
                return true;
        }
        return false;
    }

    private void OnBarPointerPressed(object? sender, PointerPressedEventArgs e)
    {
        if (_hostWindow is null || IsInteractiveOrigin(e.Source)) return;
        if (e.GetCurrentPoint(this).Properties.IsLeftButtonPressed)
            _hostWindow.BeginMoveDrag(e);
    }

    private void OnBarDoubleTapped(object? sender, TappedEventArgs e)
    {
        if (_hostWindow is null || IsInteractiveOrigin(e.Source)) return;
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
        if (_hostWindow is null) return;
        _hostWindow.WindowState = _hostWindow.WindowState == WindowState.Maximized
            ? WindowState.Normal
            : WindowState.Maximized;
    }

    private void OnCloseClick(object? sender, RoutedEventArgs e) => _hostWindow?.Close();

    protected override void OnDataContextChanged(EventArgs e)
    {
        base.OnDataContextChanged(e);
        if (_vm is not null) _vm.RecentFiles.CollectionChanged -= OnRecentFilesChanged;
        _vm = DataContext as WorkspaceViewModel;
        if (_vm is not null) _vm.RecentFiles.CollectionChanged += OnRecentFilesChanged;
        RebuildRecentMenu();
    }

    private void OnRecentFilesChanged(object? sender, NotifyCollectionChangedEventArgs e) =>
        RebuildRecentMenu();

    // The submenu's entries come from the recent files list: one entry per file, most recent
    // first, then the rule and the entry that forgets them all. The header is a TextBlock so a
    // file name with an underscore in it is not read as an access key.
    private void RebuildRecentMenu()
    {
        var items = new List<object>();
        if (_vm is not null)
        {
            foreach (RecentFile file in _vm.RecentFiles)
            {
                var entry = new MenuItem
                {
                    Header = new TextBlock { Text = file.Name },
                    Command = _vm.OpenRecentCommand,
                    CommandParameter = file.Path
                };
                ToolTip.SetTip(entry, file.Path);
                items.Add(entry);
            }
            items.Add(new Separator());
            items.Add(new MenuItem { Header = "Clear Recent", Command = _vm.ClearRecentFilesCommand });
        }
        RecentMenu.ItemsSource = items;
    }
}
