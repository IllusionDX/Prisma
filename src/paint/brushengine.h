#ifndef PRISMA_PAINT_BRUSHENGINE_H
#define PRISMA_PAINT_BRUSHENGINE_H

#include "paint/brush.h"
#include "paint/dab.h"
#include "paint/intrect.h"
#include "paint/tipmask.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace prisma {

class BrushRasterBackend;
class Document;
class StrokeMask;
class StrokeTarget;

// The engine a preset with no engine id means, and where its name is written
// once. Header-only, so the preset store can name the default without linking
// the engine in.
inline constexpr const char *kDefaultEngineId = "prisma.classic";

// What an engine is handed at the start of a stroke: the document it paints into
// when it reads the canvas for itself, the mask it fills when it stamps dabs, and
// the brush whose shape it uses. An engine reads the parts it needs.
struct StrokeContext {
    StrokeTarget &target;
    StrokeMask &mask;
    const Brush &brush;
    // The stroke itself: the color the interface chose, whether it erases, and
    // the inks a document with an ink profile separated it into. A dab engine
    // reads none of these, because the document applies them when it commits the
    // mask; an engine that paints for itself needs them.
    uint32_t color = 0xFF000000u;
    bool erase = false;
    const float *inks = nullptr;
    // The tip the stroke stamps, when the engine has a bitmap one: the shape the dab
    // takes is the tip's own. Null is the engine's own default tip.
    const TipMask *tip = nullptr;
    // Optional ordered array of bitmap tips for multi-tip pattern brushes.
    const std::vector<TipMask> *tips = nullptr;
    // Interchangeable deterministic raster backend (Scalar / AVX2 / OpenGL Compute).
    // Null falls back to StrokeMask's built-in scalar stamp.
    BrushRasterBackend *raster = nullptr;
};

// A brush engine paints one stroke. The shared pipeline (spline, stabilizer,
// pressure, taper, dynamics) is the painter's; an engine is only what turns the
// stroke into marks, in one of two ways:
//
//  - a dab engine is handed a resolved Dab per stamp and leaves coverage in the
//    mask, which the document commits once at the end;
//  - an engine that spaces and sizes its own dabs - MyPaint, a bristle - says
//    needsSamples() and is handed the stroke's samples instead, then paints the
//    document for itself and owns its own commit.
//
// One engine serves a whole stroke, so it may keep state for the length of it.
class BrushEngine {
public:
    virtual ~BrushEngine() = default;

    // The stable id a preset names it by. Ids are dotted by origin, so two
    // engines from different programs cannot collide.
    virtual const char *id() const = 0;

    virtual void begin(const StrokeContext &context) = 0;

    // Whether the engine wants the finished samples of the stroke instead of
    // resolved dabs.
    virtual bool needsSamples() const { return false; }

    // The engine's own settings, as its native file carries them - a MyPaint
    // engine takes a .myb's JSON. An engine with nothing of its own ignores it.
    virtual void setSettings(const std::string &settings) { (void)settings; }

    // One sample of the stroke, only for an engine that asked for samples.
    virtual void sample(const StrokeSample &sample) { (void)sample; }

    // Deposits one dab, only for an engine that stamps them. Returns the rect it
    // changed, empty when it left nothing, so the caller can mark the tiles dirty.
    virtual IntRect dab(const Dab &dab) { (void)dab; return {}; }

    // Deposits a batch of resolved dabs into the stroke mask in one call so SIMD
    // tile-binned and GPU Compute Shader backends can execute a single dispatch.
    virtual IntRect dabBatch(const Dab *dabs, size_t count) {
        IntRect dirty;
        if (!dabs) return dirty;
        for (size_t i = 0; i < count; ++i)
            dirty.merge(dab(dabs[i]));
        return dirty;
    }

    // Ends the stroke. A sampling engine commits here; a dab engine's mask is
    // committed by the painter. Nothing survives a following begin that does not
    // reset it.
    virtual void end() = 0;
};

// The built-in engines register themselves here, so an engine that lives in its
// own translation unit comes in exactly when that unit is linked, and an engine
// that is not built leaves the program with the classic one and no error. The
// ids are dotted by origin ("prisma.classic" today, "mypaint", "krita.*"
// later), which is what lets similar engines coexist without renaming one.
class EngineRegistry {
public:
    using Factory = std::unique_ptr<BrushEngine> (*)();

    // Called from an engine's own file-scope registration. An id that is already
    // there is left alone: ids never change once a preset can name one.
    static void add(const char *id, Factory factory);

    // The engine a preset with no engine id means.
    static const char *defaultId() { return kDefaultEngineId; }

    // Builds the engine `id` names, or the default one when `id` is unknown, so a
    // preset from a build that knew a newer engine still paints something.
    static std::unique_ptr<BrushEngine> create(const std::string &id);

    static bool known(const std::string &id);

    // Whether the engine `id` names paints the document itself instead of leaving coverage in
    // a mask. Such an engine reads and writes the document as it goes and can only run where
    // the document is; the answer is what tells the canvas which strokes it may hand to a
    // worker. Cached: it is asked once per stroke, and building an engine is not free.
    static bool needsSamples(const std::string &id);
};

} // namespace prisma

#endif // PRISMA_PAINT_BRUSHENGINE_H
