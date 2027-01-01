#ifndef PRISMA_PAINT_PAINTER_H
#define PRISMA_PAINT_PAINTER_H

#include "paint/brush.h"
#include "paint/brushengine.h"
#include "paint/document.h"
#include "paint/dynamics.h"
#include "paint/penfilter.h"
#include "paint/raster/rasterbackend.h"
#include "paint/stroke.h"
#include "paint/strokemask.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace prisma {

// Paints one continuous stroke onto a document: pressure response, stamp
// spacing and the stroke mask that keeps a stroke's alpha uniform. Free of any
// window or UI code, so the whole painting path is testable headlessly.
class Painter {
public:
    Brush brush;
    // Manga Studio's Correction settings. The stabilizer and taper use its
    // slider scales, and `adjustBySpeed` is its second checkbox: the smoothing
    // eases off as the hand speeds up instead of dragging the whole stroke.
    int stabilizer = 0;            // 0..15
    int taper = 0;                 // 0, 2, 4, 6 or 8
    bool adjustBySpeed = false;
    // The engine the stroke is painted with, by id. The preset picks it, and an
    // id no engine answers to falls back to the default in the registry.
    std::string engineId = kDefaultEngineId;
    // Interchangeable deterministic raster backend for dab coverage stamping
    // (Auto hybrid GPU+AVX2, Scalar reference, AVX2 SIMD, or OpenGL 4.6 Compute).
    RasterBackendKind rasterBackend = RasterBackendKind::Auto;
    void setRasterBackend(RasterBackendKind kind);
    RasterBackendKind activeRasterBackendKind();
    std::string activeRasterDeviceName();
    RasterStats rasterStats() const;
    // How the walk bends between the points the hand reported, which is what a sudden move
    // and uneven spacing show up as.
    SplineKind spline = SplineKind::Centripetal;
    // The sensors the preset shapes size and density with. Empty is no shaping,
    // which leaves the brush's own pressure response in charge.
    Dynamics dynamics;
    // The active engine's own settings, as its native file carries them: a MyPaint
    // preset hands it a .myb's JSON, the classic engine has nothing of its own.
    std::string engineSettings;
    // The tip the stroke stamps, when the preset wears a bitmap one. Empty is the
    // engine's own round stamp. `tips` holds all ordered pattern tips for multi-tip brushes.
    TipMask tip;
    std::vector<TipMask> tips;
    // Secondary bitmap tip for 2 - Brush shape (Dual Brush).
    TipMask dualTip;
    // Secondary (background) color used by Color Jitter's "Blend with sub color".
    uint32_t subColor = 0xFFFFFFFFu;
    // Called for every point the stroke hands an engine, so a run can be told apart from
    // what the run was meant to be - the walk's own points, not the hand's samples.
    std::function<void(float, float, float, float)> traceSample;

    // The paint this stroke has deposited on a pixel and not reached the layer with, in
    // mask units (0..255): the fraction a build-up stroke carries between dabs.
    float pendingDeposit(int x, int y) const {
        const TileGrid<1, float>::Tile* t = deposit_.tile(tileOf(x), tileOf(y));
        return t ? t->data()[TileGrid<1, float>::tileOffset(x, y)] : 0.0f;
    }
    bool active() const { return active_; }
    bool painted() const;
    // Whether the engine this stroke paints with takes the stroke's samples rather than
    // resolved dabs, which is what says the walk is the engine's or the painter's.
    bool engineNeedsSamples() const { return engine_ != nullptr && engine_->needsSamples(); }
    // The arc an engine that spaces its own dabs is handed a point every, from the brush's
    // own scale.
    float sampleStep() const;
    // The pen is up but the correction is still running the point out, so the
    // caller should keep feeding it the pen's motion.
    bool releasing() const { return filter_.releasing(); }

    // `erase` removes alpha instead of adding color. `time` is milliseconds,
    // only used to keep an averaging window from spanning a pause.
    // `inks` is the color already separated, when the caller has it: a document with an ink
    // profile says what inks the color means, and then the stroke lands those rather than the
    // ones the plain separation would give. Null means the document separates for itself.
    void begin(StrokeTarget& target, float x, float y, float pressure, uint32_t color, bool erase,
               float time = 0.0f, const float* inks = nullptr);
    // A sample from the pen, whether the tip is down or still in range after it
    // came up: the release keeps following the latter until it runs out.
    void move(float x, float y, float pressure, float time = 0.0f);
    // The pen left the tablet. Emits the pen-up points at once so the point
    // starts moving in the same frame; `move` keeps it going as the pen reports
    // motion.
    void lift();
    // The input has stopped: drains the rest of the release over the position
    // the pen stopped at and commits the stroke.
    void finish();
    // The whole lift in one call, for callers with no hover to offer.
    void end() {
        lift();
        finish();
    }
    // Accumulates dabs across multiple move() calls into a single SIMD/GPU dispatch.
    void beginBatch();
    void flushBatch();
    // Lazily pulls any DEVICE_LOCAL VRAM stroke tiles modified since the last frame
    // into `mask_` right before host compositing reads the preview.
    void syncMaskToHost();
    // Feeds tablet tilt (-90..+90 deg), barrel twist (0..360 deg), and airbrush wheel (-1..+1)
    // into SensorReadings (0..1, with 0.5 upright/neutral).
    void setStylusPose(float tiltXDeg, float tiltYDeg, float twistDeg = 0.0f, float wheel = 0.0f);

private:
    // Hands one filtered sample to the engine: the resolved-dab path, or the raw
    // sample path for an engine that asked for samples. Keeps the hand's speed.
    void feed(const PenFilter::Sample &sample);
    bool selectPattern(int &outTipIndex, bool &outFlipH, bool &outFlipV);
    const TipMask *activePatternTip() const;
    bool resolveDab(float x, float y, float pressure, Dab &out);
    void flushDabBatch();
    void stamp(float x, float y, float pressure);
    void emitDabsAt(float x, float y, float pressure, bool collectBatch);
    void stampDualAt(float x, float y, float pressure);
    void stampShape(const Dab &dab);
    // Turns one dab's shape into whole levels of deposit, keeping the fraction for the next
    // dab: `flow` is how much this one deposits, in dabs' worth of full coverage. False when
    // the dab completed no level at all, which is a dab the layer has nothing to do with.
    bool accumulateDeposit(const IntRect &rect, float flow);
    uint32_t jitterColor(uint32_t base, float hAmt, float sAmt, float lAmt, float subMix);
    // The wet dab's pick: averages its footprint (box-blurred and mixed back by the stretch
    // in Running color) and returns the flow after the wet terms that scale it.
    float wetPickup(float x, float y, float radius, float flow);
    // The mix plane's leaf for one dab: every pixel the dab covers moves the colour the
    // brush carries there and the coverage that holds it the way the brush's mode does, and
    // the dab leaves the plane's average in the stroke's pickup. `flowScale` scales the
    // mask coverage in floating point when the stamp did not already fold flow into it.
    void wetMixPlane(const IntRect &rect, uint32_t inkColor, float flowScale);
    bool hasPostStrokeTexture() const;
    void applyPostStrokeWetTexture();
    bool needsInOutReplay() const;
    float inOutFactor() const;
    float inOutSizeFactor() const;
    float inOutFlowFactor() const;
    void replayInOutStroke();
    BrushRasterBackend *ensureRasterBackend();
    void walkStroke(float x, float y, float pressure);   // stamps along the spline
    // Walks the same spline for an engine that spaces its own dabs and keeps its own clock.
    // It is handed the curve's points rather than the hand's, because such an engine only
    // interpolates in straight lines between the ones it is given; and it is handed them at a
    // steady arc, each carrying the time that arc took at the hand's own pace. The arrival
    // clock cannot be handed on as it stands: Qt delivers a queued batch of tablet samples at
    // once and then a gap, and an engine timed by that lagged hundreds of pixels behind the
    // hand and caught up in straight rushes. A tablet's own report rate is steady, and this is
    // the same thing built out of the hand's motion.
    void sampleStroke(float x, float y, float pressure);
    void flushSamples();                                 // the walk's waiting segment
    float radiusFor(float pressure) const;         // brush size, taper aware
    float spacingFor(float pressure) const;        // stamp interval, taper aware
    // The readings one dab is shaped by: the pressure it is stamped at, what the
    // stroke knows of itself, and a fresh random.
    SensorReadings readingsFor(float pressure) const;
    float nextRandom();                            // 0..1, a new one each dab
    void updatePreview();

    StrokeTarget* target_ = nullptr;
    Stroke stroke_;
    PenFilter filter_;
    StrokeMask mask_;
    StrokeMask dualMask_;
    TileGrid<1> antiOverflowAllowed_;
    bool antiOverflowActive_ = false;
    // The mask one dab is stamped into when the stroke builds up, emptied between dabs: it
    // carries the dab's shape, and the whole levels of its deposit that `deposit_` completed.
    StrokeMask dabMask_;
    // What the stroke has deposited but has not reached the layer with, per pixel, in mask
    // units (0..255). One build-up dab of a light touch deposits well under one level of an
    // 8-bit mask - that is what a flow curve starting near nothing gives - and rounding it
    // away on every dab would lose it for good: no number of dabs would ever paint. The
    // fraction is kept here and the levels it completes are what a dab commits.
    TileGrid<1, float> deposit_;
    // The points one spline walk hands out, kept between calls so the hot path does not
    // allocate for every sample.
    std::vector<StrokeSample> samples_;
    // Resolved dabs batched per spline walk / flush for SIMD & GPU Compute dispatch.
    std::vector<Dab> pendingDabs_;
    std::unique_ptr<BrushRasterBackend> raster_;
    RasterBackendKind rasterBuiltKind_ = RasterBackendKind::Auto;
    bool rasterBuilt_ = false;
    // The hand's own pace in pixels per millisecond, over a window of samples: the distance and
    // the time the window adds up to, rather than the speed of any one sample. It is the clock
    // an engine that times itself is run on, and it is read from the hand before the filter
    // smooths it, so it is the hand's pace and not the filter's.
    static constexpr int kPaceWindow = 128;
    std::array<float, kPaceWindow> paceArc_{};
    std::array<float, kPaceWindow> paceTime_{};
    int paceAt_ = 0;
    float paceArcSum_ = 0.0f, paceTimeSum_ = 0.0f;
    float pace_ = 0.0f;
    // The hand's last raw sample, which the window is measured between.
    float rawX_ = 0.0f, rawY_ = 0.0f, rawTime_ = 0.0f;
    std::unique_ptr<BrushEngine> engine_;   // built from engineId, kept across strokes
    std::string engineId_;                  // the id engine_ was built for
    std::string engineSettings_;            // the settings engine_ was last given
    uint32_t color_ = 0xFFFFFFFFu;
    float inks_[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool hasInks_ = false;
    bool erase_ = false;
    bool active_ = false;
    bool batching_ = false;
    // Resolved once in begin(): true when dabs composite live onto the layer,
    // false when accumulated into mask_ (Wash mode, or 100% opaque Normal ink
    // where live BuildUp would only stack correlated AA rim coverage).
    bool buildUp_ = false;
    // The taper's envelope is driving the width, easing it down from the body's
    // last width. Spans the whole release, the point where it reaches nothing too.
    bool taperFade_ = false;
    float releaseFrom_ = 1.0f;   // the body pressure when the pen lifted
    // The width the release eases down from: the body's last painted width. The
    // envelope's pressure is read against it with an ease that leaves the lift
    // with no slope, so the tail leaves the body without a kink, and closes to
    // a point by the time the envelope runs out.
    float releaseWidth_ = 0.0f;
    // The width the body last painted. The release continues from it, so a tail
    // joins the line the hand sees rather than the brush's own response, which
    // is a different formula whenever a dynamic shapes the size.
    float lastRadius_ = 0.0f;
    // The hand's speed at the last sample, 0..1, for a speed dynamic.
    float speed_ = 0.0f;
    static constexpr int kVelWindowMax = 64;
    std::array<float, kVelWindowMax> velTimes_{};
    int velCount_ = 0;
    int velHead_ = 0;
    float velPrevX_ = 0.0f;
    float velPrevY_ = 0.0f;
    // What the stroke knows of itself, for a preset that shapes a dab with it: how
    // far the pen has come, which way it is going, how long it has been down, and a
    // fresh random for a jitter.
    float distance_ = 0.0f;
    float direction_ = 0.0f;
    float startTime_ = 0.0f;
    float random_ = 0.5f;
    uint32_t rng_ = 0x2545F491u;
    uint32_t strokeRngSeed_ = 0x2545F491u;
    uint32_t patternRng_ = 0x12345678u;
    uint32_t strokePatternSeed_ = 0x12345678u;
    int patternStep_ = 0;
    uint32_t dabIndex_ = 0;
    // Recorded walk nodes and input sample distances for post-stroke sine start/end tapering.
    struct InOutNode {
        float x = 0.0f;
        float y = 0.0f;
        float pressure = 1.0f;
        float time = 0.0f;
        float speed = 0.0f;
        float direction = 0.0f;
        float tiltX = 0.5f;
        float tiltY = 0.5f;
        float rotation = 0.5f;
        float wheel = 0.5f;
        float arc = 0.0f;
    };
    std::vector<InOutNode> recordedDabs_;
    std::vector<float> rawSampleArcs_;
    float dabArc_ = 0.0f;
    float prevDabX_ = 0.0f;
    float prevDabY_ = 0.0f;
    bool hasPrevDab_ = false;
    bool inOutReplay_ = false;
    float inOutFactor_ = 1.0f;
    float inOutLiveLen_ = 0.0f;
    // Wet paint pickup buffer for Ink -> Color Mixing.
    bool pickupValid_ = false;
    float pickupR_ = 0.0f, pickupG_ = 0.0f, pickupB_ = 0.0f, pickupA_ = 0.0f;
    float pickupTime_ = 0.0f;   // ms of the last sink average the pickup took
    // Smear's carried colour: the filtered sink average through the amount of paint.
    float tripleR_ = 0.0f, tripleG_ = 0.0f, tripleB_ = 0.0f;
    bool tripleValid_ = false;
    // The wet-mix plane: per pixel the colour the brush carries there (RGB) and the coverage
    // that holds it (cell), materialised from the canvas the first time a dab reaches a tile.
    TileGrid<4, float> mixPlane_;
    bool mixPlaneActive_ = false;
    // Post-stroke texture state for wet-mix strokes with TextureForPlot == 0.
    TileGrid<4, float> wetBase_;
    StrokeMask postTexMask_;
    bool postTexActive_ = false;
    float postTexDepth_ = 1.0f;
    // What the dab being stamped read from the canvas: its colour and coverage.
    float wetSampleR_ = 0.0f, wetSampleG_ = 0.0f, wetSampleB_ = 0.0f, wetSampleA_ = 0.0f;
    // The readings the dab being resolved was shaped by, for the parts of the deposit that
    // are mixed per dab: the amount and the density of paint answer to the same sensors.
    SensorReadings lastReadings_;
    float lastX_ = 0.0f, lastY_ = 0.0f, lastTime_ = 0.0f;
    float tiltX01_ = 0.5f;
    float tiltY01_ = 0.5f;
    float rotation01_ = 0.5f;
    float wheel01_ = 0.5f;
};

} // namespace prisma

#endif // PRISMA_PAINT_PAINTER_H
