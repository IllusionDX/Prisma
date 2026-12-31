# Prisma

Native C++20 digital painting studio built on a sparse tiled paint engine (`prisma_engine`) and the `PrismaUI` retained GPU desktop framework.

## Features

- **Sparse Tiled Paint Engine (`prisma_engine`)**: 64x64 tile storage supporting 8-bit, 16-bit integer, 16-bit half-float, and 32-bit float pixel formats with lazy dirty-tile compositing, folders, clipping masks, alpha lock, reference layers, and budgeted undo/redo.
- **CPU and GPU Rasterization**: Scalar, SSE2, AVX2, and Vulkan Compute stroke rasterizers, plus hardware-accelerated layer compositing on D3D11 (precompiled DXBC shaders) and zero-copy Vulkan Compute sharing `PrismaUI`'s `VkDevice`.
- **Brush Engine**: Pressure, tilt, and speed dynamics with editable curves, Catmull-Rom spline interpolation, stabilizer, taper, color mixing (perceptual/RGB), dual brush, paper textures, watercolor edge, spray particles, anti-overflow, and `.abr` / `.gbr` / `.gih` / `.sut` brush parsers.
- **Creative Tools**: Brush, Krita-style Eraser toggle (`E`) plus quick-erase brush presets, Fill Bucket & Magic Fill, Gradient (Linear, Radial, Reflected, Conical with OKLab/sRGB interpolation and scrollable presets), Liquify, Rectangle/Lasso/Magic Wand selections, Eyedropper, Free Transform, and Filters.
- **Stylus and Tablet Input**: Native Windows Ink (`WM_POINTER`) and optional WinTab (`wintab32.dll`) support with coalesced high-frequency samples, pressure, tilt, and twist.
- **File Formats & Color Management**: Native `.prisma` document format, parallel direct-to-tile PSD import and PSD export, PNG, JPEG, TIFF, WebP (lossy, lossless, alpha, ICC/XMP), optional JPEG XL, XBM/XPM, and ICC color management via LittleCMS 2.
- **Dockable Desktop Workspace**: Retained-view panels (`Sub Tool`, `Tool Property`, `Brush Size`, `Navigator`, `Color`, `Layers`) with tear-off/docking splits, multi-document tabs, custom titlebar, and dark/light themes.

## Requirements

- CMake 3.21 or newer
- C++20 compiler (MSVC 2022, Clang, or GCC)
- Dependencies (`PrismaUI`, `libwebp`, `Catch2`) are fetched automatically via CPM.cmake; core image/color libraries (`zlib`, `libpng`, `libjpeg-turbo`, `libtiff`, `lcms2`, `nlohmann/json`) are built from `vendor/`.

## Repository Layout

```
CMakeLists.txt            Root CMake build configuration (CPM + vendor + engine + desktop)
cmake/                    CPM.cmake and Catch2.cmake helpers
assets/icons/             SVG UI icons copied next to the executable
src/
  paint/                  Framework-agnostic paint engine (`prisma_engine`)
    document.h/.cpp       Layer stack, folders, clipping, and tiled compositing
    painter.h/.cpp        Stroke pipeline, brush dynamics, and spline filtering
    raster/               Scalar, SSE2, AVX2, D3D11/Vulkan Compute backends and compositors
    parser/               Brush parsers (.abr, .gbr/.gih, .sut)
    *codec.h/.cpp         PNG, JPEG, TIFF, WebP, JXL, PSD, and native .prisma codecs
  desktop/                Native PrismaUI desktop application (`Prisma`)
    main.cpp              Window setup, actions, shortcuts, and application loop
    dock/                 Dockable workspace layout model and retained panel host
    panels/               Titlebar, left dock, canvas viewport, and right dock panels
    widgets/              Color wheel, scrub bar, gradient bar, pressure curve, thumbnails
    dialogs/              Document, export, filter, and brush detail modals
    tests/                Catch2 desktop integration and regression tests (`desktop_test`)
  tools/
    paint_test.cpp        Headless engine test suite (`paint_test`)
```

## Building

Configure and build with CMake (Visual Studio multi-config generator on Windows):

```sh
cmake -S . -B build-prismaui
cmake --build build-prismaui --config Release --target Prisma --parallel
```

The built executable is written to:

```
build-prismaui/Release/Prisma.exe
```

Optional runtime backend flags:

- `--vulkan`: prefer Vulkan rendering backend
- `--gl`: prefer OpenGL 3 backend
- `--software`: force CPU Software backend

## Tests

Build and run both the headless paint engine suite and the Catch2 desktop suite:

```sh
cmake --build build-prismaui --config Release --target paint_test desktop_test --parallel
./build-prismaui/Release/paint_test.exe
./build-prismaui/Release/desktop_test.exe
```

## Branching & Releases

- `develop`: Active day-to-day development branch. Feature work, fixes, and ongoing changes land here and are recorded under `## [Unreleased]` in `CHANGELOG.md`.
- `main`: Release branch only. Changes from `develop` are merged into `main` when cutting a versioned release tag (e.g. `v0.1.0`).
