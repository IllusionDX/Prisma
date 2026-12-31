#include "paint/colorspace.h"

#include <lcms2.h>

#include <map>
#include <mutex>
#include <cstring>

namespace prisma {

namespace {

// A profile the library has open, closed however the function that opened it leaves. Unused
// handles are null and closing one of those is nothing.
struct OpenProfile {
    cmsHPROFILE handle = nullptr;
    ~OpenProfile()
    {
        if (handle) cmsCloseProfile(handle);
    }
};

// A profile's bytes as one number, so that two spaces can be told apart without walking them
// again: FNV-1a, which is short and good enough for a cache key.
uint64_t hashOf(const std::vector<uint8_t> &bytes)
{
    uint64_t hash = 14695981039346656037ull;
    for (uint8_t byte : bytes) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

// lcms2's own name for a buffer: so many channels, so many bytes a sample, whether it is a
// float, and whether an alpha sample comes along. A half at two bytes and a whole number at
// two are the same layout with different types, which is the library's own distinction as
// well. Inks have no type that carries an alpha sample, so asking for one is refused.
cmsUInt32Number lcmsTypeFor(const SampleFormat &format)
{
    if (format.channels == 4 && format.alpha) return 0;
    if (format.floating) {
        switch (format.bytes) {
        case 2:
            if (format.channels == 1)
                // A gray with an alpha sample has no half type in the library, and nothing
                // here makes one: eight bits and sixteen of them are both there.
                return format.alpha ? 0 : TYPE_GRAY_HALF_FLT;
            if (format.channels == 3) return format.alpha ? TYPE_RGBA_HALF_FLT : TYPE_RGB_HALF_FLT;
            if (format.channels == 4) return TYPE_CMYK_HALF_FLT;
            break;
        case 4:
            if (format.channels == 1) return format.alpha ? TYPE_GRAYA_FLT : TYPE_GRAY_FLT;
            if (format.channels == 3) return format.alpha ? TYPE_RGBA_FLT : TYPE_RGB_FLT;
            if (format.channels == 4) return TYPE_CMYK_FLT;
            break;
        }
        return 0;
    }
    switch (format.bytes) {
    case 1:
        if (format.channels == 1) return format.alpha ? TYPE_GRAYA_8 : TYPE_GRAY_8;
        if (format.channels == 3) return format.alpha ? TYPE_RGBA_8 : TYPE_RGB_8;
        if (format.channels == 4) return TYPE_CMYK_8;
        break;
    case 2:
        if (format.channels == 1) return format.alpha ? TYPE_GRAYA_16 : TYPE_GRAY_16;
        if (format.channels == 3) return format.alpha ? TYPE_RGBA_16 : TYPE_RGB_16;
        if (format.channels == 4) return TYPE_CMYK_16;
        break;
    }
    return 0;
}

cmsUInt32Number lcmsIntentFor(ColorIntent intent)
{
    switch (intent) {
    case ColorIntent::Perceptual: return INTENT_PERCEPTUAL;
    case ColorIntent::Saturation: return INTENT_SATURATION;
    case ColorIntent::Absolute:   return INTENT_ABSOLUTE_COLORIMETRIC;
    case ColorIntent::Relative:   break;
    }
    return INTENT_RELATIVE_COLORIMETRIC;
}

std::string descriptionOf(cmsHPROFILE profile)
{
    char text[256] = {0};
    if (cmsGetProfileInfoASCII(profile, cmsInfoDescription, "en", "US", text,
                               cmsUInt32Number(sizeof(text))) == 0)
        return "ICC profile";
    return std::string(text);
}

// The numbers of a space as the ICC format wants them: the xy of the white point and of each
// primary, which are the published ones of each standard.
struct Primaries {
    double white[2];
    double red[2];
    double green[2];
    double blue[2];
};

cmsCIExyY point(double x, double y)
{
    cmsCIExyY out;
    out.x = x;
    out.y = y;
    out.Y = 1.0;
    return out;
}

// A matrix and shaper profile: the primaries of a space and one tone curve for every channel,
// which is what a working space is made of.
cmsHPROFILE buildRgb(const Primaries &p, double gamma)
{
    const cmsCIExyY white = point(p.white[0], p.white[1]);
    const cmsCIExyYTRIPLE primaries{point(p.red[0], p.red[1]), point(p.green[0], p.green[1]),
                                    point(p.blue[0], p.blue[1])};
    cmsToneCurve *curve = cmsBuildGamma(nullptr, gamma);
    cmsToneCurve *curves[3] = {curve, curve, curve};
    const cmsHPROFILE profile = cmsCreateRGBProfileTHR(nullptr, &white, &primaries, curves);
    cmsFreeToneCurve(curve);
    return profile;
}

// The profile with its description set, so that what it says about itself is what this calls
// it, and so that a file it is written into carries a name a person can read.
cmsHPROFILE namedProfile(cmsHPROFILE profile, const char *name)
{
    if (!profile) return nullptr;
    cmsMLU *description = cmsMLUalloc(nullptr, 1);
    if (description) {
        cmsMLUsetASCII(description, "en", "US", name);
        cmsWriteTag(profile, cmsSigProfileDescriptionTag, description);
        cmsMLUfree(description);
    }
    return profile;
}

// A profile's bytes, written as version 2: that is the one every program understands, which
// is also why the reference implementation starts there. The profile is closed either way.
std::vector<uint8_t> bytesOf(cmsHPROFILE profile)
{
    std::vector<uint8_t> bytes;
    if (!profile) return bytes;
    cmsSetProfileVersion(profile, 2.1);
    cmsUInt32Number size = 0;
    if (cmsSaveProfileToMem(profile, nullptr, &size) != 0 && size > 0) {
        bytes.resize(size_t(size));
        if (cmsSaveProfileToMem(profile, bytes.data(), &size) == 0)
            bytes.clear();
        else
            bytes.resize(size_t(size));
    }
    cmsCloseProfile(profile);
    return bytes;
}

const Primaries kSrgbPrimaries = {{0.3127, 0.3290}, {0.6400, 0.3300}, {0.3000, 0.6000},
                                  {0.1500, 0.0600}};
const Primaries kAdobeRgbPrimaries = {{0.3127, 0.3290}, {0.6400, 0.3300}, {0.2100, 0.7100},
                                      {0.1500, 0.0600}};
const Primaries kRec2020Primaries = {{0.3127, 0.3290}, {0.7080, 0.2920}, {0.1700, 0.7970},
                                     {0.1310, 0.0460}};

ColorSpace buildWellKnown(WellKnownSpace which)
{
    ColorSpace space;
    switch (which) {
    case WellKnownSpace::SRgb:
        // The library's own, which is the piecewise curve of the standard and not a gamma.
        space.name = "sRGB";
        space.profile = bytesOf(namedProfile(cmsCreate_sRGBProfile(), space.name.c_str()));
        break;
    case WellKnownSpace::SRgbLinear:
        space.name = "sRGB linear";
        space.profile =
            bytesOf(namedProfile(buildRgb(kSrgbPrimaries, 1.0), space.name.c_str()));
        break;
    case WellKnownSpace::AdobeRgb:
        // The standard gamma of Adobe RGB (1998) is 563/256, and its white point is D65: the
        // red and blue primaries are sRGB's and the green is what makes it wider.
        space.name = "Adobe RGB (1998)";
        space.profile =
            bytesOf(namedProfile(buildRgb(kAdobeRgbPrimaries, 563.0 / 256.0),
                                 space.name.c_str()));
        break;
    case WellKnownSpace::Rec2020:
        // The display curve of the standards, which is what a display-referred working space
        // of this size is shown with.
        space.name = "Rec. 2020 (2.4)";
        space.profile =
            bytesOf(namedProfile(buildRgb(kRec2020Primaries, 2.4), space.name.c_str()));
        break;
    }
    return space;
}

// What a conversion is asked for, as a cache key: two profiles by hash and size, the two
// buffer layouts and what to do with what does not fit. The sizes are only there to make two
// profiles sharing a hash less likely to be taken for each other.
struct TransformKey {
    uint64_t from = 0;
    uint64_t to = 0;
    size_t fromSize = 0;
    size_t toSize = 0;
    SampleFormat in;
    SampleFormat out;
    ColorIntent intent = ColorIntent::Relative;
    bool blackPoint = true;

    bool operator<(const TransformKey &other) const
    {
        if (from != other.from) return from < other.from;
        if (to != other.to) return to < other.to;
        if (fromSize != other.fromSize) return fromSize < other.fromSize;
        if (toSize != other.toSize) return toSize < other.toSize;
        if (in.channels != other.in.channels) return in.channels < other.in.channels;
        if (in.bytes != other.in.bytes) return in.bytes < other.in.bytes;
        if (in.floating != other.in.floating) return in.floating < other.in.floating;
        if (in.alpha != other.in.alpha) return in.alpha < other.in.alpha;
        if (out.channels != other.out.channels) return out.channels < other.out.channels;
        if (out.bytes != other.out.bytes) return out.bytes < other.out.bytes;
        if (out.floating != other.out.floating) return out.floating < other.out.floating;
        if (out.alpha != other.out.alpha) return out.alpha < other.out.alpha;
        if (intent != other.intent) return intent < other.intent;
        return blackPoint < other.blackPoint;
    }
};

} // namespace

struct ColorTransform::Impl {
    // Made with the handle rather than copied with it: a copy would close the same
    // conversion twice, which is a crash waiting for the first conversion to be used.
    explicit Impl(cmsHTRANSFORM made) : handle(made) {}

    cmsHTRANSFORM handle = nullptr;
    ~Impl()
    {
        if (handle) cmsDeleteTransform(handle);
    }
};

const ColorSpace &wellKnownSpace(WellKnownSpace which)
{
    static std::mutex guard;
    static std::map<WellKnownSpace, ColorSpace> built;

    const std::lock_guard<std::mutex> lock(guard);
    const auto found = built.find(which);
    if (found != built.end()) return found->second;
    return built.emplace(which, buildWellKnown(which)).first->second;
}

const char *spaceId(WellKnownSpace which)
{
    switch (which) {
    case WellKnownSpace::SRgb:       return "srgb";
    case WellKnownSpace::SRgbLinear: return "srgb-linear";
    case WellKnownSpace::AdobeRgb:   return "adobe-rgb";
    case WellKnownSpace::Rec2020:    return "rec2020";
    }
    return "srgb";
}

bool spaceFromId(const char *id, WellKnownSpace &out)
{
    if (!id) return false;
    for (const WellKnownSpace which : wellKnownSpaces())
        if (std::strcmp(id, spaceId(which)) == 0) {
            out = which;
            return true;
        }
    return false;
}

std::vector<WellKnownSpace> wellKnownSpaces()
{
    return {WellKnownSpace::SRgb, WellKnownSpace::SRgbLinear, WellKnownSpace::AdobeRgb,
            WellKnownSpace::Rec2020};
}

SpaceKind kindOf(const ColorSpace &space)
{
    OpenProfile opened;
    opened.handle =
        cmsOpenProfileFromMem(space.profile.data(), cmsUInt32Number(space.profile.size()));
    if (!opened.handle) return SpaceKind::Color;
    return cmsGetColorSpace(opened.handle) == cmsSigCmykData ? SpaceKind::Inks
                                                             : SpaceKind::Color;
}

bool colorSpaceFromProfile(std::vector<uint8_t> profile, ColorSpace &out, std::string &err){
    OpenProfile opened;
    opened.handle = cmsOpenProfileFromMem(profile.data(), cmsUInt32Number(profile.size()));
    if (!opened.handle) {
        err = "icc: the library refused the profile";
        return false;
    }
    out.name = descriptionOf(opened.handle);
    out.profile = std::move(profile);
    return true;
}

void ColorTransform::apply(const void *in, void *out, size_t pixels) const
{
    if (m_identity || !m_impl) return;
    cmsDoTransform(m_impl->handle, in, out, cmsUInt32Number(pixels));
}

const ColorTransform &colorTransform(const ColorSpace &from, const ColorSpace &to,
                                       const SampleFormat &in, const SampleFormat &out,
                                       ColorIntent intent, bool blackPoint)
{
    static std::mutex guard;
    static std::map<TransformKey, std::unique_ptr<const ColorTransform>> cache;

    const TransformKey key{hashOf(from.profile), hashOf(to.profile), from.profile.size(),
                           to.profile.size(), in, out, intent, blackPoint};

    const std::lock_guard<std::mutex> lock(guard);
    const auto found = cache.find(key);
    if (found != cache.end()) return *found->second;

    auto made = std::make_unique<ColorTransform>();
    if (from.profile == to.profile) {
        // The same space twice, which is a document in sRGB on an sRGB screen: nothing to
        // do, and nothing to ask the library to skip for us.
        made->m_identity = true;
    } else {
        const cmsUInt32Number inType = lcmsTypeFor(in);
        const cmsUInt32Number outType = lcmsTypeFor(out);
        OpenProfile fromProfile, toProfile;
        fromProfile.handle =
            cmsOpenProfileFromMem(from.profile.data(), cmsUInt32Number(from.profile.size()));
        toProfile.handle =
            cmsOpenProfileFromMem(to.profile.data(), cmsUInt32Number(to.profile.size()));
        if (fromProfile.handle && toProfile.handle && inType && outType) {
            // Black point compensation is what makes a conversion between two gamuts keep
            // what fits without crushing the darkest end of it, and the alpha copy is what
            // lets a picture keep its transparency through the conversion.
            cmsUInt32Number flags = blackPoint ? cmsFLAGS_BLACKPOINTCOMPENSATION : 0;
            if (in.alpha || out.alpha) flags |= cmsFLAGS_COPY_ALPHA;
            cmsHTRANSFORM handle =
                cmsCreateTransform(fromProfile.handle, inType, toProfile.handle, outType,
                                   lcmsIntentFor(intent), flags);
            if (handle) made->m_impl = std::make_shared<ColorTransform::Impl>(handle);
        }
    }

    return *cache.emplace(key, std::move(made)).first->second;
}

} // namespace prisma
