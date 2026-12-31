# Dock drag: the live widget and live reflow

## 0. Current state

When a panel is dragged, the whole panel follows the cursor with its **live texture** and its slot is left as a **hole**; the 120x24 label and the word "(float)" are gone, and the destination rectangle slides between zones instead of jumping.

## 1. Map: who does what

| File | Role |
|---|---|
| `src/ui/components/Panel.qml` | The frame: header, tabs, buttons, and the `MouseArea` that **today drives the drag** (`grabber`, lines ~80-120). |
| `src/ui/dock/DockNode.qml` | Draws the tree: a `split` is a `SplitView` with `DockChild`s; a `group` is a `Panel`. It registers the frame and adopts the content when completed. |
| `src/ui/dock/DockChild.qml` | A child of the split. It rebinds `node` **without destroying itself** when the tree is rewritten; it maps `size`/`fill`/`min` to `SplitView.preferred*`. |
| `src/ui/dock/DockArea.qml` | The host: the panel registry, the **content reserve**, the drag state machine (`dragStarted`/`dragMoved`/`dragEnded`, zones, `dropRect`) and the drawing of the drag. |
| `src/ui/dock/DockLayout.qml` | The model: the panel registry and the tree (`split`/`group`), with all the operations (`dockPanel`, `dockAtEdge`, `floatPanel`, `hidePanel`, `redock`, `reset`). |

### The content reserve, which is the key to everything

`DockArea.qml` explains it in its header (and it is worth keeping at hand):

> Contents live here and not inside the frames because **reordering rebuilds the frames**: if a frame built the canvas, it would be destroyed and rebuilt on every move, taking the document and the view state with it. So each content is created once, and a frame adopts it while it is on screen. There is never anything inside a frame about to be destroyed, because the tree only changes through `change()`, which takes them all out first.

`change(action)` = `releaseAll()` + `action()` + `readopt()`. **The content survives; the frame does not.**

### A nuance worth knowing

`DockChild` rebinds `node` to `DockNode` without recreating the child (comment in `DockChild.qml`). That is why a change that **only touches the content of a group** (renaming a panel, switching tabs) **does not destroy the frame** of that group; one that **changes the structure** (inserting a split, reordering) does, because the `Repeater`s of the splits are rebuilt. This determines what can be done without touching anything and what cannot.

## 2. The drag, step by step, today

1. `Panel.qml` → `grabber` (`MouseArea`): saves the press point; at 5 px it emits `dragStarted(x, y)`; then `dragMoved(x, y)`; on release, `dragEnded()`.
2. `DockArea.dragStarted(frame, id, x, y)`: saves `dragFrame`, `dragW/dragH`, the grabbed point (`grabX/grabY`) and the initial position of the ghost.
3. `DockArea.dragMoved(frame, x, y)`: converts the point to area coordinates and decides the destination (`frameAt` → `zoneFor`), leaving `dropAnchor`, `dropRelation`, `dropLimit` and `dropRect`.
4. `DockArea.dragEnded()`: based on the above, calls `DockLayout.dockPanel(...)`, `DockLayout.dockAtEdge(...)` or `DockLayout.floatPanel(...)`, **all inside a `change()`**.

The zones (`zoneFor`) are already well resolved: a 16 px band at the area edges, the centre "docks as a tab" if the panel is `dockable`, and the open middle of the canvas **is not a destination**, which is how a panel is pulled out to float.

## 3. The wall

The drag is driven by the `MouseArea` of the frame you are moving. Live reflow requires a tree change **while the drag is in progress**; that change rebuilds the frames, the frame carrying the mouse is destroyed, and the movement and release events go with it: **the drag hangs**. This is not an oversight: `change()` builds the frames on purpose so that the content survives, and the drag relied on the frame living too.

The underlying question is therefore not "how do I move the hole" but **who carries the pointer during the drag**. Today: the frame.

## 6. What does not change

- The tree format (`split`/`group`), `change()`, the content reserve, `normalise` (the one that distributes space to whoever has the canvas), the floating panels inside the window, the View menu and the minimum widths (`minSpan`).
