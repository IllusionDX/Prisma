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

#if defined(__AVX2__) || (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86)))
#include <immintrin.h>
#define PRISMA_BUILD_AVX2_KERNEL 1
#else
#define PRISMA_BUILD_AVX2_KERNEL 0
#endif

namespace prisma {

namespace {

#if PRISMA_BUILD_AVX2_KERNEL

// Strict IEEE-754 8-wide AVX2 tile kernel.
// Because fp_contract is disabled and we use identical mul + add + sqrt + trunc-to-int
// operations as ScalarRasterBackend, every single pixel matches Scalar bit-for-bit (0 diff).
inline void stampDabIntoTileAvx2(const PreparedDab& d, int tx, int ty, uint8_t* tileData) {
    const int tileX0 = tx * kTileSize;
    const int tileY0 = ty * kTileSize;
    const int col0 = std::max(d.x0, tileX0);
    const int col1 = std::min(d.x1, tileX0 + kTileSize);
    const int row0 = std::max(d.y0, tileY0);
    const int row1 = std::min(d.y1, tileY0 + kTileSize);
    if (col0 >= col1 || row0 >= row1) return;

    const __m256 vCx = _mm256_set1_ps(d.x);
    const __m256 vInner2 = _mm256_set1_ps(d.inner2);
    const __m256 vOuter2 = _mm256_set1_ps(d.outer2);
    const __m256 vRadius = _mm256_set1_ps(d.radius);
    const __m256 vInvRadius = _mm256_set1_ps(d.invRadius);
    const __m256 vAaBand = _mm256_set1_ps(d.aaBand);
    const __m256 vProfile = _mm256_set1_ps(d.profile);
    const __m256 vInvSpan = _mm256_set1_ps(d.invSpan);
    const __m256 vJoin = _mm256_set1_ps(d.join);
    const __m256 vScaleAlpha = _mm256_set1_ps(d.scaleAlpha);
    const __m256 vZero = _mm256_setzero_ps();
    const __m256 vOne = _mm256_set1_ps(1.0f);
    const __m256 vTwo = _mm256_set1_ps(2.0f);
    const __m256 vMax255 = _mm256_set1_ps(255.0f);
    const __m256 vOffsets = _mm256_setr_ps(0.5f, 1.5f, 2.5f, 3.5f, 4.5f, 5.5f, 6.5f, 7.5f);
    const bool hasProfile = (d.flags & kDabFlagProfile) != 0u;
    const bool hasAa = d.aaBand > 0.0f;
    const uint8_t fullByte = static_cast<uint8_t>(std::clamp(d.scaleAlpha, 0.0f, 255.0f));

    for (int py = row0; py < row1; ++py) {
        const float dy = (float(py) + 0.5f) - d.y;
        const float dy2 = dy * dy;
        if (dy2 >= d.outer2) continue;

        const __m256 vDy2 = _mm256_set1_ps(dy2);
        uint8_t* dstRow = tileData + static_cast<size_t>(py & kTileMask) * kTileSize;

        int pxi = col0;
        const int vecEnd = col1 - 7;
        for (; pxi < vecEnd; pxi += 8) {
            const __m256 vPx = _mm256_add_ps(_mm256_set1_ps(float(pxi)), vOffsets);
            const __m256 vDx = _mm256_sub_ps(vPx, vCx);
            const __m256 vDist2 = _mm256_add_ps(_mm256_mul_ps(vDx, vDx), vDy2);

            const __m256 insideOuter = _mm256_cmp_ps(vDist2, vOuter2, _CMP_LT_OQ);
            const int outerMask = _mm256_movemask_ps(insideOuter);
            if (outerMask == 0) continue;

            const __m256 insideInner = _mm256_cmp_ps(vDist2, vInner2, _CMP_LE_OQ);
            const int innerMask = _mm256_movemask_ps(insideInner);

            uint8_t* dst = dstRow + (pxi & kTileMask);
            if (innerMask == 0xFF) {
                // Fast path: all 8 pixels are solidly inside the inner core.
                const __m128i cur = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(dst));
                const __m128i full = _mm_set1_epi8(static_cast<char>(fullByte));
                _mm_storel_epi64(reinterpret_cast<__m128i*>(dst), _mm_max_epu8(cur, full));
                continue;
            }

            const __m256 vDist = _mm256_sqrt_ps(vDist2);
            __m256 vCov = vOne;
            if (hasProfile) {
                const __m256 vDn = _mm256_mul_ps(vDist, vInvRadius);
                const __m256 vE = _mm256_mul_ps(_mm256_sub_ps(vDn, vProfile), vInvSpan);
                const __m256 vOneMinusE = _mm256_sub_ps(vOne, vE);
                const __m256 vHi = _mm256_mul_ps(_mm256_mul_ps(vTwo, vOneMinusE), vOneMinusE);
                const __m256 vLo = _mm256_sub_ps(vOne, _mm256_mul_ps(_mm256_mul_ps(vTwo, vE), vE));
                const __m256 vGe = _mm256_cmp_ps(vDn, vJoin, _CMP_GE_OQ);
                const __m256 vShape = _mm256_blendv_ps(vLo, vHi, vGe);
                const __m256 vGt = _mm256_cmp_ps(vDn, vProfile, _CMP_GT_OQ);
                vCov = _mm256_blendv_ps(vOne, vShape, vGt);
            }
            if (hasAa) {
                const __m256 vRim = _mm256_div_ps(_mm256_sub_ps(vRadius, vDist), vAaBand);
                const __m256 vRimC = _mm256_max_ps(vZero, _mm256_min_ps(vRim, vOne));
                vCov = _mm256_mul_ps(vCov, vRimC);
            }
            const __m256 vVal = _mm256_and_ps(insideOuter, _mm256_mul_ps(vCov, vScaleAlpha));

            const __m256 vClamped = _mm256_min_ps(vMax255, _mm256_max_ps(vZero, vVal));
            const __m256i vI32 = _mm256_cvttps_epi32(vClamped);
            const __m128i lo = _mm256_castsi256_si128(vI32);
            const __m128i hi = _mm256_extracti128_si256(vI32, 1);
            const __m128i packed16 = _mm_packus_epi32(lo, hi);
            const __m128i packed8 = _mm_packus_epi16(packed16, packed16);

            const __m128i cur = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(dst));
            _mm_storel_epi64(reinterpret_cast<__m128i*>(dst), _mm_max_epu8(cur, packed8));
        }

        // Scalar tail for remaining < 8 pixels, identical strict IEEE-754 math.
        for (; pxi < col1; ++pxi) {
            const float dx = (float(pxi) + 0.5f) - d.x;
            const float dist2 = dx * dx + dy2;
            if (dist2 >= d.outer2) continue;

            float val = d.scaleAlpha;
            if (dist2 > d.inner2) {
                const float dist = std::sqrt(dist2);
                float cov = 1.0f;
                if (hasProfile) {
                    const float dn = dist * d.invRadius;
                    if (dn > d.profile) {
                        const float e = (dn - d.profile) * d.invSpan;
                        cov = dn >= d.join ? 2.0f * (1.0f - e) * (1.0f - e) : 1.0f - 2.0f * e * e;
                    }
                }
                if (hasAa) {
                    const float rim = (d.radius - dist) / d.aaBand;
                    if (rim < 1.0f) cov *= rim > 0.0f ? rim : 0.0f;
                }
                val = cov * d.scaleAlpha;
            }

            const uint8_t v = static_cast<uint8_t>(std::clamp(val, 0.0f, 255.0f));
            const int localX = pxi & kTileMask;
            if (v > dstRow[localX]) dstRow[localX] = v;
        }
    }
}

class Avx2RasterBackend final : public BrushRasterBackend {
public:
    Avx2RasterBackend() : scalarFallback_(createScalarRasterBackend()) {}

    RasterBackendKind kind() const override { return RasterBackendKind::Avx2; }
    const char* name() const override { return "AVX2"; }
    std::string deviceName() const override { return "CPU AVX2 8-Wide SIMD (Tile-Binned)"; }

    IntRect stampRoundBatch(StrokeMask& mask, const PreparedDab* dabs, size_t count,
                            const DabTexture& texture) override {
        if (!mask.valid() || !dabs || count == 0) return {};

        // Textured brushes delegate to the exact reference path.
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
        // while all dabs overlapping it are swept with 8-wide AVX2.
        alignas(32) uint8_t scratch[kTileSize * kTileSize];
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
                stampDabIntoTileAvx2(d, job.tx, job.ty, dst);
            }

            if (!existing) {
                // Only allocate sparse tile if at least one pixel became non-zero.
                bool any = false;
                const __m256i vZero = _mm256_setzero_si256();
                for (size_t off = 0; off < sizeof(scratch); off += 32) {
                    const __m256i chunk = _mm256_load_si256(reinterpret_cast<const __m256i*>(scratch + off));
                    if (!_mm256_testz_si256(chunk, chunk)) {
                        any = true;
                        break;
                    }
                }
                (void)vZero;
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
        stats_.avx2Dispatches += 1;
        stats_.lastBatchMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return dirty;
    }

private:
    TileBinner binner_;
    std::unique_ptr<BrushRasterBackend> scalarFallback_;
};

#endif // PRISMA_BUILD_AVX2_KERNEL

} // namespace

std::unique_ptr<BrushRasterBackend> createAvx2RasterBackend() {
#if PRISMA_BUILD_AVX2_KERNEL
    return std::make_unique<Avx2RasterBackend>();
#else
    return createScalarRasterBackend();
#endif
}

} // namespace prisma
