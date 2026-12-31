using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Engine.Models;

namespace Prisma.Presentation.ViewModels;

public sealed partial class GradientStopViewModel : ObservableObject
{
    private readonly Action _onChanged;
    private readonly Action<GradientStopViewModel> _onApplyActiveColor;
    private readonly Action<GradientStopViewModel> _onRemove;

    [ObservableProperty] private double _positionPercent;
    [ObservableProperty] private double _opacityPercent;
    [ObservableProperty] private ColorRgba _rgbColor;
    [ObservableProperty] private bool _canRemove;

    public ColorRgba EffectiveColor => new(
        RgbColor.R,
        RgbColor.G,
        RgbColor.B,
        (byte)Math.Clamp((int)Math.Round(OpacityPercent * 2.55), 0, 255));

    public GradientStopViewModel(
        double positionPercent,
        ColorRgba color,
        bool canRemove,
        Action onChanged,
        Action<GradientStopViewModel> onApplyActiveColor,
        Action<GradientStopViewModel> onRemove)
    {
        _positionPercent = Math.Clamp(positionPercent, 0.0, 100.0);
        _opacityPercent = Math.Round(color.A / 2.55);
        _rgbColor = new ColorRgba(color.R, color.G, color.B, 255);
        _canRemove = canRemove;
        _onChanged = onChanged;
        _onApplyActiveColor = onApplyActiveColor;
        _onRemove = onRemove;
    }

    partial void OnPositionPercentChanged(double value) => _onChanged();

    partial void OnOpacityPercentChanged(double value)
    {
        OnPropertyChanged(nameof(EffectiveColor));
        _onChanged();
    }

    partial void OnRgbColorChanged(ColorRgba value)
    {
        OnPropertyChanged(nameof(EffectiveColor));
        _onChanged();
    }

    [RelayCommand]
    private void ApplyActiveColor() => _onApplyActiveColor(this);

    [RelayCommand]
    private void Remove() => _onRemove(this);
}
