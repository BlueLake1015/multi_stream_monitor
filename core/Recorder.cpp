#include "Recorder.h"

#include "Log.h"

namespace msm {

std::unique_ptr<Recorder> Recorder::create(const std::string &path, const std::vector<std::shared_ptr<const EsInfo>> &streams,
                                           std::string &error)
{
    std::unique_ptr<Recorder> r(new Recorder);
    r->path_ = path;
    int code = avformat_alloc_output_context2(&r->context_, nullptr, nullptr, path.c_str());
    if (code < 0) {
        error = errorText(code);
        return nullptr;
    }
    for (const auto &es : streams) {
        if (es->type != AVMEDIA_TYPE_VIDEO && es->type != AVMEDIA_TYPE_AUDIO && es->type != AVMEDIA_TYPE_SUBTITLE)
            continue;
        if (avformat_query_codec(r->context_->oformat, es->parameters->codec_id, FF_COMPLIANCE_UNOFFICIAL) == 0)
            continue;
        AVStream *stream = avformat_new_stream(r->context_, nullptr);
        if (!stream || avcodec_parameters_copy(stream->codecpar, es->parameters.get()) < 0)
            continue;
        stream->codecpar->codec_tag = 0;
        stream->time_base = {1, 90000};
        if (!es->language.empty())
            av_dict_set(&stream->metadata, "language", es->language.c_str(), 0);
        r->streams_[es->index] = stream->index;
        r->waitForKey_ |= es->type == AVMEDIA_TYPE_VIDEO;
    }
    if (r->streams_.empty()) {
        error = "nothing in this stream can be recorded";
        return nullptr;
    }
    code = avio_open(&r->context_->pb, path.c_str(), AVIO_FLAG_WRITE);
    if (code >= 0)
        code = avformat_write_header(r->context_, nullptr);
    if (code < 0) {
        error = errorText(code);
        return nullptr;
    }
    r->headerWritten_ = true;
    return r;
}

Recorder::~Recorder()
{
    if (!context_)
        return;
    if (headerWritten_)
        av_write_trailer(context_);
    if (context_->pb)
        avio_closep(&context_->pb);
    avformat_free_context(context_);
}

void Recorder::write(const AVPacket &packet, const EsInfo &es)
{
    const auto it = streams_.find(es.index);
    if (it == streams_.end())
        return;
    if (waitForKey_) {
        if (es.type != AVMEDIA_TYPE_VIDEO || !(packet.flags & AV_PKT_FLAG_KEY))
            return;
        waitForKey_ = false;
    }
    if (packet.dts == AV_NOPTS_VALUE)
        return;
    if (start_ == NoTime)
        start_ = packet.dts - Second;
    PacketPtr copy(av_packet_clone(&packet));
    if (!copy)
        return;
    AVStream *stream = context_->streams[it->second];
    copy->stream_index = it->second;
    copy->pos = -1;
    copy->pts = copy->pts == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : copy->pts - start_;
    copy->dts -= start_;
    av_packet_rescale_ts(copy.get(), {1, 1000000}, stream->time_base);
    // Muxers refuse a file when timestamps do not increase
    if (const auto last = lastDts_.find(copy->stream_index); last != lastDts_.end() && copy->dts <= last->second)
        copy->dts = last->second + 1;
    lastDts_[copy->stream_index] = copy->dts;
    if (copy->pts != AV_NOPTS_VALUE && copy->pts < copy->dts)
        copy->pts = copy->dts;
    bytes_ += copy->size;
    if (const int code = av_interleaved_write_frame(context_, copy.get()); code < 0)
        log(LogLevel::Warning, "recording " + path_ + ": " + errorText(code));
}

} // namespace msm
