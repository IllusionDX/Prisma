using System.Text.Json;
using Prisma.Application.Ports;
using Prisma.Application.Settings;

namespace Prisma.Infrastructure.Persistence;

/// <summary>
/// NativeAOT-safe JSON settings store (uses Utf8JsonWriter / JsonDocument with zero reflection)
/// writing atomically to %LOCALAPPDATA%\Prisma\settings.json.
/// </summary>
public sealed class JsonAppSettingsStore : IAppSettingsStore
{
    private readonly string _path;

    public JsonAppSettingsStore(string? path = null)
    {
        if (!string.IsNullOrWhiteSpace(path))
        {
            _path = path;
        }
        else
        {
            string baseDir = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            if (string.IsNullOrWhiteSpace(baseDir))
                baseDir = AppContext.BaseDirectory;
            _path = Path.Combine(baseDir, "Prisma", "settings.json");
        }
    }

    public AppSettings Load()
    {
        var settings = new AppSettings();
        if (!File.Exists(_path)) return settings;

        try
        {
            byte[] bytes = File.ReadAllBytes(_path);
            using var doc = JsonDocument.Parse(bytes);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return settings;

            if (root.TryGetProperty("themeId", out var p) && p.ValueKind == JsonValueKind.String)
                settings.ThemeId = p.GetString() ?? "obsidian";
            if (root.TryGetProperty("accentId", out p) && p.ValueKind == JsonValueKind.String)
                settings.AccentId = p.GetString() ?? "blue";
            if (root.TryGetProperty("showStatusBar", out p) && (p.ValueKind == JsonValueKind.True || p.ValueKind == JsonValueKind.False))
                settings.ShowStatusBar = p.GetBoolean();
            if (root.TryGetProperty("fitOnOpen", out p) && (p.ValueKind == JsonValueKind.True || p.ValueKind == JsonValueKind.False))
                settings.FitOnOpen = p.GetBoolean();
            if (root.TryGetProperty("undoMemoryMb", out p) && p.TryGetInt32(out int mb))
                settings.UndoMemoryMb = Math.Clamp(mb, 32, 8192);
            if (root.TryGetProperty("defaultRasterBackend", out p) && p.TryGetInt32(out int rb))
                settings.DefaultRasterBackend = Math.Clamp(rb, 0, 5);
            if (root.TryGetProperty("preferredViewportBackend", out p) && p.TryGetInt32(out int vb))
                settings.PreferredViewportBackend = Math.Clamp(vb, 0, 3);
            if (root.TryGetProperty("authorName", out p) && p.ValueKind == JsonValueKind.String)
                settings.AuthorName = p.GetString() ?? string.Empty;
            if (root.TryGetProperty("copyright", out p) && p.ValueKind == JsonValueKind.String)
                settings.Copyright = p.GetString() ?? string.Empty;
            if (root.TryGetProperty("license", out p) && p.ValueKind == JsonValueKind.String)
                settings.License = p.GetString() ?? string.Empty;

            if (root.TryGetProperty("keyBindings", out var kbEl) && kbEl.ValueKind == JsonValueKind.Object)
            {
                foreach (var prop in kbEl.EnumerateObject())
                {
                    if (prop.Value.ValueKind == JsonValueKind.String)
                        settings.KeyBindings[prop.Name] = prop.Value.GetString() ?? string.Empty;
                }
            }

            if (root.TryGetProperty("pressureCurve", out var curveEl) && curveEl.ValueKind == JsonValueKind.Array)
            {
                var pts = new List<CurveControlPoint>();
                foreach (var ptEl in curveEl.EnumerateArray())
                {
                    if (ptEl.ValueKind == JsonValueKind.Array && ptEl.GetArrayLength() == 2 &&
                        ptEl[0].TryGetSingle(out float x) && ptEl[1].TryGetSingle(out float y))
                    {
                        pts.Add(new CurveControlPoint(Math.Clamp(x, 0f, 1f), Math.Clamp(y, 0f, 1f)));
                    }
                }
                if (pts.Count >= 2)
                {
                    pts.Sort((a, b) => a.X.CompareTo(b.X));
                    pts[0] = new CurveControlPoint(0f, pts[0].Y);
                    pts[^1] = new CurveControlPoint(1f, pts[^1].Y);
                    settings.PressureCurve = pts;
                }
            }
        }
        catch
        {
            // Malformed settings file falls back cleanly to defaults.
        }

        return settings;
    }

    public void Save(AppSettings settings)
    {
        string? dir = Path.GetDirectoryName(_path);
        if (!string.IsNullOrEmpty(dir))
            Directory.CreateDirectory(dir);

        string tmp = _path + ".tmp";
        using (var fs = new FileStream(tmp, FileMode.Create, FileAccess.Write, FileShare.None))
        using (var writer = new Utf8JsonWriter(fs, new JsonWriterOptions { Indented = true }))
        {
            writer.WriteStartObject();
            writer.WriteString("themeId", settings.ThemeId);
            writer.WriteString("accentId", settings.AccentId);
            writer.WriteBoolean("showStatusBar", settings.ShowStatusBar);
            writer.WriteBoolean("fitOnOpen", settings.FitOnOpen);
            writer.WriteNumber("undoMemoryMb", Math.Clamp(settings.UndoMemoryMb, 32, 8192));
            writer.WriteNumber("defaultRasterBackend", Math.Clamp(settings.DefaultRasterBackend, 0, 5));
            writer.WriteNumber("preferredViewportBackend", Math.Clamp(settings.PreferredViewportBackend, 0, 3));
            writer.WriteString("authorName", settings.AuthorName);
            writer.WriteString("copyright", settings.Copyright);
            writer.WriteString("license", settings.License);

            if (settings.KeyBindings.Count > 0)
            {
                writer.WritePropertyName("keyBindings");
                writer.WriteStartObject();
                foreach (var (actionId, chord) in settings.KeyBindings)
                    writer.WriteString(actionId, chord);
                writer.WriteEndObject();
            }

            writer.WritePropertyName("pressureCurve");
            writer.WriteStartArray();
            var curve = settings.PressureCurve.Count >= 2 ? settings.PressureCurve : AppSettings.LinearCurve();
            foreach (var pt in curve)
            {
                writer.WriteStartArray();
                writer.WriteNumberValue(MathF.Round(Math.Clamp(pt.X, 0f, 1f), 4));
                writer.WriteNumberValue(MathF.Round(Math.Clamp(pt.Y, 0f, 1f), 4));
                writer.WriteEndArray();
            }
            writer.WriteEndArray();

            writer.WriteEndObject();
        }

        File.Move(tmp, _path, overwrite: true);
    }
}
