#ifndef PRISMA_PAINT_VIEWPORT_CANVASVIEWPORT_H
#define PRISMA_PAINT_VIEWPORT_CANVASVIEWPORT_H

#include <cstdint>
#include <memory>
#include <string>

namespace prisma {

class Document;

enum class ViewportBackendKind : int32_t {
    Auto = 0,
    Vulkan = 1,
    D3D11 = 2,
    OpenGL3 = 3
};

struct ViewportCamera {
    float panX = 0.0f;       // physical framebuffer pixels: screenX = docX * zoom + panX
    float panY = 0.0f;       // physical framebuffer pixels: screenY = docY * zoom + panY
    float zoom = 1.0f;       // physical pixels per document pixel
    float rotationRad = 0.0f;
    float dpr = 1.0f;        // display scale factor (for crisp cursor line thickness)
    uint32_t flipFlags = 0u; // bit 0 = Flip Horizontal, bit 1 = Flip Vertical
};

enum class ViewportCursorKind : int32_t {
    None = 0,
    BrushRing = 1,
    ZoomIn = 2,
    ZoomOut = 3
};

struct ViewportCursor {
    float x = 0.0f;          // physical framebuffer pixel coords
    float y = 0.0f;
    float radiusPx = 12.0f;  // physical pixel radius
    ViewportCursorKind kind = ViewportCursorKind::None;
    float lineGuideX0 = 0.0f; // optional Shift+Click rubber-band guide (physical px; 0s = off)
    float lineGuideY0 = 0.0f;
    float lineGuideX1 = 0.0f;
    float lineGuideY1 = 0.0f;
};

// Cross-platform native canvas viewport abstraction decoupled from UI framework compositors.
// Backends:
//  - Vulkan 1.1 (VkSwapchainKHR + DEVICE_LOCAL persistent canvas texture + VRAM compositor)
//  - D3D11 (future Windows fallback: AVX2/SSE2 + dirty-tile UpdateSubresource + IDXGISwapChain)
//  - OpenGL 3.3 Core (future cross-platform fallback: AVX2/SSE2 + glTexSubImage2D + quad)
class ICanvasViewport {
public:
    virtual ~ICanvasViewport() = default;

    virtual bool initialize(void* nativeWindowHandle, void* nativeDisplayHandle,
                            int width, int height) = 0;
    virtual void resize(int width, int height) = 0;
    virtual bool present(Document& doc, const ViewportCamera& camera, const ViewportCursor& cursor) = 0;
    virtual void invalidateCanvas() = 0;

    virtual ViewportBackendKind backendKind() const = 0;
    virtual std::string backendName() const = 0;
    virtual void shutdown() = 0;
};

bool isViewportBackendSupported(ViewportBackendKind kind);
std::unique_ptr<ICanvasViewport> createCanvasViewport(ViewportBackendKind preferred);

} // namespace prisma

#endif // PRISMA_PAINT_VIEWPORT_CANVASVIEWPORT_H
