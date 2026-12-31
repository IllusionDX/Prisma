using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Prisma.Engine.Models;

namespace Prisma.App.Controls;

/// <summary>
/// Layer row preview: the layer's own pixels over a checkerboard. The engine hands the preview
/// at the box's own pixel size (the view model fits the canvas aspect), so it is drawn one to
/// one, centered, and wherever the layer is transparent the checkerboard shows.
/// </summary>
public sealed class LayerThumbnailControl : Control
{
    public static readonly StyledProperty<LayerThumbnail?> ThumbnailProperty =
        AvaloniaProperty.Register<LayerThumbnailControl, LayerThumbnail?>(nameof(Thumbnail));

    private static readonly IBrush CheckerA = new SolidColorBrush(Color.Parse("#B8B8B8"));
    private static readonly IBrush CheckerB = new SolidColorBrush(Color.Parse("#8C8C8C"));
    private static readonly Pen BorderPen = new(new SolidColorBrush(Color.Parse("#454545")), 1.0);

    private LayerThumbnail? _builtFrom;
    private WriteableBitmap? _bitmap;

    static LayerThumbnailControl()
    {
        AffectsRender<LayerThumbnailControl>(ThumbnailProperty);
    }

    public LayerThumbnailControl()
    {
        Width = 28;
        Height = 20;
    }

    public LayerThumbnail? Thumbnail
    {
        get => GetValue(ThumbnailProperty);
        set => SetValue(ThumbnailProperty, value);
    }

    protected override void OnPropertyChanged(AvaloniaPropertyChangedEventArgs change)
    {
        base.OnPropertyChanged(change);
        if (change.Property != ThumbnailProperty) return;
        if (change.NewValue is LayerThumbnail thumb)
            Build(thumb);
        else
            Release();
    }

    private void Release()
    {
        _bitmap?.Dispose();
        _bitmap = null;
        _builtFrom = null;
    }

    // The preview bytes become a bitmap once per thumbnail; Render only draws it.
    private void Build(LayerThumbnail thumb)
    {
        if (ReferenceEquals(_builtFrom, thumb)) return;
        Release();
        _builtFrom = thumb;
        var bitmap = new WriteableBitmap(new PixelSize(thumb.Width, thumb.Height), new Vector(96, 96),
            PixelFormat.Bgra8888, AlphaFormat.Unpremul);
        using (var fb = bitmap.Lock())
        {
            int rowBytes = thumb.Width * 4;
            var line = new byte[rowBytes];
            for (int y = 0; y < thumb.Height; y++)
            {
                int src = y * rowBytes;
                for (int x = 0; x < thumb.Width; x++)
                {
                    line[x * 4 + 0] = thumb.Rgba[src + x * 4 + 2];   // blue
                    line[x * 4 + 1] = thumb.Rgba[src + x * 4 + 1];   // green
                    line[x * 4 + 2] = thumb.Rgba[src + x * 4 + 0];   // red
                    line[x * 4 + 3] = thumb.Rgba[src + x * 4 + 3];   // alpha
                }
                Marshal.Copy(line, 0, fb.Address + y * fb.RowBytes, rowBytes);
            }
        }
        _bitmap = bitmap;
    }

    public override void Render(DrawingContext context)
    {
        var box = new Rect(Bounds.Size);
        const double cell = 4.0;
        using (context.PushClip(box))
        {
            int cols = (int)Math.Ceiling(box.Width / cell);
            int rows = (int)Math.Ceiling(box.Height / cell);
            for (int r = 0; r < rows; r++)
                for (int c = 0; c < cols; c++)
                    context.FillRectangle(((r + c) & 1) == 0 ? CheckerA : CheckerB,
                        new Rect(c * cell, r * cell, cell, cell));

            if (_bitmap is not null)
            {
                var size = _bitmap.PixelSize;
                double x = Math.Round((box.Width - size.Width) / 2);
                double y = Math.Round((box.Height - size.Height) / 2);
                context.DrawImage(_bitmap, new Rect(0, 0, size.Width, size.Height),
                    new Rect(x, y, size.Width, size.Height));
            }
        }
        context.DrawRectangle(null, BorderPen, new Rect(0.5, 0.5, box.Width - 1, box.Height - 1));
    }
}
