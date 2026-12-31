#include "paint/raster/rasterbackend.h"
#include "paint/raster/tilebinning.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#if defined(_MSC_VER)
#pragma float_control(precise, on)
#pragma fp_contract(off)
#endif

#if defined(__SSE2__) || (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86)))
#include <emmintrin.h>
#define PRISMA_BUILD_SSE2_KERNEL 1
#else
#define PRISMA_BUILD_SSE2_KERNEL 0
#endif

namespace prisma {

namespace {

#if PRISMA_BUILD_SSE2_KERNEL

// Strict IEEE-754 4-wide pure SSE2 tile kernel (zero SSE3/SSE4.1 instructions).
// Runs on every x86-64 CPU since 2003 (Core 2, Athlon 64, old Pentium/Celeron).
// Because fp_contract is disabled and we use identical mul + add + sqrt + trunc-to-int
// operations as ScalarRasterBackend, every single pixel matches Scalar bit-for-bit (0 diff).
inline void stampDabIntoTileSse2(const PreparedDab& d, int tx, int ty, uint8_t* tileData) {
    const int tileX0 = tx * kTileSize;
    const int tileY0 = ty * kTileSize;
    const int col0 = std::max(d.x0, tileX0);
    const int col1 = std::min(d.x1, tileX0 + kTileSize);
    const int row0 = std::max(d.y0, tileY0);
    const int row1 = std::min(d.y1, tileY0 + kTileSize);
    if (col0 >= col1 || row0 >= row1) return;

    const __m128 vCx = _mm_set1_ps(d.x);
    const __m128 vInner2 = _mm_set1_ps(d.inner2);
    const __m128 vOuter2 = _mm_set1_ps(d.outer2);
    const __m128 vMid = _mm_set1_ps(d.mid);
    const __m128 vInvBand = _mm_set1_ps(d.invBand);
    const __m128 vScaleAlpha = _mm_set1_ps(d.scaleAlpha);
    const __m128 vZero = _mm_setzero_ps();
    const __m128 vHalf = _mm_set1_ps(0.5f);
    const __m128 vOne = _mm_set1_ps(1.0f);
    const __m128 vTwo = _mm_set1_ps(2.0f);
    const __m128 vThree = _mm_set1_ps(3.0f);
    const __m128 vMax255 = _mm_set1_ps(255.0f);
    const __m128 vOffsets = _mm_setr_ps(0.5f, 1.5f, 2.5f, 3.5f);
    const bool linearRim = (d.flags & kDabFlagLinearRim) != 0u;
    const bool binaryHard = (d.flags & kDabFlagBinaryHard) != 0u;
    const uint8_t fullByte = static_cast<uint8_t>(std::clamp(d.scaleAlpha, 0.0f, 255.0f));
    const __m128i vFullByte = _mm_set1_epi8(static_cast<char>(fullByte));

    for (int py = row0; py < row1; ++py) {
        const float dy = (float(py) + 0.5f) - d.y;
        const float dy2 = dy * dy;
        if (dy2 >= d.outer2) continue;

        const __m128 vDy2 = _mm_set1_ps(dy2);
        uint8_t* dstRow = tileData + static_cast<size_t>(py & kTileMask) * kTileSize;

        int pxi = col0;
        const int vecEnd = col1 - 3;
        for (; pxi < vecEnd; pxi += 4) {
            const __m128 vPx = _mm_add_ps(_mm_set1_ps(float(pxi)), vOffsets);
            const __m128 vDx = _mm_sub_ps(vPx, vCx);
            const __m128 vDist2 = _mm_add_ps(_mm_mul_ps(vDx, vDx), vDy2);

            const __m128 insideOuter = _mm_cmplt_ps(vDist2, vOuter2);
            if (_mm_movemask_ps(insideOuter) == 0) continue;

            const __m128 insideInner = _mm_cmple_ps(vDist2, vInner2);
            const int innerMask = _mm_movemask_ps(insideInner);

            uint8_t* dst = dstRow + (pxi & kTileMask);
            if (innerMask == 0x0F) {
                // Fast path: all 4 pixels are solidly inside the inner core.
                uint32_t cur4 = 0u;
                std::memcpy(&cur4, dst, 4);
                const __m128i vCur = _mm_cvtsi32_si128(static_cast<int>(cur4));
                const uint32_t merged4 = static_cast<uint32_t>(
                    _mm_cvtsi128_si32(_mm_max_epu8(vCur, vFullByte)));
                std::memcpy(dst, &merged4, 4);
                continue;
            }

            __m128 vVal;
            if (binaryHard) {
                vVal = _mm_and_ps(insideInner, vScaleAlpha);
            } else {
                const __m128 vDist = _mm_sqrt_ps(vDist2);
                const __m128 vDiff = _mm_sub_ps(vDist, vMid);
                const __m128 vRawT = _mm_sub_ps(vHalf, _mm_mul_ps(vDiff, vInvBand));
                const __m128 vT = _mm_min_ps(vOne, _mm_max_ps(vZero, vRawT));
                __m128 vShape;
                if (linearRim) {
                    vShape = vT;
                } else {
                    const __m128 vT2 = _mm_mul_ps(vT, vT);
                    const __m128 vPoly = _mm_sub_ps(vThree, _mm_mul_ps(vTwo, vT));
                    vShape = _mm_mul_ps(vT2, vPoly);
                }
                const __m128 vRimVal = _mm_mul_ps(vShape, vScaleAlpha);
                const __m128 vMaskedRim = _mm_and_ps(insideOuter, vRimVal);
                // Pure SSE2 branchless select (no SSE4.1 blendv).
                vVal = _mm_or_ps(_mm_and_ps(insideInner, vScaleAlpha),
                                 _mm_andnot_ps(insideInner, vMaskedRim));
            }

            const __m128 vClamped = _mm_min_ps(vMax255, _mm_max_ps(vZero, vVal));
            const __m128i vI32 = _mm_cvttps_epi32(vClamped);
            // Pure SSE2 pack: values are in [0, 255], so signed 32->16 then unsigned 16->8 is exact.
            const __m128i packed16 = _mm_packs_epi32(vI32, vI32);
            const __m128i packed8 = _mm_packus_epi16(packed16, packed16);

            uint32_t cur4 = 0u;
            std::memcpy(&cur4, dst, 4);
            const __m128i vCur = _mm_cvtsi32_si128(static_cast<int>(cur4));
            const uint32_t merged4 = static_cast<uint32_t>(
                _mm_cvtsi128_si32(_mm_max_epu8(vCur, packed8)));
            std::memcpy(dst, &merged4, 4);
        }

        // Scalar tail for remaining < 4 pixels, identical strict IEEE-754 math.
        for (; pxi < col1; ++pxi) {
            const float dx = (float(pxi) + 0.5f) - d.x;
            const float dist2 = dx * dx + dy2;
            if (dist2 >= d.outer2) continue;

            float val = 0.0f;
            if (dist2 <= d.inner2) {
                val = d.scaleAlpha;
            } else if (binaryHard) {
                continue;
            } else {
                const float dist = std::sqrt(dist2);
                const float t = std::clamp(0.5f - (dist - d.mid) * d.invBand, 0.0f, 1.0f);
                const float shape = linearRim ? t : (t * t * (3.0f - 2.0f * t));
                val = shape * d.scaleAlpha;
            }

            const uint8_t v = static_cast<uint8_t>(std::clamp(val, 0.0f, 255.0f));
            const int localX = pxi & kTileMask;
            if (v > dstRow[localX]) dstRow[localX] = v;
        }
    }
}

class Sse2RasterBackend final : public BrushRasterBackend {
public:
    Sse2RasterBackend() : scalarFallback_(createScalarRasterBackend()) {}

    RasterBackendKind kind() const override { return RasterBackendKind::Sse2; }
    const char* name() const override { return "SSE2"; }
    std::string deviceName() const override { return "CPU SSE2 4-Wide SIMD (Tile-Binned)"; }

    IntRect stampRoundBatch(StrokeMask& mask, const PreparedDab* dabs, size_t count,
                            const DabTexture& texture) override {
        if (!mask.valid() || !dabs || count == 0) return {};

        if (texture.active()) {
            const IntRect r = scalarFallback_->stampRoundBatch(mask, dabs, count, texture);
            stats_.totalBatches += 1;
            stats_.totalDabs += count;
            stats_.scalarDispatches += 1;
            stats_.lastBatchMs = scalarFallback_->stats().lastBatchMs;
            return r;
        }

        const auto t0 = std::chrono::steady_clock::now();
        const IntRect dirty = binner_.bin(dabs, count);
        if (dirty.empty()) return dirty;

        TileGrid<1>& grid = mask.mutableTiles();
        grid.include(dirty.x0, dirty.y0);
        grid.include(dirty.x1 - 1, dirty.y1 - 1);

        const auto& jobs = binner_.jobs();
        const auto& indices = binner_.dabIndices();

        // Tile-outer / dab-inner: each 4 KB 64x64 tile stays hot in L1 cache
        // while all dabs overlapping it are swept with 4-wide SSE2.
        alignas(16) uint8_t scratch[kTileSize * kTileSize];
        for (const TileJob& job : jobs) {
            TileGrid<1>::Tile* existing = grid.tile(job.tx, job.ty);
            uint8_t* dst = nullptr;
            if (existing) {
                dst = existing->data();
            } else {
                std::memset(scratch, 0, sizeof(scratch));
                dst = scratch;
            }

            for (uint32_t k = 0; k < job.dabCount; ++k) {
                const PreparedDab& d = dabs[indices[job.dabStart + k]];
                stampDabIntoTileSse2(d, job.tx, job.ty, dst);
            }

            if (!existing) {
                bool any = false;
                const __m128i vZero = _mm_setzero_si128();
                for (size_t off = 0; off < sizeof(scratch); off += 16) {
                    const __m128i chunk = _mm_load_si128(
                        reinterpret_cast<const __m128i*>(scratch + off));
                    if (_mm_movemask_epi8(_mm_cmpeq_epi8(chunk, vZero)) != 0xFFFF) {
                        any = true;
                        break;
                    }
                }
                if (any) {
                    auto& allocated = grid.ensureTile(job.tx, job.ty);
                    std::memcpy(allocated.data(), scratch, sizeof(scratch));
                }
            }
        }

        mask.mergeBounds(dirty);
        const auto t1 = std::chrono::steady_clock::now();
        stats_.totalBatches += 1;
        stats_.totalDabs += count;
        stats_.totalTiles += jobs.size();
        stats_.sse2Dispatches += 1;
        stats_.lastBatchMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return dirty;
    }

private:
    TileBinner binner_;
    std::unique_ptr<BrushRasterBackend> scalarFallback_;
};

#endif // PRISMA_BUILD_SSE2_KERNEL

} // namespace

std::unique_ptr<BrushRasterBackend> createSse2RasterBackend() {
#if PRISMA_BUILD_SSE2_KERNEL
    return std::make_unique<Sse2RasterBackend>();
#else
    return createScalarRasterBackend();
#endif
}

} // namespace prisma
