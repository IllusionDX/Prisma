using System.Diagnostics;
using CommunityToolkit.Mvvm.ComponentModel;

namespace Prisma.Presentation.ViewModels;

public sealed partial class StatusViewModel : ObservableObject
{
    private static readonly long PointerThrottleTicks = Stopwatch.Frequency / 20; // ~20 Hz (50 ms)
    private long _lastPointerUpdateTicks;
    private string _lastTabletSource = string.Empty;

    private int _width = 1280;
    private int _height = 720;
    private double _dpi = 300.0;
    private bool _modified;
    private double _zoom = 1.0;
    private string _documentName = "Untitled";

    [ObservableProperty] private string _documentInfo = "1280 × 720 · 300 ppi · RGB 8";
    [ObservableProperty] private string _documentTabTitle = "Untitled";
    [ObservableProperty] private string _zoomText = "100%";
    [ObservableProperty] private string _cursorText = "0, 0";
    [ObservableProperty] private string _pressureText = "pressure 0.000";
    [ObservableProperty] private string _tabletText = "Mouse";
    [ObservableProperty] private string _activeLayerText = "Layer 1";
    [ObservableProperty] private string _rasterBackendBadge = "Auto";
    [ObservableProperty] private string _rasterBackendTooltip = "Brush raster backend (click to switch)";
    [ObservableProperty] private string _presenterBadge = "Bitmap";
    [ObservableProperty] private string _presenterTooltip = "Canvas presentation path";
    [ObservableProperty] private string _windowTitle = "Untitled (1280 × 720px 300dpi 100%) - Prisma";
    // A one-line message about the last document action (a file that would not open, say).
    [ObservableProperty] private string _noticeText = string.Empty;

    public bool HasNotice => NoticeText.Length > 0;

    partial void OnNoticeTextChanged(string value) => OnPropertyChanged(nameof(HasNotice));

    public void ShowNotice(string text) => NoticeText = text;

    public void ClearNotice() => NoticeText = string.Empty;

    public void UpdateDocument(int width, int height, double dpi, bool modified, string activeLayerName,
        string documentName = "Untitled", string formatName = "RGB 8")
    {
        _width = width;
        _height = height;
        _dpi = dpi;
        _modified = modified;
        _documentName = documentName;
        DocumentInfo = $"{width} × {height}  ·  {dpi:0} ppi  ·  {formatName}";
        DocumentTabTitle = modified ? $"{documentName} *" : documentName;
        ActiveLayerText = activeLayerName;
        RefreshWindowTitle();
    }

    public void UpdateZoom(double zoom)
    {
        _zoom = zoom;
        ZoomText = $"{Math.Round(zoom * 100.0):0}%";
        RefreshWindowTitle();
    }

    public void UpdatePointer(double docX, double docY, float? pressure, bool force = false)
    {
        long now = Stopwatch.GetTimestamp();
        if (!force && now - _lastPointerUpdateTicks < PointerThrottleTicks)
            return;
        _lastPointerUpdateTicks = now;

        CursorText = $"{(int)Math.Floor(docX)}, {(int)Math.Floor(docY)}";
        if (pressure.HasValue)
            PressureText = $"pressure {pressure.Value:0.000}";
    }

    public void UpdateTablet(string source, float pressure, bool force = false)
    {
        bool sourceChanged = !string.Equals(_lastTabletSource, source, StringComparison.Ordinal);
        long now = Stopwatch.GetTimestamp();
        if (!force && !sourceChanged && now - _lastPointerUpdateTicks < PointerThrottleTicks)
            return;
        _lastPointerUpdateTicks = now;
        _lastTabletSource = source;

        TabletText = source;
        PressureText = $"pressure {pressure:0.000}";
    }

    public void UpdateRasterBackend(string badge, string description)
    {
        RasterBackendBadge = badge;
        RasterBackendTooltip = $"Brush Rasterizer: {description} (Click to switch backend)";
    }

    public void UpdatePresenter(bool gpuDirect, string description, string? badgeOverride = null)
    {
        PresenterBadge = badgeOverride ?? (gpuDirect ? "GPU Direct" : "Bitmap");
        PresenterTooltip = $"Canvas Presenter: {description}";
    }

    private void RefreshWindowTitle()
    {
        string star = _modified ? " *" : "";
        WindowTitle = $"{_documentName}{star} ({_width} × {_height}px {_dpi:0}dpi {Math.Round(_zoom * 100.0):0}%) - Prisma";
    }
}
