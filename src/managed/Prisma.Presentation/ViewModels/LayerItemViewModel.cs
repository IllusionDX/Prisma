using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Engine.Models;

namespace Prisma.Presentation.ViewModels;

public sealed partial class LayerItemViewModel : ObservableObject
{
    private readonly Action<int, bool> _onVisibilityToggled;
    private readonly Action<int> _onSelected;
    private readonly Action<int, bool> _onExpandedToggled;
    private readonly Action<int, string> _onRenamed;
    private bool _suppressCallbacks;

    [ObservableProperty] private int _index;
    [ObservableProperty] private ulong _id;
    [ObservableProperty] private ulong _parentId;
    [ObservableProperty] private int _depth;
    [ObservableProperty] private bool _expanded;
    [ObservableProperty] private bool _canClip;
    [ObservableProperty] private string _name;
    [ObservableProperty] private bool _visible;
    [ObservableProperty] private float _opacity;
    [ObservableProperty] private bool _clipped;
    [ObservableProperty] private bool _isReference;
    [ObservableProperty] private bool _isLocked;
    [ObservableProperty] private bool _isAlphaLocked;
    [ObservableProperty] private bool _canMergeDown;
    [ObservableProperty] private bool _hasMask;
    [ObservableProperty] private bool _maskEnabled = true;
    [ObservableProperty] private bool _editingMask;
    [ObservableProperty] private LayerThumbnail? _maskThumbnail;
    [ObservableProperty] private int _blendMode;
    [ObservableProperty] private bool _isActive;
    [ObservableProperty] private string _blendLabel;
    [ObservableProperty] private LayerKind _kind;
    [ObservableProperty] private LayerSupport _support;
    [ObservableProperty] private string _supportNote = string.Empty;
    [ObservableProperty] private LayerThumbnail? _thumbnail;
    [ObservableProperty] private bool _isEditing;
    [ObservableProperty] private string _editingName = string.Empty;

    public bool IsFolder => Kind == LayerKind.Folder;
    public bool IsCorrection => Kind == LayerKind.Correction;
    public bool IsRaster => Kind != LayerKind.Folder && Kind != LayerKind.Correction;
    public double IndentWidth => Depth * 14.0;
    public bool IsLayerTargetActive => IsActive && (!HasMask || !EditingMask);
    public bool IsMaskTargetActive => IsActive && HasMask && EditingMask;
    public bool IsMaskDisabled => HasMask && !MaskEnabled;

    public string OpacityPercent => $"{(int)Math.Round(Opacity * 100f)}%";
    public string MetaSummary => BlendMode == 0
        ? OpacityPercent
        : $"{BlendLabel} · {OpacityPercent}";

    /// <summary>The layer is not drawn the way the file made it: the row carries a badge.</summary>
    public bool HasSupportBadge => Support != LayerSupport.Full;

    public string SupportBadge => Support switch
    {
        LayerSupport.None => "unsupported",
        LayerSupport.Partial => "partial",
        _ => string.Empty,
    };

    public string SupportTooltip => string.IsNullOrEmpty(SupportNote) ? SupportBadge : SupportNote;

    /// <summary>How much of the row's own content shows: an unsupported layer stays readable but muted.</summary>
    public double ContentOpacity => Support == LayerSupport.None ? 0.45 : 1.0;

    public LayerItemViewModel(
        LayerSnapshot snapshot,
        string blendLabel,
        Action<int, bool> onVisibilityToggled,
        Action<int> onSelected,
        Action<int, bool>? onExpandedToggled = null,
        Action<int, string>? onRenamed = null)
    {
        _onVisibilityToggled = onVisibilityToggled;
        _onSelected = onSelected;
        _onExpandedToggled = onExpandedToggled ?? ((_, _) => { });
        _onRenamed = onRenamed ?? ((_, _) => { });
        _suppressCallbacks = true;
        _index = snapshot.Index;
        _id = snapshot.Id;
        _parentId = snapshot.ParentId;
        _depth = snapshot.Depth;
        _expanded = snapshot.Expanded;
        _canClip = snapshot.CanClip;
        _name = snapshot.Name;
        _visible = snapshot.Visible;
        _opacity = snapshot.Opacity;
        _clipped = snapshot.Clipped;
        _isReference = snapshot.IsReference;
        _isLocked = snapshot.IsLocked;
        _isAlphaLocked = snapshot.IsAlphaLocked;
        _canMergeDown = snapshot.CanMergeDown;
        _hasMask = snapshot.HasMask;
        _maskEnabled = snapshot.MaskEnabled;
        _editingMask = snapshot.EditingMask;
        _blendMode = snapshot.BlendMode;
        _isActive = snapshot.IsActive;
        _blendLabel = blendLabel;
        _kind = snapshot.Kind;
        _support = snapshot.Support;
        _supportNote = snapshot.SupportNote;
        _suppressCallbacks = false;
    }

    partial void OnVisibleChanged(bool value)
    {
        if (!_suppressCallbacks)
            _onVisibilityToggled(Index, value);
    }

    partial void OnOpacityChanged(float value)
    {
        OnPropertyChanged(nameof(OpacityPercent));
        OnPropertyChanged(nameof(MetaSummary));
    }

    partial void OnBlendLabelChanged(string value) => OnPropertyChanged(nameof(MetaSummary));
    partial void OnBlendModeChanged(int value) => OnPropertyChanged(nameof(MetaSummary));
    partial void OnIsActiveChanged(bool value)
    {
        OnPropertyChanged(nameof(IsLayerTargetActive));
        OnPropertyChanged(nameof(IsMaskTargetActive));
    }
    partial void OnHasMaskChanged(bool value)
    {
        OnPropertyChanged(nameof(IsLayerTargetActive));
        OnPropertyChanged(nameof(IsMaskTargetActive));
        OnPropertyChanged(nameof(IsMaskDisabled));
    }
    partial void OnEditingMaskChanged(bool value)
    {
        OnPropertyChanged(nameof(IsLayerTargetActive));
        OnPropertyChanged(nameof(IsMaskTargetActive));
    }
    partial void OnMaskEnabledChanged(bool value) => OnPropertyChanged(nameof(IsMaskDisabled));

    [RelayCommand]
    public void ToggleExpanded()
    {
        if (!IsFolder) return;
        _onExpandedToggled(Index, !Expanded);
    }

    public void BeginRename()
    {
        EditingName = Name;
        IsEditing = true;
    }

    public void CommitRename()
    {
        if (!IsEditing) return;
        IsEditing = false;
        string trimmed = EditingName.Trim();
        if (trimmed.Length > 0 && !string.Equals(trimmed, Name, StringComparison.Ordinal))
        {
            _onRenamed(Index, trimmed);
        }
    }

    public void CancelRename()
    {
        IsEditing = false;
    }

    public void Select() => _onSelected(Index);
}
