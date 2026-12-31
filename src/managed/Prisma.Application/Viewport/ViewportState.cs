namespace Prisma.Application.Viewport;

/// <summary>
/// Pure 2D camera state for mapping between viewport pixels and document pixels,
/// supporting pan, zoom, arbitrary view rotation around viewport center, and H/V view flips.
/// </summary>
public sealed class ViewportState
{
    public const double MinZoom = 0.05;
    public const double MaxZoom = 32.0;

    public double Zoom { get; private set; } = 1.0;
    public double PanX { get; private set; }
    public double PanY { get; private set; }
    public double RotationDegrees { get; private set; }
    public double RotationRadians => RotationDegrees * (Math.PI / 180.0);
    public bool FlipHorizontal { get; private set; }
    public bool FlipVertical { get; private set; }
    public int FlipFlags => (FlipHorizontal ? 1 : 0) | (FlipVertical ? 2 : 0);
    public double ViewportWidth { get; private set; }
    public double ViewportHeight { get; private set; }

    public void RestoreCamera(double panX, double panY, double zoom,
                              double rotationDegrees, bool flipHorizontal, bool flipVertical)
    {
        PanX = panX;
        PanY = panY;
        Zoom = Math.Clamp(zoom, MinZoom, MaxZoom);
        RotationDegrees = rotationDegrees;
        FlipHorizontal = flipHorizontal;
        FlipVertical = flipVertical;
    }

    public void SetViewportSize(double width, double height)
    {
        double newW = Math.Max(0, width);
        double newH = Math.Max(0, height);
        // Keep the document center anchored in place when docks or the window resize.
        if (ViewportWidth > 0 && ViewportHeight > 0 && newW > 0 && newH > 0)
        {
            PanX += (newW - ViewportWidth) * 0.5;
            PanY += (newH - ViewportHeight) * 0.5;
        }
        ViewportWidth = newW;
        ViewportHeight = newH;
    }

    private (double Vx, double Vy) ScreenToView(double screenX, double screenY)
    {
        double cx = ViewportWidth * 0.5;
        double cy = ViewportHeight * 0.5;
        double dx = screenX - cx;
        double dy = screenY - cy;

        if (Math.Abs(RotationDegrees) > 1e-6)
        {
            double rad = -RotationRadians;
            double ca = Math.Cos(rad);
            double sa = Math.Sin(rad);
            double rx = dx * ca - dy * sa;
            double ry = dx * sa + dy * ca;
            dx = rx;
            dy = ry;
        }

        if (FlipHorizontal) dx = -dx;
        if (FlipVertical) dy = -dy;
        return (dx + cx, dy + cy);
    }

    private (double Sx, double Sy) ViewToScreen(double viewX, double viewY)
    {
        double cx = ViewportWidth * 0.5;
        double cy = ViewportHeight * 0.5;
        double dx = viewX - cx;
        double dy = viewY - cy;

        if (FlipHorizontal) dx = -dx;
        if (FlipVertical) dy = -dy;

        if (Math.Abs(RotationDegrees) > 1e-6)
        {
            double rad = RotationRadians;
            double ca = Math.Cos(rad);
            double sa = Math.Sin(rad);
            double rx = dx * ca - dy * sa;
            double ry = dx * sa + dy * ca;
            dx = rx;
            dy = ry;
        }

        return (dx + cx, dy + cy);
    }

    public (double DocX, double DocY) ScreenToDocument(double screenX, double screenY)
    {
        var (vx, vy) = ScreenToView(screenX, screenY);
        return ((vx - PanX) / Zoom, (vy - PanY) / Zoom);
    }

    public (double ScreenX, double ScreenY) DocumentToScreen(double docX, double docY)
    {
        double vx = docX * Zoom + PanX;
        double vy = docY * Zoom + PanY;
        return ViewToScreen(vx, vy);
    }

    /// <summary>
    /// Axis-aligned bounding box in document coordinates covering the current viewport
    /// (accounts for view rotation and flips).
    /// </summary>
    public (double X, double Y, double Width, double Height) VisibleDocumentRect()
    {
        if (ViewportWidth <= 0 || ViewportHeight <= 0 || Zoom <= 0)
            return (0, 0, 0, 0);

        var c0 = ScreenToDocument(0, 0);
        var c1 = ScreenToDocument(ViewportWidth, 0);
        var c2 = ScreenToDocument(ViewportWidth, ViewportHeight);
        var c3 = ScreenToDocument(0, ViewportHeight);

        double minX = Math.Min(Math.Min(c0.DocX, c1.DocX), Math.Min(c2.DocX, c3.DocX));
        double maxX = Math.Max(Math.Max(c0.DocX, c1.DocX), Math.Max(c2.DocX, c3.DocX));
        double minY = Math.Min(Math.Min(c0.DocY, c1.DocY), Math.Min(c2.DocY, c3.DocY));
        double maxY = Math.Max(Math.Max(c0.DocY, c1.DocY), Math.Max(c2.DocY, c3.DocY));
        return (minX, minY, maxX - minX, maxY - minY);
    }

    /// <summary>
    /// Exact 4 viewport corners mapped into document coordinates (TL, TR, BR, BL)
    /// so the Navigator draws an accurate rotated red viewport polygon!
    /// </summary>
    public ((double X, double Y) TL, (double X, double Y) TR, (double X, double Y) BR, (double X, double Y) BL) VisibleDocumentQuad()
    {
        return (
            ScreenToDocument(0, 0),
            ScreenToDocument(ViewportWidth, 0),
            ScreenToDocument(ViewportWidth, ViewportHeight),
            ScreenToDocument(0, ViewportHeight)
        );
    }

    public void CenterOn(double docX, double docY)
    {
        if (ViewportWidth <= 0 || ViewportHeight <= 0) return;
        PanX = ViewportWidth * 0.5 - docX * Zoom;
        PanY = ViewportHeight * 0.5 - docY * Zoom;
    }

    public void PanBy(double deltaScreenX, double deltaScreenY)
    {
        // Transform screen-space pan delta into unrotated/unflipped view space
        // so dragging always moves the canvas directly under the user's hand!
        double dx = deltaScreenX;
        double dy = deltaScreenY;
        if (Math.Abs(RotationDegrees) > 1e-6)
        {
            double rad = -RotationRadians;
            double ca = Math.Cos(rad);
            double sa = Math.Sin(rad);
            double rx = dx * ca - dy * sa;
            double ry = dx * sa + dy * ca;
            dx = rx;
            dy = ry;
        }
        if (FlipHorizontal) dx = -dx;
        if (FlipVertical) dy = -dy;
        PanX += dx;
        PanY += dy;
    }

    public void SetZoom(double targetZoom)
    {
        double clamped = Math.Clamp(targetZoom, MinZoom, MaxZoom);
        if (Math.Abs(clamped - Zoom) < 1e-9) return;
        ZoomAt(clamped / Zoom, ViewportWidth * 0.5, ViewportHeight * 0.5);
    }

    public void ZoomAt(double factor, double screenPivotX, double screenPivotY)
    {
        double oldZoom = Zoom;
        double newZoom = Math.Clamp(oldZoom * factor, MinZoom, MaxZoom);
        if (Math.Abs(newZoom - oldZoom) < 1e-9) return;

        var (vx, vy) = ScreenToView(screenPivotX, screenPivotY);
        double docX = (vx - PanX) / oldZoom;
        double docY = (vy - PanY) / oldZoom;
        Zoom = newZoom;
        PanX = vx - docX * newZoom;
        PanY = vy - docY * newZoom;
    }

    public void ZoomCenter(double factor) =>
        ZoomAt(factor, ViewportWidth * 0.5, ViewportHeight * 0.5);

    public static double NormalizeAngle(double degrees)
    {
        double a = ((degrees + 180.0) % 360.0 + 360.0) % 360.0 - 180.0;
        if (Math.Abs(a) < 1e-5 || Math.Abs(Math.Abs(a) - 180.0) < 1e-5 && a < 0)
            return Math.Abs(a) < 1e-5 ? 0.0 : 180.0;
        return a;
    }

    public void SetRotation(double degrees) => RotationDegrees = NormalizeAngle(degrees);

    public void RotateBy(double deltaDegrees) => SetRotation(RotationDegrees + deltaDegrees);

    public void ResetRotation() => RotationDegrees = 0.0;

    public void ToggleFlipHorizontal() => FlipHorizontal = !FlipHorizontal;

    public void ToggleFlipVertical() => FlipVertical = !FlipVertical;

    public void ResetRotationAndFlip()
    {
        RotationDegrees = 0.0;
        FlipHorizontal = false;
        FlipVertical = false;
    }

    public void FitToViewport(double viewportWidth, double viewportHeight, int docWidth, int docHeight, double margin = 36.0)
    {
        SetViewportSize(viewportWidth, viewportHeight);
        if (viewportWidth <= 0 || viewportHeight <= 0 || docWidth <= 0 || docHeight <= 0)
            return;

        double rad = Math.Abs(RotationRadians);
        double c = Math.Abs(Math.Cos(rad));
        double s = Math.Abs(Math.Sin(rad));
        double rotW = docWidth * c + docHeight * s;
        double rotH = docWidth * s + docHeight * c;

        double availW = Math.Max(32.0, viewportWidth - margin * 2.0);
        double availH = Math.Max(32.0, viewportHeight - margin * 2.0);
        Zoom = Math.Clamp(Math.Min(availW / rotW, availH / rotH), MinZoom, 1.0);
        PanX = (viewportWidth - docWidth * Zoom) * 0.5;
        PanY = (viewportHeight - docHeight * Zoom) * 0.5;
    }

    public void ResetActualSize(double viewportWidth, double viewportHeight, int docWidth, int docHeight)
    {
        SetViewportSize(viewportWidth, viewportHeight);
        Zoom = 1.0;
        PanX = (viewportWidth - docWidth) * 0.5;
        PanY = (viewportHeight - docHeight) * 0.5;
    }
}
