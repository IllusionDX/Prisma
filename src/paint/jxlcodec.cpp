#include "paint/jxlcodec.h"

#include <jxl/decode.h>
#include <jxl/decode_cxx.h>
#include <jxl/encode.h>
#include <jxl/encode_cxx.h>
#include <jxl/resizable_parallel_runner.h>
#include <jxl/resizable_parallel_runner_cxx.h>
#include <jxl/types.h>

namespace prisma {

namespace {

// The pixel format the decoder or the encoder is asked for: as many channels as the
// samples have, in the kind they are stored in. libjxl names the four combinations a
// document can be in, and a half is its own type there.
JxlPixelFormat pixelFormatFor(int bytesPerChannel, bool floating, bool alpha)
{
    JxlDataType type = JXL_TYPE_UINT8;
    if (floating)
        type = bytesPerChannel > 2 ? JXL_TYPE_FLOAT : JXL_TYPE_FLOAT16;
    else if (bytesPerChannel > 1)
        type = JXL_TYPE_UINT16;
    return JxlPixelFormat{alpha ? uint32_t(4) : uint32_t(3), type, JXL_NATIVE_ENDIAN, 0};
}

// How many bits of exponent a floating-point sample of this size has, which is what
// tells libjxl that the bits are an IEEE number and of which size.
uint32_t exponentBitsFor(int bytesPerChannel)
{
    return bytesPerChannel > 2 ? 8u : 5u;
}

} // namespace

bool isJxl(const uint8_t *data, size_t len)
{
    if (!data || len == 0) return false;
    const JxlSignature signature = JxlSignatureCheck(data, len);
    return signature == JXL_SIG_CONTAINER || signature == JXL_SIG_CODESTREAM;
}

bool decodeJxl(const uint8_t *data, size_t len, JxlImage &out, std::string &err)
{
    if (!data || len == 0) {
        err = "jxl: empty input";
        return false;
    }

    JxlDecoderPtr decoder = JxlDecoderMake(nullptr);
    if (!decoder) {
        err = "jxl: cannot create the decoder";
        return false;
    }
    // Only the data events are subscribed to: JXL_DEC_NEED_IMAGE_OUT_BUFFER is a status,
    // not an event flag, and the decoder hands it over anyway when it wants somewhere to
    // put the pixels. Passing it here makes the whole mask invalid and the call fail.
    if (JxlDecoderSubscribeEvents(decoder.get(), JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING |
                                                      JXL_DEC_FULL_IMAGE) != JXL_DEC_SUCCESS) {
        err = "jxl: cannot subscribe to decoder events";
        return false;
    }

    // Several megapixels are worth spreading over the cores.
    JxlResizableParallelRunnerPtr runner = JxlResizableParallelRunnerMake(nullptr);
    if (runner && JxlDecoderSetParallelRunner(decoder.get(), JxlResizableParallelRunner,
                                              runner.get()) != JXL_DEC_SUCCESS) {
        err = "jxl: cannot set the parallel runner";
        return false;
    }

    JxlDecoderSetInput(decoder.get(), data, len);
    JxlDecoderCloseInput(decoder.get());

    JxlBasicInfo info{};
    bool haveInfo = false;

    for (;;) {
        const JxlDecoderStatus status = JxlDecoderProcessInput(decoder.get());
        switch (status) {
        case JXL_DEC_ERROR:
            err = "jxl: decode error";
            return false;
        case JXL_DEC_NEED_MORE_INPUT:
            err = "jxl: truncated file";
            return false;
        case JXL_DEC_BASIC_INFO:
            {
                if (JxlDecoderGetBasicInfo(decoder.get(), &info) != JXL_DEC_SUCCESS) {
                    err = "jxl: cannot read the basic info";
                    return false;
                }
                if (info.xsize == 0 || info.ysize == 0 || info.xsize > (uint32_t)1 << 16 ||
                    info.ysize > (uint32_t)1 << 16) {
                    err = "jxl: unusable image size";
                    return false;
                }
                out.width = (int)info.xsize;
                out.height = (int)info.ysize;
                // The kind and depth the file stores is what it is handed over at, so a
                // 16-bit file can become a 16-bit document and a floating-point one a
                // floating-point document.
                out.floating = info.exponent_bits_per_sample > 0;
                out.bytesPerChannel =
                    out.floating ? (info.bits_per_sample > 16 ? 4 : 2)
                                 : (info.bits_per_sample > 8 ? 2 : 1);
                // And whether it carries an alpha channel is the file's answer, so a file
                // without one is handed over with three channels per pixel rather than with
                // an opaque fourth this codec invented.
                out.alpha = info.alpha_bits > 0;
                const size_t channels = out.alpha ? 4 : 3;
                out.samples.assign(size_t(out.width) * out.height * channels *
                                       size_t(out.bytesPerChannel),
                                   0);
                haveInfo = true;
                if (runner) {
                    JxlResizableParallelRunnerSetThreads(
                        runner.get(),
                        JxlResizableParallelRunnerSuggestThreads(info.xsize, info.ysize));
                }
            }
            break;
        case JXL_DEC_NEED_IMAGE_OUT_BUFFER:
            if (!haveInfo) {
                err = "jxl: output buffer requested before the header";
                return false;
            }
            {
                const JxlPixelFormat format =
                    pixelFormatFor(out.bytesPerChannel, out.floating, out.alpha);
                if (JxlDecoderSetImageOutBuffer(decoder.get(), &format, out.samples.data(),
                                                out.samples.size()) != JXL_DEC_SUCCESS) {
                    err = "jxl: cannot set the output buffer";
                    return false;
                }
            }
            break;
        case JXL_DEC_FULL_IMAGE:
            // A single image, or the first frame of an animation. Nothing to fill in: what
            // the file does not have, the buffer does not have either.
            return true;
        case JXL_DEC_SUCCESS:
            return true;
        case JXL_DEC_COLOR_ENCODING: {
            // What the pixels mean, as the file has it: the profile when it carries one, and
            // one the library makes out of the stored color encoding when it does not. A
            // document adopts either, which is the difference between assigning and
            // converting.
            size_t size = 0;
            if (JxlDecoderGetICCProfileSize(decoder.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL,
                                            &size)
                    == JXL_DEC_SUCCESS
                && size > 0) {
                std::vector<uint8_t> profile(size);
                if (JxlDecoderGetColorAsICCProfile(decoder.get(),
                                                   JXL_COLOR_PROFILE_TARGET_ORIGINAL,
                                                   profile.data(), size)
                    == JXL_DEC_SUCCESS)
                    out.profile = std::move(profile);
            }
            break;
        }
        default:
            break;   // previews, boxes and the other optional events
        }
    }
}

std::vector<uint8_t> encodeJxlLossless(const JxlImage &image, std::string &err)
{
    std::vector<uint8_t> out;
    // The sample size the file is written with: whatever the picture is made of, with
    // nothing converted on the way. A float32 document is four bytes per channel, not two.
    const int bytesPerChannel = image.bytesPerChannel == 4 ? 4
                                : image.bytesPerChannel == 2 ? 2 : 1;
    const int channels = image.alpha ? 4 : 3;
    const size_t expected =
        size_t(image.width) * image.height * channels * size_t(bytesPerChannel);
    if (image.width <= 0 || image.height <= 0 || image.samples.size() < expected) {
        err = "jxl: nothing to encode";
        return out;
    }

    JxlEncoderPtr encoder = JxlEncoderMake(nullptr);
    if (!encoder) {
        err = "jxl: cannot create the encoder";
        return out;
    }
    JxlResizableParallelRunnerPtr runner = JxlResizableParallelRunnerMake(nullptr);
    if (runner && JxlEncoderSetParallelRunner(encoder.get(), JxlResizableParallelRunner,
                                              runner.get()) != JXL_ENC_SUCCESS) {
        err = "jxl: cannot set the parallel runner";
        return out;
    }

    JxlBasicInfo info{};
    JxlEncoderInitBasicInfo(&info);
    info.xsize = (uint32_t)image.width;
    info.ysize = (uint32_t)image.height;
    // The depth and the kind of the samples is what the file keeps: a lossless save does
    // not convert, and the encoder is given the same channels it is given values for.
    info.bits_per_sample = uint32_t(8 * bytesPerChannel);
    info.exponent_bits_per_sample = image.floating ? exponentBitsFor(bytesPerChannel) : 0;
    info.num_color_channels = 3;
    info.num_extra_channels = image.alpha ? 1 : 0;
    info.alpha_bits = image.alpha ? uint32_t(8 * bytesPerChannel) : 0;
    info.alpha_exponent_bits = image.alpha && image.floating ? exponentBitsFor(bytesPerChannel) : 0;
    info.alpha_premultiplied = JXL_FALSE;
    // Keep the values as they are: this is a lossless save, not a conversion.
    info.uses_original_profile = JXL_TRUE;
    if (JxlEncoderSetBasicInfo(encoder.get(), &info) != JXL_ENC_SUCCESS) {
        err = "jxl: cannot set the image info";
        return out;
    }

    if (!image.profile.empty()) {
        // The profile the picture is in, written as it is: the library takes either this or a
        // color encoding, and only one of the two, which is why the sRGB default below is
        // only set when there is no profile to write.
        if (JxlEncoderSetICCProfile(encoder.get(), image.profile.data(), image.profile.size())
            != JXL_ENC_SUCCESS) {
            err = "jxl: cannot set the color profile";
            return out;
        }
    } else {
        JxlColorEncoding color{};
        JxlColorEncodingSetToSRGB(&color, JXL_FALSE);
        if (JxlEncoderSetColorEncoding(encoder.get(), &color) != JXL_ENC_SUCCESS) {
            err = "jxl: cannot set the color encoding";
            return out;
        }
    }

    JxlEncoderFrameSettings *frame = JxlEncoderFrameSettingsCreate(encoder.get(), nullptr);
    if (!frame) {
        err = "jxl: cannot create the frame settings";
        return out;
    }
    if (JxlEncoderSetFrameLossless(frame, JXL_TRUE) != JXL_ENC_SUCCESS) {
        err = "jxl: cannot ask for lossless";
        return out;
    }
    // The lossless path is the modular encoder, and its default effort is meant for
    // archival: this is an interactive save.
    JxlEncoderFrameSettingsSetOption(frame, JXL_ENC_FRAME_SETTING_EFFORT, 3);

    const JxlPixelFormat format = pixelFormatFor(bytesPerChannel, image.floating, image.alpha);
    if (JxlEncoderAddImageFrame(frame, &format, image.samples.data(), image.samples.size()) !=
        JXL_ENC_SUCCESS) {
        err = "jxl: cannot add the frame";
        return out;
    }
    JxlEncoderCloseInput(encoder.get());

    out.resize(64 * 1024);
    uint8_t *next = out.data();
    size_t available = out.size();
    for (;;) {
        const JxlEncoderStatus status = JxlEncoderProcessOutput(encoder.get(), &next, &available);
        if (status == JXL_ENC_SUCCESS) break;
        if (status != JXL_ENC_NEED_MORE_OUTPUT) {
            err = "jxl: encode failed";
            out.clear();
            return out;
        }
        const size_t used = size_t(next - out.data());
        out.resize(out.size() * 2);
        next = out.data() + used;
        available = out.size() - used;
    }
    out.resize(size_t(next - out.data()));
    return out;
}

} // namespace prisma
