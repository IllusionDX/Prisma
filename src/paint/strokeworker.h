#ifndef PRISMA_PAINT_STROKEWORKER_H
#define PRISMA_PAINT_STROKEWORKER_H

#include "paint/colorspace.h"
#include "paint/painter.h"
#include "paint/stroketarget.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace prisma {

// The painter's own settings, as the canvas has them: the worker keeps no store, so every
// stroke arrives with the preset it is to be painted with.
struct StrokeSettings {
    Brush brush;
    int stabilizer = 0;
    int taper = 0;
    bool adjustBySpeed = false;
    std::string engineId;
    SplineKind spline = SplineKind::Centripetal;
    Dynamics dynamics;
    std::string engineSettings;
    TipMask tip;
};

// One event of the pen, in the order it was made. The canvas makes these and the worker
// consumes them; nothing else crosses.
struct StrokeEvent {
    enum class Kind { Begin, Move, Lift, Finish };
    Kind kind = Kind::Move;
    float x = 0.0f, y = 0.0f, pressure = 1.0f, time = 0.0f;
    // Begin only: what the stroke is painted with, where it lands, and its own number.
    size_t serial = 0;
    int width = 0, height = 0;
    uint32_t color = 0xFF000000u;
    bool erase = false;
    bool hasInks = false;
    float inks[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    int layer = 0;
    std::shared_ptr<const StrokeSettings> settings;
};

// A stroke's coverage on its way back to the canvas: the tiles that changed since the last
// batch, and whether this is the last one - the stroke is over and its pixels are the
// layer's. The canvas is the only one that touches the document, which is the whole point.
struct StrokeBatch {
    size_t serial = 0;
    int layer = 0;
    uint32_t color = 0xFF000000u;
    bool erase = false;
    bool hasInks = false;
    float inks[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> tiles;
    bool done = false;
    // A build-up stroke: this batch is one dab, already blended, to be applied now inside
    // the stroke's open history step rather than accumulated into a mask.
    bool live = false;
    BlendMode blend = BlendMode::Normal;
};

// The painting, on a thread of its own. The pen's events go in; the coverage comes back as
// tiles to show and a commit to record, in the order the strokes began - which is what makes
// several strokes in flight keep their order, for the picture and for undo.
//
// The caller's post() does nothing but take a lock and swap a queue, so the thread that
// draws the window never waits on the painting, whatever the painting costs. Plain threads:
// a front end that is not Qt can drive the same worker.
class StrokeWorker
{
public:
    using Sender = std::function<void(std::shared_ptr<const StrokeBatch>)>;

    explicit StrokeWorker(Sender send);
    ~StrokeWorker();

    StrokeWorker(const StrokeWorker &) = delete;
    StrokeWorker &operator=(const StrokeWorker &) = delete;

    // GUI thread: one event in, and back at once.
    void post(StrokeEvent event);
    // GUI thread: finish everything that is in flight, and wait until it has all come back.
    void finishAndWait(int timeoutMs = 2000);
    // GUI thread: the worker is done and joined.
    void stopAndWait();

private:
    void run();

    struct Private;
    std::unique_ptr<Private> d;
};

} // namespace prisma

#endif // PRISMA_PAINT_STROKEWORKER_H
