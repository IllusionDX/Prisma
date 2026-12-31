#include "paint/webpcodec.h"

#include <algorithm>
#include <cstring>

#include <webp/decode.h>
#include <webp/encode.h>
#if defined(PRISMA_HAVE_WEBPDEMUX)
#include <webp/demux.h>
#endif
#if defined(PRISMA_HAVE_WEBPMUX)
#include <webp/mux.h>
#endif

namespace prisma {

bool decodeWebp(const uint8_t* data, size_t len, WebpImage& out, std::string& err) {
    out = WebpImage{};
    if (!data || len < 12) {
        err = "WebP data is empty or truncated";
        return false;
    }

    WebPBitstreamFeatures features{};
    const VP8StatusCode status = WebPGetFeatures(data, len, &features);
    if (status != VP8_STATUS_OK || features.width <= 0 || features.height <= 0) {
        err = "Invalid or unsupported WebP bitstream";
        return false;
    }

    out.width = features.width;
    out.height = features.height;
    out.alpha = (features.has_alpha != 0);
    const int channels = out.alpha ? 4 : 3;
    const size_t stride = static_cast<size_t>(out.width) * static_cast<size_t>(channels);
    const size_t totalBytes = stride * static_cast<size_t>(out.height);
    out.samples.resize(totalBytes);

    const uint8_t* decodeData = data;
    size_t decodeLen = len;

#if defined(PRISMA_HAVE_WEBPDEMUX)
    WebPData wpData{data, len};
    WebPDemuxer* demux = WebPDemux(&wpData);
    WebPIterator frameIter{};
    bool hasFrameIter = false;
    if (demux) {
        WebPChunkIterator chunkIter{};
        if (WebPDemuxGetChunk(demux, "ICCP", 1, &chunkIter)) {
            if (chunkIter.chunk.bytes && chunkIter.chunk.size > 0) {
                out.profile.assign(chunkIter.chunk.bytes, chunkIter.chunk.bytes + chunkIter.chunk.size);
            }
            WebPDemuxReleaseChunkIterator(&chunkIter);
        }
        if (features.has_animation && WebPDemuxGetFrame(demux, 1, &frameIter)) {
            hasFrameIter = true;
            if (frameIter.fragment.bytes && frameIter.fragment.size > 0) {
                // Animated WebP: decode first frame onto full canvas if it covers the whole canvas,
                // otherwise fall through to WebPAnimDecoder or direct frame blit.
                if (frameIter.x_offset == 0 && frameIter.y_offset == 0 &&
                    frameIter.width == out.width && frameIter.height == out.height) {
                    decodeData = frameIter.fragment.bytes;
                    decodeLen = frameIter.fragment.size;
                } else {
                    std::fill(out.samples.begin(), out.samples.end(), 0u);
                    const int fw = std::min(frameIter.width, std::max(0, out.width - frameIter.x_offset));
                    const int fh = std::min(frameIter.height, std::max(0, out.height - frameIter.y_offset));
                    if (fw > 0 && fh > 0) {
                        std::vector<uint8_t> fbuf(static_cast<size_t>(frameIter.width) *
                                                  static_cast<size_t>(frameIter.height) *
                                                  static_cast<size_t>(channels));
                        const int fstride = frameIter.width * channels;
                        uint8_t* ok = out.alpha
                            ? WebPDecodeRGBAInto(frameIter.fragment.bytes, frameIter.fragment.size,
                                                 fbuf.data(), fbuf.size(), fstride)
                            : WebPDecodeRGBInto(frameIter.fragment.bytes, frameIter.fragment.size,
                                                fbuf.data(), fbuf.size(), fstride);
                        if (!ok) {
                            WebPDemuxReleaseIterator(&frameIter);
                            WebPDemuxDelete(demux);
                            err = "Failed to decode animated WebP first frame";
                            return false;
                        }
                        for (int y = 0; y < fh; ++y) {
                            std::memcpy(
                                out.samples.data() + (static_cast<size_t>(frameIter.y_offset + y) *
                                                      static_cast<size_t>(out.width) +
                                                      static_cast<size_t>(frameIter.x_offset)) *
                                                     static_cast<size_t>(channels),
                                fbuf.data() + static_cast<size_t>(y) * static_cast<size_t>(fstride),
                                static_cast<size_t>(fw) * static_cast<size_t>(channels));
                        }
                    }
                    WebPDemuxReleaseIterator(&frameIter);
                    WebPDemuxDelete(demux);
                    return true;
                }
            }
        }
    }
#endif

    uint8_t* decoded = out.alpha
        ? WebPDecodeRGBAInto(decodeData, decodeLen, out.samples.data(), totalBytes, static_cast<int>(stride))
        : WebPDecodeRGBInto(decodeData, decodeLen, out.samples.data(), totalBytes, static_cast<int>(stride));

#if defined(PRISMA_HAVE_WEBPDEMUX)
    if (hasFrameIter) WebPDemuxReleaseIterator(&frameIter);
    if (demux) WebPDemuxDelete(demux);
#endif

    if (!decoded) {
        out = WebpImage{};
        err = "WebP pixel decoding failed";
        return false;
    }
    return true;
}

std::vector<uint8_t> encodeWebp(const WebpImage& image, const WebpOptions& options, std::string& err) {
    if (image.width <= 0 || image.height <= 0) {
        err = "WebP encode received empty dimensions";
        return {};
    }
    const int channels = image.alpha ? 4 : 3;
    const size_t stride = static_cast<size_t>(image.width) * static_cast<size_t>(channels);
    if (image.samples.size() < stride * static_cast<size_t>(image.height)) {
        err = "WebP encode sample buffer is smaller than image dimensions";
        return {};
    }

    WebPConfig config{};
    if (!WebPConfigInit(&config)) {
        err = "WebPConfigInit failed";
        return {};
    }

    if (options.lossless) {
        if (!WebPConfigLosslessPreset(&config, 6)) {
            config.lossless = 1;
            config.quality = 75.0f;
            config.method = 4;
        }
        config.exact = image.alpha ? 1 : 0;
    } else {
        const float q = static_cast<float>(std::clamp(options.quality, 0, 100));
        if (!WebPConfigPreset(&config, WEBP_PRESET_DRAWING, q)) {
            config.quality = q;
        }
        config.method = 4;
        config.exact = image.alpha ? 1 : 0;
    }

    if (!WebPValidateConfig(&config)) {
        err = "Invalid WebP encoder configuration";
        return {};
    }

    WebPPicture pic{};
    if (!WebPPictureInit(&pic)) {
        err = "WebPPictureInit failed";
        return {};
    }
    pic.use_argb = 1;
    pic.width = image.width;
    pic.height = image.height;

    const int importOk = image.alpha
        ? WebPPictureImportRGBA(&pic, image.samples.data(), static_cast<int>(stride))
        : WebPPictureImportRGB(&pic, image.samples.data(), static_cast<int>(stride));
    if (!importOk) {
        WebPPictureFree(&pic);
        err = "WebPPictureImport failed";
        return {};
    }

    WebPMemoryWriter writer{};
    WebPMemoryWriterInit(&writer);
    pic.writer = WebPMemoryWrite;
    pic.custom_ptr = &writer;

    const int encOk = WebPEncode(&config, &pic);
    WebPPictureFree(&pic);
    if (!encOk || !writer.mem || writer.size == 0) {
        WebPMemoryWriterClear(&writer);
        err = "WebPEncode failed";
        return {};
    }

    std::vector<uint8_t> out(writer.mem, writer.mem + writer.size);
    WebPMemoryWriterClear(&writer);

#if defined(PRISMA_HAVE_WEBPMUX)
    const std::string xmp = xmpPacket(options.metadata);
    if (!options.profile.empty() || !xmp.empty()) {
        WebPData bitstream{out.data(), out.size()};
        WebPMux* mux = WebPMuxCreate(&bitstream, 1);
        if (mux) {
            bool muxOk = true;
            if (!options.profile.empty()) {
                WebPData icc{options.profile.data(), options.profile.size()};
                if (WebPMuxSetChunk(mux, "ICCP", &icc, 1) != WEBP_MUX_OK) muxOk = false;
            }
            if (muxOk && !xmp.empty()) {
                WebPData xmpData{reinterpret_cast<const uint8_t*>(xmp.data()), xmp.size()};
                if (WebPMuxSetChunk(mux, "XMP ", &xmpData, 1) != WEBP_MUX_OK) muxOk = false;
            }
            if (muxOk) {
                WebPData assembled{};
                if (WebPMuxAssemble(mux, &assembled) == WEBP_MUX_OK &&
                    assembled.bytes && assembled.size > 0) {
                    out.assign(assembled.bytes, assembled.bytes + assembled.size);
                    WebPDataClear(&assembled);
                }
            }
            WebPMuxDelete(mux);
        }
    }
#endif

    return out;
}

} // namespace prisma
