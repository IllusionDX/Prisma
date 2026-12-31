#ifndef PRISMA_PAINT_COLORSPACE_H
#define PRISMA_PAINT_COLORSPACE_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace prisma {

// A color space: the ICC profile itself, and the name to show for it. The bytes are the
// truth - they are what a file carries and what a conversion is built from - and the name is
// for people.
//
// Deliberately a value and not a handle: the rest of paint/ stores this in a document, and
// the library is only asked to open it when a conversion is made.
struct ColorSpace {
    std::string name;
    std::vector<uint8_t> profile;
};

// The spaces this knows by heart. They are built by the library when they are first asked
// for rather than shipped as files: the ICC format is free and anyone can make a profile,
// but a known space is a handful of parameters, and building it keeps a binary blob out of
// the repository. Relative colorimetric conversion between two of them is what the screen
// conversion of a document in one of them wants.
enum class WellKnownSpace {
    SRgb,          // what a document gets when nothing says otherwise, and what the window is
    SRgbLinear,    // for painting where the light adds up: the same primaries, gamma 1.0
    AdobeRgb,      // wider than sRGB in the greens, and the usual exchange space
    Rec2020,       // wider still, with the display curve of the standards (2.4)
};

// One of them, built once and kept. `SRgb` and `SRgbLinear` are the same primaries; what
// changes is the tone curve, which is the whole point of offering both.
const ColorSpace &wellKnownSpace(WellKnownSpace which);

// The stable id of one of them, which is what a dialog or a setting says: the same idea as a
// format's id, so that the name can be reworded without anything breaking. And all of them,
// in the order they are offered, the first being what a document gets when nothing says
// otherwise.
const char *spaceId(WellKnownSpace which);
bool spaceFromId(const char *id, WellKnownSpace &out);
std::vector<WellKnownSpace> wellKnownSpaces();

// What a profile is of, which is what says how to feed it. An ink profile takes four channels
// and gives color; a color profile takes three. A profile the library cannot read says
// color, which is the answer that keeps a mistake from becoming a wrong conversion.
enum class SpaceKind { Color, Inks };
SpaceKind kindOf(const ColorSpace &space);

// A profile out of a file or a chunk, checked by the library here so that garbage is refused
// now rather than halfway through a conversion. The name comes from the profile's own
// description when it has one.
bool colorSpaceFromProfile(std::vector<uint8_t> profile, ColorSpace &out, std::string &err);

// What a conversion is for: how the colors that do not fit in the destination are treated.
enum class ColorIntent {
    Perceptual,     // the whole picture squeezed in: what a smaller space is for
    Relative,       // what fits stays, and the white points line up: the usual one
    Saturation,     // colorfulness kept at the cost of hue: for diagrams
    Absolute,       // nothing moved at all: for reproduction work
};

// What a buffer holds, which is what a conversion is made for: so many channels, so many
// bytes a sample, whether those bytes are a float, and whether an alpha channel rides along.
// Two bytes is a whole number of sixteen bits or a half, and `floating` is what says which:
// the sizes are the same and the meaning is not, which is a 16F document.
//
// An alpha channel is not converted - transparency has no color - but it can travel in the
// same buffer: with `alpha` the samples are interleaved as r, g, b, a and the library copies
// the fourth through untouched, which is cheaper and less error-prone than taking the picture
// apart and putting it back together.
struct SampleFormat {
    int channels = 3;      // 1 for gray, 3 for color, 4 for inks
    int bytes = 1;         // 1, 2 or 4
    bool floating = false; // IEEE samples: a half at two bytes or a float at four
    bool alpha = false;    // an extra sample per pixel, copied rather than converted
};

// A conversion already made. Making one costs lcms2 tables and curves, so the same settings
// hand back the same one: the screen wants a single conversion for every tile of the same
// document, and building it per tile would be throwing the work away.
//
// One of these is used from one thread at a time, which is what lcms2's own transforms
// allow; the cache behind colorTransform is guarded, this is not.
class ColorTransform {
public:
    // Whether there is anything to do at all. A conversion from a space to itself is what a
    // document in sRGB shown on an sRGB screen is: the caller checks this and skips the
    // buffer rather than paying for a conversion that would change nothing.
    bool identity() const { return m_identity; }

    // False when the library refused one of the two profiles, which is the only way this
    // can fail: a caller that built its spaces through wellKnownSpace or checked them with
    // colorSpaceFromProfile has nothing to worry about.
    bool valid() const { return m_identity || m_impl != nullptr; }

    // `pixels` samples of the input through to the output, in the formats it was made for.
    // The two may be the same buffer: lcms2 reads each sample before writing it. An identity
    // conversion and an invalid one do nothing, which is why the caller looks at the two
    // flags above rather than at what came out.
    void apply(const void *in, void *out, size_t pixels) const;

private:
    friend const ColorTransform &colorTransform(const ColorSpace &from, const ColorSpace &to,
                                                  const SampleFormat &in, const SampleFormat &out,
                                                  ColorIntent intent, bool blackPoint);

    struct Impl;
    std::shared_ptr<const Impl> m_impl;
    bool m_identity = false;
};

// The conversion from one space to another for a pair of buffer layouts. Relative
// colorimetric with black point compensation is the default because it is what keeps the
// colors that fit and does not distort them, which is what a document on a screen wants;
// perceptual is for fitting a whole picture into a smaller space.
//
// Ask once and keep the answer: the settings are looked up by hashing the two profiles, and
// that is work the caller does not want to do per tile.
const ColorTransform &colorTransform(const ColorSpace &from, const ColorSpace &to,
                                       const SampleFormat &in, const SampleFormat &out,
                                       ColorIntent intent = ColorIntent::Relative,
                                       bool blackPoint = true);

} // namespace prisma

#endif // PRISMA_PAINT_COLORSPACE_H
