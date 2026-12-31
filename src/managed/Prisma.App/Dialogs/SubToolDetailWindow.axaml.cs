using System.ComponentModel;
using System.Runtime.InteropServices;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Media;
using Prisma.App.Controls;
using Prisma.Application.Settings;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Dialogs;

public partial class SubToolDetailWindow : Window
{
    private readonly WorkspaceViewModel? _vm;
    private bool _syncingCurves;

    [LibraryImport("dwmapi.dll")]
    private static partial int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);

    public SubToolDetailWindow()
    {
        InitializeComponent();
    }

    public SubToolDetailWindow(WorkspaceViewModel viewModel)
    {
        _vm = viewModel;
        DataContext = viewModel;
        InitializeComponent();

        var ink = new ColorRgba(24, 24, 30, 255);
        EngineStrokePreview.Attach(_vm.Brush, ink);
        AaTipPreview.Attach(_vm.Brush, ink);
        TipShapePreview.Attach(_vm.Brush, ink);
        LiveScratchpad.Attach(_vm.Brush, _vm.Color.ActiveColor);

        SyncCurveEditorsFromSubTool();

        SizeCurveEditor.CurveChanged += pts =>
        {
            if (_syncingCurves || _vm is null) return;
            _vm.Brush.SetPressureSizeCurve(ToFloatPairs(pts));
        };

        OpacityCurveEditor.CurveChanged += pts =>
        {
            if (_syncingCurves || _vm is null) return;
            _vm.Brush.SetPressureOpacityCurve(ToFloatPairs(pts));
        };

        _vm.Brush.PropertyChanged += OnBrushPropertyChanged;

        Closed += (_, _) =>
        {
            if (_vm is not null)
                _vm.Brush.PropertyChanged -= OnBrushPropertyChanged;
            EngineStrokePreview.Dispose();
            AaTipPreview.Dispose();
            TipShapePreview.Dispose();
            LiveScratchpad.Dispose();
        };
    }

    protected override void OnOpened(EventArgs e)
    {
        base.OnOpened(e);
        if (OperatingSystem.IsWindows() && TryGetPlatformHandle()?.Handle is { } hwnd && hwnd != IntPtr.Zero)
        {
            int dark = 1;
            _ = DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, ref dark, sizeof(int));
            int captionColor = 0x00202020; // BGR for #202020
            _ = DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, ref captionColor, sizeof(int));
        }
    }

    private void OnBrushPropertyChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(BrushViewModel.ActiveSubTool) or nameof(BrushViewModel.ActiveSubToolName))
            SyncCurveEditorsFromSubTool();
    }

    private void SyncCurveEditorsFromSubTool()
    {
        if (_vm?.Brush.ActiveSubTool is null) return;
        _syncingCurves = true;
        try
        {
            SizeCurveEditor.SetPoints(FromFloatPairs(_vm.Brush.ActiveSubTool.PressureSizeCurve));
            OpacityCurveEditor.SetPoints(FromFloatPairs(_vm.Brush.ActiveSubTool.PressureOpacityCurve));
        }
        finally
        {
            _syncingCurves = false;
        }
    }

    private static List<CurveControlPoint> FromFloatPairs(float[]? pairs)
    {
        if (pairs is null || pairs.Length < 4)
            return AppSettings.LinearCurve();
        var list = new List<CurveControlPoint>(pairs.Length / 2);
        for (int i = 0; i + 1 < pairs.Length; i += 2)
            list.Add(new CurveControlPoint(pairs[i], pairs[i + 1]));
        return list;
    }

    private static float[] ToFloatPairs(IReadOnlyList<CurveControlPoint> pts)
    {
        var arr = new float[pts.Count * 2];
        for (int i = 0; i < pts.Count; i++)
        {
            arr[i * 2] = pts[i].X;
            arr[i * 2 + 1] = pts[i].Y;
        }
        return arr;
    }

    private void OnParamHover(object? sender, PointerEventArgs e)
    {
        if (_vm is null || sender is not Control { Tag: string tag }) return;
        int sep = tag.IndexOf('|');
        if (sep <= 0) return;
        _vm.Brush.SetParameterHelp(tag[..sep], tag[(sep + 1)..]);
    }

    private void OnSizeCurveLinear(object? sender, RoutedEventArgs e) => ApplySizeCurve(AppSettings.LinearCurve());
    private void OnSizeCurveSoft(object? sender, RoutedEventArgs e) => ApplySizeCurve(AppSettings.SoftCurve());
    private void OnSizeCurveGPen(object? sender, RoutedEventArgs e) => ApplySizeCurve(
    [
        new CurveControlPoint(0.0f, 0.0f),
        new CurveControlPoint(0.28f, 0.14f),
        new CurveControlPoint(0.68f, 0.62f),
        new CurveControlPoint(1.0f, 1.0f)
    ]);

    private void ApplySizeCurve(List<CurveControlPoint> pts)
    {
        if (_vm is null) return;
        SizeCurveEditor.SetPoints(pts);
        _vm.Brush.SetPressureSizeCurve(ToFloatPairs(pts));
    }

    private void OnOpacityCurveLinear(object? sender, RoutedEventArgs e) => ApplyOpacityCurve(AppSettings.LinearCurve());
    private void OnOpacityCurveSoft(object? sender, RoutedEventArgs e) => ApplyOpacityCurve(AppSettings.SoftCurve());
    private void OnOpacityCurveFirm(object? sender, RoutedEventArgs e) => ApplyOpacityCurve(AppSettings.FirmCurve());

    private void ApplyOpacityCurve(List<CurveControlPoint> pts)
    {
        if (_vm is null) return;
        OpacityCurveEditor.SetPoints(pts);
        _vm.Brush.SetPressureOpacityCurve(ToFloatPairs(pts));
    }

    private void OnGapNarrow(object? sender, RoutedEventArgs e) { if (_vm is not null) _vm.Brush.Spacing = 0.06; }
    private void OnGapNormal(object? sender, RoutedEventArgs e) { if (_vm is not null) _vm.Brush.Spacing = 0.15; }
    private void OnGapWide(object? sender, RoutedEventArgs e) { if (_vm is not null) _vm.Brush.Spacing = 0.45; }

    private void OnScratchpadToggled(object? sender, RoutedEventArgs e)
    {
        if (ScratchpadPane is null || ScratchpadToggle is null) return;
        ScratchpadPane.IsVisible = ScratchpadToggle.IsChecked ?? true;
    }

    private void OnBackdropLight(object? sender, RoutedEventArgs e) => LiveScratchpad.Backdrop = ScratchpadBackdrop.LightPaper;
    private void OnBackdropDark(object? sender, RoutedEventArgs e) => LiveScratchpad.Backdrop = ScratchpadBackdrop.DarkSlate;
    private void OnBackdropChecker(object? sender, RoutedEventArgs e) => LiveScratchpad.Backdrop = ScratchpadBackdrop.Checkerboard;
    private void OnClearScratchpad(object? sender, RoutedEventArgs e) => LiveScratchpad.Clear();

    private void OnScratchSwatchClick(object? sender, RoutedEventArgs e)
    {
        if (sender is Button { Tag: string hex } && Color.TryParse(hex, out var c))
        {
            var rgba = new ColorRgba(c.R, c.G, c.B, 255);
            LiveScratchpad.InkColor = rgba;
            EngineStrokePreview.SetInkColor(rgba);
        }
    }
}
