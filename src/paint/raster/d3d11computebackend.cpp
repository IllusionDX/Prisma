#include "paint/raster/rasterbackend.h"
#include "paint/raster/tilebinning.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace prisma {

namespace {

constexpr uint32_t kTileWords = (kTileSize * kTileSize) / 4u; // 1024 uint32 words = 4096 bytes
constexpr uint32_t kTileBytes = kTileSize * kTileSize;        // 4096 bytes

template <typename T>
class ComRef {
public:
    ComRef() = default;
    ~ComRef() { reset(); }
    ComRef(const ComRef&) = delete;
    ComRef& operator=(const ComRef&) = delete;
    ComRef(ComRef&& o) noexcept : ptr_(o.ptr_) { o.ptr_ = nullptr; }
    ComRef& operator=(ComRef&& o) noexcept {
        if (this != &o) { reset(); ptr_ = o.ptr_; o.ptr_ = nullptr; }
        return *this;
    }

    void reset() {
        if (ptr_) { ptr_->Release(); ptr_ = nullptr; }
    }
    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    T** put() { reset(); return &ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

// 1:1 HLSL SM 5.0 (cs_5_0) port of shaders/round_dab.comp.
// Uses `precise` (IEEE-754 strict no-contraction) so output matches Scalar, AVX2, and Vulkan Compute <= 1.
constexpr const char* kRoundDabHlsl = R"HLSL(
struct PreparedDab {
    float x;
    float y;
    float radius;
    float invRadius;
    float outer2;
    float inner2;
    float aaBand;
    float profile;
    float invSpan;
    float join;
    float scaleAlpha;
    uint  flags;
    int   x0;
    int   y0;
    int   x1;
    int   y1;
};

struct TileJob {
    int  tx;
    int  ty;
    uint dabStart;
    uint dabCount;
    uint tileSlot;
    uint pad0;
    uint pad1;
    uint pad2;
};

StructuredBuffer<PreparedDab> dabs : register(t0);
StructuredBuffer<TileJob>     jobs : register(t1);
StructuredBuffer<uint>        dabIndices : register(t2);
RWStructuredBuffer<uint>      tileWords : register(u0);

cbuffer DispatchConstants : register(b0) {
    uint jobCount;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

uint evalDabPixel(PreparedDab d, int px, int py) {
    if (px < d.x0 || px >= d.x1 || py < d.y0 || py >= d.y1) {
        return 0u;
    }

    precise float dx = (float(px) + 0.5) - d.x;
    precise float dy = (float(py) + 0.5) - d.y;
    precise float dx2 = dx * dx;
    precise float dy2 = dy * dy;
    precise float dist2 = dx2 + dy2;
    if (dist2 >= d.outer2) {
        return 0u;
    }

    precise float val = d.scaleAlpha;
    if (dist2 > d.inner2) {
        precise float dist = sqrt(dist2);
        precise float cov = 1.0;
        if ((d.flags & 1u) != 0u) {
            precise float dn = dist * d.invRadius;
            if (dn > d.profile) {
                precise float e = (dn - d.profile) * d.invSpan;
                precise float oneMinusE = 1.0 - e;
                precise float hi = (2.0 * oneMinusE) * oneMinusE;
                precise float lo = 1.0 - (2.0 * e) * e;
                cov = dn >= d.join ? hi : lo;
            }
        }
        if (d.aaBand > 0.0) {
            precise float rim = (d.radius - dist) / d.aaBand;
            if (rim < 1.0) {
                cov *= rim > 0.0 ? rim : 0.0;
            }
        }
        val = cov * d.scaleAlpha;
    }

    precise float clamped = clamp(val, 0.0, 255.0);
    return uint(clamped);
}

[numthreads(16, 8, 1)]
void CSMain(uint3 gid : SV_GroupID, uint3 dtid : SV_DispatchThreadID) {
    uint jobIdx = gid.z;
    if (jobIdx >= jobCount) {
        return;
    }

    TileJob job = jobs[jobIdx];
    uint wordCol = dtid.x; // 0..15 (4 pixels per uint32)
    uint localY  = dtid.y; // 0..63
    if (wordCol >= 16u || localY >= 64u) {
        return;
    }

    uint wordOffset = job.tileSlot * 1024u + localY * 16u + wordCol;
    uint packed = tileWords[wordOffset];

    uint c0 = (packed >>  0u) & 0xFFu;
    uint c1 = (packed >>  8u) & 0xFFu;
    uint c2 = (packed >> 16u) & 0xFFu;
    uint c3 = (packed >> 24u) & 0xFFu;

    int baseX = job.tx * 64 + int(wordCol * 4u);
    int py    = job.ty * 64 + int(localY);

    uint endIdx = job.dabStart + job.dabCount;
    for (uint i = job.dabStart; i < endIdx; ++i) {
        PreparedDab d = dabs[dabIndices[i]];
        c0 = max(c0, evalDabPixel(d, baseX + 0, py));
        c1 = max(c1, evalDabPixel(d, baseX + 1, py));
        c2 = max(c2, evalDabPixel(d, baseX + 2, py));
        c3 = max(c3, evalDabPixel(d, baseX + 3, py));
    }

    tileWords[wordOffset] = (c0 & 0xFFu) |
                            ((c1 & 0xFFu) << 8u) |
                            ((c2 & 0xFFu) << 16u) |
                            ((c3 & 0xFFu) << 24u);
}
)HLSL";

std::string wideToUtf8(const wchar_t* wstr) {
    if (!wstr || !*wstr) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

// Process-wide shared D3D11 FL 11_0+ compute device & compiled cs_5_0 shader.
// Per-engine D3D11ComputeBackend instances own their own stroke buffers & tile slot maps,
// so multiple PrismaEngine instances can paint concurrently without colliding!
class D3D11ComputeDevice {
public:
    static D3D11ComputeDevice& instance() {
        static D3D11ComputeDevice dev;
        return dev;
    }

    bool ensureReady() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (initAttempted_) return ready_;
        initAttempted_ = true;
        ready_ = initLocked();
        if (!ready_) shutdownLocked();
        return ready_;
    }

    std::mutex& mutex() { return mutex_; }
    ID3D11Device* device() const { return device_.get(); }
    ID3D11DeviceContext* ctx() const { return ctx_.get(); }
    ID3D11ComputeShader* roundDabCs() const { return roundDabCs_.get(); }
    ID3D11Buffer* dispatchCb() const { return dispatchCb_.get(); }
    std::string adapterDescription() {
        ensureReady();
        std::lock_guard<std::mutex> lock(mutex_);
        return adapterDesc_;
    }

private:
    D3D11ComputeDevice() = default;
    ~D3D11ComputeDevice() {
        // Intentional leak-safe skip on process exit: OS reclaims D3D11 handles cleanly.
    }

    bool initLocked() {
        using PFN_D3D11CreateDevice = HRESULT(WINAPI*)(
            IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
            const D3D_FEATURE_LEVEL*, UINT, UINT,
            ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
        using PFN_D3DCompile = HRESULT(WINAPI*)(
            LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
            LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

        HMODULE d3d11Mod = LoadLibraryW(L"d3d11.dll");
        HMODULE compMod = LoadLibraryW(L"d3dcompiler_47.dll");
        if (!compMod) compMod = LoadLibraryW(L"d3dcompiler_43.dll");
        if (!d3d11Mod || !compMod) return false;

        auto createDevice = reinterpret_cast<PFN_D3D11CreateDevice>(
            GetProcAddress(d3d11Mod, "D3D11CreateDevice"));
        auto compile = reinterpret_cast<PFN_D3DCompile>(
            GetProcAddress(compMod, "D3DCompile"));
        if (!createDevice || !compile) return false;

        // Require Feature Level 11_0+ (SM 5.0 cs_5_0).
        const std::array<D3D_FEATURE_LEVEL, 2> levels = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0
        };
        D3D_FEATURE_LEVEL gotLevel = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0u,
                                  levels.data(), static_cast<UINT>(levels.size()),
                                  D3D11_SDK_VERSION, device_.put(), &gotLevel, ctx_.put());
        if (FAILED(hr)) {
            hr = createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0u,
                              levels.data() + 1, 1u,
                              D3D11_SDK_VERSION, device_.put(), &gotLevel, ctx_.put());
        }
        if (FAILED(hr) || !device_ || !ctx_) return false;

        ComRef<IDXGIDevice> dxgiDev;
        ComRef<IDXGIAdapter> adapter;
        if (SUCCEEDED(device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDev.put()))) &&
            SUCCEEDED(dxgiDev->GetAdapter(adapter.put()))) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                std::string name = wideToUtf8(desc.Description);
                adapterDesc_ = "D3D11 SM5.0 (" + name + ")";
            }
        }
        if (adapterDesc_.empty()) adapterDesc_ = "D3D11 SM5.0 Compute";

        ComRef<ID3DBlob> csBlob;
        ComRef<ID3DBlob> errBlob;
        const UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_IEEE_STRICTNESS;
        if (FAILED(compile(kRoundDabHlsl, std::strlen(kRoundDabHlsl), "round_dab.hlsl",
                           nullptr, nullptr, "CSMain", "cs_5_0", flags, 0u,
                           csBlob.put(), errBlob.put())) || !csBlob) {
            return false;
        }

        if (FAILED(device_->CreateComputeShader(csBlob->GetBufferPointer(), csBlob->GetBufferSize(),
                                                nullptr, roundDabCs_.put()))) {
            return false;
        }

        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = 16u;
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&cbDesc, nullptr, dispatchCb_.put()))) {
            return false;
        }

        return true;
    }

    void shutdownLocked() {
        dispatchCb_.reset();
        roundDabCs_.reset();
        ctx_.reset();
        device_.reset();
        ready_ = false;
    }

    std::mutex mutex_;
    bool initAttempted_ = false;
    bool ready_ = false;
    std::string adapterDesc_;
    ComRef<ID3D11Device> device_;
    ComRef<ID3D11DeviceContext> ctx_;
    ComRef<ID3D11ComputeShader> roundDabCs_;
    ComRef<ID3D11Buffer> dispatchCb_;
};

class D3D11ComputeRasterBackend final : public BrushRasterBackend {
public:
    D3D11ComputeRasterBackend() {
        cpuFallback_ = cpuSupportsAvx2() ? createAvx2RasterBackend() : createScalarRasterBackend();
    }

    ~D3D11ComputeRasterBackend() override {
        releaseBuffers();
    }

    RasterBackendKind kind() const override { return RasterBackendKind::D3D11Compute; }
    const char* name() const override { return "D3D11 Compute"; }
    std::string deviceName() const override { return D3D11ComputeDevice::instance().adapterDescription(); }
    bool available() const override { return D3D11ComputeDevice::instance().ensureReady(); }

    void beginStroke() override {
        strokeActive_ = true;
        slotByTileKey_.clear();
        slotCoords_.clear();
        slotDirty_.clear();
    }

    IntRect stampRoundBatch(StrokeMask& mask, const PreparedDab* dabs, size_t count,
                            const DabTexture& texture) override {
        if (!mask.valid() || !dabs || count == 0) return {};

        if (texture.active()) {
            if (!slotCoords_.empty()) syncToHost(mask);
            return cpuFallback_->stampRoundBatch(mask, dabs, count, texture);
        }

        auto& dev = D3D11ComputeDevice::instance();
        if (!dev.ensureReady()) {
            return cpuFallback_->stampRoundBatch(mask, dabs, count, texture);
        }

        const auto t0 = std::chrono::steady_clock::now();
        const IntRect dirty = binner_.bin(dabs, count);
        const auto& binnedJobs = binner_.jobs();
        const auto& dabIndices = binner_.dabIndices();
        if (binnedJobs.empty() || dabIndices.empty()) return dirty;

        std::vector<TileJob> jobs(binnedJobs.begin(), binnedJobs.end());

        const bool transient = !strokeActive_;
        if (transient) {
            slotByTileKey_.clear();
            slotCoords_.clear();
            slotDirty_.clear();
        }

        // Assign persistent VRAM slots for every tile touched in this batch.
        std::vector<uint32_t> newlyAllocatedSlots;
        newlyAllocatedSlots.reserve(jobs.size());

        for (TileJob& job : jobs) {
            const uint64_t key = tileKey(job.tx, job.ty);
            auto it = slotByTileKey_.find(key);
            if (it == slotByTileKey_.end()) {
                const uint32_t slot = static_cast<uint32_t>(slotCoords_.size());
                slotByTileKey_.emplace(key, slot);
                slotCoords_.push_back(TileCoord{job.tx, job.ty});
                slotDirty_.push_back(1u);
                job.tileSlot = slot;
                newlyAllocatedSlots.push_back(slot);
            } else {
                job.tileSlot = it->second;
                slotDirty_[it->second] = 1u;
            }
        }

        {
            std::lock_guard<std::mutex> lock(dev.mutex());
            ID3D11Device* d3d = dev.device();
            ID3D11DeviceContext* ctx = dev.ctx();

            if (!ensureInputStructuredBuffer(d3d, dabBuf_, dabSrv_, dabCapacity_,
                                             static_cast<uint32_t>(count), sizeof(PreparedDab)) ||
                !ensureInputStructuredBuffer(d3d, jobBuf_, jobSrv_, jobCapacity_,
                                             static_cast<uint32_t>(jobs.size()), sizeof(TileJob)) ||
                !ensureInputStructuredBuffer(d3d, idxBuf_, idxSrv_, idxCapacity_,
                                             static_cast<uint32_t>(dabIndices.size()), sizeof(uint32_t)) ||
                !ensureTilePool(d3d, ctx, static_cast<uint32_t>(slotCoords_.size()))) {
                return cpuFallback_->stampRoundBatch(mask, dabs, count, texture);
            }

            // Upload initial tile coverage for newly allocated slots (zeroes if empty).
            static const std::array<uint8_t, kTileBytes> kZeroTile{};
            for (uint32_t slot : newlyAllocatedSlots) {
                const TileCoord tc = slotCoords_[slot];
                const auto* existing = mask.tiles().tile(tc.x, tc.y);
                const void* srcData = existing ? static_cast<const void*>(existing->data())
                                               : static_cast<const void*>(kZeroTile.data());
                D3D11_BOX box{};
                box.left = slot * kTileBytes;
                box.right = (slot + 1u) * kTileBytes;
                box.top = 0u;
                box.bottom = 1u;
                box.front = 0u;
                box.back = 1u;
                ctx->UpdateSubresource(tileBuf_.get(), 0u, &box, srcData, 0u, 0u);
            }

            // Upload dabs, jobs, and indices via MAP_WRITE_DISCARD.
            uploadDynamic(ctx, dabBuf_.get(), dabs, count * sizeof(PreparedDab));
            uploadDynamic(ctx, jobBuf_.get(), jobs.data(), jobs.size() * sizeof(TileJob));
            uploadDynamic(ctx, idxBuf_.get(), dabIndices.data(), dabIndices.size() * sizeof(uint32_t));

            // Update constant buffer (jobCount).
            uint32_t cbData[4] = {static_cast<uint32_t>(jobs.size()), 0u, 0u, 0u};
            uploadDynamic(ctx, dev.dispatchCb(), cbData, sizeof(cbData));

            // Bind & dispatch [numthreads(16, 8, 1)] -> (1, 8, jobCount).
            ctx->CSSetShader(dev.roundDabCs(), nullptr, 0u);
            ID3D11Buffer* cbs[1] = {dev.dispatchCb()};
            ctx->CSSetConstantBuffers(0u, 1u, cbs);
            ID3D11ShaderResourceView* srvs[3] = {dabSrv_.get(), jobSrv_.get(), idxSrv_.get()};
            ctx->CSSetShaderResources(0u, 3u, srvs);
            ID3D11UnorderedAccessView* uavs[1] = {tileUav_.get()};
            ctx->CSSetUnorderedAccessViews(0u, 1u, uavs, nullptr);

            ctx->Dispatch(1u, 8u, static_cast<UINT>(jobs.size()));

            // Unbind UAV/SRVs cleanly.
            ID3D11UnorderedAccessView* nullUav[1] = {nullptr};
            ctx->CSSetUnorderedAccessViews(0u, 1u, nullUav, nullptr);
            ID3D11ShaderResourceView* nullSrvs[3] = {nullptr, nullptr, nullptr};
            ctx->CSSetShaderResources(0u, 3u, nullSrvs);
        }

        mask.mergeBounds(dirty);

        if (transient) {
            syncToHost(mask);
            slotByTileKey_.clear();
            slotCoords_.clear();
            slotDirty_.clear();
        }

        const auto t1 = std::chrono::steady_clock::now();
        stats_.totalBatches += 1;
        stats_.totalDabs += count;
        stats_.totalTiles += jobs.size();
        stats_.gpuDispatches += 1;
        stats_.lastBatchMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return dirty;
    }

    void syncToHost(StrokeMask& mask) override {
        if (!mask.valid() || slotCoords_.empty()) return;

        bool anyDirty = false;
        for (uint8_t d : slotDirty_) {
            if (d != 0u) { anyDirty = true; break; }
        }
        if (!anyDirty) return;

        auto& dev = D3D11ComputeDevice::instance();
        if (!dev.ensureReady()) return;

        std::lock_guard<std::mutex> lock(dev.mutex());
        ID3D11DeviceContext* ctx = dev.ctx();
        if (!tileBuf_ || !tileStaging_) return;

        const uint32_t usedBytes = static_cast<uint32_t>(slotCoords_.size()) * kTileBytes;
        D3D11_BOX srcBox{};
        srcBox.left = 0u;
        srcBox.right = usedBytes;
        srcBox.top = 0u;
        srcBox.bottom = 1u;
        srcBox.front = 0u;
        srcBox.back = 1u;
        ctx->CopySubresourceRegion(tileStaging_.get(), 0u, 0u, 0u, 0u, tileBuf_.get(), 0u, &srcBox);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(tileStaging_.get(), 0u, D3D11_MAP_READ, 0u, &mapped))) {
            const uint8_t* basePtr = static_cast<const uint8_t*>(mapped.pData);
            for (size_t s = 0; s < slotCoords_.size(); ++s) {
                if (slotDirty_[s] == 0u) continue;
                const TileCoord tc = slotCoords_[s];
                auto& dst = mask.mutableTiles().ensureTile(tc.x, tc.y);
                std::memcpy(dst.data(), basePtr + s * kTileBytes, kTileBytes);
                slotDirty_[s] = 0u;
            }
            ctx->Unmap(tileStaging_.get(), 0u);
            stats_.gpuReadbacks += 1;
        }
    }

    void endStroke(StrokeMask& mask) override {
        syncToHost(mask);
        strokeActive_ = false;
        slotByTileKey_.clear();
        slotCoords_.clear();
        slotDirty_.clear();
    }

    void discardStroke() override {
        strokeActive_ = false;
        slotByTileKey_.clear();
        slotCoords_.clear();
        slotDirty_.clear();
    }

private:
    static bool uploadDynamic(ID3D11DeviceContext* ctx, ID3D11Buffer* buf, const void* data, size_t bytes) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(ctx->Map(buf, 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped))) return false;
        std::memcpy(mapped.pData, data, bytes);
        ctx->Unmap(buf, 0u);
        return true;
    }

    static bool ensureInputStructuredBuffer(ID3D11Device* d3d,
                                            ComRef<ID3D11Buffer>& buf,
                                            ComRef<ID3D11ShaderResourceView>& srv,
                                            uint32_t& capacity,
                                            uint32_t needed,
                                            uint32_t stride) {
        if (buf && srv && capacity >= needed) return true;
        uint32_t newCap = std::max(std::max(needed, 256u), capacity * 2u);

        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = newCap * stride;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = stride;

        ComRef<ID3D11Buffer> newBuf;
        if (FAILED(d3d->CreateBuffer(&desc, nullptr, newBuf.put()))) return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = DXGI_FORMAT_UNKNOWN;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srvDesc.Buffer.FirstElement = 0u;
        srvDesc.Buffer.NumElements = newCap;

        ComRef<ID3D11ShaderResourceView> newSrv;
        if (FAILED(d3d->CreateShaderResourceView(newBuf.get(), &srvDesc, newSrv.put()))) return false;

        buf = std::move(newBuf);
        srv = std::move(newSrv);
        capacity = newCap;
        return true;
    }

    bool ensureTilePool(ID3D11Device* d3d, ID3D11DeviceContext* ctx, uint32_t neededSlots) {
        if (tileBuf_ && tileUav_ && tileStaging_ && tileSlotCapacity_ >= neededSlots) return true;
        uint32_t newCap = std::max(std::max(neededSlots, 256u), tileSlotCapacity_ * 2u);
        const uint32_t totalWords = newCap * kTileWords;
        const uint32_t totalBytes = newCap * kTileBytes;

        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = totalBytes;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = sizeof(uint32_t);

        ComRef<ID3D11Buffer> newBuf;
        if (FAILED(d3d->CreateBuffer(&desc, nullptr, newBuf.put()))) return false;

        D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
        uavDesc.Format = DXGI_FORMAT_UNKNOWN;
        uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        uavDesc.Buffer.FirstElement = 0u;
        uavDesc.Buffer.NumElements = totalWords;

        ComRef<ID3D11UnorderedAccessView> newUav;
        if (FAILED(d3d->CreateUnorderedAccessView(newBuf.get(), &uavDesc, newUav.put()))) return false;

        D3D11_BUFFER_DESC stgDesc{};
        stgDesc.ByteWidth = totalBytes;
        stgDesc.Usage = D3D11_USAGE_STAGING;
        stgDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        ComRef<ID3D11Buffer> newStaging;
        if (FAILED(d3d->CreateBuffer(&stgDesc, nullptr, newStaging.put()))) return false;

        // Preserve any already-active slots when growing mid-stroke!
        if (tileBuf_ && !slotCoords_.empty()) {
            const uint32_t copySlots = std::min(tileSlotCapacity_, static_cast<uint32_t>(slotCoords_.size()));
            D3D11_BOX srcBox{};
            srcBox.left = 0u;
            srcBox.right = copySlots * kTileBytes;
            srcBox.top = 0u;
            srcBox.bottom = 1u;
            srcBox.front = 0u;
            srcBox.back = 1u;
            ctx->CopySubresourceRegion(newBuf.get(), 0u, 0u, 0u, 0u, tileBuf_.get(), 0u, &srcBox);
        }

        tileBuf_ = std::move(newBuf);
        tileUav_ = std::move(newUav);
        tileStaging_ = std::move(newStaging);
        tileSlotCapacity_ = newCap;
        return true;
    }

    void releaseBuffers() {
        tileStaging_.reset();
        tileUav_.reset();
        tileBuf_.reset();
        idxSrv_.reset();
        idxBuf_.reset();
        jobSrv_.reset();
        jobBuf_.reset();
        dabSrv_.reset();
        dabBuf_.reset();
        dabCapacity_ = jobCapacity_ = idxCapacity_ = tileSlotCapacity_ = 0;
    }

    std::unique_ptr<BrushRasterBackend> cpuFallback_;
    TileBinner binner_;

    bool strokeActive_ = false;
    std::unordered_map<uint64_t, uint32_t> slotByTileKey_;
    std::vector<TileCoord> slotCoords_;
    std::vector<uint8_t> slotDirty_;

    ComRef<ID3D11Buffer> dabBuf_;
    ComRef<ID3D11ShaderResourceView> dabSrv_;
    uint32_t dabCapacity_ = 0;

    ComRef<ID3D11Buffer> jobBuf_;
    ComRef<ID3D11ShaderResourceView> jobSrv_;
    uint32_t jobCapacity_ = 0;

    ComRef<ID3D11Buffer> idxBuf_;
    ComRef<ID3D11ShaderResourceView> idxSrv_;
    uint32_t idxCapacity_ = 0;

    ComRef<ID3D11Buffer> tileBuf_;
    ComRef<ID3D11UnorderedAccessView> tileUav_;
    ComRef<ID3D11Buffer> tileStaging_;
    uint32_t tileSlotCapacity_ = 0;
};

} // namespace

bool probeD3D11Compute(std::string& outAdapterName) {
    auto& dev = D3D11ComputeDevice::instance();
    if (!dev.ensureReady()) return false;
    outAdapterName = dev.adapterDescription();
    return true;
}

std::unique_ptr<BrushRasterBackend> createD3D11ComputeRasterBackend() {
    if (!D3D11ComputeDevice::instance().ensureReady()) return nullptr;
    return std::make_unique<D3D11ComputeRasterBackend>();
}

} // namespace prisma

#else

namespace prisma {

bool probeD3D11Compute(std::string& outAdapterName) {
    outAdapterName.clear();
    return false;
}

std::unique_ptr<BrushRasterBackend> createD3D11ComputeRasterBackend() {
    return nullptr;
}

} // namespace prisma

#endif
