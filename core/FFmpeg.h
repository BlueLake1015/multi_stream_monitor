#pragma once

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavdevice/avdevice.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <memory>
#include <string>

namespace msm {

struct FFmpegDeleter {
    void operator()(AVPacket *p) const { av_packet_free(&p); }
    void operator()(AVFrame *p) const { av_frame_free(&p); }
    void operator()(AVCodecContext *p) const { avcodec_free_context(&p); }
    void operator()(AVCodecParameters *p) const { avcodec_parameters_free(&p); }
    void operator()(AVFormatContext *p) const { avformat_close_input(&p); }
    void operator()(AVFilterGraph *p) const { avfilter_graph_free(&p); }
    void operator()(SwrContext *p) const { swr_free(&p); }
    void operator()(SwsContext *p) const { sws_freeContext(p); }
};

using PacketPtr = std::unique_ptr<AVPacket, FFmpegDeleter>;
using FramePtr = std::unique_ptr<AVFrame, FFmpegDeleter>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, FFmpegDeleter>;
using CodecParametersPtr = std::unique_ptr<AVCodecParameters, FFmpegDeleter>;
using FormatContextPtr = std::unique_ptr<AVFormatContext, FFmpegDeleter>;
using FilterGraphPtr = std::unique_ptr<AVFilterGraph, FFmpegDeleter>;
using SwrPtr = std::unique_ptr<SwrContext, FFmpegDeleter>;
using SwsPtr = std::unique_ptr<SwsContext, FFmpegDeleter>;

inline std::string errorText(int code)
{
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    return text;
}

} // namespace msm
