#include "paint/raster/rasterbackend.h"

#include <chrono>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
#include <cpuid.h>
#endif

namespace prisma {

bool cpuSupportsSse2() {
#if defined(_M_X64) || defined(__x86_64__)
    return true; // Guaranteed baseline on x86-64.
#elif defined(_MSC_VER) && defined(_M_IX86)
    int info[4] = {0, 0, 0, 0};
    __cpuid(info, 0);
    if (info[0] < 1) return false;
    __cpuid(info, 1);
    return (info[3] & (1 << 26)) != 0; // SSE2 bit in EDX
#elif (defined(__GNUC__) || defined(__clang__)) && defined(__i386__)
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx)) return false;
    return (edx & (1u << 26)) != 0;
#else
    return false;
#endif
}

bool cpuSupportsAvx2() {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    int info[4] = {0, 0, 0, 0};
    __cpuid(info, 0);
    if (info[0] < 7) return false;

    __cpuid(info, 1);
    const bool hasOsXsave = (info[2] & (1 << 27)) != 0;
    const bool hasAvx = (info[2] & (1 << 28)) != 0;
    if (!hasOsXsave || !hasAvx) return false;

    const unsigned long long xcr0 = _xgetbv(0);
    if ((xcr0 & 0x6ull) != 0x6ull) return false;

    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0; // AVX2 bit
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid_max(0, nullptr) || __get_cpuid_max(0, nullptr) < 7) return false;
    __cpuid(1, eax, ebx, ecx, edx);
    if ((ecx & (1u << 27)) == 0 || (ecx & (1u << 28)) == 0) return false;
    unsigned int xcrLo = 0, xcrHi = 0;
    __asm__ volatile("xgetbv" : "=a"(xcrLo), "=d"(xcrHi) : "c"(0));
    if ((xcrLo & 0x6u) != 0x6u) return false;
    __cpuid_count(7, 0, eax, ebx, ecx, edx);
    return (ebx & (1u << 5)) != 0;
#else
    return false;
#endif
}

namespace {

// Hybrid Auto backend: routes heavy batches (large brushes / many tiles) to the GPU
// Compute Shader while keeping tiny single-tile micro-dabs on AVX2 so PCIe roundtrip
// latency never hurts fast 4px inking. Both paths share the exact PreparedDab math.
class HybridAutoRasterBackend final : public BrushRasterBackend {
public:
    HybridAutoRasterBackend(std::unique_ptr<BrushRasterBackend> gpu,
                            std::unique_ptr<BrushRasterBackend> cpu)
        : gpu_(std::move(gpu)), cpu_(std::move(cpu)) {}

    RasterBackendKind kind() const override { return RasterBackendKind::Auto; }
    const char* name() const override { return "Auto"; }

    std::string deviceName() const override {
        if (gpu_ && cpu_)
            return "Auto (" + gpu_->deviceName() + " + " + cpu_->name() + ")";
        if (gpu_) return "Auto (" + gpu_->deviceName() + ")";
        if (cpu_) return "Auto (" + cpu_->deviceName() + ")";
        return "Auto (Scalar)";
    }

    void beginStroke() override {
        // Lazily begin GPU stroke only if a batch actually crosses the GPU threshold,
        // so small AVX2 strokes never touch the Vulkan device lock or allocate GPU buffers.
        if (cpu_) cpu_->beginStroke();
        gpuTouchedInStroke_ = false;
    }

    IntRect stampRoundBatch(StrokeMask& mask, const PreparedDab* dabs, size_t count,
                            const DabTexture& texture) override {
        if (!mask.valid() || !dabs || count == 0) return {};

        bool useGpu = false;
        if (gpu_ && !texture.active()) {
            // Once a stroke goes GPU-resident, keep subsequent batches of the same stroke
            // in DEVICE_LOCAL VRAM to avoid ping-ponging tiles back and forth.
            if (gpuTouchedInStroke_) {
                useGpu = true;
            } else {
                uint64_t area = 0;
                for (size_t i = 0; i < count; ++i) {
                    const PreparedDab& d = dabs[i];
                    if (d.empty()) continue;
                    area += static_cast<uint64_t>(d.x1 - d.x0) * static_cast<uint64_t>(d.y1 - d.y0);
                    if (area >= 65536ull) {
                        useGpu = true;
                        break;
                    }
                }
            }
        }

        if (useGpu) {
            if (!gpuTouchedInStroke_) {
                gpu_->beginStroke();
                gpuTouchedInStroke_ = true;
            }
        } else if (gpu_ && gpuTouchedInStroke_) {
            // Textured fallback mid-stroke: sync GPU tiles into host mask and finish on CPU
            // so the stroke never splits across disconnected CPU and GPU tile sets.
            gpu_->endStroke(mask);
            gpuTouchedInStroke_ = false;
        }

        BrushRasterBackend& active = useGpu ? *gpu_ : *cpu_;
        const IntRect dirty = active.stampRoundBatch(mask, dabs, count, texture);
        const RasterStats& s = active.stats();
        stats_.totalBatches += 1;
        stats_.totalDabs += count;
        stats_.totalTiles = (gpu_ ? gpu_->stats().totalTiles : 0) + (cpu_ ? cpu_->stats().totalTiles : 0);
        stats_.gpuDispatches = gpu_ ? gpu_->stats().gpuDispatches : 0;
        stats_.gpuReadbacks = gpu_ ? gpu_->stats().gpuReadbacks : 0;
        stats_.avx2Dispatches = cpu_ ? cpu_->stats().avx2Dispatches : 0;
        stats_.sse2Dispatches = cpu_ ? cpu_->stats().sse2Dispatches : 0;
        stats_.scalarDispatches = cpu_ ? cpu_->stats().scalarDispatches : 0;
        stats_.lastBatchMs = s.lastBatchMs;
        return dirty;
    }

    void syncToHost(StrokeMask& mask) override {
        if (gpu_ && gpuTouchedInStroke_) {
            gpu_->syncToHost(mask);
            stats_.gpuReadbacks = gpu_->stats().gpuReadbacks;
        }
    }

    void endStroke(StrokeMask& mask) override {
        if (gpu_ && gpuTouchedInStroke_) {
            gpu_->endStroke(mask);
            stats_.gpuReadbacks = gpu_->stats().gpuReadbacks;
        }
        if (cpu_) cpu_->endStroke(mask);
        gpuTouchedInStroke_ = false;
    }

    void discardStroke() override {
        if (gpu_ && gpuTouchedInStroke_) gpu_->discardStroke();
        if (cpu_) cpu_->discardStroke();
        gpuTouchedInStroke_ = false;
    }

    bool hasResidentGpuStrokeMask() const override {
        return gpuTouchedInStroke_ && gpu_ && gpu_->hasResidentGpuStrokeMask();
    }

    const VulkanStrokePool* residentGpuStrokePool() const override {
        return (gpuTouchedInStroke_ && gpu_) ? gpu_->residentGpuStrokePool() : nullptr;
    }

private:
    std::unique_ptr<BrushRasterBackend> gpu_;
    std::unique_ptr<BrushRasterBackend> cpu_;
    bool gpuTouchedInStroke_ = false;
};

} // namespace

RasterCapabilities RasterBackendRegistry::detectCapabilities() {
    static const RasterCapabilities cached = [] {
        RasterCapabilities caps;
        caps.sse2Supported = cpuSupportsSse2();
        caps.avx2Supported = cpuSupportsAvx2();
        caps.gpuComputeSupported = probeVulkanCompute(caps.gpuAdapterName);
        caps.d3d11ComputeSupported = probeD3D11Compute(caps.d3d11AdapterName);
        return caps;
    }();
    return cached;
}

std::unique_ptr<BrushRasterBackend> RasterBackendRegistry::createExact(RasterBackendKind exact) {
    switch (exact) {
    case RasterBackendKind::Scalar:
        return createScalarRasterBackend();
    case RasterBackendKind::Sse2:
        return cpuSupportsSse2() ? createSse2RasterBackend() : nullptr;
    case RasterBackendKind::Avx2:
        return cpuSupportsAvx2() ? createAvx2RasterBackend() : nullptr;
    case RasterBackendKind::VulkanCompute:
        return createVulkanComputeRasterBackend();
    case RasterBackendKind::D3D11Compute:
        return createD3D11ComputeRasterBackend();
    case RasterBackendKind::Auto:
        return create(RasterBackendKind::Auto);
    }
    return nullptr;
}

std::unique_ptr<BrushRasterBackend> RasterBackendRegistry::create(RasterBackendKind requested) {
    auto createBestCpu = []() -> std::unique_ptr<BrushRasterBackend> {
        if (auto avx2 = createExact(RasterBackendKind::Avx2))
            return avx2;
        if (auto sse2 = createExact(RasterBackendKind::Sse2))
            return sse2;
        return createScalarRasterBackend();
    };

    if (requested == RasterBackendKind::Scalar)
        return createScalarRasterBackend();

    if (requested == RasterBackendKind::Sse2) {
        if (auto sse2 = createExact(RasterBackendKind::Sse2))
            return sse2;
        return createScalarRasterBackend();
    }

    if (requested == RasterBackendKind::Avx2)
        return createBestCpu();

    if (requested == RasterBackendKind::VulkanCompute) {
        if (auto gpu = createExact(RasterBackendKind::VulkanCompute))
            return gpu;
        if (auto d3d11 = createExact(RasterBackendKind::D3D11Compute))
            return d3d11;
        return createBestCpu();
    }

    if (requested == RasterBackendKind::D3D11Compute) {
        if (auto d3d11 = createExact(RasterBackendKind::D3D11Compute))
            return d3d11;
        return createBestCpu();
    }

    // Auto: build hybrid GPU (Vulkan 1.1 -> D3D11 SM 5.0) + best CPU (AVX2 -> SSE2 -> Scalar).
    auto cpu = createBestCpu();
    auto gpu = createVulkanComputeRasterBackend();
    if (!gpu)
        gpu = createD3D11ComputeRasterBackend();
    if (gpu)
        return std::make_unique<HybridAutoRasterBackend>(std::move(gpu), std::move(cpu));
    return cpu;
}

} // namespace prisma
