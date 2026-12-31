#include "prisma_internal.h"

#include "paint/bmpcodec.h"
#include "paint/gifcodec.h"
#include "paint/half.h"
#include "paint/icocodec.h"
#include "paint/metadata.h"
#include "paint/pixelops.h"
#include "paint/pnmcodec.h"
#include "paint/rgba8image.h"
#include "paint/xbmcodec.h"
#include "paint/xpmcodec.h"

#ifdef PRISMA_HAVE_PNG
#include "paint/pngcodec.h"
#endif
#ifdef PRISMA_HAVE_JPEG
#include "paint/jpegcodec.h"
#endif
#ifdef PRISMA_HAVE_TIFF
#include "paint/tiffcodec.h"
#endif
#ifdef PRISMA_HAVE_JXL
#include "paint/jxlcodec.h"
#endif
#ifdef PRISMA_HAVE_LCMS
#include "paint/colorspace.h"
#endif

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

namespace {

// ---- format names ----

enum class ImageFormat {
    Unknown, Png, Jpeg, Tiff, Jxl, Bmp, Gif, Ico, Cur, Pbm, Pgm, Ppm, Xbm, Xpm
};

std::string lowerAscii(const char *text) {
    std::string out;
    if (text == nullptr) return out;
    for (const char *c = text; *c != '\0'; ++c)
        out.push_back(char(std::tolower(static_cast<unsigned char>(*c))));
    return out;
}

ImageFormat formatFromName(const std::string &name) {
    if (name == "png") return ImageFormat::Png;
    if (name == "jpg" || name == "jpeg" || name == "jfif" || name == "jpe" || name == "jif"
        || name == "jfi")
        return ImageFormat::Jpeg;
    if (name == "tif" || name == "tiff") return ImageFormat::Tiff;
    if (name == "jxl") return ImageFormat::Jxl;
    if (name == "bmp") return ImageFormat::Bmp;
    if (name == "gif") return ImageFormat::Gif;
    if (name == "ico") return ImageFormat::Ico;
    if (name == "cur") return ImageFormat::Cur;
    if (name == "pbm") return ImageFormat::Pbm;
    if (name == "pgm") return ImageFormat::Pgm;
    if (name == "ppm") return ImageFormat::Ppm;
    if (name == "xbm") return ImageFormat::Xbm;
    if (name == "xpm") return ImageFormat::Xpm;
    return ImageFormat::Unknown;
}

// The suffix after the last dot of the file name, lowercased: what a save-format name and
// an export path both ask for.
std::string suffixOf(const std::string &path) {
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
    return lowerAscii(path.c_str() + dot + 1);   // the rest is already free of NULs
}

// The file name without its folder or extension: the title a file carries and the symbol
// the text formats name their array after.
std::string baseName(const std::string &path) {
    const size_t slash = path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) name = name.substr(0, dot);
    return name;
}

bool formatWritable(ImageFormat format) {
    switch (format) {
    case ImageFormat::Png:
#ifdef PRISMA_HAVE_PNG
        return true;
#else
        return false;
#endif
    case ImageFormat::Jpeg:
#ifdef PRISMA_HAVE_JPEG
        return true;
#else
        return false;
#endif
    case ImageFormat::Tiff:
#ifdef PRISMA_HAVE_TIFF
        return true;
#else
        return false;
#endif
    case ImageFormat::Jxl:
#ifdef PRISMA_HAVE_JXL
        return true;
#else
        return false;
#endif
    case ImageFormat::Bmp:
    case ImageFormat::Ico:
    case ImageFormat::Cur:
    case ImageFormat::Pbm:
    case ImageFormat::Pgm:
    case ImageFormat::Ppm:
    case ImageFormat::Xbm:
    case ImageFormat::Xpm:
        return true;
    default:
        return false;
    }
}

// Whether a format can carry an alpha channel: the ones that cannot get the transparency
// composited over the fill color instead. XPM carries it as the `None` key.
bool formatCarriesAlpha(ImageFormat format) {
    switch (format) {
    case ImageFormat::Jpeg:
    case ImageFormat::Pbm:
    case ImageFormat::Pgm:
    case ImageFormat::Ppm:
    case ImageFormat::Xbm:
        return false;
    default:
        return true;
    }
}

// What a format's writer takes beyond the options every export shares. The names are the
// ones the dialog rows are built from.
int32_t formatOptionMask(ImageFormat format) {
    switch (format) {
    case ImageFormat::Png:
#ifdef PRISMA_HAVE_PNG
        return PRISMA_IMAGE_OPT_COMPRESSION | PRISMA_IMAGE_OPT_INDEXED
               | PRISMA_IMAGE_OPT_INTERLACED | PRISMA_IMAGE_OPT_EMBED_PROFILE
               | PRISMA_IMAGE_OPT_CONVERT_TO_SRGB | PRISMA_IMAGE_OPT_METADATA;
#else
        return 0;
#endif
    case ImageFormat::Jpeg:
#ifdef PRISMA_HAVE_JPEG
        return PRISMA_IMAGE_OPT_QUALITY | PRISMA_IMAGE_OPT_PROGRESSIVE
               | PRISMA_IMAGE_OPT_OPTIMIZED | PRISMA_IMAGE_OPT_SUBSAMPLING
               | PRISMA_IMAGE_OPT_EMBED_PROFILE | PRISMA_IMAGE_OPT_CONVERT_TO_SRGB
               | PRISMA_IMAGE_OPT_METADATA;
#else
        return 0;
#endif
    case ImageFormat::Tiff:
#ifdef PRISMA_HAVE_TIFF
        return PRISMA_IMAGE_OPT_COMPRESSION_CHOICE | PRISMA_IMAGE_OPT_EMBED_PROFILE
               | PRISMA_IMAGE_OPT_CONVERT_TO_SRGB | PRISMA_IMAGE_OPT_METADATA;
#else
        return 0;
#endif
    case ImageFormat::Jxl:
#ifdef PRISMA_HAVE_JXL
        return PRISMA_IMAGE_OPT_EMBED_PROFILE | PRISMA_IMAGE_OPT_CONVERT_TO_SRGB;
#else
        return 0;
#endif
    default:
        return 0;
    }
}

// What a format's writer can keep of the document's format: the ink channels of a document
// of inks, the whole numbers of a deeper one, the floats of one. Everything else is
// converted on the way out, and this is the list the export dialog's notice is built from.
int32_t formatKeepsMask(ImageFormat format) {
    int32_t keeps = 0;
    switch (format) {
    case ImageFormat::Png:
#ifdef PRISMA_HAVE_PNG
        keeps |= PRISMA_IMAGE_KEEP_INT16;
#endif
        break;
    case ImageFormat::Jpeg:
#ifdef PRISMA_HAVE_JPEG
        keeps |= PRISMA_IMAGE_KEEP_INKS;
#endif
        break;
    case ImageFormat::Tiff:
#ifdef PRISMA_HAVE_TIFF
        keeps |= PRISMA_IMAGE_KEEP_INKS | PRISMA_IMAGE_KEEP_INT16 | PRISMA_IMAGE_KEEP_FLOAT;
#endif
        break;
    case ImageFormat::Jxl:
#ifdef PRISMA_HAVE_JXL
        keeps |= PRISMA_IMAGE_KEEP_INT16 | PRISMA_IMAGE_KEEP_FLOAT;
#endif
        break;
    default:
        break;
    }
    return keeps;
}

// The suffixes the build advertises: only what has a codec behind it, sorted.
std::string formatList(bool writable) {
    std::vector<std::string> names;
#ifdef PRISMA_HAVE_PNG
    names.push_back("png");
#endif
#ifdef PRISMA_HAVE_JPEG
    for (const char *suffix : {"jfif", "jfi", "jif", "jpe", "jpeg", "jpg"}) names.push_back(suffix);
#endif
#ifdef PRISMA_HAVE_TIFF
    names.push_back("tif");
    names.push_back("tiff");
#endif
#ifdef PRISMA_HAVE_JXL
    names.push_back("jxl");
#endif
    for (const char *suffix : {"bmp", "ico", "cur", "pbm", "pgm", "ppm", "xbm", "xpm"})
        names.push_back(suffix);
    if (!writable) names.push_back("gif");
    std::sort(names.begin(), names.end());
    std::string joined;
    for (size_t i = 0; i < names.size(); ++i) {
        if (i > 0) joined.push_back(';');
        joined += names[i];
    }
    return joined;
}

int32_t copyOut(const std::string &text, char *outBuf, int32_t bufLen) {
    const int32_t needed = int32_t(text.size());
    if (outBuf != nullptr && bufLen > 0) {
        const int32_t copyLen = std::min(needed, bufLen - 1);
        std::memcpy(outBuf, text.data(), size_t(copyLen));
        outBuf[copyLen] = '\0';
    }
    return needed;
}

void copyError(char *errorBuf, int32_t errorLen, const std::string &message) {
    if (errorBuf != nullptr && errorLen > 0) {
        const size_t copyLen = std::min(message.size(), size_t(errorLen - 1));
        std::memcpy(errorBuf, message.data(), copyLen);
        errorBuf[copyLen] = '\0';
    }
}

// ---- file helpers ----

bool readAll(const std::string &path, std::vector<uint8_t> &bytes, std::string &err) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        err = "cannot open " + path;
        return false;
    }
    const std::streamoff size = in.tellg();
    if (size < 0) {
        err = "cannot read " + path;
        return false;
    }
    in.seekg(0);
    bytes.resize(size_t(size));
    if (size > 0) in.read(reinterpret_cast<char *>(bytes.data()), size);
    if (!in.good() && !in.eof()) {
        err = "cannot read " + path;
        return false;
    }
    return true;
}

bool writeAll(const std::string &path, const std::vector<uint8_t> &bytes, std::string &err) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        err = "cannot write " + path;
        return false;
    }
    if (!bytes.empty())
        out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
    if (!out.good()) {
        err = "cannot write " + path;
        return false;
    }
    return true;
}

// What the libraries that take a path (libtiff) read: the local code page on Windows, the
// UTF-8 name everywhere else.
std::string nativePath(const std::string &utf8) {
#ifdef _WIN32
    if (utf8.empty()) return utf8;
    const int wideLen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (wideLen <= 0) return utf8;
    std::wstring wide(size_t(wideLen) - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), wideLen);
    const int acpLen = WideCharToMultiByte(CP_ACP, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (acpLen <= 0) return utf8;
    std::string acp(size_t(acpLen) - 1, '\0');
    WideCharToMultiByte(CP_ACP, 0, wide.c_str(), -1, acp.data(), acpLen, nullptr, nullptr);
    return acp;
#else
    return utf8;
#endif
}

// ---- depth helpers ----

// The depth a codec's samples are at: `floating` picks the float kind, the bytes a sample
// say half or float, sixteen bits or eight.
prisma::ChannelDepth depthFromCodec(bool floating, int bytesPerChannel) {
    if (floating)
        return bytesPerChannel >= 4 ? prisma::ChannelDepth::Float : prisma::ChannelDepth::Half;
    return bytesPerChannel >= 2 ? prisma::ChannelDepth::Int16 : prisma::ChannelDepth::Int8;
}

size_t bytesPerSampleOf(prisma::ChannelDepth depth) {
    switch (depth) {
    case prisma::ChannelDepth::Float:
        return 4;
    case prisma::ChannelDepth::Int8:
        return 1;
    case prisma::ChannelDepth::Int16:
    case prisma::ChannelDepth::Half:
        break;
    }
    return 2;
}

bool floatingDepth(prisma::ChannelDepth depth) {
    return depth == prisma::ChannelDepth::Half || depth == prisma::ChannelDepth::Float;
}

// One depthed sample as a float: a whole number becomes 0..1, a float keeps its own value
// (which is how a highlight past 1.0 survives a format that can hold it).
float sampleToFloat(const uint8_t *p, prisma::ChannelDepth depth) {
    switch (depth) {
    case prisma::ChannelDepth::Int8:
        return float(p[0]) / 255.0f;
    case prisma::ChannelDepth::Int16: {
        uint16_t raw = 0;
        std::memcpy(&raw, p, sizeof(raw));
        return float(raw) / 65535.0f;
    }
    case prisma::ChannelDepth::Half: {
        uint16_t raw = 0;
        std::memcpy(&raw, p, sizeof(raw));
        return prisma::halfToFloat(raw);
    }
    case prisma::ChannelDepth::Float: {
        float value = 0.0f;
        std::memcpy(&value, p, sizeof(value));
        return value;
    }
    }
    return 0.0f;
}

// And back: whole numbers saturate to their range and round, a float stores what it is
// handed. This is the whole of what a format that cannot hold the document's depth loses.
void writeSample(uint8_t *p, prisma::ChannelDepth depth, float value) {
    switch (depth) {
    case prisma::ChannelDepth::Int8:
        p[0] = uint8_t(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
        break;
    case prisma::ChannelDepth::Int16: {
        const uint16_t raw = uint16_t(std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f));
        std::memcpy(p, &raw, sizeof(raw));
        break;
    }
    case prisma::ChannelDepth::Half: {
        const uint16_t raw = prisma::floatToHalf(value);
        std::memcpy(p, &raw, sizeof(raw));
        break;
    }
    case prisma::ChannelDepth::Float:
        std::memcpy(p, &value, sizeof(value));
        break;
    }
}

// ---- decoding ----

// A decoded picture in the document's own layout: the format the file asks the document to
// adopt, and its samples already in that shape (channelsOf(mode) samples a pixel, alpha
// last, at the format's depth, straight). A decoder only rearranges bytes: the numbers in
// the file reach the document exactly as they were written.
struct DecodedImage {
    int width = 0;
    int height = 0;
    double dpi = 0.0;
    prisma::PixelFormat format;
    int channels = 4;                 // samples per pixel in `samples`
    std::vector<uint8_t> samples;
    std::vector<uint8_t> profile;
};

// Rearranges one codec picture into the document's pixel layout: the color samples it has
// (three for color, four for inks), plus the alpha the file carries or an opaque one when
// it carries none. The samples are already at the depth the document adopts, so this is a
// copy and not a conversion.
void adoptSamples(DecodedImage &out, const uint8_t *source, int sourceChannels,
                  int bytesPerChannel, bool inks, bool sourceAlpha) {
    const int bpp = out.channels;
    const size_t bpc = size_t(bytesPerChannel);
    out.samples.assign(size_t(out.width) * size_t(out.height) * size_t(bpp) * bpc, 0);
    const int colorChannels = inks ? 4 : 3;
    const int copyChannels = sourceAlpha ? colorChannels + 1 : colorChannels;
    for (int y = 0; y < out.height; ++y) {
        const uint8_t *rowIn =
            source + size_t(y) * size_t(out.width) * size_t(sourceChannels) * bpc;
        uint8_t *rowOut = out.samples.data() + size_t(y) * size_t(out.width) * size_t(bpp) * bpc;
        for (int x = 0; x < out.width; ++x) {
            const uint8_t *px = rowIn + size_t(x) * size_t(sourceChannels) * bpc;
            uint8_t *dst = rowOut + size_t(x) * size_t(bpp) * bpc;
            std::memcpy(dst, px, size_t(copyChannels) * bpc);
            if (!sourceAlpha)
                writeSample(dst + size_t(colorChannels) * bpc, out.format.depth, 1.0f);
        }
    }
}

// The eight-bit codecs (BMP, GIF, ICO, PNM, XBM, XPM) hand a straight RGBA8 picture: a
// document of color at eight bits a channel is that, alpha byte and all.
void adoptRgba8(DecodedImage &out, prisma::Rgba8Image &&image) {
    out = DecodedImage{};
    out.width = image.width;
    out.height = image.height;
    out.dpi = image.dpi;
    out.format = prisma::PixelFormat{prisma::ColorMode::RGB, prisma::ChannelDepth::Int8};
    out.channels = 4;
    out.samples = std::move(image.samples);
}

#ifdef PRISMA_HAVE_PNG
bool decodePngFile(const std::vector<uint8_t> &bytes, DecodedImage &out, std::string &err) {
    prisma::PngImage png;
    if (!prisma::decodePng(bytes.data(), bytes.size(), png, err)) return false;
    out = DecodedImage{};
    out.width = png.width;
    out.height = png.height;
    out.dpi = png.dpi;
    out.format = prisma::PixelFormat{prisma::ColorMode::RGB,
                                     depthFromCodec(false, png.bytesPerChannel)};
    out.channels = 4;
    adoptSamples(out, png.samples.data(), png.alpha ? 4 : 3, png.bytesPerChannel, false, png.alpha);
    out.profile = std::move(png.profile);
    return true;
}
#endif

#ifdef PRISMA_HAVE_JPEG
bool decodeJpegFile(const std::vector<uint8_t> &bytes, DecodedImage &out, std::string &err) {
    prisma::JpegImage jpeg;
    if (!prisma::decodeJpeg(bytes.data(), bytes.size(), jpeg, err)) return false;
    out = DecodedImage{};
    out.width = jpeg.width;
    out.height = jpeg.height;
    out.dpi = jpeg.dpi;
    out.format = prisma::PixelFormat{
        jpeg.cmyk ? prisma::ColorMode::CMYK : prisma::ColorMode::RGB, prisma::ChannelDepth::Int8};
    out.channels = prisma::channelsOf(out.format.mode);
    adoptSamples(out, jpeg.samples.data(), jpeg.cmyk ? 4 : 3, 1, jpeg.cmyk, false);
    out.profile = std::move(jpeg.profile);
    return true;
}
#endif

#ifdef PRISMA_HAVE_TIFF
bool decodeTiffFile(const std::string &path, DecodedImage &out, std::string &err) {
    prisma::TiffImage tiff;
    if (!prisma::decodeTiff(nativePath(path).c_str(), tiff, err)) return false;
    out = DecodedImage{};
    out.width = tiff.width;
    out.height = tiff.height;
    out.dpi = tiff.dpi;
    out.format = prisma::PixelFormat{
        tiff.cmyk ? prisma::ColorMode::CMYK : prisma::ColorMode::RGB,
        depthFromCodec(tiff.floating, tiff.bytesPerChannel)};
    out.channels = prisma::channelsOf(out.format.mode);
    const int channels = (tiff.cmyk ? 4 : 3) + (tiff.alpha ? 1 : 0);
    adoptSamples(out, tiff.samples.data(), channels, tiff.bytesPerChannel, tiff.cmyk, tiff.alpha);
    out.profile = std::move(tiff.profile);
    return true;
}
#endif

#ifdef PRISMA_HAVE_JXL
bool decodeJxlFile(const std::vector<uint8_t> &bytes, DecodedImage &out, std::string &err) {
    prisma::JxlImage jxl;
    if (!prisma::decodeJxl(bytes.data(), bytes.size(), jxl, err)) return false;
    out = DecodedImage{};
    out.width = jxl.width;
    out.height = jxl.height;
    out.format = prisma::PixelFormat{prisma::ColorMode::RGB,
                                     depthFromCodec(jxl.floating, jxl.bytesPerChannel)};
    out.channels = 4;
    adoptSamples(out, jxl.samples.data(), jxl.alpha ? 4 : 3, jxl.bytesPerChannel, false, jxl.alpha);
    out.profile = std::move(jxl.profile);
    return true;
}
#endif

// What the bytes are: the content picks the codec, so a name that lies is not a reason to
// refuse the file.
enum class Sniff { Unknown, Png, Jpeg, Tiff, Jxl, Bmp, Gif, Ico, Pnm, Xpm, Xbm };

uint32_t littleEndian32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

Sniff sniffImage(const std::vector<uint8_t> &bytes) {
    const uint8_t *d = bytes.data();
    const size_t n = bytes.size();
    static const uint8_t pngMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n >= 8 && std::memcmp(d, pngMagic, 8) == 0) return Sniff::Png;
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return Sniff::Jpeg;
    if (n >= 4
        && ((d[0] == 'I' && d[1] == 'I' && d[2] == 0x2A && d[3] == 0x00)
            || (d[0] == 'M' && d[1] == 'M' && d[2] == 0x00 && d[3] == 0x2A)))
        return Sniff::Tiff;
    if (n >= 2 && d[0] == 0xFF && d[1] == 0x0A) return Sniff::Jxl;
    if (n >= 12 && std::memcmp(d + 4, "JXL \r\n\x87\n", 8) == 0) return Sniff::Jxl;
    if (n >= 26 && d[0] == 'B' && d[1] == 'M') {
        const uint32_t dibSize = littleEndian32(d + 14);
        if (dibSize == 12 || dibSize == 40 || dibSize == 52 || dibSize == 56 || dibSize == 108
            || dibSize == 124)
            return Sniff::Bmp;
    }
    if (n >= 6 && (std::memcmp(d, "GIF87a", 6) == 0 || std::memcmp(d, "GIF89a", 6) == 0))
        return Sniff::Gif;
    if (n >= 22 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || d[2] == 2) && d[3] == 0) {
        const uint16_t count = uint16_t(d[4]) | (uint16_t(d[5]) << 8);
        if (count > 0 && size_t(6) + size_t(count) * 16 <= n) return Sniff::Ico;
    }
    if (n >= 2 && d[0] == 'P' && d[1] >= '1' && d[1] <= '6'
        && (n == 2 || d[2] == ' ' || d[2] == '\t' || d[2] == '\r' || d[2] == '\n'))
        return Sniff::Pnm;
    // The two text formats have no magic of their own: a comment or a #define in the head.
    const size_t headLen = std::min(n, size_t(512));
    const std::string head(reinterpret_cast<const char *>(d), headLen);
    if (head.find("/* XPM */") != std::string::npos || head.find("XPM") != std::string::npos)
        if (head.find('"') != std::string::npos) return Sniff::Xpm;
    if (head.find("_width") != std::string::npos && head.find('#') != std::string::npos)
        return Sniff::Xbm;
    return Sniff::Unknown;
}

bool decodeImageFile(const std::string &path, DecodedImage &out, std::string &err) {
    std::vector<uint8_t> bytes;
    if (!readAll(path, bytes, err)) return false;

    auto decodeRgba8 = [&](auto &&decode) -> bool {
        prisma::Rgba8Image image;
        if (!decode(image, err)) return false;
        adoptRgba8(out, std::move(image));
        return true;
    };

    const Sniff sniff = sniffImage(bytes);
    switch (sniff) {
    case Sniff::Png:
#ifdef PRISMA_HAVE_PNG
        return decodePngFile(bytes, out, err);
#else
        err = "PNG support is not built in";
        return false;
#endif
    case Sniff::Jpeg:
#ifdef PRISMA_HAVE_JPEG
        return decodeJpegFile(bytes, out, err);
#else
        err = "JPEG support is not built in";
        return false;
#endif
    case Sniff::Tiff:
#ifdef PRISMA_HAVE_TIFF
        return decodeTiffFile(path, out, err);
#else
        err = "TIFF support is not built in";
        return false;
#endif
    case Sniff::Jxl:
#ifdef PRISMA_HAVE_JXL
        return decodeJxlFile(bytes, out, err);
#else
        err = "JPEG XL support is not built in";
        return false;
#endif
    case Sniff::Bmp:
        return decodeRgba8([&](prisma::Rgba8Image &image, std::string &e) {
            return prisma::decodeBmp(bytes.data(), bytes.size(), image, e);
        });
    case Sniff::Gif:
        return decodeRgba8([&](prisma::Rgba8Image &image, std::string &e) {
            return prisma::decodeGif(bytes.data(), bytes.size(), image, e);
        });
    case Sniff::Ico:
        return decodeRgba8([&](prisma::Rgba8Image &image, std::string &e) {
            return prisma::decodeIco(bytes.data(), bytes.size(), image, e);
        });
    case Sniff::Pnm:
        return decodeRgba8([&](prisma::Rgba8Image &image, std::string &e) {
            return prisma::decodePnm(bytes.data(), bytes.size(), image, e);
        });
    case Sniff::Xpm:
        return decodeRgba8([&](prisma::Rgba8Image &image, std::string &e) {
            return prisma::decodeXpm(reinterpret_cast<const char *>(bytes.data()), bytes.size(),
                                     image, e);
        });
    case Sniff::Xbm:
        return decodeRgba8([&](prisma::Rgba8Image &image, std::string &e) {
            return prisma::decodeXbm(reinterpret_cast<const char *>(bytes.data()), bytes.size(),
                                     image, e);
        });
    case Sniff::Unknown:
        break;
    }

    // A text format whose head did not look like one; the name is the last word.
    const ImageFormat byName = formatFromName(suffixOf(path));
    if (byName == ImageFormat::Xbm)
        return decodeRgba8([&](prisma::Rgba8Image &image, std::string &e) {
            return prisma::decodeXbm(reinterpret_cast<const char *>(bytes.data()), bytes.size(),
                                     image, e);
        });
    if (byName == ImageFormat::Xpm)
        return decodeRgba8([&](prisma::Rgba8Image &image, std::string &e) {
            return prisma::decodeXpm(reinterpret_cast<const char *>(bytes.data()), bytes.size(),
                                     image, e);
        });
    err = "not an image format this build reads";
    return false;
}

// ---- export ----

// The composite at the document's own depth: straight RGBA (four samples a pixel, alpha
// last) in the depth the document stores. A document of inks comes out as the color the
// screen shows it in; a writer that keeps inks asks the document for its ink samples.
struct DepthPicture {
    int width = 0;
    int height = 0;
    double dpi = 0.0;
    prisma::PixelFormat format;       // color mode is always RGB here; depth is the picture's
    std::vector<uint8_t> samples;
};

// Walks the composite and copies every tile across in the document's own depth: straight
// RGBA for a document of color, the inks turned into RGB by the formula the screen
// conversion uses for a document of inks.
bool flattenComposite(PrismaDocument *doc, DepthPicture &out, std::string &err) {
    prisma::Document &document = doc->doc;
    document.ensureHostComposite();
    document.recomposite();
    const int width = document.width();
    const int height = document.height();
    const prisma::PixelFormat format = document.pixelFormat();
    out = DepthPicture{};
    out.width = width;
    out.height = height;
    out.dpi = document.dpi();
    out.format = prisma::PixelFormat{prisma::ColorMode::RGB, format.depth};
    const size_t bpc = bytesPerSampleOf(format.depth);
    out.samples.assign(size_t(width) * size_t(height) * 4 * bpc, 0);
    const int tilesX = (width + prisma::kTileSize - 1) / prisma::kTileSize;
    const int tilesY = (height + prisma::kTileSize - 1) / prisma::kTileSize;
    document.visitComposite([&](const auto &grid) {
        using Grid = std::decay_t<decltype(grid)>;
        using T = typename Grid::Channel;
        constexpr int BPP = Grid::kChannels;
        for (int ty = 0; ty < tilesY; ++ty) {
            const int y0 = ty * prisma::kTileSize;
            const int y1 = std::min(height, y0 + prisma::kTileSize);
            for (int tx = 0; tx < tilesX; ++tx) {
                const typename Grid::Tile *tile = grid.tile(tx, ty);
                if (!tile) continue;
                const int x0 = tx * prisma::kTileSize;
                const int x1 = std::min(width, x0 + prisma::kTileSize);
                for (int y = y0; y < y1; ++y) {
                    const T *src = tile->data() + Grid::tileOffset(x0, y);
                    uint8_t *dst =
                        out.samples.data() + (size_t(y) * size_t(width) + size_t(x0)) * 4 * bpc;
                    if constexpr (BPP == 4) {
                        std::memcpy(dst, src, size_t(x1 - x0) * 4 * bpc);
                    } else {
                        T *row = reinterpret_cast<T *>(dst);
                        for (int x = 0; x < x1 - x0; ++x) {
                            float ink[4];
                            for (int i = 0; i < 4; ++i)
                                ink[i] = prisma::ChannelOps<T>::toFloat(src[x * 5 + i]);
                            float rgb[3];
                            prisma::cmykToRgb(ink, rgb);
                            for (int i = 0; i < 3; ++i)
                                row[x * 4 + i] =
                                    prisma::ChannelOps<T>::fromFloat(std::clamp(rgb[i], 0.0f, 1.0f));
                            row[x * 4 + 3] = src[x * 5 + 4];
                        }
                    }
                }
            }
        }
    });
    (void)err;
    return true;
}

// The picture at another depth: the one conversion a format that cannot hold the document's
// depth asks for, and the one the export dialog's notice warns about.
DepthPicture atDepth(const DepthPicture &from, prisma::ChannelDepth depth) {
    if (from.format.depth == depth) return from;
    DepthPicture out = from;
    out.format.depth = depth;
    const size_t fromBytes = bytesPerSampleOf(from.format.depth);
    const size_t toBytes = bytesPerSampleOf(depth);
    const size_t count = from.samples.size() / fromBytes;
    out.samples.resize(count * toBytes);
    for (size_t i = 0; i < count; ++i)
        writeSample(out.samples.data() + i * toBytes, depth,
                    sampleToFloat(from.samples.data() + i * fromBytes, from.format.depth));
    return out;
}

// The transparency laid over a color at the picture's own depth: what a format without an
// alpha channel carries instead. The fill is the interface's eight bits and becomes stored
// samples like any other value.
void compositeOverFill(DepthPicture &picture, uint32_t fillRgba) {
    const prisma::ChannelDepth depth = picture.format.depth;
    const size_t bpc = bytesPerSampleOf(depth);
    const float fill[3] = {float(fillRgba & 0xFFu) / 255.0f,
                           float((fillRgba >> 8) & 0xFFu) / 255.0f,
                           float((fillRgba >> 16) & 0xFFu) / 255.0f};
    const size_t pixels = size_t(picture.width) * size_t(picture.height);
    for (size_t i = 0; i < pixels; ++i) {
        uint8_t *p = picture.samples.data() + i * 4 * bpc;
        const float alpha = std::clamp(sampleToFloat(p + 3 * bpc, depth), 0.0f, 1.0f);
        if (alpha >= 1.0f) continue;
        const float inv = 1.0f - alpha;
        for (int c = 0; c < 3; ++c) {
            const float s = sampleToFloat(p + size_t(c) * bpc, depth);
            writeSample(p + size_t(c) * bpc, depth, s * alpha + fill[c] * inv);
        }
        writeSample(p + 3 * bpc, depth, 1.0f);
    }
}

// What the eight-bit codecs take: straight RGBA8 with the alpha flag the format carries.
prisma::Rgba8Image rgba8From(const DepthPicture &picture, bool alpha) {
    prisma::Rgba8Image image;
    image.width = picture.width;
    image.height = picture.height;
    image.alpha = alpha;
    image.dpi = picture.dpi;
    image.samples = picture.samples;     // the depth is Int8 by the time a format gets here
    return image;
}

// A document of inks as its ink samples, for the writers that keep inks (TIFF, JPEG): four
// samples a pixel in the interface's ink order, plus the alpha when the file is to carry
// one. `depth` is the depth the samples are written at. A pixel nobody painted has no ink.
bool inkSamples(PrismaDocument *doc, int width, int height, prisma::ChannelDepth depth,
                bool alpha, std::vector<uint8_t> &out, std::string &err) {
    const int samples = alpha ? 5 : 4;
    const size_t bpc = bytesPerSampleOf(depth);
    out.assign(size_t(width) * size_t(height) * size_t(samples) * bpc, 0);
    bool found = false;
    const int tilesX = (width + prisma::kTileSize - 1) / prisma::kTileSize;
    const int tilesY = (height + prisma::kTileSize - 1) / prisma::kTileSize;
    doc->doc.visitComposite([&](const auto &grid) {
        using Grid = std::decay_t<decltype(grid)>;
        using T = typename Grid::Channel;
        if constexpr (Grid::kChannels == 5) {
            found = true;
            for (int ty = 0; ty < tilesY; ++ty) {
                const int y0 = ty * prisma::kTileSize;
                const int y1 = std::min(height, y0 + prisma::kTileSize);
                for (int tx = 0; tx < tilesX; ++tx) {
                    const typename Grid::Tile *tile = grid.tile(tx, ty);
                    if (!tile) continue;
                    const int x0 = tx * prisma::kTileSize;
                    const int x1 = std::min(width, x0 + prisma::kTileSize);
                    for (int y = y0; y < y1; ++y) {
                        const T *src = tile->data() + Grid::tileOffset(x0, y);
                        for (int x = 0; x < x1 - x0; ++x) {
                            const float ink[5] = {
                                prisma::ChannelOps<T>::toFloat(src[x * 5 + 0]),
                                prisma::ChannelOps<T>::toFloat(src[x * 5 + 1]),
                                prisma::ChannelOps<T>::toFloat(src[x * 5 + 2]),
                                prisma::ChannelOps<T>::toFloat(src[x * 5 + 3]),
                                prisma::ChannelOps<T>::toFloat(src[x * 5 + 4]),
                            };
                            uint8_t *dst = out.data()
                                + (size_t(y) * size_t(width) + size_t(x0 + x)) * size_t(samples)
                                      * bpc;
                            for (int i = 0; i < samples; ++i)
                                writeSample(dst + size_t(i) * bpc, depth, ink[i]);
                        }
                    }
                }
            }
        }
    });
    if (!found) {
        err = "the document has no inks";
        return false;
    }
    return true;
}

std::string utcIsoNow() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _MSC_VER
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

// What a writer gets: the flattened composite at the depth the format takes, with the
// transparency either kept or laid over the fill color, converted to sRGB when asked, and
// carrying the profile the file is to say.
struct ExportPicture {
    DepthPicture picture;
    bool keepAlpha = true;
    std::vector<uint8_t> profile;
};

bool prepareExport(PrismaDocument *doc, ImageFormat format, const PrismaImageExportOptions &options,
                   const std::string &path, ExportPicture &out, std::string &err) {
    prisma::Document &document = doc->doc;
    const prisma::PixelFormat docFormat = document.pixelFormat();
    const int32_t keeps = formatKeepsMask(format);
    out = ExportPicture{};
    if (!flattenComposite(doc, out.picture, err)) return false;

    // The depth the file is written at: the document's own where the writer takes it, the
    // deepest whole number the writer takes when the document is a float and the writer has
    // no floats, and eight bits when the writer has nothing deeper or "Force convert to 8
    // bits/channel" is on.
    prisma::ChannelDepth depth = prisma::ChannelDepth::Int8;
    if (options.force_8bit == 0) {
        const prisma::ChannelDepth docDepth = docFormat.depth;
        if (docDepth == prisma::ChannelDepth::Int8) depth = prisma::ChannelDepth::Int8;
        else if (docDepth == prisma::ChannelDepth::Int16 && (keeps & PRISMA_IMAGE_KEEP_INT16))
            depth = prisma::ChannelDepth::Int16;
        else if (floatingDepth(docDepth) && (keeps & PRISMA_IMAGE_KEEP_FLOAT)) depth = docDepth;
        else if (floatingDepth(docDepth) && (keeps & PRISMA_IMAGE_KEEP_INT16))
            depth = prisma::ChannelDepth::Int16;
        else depth = prisma::ChannelDepth::Int8;
    }
    out.picture = atDepth(out.picture, depth);
    out.keepAlpha = options.keep_alpha != 0 && formatCarriesAlpha(format);
    if (!out.keepAlpha) compositeOverFill(out.picture, options.alpha_fill_rgba);

    bool convertedToSrgb = false;
#ifdef PRISMA_HAVE_LCMS
    if (options.convert_to_srgb != 0 && docFormat.mode != prisma::ColorMode::CMYK) {
        const prisma::ColorSpace &from = document.colorSpace();
        const prisma::ColorSpace &srgb = prisma::wellKnownSpace(prisma::WellKnownSpace::SRgb);
        if (!from.profile.empty() && from.profile != srgb.profile) {
            const size_t bpc = bytesPerSampleOf(out.picture.format.depth);
            const prisma::SampleFormat samples{3, int(bpc), floatingDepth(out.picture.format.depth),
                                               true};
            const prisma::ColorTransform &transform =
                prisma::colorTransform(from, srgb, samples, samples, prisma::ColorIntent::Relative,
                                       true);
            if (transform.valid() && !transform.identity()) {
                const size_t rowBytes = size_t(out.picture.width) * 4 * bpc;
                for (int y = 0; y < out.picture.height; ++y)
                    transform.apply(out.picture.samples.data() + size_t(y) * rowBytes,
                                    out.picture.samples.data() + size_t(y) * rowBytes,
                                    size_t(out.picture.width));
                convertedToSrgb = true;
            }
        }
    }
#else
    (void)convertedToSrgb;
#endif
#ifdef PRISMA_HAVE_LCMS
    if (options.embed_profile != 0) {
        out.profile = convertedToSrgb
                          ? prisma::wellKnownSpace(prisma::WellKnownSpace::SRgb).profile
                          : document.colorSpace().profile;
    }
#endif
    (void)path;
    return true;
}

prisma::Metadata metadataFor(const std::string &path, const PrismaImageExportOptions &options) {
    prisma::Metadata metadata;
    if (options.metadata == 0) return metadata;
    metadata.title = baseName(path);
    metadata.software = "Prisma";
    metadata.date = utcIsoNow();
    return metadata;
}

// The samples three channels wide: the shape of the writers that have no alpha channel.
std::vector<uint8_t> rgbOnly(const std::vector<uint8_t> &rgba, int bytesPerSample) {
    const size_t bpc = size_t(bytesPerSample);
    std::vector<uint8_t> rgb(rgba.size() / 4 * 3);
    for (size_t i = 0, j = 0; i + 3 < rgba.size(); i += 4, j += 3)
        std::memcpy(rgb.data() + j * bpc, rgba.data() + i * bpc, 3 * bpc);
    return rgb;
}

} // namespace

extern "C" {

int32_t prisma_image_readable_formats(char *out_buf, int32_t buf_len) {
    return copyOut(formatList(false), out_buf, buf_len);
}

int32_t prisma_image_writable_formats(char *out_buf, int32_t buf_len) {
    return copyOut(formatList(true), out_buf, buf_len);
}

int32_t prisma_image_format_options(const char *format_utf8) {
    if (format_utf8 == nullptr || format_utf8[0] == '\0') return 0;
    return formatOptionMask(formatFromName(lowerAscii(format_utf8)));
}

int32_t prisma_image_format_keeps(const char *format_utf8) {
    if (format_utf8 == nullptr || format_utf8[0] == '\0') return 0;
    return formatKeepsMask(formatFromName(lowerAscii(format_utf8)));
}

void prisma_image_export_defaults(PrismaImageExportOptions *out) {
    if (out == nullptr) return;
    out->quality = 90;
    out->compression = 3;
    out->progressive = 0;
    out->optimized = 1;
    out->subsampling = PRISMA_JPEG_QUARTER;
    out->tiff_compression = PRISMA_TIFF_LZW;
    out->indexed = 0;
    out->interlaced = 0;
    out->keep_alpha = 1;
    out->alpha_fill_rgba = 0xFFFFFFFFu;
    out->embed_profile = 1;
    out->convert_to_srgb = 0;
    out->metadata = 1;
    out->force_8bit = 0;
}

PrismaResult prisma_doc_load_image(PrismaDocument *doc, const char *path_utf8, char *error_buf,
                                   int32_t error_len) {
    if (doc == nullptr || path_utf8 == nullptr || path_utf8[0] == '\0') {
        copyError(error_buf, error_len, "no document or no path");
        return PRISMA_ERR_INVALID_ARG;
    }
    DecodedImage decoded;
    std::string error;
    if (!decodeImageFile(path_utf8, decoded, error)) {
        copyError(error_buf, error_len, error);
        return PRISMA_ERR_IO;
    }
    if (error_buf != nullptr && error_len > 0) error_buf[0] = '\0';

    const prisma::PixelFormat format = decoded.format;
    prisma::Document &document = doc->doc;
    const double dpi = decoded.dpi > 0.0 ? decoded.dpi : prisma::kDefaultDpi;
    document.reset(decoded.width, decoded.height, format, dpi);
    if (document.count() == 0) document.addLayer("Background", 0);
    prisma::Layer &bottom = document.layers().front();
    bottom.name = "Background";

    // The tiles are filled a tile at a time: one copy per row of the tile is one pass over the
    // picture, the shape the file already has. The samples travel as bytes because the decoder
    // wrote them in the layout the document stores: same sample count, same depth, alpha last.
    const size_t bpc = bytesPerSampleOf(format.depth);
    const int channels = prisma::channelsOf(format.mode);
    const int tilesX = (decoded.width + prisma::kTileSize - 1) / prisma::kTileSize;
    const int tilesY = (decoded.height + prisma::kTileSize - 1) / prisma::kTileSize;
    std::visit(
        [&](auto &grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            if (size_t(sizeof(T)) != bpc || int(BPP) != channels) return;
            for (int ty = 0; ty < tilesY; ++ty) {
                const int y0 = ty * prisma::kTileSize;
                const int y1 = std::min(decoded.height, y0 + prisma::kTileSize);
                for (int tx = 0; tx < tilesX; ++tx) {
                    const int x0 = tx * prisma::kTileSize;
                    const int x1 = std::min(decoded.width, x0 + prisma::kTileSize);
                    T *tile = grid.ensureTile(tx, ty).data();
                    for (int y = y0; y < y1; ++y) {
                        const uint8_t *src = decoded.samples.data()
                            + (size_t(y) * size_t(decoded.width) + size_t(x0))
                                  * size_t(channels) * bpc;
                        std::memcpy(tile + Grid::tileOffset(x0, y), src,
                                    size_t(x1 - x0) * size_t(channels) * bpc);
                    }
                }
            }
        },
        bottom.pixels.data());

    document.setActiveIndex(0);
#ifdef PRISMA_HAVE_LCMS
    // The file's own profile is what its numbers mean; a file of color that carries none is
    // sRGB, which is what everything assumes when nothing says otherwise. A file of inks
    // without a profile has no space to assume.
    prisma::ColorSpace space;
    if (!decoded.profile.empty() && prisma::colorSpaceFromProfile(decoded.profile, space, error)) {
        document.setColorSpace(std::move(space));
    } else if (format.mode == prisma::ColorMode::RGB) {
        document.setColorSpace(prisma::wellKnownSpace(prisma::WellKnownSpace::SRgb));
    }
#endif
    document.clearHistory();
    document.markSaved();
    document.markAllDirty();
    doc->pendingDirty.clear();
    if (!(document.gpuCompositor() && document.gpuCompositor()->hasPresentSurface()))
        document.recomposite();
    return PRISMA_OK;
}

PrismaResult prisma_doc_export_image(PrismaDocument *doc, const char *path_utf8,
                                     const char *format_utf8,
                                     const PrismaImageExportOptions *options, char *error_buf,
                                     int32_t error_len) {
    if (doc == nullptr || path_utf8 == nullptr || path_utf8[0] == '\0') {
        copyError(error_buf, error_len, "no document or no path");
        return PRISMA_ERR_INVALID_ARG;
    }

    PrismaImageExportOptions effective;
    prisma_image_export_defaults(&effective);
    if (options != nullptr) effective = *options;

    const std::string path = path_utf8;
    const ImageFormat format = (format_utf8 != nullptr && format_utf8[0] != '\0')
                                   ? formatFromName(lowerAscii(format_utf8))
                                   : formatFromName(suffixOf(path));
    if (format == ImageFormat::Unknown || !formatWritable(format)) {
        copyError(error_buf, error_len, "no writer for that image format");
        return PRISMA_ERR_UNSUPPORTED;
    }

    ExportPicture prepared;
    std::string error;
    if (!prepareExport(doc, format, effective, path, prepared, error)) {
        copyError(error_buf, error_len, error);
        return PRISMA_ERR_INTERNAL;
    }
    const DepthPicture &picture = prepared.picture;
    const prisma::PixelFormat docFormat = doc->doc.pixelFormat();
    const bool keepAlpha = prepared.keepAlpha;
    const int bpc = int(bytesPerSampleOf(picture.format.depth));
    const bool floating = floatingDepth(picture.format.depth);
    const prisma::Metadata metadata = metadataFor(path, effective);

    std::vector<uint8_t> written;
    bool fileAlreadyWritten = false;

    switch (format) {
#ifdef PRISMA_HAVE_PNG
    case ImageFormat::Png: {
        prisma::PngImage png;
        png.width = picture.width;
        png.height = picture.height;
        png.bytesPerChannel = bpc;
        png.alpha = keepAlpha;
        png.samples = keepAlpha ? picture.samples : rgbOnly(picture.samples, bpc);
        prisma::PngOptions pngOptions;
        pngOptions.compression = std::clamp(effective.compression, 0, 9);
        pngOptions.interlaced = effective.interlaced != 0;
        pngOptions.indexed = effective.indexed != 0 && bpc == 1;
        pngOptions.dpi = picture.dpi;
        pngOptions.profile = prepared.profile;
        pngOptions.metadata = metadata;
        written = prisma::encodePng(png, pngOptions, error);
        if (written.empty()) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_INTERNAL;
        }
        break;
    }
#endif
#ifdef PRISMA_HAVE_JPEG
    case ImageFormat::Jpeg: {
        prisma::JpegImage jpeg;
        jpeg.width = picture.width;
        jpeg.height = picture.height;
        jpeg.dpi = picture.dpi;
        if (docFormat.mode == prisma::ColorMode::CMYK) {
            // The document's inks leave as the four inks a JPEG carries; a JPEG cannot hold
            // an alpha channel, so there is no fifth sample.
            std::vector<uint8_t> inks;
            if (!inkSamples(doc, picture.width, picture.height, prisma::ChannelDepth::Int8, false,
                            inks, error)) {
                copyError(error_buf, error_len, error);
                return PRISMA_ERR_INTERNAL;
            }
            jpeg.cmyk = true;
            jpeg.samples = std::move(inks);
        } else {
            jpeg.cmyk = false;
            jpeg.samples = rgbOnly(picture.samples, bpc);
        }
        prisma::JpegOptions jpegOptions;
        jpegOptions.quality = std::clamp(effective.quality, 0, 100);
        jpegOptions.progressive = effective.progressive != 0;
        jpegOptions.optimized = effective.optimized != 0;
        jpegOptions.subsampling = effective.subsampling <= PRISMA_JPEG_FULL
                                      ? prisma::JpegSubsampling::Full
                                  : effective.subsampling == PRISMA_JPEG_HALF
                                      ? prisma::JpegSubsampling::Half
                                      : prisma::JpegSubsampling::Quarter;
        jpegOptions.dpi = picture.dpi;
        jpegOptions.profile = prepared.profile;
        jpegOptions.metadata = metadata;
        written = prisma::encodeJpeg(jpeg, jpegOptions, error);
        if (written.empty()) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_INTERNAL;
        }
        break;
    }
#endif
#ifdef PRISMA_HAVE_TIFF
    case ImageFormat::Tiff: {
        prisma::TiffImage tiff;
        tiff.width = picture.width;
        tiff.height = picture.height;
        tiff.bytesPerChannel = bpc;
        tiff.floating = floating;
        tiff.alpha = keepAlpha;
        tiff.dpi = picture.dpi;
        tiff.profile = prepared.profile;
        tiff.metadata = metadata;
        if (docFormat.mode == prisma::ColorMode::CMYK) {
            std::vector<uint8_t> inks;
            if (!inkSamples(doc, picture.width, picture.height, picture.format.depth, keepAlpha,
                            inks, error)) {
                copyError(error_buf, error_len, error);
                return PRISMA_ERR_INTERNAL;
            }
            tiff.cmyk = true;
            tiff.samples = std::move(inks);
        } else {
            tiff.cmyk = false;
            tiff.samples = keepAlpha ? picture.samples : rgbOnly(picture.samples, bpc);
        }
        prisma::TiffCompression compression = prisma::TiffCompression::Lzw;
        if (effective.tiff_compression == PRISMA_TIFF_NONE)
            compression = prisma::TiffCompression::None;
        else if (effective.tiff_compression == PRISMA_TIFF_PACKBITS)
            compression = prisma::TiffCompression::PackBits;
        if (!prisma::encodeTiff(nativePath(path).c_str(), tiff, compression, error)) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_IO;
        }
        fileAlreadyWritten = true;
        break;
    }
#endif
#ifdef PRISMA_HAVE_JXL
    case ImageFormat::Jxl: {
        prisma::JxlImage jxl;
        jxl.width = picture.width;
        jxl.height = picture.height;
        jxl.bytesPerChannel = bpc;
        jxl.floating = floating;
        jxl.alpha = keepAlpha;
        jxl.samples = keepAlpha ? picture.samples : rgbOnly(picture.samples, bpc);
        jxl.profile = prepared.profile;
        written = prisma::encodeJxlLossless(jxl, error);
        if (written.empty()) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_INTERNAL;
        }
        break;
    }
#endif
    case ImageFormat::Bmp: {
        written = prisma::encodeBmp(rgba8From(picture, keepAlpha), error);
        if (written.empty()) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_INTERNAL;
        }
        break;
    }
    case ImageFormat::Ico:
    case ImageFormat::Cur:
        written =
            prisma::encodeIco(rgba8From(picture, keepAlpha), format == ImageFormat::Cur, error);
        if (written.empty()) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_UNSUPPORTED;
        }
        break;
    case ImageFormat::Pbm:
    case ImageFormat::Pgm:
    case ImageFormat::Ppm: {
        const prisma::PnmKind kind = format == ImageFormat::Pbm ? prisma::PnmKind::Pbm
                                    : format == ImageFormat::Pgm ? prisma::PnmKind::Pgm
                                                                 : prisma::PnmKind::Ppm;
        written = prisma::encodePnm(rgba8From(picture, keepAlpha), kind, error);
        if (written.empty()) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_INTERNAL;
        }
        break;
    }
    case ImageFormat::Xbm:
        written = prisma::encodeXbm(rgba8From(picture, keepAlpha), baseName(path).c_str(), error);
        if (written.empty()) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_INTERNAL;
        }
        break;
    case ImageFormat::Xpm:
        written = prisma::encodeXpm(rgba8From(picture, keepAlpha), baseName(path).c_str(), error);
        if (written.empty()) {
            copyError(error_buf, error_len, error);
            return PRISMA_ERR_INTERNAL;
        }
        break;
    default:
        copyError(error_buf, error_len, "no writer for that image format");
        return PRISMA_ERR_UNSUPPORTED;
    }

    if (!fileAlreadyWritten && !writeAll(path, written, error)) {
        copyError(error_buf, error_len, error);
        return PRISMA_ERR_IO;
    }
    if (error_buf != nullptr && error_len > 0) error_buf[0] = '\0';
    return PRISMA_OK;
}

} // extern "C"
