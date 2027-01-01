#ifndef PRISMA_PAINT_PARSER_SUT_SUTFILE_H
#define PRISMA_PAINT_PARSER_SUT_SUTFILE_H

#include "paint/dynamics.h"
#include "paint/parser/sut/sutcomposite.h"

#include <cstdint>
#include <string>
#include <vector>

namespace prisma {

// A Clip Studio Paint brush (.sut), read into the shapes this program paints with: the
// parameters that map onto the brush as it is today, the dynamics of the inputs that
// have a sensor here, and the tip.
//
// The file is a plain SQLite database - a table per idea, one column per parameter - and
// every dynamic is a binary record in a column of its own. What the format carries and
// this program has no engine for (the water mixing, the spray, the dual brush, the
// stress and the ribbon) is left out rather than approximated.
struct SutRawImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba; // straight RGBA8888, width * height * 4

    bool valid() const {
        return width > 0 && height > 0 &&
               rgba.size() == size_t(width) * size_t(height) * 4u;
    }
};

struct SutBrush {
    std::string name;
    // The sub tool's kind, as Node.NodeInputOp writes it: 10 is a pen or a light brush,
    // 11 a brush with body, 12 an eraser. Manager.ToolType reads 0 whatever the brush is,
    // so this is the one that says what kind of tool the file came from.
    int toolOp = 10;
    float size = 24.0f;       // BrushSize, in pixels
    float hardness = 1.0f;    // BrushHardness, 0..100 over 100
    float opacity = 1.0f;     // Opacity, 0..100 over 100 (the file allows 500; clamps)
    // BrushFlow: how much each dab deposits, under that ceiling. Clip Studio keeps the
    // two apart, and a brush with a flow of 50 has to paint at half the deposit.
    float flow = 1.0f;
    // BrushAutoIntervalType: the panel's automatic-spacing selector. What spaces the dabs
    // is BrushInterval (measured: the type does not predict the interval), so this is
    // carried for diagnostics only.
    int intervalType = 0;
    // Physical-to-pixel unit conversion: 0=px, 1=cm, 2=mm, 3=in, 4=pc, 5=pt.
    int sizeUnit = 0;
    float spacing = 0.15f;    // BrushInterval, percent of the size over 100
    int antialias = 2;        // AntiAlias, 0..3: the same four levels this program has
    // BrushRotation, in turns of a circle: the tip's own base rotation.
    float angle = 0.0f;
    // The tip's spin: BrushRotationEffector is the flag word that says what turns it (0x01
    // the base angle, 0x40 the stroke's direction, 0x80 a random turn) and
    // BrushRotationRandomScale (percent) is the span that turn covers, centred on zero.
    int rotationEffector = 0;
    float rotationRandomScale = 0.0f;   // 0..1 turns
    // BrushThickness: the dab's thickness ratio, percent of its size, and whether the
    // squeeze runs vertically (BrushVerticalThicknes).
    float thickness = 1.0f;
    bool thicknessVertical = false;
    int compositeMode = 0;    // CompositeMode, as the file writes it
    // The same value, typed: what the mode is called and what this program can do about
    // it is sutCompositePlan(). One numbering for every tool - an eraser may store any
    // of the modes and NodeInputOp is what says it erases.
    SutComposite composite = SutComposite::Normal;
    bool compositeKnown = true; // false when the file carries a mode past Divide
    // Stroke start/end taper parameters and per-property target minimums.
    bool useIn = false;
    bool useOut = false;
    float inLength = 0.0f;
    float inRatio = 0.0f;
    float outLength = 0.0f;
    float outRatio = 0.0f;
    int inOutType = 0;         // 0 = length (px), 1 = ratio (%), 2 = fade
    bool inOutBySpeed = false; // cap taper span by pointer-sample count
    bool inOutSize = false;
    float inOutSizeMin = 0.0f; // 0..1 minimum size factor at stroke ends
    bool inOutFlow = false;
    float inOutFlowMin = 0.0f; // 0..1 minimum flow factor at stroke ends
    // Ink -> Color mixing, the watercolor model: whether the brush mixes with what is on the
    // layer at all, which of the three modes it mixes in, how much of the drawing color the
    // mixture keeps (BrushMixColor), how opaque that mixture is (BrushMixAlpha), and how far
    // the picked color is dragged (BrushMixColorExtension). `blur` is Clip Studio's own blur
    // of the picked color, which this engine has no counterpart for: carried for the record.
    bool useWaterColor = false;
    int colorMixingMode = 0;    // BrushWaterColor: 0 Blend, 1 Running color, 2 Smear
    int mixingSpace = 0;        // BrushColorMixingMode: 0 Standard, 1 Perceptual
    int lmsLinearity = 0;       // BrushLMSLinearity: brightness correction, 0 (off) .. 4
    float mixColor = 0.75f;     // BrushMixColor, 0..1: the share of the drawing color
    float mixAlpha = 0.50f;     // BrushMixAlpha, 0..1: how opaque the mixture is
    float colorStretch = 0.0f;  // BrushMixColorExtension, 0..1: how far color is dragged
    float blur = 0.0f;          // BrushBlur, as the file writes it
    int blurUnit = 0;           // BrushBlurUnit: 0 is the automatic (brush-sized) blur
    bool blurLinkSize = false;  // BrushBlurLinkSize
    // What shapes the size and the deposit: one curve per active input, its values already
    // brought into this program's scale (the file's minimums and maximums applied).
    Dynamics dynamics;
    // The tips: full-resolution layer images and embedded thumbnail PNGs. `tipImage`/`tipPng`
    // hold the first tip for single-tip callers; `tipImages`/`tipPngs` hold all tips in order.
    bool usePatternImage = true;
    int patternOrder = 0;         // 0=Repeat, 1=Reverse, 2=NoRepeat, 3=Random, 4=Once
    int patternReverseH = 0;      // 0=Off, 1=Always, 2=Random, 3=Alternate
    int patternReverseV = 0;      // 0=Off, 1=Always, 2=Random, 3=Alternate
    bool ribbon = false;
    SutRawImage tipImage;
    std::vector<uint8_t> tipPng;
    std::vector<SutRawImage> tipImages;
    std::vector<std::vector<uint8_t>> tipPngs;
    // The texture: the pattern the deposit is modulated by. `TextureImage` is a reference to a
    // material, not the pixels, so `hasTexture` says whether the brush has one at all - the
    // numbers beside it are the panel's defaults even for a brush with no pattern.
    // `textureImage` carries the full-resolution decoded layer; `texturePng` holds the
    // embedded thumbnail fallback.
    bool hasTexture = false;
    SutRawImage textureImage;
    std::vector<uint8_t> texturePng;
    float textureScale = 1.0f;      // image pixels per texel, from TextureScale2 percent
    float textureRotate = 0.0f;     // turns of a circle, from TextureRotate degrees
    float textureDensity = 0.0f;    // 0..1: how much of the deposit the pattern takes
    int textureComposite = 0;       // TextureCompositeMode, as the file writes it
    int textureBrightness = 0;
    int textureContrast = 0;
    // TextureForPlot: the pattern is read from each dab's own centre instead of the canvas.
    bool textureForPlot = false;
    // TextureReverseDensity: the pattern's density is inverted. TextureStressDensity: the
    // density is emphasized about the pattern's own mean.
    bool textureInvert = false;
    bool textureEmphasize = false;
    // BrushAdjustFlowByInterval: the flow follows the dab interval (a wide interval lays
    // more paint per dab).
    bool adjustFlowByInterval = false;
    // FlickerReduction: stabilizer strength (values above 15 are preserved).
    int flickerReduction = 0;
    bool flickerReductionBySpeed = false;
    int flickerReductionBySpeedType = 0;
    // Stickness: an extra stabilizer term, added to the level as
    // stickness * FlickerReduction / 1000 for the tools that read it.
    int stickness = 0;
    // BrushAdjustVelocity: true uses a timed sliding-window speed estimate; false uses
    // raw per-sample distance.
    bool adjustVelocity = true;
    // BrushBlendPatternByDarken: the brush tips layer by darken - a pixel keeps the
    // strongest coverage a tip gave it instead of the tips building up.
    bool blendPatternByDarken = false;
    // Per-dab and per-stroke HSV/sub-color jitter gated by their enable flags.
    bool changePatternColor = false;
    float hueChange = 0.0f;        // 0..1 fraction of 180 deg span
    float saturationChange = 0.0f; // 0..1
    float valueChange = 0.0f;      // 0..1
    float subColorMix = 0.0f;      // 0..1
    bool changeStrokeColor = false;
    float strokeHueChange = 0.0f;
    float strokeSaturationChange = 0.0f;
    float strokeValueChange = 0.0f;
    float strokeSubColorMix = 0.0f;
    // Spraying parameters and spray-particle rotation flags.
    bool useSpray = false;
    float spraySize = 8.0f;
    bool spraySizeSync = false;
    int sprayDensity = 5;
    float sprayBias = 0.0f; // -1..1
    float sprayRotation = 0.0f; // 0..1 turns
    int sprayRotationEffector = 0;
    float sprayRotationRandom = 0.0f; // 0..1 turns
    // Watercolor edge parameters.
    bool useWaterEdge = false;
    float waterEdgeRadius = 3.0f;
    float waterEdgeAlphaPower = 0.2f;
    float waterEdgeValuePower = 0.0f;
    float waterEdgeBlur = 0.0f;
    // Dual brush parameters.
    bool useDualBrush = false;
    int dualCompositeMode = 1;
    bool dualSyncSize = false;
    float dualSize = 30.0f;
    float dualHardness = 1.0f;
    float dualThickness = 1.0f;
    float dualAngle = 0.0f;
    float dualSpacing = 0.1f;
    float dualFlow = 1.0f;
};

// Converts a physical length value into pixels using the unit code:
// 0=px, 1=cm, 2=mm, 3=in, 4=pc, 5=pt.
inline float sutUnitToPixels(float value, int unit, float dpi = 96.0f)
{
    static constexpr double kUnitDivisor[6] = {1.0, 2.54, 25.4, 1.0, 6.0, 72.0};
    if (unit <= 0 || unit >= 6) return value;
    return float((double(value) * double(dpi)) / kUnitDivisor[unit]);
}

// Reads one. False, with a reason in `error`, when the file is not a brush this reader
// knows: not a database, no variant to read, or no parameter table at all.
bool readSutFile(const std::string &path, SutBrush &out, std::string &error);

} // namespace prisma

#endif // PRISMA_PAINT_PARSER_SUT_SUTFILE_H
