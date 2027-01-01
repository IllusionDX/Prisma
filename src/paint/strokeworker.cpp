#include "paint/strokeworker.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_set>

namespace prisma {

namespace {

// The release's own clock: the pen is up and the tail keeps thinning a point at a time,
// whether or not the driver sends another packet. A tick is a frame's worth.
constexpr int kReleaseTickMs = 8;
// With nothing to release, the worker only has to notice the next event.
constexpr int kIdleTickMs = 100;

// The painter's target on this side: instead of writing a document it collects the tiles
// that changed and hands them to the canvas, which is the one that touches the document.
class DeferredTarget : public StrokeTarget
{
public:
    DeferredTarget(StrokeWorker::Sender send, size_t serial)
        : m_send(std::move(send))
        , m_serial(serial)
    {
    }

    void setSize(int w, int h)
    {
        m_width = w;
        m_height = h;
    }

    int width() const override { return m_width; }
    int height() const override { return m_height; }
    bool valid() const override { return m_width > 0 && m_height > 0; }
    int activeIndex() const override { return m_layer; }

    void markDirty(int x0, int y0, int x1, int y1) override
    {
        if (x1 <= x0 || y1 <= y0 || m_width <= 0 || m_height <= 0) return;
        const int tx0 = std::max(0, tileOf(x0));
        const int ty0 = std::max(0, tileOf(y0));
        const int tx1 = std::min(tileOf(m_width - 1) + 1, tileOf(x1 - 1) + 1);
        const int ty1 = std::min(tileOf(m_height - 1) + 1, tileOf(y1 - 1) + 1);
        for (int ty = ty0; ty < ty1; ++ty)
            for (int tx = tx0; tx < tx1; ++tx) m_pending.insert(tileKey(tx, ty));
    }

    void publish(const StrokePreview& preview) override
    {
        take(preview);
        m_owed = true;
    }

    void commit(int layer, const StrokeMask& mask, uint32_t color, bool erase,
                const float* inks) override
    {
        StrokePreview preview;
        preview.mask = &mask;
        preview.color = color;
        preview.erase = erase;
        preview.hasInks = inks != nullptr;
        if (inks)
            for (int i = 0; i < 4; ++i) preview.inks[i] = inks[i];
        preview.layer = layer;
        take(preview);
        // Every tile the stroke has, not only the ones that changed since the last batch: the
        // commit has to leave the canvas with the whole coverage.
        m_pending.clear();
        for (const auto& entry : mask.tiles().tiles()) m_pending.insert(entry.first);
        m_owed = true;
        m_done = true;
    }

    void dropPreview(const StrokeMask*) override {}

    // A build-up stroke: the step its dabs land in is the canvas's to open, so all this
    // side does is say where they are going and which mode they carry.
    void beginStroke(int layer) override
    {
        m_layer = layer;
        m_live = true;
    }

    void endStroke() override
    {
        // Nothing left to send: the last dab already went, and this closes the stroke.
        m_owed = true;
        m_done = true;
    }

    void commitLive(int layer, const StrokeMask& mask, uint32_t color, bool erase,
                    const float* inks, BlendMode blend) override
    {
        StrokePreview preview;
        preview.mask = &mask;
        preview.color = color;
        preview.erase = erase;
        preview.hasInks = inks != nullptr;
        if (inks)
            for (int i = 0; i < 4; ++i) preview.inks[i] = inks[i];
        preview.layer = layer;
        take(preview);
        m_blend = blend;
        m_live = true;
        // The tiles are copied here and not at the flush: the painter empties its mask the
        // moment this returns, so a batch holding a pointer would arrive empty. Each dab
        // keeps its own payload, because they must not merge - merging them would composite
        // the stroke once instead of once per dab, which is the whole point.
        LiveDab dab;
        for (const auto& entry : mask.tiles().tiles()) {
            dab.tiles.emplace_back(entry.first, entry.second);
        }
        if (!dab.tiles.empty()) m_liveDabs.push_back(std::move(dab));
        m_owed = true;
        m_done = false;
    }

    // Sends what is owed, if anything. The caller does this once per turn of its loop, so a
    // stroke's hundred stamps are one batch and not a hundred. A build-up dab is its own
    // batch - one per dab - because the canvas composites each of them.
    void flush()
    {
        if (!m_owed) return;
        const auto sendBatch = [this](std::vector<std::pair<uint64_t, std::vector<float>>> tiles,
                                      bool done) {
            auto batch = std::make_shared<StrokeBatch>();
            batch->serial = m_serial;
            batch->layer = m_layer;
            batch->color = m_color;
            batch->erase = m_erase;
            batch->hasInks = m_hasInks;
            for (int i = 0; i < 4; ++i) batch->inks[i] = m_inks[i];
            batch->done = done;
            batch->live = m_live;
            batch->blend = m_blend;
            batch->tiles = std::move(tiles);
            m_send(std::move(batch));
        };

        for (LiveDab& dab : m_liveDabs) sendBatch(std::move(dab.tiles), false);
        m_liveDabs.clear();

        if (m_done && m_live) {
            // The stroke is over: an empty batch that lands nothing and closes the step.
            sendBatch({}, true);
        } else if (m_done || m_owed) {
            std::vector<std::pair<uint64_t, std::vector<float>>> tiles;
            if (m_mask) {
                for (uint64_t key : m_pending) {
                    const TileGrid<1, float>::Tile* t =
                        m_mask->tiles().tile(keyTileX(key), keyTileY(key));
                    if (t) tiles.emplace_back(key, *t);
                }
            }
            if (!tiles.empty() || m_done) sendBatch(std::move(tiles), m_done);
        }

        m_pending.clear();
        m_owed = false;
        const bool done = m_done;
        m_done = false;
        if (done) m_finished = true;
    }

    bool finished() const { return m_finished; }

private:
    void take(const StrokePreview& preview)
    {
        m_mask = preview.mask;
        m_color = preview.color;
        m_erase = preview.erase;
        m_hasInks = preview.hasInks;
        for (int i = 0; i < 4; ++i) m_inks[i] = preview.inks[i];
        m_layer = preview.layer;
    }

    StrokeWorker::Sender m_send;
    size_t m_serial = 0;
    int m_width = 0, m_height = 0, m_layer = -1;
    const StrokeMask* m_mask = nullptr;
    uint32_t m_color = 0xFF000000u;
    bool m_erase = false, m_hasInks = false;
    float m_inks[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    std::unordered_set<uint64_t> m_pending;
    // One entry per build-up dab, copied when the dab lands: the mask it came from is
    // emptied immediately, so a pointer would be empty by the time this is sent.
    struct LiveDab {
        std::vector<std::pair<uint64_t, std::vector<float>>> tiles;
    };
    std::vector<LiveDab> m_liveDabs;
    bool m_owed = false, m_done = false, m_finished = false;
    // Build-up: the dabs land one batch at a time, inside a step the canvas keeps open.
    bool m_live = false;
    BlendMode m_blend = BlendMode::Normal;
};

// A stroke being painted here: the painter that paints it and the target that carries it.
struct Session {
    std::unique_ptr<Painter> painter;
    std::unique_ptr<DeferredTarget> target;
    bool releasing = false;
    float lastX = 0.0f, lastY = 0.0f, clock = 0.0f;
};

void applySettings(Painter& painter, const StrokeSettings& settings)
{
    painter.brush = settings.brush;
    painter.stabilizer = settings.stabilizer;
    painter.taper = settings.taper;
    painter.adjustBySpeed = settings.adjustBySpeed;
    painter.engineId = settings.engineId;
    painter.spline = settings.spline;
    painter.dynamics = settings.dynamics;
    painter.engineSettings = settings.engineSettings;
    painter.tip = settings.tip;
}

// The whole of the worker's state, so the header only carries the queue the canvas posts to.
struct WorkerState {
    StrokeWorker::Sender send;
    std::deque<Session> sessions;   // oldest first: the order their commits land in

    bool releasing() const
    {
        return std::any_of(sessions.begin(), sessions.end(),
                           [](const Session& s) { return s.releasing; });
    }
};

void finishSession(Session& session)
{
    if (session.painter->active()) session.painter->finish();
    session.releasing = false;
}

// The release of every stroke that still has one, on its own clock.
void stepReleases(WorkerState& state)
{
    for (Session& session : state.sessions) {
        if (!session.releasing || !session.painter->active()) continue;
        session.clock += float(kReleaseTickMs);
        session.painter->move(session.lastX, session.lastY, 0.0f, session.clock);
        if (!session.painter->releasing()) finishSession(session);
    }
}

// One event of the pen, against the stroke it belongs to. Only the newest stroke draws; the
// ones behind it are finishing their release, which is why a new press never waits for them.
void handleEvent(WorkerState& state, StrokeEvent& event)
{
    switch (event.kind) {
    case StrokeEvent::Kind::Begin: {
        // A pen that goes down while the last stroke is still drawing (a driver that repeats
        // a press, a second tool) has ended it: it is committed rather than thrown away.
        if (!state.sessions.empty() && state.sessions.back().painter->active()
            && !state.sessions.back().releasing)
            finishSession(state.sessions.back());
        Session session;
        session.painter = std::make_unique<Painter>();
        session.target = std::make_unique<DeferredTarget>(state.send, event.serial);
        session.target->setSize(event.width, event.height);
        if (event.settings) applySettings(*session.painter, *event.settings);
        session.painter->begin(*session.target, event.x, event.y, event.pressure, event.color,
                               event.erase, event.time,
                               event.hasInks ? event.inks : nullptr);
        session.lastX = event.x;
        session.lastY = event.y;
        session.clock = event.time;
        state.sessions.push_back(std::move(session));
        break;
    }
    case StrokeEvent::Kind::Move: {
        for (Session& session : state.sessions) {
            if (!session.painter->active()) continue;
            session.lastX = event.x;
            session.lastY = event.y;
            session.clock = event.time;
            if (session.releasing) continue;   // a release is moved by its own tick
            session.painter->move(event.x, event.y, event.pressure, event.time);
            // A pen that is up with no taper left in it: the stroke is over where it stood.
            if (!session.painter->releasing() && event.pressure <= 0.0f) finishSession(session);
        }
        break;
    }
    case StrokeEvent::Kind::Lift: {
        if (state.sessions.empty()) break;
        Session& session = state.sessions.back();
        if (!session.painter->active()) break;
        session.lastX = event.x;
        session.lastY = event.y;
        session.clock = event.time;
        session.painter->lift();
        if (session.painter->releasing())
            session.releasing = true;
        else
            finishSession(session);
        break;
    }
    case StrokeEvent::Kind::Finish:
        // Everything in flight is over now: the caller is about to read the document.
        for (Session& session : state.sessions) finishSession(session);
        break;
    }
}

void flushSessions(WorkerState& state)
{
    for (Session& session : state.sessions)
        if (session.target) session.target->flush();
    state.sessions.erase(std::remove_if(state.sessions.begin(), state.sessions.end(),
                                        [](const Session& s) { return s.target->finished(); }),
                         state.sessions.end());
}

} // namespace

struct StrokeWorker::Private {
    WorkerState state;
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable drained;
    std::deque<StrokeEvent> queue;
    bool stopping = false;
    // Events posted and events the worker has finished with: finishAndWait waits on the pair.
    uint64_t posted = 0;
    uint64_t processed = 0;
    std::thread thread;
};

StrokeWorker::StrokeWorker(Sender send)
    : d(std::make_unique<Private>())
{
    d->state.send = std::move(send);
    d->thread = std::thread([this] { run(); });
}

StrokeWorker::~StrokeWorker()
{
    stopAndWait();
}

void StrokeWorker::post(StrokeEvent event)
{
    std::lock_guard<std::mutex> lock(d->mutex);
    d->queue.push_back(std::move(event));
    d->posted += 1;
    d->wake.notify_one();
}

void StrokeWorker::finishAndWait(int timeoutMs)
{
    if (!d->thread.joinable()) return;
    uint64_t target = 0;
    {
        std::lock_guard<std::mutex> lock(d->mutex);
        StrokeEvent finish;
        finish.kind = StrokeEvent::Kind::Finish;
        d->queue.push_back(std::move(finish));
        d->posted += 1;
        target = d->posted;
        d->wake.notify_one();
    }
    std::unique_lock<std::mutex> lock(d->mutex);
    d->drained.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                        [&] { return d->processed >= target || d->stopping; });
}

void StrokeWorker::stopAndWait()
{
    if (!d->thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(d->mutex);
        d->stopping = true;
        d->wake.notify_one();
    }
    d->thread.join();
}

void StrokeWorker::run()
{
    for (;;) {
        std::deque<StrokeEvent> arrived;
        bool stopping = false;
        {
            std::unique_lock<std::mutex> lock(d->mutex);
            d->wake.wait(lock, [this] {
                return !d->queue.empty() || d->stopping || d->state.releasing();
            });
            arrived.swap(d->queue);
            stopping = d->stopping;
        }

        for (StrokeEvent& event : arrived) handleEvent(d->state, event);
        stepReleases(d->state);
        flushSessions(d->state);

        {
            std::lock_guard<std::mutex> lock(d->mutex);
            d->processed += arrived.size();
            d->drained.notify_all();
        }

        if (stopping) break;
        if (d->state.releasing()) {
            // The tail's own clock: a point every tick while the pen says nothing.
            std::unique_lock<std::mutex> lock(d->mutex);
            d->wake.wait_for(lock, std::chrono::milliseconds(kReleaseTickMs),
                             [this] { return !d->queue.empty() || d->stopping; });
        }
    }

    // Nothing is left half-painted: every stroke in flight is drained, committed and sent.
    for (Session& session : d->state.sessions) finishSession(session);
    flushSessions(d->state);
    {
        std::lock_guard<std::mutex> lock(d->mutex);
        d->drained.notify_all();
    }
}

} // namespace prisma
