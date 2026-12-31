using System.Globalization;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Prisma.Application.Ports;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Dialogs;

// The New document dialog: the canvas in whichever unit is chosen, its resolution, whether
// the bottom layer starts white or empty, and the format the pixels are stored in (a color
// mode and a depth). The values themselves are the view model's; this only moves them
// between the fields and it, so the dialog shows the document that will be made.
public partial class NewDocumentWindow : Window
{
    private readonly NewDocumentViewModel _vm;
    private bool _syncing;

    public NewDocumentWindow() : this(NewDocumentRequest.Default)
    {
    }

    public NewDocumentWindow(NewDocumentRequest initial)
    {
        _vm = new NewDocumentViewModel(initial);
        InitializeComponent();

        _syncing = true;
        SizeUnitBox.ItemsSource = NewDocumentViewModel.SizeUnits;
        ResolutionUnitBox.ItemsSource = NewDocumentViewModel.ResolutionUnits;
        SizeUnitBox.SelectedIndex = 0;
        ResolutionUnitBox.SelectedIndex = 0;
        WhiteBox.IsChecked = _vm.WhitePage;
        TransparentBox.IsChecked = !_vm.WhitePage;
        ColorModeBox.ItemsSource = NewDocumentViewModel.ColorModes;
        DepthBox.ItemsSource = NewDocumentViewModel.ChannelDepths;
        ColorModeBox.SelectedIndex = _vm.ColorModeIndex;
        DepthBox.SelectedIndex = _vm.DepthIndex;
        _syncing = false;
        ShowSizeFields();
        ShowResolutionField();
    }

    protected override void OnOpened(EventArgs e)
    {
        base.OnOpened(e);
        WidthBox.Focus();
        WidthBox.SelectAll();
    }

    private static bool TryParseNumber(string? text, out double value)
    {
        value = 0;
        if (string.IsNullOrWhiteSpace(text)) return false;
        text = text.Trim();
        return double.TryParse(text, NumberStyles.Float, CultureInfo.CurrentCulture, out value)
               || double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out value);
    }

    private void ShowSizeFields()
    {
        bool wasSyncing = _syncing;
        _syncing = true;
        WidthBox.Text = _vm.WidthValue.ToString("0.##", CultureInfo.CurrentCulture);
        HeightBox.Text = _vm.HeightValue.ToString("0.##", CultureInfo.CurrentCulture);
        _syncing = wasSyncing;
    }

    private void ShowResolutionField()
    {
        bool wasSyncing = _syncing;
        _syncing = true;
        ResolutionBox.Text = _vm.ResolutionValue.ToString(
            _vm.ResolutionDecimals == 0 ? "0" : "0.00", CultureInfo.CurrentCulture);
        _syncing = wasSyncing;
    }

    // Reading the fields back: the unit in force is what turns them into pixels. A field that
    // cannot be read goes back to the value the document has.
    private void ApplySizeFields()
    {
        if (_syncing) return;
        bool readable = false;
        if (TryParseNumber(WidthBox.Text, out double width))
        {
            _vm.WidthValue = Math.Max(0, width);
            readable = true;
        }
        if (TryParseNumber(HeightBox.Text, out double height))
        {
            _vm.HeightValue = Math.Max(0, height);
            readable = true;
        }
        if (readable) _vm.AdoptSize();
        ShowSizeFields();
    }

    private void ApplyResolutionFields()
    {
        if (_syncing) return;
        if (TryParseNumber(ResolutionBox.Text, out double resolution))
        {
            _vm.ResolutionValue = Math.Max(0, resolution);
            _vm.AdoptResolution();
            // The physical size holds, so the pixels follow the new resolution.
            _vm.AdoptSize();
            ShowSizeFields();
        }
        ShowResolutionField();
    }

    private void OnSizeFieldLostFocus(object? sender, FocusChangedEventArgs e) => ApplySizeFields();

    private void OnResolutionFieldLostFocus(object? sender, FocusChangedEventArgs e) => ApplyResolutionFields();

    private void OnSizeUnitChanged(object? sender, SelectionChangedEventArgs e)
    {
        if (_syncing || SizeUnitBox.SelectedIndex < 0) return;
        _vm.ChooseSizeUnit(SizeUnitBox.SelectedIndex);
        ShowSizeFields();
    }

    private void OnResolutionUnitChanged(object? sender, SelectionChangedEventArgs e)
    {
        if (_syncing || ResolutionUnitBox.SelectedIndex < 0) return;
        _vm.ChooseResolutionUnit(ResolutionUnitBox.SelectedIndex);
        ShowResolutionField();
        ShowSizeFields();
    }

    private void OnBackgroundChanged(object? sender, RoutedEventArgs e)
    {
        if (_syncing) return;
        _vm.WhitePage = WhiteBox.IsChecked == true;
    }

    private void OnFormatChanged(object? sender, SelectionChangedEventArgs e)
    {
        if (_syncing) return;
        if (ColorModeBox.SelectedIndex >= 0) _vm.ColorModeIndex = ColorModeBox.SelectedIndex;
        if (DepthBox.SelectedIndex >= 0) _vm.DepthIndex = DepthBox.SelectedIndex;
    }

    private void OnOk(object? sender, RoutedEventArgs e)
    {
        ApplySizeFields();
        ApplyResolutionFields();
        Close(_vm.Request);
    }

    private void OnCancel(object? sender, RoutedEventArgs e) => Close(null);
}
