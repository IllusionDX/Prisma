namespace Prisma.Application.Ports;

// A file the application remembers, by its path; the name shown is the file's own.
public sealed record RecentFile(string Path)
{
    public string Name => System.IO.Path.GetFileName(Path);
}

// The recent files the File menu lists, most recent first.
public interface IRecentFiles
{
    IReadOnlyList<RecentFile> List();
    void Add(string path);
    void Forget(string path);
    void Clear();
}
