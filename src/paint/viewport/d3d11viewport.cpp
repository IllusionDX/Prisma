#include "paint/viewport/canvasviewport.h"

#if defined(_WIN32)

#include "paint/document.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_5.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace prisma {

namespace {

template <typename T>
class ComRef {
public:
    ComRef() = default;
    ~ComRef() { reset(); }
    ComRef(const ComRef&) = delete;
    ComRef& operator=(const ComRef&) = delete;

    void reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    T** put() {
        reset();
        return &ptr_;
    }
    explicit operator bool() const { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

struct D3D11DynamicApi {
    using PFN_D3D11CreateDevice = HRESULT(WINAPI*)(
        IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL*, UINT, UINT,
        ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    using PFN_CreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    using PFN_D3DCompile = HRESULT(WINAPI*)(
        LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
        LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

    HMODULE d3d11Mod = nullptr;
    HMODULE dxgiMod = nullptr;
    HMODULE compilerMod = nullptr;

    PFN_D3D11CreateDevice createDevice = nullptr;
    PFN_CreateDXGIFactory1 createFactory1 = nullptr;
    PFN_D3DCompile compile = nullptr;

    bool loaded = false;

    static const D3D11DynamicApi& instance() {
        static D3D11DynamicApi api;
        static std::once_flag once;
        std::call_once(once, []() {
            api.d3d11Mod = LoadLibraryW(L"d3d11.dll");
            api.dxgiMod = LoadLibraryW(L"dxgi.dll");
            api.compilerMod = LoadLibraryW(L"d3dcompiler_47.dll");
            if (!api.compilerMod) {
                api.compilerMod = LoadLibraryW(L"d3dcompiler_43.dll");
            }
            if (api.d3d11Mod && api.dxgiMod && api.compilerMod) {
                api.createDevice = reinterpret_cast<PFN_D3D11CreateDevice>(
                    GetProcAddress(api.d3d11Mod, "D3D11CreateDevice"));
                api.createFactory1 = reinterpret_cast<PFN_CreateDXGIFactory1>(
                    GetProcAddress(api.dxgiMod, "CreateDXGIFactory1"));
                api.compile = reinterpret_cast<PFN_D3DCompile>(
                    GetProcAddress(api.compilerMod, "D3DCompile"));
                api.loaded = (api.createDevice != nullptr &&
                              api.createFactory1 != nullptr &&
                              api.compile != nullptr);
            }
        });
        return api;
    }
};

struct alignas(16) D3D11ViewportConstants {
    float viewportW = 1.0f;
    float viewportH = 1.0f;
    float docW = 1.0f;
    float docH = 1.0f;
    float panX = 0.0f;
    float panY = 0.0f;
    float zoom = 1.0f;
    float dpr = 1.0f;
    float cursorX = 0.0f;
    float cursorY = 0.0f;
    float cursorRadius = 12.0f;
    uint32_t cursorKind = 0u;
    uint32_t hasSelection = 0u;
    float animTime = 0.0f;
    uint32_t tActive = 0u;
    int32_t tHoverHandle = -1;
    float tQuad01[4] = {};
    float tQuad23[4] = {};
    float tPivot[2] = {};
    float rotationRad = 0.0f;
    uint32_t flipFlags = 0u;
    float lineGuide[4] = {};
};
static_assert(sizeof(D3D11ViewportConstants) == 128, "Constant buffer must be 16-byte aligned");

// 1:1 HLSL port of viewport_quad.vert + viewport_quad.frag (compiled as vs_4_0 / ps_4_0
// so it works identically on D3D11 Feature Level 11_1, 11_0, 10_1, and 10_0).
constexpr const char* kViewportHlsl = R"HLSL(
Texture2D<float4> uCanvasTex : register(t0);
Texture2D<float> uSelTex : register(t1);
SamplerState uLinearSampler : register(s0);

cbuffer ViewportConstants : register(b0) {
    float2 viewportSize;
    float2 docSize;
    float2 pan;
    float zoom;
    float dpr;
    float2 cursorPos;
    float cursorRadius;
    uint cursorKind;
    uint hasSelection;
    float animTime;
    uint tActive;
    int tHoverHandle;
    float4 tQuad01;
    float4 tQuad23;
    float2 tPivot;
    float rotationRad;
    uint flipFlags;
    float4 lineGuide;
};

struct VSOut {
    float4 pos : SV_Position;
};

VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o;
    float2 p = float2((vid == 1u) ? 3.0 : -1.0,
                      (vid == 2u) ? 3.0 : -1.0);
    o.pos = float4(p, 0.0, 1.0);
    return o;
}

float sdSegment(float2 p, float2 a, float2 b) {
    float2 pa = p - a;
    float2 ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6));
    return length(pa - ba * h);
}

float3 blendOver(float3 dst, float3 src, float a) {
    return lerp(dst, src, saturate(a));
}

float2 screenToView(float2 p) {
    float2 c = viewportSize * 0.5;
    float2 d = p - c;
    float ca = cos(-rotationRad);
    float sa = sin(-rotationRad);
    float2 r = float2(d.x * ca - d.y * sa, d.x * sa + d.y * ca);
    if ((flipFlags & 1u) != 0u) r.x = -r.x;
    if ((flipFlags & 2u) != 0u) r.y = -r.y;
    return r + c;
}

float4 PSMain(VSOut input) : SV_Target {
    float2 frag = input.pos.xy;
    float2 viewFrag = screenToView(frag);
    float2 docPos = (viewFrag - pan) / max(zoom, 1e-5);

    // Base studio canvas backdrop (#121212)
    float3 color = float3(0.0706, 0.0706, 0.0706);

    float2 docMin = pan;
    float2 docMax = pan + docSize * zoom;
    float2 clamped = clamp(viewFrag, docMin, docMax);
    float outsideDist = length(viewFrag - clamped);

    bool insideDoc = docPos.x >= 0.0 && docPos.y >= 0.0 &&
                     docPos.x < docSize.x && docPos.y < docSize.y;

    if (insideDoc) {
        float cell = max(6.0, 10.0 * dpr);
        int2 chk = int2(floor((viewFrag - docMin) / cell));
        bool light = ((chk.x + chk.y) & 1) == 0;
        float3 bg = light ? float3(0.8118, 0.8118, 0.8118) : float3(0.6784, 0.6784, 0.6784);

        float4 tex;
        if (zoom >= 4.0) {
            int2 texel = clamp(int2(floor(docPos)), int2(0, 0), int2(docSize) - int2(1, 1));
            tex = uCanvasTex.Load(int3(texel, 0));
        } else {
            float2 uv = docPos / docSize;
            tex = uCanvasTex.Sample(uLinearSampler, uv);
        }

        // Premultiplied RGBA8: out = tex.rgb + bg * (1 - tex.a)
        color = tex.rgb + bg * (1.0 - tex.a);
    } else if (outsideDist < 10.0 * dpr) {
        float t = 1.0 - outsideDist / (10.0 * dpr);
        color *= (1.0 - 0.55 * t * t);
    }

    // Crisp 1px border framing the document
    float borderDist = abs(max(max(docMin.x - viewFrag.x, viewFrag.x - docMax.x),
                               max(docMin.y - viewFrag.y, viewFrag.y - docMax.y)));
    if (borderDist < 0.75 * dpr &&
        viewFrag.x >= docMin.x - 1.5 * dpr && viewFrag.x <= docMax.x + 1.5 * dpr &&
        viewFrag.y >= docMin.y - 1.5 * dpr && viewFrag.y <= docMax.y + 1.5 * dpr) {
        color = float3(0.18, 0.18, 0.18);
    }

    // Animated GPU marching ants on selection mask boundary
    if (hasSelection != 0u && insideDoc) {
        int2 docI = int2(docSize);
        int2 tc = clamp(int2(floor(docPos)), int2(0, 0), docI - int2(1, 1));
        float s0 = uSelTex.Load(int3(tc, 0));
        if (s0 >= 0.5) {
            int stepPx = max(1, int(ceil(1.0 / max(zoom, 1e-4))));
            bool edge = (tc.x < stepPx) || (tc.y < stepPx) ||
                        (tc.x + stepPx >= docI.x) || (tc.y + stepPx >= docI.y) ||
                        (uSelTex.Load(int3(tc.x - stepPx, tc.y, 0)) < 0.5) ||
                        (uSelTex.Load(int3(tc.x + stepPx, tc.y, 0)) < 0.5) ||
                        (uSelTex.Load(int3(tc.x, tc.y - stepPx, 0)) < 0.5) ||
                        (uSelTex.Load(int3(tc.x, tc.y + stepPx, 0)) < 0.5);
            if (edge) {
                float dash = fmod(floor((frag.x + frag.y) / max(1.0, dpr) + animTime * 12.0), 8.0);
                color = (dash < 4.0) ? float3(0.98, 0.98, 0.98) : float3(0.06, 0.06, 0.06);
            }
        }
    }

    // Free Transform projective gizmo (4 corners + 4 edge midpoints + movable pivot)
    if (tActive != 0u) {
        float s = dpr;
        float2 p0 = tQuad01.xy;
        float2 p1 = tQuad01.zw;
        float2 p2 = tQuad23.xy;
        float2 p3 = tQuad23.zw;

        float dGrid = 1e9;
        [unroll]
        for (int i = 1; i <= 2; ++i) {
            float t = float(i) / 3.0;
            dGrid = min(dGrid, sdSegment(frag, lerp(p0, p1, t), lerp(p3, p2, t)));
            dGrid = min(dGrid, sdSegment(frag, lerp(p0, p3, t), lerp(p1, p2, t)));
        }
        float gridA = (1.0 - smoothstep(0.5 * s, 1.2 * s, dGrid)) * 0.30;
        color = blendOver(color, float3(0.0, 0.0, 0.0), gridA * 0.55);
        color = blendOver(color, float3(1.0, 1.0, 1.0), gridA);

        float dEdge = min(min(sdSegment(frag, p0, p1), sdSegment(frag, p1, p2)),
                          min(sdSegment(frag, p2, p3), sdSegment(frag, p3, p0)));
        float eoA = 1.0 - smoothstep(1.1 * s, 2.1 * s, dEdge);
        float eiA = 1.0 - smoothstep(0.45 * s, 1.15 * s, dEdge);
        color = blendOver(color, float3(0.05, 0.08, 0.14), eoA * 0.85);
        color = blendOver(color, float3(0.96, 0.98, 1.0), eiA * 0.95);

        float2 handles[8];
        handles[0] = p0;
        handles[1] = p1;
        handles[2] = p2;
        handles[3] = p3;
        handles[4] = 0.5 * (p0 + p1);
        handles[5] = 0.5 * (p1 + p2);
        handles[6] = 0.5 * (p2 + p3);
        handles[7] = 0.5 * (p3 + p0);

        float halfBox = 4.0 * s;
        [unroll]
        for (int i = 0; i < 8; ++i) {
            float2 d = abs(frag - handles[i]) - float2(halfBox, halfBox);
            float boxD = max(d.x, d.y);
            bool hov = (tHoverHandle == i);
            float3 fillCol = hov ? float3(0.23, 0.51, 0.96) : float3(0.98, 0.98, 0.98);
            float3 rimCol  = hov ? float3(1.0, 1.0, 1.0) : float3(0.08, 0.10, 0.14);
            float rimA  = 1.0 - smoothstep(0.4 * s, 1.35 * s, boxD);
            float fillA = 1.0 - smoothstep(-1.1 * s, -0.25 * s, boxD);
            color = blendOver(color, rimCol, rimA * 0.95);
            color = blendOver(color, fillCol, fillA);
        }

        float2 pv = frag - tPivot;
        float pvR = 5.5 * s;
        float pvRing = abs(length(pv) - pvR);
        float pvCross = min(sdSegment(pv, float2(-pvR - 3.0 * s, 0.0), float2(pvR + 3.0 * s, 0.0)),
                            sdSegment(pv, float2(0.0, -pvR - 3.0 * s), float2(0.0, pvR + 3.0 * s)));
        float pvD = min(pvRing, pvCross);
        bool pvHov = (tHoverHandle == 8);
        float3 pvCol = pvHov ? float3(0.23, 0.51, 0.96) : float3(0.98, 0.98, 0.98);
        float pvoA = 1.0 - smoothstep(1.1 * s, 2.0 * s, pvD);
        float pviA = 1.0 - smoothstep(0.45 * s, 1.1 * s, pvD);
        color = blendOver(color, float3(0.05, 0.05, 0.05), pvoA * 0.85);
        color = blendOver(color, pvCol, pviA * 0.95);

        // Dedicated Rotation lollipop handle above top-edge midpoint (handle 11)
        float2 topMid = handles[4];
        float2 topVec = p1 - p0;
        float topLen = length(topVec);
        float2 outN = topLen > 1e-3 ? float2(topVec.y, -topVec.x) / topLen : float2(0.0, -1.0);
        float2 qCenter = 0.25 * (p0 + p1 + p2 + p3);
        if (dot(outN, topMid - qCenter) < 0.0) outN = -outN;
        float2 rotPos = topMid + outN * (22.0 * s);
        float dStem = sdSegment(frag, topMid + outN * (4.0 * s), rotPos - outN * (5.0 * s));
        color = blendOver(color, float3(0.05, 0.05, 0.05), (1.0 - smoothstep(1.0 * s, 1.9 * s, dStem)) * 0.80);
        color = blendOver(color, float3(0.96, 0.96, 0.96), (1.0 - smoothstep(0.4 * s, 1.0 * s, dStem)) * 0.92);
        float rotDist = length(frag - rotPos) - (5.0 * s);
        bool rotHov = (tHoverHandle == 11);
        float3 rotFill = rotHov ? float3(0.23, 0.51, 0.96) : float3(0.98, 0.98, 0.98);
        float3 rotRim  = rotHov ? float3(1.0, 1.0, 1.0) : float3(0.08, 0.10, 0.14);
        color = blendOver(color, rotRim,  (1.0 - smoothstep(0.4 * s, 1.35 * s, rotDist)) * 0.95);
        color = blendOver(color, rotFill, (1.0 - smoothstep(-1.1 * s, -0.25 * s, rotDist)));
    }

    // Shift+Click straight-line rubber-band guide
    if (length(lineGuide.zw - lineGuide.xy) > 1.0) {
        float s = dpr;
        float dLine = sdSegment(frag, lineGuide.xy, lineGuide.zw);
        float loA = 1.0 - smoothstep(1.0 * s, 1.9 * s, dLine);
        float liA = 1.0 - smoothstep(0.35 * s, 1.0 * s, dLine);
        color = blendOver(color, float3(0.0, 0.0, 0.0), loA * 0.72);
        color = blendOver(color, float3(0.95, 0.98, 1.0), liA * 0.90);
    }

    // Vector anti-aliased cursor overlay (Brush ring or Zoom magnifying glass)
    if (cursorKind == 1u) {
        float d = abs(length(frag - cursorPos) - max(2.0 * dpr, cursorRadius));
        float outerA = 1.0 - smoothstep(0.9 * dpr, 1.9 * dpr, d);
        float innerA = 1.0 - smoothstep(0.35 * dpr, 1.05 * dpr, d);
        color = blendOver(color, float3(0.0, 0.0, 0.0), outerA * 0.78);
        color = blendOver(color, float3(1.0, 1.0, 1.0), innerA * 0.92);
    } else if (cursorKind == 2u || cursorKind == 3u) {
        float s = dpr;
        float2 c = cursorPos + float2(-2.0 * s, -2.0 * s);
        float r = 7.5 * s;
        float2 p = frag - c;

        float dHandle = sdSegment(p, float2(0.72 * r, 0.72 * r), float2(0.72 * r + 6.5 * s, 0.72 * r + 6.5 * s));
        float distC = length(p);
        float dRing = abs(distC - r);
        if (distC < r) {
            color = blendOver(color, float3(1.0, 1.0, 1.0), 0.16);
        }

        float g = 3.2 * s;
        float dGlyph = sdSegment(p, float2(-g, 0.0), float2(g, 0.0));
        if (cursorKind == 2u) {
            dGlyph = min(dGlyph, sdSegment(p, float2(0.0, -g), float2(0.0, g)));
        }

        float dAll = min(dHandle, dRing);
        float oA = 1.0 - smoothstep(1.3 * s, 2.2 * s, dAll);
        float iA = 1.0 - smoothstep(0.55 * s, 1.2 * s, dAll);
        color = blendOver(color, float3(0.0, 0.0, 0.0), oA * 0.86);
        color = blendOver(color, float3(0.96, 0.96, 0.96), iA * 0.96);

        float goA = 1.0 - smoothstep(1.0 * s, 1.8 * s, dGlyph);
        float giA = 1.0 - smoothstep(0.45 * s, 1.0 * s, dGlyph);
        color = blendOver(color, float3(0.0, 0.0, 0.0), goA * 0.82);
        color = blendOver(color, float3(0.96, 0.96, 0.96), giA * 0.96);
    }

    return float4(color, 1.0);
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

const char* featureLevelLabel(D3D_FEATURE_LEVEL fl) {
    switch (fl) {
    case D3D_FEATURE_LEVEL_11_1: return "FL11.1";
    case D3D_FEATURE_LEVEL_11_0: return "FL11.0";
    case D3D_FEATURE_LEVEL_10_1: return "FL10.1";
    case D3D_FEATURE_LEVEL_10_0: return "FL10.0";
    default: return "FL?";
    }
}

class D3D11Viewport final : public ICanvasViewport {
public:
    ~D3D11Viewport() override {
        shutdown();
    }

    bool initialize(void* nativeWindowHandle, void* /*nativeDisplayHandle*/,
                    int width, int height) override {
        if (!nativeWindowHandle) return false;
        const auto& api = D3D11DynamicApi::instance();
        if (!api.loaded) return false;

        std::lock_guard<std::mutex> lock(mutex_);
        shutdownLocked();

        hwnd_ = reinterpret_cast<HWND>(nativeWindowHandle);
        width_ = std::max(0, width);
        height_ = std::max(0, height);

        const std::array<D3D_FEATURE_LEVEL, 4> levels = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0
        };

        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT hr = api.createDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            flags,
            levels.data(),
            static_cast<UINT>(levels.size()),
            D3D11_SDK_VERSION,
            device_.put(),
            &featureLevel_,
            ctx_.put());

        if (FAILED(hr)) {
            // Retry without 11_1 for older Windows / drivers that reject FL 11_1 in the list.
            hr = api.createDevice(
                nullptr,
                D3D_DRIVER_TYPE_HARDWARE,
                nullptr,
                flags,
                levels.data() + 1,
                static_cast<UINT>(levels.size() - 1),
                D3D11_SDK_VERSION,
                device_.put(),
                &featureLevel_,
                ctx_.put());
        }
        if (FAILED(hr) || !device_ || !ctx_) {
            shutdownLocked();
            return false;
        }

        // Query adapter name and DXGI factory from device.
        ComRef<IDXGIDevice> dxgiDevice;
        ComRef<IDXGIAdapter> adapter;
        ComRef<IDXGIFactory1> factory1;
        if (FAILED(device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDevice.put()))) ||
            FAILED(dxgiDevice->GetAdapter(adapter.put())) ||
            FAILED(adapter->GetParent(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory1.put())))) {
            shutdownLocked();
            return false;
        }

        DXGI_ADAPTER_DESC adapterDesc{};
        if (SUCCEEDED(adapter->GetDesc(&adapterDesc))) {
            adapterName_ = wideToUtf8(adapterDesc.Description);
        }

        factory1->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);

        // Check ALLOW_TEARING for ultra-low-latency non-blocking Flip-Discard presentation.
        allowTearing_ = false;
        ComRef<IDXGIFactory5> factory5;
        if (SUCCEEDED(factory1->QueryInterface(__uuidof(IDXGIFactory5), reinterpret_cast<void**>(factory5.put())))) {
            BOOL tearing = FALSE;
            if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing))) &&
                tearing) {
                allowTearing_ = true;
            }
        }

        const UINT swapW = static_cast<UINT>(std::max(1, width_));
        const UINT swapH = static_cast<UINT>(std::max(1, height_));

        DXGI_SWAP_CHAIN_DESC scDesc{};
        scDesc.BufferCount = 2;
        scDesc.BufferDesc.Width = swapW;
        scDesc.BufferDesc.Height = swapH;
        scDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.OutputWindow = hwnd_;
        scDesc.SampleDesc.Count = 1;
        scDesc.Windowed = TRUE;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scDesc.Flags = allowTearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;

        hr = factory1->CreateSwapChain(device_.get(), &scDesc, swapChain_.put());
        if (FAILED(hr)) {
            // Fallback to legacy discard swap effect on older Windows / drivers.
            allowTearing_ = false;
            scDesc.BufferCount = 1;
            scDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            scDesc.Flags = 0u;
            hr = factory1->CreateSwapChain(device_.get(), &scDesc, swapChain_.put());
        }
        if (FAILED(hr) || !swapChain_) {
            shutdownLocked();
            return false;
        }

        if (!createPipelineLocked(api) || !createRenderTargetLocked()) {
            shutdownLocked();
            return false;
        }

        initialized_ = true;
        return true;
    }

    void resize(int width, int height) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_) return;
        const int newW = std::max(0, width);
        const int newH = std::max(0, height);
        if (newW == width_ && newH == height_) return;
        width_ = newW;
        height_ = newH;
        swapchainDirty_ = true;
    }

    bool present(Document& doc, const ViewportCamera& camera, const ViewportCursor& cursor) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_ || !doc.valid()) return false;
        if (width_ <= 0 || height_ <= 0) return true;

        if (swapchainDirty_) {
            if (!resizeSwapChainLocked()) {
                return false;
            }
        }

        const int docW = doc.width();
        const int docH = doc.height();
        if (!canvasTex_ || !canvasSrv_ || docW != canvasW_ || docH != canvasH_) {
            if (!recreateCanvasTextureLocked(docW, docH)) {
                return false;
            }
        }

        // Upload only dirty 128x128 tiles (or all tiles on first frame / document reset).
        if (canvasNeedsFullPopulate_ || doc.hasPendingDirtyTiles()) {
            struct UploadCtx {
                ID3D11DeviceContext* ctx;
                ID3D11Texture2D* tex;
            } uploadCtx{ctx_.get(), canvasTex_.get()};

            doc.consumeViewportDirtyTilesPremulRgba8(
                canvasNeedsFullPopulate_,
                [](void* user, int x, int y, int w, int h, const uint8_t* rgba8, int rowPitch) {
                    auto* u = static_cast<UploadCtx*>(user);
                    D3D11_BOX box{};
                    box.left = static_cast<UINT>(x);
                    box.top = static_cast<UINT>(y);
                    box.front = 0u;
                    box.right = static_cast<UINT>(x + w);
                    box.bottom = static_cast<UINT>(y + h);
                    box.back = 1u;
                    u->ctx->UpdateSubresource(u->tex, 0u, &box, rgba8, static_cast<UINT>(rowPitch), 0u);
                },
                &uploadCtx);
            canvasNeedsFullPopulate_ = false;
        }

        // Upload active R8 selection mask only when selectionRevision changes.
        const bool hasSel = doc.hasActiveSelection();
        if (hasSel && selRevision_ != doc.selectionRevision() && selTex_) {
            int sw = 0, sh = 0;
            if (doc.copyActiveSelectionMaskR8(selScratch_, sw, sh) && sw == docW && sh == docH) {
                ctx_->UpdateSubresource(selTex_.get(), 0u, nullptr, selScratch_.data(),
                                        static_cast<UINT>(docW), 0u);
                selRevision_ = doc.selectionRevision();
            }
        }

        // Update constant buffer.
        static const auto sAnimStart = std::chrono::steady_clock::now();
        const float animSec = std::chrono::duration<float>(std::chrono::steady_clock::now() - sAnimStart).count();

        D3D11ViewportConstants cb{};
        cb.viewportW = static_cast<float>(width_);
        cb.viewportH = static_cast<float>(height_);
        cb.docW = static_cast<float>(docW);
        cb.docH = static_cast<float>(docH);
        cb.panX = camera.panX;
        cb.panY = camera.panY;
        cb.zoom = camera.zoom;
        cb.dpr = std::max(1.0f, camera.dpr);
        cb.cursorX = cursor.x;
        cb.cursorY = cursor.y;
        cb.cursorRadius = cursor.radiusPx;
        cb.cursorKind = static_cast<uint32_t>(cursor.kind);
        cb.hasSelection = (hasSel && selSrv_) ? 1u : 0u;
        cb.animTime = animSec;
        cb.rotationRad = camera.rotationRad;
        cb.flipFlags = camera.flipFlags;
        cb.lineGuide[0] = cursor.lineGuideX0;
        cb.lineGuide[1] = cursor.lineGuideY0;
        cb.lineGuide[2] = cursor.lineGuideX1;
        cb.lineGuide[3] = cursor.lineGuideY1;

        const auto tfOv = doc.transformOverlay();
        if (tfOv.active) {
            const float cx = cb.viewportW * 0.5f;
            const float cy = cb.viewportH * 0.5f;
            const float ca = std::cos(camera.rotationRad);
            const float sa = std::sin(camera.rotationRad);
            auto mapDocToScreen = [&](float dx, float dy, float& outX, float& outY) {
                float px = dx * cb.zoom + cb.panX - cx;
                float py = dy * cb.zoom + cb.panY - cy;
                if ((camera.flipFlags & 1u) != 0u) px = -px;
                if ((camera.flipFlags & 2u) != 0u) py = -py;
                outX = px * ca - py * sa + cx;
                outY = px * sa + py * ca + cy;
            };
            cb.tActive = 1u;
            cb.tHoverHandle = tfOv.hoverHandle;
            mapDocToScreen(tfOv.quad[0], tfOv.quad[1], cb.tQuad01[0], cb.tQuad01[1]);
            mapDocToScreen(tfOv.quad[2], tfOv.quad[3], cb.tQuad01[2], cb.tQuad01[3]);
            mapDocToScreen(tfOv.quad[4], tfOv.quad[5], cb.tQuad23[0], cb.tQuad23[1]);
            mapDocToScreen(tfOv.quad[6], tfOv.quad[7], cb.tQuad23[2], cb.tQuad23[3]);
            mapDocToScreen(tfOv.pivotX, tfOv.pivotY, cb.tPivot[0], cb.tPivot[1]);
        }

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx_->Map(constBuf_.get(), 0u, D3D11_MAP_WRITE_DISCARD, 0u, &mapped))) {
            std::memcpy(mapped.pData, &cb, sizeof(cb));
            ctx_->Unmap(constBuf_.get(), 0u);
        }

        // Bind render target & viewport.
        ID3D11RenderTargetView* rtvs[1] = {rtv_.get()};
        ctx_->OMSetRenderTargets(1u, rtvs, nullptr);

        D3D11_VIEWPORT vp{};
        vp.TopLeftX = 0.0f;
        vp.TopLeftY = 0.0f;
        vp.Width = static_cast<float>(width_);
        vp.Height = static_cast<float>(height_);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        ctx_->RSSetViewports(1u, &vp);
        ctx_->RSSetState(rasterState_.get());

        // Draw fullscreen triangle.
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vs_.get(), nullptr, 0u);
        ctx_->PSSetShader(ps_.get(), nullptr, 0u);

        ID3D11Buffer* cbs[1] = {constBuf_.get()};
        ctx_->PSSetConstantBuffers(0u, 1u, cbs);
        ID3D11ShaderResourceView* srvs[2] = {canvasSrv_.get(), selSrv_.get()};
        ctx_->PSSetShaderResources(0u, 2u, srvs);
        ID3D11SamplerState* samplers[1] = {linearSampler_.get()};
        ctx_->PSSetSamplers(0u, 1u, samplers);

        ctx_->Draw(3u, 0u);

        // Unbind SRVs so future UpdateSubresource has no hazard warnings.
        ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
        ctx_->PSSetShaderResources(0u, 2u, nullSrvs);

        const UINT presentFlags = allowTearing_ ? DXGI_PRESENT_ALLOW_TEARING : 0u;
        const HRESULT hr = swapChain_->Present(0u, presentFlags);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            return false;
        }
        return SUCCEEDED(hr);
    }

    void invalidateCanvas() override {
        std::lock_guard<std::mutex> lock(mutex_);
        canvasNeedsFullPopulate_ = true;
    }

    ViewportBackendKind backendKind() const override {
        return ViewportBackendKind::D3D11;
    }

    std::string backendName() const override {
        std::string label = std::string("D3D11 ") + featureLevelLabel(featureLevel_);
        if (!adapterName_.empty()) {
            label += " (" + adapterName_ + ")";
        }
        return label;
    }

    void shutdown() override {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdownLocked();
    }

private:
    bool createPipelineLocked(const D3D11DynamicApi& api) {
        ComRef<ID3DBlob> vsBlob;
        ComRef<ID3DBlob> psBlob;
        ComRef<ID3DBlob> errBlob;

        const SIZE_T srcLen = std::strlen(kViewportHlsl);
        if (FAILED(api.compile(kViewportHlsl, srcLen, "d3d11_viewport.hlsl", nullptr, nullptr,
                               "VSMain", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0u,
                               vsBlob.put(), errBlob.put()))) {
            return false;
        }
        if (FAILED(api.compile(kViewportHlsl, srcLen, "d3d11_viewport.hlsl", nullptr, nullptr,
                               "PSMain", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0u,
                               psBlob.put(), errBlob.put()))) {
            return false;
        }

        if (FAILED(device_->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(),
                                               nullptr, vs_.put()))) {
            return false;
        }
        if (FAILED(device_->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(),
                                              nullptr, ps_.put()))) {
            return false;
        }

        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = sizeof(D3D11ViewportConstants);
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device_->CreateBuffer(&cbDesc, nullptr, constBuf_.put()))) {
            return false;
        }

        D3D11_SAMPLER_DESC sampDesc{};
        sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device_->CreateSamplerState(&sampDesc, linearSampler_.put()))) {
            return false;
        }

        D3D11_RASTERIZER_DESC rsDesc{};
        rsDesc.FillMode = D3D11_FILL_SOLID;
        rsDesc.CullMode = D3D11_CULL_NONE;
        rsDesc.DepthClipEnable = TRUE;
        if (FAILED(device_->CreateRasterizerState(&rsDesc, rasterState_.put()))) {
            return false;
        }

        return true;
    }

    bool createRenderTargetLocked() {
        rtv_.reset();
        ComRef<ID3D11Texture2D> backBuffer;
        if (FAILED(swapChain_->GetBuffer(0u, __uuidof(ID3D11Texture2D),
                                         reinterpret_cast<void**>(backBuffer.put())))) {
            return false;
        }
        return SUCCEEDED(device_->CreateRenderTargetView(backBuffer.get(), nullptr, rtv_.put()));
    }

    bool resizeSwapChainLocked() {
        if (!swapChain_ || width_ <= 0 || height_ <= 0) return false;
        ctx_->OMSetRenderTargets(0u, nullptr, nullptr);
        rtv_.reset();
        const UINT flags = allowTearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;
        const HRESULT hr = swapChain_->ResizeBuffers(
            0u, static_cast<UINT>(width_), static_cast<UINT>(height_),
            DXGI_FORMAT_UNKNOWN, flags);
        if (FAILED(hr)) return false;
        swapchainDirty_ = false;
        return createRenderTargetLocked();
    }

    bool recreateCanvasTextureLocked(int docW, int docH) {
        if (docW <= 0 || docH <= 0) return false;
        selSrv_.reset();
        selTex_.reset();
        selRevision_ = 0;
        canvasSrv_.reset();
        canvasTex_.reset();

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(docW);
        desc.Height = static_cast<UINT>(docH);
        desc.MipLevels = 1u;
        desc.ArraySize = 1u;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1u;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        if (FAILED(device_->CreateTexture2D(&desc, nullptr, canvasTex_.put()))) {
            return false;
        }
        if (FAILED(device_->CreateShaderResourceView(canvasTex_.get(), nullptr, canvasSrv_.put()))) {
            canvasTex_.reset();
            return false;
        }

        selSrv_.reset();
        selTex_.reset();
        D3D11_TEXTURE2D_DESC selDesc = desc;
        selDesc.Format = DXGI_FORMAT_R8_UNORM;
        if (SUCCEEDED(device_->CreateTexture2D(&selDesc, nullptr, selTex_.put()))) {
            device_->CreateShaderResourceView(selTex_.get(), nullptr, selSrv_.put());
        }
        selRevision_ = 0;

        canvasW_ = docW;
        canvasH_ = docH;
        canvasNeedsFullPopulate_ = true;
        return true;
    }

    void shutdownLocked() {
        if (ctx_) {
            ctx_->ClearState();
            ctx_->Flush();
        }
        selSrv_.reset();
        selTex_.reset();
        selRevision_ = 0;
        canvasSrv_.reset();
        canvasTex_.reset();
        rasterState_.reset();
        linearSampler_.reset();
        constBuf_.reset();
        ps_.reset();
        vs_.reset();
        rtv_.reset();
        swapChain_.reset();
        ctx_.reset();
        device_.reset();

        hwnd_ = nullptr;
        width_ = 0;
        height_ = 0;
        canvasW_ = 0;
        canvasH_ = 0;
        canvasNeedsFullPopulate_ = true;
        swapchainDirty_ = false;
        initialized_ = false;
    }

    std::mutex mutex_;
    HWND hwnd_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    int canvasW_ = 0;
    int canvasH_ = 0;
    bool canvasNeedsFullPopulate_ = true;
    bool swapchainDirty_ = false;
    bool allowTearing_ = false;
    bool initialized_ = false;

    D3D_FEATURE_LEVEL featureLevel_ = D3D_FEATURE_LEVEL_11_0;
    std::string adapterName_;

    ComRef<ID3D11Device> device_;
    ComRef<ID3D11DeviceContext> ctx_;
    ComRef<IDXGISwapChain> swapChain_;
    ComRef<ID3D11RenderTargetView> rtv_;
    ComRef<ID3D11VertexShader> vs_;
    ComRef<ID3D11PixelShader> ps_;
    ComRef<ID3D11Buffer> constBuf_;
    ComRef<ID3D11SamplerState> linearSampler_;
    ComRef<ID3D11RasterizerState> rasterState_;
    ComRef<ID3D11Texture2D> canvasTex_;
    ComRef<ID3D11ShaderResourceView> canvasSrv_;
    ComRef<ID3D11Texture2D> selTex_;
    ComRef<ID3D11ShaderResourceView> selSrv_;
    std::vector<uint8_t> selScratch_;
    uint64_t selRevision_ = 0;
};

} // namespace

bool isD3D11ViewportSupported() {
    return D3D11DynamicApi::instance().loaded;
}

std::unique_ptr<ICanvasViewport> createD3D11Viewport() {
    if (!isD3D11ViewportSupported()) return nullptr;
    return std::make_unique<D3D11Viewport>();
}

} // namespace prisma

#else

namespace prisma {

bool isD3D11ViewportSupported() { return false; }
std::unique_ptr<ICanvasViewport> createD3D11Viewport() { return nullptr; }

} // namespace prisma

#endif
