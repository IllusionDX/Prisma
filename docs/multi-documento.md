# Multiple documents at once: tabs that dock and undock

## 1. How it is today: the canvas *is* the document, and also the settings

`PaintCanvas` is at once the item that draws, the document and the owner of the application configuration. Its header (`src/canvas/paintcanvas.h:445-507`) says so plainly:

| Member | What it is | Per document? |
|---|---|---|
| `m_doc` (`Document`), `m_painter` | pixels, layers, history, DPI, profile | **Yes**, and it is already well isolated |
| `m_layers` (`LayerListModel`) | the layer model for the panel | **Yes** |
| `m_currentPath` | the file it came from | **Yes** — and it is the *only* thing that identifies it |
| `m_zoom`, `m_pan` | the view framing | **Yes** |
| `m_inkSpace`, `m_brushInks`, `m_color`, `m_tool` | editing state | Yes |
| `m_textures`, `m_nodes`, `m_renderWindow`, `m_dirtyTiles` | scene graph resources | **Yes**, tied to the window |
| `m_presets` (`ToolPresets`) | the tool presets | **No: application** |
| `m_settings` (`Settings`) | authorship, pressure curve, undo, interface, colour management, export options | **No: application** |
| `m_library` (`ResourceLibrary`) | `resources.db`, recent files, ink profiles | **No: application** |
| `m_rows`/`m_quickRows`/`m_detailRows`, `m_presetSave` | the tool rows and their saving | Application, today per canvas |
| `m_storesLoaded`, `loadStores()` | load the three stores | Application, today **once per canvas** |

The header at `paintcanvas.h:479-481` says it: *"one settings.json, one writer"*. With two canvases there would be **two loads and two writers of the same JSON**, which is exactly what the project decided not to have (`releaseAll`/`readopt`, and the settings store from Stage 9).

### 1.1 How the canvas reaches the screen

- `src/ui/panels/CanvasPanel.qml` is a `PaintCanvas` (the item), and in its `Component.onCompleted` it does `Editor.canvas = canvas` (`:20`), and clears it when destroyed (`:21`).
- `Editor.qml:19` has a single `property var canvas: null`; `layers`, `canUndo`, `canRedo` hang from it (`:24-26`) and the zoom/undo proxies (`:58-66`). **All panels read `Editor.canvas`**, which is the good news: if the "active canvas" changes owner when switching tabs, the panels follow on their own.
- `DockArea.qml:23-33` (`buildContents`) **hardcodes seven contents**, one per panel id: `canvas: canvasContent.createObject(holding)`. The dock creates each content **once** and the frames adopt them; that is why moving a panel does not take the document down with it (comment in `DockArea.qml:4-12`).
- The canvas panel is in the dock registry (`DockLayout.qml:34-35`):
  `canvas: { title: "Canvas", closable: false, dockable: false, bg, border }`.

### 1.2 The dock, which already knows about tabs and floating

The dock is the piece that plays most in our favour: it **already** makes tabbed groups (`Panel.qml:134-174`), **already** floats panels inside the window (`DockLayout.windows` + the `Repeater` in `DockArea.qml`), and **already** drags panels between zones and out to float. What it **does not** know is that panels can be born and die while it runs:

- `DockLayout.qml:27` — `readonly property var panels`: a **constant** registry, seven entries.
- `DockLayout.qml:43` — `panelIds` is fixed (and has no `navigator` or `tooldetail`).
- `DockLayout.qml:79-88` — `holdsCanvas()` **hardcodes the string `"canvas"`** to decide who keeps the leftover space (`normalise`, `:90-128`).
- `DockLayout.qml:460-474` — `anchorFor`/`relationFor` hardcode `"colour"` and `"layers"`.
- The tab **has no X of its own**: `Panel.qml:168-171` only selects; the only close (`:199-206`) is the whole frame's.
- A group is identified by *any* of its panels (`DockLayout.qml:20-21`), and `current` is an index, not an identity.

### 1.3 What today still follows the single document

| Place | What it does | Why it assumes one |
|---|---|---|
| `Main.qml:14` | `title: qsTr("Prisma")` | There is no document name **or modified flag** anywhere |
| `Main.qml:39` | Open → `Editor.canvas.openImage(...)` | It **replaces** the document |
| `Main.qml:71-75` | Save/Export | They act "on the canvas" |
| `Main.qml:136,142` | Recent | Read from the canvas, when the list is the application's |
| `Main.qml:153-166` | Save / Save As, `enabled: Editor.canvas !== null` | A single document |
| `Main.qml:272-307` | Status bar (size, dpi, format, zoom) | From the single canvas |
| `LayersPanel.qml:16` | `layers: Editor.layers` | From the single canvas (but it follows the active one if `Editor.canvas` changes) |
| `NavigatorPanel.qml:22,121` | Thumbnail via `image://canvaspreview` | The provider stores **one** `QPointer<PaintCanvas>`: the last one registered wins |
| `NewImageDialog.qml:34-37,146-147` | Formats and `newDocument(...)` | It creates the document *in the active canvas* |
| `ConfigureDialog.qml`, `ExportOptionsDialog.qml` | Settings and options | They ask the canvas for them, even though they belong to the application |

### 1.4 What does not exist

- **Document name**: only `m_currentPath`. There is no "Untitled 1".
- **Modified flag**: none. Neither in `Document` nor in `PaintCanvas`.
- **Document list**: `Editor.canvas` is a single slot.
- **Closing a document**: the only door is closing the panel, and the canvas panel cannot be closed.
- **Asking about unsaved changes**: there is no three-answer dialog.
