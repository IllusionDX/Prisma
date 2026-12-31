namespace Prisma.Application.Actions;

[Flags]
public enum KeyModFlags
{
    None = 0,
    Ctrl = 1 << 0,
    Shift = 1 << 1,
    Alt = 1 << 2
}

/// <summary>
/// Toolkit-agnostic keyboard shortcut chord (e.g. "Ctrl+T", "Shift+H", "F1", "Minus").
/// Stored as canonical uppercase key token + modifier bitmask for O(1) lookup and JSON persistence.
/// </summary>
public readonly record struct KeyChord(string Key, KeyModFlags Modifiers = KeyModFlags.None)
{
    public bool IsEmpty => string.IsNullOrWhiteSpace(Key);

    public override string ToString()
    {
        if (IsEmpty) return string.Empty;
        var parts = new List<string>(4);
        if (Modifiers.HasFlag(KeyModFlags.Ctrl)) parts.Add("Ctrl");
        if (Modifiers.HasFlag(KeyModFlags.Shift)) parts.Add("Shift");
        if (Modifiers.HasFlag(KeyModFlags.Alt)) parts.Add("Alt");
        parts.Add(Key);
        return string.Join('+', parts);
    }

    public static KeyChord Parse(string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return default;
        var mods = KeyModFlags.None;
        string key = string.Empty;
        foreach (string raw in text.Split('+', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            string u = raw.ToUpperInvariant();
            if (u is "CTRL" or "CONTROL") mods |= KeyModFlags.Ctrl;
            else if (u == "SHIFT") mods |= KeyModFlags.Shift;
            else if (u is "ALT" or "OPTION") mods |= KeyModFlags.Alt;
            else key = u;
        }
        return string.IsNullOrEmpty(key) ? default : new KeyChord(key, mods);
    }
}

public sealed class AppAction
{
    public required string Id { get; init; }
    public required string Category { get; init; }
    public required string DisplayName { get; init; }
    public KeyChord DefaultShortcut { get; init; }
    public KeyChord CurrentShortcut { get; set; }
    public required Action Execute { get; init; }
}

/// <summary>
/// Central rebindable command/action registry decoupling UI key events from hard-coded shortcuts.
/// </summary>
public sealed class ActionRegistry
{
    private readonly Dictionary<string, AppAction> _byId = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<KeyChord, AppAction> _byChord = [];
    private readonly List<AppAction> _ordered = [];

    public IReadOnlyList<AppAction> Actions => _ordered;

    public void Register(string id, string category, string displayName, string? defaultShortcut, Action execute)
    {
        var chord = KeyChord.Parse(defaultShortcut);
        var action = new AppAction
        {
            Id = id,
            Category = category,
            DisplayName = displayName,
            DefaultShortcut = chord,
            CurrentShortcut = chord,
            Execute = execute
        };

        if (_byId.TryGetValue(id, out var existing))
        {
            _ordered.Remove(existing);
            if (!existing.CurrentShortcut.IsEmpty && _byChord.TryGetValue(existing.CurrentShortcut, out var bound) && bound == existing)
                _byChord.Remove(existing.CurrentShortcut);
        }

        _byId[id] = action;
        _ordered.Add(action);
        if (!chord.IsEmpty)
            _byChord[chord] = action;
    }

    public bool Rebind(string actionId, string? shortcutText)
    {
        if (!_byId.TryGetValue(actionId, out var action)) return false;

        if (!action.CurrentShortcut.IsEmpty &&
            _byChord.TryGetValue(action.CurrentShortcut, out var existing) && existing == action)
        {
            _byChord.Remove(action.CurrentShortcut);
        }

        var next = KeyChord.Parse(shortcutText);
        if (!next.IsEmpty)
        {
            if (_byChord.TryGetValue(next, out var previousOwner))
                previousOwner.CurrentShortcut = default;
            _byChord[next] = action;
        }
        action.CurrentShortcut = next;
        return true;
    }

    public void ResetToDefaults()
    {
        _byChord.Clear();
        foreach (var a in _ordered)
        {
            a.CurrentShortcut = a.DefaultShortcut;
            if (!a.CurrentShortcut.IsEmpty)
                _byChord[a.CurrentShortcut] = a;
        }
    }

    public void ApplyOverrides(IReadOnlyDictionary<string, string>? overrides)
    {
        if (overrides is null || overrides.Count == 0) return;
        foreach (var (id, chordText) in overrides)
            Rebind(id, chordText);
    }

    public Dictionary<string, string> ExportOverrides()
    {
        var map = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var a in _ordered)
        {
            if (a.CurrentShortcut != a.DefaultShortcut)
                map[a.Id] = a.CurrentShortcut.ToString();
        }
        return map;
    }

    public bool TryExecute(string actionId)
    {
        if (!_byId.TryGetValue(actionId, out var action)) return false;
        action.Execute();
        return true;
    }

    public bool TryExecuteChord(string keyToken, KeyModFlags modifiers)
    {
        if (string.IsNullOrWhiteSpace(keyToken)) return false;
        var chord = new KeyChord(keyToken.ToUpperInvariant(), modifiers);
        if (!_byChord.TryGetValue(chord, out var action)) return false;
        action.Execute();
        return true;
    }

    public string GetShortcutDisplay(string actionId) =>
        _byId.TryGetValue(actionId, out var a) ? a.CurrentShortcut.ToString() : string.Empty;
}
