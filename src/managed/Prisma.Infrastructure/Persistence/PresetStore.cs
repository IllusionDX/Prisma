using System.Reflection;
using System.Text;
using System.Text.Json;
using Prisma.Application.Ports;
using Prisma.Application.Presets;
using Prisma.Application.Tools;

namespace Prisma.Infrastructure.Persistence;

// The .ptl brush preset files. Factory presets are embedded resources of this assembly
// (Presets/<tool>/*.ptl); the user's own copies live in <root>/<tool>/*.ptl in the app's data
// folder. Both sides are the same JSON: no version field, unknown keys ignored, a missing key
// takes the sub-tool's default.
public sealed class PresetStore : IPresetStore
{
    private const string ResourceMarker = ".Presets.";

    private static readonly (string Name, ToolKind Tool)[] ToolNames =
    [
        ("pen", ToolKind.Pen),
        ("pencil", ToolKind.Pencil),
        ("brush", ToolKind.Brush),
        ("eraser", ToolKind.Eraser),
        ("fill", ToolKind.Fill),
        ("eyedropper", ToolKind.Eyedropper),
        ("hand", ToolKind.Hand)
    ];

    private readonly string _root;

    public PresetStore(string root) => _root = root;

    // %APPDATA%/IllusionDX/Prisma/presets: beside recent-files.json in the app's data tree.
    public static string DefaultRoot => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "IllusionDX", "Prisma", "presets");

    public IReadOnlyList<BrushPreset> Load()
    {
        LoadCustomMaterials();
        // A user copy with the same tool and name shadows the factory preset.
        var merged = new Dictionary<string, BrushPreset>(StringComparer.OrdinalIgnoreCase);
        foreach (string text in FactoryTexts()) AddParsed(merged, text);
        foreach (string text in UserTexts()) AddParsed(merged, text);
        return merged.Values
            .OrderBy(p => p.Order ?? int.MaxValue)
            .ThenBy(p => p.Name, StringComparer.OrdinalIgnoreCase)
            .ToList();
    }

    public void SaveCustomMaterial(string id, string displayName, bool isTip, int width, int height, byte[] alpha)
    {
        if (string.IsNullOrWhiteSpace(id) || width <= 1 || height <= 1 || alpha.Length < width * height)
            return;
        if (isTip)
            BuiltInBrushTips.RegisterCustom(id, displayName, width, height, alpha);
        else
            BuiltInBrushTextures.RegisterCustom(id, displayName, width, height, alpha);

        string dir = Path.Combine(_root, "materials");
        Directory.CreateDirectory(dir);
        string ext = isTip ? ".tip" : ".tex";
        string path = Path.Combine(dir, SafeFileName(id) + ext);
        using var fs = File.Create(path);
        using var bw = new BinaryWriter(fs, Encoding.UTF8);
        bw.Write(0x504D534Bu); // "PMSK"
        bw.Write(width);
        bw.Write(height);
        bw.Write(displayName);
        bw.Write(alpha, 0, width * height);
    }

    private void LoadCustomMaterials()
    {
        string dir = Path.Combine(_root, "materials");
        if (!Directory.Exists(dir)) return;
        foreach (string file in Directory.EnumerateFiles(dir, "*.*"))
        {
            bool isTip = file.EndsWith(".tip", StringComparison.OrdinalIgnoreCase);
            bool isTex = file.EndsWith(".tex", StringComparison.OrdinalIgnoreCase);
            if (!isTip && !isTex) continue;
            try
            {
                using var fs = File.OpenRead(file);
                using var br = new BinaryReader(fs, Encoding.UTF8);
                if (br.ReadUInt32() != 0x504D534Bu) continue;
                int w = br.ReadInt32();
                int h = br.ReadInt32();
                string displayName = br.ReadString();
                if (w <= 1 || h <= 1 || w > 4096 || h > 4096) continue;
                byte[] alpha = br.ReadBytes(w * h);
                if (alpha.Length != w * h) continue;
                string id = Path.GetFileNameWithoutExtension(file);
                if (isTip) BuiltInBrushTips.RegisterCustom(id, displayName, w, h, alpha);
                else BuiltInBrushTextures.RegisterCustom(id, displayName, w, h, alpha);
            }
            catch
            {
                // Skip unreadable/corrupt custom material files gracefully.
            }
        }
    }

    public void Save(BrushPreset preset)
    {
        string toolDirectory = Path.Combine(_root, ToolName(preset.Tool));
        Directory.CreateDirectory(toolDirectory);
        string path = Path.Combine(toolDirectory, SafeFileName(preset.Name) + ".ptl");
        string temporary = path + ".tmp";
        File.WriteAllText(temporary, Write(preset) + Environment.NewLine, new UTF8Encoding(false));
        File.Move(temporary, path, overwrite: true);
    }

    public void Delete(BrushPreset preset)
    {
        try
        {
            string path = Path.Combine(_root, ToolName(preset.Tool), SafeFileName(preset.Name) + ".ptl");
            if (File.Exists(path)) File.Delete(path);
        }
        catch
        {
            // Ignore file-in-use or read-only errors on factory-only presets.
        }
    }

    private static void AddParsed(Dictionary<string, BrushPreset> merged, string text)
    {
        BrushPreset? preset = Parse(text);
        if (preset is null) return;
        merged[$"{preset.Tool}/{preset.Name}"] = preset;
    }

    private static IEnumerable<string> FactoryTexts()
    {
        Assembly assembly = typeof(PresetStore).Assembly;
        foreach (string name in assembly.GetManifestResourceNames())
        {
            if (!name.EndsWith(".ptl", StringComparison.OrdinalIgnoreCase)) continue;
            if (!name.Contains(ResourceMarker, StringComparison.Ordinal)) continue;
            using Stream? stream = assembly.GetManifestResourceStream(name);
            if (stream is null) continue;
            using var reader = new StreamReader(stream, Encoding.UTF8);
            yield return reader.ReadToEnd();
        }
    }

    private IEnumerable<string> UserTexts()
    {
        if (!Directory.Exists(_root)) yield break;
        foreach (string file in Directory.EnumerateFiles(_root, "*.ptl", SearchOption.AllDirectories))
        {
            string text;
            try
            {
                text = File.ReadAllText(file);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                // An unreadable preset is skipped, never a reason to lose the others.
                continue;
            }
            yield return text;
        }
    }

    // ---- the .ptl text ----

    private static string Write(BrushPreset preset)
    {
        using var stream = new MemoryStream();
        using (var w = new Utf8JsonWriter(stream, new JsonWriterOptions { Indented = true }))
        {
            w.WriteStartObject();
            w.WriteString("tool", ToolName(preset.Tool));
            w.WriteString("name", preset.Name);
            w.WriteString("id", preset.Id);
            if (preset.Order is int order) w.WriteNumber("order", order);
            w.WriteNumber("size", preset.Size);
            w.WriteNumber("hardness", preset.Hardness);
            w.WriteNumber("opacity", preset.Opacity);
            w.WriteNumber("flow", preset.Flow);
            w.WriteNumber("spacing", preset.Spacing);
            w.WriteNumber("stabilizer", preset.Stabilizer);
            w.WriteNumber("taper", preset.Taper);
            w.WriteNumber("antialias", preset.Antialias);
            w.WriteBoolean("adjustBySpeed", preset.AdjustBySpeed);
            w.WriteBoolean("washMode", preset.WashMode);
            w.WriteNumber("fillTolerance", preset.FillTolerance);
            w.WriteBoolean("pressureSize", preset.PressureSize);
            w.WriteNumber("pressureSizeMin", preset.PressureSizeMin);
            w.WriteBoolean("pressureOpacity", preset.PressureOpacity);
            w.WriteNumber("pressureOpacityMin", preset.PressureOpacityMin);
            w.WriteNumber("angleDegrees", preset.AngleDegrees);
            w.WriteNumber("scatterPercent", preset.ScatterPercent);
            w.WriteString("spline", preset.CentripetalSpline ? "centripetal" : "uniform");
            if (preset.BlendMode != 0) w.WriteNumber("blendMode", preset.BlendMode);
            if (preset.SpeedSize) w.WriteBoolean("speedSize", true);
            if (preset.SizeJitter > 0.0) w.WriteNumber("sizeJitter", preset.SizeJitter);
            if (preset.SpeedOpacity) w.WriteBoolean("speedOpacity", true);
            if (preset.OpacityJitter > 0.0) w.WriteNumber("opacityJitter", preset.OpacityJitter);
            if (preset.AngleFollowDirection) w.WriteBoolean("angleFollowDirection", true);
            if (preset.AngleJitter > 0.0) w.WriteNumber("angleJitter", preset.AngleJitter);
            if (preset.PressureScatter) w.WriteBoolean("pressureScatter", true);
            if (preset.ScatterJitter > 0.0) w.WriteNumber("scatterJitter", preset.ScatterJitter);
            if (!string.IsNullOrWhiteSpace(preset.TextureId) &&
                !string.Equals(preset.TextureId, BuiltInBrushTextures.NoneId, StringComparison.OrdinalIgnoreCase))
            {
                w.WriteString("textureId", preset.TextureId);
                w.WriteNumber("textureDepth", preset.TextureDepth);
                w.WriteNumber("textureScale", preset.TextureScale);
                w.WriteNumber("textureAngle", preset.TextureAngle);
                if (preset.TextureInvert) w.WriteBoolean("textureInvert", true);
                if (Math.Abs(preset.TextureBrightness) > 0.001) w.WriteNumber("textureBrightness", preset.TextureBrightness);
                if (Math.Abs(preset.TextureContrast) > 0.001) w.WriteNumber("textureContrast", preset.TextureContrast);
                if (preset.TextureEmphasizeDensity) w.WriteBoolean("textureEmphasizeDensity", true);
                if (preset.TextureMode != 1) w.WriteNumber("textureMode", preset.TextureMode);
                if (preset.TextureApplyPerPlot) w.WriteBoolean("textureApplyPerPlot", true);
            }
            if (preset.AtLeastOnePixel) w.WriteBoolean("atLeastOnePixel", true);
            if (!string.IsNullOrWhiteSpace(preset.TipId) &&
                !string.Equals(preset.TipId, BuiltInBrushTips.CircleId, StringComparison.OrdinalIgnoreCase))
                w.WriteString("tipId", preset.TipId);
            if (preset.Thickness < 0.999) w.WriteNumber("thickness", preset.Thickness);
            if (preset.ThicknessDirection != 0) w.WriteNumber("thicknessDirection", preset.ThicknessDirection);
            if (preset.FlipHorizontal != 0) w.WriteNumber("flipHorizontal", preset.FlipHorizontal);
            if (preset.FlipVertical != 0) w.WriteNumber("flipVertical", preset.FlipVertical);
            if (preset.AdjustDensityByGap) w.WriteBoolean("adjustDensityByGap", true);
            if (preset.ColorJitterPerDab)
            {
                w.WriteBoolean("colorJitterPerDab", true);
                w.WriteNumber("jitterHue", preset.JitterHue);
                w.WriteNumber("jitterSaturation", preset.JitterSaturation);
                w.WriteNumber("jitterLuminosity", preset.JitterLuminosity);
                w.WriteNumber("jitterSubColor", preset.JitterSubColor);
            }
            if (preset.ColorJitterPerStroke)
            {
                w.WriteBoolean("colorJitterPerStroke", true);
                w.WriteNumber("strokeJitterHue", preset.StrokeJitterHue);
                w.WriteNumber("strokeJitterSaturation", preset.StrokeJitterSaturation);
                w.WriteNumber("strokeJitterLuminosity", preset.StrokeJitterLuminosity);
                w.WriteNumber("strokeJitterSubColor", preset.StrokeJitterSubColor);
            }
            if (preset.StartEndTarget != 0)
            {
                w.WriteNumber("startEndTarget", preset.StartEndTarget);
                w.WriteBoolean("startEnabled", preset.StartEnabled);
                w.WriteNumber("startLength", preset.StartLength);
                w.WriteBoolean("endEnabled", preset.EndEnabled);
                w.WriteNumber("endLength", preset.EndLength);
                w.WriteBoolean("startEndBySpeed", preset.StartEndBySpeed);
            }
            if (preset.ColorMixing)
            {
                w.WriteBoolean("colorMixing", true);
                w.WriteNumber("colorMixingMode", preset.ColorMixingMode);
                w.WriteNumber("amountOfPaint", preset.AmountOfPaint);
                w.WriteNumber("densityOfPaint", preset.DensityOfPaint);
                w.WriteNumber("colorStretch", preset.ColorStretch);
                w.WriteBoolean("perceptualMixing", preset.PerceptualMixing);
            }
            if (preset.SprayingEnabled)
            {
                w.WriteBoolean("sprayingEnabled", true);
                w.WriteNumber("particleSize", preset.ParticleSize);
                w.WriteBoolean("particleSizeLinkBrush", preset.ParticleSizeLinkBrush);
                w.WriteNumber("particleDensity", preset.ParticleDensity);
                w.WriteNumber("sprayDeviation", preset.SprayDeviation);
                w.WriteBoolean("particleDirectionRandom", preset.ParticleDirectionRandom);
            }
            if (preset.WatercolorEdge)
            {
                w.WriteBoolean("watercolorEdge", true);
                w.WriteNumber("watercolorRange", preset.WatercolorRange);
                w.WriteNumber("watercolorOpacity", preset.WatercolorOpacity);
                w.WriteNumber("watercolorDarkness", preset.WatercolorDarkness);
            }
            if (preset.DualBrushEnabled)
            {
                w.WriteBoolean("dualBrushEnabled", true);
                w.WriteNumber("dualBrushMode", preset.DualBrushMode);
                w.WriteNumber("dualBrushSize", preset.DualBrushSize);
                w.WriteBoolean("dualLinkMainSize", preset.DualLinkMainSize);
                w.WriteString("dualTipId", preset.DualTipId);
                w.WriteNumber("dualHardness", preset.DualHardness);
                w.WriteNumber("dualThickness", preset.DualThickness);
                w.WriteNumber("dualAngleDegrees", preset.DualAngleDegrees);
                w.WriteNumber("dualSpacing", preset.DualSpacing);
                w.WriteNumber("dualScatterPercent", preset.DualScatterPercent);
            }
            if (preset.EraseAllLayers) w.WriteBoolean("eraseAllLayers", true);
            if (preset.AntiOverflow)
            {
                w.WriteBoolean("antiOverflow", true);
                w.WriteNumber("antiOverflowTolerance", preset.AntiOverflowTolerance);
            }
            if (preset.SharpAngles) w.WriteBoolean("sharpAngles", true);
            if (preset.PostCorrection)
            {
                w.WriteBoolean("postCorrection", true);
                w.WriteNumber("postCorrectionStrength", preset.PostCorrectionStrength);
            }
            if (preset.PressureSizeCurve is { Length: > 0 } curve)
            {
                w.WriteStartArray("pressureSizeCurve");
                foreach (float value in curve) w.WriteNumberValue(value);
                w.WriteEndArray();
            }
            if (preset.PressureOpacityCurve is { Length: > 0 } opCurve)
            {
                w.WriteStartArray("pressureOpacityCurve");
                foreach (float value in opCurve) w.WriteNumberValue(value);
                w.WriteEndArray();
            }
            SubToolVisibility vis = preset.Visibility;
            w.WriteStartObject("visibility");
            w.WriteBoolean("size", vis.Size);
            w.WriteBoolean("opacity", vis.Opacity);
            w.WriteBoolean("antialias", vis.Antialias);
            w.WriteBoolean("hardness", vis.Hardness);
            w.WriteBoolean("flow", vis.Flow);
            w.WriteBoolean("spacing", vis.Spacing);
            w.WriteBoolean("stabilizer", vis.Stabilizer);
            w.WriteBoolean("adjustBySpeed", vis.AdjustBySpeed);
            w.WriteBoolean("taper", vis.Taper);
            w.WriteBoolean("pressureSize", vis.PressureSize);
            w.WriteBoolean("minSize", vis.MinSize);
            w.WriteBoolean("pressureOpacity", vis.PressureOpacity);
            w.WriteBoolean("blendTipsDarken", vis.BlendTipsDarken);
            w.WriteBoolean("angle", vis.Angle);
            w.WriteBoolean("scatter", vis.Scatter);
            w.WriteEndObject();
            w.WriteEndObject();
        }
        return Encoding.UTF8.GetString(stream.ToArray());
    }

    private static BrushPreset? Parse(string text)
    {
        try
        {
            using JsonDocument document = JsonDocument.Parse(text);
            JsonElement root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return null;
            if (!TryReadTool(Text(root, "tool", ""), out ToolKind tool)) return null;
            string name = Text(root, "name", "");
            if (string.IsNullOrWhiteSpace(name)) return null;
            SubToolVisibility visibility = SubToolVisibility.DefaultFor(tool);
            if (root.TryGetProperty("visibility", out JsonElement vis) && vis.ValueKind == JsonValueKind.Object)
                visibility = ReadVisibility(vis, visibility);
            int? order = null;
            if (root.TryGetProperty("order", out JsonElement orderValue) &&
                orderValue.ValueKind == JsonValueKind.Number && orderValue.TryGetInt32(out int parsedOrder))
                order = parsedOrder;
            return new BrushPreset(
                Id: Text(root, "id", DefaultId(tool, name)),
                Name: name,
                Tool: tool,
                Order: order,
                Size: Number(root, "size", 24),
                Hardness: Number(root, "hardness", 1.0),
                Opacity: Number(root, "opacity", 1.0),
                Flow: Number(root, "flow", 1.0),
                Spacing: Number(root, "spacing", 0.15),
                Stabilizer: Integer(root, "stabilizer", 3),
                Taper: Integer(root, "taper", 0),
                Antialias: Integer(root, "antialias", 2),
                AdjustBySpeed: Flag(root, "adjustBySpeed", true),
                WashMode: Flag(root, "washMode", false),
                FillTolerance: Integer(root, "fillTolerance", 32),
                PressureSize: Flag(root, "pressureSize", true),
                PressureSizeMin: Number(root, "pressureSizeMin", 0.0),
                PressureOpacity: Flag(root, "pressureOpacity", false),
                PressureOpacityMin: Number(root, "pressureOpacityMin", 0.10),
                AngleDegrees: Number(root, "angleDegrees", 0.0),
                ScatterPercent: Number(root, "scatterPercent", 0.0),
                CentripetalSpline: !string.Equals(Text(root, "spline", "centripetal"), "uniform",
                    StringComparison.OrdinalIgnoreCase),
                PressureSizeCurve: Curve(root, "pressureSizeCurve"),
                Visibility: visibility,
                BlendMode: Integer(root, "blendMode", 0),
                SpeedSize: Flag(root, "speedSize", false),
                SizeJitter: Number(root, "sizeJitter", 0.0),
                PressureOpacityCurve: Curve(root, "pressureOpacityCurve"),
                SpeedOpacity: Flag(root, "speedOpacity", false),
                OpacityJitter: Number(root, "opacityJitter", 0.0),
                AngleFollowDirection: Flag(root, "angleFollowDirection", false),
                AngleJitter: Number(root, "angleJitter", 0.0),
                PressureScatter: Flag(root, "pressureScatter", false),
                ScatterJitter: Number(root, "scatterJitter", 0.0),
                TextureId: Text(root, "textureId", BuiltInBrushTextures.NoneId),
                TextureDepth: Number(root, "textureDepth", 0.5),
                TextureScale: Number(root, "textureScale", 1.0),
                TextureAngle: Number(root, "textureAngle", 0.0),
                TextureInvert: Flag(root, "textureInvert", false),
                AtLeastOnePixel: Flag(root, "atLeastOnePixel", false),
                TipId: Text(root, "tipId", BuiltInBrushTips.CircleId),
                Thickness: Number(root, "thickness", 1.0),
                ThicknessDirection: Integer(root, "thicknessDirection", 0),
                FlipHorizontal: Integer(root, "flipHorizontal", 0),
                FlipVertical: Integer(root, "flipVertical", 0),
                AdjustDensityByGap: Flag(root, "adjustDensityByGap", false),
                ColorJitterPerDab: Flag(root, "colorJitterPerDab", false),
                JitterHue: Number(root, "jitterHue", 0.0),
                JitterSaturation: Number(root, "jitterSaturation", 0.0),
                JitterLuminosity: Number(root, "jitterLuminosity", 0.0),
                JitterSubColor: Number(root, "jitterSubColor", 0.0),
                ColorJitterPerStroke: Flag(root, "colorJitterPerStroke", false),
                StrokeJitterHue: Number(root, "strokeJitterHue", 0.0),
                StrokeJitterSaturation: Number(root, "strokeJitterSaturation", 0.0),
                StrokeJitterLuminosity: Number(root, "strokeJitterLuminosity", 0.0),
                StrokeJitterSubColor: Number(root, "strokeJitterSubColor", 0.0),
                StartEndTarget: Integer(root, "startEndTarget", 0),
                StartEnabled: Flag(root, "startEnabled", false),
                StartLength: Number(root, "startLength", 40.0),
                EndEnabled: Flag(root, "endEnabled", false),
                EndLength: Number(root, "endLength", 40.0),
                StartEndBySpeed: Flag(root, "startEndBySpeed", false),
                TextureBrightness: Number(root, "textureBrightness", 0.0),
                TextureContrast: Number(root, "textureContrast", 0.0),
                TextureEmphasizeDensity: Flag(root, "textureEmphasizeDensity", false),
                TextureMode: Integer(root, "textureMode", 1),
                TextureApplyPerPlot: Flag(root, "textureApplyPerPlot", false),
                ColorMixing: Flag(root, "colorMixing", false),
                ColorMixingMode: Integer(root, "colorMixingMode", 0),
                AmountOfPaint: Number(root, "amountOfPaint", 75.0),
                DensityOfPaint: Number(root, "densityOfPaint", 50.0),
                ColorStretch: Number(root, "colorStretch", 35.0),
                PerceptualMixing: Flag(root, "perceptualMixing", true),
                SprayingEnabled: Flag(root, "sprayingEnabled", false),
                ParticleSize: Number(root, "particleSize", 8.0),
                ParticleSizeLinkBrush: Flag(root, "particleSizeLinkBrush", false),
                ParticleDensity: Integer(root, "particleDensity", 3),
                SprayDeviation: Number(root, "sprayDeviation", 50.0),
                ParticleDirectionRandom: Flag(root, "particleDirectionRandom", true),
                WatercolorEdge: Flag(root, "watercolorEdge", false),
                WatercolorRange: Number(root, "watercolorRange", 3.0),
                WatercolorOpacity: Number(root, "watercolorOpacity", 55.0),
                WatercolorDarkness: Number(root, "watercolorDarkness", 45.0),
                DualBrushEnabled: Flag(root, "dualBrushEnabled", false),
                DualBrushMode: Integer(root, "dualBrushMode", 0),
                DualBrushSize: Number(root, "dualBrushSize", 24.0),
                DualLinkMainSize: Flag(root, "dualLinkMainSize", true),
                DualTipId: Text(root, "dualTipId", BuiltInBrushTips.CircleId),
                DualHardness: Number(root, "dualHardness", 0.8),
                DualThickness: Number(root, "dualThickness", 1.0),
                DualAngleDegrees: Number(root, "dualAngleDegrees", 0.0),
                DualSpacing: Number(root, "dualSpacing", 0.25),
                DualScatterPercent: Number(root, "dualScatterPercent", 0.0),
                EraseAllLayers: Flag(root, "eraseAllLayers", false),
                AntiOverflow: Flag(root, "antiOverflow", false),
                AntiOverflowTolerance: Integer(root, "antiOverflowTolerance", 32),
                SharpAngles: Flag(root, "sharpAngles", false),
                PostCorrection: Flag(root, "postCorrection", false),
                PostCorrectionStrength: Integer(root, "postCorrectionStrength", 2));
        }
        catch (JsonException)
        {
            // A file that is not JSON is skipped like a missing one: the other presets stay.
            return null;
        }
    }

    private static SubToolVisibility ReadVisibility(JsonElement e, SubToolVisibility fallback) => fallback with
    {
        Size = Flag(e, "size", fallback.Size),
        Opacity = Flag(e, "opacity", fallback.Opacity),
        Antialias = Flag(e, "antialias", fallback.Antialias),
        Hardness = Flag(e, "hardness", fallback.Hardness),
        Flow = Flag(e, "flow", fallback.Flow),
        Spacing = Flag(e, "spacing", fallback.Spacing),
        Stabilizer = Flag(e, "stabilizer", fallback.Stabilizer),
        AdjustBySpeed = Flag(e, "adjustBySpeed", fallback.AdjustBySpeed),
        Taper = Flag(e, "taper", fallback.Taper),
        PressureSize = Flag(e, "pressureSize", fallback.PressureSize),
        MinSize = Flag(e, "minSize", fallback.MinSize),
        PressureOpacity = Flag(e, "pressureOpacity", fallback.PressureOpacity),
        BlendTipsDarken = Flag(e, "blendTipsDarken", fallback.BlendTipsDarken),
        Angle = Flag(e, "angle", fallback.Angle),
        Scatter = Flag(e, "scatter", fallback.Scatter)
    };

    private static float[]? Curve(JsonElement e, string key)
    {
        if (!e.TryGetProperty(key, out JsonElement array) ||
            array.ValueKind != JsonValueKind.Array)
            return null;
        var values = new List<float>();
        foreach (JsonElement item in array.EnumerateArray())
        {
            if (item.ValueKind == JsonValueKind.Number && item.TryGetDouble(out double value))
                values.Add((float)value);
        }
        return values.Count >= 4 ? values.ToArray() : null;
    }

    private static string Text(JsonElement e, string key, string fallback) =>
        e.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.String
            ? v.GetString() ?? fallback
            : fallback;

    private static double Number(JsonElement e, string key, double fallback) =>
        e.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.Number &&
        v.TryGetDouble(out double value)
            ? value
            : fallback;

    private static int Integer(JsonElement e, string key, int fallback) =>
        e.TryGetProperty(key, out JsonElement v) && v.ValueKind == JsonValueKind.Number &&
        v.TryGetInt32(out int value)
            ? value
            : fallback;

    private static bool Flag(JsonElement e, string key, bool fallback) =>
        e.TryGetProperty(key, out JsonElement v) &&
        (v.ValueKind == JsonValueKind.True || v.ValueKind == JsonValueKind.False)
            ? v.GetBoolean()
            : fallback;

    private static string ToolName(ToolKind tool)
    {
        foreach ((string name, ToolKind candidate) in ToolNames)
            if (candidate == tool)
                return name;
        return "pen";
    }

    private static bool TryReadTool(string text, out ToolKind tool)
    {
        foreach ((string name, ToolKind candidate) in ToolNames)
        {
            if (string.Equals(name, text, StringComparison.OrdinalIgnoreCase))
            {
                tool = candidate;
                return true;
            }
        }
        tool = ToolKind.Pen;
        return false;
    }

    // "pen.gpen": the tool and the name's letters and digits, for a file written without an id.
    private static string DefaultId(ToolKind tool, string name)
    {
        var builder = new StringBuilder(ToolName(tool)).Append('.');
        foreach (char c in name)
            if (char.IsLetterOrDigit(c))
                builder.Append(char.ToLowerInvariant(c));
        return builder.ToString();
    }

    private static string SafeFileName(string name)
    {
        char[] invalid = Path.GetInvalidFileNameChars();
        string trimmed = name.Trim();
        var builder = new StringBuilder(trimmed.Length);
        foreach (char c in trimmed)
            builder.Append(Array.IndexOf(invalid, c) >= 0 ? '-' : c);
        return builder.Length == 0 ? "preset" : builder.ToString();
    }
}
