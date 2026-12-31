# Subtool presets (`.ptl`) — Avalonia app

Subtools (G-Pen, Pencil, Soft Brush, Hard Eraser, Bucket, …) are no longer written in C#:
they are **`.ptl`** files (JSON) that the app loads at startup. One file per preset.

- Model: `src/managed/Prisma.Application/Presets/BrushPreset.cs` (+ `SubToolVisibility.cs`,
  `ports/IPresetStore.cs`).
- Store: `src/managed/Prisma.Infrastructure/Persistence/PresetStore.cs`.
- Factory: `src/managed/Prisma.Infrastructure/Presets/<tool>/<Name>.ptl`, embedded as
  assembly resources (they survive a single-file publish).
- User: `%APPDATA%\IllusionDX\Prisma\presets\<tool>\<Name>.ptl` (next to
  `recent-files.json`).
- Usage: `BrushViewModel(IPresetStore)` builds the catalogue with `Load()`; "save as default"
  calls `Save()` with the active preset.

## The file

```json
{
  "tool": "pen",
  "name": "G-Pen",
  "id": "pen.gpen",
  "order": 0,
  "size": 24.0,
  "hardness": 1.0,
  "opacity": 1.0,
  "flow": 1.0,
  "spacing": 0.1,
  "stabilizer": 4,
  "taper": 0,
  "antialias": 2,
  "adjustBySpeed": true,
  "washMode": false,
  "fillTolerance": 32,
  "pressureSize": true,
  "pressureSizeMin": 0.0,
  "pressureOpacity": false,
  "pressureOpacityMin": 0.1,
  "angleDegrees": 0.0,
  "scatterPercent": 0.0,
  "spline": "centripetal",
  "pressureSizeCurve": [0.0, 0.0, 0.25, 0.12, 0.55, 0.42, 1.0, 1.0],
  "visibility": { "size": true, "opacity": true, "antialias": true, "…": false }
}
```

| Key | Meaning |
|---|---|
| `tool` | `pen`, `pencil`, `brush`, `eraser`, `fill`, `eyedropper` or `hand` |
| `name`, `id` | what the panel shows; `id` is stable (e.g. `pen.gpen`) |
| `order` | position in the tool's list (0 first); absent = after the ordered ones, by name |
| numbers and booleans | the subtool's parameters with `SubToolItem`'s names and defaults |
| `spline` | `centripetal` (default) or `uniform` |
| `pressureSizeCurve` | normalized `x, y` pairs `[0,1]` (pressure→size curve); absent = no curve |
| `visibility` | which rows the Tool Property panel shows; absent = the tool's default (`SubToolVisibility.DefaultFor`) |

## Rules

- **No version field.** Unknown keys are ignored; absent ones take the subtool default; a partial
  `visibility` is completed over the tool default.
- **Merge by (tool, name)**: a user `.ptl` with the same tool and name overrides the factory
  one; the rest of the list stays the same. Order: `order` asc, then name.
- An unreadable file, invalid JSON or an unknown `tool` is skipped (the rest load).
- Save: `Save` writes `<root>/<tool>/<Name>.ptl` (sanitized name) to a temp file + rename and
  leaves the rest of the file as it was: what is saved is exactly what will be reloaded.
- Factory files live in `Prisma.Infrastructure`; the list of subtools the app sees is the sum of
  factory + user. There is no copy of the factory ones to the user folder.
