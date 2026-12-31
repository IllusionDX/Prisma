using System.Globalization;
using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Prisma.Engine;
using Prisma.Engine.Models;
using Prisma.Presentation.ViewModels;

namespace Prisma.App.Controls;

public enum BrushPreviewMode
{
    StrokeBanner,
    TipDab
}

/// <summary>
/// Real C++ Classic-engine-rendered brush preview.
/// Renders either a CSP-style split light/dark S-curve stroke banner or a centered single-dab tip preview
/// using an isolated offscreen PrismaEngine instance so every brush parameter, curve, scatter, and texture is authentic.
/// </summary>
public sealed class EngineBrushPreviewControl : Control, IDisposable
{
    public static readonly StyledProperty<BrushPreviewMode> ModeProperty =
        AvaloniaProperty.Register<EngineBrushPreviewControl, BrushPreviewMode>(nameof(Mode), BrushPreviewMode.StrokeBanner);

    public static readonly StyledProperty<string?> SubToolLabelProperty =
        AvaloniaProperty.Register<EngineBrushPreviewControl, string?>(nameof(SubToolLabel));

    public BrushPreviewMode Mode
    {
        get => GetValue(ModeProperty);
        set => SetValue(ModeProperty, value);
    }

    public string? SubToolLabel
    {
        get => GetValue(SubToolLabelProperty);
        set => SetValue(SubToolLabelProperty, value);
    }

    private static readonly IBrush LightHalfBg = new SolidColorBrush(Color.Parse("#B4B4B4"));
    private static readonly IBrush DarkHalfBg = new SolidColorBrush(Color.Parse("#444444"));
    private static readonly IBrush TipBoxBg = new SolidColorBrush(Color.Parse("#3D3D3D"));
    private static readonly IBrush LabelBadgeBg = new SolidColorBrush(Color.FromArgb(165, 24, 24, 24));
    private static readonly IBrush LabelFg = new SolidColorBrush(Color.Parse("#EAEAEA"));
    private static readonly Pen FramePen = new(new SolidColorBrush(Color.Parse("#2B2B2B")), 1.0);

    private PrismaEngine? _engine;
    private WriteableBitmap? _bitmap;
    private byte[]? _rgbaScratch;
    private int _renderW;
    private int _renderH;
    private BrushViewModel? _brushVm;
    private ColorRgba _inkColor = new(24, 24, 30, 255);
    private bool _disposed;

    public void Attach(BrushViewModel brushVm, ColorRgba inkColor)
    {
        if (_brushVm is not null)
            _brushVm.BrushParametersChanged -= RefreshPreview;

        _brushVm = brushVm;
        _inkColor = inkColor;
        _brushVm.BrushParametersChanged += RefreshPreview;
        RefreshPreview();
    }

    public void SetInkColor(ColorRgba inkColor)
    {
        _inkColor = inkColor;
        RefreshPreview();
    }

    public void RefreshPreview()
    {
        if (_disposed || _brushVm is null) return;

        int targetW = Mode == BrushPreviewMode.StrokeBanner ? 440 : 120;
        int targetH = Mode == BrushPreviewMode.StrokeBanner ? 68 : 96;
        EnsureEngine(targetW, targetH);
        if (_engine is null || _bitmap is null || _rgbaScratch is null) return;

        // Clear to transparent so the split light/dark backdrop shows through cleanly.
        _engine.Reset(targetW, targetH, 72.0, new ColorRgba(0, 0, 0, 0));

        // Clamp preview brush size proportionally so even a 400px brush fits nicely inside the banner/box.
        double origSize = _brushVm.Size;
        float previewSize = Mode == BrushPreviewMode.StrokeBanner
            ? (float)Math.Clamp(Math.Log2(Math.Max(1.0, origSize) + 1.0) * 3.1, 1.5, 22.0)
            : (float)Math.Clamp(Math.Log2(Math.Max(1.0, origSize) + 1.0) * 7.2, 2.0, 56.0);

        // Render with dark ink on light/dark split banner or white ink on TipDab dark slate box.
        ColorRgba drawColor = Mode == BrushPreviewMode.TipDab
            ? new ColorRgba(238, 238, 242, 255)
            : (_brushVm.ActiveSubTool?.IsEraser == true ? new ColorRgba(230, 230, 235, 255) : _inkColor);

        _brushVm.ApplyTo(_engine.Strokes, drawColor, erase: false, subColor: new ColorRgba(235, 110, 70, 255));

        // Override only the size to the scaled preview diameter, preserving every other parameter & dynamic!
        var cfg = _brushVm.BuildConfig(drawColor, erase: false) with
        {
            Size = previewSize,
            Stabilizer = 0,
            Taper = 0
        };
        _engine.Strokes.ApplyBrush(cfg);
        _engine.Strokes.ApplyClassicExtras(_brushVm.BuildClassicExtras(new ColorRgba(235, 110, 70, 255)));
        var tip = Prisma.Application.Presets.BuiltInBrushTips.Find(_brushVm.TipId);
        if (tip is not null && tip.Width > 1 && tip.Height > 1)
            _engine.Strokes.SetBrushTip(tip.Alpha, tip.Width, tip.Height);
        else
            _engine.Strokes.SetBrushTip([], 0, 0);

        var dualTip = Prisma.Application.Presets.BuiltInBrushTips.Find(_brushVm.DualTipId);
        if (_brushVm.DualBrushEnabled && dualTip is not null && dualTip.Width > 1 && dualTip.Height > 1)
            _engine.Strokes.SetDualBrushTip(dualTip.Alpha, dualTip.Width, dualTip.Height);
        else
            _engine.Strokes.SetDualBrushTip([], 0, 0);
        // Re-apply texture + dynamics (ApplyBrush clears dynamics to simple linear, so re-sync full dynamics).
        ReapplyDynamicsAndTexture(_brushVm, _engine.Strokes);

        if (Mode == BrushPreviewMode.StrokeBanner)
        {
            const int steps = 84;
            float padX = 28f;
            float usableW = targetW - padX * 2f;
            float midY = targetH * 0.5f;
            float amp = targetH * 0.25f;

            for (int i = 0; i <= steps; i++)
            {
                float t = i / (float)steps;
                float x = padX + t * usableW;
                float y = midY - MathF.Sin(t * MathF.PI * 2f) * amp;
                float p = Math.Clamp(MathF.Sin(t * MathF.PI), 0.04f, 1.0f);
                float timeMs = i * 6f;
                if (i == 0)
                    _engine.Strokes.Begin(x, y, p, timeMs);
                else
                    _engine.Strokes.Move(x, y, p, timeMs);
            }
            _engine.Strokes.End();
        }
        else
        {
            float cx = targetW * 0.5f;
            float cy = targetH * 0.5f;
            _engine.Strokes.Begin(cx, cy, 1.0f, 0f);
            _engine.Strokes.End();
        }

        _engine.Surface.Recomposite();
        using (var fb = _bitmap.Lock())
        {
            _engine.Surface.ReadBgra8Premul(new Prisma.Engine.Models.PixelRect(0, 0, targetW, targetH), fb.Address, fb.RowBytes);
        }

        InvalidateVisual();
    }

    private static void ReapplyDynamicsAndTexture(BrushViewModel vm, StrokeController strokes)
    {
        var tex = Prisma.Application.Presets.BuiltInBrushTextures.Find(vm.TextureId);
        if (tex is not null && vm.TextureDepth > 0.001)
        {
            strokes.SetBrushTexture(
                tex.Alpha, tex.Width, tex.Height,
                (float)Math.Clamp(vm.TextureScale, 0.1, 8.0),
                (float)(vm.TextureAngle / 360.0),
                (float)Math.Clamp(vm.TextureDepth, 0.0, 1.0),
                vm.TextureInvert);
        }
        else
        {
            strokes.SetBrushTexture([], 0, 0, 1f, 0f, 0f, false);
        }

        strokes.ClearDynamics();
        if (vm.PressureSize)
        {
            float minSize = (float)Math.Clamp(vm.PressureSizeMin, 0.0, 1.0);
            var curve = vm.ActiveSubTool?.PressureSizeCurve;
            if (curve is { Length: >= 4 })
            {
                Span<float> shaped = stackalloc float[curve.Length];
                for (int i = 0; i < curve.Length; i += 2)
                {
                    shaped[i] = curve[i];
                    shaped[i + 1] = minSize + (1.0f - minSize) * curve[i + 1];
                }
                strokes.AddDynamicCurve(DynParam.Size, DynSensor.Pressure, shaped);
            }
            else
            {
                ReadOnlySpan<float> lin = [0f, minSize, 1f, 1f];
                strokes.AddDynamicCurve(DynParam.Size, DynSensor.Pressure, lin);
            }
        }
        if (vm.SpeedSize)
        {
            ReadOnlySpan<float> speedCurve = [0f, 1f, 1f, 0.35f];
            strokes.AddDynamicCurve(DynParam.Size, DynSensor.Speed, speedCurve);
        }
        if (vm.SizeJitter > 0.5)
        {
            float floor = (float)Math.Clamp(1.0 - vm.SizeJitter / 100.0, 0.05, 1.0);
            ReadOnlySpan<float> randCurve = [0f, floor, 1f, 1f];
            strokes.AddDynamicCurve(DynParam.Size, DynSensor.Random, randCurve);
        }
        if (vm.PressureOpacity)
        {
            float minOp = (float)Math.Clamp(vm.PressureOpacityMin, 0.0, 1.0);
            var opCurve = vm.ActiveSubTool?.PressureOpacityCurve;
            if (opCurve is { Length: >= 4 })
            {
                Span<float> shaped = stackalloc float[opCurve.Length];
                for (int i = 0; i < opCurve.Length; i += 2)
                {
                    shaped[i] = opCurve[i];
                    shaped[i + 1] = minOp + (1.0f - minOp) * opCurve[i + 1];
                }
                strokes.AddDynamicCurve(DynParam.Opacity, DynSensor.Pressure, shaped);
            }
            else
            {
                ReadOnlySpan<float> lin = [0f, minOp, 1f, 1f];
                strokes.AddDynamicCurve(DynParam.Opacity, DynSensor.Pressure, lin);
            }
        }
        if (vm.SpeedOpacity)
        {
            ReadOnlySpan<float> speedCurve = [0f, 1f, 1f, 0.40f];
            strokes.AddDynamicCurve(DynParam.Opacity, DynSensor.Speed, speedCurve);
        }
        if (vm.OpacityJitter > 0.5)
        {
            float floor = (float)Math.Clamp(1.0 - vm.OpacityJitter / 100.0, 0.05, 1.0);
            ReadOnlySpan<float> randCurve = [0f, floor, 1f, 1f];
            strokes.AddDynamicCurve(DynParam.Opacity, DynSensor.Random, randCurve);
        }
        if (vm.AngleFollowDirection)
        {
            ReadOnlySpan<float> dirCurve = [0f, 0f, 1f, 1f];
            strokes.AddDynamicCurve(DynParam.Angle, DynSensor.Direction, dirCurve);
        }
        if (vm.AngleJitter > 0.5)
        {
            float amt = (float)Math.Clamp(vm.AngleJitter / 100.0, 0.0, 1.0);
            ReadOnlySpan<float> randAngle = [0f, 0f, 1f, amt];
            strokes.AddDynamicCurve(DynParam.Angle, DynSensor.Random, randAngle);
        }
        if (vm.ScatterPercent > 0.5)
        {
            if (vm.PressureScatter)
            {
                ReadOnlySpan<float> pScat = [0f, 0.1f, 1f, 1f];
                strokes.AddDynamicCurve(DynParam.Scatter, DynSensor.Pressure, pScat);
            }
            if (vm.ScatterJitter > 0.5)
            {
                float floor = (float)Math.Clamp(1.0 - vm.ScatterJitter / 100.0, 0.05, 1.0);
                ReadOnlySpan<float> rScat = [0f, floor, 1f, 1f];
                strokes.AddDynamicCurve(DynParam.Scatter, DynSensor.Random, rScat);
            }
        }
    }

    private void EnsureEngine(int w, int h)
    {
        if (_engine is not null && _renderW == w && _renderH == h)
            return;

        _bitmap?.Dispose();
        _engine?.Dispose();

        _renderW = w;
        _renderH = h;
        _engine = new PrismaEngine(w, h, 72.0);
        _engine.Strokes.RasterBackend = StrokeController.IsRasterBackendSupported(RasterBackendKind.Avx2)
            ? RasterBackendKind.Avx2
            : RasterBackendKind.Scalar;
        _bitmap = new WriteableBitmap(
            new PixelSize(w, h),
            new Vector(96, 96),
            PixelFormat.Bgra8888,
            AlphaFormat.Premul);
        _rgbaScratch = new byte[w * h * 4];
    }

    public override void Render(DrawingContext context)
    {
        double w = Bounds.Width;
        double h = Bounds.Height;
        if (w <= 4 || h <= 4) return;

        if (Mode == BrushPreviewMode.StrokeBanner)
        {
            double half = Math.Floor(w * 0.5);
            context.FillRectangle(LightHalfBg, new Rect(0, 0, half, h));
            context.FillRectangle(DarkHalfBg, new Rect(half, 0, w - half, h));
        }
        else
        {
            context.FillRectangle(TipBoxBg, new Rect(0, 0, w, h));
        }

        if (_bitmap is not null)
        {
            context.DrawImage(_bitmap, new Rect(0, 0, _renderW, _renderH), new Rect(0, 0, w, h));
        }

        context.DrawRectangle(null, FramePen, new Rect(0.5, 0.5, w - 1, h - 1));

        if (Mode == BrushPreviewMode.StrokeBanner && !string.IsNullOrWhiteSpace(SubToolLabel))
        {
            var ft = new FormattedText(
                SubToolLabel,
                CultureInfo.InvariantCulture,
                FlowDirection.LeftToRight,
                new Typeface("Segoe UI", FontStyle.Normal, FontWeight.SemiBold),
                10.5,
                LabelFg);
            var badgeRect = new Rect(4, 4, ft.Width + 10, ft.Height + 2);
            context.DrawRectangle(LabelBadgeBg, null, new RoundedRect(badgeRect, 2));
            context.DrawText(ft, new Point(9, 5));
        }
    }

    protected override void OnDetachedFromVisualTree(VisualTreeAttachmentEventArgs e)
    {
        base.OnDetachedFromVisualTree(e);
        Dispose();
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        if (_brushVm is not null)
        {
            _brushVm.BrushParametersChanged -= RefreshPreview;
            _brushVm = null;
        }
        _bitmap?.Dispose();
        _bitmap = null;
        _engine?.Dispose();
        _engine = null;
    }
}
