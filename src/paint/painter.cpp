#include "paint/painter.h"

#include "paint/diagtrace.h"
#include "paint/mixspace.h"

#include <algorithm>
#include <cmath>

namespace prisma {

namespace {

// Base speed divisors for normalized 0..1 stroke velocity: timed sliding window
// (px/ms) and untimed per-sample distance (px).
constexpr float kSpeedTimedBase = 8.0f;
constexpr float kSpeedUntimedBase = 20.0f;

// A full turn, for reading a stroke's direction as a fraction of one.
constexpr float kTwoPi = 6.28318530717958647692f;

// The arc an engine that spaces its own dabs is handed a point every, from the brush's own
// scale: such an engine interpolates in straight lines between the points it is given, so the
// points have to be close enough that those lines read as the curve.
constexpr float kEngineStepMin = 1.0f;
constexpr float kEngineStepMax = 6.0f;
// The pace the engine is timed by, in pixels per millisecond: a hand outside these is a stall
// or a teleport, not a hand.
constexpr float kPaceMin = 0.02f;
constexpr float kPaceMax = 20.0f;
// Until the hand has moved, a pace of half a pixel a millisecond, which is a slow but ordinary
// one; the first sample only rides on it for a frame.
constexpr float kPaceUnknown = 0.5f;

} // namespace

void Painter::setRasterBackend(RasterBackendKind kind) {
    rasterBackend = kind;
    if (rasterBuilt_ && rasterBuiltKind_ == kind) return;
    // Defer backend construction (e.g. Vulkan device/pipeline init) until the first stroke
    // or explicit query in activeRasterBackendKind() / activeRasterDeviceName().
    raster_.reset();
    rasterBuilt_ = false;
}

BrushRasterBackend *Painter::ensureRasterBackend() {
    if (!rasterBuilt_ || rasterBuiltKind_ != rasterBackend || !raster_) {
        raster_ = RasterBackendRegistry::create(rasterBackend);
        rasterBuiltKind_ = rasterBackend;
        rasterBuilt_ = true;
    }
    return raster_.get();
}

RasterBackendKind Painter::activeRasterBackendKind() {
    BrushRasterBackend *b = ensureRasterBackend();
    return b ? b->kind() : RasterBackendKind::Scalar;
}

std::string Painter::activeRasterDeviceName() {
    BrushRasterBackend *b = ensureRasterBackend();
    return b ? b->deviceName() : std::string("CPU Scalar");
}

RasterStats Painter::rasterStats() const {
    return raster_ ? raster_->stats() : RasterStats{};
}

bool Painter::painted() const {
    return !mask_.bounds().empty() || (raster_ && raster_->hasResidentGpuStrokeMask());
}

void Painter::syncMaskToHost() {
    if (active_ && !buildUp_ && raster_) {
        raster_->syncToHost(mask_);
    }
}

void Painter::begin(StrokeTarget& target, float x, float y, float pressure, uint32_t color,
                    bool erase, float time, const float* inks) {
    if (Document* doc = target.document()) {
        const Layer* act = doc->active();
        if (!act || act->isFolder()) return;
    }
    target_ = &target;
    color_ = color;
    hasInks_ = inks != nullptr;
    if (hasInks_)
        for (int i = 0; i < 4; ++i) inks_[i] = inks[i];
    erase_ = erase;
    active_ = true;
    taperFade_ = false;
    lastRadius_ = 0.0f;
    releaseWidth_ = 0.0f;
    mask_.reset(target.width(), target.height());
    dabMask_.reset(target.width(), target.height());
    deposit_.resize(target.width(), target.height());

    PenFilter::Config config;
    config.stabilizer = stabilizer;
    config.taper = taper;
    config.adjustBySpeed = adjustBySpeed;
    filter_.begin(config, x, y, pressure, time);

    // The stroke, as it was given: with the trace on this is what plays it back, so every
    // decision the painter made can be looked at again without a hand on the tablet.
    static int recordBudget = 400000;
    strokeRecord(recordBudget,
                 "stroke engine=%s color=%08X erase=%d size=%.6f hardness=%.6f opacity=%.6f "
                 "spacing=%.6f antialias=%d "
                 "stab=%d taper=%d adjust=%d spline=%d doc=%dx%d",
                 engineId.c_str(), color, erase ? 1 : 0, double(brush.size),
                 double(brush.hardness), double(brush.opacity), double(brush.spacing),
                 int(brush.antialias), stabilizer, taper,
                 adjustBySpeed ? 1 : 0, int(spline), target.width(), target.height());
    strokeRecord(recordBudget, "settings %s", strokeRecordLine(engineSettings).c_str());
    strokeRecord(recordBudget, "begin %.6f %.6f %.6f %.6f", double(x), double(y),
                 double(pressure), double(time));

    // A speed is a distance between samples over their time; the first sample has
    // nothing before it to measure against.
    speed_ = 0.0f;
    velCount_ = 1;
    velHead_ = 0;
    velTimes_[0] = time;
    velPrevX_ = x;
    velPrevY_ = y;
    distance_ = 0.0f;
    direction_ = 0.0f;
    random_ = 0.5f;
    strokeRngSeed_ = rng_;
    strokePatternSeed_ = patternRng_;
    patternStep_ = 0;
    dabIndex_ = 0;
    recordedDabs_.clear();
    rawSampleArcs_.clear();
    dabArc_ = 0.0f;
    prevDabX_ = x;
    prevDabY_ = y;
    hasPrevDab_ = false;
    inOutReplay_ = false;
    inOutFactor_ = 1.0f;
    inOutLiveLen_ = (needsInOutReplay() && brush.startEnabled && brush.startEndType == 0)
                        ? brush.startLength
                        : 0.0f;
    if (needsInOutReplay()) rawSampleArcs_.push_back(0.0f);
    pickupValid_ = false;
    tripleValid_ = false;
    pickupR_ = pickupG_ = pickupB_ = pickupA_ = 0.0f;
    pickupTime_ = time;
    antiOverflowActive_ = false;
    if (brush.dualBrushEnabled)
        dualMask_.reset(target.width(), target.height());
    if (brush.antiOverflow && !erase_) {
        if (Document *doc = target.document()) {
            antiOverflowActive_ = doc->buildReferenceBarrierMask(
                static_cast<int>(std::lround(x)),
                static_cast<int>(std::lround(y)),
                brush.antiOverflowTolerance,
                antiOverflowAllowed_);
        }
    }
    if (brush.colorJitterPerStroke && !erase_) {
        color_ = jitterColor(color_, brush.strokeJitterHue, brush.strokeJitterSaturation,
                             brush.strokeJitterLuminosity, brush.strokeJitterSubColor);
    }
    pace_ = 0.0f;
    paceAt_ = 0;
    paceArcSum_ = 0.0f;
    paceTimeSum_ = 0.0f;
    paceArc_.fill(0.0f);
    paceTime_.fill(0.0f);
    lastX_ = x;
    lastY_ = y;
    lastTime_ = time;
    startTime_ = time;
    // The pace is read from the hand before the filter smooths it, so the raw trackers start
    // where the pen did.
    rawX_ = x;
    rawY_ = y;
    rawTime_ = time;

    stroke_.begin(x, y, pressure);
    stroke_.kind = spline;
    // The engine is built when the preset names a different one, and then kept:
    // an engine may hold something worth carrying between strokes, like MyPaint's
    // brush and its stroke surfaces.
    if (!engine_ || engineId_ != engineId) {
        engine_ = EngineRegistry::create(engineId);
        engineId_ = engineId;
    }
    // The settings are handed over when they change, which for MyPaint means its
    // brush is loaded from the .myb once and then carried between strokes.
    if (engine_ && engineSettings_ != engineSettings) {
        engine_->setSettings(engineSettings);
        engineSettings_ = engineSettings;
    }
    // Resolve accumulation mode once for this stroke: 100% opaque Normal-blend
    // ink with no opacity dynamics cannot build up in its interior, so routing
    // it through the stroke mask prevents overlapping dabs from stacking
    // correlated AA rim pixels (1 - (1 - c)^N) and hardening the edge.
    const bool needsLivePerDab = (brush.colorJitterPerDab || brush.colorMixing) && !erase_;
    const bool wantsFullMaskPass = (brush.watercolorEdge && !erase_ && !brush.colorMixing) ||
                                   brush.dualBrushEnabled ||
                                   (erase_ && brush.eraseAllLayers);
    const bool opaqueNormalInk = brush.blend == BlendMode::Normal &&
                                 brush.opacity >= 0.999f &&
                                 brush.flow >= 0.999f &&
                                 dynamics.empty(DynParam::Opacity) &&
                                 dynamics.empty(DynParam::StrokeOpacity) &&
                                 !needsLivePerDab;
    buildUp_ = wantsFullMaskPass
                   ? false
                   : ((brush.accumulation == StrokeAccumulation::BuildUp && !opaqueNormalInk) ||
                      needsLivePerDab);
    // Tips blended by darken keep the strongest coverage a pixel got: the stroke gathers
    // in its mask, where the stamps already keep the maximum, and commits once.
    if (brush.blendTipsByDarken && !needsLivePerDab) buildUp_ = false;
    // A wet stroke carries its colour pixel by pixel in the mix plane; a stroke without
    // mixing keeps one colour.
    mixPlaneActive_ = buildUp_ && brush.colorMixing && !erase_;
    if (mixPlaneActive_) mixPlane_.resize(target.width(), target.height());
    postTexDepth_ = 1.0f;
    postTexActive_ = mixPlaneActive_ && hasPostStrokeTexture();
    if (postTexActive_) {
        wetBase_.resize(target.width(), target.height());
        postTexMask_.reset(target.width(), target.height());
    }

    BrushRasterBackend *backend = ensureRasterBackend();
    if (backend && !buildUp_)
        backend->beginStroke();
    if (engine_)
        engine_->begin(StrokeContext{target,
                                     buildUp_ ? dabMask_ : mask_,
                                     brush, color_, erase_,
                                     hasInks_ ? inks_ : nullptr,
                                     tip.valid() ? &tip : nullptr,
                                     tips.empty() ? nullptr : &tips,
                                     backend});
    // A build-up stroke opens the one history step its thousand dabs will land in.
    if (buildUp_)
        target.beginStroke(target.activeIndex());
    const bool sampling = engine_ && engine_->needsSamples();
    if (sampling)
        engine_->sample(StrokeSample{x, y, pressure, 0.0f, 0.0f, 0.0f});
    else
        stamp(x, y, pressure);
    if (!sampling) updatePreview();
}

void Painter::move(float x, float y, float pressure, float time) {
    if (!active_ || !target_) return;
    static int recordBudget = 400000;
    strokeRecord(recordBudget, "move %.6f %.6f %.6f %.6f", double(x), double(y), double(pressure),
                 double(time));
    // The pace the engine is timed by, read from the hand itself before the filter averages it:
    // the distance and the time of a window of samples, added up and divided, rather than the
    // speed of one sample. A queued batch arrives as several samples with almost no time
    // between them, and each of those on its own reads as a teleport; what a window adds up to
    // is the hand's speed. Long enough to outlast a batch, short enough to follow the hand.
    const float rawDt = time > rawTime_ ? time - rawTime_ : 0.0f;
    const float rawStep = float(std::hypot(x - rawX_, y - rawY_));
    if (rawDt > 0.0f && rawStep > 0.0f) {
        paceArcSum_ -= paceArc_[paceAt_];
        paceTimeSum_ -= paceTime_[paceAt_];
        paceArc_[paceAt_] = rawStep;
        paceTime_[paceAt_] = rawDt;
        paceArcSum_ += rawStep;
        paceTimeSum_ += rawDt;
        paceAt_ = (paceAt_ + 1) % kPaceWindow;
        pace_ = paceTimeSum_ > 0.0f ? std::clamp(paceArcSum_ / paceTimeSum_, kPaceMin, kPaceMax)
                                    : 0.0f;
    }
    rawX_ = x;
    rawY_ = y;
    rawTime_ = time;
    // The stroke follows the filtered signal, not the raw driver samples.
    PenFilter::Sample s;
    if (!filter_.to(x, y, pressure, time, s)) return;
    // The lift pressure is the one the taper runs down from; a sample arriving
    // during the release must not move it.
    if (!taperFade_) releaseFrom_ = s.pressure;
    feed(s);
}

void Painter::lift() {
    if (!active_ || !target_) return;
    static int recordBudget = 400000;
    strokeRecord(recordBudget, "lift");
    // The pen-up sample comes out at once, so the point starts moving the
    // moment the pen comes up rather than a frame later.
    PenFilter::Sample release[PenFilter::kMaxRelease];
    const int n = filter_.lift(release, PenFilter::kMaxRelease);
    // From here the width is the taper's envelope, which has to be able to
    // reach nothing. The fade stays in force for the whole release - its last
    // point and the segment still waiting on it included - until the stroke is
    // committed: dropping it early puts the brush's minimum back on the tip and
    // leaves a plug at the end of an otherwise sharp point.
    if (taper > 0 && n > 0) {
        taperFade_ = true;
        // The tail eases down from the width the body actually painted - the
        // last dab's - so a size dynamic's line and its tail are one width, and
        // the hand sees one stroke, not a body with something else attached.
        releaseWidth_ = lastRadius_;
    }
    for (int i = 0; i < n; ++i) feed(release[i]);
}

void Painter::finish() {
    if (!active_ || !target_) return;
    static int recordBudget = 400000;
    strokeRecord(recordBudget, "finish");
    const bool sampling = engine_ && engine_->needsSamples();
    // The pen stopped moving, or the release ran out during a sample. Either
    // way the window still has to come to rest on the position it ended at.
    PenFilter::Sample release[PenFilter::kMaxRelease];
    const int n = filter_.drain(release, PenFilter::kMaxRelease);
    for (int i = 0; i < n; ++i) feed(release[i]);
    bool committedOnGpu = false;
    if (!sampling) {
        // The spline still holds its last segment back for its end tangent.
        if (!buildUp_) {
            pendingDabs_.clear();
            stroke_.flush([this](float sp) { return spacingFor(sp); },
                          [&](float sx, float sy, float sp) { emitDabsAt(sx, sy, sp, true); });
            if (needsInOutReplay()) replayInOutStroke();
            flushDabBatch();
            const bool allowGpuCommit = !(brush.watercolorEdge && !erase_) &&
                                        !brush.dualBrushEnabled &&
                                        !antiOverflowActive_ &&
                                        !hasPostStrokeTexture() &&
                                        !(erase_ && brush.eraseAllLayers);
            if (allowGpuCommit && raster_ && raster_->hasResidentGpuStrokeMask() && target_ &&
                target_->valid() && painted()) {
                committedOnGpu = target_->commitGpuResidentStroke(
                    target_->activeIndex(), raster_->residentGpuStrokePool(),
                    color_, erase_, hasInks_ ? inks_ : nullptr);
                if (committedOnGpu) {
                    raster_->discardStroke();
                }
            }
            if (!committedOnGpu && raster_) {
                raster_->endStroke(mask_);
            }
        } else {
            stroke_.flush([this](float sp) { return spacingFor(sp); },
                          [&](float sx, float sy, float sp) { emitDabsAt(sx, sy, sp, false); });
            if (needsInOutReplay()) replayInOutStroke();
        }
        recordedDabs_.clear();
        rawSampleArcs_.clear();
        inOutReplay_ = false;
        inOutFactor_ = 1.0f;
    } else {
        flushSamples();
    }
    taperFade_ = false;
    batching_ = false;
    active_ = false;

    if (target_ && target_->valid()) {
        if (!sampling && !buildUp_ && !committedOnGpu && painted()) {
            if (brush.dualBrushEnabled)
                mask_.combineDual(dualMask_, brush.dualBrushMode);
            if (antiOverflowActive_)
                mask_.clipToRegion(antiOverflowAllowed_);
            if (hasPostStrokeTexture() && !erase_)
                mask_.applyTexture(brush.dabTexture(postTexDepth_, brush.opacity));

            if (erase_ && brush.eraseAllLayers && target_->document()) {
                target_->document()->eraseAllVisibleLayers(mask_);
            } else if (brush.watercolorEdge && !erase_) {
                // Commit stroke body + darkened wet pigment edge in one atomic undo step.
                const int layerIdx = target_->activeIndex();
                target_->beginStroke(layerIdx);
                target_->commitLive(layerIdx, mask_, color_, false,
                                    hasInks_ ? inks_ : nullptr, brush.blend);
                StrokeMask edgeMask;
                mask_.extractEdgeMask(edgeMask,
                                      static_cast<int>(std::lround(std::clamp(brush.watercolorRange, 1.0f, 16.0f))),
                                      std::clamp(brush.watercolorOpacity, 0.0f, 1.0f));
                if (!edgeMask.bounds().empty()) {
                    const uint32_t cr = color_ & 0xFFu;
                    const uint32_t cg = (color_ >> 8) & 0xFFu;
                    const uint32_t cb = (color_ >> 16) & 0xFFu;
                    const int maxC = static_cast<int>(std::max({cr, cg, cb}));
                    const int drop = static_cast<int>(std::lround(
                        std::clamp(brush.watercolorDarkness, 0.0f, 1.0f) * 200.0f));
                    uint32_t r = cr, g = cg, b = cb;
                    if (drop > 0) {
                        const int newMax = maxC - drop;
                        if (newMax <= 0) {
                            r = g = b = 0u;
                        } else {
                            const float scale = float(newMax) / float(maxC);
                            r = static_cast<uint32_t>(std::lround(float(cr) * scale));
                            g = static_cast<uint32_t>(std::lround(float(cg) * scale));
                            b = static_cast<uint32_t>(std::lround(float(cb) * scale));
                        }
                    }
                    const uint32_t edgeColor = (color_ & 0xFF000000u) | (r & 0xFFu) |
                                               ((g & 0xFFu) << 8) | ((b & 0xFFu) << 16);
                    target_->commitLive(layerIdx, edgeMask, edgeColor, false, nullptr, BlendMode::Multiply);
                }
                target_->endStroke();
            } else {
                target_->commit(target_->activeIndex(), mask_, color_, erase_,
                                hasInks_ ? inks_ : nullptr);
            }
        }
        if (buildUp_) {
            if (postTexActive_) applyPostStrokeWetTexture();
            target_->endStroke();
        }
        target_->dropPreview(&mask_);
    }
    if (engine_) engine_->end();
    target_ = nullptr;
}

// Hands one filtered sample to the engine, keeping the hand's speed, which a
// speed dynamic reads. A dab engine gets the spline walk; an engine that asked
// for samples gets the sample itself, with the time since the one before it.
void Painter::feed(const PenFilter::Sample &s) {
    const float dx = s.x - lastX_;
    const float dy = s.y - lastY_;
    const float dt = s.time > lastTime_ ? s.time - lastTime_ : 0.0f;
    const float step = float(std::hypot(dx, dy));
    static int traceBudget = 4000;
    strokeTrace(traceBudget, "feed x=%.2f y=%.2f p=%.4f t=%.2f dt=%.3f step=%.2f", s.x, s.y,
                s.pressure, s.time, dt, step);
    // Velocity measurement: timed sliding window of max(2, stabilizer/2) timestamps
    // when adjustVelocity is enabled, or untimed per-sample distance otherwise.
    if (brush.adjustVelocity) {
        const float vDist = float(std::hypot(s.x - velPrevX_, s.y - velPrevY_));
        const int maxWin = std::clamp(stabilizer / 2, 2, kVelWindowMax);
        const float oldestTime = velCount_ > 0 ? velTimes_[velHead_] : s.time;
        const float newestTime =
            velCount_ > 0 ? velTimes_[(velHead_ + velCount_ - 1) % kVelWindowMax] : s.time;
        if (s.time > oldestTime && s.time > newestTime) {
            if (velCount_ < maxWin) {
                velTimes_[(velHead_ + velCount_) % kVelWindowMax] = s.time;
                ++velCount_;
            } else {
                velHead_ = (velHead_ + 1) % kVelWindowMax;
                velTimes_[(velHead_ + velCount_ - 1) % kVelWindowMax] = s.time;
            }
            const float elapsed = s.time - oldestTime;
            speed_ = elapsed > 0.0f
                         ? std::clamp((vDist * float(velCount_)) / (kSpeedTimedBase * elapsed),
                                      0.0f, 1.0f)
                         : 0.0f;
        } else if (s.time < newestTime) {
            speed_ = 0.0f;
        }
    } else {
        speed_ = std::clamp(step / kSpeedUntimedBase, 0.0f, 1.0f);
    }
    velPrevX_ = lastX_;
    velPrevY_ = lastY_;
    // The stroke remembers how far it has come and which way it is going, for a
    // curve that wants distance or direction.
    distance_ += step;
    if (step > 0.0f) {
        direction_ = std::atan2(dy, dx) / kTwoPi + 0.5f;   // 0..1, a full turn
        if (!inOutReplay_ && needsInOutReplay()) rawSampleArcs_.push_back(distance_);
    }
    lastX_ = s.x;
    lastY_ = s.y;
    lastTime_ = s.time;
    if (engine_ && engine_->needsSamples())
        sampleStroke(s.x, s.y, s.pressure);
    else
        walkStroke(s.x, s.y, s.pressure);
}

// The stamp radius for a pressure. Outside a release this is the brush's own
// pressure response, or what a dynamic shapes the size into. A release is
// different: its pressure is the taper envelope, which has to be able to reach
// nothing, so the width is read off it with an ease that starts at the body's
// last width and ends at nothing. The ease leaves the lift with no slope - a
// linear tail began thinning the moment it was born and read as a step where it
// met the body - and steepens as it runs out, which is where a steep edge
// cannot be seen: it is a point.
bool Painter::needsInOutReplay() const {
    return brush.startEndTarget != 0 && brush.startEndType != 2 &&
           (brush.startEnabled || brush.endEnabled) && !erase_;
}

float Painter::inOutFactor() const {
    if (inOutReplay_) return inOutFactor_;
    if (inOutLiveLen_ <= 0.5f || dabArc_ >= inOutLiveLen_) return 1.0f;
    constexpr float kHalfPi = 1.57079632679489661923f;
    return std::sin(std::clamp(dabArc_ / inOutLiveLen_, 0.0f, 1.0f) * kHalfPi);
}

float Painter::inOutSizeFactor() const {
    if ((brush.startEndTarget & 1) == 0 || !needsInOutReplay()) return 1.0f;
    const float lo = std::clamp(brush.startEndSizeMin, 0.0f, 1.0f);
    return lo + (1.0f - lo) * inOutFactor();
}

float Painter::inOutFlowFactor() const {
    if ((brush.startEndTarget & 2) == 0 || !needsInOutReplay()) return 1.0f;
    const float lo = std::clamp(brush.startEndFlowMin, 0.0f, 1.0f);
    return lo + (1.0f - lo) * inOutFactor();
}

// Re-emits the recorded stroke with exact start and end sine envelopes once the total arc
// length is known. Lengths in ratio mode, proportional clamping when start + end exceeds
// the stroke, and pointer-sample-count speed capping all require the complete stroke.
void Painter::replayInOutStroke() {
    if (recordedDabs_.size() < 2 || !target_) return;
    const float totalLen = recordedDabs_.back().arc;
    if (totalLen <= 0.0f) return;

    float inLen = 0.0f;
    float outLen = 0.0f;
    if (brush.startEndType == 1) {
        if (brush.startEnabled) inLen = std::clamp(brush.startRatio, 0.0f, 1.0f) * totalLen;
        if (brush.endEnabled) outLen = std::clamp(brush.endRatio, 0.0f, 1.0f) * totalLen;
    } else {
        if (brush.startEnabled) inLen = std::max(0.0f, brush.startLength);
        if (brush.endEnabled) outLen = std::max(0.0f, brush.endLength);
    }

    if (brush.startEndBySpeed && rawSampleArcs_.size() >= 2) {
        const size_t n = rawSampleArcs_.size();
        const float rawTotal = rawSampleArcs_.back();
        if (inLen > 0.0f) {
            const int maxIn = int(inLen * 0.04f);
            float d = 0.0f;
            for (size_t k = 1; k < n; ++k) {
                d = rawSampleArcs_[k];
                if (d >= inLen || int(k) >= maxIn) break;
            }
            inLen = std::min(inLen, d);
        }
        if (outLen > 0.0f) {
            const int maxOut = int(outLen * 0.04f);
            float d = 0.0f;
            for (size_t k = 1; k < n; ++k) {
                d = rawTotal - rawSampleArcs_[n - 1 - k];
                if (d >= outLen || int(k) >= maxOut) break;
            }
            outLen = std::min(outLen, d);
        }
    }

    if (inLen + outLen > totalLen && (inLen + outLen) > 0.0f) {
        const float k = totalLen / (inLen + outLen);
        inLen *= k;
        outLen *= k;
    }

    if (!brush.endEnabled && brush.startEndType == 0 && !brush.startEndBySpeed &&
        std::fabs(inLen - inOutLiveLen_) <= 1e-4f)
        return;

    if (!buildUp_) {
        pendingDabs_.clear();
        mask_.reset(target_->width(), target_->height());
        if (brush.dualBrushEnabled)
            dualMask_.reset(target_->width(), target_->height());
        if (raster_) {
            raster_->discardStroke();
            raster_->beginStroke();
        }
    } else {
        target_->revertStroke();
        dabMask_.reset(target_->width(), target_->height());
        deposit_.resize(target_->width(), target_->height());
        if (mixPlaneActive_) mixPlane_.resize(target_->width(), target_->height());
        pickupValid_ = false;
        tripleValid_ = false;
        pickupR_ = pickupG_ = pickupB_ = pickupA_ = 0.0f;
        pickupTime_ = startTime_;
    }

    constexpr float kHalfPi = 1.57079632679489661923f;
    rng_ = strokeRngSeed_;
    patternRng_ = strokePatternSeed_;
    patternStep_ = 0;
    dabIndex_ = 0;
    lastRadius_ = 0.0f;
    taperFade_ = false;
    inOutReplay_ = true;

    for (const InOutNode &node : recordedDabs_) {
        lastTime_ = node.time;
        speed_ = node.speed;
        direction_ = node.direction;
        tiltX01_ = node.tiltX;
        tiltY01_ = node.tiltY;
        rotation01_ = node.rotation;
        wheel01_ = node.wheel;
        distance_ = node.arc;
        dabArc_ = node.arc;

        float f = 1.0f;
        if (inLen > 0.5f && node.arc < inLen)
            f = std::min(f, std::sin(std::clamp(node.arc / inLen, 0.0f, 1.0f) * kHalfPi));
        const float fromEnd = totalLen - node.arc;
        if (outLen > 0.5f && fromEnd < outLen)
            f = std::min(f, std::sin(std::clamp(fromEnd / outLen, 0.0f, 1.0f) * kHalfPi));
        inOutFactor_ = f;

        emitDabsAt(node.x, node.y, node.pressure, !buildUp_);
    }

    inOutReplay_ = false;
    inOutFactor_ = 1.0f;
}

float Painter::radiusFor(float pressure) const {
    if (!taperFade_) {
        const float half = std::max(0.0f, brush.size) * 0.5f;
        float r = dynamics.empty(DynParam::Size)
                      ? half
                      : half * dynamics.factor(DynParam::Size, readingsFor(pressure));
        r *= inOutSizeFactor();
        if (brush.atLeastOnePixel && r > 0.0f && r < 0.5f)
            r = 0.5f;
        return r;
    }
    const float p = std::clamp(pressure, 0.0f, 1.0f);
    const float t = releaseFrom_ > 1e-4f ? std::clamp(p / releaseFrom_, 0.0f, 1.0f) : 0.0f;
    return releaseWidth_ * t * (2.0f - t);
}

// Walks the stroke to (x, y): stamps along the spline, interpolating pressure.
// When accumulating into the stroke mask (!buildUp_), dabs are collected into a
// batch and dispatched once to the active raster backend (AVX2 / OpenGL Compute).
void Painter::beginBatch() {
    batching_ = true;
}

void Painter::flushBatch() {
    batching_ = false;
    if (!active_ || !target_) return;
    if (!buildUp_) {
        flushDabBatch();
        updatePreview();
    }
}

void Painter::walkStroke(float x, float y, float pressure) {
    // The release hands back pressures below zero on the way to nothing; the
    // pressure mapping only knows 0..1.
    const float p = std::clamp(pressure, 0.0f, 1.0f);
    if (!buildUp_) {
        if (!batching_)
            pendingDabs_.clear();
        stroke_.to(x, y, p, [this](float sp) { return spacingFor(sp); },
                   [&](float sx, float sy, float sp) { emitDabsAt(sx, sy, sp, true); });
        if (!batching_) {
            flushDabBatch();
            updatePreview();
        }
    } else {
        stroke_.to(x, y, p, [this](float sp) { return spacingFor(sp); },
                   [&](float sx, float sy, float sp) { emitDabsAt(sx, sy, sp, false); });
        updatePreview();
    }
}

// The same walk for an engine that spaces its own dabs and keeps its own clock. It is handed
// the curve's points, because such an engine only interpolates in straight lines between the
// ones it is given; and it is handed them a steady arc apart, each carrying the time that arc
// took at the hand's own pace. The arrival clock cannot be handed on as it stands: Qt delivers
// a queued batch of tablet samples at once and then a gap, and an engine timed by that lagged
// hundreds of pixels behind the hand and caught up in straight rushes. A tablet's own report
// rate is steady, and this is the same thing built out of the hand's motion.
void Painter::sampleStroke(float x, float y, float pressure) {
    const float p = std::clamp(pressure, 0.0f, 1.0f);
    const float step = sampleStep();
    const float each = step / (pace_ > 0.0f ? pace_ : kPaceUnknown);
    samples_.clear();
    stroke_.to(x, y, p, [step](float) { return step; },
               [&](float sx, float sy, float sp) {
                   samples_.push_back(
                       StrokeSample{sx, sy, std::clamp(sp, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f});
               });
    for (StrokeSample &sample : samples_) {
        sample.dtime = each;
        static int emitBudget = 4000;
        strokeTrace(emitBudget, "emit x=%.2f y=%.2f p=%.4f dt=%.3f", sample.x, sample.y,
                    sample.pressure, sample.dtime);
        if (traceSample) traceSample(sample.x, sample.y, sample.pressure, sample.dtime);
        engine_->sample(sample);
    }
    samples_.clear();
}

// The segment the spline holds back for its end tangent, walked and handed over the same way:
// the stroke's last stretch is timed like the rest of it, so the engine reaches the end of the
// stroke rather than being left behind at the pen-lift.
void Painter::flushSamples() {
    const float step = sampleStep();
    const float each = step / (pace_ > 0.0f ? pace_ : kPaceUnknown);
    samples_.clear();
    stroke_.flush([step](float) { return step; },
                  [&](float sx, float sy, float sp) {
                      samples_.push_back(
                          StrokeSample{sx, sy, std::clamp(sp, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f});
                  });
    for (StrokeSample &sample : samples_) {
        sample.dtime = each;
        static int emitBudget = 4000;
        strokeTrace(emitBudget, "emit(last) x=%.2f y=%.2f p=%.4f dt=%.3f", sample.x, sample.y,
                    sample.pressure, sample.dtime);
        if (traceSample) traceSample(sample.x, sample.y, sample.pressure, sample.dtime);
        engine_->sample(sample);
    }
    samples_.clear();
}

// The arc an engine that spaces its own dabs is walked in: the brush's own scale, so a big
// brush is handed long steps and a hairline short ones. It places and sizes its own dabs in
// between, so the step only has to be fine enough that its straight joins read as the curve.
float Painter::sampleStep() const {
    return std::clamp(std::max(0.0f, brush.size) * 0.25f, kEngineStepMin, kEngineStepMax);
}

// The stamp interval at a pressure: the dab diameter times the brush's spacing
// fraction. Evaluating it per point instead of once per stroke is what keeps a
// tail that has narrowed past the starting interval from stringing out into
// isolated beads, since the step then shrinks with the dab.
float Painter::spacingFor(float pressure) const {
    const float radius = radiusFor(pressure);
    if (brush.ribbon) {
        if (const TipMask *t = activePatternTip()) {
            const float thickness = std::clamp(brush.thickness, 0.05f, 1.0f);
            const float maxDim = float(std::max(t->width, t->height));
            if (maxDim > 0.0f) {
                const float tipLen = float(t->width);
                const float alongPx = (2.0f * radius * thickness) * (tipLen / maxDim);
                return std::max(0.5f, alongPx);
            }
        }
    }
    const float intervalFactor = dynamics.empty(DynParam::Interval)
                                     ? 1.0f
                                     : dynamics.factor(DynParam::Interval, readingsFor(pressure));
    const float spacing = std::max(0.01f, brush.spacing * intervalFactor);
    return std::max(0.5f, radius * 2.0f * spacing);
}

const TipMask *Painter::activePatternTip() const {
    if (!tips.empty()) {
        const size_t idx = std::min(size_t(std::max(0, patternStep_)), tips.size() - 1);
        return tips[idx].valid() ? &tips[idx] : (tip.valid() ? &tip : nullptr);
    }
    return tip.valid() ? &tip : nullptr;
}

bool Painter::selectPattern(int &outTipIndex, bool &outFlipH, bool &outFlipV) {
    outTipIndex = -1;
    outFlipH = false;
    outFlipV = false;

    const int count = !tips.empty() ? int(tips.size()) : (tip.valid() ? 1 : 0);
    const int step = patternStep_;
    const auto nextLcg = [this]() -> float {
        patternRng_ = patternRng_ * 0x41c64e6du + 0x12d687u;
        return float((patternRng_ >> 16) & 0x7fffu) * (1.0f / 32768.0f);
    };

    bool returnPass = false;
    if (count > 1) {
        switch (brush.patternOrder) {
        case 1: { // Reverse (ping-pong)
            const int period = count * 2 - 2;
            const int t = step % period;
            returnPass = (t >= count - 1);
            outTipIndex = returnPass ? (period - t) : t;
            break;
        }
        case 2: // Do not repeat (clamp to last)
            outTipIndex = std::min(step, count - 1);
            break;
        case 3: // Random
            outTipIndex = std::clamp(int(nextLcg() * float(count)), 0, count - 1);
            break;
        case 4: // Once
            if (step >= count) return false;
            outTipIndex = step;
            break;
        default: // Repeat
            outTipIndex = step % count;
            break;
        }
    } else if (count == 1) {
        if (brush.patternOrder == 4 && step >= 1) return false;
        outTipIndex = !tips.empty() ? 0 : -1;
    }

    const auto evalFlip = [&](int mode) -> bool {
        if (mode == 3) return true; // Always
        if (mode == 1) return nextLcg() < 0.5f; // Random
        if (mode == 2) return (count > 1 && brush.patternOrder == 1) ? returnPass : ((step & 1) != 0);
        return false;
    };
    outFlipH = evalFlip(brush.flipHorizontal);
    outFlipV = evalFlip(brush.flipVertical);
    ++patternStep_;
    return true;
}

// The readings one dab is shaped by: the pressure it is stamped at, and what the
// stroke knows of itself so far. Tilt, rotation and the wheel wait for the input
// layer to hand them over; until then they read as neutral.
void Painter::setStylusPose(float tiltXDeg, float tiltYDeg, float twistDeg, float wheel) {
    tiltX01_ = std::clamp(0.5f + tiltXDeg / 180.0f, 0.0f, 1.0f);
    tiltY01_ = std::clamp(0.5f + tiltYDeg / 180.0f, 0.0f, 1.0f);
    float normTwist = std::fmod(twistDeg, 360.0f);
    if (normTwist < 0.0f) normTwist += 360.0f;
    rotation01_ = std::clamp(normTwist / 360.0f, 0.0f, 1.0f);
    wheel01_ = std::clamp(0.5f + wheel * 0.5f, 0.0f, 1.0f);
}

SensorReadings Painter::readingsFor(float pressure) const {
    SensorReadings readings;
    readings.pressure = std::clamp(pressure, 0.0f, 1.0f);
    readings.speed = speed_;
    readings.tiltX = tiltX01_;
    readings.tiltY = tiltY01_;
    readings.rotation = rotation01_;
    readings.wheel = wheel01_;
    readings.distance = distance_;
    readings.time = std::max(0.0f, lastTime_ - startTime_);
    readings.direction = direction_;
    readings.random = random_;
    return readings;
}

// A cheap generator: a preset's jitter wants a spread, not a distribution.
float Painter::nextRandom() {
    rng_ = rng_ * 1664525u + 1013904223u;
    return float(rng_ >> 8) * (1.0f / 16777216.0f);
}

uint32_t Painter::jitterColor(uint32_t base, float hAmt, float sAmt, float lAmt, float subMix) {
    float r = float(base & 0xFFu) / 255.0f;
    float g = float((base >> 8) & 0xFFu) / 255.0f;
    float b = float((base >> 16) & 0xFFu) / 255.0f;
    const uint32_t a = base & 0xFF000000u;

    // Apply HSV jitter before blending toward the secondary colour.
    if (hAmt > 0.001f || sAmt > 0.001f || lAmt > 0.001f) {
        // RGB -> HSV; hue wraps around [0, 1), saturation is adjusted only for chromatic
        // colours (leaving pure greys neutral), and value clamps to [0, 1].
        const float maxC = std::max({r, g, b});
        const float minC = std::min({r, g, b});
        const float d = maxC - minC;
        float h = 0.0f;
        float s = maxC > 1e-5f ? (d / maxC) : 0.0f;
        float v = maxC;
        if (d > 1e-5f) {
            if (maxC == r) h = (g - b) / d + (g < b ? 6.0f : 0.0f);
            else if (maxC == g) h = (b - r) / d + 2.0f;
            else h = (r - g) / d + 4.0f;
            h /= 6.0f;
        }

        if (hAmt > 0.001f) {
            h += (nextRandom() * 2.0f - 1.0f) * 0.5f * std::clamp(hAmt, 0.0f, 1.0f);
            h = h - std::floor(h);
        }
        if (s > 0.0f && sAmt > 0.001f) {
            s = std::clamp(s + (nextRandom() * 2.0f - 1.0f) * std::clamp(sAmt, 0.0f, 1.0f), 0.0f, 1.0f);
        }
        if (lAmt > 0.001f) {
            v = std::clamp(v + (nextRandom() * 2.0f - 1.0f) * 0.5f * std::clamp(lAmt, 0.0f, 1.0f), 0.0f, 1.0f);
        }

        // HSV -> RGB
        if (s <= 1e-5f) {
            r = g = b = v;
        } else {
            const float hs = h * 6.0f;
            const int sector = int(std::floor(hs)) % 6;
            const float f = hs - std::floor(hs);
            const float p = v * (1.0f - s);
            const float q = v * (1.0f - s * f);
            const float t = v * (1.0f - s * (1.0f - f));
            switch (sector) {
            case 0: r = v; g = t; b = p; break;
            case 1: r = q; g = v; b = p; break;
            case 2: r = p; g = v; b = t; break;
            case 3: r = p; g = q; b = v; break;
            case 4: r = t; g = p; b = v; break;
            default: r = v; g = p; b = q; break;
            }
        }
    }

    if (subMix > 0.001f) {
        const float sr = float(subColor & 0xFFu) / 255.0f;
        const float sg = float((subColor >> 8) & 0xFFu) / 255.0f;
        const float sb = float((subColor >> 16) & 0xFFu) / 255.0f;
        const float mix = nextRandom() * std::clamp(subMix, 0.0f, 1.0f);
        r = r + (sr - r) * mix;
        g = g + (sg - g) * mix;
        b = b + (sb - b) * mix;
    }

    const uint32_t rb = static_cast<uint32_t>(std::clamp(std::lround(r * 255.0f), 0l, 255l));
    const uint32_t gb = static_cast<uint32_t>(std::clamp(std::lround(g * 255.0f), 0l, 255l));
    const uint32_t bb = static_cast<uint32_t>(std::clamp(std::lround(b * 255.0f), 0l, 255l));
    return a | rb | (gb << 8) | (bb << 16);
}

bool Painter::resolveDab(float x, float y, float pressure, Dab &out) {
    if (!mask_.valid() || !target_) return false;
    random_ = nextRandom();   // a jitter wants a fresh value per dab
    const float p = std::clamp(pressure, 0.0f, 1.0f);
    float radius = radiusFor(p);
    int tipIndex = -1;
    bool flipH = false;
    bool flipV = false;
    if (!selectPattern(tipIndex, flipH, flipV)) return false;
    const bool hasTip = !tips.empty() || tip.valid();
    // A soft brush widens its radius by 1.5 - hardness / 2 (its profile falls off inside
    // the size the panel shows); a bitmap tip ignores hardness.
    const bool soft = !hasTip && brush.hardness < 0.99999999f;
    if (soft) radius *= 1.5f - 0.5f * std::clamp(brush.hardness, 0.0f, 1.0f);
    // The visible width, which is what the taper continues from at the lift.
    lastRadius_ = radius;
    // At the end of the taper the radius has already come to nothing, so a zero
    // pressure sample adds nothing there.
    if (radius <= 0.0f) return false;
    const SensorReadings readings = readingsFor(p);
    lastReadings_ = readings;
    const float density = dynamics.empty(DynParam::Opacity)
                              ? 1.0f
                              : dynamics.factor(DynParam::Opacity, readings);
    const float strokeOpacity = dynamics.empty(DynParam::StrokeOpacity)
                                    ? 1.0f
                                    : dynamics.factor(DynParam::StrokeOpacity, readings);
    float flow = density * strokeOpacity * brush.opacity * brush.flow * inOutFlowFactor();
    const float thicknessFactor = dynamics.empty(DynParam::Thickness)
                                      ? 1.0f
                                      : dynamics.factor(DynParam::Thickness, readings);
    float dabThickness = std::clamp(brush.thickness * thicknessFactor, 0.05f, 1.0f);
    // Keep flattened dabs at least one pixel thick when the diameter is small.
    const float diam = radius * 2.0f;
    if (dabThickness * diam < 1.0f)
        dabThickness = diam >= 1.0f ? (1.0f / diam) : 1.0f;
    const float intervalFactor = dynamics.empty(DynParam::Interval)
                                     ? 1.0f
                                     : dynamics.factor(DynParam::Interval, readings);
    const float effectiveSpacing = std::max(0.01f, brush.spacing * intervalFactor);
    // Adjust by interval: scales flow down below a third of a radius and compensates for
    // flattening; skipped when tips are blended by darken.
    if (brush.adjustDensityByGap && !brush.blendTipsByDarken) {
        if (effectiveSpacing < 0.33f) flow *= effectiveSpacing * 3.0f;
        if (dabThickness < 1.0f) flow /= dabThickness;
    }
    flow = std::clamp(flow, 0.0f, 1.0f);
    // A dab under one pixel keeps its weight in the flow and lands one pixel wide.
    if (radius < 1.0f && (soft || brush.antialias != 0)) {
        flow *= brush.atLeastOnePixel ? std::max(0.51f, radius) : radius;
        radius = 1.0f;
    }

    float turn = brush.angle
                 + (dynamics.empty(DynParam::Angle) ? 0.0f
                                                    : dynamics.factor(DynParam::Angle, readings));
    if (brush.rotationRandom > 0.0f)
        turn += (nextRandom() - 0.5f) * brush.rotationRandom;
    if (brush.ribbon)
        turn += direction_;
    if (brush.thickness < 0.999f && brush.thicknessDirection == 1)
        turn += 0.25f; // 90 deg vertical squeeze
    const float angle = turn * kTwoPi;
    float offsetX = 0.0f, offsetY = 0.0f;
    if (brush.scatter > 0.0f) {
        const float shape = dynamics.empty(DynParam::Scatter)
                                ? 1.0f
                                : dynamics.factor(DynParam::Scatter, readings);
        const float reach = brush.scatter * shape * radius;
        const float heading = nextRandom() * kTwoPi;
        offsetX = reach * std::cos(heading);
        offsetY = reach * std::sin(heading);
    }
    ++dabIndex_;
    const float textureDepth =
        dynamics.empty(DynParam::TextureDepth) ? 1.0f
                                               : dynamics.factor(DynParam::TextureDepth, readings);
    out = Dab{x + offsetX, y + offsetY, radius, flow, angle, dabThickness,
              flipH, flipV, textureDepth, tipIndex};
    return true;
}

void Painter::flushDabBatch() {
    if (pendingDabs_.empty() || !engine_ || !target_) return;
    const IntRect r = engine_->dabBatch(pendingDabs_.data(), pendingDabs_.size());
    if (!r.empty()) {
        // Mark only the tiles touched by actual dabs rather than the entire axis-aligned
        // bounding box of a fast diagonal sweep across the canvas.
        const float pad = antialiasBand(brush.antialias) * 0.5f + 1.0f;
        int prevTx0 = 1, prevTy0 = 1, prevTx1 = 0, prevTy1 = 0;
        for (const Dab& d : pendingDabs_) {
            const float reach = d.radius + pad;
            const int x0 = static_cast<int>(std::floor(d.x - reach));
            const int y0 = static_cast<int>(std::floor(d.y - reach));
            const int x1 = static_cast<int>(std::ceil(d.x + reach)) + 1;
            const int y1 = static_cast<int>(std::ceil(d.y + reach)) + 1;
            if (x1 <= x0 || y1 <= y0) continue;
            const int tx0 = tileOf(x0);
            const int ty0 = tileOf(y0);
            const int tx1 = tileOf(x1 - 1);
            const int ty1 = tileOf(y1 - 1);
            if (tx0 == prevTx0 && ty0 == prevTy0 && tx1 == prevTx1 && ty1 == prevTy1) continue;
            prevTx0 = tx0;
            prevTy0 = ty0;
            prevTx1 = tx1;
            prevTy1 = ty1;
            target_->markDirty(x0, y0, x1, y1);
        }
    }
    pendingDabs_.clear();
}

namespace {

// Blends two colours through the mixing space when perceptual mixing is on, and straight
// in the code values when it is off.
inline void blendColors(float r1, float g1, float b1, float r2, float g2, float b2, float t,
                        bool perceptual, int linearity, float &ro, float &go, float &bo) {
    t = std::clamp(t, 0.0f, 1.0f);
    if (!perceptual) {
        ro = r1 + (r2 - r1) * t;
        go = g1 + (g2 - g1) * t;
        bo = b1 + (b2 - b1) * t;
        return;
    }
    float x1, y1, z1, x2, y2, z2;
    mixSpaceTo(r1, g1, b1, linearity, x1, y1, z1);
    mixSpaceTo(r2, g2, b2, linearity, x2, y2, z2);
    mixSpaceFrom(x1 + (x2 - x1) * t, y1 + (y2 - y1) * t, z1 + (z2 - z1) * t, linearity, ro, go,
                 bo);
}

} // namespace

float Painter::wetPickup(float x, float y, float radius, float flow) {
    Document *doc = target_ ? target_->document() : nullptr;
    const float stretch = std::clamp(brush.colorStretch, 0.0f, 1.0f);
    // Running color picks the colour up softly: the footprint is box-blurred by the brush's
    // blur - its own value when the radius is linked to it, 0.3 of the dab's size otherwise -
    // and mixed back towards the sharp footprint by the stretch.
    int blurRadius = 0;
    if (brush.colorMixingMode == 1) {
        float blurValue = brush.blur;
        if (!dynamics.empty(DynParam::Blur))
            blurValue *= dynamics.factor(DynParam::Blur, lastReadings_);
        blurRadius = static_cast<int>(std::lround(brush.blurLinkSize ? blurValue
                                                                     : 0.3f * 2.0f * radius));
        if (blurRadius < 1) blurRadius = 0;
    }
    const uint32_t sampled = doc ? doc->sampleActiveLayerMix(x, y, radius, brush.hardness,
                                                             blurRadius, stretch)
                                 : 0u;
    wetSampleA_ = float((sampled >> 24) & 0xFFu) / 255.0f;
    wetSampleR_ = float(sampled & 0xFFu) / 255.0f;
    wetSampleG_ = float((sampled >> 8) & 0xFFu) / 255.0f;
    wetSampleB_ = float((sampled >> 16) & 0xFFu) / 255.0f;

    // Running color and Smear scale dab flow by density; Blend drives its alpha ceiling from
    // density instead of reducing per-dab flow.
    const float densityFactor = dynamics.empty(DynParam::DensityOfPaint)
                                    ? 1.0f
                                    : dynamics.factor(DynParam::DensityOfPaint, lastReadings_);
    const float density = std::clamp(brush.densityOfPaint * densityFactor, 0.02f, 1.0f);
    if (brush.colorMixingMode != 0)
        flow *= density;
    if (brush.colorMixingMode == 2 && pickupValid_)
        // Smear carries no ink of its own: its coating follows the pickup it has.
        flow *= std::clamp(pickupA_, 0.1f, 1.0f);
    return flow;
}

// The mix plane's leaf for one dab. Every pixel the dab covers moves the colour the brush
// carries there and the coverage that holds it the way the brush's mode does: Blend meets the
// ink by the coverage weight (half at a full footprint) and builds coverage towards the blend
// ceiling driven by the sink alpha average and density; Running color moves towards the colour
// this dab picked through the amount of paint; and Smear moves towards the colour it carries.
// What the plane held under the dab, weighted by its own coverage, is the dab's average - the
// pickup the stroke follows through a 50 ms filter.
void Painter::wetMixPlane(const IntRect &rect, uint32_t inkColor, float flowScale) {
    if (!mixPlaneActive_ || !dabMask_.valid() || rect.empty() || flowScale <= 0.0f) return;
    Document *doc = target_ ? target_->document() : nullptr;
    if (!doc) return;

    const float inkR = float(inkColor & 0xFFu) / 255.0f;
    const float inkG = float((inkColor >> 8) & 0xFFu) / 255.0f;
    const float inkB = float((inkColor >> 16) & 0xFFu) / 255.0f;
    const float amountFactor = dynamics.empty(DynParam::AmountOfPaint)
                                   ? 1.0f
                                   : dynamics.factor(DynParam::AmountOfPaint, lastReadings_);
    const float amount = std::clamp(brush.amountOfPaint * amountFactor, 0.0f, 1.0f);
    const float densityFactor = dynamics.empty(DynParam::DensityOfPaint)
                                    ? 1.0f
                                    : dynamics.factor(DynParam::DensityOfPaint, lastReadings_);
    const float density = std::clamp(brush.densityOfPaint * densityFactor, 0.02f, 1.0f);
    const float opacityFactor = dynamics.empty(DynParam::StrokeOpacity)
                                    ? 1.0f
                                    : dynamics.factor(DynParam::StrokeOpacity, lastReadings_);
    const int mode = brush.colorMixingMode;
    const float baseCeiling = std::clamp(brush.opacity * opacityFactor, 0.0f, 1.0f);
    // In Blend mode, the coverage ceiling mixes the carried sink alpha average toward full
    // coverage by the density so strokes over transparent pixels build up smoothly.
    const float sinkA = pickupValid_ ? pickupA_ : wetSampleA_;
    const float ceiling = (mode == 0)
                              ? std::clamp(sinkA + (1.0f - sinkA) * density, 0.0f, 1.0f)
                              : baseCeiling;

    // Incoming colour: Running color mixes the picked sample with the ink by the amount of
    // paint; Blend weights the carried sink average against the ink by (1 - amount^2) * sinkA
    // versus amount^2.
    float mixR = inkR, mixG = inkG, mixB = inkB;
    if (mode == 0 && amount < 0.99999999f) {
        if (amount <= 1e-8f) {
            if (sinkA > 0.0f) {
                mixR = pickupValid_ ? pickupR_ : wetSampleR_;
                mixG = pickupValid_ ? pickupG_ : wetSampleG_;
                mixB = pickupValid_ ? pickupB_ : wetSampleB_;
            }
        } else if (sinkA > 0.0f) {
            const float avgR = pickupValid_ ? pickupR_ : wetSampleR_;
            const float avgG = pickupValid_ ? pickupG_ : wetSampleG_;
            const float avgB = pickupValid_ ? pickupB_ : wetSampleB_;
            const float a2 = amount * amount;
            const float wSink = (1.0f - a2) * sinkA;
            const float wInk = a2;
            const float tInk = wInk / (wSink + wInk);
            blendColors(avgR, avgG, avgB, inkR, inkG, inkB, tInk, brush.perceptualMixing,
                        brush.lmsLinearity, mixR, mixG, mixB);
        }
    } else if (mode == 1) {
        blendColors(wetSampleR_, wetSampleG_, wetSampleB_, inkR, inkG, inkB, amount,
                    brush.perceptualMixing, brush.lmsLinearity, mixR, mixG, mixB);
    }
    // Smear's carried colour: what the sink averaged last, or the sample it picked when the
    // stroke has nothing carried yet.
    const float tripleR = tripleValid_ ? tripleR_ : wetSampleR_;
    const float tripleG = tripleValid_ ? tripleG_ : wetSampleG_;
    const float tripleB = tripleValid_ ? tripleB_ : wetSampleB_;
    // Running color's coverage target: the sample's own coverage through the density.
    const float target = wetSampleA_ + (ceiling - wetSampleA_) * density;

    // The sink: what the plane holds under this dab, weighted by its own coverage.
    float sumW = 0.0f, sumR = 0.0f, sumG = 0.0f, sumB = 0.0f;
    int count = 0;

    const TileGrid<1, float> &dabTiles = dabMask_.tiles();
    for (int ty = tileOf(rect.y0); ty <= tileOf(rect.y1 - 1); ++ty) {
        for (int tx = tileOf(rect.x0); tx <= tileOf(rect.x1 - 1); ++tx) {
            const TileGrid<1, float>::Tile *dab = dabTiles.tile(tx, ty);
            if (!dab) continue;
            TileGrid<4, float>::Tile *plane = mixPlane_.tile(tx, ty);
            TileGrid<4, float>::Tile *base = postTexActive_ ? wetBase_.tile(tx, ty) : nullptr;
            if (!plane) {
                // First dab to reach this tile: the plane starts as the canvas holds it.
                TileGrid<4, float>::Tile &fresh = mixPlane_.ensureTile(tx, ty);
                TileGrid<4, float>::Tile *freshBase =
                    postTexActive_ ? &wetBase_.ensureTile(tx, ty) : nullptr;
                for (int py = 0; py < kTileSize; ++py) {
                    for (int px = 0; px < kTileSize; ++px) {
                        const int gx = tx * kTileSize + px, gy = ty * kTileSize + py;
                        float cr = 0.0f, cg = 0.0f, cb = 0.0f, ca = 0.0f;
                        doc->activeLayerPixel(gx, gy, cr, cg, cb, ca);
                        const size_t off = TileGrid<4, float>::tileOffset(gx, gy);
                        float *d = fresh.data() + off;
                        d[0] = cr;
                        d[1] = cg;
                        d[2] = cb;
                        d[3] = ca;
                        if (freshBase) {
                            float *b = freshBase->data() + off;
                            b[0] = cr;
                            b[1] = cg;
                            b[2] = cb;
                            b[3] = ca;
                        }
                    }
                }
                plane = &fresh;
                base = freshBase;
            }
            (void)base;
            float *ptData = nullptr;
            if (postTexActive_) {
                postTexMask_.mutableTiles().include(tx * kTileSize, ty * kTileSize);
                ptData = postTexMask_.mutableTiles().ensureTile(tx, ty).data();
            }
            const int row0 = std::max(rect.y0, ty * kTileSize);
            const int row1 = std::min(rect.y1, (ty + 1) * kTileSize);
            const int col0 = std::max(rect.x0, tx * kTileSize);
            const int col1 = std::min(rect.x1, (tx + 1) * kTileSize);
            for (int y = row0; y < row1; ++y) {
                const size_t maskRow = size_t(y - ty * kTileSize) * kTileSize;
                for (int x = col0; x < col1; ++x) {
                    const size_t lo = maskRow + static_cast<size_t>(x - tx * kTileSize);
                    const float dabCov = (*dab)[lo];
                    if (dabCov <= 0.0f) continue;
                    const float cov = dabCov * flowScale;
                    if (ptData) {
                        const float prev = ptData[lo];
                        ptData[lo] = std::min(1.0f, prev + (1.0f - prev) * cov);
                    }
                    float *p = plane->data() + TileGrid<4, float>::tileOffset(x, y);
                    float &ar = p[0], &ag = p[1], &ab = p[2], &cell = p[3];
                    if (cell > 0.0f) {
                        sumW += cell;
                        sumR += ar * cell;
                        sumG += ag * cell;
                        sumB += ab * cell;
                    }
                    ++count;
                    if (mode == 0) {
                        // Blend: the carried colour meets the incoming colour by the coverage
                        // weight.
                        const float w = cell > 0.0f ? cell / (cov * ceiling + cell) : 0.0f;
                        if (cell > 0.0f) {
                            ar = mixR + (ar - mixR) * w;
                            ag = mixG + (ag - mixG) * w;
                            ab = mixB + (ab - mixB) * w;
                        } else {
                            ar = mixR;
                            ag = mixG;
                            ab = mixB;
                        }
                        cell = cell + (ceiling - cell) * cov;
                    } else if (mode == 1) {
                        // Running color: the carried colour moves towards the picked colour and
                        // the coverage towards the sample's own coverage through the density.
                        const float w = cell > 0.0f ? cell / (cov * ceiling + cell) : 0.0f;
                        if (cell > 0.0f) {
                            ar = mixR + (ar - mixR) * w;
                            ag = mixG + (ag - mixG) * w;
                            ab = mixB + (ab - mixB) * w;
                        } else {
                            ar = mixR;
                            ag = mixG;
                            ab = mixB;
                        }
                        cell = cell + (target - cell) * cov;
                    } else {
                        // Smear: the coverage climbs towards the ceiling and the carried colour
                        // moves towards the triple by the share the coverage gave it.
                        const float u = std::min(1.0f, ceiling * cov);
                        if (cell <= 0.0f || u >= 1.0f) {
                            cell = u;
                            ar = tripleR; ag = tripleG; ab = tripleB;
                        } else {
                            const float nv = cell < ceiling ? cell + (ceiling - cell) * cov : cell;
                            cell = nv;
                            const float w = nv > 0.0f ? u / nv : 1.0f;
                            ar = ar + (tripleR - ar) * w;
                            ag = ag + (tripleG - ag) * w;
                            ab = ab + (tripleB - ab) * w;
                        }
                    }
                }
            }
            if (ptData)
                postTexMask_.mergeBounds(IntRect{col0, row0, col1, row1});
        }
    }

    // The sink's average is the pickup: a first-order filter with a 50 ms constant over the
    // dabs' averages, so a slow drag carries the colour it had and a fast one arrives.
            if (count > 0 && sumW > 0.000001f) {
        const float avgR = sumR / sumW, avgG = sumG / sumW, avgB = sumB / sumW;
        const float avgW = sumW / float(count);
        const float dt = (lastTime_ - pickupTime_) * 0.001f;
        const float take = dt > 0.0f ? 0.05f / (dt + 0.05f) : 1.0f;
        if (!pickupValid_) {
            pickupR_ = avgR;
            pickupG_ = avgG;
            pickupB_ = avgB;
            pickupA_ = avgW;
            pickupValid_ = true;
        } else {
            blendColors(pickupR_, pickupG_, pickupB_, avgR, avgG, avgB, take,
                        brush.perceptualMixing, brush.lmsLinearity, pickupR_, pickupG_,
                        pickupB_);
            pickupA_ = pickupA_ + (avgW - pickupA_) * take;
        }
        pickupTime_ = lastTime_;
        // Smear's carried colour: the average, blended with the colour it already carried by
        // the coverage that average held.
        if (mode == 2) {
            if (amount <= 0.0001f || !tripleValid_) {
                tripleR_ = pickupR_;
                tripleG_ = pickupG_;
                tripleB_ = pickupB_;
            } else {
                const float w = (1.0f - amount) * pickupA_;
                const float k = 1.0f / (amount + w);
                tripleR_ = (w * pickupR_ + amount * tripleR_) * k;
                tripleG_ = (w * pickupG_ + amount * tripleG_) * k;
                tripleB_ = (w * pickupB_ + amount * tripleB_) * k;
            }
            tripleValid_ = true;
        }
    }
}

void Painter::stampDualAt(float x, float y, float pressure) {
    if (!brush.dualBrushEnabled || !dualMask_.valid()) return;
    const float p = std::clamp(pressure, 0.0f, 1.0f);
    const float dualDiameter = brush.dualLinkMainSize
                                   ? std::max(1.0f, radiusFor(p) * 2.0f)
                                   : std::max(1.0f, brush.dualBrushSize);
    const float r = dualDiameter * 0.5f;
    float ox = 0.0f, oy = 0.0f;
    if (brush.dualScatter > 0.0f) {
        const float reach = brush.dualScatter * r;
        const float ang = nextRandom() * kTwoPi;
        ox = std::cos(ang) * reach;
        oy = std::sin(ang) * reach;
    }
    const float angle = brush.dualAngle * kTwoPi;
    const float dualFlow = std::clamp(brush.dualFlow, 0.0f, 1.0f);
    if (dualTip.valid()) {
        dualMask_.stampTip(x + ox, y + oy, r, dualTip.alpha.data(), dualTip.width, dualTip.height,
                           dualFlow, angle, {}, brush.dualThickness, false, false);
    } else if (brush.dualThickness < 0.999f) {
        dualMask_.stampEllipse(x + ox, y + oy, r, brush.dualThickness, angle, brush.dualHardness,
                               dualFlow, antialiasBand(brush.antialias));
    } else {
        dualMask_.stamp(x + ox, y + oy, r, brush.dualHardness, dualFlow, antialiasBand(brush.antialias));
    }
}

void Painter::emitDabsAt(float x, float y, float pressure, bool collectBatch) {
    if (!inOutReplay_ && needsInOutReplay()) {
        if (hasPrevDab_)
            dabArc_ += float(std::hypot(x - prevDabX_, y - prevDabY_));
        prevDabX_ = x;
        prevDabY_ = y;
        hasPrevDab_ = true;
        recordedDabs_.push_back(InOutNode{x, y, pressure, lastTime_, speed_, direction_,
                                          tiltX01_, tiltY01_, rotation01_, wheel01_, dabArc_});
    }
    if (brush.dualBrushEnabled)
        stampDualAt(x, y, pressure);

    if (!brush.sprayingEnabled) {
        Dab d;
        if (!resolveDab(x, y, pressure, d)) return;
        if (collectBatch) pendingDabs_.push_back(d);
        else stampShape(d);
        return;
    }

    // Multi-particle spraying: spawn N particles inside the burst radius using the
    // two-draw radial bias shaping and optional per-particle size and angle effectors.
    const float pClamped = std::clamp(pressure, 0.0f, 1.0f);
    const float sprayRadius = radiusFor(pClamped);
    if (sprayRadius <= 0.0f) return;
    const SensorReadings burstReadings = readingsFor(pClamped);
    const float densityScale = dynamics.empty(DynParam::SprayDensity)
                                   ? 1.0f
                                   : dynamics.factor(DynParam::SprayDensity, burstReadings);
    const int count = std::max(1, int(std::lround(float(brush.particleDensity) * densityScale)));
    const float pDiam = brush.particleSizeLinkBrush
                            ? std::max(1.0f, sprayRadius)
                            : std::max(1.0f, brush.particleSize);
    const float basePRadius = pDiam * 0.5f;
    const float bias = std::clamp(brush.sprayDeviation * 2.0f - 1.0f, -1.0f, 1.0f);
    const Dynamic* spraySizeRand = dynamics.find(DynParam::SpraySize, Sensor::Random);
    float spraySizeNonRand = 1.0f;
    for (const Dynamic& dyn : dynamics.forParam(DynParam::SpraySize)) {
        if (dyn.sensor == Sensor::Random) continue;
        float xVal = burstReadings.value(dyn.sensor);
        if (dyn.range > 0.0f) xVal = std::clamp(xVal / dyn.range, 0.0f, 1.0f);
        spraySizeNonRand *= dyn.curve.value(xVal);
    }

    for (int i = 0; i < count; ++i) {
        Dab d;
        if (!resolveDab(x, y, pressure, d)) continue;
        float f = 1.0f;
        if (bias > -1.0f) {
            const float r1 = nextRandom();
            const float r2 = nextRandom();
            if (bias <= 0.0f) {
                f = std::max(r1, r2) * (bias + 1.0f) - bias;
            } else {
                const float span = 1.0f - bias;
                if (r1 <= span) {
                    f = (span * r1 <= r2) ? (span * r2) : r1;
                } else if ((1.0f - r1) / bias <= r2) {
                    f = 1.0f - r2 * bias;
                } else {
                    f = r1;
                }
            }
        }
        const float theta = nextRandom() * kTwoPi;
        const float dx = std::cos(theta) * sprayRadius * f;
        const float dy = std::sin(theta) * sprayRadius * f;
        d.x = x + dx;
        d.y = y + dy;
        float pRadius = basePRadius * spraySizeNonRand;
        if (spraySizeRand) {
            pRadius *= spraySizeRand->curve.value(nextRandom());
        }
        d.radius = std::max(0.5f, pRadius);
        if ((brush.sprayRotationEffector & 0x01) != 0) {
            float turn = brush.sprayRotationBase;
            if ((brush.sprayRotationEffector & 0x100) != 0) {
                turn += std::atan2(dy, dx) / kTwoPi + 0.5f;
            } else if ((brush.sprayRotationEffector & 0x40) != 0) {
                turn += direction_;
            }
            if ((brush.sprayRotationEffector & 0x80) != 0 && brush.sprayRotationRandom > 0.0f) {
                turn += nextRandom() * brush.sprayRotationRandom;
            }
            turn = turn - std::floor(turn);
            d.angle = turn * kTwoPi;
        } else if (brush.particleDirectionRandom) {
            d.angle = nextRandom() * kTwoPi;
        }
        if (collectBatch) pendingDabs_.push_back(d);
        else stampShape(d);
    }
}

void Painter::stamp(float x, float y, float pressure) {
    emitDabsAt(x, y, pressure, false);
}

bool Painter::hasPostStrokeTexture() const {
    return brush.texture.valid() && brush.textureDepth > 0.0f && !brush.textureApplyPerPlot;
}

void Painter::applyPostStrokeWetTexture() {
    if (!target_ || !target_->valid() || postTexMask_.bounds().empty()) return;
    const DabTexture postTex = brush.dabTexture(postTexDepth_, brush.opacity);
    if (!postTex.active()) return;

    const IntRect b = postTexMask_.bounds();
    for (int ty = tileOf(b.y0); ty <= tileOf(b.y1 - 1); ++ty) {
        const int row0 = std::max(b.y0, ty * kTileSize);
        const int row1 = std::min(b.y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(b.x0); tx <= tileOf(b.x1 - 1); ++tx) {
            const TileGrid<1, float>::Tile *maskTile = postTexMask_.tiles().tile(tx, ty);
            const TileGrid<4, float>::Tile *planeTile = mixPlane_.tile(tx, ty);
            TileGrid<4, float>::Tile *baseTile = wetBase_.tile(tx, ty);
            if (!maskTile || !planeTile || !baseTile) continue;
            const int col0 = std::max(b.x0, tx * kTileSize);
            const int col1 = std::min(b.x1, (tx + 1) * kTileSize);
            for (int y = row0; y < row1; ++y) {
                for (int x = col0; x < col1; ++x) {
                    const size_t mo = TileGrid<1, float>::tileOffset(x, y);
                    const float cov = (*maskTile)[mo];
                    if (cov <= 0.0f) continue;
                    const float shaped = std::clamp(
                        postTex.modulate(cov, float(x) + 0.5f, float(y) + 0.5f), 0.0f, 1.0f);
                    const float w = cov > 1e-6f ? std::clamp(shaped / cov, 0.0f, 1.0f) : 0.0f;
                    const size_t po = TileGrid<4, float>::tileOffset(x, y);
                    const float *m = planeTile->data() + po;
                    float *o = baseTile->data() + po;
                    const float ba = o[3];
                    const float ma = m[3];
                    if (ba <= 1e-6f) {
                        o[0] = m[0];
                        o[1] = m[1];
                        o[2] = m[2];
                        o[3] = ma * w;
                    } else {
                        const float oa = ba + (ma - ba) * w;
                        if (oa <= 1e-6f) {
                            o[0] = o[1] = o[2] = o[3] = 0.0f;
                        } else {
                            const float inv = 1.0f / oa;
                            o[0] = (o[0] * ba * (1.0f - w) + m[0] * ma * w) * inv;
                            o[1] = (o[1] * ba * (1.0f - w) + m[1] * ma * w) * inv;
                            o[2] = (o[2] * ba * (1.0f - w) + m[2] * ma * w) * inv;
                            o[3] = oa;
                        }
                    }
                }
            }
        }
    }
    target_->markDirty(b.x0, b.y0, b.x1, b.y1);
    target_->commitLiveColour(target_->activeIndex(), postTexMask_, wetBase_, 1.0f,
                              hasInks_ ? inks_ : nullptr, brush.blend);
}

void Painter::stampShape(const Dab &dab) {
    if (!engine_ || !target_ || !mask_.valid()) return;
    if (buildUp_ && !dabMask_.valid()) return;
    Dab effective = dab;
    if (hasPostStrokeTexture()) postTexDepth_ = effective.textureDepth;
    uint32_t dabColor = color_;
    if (buildUp_ && !erase_) {
        if (brush.colorMixing) {
            effective.flow = wetPickup(effective.x, effective.y, effective.radius, effective.flow);
            if (effective.flow <= 0.001f) return;
        }
        if (brush.colorJitterPerDab) {
            dabColor = jitterColor(dabColor, brush.jitterHue, brush.jitterSaturation,
                                   brush.jitterLuminosity, brush.jitterSubColor);
        }
    }
    if (buildUp_) {
        // The mask carries the dab's shape and the deposit lives in the accumulator: a dab
        // too faint for one level of the mask still counts towards the whole levels the next
        // dabs complete, which is what a light touch on a brush with a near-zero flow needs.
        if (antiOverflowActive_)
            dabMask_.clipToRegion(antiOverflowAllowed_);
        const float deposit = effective.flow;
        // A per-dab textured stroke hands its flow to the stamp so the pattern reads the
        // coverage already scaled by it without applying deposit a second time.
        const bool textured = brush.textureApplyPerPlot && brush.texture.valid() &&
                              brush.textureDepth > 0.0f && effective.textureDepth > 0.0f;
        effective.flow = textured ? deposit : 1.0f;
        const IntRect r = engine_->dab(effective);
        if (r.empty()) return;
        if (mixPlaneActive_) {
            // Wet mixing updates the plane in-place using flow-scaled coverage and writes
            // the resulting straight RGBA back directly without src-over stacking.
            wetMixPlane(r, dabColor, textured ? 1.0f : deposit);
            target_->markDirty(r.x0, r.y0, r.x1, r.y1);
            target_->commitLiveColour(target_->activeIndex(), dabMask_, mixPlane_,
                                      float((dabColor >> 24) & 0xFFu) / 255.0f,
                                      hasInks_ ? inks_ : nullptr, brush.blend);
            dabMask_.clearRect(r);
            return;
        }
        if (accumulateDeposit(r, textured ? 1.0f : deposit)) {
            target_->markDirty(r.x0, r.y0, r.x1, r.y1);
            target_->commitLive(target_->activeIndex(), dabMask_, dabColor, erase_,
                                hasInks_ ? inks_ : nullptr, brush.blend);
        }
        dabMask_.clearRect(r);
        return;
    }
    const IntRect r = engine_->dab(effective);
    if (r.empty()) return;
    target_->markDirty(r.x0, r.y0, r.x1, r.y1);
    // The mask accumulates the stroke; it composites at the end.
}

// Adds one dab's shape to what the stroke has waiting and leaves in `dabMask_` the coverage
// to composite. On 8-bit layers the fractional sub-level stays in `deposit_` so faint flows
// accumulate across dabs instead of rounding to zero; deeper layers pass exact float coverage.
bool Painter::accumulateDeposit(const IntRect &rect, float flow) {
    if (flow <= 0.0f || rect.empty()) return false;
    bool any = false;
    const bool quantize8 =
        !target_ || !target_->document() ||
        target_->document()->pixelFormat().depth == ChannelDepth::Int8;
    TileGrid<1, float> &shape = dabMask_.mutableTiles();
    for (int ty = tileOf(rect.y0); ty <= tileOf(rect.y1 - 1); ++ty) {
        const int row0 = std::max(rect.y0, ty * kTileSize);
        const int row1 = std::min(rect.y1, (ty + 1) * kTileSize);
        for (int tx = tileOf(rect.x0); tx <= tileOf(rect.x1 - 1); ++tx) {
            TileGrid<1, float>::Tile *dab = shape.tile(tx, ty);
            if (!dab) continue;   // the dab did not reach this tile
            const int col0 = std::max(rect.x0, tx * kTileSize);
            const int col1 = std::min(rect.x1, (tx + 1) * kTileSize);
            float *waiting = quantize8 ? deposit_.ensureTile(tx, ty).data() : nullptr;
            for (int y = row0; y < row1; ++y) {
                const size_t row = TileGrid<1, float>::tileOffset(col0, y);
                for (int x = 0; x < col1 - col0; ++x) {
                    const size_t at = row + static_cast<size_t>(x);
                    const float c = dab->data()[at];
                    if (c <= 0.0f) continue;
                    if (!quantize8) {
                        const float level = std::clamp(c * flow, 0.0f, 1.0f);
                        dab->data()[at] = level;
                        any = any || level > 0.0f;
                    } else {
                        const float reached = waiting[at] + c * 255.0f * flow;
                        const float whole = std::floor(reached);
                        waiting[at] = reached - whole;
                        const float level =
                            whole <= 0.0f ? 0.0f : std::min(whole, 255.0f) / 255.0f;
                        dab->data()[at] = level;
                        any = any || level > 0.0f;
                    }
                }
            }
        }
    }
    return any;
}

// Hands the in-progress stroke to the document, which shows it over the layer
// it targets: exactly what committing it will produce. A build-up stroke is already
// in the layer, dab by dab, so there is nothing to show over it.
void Painter::updatePreview() {
    if (!target_ || !target_->valid() || !mask_.valid()) return;
    if (buildUp_) return;
    StrokePreview p;
    p.mask = &mask_;
    p.color = color_;
    p.hasInks = hasInks_;
    if (hasInks_)
        for (int i = 0; i < 4; ++i) p.inks[i] = inks_[i];
    p.layer = target_->activeIndex();
    p.erase = erase_;
    p.gpuStrokePool = raster_ ? raster_->residentGpuStrokePool() : nullptr;
    p.gpuResidentMask = (p.gpuStrokePool != nullptr);
    target_->publish(p);
}

} // namespace prisma
