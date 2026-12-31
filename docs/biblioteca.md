# The resource library and brushes

Resources are stored as **files** and accessed through a **resource library**, not through the file
system directly. The library is a rebuildable index over the files, which are the source of truth.

## 1. How it works

**The resource library.** `app/resourcelibrary.*`:

- The root is `QStandardPaths::writableLocation(AppDataLocation)`, i.e.
  `%APPDATA%/IllusionDX/Prisma` (`app.cpp:165`, checked in `preset_test`).
- `<root>/resources.db` is a **rebuildable index** over the files, which are the truth. Schema
  `meta`, `resources`, `recent` and `tags(kind, name, tag)` (schema v2), with `schema_version` and
  the migration loop in place.
- `reconcile()` **scans the folders on load**. A `kind` is a relative path rather than a single
  folder level: `presets/brush`, `presets/eraser` and `profiles` are kinds, and a file at the root
  (the database, settings) is not a resource (`resourcelibrary.cpp:271-276`). Files that appear
  enter the index, rows whose file is gone leave it, and the library **never deletes a file**.
- **Read-only factory sources** sit alongside the user root. `reconcile` indexes the user first and
  the factory afterwards, so **the user's copy of a name wins** and the rest come from the factory
  **where it is**; factory resources live under `/factory`, a mirror of the root, so the kinds line
  up. `resourcePath` returns the real file from the index. Saving writes the user copy of the name,
  which shadows the factory one; `removeResource` removes the user copy, so a factory brush comes
  back (it cannot be deleted). The `mypaint-brushes` `.myb` files travel this way.
- **Tenants**: `profiles/*.icc` (ink profiles), presets under `presets/<tool>/`, brush tips under
  `tips/`, the `recent` table (recents are convenience data and can die with the database), and
  tags.

**The presets store.** `app/toolpresets.*` + `app/presetfiles.*`:

- One file per preset under `<root>/presets/<tool>/`: `presets/brush/*.pbf` (our metadata: `engine`,
  `tip`, `dynamics`, `values`) and MyPaint `*.myb` files as they are.
- It keeps its own list, active selection, rows (`values[]`/`visible[]`) and deferred saving.
  `ToolPresets` is the **meaning layer** (what a preset is, how its values are edited, which one is
  active); it lists through the library index (`presets/brush`), writes with `addResource`, deletes
  with `removeResource`, and `presetPath` comes from `resourcePath`. The library provides the index
  and file access. `App` opens the library before the presets.

## 2. The library–presets seam

The library is the **index and access to files**; `ToolPresets` is the **meaning layer**. Three
things a preset has that a generic library resource does not:

| Thing | In `ToolPresets` | In the library |
|---|---|---|
| The **list** of a panel | a folder per tool | a `kind` (folder) |
| The **values** of one of our presets | `values[]` in the `.pbf` | the file's bytes, opaque |
| The **selection / the rows** | store state | not part of the resource; it is usage |

`ToolPresets` does not touch the filesystem: it asks the library to list, read, write and delete,
and the library knows that a resource can live **in subfolders** (the `kind` as a path:
`presets/brush`).

## 3. Resource handling

**Presets as library tenants.** The library indexes by **kind path** and recursively:
`presets/brush`, `presets/eraser` and `profiles` are all kinds, and a file at the root (the
database, settings) is not a resource. `ToolPresets` lists through the index (`presets/brush`),
writes with `addResource`, deletes with `removeResource`, and `presetPath` comes from
`resourcePath`.

**Factory and user.** A resource records whether it comes from the factory or the user. Factory
sources are read-only and live next to the user root; resources from the factory are addressed under
`/factory`, a mirror of the root, so kinds line up. The user root is indexed first and the factory
afterwards: the user's copy of a name wins, and everything else comes from the factory in place. A
save writes the user copy, which shadows the factory file; a delete removes the user copy, so a
factory brush returns. The `.myb` files from `mypaint-brushes` travel this way.

**Editing, resetting and saving a brush.** Edits follow a three-layer model, the one Krita uses:
**the file** (the default, the truth, what is shared and what a reset returns to), **the live
adjustments** (what you change as you work) and **the usage state**. A preset keeps two sets of
values: the file values (`stored`, the default it resets to) and the live values (`values`, what the
panels hold). Live values are saved as an **override** in usage state, in `settings.json`
(`presets.overrides`), so a restart does not lose them and the file remains the default; the preset
file only changes on a **Save**. **Reset** sets the live values to the file values (for a factory
preset with a user copy, it discards the user copy). **Save** writes the live values to the user
copy, which shadows the factory one. The preset exposes `modified`, `revert` and `save` (`save`
writes the user copy). The panel marks a modified preset with a dot on the thumbnail and offers two
buttons: **check** (save as new default) and **undo-2** (reset to the file). The same applies to a
`.myb` when its parameters are edited.

**Pack import and export.** A brush pack compatible with MyPaint is a `.zip` with `.myb` files,
`_prev.png` previews and an `order.conf`, like the one Drawpile exports. Our `.pbf` files travel in
the same pack. `app/brushpack.*` reads a pack into its entries and writes them as a deflated zip,
using the vendored `miniz` (a single `.c` file, MIT). Import and export live in the File menu.
Import reads the pack and adds what is a brush: `.myb` files to the brush tool, `.pbf` files to the
tool their own file names, and each `_prev.png` next to its brush; a name already present is set
aside instead of overwritten, and affected tools re-read their list. Export writes the presets of
the active tool — each brush's file, its preview and an `order.conf` — as a zip. This is what makes
it possible to send a brush to someone, the reason resources are files.

**Tags and search.** The library has a `tags(kind, name, tag)` table (schema v2) and
`search(kind, text)` matches by name or tag. Tags travel with the resource and are deleted with it.
The brush panel has a filter field and tag chips, the detail panel edits the tags of the active
preset, and the selector draws the filtered list.

**Brush tips.** Brush tips are a library type under `tips/`. `App::importBrushTip` imports a PNG or
a GIMP `.gbr`/`.gih` as a resource, with a name, tags and search like any other, and `brushTips`
lists them. The File menu has *Import Brush Tip…*. The panel that selects tips and the engine that
stamps them are covered in `pinceles.md`.

## 4. Cross-cutting rules

- **Files are the truth; the database is an index.** This holds for brushes as well as profiles.
- **The interface does not touch the filesystem.** Dialogs and panels ask the library.
- **What can die with the database** (recents, favorites) is kept apart from what cannot
  (resources).
- **`kind` is a path, not a level.** The index stores the relative path, not a bare folder name, so
  `presets/brush` and `brushes` can coexist.
- **Brushes vs tips vs presets**: a preset can reference a tip. The library reports the type of a
  file without the folder alone deciding it.
