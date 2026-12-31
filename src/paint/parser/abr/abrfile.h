#ifndef PRISMA_PAINT_PARSER_ABR_ABRFILE_H
#define PRISMA_PAINT_PARSER_ABR_ABRFILE_H

#include "paint/tipmask.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace prisma {

// The control a dynamic hangs off, as Photoshop numbers it. The set differs a
// little per dynamic (size and angle alone gain the direction entries), so an
// index this file does not name reads Unknown rather than a wrong control.
enum class AbrControl {
    Off,
    Fade,
    Pressure,
    Tilt,
    StylusWheel,
    Rotation,
    InitialDirection,
    Direction,
    Unknown,
};

// One `brVr` block: what drives a dynamic, how far a fade runs, and its jitter.
struct AbrDynamic {
    std::optional<AbrControl> control;
    std::optional<int> fadeSteps;
    std::optional<double> jitterPct;
};

// The tip a computed brush draws: Photoshop keeps its geometry, not a bitmap.
struct AbrComputedTip {
    std::optional<double> diameterPx;
    std::optional<double> hardnessPct;
    std::optional<double> angleDeg;
    std::optional<double> roundnessPct;
};

// The second tip of a dual brush, and the scatter that spreads it.
struct AbrDualBrush {
    std::optional<std::string> uuid;         // its sampled tip, when it has one
    std::optional<AbrComputedTip> computed;  // its shape, when it is procedural
    std::optional<double> spacingPct;
    std::optional<double> diameterPx;
    std::optional<double> angleDeg;          // static, for a sampled tip
    std::optional<double> roundnessPct;
    std::optional<bool> tipFlipX;
    std::optional<bool> tipFlipY;
    bool useScatter = false;
    std::optional<double> scatterCount;
    std::optional<bool> scatterBothAxes;
    AbrDynamic scatter;
    AbrDynamic count;
    std::optional<double> scatterSpacingPct;
    std::optional<std::string> blendMode;
    std::optional<bool> flip;
};

// Everything a Photoshop preset says besides its name and its tip: the class of
// its tip, the panels that gate the rest, and one block per dynamic. It is read as
// it comes, without applying the gates, so a consumer that wants an off panel's
// values still finds them.
struct AbrDescriptor {
    std::optional<std::string> tipClass;     // sampledBrush, computedBrush, dBrush, dTips
    std::optional<int> shapeTip;             // the `Shp ` index, for a dynamic tip
    std::optional<double> diameterPx;
    std::optional<double> spacingPct;
    std::optional<AbrComputedTip> computed;  // present when the tip is procedural
    std::optional<double> tipAngleDeg;       // static, for a sampled tip
    std::optional<double> tipRoundnessPct;
    std::optional<bool> tipFlipX;
    std::optional<bool> tipFlipY;

    bool useTipDynamics = false;
    bool useScatter = false;
    bool usePaintDynamics = false;
    bool useTexture = false;
    bool useColorDynamics = false;
    bool useBrushPose = false;
    bool brushProjection = false;

    AbrDynamic size;
    AbrDynamic angle;
    AbrDynamic roundness;
    std::optional<double> minimumDiameterPct;
    std::optional<double> minimumRoundnessPct;
    std::optional<bool> flipXJitter;
    std::optional<bool> flipYJitter;

    AbrDynamic scatter;
    AbrDynamic count;
    std::optional<double> scatterCount;
    std::optional<bool> scatterBothAxes;

    AbrDynamic opacity;
    AbrDynamic flow;
    AbrDynamic wetness;
    AbrDynamic mix;

    std::optional<std::string> texturePatternId;
    std::optional<std::string> texturePatternName;
    std::optional<double> textureDepthPct;
    std::optional<double> textureMinimumDepthPct;
    std::optional<double> textureScalePct;
    std::optional<bool> textureInvert;
    std::optional<bool> textureEachTip;
    std::optional<std::string> textureBlendMode;
    AbrDynamic textureDepth;
    std::optional<int> textureBrightness;
    std::optional<int> textureContrast;

    AbrDynamic colorForegroundBackground;
    std::optional<double> colorHueJitterPct;
    std::optional<double> colorSaturationJitterPct;
    std::optional<double> colorBrightnessJitterPct;
    std::optional<double> colorPurityPct;
    std::optional<bool> colorDynamicsPerTip;

    bool wetEdges = false;
    bool noise = false;
    bool buildup = false;

    bool useDualBrush = false;
    AbrDualBrush dual;
};

// A tip a Photoshop brush file holds, with the name of the preset that stamps it
// and all the preset said besides.
struct AbrTip {
    std::string name;         // the preset's name, empty when the file names none
    TipMask shape;            // the shape the engine stamps
    AbrDescriptor descriptor;
};

// Reads the sampled tips of a Photoshop brush file (.abr), each paired with the
// name, and the dynamics, of the preset that uses it. The 8BIM block layout
// Photoshop CS and later writes is read (versions 6, 7, 9 and 10); the older 1/2
// entry stream is not. False when the bytes are not a brush file this knows, or
// hold no tip.
bool readPhotoshopBrush(const uint8_t *data, size_t size, std::vector<AbrTip> &out);

} // namespace prisma

#endif // PRISMA_PAINT_PARSER_ABR_ABRFILE_H
