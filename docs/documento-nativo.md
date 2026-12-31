# Native document (`.prisma`)

The application's own file format. One file per document: a **text manifest** (JSON) with the
canvas, its format and its layer stack, followed by the **payload** with the tiles of each layer.

- Code: `src/paint/documentfile.h` / `documentfile.cpp` (read and write over `Document`).
- ABI: `prisma_doc_save_native` / `prisma_doc_load_native` (`prisma_nativefile.cpp`).
- Managed: `PrismaEngine.SaveNative/LoadNative`; `IDocumentPersistence.SaveNative`; in
  `WorkspaceViewModel`, Save and Save As differ by suffix: `.prisma` writes the whole document, any
  image suffix exports the flattened image. Export does not write `.prisma`.

## The bytes

```
[0..7]    "PRISMA\r\n"            fixed word (the CR LF detects copies passed through text mode)
[8..11]   manifest length, uint32 little-endian
[12..]    JSON manifest (UTF-8, dump(2))
[...]     payload: profile.icc (if present) + concatenated tiles, in manifest order
```

The manifest `offset`s are relative to the start of the payload; `size` is the size of the blob as
stored (`deflate` or `raw`); `crc` is an IEEE CRC-32 of the tile's **uncompressed** bytes. A tile
measures `64·64·channels·bytes/channel` (channels = 4 RGB, 5 CMYK) and its samples are stored in the
format's byte order (little-endian). `format` is the engine's `formatId`: `rgb8`, `rgb16`, `rgb16f`,
`rgb32f`, `cmyk8`, `cmyk16`, `cmyk16f`, `cmyk32f`.

## Manifest

| Key | Content |
|---|---|
| `width`, `height`, `dpi` | the canvas and its resolution |
| `format` | format id (mode × depth) |
| `space` | `srgb`, `srgb-linear`, `adobe-rgb`, `rec2020`, `profile` (with `profile: {offset,size}` to the ICC inside the payload) or `none` (CMYK without a profile) |
| `active` | active layer index |
| `layers[]` | from bottom to top: `name`, `visible`, `opacity`, `blend` (the stable key of `blendModeName`), `clipped`, `kind` (`raster`, `gradient_fill`, …, `unknown`), `support` (`full`/`partial`/`none`), `supportNote`, `sourceType`, `extent` (only if it came from the page: `[x0,y0,x1,y1]`) and `tiles[]` with `x`, `y`, `codec`, `offset`, `size`, `crc` |

Derived or session state is not stored: the composite, the undo history, the stroke previews. They
are recomputed on open.

## Rules

- **Sparse**: an all-zero tile is not written (a clean layer contributes no payload); on open no
  tile is allocated for it. Tile keys are sorted on write: the same document produces the same
  bytes.
- **Per-tile compression**: `deflate` (zlib, default level) if it ends up smaller than raw;
  otherwise `raw`. Without zlib compiled in, `raw` is always written and reading `deflate` is an
  explicit error.
- **No version field**. Compatibility: unknown keys are ignored; an unknown `kind` is loaded as
  `LayerKind::Unknown` with `support = none` and a note (like the `.clip` reader); an unknown
  `format`, `space` or `blend` is rejected with the reason. A stored `extent` is restored exactly
  (`include` of its corners).
- **All-or-nothing read**: the manifest and each tile (bounds within the payload, size,
  decompression and CRC) are checked **before** touching the `Document`; a failing file leaves the
  open document as it was and returns the reason.
- **Atomic write**: `path.saving` is written and moved over the destination; on Windows the old file
  is removed just before renaming if `rename` does not replace it. A failure leaves the previous
  file intact.
- On open: `clearHistory`, `markSaved`, `markAllDirty`; with no GPU surface present the document is
  recomposed on the host; the ABI clears `pendingDirty`. Opening a `.prisma` gives the document its
  own file: Save rewrites it, Save As suggests `<stem>.prisma`.
