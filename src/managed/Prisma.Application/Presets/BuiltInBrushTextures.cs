namespace Prisma.Application.Presets;

public sealed record BrushTextureEntry(string Id, string DisplayName, int Width, int Height, byte[] Alpha);

/// <summary>
/// Deterministic seamless tileable procedural paper and grain textures for the Classic brush engine.
/// </summary>
public static class BuiltInBrushTextures
{
    public const string NoneId = "none";

    private static readonly Lazy<List<BrushTextureEntry>> _entries = new(BuildAll);
    private static readonly object _gate = new();

    public static IReadOnlyList<BrushTextureEntry> All
    {
        get { lock (_gate) return _entries.Value.ToArray(); }
    }

    public static void RegisterCustom(string id, string displayName, int width, int height, byte[] alpha)
    {
        if (string.IsNullOrWhiteSpace(id) || width <= 1 || height <= 1 || alpha.Length < width * height)
            return;
        lock (_gate)
        {
            var list = _entries.Value;
            int idx = list.FindIndex(e => string.Equals(e.Id, id, StringComparison.OrdinalIgnoreCase));
            var entry = new BrushTextureEntry(id, displayName, width, height, alpha);
            if (idx >= 0) list[idx] = entry;
            else list.Add(entry);
        }
    }

    public static BrushTextureEntry? Find(string? id)
    {
        if (string.IsNullOrWhiteSpace(id) || string.Equals(id, NoneId, StringComparison.OrdinalIgnoreCase))
            return null;
        lock (_gate)
        {
            foreach (var entry in _entries.Value)
            {
                if (string.Equals(entry.Id, id, StringComparison.OrdinalIgnoreCase))
                    return entry;
            }
        }
        return null;
    }

    private static List<BrushTextureEntry> BuildAll() =>
    [
        new(NoneId, "None", 0, 0, []),
        BuildFineGrain("fine-grain", "Fine Grain", 64),
        BuildRoughPaper("rough-paper", "Rough Paper", 64),
        BuildCanvasWeave("canvas-weave", "Canvas Weave", 64),
        BuildCharcoalNoise("charcoal-noise", "Charcoal Noise", 64),
        BuildHalftoneDots("halftone-dots", "Halftone Dots", 32)
    ];

    private static float Hash01(int x, int y, int seed)
    {
        uint h = (uint)(x * 374761393 + y * 668265263 + seed * 1442695041);
        h = (h ^ (h >> 13)) * 1274126177u;
        h ^= h >> 16;
        return (h & 0x00FFFFFFu) / 16777215f;
    }

    private static float TileValueNoise(float x, float y, int period, int seed)
    {
        int x0 = ((int)MathF.Floor(x) % period + period) % period;
        int y0 = ((int)MathF.Floor(y) % period + period) % period;
        int x1 = (x0 + 1) % period;
        int y1 = (y0 + 1) % period;
        float fx = x - MathF.Floor(x);
        float fy = y - MathF.Floor(y);
        float ux = fx * fx * (3f - 2f * fx);
        float uy = fy * fy * (3f - 2f * fy);

        float a = Hash01(x0, y0, seed);
        float b = Hash01(x1, y0, seed);
        float c = Hash01(x0, y1, seed);
        float d = Hash01(x1, y1, seed);

        return (a * (1f - ux) + b * ux) * (1f - uy) + (c * (1f - ux) + d * ux) * uy;
    }

    private static BrushTextureEntry BuildFineGrain(string id, string name, int size)
    {
        byte[] data = new byte[size * size];
        for (int y = 0; y < size; y++)
        {
            for (int x = 0; x < size; x++)
            {
                float n1 = TileValueNoise(x * 0.5f, y * 0.5f, size / 2, 11);
                float n2 = Hash01(x, y, 23);
                float v = Math.Clamp(0.28f + 0.42f * n1 + 0.30f * n2, 0f, 1f);
                data[y * size + x] = (byte)Math.Round(v * 255f);
            }
        }
        return new(id, name, size, size, data);
    }

    private static BrushTextureEntry BuildRoughPaper(string id, string name, int size)
    {
        byte[] data = new byte[size * size];
        for (int y = 0; y < size; y++)
        {
            for (int x = 0; x < size; x++)
            {
                float f1 = TileValueNoise(x * 0.125f, y * 0.125f, size / 8, 31);
                float f2 = TileValueNoise(x * 0.25f, y * 0.25f, size / 4, 47);
                float f3 = TileValueNoise(x * 0.5f, y * 0.5f, size / 2, 71);
                float v = f1 * 0.50f + f2 * 0.32f + f3 * 0.18f;
                // Push contrast for authentic watercolor / cold-press tooth.
                v = Math.Clamp((v - 0.5f) * 1.9f + 0.5f, 0f, 1f);
                data[y * size + x] = (byte)Math.Round(v * 255f);
            }
        }
        return new(id, name, size, size, data);
    }

    private static BrushTextureEntry BuildCanvasWeave(string id, string name, int size)
    {
        byte[] data = new byte[size * size];
        for (int y = 0; y < size; y++)
        {
            for (int x = 0; x < size; x++)
            {
                float wx = MathF.Sin(x * (MathF.PI * 2f / 8f)) * 0.5f + 0.5f;
                float wy = MathF.Sin(y * (MathF.PI * 2f / 8f)) * 0.5f + 0.5f;
                bool alt = (((x / 4) + (y / 4)) & 1) == 0;
                float weave = alt ? (0.7f * wx + 0.3f * wy) : (0.3f * wx + 0.7f * wy);
                float grain = Hash01(x, y, 89) * 0.18f;
                float v = Math.Clamp(0.15f + 0.72f * weave + grain, 0f, 1f);
                data[y * size + x] = (byte)Math.Round(v * 255f);
            }
        }
        return new(id, name, size, size, data);
    }

    private static BrushTextureEntry BuildCharcoalNoise(string id, string name, int size)
    {
        byte[] data = new byte[size * size];
        for (int y = 0; y < size; y++)
        {
            for (int x = 0; x < size; x++)
            {
                float coarse = TileValueNoise(x * 0.25f, y * 0.25f, size / 4, 103);
                float speck = Hash01(x, y, 131);
                float v = coarse * 0.45f + speck * 0.55f;
                v = v < 0.38f ? v * 0.35f : Math.Clamp((v - 0.38f) * 1.65f + 0.15f, 0f, 1f);
                data[y * size + x] = (byte)Math.Round(v * 255f);
            }
        }
        return new(id, name, size, size, data);
    }

    private static BrushTextureEntry BuildHalftoneDots(string id, string name, int size)
    {
        byte[] data = new byte[size * size];
        const float cell = 8f;
        for (int y = 0; y < size; y++)
        {
            for (int x = 0; x < size; x++)
            {
                float cx = ((x + 0.5f) % cell) / cell - 0.5f;
                float cy = ((y + 0.5f) % cell) / cell - 0.5f;
                float d = MathF.Sqrt(cx * cx + cy * cy);
                float v = Math.Clamp(1f - Math.Clamp((d - 0.22f) / 0.14f, 0f, 1f), 0f, 1f);
                data[y * size + x] = (byte)Math.Round(v * 255f);
            }
        }
        return new(id, name, size, size, data);
    }
}
