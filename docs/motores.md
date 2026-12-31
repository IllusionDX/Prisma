# Engines and vocabulary

Design note. Fixes *what an engine is*, *what is only a format* and *how a brush is described*.

## 1. Three layers, not two

| Layer | What it is | Examples |
|---|---|---|
| **Format** | a *file*. It is only imported and exported | PS `.abr`, CSP `.sut`, `.gbr`/`.gih`, `.myb`, PNG, `.pbf` |
| **Vocabulary** | the preset's *language*: tip + dynamics (sensor→curve) + stamp shape | the one in section 4 |
| **Engine** | the *physics* that deposits paint: what the dab is like and how it blends | `prisma.classic`, `mypaint`, oil |

The preset's `engine` field names **layer 3**, never layer 1. `photoshop.classic` would be a
category error: ABR is a format, not a way of painting. **PS and CSP are not engines**: they
are the same verb with different accents (table in section 5), and they enter through their
format into the common vocabulary.

## 2. Rule: module vs engine

- **Module** — is *added* to the stamp and shares tip and pipeline. It does not change what a
  dab is, only what is done with it or around it: **stamp**, **scatter** (several dabs),
  **dual** (second tip), **texture**, **mixing**, **wet edge**. They live inside `prisma.classic`.
- **Engine** — changes *how paint is deposited*, the dab itself: the MyPaint model, an oil
  brush, a Krita paintop. There a new `engine` does exist.

Short rule: if it can be turned off without ceasing to stamp, it is a **module**; if it
changes the stamp, it is an **engine**.

## 3. Variants: two algorithms, one toggle

When a module has **genuinely distinct algorithms**, one is not chosen: the module carries a
**variant** and **both** are implemented. The preset stores which one.

| Module | Variants |
|---|---|
| **mixing** | **PS** (takes colour from the canvas, smudge/mixing) · **CSP** (色混ぜ, mixing with the tip colour) |
| scatter | uniform · gaussian |
| dual | composition modes (multiply, darken, …) |

Thus the vocabulary (layer 2) does not change between variants: only the module's behaviour
changes. An imported preset sets its default variant; the user can change it.

## 4. The common vocabulary

### 4.1 Sensors (read once per dab, 0..1)

`pressure` · `speed` · `tiltX`/`tiltY` · `rotation` · `wheel` · `distance` · `time` ·
`direction` (stroke angle) · `random` (the *jitter*, or "fuzzy") · `fade` (ramp over the
first `fStp` steps of the stroke; it is `distance` with a ceiling, not a new sensor).

Those that already exist in `paint/dynamics.h`: `pressure`, `speed`, `count`.

### 4.2 Parameters (what a dynamic shapes)

`size` · `opacity` · `flow` · `hardness` · `angle` · `roundness` · `spacing` · `scatter` ·
`count` · color (`hue`, `saturation`, `brightness`, `fgBgJitter`, `purity`) · `textureDepth` ·
`mixing` · `wetness`.

Those that already exist: `size`, `opacity`, `count`.

### 4.3 Composition

Each parameter has a **base value** (the preset's static setting) and on top a set of
**dynamics** (`sensor → curve`). The dab's effective value is

```
effective = base · Π curve_i(sensor_i) · jitter(random)
```

which is what `Dynamics::factor` already does (product), with jitter as one more factor. A
parameter without dynamics lets the engine's own response decide, so an old preset does not
change.

## 5. PS / CSP equivalences

Almost 1:1; the difference is the file, not the language.

| Concept | Photoshop | CSP |
|---|---|---|
| size | Brush Size (`Dmtr`) | Brush Size |
| opacity/flow | Opacity / Flow (`opVr`/`prVr`) | Density / Opacity |
| scatter | Scattering (`useScatter`) | Scatter |
| texture | Texture (`Txtr`) | Texture / paper |
| second tip | Dual Brush | sub-tool / twin brush |
| mixing | Mixing / Smudge | Mixing (色混ぜ) |

The ABR descriptor fields, their types and ranges, are the ones the ABR format
itself defines; the reader in `paint/parser/abr` is the reference.

## 6. How it fits with what exists today

- `engine` is already the physics (`prisma.classic`, `mypaint`) — it stays.
- The tip already travels as `tip`; `.gbr`/`.gih`/`.abr` are already read as tips
  (`paint/parser/`).
- `Preset::dynamics` is the vocabulary skeleton.

## 7. Tools: one brush, not several tools

The toolbox has **three**: **Brush**, **Fill**, **Eyedropper**. Nothing else. Everything one
might want to make a tool (eraser, airbrush) is a **brush trait**, not a tool. That is Krita's
rule and, at bottom, CSP's (its eraser sub-tools are brushes with `blend = Erase`).

### 7.1 The eraser (now)

**It is not a tool**: it is a **blend mode** of the brush (`blend = Erase`) plus a **toggle**
with the **E** hotkey. Any brush can erase. `Tool` loses `Eraser`, `PresetTool::Eraser` is gone
and **`presets/eraser/` is merged** into `presets/brush/` with `blend = Erase`. The physical
pencil's eraser end always forces `Erase`; the `E` toggle alternates between the preset's
`blend` and `Erase`.

### 7.2 `blend` is not `Paint`/`Erase`

It is the **list of layer blend modes** — `Normal`, `Darken`, `Multiply`, … — **together with
`Erase`** and others that in CSP **do not even exist as layer blending**. The preset stores a
**stable id**; the engine today paints `Normal` and `Erase` and **the rest is stored as data**
(not painted yet; it paints `Normal`).

### 7.3 The universal browser (now)

A single panel with **all** brushes, Krita style:

- **Thumbnails**: MyPaint already ships `_prev.png`; ours are **rendered** (a sample stroke)
  and **cached** as PNG.
- **View modes**: grid and list.
- **Categories = tags**: an `All ▾` dropdown with the tags (there is no need for a separate
  `category` field — in Krita the group is also a tag), plus a **tag** filter and **search**.
- **It remembers the last brush of each category**, which is the convenience that makes
  "switch to airbrush" a matter of choosing the category and landing on your own.
