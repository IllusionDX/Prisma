#include "paint/pngcodec.h"

#include "paint/document.h"        // kInchInMeters, the same conversion the other paths use
#include "paint/quantize.h"

#include <png.h>

#include <algorithm>
#include <cmath>
#include <csetjmp>
#include <cstring>

namespace prisma {

namespace {

// libpng hands 16-bit samples over in the file's own order, which is big-endian, so a
// little-endian machine has to say so. Asked rather than assumed, so the code is right
// wherever it is built.
bool littleEndian()
{
    const uint16_t one = 1;
    uint8_t firstByte = 0;
    std::memcpy(&firstByte, &one, 1);
    return firstByte == 1;
}

// libpng's own handlers print to stderr and then jump. A file this cannot read is something
// the caller reports as a message - the same reason libtiff's handler is turned off - so
// these say nothing and leave the failing call for the setjmp above.
void onPngError(png_structp png, png_const_charp)
{
    longjmp(png_jmpbuf(png), 1);
}

void onPngWarning(png_structp, png_const_charp) {}

// libpng writes through a callback, so the file lands in memory and the caller writes it
// where it belongs - which also keeps a path with anything but ASCII in it out of the
// library's hands.
void writeToMemory(png_structp png, png_bytep data, png_size_t length)
{
    auto *out = static_cast<std::vector<uint8_t> *>(png_get_io_ptr(png));
    out->insert(out->end(), data, data + length);
}

// And it reads through one, so the file's bytes are handed to it from memory rather than
// from a file the library would open itself. The reader walks them, which is why the
// callback is told how far it has got.
struct MemorySource {
    const uint8_t *data = nullptr;
    size_t length = 0;
    size_t at = 0;
};

void readFromMemory(png_structp png, png_bytep out, png_size_t length)
{
    auto *source = static_cast<MemorySource *>(png_get_io_ptr(png));
    if (length > source->length - source->at) png_error(png, "the file ends early");
    std::memcpy(out, source->data + source->at, length);
    source->at += length;
}

} // namespace

bool decodePng(const uint8_t *data, size_t len, PngImage &out, std::string &err)
{
    if (!data || len == 0) {
        err = "png: no data";
        return false;
    }

    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, onPngError,
                                             onPngWarning);
    if (!png) {
        err = "png: cannot create the reader";
        return false;
    }
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, nullptr, nullptr);
        err = "png: cannot create the reader's information";
        return false;
    }

    // libpng reports anything it does not like by jumping back here, so the landing place
    // has to be set before the calls that can jump - and a file that sent it here leaves
    // nothing half-read behind.
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, nullptr);
        out = PngImage{};
        err = "png: the library refused the file";
        return false;
    }

    // The format's own largest picture, so that a file claiming something absurd is refused
    // rather than asked for.
    png_set_user_limits(png, 65535, 65535);

    MemorySource source{data, len, 0};
    png_set_read_fn(png, &source, readFromMemory);
    png_read_info(png, info);

    png_uint_32 width = 0, height = 0;
    int bitDepth = 0, colorType = 0, interlace = 0, compression = 0, filter = 0;
    png_get_IHDR(png, info, &width, &height, &bitDepth, &colorType, &interlace, &compression,
                 &filter);
    if (width == 0 || height == 0) {
        png_destroy_read_struct(&png, &info, nullptr);
        err = "png: the file has no picture in it";
        return false;
    }

    // Everything this does not store is turned into what it does: palette indices into their
    // colors, one-, two- and four-bit samples into eight, gray into color, a transparency
    // chunk into an alpha channel, and the file's big-endian sixteen-bit samples into the
    // order this machine works in.
    if (colorType == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (bitDepth < 8) png_set_packing(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    if (bitDepth == 16 && littleEndian()) png_set_swap(png);
    // An interlaced file is written a pass at a time and it is libpng that weaves it back
    // together, so one call reads both kinds.
    png_set_interlace_handling(png);
    png_read_update_info(png, info);

    const int depth = png_get_bit_depth(png, info);
    const int channels = png_get_channels(png, info);
    if ((depth != 8 && depth != 16) || (channels != 3 && channels != 4)) {
        png_destroy_read_struct(&png, &info, nullptr);
        err = "png: the file came out as something other than color at eight or sixteen bits";
        return false;
    }

    out.width = int(width);
    out.height = int(height);
    out.bytesPerChannel = depth / 8;
    out.alpha = channels == 4;
    out.samples.assign(size_t(width) * size_t(height) * size_t(channels)
                           * size_t(out.bytesPerChannel),
                       0);

    // The resolution, when the file says it in the pHYs chunk.
    png_uint_32 xPerMeter = 0, yPerMeter = 0;
    int unit = 0;
    if ((png_get_pHYs(png, info, &xPerMeter, &yPerMeter, &unit) & PNG_INFO_pHYs) != 0
        && unit == PNG_RESOLUTION_METER && xPerMeter > 0)
        out.dpi = double(xPerMeter) * kInchInMeters;

    // The profile, when the file carries one in an iCCP chunk. A file that only names sRGB
    // reads as no profile at all, which is the same thing: sRGB is what a file without one
    // is taken to be.
    png_charp profileName = nullptr;
    int profileCompression = 0;
    png_bytep profileBytes = nullptr;
    png_uint_32 profileLength = 0;
    if (png_get_iCCP(png, info, &profileName, &profileCompression, &profileBytes,
                     &profileLength)
            == PNG_INFO_iCCP
        && profileBytes && profileLength > 0)
        out.profile.assign(profileBytes, profileBytes + profileLength);

    // The picture is read whole: libpng is given a row each, and it is the library that puts
    // the rows of an interlaced file in their places.
    const size_t rowBytes = size_t(width) * size_t(channels) * size_t(out.bytesPerChannel);
    std::vector<png_bytep> rows;
    rows.resize(size_t(height));
    for (png_uint_32 y = 0; y < height; ++y)
        rows[size_t(y)] = out.samples.data() + size_t(y) * rowBytes;
    png_read_image(png, rows.data());
    png_read_end(png, nullptr);

    png_destroy_read_struct(&png, &info, nullptr);
    return true;
}

std::vector<uint8_t> encodePng(const PngImage &image, const PngOptions &options,
                               std::string &err)
{
    std::vector<uint8_t> out;
    if (image.width <= 0 || image.height <= 0
        || (image.bytesPerChannel != 1 && image.bytesPerChannel != 2)) {
        err = "png: nothing to write";
        return out;
    }
    if (options.indexed && image.bytesPerChannel != 1) {
        err = "png: an indexed file has eight-bit colors";
        return out;
    }
    const int channels = image.alpha ? 4 : 3;
    const size_t rowBytes = size_t(image.width) * size_t(channels) * size_t(image.bytesPerChannel);
    if (image.samples.size() < rowBytes * size_t(image.height)) {
        err = "png: the samples are shorter than the picture";
        return out;
    }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, onPngError,
                                              onPngWarning);
    if (!png) {
        err = "png: cannot create the writer";
        return out;
    }
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_write_struct(&png, nullptr);
        err = "png: cannot create the writer's information";
        return out;
    }

    // libpng reports anything it does not like by jumping back here, so the landing place
    // has to be set before the calls that can jump. Nothing before this point touched
    // `out`, which is what makes it safe to leave it alone on the way out.
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        err = "png: the library refused the picture or one of its settings";
        return {};
    }

    png_set_write_fn(png, &out, writeToMemory, nullptr);

    // What the file says about who made it: the XMP packet in an iTXt, which is what a
    // program that understands metadata reads, and four plain keys beside it, which is
    // what everything else reads. The strings have to outlive png_write_info, so they
    // are made here and the chunk table only points at them.
    std::string xmp;
    std::string title;
    std::string author;
    std::string copyright;
    std::string software;
    std::vector<png_text> texts;
    if (!metadataEmpty(options.metadata)) {
        xmp = xmpPacket(options.metadata);
        title = options.metadata.title;
        author = options.metadata.author;
        copyright = options.metadata.copyright;
        software = options.metadata.software;
        const auto add = [&texts](const char *key, std::string &value, bool xmpChunk) {
            if (value.empty()) return;
            png_text entry{};
            entry.compression = xmpChunk ? PNG_ITXT_COMPRESSION_NONE : PNG_TEXT_COMPRESSION_NONE;
            entry.key = const_cast<char *>(key);
            entry.text = value.data();
            if (xmpChunk) entry.itxt_length = value.size();
            else entry.text_length = value.size();
            texts.push_back(entry);
        };
        add("XML:com.adobe.xmp", xmp, true);
        add("Title", title, false);
        add("Author", author, false);
        add("Copyright", copyright, false);
        add("Software", software, false);
    }

    // An indexed file: the quantiser says which colors the picture uses and which one each
    // of its pixels is, and the writer puts the palette in and the pixels in as indices.
    IndexedPicture indexed;
    int bitDepth = image.bytesPerChannel * 8;
    int colorType = image.alpha ? PNG_COLOR_TYPE_RGBA : PNG_COLOR_TYPE_RGB;
    std::vector<png_color> palette;
    std::vector<png_byte> transparency;
    size_t packedRowBytes = 0;
    if (options.indexed) {
        indexed = quantizeToPalette(image.samples.data(), image.width, image.height, image.alpha);
        bitDepth = indexed.bitsPerPixel;
        colorType = PNG_COLOR_TYPE_PALETTE;
        const int entry = image.alpha ? 4 : 3;
        palette.resize(size_t(indexed.colorCount));
        for (int i = 0; i < indexed.colorCount; ++i) {
            palette[size_t(i)].red = indexed.colors[size_t(i) * size_t(entry) + 0];
            palette[size_t(i)].green = indexed.colors[size_t(i) * size_t(entry) + 1];
            palette[size_t(i)].blue = indexed.colors[size_t(i) * size_t(entry) + 2];
        }
        if (image.alpha) {
            // Up to the last entry that is not opaque: the ones past it are seen through by
            // nothing, so leaving them out only makes the chunk shorter.
            int through = 0;
            for (int i = 0; i < indexed.colorCount; ++i)
                if (indexed.colors[size_t(i) * 4 + 3] != 255) through = i + 1;
            if (through > 0) {
                transparency.resize(size_t(through));
                for (int i = 0; i < through; ++i)
                    transparency[size_t(i)] = indexed.colors[size_t(i) * 4 + 3];
            }
        }
        packedRowBytes = (size_t(image.width) * size_t(bitDepth) + 7) / 8;
    }

    png_set_IHDR(png, info, png_uint_32(image.width), png_uint_32(image.height), bitDepth,
                 colorType, options.interlaced ? PNG_INTERLACE_ADAM7 : PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    if (options.indexed) {
        png_set_PLTE(png, info, palette.data(), indexed.colorCount);
        if (!transparency.empty())
            png_set_tRNS(png, info, transparency.data(), int(transparency.size()), nullptr);
    }

    if (options.dpi > 0.0) {
        // The pHYs chunk is pixels per meter, and whole ones: the same conversion the Qt
        // side does for the formats Qt writes.
        const png_uint_32 perMeter = png_uint_32(std::lround(options.dpi / kInchInMeters));
        png_set_pHYs(png, info, perMeter, perMeter, PNG_RESOLUTION_METER);
    }
    if (!options.profile.empty()) {
        // The name in the chunk is cosmetic: the profile carries its own description, and
        // that is what anything reading it shows. The compression is the chunk's own, which
        // the library handles.
        png_set_iCCP(png, info, "ICC profile", PNG_COMPRESSION_TYPE_BASE, options.profile.data(),
                     png_uint_32(options.profile.size()));
    }
    png_set_compression_level(png, std::clamp(options.compression, 0, 9));
    if (!texts.empty()) png_set_text(png, info, texts.data(), int(texts.size()));
    png_write_info(png, info);

    // An interlaced file is written a pass at a time, and libpng reorders the rows itself:
    // the same loop serves both, which is why the passes are asked for here rather than
    // worked out.
    //
    // The file's 16-bit samples are big-endian and this machine's are not, so a row is
    // swapped into a buffer of its own on the way out. libpng's png_set_swap is a reading
    // transformation and does nothing here, which the 16-bit round trip in canvas_test
    // caught: without the swap, 21823 came back as 16213.
    const bool swapSamples =
        !options.indexed && image.bytesPerChannel == 2 && littleEndian();
    std::vector<uint8_t> swapped;
    std::vector<uint8_t> packed;
    const int passes = options.interlaced ? png_set_interlace_handling(png) : 1;
    for (int pass = 0; pass < passes; ++pass)
        for (int y = 0; y < image.height; ++y) {
            if (options.indexed) {
                const uint8_t *indices = indexed.indices.data()
                                         + size_t(y) * size_t(image.width);
                if (bitDepth == 8) {
                    png_write_row(png, const_cast<png_bytep>(indices));
                    continue;
                }
                // Libpng is handed the row already packed, most significant index first and
                // the row whole, which is what the format stores: at eight bits an index
                // there is nothing to pack and the row goes as it is.
                const size_t perByte = size_t(8 / bitDepth);
                packed.assign(packedRowBytes, 0);
                for (int x = 0; x < image.width; ++x) {
                    const size_t slot = size_t(x) / perByte;
                    const int shift = 8 - bitDepth * int(size_t(x) % perByte + 1);
                    packed[slot] |= uint8_t(indices[x] << shift);
                }
                png_write_row(png, packed.data());
                continue;
            }
            png_bytep row = const_cast<png_bytep>(image.samples.data() + size_t(y) * rowBytes);
            if (swapSamples) {
                swapped.assign(row, row + rowBytes);
                for (size_t i = 0; i + 1 < swapped.size(); i += 2)
                    std::swap(swapped[i], swapped[i + 1]);
                png_write_row(png, swapped.data());
            } else {
                png_write_row(png, row);
            }
        }

    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    return out;
}

} // namespace prisma
