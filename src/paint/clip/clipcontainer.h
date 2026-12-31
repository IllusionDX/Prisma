#ifndef PRISMA_PAINT_CLIP_CLIPCONTAINER_H
#define PRISMA_PAINT_CLIP_CLIPCONTAINER_H

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace prisma {

// One top-level chunk of the container: a tag and where its payload sits in the file.
struct ClipChunk {
    std::string tag;
    int64_t offset = 0;   // payload start, after the tag and the size word
    int64_t size = 0;
};

// The `CSFCHUNK` envelope a .clip file is: a header with the file size and the offset of the
// first chunk, then chunks of an eight-byte tag, a big-endian u64 payload size and the payload.
// The document database is the `CHNKSQLi` chunk; every external object - an offscreen's tiles,
// a vector layer's strokes - is a `CHNKExta` chunk whose payload names the identifier it holds.
class ClipContainer {
public:
    // Reads the whole file into memory: every later step seeks into it and a document is tens
    // of megabytes. False, with a reason in `error`, when the file is not a container.
    bool open(const std::string& path, std::string& error);

    const std::vector<ClipChunk>& chunks() const { return chunks_; }
    // The chunk with this tag, or null.
    const ClipChunk* find(const std::string& tag) const;
    // A copy of a chunk's payload.
    bool payload(const ClipChunk& chunk, std::vector<uint8_t>& out, std::string& error) const;

    // The body behind an external identifier: the block container of an offscreen, or the
    // strokes of a vector layer. False, with a reason in `error`, when the identifier is not
    // one of the container's cells or its cell runs past the end of the file.
    bool cellBody(const std::vector<uint8_t>& identifier, std::vector<uint8_t>& out,
                  std::string& error) const;
    // The size the cell header declares for record zero - it holds the size word and the begin
    // label of that record hoisted out of the body - or -1 when the cell carries no begin label.
    int64_t cellFirstRecordSize(const std::vector<uint8_t>& identifier) const;

private:
    int64_t cellOffset(const std::vector<uint8_t>& identifier) const;

    std::vector<uint8_t> data_;
    std::vector<ClipChunk> chunks_;
    std::unordered_map<std::string, int64_t> cells_;   // identifier -> cell start in data_
};

} // namespace prisma

#endif // PRISMA_PAINT_CLIP_CLIPCONTAINER_H
