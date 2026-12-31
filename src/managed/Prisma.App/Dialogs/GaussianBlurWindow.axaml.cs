using Avalonia;
using Avalonia.Controls;
using Avalonia.Interactivity;

namespace Prisma.App.Dialogs;

public partial class GaussianBlurWindow : Window
{
    private readonly Action<float> _onPreview;
    private bool _committed;

    public GaussianBlurWindow() : this(_ => { }) { }

    public GaussianBlurWindow(Action<float> onPreview)
    {
        InitializeComponent();
        _onPreview = onPreview;
        RadiusScrub.PropertyChanged += OnScrubPropertyChanged;
        Opened += (_, _) => PushPreview();
    }

    private void OnScrubPropertyChanged(object? sender, AvaloniaPropertyChangedEventArgs e)
    {
        if (e.Property == Controls.ScrubBar.ValueProperty)
            PushPreview();
    }

    private void OnPreviewToggled(object? sender, RoutedEventArgs e) => PushPreview();

    private void PushPreview()
    {
        float radius = PreviewCheck.IsChecked == true ? (float)RadiusScrub.Value : 0f;
        _onPreview(radius);
    }

    private void OnCancel(object? sender, RoutedEventArgs e)
    {
        _committed = false;
        Close(false);
    }

    private void OnOk(object? sender, RoutedEventArgs e)
    {
        // Ensure final radius is applied even if Preview was unchecked.
        _onPreview((float)RadiusScrub.Value);
        _committed = true;
        Close(true);
    }

    protected override void OnClosed(EventArgs e)
    {
        RadiusScrub.PropertyChanged -= OnScrubPropertyChanged;
        base.OnClosed(e);
    }

    public bool Committed => _committed;
}
