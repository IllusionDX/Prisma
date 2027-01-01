#ifndef PRISMA_PAINT_BRUSH_H
#define PRISMA_PAINT_BRUSH_H

#include "paint/blend.h"
#include "paint/texturemask.h"

namespace prisma {

// How the dabs of one stroke reach the layer.
//
// BuildUp composites every dab as it is stamped, so paint builds where dabs
// overlap - the way Clip Studio, Photoshop and Krita's build-up mode behave, and
// the only way a blend mode can mean anything mid-stroke (a multiply applied twice
// is not a multiply applied once at twice the alpha).
//
// Wash accumulates the stroke into a mask first and composites it once, which is
// what caps a stroke at its opacity however many times the hand passes over the
// same place. Krita calls it wash; it is the exception, not the norm.
enum class StrokeAccumulation {
    BuildUp,
    Wash,
};

// A round brush. Sizes are in image pixels; pressures and alphas are 0..1.
struct Brush {
    float size = 24.0f;        // diameter at full pressure
    float hardness = 1.0f;     // 0 = soft falloff, 1 = hard edge (a pen tip)
    float opacity = 1.0f;      // ceiling for the whole stroke
    float flow = 1.0f;         // how much each dab deposits, under that ceiling
    float spacing = 0.15f;     // stamp interval as a fraction of the radius
    int antialias = 2;         // rim smoothing, indexed into kAntialiasBands
    StrokeAccumulation accumulation = StrokeAccumulation::BuildUp;
    // Blend the brush tips by darken: a pixel keeps the strongest coverage any tip gave
    // it instead of the tips building up over each other (the stroke then accumulates in
    // its mask and is committed once, its coverage the maximum of the dabs).
    bool blendTipsByDarken = false;
    // How the paint meets what is under it: the brush's own blend mode, which is what a
    // .sut carries and what decides whether a Multiply dab multiplies.
    BlendMode blend = BlendMode::Normal;
    // The tip's own turn, in turns of a circle: the base rotation of a flat tip, and what
    // an Angle curve adds to it (its output is the turn itself, so a curve on the random
    // sensor makes a bristle and one on direction follows the stroke).
    float angle = 0.0f;
    // How far a dab may land from the stroke, as a fraction of its radius: the position
    // scatter. An Angle-less Scatter curve multiplies it, so a curve on the random sensor
    // spreads a line the way a spray does.
    float scatter = 0.0f;
    // The span of the random per-dab turn, in turns of a circle, centred on zero: the
    // tip's own jitter when the brush spins randomly.
    float rotationRandom = 0.0f;
    // The pattern the deposit is modulated by, and how it is read: `textureScale` is image
    // pixels per texel, `textureAngle` turns it (in turns of a circle) and `textureDepth` is
    // how much of the pattern the coverage takes - zero is a brush with no texture at all.
    TextureMask texture;
    float textureScale = 1.0f;
    float textureAngle = 0.0f;
    float textureDepth = 0.0f;
    float textureBrightness = 0.0f;
    float textureContrast = 0.0f;
    bool textureEmphasizeDensity = false;
    TextureBlendMode textureMode = TextureBlendMode::Multiply;
    bool textureApplyPerPlot = false;
    // The texture's levels were flipped for an inverted pattern (the density that the
    // brightness leans against is the darkness of the texel), and the pattern's mean level,
    // the pivot an emphasized density scales about.
    bool textureInvert = false;
    float textureAverage = 0.0f;

    // Brush size & tip geometry (CSP Classic options)
    bool atLeastOnePixel = false;
    float thickness = 1.0f;        // 0.05..1.0 aspect ratio (1.0 = round)
    int thicknessDirection = 0;    // 0 = horizontal squeeze, 1 = vertical squeeze
    int flipHorizontal = 0;        // 0 = Off, 1 = Random, 2 = Alternate, 3 = Always
    int flipVertical = 0;          // 0 = Off, 1 = Random, 2 = Alternate, 3 = Always
    int patternOrder = 0;          // 0 = Repeat, 1 = Reverse, 2 = NoRepeat, 3 = Random, 4 = Once
    bool ribbon = false;           // Continuous tip-length spacing aligned with stroke tangent
    bool adjustDensityByGap = false;

    // Color Jitter (per-dab and per-stroke HSL + sub-color mixing)
    bool colorJitterPerDab = false;
    float jitterHue = 0.0f;        // 0..1 (+/- 180 deg)
    float jitterSaturation = 0.0f; // 0..1
    float jitterLuminosity = 0.0f; // 0..1
    float jitterSubColor = 0.0f;   // 0..1 mix with secondary color
    bool colorJitterPerStroke = false;
    float strokeJitterHue = 0.0f;
    float strokeJitterSaturation = 0.0f;
    float strokeJitterLuminosity = 0.0f;
    float strokeJitterSubColor = 0.0f;

    // Starting & Ending progressive stroke envelope
    int startEndTarget = 0;        // bitmask: 1 = Size, 2 = Flow, 3 = Size & Flow
    int startEndType = 0;          // 0 = Length (px), 1 = Ratio (fraction of stroke), 2 = Fade
    bool startEnabled = false;
    float startLength = 40.0f;     // pixels (when startEndType == 0)
    float startRatio = 0.0f;       // 0..1 fraction of total length (when startEndType == 1)
    bool endEnabled = false;
    float endLength = 40.0f;       // pixels (when startEndType == 0)
    float endRatio = 0.0f;         // 0..1 fraction of total length (when startEndType == 1)
    bool startEndBySpeed = false;  // cap taper distance by pointer-sample count
    float startEndSizeMin = 0.0f;  // 0..1 minimum size factor at stroke ends
    float startEndFlowMin = 0.0f;  // 0..1 minimum flow factor at stroke ends

    // Ink -> Color Mixing (wet paint pickup & the perceptual mixing space)
    bool colorMixing = false;
    int colorMixingMode = 0;       // 0 = Blend, 1 = Running color, 2 = Smear
    float amountOfPaint = 0.75f;   // 0..1 foreground paint load
    float densityOfPaint = 0.50f;  // 0..1 mixed dab opacity
    float colorStretch = 0.35f;    // 0..1 pickup carry distance
    bool perceptualMixing = true;  // true = the mixing space, false = plain sRGB
    int lmsLinearity = 0;          // 0..4 strength of the space's transfer curve
    float blur = 0.0f;             // pickup blur radius in px when blurLinkSize
    bool blurLinkSize = false;     // true = the blur value, false = 0.3 of the dab size

    // Spraying Effect (multi-particle spray per step)
    bool sprayingEnabled = false;
    float particleSize = 8.0f;     // px diameter of each sprayed particle
    bool particleSizeLinkBrush = false;
    int particleDensity = 3;       // 1..12 particles per step
    float sprayDeviation = 0.5f;   // 0..1 radial bias (-1..+1 mapped as 2*dev - 1; 0.5 = uniform disk)
    bool particleDirectionRandom = true;
    int sprayRotationEffector = 0; // bit 0x01 enable, 0x40 stroke dir, 0x80 random, 0x100 radial
    float sprayRotationBase = 0.0f;   // turns (0..1)
    float sprayRotationRandom = 0.0f; // turns (0..1)

    // Watercolor Edge (wet pigment rim halo)
    bool watercolorEdge = false;
    float watercolorRange = 3.0f;  // px edge band radius
    float watercolorOpacity = 0.55f;
    float watercolorDarkness = 0.45f;
    float watercolorBlur = 0.0f;

    // 2 - Brush shape (Dual Brush)
    bool dualBrushEnabled = false;
    int dualBrushMode = 0;         // 0=Multiply, 1=Darken, 2=Subtract, 3=Height, 4=Overlay
    float dualBrushSize = 24.0f;
    bool dualLinkMainSize = true;
    float dualHardness = 0.8f;
    float dualThickness = 1.0f;
    float dualAngle = 0.0f;        // turns (0..1)
    float dualSpacing = 0.25f;
    float dualScatter = 0.0f;
    float dualFlow = 1.0f;

    // Block 3: Erase & Anti-overflow & Correction extras
    bool eraseAllLayers = false;
    bool antiOverflow = false;
    int antiOverflowTolerance = 32;
    bool sharpAngles = false;
    bool postCorrection = false;
    int postCorrectionStrength = 2;
    bool adjustVelocity = true;    // true = timed sliding-window speed; false = untimed distance

    // The pattern as the engines hand it to the stamp loop; `depthScale` is what a dab's
    // dynamics made of the depth and `strength` the dab's own flow.
    DabTexture dabTexture(float depthScale = 1.0f, float strength = 1.0f) const {
        float depth = textureDepth * depthScale;
        if (depth < 0.0f) depth = 0.0f;
        if (depth > 1.0f) depth = 1.0f;
        DabTexture out{};
        out.mask = depth > 0.0f && texture.valid() ? &texture : nullptr;
        out.scale = textureScale;
        out.angle = textureAngle;
        out.depth = depth;
        out.brightness = textureBrightness;
        out.contrast = textureContrast;
        out.emphasizeDensity = textureEmphasizeDensity;
        out.mode = textureMode;
        out.applyPerPlot = textureApplyPerPlot;
        out.strength = strength < 0.0f ? 0.0f : (strength > 1.0f ? 1.0f : strength);
        out.average = textureAverage;
        out.inverted = textureInvert;
        out.buildRemap();
        return out;
    }
};

// Edge antialiasing, as a band in image pixels along the rim of a dab. Keeping
// it in pixels rather than a fraction of the radius is what lets a big brush
// stay crisp. None is the pixel-art setting.
inline constexpr int kAntialiasCount = 4;
inline constexpr float kAntialiasBands[kAntialiasCount] = {0.0f, 1.5f, 2.5f, 3.5f};

inline int antialiasLevel(int level) {
    return level < 0 ? 0 : (level >= kAntialiasCount ? kAntialiasCount - 1 : level);
}
inline float antialiasBand(int level) { return kAntialiasBands[antialiasLevel(level)]; }

// The AA band of a dab: the class band cut to the dab itself, and none for a soft brush
// whose edge spans more than 25 px (the profile is the edge). The radius arrives already
// scaled by the soft-brush size scale (1.5 - hardness / 2).
inline float dabAntialias(float radius, float hardness, int antialiasClass) {
    if (hardness < 0.99999999f) {
        const float base = radius / (1.5f - 0.5f * hardness);
        if (base > 3.0f && (1.0f - hardness) * base > 25.0f) return 0.0f;
    }
    const float band = antialiasBand(antialiasClass);
    return band < radius ? band : (radius > 0.0f ? radius : 0.0f);
}

// Coverage of a point `dist` pixels from the stamp center, 0..1.
float brushCoverage(float dist, float radius, float hardness, float antialias = 0.0f);

// The hardness profile of a dab at a normalised radius `dn` (0 at the centre, 1 at the
// rim): full coverage inside hardness * 1.3 - 0.3, then two quadratic joins down to
// nothing. The same law the hardness plane and the plot's hardness effect sample.
float hardnessProfile(float hardness, float dn);

// One dab's coverage curve with its constants worked out once. The hardness profile is
// full coverage inside the hardness radius (profile = hardness * 1.3 - 0.3 of the dab,
// the same law the hardness table samples), then two quadratic joins down to nothing at
// the rim; the AA class lays a linear band at the rim whose width the radius caps.
struct BrushDab {
    float radius = 0.0f;
    float invRadius = 0.0f;
    float profile = 1.0f;   // full coverage up to this fraction of the radius
    float invSpan = 0.0f;   // 1 / (1 - profile)
    float join = 1.0f;      // the fraction where the two joins meet
    float aaBand = 0.0f;    // the linear rim band in pixels (0 = none)
    bool soft = false;      // the hardness profile is in play (hardness < 1)

    float coverage(float dist2) const;
    // The hardness profile alone at a normalised distance (no rim band): 1 inside the
    // profile, the two quadratic joins out to 1, 0 beyond the radius.
    float profileAt(float dn) const;
};

BrushDab makeBrushDab(float radius, float hardness, float antialias);

} // namespace prisma

#endif // PRISMA_PAINT_BRUSH_H
