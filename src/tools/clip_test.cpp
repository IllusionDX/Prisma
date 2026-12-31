// Headless checks for the .clip reader: the container, the embedded database, the layer
// tree the reader builds from a fixture - kind, support, note and flags - and the pixels of
// its raster layers.

#include "paint/clip/clipcontainer.h"
#include "paint/clip/clipreader.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace prisma;

namespace {

int g_failures = 0;

void check(bool condition, const char* what) {
    if (condition) {
        std::printf("ok   %s\n", what);
    } else {
        std::printf("FAIL %s\n", what);
        ++g_failures;
    }
}

bool sameText(const std::string& value, const char* expected) {
    return value == expected;
}

const ClipLayer* findLayer(const ClipImport& imported, const std::string& name) {
    for (const ClipLayer& layer : imported.layers)
        if (layer.name == name) return &layer;
    return nullptr;
}

bool pixelIs(const ClipImage& image, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (image.empty() || x < 0 || y < 0 || x >= image.width || y >= image.height) return false;
    const uint8_t* p = image.scanLine(y) + x * 4;
    return p[0] == r && p[1] == g && p[2] == b && p[3] == a;
}

// Writes `bytes` to a fresh file in the temporary directory and returns its path.
std::string writeTemp(const std::string& name, const std::vector<uint8_t>& bytes) {
    const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    return path.string();
}

// A container with one chunk of the given tag and payload.
std::vector<uint8_t> makeContainer(const std::string& tag, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> bytes;
    auto pushBig = [&bytes](uint64_t value) {
        for (int shift = 56; shift >= 0; shift -= 8)
            bytes.push_back(uint8_t(value >> shift));
    };
    bytes.insert(bytes.end(), {'C', 'S', 'F', 'C', 'H', 'U', 'N', 'K'});
    pushBig(24 + 16 + payload.size());
    pushBig(24);
    bytes.insert(bytes.end(), tag.begin(), tag.end());
    pushBig(payload.size());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

} // namespace

int main(int argc, char** argv) {
    // `clip_test --dump <file>...` prints what the reader makes of each file, for looking at
    // real documents without the fixture's expectations.
    if (argc > 1 && std::string(argv[1]) == "--dump") {
        for (int i = 2; i < argc; ++i) {
            ClipImport imported;
            std::string error;
            if (!ClipReader::read(argv[i], imported, error)) {
                std::printf("%s: %s\n", argv[i], error.c_str());
                ++g_failures;
                continue;
            }
            std::printf("%s: %dx%d, %zu layers\n", argv[i], imported.width, imported.height,
                        imported.layers.size());
            for (const ClipLayer& layer : imported.layers) {
                std::printf("  %-24s kind=%d support=%d %s", layer.name.c_str(), int(layer.kind),
                            int(layer.support), layer.note.c_str());
                if (!layer.image.empty())
                    std::printf("  [image %dx%d at %d,%d]", layer.image.width, layer.image.height,
                                layer.originX, layer.originY);
                std::printf("\n");
            }
        }
        return g_failures != 0 ? 1 : 0;
    }

    // `clip_test --raw <file.clip> <layer> <out>` writes one layer's decoded pixels as raw
    // straight RGBA, row by row, for comparing against another decoder.
    if (argc > 4 && std::string(argv[1]) == "--raw") {
        ClipImport imported;
        std::string error;
        if (!ClipReader::read(argv[2], imported, error)) {
            std::printf("%s: %s\n", argv[2], error.c_str());
            return 1;
        }
        const ClipLayer* layer = findLayer(imported, argv[3]);
        if (layer == nullptr) {
            std::printf("%s: no layer named %s\n", argv[2], argv[3]);
            return 1;
        }
        if (layer->image.empty()) {
            std::printf("%s: layer %s has no pixels\n", argv[2], argv[3]);
            return 1;
        }
        std::ofstream out(argv[4], std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(layer->image.rgba.data()),
                  std::streamsize(layer->image.rgba.size()));
        std::printf("%dx%d at %d,%d\n", layer->image.width, layer->image.height, layer->originX,
                    layer->originY);
        return 0;
    }

    const std::string fixture =
        argc > 1 ? std::string(argv[1]) : std::string(PRISMA_FIXTURE_DIR) + "/layers.clip";

    // ---- the container ----
    {
        ClipContainer container;
        std::string error;
        check(container.open(fixture, error), "the fixture opens as a CSFCHUNK container");
        check(container.chunks().size() == 5 && container.chunks()[0].tag == "CHNKSQLi",
              "the fixture is a database chunk and four external cells");
        const ClipChunk* chunk = container.find("CHNKSQLi");
        check(chunk != nullptr && container.find("CHNKOther") == nullptr,
              "find returns the chunk by tag and null for one that is not there");
        int cells = 0;
        for (const ClipChunk& each : container.chunks())
            if (each.tag == "CHNKExta") ++cells;
        check(cells == 4, "every CHNKExta chunk is indexed as a cell");
    }
    {
        ClipContainer container;
        std::string error;
        check(!container.open(fixture + ".missing", error) && !error.empty(),
              "a missing file fails with a reason");
    }
    {
        std::ifstream file(fixture, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),
                                   std::istreambuf_iterator<char>());
        bytes.resize(bytes.size() - 100);
        const std::string path = writeTemp("prisma_clip_test_truncated.clip", bytes);
        ClipImport out;
        std::string error;
        check(!ClipReader::read(path, out, error) && error.find("bytes") != std::string::npos,
              "a truncated container fails naming the size the header declares");
        std::filesystem::remove(path);
    }
    {
        const std::string path = writeTemp("prisma_clip_test_nochunk.clip",
                                           makeContainer("CHNKOTHR", {1, 2, 3, 4}));
        ClipImport out;
        std::string error;
        check(!ClipReader::read(path, out, error) && error.find("CHNKSQLi") != std::string::npos,
              "a container without the database chunk fails naming what is missing");
        std::filesystem::remove(path);
    }

    // ---- the layer tree the fixture asks for ----
    ClipImport imported;
    std::string error;
    check(ClipReader::read(fixture, imported, error), "the fixture reads");
    check(imported.width == 320 && imported.height == 200, "the canvas comes from the Canvas row");
    check(imported.resolution == 300.0, "the resolution comes from the Canvas row");
    check(sameText(imported.version, "1.1.0"), "the version comes from the Project row");

    const char* expectedOrder[] = {"Paper",  "Raster", "Masked", "Stroke", "Balloon",
                                   "Fill",   "Text",   "Gradient", "Tone 3", "Material",
                                   "Hidden", "Glow",   "Weird",  "Inside", "Folder A"};
    check(imported.layers.size() == 15, "the tree has every layer of the fixture");
    bool orderMatches = imported.layers.size() == 15;
    for (size_t i = 0; orderMatches && i < imported.layers.size(); ++i)
        orderMatches = imported.layers[i].name == expectedOrder[i];
    check(orderMatches, "bottom-first, with a folder after its own children");

    const ClipLayer* layer = findLayer(imported, "Paper");
    check(layer != nullptr && layer->kind == LayerKind::Paper && layer->support == LayerSupport::None
              && layer->note == "paper not implemented" && layer->visible
              && layer->opacity == 1.0f && layer->blend == BlendMode::Normal && layer->type == 1584,
          "a paper layer: visible, opaque, normal, not rendered yet");

    layer = findLayer(imported, "Raster");
    check(layer != nullptr && layer->kind == LayerKind::Raster && layer->support == LayerSupport::Full
              && layer->note.empty(),
          "a raster layer is read whole: its pixels come from its render offscreen");
    check(layer != nullptr && layer->opacity == 0.5f, "the stored opacity 128 reads as 0.5");
    check(layer != nullptr && layer->blend == BlendMode::Overlay,
          "stored composite 14 maps to Prisma's Overlay");
    check(layer != nullptr && layer->image.width == 5 && layer->image.height == 3
              && layer->originX == 4 && layer->originY == 1,
          "the offscreen is 5x3 and lands at the layer's offset plus the offscreen's");
    check(layer != nullptr && layer->image.rgba.size() == 15 * 4
              && pixelIs(layer->image, 0, 0, 0, 0, 40, 200)
              && pixelIs(layer->image, 3, 0, 60, 0, 64, 100)
              && pixelIs(layer->image, 2, 2, 40, 40, 56, 200),
          "a painted tile decodes to straight RGBA, its buffer stored blue first");
    check(layer != nullptr && pixelIs(layer->image, 4, 0, 0, 0, 0, 0)
              && pixelIs(layer->image, 4, 2, 0, 0, 0, 0),
          "the empty tile of the grid keeps the transparent default fill");

    layer = findLayer(imported, "Masked");
    check(layer != nullptr && layer->kind == LayerKind::Raster
              && layer->support == LayerSupport::Partial && layer->note == "mask not implemented"
              && layer->image.empty(),
          "a raster layer with a mask is read but the mask is named as missing");

    layer = findLayer(imported, "Stroke");
    check(layer != nullptr && layer->kind == LayerKind::VectorStroke
              && layer->note == "vector stroke not implemented",
          "a vector row with a stroke index is a vector stroke layer");
    layer = findLayer(imported, "Balloon");
    check(layer != nullptr && layer->kind == LayerKind::VectorBalloon
              && layer->note == "vector balloon not implemented",
          "a vector row of type 1 is a balloon layer");
    layer = findLayer(imported, "Fill");
    check(layer != nullptr && layer->kind == LayerKind::VectorFill
              && layer->note == "vector fill not implemented",
          "a vector row with only a fill index is a vector fill layer");

    layer = findLayer(imported, "Text");
    check(layer != nullptr && layer->kind == LayerKind::Text && layer->note == "text not implemented",
          "a non-vector type 0 row is a text layer");
    layer = findLayer(imported, "Gradient");
    check(layer != nullptr && layer->kind == LayerKind::GradientFill
              && layer->note == "gradient fill not implemented",
          "type 3 is a gradient fill layer");
    layer = findLayer(imported, "Tone 3");
    check(layer != nullptr && layer->kind == LayerKind::Correction
              && layer->note == "correction kind 3 not implemented",
          "a correction layer names the kind its FilterLayerInfo carries");
    layer = findLayer(imported, "Material");
    check(layer != nullptr && layer->kind == LayerKind::ImageMaterial
              && layer->note == "image material not implemented",
          "a row with a ResizableImageInfo blob is an image material layer");

    layer = findLayer(imported, "Hidden");
    check(layer != nullptr && !layer->visible && layer->kind == LayerKind::Raster
              && layer->support == LayerSupport::Full && layer->note.empty(),
          "a visibility word without bit 0 is hidden");
    check(layer != nullptr && layer->image.width == 2 && layer->image.height == 1
              && pixelIs(layer->image, 0, 0, 250, 0, 0, 255)
              && pixelIs(layer->image, 1, 0, 250, 0, 0, 255),
          "a hidden layer's pixels are still read");
    layer = findLayer(imported, "Glow");
    check(layer != nullptr && layer->blend == BlendMode::Normal
              && layer->support == LayerSupport::Partial
              && layer->note == "blend mode 10 has no equivalent",
          "a blend word with no Prisma mode lands on Normal and says so");
    layer = findLayer(imported, "Weird");
    check(layer != nullptr && layer->kind == LayerKind::Unknown && layer->type == 77
              && layer->note == "unknown layer type 77",
          "an unknown type word is kept as it was read");
    layer = findLayer(imported, "Inside");
    check(layer != nullptr && layer->kind == LayerKind::Raster && layer->support == LayerSupport::Full
              && layer->image.width == 3 && layer->image.height == 2 && layer->originX == 0
              && layer->originY == 0 && pixelIs(layer->image, 0, 0, 50, 60, 70, 255)
              && pixelIs(layer->image, 2, 1, 70, 70, 70, 255),
          "a raster layer inside a folder reads its pixels too");
    layer = findLayer(imported, "Folder A");
    check(layer != nullptr && layer->kind == LayerKind::Folder
              && layer->support == LayerSupport::Partial && layer->note == "grouping is flattened",
          "a folder is represented but its grouping is named as flattened");

    check(imported.report.layers == 15 && imported.report.full == 3
              && imported.report.partial == 3 && imported.report.unsupported == 9,
          "the report counts the layers by support");
    check(imported.report.notes.size() == 12,
          "the report has one line per layer that is not Full");
    check(!imported.report.notes.empty()
              && imported.report.notes.back() == "Folder A: grouping is flattened",
          "the report lines read 'Name: note'");

    if (g_failures != 0) {
        std::printf("%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("all checks passed\n");
    return 0;
}
