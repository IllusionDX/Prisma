#include "paint/clip/clipraster.h"

#include "paint/clip/clipcontainer.h"
#include "paint/clip/clipdatabase.h"

#include <algorithm>
#include <cstring>

#if PRISMA_HAVE_ZLIB
#include <zlib.h>
#endif

namespace prisma {
namespace {

// Every integer in the attribute sections is big-endian; the compressed length of a tile
// block is the one little-endian field of the format.
uint32_t readBigEndian32(const std::vector<uint8_t>& bytes, int64_t at) {
    const uint8_t* data = bytes.data() + at;
    return (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16) | (uint32_t(data[2]) << 8)
           | uint32_t(data[3]);
}

uint32_t readLittleEndian32(const std::vector<uint8_t>& bytes, int64_t at) {
    const uint8_t* data = bytes.data() + at;
    return uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16)
           | (uint32_t(data[3]) << 24);
}

// A label is a big-endian character count then UTF-16BE text. The section names the reader
// meets are ASCII, so a unit that does not fit in a byte is shown as '?' in error text.
std::string readLabel(const std::vector<uint8_t>& bytes, int64_t& at, std::string& error) {
    if (at + 4 > int64_t(bytes.size())) {
        error = "the label runs past the end of the blob";
        return std::string();
    }
    const int64_t characters = int64_t(readBigEndian32(bytes, at));
    at += 4;
    if (characters < 0 || at + characters * 2 > int64_t(bytes.size())) {
        error = "a label of " + std::to_string(characters) + " characters runs past the end";
        return std::string();
    }
    std::string text;
    text.reserve(size_t(characters));
    for (int64_t i = 0; i < characters; ++i) {
        const uint32_t unit = (uint32_t(bytes[size_t(at + i * 2)]) << 8)
                              | uint32_t(bytes[size_t(at + i * 2 + 1)]);
        text.push_back(unit < 0x80 ? char(unit) : '?');
    }
    at += characters * 2;
    return text;
}

bool labelEquals(const std::vector<uint8_t>& bytes, int64_t at, int64_t characters,
                 const char* text) {
    if (characters != int64_t(std::strlen(text)) || at < 0
        || at + characters * 2 > int64_t(bytes.size()))
        return false;
    for (int64_t i = 0; i < characters; ++i) {
        const uint32_t unit = (uint32_t(bytes[size_t(at + i * 2)]) << 8)
                              | uint32_t(bytes[size_t(at + i * 2 + 1)]);
        if (unit != uint8_t(text[i])) return false;
    }
    return true;
}

// One tile record of an offscreen's block container.
struct TileBlock {
    int index = 0;
    int channels = 0;
    int width = 0;
    int height = 0;
    bool hasContent = false;
    int64_t payloadOffset = 0;   // in the body
    int64_t compressedSize = 0;
};

// One record: the tile's index and size and, when it was painted, the zlib stream of its
// channels. The first record's size word and begin label sit in the cell header, so for it
// `recordAt` points at the index word and `labelled` is false.
bool readTileBlock(const std::vector<uint8_t>& body, int64_t recordAt, bool labelled,
                   TileBlock& block, int64_t& next, std::string& error) {
    int64_t at = recordAt;
    if (recordAt < 0 || recordAt + (labelled ? 50 : 4) > int64_t(body.size())) {
        error = "the tile record at " + std::to_string(recordAt) + " runs past the body";
        return false;
    }
    if (labelled) {
        const uint32_t recordSize = readBigEndian32(body, at);
        if (readBigEndian32(body, at + 4) != 19
            || !labelEquals(body, at + 8, 19, "BlockDataBeginChunk")) {
            error = "the tile record at " + std::to_string(at) + " carries no begin label";
            return false;
        }
        if (recordSize == 0) {
            error = "the tile record at " + std::to_string(recordAt) + " declares no size";
            return false;
        }
        block.index = int(readBigEndian32(body, at + 46));
        at += 50;
    } else {
        block.index = int(readBigEndian32(body, at));
        at += 4;
        if (block.index != 0) {
            error = "the first tile record declares index " + std::to_string(block.index);
            return false;
        }
    }
    if (at + 16 > int64_t(body.size())) {
        error = "tile record " + std::to_string(block.index) + " runs past the body";
        return false;
    }
    block.channels = int(readBigEndian32(body, at) >> 16);
    block.width = int(readBigEndian32(body, at + 4));
    block.height = int(readBigEndian32(body, at + 8));
    block.hasContent = readBigEndian32(body, at + 12) != 0;
    block.payloadOffset = 0;
    block.compressedSize = 0;
    at += 16;
    if (block.hasContent) {
        if (at + 8 > int64_t(body.size())) {
            error = "tile record " + std::to_string(block.index) + " runs past the body";
            return false;
        }
        const uint32_t section = readBigEndian32(body, at);
        const uint32_t compressed = readLittleEndian32(body, at + 4);
        if (compressed + 4 != section) {
            error = "tile " + std::to_string(block.index) + ": its section is "
                    + std::to_string(section) + " bytes against the compressed length "
                    + std::to_string(compressed) + " plus 4";
            return false;
        }
        block.payloadOffset = at + 8;
        block.compressedSize = int64_t(compressed);
        at += 8 + int64_t(compressed);
        if (at > int64_t(body.size())) {
            error = "tile " + std::to_string(block.index) + " runs past the body";
            return false;
        }
    }
    if (at + 38 > int64_t(body.size()) || readBigEndian32(body, at) != 17) {
        error = "tile " + std::to_string(block.index) + " has no end label at " + std::to_string(at);
        return false;
    }
    next = at + 38;
    return true;
}

// The tile records of a block body, in order. The first record may come without its own size
// word (the cell header holds it); the arrays after the records end the walk.
bool readTileBlocks(const std::vector<uint8_t>& body, std::vector<TileBlock>& blocks,
                    std::string& error, int64_t declaredFirstRecordSize) {
    blocks.clear();
    if (body.size() < 24) {
        error = "the block body is " + std::to_string(body.size()) + " bytes";
        return false;
    }
    int64_t at = 0;
    if (readBigEndian32(body, 4) != 19) {
        TileBlock block;
        int64_t next = 0;
        if (!readTileBlock(body, 0, false, block, next, error)) return false;
        // The cell header's count includes the size word and the begin label it holds.
        if (declaredFirstRecordSize >= 0 && declaredFirstRecordSize != 46 + next) {
            error = "the cell declares its first record as "
                    + std::to_string(declaredFirstRecordSize) + " bytes and the record is "
                    + std::to_string(46 + next);
            return false;
        }
        blocks.push_back(block);
        at = next;
    }
    while (at + 8 <= int64_t(body.size())) {
        const uint32_t word = readBigEndian32(body, at);
        if (word == 11 || word == 13) break;   // the BlockStatus and BlockCheckSum arrays
        TileBlock block;
        int64_t next = 0;
        if (!readTileBlock(body, at, true, block, next, error)) return false;
        blocks.push_back(block);
        at = next;
    }
    return true;
}

// One zlib stream out of a tile's payload. The record's compressed length is the whole
// stream and a painted tile inflates to exactly `channels * width * height` bytes.
bool inflateTile(const std::vector<uint8_t>& body, const TileBlock& block, int64_t expected,
                 std::vector<uint8_t>& out, std::string& error) {
    out.resize(size_t(expected));
#if PRISMA_HAVE_ZLIB
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) {
        error = "cannot start an inflate stream";
        return false;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<uint8_t*>(body.data() + block.payloadOffset));
    stream.avail_in = uInt(block.compressedSize);
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = uInt(expected);
    const int status = inflate(&stream, Z_FINISH);
    const int64_t produced = expected - int64_t(stream.avail_out);
    inflateEnd(&stream);
    if (status != Z_STREAM_END || produced != expected) {
        error = "tile " + std::to_string(block.index) + " inflates to " + std::to_string(produced)
                + " bytes, expected " + std::to_string(expected);
        return false;
    }
    return true;
#else
    (void)body;
    (void)block;
    error = "this build has no zlib to inflate the tiles with";
    return false;
#endif
}

} // namespace

bool ClipOffscreenFormat::parse(const std::vector<uint8_t>& attribute, std::string& error) {
    *this = ClipOffscreenFormat();
    if (attribute.size() < 16) {
        error = "the attribute blob is " + std::to_string(attribute.size()) + " bytes";
        return false;
    }
    const int64_t header = int64_t(readBigEndian32(attribute, 0));
    const int64_t parameterSize = int64_t(readBigEndian32(attribute, 4));
    const int64_t initSize = int64_t(readBigEndian32(attribute, 8));
    const int64_t blockSize = int64_t(readBigEndian32(attribute, 12));
    if (header != 16) {
        error = "the attribute header is " + std::to_string(header) + " bytes, expected 16";
        return false;
    }
    if (header + parameterSize + initSize + blockSize != int64_t(attribute.size())) {
        error = "the attribute sections add up to "
                + std::to_string(header + parameterSize + initSize + blockSize)
                + " bytes and the blob has " + std::to_string(attribute.size());
        return false;
    }

    // Parameter: the bitmap size, the grid of tiles, then sixteen packing words.
    int64_t at = 16;
    const std::string parameter = readLabel(attribute, at, error);
    if (!error.empty()) return false;
    if (parameter != "Parameter") {
        error = "expected the Parameter section, found " + parameter;
        return false;
    }
    if (at + 80 > 16 + parameterSize) {
        error = "the Parameter section is shorter than its fields";
        return false;
    }
    width = int(readBigEndian32(attribute, at));
    height = int(readBigEndian32(attribute, at + 4));
    gridWidth = int(readBigEndian32(attribute, at + 8));
    gridHeight = int(readBigEndian32(attribute, at + 12));
    uint32_t packing[16] = {};
    for (int i = 0; i < 16; ++i) packing[i] = readBigEndian32(attribute, at + 16 + int64_t(i) * 4);
    const int alphaChannels = int(packing[1]);
    const int bufferChannels = int(packing[2]);
    channels = int(packing[3]);
    const int bufferBits = int(packing[6] >> 5);
    const int alphaBits = int(packing[8] >> 5);
    tileWidth = int(packing[10]);
    tileHeight = int(packing[11]);
    const bool monochrome = packing[14] != 0;
    if (alphaChannels == 1 && bufferChannels == 4 && alphaBits == 8 && bufferBits == 32
        && !monochrome)
        layout = "rgba8";
    else if ((alphaChannels == 1 && bufferChannels == 0)
             || (alphaChannels == 0 && bufferChannels == 1))
        layout = monochrome ? std::string() : std::string("gray8");
    else if (alphaChannels == 1 && bufferChannels == 1)
        layout = "gray8+alpha";

    // InitColor: a twenty-byte record; a non-zero default fill fills every channel, alpha
    // included, and zero leaves an untouched tile transparent.
    at = 16 + parameterSize;
    const std::string init = readLabel(attribute, at, error);
    if (!error.empty()) return false;
    if (init != "InitColor") {
        error = "expected the InitColor section, found " + init;
        return false;
    }
    if (at + 20 > 16 + parameterSize + initSize) {
        error = "the InitColor section is shorter than its record";
        return false;
    }
    const uint32_t initRecord = readBigEndian32(attribute, at);
    if (initRecord != 20) {
        error = "the InitColor record is " + std::to_string(initRecord) + " bytes, expected 20";
        return false;
    }
    defaultFill = readBigEndian32(attribute, at + 4) != 0;

    // BlockSize: one size per tile of the grid.
    at = 16 + parameterSize + initSize;
    const std::string blockSection = readLabel(attribute, at, error);
    if (!error.empty()) return false;
    if (blockSection != "BlockSize") {
        error = "expected the BlockSize section, found " + blockSection;
        return false;
    }
    if (at + 12 > int64_t(attribute.size())) {
        error = "the BlockSize section is shorter than its record";
        return false;
    }
    const uint32_t blockRecord = readBigEndian32(attribute, at);
    if (blockRecord != 12) {
        error = "the BlockSize record is " + std::to_string(blockRecord) + " bytes, expected 12";
        return false;
    }
    const int64_t blockCount = int64_t(readBigEndian32(attribute, at + 4));
    if (blockCount != int64_t(gridWidth) * int64_t(gridHeight)) {
        error = "BlockSize holds " + std::to_string(blockCount) + " entries for a "
                + std::to_string(gridWidth) + "x" + std::to_string(gridHeight) + " grid";
        return false;
    }
    if (width <= 0 || height <= 0 || gridWidth <= 0 || gridHeight <= 0 || tileWidth <= 0
        || tileHeight <= 0) {
        error = "the offscreen is " + std::to_string(width) + "x" + std::to_string(height)
                + " in " + std::to_string(tileWidth) + "x" + std::to_string(tileHeight) + " tiles";
        return false;
    }
    return true;
}

bool readOffscreenImage(const ClipContainer& container, const ClipDatabase& database,
                        int64_t offscreenId, ClipImage& out, std::string& error) {
    out = ClipImage();
    if (database.integer("select count(*) from Offscreen where MainId = ?1", {offscreenId}) == 0) {
        error = "no offscreen " + std::to_string(offscreenId);
        return false;
    }
    const std::vector<uint8_t> attribute =
        database.blob("select Attribute from Offscreen where MainId = ?1", {offscreenId});
    ClipOffscreenFormat format;
    if (!format.parse(attribute, error)) return false;
    if (format.layout.empty()) {
        error = "offscreen " + std::to_string(offscreenId)
                + " packs its channels in a way this reader does not honour";
        return false;
    }
    // A default fill of white fills every channel, alpha included; zero fills nothing.
    const uint8_t fill = format.defaultFill ? 255 : 0;
    out.width = format.width;
    out.height = format.height;
    out.rgba.assign(size_t(format.width) * size_t(format.height) * 4, fill);

    const std::vector<uint8_t> identifier =
        database.blob("select BlockData from Offscreen where MainId = ?1", {offscreenId});
    if (identifier.empty()) return true;   // nothing was painted: the fill is the whole image
    std::vector<uint8_t> body;
    if (!container.cellBody(identifier, body, error)) return false;
    if (body.empty()) return true;         // a sparse image: the fill is all there is

    std::vector<TileBlock> blocks;
    if (!readTileBlocks(body, blocks, error, container.cellFirstRecordSize(identifier)))
        return false;

    const int64_t tileArea = int64_t(format.tileWidth) * int64_t(format.tileHeight);
    std::vector<uint8_t> tile;
    bool hasInk = fill != 0;
    for (const TileBlock& block : blocks) {
        if (!block.hasContent) continue;
        if (block.width != format.tileWidth || block.height != format.tileHeight) {
            error = "tile " + std::to_string(block.index) + " is " + std::to_string(block.width)
                    + "x" + std::to_string(block.height) + " against a "
                    + std::to_string(format.tileWidth) + "x" + std::to_string(format.tileHeight)
                    + " grid";
            return false;
        }
        if (block.channels != format.channels) {
            error = "tile " + std::to_string(block.index) + " carries "
                    + std::to_string(block.channels) + " channels against "
                    + std::to_string(format.channels);
            return false;
        }
        if (!inflateTile(body, block, tileArea * format.channels, tile, error)) return false;

        const int originX = (block.index % format.gridWidth) * format.tileWidth;
        const int originY = (block.index / format.gridWidth) * format.tileHeight;
        if (originX >= format.width || originY >= format.height) continue;
        const int copyWidth = std::min(format.tileWidth, format.width - originX);
        const int copyHeight = std::min(format.tileHeight, format.height - originY);

        const uint8_t* source = tile.data();
        for (int y = 0; y < copyHeight; ++y) {
            uint8_t* target = out.rgba.data()
                              + (size_t(originY + y) * size_t(format.width) + size_t(originX)) * 4;
            for (int x = 0; x < copyWidth; ++x) {
                const int64_t pixel = int64_t(y) * format.tileWidth + x;
                uint8_t alpha = 0;
                if (format.layout == "rgba8") {
                    const int64_t buffer = tileArea + pixel * 4;
                    target[x * 4 + 0] = source[buffer + 2];   // the buffer stores blue first
                    target[x * 4 + 1] = source[buffer + 1];
                    target[x * 4 + 2] = source[buffer + 0];
                    alpha = source[pixel];
                } else if (format.layout == "gray8") {
                    const uint8_t value = source[pixel];
                    target[x * 4 + 0] = value;
                    target[x * 4 + 1] = value;
                    target[x * 4 + 2] = value;
                    alpha = value;
                } else {   // gray8 with a separate alpha plane
                    const uint8_t value = source[tileArea + pixel];
                    target[x * 4 + 0] = value;
                    target[x * 4 + 1] = value;
                    target[x * 4 + 2] = value;
                    alpha = source[pixel];
                }
                target[x * 4 + 3] = alpha;
                if (alpha != 0) hasInk = true;
            }
        }
    }
    // An offscreen with no ink at all is no pixels: the product reads it that way too, and a
    // layer carrying one paints nothing.
    if (!hasInk) out = ClipImage();
    return true;
}

} // namespace prisma
