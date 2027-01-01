#include "d3d11_canvas_gpu.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include "d3d11_canvas_shaders_dxbc.h"
#include "paint/strokemask.h"

namespace prisma::desktop {

using Microsoft::WRL::ComPtr;

namespace {

constexpr uint32_t kInvalidSlot = 0xFFFFFFFFu;
constexpr uint32_t kColorTileUints = static_cast<uint32_t>(prisma::kTileSize * prisma::kTileSize);       // 4096 uints = 16 KB
constexpr uint32_t kMaskTileUints = static_cast<uint32_t>((prisma::kTileSize * prisma::kTileSize) / 4);  // 1024 uints = 4 KB
constexpr uint32_t kPreviewMaskTileFloats = static_cast<uint32_t>(prisma::kTileSize * prisma::kTileSize); // 4096 floats = 16 KB
constexpr uint32_t kMaxDispatchZ = 65535u;

struct alignas(16) GpuLayerDesc {
    float opacity = 1.0f;
    uint32_t blendMode = 0;
    uint32_t flags = 0; // bit0=visible, bit1=hasMaskEnabled, bit2=alphaLock, bit3=editingMask, bit4=isCorrection, bit5=hasPreview, bit6=previewErase
    float maskDefault = 1.0f;

    uint32_t corrKind = 0;
    float corrP0 = 0.0f;
    float corrP1 = 0.0f;
    float corrP2 = 0.0f;

    float corrP3 = 0.0f;
    float corrP4 = 1.0f;
    uint32_t previewColorRgba = 0;
    float previewLuma = 1.0f;
};
static_assert(sizeof(GpuLayerDesc) == 48, "GpuLayerDesc must match HLSL 48-byte layout");

struct alignas(16) GpuTileJob {
    int32_t tx = 0;
    int32_t ty = 0;
    uint32_t slotOffset = 0;
    uint32_t previewMaskSlot = kInvalidSlot;

    uint32_t selMaskSlot = kInvalidSlot;
    uint32_t validCols = 64;
    uint32_t validRows = 64;
    uint32_t pad0 = 0;
};
static_assert(sizeof(GpuTileJob) == 32, "GpuTileJob must match HLSL 32-byte layout");

struct alignas(16) CompositeDispatchCB {
    uint32_t jobOffset = 0;
    uint32_t jobCount = 0;
    uint32_t opCount = 0;
    uint32_t hasSelection = 0;
};
static_assert(sizeof(CompositeDispatchCB) == 16, "CompositeDispatchCB must be 16 bytes");

struct alignas(16) ViewportDrawCB {
    float bounds_px[4]; // x, y, w, h in physical pixels
    float viewport_px[4]; // render_target_w, render_target_h, dpi_scale, zoom
    float doc_params[4]; // doc_w, doc_h, pan_x_dip, pan_y_dip
    float rot_flip[4];   // cos_rad, sin_rad, flip_x (+1/-1), flip_y (+1/-1)
    uint32_t flags[4];   // ants_phase, has_selection, nearest_filter, draw_shadow
};
static_assert(sizeof(ViewportDrawCB) == 80, "ViewportDrawCB must be 80 bytes");

// Complete HLSL cs_5_0 layer compositor matching blend.h and document.cpp:
// - 26 W3C/CSP blend modes
// - Nested folders & clipping groups (PushGroup / Layer / PopGroup)
// - Sparse layer masks + maskDefault
// - Correction layers (HueSaturation, BrightnessContrast, Levels, Invert)
// - Live stroke preview with alphaLock, editingMask, erase, and selection clipping
// - Direct premultiplied RGBA8 write to RWTexture2D<unorm float4>
#if 0 // Reference HLSL source precompiled into d3d11_canvas_shaders_dxbc.h via `fxc /O3`
constexpr const char* kCompositeComputeHlsl = R"HLSL(
struct LayerDesc {
    float opacity;
    uint  blendMode;
    uint  flags; // bit0=visible, bit1=hasMaskEnabled, bit2=alphaLock, bit3=editingMask, bit4=isCorrection, bit5=hasPreview, bit6=previewErase
    float maskDefault;
    uint  corrKind;
    float corrP0;
    float corrP1;
    float corrP2;
    float corrP3;
    float corrP4;
    uint  previewColorRgba;
    float previewLuma;
};

struct CompositeOp {
    uint  kind;       // 0=PushGroup, 1=Layer, 2=PopGroup
    uint  layerIndex;
    uint  blendMode;
    uint  clip;
    float opacity;
    uint  pad0;
    uint  pad1;
    uint  pad2;
};

struct TileJob {
    int  tx;
    int  ty;
    uint slotOffset;
    uint previewMaskSlot;
    uint selMaskSlot;
    uint validCols;
    uint validRows;
    uint pad0;
};

cbuffer DispatchCB : register(b0) {
    uint jobOffset;
    uint jobCount;
    uint opCount;
    uint hasSelection;
};

StructuredBuffer<LayerDesc>   layers         : register(t0);
StructuredBuffer<CompositeOp> ops            : register(t1);
StructuredBuffer<TileJob>     jobs           : register(t2);
StructuredBuffer<uint>        tileColorSlots : register(t3);
StructuredBuffer<uint>        tileMaskSlots  : register(t4);
StructuredBuffer<uint>        colorPool      : register(t5);
StructuredBuffer<uint>        maskPool       : register(t6);
StructuredBuffer<float>       previewMasks   : register(t7);
StructuredBuffer<uint>        selMasks       : register(t8);

RWTexture2D<unorm float4>     outCanvas      : register(u0);

static const uint kInvalidSlot = 0xFFFFFFFFu;

float blendLuminance(float3 c) {
    return 0.3 * c.r + 0.59 * c.g + 0.11 * c.b;
}

float3 blendClipColor(float3 c) {
    float l = blendLuminance(c);
    float lo = min(c.r, min(c.g, c.b));
    float hi = max(c.r, max(c.g, c.b));
    if (lo < 0.0) {
        c = float3(l, l, l) + (c - float3(l, l, l)) * (l / max(1e-6, l - lo));
    }
    if (hi > 1.0) {
        c = float3(l, l, l) + (c - float3(l, l, l)) * ((1.0 - l) / max(1e-6, hi - l));
    }
    return c;
}

float3 blendSetLum(float3 c, float l) {
    float d = l - blendLuminance(c);
    return blendClipColor(c + float3(d, d, d));
}

float blendSaturation(float3 c) {
    return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
}

float3 blendSetSat(float3 c, float s) {
    float arr[3];
    arr[0] = c.r; arr[1] = c.g; arr[2] = c.b;
    int lo = 0; int hi = 0;
    if (arr[1] < arr[lo]) lo = 1;
    if (arr[2] < arr[lo]) lo = 2;
    if (arr[1] > arr[hi]) hi = 1;
    if (arr[2] > arr[hi]) hi = 2;
    if (arr[hi] <= arr[lo]) return float3(0.0, 0.0, 0.0);
    int mid = 3 - lo - hi;
    arr[mid] = (arr[mid] - arr[lo]) * s / (arr[hi] - arr[lo]);
    arr[hi] = s;
    arr[lo] = 0.0;
    return float3(arr[0], arr[1], arr[2]);
}

int cspBurnLevel(int b, int s) {
    if (s <= 0) return (b >= 255) ? 255 : 0;
    int t = ((255 - b) * 255) / s;
    return 255 - min(255, t);
}

int cspDodgeLevel(int b, int s) {
    if (b <= 0) return 0;
    if (s >= 255) return 255;
    return min(255, (b * 255) / (255 - s));
}

int cspVividLevel(int b, int s) {
    return (s < 128) ? cspBurnLevel(b, s * 2) : cspDodgeLevel(b, 2 * s - 255);
}

float blendSeparable(uint mode, float b, float s) {
    switch (mode) {
    case 1u:  return min(b, s);                                                      // Darken
    case 2u:  return b * s;                                                          // Multiply
    case 3u:  return (b >= 1.0) ? 1.0 : ((s <= 0.0) ? 0.0 : (1.0 - min(1.0, (1.0 - b) / s))); // ColorBurn
    case 4u:  return max(b, s);                                                      // Lighten
    case 5u:  return b + s - b * s;                                                  // Screen
    case 6u:  return (b <= 0.0) ? 0.0 : ((s >= 1.0) ? 1.0 : min(1.0, b / (1.0 - s))); // ColorDodge
    case 7u:  return (b <= 0.5) ? (s * (2.0 * b)) : (s + (2.0 * b - 1.0) - s * (2.0 * b - 1.0)); // Overlay
    case 8u: {                                                                       // SoftLight
        if (s <= 0.5) return b - (1.0 - 2.0 * s) * b * (1.0 - b);
        float d = (b <= 0.25) ? (((16.0 * b - 12.0) * b + 4.0) * b) : sqrt(b);
        return b + (2.0 * s - 1.0) * (d - b);
    }
    case 9u:  return (s <= 0.5) ? (b * (2.0 * s)) : (b + (2.0 * s - 1.0) - b * (2.0 * s - 1.0)); // HardLight
    case 10u: return abs(b - s);                                                     // Difference
    case 11u: return b + s - 2.0 * b * s;                                            // Exclusion
    case 16u: return min(1.0, b + s);                                                // Add / Shine
    case 17u: return saturate(b + s - 1.0);                                          // LinearBurn
    case 18u: return saturate(b - s);                                                // Subtract
    case 21u: {                                                                      // VividLight
        if (s <= 0.5) {
            float s2 = 2.0 * s;
            return (b >= 1.0) ? 1.0 : ((s2 <= 0.0) ? 0.0 : (1.0 - min(1.0, (1.0 - b) / s2)));
        } else {
            float s2 = 2.0 * s - 1.0;
            return (b <= 0.0) ? 0.0 : ((s2 >= 1.0) ? 1.0 : min(1.0, b / (1.0 - s2)));
        }
    }
    case 22u: return saturate(b + 2.0 * s - 1.0);                                    // LinearLight
    case 23u: return (s <= 0.5) ? min(b, 2.0 * s) : max(b, 2.0 * s - 1.0);           // PinLight
    case 24u: {                                                                      // HardMix
        int b8 = int(b * 255.0 + 0.5);
        int s8 = int(s * 255.0 + 0.5);
        return (cspVividLevel(b8, s8) < 128) ? 0.0 : 1.0;
    }
    case 25u: return (b <= 0.0) ? 0.0 : ((s <= 0.0) ? 1.0 : min(1.0, b / s));        // Divide
    case 26u: return (b + s >= 1.0) ? 1.0 : ((s >= 1.0) ? 0.0 : min(1.0, b / (1.0 - s))); // GlowDodge
    case 27u: return min(1.0, b + s);                                                // AddGlow
    default:  return s;
    }
}

float3 blendPixel(uint mode, float3 b, float3 s) {
    if (mode == 12u) return blendSetLum(blendSetSat(s, blendSaturation(b)), blendLuminance(b));
    if (mode == 13u) return blendSetLum(blendSetSat(b, blendSaturation(s)), blendLuminance(b));
    if (mode == 14u) return blendSetLum(s, blendLuminance(b));
    if (mode == 15u) return blendSetLum(b, blendLuminance(s));
    if (mode == 19u) return (blendLuminance(b) < blendLuminance(s)) ? b : s;
    if (mode == 20u) return (blendLuminance(b) > blendLuminance(s)) ? b : s;
    return float3(
        blendSeparable(mode, b.r, s.r),
        blendSeparable(mode, b.g, s.g),
        blendSeparable(mode, b.b, s.b)
    );
}

void compositeLayer(inout float3 acc, inout float a, float3 s, float sa, uint mode, bool clip) {
    if (sa <= 0.0) return;
    float inv = 1.0 - sa;
    if (mode == 0u && !clip) {
        acc = s * sa + acc * inv;
        a = sa + a * inv;
        return;
    }
    if (mode == 26u) { // GlowDodge
        if (a <= 0.0) { if (!clip) { acc = s * sa; a = sa; } return; }
        float newA = clip ? a : min(1.0, sa + a);
        float outASo = sa + a * inv;
        float w = a / outASo;
        float3 b = acc / a;
        float3 sp = s * sa;
        float3 res;
        res.r = (b.r + sp.r >= 1.0) ? 1.0 : ((sp.r >= 1.0) ? 0.0 : min(1.0, b.r / (1.0 - sp.r)));
        res.g = (b.g + sp.g >= 1.0) ? 1.0 : ((sp.g >= 1.0) ? 0.0 : min(1.0, b.g / (1.0 - sp.g)));
        res.b = (b.b + sp.b >= 1.0) ? 1.0 : ((sp.b >= 1.0) ? 0.0 : min(1.0, b.b / (1.0 - sp.b)));
        float3 straight = (clip || a >= 1.0) ? res : (s + (res - s) * w);
        acc = straight * newA;
        a = newA;
        return;
    }
    if (mode == 27u) { // AddGlow
        if (a <= 0.0) { if (!clip) { acc = s * sa; a = sa; } return; }
        float3 b = acc / a;
        if (clip || a >= 1.0) { acc = saturate(b + s * sa) * a; return; }
        float outA = sa + a * inv;
        float wb = a / outA;
        float ws = sa / outA;
        float3 sum = min(float3(1.0, 1.0, 1.0), b + s);
        float3 blendS = b + (sum - b) * ws;
        acc = (s + (blendS - s) * wb) * outA;
        a = outA;
        return;
    }
    if (mode == 28u) { // BlackBurn
        if (a <= 0.0) return;
        float delta = sa * sa * 0.25;
        acc = max(float3(0.0, 0.0, 0.0), acc / a - delta) * a;
        return;
    }
    if (mode == 29u) { // WhiteBurn
        if (a <= 0.0) return;
        float delta = sa * sa * 0.25;
        acc = min(float3(1.0, 1.0, 1.0), acc / a + delta) * a;
        return;
    }
    if (mode == 30u) { // CompareDensity
        if (clip) { if (sa >= a) acc = s * a; return; }
        if (sa >= a) { acc = s * sa; a = sa; }
        return;
    }
    if (mode == 31u) { // EraseCompare
        if (a <= 0.0) return;
        float newA = min(a, 1.0 - sa);
        acc *= (newA / a);
        a = newA;
        return;
    }
    if (mode == 32u) { // Background (destination-over)
        if (clip || a >= 1.0) return;
        float under = sa * (1.0 - a);
        acc += s * under;
        a += under;
        return;
    }
    float3 mixed = s;
    if (mode != 0u) {
        float3 backdrop = (a > 0.0) ? (acc / a) : s;
        mixed = blendPixel(mode, backdrop, s);
    }
    if (clip) {
        float w = sa * a;
        float above = 1.0 - a;
        acc = w * (above * s + a * mixed) + inv * acc;
        return;
    }
    float sourceShare = (1.0 - a) * sa;
    float blendShare = a * sa;
    acc = sourceShare * s + blendShare * mixed + inv * acc;
    a = sa + a * inv;
}

float hue2rgb(float p, float q, float t) {
    if (t < 0.0) t += 1.0;
    if (t > 1.0) t -= 1.0;
    if (t < 1.0 / 6.0) return p + (q - p) * 6.0 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3.0) return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
    return p;
}

float3 applyCorrectionRgb(LayerDesc ld, float3 col) {
    if (ld.corrKind == 1u) { // HueSaturation
        float mx = max(col.r, max(col.g, col.b));
        float mn = min(col.r, min(col.g, col.b));
        float l = 0.5 * (mx + mn);
        float d = mx - mn;
        float h = 0.0;
        float s = 0.0;
        if (d > 1e-6) {
            s = (l > 0.5) ? (d / (2.0 - mx - mn)) : (d / (mx + mn));
            if (mx == col.r) h = (col.g - col.b) / d + ((col.g < col.b) ? 6.0 : 0.0);
            else if (mx == col.g) h = (col.b - col.r) / d + 2.0;
            else h = (col.r - col.g) / d + 4.0;
            h /= 6.0;
        }
        h += ld.corrP0 / 360.0;
        h -= floor(h);
        float satDelta = ld.corrP1 / 100.0;
        s = saturate((satDelta >= 0.0) ? (s + (1.0 - s) * satDelta) : (s * (1.0 + satDelta)));
        float lumDelta = ld.corrP2 / 100.0;
        l = saturate((lumDelta >= 0.0) ? (l + (1.0 - l) * lumDelta) : (l * (1.0 + lumDelta)));
        if (s <= 1e-6) return float3(l, l, l);
        float q = (l < 0.5) ? (l * (1.0 + s)) : (l + s - l * s);
        float p = 2.0 * l - q;
        return float3(hue2rgb(p, q, h + 1.0 / 3.0), hue2rgb(p, q, h), hue2rgb(p, q, h - 1.0 / 3.0));
    } else if (ld.corrKind == 2u) { // BrightnessContrast
        float bOff = ld.corrP0 / 200.0;
        float c = ld.corrP1 / 100.0;
        float factor = (1.0 + c) / max(0.05, 1.0 - c * 0.5);
        return saturate((col + bOff - 0.5) * factor + 0.5);
    } else if (ld.corrKind == 3u) { // Levels
        float inBlack = clamp(ld.corrP0, 0.0, 0.99);
        float gamma = clamp(ld.corrP1, 0.1, 5.0);
        float inWhite = clamp(ld.corrP2, inBlack + 0.005, 1.0);
        float outBlack = saturate(ld.corrP3);
        float outWhite = saturate(ld.corrP4);
        float invRange = 1.0 / (inWhite - inBlack);
        float invGamma = 1.0 / gamma;
        float3 v = saturate((col - inBlack) * invRange);
        v = pow(max(v, 0.0), invGamma);
        return saturate(outBlack + v * (outWhite - outBlack));
    } else if (ld.corrKind == 4u) { // Invert
        return 1.0 - col;
    }
    return col;
}

float4 unpackRgba8(uint packed) {
    return float4(
        float((packed >>  0u) & 0xFFu),
        float((packed >>  8u) & 0xFFu),
        float((packed >> 16u) & 0xFFu),
        float((packed >> 24u) & 0xFFu)
    ) * (1.0 / 255.0);
}

float readPackedByte(StructuredBuffer<uint> buf, uint tileSlot, uint pixelIdx) {
    uint word = buf[tileSlot * 1024u + (pixelIdx >> 2u)];
    uint shift = (pixelIdx & 3u) * 8u;
    return float((word >> shift) & 0xFFu) * (1.0 / 255.0);
}

[numthreads(8, 8, 1)]
void CSMain(uint3 gid : SV_GroupID, uint3 dtid : SV_DispatchThreadID) {
    uint jIdx = jobOffset + gid.z;
    if (jIdx >= jobCount) return;

    TileJob job = jobs[jIdx];
    uint lx = dtid.x; // 0..63
    uint ly = dtid.y; // 0..63
    if (lx >= job.validCols || ly >= job.validRows) return;

    uint pixelIdx = ly * 64u + lx;
    int2 dstCoord = int2(job.tx * 64 + int(lx), job.ty * 64 + int(ly));
    if (opCount == 0u) {
        outCanvas[dstCoord] = float4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    float3 stackAcc[16];
    float  stackA[16];
    int stackTop = 0;

    float3 acc = float3(0.0, 0.0, 0.0);
    float a = 0.0;

    for (uint oi = 0u; oi < opCount; ++oi) {
        CompositeOp op = ops[oi];
        if (op.kind == 0u) { // PushGroup
            if (stackTop < 16) {
                stackAcc[stackTop] = acc;
                stackA[stackTop] = a;
                stackTop++;
            }
            acc = float3(0.0, 0.0, 0.0);
            a = 0.0;
        } else if (op.kind == 1u) { // Layer
            uint li = op.layerIndex;
            LayerDesc ld = layers[li];
            bool hasMask = (ld.flags & 2u) != 0u;
            bool isCorr  = (ld.flags & 16u) != 0u;

            if (isCorr) {
                if (a > 1e-6) {
                    float maskAlpha = 1.0;
                    if (hasMask) {
                        uint mSlot = tileMaskSlots[job.slotOffset + li];
                        maskAlpha = (mSlot != kInvalidSlot) ? readPackedByte(maskPool, mSlot, pixelIdx) : ld.maskDefault;
                    }
                    float eff = saturate(ld.opacity * maskAlpha);
                    if (eff > 1e-6) {
                        float3 baseRgb = acc / a;
                        float3 adjRgb = applyCorrectionRgb(ld, baseRgb);
                        acc = saturate(lerp(baseRgb, adjRgb, eff)) * a;
                    }
                }
            } else {
                uint cSlot = tileColorSlots[job.slotOffset + li];
                bool hasPreview = (ld.flags & 32u) != 0u;
                if (cSlot == kInvalidSlot && (!hasPreview || job.previewMaskSlot == kInvalidSlot)) {
                    continue;
                }
                float maskAlpha = 1.0;
                if (hasMask) {
                    uint mSlot = tileMaskSlots[job.slotOffset + li];
                    maskAlpha = (mSlot != kInvalidSlot) ? readPackedByte(maskPool, mSlot, pixelIdx) : ld.maskDefault;
                }
                float4 p = (cSlot != kInvalidSlot)
                    ? unpackRgba8(colorPool[cSlot * 4096u + pixelIdx])
                    : float4(0.0, 0.0, 0.0, 0.0);
                if (hasPreview && job.previewMaskSlot != kInvalidSlot) {
                    float cov = previewMasks[job.previewMaskSlot * 4096u + pixelIdx];
                    if (hasSelection != 0u) {
                        float sel = (job.selMaskSlot != kInvalidSlot)
                            ? readPackedByte(selMasks, job.selMaskSlot, pixelIdx)
                            : 0.0;
                        cov *= sel;
                    }
                    if (cov > 0.0) {
                        bool editMask = (ld.flags & 8u) != 0u;
                        bool alphaLock = (ld.flags & 4u) != 0u;
                        bool erase = (ld.flags & 64u) != 0u;
                        float4 pc = unpackRgba8(ld.previewColorRgba);
                        if (editMask) {
                            if (hasMask) {
                                float targetVal = erase ? 0.0 : ld.previewLuma;
                                float eff = erase ? cov : (cov * pc.a);
                                maskAlpha = maskAlpha * (1.0 - eff) + targetVal * eff;
                            }
                        } else if (alphaLock) {
                            if (!erase && p.a > 1e-6) {
                                float eff = cov * pc.a;
                                p.rgb = saturate(pc.rgb * eff + p.rgb * (1.0 - eff));
                            }
                        } else if (erase) {
                            p.a = p.a * (1.0 - cov);
                            if (p.a <= 1e-6) p = float4(0.0, 0.0, 0.0, 0.0);
                        } else {
                            float sa_p = cov * pc.a;
                            float out_a = sa_p + p.a * (1.0 - sa_p);
                            if (out_a > 1e-6) {
                                p.rgb = (pc.rgb * sa_p + p.rgb * (p.a * (1.0 - sa_p))) / out_a;
                                p.a = out_a;
                            }
                        }
                    }
                }

                float sa = p.a * ld.opacity * maskAlpha;
                compositeLayer(acc, a, p.rgb, sa, op.blendMode, op.clip != 0u);
            }
        } else if (op.kind == 2u) { // PopGroup
            float3 gAcc = acc;
            float ga = a;
            if (stackTop > 0) {
                stackTop--;
                acc = stackAcc[stackTop];
                a = stackA[stackTop];
            } else {
                acc = float3(0.0, 0.0, 0.0);
                a = 0.0;
            }
            if (ga > 0.0) {
                float3 gs = gAcc / ga;
                compositeLayer(acc, a, gs, ga * op.opacity, op.blendMode, op.clip != 0u);
            }
        }
    }

    outCanvas[dstCoord] = float4(saturate(acc), saturate(a));
}
)HLSL";

// Single-pass GPU Canvas Viewport shader:
// Draws arbitrary rotation/flip + drop shadow + screen-space 10px checkerboard +
// premultiplied document texture (bilinear or nearest) + GPU-animated marching ants + page border.
constexpr const char* kViewportDrawHlsl = R"HLSL(
cbuffer ViewportCB : register(b0) {
    float4 bounds_px;   // x, y, w, h in physical pixels
    float4 viewport_px; // rt_w, rt_h, dpi_scale, zoom
    float4 doc_params;  // doc_w, doc_h, pan_x_dip, pan_y_dip
    float4 rot_flip;    // cos_rad, sin_rad, flip_x (+1/-1), flip_y (+1/-1)
    uint4  flags;       // ants_phase, has_selection, nearest_filter, draw_shadow
};

Texture2D<float4> docTex     : register(t0);
Texture2D<float>  selEdgeTex : register(t1);
SamplerState      linSamp    : register(s0);
SamplerState      ptSamp     : register(s1);

struct VSOut {
    float4 pos : SV_Position;
    float2 local_dip : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
    float2 corner = float2((vid & 1u) ? 1.0 : 0.0, (vid & 2u) ? 1.0 : 0.0);
    float2 p_px = bounds_px.xy + corner * bounds_px.zw;
    float2 ndc = float2(
        (p_px.x / max(1.0, viewport_px.x)) * 2.0 - 1.0,
        1.0 - (p_px.y / max(1.0, viewport_px.y)) * 2.0
    );
    VSOut o;
    o.pos = float4(ndc, 0.0, 1.0);
    o.local_dip = (corner * bounds_px.zw) / max(0.01, viewport_px.z);
    return o;
}

float2 localDipToDoc(float2 loc) {
    float z = max(1e-4, viewport_px.w);
    float cx = doc_params.x * 0.5;
    float cy = doc_params.y * 0.5;
    float rx = (loc.x - doc_params.z) / z - cx;
    float ry = (loc.y - doc_params.w) / z - cy;
    float c = rot_flip.x;
    float s = rot_flip.y;
    float fx = rx * c + ry * s;
    float fy = -rx * s + ry * c;
    return float2(cx + rot_flip.z * fx, cy + rot_flip.w * fy);
}

float4 PSMain(VSOut inp) : SV_Target {
    float2 dp = localDipToDoc(inp.local_dip);
    float dw = doc_params.x;
    float dh = doc_params.y;
    float z  = max(1e-4, viewport_px.w);

    // Signed distance in screen DIPs to the document rectangle (negative inside, positive outside).
    float2 q = abs(dp - float2(dw * 0.5, dh * 0.5)) - float2(dw * 0.5, dh * 0.5);
    float dist_doc = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0);
    float dist_dip = dist_doc * z;

    // Outside document: soft drop shadow only.
    if (dist_dip > 0.5) {
        if (flags.w == 0u) discard;
        // Offset shadow slightly downward in screen DIPs.
        float2 dp_sh = localDipToDoc(inp.local_dip - float2(0.0, 6.0));
        float2 qs = abs(dp_sh - float2(dw * 0.5, dh * 0.5)) - float2(dw * 0.5, dh * 0.5);
        float sh_dip = (length(max(qs, 0.0)) + min(max(qs.x, qs.y), 0.0)) * z;
        float sh_alpha = saturate(1.0 - sh_dip / 24.0);
        sh_alpha = sh_alpha * sh_alpha * 0.42;
        if (sh_alpha <= 0.002) discard;
        return float4(0.0, 0.0, 0.0, sh_alpha);
    }

    float edge_cov = saturate(0.5 - dist_dip);

    // Screen-space 10px checkerboard under transparent canvas pixels.
    int cx_i = int(floor(inp.local_dip.x / 10.0));
    int cy_i = int(floor(inp.local_dip.y / 10.0));
    float chk = (((cx_i + cy_i) & 1) != 0) ? (173.0 / 255.0) : (207.0 / 255.0);
    float3 bg = float3(chk, chk, chk);

    float2 uv = dp / float2(max(1.0, dw), max(1.0, dh));
    float4 texel = (flags.z != 0u) ? docTex.Sample(ptSamp, uv) : docTex.Sample(linSamp, uv);
    float3 col = saturate(texel.rgb + bg * (1.0 - saturate(texel.a)));

    // 1px dark page hairline along the document edge.
    float border_w = saturate(1.0 - abs(dist_dip + 0.5));
    col = lerp(col, float3(0.0, 0.0, 0.0), border_w * 0.30);

    // Zero-upload animated marching ants selection overlay.
    if (flags.y != 0u) {
        int ix = clamp(int(floor(dp.x)), 0, int(dw) - 1);
        int iy = clamp(int(floor(dp.y)), 0, int(dh) - 1);
        float is_edge = (z < 0.75) ? selEdgeTex.Sample(linSamp, uv) : selEdgeTex.Load(int3(ix, iy, 0));
        if (is_edge > 0.08) {
            int dash = ((ix + iy + int(flags.x)) >> 2) & 1;
            col = (dash == 0) ? float3(248.0 / 255.0, 252.0 / 255.0, 250.0 / 255.0)
                              : float3(18.0 / 255.0, 22.0 / 255.0, 20.0 / 255.0);
        }
    }

    return float4(col * edge_cov, edge_cov);
}
)HLSL";
#endif

struct DynamicStructuredBuf {
    ComPtr<ID3D11Buffer> buf;
    ComPtr<ID3D11ShaderResourceView> srv;
    uint32_t capacity = 0;

    void reset() {
        srv.Reset();
        buf.Reset();
        capacity = 0;
    }

    bool ensure_and_upload(ID3D11Device* dev, ID3D11DeviceContext* ctx,
                           const void* data, uint32_t count, uint32_t stride) {
        const uint32_t need = std::max(1u, count);
        if (!buf || capacity < need) {
            reset();
            uint32_t cap = std::max(16u, need);
            // Round up to next power of 2 to prevent churn
            uint32_t p2 = 16u;
            while (p2 < cap && p2 < (1u << 28)) p2 <<= 1u;
            cap = std::max(cap, p2);

            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = cap * stride;
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            bd.StructureByteStride = stride;
            if (FAILED(dev->CreateBuffer(&bd, nullptr, &buf))) return false;

            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_UNKNOWN;
            sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            sd.Buffer.FirstElement = 0;
            sd.Buffer.NumElements = cap;
            if (FAILED(dev->CreateShaderResourceView(buf.Get(), &sd, &srv))) {
                reset();
                return false;
            }
            capacity = cap;
        }
        if (count > 0 && data) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(ctx->Map(buf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
            std::memcpy(mapped.pData, data, static_cast<size_t>(count) * stride);
            ctx->Unmap(buf.Get(), 0);
        }
        return true;
    }
};

struct DefaultTilePool {
    ComPtr<ID3D11Buffer> buf;
    ComPtr<ID3D11ShaderResourceView> srv;
    uint32_t tileCapacity = 0;
    uint32_t tileUints = 0;

    void reset() {
        srv.Reset();
        buf.Reset();
        tileCapacity = 0;
    }

    bool ensure_capacity(ID3D11Device* dev, ID3D11DeviceContext* ctx,
                         uint32_t requiredTiles, uint32_t uintsPerTile) {
        tileUints = uintsPerTile;
        const uint32_t need = std::max(1u, requiredTiles);
        if (buf && tileCapacity >= need) return true;

        uint32_t newCap = std::max<uint32_t>(64u, tileCapacity ? tileCapacity * 2u : 256u);
        while (newCap < need) newCap *= 2u;

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = newCap * uintsPerTile * 4u;
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = 4u;

        ComPtr<ID3D11Buffer> newBuf;
        if (FAILED(dev->CreateBuffer(&bd, nullptr, &newBuf))) return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = 0;
        sd.Buffer.NumElements = newCap * uintsPerTile;

        ComPtr<ID3D11ShaderResourceView> newSrv;
        if (FAILED(dev->CreateShaderResourceView(newBuf.Get(), &sd, &newSrv))) return false;

        // Preserve existing VRAM tiles on GPU without any CPU re-upload!
        if (buf && tileCapacity > 0) {
            D3D11_BOX srcBox{0u, 0u, 0u, tileCapacity * uintsPerTile * 4u, 1u, 1u};
            ctx->CopySubresourceRegion(newBuf.Get(), 0, 0, 0, 0, buf.Get(), 0, &srcBox);
        }

        buf = std::move(newBuf);
        srv = std::move(newSrv);
        tileCapacity = newCap;
        return true;
    }

    void upload_tile(ID3D11DeviceContext* ctx, uint32_t slot, const void* bytes) {
        if (!buf || slot >= tileCapacity || !bytes) return;
        const UINT byteStride = tileUints * 4u;
        D3D11_BOX box{};
        box.left = slot * byteStride;
        box.right = box.left + byteStride;
        box.top = 0u;
        box.bottom = 1u;
        box.front = 0u;
        box.back = 1u;
        ctx->UpdateSubresource(buf.Get(), 0, &box, bytes, byteStride, 0);
    }

    void upload_contiguous(ID3D11DeviceContext* ctx, uint32_t firstSlot, uint32_t count, const void* bytes) {
        if (!buf || count == 0 || firstSlot + count > tileCapacity || !bytes) return;
        const UINT byteStride = tileUints * 4u;
        D3D11_BOX box{};
        box.left = firstSlot * byteStride;
        box.right = box.left + count * byteStride;
        box.top = 0u;
        box.bottom = 1u;
        box.front = 0u;
        box.back = 1u;
        ctx->UpdateSubresource(buf.Get(), 0, &box, bytes, count * byteStride, 0);
    }
};

} // namespace

struct D3D11CanvasGpu::Impl {
    uint32_t deviceEpoch = 0;
    bool computeInitAttempted = false;
    bool computeReady = false;
    bool viewportInitAttempted = false;
    bool viewportReady = false;

    // Compute compositor pipeline
    ComPtr<ID3D11ComputeShader> compCS;
    ComPtr<ID3D11Buffer> compCB;
    DynamicStructuredBuf layersBuf;
    DynamicStructuredBuf opsBuf;
    DynamicStructuredBuf jobsBuf;
    DynamicStructuredBuf tileColorSlotsBuf;
    DynamicStructuredBuf tileMaskSlotsBuf;
    DynamicStructuredBuf previewMasksBuf;
    DynamicStructuredBuf selMasksBuf;

    // Persistent VRAM tile pools + O(1) dense per-layer slot tables (zero hash lookups on hot path!)
    struct LayerSlotTable {
        std::vector<uint32_t> colorSlots; // tilesX * tilesY
        std::vector<uint32_t> maskSlots;  // tilesX * tilesY
        bool colorPopulated = false;
        bool maskPopulated = false;
        uint64_t seenPixelRev = 0;
        uint64_t seenMaskRev = 0;
    };
    DefaultTilePool colorPool;
    DefaultTilePool maskPool;
    int gridTilesX = 0;
    int gridTilesY = 0;
    std::unordered_map<uint64_t, LayerSlotTable> layerTables;
    std::vector<uint32_t> freeColorSlots;
    std::vector<uint32_t> freeMaskSlots;
    uint32_t nextColorSlot = 0;
    uint32_t nextMaskSlot = 0;

    // Cached UAV for output texture
    uint64_t uavTexId = 0;
    ComPtr<ID3D11UnorderedAccessView> outUav;

    // Viewport renderer pipeline
    ComPtr<ID3D11VertexShader> vpVS;
    ComPtr<ID3D11PixelShader> vpPS;
    ComPtr<ID3D11Buffer> vpCB;
    ComPtr<ID3D11SamplerState> linSamp;
    ComPtr<ID3D11SamplerState> ptSamp;

    // Static R8 selection edge mask texture (uploaded once per selectionRevision)
    ComPtr<ID3D11Texture2D> selEdgeTex;
    ComPtr<ID3D11ShaderResourceView> selEdgeSrv;
    int selEdgeW = 0;
    int selEdgeH = 0;
    uint64_t selEdgeRev = UINT64_MAX;
    uint32_t selEdgeEpoch = 0;
    bool hasSelEdge = false;

    // Scratch CPU buffers reused across frames
    std::vector<prisma::TileCoord> dirtyTiles;
    std::vector<prisma::Document::CompositeOp> compOps;
    std::vector<GpuLayerDesc> hostLayers;
    std::vector<GpuTileJob> hostJobs;
    std::vector<uint32_t> hostColorSlots;
    std::vector<uint32_t> hostMaskSlots;
    std::vector<float> hostPreviewMasks;
    std::vector<uint32_t> hostSelMasks;
    std::vector<uint8_t> batchUploadScratch;

    uint64_t lastUploadedColorTiles = 0;
    uint64_t lastDispatchedTiles = 0;

    void reset_all() {
        deviceEpoch = 0;
        computeInitAttempted = false;
        computeReady = false;
        viewportInitAttempted = false;
        viewportReady = false;
        compCS.Reset();
        compCB.Reset();
        layersBuf.reset();
        opsBuf.reset();
        jobsBuf.reset();
        tileColorSlotsBuf.reset();
        tileMaskSlotsBuf.reset();
        previewMasksBuf.reset();
        selMasksBuf.reset();
        colorPool.reset();
        maskPool.reset();
        gridTilesX = 0;
        gridTilesY = 0;
        layerTables.clear();
        freeColorSlots.clear();
        freeMaskSlots.clear();
        nextColorSlot = 0;
        nextMaskSlot = 0;
        uavTexId = 0;
        outUav.Reset();
        vpVS.Reset();
        vpPS.Reset();
        vpCB.Reset();
        linSamp.Reset();
        ptSamp.Reset();
        selEdgeSrv.Reset();
        selEdgeTex.Reset();
        selEdgeW = 0;
        selEdgeH = 0;
        selEdgeRev = UINT64_MAX;
        selEdgeEpoch = 0;
        hasSelEdge = false;
    }

    bool ensure_device_epoch(const prismaui::GpuContext& gpu) {
        if (gpu.backend_kind() != prismaui::GpuBackendKind::D3D11) return false;
        if (!gpu.native_device() || !gpu.native_context()) return false;
        if (deviceEpoch != gpu.device_epoch()) {
            reset_all();
            deviceEpoch = gpu.device_epoch();
        }
        return true;
    }

    bool ensure_compute_ready(prismaui::GpuContext& gpu) {
        if (!ensure_device_epoch(gpu)) return false;
        if (computeInitAttempted) return computeReady;
        computeInitAttempted = true;

        auto* dev = static_cast<ID3D11Device*>(gpu.native_device());
        if (dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return false;

        if (FAILED(dev->CreateComputeShader(d3d11_dxbc::kCompositeCS, d3d11_dxbc::kCompositeCSSize,
                                            nullptr, &compCS))) {
            return false;
        }

        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = sizeof(CompositeDispatchCB);
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateBuffer(&cbd, nullptr, &compCB))) return false;

        computeReady = true;
        return true;
    }

    bool ensure_viewport_ready(prismaui::GpuContext& gpu) {
        if (!ensure_device_epoch(gpu)) return false;
        if (viewportInitAttempted) return viewportReady;
        viewportInitAttempted = true;

        auto* dev = static_cast<ID3D11Device*>(gpu.native_device());

        if (FAILED(dev->CreateVertexShader(d3d11_dxbc::kViewportVS, d3d11_dxbc::kViewportVSSize,
                                           nullptr, &vpVS))) {
            return false;
        }
        if (FAILED(dev->CreatePixelShader(d3d11_dxbc::kViewportPS, d3d11_dxbc::kViewportPSSize,
                                          nullptr, &vpPS))) {
            return false;
        }

        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = sizeof(ViewportDrawCB);
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateBuffer(&cbd, nullptr, &vpCB))) return false;

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        if (FAILED(dev->CreateSamplerState(&sd, &linSamp))) return false;
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        if (FAILED(dev->CreateSamplerState(&sd, &ptSamp))) return false;

        viewportReady = true;
        return true;
    }

    uint32_t alloc_color_slot() {
        if (!freeColorSlots.empty()) {
            const uint32_t s = freeColorSlots.back();
            freeColorSlots.pop_back();
            return s;
        }
        return nextColorSlot++;
    }

    uint32_t alloc_mask_slot() {
        if (!freeMaskSlots.empty()) {
            const uint32_t s = freeMaskSlots.back();
            freeMaskSlots.pop_back();
            return s;
        }
        return nextMaskSlot++;
    }

    void clear_tile_caches() {
        layerTables.clear();
        freeColorSlots.clear();
        freeMaskSlots.clear();
        nextColorSlot = 0;
        nextMaskSlot = 0;
    }

    void release_layer_color_slots(LayerSlotTable& tbl) {
        for (uint32_t s : tbl.colorSlots) {
            if (s != kInvalidSlot) freeColorSlots.push_back(s);
        }
        tbl.colorSlots.clear();
        tbl.colorPopulated = false;
    }

    void release_layer_mask_slots(LayerSlotTable& tbl) {
        for (uint32_t s : tbl.maskSlots) {
            if (s != kInvalidSlot) freeMaskSlots.push_back(s);
        }
        tbl.maskSlots.clear();
        tbl.maskPopulated = false;
    }

    void prune_deleted_layers(const prisma::Document& doc) {
        if (layerTables.empty()) return;
        std::unordered_set<uint64_t> liveIds;
        liveIds.reserve(doc.layers().size() * 2u + 1u);
        for (const auto& l : doc.layers()) {
            if (l.id != 0) liveIds.insert(l.id);
        }
        for (auto it = layerTables.begin(); it != layerTables.end();) {
            if (liveIds.find(it->first) == liveIds.end()) {
                release_layer_color_slots(it->second);
                release_layer_mask_slots(it->second);
                it = layerTables.erase(it);
            } else {
                ++it;
            }
        }
    }
};

D3D11CanvasGpu::D3D11CanvasGpu() : impl_(std::make_unique<Impl>()) {}
D3D11CanvasGpu::~D3D11CanvasGpu() = default;
D3D11CanvasGpu::D3D11CanvasGpu(D3D11CanvasGpu&&) noexcept = default;
D3D11CanvasGpu& D3D11CanvasGpu::operator=(D3D11CanvasGpu&&) noexcept = default;

bool D3D11CanvasGpu::can_composite(const prismaui::GpuContext& gpu, const prisma::Document& doc) {
    if (gpu.backend_kind() != prismaui::GpuBackendKind::D3D11) return false;
    if (!gpu.native_device() || !gpu.native_context()) return false;
    auto* dev = static_cast<ID3D11Device*>(gpu.native_device());
    if (dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return false;
    if (!doc.valid()) return false;
    const auto fmt = doc.pixelFormat();
    if (fmt.mode != prisma::ColorMode::RGB || fmt.depth != prisma::ChannelDepth::Int8) return false;
    if (doc.previews().size() > 1) return false;
    if (doc.previews().size() == 1 && doc.previews()[0].hasInks) return false;
    return true;
}

bool D3D11CanvasGpu::ensure_output_texture(prismaui::GpuContext& gpu, int width, int height,
                                           prismaui::TextureHandle& doc_tex, bool& out_recreated) {
    out_recreated = false;
    if (width <= 0 || height <= 0) return false;
    if (!impl_->ensure_compute_ready(gpu)) return false;

    const bool need_new = !doc_tex.valid() ||
                          doc_tex.width != width ||
                          doc_tex.height != height ||
                          doc_tex.device_epoch != gpu.device_epoch() ||
                          impl_->uavTexId != doc_tex.id ||
                          !impl_->outUav;
    if (!need_new) return true;

    impl_->outUav.Reset();
    impl_->uavTexId = 0;
    if (doc_tex.valid()) gpu.destroy_texture(doc_tex);

    prismaui::TextureDesc desc{};
    desc.width = width;
    desc.height = height;
    desc.format = prismaui::TextureFormat::Rgba8Unorm;
    desc.usage = static_cast<uint8_t>(prismaui::TextureUsage::Sampled) |
                 static_cast<uint8_t>(prismaui::TextureUsage::Storage);
    doc_tex = gpu.create_texture(desc);
    if (!doc_tex.valid()) return false;

    auto* tex2d = static_cast<ID3D11Texture2D*>(gpu.native_texture_resource(doc_tex));
    if (!tex2d) return false;
    auto* dev = static_cast<ID3D11Device*>(gpu.native_device());
    D3D11_UNORDERED_ACCESS_VIEW_DESC udesc{};
    udesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    udesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    udesc.Texture2D.MipSlice = 0;
    if (FAILED(dev->CreateUnorderedAccessView(tex2d, &udesc, &impl_->outUav))) {
        gpu.destroy_texture(doc_tex);
        return false;
    }
    impl_->uavTexId = doc_tex.id;
    out_recreated = true;
    return true;
}

bool D3D11CanvasGpu::sync_composite(prismaui::GpuContext& gpu, prisma::Document& doc,
                                    prismaui::TextureHandle& doc_tex, bool full_populate) {
    impl_->lastUploadedColorTiles = 0;
    impl_->lastDispatchedTiles = 0;
    if (!can_composite(gpu, doc)) return false;

    bool recreated = false;
    if (!ensure_output_texture(gpu, doc.width(), doc.height(), doc_tex, recreated)) {
        return false;
    }
    if (recreated) full_populate = true;

    auto* dev = static_cast<ID3D11Device*>(gpu.native_device());
    auto* ctx = static_cast<ID3D11DeviceContext*>(gpu.native_context());

    const int tilesX = (doc.width() + prisma::kTileSize - 1) / prisma::kTileSize;
    const int tilesY = (doc.height() + prisma::kTileSize - 1) / prisma::kTileSize;
    const size_t totalGridTiles = static_cast<size_t>(tilesX) * static_cast<size_t>(tilesY);

    // 0) Pull any VulkanCompute GPU-resident committed stroke tiles to host before reading layer pixels.
    doc.syncAllGpuLayersToHost();

    // 1) Process per-layer pixel/mask invalidations (EMPTY on visibility/opacity/blend/clip/reorder!).
    prisma::Document::ExternalTileInvalidation inv;
    doc.consumeExternalTileInvalidations(inv);
    if (inv.fullInvalidation || impl_->gridTilesX != tilesX || impl_->gridTilesY != tilesY) {
        impl_->clear_tile_caches();
        impl_->gridTilesX = tilesX;
        impl_->gridTilesY = tilesY;
    } else {
        impl_->prune_deleted_layers(doc);
    }

    struct PendingUpload {
        uint32_t slot = 0;
        const uint8_t* ptr = nullptr;
    };
    std::vector<PendingUpload> pendingColorUploads;
    std::vector<PendingUpload> pendingMaskUploads;

    const auto& layers = doc.layers();
    const size_t layerCount = layers.size();
    std::vector<const uint32_t*> activeColorTables(layerCount, nullptr);
    std::vector<const uint32_t*> activeMaskTables(layerCount, nullptr);

    for (size_t li = 0; li < layerCount; ++li) {
        const prisma::Layer& l = layers[li];
        if (l.id == 0 || l.isFolder()) continue;
        auto& tbl = impl_->layerTables[l.id];

        // Color tiles for raster layers
        if (l.kind != prisma::LayerKind::Correction) {
            const auto* grid = std::get_if<prisma::TileGrid<4, uint8_t>>(&l.pixels.data());
            const auto dit = inv.dirtyColorTiles.find(l.id);
            const bool hasGranularDirty = (dit != inv.dirtyColorTiles.end());

            if (tbl.colorPopulated && tbl.seenPixelRev != l.pixelRevision && !hasGranularDirty) {
                impl_->release_layer_color_slots(tbl);
            }

            if (!tbl.colorPopulated) {
                // Only populate VRAM slots once a layer becomes visible (hidden layers use 0 VRAM!).
                if (l.visible && l.opacity > 0.0f && grid) {
                    tbl.colorSlots.assign(totalGridTiles, kInvalidSlot);
                    for (const auto& entry : grid->tiles()) {
                        const int tx = prisma::keyTileX(entry.first);
                        const int ty = prisma::keyTileY(entry.first);
                        if (tx < 0 || ty < 0 || tx >= tilesX || ty >= tilesY) continue;
                        const uint32_t slot = impl_->alloc_color_slot();
                        tbl.colorSlots[static_cast<size_t>(ty) * static_cast<size_t>(tilesX) + static_cast<size_t>(tx)] = slot;
                        pendingColorUploads.push_back({slot, entry.second.data()});
                    }
                    tbl.colorPopulated = true;
                    tbl.seenPixelRev = l.pixelRevision;
                }
            } else if (hasGranularDirty && grid) {
                for (uint64_t key : dit->second) {
                    const int tx = prisma::keyTileX(key);
                    const int ty = prisma::keyTileY(key);
                    if (tx < 0 || ty < 0 || tx >= tilesX || ty >= tilesY) continue;
                    const size_t flat = static_cast<size_t>(ty) * static_cast<size_t>(tilesX) + static_cast<size_t>(tx);
                    uint32_t& slotRef = tbl.colorSlots[flat];
                    const auto* tile = grid->tile(tx, ty);
                    if (!tile) {
                        if (slotRef != kInvalidSlot) {
                            impl_->freeColorSlots.push_back(slotRef);
                            slotRef = kInvalidSlot;
                        }
                    } else {
                        if (slotRef == kInvalidSlot) slotRef = impl_->alloc_color_slot();
                        pendingColorUploads.push_back({slotRef, tile->data()});
                    }
                }
                tbl.seenPixelRev = l.pixelRevision;
            }

            if (l.visible && l.opacity > 0.0f && tbl.colorPopulated) {
                activeColorTables[li] = tbl.colorSlots.data();
            }
        }

        // Mask tiles
        if (l.hasMask && l.maskEnabled) {
            const auto* mgrid = std::get_if<prisma::TileGrid<1, uint8_t>>(&l.mask.data());
            const auto mit = inv.dirtyMaskTiles.find(l.id);
            const bool hasGranularMaskDirty = (mit != inv.dirtyMaskTiles.end());

            if (tbl.maskPopulated && tbl.seenMaskRev != l.maskRevision && !hasGranularMaskDirty) {
                impl_->release_layer_mask_slots(tbl);
            }

            if (!tbl.maskPopulated) {
                if (l.visible && l.opacity > 0.0f && mgrid) {
                    tbl.maskSlots.assign(totalGridTiles, kInvalidSlot);
                    for (const auto& entry : mgrid->tiles()) {
                        const int tx = prisma::keyTileX(entry.first);
                        const int ty = prisma::keyTileY(entry.first);
                        if (tx < 0 || ty < 0 || tx >= tilesX || ty >= tilesY) continue;
                        const uint32_t slot = impl_->alloc_mask_slot();
                        tbl.maskSlots[static_cast<size_t>(ty) * static_cast<size_t>(tilesX) + static_cast<size_t>(tx)] = slot;
                        pendingMaskUploads.push_back({slot, entry.second.data()});
                    }
                    tbl.maskPopulated = true;
                    tbl.seenMaskRev = l.maskRevision;
                }
            } else if (hasGranularMaskDirty && mgrid) {
                for (uint64_t key : mit->second) {
                    const int tx = prisma::keyTileX(key);
                    const int ty = prisma::keyTileY(key);
                    if (tx < 0 || ty < 0 || tx >= tilesX || ty >= tilesY) continue;
                    const size_t flat = static_cast<size_t>(ty) * static_cast<size_t>(tilesX) + static_cast<size_t>(tx);
                    uint32_t& slotRef = tbl.maskSlots[flat];
                    const auto* tile = mgrid->tile(tx, ty);
                    if (!tile) {
                        if (slotRef != kInvalidSlot) {
                            impl_->freeMaskSlots.push_back(slotRef);
                            slotRef = kInvalidSlot;
                        }
                    } else {
                        if (slotRef == kInvalidSlot) slotRef = impl_->alloc_mask_slot();
                        pendingMaskUploads.push_back({slotRef, tile->data()});
                    }
                }
                tbl.seenMaskRev = l.maskRevision;
            }

            if (l.visible && l.opacity > 0.0f && tbl.maskPopulated) {
                activeMaskTables[li] = tbl.maskSlots.data();
            }
        }
    }

    // 2) Drain pending viewport dirty tiles (if none, we're done with 0 GPU work).
    doc.takeViewportDirtyTilesForExternalGpu(full_populate, impl_->dirtyTiles);
    if (impl_->dirtyTiles.empty()) {
        // Still flush any pending tile uploads so cache stays coherent for future toggles.
        if (!pendingColorUploads.empty()) {
            if (impl_->colorPool.ensure_capacity(dev, ctx, std::max(1u, impl_->nextColorSlot), kColorTileUints)) {
                for (const auto& pu : pendingColorUploads) impl_->colorPool.upload_tile(ctx, pu.slot, pu.ptr);
                impl_->lastUploadedColorTiles += pendingColorUploads.size();
            }
        }
        if (!pendingMaskUploads.empty()) {
            if (impl_->maskPool.ensure_capacity(dev, ctx, std::max(1u, impl_->nextMaskSlot), kMaskTileUints)) {
                for (const auto& pu : pendingMaskUploads) impl_->maskPool.upload_tile(ctx, pu.slot, pu.ptr);
            }
        }
        return true;
    }

    const prisma::StrokePreview* preview = doc.previews().empty() ? nullptr : &doc.previews()[0];

    // 3) Build linearized compositing op program & LayerDesc table.
    prisma::Document::buildCompositeProgram(layers, impl_->compOps);

    impl_->hostLayers.resize(std::max<size_t>(1, layerCount));
    for (size_t li = 0; li < layerCount; ++li) {
        const prisma::Layer& l = layers[li];
        GpuLayerDesc d{};
        d.opacity = l.opacity;
        d.blendMode = static_cast<uint32_t>(l.blend);
        uint32_t fl = 0u;
        if (l.visible) fl |= 1u;
        if (l.hasMask && l.maskEnabled) fl |= 2u;
        if (l.alphaLock) fl |= 4u;
        if (l.hasMask && l.editingMask) fl |= 8u;
        if (l.kind == prisma::LayerKind::Correction && l.correction.kind != prisma::CorrectionKind::None) {
            fl |= 16u;
        }
        if (preview && preview->mask && preview->layer == static_cast<int>(li)) {
            fl |= 32u;
            if (preview->erase) fl |= 64u;
            d.previewColorRgba = preview->color;
            const float pr = static_cast<float>(preview->color & 0xFFu) / 255.0f;
            const float pg = static_cast<float>((preview->color >> 8) & 0xFFu) / 255.0f;
            const float pb = static_cast<float>((preview->color >> 16) & 0xFFu) / 255.0f;
            d.previewLuma = 0.299f * pr + 0.587f * pg + 0.114f * pb;
        }
        d.flags = fl;
        d.maskDefault = l.maskDefault;
        d.corrKind = static_cast<uint32_t>(l.correction.kind);
        d.corrP0 = l.correction.p0;
        d.corrP1 = l.correction.p1;
        d.corrP2 = l.correction.p2;
        d.corrP3 = l.correction.p3;
        d.corrP4 = l.correction.p4;
        impl_->hostLayers[li] = d;
    }

    // 4) Build tile jobs via O(1) flat slot array gather (ZERO hash lookups per tile!).
    const size_t jobCount = impl_->dirtyTiles.size();
    impl_->hostJobs.clear();
    impl_->hostJobs.reserve(jobCount);
    impl_->hostColorSlots.resize(jobCount * std::max<size_t>(1, layerCount));
    impl_->hostMaskSlots.resize(jobCount * std::max<size_t>(1, layerCount));
    impl_->hostPreviewMasks.clear();
    impl_->hostSelMasks.clear();

    const auto* selGrid = (preview && doc.hasSelection()) ? doc.activeSelectionMaskGrid() : nullptr;
    size_t slotWriteCursor = 0;

    for (size_t ji = 0; ji < jobCount; ++ji) {
        const prisma::TileCoord c = impl_->dirtyTiles[ji];
        const int x0 = c.x * prisma::kTileSize;
        const int y0 = c.y * prisma::kTileSize;
        if (c.x < 0 || c.y < 0 || c.x >= tilesX || c.y >= tilesY || x0 >= doc.width() || y0 >= doc.height()) continue;

        const size_t flat = static_cast<size_t>(c.y) * static_cast<size_t>(tilesX) + static_cast<size_t>(c.x);
        GpuTileJob job{};
        job.tx = c.x;
        job.ty = c.y;
        job.slotOffset = static_cast<uint32_t>(slotWriteCursor);
        job.validCols = static_cast<uint32_t>(std::min(prisma::kTileSize, doc.width() - x0));
        job.validRows = static_cast<uint32_t>(std::min(prisma::kTileSize, doc.height() - y0));

        if (preview && preview->mask) {
            if (const auto* pm = preview->mask->tiles().tile(c.x, c.y)) {
                job.previewMaskSlot = static_cast<uint32_t>(impl_->hostPreviewMasks.size() / kPreviewMaskTileFloats);
                const size_t base = impl_->hostPreviewMasks.size();
                impl_->hostPreviewMasks.resize(base + kPreviewMaskTileFloats);
                std::memcpy(impl_->hostPreviewMasks.data() + base, pm->data(), kPreviewMaskTileFloats * sizeof(float));
            }
            if (selGrid) {
                if (const auto* sm = selGrid->tile(c.x, c.y)) {
                    job.selMaskSlot = static_cast<uint32_t>(impl_->hostSelMasks.size() / kMaskTileUints);
                    const size_t base = impl_->hostSelMasks.size();
                    impl_->hostSelMasks.resize(base + kMaskTileUints);
                    std::memcpy(impl_->hostSelMasks.data() + base, sm->data(), kMaskTileUints * 4u);
                }
            }
        }

        uint32_t* dstC = impl_->hostColorSlots.data() + slotWriteCursor;
        uint32_t* dstM = impl_->hostMaskSlots.data() + slotWriteCursor;
        for (size_t li = 0; li < layerCount; ++li) {
            dstC[li] = activeColorTables[li] ? activeColorTables[li][flat] : kInvalidSlot;
            dstM[li] = activeMaskTables[li] ? activeMaskTables[li][flat] : kInvalidSlot;
        }
        slotWriteCursor += std::max<size_t>(1, layerCount);
        impl_->hostJobs.push_back(job);
    }
    impl_->hostColorSlots.resize(slotWriteCursor);
    impl_->hostMaskSlots.resize(slotWriteCursor);

    if (impl_->hostJobs.empty()) return true;

    // Upload newly cached color tiles (coalescing contiguous slot runs into single UpdateSubresource calls!).
    if (!impl_->colorPool.ensure_capacity(dev, ctx, std::max(1u, impl_->nextColorSlot), kColorTileUints)) {
        return false;
    }
    if (!pendingColorUploads.empty()) {
        std::sort(pendingColorUploads.begin(), pendingColorUploads.end(),
                  [](const PendingUpload& a, const PendingUpload& b) { return a.slot < b.slot; });
        const size_t tileBytes = static_cast<size_t>(kColorTileUints) * 4u;
        size_t i = 0;
        while (i < pendingColorUploads.size()) {
            size_t j = i + 1;
            while (j < pendingColorUploads.size() &&
                   pendingColorUploads[j].slot == pendingColorUploads[j - 1].slot + 1u &&
                   (j - i) < 256u) {
                ++j;
            }
            const size_t runLen = j - i;
            if (runLen == 1) {
                impl_->colorPool.upload_tile(ctx, pendingColorUploads[i].slot, pendingColorUploads[i].ptr);
            } else {
                impl_->batchUploadScratch.resize(runLen * tileBytes);
                for (size_t k = 0; k < runLen; ++k) {
                    std::memcpy(impl_->batchUploadScratch.data() + k * tileBytes,
                                pendingColorUploads[i + k].ptr, tileBytes);
                }
                impl_->colorPool.upload_contiguous(ctx, pendingColorUploads[i].slot,
                                                   static_cast<uint32_t>(runLen),
                                                   impl_->batchUploadScratch.data());
            }
            i = j;
        }
        impl_->lastUploadedColorTiles += pendingColorUploads.size();
    }

    if (!impl_->maskPool.ensure_capacity(dev, ctx, std::max(1u, impl_->nextMaskSlot), kMaskTileUints)) {
        return false;
    }
    for (const auto& pu : pendingMaskUploads) {
        impl_->maskPool.upload_tile(ctx, pu.slot, pu.ptr);
    }

    // 5) Upload compact per-dispatch metadata buffers (~few KB).
    if (!impl_->layersBuf.ensure_and_upload(dev, ctx, impl_->hostLayers.data(),
                                            static_cast<uint32_t>(impl_->hostLayers.size()),
                                            sizeof(GpuLayerDesc))) {
        return false;
    }
    prisma::Document::CompositeOp dummyOp{};
    const void* opsPtr = impl_->compOps.empty() ? static_cast<const void*>(&dummyOp) : impl_->compOps.data();
    if (!impl_->opsBuf.ensure_and_upload(dev, ctx, opsPtr,
                                         static_cast<uint32_t>(impl_->compOps.size()),
                                         sizeof(prisma::Document::CompositeOp))) {
        return false;
    }
    if (!impl_->jobsBuf.ensure_and_upload(dev, ctx, impl_->hostJobs.data(),
                                          static_cast<uint32_t>(impl_->hostJobs.size()),
                                          sizeof(GpuTileJob))) {
        return false;
    }
    uint32_t dummySlot = kInvalidSlot;
    if (!impl_->tileColorSlotsBuf.ensure_and_upload(
            dev, ctx, impl_->hostColorSlots.empty() ? &dummySlot : impl_->hostColorSlots.data(),
            static_cast<uint32_t>(impl_->hostColorSlots.size()), sizeof(uint32_t))) {
        return false;
    }
    if (!impl_->tileMaskSlotsBuf.ensure_and_upload(
            dev, ctx, impl_->hostMaskSlots.empty() ? &dummySlot : impl_->hostMaskSlots.data(),
            static_cast<uint32_t>(impl_->hostMaskSlots.size()), sizeof(uint32_t))) {
        return false;
    }
    const float dummyPreview = 0.0f;
    if (!impl_->previewMasksBuf.ensure_and_upload(
            dev, ctx, impl_->hostPreviewMasks.empty() ? &dummyPreview : impl_->hostPreviewMasks.data(),
            static_cast<uint32_t>(impl_->hostPreviewMasks.size()), sizeof(float))) {
        return false;
    }
    if (!impl_->selMasksBuf.ensure_and_upload(
            dev, ctx, impl_->hostSelMasks.empty() ? &dummySlot : impl_->hostSelMasks.data(),
            static_cast<uint32_t>(impl_->hostSelMasks.size()), sizeof(uint32_t))) {
        return false;
    }

    // 6) Bind & Dispatch Compute Shader directly into `outUav` (doc_tex)!
    ID3D11ShaderResourceView* nullPsSrvs[2] = {nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, nullPsSrvs);

    ID3D11ShaderResourceView* csSrvs[9] = {
        impl_->layersBuf.srv.Get(),
        impl_->opsBuf.srv.Get(),
        impl_->jobsBuf.srv.Get(),
        impl_->tileColorSlotsBuf.srv.Get(),
        impl_->tileMaskSlotsBuf.srv.Get(),
        impl_->colorPool.srv.Get(),
        impl_->maskPool.srv.Get(),
        impl_->previewMasksBuf.srv.Get(),
        impl_->selMasksBuf.srv.Get()
    };
    ID3D11UnorderedAccessView* uavs[1] = {impl_->outUav.Get()};
    ID3D11Buffer* cbs[1] = {impl_->compCB.Get()};

    ctx->CSSetShader(impl_->compCS.Get(), nullptr, 0);
    ctx->CSSetShaderResources(0, 9, csSrvs);
    ctx->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
    ctx->CSSetConstantBuffers(0, 1, cbs);

    const uint32_t totalJobs = static_cast<uint32_t>(impl_->hostJobs.size());
    for (uint32_t offset = 0; offset < totalJobs; offset += kMaxDispatchZ) {
        const uint32_t batch = std::min(kMaxDispatchZ, totalJobs - offset);
        CompositeDispatchCB cb{};
        cb.jobOffset = offset;
        cb.jobCount = totalJobs;
        cb.opCount = static_cast<uint32_t>(impl_->compOps.size());
        cb.hasSelection = (selGrid != nullptr) ? 1u : 0u;

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(impl_->compCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &cb, sizeof(cb));
            ctx->Unmap(impl_->compCB.Get(), 0);
        }
        ctx->Dispatch(8u, 8u, batch);
    }

    // Unbind UAV + SRVs immediately so PrismaUI's swapchain pass can sample `doc_tex` hazard-free.
    ID3D11UnorderedAccessView* nullUav[1] = {nullptr};
    ID3D11ShaderResourceView* nullCsSrvs[9] = {};
    ctx->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
    ctx->CSSetShaderResources(0, 9, nullCsSrvs);
    ctx->CSSetShader(nullptr, nullptr, 0);

    impl_->lastDispatchedTiles = totalJobs;
    return true;
}

void D3D11CanvasGpu::sync_selection_edge_mask(prismaui::GpuContext& gpu, const prisma::Document& doc) {
    if (!impl_->ensure_device_epoch(gpu)) return;
    if (!doc.valid() || !doc.hasActiveSelection()) {
        impl_->hasSelEdge = false;
        impl_->selEdgeRev = UINT64_MAX;
        return;
    }
    const uint64_t rev = doc.selectionRevision();
    if (impl_->selEdgeSrv && impl_->selEdgeRev == rev && impl_->selEdgeEpoch == gpu.device_epoch()) {
        impl_->hasSelEdge = true;
        return;
    }

    const int mw = doc.width();
    const int mh = doc.height();
    const auto* maskGrid = doc.activeSelectionMaskGrid();
    if (!maskGrid || mw <= 0 || mh <= 0) {
        impl_->hasSelEdge = false;
        impl_->selEdgeRev = rev;
        return;
    }

    // Build compact 1-byte-per-pixel static edge map ONCE per selection revision.
    std::vector<uint8_t> edgeR8(static_cast<size_t>(mw) * static_cast<size_t>(mh), 0u);
    auto sample_sel = [&](int x, int y) -> uint8_t {
        if (x < 0 || y < 0 || x >= mw || y >= mh) return 0u;
        return static_cast<uint8_t>(maskGrid->pixel(x, y));
    };

    bool anyEdge = false;
    for (const auto& entry : maskGrid->tiles()) {
        const int tx = prisma::keyTileX(entry.first);
        const int ty = prisma::keyTileY(entry.first);
        const int bx0 = tx * prisma::kTileSize;
        const int by0 = ty * prisma::kTileSize;
        if (bx0 >= mw || by0 >= mh || bx0 + prisma::kTileSize <= 0 || by0 + prisma::kTileSize <= 0) continue;
        const uint8_t* tdata = entry.second.data();
        const int x0 = std::max(0, bx0);
        const int y0 = std::max(0, by0);
        const int x1 = std::min(mw, bx0 + prisma::kTileSize);
        const int y1 = std::min(mh, by0 + prisma::kTileSize);

        for (int y = y0; y < y1; ++y) {
            const int ly = y - by0;
            const uint8_t* row = tdata + static_cast<size_t>(ly) * prisma::kTileSize;
            uint8_t* dstRow = edgeR8.data() + static_cast<size_t>(y) * static_cast<size_t>(mw);
            for (int x = x0; x < x1; ++x) {
                const int lx = x - bx0;
                if (row[lx] < 128u) continue;
                const uint8_t l = (lx > 0) ? row[lx - 1] : sample_sel(x - 1, y);
                const uint8_t r = (lx + 1 < prisma::kTileSize && x + 1 < mw) ? row[lx + 1] : sample_sel(x + 1, y);
                const uint8_t u = (ly > 0) ? tdata[static_cast<size_t>(ly - 1) * prisma::kTileSize + lx] : sample_sel(x, y - 1);
                const uint8_t d = (ly + 1 < prisma::kTileSize && y + 1 < mh) ? tdata[static_cast<size_t>(ly + 1) * prisma::kTileSize + lx] : sample_sel(x, y + 1);
                if (l < 128u || r < 128u || u < 128u || d < 128u) {
                    dstRow[x] = 255u;
                    anyEdge = true;
                }
            }
        }
    }

    auto* dev = static_cast<ID3D11Device*>(gpu.native_device());
    auto* ctx = static_cast<ID3D11DeviceContext*>(gpu.native_context());

    if (!impl_->selEdgeTex || impl_->selEdgeW != mw || impl_->selEdgeH != mh ||
        impl_->selEdgeEpoch != gpu.device_epoch()) {
        impl_->selEdgeSrv.Reset();
        impl_->selEdgeTex.Reset();

        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(mw);
        td.Height = static_cast<UINT>(mh);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA init{};
        init.pSysMem = edgeR8.data();
        init.SysMemPitch = static_cast<UINT>(mw);
        if (FAILED(dev->CreateTexture2D(&td, &init, &impl_->selEdgeTex))) {
            impl_->hasSelEdge = false;
            return;
        }
        if (FAILED(dev->CreateShaderResourceView(impl_->selEdgeTex.Get(), nullptr, &impl_->selEdgeSrv))) {
            impl_->selEdgeTex.Reset();
            impl_->hasSelEdge = false;
            return;
        }
        impl_->selEdgeW = mw;
        impl_->selEdgeH = mh;
    } else {
        ctx->UpdateSubresource(impl_->selEdgeTex.Get(), 0, nullptr, edgeR8.data(), static_cast<UINT>(mw), 0);
    }

    impl_->selEdgeRev = rev;
    impl_->selEdgeEpoch = gpu.device_epoch();
    impl_->hasSelEdge = anyEdge;
}

bool D3D11CanvasGpu::draw_viewport(prismaui::GpuContext& gpu, prismaui::Rect bounds_px,
                                   prismaui::Rect /*clip_px*/, const D3D11ViewportDrawParams& params) {
    if (!params.doc_tex.valid() || params.doc_width <= 0 || params.doc_height <= 0) return false;
    if (!impl_->ensure_viewport_ready(gpu)) return false;

    auto* ctx = static_cast<ID3D11DeviceContext*>(gpu.native_context());
    auto* docSrv = static_cast<ID3D11ShaderResourceView*>(params.doc_tex.native_srv);
    if (!docSrv) return false;

    // Query active viewport dimensions from D3D11 pipeline state so NDC matches swapchain exact pixels.
    UINT numVps = 1;
    D3D11_VIEWPORT activeVp{};
    ctx->RSGetViewports(&numVps, &activeVp);
    const float rtW = (numVps > 0 && activeVp.Width > 0.0f) ? activeVp.Width : std::max(1.0f, bounds_px.right());
    const float rtH = (numVps > 0 && activeVp.Height > 0.0f) ? activeVp.Height : std::max(1.0f, bounds_px.bottom());

    const float rad = params.rotation_deg * (3.1415926535f / 180.0f);
    ViewportDrawCB cb{};
    cb.bounds_px[0] = bounds_px.x;
    cb.bounds_px[1] = bounds_px.y;
    cb.bounds_px[2] = bounds_px.w;
    cb.bounds_px[3] = bounds_px.h;
    cb.viewport_px[0] = rtW;
    cb.viewport_px[1] = rtH;
    cb.viewport_px[2] = std::max(0.5f, params.dpi_scale);
    cb.viewport_px[3] = std::max(1e-4f, params.zoom);
    cb.doc_params[0] = static_cast<float>(params.doc_width);
    cb.doc_params[1] = static_cast<float>(params.doc_height);
    cb.doc_params[2] = params.pan_x;
    cb.doc_params[3] = params.pan_y;
    cb.rot_flip[0] = std::cos(rad);
    cb.rot_flip[1] = std::sin(rad);
    cb.rot_flip[2] = params.flipped_h ? -1.0f : 1.0f;
    cb.rot_flip[3] = params.flipped_v ? -1.0f : 1.0f;
    cb.flags[0] = params.ants_phase;
    cb.flags[1] = (params.has_selection && impl_->hasSelEdge && impl_->selEdgeSrv) ? 1u : 0u;
    cb.flags[2] = (params.zoom > 3.0f) ? 1u : 0u;
    cb.flags[3] = 1u;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(ctx->Map(impl_->vpCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        std::memcpy(mapped.pData, &cb, sizeof(cb));
        ctx->Unmap(impl_->vpCB.Get(), 0);
    }

    ID3D11Buffer* cbs[1] = {impl_->vpCB.Get()};
    ID3D11ShaderResourceView* srvs[2] = {docSrv, impl_->selEdgeSrv.Get()};
    ID3D11SamplerState* samps[2] = {impl_->linSamp.Get(), impl_->ptSamp.Get()};

    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->VSSetShader(impl_->vpVS.Get(), nullptr, 0);
    ctx->PSSetShader(impl_->vpPS.Get(), nullptr, 0);
    ctx->VSSetConstantBuffers(0, 1, cbs);
    ctx->PSSetConstantBuffers(0, 1, cbs);
    ctx->PSSetShaderResources(0, 2, srvs);
    ctx->PSSetSamplers(0, 2, samps);
    ctx->Draw(4u, 0u);

    ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
    ctx->PSSetShaderResources(0, 2, nullSrvs);
    return true;
}

uint64_t D3D11CanvasGpu::last_uploaded_color_tiles() const noexcept {
    return impl_->lastUploadedColorTiles;
}

uint64_t D3D11CanvasGpu::last_dispatched_tiles() const noexcept {
    return impl_->lastDispatchedTiles;
}

void D3D11CanvasGpu::destroy(prismaui::GpuContext* /*gpu*/) {
    impl_->reset_all();
}

} // namespace prisma::desktop

#else

namespace prisma::desktop {

struct D3D11CanvasGpu::Impl {};

D3D11CanvasGpu::D3D11CanvasGpu() : impl_(std::make_unique<Impl>()) {}
D3D11CanvasGpu::~D3D11CanvasGpu() = default;
D3D11CanvasGpu::D3D11CanvasGpu(D3D11CanvasGpu&&) noexcept = default;
D3D11CanvasGpu& D3D11CanvasGpu::operator=(D3D11CanvasGpu&&) noexcept = default;

bool D3D11CanvasGpu::can_composite(const prismaui::GpuContext&, const prisma::Document&) { return false; }
bool D3D11CanvasGpu::ensure_output_texture(prismaui::GpuContext&, int, int, prismaui::TextureHandle&, bool&) { return false; }
bool D3D11CanvasGpu::sync_composite(prismaui::GpuContext&, prisma::Document&, prismaui::TextureHandle&, bool) { return false; }
void D3D11CanvasGpu::sync_selection_edge_mask(prismaui::GpuContext&, const prisma::Document&) {}
bool D3D11CanvasGpu::draw_viewport(prismaui::GpuContext&, prismaui::Rect, prismaui::Rect, const D3D11ViewportDrawParams&) { return false; }
uint64_t D3D11CanvasGpu::last_uploaded_color_tiles() const noexcept { return 0; }
uint64_t D3D11CanvasGpu::last_dispatched_tiles() const noexcept { return 0; }
void D3D11CanvasGpu::destroy(prismaui::GpuContext*) {}

} // namespace prisma::desktop

#endif
