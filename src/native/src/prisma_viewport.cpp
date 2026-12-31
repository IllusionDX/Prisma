#include "prisma_internal.h"
#include "paint/viewport/canvasviewport.h"

#include <cstring>
#include <memory>

struct PrismaViewport {
    PrismaDocument* doc = nullptr;
    std::unique_ptr<prisma::ICanvasViewport> impl;
};

extern "C" {

int32_t prisma_viewport_backend_supported(int32_t backend_kind) {
    return prisma::isViewportBackendSupported(static_cast<prisma::ViewportBackendKind>(backend_kind)) ? 1 : 0;
}

PrismaViewport* prisma_viewport_create(PrismaDocument* doc,
                                       void* native_window_handle,
                                       void* native_display_handle,
                                       int32_t width,
                                       int32_t height,
                                       int32_t preferred_backend) {
    if (!doc || !native_window_handle) return nullptr;
    auto vpImpl = prisma::createCanvasViewport(static_cast<prisma::ViewportBackendKind>(preferred_backend));
    if (!vpImpl) return nullptr;
    if (!vpImpl->initialize(native_window_handle, native_display_handle, width, height)) {
        return nullptr;
    }
    auto* vp = new PrismaViewport();
    vp->doc = doc;
    vp->impl = std::move(vpImpl);
    return vp;
}

void prisma_viewport_destroy(PrismaViewport* vp) {
    if (!vp) return;
    if (vp->impl) vp->impl->shutdown();
    delete vp;
}

void prisma_viewport_resize(PrismaViewport* vp, int32_t width, int32_t height) {
    if (!vp || !vp->impl) return;
    vp->impl->resize(width, height);
}

void prisma_viewport_invalidate(PrismaViewport* vp) {
    if (!vp || !vp->impl) return;
    vp->impl->invalidateCanvas();
}

int32_t prisma_viewport_present(PrismaViewport* vp,
                                const PrismaViewportCamera* camera,
                                const PrismaViewportCursor* cursor) {
    if (!vp || !vp->impl || !vp->doc || !camera) return 0;

    if (vp->impl->backendKind() != prisma::ViewportBackendKind::Vulkan ||
        !vp->doc->doc.willUseGpuCompositorForPreview()) {
        vp->doc->painter.syncMaskToHost();
    }

    prisma::ViewportCamera cam{};
    cam.panX = camera->pan_x;
    cam.panY = camera->pan_y;
    cam.zoom = camera->zoom;
    cam.rotationRad = camera->rotation_rad;
    cam.dpr = camera->dpr;
    cam.flipFlags = static_cast<uint32_t>(camera->flip_flags);

    prisma::ViewportCursor cur{};
    if (cursor) {
        cur.x = cursor->x;
        cur.y = cursor->y;
        cur.radiusPx = cursor->radius_px;
        cur.kind = static_cast<prisma::ViewportCursorKind>(cursor->kind);
        cur.lineGuideX0 = cursor->line_guide_x0;
        cur.lineGuideY0 = cursor->line_guide_y0;
        cur.lineGuideX1 = cursor->line_guide_x1;
        cur.lineGuideY1 = cursor->line_guide_y1;
    }

    return vp->impl->present(vp->doc->doc, cam, cur) ? 1 : 0;
}

int32_t prisma_viewport_backend_kind(const PrismaViewport* vp) {
    if (!vp || !vp->impl) return PRISMA_VIEWPORT_AUTO;
    return static_cast<int32_t>(vp->impl->backendKind());
}

int32_t prisma_viewport_backend_name(const PrismaViewport* vp, char* out_buf, int32_t buf_len) {
    if (!vp || !vp->impl) return 0;
    const std::string name = vp->impl->backendName();
    const int32_t fullLen = static_cast<int32_t>(name.size());
    if (out_buf && buf_len > 0) {
        const int32_t copyLen = std::min(fullLen, buf_len - 1);
        if (copyLen > 0) std::memcpy(out_buf, name.data(), static_cast<size_t>(copyLen));
        out_buf[copyLen] = '\0';
    }
    return fullLen;
}

} // extern "C"
