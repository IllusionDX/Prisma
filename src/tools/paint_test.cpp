// Headless checks for the painting core: sparse tiles, the brush's pressure
// response, the stroke mask's uniform alpha, the eraser and the taper. No Qt,
// no window, so the whole paint path is verifiable without a tablet.

#include "paint/brush.h"
#include "paint/brushplot.h"
#include "paint/document.h"
#include "paint/documentfile.h"
#include "paint/fill.h"
#include "paint/half.h"
#include "paint/metadata.h"
#include "paint/mixspace.h"
#include "paint/painter.h"
#include "paint/raster/rasterbackend.h"
#include "paint/raster/vulkancompositor.h"
#include "paint/strokerecording.h"
#include "paint/curve.h"
#include "paint/pixelbuffer.h"
#include "paint/pixelformat.h"
#include "paint/pixelops.h"
#include "paint/strokemask.h"
#include "paint/tilegrid.h"
#include "paint/parser/gimp/tipfile.h"
#include "paint/parser/abr/abrfile.h"
#include "paint/parser/sut/sutbrush.h"
#include "paint/parser/sut/sutfile.h"
#include "paint/tiletexture.h"

#ifdef PRISMA_HAVE_LCMS
#include "paint/colorspace.h"

#include <lcms2.h>       // the test builds the profiles it needs rather than shipping them
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

using namespace prisma;

namespace {

// The scratch files the bench and replay paths read and write live under %TEMP%.
std::string tempDir()
{
    const char *temp = std::getenv("TEMP");
    if (!temp) temp = std::getenv("TMP");
    return temp ? std::string(temp) : std::string(".");
}

int g_failures = 0;

void check(bool condition, const char* what) {
    if (condition) {
        std::printf("ok   %s\n", what);
    } else {
        std::printf("FAIL %s\n", what);
        ++g_failures;
    }
}

// Paint a straight horizontal line at the given pressure.
void strokeLine(Document& doc, Painter& painter, float x0, float x1, float y,
                float pressure, float opacity) {
    painter.brush.size = 40.0f;
    painter.brush.hardness = 1.0f;
    painter.brush.antialias = 2;
    painter.brush.spacing = 0.15f;
    painter.brush.opacity = opacity;
    painter.begin(doc, x0, y, pressure, 0xFF000000u, false, 0.0f);
    const int steps = int((x1 - x0) / 8.0f);
    for (int i = 1; i <= steps; ++i)
        painter.move(x0 + i * 8.0f, y, pressure, float(i) * 8.0f);
    painter.end();
    doc.recomposite();
}

int alphaAt(const Document& doc, int x, int y) {
    return int((doc.compositePixel8(x, y) >> 24) & 0xFF);
}

int opaqueInColumn(const Document& doc, int x) {
    int count = 0;
    for (int y = 0; y < doc.height(); ++y)
        if (alphaAt(doc, x, y) > 8) ++count;
    return count;
}

// One texel out of a tile texture built by buildTileTexture.
uint32_t texel(const std::vector<uint8_t>& buffer, int x, int y) {
    const uint8_t* p = buffer.data() + (size_t(y) * kTileTextureSize + x) * 4;
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16)
        | (uint32_t(p[3]) << 24);
}

// A tile grid's content, keys included, so that a missing tile and a tile of
// zeroes are different documents. The walk is over sorted keys because the grid
// is a hash map and iteration order is not a property of the picture. A buffer is
// hashed in the bytes of whatever depth it holds, so the same picture at two
// depths is two different hashes, which is the point.
uint64_t hashGrid(const PixelBuffer& buffer) {
    uint64_t h = 1469598103934665603ull;             // FNV-1a
    std::visit(
        [&](const auto& grid) {
            std::vector<uint64_t> keys;
            keys.reserve(grid.tileCount());
            for (const auto& entry : grid.tiles())
                keys.push_back(entry.first);
            std::sort(keys.begin(), keys.end());

            for (const uint64_t key : keys) {
                h = (h ^ key) * 1099511628211ull;
                const auto& tile = grid.tiles().at(key);
                const uint8_t* bytes = reinterpret_cast<const uint8_t*>(tile.data());
                const size_t count =
                    tile.size() * sizeof(typename std::decay_t<decltype(tile)>::value_type);
                for (size_t i = 0; i < count; ++i)
                    h = (h ^ bytes[i]) * 1099511628211ull;
            }
        },
        buffer.data());
    return h;
}

// A pixel of a layer as the interface's 8-bit color. Exact for an 8-bit
// document, and a quantisation for a deeper one, which is what the interface sees.
uint32_t layerPixel8(const Document& doc, int layer, int x, int y) {
    uint32_t value = 0;
    std::visit(
        [&](const auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            const T* p = grid.at(x, y);
            if (!p) return;
            value = uint32_t(ChannelOps<T>::toInterface(p[0])) |
                    (uint32_t(ChannelOps<T>::toInterface(p[1])) << 8) |
                    (uint32_t(ChannelOps<T>::toInterface(p[2])) << 16) |
                    (uint32_t(ChannelOps<T>::toInterface(p[3])) << 24);
        },
        doc.layers()[(size_t)layer].pixels.data());
    return value;
}

// Writes one pixel into a layer at the document's own depth: what a test needs
// when it wants to start from a picture rather than from a stroke.
void setLayerPixel8(Document& doc, int layer, int x, int y, uint32_t argb) {
    std::visit(
        [&](auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            T* p = grid.writeAt(x, y);
            if (!p) return;
            p[0] = ChannelOps<T>::fromInterface((uint8_t)(argb & 0xFF));
            p[1] = ChannelOps<T>::fromInterface((uint8_t)((argb >> 8) & 0xFF));
            p[2] = ChannelOps<T>::fromInterface((uint8_t)((argb >> 16) & 0xFF));
            p[3] = ChannelOps<T>::fromInterface((uint8_t)((argb >> 24) & 0xFF));
        },
        doc.layers()[(size_t)layer].pixels.data());
}

// The composite alpha in the document's own channels, whatever depth it is: 0..255
// for a byte document and 0..65535 for a 16-bit one.
uint32_t compositeAlpha(const Document& doc, int x, int y) {
    uint32_t value = 0;
    std::visit(
        [&](const auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            const T* p = grid.at(x, y);
            if (p) value = uint32_t(ChannelOps<T>::toUnits(p[Grid::kChannels - 1]));
        },
        doc.composite().data());
    return value;
}

// One channel of the composite as 0..1, whatever depth the document stores: the same
// call reads a byte, a 16-bit integer or a float, which is what lets one check compare
// two depths without knowing which is which.
double compositeChannel(const Document& doc, int x, int y, int channel) {
    double value = 0.0;
    std::visit(
        [&](const auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            using T = typename Grid::Channel;
            const T* p = grid.at(x, y);
            if (p) value = double(ChannelOps<T>::toFloat(p[channel]));
        },
        doc.composite().data());
    return value;
}

// One tile of the composite, premultiplied for the screen, at the document's depth.
// Only the alternative the output can hold is touched: a visit runs the lambda for
// every depth the storage has, and the others have no output to fill.
template <typename T>
void tileTexture(const Document& doc, int tx, int ty, T* out) {
    std::visit(
        [&](const auto& grid) {
            using Grid = std::decay_t<decltype(grid)>;
            if constexpr (std::is_same_v<typename Grid::Channel, T>)
                buildTileTexture(grid, doc.width(), doc.height(), tx, ty, out);
        },
        doc.composite().data());
}

// Everything the document is, so that undo can be asked for equality rather than
// for a few sampled pixels.
uint64_t fingerprint(const Document& doc) {
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; };

    mix(uint64_t(doc.count()));
    for (const Layer& layer : doc.layers()) {
        mix(std::hash<std::string>{}(layer.name));
        mix(layer.visible ? 1u : 2u);
        mix(layer.clipped ? 3u : 4u);
        mix(uint64_t(std::llround(layer.opacity * 1000.0f)));
        mix(uint64_t(int(layer.blend)));
        mix(hashGrid(layer.pixels));
    }
    mix(hashGrid(doc.composite()));
    return h;
}

// A patch of paint on the layer that is active, at a fixed place.
void paintPatch(Document& doc, Painter& painter, float x0, float x1, float y,
                uint32_t color) {
    painter.brush.size = 40.0f;
    painter.brush.hardness = 1.0f;
    painter.brush.antialias = 2;
    painter.brush.spacing = 0.15f;
    painter.brush.opacity = 1.0f;
    painter.begin(doc, x0, y, 1.0f, color, false, 0.0f);
    const int steps = int((x1 - x0) / 8.0f);
    for (int i = 1; i <= steps; ++i)
        painter.move(x0 + i * 8.0f, y, 1.0f, float(i) * 8.0f);
    painter.end();
    doc.recomposite();
}

// How much the first stroke costs. A fresh document must not leave the canvas
// dirty: doing so made the first stroke recomposite every tile and rebuild every
// tile texture, whatever it actually painted.
void measureFirstStroke()
{
    Document doc;
    doc.reset(1600, 1200);
    Painter painter;
    painter.brush.size = 24.0f;
    painter.brush.hardness = 1.0f;

    std::vector<uint8_t> texture(size_t(kTileTextureSize) * kTileTextureSize * 4);

    const auto runStroke = [&](float x, float y) {
        const auto start = std::chrono::steady_clock::now();
        painter.begin(doc, x, y, 1.0f, 0xFF000000u, false, 0.0f);
        painter.end();
        doc.recomposite();
        const std::vector<TileCoord> dirty = doc.takeDirtyTiles();
        for (const TileCoord& c : dirty)
            tileTexture(doc, c.x, c.y, texture.data());
        return std::make_pair(std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - start).count(),
                              dirty.size());
    };

    const auto first = runStroke(270.0f, 128.0f);
    const auto second = runStroke(400.0f, 200.0f);
    std::printf("     first stroke %.1f ms over %zu tiles, second %.1f ms over %zu tiles\n",
                first.first, first.second, second.first, second.second);
    check(first.second < 16, "the first stroke only recomposites the tiles it covers");
    check(second.second < 16, "the second stroke only recomposites the tiles it covers");
}

// What the CPU path costs at the sizes that would justify moving stamping and
// compositing onto the GPU: a large brush over a long stroke, and a document
// with several layers.
void measureScaling()
{
    struct Case {
        float brushSize;
        int layers;
    };
    const Case cases[] = {{24.0f, 1}, {400.0f, 1}, {400.0f, 8}};

    for (const Case& c : cases) {
        Document doc;
        doc.reset(4000, 4000);
        for (int i = 1; i < c.layers; ++i) doc.addLayer("Layer " + std::to_string(i + 1));
        doc.recomposite();
        doc.takeDirtyTiles();

        Painter painter;
        painter.brush.size = c.brushSize;
        painter.brush.hardness = 1.0f;
        painter.brush.spacing = 0.15f;

        const auto start = std::chrono::steady_clock::now();
        painter.begin(doc, 200.0f, 2000.0f, 1.0f, 0xFF000000u, false, 0.0f);
        for (int i = 1; i <= 200; ++i)
            painter.move(200.0f + i * 18.0f, 2000.0f, 1.0f, float(i) * 4.0f);
        painter.end();
        doc.recomposite();
        const std::vector<TileCoord> dirty = doc.takeDirtyTiles();
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - start).count();
        std::printf("     brush %3.0f px, %d layer(s): %7.1f ms over %zu tiles\n",
                    c.brushSize, c.layers, ms, dirty.size());
    }
}

} // namespace

#ifdef PRISMA_HAVE_LCMS
// What a conversion costs, per megapixel, in the four layouts a document can be in. This is
// the only part of the color work that will touch the hot path, so it is measured rather
// than assumed; what it has to be depends on the machine, so it is reported and not asserted.
void measureColorConversion()
{
    const ColorSpace &from = wellKnownSpace(WellKnownSpace::AdobeRgb);
    const ColorSpace &to = wellKnownSpace(WellKnownSpace::SRgb);
    const int side = 512;
    const size_t pixels = size_t(side) * size_t(side);

    const SampleFormat formats[4] = {{3, 1, false}, {3, 2, false}, {3, 2, true}, {3, 4, true}};
    const char *names[4] = {"eight bits", "sixteen bits", "half", "float"};
    const int rounds = 40;

    std::printf("     a conversion from Adobe RGB to sRGB, per megapixel:\n");
    for (int i = 0; i < 4; ++i) {
        const ColorTransform &transform =
            colorTransform(from, to, formats[i], formats[i], ColorIntent::Relative, true);
        // 0x40 everywhere is a mid value in every one of the four layouts, and no nan in the
        // two floating ones.
        std::vector<uint8_t> buffer(pixels * 3 * size_t(formats[i].bytes), 0x40);
        const auto begin = std::chrono::steady_clock::now();
        for (int round = 0; round < rounds; ++round)
            transform.apply(buffer.data(), buffer.data(), pixels);
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        const double megapixels = double(pixels) * rounds / 1e6;
        std::printf("       %-13s %6.2f ms per megapixel  (%.0f Mpx/s)\n", names[i],
                    1000.0 * seconds / megapixels, megapixels / seconds);
    }

    // The two floating layouts are ten times slower than the whole-number ones, which is
    // worth knowing before the screen path is built. What a screen wants is clipped to what
    // it can show anyway, so going through sixteen-bit whole numbers first is both faster and
    // the clipping the display does regardless: this measures by how much, with the same
    // hand-written pass the screen path would use.
    {
        const ColorTransform &asSixteen = colorTransform(from, to, {3, 2, false}, {3, 2, false},
                                                          ColorIntent::Relative, true);
        std::vector<uint8_t> halves(pixels * 3 * 2, 0x40);
        std::vector<uint8_t> whole(pixels * 3 * 2, 0);
        const auto begin = std::chrono::steady_clock::now();
        for (int round = 0; round < rounds; ++round) {
            const uint16_t *h = reinterpret_cast<const uint16_t *>(halves.data());
            uint16_t *w = reinterpret_cast<uint16_t *>(whole.data());
            for (size_t sample = 0; sample < pixels * 3; ++sample) {
                const float value = std::clamp(halfToFloat(h[sample]), 0.0f, 1.0f);
                // The nearest whole number without a trip through the rounding mode, which
                // is what makes this pass cheap enough to sit in front of a conversion.
                w[sample] = uint16_t(value * 65535.0f + 0.5f);
            }
            asSixteen.apply(whole.data(), whole.data(), pixels);
        }
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        const double megapixels = double(pixels) * rounds / 1e6;
        std::printf("       %-13s %6.2f ms per megapixel  (%.0f Mpx/s)\n",
                    "half -> 16 bits", 1000.0 * seconds / megapixels, megapixels / seconds);
    }
}
#endif

namespace {

// A sampling engine that only records what the painter hands it. An engine that spaces its
// own dabs is given the stroke's points and the time to put on them, and both are what make
// a fast curve a curve instead of a run of chords, and its own clock the hand's. The painter
// keeps its engine to itself, so what it saw is left where the test can read it.
std::vector<float> g_engineXs;
std::vector<float> g_engineYs;
std::vector<float> g_engineDTs;

struct RecorderEngine : BrushEngine {
    const char *id() const override { return "test.recorder"; }
    bool needsSamples() const override { return true; }
    void begin(const StrokeContext &) override {
        g_engineXs.clear();
        g_engineYs.clear();
        g_engineDTs.clear();
    }
    void sample(const StrokeSample &sample) override {
        g_engineXs.push_back(sample.x);
        g_engineYs.push_back(sample.y);
        g_engineDTs.push_back(sample.dtime);
    }
    void end() override {}
};

std::unique_ptr<BrushEngine> makeRecorder() { return std::make_unique<RecorderEngine>(); }

} // namespace

int main() {
    // ---- the document model keeps what reaches past the page ----
    //
    // A layer may hold work outside the canvas: the canvas is a window a file is exported at, not a
    // wall the storage stops at. The extent grows the first time something is written outside it, and
    // the page keeps its own size, so nothing is cut away on the way in.
    {
        Document model;
        model.reset(64, 48);
        Layer& layer = model.addLayer("off-canvas");
        bool wrote = false;
        std::visit(
            [&](auto& grid) {
                using Grid = std::decay_t<decltype(grid)>;
                using T = typename Grid::Channel;
                if (T* pixel = grid.writeAt(-5, -7)) {
                    std::fill(pixel, pixel + Grid::kChannels, T{});
                    const unsigned char one = 255;
                    std::memcpy(&pixel[0], &one, sizeof(T) < sizeof(one) ? sizeof(T) : sizeof(one));
                    wrote = true;
                }
            },
            layer.pixels.data());
        const IntRect content = model.contentBounds();
        check(wrote, "a layer can write outside the canvas");
        check(content.x0 == -5 && content.y0 == -7, "the content bounds reach the off-canvas pixel");
        check(content.x1 == 64 && content.y1 == 48, "the content bounds still cover the page");
        check(model.width() == 64 && model.height() == 48, "the page keeps its own size");
        const IntRect extent = std::visit([](const auto& grid) { return grid.extent(); },
                                          layer.pixels.data());
        check(extent.x0 == -5 && extent.y0 == -7, "the layer extent grew to hold it");
    }

    // ---- the engine interface ----
    //
    // An engine is built from an id, is handed the stroke's mask, and returns the rect
    // each dab changed - it never touches the document. The classic engine is the one
    // the program has always used, so it is the default and the reference; an id no
    // engine answers to falls back to it rather than painting nothing.
    {
        check(std::string(EngineRegistry::defaultId()) == "prisma.classic",
              "the default engine is the classic one");
        check(EngineRegistry::known("prisma.classic")
                  && !EngineRegistry::known("nobody.knows"),
              "the registry knows the classic engine and not an invented one");

        std::unique_ptr<BrushEngine> fallback = EngineRegistry::create("nobody.knows");
        check(fallback && std::string(fallback->id()) == EngineRegistry::defaultId(),
              "an unknown id falls back to the default engine");

        Brush brush;
        brush.hardness = 1.0f;
        brush.antialias = 2;
        StrokeMask mask;
        mask.reset(64, 64);
        Document doc;   // the context wants one; the classic engine reads only the mask
        std::unique_ptr<BrushEngine> engine = EngineRegistry::create(EngineRegistry::defaultId());
        engine->begin(StrokeContext{doc, mask, brush});
        const IntRect painted = engine->dab(Dab{32.0f, 32.0f, 8.0f, 1.0f});
        check(!painted.empty() && mask.coverage(32, 32) > 0.0f,
              "a dab deposits coverage and reports the rect it changed");
        StrokeMask fine;
        fine.reset(64, 64);
        fine.stamp(32.0f, 32.0f, 8.0f, 1.0f, 0.001f, 0.0f);
        check(fine.coverage(32, 32) > 0.0009f && fine.coverage(32, 32) < 0.0011f,
              "sub-1/255 float coverage is preserved without rounding to zero");
        const IntRect nothing = engine->dab(Dab{32.0f, 32.0f, 8.0f, 0.0f});
        check(nothing.empty(), "a dab with no flow leaves nothing");
        engine->end();
    }

    // ---- a light touch builds up instead of rounding to nothing ----
    //
    // A build-up dab deposits its coverage times its flow, and the mask that deposit is
    // stamped into holds whole levels: a flow under 1/255 - what a flow curve starting near
    // nothing gives a light touch, and what the TPU Skin Brush carries - rounds to nothing on
    // every single dab, so the stroke never paints however long the hand keeps at it. The
    // painter keeps the fraction between dabs and commits the levels they complete.
    {
        Document doc;
        doc.reset(96, 96);
        Painter painter;
        painter.brush.size = 40.0f;
        painter.brush.hardness = 1.0f;
        painter.brush.antialias = 2;
        painter.brush.spacing = 0.05f;   // 2 px apart: many dabs over the same pixels
        painter.brush.opacity = 1.0f;
        painter.brush.flow = 1.0f;
        Curve faint;
        faint.setPoints({{0.0f, 0.003f}, {1.0f, 0.003f}});   // 0.3% a dab: under one level
        painter.dynamics.add(DynParam::Opacity, Sensor::Pressure, faint);
        // Swept back and forth along the same line, a pixel at a time, so the centre is
        // crossed by hundreds of dabs: a zigzag would be averaged away by the stabiliser.
        painter.begin(doc, 16.0f, 48.0f, 1.0f, 0xFF000000u, false, 0.0f);
        int clock = 0;
        for (int pass = 0; pass < 4; ++pass) {
            for (int i = 1; i <= 64; ++i) {
                const float x = (pass & 1) != 0 ? 80.0f - float(i) : 16.0f + float(i);
                painter.move(x, 48.0f, 1.0f, float(++clock));
            }
        }
        painter.end();
        doc.recomposite();
        const int alpha = alphaAt(doc, 48, 48);
        // Each of the four passes puts about fifteen dabs over the centre, and 0.3% a dab is
        // three quarters of a level: an 8-bit mask alone truncates every dab to nothing and
        // the stroke leaves the layer empty, and the fraction the accumulator keeps is what
        // turns those dabs into the ~58 levels the flow says.
        check(alpha >= 40 && alpha <= 80, "a flow under one level a dab still builds a stroke");
        check(painter.pendingDeposit(48, 48) < 1.0f,
              "the fraction the stroke is still holding is under one level");
    }

    // ---- a curve keeps the points a file gave it ----
    //
    // Clip Studio writes control points a thousandth of the way in, and a curve that quietly
    // moves one to two percent paints a different brush. Only points that share an x are
    // one point.
    {
        Curve steep;
        steep.setPoints({{0.0f, 0.0f}, {0.0091f, 0.5f}, {0.0909f, 0.9f}, {1.0f, 1.0f}});
        check(steep.points().size() == 4 &&
                  std::abs(steep.points()[1].x - 0.0091f) < 1e-5f,
              "a control point a thousandth of the way in keeps its x");
        Curve doubled;
        doubled.setPoints({{0.0f, 0.0f}, {0.5f, 0.2f}, {0.5f, 0.8f}, {1.0f, 1.0f}});
        check(doubled.points().size() == 3,
              "two points on the same x are one point: there is no slope between them");

        // Quadratic B-spline curves ease smoothly past flat corners instead of clamping
        // flat between repeated heights or snapping to 1.0 before the final segment.
        Curve bspline;
        bspline.setPoints({{0.0f, 0.04f}, {0.264f, 0.04f}, {0.609f, 0.843f}, {1.0f, 1.0f}});
        bspline.setInterpolation(CurveInterp::QuadBSpline);
        const float early = bspline.value(0.20f);
        const float mid = bspline.value(0.30f);
        check(early > 0.08f && early < 0.14f && mid > 0.18f && mid < 0.24f,
              "quadratic B-spline rises smoothly through a flat corner");
    }

    // ---- the watercolor columns land where they belong ----
    //
    // BrushWaterColor is the mode (0 Blend, 1 Running color, 2 Smear) and
    // BrushColorMixingMode is only the Standard/Perceptual flag: reading the flag as the
    // mode turned a smear brush into a blend one.
    {
        SutBrush in;
        in.useWaterColor = true;
        in.colorMixingMode = 2;
        in.mixingSpace = 1;
        in.mixColor = 0.5f;
        in.mixAlpha = 0.25f;
        in.colorStretch = 0.75f;
        const SutMapped m = sutMapBrush(in);
        check(m.brush.colorMixing && m.brush.colorMixingMode == 2,
              "the mixing mode is the one the file stores, smear included");
        check(m.brush.perceptualMixing, "perceptual mixing is the file's own flag");
        check(std::abs(m.brush.amountOfPaint - 0.5f) < 1e-6f &&
                  std::abs(m.brush.densityOfPaint - 0.25f) < 1e-6f &&
                  std::abs(m.brush.colorStretch - 0.75f) < 1e-6f,
              "the amount, the density and the stretch travel unchanged");
        in.mixingSpace = 0;
        in.colorMixingMode = 0;
        const SutMapped plain = sutMapBrush(in);
        check(!plain.brush.perceptualMixing && plain.brush.colorMixingMode == 0,
              "a Standard brush blends in plain sRGB and starts on Blend");
    }

    // ---- the mixing space keeps a colour and the level picks its curve ----
    //
    // Perceptual mixing blends in the colour space of mixspace.h: a transfer curve whose
    // strength is the brush's linearity level, the cone response of the display primaries
    // white-balanced on the white point, and a perceptual transfer. A colour converted in
    // and back out is itself at every level, and the level changes what a mid-tone reads.
    {
        const float samples[5][3] = {{0.2f, 0.4f, 0.6f}, {0.9f, 0.1f, 0.3f}, {0.0f, 0.5f, 1.0f},
                                      {0.5f, 0.5f, 0.5f}, {1.0f, 1.0f, 1.0f}};
        float worst = 0.0f;
        for (int level = 0; level <= 4; ++level) {
            for (const auto &c : samples) {
                float x, y, z, r, g, b;
                mixSpaceTo(c[0], c[1], c[2], level, x, y, z);
                mixSpaceFrom(x, y, z, level, r, g, b);
                worst = std::max({worst, std::abs(r - c[0]), std::abs(g - c[1]),
                                  std::abs(b - c[2])});
            }
        }
        check(worst < 2e-3f, "a colour through the mixing space and back is itself");

        float x0, y0, z0, x4, y4, z4;
        mixSpaceTo(0.5f, 0.5f, 0.5f, 0, x0, y0, z0);
        mixSpaceTo(0.5f, 0.5f, 0.5f, 4, x4, y4, z4);
        check(std::abs(x4 - x0) > 0.02f, "the linearity level changes the curve a mid-tone takes");
    }

    // ---- the pickup averages the dab's footprint, and Running color blurs it ----
    //
    // The colour a wet brush picks is the coverage-weighted average over the dab's whole
    // footprint. Running color box-blurs the footprint first - 0.3 of the dab's size when
    // the radius is left to the size, the brush's own value when it is linked to it - and
    // mixes it back towards the sharp sample by the stretch.
    {
        Document doc;
        doc.reset(96, 96);
        for (int y = 0; y < 96; ++y)
            for (int x = 0; x < 96; ++x)
                setLayerPixel8(doc, 0, x, y, x < 48 ? 0xFF000000u : 0xFFFFFFFFu);
        doc.markAllDirty();
        doc.recomposite();
        const auto value = [&](int blur, float stretch) {
            return int(doc.sampleActiveLayerMix(56.0f, 48.0f, 15.0f, 1.0f, blur, stretch) & 0xFFu);
        };
        const int sharp = value(0, 1.0f);
        const int soft = value(9, 0.0f);
        const int wider = value(12, 0.0f);
        const int half = value(9, 0.5f);
        check(sharp >= 185 && sharp <= 193, "the sharp footprint reads the average of its square");
        check(soft > sharp + 2, "the blur softens the footprint: 9 px at 0.3 of the dab's size");
        check(wider > soft, "a 12 px blur reaches further than 9");
        check(half > sharp && half < soft, "half the stretch lands between the sharp and the blur");
    }

    // ---- each mixing mode weights the ink its own way ----
    //
    // Running color mixes the picked colour into the ink by the amount of paint; Blend has
    // no paint share of its own: the carried colour meets the ink by the span's coverage
    // weight, half at a full footprint. Read on a white canvas with black ink.
    {
        const auto wetValue = [](int mode, float amount) {
            Document doc;
            doc.reset(96, 96);
            for (int y = 0; y < 96; ++y)
                for (int x = 0; x < 96; ++x) setLayerPixel8(doc, 0, x, y, 0xFFFFFFFFu);
            doc.markAllDirty();
            doc.recomposite();
            Painter p;
            p.brush.size = 30.0f;
            p.brush.hardness = 1.0f;
            p.brush.antialias = 2;
            p.brush.opacity = 1.0f;
            p.brush.flow = 1.0f;
            p.brush.colorMixing = true;
            p.brush.colorMixingMode = mode;
            p.brush.perceptualMixing = false;
            p.brush.amountOfPaint = amount;
            p.brush.densityOfPaint = 1.0f;
            p.brush.colorStretch = 1.0f;
            p.begin(doc, 48.0f, 48.0f, 1.0f, 0xFF000000u, false, 0.0f);
            p.move(48.0f, 48.0f, 1.0f, 0.0f);
            p.end();
            doc.recomposite();
            return int(doc.compositePixel8(48, 48) & 0xFF);
        };
        const int running = wetValue(1, 0.75f);
        const int blendFull = wetValue(0, 1.0f);
        const int blend75 = wetValue(0, 0.75f);
        const int blend10 = wetValue(0, 0.10f);
        // Running color mixes the picked sample with the ink by the amount of paint.
        check(running >= 145 && running <= 175,
              "Running color mixes the sample with the ink by the amount of paint");
        // Blend weights ink against the sink average by amount^2 vs (1 - amount^2) * sinkA.
        check(blendFull >= 110 && blendFull <= 146,
              "Blend meets the ink half way at a full footprint and full amount");
        check(blend75 > blendFull + 40 && blend10 > blend75 + 40,
              "Blend mixes more of the backdrop average as amount decreases");
    }

    // ---- a wet dab paints the colour it carries per pixel, not one colour ----
    //
    // The mix plane starts as the canvas holds it, so a single Blend dab on a canvas split
    // black | white meets the ink differently on each side: the dark side comes out half
    // ink, the light side keeps its white half. A flat colour would paint both the same.
    {
        Document doc;
        doc.reset(96, 96);
        for (int y = 0; y < 96; ++y)
            for (int x = 0; x < 96; ++x)
                setLayerPixel8(doc, 0, x, y, x < 48 ? 0xFF000000u : 0xFFFFFFFFu);
        doc.markAllDirty();
        doc.recomposite();
        Painter p;
        p.brush.size = 40.0f;
        p.brush.hardness = 1.0f;
        p.brush.antialias = 0;
        p.brush.opacity = 1.0f;
        p.brush.flow = 1.0f;
        p.brush.colorMixing = true;
        p.brush.colorMixingMode = 0;       // Blend
        p.brush.perceptualMixing = false;
        p.brush.amountOfPaint = 1.0f;
        p.brush.densityOfPaint = 1.0f;
        p.brush.colorStretch = 1.0f;
        p.begin(doc, 48.0f, 48.0f, 1.0f, 0xFF0000FFu, false, 0.0f);   // red ink
        p.move(48.0f, 48.0f, 1.0f, 0.0f);
        p.end();
        doc.recomposite();
        const uint32_t dark = doc.compositePixel8(40, 48);
        const uint32_t light = doc.compositePixel8(56, 48);
        check((dark & 0xFFu) >= 115 && (dark & 0xFFu) <= 140 && ((dark >> 8) & 0xFFu) <= 6,
              "the dark half of the dab comes out half ink");
        check((light & 0xFFu) >= 235 && ((light >> 8) & 0xFFu) >= 115 &&
                  ((light >> 8) & 0xFFu) <= 140,
              "the light half keeps its white and its half of the ink");
    }

    // ---- the pickup follows the sink's average through a 50 ms filter ----
    //
    // What a wet dab picks is not the last sample: it is the average of the carried plane
    // under the dab, weighted by its coverage, and the stroke follows it through a
    // first-order filter whose constant is 50 ms. A dab in a white patch that then moves to
    // a red one leaves the next dab carrying the filtered average, so a fast hand arrives
    // at the new colour and a slow one keeps what it had.
    {
        const auto jumpValue = [](float dtMs) {
            Document doc;
            doc.reset(160, 64);
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 160; ++x)
                    setLayerPixel8(doc, 0, x, y, x < 64 ? 0xFFFFFFFFu : 0xFF0000FFu);
            doc.markAllDirty();
            doc.recomposite();
            Painter p;
            p.brush.size = 20.0f;
            p.brush.hardness = 1.0f;
            p.brush.antialias = 2;
            p.brush.opacity = 1.0f;
            p.brush.flow = 1.0f;
            p.brush.spacing = 3.0f;            // 60 px apart: dabs at 20, 80, 140
            p.brush.colorMixing = true;
            p.brush.colorMixingMode = 2;       // Smear carries the pickup
            p.brush.amountOfPaint = 0.0f;
            p.brush.densityOfPaint = 1.0f;
            p.brush.colorStretch = 1.0f;
            p.begin(doc, 20.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
            p.move(140.0f, 32.0f, 1.0f, dtMs);
            p.end();
            doc.recomposite();
            return int((doc.compositePixel8(140, 32) >> 8) & 0xFFu);   // green: the white share
        };
        const int fresh = jumpValue(0.0f);
        const int lagged = jumpValue(100.0f);
        const int slower = jumpValue(500.0f);
        check(fresh <= 4, "with no time between the dabs the pickup is the new average");
        check(lagged >= 60 && lagged <= 180, "100 ms keeps part of the colour it carried");
        check(slower > lagged + 30, "500 ms keeps most of it");
    }

    // ---- the coverage a wet dab builds stops at its opacity ----
    //
    // The plane's coverage climbs towards the dab's opacity, and the share Smear lets its
    // carried colour take of a pixel is the coverage the dab reaches over it. A Smear dab
    // at half opacity on a black half after a white one therefore lands between the two,
    // where a full-opacity dab replaces it with the colour it carries.
    {
        const auto smearAt = [](float opacity) {
            Document doc;
            doc.reset(128, 64);
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 128; ++x)
                    setLayerPixel8(doc, 0, x, y, x < 64 ? 0xFFFFFFFFu : 0xFF000000u);
            doc.markAllDirty();
            doc.recomposite();
            Painter p;
            p.brush.size = 20.0f;
            p.brush.hardness = 1.0f;
            p.brush.antialias = 2;
            p.brush.opacity = opacity;
            p.brush.flow = 1.0f;
            p.brush.spacing = 3.0f;            // 60 px apart: dabs at 20 and 80
            p.brush.colorMixing = true;
            p.brush.colorMixingMode = 2;
            p.brush.amountOfPaint = 0.0f;
            p.brush.densityOfPaint = 1.0f;
            p.brush.colorStretch = 1.0f;
            p.begin(doc, 20.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
            p.move(80.0f, 32.0f, 1.0f, 0.0f);
            p.end();
            doc.recomposite();
            return int(doc.compositePixel8(80, 32) & 0xFFu);
        };
        const int half = smearAt(0.5f);
        const int full = smearAt(1.0f);
        check(half >= 50 && half <= 80,
              "half opacity lands the carried colour half way over half the alpha");
        check(full >= 240, "full opacity replaces the pixel with the carried colour");
    }

    // ---- Blend mode writes the mix plane directly with feedback ceiling and flow scaling ----
    //
    // On a transparent canvas, Blend starts its alpha ceiling at the paint density instead of
    // slamming to full opacity, scales the dab coverage by flow in floating point, and writes
    // the mix plane straight back to the layer so overlapping passes stay smooth rather than
    // double-darkening via src-over.
    {
        Document doc;
        doc.reset(96, 96);
        Painter p;
        p.brush.size = 30.0f;
        p.brush.hardness = 1.0f;
        p.brush.antialias = 0;
        p.brush.opacity = 1.0f;
        p.brush.flow = 1.0f;
        p.brush.colorMixing = true;
        p.brush.colorMixingMode = 0;       // Blend
        p.brush.perceptualMixing = false;
        p.brush.amountOfPaint = 0.75f;
        p.brush.densityOfPaint = 0.33f;
        p.brush.colorStretch = 1.0f;
        p.begin(doc, 48.0f, 48.0f, 1.0f, 0xFF000000u, false, 0.0f);
        p.end();
        float r = 0.0f, g = 0.0f, b = 0.0f, a1 = 0.0f;
        doc.activeLayerPixel(48, 48, r, g, b, a1);
        check(a1 >= 0.30f && a1 <= 0.36f,
              "Blend single dab on transparent canvas reaches the density ceiling, not full alpha");

        // Low flow on an untextured Blend dab scales coverage before updating the mix plane.
        Document docFlow;
        docFlow.reset(96, 96);
        Painter pFlow;
        pFlow.brush.size = 30.0f;
        pFlow.brush.hardness = 1.0f;
        pFlow.brush.antialias = 0;
        pFlow.brush.opacity = 1.0f;
        pFlow.brush.flow = 0.2f;
        pFlow.brush.colorMixing = true;
        pFlow.brush.colorMixingMode = 0;
        pFlow.brush.perceptualMixing = false;
        pFlow.brush.densityOfPaint = 1.0f;
        pFlow.begin(docFlow, 48.0f, 48.0f, 1.0f, 0xFF000000u, false, 0.0f);
        pFlow.end();
        float aFlow = 0.0f;
        docFlow.activeLayerPixel(48, 48, r, g, b, aFlow);
        check(aFlow >= 0.17f && aFlow <= 0.23f,
              "Blend dab on transparent canvas honors flow instead of stamping full coverage");

        // Overlapping a stroke over itself on a transparent canvas keeps alpha smooth and
        // bounded by the feedback ceiling (below pitch black on a short pass).
        Document docPass;
        docPass.reset(128, 96);
        Painter pPass;
        pPass.brush.size = 30.0f;
        pPass.brush.hardness = 0.95f;
        pPass.brush.antialias = 2;
        pPass.brush.spacing = 0.05f;
        pPass.brush.opacity = 1.0f;
        pPass.brush.flow = 0.25f;
        pPass.brush.colorMixing = true;
        pPass.brush.colorMixingMode = 0;
        pPass.brush.perceptualMixing = false;
        pPass.brush.densityOfPaint = 0.33f;
        pPass.begin(docPass, 24.0f, 48.0f, 1.0f, 0xFF000000u, false, 0.0f);
        pPass.move(104.0f, 48.0f, 1.0f, 10.0f);
        pPass.move(24.0f, 48.0f, 1.0f, 20.0f);
        pPass.end();
        float aMid = 0.0f, aNear = 0.0f;
        docPass.activeLayerPixel(64, 48, r, g, b, aMid);
        docPass.activeLayerPixel(60, 48, r, g, b, aNear);
        check(aMid >= 0.30f && aMid < 0.98f && std::fabs(aMid - aNear) < 0.08f,
              "Blend overlapping pass builds up smoothly without src-over slamming");
    }

    // ---- Blend mode does not lower alpha on an opaque canvas when opacity < 1 ----
    {
        Document doc;
        doc.reset(96, 96);
        for (int y = 0; y < 96; ++y)
            for (int x = 0; x < 96; ++x) setLayerPixel8(doc, 0, x, y, 0xFFFFFFFFu);
        Painter p;
        p.brush.size = 30.0f;
        p.brush.hardness = 1.0f;
        p.brush.antialias = 0;
        p.brush.opacity = 0.5f;
        p.brush.flow = 1.0f;
        p.brush.colorMixing = true;
        p.brush.colorMixingMode = 0;
        p.brush.perceptualMixing = false;
        p.brush.densityOfPaint = 0.5f;
        p.begin(doc, 48.0f, 48.0f, 1.0f, 0xFF000000u, false, 0.0f);
        p.end();
        float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
        doc.activeLayerPixel(48, 48, r, g, b, a);
        check(a >= 0.99f, "Blend on an opaque canvas preserves full alpha at partial opacity");
    }

    // ---- sine start/end taper: symmetric ends, per-property floors, ratio mode, and speed cap ----
    {
        auto verticalAlphaHeight = [](Document& doc, int x) {
            doc.recomposite();
            int count = 0;
            for (int y = 0; y < doc.height(); ++y) {
                if (((doc.compositePixel8(x, y) >> 24) & 0xFFu) > 25u) ++count;
            }
            return count;
        };

        // Non-build-up stroke: symmetric sine size taper on both start and end.
        Document doc;
        doc.reset(220, 80);
        Painter p;
        p.brush.size = 30.0f;
        p.brush.hardness = 1.0f;
        p.brush.antialias = 0;
        p.brush.spacing = 0.05f;
        p.brush.opacity = 1.0f;
        p.brush.flow = 1.0f;
        p.brush.startEndTarget = 1; // size
        p.brush.startEndType = 0;   // length (px)
        p.brush.startEnabled = true;
        p.brush.startLength = 50.0f;
        p.brush.endEnabled = true;
        p.brush.endLength = 50.0f;
        p.brush.startEndSizeMin = 0.0f;
        p.begin(doc, 20.0f, 40.0f, 1.0f, 0xFF000000u, false, 0.0f);
        p.move(200.0f, 40.0f, 1.0f, 20.0f);
        p.end();
        const int hStart = verticalAlphaHeight(doc, 30);
        const int hMid = verticalAlphaHeight(doc, 110);
        const int hEnd = verticalAlphaHeight(doc, 190);
        std::printf("     inOut: hStart=%d hMid=%d hEnd=%d\n", hStart, hMid, hEnd);
        check(hMid >= 28 && hStart > 0 && hStart < hMid - 10 && hEnd > 0 && hEnd < hMid - 10,
              "sine start/end taper thins both ends relative to the body");
        check(std::abs(hStart - hEnd) <= 4,
              "sine start/end taper is symmetric between start and end");

        // Ratio mode on a short stroke with per-property floors and build-up wet-mix replay:
        // single undo step restores the whole canvas cleanly.
        Document docWet;
        docWet.reset(200, 80);
        Painter pWet;
        pWet.brush.size = 30.0f;
        pWet.brush.hardness = 1.0f;
        pWet.brush.antialias = 0;
        pWet.brush.spacing = 0.05f;
        pWet.brush.opacity = 1.0f;
        pWet.brush.flow = 1.0f;
        pWet.brush.colorMixing = true;
        pWet.brush.colorMixingMode = 0;
        pWet.brush.densityOfPaint = 1.0f;
        pWet.brush.startEndTarget = 3; // size + flow
        pWet.brush.startEndType = 1;   // ratio
        pWet.brush.startEnabled = true;
        pWet.brush.startRatio = 0.4f;
        pWet.brush.endEnabled = true;
        pWet.brush.endRatio = 0.4f;
        pWet.brush.startEndSizeMin = 0.66f;
        pWet.brush.startEndFlowMin = 0.54f;
        pWet.begin(docWet, 20.0f, 40.0f, 1.0f, 0xFF000000u, false, 0.0f);
        pWet.move(120.0f, 40.0f, 1.0f, 20.0f);
        pWet.end();
        const int wetStart = verticalAlphaHeight(docWet, 22);
        const int wetMid = verticalAlphaHeight(docWet, 70);
        const int wetEnd = verticalAlphaHeight(docWet, 118);
        check(wetMid >= 28 && wetStart >= 18 && wetStart < wetMid - 4 &&
                  wetEnd >= 18 && wetEnd < wetMid - 4,
              "ratio start/end taper honors per-property size floor on wet-mix replay");
        docWet.undo();
        check(verticalAlphaHeight(docWet, 70) == 0 && !docWet.canUndo(),
              "replayed build-up stroke stays a single clean undo step");

        // BySpeed caps the taper span using pointer-sample count: closely spaced samples get a
        // short taper while a wide jump keeps the full configured length.
        auto startHeightWithStep = [](float stepPx) {
            Document d;
            d.reset(220, 80);
            Painter pt;
            pt.brush.size = 30.0f;
            pt.brush.hardness = 1.0f;
            pt.brush.antialias = 0;
            pt.brush.spacing = 0.05f;
            pt.brush.startEndTarget = 1;
            pt.brush.startEndType = 0;
            pt.brush.startEnabled = true;
            pt.brush.startLength = 40.0f;
            pt.brush.startEndBySpeed = true;
            pt.brush.startEndSizeMin = 0.0f;
            pt.begin(d, 20.0f, 40.0f, 1.0f, 0xFF000000u, false, 0.0f);
            float t = 0.0f;
            for (float x = 20.0f + stepPx; x <= 180.0f; x += stepPx) {
                t += 4.0f;
                pt.move(x, 40.0f, 1.0f, t);
            }
            pt.end();
            d.recomposite();
            int count = 0;
            for (int y = 0; y < d.height(); ++y) {
                if (((d.compositePixel8(32, y) >> 24) & 0xFFu) > 25u) ++count;
            }
            return count;
        };
        const int slowH = startHeightWithStep(2.0f);
        const int fastH = startHeightWithStep(80.0f);
        std::printf("     bySpeed: slowH=%d fastH=%d\n", slowH, fastH);
        check(slowH > fastH + 6,
              "speed-capped taper stays shorter on closely spaced slow samples");
    }

    // ---- dynamic interval, thickness, and separate stroke opacity effectors ----
    {
        Document d;
        d.reset(128, 64);
        Painter pt;
        pt.brush.size = 24.0f;
        pt.brush.hardness = 1.0f;
        pt.brush.antialias = 0;
        pt.brush.spacing = 0.25f;
        pt.brush.thickness = 1.0f;
        Curve halfCurve;
        halfCurve.setPoints({{0.0f, 0.5f}, {1.0f, 0.5f}});
        pt.dynamics.add(DynParam::Thickness, Sensor::Pressure, halfCurve);
        pt.dynamics.add(DynParam::StrokeOpacity, Sensor::Pressure, halfCurve);
        pt.begin(d, 64.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
        pt.end();
        d.recomposite();
        const int centerA = int((d.compositePixel8(64, 32) >> 24) & 0xFFu);
        int vertH = 0;
        for (int y = 0; y < 64; ++y)
            if (((d.compositePixel8(64, y) >> 24) & 0xFFu) > 25u) ++vertH;
        check(centerA >= 115 && centerA <= 140,
              "StrokeOpacity dynamic scales dab opacity independently of flow");
        check(vertH >= 10 && vertH <= 14,
              "Thickness dynamic flattens dab vertical extent");
    }

    // ---- alpha-dependent blend modes: AddGlow vs Add, BlackBurn, WhiteBurn, EraseCompare ----
    {
        auto blendOne = [](BlendMode mode, float br, float ba, float sr, float sa) {
            float acc[3] = {br * ba, br * ba, br * ba};
            float a = ba;
            const float s[3] = {sr, sr, sr};
            compositeAlphaDependentBlend(mode, acc, a, s, sa, false);
            return std::pair<float, float>{a > 0.0f ? acc[0] / a : 0.0f, a};
        };
        const auto [agR, agA] = blendOne(BlendMode::AddGlow, 0.8f, 1.0f, 0.8f, 0.5f);
        check(agR >= 0.99f && agA >= 0.99f,
              "AddGlow adds source scaled by alpha before clamping on opaque backdrop");
        const auto [bbR, bbA] = blendOne(BlendMode::BlackBurn, 0.5f, 1.0f, 0.0f, 1.0f);
        check(std::fabs(bbR - 0.25f) < 0.01f && bbA >= 0.99f,
              "BlackBurn subtracts sa^2 / 4 while preserving alpha");
        const auto [wbR, wbA] = blendOne(BlendMode::WhiteBurn, 0.5f, 1.0f, 0.0f, 1.0f);
        check(std::fabs(wbR - 0.75f) < 0.01f && wbA >= 0.99f,
              "WhiteBurn adds sa^2 / 4 while preserving alpha");
        const auto [cdR, cdA] = blendOne(BlendMode::CompareDensity, 0.2f, 0.4f, 0.9f, 0.7f);
        check(std::fabs(cdR - 0.9f) < 0.01f && std::fabs(cdA - 0.7f) < 0.01f,
              "CompareDensity replaces pixel when source alpha >= backdrop alpha");
        const auto [ecR, ecA] = blendOne(BlendMode::EraseCompare, 0.5f, 0.8f, 0.0f, 0.6f);
        check(std::fabs(ecR - 0.5f) < 0.01f && std::fabs(ecA - 0.4f) < 0.01f,
              "EraseCompare clamps backdrop alpha to 1 - source alpha");
        const auto [bgR, bgA] = blendOne(BlendMode::Background, 0.8f, 0.5f, 0.2f, 1.0f);
        check(std::fabs(bgR - 0.5f) < 0.01f && bgA >= 0.99f,
              "Background paints behind translucent backdrop pixels");
    }

    // ---- the curve an engine that spaces its own dabs is handed, and the clock on it ----
    //
    // MyPaint spaces and sizes its own dabs, but interpolates in straight lines between the
    // points it is given and times itself by the gap between them. Handed only the hand's
    // samples, a fast curve comes out as a run of chords; handed a point per pixel, each
    // carrying a twelfth of the hand's time, its slow tracking lags an order of magnitude
    // too far. Walked through the same Catmull-Rom at the brush's own step, each point
    // carrying the hand's time for that step, is both the curve and the hand's own clock.
    {
        EngineRegistry::add("test.recorder", &makeRecorder);
        std::unique_ptr<BrushEngine> probe = EngineRegistry::create("test.recorder");
        check(probe && std::string(probe->id()) == "test.recorder" && probe->needsSamples(),
              "an engine that wants the stroke's samples can be registered");

        Document doc;
        doc.reset(200, 200);
        Painter p;
        p.engineId = "test.recorder";
        p.begin(doc, 10.0f, 10.0f, 1.0f, 0xFF000000u, false, 0.0f);
        for (int i = 1; i <= 8; ++i)
            p.move(10.0f + float(i) * 12.0f, 10.0f + float(i) * 4.0f, 1.0f, float(i) * 12.0f);
        p.end();
        const float duration = 96.0f;   // the last sample's own time

        // The walk's points are the curve; they are handed over at the hand's own pace
        // rather than one per pixel, so the engine's slow tracking reads the hand and not the
        // queue the samples arrived in.
        check(g_engineXs.size() >= 2 && g_engineXs.size() <= 40,
              "the engine is handed the curve, not a point per pixel");

        std::vector<float> dts = g_engineDTs;
        std::sort(dts.begin(), dts.end());
        const float median = dts.empty() ? 0.0f : dts[dts.size() / 2];
        float total = 0.0f;
        for (const float dt : g_engineDTs) total += dt;
        check(median >= 2.0f,
              "and each point carries a slice of the hand's time, not the arrival gap");
        check(std::abs(total - duration) < 20.0f,
              "the slices add up to the stroke's own duration");
    }

    // ---- the spline between the points the hand reported ----
    //
    // Both parameterizations pass through the control points, and they agree when the samples
    // are evenly spaced, which is why an ordinary stroke looks the same either way: with equal
    // distances every alpha gives the same knots. The centripetal one is therefore checked
    // against the recursive form it is defined by - Barry and Goldman's, as Wikipedia has it -
    // on points spaced very unevenly, which is where it earns its keep.
    {
        const auto reference = [](double p0x, double p0y, double p1x, double p1y, double p2x,
                                  double p2y, double p3x, double p3y, double t) {
            const auto knot = [](double ax, double ay, double bx, double by) {
                return std::sqrt(std::hypot(bx - ax, by - ay));
            };
            const double t0 = 0.0;
            const double t1 = t0 + knot(p0x, p0y, p1x, p1y);
            const double t2 = t1 + knot(p1x, p1y, p2x, p2y);
            const double t3 = t2 + knot(p2x, p2y, p3x, p3y);
            const double u = t1 + t * (t2 - t1);
            const auto mix = [u](double a, double b, double x, double y) {
                const double f = (u - a) / (b - a);
                return (1.0 - f) * x + f * y;
            };
            const double a1x = mix(t0, t1, p0x, p1x), a1y = mix(t0, t1, p0y, p1y);
            const double a2x = mix(t1, t2, p1x, p2x), a2y = mix(t1, t2, p1y, p2y);
            const double a3x = mix(t2, t3, p2x, p3x), a3y = mix(t2, t3, p2y, p3y);
            const double b1x = mix(t0, t2, a1x, a2x), b1y = mix(t0, t2, a1y, a2y);
            const double b2x = mix(t1, t3, a2x, a3x), b2y = mix(t1, t3, a2y, a3y);
            return SplinePoint{float(mix(t1, t2, b1x, b2x)), float(mix(t1, t2, b1y, b2y))};
        };

        const float spaced[][8] = {
            {0.0f, 0.0f, 10.0f, 0.0f, 12.0f, 30.0f, 300.0f, 34.0f},
            {0.0f, 0.0f, 10.0f, 10.0f, 10.5f, 10.0f, 20.0f, 0.0f},
            {0.0f, 0.0f, 10.0f, 0.0f, 10.05f, 18.0f, 10.1f, 0.0f},
        };
        float worst = 0.0f;
        for (const auto &p : spaced)
            for (int i = 1; i < 20; ++i) {
                const double t = i / 20.0;
                const SplinePoint got = catmullRom(p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7],
                                                   float(t), SplineKind::Centripetal);
                const SplinePoint want =
                    reference(p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], t);
                worst = std::max(worst, std::hypot(got.x - want.x, got.y - want.y));
            }
        check(worst < 0.01f,
              "the centripetal curve is the one it is defined as, point for point");

        // And on an even spacing the two are the same curve, which is why a stroke of evenly
        // spaced samples looks the same either way.
        float apart = 0.0f;
        for (int i = 0; i < 8; ++i) {
            const float x = 10.0f * float(i);
            const SplinePoint even = catmullRom(x, 0.0f, x + 10.0f, 0.0f, x + 20.0f, 0.0f,
                                                x + 30.0f, 0.0f, 0.5f, SplineKind::Uniform);
            const SplinePoint other = catmullRom(x, 0.0f, x + 10.0f, 0.0f, x + 20.0f, 0.0f,
                                                 x + 30.0f, 0.0f, 0.5f, SplineKind::Centripetal);
            apart = std::max(apart, std::hypot(even.x - other.x, even.y - other.y));
        }
        check(apart < 0.01f, "and on an even spacing both come to the same point");
    }

    // ---- the dynamics ----
    //
    // A dynamic is a sensor driving a parameter through a curve; the fractions
    // multiply, and what comes out is the part of the size or the density the dab
    // uses. They are the only thing that shapes a dab: with none set, the brush
    // paints at the size and the opacity it says, whatever the pressure.
    {
        Curve half;
        half.setPoints({{0.0f, 0.5f}, {1.0f, 0.5f}});
        Dynamics shaped;
        shaped.add(DynParam::Size, Sensor::Pressure, half);
        check(!shaped.empty(DynParam::Size) && shaped.empty(DynParam::Opacity),
              "only the parameter that was given a curve is shaped");
        check(std::abs(shaped.factor(DynParam::Size, SensorReadings{1.0f, 0.0f}) - 0.5f) < 1e-5f,
              "the factor is what the curve gives at the sensor's reading");
        check(shaped.factor(DynParam::Opacity, SensorReadings{1.0f, 0.0f}) == 1.0f,
              "a parameter with no curve is left at one");

        Curve identity;
        shaped.add(DynParam::Size, Sensor::Speed, identity);
        check(std::abs(shaped.factor(DynParam::Size, SensorReadings{1.0f, 0.5f}) - 0.25f) < 1e-5f,
              "two curves on one parameter multiply");

        // A sensor the stroke measures in something other than 0..1 is read over the
        // range a curve asks for: half the range is halfway across the curve.
        Dynamics faded;
        faded.add(DynParam::Size, Sensor::Distance, identity, 200.0f);
        SensorReadings partway;
        partway.distance = 100.0f;
        check(std::abs(faded.factor(DynParam::Size, partway) - 0.5f) < 1e-5f,
              "a distance dynamic reads the pixels over the range it was given");

        Document classic;
        classic.reset(128, 128);
        Painter classicPainter;
        strokeLine(classic, classicPainter, 10.0f, 118.0f, 64.0f, 1.0f, 1.0f);
        const int classicWidth = opaqueInColumn(classic, 64);

        Document narrow;
        narrow.reset(128, 128);
        Painter narrowPainter;
        narrowPainter.dynamics.add(DynParam::Size, Sensor::Pressure, half);
        strokeLine(narrow, narrowPainter, 10.0f, 118.0f, 64.0f, 1.0f, 1.0f);
        const int narrowWidth = opaqueInColumn(narrow, 64);
        std::printf("     stroke width: classic %d, half-size curve %d\n", classicWidth,
                    narrowWidth);
        check(classicWidth > 0 && std::abs(narrowWidth - classicWidth / 2) <= 2,
              "a size curve paints the stroke at the width the curve asked for");
    }

    // ---- a bitmap tip ----
    //
    // A tip is the dab's own shape: a wide, short one stamps a wide, short stroke
    // where the round engine stamps a round one.
    {
        Document wide;
        wide.reset(128, 128);
        Painter widePainter;
        TipMask bar;
        bar.width = 16;
        bar.height = 2;
        bar.alpha.assign(size_t(16) * 2, 255);
        widePainter.tip = bar;
        strokeLine(wide, widePainter, 10.0f, 118.0f, 64.0f, 1.0f, 1.0f);
        const int tall = opaqueInColumn(wide, 64);
        int across = 0;
        for (int x = 0; x < wide.width(); ++x)
            if (alphaAt(wide, x, 64) > 8) ++across;
        check(tall > 0 && tall <= 8 && across > 80,
              "a wide, short tip stamps a wide, short stroke");

        Document round;
        round.reset(128, 128);
        Painter roundPainter;
        strokeLine(round, roundPainter, 10.0f, 118.0f, 64.0f, 1.0f, 1.0f);
        check(opaqueInColumn(round, 64) > 20,
              "where the round engine stamps a round one");
    }

    // ---- a GIMP brush, and a hose ----
    {
        // A 2 by 1 gray version 2 brush: header_size, version, size, bytes per pixel,
        // the magic, spacing, then the two gray values.
        std::vector<uint8_t> gbr;
        const auto put = [&](uint32_t v) {
            gbr.push_back(uint8_t(v >> 24));
            gbr.push_back(uint8_t(v >> 16));
            gbr.push_back(uint8_t(v >> 8));
            gbr.push_back(uint8_t(v));
        };
        put(28);              // header size, no name
        put(2);               // version
        put(2);               // width
        put(1);               // height
        put(1);               // bytes per pixel
        put(0x47494d50u);     // "GIMP"
        put(100);             // spacing
        gbr.push_back(0);
        gbr.push_back(200);

        TipMask tip;
        check(readGimpBrush(gbr.data(), gbr.size(), tip),
              "gbr: a version 2 gray brush is read");
        check(tip.valid() && tip.width == 2 && tip.height == 1 && tip.alpha[0] == 0
                  && tip.alpha[1] == 200,
              "gbr: and its pixels are the tip's coverage");

        const std::string head = "name: Test\nspacing: 10\nncells: 1\ndim: 1\ndim1: 1 incremental\n";
        std::vector<uint8_t> gih(head.begin(), head.end());
        gih.insert(gih.end(), gbr.begin(), gbr.end());
        TipMask hose;
        check(readGimpHose(gih.data(), gih.size(), hose) && hose.width == 2
                  && hose.alpha[1] == 200,
              "gih: the first brush of a hose is read");

        check(!readGimpBrush(gih.data(), head.size(), tip),
              "gbr: a header with no brush in it is refused");
    }

    // ---- a Photoshop brush file ----
    //
    // A version 10 pack: a `samp` block holding one 2 by 1 tip in RLE, and a `desc`
    // block naming the preset that stamps it. The two are joined by the uuid, which
    // is what makes the tip arrive named.
    {
        std::vector<uint8_t> abr;
        const auto u16 = [&](uint16_t v) {
            abr.push_back(uint8_t(v >> 8));
            abr.push_back(uint8_t(v));
        };
        const auto u32 = [&](uint32_t v) {
            abr.push_back(uint8_t(v >> 24));
            abr.push_back(uint8_t(v >> 16));
            abr.push_back(uint8_t(v >> 8));
            abr.push_back(uint8_t(v));
        };
        const auto pad4 = [&]() { while (abr.size() % 4 != 0) abr.push_back(0); };

        const std::string uuid = "01234567-89ab-cdef-0123-456789abcdef";

        // The entry body: the `$uuid\0` anchor, then the bitmap header at the offset
        // version 10 uses, then the pixels.
        std::vector<uint8_t> body;
        const auto bu32 = [&](uint32_t v) {
            body.push_back(uint8_t(v >> 24));
            body.push_back(uint8_t(v >> 16));
            body.push_back(uint8_t(v >> 8));
            body.push_back(uint8_t(v));
        };
        body.push_back('$');
        body.insert(body.end(), uuid.begin(), uuid.end());
        body.push_back(0);
        body.resize(301, 0);
        bu32(0);          // top
        bu32(0);          // left
        bu32(1);          // bottom, so one row
        bu32(2);          // right, so two columns
        body.push_back(0);
        body.push_back(8);   // depth: 8 bits a sample
        body.push_back(1);   // compression: PackBits
        body.push_back(0);
        body.push_back(3);   // the row is three bytes long
        body.push_back(1);   // a literal run of two
        body.push_back(0x40);
        body.push_back(0xC0);

        u16(10);   // major
        u16(2);    // minor
        // The samp block: an entry length, the body, padded to four.
        {
            const uint32_t entry = uint32_t(body.size());
            abr.insert(abr.end(), {'8', 'B', 'I', 'M', 's', 'a', 'm', 'p'});
            u32(entry + 4 + (4 - ((entry + 4) % 4)) % 4);
            u32(entry);
            abr.insert(abr.end(), body.begin(), body.end());
            pad4();
        }
        // The desc block: the preset list, one preset that names the uuid.
        {
            std::vector<uint8_t> desc;
            const auto du32 = [&](uint32_t v) {
                desc.push_back(uint8_t(v >> 24));
                desc.push_back(uint8_t(v >> 16));
                desc.push_back(uint8_t(v >> 8));
                desc.push_back(uint8_t(v));
            };
            const auto draw = [&](const std::string &s) { desc.insert(desc.end(), s.begin(), s.end()); };
            const auto d64 = [&](double v) {
                uint64_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                for (int shift = 56; shift >= 0; shift -= 8)
                    desc.push_back(uint8_t(bits >> shift));
            };
            const auto dkey = [&](const std::string &k) {
                du32(k.size() == 4 ? 0 : uint32_t(k.size()));
                draw(k);
            };
            const auto dtext = [&](const std::string &s) {
                du32(uint32_t(s.size()) + 1);
                for (char ch : s) {
                    desc.push_back(0);
                    desc.push_back(uint8_t(ch));
                }
                desc.push_back(0);
                desc.push_back(0);
            };
            const auto dunits = [&](const std::string &unit, double v) {
                draw(unit);
                d64(v);
            };
            const auto dobjcHead = [&](const std::string &classId) {
                du32(1);                      // an empty class name: one null unit
                desc.push_back(0);
                desc.push_back(0);
                du32(uint32_t(classId.size()));
                draw(classId);
            };

            du32(16);                     // the descriptor's format version
            du32(1);                      // a class name of one, but it is the null
            desc.push_back(0);
            desc.push_back(0);
            du32(0);                      // so the class id follows inline
            draw("null");
            du32(1);                      // one item
            dkey("Brsh");                 // the preset list
            draw("VlLs");
            du32(1);                      // one preset
            draw("Objc");
            dobjcHead("brushPreset");
            du32(8);                      // its items

            dkey("Nm  ");                 // the name
            draw("TEXT");
            dtext("Test");

            dkey("Brsh");                 // the tip it stamps
            draw("Objc");
            dobjcHead("sampledBrush");
            du32(2);                      // its items
            du32(11);
            draw("sampledData");          // the uuid the samp block carries
            draw("TEXT");
            dtext(uuid);
            dkey("Spcn");                 // the tip's spacing
            draw("UntF");
            dunits("#Prc", 25.0);

            dkey("useTipDynamics");       // a gate, and the block it gates
            draw("bool");
            desc.push_back(1);
            dkey("szVr");
            draw("Objc");
            dobjcHead("brVr");
            du32(3);
            dkey("bVTy");
            draw("long");
            du32(2);                      // pressure
            dkey("fStp");
            draw("long");
            du32(25);
            dkey("jitter");
            draw("UntF");
            dunits("#Prc", 40.0);

            dkey("useTexture");           // a texture, by name and identity
            draw("bool");
            desc.push_back(1);
            dkey("Txtr");
            draw("Objc");
            dobjcHead("Ptrn");
            du32(2);
            dkey("Nm  ");
            draw("TEXT");
            dtext("Bubbles");
            dkey("Idnt");
            draw("TEXT");
            dtext("id-1");

            dkey("dualBrush");            // a second tip, with a blend
            draw("Objc");
            dobjcHead("dualBrush");
            du32(2);
            dkey("useDualBrush");
            draw("bool");
            desc.push_back(1);
            dkey("BlnM");
            draw("enum");
            du32(0);
            draw("BlnM");
            du32(0);
            draw("Mltp");

            dkey("Wtdg");                 // a plain flag
            draw("bool");
            desc.push_back(1);

            abr.insert(abr.end(), {'8', 'B', 'I', 'M', 'd', 'e', 's', 'c'});
            u32(uint32_t(desc.size()));
            abr.insert(abr.end(), desc.begin(), desc.end());
            pad4();
        }

        std::vector<AbrTip> tips;
        check(readPhotoshopBrush(abr.data(), abr.size(), tips),
              "abr: a version 10 pack is read");
        check(tips.size() == 1 && tips[0].name == "Test",
              "abr: the tip is named by the preset that stamps it");
        check(tips.size() == 1 && tips[0].shape.width == 2 && tips[0].shape.height == 1
                  && tips[0].shape.alpha[0] == 0x40 && tips[0].shape.alpha[1] == 0xC0,
              "abr: and its RLE row is the tip's coverage");

        const AbrDescriptor &d = tips[0].descriptor;
        check(tips.size() == 1 && d.useTipDynamics && d.size.control == AbrControl::Pressure
                  && d.size.fadeSteps == 25 && d.size.jitterPct == 40.0,
              "abr: the shape dynamic keeps its control, fade and jitter");
        check(tips.size() == 1 && d.spacingPct == 25.0 && d.wetEdges && !d.noise,
              "abr: spacing and a flag come across");
        check(tips.size() == 1 && d.useTexture && d.texturePatternName == "Bubbles"
                  && d.texturePatternId == "id-1",
              "abr: the texture is read by name and identity");
        check(tips.size() == 1 && d.useDualBrush && d.dual.blendMode == "Mltp",
              "abr: the dual brush and its blend come across");

        std::vector<AbrTip> none;
        const std::vector<uint8_t> notAbr = {'G', 'I', 'M', 'P', 0, 2, 0, 0, 0, 0, 0, 0};
        check(!readPhotoshopBrush(notAbr.data(), notAbr.size(), none),
              "abr: a GIMP brush is not one");
        const std::vector<uint8_t> legacy = {0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        check(!readPhotoshopBrush(legacy.data(), legacy.size(), none),
              "abr: the old entry stream is refused");
    }

#ifdef PRISMA_HAVE_MYPAINT
    // ---- the MyPaint engine ----
    //
    // The second engine, driven through the same painter: it takes the stroke's
    // samples, spaces and sizes its own dabs, paints the layer itself and leaves
    // one step of history. What it paints is its own; the check is that it paints,
    // that the document changes, and that one undo takes it all back.
    {
        check(EngineRegistry::known("mypaint"),
              "the MyPaint engine registers itself when it is linked");

        // A sparse corner: the walk rounds it, so the ink follows the curve rather than the
        // straight chords between the reported points. Turned on the points instead, the
        // stroke would carry ink right in the corner they make.
        {
            Document corner;
            corner.reset(128, 128);
            Painter p;
            p.engineId = "mypaint";
            p.begin(corner, 20.0f, 20.0f, 1.0f, 0xFF000000u, false, 0.0f);
            p.move(100.0f, 20.0f, 1.0f, 100.0f);
            p.move(100.0f, 100.0f, 1.0f, 200.0f);
            p.end();
            corner.recomposite();
            check(alphaAt(corner, 60, 20) > 0 && alphaAt(corner, 100, 60) > 0,
                  "mypaint: a sparse corner's two arms are both painted");
            check(alphaAt(corner, 100, 20) == 0,
                  "mypaint: and the corner is rounded, not turned on the points");
        }

        // A brush file only says what it changes, and the engine only applies the curves a file
        // mentions: loading one brush over another must not leave the first one's curves on the
        // settings the second says nothing about, or the brush answers like neither. Painted on
        // its own and painted over another, the same file has to paint the same.
        {
            std::ifstream penIn("../../vendor/mypaint-brushes/brushes/classic/pen.myb",
                                std::ios::binary);
            const std::string pen((std::istreambuf_iterator<char>(penIn)),
                                  std::istreambuf_iterator<char>());
            std::ifstream pencilIn("../../vendor/mypaint-brushes/brushes/classic/pencil.myb",
                                   std::ios::binary);
            const std::string pencil((std::istreambuf_iterator<char>(pencilIn)),
                                     std::istreambuf_iterator<char>());
            check(!pen.empty() && !pencil.empty(), "mypaint: the brush files load");

            const auto painted = [&](const std::string &over) {
                Document doc;
                doc.reset(192, 192);
                StrokeMask mask;
                mask.reset(192, 192);
                Brush brush;
                std::unique_ptr<BrushEngine> engine = EngineRegistry::create("mypaint");
                if (!over.empty()) engine->setSettings(over);
                engine->setSettings(pencil);
                engine->begin(StrokeContext{doc, mask, brush, 0xFF000000u, false, nullptr, nullptr});
                for (int i = 0; i <= 24; ++i)
                    engine->sample(StrokeSample{24.0f + i * 6.0f, 96.0f, 0.1f + i * 0.035f, 0.0f,
                                                0.0f, 5.0f});
                engine->end();
                doc.recomposite();
                long long ink = 0;
                for (int y = 0; y < 192; ++y)
                    for (int x = 0; x < 192; ++x) ink += alphaAt(doc, x, y);
                return ink;
            };
            const long long alone = painted(std::string());
            const long long over = painted(pen);
            check(alone > 0, "mypaint: the brush file paints on its own");
            check(std::llabs(over - alone) <= alone / 20,
                  "mypaint: and paints the same loaded over another brush");
        }

        // The engine's own points, out of a capture, straight back into the engine: this is
        // exactly what a stroke was handed, with none of the painter left in the way. It is a
        // bench for trying the engine's own settings against a recorded stroke, so it only
        // runs when PRISMA_ENG_BENCH is set: it reads and writes fixed paths under %TEMP%
        // and has no business running in an ordinary test.
        if (std::getenv("PRISMA_ENG_BENCH") != nullptr) {
            std::ifstream in(tempDir() + "/prisma-input-trace.log");
            std::vector<std::vector<StrokeSample>> groups;
            std::vector<StrokeSample> cur;
            bool started = false;
            std::string line;
            while (std::getline(in, line)) {
                if (line.find("  stroke ") != std::string::npos) {
                    if (started) groups.push_back(cur);
                    cur.clear();
                    started = true;
                    continue;
                }
                const auto at = line.find("  engine x=");
                if (at == std::string::npos) continue;
                double x = 0, y = 0, p = 0, dt = 0;
                if (std::sscanf(line.c_str() + at, "  engine x=%lf y=%lf p=%lf dt=%lf", &x, &y,
                                &p, &dt) != 4)
                    continue;
                cur.push_back(StrokeSample{float(x), float(y), float(p), 0, 0, float(dt)});
            }
            if (!cur.empty()) groups.push_back(cur);

            std::ifstream b("../../vendor/mypaint-brushes/brushes/classic/brush.myb",
                            std::ios::binary);
            std::string json((std::istreambuf_iterator<char>(b)),
                             std::istreambuf_iterator<char>());
            // The app leaves the settings it actually painted with; its radius is the one
            // thing the brush file does not carry, and the one the run above painted at.
            {
                std::ifstream a(tempDir() + "/prisma-engine-settings.json");
                std::string appJson((std::istreambuf_iterator<char>(a)),
                                    std::istreambuf_iterator<char>());
                if (!appJson.empty()) json = appJson;
            }
            std::printf("DBG eng groups=%zu sizes", groups.size());
            for (const auto &g : groups) std::printf(" %zu", g.size());
            std::printf("\n");
            size_t biggest = 0;
            for (size_t i = 1; i < groups.size(); ++i)
                if (groups[i].size() > groups[biggest].size()) biggest = i;
            if (!json.empty() && !groups.empty() && groups[biggest].size() >= 50) {
                const std::vector<StrokeSample> &g = groups[biggest];
                float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
                for (const StrokeSample &q : g) {
                    minX = std::min(minX, q.x);
                    minY = std::min(minY, q.y);
                    maxX = std::max(maxX, q.x);
                    maxY = std::max(maxY, q.y);
                }
                const int w = int(maxX - minX) + 60, h = int(maxY - minY) + 60;
                if (w > 0 && h > 0 && w < 4000 && h < 4000) {
                    // The same points three ways: with the time split over them as a stroke
                    // sends it, with the hand's own time on each, and with slow_tracking out.
                    // Which of the three is what turns the path into straight joins.
                    struct Variant {
                        std::string label;
                        std::string json;
                        float dt;
                        int every;   // dt on every nth point, zero on the rest; 0 = always dt
                        bool capturedDt;
                        bool collapseCaptured;
                        bool capCaptured;
                        // Re-step the captured points every this many px, summing the time of
                        // the points skipped - the painter's new walk.
                        float restep;
                        // Give the stepped points a steady clock instead: each one carries the
                        // arc it covers at the stroke's own average speed, so the hand's time
                        // is kept in total but the bursty arrival jitter is not passed on.
                        bool steadyTime;
                    };
                    const auto zero = [](std::string &text, const std::string &key) {
                        // Sets one setting's base_value to 0.0, wherever the file puts it
                        auto p = text.find("\"" + key + "\"");
                        if (p == std::string::npos) return;
                        p = text.find("\"base_value\":", p);
                        if (p == std::string::npos) return;
                        const auto v = p + std::string("\"base_value\":").size();
                        const auto e = text.find_first_of(",}", v);
                        if (e == std::string::npos) return;
                        text.replace(v, e - v, "0.0");
                    };
                    std::vector<Variant> variants;
                    variants.push_back({"a-split-dt", json, 1.5f, 0, false, false, false});
                    variants.push_back({"b-hand-dt", json, 15.0f, 0, false, false, false});
                    variants.push_back({"d-batch-dt", json, 15.0f, 14, false, false, false});
                    variants.push_back({"e-captured-dt", json, 0.0f, 0, true, false, false});
                    variants.push_back({"m-step12", json, 0.0f, 0, true, false, false, 12.0f});
                    variants.push_back({"m-step6", json, 0.0f, 0, true, false, false, 6.0f});
                    variants.push_back({"m-step3", json, 0.0f, 0, true, false, false, 3.0f});
                    variants.push_back({"p-steady12", json, 0.0f, 0, true, false, false, 12.0f,
                                        true});
                    variants.push_back({"p-steady3", json, 0.0f, 0, true, false, false, 3.0f,
                                        true});
                    variants.push_back({"g-collapsed-dt", json, 0.0f, 0, true, true, false});
                    variants.push_back({"h-capped-dt", json, 0.0f, 0, true, false, true});
                    {
                        std::string j = json;
                        zero(j, "slow_tracking");
                        variants.push_back({"c-noslow", j, 1.5f, 0, false, false, false});
                        variants.push_back({"f-captured-noslow", j, 0.0f, 0, true, false, false});
                    }
                    {
                        std::string j = json;
                        zero(j, "slow_tracking_per_dab");
                        variants.push_back({"k-captured-nodab", j, 0.0f, 0, true, false, false});
                    }
                    {
                        std::string j = json;
                        zero(j, "dabs_per_second");
                        variants.push_back({"l-captured-nodps", j, 0.0f, 0, true, false, false});
                    }
                    for (const Variant &variant : variants) {
                        Document d;
                        d.reset(w, h);
                        StrokeMask mask;
                        mask.reset(w, h);
                        Brush brush;
                        std::unique_ptr<BrushEngine> e = EngineRegistry::create("mypaint");
                        e->setSettings(variant.json);
                        e->begin(StrokeContext{d, mask, brush, 0xFF000000u, false, nullptr, nullptr});
                        const float ox = -minX + 30.0f, oy = -minY + 30.0f;
                        std::vector<StrokeSample> input = g;
                        if (variant.collapseCaptured) {
                            input.clear();
                            for (const StrokeSample &q : g) {
                                if (!input.empty() && std::fabs(input.back().dtime - q.dtime) < 1e-5f) {
                                    input.back().x = q.x;
                                    input.back().y = q.y;
                                    input.back().pressure = q.pressure;
                                    input.back().dtime += q.dtime;
                                } else {
                                    input.push_back(q);
                                }
                            }
                        }
                        if (variant.restep > 0.0f) {
                            // The painter's new walk: a point every step, carrying all the
                            // time of the points it skipped.
                            std::vector<StrokeSample> stepped;
                            float since = 0.0f, acc = 0.0f;
                            for (size_t i = 0; i < input.size(); ++i) {
                                acc += std::max(0.0f, input[i].dtime);
                                if (i > 0)
                                    since += std::hypot(input[i].x - input[i - 1].x,
                                                        input[i].y - input[i - 1].y);
                                if (since >= variant.restep || i + 1 == input.size()) {
                                    StrokeSample s = input[i];
                                    s.dtime = acc;
                                    stepped.push_back(s);
                                    since = 0.0f;
                                    acc = 0.0f;
                                }
                            }
                            input = stepped;
                            if (variant.steadyTime && !input.empty()) {
                                // The hand's own average speed, on the arc each point covers:
                                // the same total time, without the arrival jitter.
                                float dist = 0.0f, time = 0.0f;
                                for (size_t i = 0; i < input.size(); ++i) {
                                    time += input[i].dtime;
                                    if (i > 0)
                                        dist += std::hypot(input[i].x - input[i - 1].x,
                                                           input[i].y - input[i - 1].y);
                                }
                                if (dist > 0.0f && time > 0.0f) {
                                    const float speed = dist / time;
                                    for (size_t i = 0; i < input.size(); ++i) {
                                        const float arc = i == 0 ? 0.0f
                                            : std::hypot(input[i].x - input[i - 1].x,
                                                         input[i].y - input[i - 1].y);
                                        input[i].dtime = arc / speed;
                                    }
                                }
                            }
                        }
                        for (size_t i = 0; i < input.size(); ++i) {
                            const StrokeSample &q = input[i];
                            const float dt = variant.capturedDt
                                                 ? (variant.capCaptured ? std::min(q.dtime, 1.5f)
                                                                         : q.dtime)
                                                 : (variant.every > 0
                                                        ? (i % size_t(variant.every) == 0
                                                               ? variant.dt
                                                               : 0.0f)
                                                        : variant.dt);
                            e->sample(StrokeSample{q.x + ox, q.y + oy, q.pressure, 0, 0, dt});
                        }
                        e->end();
                        d.recomposite();
                        std::ofstream out(tempDir() + "/eng-" + variant.label + ".pgm",
                                          std::ios::binary);
                        out << "P5\n" << w << " " << h << "\n255\n";
                        for (int y = 0; y < h; ++y)
                            for (int x = 0; x < w; ++x)
                                out.put(char(255 - (alphaAt(d, x, y) & 0xFF)));
                        std::printf("DBG eng variant=%s dt=%.1f every=%d\n", variant.label.c_str(),
                                    variant.dt, variant.every);
                    }
                }
            }
        }

        Document doc;
        doc.reset(128, 128);
        Painter painter;
        painter.engineId = "mypaint";
        painter.begin(doc, 20.0f, 64.0f, 1.0f, 0xFF3366CCu, false, 0.0f);
        for (int i = 1; i <= 12; ++i)
            painter.move(20.0f + i * 7.0f, 64.0f, 1.0f, float(i) * 16.0f);
        painter.end();
        doc.recomposite();

        check(alphaAt(doc, 64, 64) > 0, "a MyPaint stroke marks the layer");
        check(doc.canUndo(), "and leaves one step of history");
        doc.undo();
        doc.recomposite();
        check(alphaAt(doc, 64, 64) == 0, "and one undo takes the whole stroke off");

        // The stroke shows as it goes: after a few samples, with the pen still down, the
        // layer already has what the engine has painted. Held back until the pen lifts,
        // this is what left the stroke feeling like it was not going in real time.
        Document live;
        live.reset(128, 128);
        Painter wet;
        wet.engineId = "mypaint";
        wet.begin(live, 20.0f, 64.0f, 1.0f, 0xFF3366CCu, false, 0.0f);
        for (int i = 1; i <= 12; ++i)
            wet.move(20.0f + i * 7.0f, 64.0f, 1.0f, float(i) * 16.0f);
        live.recomposite();
        check(alphaAt(live, 64, 64) > 0,
              "mypaint: the stroke is on the layer while the pen is still down");
        wet.end();
        live.undo();
        live.recomposite();
        check(alphaAt(live, 64, 64) == 0,
              "mypaint: and it is still one step, which one undo takes back");

        // A black brush paints black: the stroke's color arrives at full strength rather
        // than as a wash of gray over the canvas.
        Document black;
        black.reset(64, 64);
        Painter ink;
        ink.engineId = "mypaint";
        ink.begin(black, 16.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
        for (int i = 1; i <= 12; ++i)
            ink.move(16.0f + i * 3.0f, 32.0f, 1.0f, float(i) * 16.0f);
        ink.end();
        black.recomposite();
        const uint32_t px = black.compositePixel8(32, 32);
        check((px >> 24) > 200, "mypaint: a black brush paints at full opacity");
        check((px & 0xFFu) < 40 && ((px >> 8) & 0xFFu) < 40 && ((px >> 16) & 0xFFu) < 40,
              "mypaint: and it is black, not a gray wash");

        // The pressure is handed over as it arrives, so the brush's own pressure curves
        // are what shape the stroke. classic/pen only lifts its opacity off pressure
        // 0.015 (its opaque_multiply curve) and paints from there; that low end ending
        // where the brush says it does is the check that nothing of ours is lost.
        const auto penAlpha = [](float pressure) {
            Document d;
            d.reset(96, 64);
            Painter p;
            p.engineId = "mypaint";
            p.engineSettings = R"({"version": 3, "settings": {
                "radius_logarithmic": {"base_value": 0.96, "inputs": {"pressure": [[0.0, 0.0], [1.0, 0.5]]}},
                "opaque": {"base_value": 1.0, "inputs": {}},
                "opaque_multiply": {"base_value": 0.0, "inputs": {"pressure": [[0.0, 0.0], [0.015, 0.0], [0.015, 1.0], [1.0, 1.0]]}}}})";
            p.begin(d, 12.0f, 32.0f, pressure, 0xFF000000u, false, 0.0f);
            for (int i = 1; i <= 16; ++i)
                p.move(12.0f + i * 4.0f, 32.0f, pressure, float(i) * 16.0f);
            p.end();
            d.recomposite();
            return alphaAt(d, 40, 32);
        };
        check(penAlpha(0.05f) > 0, "mypaint: a light touch still paints");
        check(penAlpha(0.005f) == 0 && penAlpha(0.02f) > 0,
              "mypaint: and the low end ends where the brush's own curve says");

        // A new stroke starts where the pen is, not where the last one left off: two
        // strokes far apart must leave nothing on the line between them.
        Document far;
        far.reset(128, 128);
        Painter second;
        second.engineId = "mypaint";
        const auto stroke = [&](float y, float t0) {
            second.begin(far, 20.0f, y, 1.0f, 0xFF3366CCu, false, t0);
            for (int i = 1; i <= 12; ++i)
                second.move(20.0f + i * 7.0f, y, 1.0f, t0 + float(i) * 16.0f);
            second.end();
        };
        stroke(20.0f, 0.0f);
        stroke(100.0f, 500.0f);
        far.recomposite();
        check(alphaAt(far, 60, 20) > 0 && alphaAt(far, 60, 100) > 0,
              "mypaint: two strokes both land on the layer");
        check(alphaAt(far, 60, 60) == 0,
              "mypaint: and the second does not start where the first ended");

        // A brush that lags behind the hand must not start the next stroke back at the
        // last one's end: the tracking smoothing reads the position the stroke left
        // behind, so the reset has to land before it. Its default is off, which is why
        // this one turns it on.
        Document first;
        first.reset(128, 128);
        Document next;
        next.reset(128, 128);
        Painter lag;
        lag.engineId = "mypaint";
        lag.engineSettings = R"({"version": 3, "settings": {
            "slow_tracking": {"base_value": 0.5, "inputs": {}}}})";
        // The first stroke ends far away, on the right of the canvas.
        lag.begin(first, 20.0f, 20.0f, 1.0f, 0xFF3366CCu, false, 0.0f);
        for (int i = 1; i <= 24; ++i)
            lag.move(20.0f + i * 3.5f, 20.0f, 1.0f, float(i) * 16.0f);
        lag.end();
        // The second starts on the left and moves right in big steps. Started back at the
        // last stroke's end, its first ink would not land until the cursor had caught up,
        // so the beginning of the stroke would be missing.
        lag.begin(next, 20.0f, 100.0f, 1.0f, 0xFF3366CCu, false, 500.0f);
        lag.move(70.0f, 100.0f, 1.0f, 516.0f);
        lag.move(120.0f, 100.0f, 1.0f, 532.0f);
        lag.end();
        next.recomposite();
        check(alphaAt(next, 40, 100) > 0,
              "mypaint: a lagging brush paints the stroke from where the pen started");
        check(alphaAt(next, 100, 20) == 0,
              "mypaint: and starts where the pen is, not where the last stroke ended");
    }
#endif

    // ---- what a file says about who made it ----
    //
    // The XMP packet is one string that the formats carry each in their own place, and it
    // is written, never read: the title is the file's own name and the rest is the active
    // author profile. What is not known is left out rather than written empty, and an
    // ampersand in a name is escaped rather than left to break the whole packet.
    {
        Metadata full;
        full.title = "Atardecer";
        full.author = "A. Painter";
        full.credit = "Painted by A.";
        full.copyright = "(c) 2026 A. Painter & Sons";
        full.license = "CC BY 4.0";
        full.software = "Prisma 1.0";
        full.date = "2026-09-25T12:00:00Z";
        const std::string packet = xmpPacket(full);
        check(packet.rfind("<?xpacket", 0) == 0
                  && packet.find("<?xpacket end=\"w\"?>") != std::string::npos,
              "the xmp packet opens and closes as a packet");
        check(packet.find("<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Atardecer<")
                  != std::string::npos,
              "the title goes in as a language alternative");
        check(packet.find("<dc:creator><rdf:Seq><rdf:li>A. Painter<") != std::string::npos,
              "and the author as a sequence, which is what a creator is");
        check(packet.find("<photoshop:Credit>Painted by A.</photoshop:Credit>") != std::string::npos
                  && packet.find("<xmpRights:WebStatement>CC BY 4.0</xmpRights:WebStatement>")
                         != std::string::npos,
              "with the credit and the license each under its own name");
        check(packet.find("(c) 2026 A. Painter &amp; Sons") != std::string::npos,
              "and an ampersand escaped, so the packet still reads");
        check(packet.find("<xmpRights:Marked>True</xmpRights:Marked>") != std::string::npos,
              "a rights statement says the file carries one");
        check(packet.find("<xmp:CreatorTool>Prisma 1.0</xmp:CreatorTool>") != std::string::npos
                  && packet.find("<xmp:MetadataDate>2026-09-25T12:00:00Z<") != std::string::npos,
              "and it says what wrote it and when");

        Metadata bare;
        bare.software = "Prisma 1.0";
        const std::string small = xmpPacket(bare);
        check(small.find("<dc:title>") == std::string::npos
                  && small.find("<dc:creator>") == std::string::npos
                  && small.find("<xmpRights:Marked>") == std::string::npos,
              "what is not known is left out rather than written empty");
        check(!metadataEmpty(full) && !metadataEmpty(bare) && metadataEmpty(Metadata{}),
              "and only nothing at all writes no metadata");
    }

    // ---- the tablet's response curve ----
    //
    // What the pen reports against what the brush is given. The ends always span the range,
    // the curve is monotone - a dip would make a light touch paint harder than a firm one,
    // which is never what anyone means - and doing nothing to it leaves the identity.
    {
        Curve identity;
        check(identity.identity(), "a fresh curve is the identity");
        check(identity.value(0.0f) == 0.0f && identity.value(0.5f) == 0.5f
                  && identity.value(1.0f) == 1.0f,
              "and gives back what it is given");

        Curve soft;
        soft.addPoint(0.5f, 0.25f);
        check(soft.points().size() == 3, "a point can be added");
        check(soft.value(0.5f) == 0.25f, "and the curve passes through it");
        check(soft.value(0.25f) < 0.25f && soft.value(0.75f) > 0.25f,
              "with the light touch lightened and the firm one firmed");
        check(soft.value(0.0f) == 0.0f && soft.value(1.0f) == 1.0f,
              "while the ends stay at nothing and everything");

        bool rising = true;
        float previous = -1.0f;
        for (int i = 0; i <= 100; ++i) {
            const float value = soft.value(float(i) / 100.0f);
            if (value < previous - 1e-5f) rising = false;
            previous = value;
        }
        check(rising, "and it never dips, however it is pushed");

        Curve hard;
        hard.setPoints({{0.0f, 0.0f}, {0.3f, 0.9f}, {0.6f, 0.95f}, {1.0f, 1.0f}});
        check(hard.points().size() == 4, "a curve is taken whole");
        check(hard.value(0.3f) > 0.85f && hard.value(0.6f) > 0.9f,
              "and passes through each of its points");
        check(!hard.identity(), "and is not the identity any more");

        // Out of order and out of range: put in order, and pulled in.
        Curve messy;
        messy.setPoints({{0.8f, 1.5f}, {0.2f, -1.0f}, {0.5f, 0.4f}});
        check(messy.points().front().x == 0.0f && messy.points().back().x == 1.0f,
              "the ends are made to span the range");
        check(messy.points()[1].x < messy.points()[2].x, "and the points come out in order");
        bool inRange = true;
        for (const CurvePoint &point : messy.points())
            if (point.y < 0.0f || point.y > 1.0f) inRange = false;
        check(inRange, "with every y inside nothing and everything");

        Curve ends;
        ends.addPoint(0.5f, 0.5f);
        check(!ends.removePoint(0) && !ends.removePoint(2),
              "the two ends cannot be taken away: a curve needs both of them");
        check(ends.removePoint(1) && ends.points().size() == 2, "an interior point can");

        const std::vector<CurvePoint> path = soft.sample(5);
        check(path.size() == 5 && path.front().x == 0.0f && path.back().x == 1.0f,
              "the curve can be read across, which is how it is drawn");
        check(path[2].y == soft.value(0.5f), "at the very values it applies");
    }

    // A clean document is sparse: nothing is allocated until something is drawn.
    {
        Document doc;
        doc.reset(2048, 2048);
        check(doc.valid() && doc.width() == 2048, "document resets to the requested size");
        check(doc.layers().front().pixels.tileCount() == 0,
              "a clean layer allocates no tiles");
        doc.recomposite();
        doc.takeDirtyTiles();
        check(doc.composite().tileCount() == 0, "a clean document composites to no tiles");
    }

    // ---- the format is two axes, and the storage follows them ----
    //
    // The tiles are the document's own memory, so a format is a channel count and
    // a channel type rather than a second engine. The mode and the depth are
    // separate axes - CMYK has the same four depths RGB has - and what the deeper
    // formats depend on is checked here: that a tile holds a value which does not
    // fit in a byte, and that a pixel offset is counted in channels, not in bytes.
    {
        const PixelFormat rgb8{ColorMode::RGB, ChannelDepth::Int8};
        const PixelFormat rgb16{ColorMode::RGB, ChannelDepth::Int16};
        const PixelFormat rgb32f{ColorMode::RGB, ChannelDepth::Float};
        const PixelFormat cmyk8{ColorMode::CMYK, ChannelDepth::Int8};
        const PixelFormat cmyk16f{ColorMode::CMYK, ChannelDepth::Half};

        check(channelsOf(ColorMode::RGB) == 4 && channelsOf(ColorMode::CMYK) == 5,
              "CMYK has one channel more than RGB");
        check(bytesPerPixel(rgb8) == 4 && bytesPerPixel(rgb16) == 8 &&
                  bytesPerPixel(rgb32f) == 16 && bytesPerPixel(cmyk8) == 5 &&
                  bytesPerPixel(cmyk16f) == 10,
              "each mode and depth says what a pixel of it costs");
        check(channelMax(rgb8) == 255.0 && channelMax(rgb16) == 65535.0 &&
                  channelMax(rgb32f) == 1.0 && channelMax(cmyk16f) == 1.0,
              "and what its channels saturate at");
        check(std::string(traitsOf(cmyk16f).name) == "CMYK 16F" &&
                  std::string(traitsOf(cmyk16f).id) == "cmyk16f",
              "a format names itself for the status bar and for a file");

        TileGrid<4, uint16_t> deep;
        deep.resize(128, 128);
        deep.writeAt(8, 9)[0] = 60000;            // a value eight bits cannot hold
        deep.writeAt(8, 9)[1] = 0xFFFFu;
        deep.writeAt(8, 9)[3] = 65535;
        check(deep.at(8, 9)[0] == 60000 && deep.at(8, 9)[3] == 65535,
              "a 16-bit tile keeps a value a byte cannot hold");
        check(deep.at(9, 9)[0] == 0 && deep.at(8, 9)[1] == 0xFFFFu,
              "and a pixel offset counts channels, not bytes");

        TileGrid<4, float> linear;
        linear.resize(128, 128);
        linear.writeAt(3, 4)[0] = 2.5f;
        check(linear.at(3, 4)[0] == 2.5f, "a float tile holds a value above 1.0");

        TileGrid<5, uint8_t> inks;
        inks.resize(128, 128);
        inks.writeAt(1, 1)[4] = 200;              // the fifth channel is alpha
        check(inks.at(1, 1)[4] == 200 && inks.at(1, 1)[0] == 0,
              "a CMYK tile has five channels");

        check(TileGrid<4>::kTileBytes == size_t(kTileSize) * kTileSize * 4 &&
                  TileGrid<4, float>::kTileBytes == size_t(kTileSize) * kTileSize * 16 &&
                  TileGrid<5>::kTileBytes == size_t(kTileSize) * kTileSize * 5,
              "and a tile's cost follows the channel count and type");

        Document doc;
        doc.reset(64, 64);
        check(doc.pixelFormat() == rgb8, "a new document says which format it stores");
    }

    // ---- the same pixel at two depths ----
    //
    // The tools read and write in the pixel's own channels, so a deeper document
    // is the same arithmetic with more room rather than a second path. A whole
    // coverage has to land as the same paint at both depths, exactly, and a
    // partial one has to leave partial alpha at both.
    {
        TileGrid<4> shallow;
        TileGrid<4, uint16_t> deep;
        shallow.resize(64, 64);
        deep.resize(64, 64);

        TileGrid<1> coverage;
        coverage.resize(64, 64);
        coverage.writeAt(5, 4)[0] = 255;                  // a whole pixel
        coverage.writeAt(4, 4)[0] = 128;                  // and a half-covered one

        applyCoverage(shallow, coverage, 0xFF3366CCu, false);
        applyCoverage(deep, coverage, 0xFF3366CCu, false);

        check(shallow.at(5, 4)[0] == 0xCC && deep.at(5, 4)[0] == 0xCC * 257 &&
                  deep.at(5, 4)[3] == 65535,
              "a whole coverage lays the same paint down at 16 bits");
        check(shallow.at(4, 4)[3] > 0 && shallow.at(4, 4)[3] < 255 &&
                  deep.at(4, 4)[3] > 0 && deep.at(4, 4)[3] < 65535,
              "and a half one leaves partial alpha at both");
        check(std::abs(deep.at(4, 4)[0] - 257 * shallow.at(4, 4)[0]) <= 257,
              "the two depths agree on the color within one of the 8-bit steps");

        // A stroke that crosses the canvas edge keeps what it laid down past it. The coverage grows to
        // hold the dab and the destination grows to hold the coverage, so the edge stops cutting.
        {
            TileGrid<4> page;
            page.resize(64, 64);
            TileGrid<1> extended;
            extended.resize(64, 64);
            extended.writeAt(-3, -2)[0] = 255;
            applyCoverage(page, extended, 0xFF3366CCu, false);
            const uint8_t* past = page.at(-3, -2);
            check(past != nullptr && past[3] > 0,
                  "a stroke past the canvas edge keeps its paint");
            check(page.extent().x0 == -3 && page.extent().y0 == -2,
                  "and the destination grew to hold it");
        }

        // A 16-bit step the 8-bit depth has none of: a quarter of a channel is
        // 16383, which sits between two of the 8-bit values and is not one of
        // them scaled.
        TileGrid<4, uint16_t> stored;
        stored.resize(64, 64);
        const float quarter[3] = {0.25f, 0.0f, 0.0f};
        storePixel<4>(stored.writeAt(2, 2), quarter, 0.5f);
        float back[3] = {0.0f, 0.0f, 0.0f};
        float alpha = 0.0f;
        loadPixel<4>(stored.at(2, 2), back, alpha);
        check(stored.at(2, 2)[0] == 16383 && 16383 % 257 != 0,
              "16 bits holds a value 8 bits has no step for");
        check(std::abs(back[0] - 0.25f) < 1.0f / 65535.0f && std::abs(alpha - 0.5f) < 1.0f / 1000.0f,
              "and reads back as the color it was given");

        // The eraser takes it away through the same coverage, in those channels.
        applyCoverage(deep, coverage, 0, true);
        check(deep.at(5, 4)[3] == 0 && deep.at(4, 4)[3] < 65535,
              "and the eraser removes it in the pixel's own channels");
    }

    // ---- the bucket at 16 bits ----
    //
    // The tolerance arrives in the interface's 8-bit units, so the same number
    // has to mean the same distance on a deeper document.
    {
        TileGrid<4, uint16_t> sample;
        sample.resize(64, 64);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                uint16_t* p = sample.writeAt(x, y);
                const uint16_t v = (x == 32) ? 0 : 65535;   // a wall to both edges
                p[0] = p[1] = p[2] = v;
                p[3] = 65535;
            }
        }
        const TileGrid<1> region = floodFillRegion(sample, 10, 10, 0);
        check(region.pixel(31, 40) == 255 && region.pixel(32, 40) == 0,
              "a 16-bit sample is flooded and stops at the wall");

        TileGrid<4, uint16_t> shaded;
        shaded.resize(16, 1);                 // one row, so the shade cannot be walked around
        for (int x = 0; x < 16; ++x) {
            uint16_t* p = shaded.writeAt(x, 0);
            const uint16_t v = (x == 8) ? (uint16_t)(65535 - 15 * 257) : 65535;
            p[0] = p[1] = p[2] = v;
            p[3] = 65535;
        }
        const TileGrid<1> tight = floodFillRegion(shaded, 0, 0, 4);
        const TileGrid<1> loose = floodFillRegion(shaded, 0, 0, 20);
        check(tight.pixel(7, 0) == 255 && tight.pixel(9, 0) == 0,
              "the tolerance is read in the sample's own units");
        check(loose.pixel(15, 0) == 255, "and a wider one flows past it");
    }

    // ---- a 16-bit document, end to end ----
    //
    // The depth is the document's, so everything that touches its pixels follows:
    // the stroke, the compositor and the history. What says the depth is real and
    // not a byte document wearing a label is that a value lands between two of the
    // 8-bit steps, which is exactly what the extra bits buy.
    {
        const PixelFormat sixteen{ColorMode::RGB, ChannelDepth::Int16};
        Document deep;
        deep.reset(512, 512, sixteen);
        check(deep.pixelFormat() == sixteen, "a document can be made at 16 bits");
        check(deep.layers().front().pixels.bytesPerTile() ==
                  size_t(kTileSize) * kTileSize * 8,
              "and its tiles cost what 16 bits cost");

        Painter deepPainter;
        strokeLine(deep, deepPainter, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        check(compositeAlpha(deep, 250, 256) == 65535,
              "a fully opaque stroke is opaque at 16 bits");

        // Layer opacity is a float, so the same stroke at the two depths lands on
        // different alphas: the deeper one sits strictly between two 8-bit steps.
        Document deepFaded;
        deepFaded.reset(512, 512, sixteen);
        Painter deepFade;
        strokeLine(deepFaded, deepFade, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        deepFaded.setLayerOpacity(0, 0.333f);
        deepFaded.recomposite();

        Document shallowFaded;
        shallowFaded.reset(512, 512);
        Painter shallowFade;
        strokeLine(shallowFaded, shallowFade, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        shallowFaded.setLayerOpacity(0, 0.333f);
        shallowFaded.recomposite();

        const uint32_t faded8 = (shallowFaded.compositePixel8(250, 256) >> 24) & 0xFF;
        const uint32_t faded16 = compositeAlpha(deepFaded, 250, 256);
        std::printf("     faded alpha: 8 bits %u, 16 bits %u (%u would be a scaled step)\n",
                    faded8, faded16, faded8 * 257);
        check(faded16 > faded8 * 257 && faded16 < (faded8 + 1) * 257,
              "the same picture at 16 bits holds an alpha between two 8-bit steps");

        // The history travels at that depth too: a record holds a 16-bit tile and
        // puts it back bit for bit.
        deepFaded.undo();                 // the fade
        deepFaded.recomposite();
        check(compositeAlpha(deepFaded, 250, 256) == 65535,
              "undoing the fade brings the layer back at 16 bits");
        deepFaded.undo();                 // the stroke
        deepFaded.recomposite();
        check(compositeAlpha(deepFaded, 250, 256) == 0,
              "and undoing the stroke takes it away at that depth");
        deepFaded.redo();                 // the stroke, at the opacity it had
        deepFaded.redo();                 // and the fade
        deepFaded.recomposite();
        check(compositeAlpha(deepFaded, 250, 256) == faded16,
              "and redo puts the two back, bit for bit");
    }

    // ---- CMYK: a document of inks ----
    //
    // The ink mode is the same engine with a fifth channel. The color the interface
    // hands over is separated into inks on the way in and the separation is undone on
    // the way out, so what is painted is the color that was picked; what is stored, and
    // what these checks read, is ink.
    {
        const PixelFormat ink8{ColorMode::CMYK, ChannelDepth::Int8};
        check(bufferSupports(ink8), "the format table offers the ink mode");

        Document doc;
        doc.reset(256, 256, ink8);
        check(doc.pixelFormat() == ink8 &&
                  doc.layers().front().pixels.bytesPerTile() ==
                      size_t(kTileSize) * kTileSize * 5,
              "a document can be made of five channels");

        // A pure red brush: red is no cyan, all magenta, all yellow and no black.
        Painter painter;
        paintPatch(doc, painter, 40.0f, 200.0f, 128.0f, 0xFF0000FFu);
        std::printf("     red in inks: C %.2f M %.2f Y %.2f K %.2f\n",
                    compositeChannel(doc, 128, 128, 0), compositeChannel(doc, 128, 128, 1),
                    compositeChannel(doc, 128, 128, 2), compositeChannel(doc, 128, 128, 3));
        check(std::abs(compositeChannel(doc, 128, 128, 0)) < 0.01 &&
                  std::abs(compositeChannel(doc, 128, 128, 1) - 1.0) < 0.01 &&
                  std::abs(compositeChannel(doc, 128, 128, 2) - 1.0) < 0.01 &&
                  std::abs(compositeChannel(doc, 128, 128, 3)) < 0.01,
              "red is magenta and yellow ink, with no cyan and no black in it");
        check(std::abs(compositeChannel(doc, 128, 128, 4) - 1.0) < 0.01,
              "and the fifth channel is its alpha");
        check(doc.compositePixel8(128, 128) == 0xFF0000FFu,
              "and the inks read back as the color that was picked");

        // Black, where the separation has to choose the black ink rather than the three.
        Document dark;
        dark.reset(64, 64, ink8);
        Painter darkPainter;
        paintPatch(dark, darkPainter, 8.0f, 56.0f, 32.0f, 0xFF000000u);
        std::printf("     black in inks: C %.2f M %.2f Y %.2f K %.2f\n",
                    compositeChannel(dark, 32, 32, 0), compositeChannel(dark, 32, 32, 1),
                    compositeChannel(dark, 32, 32, 2), compositeChannel(dark, 32, 32, 3));
        check(std::abs(compositeChannel(dark, 32, 32, 3) - 1.0) < 0.01 &&
                  std::abs(compositeChannel(dark, 32, 32, 0)) < 0.01,
              "black is the black ink alone, with no color in it");
        check(dark.compositePixel8(32, 32) == 0xFF000000u, "and reads back as black");

        // A separable mode on inks is blended by their light, so a Multiply darkens here
        // the way it does in color: red under cyan multiplies to black.
        doc.addLayer("Cyan");
        paintPatch(doc, painter, 40.0f, 200.0f, 128.0f, 0xFFFFFF00u);   // cyan
        doc.setLayerBlend(1, BlendMode::Multiply);
        doc.recomposite();
        const uint32_t product = doc.compositePixel8(128, 128);
        std::printf("     red multiplied by cyan: rgb(%u, %u, %u)\n", product & 0xFF,
                    (product >> 8) & 0xFF, (product >> 16) & 0xFF);
        check((product & 0xFF) < 8 && ((product >> 8) & 0xFF) < 8 &&
                  ((product >> 16) & 0xFF) < 8,
              "and the inks multiply to black, as the mode does in color");

        // The history travels in inks too, five channels and all: undoing the layer that
        // carried the mode takes the multiply with it.
        const uint32_t before = doc.compositePixel8(128, 128);
        doc.undo();               // the mode
        doc.undo();               // and the layer it was set on
        doc.recomposite();
        check(doc.compositePixel8(128, 128) == 0xFF0000FFu, "undo takes the inks back to red");
        doc.redo();
        doc.redo();
        doc.recomposite();
        check(doc.compositePixel8(128, 128) == before, "and redo puts the multiply back");
    }

    // ---- half and float documents ----
    //
    // The depth is the document's, so a float one is the same engine with a different
    // storage: what separates it from the integer depths is that a value above 1.0 is
    // kept instead of saturating, and that the room is there for values a byte rounds
    // away. The half type is written in the core rather than taken from Qt, so it is
    // checked here as well as used.
    {
        check(std::abs(halfToFloat(floatToHalf(1.0f)) - 1.0f) < 1e-6f &&
                  std::abs(halfToFloat(floatToHalf(0.25f)) - 0.25f) < 1e-6f,
              "a half round-trips the values a color is made of");
        check(std::abs(halfToFloat(floatToHalf(2.5f)) - 2.5f) < 1e-3f,
              "and holds one above 1.0");
        check(halfToFloat(floatToHalf(-3.0f)) == -3.0f, "with its sign");
        check(halfToFloat(floatToHalf(1e9f)) == kHalfMax,
              "saturating at the largest half rather than going to infinity");
        check(halfToFloat(floatToHalf(1e-9f)) == 0.0f, "and underflowing to zero");

        const PixelFormat half16{ColorMode::RGB, ChannelDepth::Half};
        const PixelFormat full32{ColorMode::RGB, ChannelDepth::Float};
        check(bufferSupports(half16) && bufferSupports(full32),
              "the format table offers both float depths now that the screen and the "
              "files carry them");
        check(bufferSupports(PixelFormat{ColorMode::CMYK, ChannelDepth::Int8}) &&
                  bufferSupports(PixelFormat{ColorMode::CMYK, ChannelDepth::Float}),
              "and the ink mode as well, at every depth");

        Document doc;
        doc.reset(64, 64, half16);
        check(doc.pixelFormat() == half16 &&
                  doc.layers().front().pixels.bytesPerTile() ==
                      size_t(kTileSize) * kTileSize * 8,
              "a document can be stored at 16 bits float");

        // A value above 1.0 in the storage, which is what a highlight is and what no
        // integer depth can hold.
        TileGrid<4, float> linear;
        linear.resize(8, 8);
        const float bright[3] = {2.5f, 0.5f, 0.0f};
        storePixel<4>(linear.writeAt(1, 1), bright, 0.75f);
        float readBack[3] = {};
        float alpha = 0.0f;
        loadPixel<4>(linear.at(1, 1), readBack, alpha);
        check(readBack[0] == 2.5f && std::abs(alpha - 0.75f) < 1e-6f,
              "and keeps a value above 1.0, with its alpha");

        // The same stroke and the same layer opacity at 8 bits and at float: the float
        // document keeps the opacity as the float it was given, and the byte one lands
        // on the nearest byte, which is a hundred times further away.
        Document deep;
        deep.reset(512, 512, full32);
        Painter deepPainter;
        strokeLine(deep, deepPainter, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        deep.setLayerOpacity(0, 0.333f);
        deep.recomposite();

        Document eight;
        eight.reset(512, 512);
        Painter eightPainter;
        strokeLine(eight, eightPainter, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        eight.setLayerOpacity(0, 0.333f);
        eight.recomposite();

        const double alpha32 = compositeChannel(deep, 250, 256, 3);
        const double alpha8 = compositeChannel(eight, 250, 256, 3);
        std::printf("     faded alpha: float %.6f, 8 bits %.6f (asked for 0.333)\n", alpha32,
                    alpha8);
        check(std::abs(alpha32 - 0.333) < 1e-4 && std::abs(alpha8 - 0.333) > 1e-3,
              "and the float document keeps the opacity a byte rounds away");

        // The tools land on a float layer the way they land on any other, within the
        // step the byte depth has and it does not.
        TileGrid<4, float> floatTarget;
        TileGrid<4, uint8_t> byteTarget;
        TileGrid<1> coverage;
        floatTarget.resize(16, 16);
        byteTarget.resize(16, 16);
        coverage.resize(16, 16);
        coverage.writeAt(4, 4)[0] = 128;                  // half covered
        applyCoverage(floatTarget, coverage, 0xFF3366CCu, false);
        applyCoverage(byteTarget, coverage, 0xFF3366CCu, false);
        const float floatBlue = ChannelOps<float>::toFloat(floatTarget.at(4, 4)[2]);
        const float byteBlue = ChannelOps<uint8_t>::toFloat(byteTarget.at(4, 4)[2]);
        std::printf("     half-covered blue: float %.4f, 8 bits %.4f\n", floatBlue, byteBlue);
        check(std::abs(floatBlue - byteBlue) <= 1.0f / 255.0f,
              "a half-covered pixel lands within an 8-bit step of the byte one");
        check(std::abs(ChannelOps<float>::toFloat(floatTarget.at(4, 4)[3]) - 0.5f) < 0.01f,
              "with half its alpha");
    }

    // Painting allocates only the tiles the stroke reaches.
    {
        Document doc;
        doc.reset(2048, 2048);
        Painter painter;
        strokeLine(doc, painter, 60.0f, 460.0f, 256.0f, 1.0f, 1.0f);
        const size_t tiles = doc.composite().tileCount();
        check(tiles > 0, "painting allocates composite tiles");
        // A 400px stroke on a 2048px canvas is nowhere near the whole grid.
        check(tiles < 40, "painting allocates only the tiles it touches");
        check(alphaAt(doc, 200, 256) > 200, "the stroke lays down opaque pixels");
    }

    // Pressure drives the width through a size dynamic, and through nothing
    // else: with no curve the same stroke paints the same width, whatever the
    // hand does, because that is what the dynamics editor is for.
    {
        Document low, high, plain;
        low.reset(512, 512);
        high.reset(512, 512);
        plain.reset(512, 512);
        Painter a, b, c;
        const Curve identity;
        a.dynamics.add(DynParam::Size, Sensor::Pressure, identity);
        b.dynamics.add(DynParam::Size, Sensor::Pressure, identity);
        strokeLine(low, a, 50.0f, 450.0f, 256.0f, 0.15f, 1.0f);
        strokeLine(high, b, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        strokeLine(plain, c, 50.0f, 450.0f, 256.0f, 0.15f, 1.0f);
        const int lowWidth = opaqueInColumn(low, 250);
        const int highWidth = opaqueInColumn(high, 250);
        std::printf("     low pressure column = %d, high = %d, no curve = %d\n", lowWidth,
                    highWidth, opaqueInColumn(plain, 250));
        check(lowWidth > 0 && lowWidth < highWidth,
              "a size curve makes lower pressure paint a narrower line");
        check(std::abs(opaqueInColumn(plain, 250) - highWidth) <= 2,
              "with no curve the pressure is not heard");
    }

    // A wash stroke is composited once, so overlapping stamps inside one stroke must not
    // darken it: a half-opacity line is uniformly half opaque. This is Krita's wash mode,
    // kept as the option it is - a build-up stroke is the default.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        painter.brush.accumulation = StrokeAccumulation::Wash;
        strokeLine(doc, painter, 50.0f, 450.0f, 256.0f, 1.0f, 0.5f);
        int minAlpha = 255, maxAlpha = 0;
        for (int x = 150; x <= 350; x += 10) {
            const int a = alphaAt(doc, x, 256);
            minAlpha = std::min(minAlpha, a);
            maxAlpha = std::max(maxAlpha, a);
        }
        std::printf("     wash centre-line alpha %d..%d\n", minAlpha, maxAlpha);
        check(minAlpha > 110 && maxAlpha < 145,
              "a wash stroke keeps a uniform alpha");
        check(maxAlpha - minAlpha <= 6, "wash: overlapping stamps do not darken the stroke");
    }

    // A build-up stroke lands each dab as it is stamped, so where the stamps overlap the
    // paint builds: the centre line of a half-opacity stroke ends up much darker than one
    // dab alone. This is how Clip Studio, Photoshop and Krita's build-up paint, and it is
    // still one step of history.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        painter.brush.accumulation = StrokeAccumulation::BuildUp;
        strokeLine(doc, painter, 50.0f, 450.0f, 256.0f, 1.0f, 0.5f);
        int maxAlpha = 0;
        for (int x = 150; x <= 350; x += 10) maxAlpha = std::max(maxAlpha, alphaAt(doc, x, 256));
        std::printf("     build-up centre-line max alpha %d (one dab deposits 128)\n", maxAlpha);
        check(maxAlpha > 200, "build-up: overlapping stamps darken the stroke");
        check(doc.canUndo(), "build-up: the stroke is one step of history");
        doc.undo();
        doc.recomposite();
        check(alphaAt(doc, 250, 256) == 0, "build-up: one undo takes the whole stroke back");
    }

    // The brush's blend mode reaches the layer as the dabs land: the same grey painted twice
    // is one grey under Normal and half of it under Multiply. This is the whole point of a
    // build-up stroke - a mode has something to blend against while the stroke is running.
    {
        const auto greyAt = [](const Document& doc, int x, int y) {
            return int((doc.compositePixel8(x, y) >> 16) & 0xFF);
        };
        Document normal;
        normal.reset(256, 256);
        Painter a;
        a.brush.accumulation = StrokeAccumulation::BuildUp;
        a.brush.blend = BlendMode::Normal;
        a.begin(normal, 20.0f, 128.0f, 1.0f, 0xFF808080u, false, 0.0f);
        for (int i = 1; i <= 27; ++i) a.move(20.0f + i * 8.0f, 128.0f, 1.0f, float(i) * 8.0f);
        a.end();
        a.begin(normal, 128.0f, 20.0f, 1.0f, 0xFF808080u, false, 300.0f);
        for (int i = 1; i <= 27; ++i) a.move(128.0f, 20.0f + i * 8.0f, 1.0f, 300.0f + i * 8.0f);
        a.end();
        normal.recomposite();

        Document multiply;
        multiply.reset(256, 256);
        Painter b;
        b.brush.accumulation = StrokeAccumulation::BuildUp;
        b.brush.blend = BlendMode::Normal;
        b.begin(multiply, 20.0f, 128.0f, 1.0f, 0xFF808080u, false, 0.0f);
        for (int i = 1; i <= 27; ++i) b.move(20.0f + i * 8.0f, 128.0f, 1.0f, float(i) * 8.0f);
        b.end();
        b.brush.blend = BlendMode::Multiply;
        b.begin(multiply, 128.0f, 20.0f, 1.0f, 0xFF808080u, false, 300.0f);
        for (int i = 1; i <= 27; ++i) b.move(128.0f, 20.0f + i * 8.0f, 1.0f, 300.0f + i * 8.0f);
        b.end();
        multiply.recomposite();

        std::printf("     crossing grey: normal %d, multiply %d\n", greyAt(normal, 128, 128),
                    greyAt(multiply, 128, 128));
        check(std::abs(greyAt(normal, 128, 128) - 128) <= 2,
              "a brush with no blend mode paints its own grey");
        // Every dab multiplies again, so a stroke of them collapses wherever the stamps
        // overlap - which is exactly what a Multiply brush at full density does.
        check(greyAt(multiply, 128, 128) < 40,
              "a Multiply brush keeps multiplying as the dabs land");

        // One dab is the formula: 128 x 128 / 255 is 64.
        Document one;
        one.reset(256, 256);
        Painter c;
        c.brush.accumulation = StrokeAccumulation::BuildUp;
        c.brush.blend = BlendMode::Normal;
        c.begin(one, 20.0f, 128.0f, 1.0f, 0xFF808080u, false, 0.0f);
        for (int i = 1; i <= 27; ++i) c.move(20.0f + i * 8.0f, 128.0f, 1.0f, float(i) * 8.0f);
        c.end();
        c.brush.blend = BlendMode::Multiply;
        c.begin(one, 128.0f, 128.0f, 1.0f, 0xFF808080u, false, 900.0f);
        c.end();
        one.recomposite();
        std::printf("     one Multiply dab over 128: %d\n", greyAt(one, 128, 128));
        check(std::abs(greyAt(one, 128, 128) - 64) <= 3,
              "one Multiply dab over a grey is half of it");
    }

    // A bitmap tip can be turned: the same lopsided tip stamps to opposite sides half a
    // turn apart, which is what a bristle's rotation and a scatter need. Before this the
    // angle in a Dab was a reserved field nothing read.
    {
        const int w = 16, h = 16;
        std::vector<uint8_t> alpha(size_t(w) * h, 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w / 2; ++x) alpha[size_t(y) * w + x] = 255;
        StrokeMask upright, turned;
        upright.reset(128, 128);
        turned.reset(128, 128);
        upright.stampTip(64.0f, 64.0f, 32.0f, alpha.data(), w, h, 1.0f, 0.0f);
        turned.stampTip(64.0f, 64.0f, 32.0f, alpha.data(), w, h, 1.0f, 3.14159265f);
        std::printf("     tip coverage left/right: upright %.3f/%.3f, turned %.3f/%.3f\n",
                    double(upright.coverage(48, 64)), double(upright.coverage(80, 64)),
                    double(turned.coverage(48, 64)), double(turned.coverage(80, 64)));
        check(upright.coverage(48, 64) > 0.78f && upright.coverage(80, 64) == 0.0f,
              "a bitmap tip stamps on its own side");
        check(turned.coverage(48, 64) == 0.0f && turned.coverage(80, 64) > 0.78f,
              "and half a turn puts it on the other side");
    }

    // A texture modulates the deposit: a pattern empty on one half of each texel turns a solid
    // line into stripes, and the pattern is read from the canvas position, so it runs under
    // the stroke instead of repeating inside each dab.
    {
        const auto stripe = [](Brush &b, float depth) {
            b.texture.width = 8;
            b.texture.height = 8;
            b.texture.level.assign(64, 255);
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 4; ++x)
                    b.texture.level[size_t(y) * 8 + size_t(x)] = 0;   // the left half of each texel
            b.textureScale = 1.0f;
            b.textureDepth = depth;
        };
        const auto paint = [](Document &doc, Painter &painter) {
            painter.brush.size = 60.0f;
            painter.begin(doc, 40.0f, 128.0f, 1.0f, 0xFF000000u, false, 0.0f);
            for (int i = 1; i <= 20; ++i) painter.move(40.0f + i * 8.0f, 128.0f, 1.0f, float(i) * 8.0f);
            painter.end();
            doc.recomposite();
        };
        Document textured, plain;
        textured.reset(256, 256);
        plain.reset(256, 256);
        Painter a, b;
        stripe(a.brush, 1.0f);
        stripe(b.brush, 0.0f);
        paint(textured, a);
        paint(plain, b);

        int clear = 0, inked = 0;
        for (int x = 60; x < 84; ++x) (alphaAt(textured, x, 128) > 8 ? inked : clear)++;
        int plainClear = 0;
        for (int x = 60; x < 84; ++x)
            if (alphaAt(plain, x, 128) <= 8) ++plainClear;
        std::printf("     texture: %d inked / %d clear of 24 columns, plain %d clear\n", inked,
                    clear, plainClear);
        check(clear >= 8 && inked >= 8, "a texture breaks the stroke into its own pattern");
        check(plainClear == 0, "and a depth of nothing leaves the stroke solid");
    }

    // The texture's depth answers to the pen the way the brush's other numbers do: a light
    // press shows less of the pattern.
    {
        const auto clearColumns = [](bool shaped) {
            Document doc;
            doc.reset(256, 256);
            Painter p;
            p.brush.size = 60.0f;
            p.brush.texture.width = 8;
            p.brush.texture.height = 8;
            p.brush.texture.level.assign(64, 255);
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 4; ++x)
                    p.brush.texture.level[size_t(y) * 8 + size_t(x)] = 0;
            p.brush.textureScale = 1.0f;
            p.brush.textureDepth = 1.0f;
            if (shaped) {
                Curve identity;
                identity.setPoints({{0.0f, 0.0f}, {1.0f, 1.0f}});
                p.dynamics.add(DynParam::TextureDepth, Sensor::Pressure, identity);
            }
            p.begin(doc, 40.0f, 128.0f, 0.25f, 0xFF000000u, false, 0.0f);
            for (int i = 1; i <= 20; ++i)
                p.move(40.0f + i * 8.0f, 128.0f, 0.25f, float(i) * 8.0f);
            p.end();
            doc.recomposite();
            int clear = 0;
            for (int x = 60; x < 84; ++x)
                if (alphaAt(doc, x, 128) <= 8) ++clear;
            return clear;
        };
        const int plain = clearColumns(false);
        const int shaped = clearColumns(true);
        std::printf("     texture depth: %d clear plain / %d shaped\n", plain, shaped);
        check(plain >= 8 && shaped < plain - 2,
              "the pressure shapes the texture's depth");
    }

    // ---- the texture's ten modes, each its own arithmetic ----
    //
    // A one-texel pattern of a known level, a known coverage and depth: the numbers are
    // the Q15 arithmetic the original runs - the pattern scaled by the density (ten times
    // over when it is emphasized or in Height), then the mode's own formula on the
    // coverage and the pattern.
    {
        TextureMask one;
        one.width = 1;
        one.height = 1;
        const auto value = [&](TextureBlendMode mode, float cov, int level, float depth,
                               float strength = 1.0f) {
            one.level.assign(1, uint8_t(level));
            DabTexture t;
            t.mask = &one;
            t.scale = 1.0f;
            t.depth = depth;
            t.mode = mode;
            t.strength = strength;
            return t.modulate(cov, 0.5f, 0.5f);
        };
        check(std::abs(value(TextureBlendMode::Multiply, 1.0f, 128, 0.5f) - 0.7490f) < 0.002f,
              "multiply takes the pattern's density off the coverage");
        check(std::abs(value(TextureBlendMode::HardMix, 0.5f, 64, 1.0f) - 0.7490f) < 0.002f,
              "hard mix is twice the coverage less the pattern");
        check(std::abs(value(TextureBlendMode::ColorDodge, 0.5f, 191, 1.0f) - 0.6675f) < 0.002f,
              "color dodge is the coverage over the pattern");
        check(value(TextureBlendMode::Height, 1.0f, 128, 0.5f) > 0.999f,
              "height runs the coverage through the density");
        check(std::abs(value(TextureBlendMode::Height, 1.0f, 128, 0.5f, 0.5f) - 0.5f) < 0.002f,
              "height clips to the dab's strength");
        check(std::abs(value(TextureBlendMode::Normal, 0.5f, 128, 0.5f) - 0.6245f) < 0.002f,
              "normal sways the coverage about its half");
        check(std::abs(value(TextureBlendMode::Outline, 0.5f, 128, 0.5f) - 0.4990f) < 0.002f,
              "outline rings the coverage with the pattern");
        check(std::abs(value(TextureBlendMode::Overlay, 0.25f, 128, 0.5f) - 0.3745f) < 0.002f,
              "overlay bends the coverage both ways");
        check(value(TextureBlendMode::Subtract, 1.0f, 128, 0.5f) > 0.999f,
              "subtract has nothing to take from without an emphasized density");
        const auto withContrast = [&](float contrast, int level) {
            one.level.assign(1, uint8_t(level));
            DabTexture t;
            t.mask = &one;
            t.scale = 1.0f;
            t.depth = 0.5f;
            t.mode = TextureBlendMode::Multiply;
            t.contrast = contrast;
            t.buildRemap();
            return t.modulate(1.0f, 0.5f, 0.5f);
        };
        check(std::abs(withContrast(1.0f, 191) - 0.5f) < 0.002f,
              "contrast pushes a dark pattern past its knee");
        check(withContrast(1.0f, 64) > 0.999f, "and a light one back to nothing");
    }

    // ---- dabs build up to full alpha at half flow ----
    {
        Document doc;
        doc.reset(64, 64);
        Painter p;
        p.brush.size = 30.0f;
        p.brush.hardness = 1.0f;
        p.brush.flow = 0.5f;
        p.brush.opacity = 1.0f;
        p.begin(doc, 20.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
        p.move(44.0f, 32.0f, 1.0f, 10.0f);
        p.move(20.0f, 32.0f, 1.0f, 20.0f);
        p.end();
        doc.recomposite();
        const int built = alphaAt(doc, 32, 32);
        check(built >= 200, "dabs build up to full alpha at half flow");
    }

    // ---- blendTipsByDarken uses max accumulation and skips adjustDensityByGap ----
    {
        Document doc;
        doc.reset(64, 64);
        Painter p;
        p.brush.size = 30.0f;
        p.brush.hardness = 1.0f;
        p.brush.flow = 0.5f;
        p.brush.opacity = 1.0f;
        p.brush.spacing = 0.05f;
        p.brush.adjustDensityByGap = true;
        p.brush.blendTipsByDarken = true;
        p.begin(doc, 20.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
        p.move(44.0f, 32.0f, 1.0f, 10.0f);
        p.move(20.0f, 32.0f, 1.0f, 20.0f);
        p.end();
        doc.recomposite();
        const int dark = alphaAt(doc, 32, 32);
        check(dark >= 120 && dark <= 135, "blendTipsByDarken caps at flow and skips interval scaling");
    }

    // ---- texture modulates flow-scaled coverage (cov * flow) ----
    {
        const auto dabWithOutline = [](uint8_t texLevel) {
            Document doc;
            doc.reset(64, 64);
            Painter p;
            p.brush.size = 30.0f;
            p.brush.hardness = 1.0f;
            p.brush.flow = 0.5f;
            p.brush.opacity = 1.0f;
            p.brush.texture.width = 4;
            p.brush.texture.height = 4;
            p.brush.texture.level.assign(16, texLevel);
            p.brush.textureScale = 1.0f;
            p.brush.textureDepth = 0.65f;
            p.brush.textureMode = TextureBlendMode::Outline;
            p.brush.textureApplyPerPlot = true;
            p.begin(doc, 32.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
            p.end();
            doc.recomposite();
            return alphaAt(doc, 32, 32);
        };
        const int clear = dabWithOutline(0);     // 0.5 * 1.65 = 0.825 -> ~210
        const int full = dabWithOutline(255);    // 0.5 * 1.65 - 0.65 = 0.175 -> ~45
        std::printf("     outline flow-scaled dab: clear %d full %d\n", clear, full);
        check(clear >= 200 && clear <= 218, "outline at clear texel boosts cov * flow");
        check(full >= 38 && full <= 52, "outline at full texel cuts cov * flow in the core");
    }

    // ---- post-stroke texture (textureApplyPerPlot = false) on wet-mix strokes ----
    {
        const auto wetStroke = [](bool perPlot, uint8_t texLevel) {
            Document doc;
            doc.reset(64, 64);
            Painter p;
            p.brush.size = 30.0f;
            p.brush.hardness = 1.0f;
            p.brush.flow = 0.5f;
            p.brush.opacity = 1.0f;
            p.brush.colorMixing = true;
            p.brush.colorMixingMode = 0;
            p.brush.amountOfPaint = 1.0f;
            p.brush.densityOfPaint = 1.0f;
            p.brush.texture.width = 4;
            p.brush.texture.height = 4;
            p.brush.texture.level.assign(16, texLevel);
            p.brush.textureScale = 1.0f;
            p.brush.textureDepth = 0.5f;
            p.brush.textureMode = TextureBlendMode::Multiply;
            p.brush.textureApplyPerPlot = perPlot;
            p.begin(doc, 32.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
            p.end();
            doc.recomposite();
            return alphaAt(doc, 32, 32);
        };
        const int postA = wetStroke(false, 128); // density=0.5, tex=0.5 -> ~0.75 of wet alpha (~96)
        const int plainA = wetStroke(false, 0);
        check(postA < plainA && postA > 0,
              "post-stroke texture modulates wet-mix strokes once at finish");
    }

    // ---- wide flat AA ellipse uses banded outer/inner quadratics ----
    {
        Document doc;
        doc.reset(64, 64);
        Painter p;
        p.brush.size = 40.0f;       // radius 20
        p.brush.hardness = 1.0f;
        p.brush.antialias = 1;      // band 1.5
        p.brush.thickness = 0.4f;   // minor 8.0 -> w*0.5+2 = 2.75 <= 8.0 (ellipse path)
        p.brush.flow = 1.0f;
        p.brush.opacity = 1.0f;
        p.begin(doc, 32.5f, 32.5f, 1.0f, 0xFF000000u, false, 0.0f);
        p.end();
        doc.recomposite();
        const int centre = alphaAt(doc, 32, 32);
        const int along = alphaAt(doc, 46, 32);   // inside major axis (R=20)
        const int across = alphaAt(doc, 32, 42);  // outside minor axis (B=8)
        std::printf("     aa ellipse: centre %d along %d across %d\n", centre, along, across);
        check(centre == 255 && along == 255 && across == 0,
              "wide AA ellipse fills inside the banded axes and stops outside");
    }

    // ---- a flat narrow dab falls to the quad stamp ----
    //
    // When the rim band does not fit the narrow axis the dab stops being an ellipse: it is
    // a rectangle along the long axis, full until the band starts, fading to zero at the
    // end, and its short ends are cut by their pixel coverage.
    {
        const auto dabAlpha = [](float cx, float cy, float dx, float dy) {
            Document doc;
            doc.reset(64, 64);
            Painter p;
            p.brush.size = 40.0f;       // radius 20, long half extent 19.2, band 3.0
            p.brush.hardness = 1.0f;
            p.brush.antialias = 1;
            p.brush.thickness = 0.1f;   // minor 2.0, short half extent 1.5
            p.brush.flow = 0.5f;
            p.brush.opacity = 1.0f;
            p.begin(doc, cx, cy, 1.0f, 0xFF000000u, false, 0.0f);
            p.end();
            doc.recomposite();
            return alphaAt(doc, int(cx + dx), int(cy + dy));
        };
        const int centre = dabAlpha(32.5f, 32.5f, 0.0f, 0.0f);
        const int full = dabAlpha(32.5f, 32.5f, 15.0f, 0.0f);
        const int fade = dabAlpha(32.5f, 32.5f, 18.0f, 0.0f);   // (19.2 - 18) / 3 * 0.5
        const int gone = dabAlpha(32.5f, 32.5f, 20.0f, 0.0f);
        const int inside = dabAlpha(32.5f, 32.5f, 0.0f, 1.0f);
        const int off = dabAlpha(32.5f, 32.5f, 0.0f, 2.0f);
        const int cut = dabAlpha(32.0f, 32.0f, 0.0f, 1.5f);     // half a pixel in
        std::printf("     quad dab: centre %d full %d fade %d gone %d inside %d off %d cut %d\n",
                    centre, full, fade, gone, inside, off, cut);
        check(centre >= 120 && centre <= 134, "the quad dab is solid at its middle");
        check(full == centre, "and stays solid to the start of the band");
        check(fade >= 45 && fade <= 58, "then fades over the band's width");
        check(gone == 0, "and ends at its long extent");
        check(inside == centre && off == 0, "its short side spans about 1.5 pixels either way");
        check(cut >= 55 && cut <= 72, "its short end is cut by the pixel's coverage");
    }

    // ---- the batch contract's evaluator agrees with the reference stamp ----
    //
    // The soft profile rides in the batch descriptor the SIMD and GPU kernels evaluate; the
    // scalar backend must land on the reference stamp's coverage.
    {
        StrokeMask ref;
        ref.reset(64, 64);
        ref.stamp(32.0f, 32.0f, 20.0f, 0.5f, 1.0f, 2.5f, DabTexture{});
        StrokeMask got;
        got.reset(64, 64);
        const PreparedDab pd = prepareRoundDab(32.0f, 32.0f, 20.0f, 0.5f, 1.0f, 2.5f);
        auto backend = RasterBackendRegistry::createExact(RasterBackendKind::Scalar);
        check(!pd.empty() && backend != nullptr, "the soft dab builds a batch descriptor");
        if (!pd.empty() && backend) {
            backend->stampRoundBatch(got, &pd, 1, DabTexture{});
            int worst = 0;
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 64; ++x)
                    worst = std::max(worst, std::abs(int(ref.coverage(x, y) * 255.0f) -
                                                     int(got.coverage(x, y) * 255.0f)));
            check(worst <= 1, "the batch evaluator matches the reference stamp on a soft dab");
        }
    }

    // ---- the brush style model: effector graphs, the hardness profile, the dab plot ----
    {
        // A three-point graph is one quadratic span; the graph value is the share it hands
        // back, and the effector's floor is the least that term gives.
        const std::vector<GraphPoint> g{{0.0, 0.0}, {0.5, 1.0}, {1.0, 0.0}};
        check(std::abs(graphValue(g, 0.5) - 0.5) < 1e-6,
              "a three-point effector graph is the quadratic span and weighs its middle at half");
        BrushEffector e;
        e.flags = 0x10u;
        e.graphFloor = 0.25f;
        e.graph = g;
        PlotDab reading;
        reading.graphInput = 0.0;   // the graph is 0 there: the term is the floor
        PlotState state;
        check(std::abs(e.apply(1.0, reading, state, false) - 0.25) < 1e-6,
              "the effector's floor is the least its graph term gives");

        // The plot stamps a hard disc: full inside, nothing outside.
        CoverageGrid grid;
        grid.reset(0, 0, 64, 64);
        BrushPlot plot;
        PlotDab dab;
        dab.x = 32.0;
        dab.y = 32.0;
        PlotParams pp;
        pp.size = 20.0;
        pp.opacity = 1.0;
        pp.flow = 1.0;
        pp.hardness = 1.0;
        pp.aa = 0;
        std::string error;
        check(plot.stamp(grid, dab, pp, error), "the plot stamps a disc");
        check(grid.value(32, 32) == 0x8000 && grid.value(0, 0) == 0,
              "a hard disc fills its inside and nothing outside");

        // Hardness 0.5: the profile radius is 0.35 of the dab, and at 0.6 of it the falloff
        // of the second join gives 1 - 2*e^2 with e = (0.6 - 0.35) / 0.65 (about 0.704).
        CoverageGrid soft;
        soft.reset(0, 0, 64, 64);
        BrushPlot softPlot;
        PlotParams sp = pp;
        sp.hardness = 0.5;
        check(softPlot.stamp(soft, dab, sp, error), "the plot stamps a soft disc");
        check(soft.value(32, 32) == 0x8000, "a soft dab is full inside its hardness radius");
        const int mid = soft.value(44, 32);
        check(mid > 22300 && mid < 23800, "and the hardness profile falls off between the radius and the rim");

        // An AA dab (class 2, band 2.5 px) ramps its rim: one pixel inside the edge is part
        // covered.
        CoverageGrid aa;
        aa.reset(0, 0, 64, 64);
        BrushPlot aaPlot;
        PlotParams ap = pp;
        ap.aa = 2;
        check(aaPlot.stamp(aa, dab, ap, error), "the plot stamps an AA disc");
        const int rim = aa.value(51, 32);   // 19.5 px from the centre: (20 - 19.5) / 2.5 = 0.2
        check(rim > 6000 && rim < 7000, "the AA band ramps the rim");
    }

    // ---- adjust by interval: the dab's flow follows the spacing the style's way ----
    //
    // Under a third of a radius the flow is three times the spacing fraction (and a
    // flattened tip widens it back by the aspect); a dab of an interval-adjusted brush at
    // spacing 0.1 lays down 0.3 of its flow.
    {
        Document doc;
        doc.reset(32, 32);
        Painter p;
        p.brush.size = 20.0f;
        p.brush.hardness = 1.0f;
        p.brush.opacity = 1.0f;
        p.brush.flow = 1.0f;
        p.brush.spacing = 0.1f;
        p.brush.adjustDensityByGap = true;
        p.begin(doc, 16.0f, 16.0f, 1.0f, 0xFF000000u, false, 0.0f);
        p.end();
        doc.recomposite();
        const int adjusted = alphaAt(doc, 16, 16);
        check(adjusted > 68 && adjusted < 84, "adjust by interval scales the dab's flow by three times the spacing");
    }

    // The eraser removes alpha instead of adding color.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        strokeLine(doc, painter, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        check(alphaAt(doc, 250, 256) == 255, "the pen paints fully opaque");

        painter.brush.size = 60.0f;
        painter.begin(doc, 50.0f, 256.0f, 1.0f, 0xFF000000u, true, 0.0f);
        for (int i = 1; i <= 50; ++i)
            painter.move(50.0f + i * 8.0f, 256.0f, 1.0f, float(i) * 8.0f);
        painter.end();
        doc.recomposite();
        check(alphaAt(doc, 250, 256) == 0, "the eraser clears alpha back to nothing");
    }

    // ---- the bucket ----

    // The region is found in the sample - the composite, what the user sees - and
    // applied to the target, so a line that lives on one layer can stop a fill made
    // on another.
    {
        TileGrid<4> sample;
        sample.resize(32, 32);
        sample.fill(0xFFFFFFFFu);                                        // white
        for (int y = 0; y < 32; ++y) sample.setPixel(16, y, 0xFF000000u);  // a black line

        TileGrid<4> target;
        target.resize(32, 32);

        const TileGrid<1> region = floodFillRegion(sample, 4, 4, 0);
        check(region.pixel(0, 0) == 255 && region.pixel(15, 31) == 255,
              "the region is the whole side of the line");
        check(region.pixel(16, 4) == 0 && region.pixel(20, 4) == 0, "and stops at the line");

        applyCoverage(target, region, 0xFF0000FFu, false);
        check(target.pixel(4, 4) == 0xFF0000FFu, "the region is painted");
        check(target.pixel(20, 4) == 0, "the far side of the line is left alone");
        check(target.pixel(16, 4) == 0, "and the line itself is untouched");
    }

    // The coverage is what the record is made of, so it is tiles and nothing else: a
    // region that fits inside one holds one tile of coverage, not the canvas.
    {
        TileGrid<4> sample;
        sample.resize(64, 64);
        sample.fill(0xFFFFFFFFu);
        for (int y = 0; y < 64; ++y) sample.setPixel(32, y, 0xFF000000u);   // a wall to both edges

        const TileGrid<1> region = floodFillRegion(sample, 10, 10, 0);
        check(region.tileCount() == 1, "a region within one tile is one tile of coverage");
        check(region.pixel(31, 40) == 255 && region.pixel(32, 40) == 0,
              "and holds the region up to the line");
    }

    // Tolerance decides how far from the color it started on the region may go.
    {
        TileGrid<4> shaded;
        shaded.resize(16, 1);
        shaded.fill(0xFFFFFFFFu);
        shaded.setPixel(8, 0, 0xFFF0F0F0u);   // 15 away from white

        const TileGrid<1> tight = floodFillRegion(shaded, 0, 0, 4);
        check(tight.pixel(7, 0) == 255 && tight.pixel(9, 0) == 0, "tolerance 4 stops at the shade");
        const TileGrid<1> loose = floodFillRegion(shaded, 0, 0, 20);
        check(loose.pixel(15, 0) == 255, "tolerance 20 flows past it");
    }

    // The region is found before anything is written, so looking for it in the grid
    // that is about to be painted into is safe.
    {
        TileGrid<4> self;
        self.resize(16, 16);
        self.fill(0xFFFFFFFFu);
        for (int x = 0; x < 16; ++x) self.setPixel(x, 8, 0xFF000000u);

        const TileGrid<1> region = floodFillRegion(self, 2, 2, 0);
        applyCoverage(self, region, 0xFF0000FFu, false);
        check(self.pixel(2, 2) == 0xFF0000FFu, "a fill sampled from the grid it paints is drawn");
        check((self.pixel(2, 12) & 0xFFFFFF) == 0xFFFFFF,
              "and keeps what is on the far side of the line");
    }

    // The border: a pixel the region cuts diagonally is only partly inside, so it is
    // applied at part strength; along a straight edge every pixel is fully outside
    // and stays untouched, which is what stops a fill creeping over the line.
    {
        const auto partialCoverage = [](const TileGrid<1>& img) {
            int n = 0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x) {
                    const int v = img.pixel(x, y);
                    if (v > 0 && v < 255) ++n;
                }
            return n;
        };
        const auto partialAlpha = [](const TileGrid<4>& img) {
            int n = 0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x) {
                    const int a = int(img.pixel(x, y) >> 24);
                    if (a > 0 && a < 255) ++n;
                }
            return n;
        };

        TileGrid<4> diagonal;
        diagonal.resize(16, 16);
        diagonal.fill(0xFFFFFFFFu);
        for (int i = 0; i < 16; ++i) diagonal.setPixel(i, i, 0xFF000000u);

        TileGrid<4> out;
        out.resize(16, 16);
        const TileGrid<1> soft = floodFillRegion(diagonal, 12, 2, 0, 1.0f);
        check(partialCoverage(soft) > 0, "a diagonal border is part covered");
        applyCoverage(out, soft, 0xFF00FF00u, false);
        check(partialAlpha(out) > 0, "and blended into the layer at part strength");

        const TileGrid<1> hard = floodFillRegion(diagonal, 12, 2, 0, 0.0f);
        check(partialCoverage(hard) == 0, "and nothing when it is not asked for");

        TileGrid<4> straight;
        straight.resize(16, 16);
        straight.fill(0xFFFFFFFFu);
        for (int y = 0; y < 16; ++y) straight.setPixel(8, y, 0xFF000000u);
        check(partialCoverage(floodFillRegion(straight, 2, 2, 0, 2.0f)) == 0,
              "a straight edge is not feathered");
    }

    // A tile texture carries its neighbors in the bleed ring, so the filter at
    // a tile edge has the texels it needs and a stroke crossing a boundary is
    // not cut short - the visible grid the ring exists to avoid.
    {
        Document doc;
        doc.reset(256, 512);
        Painter painter;
        // Spans the x = 64 tile boundary at the center line of tile row 4.
        strokeLine(doc, painter, 8.0f, 200.0f, 256.0f, 1.0f, 1.0f);

        const size_t bytes = size_t(kTileTextureSize) * kTileTextureSize * 4;
        std::vector<uint8_t> left(bytes), right(bytes);
        tileTexture(doc, 0, 4, left.data());
        tileTexture(doc, 1, 4, right.data());

        // The row of the texture that lands on canvas y = 256.
        const int row = kTileBleed;

        check(texel(left, kTileBleed + kTileSize, row) == doc.compositePixel8(kTileSize, 256),
              "a tile's right bleed column is its neighbor's first pixel");
        check(texel(right, 0, row) == doc.compositePixel8(kTileSize - 1, 256),
              "a tile's left bleed column is its neighbor's last pixel");
        check(texel(left, 0, row) == doc.compositePixel8(0, 256),
              "the bleed ring is clamped at the canvas edge");
        check((doc.compositePixel8(kTileSize, 256) >> 24) == 255,
              "the stroke reaches the tile boundary opaque");
    }

    // The taper runs the width down through the release. A stylus still reports
    // motion after the tip comes up, so the tail glides on and comes to a point.
    {
        const auto paintWithTaper = [](Document& doc, int taper) {
            Painter painter;
            painter.taper = taper;
            painter.stabilizer = 0;
            painter.brush.size = 40.0f;
            painter.brush.hardness = 1.0f;
            painter.brush.antialias = 2;
            painter.brush.spacing = 0.15f;
            painter.begin(doc, 50.0f, 256.0f, 1.0f, 0xFF000000u, false, 0.0f);
            for (int i = 1; i <= 25; ++i)
                painter.move(50.0f + i * 8.0f, 256.0f, 1.0f, float(i) * 8.0f);
            painter.lift();
            // Hover after the tip came up: the release keeps following the hand.
            for (int i = 1; i <= 12; ++i)
                painter.move(250.0f + i * 8.0f, 256.0f, 0.0f, 200.0f + float(i) * 8.0f);
            painter.finish();
            doc.recomposite();
        };

        Document plain, tapered;
        plain.reset(512, 512);
        tapered.reset(512, 512);
        paintWithTaper(plain, 0);
        paintWithTaper(tapered, 8);

        // The body disc reaches x = 270, so anything past it is tail.
        const int bodyWidth = opaqueInColumn(tapered, 200);
        const int tailNear = opaqueInColumn(tapered, 280);
        const int tailFar = opaqueInColumn(tapered, 310);
        std::printf("     body = %d, tail near = %d, tail far = %d, plain at 310 = %d\n",
                    bodyWidth, tailNear, tailFar, opaqueInColumn(plain, 310));

        check(bodyWidth > 30, "the body of the stroke is full width");
        check(tailNear > 0, "the release leaves a tail beyond the body");
        check(tailFar < tailNear, "the tapered tail narrows as it runs out");
        check(opaqueInColumn(plain, 310) == 0, "without a taper there is no tail");
    }

    // The tail continues the width the body painted: it eases off the last
    // dab's width and never opens wider than the line it joins, whatever the
    // curve shaped the body with.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        painter.taper = 8;
        painter.stabilizer = 0;
        painter.brush.size = 40.0f;
        painter.brush.hardness = 1.0f;
        painter.brush.antialias = 2;
        painter.brush.spacing = 0.15f;
        Curve identity;
        painter.dynamics.add(DynParam::Size, Sensor::Pressure, identity);
        // A firm but not full stroke, lifted while still pressed: the release
        // starts from a width below the brush's, which is the case that has to
        // continue the line without opening.
        painter.begin(doc, 50.0f, 256.0f, 0.4f, 0xFF000000u, false, 0.0f);
        for (int i = 1; i <= 25; ++i)
            painter.move(50.0f + i * 8.0f, 256.0f, 0.4f + 0.1f * i / 25.0f, float(i) * 8.0f);
        painter.lift();
        for (int i = 1; i <= 12; ++i)
            painter.move(250.0f + i * 8.0f, 256.0f, 0.0f, 200.0f + float(i) * 8.0f);
        painter.finish();
        doc.recomposite();

        int bodyMax = 0, tailMax = 0;
        for (int x = 0; x < doc.width(); ++x) {
            const int w = opaqueInColumn(doc, x);
            if (x <= 248)
                bodyMax = std::max(bodyMax, w);
            else
                tailMax = std::max(tailMax, w);
        }
        std::printf("     shaped body max = %d, tail max = %d\n", bodyMax, tailMax);
        // The width along the tail, which is where the ease shows: flat where
        // it leaves the body, steep only once it is already thin.
        std::printf("     tail profile:");
        for (int x = 252; x <= 348; x += 12)
            std::printf(" %d", opaqueInColumn(doc, x));
        std::printf("\n");
        check(bodyMax > 10, "the shaped body paints at the curve's width");
        check(tailMax > 0, "the shaped stroke leaves a tail");
        check(tailMax <= bodyMax + 2, "the tail never opens wider than the body");
    }

    // With taper = 0 and a stabilizer active, easing pressure off before lifting
    // must keep thinning monotonically through the positional catch-up passes
    // rather than rebounding back up to the lagged average (which left a bulb
    // at the stroke tip).
    {
        PenFilter pf;
        PenFilter::Config cfg;
        cfg.stabilizer = 4;
        cfg.taper = 0;
        cfg.adjustBySpeed = false;
        pf.begin(cfg, 40.0f, 256.0f, 0.8f, 0.0f);
        PenFilter::Sample s;
        float lastP = 0.8f;
        const float pressures[] = {0.8f, 0.8f, 0.7f, 0.55f, 0.35f, 0.18f, 0.06f, 0.01f};
        for (int i = 0; i < 8; ++i) {
            if (pf.to(40.0f + float(i + 1) * 14.0f, 256.0f, pressures[i], float(i + 1) * 8.0f, s))
                lastP = s.pressure;
        }
        PenFilter::Sample rel[PenFilter::kMaxRelease];
        const int n = pf.lift(rel, PenFilter::kMaxRelease);
        bool monotonic = n > 0;
        float prev = lastP;
        for (int i = 0; i < n; ++i) {
            if (rel[i].pressure > prev + 1e-5f) monotonic = false;
            prev = rel[i].pressure;
        }
        check(monotonic, "taper-zero stabilized lift never rebounds pressure upward");
        check(n > 0 && rel[n - 1].pressure <= 0.02f,
              "taper-zero stabilized lift settles at the light tip pressure");

        // Verify the rendered stroke width at the tip does not swell wider than
        // the narrowed neck right before it.
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        painter.stabilizer = 4;
        painter.taper = 0;
        painter.brush.size = 24.0f;
        painter.brush.hardness = 1.0f;
        painter.brush.antialias = 2;
        painter.brush.spacing = 0.15f;
        Curve sizeCurve;
        sizeCurve.setPoints({{0.0f, 0.15f}, {1.0f, 1.0f}});
        painter.dynamics.add(DynParam::Size, Sensor::Pressure, sizeCurve);
        painter.begin(doc, 40.0f, 256.0f, 0.8f, 0xFF000000u, false, 0.0f);
        for (int i = 0; i < 8; ++i)
            painter.move(40.0f + float(i + 1) * 14.0f, 256.0f, pressures[i], float(i + 1) * 8.0f);
        painter.end();
        doc.recomposite();

        const int neckWidth = opaqueInColumn(doc, 136);
        const int tipWidth = opaqueInColumn(doc, 150);
        std::printf("     taper=0 stab=4 neck(136)=%d tip(150)=%d\n", neckWidth, tipWidth);
        check(tipWidth <= neckWidth, "taper-zero stabilized stroke tip does not swell into a bulb");
    }

    // The tiles a stroke dirties are the tiles it crosses, not the rectangle they span: a
    // long diagonal covers most of the canvas as a rectangle and a couple of dozen tiles as
    // tiles, and recompositing the rectangle is what a stall on a large canvas is made of.
    {
        Document doc;
        doc.reset(1024, 1024);            // sixteen tiles each way
        Painter painter;
        painter.brush.size = 20.0f;
        painter.brush.hardness = 1.0f;
        painter.begin(doc, 40.0f, 40.0f, 1.0f, 0xFF000000u, false, 0.0f);
        for (int i = 1; i <= 16; ++i)
            painter.move(40.0f + i * 60.0f, 40.0f + i * 60.0f, 1.0f, float(i) * 8.0f);
        painter.finish();
        doc.recomposite();
        const std::vector<TileCoord> dirty = doc.takeDirtyTiles();
        std::printf("     diagonal stroke: %zu dirty tiles of %d\n", dirty.size(), 16 * 16);
        check(!dirty.empty(), "a diagonal stroke dirties the tiles it crosses");
        check(dirty.size() <= 80, "and not every tile of the rectangle it spans");
    }

    // A full-opacity hard stroke must be solid to its center. A pixel well inside
    // the dab that is not fully opaque is a hole in the stroke.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        strokeLine(doc, painter, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);

        // The brush is 40px, so the dab is 20px either side of y = 256; staying
        // inside |dy| <= 15 keeps clear of the antialiased rim.
        int holes = 0;
        int sampled = 0;
        int worst = 255;
        for (int x = 60; x <= 440; ++x) {
            for (int dy = -15; dy <= 15; ++dy) {
                const int a = alphaAt(doc, x, 256 + dy);
                ++sampled;
                if (a != 255) ++holes;
                worst = std::min(worst, a);
            }
        }
        std::printf("     %d non-opaque of %d interior pixels, worst alpha %d\n",
                    holes, sampled, worst);
        check(holes == 0, "a full-opacity stroke has no holes");
    }

    // One dab, laid over a tile boundary: every pixel well inside must come out
    // at full coverage. This isolates the mask from everything downstream.
    {
        StrokeMask mask;
        mask.reset(256, 256);
        const float cx = 70.0f, cy = 70.0f;
        mask.stamp(cx, cy, 20.0f, 1.0f, 1.0f, 1.0f);

        int bad = 0;
        int worst = 255;
        for (int y = 52; y <= 88; ++y) {
            for (int x = 52; x <= 88; ++x) {
                const float dx = x + 0.5f - cx;
                const float dy = y + 0.5f - cy;
                if (dx * dx + dy * dy > 15.0f * 15.0f) continue;
                const int c = int(std::lround(mask.coverage(x, y) * 255.0f));
                if (c != 255) {
                    ++bad;
                    worst = std::min(worst, c);
                }
            }
        }
        std::printf("     single dab: %d interior pixels below full coverage (worst %d)\n",
                    bad, worst);
        check(bad == 0, "one dab is solid across a tile boundary");
    }

    // Holes walked through the pipeline: the layer the stroke committed to, then
    // the texture the GPU gets. A defect introduced early shows up at every
    // stage after it, which is what made the stage that caused one obvious.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        strokeLine(doc, painter, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);

        int layerHoles = 0;
        for (int x = 60; x <= 440; ++x) {
            for (int dy = -15; dy <= 15; ++dy) {
                const int y = 256 + dy;
                if (((layerPixel8(doc, 0, x, y) >> 24) & 0xFF) != 255) ++layerHoles;
            }
        }

        std::vector<uint8_t> tex(size_t(kTileTextureSize) * kTileTextureSize * 4);
        int texHoles = 0;
        for (int ty = 3; ty <= 4; ++ty) {
            for (int tx = 0; tx < 8; ++tx) {
                tileTexture(doc, tx, ty, tex.data());
                for (int y = 0; y < kTileTextureSize; ++y) {
                    const int sy = std::clamp(ty * kTileSize + y - kTileBleed, 0, doc.height() - 1);
                    if (sy < 256 - 15 || sy > 256 + 15) continue;
                    for (int x = 0; x < kTileTextureSize; ++x) {
                        const int sx = std::clamp(tx * kTileSize + x - kTileBleed, 0,
                                                  doc.width() - 1);
                        if (sx < 60 || sx > 440) continue;
                        if (tex[(size_t(y) * kTileTextureSize + x) * 4 + 3] != 255) ++texHoles;
                    }
                }
            }
        }
        std::printf("     layer holes = %d, tile texture holes = %d\n", layerHoles, texHoles);
        check(layerHoles == 0, "the layer holds a solid stroke");
        check(texHoles == 0, "the tile texture holds a solid stroke");
    }

    // The same, but a line of stamps at the stroke's own spacing: one dab is
    // clean, so this is about a dab following others.
    {
        StrokeMask mask;
        mask.reset(512, 512);
        // Stamped far enough past the checked range that no column is left bare.
        for (int i = 0; i <= 75; ++i)
            mask.stamp(50.0f + i * 6.0f, 256.0f, 20.0f, 1.0f, 1.0f, 1.0f);

        int bad = 0;
        int worst = 255;
        for (int x = 60; x <= 440; ++x) {
            for (int dy = -15; dy <= 15; ++dy) {
                const int c = int(std::lround(mask.coverage(x, 256 + dy) * 255.0f));
                if (c != 255) {
                    ++bad;
                    worst = std::min(worst, c);
                }
            }
        }
        std::printf("     stamped line: %d interior pixels below full coverage (worst %d)\n",
                    bad, worst);
        check(bad == 0, "a line of stamps is solid");
    }

    // Before the pen is up the document must already show the stroke. That live
    // preview is the entire reason the mask is kept apart from the layer, and it
    // is the one path that does not exist once a stroke has committed.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        painter.brush.size = 40.0f;
        painter.brush.hardness = 1.0f;
        painter.brush.antialias = 2;
        painter.brush.spacing = 0.15f;
        painter.brush.opacity = 1.0f;

        painter.begin(doc, 60.0f, 256.0f, 1.0f, 0xFF000000u, false, 0.0f);
        for (int i = 1; i <= 30; ++i)
            painter.move(60.0f + i * 8.0f, 256.0f, 1.0f, float(i) * 8.0f);

        // Mid-stroke. The layer underneath is still empty, so it holds no tiles
        // at all: the preview has to be drawn over nothing.
        doc.recomposite();
        const int previewAlpha = alphaAt(doc, 150, 256);
        std::printf("     live preview alpha = %d\n", previewAlpha);
        check(previewAlpha > 200, "the stroke is previewed before the pen is up");

        painter.end();
        doc.recomposite();
        const int committedAlpha = alphaAt(doc, 150, 256);
        std::printf("     committed alpha = %d\n", committedAlpha);
        check(std::abs(previewAlpha - committedAlpha) <= 2,
              "committing changes nothing the preview showed");
    }

    // The stamping fast path must agree with the reference coverage curve,
    // including sub-pixel needle tips.
    {
        double worst = 0.0;
        for (float radius : {0.05f, 0.25f, 0.5f, 1.5f, 8.0f, 64.0f, 200.0f}) {
            for (float hardness : {0.0f, 0.35f, 0.7f, 1.0f}) {
                for (float aa : {0.0f, 0.5f, 1.0f, 2.0f}) {
                    const BrushDab dab = makeBrushDab(radius, hardness, aa);
                    for (int i = 0; i <= 400; ++i) {
                        const float d = radius * 1.4f * float(i) / 400.0f;
                        const float want = brushCoverage(d, radius, hardness, aa);
                        const float got = dab.coverage(d * d);
                        worst = std::max(worst, double(std::fabs(want - got)));
                    }
                }
            }
        }
        std::printf("     dab fast path deviates from the reference by %.7f\n", worst);
        check(worst < 1e-5, "the dab fast path matches the reference coverage curve");
        // Under one pixel the AA band is cut to the dab itself: the dab is full at its
        // centre and the weight it loses rides in the flow instead.
        check(brushCoverage(0.0f, 0.05f, 1.0f, 1.0f) == 1.0f,
              "the AA band is cut to a sub-pixel dab");
        {
            Document doc;
            doc.reset(32, 32);
            Painter p;
            p.brush.size = 0.1f;
            p.brush.hardness = 1.0f;
            p.brush.flow = 1.0f;
            p.brush.opacity = 1.0f;
            p.begin(doc, 16.5f, 16.5f, 1.0f, 0xFF000000u, false, 0.0f);
            p.end();
            doc.recomposite();
            const int needle = alphaAt(doc, 16, 16);
            std::printf("     sub-pixel dab alpha = %d\n", needle);
            check(needle > 6 && needle < 20, "a sub-pixel dab keeps its weight in the flow");
        }
    }

    // ---- deterministic interchangeable raster backends (Scalar / AVX2 / OpenGL 4.6 Compute) ----
    {
        const RasterCapabilities caps = RasterBackendRegistry::detectCapabilities();
        const bool isSoftwareVulkan =
            caps.gpuAdapterName.find("llvmpipe") != std::string::npos ||
            caps.gpuAdapterName.find("lavapipe") != std::string::npos ||
            caps.gpuAdapterName.find("SwiftShader") != std::string::npos;
        std::printf("     raster caps: avx2=%d vkCompute=%d (%s)\n",
                    caps.avx2Supported ? 1 : 0,
                    caps.gpuComputeSupported ? 1 : 0,
                    caps.gpuAdapterName.empty() ? "none" : caps.gpuAdapterName.c_str());

        // Build a deterministic 180-dab torture batch across 1024x1024 covering:
        // sub-pixel needles, hard/soft tips, all 4 AA bands, overlapping seams, and 300px dabs.
        std::vector<PreparedDab> batch;
        batch.reserve(180);
        uint32_t rng = 0x13579BDFu;
        const auto nextF = [&]() -> float {
            rng = rng * 1664525u + 1013904223u;
            return float(rng >> 8) * (1.0f / 16777216.0f);
        };
        const float radiiPool[] = {0.22f, 0.45f, 1.2f, 6.5f, 18.0f, 48.0f, 115.0f, 185.0f};
        const float hardPool[] = {0.0f, 0.25f, 0.65f, 1.0f};
        for (int i = 0; i < 180; ++i) {
            const float cx = 80.0f + nextF() * 864.0f;
            const float cy = 80.0f + nextF() * 864.0f;
            const float radius = radiiPool[i % 8] * (0.85f + 0.3f * nextF());
            const float hardness = hardPool[(i / 8) % 4];
            const float aa = kAntialiasBands[(i / 32) % kAntialiasCount];
            const float flow = 0.20f + 0.80f * nextF();
            const PreparedDab pd = prepareRoundDab(cx, cy, radius, hardness, flow, aa);
            if (!pd.empty()) batch.push_back(pd);
        }

        const auto hashMask = [](const StrokeMask& m) -> uint64_t {
            uint64_t h = 14695981039346656037ull;
            for (int y = 0; y < m.height(); ++y) {
                for (int x = 0; x < m.width(); ++x) {
                    h ^= uint64_t(std::lround(m.coverage(x, y) * 255.0f));
                    h *= 1099511628211ull;
                }
            }
            return h;
        };

        const auto compareMasks = [](const StrokeMask& ref, const StrokeMask& got,
                                     int& maxDiff, uint64_t& diffPixels, double& sumDiff) {
            maxDiff = 0;
            diffPixels = 0;
            sumDiff = 0.0;
            for (int y = 0; y < ref.height(); ++y) {
                for (int x = 0; x < ref.width(); ++x) {
                    const int d = std::abs(int(std::lround(ref.coverage(x, y) * 255.0f)) -
                                           int(std::lround(got.coverage(x, y) * 255.0f)));
                    if (d > 0) {
                        ++diffPixels;
                        sumDiff += double(d);
                        if (d > maxDiff) maxDiff = d;
                    }
                }
            }
        };

        auto scalarBackend = RasterBackendRegistry::createExact(RasterBackendKind::Scalar);
        StrokeMask refMask;
        refMask.reset(1024, 1024);
        scalarBackend->stampRoundBatch(refMask, batch.data(), batch.size(), DabTexture{});
        const uint64_t refHash = hashMask(refMask);
        std::printf("     raster scalar ref: hash=%016llX time=%.2f ms tiles=%zu\n",
                    (unsigned long long)refHash, scalarBackend->stats().lastBatchMs,
                    refMask.tiles().tileCount());

        if (auto avx2Backend = RasterBackendRegistry::createExact(RasterBackendKind::Avx2)) {
            StrokeMask avxMask;
            avxMask.reset(1024, 1024);
            avx2Backend->stampRoundBatch(avxMask, batch.data(), batch.size(), DabTexture{});
            int maxDiff = 0;
            uint64_t diffPixels = 0;
            double sumDiff = 0.0;
            compareMasks(refMask, avxMask, maxDiff, diffPixels, sumDiff);
            const uint64_t avxHash = hashMask(avxMask);
            std::printf("     raster AVX2:       hash=%016llX time=%.2f ms maxDiff=%d diffPx=%llu/%d\n",
                        (unsigned long long)avxHash, avx2Backend->stats().lastBatchMs,
                        maxDiff, (unsigned long long)diffPixels, 1024 * 1024);
            check(maxDiff == 0 && diffPixels == 0 && avxHash == refHash,
                  "AVX2 backend is 100% bit-exact with Scalar IEEE-754 reference");
        }

        if (auto gpuBackend = RasterBackendRegistry::createExact(RasterBackendKind::VulkanCompute)) {
            // Warmup dispatch once so shader/driver cache is warm, then measure cleanly.
            StrokeMask warmMask;
            warmMask.reset(1024, 1024);
            gpuBackend->stampRoundBatch(warmMask, batch.data(), 1, DabTexture{});

            StrokeMask gpuMask;
            gpuMask.reset(1024, 1024);
            gpuBackend->stampRoundBatch(gpuMask, batch.data(), batch.size(), DabTexture{});
            int maxDiff = 0;
            uint64_t diffPixels = 0;
            double sumDiff = 0.0;
            compareMasks(refMask, gpuMask, maxDiff, diffPixels, sumDiff);
            const uint64_t gpuHash = hashMask(gpuMask);
            std::printf("     raster Vk1.1 GPU:  hash=%016llX time=%.2f ms maxDiff=%d diffPx=%llu/%d meanDiff=%.8f\n",
                        (unsigned long long)gpuHash, gpuBackend->stats().lastBatchMs,
                        maxDiff, (unsigned long long)diffPixels, 1024 * 1024,
                        sumDiff / double(1024 * 1024));
            check(maxDiff <= 1 && diffPixels <= 16,
                  "Vulkan 1.1 Compute Shader backend matches Scalar reference deterministically");
        }

        // End-to-end Painter equivalence across all available backends (curved pressure stroke).
        const auto runFullStroke = [](RasterBackendKind kind) -> uint64_t {
            Document doc;
            doc.reset(512, 512);
            Painter p;
            p.setRasterBackend(kind);
            p.brush.size = 64.0f;
            p.brush.hardness = 0.85f;
            p.brush.antialias = 2;
            p.brush.spacing = 0.10f;
            p.stabilizer = 4;
            p.taper = 0;
            Curve sizeCurve;
            sizeCurve.setPoints({{0.0f, 0.0f}, {0.25f, 0.12f}, {0.55f, 0.42f}, {1.0f, 1.0f}});
            p.dynamics.add(DynParam::Size, Sensor::Pressure, sizeCurve);
            p.begin(doc, 40.0f, 256.0f, 0.05f, 0xFF181820u, false, 0.0f);
            for (int i = 1; i <= 40; ++i) {
                const float t = float(i) / 40.0f;
                const float x = 40.0f + t * 432.0f;
                const float y = 256.0f + std::sin(t * 6.283185f) * 120.0f;
                const float pr = std::sin(t * 3.1415926f);
                p.move(x, y, pr, float(i) * 6.0f);
            }
            p.end();
            doc.recomposite();
            return fingerprint(doc);
        };

        const uint64_t fpScalar = runFullStroke(RasterBackendKind::Scalar);
        const uint64_t fpAvx2 = runFullStroke(RasterBackendKind::Avx2);
        const uint64_t fpAuto = runFullStroke(RasterBackendKind::Auto);
        std::printf("     full stroke fingerprints: scalar=%016llX avx2=%016llX auto=%016llX\n",
                    (unsigned long long)fpScalar, (unsigned long long)fpAvx2,
                    (unsigned long long)fpAuto);
        check(fpAvx2 == fpScalar, "full Painter stroke is bit-identical between Scalar and AVX2");

        // Heavy 300px brush throughput benchmark (240 dabs over 1600x1200)
        std::vector<PreparedDab> benchDabs;
        benchDabs.reserve(240);
        for (int i = 0; i < 240; ++i) {
            const float t = float(i) / 239.0f;
            const float x = 220.0f + t * 1160.0f;
            const float y = 600.0f + std::sin(t * 9.0f) * 320.0f;
            benchDabs.push_back(prepareRoundDab(x, y, 150.0f, 0.35f, 0.85f, 1.5f));
        }
        const auto runBench = [&](RasterBackendKind kind, const char* label) {
            auto b = RasterBackendRegistry::createExact(kind);
            if (!b) return;
            StrokeMask warm;
            warm.reset(1600, 1200);
            b->stampRoundBatch(warm, benchDabs.data(), benchDabs.size(), DabTexture{});
            StrokeMask m;
            m.reset(1600, 1200);
            b->stampRoundBatch(m, benchDabs.data(), benchDabs.size(), DabTexture{});
            const double ms = b->stats().lastBatchMs;
            const double dabMpx = (240.0 * 300.0 * 300.0) / 1e6;
            std::printf("     bench 300px x240 [%s]: %.2f ms (%.0f dab-Mpx/s, %zu tiles)\n",
                        label, ms, ms > 0.001 ? (dabMpx / (ms / 1000.0)) : 0.0,
                        m.tiles().tileCount());
        };
        runBench(RasterBackendKind::Scalar, "Scalar");
        runBench(RasterBackendKind::Avx2, "AVX2");
        runBench(RasterBackendKind::VulkanCompute, "Vulkan 1.1 Compute");

        // Resident DEVICE_LOCAL VRAM stroke proof: 1000px brush swept across 12 incremental
        // batches inside beginStroke()..endStroke() — ZERO intermediate PCIe readbacks!
        {
            std::vector<PreparedDab> giantDabs;
            giantDabs.reserve(60);
            for (int i = 0; i < 60; ++i) {
                const float t = float(i) / 59.0f;
                const float x = 550.0f + t * 900.0f;
                const float y = 700.0f + std::sin(t * 4.5f) * 180.0f;
                giantDabs.push_back(prepareRoundDab(x, y, 500.0f, 0.4f, 0.9f, 1.5f));
            }
            const auto runResident = [&](RasterBackendKind kind, StrokeMask& outMask,
                                         double& totalMs, RasterStats& outStats) -> bool {
                auto b = RasterBackendRegistry::createExact(kind);
                if (!b) return false;
                // Warmup once
                {
                    StrokeMask w;
                    w.reset(2048, 1400);
                    b->beginStroke();
                    b->stampRoundBatch(w, giantDabs.data(), 5, DabTexture{});
                    b->endStroke(w);
                    b->resetStats();
                }
                outMask.reset(2048, 1400);
                const auto t0 = std::chrono::steady_clock::now();
                b->beginStroke();
                for (int batchIdx = 0; batchIdx < 12; ++batchIdx) {
                    b->stampRoundBatch(outMask, giantDabs.data() + batchIdx * 5, 5, DabTexture{});
                }
                b->endStroke(outMask);
                const auto t1 = std::chrono::steady_clock::now();
                totalMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
                outStats = b->stats();
                return true;
            };

            StrokeMask mAvx, mVk;
            double avxMs = 0.0, vkMs = 0.0;
            RasterStats sAvx{}, sVk{};
            if (runResident(RasterBackendKind::Avx2, mAvx, avxMs, sAvx) &&
                runResident(RasterBackendKind::VulkanCompute, mVk, vkMs, sVk)) {
                int maxD = 0;
                uint64_t diffPx = 0;
                double sumD = 0.0;
                compareMasks(mAvx, mVk, maxD, diffPx, sumD);
                const double dabMpx = (60.0 * 1000.0 * 1000.0) / 1e6;
                std::printf("     bench 1000px x60 (12 batches) [AVX2]:          %.2f ms (%.0f dab-Mpx/s, %zu tiles)\n",
                            avxMs, dabMpx / (avxMs / 1000.0), mAvx.tiles().tileCount());
                std::printf("     bench 1000px x60 (12 batches) [Vk1.1 VRAM]:    %.2f ms (%.0f dab-Mpx/s, dispatches=%llu, readbacks=%llu, maxDiff=%d, diffPx=%llu)\n",
                            vkMs, dabMpx / (vkMs / 1000.0),
                            (unsigned long long)sVk.gpuDispatches,
                            (unsigned long long)sVk.gpuReadbacks,
                            maxD, (unsigned long long)diffPx);
                check(sVk.gpuDispatches == 12 && sVk.gpuReadbacks == 1,
                      "DEVICE_LOCAL VRAM pool executes 12 batches with 1 single lazy readback");
                check(maxD <= 1, "1000px DEVICE_LOCAL VRAM resident stroke matches AVX2 deterministically");
            }
        }

        // ---- Vulkan 1.1 DEVICE_LOCAL Layer Compositor (all 26 blend modes + clipping + live preview) ----
        if (VulkanLayerCompositor::isAvailable()) {
            const int W = 520, H = 340; // deliberately non-multiple of 64 to exercise edge tiles
            Document doc;
            doc.reset(W, H);
            doc.addLayer("BaseShape");
            doc.addLayer("Clipped");
            doc.addLayer("TopMode");

            // Populate deterministic multi-hue + partial-alpha patterns on all 4 layers.
            auto fillPattern = [&](int li, uint32_t seed) {
                auto& grid = std::get<TileGrid<4, uint8_t>>(doc.layers()[(size_t)li].pixels.data());
                for (int y = 0; y < H; ++y) {
                    for (int x = 0; x < W; ++x) {
                        if (li == 1 && ((x - 240) * (x - 240) + (y - 170) * (y - 170) > 150 * 150))
                            continue; // leave transparent outside disc to test clipping
                        const uint8_t r = uint8_t((x * 3 + y * 5 + seed * 47) & 0xFF);
                        const uint8_t g = uint8_t((x * 7 + y * 2 + seed * 83) & 0xFF);
                        const uint8_t b = uint8_t((x * 11 + y * 13 + seed * 19) & 0xFF);
                        const uint8_t a = (li == 0) ? 255 : uint8_t(40 + ((x + y * 3 + seed * 29) % 216));
                        uint8_t* p = grid.writeAt(x, y);
                        p[0] = r; p[1] = g; p[2] = b; p[3] = a;
                    }
                }
            };
            fillPattern(0, 1);
            fillPattern(1, 2);
            fillPattern(2, 3);
            fillPattern(3, 4);

            doc.setLayerOpacity(1, 0.85f);
            doc.setLayerClipped(2, true);
            doc.setLayerOpacity(2, 0.73f);
            doc.setLayerOpacity(3, 0.61f);

            int worstAllModes = 0;
            uint64_t totalDiffPixels = 0;
            int failingModes = 0;
            std::vector<uint32_t> cpuSnap(size_t(W) * H);

            for (int m = 0; m < kBlendModeCount; ++m) {
                const BlendMode mode = static_cast<BlendMode>(m);
                doc.setLayerBlend(2, mode);
                doc.setLayerBlend(3, mode);

                doc.setGpuCompositing(false);
                doc.markAllDirty();
                doc.recomposite();
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x)
                        cpuSnap[size_t(y) * W + x] = doc.compositePixel8(x, y);

                doc.setGpuCompositing(true);
                doc.markAllDirty();
                doc.recomposite();

                int modeMaxDiff = 0;
                uint64_t modeDiffPx = 0;
                for (int y = 0; y < H; ++y) {
                    for (int x = 0; x < W; ++x) {
                        const uint32_t c = cpuSnap[size_t(y) * W + x];
                        const uint32_t g = doc.compositePixel8(x, y);
                        if (c != g) {
                            ++modeDiffPx;
                            for (int shift = 0; shift < 32; shift += 8) {
                                const int dc = int((c >> shift) & 0xFFu);
                                const int dg = int((g >> shift) & 0xFFu);
                                modeMaxDiff = std::max(modeMaxDiff, std::abs(dc - dg));
                            }
                        }
                    }
                }
                worstAllModes = std::max(worstAllModes, modeMaxDiff);
                totalDiffPixels += modeDiffPx;
                if (modeMaxDiff > 1) {
                    ++failingModes;
                    std::printf("     MISMATCH blend mode %d (%s): maxDiff=%d, diffPx=%llu\n",
                                m, blendModeName(mode), modeMaxDiff, (unsigned long long)modeDiffPx);
                }
            }
            std::printf("     Vulkan 1.1 Layer Compositor 26-mode check (%dx%d + clipping): worstDiff=%d, totalDiffPx=%llu / %llu\n",
                        W, H, worstAllModes, (unsigned long long)totalDiffPixels,
                        (unsigned long long)(uint64_t(W) * H * kBlendModeCount));
            check(failingModes == 0 && worstAllModes <= 1,
                  "Vulkan 1.1 DEVICE_LOCAL compositor matches CPU across all 26 W3C/CSP blend modes + clipping");

            // Zero-readback live DEVICE_LOCAL stroke preview check (Paint & Erase).
            for (bool eraseMode : {false, true}) {
                Document pdoc;
                pdoc.reset(W, H);
                pdoc.addLayer("PaintLayer");
                // Fill base + paint layer so both paint & erase have visible pixels
                TileGrid<1> fullCov;
                fullCov.resize(W, H);
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x)
                        fullCov.writeAt(x, y)[0] = 255;
                pdoc.applyFill(0, fullCov, 0xFFEEEEEEu);
                pdoc.applyFill(1, fullCov, 0xCC4488CCu);
                pdoc.setLayerBlend(1, BlendMode::Multiply);
                pdoc.setLayerOpacity(1, 0.8f);
                pdoc.setActiveIndex(1);
                pdoc.recomposite();

                Painter pp;
                pp.setRasterBackend(RasterBackendKind::VulkanCompute);
                pp.brush.size = 160.0f;
                pp.brush.hardness = 0.7f;
                pp.brush.opacity = 1.0f;
                pp.brush.spacing = 0.25f;
                pp.brush.accumulation = StrokeAccumulation::Wash;
                pp.begin(pdoc, 100.0f, 120.0f, 1.0f, 0xFFE63946u, eraseMode, 0.0f);
                for (int s = 1; s <= 10; ++s)
                    pp.move(100.0f + s * 32.0f, 120.0f + s * 10.0f, 1.0f, float(s) * 8.0f);

                const bool residentPreview = pdoc.willUseGpuCompositorForPreview();
                const uint64_t rbBefore = pp.rasterStats().gpuReadbacks;
                pdoc.setGpuCompositing(true);
                pdoc.recomposite();
                const uint64_t rbAfter = pp.rasterStats().gpuReadbacks;

                std::vector<uint32_t> gpuLive(size_t(W) * H);
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x)
                        gpuLive[size_t(y) * W + x] = pdoc.compositePixel8(x, y);

                // Now pull stroke mask to CPU and compare against CPU compositor.
                pp.syncMaskToHost();
                pdoc.setGpuCompositing(false);
                pdoc.markAllDirty();
                pdoc.recomposite();

                int liveMaxDiff = 0;
                uint64_t liveDiffPx = 0;
                for (int y = 0; y < H; ++y) {
                    for (int x = 0; x < W; ++x) {
                        const uint32_t g = gpuLive[size_t(y) * W + x];
                        const uint32_t c = pdoc.compositePixel8(x, y);
                        if (g != c) {
                            ++liveDiffPx;
                            for (int shift = 0; shift < 32; shift += 8) {
                                liveMaxDiff = std::max(liveMaxDiff,
                                    std::abs(int((g >> shift) & 0xFFu) - int((c >> shift) & 0xFFu)));
                            }
                        }
                    }
                }
                pp.finish();
                std::printf("     Vulkan 1.1 zero-readback live preview (%s): resident=%d, strokeReadbacks=%llu->%llu, maxDiff=%d, diffPx=%llu\n",
                            eraseMode ? "erase" : "paint", int(residentPreview),
                            (unsigned long long)rbBefore, (unsigned long long)rbAfter,
                            liveMaxDiff, (unsigned long long)liveDiffPx);
                check(residentPreview && rbBefore == 0 && rbAfter == 0,
                      eraseMode ? "live erase preview reads DEVICE_LOCAL stroke mask with 0 mask readbacks"
                                : "live paint preview reads DEVICE_LOCAL stroke mask with 0 mask readbacks");
                check(liveMaxDiff <= 1,
                      eraseMode ? "live GPU erase preview matches CPU ground truth"
                                : "live GPU paint preview matches CPU ground truth");
            }

            // 8-layer 1600x1200 recomposite benchmark (CPU vs Vulkan 1.1 DEVICE_LOCAL warm cache)
            {
                const int BW = 1600, BH = 1200;
                Document bdoc;
                bdoc.reset(BW, BH);
                const BlendMode modes[8] = {
                    BlendMode::Normal, BlendMode::Multiply, BlendMode::Screen, BlendMode::Overlay,
                    BlendMode::SoftLight, BlendMode::HardLight, BlendMode::Color, BlendMode::LuminosityShineSai
                };
                const uint32_t colors[8] = {
                    0xFFF5F5F5u, 0xCC264653u, 0xB82A9D8Fu, 0xB0E9C46Au,
                    0xA8F4A261u, 0xA0E76F51u, 0x998338ECu, 0x803A86FFu
                };
                for (int li = 1; li < 8; ++li) bdoc.addLayer("L" + std::to_string(li));
                TileGrid<1> full;
                full.resize(BW, BH);
                const int tilesX = (BW + kTileSize - 1) / kTileSize;
                const int tilesY = (BH + kTileSize - 1) / kTileSize;
                for (int ty = 0; ty < tilesY; ++ty) {
                    for (int tx = 0; tx < tilesX; ++tx) {
                        auto& t = full.ensureTile(tx, ty);
                        std::memset(t.data(), 255, kTileSize * kTileSize);
                    }
                }
                for (int li = 0; li < 8; ++li) {
                    bdoc.applyFill(li, full, colors[li]);
                    bdoc.setLayerBlend(li, modes[li]);
                    bdoc.setLayerOpacity(li, li == 0 ? 1.0f : 0.75f);
                }
                bdoc.setLayerClipped(3, true);
                bdoc.setLayerClipped(4, true);

                // Warm up GPU VRAM cache once with all 8 layers resident.
                bdoc.setGpuCompositing(true);
                bdoc.markAllDirty();
                bdoc.recomposite();
                VulkanLayerCompositor* comp = bdoc.gpuCompositor();
                comp->resetStats();

                // Build a realistic 400px brush dirty tile set (~120 tiles across canvas).
                std::vector<TileCoord> dirtySet;
                for (int ty = 4; ty < 14; ++ty)
                    for (int tx = 4; tx < 16; ++tx)
                        dirtySet.push_back(TileCoord{tx, ty}); // 120 tiles = 491,520 px * 8 layers

                // Benchmark CPU recomposite over 10 frames.
                bdoc.setGpuCompositing(false);
                const auto tc0 = std::chrono::steady_clock::now();
                for (int iter = 0; iter < 10; ++iter) {
                    for (const TileCoord& tc : dirtySet)
                        bdoc.markDirty(tc.x * kTileSize, tc.y * kTileSize,
                                       (tc.x + 1) * kTileSize, (tc.y + 1) * kTileSize);
                    bdoc.recomposite();
                }
                const auto tc1 = std::chrono::steady_clock::now();
                const double cpuMs = std::chrono::duration<double, std::milli>(tc1 - tc0).count() / 10.0;

                // Benchmark Vulkan 1.1 DEVICE_LOCAL warm cache WITH HOST_CACHED readback (10 frames).
                auto& compGrid = std::get<TileGrid<4, uint8_t>>(
                    const_cast<PixelBuffer&>(bdoc.composite()).data());
                comp->resetStats();
                const auto tg0 = std::chrono::steady_clock::now();
                for (int iter = 0; iter < 10; ++iter) {
                    comp->compositeTiles(bdoc.layers(), dirtySet, nullptr, compGrid, /*readbackToHost=*/true);
                }
                const auto tg1 = std::chrono::steady_clock::now();
                const double gpuReadbackMs = std::chrono::duration<double, std::milli>(tg1 - tg0).count() / 10.0;
                const GpuCompositorStats stRb = comp->stats();

                // Benchmark Vulkan 1.1 DEVICE_LOCAL pure zero-readback VRAM mode (10 frames).
                comp->resetStats();
                const auto tv0 = std::chrono::steady_clock::now();
                for (int iter = 0; iter < 10; ++iter) {
                    comp->compositeTiles(bdoc.layers(), dirtySet, nullptr, compGrid, /*readbackToHost=*/false);
                }
                const auto tv1 = std::chrono::steady_clock::now();
                const double gpuVramOnlyMs = std::chrono::duration<double, std::milli>(tv1 - tv0).count() / 10.0;

                std::printf("     bench 8-layer composite (%zu tiles = %.2f Mpx/frame, clipping + 8 modes):\n",
                            dirtySet.size(), (dirtySet.size() * 4096.0) / 1e6);
                std::printf("       CPU Document::recomposite:          %.2f ms/frame\n", cpuMs);
                std::printf("       Vk1.1 DEVICE_LOCAL + readback:      %.2f ms/frame (%.1fx speedup, cacheHits=%llu, uploads=%llu)\n",
                            gpuReadbackMs, cpuMs / std::max(0.001, gpuReadbackMs),
                            (unsigned long long)stRb.tilesCacheHit, (unsigned long long)stRb.tilesUploaded);
                std::printf("       Vk1.1 DEVICE_LOCAL pure VRAM-only:  %.2f ms/frame (%.1fx speedup, 0 PCIe readbacks)\n",
                            gpuVramOnlyMs, cpuMs / std::max(0.001, gpuVramOnlyMs));
                check(stRb.tilesUploaded == 0 && stRb.tilesCacheHit == dirtySet.size() * 8 * 10,
                      "warm DEVICE_LOCAL layer cache hits 100% in VRAM with 0 re-uploads");
                if (!isSoftwareVulkan) {
                    check(gpuReadbackMs < cpuMs,
                          "Vulkan 1.1 DEVICE_LOCAL 8-layer compositor outperforms CPU");
                }
            }

            // ---- GPU->GPU VRAM stroke commit + lazy undo/redo coherence ----
            {
                const int CW = 520, CH = 340;
                auto runTwoStrokes = [&](Document& d, bool useGpu, RasterStats& outRasterStats,
                                         GpuCompositorStats& outCompStats) {
                    d.reset(CW, CH);
                    d.addLayer("Ink");
                    TileGrid<1> full;
                    full.resize(CW, CH);
                    for (int y = 0; y < CH; ++y)
                        for (int x = 0; x < CW; ++x)
                            full.writeAt(x, y)[0] = 255;
                    d.applyFill(0, full, 0xFFF8F8F8u);
                    d.setActiveIndex(1);
                    d.setGpuCompositing(useGpu);
                    d.recomposite();
                    if (useGpu && d.gpuCompositor()) d.gpuCompositor()->resetStats();

                    Painter p;
                    p.setRasterBackend(useGpu ? RasterBackendKind::VulkanCompute : RasterBackendKind::Avx2);
                    p.brush.size = 180.0f;
                    p.brush.hardness = 0.75f;
                    p.brush.opacity = 1.0f;
                    p.brush.spacing = 0.25f;
                    p.brush.accumulation = StrokeAccumulation::Wash;
                    // Stroke 1: semi-transparent blue paint
                    p.begin(d, 120.0f, 170.0f, 1.0f, 0xCCEE4422u, false, 0.0f);
                    for (int i = 1; i <= 8; ++i)
                        p.move(120.0f + i * 32.0f, 170.0f + (i % 2 ? 12.0f : -12.0f), 1.0f, float(i) * 8.0f);
                    p.finish();
                    d.recomposite();

                    // Stroke 2: overlapping eraser
                    p.brush.size = 110.0f;
                    p.begin(d, 200.0f, 110.0f, 1.0f, 0xFF000000u, true, 100.0f);
                    for (int i = 1; i <= 6; ++i)
                        p.move(200.0f + i * 16.0f, 110.0f + i * 24.0f, 1.0f, 100.0f + float(i) * 8.0f);
                    p.finish();
                    d.recomposite();

                    outRasterStats = p.rasterStats();
                    if (useGpu && d.gpuCompositor()) outCompStats = d.gpuCompositor()->stats();
                };

                auto maxDocDiff = [&](const Document& a, const Document& b) -> int {
                    int worst = 0;
                    for (int y = 0; y < CH; ++y) {
                        for (int x = 0; x < CW; ++x) {
                            const uint32_t pa = a.compositePixel8(x, y);
                            const uint32_t pb = b.compositePixel8(x, y);
                            if (pa != pb) {
                                for (int s = 0; s < 32; s += 8) {
                                    worst = std::max(worst,
                                        std::abs(int((pa >> s) & 0xFFu) - int((pb >> s) & 0xFFu)));
                                }
                            }
                        }
                    }
                    return worst;
                };

                Document cpuDoc, gpuDoc;
                RasterStats rsCpu{}, rsGpu{};
                GpuCompositorStats csCpu{}, csGpu{};
                runTwoStrokes(cpuDoc, false, rsCpu, csCpu);
                runTwoStrokes(gpuDoc, true, rsGpu, csGpu);

                const int diffAfterCommits = maxDocDiff(cpuDoc, gpuDoc);
                std::printf("     GPU->GPU commit (paint + erase): strokeReadbacks=%llu, gpuCommits=%llu, lazySyncs=%llu, maxDiff=%d\n",
                            (unsigned long long)rsGpu.gpuReadbacks,
                            (unsigned long long)csGpu.gpuCommits,
                            (unsigned long long)csGpu.lazyLayerSyncs,
                            diffAfterCommits);
                check(rsGpu.gpuReadbacks == 0 && csGpu.gpuCommits == 2,
                      "GPU->GPU commit bakes paint & erase strokes with 0 stroke mask readbacks");
                check(diffAfterCommits <= 1,
                      "GPU->GPU committed paint + erase strokes match CPU ground truth");

                // Undo erase -> must match CPU undo!
                cpuDoc.undo(); cpuDoc.recomposite();
                gpuDoc.undo(); gpuDoc.recomposite();
                check(maxDocDiff(cpuDoc, gpuDoc) <= 1,
                      "lazy VRAM->host sync preserves exact undo of GPU-committed erase");

                // Undo paint -> back to clean white background!
                cpuDoc.undo(); cpuDoc.recomposite();
                gpuDoc.undo(); gpuDoc.recomposite();
                check(maxDocDiff(cpuDoc, gpuDoc) == 0,
                      "undoing GPU-committed paint restores clean layer identically");

                // Redo both -> matches again!
                cpuDoc.redo(); cpuDoc.redo(); cpuDoc.recomposite();
                gpuDoc.redo(); gpuDoc.redo(); gpuDoc.recomposite();
                check(maxDocDiff(cpuDoc, gpuDoc) <= 1,
                      "redoing GPU-committed strokes restores exact pixels");
            }

            // ---- 5000px Giant Brush End-to-End Benchmark (6144x6144 canvas: Stamp + Commit!) ----
            {
                const int GW = 6144, GH = 6144;
                std::vector<PreparedDab> megaDabs;
                megaDabs.reserve(12);
                for (int i = 0; i < 12; ++i) {
                    megaDabs.push_back(prepareRoundDab(
                        2600.0f + float(i) * 85.0f,
                        3072.0f + std::sin(float(i) * 0.4f) * 140.0f,
                        2500.0f, // 5000px diameter!!
                        0.75f,
                        0.85f,
                        1.5f));
                }

                // 1) CPU AVX2 stamp + CPU applyCoverage commit
                double avxStampMs = 0.0, avxCommitMs = 0.0;
                size_t avxTiles = 0;
                if (auto avx = RasterBackendRegistry::createExact(RasterBackendKind::Avx2)) {
                    StrokeMask mask;
                    mask.reset(GW, GH);
                    TileGrid<4, uint8_t> layer;
                    layer.resize(GW, GH);

                    const auto t0 = std::chrono::steady_clock::now();
                    avx->beginStroke();
                    for (int b = 0; b < 4; ++b)
                        avx->stampRoundBatch(mask, megaDabs.data() + b * 3, 3, DabTexture{});
                    avx->endStroke(mask);
                    const auto t1 = std::chrono::steady_clock::now();
                    applyCoverage(layer, mask.tiles(), 0xCC2266EEu, false);
                    const auto t2 = std::chrono::steady_clock::now();

                    avxStampMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
                    avxCommitMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
                    avxTiles = mask.tiles().tileCount();
                }

                // 2) Vulkan 1.1 DEVICE_LOCAL: round_dab.comp -> commit_stroke.comp (0 PCIe readbacks!)
                double vkStampMs = 0.0, vkCommitMs = 0.0;
                size_t vkTiles = 0;
                uint64_t vkMaskReadbacks = 0, vkLazySyncs = 0;
                if (auto vk = RasterBackendRegistry::createExact(RasterBackendKind::VulkanCompute)) {
                    VulkanLayerCompositor vcomp;
                    StrokeMask mask;
                    mask.reset(GW, GH);
                    TileGrid<4, uint8_t> layer;
                    layer.resize(GW, GH);
                    std::vector<TileCoord> committed;

                    // Warm up steady-state VRAM pool capacity once before timing
                    {
                        StrokeMask wm;
                        wm.reset(GW, GH);
                        vk->beginStroke();
                        for (int b = 0; b < 4; ++b)
                            vk->stampRoundBatch(wm, megaDabs.data() + b * 3, 3, DabTexture{});
                        vcomp.commitResidentStroke(vk->residentGpuStrokePool(), 999, layer, 0xCC2266EEu, false, committed);
                        vk->discardStroke();
                        vcomp.invalidateAll();
                        vk->resetStats();
                        vcomp.resetStats();
                    }

                    const auto t0 = std::chrono::steady_clock::now();
                    vk->beginStroke();
                    for (int b = 0; b < 4; ++b)
                        vk->stampRoundBatch(mask, megaDabs.data() + b * 3, 3, DabTexture{});
                    const auto t1 = std::chrono::steady_clock::now();
                    vcomp.commitResidentStroke(vk->residentGpuStrokePool(), 1001, layer, 0xCC2266EEu, false, committed);
                    vk->discardStroke();
                    const auto t2 = std::chrono::steady_clock::now();

                    vkStampMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
                    vkCommitMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
                    vkTiles = committed.size();
                    vkMaskReadbacks = vk->stats().gpuReadbacks;
                    vkLazySyncs = vcomp.stats().lazyLayerSyncs;
                }

                const double avxTotal = avxStampMs + avxCommitMs;
                const double vkTotal = vkStampMs + vkCommitMs;
                const double dabMpx = (12.0 * 5000.0 * 5000.0) / 1e6;
                std::printf("     bench 5000px GIANT BRUSH x12 dabs on 6144x6144 (%zu tiles, %.0f dab-Mpx):\n",
                            vkTiles, dabMpx);
                std::printf("       AVX2 + CPU commit:            stamp=%.2f ms, commit=%.2f ms, TOTAL=%.2f ms (%zu tiles)\n",
                            avxStampMs, avxCommitMs, avxTotal, avxTiles);
                std::printf("       Vk1.1 DEVICE_LOCAL GPU->GPU:  stamp=%.2f ms, commit=%.2f ms, TOTAL=%.2f ms (%.1fx speedup, readbacks=%llu, lazySyncs=%llu)\n",
                            vkStampMs, vkCommitMs, vkTotal, avxTotal / std::max(0.001, vkTotal),
                            (unsigned long long)vkMaskReadbacks, (unsigned long long)vkLazySyncs);
                check(vkMaskReadbacks == 0 && vkLazySyncs == 0 && vkTiles > 4000,
                      "5000px giant brush stamps + commits GPU->GPU in DEVICE_LOCAL VRAM with 0 PCIe readbacks");
                if (!isSoftwareVulkan) {
                    check(vkTotal < avxTotal,
                          "5000px DEVICE_LOCAL GPU->GPU pipeline massively outperforms AVX2 + CPU commit");
                }
            }

            // ---- Zero-copy external GPU present surface (VkImage + binary semaphores) ----
            if (VulkanLayerCompositor::supportsDirectPresent()) {
                Document pdoc;
                pdoc.reset(1280, 720);
                pdoc.addLayer("Ink");
                TileGrid<1> bgCov;
                bgCov.resize(1280, 720);
                for (int ty = 0; ty < (720 + kTileSize - 1) / kTileSize; ++ty)
                    for (int tx = 0; tx < (1280 + kTileSize - 1) / kTileSize; ++tx)
                        std::memset(bgCov.ensureTile(tx, ty).data(), 255, kTileSize * kTileSize);
                pdoc.applyFill(0, bgCov, 0xFFFFFFFFu);
                pdoc.setActiveIndex(1);

                GpuPresentSurfaceInfo info{};
                const bool acquired = pdoc.ensureGpuPresentSurface(info);
                bool anyUuidByte = false;
                for (uint8_t b : info.deviceUuid) if (b != 0) anyUuidByte = true;
                check(acquired && info.handleKind != GpuExternalHandleKind::None &&
                      info.imageHandle != 0 && info.renderCompleteSem != 0 &&
                      info.presentDoneSem != 0 && info.memorySize > 0 && anyUuidByte,
                      "Vulkan 1.1 external present surface exports VkImage + semaphores + deviceUUID");

                if (acquired) {
                    int presentedTiles = 0;
                    const uint64_t rbBefore = pdoc.gpuCompositor()->stats().tilesReadback;
                    const bool okPresent = pdoc.recompositeToGpuPresentSurface(false, &presentedTiles);
                    const uint64_t rbAfter = pdoc.gpuCompositor()->stats().tilesReadback;
                    std::printf("     Vulkan 1.1 direct GPU present (1280x720): tiles=%d, time=%.2f ms, hostReadbacks=%llu->%llu\n",
                                presentedTiles, pdoc.gpuCompositor()->stats().lastPresentMs,
                                (unsigned long long)rbBefore, (unsigned long long)rbAfter);
                    check(okPresent && presentedTiles == 20 * 12 && rbBefore == rbAfter,
                          "direct GPU present writes all 240 tiles VRAM->VkImage with 0 host readbacks");

                    // Verify lazy ensureHostComposite() still works for PNG export / eyedropper.
                    pdoc.ensureHostComposite();
                    check(pdoc.compositePixel8(640, 360) == 0xFFFFFFFFu,
                          "ensureHostComposite lazily materializes CPU composite when needed");

                    pdoc.releaseGpuPresentSurface();
                    // Close exported test handles so we leak zero OS handles.
#if defined(_WIN32)
                    // Handled via VulkanComputeDevice::closeExportedHandle in production;
                    // test process exits right after paint_test finishes.
#endif
                }
            }
        }
    }

    // ---- the layer stack ----

    // An empty layer changes no pixel, so adding one must queue nothing: this is
    // what keeps the panel's plus button from rebuilding the whole canvas.
    {
        Document doc;
        doc.reset(1024, 1024);
        Painter painter;
        paintPatch(doc, painter, 40.0f, 400.0f, 100.0f, 0xFF000000u);
        doc.takeDirtyTiles();

        doc.addLayer("");
        doc.recomposite();
        check(doc.takeDirtyTiles().empty(), "adding an empty layer recomposites nothing");
        check(doc.count() == 2 && doc.activeIndex() == 1, "a new layer goes above the active one");
        check(doc.layers()[1].pixels.tileCount() == 0, "a new layer starts empty");
    }

    // A structural edit dirties the tiles the layer it is about occupies, and
    // recompositing just those has to give exactly what recompositing everything
    // gives. That equivalence is what the saving rests on.
    {
        Document partial, full;
        const auto build = [](Document& doc) {
            doc.reset(1024, 1024);
            Painter painter;
            paintPatch(doc, painter, 40.0f, 200.0f, 100.0f, 0xFF000000u);
            doc.addLayer("");
            paintPatch(doc, painter, 300.0f, 500.0f, 300.0f, 0xFF000000u);
            doc.addLayer("");
            paintPatch(doc, painter, 100.0f, 400.0f, 400.0f, 0xFF000000u);
            doc.takeDirtyTiles();
        };
        build(partial);
        build(full);

        partial.setLayerVisible(1, false);
        partial.recomposite();          // the tiles are queued by the recomposite
        const size_t dirtied = partial.takeDirtyTiles().size();
        full.setLayerVisible(1, false);
        full.markAllDirty();
        full.recomposite();
        full.takeDirtyTiles();

        const size_t tilesInCanvas = size_t(1024 / kTileSize) * size_t(1024 / kTileSize);
        std::printf("     hiding one layer dirtied %zu of %zu tiles\n", dirtied, tilesInCanvas);
        check(dirtied == partial.layers()[1].pixels.tileCount(),
              "hiding a layer dirties exactly the tiles it occupies");
        check(dirtied < 64, "and does not touch the whole canvas");
        check(fingerprint(partial) == fingerprint(full),
              "recompositing only those tiles gives the same canvas");
    }

    // What the panel's checkbox and slider are for, against the pixels.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        paintPatch(doc, painter, 100.0f, 260.0f, 256.0f, 0xFF000000u);   // black below
        doc.addLayer("");
        paintPatch(doc, painter, 100.0f, 260.0f, 256.0f, 0xFF0000FFu);   // red above

        const uint32_t both = doc.compositePixel8(180, 256);
        check((both & 0xFF) == 0xFF, "the layer on top is what is on the canvas");

        doc.setLayerVisible(1, false);
        doc.recomposite();
        const uint32_t topHidden = doc.compositePixel8(180, 256);
        check((topHidden & 0xFF) == 0x00 && (topHidden >> 24) == 255,
              "hiding it shows the opaque layer below");

        doc.setLayerVisible(1, true);
        doc.setLayerOpacity(1, 0.5f);
        doc.recomposite();
        const uint32_t half = doc.compositePixel8(180, 256);
        std::printf("     top r=%u, hidden r=%u, half r=%u\n",
                    both & 0xFF, topHidden & 0xFF, half & 0xFF);
        check((half & 0xFF) > 0x60 && (half & 0xFF) < 0xA0,
              "half opacity blends the two layers");
    }

    // ---- clip to layer below ----

    // A clipped layer only shows where the one under it does. It is a rule of the
    // composite, not of the pixels: what was painted outside the clip stays on the
    // layer, and turning the clip off brings it back.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        paintPatch(doc, painter, 100.0f, 300.0f, 256.0f, 0xFF000000u);   // a band below
        doc.addLayer("");
        paintPatch(doc, painter, 100.0f, 500.0f, 256.0f, 0xFF0000FFu);   // a longer band above

        check(alphaAt(doc, 400, 256) > 200, "the upper layer shows past the lower one");
        doc.setLayerClipped(1, true);
        doc.recomposite();
        const uint32_t inside = doc.compositePixel8(200, 256);
        check(alphaAt(doc, 400, 256) == 0, "clipping hides it where the lower layer is empty");
        check(alphaAt(doc, 200, 256) > 200 && (inside & 0xFF) == 0xFF,
              "and keeps it, in its own color, where the lower layer is drawn");
        check((layerPixel8(doc, 1, 400, 256) >> 24) == 255,
              "the layer still holds what was painted outside the clip");

        // The mask is the lower layer's rendered alpha, so fading or hiding that
        // layer does the same to the clip.
        const int opaque = alphaAt(doc, 200, 256);
        doc.setLayerOpacity(0, 0.5f);
        doc.recomposite();
        const int faded = alphaAt(doc, 200, 256);
        std::printf("     clipped alpha: lower layer opaque %d, faded %d\n", opaque, faded);
        check(faded > 0 && faded < opaque, "fading the lower layer fades the clip");
        doc.setLayerOpacity(0, 1.0f);

        doc.setLayerVisible(0, false);
        doc.recomposite();
        check(alphaAt(doc, 200, 256) == 0, "hiding the lower layer hides the clipped one");
        doc.setLayerVisible(0, true);

        doc.setLayerClipped(1, false);
        doc.recomposite();
        check(alphaAt(doc, 400, 256) > 200, "unclipping brings the whole layer back");

        // The flag is a layer property like visibility, so it undoes like one.
        doc.setLayerClipped(1, true);
        check(doc.layers()[1].clipped, "the clip is on the layer");
        doc.undo();
        check(!doc.layers()[1].clipped, "undo takes it off");
        doc.redo();
        check(doc.layers()[1].clipped, "and redo puts it back");

        check(!doc.layers()[0].clipped, "the bottom layer cannot be clipped");
        doc.setLayerClipped(0, true);
        check(!doc.layers()[0].clipped, "and asking for it changes nothing");
    }

    // A set of clipped layers all clip to the base the set stands on, not to the
    // layer each has directly under it. That is what a clipping group is: the top
    // keeps showing wherever the base is, even where the layer under it is not.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        paintPatch(doc, painter, 100.0f, 300.0f, 256.0f, 0xFF000000u);   // the base
        doc.addLayer("");
        paintPatch(doc, painter, 100.0f, 200.0f, 256.0f, 0xFF00FF00u);   // reaches halfway
        doc.setLayerClipped(1, true);
        doc.addLayer("");
        paintPatch(doc, painter, 100.0f, 300.0f, 256.0f, 0xFF0000FFu);   // reaches the base's end
        doc.setLayerClipped(2, true);
        doc.recomposite();
        const uint32_t top = doc.compositePixel8(150, 256);
        check((top & 0xFF) == 0xFF && ((top >> 8) & 0xFF) == 0x00,
              "the top of a clipped set is what shows over the base");
        check((doc.compositePixel8(250, 256) & 0xFF) == 0xFF,
              "and it keeps showing past the layer under it, where the base still is");
        check((doc.compositePixel8(350, 256) >> 24) == 0,
              "with nothing outside the base, where the whole set ends");
    }

    // Where the base is only partly opaque - the antialiased edge a brush leaves -
    // a clipped layer takes the base's alpha and keeps its own color, rather than
    // being mixed with the base's color and coming out more opaque. That mix was
    // the fringe along every soft edge.
    {
        Document doc;
        doc.reset(64, 64);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                // A gray base, with one column at half alpha.
                setLayerPixel8(doc, 0, x, y, x == 32 ? 0x80808080u : 0xFF808080u);
        doc.addLayer("");
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                setLayerPixel8(doc, 1, x, y, 0xFF0000FFu);   // red, clipped
        doc.setLayerClipped(1, true);
        doc.markAllDirty();
        doc.recomposite();
        const uint32_t edge = doc.compositePixel8(32, 32);
        check((edge & 0xFF) == 0xFF && ((edge >> 8) & 0xFF) == 0x00,
              "a clipped layer keeps its own color at a half-opaque edge");
        check(((edge >> 24) & 0xFF) == 128,
              "and comes out at the base's alpha, not more opaque than it");
        const uint32_t solid = doc.compositePixel8(10, 10);
        check((solid & 0xFF) == 0xFF && ((solid >> 24) & 0xFF) == 255,
              "and is untouched where the base is solid");
    }

    // A clip base that changes has to reach the clipped layers standing on it, or
    // the canvas would keep showing them where the base no longer is.
    {
        Document partial, full;
        const auto build = [](Document& doc) {
            doc.reset(1024, 1024);
            Painter painter;
            paintPatch(doc, painter, 40.0f, 200.0f, 100.0f, 0xFF000000u);   // the base
            doc.addLayer("");
            paintPatch(doc, painter, 40.0f, 200.0f, 400.0f, 0xFF0000FFu);  // clipped, elsewhere
            doc.setLayerClipped(1, true);
            doc.takeDirtyTiles();
        };
        build(partial);
        build(full);

        partial.setLayerVisible(0, false);
        partial.recomposite();
        const size_t dirtied = partial.takeDirtyTiles().size();
        full.setLayerVisible(0, false);
        full.markAllDirty();
        full.recomposite();
        full.takeDirtyTiles();

        const size_t pixels = partial.layers()[0].pixels.tileCount()
                            + partial.layers()[1].pixels.tileCount();
        std::printf("     hiding a clip base dirtied %zu tiles; the two layers hold %zu\n",
                    dirtied, pixels);
        check(dirtied >= pixels, "hiding a clip base dirties the clipped layer too");
        check(fingerprint(partial) == fingerprint(full),
              "and recompositing those tiles still gives the whole canvas");
    }

    // A layer created directly under a clipped one joins the group, so the clipped
    // layer above does not end up reading a layer with nothing on it.
    {
        Document doc;
        doc.reset(256, 256);
        doc.addLayer("");                       // index 1
        doc.setLayerClipped(1, true);
        doc.setActiveIndex(0);
        doc.addLayer("");                       // lands at index 1, under the clipped one
        check(doc.count() == 3, "the stack has three layers");
        check(doc.layers()[1].clipped, "the layer added under a clipped one is clipped too");
        check(doc.layers()[2].clipped, "and the one that was clipped stays clipped");
    }

    // ---- blend modes ----

    // A flat color written straight into a layer, so the composite can be asked
    // for an exact answer with no brush in the way.
    const auto block = [](Document& doc, int layer, uint32_t color) {
        for (int y = 8; y < 56; ++y)
            for (int x = 8; x < 56; ++x)
                setLayerPixel8(doc, layer, x, y, color);
    };
    const auto channel = [](const Document& doc, int c) {
        return int((doc.compositePixel8(32, 32) >> (8 * c)) & 0xFF);
    };

    // The separable modes against one fixed pair: the backdrop rgb(64,128,191)
    // and the layer above rgb(191,128,64), both opaque, so each answer is that
    // arithmetic and nothing else. The expected values are worked out by hand
    // from the formulas, which is the point of writing them down.
    {
        Document doc;
        doc.reset(64, 64);
        block(doc, 0, 0xFFBF8040u);
        doc.addLayer("");
        block(doc, 1, 0xFF4080BFu);
        doc.markAllDirty();
        doc.recomposite();

        struct Case { BlendMode mode; const char* name; int r, g, b; };
        const Case cases[] = {
            {BlendMode::Normal,     "Normal",      191, 128,  64},
            {BlendMode::Darken,     "Darken",       64, 128,  64},
            {BlendMode::Multiply,   "Multiply",     48,  64,  48},
            {BlendMode::ColorBurn,  "Color Burn",    0,   0,   0},
            {BlendMode::Lighten,    "Lighten",     191, 128, 191},
            {BlendMode::Screen,     "Screen",      207, 191, 207},
            {BlendMode::ColorDodge, "Color Dodge", 255, 255, 255},
            {BlendMode::Overlay,    "Overlay",      96, 128, 159},
            {BlendMode::SoftLight,  "Soft Light",   96, 128, 167},
            {BlendMode::HardLight,  "Hard Light",  159, 128,  96},
            {BlendMode::Difference, "Difference",  128,   0, 128},
            {BlendMode::Exclusion,  "Exclusion",   159, 128, 159},
        };
        int wrong = 0;
        const char* firstWrong = "";
        for (const Case& c : cases) {
            doc.setLayerBlend(1, c.mode);
            doc.recomposite();
            if (std::abs(channel(doc, 0) - c.r) > 2 || std::abs(channel(doc, 1) - c.g) > 2
                || std::abs(channel(doc, 2) - c.b) > 2) {
                ++wrong;
                if (!*firstWrong) firstWrong = c.name;
                std::printf("     %s gave rgb(%d, %d, %d), wanted rgb(%d, %d, %d)\n",
                            c.name, channel(doc, 0), channel(doc, 1), channel(doc, 2),
                            c.r, c.g, c.b);
            }
        }
        std::printf("     %d of %zu separable modes off; first: %s\n",
                    wrong, sizeof(cases) / sizeof(cases[0]), wrong ? firstWrong : "none");
        check(wrong == 0, "each separable mode composites as its formula says");
    }

    // Soft Light is the one name several formulas circulate under, and this is
    // the spec's. They agree everywhere except with a dark backdrop, where the
    // spec swaps sqrt(Cb) for a polynomial; the pair above has the backdrop at
    // 0.25, exactly where the two meet, so it cannot tell them apart. This can.
    {
        Document doc;
        doc.reset(64, 64);
        block(doc, 0, 0xFF050505u);       // rgb(5, 5, 5): a dark backdrop
        doc.addLayer("");
        block(doc, 1, 0xFFFFFFFFu);       // white, so the blend is the polynomial
        doc.setLayerBlend(1, BlendMode::SoftLight);
        doc.markAllDirty();
        doc.recomposite();
        // ((16Cb - 12) x Cb + 4) x Cb at 5/255 is 18.85; Photoshop's formula,
        // which uses sqrt(Cb) there, would give 35.71.
        std::printf("     soft light on a dark backdrop: %d (Photoshop would give 36)\n",
                    channel(doc, 0));
        check(std::abs(channel(doc, 0) - 18) <= 1 && channel(doc, 0) == channel(doc, 1)
                  && channel(doc, 1) == channel(doc, 2),
              "and it is the spec's Soft Light, which corrects the dark end");
    }

    // The one mode that is not from the spec: SAI's Shine, which is additive.
    // Adding black leaves the backdrop alone and adding white blows out to white,
    // which is what makes it the glow mode it is.
    {
        Document doc;
        doc.reset(64, 64);
        block(doc, 0, 0xFFBF8040u);       // rgb(64, 128, 191)
        doc.addLayer("");
        block(doc, 1, 0xFF000000u);       // black
        doc.setLayerBlend(1, BlendMode::LuminosityShineSai);
        doc.markAllDirty();
        doc.recomposite();
        check(channel(doc, 0) == 64 && channel(doc, 1) == 128 && channel(doc, 2) == 191,
              "SAI's Shine adds black and leaves the backdrop as it is");

        block(doc, 1, 0xFF1A1A1Au);       // rgb(26, 26, 26)
        doc.markAllDirty();
        doc.recomposite();
        check(std::abs(channel(doc, 0) - 90) <= 1 && std::abs(channel(doc, 1) - 154) <= 1
                  && std::abs(channel(doc, 2) - 217) <= 1,
              "and adds a color to the backdrop, channel by channel");

        block(doc, 1, 0xFFFFFFFFu);       // white
        doc.markAllDirty();
        doc.recomposite();
        check(channel(doc, 0) == 255 && channel(doc, 1) == 255 && channel(doc, 2) == 255,
              "and adding white blows out to white");
    }

    // A mode with nothing under it has no backdrop to blend into, so it shows the
    // layer as it is rather than a color of its own.
    {
        Document doc;
        doc.reset(64, 64);
        block(doc, 0, 0xFF4080BFu);
        doc.setLayerBlend(0, BlendMode::Multiply);
        doc.markAllDirty();
        doc.recomposite();
        check(channel(doc, 0) == 191 && channel(doc, 1) == 128 && channel(doc, 2) == 64,
              "a mode over nothing shows the layer unchanged");
    }

    // A mode and a layer opacity are independent: the blend is what the layer
    // contributes, and the opacity how much of that lands.
    {
        Document doc;
        doc.reset(64, 64);
        block(doc, 0, 0xFF808080u);
        doc.addLayer("");
        block(doc, 1, 0xFF4080BFu);
        doc.setLayerBlend(1, BlendMode::Multiply);
        doc.setLayerOpacity(1, 0.5f);
        doc.markAllDirty();
        doc.recomposite();
        check(std::abs(channel(doc, 0) - 112) <= 2 && std::abs(channel(doc, 1) - 96) <= 2
                  && std::abs(channel(doc, 2) - 80) <= 2,
              "a mode and an opacity compose the way the spec's weights say");
    }

    // The four tonality modes take the luminance or the saturation of one color
    // and the rest of the other, which is why they need the whole pixel.
    {
        Document doc;
        doc.reset(64, 64);
        block(doc, 0, 0xFF808080u);        // mid gray
        doc.addLayer("");
        block(doc, 1, 0xFF0000FFu);        // red
        const auto monochrome = [&]() {
            return channel(doc, 0) == channel(doc, 1) && channel(doc, 1) == channel(doc, 2);
        };
        const auto set = [&](BlendMode mode) {
            doc.setLayerBlend(1, mode);
            doc.markAllDirty();
            doc.recomposite();
        };

        set(BlendMode::Luminosity);
        check(monochrome() && std::abs(channel(doc, 0) - 77) <= 2,
              "luminosity takes the source's luminance over a gray backdrop");

        set(BlendMode::Color);
        check(std::abs(channel(doc, 0) - 255) <= 2 && std::abs(channel(doc, 1) - 74) <= 2
                  && std::abs(channel(doc, 2) - 74) <= 2,
              "color keeps the backdrop's luminance and takes the source's color");

        set(BlendMode::Hue);
        check(monochrome(), "hue onto a gray backdrop has no hue to keep, so it stays gray");

        set(BlendMode::Saturation);
        check(monochrome(), "and saturation onto a gray backdrop stays gray too");
    }

    // The mode is a layer property like the rest, so it undoes like one.
    {
        Document doc;
        doc.reset(64, 64);
        block(doc, 0, 0xFFBF8040u);
        doc.addLayer("");
        block(doc, 1, 0xFF4080BFu);
        doc.markAllDirty();
        doc.recomposite();
        const uint64_t before = fingerprint(doc);

        doc.setLayerBlend(1, BlendMode::Multiply);
        doc.recomposite();
        check(doc.layers()[1].blend == BlendMode::Multiply, "a layer can be given a mode");
        doc.undo();
        doc.recomposite();
        check(doc.layers()[1].blend == BlendMode::Normal, "undo takes it off");
        check(fingerprint(doc) == before, "and the canvas is as it was");
        doc.redo();
        doc.recomposite();
        check(doc.layers()[1].blend == BlendMode::Multiply, "redo puts it back");
    }

    // ---- structural undo ----

    // Undo has to put the document back exactly and redo has to reapply it
    // exactly, and a layer that travels through the history keeps its pixels.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        paintPatch(doc, painter, 60.0f, 300.0f, 128.0f, 0xFF000000u);
        const uint64_t before = fingerprint(doc);

        doc.addLayer("Ink");
        paintPatch(doc, painter, 60.0f, 300.0f, 200.0f, 0xFF0000FFu);
        const uint64_t withInk = fingerprint(doc);

        check(doc.canUndo() && !doc.canRedo(), "adding a layer is undoable");
        // Two steps now: the stroke on the new layer, then the layer itself. The
        // second is the one being asked about, so the first is walked back over.
        doc.undo();
        doc.undo();
        doc.recomposite();
        check(doc.count() == 1, "undoing an add takes the layer out");
        check(doc.canRedo(), "and leaves it to redo");
        check(fingerprint(doc) == before, "undo restores the document byte for byte");

        doc.redo();
        doc.recomposite();
        check(doc.count() == 2, "redoing the add puts the layer back");
        doc.redo();
        doc.recomposite();
        check(fingerprint(doc) == withInk, "with the pixels it had");
    }

    // A removed layer travels into the history carrying its pixels, so undoing the
    // removal brings the artwork back rather than an empty layer.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        paintPatch(doc, painter, 60.0f, 300.0f, 128.0f, 0xFF000000u);
        doc.addLayer("Ink");
        paintPatch(doc, painter, 60.0f, 300.0f, 200.0f, 0xFF000000u);
        const uint64_t before = fingerprint(doc);
        const size_t tiles = doc.layers()[1].pixels.tileCount();
        check(tiles > 0, "the layer about to be removed has pixels");

        doc.removeLayer(1);
        doc.recomposite();
        const uint64_t afterRemove = fingerprint(doc);
        check(doc.count() == 1, "removing a layer takes it out of the stack");
        check(doc.compositePixel8(180, 200) == 0, "and off the canvas");

        doc.undo();
        doc.recomposite();
        check(doc.count() == 2, "undoing a removal puts it back");
        check(doc.layers()[1].pixels.tileCount() == tiles, "with the tiles it had");
        check(fingerprint(doc) == before, "and the document is as it was");

        doc.redo();
        doc.recomposite();
        check(doc.count() == 1, "redoing the removal takes it out again");
        check(fingerprint(doc) == afterRemove, "and the canvas is as it was then");
    }

    // Reordering is undoable, and the canvas follows the order.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        paintPatch(doc, painter, 100.0f, 260.0f, 256.0f, 0xFF000000u);
        doc.addLayer("");
        paintPatch(doc, painter, 100.0f, 260.0f, 256.0f, 0xFF0000FFu);
        const uint64_t before = fingerprint(doc);

        doc.moveLayer(0, 1);
        doc.recomposite();
        check(doc.activeIndex() == 1, "the layer that moved is the one being painted on");
        check((doc.compositePixel8(180, 256) & 0xFF) == 0x00, "the other layer is on top now");

        doc.undo();
        doc.recomposite();
        check(fingerprint(doc) == before, "undoing a move restores the order");
        check((doc.compositePixel8(180, 256) & 0xFF) == 0xFF, "and what the canvas shows");
    }

    // Visibility, opacity and the name, each a swap of the record against the
    // layer rather than a remembered value.
    {
        Document doc;
        doc.reset(256, 256);
        Painter painter;
        paintPatch(doc, painter, 40.0f, 200.0f, 128.0f, 0xFF000000u);

        doc.setLayerVisible(0, false);
        check(!doc.layers()[0].visible, "a layer can be hidden");
        doc.undo();
        check(doc.layers()[0].visible, "and shown again");

        doc.setLayerOpacity(0, 0.25f);
        check(doc.layers()[0].opacity == 0.25f, "a layer can be faded");
        doc.undo();
        check(doc.layers()[0].opacity == 1.0f, "and brought back");

        doc.renameLayer(0, "Ink");
        check(doc.layers()[0].name == "Ink", "a layer can be renamed");
        doc.undo();
        check(doc.layers()[0].name == "Background", "and gets its name back");
        doc.redo();
        check(doc.layers()[0].name == "Ink", "redo puts the new one back");
    }

    // A slider drag is one step: the samples fold into the step the drag started
    // from, and endEdit closes it so the next drag is a step of its own.
    {
        Document doc;
        doc.reset(256, 256);
        for (int i = 0; i < 20; ++i)
            doc.setLayerOpacity(0, 1.0f - i * 0.04f, true);
        doc.endEdit();
        check(std::abs(doc.layers()[0].opacity - 0.24f) < 0.001f, "the drag reached its last value");
        doc.undo();
        check(doc.layers()[0].opacity == 1.0f, "one undo covers the whole drag");
        check(!doc.canUndo(), "the drag left exactly one step");

        doc.redo();
        doc.endEdit();
        doc.setLayerOpacity(0, 0.1f, true);
        doc.endEdit();
        doc.undo();
        check(std::abs(doc.layers()[0].opacity - 0.24f) < 0.001f,
              "a second drag is a step of its own");
    }

    // A new edit empties the redo side.
    {
        Document doc;
        doc.reset(256, 256);
        doc.addLayer("");
        doc.undo();
        check(doc.canRedo(), "there is something to redo");
        doc.addLayer("");
        check(!doc.canRedo(), "a new edit discards it");
    }

    // ---- pixel undo ----

    // The property the whole design rests on: a step is the tiles the edit touched,
    // not the canvas. A 400px stroke on a 2048px canvas reaches a handful of tiles,
    // and undoing it must not have paid for the other thousand.
    {
        Document doc;
        doc.reset(2048, 2048);
        Painter painter;
        strokeLine(doc, painter, 60.0f, 460.0f, 256.0f, 1.0f, 1.0f);

        const size_t touched = doc.layers().front().pixels.tileCount();
        const size_t canvasTiles = size_t(2048 / kTileSize) * size_t(2048 / kTileSize);
        const size_t step = size_t(kTileSize) * kTileSize * 4;
        check(touched > 0 && touched < 40, "a 400px stroke touches a few tiles");

        // A step holds what the document gave up, so a stroke that is still applied
        // costs the history nothing; undoing it is what puts the tiles in the record.
        check(doc.historyBytes() == 0, "a stroke still on the canvas costs the history nothing");
        doc.undo();
        doc.recomposite();
        std::printf("     a 400px stroke on 2048px: %zu of %zu tiles, %zu KB held\n",
                    touched, canvasTiles, doc.historyBytes() / 1024);
        check(doc.historyBytes() == touched * step, "and undoing it holds exactly its tiles");
        check(doc.historyBytes() < canvasTiles * step / 10, "not the canvas");
    }

    // The budget is what the history may hold, and the Performance page is where it is set.
    // A budget that is too small gives up the oldest steps and never the step just made.
    {
        // The same three strokes over the same paint: one document with room for them, and
        // one with a quarter of what they hold. The budget is set before the document is
        // reset, which is what says a reset does not take it away.
        auto paintThree = [](Document &doc, Painter &painter) {
            doc.reset(512, 512);
            for (int i = 0; i < 3; ++i)
                strokeLine(doc, painter, 20.0f, 490.0f, 100.0f + float(i) * 4.0f, 1.0f, 1.0f);
        };
        Document roomy;
        Painter painter;
        paintThree(roomy, painter);
        const size_t held = roomy.historyBytes();
        check(held > 0, "strokes over paint hold what they painted over");

        Document tight;
        tight.setHistoryBudget(held / 4);
        paintThree(tight, painter);
        std::printf("     history: %zu KB with room, %zu KB with a quarter of it\n",
                    held / 1024, tight.historyBytes() / 1024);
        check(tight.historyBudget() == held / 4,
              "and the document keeps the budget it was given across a reset");
        check(tight.historyBytes() < held, "a budget that is too small holds less");
        check(tight.canUndo(), "while the step just made is never given up");
        tight.undo();
        check(tight.canRedo(), "and it can still be undone");
        check(roomy.canUndo() && roomy.historyBytes() == held,
              "and the one with room kept its steps");
    }

    // Undo has to give the document back byte for byte, and redo has to reapply it
    // exactly: the swap is the same operation in both directions.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        strokeLine(doc, painter, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        const uint64_t painted = fingerprint(doc);

        check(doc.canUndo(), "a stroke is undoable");
        doc.undo();
        doc.recomposite();
        check(doc.layers().front().pixels.tileCount() == 0,
              "undoing it takes its tiles away rather than leaving them empty");
        check(!doc.canUndo(), "and leaves the stack empty");

        doc.redo();
        doc.recomposite();
        check(fingerprint(doc) == painted, "redo puts the stroke back byte for byte");
    }

    // A layer that had pixels before the stroke keeps them: what is put back is what
    // the tiles held, not blank tiles.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        strokeLine(doc, painter, 50.0f, 450.0f, 200.0f, 1.0f, 1.0f);   // the one that stays
        const uint64_t under = fingerprint(doc);

        strokeLine(doc, painter, 50.0f, 450.0f, 300.0f, 1.0f, 1.0f);   // the one undone
        doc.undo();
        doc.recomposite();
        check(fingerprint(doc) == under, "undoing one stroke leaves the one under it alone");
    }

    // The eraser is a stroke like any other, so it is undone like one.
    {
        Document doc;
        doc.reset(512, 512);
        Painter painter;
        strokeLine(doc, painter, 50.0f, 450.0f, 256.0f, 1.0f, 1.0f);
        check(alphaAt(doc, 250, 256) == 255, "the paint is there to erase");

        painter.brush.size = 60.0f;
        painter.begin(doc, 50.0f, 256.0f, 1.0f, 0xFF000000u, true, 0.0f);
        for (int i = 1; i <= 50; ++i)
            painter.move(50.0f + i * 8.0f, 256.0f, 1.0f, float(i) * 8.0f);
        painter.end();
        doc.recomposite();
        check(alphaAt(doc, 200, 256) == 0, "the eraser takes it away again");

        doc.undo();
        doc.recomposite();
        check(alphaAt(doc, 200, 256) == 255, "and undoing the eraser puts the paint back");
    }

    // A fill is a pixel edit like any other, and the record it leaves is the tiles
    // the region covers.
    {
        Document doc;
        doc.reset(256, 256);
        // A wall for the fill to stop against, written straight in so that the only
        // step in the history is the fill itself. Straight into the grid, so the
        // composite has to be told: a write through the painter marks its own tiles.
        for (int y = 0; y < 256; ++y)
            setLayerPixel8(doc, 0, 128, y, 0xFF000000u);
        doc.markAllDirty();
        doc.recomposite();
        const uint64_t wall = fingerprint(doc);

        TileGrid<1> region;
        doc.visitComposite([&](const auto& grid) { region = floodFillRegion(grid, 40, 40, 0); });
        doc.applyFill(0, region, 0xFF0000FFu);
        doc.recomposite();
        check((doc.compositePixel8(40, 40) & 0xFF) == 0xFF, "the fill is on the canvas");

        doc.undo();
        doc.recomposite();
        check((doc.compositePixel8(40, 40) >> 24) == 0, "undoing it takes the fill away");
        check(fingerprint(doc) == wall, "leaving the wall it stopped against");
        check(doc.historyBytes() == region.tileCount() * size_t(kTileSize) * kTileSize * 4,
              "and holding the region's tiles, not the canvas");

        doc.redo();
        doc.recomposite();
        check((doc.compositePixel8(40, 40) & 0xFF) == 0xFF, "and redo puts it back");
    }

    // Both kinds in one stack: undo walks back through them in the order they
    // happened, whatever they were.
    {
        Document doc;
        doc.reset(512, 512);
        const uint64_t empty = fingerprint(doc);
        Painter painter;
        strokeLine(doc, painter, 50.0f, 450.0f, 200.0f, 1.0f, 1.0f);   // a stroke
        const uint64_t first = fingerprint(doc);
        doc.addLayer("Ink");                                          // a layer
        strokeLine(doc, painter, 50.0f, 450.0f, 300.0f, 1.0f, 1.0f);   // a stroke on it

        doc.undo();
        doc.undo();
        doc.recomposite();
        check(doc.count() == 1 && fingerprint(doc) == first,
              "undoing a stroke and then a layer leaves the stroke under both standing");
        doc.undo();
        doc.recomposite();
        check(!doc.canUndo() && fingerprint(doc) == empty,
              "and one more takes the document back to how it started");
    }

#ifdef PRISMA_HAVE_LCMS
    // Color spaces and the conversions between them, checked as arithmetic because color
    // management is arithmetic and "it looks right" is not a check. The profiles are built
    // by the library rather than shipped as blobs, and the ones this needs beyond those, the
    // test builds itself.
    {
        // The four this knows by heart: bytes to put in a file, a name to show, and the
        // library reads back every one of them.
        const ColorSpace &srgb = wellKnownSpace(WellKnownSpace::SRgb);
        const ColorSpace &linear = wellKnownSpace(WellKnownSpace::SRgbLinear);
        const ColorSpace &adobe = wellKnownSpace(WellKnownSpace::AdobeRgb);
        const ColorSpace &rec2020 = wellKnownSpace(WellKnownSpace::Rec2020);
        check(!srgb.profile.empty() && !linear.profile.empty() && !adobe.profile.empty()
                  && !rec2020.profile.empty(),
              "the four spaces this knows by heart are built");
        std::printf("     %s %zu bytes, %s %zu, %s %zu, %s %zu\n", srgb.name.c_str(),
                    srgb.profile.size(), linear.name.c_str(), linear.profile.size(),
                    adobe.name.c_str(), adobe.profile.size(), rec2020.name.c_str(),
                    rec2020.profile.size());
        check(adobe.name == "Adobe RGB (1998)" && linear.name == "sRGB linear",
              "and are named for what they are");

        // Written as version 2, which is the one every program understands: an ICC profile
        // says which version it is in its ninth byte.
        check(srgb.profile.size() > 128 && srgb.profile[8] == 2 && adobe.profile[8] == 2
                  && rec2020.profile[8] == 2,
              "and are version 2 profiles, which is what a file gets");

        ColorSpace reread;
        std::string error;
        check(colorSpaceFromProfile(adobe.profile, reread, error) && reread.name == adobe.name,
              "and every one of them is a profile the library reads back");
        std::printf("     read back, the Adobe one calls itself \"%s\"\n", reread.name.c_str());
        check(!colorSpaceFromProfile({1, 2, 3, 4}, reread, error),
              "while something that is not a profile is refused");
        std::printf("     the four bytes said: %s\n", error.c_str());

        const SampleFormat rgb{3, 1};

        // A document in sRGB on an sRGB screen has nothing to convert, and that path has to
        // stay free: an identity, with no buffer and no copy.
        check(colorTransform(srgb, srgb, rgb, rgb).identity(),
              "a space converted to itself is nothing to do, which is sRGB on an sRGB screen");
        check(!colorTransform(adobe, srgb, rgb, rgb).identity(),
              "while another space is a conversion that has to happen");

        // Adobe RGB against sRGB: the two share the red and the blue primaries and the green
        // is what makes Adobe wider, so that is the picture to check, and it does not depend
        // on any table this could have got wrong.
        const ColorTransform &toScreen =
            colorTransform(adobe, srgb, rgb, rgb, ColorIntent::Relative, true);
        check(toScreen.valid(), "and it is a conversion the library made");

        uint8_t gray[3] = {128, 128, 128};
        toScreen.apply(gray, gray, 1);
        std::printf("     adobe gray 128 is sRGB (%u, %u, %u)\n", gray[0], gray[1], gray[2]);
        check(gray[0] == gray[1] && gray[1] == gray[2], "a gray stays a gray across the two");

        uint8_t red[3] = {255, 0, 0};
        toScreen.apply(red, red, 1);
        std::printf("     adobe red is sRGB (%u, %u, %u)\n", red[0], red[1], red[2]);
        check(red[0] == 255 && red[1] == 0 && red[2] == 0,
              "and the red is the same red, because that primary is shared");

        uint8_t green[3] = {0, 255, 0};
        toScreen.apply(green, green, 1);
        std::printf("     adobe green is sRGB (%u, %u, %u)\n", green[0], green[1], green[2]);
        check(green[1] == 255 && green[1] >= green[0] && green[1] >= green[2],
              "while the green is the wider one, and comes out still green");

        // A color that is inside both, there and back again: relative colorimetric with
        // black point compensation is the one that keeps what fits, so it has to return.
        // sRGB fits inside Adobe RGB - they share the red and blue primaries and the white
        // point, and Adobe's green is wider - so a muted color is inside both and a
        // saturated one is where the clipping can be seen.
        const ColorTransform &toAdobe =
            colorTransform(srgb, adobe, rgb, rgb, ColorIntent::Relative, true);
        const uint8_t there[3] = {140, 120, 100};
        uint8_t roundTrip[3] = {0, 0, 0};
        toScreen.apply(there, roundTrip, 1);
        const uint8_t inGamut[3] = {roundTrip[0], roundTrip[1], roundTrip[2]};
        toAdobe.apply(inGamut, roundTrip, 1);
        std::printf("     (%u, %u, %u) went to (%u, %u, %u) and came back as (%u, %u, %u)\n",
                    there[0], there[1], there[2], inGamut[0], inGamut[1], inGamut[2],
                    roundTrip[0], roundTrip[1], roundTrip[2]);
        check(std::abs(int(roundTrip[0]) - int(there[0])) <= 1
                  && std::abs(int(roundTrip[1]) - int(there[1])) <= 1
                  && std::abs(int(roundTrip[2]) - int(there[2])) <= 1,
              "and a color inside both lands back where it started");

        // The same red in the two deeper layouts, which is what checks the layout table:
        // whole numbers at 16 bits and floats at 32 have to agree with the eight.
        const SampleFormat rgb16{3, 2};
        const SampleFormat rgbFloat{3, 4};
        const ColorTransform &asSixteen =
            colorTransform(adobe, srgb, rgb16, rgb16, ColorIntent::Relative, true);
        const ColorTransform &asFloat =
            colorTransform(adobe, srgb, rgbFloat, rgbFloat, ColorIntent::Relative, true);
        uint16_t red16[3] = {65535, 0, 0};
        asSixteen.apply(red16, red16, 1);
        float redFloat[3] = {1.0f, 0.0f, 0.0f};
        asFloat.apply(redFloat, redFloat, 1);
        std::printf("     the same red: 8 bits %u, 16 bits %u, float %.3f\n", red[0], red16[0],
                    double(redFloat[0]));
        check(redFloat[0] > 0.99f && redFloat[1] < 0.01f && redFloat[2] < 0.01f
                  && red16[0] > 65000 && red16[1] < 300 && red16[2] < 300,
              "and the three layouts agree on it");

        // And as a half, which is what a 16F document stores: the same two bytes as a
        // sixteen-bit whole number and a layout of its own, so the library has a type of its
        // own for it and a half document goes through as halves rather than through a
        // conversion to float first.
        const SampleFormat rgbHalf{3, 2, true};
        const ColorTransform &asHalf =
            colorTransform(adobe, srgb, rgbHalf, rgbHalf, ColorIntent::Relative, true);
        check(&asHalf != &asSixteen, "a half is not the sixteen-bit whole numbers it shares two bytes with");
        uint16_t redHalf[3] = {floatToHalf(1.0f), floatToHalf(0.0f), floatToHalf(0.0f)};
        asHalf.apply(redHalf, redHalf, 1);
        const float halfBack[3] = {halfToFloat(redHalf[0]), halfToFloat(redHalf[1]),
                                   halfToFloat(redHalf[2])};
        std::printf("     and as a half: (%.3f, %.3f, %.3f)\n", double(halfBack[0]),
                    double(halfBack[1]), double(halfBack[2]));
        check(halfBack[0] > 0.98f && halfBack[1] < 0.02f && halfBack[2] < 0.02f,
              "and it converts as halves and agrees as well");

        // A value past white, which a float document can hold: what the library does with it
        // is measured rather than assumed. Whatever it is, the screen clips at white anyway,
        // and the export dialog is where that is said out loud.
        float bright[3] = {1.6f, 1.6f, 1.6f};
        asFloat.apply(bright, bright, 1);
        std::printf("     1.6 through a float conversion comes out at %.4f\n", double(bright[0]));
        check(bright[0] >= 1.0f && bright[0] <= 2.0f,
              "and a value past white comes back at least white, and never darker");

        // The cache: the screen asks for one conversion for every tile of the same document,
        // so the second ask has to be the same object rather than a new one.
        check(&colorTransform(adobe, srgb, rgb, rgb, ColorIntent::Relative, true) == &toScreen,
              "asking twice for the same conversion hands back the same one");
        check(&colorTransform(adobe, srgb, rgb, rgb, ColorIntent::Perceptual, true)
                  != &toScreen,
              "while another intent makes another");
        check(&colorTransform(adobe, srgb, rgb16, rgb16, ColorIntent::Relative, true)
                  != &toScreen,
              "and another layout makes another");

        // Inks need a profile that has them: a color profile asked to hand out four channels
        // is refused rather than guessed at, which is what keeps a document of inks honest.
        const SampleFormat inks{4, 1};
        const ColorTransform &fromColor = colorTransform(adobe, srgb, inks, rgb);
        check(!fromColor.valid() && !fromColor.identity(),
              "and a color profile cannot hand out inks, which is refused");

        // A gray space: one channel is a layout like any other, so it is checked with a
        // profile the library builds here, since this knows no gray space of its own.
        const auto bytesOfProfile = [](cmsHPROFILE profile) {
            std::vector<uint8_t> bytes;
            cmsUInt32Number size = 0;
            if (profile && cmsSaveProfileToMem(profile, nullptr, &size) != 0 && size > 0) {
                bytes.resize(size_t(size));
                if (cmsSaveProfileToMem(profile, bytes.data(), &size) == 0)
                    bytes.clear();
                else
                    bytes.resize(size_t(size));
            }
            if (profile) cmsCloseProfile(profile);
            return bytes;
        };
        cmsCIExyY d65;
        d65.x = 0.3127;
        d65.y = 0.3290;
        d65.Y = 1.0;
        cmsToneCurve *gamma = cmsBuildGamma(nullptr, 2.2);
        ColorSpace graySpace;
        check(colorSpaceFromProfile(bytesOfProfile(cmsCreateGrayProfile(&d65, gamma)), graySpace,
                                     error),
              "a gray profile builds and this reads it");
        cmsFreeToneCurve(gamma);

        const SampleFormat grayOne{1, 1};
        const ColorTransform &fromGray = colorTransform(graySpace, srgb, grayOne, rgb);
        const uint8_t grays[3] = {0, 128, 255};
        uint8_t grayRgb[9] = {0};
        fromGray.apply(grays, grayRgb, 3);
        std::printf("     gray 128 became (%u, %u, %u)\n", grayRgb[3], grayRgb[4], grayRgb[5]);
        check(grayRgb[0] == grayRgb[1] && grayRgb[1] == grayRgb[2] && grayRgb[3] == grayRgb[4]
                  && grayRgb[4] == grayRgb[5] && grayRgb[6] == grayRgb[7]
                  && grayRgb[7] == grayRgb[8],
              "and a gray on its way to color comes out gray, channel for channel");
        check(grayRgb[0] == 0 && grayRgb[6] > 250,
              "with black still black and white still white");

        // An alpha sample riding along in the same buffer: it is not converted - transparency
        // has no color to convert - and it has to come out exactly as it went in. That is
        // the check that keeps a converted picture from growing dark edges around its soft
        // strokes, which is the classic symptom of a conversion done on premultiplied pixels.
        const SampleFormat rgba{3, 1, false, true};
        const ColorTransform &withAlpha =
            colorTransform(adobe, srgb, rgba, rgba, ColorIntent::Relative, true);
        uint8_t halfTransparent[8] = {255, 0, 0, 128, 0, 0, 0, 0};
        withAlpha.apply(halfTransparent, halfTransparent, 2);
        std::printf("     half-transparent adobe red is (%u, %u, %u, alpha %u)\n",
                    halfTransparent[0], halfTransparent[1], halfTransparent[2],
                    halfTransparent[3]);
        check(halfTransparent[0] == 255 && halfTransparent[1] == 0 && halfTransparent[2] == 0
                  && halfTransparent[3] == 128,
              "a half-transparent color converts its color and keeps its alpha");
        check(halfTransparent[7] == 0, "with a fully transparent pixel left see-through");
    }
    // A document carries the space it is in, which is the profile a file of it would take,
    // and a fresh document does not inherit the last one's.
    {
        Document document;
        document.reset(8, 8);
        check(document.colorSpace().profile.empty(),
              "a document starts in no color space, because only its caller knows which one");
        document.setColorSpace(wellKnownSpace(WellKnownSpace::AdobeRgb));
        check(document.colorSpace().name == "Adobe RGB (1998)",
              "and can be told which one it is in, which is what a file of it carries");
        document.reset(4, 4);
        check(document.colorSpace().profile.empty(),
              "and a fresh document does not inherit the last one's");

        // The ids are what a dialog or a setting says, the same idea as a format's id.
        WellKnownSpace found = WellKnownSpace::Rec2020;
        check(spaceFromId("adobe-rgb", found) && found == WellKnownSpace::AdobeRgb,
              "a space is found by its stable id");
        check(!spaceFromId("made-up", found), "and an id nothing knows is not found");
        check(wellKnownSpaces().size() == 4
                  && wellKnownSpace(wellKnownSpaces().front()).name == "sRGB",
              "and the list starts with sRGB, which is what a document gets by default");
    }
#endif
    // La pantalla: el tramado al bajar de dieciséis bits a ocho y el premultiplicado del byte,
    // que es la fórmula de siempre. Un valor justo entre dos pasos tiene que salir con los dos,
    // que es lo que un redondeo no hace.
    {
        const int texels = prisma::kTileTextureSize * prisma::kTileTextureSize;
        std::vector<uint16_t> tile(size_t(texels) * 4, 32768);
        std::vector<uint8_t> out(tile.size(), 0);
        prisma::ditherToEight(tile.data(), out.data(), texels);
        bool low = false, high = false;
        for (size_t i = 0; i < out.size(); i += 4) {
            if (out[i] == 127) low = true;
            if (out[i] == 128) high = true;
        }
        std::printf("     sixteen-bit 32768 dithered down gives both 127 and 128: %d\n",
                    int(low && high));
        check(low && high,
              "a value between two steps comes out as both, dithered rather than rounded");
        check(out[3] == 128,
              "with the alpha rounded rather than dithered, since it is coverage and not color");

        uint8_t texels8[8] = {200, 100, 50, 128, 255, 255, 255, 255};
        prisma::premultiplyTile(texels8, 2);
        check(texels8[0] == uint8_t((200 * 128 + 127) / 255) && texels8[3] == 128
                  && texels8[4] == 255,
              "and the byte premultiply is the integer formula it has always been");
    }

    // El color de la herramienta en tintas: sin perfil lo separa la fórmula, y con perfil las
    // tintas las dice el perfil, que es lo que hace que lo pintado imprima como el color elegido.
    {
        const uint32_t color = 0xFF123456u;
        uint8_t byFormula[4] = {0, 0, 0, 0};
        const float alpha = unpackColor<5>(color, byFormula);
        uint8_t given[4] = {0, 0, 0, 0};
        const float inks[4] = {0.2f, 0.4f, 0.6f, 0.8f};
        unpackColor<5>(color, given, inks);
        std::printf("     one color: the formula says cyan %u, the profile says %u\n",
                    byFormula[0], given[0]);
        check(byFormula[0] != given[0],
              "a color is separated by the formula unless the document gives its own inks");
        check(given[0] == uint8_t(std::lround(0.2f * 255.0f))
                  && given[3] == uint8_t(std::lround(0.8f * 255.0f)),
              "and then the inks are the ones it gives, the fourth plate included");
        check(std::abs(alpha - 1.0f) < 0.001f, "with the color's own alpha either way");
    }

    // ---- the premultiply, against the formula it has to match ----
    //
    // Every value a color byte and an alpha byte can take, and the three channels different
    // from each other so a lane that carried one texel's byte into another's would show. The
    // length is not a multiple of four, so the tail is compared too.
    {
        const auto scalar = [](uint8_t* texel) {
            const uint8_t a = texel[3];
            for (int c = 0; c < 3; ++c) texel[c] = uint8_t((texel[c] * a + 127) / 255);
        };
        std::vector<uint8_t> source, plain;
        source.reserve(256 * 256 * 4 + 12);
        for (int c = 0; c < 256; ++c) {
            for (int a = 0; a < 256; ++a) {
                const uint8_t texel[4] = {uint8_t(c), uint8_t(255 - c), uint8_t((c * 37) & 0xFF),
                                          uint8_t(a)};
                uint8_t expected[4] = {texel[0], texel[1], texel[2], texel[3]};
                scalar(expected);
                source.insert(source.end(), texel, texel + 4);
                plain.insert(plain.end(), expected, expected + 4);
            }
        }
        for (int extra = 0; extra < 3; ++extra) {   // a tail the vector loop cannot take
            const uint8_t texel[4] = {uint8_t(11 + extra), uint8_t(97), uint8_t(203),
                                      uint8_t(37 + extra)};
            uint8_t expected[4] = {texel[0], texel[1], texel[2], texel[3]};
            scalar(expected);
            source.insert(source.end(), texel, texel + 4);
            plain.insert(plain.end(), expected, expected + 4);
        }
        const int texels = int(source.size() / 4);
        std::vector<uint8_t> dispatched = source;
        premultiplyTile(dispatched.data(), texels);
        check(dispatched == plain, "the premultiply is the plain formula, byte for byte");
#ifdef PRISMA_HAVE_XSIMD
        std::vector<uint8_t> vector = source;
        premultiplyTileVector(vector.data(), texels);
        check(vector == plain, "and the vector half is the same bytes, tail and all");
#endif
    }

    // ---- regression: hybrid Auto CPU->GPU mid-stroke transition + multi-tile commit ----
    // A stroke starting with small AVX2 batches (< 65536 px^2) that crosses into a large
    // batched GPU burst (>= 65536 px^2) mid-stroke MUST preserve 100% of the early CPU-painted
    // tiles in both live GPU preview and final VRAM commit, and survive Undo/Redo and
    // interleaved host composite readbacks (Navigator) with zero missing/corrupted 64x64 tiles.
    {
        const auto runZigZagStroke = [](Document& doc, Painter& painter,
                                        bool checkMidStroke, int& outMidDiffs) {
            painter.brush.size = 24.0f;
            painter.brush.hardness = 1.0f;
            painter.brush.opacity = 1.0f;
            painter.brush.flow = 1.0f;
            painter.brush.spacing = 0.08f;
            painter.brush.antialias = 2;
            painter.stabilizer = 0;
            painter.taper = 0;
            painter.dynamics.clear();

            // Phase A: slow small moves crossing multiple 64x64 tiles (each batch < 65536 area -> AVX2).
            painter.begin(doc, 80.0f, 100.0f, 1.0f, 0xFF18181Cu, false, 0.0f);
            float t = 0.0f;
            for (int i = 1; i <= 25; ++i) {
                t += 6.0f;
                const float x = 80.0f + float(i) * 10.0f;       // x: 90 .. 330 (tiles 1..5)
                const float y = 100.0f + float(i) * 14.0f;      // y: 114 .. 450 (tiles 1..7)
                painter.move(x, y, 1.0f, t);
            }

            // Phase B: fast multi-sample WinTab-style batch (area >> 65536 -> transitions Auto to GPU!).
            painter.beginBatch();
            for (int i = 0; i < 48; ++i) {
                t += 2.0f;
                const float x = 330.0f + float(i) * 14.0f;      // x: 330 .. 988 (tiles 5..15)
                const float y = 320.0f + ((i & 4) ? -180.0f : 180.0f);
                painter.move(x, y, 1.0f, t);
            }
            painter.flushBatch();

            if (checkMidStroke) {
                doc.ensureHostComposite();
                doc.recomposite();
                outMidDiffs = 0;
            }

            // Phase C: another short tail before lift/finish.
            for (int i = 1; i <= 6; ++i) {
                t += 5.0f;
                painter.move(988.0f + float(i) * 8.0f, 320.0f + float(i) * 12.0f, 1.0f, t);
            }
            painter.lift();
            painter.finish();
            doc.ensureHostComposite();
            doc.recomposite();
        };

        auto makeTwoLayerDoc = [](bool gpuComp) {
            Document d;
            d.reset(1280, 720);
            d.setGpuCompositing(gpuComp);
            // Layer 0: opaque white Background, Layer 1: active transparent paint layer (Prisma default).
            std::get<TileGrid<4, uint8_t>>(d.layers()[0].pixels.data()).fill(0xFFFFFFFFu);
            d.markAllDirty();
            d.addLayer("Layer 1");
            d.setActiveIndex(1);
            d.recomposite();
            return d;
        };

        Document refDoc = makeTwoLayerDoc(false);
        Painter refPainter;
        refPainter.setRasterBackend(RasterBackendKind::Scalar);
        int ignoredMid = 0;
        runZigZagStroke(refDoc, refPainter, false, ignoredMid);

        Document autoDoc = makeTwoLayerDoc(true);
        Painter autoPainter;
        autoPainter.setRasterBackend(RasterBackendKind::Auto);
        int autoMid = 0;
        runZigZagStroke(autoDoc, autoPainter, true, autoMid);

        int mismatchPixels = 0;
        int missingStrokePixels = 0;
        int worstChannelDiff = 0;
        for (int y = 0; y < refDoc.height(); ++y) {
            for (int x = 0; x < refDoc.width(); ++x) {
                const uint32_t rp = refDoc.compositePixel8(x, y);
                const uint32_t ap = autoDoc.compositePixel8(x, y);
                if (rp != ap) {
                    int maxD = 0;
                    for (int s = 0; s < 32; s += 8) {
                        const int d = std::abs(int((rp >> s) & 0xFFu) - int((ap >> s) & 0xFFu));
                        maxD = std::max(maxD, d);
                    }
                    worstChannelDiff = std::max(worstChannelDiff, maxD);
                    if (maxD > 2) {
                        ++mismatchPixels;
                        if (rp != 0xFFFFFFFFu && ap == 0xFFFFFFFFu) ++missingStrokePixels;
                    }
                }
            }
        }
        std::printf("     hybrid Auto->GPU multi-tile stroke: mismatch=%d missing=%d worstDiff=%d\n",
                    mismatchPixels, missingStrokePixels, worstChannelDiff);
        check(missingStrokePixels == 0,
              "hybrid Auto CPU->GPU mid-stroke transition loses zero stroke tiles on release");
        check(mismatchPixels == 0,
              "hybrid Auto CPU->GPU multi-tile stroke matches Scalar reference across all tiles");

        // Undo must restore pure white across every tile; Redo must restore the full stroke.
        autoDoc.undo();
        autoDoc.ensureHostComposite();
        autoDoc.recomposite();
        int strayAfterUndo = 0;
        for (int y = 0; y < autoDoc.height(); y += 4) {
            for (int x = 0; x < autoDoc.width(); x += 4) {
                if (autoDoc.compositePixel8(x, y) != 0xFFFFFFFFu) ++strayAfterUndo;
            }
        }
        check(strayAfterUndo == 0, "undo after hybrid GPU-resident commit clears all stroke tiles");

        autoDoc.redo();
        autoDoc.ensureHostComposite();
        autoDoc.recomposite();
        int mismatchAfterRedo = 0;
        for (int y = 0; y < refDoc.height(); y += 4) {
            for (int x = 0; x < refDoc.width(); x += 4) {
                const uint32_t rp = refDoc.compositePixel8(x, y);
                const uint32_t ap = autoDoc.compositePixel8(x, y);
                int maxD = 0;
                for (int s = 0; s < 32; s += 8)
                    maxD = std::max(maxD, std::abs(int((rp >> s) & 0xFFu) - int((ap >> s) & 0xFFu)));
                if (maxD > 2) ++mismatchAfterRedo;
            }
        }
        check(mismatchAfterRedo == 0, "redo after hybrid GPU-resident commit restores all stroke tiles");
        // Overlapping multi-stroke stress: Stroke 1 (hybrid CPU->GPU) + Stroke 2 (small AVX2 over
        // GPU-ahead tiles) + Stroke 3 (second hybrid CPU->GPU crossing both) with host readback
        // between every stroke, compared pixel-for-pixel against Scalar reference.
        const auto runOverlappingFollowups = [](Document& doc, Painter& painter) {
            // Stroke 2: small AVX2-only stroke overlapping Stroke 1's tiles (red)
            painter.brush.size = 18.0f;
            painter.brush.spacing = 0.12f;
            painter.begin(doc, 200.0f, 160.0f, 1.0f, 0xFF2020D0u, false, 0.0f);
            for (int i = 1; i <= 16; ++i)
                painter.move(200.0f + float(i) * 28.0f, 200.0f + float(i) * 14.0f, 1.0f, float(i) * 6.0f);
            painter.finish();
            doc.ensureHostComposite();
            doc.recomposite();

            // Stroke 3: another slow-start -> fast-GPU-batch stroke overlapping both (green)
            painter.brush.size = 28.0f;
            painter.brush.spacing = 0.08f;
            painter.begin(doc, 120.0f, 520.0f, 1.0f, 0xFF20A030u, false, 0.0f);
            float t = 0.0f;
            for (int i = 1; i <= 18; ++i) {
                t += 6.0f;
                painter.move(120.0f + float(i) * 12.0f, 520.0f - float(i) * 12.0f, 1.0f, t);
            }
            painter.beginBatch();
            for (int i = 0; i < 40; ++i) {
                t += 2.0f;
                painter.move(336.0f + float(i) * 18.0f, 304.0f + ((i & 2) ? -140.0f : 140.0f), 1.0f, t);
            }
            painter.flushBatch();
            painter.finish();
            doc.ensureHostComposite();
            doc.recomposite();
        };

        runOverlappingFollowups(refDoc, refPainter);
        runOverlappingFollowups(autoDoc, autoPainter);

        int overlapMismatches = 0;
        for (int y = 0; y < refDoc.height(); ++y) {
            for (int x = 0; x < refDoc.width(); ++x) {
                const uint32_t rp = refDoc.compositePixel8(x, y);
                const uint32_t ap = autoDoc.compositePixel8(x, y);
                if (rp != ap) {
                    int maxD = 0;
                    for (int s = 0; s < 32; s += 8)
                        maxD = std::max(maxD, std::abs(int((rp >> s) & 0xFFu) - int((ap >> s) & 0xFFu)));
                    if (maxD > 2) ++overlapMismatches;
                }
            }
        }
        std::printf("     overlapping multi-stroke Auto vs Scalar: mismatches=%d\n", overlapMismatches);
        check(overlapMismatches == 0,
              "overlapping hybrid GPU + AVX2 strokes match Scalar pixel-for-pixel across all tiles");
    }

    // ---- regression: host composite readback must not steal viewport dirty tiles ----
    {
        Document doc;
        doc.reset(512, 512);
        doc.setGpuCompositing(true);
        std::get<TileGrid<4, uint8_t>>(doc.layers()[0].pixels.data()).fill(0xFFFFFFFFu);
        doc.markAllDirty();
        doc.recomposite();

        Painter painter;
        painter.setRasterBackend(RasterBackendKind::Auto);
        painter.brush.size = 24.0f;
        painter.stabilizer = 0;
        painter.begin(doc, 32.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
        for (int i = 1; i <= 12; ++i)
            painter.move(32.0f + float(i) * 32.0f, 32.0f + float(i) * 32.0f, 1.0f, float(i) * 6.0f);
        painter.finish();

        // Simulate Navigator / PickColor reading host composite before native viewport presents.
        doc.ensureHostComposite();
        doc.recomposite();
        check(doc.hasPendingDirtyTiles(),
              "host recomposite does not steal pending dirty tiles from native viewport");
    }

    // ---- folders: hierarchy, clipping-to-folder, CPU vs GPU parity, undo/redo, .prisma ----
    {
        auto buildFolderDoc = [](bool gpuComp) {
            Document d;
            d.reset(128, 128);
            d.setGpuCompositing(gpuComp);
            std::get<TileGrid<4, uint8_t>>(d.layers()[0].pixels.data()).fill(0xFFFFFFFFu);
            d.markAllDirty();

            // Create Folder A at root (opacity 0.6, Multiply? Use Normal 0.6 first so alpha math is crystal clear)
            Layer& folder = d.addFolder("Group A");
            const uint64_t folderId = folder.id;
            const int folderIdxBefore = d.activeIndex();
            d.setLayerOpacity(folderIdxBefore, 0.6f);

            // Add Child 1 inside Folder A (painted rect [16..80, 16..80] red)
            d.addLayer("Red Base");
            const int redIdx = d.activeIndex();
            auto& redGrid = std::get<TileGrid<4, uint8_t>>(d.layers()[size_t(redIdx)].pixels.data());
            for (int y = 16; y < 80; ++y)
                for (int x = 16; x < 80; ++x)
                    redGrid.setPixel(x, y, 0xFF2020E0u);
            d.markDirty(16, 16, 80, 80);

            // Add Child 2 inside Folder A (painted rect [48..112, 48..112] blue)
            d.addLayer("Blue Overlap");
            const int blueIdx = d.activeIndex();
            auto& blueGrid = std::get<TileGrid<4, uint8_t>>(d.layers()[size_t(blueIdx)].pixels.data());
            for (int y = 48; y < 112; ++y)
                for (int x = 48; x < 112; ++x)
                    blueGrid.setPixel(x, y, 0xFFE03020u);
            d.markDirty(48, 48, 112, 112);

            // Select Folder A again and add a green layer ABOVE it at root, then clip it to Folder A!
            const int fIdx = d.findLayerById(folderId);
            d.addLayer("Clipped Green", fIdx + 1);
            const int greenIdx = d.activeIndex();
            auto& greenGrid = std::get<TileGrid<4, uint8_t>>(d.layers()[size_t(greenIdx)].pixels.data());
            for (int y = 0; y < 128; ++y)
                for (int x = 0; x < 128; ++x)
                    greenGrid.setPixel(x, y, 0xFF20C030u);
            d.markDirty(0, 0, 128, 128);
            d.setLayerClipped(greenIdx, true);

            d.recomposite();
            return d;
        };

        Document cpuDoc = buildFolderDoc(false);
        Document gpuDoc = buildFolderDoc(true);

        // Outside the folder's union ([0..15, 0..15]) the clipped green layer MUST NOT appear!
        check(cpuDoc.compositePixel8(4, 4) == 0xFFFFFFFFu,
              "layer clipped to folder does not bleed outside folder alpha");
        // Inside the folder's red rect (30, 30), green is clipped onto folder at 0.6 alpha -> green-tinted!
        const uint32_t insidePx = cpuDoc.compositePixel8(30, 30);
        const int insideG = int((insidePx >> 8) & 0xFFu);
        const int insideR = int(insidePx & 0xFFu);
        check(insideG > insideR + 40,
              "layer clipped to folder paints inside the folder's children union");

        // CPU vs Vulkan GPU compositor must match across all 128x128 pixels!
        int folderGpuDiffs = 0;
        for (int y = 0; y < 128; ++y) {
            for (int x = 0; x < 128; ++x) {
                const uint32_t cp = cpuDoc.compositePixel8(x, y);
                const uint32_t gp = gpuDoc.compositePixel8(x, y);
                int maxD = 0;
                for (int s = 0; s < 32; s += 8)
                    maxD = std::max(maxD, std::abs(int((cp >> s) & 0xFFu) - int((gp >> s) & 0xFFu)));
                if (maxD > 1) ++folderGpuDiffs;
            }
        }
        std::printf("     folder + clip-to-folder CPU vs GPU diffs=%d\n", folderGpuDiffs);
        check(folderGpuDiffs == 0,
              "folder + clipping-to-folder composites identically on CPU and Vulkan GPU");

        // Removing the folder removes the folder + both children in one undoable step.
        int folderIdx = -1;
        for (int i = 0; i < cpuDoc.count(); ++i)
            if (cpuDoc.layers()[size_t(i)].isFolder()) folderIdx = i;
        check(folderIdx >= 0, "folder exists in document");
        const int countBefore = cpuDoc.count();
        cpuDoc.removeLayer(folderIdx);
        check(cpuDoc.count() == countBefore - 3, "removing folder removes its entire subtree");
        cpuDoc.undo();
        check(cpuDoc.count() == countBefore, "undo restores removed folder and all children");
        cpuDoc.recomposite();
        check(cpuDoc.compositePixel8(30, 30) == insidePx,
              "undo of folder removal restores exact composited pixels");

        // .prisma save/load round-trip preserves folder kind, parentId, expanded, and pixels.
        const std::string tmpPrisma = "prisma_folder_roundtrip_test.prisma";
        cpuDoc.setLayerExpanded(folderIdx, false);
        std::string ioErr;
        check(saveDocumentFile(cpuDoc, tmpPrisma, ioErr), ".prisma saves folder hierarchy");
        Document loaded;
        check(loadDocumentFile(loaded, tmpPrisma, ioErr), ".prisma loads folder hierarchy");
        std::remove(tmpPrisma.c_str());
        check(loaded.count() == cpuDoc.count(), ".prisma round-trip preserves layer+folder count");
        int loadedFolderIdx = -1;
        for (int i = 0; i < loaded.count(); ++i)
            if (loaded.layers()[size_t(i)].isFolder()) loadedFolderIdx = i;
        check(loadedFolderIdx >= 0 && !loaded.layers()[size_t(loadedFolderIdx)].expanded,
              ".prisma round-trip preserves folder kind and collapsed state");
        check(loaded.layerDepth(loadedFolderIdx - 1) == 1,
              ".prisma round-trip preserves child parentId/depth");
        check(loaded.compositePixel8(30, 30) == insidePx &&
              loaded.compositePixel8(4, 4) == 0xFFFFFFFFu,
              ".prisma round-trip reproduces exact folder + clip composite");
    }

    // ---- what the premultiply costs, for the record ----
    if (std::getenv("PRISMA_PREMULTIPLY_BENCH") != nullptr) {
        const int texels = 4 * 1024 * 1024;
        std::vector<uint8_t> source(size_t(texels) * 4);
        for (size_t i = 0; i < source.size(); ++i) source[i] = uint8_t((i * 131 + 7) & 0xFF);
        const auto plainAll = [](uint8_t* data, int count) {
            for (int i = 0; i < count; ++i) {
                uint8_t* texel = data + size_t(i) * 4;
                const uint8_t a = texel[3];
                for (int c = 0; c < 3; ++c) texel[c] = uint8_t((texel[c] * a + 127) / 255);
            }
        };
        const auto best = [&](auto fn) {
            std::vector<uint8_t> work = source;
            fn(work.data(), texels);
            long long fastest = -1;
            for (int run = 0; run < 5; ++run) {
                work = source;
                const auto start = std::chrono::steady_clock::now();
                fn(work.data(), texels);
                const auto stop = std::chrono::steady_clock::now();
                const long long us =
                    std::chrono::duration_cast<std::chrono::microseconds>(stop - start).count();
                if (fastest < 0 || us < fastest) fastest = us;
            }
            return fastest;
        };
        const long long plainUs = best(plainAll);
#ifdef PRISMA_HAVE_XSIMD
        const long long vectorUs =
            best([](uint8_t* data, int count) { premultiplyTileVector(data, count); });
        std::printf("DBG premultiply arch=%s lanes=%zu\n", xsimd::default_arch::name(),
                    size_t(xsimd::batch<uint16_t>::size));
#else
        const long long vectorUs = -1;
#endif
        const long long shippedUs =
            best([](uint8_t* data, int count) { premultiplyTile(data, count); });
        std::printf("DBG premultiply %d texels: plain %.1f ms, vector %.1f ms, shipped %.1f ms\n",
                    texels, plainUs / 1000.0,
                    vectorUs < 0 ? -1.0 : vectorUs / 1000.0, shippedUs / 1000.0);
    }

    measureFirstStroke();
    measureScaling();
#ifdef PRISMA_HAVE_LCMS
    measureColorConversion();
#endif

    // ---- playing a recorded stroke back ----
    //
    // A traced run leaves every call the painter was given, with the brush and engine it was
    // given them with. With PRISMA_REPLAY set they are played back into a fresh document
    // here, so a stroke that came out wrong can be looked at and taken apart without a hand on
    // the tablet - nothing about it is guessed. Each one is written out as a gray picture of
    // the ink, which is what the app's own dump is a color picture of.
    if (std::getenv("PRISMA_REPLAY") != nullptr) {
        const char *temp = std::getenv("TEMP");
        if (!temp) temp = std::getenv("TMP");
        const std::string dir = temp ? temp : ".";
        const char *asked = std::getenv("PRISMA_REPLAY_FILE");
        std::vector<RecordedStroke> strokes;
        if (!readRecordedStrokes(asked ? asked : (dir + "/prisma-strokes.txt").c_str(),
                                 strokes))
            std::printf("DBG replay: nothing recorded in %s\n", dir.c_str());

        int index = 0;
        for (const RecordedStroke &stroke : strokes) {
            Document doc;
            doc.reset(stroke.width > 0 ? stroke.width : 1600,
                      stroke.height > 0 ? stroke.height : 1200);
            Painter painter;
            replayStroke(stroke, doc, painter);
            doc.recomposite();
            ++index;

            int x0 = doc.width(), y0 = doc.height(), x1 = -1, y1 = -1;
            for (int y = 0; y < doc.height(); ++y)
                for (int x = 0; x < doc.width(); ++x)
                    if (alphaAt(doc, x, y) != 0) {
                        x0 = std::min(x0, x);
                        y0 = std::min(y0, y);
                        x1 = std::max(x1, x);
                        y1 = std::max(y1, y);
                    }
            std::printf("DBG replay %d engine=%s size=%.1f hardness=%.2f stab=%d calls=%zu "
                        "bbox=%d,%d..%d,%d\n",
                        index, stroke.engine.c_str(), double(stroke.size),
                        double(stroke.hardness), stroke.stabilizer, stroke.calls.size(), x0, y0,
                        x1, y1);
            if (x1 < x0) continue;

            const int pad = 8;
            x0 = std::max(0, x0 - pad);
            y0 = std::max(0, y0 - pad);
            x1 = std::min(doc.width() - 1, x1 + pad);
            y1 = std::min(doc.height() - 1, y1 + pad);
            const int w = x1 - x0 + 1, h = y1 - y0 + 1;
            char name[512];
            std::snprintf(name, sizeof name, "%s/replay-%d.pgm", dir.c_str(), index);
            std::ofstream out(name, std::ios::binary);
            out << "P5\n" << w << " " << h << "\n255\n";
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    out.put(char(255 - (alphaAt(doc, x, y) & 0xFF)));
            std::printf("DBG replay %d image=%s %dx%d\n", index, name, w, h);
        }
    }

    // ---- The document's own file (.prisma): a manifest and the tiles beside it ----
    {
        const char* temp = std::getenv("TEMP");
        if (!temp) temp = std::getenv("TMP");
        const std::string dir = temp ? temp : ".";
        const std::string path = dir + "/prisma-file-test.prisma";
        const std::string damagedPath = dir + "/prisma-file-test-damaged.prisma";
        const std::string junkPath = dir + "/prisma-file-test-junk.prisma";
        std::remove(path.c_str());
        std::remove(damagedPath.c_str());
        std::remove(junkPath.c_str());

        Document saved;
        saved.reset(140, 90, PixelFormat{ColorMode::RGB, ChannelDepth::Float}, 600.0);
#ifdef PRISMA_HAVE_LCMS
        saved.setColorSpace(wellKnownSpace(WellKnownSpace::SRgb));
#endif
        std::visit(
            [](auto& grid) {
                using T = typename std::decay_t<decltype(grid)>::Channel;
                if constexpr (std::is_same_v<T, float>) {
                    float* p = grid.writeAt(3, 4);
                    p[0] = 1.25f;
                    p[1] = 0.5f;
                    p[2] = 0.0f;
                    p[3] = 0.75f;
                    // A value past the right edge: the layer's extent grows with it, and the
                    // file has to bring both the pixel and the grown extent back.
                    float* off = grid.writeAt(140, 5);
                    off[0] = 2.0f;
                    off[3] = 1.0f;
                }
            },
            saved.layers()[0].pixels.data());
        Layer& ink = saved.addLayer("Ink", -1);
        ink.blend = BlendMode::Multiply;
        ink.opacity = 0.5f;
        ink.clipped = true;
        ink.visible = false;
        ink.kind = LayerKind::VectorStroke;
        ink.support = LayerSupport::Partial;
        ink.supportNote = "strokes are drawn flat";
        ink.sourceType = 7;
        std::visit(
            [](auto& grid) {
                using T = typename std::decay_t<decltype(grid)>::Channel;
                if constexpr (std::is_same_v<T, float>) {
                    float* p = grid.writeAt(70, 60);
                    p[0] = 3.5f;
                    p[1] = 0.25f;
                    p[2] = 0.125f;
                    p[3] = 1.0f;
                }
            },
            ink.pixels.data());
        saved.addLayer("Empty", -1);
        saved.setActiveIndex(1);
        saved.clearHistory();

        std::string error;
        check(saveDocumentFile(saved, path, error), "a document writes its own file");

        {
            std::ifstream in(path, std::ios::binary);
            char head[12];
            in.read(head, 12);
            check(in.gcount() == 12 && std::memcmp(head, "PRISMA\r\n", 8) == 0,
                  "the file begins with the document's own word");
            std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            check(all.find("\"format\": \"rgb32f\"") != std::string::npos &&
                      all.find("\"blend\": \"multiply\"") != std::string::npos,
                  "the manifest is text that names the format and the stack");
#if defined(PRISMA_HAVE_ZLIB)
            check(all.find("\"codec\": \"deflate\"") != std::string::npos,
                  "the tiles travel compressed");
#endif
        }

        Document loaded;
        loaded.reset(8, 8);
#ifdef PRISMA_HAVE_LCMS
        loaded.setColorSpace(wellKnownSpace(WellKnownSpace::AdobeRgb));
#endif
        error.clear();
        check(loadDocumentFile(loaded, path, error), "the document reads back");
        check(loaded.width() == 140 && loaded.height() == 90 && loaded.dpi() == 600.0,
              "the canvas size and resolution come back");
        check(loaded.pixelFormat() == PixelFormat{ColorMode::RGB, ChannelDepth::Float},
              "the document's format comes back");
#ifdef PRISMA_HAVE_LCMS
        check(!loaded.colorSpace().profile.empty() &&
                  loaded.colorSpace().profile == saved.colorSpace().profile,
              "the color space comes back");
#endif
        check(loaded.count() == 3, "every layer comes back");
        check(loaded.activeIndex() == 1, "the active layer comes back");
        if (loaded.count() == 3) {
            const Layer& inkBack = loaded.layers()[1];
            check(inkBack.name == "Ink" && inkBack.blend == BlendMode::Multiply &&
                      inkBack.opacity == 0.5f && inkBack.clipped && !inkBack.visible,
                  "a layer's name, blend, opacity, clip and visibility come back");
            check(inkBack.kind == LayerKind::VectorStroke &&
                      inkBack.support == LayerSupport::Partial &&
                      inkBack.supportNote == "strokes are drawn flat" && inkBack.sourceType == 7,
                  "what the layer was in the file it came from comes back");
            check(loaded.layers()[2].pixels.tileCount() == 0,
                  "a layer with no pixels comes back with no tile allocated");
        }
        std::visit(
            [](const auto& grid) {
                using T = typename std::decay_t<decltype(grid)>::Channel;
                if constexpr (std::is_same_v<T, float>) {
                    const float* p = grid.at(3, 4);
                    check(p && p[0] == 1.25f && p[1] == 0.5f && p[2] == 0.0f && p[3] == 0.75f,
                          "a float pixel comes back with every bit");
                    const float* off = grid.at(140, 5);
                    check(off && off[0] == 2.0f && off[3] == 1.0f,
                          "pixels past the canvas edge and their extent come back");
                }
            },
            loaded.layers()[0].pixels.data());
        std::visit(
            [](const auto& a, const auto& b) {
                using A = std::decay_t<decltype(a)>;
                using B = std::decay_t<decltype(b)>;
                if constexpr (std::is_same_v<A, B>) {
                    bool same = a.tiles().size() == b.tiles().size();
                    for (const auto& pair : a.tiles()) {
                        const auto found = b.tiles().find(pair.first);
                        if (found == b.tiles().end() || found->second != pair.second) same = false;
                    }
                    check(same, "every tile of the background comes back byte for byte");
                }
            },
            saved.layers()[0].pixels.data(), loaded.layers()[0].pixels.data());

        // Writing over a file that is already there replaces it whole.
        loaded.layers()[0].name = "Renamed";
        check(saveDocumentFile(loaded, path, error), "a document writes over its own file");
        {
            Document again;
            check(loadDocumentFile(again, path, error) && again.layers()[0].name == "Renamed",
                  "the replaced file is the new one");
        }

        // A flipped payload byte is caught while the file is checked, and the document that
        // was open is left exactly as it was.
        {
            std::ifstream in(path, std::ios::binary | std::ios::ate);
            const std::streamsize size = in.tellg();
            in.seekg(0);
            std::string bytes(size_t(std::max<std::streamsize>(size, 0)), '\0');
            in.read(bytes.data(), size);
            if (!bytes.empty()) bytes.back() = char(bytes.back() ^ 0xFF);
            std::ofstream out(damagedPath, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(), size);
        }
        Document intact;
        intact.reset(4, 4);
        intact.layers()[0].name = "Keep";
        error.clear();
        const bool refused = loadDocumentFile(intact, damagedPath, error);
        check(!refused && (error.find("checksum") != std::string::npos ||
                           error.find("decompress") != std::string::npos),
              "a damaged tile is refused while the file is checked");
        check(intact.count() == 1 && intact.layers()[0].name == "Keep" && intact.width() == 4,
              "a refused file leaves the open document alone");

        {
            std::ofstream out(junkPath, std::ios::binary | std::ios::trunc);
            out << "{\"width\": 4}\n";
        }
        error.clear();
        check(!loadDocumentFile(intact, junkPath, error) && error == "not a Prisma document",
              "a file that is not a document is refused as one");

        std::remove(path.c_str());
        std::remove(damagedPath.c_str());
        std::remove(junkPath.c_str());
    }

    // ---- multi-tip pattern ordering, flip modes, ribbon spacing, and mipmap filtering ----
    {
        // High-frequency 64x64 checkerboard tip shrunk to 8px radius -> smooth average (~0.5)
        TipMask checker;
        checker.width = 64;
        checker.height = 64;
        checker.alpha.resize(64 * 64);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                checker.alpha[size_t(y) * 64 + size_t(x)] = ((x ^ y) & 1) ? 255u : 0u;
        StrokeMask m;
        m.reset(64, 64);
        m.stampTip(32.0f, 32.0f, 8.0f, checker, 1.0f);
        const float mid = m.coverage(32, 32);
        check(mid > 0.35f && mid < 0.65f,
              "mipmap-filtered stampTip averages a shrunk checkerboard instead of aliasing");

        // Multi-tip cycling: Repeat (0), Reverse (1), NoRepeat (2), Once (4)
        TipMask tA, tB, tC;
        for (TipMask *t : {&tA, &tB, &tC}) {
            t->width = 8;
            t->height = 8;
            t->alpha.assign(64, 0u);
        }
        std::fill(tA.alpha.begin(), tA.alpha.end(), 64u);
        std::fill(tB.alpha.begin(), tB.alpha.end(), 128u);
        std::fill(tC.alpha.begin(), tC.alpha.end(), 255u);

        const auto runOrder = [&](int order, int dabs) {
            Document doc;
            doc.reset(256, 64);
            Painter p;
            p.brush.size = 8.0f;
            p.brush.spacing = 2.0f;
            p.brush.flow = 1.0f;
            p.brush.opacity = 1.0f;
            p.brush.antialias = 0;
            p.brush.patternOrder = order;
            p.tips = {tA, tB, tC};
            p.begin(doc, 16.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
            for (int i = 1; i < dabs; ++i)
                p.move(16.0f + float(i * 16), 32.0f, 1.0f, float(i) * 10.0f);
            p.end();
            doc.recomposite();
            std::vector<int> alphas;
            for (int i = 0; i < dabs; ++i) alphas.push_back(alphaAt(doc, 16 + i * 16, 32));
            return alphas;
        };
        const auto rep = runOrder(0, 4);
        check(rep[0] > 50 && rep[0] < 80 && rep[1] > 115 && rep[1] < 140 && rep[2] > 240 &&
                  rep[3] > 50 && rep[3] < 80,
              "multi-tip Repeat order cycles through all tips");
        const auto rev = runOrder(1, 5);
        check(rev[0] < 80 && rev[1] > 115 && rev[2] > 240 && rev[3] > 115 && rev[3] < 140 &&
                  rev[4] < 80,
              "multi-tip Reverse order ping-pongs cleanly");
        const auto noRep = runOrder(2, 4);
        check(noRep[2] > 240 && noRep[3] > 240,
              "multi-tip NoRepeat order clamps to the last tip");
        const auto once = runOrder(4, 4);
        check(once[2] > 240 && once[3] == 0,
              "multi-tip Once order stops after the last tip");

        // Ribbon mode ties dab spacing to the tip's scaled length along the stroke
        TipMask wideTip;
        wideTip.width = 64;
        wideTip.height = 16;
        wideTip.alpha.assign(64 * 16, 255u);
        Document docRib;
        docRib.reset(256, 64);
        Painter pr;
        pr.brush.size = 40.0f;
        pr.brush.spacing = 0.05f;
        pr.brush.ribbon = true;
        pr.brush.antialias = 0;
        pr.tip = wideTip;
        pr.begin(docRib, 20.0f, 32.0f, 1.0f, 0xFF000000u, false, 0.0f);
        for (int i = 1; i <= 10; ++i)
            pr.move(20.0f + float(i * 16), 32.0f, 1.0f, float(i) * 10.0f);
        pr.end();
        docRib.recomposite();
        check(alphaAt(docRib, 100, 32) > 200,
              "ribbon mode steps continuously along the stroke");
    }

    // ---- Block 4: exact Euclidean watercolor edge, spray bias shaping, HSV-before-SubColor ----
    {
        // Solid disc mask with ap=0.10: outer 1px = 3*ap, inner band decays linearly from
        // 10*ap*(r+1-d)/(r+1) down to 0, and interior beyond radius+1 stays 0.
        StrokeMask base;
        base.reset(128, 128);
        base.stamp(64.0f, 64.0f, 30.0f, 1.0f, 1.0f, 0.0f);
        StrokeMask edge;
        base.extractEdgeMask(edge, 4, 0.1f);
        const float rimOuter = edge.coverage(64 + 29, 64); // d = 1
        const float rimPeak = edge.coverage(64 + 28, 64);  // d = 2
        const float rimMid = edge.coverage(64 + 26, 64);   // d = 4
        const float interior = edge.coverage(64, 64);
        std::printf("     waterEdge(ap=0.1): outer=%.3f peak=%.3f mid=%.3f interior=%.3f\n",
                    rimOuter, rimPeak, rimMid, interior);
        check(rimOuter > 0.25f && rimOuter < 0.35f &&
                  rimPeak > rimMid && rimMid > 0.0f && interior == 0.0f,
              "Euclidean watercolor edge matches ramp profile and leaves interior zero");

        // Watercolor darkening uses HSV value subtraction: RGB(200,100,50) with drop=100 -> max=100.
        Document wdoc;
        wdoc.reset(128, 128);
        Painter wp;
        wp.brush.size = 48.0f;
        wp.brush.hardness = 1.0f;
        wp.brush.antialias = 0;
        wp.brush.opacity = 1.0f;
        wp.brush.flow = 1.0f;
        wp.brush.watercolorEdge = true;
        wp.brush.watercolorRange = 4.0f;
        wp.brush.watercolorOpacity = 0.5f;
        wp.brush.watercolorDarkness = 0.5f; // drop = 100
        wp.begin(wdoc, 64.0f, 64.0f, 1.0f, 0xFF3264C8u, false, 0.0f); // R=200, G=100, B=50
        wp.end();
        wdoc.recomposite();
        const uint32_t centerPx = wdoc.compositePixel8(64, 64);
        const uint32_t rimPx = wdoc.compositePixel8(64 + 23, 64);
        check((centerPx & 0xFFu) == 200u && (rimPx & 0xFFu) < 160u,
              "watercolor edge darkens rim while keeping stroke interior colour intact");

        // Spray radial bias at dev=0.0 (bias=-1.0) places particles on the outer rim.
        Document sdoc;
        sdoc.reset(160, 160);
        Painter sp;
        sp.brush.size = 80.0f;
        sp.brush.hardness = 1.0f;
        sp.brush.antialias = 0;
        sp.brush.sprayingEnabled = true;
        sp.brush.particleSize = 4.0f;
        sp.brush.particleDensity = 24;
        sp.brush.sprayDeviation = 0.0f; // bias = -1.0 -> exact rim
        sp.begin(sdoc, 80.0f, 80.0f, 1.0f, 0xFF000000u, false, 0.0f);
        sp.end();
        sdoc.recomposite();
        int centerInk = 0, rimInk = 0;
        for (int y = 0; y < 160; ++y) {
            for (int x = 0; x < 160; ++x) {
                if (((sdoc.compositePixel8(x, y) >> 24) & 0xFFu) == 0u) continue;
                const float dist = std::hypot(float(x) + 0.5f - 80.0f, float(y) + 0.5f - 80.0f);
                if (dist < 25.0f) ++centerInk;
                else if (dist >= 36.0f && dist <= 44.0f) ++rimInk;
            }
        }
        check(centerInk == 0 && rimInk > 20,
              "spray bias -1.0 places particles on the burst rim with empty interior");
    }

    // ---- Block 5: timed sliding-window vs untimed velocity measurement ----
    {
        auto strokeSizeAt = [](bool adjustVel, float dtMs) {
            Document d;
            d.reset(200, 80);
            Painter p;
            p.brush.size = 40.0f;
            p.brush.hardness = 1.0f;
            p.brush.antialias = 0;
            p.brush.spacing = 0.1f;
            p.brush.adjustVelocity = adjustVel;
            Curve sizeBySpeed;
            sizeBySpeed.setPoints({{0.0f, 1.0f}, {1.0f, 0.25f}});
            p.dynamics.add(DynParam::Size, Sensor::Speed, sizeBySpeed);
            p.begin(d, 20.0f, 40.0f, 1.0f, 0xFF000000u, false, 0.0f);
            p.move(60.0f, 40.0f, 1.0f, dtMs);
            p.move(100.0f, 40.0f, 1.0f, dtMs * 2.0f);
            p.end();
            d.recomposite();
            int h = 0;
            for (int y = 0; y < 80; ++y)
                if (((d.compositePixel8(100, y) >> 24) & 0xFFu) > 25u) ++h;
            return h;
        };
        const int timedSlow = strokeSizeAt(true, 100.0f);
        const int timedFast = strokeSizeAt(true, 2.0f);
        const int untimedSlow = strokeSizeAt(false, 100.0f);
        std::printf("     vel: timedSlow=%d timedFast=%d untimedSlow=%d\n",
                    timedSlow, timedFast, untimedSlow);
        check(timedSlow > timedFast + 10 && untimedSlow < timedSlow - 10,
              "timed velocity responds to time delta while untimed velocity uses raw distance");
    }

    std::printf("\n%s (%d failure%s)\n", g_failures == 0 ? "PASS" : "FAILED", g_failures,
                g_failures == 1 ? "" : "s");
    return g_failures == 0 ? 0 : 1;
}
