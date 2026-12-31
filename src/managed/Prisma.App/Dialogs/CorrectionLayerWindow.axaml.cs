using Avalonia;
using Avalonia.Controls;
using Avalonia.Interactivity;
using Prisma.Engine;

namespace Prisma.App.Dialogs;

public partial class CorrectionLayerWindow : Window
{
    private readonly CorrectionKind _kind;
    private readonly Action<CorrectionParams> _onPreview;
    private bool _syncing;

    public CorrectionLayerWindow() : this(CorrectionParams.DefaultFor(CorrectionKind.HueSaturation), _ => { }) { }

    public CorrectionLayerWindow(CorrectionParams initial, Action<CorrectionParams> onPreview)
    {
        InitializeComponent();
        _kind = initial.Kind;
        _onPreview = onPreview;

        TitleBar.Title = _kind switch
        {
            CorrectionKind.HueSaturation => "Hue / Saturation / Luminosity",
            CorrectionKind.BrightnessContrast => "Brightness / Contrast",
            CorrectionKind.Levels => "Level Correction",
            _ => "Correction Layer"
        };
        Title = TitleBar.Title;

        HslPanel.IsVisible = _kind == CorrectionKind.HueSaturation;
        BcPanel.IsVisible = _kind == CorrectionKind.BrightnessContrast;
        LevelsPanel.IsVisible = _kind == CorrectionKind.Levels;

        LoadParams(initial);

        foreach (var scrub in new[] { HueScrub, SatScrub, LumScrub, BrightScrub, ContrastScrub,
                                      InBlackScrub, GammaScrub, InWhiteScrub, OutBlackScrub, OutWhiteScrub })
        {
            scrub.PropertyChanged += OnScrubChanged;
        }
    }

    private void LoadParams(CorrectionParams p)
    {
        _syncing = true;
        switch (_kind)
        {
            case CorrectionKind.HueSaturation:
                HueScrub.Value = p.P0;
                SatScrub.Value = p.P1;
                LumScrub.Value = p.P2;
                break;
            case CorrectionKind.BrightnessContrast:
                BrightScrub.Value = p.P0;
                ContrastScrub.Value = p.P1;
                break;
            case CorrectionKind.Levels:
                InBlackScrub.Value = Math.Round(p.P0 * 255.0);
                GammaScrub.Value = p.P1 > 0.01f ? p.P1 : 1.0;
                InWhiteScrub.Value = Math.Round(p.P2 * 255.0);
                OutBlackScrub.Value = Math.Round(p.P3 * 255.0);
                OutWhiteScrub.Value = Math.Round(p.P4 * 255.0);
                break;
        }
        _syncing = false;
    }

    public CorrectionParams ReadParams() => _kind switch
    {
        CorrectionKind.HueSaturation => new CorrectionParams(_kind,
            (float)HueScrub.Value, (float)SatScrub.Value, (float)LumScrub.Value, 0f, 1f),
        CorrectionKind.BrightnessContrast => new CorrectionParams(_kind,
            (float)BrightScrub.Value, (float)ContrastScrub.Value, 0f, 0f, 1f),
        CorrectionKind.Levels => new CorrectionParams(_kind,
            (float)(InBlackScrub.Value / 255.0),
            (float)GammaScrub.Value,
            (float)(InWhiteScrub.Value / 255.0),
            (float)(OutBlackScrub.Value / 255.0),
            (float)(OutWhiteScrub.Value / 255.0)),
        _ => new CorrectionParams(_kind)
    };

    private void OnScrubChanged(object? sender, AvaloniaPropertyChangedEventArgs e)
    {
        if (_syncing || e.Property != Controls.ScrubBar.ValueProperty) return;
        _onPreview(ReadParams());
    }

    private void OnReset(object? sender, RoutedEventArgs e)
    {
        var def = CorrectionParams.DefaultFor(_kind);
        LoadParams(def);
        _onPreview(def);
    }

    private void OnCancel(object? sender, RoutedEventArgs e) => Close(null);

    private void OnOk(object? sender, RoutedEventArgs e) => Close(ReadParams());
}
