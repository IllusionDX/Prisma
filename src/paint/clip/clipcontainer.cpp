#include "paint/clip/clipcontainer.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace prisma {
namespace {

// Everything in the container header, the chunk table and the cell header is big-endian.
uint64_t readBigEndian64(const std::vector<uint8_t>& bytes, int64_t at) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value = (value << 8) | uint64_t(bytes[size_t(at + i)]);
    return value;
}

uint32_t readBigEndian32(const std::vector<uint8_t>& bytes, int64_t at) {
    return (uint32_t(bytes[size_t(at)]) << 24) | (uint32_t(bytes[size_t(at + 1)]) << 16)
           | (uint32_t(bytes[size_t(at + 2)]) << 8) | uint32_t(bytes[size_t(at + 3)]);
}

std::string cellKey(const std::vector<uint8_t>& identifier) {
    return std::string(reinterpret_cast<const char*>(identifier.data()), identifier.size());
}

// Labels are a big-endian u32 character count followed by UTF-16BE text; the cell labels are
// ASCII, so the comparison can walk the units without building a string.
bool utf16LabelEquals(const std::vector<uint8_t>& bytes, int64_t at, int64_t characters,
                      const char* label) {
    if (characters != int64_t(std::strlen(label)) || at < 0
        || at + characters * 2 > int64_t(bytes.size()))
        return false;
    for (int64_t i = 0; i < characters; ++i) {
        const uint32_t unit = (uint32_t(bytes[size_t(at + i * 2)]) << 8)
                              | uint32_t(bytes[size_t(at + i * 2 + 1)]);
        if (unit != uint8_t(label[i])) return false;
    }
    return true;
}

} // namespace

bool ClipContainer::open(const std::string& path, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open " + path;
        return false;
    }
    data_.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    if (data_.size() < 24 || std::memcmp(data_.data(), "CSFCHUNK", 8) != 0) {
        error = path + " is not a CSFCHUNK container";
        return false;
    }
    // The header declares the whole file's size and the offset of the first chunk.
    const uint64_t declared = readBigEndian64(data_, 8);
    if (declared != uint64_t(data_.size())) {
        error = "the header says " + std::to_string(declared) + " bytes and the file has "
                + std::to_string(data_.size());
        return false;
    }
    int64_t at = int64_t(readBigEndian64(data_, 16));
    while (at >= 0 && at + 16 <= int64_t(data_.size())) {
        ClipChunk chunk;
        const char* tag = reinterpret_cast<const char*>(data_.data() + at);
        size_t tagLength = 0;
        while (tagLength < 8 && tag[tagLength] != '\0') ++tagLength;
        chunk.tag.assign(tag, tagLength);
        chunk.size = int64_t(readBigEndian64(data_, at + 8));
        chunk.offset = at + 16;
        if (chunk.size < 0 || chunk.offset + chunk.size > int64_t(data_.size())) {
            error = "chunk " + chunk.tag + " at " + std::to_string(at)
                    + " runs past the end of the file";
            return false;
        }
        if (chunk.tag == "CHNKExta" && chunk.size >= 8) {
            // An external cell opens with its identifier: a big-endian u64 length and that many
            // raw bytes. The cell itself starts right after.
            const int64_t idLength = int64_t(readBigEndian64(data_, chunk.offset));
            if (idLength > 0 && 8 + idLength <= chunk.size)
                cells_[cellKey(std::vector<uint8_t>(
                    data_.begin() + ptrdiff_t(chunk.offset + 8),
                    data_.begin() + ptrdiff_t(chunk.offset + 8 + idLength)))] =
                    chunk.offset + 8 + idLength;
        }
        chunks_.push_back(chunk);
        at = chunk.offset + chunk.size;
    }
    if (chunks_.empty()) {
        error = "the container lists no chunks";
        return false;
    }
    return true;
}

const ClipChunk* ClipContainer::find(const std::string& tag) const {
    for (const ClipChunk& chunk : chunks_)
        if (chunk.tag == tag) return &chunk;
    return nullptr;
}

bool ClipContainer::payload(const ClipChunk& chunk, std::vector<uint8_t>& out,
                            std::string& error) const {
    if (chunk.offset < 0 || chunk.size < 0 || chunk.offset + chunk.size > int64_t(data_.size())) {
        error = "chunk " + chunk.tag + " does not lie inside the file";
        return false;
    }
    out.assign(data_.begin() + ptrdiff_t(chunk.offset),
               data_.begin() + ptrdiff_t(chunk.offset + chunk.size));
    return true;
}

int64_t ClipContainer::cellOffset(const std::vector<uint8_t>& identifier) const {
    const auto found = cells_.find(cellKey(identifier));
    return found != cells_.end() ? found->second : -1;
}

bool ClipContainer::cellBody(const std::vector<uint8_t>& identifier, std::vector<uint8_t>& out,
                             std::string& error) const {
    out.clear();
    const int64_t at = cellOffset(identifier);
    if (at < 0) {
        error = "the external cell is not in the container";
        return false;
    }
    // The cell is a sixteen-byte header - zero, body length, record size, label length - then the
    // label's UTF-16BE text and the body.
    if (at + 16 > int64_t(data_.size())) {
        error = "the cell header runs past the end of the file";
        return false;
    }
    const int64_t bodyLength = int64_t(readBigEndian32(data_, at + 4));
    const int64_t labelLength = int64_t(readBigEndian32(data_, at + 12));
    const int64_t bodyAt = at + 16 + labelLength * 2;
    if (bodyLength < 0 || bodyAt + bodyLength > int64_t(data_.size())) {
        error = "the cell body runs past the end of the file";
        return false;
    }
    out.assign(data_.begin() + ptrdiff_t(bodyAt), data_.begin() + ptrdiff_t(bodyAt + bodyLength));
    return true;
}

int64_t ClipContainer::cellFirstRecordSize(const std::vector<uint8_t>& identifier) const {
    const int64_t at = cellOffset(identifier);
    if (at < 0 || at + 16 > int64_t(data_.size())) return -1;
    if (readBigEndian32(data_, at + 12) != 19) return -1;
    if (!utf16LabelEquals(data_, at + 16, 19, "BlockDataBeginChunk")) return -1;
    return int64_t(readBigEndian32(data_, at + 8));
}

} // namespace prisma
