using System.Collections.ObjectModel;
using System.Globalization;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Engine;
using Prisma.Engine.Models;

namespace Prisma.Presentation.ViewModels;

public enum LayerDropMode
{
    Above,
    Below,
    IntoFolder
}

public sealed partial class LayersViewModel : ObservableObject
{
    private PrismaEngine _engine;
    private bool _syncingSelection;

    public ObservableCollection<LayerItemViewModel> Items { get; } = [];
    public IReadOnlyList<string> BlendModeNames { get; }

    [ObservableProperty] private LayerItemViewModel? _selectedLayer;
    [ObservableProperty] private double _activeOpacity = 1.0;
    [ObservableProperty] private int _activeBlendMode;
    [ObservableProperty] private bool _activeClipped;
    [ObservableProperty] private bool _activeIsReference;
    [ObservableProperty] private bool _activeIsLocked;
    [ObservableProperty] private bool _activeIsAlphaLocked;
    [ObservableProperty] private string _supportNotice = string.Empty;

    public bool HasSupportNotice => SupportNotice.Length > 0;
    [ObservableProperty] private bool _hasDocument = true;

    partial void OnSupportNoticeChanged(string value) => OnPropertyChanged(nameof(HasSupportNotice));

    public double ActiveOpacityPercent
    {
        get => Math.Round(ActiveOpacity * 100.0);
        set => ActiveOpacity = Math.Clamp(value / 100.0, 0.0, 1.0);
    }

    public bool CanRemoveLayer => _engine.Layers.Count > 1;
    public bool CanClipActiveLayer => SelectedLayer is not null && SelectedLayer.CanClip;
    public bool CanMergeDownActiveLayer => SelectedLayer is not null && SelectedLayer.CanMergeDown;
    public bool CanSetReferenceActiveLayer => SelectedLayer is not null && SelectedLayer.IsRaster;
    public bool CanSetAlphaLockActiveLayer => SelectedLayer is not null && SelectedLayer.IsRaster;
    public bool CanCreateMaskActiveLayer => SelectedLayer is not null && !SelectedLayer.IsFolder && !SelectedLayer.HasMask;
    public bool ActiveHasMask => SelectedLayer is not null && SelectedLayer.HasMask;
    public bool ActiveMaskEnabled => SelectedLayer is not null && SelectedLayer.HasMask && SelectedLayer.MaskEnabled;

    public event Action? LayersChanged;
    public event Action<int>? EditCorrectionLayerRequested;

    public LayersViewModel(PrismaEngine engine)
    {
        _engine = engine;
        BlendModeNames = LayerStack.GetBlendModeNames()
            .Select(FormatBlendLabel)
            .ToArray();
        Refresh();
    }

    public void AttachEngine(PrismaEngine engine)
    {
        _engine = engine;
        HasDocument = true;
        Refresh();
    }

    public void ClearForNoDocument()
    {
        _syncingSelection = true;
        try
        {
            HasDocument = false;
            Items.Clear();
            SelectedLayer = null;
            SupportNotice = string.Empty;
            OnPropertyChanged(nameof(CanRemoveLayer));
            OnPropertyChanged(nameof(CanClipActiveLayer));
            OnPropertyChanged(nameof(CanMergeDownActiveLayer));
            OnPropertyChanged(nameof(CanSetReferenceActiveLayer));
            OnPropertyChanged(nameof(CanSetAlphaLockActiveLayer));
            OnPropertyChanged(nameof(CanCreateMaskActiveLayer));
            OnPropertyChanged(nameof(ActiveHasMask));
        }
        finally
        {
            _syncingSelection = false;
        }
    }

    // The row's preview box, in pixels: the canvas aspect is fitted inside it, so the preview
    // is drawn one to one.
    private const int ThumbnailBoxWidth = 28;
    private const int ThumbnailBoxHeight = 20;

    private LayerThumbnail? BuildThumbnail(int index)
    {
        int docW = _engine.Width;
        int docH = _engine.Height;
        if (docW <= 0 || docH <= 0) return null;
        double scale = Math.Min((double)ThumbnailBoxWidth / docW, (double)ThumbnailBoxHeight / docH);
        int width = Math.Max(1, (int)Math.Round(docW * scale));
        int height = Math.Max(1, (int)Math.Round(docH * scale));
        return _engine.Layers.GetThumbnail(index, width, height);
    }

    private LayerThumbnail? BuildMaskThumbnail(int index)
    {
        int docW = _engine.Width;
        int docH = _engine.Height;
        if (docW <= 0 || docH <= 0) return null;
        double scale = Math.Min((double)ThumbnailBoxWidth / docW, (double)ThumbnailBoxHeight / docH);
        int width = Math.Max(1, (int)Math.Round(docW * scale));
        int height = Math.Max(1, (int)Math.Round(docH * scale));
        return _engine.Layers.GetMaskThumbnail(index, width, height);
    }

    // Re-reads one row's preview from the layer pixels (and mask if present).
    public void RefreshThumbnail(int index)
    {
        foreach (var item in Items)
        {
            if (item.Index != index) continue;
            if (!item.IsFolder)
            {
                item.Thumbnail = BuildThumbnail(index);
                if (item.HasMask)
                    item.MaskThumbnail = BuildMaskThumbnail(index);
            }
            return;
        }
    }

    public void Refresh()
    {
        _syncingSelection = true;
        try
        {
            var allSnapshots = _engine.Layers.SnapshotTopDown();
            var byId = new Dictionary<ulong, LayerSnapshot>(allSnapshots.Count);
            foreach (var s in allSnapshots)
            {
                if (s.Id != 0) byId[s.Id] = s;
            }

            bool IsHiddenByCollapsedAncestor(LayerSnapshot snap)
            {
                ulong pid = snap.ParentId;
                int guard = allSnapshots.Count;
                while (pid != 0 && guard-- > 0)
                {
                    if (!byId.TryGetValue(pid, out var parent)) break;
                    if (!parent.Expanded) return true;
                    pid = parent.ParentId;
                }
                return false;
            }

            Items.Clear();
            LayerItemViewModel? activeItem = null;
            int notFull = 0;

            foreach (var snap in allSnapshots)
            {
                if (snap.Support != LayerSupport.Full) notFull++;
                if (IsHiddenByCollapsedAncestor(snap)) continue;

                string blendLabel = BlendLabelFor(snap.BlendMode);
                var vm = new LayerItemViewModel(
                    snap,
                    blendLabel,
                    OnLayerVisibilityToggled,
                    SelectLayerByIndex,
                    OnFolderExpandedToggled,
                    OnLayerRenamed);
                if (!snap.IsFolder)
                {
                    vm.Thumbnail = BuildThumbnail(snap.Index);
                    if (snap.HasMask)
                        vm.MaskThumbnail = BuildMaskThumbnail(snap.Index);
                }
                Items.Add(vm);
                if (snap.IsActive) activeItem = vm;
            }

            SupportNotice = notFull == 0
                ? string.Empty
                : $"{notFull} of {allSnapshots.Count} layers are not fully supported";

            SelectedLayer = activeItem;
            if (activeItem is not null)
            {
                ActiveOpacity = activeItem.Opacity;
                ActiveBlendMode = activeItem.BlendMode;
                ActiveClipped = activeItem.Clipped;
                ActiveIsReference = activeItem.IsReference;
                ActiveIsLocked = activeItem.IsLocked;
                ActiveIsAlphaLocked = activeItem.IsAlphaLocked;
            }
            OnPropertyChanged(nameof(ActiveOpacityPercent));
            OnPropertyChanged(nameof(CanRemoveLayer));
            OnPropertyChanged(nameof(CanClipActiveLayer));
            OnPropertyChanged(nameof(CanMergeDownActiveLayer));
            OnPropertyChanged(nameof(CanSetReferenceActiveLayer));
            OnPropertyChanged(nameof(CanSetAlphaLockActiveLayer));
            OnPropertyChanged(nameof(CanCreateMaskActiveLayer));
            OnPropertyChanged(nameof(ActiveHasMask));
            OnPropertyChanged(nameof(ActiveMaskEnabled));
        }
        finally
        {
            _syncingSelection = false;
        }
    }

    partial void OnSelectedLayerChanged(LayerItemViewModel? value)
    {
        OnPropertyChanged(nameof(CanClipActiveLayer));
        OnPropertyChanged(nameof(CanMergeDownActiveLayer));
        OnPropertyChanged(nameof(CanSetReferenceActiveLayer));
        OnPropertyChanged(nameof(CanSetAlphaLockActiveLayer));
        OnPropertyChanged(nameof(CanCreateMaskActiveLayer));
        OnPropertyChanged(nameof(ActiveHasMask));
        OnPropertyChanged(nameof(ActiveMaskEnabled));
        if (_syncingSelection || value is null) return;
        SelectLayerByIndex(value.Index);
    }

    partial void OnActiveOpacityChanged(double value)
    {
        OnPropertyChanged(nameof(ActiveOpacityPercent));
        if (_syncingSelection || SelectedLayer is null) return;
        _engine.Layers.SetOpacity(SelectedLayer.Index, (float)Math.Clamp(value, 0.0, 1.0), mergeable: true);
        SelectedLayer.Opacity = (float)value;
        LayersChanged?.Invoke();
    }

    partial void OnActiveBlendModeChanged(int value)
    {
        if (_syncingSelection || SelectedLayer is null) return;
        _engine.Layers.SetBlendMode(SelectedLayer.Index, value);
        SelectedLayer.BlendMode = value;
        SelectedLayer.BlendLabel = BlendLabelFor(value);
        LayersChanged?.Invoke();
    }

    partial void OnActiveClippedChanged(bool value)
    {
        if (_syncingSelection || SelectedLayer is null) return;
        if (value && !SelectedLayer.CanClip)
        {
            _syncingSelection = true;
            ActiveClipped = false;
            _syncingSelection = false;
            return;
        }
        _engine.Layers.SetClipped(SelectedLayer.Index, value);
        SelectedLayer.Clipped = value;
        LayersChanged?.Invoke();
    }

    partial void OnActiveIsReferenceChanged(bool value)
    {
        if (_syncingSelection || SelectedLayer is null || SelectedLayer.IsFolder) return;
        _engine.Layers.SetReference(SelectedLayer.Index, value);
        SelectedLayer.IsReference = value;
        LayersChanged?.Invoke();
    }

    partial void OnActiveIsLockedChanged(bool value)
    {
        if (_syncingSelection || SelectedLayer is null) return;
        _engine.Layers.SetLocked(SelectedLayer.Index, value);
        SelectedLayer.IsLocked = value;
        Refresh();
        LayersChanged?.Invoke();
    }

    partial void OnActiveIsAlphaLockedChanged(bool value)
    {
        if (_syncingSelection || SelectedLayer is null || !SelectedLayer.IsRaster) return;
        _engine.Layers.SetAlphaLock(SelectedLayer.Index, value);
        SelectedLayer.IsAlphaLocked = value;
        LayersChanged?.Invoke();
    }

    public void CommitOpacityEdit() => _engine.EndEdit();

    [RelayCommand]
    public void AddLayer()
    {
        _engine.Layers.Add();
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void AddFolder()
    {
        _engine.Layers.AddFolder();
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void RemoveActiveLayer()
    {
        if (_engine.Layers.Count <= 1 || SelectedLayer is null) return;
        _engine.Layers.Remove(SelectedLayer.Index);
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void ToggleClipActiveLayer()
    {
        if (!CanClipActiveLayer) return;
        ActiveClipped = !ActiveClipped;
    }

    [RelayCommand]
    public void ToggleReferenceActiveLayer()
    {
        if (!CanSetReferenceActiveLayer) return;
        ActiveIsReference = !ActiveIsReference;
    }

    [RelayCommand]
    public void ToggleLockActiveLayer()
    {
        if (SelectedLayer is null) return;
        ActiveIsLocked = !ActiveIsLocked;
    }

    [RelayCommand]
    public void ToggleAlphaLockActiveLayer()
    {
        if (!CanSetAlphaLockActiveLayer) return;
        ActiveIsAlphaLocked = !ActiveIsAlphaLocked;
    }

    public void RequestEditCorrectionLayer(int index) => EditCorrectionLayerRequested?.Invoke(index);

    [RelayCommand]
    public void DuplicateActiveLayer()
    {
        if (SelectedLayer is null) return;
        if (_engine.Layers.Duplicate(SelectedLayer.Index) < 0) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void MergeDownActiveLayer()
    {
        if (SelectedLayer is null || !CanMergeDownActiveLayer) return;
        if (!_engine.Layers.MergeDown(SelectedLayer.Index)) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void MergeVisibleLayers()
    {
        if (!_engine.Layers.MergeVisible()) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void FlattenImage()
    {
        if (!_engine.Layers.FlattenImage()) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void CreateMaskActiveLayer()
    {
        if (SelectedLayer is null || !CanCreateMaskActiveLayer) return;
        if (!_engine.Layers.CreateMask(SelectedLayer.Index, hideAll: false)) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void CreateHideAllMaskActiveLayer()
    {
        if (SelectedLayer is null || !CanCreateMaskActiveLayer) return;
        if (!_engine.Layers.CreateMask(SelectedLayer.Index, hideAll: true)) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void DeleteMaskActiveLayer()
    {
        if (SelectedLayer is null || !SelectedLayer.HasMask) return;
        if (!_engine.Layers.DeleteMask(SelectedLayer.Index)) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void ApplyMaskActiveLayer()
    {
        if (SelectedLayer is null || !SelectedLayer.HasMask) return;
        if (!_engine.Layers.ApplyMask(SelectedLayer.Index)) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void InvertMaskActiveLayer()
    {
        if (SelectedLayer is null || !SelectedLayer.HasMask) return;
        if (!_engine.Layers.InvertMask(SelectedLayer.Index)) return;
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void ToggleMaskEnabledActiveLayer()
    {
        if (SelectedLayer is null || !SelectedLayer.HasMask) return;
        ToggleMaskEnabled(SelectedLayer.Index);
    }

    public void SelectLayerTarget(int index, bool editMask)
    {
        if (index < 0 || index >= _engine.Layers.Count) return;
        if (_engine.Layers.ActiveIndex != index)
            _engine.Layers.ActiveIndex = index;
        _engine.Layers.SetEditingMask(index, editMask);
        Refresh();
        LayersChanged?.Invoke();
    }

    public void ToggleMaskEnabled(int index)
    {
        if (index < 0 || index >= _engine.Layers.Count || !_engine.Layers.HasMask(index)) return;
        bool next = !_engine.Layers.MaskEnabled(index);
        _engine.Layers.SetMaskEnabled(index, next);
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void MoveActiveLayerUp()
    {
        if (SelectedLayer is null) return;
        int idx = SelectedLayer.Index;
        if (idx >= _engine.Layers.Count - 1) return;
        _engine.Layers.Move(idx, idx + 1);
        Refresh();
        LayersChanged?.Invoke();
    }

    [RelayCommand]
    public void MoveActiveLayerDown()
    {
        if (SelectedLayer is null) return;
        int idx = SelectedLayer.Index;
        if (idx <= 0) return;
        _engine.Layers.Move(idx, idx - 1);
        Refresh();
        LayersChanged?.Invoke();
    }

    /// <summary>
    /// Drops a dragged layer/folder (by document index) relative to a visible row in `Items`,
    /// supporting reordering above/below any row or reparenting inside a folder.
    /// </summary>
    public void DropLayer(int fromDocIndex, int targetVisibleRow, LayerDropMode mode)
    {
        if (targetVisibleRow < 0 || targetVisibleRow >= Items.Count) return;
        var target = Items[targetVisibleRow];
        if (target.Index == fromDocIndex) return;

        var all = _engine.Layers.SnapshotTopDown();
        int total = all.Count;
        // Convert top-down snapshot into bottom-up index lookup.
        var bottomUp = new LayerSnapshot[total];
        foreach (var s in all) bottomUp[s.Index] = s;

        if (fromDocIndex < 0 || fromDocIndex >= total) return;

        static bool IsDescendant(LayerSnapshot[] arr, int idx, ulong ancestorId)
        {
            if (ancestorId == 0) return false;
            ulong pid = arr[idx].ParentId;
            int guard = arr.Length;
            while (pid != 0 && guard-- > 0)
            {
                if (pid == ancestorId) return true;
                int pIdx = -1;
                for (int i = 0; i < arr.Length; i++)
                {
                    if (arr[i].Id == pid) { pIdx = i; break; }
                }
                if (pIdx < 0) break;
                pid = arr[pIdx].ParentId;
            }
            return false;
        }

        static int SubtreeStart(LayerSnapshot[] arr, int headIdx)
        {
            if (!arr[headIdx].IsFolder || arr[headIdx].Id == 0) return headIdx;
            int start = headIdx;
            while (start > 0 && IsDescendant(arr, start - 1, arr[headIdx].Id))
                start--;
            return start;
        }

        int fromStart = SubtreeStart(bottomUp, fromDocIndex);
        int subCount = fromDocIndex - fromStart + 1;
        ulong movedId = bottomUp[fromDocIndex].Id;

        // Disallow dropping a folder onto itself or any of its descendants.
        if (target.Index >= fromStart && target.Index <= fromDocIndex) return;
        if (IsDescendant(bottomUp, target.Index, movedId)) return;

        ulong newParentId;
        int rawInsertBeforeRemoval;

        if (mode == LayerDropMode.IntoFolder && target.IsFolder)
        {
            newParentId = target.Id;
            // Insert directly underneath the folder header (top child inside the folder).
            rawInsertBeforeRemoval = target.Index;
        }
        else if (mode == LayerDropMode.Above)
        {
            newParentId = target.ParentId;
            // Directly above target in bottom-to-top order.
            rawInsertBeforeRemoval = target.Index + 1;
        }
        else // Below
        {
            if (target.IsFolder && target.Expanded)
            {
                // Dropping right below an expanded folder header places the item at the top inside it.
                newParentId = target.Id;
                rawInsertBeforeRemoval = target.Index;
            }
            else
            {
                newParentId = target.ParentId;
                rawInsertBeforeRemoval = SubtreeStart(bottomUp, target.Index);
            }
        }

        // Adjust insertion index for the removed `[fromStart .. fromDocIndex]` block.
        int postRemovalInsert = rawInsertBeforeRemoval > fromDocIndex
            ? rawInsertBeforeRemoval - subCount
            : rawInsertBeforeRemoval;

        _engine.Layers.MoveTo(fromDocIndex, postRemovalInsert, newParentId);
        Refresh();
        LayersChanged?.Invoke();
    }

    private void OnLayerVisibilityToggled(int index, bool visible)
    {
        _engine.Layers.SetVisible(index, visible);
        LayersChanged?.Invoke();
    }

    private void OnFolderExpandedToggled(int index, bool expanded)
    {
        _engine.Layers.SetExpanded(index, expanded);
        Refresh();
    }

    private void OnLayerRenamed(int index, string newName)
    {
        _engine.Layers.Rename(index, newName);
        Refresh();
        LayersChanged?.Invoke();
    }

    private void SelectLayerByIndex(int index)
    {
        if (index < 0 || index >= _engine.Layers.Count) return;
        _engine.Layers.ActiveIndex = index;
        Refresh();
        LayersChanged?.Invoke();
    }

    private string BlendLabelFor(int mode) =>
        mode >= 0 && mode < BlendModeNames.Count ? BlendModeNames[mode] : "Normal";

    private static string FormatBlendLabel(string key)
    {
        if (string.IsNullOrWhiteSpace(key)) return "Normal";
        var parts = key.Split('_', StringSplitOptions.RemoveEmptyEntries);
        for (int i = 0; i < parts.Length; i++)
            parts[i] = CultureInfo.InvariantCulture.TextInfo.ToTitleCase(parts[i]);
        return string.Join(' ', parts);
    }
}
