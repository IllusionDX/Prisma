using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Interactivity;
using Avalonia.Layout;
using Avalonia.Media;
using Prisma.App.Input;
using Prisma.App.Theme;
using Prisma.Application.Settings;
using Prisma.Engine;

namespace Prisma.App.Dialogs;

public partial class PreferencesWindow : Window
{
    private readonly AppSettings _original;
    private readonly AppSettings _draft;
    private readonly PrismaEngine? _engine;
    private readonly WinTabBridge? _winTab;
    private readonly Action<AppSettings>? _onApply;

    private readonly List<(string Id, Border Card)> _themeCards = [];
    private readonly List<(string Id, Border Swatch)> _accentSwatches = [];
    private bool _syncing = true;
    private bool _committed;

    public PreferencesWindow()
    {
        _original = new AppSettings();
        _draft = new AppSettings();
        InitializeComponent();
        _syncing = false;
    }

    public PreferencesWindow(
        AppSettings currentSettings,
        PrismaEngine engine,
        WinTabBridge? winTab,
        Action<AppSettings> onApply)
    {
        _original = currentSettings.Clone();
        _draft = currentSettings.Clone();
        _engine = engine;
        _winTab = winTab;
        _onApply = onApply;

        InitializeComponent();
        BuildThemeCards();
        BuildAccentSwatches();
        PopulateRasterBackends();
        SyncControlsFromDraft();

        PressureCurveEditor.CurveChanged += pts =>
        {
            _draft.PressureCurve = [.. pts];
        };

        if (_winTab is not null)
        {
            _winTab.PacketsReceived += OnWinTabPackets;
            _winTab.StateChanged += OnWinTabStateChanged;
            OnWinTabStateChanged();
        }

        Closed += (_, _) =>
        {
            if (_winTab is not null)
            {
                _winTab.PacketsReceived -= OnWinTabPackets;
                _winTab.StateChanged -= OnWinTabStateChanged;
            }
            if (!_committed)
            {
                // Revert live theme preview if cancelled.
                ThemeManager.Apply(_original.ThemeId, _original.AccentId);
            }
        };
    }

    private void BuildThemeCards()
    {
        ThemeCardsGrid.Children.Clear();
        _themeCards.Clear();

        foreach (var preset in ThemeManager.Themes)
        {
            var card = new Border
            {
                CornerRadius = new CornerRadius(4),
                BorderThickness = new Thickness(1.5),
                Padding = new Thickness(8, 7),
                Cursor = new Avalonia.Input.Cursor(Avalonia.Input.StandardCursorType.Hand),
                Background = new SolidColorBrush(Color.Parse(preset.PanelBg)),
            };

            var swatchStrip = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 3,
                Children =
                {
                    MakeMiniSwatch(preset.Bg),
                    MakeMiniSwatch(preset.Chrome),
                    MakeMiniSwatch(preset.PanelHeader),
                    MakeMiniSwatch(preset.BorderStrong),
                }
            };

            card.Child = new StackPanel
            {
                Spacing = 4,
                Children =
                {
                    swatchStrip,
                    new TextBlock
                    {
                        Text = preset.DisplayName,
                        FontSize = 11,
                        FontWeight = FontWeight.SemiBold,
                        Foreground = new SolidColorBrush(Color.Parse(preset.Text))
                    },
                    new TextBlock
                    {
                        Text = preset.Description,
                        FontSize = 9.5,
                        TextWrapping = TextWrapping.Wrap,
                        Foreground = new SolidColorBrush(Color.Parse(preset.Muted))
                    }
                }
            };

            string id = preset.Id;
            card.PointerPressed += (_, _) =>
            {
                _draft.ThemeId = id;
                ThemeManager.Apply(_draft.ThemeId, _draft.AccentId);
                UpdateThemeSelectionVisuals();
            };

            _themeCards.Add((id, card));
            ThemeCardsGrid.Children.Add(card);
        }
    }

    private static Border MakeMiniSwatch(string hex) => new()
    {
        Width = 14,
        Height = 10,
        CornerRadius = new CornerRadius(2),
        Background = new SolidColorBrush(Color.Parse(hex)),
        BorderBrush = new SolidColorBrush(Color.FromArgb(60, 128, 128, 128)),
        BorderThickness = new Thickness(0.5)
    };

    private void BuildAccentSwatches()
    {
        AccentSwatchesPanel.Children.Clear();
        _accentSwatches.Clear();

        foreach (var accent in ThemeManager.Accents)
        {
            var outer = new Border
            {
                Width = 28,
                Height = 28,
                CornerRadius = new CornerRadius(14),
                Padding = new Thickness(3),
                BorderThickness = new Thickness(2),
                BorderBrush = Brushes.Transparent,
                Cursor = new Avalonia.Input.Cursor(Avalonia.Input.StandardCursorType.Hand),
                Child = new Border
                {
                    CornerRadius = new CornerRadius(10),
                    Background = new SolidColorBrush(Color.Parse(accent.Accent))
                }
            };
            ToolTip.SetTip(outer, accent.DisplayName);

            string id = accent.Id;
            outer.PointerPressed += (_, _) =>
            {
                _draft.AccentId = id;
                ThemeManager.Apply(_draft.ThemeId, _draft.AccentId);
                UpdateThemeSelectionVisuals();
            };

            _accentSwatches.Add((id, outer));
            AccentSwatchesPanel.Children.Add(outer);
        }
    }

    private void UpdateThemeSelectionVisuals()
    {
        var accent = ThemeManager.Accents.FirstOrDefault(a => a.Id == _draft.AccentId) ?? ThemeManager.Accents[0];
        var accentBrush = new SolidColorBrush(Color.Parse(accent.Accent));
        var idleBrush = new SolidColorBrush(Color.FromArgb(90, 128, 128, 128));

        foreach (var (id, card) in _themeCards)
            card.BorderBrush = string.Equals(id, _draft.ThemeId, StringComparison.OrdinalIgnoreCase) ? accentBrush : idleBrush;

        foreach (var (id, swatch) in _accentSwatches)
            swatch.BorderBrush = string.Equals(id, _draft.AccentId, StringComparison.OrdinalIgnoreCase) ? accentBrush : Brushes.Transparent;
    }

    private void PopulateRasterBackends()
    {
        RasterBackendCombo.ItemsSource = new[]
        {
            "Auto (Vulkan / D3D11 + AVX2 / SSE2)",
            "CPU Scalar (Reference)",
            "CPU AVX2 (8-Wide SIMD)",
            "GPU Compute (Vulkan 1.1)",
            "GPU Compute (Direct3D 11 SM 5.0)",
            "CPU SSE2 (4-Wide SIMD)"
        };

        ViewportBackendCombo.ItemsSource = new[]
        {
            "Auto (Vulkan → D3D11 → OpenGL 3)",
            "Vulkan 1.1 (VkSwapchainKHR)",
            "Direct3D 11 (FL 11.0 / 10.0)",
            "OpenGL 3.0+ (WGL / GLX)"
        };
    }

    private void SyncControlsFromDraft()
    {
        _syncing = true;
        try
        {
            ShowStatusBarCheck.IsChecked = _draft.ShowStatusBar;
            FitOnOpenCheck.IsChecked = _draft.FitOnOpen;
            UpdateThemeSelectionVisuals();

            PressureCurveEditor.SetPoints(_draft.PressureCurve);

            int mb = Math.Clamp(_draft.UndoMemoryMb, 64, 2048);
            UndoBudgetSlider.Value = mb;
            UndoBudgetBox.Text = mb.ToString();
            UpdateUndoUsageLabel(mb);

            RasterBackendCombo.SelectedIndex = Math.Clamp(_draft.DefaultRasterBackend, 0, 5);
            ViewportBackendCombo.SelectedIndex = Math.Clamp(_draft.PreferredViewportBackend, 0, 3);
            if (_engine is not null)
            {
                ActiveDeviceText.Text = $"Detected device: {_engine.Strokes.GetRasterBackendDescription()}";
            }
            bool vkOk = Prisma.Engine.NativeViewport.IsBackendSupported(Prisma.Engine.Interop.ViewportBackendKind.Vulkan);
            bool d3dOk = Prisma.Engine.NativeViewport.IsBackendSupported(Prisma.Engine.Interop.ViewportBackendKind.D3D11);
            bool glOk = Prisma.Engine.NativeViewport.IsBackendSupported(Prisma.Engine.Interop.ViewportBackendKind.OpenGL3);
            ViewportSupportText.Text = $"Available presenters: Vulkan 1.1 ({(vkOk ? "ready" : "n/a")}), D3D11 ({(d3dOk ? "ready" : "n/a")}), OpenGL 3.0+ ({(glOk ? "ready" : "n/a")}).";

            AuthorNameBox.Text = _draft.AuthorName;
            CopyrightBox.Text = _draft.Copyright;
            LicenseBox.Text = _draft.License;
        }
        finally
        {
            _syncing = false;
        }
    }

    private void UpdateUndoUsageLabel(int budgetMb)
    {
        double usedMb = _engine is not null ? _engine.HistoryBytes / (1024.0 * 1024.0) : 0.0;
        UndoUsageText.Text = $"Current document history: {usedMb:0.0} MB / {budgetMb} MB";
    }

    private void OnNavClick(object? sender, RoutedEventArgs e)
    {
        if (sender is not Button btn || btn.Tag is not string tag || !int.TryParse(tag, out int page))
            return;

        NavInterface.Classes.Set("active", page == 0);
        NavTablet.Classes.Set("active", page == 1);
        NavPerformance.Classes.Set("active", page == 2);
        NavAuthor.Classes.Set("active", page == 3);

        PageInterface.IsVisible = page == 0;
        PageTablet.IsVisible = page == 1;
        PagePerformance.IsVisible = page == 2;
        PageAuthor.IsVisible = page == 3;

        SubtitleText.Text = page switch
        {
            0 => "Appearance & Workspace",
            1 => "Pen Pressure & Diagnostics",
            2 => "Memory & GPU Compute",
            3 => "Default Export Metadata",
            _ => string.Empty
        };
    }

    private void OnInterfaceOptionChanged(object? sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        _draft.ShowStatusBar = ShowStatusBarCheck.IsChecked ?? true;
        _draft.FitOnOpen = FitOnOpenCheck.IsChecked ?? true;
    }

    private void OnCurvePresetLinear(object? sender, RoutedEventArgs e) => ApplyCurvePreset(AppSettings.LinearCurve());
    private void OnCurvePresetSoft(object? sender, RoutedEventArgs e) => ApplyCurvePreset(AppSettings.SoftCurve());
    private void OnCurvePresetFirm(object? sender, RoutedEventArgs e) => ApplyCurvePreset(AppSettings.FirmCurve());
    private void OnCurvePresetSCurve(object? sender, RoutedEventArgs e) => ApplyCurvePreset(AppSettings.SCurve());

    private void ApplyCurvePreset(List<CurveControlPoint> pts)
    {
        _draft.PressureCurve = pts;
        PressureCurveEditor.SetPoints(pts);
    }

    private void OnWinTabStateChanged()
    {
        if (_winTab is null) return;
        string dev = string.IsNullOrWhiteSpace(_winTab.DeviceName) ? "WinTab" : _winTab.DeviceName;
        TabletDeviceText.Text = _winTab.IsAvailable ? dev : "WinTab: no tablet detected";
        if (!_winTab.InProximity)
        {
            PressureCurveEditor.SetLivePressure(-1f);
            TabletProbeBar.UpdatePressure(0f, 0f);
            RawPressureText.Text = "Raw: 0%";
            MappedPressureText.Text = "Out: 0%";
            TabletStateText.Text = _winTab.IsAvailable ? "Pen idle — press stylus to test" : "Connect a WinTab tablet to test";
        }
    }

    private void OnWinTabPackets(ReadOnlySpan<WinTabSample> batch)
    {
        if (batch.IsEmpty) return;
        ref readonly var last = ref batch[^1];
        float raw = last.IsContact ? Math.Clamp(last.Pressure, 0f, 1f) : 0f;
        float mapped = raw > 0f ? AppSettings.EvaluateCurve(_draft.PressureCurve, raw) : 0f;

        PressureCurveEditor.SetLivePressure(raw > 0f ? raw : -1f);
        TabletProbeBar.UpdatePressure(raw, mapped);
        RawPressureText.Text = $"Raw: {raw * 100f:0}%";
        MappedPressureText.Text = $"Out: {mapped * 100f:0}%";
        TabletStateText.Text = last.IsContact
            ? (last.IsEraser ? "Drawing (Eraser tip)" : "Drawing (Pen tip)")
            : "Hovering in proximity";
    }

    private void OnUndoSliderChanged(object? sender, RangeBaseValueChangedEventArgs e)
    {
        if (_syncing || UndoBudgetBox is null || UndoUsageText is null) return;
        int mb = Math.Clamp((int)Math.Round(e.NewValue), 64, 2048);
        _draft.UndoMemoryMb = mb;
        _syncing = true;
        UndoBudgetBox.Text = mb.ToString();
        _syncing = false;
        UpdateUndoUsageLabel(mb);
    }

    private void OnUndoBoxLostFocus(object? sender, RoutedEventArgs e)
    {
        if (_syncing || UndoBudgetBox is null || UndoBudgetSlider is null || UndoUsageText is null) return;
        if (int.TryParse(UndoBudgetBox.Text, out int mb))
        {
            mb = Math.Clamp(mb, 64, 2048);
            _draft.UndoMemoryMb = mb;
            _syncing = true;
            UndoBudgetSlider.Value = mb;
            UndoBudgetBox.Text = mb.ToString();
            _syncing = false;
            UpdateUndoUsageLabel(mb);
        }
        else
        {
            UndoBudgetBox.Text = _draft.UndoMemoryMb.ToString();
        }
    }

    private void OnRasterBackendChanged(object? sender, SelectionChangedEventArgs e)
    {
        if (_syncing) return;
        _draft.DefaultRasterBackend = Math.Clamp(RasterBackendCombo.SelectedIndex, 0, 5);
    }

    private void OnViewportBackendChanged(object? sender, SelectionChangedEventArgs e)
    {
        if (_syncing) return;
        _draft.PreferredViewportBackend = Math.Clamp(ViewportBackendCombo.SelectedIndex, 0, 3);
    }

    private void PullAuthorFields()
    {
        _draft.AuthorName = AuthorNameBox.Text?.Trim() ?? string.Empty;
        _draft.Copyright = CopyrightBox.Text?.Trim() ?? string.Empty;
        _draft.License = LicenseBox.Text?.Trim() ?? string.Empty;
    }

    private void OnRestoreDefaults(object? sender, RoutedEventArgs e)
    {
        var def = new AppSettings();
        _draft.ThemeId = def.ThemeId;
        _draft.AccentId = def.AccentId;
        _draft.ShowStatusBar = def.ShowStatusBar;
        _draft.FitOnOpen = def.FitOnOpen;
        _draft.PressureCurve = def.PressureCurve;
        _draft.UndoMemoryMb = def.UndoMemoryMb;
        _draft.DefaultRasterBackend = def.DefaultRasterBackend;
        _draft.PreferredViewportBackend = def.PreferredViewportBackend;
        _draft.AuthorName = def.AuthorName;
        _draft.Copyright = def.Copyright;
        _draft.License = def.License;

        ThemeManager.Apply(_draft.ThemeId, _draft.AccentId);
        SyncControlsFromDraft();
    }

    private void OnApply(object? sender, RoutedEventArgs e)
    {
        PullAuthorFields();
        _committed = true;
        _onApply?.Invoke(_draft.Clone());
    }

    private void OnOk(object? sender, RoutedEventArgs e)
    {
        PullAuthorFields();
        _committed = true;
        _onApply?.Invoke(_draft.Clone());
        Close(true);
    }

    private void OnCancel(object? sender, RoutedEventArgs e)
    {
        _committed = false;
        Close(false);
    }
}
