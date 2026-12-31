using Prisma.Application.Settings;
using Prisma.Engine;
using Prisma.Infrastructure.Persistence;
using Xunit;

namespace Prisma.UnitTests;

public sealed class SettingsTests
{
    [Fact]
    public void SettingsStore_RoundTripsThemeCurvePerformanceAndAuthor()
    {
        string path = Path.Combine(Path.GetTempPath(), $"prisma-settings-{Guid.NewGuid():N}.json");
        try
        {
            var store = new JsonAppSettingsStore(path);
            var original = new AppSettings
            {
                ThemeId = "graphite",
                AccentId = "teal",
                ShowStatusBar = false,
                FitOnOpen = false,
                PressureCurve = AppSettings.SCurve(),
                UndoMemoryMb = 512,
                DefaultRasterBackend = 3,
                AuthorName = "Studio Test",
                Copyright = "© 2026 Studio",
                License = "CC-BY-4.0"
            };

            store.Save(original);
            var loaded = store.Load();

            Assert.Equal("graphite", loaded.ThemeId);
            Assert.Equal("teal", loaded.AccentId);
            Assert.False(loaded.ShowStatusBar);
            Assert.False(loaded.FitOnOpen);
            Assert.Equal(512, loaded.UndoMemoryMb);
            Assert.Equal(3, loaded.DefaultRasterBackend);
            Assert.Equal("Studio Test", loaded.AuthorName);
            Assert.Equal("© 2026 Studio", loaded.Copyright);
            Assert.Equal("CC-BY-4.0", loaded.License);
            Assert.Equal(original.PressureCurve.Count, loaded.PressureCurve.Count);
            for (int i = 0; i < original.PressureCurve.Count; i++)
            {
                Assert.InRange(MathF.Abs(original.PressureCurve[i].X - loaded.PressureCurve[i].X), 0f, 0.001f);
                Assert.InRange(MathF.Abs(original.PressureCurve[i].Y - loaded.PressureCurve[i].Y), 0f, 0.001f);
            }
        }
        finally
        {
            if (File.Exists(path)) File.Delete(path);
        }
    }

    [Fact]
    public void PressureCurve_EvaluationIsMonotoneAndBounded()
    {
        var soft = AppSettings.SoftCurve();
        var firm = AppSettings.FirmCurve();
        var sCurve = AppSettings.SCurve();

        Assert.True(AppSettings.EvaluateCurve(soft, 0.5f) > 0.55f);
        Assert.True(AppSettings.EvaluateCurve(firm, 0.5f) < 0.45f);
        Assert.InRange(AppSettings.EvaluateCurve(sCurve, 0f), 0f, 0.001f);
        Assert.InRange(AppSettings.EvaluateCurve(sCurve, 1f), 0.999f, 1f);

        float prev = -1f;
        for (int i = 0; i <= 50; i++)
        {
            float y = AppSettings.EvaluateCurve(sCurve, i / 50f);
            Assert.True(y >= prev - 1e-5f, $"Curve dipped at step {i}: {y} < {prev}");
            prev = y;
        }
    }

    [Fact]
    public void EngineHistoryBudget_CanBeReadAndUpdatedThroughAbi()
    {
        using var engine = new PrismaEngine(128, 128);
        ulong target = 512UL * 1024UL * 1024UL;
        engine.HistoryBudgetBytes = target;
        Assert.Equal(target, engine.HistoryBudgetBytes);
    }
}
