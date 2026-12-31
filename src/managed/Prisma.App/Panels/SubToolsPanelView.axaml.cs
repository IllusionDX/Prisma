using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.VisualTree;
using Prisma.App.Dialogs;
using Prisma.App.Theme;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Panels;

public partial class SubToolsPanelView : UserControl
{
    private SubToolItem? _dragCandidate;
    private Point _dragStartPt;
    private bool _isDraggingBrush;
    private BrushFolderItem? _hoveredDropFolder;

    public SubToolsPanelView()
    {
        InitializeComponent();
        AddHandler(PointerMovedEvent, OnPanelPointerMoved, RoutingStrategies.Tunnel);
        AddHandler(PointerReleasedEvent, OnPanelPointerReleased, RoutingStrategies.Tunnel);
    }

    private WorkspaceViewModel? Vm => DataContext as WorkspaceViewModel;

    private void OnFolderHeaderPointerPressed(object? sender, PointerPressedEventArgs e)
    {
        if (!e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
        if (sender is Border { Tag: BrushFolderItem folder } && Vm is { } vm)
        {
            vm.Brush.ToggleFolderExpanded(folder);
            e.Handled = true;
        }
    }

    private void OnBrushRowPointerPressed(object? sender, PointerPressedEventArgs e)
    {
        if (!e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
        if (sender is Button { Tag: SubToolItem brush })
        {
            _dragCandidate = brush;
            _dragStartPt = e.GetPosition(this);
            _isDraggingBrush = false;
        }
    }

    private void OnPanelPointerMoved(object? sender, PointerEventArgs e)
    {
        if (_dragCandidate is null || Vm is not { } vm) return;
        if (!e.GetCurrentPoint(this).Properties.IsLeftButtonPressed)
        {
            ClearBrushDrag();
            return;
        }

        var pt = e.GetPosition(this);
        if (!_isDraggingBrush)
        {
            var d = pt - _dragStartPt;
            if (d.X * d.X + d.Y * d.Y < 36.0) return;
            _isDraggingBrush = true;
        }

        // Hit-test folder container under pointer.
        BrushFolderItem? target = FindFolderUnder(pt);
        if (!ReferenceEquals(target, _hoveredDropFolder))
        {
            if (_hoveredDropFolder is not null) _hoveredDropFolder.IsDropTarget = false;
            _hoveredDropFolder = target;
            if (_hoveredDropFolder is not null) _hoveredDropFolder.IsDropTarget = true;
        }
    }

    private void OnPanelPointerReleased(object? sender, PointerReleasedEventArgs e)
    {
        if (_dragCandidate is null) return;
        if (_isDraggingBrush && _hoveredDropFolder is not null && Vm is { } vm)
        {
            vm.Brush.MoveBrushToFolder(_dragCandidate, _hoveredDropFolder);
            e.Handled = true;
        }
        ClearBrushDrag();
    }

    private void ClearBrushDrag()
    {
        if (_hoveredDropFolder is not null)
        {
            _hoveredDropFolder.IsDropTarget = false;
            _hoveredDropFolder = null;
        }
        _dragCandidate = null;
        _isDraggingBrush = false;
    }

    private BrushFolderItem? FindFolderUnder(Point ptInPanel)
    {
        foreach (var visual in this.GetVisualsAt(ptInPanel))
        {
            Visual? cur = visual;
            while (cur is not null && !ReferenceEquals(cur, this))
            {
                if (cur is Control c)
                {
                    if (c.Tag is BrushFolderItem f) return f;
                    if (c.DataContext is BrushFolderItem df) return df;
                }
                cur = cur.GetVisualParent();
            }
        }
        return null;
    }

    private async void OnNewFolderClick(object? sender, RoutedEventArgs e)
    {
        if (Vm is not { } vm) return;
        string? name = await PromptTextAsync("New Brush Folder", "Custom Brushes");
        if (!string.IsNullOrWhiteSpace(name))
            vm.Brush.CreateFolder(name);
    }

    private void OnFolderContextRequested(object? sender, ContextRequestedEventArgs e)
    {
        if (sender is not Control anchor || anchor.Tag is not BrushFolderItem folder || Vm is not { } vm)
            return;

        var menu = new ContextMenu();

        var assignKey = new MenuItem
        {
            Header = folder.HasShortcut ? $"Assign shortcut… [{folder.ShortcutBadge}]" : "Assign shortcut…"
        };
        assignKey.Click += async (_, _) =>
        {
            var (ok, key) = await CaptureShortcutAsync($"Folder Shortcut — {folder.Name}", folder.ShortcutKey);
            if (ok) vm.Brush.SetFolderShortcut(folder, key);
        };
        menu.Items.Add(assignKey);

        if (folder.HasShortcut)
        {
            var clearKey = new MenuItem { Header = "Clear shortcut" };
            clearKey.Click += (_, _) => vm.Brush.SetFolderShortcut(folder, null);
            menu.Items.Add(clearKey);
        }

        menu.Items.Add(new Separator());

        var rename = new MenuItem { Header = "Rename folder…" };
        rename.Click += async (_, _) =>
        {
            string? next = await PromptTextAsync("Rename Folder", folder.Name);
            if (!string.IsNullOrWhiteSpace(next)) vm.Brush.RenameFolder(folder, next);
        };
        menu.Items.Add(rename);

        var addNew = new MenuItem { Header = "New folder…" };
        addNew.Click += async (_, _) =>
        {
            string? next = await PromptTextAsync("New Brush Folder", "New Folder");
            if (!string.IsNullOrWhiteSpace(next)) vm.Brush.CreateFolder(next);
        };
        menu.Items.Add(addNew);

        if (vm.Brush.Folders.Count > 1)
        {
            menu.Items.Add(new Separator());
            var del = new MenuItem { Header = "Delete folder" };
            del.Click += (_, _) => vm.Brush.DeleteFolder(folder);
            menu.Items.Add(del);
        }

        anchor.ContextMenu = menu;
        menu.Open(anchor);
        e.Handled = true;
    }

    private void OnBrushContextRequested(object? sender, ContextRequestedEventArgs e)
    {
        if (sender is not Control anchor || anchor.Tag is not SubToolItem brush || Vm is not { } vm)
            return;

        var menu = new ContextMenu();

        var edit = new MenuItem { Header = "Edit brush…" };
        edit.Click += (_, _) =>
        {
            vm.Brush.PickBrush(brush);
            if (TopLevel.GetTopLevel(this) is Window owner)
            {
                var detail = new SubToolDetailWindow(vm);
                detail.Show(owner);
            }
        };
        menu.Items.Add(edit);

        menu.Items.Add(new Separator());

        var assignKey = new MenuItem
        {
            Header = brush.HasShortcut ? $"Assign shortcut… [{brush.ShortcutBadge}]" : "Assign shortcut…"
        };
        assignKey.Click += async (_, _) =>
        {
            var (ok, key) = await CaptureShortcutAsync($"Brush Shortcut — {brush.Name}", brush.ShortcutKey);
            if (ok) vm.Brush.SetBrushShortcut(brush, key);
        };
        menu.Items.Add(assignKey);

        if (brush.HasShortcut)
        {
            var clearKey = new MenuItem { Header = "Clear shortcut" };
            clearKey.Click += (_, _) => vm.Brush.SetBrushShortcut(brush, null);
            menu.Items.Add(clearKey);
        }

        var moveSub = new MenuItem { Header = "Move to folder" };
        foreach (var targetFolder in vm.Brush.Folders)
        {
            var dest = targetFolder;
            var item = new MenuItem
            {
                Header = dest.HasShortcut ? $"{dest.Name}  [{dest.ShortcutBadge}]" : dest.Name,
                IsEnabled = !dest.Brushes.Contains(brush)
            };
            item.Click += (_, _) => vm.Brush.MoveBrushToFolder(brush, dest);
            moveSub.Items.Add(item);
        }
        menu.Items.Add(moveSub);

        menu.Items.Add(new Separator());

        var fav = new MenuItem { Header = brush.IsFavorite ? "Remove from favorites" : "Add to favorites ★" };
        fav.Click += (_, _) => vm.Brush.ToggleFavorite(brush);
        menu.Items.Add(fav);

        var dup = new MenuItem { Header = "Duplicate" };
        dup.Click += (_, _) => vm.Brush.DuplicateBrush(brush);
        menu.Items.Add(dup);

        menu.Items.Add(new Separator());

        var del = new MenuItem { Header = "Delete brush" };
        del.Click += (_, _) => vm.Brush.DeleteBrush(brush);
        menu.Items.Add(del);

        anchor.ContextMenu = menu;
        menu.Open(anchor);
        e.Handled = true;
    }

    private async Task<string?> PromptTextAsync(string title, string initial)
    {
        if (TopLevel.GetTopLevel(this) is not Window owner) return null;

        string? result = null;
        var box = new TextBox
        {
            Text = initial,
            Classes = { "studio-input" },
            Height = 26
        };

        var okBtn = new Button { Content = "OK", Classes = { "studio-primary" }, Width = 72 };
        var cancelBtn = new Button { Content = "Cancel", Classes = { "studio-footer" }, Width = 72 };

        var win = new Window
        {
            Title = title,
            Width = 300,
            Height = 128,
            CanResize = false,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            ExtendClientAreaToDecorationsHint = true,
            ExtendClientAreaTitleBarHeightHint = -1
        };
        win.Bind(Window.BackgroundProperty, this.GetResourceObservable("Brush.Bg"));

        var titleBar = new Controls.StudioTitleBar { Title = title, ShowMinimize = false, ShowMaximize = false };
        DockPanel.SetDock(titleBar, Avalonia.Controls.Dock.Top);

        var body = new StackPanel
        {
            Margin = new Thickness(12, 10),
            Spacing = 10,
            Children =
            {
                box,
                new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    HorizontalAlignment = HorizontalAlignment.Right,
                    Spacing = 6,
                    Children = { cancelBtn, okBtn }
                }
            }
        };

        var dock = new DockPanel { LastChildFill = true };
        dock.Children.Add(titleBar);
        dock.Children.Add(body);
        var frame = new Border { BorderThickness = new Thickness(1), Child = dock };
        frame.Bind(Border.BorderBrushProperty, this.GetResourceObservable("Brush.BorderStrong"));
        win.Content = frame;

        okBtn.Click += (_, _) => { result = box.Text; win.Close(); };
        cancelBtn.Click += (_, _) => { result = null; win.Close(); };
        win.KeyDown += (_, ke) =>
        {
            if (ke.Key == Key.Enter) { result = box.Text; win.Close(); ke.Handled = true; }
            else if (ke.Key == Key.Escape) { result = null; win.Close(); ke.Handled = true; }
        };
        win.Opened += (_, _) =>
        {
            ThemeManager.ApplyWindowFrame(win);
            box.Focus();
            box.SelectAll();
        };

        await win.ShowDialog(owner);
        return result;
    }

    private async Task<(bool Accepted, string? Key)> CaptureShortcutAsync(string title, string? currentKey)
    {
        if (TopLevel.GetTopLevel(this) is not Window owner) return (false, currentKey);

        bool accepted = false;
        string? captured = currentKey;

        var keyLabel = new TextBlock
        {
            Text = string.IsNullOrWhiteSpace(currentKey) ? "Press any key…" : $"Current: [{currentKey}]  —  Press new key…",
            FontSize = 12,
            FontWeight = FontWeight.SemiBold,
            HorizontalAlignment = HorizontalAlignment.Center
        };
        var hintLabel = new TextBlock
        {
            Text = "A–Z, 0–9, F1–F12 · Backspace to clear · Esc to cancel",
            FontSize = 10.5,
            HorizontalAlignment = HorizontalAlignment.Center
        };
        hintLabel.Classes.Add("muted");

        var win = new Window
        {
            Title = title,
            Width = 330,
            Height = 120,
            CanResize = false,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            ExtendClientAreaToDecorationsHint = true,
            ExtendClientAreaTitleBarHeightHint = -1
        };
        win.Bind(Window.BackgroundProperty, this.GetResourceObservable("Brush.Bg"));

        var titleBar = new Controls.StudioTitleBar { Title = title, ShowMinimize = false, ShowMaximize = false };
        DockPanel.SetDock(titleBar, Avalonia.Controls.Dock.Top);

        var body = new StackPanel
        {
            Margin = new Thickness(14, 14),
            Spacing = 6,
            VerticalAlignment = VerticalAlignment.Center,
            Children = { keyLabel, hintLabel }
        };

        var dock = new DockPanel { LastChildFill = true };
        dock.Children.Add(titleBar);
        dock.Children.Add(body);
        var frame = new Border { BorderThickness = new Thickness(1), Child = dock };
        frame.Bind(Border.BorderBrushProperty, this.GetResourceObservable("Brush.BorderStrong"));
        win.Content = frame;

        win.KeyDown += (_, ke) =>
        {
            if (ke.Key == Key.Escape)
            {
                accepted = false;
                win.Close();
                ke.Handled = true;
                return;
            }
            if (ke.Key == Key.Back || ke.Key == Key.Delete)
            {
                accepted = true;
                captured = null;
                win.Close();
                ke.Handled = true;
                return;
            }
            string? mapped = MapAvaloniaKeyToShortcut(ke.Key);
            if (mapped is not null)
            {
                accepted = true;
                captured = mapped;
                win.Close();
                ke.Handled = true;
            }
        };
        win.Opened += (_, _) => ThemeManager.ApplyWindowFrame(win);

        await win.ShowDialog(owner);
        return (accepted, captured);
    }

    internal static string? MapAvaloniaKeyToShortcut(Key key)
    {
        if (key >= Key.A && key <= Key.Z)
            return key.ToString();
        if (key >= Key.D0 && key <= Key.D9)
            return ((int)(key - Key.D0)).ToString();
        if (key >= Key.F1 && key <= Key.F12)
            return key.ToString();
        return null;
    }
}
