using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Prisma.Application.Ports;
using Prisma.Application.Presets;
using Prisma.Application.Tools;

namespace Prisma.Presentation.ViewModels;

public sealed partial class BrushViewModel
{
    private IBrushLibraryStore? _libraryStore;
    private readonly List<BrushFolderItem> _allFolders = [];

    /// <summary>
    /// Collapsible brush folders displayed in the Brushes accordion panel.
    /// </summary>
    public ObservableCollection<BrushFolderItem> Folders { get; } = [];

    /// <summary>
    /// Favorite brushes shown when the ★ filter is toggled on.
    /// </summary>
    public ObservableCollection<SubToolItem> FavoriteBrushes { get; } = [];

    [ObservableProperty] private bool _showFavoritesOnly;

    public bool ShowFolderAccordion => !ShowFavoritesOnly;

    partial void OnShowFavoritesOnlyChanged(bool value)
    {
        OnPropertyChanged(nameof(ShowFolderAccordion));
        RefreshFavoritesList();
    }

    [RelayCommand]
    public void ToggleShowFavoritesOnly() => ShowFavoritesOnly = !ShowFavoritesOnly;

    private void InitializeFolders(IBrushLibraryStore? libraryStore)
    {
        _libraryStore = libraryStore;
        _allFolders.Clear();
        Folders.Clear();

        var allBrushes = EnumerateAllStrokeBrushes().ToList();

        // Ensure there is always a ready-to-use Soft Airbrush preset on first launch so the
        // pre-bound Airbrush folder ('A') works immediately out-of-the-box.
        if (!allBrushes.Any(b => b.IsAirbrush))
        {
            var air = CreateSafetyFallbackAirbrush();
            if (!_catalog.TryGetValue(ToolKind.Brush, out var brushList))
            {
                brushList = [];
                _catalog[ToolKind.Brush] = brushList;
            }
            brushList.Add(air);
            allBrushes.Add(air);
        }

        var byId = new Dictionary<string, SubToolItem>(StringComparer.OrdinalIgnoreCase);
        foreach (var b in allBrushes)
            byId.TryAdd(b.Id, b);

        var saved = _libraryStore?.Load();
        var placedIds = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        if (saved is { Folders.Count: > 0 })
        {
            foreach (var rec in saved.Folders)
            {
                var folder = new BrushFolderItem(rec.Id, rec.Name, rec.Expanded, rec.ShortcutKey);
                foreach (string bid in rec.BrushIds)
                {
                    if (byId.TryGetValue(bid, out var item) && placedIds.Add(bid))
                    {
                        item.FolderId = folder.Id;
                        folder.Brushes.Add(item);
                    }
                }
                if (!string.IsNullOrWhiteSpace(rec.LastBrushId) &&
                    byId.TryGetValue(rec.LastBrushId, out var lastItem) &&
                    folder.Brushes.Contains(lastItem))
                {
                    folder.LastUsedBrush = lastItem;
                }
                else
                {
                    folder.LastUsedBrush = folder.Brushes.FirstOrDefault();
                }
                _allFolders.Add(folder);
            }

            foreach (var kv in saved.BrushShortcuts)
            {
                if (byId.TryGetValue(kv.Key, out var item))
                    item.ShortcutKey = NormalizeShortcutKey(kv.Value);
            }

            foreach (string fid in saved.FavoriteBrushIds)
            {
                if (byId.TryGetValue(fid, out var item))
                    item.IsFavorite = true;
            }
        }
        else
        {
            // Clean default Moko-style folder layout with pre-created Pen (P), Pencil (N),
            // Brush, and Airbrush (A) folders!
            _allFolders.Add(new BrushFolderItem("pen", "Pen", expanded: true, shortcutKey: "P"));
            _allFolders.Add(new BrushFolderItem("pencil", "Pencil", expanded: false, shortcutKey: "N"));
            _allFolders.Add(new BrushFolderItem("brush", "Brush", expanded: false, shortcutKey: null));
            _allFolders.Add(new BrushFolderItem("airbrush", "Airbrush", expanded: false, shortcutKey: "A"));
        }

        // Slot any new or unplaced presets (e.g. newly added factory or imported .sut brushes)
        // into their matching folder without losing user customization.
        foreach (var item in allBrushes)
        {
            if (placedIds.Contains(item.Id)) continue;
            string targetId = DefaultFolderIdFor(item);
            var folder = FindOrCreateFolder(targetId, DefaultFolderNameFor(targetId), expanded: targetId == "imported");
            item.FolderId = folder.Id;
            folder.Brushes.Add(item);
            folder.LastUsedBrush ??= item;
            placedIds.Add(item.Id);
        }

        foreach (var f in _allFolders)
            Folders.Add(f);

        RefreshFavoritesList();
        SyncFolderSelectionFlags();
    }

    private static string DefaultFolderIdFor(SubToolItem item)
    {
        if (item.IsAirbrush) return "airbrush";
        if (item.IsImported) return "imported";
        return item.Tool switch
        {
            ToolKind.Pen => "pen",
            ToolKind.Pencil => "pencil",
            _ => "brush"
        };
    }

    private static string DefaultFolderNameFor(string id) => id switch
    {
        "pen" => "Pen",
        "pencil" => "Pencil",
        "brush" => "Brush",
        "airbrush" => "Airbrush",
        "imported" => "Imported",
        _ => "Brushes"
    };

    private BrushFolderItem FindOrCreateFolder(string id, string name, bool expanded = false, string? shortcutKey = null)
    {
        var existing = _allFolders.FirstOrDefault(f => string.Equals(f.Id, id, StringComparison.OrdinalIgnoreCase));
        if (existing is not null) return existing;
        var created = new BrushFolderItem(id, name, expanded, shortcutKey);
        _allFolders.Add(created);
        if (!Folders.Contains(created))
            Folders.Add(created);
        return created;
    }

    public static string? NormalizeShortcutKey(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return null;
        string trimmed = raw.Trim().ToUpperInvariant();
        if (trimmed.Length == 2 && trimmed[0] == 'D' && char.IsDigit(trimmed[1]))
            return trimmed[1].ToString();
        return trimmed;
    }

    private void SaveLibraryLayout()
    {
        if (_libraryStore is null) return;
        var layout = new BrushLibraryLayout();
        foreach (var f in _allFolders)
        {
            var rec = new BrushFolderRecord
            {
                Id = f.Id,
                Name = f.Name,
                Expanded = f.Expanded,
                ShortcutKey = f.ShortcutKey,
                LastBrushId = f.LastUsedBrush?.Id
            };
            foreach (var b in f.Brushes)
            {
                rec.BrushIds.Add(b.Id);
                if (!string.IsNullOrWhiteSpace(b.ShortcutKey))
                    layout.BrushShortcuts[b.Id] = b.ShortcutKey;
                if (b.IsFavorite)
                    layout.FavoriteBrushIds.Add(b.Id);
            }
            layout.Folders.Add(rec);
        }
        _libraryStore.Save(layout);
    }

    private void SyncFolderSelectionFlags()
    {
        foreach (var f in _allFolders)
        {
            foreach (var b in f.Brushes)
                b.IsSelected = ReferenceEquals(b, ActiveSubTool);
        }
    }

    private void RefreshFavoritesList()
    {
        FavoriteBrushes.Clear();
        foreach (var f in _allFolders)
        {
            foreach (var b in f.Brushes)
            {
                if (b.IsFavorite)
                    FavoriteBrushes.Add(b);
            }
        }
    }

    public void RegisterImportedBrushInFolders(SubToolItem item)
    {
        // Remove any prior entry with same ID first (re-import overwrite).
        foreach (var f in _allFolders)
        {
            for (int i = f.Brushes.Count - 1; i >= 0; i--)
            {
                if (string.Equals(f.Brushes[i].Id, item.Id, StringComparison.OrdinalIgnoreCase))
                    f.Brushes.RemoveAt(i);
            }
        }

        string targetId = item.IsAirbrush ? "airbrush" : "imported";
        var folder = FindOrCreateFolder(targetId, DefaultFolderNameFor(targetId), expanded: true);
        folder.Expanded = true;
        item.FolderId = folder.Id;
        folder.Brushes.Add(item);
        folder.LastUsedBrush = item;
        SaveLibraryLayout();
    }

    [RelayCommand]
    public void ToggleFolderExpanded(BrushFolderItem? folder)
    {
        if (folder is null) return;
        folder.Expanded = !folder.Expanded;
        SaveLibraryLayout();
    }

    public BrushFolderItem CreateFolder(string name, string? shortcutKey = null)
    {
        string clean = string.IsNullOrWhiteSpace(name) ? "New Folder" : name.Trim();
        string id = $"folder-{Guid.NewGuid():N}"[..15];
        var folder = new BrushFolderItem(id, clean, expanded: true, shortcutKey: null);
        _allFolders.Add(folder);
        Folders.Add(folder);
        if (!string.IsNullOrWhiteSpace(shortcutKey))
            SetFolderShortcut(folder, shortcutKey);
        else
            SaveLibraryLayout();
        return folder;
    }

    public void RenameFolder(BrushFolderItem folder, string newName)
    {
        if (string.IsNullOrWhiteSpace(newName)) return;
        folder.Name = newName.Trim();
        SaveLibraryLayout();
    }

    public void DeleteFolder(BrushFolderItem folder)
    {
        if (_allFolders.Count <= 1) return; // Always keep at least one folder container.
        int idx = _allFolders.IndexOf(folder);
        if (idx < 0) return;

        var fallbackTarget = _allFolders.FirstOrDefault(f => !ReferenceEquals(f, folder));
        if (fallbackTarget is not null && folder.Brushes.Count > 0)
        {
            foreach (var b in folder.Brushes.ToList())
            {
                b.FolderId = fallbackTarget.Id;
                fallbackTarget.Brushes.Add(b);
            }
        }

        folder.Brushes.Clear();
        _allFolders.Remove(folder);
        Folders.Remove(folder);
        SaveLibraryLayout();
    }

    public void MoveBrushToFolder(SubToolItem brush, BrushFolderItem targetFolder)
    {
        if (targetFolder.Brushes.Contains(brush))
        {
            targetFolder.Expanded = true;
            return;
        }

        foreach (var f in _allFolders)
        {
            if (f.Brushes.Remove(brush) && ReferenceEquals(f.LastUsedBrush, brush))
                f.LastUsedBrush = f.Brushes.FirstOrDefault();
        }

        brush.FolderId = targetFolder.Id;
        brush.IsAirbrush = string.Equals(targetFolder.Id, "airbrush", StringComparison.OrdinalIgnoreCase);
        targetFolder.Brushes.Add(brush);
        targetFolder.LastUsedBrush = brush;
        targetFolder.Expanded = true;
        RefreshFilteredBrushes();
        SaveLibraryLayout();
    }

    private void ClearConflictingShortcut(string normalizedKey, object? exceptTarget)
    {
        foreach (var f in _allFolders)
        {
            if (!ReferenceEquals(f, exceptTarget) &&
                string.Equals(f.ShortcutKey, normalizedKey, StringComparison.OrdinalIgnoreCase))
            {
                f.ShortcutKey = null;
            }
            foreach (var b in f.Brushes)
            {
                if (!ReferenceEquals(b, exceptTarget) &&
                    string.Equals(b.ShortcutKey, normalizedKey, StringComparison.OrdinalIgnoreCase))
                {
                    b.ShortcutKey = null;
                }
            }
        }
    }

    public void SetFolderShortcut(BrushFolderItem folder, string? rawKey)
    {
        string? key = NormalizeShortcutKey(rawKey);
        if (key is not null)
            ClearConflictingShortcut(key, folder);
        folder.ShortcutKey = key;
        SaveLibraryLayout();
    }

    public void SetBrushShortcut(SubToolItem brush, string? rawKey)
    {
        string? key = NormalizeShortcutKey(rawKey);
        if (key is not null)
            ClearConflictingShortcut(key, brush);
        brush.ShortcutKey = key;
        SaveLibraryLayout();
    }

    [RelayCommand]
    public void ToggleFavorite(SubToolItem? brush)
    {
        if (brush is null) return;
        brush.IsFavorite = !brush.IsFavorite;
        RefreshFavoritesList();
        SaveLibraryLayout();
    }

    public SubToolItem? DuplicateBrush(SubToolItem brush)
    {
        var preset = brush.ToPreset();
        string copyName = $"{brush.Name} Copy";
        string copyId = $"{brush.Id}-copy-{Guid.NewGuid():N}"[..Math.Min(brush.Id.Length + 12, 36)];
        var copyPreset = preset with { Id = copyId, Name = copyName, Order = null };
        _presets.Save(copyPreset);

        var copyItem = SubToolItem.FromPreset(copyPreset);
        copyItem.IsAirbrush = brush.IsAirbrush;
        copyItem.FolderId = brush.FolderId;

        if (!_catalog.TryGetValue(copyItem.Tool, out var list))
        {
            list = [];
            _catalog[copyItem.Tool] = list;
        }
        list.Add(copyItem);

        var folder = _allFolders.FirstOrDefault(f => f.Brushes.Contains(brush)) ?? _allFolders.FirstOrDefault();
        if (folder is not null)
        {
            int idx = folder.Brushes.IndexOf(brush);
            if (idx >= 0) folder.Brushes.Insert(idx + 1, copyItem);
            else folder.Brushes.Add(copyItem);
            folder.LastUsedBrush = copyItem;
        }

        RefreshFilteredBrushes();
        SaveLibraryLayout();
        PickBrush(copyItem);
        return copyItem;
    }

    public void DeleteBrush(SubToolItem brush)
    {
        foreach (var f in _allFolders)
        {
            if (f.Brushes.Remove(brush) && ReferenceEquals(f.LastUsedBrush, brush))
                f.LastUsedBrush = f.Brushes.FirstOrDefault();
        }
        if (_catalog.TryGetValue(brush.Tool, out var list))
            list.Remove(brush);
        CurrentSubTools.Remove(brush);
        _presets.Delete(brush.ToPreset());

        if (ReferenceEquals(_lastGeneralBrush, brush))
            _lastGeneralBrush = _allFolders.SelectMany(f => f.Brushes).FirstOrDefault();
        if (ReferenceEquals(_lastAirbrush, brush))
            _lastAirbrush = _allFolders.FirstOrDefault(f => f.Id == "airbrush")?.Brushes.FirstOrDefault();

        if (ReferenceEquals(ActiveSubTool, brush))
        {
            var next = _allFolders.SelectMany(f => f.Brushes).FirstOrDefault() ?? CreateSafetyFallbackBrush();
            SelectSubTool(next);
        }

        RefreshFavoritesList();
        RefreshFilteredBrushes();
        SaveLibraryLayout();
    }

    /// <summary>
    /// Triggers either an individual brush shortcut or a folder shortcut (selecting the
    /// folder's last-used brush, or safety fallback if emptied).
    /// </summary>
    public bool TryActivateShortcut(string rawKey)
    {
        string? key = NormalizeShortcutKey(rawKey);
        if (string.IsNullOrEmpty(key)) return false;

        // 1) Exact brush shortcut takes precedence.
        foreach (var folder in _allFolders)
        {
            foreach (var brush in folder.Brushes)
            {
                if (string.Equals(brush.ShortcutKey, key, StringComparison.OrdinalIgnoreCase))
                {
                    folder.LastUsedBrush = brush;
                    PickBrush(brush);
                    SaveLibraryLayout();
                    return true;
                }
            }
        }

        // 2) Folder shortcut -> activates the last-used brush inside that folder!
        var matchedFolder = _allFolders.FirstOrDefault(
            f => string.Equals(f.ShortcutKey, key, StringComparison.OrdinalIgnoreCase));
        if (matchedFolder is not null)
        {
            var chosen = matchedFolder.LastUsedBrush;
            if (chosen is null || !matchedFolder.Brushes.Contains(chosen))
                chosen = matchedFolder.Brushes.FirstOrDefault();

            chosen ??= string.Equals(matchedFolder.Id, "airbrush", StringComparison.OrdinalIgnoreCase)
                ? CreateSafetyFallbackAirbrush()
                : CreateSafetyFallbackBrush();

            matchedFolder.LastUsedBrush = chosen;
            PickBrush(chosen);
            SaveLibraryLayout();
            return true;
        }

        return false;
    }

    private void RecordBrushUsedInFolder(SubToolItem item)
    {
        var folder = _allFolders.FirstOrDefault(f => f.Brushes.Contains(item));
        if (folder is not null && !ReferenceEquals(folder.LastUsedBrush, item))
        {
            folder.LastUsedBrush = item;
            SaveLibraryLayout();
        }
        SyncFolderSelectionFlags();
    }
}
