using Prisma.Infrastructure.Persistence;
using Xunit;

namespace Prisma.UnitTests;

public sealed class RecentFilesStoreTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), $"prisma_recent_{Guid.NewGuid():N}");

    public void Dispose()
    {
        if (Directory.Exists(_dir)) Directory.Delete(_dir, recursive: true);
    }

    private string StorePath => Path.Combine(_dir, "recent-files.json");

    private static string Clip(string name) => Path.Combine(Path.GetTempPath(), name);

    [Fact]
    public void Add_PutsTheNewestFirst_WithoutDuplicates_AndKeepsTen()
    {
        var store = new RecentFilesStore(StorePath);
        for (int i = 0; i < 12; i++)
            store.Add(Clip($"doc{i}.clip"));
        store.Add(Clip("doc5.clip"));   // already there: it comes back to the front

        var list = store.List();
        Assert.Equal(RecentFilesStore.Capacity, list.Count);
        Assert.Equal("doc5.clip", list[0].Name);
        Assert.Equal("doc11.clip", list[1].Name);
        Assert.DoesNotContain(list, entry => entry.Name == "doc1.clip");
        Assert.Contains(list, entry => entry.Name == "doc2.clip");
    }

    [Fact]
    public void List_ReloadsFromTheFile()
    {
        var store = new RecentFilesStore(StorePath);
        store.Add(Clip("a.clip"));
        store.Add(Clip("b.clip"));

        var reloaded = new RecentFilesStore(StorePath);
        Assert.Equal(["b.clip", "a.clip"], reloaded.List().Select(file => file.Name));
    }

    [Fact]
    public void Forget_AndClear_ReachTheFile()
    {
        var store = new RecentFilesStore(StorePath);
        store.Add(Clip("a.clip"));
        store.Add(Clip("b.clip"));
        store.Forget(Clip("a.clip"));
        Assert.Equal(["b.clip"], store.List().Select(file => file.Name));

        store.Clear();
        Assert.Empty(store.List());
        Assert.Empty(new RecentFilesStore(StorePath).List());
    }

    [Fact]
    public void BrokenFile_IsAFirstRun_NotAFailure()
    {
        Directory.CreateDirectory(_dir);
        File.WriteAllText(StorePath, "{ this is not json");
        var store = new RecentFilesStore(StorePath);
        Assert.Empty(store.List());

        store.Add(Clip("a.clip"));
        Assert.Single(new RecentFilesStore(StorePath).List());
    }
}
