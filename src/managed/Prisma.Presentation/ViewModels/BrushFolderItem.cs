using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;

namespace Prisma.Presentation.ViewModels;

/// <summary>
/// One collapsible folder in Prisma's Moko-style Brushes panel.
/// A folder can carry its own keyboard shortcut (e.g. 'A' on Airbrush), which activates
/// the last-used brush inside that folder (or its first brush).
/// </summary>
public sealed partial class BrushFolderItem : ObservableObject
{
    public string Id { get; }

    [ObservableProperty] private string _name;
    [ObservableProperty] private bool _expanded;
    [ObservableProperty] private string? _shortcutKey;
    [ObservableProperty] private bool _isDropTarget;

    public ObservableCollection<SubToolItem> Brushes { get; } = [];
    public SubToolItem? LastUsedBrush { get; set; }

    public bool HasShortcut => !string.IsNullOrWhiteSpace(ShortcutKey);
    public string ShortcutBadge => string.IsNullOrWhiteSpace(ShortcutKey) ? string.Empty : ShortcutKey;
    public int Count => Brushes.Count;

    public BrushFolderItem(string id, string name, bool expanded = false, string? shortcutKey = null)
    {
        Id = id;
        _name = name;
        _expanded = expanded;
        _shortcutKey = string.IsNullOrWhiteSpace(shortcutKey) ? null : shortcutKey.Trim().ToUpperInvariant();
        Brushes.CollectionChanged += (_, _) => OnPropertyChanged(nameof(Count));
    }

    partial void OnShortcutKeyChanged(string? value)
    {
        OnPropertyChanged(nameof(HasShortcut));
        OnPropertyChanged(nameof(ShortcutBadge));
    }
}
