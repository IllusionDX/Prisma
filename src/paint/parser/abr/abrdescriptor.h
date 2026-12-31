#ifndef PRISMA_PAINT_PARSER_ABR_ABRDESCRIPTOR_H
#define PRISMA_PAINT_PARSER_ABR_ABRDESCRIPTOR_H

#include "paint/parser/abr/abrfile.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace prisma {
namespace abr {

// The formats write their numbers big-endian.
inline uint16_t be16(const uint8_t *p) {
    return uint16_t((uint16_t(p[0]) << 8) | p[1]);
}

inline uint32_t be32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

inline int32_t bei32(const uint8_t *p) {
    return int32_t(be32(p));
}

inline double bef64(const uint8_t *p) {
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) bits = (bits << 8) | p[i];
    double value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

inline size_t align4(size_t v) {
    return (v + 3) & ~size_t(3);
}

// The descriptor is a tree of values, so it is walked with a reader rather than
// offsets, and every read says so when it runs out of bytes.
struct Cursor {
    const uint8_t *d = nullptr;
    size_t n = 0;
    size_t p = 0;
    bool ok = true;

    bool want(size_t k) {
        if (!ok || k > n - p) {
            ok = false;
            return false;
        }
        return true;
    }
    uint8_t u8() {
        return want(1) ? d[p++] : 0;
    }
    uint16_t u16() {
        if (!want(2)) return 0;
        const uint16_t v = be16(d + p);
        p += 2;
        return v;
    }
    uint32_t u32() {
        if (!want(4)) return 0;
        const uint32_t v = be32(d + p);
        p += 4;
        return v;
    }
    int32_t i32() {
        if (!want(4)) return 0;
        const int32_t v = bei32(d + p);
        p += 4;
        return v;
    }
    // A unit float: a four-character unit tag, then the value.
    double unitFloat() {
        if (!want(12)) return 0;
        const double v = bef64(d + p + 4);
        p += 12;
        return v;
    }
    bool f64(double &out) {
        if (!want(8)) return false;
        out = bef64(d + p);
        p += 8;
        return true;
    }
    bool take(size_t k, const uint8_t *&out) {
        if (!want(k)) return false;
        out = d + p;
        p += k;
        return true;
    }
    bool skip(size_t k) {
        const uint8_t *ignored = nullptr;
        return take(k, ignored);
    }
};

// One preset a desc block names, with the tip uuid it stamps and its dynamics.
struct Preset {
    std::string name;
    std::string uuid;
    AbrDescriptor descriptor;
};

// Reads the presets a desc block holds, in file order. A partial list still names
// tips, so whatever parsed is kept when a later preset will not.
void readPresets(const uint8_t *data, size_t size, std::vector<Preset> &out);

} // namespace abr
} // namespace prisma

#endif // PRISMA_PAINT_PARSER_ABR_ABRDESCRIPTOR_H
