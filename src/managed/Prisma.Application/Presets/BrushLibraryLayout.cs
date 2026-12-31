namespace Prisma.Application.Presets;

public sealed class BrushFolderRecord
{
    public string Id { get; set; } = string.Empty;
    public string Name { get; set; } = string.Empty;
    public bool Expanded { get; set; }
    public string? ShortcutKey { get; set; }
    public string? LastBrushId { get; set; }
    public List<string> BrushIds { get; set; } = [];
}

/// <summary>
/// Persisted Moko-style collapsible brush folder layout, per-folder and per-brush keyboard
/// shortcuts, and favorite brush IDs.
/// </summary>
public sealed class BrushLibraryLayout
{
    public List<BrushFolderRecord> Folders { get; set; } = [];
    public Dictionary<string, string> BrushShortcuts { get; set; } = new(StringComparer.OrdinalIgnoreCase);
    public HashSet<string> FavoriteBrushIds { get; set; } = new(StringComparer.OrdinalIgnoreCase);
}
