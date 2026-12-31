#include "paint/mypaintengine.h"

#include "paint/diagtrace.h"
#include "paint/document.h"
#include "paint/layer.h"
#include "paint/pixelbuffer.h"
#include "paint/pixelops.h"
#include "paint/tilegrid.h"

#include "mypaint-brush.h"
#include "mypaint-tiled-surface.h"

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace prisma {

namespace {

// libmypaint hands and takes its tiles as premultiplied RGBA with (1<<15), not 65535,
// standing for one: its blending divides by that. Feeding it 65535 for a full value would
// read as two, and reading its output as 65535 would halve a stroke's opacity - which is
// what made every MyPaint stroke paint as a gray wash.
constexpr uint32_t kMyPaintFull = 1u << 15;

inline uint16_t toMyPaint(float value) {
    return (uint16_t)std::clamp(value * float(kMyPaintFull), 0.0f, float(kMyPaintFull));
}

// RGB to the hue, saturation and value libmypaint paints with, all it needs of a
// color: a stroke is one color here, so nothing else is set.
void rgbToHsv(float r, float g, float b, float &h, float &s, float &v) {
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    v = mx;
    const float d = mx - mn;
    s = mx > 0.0f ? d / mx : 0.0f;
    if (d <= 0.0f) {
        h = 0.0f;
        return;
    }
    if (mx == r)
        h = (g - b) / d + (g < b ? 6.0f : 0.0f);
    else if (mx == g)
        h = (b - r) / d + 2.0f;
    else
        h = (r - g) / d + 4.0f;
    h /= 6.0f;
}

} // namespace

// The engine's state, and libmypaint's surface with it. The surface comes first
// so the tile callbacks, which are only handed the surface, can find the engine
// again; libmypaint has no user pointer of its own.
struct MyPaintEngine::Impl {
    MyPaintTiledSurface surface{};
    MyPaintBrush *brush = nullptr;

    Document *doc = nullptr;
    int layer = 0;
    bool fourChannel = false;   // an inks layer has nowhere for an RGB surface
    bool active = false;

    // The stroke, tile by tile. A tile is seeded from the layer the first time it
    // is touched, so a read sees the layer and the paint the stroke has already
    // added, and handed back to the layer as the stroke goes. Premultiplied 16-bit
    // RGBA, which is what libmypaint reads and writes.
    std::vector<std::vector<uint16_t>> tiles;
    std::vector<uint64_t> keys;
    std::unordered_map<uint64_t, int> index;
    // The slots the sample being painted has written, so only those are straightened
    // and shown; a second flag keeps a tile from being listed twice in one sample.
    std::vector<int> touched;
    std::vector<char> touchedFlag;
    bool firstSample = false;
    // The surface's own dab, kept so the traced one has something to forward to.
    MyPaintSurfaceDrawDabFunction originalDrawDab = nullptr;
};

namespace {

MyPaintEngine::Impl *implOf(MyPaintTiledSurface *self) {
    return reinterpret_cast<MyPaintEngine::Impl *>(self);
}

// Caveman diagnostics: every dab the engine actually decides to draw, with the place it lands
// and how strongly, forwarded to the surface's own so nothing changes but the log.
int tracedDrawDab(MyPaintSurface *self, float x, float y, float radius, float colorR,
                  float colorG, float colorB, float opaque, float hardness, float softness,
                  float alphaEraser, float aspectRatio, float angle, float lockAlpha,
                  float colorize, float posterize, float posterizeNum, float paint) {
    // The surface is the first member of the tiled surface, which is the first member of the
    // engine's own state, so the pointer is the state.
    MyPaintEngine::Impl *impl = reinterpret_cast<MyPaintEngine::Impl *>(self);
    static int budget = 6000;
    strokeTrace(budget, "dab x=%.2f y=%.2f r=%.2f opaque=%.3f paint=%.3f", x, y, radius, opaque,
                paint);
    if (!impl->originalDrawDab) return 0;
    return impl->originalDrawDab(self, x, y, radius, colorR, colorG, colorB, opaque, hardness,
                                 softness, alphaEraser, aspectRatio, angle, lockAlpha, colorize,
                                 posterize, posterizeNum, paint);
}

// Copies a layer's tile into the stroke's, premultiplied and at 16 bits, once,
// when the stroke first reaches it. Nothing is copied for a tile the layer never
// had, so a stroke on an empty layer stays sparse.
void seedTile(MyPaintEngine::Impl *impl, int slot, int tx, int ty) {
    std::vector<uint16_t> &dst = impl->tiles[slot];
    std::visit(
        [&](const auto &grid) {
            using Grid = std::decay_t<decltype(grid)>;
            if constexpr (Grid::kChannels == 4) {
                using T = typename Grid::Channel;
                const auto *tile = grid.tile(tx, ty);
                if (!tile) return;
                for (int py = 0; py < kTileSize; ++py) {
                    const int y = ty * kTileSize + py;
                    if (y >= grid.height()) break;
                    for (int pxi = 0; pxi < kTileSize; ++pxi) {
                        const int x = tx * kTileSize + pxi;
                        if (x >= grid.width()) break;
                        const T *p = tile->data() + Grid::tileOffset(x, y);
                        const float r = ChannelOps<T>::toFloat(p[0]);
                        const float g = ChannelOps<T>::toFloat(p[1]);
                        const float b = ChannelOps<T>::toFloat(p[2]);
                        const float a = ChannelOps<T>::toFloat(p[3]);
                        const size_t o = (size_t(py) * kTileSize + pxi) * 4;
                        dst[o + 0] = toMyPaint(r * a);
                        dst[o + 1] = toMyPaint(g * a);
                        dst[o + 2] = toMyPaint(b * a);
                        dst[o + 3] = toMyPaint(a);
                    }
                }
            }
        },
        impl->doc->layers()[impl->layer].pixels.data());
}

void tileStart(MyPaintTiledSurface *self, MyPaintTileRequest *request) {
    MyPaintEngine::Impl *impl = implOf(self);
    const uint64_t key = tileKey(request->tx, request->ty);
    const auto found = impl->index.find(key);
    int slot;
    if (found == impl->index.end()) {
        slot = int(impl->tiles.size());
        impl->tiles.emplace_back(size_t(kTileSize) * kTileSize * 4, 0);
        impl->keys.push_back(key);
        impl->touchedFlag.push_back(0);
        impl->index.emplace(key, slot);
        seedTile(impl, slot, request->tx, request->ty);
    } else {
        slot = found->second;
    }
    // A writable request is the stroke putting paint down; a read is only smudge
    // looking at what is there. What is written is marked so the sample can show it
    // at once, once per tile however many dabs of the sample land in it.
    if (!request->readonly && !impl->touchedFlag[slot]) {
        impl->touchedFlag[slot] = 1;
        impl->touched.push_back(slot);
    }
    request->buffer = impl->tiles[slot].data();
}

void tileEnd(MyPaintTiledSurface *, MyPaintTileRequest *) {}

// One tile of the stroke, straight again: premultiplied is what the engine paints
// in, and straight is what the layer holds. The engine's alpha is at (1<<15) to one
// and the layer's at 65535, so it is stretched; the color is the ratio, which the
// scale cancels out of.
Document::SurfaceTile straightenSlot(MyPaintEngine::Impl *impl, int slot) {
    const std::vector<uint16_t> &src = impl->tiles[slot];
    Document::SurfaceTile tile;
    tile.key = impl->keys[slot];
    tile.rgba.resize(src.size());
    for (size_t o = 0; o < src.size(); o += 4) {
        const uint32_t a = src[o + 3];
        if (a > 0) {
            for (int c = 0; c < 3; ++c)
                tile.rgba[o + c] = (uint16_t)std::min(65535u, src[o + c] * 65535u / a);
            tile.rgba[o + 3] = (uint16_t)std::min(65535u, a * 65535u / kMyPaintFull);
        } else {
            tile.rgba[o + 3] = 0;
        }
    }
    return tile;
}

// The tiles the sample just wrote, handed to the document. This is what makes the
// stroke show under the pen instead of appearing whole at the end.
void publishTouched(MyPaintEngine::Impl *impl) {
    if (impl->touched.empty()) return;
    static int budget = 2000;
    strokeTrace(budget, "publish tiles=%zu", impl->touched.size());
    std::vector<Document::SurfaceTile> tiles;
    tiles.reserve(impl->touched.size());
    for (const int slot : impl->touched) {
        tiles.push_back(straightenSlot(impl, slot));
        impl->touchedFlag[slot] = 0;
    }
    impl->touched.clear();
    impl->doc->applySurface(impl->layer, tiles);
}

std::unique_ptr<BrushEngine> makeMyPaint() { return std::make_unique<MyPaintEngine>(); }

// The engine comes in exactly when this file is linked, so a build without it
// keeps the classic engine and reports nothing.
const bool kRegistered = (EngineRegistry::add("mypaint", &makeMyPaint), true);

} // namespace

MyPaintEngine::MyPaintEngine() : m_impl(std::make_unique<Impl>())
{
    m_impl->brush = mypaint_brush_new();
    mypaint_brush_from_defaults(m_impl->brush);
    mypaint_tiled_surface_init(&m_impl->surface, &tileStart, &tileEnd);
    m_impl->surface.threadsafe_tile_requests = FALSE;
    // With the trace on, every dab the engine draws passes through the logger first.
    m_impl->originalDrawDab = m_impl->surface.parent.draw_dab;
    if (strokeTraceOn()) m_impl->surface.parent.draw_dab = &tracedDrawDab;
}

MyPaintEngine::~MyPaintEngine()
{
    if (m_impl->brush) mypaint_brush_unref(m_impl->brush);
    mypaint_tiled_surface_destroy(&m_impl->surface);
}

const char *MyPaintEngine::id() const { return "mypaint"; }

bool MyPaintEngine::needsSamples() const { return true; }

void MyPaintEngine::setSettings(const std::string &settings)
{
    if (settings.empty()) return;
    // A brush file only says what it changes, and libmypaint only applies the curves a file
    // mentions: loading a second brush into the same engine would leave the first one's curves
    // on every setting the second says nothing about, which is a brush that responds like
    // neither. A load starts from a brush of its own.
    if (m_impl->brush) mypaint_brush_unref(m_impl->brush);
    m_impl->brush = mypaint_brush_new();
    mypaint_brush_from_defaults(m_impl->brush);
    mypaint_brush_from_string(m_impl->brush, settings.c_str());
}

void MyPaintEngine::begin(const StrokeContext &context)
{
    Impl *impl = m_impl.get();
    // An engine that paints for itself reads and writes the document as it goes, so it
    // needs a target that is one: behind a worker's queue there is no document to read and
    // the caller keeps such an engine on its own thread.
    impl->doc = context.target.document();
    impl->layer = context.target.activeIndex();
    impl->tiles.clear();
    impl->keys.clear();
    impl->index.clear();
    impl->touched.clear();
    impl->touchedFlag.clear();

    // A color engine paints RGB; an inks layer has nowhere for that, so it is
    // left alone rather than painted into the wrong channels.
    bool four = false;
    if (impl->doc)
        std::visit([&](const auto &grid) { four = std::decay_t<decltype(grid)>::kChannels == 4; },
                   impl->doc->layers()[impl->layer].pixels.data());
    impl->fourChannel = four;
    impl->active = four;
    if (!four || !impl->doc) return;
    // The stroke shows as it goes: the document opens a stroke that paints its own
    // tiles, so what the engine writes per sample lands under the pen and the whole
    // stroke is one step of history.
    impl->doc->beginSurface(impl->layer);

    const float r = (context.color & 0xFF) / 255.0f;
    const float g = ((context.color >> 8) & 0xFF) / 255.0f;
    const float b = ((context.color >> 16) & 0xFF) / 255.0f;
    float h = 0.0f, s = 0.0f, v = 0.0f;
    rgbToHsv(r, g, b, h, s, v);
    mypaint_brush_set_base_value(impl->brush, MYPAINT_BRUSH_SETTING_COLOR_H, h);
    mypaint_brush_set_base_value(impl->brush, MYPAINT_BRUSH_SETTING_COLOR_S, s);
    mypaint_brush_set_base_value(impl->brush, MYPAINT_BRUSH_SETTING_COLOR_V, v);
    // The gum, for a brush whose engine erases with a setting of its own: the stroke's
    // erase - the preset's blend or the E toggle - becomes the brush's eraser.
    mypaint_brush_set_base_value(impl->brush, MYPAINT_BRUSH_SETTING_ERASER,
                                 context.erase ? 1.0f : 0.0f);

    mypaint_brush_reset(impl->brush);
    mypaint_brush_new_stroke(impl->brush);
    // Nothing is opened on the surface here: each sample is its own operation, which is
    // what has its paint rasterized and shown as it goes rather than at the pen-lift.
    impl->firstSample = true;
}

void MyPaintEngine::sample(const StrokeSample &sample)
{
    Impl *impl = m_impl.get();
    if (!impl->active) return;
    const float viewzoom = 1.0f, viewrotation = 0.0f, barrel_rotation = 0.0f;
    const gboolean linear = FALSE;   // the stroke's color is sRGB, like the layer's

    // One operation per sample: the engine queues a dab and rasterizes it when the
    // operation closes, so closing here is what puts the paint on the tiles - and so on
    // the canvas - as the hand moves.
    mypaint_surface_begin_atomic(&impl->surface.parent);
    // A stroke's first sample is sent twice, the first time a second into the future.
    // libmypaint smooths the position towards where the last stroke left it before it
    // notices the reset, so a brush that lags behind the hand would otherwise start the
    // stroke back there and be drawn across to the pen; a time past that smoothing's
    // reach keeps the position where the pen is, and the real sample then paints the
    // first dab there. Krita drives the engine in this same order.
    if (impl->firstSample) {
        impl->firstSample = false;
        mypaint_brush_stroke_to(impl->brush, &impl->surface.parent, sample.x, sample.y,
                                sample.pressure, sample.xTilt, sample.yTilt, 1.0, viewzoom,
                                viewrotation, barrel_rotation, linear);
    }
    mypaint_brush_stroke_to(impl->brush, &impl->surface.parent, sample.x, sample.y,
                            sample.pressure, sample.xTilt, sample.yTilt,
                            double(sample.dtime) / 1000.0, viewzoom, viewrotation,
                            barrel_rotation, linear);
    MyPaintRectangle bounds;
    MyPaintRectangles rectangles;
    rectangles.num_rectangles = 1;
    rectangles.rectangles = &bounds;
    mypaint_surface_end_atomic(&impl->surface.parent, &rectangles);

    // Where the brush's own state is now, against where the hand was told it is: the lag is
    // the difference, and it is what slow tracking is.
    static int budget = 4000;
    strokeTrace(budget,
                "brush in=(%.2f,%.2f) p=%.4f dt=%.3f o=(%.2f,%.2f) a=(%.2f,%.2f) r=%.2f pd=%.3f",
                sample.x, sample.y, sample.pressure, sample.dtime,
                mypaint_brush_get_state(impl->brush, MYPAINT_BRUSH_STATE_X),
                mypaint_brush_get_state(impl->brush, MYPAINT_BRUSH_STATE_Y),
                mypaint_brush_get_state(impl->brush, MYPAINT_BRUSH_STATE_ACTUAL_X),
                mypaint_brush_get_state(impl->brush, MYPAINT_BRUSH_STATE_ACTUAL_Y),
                mypaint_brush_get_state(impl->brush, MYPAINT_BRUSH_STATE_ACTUAL_RADIUS),
                mypaint_brush_get_state(impl->brush, MYPAINT_BRUSH_STATE_PARTIAL_DABS));

    publishTouched(impl);
}

void MyPaintEngine::end()
{
    Impl *impl = m_impl.get();
    if (!impl->active) return;
    impl->active = false;

    // The samples have already put their paint on the layer, sample by sample; this only
    // closes the stroke, so the one step of history it is gets recorded.
    publishTouched(impl);
    impl->doc->endSurface();
}

} // namespace prisma
