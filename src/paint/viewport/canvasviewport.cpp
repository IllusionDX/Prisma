#include "paint/viewport/canvasviewport.h"

namespace prisma {

#if defined(PRISMA_HAVE_VULKAN_COMPUTE)
bool isVulkanViewportSupported();
std::unique_ptr<ICanvasViewport> createVulkanViewport();
#endif

bool isD3D11ViewportSupported();
std::unique_ptr<ICanvasViewport> createD3D11Viewport();

bool isOpenGL3ViewportSupported();
std::unique_ptr<ICanvasViewport> createOpenGL3Viewport();

bool isViewportBackendSupported(ViewportBackendKind kind) {
    switch (kind) {
    case ViewportBackendKind::Vulkan:
#if defined(PRISMA_HAVE_VULKAN_COMPUTE)
        return isVulkanViewportSupported();
#else
        return false;
#endif
    case ViewportBackendKind::D3D11:
        return isD3D11ViewportSupported();
    case ViewportBackendKind::OpenGL3:
        return isOpenGL3ViewportSupported();
    case ViewportBackendKind::Auto:
    default:
        return isViewportBackendSupported(ViewportBackendKind::Vulkan) ||
               isViewportBackendSupported(ViewportBackendKind::D3D11) ||
               isViewportBackendSupported(ViewportBackendKind::OpenGL3);
    }
}

std::unique_ptr<ICanvasViewport> createCanvasViewport(ViewportBackendKind preferred) {
    if (preferred == ViewportBackendKind::Vulkan || preferred == ViewportBackendKind::Auto) {
#if defined(PRISMA_HAVE_VULKAN_COMPUTE)
        if (isVulkanViewportSupported()) {
            return createVulkanViewport();
        }
#endif
    }

    if (preferred == ViewportBackendKind::D3D11 || preferred == ViewportBackendKind::Auto) {
        if (isD3D11ViewportSupported()) {
            return createD3D11Viewport();
        }
    }

    if (preferred == ViewportBackendKind::OpenGL3 || preferred == ViewportBackendKind::Auto) {
        if (isOpenGL3ViewportSupported()) {
            return createOpenGL3Viewport();
        }
    }

    return nullptr;
}

} // namespace prisma
