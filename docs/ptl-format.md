# Prisma Brush Format (`.ptl`) & Studio Store (`prisma.db`) — Specification v1

This document defines the open, self-contained SQLite schema shared by:

- **`prisma.db`** — the local unified studio database (`%LOCALAPPDATA%\Prisma\prisma.db` on Windows, `~/.config/prisma/prisma.db` on POSIX) storing settings, folders, brushes, and deduplicated assets.
- **`.ptl`** — portable Prisma brush files containing a single brush (`format = "prisma-brush"`) or a folder/pack of brushes (`format = "prisma-brush-pack"`) along with only the binary assets they reference.

The format is intentionally transparent: any tool with SQLite and JSON support (e.g., `sqlite3`, Python `sqlite3`, Rust `rusqlite`) can inspect, validate, generate, or migrate `.ptl` files without proprietary decoders.

---

## 1. File Identification & SQLite Pragmas

| File type | `PRAGMA application_id` | Hex | ASCII | `PRAGMA user_version` |
|---|---|---|---|---|
| `.ptl` portable brush / pack | `1347572812` | `0x5052544C` | `PRTL` | `1` |
| `prisma.db` studio store | `1347569729` | `0x50524D41` | `PRMA` | `1` |

Readers **MUST** accept either `application_id` or `0` (for externally generated SQLite files that follow the table schema).

Writers **SHOULD** set `PRAGMA application_id` and `PRAGMA user_version` when creating a database.

---

## 2. SQL Schema (`schema_version = 1`)

```sql
CREATE TABLE IF NOT EXISTS meta (
  key TEXT PRIMARY KEY,
  value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS settings (
  key TEXT PRIMARY KEY,
  value_json TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS brush_folders (
  id TEXT PRIMARY KEY,
  sort_order INTEGER NOT NULL,
  name TEXT NOT NULL,
  expanded INTEGER NOT NULL,
  shortcut_key TEXT NOT NULL DEFAULT '',
  last_brush_id TEXT NOT NULL DEFAULT ''
);

CREATE TABLE IF NOT EXISTS assets (
  hash TEXT PRIMARY KEY,
  kind TEXT NOT NULL,
  width INTEGER NOT NULL,
  height INTEGER NOT NULL,
  pixel_format TEXT NOT NULL DEFAULT 'r8',
  encoding TEXT NOT NULL,
  data BLOB NOT NULL
);

CREATE TABLE IF NOT EXISTS brushes (
  id TEXT PRIMARY KEY,
  folder_id TEXT NOT NULL DEFAULT '',
  sort_order INTEGER NOT NULL,
  name TEXT NOT NULL,
  is_builtin INTEGER NOT NULL,
  engine_id TEXT NOT NULL DEFAULT 'prisma.classic',
  engine_version INTEGER NOT NULL DEFAULT 1,
  params_json TEXT NOT NULL,
  tip_hash TEXT NOT NULL DEFAULT '',
  dual_tip_hash TEXT NOT NULL DEFAULT '',
  texture_hash TEXT NOT NULL DEFAULT ''
);

CREATE TABLE IF NOT EXISTS brush_extra_tips (
  brush_id TEXT NOT NULL,
  slot INTEGER NOT NULL,
  asset_hash TEXT NOT NULL,
  PRIMARY KEY (brush_id, slot)
);
```

`.ptl` files omit `settings` content (the table may be empty or absent). Readers **MUST** treat `settings`, `brush_folders`, and `brush_extra_tips` as optional tables.

---

## 3. Metadata (`meta` Table)

| Key | Required | Description |
|---|---|---|
| `format` | Yes (recommended) | `"prisma-brush"`, `"prisma-brush-pack"`, or `"prisma-studio-store"`. |
| `schema_version` | Yes | Positive integer string, currently `"1"`. |
| `min_reader_version` | Recommended | Minimum `schema_version` a reader needs to interpret core fields faithfully (default `"1"`). If greater than the reader's supported version, the reader warns the user and applies best-effort fallbacks. |
| `created_by` | Optional | Producer application and version (e.g., `"Prisma 0.1.1"`). |
| `pack_name` | Optional | Human-readable pack title (for `.ptl` packs). |
| `author` | Optional | Author name or handle. |
| `license` | Optional | License identifier or note (e.g., `"CC0-1.0"`, `"MIT"`). |
| `active_preset_id` | Studio store only | Currently selected brush ID in `prisma.db`. |
| `next_custom_seq` | Studio store only | Monotonic sequence counter for locally created preset IDs. |

Unknown `meta` keys **MUST** be ignored safely by readers.

---

## 4. Content-Addressed Assets (`assets` Table)

Assets store immutable binary payloads deduplicated by content hash.

### 4.1 Hash Format

```
sha256:<64 lowercase hex characters>
```

The digest is computed with SHA-256 over:

```
kind (UTF-8, no terminator)
+ 0x00
+ pixel_format (UTF-8, no terminator)
+ 0x00
+ width (uint32 little-endian)
+ height (uint32 little-endian)
+ uncompressed payload bytes
```

### 4.2 Asset `kind` Values (Open Set)

Current kinds used by `prisma.classic`:

- `tip` — primary or extra brush tip alpha mask
- `dual_tip` — secondary dual-brush tip alpha mask
- `texture` — tileable paper/grain texture mask

Reserved for future engines (readers ignore unknown kinds unless referenced):

- `preview` — rendered stroke/thumbnail image
- `heightmap` — canvas/bristle height field
- `normal` — surface normal map
- `bristle` — bristle cluster profile/distribution data

### 4.3 `pixel_format` Values

| Value | Bytes per pixel | Status |
|---|---|---|
| `r8` | 1 (`uint8` coverage/level) | **Supported in v1** |
| `rg8` | 2 | Reserved |
| `rgba8` | 4 | Reserved |
| `r16f` | 2 (`float16`) | Reserved |
| `rgba16f` | 8 (`float16 × 4`) | Reserved |
| `png` | Encoded PNG stream | Reserved |

If `pixel_format` column is absent in an older file, readers default it to `"r8"`.

### 4.4 `encoding` Values

| Value | Meaning |
|---|---|
| `raw` | Uncompressed bytes in the layout described by `pixel_format`. (`raw8` is accepted as an alias for `raw` + `r8`.) |
| `zlib` | zlib (`RFC 1950`) compressed bytes of the uncompressed payload. (`zlib8` is accepted as an alias for `zlib` + `r8`.) |

If an asset hash cannot be found, fails decompression, has mismatched byte length, or uses an unsupported `pixel_format` / `encoding`, readers **MUST NOT** abort loading the brush. They fall back to the default circular tip (or no texture) and record a warning.

---

## 5. Multi-Engine Brush Records (`brushes` Table)

Each row in `brushes` identifies its rendering engine via namespaced ID (see [motores.md](motores.md)):

- `engine_id`: `"prisma.classic"` (v1 default). Future engines use namespaced IDs such as `"prisma.watercolor"`, `"prisma.oil"`, `"prisma.impasto"`, or `"mypaint.classic"`.
- `engine_version`: integer version scoped to that `engine_id` (starts at `1`).

### 5.1 Structured `params_json` Envelope (v1)

```json
{
  "schemaVersion": 1,
  "engine": {
    "id": "prisma.classic",
    "version": 1
  },
  "common": {
    "id": "custom.example",
    "name": "Soft Charcoal",
    "folderId": "pencil",
    "shortcutKey": "",
    "favorite": false,
    "isBuiltin": false,
    "isFillPreset": false,
    "fillTolerance": 32,
    "size": 24.0,
    "opacity": 0.9,
    "isEraser": false,
    "eraseAllLayers": false,
    "stabilizer": 4,
    "adjustBySpeed": true,
    "taper": 0,
    "sharpAngles": false,
    "postCorrection": false,
    "postCorrectionStrength": 2,
    "visibility": {
      "size": true,
      "opacity": true,
      "antialias": true,
      "hardness": true,
      "flow": false,
      "spacing": false,
      "stabilizer": true,
      "adjustBySpeed": true,
      "taper": false,
      "pressureSize": false,
      "minSize": false,
      "pressureOpacity": false,
      "blendTipsDarken": false,
      "angle": false,
      "scatter": false
    }
  },
  "params": {
    "hardness": 0.75,
    "flow": 0.8,
    "spacing": 0.08,
    "antialias": 2,
    "tipId": "circle",
    "textureId": "none"
  },
  "fallback": {
    "size": 24.0,
    "opacity": 0.9,
    "hardness": 0.75,
    "flow": 0.8,
    "spacing": 0.08,
    "antialias": 2,
    "tipId": "circle",
    "isEraser": false
  },
  "extensions": {}
}
```

#### Flat compatibility layout

If `params_json` does not contain `"common"` or `"params"`, readers accept keys directly at the top level of the JSON object and default `engine` to `{"id": "prisma.classic", "version": 1}` (unless column values specify otherwise).

### 5.2 Core Field Defaults (`prisma.classic`, v1)

Every key is optional on read; omitting any key yields its documented default:

#### `common`
| Key | Type | Default | Range |
|---|---|---|---|
| `id` | string | row `id` | non-empty |
| `name` | string | row `name` or `id` | — |
| `folderId` | string | `""` | folder ID |
| `shortcutKey` | string | `""` | — |
| `favorite` | bool | `false` | — |
| `isBuiltin` | bool | `false` | — |
| `isFillPreset` | bool | `false` | — |
| `fillTolerance` | int | `32` | `0..255` |
| `size` | float | `18.0` | `1.0..400.0` |
| `opacity` | float | `1.0` | `0.01..1.0` |
| `isEraser` | bool | `false` | — |
| `eraseAllLayers` | bool | `false` | — |
| `stabilizer` | int | `2` | `0..100` |
| `adjustBySpeed` | bool | `true` | — |
| `taper` | int | `0` | `0..8` |
| `sharpAngles` | bool | `false` | — |
| `postCorrection` | bool | `false` | — |
| `postCorrectionStrength` | int | `2` | `0..5` |
| `visibility` | object | brush defaults | booleans per control |

#### `params` (`prisma.classic` modules)
| Group | Keys & Defaults |
|---|---|
| **Size dynamics** | `atLeastOnePixel: false`, `pressureSize: true`, `pressureSizeMin: 0.0`, `pressureSizeCurve`, `speedSize: false`, `speedSizeMin: 0.35`, `tiltSize: false`, `sizeJitter: 0.0` |
| **Ink & mixing** | `pressureOpacity: false`, `pressureOpacityMin: 0.10`, `pressureOpacityCurve`, `speedOpacity: false`, `speedOpacityMin: 0.40`, `opacityJitter: 0.0`, `flow: 1.0`, `blendMode: 0`, `washMode: false`, `colorMixing: false`, `colorMixingMode: 0`, `amountOfPaint: 0.75`, `densityOfPaint: 0.50`, `colorStretch: 0.35`, `perceptualMixing: true`, `lmsLinearity: 0`, `blur: 0.0`, `blurLinkSize: false` |
| **Color jitter** | `colorJitterPerDab: false`, `jitterHue/Sat/Lum/Sub: 0.0`, `colorJitterPerStroke: false`, `strokeJitterHue/Sat/Lum/Sub: 0.0` |
| **Tip & angle** | `antialias: 2`, `tipId: "circle"`, `hardness: 0.85`, `thickness: 1.0`, `thicknessDirection: 0`, `angle: 0.0`, `angleFollowDirection: false`, `angleTilt: false`, `angleJitter: 0.0`, `rotationRandom: 0.0`, `blendPatternByDarken: false`, `flipHorizontal: 0`, `flipVertical: 0`, `patternOrder: 0`, `ribbon: false` |
| **Spray & scatter** | `sprayingEnabled: false`, `particleSize: 8.0`, `particleSizeLinkBrush: false`, `particleDensity: 3`, `sprayDeviation: 0.5`, `particleDirectionRandom: true`, `scatter: 0.0`, `pressureScatter: false`, `scatterJitter: 0.0` |
| **Stroke** | `spacing: 0.10`, `adjustDensityByGap: false`, `splineKind: 1` |
| **Texture** | `textureId: "none"`, `textureScale: 1.0`, `textureAngle: 0.0`, `textureDepth: 0.0`, `textureInvert: false`, `textureBrightness: 0.0`, `textureContrast: 0.0`, `textureEmphasizeDensity: false`, `textureMode: 1`, `textureApplyPerPlot: false` |
| **Dual brush** | `dualBrushEnabled: false`, `dualBrushMode: 0`, `dualTipId: "circle"`, `dualBrushSize: 24.0`, `dualLinkMainSize: true`, `dualHardness: 0.8`, `dualThickness: 1.0`, `dualAngle: 0.0`, `dualSpacing: 0.25`, `dualScatter: 0.0` |
| **Watercolor edge** | `watercolorEdge: false`, `watercolorRange: 3.0`, `watercolorOpacity: 0.55`, `watercolorDarkness: 0.45` |
| **Start / End** | `startEndTarget: 0`, `startEndType: 0`, `startEnabled: false`, `startLength: 40.0`, `startRatio: 0.0`, `endEnabled: false`, `endLength: 40.0`, `endRatio: 0.0`, `startEndBySpeed: false`, `startEndSizeMin: 0.0`, `startEndFlowMin: 0.0` |
| **Anti-overflow** | `antiOverflow: false`, `antiOverflowTolerance: 32` |
| **Optional curves** | `pressureMixColorCurve`, `pressureMixAlphaCurve`, `pressureMixBlurCurve`, `pressureTextureCurve`, `pressureStrokeOpacityCurve`, `pressureIntervalCurve`, `pressureThicknessCurve` (omitted when identity) |

Curves serialize as `[[0.0, 0.0], ..., [1.0, 1.0]]` for Hermite interpolation, or `{"interp": "qbspline", "points": [[0.0, 0.0], ...]}` for quadratic B-spline interpolation.

### 5.3 Multi-Tip Ordering (`brush_extra_tips`)

When a brush has multiple tip images, the primary tip is referenced by `brushes.tip_hash` and additional tips are stored in `brush_extra_tips` ordered by ascending `slot` (`0, 1, 2, ...`).

---

## 6. Forward & Backward Compatibility Rules

1. **Missing keys → defaults**: A minimal valid brush row only needs `id`, `name`, and `params_json: "{}"`. Missing keys fall back to the defaults in §5.2.
2. **Unknown keys → preserve verbatim**: When reading a brush, any unrecognized keys in the envelope root, `common`, `params`, or `extensions` are preserved in memory and written back unchanged on save so an older version of Prisma never strips data created by a newer version.
3. **Unknown `engine_id` → graceful fallback**: If a brush specifies an `engine_id` not implemented by the current reader (for example, `"prisma.oil"` in a v1 build):
   - Emit a warning describing the unsupported engine and that a fallback is active.
   - Populate runnable brush parameters from `common` + `fallback` (or `prisma.classic` defaults if `fallback` is absent).
   - Preserve the original `engine_id`, `engine_version`, and `params` verbatim on save so the file survives a round-trip without data loss.
4. **Missing/unsupported assets → degrade, don't fail**: Keep loading the brush with a default circular tip (or disabled texture) and record a warning.
5. **Higher `min_reader_version` → warn and continue best-effort**: Do not hard-reject unless the SQLite file itself is unreadable or lacks a `brushes` table.

---

## 7. Minimal Example (Python)

```python
import json, sqlite3

conn = sqlite3.connect("minimal.ptl")
conn.execute("PRAGMA application_id = 0x5052544C;")
conn.execute("PRAGMA user_version = 1;")
conn.executescript("""
CREATE TABLE meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE brushes (
  id TEXT PRIMARY KEY,
  folder_id TEXT NOT NULL DEFAULT '',
  sort_order INTEGER NOT NULL,
  name TEXT NOT NULL,
  is_builtin INTEGER NOT NULL,
  engine_id TEXT NOT NULL DEFAULT 'prisma.classic',
  engine_version INTEGER NOT NULL DEFAULT 1,
  params_json TEXT NOT NULL,
  tip_hash TEXT NOT NULL DEFAULT '',
  dual_tip_hash TEXT NOT NULL DEFAULT '',
  texture_hash TEXT NOT NULL DEFAULT ''
);
""")
conn.executemany("INSERT INTO meta VALUES (?, ?)", [
    ("format", "prisma-brush"),
    ("schema_version", "1"),
    ("min_reader_version", "1"),
])
payload = {
    "schemaVersion": 1,
    "engine": {"id": "prisma.classic", "version": 1},
    "common": {"id": "custom.minimal", "name": "Minimal Ink", "size": 12.0},
    "params": {"hardness": 0.9, "spacing": 0.08},
    "fallback": {"size": 12.0, "opacity": 1.0, "hardness": 0.9, "flow": 1.0, "spacing": 0.08},
}
conn.execute(
    "INSERT INTO brushes VALUES (?, '', 0, ?, 0, 'prisma.classic', 1, ?, '', '', '')",
    ("custom.minimal", "Minimal Ink", json.dumps(payload)),
)
conn.commit()
```
