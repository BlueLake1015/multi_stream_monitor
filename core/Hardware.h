#pragma once

#include "FFmpeg.h"

namespace msm {

// Prepares a decoder that is not open yet for decoding with the GPU. Without a suitable
// device it stays a software decoder. Returns the name of the method or an empty string.
std::string useHardware(AVCodecContext &decoder, const AVCodec &codec);

} // namespace msm
