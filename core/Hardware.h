#pragma once

#include "FFmpeg.h"

namespace msm {

// Decoding with the GPU. Belongs to one decoder, which keeps a pointer to it.
struct GpuDecoding {
    AVHWDeviceType type = AV_HWDEVICE_TYPE_NONE;
    AVPixelFormat format = AV_PIX_FMT_NONE;
    bool refused = false; // the GPU cannot decode this stream: its profile or size, or there are too many decoders

    explicit operator bool() const { return type != AV_HWDEVICE_TYPE_NONE; }
    const char *name() const { return av_hwdevice_get_type_name(type); }
};

// Finds a decoder that uses a GPU of this computer. It has no way back to software: when the GPU refuses a stream,
// decoding fails and "refused" is set. failed: methods that are not wanted, as bits of AVHWDeviceType.
// Returns nullptr if there is none.
const AVCodec *findGpuDecoder(AVCodecID id, unsigned failed, GpuDecoding &gpu);

// Prepares a decoder that is not open yet
void useGpu(AVCodecContext &decoder, GpuDecoding &gpu);

// Copies a picture and its properties to normal memory. Returns false if that did not work.
bool copyFromGpu(AVFrame &target, const AVFrame &source);

} // namespace msm
