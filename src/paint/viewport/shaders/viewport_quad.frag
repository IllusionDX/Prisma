#version 460

layout(set = 0, binding = 0) uniform sampler2D uCanvasTex;
layout(set = 0, binding = 1) uniform sampler2D uSelTex;

layout(push_constant) uniform ViewportPush {
    vec2 viewportSize;   // physical framebuffer size (px)
    vec2 docSize;        // document pixel dimensions
    vec2 pan;            // physical pixel offset of document (0,0)
    float zoom;          // physical pixels per document pixel
    float dpr;           // DPI scaling factor
    vec2 cursorPos;      // physical pixel position of cursor
    float cursorRadius;  // physical pixel brush radius
    uint cursorKind;     // 0=None, 1=BrushRing, 2=ZoomIn, 3=ZoomOut
    uint hasSelection;   // 0=none, 1=draw marching ants from uSelTex
    float animTime;      // seconds for marching ants animation
    uint tActive;        // 0=none, 1=draw Free Transform gizmo
    int tHoverHandle;    // -1=none, 0..3=corners, 4..7=edges, 8=pivot
    vec4 tQuad01;        // TL.xy, TR.xy in physical screen pixels
    vec4 tQuad23;        // BR.xy, BL.xy in physical screen pixels
    vec2 tPivot;         // pivot.xy in physical screen pixels
    float rotationRad;   // canvas view rotation around viewport center (radians)
    uint flipFlags;      // bit 0 = FlipH, bit 1 = FlipV
    vec4 lineGuide;      // Shift+Click rubber-band line (x0, y0, x1, y1 in physical px)
} pc;

layout(location = 0) out vec4 outColor;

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
    vec2 c = pc.viewportSize * 0.5;
    vec2 d = p - c;
    float ca = cos(-pc.rotationRad);
    float sa = sin(-pc.rotationRad);
    vec2 r = vec2(d.x * ca - d.y * sa, d.x * sa + d.y * ca);
    if ((pc.flipFlags & 1u) != 0u) r.x = -r.x;
    if ((pc.flipFlags & 2u) != 0u) r.y = -r.y;
    return r + c;
}

void main() {
    vec2 frag = gl_FragCoord.xy;
    vec2 viewFrag = screenToView(frag);
    vec2 docPos = (viewFrag - pc.pan) / max(pc.zoom, 1e-5);

    // Base studio canvas backdrop (#121212)
    vec3 color = vec3(0.0706, 0.0706, 0.0706);

    // Soft drop shadow around document frame
    vec2 docMin = pc.pan;
    vec2 docMax = pc.pan + pc.docSize * pc.zoom;
    vec2 clamped = clamp(viewFrag, docMin, docMax);
    float outsideDist = length(viewFrag - clamped);

    bool insideDoc = docPos.x >= 0.0 && docPos.y >= 0.0 &&
                     docPos.x < pc.docSize.x && docPos.y < pc.docSize.y;

    if (insideDoc) {
        // 10px checkerboard for transparent canvas areas
        float cell = max(6.0, 10.0 * pc.dpr);
        ivec2 chk = ivec2(floor((viewFrag - docMin) / cell));
        bool light = ((chk.x + chk.y) & 1) == 0;
        vec3 bg = light ? vec3(0.8118) : vec3(0.6784);

        // Pixel-perfect nearest when zoomed >= 4x, smooth bilinear otherwise
        vec4 tex;
        if (pc.zoom >= 4.0) {
            ivec2 texel = clamp(ivec2(floor(docPos)), ivec2(0), ivec2(pc.docSize) - ivec2(1));
            tex = texelFetch(uCanvasTex, texel, 0);
        } else {
            vec2 uv = docPos / pc.docSize;
            tex = texture(uCanvasTex, uv);
        }

        // Canvas texture holds premultiplied RGBA8: out = tex.rgb + bg * (1 - tex.a)
        color = tex.rgb + bg * (1.0 - tex.a);
    } else if (outsideDist < 10.0 * pc.dpr) {
        float t = 1.0 - outsideDist / (10.0 * pc.dpr);
        color *= (1.0 - 0.55 * t * t);
    }

    // Crisp 1px border framing the document
    float borderDist = abs(max(max(docMin.x - viewFrag.x, viewFrag.x - docMax.x),
                               max(docMin.y - viewFrag.y, viewFrag.y - docMax.y)));
    if (borderDist < 0.75 * pc.dpr &&
        viewFrag.x >= docMin.x - 1.5 * pc.dpr && viewFrag.x <= docMax.x + 1.5 * pc.dpr &&
        viewFrag.y >= docMin.y - 1.5 * pc.dpr && viewFrag.y <= docMax.y + 1.5 * pc.dpr) {
        color = vec3(0.18);
    }

    // Animated GPU marching ants on selection mask boundary
    if (pc.hasSelection != 0u && insideDoc) {
        ivec2 docI = ivec2(pc.docSize);
        ivec2 tc = clamp(ivec2(floor(docPos)), ivec2(0), docI - ivec2(1));
        float s0 = texelFetch(uSelTex, tc, 0).r;
        if (s0 >= 0.5) {
            int stepPx = max(1, int(ceil(1.0 / max(pc.zoom, 1e-4))));
            bool edge = (tc.x < stepPx) || (tc.y < stepPx) ||
                        (tc.x + stepPx >= docI.x) || (tc.y + stepPx >= docI.y) ||
                        (texelFetch(uSelTex, ivec2(tc.x - stepPx, tc.y), 0).r < 0.5) ||
                        (texelFetch(uSelTex, ivec2(tc.x + stepPx, tc.y), 0).r < 0.5) ||
                        (texelFetch(uSelTex, ivec2(tc.x, tc.y - stepPx), 0).r < 0.5) ||
                        (texelFetch(uSelTex, ivec2(tc.x, tc.y + stepPx), 0).r < 0.5);
            if (edge) {
                float dash = mod(floor((frag.x + frag.y) / max(1.0, pc.dpr) + pc.animTime * 12.0), 8.0);
                color = (dash < 4.0) ? vec3(0.98) : vec3(0.06);
            }
        }
    }

    // Free Transform projective gizmo (4 corners + 4 edge midpoints + movable pivot)
    if (pc.tActive != 0u) {
        float s = pc.dpr;
        vec2 p0 = pc.tQuad01.xy;
        vec2 p1 = pc.tQuad01.zw;
        vec2 p2 = pc.tQuad23.xy;
        vec2 p3 = pc.tQuad23.zw;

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
            bool hov = (pc.tHoverHandle == i);
            vec3 fillCol = hov ? vec3(0.23, 0.51, 0.96) : vec3(0.98);
            vec3 rimCol  = hov ? vec3(1.0) : vec3(0.08, 0.10, 0.14);
            float rimA  = 1.0 - smoothstep(0.4 * s, 1.35 * s, boxD);
            float fillA = 1.0 - smoothstep(-1.1 * s, -0.25 * s, boxD);
            color = blendOver(color, rimCol, rimA * 0.95);
            color = blendOver(color, fillCol, fillA);
        }

        vec2 pv = frag - pc.tPivot;
        float pvR = 5.5 * s;
        float pvRing = abs(length(pv) - pvR);
        float pvCross = min(sdSegment(pv, vec2(-pvR - 3.0 * s, 0.0), vec2(pvR + 3.0 * s, 0.0)),
                            sdSegment(pv, vec2(0.0, -pvR - 3.0 * s), vec2(0.0, pvR + 3.0 * s)));
        float pvD = min(pvRing, pvCross);
        bool pvHov = (pc.tHoverHandle == 8);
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
        // Ensure stem points outward from quad center
        vec2 qCenter = 0.25 * (p0 + p1 + p2 + p3);
        if (dot(outN, topMid - qCenter) < 0.0) outN = -outN;
        vec2 rotPos = topMid + outN * (22.0 * s);
        float dStem = sdSegment(frag, topMid + outN * (4.0 * s), rotPos - outN * (5.0 * s));
        color = blendOver(color, vec3(0.05), (1.0 - smoothstep(1.0 * s, 1.9 * s, dStem)) * 0.80);
        color = blendOver(color, vec3(0.96), (1.0 - smoothstep(0.4 * s, 1.0 * s, dStem)) * 0.92);
        float rotDist = length(frag - rotPos) - (5.0 * s);
        bool rotHov = (pc.tHoverHandle == 11);
        vec3 rotFill = rotHov ? vec3(0.23, 0.51, 0.96) : vec3(0.98);
        vec3 rotRim  = rotHov ? vec3(1.0) : vec3(0.08, 0.10, 0.14);
        color = blendOver(color, rotRim,  (1.0 - smoothstep(0.4 * s, 1.35 * s, rotDist)) * 0.95);
        color = blendOver(color, rotFill, (1.0 - smoothstep(-1.1 * s, -0.25 * s, rotDist)));
    }

    // Shift+Click straight-line rubber-band guide
    if (length(pc.lineGuide.zw - pc.lineGuide.xy) > 1.0) {
        float s = pc.dpr;
        float dLine = sdSegment(frag, pc.lineGuide.xy, pc.lineGuide.zw);
        float loA = 1.0 - smoothstep(1.0 * s, 1.9 * s, dLine);
        float liA = 1.0 - smoothstep(0.35 * s, 1.0 * s, dLine);
        color = blendOver(color, vec3(0.0), loA * 0.72);
        color = blendOver(color, vec3(0.95, 0.98, 1.0), liA * 0.90);
    }

    // Vector anti-aliased cursor overlay (Brush ring or Zoom magnifying glass)
    if (pc.cursorKind == 1u) {
        float d = abs(length(frag - pc.cursorPos) - max(2.0 * pc.dpr, pc.cursorRadius));
        float outerA = 1.0 - smoothstep(0.9 * pc.dpr, 1.9 * pc.dpr, d);
        float innerA = 1.0 - smoothstep(0.35 * pc.dpr, 1.05 * pc.dpr, d);
        color = blendOver(color, vec3(0.0), outerA * 0.78);
        color = blendOver(color, vec3(1.0), innerA * 0.92);
    } else if (pc.cursorKind == 2u || pc.cursorKind == 3u) {
        float s = pc.dpr;
        vec2 c = pc.cursorPos + vec2(-2.0 * s, -2.0 * s);
        float r = 7.5 * s;
        vec2 p = frag - c;

        // Handle
        float dHandle = sdSegment(p, vec2(0.72 * r, 0.72 * r), vec2(0.72 * r + 6.5 * s, 0.72 * r + 6.5 * s));
        // Lens ring
        float distC = length(p);
        float dRing = abs(distC - r);
        // Subtle lens glass fill
        if (distC < r) {
            color = blendOver(color, vec3(1.0), 0.16);
        }
        // +/- glyph
        float g = 3.2 * s;
        float dGlyph = sdSegment(p, vec2(-g, 0.0), vec2(g, 0.0));
        if (pc.cursorKind == 2u) {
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
