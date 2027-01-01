# Prisma Architecture

Prisma is a desktop digital painting application built on a portable C++17 paint engine and a native C++ desktop UI (`PrismaUI`), with an optional C ABI shared library for external front ends:

- **`prisma_engine` (`src/paint/`)**: portable C++17 static library with zero UI dependencies. Owns sparse tiled pixel buffers, brush stamping, splines, dynamics, compositing, undo/redo history, and codecs.
- **`Prisma` (`src/desktop/`)**: native desktop application built with `PrismaUI` (dockable workspace, tools, viewport, presets, and tablet input).
- **`prisma_net` (`src/net/`)**: transport-agnostic multiplayer session protocol and host-authoritative session manager.
- **`prisma_native` (`src/native/`)**: pure C ABI shared library (`src/native/include/prisma/prisma_engine.h`) exposing the paint engine with no C++ types or exceptions crossing the boundary.

```
+---------------------- Prisma (src/desktop/, C++17) ------------------+
|  PrismaUI workspace, dialogs, viewport, brush library, tablet input  |
+-------------------+-----------------------------+--------------------+
                    |                             |
          +---------+---------+         +---------+---------+
          | prisma_net        |         | prisma_native     |
          | (src/net/)        |         | (src/native/)     |
          +---------+---------+         | C ABI boundary    |
                    |                   +---------+---------+
                    +---------------+-------------+
                                    |
+-----------------------------------+----------------------------------+
|  prisma_engine (src/paint/, C++17 static library, zero UI)           |
|    tiles / brushes / dynamics / compositing / history / codecs       |
+----------------------------------------------------------------------+
```

## Dependency Rules

- **`prisma_engine`** has zero UI dependencies and does not depend on `prisma_net`, `prisma_native`, or `src/desktop/`.
- **`prisma_native`** exposes only C ABI types in `src/native/include/prisma/prisma_engine.h` and delegates all document, layer, stroke, render, and codec operations to `prisma_engine`.
- **`src/desktop/`** owns presentation, persistence, and input handling directly against `prisma_engine` and `prisma_net`.
- **Tests (`src/tools/`, `src/desktop/tests/`)**: `paint_test`, `sut_test`, `clip_test`, `image_test`, and `desktop_test` verify the engine, parsers, and desktop integration.
