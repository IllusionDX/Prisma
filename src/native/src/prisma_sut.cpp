#include "prisma_internal.h"

#include "paint/parser/sut/sutbrush.h"
#include "paint/parser/sut/sutfile.h"
#include "paint/pngcodec.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

void writeError(char* buf, int32_t len, const std::string& msg) {
    if (!buf || len <= 0) return;
    const size_t n = std::min(msg.size(), static_cast<size_t>(len - 1));
    if (n > 0) std::memcpy(buf, msg.data(), n);
    buf[n] = '\0';
}

char* dupString(const std::string& s) {
    char* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (!p) return nullptr;
    if (!s.empty()) std::memcpy(p, s.data(), s.size());
    p[s.size()] = '\0';
    return p;
}

// Decodes a CSP material PNG into grayscale 0..255 bytes.
// For brush tips (forTip == true): if the PNG has alpha transparency, uses alpha
// modulated by darkness; if opaque (white paper background), uses 255 - luminance.
// For paper textures (forTip == false): uses luminance 0..255.
bool decodeMaterialPng(const std::vector<uint8_t>& pngBytes, bool forTip,
                       uint8_t*& outAlpha, int32_t& outW, int32_t& outH) {
    outAlpha = nullptr;
    outW = 0;
    outH = 0;
    if (pngBytes.empty()) return false;

    prisma::PngImage img;
    std::string err;
    if (!prisma::decodePng(pngBytes.data(), pngBytes.size(), img, err))
        return false;
    if (img.width <= 1 || img.height <= 1 || img.samples.empty())
        return false;

    const int channels = img.alpha ? 4 : 3;
    const int bpc = img.bytesPerChannel == 2 ? 2 : 1;
    const size_t pixelCount = static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
    if (img.samples.size() < pixelCount * static_cast<size_t>(channels * bpc))
        return false;

    auto readChan = [&](size_t idx, int ch) -> uint8_t {
        const size_t off = (idx * static_cast<size_t>(channels) + static_cast<size_t>(ch)) * static_cast<size_t>(bpc);
        return bpc == 2 ? img.samples[off] : img.samples[off];
    };

    bool hasTransparency = false;
    if (forTip && img.alpha) {
        for (size_t i = 0; i < pixelCount; ++i) {
            if (readChan(i, 3) < 250) {
                hasTransparency = true;
                break;
            }
        }
    }

    uint8_t* buf = static_cast<uint8_t*>(std::malloc(pixelCount));
    if (!buf) return false;

    for (size_t i = 0; i < pixelCount; ++i) {
        const uint8_t r = readChan(i, 0);
        const uint8_t g = readChan(i, 1);
        const uint8_t b = readChan(i, 2);
        const uint8_t a = img.alpha ? readChan(i, 3) : 255;
        const int luma = (77 * int(r) + 150 * int(g) + 29 * int(b) + 128) >> 8;

        if (forTip) {
            if (hasTransparency) {
                // CSP transparent tip thumbnails store coverage in alpha (usually black on transparent).
                buf[i] = a;
            } else {
                // Opaque grayscale tip thumbnail: black ink on white paper -> invert luminance.
                buf[i] = static_cast<uint8_t>(255 - luma);
            }
        } else {
            // Texture pattern: bright = high, dark = valley.
            buf[i] = static_cast<uint8_t>(luma);
        }
    }

    outAlpha = buf;
    outW = img.width;
    outH = img.height;
    return true;
}

float* copyCurve(const prisma::Curve& curve, int32_t& outCount) {
    const auto& pts = curve.points();
    if (pts.size() < 2) {
        outCount = 0;
        return nullptr;
    }
    float* arr = static_cast<float*>(std::malloc(pts.size() * 2 * sizeof(float)));
    if (!arr) {
        outCount = 0;
        return nullptr;
    }
    for (size_t i = 0; i < pts.size(); ++i) {
        arr[i * 2] = pts[i].x;
        arr[i * 2 + 1] = pts[i].y;
    }
    outCount = static_cast<int32_t>(pts.size());
    return arr;
}

int32_t mapSutTextureMode(int sutMode) {
    // CSP TextureCompositeMode: 0=Normal, 1=Multiply, 2=Subtract, 3=Compare density, 4=Overlay/Height
    switch (sutMode) {
    case 0: return 0; // Normal
    case 1: return 1; // Multiply
    case 2: return 2; // Subtract
    case 3: return 3; // Compare density
    case 4: return 4; // Height
    default: return 1; // Multiply fallback
    }
}

} // namespace

extern "C" {

PrismaResult prisma_sut_import(const char* path_utf8,
                               PrismaSutBrushData* out_data,
                               char* error_buf, int32_t error_len) {
    if (!path_utf8 || !*path_utf8 || !out_data) {
        writeError(error_buf, error_len, "Invalid arguments to prisma_sut_import.");
        return PRISMA_ERR_INVALID_ARG;
    }
    std::memset(out_data, 0, sizeof(PrismaSutBrushData));

    prisma::SutBrush sut;
    std::string err;
    if (!prisma::readSutFile(path_utf8, sut, err)) {
        writeError(error_buf, error_len, err.empty() ? "Failed to read .sut file." : err);
        return PRISMA_ERR_IO;
    }

    const prisma::SutMapped mapped = prisma::sutMapBrush(sut);
    out_data->name_utf8 = dupString(sut.name.empty() ? "Imported Brush" : sut.name);
    out_data->tool_op = mapped.erase ? 12 : sut.toolOp;
    out_data->size = std::clamp(mapped.brush.size, 1.0f, 1000.0f);
    out_data->hardness = std::clamp(mapped.brush.hardness, 0.0f, 1.0f);
    out_data->opacity = std::clamp(mapped.brush.opacity, 0.01f, 1.0f);
    out_data->flow = std::clamp(mapped.brush.flow, 0.01f, 1.0f);
    out_data->spacing = std::clamp(mapped.brush.spacing, 0.02f, 2.0f);
    out_data->antialias = prisma::antialiasLevel(mapped.brush.antialias);
    out_data->angle = mapped.brush.angle;
    out_data->blend_mode = static_cast<int32_t>(mapped.brush.blend);

    out_data->use_in = sut.useIn ? 1 : 0;
    out_data->in_length = std::max(0.0f, sut.inLength);
    out_data->use_out = sut.useOut ? 1 : 0;
    out_data->out_length = std::max(0.0f, sut.outLength);

    // Extract Size dynamics. The curve already carries the effector's own minimum and
    // maximum - the parser maps them into every point - so the floor the caller applies on
    // top of it is zero: any other value would apply the file's minimum twice.
    if (const auto* d = sut.dynamics.find(prisma::DynParam::Size, prisma::Sensor::Pressure)) {
        out_data->pressure_size = 1;
        out_data->pressure_size_min = 0.0f;
        out_data->size_curve_xy = copyCurve(d->curve, out_data->size_curve_points);
    }
    if (sut.dynamics.find(prisma::DynParam::Size, prisma::Sensor::Speed) != nullptr)
        out_data->speed_size = 1;
    if (const auto* d = sut.dynamics.find(prisma::DynParam::Size, prisma::Sensor::Random)) {
        out_data->size_jitter = std::clamp((1.0f - d->curve.value(0.0f)) * 100.0f, 0.0f, 100.0f);
    }

    // Extract Opacity dynamics; the same goes for its floor, which the curve carries.
    if (const auto* d = sut.dynamics.find(prisma::DynParam::Opacity, prisma::Sensor::Pressure)) {
        out_data->pressure_opacity = 1;
        out_data->pressure_opacity_min = 0.0f;
        out_data->opacity_curve_xy = copyCurve(d->curve, out_data->opacity_curve_points);
    }
    if (sut.dynamics.find(prisma::DynParam::Opacity, prisma::Sensor::Speed) != nullptr)
        out_data->speed_opacity = 1;
    if (const auto* d = sut.dynamics.find(prisma::DynParam::Opacity, prisma::Sensor::Random)) {
        out_data->opacity_jitter = std::clamp((1.0f - d->curve.value(0.0f)) * 100.0f, 0.0f, 100.0f);
    }

    // Extract Angle & Scatter dynamics
    if (sut.dynamics.find(prisma::DynParam::Angle, prisma::Sensor::Direction) != nullptr)
        out_data->angle_follow_direction = 1;
    if (const auto* d = sut.dynamics.find(prisma::DynParam::Angle, prisma::Sensor::Random)) {
        out_data->angle_jitter = std::clamp(d->curve.value(1.0f) * 100.0f, 0.0f, 100.0f);
    }
    if (const auto* d = sut.dynamics.find(prisma::DynParam::Scatter, prisma::Sensor::Random)) {
        out_data->scatter_percent = std::clamp(d->curve.value(1.0f) * 100.0f, 0.0f, 200.0f);
    }

    // Decode custom tip PNG if present
    if (!sut.tipPng.empty()) {
        decodeMaterialPng(sut.tipPng, true, out_data->tip_alpha, out_data->tip_width, out_data->tip_height);
    }

    // Decode custom texture PNG if present
    if (sut.hasTexture && !sut.texturePng.empty()) {
        if (decodeMaterialPng(sut.texturePng, false,
                              out_data->texture_alpha, out_data->texture_width, out_data->texture_height)) {
            out_data->has_texture = 1;
            out_data->texture_scale = std::clamp(sut.textureScale, 0.25f, 4.0f);
            out_data->texture_angle = sut.textureRotate;
            out_data->texture_density = std::clamp(sut.textureDensity, 0.0f, 1.0f);
            out_data->texture_brightness = static_cast<float>(std::clamp(sut.textureBrightness, -100, 100));
            out_data->texture_contrast = static_cast<float>(std::clamp(sut.textureContrast, -100, 100));
            out_data->texture_mode = mapSutTextureMode(sut.textureComposite);
        }
    }

    return PRISMA_OK;
}

void prisma_sut_free(PrismaSutBrushData* data) {
    if (!data) return;
    std::free(data->name_utf8);
    std::free(data->size_curve_xy);
    std::free(data->opacity_curve_xy);
    std::free(data->tip_alpha);
    std::free(data->texture_alpha);
    std::memset(data, 0, sizeof(PrismaSutBrushData));
}

} // extern "C"
