namespace Prisma.Application.Settings;

public readonly record struct CurveControlPoint(float X, float Y);

/// <summary>
/// Persisted application preferences (theme, tablet pressure curve, performance, and author metadata).
/// </summary>
public sealed class AppSettings
{
    // Interface
    public string ThemeId { get; set; } = "obsidian";
    public string AccentId { get; set; } = "blue";
    public bool ShowStatusBar { get; set; } = true;
    public bool FitOnOpen { get; set; } = true;

    // Tablet & Stylus (monotone control points in [0, 1] x [0, 1])
    public List<CurveControlPoint> PressureCurve { get; set; } = [new(0f, 0f), new(1f, 1f)];

    // Performance
    public int UndoMemoryMb { get; set; } = 256;
    public int DefaultRasterBackend { get; set; } = 0; // 0=Auto, 1=Scalar, 2=Avx2, 3=Vulkan, 4=D3D11Compute, 5=Sse2
    public int PreferredViewportBackend { get; set; } = 0; // 0=Auto (Vulkan->D3D11), 1=Vulkan, 2=D3D11

    // Author / Export metadata
    public string AuthorName { get; set; } = string.Empty;
    public string Copyright { get; set; } = string.Empty;
    public string License { get; set; } = string.Empty;

    // Rebindable action shortcut overrides (actionId -> "Ctrl+T", "Shift+H", etc.)
    public Dictionary<string, string> KeyBindings { get; set; } = new(StringComparer.OrdinalIgnoreCase);

    public AppSettings Clone() => new()
    {
        ThemeId = ThemeId,
        AccentId = AccentId,
        ShowStatusBar = ShowStatusBar,
        FitOnOpen = FitOnOpen,
        PressureCurve = [.. PressureCurve],
        UndoMemoryMb = UndoMemoryMb,
        DefaultRasterBackend = DefaultRasterBackend,
        PreferredViewportBackend = PreferredViewportBackend,
        AuthorName = AuthorName,
        Copyright = Copyright,
        License = License,
        KeyBindings = new Dictionary<string, string>(KeyBindings, StringComparer.OrdinalIgnoreCase),
    };

    public float[] ToFlatPressureCurveXy()
    {
        if (PressureCurve.Count < 2)
            return [0f, 0f, 1f, 1f];

        var sorted = PressureCurve
            .Select(p => new CurveControlPoint(Math.Clamp(p.X, 0f, 1f), Math.Clamp(p.Y, 0f, 1f)))
            .OrderBy(p => p.X)
            .ToList();
        sorted[0] = new CurveControlPoint(0f, sorted[0].Y);
        sorted[^1] = new CurveControlPoint(1f, sorted[^1].Y);

        var flat = new float[sorted.Count * 2];
        for (int i = 0; i < sorted.Count; i++)
        {
            flat[i * 2] = sorted[i].X;
            flat[i * 2 + 1] = sorted[i].Y;
        }
        return flat;
    }

    public static List<CurveControlPoint> LinearCurve() => [new(0f, 0f), new(1f, 1f)];
    public static List<CurveControlPoint> SoftCurve() => [new(0f, 0f), new(0.32f, 0.56f), new(1f, 1f)];
    public static List<CurveControlPoint> FirmCurve() => [new(0f, 0f), new(0.68f, 0.42f), new(1f, 1f)];
    public static List<CurveControlPoint> SCurve() => [new(0f, 0f), new(0.28f, 0.16f), new(0.72f, 0.84f), new(1f, 1f)];

    /// <summary>
    /// Evaluates the monotone Fritsch-Carlson cubic Hermite curve (matching prisma::Curve in C++).
    /// </summary>
    public static float EvaluateCurve(IReadOnlyList<CurveControlPoint> pts, float x)
    {
        if (pts.Count < 2) return Math.Clamp(x, 0f, 1f);
        float t = Math.Clamp(x, 0f, 1f);
        int n = pts.Count;
        if (t <= pts[0].X) return Math.Clamp(pts[0].Y, 0f, 1f);
        if (t >= pts[n - 1].X) return Math.Clamp(pts[n - 1].Y, 0f, 1f);

        // Compute Fritsch-Carlson monotone tangents.
        Span<float> d = n <= 32 ? stackalloc float[n - 1] : new float[n - 1];
        Span<float> m = n <= 32 ? stackalloc float[n] : new float[n];
        for (int i = 0; i < n - 1; i++)
        {
            float dx = Math.Max(1e-5f, pts[i + 1].X - pts[i].X);
            d[i] = (pts[i + 1].Y - pts[i].Y) / dx;
        }

        m[0] = d[0];
        m[n - 1] = d[n - 2];
        for (int i = 1; i < n - 1; i++)
        {
            m[i] = (d[i - 1] * d[i] <= 0f) ? 0f : 0.5f * (d[i - 1] + d[i]);
        }

        for (int i = 0; i < n - 1; i++)
        {
            if (MathF.Abs(d[i]) < 1e-6f)
            {
                m[i] = 0f;
                m[i + 1] = 0f;
            }
            else
            {
                float a = m[i] / d[i];
                float b = m[i + 1] / d[i];
                float s2 = a * a + b * b;
                if (s2 > 9f)
                {
                    float tau = 3f / MathF.Sqrt(s2);
                    m[i] = tau * a * d[i];
                    m[i + 1] = tau * b * d[i];
                }
            }
        }

        int seg = 0;
        while (seg < n - 2 && t > pts[seg + 1].X) seg++;

        float h = Math.Max(1e-5f, pts[seg + 1].X - pts[seg].X);
        float u = Math.Clamp((t - pts[seg].X) / h, 0f, 1f);
        float u2 = u * u;
        float u3 = u2 * u;

        float h00 = 2f * u3 - 3f * u2 + 1f;
        float h10 = u3 - 2f * u2 + u;
        float h01 = -2f * u3 + 3f * u2;
        float h11 = u3 - u2;

        float y = h00 * pts[seg].Y + h10 * h * m[seg] + h01 * pts[seg + 1].Y + h11 * h * m[seg + 1];
        return Math.Clamp(y, 0f, 1f);
    }
}
