#pragma once

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include "d3d11_canvas_gpu.h"
#include "paint/document.h"
#include "paint/fill.h"
#include "paint/painter.h"
#include "paint/pixelops.h"
#include "paint/raster/vulkandevice.h"
#include "paint/threadpool.h"
#include "prismaui/prismaui.h"
#include "studio_brushes.h"

namespace prisma::desktop {

enum class ActiveTool : uint8_t {
    Brush = 0,
    Eraser = 1,
    Fill = 2,
    MagicFill = 3,
    Gradient = 4,
    Liquify = 5,
    SelectRect = 6,
    SelectLasso = 7,
    MagicWand = 8,
    Eyedropper = 9,
    Hand = 10
};

// Format indices for ExportOptionsConfig::format_index
// 0=PNG, 1=JPEG, 2=TIFF, 3=JXL, 4=BMP, 5=ICO, 6=PPM, 7=XBM, 8=XPM, 9=PSD, 10=PRISMA, 11=WEBP
struct ExportOptionsConfig {
    int format_index = 0;
    int png_compression = 3;   // 0..9
    bool png_interlaced = false;
    bool png_indexed = false;
    int jpeg_quality = 90;     // 10..100
    bool jpeg_progressive = false;
    bool jpeg_optimized = true;
    int jpeg_subsampling = 2;  // 0=4:4:4, 1=4:2:2, 2=4:2:0
    int tiff_compression = 1;  // 0=None, 1=LZW, 2=PackBits
    int webp_quality = 90;     // 10..100
    bool webp_lossless = false;
    bool keep_alpha = true;
    uint32_t alpha_fill_rgba = 0xFFFFFFFFu;
    bool force_8bit = false;
    bool embed_profile = true;
    bool convert_to_srgb = false;
    bool store_metadata = true;
    bool remember_options = true;

    // Active author profile stamped when store_metadata is true
    std::string author;
    std::string copyright;
    std::string license;
};

// Writes 8-bit straight RGBA samples into a layer at any PixelFormat (RGB/CMYK, 8/16/16F/32F),
// iterating 64x64 tile-by-tile so each non-empty tile does 1 hash lookup instead of 4096 and
// fully transparent tiles allocate zero memory.
inline void write_rgba8_to_layer(prisma::Layer& layer, int ox, int oy, int w, int h,
                                 const uint8_t* rgba8, int channels = 4) {
    if (!rgba8 || w <= 0 || h <= 0) return;
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int TS = prisma::kTileSize;

            const int tx0 = prisma::tileOf(ox);
            const int tx1 = prisma::tileOf(ox + w - 1);
            const int ty0 = prisma::tileOf(oy);
            const int ty1 = prisma::tileOf(oy + h - 1);

            for (int ty = ty0; ty <= ty1; ++ty) {
                const int py0 = std::max(oy, ty * TS);
                const int py1 = std::min(oy + h, (ty + 1) * TS);
                for (int tx = tx0; tx <= tx1; ++tx) {
                    const int px0 = std::max(ox, tx * TS);
                    const int px1 = std::min(ox + w, (tx + 1) * TS);

                    if (channels >= 4) {
                        bool anyOpaque = false;
                        for (int y = py0; y < py1 && !anyOpaque; ++y) {
                            const uint8_t* row = rgba8 + (static_cast<size_t>(y - oy) * static_cast<size_t>(w) +
                                                          static_cast<size_t>(px0 - ox)) * static_cast<size_t>(channels);
                            const int span = px1 - px0;
                            for (int x = 0; x < span; ++x) {
                                if (row[static_cast<size_t>(x) * static_cast<size_t>(channels) + 3u] != 0u) {
                                    anyOpaque = true;
                                    break;
                                }
                            }
                        }
                        if (!anyOpaque) continue;
                    }

                    grid.include(px0, py0);
                    grid.include(px1 - 1, py1 - 1);
                    T* tileData = grid.ensureTile(tx, ty).data();
                    const int dstX0 = px0 - tx * TS;
                    const int span = px1 - px0;

                    if constexpr (BPP == 4 && std::is_same_v<T, uint8_t>) {
                        for (int y = py0; y < py1; ++y) {
                            const uint8_t* srcRow = rgba8 + (static_cast<size_t>(y - oy) * static_cast<size_t>(w) +
                                                             static_cast<size_t>(px0 - ox)) * static_cast<size_t>(channels);
                            uint8_t* dstRow = tileData + (static_cast<size_t>(y - ty * TS) * TS + static_cast<size_t>(dstX0)) * 4u;
                            if (channels == 4) {
                                for (int x = 0; x < span; ++x) {
                                    const uint8_t* sp = srcRow + static_cast<size_t>(x) * 4u;
                                    if (sp[3] == 0u) continue;
                                    uint8_t* dp = dstRow + static_cast<size_t>(x) * 4u;
                                    dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2]; dp[3] = sp[3];
                                }
                            } else {
                                for (int x = 0; x < span; ++x) {
                                    const uint8_t* sp = srcRow + static_cast<size_t>(x) * static_cast<size_t>(channels);
                                    uint8_t* dp = dstRow + static_cast<size_t>(x) * 4u;
                                    dp[0] = sp[0];
                                    dp[1] = (channels >= 2) ? sp[1] : sp[0];
                                    dp[2] = (channels >= 3) ? sp[2] : sp[0];
                                    dp[3] = 255u;
                                }
                            }
                        }
                    } else {
                        for (int y = py0; y < py1; ++y) {
                            const uint8_t* srcRow = rgba8 + (static_cast<size_t>(y - oy) * static_cast<size_t>(w) +
                                                             static_cast<size_t>(px0 - ox)) * static_cast<size_t>(channels);
                            T* dstRow = tileData + (static_cast<size_t>(y - ty * TS) * TS + static_cast<size_t>(dstX0)) * BPP;
                            for (int x = 0; x < span; ++x) {
                                const uint8_t* sp = srcRow + static_cast<size_t>(x) * static_cast<size_t>(channels);
                                const uint32_t r = sp[0];
                                const uint32_t g = (channels >= 2) ? sp[1] : r;
                                const uint32_t b = (channels >= 3) ? sp[2] : r;
                                const uint32_t a = (channels >= 4) ? sp[3] : 255u;
                                if (a == 0u) continue;
                                const uint32_t px = r | (g << 8) | (b << 16) | (a << 24);
                                T ink[BPP - 1] = {};
                                const float alpha = prisma::unpackColor<BPP>(px, ink);
                                T* dp = dstRow + static_cast<size_t>(x) * BPP;
                                for (int c = 0; c < BPP - 1; ++c) dp[c] = ink[c];
                                dp[BPP - 1] = prisma::ChannelOps<T>::fromFloat(alpha);
                            }
                        }
                    }
                }
            }
        },
        layer.pixels.data());
    ++layer.pixelRevision;
}

inline void fill_layer_solid_rgba8(prisma::Layer& layer, int w, int h, uint32_t rgba) {
    if (w <= 0 || h <= 0 || (rgba >> 24) == 0u) return;
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            constexpr int BPP = Grid::kChannels;
            constexpr int TS = prisma::kTileSize;

            grid.include(0, 0);
            grid.include(w - 1, h - 1);

            typename Grid::Tile fullTile(Grid::kTileElements);
            if constexpr (BPP == 4 && std::is_same_v<T, uint8_t>) {
                auto* dst32 = reinterpret_cast<uint32_t*>(fullTile.data());
                std::fill_n(dst32, TS * TS, rgba);
            } else {
                T ink[BPP - 1] = {};
                const float alpha = prisma::unpackColor<BPP>(rgba, ink);
                const T alpha_ch = prisma::ChannelOps<T>::fromFloat(alpha);
                for (int i = 0; i < TS * TS; ++i) {
                    T* dst = fullTile.data() + static_cast<size_t>(i) * BPP;
                    for (int c = 0; c < BPP - 1; ++c) dst[c] = ink[c];
                    dst[BPP - 1] = alpha_ch;
                }
            }

            const int tilesX = (w + TS - 1) / TS;
            const int tilesY = (h + TS - 1) / TS;
            for (int ty = 0; ty < tilesY; ++ty) {
                const int rows = std::min(TS, h - ty * TS);
                for (int tx = 0; tx < tilesX; ++tx) {
                    const int cols = std::min(TS, w - tx * TS);
                    auto& dstTile = grid.ensureTile(tx, ty);
                    if (cols == TS && rows == TS) {
                        std::memcpy(dstTile.data(), fullTile.data(), Grid::kTileBytes);
                    } else {
                        const size_t rowBytes = static_cast<size_t>(cols) * BPP * sizeof(T);
                        for (int r = 0; r < rows; ++r) {
                            std::memcpy(dstTile.data() + static_cast<size_t>(r) * TS * BPP,
                                        fullTile.data() + static_cast<size_t>(r) * TS * BPP,
                                        rowBytes);
                        }
                    }
                }
            }
        },
        layer.pixels.data());
    ++layer.pixelRevision;
}

struct DocumentTab {
    DocumentTab() {
        // Keep stroke masks host-coherent with the dirty-tile compositor so fast zoomed-out
        // strokes never stall on Vulkan VRAM readbacks or stay hidden until pen-up.
        painter.setRasterBackend(prisma::RasterBackendKind::Avx2);
    }

    uint64_t id = 0;
    std::string title = "Untitled";
    std::string file_path;
    prisma::Document doc;
    prisma::Painter painter;

    // Shared GPU texture composited on D3D11/Vulkan compute or uploaded incrementally from CPU
    prismaui::TextureHandle gpu_tex{};
    D3D11CanvasGpu d3d11_gpu;
    bool last_sync_used_gpu_compositor = false;
    bool vulkan_pending_composite = false;
    bool vulkan_pending_full_populate = false;
    bool needs_full_upload = true;

    // Selection marching-ants / contour overlay GPU texture (30Hz animated phase over cached edge pixels)
    prismaui::TextureHandle selection_tex{};
    uint64_t selection_overlay_rev = UINT64_MAX;
    uint32_t selection_overlay_epoch = 0;
    uint32_t ants_phase = 0;
    uint32_t uploaded_ants_phase = UINT32_MAX;
    int selection_mask_w = 0;
    int selection_mask_h = 0;
    int sel_edge_min_x = 0, sel_edge_min_y = 0, sel_edge_max_x = -1, sel_edge_max_y = -1;
    std::vector<uint32_t> selection_edge_coords;

    // Per-layer cached GPU thumbnails (48x36 max, premultiplied RGBA8)
    struct LayerThumbEntry {
        prismaui::TextureHandle color_tex{};
        prismaui::TextureHandle mask_tex{};
        uint64_t last_seen_gen = 0;
        uint64_t cached_pixel_rev = 0;
        uint64_t cached_mask_rev = 0;
        bool dirty = true;
        bool mask_dirty = true;
    };
    std::unordered_map<uint64_t, LayerThumbEntry> layer_thumbs;
    uint64_t thumb_gen = 0;
    std::chrono::steady_clock::time_point last_live_thumb_time{};

    // Viewport camera state
    float zoom = 0.75f;
    prismaui::Vec2 pan{};
    prismaui::Size last_viewport_size{800.0f, 600.0f};
    bool pan_initialized = false;
    bool fit_on_next_layout = false;
    float view_rotation_deg = 0.0f;
    bool view_flipped_h = false;
    bool view_flipped_v = false;

    // Straight-line Shift-click anchor in document coordinates
    bool has_last_stroke_point = false;
    prismaui::Vec2 last_stroke_doc{};

    // Host premultiplied RGBA8 mirror + cached rotated viewport texture (active only when view_rotation_deg != 0)
    std::vector<uint8_t> host_premul_rgba8;
    std::vector<uint8_t> selection_rgba8;
    uint64_t host_content_serial = 1;
    prismaui::TextureHandle rotated_view_tex{};
    int rot_cache_x = 0, rot_cache_y = 0, rot_cache_w = 0, rot_cache_h = 0;
    float rot_cache_zoom = 0.0f, rot_cache_deg = 0.0f;
    prismaui::Vec2 rot_cache_pan{};
    bool rot_cache_fh = false, rot_cache_fv = false;
    uint64_t rot_cache_serial = 0;
    uint64_t rot_cache_sel_rev = UINT64_MAX;
    uint32_t rot_cache_ants_phase = 0;
    uint32_t rot_cache_epoch = 0;

    prismaui::Vec2 doc_to_screen_local(prismaui::Vec2 dp) const {
        const float cx = static_cast<float>(doc.width()) * 0.5f;
        const float cy = static_cast<float>(doc.height()) * 0.5f;
        const float sx = view_flipped_h ? -1.0f : 1.0f;
        const float sy = view_flipped_v ? -1.0f : 1.0f;
        const float fx = sx * (dp.x - cx);
        const float fy = sy * (dp.y - cy);
        const float rad = view_rotation_deg * (3.1415926535f / 180.0f);
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        const float rx = fx * c - fy * s;
        const float ry = fx * s + fy * c;
        return {pan.x + (cx + rx) * zoom, pan.y + (cy + ry) * zoom};
    }

    prismaui::Vec2 screen_local_to_doc(prismaui::Vec2 local) const {
        const float z = std::max(1e-4f, zoom);
        const float cx = static_cast<float>(doc.width()) * 0.5f;
        const float cy = static_cast<float>(doc.height()) * 0.5f;
        const float rx = (local.x - pan.x) / z - cx;
        const float ry = (local.y - pan.y) / z - cy;
        const float rad = view_rotation_deg * (3.1415926535f / 180.0f);
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        const float fx = rx * c + ry * s;
        const float fy = -rx * s + ry * c;
        const float sx = view_flipped_h ? -1.0f : 1.0f;
        const float sy = view_flipped_v ? -1.0f : 1.0f;
        return {cx + sx * fx, cy + sy * fy};
    }

    void set_pan_for_doc_at_local(prismaui::Vec2 dp, prismaui::Vec2 local) {
        const float cx = static_cast<float>(doc.width()) * 0.5f;
        const float cy = static_cast<float>(doc.height()) * 0.5f;
        const float sx = view_flipped_h ? -1.0f : 1.0f;
        const float sy = view_flipped_v ? -1.0f : 1.0f;
        const float fx = sx * (dp.x - cx);
        const float fy = sy * (dp.y - cy);
        const float rad = view_rotation_deg * (3.1415926535f / 180.0f);
        const float c = std::cos(rad);
        const float s = std::sin(rad);
        const float rx = fx * c - fy * s;
        const float ry = fx * s + fy * c;
        pan.x = local.x - (cx + rx) * zoom;
        pan.y = local.y - (cy + ry) * zoom;
    }

    void rotate_view_around_center(float new_deg) {
        while (new_deg > 180.0f) new_deg -= 360.0f;
        while (new_deg <= -180.0f) new_deg += 360.0f;
        if (std::fabs(new_deg) < 0.05f) new_deg = 0.0f;
        const prismaui::Vec2 vc{last_viewport_size.width * 0.5f, last_viewport_size.height * 0.5f};
        const prismaui::Vec2 anchor = screen_local_to_doc(vc);
        view_rotation_deg = new_deg;
        set_pan_for_doc_at_local(anchor, vc);
    }

    void flip_view_around_center(bool horizontal) {
        const prismaui::Vec2 vc{last_viewport_size.width * 0.5f, last_viewport_size.height * 0.5f};
        const prismaui::Vec2 anchor = screen_local_to_doc(vc);
        if (horizontal) view_flipped_h = !view_flipped_h;
        else view_flipped_v = !view_flipped_v;
        set_pan_for_doc_at_local(anchor, vc);
    }

    void fit_to_viewport() {
        const float vw = last_viewport_size.width;
        const float vh = last_viewport_size.height;
        if (vw <= 20.0f || vh <= 20.0f || !doc.valid()) return;
        const float rad = view_rotation_deg * (3.1415926535f / 180.0f);
        const float ac = std::fabs(std::cos(rad));
        const float as = std::fabs(std::sin(rad));
        const float dw = static_cast<float>(std::max(1, doc.width()));
        const float dh = static_cast<float>(std::max(1, doc.height()));
        const float rot_w = std::max(1.0f, dw * ac + dh * as);
        const float rot_h = std::max(1.0f, dw * as + dh * ac);
        const float sx = (vw - 48.0f) / rot_w;
        const float sy = (vh - 48.0f) / rot_h;
        zoom = std::clamp(std::min(sx, sy), 0.08f, 16.0f);
        set_pan_for_doc_at_local({dw * 0.5f, dh * 0.5f}, {vw * 0.5f, vh * 0.5f});
        pan_initialized = true;
    }

    void sync_selection_overlay(prismaui::GpuContext& gpu) {
        if (!doc.valid()) return;
        const bool has_sel = doc.hasActiveSelection();
        if (!has_sel) {
            if (selection_tex.valid()) {
                gpu.destroy_texture(selection_tex);
            }
            selection_rgba8.clear();
            selection_edge_coords.clear();
            selection_overlay_rev = UINT64_MAX;
            uploaded_ants_phase = UINT32_MAX;
            return;
        }
        const uint64_t rev = doc.selectionRevision();
        const uint32_t epoch = gpu.device_epoch();
        const bool rev_changed = (selection_overlay_rev != rev);
        if (selection_tex.valid() && !rev_changed &&
            selection_overlay_epoch == epoch && uploaded_ants_phase == ants_phase) {
            return;
        }

        if (rev_changed || selection_edge_coords.empty() ||
            selection_rgba8.size() != static_cast<size_t>(selection_mask_w) * static_cast<size_t>(selection_mask_h) * 4u) {
            std::vector<uint8_t> mask;
            int mw = 0, mh = 0;
            if (!doc.copyActiveSelectionMaskR8(mask, mw, mh) || mw <= 0 || mh <= 0) {
                if (selection_tex.valid()) gpu.destroy_texture(selection_tex);
                selection_rgba8.clear();
                selection_edge_coords.clear();
                selection_overlay_rev = rev;
                return;
            }
            selection_mask_w = mw;
            selection_mask_h = mh;
            selection_edge_coords.clear();
            sel_edge_min_x = mw; sel_edge_min_y = mh;
            sel_edge_max_x = -1; sel_edge_max_y = -1;
            selection_rgba8.assign(static_cast<size_t>(mw) * static_cast<size_t>(mh) * 4u, 0);

            auto at = [&](int x, int y) -> uint8_t {
                if (x < 0 || y < 0 || x >= mw || y >= mh) return 0u;
                return mask[static_cast<size_t>(y) * static_cast<size_t>(mw) + static_cast<size_t>(x)];
            };
            for (int y = 0; y < mh; ++y) {
                for (int x = 0; x < mw; ++x) {
                    if (at(x, y) < 128u) continue;
                    const bool edge = (at(x - 1, y) < 128u) || (at(x + 1, y) < 128u) ||
                                      (at(x, y - 1) < 128u) || (at(x, y + 1) < 128u);
                    if (edge) {
                        selection_edge_coords.push_back((static_cast<uint32_t>(y) << 16) | static_cast<uint32_t>(x));
                        sel_edge_min_x = std::min(sel_edge_min_x, x);
                        sel_edge_min_y = std::min(sel_edge_min_y, y);
                        sel_edge_max_x = std::max(sel_edge_max_x, x);
                        sel_edge_max_y = std::max(sel_edge_max_y, y);
                    }
                }
            }
        }

        const int mw = selection_mask_w;
        const int mh = selection_mask_h;
        if (mw <= 0 || mh <= 0) return;

        for (uint32_t packed : selection_edge_coords) {
            const int x = static_cast<int>(packed & 0xFFFFu);
            const int y = static_cast<int>(packed >> 16);
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(mw) + static_cast<size_t>(x)) * 4u;
            const bool white_dash = (((x + y + static_cast<int>(ants_phase)) / 4) & 1) == 0;
            if (white_dash) {
                selection_rgba8[idx + 0] = 248;
                selection_rgba8[idx + 1] = 252;
                selection_rgba8[idx + 2] = 250;
                selection_rgba8[idx + 3] = 255;
            } else {
                selection_rgba8[idx + 0] = 18;
                selection_rgba8[idx + 1] = 22;
                selection_rgba8[idx + 2] = 20;
                selection_rgba8[idx + 3] = 255;
            }
        }

        if (!selection_tex.valid() || selection_tex.width != mw || selection_tex.height != mh ||
            selection_tex.device_epoch != epoch) {
            if (selection_tex.valid()) gpu.destroy_texture(selection_tex);
            selection_tex = gpu.create_rgba8_texture(mw, mh, selection_rgba8.data());
        } else if (rev_changed) {
            gpu.update_rgba8_texture(selection_tex, 0, 0, mw, mh, selection_rgba8.data(), mw * 4);
        } else if (sel_edge_max_x >= sel_edge_min_x && sel_edge_max_y >= sel_edge_min_y) {
            // Upload only the tight bounding box of the animated marching-ants contour.
            const int bw = sel_edge_max_x - sel_edge_min_x + 1;
            const int bh = sel_edge_max_y - sel_edge_min_y + 1;
            const uint8_t* src = selection_rgba8.data() +
                (static_cast<size_t>(sel_edge_min_y) * static_cast<size_t>(mw) + static_cast<size_t>(sel_edge_min_x)) * 4u;
            gpu.update_rgba8_texture(selection_tex, sel_edge_min_x, sel_edge_min_y, bw, bh, src, mw * 4);
        }
        selection_overlay_rev = rev;
        selection_overlay_epoch = epoch;
        uploaded_ants_phase = ants_phase;
    }

    void mark_all_thumbs_dirty() {
        for (auto& kv : layer_thumbs) {
            kv.second.dirty = true;
            kv.second.mask_dirty = true;
        }
    }

    void mark_active_thumb_dirty() {
        int idx = doc.activeIndex();
        if (idx < 0 || idx >= doc.count()) return;
        uint64_t lid = doc.layers()[idx].id;
        auto it = layer_thumbs.find(lid);
        if (it != layer_thumbs.end()) {
            it->second.dirty = true;
            it->second.mask_dirty = true;
        }
    }

    prismaui::TextureHandle layer_thumb(uint64_t layer_id) const {
        auto it = layer_thumbs.find(layer_id);
        return (it != layer_thumbs.end()) ? it->second.color_tex : prismaui::TextureHandle{};
    }

    prismaui::TextureHandle layer_mask_thumb(uint64_t layer_id) const {
        auto it = layer_thumbs.find(layer_id);
        return (it != layer_thumbs.end()) ? it->second.mask_tex : prismaui::TextureHandle{};
    }

    void sync_layer_thumbnails(prismaui::GpuContext& gpu) {
        if (!doc.valid()) return;
        const int dw = doc.width();
        const int dh = doc.height();
        if (dw <= 0 || dh <= 0) return;

        const float s = std::min(48.0f / static_cast<float>(dw), 36.0f / static_cast<float>(dh));
        const int tw = std::clamp(static_cast<int>(std::lround(dw * s)), 8, 48);
        const int th = std::clamp(static_cast<int>(std::lround(dh * s)), 8, 36);
        const uint32_t epoch = gpu.device_epoch();

        ++thumb_gen;

        auto sample_layer_rgba8 = [&](const prisma::Layer& layer, std::vector<uint8_t>& out) {
            out.assign(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u, 0);
            std::visit(
                [&](const auto& grid) {
                    using Grid = std::decay_t<decltype(grid)>;
                    using T = typename Grid::Channel;
                    constexpr int BPP = Grid::kChannels;
                    if (grid.empty()) return;

                    const float sx = static_cast<float>(dw) / static_cast<float>(tw);
                    const float sy = static_cast<float>(dh) / static_cast<float>(th);
                    if constexpr (BPP == 4 && std::is_same_v<T, uint8_t>) {
                        for (int y = 0; y < th; ++y) {
                            const int ys[2] = {
                                std::clamp(static_cast<int>((y + 0.25f) * sy), 0, dh - 1),
                                std::clamp(static_cast<int>((y + 0.75f) * sy), 0, dh - 1)
                            };
                            for (int x = 0; x < tw; ++x) {
                                const int xs[2] = {
                                    std::clamp(static_cast<int>((x + 0.25f) * sx), 0, dw - 1),
                                    std::clamp(static_cast<int>((x + 0.75f) * sx), 0, dw - 1)
                                };
                                uint32_t sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0;
                                for (int iy = 0; iy < 2; ++iy) {
                                    const int ty = prisma::tileOf(ys[iy]);
                                    for (int ix = 0; ix < 2; ++ix) {
                                        const auto* tile = grid.tile(prisma::tileOf(xs[ix]), ty);
                                        if (!tile) continue;
                                        const uint8_t* p = tile->data() + Grid::tileOffset(xs[ix], ys[iy]);
                                        const uint32_t a = p[3];
                                        if (a == 0u) continue;
                                        sum_r += p[0] * a;
                                        sum_g += p[1] * a;
                                        sum_b += p[2] * a;
                                        sum_a += a;
                                    }
                                }
                                const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(x)) * 4u;
                                out[idx + 0] = static_cast<uint8_t>((sum_r + 510u) / 1020u);
                                out[idx + 1] = static_cast<uint8_t>((sum_g + 510u) / 1020u);
                                out[idx + 2] = static_cast<uint8_t>((sum_b + 510u) / 1020u);
                                out[idx + 3] = static_cast<uint8_t>((sum_a + 2u) >> 2);
                            }
                        }
                        return;
                    }
                    for (int y = 0; y < th; ++y) {
                        const int py0 = std::clamp(static_cast<int>((y + 0.25f) * sy), 0, dh - 1);
                        const int py1 = std::clamp(static_cast<int>((y + 0.75f) * sy), 0, dh - 1);
                        const int ys[2] = {py0, py1};
                        for (int x = 0; x < tw; ++x) {
                            const int px0 = std::clamp(static_cast<int>((x + 0.25f) * sx), 0, dw - 1);
                            const int px1 = std::clamp(static_cast<int>((x + 0.75f) * sx), 0, dw - 1);
                            const int xs[2] = {px0, px1};

                            float sum_r = 0.0f, sum_g = 0.0f, sum_b = 0.0f, sum_a = 0.0f;
                            for (int iy = 0; iy < 2; ++iy) {
                                const int ty = prisma::tileOf(ys[iy]);
                                for (int ix = 0; ix < 2; ++ix) {
                                    const int tx = prisma::tileOf(xs[ix]);
                                    const auto* tile = grid.tile(tx, ty);
                                    if (!tile) continue;
                                    const T* p = tile->data() + Grid::tileOffset(xs[ix], ys[iy]);
                                    float ch[BPP - 1] = {};
                                    float a = 0.0f;
                                    prisma::loadPixel<BPP, T>(p, ch, a);
                                    a = std::clamp(a, 0.0f, 1.0f);
                                    float rgb_f[3] = {};
                                    if constexpr (BPP == 5) {
                                        prisma::cmykToRgb(ch, rgb_f);
                                    } else {
                                        rgb_f[0] = ch[0];
                                        rgb_f[1] = ch[1];
                                        rgb_f[2] = ch[2];
                                    }
                                    sum_r += std::clamp(rgb_f[0], 0.0f, 1.0f) * a;
                                    sum_g += std::clamp(rgb_f[1], 0.0f, 1.0f) * a;
                                    sum_b += std::clamp(rgb_f[2], 0.0f, 1.0f) * a;
                                    sum_a += a;
                                }
                            }
                            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(x)) * 4u;
                            out[idx + 0] = static_cast<uint8_t>(std::lround(std::clamp(sum_r * 0.25f, 0.0f, 1.0f) * 255.0f));
                            out[idx + 1] = static_cast<uint8_t>(std::lround(std::clamp(sum_g * 0.25f, 0.0f, 1.0f) * 255.0f));
                            out[idx + 2] = static_cast<uint8_t>(std::lround(std::clamp(sum_b * 0.25f, 0.0f, 1.0f) * 255.0f));
                            out[idx + 3] = static_cast<uint8_t>(std::lround(std::clamp(sum_a * 0.25f, 0.0f, 1.0f) * 255.0f));
                        }
                    }
                },
                layer.pixels.data());
        };

        auto sample_mask_rgba8 = [&](const prisma::Layer& layer, std::vector<uint8_t>& out) {
            out.assign(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u, 255);
            const auto* mgrid = std::get_if<prisma::TileGrid<1, uint8_t>>(&layer.mask.data());
            const uint8_t def_v = static_cast<uint8_t>(std::clamp(std::lround(layer.maskDefault * 255.0f), 0l, 255l));
            const float sx = static_cast<float>(dw) / static_cast<float>(tw);
            const float sy = static_cast<float>(dh) / static_cast<float>(th);
            for (int y = 0; y < th; ++y) {
                const int py = std::clamp(static_cast<int>((y + 0.5f) * sy), 0, dh - 1);
                const int ty = prisma::tileOf(py);
                for (int x = 0; x < tw; ++x) {
                    const int px = std::clamp(static_cast<int>((x + 0.5f) * sx), 0, dw - 1);
                    uint8_t v = def_v;
                    if (mgrid) {
                        if (const auto* tile = mgrid->tile(prisma::tileOf(px), ty)) {
                            v = tile->data()[prisma::TileGrid<1, uint8_t>::tileOffset(px, py)];
                        }
                    }
                    const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(x)) * 4u;
                    out[idx + 0] = v;
                    out[idx + 1] = v;
                    out[idx + 2] = v;
                    out[idx + 3] = 255u;
                }
            }
        };

        struct PendingThumbJob {
            size_t layer_idx = 0;
            uint64_t layer_id = 0;
            bool need_color = false;
            bool need_mask = false;
            std::vector<uint8_t> color_rgba;
            std::vector<uint8_t> mask_rgba;
        };
        std::vector<PendingThumbJob> jobs;
        jobs.reserve(doc.layers().size());

        for (size_t li = 0; li < doc.layers().size(); ++li) {
            const auto& layer = doc.layers()[li];
            if (layer.isFolder()) continue;
            auto& entry = layer_thumbs[layer.id];
            entry.last_seen_gen = thumb_gen;

            const bool need_color = entry.dirty ||
                                    entry.cached_pixel_rev != layer.pixelRevision ||
                                    !entry.color_tex.valid() ||
                                    entry.color_tex.width != tw ||
                                    entry.color_tex.height != th ||
                                    entry.color_tex.device_epoch != epoch;
            const bool need_mask = layer.hasMask && (
                                    entry.mask_dirty ||
                                    entry.cached_mask_rev != layer.maskRevision ||
                                    !entry.mask_tex.valid() ||
                                    entry.mask_tex.width != tw ||
                                    entry.mask_tex.height != th ||
                                    entry.mask_tex.device_epoch != epoch);
            if (need_color || need_mask) {
                jobs.push_back({li, layer.id, need_color, need_mask, {}, {}});
            } else if (!layer.hasMask && entry.mask_tex.valid()) {
                gpu.destroy_texture(entry.mask_tex);
            }
        }

        if (jobs.size() >= 4) {
            prisma::PaintThreadPool::instance().parallelFor(jobs.size(), 1, [&](size_t j) {
                auto& job = jobs[j];
                const auto& layer = doc.layers()[job.layer_idx];
                if (job.need_color) sample_layer_rgba8(layer, job.color_rgba);
                if (job.need_mask) sample_mask_rgba8(layer, job.mask_rgba);
            });
        } else {
            for (auto& job : jobs) {
                const auto& layer = doc.layers()[job.layer_idx];
                if (job.need_color) sample_layer_rgba8(layer, job.color_rgba);
                if (job.need_mask) sample_mask_rgba8(layer, job.mask_rgba);
            }
        }

        for (const auto& job : jobs) {
            const auto& layer = doc.layers()[job.layer_idx];
            auto& entry = layer_thumbs[job.layer_id];
            if (job.need_color) {
                if (!entry.color_tex.valid() || entry.color_tex.width != tw ||
                    entry.color_tex.height != th || entry.color_tex.device_epoch != epoch) {
                    if (entry.color_tex.valid()) gpu.destroy_texture(entry.color_tex);
                    entry.color_tex = gpu.create_rgba8_texture(tw, th, job.color_rgba.data());
                } else {
                    gpu.update_rgba8_texture(entry.color_tex, 0, 0, tw, th, job.color_rgba.data(), tw * 4);
                }
                entry.dirty = false;
                entry.cached_pixel_rev = layer.pixelRevision;
            }
            if (job.need_mask) {
                if (!entry.mask_tex.valid() || entry.mask_tex.width != tw ||
                    entry.mask_tex.height != th || entry.mask_tex.device_epoch != epoch) {
                    if (entry.mask_tex.valid()) gpu.destroy_texture(entry.mask_tex);
                    entry.mask_tex = gpu.create_rgba8_texture(tw, th, job.mask_rgba.data());
                } else {
                    gpu.update_rgba8_texture(entry.mask_tex, 0, 0, tw, th, job.mask_rgba.data(), tw * 4);
                }
                entry.mask_dirty = false;
                entry.cached_mask_rev = layer.maskRevision;
            }
        }

        for (auto it = layer_thumbs.begin(); it != layer_thumbs.end();) {
            if (it->second.last_seen_gen != thumb_gen) {
                if (it->second.color_tex.valid()) gpu.destroy_texture(it->second.color_tex);
                if (it->second.mask_tex.valid()) gpu.destroy_texture(it->second.mask_tex);
                it = layer_thumbs.erase(it);
            } else {
                ++it;
            }
        }
    }

    void init_blank(int w, int h, double dpi = prisma::kDefaultDpi,
                    uint32_t bg_rgba = 0xFFFFFFFFu,
                    prisma::PixelFormat fmt = prisma::PixelFormat{}) {
        doc.reset(w, h, fmt, dpi);
#ifdef PRISMA_HAVE_LCMS
        if (fmt.mode == prisma::ColorMode::RGB) {
            doc.setColorSpace(prisma::wellKnownSpace(prisma::WellKnownSpace::SRgb));
        }
#endif
        if ((bg_rgba >> 24) > 0u) {
            prisma::Layer& paper = doc.addLayer("Paper", 0);
            fill_layer_solid_rgba8(paper, w, h, bg_rgba);
            doc.addLayer("Layer 1", 1);
            doc.setActiveIndex(1);
        } else {
            doc.addLayer("Layer 1", 0);
            doc.setActiveIndex(0);
        }
        doc.clearHistory();
        doc.markSaved();
        doc.markAllDirty();
        needs_full_upload = true;
    }

    static bool ensure_vulkan_gpu_adopted(prismaui::GpuContext& gpu) {
        if (gpu.backend_kind() != prismaui::GpuBackendKind::Vulkan) return false;
        prismaui::NativeVulkanHandles vh{};
        if (!gpu.get_native_vulkan_handles(vh) || !vh.device) return false;
        if (prisma::isExternalVulkanDeviceAdopted(vh.device)) return true;
        prisma::ExternalVulkanDeviceDesc desc{};
        desc.instance = vh.instance;
        desc.physicalDevice = vh.physical_device;
        desc.device = vh.device;
        desc.queue = vh.queue;
        desc.queueFamily = vh.queue_family;
        desc.getInstanceProcAddr = vh.get_instance_proc_addr;
        if (!prisma::adoptExternalVulkanDevice(desc)) return false;
        void* dev_ptr = vh.device;
        gpu.add_device_teardown_callback([dev_ptr]() {
            prisma::detachExternalVulkanDevice(dev_ptr);
        });
        return true;
    }

    bool run_vulkan_pre_pass(prismaui::GpuContext& gpu) {
        if (!vulkan_pending_composite || !doc.valid() || !gpu_tex.valid()) return false;
        if (gpu.backend_kind() != prismaui::GpuBackendKind::Vulkan) return false;
        void* cmd = gpu.active_render_encoder();
        void* vk_img = gpu.native_texture_resource(gpu_tex);
        if (!cmd || !vk_img) return false;
        prismaui::NativeVulkanHandles vh{};
        if (!gpu.get_native_vulkan_handles(vh)) return false;

        bool wrote = false;
        // PrismaUI VulkanBackend transitions newly created textures into VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL (5).
        constexpr int kVkImageLayoutShaderReadOnlyOptimal = 5;
        const bool ok = doc.recordGpuCompositeIntoVulkanImage(
            cmd, vk_img, doc.width(), doc.height(),
            kVkImageLayoutShaderReadOnlyOptimal,
            vulkan_pending_full_populate,
            vh.active_frame_fence,
            wrote);
        if (ok) {
            vulkan_pending_composite = false;
            vulkan_pending_full_populate = false;
            needs_full_upload = false;
            if (wrote) ++host_content_serial;
        }
        return ok;
    }

    void sync_gpu_texture(prismaui::GpuContext& gpu) {
        if (!doc.valid()) return;
        const int w = doc.width();
        const int h = doc.height();

        // Fast GPU path (D3D11): composite directly into VRAM on PrismaUI's D3D11 device with persistent
        // per-layer VRAM tile pools (0 bytes uploaded on visibility/opacity/blend/clip/folder toggles!).
        if (D3D11CanvasGpu::can_composite(gpu, doc)) {
            if (needs_full_upload || doc.hasPendingDirtyTiles()) {
                painter.syncMaskToHost();
            }
            if (d3d11_gpu.sync_composite(gpu, doc, gpu_tex, needs_full_upload)) {
                last_sync_used_gpu_compositor = true;
                needs_full_upload = false;
                ++host_content_serial;
                if (!host_premul_rgba8.empty()) {
                    host_premul_rgba8.clear();
                    host_premul_rgba8.shrink_to_fit();
                }
                if (rotated_view_tex.valid()) {
                    gpu.destroy_texture(rotated_view_tex);
                }
                if (selection_tex.valid()) {
                    gpu.destroy_texture(selection_tex);
                    selection_rgba8.clear();
                    selection_rgba8.shrink_to_fit();
                }
                d3d11_gpu.sync_selection_edge_mask(gpu, doc);
                sync_layer_thumbnails(gpu);
                return;
            }
        }

        // Fast GPU path (Vulkan): adopt PrismaUI's VkDevice directly so VulkanLayerCompositor
        // composites dirty tiles directly into gpu_tex's VkImage in canvas.on_pre_pass() with
        // zero readback and zero PCIe uploads on visibility/opacity/blend/clip/folder toggles.
        if (gpu.backend_kind() == prismaui::GpuBackendKind::Vulkan && ensure_vulkan_gpu_adopted(gpu)) {
            const bool need_recreate = !gpu_tex.valid() || gpu_tex.width != w || gpu_tex.height != h ||
                                       gpu_tex.device_epoch != gpu.device_epoch();
            if (need_recreate) {
                if (gpu_tex.valid()) gpu.destroy_texture(gpu_tex);
                gpu_tex = gpu.create_rgba8_texture(w, h, nullptr);
                needs_full_upload = true;
            }
            if (gpu_tex.valid()) {
                if (needs_full_upload || doc.hasPendingDirtyTiles()) {
                    painter.syncMaskToHost();
                    vulkan_pending_composite = true;
                    if (needs_full_upload) vulkan_pending_full_populate = true;
                }
                last_sync_used_gpu_compositor = true;
                if (!host_premul_rgba8.empty()) {
                    host_premul_rgba8.clear();
                    host_premul_rgba8.shrink_to_fit();
                }
                if (rotated_view_tex.valid()) {
                    gpu.destroy_texture(rotated_view_tex);
                }
                sync_layer_thumbnails(gpu);
                sync_selection_overlay(gpu);
                return;
            }
        }

        last_sync_used_gpu_compositor = false;
        const size_t host_bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
        if (!gpu_tex.valid() || gpu_tex.width != w || gpu_tex.height != h ||
            gpu_tex.device_epoch != gpu.device_epoch() || host_premul_rgba8.size() != host_bytes) {
            if (gpu_tex.valid()) gpu.destroy_texture(gpu_tex);
            gpu_tex = gpu.create_rgba8_texture(w, h, nullptr);
            host_premul_rgba8.assign(host_bytes, 0);
            needs_full_upload = true;
        }
        if (!gpu_tex.valid()) return;

        struct DirtyBox { int x, y, w, h; };
        struct UploadCtx {
            uint8_t* host_dst;
            int doc_w;
            int doc_h;
            int tile_count = 0;
            int min_x = 0x7FFFFFFF;
            int min_y = 0x7FFFFFFF;
            int max_x = 0;
            int max_y = 0;
            DirtyBox small_tiles[12]{};
        } uctx{host_premul_rgba8.data(), w, h};

        auto upload_cb = [](void* user, int x, int y, int tw, int th,
                            const uint8_t* premulRgba8, int rowPitchBytes) {
            auto* c = static_cast<UploadCtx*>(user);
            const int cw = std::min(tw, c->doc_w - x);
            const int ch = std::min(th, c->doc_h - y);
            if (cw <= 0 || ch <= 0 || !c->host_dst) return;
            for (int ry = 0; ry < ch; ++ry) {
                std::memcpy(c->host_dst + (static_cast<size_t>(y + ry) * static_cast<size_t>(c->doc_w) +
                                           static_cast<size_t>(x)) * 4u,
                            premulRgba8 + static_cast<size_t>(ry) * static_cast<size_t>(rowPitchBytes),
                            static_cast<size_t>(cw) * 4u);
            }
            if (c->tile_count < 12) {
                c->small_tiles[c->tile_count] = {x, y, cw, ch};
            }
            ++c->tile_count;
            c->min_x = std::min(c->min_x, x);
            c->min_y = std::min(c->min_y, y);
            c->max_x = std::max(c->max_x, x + cw);
            c->max_y = std::max(c->max_y, y + ch);
        };

        if (needs_full_upload || doc.hasPendingDirtyTiles()) {
            painter.syncMaskToHost();
            doc.consumeViewportDirtyTilesPremulRgba8(needs_full_upload, upload_cb, &uctx);
            if (uctx.tile_count > 0) {
                const int host_stride = w * 4;
                if (uctx.tile_count <= 12) {
                    // Few dirty tiles (live stroke): upload individual 128x128 tiles directly
                    for (int i = 0; i < uctx.tile_count; ++i) {
                        const auto& b = uctx.small_tiles[i];
                        const uint8_t* src = host_premul_rgba8.data() +
                            (static_cast<size_t>(b.y) * static_cast<size_t>(w) + static_cast<size_t>(b.x)) * 4u;
                        gpu.update_rgba8_texture(gpu_tex, b.x, b.y, b.w, b.h, src, host_stride);
                    }
                } else {
                    // Many dirty tiles (layer visibility toggle / Paper / fill): coalesce into
                    // a single GPU subresource update instead of hundreds of per-tile stalls.
                    const int bw = uctx.max_x - uctx.min_x;
                    const int bh = uctx.max_y - uctx.min_y;
                    if (bw > 0 && bh > 0) {
                        const uint8_t* src = host_premul_rgba8.data() +
                            (static_cast<size_t>(uctx.min_y) * static_cast<size_t>(w) + static_cast<size_t>(uctx.min_x)) * 4u;
                        gpu.update_rgba8_texture(gpu_tex, uctx.min_x, uctx.min_y, bw, bh, src, host_stride);
                    }
                }
            }
            needs_full_upload = false;
            ++host_content_serial;
        }
        sync_layer_thumbnails(gpu);
        if (gpu.backend_kind() == prismaui::GpuBackendKind::D3D11) {
            d3d11_gpu.sync_selection_edge_mask(gpu, doc);
        } else {
            sync_selection_overlay(gpu);
        }
    }

    // Updates `rotated_view_tex` over the visible viewport sub-rectangle `lx..lx+lw, ly..ly+lh`
    // using 16.16 fixed-point scanline stepping when `view_rotation_deg != 0`.
    void sync_rotated_view_texture(prismaui::GpuContext& gpu, int lx, int ly, int lw, int lh) {
        if (lw <= 0 || lh <= 0 || !doc.valid() || host_premul_rgba8.empty()) return;
        const uint32_t epoch = gpu.device_epoch();
        const uint64_t sel_rev = doc.hasActiveSelection() ? selection_overlay_rev : UINT64_MAX;

        if (rotated_view_tex.valid() &&
            rot_cache_epoch == epoch &&
            rot_cache_x == lx && rot_cache_y == ly &&
            rot_cache_w == lw && rot_cache_h == lh &&
            std::fabs(rot_cache_zoom - zoom) < 1e-5f &&
            std::fabs(rot_cache_deg - view_rotation_deg) < 1e-4f &&
            std::fabs(rot_cache_pan.x - pan.x) < 0.05f &&
            std::fabs(rot_cache_pan.y - pan.y) < 0.05f &&
            rot_cache_fh == view_flipped_h &&
            rot_cache_fv == view_flipped_v &&
            rot_cache_serial == host_content_serial &&
            rot_cache_sel_rev == sel_rev &&
            (sel_rev == UINT64_MAX || rot_cache_ants_phase == ants_phase)) {
            return;
        }

        const int dw = doc.width();
        const int dh = doc.height();
        const prismaui::Vec2 d00 = screen_local_to_doc({static_cast<float>(lx) + 0.5f, static_cast<float>(ly) + 0.5f});
        const prismaui::Vec2 d10 = screen_local_to_doc({static_cast<float>(lx) + 1.5f, static_cast<float>(ly) + 0.5f});
        const prismaui::Vec2 d01 = screen_local_to_doc({static_cast<float>(lx) + 0.5f, static_cast<float>(ly) + 1.5f});

        const int32_t du_dx = static_cast<int32_t>(std::lround((d10.x - d00.x) * 65536.0f));
        const int32_t dv_dx = static_cast<int32_t>(std::lround((d10.y - d00.y) * 65536.0f));
        const int32_t du_dy = static_cast<int32_t>(std::lround((d01.x - d00.x) * 65536.0f));
        const int32_t dv_dy = static_cast<int32_t>(std::lround((d01.y - d00.y) * 65536.0f));
        int32_t row_u = static_cast<int32_t>(std::lround(d00.x * 65536.0f));
        int32_t row_v = static_cast<int32_t>(std::lround(d00.y * 65536.0f));

        const uint8_t* src = host_premul_rgba8.data();
        const bool has_sel = (sel_rev != UINT64_MAX) &&
                             (selection_rgba8.size() == static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4u);
        const uint8_t* sel_src = has_sel ? selection_rgba8.data() : nullptr;
        const bool nearest = (zoom >= 2.5f);

        std::vector<uint8_t> out(static_cast<size_t>(lw) * static_cast<size_t>(lh) * 4u, 0);
        const int32_t max_u_fp = dw << 16;
        const int32_t max_v_fp = dh << 16;

        for (int y = 0; y < lh; ++y) {
            int32_t u = row_u;
            int32_t v = row_v;
            uint8_t* dst = out.data() + static_cast<size_t>(y) * static_cast<size_t>(lw) * 4u;
            const int sy_chk = ((ly + y) / 10) & 1;

            for (int x = 0; x < lw; ++x, u += du_dx, v += dv_dx, dst += 4) {
                if (static_cast<uint32_t>(u) >= static_cast<uint32_t>(max_u_fp) ||
                    static_cast<uint32_t>(v) >= static_cast<uint32_t>(max_v_fp)) {
                    continue;
                }
                const int ix = u >> 16;
                const int iy = v >> 16;
                uint32_t pr = 0, pg = 0, pb = 0, pa = 0;

                if (nearest) {
                    const uint8_t* p = src + (static_cast<size_t>(iy) * static_cast<size_t>(dw) + static_cast<size_t>(ix)) * 4u;
                    pr = p[0]; pg = p[1]; pb = p[2]; pa = p[3];
                } else {
                    const int sb_u = u - 32768;
                    const int sb_v = v - 32768;
                    const int x0 = std::clamp(sb_u >> 16, 0, dw - 1);
                    const int y0 = std::clamp(sb_v >> 16, 0, dh - 1);
                    const int x1 = std::min(x0 + 1, dw - 1);
                    const int y1 = std::min(y0 + 1, dh - 1);
                    const uint32_t fx = (sb_u < 0) ? 0u : static_cast<uint32_t>((sb_u >> 8) & 0xFF);
                    const uint32_t fy = (sb_v < 0) ? 0u : static_cast<uint32_t>((sb_v >> 8) & 0xFF);
                    const uint32_t w00 = (256u - fx) * (256u - fy);
                    const uint32_t w10 = fx * (256u - fy);
                    const uint32_t w01 = (256u - fx) * fy;
                    const uint32_t w11 = fx * fy;
                    const uint8_t* p00 = src + (static_cast<size_t>(y0) * dw + x0) * 4u;
                    const uint8_t* p10 = src + (static_cast<size_t>(y0) * dw + x1) * 4u;
                    const uint8_t* p01 = src + (static_cast<size_t>(y1) * dw + x0) * 4u;
                    const uint8_t* p11 = src + (static_cast<size_t>(y1) * dw + x1) * 4u;
                    pr = (p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11 + 32768u) >> 16;
                    pg = (p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11 + 32768u) >> 16;
                    pb = (p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11 + 32768u) >> 16;
                    pa = (p00[3] * w00 + p10[3] * w10 + p01[3] * w01 + p11[3] * w11 + 32768u) >> 16;
                }

                // Screen-space 10px checkerboard underneath premultiplied document pixel
                const uint32_t bg = ((((lx + x) / 10) & 1) ^ sy_chk) ? 0xADu : 0xCFu;
                const uint32_t inv_a = 255u - std::min(255u, pa);
                uint32_t out_r = std::min(255u, pr + (bg * inv_a + 127u) / 255u);
                uint32_t out_g = std::min(255u, pg + (bg * inv_a + 127u) / 255u);
                uint32_t out_b = std::min(255u, pb + (bg * inv_a + 127u) / 255u);

                if (sel_src) {
                    const uint8_t* sp = sel_src + (static_cast<size_t>(iy) * static_cast<size_t>(dw) + static_cast<size_t>(ix)) * 4u;
                    if (sp[3] > 0) {
                        out_r = sp[0]; out_g = sp[1]; out_b = sp[2];
                    }
                }
                dst[0] = static_cast<uint8_t>(out_r);
                dst[1] = static_cast<uint8_t>(out_g);
                dst[2] = static_cast<uint8_t>(out_b);
                dst[3] = 255u;
            }
            row_u += du_dy;
            row_v += dv_dy;
        }

        if (!rotated_view_tex.valid() || rotated_view_tex.width != lw ||
            rotated_view_tex.height != lh || rotated_view_tex.device_epoch != epoch) {
            if (rotated_view_tex.valid()) gpu.destroy_texture(rotated_view_tex);
            rotated_view_tex = gpu.create_rgba8_texture(lw, lh, out.data());
        } else {
            gpu.update_rgba8_texture(rotated_view_tex, 0, 0, lw, lh, out.data(), lw * 4);
        }
        rot_cache_epoch = epoch;
        rot_cache_x = lx; rot_cache_y = ly;
        rot_cache_w = lw; rot_cache_h = lh;
        rot_cache_zoom = zoom;
        rot_cache_deg = view_rotation_deg;
        rot_cache_pan = pan;
        rot_cache_fh = view_flipped_h;
        rot_cache_fv = view_flipped_v;
        rot_cache_serial = host_content_serial;
        rot_cache_sel_rev = sel_rev;
        rot_cache_ants_phase = ants_phase;
    }

    void destroy_gpu(prismaui::GpuContext& gpu) {
        d3d11_gpu.destroy(&gpu);
        if (gpu_tex.valid()) gpu.destroy_texture(gpu_tex);
        if (selection_tex.valid()) gpu.destroy_texture(selection_tex);
        if (rotated_view_tex.valid()) gpu.destroy_texture(rotated_view_tex);
        for (auto& kv : layer_thumbs) {
            if (kv.second.color_tex.valid()) gpu.destroy_texture(kv.second.color_tex);
            if (kv.second.mask_tex.valid()) gpu.destroy_texture(kv.second.mask_tex);
        }
        layer_thumbs.clear();
        host_premul_rgba8.clear();
        selection_rgba8.clear();
    }
};

inline uint32_t pack_rgba8(prismaui::Color c) {
    auto clamp_u8 = [](float v) -> uint32_t {
        return static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };
    return clamp_u8(c.r) | (clamp_u8(c.g) << 8) | (clamp_u8(c.b) << 16) | (clamp_u8(c.a) << 24);
}

inline prismaui::Color unpack_rgba8(uint32_t px) {
    return {
        static_cast<float>((px >> 0) & 0xFFu) / 255.0f,
        static_cast<float>((px >> 8) & 0xFFu) / 255.0f,
        static_cast<float>((px >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((px >> 24) & 0xFFu) / 255.0f
    };
}

inline prismaui::Color hsv_to_rgb(float h_deg, float s, float v) {
    float h = std::fmod(std::fmod(h_deg, 360.0f) + 360.0f, 360.0f) / 60.0f;
    float c = v * s;
    float x = c * (1.0f - std::fabs(std::fmod(h, 2.0f) - 1.0f));
    float m = v - c;
    float r = 0, g = 0, b = 0;
    if (h < 1.0f)      { r = c; g = x; b = 0; }
    else if (h < 2.0f) { r = x; g = c; b = 0; }
    else if (h < 3.0f) { r = 0; g = c; b = x; }
    else if (h < 4.0f) { r = 0; g = x; b = c; }
    else if (h < 5.0f) { r = x; g = 0; b = c; }
    else               { r = c; g = 0; b = x; }
    return {r + m, g + m, b + m, 1.0f};
}

inline void rgb_to_hsv(prismaui::Color c, float& h_deg, float& s, float& v) {
    float mx = std::max({c.r, c.g, c.b});
    float mn = std::min({c.r, c.g, c.b});
    float d = mx - mn;
    v = mx;
    s = (mx > 1e-5f) ? (d / mx) : 0.0f;
    if (d < 1e-5f) {
        h_deg = 0.0f;
    } else if (mx == c.r) {
        h_deg = 60.0f * std::fmod(((c.g - c.b) / d), 6.0f);
    } else if (mx == c.g) {
        h_deg = 60.0f * (((c.b - c.r) / d) + 2.0f);
    } else {
        h_deg = 60.0f * (((c.r - c.g) / d) + 4.0f);
    }
    if (h_deg < 0.0f) h_deg += 360.0f;
}

} // namespace prisma::desktop
