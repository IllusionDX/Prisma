#ifndef PRISMA_PAINT_DAB_H
#define PRISMA_PAINT_DAB_H

namespace prisma {

// One settled dab: the neutral contract between the stroke and a brush engine.
// Position, size and density are already resolved from pressure and dynamics, so
// an engine only decides what the dab deposits. Plain data with no allocation,
// because a stroke walks thousands of these.
//
// The color is not here: it belongs to the stroke and is applied when the whole
// mask is committed, which is what keeps a stroke's alpha uniform. An engine
// that mixes with the canvas will need its own color field, and that arrives
// with the first such engine.
struct Dab {
    float x = 0.0f;         // image pixels
    float y = 0.0f;
    float radius = 0.0f;    // image pixels, the tip's half size
    float flow = 0.0f;      // 0..1, how much this dab deposits
    float angle = 0.0f;     // radians; reserved for tips that turn
    float aspect = 1.0f;    // 0.05..1.0 thickness ratio (1.0 = round)
    bool flipH = false;
    bool flipV = false;
    // How much of the texture's depth this dab takes, shaped by the dynamics: 1 is the
    // brush's own depth.
    float textureDepth = 1.0f;
    // Tip index inside StrokeContext::tips (-1 uses the default single tip).
    int tipIndex = -1;
};

// One sample of a stroke as the hand reported it, after the stabilizer. An engine
// that spaces and sizes its own dabs - MyPaint, a bristle - is fed these instead
// of resolved dabs, because a Dab would already have made the decisions it wants
// to make for itself.
struct StrokeSample {
    float x = 0.0f, y = 0.0f;            // image pixels
    float pressure = 1.0f;               // 0..1
    float xTilt = 0.0f, yTilt = 0.0f;    // -1..1; zero when the device has no tilt
    float dtime = 0.0f;                  // milliseconds since the last sample
};

} // namespace prisma

#endif // PRISMA_PAINT_DAB_H
