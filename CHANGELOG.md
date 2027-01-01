# Changelog

All notable changes to Prisma are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- **Brush shape, stabilizer and texture depth from `.sut`**: the reader now maps the dab's thickness and squeeze direction (`BrushThickness`, `BrushVerticalThicknes`), the interval-driven flow (`BrushAdjustFlowByInterval`), the stabilizer level (`FlickerReduction`), the per-dab texture (`TextureForPlot`) and the tip's spin flags (`BrushRotationEffector`: follow the stroke direction, and a random turn over `BrushRotationRandomScale`). The texture's depth answers to the pen through `TextureDensityEffector`, read into a new `DynParam::TextureDepth` the stamp loop applies per dab (preset curve `pressureTextureCurve`).
- **Mix plane (per-pixel wet mixing)**: a wet stroke now carries a plane with the colour the brush holds at every pixel and the coverage that holds it, materialised from the canvas the first time a dab reaches a tile; each mode's span formula runs per pixel (Blend meets the ink by the coverage weight, Running color by the picked sample through the amount of paint, Smear toward the pickup) and the dab commits the plane's colour pixel by pixel (`Document::commitLiveColour`, `applyCoverageColour`).
- **Authoritative Multiplayer Foundation (`prisma_net`: `network_protocol`, `transport`, `websocket_transport`, `tunnel_provider`, `session_manager`)**: Added a transport-agnostic binary session protocol and `SessionManager` supporting Host-Authoritative P2P (`HostP2P`) and headless `DedicatedServer` topologies over the same wire protocol, an embedded RFC 6455 WebSocket server (`ws2_32`/POSIX), a native Windows `WinHTTP` `ws://` + `wss://` client, an optional `CloudflareTunnelProvider` (`cloudflared` quick tunnel -> `CF-<slug>-<PIN>` join codes), `LAN-` and `PRISMA-` join codes, late-joiner `.prisma` snapshot sync, live remote peer cursors, and a Live Session dialog in the titlebar.
- **Clip Studio brush reader test (`sut_test`)**: a headless test that builds its own `.sut` fixture in SQLite - tables, a dynamics record and a material archive - and reads it back through the reader.
- **Perceptual mixing space** (`src/paint/mixspace.*`): perceptual mixing blends in the engine's own colour space - a transfer curve whose strength is the brush's linearity level (0..4), the display primaries' cone response white-balanced on the white point, and a perceptual transfer - instead of OKLab; Standard stays a plain blend in code values.
- **Pickup blur and time filter**: the colour a wet brush picks is the coverage-weighted average over the dab's whole footprint, box-blurred in Running color (0.3 of the dab's size, or the brush's own blur when linked to it) and mixed back to the sharp sample by the colour stretch; the pickup follows the sample through a 50 ms first-order filter. `BrushLMSLinearity`, `BrushBlur`, `BrushBlurLinkSize` and `BrushBlurEffector` now travel from the file into the brush and the preset.

### Changed
- **Wet sink, pickup and coverage ceiling**: the pickup is now the average the carried plane holds under the dab, weighted by its own coverage, followed through the same 50 ms filter; Smear's carried colour blends that average with what it held by the amount of paint (`amount <= 0` takes the average), and the coverage a wet dab builds stops at the dab's opacity (its weights use `cell / (cov * opacity + cell)`).
### Fixed
- **Blend and Running color mixing weights**: Running color mixes the picked colour into the ink by the amount of paint (the extra 0.65 softening is gone); Blend carries no paint share - the carried colour meets the ink by the coverage weight `cover / (1 + cover)`, half at a full footprint.
- **Colour-mixing mode read from the right column (`.sut`)**: the reader took the Standard/Perceptual flag as the mixing mode; the mode is `BrushWaterColor` (0 Blend, 1 Running color, 2 Smear). A Running-color or Smear brush whose flag was 0 painted as Blend. The flag now drives the perceptual mixing, and the brightness-correction level (`BrushLMSLinearity`) is read with the rest of the model.

## [0.1.0] - 2026-12-31

### Added
- **Sparse Tiled Paint Engine (`prisma_engine`)**: 64x64 sparse tile storage supporting 8-bit, 16-bit integer, 16-bit half-float, and 32-bit float formats with lazy compositing, layer folders, clipping masks, alpha lock, reference layers, and budgeted undo/redo.
- **CPU & GPU Rasterization and Compositing**: Scalar, SSE2, AVX2, and Vulkan Compute rasterizers, precompiled D3D11 DXBC layer compositing, and zero-copy Vulkan Compute compositing sharing `PrismaUI`'s `VkDevice`.
- **Brush Engine & Presets**: Pressure, tilt, and speed dynamics with editable curves, stabilizer, taper, color mixing, dual brush, paper textures, watercolor edge, spray particles, anti-overflow, `.abr`/`.gbr`/`.gih`/`.sut` parsers, and factory folders (`Pen & Inking`, `Pencil & Sketch`, `Painting & Brushes`, `Airbrush`, `Erasers`).
- **Float build-up deposit (`Painter`)**: a build-up stroke keeps what it has deposited but not reached the layer with in a float accumulator between dabs, and commits the whole levels it completes. A flow under one level of the 8-bit mask - a light touch on a brush whose flow curve starts near nothing - painted nothing at all: every dab rounded to zero and no number of dabs added up.
- **Clip Studio colour mixing (`SutBrush`)**: the `.sut` reader takes the watercolor model whole - the flag, the three modes (Blend / Running color / Smear), the amount of paint, the density of the mixture and the color stretch - plus the curves that shape the amount and the density with the pen, so an imported watercolor brush mixes instead of laying flat colour.
- **Rounded stroke alpha (`srcOverPixel`, `erasePixel`, `commit_stroke.comp`)**: a build-up stroke commits whole levels, and the composite floored the alpha it produced, so a one-level commit over an almost transparent pixel stalled instead of adding up (and an eraser lost every pass below one level). The CPU composite and Vulkan's commit shader both round now, so the two stay pixel-identical.
- **Desktop Studio (`PrismaUI`)**: Dockable retained-view workspace (`Sub Tool`, `Tool Property`, `Brush Size`, `Navigator`, `Color`, `Layers`), multi-document tabs, custom titlebar, Krita-style Eraser toggle (`E`), Fill presets in `Tool Property` with `G` cycling, Gradient panel with top shape selector and dynamic scrollable preset list, Liquify, Selections, Free Transform, Filters, and unified shortcut cycling for shared bindings.
- **File Formats & Color Management**: Native `.prisma` format, parallel direct-to-tile PSD import and PSD export, PNG, JPEG, TIFF, WebP (lossy, lossless, alpha, ICC/XMP), optional JPEG XL, XBM/XPM, and LittleCMS 2 color management.
- **Tablet & Stylus Input**: Windows Ink (`WM_POINTER`) and optional WinTab (`wintab32.dll`) support with coalesced high-frequency samples.
- **Automated Tests**: Headless `paint_test` engine suite and Catch2 `desktop_test` integration/regression suite.

### Changed
- **True Eraser Mode Toggle (`E`, `tool::eraser`)**: Pressing `E` (or clicking the Eraser button) now toggles between `Eraser` and `Brush` mode on the active brush preset.
- **Background `VulkanCompute` Raster Prewarm (`main.cpp`)**: Prewarms the `VulkanCompute` / `Auto` raster backend device and compute pipelines on a background thread 60 ms after the first frame paints, keeping startup instant while eliminating the first-stroke cold-start hitch.
- **Root-Level Imported Brushes (`BrushLibrary`, `studio_io`)**: Imported `.sut` and `.abr` brushes are now placed directly at the root level of the `Sub Tool` browser (outside any folder) instead of forcing an `Imported` folder, and existing `imported` folder entries are migrated automatically on load.

### Fixed
- **Pressure minimum applied twice (`.sut`, C ABI)**: `prisma_sut_import` reported the curve's own first point as the minimum, which the caller then applied again on top of a curve that already carried it. The curve carries the effector's minimum and maximum, so the floor handed over is zero.
- **Curve points a thousandth of the way in (`.sut` import)**: `Curve::rebuild` collapsed any two control points closer than 2% in x, which moved an imported Clip Studio curve's first point from 0.9% to 2% of the pen's travel. The gap is now just enough to keep x strictly increasing; the editor still tells its handles apart by y.
