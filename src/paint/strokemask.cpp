#include "paint/strokemask.h"

#include "paint/brush.h"
#include "paint/pixelops.h"

#include <algorithm>
#include <cmath>

namespace prisma {

IntRect StrokeMask::stamp(float x, float y, float radius, float hardness, float flow,
                          float antialias, const DabTexture &texture) {
    IntRect rect;
    if (!valid() || radius <= 0.0f || flow <= 0.0f) return rect;

    // The rim can be sampled half the antialiasing band outside the radius.
    const float reach = radius + std::max(0.0f, antialias) * 0.5f;
    // The dab is not clipped to the page: the mask grows to hold it, as the layer it is applied to does.
    const int x0 = (int)std::floor(x - reach);
    const int x1 = (int)std::ceil(x + reach) + 1;
    const int y0 = (int)std::floor(y - reach);
    const int y1 = (int)std::ceil(y + reach) + 1;
    if (x1 <= x0 || y1 <= y0) return rect;
    grid_.include(x0, y0);
    grid_.include(x1 - 1, y1 - 1);

    const float flowScale = std::clamp(flow, 0.0f, 1.0f);
    const BrushDab dab = makeBrushDab(radius, hardness, antialias);

    // Walked a tile at a time: resolving the tile once and indexing into it
    // replaces the two hash lookups per pixel that pixel()/setPixel() cost,
    // which on a 400px stamp is ~250k lookups.
    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min(x1, (tx + 1) * kTileSize);

            // The tile may already carry coverage from an earlier stamp in this
            // stroke. Reading it is what keeps the max-blend honest: starting
            // from empty would let the first pixel visited in the tile be
            // overwritten with a weaker value, leaving a hole in the dab. The
            // tile is still only allocated once something is actually written.
            float* data = nullptr;
            if (TileGrid<1, float>::Tile* existing = grid_.tile(tx, ty))
                data = existing->data();

            for (int py = row0; py < row1; ++py) {
                for (int pxi = col0; pxi < col1; ++pxi) {
                    const float dx = pxi + 0.5f - x;
                    const float dy = py + 0.5f - y;
                    const float cov = dab.coverage(dx * dx + dy * dy);
                    if (cov <= 0.0f) continue;
                    // The texture reads the dab's coverage already scaled by its flow: the
                    // pattern shapes the deposit accumulated per dab, not the bare shape.
                    const float rate = cov * flowScale;
                    const float shaped = texture.active()
                                             ? texture.modulate(rate, float(pxi) + 0.5f,
                                                                float(py) + 0.5f, x, y)
                                             : rate;
                    // Max blend: overlapping stamps keep the strongest coverage.
                    const float v = std::clamp(shaped, 0.0f, 1.0f);
                    const size_t o = TileGrid<1, float>::tileOffset(pxi, py);
                    const float current = data ? data[o] : 0.0f;
                    if (v > current) {
                        if (!data) data = grid_.ensureTile(tx, ty).data();
                        data[o] = v;
                    }
                }
            }
        }
    }

    rect = {x0, y0, x1, y1};
    bounds_.merge(rect);
    return rect;
}

IntRect StrokeMask::stampEllipse(float x, float y, float radius, float aspect, float angle,
                                 float hardness, float flow, float antialias,
                                 const DabTexture &texture) {
    IntRect rect;
    const float clampedAspect = std::clamp(aspect, 0.05f, 1.0f);
    if (clampedAspect >= 0.999f)
        return stamp(x, y, radius, hardness, flow, antialias, texture);
    if (!valid() || radius <= 0.0f || flow <= 0.0f) return rect;

    const float aa = std::max(0.0f, antialias);
    // A narrow dab whose rim band would not fit falls to the quad stamp.
    const float minor = radius * clampedAspect;
    const float band = aa > 0.0f ? std::min(minor, aa) : 0.0f;
    if (band * 0.5f + 2.0f > minor)
        return stampQuad(x, y, radius, clampedAspect, angle, hardness, flow, aa, texture);
    const float reach = radius + aa * 0.5f;
    const float halfW = reach;
    const float halfH = reach * clampedAspect + aa * 0.5f;
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const float halfX = std::fabs(halfW * ca) + std::fabs(halfH * sa);
    const float halfY = std::fabs(halfW * sa) + std::fabs(halfH * ca);
    const int x0 = (int)std::floor(x - halfX);
    const int x1 = (int)std::ceil(x + halfX) + 1;
    const int y0 = (int)std::floor(y - halfY);
    const int y1 = (int)std::ceil(y + halfY) + 1;
    if (x1 <= x0 || y1 <= y0) return rect;
    grid_.include(x0, y0);
    grid_.include(x1 - 1, y1 - 1);

    const float flowScale = std::clamp(flow, 0.0f, 1.0f);
    const BrushDab dab = makeBrushDab(radius, hardness, aa);
    const float invAspect = 1.0f / clampedAspect;

    // For AA ellipses (aa > 0), rasterize using outer and inner ellipse quadratics with
    // horizontal linear ramps across the rim band, keeping the major axis along (ca, sa)
    // by substituting s = ca, c = -sa.
    if (aa > 0.0f) {
        const double R = double(radius);
        const double B = double(minor);
        const double w = double(band);
        const double s = double(ca);
        const double c = -double(sa);
        const double R2 = R * R;
        const double B2 = B * B;
        const double ex = B2 * c * c + R2 * s * s;
        const double ey = B2 * s * s + R2 * c * c;
        const double h = (R2 - B2) * s * c;
        const double r2b2 = R2 * B2;
        const double invEy = 1.0 / ey;
        const double bm = std::max(0.0, B - w);
        const double rw = std::max(0.0, R - w);
        const double bm2 = bm * bm;
        const double rw2 = rw * rw;
        const double inEx = bm2 * s * s + rw2 * c * c;
        const double inH = (rw2 - bm2) * s * c;
        const double inEy = rw2 * s * s + bm2 * c * c;
        const double inRR = rw2 * bm2;
        const double invInEx = inEx != 0.0 ? 1.0 / inEx : 0.0;
        const double cx = double(x);
        const double cy = double(y);
        const double cy0 = cy - 0.5;
        const double yExtent = std::sqrt(ey);
        const double yMin = cy0 - yExtent;
        const double yMax = cy0 + yExtent;
        const int rowStart = std::max(y0, int(std::floor(yMin)));
        const int rowEnd = std::min(y1, int(std::ceil(yMax)));

        const auto writePx = [&](int pxi, int py, float cov) {
            if (cov <= 0.0f) return;
            if (dab.soft) {
                const float dx = float(pxi) + 0.5f - x;
                const float dy = float(py) + 0.5f - y;
                const float rx = dx * ca + dy * sa;
                const float ry = (dy * ca - dx * sa) * invAspect;
                cov *= dab.profileAt(std::sqrt(rx * rx + ry * ry) * dab.invRadius);
                if (cov <= 0.0f) return;
            }
            const float rate = cov * flowScale;
            const float shaped = texture.active()
                                     ? texture.modulate(rate, float(pxi) + 0.5f,
                                                        float(py) + 0.5f, x, y)
                                     : rate;
            const float v = std::clamp(shaped, 0.0f, 1.0f);
            if (v <= 0.0f) return;
            const int tx = tileOf(pxi), ty = tileOf(py);
            TileGrid<1, float>::Tile *t = grid_.tile(tx, ty);
            const size_t o = TileGrid<1, float>::tileOffset(pxi, py);
            const float current = t ? (*t)[o] : 0.0f;
            if (v > current) {
                if (!t) t = &grid_.ensureTile(tx, ty);
                (*t)[o] = v;
            }
        };

        for (int py = rowStart; py < rowEnd; ++py) {
            const double dy = double(py) - cy0;
            const double b1 = dy * h;
            const double disc = b1 * b1 - (dy * dy * ex - r2b2) * ey;
            if (disc <= 0.0) continue;
            const double q = std::sqrt(disc);
            const double left = cx + 0.5 - (q + b1) * invEy;
            const double right = cx + 0.4999 - (b1 - q) * invEy;
            const int xStart = std::max(x0, int(left));
            const int xEnd = std::min(x1, int(right));
            if (xStart >= xEnd) continue;
            const double span = right - left;
            const double q1 = left + 0.25 * span;
            const double q3 = left + 0.75 * span;
            const double b1i = dy * inH;
            const double din = b1i * b1i - (dy * dy * inEy - inRR) * inEx;

            double li = 0.0, ri = 0.0, scale = 1.0;
            int xl = x0, xr = x0;
            if (din > 1.0) {
                const double qi = std::sqrt(din);
                li = cx + 0.5 - (qi + b1i) * invInEx;
                ri = cx + 0.4999 - (b1i - qi) * invInEx;
                if (q1 > ri) {
                    li = q1 - (ri - li);
                    ri = q1;
                } else if (li > q3) {
                    ri = q3 + (ri - li);
                    li = q3;
                }
                xl = std::clamp(int(li), x0, x1);
                xr = std::clamp(int(ri), x0, x1);
            } else {
                const double dist = cy > double(py) ? (double(py) - yMin) + 0.5
                                                    : (yMax - double(py)) - 0.5;
                const double vAA = dist / w;
                if (vAA < 0.0) continue;
                scale = std::min(1.0, vAA);
                double mid = cx - b1i * invInEx + 0.5;
                mid = std::clamp(mid, q1, q3);
                const int xmid = std::clamp(int(mid), x0, x1);
                li = ri = double(xmid);
                xl = xr = xmid;
            }

            int pxi = xStart;
            const double leftDenom = (li - left) + 1.0;
            for (; pxi < xl && pxi < xEnd; ++pxi) {
                const double cov = (double(pxi + 1) - left) * (scale / leftDenom);
                writePx(pxi, py, float(std::clamp(cov, 0.0, 1.0)));
            }
            for (; pxi < xr && pxi < xEnd; ++pxi) {
                writePx(pxi, py, 1.0f);
            }
            const double rightDenom = (right - ri) + 1.0;
            for (; pxi < xEnd; ++pxi) {
                const double cov = ((right - double(pxi)) - 1.0) * (scale / rightDenom);
                writePx(pxi, py, float(std::clamp(cov, 0.0, 1.0)));
            }
        }

        rect = {x0, y0, x1, y1};
        bounds_.merge(rect);
        return rect;
    }

    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min(x1, (tx + 1) * kTileSize);

            float *data = nullptr;
            if (TileGrid<1, float>::Tile *existing = grid_.tile(tx, ty))
                data = existing->data();

            for (int py = row0; py < row1; ++py) {
                for (int pxi = col0; pxi < col1; ++pxi) {
                    const float dx = pxi + 0.5f - x;
                    const float dy = py + 0.5f - y;
                    const float rx = dx * ca + dy * sa;
                    const float ry = (dy * ca - dx * sa) * invAspect;
                    const float cov = dab.coverage(rx * rx + ry * ry);
                    if (cov <= 0.0f) continue;
                    const float rate = cov * flowScale;
                    const float shaped = texture.active()
                                             ? texture.modulate(rate, float(pxi) + 0.5f,
                                                                float(py) + 0.5f, x, y)
                                             : rate;
                    const float v = std::clamp(shaped, 0.0f, 1.0f);
                    const size_t o = TileGrid<1, float>::tileOffset(pxi, py);
                    const float current = data ? data[o] : 0.0f;
                    if (v > current) {
                        if (!data) data = grid_.ensureTile(tx, ty).data();
                        data[o] = v;
                    }
                }
            }
        }
    }

    rect = {x0, y0, x1, y1};
    bounds_.merge(rect);
    return rect;
}

IntRect StrokeMask::stampQuad(float x, float y, float radius, float aspect, float angle,
                              float hardness, float flow, float antialias,
                              const DabTexture &texture) {
    IntRect rect;
    if (!valid() || radius <= 0.0f || flow <= 0.0f) return rect;
    const float minor = radius * aspect;
    const float aa = std::max(0.0f, antialias);
    // Half extents: the short sides shrink by half a pixel, the long sides by a little more
    // than their own rounding, and the AA band is widened by the rim and capped to what is
    // left before the stencil end.
    const float across = std::max(minor - 0.5f, minor * 0.5f);
    const float along = std::max(radius - 0.8f, radius * 0.8f);
    float band = aa > 0.0f ? std::min(minor, aa) : 0.0f;
    if (aa > 0.0f) {
        band = std::min(band + 1.5f, along - 0.75f);
        if (band < 0.0f) band = 0.0f;
    }
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const float halfX = std::fabs(along * ca) + std::fabs(across * sa) + 1.0f;
    const float halfY = std::fabs(along * sa) + std::fabs(across * ca) + 1.0f;
    const int x0 = (int)std::floor(x - halfX);
    const int x1 = (int)std::ceil(x + halfX) + 1;
    const int y0 = (int)std::floor(y - halfY);
    const int y1 = (int)std::ceil(y + halfY) + 1;
    if (x1 <= x0 || y1 <= y0) return rect;
    grid_.include(x0, y0);
    grid_.include(x1 - 1, y1 - 1);

    const float flowScale = std::clamp(flow, 0.0f, 1.0f);
    const BrushDab dab = makeBrushDab(radius, hardness, 0.0f);
    const float invAspect = 1.0f / aspect;

    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min(x1, (tx + 1) * kTileSize);

            float *data = nullptr;
            if (TileGrid<1, float>::Tile *existing = grid_.tile(tx, ty))
                data = existing->data();

            for (int py = row0; py < row1; ++py) {
                for (int pxi = col0; pxi < col1; ++pxi) {
                    const float dx = pxi + 0.5f - x;
                    const float dy = py + 0.5f - y;
                    const float u = dx * ca + dy * sa;        // along the long axis
                    const float v = dy * ca - dx * sa;        // across it
                    const float du = std::fabs(u);
                    if (du >= along) continue;
                    float cov = 1.0f;
                    if (band > 0.0f && along - band < du) cov = (along - du) / band;
                    cov *= std::clamp(across + 0.5f - std::fabs(v), 0.0f, 1.0f);
                    if (cov <= 0.0f) continue;
                    if (dab.soft) {
                        const float rx = u;
                        const float ry = v * invAspect;
                        cov *= dab.profileAt(std::sqrt(rx * rx + ry * ry) * dab.invRadius);
                        if (cov <= 0.0f) continue;
                    }
                    const float rate = cov * flowScale;
                    const float shaped = texture.active()
                                             ? texture.modulate(rate, float(pxi) + 0.5f,
                                                                float(py) + 0.5f, x, y)
                                             : rate;
                    const float val = std::clamp(shaped, 0.0f, 1.0f);
                    const size_t o = TileGrid<1, float>::tileOffset(pxi, py);
                    const float current = data ? data[o] : 0.0f;
                    if (val > current) {
                        if (!data) data = grid_.ensureTile(tx, ty).data();
                        data[o] = val;
                    }
                }
            }
        }
    }

    rect = {x0, y0, x1, y1};
    bounds_.merge(rect);
    return rect;
}

IntRect StrokeMask::stampTip(float x, float y, float radius, const uint8_t *alpha, int tipW, int tipH,
                             float flow, float angle, const DabTexture &texture,
                             float aspect, bool flipH, bool flipV) {
    IntRect rect;
    if (!valid() || radius <= 0.0f || flow <= 0.0f || !alpha || tipW <= 1 || tipH <= 1) return rect;

    const float clampedAspect = std::clamp(aspect, 0.05f, 1.0f);
    // Scale the tip so its longest dimension spans the brush diameter.
    const float scaleX = (2.0f * radius) / float(std::max(tipW, tipH));
    const float scaleY = scaleX * clampedAspect;
    const float halfW = float(tipW) * scaleX * 0.5f;
    const float halfH = float(tipH) * scaleY * 0.5f;
    // A turned tip reaches further than its own rectangle: the extents of the rotated box.
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const float halfX = std::fabs(halfW * ca) + std::fabs(halfH * sa);
    const float halfY = std::fabs(halfW * sa) + std::fabs(halfH * ca);
    const int x0 = (int)std::floor(x - halfX);
    const int x1 = (int)std::ceil(x + halfX) + 1;
    const int y0 = (int)std::floor(y - halfY);
    const int y1 = (int)std::ceil(y + halfY) + 1;
    if (x1 <= x0 || y1 <= y0) return rect;
    grid_.include(x0, y0);
    grid_.include(x1 - 1, y1 - 1);

    const float flowScale = std::clamp(flow, 0.0f, 1.0f);
    const auto at = [&](int cx, int cy) -> float {
        return float(alpha[size_t(cy) * size_t(tipW) + size_t(cx)]) / 255.0f;
    };

    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min((tx + 1) * kTileSize, x1);
            float *data = nullptr;
            if (TileGrid<1, float>::Tile *existing = grid_.tile(tx, ty)) data = existing->data();

            for (int py = row0; py < row1; ++py) {
                for (int pxi = col0; pxi < col1; ++pxi) {
                    const float dx = pxi + 0.5f - x;
                    const float dy = py + 0.5f - y;
                    const float rx = dx * ca + dy * sa;
                    const float ry = dy * ca - dx * sa;
                    float u = (rx + halfW) / scaleX;
                    float v = (ry + halfH) / scaleY;
                    if (u < 0.0f || v < 0.0f || u >= float(tipW) || v >= float(tipH)) continue;
                    if (flipH) u = float(tipW - 1) - u;
                    if (flipV) v = float(tipH - 1) - v;
                    const int iu = std::clamp((int)u, 0, tipW - 2);
                    const int iv = std::clamp((int)v, 0, tipH - 2);
                    const float fu = std::clamp(u - float(iu), 0.0f, 1.0f);
                    const float fv = std::clamp(v - float(iv), 0.0f, 1.0f);
                    const float cov = (at(iu, iv) * (1.0f - fu) + at(iu + 1, iv) * fu) * (1.0f - fv)
                                      + (at(iu, iv + 1) * (1.0f - fu) + at(iu + 1, iv + 1) * fu) * fv;
                    if (cov <= 0.0f) continue;
                    const float rate = cov * flowScale;
                    const float shaped =
                        texture.active()
                            ? texture.modulate(rate, float(pxi) + 0.5f, float(py) + 0.5f, x, y)
                            : rate;
                    const float val = std::clamp(shaped, 0.0f, 1.0f);
                    const size_t o = TileGrid<1, float>::tileOffset(pxi, py);
                    const float current = data ? data[o] : 0.0f;
                    if (val > current) {
                        if (!data) data = grid_.ensureTile(tx, ty).data();
                        data[o] = val;
                    }
                }
            }
        }
    }

    rect = {x0, y0, x1, y1};
    bounds_.merge(rect);
    return rect;
}

void StrokeMask::applyTexture(const DabTexture& texture) {
    if (!valid() || bounds_.empty() || !texture.active()) return;
    const int x0 = bounds_.x0;
    const int y0 = bounds_.y0;
    const int x1 = bounds_.x1;
    const int y1 = bounds_.y1;
    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            TileGrid<1, float>::Tile* tile = grid_.tile(tx, ty);
            if (!tile) continue;
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min(x1, (tx + 1) * kTileSize);
            for (int py = row0; py < row1; ++py) {
                for (int px = col0; px < col1; ++px) {
                    const size_t o = TileGrid<1, float>::tileOffset(px, py);
                    const float cov = (*tile)[o];
                    if (cov <= 0.0f) continue;
                    (*tile)[o] = std::clamp(
                        texture.modulate(cov, float(px) + 0.5f, float(py) + 0.5f), 0.0f, 1.0f);
                }
            }
        }
    }
}

IntRect StrokeMask::stampTip(float x, float y, float radius, const TipMask &tip,
                             float flow, float angle, const DabTexture &texture,
                             float aspect, bool flipH, bool flipV) {
    IntRect rect;
    if (!valid() || !tip.valid() || radius <= 0.0f || flow <= 0.0f) return rect;

    const int tipW = tip.width;
    const int tipH = tip.height;
    const float clampedAspect = std::clamp(aspect, 0.05f, 1.0f);
    const float scaleX = (2.0f * radius) / float(std::max(tipW, tipH));
    const float scaleY = scaleX * clampedAspect;
    if (scaleX >= 0.75f || tipW < 4 || tipH < 4) {
        return stampTip(x, y, radius, tip.alpha.data(), tipW, tipH, flow, angle, texture,
                        clampedAspect, flipH, flipV);
    }

    tip.ensureMips();
    if (tip.mips.empty()) {
        return stampTip(x, y, radius, tip.alpha.data(), tipW, tipH, flow, angle, texture,
                        clampedAspect, flipH, flipV);
    }

    const float lod = std::clamp(std::log2(1.0f / scaleX), 0.0f, float(tip.mips.size()));
    const int l0 = std::clamp(int(std::floor(lod)), 0, int(tip.mips.size()));
    const int l1 = std::min(l0 + 1, int(tip.mips.size()));
    const float lf = lod - float(l0);

    const uint8_t *a0 = (l0 == 0) ? tip.alpha.data() : tip.mips[size_t(l0 - 1)].alpha.data();
    const int w0 = (l0 == 0) ? tipW : tip.mips[size_t(l0 - 1)].width;
    const int h0 = (l0 == 0) ? tipH : tip.mips[size_t(l0 - 1)].height;
    const uint8_t *a1 = (l1 == 0) ? tip.alpha.data() : tip.mips[size_t(l1 - 1)].alpha.data();
    const int w1 = (l1 == 0) ? tipW : tip.mips[size_t(l1 - 1)].width;
    const int h1 = (l1 == 0) ? tipH : tip.mips[size_t(l1 - 1)].height;

    const auto sampleBilinear = [](const uint8_t *img, int w, int h, float u01, float v01) -> float {
        const float u = std::clamp(u01 * float(w) - 0.5f, 0.0f, float(std::max(0, w - 1)));
        const float v = std::clamp(v01 * float(h) - 0.5f, 0.0f, float(std::max(0, h - 1)));
        const int x0 = std::clamp(int(u), 0, std::max(0, w - 1));
        const int y0 = std::clamp(int(v), 0, std::max(0, h - 1));
        const int x1 = std::min(x0 + 1, w - 1);
        const int y1 = std::min(y0 + 1, h - 1);
        const float fx = u - float(x0);
        const float fy = v - float(y0);
        const float s00 = float(img[size_t(y0) * size_t(w) + size_t(x0)]) * (1.0f / 255.0f);
        const float s10 = float(img[size_t(y0) * size_t(w) + size_t(x1)]) * (1.0f / 255.0f);
        const float s01 = float(img[size_t(y1) * size_t(w) + size_t(x0)]) * (1.0f / 255.0f);
        const float s11 = float(img[size_t(y1) * size_t(w) + size_t(x1)]) * (1.0f / 255.0f);
        return (s00 * (1.0f - fx) + s10 * fx) * (1.0f - fy) +
               (s01 * (1.0f - fx) + s11 * fx) * fy;
    };

    const float halfW = float(tipW) * scaleX * 0.5f;
    const float halfH = float(tipH) * scaleY * 0.5f;
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const float halfX = std::fabs(halfW * ca) + std::fabs(halfH * sa);
    const float halfY = std::fabs(halfW * sa) + std::fabs(halfH * ca);
    const int x0 = (int)std::floor(x - halfX);
    const int x1 = (int)std::ceil(x + halfX) + 1;
    const int y0 = (int)std::floor(y - halfY);
    const int y1 = (int)std::ceil(y + halfY) + 1;
    if (x1 <= x0 || y1 <= y0) return rect;
    grid_.include(x0, y0);
    grid_.include(x1 - 1, y1 - 1);

    const float flowScale = std::clamp(flow, 0.0f, 1.0f);
    const float invW = 1.0f / (float(tipW) * scaleX);
    const float invH = 1.0f / (float(tipH) * scaleY);

    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min((tx + 1) * kTileSize, x1);
            float *data = nullptr;
            if (TileGrid<1, float>::Tile *existing = grid_.tile(tx, ty)) data = existing->data();

            for (int py = row0; py < row1; ++py) {
                for (int pxi = col0; pxi < col1; ++pxi) {
                    const float dx = pxi + 0.5f - x;
                    const float dy = py + 0.5f - y;
                    const float rx = dx * ca + dy * sa;
                    const float ry = dy * ca - dx * sa;
                    float u01 = (rx + halfW) * invW;
                    float v01 = (ry + halfH) * invH;
                    if (u01 < 0.0f || v01 < 0.0f || u01 >= 1.0f || v01 >= 1.0f) continue;
                    if (flipH) u01 = 1.0f - u01;
                    if (flipV) v01 = 1.0f - v01;
                    const float c0 = sampleBilinear(a0, w0, h0, u01, v01);
                    const float cov = (l1 == l0 || lf <= 1e-4f)
                                          ? c0
                                          : (c0 * (1.0f - lf) +
                                             sampleBilinear(a1, w1, h1, u01, v01) * lf);
                    if (cov <= 0.0f) continue;
                    const float rate = cov * flowScale;
                    const float shaped =
                        texture.active()
                            ? texture.modulate(rate, float(pxi) + 0.5f, float(py) + 0.5f, x, y)
                            : rate;
                    const float val = std::clamp(shaped, 0.0f, 1.0f);
                    const size_t o = TileGrid<1, float>::tileOffset(pxi, py);
                    const float current = data ? data[o] : 0.0f;
                    if (val > current) {
                        if (!data) data = grid_.ensureTile(tx, ty).data();
                        data[o] = val;
                    }
                }
            }
        }
    }

    rect = {x0, y0, x1, y1};
    bounds_.merge(rect);
    return rect;
}

namespace {

// Standard 16x16 Bayer ordered-dither value in [0, 255].
uint8_t bayer16(int x, int y) {
    uint32_t xx = uint32_t(x) & 15u;
    uint32_t yy = uint32_t(y) & 15u;
    uint32_t xr = xx ^ yy;
    uint32_t v = 0u;
    for (int i = 0; i < 4; ++i) {
        v = (v << 1) | ((xr >> i) & 1u);
        v = (v << 1) | ((yy >> i) & 1u);
    }
    return static_cast<uint8_t>(v);
}

} // namespace

// Computes a wet pigment rim mask using the Euclidean distance from each covered pixel to
// the nearest uncovered pixel inside [-ceil(radius), +ceil(radius)].
void StrokeMask::extractEdgeMask(StrokeMask& outEdge, int radiusPx, float opacityScale) const {
    outEdge.reset(width(), height());
    if (!valid() || bounds_.empty() || radiusPx <= 0 || opacityScale <= 0.001f) return;

    const double radius = double(std::clamp(radiusPx, 1, 16));
    const double outerDist = radius + 1.0;
    const double outerDist2 = outerDist * outerDist;
    const int winR = int(std::ceil(radius));
    const double ap = std::clamp(double(opacityScale), 0.01, 1.0);
    const double edgeScaleMax = ap * 3.0;
    const double edgeScaleSlope = (ap * 10.0) / outerDist;
    const int x0 = bounds_.x0;
    const int y0 = bounds_.y0;
    const int x1 = bounds_.x1;
    const int y1 = bounds_.y1;

    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            const TileGrid<1, float>::Tile* srcTile = grid_.tile(tx, ty);
            if (!srcTile) continue;
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min(x1, (tx + 1) * kTileSize);

            float* dstData = nullptr;
            for (int py = row0; py < row1; ++py) {
                for (int px = col0; px < col1; ++px) {
                    const float c = (*srcTile)[TileGrid<1, float>::tileOffset(px, py)];
                    if (c <= 0.0f) continue;

                    int minDist2 = (winR + 1) * (winR + 1);
                    float maxCov = c;
                    for (int dy = -winR; dy <= winR; ++dy) {
                        const int dy2 = dy * dy;
                        if (dy2 > minDist2) continue;
                        for (int dx = -winR; dx <= winR; ++dx) {
                            const int nCovInt = (dx == 0 && dy == 0) ? 1 : 0;
                            const float nCov = nCovInt ? c : coverage(px + dx, py + dy);
                            if (nCov <= 0.0f) {
                                const int d2 = dx * dx + dy2;
                                if (d2 < minDist2) minDist2 = d2;
                            } else if (nCov > maxCov) {
                                maxCov = nCov;
                            }
                        }
                    }
                    if (minDist2 == 0 || double(minDist2) > outerDist2) continue;
                    const double dist = std::sqrt(double(minDist2));
                    const double falloff = (dist <= 1.0)
                                               ? edgeScaleMax
                                               : ((outerDist - dist) * edgeScaleSlope);
                    const double dither = 0.95 + 0.0004 * double(bayer16(px, py));
                    const float v = std::clamp(float(double(maxCov) * falloff * dither), 0.0f, 1.0f);
                    if (v > 0.0f) {
                        if (!dstData) {
                            outEdge.mutableTiles().include(px, py);
                            dstData = outEdge.mutableTiles().ensureTile(tx, ty).data();
                        }
                        dstData[TileGrid<1, float>::tileOffset(px, py)] = v;
                    }
                }
            }
            if (dstData)
                outEdge.mergeBounds(IntRect{col0, row0, col1, row1});
        }
    }
}

void StrokeMask::combineDual(const StrokeMask& dual, int dualMode) {
    if (!valid() || bounds_.empty()) return;
    const int x0 = bounds_.x0;
    const int y0 = bounds_.y0;
    const int x1 = bounds_.x1;
    const int y1 = bounds_.y1;

    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            TileGrid<1, float>::Tile* dstTile = grid_.tile(tx, ty);
            if (!dstTile) continue;
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min(x1, (tx + 1) * kTileSize);
            for (int py = row0; py < row1; ++py) {
                for (int px = col0; px < col1; ++px) {
                    const size_t o = TileGrid<1, float>::tileOffset(px, py);
                    const float a = (*dstTile)[o];
                    if (a <= 0.0f) continue;
                    const float b = dual.coverage(px, py);
                    float out = a;
                    switch (dualMode) {
                    case 0: // Multiply
                        out = a * b;
                        break;
                    case 1: // Darken
                        out = std::min(a, b);
                        break;
                    case 2: // Subtract
                        out = a > b ? (a - b) : 0.0f;
                        break;
                    case 3: // Height
                        out = std::clamp((a - (1.0f - b)) * 2.0f, 0.0f, 1.0f);
                        break;
                    case 4: // Overlay
                        out = a < 0.5f ? (2.0f * a * b)
                                       : (1.0f - 2.0f * (1.0f - a) * (1.0f - b));
                        out = std::clamp(out, 0.0f, 1.0f);
                        break;
                    default:
                        out = a * b;
                        break;
                    }
                    (*dstTile)[o] = out;
                }
            }
        }
    }
}

void StrokeMask::clipToRegion(const TileGrid<1>& allowed) {
    if (!valid() || bounds_.empty()) return;
    const int x0 = bounds_.x0;
    const int y0 = bounds_.y0;
    const int x1 = bounds_.x1;
    const int y1 = bounds_.y1;

    for (int ty = tileOf(y0); ty <= tileOf(y1 - 1); ++ty) {
        const int row0 = std::max(y0, ty * kTileSize);
        const int row1 = std::min(y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(x0); tx <= tileOf(x1 - 1); ++tx) {
            TileGrid<1, float>::Tile* dstTile = grid_.tile(tx, ty);
            if (!dstTile) continue;
            const TileGrid<1>::Tile* allowTile = allowed.tile(tx, ty);
            const int col0 = std::max(x0, tx * kTileSize);
            const int col1 = std::min(x1, (tx + 1) * kTileSize);
            if (!allowTile) {
                for (int py = row0; py < row1; ++py)
                    for (int px = col0; px < col1; ++px)
                        (*dstTile)[TileGrid<1, float>::tileOffset(px, py)] = 0.0f;
                continue;
            }
            for (int py = row0; py < row1; ++py) {
                for (int px = col0; px < col1; ++px) {
                    const size_t o = TileGrid<1, float>::tileOffset(px, py);
                    if ((*allowTile)[o] == 0)
                        (*dstTile)[o] = 0.0f;
                }
            }
        }
    }
}

void StrokeMask::clearRect(const IntRect& rect) {
    if (rect.empty()) return;
    const int tx0 = rect.x0 / kTileSize, tx1 = (rect.x1 - 1) / kTileSize;
    const int ty0 = rect.y0 / kTileSize, ty1 = (rect.y1 - 1) / kTileSize;
    for (int ty = ty0; ty <= ty1; ++ty)
        for (int tx = tx0; tx <= tx1; ++tx)
            if (TileGrid<1, float>::Tile* tile = grid_.tile(tx, ty))
                std::fill(tile->begin(), tile->end(), 0.0f);
    bounds_ = {};
}

template <int BPP, typename T, typename MaskT>
void applyCoverage(TileGrid<BPP, T>& dst, const TileGrid<1, MaskT>& coverage, uint32_t color, bool erase,
                   const float* inks, BlendMode blend) {
    if (!coverage.valid() || !dst.valid()) return;

    T ink[BPP - 1];
    const float colorAlpha = unpackColor<BPP>(color, ink, inks);
    const IntRect coverageExtent = coverage.extent();

    // Only the tiles the coverage actually reaches are visited, and the
    // destination tile is resolved once rather than per pixel.
    for (const auto& [key, tile] : coverage.tiles()) {
        const int tx = keyTileX(key), ty = keyTileY(key);
        // A stroke that runs past the page writes past it: the destination grows to hold the coverage
        // instead of stopping at the canvas edge.
        IntRect run{tx * kTileSize, ty * kTileSize, (tx + 1) * kTileSize, (ty + 1) * kTileSize};
        run.x0 = std::max(run.x0, coverageExtent.x0);
        run.y0 = std::max(run.y0, coverageExtent.y0);
        run.x1 = std::min(run.x1, coverageExtent.x1);
        run.y1 = std::min(run.y1, coverageExtent.y1);
        if (run.empty()) continue;
        dst.include(run);

        T* dstTile = nullptr;         // allocated only once something is written
        for (int py = run.y0 - ty * kTileSize; py < run.y1 - ty * kTileSize; ++py) {
            const int y = ty * kTileSize + py;
            const size_t maskRow = size_t(py) * kTileSize;
            for (int pxi = run.x0 - tx * kTileSize; pxi < run.x1 - tx * kTileSize; ++pxi) {
                const int x = tx * kTileSize + pxi;
                float cov = 0.0f;
                if constexpr (std::is_same_v<MaskT, float>)
                    cov = tile[maskRow + pxi];
                else
                    cov = tile[maskRow + pxi] / 255.0f;
                if (cov <= 0.0f) continue;
                if (!dstTile) dstTile = dst.ensureTile(tx, ty).data();
                T* p = dstTile + TileGrid<BPP, T>::tileOffset(x, y);
                if (erase)
                    erasePixel<BPP>(p, cov);
                else
                    blendSample<BPP>(p, ink, cov * colorAlpha, blend);
            }
        }
    }
}

template <int BPP, typename T>
void applyCoverageColour(TileGrid<BPP, T>& dst, const TileGrid<1, float>& coverage,
                         const TileGrid<4, float>& colours, float alphaScale, BlendMode blend,
                         const TileGrid<1>* selection, bool alphaLock) {
    (void)alphaScale;
    (void)blend;
    if (!coverage.valid() || !dst.valid() || !colours.valid()) return;
    const IntRect coverageExtent = coverage.extent();
    constexpr int C = BPP - 1;

    for (const auto& [key, tile] : coverage.tiles()) {
        const int tx = keyTileX(key), ty = keyTileY(key);
        const TileGrid<4, float>::Tile* colourTile = colours.tile(tx, ty);
        if (!colourTile) continue;
        const TileGrid<1>::Tile* selTile = selection ? selection->tile(tx, ty) : nullptr;
        if (selection && !selTile) continue;
        IntRect run{tx * kTileSize, ty * kTileSize, (tx + 1) * kTileSize, (ty + 1) * kTileSize};
        run.x0 = std::max(run.x0, coverageExtent.x0);
        run.y0 = std::max(run.y0, coverageExtent.y0);
        run.x1 = std::min(run.x1, coverageExtent.x1);
        run.y1 = std::min(run.y1, coverageExtent.y1);
        if (run.empty()) continue;
        dst.include(run);

        T* dstTile = nullptr;
        for (int py = run.y0 - ty * kTileSize; py < run.y1 - ty * kTileSize; ++py) {
            const int y = ty * kTileSize + py;
            const size_t maskRow = size_t(py) * kTileSize;
            for (int pxi = run.x0 - tx * kTileSize; pxi < run.x1 - tx * kTileSize; ++pxi) {
                const size_t o = maskRow + pxi;
                if (tile[o] <= 0.0f) continue;
                const float selW = selTile ? (float((*selTile)[o]) / 255.0f) : 1.0f;
                if (selW <= 0.0f) continue;

                const int x = tx * kTileSize + pxi;
                if (!dstTile) dstTile = dst.ensureTile(tx, ty).data();
                T* p = dstTile + TileGrid<BPP, T>::tileOffset(x, y);

                const float* c = colourTile->data() + TileGrid<4, float>::tileOffset(x, y);
                float srcCol[C];
                if constexpr (BPP == 4) {
                    srcCol[0] = std::clamp(c[0], 0.0f, 1.0f);
                    srcCol[1] = std::clamp(c[1], 0.0f, 1.0f);
                    srcCol[2] = std::clamp(c[2], 0.0f, 1.0f);
                } else {
                    float cmyk[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    rgbToCmyk(c, cmyk);
                    for (int i = 0; i < 4; ++i) srcCol[i] = std::clamp(cmyk[i], 0.0f, 1.0f);
                }
                const float srcA = std::clamp(c[3], 0.0f, 1.0f);

                if (alphaLock) {
                    const float da = ChannelOps<T>::toFloat(p[C]);
                    if (da <= 1e-6f) continue;
                    if (selW >= 1.0f) {
                        for (int i = 0; i < C; ++i) p[i] = ChannelOps<T>::fromFloat(srcCol[i]);
                    } else {
                        for (int i = 0; i < C; ++i) {
                            const float dc = ChannelOps<T>::toFloat(p[i]);
                            p[i] = ChannelOps<T>::fromFloat(dc + (srcCol[i] - dc) * selW);
                        }
                    }
                } else if (selW >= 1.0f) {
                    for (int i = 0; i < C; ++i) p[i] = ChannelOps<T>::fromFloat(srcCol[i]);
                    p[C] = ChannelOps<T>::fromFloat(srcA);
                } else {
                    const float da = ChannelOps<T>::toFloat(p[C]);
                    const float outA = da + (srcA - da) * selW;
                    if (outA <= 1e-6f) {
                        for (int i = 0; i < C; ++i) p[i] = ChannelOps<T>::fromFloat(0.0f);
                        p[C] = ChannelOps<T>::fromFloat(0.0f);
                    } else {
                        const float invA = 1.0f / outA;
                        for (int i = 0; i < C; ++i) {
                            const float dc = ChannelOps<T>::toFloat(p[i]);
                            const float pm = dc * da * (1.0f - selW) + srcCol[i] * srcA * selW;
                            p[i] = ChannelOps<T>::fromFloat(pm * invA);
                        }
                        p[C] = ChannelOps<T>::fromFloat(outA);
                    }
                }
            }
        }
    }
}

template void applyCoverage<4, uint8_t, uint8_t>(TileGrid<4, uint8_t>&, const TileGrid<1, uint8_t>&,
                                                 uint32_t, bool, const float*, BlendMode);
template void applyCoverage<4, uint16_t, uint8_t>(TileGrid<4, uint16_t>&, const TileGrid<1, uint8_t>&,
                                                  uint32_t, bool, const float*, BlendMode);
template void applyCoverage<4, Half, uint8_t>(TileGrid<4, Half>&, const TileGrid<1, uint8_t>&,
                                              uint32_t, bool, const float*, BlendMode);
template void applyCoverage<4, float, uint8_t>(TileGrid<4, float>&, const TileGrid<1, uint8_t>&,
                                               uint32_t, bool, const float*, BlendMode);
template void applyCoverage<5, uint8_t, uint8_t>(TileGrid<5, uint8_t>&, const TileGrid<1, uint8_t>&,
                                                 uint32_t, bool, const float*, BlendMode);
template void applyCoverage<5, uint16_t, uint8_t>(TileGrid<5, uint16_t>&, const TileGrid<1, uint8_t>&,
                                                  uint32_t, bool, const float*, BlendMode);
template void applyCoverage<5, Half, uint8_t>(TileGrid<5, Half>&, const TileGrid<1, uint8_t>&,
                                              uint32_t, bool, const float*, BlendMode);
template void applyCoverage<5, float, uint8_t>(TileGrid<5, float>&, const TileGrid<1, uint8_t>&,
                                               uint32_t, bool, const float*, BlendMode);

template void applyCoverage<4, uint8_t, float>(TileGrid<4, uint8_t>&, const TileGrid<1, float>&,
                                               uint32_t, bool, const float*, BlendMode);
template void applyCoverage<4, uint16_t, float>(TileGrid<4, uint16_t>&, const TileGrid<1, float>&,
                                                uint32_t, bool, const float*, BlendMode);
template void applyCoverage<4, Half, float>(TileGrid<4, Half>&, const TileGrid<1, float>&,
                                            uint32_t, bool, const float*, BlendMode);
template void applyCoverage<4, float, float>(TileGrid<4, float>&, const TileGrid<1, float>&,
                                             uint32_t, bool, const float*, BlendMode);
template void applyCoverage<5, uint8_t, float>(TileGrid<5, uint8_t>&, const TileGrid<1, float>&,
                                               uint32_t, bool, const float*, BlendMode);
template void applyCoverage<5, uint16_t, float>(TileGrid<5, uint16_t>&, const TileGrid<1, float>&,
                                                uint32_t, bool, const float*, BlendMode);
template void applyCoverage<5, Half, float>(TileGrid<5, Half>&, const TileGrid<1, float>&,
                                            uint32_t, bool, const float*, BlendMode);
template void applyCoverage<5, float, float>(TileGrid<5, float>&, const TileGrid<1, float>&,
                                             uint32_t, bool, const float*, BlendMode);

template void applyCoverageColour<4, uint8_t>(TileGrid<4, uint8_t>&, const TileGrid<1, float>&,
                                              const TileGrid<4, float>&, float, BlendMode,
                                              const TileGrid<1>*, bool);
template void applyCoverageColour<4, uint16_t>(TileGrid<4, uint16_t>&, const TileGrid<1, float>&,
                                               const TileGrid<4, float>&, float, BlendMode,
                                               const TileGrid<1>*, bool);
template void applyCoverageColour<4, Half>(TileGrid<4, Half>&, const TileGrid<1, float>&,
                                           const TileGrid<4, float>&, float, BlendMode,
                                           const TileGrid<1>*, bool);
template void applyCoverageColour<4, float>(TileGrid<4, float>&, const TileGrid<1, float>&,
                                            const TileGrid<4, float>&, float, BlendMode,
                                            const TileGrid<1>*, bool);
template void applyCoverageColour<5, uint8_t>(TileGrid<5, uint8_t>&, const TileGrid<1, float>&,
                                              const TileGrid<4, float>&, float, BlendMode,
                                              const TileGrid<1>*, bool);
template void applyCoverageColour<5, uint16_t>(TileGrid<5, uint16_t>&, const TileGrid<1, float>&,
                                               const TileGrid<4, float>&, float, BlendMode,
                                               const TileGrid<1>*, bool);
template void applyCoverageColour<5, Half>(TileGrid<5, Half>&, const TileGrid<1, float>&,
                                           const TileGrid<4, float>&, float, BlendMode,
                                           const TileGrid<1>*, bool);
template void applyCoverageColour<5, float>(TileGrid<5, float>&, const TileGrid<1, float>&,
                                            const TileGrid<4, float>&, float, BlendMode,
                                            const TileGrid<1>*, bool);

} // namespace prisma
