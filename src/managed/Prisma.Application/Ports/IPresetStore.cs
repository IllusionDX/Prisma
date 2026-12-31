using Prisma.Application.Presets;

namespace Prisma.Application.Ports;

// The brush sub-tools as .ptl files: the factory presets that ship with the app and the user's
// own copies in the application data folder.
public interface IPresetStore
{
    // Every preset of every tool: the factory ones with the user's copies merged in (one with
    // the same tool and name shadows the factory's), each tool's list ordered by Order then
    // name.
    IReadOnlyList<BrushPreset> Load();

    // Writes one preset as the user's own .ptl file under <root>/<tool>/<name>.ptl, replacing
    // a file of the same tool and name.
    void Save(BrushPreset preset);

    // Persists an imported custom brush tip or paper texture mask alongside user presets.
    void SaveCustomMaterial(string id, string displayName, bool isTip, int width, int height, byte[] alpha) { }

    // Deletes a user-saved preset file if present.
    void Delete(BrushPreset preset) { }
}
