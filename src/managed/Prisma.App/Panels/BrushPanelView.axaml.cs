using Avalonia.Controls;
using Avalonia.Interactivity;
using Prisma.App.Dialogs;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Panels;

public partial class BrushPanelView : UserControl
{
    private SubToolDetailWindow? _detailWindow;

    public BrushPanelView()
    {
        InitializeComponent();
    }

    private void OnOpenSubToolDetail(object? sender, RoutedEventArgs e)
    {
        if (DataContext is not WorkspaceViewModel vm) return;

        if (_detailWindow is { IsVisible: true })
        {
            _detailWindow.Activate();
            return;
        }

        _detailWindow = new SubToolDetailWindow(vm);
        _detailWindow.Closed += (_, _) => _detailWindow = null;

        if (TopLevel.GetTopLevel(this) is Window owner)
            _detailWindow.Show(owner);
        else
            _detailWindow.Show();
    }
}
