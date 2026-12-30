#include "Channel.h"

#include "AudioOutput.h"
#include "Hardware.h"
#include "Log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace msm {

struct Channel::Pool {
    std::mutex mutex;
    std::vector<std::unique_ptr<Picture>> free;
};

struct Channel::VideoState {
    GpuDecoding gpu;         // before the decoder, which uses it to the end
    unsigned failedGpu = 0;  // methods that did not work with this stream
    int gpuErrors = 0;       // packets in succession
    CodecContextPtr decoder;
    std::shared_ptr<const EsInfo> es;
    std::string decoderName; // as shown
    DecodeMode mode = DecodeMode::Full;
    bool wantHardware = false;
    bool wholePictures = false; // every picture is a key picture
    bool waitForKey = true;
    Micros waitingSince = 0;
    FramePtr frame{av_frame_alloc()}, software{av_frame_alloc()}, progressive{av_frame_alloc()};
    VideoAnalyzer analyzer;
    Micros lastPts = NoTime;
    Micros duration = 40 * Milli;
    std::deque<Micros> recent; // timestamps, for the frame rate
    bool behind = false;
    Micros shownAt = 0;

    SwsPtr scaler;
    std::array<int, 7> scalerKey{};
    std::shared_ptr<Picture> prepared;

    FilterGraphPtr graph; // deinterlacer
    AVFilterContext *in = nullptr, *out = nullptr;
    std::array<int, 5> graphKey{};

    CodecContextPtr captions;
};

struct Channel::Track {
    std::shared_ptr<const EsInfo> es;
    CodecContextPtr decoder;
    SwrPtr toFloat, toOutput;
    std::array<int, 3> inputKey{};
    int outputChannels = 0, outputRate = 0;
    AudioMeter meter;
    Micros nextPts = NoTime;
    std::vector<float> samples, stereo;
};

struct Channel::AudioState {
    std::vector<std::unique_ptr<Track>> tracks;
    FramePtr frame{av_frame_alloc()};
    CodecContextPtr subtitle;
    std::shared_ptr<const EsInfo> subtitleEs;
};

void Channel::Rate::add(Micros dts, int size)
{
    if (start == NoTime || dts < start) {
        start = dts;
        bytes = 0;
    } else if (dts - start >= Second) {
        kbps = double(bytes) * 8000 / double(dts - start);
        start = dts;
        bytes = 0;
    }
    bytes += size;
}

Channel::Channel(int program, bool live, ChannelSettings settings, std::shared_ptr<AudioOutput> audio)
    : program_(program), audio_(std::move(audio)), clock_(live, Micros(settings.latencyMs) * Milli), settings_(settings),
      pool_(std::make_shared<Pool>()), v_(std::make_unique<VideoState>()), a_(std::make_unique<AudioState>())
{
    videoThread_ = std::thread([this] { videoLoop(); });
    audioThread_ = std::thread([this] { audioLoop(); });
}

Channel::~Channel()
{
    {
        std::lock_guard lock(waitMutex_);
        stopping_ = true;
    }
    waitCondition_.notify_all();
    videoQueue_.close();
    audioQueue_.close();
    videoThread_.join();
    audioThread_.join();
}

// ---- User interface ---------------------------------------------------------------------

ChannelStats Channel::stats() const
{
    std::lock_guard lock(mutex_);
    ChannelStats s = stats_;
    s.videoKbps = videoRate_.kbps;
    s.totalKbps = totalRate_.kbps;
    for (size_t i = 0; i < s.audio.size() && i < rates_.size(); ++i)
        s.audio[i].kbps = rates_[i].kbps;
    s.listenTrack = listenTrack_;
    return s;
}

ChannelSettings Channel::settings() const
{
    std::lock_guard lock(mutex_);
    return settings_;
}

void Channel::setSettings(const ChannelSettings &settings)
{
    std::lock_guard lock(mutex_);
    settings_ = settings;
}

void Channel::setView(int width, int height, bool stretch)
{
    std::lock_guard lock(mutex_);
    viewWidth_ = width;
    viewHeight_ = height;
    stretch_ = stretch;
}

std::shared_ptr<const Picture> Channel::picture() const
{
    std::lock_guard lock(pictureMutex_);
    return picture_;
}

std::shared_ptr<const Subtitle> Channel::subtitle() const
{
    const Micros now = nowUs();
    std::lock_guard lock(mutex_);
    if (!settings_.subtitles)
        return nullptr;
    // A subtitle also ends where the next one starts
    while (subtitles_.size() >= 2 && subtitles_[1]->start <= now)
        subtitles_.pop_front();
    if (!subtitles_.empty() && subtitles_.front()->end <= now)
        subtitles_.pop_front();
    return !subtitles_.empty() && subtitles_.front()->start <= now ? subtitles_.front() : nullptr;
}

void Channel::setListenTrack(int index)
{
    listenTrack_ = std::max(index, 0);
}

void Channel::resetCounters()
{
    resetRequested_ = true;
    std::lock_guard lock(mutex_);
    stats_.videoErrors = stats_.droppedPictures = stats_.latePictures = 0;
    for (AudioTrackStats &a : stats_.audio)
        a.errors = 0;
}

bool Channel::startRecording(const std::string &path, std::string &error)
{
    std::vector<std::shared_ptr<const EsInfo>> streams;
    {
        // A file needs sizes and sample rates, which a transport stream does not announce:
        // the decoders have found them out
        std::lock_guard lock(mutex_);
        for (const auto &es : streams_) {
            auto copy = std::make_shared<EsInfo>();
            copy->index = es->index;
            copy->pid = es->pid;
            copy->type = es->type;
            copy->language = es->language;
            copy->parameters.reset(avcodec_parameters_alloc());
            AVCodecParameters &p = *copy->parameters;
            avcodec_parameters_copy(&p, es->parameters.get());
            if (es->type == AVMEDIA_TYPE_VIDEO && p.width <= 0) {
                p.width = stats_.width;
                p.height = stats_.height;
            }
            for (const AudioTrackStats &a : stats_.audio) {
                if (a.pid != es->pid || es->type != AVMEDIA_TYPE_AUDIO || (p.sample_rate > 0 && p.ch_layout.nb_channels > 0))
                    continue;
                p.sample_rate = a.sampleRate;
                av_channel_layout_uninit(&p.ch_layout);
                av_channel_layout_default(&p.ch_layout, a.channels);
            }
            if (es->type == AVMEDIA_TYPE_SUBTITLE || p.width > 0 || p.sample_rate > 0)
                streams.push_back(std::move(copy));
        }
    }
    if (streams.empty()) {
        error = "no signal";
        return false;
    }
    auto recorder = Recorder::create(path, streams, error);
    std::lock_guard lock(recorderMutex_);
    recorder_ = std::move(recorder);
    return recorder_ != nullptr;
}

void Channel::stopRecording()
{
    std::lock_guard lock(recorderMutex_);
    recorder_.reset();
}

int64_t Channel::recordedBytes() const
{
    std::lock_guard lock(recorderMutex_);
    return recorder_ ? recorder_->bytes() : -1;
}

// ---- Packets from the source ------------------------------------------------------------

void Channel::setStreams(std::vector<std::shared_ptr<const EsInfo>> streams)
{
    std::lock_guard lock(mutex_);
    if (streams == streams_)
        return;
    streams_ = std::move(streams);
    stats_.hasVideo = stats_.hasAudio = false;
    stats_.subtitles.clear();
    if (!stats_.startedAt && !streams_.empty())
        stats_.startedAt = nowUs();
    std::vector<AudioTrackStats> tracks;
    for (const auto &es : streams_) {
        const char *codec = avcodec_get_name(es->parameters->codec_id);
        if (es->type == AVMEDIA_TYPE_VIDEO) {
            stats_.hasVideo = true;
            stats_.videoPid = es->pid;
            stats_.videoCodec = codec;
        } else if (es->type == AVMEDIA_TYPE_AUDIO) {
            stats_.hasAudio = true;
            AudioTrackStats track;
            // The levels of a track go on when only another stream has changed
            for (const AudioTrackStats &old : stats_.audio)
                if (old.pid == es->pid && old.codec == codec)
                    track = old;
            track.pid = es->pid;
            track.codec = codec;
            track.language = es->language;
            tracks.push_back(std::move(track));
        } else if (es->type == AVMEDIA_TYPE_SUBTITLE) {
            stats_.subtitles.push_back(es->language.empty() ? codec : std::string(codec) + " " + es->language);
        }
    }
    stats_.audio = std::move(tracks);
    rates_.resize(stats_.audio.size());
}

void Channel::deliver(const AVPacket &packet, const std::shared_ptr<const EsInfo> &es, Timeline::Stream &timing)
{
    PacketPtr copy(av_packet_clone(&packet));
    if (!copy)
        return;
    const Micros now = nowUs();
    Micros ptsIn = packet.pts, dtsIn = packet.dts != AV_NOPTS_VALUE ? packet.dts : packet.pts;
    if (dtsIn != AV_NOPTS_VALUE) {
        timing.synthetic = false;
    } else if (es->type == AVMEDIA_TYPE_VIDEO && (!timing.started || timing.synthetic)) {
        // Raw video without a container
        dtsIn = timing.started ? timing.last + (packet.duration > 0 ? packet.duration : 40 * Milli) : 0;
        timing.synthetic = true;
    }
    copy->time_base = {1, 1000000};
    if (dtsIn != AV_NOPTS_VALUE) {
        const Micros dts = es->type == AVMEDIA_TYPE_SUBTITLE ? timeline_.mapSparse(dtsIn) : timeline_.map(timing, dtsIn);
        copy->dts = dts;
        copy->pts = ptsIn == AV_NOPTS_VALUE ? AV_NOPTS_VALUE : ptsIn - dtsIn + dts;
        if (es->type != AVMEDIA_TYPE_SUBTITLE) {
            clock_.arrived(dts, now);
            lastDts_ = dts;
        }
        std::lock_guard lock(mutex_);
        totalRate_.add(dts, packet.size);
        if (es->type == AVMEDIA_TYPE_VIDEO) {
            videoRate_.add(dts, packet.size);
        } else {
            size_t track = 0;
            for (const auto &s : streams_) {
                if (s->type != AVMEDIA_TYPE_AUDIO)
                    continue;
                if (s == es && track < rates_.size())
                    rates_[track].add(dts, packet.size);
                ++track;
            }
        }
    }
    {
        std::lock_guard lock(recorderMutex_);
        if (recorder_)
            recorder_->write(*copy, *es);
    }
    PacketQueue &queue = es->type == AVMEDIA_TYPE_VIDEO ? videoQueue_ : audioQueue_;
    if (!queue.push({std::move(copy), es}))
        log(LogLevel::Warning, "decoder cannot keep up, packets dropped");
}

bool Channel::waitUntil(Micros wall)
{
    // Timestamps that are far off must not stop everything
    wall = std::min(wall, nowUs() + 3 * Second);
    std::unique_lock lock(waitMutex_);
    waitCondition_.wait_until(lock, toTimePoint(wall), [&] { return stopping_.load(); });
    return !stopping_;
}

// ---- Video ------------------------------------------------------------------------------

CodecContextPtr Channel::openDecoder(const EsInfo &es, const ChannelSettings &settings) const
{
    const AVCodec *codec = nullptr;
    if (es.type == AVMEDIA_TYPE_VIDEO) {
        v_->gpu = {};
        if (settings.hardware)
            codec = findGpuDecoder(es.parameters->codec_id, v_->failedGpu, v_->gpu);
    }
    if (!codec)
        codec = avcodec_find_decoder(es.parameters->codec_id);
    if (!codec) {
        log(LogLevel::Warning, std::string("no decoder for ") + avcodec_get_name(es.parameters->codec_id));
        return nullptr;
    }
    CodecContextPtr c(avcodec_alloc_context3(codec));
    if (!c || avcodec_parameters_to_context(c.get(), es.parameters.get()) < 0)
        return nullptr;
    c->pkt_timebase = {1, 1000000};
    if (es.type == AVMEDIA_TYPE_VIDEO) {
        // Many small decoders instead of a few with many threads. The size is not known for
        // transport streams, then the codec says how much work there may be.
        const int64_t pixels = int64_t(es.parameters->width) * es.parameters->height;
        const bool simple = c->codec_id == AV_CODEC_ID_H264 || c->codec_id == AV_CODEC_ID_MPEG2VIDEO;
        c->thread_count = pixels > 1920 * 1088 ? 6 : pixels > 0 && pixels <= 1280 * 720 ? 1 : simple ? 2 : 4;
        if (settings.mode == DecodeMode::Fast)
            c->skip_loop_filter = AVDISCARD_NONREF;
        else if (settings.mode == DecodeMode::KeyFrames)
            c->skip_frame = AVDISCARD_NONKEY;
        if (v_->gpu)
            useGpu(*c, v_->gpu);
    }
    if (const int code = avcodec_open2(c.get(), codec, nullptr); code < 0) {
        log(LogLevel::Warning, std::string(codec->name) + ": " + errorText(code));
        return nullptr;
    }
    return c;
}

void Channel::videoLoop()
{
    VideoState &v = *v_;
    while (auto item = videoQueue_.pop()) {
        const ChannelSettings settings = this->settings();
        if (item->es != v.es || settings.mode != v.mode || settings.hardware != v.wantHardware) {
            v.es = item->es;
            v.mode = settings.mode;
            v.wantHardware = settings.hardware;
            v.failedGpu = 0;
            openVideoDecoder(settings);
            const AVCodecDescriptor *kind = avcodec_descriptor_get(v.es->parameters->codec_id);
            v.wholePictures = v.es->parameters->codec_id == AV_CODEC_ID_WRAPPED_AVFRAME || (kind && kind->props & AV_CODEC_PROP_INTRA_ONLY);
            v.waitForKey = !v.wholePictures;
            v.waitingSince = nowUs();
            v.recent.clear();
        }
        if (!v.decoder)
            continue;
        if (v.waitForKey) { // some encoders never send a whole picture, only parts of it
            if (!(item->packet->flags & AV_PKT_FLAG_KEY) && nowUs() - v.waitingSince < 4 * Second)
                continue;
            v.waitForKey = false;
        }

        while (v.decoder && !decodeVideo(*item->packet, settings)) {
            // The GPU cannot go on: with another method, at last without it. A GPU that refuses a stream
            // does so with the first packet or a new format, so that nothing is lost.
            const bool here = v.gpu.refused || v.wholePictures || item->packet->flags & AV_PKT_FLAG_KEY;
            v.failedGpu |= 1u << v.gpu.type;
            openVideoDecoder(settings);
            if (!here) {
                v.waitForKey = true;
                v.waitingSince = nowUs();
                break;
            }
        }
        if (stopping_)
            return;
    }
}

void Channel::openVideoDecoder(const ChannelSettings &settings)
{
    VideoState &v = *v_;
    v.decoder.reset();
    v.gpuErrors = 0;
    while (!(v.decoder = openDecoder(*v.es, settings)) && v.gpu)
        v.failedGpu |= 1u << v.gpu.type;
    setDecoderName(false);
}

// What really decodes, which the first picture tells
void Channel::setDecoderName(bool byGpu)
{
    VideoState &v = *v_;
    std::string name = v.decoder ? v.decoder->codec->name : "";
    if (byGpu)
        name += std::string(", ") + v.gpu.name();
    if (name == v.decoderName)
        return;
    v.decoderName = name;
    std::lock_guard lock(mutex_);
    stats_.decoder = std::move(name);
}

// Returns false when the GPU does not work
bool Channel::decodeVideo(const AVPacket &packet, const ChannelSettings &settings)
{
    VideoState &v = *v_;
    const auto giveUp = [&](const char *why) {
        log(LogLevel::Info, std::string(v.gpu.name()) + ", " + avcodec_get_name(v.decoder->codec_id) + ": " + why);
        return false;
    };
    // Far behind: only what is needed for the following pictures, until it is made up
    if (v.mode != DecodeMode::KeyFrames)
        v.decoder->skip_frame = v.behind ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;
    const int sent = avcodec_send_packet(v.decoder.get(), &packet);
    if (v.gpu.refused)
        return giveUp("the GPU cannot decode this stream");
    const bool failed = sent < 0 && sent != AVERROR(EAGAIN);
    if (failed) {
        std::lock_guard lock(mutex_);
        ++stats_.videoErrors;
    }
    // A damaged stream has some errors, a GPU that is gone has nothing else
    v.gpuErrors = failed ? v.gpuErrors + 1 : 0;
    if (v.gpu && v.gpuErrors >= 10)
        return giveUp("the GPU does not decode any more");
    while (!stopping_ && avcodec_receive_frame(v.decoder.get(), v.frame.get()) >= 0) {
        AVFrame *frame = v.frame.get();
        const auto *format = av_pix_fmt_desc_get(AVPixelFormat(frame->format));
        const bool byGpu = format && format->flags & AV_PIX_FMT_FLAG_HWACCEL;
        if (byGpu) {
            if (!copyFromGpu(*v.software, *frame))
                return giveUp("the pictures cannot be copied from the GPU");
            frame = v.software.get();
        }
        setDecoderName(byGpu);
        showFrame(*frame, settings);
        av_frame_unref(v.frame.get());
    }
    return true;
}

void Channel::showFrame(AVFrame &frame, const ChannelSettings &settings)
{
    VideoState &v = *v_;
    Micros pts = frame.best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE)
        pts = v.lastPts == NoTime ? 0 : v.lastPts + v.duration;
    if (v.lastPts != NoTime && pts > v.lastPts && pts - v.lastPts < Second)
        v.duration = pts - v.lastPts;
    if (v.lastPts != NoTime && pts < v.lastPts)
        v.recent.clear();
    v.lastPts = pts;
    v.recent.push_back(pts);
    if (v.recent.size() > 50)
        v.recent.pop_front();

    v.analyzer.setThresholds(settings.blackPercent, settings.freezePercent);
    v.analyzer.process(frame, pts);
    const bool interlaced = frame.flags & AV_FRAME_FLAG_INTERLACED;
    const AVRational sar = frame.sample_aspect_ratio.num > 0 && frame.sample_aspect_ratio.den > 0
                               ? frame.sample_aspect_ratio : AVRational{1, 1};
    const Micros due = clock_.due(pts);
    const Micros now = nowUs();
    const Micros late = now - due;
    // When the computer is too slow, a few late pictures are better than a tile that stands still
    const bool drop = late > 100 * Milli && now - v.shownAt < 300 * Milli;
    v.behind = late > (v.behind ? 0 : 400 * Milli);
    if (late > 3 * Second) { // go on with what arrives now
        videoQueue_.clear();
        v.waitForKey = true;
        v.waitingSince = now;
    }
    {
        std::lock_guard lock(mutex_);
        stats_.width = frame.width;
        stats_.height = frame.height;
        av_reduce(&stats_.aspectWidth, &stats_.aspectHeight, int64_t(frame.width) * sar.num, int64_t(frame.height) * sar.den, 1 << 20);
        stats_.interlaced = interlaced;
        const char *profile = avcodec_profile_name(v.decoder->codec_id, v.decoder->profile);
        stats_.videoProfile = profile ? profile : "";
        const char *format = av_get_pix_fmt_name(AVPixelFormat(frame.format));
        stats_.pixelFormat = format ? format : "";
        stats_.transfer = frame.color_trc == AVCOL_TRC_SMPTE2084 ? "PQ" : frame.color_trc == AVCOL_TRC_ARIB_STD_B67 ? "HLG" : "";
        if (v.recent.size() >= 5)
            stats_.fps = double(v.recent.size() - 1) * Second / double(std::max<Micros>(1, v.recent.back() - v.recent.front()));
        stats_.lastPicture = now;
        stats_.video = v.analyzer.levels();
        ++stats_.pictures;
        stats_.droppedPictures += drop;
        stats_.latePictures += late > 100 * Milli;
        if (frame.decode_error_flags || frame.flags & AV_FRAME_FLAG_CORRUPT)
            ++stats_.videoErrors;
    }
    if (settings.subtitles)
        decodeCaptions(frame, due);
    if (drop)
        return;
    v.shownAt = now;
    const bool prepared = convert(frame, settings);
    if (waitUntil(due) && prepared)
        publish();
}

std::shared_ptr<Picture> Channel::newPicture(int width, int height)
{
    std::unique_ptr<Picture> p;
    {
        std::lock_guard lock(pool_->mutex);
        if (!pool_->free.empty()) {
            p = std::move(pool_->free.back());
            pool_->free.pop_back();
        }
    }
    if (!p)
        p = std::make_unique<Picture>();
    p->width = width;
    p->height = height;
    p->stride = ((width + 15) & ~15) * 4 + 64; // the scaler may write a little more than a row
    p->pixels.resize(size_t(p->stride) * size_t(height) + 64);
    return {p.release(), [pool = std::weak_ptr<Pool>(pool_)](Picture *old) {
                std::unique_ptr<Picture> owned(old);
                if (const auto shared = pool.lock()) {
                    std::lock_guard lock(shared->mutex);
                    if (shared->free.size() < 3)
                        shared->free.push_back(std::move(owned));
                }
            }};
}

bool Channel::convert(const AVFrame &input, const ChannelSettings &settings)
{
    VideoState &v = *v_;
    v.prepared.reset();
    int width, height;
    {
        std::lock_guard lock(mutex_);
        width = viewWidth_;
        height = viewHeight_;
        if (width < 2 || height < 2)
            return false;
        if (!stretch_ && stats_.aspectWidth > 0 && stats_.aspectHeight > 0) {
            const int fitted = int(int64_t(width) * stats_.aspectHeight / stats_.aspectWidth);
            if (fitted <= height)
                height = std::max(2, fitted);
            else
                width = std::max(2, int(int64_t(height) * stats_.aspectWidth / stats_.aspectHeight));
        }
    }

    const AVFrame *frame = &input;
    std::array<const uint8_t *, 4> data{input.data[0], input.data[1], input.data[2], input.data[3]};
    std::array<int, 4> stride{input.linesize[0], input.linesize[1], input.linesize[2], input.linesize[3]};
    int rows = input.height;
    if (settings.deinterlace && input.flags & AV_FRAME_FLAG_INTERLACED && input.height > 32) {
        if (height <= input.height / 2 + input.height / 8) {
            // For a small tile the first field has all the rows that are needed
            for (size_t i = 0; i < 4; ++i)
                stride[i] *= 2;
            rows /= 2;
        } else {
            const std::array<int, 5> key{input.width, input.height, input.format, input.sample_aspect_ratio.num, input.sample_aspect_ratio.den};
            if (!v.graph || key != v.graphKey) {
                v.graph.reset(avfilter_graph_alloc());
                v.graphKey = key;
                v.graph->nb_threads = 2;
                char source[200];
                std::snprintf(source, sizeof source, "video_size=%dx%d:pix_fmt=%d:time_base=1/1000000", input.width, input.height, input.format);
                AVFilterContext *filter = nullptr;
                if (avfilter_graph_create_filter(&v.in, avfilter_get_by_name("buffer"), "in", source, nullptr, v.graph.get()) < 0 ||
                    avfilter_graph_create_filter(&filter, avfilter_get_by_name("bwdif"), "bwdif", "mode=send_frame:deint=all", nullptr, v.graph.get()) < 0 ||
                    avfilter_graph_create_filter(&v.out, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, v.graph.get()) < 0 ||
                    avfilter_link(v.in, 0, filter, 0) < 0 || avfilter_link(filter, 0, v.out, 0) < 0 ||
                    avfilter_graph_config(v.graph.get(), nullptr) < 0)
                    v.in = v.out = nullptr; // shown interlaced
            }
            av_frame_unref(v.progressive.get());
            if (v.in) {
                FramePtr reference(av_frame_clone(&input));
                // The filter needs the next picture, so that the result is one picture late
                if (reference && av_buffersrc_add_frame(v.in, reference.get()) >= 0 &&
                    av_buffersink_get_frame(v.out, v.progressive.get()) >= 0) {
                    frame = v.progressive.get();
                    for (size_t i = 0; i < 4; ++i) {
                        data[i] = frame->data[i];
                        stride[i] = frame->linesize[i];
                    }
                }
            }
        }
    }

    const int range = frame->color_range == AVCOL_RANGE_JPEG;
    int space = frame->colorspace;
    if (space == AVCOL_SPC_UNSPECIFIED || space == AVCOL_SPC_RESERVED)
        space = input.height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    const std::array<int, 7> key{frame->width, rows, frame->format, width, height, space, range};
    if (!v.scaler || key != v.scalerKey) {
        v.scaler.reset(sws_getContext(frame->width, rows, AVPixelFormat(frame->format), width, height, AV_PIX_FMT_BGR0,
                                      SWS_BILINEAR, nullptr, nullptr, nullptr));
        v.scalerKey = key;
        if (!v.scaler)
            return false;
        const int table = space == AVCOL_SPC_BT2020_NCL || space == AVCOL_SPC_BT2020_CL ? SWS_CS_BT2020
                          : space == AVCOL_SPC_BT709 ? SWS_CS_ITU709 : SWS_CS_ITU601;
        sws_setColorspaceDetails(v.scaler.get(), sws_getCoefficients(table), range, sws_getCoefficients(SWS_CS_ITU709), 1,
                                 0, 1 << 16, 1 << 16);
    }
    v.prepared = newPicture(width, height);
    uint8_t *target[4] = {v.prepared->pixels.data()};
    const int targetStride[4] = {v.prepared->stride};
    return sws_scale(v.scaler.get(), data.data(), stride.data(), 0, rows, target, targetStride) > 0;
}

void Channel::publish()
{
    v_->prepared->serial = serial_ + 1;
    {
        std::lock_guard lock(pictureMutex_);
        picture_ = std::move(v_->prepared);
    }
    ++serial_;
}

// ---- Audio and subtitles ----------------------------------------------------------------

void Channel::audioLoop()
{
    AudioState &a = *a_;
    while (auto item = audioQueue_.pop()) {
        if (item->es->type == AVMEDIA_TYPE_SUBTITLE) {
            decodeSubtitle(*item);
            continue;
        }
        const ChannelSettings settings = this->settings();
        auto it = std::find_if(a.tracks.begin(), a.tracks.end(), [&](const auto &t) { return t->es == item->es; });
        if (it == a.tracks.end()) {
            // A new object for a known stream: the source was opened again
            it = std::find_if(a.tracks.begin(), a.tracks.end(), [&](const auto &t) { return t->es->pid == item->es->pid; });
            if (it == a.tracks.end())
                it = a.tracks.insert(a.tracks.end(), std::make_unique<Track>());
            (*it)->es = item->es;
            (*it)->nextPts = NoTime;
            (*it)->decoder = openDecoder(*item->es, settings);
            {
                std::lock_guard lock(mutex_); // forget the streams that are gone
                std::erase_if(a.tracks, [&](const auto &t) {
                    return t->es != item->es && std::find(streams_.begin(), streams_.end(), t->es) == streams_.end();
                });
            }
            it = std::find_if(a.tracks.begin(), a.tracks.end(), [&](const auto &t) { return t->es == item->es; });
        }
        Track &track = **it;
        if (!track.decoder)
            continue;
        if (resetRequested_.exchange(false))
            for (const auto &t : a.tracks)
                t->meter.resetIntegrated();
        if (const int sent = avcodec_send_packet(track.decoder.get(), item->packet.get()); sent < 0 && sent != AVERROR(EAGAIN)) {
            std::lock_guard lock(mutex_);
            for (AudioTrackStats &s : stats_.audio)
                s.errors += s.pid == track.es->pid;
        }
        while (avcodec_receive_frame(track.decoder.get(), a.frame.get()) >= 0) {
            hearFrame(track, *a.frame, settings);
            av_frame_unref(a.frame.get());
            if (stopping_)
                return;
        }
    }
}

void Channel::hearFrame(Track &track, AVFrame &frame, const ChannelSettings &settings)
{
    const int channels = frame.ch_layout.nb_channels, rate = frame.sample_rate;
    if (channels <= 0 || rate <= 0 || frame.nb_samples <= 0)
        return;
    if (frame.ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&frame.ch_layout, channels);
    const std::array<int, 3> key{channels, rate, frame.format};
    if (!track.toFloat || key != track.inputKey) {
        track.inputKey = key;
        SwrContext *raw = nullptr;
        swr_alloc_set_opts2(&raw, &frame.ch_layout, AV_SAMPLE_FMT_FLT, rate, &frame.ch_layout, AVSampleFormat(frame.format), rate, 0, nullptr);
        track.toFloat.reset(raw);
        if (!raw || swr_init(raw) < 0) {
            track.toFloat.reset();
            return;
        }
        AVChannelLayout stereo;
        av_channel_layout_default(&stereo, 2);
        raw = nullptr;
        swr_alloc_set_opts2(&raw, &stereo, AV_SAMPLE_FMT_FLT, AudioOutput::kRate, &frame.ch_layout, AV_SAMPLE_FMT_FLT, rate, 0, nullptr);
        track.toOutput.reset(raw);
        if (raw && swr_init(raw) < 0)
            track.toOutput.reset();
    }
    track.samples.resize(size_t(frame.nb_samples) * size_t(channels));
    uint8_t *out = reinterpret_cast<uint8_t *>(track.samples.data());
    const int frames = swr_convert(track.toFloat.get(), &out, frame.nb_samples, const_cast<const uint8_t **>(frame.extended_data), frame.nb_samples);
    if (frames <= 0)
        return;

    Micros pts = frame.best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE)
        pts = track.nextPts == NoTime ? 0 : track.nextPts;
    track.nextPts = pts + Micros(frames) * Second / rate;
    const Micros due = clock_.due(pts);
    if (due != NoTime && !waitUntil(due - 100 * Milli)) // ahead of time for the audio device
        return;

    track.meter.setThresholds(settings.silenceDb, settings.overloadDb);
    track.meter.process(track.samples.data(), frames, channels, rate);
    int index = 0;
    {
        std::lock_guard lock(mutex_);
        const auto s = std::find_if(stats_.audio.begin(), stats_.audio.end(), [&](const AudioTrackStats &x) { return x.pid == track.es->pid; });
        if (s == stats_.audio.end())
            return;
        index = int(s - stats_.audio.begin());
        s->sampleRate = rate;
        s->channels = channels;
        s->lastSound = nowUs();
        s->levels = track.meter.levels();
        char layout[64] = "";
        av_channel_layout_describe(&frame.ch_layout, layout, sizeof layout);
        s->layout = layout;
    }
    if (!audio_ || !audio_->isSelected(this) || index != listenTrack_ || !track.toOutput)
        return;
    const int space = swr_get_out_samples(track.toOutput.get(), frames);
    if (space <= 0)
        return;
    track.stereo.resize(size_t(space) * 2);
    out = reinterpret_cast<uint8_t *>(track.stereo.data());
    const uint8_t *in = reinterpret_cast<const uint8_t *>(track.samples.data());
    const int made = swr_convert(track.toOutput.get(), &out, space, &in, frames);
    const Micros late = audio_->push(this, track.stereo.data(), made, due);
    // The sound card's clock is never exactly the one of the source: up to 0.5 % faster or slower
    if (std::abs(late) > 5 * Milli) {
        const int samples = int(std::clamp<Micros>(late * AudioOutput::kRate / Second, -240, 240));
        swr_set_compensation(track.toOutput.get(), -samples, AudioOutput::kRate);
    }
}

void Channel::addSubtitle(std::shared_ptr<Subtitle> subtitle)
{
    std::lock_guard lock(mutex_);
    subtitles_.push_back(std::move(subtitle));
    if (subtitles_.size() > 50)
        subtitles_.pop_front();
}

void Channel::decodeSubtitle(const QueuedPacket &item)
{
    AudioState &a = *a_;
    if (!settings().subtitles)
        return;
    if (item.es != a.subtitleEs) {
        { // only the first track
            std::lock_guard lock(mutex_);
            const auto first = std::find_if(streams_.begin(), streams_.end(), [](const auto &s) { return s->type == AVMEDIA_TYPE_SUBTITLE; });
            if (first == streams_.end() || *first != item.es)
                return;
        }
        a.subtitleEs = item.es;
        a.subtitle = openDecoder(*item.es, {});
    }
    if (!a.subtitle || item.packet->pts == AV_NOPTS_VALUE)
        return;
    AVSubtitle decoded{};
    int got = 0;
    if (avcodec_decode_subtitle2(a.subtitle.get(), &decoded, &got, item.packet.get()) < 0 || !got)
        return;
    const Micros due = clock_.due(item.packet->pts);
    auto subtitle = std::make_shared<Subtitle>();
    subtitle->start = due + Micros(decoded.start_display_time) * Milli;
    const bool open = decoded.end_display_time == UINT32_MAX || !decoded.end_display_time;
    subtitle->end = open ? subtitle->start + 30 * Second : due + Micros(decoded.end_display_time) * Milli;
    const float width = float(a.subtitle->width > 0 ? a.subtitle->width : 720);
    const float height = float(a.subtitle->height > 0 ? a.subtitle->height : 576);
    for (unsigned i = 0; i < decoded.num_rects; ++i) {
        const AVSubtitleRect &r = *decoded.rects[i];
        if (r.type != SUBTITLE_BITMAP || r.w <= 0 || r.h <= 0)
            continue;
        Subtitle::Image image;
        image.x = float(r.x) / width;
        image.y = float(r.y) / height;
        image.width = float(r.w) / width;
        image.height = float(r.h) / height;
        image.columns = r.w;
        image.rows = r.h;
        image.argb.resize(size_t(r.w) * size_t(r.h));
        uint32_t palette[256] = {};
        for (int c = 0; c < std::min(r.nb_colors, 256); ++c) {
            uint32_t color;
            std::memcpy(&color, r.data[1] + c * 4, 4);
            const uint32_t alpha = color >> 24;
            const auto scaled = [&](int shift) { return ((color >> shift & 255) * alpha / 255) << shift; };
            palette[c] = alpha << 24 | scaled(16) | scaled(8) | scaled(0);
        }
        for (int y = 0; y < r.h; ++y)
            for (int x = 0; x < r.w; ++x)
                image.argb[size_t(y) * size_t(r.w) + size_t(x)] = palette[r.data[0][y * r.linesize[0] + x]];
        subtitle->images.push_back(std::move(image));
    }
    avsubtitle_free(&decoded);
    addSubtitle(std::move(subtitle)); // without images it ends the previous one
}

void Channel::decodeCaptions(const AVFrame &frame, Micros due)
{
    VideoState &v = *v_;
    const AVFrameSideData *side = av_frame_get_side_data(&frame, AV_FRAME_DATA_A53_CC);
    if (!side || due == NoTime)
        return;
    if (!v.captions) {
        const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_EIA_608);
        if (!codec)
            return;
        v.captions.reset(avcodec_alloc_context3(codec));
        v.captions->pkt_timebase = {1, 1000000};
        AVDictionary *options = nullptr;
        av_dict_set(&options, "real_time", "1", 0);
        const int code = avcodec_open2(v.captions.get(), codec, &options);
        av_dict_free(&options);
        if (code < 0) {
            v.captions.reset();
            return;
        }
    }
    PacketPtr packet(av_packet_alloc());
    if (av_new_packet(packet.get(), int(side->size)) < 0)
        return;
    std::memcpy(packet->data, side->data, side->size);
    packet->pts = packet->dts = v.lastPts;
    AVSubtitle decoded{};
    int got = 0;
    if (avcodec_decode_subtitle2(v.captions.get(), &decoded, &got, packet.get()) < 0 || !got)
        return;
    auto subtitle = std::make_shared<Subtitle>();
    subtitle->start = due;
    subtitle->end = due + 8 * Second;
    for (unsigned i = 0; i < decoded.num_rects; ++i) {
        if (!decoded.rects[i]->ass)
            continue;
        // "0,0,Default,,0,0,0,,text" with {\...} for the style and \N for a new row
        const char *text = decoded.rects[i]->ass;
        for (int commas = 0; *text && commas < 8; ++text)
            commas += *text == ',';
        if (!subtitle->text.empty())
            subtitle->text += '\n';
        for (; *text; ++text) {
            if (*text == '{') {
                while (text[1] && *text != '}')
                    ++text;
            } else if (*text == '\\' && (text[1] == 'N' || text[1] == 'n')) {
                subtitle->text += '\n';
                ++text;
            } else if (*text == '\\' && text[1] == 'h') {
                subtitle->text += ' ';
                ++text;
            } else {
                subtitle->text += *text;
            }
        }
    }
    avsubtitle_free(&decoded);
    {
        std::lock_guard lock(mutex_);
        stats_.captions = true;
    }
    addSubtitle(std::move(subtitle));
}

} // namespace msm
