# Brush engines: interface, tips and dynamics

## 1. How it is today: a single engine, embedded in `Painter`

There is no engine interface: `Painter` *is* the engine, and it is a round stamp.

| Piece | Where | What it is | Serves as the basis for |
|---|---|---|---|
| `Brush` | `src/paint/brush.h` | fixed struct: `size`, `hardness`, `opacity`, `minSize`, `minOpacity`, `spacing`, `antialias` | a single "round" engine. **No tip**, no angle, no mixing |
| `Painter` | `src/paint/painter.h/.cpp` | stroke owner: pressure, spacing, mask, commit | the skeleton that has to be split |
| `Stroke` | `src/paint/stroke.h` | Catmull-Rom spline + spacing that follows pressure | **shared**: this is not the engine, it is motion sampling |
| `PenFilter` | `src/paint/penfilter.h` | stabilizer, taper, speed adjustment (Manga Studio scale) | **shared**: it is an input filter, not an engine sensor |
| `StrokeMask` | `src/paint/strokemask.h` | stroke coverage with *max*: one pass per stroke, uniform alpha | an **opacity model** (wash). It will have to be declared per engine |
| `Document::applyStroke` | `src/paint/document.cpp` | composes the mask once and **records the tiles** for undo | the only place where writing happens and becomes undoable. **Not touched** |
| `ToolPresets` | `src/app/toolpresets.h` | flat registry of scalars; one `.pbf` per preset in `presets/{brush,eraser,fill}/` | has to be extended: today it **has no** `engineId`, tip or curves |
| `PressureCurve` | `src/paint/pressurecurve.h` | monotonic pressure→brush curve | exists and works, but today it is **global** (`Settings`, `App::pressureCurve`), not per parameter |
| `TabletEventData` | `src/input/tableteventdata.h` | carries `pressure`, `xTilt`, `yTilt`, `rotation`, `tangentialPressure` | the **sensors already arrive**; only pressure is used |

Conclusion: there is one engine and it is wired inside `Painter`. The shared part that already
exists (spline, stabilizer, mask, commit with undo) is good and **must stay shared**: that is
the expensive work already done. What is missing is the engine interface, which today does not
exist.

## 2. Where the engine interface goes

The idea (it is Krita's, without copying its plugin structure):

- **`Dab`**: neutral contract, POD, no per-dab allocations. `{ x, y, pressure, size,
  opacity/flow, angle, aspect, scatter, color, erase, ... }` **already resolved** by the
  dynamics. Engines only read the dab and decide what they deposit.
- **`BrushEngine`**: two levels, because bristles/smudge/particles need stroke state.
  - `begin(doc, ...)` / `dab(const Dab&)` / `end()`.
  - The engine **does not write tiles**: it produces coverage/colour in the mask (or in its own
    stroke surface) and `Document::applyStroke` is still the only one that composes and records
    undo.
- **`EngineRegistry`**: internal table `id` → factory. Engines **compiled in**; no DLLs for
  now. The ids are **spaced by origin** (`prisma.*`, `mypaint.*`, `krita.*`), which is what lets
  our engine and Krita's coexist without names like "Pixel (Krita)". The preset only stores
  that `id`.
- **`Stroke` and `PenFilter` stay** outside the engine: they are input, not deposition.
- **Shared dynamics**: `Sensor` (pressure, speed, stroke angle, tilt, rotation, distance, time,
  fuzzy) + `Curve` (the `PressureCurve` already is exactly this). The preset stores
  `parameter -> [(sensor, curve)]`. It is the most expensive part to retrofit and the most
  agnostic.
- **Global pressure curve**: remains an **input remap**: the canvas already applies it before
  the engine (`curvePressure`), so tablet calibration stays global and the preset's dynamics go
  on top, saying how much of each parameter uses each sensor.
- **Preset v2**: `{ schemaVersion, engineId, tip, values, dynamics }`. The v1 `.pbf` files
  (loose scalars) are still read and migrated to `engineId: "prisma.classic"` with identity
  dynamics.
- **Opacity**: the current mask is *wash* (one pass, uniform alpha). Krita distinguishes wash
  from *build-up*. The engine declares which one it uses; those that compose per dab (MyPaint,
  smudge) need a different surface contract.
- **Deposit precision**: the mask is 8-bit, so a dab that deposits less than one level rounded
  to zero and never accumulated — a light touch with a flow curve that starts at zero did not
  paint. In build-up the painter keeps the deposit in a *float* accumulator between dabs
  (`Painter::deposit_`, in mask units) and commits the whole levels it completes; the mask now
  carries the dab's **shape** and the flow is applied in the accumulator. The brush commit
  **rounds** alpha instead of truncating it (`srcOverPixel`/`erasePixel` and
  `commit_stroke.comp` in Vulkan): with truncation a one-level commit was lost against the
  destination and the stroke stalled. Measured with `TPU Skin Brush.sut` (0.3% flow per dab):
  four passes leave ~58 levels where before the layer stayed empty.

### 2.1 The default engine: `prisma.classic` ("Classic")

It is the **stamping** engine, the most classic one every program has (CSP, Photoshop, Krita).
It is not about being "the Photoshop engine", but about being **compatible**: the same concepts
(size, hardness, spacing, tip, dynamics) and **a few tables** for the differences (blend modes,
tip format and alpha, spacing units), just enough for almost all CSP and Photoshop tips to fit.
With that, a second engine from Krita is `krita.*` and collides with nothing.

## 3. Tip formats: what is supported and what is not

| Format | Origin | Support | Notes |
|---|---|---|---|
| PNG (alpha) | any | **supported** | the tip as mask is the base case |
| `.gbr` / `.gih` | GIMP | **supported** | fixed tip and *image hose* |
| `.abr` | Photoshop | **supported (v6/7/9/10)** | `paint/parser/abr/`, own parser from the `8BIM samp`/`desc` layout (in the style of the `brushkit` crate); from `desc` the **whole preset** is extracted (tips + dynamics + dual), as data only. The v1/2 stream is left out. Note: the Krita/GIMP parsers are **GPL**; they are not copied |
| `.sut` | CLIP STUDIO | **not supported** | proprietary, encrypted format with **no public specification** |
| `.myb` | MyPaint | **comes with libmypaint** | they are the MyPaint engine's settings, not a tip |

Important: from ABR the **tip** (the map) is imported, not Photoshop's brush dynamics, which do
not map 1:1 to ours. And a tip is not an engine: the procedural one (round, today's) and the
bitmap one are **tips of the same `prisma.classic`**.

## 4. Licenses

- **libmypaint**: permissive license (ISC) and `mypaint-brushes` under CC0 — fits well.
- **Krita**: its paintops are **GPL**. Putting them in the tree forces relicensing the whole
  program under GPL. If Prisma is not GPL, they **cannot be vendored**: the alternative is to
  reimplement the idea, not the code.
- **ABR/SUT**: using the format forces nothing; copying a GPL parser does.

## 5. Cross-cutting concerns

- **Colour and ink profile**: ink separation is done by the canvas today (`Painter::begin`
  receives `inks`). The engine contract has to carry it, not have every engine reinvent it.
- **Undo and tiles**: the engine never records tiles; `Document::applyStroke` does. If an
  engine composes per dab, it needs its own commit point, but undo is still the document's.
- **Mixing**: today there is no *readback* of the destination in the contract. Smudge and
  MyPaint need it. It is a design decision, not a detail.
- **Conformance**: a suite that runs against **every** registered engine (monotonic pressure
  changes size, opacity 0 does not paint, respects clipping, leaves one undo step, does not
  allocate per dab).
- **Performance**: the `Dab` is POD and the per-dab path does not allocate memory.
