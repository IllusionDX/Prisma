#include "paint/brushengine.h"

#include "paint/raster/rasterbackend.h"
#include "paint/strokemask.h"

#include <unordered_map>

namespace prisma {

namespace {

// The classic engine: the round soft/hard stamp the program has always painted
// with. Delegates round dab batches to the active BrushRasterBackend (Scalar,
// AVX2 8-wide SIMD, or OpenGL 4.6 Compute Shader) so all backends stay strictly
// interchangeable and numerically equivalent.
class ClassicEngine : public BrushEngine {
public:
    const char *id() const override { return kDefaultEngineId; }

    void begin(const StrokeContext &context) override {
        mask_ = &context.mask;
        brush_ = &context.brush;
        tip_ = context.tip && context.tip->valid() ? context.tip : nullptr;
        raster_ = context.raster;
    }

    IntRect dab(const Dab &d) override {
        if (!mask_ || !brush_) return {};
        const DabTexture texture = brush_->dabTexture(d.textureDepth, d.flow);
        const float aa = dabAntialias(d.radius, brush_->hardness, brush_->antialias);
        if (tip_) {
            const bool simpleTip = d.aspect >= 0.999f && !d.flipH && !d.flipV && !texture.usesExtendedParams();
            if (raster_ && simpleTip)
                return raster_->stampTip(*mask_, d.x, d.y, d.radius, tip_->alpha.data(),
                                         tip_->width, tip_->height, d.flow, d.angle, texture);
            return mask_->stampTip(d.x, d.y, d.radius, tip_->alpha.data(), tip_->width,
                                   tip_->height, d.flow, d.angle, texture, d.aspect, d.flipH, d.flipV);
        }
        if (d.aspect < 0.999f) {
            return mask_->stampEllipse(d.x, d.y, d.radius, d.aspect, d.angle, brush_->hardness,
                                       d.flow, aa, texture);
        }
        if (texture.usesExtendedParams()) {
            return mask_->stamp(d.x, d.y, d.radius, brush_->hardness, d.flow, aa, texture);
        }
        // The raster batch contract is a single band: a hard disc with its AA rim. A soft
        // dab carries the hardness profile and stamps through the reference path.
        if (raster_ && brush_->hardness >= 0.99999999f) {
            const PreparedDab pd = prepareRoundDab(d.x, d.y, d.radius, brush_->hardness,
                                                   d.flow, aa);
            if (pd.empty()) return {};
            return raster_->stampRoundBatch(*mask_, &pd, 1, texture);
        }
        return mask_->stamp(d.x, d.y, d.radius, brush_->hardness, d.flow, aa, texture);
    }

    IntRect dabBatch(const Dab *dabs, size_t count) override {
        if (!mask_ || !brush_ || !dabs || count == 0) return {};
        const DabTexture texture = brush_->dabTexture();
        if (tip_ || !raster_ || brush_->thickness < 0.999f || texture.usesExtendedParams() ||
            brush_->hardness < 0.99999999f) {
            return BrushEngine::dabBatch(dabs, count);
        }
        // A batch is stamped under one texture: a dab whose dynamics changed the depth
        // takes the per-dab path instead.
        for (size_t i = 0; i < count; ++i) {
            if (dabs[i].textureDepth != 1.0f) return BrushEngine::dabBatch(dabs, count);
        }

        prepared_.clear();
        prepared_.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            const Dab &d = dabs[i];
            const float aa = dabAntialias(d.radius, brush_->hardness, brush_->antialias);
            const PreparedDab pd = prepareRoundDab(d.x, d.y, d.radius, brush_->hardness, d.flow, aa);
            if (!pd.empty())
                prepared_.push_back(pd);
        }
        if (prepared_.empty()) return {};
        return raster_->stampRoundBatch(*mask_, prepared_.data(), prepared_.size(), texture);
    }

    void end() override {
        mask_ = nullptr;
        brush_ = nullptr;
        tip_ = nullptr;
        raster_ = nullptr;
    }

private:
    StrokeMask *mask_ = nullptr;
    // Live for the stroke: the painter's brush outlives every dab, so reading it
    // here is the same as reading it in the stamp loop used to be.
    const Brush *brush_ = nullptr;
    const TipMask *tip_ = nullptr;
    BrushRasterBackend *raster_ = nullptr;
    std::vector<PreparedDab> prepared_;
};

std::unique_ptr<BrushEngine> makeClassic() { return std::make_unique<ClassicEngine>(); }

struct Entry {
    std::string id;
    EngineRegistry::Factory make;
};

// The table, with the classic engine always in it. A function-local static, so a
// registration from another translation unit cannot run before it exists, and so
// the engines that are built in decide the order by the order they register.
std::vector<Entry> &table() {
    static std::vector<Entry> list = {{kDefaultEngineId, &makeClassic}};
    return list;
}

const Entry *find(const std::string &id) {
    for (const Entry &entry : table())
        if (id == entry.id) return &entry;
    return nullptr;
}

} // namespace

void EngineRegistry::add(const char *id, Factory factory) {
    if (!id || !factory || find(id)) return;   // an id is written once and never replaced
    table().push_back({id, factory});
}

bool EngineRegistry::known(const std::string &id) { return find(id) != nullptr; }

std::unique_ptr<BrushEngine> EngineRegistry::create(const std::string &id) {
    const Entry *entry = find(id);
    if (!entry) entry = find(kDefaultEngineId);
    return entry->make();
}

bool EngineRegistry::needsSamples(const std::string &id) {
    static std::unordered_map<std::string, bool> answers;
    const auto it = answers.find(id);
    if (it != answers.end()) return it->second;
    const std::unique_ptr<BrushEngine> engine = create(id);
    const bool needs = engine && engine->needsSamples();
    answers.emplace(id, needs);
    return needs;
}

} // namespace prisma
