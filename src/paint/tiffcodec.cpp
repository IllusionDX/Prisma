#include "paint/tiffcodec.h"

#include <tiffio.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>

namespace prisma {

namespace {

// libtiff writes its complaints to stderr by default. A file this cannot read is
// something the caller reports as a message, not something the library should print.
void silenceLibtiff()
{
    static bool done = false;
    if (done) return;
    TIFFSetErrorHandler(nullptr);
    TIFFSetWarningHandler(nullptr);
    done = true;
}

// TIFFClose on the way out, however the read ends.
struct TiffHandle {
    TIFF *tiff = nullptr;
    ~TiffHandle()
    {
        if (tiff) TIFFClose(tiff);
    }
};

// How many samples a pixel has, which is what the file's own tags have to agree on.
int samplesFor(const TiffImage &image)
{
    return (image.cmyk ? 4 : 3) + (image.alpha ? 1 : 0);
}

uint16_t compressionFor(TiffCompression compression)
{
    switch (compression) {
    case TiffCompression::Lzw: return COMPRESSION_LZW;
    case TiffCompression::PackBits: return COMPRESSION_PACKBITS;
    case TiffCompression::None: break;
    }
    return COMPRESSION_NONE;
}

// A sample the other way round, for a file that stores white as zero. Only whole numbers:
// a floating-point file that does that is refused by the reader rather than guessed at.
template <typename T>
T invertIfWhite(T value, bool minIsWhite, T full)
{
    if constexpr (std::is_floating_point_v<T>) {
        (void)minIsWhite;
        (void)full;
        return value;
    } else {
        return minIsWhite ? T(full - value) : value;
    }
}

// A file whose alpha is associated has the color multiplied by it already, and what this
// stores is straight alpha. Whole numbers divide back with a multiply and a shift, which
// is all the integers can do; the floats divide, which is what they are for.
template <typename T>
T unassociate(T value, T alpha, T full)
{
    if constexpr (std::is_floating_point_v<T>) {
        (void)full;
        return T(value / alpha);
    } else {
        return T(std::min<uint32_t>(uint32_t(full),
                                    uint32_t(value) * uint32_t(full) / uint32_t(alpha)));
    }
}

// One row of the file into one row of ours. The file may hold one sample per pixel
// (gray), three or four (color, with or without alpha) or four or five (inks), and
// what comes out is color or inks with the alpha in the last sample.
template <typename T>
void expandRow(const T *src, int width, bool gray, bool minIsWhite, bool cmyk, bool alpha,
               int fileSamples, bool premultiplied, T *dst)
{
    const int outSamples = (cmyk ? 4 : 3) + (alpha ? 1 : 0);
    const T full = std::numeric_limits<T>::max();

    for (int x = 0; x < width; ++x) {
        const T *pixel = src + size_t(x) * fileSamples;
        T *out = dst + size_t(x) * outSamples;
        if (cmyk) {
            for (int i = 0; i < 4; ++i) out[i] = pixel[i];
        } else if (gray) {
            const T grayValue = invertIfWhite(pixel[0], minIsWhite, full);
            for (int i = 0; i < 3; ++i) out[i] = grayValue;
        } else {
            for (int i = 0; i < 3; ++i) out[i] = pixel[i];
        }
        if (!alpha) continue;

        const T a = pixel[fileSamples - 1];
        out[outSamples - 1] = a;
        if (!premultiplied || a == T(0)) continue;
        for (int i = 0; i < outSamples - 1; ++i)
            out[i] = unassociate(pixel[i], a, full);
    }
}

} // namespace

bool decodeTiff(const char *path, TiffImage &out, std::string &err)
{
    silenceLibtiff();

    TiffHandle handle;
    handle.tiff = TIFFOpen(path, "r");
    if (!handle.tiff) {
        err = "tiff: cannot open the file";
        return false;
    }
    TIFF *tiff = handle.tiff;

    uint32_t width = 0, height = 0;
    uint16_t bitsPerSample = 8, samplesPerPixel = 0, photometric = 0;
    uint16_t sampleFormat = SAMPLEFORMAT_UINT, compression = COMPRESSION_NONE;
    uint16_t resolutionUnit = RESUNIT_INCH;
    uint16_t *extraSamples = nullptr;
    uint16_t extraCount = 0;
    float xResolution = 0.0f;

    TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &sampleFormat);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_COMPRESSION, &compression);
    TIFFGetFieldDefaulted(tiff, TIFFTAG_RESOLUTIONUNIT, &resolutionUnit);
    TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &extraCount, &extraSamples);
    const bool hasResolution = TIFFGetField(tiff, TIFFTAG_XRESOLUTION, &xResolution) == 1;

    // The profile, when the file carries one: a tag of its own, which is where an ICC profile
    // goes in a TIFF.
    uint32_t profileLength = 0;
    void *profileData = nullptr;
    if (TIFFGetField(tiff, TIFFTAG_ICCPROFILE, &profileLength, &profileData) == 1 && profileData
        && profileLength > 0)
        out.profile.assign(static_cast<const uint8_t *>(profileData),
                           static_cast<const uint8_t *>(profileData) + profileLength);

    if (width == 0 || height == 0) {
        err = "tiff: the file has no image in it";
        return false;
    }
    if (!TIFFIsCODECConfigured(compression)) {
        err = "tiff: the file is compressed with something this build has not got";
        return false;
    }
    // The two kinds of sample this reads: whole numbers, and IEEE floating point. The
    // floating-point files are the half and float documents, and their bit patterns are
    // what the tiles store, so nothing is converted on the way in.
    const bool floating = sampleFormat == SAMPLEFORMAT_IEEEFP;
    if (sampleFormat != SAMPLEFORMAT_UINT && sampleFormat != SAMPLEFORMAT_VOID && !floating) {
        err = "tiff: only whole-number and floating-point samples are read";
        return false;
    }
    if (floating ? (bitsPerSample != 16 && bitsPerSample != 32)
                 : (bitsPerSample != 8 && bitsPerSample != 16)) {
        err = floating ? "tiff: floating point is read at 16 and 32 bits"
                       : "tiff: only 8 and 16 bits per sample are read";
        return false;
    }

    const bool cmyk = photometric == PHOTOMETRIC_SEPARATED;
    const bool gray = photometric == PHOTOMETRIC_MINISBLACK
                      || photometric == PHOTOMETRIC_MINISWHITE;
    if (!cmyk && !gray && photometric != PHOTOMETRIC_RGB) {
        err = "tiff: only color, grayscale and ink images are read";
        return false;
    }
    // White as zero is a whole-number idea: an inverted float is a guess, so it is refused.
    if (floating && gray && photometric == PHOTOMETRIC_MINISWHITE) {
        err = "tiff: a floating-point file that stores white as zero is not read";
        return false;
    }

    const int colorSamples = cmyk ? 4 : (gray ? 1 : 3);
    const bool alpha = extraCount > 0 || samplesPerPixel > uint16_t(colorSamples);
    const bool premultiplied = extraCount > 0 && extraSamples
                               && extraSamples[0] == EXTRASAMPLE_ASSOCALPHA;
    const int fileSamples = std::max<int>(samplesPerPixel, colorSamples + (alpha ? 1 : 0));
    const int outSamples = colorSamples == 1 ? 3 + (alpha ? 1 : 0) : colorSamples + (alpha ? 1 : 0);

    out.width = int(width);
    out.height = int(height);
    out.bytesPerChannel = bitsPerSample / 8;
    out.floating = floating;
    out.alpha = alpha;
    out.cmyk = cmyk;
    out.dpi = hasResolution
                  ? double(xResolution) * (resolutionUnit == RESUNIT_CENTIMETER ? 2.54 : 1.0)
                  : 0.0;
    out.samples.assign(size_t(width) * height * size_t(outSamples) * size_t(out.bytesPerChannel),
                       0);

    const tmsize_t rowBytes = TIFFScanlineSize(tiff);
    if (rowBytes <= 0) {
        err = "tiff: the file says nothing about how wide a row is";
        return false;
    }
    // The count and a value, so the compiler reads it as the variable it is rather than as
    // a function declaration.
    std::vector<uint8_t> row(size_t(rowBytes), uint8_t(0));
    const bool minIsWhite = photometric == PHOTOMETRIC_MINISWHITE;

    for (uint32_t y = 0; y < height; ++y) {
        if (TIFFReadScanline(tiff, row.data(), y, 0) < 0) {
            err = "tiff: cannot read a row";
            return false;
        }
        if (bitsPerSample == 8)
            expandRow<uint8_t>(row.data(), int(width), gray, minIsWhite, cmyk, alpha, fileSamples,
                               premultiplied,
                               reinterpret_cast<uint8_t *>(out.samples.data())
                                   + size_t(y) * width * outSamples);
        else if (bitsPerSample == 16)
            expandRow<uint16_t>(reinterpret_cast<const uint16_t *>(row.data()), int(width), gray,
                                minIsWhite, cmyk, alpha, fileSamples, premultiplied,
                                reinterpret_cast<uint16_t *>(out.samples.data())
                                    + size_t(y) * width * outSamples);
        else
            expandRow<float>(reinterpret_cast<const float *>(row.data()), int(width), gray,
                             minIsWhite, cmyk, alpha, fileSamples, premultiplied,
                             reinterpret_cast<float *>(out.samples.data())
                                 + size_t(y) * width * outSamples);
    }
    return true;
}

bool encodeTiff(const char *path, const TiffImage &image, TiffCompression compression,
                std::string &err)
{
    silenceLibtiff();

    const bool bitsOk = image.floating ? (image.bytesPerChannel == 2 || image.bytesPerChannel == 4)
                                       : (image.bytesPerChannel == 1 || image.bytesPerChannel == 2);
    if (!bitsOk) {
        err = "tiff: that is not a depth this writes";
        return false;
    }
    const int samples = samplesFor(image);
    const size_t expected =
        size_t(image.width) * size_t(image.height) * size_t(samples) *
        size_t(image.bytesPerChannel);
    if (image.width <= 0 || image.height <= 0 || image.samples.size() < expected) {
        err = "tiff: nothing to write";
        return false;
    }

    TiffHandle handle;
    handle.tiff = TIFFOpen(path, "w");
    if (!handle.tiff) {
        err = "tiff: cannot create the file";
        return false;
    }
    TIFF *tiff = handle.tiff;

    const uint16_t bits = uint16_t(image.bytesPerChannel * 8);
    TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, uint32_t(image.width));
    TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, uint32_t(image.height));
    TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, uint16_t(samples));
    TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, bits);
    // The samples are what the picture is made of: whole numbers, or IEEE halves and floats,
    // whose bits go into the file as they are.
    TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT,
                 image.floating ? SAMPLEFORMAT_IEEEFP : SAMPLEFORMAT_UINT);
    TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC,
                 image.cmyk ? PHOTOMETRIC_SEPARATED : PHOTOMETRIC_RGB);
    if (image.cmyk) TIFFSetField(tiff, TIFFTAG_INKSET, INKSET_CMYK);
    TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
    TIFFSetField(tiff, TIFFTAG_COMPRESSION, compressionFor(compression));
    TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, uint32_t(TIFFDefaultStripSize(tiff, 0)));
    if (image.alpha) {
        // Straight alpha, which is what the tiles hold: an associated one would have the
        // color multiplied by it and would have to be undone on the way back in.
        const uint16_t extra = EXTRASAMPLE_UNASSALPHA;
        TIFFSetField(tiff, TIFFTAG_EXTRASAMPLES, uint16_t(1), &extra);
    }
    if (image.dpi > 0.0) {
        TIFFSetField(tiff, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH);
        TIFFSetField(tiff, TIFFTAG_XRESOLUTION, float(image.dpi));
        TIFFSetField(tiff, TIFFTAG_YRESOLUTION, float(image.dpi));
    }
    if (!image.profile.empty())
        TIFFSetField(tiff, TIFFTAG_ICCPROFILE, uint32_t(image.profile.size()),
                     image.profile.data());

    // Who made it, as a TIFF carries it: the packet in its own tag, and the standard tags
    // beside it for a reader that does not look inside XMP.
    if (!metadataEmpty(image.metadata)) {
        const std::string packet = xmpPacket(image.metadata);
        TIFFSetField(tiff, TIFFTAG_XMLPACKET, uint32_t(packet.size()), packet.data());
        if (!image.metadata.title.empty())
            TIFFSetField(tiff, TIFFTAG_DOCUMENTNAME, image.metadata.title.c_str());
        if (!image.metadata.author.empty())
            TIFFSetField(tiff, TIFFTAG_ARTIST, image.metadata.author.c_str());
        if (!image.metadata.copyright.empty())
            TIFFSetField(tiff, TIFFTAG_COPYRIGHT, image.metadata.copyright.c_str());
        if (!image.metadata.software.empty())
            TIFFSetField(tiff, TIFFTAG_SOFTWARE, image.metadata.software.c_str());
    }

    const size_t rowBytes = size_t(image.width) * size_t(samples) * size_t(image.bytesPerChannel);
    for (uint32_t y = 0; y < uint32_t(image.height); ++y) {
        // libtiff wants somewhere it may write to; it only reads the row.
        uint8_t *row = const_cast<uint8_t *>(image.samples.data() + size_t(y) * rowBytes);
        if (TIFFWriteScanline(tiff, row, y, 0) < 0) {
            err = "tiff: cannot write a row";
            return false;
        }
    }
    return true;
}

} // namespace prisma
