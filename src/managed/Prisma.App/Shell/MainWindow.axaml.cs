using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Platform.Storage;
using Prisma.App.Controls;
using Prisma.App.Dialogs;
using Prisma.App.Input;
using Prisma.App.Panels;
using Prisma.App.Theme;
using Prisma.Application.Ports;
using Prisma.Application.Settings;
using Prisma.Application.Tools;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Presentation.Dock;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Shell;

public partial class MainWindow : Window
{
    private readonly WorkspaceViewModel? _vm;
    private readonly WinTabBridge? _winTab;
    private readonly IAppSettingsStore? _settingsStore;
    private AppSettings _settings = new();
    private readonly PaintCanvasControl? _canvasControl;
    private readonly NavigatorPanelView? _navigatorPanel;
    private readonly TextBlock? _docTabTitle;

    private bool _spaceDown;
    private bool _ctrlDown;
    private bool _rotateDown;
    private bool _gpuShutdownStarted;
    private bool _gpuShutdownCompleted;
    private bool _closeConfirmed;
    private bool _closePromptRunning;

    [LibraryImport("dwmapi.dll")]
    private static partial int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

    public MainWindow()
    {
        InitializeComponent();
    }

    public MainWindow(WorkspaceViewModel viewModel, WinTabBridge winTab,
                      AppSettings? settings = null, IAppSettingsStore? settingsStore = null)
    {
        _vm = viewModel;
        _winTab = winTab;
        _settings = settings ?? new AppSettings();
        _settingsStore = settingsStore;
        DataContext = viewModel;
        Program.MarkStartup("MainWindow.ctor enter");
        InitializeComponent();
        ThemeManager.PrepareWindowBeforeShow(this, cloakUntilFirstFrame: true);
        Program.MarkStartup("MainWindow.InitializeComponent done");

        _canvasControl = new PaintCanvasControl { DataContext = viewModel };
        _canvasControl.SetViewportBackend((Prisma.Engine.Interop.ViewportBackendKind)_settings.PreferredViewportBackend);
        _canvasControl.AttachWinTab(winTab);
        _canvasControl.NativeFilesDropped += HandleDroppedFilePaths;

        _navigatorPanel = new NavigatorPanelView { DataContext = viewModel };
        _navigatorPanel.AttachBitmapSource(_canvasControl.Presenter);
        Program.MarkStartup("MainWindow canvas+navigator done");

        // Build the center canvas workspace surface (24px multi-document tab bar + GPU canvas),
        // dynamically bound to centralized ThemeTokens so theme switches update live.
        var tabsPanel = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 0
        };
        RebuildDocumentTabs(tabsPanel, viewModel);
        viewModel.Tabs.CollectionChanged += (_, _) => RebuildDocumentTabs(tabsPanel, viewModel);

        var newTabBtn = new Button
        {
            Content = "+",
            Width = 24,
            Height = 23,
            Padding = new Thickness(0),
            FontSize = 13,
            HorizontalContentAlignment = HorizontalAlignment.Center,
            VerticalContentAlignment = VerticalAlignment.Center,
            Background = Brushes.Transparent,
            BorderThickness = new Thickness(0),
            Command = viewModel.NewDocumentCommand
        };
        ToolTip.SetTip(newTabBtn, "New Document Tab (Ctrl+N)");
        newTabBtn.Bind(Button.ForegroundProperty, this.GetResourceObservable("Brush.Muted"));

        var tabRow = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Children = { tabsPanel, newTabBtn }
        };

        var tabScroller = new ScrollViewer
        {
            HorizontalScrollBarVisibility = Avalonia.Controls.Primitives.ScrollBarVisibility.Hidden,
            VerticalScrollBarVisibility = Avalonia.Controls.Primitives.ScrollBarVisibility.Disabled,
            Content = tabRow
        };

        var tabStrip = new Border
        {
            Height = 24,
            BorderThickness = new Thickness(0, 0, 0, 1),
            Child = tabScroller
        };
        tabStrip.Bind(Border.BackgroundProperty, this.GetResourceObservable("Brush.Chrome"));
        tabStrip.Bind(Border.BorderBrushProperty, this.GetResourceObservable("Brush.Border"));
        DockPanel.SetDock(tabStrip, Avalonia.Controls.Dock.Top);

        var emptyWorkspace = new Border
        {
            IsVisible = !viewModel.HasOpenDocument,
            Background = new SolidColorBrush(Color.Parse("#2B2B2D"))
        };

        var canvasHostPanel = new Panel
        {
            Children = { emptyWorkspace, _canvasControl }
        };
        _canvasControl.IsVisible = viewModel.HasOpenDocument;
        tabStrip.IsVisible = viewModel.HasOpenDocument;

        viewModel.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(WorkspaceViewModel.HasOpenDocument))
            {
                bool open = viewModel.HasOpenDocument;
                _canvasControl.IsVisible = open;
                tabStrip.IsVisible = open;
                emptyWorkspace.IsVisible = !open;
            }
        };

        var canvasSurface = new DockPanel
        {
            LastChildFill = true,
            Background = new SolidColorBrush(Color.Parse("#2B2B2D"))
        };
        canvasSurface.Children.Add(tabStrip);
        canvasSurface.Children.Add(canvasHostPanel);

        // Register the single-instance panel pool so rearranging docks preserves all state & GPU surfaces.
        DockArea.RegisterContent(DockPanelIds.ToolStrip, new ToolStripView { DataContext = viewModel });
        DockArea.RegisterContent(DockPanelIds.SubTools, new SubToolsPanelView { DataContext = viewModel });
        DockArea.RegisterContent(DockPanelIds.ToolProperty, new BrushPanelView { DataContext = viewModel });
        DockArea.RegisterContent(DockPanelIds.BrushSize, new BrushSizePanelView { DataContext = viewModel.Brush });
        DockArea.RegisterContent(DockPanelIds.Canvas, canvasSurface);
        DockArea.RegisterContent(DockPanelIds.Navigator, _navigatorPanel);
        DockArea.RegisterContent(DockPanelIds.Color, new ColorPanelView { DataContext = viewModel.Color });
        DockArea.RegisterContent(DockPanelIds.Layers, new LayersPanelView { DataContext = viewModel.Layers });
        Program.MarkStartup("MainWindow panels created");

        DockArea.Initialize(viewModel.Dock, ResolvePanelTitle);
        Program.MarkStartup("MainWindow DockArea.Initialize done");

        // Keep dynamic panel titles and document tab title live without rebuilding the dock tree.
        viewModel.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName is nameof(WorkspaceViewModel.ActiveTool) or nameof(WorkspaceViewModel.ActiveToolTitle))
                DockArea.RefreshTitles();
        };
        viewModel.Brush.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(BrushViewModel.ActiveSubToolName))
                DockArea.RefreshTitles();
        };
        viewModel.Status.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(StatusViewModel.DocumentTabTitle) && _docTabTitle is not null)
                _docTabTitle.Text = viewModel.Status.DocumentTabTitle;
        };
        viewModel.ExitRequested += Close;
        viewModel.PreferencesRequested += OpenPreferencesDialog;
        viewModel.ImportSutRequested += () => _ = ImportSutDialogAsync();
        viewModel.ImageResolutionRequested += () => _ = OpenImageResolutionDialogAsync();
        viewModel.CanvasSizeRequested += () => _ = OpenCanvasSizeDialogAsync();
        viewModel.GaussianBlurRequested += () => _ = OpenGaussianBlurDialogAsync();
        viewModel.NewCorrectionLayerRequested += kind => _ = OpenNewCorrectionLayerDialogAsync(kind);
        viewModel.EditCorrectionLayerRequested += idx => _ = OpenEditCorrectionLayerDialogAsync(idx);

        DragDrop.SetAllowDrop(this, true);
        AddHandler(DragDrop.DragOverEvent, OnWindowDragOver);
        AddHandler(DragDrop.DropEvent, OnWindowDrop);

        AddHandler(KeyDownEvent, OnTunnelKeyDown, RoutingStrategies.Tunnel);
        AddHandler(KeyUpEvent, OnTunnelKeyUp, RoutingStrategies.Tunnel);
        Deactivated += (_, _) =>
        {
            _spaceDown = false;
            _ctrlDown = false;
            _rotateDown = false;
            _canvasControl?.SetNavigationModifiers(false, false, false);
        };
    }

    private void RebuildDocumentTabs(StackPanel host, WorkspaceViewModel vm)
    {
        host.Children.Clear();
        foreach (var tab in vm.Tabs)
        {
            var titleText = new TextBlock
            {
                Text = tab.DocumentName,
                FontSize = 11,
                VerticalAlignment = VerticalAlignment.Center
            };

            var modDot = new Border
            {
                Width = 5,
                Height = 5,
                CornerRadius = new CornerRadius(2.5),
                IsVisible = tab.IsModified,
                VerticalAlignment = VerticalAlignment.Center
            };
            modDot.Bind(Border.BackgroundProperty, this.GetResourceObservable("Brush.Accent"));

            var closeBtn = new Button
            {
                Content = "×",
                Width = 16,
                Height = 16,
                Padding = new Thickness(0),
                FontSize = 11,
                HorizontalContentAlignment = HorizontalAlignment.Center,
                VerticalContentAlignment = VerticalAlignment.Center,
                Background = Brushes.Transparent,
                BorderThickness = new Thickness(0),
                Command = tab.CloseCommand
            };
            ToolTip.SetTip(closeBtn, "Close Tab (Ctrl+W)");
            closeBtn.Bind(Button.ForegroundProperty, this.GetResourceObservable("Brush.Muted"));

            var tabContent = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 6,
                VerticalAlignment = VerticalAlignment.Center,
                Children = { modDot, titleText, closeBtn }
            };

            var tabBorder = new Border
            {
                BorderThickness = new Thickness(0, 0, 1, 0),
                Padding = new Thickness(9, 0, 5, 0),
                Cursor = new Cursor(StandardCursorType.Hand),
                Child = tabContent
            };
            tabBorder.Bind(Border.BorderBrushProperty, this.GetResourceObservable("Brush.Border"));

            var accentUnderline = new Border
            {
                Height = 2,
                VerticalAlignment = VerticalAlignment.Bottom,
                IsHitTestVisible = false,
                IsVisible = tab.IsActive
            };
            accentUnderline.Bind(Border.BackgroundProperty, this.GetResourceObservable("Brush.Accent"));

            var tabWrapper = new Panel
            {
                Children = { tabBorder, accentUnderline }
            };

            void SyncTabVisual()
            {
                titleText.Text = tab.DocumentName;
                modDot.IsVisible = tab.IsModified;
                accentUnderline.IsVisible = tab.IsActive;
                tabBorder.Bind(Border.BackgroundProperty,
                    this.GetResourceObservable(tab.IsActive ? "Brush.PanelHeader" : "Brush.Chrome"));
                titleText.Bind(TextBlock.ForegroundProperty,
                    this.GetResourceObservable(tab.IsActive ? "Brush.Text" : "Brush.Muted"));
            }

            SyncTabVisual();
            tab.PropertyChanged += (_, _) => SyncTabVisual();
            tabBorder.PointerPressed += (_, e) =>
            {
                var props = e.GetCurrentPoint(tabBorder).Properties;
                if (props.IsMiddleButtonPressed)
                {
                    _ = vm.CloseTabAsync(tab);
                    e.Handled = true;
                }
                else if (props.IsLeftButtonPressed)
                {
                    vm.SwitchToTab(tab);
                }
            };

            host.Children.Add(tabWrapper);
        }
    }

    private async Task OpenGaussianBlurDialogAsync()
    {
        if (_vm is null) return;
        if (!_vm.BeginGaussianBlurSession())
        {
            _vm.Status.ShowNotice("Cannot apply Gaussian Blur to the active layer (locked, folder, or correction layer).");
            return;
        }
        var dlg = new Dialogs.GaussianBlurWindow(radius => _vm.PreviewGaussianBlur(radius));
        bool ok = await dlg.ShowDialog<bool>(this);
        if (ok)
            _vm.CommitGaussianBlur();
        else
            _vm.CancelGaussianBlur();
    }

    private async Task OpenNewCorrectionLayerDialogAsync(Prisma.Engine.CorrectionKind kind)
    {
        if (_vm is null) return;
        int idx = _vm.CreateCorrectionLayerForEditing(kind);
        if (idx < 0) return;

        var initial = _vm.GetCorrectionLayerParams(idx);
        var dlg = new Dialogs.CorrectionLayerWindow(initial, p => _vm.PreviewCorrectionLayer(idx, p));
        var result = await dlg.ShowDialog<Prisma.Engine.CorrectionParams?>(this);
        if (result is null)
        {
            // Cancelled creation: undo the newly added correction layer cleanly.
            _vm.Undo();
        }
        else
        {
            _vm.PreviewCorrectionLayer(idx, result.Value);
        }
    }

    private async Task OpenEditCorrectionLayerDialogAsync(int index)
    {
        if (_vm is null) return;
        var initial = _vm.GetCorrectionLayerParams(index);
        if (initial.Kind is Prisma.Engine.CorrectionKind.None or Prisma.Engine.CorrectionKind.Invert)
            return;

        var dlg = new Dialogs.CorrectionLayerWindow(initial, p => _vm.PreviewCorrectionLayer(index, p));
        var result = await dlg.ShowDialog<Prisma.Engine.CorrectionParams?>(this);
        if (result is null)
            _vm.PreviewCorrectionLayer(index, initial);
        else
            _vm.CommitCorrectionLayerEdit(index, initial, result.Value);
    }

    private async Task OpenImageResolutionDialogAsync()
    {
        if (_vm is null) return;
        var dlg = new Dialogs.ImageResolutionWindow(_vm.DocumentWidth, _vm.DocumentHeight, _vm.DocumentDpi);
        var result = await dlg.ShowDialog<Dialogs.ImageResolutionResult?>(this);
        if (result is not null)
        {
            _vm.ApplyImageResolution(result.WidthPx, result.HeightPx, result.Dpi,
                                     result.Interpolation, result.ResamplePixels);
        }
    }

    private async Task OpenCanvasSizeDialogAsync()
    {
        if (_vm is null) return;
        var dlg = new Dialogs.CanvasSizeWindow(_vm.DocumentWidth, _vm.DocumentHeight, _vm.DocumentDpi);
        var result = await dlg.ShowDialog<Dialogs.CanvasSizeResult?>(this);
        if (result is not null)
        {
            _vm.ApplyCanvasSize(result.WidthPx, result.HeightPx, result.OffsetX, result.OffsetY);
        }
    }

    private async Task ImportSutDialogAsync()
    {
        if (_vm is null || StorageProvider is null) return;
        var files = await StorageProvider.OpenFilePickerAsync(new Avalonia.Platform.Storage.FilePickerOpenOptions
        {
            Title = "Import Clip Studio Paint Brush (.sut)",
            AllowMultiple = true,
            FileTypeFilter =
            [
                new Avalonia.Platform.Storage.FilePickerFileType("Clip Studio Sub Tool (*.sut)")
                {
                    Patterns = ["*.sut"]
                },
                Avalonia.Platform.Storage.FilePickerFileTypes.All
            ]
        });
        if (files.Count == 0) return;

        var paths = new List<string>(files.Count);
        foreach (var file in files)
        {
            string? local = file.Path.IsFile ? file.Path.LocalPath : null;
            if (!string.IsNullOrWhiteSpace(local))
                paths.Add(local);
        }
        if (paths.Count == 0) return;

        _vm.ImportSutFiles(paths);
    }

    private void OpenPreferencesDialog()
    {
        if (_vm is null) return;
        var dialog = new PreferencesWindow(_settings, _vm.Engine, _winTab, updated =>
        {
            _settings = updated;
            ThemeManager.Apply(_settings.ThemeId, _settings.AccentId);
            _vm.ApplyAppSettings(_settings);
            _canvasControl?.SetViewportBackend((Prisma.Engine.Interop.ViewportBackendKind)_settings.PreferredViewportBackend);
            _settingsStore?.Save(_settings);
            SyncDwmTitlebarTheme();
        });
        dialog.ShowDialog(this);
    }

    private void SyncDwmTitlebarTheme()
    {
        if (!OperatingSystem.IsWindows()) return;
        var handle = TryGetPlatformHandle();
        if (handle is null || handle.Handle == IntPtr.Zero) return;
        var preset = ThemeManager.Themes.FirstOrDefault(t => t.Id == ThemeManager.CurrentThemeId);
        int dark = (preset is null || !preset.IsLight) ? 1 : 0;
        DwmSetWindowAttribute(handle.Handle, 20, ref dark, sizeof(int));
    }

    private string ResolvePanelTitle(string panelId)
    {
        if (_vm is null) return panelId;
        return panelId switch
        {
            DockPanelIds.SubTools => "Brushes",
            DockPanelIds.ToolProperty => _vm.IsStrokeTool
                ? $"Tool Property: {_vm.Brush.ActiveSubToolName}{(_vm.IsEraserToolActive ? " (Eraser)" : string.Empty)}"
                : $"Tool Property: {_vm.ActiveToolTitle}",
            _ => _vm.Dock.GetDefinition(panelId)?.Title ?? panelId
        };
    }

    private void OnTunnelKeyDown(object? sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
        {
            if (DockArea.CancelActiveDrag())
            {
                e.Handled = true;
                return;
            }
            if (_vm is { HasSelection: true })
            {
                _vm.DeselectCommand.Execute(null);
                e.Handled = true;
                return;
            }
        }

        if (e.Key is Key.LeftShift or Key.RightShift)
        {
            _canvasControl?.SetShiftHeld(true);
            return;
        }

        if (e.Key is Key.LeftCtrl or Key.RightCtrl)
        {
            _ctrlDown = true;
            _canvasControl?.SetNavigationModifiers(_spaceDown, _ctrlDown, _rotateDown);
            return;
        }

        if (e.Key == Key.R && e.KeyModifiers == KeyModifiers.None)
        {
            if (TopLevel.GetTopLevel(this)?.FocusManager?.GetFocusedElement() is TextBox)
                return;
            _rotateDown = true;
            _canvasControl?.SetNavigationModifiers(_spaceDown, _ctrlDown, _rotateDown);
            e.Handled = true;
            return;
        }

        if (e.Key != Key.Space) return;
        if (TopLevel.GetTopLevel(this)?.FocusManager?.GetFocusedElement() is TextBox)
            return;

        _spaceDown = true;
        _ctrlDown = _ctrlDown || e.KeyModifiers.HasFlag(KeyModifiers.Control);
        _canvasControl?.SetNavigationModifiers(_spaceDown, _ctrlDown, _rotateDown);
        e.Handled = true;
    }

    private void OnTunnelKeyUp(object? sender, KeyEventArgs e)
    {
        if (e.Key is Key.LeftShift or Key.RightShift)
        {
            _canvasControl?.SetShiftHeld(false);
            return;
        }

        if (e.Key is Key.LeftCtrl or Key.RightCtrl)
        {
            _ctrlDown = false;
            _canvasControl?.SetNavigationModifiers(_spaceDown, _ctrlDown, _rotateDown);
            return;
        }

        if (e.Key == Key.R)
        {
            _rotateDown = false;
            _canvasControl?.SetNavigationModifiers(_spaceDown, _ctrlDown, _rotateDown);
            return;
        }

        if (e.Key != Key.Space) return;
        _spaceDown = false;
        _canvasControl?.SetNavigationModifiers(_spaceDown, _ctrlDown, _rotateDown);
        if (TopLevel.GetTopLevel(this)?.FocusManager?.GetFocusedElement() is not TextBox)
            e.Handled = true;
    }

    protected override void OnOpened(EventArgs e)
    {
        base.OnOpened(e);
        ThemeManager.ApplyWindowFrame(this);

        // Reveal the window in one atomic frame right after Skia finishes painting frame #1,
        // eliminating the white side-panel flash on startup; attach WinTab right after.
        Avalonia.Threading.Dispatcher.UIThread.Post(() =>
        {
            ThemeManager.UncloakWindow(this);
            _winTab?.Attach(this);
        }, Avalonia.Threading.DispatcherPriority.Background);
    }

    protected override void OnClosing(WindowClosingEventArgs e)
    {
        // A document with unsaved changes asks before the window goes away; the close is
        // tried again once the question has been answered.
        if (!_closeConfirmed && _vm is not null && _vm.IsModified)
        {
            e.Cancel = true;
            if (!_closePromptRunning)
            {
                _closePromptRunning = true;
                _ = ConfirmCloseAsync();
            }
            return;
        }

        DockArea.CloseFloatingWindows();
        if (!_gpuShutdownCompleted && _canvasControl is not null &&
            (_canvasControl.IsNativeViewportActive || _canvasControl.Presenter.IsGpuDirect))
        {
            e.Cancel = true;
            if (!_gpuShutdownStarted)
            {
                _gpuShutdownStarted = true;
                _ = ShutdownGpuAndCloseAsync();
            }
            return;
        }
        base.OnClosing(e);
    }

    private async Task ConfirmCloseAsync()
    {
        try
        {
            if (await _vm!.ConfirmLeaveAsync())
            {
                _closeConfirmed = true;
                Close();
            }
        }
        finally
        {
            _closePromptRunning = false;
        }
    }

    private async Task ShutdownGpuAndCloseAsync()
    {
        try
        {
            // Hide immediately so Windows doesn't show the empty checkerboard backdrop
            // while Avalonia's render thread releases the shared Vulkan surface.
            Hide();
            _navigatorPanel?.DetachGpuSurface();
            if (_canvasControl is not null)
                await _canvasControl.ShutdownGpuAsync();
        }
        finally
        {
            _gpuShutdownCompleted = true;
            Close();
        }
    }

    protected override void OnClosed(EventArgs e)
    {
        _winTab?.Dispose();
        _vm?.Dispose();
        base.OnClosed(e);
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (_vm is null || e.Handled) return;

        if (TopLevel.GetTopLevel(this)?.FocusManager?.GetFocusedElement() is TextBox)
            return;

        bool ctrl = e.KeyModifiers.HasFlag(KeyModifiers.Control);
        bool shift = e.KeyModifiers.HasFlag(KeyModifiers.Shift);
        bool alt = e.KeyModifiers.HasFlag(KeyModifiers.Alt);

        if (_vm.IsTransformActive)
        {
            if (e.Key is Key.Enter or Key.Return)
            {
                _vm.CommitTransformCommand.Execute(null);
                e.Handled = true;
                return;
            }
            if (e.Key == Key.Escape)
            {
                _vm.CancelTransformCommand.Execute(null);
                e.Handled = true;
                return;
            }
            float step = shift ? 10f : 1f;
            switch (e.Key)
            {
                case Key.Left: _vm.NudgeTransform(-step, 0f); e.Handled = true; return;
                case Key.Right: _vm.NudgeTransform(step, 0f); e.Handled = true; return;
                case Key.Up: _vm.NudgeTransform(0f, -step); e.Handled = true; return;
                case Key.Down: _vm.NudgeTransform(0f, step); e.Handled = true; return;
            }
        }

        // Custom per-brush and per-folder shortcuts (e.g. A -> Airbrush folder, P -> Pen folder, or any user binding)
        if (!ctrl && !shift && !alt)
        {
            string? mapped = Panels.SubToolsPanelView.MapAvaloniaKeyToShortcut(e.Key);
            if (mapped is not null && _vm.TryTriggerBrushShortcut(mapped))
            {
                e.Handled = true;
                return;
            }
        }

        // Dispatch through the central rebindable ActionRegistry (no hard-coded key switch!)
        var mods = Prisma.Application.Actions.KeyModFlags.None;
        if (ctrl) mods |= Prisma.Application.Actions.KeyModFlags.Ctrl;
        if (shift) mods |= Prisma.Application.Actions.KeyModFlags.Shift;
        if (alt) mods |= Prisma.Application.Actions.KeyModFlags.Alt;

        if (_vm.Actions.TryExecuteChord(e.Key.ToString(), mods))
        {
            e.Handled = true;
            return;
        }
    }

    protected override void OnKeyUp(KeyEventArgs e)
    {
        base.OnKeyUp(e);
        if (e.Key == Key.Space)
        {
            _spaceDown = false;
            _canvasControl?.SetNavigationModifiers(_spaceDown, _ctrlDown);
        }
        else if (e.Key is Key.LeftCtrl or Key.RightCtrl)
        {
            _ctrlDown = false;
            _canvasControl?.SetNavigationModifiers(_spaceDown, _ctrlDown);
        }
    }

    private void OnWindowDragOver(object? sender, DragEventArgs e)
    {
        var files = e.DataTransfer.TryGetFiles();
        bool anySupported = false;
        if (files is not null)
        {
            var readable = PrismaEngine.ReadableImageFormats;
            foreach (var item in files)
            {
                string? localPath = item.TryGetLocalPath();
                if (!string.IsNullOrEmpty(localPath) && ImageFormats.IsDropSupportedPath(localPath, readable))
                {
                    anySupported = true;
                    break;
                }
            }
        }
        e.DragEffects = anySupported ? DragDropEffects.Copy : DragDropEffects.None;
        e.Handled = true;
    }

    private void OnWindowDrop(object? sender, DragEventArgs e)
    {
        var files = e.DataTransfer.TryGetFiles();
        if (files is null) return;
        var paths = new List<string>();
        foreach (var item in files)
        {
            string? localPath = item.TryGetLocalPath();
            if (!string.IsNullOrEmpty(localPath))
                paths.Add(localPath);
        }
        if (paths.Count > 0)
        {
            HandleDroppedFilePaths(paths);
            e.Handled = true;
        }
    }

    private void HandleDroppedFilePaths(IReadOnlyList<string> paths)
    {
        if (_vm is null || paths.Count == 0) return;

        var readable = PrismaEngine.ReadableImageFormats;
        var sutPaths = new List<string>();
        foreach (string path in paths)
        {
            if (string.IsNullOrWhiteSpace(path) || !File.Exists(path)) continue;
            string suffix = ImageFormats.SuffixOf(path);
            if (ImageFormats.IsBrushFormat(suffix))
            {
                sutPaths.Add(path);
            }
            else if (ImageFormats.IsOpenablePath(path, readable))
            {
                _vm.OpenFile(path);
            }
        }

        if (sutPaths.Count > 0)
        {
            var (imported, lastErr) = _vm.ImportSutFiles(sutPaths);
            if (imported > 0)
                _vm.Status.ShowNotice(imported == 1 ? "Imported 1 CSP brush (.sut)." : $"Imported {imported} CSP brushes (.sut).");
            else if (!string.IsNullOrWhiteSpace(lastErr))
                _vm.Status.ShowNotice($"Could not import .sut: {lastErr}");
        }
    }
}
