#include "Hardware.h"

#include "Log.h"

#include <map>
#include <mutex>

namespace msm {

// One device per method for the whole program, created when it is first needed
static AVBufferRef *deviceFor(AVHWDeviceType type)
{
    static std::mutex mutex;
    static std::map<AVHWDeviceType, AVBufferRef *> devices;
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
    const auto wanted = AVPixelFormat(intptr_t(context->opaque));
    for (const AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (*f == wanted)
            return *f;
    // The device cannot decode this stream (profile, size): the first software format
    for (const AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; ++f)
        if (const auto *d = av_pix_fmt_desc_get(*f); d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL))
            return *f;
    return AV_PIX_FMT_NONE;
}

std::string useHardware(AVCodecContext &decoder, const AVCodec &codec)
{
    for (const AVHWDeviceType type : {AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA,
                                      AV_HWDEVICE_TYPE_QSV, AV_HWDEVICE_TYPE_DXVA2, AV_HWDEVICE_TYPE_VDPAU}) {
        for (int i = 0; const AVCodecHWConfig *config = avcodec_get_hw_config(&codec, i); ++i) {
            if (config->device_type != type || !(config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
                continue;
            AVBufferRef *device = deviceFor(type);
            if (!device)
                break;
            decoder.hw_device_ctx = av_buffer_ref(device);
            decoder.opaque = reinterpret_cast<void *>(intptr_t(config->pix_fmt));
            decoder.get_format = chooseFormat;
            return av_hwdevice_get_type_name(type);
        }
    }
    return {};
}

} // namespace msm
