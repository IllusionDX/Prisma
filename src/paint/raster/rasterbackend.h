#ifndef PRISMA_PAINT_RASTER_RASTERBACKEND_H
#define PRISMA_PAINT_RASTER_RASTERBACKEND_H

#include "paint/brush.h"
#include "paint/intrect.h"
#include "paint/strokemask.h"
#include "paint/texturemask.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace prisma {

class VulkanStrokePool;

// Selectable rasterizer backend for brush dab coverage stamping.
// Every backend implements the exact same canonical IEEE-754 PreparedDab math
// so strokes remain deterministic and numerically equivalent across backends.
enum class RasterBackendKind : int32_t {
    Auto = 0,          // Hybrid: GPU Compute (Vulkan 1.1 -> D3D11 SM 5.0) for heavy batches, AVX2/SSE2 for micro-dabs, Scalar fallback
    Scalar = 1,        // Strict IEEE-754 scalar CPU reference (ground truth)
    Avx2 = 2,          // 8-wide AVX2 SIMD tile-binned CPU backend
    VulkanCompute = 3, // Vulkan 1.1 Compute Shader (GLSL 460 -> SPIR-V 1.3) cross-platform GPU backend
    D3D11Compute = 4,  // Direct3D 11 Compute Shader (HLSL SM 5.0 cs_5_0, FL 11_0/11_1) Windows GPU backend
    Sse2 = 5,          // 4-wide pure SSE2 SIMD tile-binned CPU backend (x86-64 baseline)
};

inline const char* rasterBackendName(RasterBackendKind kind) {
    switch (kind) {
    case RasterBackendKind::Auto: return "Auto";
    case RasterBackendKind::Scalar: return "Scalar";
    case RasterBackendKind::Avx2: return "AVX2";
    case RasterBackendKind::VulkanCompute: return "Vulkan Compute";
    case RasterBackendKind::D3D11Compute: return "D3D11 Compute";
    case RasterBackendKind::Sse2: return "SSE2";
    }
    return "Unknown";
}

// Bit flags stored in PreparedDab::flags (shared with the compute shaders).
inline constexpr uint32_t kDabFlagProfile = 1u << 0;   // the hardness profile is in play

// Canonical 64-byte IEEE-754 round-dab descriptor shared identically across Scalar CPU,
// SSE2, AVX2 SIMD and the compute shaders (GLSL/HLSL StructuredBuffer<PreparedDab>).
struct alignas(16) PreparedDab {
    float x = 0.0f;           // center X in image pixels
    float y = 0.0f;           // center Y in image pixels
    float radius = 0.0f;      // the dab's radius
    float invRadius = 0.0f;   // 1 / radius
    float outer2 = 0.0f;      // dist2 >= outer2 => nothing
    float inner2 = -1.0f;     // dist2 <= inner2 => full scaleAlpha
    float aaBand = 0.0f;      // the AA rim band in pixels (0 = none)
    float profile = 1.0f;     // hardness profile: full inside this fraction of the radius
    float invSpan = 0.0f;     // 1 / (1 - profile)
    float join = 1.0f;        // around this fraction the two quadratic joins meet
    float scaleAlpha = 0.0f;  // clamp(flow, 0, 1) * 255.0f
    uint32_t flags = 0;       // kDabFlag*
    int32_t x0 = 0;           // inclusive pixel bounds
    int32_t y0 = 0;
    int32_t x1 = 0;           // exclusive pixel bounds
    int32_t y1 = 0;

    bool empty() const { return x1 <= x0 || y1 <= y0 || scaleAlpha <= 0.0f; }
};

static_assert(sizeof(PreparedDab) == 64,
              "PreparedDab must stay 64 bytes to match the shader layout");

// Converts brush parameters + dab pose into the canonical PreparedDab contract: the dab's
// radius, the AA rim band, and the hardness profile (full inside `profile` of the radius,
// then two quadratic joins to the rim) when the brush is soft.
inline PreparedDab prepareRoundDab(float x, float y, float radius, float hardness,
                                   float flow, float antialias) {
    PreparedDab out;
    if (radius <= 0.0f || flow <= 0.0f) return out;

    const BrushDab dab = makeBrushDab(radius, hardness, antialias);
    const int x0 = (int)std::floor(x - radius);
    const int x1 = (int)std::ceil(x + radius) + 1;
    const int y0 = (int)std::floor(y - radius);
    const int y1 = (int)std::ceil(y + radius) + 1;
    if (x1 <= x0 || y1 <= y0) return out;

    out.x = x;
    out.y = y;
    out.radius = dab.radius;
    out.invRadius = dab.invRadius;
    out.outer2 = radius * radius;
    out.aaBand = dab.aaBand;
    out.profile = dab.profile;
    out.invSpan = dab.invSpan;
    out.join = dab.join;
    out.scaleAlpha = std::clamp(flow, 0.0f, 1.0f) * 255.0f;
    out.flags = dab.soft ? kDabFlagProfile : 0u;
    // The radius inside which the coverage is known to be one: the profile is still full
    // there and (with an AA class) the rim band has not started.
    float inner = dab.soft ? dab.profile * radius : radius;
    if (dab.aaBand > 0.0f) inner = std::min(inner, radius - dab.aaBand);
    out.inner2 = inner > 0.0f ? inner * inner : -1.0f;
    out.x0 = x0;
    out.y0 = y0;
    out.x1 = x1;
    out.y1 = y1;
    return out;
}

struct RasterCapabilities {
    bool sse2Supported = false;
    bool avx2Supported = false;
    bool gpuComputeSupported = false;
    std::string gpuAdapterName;
    bool d3d11ComputeSupported = false;
    std::string d3d11AdapterName;
};

struct RasterStats {
    uint64_t totalBatches = 0;
    uint64_t totalDabs = 0;
    uint64_t totalTiles = 0;
    uint64_t gpuDispatches = 0;
    uint64_t gpuReadbacks = 0;
    uint64_t avx2Dispatches = 0;
    uint64_t sse2Dispatches = 0;
    uint64_t scalarDispatches = 0;
    double lastBatchMs = 0.0;
};

// Pluggable interchangeable brush rasterization backend.
class BrushRasterBackend {
public:
    virtual ~BrushRasterBackend() = default;

    virtual RasterBackendKind kind() const = 0;
    virtual const char* name() const = 0;
    virtual std::string deviceName() const = 0;
    virtual bool available() const { return true; }

    // Begins a resident stroke session (for GPU backends, keeps touched tiles in
    // DEVICE_LOCAL VRAM across multiple stampRoundBatch calls until sync/end).
    virtual void beginStroke() {}

    // Stamps a batch of canonical round dabs into `mask` using max-blend.
    // When called inside beginStroke()..endStroke(), GPU backends may keep results
    // resident in DEVICE_LOCAL VRAM until syncToHost() or endStroke() is invoked.
    virtual IntRect stampRoundBatch(StrokeMask& mask, const PreparedDab* dabs, size_t count,
                                    const DabTexture& texture) = 0;

    // Lazily copies only tiles modified on the GPU since the last sync back into `mask`.
    // No-op on CPU backends or when no device tiles are dirty.
    virtual void syncToHost(StrokeMask& mask) { (void)mask; }

    // Flushes any remaining dirty device tiles into `mask` and ends the resident stroke.
    virtual void endStroke(StrokeMask& mask) { syncToHost(mask); }

    // Ends the resident GPU stroke WITHOUT reading the stroke mask back to CPU
    // (used after a GPU->GPU commit already baked the mask into VRAM layer tiles).
    virtual void discardStroke() {}

    // True when an active stroke has live coverage tiles resident in DEVICE_LOCAL VRAM.
    virtual bool hasResidentGpuStrokeMask() const { return false; }

    // Returns the per-engine DEVICE_LOCAL VRAM stroke mask pool when an active stroke has
    // GPU-resident tiles, or nullptr otherwise.
    virtual const VulkanStrokePool* residentGpuStrokePool() const { return nullptr; }

    // Stamps a rotated bitmap tip into `mask` using max-blend.
    virtual IntRect stampTip(StrokeMask& mask, float x, float y, float radius,
                             const uint8_t* alpha, int tipW, int tipH,
                             float flow, float angle, const DabTexture& texture);

    const RasterStats& stats() const { return stats_; }
    void resetStats() { stats_ = {}; }

protected:
    RasterStats stats_{};
};

// Backend factory + runtime hardware capability probe (CPUID AVX2 + D3D11 GPU).
class RasterBackendRegistry {
public:
    static RasterCapabilities detectCapabilities();

    // Creates the requested backend. If a hardware backend is unavailable on this
    // machine, cleanly falls back (VulkanCompute -> D3D11Compute -> Avx2 -> Scalar).
    static std::unique_ptr<BrushRasterBackend> create(RasterBackendKind requested);

    // Creates the exact backend or returns nullptr if unavailable (used by tests).
    static std::unique_ptr<BrushRasterBackend> createExact(RasterBackendKind exact);
};

// Internal factories implemented in their respective translation units.
std::unique_ptr<BrushRasterBackend> createScalarRasterBackend();
std::unique_ptr<BrushRasterBackend> createSse2RasterBackend();
std::unique_ptr<BrushRasterBackend> createAvx2RasterBackend();
std::unique_ptr<BrushRasterBackend> createVulkanComputeRasterBackend();
std::unique_ptr<BrushRasterBackend> createD3D11ComputeRasterBackend();
bool cpuSupportsSse2();
bool cpuSupportsAvx2();
bool probeVulkanCompute(std::string& outAdapterName);
bool probeD3D11Compute(std::string& outAdapterName);

} // namespace prisma

#endif // PRISMA_PAINT_RASTER_RASTERBACKEND_H
