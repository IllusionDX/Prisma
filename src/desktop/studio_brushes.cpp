#include "studio_brushes.h"
#include "paint/threadpool.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include <nlohmann/json.hpp>

#include "paint/document.h"
#ifdef PRISMA_HAVE_PNG
#include "paint/pngcodec.h"
#endif
#include "studio_persistence.h"
#include "studio_store.h"

namespace prisma::desktop {

namespace {

constexpr float kPiF = 3.14159265358979323846f;
constexpr float kTwoPiF = 6.28318530717958647692f;

float hash01(int x, int y, int seed) noexcept {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + static_cast<uint32_t>(seed) * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return static_cast<float>(h & 0x00FFFFFFu) / 16777215.0f;
}

float tile_value_noise(float x, float y, int period, int seed) noexcept {
    const int fx_i = static_cast<int>(std::floor(x));
    const int fy_i = static_cast<int>(std::floor(y));
    const int x0 = ((fx_i % period) + period) % period;
    const int y0 = ((fy_i % period) + period) % period;
    const int x1 = (x0 + 1) % period;
    const int y1 = (y0 + 1) % period;
    const float fx = x - std::floor(x);
    const float fy = y - std::floor(y);
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uy = fy * fy * (3.0f - 2.0f * fy);

    const float a = hash01(x0, y0, seed);
    const float b = hash01(x1, y0, seed);
    const float c = hash01(x0, y1, seed);
    const float d = hash01(x1, y1, seed);
    return (a * (1.0f - ux) + b * ux) * (1.0f - uy) + (c * (1.0f - ux) + d * ux) * uy;
}

void build_tip_preview_rgba8(const prisma::TipMask& mask, bool is_circle,
                             std::vector<uint8_t>& out_rgba, int pw = 48, int ph = 48) {
    out_rgba.assign(static_cast<size_t>(pw * ph * 4), 0);
    for (int y = 0; y < ph; ++y) {
        for (int x = 0; x < pw; ++x) {
            float cov = 0.0f;
            if (is_circle || !mask.valid()) {
                const float cx = (static_cast<float>(pw) - 1.0f) * 0.5f;
                const float cy = (static_cast<float>(ph) - 1.0f) * 0.5f;
                const float r = static_cast<float>(pw) * 0.36f;
                const float dist = std::hypot(static_cast<float>(x) - cx, static_cast<float>(y) - cy);
                cov = std::clamp(r + 0.7f - dist, 0.0f, 1.0f);
            } else {
                const float scale = std::min(static_cast<float>(pw - 6) / static_cast<float>(mask.width),
                                             static_cast<float>(ph - 6) / static_cast<float>(mask.height));
                const float dw = static_cast<float>(mask.width) * scale;
                const float dh = static_cast<float>(mask.height) * scale;
                const float ox = (static_cast<float>(pw) - dw) * 0.5f;
                const float oy = (static_cast<float>(ph) - dh) * 0.5f;
                const float sx = (static_cast<float>(x) + 0.5f - ox) / std::max(0.01f, scale);
                const float sy = (static_cast<float>(y) + 0.5f - oy) / std::max(0.01f, scale);
                if (sx >= 0.0f && sy >= 0.0f && sx < static_cast<float>(mask.width) && sy < static_cast<float>(mask.height)) {
                    const int ix = std::clamp(static_cast<int>(sx), 0, mask.width - 1);
                    const int iy = std::clamp(static_cast<int>(sy), 0, mask.height - 1);
                    cov = static_cast<float>(mask.alpha[static_cast<size_t>(iy * mask.width + ix)]) / 255.0f;
                }
            }
            const size_t o = static_cast<size_t>(y * pw + x) * 4u;
            const uint8_t bg = 32u;
            const uint8_t fg = 236u;
            const uint8_t v = static_cast<uint8_t>(std::lround(bg + (fg - bg) * cov));
            out_rgba[o + 0] = v;
            out_rgba[o + 1] = v;
            out_rgba[o + 2] = static_cast<uint8_t>(std::min(255, static_cast<int>(v) + 4));
            out_rgba[o + 3] = 255u;
        }
    }
}

void build_texture_preview_rgba8(const prisma::TextureMask& mask, bool is_none,
                                 std::vector<uint8_t>& out_rgba, int pw = 48, int ph = 48) {
    out_rgba.assign(static_cast<size_t>(pw * ph * 4), 0);
    for (int y = 0; y < ph; ++y) {
        for (int x = 0; x < pw; ++x) {
            uint8_t v = 54u;
            if (!is_none && mask.valid()) {
                const int tx = x % mask.width;
                const int ty = y % mask.height;
                const uint8_t lv = mask.level[static_cast<size_t>(ty * mask.width + tx)];
                v = static_cast<uint8_t>(28u + (static_cast<uint32_t>(lv) * 196u) / 255u);
            }
            const size_t o = static_cast<size_t>(y * pw + x) * 4u;
            out_rgba[o + 0] = v;
            out_rgba[o + 1] = v;
            out_rgba[o + 2] = v;
            out_rgba[o + 3] = 255u;
        }
    }
}

BuiltInBrushTipEntry make_flat_chisel() {
    BuiltInBrushTipEntry e{};
    e.id = "flat-chisel";
    e.display_name = "Flat Chisel";
    const int w = 64, h = 32;
    e.mask.width = w;
    e.mask.height = h;
    e.mask.alpha.resize(static_cast<size_t>(w * h));
    const float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f;
    const float rx = w * 0.44f, ry = h * 0.36f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float dx = std::fabs(static_cast<float>(x) - cx) / rx;
            const float dy = std::fabs(static_cast<float>(y) - cy) / ry;
            const float d = std::pow(std::pow(dx, 4.0f) + std::pow(dy, 4.0f), 0.25f);
            const float cov = std::clamp(1.0f - (d - 0.88f) / 0.14f, 0.0f, 1.0f);
            e.mask.alpha[static_cast<size_t>(y * w + x)] = static_cast<uint8_t>(std::lround(cov * 255.0f));
        }
    }
    build_tip_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTipEntry make_bristle_cluster() {
    BuiltInBrushTipEntry e{};
    e.id = "bristle-cluster";
    e.display_name = "Acrylic Bristle";
    const int w = 64, h = 64;
    e.mask.width = w;
    e.mask.height = h;
    e.mask.alpha.resize(static_cast<size_t>(w * h));
    constexpr int kFibers = 34;
    float fx[kFibers]{}, fy[kFibers]{}, fr[kFibers]{};
    for (int i = 0; i < kFibers; ++i) {
        const float ang = hash01(i, 1, 17) * kTwoPiF;
        const float rad = std::sqrt(hash01(i, 2, 29)) * 0.38f;
        fx[i] = (0.5f + std::cos(ang) * rad) * static_cast<float>(w);
        fy[i] = (0.5f + std::sin(ang) * rad * 0.65f) * static_cast<float>(h);
        fr[i] = (0.045f + hash01(i, 3, 43) * 0.055f) * static_cast<float>(w);
    }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float best = 0.0f;
            for (int i = 0; i < kFibers; ++i) {
                const float dx = static_cast<float>(x) + 0.5f - fx[i];
                const float dy = static_cast<float>(y) + 0.5f - fy[i];
                const float d = std::hypot(dx, dy) / fr[i];
                const float c = std::clamp(1.0f - (d - 0.6f) / 0.45f, 0.0f, 1.0f);
                if (c > best) best = c;
            }
            e.mask.alpha[static_cast<size_t>(y * w + x)] = static_cast<uint8_t>(std::lround(best * 255.0f));
        }
    }
    build_tip_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTipEntry make_chalk_dab() {
    BuiltInBrushTipEntry e{};
    e.id = "chalk-dab";
    e.display_name = "Chalk & Pastel";
    const int w = 64, h = 64;
    e.mask.width = w;
    e.mask.height = h;
    e.mask.alpha.resize(static_cast<size_t>(w * h));
    const float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f, r = w * 0.45f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float dx = (static_cast<float>(x) - cx) / r;
            const float dy = (static_cast<float>(y) - cy) / r;
            const float dist = std::hypot(dx, dy);
            const float edge = std::clamp(1.0f - (dist - 0.55f) / 0.45f, 0.0f, 1.0f);
            const float grain = hash01(x / 2, y / 2, 61) * 0.55f + hash01(x, y, 79) * 0.45f;
            const float cov = edge > 0.0f ? std::clamp(edge * (0.25f + 1.15f * grain) - 0.18f, 0.0f, 1.0f) : 0.0f;
            e.mask.alpha[static_cast<size_t>(y * w + x)] = static_cast<uint8_t>(std::lround(cov * 255.0f));
        }
    }
    build_tip_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTipEntry make_dry_ink() {
    BuiltInBrushTipEntry e{};
    e.id = "dry-ink";
    e.display_name = "Dry Sumi Ink";
    const int w = 64, h = 64;
    e.mask.width = w;
    e.mask.height = h;
    e.mask.alpha.resize(static_cast<size_t>(w * h));
    const float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f, r = w * 0.46f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float dx = (static_cast<float>(x) - cx) / r;
            const float dy = (static_cast<float>(y) - cy) / r;
            const float ang = std::atan2(dy, dx);
            const float wobble = 0.85f + 0.14f * std::sin(ang * 5.0f + 0.7f) + 0.08f * std::cos(ang * 11.0f);
            const float dist = std::hypot(dx, dy) / wobble;
            const float base_cov = std::clamp(1.0f - (dist - 0.72f) / 0.28f, 0.0f, 1.0f);
            const float streak = hash01(x / 3, y, 97);
            const float cov = std::clamp(base_cov * (streak > 0.28f ? 1.0f : streak * 2.1f), 0.0f, 1.0f);
            e.mask.alpha[static_cast<size_t>(y * w + x)] = static_cast<uint8_t>(std::lround(cov * 255.0f));
        }
    }
    build_tip_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTipEntry make_charcoal_tip() {
    BuiltInBrushTipEntry e{};
    e.id = "charcoal-tip";
    e.display_name = "Charcoal Stick";
    const int w = 64, h = 48;
    e.mask.width = w;
    e.mask.height = h;
    e.mask.alpha.resize(static_cast<size_t>(w * h));
    const float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f, rx = w * 0.46f, ry = h * 0.42f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float dx = (static_cast<float>(x) - cx) / rx;
            const float dy = (static_cast<float>(y) - cy) / ry;
            const float dist = std::hypot(dx, dy);
            const float mask = std::clamp(1.0f - (dist - 0.5f) / 0.5f, 0.0f, 1.0f);
            const float tooth = hash01(x / 2, y / 2, 113) * 0.6f + hash01(x, y, 149) * 0.4f;
            const float cov = std::clamp(mask * (tooth > 0.35f ? 0.95f : tooth * 1.4f), 0.0f, 1.0f);
            e.mask.alpha[static_cast<size_t>(y * w + x)] = static_cast<uint8_t>(std::lround(cov * 255.0f));
        }
    }
    build_tip_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTipEntry make_soft_star() {
    BuiltInBrushTipEntry e{};
    e.id = "soft-star";
    e.display_name = "Sparkle Star";
    const int w = 64, h = 64;
    e.mask.width = w;
    e.mask.height = h;
    e.mask.alpha.resize(static_cast<size_t>(w * h));
    const float cx = (w - 1) * 0.5f, cy = (h - 1) * 0.5f, r = w * 0.46f;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float dx = std::fabs(static_cast<float>(x) - cx) / r;
            const float dy = std::fabs(static_cast<float>(y) - cy) / r;
            const float core = std::clamp(1.0f - std::hypot(dx, dy) * 2.2f, 0.0f, 1.0f);
            const float rays = std::clamp(1.0f - (std::sqrt(dx) + std::sqrt(dy)) * 0.95f, 0.0f, 1.0f);
            const float cov = std::clamp(std::max(core, rays), 0.0f, 1.0f);
            e.mask.alpha[static_cast<size_t>(y * w + x)] = static_cast<uint8_t>(std::lround(cov * 255.0f));
        }
    }
    build_tip_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTextureEntry make_fine_grain() {
    BuiltInBrushTextureEntry e{};
    e.id = "fine-grain";
    e.display_name = "Fine Grain";
    const int sz = 64;
    e.mask.width = sz;
    e.mask.height = sz;
    e.mask.level.resize(static_cast<size_t>(sz * sz));
    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            const float n1 = tile_value_noise(x * 0.5f, y * 0.5f, sz / 2, 11);
            const float n2 = hash01(x, y, 23);
            const float v = std::clamp(0.28f + 0.42f * n1 + 0.30f * n2, 0.0f, 1.0f);
            e.mask.level[static_cast<size_t>(y * sz + x)] = static_cast<uint8_t>(std::lround(v * 255.0f));
        }
    }
    build_texture_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTextureEntry make_rough_paper() {
    BuiltInBrushTextureEntry e{};
    e.id = "rough-paper";
    e.display_name = "Rough Paper";
    const int sz = 64;
    e.mask.width = sz;
    e.mask.height = sz;
    e.mask.level.resize(static_cast<size_t>(sz * sz));
    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            const float f1 = tile_value_noise(x * 0.125f, y * 0.125f, sz / 8, 31);
            const float f2 = tile_value_noise(x * 0.25f, y * 0.25f, sz / 4, 47);
            const float f3 = tile_value_noise(x * 0.5f, y * 0.5f, sz / 2, 71);
            float v = f1 * 0.50f + f2 * 0.32f + f3 * 0.18f;
            v = std::clamp((v - 0.5f) * 1.9f + 0.5f, 0.0f, 1.0f);
            e.mask.level[static_cast<size_t>(y * sz + x)] = static_cast<uint8_t>(std::lround(v * 255.0f));
        }
    }
    build_texture_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTextureEntry make_canvas_weave() {
    BuiltInBrushTextureEntry e{};
    e.id = "canvas-weave";
    e.display_name = "Canvas Weave";
    const int sz = 64;
    e.mask.width = sz;
    e.mask.height = sz;
    e.mask.level.resize(static_cast<size_t>(sz * sz));
    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            const float wx = std::sin(static_cast<float>(x) * (kTwoPiF / 8.0f)) * 0.5f + 0.5f;
            const float wy = std::sin(static_cast<float>(y) * (kTwoPiF / 8.0f)) * 0.5f + 0.5f;
            const bool alt = (((x / 4) + (y / 4)) & 1) == 0;
            const float weave = alt ? (0.7f * wx + 0.3f * wy) : (0.3f * wx + 0.7f * wy);
            const float grain = hash01(x, y, 89) * 0.18f;
            const float v = std::clamp(0.15f + 0.72f * weave + grain, 0.0f, 1.0f);
            e.mask.level[static_cast<size_t>(y * sz + x)] = static_cast<uint8_t>(std::lround(v * 255.0f));
        }
    }
    build_texture_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTextureEntry make_charcoal_noise() {
    BuiltInBrushTextureEntry e{};
    e.id = "charcoal-noise";
    e.display_name = "Charcoal Noise";
    const int sz = 64;
    e.mask.width = sz;
    e.mask.height = sz;
    e.mask.level.resize(static_cast<size_t>(sz * sz));
    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            const float coarse = tile_value_noise(x * 0.25f, y * 0.25f, sz / 4, 103);
            const float speck = hash01(x, y, 131);
            float v = coarse * 0.45f + speck * 0.55f;
            v = v < 0.38f ? (v * 0.35f) : std::clamp((v - 0.38f) * 1.65f + 0.15f, 0.0f, 1.0f);
            e.mask.level[static_cast<size_t>(y * sz + x)] = static_cast<uint8_t>(std::lround(v * 255.0f));
        }
    }
    build_texture_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

BuiltInBrushTextureEntry make_halftone_dots() {
    BuiltInBrushTextureEntry e{};
    e.id = "halftone-dots";
    e.display_name = "Halftone Dots";
    const int sz = 32;
    e.mask.width = sz;
    e.mask.height = sz;
    e.mask.level.resize(static_cast<size_t>(sz * sz));
    constexpr float kCell = 8.0f;
    for (int y = 0; y < sz; ++y) {
        for (int x = 0; x < sz; ++x) {
            const float cx = std::fmod(static_cast<float>(x) + 0.5f, kCell) / kCell - 0.5f;
            const float cy = std::fmod(static_cast<float>(y) + 0.5f, kCell) / kCell - 0.5f;
            const float d = std::hypot(cx, cy);
            const float v = std::clamp(1.0f - std::clamp((d - 0.22f) / 0.14f, 0.0f, 1.0f), 0.0f, 1.0f);
            e.mask.level[static_cast<size_t>(y * sz + x)] = static_cast<uint8_t>(std::lround(v * 255.0f));
        }
    }
    build_texture_preview_rgba8(e.mask, false, e.preview_rgba8);
    return e;
}

void fnv1a_mix(uint64_t& h, const void* data, size_t len) noexcept {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
}

template <typename T>
void fnv1a_val(uint64_t& h, const T& v) noexcept {
    fnv1a_mix(h, &v, sizeof(T));
}

void fnv1a_str(uint64_t& h, const std::string& s) noexcept {
    const uint32_t n = static_cast<uint32_t>(s.size());
    fnv1a_val(h, n);
    if (n > 0) fnv1a_mix(h, s.data(), s.size());
}

void fnv1a_curve(uint64_t& h, const prisma::Curve& c) noexcept {
    const auto& pts = c.points();
    const uint32_t interp = static_cast<uint32_t>(c.interpolation());
    fnv1a_val(h, interp);
    const uint32_t n = static_cast<uint32_t>(pts.size());
    fnv1a_val(h, n);
    for (const auto& pt : pts) {
        fnv1a_val(h, pt.x);
        fnv1a_val(h, pt.y);
    }
}

prisma::Curve make_curve4(float x0, float y0, float x1, float y1,
                          float x2, float y2, float x3, float y3) {
    prisma::Curve c{};
    c.setPoints({{x0, y0}, {x1, y1}, {x2, y2}, {x3, y3}});
    return c;
}

prisma::Curve shape_curve_with_min(const prisma::Curve& src, float min_frac) {
    const float lo = std::clamp(min_frac, 0.0f, 1.0f);
    if (lo <= 1e-4f) return src;
    prisma::Curve out{};
    std::vector<prisma::CurvePoint> pts;
    pts.reserve(src.points().size());
    for (const auto& pt : src.points()) {
        pts.push_back({pt.x, lo + (1.0f - lo) * pt.y});
    }
    if (pts.size() >= 2) out.setPoints(pts);
    out.setInterpolation(src.interpolation());
    return out;
}

std::string sanitize_file_token(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_' || ch == '-') {
            out.push_back(ch);
        } else {
            out.push_back('_');
        }
    }
    return out.empty() ? "custom" : out;
}

#ifdef PRISMA_HAVE_PNG
bool save_grayscale_png_file(const std::filesystem::path& p, int w, int h, const std::vector<uint8_t>& gray) {
    if (w <= 0 || h <= 0 || gray.size() != static_cast<size_t>(w * h)) return false;
    prisma::PngImage img{};
    img.width = w;
    img.height = h;
    img.bytesPerChannel = 1;
    img.alpha = true;
    img.samples.resize(static_cast<size_t>(w * h * 4));
    for (size_t i = 0; i < gray.size(); ++i) {
        img.samples[i * 4 + 0] = 255u;
        img.samples[i * 4 + 1] = 255u;
        img.samples[i * 4 + 2] = 255u;
        img.samples[i * 4 + 3] = gray[i];
    }
    prisma::PngOptions opts{};
    opts.compression = 3;
    std::string err;
    auto bytes = prisma::encodePng(img, opts, err);
    if (bytes.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return f.good();
}
#endif

void read_document_rgba8(prisma::Document& doc, int w, int h, std::vector<uint8_t>& out_rgba8) {
    out_rgba8.assign(static_cast<size_t>(w * h * 4), 0);
    struct CopyCtx {
        uint8_t* dst;
        int w;
        int h;
    } ctx{out_rgba8.data(), w, h};
    auto cb = [](void* user, int x, int y, int tw, int th, const uint8_t* data, int pitch) {
        auto* c = static_cast<CopyCtx*>(user);
        for (int row = 0; row < th; ++row) {
            const int dy = y + row;
            if (dy < 0 || dy >= c->h) continue;
            const uint8_t* srow = data + row * pitch;
            uint8_t* drow = c->dst + (static_cast<size_t>(dy * c->w + x) * 4u);
            for (int col = 0; col < tw; ++col) {
                const int dx = x + col;
                if (dx < 0 || dx >= c->w) continue;
                // Unpremultiply so ImageCache / GpuContext::create_rgba8_texture handle straight RGBA8 cleanly.
                const uint8_t pr = srow[col * 4 + 0];
                const uint8_t pg = srow[col * 4 + 1];
                const uint8_t pb = srow[col * 4 + 2];
                const uint8_t pa = srow[col * 4 + 3];
                if (pa == 0) {
                    drow[col * 4 + 0] = 0;
                    drow[col * 4 + 1] = 0;
                    drow[col * 4 + 2] = 0;
                    drow[col * 4 + 3] = 0;
                } else if (pa == 255) {
                    drow[col * 4 + 0] = pr;
                    drow[col * 4 + 1] = pg;
                    drow[col * 4 + 2] = pb;
                    drow[col * 4 + 3] = 255;
                } else {
                    drow[col * 4 + 0] = static_cast<uint8_t>(std::min(255u, (static_cast<uint32_t>(pr) * 255u + (pa / 2u)) / pa));
                    drow[col * 4 + 1] = static_cast<uint8_t>(std::min(255u, (static_cast<uint32_t>(pg) * 255u + (pa / 2u)) / pa));
                    drow[col * 4 + 2] = static_cast<uint8_t>(std::min(255u, (static_cast<uint32_t>(pb) * 255u + (pa / 2u)) / pa));
                    drow[col * 4 + 3] = pa;
                }
            }
        }
    };
    doc.consumeViewportDirtyTilesPremulRgba8(true, cb, &ctx);
}

const std::vector<BrushPreset>& factory_presets_list() {
    static const std::vector<BrushPreset> kFactory = []() {
        std::vector<BrushPreset> list;
        list.reserve(15);

        // 1. G-Pen (pen.gpen)
        {
            BrushPreset p{};
            p.id = "pen.gpen"; p.name = "G-Pen"; p.folder_id = "pen"; p.is_builtin = true;
            p.size_px = 24.0f; p.hardness = 1.0f; p.opacity = 1.0f; p.flow = 1.0f;
            p.spacing = 0.10f; p.stabilizer = 4; p.taper = 0; p.antialias = 2;
            p.adjust_by_speed = true; p.pressure_size = true; p.pressure_size_min = 0.0f;
            p.pressure_size_curve = make_curve4(0.0f, 0.0f, 0.25f, 0.12f, 0.55f, 0.42f, 1.0f, 1.0f);
            p.visibility = SubToolVisibility::pen_default();
            list.push_back(std::move(p));
        }
        // 2. Mapping Pen (pen.mapping)
        {
            BrushPreset p{};
            p.id = "pen.mapping"; p.name = "Mapping Pen"; p.folder_id = "pen"; p.is_builtin = true;
            p.size_px = 9.0f; p.hardness = 1.0f; p.opacity = 1.0f; p.flow = 1.0f;
            p.spacing = 0.08f; p.stabilizer = 6; p.taper = 2; p.antialias = 2;
            p.adjust_by_speed = true; p.pressure_size = true; p.pressure_size_min = 0.0f;
            p.pressure_size_curve = make_curve4(0.0f, 0.0f, 0.30f, 0.10f, 0.65f, 0.40f, 1.0f, 1.0f);
            p.visibility = SubToolVisibility::tapered_pen_default();
            list.push_back(std::move(p));
        }
        // 3. Turnip Pen (pen.turnip)
        {
            BrushPreset p{};
            p.id = "pen.turnip"; p.name = "Turnip Pen"; p.folder_id = "pen"; p.is_builtin = true;
            p.size_px = 28.0f; p.hardness = 0.95f; p.opacity = 1.0f; p.flow = 1.0f;
            p.spacing = 0.10f; p.stabilizer = 4; p.taper = 0; p.antialias = 2;
            p.adjust_by_speed = true; p.pressure_size = true; p.pressure_size_min = 0.0f;
            p.pressure_size_curve = make_curve4(0.0f, 0.0f, 0.25f, 0.16f, 0.55f, 0.52f, 1.0f, 1.0f);
            p.visibility = SubToolVisibility::pen_default();
            list.push_back(std::move(p));
        }
        // 4. Pencil (pencil.classic)
        {
            BrushPreset p{};
            p.id = "pencil.classic"; p.name = "Pencil"; p.folder_id = "pencil"; p.is_builtin = true;
            p.size_px = 4.0f; p.hardness = 1.0f; p.opacity = 1.0f; p.flow = 1.0f;
            p.spacing = 0.08f; p.stabilizer = 2; p.taper = 2; p.antialias = 0;
            p.adjust_by_speed = true; p.pressure_size = true; p.pressure_size_min = 0.40f;
            p.visibility = SubToolVisibility::pencil_default();
            list.push_back(std::move(p));
        }
        // 5. Darker Pencil (pencil.darker)
        {
            BrushPreset p{};
            p.id = "pencil.darker"; p.name = "Darker Pencil"; p.folder_id = "pencil"; p.is_builtin = true;
            p.size_px = 10.0f; p.hardness = 0.72f; p.opacity = 0.90f; p.flow = 0.75f;
            p.spacing = 0.12f; p.stabilizer = 2; p.taper = 2; p.antialias = 2;
            p.adjust_by_speed = true; p.pressure_size = true; p.pressure_size_min = 0.35f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.12f;
            p.texture_id = "fine-grain"; p.texture_depth = 0.22f;
            p.visibility = SubToolVisibility::pencil_default();
            resolve_preset_materials(p);
            list.push_back(std::move(p));
        }
        // 6. Rough Pencil (pencil.rough)
        {
            BrushPreset p{};
            p.id = "pencil.rough"; p.name = "Rough Pencil"; p.folder_id = "pencil"; p.is_builtin = true;
            p.size_px = 16.0f; p.hardness = 0.55f; p.opacity = 0.80f; p.flow = 0.60f;
            p.spacing = 0.18f; p.stabilizer = 1; p.taper = 0; p.antialias = 2;
            p.adjust_by_speed = true; p.pressure_size = true; p.pressure_size_min = 0.40f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.10f;
            p.tip_id = "charcoal-tip"; p.angle_jitter = 0.35f;
            p.texture_id = "charcoal-noise"; p.texture_depth = 0.38f;
            p.visibility = SubToolVisibility::pencil_default();
            resolve_preset_materials(p);
            list.push_back(std::move(p));
        }
        // 7. Soft Brush (brush.soft)
        {
            BrushPreset p{};
            p.id = "brush.soft"; p.name = "Soft Brush"; p.folder_id = "brush"; p.is_builtin = true;
            p.size_px = 60.0f; p.hardness = 0.15f; p.opacity = 0.80f; p.flow = 1.0f;
            p.spacing = 0.10f; p.stabilizer = 2; p.taper = 0; p.antialias = 2;
            p.adjust_by_speed = true; p.pressure_size = true; p.pressure_size_min = 0.30f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.20f;
            p.visibility = SubToolVisibility::brush_default();
            list.push_back(std::move(p));
        }
        // 8. Flat Marker (brush.marker)
        {
            BrushPreset p{};
            p.id = "brush.marker"; p.name = "Flat Marker"; p.folder_id = "brush"; p.is_builtin = true;
            p.size_px = 32.0f; p.hardness = 0.92f; p.opacity = 0.65f; p.flow = 1.0f;
            p.spacing = 0.08f; p.stabilizer = 3; p.taper = 0; p.antialias = 2;
            p.adjust_by_speed = true; p.wash_mode = true;
            p.tip_id = "flat-chisel"; p.angle = 0.08f;
            p.pressure_size = true; p.pressure_size_min = 0.40f;
            p.visibility = SubToolVisibility::brush_default();
            p.visibility.blend_tips_darken = true;
            p.visibility.angle = true;
            resolve_preset_materials(p);
            list.push_back(std::move(p));
        }
        // 9. Round Brush (brush.round)
        {
            BrushPreset p{};
            p.id = "brush.round"; p.name = "Round Brush"; p.folder_id = "brush"; p.is_builtin = true;
            p.size_px = 28.0f; p.hardness = 0.65f; p.opacity = 0.95f; p.flow = 0.85f;
            p.spacing = 0.12f; p.stabilizer = 2; p.taper = 2; p.antialias = 2;
            p.adjust_by_speed = true; p.pressure_size = true; p.pressure_size_min = 0.15f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.15f;
            p.visibility = SubToolVisibility::brush_default();
            list.push_back(std::move(p));
        }
        // 10. Watercolor (watercolor.wash)
        {
            BrushPreset p{};
            p.id = "watercolor.wash"; p.name = "Watercolor"; p.folder_id = "brush"; p.is_builtin = true;
            p.size_px = 34.0f; p.hardness = 0.45f; p.opacity = 0.82f; p.flow = 0.65f;
            p.spacing = 0.09f; p.stabilizer = 2; p.antialias = 2;
            p.color_mixing = true; p.color_mixing_mode = 0; p.perceptual_mixing = true;
            p.amount_of_paint = 0.70f; p.density_of_paint = 0.55f; p.color_stretch = 0.45f;
            p.watercolor_edge = true; p.watercolor_range = 3.5f; p.watercolor_opacity = 0.50f;
            p.texture_id = "rough-paper"; p.texture_depth = 0.30f;
            p.pressure_size = true; p.pressure_size_min = 0.25f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.20f;
            p.visibility = SubToolVisibility::brush_default();
            resolve_preset_materials(p);
            list.push_back(std::move(p));
        }
        // 11. Soft Airbrush (airbrush.soft)
        {
            BrushPreset p{};
            p.id = "airbrush.soft"; p.name = "Soft Airbrush"; p.folder_id = "airbrush"; p.is_builtin = true;
            p.size_px = 72.0f; p.hardness = 0.0f; p.opacity = 0.85f; p.flow = 0.28f;
            p.spacing = 0.08f; p.stabilizer = 2; p.antialias = 2; p.adjust_by_speed = true;
            p.pressure_size = false; p.pressure_size_min = 0.50f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.06f;
            p.visibility = SubToolVisibility::brush_default();
            list.push_back(std::move(p));
        }
        // 12. Hard Airbrush (airbrush.hard)
        {
            BrushPreset p{};
            p.id = "airbrush.hard"; p.name = "Hard Airbrush"; p.folder_id = "airbrush"; p.is_builtin = true;
            p.size_px = 48.0f; p.hardness = 0.55f; p.opacity = 0.90f; p.flow = 0.40f;
            p.spacing = 0.08f; p.stabilizer = 2; p.antialias = 2; p.adjust_by_speed = true;
            p.pressure_size = true; p.pressure_size_min = 0.35f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.10f;
            p.visibility = SubToolVisibility::brush_default();
            list.push_back(std::move(p));
        }
        // 13. Spray Airbrush (airbrush.spray)
        {
            BrushPreset p{};
            p.id = "airbrush.spray"; p.name = "Spray Airbrush"; p.folder_id = "airbrush"; p.is_builtin = true;
            p.size_px = 64.0f; p.hardness = 0.40f; p.opacity = 0.80f; p.flow = 0.65f;
            p.spacing = 0.12f; p.stabilizer = 1; p.antialias = 2; p.adjust_by_speed = true;
            p.spraying_enabled = true; p.particle_size = 3.5f; p.particle_size_link_brush = false;
            p.particle_density = 6; p.spray_deviation = 0.65f; p.particle_direction_random = true;
            p.pressure_size = false; p.pressure_opacity = true; p.pressure_opacity_min = 0.12f;
            p.visibility = SubToolVisibility::brush_default();
            list.push_back(std::move(p));
        }
        // 14. Hard Eraser (eraser.hard)
        {
            BrushPreset p{};
            p.id = "eraser.hard"; p.name = "Hard Eraser"; p.folder_id = "eraser"; p.is_builtin = true;
            p.is_eraser = true; p.size_px = 40.0f; p.hardness = 1.0f; p.opacity = 1.0f; p.flow = 1.0f;
            p.spacing = 0.15f; p.stabilizer = 0; p.antialias = 1; p.adjust_by_speed = false;
            p.pressure_size = true; p.pressure_size_min = 0.15f;
            p.visibility = SubToolVisibility::eraser_default();
            list.push_back(std::move(p));
        }
        // 15. Soft Eraser (eraser.soft)
        {
            BrushPreset p{};
            p.id = "eraser.soft"; p.name = "Soft Eraser"; p.folder_id = "eraser"; p.is_builtin = true;
            p.is_eraser = true; p.size_px = 56.0f; p.hardness = 0.15f; p.opacity = 0.90f; p.flow = 0.60f;
            p.spacing = 0.10f; p.stabilizer = 2; p.antialias = 2; p.adjust_by_speed = true;
            p.pressure_size = true; p.pressure_size_min = 0.30f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.15f;
            p.visibility = SubToolVisibility::eraser_default();
            list.push_back(std::move(p));
        }
        // 16. Kneaded Eraser (eraser.kneaded)
        {
            BrushPreset p{};
            p.id = "eraser.kneaded"; p.name = "Kneaded Eraser"; p.folder_id = "eraser"; p.is_builtin = true;
            p.is_eraser = true; p.size_px = 44.0f; p.hardness = 0.35f; p.opacity = 0.45f; p.flow = 0.45f;
            p.spacing = 0.14f; p.stabilizer = 1; p.antialias = 2; p.adjust_by_speed = true;
            p.pressure_size = false; p.pressure_size_min = 0.50f;
            p.pressure_opacity = true; p.pressure_opacity_min = 0.08f;
            p.texture_id = "fine-grain"; p.texture_depth = 0.25f;
            p.visibility = SubToolVisibility::eraser_default();
            resolve_preset_materials(p);
            list.push_back(std::move(p));
        }
        return list;
    }();
    return kFactory;
}

nlohmann::json serialize_visibility_json(const SubToolVisibility& v) {
    return {
        {"size", v.size},
        {"opacity", v.opacity},
        {"antialias", v.antialias},
        {"hardness", v.hardness},
        {"flow", v.flow},
        {"spacing", v.spacing},
        {"stabilizer", v.stabilizer},
        {"adjustBySpeed", v.adjust_by_speed},
        {"taper", v.taper},
        {"pressureSize", v.pressure_size},
        {"minSize", v.min_size},
        {"pressureOpacity", v.pressure_opacity},
        {"blendTipsDarken", v.blend_tips_darken},
        {"angle", v.angle},
        {"scatter", v.scatter}
    };
}

void deserialize_visibility_json(const nlohmann::json& j, SubToolVisibility& v) {
    if (!j.is_object()) return;
    v.size = j.value("size", v.size);
    v.opacity = j.value("opacity", v.opacity);
    v.antialias = j.value("antialias", v.antialias);
    v.hardness = j.value("hardness", v.hardness);
    v.flow = j.value("flow", v.flow);
    v.spacing = j.value("spacing", v.spacing);
    v.stabilizer = j.value("stabilizer", v.stabilizer);
    v.adjust_by_speed = j.value("adjustBySpeed", v.adjust_by_speed);
    v.taper = j.value("taper", v.taper);
    v.pressure_size = j.value("pressureSize", v.pressure_size);
    v.min_size = j.value("minSize", v.min_size);
    v.pressure_opacity = j.value("pressureOpacity", v.pressure_opacity);
    v.blend_tips_darken = j.value("blendTipsDarken", v.blend_tips_darken);
    v.angle = j.value("angle", v.angle);
    v.scatter = j.value("scatter", v.scatter);
}

} // namespace

const std::vector<BuiltInBrushTipEntry>& builtin_brush_tips() {
    static const std::vector<BuiltInBrushTipEntry> kTips = []() {
        std::vector<BuiltInBrushTipEntry> list;
        BuiltInBrushTipEntry circle{};
        circle.id = "circle";
        circle.display_name = "Circle (Parametric)";
        build_tip_preview_rgba8(circle.mask, true, circle.preview_rgba8);
        list.push_back(std::move(circle));
        list.push_back(make_flat_chisel());
        list.push_back(make_bristle_cluster());
        list.push_back(make_chalk_dab());
        list.push_back(make_dry_ink());
        list.push_back(make_charcoal_tip());
        list.push_back(make_soft_star());
        return list;
    }();
    return kTips;
}

const BuiltInBrushTipEntry* find_builtin_brush_tip(const std::string& id) {
    for (const auto& e : builtin_brush_tips()) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

const std::vector<BuiltInBrushTextureEntry>& builtin_brush_textures() {
    static const std::vector<BuiltInBrushTextureEntry> kTextures = []() {
        std::vector<BuiltInBrushTextureEntry> list;
        BuiltInBrushTextureEntry none{};
        none.id = "none";
        none.display_name = "None";
        build_texture_preview_rgba8(none.mask, true, none.preview_rgba8);
        list.push_back(std::move(none));
        list.push_back(make_fine_grain());
        list.push_back(make_rough_paper());
        list.push_back(make_canvas_weave());
        list.push_back(make_charcoal_noise());
        list.push_back(make_halftone_dots());
        return list;
    }();
    return kTextures;
}

const BuiltInBrushTextureEntry* find_builtin_brush_texture(const std::string& id) {
    for (const auto& e : builtin_brush_textures()) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

uint64_t BrushPreset::preview_hash() const noexcept {
    uint64_t h = 14695981039346656037ULL;
    fnv1a_val(h, size_px);
    fnv1a_val(h, at_least_one_pixel);
    fnv1a_val(h, pressure_size);
    fnv1a_val(h, pressure_size_min);
    fnv1a_curve(h, pressure_size_curve);
    fnv1a_val(h, speed_size);
    fnv1a_val(h, speed_size_min);
    fnv1a_val(h, tilt_size);
    fnv1a_val(h, size_jitter);

    fnv1a_val(h, opacity);
    fnv1a_val(h, pressure_opacity);
    fnv1a_val(h, pressure_opacity_min);
    fnv1a_curve(h, pressure_opacity_curve);
    fnv1a_val(h, speed_opacity);
    fnv1a_val(h, speed_opacity_min);
    fnv1a_val(h, opacity_jitter);
    fnv1a_curve(h, pressure_stroke_opacity_curve);
    fnv1a_curve(h, pressure_interval_curve);
    fnv1a_curve(h, pressure_thickness_curve);
    fnv1a_val(h, flow);
    fnv1a_val(h, blend_mode);
    fnv1a_val(h, wash_mode);
    fnv1a_val(h, color_mixing);
    fnv1a_val(h, color_mixing_mode);
    fnv1a_val(h, amount_of_paint);
    fnv1a_val(h, density_of_paint);
    fnv1a_val(h, color_stretch);
    fnv1a_val(h, perceptual_mixing);
    fnv1a_val(h, lms_linearity);
    fnv1a_val(h, blur);
    fnv1a_val(h, blur_link_size);

    fnv1a_val(h, color_jitter_per_dab);
    fnv1a_val(h, jitter_hue);
    fnv1a_val(h, jitter_sat);
    fnv1a_val(h, jitter_lum);
    fnv1a_val(h, jitter_sub);
    fnv1a_val(h, color_jitter_per_stroke);
    fnv1a_val(h, stroke_jitter_hue);
    fnv1a_val(h, stroke_jitter_sat);
    fnv1a_val(h, stroke_jitter_lum);
    fnv1a_val(h, stroke_jitter_sub);

    fnv1a_val(h, antialias);
    fnv1a_str(h, tip_id);
    fnv1a_val(h, tip.width);
    fnv1a_val(h, tip.height);
    if (tip.valid() && tip_id.rfind("custom:", 0) == 0) {
        fnv1a_mix(h, tip.alpha.data(), std::min<size_t>(tip.alpha.size(), 256));
    }
    fnv1a_val(h, hardness);
    fnv1a_val(h, thickness);
    fnv1a_val(h, thickness_direction);
    fnv1a_val(h, angle);
    fnv1a_val(h, angle_follow_direction);
    fnv1a_val(h, angle_tilt);
    fnv1a_val(h, angle_jitter);
    fnv1a_val(h, rotation_random);
    fnv1a_val(h, blend_pattern_by_darken);
    fnv1a_val(h, flip_horizontal);
    fnv1a_val(h, flip_vertical);
    fnv1a_val(h, pattern_order);
    fnv1a_val(h, ribbon);

    fnv1a_val(h, spraying_enabled);
    fnv1a_val(h, particle_size);
    fnv1a_val(h, particle_size_link_brush);
    fnv1a_val(h, particle_density);
    fnv1a_val(h, spray_deviation);
    fnv1a_val(h, particle_direction_random);
    fnv1a_val(h, scatter);
    fnv1a_val(h, pressure_scatter);
    fnv1a_val(h, scatter_jitter);

    fnv1a_val(h, spacing);
    fnv1a_val(h, adjust_density_by_gap);
    fnv1a_val(h, spline_kind);

    fnv1a_str(h, texture_id);
    fnv1a_val(h, texture.width);
    fnv1a_val(h, texture.height);
    fnv1a_val(h, texture_scale);
    fnv1a_val(h, texture_angle);
    fnv1a_val(h, texture_depth);
    fnv1a_val(h, texture_invert);
    fnv1a_val(h, texture_brightness);
    fnv1a_val(h, texture_contrast);
    fnv1a_val(h, texture_emphasize_density);
    fnv1a_val(h, texture_mode);
    fnv1a_val(h, texture_apply_per_plot);

    fnv1a_val(h, dual_brush_enabled);
    fnv1a_val(h, dual_brush_mode);
    fnv1a_str(h, dual_tip_id);
    fnv1a_val(h, dual_brush_size);
    fnv1a_val(h, dual_link_main_size);
    fnv1a_val(h, dual_hardness);
    fnv1a_val(h, dual_thickness);
    fnv1a_val(h, dual_angle);
    fnv1a_val(h, dual_spacing);
    fnv1a_val(h, dual_scatter);

    fnv1a_val(h, watercolor_edge);
    fnv1a_val(h, watercolor_range);
    fnv1a_val(h, watercolor_opacity);
    fnv1a_val(h, watercolor_darkness);

    fnv1a_val(h, is_eraser);
    fnv1a_val(h, start_end_target);
    fnv1a_val(h, start_end_type);
    fnv1a_val(h, start_enabled);
    fnv1a_val(h, start_length);
    fnv1a_val(h, start_ratio);
    fnv1a_val(h, end_enabled);
    fnv1a_val(h, end_length);
    fnv1a_val(h, end_ratio);
    fnv1a_val(h, start_end_by_speed);
    fnv1a_val(h, start_end_size_min);
    fnv1a_val(h, start_end_flow_min);
    return h;
}

int BrushLibrary::find_preset_index(const std::string& id) const {
    for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
        if (presets[static_cast<size_t>(i)].id == id) return i;
    }
    return -1;
}

int BrushLibrary::find_folder_index(const std::string& id) const {
    for (int i = 0; i < static_cast<int>(folders.size()); ++i) {
        if (folders[static_cast<size_t>(i)].id == id) return i;
    }
    return -1;
}

std::string BrushLibrary::make_unique_preset_id(const std::string& prefix) {
    while (true) {
        std::string cand = prefix + "." + std::to_string(next_custom_seq++);
        if (find_preset_index(cand) < 0) return cand;
    }
}

std::string BrushLibrary::make_unique_folder_id(const std::string& prefix) {
    while (true) {
        std::string cand = prefix + "." + std::to_string(next_custom_seq++);
        if (find_folder_index(cand) < 0) return cand;
    }
}

void build_default_brush_library(BrushLibrary& out) {
    out = BrushLibrary{};
    out.folders = {
        {"pen",      "Pen & Inking",       true,  "", "pen.gpen"},
        {"pencil",   "Pencil & Sketch",    true,  "", "pencil.classic"},
        {"brush",    "Painting & Brushes", true,  "", "brush.soft"},
        {"airbrush", "Airbrush",           true,  "", "airbrush.soft"},
        {"eraser",   "Erasers",            false, "", "eraser.hard"}
    };
    out.presets = factory_presets_list();
    out.active_preset_id = "pen.gpen";
    out.next_custom_seq = 1;
}

const std::vector<BrushPreset>& factory_brush_presets() {
    return factory_presets_list();
}

const BrushPreset* find_factory_brush_preset(const std::string& id) {
    for (const auto& p : factory_presets_list()) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

bool reset_preset_to_factory(BrushPreset& bp) {
    const BrushPreset* fac = find_factory_brush_preset(bp.id);
    if (!fac) return false;
    const std::string keep_folder = bp.folder_id;
    const std::string keep_shortcut = bp.shortcut_key;
    const bool keep_fav = bp.favorite;
    bp = *fac;
    bp.folder_id = keep_folder;
    bp.shortcut_key = keep_shortcut;
    bp.favorite = keep_fav;
    resolve_preset_materials(bp);
    return true;
}

void resolve_preset_materials(BrushPreset& bp) {
    if (bp.tip_id.empty() || bp.tip_id == "circle") {
        bp.tip_id = "circle";
        bp.tip = prisma::TipMask{};
    } else if (const auto* bt = find_builtin_brush_tip(bp.tip_id)) {
        bp.tip = bt->mask;
    }

    if (bp.dual_tip_id.empty() || bp.dual_tip_id == "circle") {
        bp.dual_tip_id = "circle";
        bp.dual_tip = prisma::TipMask{};
    } else if (const auto* dbt = find_builtin_brush_tip(bp.dual_tip_id)) {
        bp.dual_tip = dbt->mask;
    }

    if (bp.texture_id.empty() || bp.texture_id == "none") {
        bp.texture_id = "none";
        bp.texture = prisma::TextureMask{};
    } else if (const auto* btx = find_builtin_brush_texture(bp.texture_id)) {
        bp.texture = btx->mask;
        if (bp.texture_invert && bp.texture.valid()) {
            for (uint8_t& lv : bp.texture.level) lv = static_cast<uint8_t>(255u - lv);
        }
    }
}

void apply_preset_to_painter(const BrushPreset& bp, uint32_t sub_color_rgba, prisma::Painter& painter) {
    prisma::Brush& b = painter.brush;
    b.size = std::max(1.0f, bp.size_px);
    b.atLeastOnePixel = bp.at_least_one_pixel;
    b.opacity = std::clamp(bp.opacity, 0.01f, 1.0f);
    b.flow = std::clamp(bp.flow, 0.01f, 1.0f);
    b.hardness = std::clamp(bp.hardness, 0.0f, 1.0f);
    b.spacing = std::clamp(bp.spacing, 0.02f, 2.0f);
    b.antialias = std::clamp(bp.antialias, 0, 3);
    b.accumulation = bp.wash_mode ? prisma::StrokeAccumulation::Wash : prisma::StrokeAccumulation::BuildUp;
    b.blend = bp.blend_mode;

    b.thickness = std::clamp(bp.thickness, 0.05f, 1.0f);
    b.thicknessDirection = std::clamp(bp.thickness_direction, 0, 1);
    b.angle = bp.angle;
    b.rotationRandom = std::clamp(bp.rotation_random, 0.0f, 1.0f);
    b.blendTipsByDarken = bp.blend_pattern_by_darken;
    b.flipHorizontal = std::clamp(bp.flip_horizontal, 0, 3);
    b.flipVertical = std::clamp(bp.flip_vertical, 0, 3);
    b.patternOrder = std::clamp(bp.pattern_order, 0, 4);
    b.ribbon = bp.ribbon;
    b.adjustDensityByGap = bp.adjust_density_by_gap;
    b.scatter = std::clamp(bp.scatter, 0.0f, 2.0f);

    b.colorMixing = bp.color_mixing;
    b.colorMixingMode = std::clamp(bp.color_mixing_mode, 0, 2);
    b.amountOfPaint = std::clamp(bp.amount_of_paint, 0.0f, 1.0f);
    b.densityOfPaint = std::clamp(bp.density_of_paint, 0.0f, 1.0f);
    b.colorStretch = std::clamp(bp.color_stretch, 0.0f, 1.0f);
    b.perceptualMixing = bp.perceptual_mixing;
    b.lmsLinearity = std::clamp(bp.lms_linearity, 0, 4);
    b.blur = std::max(0.0f, bp.blur);
    b.blurLinkSize = bp.blur_link_size;

    b.colorJitterPerDab = bp.color_jitter_per_dab;
    b.jitterHue = std::clamp(bp.jitter_hue, 0.0f, 1.0f);
    b.jitterSaturation = std::clamp(bp.jitter_sat, 0.0f, 1.0f);
    b.jitterLuminosity = std::clamp(bp.jitter_lum, 0.0f, 1.0f);
    b.jitterSubColor = std::clamp(bp.jitter_sub, 0.0f, 1.0f);
    b.colorJitterPerStroke = bp.color_jitter_per_stroke;
    b.strokeJitterHue = std::clamp(bp.stroke_jitter_hue, 0.0f, 1.0f);
    b.strokeJitterSaturation = std::clamp(bp.stroke_jitter_sat, 0.0f, 1.0f);
    b.strokeJitterLuminosity = std::clamp(bp.stroke_jitter_lum, 0.0f, 1.0f);
    b.strokeJitterSubColor = std::clamp(bp.stroke_jitter_sub, 0.0f, 1.0f);

    b.sprayingEnabled = bp.spraying_enabled;
    b.particleSize = std::clamp(bp.particle_size, 1.0f, 120.0f);
    b.particleSizeLinkBrush = bp.particle_size_link_brush;
    b.particleDensity = std::clamp(bp.particle_density, 1, 12);
    b.sprayDeviation = std::clamp(bp.spray_deviation, 0.0f, 1.0f);
    b.particleDirectionRandom = bp.particle_direction_random;

    b.texture = bp.texture;
    if (bp.texture_invert && bp.texture_id.rfind("custom:", 0) == 0 && b.texture.valid()) {
        for (uint8_t& lv : b.texture.level) lv = static_cast<uint8_t>(255u - lv);
    }
    b.textureInvert = bp.texture_invert;
    b.textureAverage = b.texture.mean();
    b.textureScale = std::clamp(bp.texture_scale, 0.1f, 8.0f);
    b.textureAngle = bp.texture_angle;
    b.textureDepth = b.texture.valid() ? std::clamp(bp.texture_depth, 0.0f, 1.0f) : 0.0f;
    b.textureBrightness = std::clamp(bp.texture_brightness, -1.0f, 1.0f);
    b.textureContrast = std::clamp(bp.texture_contrast, -1.0f, 1.0f);
    b.textureEmphasizeDensity = bp.texture_emphasize_density;
    b.textureMode = static_cast<prisma::TextureBlendMode>(std::clamp(bp.texture_mode, 0, 9));
    b.textureApplyPerPlot = bp.texture_apply_per_plot;

    b.dualBrushEnabled = bp.dual_brush_enabled;
    b.dualBrushMode = std::clamp(bp.dual_brush_mode, 0, 4);
    b.dualBrushSize = std::clamp(bp.dual_brush_size, 2.0f, 400.0f);
    b.dualLinkMainSize = bp.dual_link_main_size;
    b.dualHardness = std::clamp(bp.dual_hardness, 0.0f, 1.0f);
    b.dualThickness = std::clamp(bp.dual_thickness, 0.05f, 1.0f);
    b.dualAngle = bp.dual_angle;
    b.dualSpacing = std::clamp(bp.dual_spacing, 0.02f, 2.0f);
    b.dualScatter = std::clamp(bp.dual_scatter, 0.0f, 2.0f);

    b.watercolorEdge = bp.watercolor_edge;
    b.watercolorRange = std::clamp(bp.watercolor_range, 1.0f, 12.0f);
    b.watercolorOpacity = std::clamp(bp.watercolor_opacity, 0.0f, 1.0f);
    b.watercolorDarkness = std::clamp(bp.watercolor_darkness, 0.0f, 1.0f);

    b.eraseAllLayers = bp.erase_all_layers;
    b.antiOverflow = bp.anti_overflow;
    b.antiOverflowTolerance = std::clamp(bp.anti_overflow_tolerance, 1, 255);
    b.sharpAngles = bp.sharp_angles;
    b.postCorrection = bp.post_correction;
    b.postCorrectionStrength = std::clamp(bp.post_correction_strength, 0, 5);

    b.startEndTarget = std::clamp(bp.start_end_target, 0, 3);
    b.startEndType = std::clamp(bp.start_end_type, 0, 2);
    b.startEnabled = bp.start_enabled;
    b.startLength = std::clamp(bp.start_length, 0.0f, 400.0f);
    b.startRatio = std::clamp(bp.start_ratio, 0.0f, 1.0f);
    b.endEnabled = bp.end_enabled;
    b.endLength = std::clamp(bp.end_length, 0.0f, 400.0f);
    b.endRatio = std::clamp(bp.end_ratio, 0.0f, 1.0f);
    b.startEndBySpeed = bp.start_end_by_speed;
    b.startEndSizeMin = std::clamp(bp.start_end_size_min, 0.0f, 1.0f);
    b.startEndFlowMin = std::clamp(bp.start_end_flow_min, 0.0f, 1.0f);

    painter.tip = bp.tip;
    painter.tips.clear();
    if (!bp.extra_tips.empty()) {
        if (bp.tip.valid()) painter.tips.push_back(bp.tip);
        for (const auto& t : bp.extra_tips) {
            if (t.valid()) painter.tips.push_back(t);
        }
    }
    painter.dualTip = bp.dual_tip;
    painter.stabilizer = std::clamp(bp.stabilizer, 0, 15);
    painter.taper = std::clamp(bp.taper, 0, 8);
    painter.adjustBySpeed = bp.adjust_by_speed;
    painter.spline = (bp.spline_kind == 0) ? prisma::SplineKind::Uniform : prisma::SplineKind::Centripetal;
    painter.subColor = sub_color_rgba;

    painter.dynamics.clear();
    if (bp.pressure_size) {
        painter.dynamics.add(prisma::DynParam::Size, prisma::Sensor::Pressure,
                             shape_curve_with_min(bp.pressure_size_curve, bp.pressure_size_min));
    }
    if (bp.speed_size) {
        prisma::Curve sc{};
        sc.setPoints({{0.0f, 1.0f}, {1.0f, std::clamp(bp.speed_size_min, 0.0f, 1.0f)}});
        painter.dynamics.add(prisma::DynParam::Size, prisma::Sensor::Speed, sc);
    }
    if (bp.tilt_size) {
        prisma::Curve tc{};
        tc.setPoints({{0.0f, 1.0f}, {0.5f, 0.55f}, {1.0f, 1.0f}});
        painter.dynamics.add(prisma::DynParam::Size, prisma::Sensor::TiltX, tc);
    }
    if (bp.size_jitter > 0.005f) {
        prisma::Curve rc{};
        rc.setPoints({{0.0f, std::clamp(1.0f - bp.size_jitter, 0.05f, 1.0f)}, {1.0f, 1.0f}});
        painter.dynamics.add(prisma::DynParam::Size, prisma::Sensor::Random, rc);
    }

    if (bp.pressure_opacity) {
        painter.dynamics.add(prisma::DynParam::Opacity, prisma::Sensor::Pressure,
                             shape_curve_with_min(bp.pressure_opacity_curve, bp.pressure_opacity_min));
    }
    if (bp.speed_opacity) {
        prisma::Curve sc{};
        sc.setPoints({{0.0f, 1.0f}, {1.0f, std::clamp(bp.speed_opacity_min, 0.0f, 1.0f)}});
        painter.dynamics.add(prisma::DynParam::Opacity, prisma::Sensor::Speed, sc);
    }
    if (!bp.pressure_stroke_opacity_curve.identity()) {
        painter.dynamics.add(prisma::DynParam::StrokeOpacity, prisma::Sensor::Pressure,
                             bp.pressure_stroke_opacity_curve);
    }
    if (!bp.pressure_interval_curve.identity()) {
        painter.dynamics.add(prisma::DynParam::Interval, prisma::Sensor::Pressure,
                             bp.pressure_interval_curve);
    }
    if (!bp.pressure_thickness_curve.identity()) {
        painter.dynamics.add(prisma::DynParam::Thickness, prisma::Sensor::Pressure,
                             bp.pressure_thickness_curve);
    }
    if (bp.opacity_jitter > 0.005f) {
        prisma::Curve rc{};
        rc.setPoints({{0.0f, std::clamp(1.0f - bp.opacity_jitter, 0.05f, 1.0f)}, {1.0f, 1.0f}});
        painter.dynamics.add(prisma::DynParam::Opacity, prisma::Sensor::Random, rc);
    }
    if (!bp.pressure_mix_color_curve.identity()) {
        painter.dynamics.add(prisma::DynParam::AmountOfPaint, prisma::Sensor::Pressure,
                             bp.pressure_mix_color_curve);
    }
    if (!bp.pressure_mix_alpha_curve.identity()) {
        painter.dynamics.add(prisma::DynParam::DensityOfPaint, prisma::Sensor::Pressure,
                             bp.pressure_mix_alpha_curve);
    }
    if (!bp.pressure_mix_blur_curve.identity()) {
        painter.dynamics.add(prisma::DynParam::Blur, prisma::Sensor::Pressure,
                             bp.pressure_mix_blur_curve);
    }
    if (!bp.pressure_texture_curve.identity()) {
        painter.dynamics.add(prisma::DynParam::TextureDepth, prisma::Sensor::Pressure,
                             bp.pressure_texture_curve);
    }

    if (bp.angle_follow_direction) {
        prisma::Curve dc{};
        dc.setPoints({{0.0f, 0.0f}, {1.0f, 1.0f}});
        painter.dynamics.add(prisma::DynParam::Angle, prisma::Sensor::Direction, dc);
    }
    if (bp.angle_tilt) {
        prisma::Curve tc{};
        tc.setPoints({{0.0f, 0.0f}, {1.0f, 0.5f}});
        painter.dynamics.add(prisma::DynParam::Angle, prisma::Sensor::TiltX, tc);
    }
    if (bp.angle_jitter > 0.005f) {
        prisma::Curve rc{};
        rc.setPoints({{0.0f, 0.0f}, {1.0f, std::clamp(bp.angle_jitter, 0.0f, 1.0f)}});
        painter.dynamics.add(prisma::DynParam::Angle, prisma::Sensor::Random, rc);
    }

    if (bp.scatter > 0.005f) {
        if (bp.pressure_scatter) {
            prisma::Curve pc{};
            pc.setPoints({{0.0f, 0.10f}, {1.0f, 1.0f}});
            painter.dynamics.add(prisma::DynParam::Scatter, prisma::Sensor::Pressure, pc);
        }
        if (bp.scatter_jitter > 0.005f) {
            prisma::Curve rc{};
            rc.setPoints({{0.0f, std::clamp(1.0f - bp.scatter_jitter, 0.05f, 1.0f)}, {1.0f, 1.0f}});
            painter.dynamics.add(prisma::DynParam::Scatter, prisma::Sensor::Random, rc);
        }
    }
}

std::filesystem::path default_brush_library_path() {
    return studio_store_path();
}

bool load_tip_mask_from_png_file(const std::string& png_path, prisma::TipMask& out_tip) {
#ifdef PRISMA_HAVE_PNG
    std::ifstream f(png_path, std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return false;
    prisma::PngImage img{};
    std::string err;
    if (!prisma::decodePng(bytes.data(), bytes.size(), img, err) ||
        img.width <= 0 || img.height <= 0 || img.bytesPerChannel != 1) {
        return false;
    }
    const int ch = img.alpha ? 4 : 3;
    out_tip.width = img.width;
    out_tip.height = img.height;
    out_tip.alpha.resize(static_cast<size_t>(img.width * img.height));
    for (int i = 0; i < img.width * img.height; ++i) {
        const uint8_t* p = img.samples.data() + static_cast<size_t>(i * ch);
        const uint8_t luma = static_cast<uint8_t>((77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8);
        out_tip.alpha[static_cast<size_t>(i)] = img.alpha ? p[3] : static_cast<uint8_t>(255u - luma);
    }
    return out_tip.valid();
#else
    (void)png_path;
    (void)out_tip;
    return false;
#endif
}

bool load_texture_mask_from_png_file(const std::string& png_path, prisma::TextureMask& out_tex) {
#ifdef PRISMA_HAVE_PNG
    std::ifstream f(png_path, std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (bytes.empty()) return false;
    prisma::PngImage img{};
    std::string err;
    if (!prisma::decodePng(bytes.data(), bytes.size(), img, err) ||
        img.width <= 0 || img.height <= 0 || img.bytesPerChannel != 1) {
        return false;
    }
    const int ch = img.alpha ? 4 : 3;
    out_tex.width = img.width;
    out_tex.height = img.height;
    out_tex.level.resize(static_cast<size_t>(img.width * img.height));
    for (int i = 0; i < img.width * img.height; ++i) {
        const uint8_t* p = img.samples.data() + static_cast<size_t>(i * ch);
        const uint8_t luma = static_cast<uint8_t>((77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8);
        out_tex.level[static_cast<size_t>(i)] = img.alpha ? p[3] : static_cast<uint8_t>(255u - luma);
    }
    return out_tex.valid();
#else
    (void)png_path;
    (void)out_tex;
    return false;
#endif
}

bool save_brush_library(const BrushLibrary& lib, const std::filesystem::path& json_path) {
    if (json_path.extension() != ".json") {
        return save_brush_library_db(lib, json_path);
    }
    try {
        std::error_code ec;
        const auto base_dir = json_path.parent_path();
        std::filesystem::create_directories(base_dir, ec);
        const auto assets_dir = base_dir / "brush_assets";

        nlohmann::json folders_arr = nlohmann::json::array();
        for (const auto& f : lib.folders) {
            nlohmann::json fj = {
                {"id", f.id},
                {"name", f.name},
                {"expanded", f.expanded}
            };
            if (!f.shortcut_key.empty()) fj["shortcutKey"] = f.shortcut_key;
            if (!f.last_brush_id.empty()) fj["lastBrushId"] = f.last_brush_id;
            folders_arr.push_back(std::move(fj));
        }

        nlohmann::json presets_arr = nlohmann::json::array();
        for (const auto& p : lib.presets) {
            std::string tip_sidecar;
            std::string dual_tip_sidecar;
            std::string tex_sidecar;
#ifdef PRISMA_HAVE_PNG
            if (p.tip.valid() && p.tip_id.rfind("custom:", 0) == 0) {
                tip_sidecar = sanitize_file_token(p.id) + "_tip.png";
                save_grayscale_png_file(assets_dir / tip_sidecar, p.tip.width, p.tip.height, p.tip.alpha);
            }
            if (p.dual_tip.valid() && p.dual_tip_id.rfind("custom:", 0) == 0) {
                dual_tip_sidecar = sanitize_file_token(p.id) + "_dualtip.png";
                save_grayscale_png_file(assets_dir / dual_tip_sidecar, p.dual_tip.width, p.dual_tip.height, p.dual_tip.alpha);
            }
            if (p.texture.valid() && p.texture_id.rfind("custom:", 0) == 0) {
                tex_sidecar = sanitize_file_token(p.id) + "_tex.png";
                save_grayscale_png_file(assets_dir / tex_sidecar, p.texture.width, p.texture.height, p.texture.level);
            }
#endif
            nlohmann::json pj = {
                {"id", p.id},
                {"name", p.name},
                {"folderId", p.folder_id},
                {"shortcutKey", p.shortcut_key},
                {"favorite", p.favorite},
                {"isBuiltin", p.is_builtin},
                {"isFillPreset", p.is_fill_preset},
                {"fillTolerance", p.fill_tolerance},
                {"size", p.size_px},
                {"atLeastOnePixel", p.at_least_one_pixel},
                {"pressureSize", p.pressure_size},
                {"pressureSizeMin", p.pressure_size_min},
                {"pressureSizeCurve", serialize_curve_json(p.pressure_size_curve)},
                {"speedSize", p.speed_size},
                {"tiltSize", p.tilt_size},
                {"sizeJitter", p.size_jitter},
                {"opacity", p.opacity},
                {"pressureOpacity", p.pressure_opacity},
                {"pressureOpacityMin", p.pressure_opacity_min},
                {"pressureOpacityCurve", serialize_curve_json(p.pressure_opacity_curve)},
                {"speedOpacity", p.speed_opacity},
                {"opacityJitter", p.opacity_jitter},
                {"flow", p.flow},
                {"blendMode", static_cast<int>(p.blend_mode)},
                {"washMode", p.wash_mode},
                {"colorMixing", p.color_mixing},
                {"colorMixingMode", p.color_mixing_mode},
                {"amountOfPaint", p.amount_of_paint},
                {"densityOfPaint", p.density_of_paint},
                {"colorStretch", p.color_stretch},
                {"perceptualMixing", p.perceptual_mixing},
                {"lmsLinearity", p.lms_linearity},
                {"blur", p.blur},
                {"blurLinkSize", p.blur_link_size},
                {"colorJitterPerDab", p.color_jitter_per_dab},
                {"jitterHue", p.jitter_hue},
                {"jitterSat", p.jitter_sat},
                {"jitterLum", p.jitter_lum},
                {"jitterSub", p.jitter_sub},
                {"colorJitterPerStroke", p.color_jitter_per_stroke},
                {"strokeJitterHue", p.stroke_jitter_hue},
                {"strokeJitterSat", p.stroke_jitter_sat},
                {"strokeJitterLum", p.stroke_jitter_lum},
                {"strokeJitterSub", p.stroke_jitter_sub},
                {"antialias", p.antialias},
                {"tipId", p.tip_id},
                {"tipSidecar", tip_sidecar},
                {"hardness", p.hardness},
                {"thickness", p.thickness},
                {"thicknessDirection", p.thickness_direction},
                {"angle", p.angle},
                {"angleFollowDirection", p.angle_follow_direction},
                {"angleTilt", p.angle_tilt},
                {"angleJitter", p.angle_jitter},
                {"rotationRandom", p.rotation_random},
                {"blendPatternByDarken", p.blend_pattern_by_darken},
                {"flipHorizontal", p.flip_horizontal},
                {"flipVertical", p.flip_vertical},
                {"patternOrder", p.pattern_order},
                {"ribbon", p.ribbon},
                {"sprayingEnabled", p.spraying_enabled},
                {"particleSize", p.particle_size},
                {"particleSizeLinkBrush", p.particle_size_link_brush},
                {"particleDensity", p.particle_density},
                {"sprayDeviation", p.spray_deviation},
                {"particleDirectionRandom", p.particle_direction_random},
                {"scatter", p.scatter},
                {"pressureScatter", p.pressure_scatter},
                {"scatterJitter", p.scatter_jitter},
                {"spacing", p.spacing},
                {"adjustDensityByGap", p.adjust_density_by_gap},
                {"splineKind", p.spline_kind},
                {"textureId", p.texture_id},
                {"textureSidecar", tex_sidecar},
                {"textureScale", p.texture_scale},
                {"textureAngle", p.texture_angle},
                {"textureDepth", p.texture_depth},
                {"textureInvert", p.texture_invert},
                {"textureBrightness", p.texture_brightness},
                {"textureContrast", p.texture_contrast},
                {"textureEmphasizeDensity", p.texture_emphasize_density},
                {"textureMode", p.texture_mode},
                {"textureApplyPerPlot", p.texture_apply_per_plot},
                {"dualBrushEnabled", p.dual_brush_enabled},
                {"dualBrushMode", p.dual_brush_mode},
                {"dualTipId", p.dual_tip_id},
                {"dualTipSidecar", dual_tip_sidecar},
                {"dualBrushSize", p.dual_brush_size},
                {"dualLinkMainSize", p.dual_link_main_size},
                {"dualHardness", p.dual_hardness},
                {"dualThickness", p.dual_thickness},
                {"dualAngle", p.dual_angle},
                {"dualSpacing", p.dual_spacing},
                {"dualScatter", p.dual_scatter},
                {"watercolorEdge", p.watercolor_edge},
                {"watercolorRange", p.watercolor_range},
                {"watercolorOpacity", p.watercolor_opacity},
                {"watercolorDarkness", p.watercolor_darkness},
                {"isEraser", p.is_eraser},
                {"eraseAllLayers", p.erase_all_layers},
                {"stabilizer", p.stabilizer},
                {"adjustBySpeed", p.adjust_by_speed},
                {"taper", p.taper},
                {"sharpAngles", p.sharp_angles},
                {"postCorrection", p.post_correction},
                {"postCorrectionStrength", p.post_correction_strength},
                {"startEndTarget", p.start_end_target},
                {"startEndType", p.start_end_type},
                {"startEnabled", p.start_enabled},
                {"startLength", p.start_length},
                {"startRatio", p.start_ratio},
                {"endEnabled", p.end_enabled},
                {"endLength", p.end_length},
                {"endRatio", p.end_ratio},
                {"startEndBySpeed", p.start_end_by_speed},
                {"startEndSizeMin", p.start_end_size_min},
                {"startEndFlowMin", p.start_end_flow_min},
                {"antiOverflow", p.anti_overflow},
                {"antiOverflowTolerance", p.anti_overflow_tolerance},
                {"visibility", serialize_visibility_json(p.visibility)}
            };
            // Written only when the pen actually shapes the mixture, so a preset that does
            // not is the same file it was before this existed.
            if (!p.pressure_mix_color_curve.identity())
                pj["pressureMixColorCurve"] = serialize_curve_json(p.pressure_mix_color_curve);
            if (!p.pressure_mix_blur_curve.identity())
                pj["pressureMixBlurCurve"] = serialize_curve_json(p.pressure_mix_blur_curve);
            if (!p.pressure_texture_curve.identity())
                pj["pressureTextureCurve"] = serialize_curve_json(p.pressure_texture_curve);
            if (!p.pressure_mix_alpha_curve.identity())
                pj["pressureMixAlphaCurve"] = serialize_curve_json(p.pressure_mix_alpha_curve);
            if (!p.pressure_stroke_opacity_curve.identity())
                pj["pressureStrokeOpacityCurve"] = serialize_curve_json(p.pressure_stroke_opacity_curve);
            if (!p.pressure_interval_curve.identity())
                pj["pressureIntervalCurve"] = serialize_curve_json(p.pressure_interval_curve);
            if (!p.pressure_thickness_curve.identity())
                pj["pressureThicknessCurve"] = serialize_curve_json(p.pressure_thickness_curve);
            pj["speedSizeMin"] = p.speed_size_min;
            pj["speedOpacityMin"] = p.speed_opacity_min;
            presets_arr.push_back(std::move(pj));
        }

        nlohmann::json root = {
            {"version", 2},
            {"activePresetId", lib.active_preset_id},
            {"nextCustomSeq", lib.next_custom_seq},
            {"folders", std::move(folders_arr)},
            {"presets", std::move(presets_arr)}
        };

        const auto tmp = json_path.string() + ".tmp";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f << root.dump(2);
            f.flush();
            if (!f.good()) return false;
        }
        std::filesystem::rename(tmp, json_path, ec);
        if (ec) {
            std::filesystem::remove(json_path, ec);
            ec.clear();
            std::filesystem::rename(tmp, json_path, ec);
        }
        return !ec;
    } catch (...) {
        return false;
    }
}

bool load_brush_library(BrushLibrary& out, const std::filesystem::path& json_path) {
    if (json_path.extension() != ".json") {
        return load_brush_library_db(out, json_path);
    }
    build_default_brush_library(out);
    try {
        std::ifstream f(json_path, std::ios::binary);
        if (!f) return false;
        nlohmann::json root = nlohmann::json::parse(f, nullptr, false);
        if (!root.is_object()) return false;

        const auto assets_dir = json_path.parent_path() / "brush_assets";
        out.active_preset_id = root.value("activePresetId", out.active_preset_id);
        out.next_custom_seq = std::max(1u, root.value("nextCustomSeq", out.next_custom_seq));

        if (root.contains("folders") && root["folders"].is_array() && !root["folders"].empty()) {
            std::vector<BrushFolder> loaded_folders;
            for (const auto& fj : root["folders"]) {
                if (!fj.is_object()) continue;
                BrushFolder bf{};
                bf.id = fj.value("id", std::string{});
                bf.name = fj.value("name", std::string{});
                bf.expanded = fj.value("expanded", true);
                bf.shortcut_key = fj.value("shortcutKey", std::string{});
                bf.last_brush_id = fj.value("lastBrushId", std::string{});
                if (!bf.id.empty() && !bf.name.empty()) loaded_folders.push_back(std::move(bf));
            }
            if (!loaded_folders.empty()) out.folders = std::move(loaded_folders);
        }

        if (root.contains("presets") && root["presets"].is_array() && !root["presets"].empty()) {
            std::vector<BrushPreset> loaded_presets;
            for (const auto& pj : root["presets"]) {
                if (!pj.is_object()) continue;
                const std::string pid = pj.value("id", std::string{});
                if (pid.empty()) continue;

                BrushPreset bp{};
                if (const auto* fac = find_factory_brush_preset(pid)) bp = *fac;
                bp.id = pid;
                bp.name = pj.value("name", bp.name.empty() ? pid : bp.name);
                bp.folder_id = pj.value("folderId", bp.folder_id);
                bp.shortcut_key = pj.value("shortcutKey", bp.shortcut_key);
                bp.favorite = pj.value("favorite", bp.favorite);
                bp.is_builtin = pj.value("isBuiltin", find_factory_brush_preset(pid) != nullptr);
                bp.is_fill_preset = pj.value("isFillPreset", bp.is_fill_preset);
                bp.fill_tolerance = std::clamp(pj.value("fillTolerance", bp.fill_tolerance), 0, 255);

                bp.size_px = std::clamp(pj.value("size", bp.size_px), 1.0f, 400.0f);
                bp.at_least_one_pixel = pj.value("atLeastOnePixel", bp.at_least_one_pixel);
                bp.pressure_size = pj.value("pressureSize", bp.pressure_size);
                bp.pressure_size_min = std::clamp(pj.value("pressureSizeMin", bp.pressure_size_min), 0.0f, 1.0f);
                if (pj.contains("pressureSizeCurve")) deserialize_curve_json(pj["pressureSizeCurve"], bp.pressure_size_curve);
                bp.speed_size = pj.value("speedSize", bp.speed_size);
                bp.speed_size_min = std::clamp(pj.value("speedSizeMin", bp.speed_size_min), 0.0f, 1.0f);
                bp.tilt_size = pj.value("tiltSize", bp.tilt_size);
                bp.size_jitter = std::clamp(pj.value("sizeJitter", bp.size_jitter), 0.0f, 1.0f);

                bp.opacity = std::clamp(pj.value("opacity", bp.opacity), 0.01f, 1.0f);
                bp.pressure_opacity = pj.value("pressureOpacity", bp.pressure_opacity);
                bp.pressure_opacity_min = std::clamp(pj.value("pressureOpacityMin", bp.pressure_opacity_min), 0.0f, 1.0f);
                if (pj.contains("pressureOpacityCurve")) deserialize_curve_json(pj["pressureOpacityCurve"], bp.pressure_opacity_curve);
                bp.speed_opacity = pj.value("speedOpacity", bp.speed_opacity);
                bp.speed_opacity_min = std::clamp(pj.value("speedOpacityMin", bp.speed_opacity_min), 0.0f, 1.0f);
                bp.opacity_jitter = std::clamp(pj.value("opacityJitter", bp.opacity_jitter), 0.0f, 1.0f);
                bp.flow = std::clamp(pj.value("flow", bp.flow), 0.01f, 1.0f);
                bp.blend_mode = static_cast<prisma::BlendMode>(pj.value("blendMode", static_cast<int>(bp.blend_mode)));
                bp.wash_mode = pj.value("washMode", bp.wash_mode);
                bp.color_mixing = pj.value("colorMixing", bp.color_mixing);
                bp.color_mixing_mode = std::clamp(pj.value("colorMixingMode", bp.color_mixing_mode), 0, 2);
                bp.amount_of_paint = std::clamp(pj.value("amountOfPaint", bp.amount_of_paint), 0.0f, 1.0f);
                bp.density_of_paint = std::clamp(pj.value("densityOfPaint", bp.density_of_paint), 0.0f, 1.0f);
                bp.color_stretch = std::clamp(pj.value("colorStretch", bp.color_stretch), 0.0f, 1.0f);
                bp.perceptual_mixing = pj.value("perceptualMixing", bp.perceptual_mixing);
                bp.lms_linearity = std::clamp(pj.value("lmsLinearity", bp.lms_linearity), 0, 4);
                bp.blur = std::max(0.0f, pj.value("blur", bp.blur));
                bp.blur_link_size = pj.value("blurLinkSize", bp.blur_link_size);
                if (pj.contains("pressureMixColorCurve")) deserialize_curve_json(pj["pressureMixColorCurve"], bp.pressure_mix_color_curve);
                if (pj.contains("pressureMixBlurCurve")) deserialize_curve_json(pj["pressureMixBlurCurve"], bp.pressure_mix_blur_curve);
                if (pj.contains("pressureTextureCurve")) deserialize_curve_json(pj["pressureTextureCurve"], bp.pressure_texture_curve);
                if (pj.contains("pressureMixAlphaCurve")) deserialize_curve_json(pj["pressureMixAlphaCurve"], bp.pressure_mix_alpha_curve);
                if (pj.contains("pressureStrokeOpacityCurve")) deserialize_curve_json(pj["pressureStrokeOpacityCurve"], bp.pressure_stroke_opacity_curve);
                if (pj.contains("pressureIntervalCurve")) deserialize_curve_json(pj["pressureIntervalCurve"], bp.pressure_interval_curve);
                if (pj.contains("pressureThicknessCurve")) deserialize_curve_json(pj["pressureThicknessCurve"], bp.pressure_thickness_curve);

                bp.color_jitter_per_dab = pj.value("colorJitterPerDab", bp.color_jitter_per_dab);
                bp.jitter_hue = std::clamp(pj.value("jitterHue", bp.jitter_hue), 0.0f, 1.0f);
                bp.jitter_sat = std::clamp(pj.value("jitterSat", bp.jitter_sat), 0.0f, 1.0f);
                bp.jitter_lum = std::clamp(pj.value("jitterLum", bp.jitter_lum), 0.0f, 1.0f);
                bp.jitter_sub = std::clamp(pj.value("jitterSub", bp.jitter_sub), 0.0f, 1.0f);
                bp.color_jitter_per_stroke = pj.value("colorJitterPerStroke", bp.color_jitter_per_stroke);
                bp.stroke_jitter_hue = std::clamp(pj.value("strokeJitterHue", bp.stroke_jitter_hue), 0.0f, 1.0f);
                bp.stroke_jitter_sat = std::clamp(pj.value("strokeJitterSat", bp.stroke_jitter_sat), 0.0f, 1.0f);
                bp.stroke_jitter_lum = std::clamp(pj.value("strokeJitterLum", bp.stroke_jitter_lum), 0.0f, 1.0f);
                bp.stroke_jitter_sub = std::clamp(pj.value("strokeJitterSub", bp.stroke_jitter_sub), 0.0f, 1.0f);

                bp.antialias = std::clamp(pj.value("antialias", bp.antialias), 0, 3);
                bp.tip_id = pj.value("tipId", bp.tip_id);
                bp.hardness = std::clamp(pj.value("hardness", bp.hardness), 0.0f, 1.0f);
                bp.thickness = std::clamp(pj.value("thickness", bp.thickness), 0.05f, 1.0f);
                bp.thickness_direction = std::clamp(pj.value("thicknessDirection", bp.thickness_direction), 0, 1);
                bp.angle = pj.value("angle", bp.angle);
                bp.angle_follow_direction = pj.value("angleFollowDirection", bp.angle_follow_direction);
                bp.angle_tilt = pj.value("angleTilt", bp.angle_tilt);
                bp.angle_jitter = std::clamp(pj.value("angleJitter", bp.angle_jitter), 0.0f, 1.0f);
                bp.rotation_random = std::clamp(pj.value("rotationRandom", bp.rotation_random), 0.0f, 1.0f);
                bp.blend_pattern_by_darken = pj.value("blendPatternByDarken", bp.blend_pattern_by_darken);
                bp.flip_horizontal = std::clamp(pj.value("flipHorizontal", bp.flip_horizontal), 0, 3);
                bp.flip_vertical = std::clamp(pj.value("flipVertical", bp.flip_vertical), 0, 3);
                bp.pattern_order = std::clamp(pj.value("patternOrder", bp.pattern_order), 0, 4);
                bp.ribbon = pj.value("ribbon", bp.ribbon);

                bp.spraying_enabled = pj.value("sprayingEnabled", bp.spraying_enabled);
                bp.particle_size = std::clamp(pj.value("particleSize", bp.particle_size), 1.0f, 120.0f);
                bp.particle_size_link_brush = pj.value("particleSizeLinkBrush", bp.particle_size_link_brush);
                bp.particle_density = std::clamp(pj.value("particleDensity", bp.particle_density), 1, 12);
                bp.spray_deviation = std::clamp(pj.value("sprayDeviation", bp.spray_deviation), 0.0f, 1.0f);
                bp.particle_direction_random = pj.value("particleDirectionRandom", bp.particle_direction_random);
                bp.scatter = std::clamp(pj.value("scatter", bp.scatter), 0.0f, 2.0f);
                bp.pressure_scatter = pj.value("pressureScatter", bp.pressure_scatter);
                bp.scatter_jitter = std::clamp(pj.value("scatterJitter", bp.scatter_jitter), 0.0f, 1.0f);

                bp.spacing = std::clamp(pj.value("spacing", bp.spacing), 0.02f, 2.0f);
                bp.adjust_density_by_gap = pj.value("adjustDensityByGap", bp.adjust_density_by_gap);
                bp.spline_kind = std::clamp(pj.value("splineKind", bp.spline_kind), 0, 1);

                bp.texture_id = pj.value("textureId", bp.texture_id);
                bp.texture_scale = std::clamp(pj.value("textureScale", bp.texture_scale), 0.1f, 8.0f);
                bp.texture_angle = pj.value("textureAngle", bp.texture_angle);
                bp.texture_depth = std::clamp(pj.value("textureDepth", bp.texture_depth), 0.0f, 1.0f);
                bp.texture_invert = pj.value("textureInvert", bp.texture_invert);
                bp.texture_brightness = std::clamp(pj.value("textureBrightness", bp.texture_brightness), -1.0f, 1.0f);
                bp.texture_contrast = std::clamp(pj.value("textureContrast", bp.texture_contrast), -1.0f, 1.0f);
                bp.texture_emphasize_density = pj.value("textureEmphasizeDensity", bp.texture_emphasize_density);
                bp.texture_mode = std::clamp(pj.value("textureMode", bp.texture_mode), 0, 9);
                bp.texture_apply_per_plot = pj.value("textureApplyPerPlot", bp.texture_apply_per_plot);

                bp.dual_brush_enabled = pj.value("dualBrushEnabled", bp.dual_brush_enabled);
                bp.dual_brush_mode = std::clamp(pj.value("dualBrushMode", bp.dual_brush_mode), 0, 4);
                bp.dual_tip_id = pj.value("dualTipId", bp.dual_tip_id);
                bp.dual_brush_size = std::clamp(pj.value("dualBrushSize", bp.dual_brush_size), 2.0f, 400.0f);
                bp.dual_link_main_size = pj.value("dualLinkMainSize", bp.dual_link_main_size);
                bp.dual_hardness = std::clamp(pj.value("dualHardness", bp.dual_hardness), 0.0f, 1.0f);
                bp.dual_thickness = std::clamp(pj.value("dualThickness", bp.dual_thickness), 0.05f, 1.0f);
                bp.dual_angle = pj.value("dualAngle", bp.dual_angle);
                bp.dual_spacing = std::clamp(pj.value("dualSpacing", bp.dual_spacing), 0.02f, 2.0f);
                bp.dual_scatter = std::clamp(pj.value("dualScatter", bp.dual_scatter), 0.0f, 2.0f);

                bp.watercolor_edge = pj.value("watercolorEdge", bp.watercolor_edge);
                bp.watercolor_range = std::clamp(pj.value("watercolorRange", bp.watercolor_range), 1.0f, 12.0f);
                bp.watercolor_opacity = std::clamp(pj.value("watercolorOpacity", bp.watercolor_opacity), 0.0f, 1.0f);
                bp.watercolor_darkness = std::clamp(pj.value("watercolorDarkness", bp.watercolor_darkness), 0.0f, 1.0f);

                bp.is_eraser = pj.value("isEraser", bp.is_eraser);
                bp.erase_all_layers = pj.value("eraseAllLayers", bp.erase_all_layers);
                bp.stabilizer = std::clamp(pj.value("stabilizer", bp.stabilizer), 0, 15);
                bp.adjust_by_speed = pj.value("adjustBySpeed", bp.adjust_by_speed);
                bp.taper = std::clamp(pj.value("taper", bp.taper), 0, 8);
                bp.sharp_angles = pj.value("sharpAngles", bp.sharp_angles);
                bp.post_correction = pj.value("postCorrection", bp.post_correction);
                bp.post_correction_strength = std::clamp(pj.value("postCorrectionStrength", bp.post_correction_strength), 0, 5);

                bp.start_end_target = std::clamp(pj.value("startEndTarget", bp.start_end_target), 0, 3);
                bp.start_end_type = std::clamp(pj.value("startEndType", bp.start_end_type), 0, 2);
                bp.start_enabled = pj.value("startEnabled", bp.start_enabled);
                bp.start_length = std::clamp(pj.value("startLength", bp.start_length), 0.0f, 400.0f);
                bp.start_ratio = std::clamp(pj.value("startRatio", bp.start_ratio), 0.0f, 1.0f);
                bp.end_enabled = pj.value("endEnabled", bp.end_enabled);
                bp.end_length = std::clamp(pj.value("endLength", bp.end_length), 0.0f, 400.0f);
                bp.end_ratio = std::clamp(pj.value("endRatio", bp.end_ratio), 0.0f, 1.0f);
                bp.start_end_by_speed = pj.value("startEndBySpeed", bp.start_end_by_speed);
                bp.start_end_size_min = std::clamp(pj.value("startEndSizeMin", bp.start_end_size_min), 0.0f, 1.0f);
                bp.start_end_flow_min = std::clamp(pj.value("startEndFlowMin", bp.start_end_flow_min), 0.0f, 1.0f);

                bp.anti_overflow = pj.value("antiOverflow", bp.anti_overflow);
                bp.anti_overflow_tolerance = std::clamp(pj.value("antiOverflowTolerance", bp.anti_overflow_tolerance), 1, 255);
                if (pj.contains("visibility")) deserialize_visibility_json(pj["visibility"], bp.visibility);

                resolve_preset_materials(bp);
                const std::string tip_sc = pj.value("tipSidecar", std::string{});
                if (!tip_sc.empty() && bp.tip_id.rfind("custom:", 0) == 0) {
                    load_tip_mask_from_png_file((assets_dir / tip_sc).string(), bp.tip);
                }
                const std::string dtip_sc = pj.value("dualTipSidecar", std::string{});
                if (!dtip_sc.empty() && bp.dual_tip_id.rfind("custom:", 0) == 0) {
                    load_tip_mask_from_png_file((assets_dir / dtip_sc).string(), bp.dual_tip);
                }
                const std::string tex_sc = pj.value("textureSidecar", std::string{});
                if (!tex_sc.empty() && bp.texture_id.rfind("custom:", 0) == 0) {
                    load_texture_mask_from_png_file((assets_dir / tex_sc).string(), bp.texture);
                }
                if (bp.is_fill_preset || bp.id.rfind("fill.", 0) == 0) {
                    // Fill presets now live in the Fill Tool Property bar rather than the brush library.
                    continue;
                }
                if (bp.folder_id == "imported") {
                    // Imported brushes sit at root level outside any folder unless moved by the user.
                    bp.folder_id.clear();
                }
                loaded_presets.push_back(std::move(bp));
            }
            if (!loaded_presets.empty()) {
                out.presets = std::move(loaded_presets);
                // Ensure any new factory presets not yet in an older file are merged in cleanly.
                for (const auto& fac : factory_presets_list()) {
                    if (out.find_preset_index(fac.id) < 0) {
                        out.presets.push_back(fac);
                    }
                }
            }
        }
        // Remove legacy "fill" and "imported" folders and ensure every factory folder referenced by presets exists.
        out.folders.erase(
            std::remove_if(out.folders.begin(), out.folders.end(),
                           [](const BrushFolder& f) { return f.id == "fill" || f.id == "imported"; }),
            out.folders.end());
        BrushLibrary defaults{};
        build_default_brush_library(defaults);
        for (const auto& df : defaults.folders) {
            if (out.find_folder_index(df.id) >= 0) continue;
            bool needed = false;
            for (const auto& pr : out.presets) {
                if (pr.folder_id == df.id) { needed = true; break; }
            }
            if (!needed) continue;
            out.folders.push_back(df);
        }
        if (out.find_preset_index(out.active_preset_id) < 0 && !out.presets.empty()) {
            out.active_preset_id = out.presets.front().id;
        }
        return true;
    } catch (...) {
        return false;
    }
}

void render_engine_stroke_preview_rgba8(const BrushPreset& bp, uint32_t ink_rgba, uint32_t sub_rgba,
                                        int width, int height, std::vector<uint8_t>& out_rgba8) {
    if (width <= 4 || height <= 4) {
        out_rgba8.clear();
        return;
    }
    prisma::Document doc;
    doc.reset(width, height, prisma::PixelFormat{}, 72.0);
    doc.addLayer("Preview", 0);
    doc.setActiveIndex(0);

    prisma::Painter painter;
    painter.setRasterBackend(prisma::RasterBackendKind::Avx2);
    apply_preset_to_painter(bp, sub_rgba, painter);

    // Proportional log2 size scaling so both 2px pens and 300px wash brushes display legibly.
    const float h_scale = static_cast<float>(height) / 68.0f;
    const float scaled_sz = std::clamp(std::log2(std::max(1.0f, bp.size_px) + 1.0f) * 3.1f * h_scale,
                                       1.4f, std::max(4.0f, static_cast<float>(height) * 0.34f));
    if (bp.dual_brush_enabled && !bp.dual_link_main_size && bp.size_px > 0.5f) {
        painter.brush.dualBrushSize = std::max(1.5f, bp.dual_brush_size * (scaled_sz / bp.size_px));
    }
    painter.brush.size = scaled_sz;
    painter.brush.blend = prisma::BlendMode::Normal;
    painter.stabilizer = 0;
    painter.taper = 0;
    painter.brush.antiOverflow = false;

    const uint32_t draw_rgba = bp.is_eraser ? 0xFFEBE6E6u : ink_rgba;
    const int steps = (width <= 160) ? 32 : 72;
    const float pad_x = std::max(6.0f, static_cast<float>(width) * 0.07f);
    const float usable_w = std::max(4.0f, static_cast<float>(width) - pad_x * 2.0f);
    const float mid_y = static_cast<float>(height) * 0.5f;
    const float amp = static_cast<float>(height) * 0.24f;

    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float x = pad_x + t * usable_w;
        const float y = mid_y - std::sin(t * kTwoPiF) * amp;
        const float p = std::clamp(std::sin(t * kPiF), 0.04f, 1.0f);
        const float time_ms = static_cast<float>(i) * 6.0f;
        if (i == 0) painter.begin(doc, x, y, p, draw_rgba, false, time_ms);
        else painter.move(x, y, p, time_ms);
    }
    painter.end();
    painter.syncMaskToHost();
    read_document_rgba8(doc, width, height, out_rgba8);
}

void render_engine_tip_dab_rgba8(const BrushPreset& bp, int width, int height,
                                 std::vector<uint8_t>& out_rgba8) {
    if (width <= 4 || height <= 4) {
        out_rgba8.clear();
        return;
    }
    prisma::Document doc;
    doc.reset(width, height, prisma::PixelFormat{}, 72.0);
    doc.addLayer("Dab", 0);
    doc.setActiveIndex(0);

    prisma::Painter painter;
    painter.setRasterBackend(prisma::RasterBackendKind::Avx2);
    apply_preset_to_painter(bp, 0xFF466EEBu, painter);

    const float scaled_sz = std::clamp(std::log2(std::max(1.0f, bp.size_px) + 1.0f) * 7.2f,
                                       3.0f, static_cast<float>(std::min(width, height)) * 0.62f);
    painter.brush.size = scaled_sz;
    painter.brush.blend = prisma::BlendMode::Normal;
    painter.brush.opacity = 1.0f;
    painter.brush.flow = 1.0f;
    painter.brush.sprayingEnabled = false;
    painter.brush.scatter = 0.0f;
    painter.stabilizer = 0;
    painter.taper = 0;
    painter.dynamics.clear();

    const float cx = static_cast<float>(width) * 0.5f;
    const float cy = static_cast<float>(height) * 0.5f;
    painter.begin(doc, cx, cy, 1.0f, 0xFFF2EEEEu, false, 0.0f);
    painter.end();
    painter.syncMaskToHost();
    read_document_rgba8(doc, width, height, out_rgba8);
}

void EngineBrushPreviewCache::sync_active_previews(prismaui::GpuContext& gpu, const BrushPreset& bp,
                                                   uint32_t ink_rgba, uint32_t sub_rgba) {
    const uint64_t h = bp.preview_hash();
    const uint32_t epoch = gpu.device_epoch();

    constexpr int kBannerW = 440;
    constexpr int kBannerH = 68;
    if (!banner_tex.valid() || banner_hash != h || banner_ink != ink_rgba || banner_epoch != epoch) {
        std::vector<uint8_t> rgba;
        render_engine_stroke_preview_rgba8(bp, ink_rgba, sub_rgba, kBannerW, kBannerH, rgba);
        if (banner_tex.valid()) gpu.destroy_texture(banner_tex);
        banner_tex = gpu.create_rgba8_texture(kBannerW, kBannerH, rgba.data());
        banner_hash = h;
        banner_ink = ink_rgba;
        banner_epoch = epoch;
    }

    constexpr int kDabW = 120;
    constexpr int kDabH = 96;
    if (!dab_tex.valid() || dab_hash != h || dab_epoch != epoch) {
        std::vector<uint8_t> rgba;
        render_engine_tip_dab_rgba8(bp, kDabW, kDabH, rgba);
        if (dab_tex.valid()) gpu.destroy_texture(dab_tex);
        dab_tex = gpu.create_rgba8_texture(kDabW, kDabH, rgba.data());
        dab_hash = h;
        dab_epoch = epoch;
    }
}

void EngineBrushPreviewCache::prewarm_row_thumbs_parallel(const std::vector<BrushPreset>& presets,
                                                          bool dark_theme) {
    struct PendingRow {
        size_t preset_idx = 0;
        uint64_t hash = 0;
        std::vector<uint8_t> rgba8;
    };
    std::vector<PendingRow> pending;
    pending.reserve(presets.size());
    const uint64_t theme_salt = dark_theme ? 0x9E3779B97F4A7C15ULL : 0x517CC1B727220A95ULL;
    for (size_t i = 0; i < presets.size(); ++i) {
        const auto& bp = presets[i];
        const uint64_t h = bp.preview_hash() ^ theme_salt;
        auto it = row_thumbs.find(bp.id);
        if (it == row_thumbs.end() || it->second.hash != h || it->second.rgba8.empty()) {
            pending.push_back({i, h, {}});
        }
    }
    if (pending.empty()) return;

    const uint32_t ink = dark_theme ? 0xFFD7DAD6u : 0xFF1E201Du;
    if (pending.size() >= 2) {
        prisma::PaintThreadPool::instance().parallelFor(pending.size(), 1, [&](size_t j) {
            render_engine_stroke_preview_rgba8(presets[pending[j].preset_idx], ink, 0xFF7EA05Du,
                                               136, 32, pending[j].rgba8);
        });
    } else {
        render_engine_stroke_preview_rgba8(presets[pending[0].preset_idx], ink, 0xFF7EA05Du,
                                           136, 32, pending[0].rgba8);
    }

    for (auto& pr : pending) {
        const auto& bp = presets[pr.preset_idx];
        auto& slot = row_thumbs[bp.id];
        slot.hash = pr.hash;
        slot.width = 136;
        slot.height = 32;
        slot.rgba8 = std::move(pr.rgba8);
        slot.cache_key = "row-stroke-" + bp.id + "-" + std::to_string(pr.hash);
    }
}

const MiniStrokeThumb& EngineBrushPreviewCache::ensure_row_thumb(const BrushPreset& bp, bool dark_theme) {
    const uint64_t h = bp.preview_hash() ^ (dark_theme ? 0x9E3779B97F4A7C15ULL : 0x517CC1B727220A95ULL);
    auto& slot = row_thumbs[bp.id];
    if (slot.hash != h || slot.rgba8.empty()) {
        slot.hash = h;
        slot.width = 136;
        slot.height = 32;
        const uint32_t ink = dark_theme ? 0xFFD7DAD6u : 0xFF1E201Du;
        render_engine_stroke_preview_rgba8(bp, ink, 0xFF7EA05Du, slot.width, slot.height, slot.rgba8);
        slot.cache_key = "row-stroke-" + bp.id + "-" + std::to_string(h);
        slot.tex_epoch = 0;
    }
    return slot;
}

prismaui::TextureHandle EngineBrushPreviewCache::ensure_row_thumb_tex(prismaui::GpuContext& gpu,
                                                                      const BrushPreset& bp,
                                                                      bool dark_theme) {
    const uint64_t h = bp.preview_hash() ^ (dark_theme ? 0x9E3779B97F4A7C15ULL : 0x517CC1B727220A95ULL);
    auto& slot = row_thumbs[bp.id];
    const bool pixels_changed = (slot.hash != h || slot.rgba8.empty());
    if (pixels_changed) {
        slot.hash = h;
        slot.width = 136;
        slot.height = 32;
        const uint32_t ink = dark_theme ? 0xFFD7DAD6u : 0xFF1E201Du;
        render_engine_stroke_preview_rgba8(bp, ink, 0xFF7EA05Du, slot.width, slot.height, slot.rgba8);
        slot.cache_key = "row-stroke-" + bp.id + "-" + std::to_string(h);
    }
    const uint32_t epoch = gpu.device_epoch();
    if (!slot.tex.valid() || slot.tex_epoch != epoch ||
        slot.tex.width != slot.width || slot.tex.height != slot.height) {
        if (slot.tex.valid()) gpu.destroy_texture(slot.tex);
        slot.tex = gpu.create_rgba8_texture(slot.width, slot.height, slot.rgba8.data());
        slot.tex_epoch = epoch;
    } else if (pixels_changed) {
        gpu.update_rgba8_texture(slot.tex, 0, 0, slot.width, slot.height, slot.rgba8.data(), slot.width * 4);
    }
    return slot.tex;
}

void EngineBrushPreviewCache::destroy_gpu(prismaui::GpuContext& gpu) {
    if (banner_tex.valid()) gpu.destroy_texture(banner_tex);
    if (dab_tex.valid()) gpu.destroy_texture(dab_tex);
    for (auto& kv : row_thumbs) {
        if (kv.second.tex.valid()) gpu.destroy_texture(kv.second.tex);
    }
    row_thumbs.clear();
}

} // namespace prisma::desktop
