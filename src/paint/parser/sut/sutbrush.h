#ifndef PRISMA_PAINT_PARSER_SUT_SUTBRUSH_H
#define PRISMA_PAINT_PARSER_SUT_SUTBRUSH_H

#include "paint/brush.h"
#include "paint/parser/sut/sutfile.h"

#include <algorithm>

namespace prisma {

// A Clip Studio sub tool as this engine paints it: the values it carries, the mode the
// engine blends with, and whether the tool takes alpha away. The plan is kept so a caller
// can report where the import approximates rather than matches.
struct SutMapped {
    Brush brush;
    bool erase = false;          // the tool removes alpha instead of colouring
    const char *note = nullptr;  // the plan's note, when there is one
    // Full-resolution decoded texture image when available; otherwise thumbnail PNG bytes.
    SutRawImage textureImage;
    std::vector<uint8_t> texturePng;
};

inline SutMapped sutMapBrush(const SutBrush &in)
{
    SutMapped out;
    Brush &b = out.brush;
    b.size = in.size;
    b.hardness = in.hardness;
    b.opacity = in.opacity;
    b.flow = in.flow;
    // Automatic interval modes (1..3) derive spacing from hardness and thickness, with
    // full hardness when a bitmap tip is present; mode 0 uses the explicit interval.
    const float clampedThickness = std::clamp(in.thickness, 0.01f, 1.0f);
    if (in.intervalType == 1 || in.intervalType == 2 || in.intervalType == 3) {
        const float k = in.intervalType == 1 ? 0.12f : (in.intervalType == 3 ? 0.04f : 0.08f);
        const float h = in.tipPng.empty() ? std::clamp(in.hardness, 0.0f, 1.0f) : 1.0f;
        float autoSpacing = k * (3.5f - std::max(h, 0.2f) * 2.5f);
        if (clampedThickness < 1.0f) autoSpacing *= clampedThickness;
        b.spacing = std::clamp(autoSpacing, 0.01f, 1.0f);
    } else {
        b.spacing = in.spacing;
    }
    b.antialias = antialiasLevel(in.antialias);
    b.angle = in.angle;

    const SutCompositePlan plan = sutCompositePlan(in.composite);
    // A mode the engine has no arithmetic for leaves the brush painting normal, and the
    // note says why: that is the difference between an import that approximates and one
    // that silently drops the mode.
    b.blend = plan.kind == SutCompositePlan::Kind::Blend ? plan.mode : BlendMode::Normal;
    // NodeInputOp 12 is an eraser, and an eraser erases whatever mode the file stores -
    // the tool is what removes alpha, not the blend.
    out.erase = in.toolOp == 12 || plan.kind == SutCompositePlan::Kind::Erase;
    out.note = plan.note;

    // The texture: how the pattern is read travels with the brush, the picture itself travels
    // beside it. A brush without a pattern gets a depth of nothing, so a stale scale or turn
    // from the file cannot modulate anything.
    // The mixture: Clip Studio's three modes are the three this engine has, in the same
    // order, and the two percentages mean the same thing on both sides.
    b.colorMixing = in.useWaterColor;
    b.colorMixingMode = std::clamp(in.colorMixingMode, 0, 2);
    // Standard is the plain sRGB blend; Perceptual is the mixing space of mixspace.h and
    // the level is how bent its transfer curve is.
    b.perceptualMixing = in.mixingSpace != 0;
    b.lmsLinearity = std::clamp(in.lmsLinearity, 0, 4);
    b.amountOfPaint = std::clamp(in.mixColor, 0.0f, 1.0f);
    b.densityOfPaint = std::clamp(in.mixAlpha, 0.0f, 1.0f);
    b.colorStretch = std::clamp(in.colorStretch, 0.0f, 1.0f);
    // The pickup blur: the value, and whether the radius follows it or the dab's size.
    b.blur = std::max(0.0f, in.blur);
    b.blurLinkSize = in.blurLinkSize;

    b.textureScale = in.textureScale;
    b.textureAngle = in.textureRotate;
    b.textureDepth = in.hasTexture ? in.textureDensity : 0.0f;
    b.textureApplyPerPlot = in.textureForPlot;
    if (in.hasTexture) {
        out.textureImage = in.textureImage;
        out.texturePng = in.texturePng;
    }

    // The dab's shape: its thickness ratio and which way the squeeze runs.
    b.thickness = std::clamp(in.thickness, 0.05f, 1.0f);
    b.thicknessDirection = in.thicknessVertical ? 1 : 0;
    // A wide interval lays more paint per dab when the file asks for it.
    b.adjustDensityByGap = in.adjustFlowByInterval;
    // Tips layered by darken keep the strongest coverage instead of building up.
    b.blendTipsByDarken = in.blendPatternByDarken;
    b.flipHorizontal = in.patternReverseH == 1 ? 3
                     : in.patternReverseH == 2 ? 1
                     : in.patternReverseH == 3 ? 2
                     : 0;
    b.flipVertical = in.patternReverseV == 1 ? 3
                   : in.patternReverseV == 2 ? 1
                   : in.patternReverseV == 3 ? 2
                   : 0;
    b.patternOrder = std::clamp(in.patternOrder, 0, 4);
    b.ribbon = in.ribbon;
    // Start/end taper settings and per-property floor values.
    b.startEndType = std::clamp(in.inOutType, 0, 2);
    b.startEnabled = in.useIn;
    b.endEnabled = in.useOut;
    b.startLength = std::max(0.0f, in.inLength);
    b.endLength = std::max(0.0f, in.outLength);
    b.startRatio = std::clamp(in.inRatio / 100.0f, 0.0f, 1.0f);
    b.endRatio = std::clamp(in.outRatio / 100.0f, 0.0f, 1.0f);
    b.startEndBySpeed = in.inOutBySpeed;
    b.startEndSizeMin = std::clamp(in.inOutSizeMin, 0.0f, 1.0f);
    b.startEndFlowMin = std::clamp(in.inOutFlowMin, 0.0f, 1.0f);
    const int inOutTarget = (in.inOutSize ? 1 : 0) | (in.inOutFlow ? 2 : 0);
    b.startEndTarget = (in.useIn || in.useOut) ? inOutTarget : 0;
    // Spraying parameters.
    b.sprayingEnabled = in.useSpray;
    b.particleSize = std::max(0.5f, in.spraySize);
    b.particleSizeLinkBrush = in.spraySizeSync;
    b.particleDensity = std::clamp(in.sprayDensity, 1, 64);
    b.sprayDeviation = std::clamp((in.sprayBias + 1.0f) * 0.5f, 0.0f, 1.0f);
    b.sprayRotationEffector = in.sprayRotationEffector;
    b.sprayRotationBase = in.sprayRotation;
    b.sprayRotationRandom = in.sprayRotationRandom;
    b.particleDirectionRandom = (in.sprayRotationEffector & 0x80) != 0;
    // Watercolor edge parameters.
    b.watercolorEdge = in.useWaterEdge;
    b.watercolorRange = std::max(0.5f, in.waterEdgeRadius);
    b.watercolorOpacity = std::clamp(in.waterEdgeAlphaPower, 0.01f, 1.0f);
    b.watercolorDarkness = std::clamp(in.waterEdgeValuePower, 0.0f, 1.0f);
    b.watercolorBlur = std::max(0.0f, in.waterEdgeBlur);
    // Dual brush parameters.
    b.dualBrushEnabled = in.useDualBrush;
    b.dualBrushMode = std::clamp(in.dualCompositeMode > 0 ? in.dualCompositeMode - 1 : 0, 0, 4);
    b.dualLinkMainSize = in.dualSyncSize;
    b.dualBrushSize = std::max(1.0f, in.dualSize);
    b.dualHardness = std::clamp(in.dualHardness, 0.0f, 1.0f);
    b.dualThickness = std::clamp(in.dualThickness, 0.05f, 1.0f);
    b.dualAngle = in.dualAngle;
    b.dualSpacing = std::clamp(in.dualSpacing, 0.01f, 2.0f);
    b.dualFlow = std::clamp(in.dualFlow, 0.0f, 1.0f);
    b.adjustVelocity = in.adjustVelocity;
    return out;
}

} // namespace prisma

#endif // PRISMA_PAINT_PARSER_SUT_SUTBRUSH_H
