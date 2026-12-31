#include "paint/jpegcodec.h"

#include <jpeglib.h>

#include <algorithm>
#include <csetjmp>
#include <cmath>
#include <cstring>
#include <utility>

namespace prisma {

namespace {

// libjpeg reports anything it does not like by calling error_exit, which is expected to
// not return: this one leaves through the setjmp the caller set up, with the message kept
// so it can be handed on.
struct JpegError {
    jpeg_error_mgr base;
    std::jmp_buf landing;
    std::string message;
};

void onError(j_common_ptr info)
{
    auto *error = reinterpret_cast<JpegError *>(info->err);
    char text[JMSG_LENGTH_MAX] = {0};
    (*info->err->format_message)(info, text);
    error->message = text;
    std::longjmp(error->landing, 1);
}

// What the file says its resolution is, in dots per inch. A file that only states an aspect
// ratio, which is what libjpeg's own default is, says nothing about a resolution at all.
double dpiOf(const jpeg_decompress_struct &info)
{
    if (info.density_unit == 0 || info.X_density == 0) return 0.0;
    return double(info.X_density) * (info.density_unit == 2 ? 2.54 : 1.0);
}

} // namespace

bool decodeJpeg(const uint8_t *data, size_t len, JpegImage &out, std::string &err)
{
    if (!data || len == 0) {
        err = "jpeg: no data";
        return false;
    }

    jpeg_decompress_struct info;
    JpegError error;
    info.err = jpeg_std_error(&error.base);
    error.base.error_exit = onError;
    if (setjmp(error.landing)) {
        jpeg_destroy_decompress(&info);
        err = error.message.empty() ? "jpeg: the library refused the file" : error.message;
        return false;
    }

    jpeg_create_decompress(&info);
    // A JPEG carries a profile in APP2 markers, and it may need several of them, so they are
    // all kept and put back together below rather than read one at a time.
    jpeg_save_markers(&info, JPEG_APP0 + 2, 0xFFFF);
    // The file is already in memory, which is how the other codecs here work as well.
    jpeg_mem_src(&info, data, static_cast<unsigned long>(len));
    jpeg_read_header(&info, TRUE);

    // The pieces of a profile, in the order their own headers say rather than in the order
    // they were found in: a profile bigger than one marker is split, and the pieces say
    // which they are.
    std::vector<std::pair<int, jpeg_saved_marker_ptr>> pieces;
    for (jpeg_saved_marker_ptr marker = info.marker_list; marker; marker = marker->next) {
        if (marker->marker != JPEG_APP0 + 2 || marker->data_length <= 14) continue;
        if (std::memcmp(marker->data, "ICC_PROFILE\0", 12) != 0) continue;
        pieces.emplace_back(int(marker->data[12]), marker);
    }
    std::sort(pieces.begin(), pieces.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &piece : pieces) {
        const jpeg_saved_marker_ptr marker = piece.second;
        const uint8_t *bytes = marker->data + 14;
        out.profile.insert(out.profile.end(), bytes, bytes + (marker->data_length - 14));
    }

    // Inks are kept as inks: a CMYK or YCCK file comes back as four channels rather than
    // being turned into color the way Qt turns it.
    const bool inks = info.jpeg_color_space == JCS_CMYK || info.jpeg_color_space == JCS_YCCK;
    info.out_color_space = inks ? JCS_CMYK : JCS_RGB;
    jpeg_start_decompress(&info);

    out.width = int(info.output_width);
    out.height = int(info.output_height);
    out.cmyk = inks;
    out.dpi = dpiOf(info);
    const int channels = inks ? 4 : 3;
    out.samples.assign(size_t(out.width) * size_t(out.height) * size_t(channels), 0);

    const size_t rowBytes = size_t(out.width) * size_t(channels);
    // The rows go in as few calls as the library takes: one a row was nine thousand calls to move the same buffer.
    while (info.output_scanline < info.output_height) {
        const size_t first = size_t(info.output_scanline);
        const size_t left = size_t(info.output_height) - first;
        std::vector<JSAMPROW> rows(left);
        for (size_t i = 0; i < left; ++i)
            rows[i] = out.samples.data() + (first + i) * rowBytes;
        jpeg_read_scanlines(&info, rows.data(), JDIMENSION(left));
    }

    jpeg_finish_decompress(&info);
    jpeg_destroy_decompress(&info);
    return true;
}

std::vector<uint8_t> encodeJpeg(const JpegImage &image, const JpegOptions &options,
                                std::string &err)
{
    std::vector<uint8_t> out;
    const int channels = image.cmyk ? 4 : 3;
    const size_t rowBytes = size_t(image.width) * size_t(channels);
    if (image.width <= 0 || image.height <= 0
        || image.samples.size() < rowBytes * size_t(image.height)) {
        err = "jpeg: nothing to write";
        return out;
    }

    jpeg_compress_struct info;
    JpegError error;
    info.err = jpeg_std_error(&error.base);
    error.base.error_exit = onError;
    if (setjmp(error.landing)) {
        jpeg_destroy_compress(&info);
        out.clear();
        err = error.message.empty() ? "jpeg: the library refused the picture" : error.message;
        return out;
    }

    unsigned char *bytes = nullptr;
    unsigned long size = 0;
    jpeg_create_compress(&info);
    jpeg_mem_dest(&info, &bytes, &size);

    info.image_width = JDIMENSION(image.width);
    info.image_height = JDIMENSION(image.height);
    info.input_components = channels;
    info.in_color_space = image.cmyk ? JCS_CMYK : JCS_RGB;
    jpeg_set_defaults(&info);
    if (image.cmyk) jpeg_set_colorspace(&info, JCS_CMYK);
    jpeg_set_quality(&info, std::clamp(options.quality, 0, 100), TRUE);
    info.optimize_coding = options.optimized ? TRUE : FALSE;

    // The sampling factors are what the subsampling is: the first component carries the
    // detail and the color follows it, so 4:4:4 is one and one everywhere, 4:2:2 halves the
    // color across, and 4:2:0 halves it both ways - which is the first component's factors
    // changing while the other two stay at one.
    //
    // Setting the color ones to two as well was twelve blocks in an MCU where a JPEG allows
    // ten, so libjpeg refused the file: a color JPEG save had been broken since the
    // subsampling landed, and no test wrote one until the profile test did.
    const int lumaAcross = options.subsampling == JpegSubsampling::Full ? 1 : 2;
    const int lumaDown = options.subsampling == JpegSubsampling::Quarter ? 2 : 1;
    info.comp_info[0].h_samp_factor = lumaAcross;
    info.comp_info[0].v_samp_factor = lumaDown;
    for (int component = 1; component < channels; ++component) {
        info.comp_info[component].h_samp_factor = 1;
        info.comp_info[component].v_samp_factor = 1;
    }

    if (options.dpi > 0.0) {
        info.density_unit = 1;                       // dots per inch
        info.X_density = UINT16(std::lround(options.dpi));
        info.Y_density = UINT16(std::lround(options.dpi));
        // A CMYK JPEG is written with the Adobe marker and no JFIF header, and the Adobe one
        // has nowhere to say what the resolution is: for inks it travels only in formats that
        // have a field for it. Color keeps it, which is what the check in canvas_test sees.
    }
    if (options.progressive) jpeg_simple_progression(&info);

    jpeg_start_compress(&info, TRUE);

    if (!options.profile.empty()) {
        // APP2 in pieces of what one marker can hold, each piece saying which it is and how
        // many there are: that is how a JPEG carries a profile too big for one marker, and
        // how the reader above puts it back together.
        const size_t perPiece = 65533 - 14;                 // the marker, minus its own header
        const int total = int((options.profile.size() + perPiece - 1) / perPiece);
        for (int piece = 0; piece < total; ++piece) {
            const size_t begin = size_t(piece) * perPiece;
            const size_t length = std::min(perPiece, options.profile.size() - begin);
            std::vector<uint8_t> marker(14 + length, 0);
            std::memcpy(marker.data(), "ICC_PROFILE\0", 12);
            marker[12] = uint8_t(piece + 1);
            marker[13] = uint8_t(total);
            std::memcpy(marker.data() + 14, options.profile.data() + begin, length);
            jpeg_write_marker(&info, JPEG_APP0 + 2, marker.data(),
                              static_cast<unsigned int>(marker.size()));
        }
    }

    if (!metadataEmpty(options.metadata)) {
        // The packet goes in an APP1 whose first bytes are the namespace, which is how a
        // reader tells an XMP APP1 from an EXIF one.
        const std::string packet = xmpPacket(options.metadata);
        static const char kXmpNamespace[] = "http://ns.adobe.com/xap/1.0/";
        std::vector<uint8_t> marker;
        marker.insert(marker.end(), kXmpNamespace, kXmpNamespace + sizeof(kXmpNamespace));
        marker.insert(marker.end(), packet.begin(), packet.end());
        jpeg_write_marker(&info, JPEG_APP0 + 1, marker.data(), unsigned(marker.size()));
    }

    while (info.next_scanline < info.image_height) {
        JSAMPROW rows[1] = {const_cast<JSAMPROW>(image.samples.data()
                                                 + size_t(info.next_scanline) * rowBytes)};
        jpeg_write_scanlines(&info, rows, 1);
    }
    jpeg_finish_compress(&info);
    jpeg_destroy_compress(&info);

    if (bytes && size > 0) out.assign(bytes, bytes + size);
    if (bytes) free(bytes);
    if (out.empty()) err = "jpeg: the encoder produced nothing";
    return out;
}

} // namespace prisma
