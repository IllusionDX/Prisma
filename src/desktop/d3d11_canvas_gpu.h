#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "paint/document.h"
#include "prismaui/prismaui.h"

namespace prisma::desktop {

struct D3D11ViewportDrawParams {
    prismaui::TextureHandle doc_tex{};
    int doc_width = 0;
    int doc_height = 0;
    float pan_x = 0.0f;
    float pan_y = 0.0f;
    float zoom = 1.0f;
    float rotation_deg = 0.0f;
    bool flipped_h = false;
    bool flipped_v = false;
    float dpi_scale = 1.0f;
    uint32_t ants_phase = 0;
    bool has_selection = false;
};

// Native D3D11 GPU layer compositor and rotated-canvas/marching-ants viewport renderer
// running directly on PrismaUI's ID3D11Device (zero interop, zero readback, zero PCIe upload
// on layer visibility/opacity/blend/clip/folder/correction changes).
class D3D11CanvasGpu {
public:
    D3D11CanvasGpu();
    ~D3D11CanvasGpu();
    D3D11CanvasGpu(D3D11CanvasGpu&&) noexcept;
    D3D11CanvasGpu& operator=(D3D11CanvasGpu&&) noexcept;

    // Returns true if `gpu` is D3D11 FL11+ and `doc` is eligible for GPU compute compositing
    // (RGBA8 format, <= 1 live stroke preview).
    static bool can_composite(const prismaui::GpuContext& gpu, const prisma::Document& doc);

    // Ensures `doc_tex` is allocated with Sampled | Storage usage on `gpu`.
    bool ensure_output_texture(prismaui::GpuContext& gpu, int width, int height,
                               prismaui::TextureHandle& doc_tex, bool& out_recreated);

    // Synchronizes changed layer/mask tiles to persistent VRAM pools and runs the D3D11
    // compute compositor over pending dirty tiles (or full document when `full_populate`).
    // Returns false if D3D11 compute is unavailable so the caller can fall back to CPU.
    bool sync_composite(prismaui::GpuContext& gpu, prisma::Document& doc,
                        prismaui::TextureHandle& doc_tex, bool full_populate);

    // Uploads the 1-channel R8 static selection edge mask ONCE per `selectionRevision()` change.
    // Marching ants phase animation requires 0 bytes uploaded per tick.
    void sync_selection_edge_mask(prismaui::GpuContext& gpu, const prisma::Document& doc);

    // Draws the document quad with arbitrary rotation/flip, screen-space checkerboard,
    // drop shadow, page outline, and GPU-animated marching ants in a single draw call.
    // Returns false if unavailable (caller falls back to Scene::paint_texture).
    bool draw_viewport(prismaui::GpuContext& gpu, prismaui::Rect bounds_px,
                       prismaui::Rect clip_px, const D3D11ViewportDrawParams& params);

    // Telemetry counters for diagnostics & performance tests.
    uint64_t last_uploaded_color_tiles() const noexcept;
    uint64_t last_dispatched_tiles() const noexcept;

    void destroy(prismaui::GpuContext* gpu = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace prisma::desktop
