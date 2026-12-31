// A Photoshop brush file (.abr), read as the tips it holds.
//
// Photoshop CS and later write a header of two version words, then a chain of
// 8BIM blocks, each a signature, a four-character type, a length and a payload
// padded to four bytes:
//
//   * `samp` holds the brushes themselves. It is a chain of entries, each a
//     length and a body; a body opens with `$`, the 36-character uuid, and a
//     null, and further in carries a bitmap header (four bounds, a bit depth and
//     a compression) and the pixels.
//   * `desc` is Photoshop's object descriptor: it names each preset and points
//     its `sampledData` at the uuid of the tip it stamps. abrdescriptor.cpp walks
//     it, for the name and for the whole dynamics panel.
//
// The two are joined by that uuid, so a tip arrives under the name the artist
// gave it, with what the preset said about it. The layout follows Bramwells'
// reverse-engineering as read by the brushkit crate, and the paths below were
// checked against two real packs.

#include "paint/parser/abr/abrfile.h"
#include "paint/parser/abr/abrdescriptor.h"

#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace prisma {

namespace {

using abr::align4;
using abr::be16;
using abr::be32;
using abr::bei32;

// A tip is a bitmap; these are the bounds the format allows.
constexpr uint32_t kMaxDimension = 16384;
// One decoded tip stays under this, so a corrupt header cannot ask for gigabytes.
constexpr size_t kMaxDecodedBytes = 512u * 1024u * 1024u;

bool isHexDigit(uint8_t c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

struct BitmapHeader {
    size_t rect = 0;   // where its four bounds start
    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t depth = 0;
    uint8_t compression = 0;
};

// Reads the header at `rect`, and only accepts it when it is one: a bit depth this
// knows, a compression it does, and bounds with an area.
bool headerAt(const uint8_t *d, size_t n, size_t rect, BitmapHeader &out) {
    if (rect + 19 > n) return false;
    const int32_t top = bei32(d + rect);
    const int32_t left = bei32(d + rect + 4);
    const int32_t bottom = bei32(d + rect + 8);
    const int32_t right = bei32(d + rect + 12);
    const uint16_t depth = be16(d + rect + 16);
    const uint8_t compression = d[rect + 18];
    if (depth != 8 && depth != 16) return false;
    if (compression > 2) return false;
    const int64_t w = int64_t(right) - left;
    const int64_t h = int64_t(bottom) - top;
    if (w <= 0 || h <= 0 || w > int64_t(kMaxDimension) || h > int64_t(kMaxDimension)) return false;
    out = {rect, uint32_t(w), uint32_t(h), uint8_t(depth), compression};
    return true;
}

// Finds the header when the version's own offset is not the one this file uses: a
// plausible depth and compression just ahead of four sane bounds.
bool findHeader(const uint8_t *d, size_t n, BitmapHeader &out) {
    const size_t limit = n < 2048 ? n : 2048;
    for (size_t i = 16; i + 3 <= limit; ++i) {
        const uint16_t depth = be16(d + i);
        const uint8_t compression = d[i + 2];
        if ((depth == 8 || depth == 16) && compression <= 1 && headerAt(d, n, i - 16, out))
            return true;
    }
    return false;
}

// Where the bitmap header sits, counted from the entry's `$`: measured for the
// versions whose layout is known, and found when it is not.
size_t documentedRectOffset(uint16_t major, uint16_t minor) {
    if (major == 6 && minor == 1) return 47;
    const bool block = major == 6 || major == 7 || major == 9 || major == 10;
    return block && minor == 2 ? 301 : 0;
}

bool locateHeader(const uint8_t *d, size_t n, uint16_t major, uint16_t minor, BitmapHeader &out) {
    const size_t documented = documentedRectOffset(major, minor);
    if (documented != 0 && headerAt(d, n, documented, out)) return true;
    return findHeader(d, n, out);
}

// Photoshop's PackBits, a row at a time: a table of per-row byte counts, then each
// row's runs. A byte n in 0..127 is n+1 literal bytes, -128 is a no-op, and any
// other n repeats the next byte 1-n times.
bool decodeRle(const uint8_t *d, size_t n, uint32_t width, uint32_t height, size_t bpp,
               size_t expected, std::vector<uint8_t> &out) {
    if (height > n / 2) return false;
    const size_t counts = size_t(height) * 2;
    const size_t rowWidth = size_t(width) * bpp;
    out.clear();
    out.reserve(expected < (size_t(1) << 24) ? expected : (size_t(1) << 24));
    size_t pos = counts;
    for (uint32_t row = 0; row < height; ++row) {
        const size_t count = be16(d + row * 2);
        if (count > n - pos) return false;
        const uint8_t *s = d + pos;
        size_t i = 0;
        size_t produced = 0;
        while (produced < rowWidth) {
            if (i >= count) return false;   // the row ran out before it was full
            const int8_t k = int8_t(s[i++]);
            if (k >= 0) {
                const size_t run = size_t(k) + 1;
                if (i + run > count || produced + run > rowWidth) return false;
                out.insert(out.end(), s + i, s + i + run);
                i += run;
                produced += run;
            } else if (k != -128) {
                const size_t run = size_t(1 - int(k));
                if (i >= count || produced + run > rowWidth) return false;
                out.insert(out.end(), run, s[i++]);
                produced += run;
            }
        }
        pos += count;
    }
    return out.size() >= expected;
}

// The bitmap one samp entry carries.
bool readEntryBitmap(const uint8_t *d, size_t n, uint16_t major, uint16_t minor, TipMask &out) {
    BitmapHeader h;
    if (!locateHeader(d, n, major, minor, h)) return false;
    const size_t bpp = h.depth / 8;
    const size_t expected = size_t(h.width) * size_t(h.height) * bpp;
    if (expected == 0 || expected > kMaxDecodedBytes) return false;
    const size_t pixelStart = h.rect + 19;
    if (pixelStart > n) return false;

    std::vector<uint8_t> raw;
    if (h.compression == 0) {
        if (n - pixelStart < expected) return false;
        raw.assign(d + pixelStart, d + pixelStart + expected);
    } else if (h.compression == 1) {
        if (!decodeRle(d + pixelStart, n - pixelStart, h.width, h.height, bpp, expected, raw))
            return false;
    } else {
        return false;   // zlib, which Photoshop writes rarely; not read here
    }

    out.width = int(h.width);
    out.height = int(h.height);
    out.alpha.resize(size_t(h.width) * size_t(h.height));
    for (size_t i = 0; i < out.alpha.size(); ++i)
        out.alpha[i] = h.depth == 8 ? raw[i] : raw[i * 2];   // a 16-bit sample, its high byte
    return true;
}

struct Frame {
    size_t start;
    size_t end;
};

// A samp block is a chain of entries, each a length and a body padded to four
// bytes. A zero length, or a body running past the block, ends the walk.
std::vector<Frame> frameEntries(const uint8_t *d, size_t n) {
    std::vector<Frame> frames;
    size_t at = 0;
    while (at + 4 <= n) {
        const uint32_t len = be32(d + at);
        const size_t start = at + 4;
        if (len == 0 || size_t(len) > n - start) break;
        frames.push_back({start, start + len});
        const size_t next = align4(start + len);
        if (next <= at) break;
        at = next;
    }
    return frames;
}

bool isUuidAt(const uint8_t *d, size_t n, size_t start) {
    static const int segments[5] = {8, 4, 4, 4, 12};
    size_t p = start;
    for (int s = 0; s < 5; ++s) {
        for (int i = 0; i < segments[s]; ++i) {
            if (p >= n || !isHexDigit(d[p])) return false;
            ++p;
        }
        if (s < 4) {
            if (p >= n || d[p] != '-') return false;
            ++p;
        }
    }
    return true;
}

// An entry opens with `$`, the 36-character uuid, and a null.
bool entryUuid(const uint8_t *d, size_t n, std::string &out) {
    if (n < 38 || d[0] != '$' || !isUuidAt(d, n, 1) || d[37] != 0) return false;
    out.assign(reinterpret_cast<const char *>(d + 1), 36);
    return true;
}

struct SampEntry {
    std::string uuid;   // empty when the entry carries none
    TipMask tip;
};

void readSampBlock(const uint8_t *d, size_t n, uint16_t major, uint16_t minor,
                   std::vector<SampEntry> &out) {
    for (const Frame &f : frameEntries(d, n)) {
        const uint8_t *body = d + f.start;
        const size_t bodyLen = f.end - f.start;
        TipMask tip;
        if (!readEntryBitmap(body, bodyLen, major, minor, tip)) continue;
        SampEntry entry;
        entryUuid(body, bodyLen, entry.uuid);
        entry.tip = std::move(tip);
        out.push_back(std::move(entry));
    }
}

// Names the tips in the order the file holds them, for a pack whose descriptor
// named none of them.
void emitAll(std::vector<SampEntry> &entries, std::vector<AbrTip> &out) {
    int number = 1;
    for (SampEntry &e : entries) {
        AbrTip tip;
        tip.name = "Brush " + std::to_string(number++);
        tip.shape = std::move(e.tip);
        out.push_back(std::move(tip));
    }
}

} // namespace

bool readPhotoshopBrush(const uint8_t *data, size_t size, std::vector<AbrTip> &out) {
    if (!data || size < 12) return false;
    const uint16_t major = be16(data);
    const uint16_t minor = be16(data + 2);
    if (major < 6) return false;   // the old 1/2 entry stream is not read

    // The blocks, keeping only the two that matter: `samp` holds the tips and
    // `desc` names them.
    std::vector<Frame> sampBlocks;
    std::vector<Frame> descBlocks;
    size_t p = 4;
    while (p + 12 <= size) {
        if (std::memcmp(data + p, "8BIM", 4) != 0) break;
        const uint32_t len = be32(data + p + 8);
        const size_t start = p + 12;
        if (size_t(len) > size - start) break;
        const uint8_t *type = data + p + 4;
        if (std::memcmp(type, "samp", 4) == 0) sampBlocks.push_back({start, start + len});
        else if (std::memcmp(type, "desc", 4) == 0) descBlocks.push_back({start, start + len});
        const size_t next = align4(start + len);
        if (next <= p) break;
        p = next;
    }

    std::vector<SampEntry> entries;
    for (const Frame &f : sampBlocks)
        readSampBlock(data + f.start, f.end - f.start, major, minor, entries);
    if (entries.empty()) return false;

    std::vector<abr::Preset> presets;
    for (const Frame &f : descBlocks) abr::readPresets(data + f.start, f.end - f.start, presets);

    if (presets.empty()) {
        emitAll(entries, out);
        return !out.empty();
    }

    // A preset names the tip it stamps, so the tips come out named and in the
    // order the pack lists them. One tip is one brush: a uuid a second preset
    // names is left alone, as is a tip no preset names.
    std::map<std::string, size_t> byUuid;
    for (size_t i = 0; i < entries.size(); ++i)
        if (!entries[i].uuid.empty() && byUuid.find(entries[i].uuid) == byUuid.end())
            byUuid[entries[i].uuid] = i;

    std::set<std::string> taken;
    for (abr::Preset &preset : presets) {
        if (preset.uuid.empty() || taken.count(preset.uuid)) continue;
        const auto it = byUuid.find(preset.uuid);
        if (it == byUuid.end()) continue;
        taken.insert(preset.uuid);
        AbrTip tip;
        tip.name = std::move(preset.name);
        tip.shape = std::move(entries[it->second].tip);
        tip.descriptor = std::move(preset.descriptor);
        out.push_back(std::move(tip));
    }
    if (out.empty()) emitAll(entries, out);
    return !out.empty();
}

} // namespace prisma
