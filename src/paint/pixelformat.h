#ifndef PRISMA_PAINT_PIXELFORMAT_H
#define PRISMA_PAINT_PIXELFORMAT_H

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace prisma {

// A document stores a color space and a depth, and the two are independent: a
// CMYK document has the same four depths an RGB one has. Keeping them as two
// axes instead of a list of formats is what makes that so by construction - and
// it is how the New dialog asks for them, as two controls - rather than eight
// entries to keep in step.
enum class ColorMode {
    RGB,        // red, green, blue
    CMYK,       // cyan, magenta, yellow, black
};

enum class ChannelDepth {
    Int8,       // a byte per channel, 0..255
    Int16,      // a 16-bit integer, 0..65535
    Half,       // 16-bit float
    Float,      // 32-bit float
};

struct PixelFormat {
    ColorMode mode = ColorMode::RGB;
    ChannelDepth depth = ChannelDepth::Int8;
};

inline bool operator==(const PixelFormat& a, const PixelFormat& b) {
    return a.mode == b.mode && a.depth == b.depth;
}
inline bool operator!=(const PixelFormat& a, const PixelFormat& b) { return !(a == b); }

// What a mode's pixel is made of: RGB is four samples (three channels and
// alpha), CMYK is five. Alpha is part of both, so the channel count is all the
// storage has to know about the mode.
inline int channelsOf(ColorMode mode) {
    return mode == ColorMode::CMYK ? 5 : 4;
}

// The two names a format has: the one the interface shows, and the one a file or
// a setting keeps, which stays put when the wording of the first changes. The
// table is indexed by the axes, in the order they are declared, which is also
// the order the dialog lists them in.
struct FormatNames {
    const char* id;
    const char* name;
};

// And the name of each axis on its own, which is what the two controls of the New
// dialog list: the mode and the depth are chosen apart, so they are named apart.
inline const char* modeName(ColorMode mode) {
    return mode == ColorMode::CMYK ? "CMYK" : "RGB";
}

// And its id, which stays put where the name is wording: a check or a setting says
// "cmyk" and means it.
inline const char* modeId(ColorMode mode) {
    return mode == ColorMode::CMYK ? "cmyk" : "rgb";
}

inline const char* depthName(ChannelDepth depth) {
    switch (depth) {
    case ChannelDepth::Int16: return "16-bit integer";
    case ChannelDepth::Half:  return "16-bit float";
    case ChannelDepth::Float: return "32-bit float";
    case ChannelDepth::Int8:  break;
    }
    return "8-bit integer";
}

// The depth's own id, which stays put where the name above is wording: a file, a
// setting or a check says "half" and means it.
inline const char* depthId(ChannelDepth depth) {
    switch (depth) {
    case ChannelDepth::Int16: return "int16";
    case ChannelDepth::Half:  return "half";
    case ChannelDepth::Float: return "float";
    case ChannelDepth::Int8:  break;
    }
    return "int8";
}

inline const FormatNames& namesOf(PixelFormat format) {
    static const FormatNames table[2][4] = {
        {{"rgb8", "RGB 8"}, {"rgb16", "RGB 16"}, {"rgb16f", "RGB 16F"}, {"rgb32f", "RGB 32F"}},
        {{"cmyk8", "CMYK 8"}, {"cmyk16", "CMYK 16"}, {"cmyk16f", "CMYK 16F"}, {"cmyk32f", "CMYK 32F"}},
    };
    return table[size_t(format.mode)][size_t(format.depth)];
}

// The format an id names, or RGB 8 when nothing does: the ids are the ones
// namesOf() hands out, which is what a file, a setting or the New dialog speaks.
inline PixelFormat formatFromId(const char* id) {
    if (!id) return PixelFormat{};
    for (size_t m = 0; m < 2; ++m)
        for (size_t d = 0; d < 4; ++d) {
            const PixelFormat format{ColorMode(m), ChannelDepth(d)};
            const char* known = namesOf(format).id;
            if (std::strcmp(id, known) == 0) return format;
        }
    return PixelFormat{};
}

// Everything about a format that can be asked without knowing its type: the
// dialog, the status bar, the byte budgets and the save path read this instead
// of working the axes out each on their own.
struct FormatTraits {
    ColorMode mode = ColorMode::RGB;
    ChannelDepth depth = ChannelDepth::Int8;
    int channels = 4;               // samples per pixel
    int bytesPerChannel = 1;
    bool floating = false;          // a float holds more than 1.0; an integer saturates
    const char* name = "RGB 8";     // as the status bar shows it
    const char* id = "rgb8";        // stable, for files and for settings
};

inline FormatTraits traitsOf(PixelFormat format) {
    FormatTraits t;
    t.mode = format.mode;
    t.depth = format.depth;
    t.channels = channelsOf(format.mode);
    switch (format.depth) {
    case ChannelDepth::Int16: t.bytesPerChannel = 2; break;
    case ChannelDepth::Half:  t.bytesPerChannel = 2; t.floating = true; break;
    case ChannelDepth::Float: t.bytesPerChannel = 4; t.floating = true; break;
    case ChannelDepth::Int8:  break;
    }
    t.name = namesOf(format).name;
    t.id = namesOf(format).id;
    return t;
}

inline size_t bytesPerPixel(PixelFormat format) {
    const FormatTraits t = traitsOf(format);
    return size_t(t.channels) * size_t(t.bytesPerChannel);
}

// The value a channel of an integer format saturates at: 255 at 8 bits, 65535 at
// 16, and 1.0 for the float depths. It is the scale the tools' tolerances and
// the color the interface hands over are read against.
inline double channelMax(PixelFormat format) {
    const FormatTraits t = traitsOf(format);
    if (t.floating) return 1.0;
    double max = 1.0;
    for (int i = 0; i < t.bytesPerChannel; ++i) max *= 256.0;
    return max - 1.0;
}

} // namespace prisma

#endif // PRISMA_PAINT_PIXELFORMAT_H
