#ifndef PRISMA_PAINT_PENFILTER_H
#define PRISMA_PAINT_PENFILTER_H

#include <algorithm>
#include <array>
#include <cmath>

namespace prisma {

// Smooths the pen the way a stabilizer does, and lets a stroke thin to a point
// when the pen leaves the tablet.
//
// One mechanism behind both: the recent raw samples are averaged over a window,
// and that window is what trails the pen. Averaging is the only thing that
// takes tremor out - interpolation passes through the same sloppy points - and
// the trail it costs is what a fast stroke feels as ink lagging the hand, so
// the window grows with the stabilizer setting and can let go again as the hand
// speeds up.
//
// The end of a stroke falls out of the same trail. When the pen lifts the
// correction is not finished: it stays in its release state, and every sample
// the pen still reports - a stylus hovering after the tip came up - is fed
// through the same window, so the line keeps gliding along the curve the hand
// is still drawing. When no more samples come the release is drained out over
// the position the pen stopped at.
//
// The scales are Manga Studio's Correction ones: stabilizer 0..15, taper 0..8,
// and its second checkbox as `adjustBySpeed`.
class PenFilter {
public:
    struct Sample {
        float x = 0.0f, y = 0.0f, pressure = 1.0f;
        float time = 0.0f;   // milliseconds; 0 when the caller has no clock
    };

    struct Config {
        int stabilizer = 0;       // 0..15
        int taper = 0;            // 0, 2, 4, 6 or 8
        bool adjustBySpeed = false;
    };

    // The most points one release can leave: the window plus the passes that
    // finish draining it, with room to spare.
    static constexpr int kMaxRelease = 64;

    void begin(const Config& config, float x, float y, float pressure, float time = 0.0f);

    // Appends a sample and hands back the smoothed point. Valid while drawing
    // and while a tapered release is running: in that release the pen is still
    // moving, and that motion is what the point follows.
    bool to(float x, float y, float pressure, float time, Sample& out);

    // The pen left the tablet. Pushes the pen-up sample straight away, plus the
    // passes MG5 spends on the spot (stabilizer - taper), so the point starts
    // moving the moment the pen comes up instead of waiting for a sample that
    // may never come. Taper zero only flushes the lag and ends.
    int lift(Sample* out, int capacity);

    // Runs the release out over the position it stopped at, for when no more
    // samples arrive. Returns how many points were written; the last one closes
    // the stroke.
    int drain(Sample* out, int capacity);

    // The lift and the drain in one call.
    int end(Sample* out, int capacity);

    // True while the release is still running and the caller should keep
    // feeding it.
    bool releasing() const { return mode_ == 2; }

private:
    enum class Step { Nothing, Wrote, Done };

    static constexpr int kHistory = 128;         // accommodates high stabilizer values
    static constexpr float kStaleMs = 1000.0f;   // a sample older than this is not averaged
    static constexpr float kEps = 1e-6f;

    Step step(float x, float y, float rawPressure, float time, Sample& out);
    void push(float x, float y, float pressure, float time);
    void advanceWindow(float currentX, float currentY);
    Sample average() const;

    std::array<Sample, kHistory> hist_;
    int count_ = 0;

    int stabilizer_ = 0;
    int taper_ = 0;
    // The averaging window the stabilizer setting actually runs, never below
    // two samples.
    int windowStab_ = 2;
    int startWindow_ = 0;
    double window_ = 0.0;       // samples; the fraction weights the next older one
    double decayRate_ = 1.0;    // the most the pressure may fall in one step
    bool speedOn_ = false;
    double speedScale_ = 0.0;

    int mode_ = 0;              // 0 idle, 1 drawing, 2 running the release out
    // MG5's obj+0x6c: the passes the pen-up spends closing the window at once,
    // `stabilizer - taper` while the taper is the smaller of the two.
    int extraPasses_ = 0;

    float lastPosX_ = 0.0f, lastPosY_ = 0.0f, lastPosTime_ = 0.0f;
    float lastRawPressure_ = 0.0f;
    // Taper zero still flushes the stabilizer's positional lag, but release
    // must not feed zero pressure into the brush's minimum-size/opacity path.
    float releasePressure_ = 0.0f;
    // The release envelope is spent over the taper setting, not over whatever
    // pressure the hand happened to lift at.
    bool inRelease_ = false;
    double releaseDecay_ = 1.0;
    float outX_ = 0.0f, outY_ = 0.0f, outP_ = 0.0f;
};

inline void PenFilter::begin(const Config& config, float x, float y, float pressure, float time) {
    stabilizer_ = std::clamp(config.stabilizer, 0, 100);
    taper_ = std::clamp(config.taper, 0, 8);
    // Zero would be no correction at all, and a stylus never reads that cleanly:
    // the window never runs below two samples, so the bottom of the slider
    // still smooths.
    windowStab_ = std::max(2, stabilizer_);
    startWindow_ = windowStab_;
    // The window starts low and grows, so a stroke begins without the drag a
    // fully stabilized one would carry. Taper caps how low it starts.
    if (stabilizer_ > 2) {
        const int half = std::min(stabilizer_, taper_) >> 1;
        startWindow_ = std::clamp(half, 2, 15);
    }
    // Taper sets how fast the width may run down.
    decayRate_ = taper_ == 0 ? 1.0 : 1.0 / (double)taper_;
    speedScale_ = (double)stabilizer_ * 2.0 + 100.0;
    speedOn_ = config.adjustBySpeed && stabilizer_ >= 3;
    // MG5's obj+0x6c: the passes the pen-up spends closing the window at once,
    // `stabilizer - taper` while the taper is the smaller of the two.
    extraPasses_ = taper_ < stabilizer_ ? stabilizer_ - taper_ : 0;
    window_ = (double)startWindow_;
    count_ = 0;
    mode_ = 1;
    inRelease_ = false;
    releaseDecay_ = decayRate_;
    lastPosX_ = x;
    lastPosY_ = y;
    lastPosTime_ = time;
    lastRawPressure_ = pressure;
    releasePressure_ = pressure;
    outX_ = x;
    outY_ = y;
    outP_ = pressure;
    push(x, y, pressure, time);
}

inline PenFilter::Step PenFilter::step(float x, float y, float rawPressure, float time,
                                       Sample& out) {
    if (count_ == 0) return Step::Nothing;
    // The event is still a move while the extra passes run at the pen-up, so
    // only mode 2 checks whether the release has ended.
    const bool drawing = mode_ == 1;
    // A zero-taper release is positional catch-up only. Feeding the pen-up zero
    // through the pressure average creates a faint, tiny final dab from the
    // brush's minimum size and opacity, which is not a taper.
    if (!drawing && taper_ == 0) rawPressure = releasePressure_;

    // The sample's pressure is used as it arrives: QTabletEvent reports zero
    // exactly when the tip is up, so no raw-packet conditioning is needed.
    push(x, y, rawPressure, time);

    Sample s;
    advanceWindow(x, y);
    s = average();

    // The taper is a floor on how fast the width may run down, never a forced
    // pace: publish the higher of the window's answer and the last pressure
    // less one step. Through the release the step is scaled so the whole
    // envelope is spent over the taper setting.
    const double decay = inRelease_ ? releaseDecay_ : decayRate_;
    if (taper_ > 0 && outP_ - s.pressure > decay)
        s.pressure = (float)(outP_ - decay);

    // Once the pen has lifted, flushing the stabilizer window must never make
    // the emitted pressure rebound upward (which would stamp a wider bulb at
    // the tip of a stroke that was already thinning out).
    if (inRelease_ && s.pressure > outP_)
        s.pressure = outP_;

    bool done = false;
    if (!drawing && s.pressure <= 0.0f) {
        // The width has come to nothing: end exactly where it crossed. The
        // release is spent by the taper envelope alone, and only stops when
        // there is no width left to print.
        if (s.pressure + kEps < outP_) {
            const float frac = outP_ / (outP_ - s.pressure);
            s.x = outX_ + (s.x - outX_) * frac;
            s.y = outY_ + (s.y - outY_) * frac;
        }
        s.pressure = 0.0f;
        done = true;
    }

    outX_ = s.x;
    outY_ = s.y;
    outP_ = s.pressure;
    out = s;
    return done ? Step::Done : Step::Wrote;
}

inline bool PenFilter::to(float x, float y, float pressure, float time, Sample& out) {
    // The release has run out: the line has come to nothing, and the pen's
    // further motion is not part of this stroke.
    if (mode_ == 0) return false;
    const bool wasDrawing = mode_ == 1;
    const Step result = step(x, y, pressure, time, out);
    if (result == Step::Nothing) return false;
    if (result == Step::Done) {
        mode_ = 0;
    } else {
        // The position the release will finish at if the samples stop here.
        lastPosX_ = x;
        lastPosY_ = y;
        lastPosTime_ = time;
        if (wasDrawing) lastRawPressure_ = pressure;
    }
    return true;
}

inline int PenFilter::lift(Sample* out, int capacity) {
    if (mode_ != 1 || capacity <= 0) return 0;
    int written = 0;
    const float startPressure = std::clamp(outP_, 0.0f, 1.0f);
    // Use the lower of the smoothed output and the last raw contact pressure:
    // when easing off a stabilized stroke, outP_ lags behind the already-light
    // tip, so pushing outP_ back into the window would dip and then rebound
    // upward, leaving a wider bulb at the very end of the stroke.
    releasePressure_ = std::min(startPressure, std::clamp(lastRawPressure_, 0.0f, 1.0f));
    // The envelope is spent over the taper setting from here: the release
    // follows the pen's motion for the taper's own number of steps whatever
    // pressure it lifted at. A near-zero lift has nothing left to spend, so it
    // keeps the drawing rate and ends at once.
    inRelease_ = true;
    releaseDecay_ = (taper_ > 0 && startPressure > 1e-4f)
                        ? (double)startPressure / (double)taper_
                        : decayRate_;
    // The pen-up passes run at the exact lift point, so they flush the
    // stabilizer's positional lag but must not spend the taper on the spot:
    // they carry the pressure the line was running at, and the envelope only
    // comes down once the pen is actually moving.
    for (int i = 0; i <= extraPasses_ && written < capacity; ++i) {
        Sample s;
        const float releaseInput = releasePressure_;
        const Step result = step(lastPosX_, lastPosY_, releaseInput, lastPosTime_, s);
        if (result == Step::Nothing) break;
        out[written++] = s;
    }
    // With no taper there is no hover tail: the samples above have already
    // flushed the stabilizer's positional lag, and the gesture is complete.
    mode_ = taper_ == 0 ? 0 : 2;
    return written;
}

inline int PenFilter::drain(Sample* out, int capacity) {
    int written = 0;
    while (mode_ == 2 && written < capacity) {
        Sample s;
        const Step result = step(lastPosX_, lastPosY_, 0.0f, lastPosTime_, s);
        if (result == Step::Nothing) break;
        out[written++] = s;
        if (result == Step::Done) break;
    }
    return written;
}

inline int PenFilter::end(Sample* out, int capacity) {
    const int lifted = lift(out, capacity);
    return lifted + drain(out + lifted, capacity - lifted);
}

// Grows the window toward the stabilizer setting, either a step at a time or,
// when the hand is being read for speed, by how slow it is going.
inline void PenFilter::advanceWindow(float currentX, float currentY) {
    const double ceiling = (double)windowStab_;
    if (speedOn_ && count_ >= 2) {
        // Measures the second-last raw sample to the current raw sample. It
        // does not compare against the already-smoothed output: that would make
        // the speed correction depend on the stabilizer lag.
        const Sample& raw = hist_[count_ - 2];
        const float gap = std::hypot(raw.x - currentX, raw.y - currentY);
        float share = (float)((speedScale_ - (double)gap) / speedScale_);
        if (share > 0.0f) share *= 0.5f;
        window_ += share;
        window_ = window_ >= 2.0 ? std::min(window_, ceiling) : 2.0;
        return;
    }
    // Half a sample a step is the fastest it grows, so a big setting eases in
    // instead of snapping to full drag on the first move.
    if (window_ < ceiling) {
        const double step = std::min(0.5, (ceiling - window_ + 1.0) / ceiling);
        window_ += step;
    }
    if (window_ > ceiling) window_ = ceiling;
}

// The window's answer: a plain average of the last whole-window samples, with
// the fraction past the last whole one weighting the sample after it, so the
// window can grow by less than a sample at a time.
inline PenFilter::Sample PenFilter::average() const {
    const int whole = (int)window_;
    const int used = std::min(whole, count_);
    float sx = 0.0f, sy = 0.0f, sp = 0.0f, total = 0.0f;
    const float newest = hist_[count_ - 1].time;
    for (int i = 0; i < used; ++i) {
        const Sample& s = hist_[count_ - 1 - i];
        // A sample from more than a second back is from before a pause, not
        // from the stroke: averaging across it would drag a stale position in.
        if (newest > 0.0f && newest - s.time > kStaleMs) break;
        sx += s.x;
        sy += s.y;
        sp += s.pressure;
        total += 1.0f;
    }
    const float frac = (float)(window_ - (double)whole);
    if (frac > 0.0f) {
        const int older = count_ - 1 - used;
        const Sample& s = older >= 0 ? hist_[older] : hist_[count_ - 1];
        sx += frac * s.x;
        sy += frac * s.y;
        sp += frac * s.pressure;
        total += frac;
    }

    Sample out;
    if (total > 0.0f) {
        out.x = sx / total;
        out.y = sy / total;
        out.pressure = sp / total;
    }
    out.time = hist_[count_ - 1].time;
    return out;
}

inline void PenFilter::push(float x, float y, float pressure, float time) {
    if (count_ < kHistory) {
        hist_[count_++] = {x, y, pressure, time};
        return;
    }
    // The window never reaches this far, but the history stays bounded.
    for (int i = 1; i < kHistory; ++i) hist_[i - 1] = hist_[i];
    hist_[kHistory - 1] = {x, y, pressure, time};
}

} // namespace prisma

#endif // PRISMA_PAINT_PENFILTER_H
