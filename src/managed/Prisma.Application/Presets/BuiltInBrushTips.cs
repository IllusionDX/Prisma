namespace Prisma.Application.Presets;

public sealed record BrushTipEntry(string Id, string DisplayName, int Width, int Height, byte[] Alpha);

/// <summary>
/// Built-in procedural studio brush tip shapes (Material tips) for the Classic engine.
/// </summary>
public static class BuiltInBrushTips
{
    public const string CircleId = "circle";

    private static readonly Lazy<List<BrushTipEntry>> _entries = new(BuildAll);
    private static readonly object _gate = new();

    public static IReadOnlyList<BrushTipEntry> All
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
            var entry = new BrushTipEntry(id, displayName, width, height, alpha);
            if (idx >= 0) list[idx] = entry;
            else list.Add(entry);
        }
    }

    public static BrushTipEntry? Find(string? id)
    {
        if (string.IsNullOrWhiteSpace(id) || string.Equals(id, CircleId, StringComparison.OrdinalIgnoreCase))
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

    private static List<BrushTipEntry> BuildAll() =>
    [
        new(CircleId, "Circle (Parametric)", 0, 0, []),
        BuildFlatChisel("flat-chisel", "Flat Chisel", 64, 32),
        BuildBristleCluster("bristle-cluster", "Acrylic Bristle", 64, 64),
        BuildChalkDab("chalk-dab", "Chalk & Pastel", 64, 64),
        BuildDryInk("dry-ink", "Dry Sumi Ink", 64, 64),
        BuildCharcoalTip("charcoal-tip", "Charcoal Stick", 64, 48),
        BuildSoftStar("soft-star", "Sparkle Star", 64, 64)
    ];

    private static float Hash01(int x, int y, int seed)
    {
        uint h = (uint)(x * 374761393 + y * 668265263 + seed * 1442695041);
        h = (h ^ (h >> 13)) * 1274126177u;
        h ^= h >> 16;
        return (h & 0x00FFFFFFu) / 16777215f;
    }

    private static BrushTipEntry BuildFlatChisel(string id, string name, int w, int h)
    {
        byte[] data = new byte[w * h];
        float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f;
        float rx = w * 0.44f, ry = h * 0.36f;
        for (int y = 0; y < h; y++)
        {
            for (int x = 0; x < w; x++)
            {
                float dx = MathF.Abs(x - cx) / rx;
                float dy = MathF.Abs(y - cy) / ry;
                // Rounded superellipse chisel nib
                float d = MathF.Pow(MathF.Pow(dx, 4f) + MathF.Pow(dy, 4f), 0.25f);
                float cov = Math.Clamp(1f - (d - 0.88f) / 0.14f, 0f, 1f);
                data[y * w + x] = (byte)Math.Round(cov * 255f);
            }
        }
        return new(id, name, w, h, data);
    }

    private static BrushTipEntry BuildBristleCluster(string id, string name, int w, int h)
    {
        byte[] data = new byte[w * h];
        const int fibers = 34;
        float[] fx = new float[fibers];
        float[] fy = new float[fibers];
        float[] fr = new float[fibers];
        for (int i = 0; i < fibers; i++)
        {
            float ang = Hash01(i, 1, 17) * MathF.PI * 2f;
            float rad = MathF.Sqrt(Hash01(i, 2, 29)) * 0.38f;
            fx[i] = (0.5f + MathF.Cos(ang) * rad) * w;
            fy[i] = (0.5f + MathF.Sin(ang) * rad * 0.65f) * h;
            fr[i] = (0.045f + Hash01(i, 3, 43) * 0.055f) * w;
        }
        for (int y = 0; y < h; y++)
        {
            for (int x = 0; x < w; x++)
            {
                float best = 0f;
                for (int i = 0; i < fibers; i++)
                {
                    float dx = x + 0.5f - fx[i];
                    float dy = y + 0.5f - fy[i];
                    float d = MathF.Sqrt(dx * dx + dy * dy) / fr[i];
                    float c = Math.Clamp(1f - (d - 0.6f) / 0.45f, 0f, 1f);
                    if (c > best) best = c;
                }
                data[y * w + x] = (byte)Math.Round(best * 255f);
            }
        }
        return new(id, name, w, h, data);
    }

    private static BrushTipEntry BuildChalkDab(string id, string name, int w, int h)
    {
        byte[] data = new byte[w * h];
        float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f;
        float r = w * 0.45f;
        for (int y = 0; y < h; y++)
        {
            for (int x = 0; x < w; x++)
            {
                float dx = (x - cx) / r;
                float dy = (y - cy) / r;
                float dist = MathF.Sqrt(dx * dx + dy * dy);
                float edge = Math.Clamp(1f - (dist - 0.55f) / 0.45f, 0f, 1f);
                float grain = Hash01(x / 2, y / 2, 61) * 0.55f + Hash01(x, y, 79) * 0.45f;
                float cov = edge > 0f ? Math.Clamp(edge * (0.25f + 1.15f * grain) - 0.18f, 0f, 1f) : 0f;
                data[y * w + x] = (byte)Math.Round(cov * 255f);
            }
        }
        return new(id, name, w, h, data);
    }

    private static BrushTipEntry BuildDryInk(string id, string name, int w, int h)
    {
        byte[] data = new byte[w * h];
        float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f;
        float r = w * 0.46f;
        for (int y = 0; y < h; y++)
        {
            for (int x = 0; x < w; x++)
            {
                float dx = (x - cx) / r;
                float dy = (y - cy) / r;
                float ang = MathF.Atan2(dy, dx);
                float wobble = 0.85f + 0.14f * MathF.Sin(ang * 5f + 0.7f) + 0.08f * MathF.Cos(ang * 11f);
                float dist = MathF.Sqrt(dx * dx + dy * dy) / wobble;
                float baseCov = Math.Clamp(1f - (dist - 0.72f) / 0.28f, 0f, 1f);
                float streak = Hash01(x / 3, y, 97);
                float cov = baseCov * (streak > 0.28f ? 1f : streak * 2.1f);
                data[y * w + x] = (byte)Math.Round(Math.Clamp(cov, 0f, 1f) * 255f);
            }
        }
        return new(id, name, w, h, data);
    }

    private static BrushTipEntry BuildCharcoalTip(string id, string name, int w, int h)
    {
        byte[] data = new byte[w * h];
        float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f;
        float rx = w * 0.46f, ry = h * 0.42f;
        for (int y = 0; y < h; y++)
        {
            for (int x = 0; x < w; x++)
            {
                float dx = (x - cx) / rx;
                float dy = (y - cy) / ry;
                float dist = MathF.Sqrt(dx * dx + dy * dy);
                float mask = Math.Clamp(1f - (dist - 0.5f) / 0.5f, 0f, 1f);
                float tooth = Hash01(x / 2, y / 2, 113) * 0.6f + Hash01(x, y, 149) * 0.4f;
                float cov = mask * (tooth > 0.35f ? 0.95f : tooth * 1.4f);
                data[y * w + x] = (byte)Math.Round(Math.Clamp(cov, 0f, 1f) * 255f);
            }
        }
        return new(id, name, w, h, data);
    }

    private static BrushTipEntry BuildSoftStar(string id, string name, int w, int h)
    {
        byte[] data = new byte[w * h];
        float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f;
        float r = w * 0.46f;
        for (int y = 0; y < h; y++)
        {
            for (int x = 0; x < w; x++)
            {
                float dx = MathF.Abs(x - cx) / r;
                float dy = MathF.Abs(y - cy) / r;
                float core = Math.Clamp(1f - MathF.Sqrt(dx * dx + dy * dy) * 2.2f, 0f, 1f);
                float rays = Math.Clamp(1f - (MathF.Sqrt(dx) + MathF.Sqrt(dy)) * 0.95f, 0f, 1f);
                float cov = Math.Clamp(MathF.Max(core, rays), 0f, 1f);
                data[y * w + x] = (byte)Math.Round(cov * 255f);
            }
        }
        return new(id, name, w, h, data);
    }
}
