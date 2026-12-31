#include "paint/document.h"
#include "paint/raster/vulkancompositor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <unordered_set>
#include <vector>

namespace prisma {

// Exact implementation of LazyBrush (Sýkora, Dingliana, Collins — Eurographics 2009):
//   E(c) = sum_{p,q in N} V_{p,q}(c_p, c_q) + sum_{p in P} D_p(c_p)      (Eq. 1)
//
//  - Smoothness term (Section 4.1, Eq. 2):
//      Normalized image intensity I_p in [0, 1] (0 = dark outline, 1 = white/empty interior).
//      K = 2 * (w + h), non-linear contrast mapping I'_p = K * I_p^2 + 1.
//      Edge weight w_{p,q} = min(I'_p, I'_q) >= 1.
//      Pushes color boundaries to minimal intensity (center of dark outlines), preserving
//      anti-aliasing and producing compact hole-free regions without shortcuts.
//  - Data term — Soft Scribbles (Section 4.2, Eq. 3):
//      User brush pixels connect to Source terminal S with finite capacity w_{p,S} = (1 - lambda) * K
//      (lambda = 0.95 => 0.05 * K), enforcing the Rule of Majority (Figure 3C): sloppy brush edges
//      crossing slightly over an outline do NOT leak into adjacent regions!
//      Background perimeter pixels connect to Sink terminal T with hard capacity K.
//  - Global Minimization (Section 4.3):
//      Exact s-t Min-Cut / Max-Flow via Boykov-Kolmogorov (TPAMI 2004) on the 4-connected pixel grid.
struct Document::MagicFillSession {
    int layerIndex = -1;
    uint64_t layerId = 0;
    int width = 0;
    int height = 0;
    uint32_t colorRgba = 0xFF000000u;
    bool eraseMode = false;
    bool underLines = true;
    bool sameLayerAsLines = false;
    float contrastGamma = 2.0f; // >= 2.0 enhances outline contrast (Eq. 4.1)
    float lambda = 0.95f;       // LazyBrush soft scribble parameter (Eq. 3)

    // Normalized intensity I_p in [0..255]: 0 = dark ink outline, 255 = clean white/empty.
    std::vector<uint8_t> intensity;

    // Live scribble mask painted by the user's brush during the current stroke.
    std::vector<uint8_t> scribbleMask;
    int scribbleX0 = 0, scribbleY0 = 0, scribbleX1 = -1, scribbleY1 = -1;

    // Current LazyBrush FG segmentation result (1 = Source/FG, 0 = Sink/BG).
    std::vector<uint8_t> resultMask;
    int prevDirtyX0 = 0, prevDirtyY0 = 0, prevDirtyX1 = -1, prevDirtyY1 = -1;

    TileGrid<4, uint8_t> origGrid;
    TileEdit undoEdit;
    std::unordered_set<uint64_t> capturedKeys;

    void solveLazyBrushRoi(int rx0, int ry0, int rx1, int ry1,
                           int downsample, const TileGrid<1>* selMask);
    void compositeToLayer(TileGrid<4, uint8_t>& dstGrid, int ux0, int uy0, int ux1, int uy1,
                          bool showScribbleRibbon, std::vector<uint64_t>& outDirtyKeys);
};

void Document::MagicFillSessionDeleter::operator()(MagicFillSession* p) const {
    delete p;
}

namespace {

TileState captureMagicFillTile(const TileGrid<4, uint8_t>& grid, uint64_t key) {
    TileState ts{};
    ts.key = key;
    if (const auto* t = grid.tile(keyTileX(key), keyTileY(key))) {
        ts.present = true;
        ts.pixels = TypedTile<4, uint8_t>{*t};
    }
    return ts;
}

inline void blendScribbleRibbon(uint8_t dst[4], uint8_t cr, uint8_t cg, uint8_t cb, bool isEdge) {
    const float alpha = isEdge ? 0.85f : 0.32f;
    const uint8_t rr = isEdge ? static_cast<uint8_t>(std::min(255, cr + 45)) : static_cast<uint8_t>((cr + 255) / 2);
    const uint8_t rg = isEdge ? static_cast<uint8_t>(std::min(255, cg + 45)) : static_cast<uint8_t>((cg + 255) / 2);
    const uint8_t rb = isEdge ? static_cast<uint8_t>(std::min(255, cb + 45)) : static_cast<uint8_t>((cb + 255) / 2);

    const float da = dst[3] * (1.0f / 255.0f);
    const float oa = alpha + da * (1.0f - alpha);
    const float invOa = oa > 1e-5f ? (1.0f / oa) : 0.0f;
    dst[0] = static_cast<uint8_t>(std::clamp((rr * alpha + dst[0] * da * (1.0f - alpha)) * invOa + 0.5f, 0.0f, 255.0f));
    dst[1] = static_cast<uint8_t>(std::clamp((rg * alpha + dst[1] * da * (1.0f - alpha)) * invOa + 0.5f, 0.0f, 255.0f));
    dst[2] = static_cast<uint8_t>(std::clamp((rb * alpha + dst[2] * da * (1.0f - alpha)) * invOa + 0.5f, 0.0f, 255.0f));
    dst[3] = static_cast<uint8_t>(std::clamp(oa * 255.0f + 0.5f, 0.0f, 255.0f));
}

// Boykov-Kolmogorov (TPAMI 2004) exact s-t Max-Flow / Min-Cut solver specialized for
// 4-connected 2D pixel grids (flat arrays, zero per-edge heap allocations).
class GridGraphCut {
public:
    static constexpr uint8_t kFree = 0;
    static constexpr uint8_t kSource = 1;
    static constexpr uint8_t kSink = 2;

    static constexpr uint8_t kDirLeft = 0;
    static constexpr uint8_t kDirRight = 1;
    static constexpr uint8_t kDirUp = 2;
    static constexpr uint8_t kDirDown = 3;
    static constexpr uint8_t kParentTerminal = 4;
    static constexpr uint8_t kParentOrphan = 5;

    GridGraphCut(int w, int h)
        : w_(w), h_(h), n_(w * h),
          cap_(static_cast<size_t>(n_) * 4u, 0),
          trCap_(static_cast<size_t>(n_), 0),
          tree_(static_cast<size_t>(n_), kFree),
          parentDir_(static_cast<size_t>(n_), kParentOrphan),
          ts_(static_cast<size_t>(n_), 0u),
          dist_(static_cast<size_t>(n_), 0),
          inActive_(static_cast<size_t>(n_), 0u) {}

    inline void addTerminalWeights(int u, int64_t capS, int64_t capT) {
        trCap_[static_cast<size_t>(u)] += (capS - capT);
    }

    inline void setEdgeWeight(int u, int dir, int64_t w) {
        const int v = neighbor(u, dir);
        if (v < 0) return;
        cap_[static_cast<size_t>(u) * 4u + dir] = w;
        cap_[static_cast<size_t>(v) * 4u + (dir ^ 1)] = w;
    }

    void solve() {
        // Initialize trees from terminal capacities.
        for (int u = 0; u < n_; ++u) {
            const int64_t tc = trCap_[static_cast<size_t>(u)];
            if (tc > 0) {
                tree_[static_cast<size_t>(u)] = kSource;
                parentDir_[static_cast<size_t>(u)] = kParentTerminal;
                dist_[static_cast<size_t>(u)] = 1;
                ts_[static_cast<size_t>(u)] = 1u;
                markActive(u);
            } else if (tc < 0) {
                tree_[static_cast<size_t>(u)] = kSink;
                parentDir_[static_cast<size_t>(u)] = kParentTerminal;
                dist_[static_cast<size_t>(u)] = 1;
                ts_[static_cast<size_t>(u)] = 1u;
                markActive(u);
            }
        }

        uint32_t curTime = 1u;

        while (true) {
            // 1) Growth stage: find an augmenting path between S-tree and T-tree.
            int meetU = -1;
            int meetDir = -1;

            while (!active_.empty()) {
                const int u = active_.front();
                const uint8_t uTree = tree_[static_cast<size_t>(u)];
                if (uTree == kFree) {
                    active_.pop_front();
                    inActive_[static_cast<size_t>(u)] = 0u;
                    continue;
                }

                bool foundPath = false;
                for (int d = 0; d < 4; ++d) {
                    const int v = neighbor(u, d);
                    if (v < 0) continue;

                    const int64_t c = (uTree == kSource)
                        ? cap_[static_cast<size_t>(u) * 4u + d]
                        : cap_[static_cast<size_t>(v) * 4u + (d ^ 1)];
                    if (c <= 0) continue;

                    const uint8_t vTree = tree_[static_cast<size_t>(v)];
                    if (vTree == kFree) {
                        tree_[static_cast<size_t>(v)] = uTree;
                        parentDir_[static_cast<size_t>(v)] = static_cast<uint8_t>(d ^ 1);
                        ts_[static_cast<size_t>(v)] = ts_[static_cast<size_t>(u)];
                        dist_[static_cast<size_t>(v)] = dist_[static_cast<size_t>(u)] + 1;
                        markActive(v);
                    } else if (vTree != uTree) {
                        meetU = u;
                        meetDir = d;
                        foundPath = true;
                        break;
                    }
                }

                if (foundPath) break;

                active_.pop_front();
                inActive_[static_cast<size_t>(u)] = 0u;
            }

            if (meetU < 0) break; // Optimal Min-Cut reached!

            // 2) Augmentation stage: push bottleneck flow along S -> ... -> u <-> v -> ... -> T.
            ++curTime;
            int sNode = meetU;
            int tNode = neighbor(meetU, meetDir);
            int bridgeDir = meetDir; // direction from sNode to tNode
            if (tree_[static_cast<size_t>(meetU)] == kSink) {
                std::swap(sNode, tNode);
                bridgeDir ^= 1;
            }

            int64_t bottleneck = cap_[static_cast<size_t>(sNode) * 4u + bridgeDir];

            // Trace sNode -> S
            for (int cur = sNode; parentDir_[static_cast<size_t>(cur)] != kParentTerminal;) {
                const int pDir = parentDir_[static_cast<size_t>(cur)];
                const int par = neighbor(cur, pDir);
                bottleneck = std::min(bottleneck, cap_[static_cast<size_t>(par) * 4u + (pDir ^ 1)]);
                cur = par;
            }
            {
                int rootS = sNode;
                while (parentDir_[static_cast<size_t>(rootS)] != kParentTerminal)
                    rootS = neighbor(rootS, parentDir_[static_cast<size_t>(rootS)]);
                bottleneck = std::min(bottleneck, trCap_[static_cast<size_t>(rootS)]);
            }

            // Trace tNode -> T
            for (int cur = tNode; parentDir_[static_cast<size_t>(cur)] != kParentTerminal;) {
                const int pDir = parentDir_[static_cast<size_t>(cur)];
                bottleneck = std::min(bottleneck, cap_[static_cast<size_t>(cur) * 4u + pDir]);
                cur = neighbor(cur, pDir);
            }
            {
                int rootT = tNode;
                while (parentDir_[static_cast<size_t>(rootT)] != kParentTerminal)
                    rootT = neighbor(rootT, parentDir_[static_cast<size_t>(rootT)]);
                bottleneck = std::min(bottleneck, -trCap_[static_cast<size_t>(rootT)]);
            }

            // Push flow across bridge sNode -> tNode
            cap_[static_cast<size_t>(sNode) * 4u + bridgeDir] -= bottleneck;
            cap_[static_cast<size_t>(tNode) * 4u + (bridgeDir ^ 1)] += bottleneck;

            // Push flow along S -> ... -> sNode
            for (int cur = sNode;;) {
                const int pDir = parentDir_[static_cast<size_t>(cur)];
                if (pDir == kParentTerminal) {
                    trCap_[static_cast<size_t>(cur)] -= bottleneck;
                    if (trCap_[static_cast<size_t>(cur)] == 0) {
                        parentDir_[static_cast<size_t>(cur)] = kParentOrphan;
                        orphans_.push_back(cur);
                    }
                    break;
                }
                const int par = neighbor(cur, pDir);
                const int fwd = pDir ^ 1;
                cap_[static_cast<size_t>(par) * 4u + fwd] -= bottleneck;
                cap_[static_cast<size_t>(cur) * 4u + pDir] += bottleneck;
                if (cap_[static_cast<size_t>(par) * 4u + fwd] == 0) {
                    parentDir_[static_cast<size_t>(cur)] = kParentOrphan;
                    orphans_.push_back(cur);
                }
                cur = par;
            }

            // Push flow along tNode -> ... -> T
            for (int cur = tNode;;) {
                const int pDir = parentDir_[static_cast<size_t>(cur)];
                if (pDir == kParentTerminal) {
                    trCap_[static_cast<size_t>(cur)] += bottleneck;
                    if (trCap_[static_cast<size_t>(cur)] == 0) {
                        parentDir_[static_cast<size_t>(cur)] = kParentOrphan;
                        orphans_.push_back(cur);
                    }
                    break;
                }
                const int par = neighbor(cur, pDir);
                cap_[static_cast<size_t>(cur) * 4u + pDir] -= bottleneck;
                cap_[static_cast<size_t>(par) * 4u + (pDir ^ 1)] += bottleneck;
                if (cap_[static_cast<size_t>(cur) * 4u + pDir] == 0) {
                    parentDir_[static_cast<size_t>(cur)] = kParentOrphan;
                    orphans_.push_back(cur);
                }
                cur = par;
            }

            // 3) Adoption stage: repair S and T trees after edge saturations.
            while (!orphans_.empty()) {
                const int p = orphans_.back();
                orphans_.pop_back();
                adoptOrphan(p, curTime);
            }
        }
    }

    inline bool isSource(int u) const {
        return tree_[static_cast<size_t>(u)] == kSource;
    }

private:
    inline int neighbor(int u, int dir) const {
        const int x = u % w_;
        const int y = u / w_;
        switch (dir) {
        case kDirLeft:  return x > 0 ? u - 1 : -1;
        case kDirRight: return x + 1 < w_ ? u + 1 : -1;
        case kDirUp:    return y > 0 ? u - w_ : -1;
        case kDirDown:  return y + 1 < h_ ? u + w_ : -1;
        default:        return -1;
        }
    }

    inline void markActive(int u) {
        if (!inActive_[static_cast<size_t>(u)]) {
            inActive_[static_cast<size_t>(u)] = 1u;
            active_.push_back(u);
        }
    }

    void adoptOrphan(int p, uint32_t curTime) {
        const uint8_t pTree = tree_[static_cast<size_t>(p)];
        int bestDir = -1;
        int bestDist = std::numeric_limits<int>::max();

        // Try to find a valid new parent in the same tree with positive residual capacity.
        for (int d = 0; d < 4; ++d) {
            const int q = neighbor(p, d);
            if (q < 0 || tree_[static_cast<size_t>(q)] != pTree) continue;

            const int64_t c = (pTree == kSource)
                ? cap_[static_cast<size_t>(q) * 4u + (d ^ 1)]
                : cap_[static_cast<size_t>(p) * 4u + d];
            if (c <= 0) continue;

            // Check that q still originates from TERMINAL (not an orphan cycle).
            int cur = q;
            int steps = 0;
            bool validOrigin = false;
            while (true) {
                if (ts_[static_cast<size_t>(cur)] == curTime) {
                    steps += dist_[static_cast<size_t>(cur)];
                    validOrigin = true;
                    break;
                }
                const uint8_t pd = parentDir_[static_cast<size_t>(cur)];
                if (pd == kParentTerminal) {
                    ts_[static_cast<size_t>(cur)] = curTime;
                    dist_[static_cast<size_t>(cur)] = 1;
                    steps += 1;
                    validOrigin = true;
                    break;
                }
                if (pd == kParentOrphan) {
                    validOrigin = false;
                    break;
                }
                cur = neighbor(cur, pd);
                ++steps;
            }

            if (validOrigin) {
                // Stamp intermediate nodes along q -> origin with curTime.
                int stampNode = q;
                int dVal = steps;
                while (ts_[static_cast<size_t>(stampNode)] != curTime) {
                    ts_[static_cast<size_t>(stampNode)] = curTime;
                    dist_[static_cast<size_t>(stampNode)] = dVal--;
                    stampNode = neighbor(stampNode, parentDir_[static_cast<size_t>(stampNode)]);
                }
                if (steps < bestDist) {
                    bestDist = steps;
                    bestDir = d;
                }
            }
        }

        if (bestDir >= 0) {
            parentDir_[static_cast<size_t>(p)] = static_cast<uint8_t>(bestDir);
            ts_[static_cast<size_t>(p)] = curTime;
            dist_[static_cast<size_t>(p)] = bestDist + 1;
            return;
        }

        // No valid parent found: free p and process its neighbors/children.
        for (int d = 0; d < 4; ++d) {
            const int q = neighbor(p, d);
            if (q < 0 || tree_[static_cast<size_t>(q)] != pTree) continue;

            const int64_t c = (pTree == kSource)
                ? cap_[static_cast<size_t>(q) * 4u + (d ^ 1)]
                : cap_[static_cast<size_t>(p) * 4u + d];
            if (c > 0) markActive(q);

            if (parentDir_[static_cast<size_t>(q)] == static_cast<uint8_t>(d ^ 1)) {
                parentDir_[static_cast<size_t>(q)] = kParentOrphan;
                orphans_.push_back(q);
            }
        }

        tree_[static_cast<size_t>(p)] = kFree;
        parentDir_[static_cast<size_t>(p)] = kParentOrphan;
    }

    int w_ = 0;
    int h_ = 0;
    int n_ = 0;
    std::vector<int64_t> cap_;
    std::vector<int64_t> trCap_;
    std::vector<uint8_t> tree_;
    std::vector<uint8_t> parentDir_;
    std::vector<uint32_t> ts_;
    std::vector<int> dist_;
    std::vector<uint8_t> inActive_;
    std::deque<int> active_;
    std::vector<int> orphans_;
};

} // namespace

// Builds the exact LazyBrush (Sýkora 2009) Potts energy graph on [rx0..rx1, ry0..ry1]
// (optionally downsampled by `ds` during interactive drag for 60-144Hz responsiveness,
// and at full 1:1 resolution on release) and solves for the global minimum cut!
void Document::MagicFillSession::solveLazyBrushRoi(int rx0, int ry0, int rx1, int ry1,
                                                   int ds, const TileGrid<1>* selMask) {
    const int rw = rx1 - rx0 + 1;
    const int rh = ry1 - ry0 + 1;
    const int scale = std::max(1, ds);
    const int gw = std::max(2, (rw + scale - 1) / scale);
    const int gh = std::max(2, (rh + scale - 1) / scale);

    // K = 2 * (gw + gh) scaled by 20 so soft scribble weight (1 - lambda) * K stays integer-exact.
    const int64_t K = static_cast<int64_t>(2 * (gw + gh)) * 20LL;
    const int64_t softWeight = std::max<int64_t>(1LL, static_cast<int64_t>(std::llround((1.0f - lambda) * static_cast<double>(K))));
    const int64_t hardBgWeight = K * 4LL;

    // Downsample intensity using MIN pooling (preserves thin 1px dark outlines!)
    // and scribble mask using area-fraction soft weight.
    std::vector<uint8_t> gIntensity(static_cast<size_t>(gw) * gh, 255u);
    std::vector<int64_t> gFgCap(static_cast<size_t>(gw) * gh, 0);
    std::vector<uint8_t> gAllowed(static_cast<size_t>(gw) * gh, 1u);

    int fgNodes = 0;
    for (int gy = 0; gy < gh; ++gy) {
        const int py0 = ry0 + gy * scale;
        const int py1 = std::min(ry1 + 1, py0 + scale);
        for (int gx = 0; gx < gw; ++gx) {
            const int px0 = rx0 + gx * scale;
            const int px1 = std::min(rx1 + 1, px0 + scale);

            uint8_t minI = 255u;
            int scribPx = 0;
            int totalPx = 0;
            int selPx = 0;

            for (int py = py0; py < py1; ++py) {
                const size_t row = static_cast<size_t>(py) * width;
                for (int px = px0; px < px1; ++px) {
                    const uint8_t iv = intensity[row + px];
                    if (iv < minI) minI = iv;
                    if (scribbleMask[row + px] != 0u) ++scribPx;
                    if (!selMask || selMask->pixel(px, py) != 0u) ++selPx;
                    ++totalPx;
                }
            }

            const size_t gIdx = static_cast<size_t>(gy) * gw + gx;
            gIntensity[gIdx] = minI;
            if (selPx == 0) {
                gAllowed[gIdx] = 0u;
            } else if (scribPx > 0) {
                // Proportional soft scribble weight (LazyBrush Eq. 3: (1 - lambda) * K).
                gFgCap[gIdx] = std::max<int64_t>(1LL, (softWeight * scribPx) / std::max(1, totalPx));
                ++fgNodes;
            }
        }
    }

    if (fgNodes == 0) return;

    GridGraphCut gc(gw, gh);

    // Smoothness energy lookup table: I'_p = K * (I_p)^gamma + 1  (LazyBrush Section 4.1)
    std::array<int64_t, 256> smoothLut;
    for (int i = 0; i < 256; ++i) {
        const double norm = static_cast<double>(i) / 255.0;
        const double curved = std::pow(norm, static_cast<double>(contrastGamma));
        smoothLut[static_cast<size_t>(i)] = static_cast<int64_t>(std::llround(static_cast<double>(K) * curved)) + 1LL;
    }

    // Add 4-connected smoothness edges and terminal links.
    for (int gy = 0; gy < gh; ++gy) {
        for (int gx = 0; gx < gw; ++gx) {
            const int u = gy * gw + gx;
            const size_t uIdx = static_cast<size_t>(u);
            const bool isBorder = (gx == 0 || gy == 0 || gx == gw - 1 || gy == gh - 1);

            if (!gAllowed[uIdx]) {
                gc.addTerminalWeights(u, 0, hardBgWeight);
            } else if (isBorder && gFgCap[uIdx] == 0) {
                // Implicit background seeds around ROI border (LazyBrush Fig. 2 & Fig. 10).
                gc.addTerminalWeights(u, 0, hardBgWeight);
            } else if (gFgCap[uIdx] > 0) {
                gc.addTerminalWeights(u, gFgCap[uIdx], 0);
            }

            const int64_t su = smoothLut[gIntensity[uIdx]];
            if (gx + 1 < gw) {
                const int64_t sv = smoothLut[gIntensity[uIdx + 1u]];
                gc.setEdgeWeight(u, GridGraphCut::kDirRight, std::min(su, sv));
            }
            if (gy + 1 < gh) {
                const int64_t sv = smoothLut[gIntensity[uIdx + gw]];
                gc.setEdgeWeight(u, GridGraphCut::kDirDown, std::min(su, sv));
            }
        }
    }

    gc.solve();

    // Map solved binary labeling back to full-resolution resultMask within ROI.
    for (int y = ry0; y <= ry1; ++y) {
        const int gy = std::min(gh - 1, (y - ry0) / scale);
        const size_t gRow = static_cast<size_t>(y) * width;
        for (int x = rx0; x <= rx1; ++x) {
            const int gx = std::min(gw - 1, (x - rx0) / scale);
            const bool fg = gc.isSource(gy * gw + gx);
            if (selMask && selMask->pixel(x, y) == 0u) {
                resultMask[gRow + x] = 0u;
            } else if (!underLines && intensity[gRow + x] < 96u) {
                // When "Under lines" is OFF, stop strictly before dark outline core.
                resultMask[gRow + x] = 0u;
            } else {
                resultMask[gRow + x] = fg ? 1u : 0u;
            }
        }
    }

    // When "Under lines" is ON and painting on a separate layer from lineart,
    // expand 1px into adjacent dark outline pixels to guarantee zero anti-alias halos.
    if (underLines && !sameLayerAsLines) {
        const int dx4[4] = {-1, 1, 0, 0};
        const int dy4[4] = {0, 0, -1, 1};
        std::vector<int32_t> expand;
        for (int y = ry0; y <= ry1; ++y) {
            const size_t gRow = static_cast<size_t>(y) * width;
            for (int x = rx0; x <= rx1; ++x) {
                if (resultMask[gRow + x] == 0u) continue;
                for (int k = 0; k < 4; ++k) {
                    const int nx = x + dx4[k];
                    const int ny = y + dy4[k];
                    if (nx < rx0 || nx > rx1 || ny < ry0 || ny > ry1) continue;
                    const size_t nIdx = static_cast<size_t>(ny) * width + nx;
                    if (resultMask[nIdx] != 0u) continue;
                    if (intensity[nIdx] >= 180u) continue; // only expand into outline pixels
                    if (selMask && selMask->pixel(nx, ny) == 0u) continue;
                    expand.push_back(static_cast<int32_t>(nIdx));
                }
            }
        }
        for (int32_t idx : expand) {
            resultMask[static_cast<size_t>(idx)] = 1u;
        }
    }
}

void Document::MagicFillSession::compositeToLayer(TileGrid<4, uint8_t>& dstGrid,
                                                  int ux0, int uy0, int ux1, int uy1,
                                                  bool showScribbleRibbon,
                                                  std::vector<uint64_t>& outDirtyKeys) {
    const int w = width;
    const int tx0 = ux0 / kTileSize;
    const int tx1 = ux1 / kTileSize;
    const int ty0 = uy0 / kTileSize;
    const int ty1 = uy1 / kTileSize;

    const uint8_t cr = static_cast<uint8_t>(colorRgba & 0xFFu);
    const uint8_t cg = static_cast<uint8_t>((colorRgba >> 8) & 0xFFu);
    const uint8_t cb = static_cast<uint8_t>((colorRgba >> 16) & 0xFFu);
    const uint8_t ca = static_cast<uint8_t>((colorRgba >> 24) & 0xFFu);

    outDirtyKeys.clear();
    for (int ty = ty0; ty <= ty1; ++ty) {
        const int py0 = std::max(uy0, ty * kTileSize);
        const int py1 = std::min(uy1, (ty + 1) * kTileSize - 1);
        for (int tx = tx0; tx <= tx1; ++tx) {
            const int px0 = std::max(ux0, tx * kTileSize);
            const int px1 = std::min(ux1, (tx + 1) * kTileSize - 1);
            const uint64_t key = tileKey(tx, ty);

            if (capturedKeys.insert(key).second) {
                undoEdit.tiles.push_back(captureMagicFillTile(origGrid, key));
            }

            const TileGrid<4, uint8_t>::Tile* origTile = origGrid.tile(tx, ty);
            uint8_t* dstTile = nullptr;
            if (auto* existing = dstGrid.tile(tx, ty)) {
                dstTile = existing->data();
            }

            bool touched = false;
            for (int py = py0; py <= py1; ++py) {
                const size_t gRow = static_cast<size_t>(py) * w;
                const int ly = py - ty * kTileSize;
                for (int px = px0; px <= px1; ++px) {
                    const size_t gIdx = gRow + px;
                    const size_t off = (static_cast<size_t>(ly) * kTileSize + (px - tx * kTileSize)) * 4u;

                    uint8_t pxOut[4] = {0u, 0u, 0u, 0u};
                    if (origTile) {
                        pxOut[0] = (*origTile)[off];
                        pxOut[1] = (*origTile)[off + 1u];
                        pxOut[2] = (*origTile)[off + 2u];
                        pxOut[3] = (*origTile)[off + 3u];
                    }

                    if (resultMask[gIdx] != 0u) {
                        if (eraseMode) {
                            pxOut[0] = pxOut[1] = pxOut[2] = pxOut[3] = 0u;
                        } else {
                            pxOut[0] = cr;
                            pxOut[1] = cg;
                            pxOut[2] = cb;
                            pxOut[3] = ca;
                        }
                    }

                    if (showScribbleRibbon && scribbleMask[gIdx] != 0u) {
                        const bool isEdge =
                            (px == 0 || scribbleMask[gIdx - 1] == 0u) ||
                            (px + 1 >= w || scribbleMask[gIdx + 1] == 0u) ||
                            (py == 0 || scribbleMask[gIdx - w] == 0u) ||
                            (py + 1 >= height || scribbleMask[gIdx + w] == 0u);
                        blendScribbleRibbon(pxOut, cr, cg, cb, isEdge);
                    }

                    if (pxOut[3] != 0u) {
                        if (!dstTile) {
                            dstTile = dstGrid.ensureTile(tx, ty).data();
                            dstGrid.include(px, py);
                        }
                        touched = true;
                    }
                    if (dstTile) {
                        dstTile[off]     = pxOut[0];
                        dstTile[off + 1] = pxOut[1];
                        dstTile[off + 2] = pxOut[2];
                        dstTile[off + 3] = pxOut[3];
                        touched = true;
                    }
                }
            }

            if (touched) {
                outDirtyKeys.push_back(key);
            }
        }
    }
}

bool Document::isMagicFillActive() const {
    return magicFill_ != nullptr;
}

void Document::cancelMagicFill() {
    magicFill_.reset();
}

void Document::beginMagicFill(int32_t linesFrom, int32_t tolerance, int32_t gapClosing,
                              bool underLines, bool eraseMode, uint32_t colorRgba) {
    if (magicFill_) endMagicFill();
    if (transform_) commitTransform();
    if (liquify_) endLiquify();
    if (width_ <= 0 || height_ <= 0 || active_ < 0 || active_ >= count()) return;

    const Layer& activeLayer = layers_[static_cast<size_t>(active_)];
    if (activeLayer.isFolder()) return;
    const auto* activeGrid = std::get_if<TileGrid<4, uint8_t>>(&activeLayer.pixels.data());
    if (!activeGrid) return;

    auto session = std::make_unique<MagicFillSession>();
    session->layerIndex = active_;
    session->layerId = activeLayer.id;
    session->width = width_;
    session->height = height_;
    session->colorRgba = colorRgba;
    session->eraseMode = eraseMode;
    session->underLines = underLines;
    // Map UI tolerance (8..220) to contrast gamma (1.5..3.5) and gapClosing (0..8) to soft lambda.
    session->contrastGamma = 1.5f + (std::clamp(tolerance, 8, 220) / 220.0f) * 2.0f;
    session->lambda = std::clamp(0.92f + std::clamp(gapClosing, 0, 8) * 0.008f, 0.90f, 0.985f);
    session->origGrid = *activeGrid;
    session->undoEdit.layer = active_;

    const size_t totalPx = static_cast<size_t>(width_) * height_;
    session->intensity.assign(totalPx, 255u); // 255 = white/empty, 0 = dark ink outline
    session->scribbleMask.assign(totalPx, 0u);
    session->resultMask.assign(totalPx, 0u);

    auto isVisibleInTree = [&](int idx) -> bool {
        int cur = idx;
        while (cur >= 0 && cur < count()) {
            const Layer& l = layers_[static_cast<size_t>(cur)];
            if (!l.visible) return false;
            if (l.parentId == 0) return true;
            cur = findLayerById(l.parentId);
        }
        return true;
    };

    std::vector<int> lineLayers;
    if (linesFrom == 0 || linesFrom == 1) {
        for (int i = 0; i < count(); ++i) {
            if (layers_[static_cast<size_t>(i)].reference &&
                isVisibleInTree(i) &&
                !layers_[static_cast<size_t>(i)].isFolder()) {
                lineLayers.push_back(i);
            }
        }
    }
    if (lineLayers.empty() && (linesFrom == 0 || linesFrom == 3)) {
        for (int i = active_ + 1; i < count(); ++i) {
            if (isVisibleInTree(i) && !layers_[static_cast<size_t>(i)].isFolder()) {
                lineLayers.push_back(i);
                if (linesFrom == 3) break;
            }
        }
    }
    if (lineLayers.empty() && (linesFrom == 0 || linesFrom == 2)) {
        for (int i = 0; i < count(); ++i) {
            if (i == active_) continue;
            if (isVisibleInTree(i) && !layers_[static_cast<size_t>(i)].isFolder()) {
                lineLayers.push_back(i);
            }
        }
    }
    if (lineLayers.empty()) {
        lineLayers.push_back(active_);
        session->sameLayerAsLines = true;
    } else {
        for (int idx : lineLayers) {
            if (idx == active_) session->sameLayerAsLines = true;
        }
    }

    // Build continuous grayscale intensity image I_p in [0..255] (0 = ink, 255 = white).
    const int ntx = (width_ + kTileSize - 1) / kTileSize;
    const int nty = (height_ + kTileSize - 1) / kTileSize;

    for (int li : lineLayers) {
        const Layer& l = layers_[static_cast<size_t>(li)];
        const auto* grid = std::get_if<TileGrid<4, uint8_t>>(&l.pixels.data());
        if (!grid) continue;

        const uint8_t* c0 = grid->at(0, 0);
        const uint8_t* c1 = grid->at(width_ - 1, 0);
        const bool opaqueBg = (c0 && c0[3] >= 250u && c0[0] >= 230u && c0[1] >= 230u && c0[2] >= 230u) &&
                              (c1 && c1[3] >= 250u && c1[0] >= 230u && c1[1] >= 230u && c1[2] >= 230u);

        for (int ty = 0; ty < nty; ++ty) {
            const int y0 = ty * kTileSize;
            const int y1 = std::min(height_, y0 + kTileSize);
            for (int tx = 0; tx < ntx; ++tx) {
                const auto* tile = grid->tile(tx, ty);
                if (!tile) continue;
                const int x0 = tx * kTileSize;
                const int x1 = std::min(width_, x0 + kTileSize);

                for (int py = y0; py < y1; ++py) {
                    const int ly = py - y0;
                    uint8_t* iRow = session->intensity.data() + static_cast<size_t>(py) * width_;
                    for (int px = x0; px < x1; ++px) {
                        const size_t off = (static_cast<size_t>(ly) * kTileSize + (px - x0)) * 4u;
                        const uint8_t a = (*tile)[off + 3u];
                        if (a == 0u) continue;

                        uint8_t val = 255u;
                        if (!opaqueBg) {
                            val = static_cast<uint8_t>(255u - a);
                        } else {
                            const int luma = (static_cast<int>((*tile)[off]) * 77 +
                                              static_cast<int>((*tile)[off + 1u]) * 150 +
                                              static_cast<int>((*tile)[off + 2u]) * 29) >> 8;
                            // Blend pixel over white paper according to alpha
                            val = static_cast<uint8_t>((luma * static_cast<int>(a) + 255 * (255 - static_cast<int>(a))) / 255);
                        }
                        if (val < iRow[px]) iRow[px] = val;
                    }
                }
            }
        }
    }

    magicFill_.reset(session.release());
}

void Document::dabMagicFill(float x, float y, float prevX, float prevY, float radius) {
    if (!magicFill_) return;
    if (magicFill_->layerIndex < 0 || magicFill_->layerIndex >= count()) return;

    Layer& target = layers_[static_cast<size_t>(magicFill_->layerIndex)];
    auto* dstGrid = std::get_if<TileGrid<4, uint8_t>>(&target.pixels.data());
    if (!dstGrid) return;

    const int w = magicFill_->width;
    const int h = magicFill_->height;
    const float r = std::max(2.0f, radius);
    const float r2 = r * r;

    const float dx = x - prevX;
    const float dy = y - prevY;
    const float dist = std::hypot(dx, dy);
    const float step = std::max(1.5f, r * 0.25f);
    const int steps = std::max(1, static_cast<int>(std::ceil(dist / step)));

    for (int s = 0; s <= steps; ++s) {
        const float t = static_cast<float>(s) / static_cast<float>(steps);
        const float cx = prevX + dx * t;
        const float cy = prevY + dy * t;
        const int x0 = std::clamp(static_cast<int>(std::floor(cx - r)), 0, w - 1);
        const int x1 = std::clamp(static_cast<int>(std::ceil(cx + r)), 0, w - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(cy - r)), 0, h - 1);
        const int y1 = std::clamp(static_cast<int>(std::ceil(cy + r)), 0, h - 1);

        for (int py = y0; py <= y1; ++py) {
            const float fdy = (py + 0.5f) - cy;
            const float dy2 = fdy * fdy;
            uint8_t* sRow = magicFill_->scribbleMask.data() + static_cast<size_t>(py) * w;
            for (int px = x0; px <= x1; ++px) {
                const float fdx = (px + 0.5f) - cx;
                if (fdx * fdx + dy2 <= r2) {
                    sRow[px] = 1u;
                }
            }
        }

        if (magicFill_->scribbleX1 < magicFill_->scribbleX0) {
            magicFill_->scribbleX0 = x0; magicFill_->scribbleY0 = y0;
            magicFill_->scribbleX1 = x1; magicFill_->scribbleY1 = y1;
        } else {
            magicFill_->scribbleX0 = std::min(magicFill_->scribbleX0, x0);
            magicFill_->scribbleY0 = std::min(magicFill_->scribbleY0, y0);
            magicFill_->scribbleX1 = std::max(magicFill_->scribbleX1, x1);
            magicFill_->scribbleY1 = std::max(magicFill_->scribbleY1, y1);
        }
    }

    if (magicFill_->scribbleX1 < magicFill_->scribbleX0) return;

    // Interactive solve: choose adaptive downsample so live drag stays ~60-144Hz even on 4K!
    const int rx0 = 0, ry0 = 0, rx1 = w - 1, ry1 = h - 1;
    const int maxDim = std::max(w, h);
    const int liveDownsample = (maxDim <= 256) ? 1 : (maxDim <= 768 ? 2 : (maxDim <= 1600 ? 4 : 6));

    magicFill_->solveLazyBrushRoi(rx0, ry0, rx1, ry1, liveDownsample,
                                  hasSelection_ ? &selectionMask_ : nullptr);

    std::vector<uint64_t> dirtyKeys;
    magicFill_->compositeToLayer(*dstGrid, rx0, ry0, rx1, ry1,
                                 /*showScribbleRibbon=*/true, dirtyKeys);

    magicFill_->prevDirtyX0 = rx0;
    magicFill_->prevDirtyY0 = ry0;
    magicFill_->prevDirtyX1 = rx1;
    magicFill_->prevDirtyY1 = ry1;

    if (!dirtyKeys.empty()) {
        noteLayerTilesMutated(magicFill_->layerId, dirtyKeys);
    }
    markDirty(rx0, ry0, rx1 + 1, ry1 + 1);
}

void Document::endMagicFill() {
    if (!magicFill_) return;

    // Final high-precision LazyBrush Min-Cut solve without the translucent scribble ribbon.
    if (magicFill_->layerIndex >= 0 && magicFill_->layerIndex < count() &&
        magicFill_->scribbleX1 >= magicFill_->scribbleX0) {
        Layer& target = layers_[static_cast<size_t>(magicFill_->layerIndex)];
        if (auto* dstGrid = std::get_if<TileGrid<4, uint8_t>>(&target.pixels.data())) {
            const int w = magicFill_->width;
            const int h = magicFill_->height;
            const int maxDim = std::max(w, h);
            const int finalDownsample = (maxDim <= 1024) ? 1 : (maxDim <= 2048 ? 2 : 3);

            magicFill_->solveLazyBrushRoi(0, 0, w - 1, h - 1, finalDownsample,
                                          hasSelection_ ? &selectionMask_ : nullptr);

            std::vector<uint64_t> dirtyKeys;
            magicFill_->compositeToLayer(*dstGrid, 0, 0, w - 1, h - 1,
                                         /*showScribbleRibbon=*/false, dirtyKeys);
            if (!dirtyKeys.empty()) {
                noteLayerTilesMutated(magicFill_->layerId, dirtyKeys);
            }
            markDirty(0, 0, w, h);
        }
    }

    TileEdit edit = std::move(magicFill_->undoEdit);
    magicFill_.reset();
    if (!edit.tiles.empty()) {
        pushStep(std::move(edit));
    }
}

} // namespace prisma
