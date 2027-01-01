#include "document_io.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>

#include "paint/bmpcodec.h"
#include "paint/clip/clipreader.h"
#include "paint/documentfile.h"
#include "paint/gifcodec.h"
#include "paint/half.h"
#include "paint/icocodec.h"
#include "paint/metadata.h"
#include "paint/parser/abr/abrfile.h"
#include "paint/parser/sut/sutbrush.h"
#include "paint/parser/sut/sutfile.h"
#include "paint/pixelops.h"
#include "paint/pnmcodec.h"
#include "paint/psdreader.h"
#include "paint/psdwriter.h"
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
#ifdef PRISMA_HAVE_WEBP
#include "paint/webpcodec.h"
#endif
#ifdef PRISMA_HAVE_LCMS
#include "paint/colorspace.h"
#endif

namespace prisma::desktop {

namespace {

std::string lower_ext(std::string_view path) {
    std::string ext = std::filesystem::path(path).extension().string();
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return ext;
}

std::vector<uint8_t> read_file_bytes(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const std::streamoff sz = f.tellg();
    if (sz <= 0) return {};
    f.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (!f.read(reinterpret_cast<char*>(buf.data()), sz)) return {};
    return buf;
}

bool write_file_bytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    return out.good();
}

prisma::ChannelDepth depth_from_codec(bool floating, int bpc) {
    if (floating) return bpc >= 4 ? prisma::ChannelDepth::Float : prisma::ChannelDepth::Half;
    return bpc >= 2 ? prisma::ChannelDepth::Int16 : prisma::ChannelDepth::Int8;
}

size_t bytes_per_sample(prisma::ChannelDepth depth) {
    switch (depth) {
    case prisma::ChannelDepth::Float: return 4;
    case prisma::ChannelDepth::Int8:  return 1;
    case prisma::ChannelDepth::Int16:
    case prisma::ChannelDepth::Half:  break;
    }
    return 2;
}

bool is_floating_depth(prisma::ChannelDepth depth) {
    return depth == prisma::ChannelDepth::Half || depth == prisma::ChannelDepth::Float;
}

float sample_to_float(const uint8_t* p, prisma::ChannelDepth depth) {
    switch (depth) {
    case prisma::ChannelDepth::Int8:
        return static_cast<float>(p[0]) / 255.0f;
    case prisma::ChannelDepth::Int16: {
        uint16_t raw = 0;
        std::memcpy(&raw, p, sizeof(raw));
        return static_cast<float>(raw) / 65535.0f;
    }
    case prisma::ChannelDepth::Half: {
        uint16_t raw = 0;
        std::memcpy(&raw, p, sizeof(raw));
        return prisma::halfToFloat(raw);
    }
    case prisma::ChannelDepth::Float: {
        float val = 0.0f;
        std::memcpy(&val, p, sizeof(val));
        return val;
    }
    }
    return 0.0f;
}

void write_sample(uint8_t* p, prisma::ChannelDepth depth, float val) {
    switch (depth) {
    case prisma::ChannelDepth::Int8:
        p[0] = static_cast<uint8_t>(std::lround(std::clamp(val, 0.0f, 1.0f) * 255.0f));
        break;
    case prisma::ChannelDepth::Int16: {
        const uint16_t raw = static_cast<uint16_t>(std::lround(std::clamp(val, 0.0f, 1.0f) * 65535.0f));
        std::memcpy(p, &raw, sizeof(raw));
        break;
    }
    case prisma::ChannelDepth::Half: {
        const uint16_t raw = prisma::floatToHalf(val);
        std::memcpy(p, &raw, sizeof(raw));
        break;
    }
    case prisma::ChannelDepth::Float:
        std::memcpy(p, &val, sizeof(val));
        break;
    }
}

struct DecodedPicture {
    int width = 0;
    int height = 0;
    double dpi = 0.0;
    prisma::PixelFormat format{};
    int channels = 4;
    std::vector<uint8_t> samples;
    std::vector<uint8_t> profile;
};

void adopt_codec_samples(DecodedPicture& out, const uint8_t* src, int src_ch,
                         int bpc_i, bool inks, bool has_alpha) {
    const int bpp = out.channels;
    const size_t bpc = static_cast<size_t>(bpc_i);
    out.samples.assign(static_cast<size_t>(out.width) * static_cast<size_t>(out.height) *
                       static_cast<size_t>(bpp) * bpc, 0);
    const int color_ch = inks ? 4 : 3;
    const int copy_ch = has_alpha ? color_ch + 1 : color_ch;
    for (int y = 0; y < out.height; ++y) {
        const uint8_t* row_in = src + static_cast<size_t>(y) * static_cast<size_t>(out.width) *
                                      static_cast<size_t>(src_ch) * bpc;
        uint8_t* row_out = out.samples.data() + static_cast<size_t>(y) * static_cast<size_t>(out.width) *
                                                static_cast<size_t>(bpp) * bpc;
        for (int x = 0; x < out.width; ++x) {
            const uint8_t* px = row_in + static_cast<size_t>(x) * static_cast<size_t>(src_ch) * bpc;
            uint8_t* dst = row_out + static_cast<size_t>(x) * static_cast<size_t>(bpp) * bpc;
            std::memcpy(dst, px, static_cast<size_t>(copy_ch) * bpc);
            if (!has_alpha) {
                write_sample(dst + static_cast<size_t>(color_ch) * bpc, out.format.depth, 1.0f);
            }
        }
    }
}

void adopt_rgba8(DecodedPicture& out, prisma::Rgba8Image&& img) {
    out = DecodedPicture{};
    out.width = img.width;
    out.height = img.height;
    out.dpi = img.dpi;
    out.format = {prisma::ColorMode::RGB, prisma::ChannelDepth::Int8};
    out.channels = 4;
    out.samples = std::move(img.samples);
}

bool decode_flat_image(const std::string& path, const std::string& ext, DecodedPicture& out) {
    std::string err;
#ifdef PRISMA_HAVE_TIFF
    if (ext == ".tif" || ext == ".tiff") {
        prisma::TiffImage tiff{};
        if (!prisma::decodeTiff(path.c_str(), tiff, err) || tiff.width <= 0 || tiff.height <= 0) return false;
        out = DecodedPicture{};
        out.width = tiff.width;
        out.height = tiff.height;
        out.dpi = tiff.dpi;
        out.format = {tiff.cmyk ? prisma::ColorMode::CMYK : prisma::ColorMode::RGB,
                      depth_from_codec(tiff.floating, tiff.bytesPerChannel)};
        out.channels = prisma::channelsOf(out.format.mode);
        const int src_ch = (tiff.cmyk ? 4 : 3) + (tiff.alpha ? 1 : 0);
        adopt_codec_samples(out, tiff.samples.data(), src_ch, tiff.bytesPerChannel, tiff.cmyk, tiff.alpha);
        out.profile = std::move(tiff.profile);
        return true;
    }
#endif

    auto bytes = read_file_bytes(path);
    if (bytes.empty()) return false;

#ifdef PRISMA_HAVE_PNG
    if (ext == ".png") {
        prisma::PngImage png{};
        if (!prisma::decodePng(bytes.data(), bytes.size(), png, err) || png.width <= 0 || png.height <= 0) return false;
        out = DecodedPicture{};
        out.width = png.width;
        out.height = png.height;
        out.dpi = png.dpi;
        out.format = {prisma::ColorMode::RGB, depth_from_codec(false, png.bytesPerChannel)};
        out.channels = 4;
        adopt_codec_samples(out, png.samples.data(), png.alpha ? 4 : 3, png.bytesPerChannel, false, png.alpha);
        out.profile = std::move(png.profile);
        return true;
    }
#endif
#ifdef PRISMA_HAVE_JPEG
    if (ext == ".jpg" || ext == ".jpeg" || ext == ".jpe" || ext == ".jfif") {
        prisma::JpegImage jpg{};
        if (!prisma::decodeJpeg(bytes.data(), bytes.size(), jpg, err) || jpg.width <= 0 || jpg.height <= 0) return false;
        out = DecodedPicture{};
        out.width = jpg.width;
        out.height = jpg.height;
        out.dpi = jpg.dpi;
        out.format = {jpg.cmyk ? prisma::ColorMode::CMYK : prisma::ColorMode::RGB, prisma::ChannelDepth::Int8};
        out.channels = prisma::channelsOf(out.format.mode);
        adopt_codec_samples(out, jpg.samples.data(), jpg.cmyk ? 4 : 3, 1, jpg.cmyk, false);
        out.profile = std::move(jpg.profile);
        return true;
    }
#endif
#ifdef PRISMA_HAVE_JXL
    if (ext == ".jxl") {
        prisma::JxlImage jxl{};
        if (!prisma::decodeJxl(bytes.data(), bytes.size(), jxl, err) || jxl.width <= 0 || jxl.height <= 0) return false;
        out = DecodedPicture{};
        out.width = jxl.width;
        out.height = jxl.height;
        out.format = {prisma::ColorMode::RGB, depth_from_codec(jxl.floating, jxl.bytesPerChannel)};
        out.channels = 4;
        adopt_codec_samples(out, jxl.samples.data(), jxl.alpha ? 4 : 3, jxl.bytesPerChannel, false, jxl.alpha);
        out.profile = std::move(jxl.profile);
        return true;
    }
#endif
#ifdef PRISMA_HAVE_WEBP
    if (ext == ".webp") {
        prisma::WebpImage wp{};
        if (!prisma::decodeWebp(bytes.data(), bytes.size(), wp, err) || wp.width <= 0 || wp.height <= 0) return false;
        out = DecodedPicture{};
        out.width = wp.width;
        out.height = wp.height;
        out.format = {prisma::ColorMode::RGB, prisma::ChannelDepth::Int8};
        out.channels = 4;
        adopt_codec_samples(out, wp.samples.data(), wp.alpha ? 4 : 3, 1, false, wp.alpha);
        out.profile = std::move(wp.profile);
        return true;
    }
#endif
    if (ext == ".bmp") {
        prisma::Rgba8Image img{};
        if (!prisma::decodeBmp(bytes.data(), bytes.size(), img, err) || img.width <= 0 || img.height <= 0) return false;
        adopt_rgba8(out, std::move(img));
        return true;
    }
    if (ext == ".gif") {
        prisma::Rgba8Image img{};
        if (!prisma::decodeGif(bytes.data(), bytes.size(), img, err) || img.width <= 0 || img.height <= 0) return false;
        adopt_rgba8(out, std::move(img));
        return true;
    }
    if (ext == ".ico" || ext == ".cur") {
        prisma::Rgba8Image img{};
        if (!prisma::decodeIco(bytes.data(), bytes.size(), img, err) || img.width <= 0 || img.height <= 0) return false;
        adopt_rgba8(out, std::move(img));
        return true;
    }
    if (ext == ".pbm" || ext == ".pgm" || ext == ".ppm" || ext == ".pnm") {
        prisma::Rgba8Image img{};
        if (!prisma::decodePnm(bytes.data(), bytes.size(), img, err) || img.width <= 0 || img.height <= 0) return false;
        adopt_rgba8(out, std::move(img));
        return true;
    }
    if (ext == ".xbm") {
        prisma::Rgba8Image img{};
        if (!prisma::decodeXbm(reinterpret_cast<const char*>(bytes.data()), bytes.size(), img, err) ||
            img.width <= 0 || img.height <= 0) return false;
        adopt_rgba8(out, std::move(img));
        return true;
    }
    if (ext == ".xpm") {
        prisma::Rgba8Image img{};
        if (!prisma::decodeXpm(reinterpret_cast<const char*>(bytes.data()), bytes.size(), img, err) ||
            img.width <= 0 || img.height <= 0) return false;
        adopt_rgba8(out, std::move(img));
        return true;
    }
    return false;
}

std::string utc_iso_now() {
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

prisma::Metadata build_export_metadata(const std::string& path, const ExportOptionsConfig& exp) {
    prisma::Metadata m{};
    if (!exp.store_metadata) return m;
    m.title = std::filesystem::path(path).stem().string();
    m.author = exp.author;
    m.copyright = exp.copyright;
    m.license = exp.license;
    m.software = "Prisma";
    m.date = utc_iso_now();
    return m;
}

struct FlatExportBuffer {
    int width = 0;
    int height = 0;
    double dpi = prisma::kDefaultDpi;
    prisma::ChannelDepth depth = prisma::ChannelDepth::Int8;
    std::vector<uint8_t> rgba_samples; // 4 channels (RGB + A) at `depth`
};

void flatten_document_rgb(const prisma::Document& doc, FlatExportBuffer& out) {
    const int w = doc.width();
    const int h = doc.height();
    const prisma::PixelFormat fmt = doc.pixelFormat();
    const size_t bpc = bytes_per_sample(fmt.depth);
    out = FlatExportBuffer{};
    out.width = w;
    out.height = h;
    out.dpi = doc.dpi();
    out.depth = fmt.depth;
    out.rgba_samples.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u * bpc, 0);

    const int tiles_x = (w + prisma::kTileSize - 1) / prisma::kTileSize;
    const int tiles_y = (h + prisma::kTileSize - 1) / prisma::kTileSize;
    doc.visitComposite([&](const auto& grid) {
        using Grid = std::decay_t<decltype(grid)>;
        using T = typename Grid::Channel;
        constexpr int BPP = Grid::kChannels;
        for (int ty = 0; ty < tiles_y; ++ty) {
            const int y0 = ty * prisma::kTileSize;
            const int y1 = std::min(h, y0 + prisma::kTileSize);
            for (int tx = 0; tx < tiles_x; ++tx) {
                const typename Grid::Tile* tile = grid.tile(tx, ty);
                if (!tile) continue;
                const int x0 = tx * prisma::kTileSize;
                const int x1 = std::min(w, x0 + prisma::kTileSize);
                for (int y = y0; y < y1; ++y) {
                    const T* src = tile->data() + Grid::tileOffset(x0, y);
                    uint8_t* dst = out.rgba_samples.data() +
                                   (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x0)) * 4u * bpc;
                    if constexpr (BPP == 4) {
                        std::memcpy(dst, src, static_cast<size_t>(x1 - x0) * 4u * bpc);
                    } else {
                        T* row = reinterpret_cast<T*>(dst);
                        for (int x = 0; x < x1 - x0; ++x) {
                            float ink[4];
                            for (int i = 0; i < 4; ++i) {
                                ink[i] = prisma::ChannelOps<T>::toFloat(src[x * 5 + i]);
                            }
                            float rgb[3];
                            prisma::cmykToRgb(ink, rgb);
                            for (int i = 0; i < 3; ++i) {
                                row[x * 4 + i] = prisma::ChannelOps<T>::fromFloat(std::clamp(rgb[i], 0.0f, 1.0f));
                            }
                            row[x * 4 + 3] = src[x * 5 + 4];
                        }
                    }
                }
            }
        }
    });
}

FlatExportBuffer convert_buffer_depth(const FlatExportBuffer& src, prisma::ChannelDepth target_depth) {
    if (src.depth == target_depth) return src;
    FlatExportBuffer out = src;
    out.depth = target_depth;
    const size_t sb = bytes_per_sample(src.depth);
    const size_t db = bytes_per_sample(target_depth);
    const size_t count = src.rgba_samples.size() / sb;
    out.rgba_samples.resize(count * db);
    for (size_t i = 0; i < count; ++i) {
        write_sample(out.rgba_samples.data() + i * db, target_depth,
                     sample_to_float(src.rgba_samples.data() + i * sb, src.depth));
    }
    return out;
}

void composite_buffer_over_matte(FlatExportBuffer& buf, uint32_t matte_rgba) {
    const size_t bpc = bytes_per_sample(buf.depth);
    const float fill[3] = {
        static_cast<float>(matte_rgba & 0xFFu) / 255.0f,
        static_cast<float>((matte_rgba >> 8) & 0xFFu) / 255.0f,
        static_cast<float>((matte_rgba >> 16) & 0xFFu) / 255.0f
    };
    const size_t pixels = static_cast<size_t>(buf.width) * static_cast<size_t>(buf.height);
    for (size_t i = 0; i < pixels; ++i) {
        uint8_t* p = buf.rgba_samples.data() + i * 4u * bpc;
        const float a = std::clamp(sample_to_float(p + 3u * bpc, buf.depth), 0.0f, 1.0f);
        if (a >= 1.0f) continue;
        const float inv = 1.0f - a;
        for (int c = 0; c < 3; ++c) {
            const float s = sample_to_float(p + static_cast<size_t>(c) * bpc, buf.depth);
            write_sample(p + static_cast<size_t>(c) * bpc, buf.depth, s * a + fill[c] * inv);
        }
        write_sample(p + 3u * bpc, buf.depth, 1.0f);
    }
}

std::vector<uint8_t> strip_alpha_bytes(const std::vector<uint8_t>& rgba, size_t bpc) {
    const size_t px_count = rgba.size() / (4u * bpc);
    std::vector<uint8_t> rgb(px_count * 3u * bpc);
    for (size_t i = 0; i < px_count; ++i) {
        std::memcpy(rgb.data() + i * 3u * bpc, rgba.data() + i * 4u * bpc, 3u * bpc);
    }
    return rgb;
}

bool extract_cmyk_samples(const prisma::Document& doc, prisma::ChannelDepth out_depth,
                          bool include_alpha, std::vector<uint8_t>& out) {
    const int w = doc.width();
    const int h = doc.height();
    const int ch = include_alpha ? 5 : 4;
    const size_t bpc = bytes_per_sample(out_depth);
    out.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * static_cast<size_t>(ch) * bpc, 0);
    bool ok = false;
    const int tiles_x = (w + prisma::kTileSize - 1) / prisma::kTileSize;
    const int tiles_y = (h + prisma::kTileSize - 1) / prisma::kTileSize;
    doc.visitComposite([&](const auto& grid) {
        using Grid = std::decay_t<decltype(grid)>;
        using T = typename Grid::Channel;
        if constexpr (Grid::kChannels == 5) {
            ok = true;
            for (int ty = 0; ty < tiles_y; ++ty) {
                const int y0 = ty * prisma::kTileSize;
                const int y1 = std::min(h, y0 + prisma::kTileSize);
                for (int tx = 0; tx < tiles_x; ++tx) {
                    const typename Grid::Tile* tile = grid.tile(tx, ty);
                    if (!tile) continue;
                    const int x0 = tx * prisma::kTileSize;
                    const int x1 = std::min(w, x0 + prisma::kTileSize);
                    for (int y = y0; y < y1; ++y) {
                        const T* src = tile->data() + Grid::tileOffset(x0, y);
                        for (int x = 0; x < x1 - x0; ++x) {
                            uint8_t* dst = out.data() +
                                           (static_cast<size_t>(y) * static_cast<size_t>(w) +
                                            static_cast<size_t>(x0 + x)) * static_cast<size_t>(ch) * bpc;
                            for (int c = 0; c < ch; ++c) {
                                write_sample(dst + static_cast<size_t>(c) * bpc, out_depth,
                                             prisma::ChannelOps<T>::toFloat(src[x * 5 + c]));
                            }
                        }
                    }
                }
            }
        }
    });
    return ok;
}

} // namespace

bool is_supported_brush_extension_io(std::string_view path) {
    const std::string ext = lower_ext(path);
    return ext == ".sut" || ext == ".abr";
}

bool is_supported_image_extension_io(std::string_view path) {
    const std::string ext = lower_ext(path);
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".jpe" || ext == ".jfif" ||
           ext == ".bmp" || ext == ".gif" || ext == ".tif" || ext == ".tiff" ||
#ifdef PRISMA_HAVE_JXL
           ext == ".jxl" ||
#endif
#ifdef PRISMA_HAVE_WEBP
           ext == ".webp" ||
#endif
           ext == ".ico" || ext == ".cur" ||
           ext == ".pbm" || ext == ".pgm" || ext == ".ppm" || ext == ".pnm" ||
           ext == ".xbm" || ext == ".xpm" ||
           ext == ".psd" || ext == ".psb" || ext == ".clip" || ext == ".prisma";
}

bool is_in_place_writable_path(std::string_view path) {
    if (path.empty()) return false;
    const std::string ext = lower_ext(path);
    return ext == ".prisma" || ext == ".psd" ||
           ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
           ext == ".tif" || ext == ".tiff" ||
#ifdef PRISMA_HAVE_JXL
           ext == ".jxl" ||
#endif
#ifdef PRISMA_HAVE_WEBP
           ext == ".webp" ||
#endif
           ext == ".bmp" || ext == ".ico" || ext == ".cur" ||
           ext == ".pbm" || ext == ".pgm" || ext == ".ppm" ||
           ext == ".xbm" || ext == ".xpm";
}

const char* export_format_label(int format_index) {
    static constexpr const char* kLabels[] = {
        "PNG", "JPEG", "TIFF", "JXL", "BMP", "ICO", "PPM", "XBM", "XPM", "PSD", "PRISMA", "WEBP"
    };
    return kLabels[std::clamp(format_index, 0, 11)];
}

const char* export_format_default_ext(int format_index) {
    static constexpr const char* kExts[] = {
        ".png", ".jpg", ".tif", ".jxl", ".bmp", ".ico", ".ppm", ".xbm", ".xpm", ".psd", ".prisma", ".webp"
    };
    return kExts[std::clamp(format_index, 0, 11)];
}

bool export_format_carries_alpha(int format_index) {
    const int fi = std::clamp(format_index, 0, 11);
    return !(fi == 1 || fi == 6 || fi == 7); // JPEG, PPM, XBM lack alpha
}

std::string export_conversion_notice(const prisma::Document& doc, int format_index,
                                     const ExportOptionsConfig& exp) {
    const int fi = std::clamp(format_index, 0, 11);
    if (fi == 10) {
        return "Native .prisma project: preserves all layers, masks, folders, color space, and full bit depth.";
    }
    const prisma::PixelFormat pf = doc.pixelFormat();
    if (fi == 9) {
        if (exp.force_8bit && pf.depth != prisma::ChannelDepth::Int8) {
            return "PSD export will quantize layers to 8-bit integer per channel.";
        }
        return "Layered Photoshop (.psd) export preserving folders and blend modes.";
    }

    const bool keeps_cmyk = (fi == 1 || fi == 2); // JPEG, TIFF
    const bool keeps_int16 = (fi == 0 || fi == 2 || fi == 3); // PNG, TIFF, JXL
    const bool keeps_float = (fi == 2 || fi == 3); // TIFF, JXL

    std::string notes;
    if (pf.mode == prisma::ColorMode::CMYK && !keeps_cmyk) {
        notes += "CMYK inks will be converted to RGB. ";
    }
    if (exp.force_8bit && pf.depth != prisma::ChannelDepth::Int8) {
        notes += "Channels will be converted to 8-bit integer (Force 8-bit active).";
    } else if (is_floating_depth(pf.depth) && !keeps_float) {
        notes += keeps_int16 ? "Floating-point channels will be quantized to 16-bit integer."
                             : "Floating-point channels will be quantized to 8-bit integer.";
    } else if (pf.depth == prisma::ChannelDepth::Int16 && !keeps_int16) {
        notes += "16-bit channels will be quantized to 8-bit integer.";
    }
    return notes;
}

std::unique_ptr<DocumentTab> open_document_file(uint64_t id, const std::string& path) {
    namespace fs = std::filesystem;
    const std::string ext = lower_ext(path);

    auto tab = std::make_unique<DocumentTab>();
    tab->id = id;
    tab->file_path = path;
    tab->title = fs::path(path).filename().string();

    if (ext == ".prisma") {
        std::string err;
        if (!prisma::loadDocumentFile(tab->doc, path, err)) return nullptr;
    } else if (ext == ".psd" || ext == ".psb") {
        std::string err;
        if (!prisma::PsdReader::readIntoDocument(path, tab->doc, err)) return nullptr;
    } else if (ext == ".clip") {
        prisma::ClipImport clip{};
        std::string err;
        if (!prisma::ClipReader::read(path, clip, err) || clip.width <= 0 || clip.height <= 0) return nullptr;
        tab->doc.reset(clip.width, clip.height, prisma::PixelFormat{},
                       clip.resolution > 0.0 ? clip.resolution : prisma::kDefaultDpi);
        tab->doc.layers().clear();

        std::vector<uint64_t> assigned_ids(clip.layers.size(), 0);
        for (size_t i = 0; i < clip.layers.size(); ++i) {
            const auto& cl = clip.layers[i];
            prisma::Layer layer;
            layer.name = cl.name.empty() ? (cl.kind == prisma::LayerKind::Folder ? "Folder" : "Layer") : cl.name;
            layer.visible = cl.visible;
            layer.opacity = cl.opacity;
            layer.blend = cl.blend;
            layer.clipped = cl.clipped;
            layer.kind = cl.kind;
            layer.support = cl.support;
            layer.supportNote = cl.note;
            layer.sourceType = static_cast<uint16_t>(cl.type);
            prisma::Layer& added = tab->doc.appendLayer(std::move(layer));
            assigned_ids[i] = added.id;
            if (!cl.image.empty() && cl.image.width > 0 && cl.image.height > 0) {
                write_rgba8_to_layer(added, cl.originX, cl.originY,
                                     cl.image.width, cl.image.height, cl.image.rgba.data(), 4);
            }
        }
        for (size_t i = 0; i < clip.layers.size() && i < tab->doc.layers().size(); ++i) {
            const int p_idx = clip.layers[i].parentIndex;
            if (p_idx >= 0 && static_cast<size_t>(p_idx) < assigned_ids.size()) {
                tab->doc.layers()[i].parentId = assigned_ids[static_cast<size_t>(p_idx)];
            }
        }
        if (tab->doc.count() == 0) tab->doc.addLayer("Background", 0);
        tab->doc.setActiveIndex(tab->doc.count() - 1);
    } else {
        DecodedPicture pic{};
        if (!decode_flat_image(path, ext, pic) || pic.width <= 0 || pic.height <= 0) return nullptr;
        const double dpi = pic.dpi > 0.0 ? pic.dpi : prisma::kDefaultDpi;
        tab->doc.reset(pic.width, pic.height, pic.format, dpi);
        if (tab->doc.count() == 0) tab->doc.addLayer("Background", 0);
        prisma::Layer& bottom = tab->doc.layers().front();
        bottom.name = "Background";

        const size_t bpc = bytes_per_sample(pic.format.depth);
        const int ch = prisma::channelsOf(pic.format.mode);
        const int tiles_x = (pic.width + prisma::kTileSize - 1) / prisma::kTileSize;
        const int tiles_y = (pic.height + prisma::kTileSize - 1) / prisma::kTileSize;
        std::visit(
            [&](auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                using T = typename Grid::Channel;
                constexpr int BPP = Grid::kChannels;
                if (sizeof(T) != bpc || BPP != ch) return;
                for (int ty = 0; ty < tiles_y; ++ty) {
                    const int y0 = ty * prisma::kTileSize;
                    const int y1 = std::min(pic.height, y0 + prisma::kTileSize);
                    for (int tx = 0; tx < tiles_x; ++tx) {
                        const int x0 = tx * prisma::kTileSize;
                        const int x1 = std::min(pic.width, x0 + prisma::kTileSize);
                        T* tile = grid.ensureTile(tx, ty).data();
                        for (int y = y0; y < y1; ++y) {
                            const uint8_t* src = pic.samples.data() +
                                                 (static_cast<size_t>(y) * static_cast<size_t>(pic.width) +
                                                  static_cast<size_t>(x0)) * static_cast<size_t>(ch) * bpc;
                            std::memcpy(tile + Grid::tileOffset(x0, y), src,
                                        static_cast<size_t>(x1 - x0) * static_cast<size_t>(ch) * bpc);
                        }
                    }
                }
            },
            bottom.pixels.data());
        tab->doc.setActiveIndex(0);
#ifdef PRISMA_HAVE_LCMS
        std::string icc_err;
        prisma::ColorSpace space;
        if (!pic.profile.empty() && prisma::colorSpaceFromProfile(pic.profile, space, icc_err)) {
            tab->doc.setColorSpace(std::move(space));
        } else if (pic.format.mode == prisma::ColorMode::RGB) {
            tab->doc.setColorSpace(prisma::wellKnownSpace(prisma::WellKnownSpace::SRgb));
        }
#endif
    }

    tab->doc.clearHistory();
    tab->doc.markSaved();
    tab->doc.markAllDirty();
    tab->needs_full_upload = true;
    return tab;
}

bool export_document_file(DocumentTab& tab, const std::string& path, const ExportOptionsConfig& exp) {
    const std::string ext = lower_ext(path);

    tab.doc.syncAllGpuLayersToHost();
    tab.doc.ensureHostComposite();
    tab.doc.recomposite();

    std::string err;
    if (ext == ".prisma") {
        if (prisma::saveDocumentFile(tab.doc, path, err)) {
            tab.file_path = path;
            tab.title = std::filesystem::path(path).filename().string();
            tab.doc.markSaved();
            return true;
        }
        return false;
    }
    if (ext == ".psd") {
        if (prisma::PsdWriter::write(tab.doc, path, exp.force_8bit, err)) {
            tab.file_path = path;
            tab.title = std::filesystem::path(path).filename().string();
            tab.doc.markSaved();
            return true;
        }
        return false;
    }

    const prisma::PixelFormat doc_fmt = tab.doc.pixelFormat();
    const bool is_png  = (ext == ".png");
    const bool is_jpeg = (ext == ".jpg" || ext == ".jpeg");
    const bool is_tiff = (ext == ".tif" || ext == ".tiff");
    const bool is_jxl  = (ext == ".jxl");
    const bool is_webp = (ext == ".webp");
    const bool carries_alpha = !(is_jpeg || ext == ".pbm" || ext == ".pgm" || ext == ".ppm" || ext == ".xbm");
    const bool keep_alpha = exp.keep_alpha && carries_alpha;

    const bool keeps_int16 = (is_png || is_tiff || is_jxl);
    const bool keeps_float = (is_tiff || is_jxl);

    prisma::ChannelDepth target_depth = prisma::ChannelDepth::Int8;
    if (!exp.force_8bit) {
        if (doc_fmt.depth == prisma::ChannelDepth::Int16 && keeps_int16) {
            target_depth = prisma::ChannelDepth::Int16;
        } else if (is_floating_depth(doc_fmt.depth) && keeps_float) {
            target_depth = doc_fmt.depth;
        } else if (is_floating_depth(doc_fmt.depth) && keeps_int16) {
            target_depth = prisma::ChannelDepth::Int16;
        }
    }

    FlatExportBuffer flat{};
    flatten_document_rgb(tab.doc, flat);
    flat = convert_buffer_depth(flat, target_depth);
    if (!keep_alpha) {
        composite_buffer_over_matte(flat, exp.alpha_fill_rgba);
    }

    std::vector<uint8_t> icc_profile;
#ifdef PRISMA_HAVE_LCMS
    bool converted_srgb = false;
    if (exp.convert_to_srgb && doc_fmt.mode != prisma::ColorMode::CMYK) {
        const auto& from = tab.doc.colorSpace();
        const auto& srgb = prisma::wellKnownSpace(prisma::WellKnownSpace::SRgb);
        if (!from.profile.empty() && from.profile != srgb.profile) {
            const size_t bpc = bytes_per_sample(flat.depth);
            const prisma::SampleFormat sf{3, static_cast<int>(bpc), is_floating_depth(flat.depth), true};
            const auto& xf = prisma::colorTransform(from, srgb, sf, sf, prisma::ColorIntent::Relative, true);
            if (xf.valid() && !xf.identity()) {
                const size_t row_bytes = static_cast<size_t>(flat.width) * 4u * bpc;
                for (int y = 0; y < flat.height; ++y) {
                    xf.apply(flat.rgba_samples.data() + static_cast<size_t>(y) * row_bytes,
                             flat.rgba_samples.data() + static_cast<size_t>(y) * row_bytes,
                             static_cast<size_t>(flat.width));
                }
                converted_srgb = true;
            }
        }
    }
    if (exp.embed_profile) {
        icc_profile = converted_srgb
            ? prisma::wellKnownSpace(prisma::WellKnownSpace::SRgb).profile
            : tab.doc.colorSpace().profile;
    }
#endif

    const size_t bpc = bytes_per_sample(flat.depth);
    const prisma::Metadata meta = build_export_metadata(path, exp);

#ifdef PRISMA_HAVE_JPEG
    if (is_jpeg) {
        prisma::JpegImage img{};
        img.width = flat.width;
        img.height = flat.height;
        img.dpi = flat.dpi;
        if (doc_fmt.mode == prisma::ColorMode::CMYK && !exp.convert_to_srgb) {
            std::vector<uint8_t> inks;
            if (!extract_cmyk_samples(tab.doc, prisma::ChannelDepth::Int8, false, inks)) return false;
            img.cmyk = true;
            img.samples = std::move(inks);
        } else {
            img.cmyk = false;
            img.samples = strip_alpha_bytes(flat.rgba_samples, 1);
        }
        prisma::JpegOptions opts{};
        opts.quality = std::clamp(exp.jpeg_quality, 10, 100);
        opts.progressive = exp.jpeg_progressive;
        opts.optimized = exp.jpeg_optimized;
        opts.subsampling = (exp.jpeg_subsampling == 0) ? prisma::JpegSubsampling::Full
                         : (exp.jpeg_subsampling == 1) ? prisma::JpegSubsampling::Half
                                                       : prisma::JpegSubsampling::Quarter;
        opts.dpi = img.dpi;
        opts.profile = icc_profile;
        opts.metadata = meta;
        auto bytes = prisma::encodeJpeg(img, opts, err);
        return !bytes.empty() && write_file_bytes(path, bytes);
    }
#endif
#ifdef PRISMA_HAVE_TIFF
    if (is_tiff) {
        prisma::TiffImage img{};
        img.width = flat.width;
        img.height = flat.height;
        img.bytesPerChannel = static_cast<int>(bpc);
        img.floating = is_floating_depth(flat.depth);
        img.alpha = keep_alpha;
        img.dpi = flat.dpi;
        img.profile = icc_profile;
        img.metadata = meta;
        if (doc_fmt.mode == prisma::ColorMode::CMYK && !exp.convert_to_srgb) {
            std::vector<uint8_t> inks;
            if (!extract_cmyk_samples(tab.doc, flat.depth, keep_alpha, inks)) return false;
            img.cmyk = true;
            img.samples = std::move(inks);
        } else {
            img.cmyk = false;
            img.samples = keep_alpha ? flat.rgba_samples : strip_alpha_bytes(flat.rgba_samples, bpc);
        }
        const auto comp = (exp.tiff_compression == 0) ? prisma::TiffCompression::None
                        : (exp.tiff_compression == 2) ? prisma::TiffCompression::PackBits
                                                      : prisma::TiffCompression::Lzw;
        return prisma::encodeTiff(path.c_str(), img, comp, err);
    }
#endif
#ifdef PRISMA_HAVE_JXL
    if (is_jxl) {
        prisma::JxlImage img{};
        img.width = flat.width;
        img.height = flat.height;
        img.bytesPerChannel = static_cast<int>(bpc);
        img.floating = is_floating_depth(flat.depth);
        img.alpha = keep_alpha;
        img.samples = keep_alpha ? flat.rgba_samples : strip_alpha_bytes(flat.rgba_samples, bpc);
        img.profile = icc_profile;
        auto bytes = prisma::encodeJxlLossless(img, err);
        return !bytes.empty() && write_file_bytes(path, bytes);
    }
#endif
#ifdef PRISMA_HAVE_WEBP
    if (is_webp) {
        FlatExportBuffer b8 = convert_buffer_depth(flat, prisma::ChannelDepth::Int8);
        prisma::WebpImage img{};
        img.width = b8.width;
        img.height = b8.height;
        img.alpha = keep_alpha;
        img.samples = keep_alpha ? std::move(b8.rgba_samples) : strip_alpha_bytes(b8.rgba_samples, 1);
        prisma::WebpOptions opts{};
        opts.quality = std::clamp(exp.webp_quality, 10, 100);
        opts.lossless = exp.webp_lossless;
        opts.profile = icc_profile;
        opts.metadata = meta;
        auto bytes = prisma::encodeWebp(img, opts, err);
        return !bytes.empty() && write_file_bytes(path, bytes);
    }
#endif

    auto make_rgba8 = [&]() {
        FlatExportBuffer b8 = convert_buffer_depth(flat, prisma::ChannelDepth::Int8);
        prisma::Rgba8Image r{};
        r.width = b8.width;
        r.height = b8.height;
        r.alpha = keep_alpha;
        r.dpi = b8.dpi;
        r.samples = std::move(b8.rgba_samples);
        return r;
    };

    if (ext == ".bmp") {
        auto bytes = prisma::encodeBmp(make_rgba8(), err);
        return !bytes.empty() && write_file_bytes(path, bytes);
    }
    if (ext == ".ico" || ext == ".cur") {
        auto bytes = prisma::encodeIco(make_rgba8(), ext == ".cur", err);
        return !bytes.empty() && write_file_bytes(path, bytes);
    }
    if (ext == ".pbm" || ext == ".pgm" || ext == ".ppm") {
        const auto kind = (ext == ".pbm") ? prisma::PnmKind::Pbm
                        : (ext == ".pgm") ? prisma::PnmKind::Pgm
                                          : prisma::PnmKind::Ppm;
        auto bytes = prisma::encodePnm(make_rgba8(), kind, err);
        return !bytes.empty() && write_file_bytes(path, bytes);
    }
    if (ext == ".xbm") {
        const std::string stem = std::filesystem::path(path).stem().string();
        auto bytes = prisma::encodeXbm(make_rgba8(), stem.c_str(), err);
        return !bytes.empty() && write_file_bytes(path, bytes);
    }
    if (ext == ".xpm") {
        const std::string stem = std::filesystem::path(path).stem().string();
        auto bytes = prisma::encodeXpm(make_rgba8(), stem.c_str(), err);
        return !bytes.empty() && write_file_bytes(path, bytes);
    }

#ifdef PRISMA_HAVE_PNG
    prisma::PngImage img{};
    img.width = flat.width;
    img.height = flat.height;
    img.bytesPerChannel = static_cast<int>(bpc);
    img.alpha = keep_alpha;
    img.dpi = flat.dpi;
    img.samples = keep_alpha ? flat.rgba_samples : strip_alpha_bytes(flat.rgba_samples, bpc);
    prisma::PngOptions opts{};
    opts.compression = std::clamp(exp.png_compression, 0, 9);
    opts.interlaced = exp.png_interlaced;
    opts.indexed = exp.png_indexed && (bpc == 1);
    opts.dpi = flat.dpi;
    opts.profile = icc_profile;
    opts.metadata = meta;
    auto bytes = prisma::encodePng(img, opts, err);
    return !bytes.empty() && write_file_bytes(path, bytes);
#else
    return false;
#endif
}

bool import_sut_brush(const std::string& path, BrushPreset& out, std::string& err) {
    prisma::SutBrush sut{};
    if (!prisma::readSutFile(path, sut, err)) return false;
    prisma::SutMapped mapped = prisma::sutMapBrush(sut);

    out = BrushPreset{};
    out.name = sut.name.empty() ? std::filesystem::path(path).stem().string() : sut.name;
    out.folder_id = mapped.erase ? "eraser" : "";
    out.is_builtin = false;
    out.size_px = std::clamp(mapped.brush.size, 1.0f, 400.0f);
    out.opacity = std::clamp(mapped.brush.opacity, 0.01f, 1.0f);
    out.flow = std::clamp(mapped.brush.flow, 0.01f, 1.0f);
    out.hardness = std::clamp(mapped.brush.hardness, 0.0f, 1.0f);
    out.spacing = std::clamp(mapped.brush.spacing, 0.02f, 2.0f);
    out.angle = mapped.brush.angle;
    // The dab's shape and the terms that shape the paint per dab: thickness and its
    // direction, the interval-driven flow, and the stabilizer level.
    out.thickness = std::clamp(mapped.brush.thickness, 0.05f, 1.0f);
    out.thickness_direction = std::clamp(mapped.brush.thicknessDirection, 0, 1);
    out.adjust_density_by_gap = mapped.brush.adjustDensityByGap;
    out.stabilizer = std::clamp(sut.flickerReduction, 0, 15);
    out.blend_pattern_by_darken = mapped.brush.blendTipsByDarken;
    out.antialias = std::clamp(mapped.brush.antialias, 0, 3);
    out.blend_mode = mapped.brush.blend;
    // The watercolor model travels whole: the mode, the paint load, the density of the
    // mixture and how far it drags color. A brush that has it off keeps the plain deposit.
    out.color_mixing = mapped.brush.colorMixing;
    out.color_mixing_mode = mapped.brush.colorMixingMode;
    out.amount_of_paint = mapped.brush.amountOfPaint;
    out.density_of_paint = mapped.brush.densityOfPaint;
    out.color_stretch = mapped.brush.colorStretch;
    out.perceptual_mixing = mapped.brush.perceptualMixing;
    out.lms_linearity = mapped.brush.lmsLinearity;
    out.blur = mapped.brush.blur;
    out.blur_link_size = mapped.brush.blurLinkSize;
    out.is_eraser = mapped.erase;
    out.visibility = mapped.erase ? SubToolVisibility::eraser_default() : SubToolVisibility::brush_default();

    out.texture_scale = std::clamp(mapped.brush.textureScale, 0.1f, 8.0f);
    out.texture_angle = mapped.brush.textureAngle;
    out.texture_depth = std::clamp(mapped.brush.textureDepth, 0.0f, 1.0f);
    out.texture_mode = std::clamp(sut.textureComposite, 0, 9);
    out.texture_apply_per_plot = sut.textureForPlot;
    out.texture_invert = sut.textureInvert;
    out.texture_emphasize_density = sut.textureEmphasize;
    out.texture_brightness = std::clamp(static_cast<float>(sut.textureBrightness) * 0.01f, -1.0f, 1.0f);
    out.texture_contrast = std::clamp(static_cast<float>(sut.textureContrast) * 0.01f, -1.0f, 1.0f);
    out.flip_horizontal = mapped.brush.flipHorizontal;
    out.flip_vertical = mapped.brush.flipVertical;
    out.pattern_order = mapped.brush.patternOrder;
    out.ribbon = mapped.brush.ribbon;

    out.spraying_enabled = mapped.brush.sprayingEnabled;
    out.particle_size = std::clamp(mapped.brush.particleSize, 1.0f, 120.0f);
    out.particle_size_link_brush = mapped.brush.particleSizeLinkBrush;
    out.particle_density = std::clamp(mapped.brush.particleDensity, 1, 12);
    out.spray_deviation = std::clamp(mapped.brush.sprayDeviation, 0.0f, 1.0f);
    out.particle_direction_random = mapped.brush.particleDirectionRandom;

    out.watercolor_edge = mapped.brush.watercolorEdge;
    out.watercolor_range = std::clamp(mapped.brush.watercolorRange, 1.0f, 16.0f);
    out.watercolor_opacity = std::clamp(mapped.brush.watercolorOpacity, 0.0f, 1.0f);
    out.watercolor_darkness = std::clamp(mapped.brush.watercolorDarkness, 0.0f, 1.0f);

    out.dual_brush_enabled = mapped.brush.dualBrushEnabled;
    out.dual_brush_mode = std::clamp(mapped.brush.dualBrushMode, 0, 4);
    out.dual_link_main_size = mapped.brush.dualLinkMainSize;
    out.dual_brush_size = std::clamp(mapped.brush.dualBrushSize, 2.0f, 400.0f);
    out.dual_hardness = std::clamp(mapped.brush.dualHardness, 0.0f, 1.0f);
    out.dual_thickness = std::clamp(mapped.brush.dualThickness, 0.05f, 1.0f);
    out.dual_angle = mapped.brush.dualAngle;
    out.dual_spacing = std::clamp(mapped.brush.dualSpacing, 0.02f, 2.0f);

    out.start_end_target = std::clamp(mapped.brush.startEndTarget, 0, 3);
    out.start_end_type = std::clamp(mapped.brush.startEndType, 0, 2);
    out.start_enabled = mapped.brush.startEnabled;
    out.start_length = std::clamp(mapped.brush.startLength, 0.0f, 400.0f);
    out.start_ratio = std::clamp(mapped.brush.startRatio, 0.0f, 1.0f);
    out.end_enabled = mapped.brush.endEnabled;
    out.end_length = std::clamp(mapped.brush.endLength, 0.0f, 400.0f);
    out.end_ratio = std::clamp(mapped.brush.endRatio, 0.0f, 1.0f);
    out.start_end_by_speed = mapped.brush.startEndBySpeed;
    out.start_end_size_min = std::clamp(mapped.brush.startEndSizeMin, 0.0f, 1.0f);
    out.start_end_flow_min = std::clamp(mapped.brush.startEndFlowMin, 0.0f, 1.0f);

    if (sut.changePatternColor) {
        out.color_jitter_per_dab = true;
        out.jitter_hue = std::clamp(sut.hueChange, 0.0f, 1.0f);
        out.jitter_sat = std::clamp(sut.saturationChange, 0.0f, 1.0f);
        out.jitter_lum = std::clamp(sut.valueChange, 0.0f, 1.0f);
        out.jitter_sub = std::clamp(sut.subColorMix, 0.0f, 1.0f);
    }
    if (sut.changeStrokeColor) {
        out.color_jitter_per_stroke = true;
        out.stroke_jitter_hue = std::clamp(sut.strokeHueChange, 0.0f, 1.0f);
        out.stroke_jitter_sat = std::clamp(sut.strokeSaturationChange, 0.0f, 1.0f);
        out.stroke_jitter_lum = std::clamp(sut.strokeValueChange, 0.0f, 1.0f);
        out.stroke_jitter_sub = std::clamp(sut.strokeSubColorMix, 0.0f, 1.0f);
    }

    auto curve_span_min = [](const prisma::Curve& c) -> float {
        if (c.points().empty()) return 0.0f;
        return std::clamp(c.points().front().y, 0.0f, 1.0f);
    };

    if (const auto* dyn = sut.dynamics.find(prisma::DynParam::Size, prisma::Sensor::Pressure)) {
        out.pressure_size = true;
        out.pressure_size_min = 0.0f;
        out.pressure_size_curve = dyn->curve;
    } else {
        out.pressure_size = false;
    }
    if (const auto* ssz = sut.dynamics.find(prisma::DynParam::Size, prisma::Sensor::Speed)) {
        out.speed_size = true;
        out.speed_size_min = ssz->curve.points().empty()
                                 ? 0.35f
                                 : std::clamp(ssz->curve.points().back().y, 0.0f, 1.0f);
    } else {
        out.speed_size = false;
    }
    out.tilt_size = (sut.dynamics.find(prisma::DynParam::Size, prisma::Sensor::TiltX) != nullptr) ||
                    (sut.dynamics.find(prisma::DynParam::Size, prisma::Sensor::TiltY) != nullptr);
    if (const auto* rsz = sut.dynamics.find(prisma::DynParam::Size, prisma::Sensor::Random)) {
        out.size_jitter = std::clamp(1.0f - curve_span_min(rsz->curve), 0.0f, 1.0f);
    }

    if (const auto* dop = sut.dynamics.find(prisma::DynParam::Opacity, prisma::Sensor::Pressure)) {
        out.pressure_opacity = true;
        out.pressure_opacity_min = 0.0f;
        out.pressure_opacity_curve = dop->curve;
    }
    if (const auto* sop = sut.dynamics.find(prisma::DynParam::Opacity, prisma::Sensor::Speed)) {
        out.speed_opacity = true;
        out.speed_opacity_min = sop->curve.points().empty()
                                    ? 0.40f
                                    : std::clamp(sop->curve.points().back().y, 0.0f, 1.0f);
    } else {
        out.speed_opacity = false;
    }
    // The mixture's own response to the pen, when the file shapes it: a curve that comes to
    // the same value everywhere is a record left behind, not a shaping, and storing it would
    // add a dynamic that does nothing and a key to every preset.
    const auto curve_varies = [](const prisma::Curve& c) {
        if (c.points().size() < 2) return false;
        float lo = c.points().front().y, hi = lo;
        for (const prisma::CurvePoint& pt : c.points()) {
            lo = std::min(lo, pt.y);
            hi = std::max(hi, pt.y);
        }
        return hi - lo > 1e-4f;
    };
    if (const auto* dmc =
            sut.dynamics.find(prisma::DynParam::AmountOfPaint, prisma::Sensor::Pressure)) {
        if (curve_varies(dmc->curve)) out.pressure_mix_color_curve = dmc->curve;
    }
    if (const auto* dma =
            sut.dynamics.find(prisma::DynParam::DensityOfPaint, prisma::Sensor::Pressure)) {
        if (curve_varies(dma->curve)) out.pressure_mix_alpha_curve = dma->curve;
    }
    if (const auto* dmb = sut.dynamics.find(prisma::DynParam::Blur, prisma::Sensor::Pressure)) {
        if (curve_varies(dmb->curve)) out.pressure_mix_blur_curve = dmb->curve;
    }
    if (const auto* dtx =
            sut.dynamics.find(prisma::DynParam::TextureDepth, prisma::Sensor::Pressure)) {
        if (curve_varies(dtx->curve)) out.pressure_texture_curve = dtx->curve;
    }
    if (const auto* dso =
            sut.dynamics.find(prisma::DynParam::StrokeOpacity, prisma::Sensor::Pressure)) {
        if (curve_varies(dso->curve)) out.pressure_stroke_opacity_curve = dso->curve;
    }
    if (const auto* div =
            sut.dynamics.find(prisma::DynParam::Interval, prisma::Sensor::Pressure)) {
        if (curve_varies(div->curve)) out.pressure_interval_curve = div->curve;
    }
    if (const auto* dth =
            sut.dynamics.find(prisma::DynParam::Thickness, prisma::Sensor::Pressure)) {
        if (curve_varies(dth->curve)) out.pressure_thickness_curve = dth->curve;
    }
    if (const auto* rop = sut.dynamics.find(prisma::DynParam::Opacity, prisma::Sensor::Random)) {
        out.opacity_jitter = std::clamp(1.0f - curve_span_min(rop->curve), 0.0f, 1.0f);
    }

    out.angle_follow_direction = sut.dynamics.find(prisma::DynParam::Angle, prisma::Sensor::Direction) != nullptr;
    // The tip's spin flags: bit 0x40 makes it follow the stroke's direction, bit 0x80 adds
    // a random turn over a span of BrushRotationRandomScale.
    if ((sut.rotationEffector & 0x40) != 0) out.angle_follow_direction = true;
    if ((sut.rotationEffector & 0x80) != 0 && sut.rotationRandomScale > 0.0f)
        out.rotation_random = sut.rotationRandomScale;
    out.angle_tilt = (sut.dynamics.find(prisma::DynParam::Angle, prisma::Sensor::TiltX) != nullptr) ||
                     (sut.dynamics.find(prisma::DynParam::Angle, prisma::Sensor::TiltY) != nullptr);
    if (const auto* rang = sut.dynamics.find(prisma::DynParam::Angle, prisma::Sensor::Random)) {
        const float hi = rang->curve.points().empty() ? 0.0f : rang->curve.points().back().y;
        out.angle_jitter = std::clamp(hi, 0.0f, 1.0f);
    }

    out.pressure_scatter = sut.dynamics.find(prisma::DynParam::Scatter, prisma::Sensor::Pressure) != nullptr;
    if (const auto* rsc = sut.dynamics.find(prisma::DynParam::Scatter, prisma::Sensor::Random)) {
        const float hi = rsc->curve.points().empty() ? 0.0f : rsc->curve.points().back().y;
        out.scatter_jitter = std::clamp(hi, 0.0f, 1.0f);
        if (out.scatter <= 0.0f && out.scatter_jitter > 0.01f) out.scatter = out.scatter_jitter;
    }

    const auto loadTextureLevels = [&](const uint8_t* samples, int width, int height, bool hasAlpha) {
        const int ch = hasAlpha ? 4 : 3;
        out.texture.width = width;
        out.texture.height = height;
        out.texture.level.resize(static_cast<size_t>(width) * static_cast<size_t>(height));
        uint8_t lumaLo = 255u, lumaHi = 0u;
        uint8_t alphaLo = 255u, alphaHi = 0u;
        for (int i = 0; i < width * height; ++i) {
            const uint8_t* p = samples + static_cast<size_t>(i) * ch;
            if (hasAlpha) {
                const uint8_t a = p[3];
                alphaLo = std::min(alphaLo, a);
                alphaHi = std::max(alphaHi, a);
                if (a == 0u) continue;
            }
            const uint8_t luma = static_cast<uint8_t>((77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8);
            lumaLo = std::min(lumaLo, luma);
            lumaHi = std::max(lumaHi, luma);
        }
        const bool alphaPattern = hasAlpha && alphaHi != alphaLo && lumaHi <= lumaLo;
        for (int i = 0; i < width * height; ++i) {
            const uint8_t* p = samples + static_cast<size_t>(i) * ch;
            const uint8_t luma = static_cast<uint8_t>((77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8);
            const uint8_t pattern = alphaPattern ? p[3] : luma;
            out.texture.level[static_cast<size_t>(i)] = static_cast<uint8_t>(255u - pattern);
        }
        if (out.texture.valid()) out.texture_id = "custom:sut";
    };

    const auto decodeTipSlot = [&](size_t idx, prisma::TipMask& dst) -> bool {
        if (idx < sut.tipImages.size() && sut.tipImages[idx].valid()) {
            const auto& raw = sut.tipImages[idx];
            dst.width = raw.width;
            dst.height = raw.height;
            dst.alpha.resize(static_cast<size_t>(raw.width) * static_cast<size_t>(raw.height));
            for (int i = 0; i < raw.width * raw.height; ++i) {
                dst.alpha[static_cast<size_t>(i)] = raw.rgba[static_cast<size_t>(i) * 4u + 3u];
            }
            dst.invalidateMips();
            return dst.valid();
        }
#ifdef PRISMA_HAVE_PNG
        if (idx < sut.tipPngs.size() && !sut.tipPngs[idx].empty()) {
            prisma::PngImage img{};
            std::string png_err;
            if (prisma::decodePng(sut.tipPngs[idx].data(), sut.tipPngs[idx].size(), img, png_err) &&
                img.width > 0 && img.height > 0 && img.bytesPerChannel == 1) {
                const int ch = img.alpha ? 4 : 3;
                dst.width = img.width;
                dst.height = img.height;
                dst.alpha.resize(static_cast<size_t>(img.width) * static_cast<size_t>(img.height));
                for (int i = 0; i < img.width * img.height; ++i) {
                    const uint8_t* p = img.samples.data() + static_cast<size_t>(i) * ch;
                    const uint8_t luma = static_cast<uint8_t>((77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8);
                    dst.alpha[static_cast<size_t>(i)] = img.alpha ? p[3] : static_cast<uint8_t>(255u - luma);
                }
                dst.invalidateMips();
                return dst.valid();
            }
        }
#endif
        return false;
    };

    const size_t tipCount = std::max(sut.tipImages.size(), sut.tipPngs.size());
    for (size_t i = 0; i < tipCount; ++i) {
        prisma::TipMask t;
        if (!decodeTipSlot(i, t)) continue;
        if (!out.tip.valid()) {
            out.tip = std::move(t);
            out.tip_id = "custom:sut";
        } else {
            out.extra_tips.push_back(std::move(t));
        }
    }
    if (!out.tip.valid() && sut.tipImage.valid()) {
        out.tip.width = sut.tipImage.width;
        out.tip.height = sut.tipImage.height;
        out.tip.alpha.resize(static_cast<size_t>(sut.tipImage.width) * static_cast<size_t>(sut.tipImage.height));
        for (int i = 0; i < sut.tipImage.width * sut.tipImage.height; ++i) {
            out.tip.alpha[static_cast<size_t>(i)] = sut.tipImage.rgba[static_cast<size_t>(i) * 4u + 3u];
        }
        out.tip.invalidateMips();
        if (out.tip.valid()) out.tip_id = "custom:sut";
    }
    if (mapped.textureImage.valid()) {
        loadTextureLevels(mapped.textureImage.rgba.data(), mapped.textureImage.width,
                          mapped.textureImage.height, true);
    }

#ifdef PRISMA_HAVE_PNG
    if (!out.tip.valid() && !sut.tipPng.empty()) {
        prisma::PngImage img{};
        std::string png_err;
        if (prisma::decodePng(sut.tipPng.data(), sut.tipPng.size(), img, png_err) &&
            img.width > 0 && img.height > 0 && img.bytesPerChannel == 1) {
            const int ch = img.alpha ? 4 : 3;
            out.tip.width = img.width;
            out.tip.height = img.height;
            out.tip.alpha.resize(static_cast<size_t>(img.width) * static_cast<size_t>(img.height));
            for (int i = 0; i < img.width * img.height; ++i) {
                const uint8_t* p = img.samples.data() + static_cast<size_t>(i) * ch;
                const uint8_t luma = static_cast<uint8_t>((77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8);
                out.tip.alpha[static_cast<size_t>(i)] = img.alpha ? p[3] : static_cast<uint8_t>(255u - luma);
            }
            out.tip.invalidateMips();
            if (out.tip.valid()) out.tip_id = "custom:sut";
        }
    }
    if (!out.texture.valid() && !mapped.texturePng.empty()) {
        prisma::PngImage img{};
        std::string png_err;
        if (prisma::decodePng(mapped.texturePng.data(), mapped.texturePng.size(), img, png_err) &&
            img.width > 0 && img.height > 0 && img.bytesPerChannel == 1) {
            loadTextureLevels(img.samples.data(), img.width, img.height, img.alpha);
        }
    }
#endif
    return true;
}

int import_abr_brushes(const std::string& path, std::vector<BrushPreset>& out_list, std::string& err) {
    auto bytes = read_file_bytes(path);
    if (bytes.empty()) {
        err = "Unable to read .abr file";
        return 0;
    }
    std::vector<prisma::AbrTip> tips;
    if (!prisma::readPhotoshopBrush(bytes.data(), bytes.size(), tips) || tips.empty()) {
        err = "No supported brush tips found in .abr";
        return 0;
    }
    const std::string stem = std::filesystem::path(path).stem().string();
    int added = 0;
    for (size_t i = 0; i < tips.size(); ++i) {
        const auto& t = tips[i];
        BrushPreset bp{};
        bp.name = t.name.empty() ? (stem + " #" + std::to_string(i + 1)) : t.name;
        bp.folder_id.clear();
        bp.is_builtin = false;
        bp.size_px = static_cast<float>(std::clamp(t.descriptor.diameterPx.value_or(32.0), 1.0, 400.0));
        bp.spacing = static_cast<float>(std::clamp(t.descriptor.spacingPct.value_or(12.0) * 0.01, 0.02, 2.0));
        bp.thickness = static_cast<float>(std::clamp(t.descriptor.tipRoundnessPct.value_or(100.0) * 0.01, 0.05, 1.0));
        bp.angle = static_cast<float>(t.descriptor.tipAngleDeg.value_or(0.0) / 360.0);
        if (t.descriptor.useScatter && t.descriptor.scatter.jitterPct) {
            bp.scatter = static_cast<float>(std::clamp(*t.descriptor.scatter.jitterPct * 0.01, 0.0, 2.0));
        }
        if (t.descriptor.useColorDynamics) {
            bp.color_jitter_per_dab = t.descriptor.colorDynamicsPerTip.value_or(true);
            bp.jitter_hue = static_cast<float>(std::clamp(t.descriptor.colorHueJitterPct.value_or(0.0) * 0.01, 0.0, 1.0));
            bp.jitter_sat = static_cast<float>(std::clamp(t.descriptor.colorSaturationJitterPct.value_or(0.0) * 0.01, 0.0, 1.0));
            bp.jitter_lum = static_cast<float>(std::clamp(t.descriptor.colorBrightnessJitterPct.value_or(0.0) * 0.01, 0.0, 1.0));
        }
        bp.watercolor_edge = t.descriptor.wetEdges;
        bp.tip = t.shape;
        if (bp.tip.valid()) bp.tip_id = "custom:abr";
        bp.visibility = SubToolVisibility::brush_default();
        out_list.push_back(std::move(bp));
        ++added;
    }
    return added;
}

} // namespace prisma::desktop
