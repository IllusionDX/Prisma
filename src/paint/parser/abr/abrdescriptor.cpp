// The `desc` block of a Photoshop brush file: an object descriptor that names each
// preset, points it at the tip it stamps, and carries the whole dynamics panel.
//
// The value tags are Photoshop's own: a `bool`, a `long`, a `doub`, a `UntF` (a
// unit tag and a double), a `TEXT` Unicode string, an `enum` (a type and a value
// id), a `VlLs` list, an `Objc` descriptor and a `tdta` blob. Anything else ends
// the walk, which is what keeps a format change from being read as data.

#include "paint/parser/abr/abrdescriptor.h"

#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace prisma {
namespace abr {

namespace {

constexpr uint32_t kMaxItems = 1u << 20;

// A Photoshop id: a length and that many bytes; a length of zero means the next
// four bytes are the id itself.
bool readId(Cursor &c, std::string &out) {
    const uint32_t len = c.u32();
    const size_t n = len == 0 ? 4 : len;
    if (!c.ok || n > (size_t(1) << 20)) return false;
    const uint8_t *p = nullptr;
    if (!c.take(n, p)) return false;
    out.assign(reinterpret_cast<const char *>(p), n);
    return true;
}

// A Unicode string: a count of UTF-16 units (the trailing null included), then the
// units big-endian.
bool readUnicode(Cursor &c, std::string &out) {
    const uint32_t units = c.u32();
    if (!c.ok || units > (size_t(1) << 20)) return false;
    std::u16string s;
    s.reserve(units);
    for (uint32_t i = 0; i < units; ++i) {
        const uint16_t u = c.u16();
        if (!c.ok) return false;
        s.push_back(char16_t(u));
    }
    if (!s.empty() && s.back() == 0) s.pop_back();
    out.clear();
    for (size_t i = 0; i < s.size(); ++i) {
        uint32_t cp = s[i];
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size()) {
            const uint32_t lo = s[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if (cp < 0x80) {
            out.push_back(char(cp));
        } else if (cp < 0x800) {
            out.push_back(char(0xC0 | (cp >> 6)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(char(0xE0 | (cp >> 12)));
            out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(char(0xF0 | (cp >> 18)));
            out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        }
    }
    return true;
}

// Walks past one value. False on an unknown tag, which gives up on the block.
bool skipValue(Cursor &c, const char *tag, int depth) {
    if (depth > 64) return false;
    const auto is = [&](const char *v) { return std::memcmp(tag, v, 4) == 0; };
    if (is("bool")) return c.skip(1);
    if (is("long")) return c.skip(4);
    if (is("doub")) return c.skip(8);
    if (is("UntF")) return c.skip(12);
    if (is("TEXT")) {
        std::string s;
        return readUnicode(c, s);
    }
    if (is("enum")) {
        std::string s;
        return readId(c, s) && readId(c, s);
    }
    if (is("tdta")) {
        const uint32_t len = c.u32();
        return c.ok && len <= (size_t(1) << 24) && c.skip(len);
    }
    if (is("VlLs")) {
        const uint32_t count = c.u32();
        if (!c.ok || count > kMaxItems) return false;
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t *p = nullptr;
            if (!c.take(4, p)) return false;
            if (!skipValue(c, reinterpret_cast<const char *>(p), depth + 1)) return false;
        }
        return true;
    }
    if (is("Objc")) {
        std::string s;
        if (!readUnicode(c, s) || !readId(c, s)) return false;
        const uint32_t count = c.u32();
        if (!c.ok || count > kMaxItems) return false;
        for (uint32_t i = 0; i < count; ++i) {
            if (!readId(c, s)) return false;
            const uint8_t *p = nullptr;
            if (!c.take(4, p)) return false;
            if (!skipValue(c, reinterpret_cast<const char *>(p), depth + 1)) return false;
        }
        return true;
    }
    return false;
}

// The head of a descriptor: its class name and class id. Photoshop writes it three
// ways, and the first word says which.
bool readDescHeader(Cursor &c) {
    const size_t start = c.p;
    const uint32_t first = c.u32();
    if (!c.ok) return false;
    std::string s;
    if (first == 0) {
        const uint32_t next = c.u32();
        if (!c.ok) return false;
        return next == 0 ? c.skip(4) : c.skip(next);
    }
    if (first == 1) {
        const uint16_t ch = c.u16();
        if (!c.ok) return false;
        if (ch == 0) return readId(c, s);
        c.p = start + 4;   // not a name after all: walk from past the first word
        return readId(c, s);
    }
    return readUnicode(c, s) && readId(c, s);
}

AbrControl controlFrom(int index) {
    switch (index) {
    case 0: return AbrControl::Off;
    case 1: return AbrControl::Fade;
    case 2: return AbrControl::Pressure;
    case 3: return AbrControl::Tilt;
    case 4: return AbrControl::StylusWheel;
    case 5: return AbrControl::Rotation;
    case 6: return AbrControl::InitialDirection;
    case 7: return AbrControl::Direction;
    default: return AbrControl::Unknown;
    }
}

std::optional<std::string> optionalString(const std::string &s) {
    return s.empty() ? std::nullopt : std::optional<std::string>(s);
}

// A `brVr` block: the numeric control, the fade it runs, and its jitter.
AbrDynamic readDynamic(Cursor &c) {
    AbrDynamic out;
    std::string s;
    if (!readUnicode(c, s) || !readId(c, s)) return out;
    const uint32_t count = c.u32();
    if (!c.ok || count > kMaxItems) return out;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *p = nullptr;
        if (!readId(c, s) || !c.take(4, p)) return out;
        if (s == "bVTy" && std::memcmp(p, "long", 4) == 0) {
            out.control = controlFrom(c.i32());
        } else if (s == "fStp" && std::memcmp(p, "long", 4) == 0) {
            out.fadeSteps = c.i32();
        } else if (s == "jitter" && std::memcmp(p, "UntF", 4) == 0) {
            out.jitterPct = c.unitFloat();
        } else if (!skipValue(c, reinterpret_cast<const char *>(p), 1)) {
            return out;
        }
    }
    return out;
}

// The inner brush of a preset or a dual brush, before its fields are placed.
struct InnerBrush {
    std::string uuid;
    std::string classId;
    std::optional<double> spacingPct;
    std::optional<double> diameterPx;
    std::optional<AbrComputedTip> computed;
    std::optional<double> angleDeg;        // static, for a sampled tip
    std::optional<double> roundnessPct;
    std::optional<bool> flipX;
    std::optional<bool> flipY;
    std::optional<int> shapeTip;
};

bool readInnerBrush(Cursor &c, InnerBrush &out) {
    std::string s;
    if (!readUnicode(c, s) || !readId(c, out.classId)) return false;
    const bool computed = out.classId == "computedBrush";
    AbrComputedTip geometry;
    const uint32_t count = c.u32();
    if (!c.ok || count > kMaxItems) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *p = nullptr;
        if (!readId(c, s) || !c.take(4, p)) return false;
        const char *tag = reinterpret_cast<const char *>(p);
        const auto is = [&](const char *v) { return std::memcmp(tag, v, 4) == 0; };
        if (s == "sampledData" && is("TEXT")) {
            if (!readUnicode(c, out.uuid)) return false;
        } else if (s == "Spcn" && is("UntF")) {
            out.spacingPct = c.unitFloat();
        } else if (s == "Dmtr" && is("UntF")) {
            const double value = c.unitFloat();
            out.diameterPx = value;
            if (computed) geometry.diameterPx = value;
        } else if (s == "Hrdn" && is("UntF")) {
            if (computed) geometry.hardnessPct = c.unitFloat();
            else if (!skipValue(c, tag, 1)) return false;
        } else if (s == "Angl" && is("UntF")) {
            const double value = c.unitFloat();
            if (computed) geometry.angleDeg = value;
            else out.angleDeg = value;
        } else if (s == "Rndn" && is("UntF")) {
            const double value = c.unitFloat();
            if (computed) geometry.roundnessPct = value;
            else out.roundnessPct = value;
        } else if (s == "flipX" && is("bool") && !computed) {
            out.flipX = c.u8() != 0;
        } else if (s == "flipY" && is("bool") && !computed) {
            out.flipY = c.u8() != 0;
        } else if (s == "Shp ") {
            if (is("long")) out.shapeTip = c.i32();
            else if (!skipValue(c, tag, 1)) return false;
        } else if (!skipValue(c, tag, 1)) {
            return false;
        }
    }
    if (computed) out.computed = geometry;
    return true;
}

// Places an inner brush on the preset: its uuid when the preset has none, and the
// tip fields the preset shares with it.
void placeInner(AbrDescriptor &d, const InnerBrush &inner) {
    d.tipClass = optionalString(inner.classId);
    if (inner.spacingPct) d.spacingPct = inner.spacingPct;
    if (inner.diameterPx) d.diameterPx = inner.diameterPx;
    if (inner.computed) d.computed = inner.computed;
    if (inner.angleDeg) d.tipAngleDeg = inner.angleDeg;
    if (inner.roundnessPct) d.tipRoundnessPct = inner.roundnessPct;
    if (inner.flipX) d.tipFlipX = inner.flipX;
    if (inner.flipY) d.tipFlipY = inner.flipY;
    if (inner.shapeTip) d.shapeTip = inner.shapeTip;
}

void readTexture(Cursor &c, AbrDescriptor &d) {
    std::string s;
    if (!readUnicode(c, s) || !readId(c, s)) return;
    const uint32_t count = c.u32();
    if (!c.ok || count > kMaxItems) return;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *p = nullptr;
        if (!readId(c, s) || !c.take(4, p)) return;
        const auto is = [&](const char *v) { return std::memcmp(p, v, 4) == 0; };
        if (s == "Nm  " && is("TEXT")) {
            std::string name;
            if (!readUnicode(c, name)) return;
            d.texturePatternName = name;
        } else if (s == "Idnt" && is("TEXT")) {
            std::string id;
            if (!readUnicode(c, id)) return;
            d.texturePatternId = id;
        } else if (!skipValue(c, reinterpret_cast<const char *>(p), 1)) {
            return;
        }
    }
}

void readDualBrush(Cursor &c, AbrDescriptor &d) {
    AbrDualBrush &dual = d.dual;
    std::string s;
    if (!readUnicode(c, s) || !readId(c, s)) return;
    const uint32_t count = c.u32();
    if (!c.ok || count > kMaxItems) return;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *p = nullptr;
        if (!readId(c, s) || !c.take(4, p)) return;
        const char *tag = reinterpret_cast<const char *>(p);
        const auto is = [&](const char *v) { return std::memcmp(tag, v, 4) == 0; };
        if (s == "useDualBrush" && is("bool")) {
            d.useDualBrush = c.u8() != 0;
        } else if (s == "Brsh" && is("Objc")) {
            InnerBrush inner;
            if (!readInnerBrush(c, inner)) return;
            dual.uuid = optionalString(inner.uuid);
            if (inner.spacingPct) dual.spacingPct = inner.spacingPct;
            if (inner.diameterPx) dual.diameterPx = inner.diameterPx;
            if (inner.computed) dual.computed = inner.computed;
            if (inner.angleDeg) dual.angleDeg = inner.angleDeg;
            if (inner.roundnessPct) dual.roundnessPct = inner.roundnessPct;
            if (inner.flipX) dual.tipFlipX = inner.flipX;
            if (inner.flipY) dual.tipFlipY = inner.flipY;
        } else if (s == "useScatter" && is("bool")) {
            dual.useScatter = c.u8() != 0;
        } else if (s == "scatterDynamics" && is("Objc")) {
            dual.scatter = readDynamic(c);
        } else if (s == "countDynamics" && is("Objc")) {
            dual.count = readDynamic(c);
        } else if (s == "Cnt " && is("doub")) {
            double value = 0;
            if (!c.f64(value)) return;
            dual.scatterCount = value;
        } else if (s == "bothAxes" && is("bool")) {
            dual.scatterBothAxes = c.u8() != 0;
        } else if (s == "Spcn" && is("UntF")) {
            dual.scatterSpacingPct = c.unitFloat();
        } else if (s == "BlnM" && is("enum")) {
            std::string type;
            std::string value;
            if (!readId(c, type) || !readId(c, value)) return;
            dual.blendMode = value;
        } else if (s == "Flip" && is("bool")) {
            dual.flip = c.u8() != 0;
        } else if (!skipValue(c, tag, 1)) {
            return;
        }
    }
}

bool readPreset(Cursor &c, Preset &out) {
    AbrDescriptor &d = out.descriptor;
    std::string s;
    if (!readUnicode(c, s) || !readId(c, s)) return false;
    const uint32_t count = c.u32();
    if (!c.ok || count > kMaxItems) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *p = nullptr;
        if (!readId(c, s) || !c.take(4, p)) return false;
        const char *tag = reinterpret_cast<const char *>(p);
        const auto is = [&](const char *v) { return std::memcmp(tag, v, 4) == 0; };
        if (s == "Nm  " && is("TEXT")) {
            if (!readUnicode(c, out.name)) return false;
        } else if (s == "sampledData" && is("TEXT")) {
            if (!readUnicode(c, out.uuid)) return false;
        } else if (s == "Brsh" && is("Objc")) {
            InnerBrush inner;
            if (!readInnerBrush(c, inner)) return false;
            if (out.uuid.empty()) out.uuid = inner.uuid;
            placeInner(d, inner);
        } else if (s == "dualBrush" && is("Objc")) {
            readDualBrush(c, d);
        } else if (s == "useTipDynamics" && is("bool")) {
            d.useTipDynamics = c.u8() != 0;
        } else if (s == "useScatter" && is("bool")) {
            d.useScatter = c.u8() != 0;
        } else if (s == "usePaintDynamics" && is("bool")) {
            d.usePaintDynamics = c.u8() != 0;
        } else if (s == "useTexture" && is("bool")) {
            d.useTexture = c.u8() != 0;
        } else if (s == "useColorDynamics" && is("bool")) {
            d.useColorDynamics = c.u8() != 0;
        } else if (s == "useBrushPose" && is("bool")) {
            d.useBrushPose = c.u8() != 0;
        } else if (s == "brushProjection" && is("bool")) {
            d.brushProjection = c.u8() != 0;
        } else if (s == "szVr" && is("Objc")) {
            d.size = readDynamic(c);
        } else if (s == "angleDynamics" && is("Objc")) {
            d.angle = readDynamic(c);
        } else if (s == "roundnessDynamics" && is("Objc")) {
            d.roundness = readDynamic(c);
        } else if (s == "scatterDynamics" && is("Objc")) {
            d.scatter = readDynamic(c);
        } else if (s == "countDynamics" && is("Objc")) {
            d.count = readDynamic(c);
        } else if (s == "opVr" && is("Objc")) {
            d.opacity = readDynamic(c);
        } else if (s == "prVr" && is("Objc")) {
            d.flow = readDynamic(c);
        } else if (s == "wtVr" && is("Objc")) {
            d.wetness = readDynamic(c);
        } else if (s == "mxVr" && is("Objc")) {
            d.mix = readDynamic(c);
        } else if (s == "clVr" && is("Objc")) {
            d.colorForegroundBackground = readDynamic(c);
        } else if (s == "textureDepthDynamics" && is("Objc")) {
            d.textureDepth = readDynamic(c);
        } else if (s == "minimumDiameter" && is("UntF")) {
            d.minimumDiameterPct = c.unitFloat();
        } else if (s == "minimumRoundness" && is("UntF")) {
            d.minimumRoundnessPct = c.unitFloat();
        } else if (s == "flipX" && is("bool")) {
            d.flipXJitter = c.u8() != 0;
        } else if (s == "flipY" && is("bool")) {
            d.flipYJitter = c.u8() != 0;
        } else if (s == "Cnt " && is("doub")) {
            double value = 0;
            if (!c.f64(value)) return false;
            d.scatterCount = value;
        } else if (s == "bothAxes" && is("bool")) {
            d.scatterBothAxes = c.u8() != 0;
        } else if (s == "H   " && is("UntF")) {
            d.colorHueJitterPct = c.unitFloat();
        } else if (s == "Strt" && is("UntF")) {
            d.colorSaturationJitterPct = c.unitFloat();
        } else if (s == "Brgh" && is("UntF")) {
            d.colorBrightnessJitterPct = c.unitFloat();
        } else if (s == "purity" && is("UntF")) {
            d.colorPurityPct = c.unitFloat();
        } else if (s == "colorDynamicsPerTip" && is("bool")) {
            d.colorDynamicsPerTip = c.u8() != 0;
        } else if (s == "Wtdg" && is("bool")) {
            d.wetEdges = c.u8() != 0;
        } else if (s == "Nose" && is("bool")) {
            d.noise = c.u8() != 0;
        } else if (s == "Rpt " && is("bool")) {
            d.buildup = c.u8() != 0;
        } else if (s == "textureDepth" && is("UntF")) {
            d.textureDepthPct = c.unitFloat();
        } else if (s == "minimumDepth" && is("UntF")) {
            d.textureMinimumDepthPct = c.unitFloat();
        } else if (s == "textureScale" && is("UntF")) {
            d.textureScalePct = c.unitFloat();
        } else if (s == "InvT" && is("bool")) {
            d.textureInvert = c.u8() != 0;
        } else if (s == "TxtC" && is("bool")) {
            d.textureEachTip = c.u8() != 0;
        } else if (s == "textureBlendMode" && is("enum")) {
            std::string type;
            std::string value;
            if (!readId(c, type) || !readId(c, value)) return false;
            d.textureBlendMode = value;
        } else if (s == "Txtr" && is("Objc")) {
            readTexture(c, d);
        } else if (s == "textureBrightness" && is("long")) {
            d.textureBrightness = c.i32();
        } else if (s == "textureContrast" && is("long")) {
            d.textureContrast = c.i32();
        } else if (!skipValue(c, tag, 1)) {
            return false;
        }
    }
    return true;
}

} // namespace

void readPresets(const uint8_t *data, size_t size, std::vector<Preset> &out) {
    Cursor c{data, size};
    c.u32();   // the descriptor's format version, 16
    if (!c.ok || !readDescHeader(c)) return;
    const uint32_t items = c.u32();
    if (!c.ok || items > kMaxItems) return;
    for (uint32_t i = 0; i < items; ++i) {
        std::string key;
        const uint8_t *p = nullptr;
        if (!readId(c, key) || !c.take(4, p)) return;
        if (key == "Brsh" && std::memcmp(p, "VlLs", 4) == 0) {
            const uint32_t count = c.u32();
            if (!c.ok || count > kMaxItems) return;
            for (uint32_t j = 0; j < count; ++j) {
                const uint8_t *elem = nullptr;
                if (!c.take(4, elem)) return;
                if (std::memcmp(elem, "Objc", 4) != 0) {
                    if (!skipValue(c, reinterpret_cast<const char *>(elem), 1)) return;
                    continue;
                }
                Preset preset;
                if (!readPreset(c, preset)) return;
                out.push_back(std::move(preset));
            }
        } else if (!skipValue(c, reinterpret_cast<const char *>(p), 1)) {
            return;
        }
    }
}

} // namespace abr
} // namespace prisma
