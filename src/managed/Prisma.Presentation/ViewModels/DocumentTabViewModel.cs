using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Engine;

namespace Prisma.Presentation.ViewModels;

public sealed partial class DocumentTabViewModel : ObservableObject
{
    private readonly Action<DocumentTabViewModel> _onSelect;
    private readonly Func<DocumentTabViewModel, Task> _onClose;

    public PrismaEngine Engine { get; }

    [ObservableProperty] private string? _documentPath;
    [ObservableProperty] private string _documentName = "Untitled";
    [ObservableProperty] private bool _isModified;
    [ObservableProperty] private bool _isActive;

    // Saved per-tab camera state so switching tabs preserves pan, zoom, rotation, and flip.
    public bool HasCameraState { get; set; }
    public double PanX { get; set; }
    public double PanY { get; set; }
    public double Zoom { get; set; } = 1.0;
    public double RotationDegrees { get; set; }
    public bool FlipHorizontal { get; set; }
    public bool FlipVertical { get; set; }

    public DocumentTabViewModel(
        PrismaEngine engine,
        string name,
        string? path,
        Action<DocumentTabViewModel> onSelect,
        Func<DocumentTabViewModel, Task> onClose)
    {
        Engine = engine;
        _documentName = name;
        _documentPath = path;
        _onSelect = onSelect;
        _onClose = onClose;
    }

    [RelayCommand]
    private void Select() => _onSelect(this);

    [RelayCommand]
    private Task CloseAsync() => _onClose(this);
}
