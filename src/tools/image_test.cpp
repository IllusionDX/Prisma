// The codecs behind the image formats that need no Qt: what each one writes and reads back,
// and the files other writers left that it has to read. No framework runs this; it returns
// non-zero when any check fails so the test target can gate on it.
#include "paint/bmpcodec.h"
#include "paint/gifcodec.h"
#include "paint/icocodec.h"
#include "paint/pnmcodec.h"
#include "paint/xbmcodec.h"
#include "paint/xpmcodec.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char *what) {
    if (!ok) {
        std::printf("FAIL %s\n", what);
        ++failures;
    }
}

bool sameBytes(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, size_t count) {
    return a.size() >= count && b.size() >= count && std::memcmp(a.data(), b.data(), count) == 0;
}

// A picture of four flat colors: what the palette's formats can keep exactly and the binary
// ones reduce.
prisma::Rgba8Image flatPicture(int width, int height, bool transparent) {
    static const uint8_t colors[4][4] = {
        {255, 0, 0, 255},     // red: dark in luma
        {0, 255, 0, 255},     // green: light in luma
        {0, 0, 255, 255},     // blue: dark
        {255, 255, 255, 0},   // white, transparent when asked
    };
    prisma::Rgba8Image image;
    image.width = width;
    image.height = height;
    image.alpha = transparent;
    image.samples.resize(size_t(width) * size_t(height) * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const uint8_t *c = colors[(x + y * 2) % 4];
            uint8_t *p = image.samples.data() + (size_t(y) * size_t(width) + size_t(x)) * 4;
            p[0] = c[0];
            p[1] = c[1];
            p[2] = c[2];
            p[3] = transparent ? c[3] : 255;
        }
    return image;
}

// XPM's None carries no color: a transparent pixel only has to be transparent.
bool sameVisible(const prisma::Rgba8Image &a, const prisma::Rgba8Image &b) {
    if (a.width != b.width || a.height != b.height) return false;
    for (size_t i = 0; i < size_t(a.width) * size_t(a.height); ++i) {
        if (a.samples[i * 4 + 3] != b.samples[i * 4 + 3]) return false;
        if (a.samples[i * 4 + 3] == 0) continue;
        for (int c = 0; c < 3; ++c)
            if (a.samples[i * 4 + c] != b.samples[i * 4 + c]) return false;
    }
    return true;
}

bool sameRgba(const prisma::Rgba8Image &a, const prisma::Rgba8Image &b, bool compareAlpha) {
    if (a.width != b.width || a.height != b.height) return false;
    for (size_t i = 0; i < size_t(a.width) * size_t(a.height); ++i) {
        for (int c = 0; c < 3; ++c)
            if (a.samples[i * 4 + c] != b.samples[i * 4 + c]) return false;
        if (compareAlpha) {
            if (a.samples[i * 4 + 3] != b.samples[i * 4 + 3]) return false;
        } else {
            if (b.samples[i * 4 + 3] != 255) return false;
        }
    }
    return true;
}

const uint8_t *pixelAt(const prisma::Rgba8Image &image, int x, int y) {
    return image.samples.data() + (size_t(y) * size_t(image.width) + size_t(x)) * 4;
}

const uint8_t kGif4[] = {0x47,0x49,0x46,0x38,0x39,0x61,0x04,0x00,0x04,0x00,0x91,0x00,0x00,0xFF,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0x21,0xF9,0x04,0x01,0x00,0x00,0x03,0x00,0x2C,0x00,0x00,0x00,0x00,0x04,0x00,0x04,0x00,0x00,0x02,0x0D,0x04,0x43,0x71,0x0C,0xC5,0x11,0x14,0x47,0x30,0x1C,0xC1,0x50,0x05,0x00,0x3B};
const uint8_t kGifInterlaced[] = {0x47,0x49,0x46,0x38,0x39,0x61,0x08,0x00,0x04,0x00,0x91,0x00,0x00,0xFF,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0x2C,0x00,0x00,0x00,0x00,0x08,0x00,0x04,0x00,0x40,0x02,0x19,0x04,0x43,0x11,0x0C,0x45,0x30,0x14,0xC1,0x50,0x04,0x43,0x11,0x0C,0x45,0x30,0x14,0xC1,0x50,0x04,0x43,0x11,0x0C,0x45,0x30,0x05,0x00,0x3B};
// LZW codes that run into the entry they are defining (code == next): the walk starts from
// the previous string and the dictionary still gains the new entry.
const uint8_t kGifDefinedEntry[] = {0x47,0x49,0x46,0x38,0x37,0x61,0x08,0x00,0x08,0x00,0x81,0x00,0x00,0x00,0xFF,0x00,0x55,0xAA,0x25,0xAA,0x55,0x4A,0xFF,0x00,0x6F,0x2C,0x00,0x00,0x00,0x00,0x08,0x00,0x08,0x00,0x00,0x08,0x2C,0x00,0x07,0x00,0x10,0x28,0x60,0x40,0x80,0x83,0x00,0x0E,0x0E,0x10,0x50,0x50,0xC0,0x40,0x85,0x03,0x05,0x04,0x18,0xB0,0x70,0x21,0x80,0x82,0x09,0x11,0x3A,0x04,0xC0,0x91,0x60,0x00,0x87,0x1F,0x41,0x7E,0x0C,0x59,0x71,0x40,0x40,0x00,0x3B};
const uint8_t kBmpPaletted[] = {0x42,0x4D,0x4E,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x46,0x00,0x00,0x00,0x28,0x00,0x00,0x00,0x04,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x01,0x00,0x08,0x00,0x00,0x00,0x00,0x00,0x08,0x00,0x00,0x00,0x13,0x0B,0x00,0x00,0x13,0x0B,0x00,0x00,0x04,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x00,0x00,0xFF,0x00,0x00,0xFF,0x00,0x00,0x00,0xFF,0xFF,0xFF,0x00,0x03,0x02,0x01,0x00,0x00,0x01,0x02,0x03};
const uint8_t kIcoDib[] = {0x00,0x00,0x01,0x00,0x01,0x00,0x08,0x08,0x00,0x00,0x01,0x00,0x20,0x00,0x48,0x01,0x00,0x00,0x16,0x00,0x00,0x00,0x28,0x00,0x00,0x00,0x08,0x00,0x00,0x00,0x10,0x00,0x00,0x00,0x01,0x00,0x20,0x00,0x00,0x00,0x00,0x00,0x20,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x40,0x70,0x00,0x00,0x40,0x70,0x10,0x00,0x40,0x70,0x20,0x00,0x40,0x70,0x30,0x00,0x40,0x70,0x40,0x00,0x40,0x70,0x50,0x00,0x40,0x70,0x60,0x00,0x40,0x70,0x70,0x00,0x40,0x60,0x00,0x00,0x40,0x60,0x10,0x00,0x40,0x60,0x20,0x00,0x40,0x60,0x30,0x00,0x40,0x60,0x40,0x00,0x40,0x60,0x50,0x00,0x40,0x60,0x60,0x00,0x40,0x60,0x70,0x00,0x40,0x50,0x00,0x00,0x40,0x50,0x10,0x00,0x40,0x50,0x20,0x00,0x40,0x50,0x30,0x00,0x40,0x50,0x40,0x00,0x40,0x50,0x50,0x00,0x40,0x50,0x60,0x00,0x40,0x50,0x70,0x00,0x40,0x40,0x00,0x00,0x40,0x40,0x10,0x00,0x40,0x40,0x20,0x00,0x40,0x40,0x30,0x00,0x40,0x40,0x40,0x00,0x40,0x40,0x50,0x00,0x40,0x40,0x60,0x00,0x40,0x40,0x70,0x00,0x40,0x30,0x00,0x00,0x40,0x30,0x10,0x00,0x40,0x30,0x20,0x00,0x40,0x30,0x30,0x00,0x40,0x30,0x40,0x00,0x40,0x30,0x50,0x00,0x40,0x30,0x60,0x00,0x40,0x30,0x70,0x00,0x40,0x20,0x00,0x00,0x40,0x20,0x10,0x00,0x40,0x20,0x20,0x00,0x40,0x20,0x30,0x00,0x40,0x20,0x40,0x00,0x40,0x20,0x50,0x00,0x40,0x20,0x60,0x00,0x40,0x20,0x70,0x00,0x40,0x10,0x00,0x00,0x40,0x10,0x10,0x00,0x40,0x10,0x20,0x00,0x40,0x10,0x30,0x00,0x40,0x10,0x40,0x00,0x40,0x10,0x50,0x00,0x40,0x10,0x60,0x00,0x40,0x10,0x70,0x00,0x40,0x00,0x00,0x00,0x40,0x00,0x10,0x00,0x40,0x00,0x20,0x00,0x40,0x00,0x30,0x00,0x40,0x00,0x40,0x00,0x40,0x00,0x50,0x00,0x40,0x00,0x60,0x00,0x40,0x00,0x70,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xF0,0x00,0x00,0x00,0xF0,0x00,0x00,0x00,0xF0,0x00,0x00,0x00,0xF0,0x00,0x00,0x00};

void testBmp() {
    std::string err;
    // 24 bits: color, no alpha, and the resolution survives as pixels per metre.
    prisma::Rgba8Image opaque = flatPicture(9, 5, false);
    opaque.dpi = 300.0;
    std::vector<uint8_t> bytes = prisma::encodeBmp(opaque, err);
    check(!bytes.empty(), "bmp 24-bit write");
    prisma::Rgba8Image back;
    check(prisma::decodeBmp(bytes.data(), bytes.size(), back, err), "bmp 24-bit read");
    check(sameRgba(opaque, back, false), "bmp 24-bit roundtrip");
    check(!back.alpha, "bmp 24-bit carries no alpha");
    check(std::fabs(back.dpi - 300.0) < 0.05, "bmp 24-bit resolution");

    // 32 bits: the alpha channel rides in the bitfield mask.
    prisma::Rgba8Image withAlpha = flatPicture(9, 5, true);
    bytes = prisma::encodeBmp(withAlpha, err);
    check(!bytes.empty(), "bmp 32-bit write");
    check(prisma::decodeBmp(bytes.data(), bytes.size(), back, err), "bmp 32-bit read");
    check(back.alpha, "bmp 32-bit reports alpha");
    check(sameRgba(withAlpha, back, true), "bmp 32-bit roundtrip");

    // An eight-bit palette file another writer made: the palette's reds, greens and blues.
    check(prisma::decodeBmp(kBmpPaletted, sizeof(kBmpPaletted), back, err), "bmp palette read");
    check(back.width == 4 && back.height == 2, "bmp palette size");
    check(pixelAt(back, 0, 0)[0] == 255 && pixelAt(back, 0, 0)[1] == 0, "bmp palette red at 0,0");
    check(pixelAt(back, 1, 0)[1] == 255, "bmp palette green at 1,0");
    check(pixelAt(back, 2, 0)[2] == 255, "bmp palette blue at 2,0");
    check(pixelAt(back, 3, 0)[0] == 255 && pixelAt(back, 3, 0)[1] == 255
              && pixelAt(back, 3, 0)[2] == 255,
          "bmp palette white at 3,0");
    check(pixelAt(back, 3, 1)[0] == 255 && pixelAt(back, 3, 1)[1] == 0, "bmp palette red at 3,1");
}

void testGif() {
    std::string err;
    prisma::Rgba8Image gif;
    check(prisma::decodeGif(kGif4, sizeof(kGif4), gif, err), "gif read");
    check(gif.width == 4 && gif.height == 4, "gif size");
    check(pixelAt(gif, 0, 0)[0] == 255 && pixelAt(gif, 0, 0)[3] == 255, "gif red at 0,0");
    check(pixelAt(gif, 1, 0)[1] == 255, "gif green at 1,0");
    check(pixelAt(gif, 2, 0)[2] == 255, "gif blue at 2,0");
    check(pixelAt(gif, 3, 0)[3] == 0, "gif transparent index at 3,0");
    check(gif.alpha, "gif reports transparency");

    // Rows in four passes: the picture has to come out in the order the interlacing says.
    prisma::Rgba8Image interlaced;
    check(prisma::decodeGif(kGifInterlaced, sizeof(kGifInterlaced), interlaced, err),
          "gif interlaced read");
    check(interlaced.width == 8 && interlaced.height == 4, "gif interlaced size");
    bool interlacedOk = true;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 8; ++x) {
            const int index = (x + y) % 3;
            const uint8_t *p = pixelAt(interlaced, x, y);
            if (p[0] != (index == 0 ? 255 : 0) || p[1] != (index == 1 ? 255 : 0)
                || p[2] != (index == 2 ? 255 : 0) || p[3] != 255)
                interlacedOk = false;
        }
    check(interlacedOk, "gif interlaced rows");
    check(!interlaced.alpha, "gif interlaced opaque");

    // A picture whose compressor used "the entry being defined" codes: the whole frame has to
    // come out, in the palette's colors.
    prisma::Rgba8Image defined;
    check(prisma::decodeGif(kGifDefinedEntry, sizeof(kGifDefinedEntry), defined, err),
          "gif defined-entry read");
    check(defined.width == 8 && defined.height == 8, "gif defined-entry size");
    static const uint8_t palette[4][3] = {
        {0x00, 0xFF, 0x00}, {0x55, 0xAA, 0x25}, {0xAA, 0x55, 0x4A}, {0xFF, 0x00, 0x6F}};
    static const uint8_t indices[8][8] = {
        {3, 0, 3, 0, 2, 3, 1, 1}, {1, 0, 1, 1, 3, 2, 2, 3}, {2, 0, 3, 1, 1, 3, 0, 3},
        {2, 1, 3, 3, 2, 3, 2, 0}, {2, 3, 0, 1, 1, 1, 0, 2}, {0, 0, 0, 0, 3, 0, 2, 1},
        {2, 0, 1, 2, 2, 0, 1, 1}, {2, 1, 2, 2, 3, 2, 3, 3}};
    bool definedOk = !defined.alpha;
    for (int y = 0; y < 8 && definedOk; ++y)
        for (int x = 0; x < 8 && definedOk; ++x) {
            const uint8_t *p = pixelAt(defined, x, y);
            const uint8_t *want = palette[indices[y][x]];
            if (p[0] != want[0] || p[1] != want[1] || p[2] != want[2] || p[3] != 255)
                definedOk = false;
        }
    check(definedOk, "gif defined-entry pixels");
}

void testIco() {
    std::string err;
    // The DIB icon another writer made: the alpha bytes are zero, so the AND mask decides.
    prisma::Rgba8Image ico;
    check(prisma::decodeIco(kIcoDib, sizeof(kIcoDib), ico, err), "ico dib read");
    check(ico.width == 8 && ico.height == 8, "ico dib size");
    check(pixelAt(ico, 0, 0)[3] == 0, "ico dib masked transparent at 0,0");
    check(pixelAt(ico, 3, 3)[3] == 0, "ico dib masked transparent at 3,3");
    check(pixelAt(ico, 4, 3)[3] == 255, "ico dib opaque at 4,3");
    check(pixelAt(ico, 5, 3)[0] == 80 && pixelAt(ico, 5, 3)[1] == 48
              && pixelAt(ico, 5, 3)[2] == 64,
          "ico dib color at 5,3");

    prisma::Rgba8Image picture = flatPicture(16, 16, true);
    std::vector<uint8_t> bytes = prisma::encodeIco(picture, false, err);
    check(!bytes.empty(), "ico write");
    check(bytes.size() >= 6 && bytes[2] == 1 && bytes[3] == 0, "ico header type");
    prisma::Rgba8Image back;
    check(prisma::decodeIco(bytes.data(), bytes.size(), back, err), "ico read");
    check(sameRgba(picture, back, true), "ico roundtrip");
    check(back.alpha, "ico roundtrip alpha");

    bytes = prisma::encodeIco(picture, true, err);
    check(!bytes.empty() && bytes[2] == 2, "cur header type");

    prisma::Rgba8Image tooBig = flatPicture(300, 16, false);
    check(prisma::encodeIco(tooBig, false, err).empty() && !err.empty(), "ico refuses over 256");
}

void testPnm() {
    std::string err;
    prisma::Rgba8Image picture = flatPicture(7, 3, false);

    std::vector<uint8_t> ppm = prisma::encodePnm(picture, prisma::PnmKind::Ppm, err);
    prisma::Rgba8Image back;
    check(prisma::decodePnm(ppm.data(), ppm.size(), back, err), "ppm read");
    check(sameRgba(picture, back, false), "ppm roundtrip");

    std::vector<uint8_t> pgm = prisma::encodePnm(picture, prisma::PnmKind::Pgm, err);
    check(prisma::decodePnm(pgm.data(), pgm.size(), back, err), "pgm read");
    bool grayOk = back.width == 7 && back.height == 3;
    for (int y = 0; y < 3 && grayOk; ++y)
        for (int x = 0; x < 7 && grayOk; ++x) {
            const uint8_t *p = pixelAt(picture, x, y);
            const uint8_t luma = uint8_t((p[0] * 299 + p[1] * 587 + p[2] * 114 + 500) / 1000);
            const uint8_t *q = pixelAt(back, x, y);
            if (q[0] != luma || q[1] != luma || q[2] != luma) grayOk = false;
        }
    check(grayOk, "pgm roundtrip");

    std::vector<uint8_t> pbm = prisma::encodePnm(picture, prisma::PnmKind::Pbm, err);
    check(prisma::decodePnm(pbm.data(), pbm.size(), back, err), "pbm read");
    bool bitOk = back.width == 7 && back.height == 3;
    for (int y = 0; y < 3 && bitOk; ++y)
        for (int x = 0; x < 7 && bitOk; ++x) {
            const uint8_t *p = pixelAt(picture, x, y);
            const int luma = (p[0] * 299 + p[1] * 587 + p[2] * 114 + 500) / 1000;
            const uint8_t want = luma < 128 ? 0 : 255;
            const uint8_t *q = pixelAt(back, x, y);
            if (q[0] != want || q[1] != want || q[2] != want) bitOk = false;
        }
    check(bitOk, "pbm roundtrip");

    // Plain spellings and a sixteen-bit maximum: three channels at 65535 are the file saying
    // its samples are two bytes wide.
    const char *ascii = "P3\n2 1\n255\n255 0 0  0 250 0\n";
    check(prisma::decodePnm(reinterpret_cast<const uint8_t *>(ascii), std::strlen(ascii), back, err),
          "pnm ascii read");
    check(pixelAt(back, 0, 0)[0] == 255 && pixelAt(back, 1, 0)[1] == 250, "pnm ascii pixels");
    const uint8_t deep[] = {'P', '6', '\n', '1', ' ', '1', '\n', '6', '5', '5', '3', '5', '\n',
                            0xFF, 0xFF, 0x00, 0x00, 0x80, 0x80};
    check(prisma::decodePnm(deep, sizeof(deep), back, err), "pnm 16-bit read");
    check(pixelAt(back, 0, 0)[0] == 255 && pixelAt(back, 0, 0)[2] == 128, "pnm 16-bit pixels");
}

void testXbm() {
    std::string err;
    prisma::Rgba8Image picture = flatPicture(10, 3, false);
    std::vector<uint8_t> bytes = prisma::encodeXbm(picture, "flat", err);
    check(!bytes.empty(), "xbm write");
    std::string text(bytes.begin(), bytes.end());
    check(text.find("#define flat_width 10") != std::string::npos, "xbm names its size");
    prisma::Rgba8Image back;
    check(prisma::decodeXbm(text.c_str(), text.size(), back, err), "xbm read");
    bool bitOk = back.width == 10 && back.height == 3;
    for (int y = 0; y < 3 && bitOk; ++y)
        for (int x = 0; x < 10 && bitOk; ++x) {
            const uint8_t *p = pixelAt(picture, x, y);
            const int luma = (p[0] * 299 + p[1] * 587 + p[2] * 114 + 500) / 1000;
            const uint8_t want = luma < 128 ? 0 : 255;
            const uint8_t *q = pixelAt(back, x, y);
            if (q[0] != want || q[1] != want || q[2] != want || q[3] != 255) bitOk = false;
        }
    check(bitOk, "xbm roundtrip");

    const char *source = "#define t_width 4\n#define t_height 2\nstatic char t_bits[] = {0x01,0x02};";
    check(prisma::decodeXbm(source, std::strlen(source), back, err), "xbm source read");
    check(pixelAt(back, 0, 0)[0] == 0 && pixelAt(back, 1, 0)[0] == 255, "xbm bit order row 0");
    check(pixelAt(back, 0, 1)[0] == 255 && pixelAt(back, 1, 1)[0] == 0, "xbm bit order row 1");
}

void testXpm() {
    std::string err;
    // Four colors and a transparent white: the palette fits in one key a pixel, and the
    // colors come back exactly because there were few enough to keep.
    prisma::Rgba8Image picture = flatPicture(16, 8, true);
    std::vector<uint8_t> bytes = prisma::encodeXpm(picture, "flat", err);
    check(!bytes.empty(), "xpm write");
    std::string text(bytes.begin(), bytes.end());
    check(text.find("/* XPM */") != std::string::npos, "xpm header");
    check(text.find("c None") != std::string::npos, "xpm transparency");
    prisma::Rgba8Image back;
    check(prisma::decodeXpm(text.c_str(), text.size(), back, err), "xpm read");
    check(sameVisible(picture, back), "xpm roundtrip");
    check(back.alpha, "xpm roundtrip alpha");

    const char *source = "/* XPM */\nstatic char *v[] = {\n\"2 2 3 1\",\n\"a c None\",\n"
                         "\"b c #F00\",\n\"c c blue\",\n\"ac\",\n\"cb\"\n};\n";
    check(prisma::decodeXpm(source, std::strlen(source), back, err), "xpm source read");
    check(back.width == 2 && back.height == 2, "xpm source size");
    check(pixelAt(back, 0, 0)[3] == 0, "xpm source None");
    check(pixelAt(back, 1, 0)[2] == 255 && pixelAt(back, 1, 0)[0] == 0, "xpm source named blue");
    check(pixelAt(back, 1, 1)[0] == 255 && pixelAt(back, 1, 1)[1] == 0, "xpm source #F00");
}

void testRefusals() {
    std::string err;
    prisma::Rgba8Image out;
    const char *junk = "this is not a picture at all";
    const uint8_t *j = reinterpret_cast<const uint8_t *>(junk);
    err.clear();
    check(!prisma::decodeBmp(j, 27, out, err) && !err.empty(), "bmp refuses junk");
    err.clear();
    check(!prisma::decodeGif(j, 27, out, err) && !err.empty(), "gif refuses junk");
    err.clear();
    check(!prisma::decodeIco(j, 27, out, err) && !err.empty(), "ico refuses junk");
    err.clear();
    const char *badPnm = "P9\n1 1\n";
    check(!prisma::decodePnm(reinterpret_cast<const uint8_t *>(badPnm), 7, out, err),
          "pnm refuses a bad magic");
    err.clear();
    check(!prisma::decodeXbm(junk, 27, out, err) && !err.empty(), "xbm refuses junk");
    err.clear();
    check(!prisma::decodeXpm(junk, 27, out, err) && !err.empty(), "xpm refuses junk");
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    testBmp();
    testGif();
    testIco();
    testPnm();
    testXbm();
    testXpm();
    testRefusals();
    if (failures > 0) {
        std::printf("image_test: %d check(s) failed\n", failures);
        return 1;
    }
    std::printf("image_test: PASS\n");
    return 0;
}
