#include "Hardware.h"

#include "Log.h"

#include <cstring>
#include <map>
#include <mutex>

namespace msm {

// One device per method for the whole program, created when it is first needed. They are never closed: drivers
// may be gone already when the program ends.
static AVBufferRef *deviceFor(AVHWDeviceType type)
{
    static std::mutex mutex;
    static auto &devices = *new std::map<AVHWDeviceType, AVBufferRef *>;
    std::lock_guard lock(mutex);
    const auto [it, added] = devices.try_emplace(type, nullptr);
    if (added && av_hwdevice_ctx_create(&it->second, type, nullptr, nullptr, 0) < 0) {
        it->second = nullptr;
        log(LogLevel::Info, std::string("no device for ") + av_hwdevice_get_type_name(type));
    }
    return it->second;
}

static AVPixelFormat chooseFormat(AVCodecContext *context, const AVPixelFormat *formats)
{
    auto &gpu = *static_cast<GpuDecoding *>(context->opaque);
    for (const AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (*f == gpu.format)
            return *f;
    gpu.refused = true; // FFmpeg asks again without the format of the GPU when that did not work
    return AV_PIX_FMT_NONE;
}

const AVCodec *findGpuDecoder(AVCodecID id, unsigned failed, GpuDecoding &gpu)
{
    for (const AVHWDeviceType type : {AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA, AV_HWDEVICE_TYPE_DXVA2, AV_HWDEVICE_TYPE_VDPAU}) {
        if (failed & 1u << type)
            continue;
        // Not only the usual decoder: for AV1 that is dav1d, which knows no GPU
        void *position = nullptr;
        while (const AVCodec *codec = av_codec_iterate(&position)) {
            if (codec->id != id || !av_codec_is_decoder(codec) || codec->capabilities & AV_CODEC_CAP_HARDWARE)
                continue;
            for (int i = 0; const AVCodecHWConfig *config = avcodec_get_hw_config(codec, i); ++i)
                if (config->device_type == type && config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX && deviceFor(type)) {
                    gpu = {type, config->pix_fmt, false};
                    return codec;
                }
        }
    }
    gpu = {};
    return nullptr;
}

void useGpu(AVCodecContext &decoder, GpuDecoding &gpu)
{
    decoder.hw_device_ctx = av_buffer_ref(deviceFor(gpu.type));
    decoder.opaque = &gpu;
    decoder.get_format = chooseFormat;
    decoder.thread_count = 1; // the GPU does the work, and every thread needs more of its memory
}

bool copyFromGpu(AVFrame &target, const AVFrame &source)
{
    // FFmpeg 6.1 does not tell when copying from an NVIDIA GPU fails. Then a mark in every plane is still there.
    static constexpr uint8_t mark[16] = {0x5A, 0xE1, 0x07, 0xBC, 0x93, 0x2E, 0xF8, 0x41, 0xD6, 0x1B, 0x70, 0xAF, 0x34, 0xC9, 0x62, 0x8D};
    const bool marked = source.format == AV_PIX_FMT_CUDA && source.hw_frames_ctx;
    av_frame_unref(&target);
    if (marked) {
        target.format = reinterpret_cast<const AVHWFramesContext *>(source.hw_frames_ctx->data)->sw_format;
        target.width = source.width;
        target.height = source.height;
        if (av_frame_get_buffer(&target, 0) < 0)
            return false;
        for (int i = 0; i < 4 && target.data[i]; ++i)
            std::memcpy(target.data[i], mark, sizeof mark);
    }
    if (av_hwframe_transfer_data(&target, &source, 0) < 0)
        return false;
    for (int i = 0; marked && i < 4 && target.data[i]; ++i)
        if (!std::memcmp(target.data[i], mark, sizeof mark))
            return false;
    return av_frame_copy_props(&target, &source) >= 0;
}

} // namespace msm
