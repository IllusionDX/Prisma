using System.Text.Json;
using System.Text.Json.Serialization;
using Prisma.Application.Ports;

namespace Prisma.Infrastructure.Persistence;

// The files the File menu remembers, one versioned JSON text file in the application's data
// directory. The order of `recent` is the order the menu shows: most recent first.
public sealed class RecentFilesStore : IRecentFiles
{
    public const int Capacity = 10;

    private readonly string _path;
    private readonly List<string> _paths = [];

    public RecentFilesStore(string path)
    {
        _path = path;
        Load();
    }

    // %APPDATA%/IllusionDX/Prisma/recent-files.json: the same data tree the reference app
    // keeps its settings in.
    public static string DefaultPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "IllusionDX", "Prisma", "recent-files.json");

    public IReadOnlyList<RecentFile> List() => _paths.Select(p => new RecentFile(p)).ToList();

    public void Add(string path)
    {
        if (string.IsNullOrWhiteSpace(path)) return;
        string full = Path.GetFullPath(path);
        _paths.RemoveAll(p => string.Equals(p, full, StringComparison.OrdinalIgnoreCase));
        _paths.Insert(0, full);
        if (_paths.Count > Capacity) _paths.RemoveRange(Capacity, _paths.Count - Capacity);
        Save();
    }

    public void Forget(string path)
    {
        if (_paths.RemoveAll(p => string.Equals(p, path, StringComparison.OrdinalIgnoreCase)) > 0)
            Save();
    }

    public void Clear()
    {
        if (_paths.Count == 0) return;
        _paths.Clear();
        Save();
    }

    private void Load()
    {
        try
        {
            if (!File.Exists(_path)) return;
            using FileStream stream = File.OpenRead(_path);
            RecentFilesFile? file =
                JsonSerializer.Deserialize(stream, RecentFilesJson.Default.RecentFilesFile);
            if (file?.Recent is null) return;
            foreach (string entry in file.Recent)
            {
                if (string.IsNullOrWhiteSpace(entry)) continue;
                if (_paths.Any(p => string.Equals(p, entry, StringComparison.OrdinalIgnoreCase)))
                    continue;
                _paths.Add(entry);
                if (_paths.Count == Capacity) break;
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            // A missing or unreadable list is a first run, not a failure: the menu starts empty.
            _paths.Clear();
        }
    }

    private void Save()
    {
        Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
        string temporary = _path + ".tmp";
        using (FileStream stream = File.Create(temporary))
        {
            JsonSerializer.Serialize(stream, new RecentFilesFile { Recent = _paths },
                RecentFilesJson.Default.RecentFilesFile);
        }
        File.Move(temporary, _path, overwrite: true);
    }
}

internal sealed class RecentFilesFile
{
    public int Version { get; set; } = 1;
    public List<string>? Recent { get; set; }
}

[JsonSourceGenerationOptions(WriteIndented = true,
    PropertyNamingPolicy = JsonKnownNamingPolicy.CamelCase)]
[JsonSerializable(typeof(RecentFilesFile))]
internal sealed partial class RecentFilesJson : JsonSerializerContext
{
}
