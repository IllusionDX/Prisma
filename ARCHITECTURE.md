# Prisma Architecture

Prisma is a desktop digital painting application split into two halves that meet at a single, narrow C ABI boundary:

- A **portable C++17 paint engine** (`src/paint/`) that owns sparse tiled pixel buffers, brush stamping, splines, dynamics, compositing, history, and codecs.
- A **.NET 10 / Avalonia 12 application** (`src/managed/`) that owns the UI, tools, viewport, settings, and workflows.

They communicate strictly through a **pure C ABI** (`src/native/include/prisma/prisma_engine.h`) — no C++ types and no exceptions cross the boundary.

```
+---------------------- managed (.NET 10, C#) -------------------------+
|  Prisma.App             Avalonia 12 views, controls, DI root         |
|  Prisma.Presentation    ViewModels (CommunityToolkit.Mvvm, no UI)    |
|  Prisma.Infrastructure  Adapters, settings, file persistence         |
|  Prisma.Application     Ports (interfaces), tools, viewport math     |
|  Prisma.Engine          Standalone C# API, SafeHandle, C ABI interop |
+--------------------------------+-------------------------------------+
                                 |  C ABI (prisma_engine.h)
+--------------------------------+-------------------------------------+
|  prisma_native (C++17 shared library)                                |
|    prisma_doc / prisma_layers / prisma_paint / prisma_render / io    |
+----------------------------------------------------------------------+
|  prisma_engine (C++17 static library, zero UI)                       |
+----------------------------------------------------------------------+
```

## Dependency Rules

- **`Prisma.Engine`** has **zero** managed project dependencies. P/Invoke (`Interop/NativeMethods.*.cs`), wire structs, and `DocumentHandle` stay `internal`. `DisableRuntimeMarshalling` is enabled so every native call uses source-generated blittable marshaling.
- **`Prisma.Application`** depends only on `Prisma.Engine`. Defines ports, tools, and viewport state.
- **`Prisma.Infrastructure`** depends on `Prisma.Application` and `Prisma.Engine`. Implements application ports.
- **`Prisma.Presentation`** depends on `Prisma.Application` and `Prisma.Engine`. Owns ViewModels with **zero Avalonia dependency**.
- **`Prisma.App`** is the composition root (`Microsoft.Extensions.DependencyInjection`), composing all managed layers and rendering the Avalonia 12 UI.
- **`tests/Prisma.UnitTests`** tests `Prisma.Engine`, `Prisma.Application`, and `Prisma.Presentation` headlessly against `prisma_native`.
