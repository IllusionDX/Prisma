using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Rendering.Composition;
using Avalonia.Threading;
using Prisma.Presentation.ViewModels;
using EngineRect = Prisma.Engine.Models.PixelRect;

namespace Prisma.App.Controls;

/// <summary>
/// Live miniature canvas preview sharing the main presenter's GPU CompositionDrawingSurface
/// (zero readback!) or WriteableBitmap fallback.
/// </summary>
public sealed class NavigatorPreviewControl : Panel
{
    private static readonly IBrush BgBrush = new SolidColorBrush(Color.Parse("#141414"));
    private static readonly IBrush CheckerLight = new SolidColorBrush(Color.Parse("#C4C4C4"));
    private static readonly Pen FramePen = new(new SolidColorBrush(Color.Parse("#2B2B2B")), 1.0);
    private static readonly Pen ViewportPen = new(new SolidColorBrush(Color.Parse("#D94B4B")), 1.5);

    private sealed class NavigatorBackdropControl : Control
    {
        private readonly NavigatorPreviewControl _owner;

        public NavigatorBackdropControl(NavigatorPreviewControl owner)
        {
            _owner = owner;
            IsHitTestVisible = false;
        }

        public override void Render(DrawingContext context) => _owner.RenderBackdrop(context);
    }

    private sealed class NavigatorOverlayControl : Control
    {
        private readonly NavigatorPreviewControl _owner;

        public NavigatorOverlayControl(NavigatorPreviewControl owner)
        {
            _owner = owner;
            IsHitTestVisible = false;
        }

        public override void Render(DrawingContext context) => _owner.RenderOverlay(context);
    }

    private readonly NavigatorBackdropControl _backdrop;
    private readonly Border _gpuHost;
    private readonly NavigatorOverlayControl _overlay;
    private WorkspaceViewModel? _vm;
    private ICanvasPresenter? _presenter;
    private CompositionSurfaceVisual? _gpuVisual;
    private bool _attached;
    private bool _dragging;

    public NavigatorPreviewControl()
    {
        MinHeight = 48;
        ClipToBounds = true;
        Background = Brushes.Transparent;
        Cursor = new Cursor(StandardCursorType.Hand);

        _backdrop = new NavigatorBackdropControl(this);
        _gpuHost = new Border { IsHitTestVisible = false, ClipToBounds = true, Background = Brushes.Transparent };
        _overlay = new NavigatorOverlayControl(this);
        Children.Add(_backdrop);
        Children.Add(_gpuHost);
        Children.Add(_overlay);
    }

    public void AttachPresenter(ICanvasPresenter presenter)
    {
        if (_presenter is not null)
        {
            _presenter.ModeChanged -= OnPresenterModeChanged;
            _presenter.OverviewInvalidated -= InvalidateAll;
        }

        _presenter = presenter;
        _presenter.ModeChanged += OnPresenterModeChanged;
        _presenter.OverviewInvalidated += InvalidateAll;
        SyncGpuVisual();
        InvalidateAll();
    }

    public void DetachGpuSurface()
    {
        if (_gpuVisual is not null)
            _gpuVisual.Surface = null;
        ElementComposition.SetElementChildVisual(_gpuHost, null);
        _gpuVisual = null;
    }

    private void OnPresenterModeChanged()
    {
        SyncGpuVisual();
        InvalidateAll();
    }

    protected override void OnAttachedToVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnAttachedToVisualTree(e);
        _attached = true;
        SyncGpuVisual();
        if (_gpuVisual is null)
        {
            Dispatcher.UIThread.Post(() =>
            {
                if (_attached && _gpuVisual is null)
                {
                    SyncGpuVisual();
                    InvalidateAll();
                }
            }, DispatcherPriority.Loaded);
        }
    }

    protected override void OnDetachedFromVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnDetachedFromVisualTree(e);
        _attached = false;
        // Keep _gpuVisual attached to _gpuHost across dock reparenting so live reflow
        // never flashes a blank/black frame; definitive teardown runs in DetachGpuSurface().
    }

    protected override void OnSizeChanged(SizeChangedEventArgs e)
    {
        base.OnSizeChanged(e);
        UpdateGpuVisualLayout();
        InvalidateAll();
    }

    protected override void OnDataContextChanged(EventArgs e)
    {
        base.OnDataContextChanged(e);
        if (_vm is not null)
        {
            _vm.DirtyRectsAvailable -= OnDirty;
            _vm.FullRefreshRequested -= OnFullRefresh;
            _vm.ViewportChanged -= OnViewportChanged;
        }

        _vm = DataContext as WorkspaceViewModel;
        if (_vm is not null)
        {
            _vm.DirtyRectsAvailable += OnDirty;
            _vm.FullRefreshRequested += OnFullRefresh;
            _vm.ViewportChanged += OnViewportChanged;
            SyncGpuVisual();
            InvalidateAll();
        }
    }

    private void OnDirty(IReadOnlyList<EngineRect> _) => InvalidateAll();
    private void OnFullRefresh()
    {
        SyncGpuVisual();
        InvalidateAll();
    }
    private void OnViewportChanged()
    {
        UpdateGpuVisualLayout();
        _overlay.InvalidateVisual();
    }

    private void InvalidateAll()
    {
        _backdrop.InvalidateVisual();
        _overlay.InvalidateVisual();
    }

    private void SyncGpuVisual()
    {
        if (!_attached) return;

        var surface = _presenter?.SharedGpuSurface;
        if (surface is null)
        {
            if (_gpuVisual is not null)
            {
                ElementComposition.SetElementChildVisual(_gpuHost, null);
                _gpuVisual = null;
            }
            return;
        }

        if (_gpuVisual is not null && ReferenceEquals(_gpuVisual.Surface, surface))
        {
            UpdateGpuVisualLayout();
            return;
        }

        var hostVisual = ElementComposition.GetElementVisual(_gpuHost);
        if (hostVisual is null) return;

        _gpuVisual = hostVisual.Compositor.CreateSurfaceVisual();
        _gpuVisual.Surface = surface;
        _gpuVisual.RenderOptions = new RenderOptions { BitmapInterpolationMode = BitmapInterpolationMode.MediumQuality };
        ElementComposition.SetElementChildVisual(_gpuHost, _gpuVisual);
        UpdateGpuVisualLayout();
    }

    private void UpdateGpuVisualLayout()
    {
        if (_gpuVisual is null) return;
        var (imgRect, fit) = ComputeImageRect();
        if (fit <= 0)
        {
            _gpuVisual.Visible = false;
            return;
        }
        _gpuVisual.Visible = true;
        _gpuVisual.Offset = new Vector3D(imgRect.X, imgRect.Y, 0);
        _gpuVisual.Size = new Vector(imgRect.Width, imgRect.Height);
    }

    private (Rect ImageRect, double Fit) ComputeImageRect()
    {
        if (_vm is null || Bounds.Width <= 4 || Bounds.Height <= 4)
            return (default, 0);

        double docW = _vm.Engine.Width;
        double docH = _vm.Engine.Height;
        if (docW <= 0 || docH <= 0) return (default, 0);

        double pad = 6.0;
        double fit = Math.Min((Bounds.Width - pad * 2) / docW, (Bounds.Height - pad * 2) / docH);
        double sw = docW * fit;
        double sh = docH * fit;
        return (new Rect((Bounds.Width - sw) * 0.5, (Bounds.Height - sh) * 0.5, sw, sh), fit);
    }

    private void RenderBackdrop(DrawingContext context)
    {
        var outer = new RoundedRect(new Rect(0.5, 0.5, Math.Max(0, Bounds.Width - 1), Math.Max(0, Bounds.Height - 1)), 4);
        context.DrawRectangle(BgBrush, FramePen, outer);

        if (_vm is null || _presenter is null) return;
        var (imgRect, fit) = ComputeImageRect();
        if (fit <= 0) return;

        context.FillRectangle(CheckerLight, imgRect);
        if (!_presenter.IsGpuDirect)
        {
            using (context.PushRenderOptions(new RenderOptions { BitmapInterpolationMode = BitmapInterpolationMode.MediumQuality }))
            {
                _presenter.DrawOverview(context, _vm.Engine, imgRect, fit);
            }
        }
    }

    private void RenderOverlay(DrawingContext context)
    {
        if (_vm is null || _presenter is null) return;
        var outer = new RoundedRect(new Rect(0.5, 0.5, Math.Max(0, Bounds.Width - 1), Math.Max(0, Bounds.Height - 1)), 4);
        var (imgRect, fit) = ComputeImageRect();
        if (fit <= 0) return;

        context.DrawRectangle(null, FramePen, imgRect);

        var (tl, tr, br, bl) = _vm.Viewport.VisibleDocumentQuad();
        var geo = new StreamGeometry();
        using (var ctx = geo.Open())
        {
            ctx.BeginFigure(new Point(imgRect.X + tl.X * fit, imgRect.Y + tl.Y * fit), isFilled: false);
            ctx.LineTo(new Point(imgRect.X + tr.X * fit, imgRect.Y + tr.Y * fit));
            ctx.LineTo(new Point(imgRect.X + br.X * fit, imgRect.Y + br.Y * fit));
            ctx.LineTo(new Point(imgRect.X + bl.X * fit, imgRect.Y + bl.Y * fit));
            ctx.EndFigure(isClosed: true);
        }

        using (context.PushClip(outer))
        {
            context.DrawGeometry(null, ViewportPen, geo);
        }
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (_vm is null || !e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
        _dragging = true;
        e.Pointer.Capture(this);
        CenterAt(e.GetPosition(this));
        e.Handled = true;
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (!_dragging) return;
        CenterAt(e.GetPosition(this));
        e.Handled = true;
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (!_dragging) return;
        _dragging = false;
        e.Pointer.Capture(null);
        e.Handled = true;
    }

    private void CenterAt(Point p)
    {
        if (_vm is null) return;
        var (imgRect, fit) = ComputeImageRect();
        if (fit <= 0) return;

        double docX = Math.Clamp((p.X - imgRect.X) / fit, 0, _vm.Engine.Width);
        double docY = Math.Clamp((p.Y - imgRect.Y) / fit, 0, _vm.Engine.Height);
        _vm.Viewport.CenterOn(docX, docY);
        _vm.NotifyViewportChanged();
    }
}
