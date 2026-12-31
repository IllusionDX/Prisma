"""Builds layers.clip, the fixture the .clip reader's checks open.

The file is a real CSFCHUNK container around a SQLite database, but the database is made
here rather than by Clip Studio: it carries only the Canvas, Project and Layer rows the
reader looks at, one per kind of layer, so the classification and the tree walk have a
fixed input with a known answer. Three raster layers also carry an offscreen: its attribute
describes a grid of 4x4 tiles and its tile blocks live in a CHNKExta chunk, zlib and all,
the same way a real document stores them.
"""

import sqlite3
import struct
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE / "layers.clip"

TILE = 4                 # the fixture's tiles are 4x4, so the pictures fit in a few blocks
CHANNELS = 5             # one alpha plane plus a four-byte colour buffer


def be64(value):
    return struct.pack(">Q", value)


def be32(value):
    return struct.pack(">I", value)


def label(text):
    return be32(len(text)) + text.encode("utf-16-be")


def end_label():
    return be32(17) + "BlockDataEndChunk".encode("utf-16-be")


def build_attribute(width, height, grid_w, grid_h, default_fill, block_count):
    """Offscreen.Attribute: the Parameter, InitColor and BlockSize sections in order."""
    packing = [33, 1, 4, CHANNELS, 65536, 4, 1024, 1, 256, 65536, TILE, TILE, 8, 8, 0, 0]
    parameter = (label("Parameter") + be32(width) + be32(height) + be32(grid_w) + be32(grid_h)
                 + b"".join(be32(word) for word in packing))
    # A twenty-byte record: its size, the default fill, then two words the reader ignores.
    init = label("InitColor") + be32(20) + be32(default_fill) + be32(0) + be32(0) + be32(4)
    blocks = label("BlockSize") + be32(12) + be32(block_count) + be32(4) + b"".join(
        be32(0) for _ in range(block_count))
    return be32(16) + be32(len(parameter)) + be32(len(init)) + be32(len(blocks)) + parameter + init + blocks


def tile_record(index, compressed, labelled):
    """One tile block. Its compressed length is little-endian; the section word is not."""
    if compressed is None:
        content = be32(0)
    else:
        content = (be32(1) + be32(len(compressed) + 4) + struct.pack("<I", len(compressed))
                   + compressed)
    tail = be32(index) + be32(CHANNELS << 16) + be32(TILE) + be32(TILE) + content + end_label()
    if not labelled:
        return tail
    # A labelled record counts its own size word and begin label, as the product writes it.
    return be32(46 + len(tail)) + be32(19) + "BlockDataBeginChunk".encode("utf-16-be") + tail


def offscreen_payload(width, height, tile_pixels):
    """A cell payload (after the identifier) and the attribute blob for one picture.

    tile_pixels maps a tile index to its channels (alpha plane, then the buffer with blue
    first); a tile that is not in the map is written as an empty block.
    """
    grid_w = (width + TILE - 1) // TILE
    grid_h = (height + TILE - 1) // TILE
    records = []
    for index in range(grid_w * grid_h):
        pixels = tile_pixels.get(index)
        compressed = zlib.compress(pixels) if pixels is not None else None
        records.append(tile_record(index, compressed, labelled=index != 0))
    body = b"".join(records)
    attribute = build_attribute(width, height, grid_w, grid_h, 0, grid_w * grid_h)
    cell = (be32(0) + be32(len(body)) + be32(46 + len(records[0])) + be32(19)
            + "BlockDataBeginChunk".encode("utf-16-be") + body)
    return cell, attribute


def rgba_tile(width=4, height=4, paint=None):
    """A tile's channels: the alpha plane first, then the buffer in blue, green, red order."""
    alpha = bytearray(width * height)
    buffer = bytearray(width * height * 4)
    for y in range(height):
        for x in range(width):
            index = y * width + x
            r, g, b, a = paint(x, y)
            alpha[index] = a
            buffer[index * 4] = b
            buffer[index * 4 + 1] = g
            buffer[index * 4 + 2] = r
    return bytes(alpha) + bytes(buffer)


def build_database(path):
    """Writes the Layer table and returns the external cells to wrap (identifier, cell)."""
    if path.exists():
        path.unlink()
    db = sqlite3.connect(path)
    db.executescript(
        """
        create table Canvas(MainId integer, CanvasWidth integer, CanvasHeight integer,
                            CanvasResolution real, CanvasRootFolder integer);
        create table Project(MainId integer, ProjectInternalVersion text);
        create table Layer(MainId integer, LayerName text, LayerType integer,
                           LayerVisibility integer, LayerOpacity integer, LayerComposite integer,
                           LayerClip integer, LayerMasking integer, LayerFolder integer,
                           LayerNextIndex integer, LayerFirstChildIndex integer,
                           LayerRenderMipmap integer, LayerLayerMaskMipmap integer,
                           LayerOffsetX integer, LayerOffsetY integer,
                           LayerRenderOffscrOffsetX integer, LayerRenderOffscrOffsetY integer,
                           LayerMaskOffsetX integer, LayerMaskOffsetY integer,
                           ResizableImageInfo blob, ResizableOriginalMipmap integer,
                           VectorNormalType integer, VectorNormalStrokeIndex integer,
                           VectorNormalFillIndex integer, VectorNormalBalloonIndex integer,
                           FilterLayerInfo blob, TextLayerString text);
        create table Mipmap(MainId integer, BaseMipmapInfo integer);
        create table MipmapInfo(MainId integer, Offscreen integer);
        create table Offscreen(MainId integer, Attribute blob, BlockData blob);
        """
    )
    db.execute("insert into Canvas values (1, 320, 200, 300.0, 1)")
    db.execute("insert into Project values (1, '1.1.0')")

    # FilterLayerInfo of a correction: kind word, section size, then the body.
    correction = be32(3) + be32(0)
    material = bytes(184)

    cells = []

    def offscreen(mipmap_id, width, height, tile_pixels):
        """Stores one picture under a three-step mipmap chain and returns its mipmap id."""
        ident = ("extrnlid%032x" % mipmap_id).encode("ascii")
        cell, attribute = offscreen_payload(width, height, tile_pixels)
        db.execute("insert into Mipmap values (?, ?)", (mipmap_id, mipmap_id + 1))
        db.execute("insert into MipmapInfo values (?, ?)", (mipmap_id + 1, mipmap_id + 2))
        db.execute("insert into Offscreen values (?, ?, ?)", (mipmap_id + 2, attribute, ident))
        cells.append((ident, cell))
        return mipmap_id

    def layer(mid, name, type, **kw):
        row = dict(
            MainId=mid, LayerName=name, LayerType=type, LayerVisibility=1, LayerOpacity=256,
            LayerComposite=0, LayerClip=0, LayerMasking=0, LayerFolder=0, LayerNextIndex=0,
            LayerFirstChildIndex=0, LayerRenderMipmap=0, LayerLayerMaskMipmap=0, LayerOffsetX=0,
            LayerOffsetY=0, LayerRenderOffscrOffsetX=0, LayerRenderOffscrOffsetY=0,
            LayerMaskOffsetX=0, LayerMaskOffsetY=0, ResizableImageInfo=None,
            ResizableOriginalMipmap=0,
            VectorNormalType=None, VectorNormalStrokeIndex=0, VectorNormalFillIndex=0,
            VectorNormalBalloonIndex=0, FilterLayerInfo=None, TextLayerString=None,
        )
        row.update(kw)
        columns = ", ".join(row)
        marks = ", ".join("?" for _ in row)
        db.execute(f"insert into Layer ({columns}) values ({marks})", list(row.values()))

    # Raster: a 5x3 picture in a 4x4 grid. Tile 0 is painted, the second tile is empty, so
    # the fifth column keeps the transparent default fill. The layer sits at (3, 2) and its
    # offscreen at (1, -1) inside it: the pixels land at (4, 1) in document coordinates.
    raster = offscreen(100, 5, 3, {
        0: rgba_tile(paint=lambda x, y: (20 * x, 20 * y, 40 + 8 * x, 200 if (x + y) % 2 == 0 else 100)),
    })
    # A hidden raster layer with an opaque 2x1 picture at (200, 100), so the checks can tell
    # a hidden layer paints nothing.
    hidden = offscreen(110, 2, 1, {0: rgba_tile(paint=lambda x, y: (250, 0, 0, 255) if x < 2 else (0, 0, 0, 0))})
    # Inside: a 3x2 opaque picture in the top-left corner of the canvas.
    inside = offscreen(120, 3, 2, {0: rgba_tile(paint=lambda x, y: (50 + 10 * x, 60 + 10 * y, 70, 255))})
    # An offscreen of empty tiles: no ink at all, which the reader treats as no pixels.
    blank = offscreen(130, 2, 2, {})

    # The root folder row is not a layer: the tree starts at its child chain.
    layer(1, "root", 256, LayerFolder=17, LayerFirstChildIndex=10)
    # The chain runs upward, bottom-most first.
    layer(10, "Paper", 1584, LayerNextIndex=2)
    layer(2, "Raster", 1, LayerOpacity=128, LayerComposite=14, LayerRenderMipmap=raster,
          LayerOffsetX=3, LayerOffsetY=2, LayerRenderOffscrOffsetX=1, LayerRenderOffscrOffsetY=-1,
          LayerNextIndex=33)
    layer(33, "Masked", 1, LayerMasking=1, LayerLayerMaskMipmap=777, LayerRenderMipmap=blank,
          LayerNextIndex=11)
    layer(11, "Stroke", 0, VectorNormalType=0, VectorNormalStrokeIndex=3, LayerNextIndex=12)
    layer(12, "Balloon", 0, VectorNormalType=1, VectorNormalBalloonIndex=4, LayerNextIndex=13)
    layer(13, "Fill", 0, VectorNormalType=0, VectorNormalFillIndex=5, LayerNextIndex=14)
    layer(14, "Text", 0, TextLayerString="hello", LayerNextIndex=15)
    layer(15, "Gradient", 3, LayerNextIndex=16)
    layer(16, "Tone 3", 4098, FilterLayerInfo=correction, LayerNextIndex=17)
    layer(17, "Material", 0, ResizableImageInfo=material, LayerNextIndex=31)
    layer(31, "Hidden", 1, LayerVisibility=2, LayerRenderMipmap=hidden, LayerOffsetX=200,
          LayerOffsetY=100, LayerNextIndex=32)
    layer(32, "Glow", 1, LayerComposite=10, LayerNextIndex=30)
    layer(30, "Weird", 77, LayerNextIndex=18)
    layer(18, "Folder A", 0, LayerFolder=17, LayerFirstChildIndex=20)
    layer(20, "Inside", 1, LayerRenderMipmap=inside)
    db.commit()
    db.close()
    return cells


def wrap(db_path, clip_path, cells):
    # The database chunk first, then one CHNKExta chunk per external cell: the chunk opens
    # with the identifier's length and bytes, the cell follows.
    chunks = [b"CHNKSQLi" + be64(db_path.stat().st_size) + db_path.read_bytes()]
    for ident, cell in cells:
        payload = be64(len(ident)) + ident + cell
        chunks.append(b"CHNKExta" + be64(len(payload)) + payload)
    data = b"".join(chunks)
    clip_path.write_bytes(b"CSFCHUNK" + be64(24 + len(data)) + be64(24) + data)


def main():
    db_path = OUT.with_suffix(".sqlite")
    cells = build_database(db_path)
    wrap(db_path, OUT, cells)
    db_path.unlink()
    print(f"wrote {OUT} ({OUT.stat().st_size} bytes, {len(cells)} external cells)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
