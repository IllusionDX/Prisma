using Avalonia.Controls;
using Prisma.App.Controls;

namespace Prisma.App.Panels;

public partial class NavigatorPanelView : UserControl
{
    public NavigatorPanelView()
    {
        InitializeComponent();
    }

    public void AttachBitmapSource(ICanvasPresenter presenter) =>
        PreviewControl.AttachPresenter(presenter);

    public void DetachGpuSurface() =>
        PreviewControl.DetachGpuSurface();
}
