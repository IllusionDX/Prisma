#include "paint/viewport/canvasviewport.h"
#include "paint/document.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define PRISMA_GL_APIENTRY __stdcall
#elif !defined(__APPLE__)
#include <dlfcn.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#define PRISMA_GL_APIENTRY
#endif

#if defined(_WIN32) || !defined(__APPLE__)

namespace prisma {

namespace {

using GLenum = unsigned int;
using GLboolean = unsigned char;
using GLbitfield = unsigned int;
using GLint = int;
using GLsizei = int;
using GLuint = unsigned int;
using GLfloat = float;
using GLchar = char;

constexpr GLenum kGL_FALSE = 0;
constexpr GLenum kGL_TRIANGLES = 0x0004;
constexpr GLenum kGL_UNSIGNED_BYTE = 0x1401;
constexpr GLenum kGL_DEPTH_TEST = 0x0B71;
constexpr GLenum kGL_CULL_FACE = 0x0B44;
constexpr GLenum kGL_BLEND = 0x0BE2;
constexpr GLenum kGL_UNPACK_ALIGNMENT = 0x0CF5;
constexpr GLenum kGL_TEXTURE_2D = 0x0DE1;
constexpr GLenum kGL_RGBA = 0x1908;
constexpr GLenum kGL_RGBA8 = 0x8058;
constexpr GLenum kGL_RED = 0x1903;
constexpr GLenum kGL_R8 = 0x8229;
constexpr GLenum kGL_LINEAR = 0x2601;
constexpr GLenum kGL_NEAREST = 0x2600;
constexpr GLenum kGL_TEXTURE_MAG_FILTER = 0x2800;
constexpr GLenum kGL_TEXTURE_MIN_FILTER = 0x2801;
constexpr GLenum kGL_TEXTURE_WRAP_S = 0x2802;
constexpr GLenum kGL_TEXTURE_WRAP_T = 0x2803;
constexpr GLenum kGL_CLAMP_TO_EDGE = 0x812F;
constexpr GLenum kGL_TEXTURE0 = 0x84C0;
constexpr GLenum kGL_TEXTURE1 = 0x84C1;
constexpr GLenum kGL_FRAGMENT_SHADER = 0x8B30;
constexpr GLenum kGL_VERTEX_SHADER = 0x8B31;
constexpr GLenum kGL_COMPILE_STATUS = 0x8B81;
constexpr GLenum kGL_LINK_STATUS = 0x8B82;
constexpr GLenum kGL_VERSION = 0x1F02;
constexpr GLenum kGL_RENDERER = 0x1F01;
constexpr GLenum kGL_MAJOR_VERSION = 0x821B;
constexpr GLenum kGL_MINOR_VERSION = 0x821C;

#if defined(_WIN32)
constexpr int kWGL_CONTEXT_MAJOR_VERSION_ARB = 0x2091;
constexpr int kWGL_CONTEXT_MINOR_VERSION_ARB = 0x2092;
constexpr int kWGL_CONTEXT_PROFILE_MASK_ARB = 0x9126;
constexpr int kWGL_CONTEXT_CORE_PROFILE_BIT_ARB = 0x00000001;
#else
using GLXContext = void*;
using GLXFBConfig = void*;
using GLXDrawable = unsigned long;
constexpr int kGLX_RGBA_TYPE = 0x8014;
constexpr int kGLX_RENDER_TYPE = 0x8011;
constexpr int kGLX_RGBA_BIT = 0x00000001;
constexpr int kGLX_DRAWABLE_TYPE = 0x8010;
constexpr int kGLX_WINDOW_BIT = 0x00000001;
constexpr int kGLX_DOUBLEBUFFER = 5;
constexpr int kGLX_RED_SIZE = 8;
constexpr int kGLX_GREEN_SIZE = 9;
constexpr int kGLX_BLUE_SIZE = 10;
constexpr int kGLX_ALPHA_SIZE = 11;
constexpr int kGLX_CONTEXT_MAJOR_VERSION_ARB = 0x2091;
constexpr int kGLX_CONTEXT_MINOR_VERSION_ARB = 0x2092;
constexpr int kGLX_CONTEXT_PROFILE_MASK_ARB = 0x9126;
constexpr int kGLX_CONTEXT_CORE_PROFILE_BIT_ARB = 0x00000001;
#endif

struct GlCoreApi {
    using PFN_glViewport = void(PRISMA_GL_APIENTRY*)(GLint, GLint, GLsizei, GLsizei);
    using PFN_glDisable = void(PRISMA_GL_APIENTRY*)(GLenum);
    using PFN_glDrawArrays = void(PRISMA_GL_APIENTRY*)(GLenum, GLint, GLsizei);
    using PFN_glGenTextures = void(PRISMA_GL_APIENTRY*)(GLsizei, GLuint*);
    using PFN_glDeleteTextures = void(PRISMA_GL_APIENTRY*)(GLsizei, const GLuint*);
    using PFN_glBindTexture = void(PRISMA_GL_APIENTRY*)(GLenum, GLuint);
    using PFN_glTexParameteri = void(PRISMA_GL_APIENTRY*)(GLenum, GLenum, GLint);
    using PFN_glTexImage2D = void(PRISMA_GL_APIENTRY*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    using PFN_glTexSubImage2D = void(PRISMA_GL_APIENTRY*)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*);
    using PFN_glPixelStorei = void(PRISMA_GL_APIENTRY*)(GLenum, GLint);
    using PFN_glGetString = const unsigned char*(PRISMA_GL_APIENTRY*)(GLenum);
    using PFN_glGetIntegerv = void(PRISMA_GL_APIENTRY*)(GLenum, GLint*);
    using PFN_glActiveTexture = void(PRISMA_GL_APIENTRY*)(GLenum);
    using PFN_glCreateShader = GLuint(PRISMA_GL_APIENTRY*)(GLenum);
    using PFN_glShaderSource = void(PRISMA_GL_APIENTRY*)(GLuint, GLsizei, const GLchar* const*, const GLint*);
    using PFN_glCompileShader = void(PRISMA_GL_APIENTRY*)(GLuint);
    using PFN_glGetShaderiv = void(PRISMA_GL_APIENTRY*)(GLuint, GLenum, GLint*);
    using PFN_glDeleteShader = void(PRISMA_GL_APIENTRY*)(GLuint);
    using PFN_glCreateProgram = GLuint(PRISMA_GL_APIENTRY*)();
    using PFN_glAttachShader = void(PRISMA_GL_APIENTRY*)(GLuint, GLuint);
    using PFN_glLinkProgram = void(PRISMA_GL_APIENTRY*)(GLuint);
    using PFN_glGetProgramiv = void(PRISMA_GL_APIENTRY*)(GLuint, GLenum, GLint*);
    using PFN_glDeleteProgram = void(PRISMA_GL_APIENTRY*)(GLuint);
    using PFN_glUseProgram = void(PRISMA_GL_APIENTRY*)(GLuint);
    using PFN_glGetUniformLocation = GLint(PRISMA_GL_APIENTRY*)(GLuint, const GLchar*);
    using PFN_glUniform1i = void(PRISMA_GL_APIENTRY*)(GLint, GLint);
    using PFN_glUniform1f = void(PRISMA_GL_APIENTRY*)(GLint, GLfloat);
    using PFN_glUniform2f = void(PRISMA_GL_APIENTRY*)(GLint, GLfloat, GLfloat);
    using PFN_glGenVertexArrays = void(PRISMA_GL_APIENTRY*)(GLsizei, GLuint*);
    using PFN_glBindVertexArray = void(PRISMA_GL_APIENTRY*)(GLuint);
    using PFN_glDeleteVertexArrays = void(PRISMA_GL_APIENTRY*)(GLsizei, const GLuint*);

    PFN_glViewport Viewport = nullptr;
    PFN_glDisable Disable = nullptr;
    PFN_glDrawArrays DrawArrays = nullptr;
    PFN_glGenTextures GenTextures = nullptr;
    PFN_glDeleteTextures DeleteTextures = nullptr;
    PFN_glBindTexture BindTexture = nullptr;
    PFN_glTexParameteri TexParameteri = nullptr;
    PFN_glTexImage2D TexImage2D = nullptr;
    PFN_glTexSubImage2D TexSubImage2D = nullptr;
    PFN_glPixelStorei PixelStorei = nullptr;
    PFN_glGetString GetString = nullptr;
    PFN_glGetIntegerv GetIntegerv = nullptr;
    PFN_glActiveTexture ActiveTexture = nullptr;
    PFN_glCreateShader CreateShader = nullptr;
    PFN_glShaderSource ShaderSource = nullptr;
    PFN_glCompileShader CompileShader = nullptr;
    PFN_glGetShaderiv GetShaderiv = nullptr;
    PFN_glDeleteShader DeleteShader = nullptr;
    PFN_glCreateProgram CreateProgram = nullptr;
    PFN_glAttachShader AttachShader = nullptr;
    PFN_glLinkProgram LinkProgram = nullptr;
    PFN_glGetProgramiv GetProgramiv = nullptr;
    PFN_glDeleteProgram DeleteProgram = nullptr;
    PFN_glUseProgram UseProgram = nullptr;
    PFN_glGetUniformLocation GetUniformLocation = nullptr;
    PFN_glUniform1i Uniform1i = nullptr;
    PFN_glUniform1f Uniform1f = nullptr;
    PFN_glUniform2f Uniform2f = nullptr;
    PFN_glGenVertexArrays GenVertexArrays = nullptr;
    PFN_glBindVertexArray BindVertexArray = nullptr;
    PFN_glDeleteVertexArrays DeleteVertexArrays = nullptr;
};

struct GlPlatformLoader {
#if defined(_WIN32)
    using PFN_wglCreateContext = HGLRC(WINAPI*)(HDC);
    using PFN_wglDeleteContext = BOOL(WINAPI*)(HGLRC);
    using PFN_wglMakeCurrent = BOOL(WINAPI*)(HDC, HGLRC);
    using PFN_wglGetProcAddress = PROC(WINAPI*)(LPCSTR);
    using PFN_wglCreateContextAttribsARB = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
    using PFN_wglSwapIntervalEXT = BOOL(WINAPI*)(int);

    HMODULE glMod = nullptr;
    PFN_wglCreateContext wglCreateContext = nullptr;
    PFN_wglDeleteContext wglDeleteContext = nullptr;
    PFN_wglMakeCurrent wglMakeCurrent = nullptr;
    PFN_wglGetProcAddress wglGetProcAddress = nullptr;
#else
    using PFN_glXGetProcAddress = void* (*)(const unsigned char*);
    using PFN_glXChooseFBConfig = GLXFBConfig* (*)(Display*, int, const int*, int*);
    using PFN_glXCreateNewContext = GLXContext(*)(Display*, GLXFBConfig, int, GLXContext, Bool);
    using PFN_glXCreateContextAttribsARB = GLXContext(*)(Display*, GLXFBConfig, GLXContext, Bool, const int*);
    using PFN_glXMakeCurrent = Bool(*)(Display*, GLXDrawable, GLXContext);
    using PFN_glXDestroyContext = void (*)(Display*, GLXContext);
    using PFN_glXSwapBuffers = void (*)(Display*, GLXDrawable);

    void* glMod = nullptr;
    PFN_glXGetProcAddress glXGetProcAddress = nullptr;
    PFN_glXChooseFBConfig glXChooseFBConfig = nullptr;
    PFN_glXCreateNewContext glXCreateNewContext = nullptr;
    PFN_glXMakeCurrent glXMakeCurrent = nullptr;
    PFN_glXDestroyContext glXDestroyContext = nullptr;
    PFN_glXSwapBuffers glXSwapBuffers = nullptr;
#endif
    bool loaded = false;

    static const GlPlatformLoader& instance() {
        static GlPlatformLoader loader;
        static std::once_flag once;
        std::call_once(once, []() {
#if defined(_WIN32)
            loader.glMod = LoadLibraryW(L"opengl32.dll");
            if (!loader.glMod) return;
            loader.wglCreateContext = reinterpret_cast<PFN_wglCreateContext>(
                GetProcAddress(loader.glMod, "wglCreateContext"));
            loader.wglDeleteContext = reinterpret_cast<PFN_wglDeleteContext>(
                GetProcAddress(loader.glMod, "wglDeleteContext"));
            loader.wglMakeCurrent = reinterpret_cast<PFN_wglMakeCurrent>(
                GetProcAddress(loader.glMod, "wglMakeCurrent"));
            loader.wglGetProcAddress = reinterpret_cast<PFN_wglGetProcAddress>(
                GetProcAddress(loader.glMod, "wglGetProcAddress"));
            loader.loaded = (loader.wglCreateContext && loader.wglDeleteContext &&
                             loader.wglMakeCurrent && loader.wglGetProcAddress);
#else
            loader.glMod = dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
            if (!loader.glMod) loader.glMod = dlopen("libGL.so", RTLD_LAZY | RTLD_LOCAL);
            if (!loader.glMod) return;
            loader.glXGetProcAddress = reinterpret_cast<PFN_glXGetProcAddress>(
                dlsym(loader.glMod, "glXGetProcAddressARB"));
            if (!loader.glXGetProcAddress) {
                loader.glXGetProcAddress = reinterpret_cast<PFN_glXGetProcAddress>(
                    dlsym(loader.glMod, "glXGetProcAddress"));
            }
            loader.glXChooseFBConfig = reinterpret_cast<PFN_glXChooseFBConfig>(
                dlsym(loader.glMod, "glXChooseFBConfig"));
            loader.glXCreateNewContext = reinterpret_cast<PFN_glXCreateNewContext>(
                dlsym(loader.glMod, "glXCreateNewContext"));
            loader.glXMakeCurrent = reinterpret_cast<PFN_glXMakeCurrent>(
                dlsym(loader.glMod, "glXMakeCurrent"));
            loader.glXDestroyContext = reinterpret_cast<PFN_glXDestroyContext>(
                dlsym(loader.glMod, "glXDestroyContext"));
            loader.glXSwapBuffers = reinterpret_cast<PFN_glXSwapBuffers>(
                dlsym(loader.glMod, "glXSwapBuffers"));
            loader.loaded = (loader.glXGetProcAddress && loader.glXChooseFBConfig &&
                             loader.glXCreateNewContext && loader.glXMakeCurrent &&
                             loader.glXDestroyContext && loader.glXSwapBuffers);
#endif
        });
        return loader;
    }

    void* getProc(const char* name) const {
#if defined(_WIN32)
        void* p = reinterpret_cast<void*>(wglGetProcAddress(name));
        if (!p || p == reinterpret_cast<void*>(1) || p == reinterpret_cast<void*>(2) ||
            p == reinterpret_cast<void*>(3) || p == reinterpret_cast<void*>(-1)) {
            p = reinterpret_cast<void*>(GetProcAddress(glMod, name));
        }
        return p;
#else
        void* p = glXGetProcAddress(reinterpret_cast<const unsigned char*>(name));
        if (!p) p = dlsym(glMod, name);
        return p;
#endif
    }
};

template <typename T>
bool loadGlFn(const GlPlatformLoader& loader, const char* name, T& out) {
    out = reinterpret_cast<T>(loader.getProc(name));
    return out != nullptr;
}

bool loadCoreApi(const GlPlatformLoader& loader, GlCoreApi& gl) {
    return loadGlFn(loader, "glViewport", gl.Viewport) &&
           loadGlFn(loader, "glDisable", gl.Disable) &&
           loadGlFn(loader, "glDrawArrays", gl.DrawArrays) &&
           loadGlFn(loader, "glGenTextures", gl.GenTextures) &&
           loadGlFn(loader, "glDeleteTextures", gl.DeleteTextures) &&
           loadGlFn(loader, "glBindTexture", gl.BindTexture) &&
           loadGlFn(loader, "glTexParameteri", gl.TexParameteri) &&
           loadGlFn(loader, "glTexImage2D", gl.TexImage2D) &&
           loadGlFn(loader, "glTexSubImage2D", gl.TexSubImage2D) &&
           loadGlFn(loader, "glPixelStorei", gl.PixelStorei) &&
           loadGlFn(loader, "glGetString", gl.GetString) &&
           loadGlFn(loader, "glGetIntegerv", gl.GetIntegerv) &&
           loadGlFn(loader, "glActiveTexture", gl.ActiveTexture) &&
           loadGlFn(loader, "glCreateShader", gl.CreateShader) &&
           loadGlFn(loader, "glShaderSource", gl.ShaderSource) &&
           loadGlFn(loader, "glCompileShader", gl.CompileShader) &&
           loadGlFn(loader, "glGetShaderiv", gl.GetShaderiv) &&
           loadGlFn(loader, "glDeleteShader", gl.DeleteShader) &&
           loadGlFn(loader, "glCreateProgram", gl.CreateProgram) &&
           loadGlFn(loader, "glAttachShader", gl.AttachShader) &&
           loadGlFn(loader, "glLinkProgram", gl.LinkProgram) &&
           loadGlFn(loader, "glGetProgramiv", gl.GetProgramiv) &&
           loadGlFn(loader, "glDeleteProgram", gl.DeleteProgram) &&
           loadGlFn(loader, "glUseProgram", gl.UseProgram) &&
           loadGlFn(loader, "glGetUniformLocation", gl.GetUniformLocation) &&
           loadGlFn(loader, "glUniform1i", gl.Uniform1i) &&
           loadGlFn(loader, "glUniform1f", gl.Uniform1f) &&
           loadGlFn(loader, "glUniform2f", gl.Uniform2f) &&
           loadGlFn(loader, "glGenVertexArrays", gl.GenVertexArrays) &&
           loadGlFn(loader, "glBindVertexArray", gl.BindVertexArray) &&
           loadGlFn(loader, "glDeleteVertexArrays", gl.DeleteVertexArrays);
}

// Compatible with BOTH GLSL #version 130 (OpenGL 3.0) and #version 330 core (OpenGL 3.3).
constexpr const char* kVertBody = R"GLSL(
void main() {
    vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                    (gl_VertexID == 2) ? 3.0 : -1.0);
    gl_Position = vec4(pos, 0.0, 1.0);
}
)GLSL";

constexpr const char* kFragBody = R"GLSL(
uniform sampler2D uCanvasTex;
uniform sampler2D uSelTex;
uniform vec2 uViewportSize;
uniform vec2 uDocSize;
uniform vec2 uPan;
uniform float uZoom;
uniform float uDpr;
uniform vec2 uCursorPos;
uniform float uCursorRadius;
uniform int uCursorKind;
uniform int uHasSelection;
uniform float uAnimTime;
uniform int uTActive;
uniform int uTHoverHandle;
uniform vec2 uTQuad0;
uniform vec2 uTQuad1;
uniform vec2 uTQuad2;
uniform vec2 uTQuad3;
uniform vec2 uTPivot;
uniform float uRotationRad;
uniform int uFlipFlags;
uniform vec2 uLineGuide0;
uniform vec2 uLineGuide1;

out vec4 outColor;

float sdSegment(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a;
    vec2 ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    return length(pa - ba * h);
}

vec3 blendOver(vec3 dst, vec3 src, float a) {
    return mix(dst, src, clamp(a, 0.0, 1.0));
}

vec2 screenToView(vec2 p) {
    vec2 c = uViewportSize * 0.5;
    vec2 d = p - c;
    float ca = cos(-uRotationRad);
    float sa = sin(-uRotationRad);
    vec2 r = vec2(d.x * ca - d.y * sa, d.x * sa + d.y * ca);
    if ((uFlipFlags & 1) != 0) r.x = -r.x;
    if ((uFlipFlags & 2) != 0) r.y = -r.y;
    return r + c;
}

void main() {
    // OpenGL gl_FragCoord has bottom-left origin; flip Y to top-left physical pixels.
    vec2 frag = vec2(gl_FragCoord.x, uViewportSize.y - gl_FragCoord.y);
    vec2 viewFrag = screenToView(frag);
    vec2 docPos = (viewFrag - uPan) / max(uZoom, 1e-5);

    // Base studio canvas backdrop (#121212)
    vec3 color = vec3(0.0706, 0.0706, 0.0706);

    vec2 docMin = uPan;
    vec2 docMax = uPan + uDocSize * uZoom;
    vec2 clamped = clamp(viewFrag, docMin, docMax);
    float outsideDist = length(viewFrag - clamped);

    bool insideDoc = docPos.x >= 0.0 && docPos.y >= 0.0 &&
                     docPos.x < uDocSize.x && docPos.y < uDocSize.y;

    if (insideDoc) {
        float cell = max(6.0, 10.0 * uDpr);
        ivec2 chk = ivec2(floor((viewFrag - docMin) / cell));
        bool light = ((chk.x + chk.y) & 1) == 0;
        vec3 bg = light ? vec3(0.8118) : vec3(0.6784);

        vec4 tex;
        if (uZoom >= 4.0) {
            ivec2 texel = clamp(ivec2(floor(docPos)), ivec2(0), ivec2(uDocSize) - ivec2(1));
            tex = texelFetch(uCanvasTex, texel, 0);
        } else {
            vec2 uv = docPos / uDocSize;
            tex = texture(uCanvasTex, uv);
        }

        color = tex.rgb + bg * (1.0 - tex.a);
    } else if (outsideDist < 10.0 * uDpr) {
        float t = 1.0 - outsideDist / (10.0 * uDpr);
        color *= (1.0 - 0.55 * t * t);
    }

    float borderDist = abs(max(max(docMin.x - viewFrag.x, viewFrag.x - docMax.x),
                               max(docMin.y - viewFrag.y, viewFrag.y - docMax.y)));
    if (borderDist < 0.75 * uDpr &&
        viewFrag.x >= docMin.x - 1.5 * uDpr && viewFrag.x <= docMax.x + 1.5 * uDpr &&
        viewFrag.y >= docMin.y - 1.5 * uDpr && viewFrag.y <= docMax.y + 1.5 * uDpr) {
        color = vec3(0.18);
    }

    if (uHasSelection != 0 && insideDoc) {
        ivec2 docI = ivec2(uDocSize);
        ivec2 tc = clamp(ivec2(floor(docPos)), ivec2(0), docI - ivec2(1));
        float s0 = texelFetch(uSelTex, tc, 0).r;
        if (s0 >= 0.5) {
            int stepPx = max(1, int(ceil(1.0 / max(uZoom, 1e-4))));
            bool edge = (tc.x < stepPx) || (tc.y < stepPx) ||
                        (tc.x + stepPx >= docI.x) || (tc.y + stepPx >= docI.y) ||
                        (texelFetch(uSelTex, ivec2(tc.x - stepPx, tc.y), 0).r < 0.5) ||
                        (texelFetch(uSelTex, ivec2(tc.x + stepPx, tc.y), 0).r < 0.5) ||
                        (texelFetch(uSelTex, ivec2(tc.x, tc.y - stepPx), 0).r < 0.5) ||
                        (texelFetch(uSelTex, ivec2(tc.x, tc.y + stepPx), 0).r < 0.5);
            if (edge) {
                float dash = mod(floor((frag.x + frag.y) / max(1.0, uDpr) + uAnimTime * 12.0), 8.0);
                color = (dash < 4.0) ? vec3(0.98) : vec3(0.06);
            }
        }
    }

    if (uTActive != 0) {
        float s = uDpr;
        vec2 p0 = uTQuad0;
        vec2 p1 = uTQuad1;
        vec2 p2 = uTQuad2;
        vec2 p3 = uTQuad3;

        float dGrid = 1e9;
        for (int i = 1; i <= 2; ++i) {
            float t = float(i) / 3.0;
            dGrid = min(dGrid, sdSegment(frag, mix(p0, p1, t), mix(p3, p2, t)));
            dGrid = min(dGrid, sdSegment(frag, mix(p0, p3, t), mix(p1, p2, t)));
        }
        float gridA = (1.0 - smoothstep(0.5 * s, 1.2 * s, dGrid)) * 0.30;
        color = blendOver(color, vec3(0.0), gridA * 0.55);
        color = blendOver(color, vec3(1.0), gridA);

        float dEdge = min(min(sdSegment(frag, p0, p1), sdSegment(frag, p1, p2)),
                          min(sdSegment(frag, p2, p3), sdSegment(frag, p3, p0)));
        float eoA = 1.0 - smoothstep(1.1 * s, 2.1 * s, dEdge);
        float eiA = 1.0 - smoothstep(0.45 * s, 1.15 * s, dEdge);
        color = blendOver(color, vec3(0.05, 0.08, 0.14), eoA * 0.85);
        color = blendOver(color, vec3(0.96, 0.98, 1.0), eiA * 0.95);

        vec2 handles[8];
        handles[0] = p0;
        handles[1] = p1;
        handles[2] = p2;
        handles[3] = p3;
        handles[4] = 0.5 * (p0 + p1);
        handles[5] = 0.5 * (p1 + p2);
        handles[6] = 0.5 * (p2 + p3);
        handles[7] = 0.5 * (p3 + p0);

        float halfBox = 4.0 * s;
        for (int i = 0; i < 8; ++i) {
            vec2 d = abs(frag - handles[i]) - vec2(halfBox);
            float boxD = max(d.x, d.y);
            bool hov = (uTHoverHandle == i);
            vec3 fillCol = hov ? vec3(0.23, 0.51, 0.96) : vec3(0.98);
            vec3 rimCol  = hov ? vec3(1.0) : vec3(0.08, 0.10, 0.14);
            float rimA  = 1.0 - smoothstep(0.4 * s, 1.35 * s, boxD);
            float fillA = 1.0 - smoothstep(-1.1 * s, -0.25 * s, boxD);
            color = blendOver(color, rimCol, rimA * 0.95);
            color = blendOver(color, fillCol, fillA);
        }

        vec2 pv = frag - uTPivot;
        float pvR = 5.5 * s;
        float pvRing = abs(length(pv) - pvR);
        float pvCross = min(sdSegment(pv, vec2(-pvR - 3.0 * s, 0.0), vec2(pvR + 3.0 * s, 0.0)),
                            sdSegment(pv, vec2(0.0, -pvR - 3.0 * s), vec2(0.0, pvR + 3.0 * s)));
        float pvD = min(pvRing, pvCross);
        bool pvHov = (uTHoverHandle == 8);
        vec3 pvCol = pvHov ? vec3(0.23, 0.51, 0.96) : vec3(0.98);
        float pvoA = 1.0 - smoothstep(1.1 * s, 2.0 * s, pvD);
        float pviA = 1.0 - smoothstep(0.45 * s, 1.1 * s, pvD);
        color = blendOver(color, vec3(0.05), pvoA * 0.85);
        color = blendOver(color, pvCol, pviA * 0.95);

        // Dedicated Rotation lollipop handle above top-edge midpoint (handle 11)
        vec2 topMid = handles[4];
        vec2 topVec = p1 - p0;
        float topLen = length(topVec);
        vec2 outN = topLen > 1e-3 ? vec2(topVec.y, -topVec.x) / topLen : vec2(0.0, -1.0);
        vec2 qCenter = 0.25 * (p0 + p1 + p2 + p3);
        if (dot(outN, topMid - qCenter) < 0.0) outN = -outN;
        vec2 rotPos = topMid + outN * (22.0 * s);
        float dStem = sdSegment(frag, topMid + outN * (4.0 * s), rotPos - outN * (5.0 * s));
        color = blendOver(color, vec3(0.05), (1.0 - smoothstep(1.0 * s, 1.9 * s, dStem)) * 0.80);
        color = blendOver(color, vec3(0.96), (1.0 - smoothstep(0.4 * s, 1.0 * s, dStem)) * 0.92);
        float rotDist = length(frag - rotPos) - (5.0 * s);
        bool rotHov = (uTHoverHandle == 11);
        vec3 rotFill = rotHov ? vec3(0.23, 0.51, 0.96) : vec3(0.98);
        vec3 rotRim  = rotHov ? vec3(1.0) : vec3(0.08, 0.10, 0.14);
        color = blendOver(color, rotRim,  (1.0 - smoothstep(0.4 * s, 1.35 * s, rotDist)) * 0.95);
        color = blendOver(color, rotFill, (1.0 - smoothstep(-1.1 * s, -0.25 * s, rotDist)));
    }

    if (length(uLineGuide1 - uLineGuide0) > 1.0) {
        float s = uDpr;
        float dLine = sdSegment(frag, uLineGuide0, uLineGuide1);
        float loA = 1.0 - smoothstep(1.0 * s, 1.9 * s, dLine);
        float liA = 1.0 - smoothstep(0.35 * s, 1.0 * s, dLine);
        color = blendOver(color, vec3(0.0), loA * 0.72);
        color = blendOver(color, vec3(0.95, 0.98, 1.0), liA * 0.90);
    }

    if (uCursorKind == 1) {
        float d = abs(length(frag - uCursorPos) - max(2.0 * uDpr, uCursorRadius));
        float outerA = 1.0 - smoothstep(0.9 * uDpr, 1.9 * uDpr, d);
        float innerA = 1.0 - smoothstep(0.35 * uDpr, 1.05 * uDpr, d);
        color = blendOver(color, vec3(0.0), outerA * 0.78);
        color = blendOver(color, vec3(1.0), innerA * 0.92);
    } else if (uCursorKind == 2 || uCursorKind == 3) {
        float s = uDpr;
        vec2 c = uCursorPos + vec2(-2.0 * s, -2.0 * s);
        float r = 7.5 * s;
        vec2 p = frag - c;

        float dHandle = sdSegment(p, vec2(0.72 * r, 0.72 * r), vec2(0.72 * r + 6.5 * s, 0.72 * r + 6.5 * s));
        float distC = length(p);
        float dRing = abs(distC - r);
        if (distC < r) {
            color = blendOver(color, vec3(1.0), 0.16);
        }

        float g = 3.2 * s;
        float dGlyph = sdSegment(p, vec2(-g, 0.0), vec2(g, 0.0));
        if (uCursorKind == 2) {
            dGlyph = min(dGlyph, sdSegment(p, vec2(0.0, -g), vec2(0.0, g)));
        }

        float dAll = min(dHandle, dRing);
        float oA = 1.0 - smoothstep(1.3 * s, 2.2 * s, dAll);
        float iA = 1.0 - smoothstep(0.55 * s, 1.2 * s, dAll);
        color = blendOver(color, vec3(0.0), oA * 0.86);
        color = blendOver(color, vec3(0.96), iA * 0.96);

        float goA = 1.0 - smoothstep(1.0 * s, 1.8 * s, dGlyph);
        float giA = 1.0 - smoothstep(0.45 * s, 1.0 * s, dGlyph);
        color = blendOver(color, vec3(0.0), goA * 0.82);
        color = blendOver(color, vec3(0.96), giA * 0.96);
    }

    outColor = vec4(color, 1.0);
}
)GLSL";

class OpenGL3Viewport final : public ICanvasViewport {
public:
    ~OpenGL3Viewport() override {
        shutdown();
    }

    bool initialize(void* nativeWindowHandle, void* nativeDisplayHandle,
                    int width, int height) override {
        if (!nativeWindowHandle) return false;
        const auto& loader = GlPlatformLoader::instance();
        if (!loader.loaded) return false;

        std::lock_guard<std::mutex> lock(mutex_);
        shutdownLocked();

        width_ = std::max(0, width);
        height_ = std::max(0, height);

        if (!createContextLocked(loader, nativeWindowHandle, nativeDisplayHandle)) {
            shutdownLocked();
            return false;
        }

        if (!makeCurrentLocked(loader)) {
            shutdownLocked();
            return false;
        }

        if (!loadCoreApi(loader, gl_)) {
            shutdownLocked();
            return false;
        }

        GLint major = 0;
        GLint minor = 0;
        gl_.GetIntegerv(kGL_MAJOR_VERSION, &major);
        gl_.GetIntegerv(kGL_MINOR_VERSION, &minor);
        if (major < 3) {
            shutdownLocked();
            return false;
        }
        glMajor_ = major;
        glMinor_ = minor;

        if (const unsigned char* ren = gl_.GetString(kGL_RENDERER)) {
            rendererName_ = reinterpret_cast<const char*>(ren);
        }

        if (!createPipelineLocked()) {
            shutdownLocked();
            return false;
        }

        releaseCurrentLocked(loader);
        initialized_ = true;
        return true;
    }

    void resize(int width, int height) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_) return;
        width_ = std::max(0, width);
        height_ = std::max(0, height);
    }

    bool present(Document& doc, const ViewportCamera& camera, const ViewportCursor& cursor) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_ || !doc.valid()) return false;
        if (width_ <= 0 || height_ <= 0) return true;

        const auto& loader = GlPlatformLoader::instance();
        if (!makeCurrentLocked(loader)) return false;

        const int docW = doc.width();
        const int docH = doc.height();
        if (canvasTex_ == 0u || docW != canvasW_ || docH != canvasH_) {
            recreateCanvasTextureLocked(docW, docH);
        }

        if (canvasNeedsFullPopulate_ || doc.hasPendingDirtyTiles()) {
            gl_.BindTexture(kGL_TEXTURE_2D, canvasTex_);
            gl_.PixelStorei(kGL_UNPACK_ALIGNMENT, 4);

            struct UploadCtx {
                const GlCoreApi* gl;
            } uploadCtx{&gl_};

            doc.consumeViewportDirtyTilesPremulRgba8(
                canvasNeedsFullPopulate_,
                [](void* user, int x, int y, int w, int h, const uint8_t* rgba8, int /*rowPitch*/) {
                    auto* u = static_cast<UploadCtx*>(user);
                    u->gl->TexSubImage2D(kGL_TEXTURE_2D, 0, x, y, w, h, kGL_RGBA, kGL_UNSIGNED_BYTE, rgba8);
                },
                &uploadCtx);
            canvasNeedsFullPopulate_ = false;
        }

        const bool hasSel = doc.hasActiveSelection();
        if (hasSel && selRevision_ != doc.selectionRevision() && selTex_ != 0u) {
            int sw = 0, sh = 0;
            if (doc.copyActiveSelectionMaskR8(selScratch_, sw, sh) && sw == docW && sh == docH) {
                gl_.BindTexture(kGL_TEXTURE_2D, selTex_);
                gl_.PixelStorei(kGL_UNPACK_ALIGNMENT, 1);
                gl_.TexSubImage2D(kGL_TEXTURE_2D, 0, 0, 0, docW, docH, kGL_RED, kGL_UNSIGNED_BYTE, selScratch_.data());
                gl_.PixelStorei(kGL_UNPACK_ALIGNMENT, 4);
                selRevision_ = doc.selectionRevision();
            }
        }

        static const auto sAnimStart = std::chrono::steady_clock::now();
        const float animSec = std::chrono::duration<float>(std::chrono::steady_clock::now() - sAnimStart).count();

        gl_.Viewport(0, 0, width_, height_);
        gl_.Disable(kGL_DEPTH_TEST);
        gl_.Disable(kGL_CULL_FACE);
        gl_.Disable(kGL_BLEND);

        gl_.UseProgram(program_);
        gl_.ActiveTexture(kGL_TEXTURE0);
        gl_.BindTexture(kGL_TEXTURE_2D, canvasTex_);
        gl_.Uniform1i(uCanvasTex_, 0);
        gl_.ActiveTexture(kGL_TEXTURE1);
        gl_.BindTexture(kGL_TEXTURE_2D, selTex_);
        gl_.Uniform1i(uSelTex_, 1);
        gl_.Uniform2f(uViewportSize_, static_cast<float>(width_), static_cast<float>(height_));
        gl_.Uniform2f(uDocSize_, static_cast<float>(docW), static_cast<float>(docH));
        gl_.Uniform2f(uPan_, camera.panX, camera.panY);
        gl_.Uniform1f(uZoom_, camera.zoom);
        gl_.Uniform1f(uDpr_, std::max(1.0f, camera.dpr));
        gl_.Uniform2f(uCursorPos_, cursor.x, cursor.y);
        gl_.Uniform1f(uCursorRadius_, cursor.radiusPx);
        gl_.Uniform1i(uCursorKind_, static_cast<GLint>(cursor.kind));
        gl_.Uniform1i(uHasSelection_, (hasSel && selTex_ != 0u) ? 1 : 0);
        gl_.Uniform1f(uAnimTime_, animSec);
        gl_.Uniform1f(uRotationRad_, camera.rotationRad);
        gl_.Uniform1i(uFlipFlags_, static_cast<GLint>(camera.flipFlags));
        gl_.Uniform2f(uLineGuide0_, cursor.lineGuideX0, cursor.lineGuideY0);
        gl_.Uniform2f(uLineGuide1_, cursor.lineGuideX1, cursor.lineGuideY1);

        const auto tfOv = doc.transformOverlay();
        gl_.Uniform1i(uTActive_, tfOv.active ? 1 : 0);
        if (tfOv.active) {
            const float cx = static_cast<float>(width_) * 0.5f;
            const float cy = static_cast<float>(height_) * 0.5f;
            const float ca = std::cos(camera.rotationRad);
            const float sa = std::sin(camera.rotationRad);
            auto mapDoc = [&](float dx, float dy, float& ox, float& oy) {
                float px = dx * camera.zoom + camera.panX - cx;
                float py = dy * camera.zoom + camera.panY - cy;
                if ((camera.flipFlags & 1u) != 0u) px = -px;
                if ((camera.flipFlags & 2u) != 0u) py = -py;
                ox = px * ca - py * sa + cx;
                oy = px * sa + py * ca + cy;
            };
            float q0x, q0y, q1x, q1y, q2x, q2y, q3x, q3y, pvx, pvy;
            mapDoc(tfOv.quad[0], tfOv.quad[1], q0x, q0y);
            mapDoc(tfOv.quad[2], tfOv.quad[3], q1x, q1y);
            mapDoc(tfOv.quad[4], tfOv.quad[5], q2x, q2y);
            mapDoc(tfOv.quad[6], tfOv.quad[7], q3x, q3y);
            mapDoc(tfOv.pivotX, tfOv.pivotY, pvx, pvy);
            gl_.Uniform1i(uTHoverHandle_, tfOv.hoverHandle);
            gl_.Uniform2f(uTQuad0_, q0x, q0y);
            gl_.Uniform2f(uTQuad1_, q1x, q1y);
            gl_.Uniform2f(uTQuad2_, q2x, q2y);
            gl_.Uniform2f(uTQuad3_, q3x, q3y);
            gl_.Uniform2f(uTPivot_, pvx, pvy);
        }

        gl_.BindVertexArray(vao_);
        gl_.DrawArrays(kGL_TRIANGLES, 0, 3);
        gl_.BindVertexArray(0u);

        swapBuffersLocked(loader);
        releaseCurrentLocked(loader);
        return true;
    }

    void invalidateCanvas() override {
        std::lock_guard<std::mutex> lock(mutex_);
        canvasNeedsFullPopulate_ = true;
    }

    ViewportBackendKind backendKind() const override {
        return ViewportBackendKind::OpenGL3;
    }

    std::string backendName() const override {
        std::string label = "OpenGL " + std::to_string(glMajor_) + "." + std::to_string(glMinor_);
        if (!rendererName_.empty()) {
            label += " (" + rendererName_ + ")";
        }
        return label;
    }

    void shutdown() override {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdownLocked();
    }

private:
    bool createContextLocked(const GlPlatformLoader& loader, void* nativeWindowHandle, void* nativeDisplayHandle) {
#if defined(_WIN32)
        (void)nativeDisplayHandle;
        hwnd_ = reinterpret_cast<HWND>(nativeWindowHandle);
        hdc_ = GetDC(hwnd_);
        if (!hdc_) return false;

        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA;
        pfd.cColorBits = 32;
        pfd.cAlphaBits = 8;
        pfd.iLayerType = PFD_MAIN_PLANE;

        int pf = GetPixelFormat(hdc_);
        if (pf == 0) {
            pf = ChoosePixelFormat(hdc_, &pfd);
            if (pf == 0 || !SetPixelFormat(hdc_, pf, &pfd)) {
                return false;
            }
        }

        HGLRC tempCtx = loader.wglCreateContext(hdc_);
        if (!tempCtx) return false;
        if (!loader.wglMakeCurrent(hdc_, tempCtx)) {
            loader.wglDeleteContext(tempCtx);
            return false;
        }

        auto createAttribs = reinterpret_cast<GlPlatformLoader::PFN_wglCreateContextAttribsARB>(
            loader.wglGetProcAddress("wglCreateContextAttribsARB"));
        auto swapInterval = reinterpret_cast<GlPlatformLoader::PFN_wglSwapIntervalEXT>(
            loader.wglGetProcAddress("wglSwapIntervalEXT"));

        HGLRC modernCtx = nullptr;
        if (createAttribs) {
            // Try OpenGL 3.3 Core first, then fall back to OpenGL 3.0 (covers Intel HD 2000/3000 & DX10 GPUs).
            const int attribs33[] = {
                kWGL_CONTEXT_MAJOR_VERSION_ARB, 3,
                kWGL_CONTEXT_MINOR_VERSION_ARB, 3,
                kWGL_CONTEXT_PROFILE_MASK_ARB, kWGL_CONTEXT_CORE_PROFILE_BIT_ARB,
                0
            };
            modernCtx = createAttribs(hdc_, nullptr, attribs33);
            if (!modernCtx) {
                const int attribs30[] = {
                    kWGL_CONTEXT_MAJOR_VERSION_ARB, 3,
                    kWGL_CONTEXT_MINOR_VERSION_ARB, 0,
                    0
                };
                modernCtx = createAttribs(hdc_, nullptr, attribs30);
            }
        }

        if (modernCtx) {
            loader.wglMakeCurrent(nullptr, nullptr);
            loader.wglDeleteContext(tempCtx);
            hglrc_ = modernCtx;
            if (!loader.wglMakeCurrent(hdc_, hglrc_)) {
                return false;
            }
        } else {
            hglrc_ = tempCtx;
        }

        if (swapInterval) {
            swapInterval(0);
        }
        return true;
#else
        display_ = reinterpret_cast<Display*>(nativeDisplayHandle);
        window_ = reinterpret_cast<GLXDrawable>(nativeWindowHandle);
        if (!display_ || !window_) return false;

        const int visualAttribs[] = {
            kGLX_DRAWABLE_TYPE, kGLX_WINDOW_BIT,
            kGLX_RENDER_TYPE, kGLX_RGBA_BIT,
            kGLX_DOUBLEBUFFER, True,
            kGLX_RED_SIZE, 8,
            kGLX_GREEN_SIZE, 8,
            kGLX_BLUE_SIZE, 8,
            kGLX_ALPHA_SIZE, 8,
            None
        };
        int fbCount = 0;
        GLXFBConfig* fbc = loader.glXChooseFBConfig(display_, DefaultScreen(display_), visualAttribs, &fbCount);
        if (!fbc || fbCount <= 0) return false;
        GLXFBConfig chosen = fbc[0];
        XFree(fbc);

        auto createAttribs = reinterpret_cast<GlPlatformLoader::PFN_glXCreateContextAttribsARB>(
            loader.getProc("glXCreateContextAttribsARB"));
        if (createAttribs) {
            const int attribs33[] = {
                kGLX_CONTEXT_MAJOR_VERSION_ARB, 3,
                kGLX_CONTEXT_MINOR_VERSION_ARB, 3,
                kGLX_CONTEXT_PROFILE_MASK_ARB, kGLX_CONTEXT_CORE_PROFILE_BIT_ARB,
                None
            };
            glxCtx_ = createAttribs(display_, chosen, nullptr, True, attribs33);
            if (!glxCtx_) {
                const int attribs30[] = {
                    kGLX_CONTEXT_MAJOR_VERSION_ARB, 3,
                    kGLX_CONTEXT_MINOR_VERSION_ARB, 0,
                    None
                };
                glxCtx_ = createAttribs(display_, chosen, nullptr, True, attribs30);
            }
        }
        if (!glxCtx_) {
            glxCtx_ = loader.glXCreateNewContext(display_, chosen, kGLX_RGBA_TYPE, nullptr, True);
        }
        return glxCtx_ != nullptr;
#endif
    }

    bool makeCurrentLocked(const GlPlatformLoader& loader) {
#if defined(_WIN32)
        return hdc_ && hglrc_ && loader.wglMakeCurrent(hdc_, hglrc_) != FALSE;
#else
        return display_ && window_ && glxCtx_ && loader.glXMakeCurrent(display_, window_, glxCtx_) != False;
#endif
    }

    void releaseCurrentLocked(const GlPlatformLoader& loader) {
#if defined(_WIN32)
        loader.wglMakeCurrent(nullptr, nullptr);
#else
        if (display_) loader.glXMakeCurrent(display_, 0, nullptr);
#endif
    }

    void swapBuffersLocked(const GlPlatformLoader& loader) {
#if defined(_WIN32)
        (void)loader;
        SwapBuffers(hdc_);
#else
        loader.glXSwapBuffers(display_, window_);
#endif
    }

    GLuint compileShaderLocked(GLenum type, const std::string& src) {
        GLuint sh = gl_.CreateShader(type);
        if (!sh) return 0u;
        const GLchar* ptr = src.c_str();
        gl_.ShaderSource(sh, 1, &ptr, nullptr);
        gl_.CompileShader(sh);
        GLint ok = 0;
        gl_.GetShaderiv(sh, kGL_COMPILE_STATUS, &ok);
        if (!ok) {
            gl_.DeleteShader(sh);
            return 0u;
        }
        return sh;
    }

    bool createPipelineLocked() {
        const std::string header = (glMajor_ > 3 || (glMajor_ == 3 && glMinor_ >= 3))
                                       ? "#version 330 core\n"
                                       : "#version 130\n";
        GLuint vs = compileShaderLocked(kGL_VERTEX_SHADER, header + kVertBody);
        if (!vs) return false;
        GLuint fs = compileShaderLocked(kGL_FRAGMENT_SHADER, header + kFragBody);
        if (!fs) {
            gl_.DeleteShader(vs);
            return false;
        }

        program_ = gl_.CreateProgram();
        gl_.AttachShader(program_, vs);
        gl_.AttachShader(program_, fs);
        gl_.LinkProgram(program_);
        gl_.DeleteShader(vs);
        gl_.DeleteShader(fs);

        GLint linked = 0;
        gl_.GetProgramiv(program_, kGL_LINK_STATUS, &linked);
        if (!linked) {
            gl_.DeleteProgram(program_);
            program_ = 0u;
            return false;
        }

        uCanvasTex_ = gl_.GetUniformLocation(program_, "uCanvasTex");
        uSelTex_ = gl_.GetUniformLocation(program_, "uSelTex");
        uViewportSize_ = gl_.GetUniformLocation(program_, "uViewportSize");
        uDocSize_ = gl_.GetUniformLocation(program_, "uDocSize");
        uPan_ = gl_.GetUniformLocation(program_, "uPan");
        uZoom_ = gl_.GetUniformLocation(program_, "uZoom");
        uDpr_ = gl_.GetUniformLocation(program_, "uDpr");
        uCursorPos_ = gl_.GetUniformLocation(program_, "uCursorPos");
        uCursorRadius_ = gl_.GetUniformLocation(program_, "uCursorRadius");
        uCursorKind_ = gl_.GetUniformLocation(program_, "uCursorKind");
        uHasSelection_ = gl_.GetUniformLocation(program_, "uHasSelection");
        uAnimTime_ = gl_.GetUniformLocation(program_, "uAnimTime");
        uTActive_ = gl_.GetUniformLocation(program_, "uTActive");
        uTHoverHandle_ = gl_.GetUniformLocation(program_, "uTHoverHandle");
        uTQuad0_ = gl_.GetUniformLocation(program_, "uTQuad0");
        uTQuad1_ = gl_.GetUniformLocation(program_, "uTQuad1");
        uTQuad2_ = gl_.GetUniformLocation(program_, "uTQuad2");
        uTQuad3_ = gl_.GetUniformLocation(program_, "uTQuad3");
        uTPivot_ = gl_.GetUniformLocation(program_, "uTPivot");
        uRotationRad_ = gl_.GetUniformLocation(program_, "uRotationRad");
        uFlipFlags_ = gl_.GetUniformLocation(program_, "uFlipFlags");
        uLineGuide0_ = gl_.GetUniformLocation(program_, "uLineGuide0");
        uLineGuide1_ = gl_.GetUniformLocation(program_, "uLineGuide1");

        gl_.GenVertexArrays(1, &vao_);
        return vao_ != 0u;
    }

    void recreateCanvasTextureLocked(int docW, int docH) {
        if (canvasTex_ != 0u) {
            gl_.DeleteTextures(1, &canvasTex_);
            canvasTex_ = 0u;
        }
        gl_.GenTextures(1, &canvasTex_);
        gl_.BindTexture(kGL_TEXTURE_2D, canvasTex_);
        gl_.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MIN_FILTER, static_cast<GLint>(kGL_LINEAR));
        gl_.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MAG_FILTER, static_cast<GLint>(kGL_LINEAR));
        gl_.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_WRAP_S, static_cast<GLint>(kGL_CLAMP_TO_EDGE));
        gl_.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_WRAP_T, static_cast<GLint>(kGL_CLAMP_TO_EDGE));
        gl_.TexImage2D(kGL_TEXTURE_2D, 0, static_cast<GLint>(kGL_RGBA8), docW, docH, 0,
                       kGL_RGBA, kGL_UNSIGNED_BYTE, nullptr);
        if (selTex_ != 0u) {
            gl_.DeleteTextures(1, &selTex_);
            selTex_ = 0u;
        }
        gl_.GenTextures(1, &selTex_);
        gl_.BindTexture(kGL_TEXTURE_2D, selTex_);
        gl_.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MIN_FILTER, static_cast<GLint>(kGL_NEAREST));
        gl_.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MAG_FILTER, static_cast<GLint>(kGL_NEAREST));
        gl_.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_WRAP_S, static_cast<GLint>(kGL_CLAMP_TO_EDGE));
        gl_.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_WRAP_T, static_cast<GLint>(kGL_CLAMP_TO_EDGE));
        gl_.PixelStorei(kGL_UNPACK_ALIGNMENT, 1);
        gl_.TexImage2D(kGL_TEXTURE_2D, 0, static_cast<GLint>(kGL_R8), docW, docH, 0,
                       kGL_RED, kGL_UNSIGNED_BYTE, nullptr);
        gl_.PixelStorei(kGL_UNPACK_ALIGNMENT, 4);
        selRevision_ = 0;

        canvasW_ = docW;
        canvasH_ = docH;
        canvasNeedsFullPopulate_ = true;
    }

    void shutdownLocked() {
        const auto& loader = GlPlatformLoader::instance();
        if (initialized_ && loader.loaded && makeCurrentLocked(loader)) {
            if (selTex_ != 0u) {
                gl_.DeleteTextures(1, &selTex_);
                selTex_ = 0u;
            }
            if (canvasTex_ != 0u) {
                gl_.DeleteTextures(1, &canvasTex_);
                canvasTex_ = 0u;
            }
            if (vao_ != 0u) {
                gl_.DeleteVertexArrays(1, &vao_);
                vao_ = 0u;
            }
            if (program_ != 0u) {
                gl_.DeleteProgram(program_);
                program_ = 0u;
            }
            releaseCurrentLocked(loader);
        }

#if defined(_WIN32)
        if (hglrc_) {
            loader.wglDeleteContext(hglrc_);
            hglrc_ = nullptr;
        }
        if (hdc_ && hwnd_) {
            ReleaseDC(hwnd_, hdc_);
            hdc_ = nullptr;
        }
        hwnd_ = nullptr;
#else
        if (glxCtx_ && display_) {
            loader.glXDestroyContext(display_, glxCtx_);
            glxCtx_ = nullptr;
        }
        display_ = nullptr;
        window_ = 0;
#endif

        width_ = 0;
        height_ = 0;
        canvasW_ = 0;
        canvasH_ = 0;
        canvasNeedsFullPopulate_ = true;
        initialized_ = false;
    }

    std::mutex mutex_;
    GlCoreApi gl_{};

#if defined(_WIN32)
    HWND hwnd_ = nullptr;
    HDC hdc_ = nullptr;
    HGLRC hglrc_ = nullptr;
#else
    Display* display_ = nullptr;
    GLXDrawable window_ = 0;
    GLXContext glxCtx_ = nullptr;
#endif

    int width_ = 0;
    int height_ = 0;
    int canvasW_ = 0;
    int canvasH_ = 0;
    int glMajor_ = 3;
    int glMinor_ = 0;
    std::string rendererName_;
    bool canvasNeedsFullPopulate_ = true;
    bool initialized_ = false;

    GLuint program_ = 0u;
    GLuint vao_ = 0u;
    GLuint canvasTex_ = 0u;
    GLuint selTex_ = 0u;
    std::vector<uint8_t> selScratch_;
    uint64_t selRevision_ = 0;

    GLint uCanvasTex_ = -1;
    GLint uSelTex_ = -1;
    GLint uViewportSize_ = -1;
    GLint uDocSize_ = -1;
    GLint uPan_ = -1;
    GLint uZoom_ = -1;
    GLint uDpr_ = -1;
    GLint uCursorPos_ = -1;
    GLint uCursorRadius_ = -1;
    GLint uCursorKind_ = -1;
    GLint uHasSelection_ = -1;
    GLint uAnimTime_ = -1;
    GLint uTActive_ = -1;
    GLint uTHoverHandle_ = -1;
    GLint uTQuad0_ = -1;
    GLint uTQuad1_ = -1;
    GLint uTQuad2_ = -1;
    GLint uTQuad3_ = -1;
    GLint uTPivot_ = -1;
    GLint uRotationRad_ = -1;
    GLint uFlipFlags_ = -1;
    GLint uLineGuide0_ = -1;
    GLint uLineGuide1_ = -1;
};

} // namespace

bool isOpenGL3ViewportSupported() {
    return GlPlatformLoader::instance().loaded;
}

std::unique_ptr<ICanvasViewport> createOpenGL3Viewport() {
    if (!isOpenGL3ViewportSupported()) return nullptr;
    return std::make_unique<OpenGL3Viewport>();
}

} // namespace prisma

#else

namespace prisma {

bool isOpenGL3ViewportSupported() { return false; }
std::unique_ptr<ICanvasViewport> createOpenGL3Viewport() { return nullptr; }

} // namespace prisma

#endif
