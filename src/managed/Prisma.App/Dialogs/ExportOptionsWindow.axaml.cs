using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.Media;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Dialogs;

// The export options dialog: the rows the format's writer takes, filled with the options the
// dialog was opened with. It answers with the options and whether the dialog is to open on
// them next time; Cancel answers nothing.
public partial class ExportOptionsWindow : Window
{
    private readonly ExportOptionsViewModel _vm;

    public ExportOptionsWindow() : this("png", new ImageExportOptions(), remember: true, DocumentFormat.Rgb8)
    {
    }

    public ExportOptionsWindow(string format, ImageExportOptions initial, bool remember, DocumentFormat document)
    {
        _vm = new ExportOptionsViewModel(format, initial, document) { Remember = remember };
        InitializeComponent();
        DataContext = _vm;
        Title = _vm.Header;
        ShowAlphaFillSwatch();
        _vm.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(ExportOptionsViewModel.AlphaFill)) ShowAlphaFillSwatch();
        };
    }

    // The swatch is the color the hex field last said: an unreadable field leaves the swatch
    // showing the color the file would actually get.
    private void ShowAlphaFillSwatch()
    {
        ColorRgba fill = _vm.AlphaFill;
        AlphaFillSwatch.Background = new SolidColorBrush(Color.FromRgb(fill.R, fill.G, fill.B));
    }

    private void OnOk(object? sender, RoutedEventArgs e) => Close(_vm.ToAnswer());

    private void OnCancel(object? sender, RoutedEventArgs e) => Close(null);
}
