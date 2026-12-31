using System.Text.Json;
using Prisma.Application.Ports;
using Prisma.Application.Presets;

namespace Prisma.Infrastructure.Persistence;

/// <summary>
/// NativeAOT-safe (zero reflection) JSON store for Moko-style brush folders,
/// folder/brush shortcuts, and favorites in %LOCALAPPDATA%\Prisma\brush-library.json.
/// </summary>
public sealed class JsonBrushLibraryStore : IBrushLibraryStore
{
    private readonly string _path;

    public JsonBrushLibraryStore(string? path = null)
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
            _path = Path.Combine(baseDir, "Prisma", "brush-library.json");
        }
    }

    public BrushLibraryLayout? Load()
    {
        if (!File.Exists(_path)) return null;
        try
        {
            byte[] bytes = File.ReadAllBytes(_path);
            using var doc = JsonDocument.Parse(bytes);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return null;

            var layout = new BrushLibraryLayout();
            if (root.TryGetProperty("folders", out var foldersEl) && foldersEl.ValueKind == JsonValueKind.Array)
            {
                foreach (var fEl in foldersEl.EnumerateArray())
                {
                    if (fEl.ValueKind != JsonValueKind.Object) continue;
                    var rec = new BrushFolderRecord();
                    if (fEl.TryGetProperty("id", out var p) && p.ValueKind == JsonValueKind.String)
                        rec.Id = p.GetString() ?? string.Empty;
                    if (fEl.TryGetProperty("name", out p) && p.ValueKind == JsonValueKind.String)
                        rec.Name = p.GetString() ?? string.Empty;
                    if (fEl.TryGetProperty("expanded", out p) && (p.ValueKind == JsonValueKind.True || p.ValueKind == JsonValueKind.False))
                        rec.Expanded = p.GetBoolean();
                    if (fEl.TryGetProperty("shortcutKey", out p) && p.ValueKind == JsonValueKind.String)
                        rec.ShortcutKey = p.GetString();
                    if (fEl.TryGetProperty("lastBrushId", out p) && p.ValueKind == JsonValueKind.String)
                        rec.LastBrushId = p.GetString();
                    if (fEl.TryGetProperty("brushIds", out p) && p.ValueKind == JsonValueKind.Array)
                    {
                        foreach (var bEl in p.EnumerateArray())
                        {
                            if (bEl.ValueKind == JsonValueKind.String && bEl.GetString() is { Length: > 0 } bid)
                                rec.BrushIds.Add(bid);
                        }
                    }
                    if (!string.IsNullOrWhiteSpace(rec.Id) && !string.IsNullOrWhiteSpace(rec.Name))
                        layout.Folders.Add(rec);
                }
            }

            if (root.TryGetProperty("brushShortcuts", out var bsEl) && bsEl.ValueKind == JsonValueKind.Object)
            {
                foreach (var prop in bsEl.EnumerateObject())
                {
                    if (prop.Value.ValueKind == JsonValueKind.String &&
                        prop.Value.GetString() is { Length: > 0 } key)
                    {
                        layout.BrushShortcuts[prop.Name] = key;
                    }
                }
            }

            if (root.TryGetProperty("favorites", out var favEl) && favEl.ValueKind == JsonValueKind.Array)
            {
                foreach (var el in favEl.EnumerateArray())
                {
                    if (el.ValueKind == JsonValueKind.String && el.GetString() is { Length: > 0 } fid)
                        layout.FavoriteBrushIds.Add(fid);
                }
            }

            return layout;
        }
        catch
        {
            return null;
        }
    }

    public void Save(BrushLibraryLayout layout)
    {
        try
        {
            string? dir = Path.GetDirectoryName(_path);
            if (!string.IsNullOrEmpty(dir))
                Directory.CreateDirectory(dir);

            string tmp = _path + ".tmp";
            using (var fs = new FileStream(tmp, FileMode.Create, FileAccess.Write, FileShare.None))
            using (var writer = new Utf8JsonWriter(fs, new JsonWriterOptions { Indented = true }))
            {
                writer.WriteStartObject();

                writer.WritePropertyName("folders");
                writer.WriteStartArray();
                foreach (var f in layout.Folders)
                {
                    writer.WriteStartObject();
                    writer.WriteString("id", f.Id);
                    writer.WriteString("name", f.Name);
                    writer.WriteBoolean("expanded", f.Expanded);
                    if (!string.IsNullOrWhiteSpace(f.ShortcutKey))
                        writer.WriteString("shortcutKey", f.ShortcutKey);
                    if (!string.IsNullOrWhiteSpace(f.LastBrushId))
                        writer.WriteString("lastBrushId", f.LastBrushId);
                    writer.WritePropertyName("brushIds");
                    writer.WriteStartArray();
                    foreach (string bid in f.BrushIds)
                        writer.WriteStringValue(bid);
                    writer.WriteEndArray();
                    writer.WriteEndObject();
                }
                writer.WriteEndArray();

                writer.WritePropertyName("brushShortcuts");
                writer.WriteStartObject();
                foreach (var kv in layout.BrushShortcuts)
                {
                    if (!string.IsNullOrWhiteSpace(kv.Value))
                        writer.WriteString(kv.Key, kv.Value);
                }
                writer.WriteEndObject();

                writer.WritePropertyName("favorites");
                writer.WriteStartArray();
                foreach (string fid in layout.FavoriteBrushIds)
                    writer.WriteStringValue(fid);
                writer.WriteEndArray();

                writer.WriteEndObject();
            }

            File.Move(tmp, _path, overwrite: true);
        }
        catch
        {
            // Never crash UI on disk save failure.
        }
    }
}
