#include "Source.h"

#include "Log.h"

#include <algorithm>
#include <cstring>

namespace msm {

struct Source::Location {
    std::string url;
    std::string format;      // input device
    std::string description; // for people
    bool raw = false;        // certainly a transport stream
    bool probe = false;      // may be one
    bool live = false;
    bool file = false;
    bool udp = false;
};

struct Source::Route {
    std::shared_ptr<Channel> channel;
    std::shared_ptr<const EsInfo> es;
    Timeline::Stream timing;
};

// Between the receiver and the demultiplexer, so that slow decoding or a slow disk never
// makes the receiver lose packets
class Source::Fifo {
public:
    Fifo(size_t capacity, bool blocking) : capacity_(capacity), blocking_(blocking) {}

    void write(const uint8_t *data, size_t size)
    {
        std::unique_lock lock(mutex_);
        if (blocking_)
            writable_.wait(lock, [&] { return closed_ || size_ + size <= capacity_ || !size_; });
        if (closed_)
            return;
        if (size_ + size > capacity_) { // only when nobody reads any more
            chunks_.clear();
            size_ = offset_ = 0;
        }
        if (chunks_.empty() || chunks_.back().size() + size > kChunk) {
            chunks_.emplace_back();
            chunks_.back().reserve(std::max(kChunk, size));
        }
        chunks_.back().insert(chunks_.back().end(), data, data + size);
        size_ += size;
        readable_.notify_one();
    }

    // 0 at the end
    int read(uint8_t *data, int size)
    {
        std::unique_lock lock(mutex_);
        readable_.wait(lock, [&] { return closed_ || ended_ || size_; });
        if (closed_ || !size_)
            return 0;
        const std::vector<uint8_t> &front = chunks_.front();
        const size_t n = std::min(size_t(size), front.size() - offset_);
        std::memcpy(data, front.data() + offset_, n);
        offset_ += n;
        size_ -= n;
        if (offset_ == front.size()) {
            chunks_.pop_front();
            offset_ = 0;
        }
        writable_.notify_one();
        return int(n);
    }

    void end() // what is there can still be read
    {
        std::lock_guard lock(mutex_);
        ended_ = true;
        readable_.notify_all();
    }

    void close()
    {
        std::lock_guard lock(mutex_);
        closed_ = true;
        readable_.notify_all();
        writable_.notify_all();
    }

private:
    static constexpr size_t kChunk = 65536;
    std::mutex mutex_;
    std::condition_variable readable_, writable_;
    std::deque<std::vector<uint8_t>> chunks_;
    size_t size_ = 0, offset_ = 0;
    const size_t capacity_;
    const bool blocking_;
    bool ended_ = false, closed_ = false;
};

static bool startsWith(const std::string &text, const char *prefix)
{
    return !text.compare(0, std::strlen(prefix), prefix);
}

Source::Location Source::locate(const std::string &url)
{
    Location l;
    l.url = url;
    const size_t scheme = url.find("://");
    const std::string name = scheme == std::string::npos ? "" : url.substr(0, scheme);
    if (name == "udp" || name == "rtp") {
        // Our receiver removes the RTP headers itself and counts the losses
        std::string rest = url.substr(scheme + 3);
        std::string interfaceAddress;
        if (const size_t at = rest.find('@'); at != std::string::npos) { // interface@group:port
            interfaceAddress = rest.substr(0, at);
            rest = rest.substr(at + 1);
        }
        l.url = "udp://" + rest;
        const auto add = [&](const std::string &key, const std::string &value) {
            if (l.url.find(key + "=") == std::string::npos)
                l.url += (l.url.find('?') == std::string::npos ? "?" : "&") + key + "=" + value;
        };
        if (!interfaceAddress.empty())
            add("localaddr", interfaceAddress);
        add("buffer_size", "8388608");
        add("overrun_nonfatal", "1");
        add("reuse", "1");
        add("pkt_size", "65507"); // whole datagrams, whatever their size
        l.description = name == "rtp" ? "MPEG-TS over RTP" : "MPEG-TS over UDP";
        l.raw = l.live = l.udp = true;
    } else if (name == "srt" || name == "tcp" || name == "rist") {
        l.raw = l.live = true;
        l.description = name == "srt" ? "MPEG-TS over SRT" : name == "rist" ? "MPEG-TS over RIST" : "MPEG-TS over TCP";
    } else if (startsWith(name, "rtsp") || startsWith(name, "rtmp") || name == "mms" || name == "sdp") {
        l.live = true;
        l.description = startsWith(name, "rtsp") ? "RTSP" : startsWith(name, "rtmp") ? "RTMP" : "MMS";
    } else if (name == "http" || name == "https") {
        const std::string path = url.substr(0, url.find('?'));
        const bool hls = path.find(".m3u8") != std::string::npos, dash = path.find(".mpd") != std::string::npos;
        l.description = hls ? "HLS" : dash ? "MPEG-DASH" : "HTTP";
        l.probe = !hls && !dash;
    } else if (name.empty()) {
        // "format:name" of an input device; "C:\..." is a file
        const size_t colon = url.find(':');
        if (colon != std::string::npos && colon >= 3) {
            const std::string format = url.substr(0, colon);
            const AVInputFormat *input = av_find_input_format(format.c_str());
            if (input && input->flags & AVFMT_NOFILE) {
                l.format = format;
                l.url = url.substr(colon + 1);
                l.live = format != "lavfi";
                l.description = format == "lavfi" ? "Test signal" : "Capture device";
                return l;
            }
        }
        l.file = l.probe = true;
        l.description = "File";
    } else {
        l.file = name == "file";
        l.probe = l.file;
        l.description = name;
    }
    return l;
}

bool Source::isLive(const std::string &url)
{
    return locate(url).live;
}

Source::Source(SourceOptions options, std::shared_ptr<AudioOutput> audio)
    : options_(std::move(options)), audio_(std::move(audio))
{
    installFFmpegLog();
    const Location l = locate(options_.url);
    live_ = l.live;
    analyzer_ = std::make_unique<TsAnalyzer>(live_ ? TsAnalyzer::Clock::Arrival : TsAnalyzer::Clock::Pcr);
    status_.live = live_;
    status_.format = l.description;
    thread_ = Worker([this] { run(); });
}

Source::~Source()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        if (fifo_)
            fifo_->close();
    }
    condition_.notify_all();
    thread_.join();
}

std::shared_ptr<Channel> Source::addChannel(int program, const ChannelSettings &settings)
{
    auto channel = std::make_shared<Channel>(program, live_, settings, audio_);
    std::lock_guard lock(mutex_);
    channels_.push_back(channel);
    ++channelsVersion_;
    condition_.notify_all();
    return channel;
}

void Source::removeChannel(const std::shared_ptr<Channel> &channel)
{
    std::lock_guard lock(mutex_);
    std::erase(channels_, channel);
    ++channelsVersion_;
}

SourceStatus Source::status() const
{
    SourceStatus s;
    {
        std::lock_guard lock(mutex_);
        s = status_;
    }
    s.lastData = lastData_;
    s.bytes = bytes_;
    s.transportStream = raw_;
    if (raw_ && !s.live)
        s.kbps = analyzer_->kbps();
    return s;
}

std::vector<ProgramInfo> Source::programs() const
{
    if (!raw_) {
        std::lock_guard lock(mutex_);
        return programs_;
    }
    std::vector<ProgramInfo> programs;
    const TsReport report = analyzer_->report();
    for (const TsService &service : report.services) {
        ProgramInfo p{service.id, service.name, {}};
        for (const uint16_t pid : service.pids)
            if (const TsPid *info = report.pid(pid); info && (info->kind.ends_with(" video") || info->kind.ends_with(" audio")))
                p.description += (p.description.empty() ? "" : ", ") + info->kind;
        programs.push_back(std::move(p));
    }
    return programs;
}

void Source::resetCounters()
{
    analyzer_->resetCounters();
    std::lock_guard lock(mutex_);
    status_.rtpLost = status_.rtpPackets = 0;
    status_.reconnects = 0;
}

void Source::setState(SourceStatus::State state, const std::string &error)
{
    std::lock_guard lock(mutex_);
    status_.state = state;
    if (!error.empty() || state == SourceStatus::State::Running)
        status_.error = error;
}

bool Source::pause(Micros duration)
{
    std::unique_lock lock(mutex_);
    condition_.wait_until(lock, toTimePoint(nowUs() + duration), [&] { return stopping_.load(); });
    return !stopping_;
}

int Source::interrupted(void *self)
{
    const auto *s = static_cast<const Source *>(self);
    return s->stopping_ || s->sessionOver_ || nowUs() > s->deadline_;
}

void Source::addOptions(AVDictionary **dictionary) const
{
    av_dict_parse_string(dictionary, options_.options.c_str(), "=", " ", 0);
}

void Source::run()
{
    if (options_.waitForChannel) {
        std::unique_lock lock(mutex_);
        condition_.wait(lock, [&] { return stopping_ || !channels_.empty(); });
    }
    int failures = 0;
    while (!stopping_) {
        if (!status().bytes)
            setState(SourceStatus::State::Connecting);
        const uint64_t before = bytes_;
        const Micros began = nowUs();
        const Outcome outcome = session();
        routes_.clear();
        routesKey_ = 0;
        analyzer_->discontinuity();
        rtpSequence_ = -1;
        if (stopping_)
            break;
        if (outcome == Outcome::End && bytes_ != before) {
            if (!options_.loop) {
                setState(SourceStatus::State::Ended);
                return;
            }
            if (nowUs() - began < 100 * Milli && !pause(100 * Milli)) // a file with almost nothing in it
                break;
            continue;
        }
        if (nowUs() - began > 30 * Second)
            failures = 0;
        {
            std::lock_guard lock(mutex_);
            status_.state = SourceStatus::State::Failed;
            if (status_.error.empty())
                status_.error = "the stream ended";
            ++status_.reconnects;
        }
        log(LogLevel::Info, options_.url + ": " + status().error);
        if (!pause(std::min(5, ++failures) * Second))
            break;
    }
}

Source::Outcome Source::openRaw(const Location &location, AVIOContext *&io, std::vector<uint8_t> &head, bool &isTs)
{
    const AVIOInterruptCB interrupt{interrupted, this};
    AVDictionary *options = nullptr;
    addOptions(&options);
    deadline_ = nowUs() + 15 * Second;
    int code = avio_open2(&io, location.url.c_str(), AVIO_FLAG_READ, &interrupt, &options);
    av_dict_free(&options);
    if (code < 0) {
        setState(SourceStatus::State::Failed, errorText(code));
        return Outcome::Failed;
    }
    isTs = location.raw;
    if (isTs)
        return Outcome::End;
    head.resize(188 * 100);
    size_t have = 0;
    while (have < head.size()) {
        code = avio_read_partial(io, head.data() + have, int(head.size() - have));
        if (code <= 0)
            break;
        have += size_t(code);
    }
    head.resize(have);
    if (!have) {
        setState(SourceStatus::State::Failed, code == AVERROR_EOF ? "the file is empty" : errorText(code));
        return Outcome::Failed;
    }
    isTs = TsAnalyzer::findSync(head.data(), head.size()) >= 0;
    return Outcome::End;
}

Source::Outcome Source::session()
{
    const Location location = locate(options_.url);
    sessionOver_ = false;
    bool isTs = false;
    if (location.raw || location.probe) {
        AVIOContext *io = nullptr;
        std::vector<uint8_t> head;
        if (openRaw(location, io, head, isTs) == Outcome::Failed) {
            avio_closep(&io);
            return Outcome::Failed;
        }
        if (isTs) {
            raw_ = true;
            {
                std::lock_guard lock(mutex_);
                if (stopping_) {
                    avio_closep(&io);
                    return Outcome::Failed;
                }
                fifo_ = std::make_unique<Fifo>(live_ ? size_t(64) << 20 : size_t(1) << 20, !live_);
                if (location.file || location.probe)
                    status_.format = location.file ? "MPEG-TS file" : "MPEG-TS over HTTP";
            }
            deadline_ = INT64_MAX;
            Worker receiver([&] { receive(io, std::move(head)); });

            FormatContextPtr context(avformat_alloc_context());
            constexpr int bufferSize = 32768;
            AVIOContext *pipe = avio_alloc_context(
                static_cast<uint8_t *>(av_malloc(bufferSize)), bufferSize, 0, fifo_.get(),
                [](void *fifo, uint8_t *data, int size) {
                    const int n = static_cast<Fifo *>(fifo)->read(data, size);
                    return n > 0 ? n : AVERROR_EOF;
                },
                nullptr, nullptr);
            context->pb = pipe;
            context->flags |= AVFMT_FLAG_CUSTOM_IO;
            // Tables are read on the fly. No avformat_find_stream_info(): it would take seconds,
            // and the decoders find out everything themselves.
            context->probesize = 188 * 250;
            context->interrupt_callback = {interrupted, this};
            AVFormatContext *raw = context.release();
            const int code = avformat_open_input(&raw, nullptr, av_find_input_format("mpegts"), nullptr);
            context.reset(raw);
            Outcome outcome = Outcome::Failed;
            if (code < 0)
                setState(SourceStatus::State::Failed, errorText(code));
            else
                outcome = demux(context.get(), !live_);
            sessionOver_ = true;
            fifo_->close();
            receiver.join();
            context.reset();
            av_freep(&pipe->buffer);
            avio_context_free(&pipe);
            avio_closep(&io);
            std::lock_guard lock(mutex_);
            fifo_.reset();
            return location.file ? outcome : Outcome::Failed;
        }
        avio_closep(&io);
    }

    AVFormatContext *raw = avformat_alloc_context();
    raw->interrupt_callback = {interrupted, this};
    AVDictionary *options = nullptr;
    if (startsWith(location.url, "rtsp"))
        av_dict_set(&options, "rtsp_transport", "tcp", 0);
    addOptions(&options);
    deadline_ = nowUs() + 20 * Second;
    int code = avformat_open_input(&raw, location.url.c_str(),
                                   location.format.empty() ? nullptr : av_find_input_format(location.format.c_str()), &options);
    av_dict_free(&options);
    FormatContextPtr context(raw);
    if (code >= 0) {
        if (location.live)
            context->max_analyze_duration = 3 * AV_TIME_BASE;
        code = avformat_find_stream_info(context.get(), nullptr);
    }
    if (code < 0) {
        setState(SourceStatus::State::Failed, nowUs() > deadline_ ? "no answer" : errorText(code));
        return Outcome::Failed;
    }
    raw_ = false;
    {
        std::lock_guard lock(mutex_);
        if (location.file || location.probe)
            status_.format = context->iformat->long_name ? context->iformat->long_name : context->iformat->name;
        programs_.clear();
        for (unsigned i = 0; context->nb_programs > 1 && i < context->nb_programs; ++i) {
            const AVProgram &p = *context->programs[i];
            ProgramInfo info{p.id, {}, {}};
            for (unsigned k = 0; k < p.nb_stream_indexes; ++k) {
                const AVCodecParameters &c = *context->streams[p.stream_index[k]]->codecpar;
                info.description += (info.description.empty() ? "" : ", ") + std::string(avcodec_get_name(c.codec_id));
                if (c.width > 0)
                    info.description += " " + std::to_string(c.width) + "x" + std::to_string(c.height);
            }
            programs_.push_back(std::move(info));
        }
    }
    const Outcome outcome = demux(context.get(), !live_);
    return location.file || location.format == "lavfi" ? outcome : Outcome::Failed;
}

void Source::receive(AVIOContext *io, std::vector<uint8_t> head)
{
    const bool datagram = io->max_packet_size > 0;
    if (!head.empty())
        received(head.data(), head.size(), false);
    std::vector<uint8_t> buffer(65536);
    while (!interrupted(this)) {
        const int n = avio_read_partial(io, buffer.data(), int(buffer.size()));
        if (n == AVERROR(EAGAIN))
            continue;
        if (n <= 0) {
            if (n < 0 && n != AVERROR_EOF && !sessionOver_) {
                std::lock_guard lock(mutex_);
                status_.error = errorText(n);
            }
            break;
        }
        received(buffer.data(), size_t(n), datagram);
    }
    fifo_->end();
}

void Source::received(const uint8_t *data, size_t size, bool datagram)
{
    const Micros now = nowUs();
    lastData_ = now;
    bytes_ += size;
    rateBytes_ += size;
    if (now - rateStart_ >= Second) {
        std::lock_guard lock(mutex_);
        if (live_)
            status_.kbps = rateStart_ ? double(rateBytes_) * 8000 / double(now - rateStart_) : 0;
        status_.state = SourceStatus::State::Running;
        rateStart_ = now;
        rateBytes_ = 0;
    }
    // RTP header: version 2, and 188 byte packets behind it instead of at the start
    if (datagram && size >= 12 + 188 && data[0] >> 6 == 2 && data[0] != 0x47) {
        size_t header = 12 + size_t(data[0] & 15) * 4;
        if (data[0] & 0x10 && header + 4 <= size)
            header += 4 + size_t(data[header + 2] << 8 | data[header + 3]) * 4;
        const size_t padding = data[0] & 0x20 ? data[size - 1] : 0;
        if (header + padding + 188 > size || data[header] != 0x47)
            return; // not a transport stream, e.g. forward error correction
        const int sequence = data[2] << 8 | data[3];
        if (rtpSequence_ >= 0) {
            const int gap = (sequence - rtpSequence_ - 1) & 0xFFFF;
            std::lock_guard lock(mutex_);
            ++status_.rtpPackets;
            if (gap < 0x8000)
                status_.rtpLost += unsigned(gap);
            else if (status_.rtpLost)
                --status_.rtpLost; // was only late
            if (gap < 0x8000)
                rtpSequence_ = sequence;
        } else {
            rtpSequence_ = sequence;
        }
        data += header;
        size -= header + padding;
    }
    analyzer_->feed(data, size, now);
    fifo_->write(data, size);
}

// The programme with this number. 0: the first one with video, for adaptive streaming the
// one with the highest bit rate.
const AVProgram *Source::chooseProgram(const AVFormatContext *context, int wanted) const
{
    const AVProgram *best = nullptr;
    int64_t bestRate = -1;
    for (unsigned i = 0; i < context->nb_programs; ++i) {
        const AVProgram &p = *context->programs[i];
        if (wanted) {
            if (p.id == wanted)
                return &p;
            continue;
        }
        bool video = false;
        for (unsigned k = 0; k < p.nb_stream_indexes; ++k)
            video |= context->streams[p.stream_index[k]]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO;
        const auto *entry = av_dict_get(p.metadata, "variant_bitrate", nullptr, 0);
        const int64_t rate = (video ? int64_t(1) << 40 : 0) + (entry ? std::strtoll(entry->value, nullptr, 10) : 0);
        if (rate > bestRate && p.nb_stream_indexes) {
            bestRate = rate;
            best = &p;
        }
    }
    return best;
}

void Source::updateRoutes(AVFormatContext *context)
{
    // Everything that can change while the source runs: channels, PMTs, codecs
    uint64_t key = channelsVersion_ + 1;
    const auto mix = [&](uint64_t v) { key = key * 1099511628211u + v; };
    mix(context->nb_streams);
    for (unsigned i = 0; i < context->nb_streams; ++i)
        mix(uint64_t(context->streams[i]->codecpar->codec_id));
    for (unsigned i = 0; i < context->nb_programs; ++i) {
        mix(uint64_t(context->programs[i]->id));
        for (unsigned k = 0; k < context->programs[i]->nb_stream_indexes; ++k)
            mix(context->programs[i]->stream_index[k]);
    }
    if (key == routesKey_)
        return;
    routesKey_ = key;

    std::vector<std::shared_ptr<Channel>> channels;
    {
        std::lock_guard lock(mutex_);
        channels = channels_;
    }
    std::vector<std::vector<Route>> old = std::move(routes_);
    routes_.assign(context->nb_streams, {});
    old.resize(std::max(old.size(), routes_.size()));
    std::vector<bool> usedPrograms(context->nb_programs, false);
    std::vector<bool> undecided(context->nb_streams, false);
    for (const auto &channel : channels) {
        const AVProgram *program = chooseProgram(context, channel->program());
        std::vector<unsigned> indexes;
        if (program) {
            indexes.assign(program->stream_index, program->stream_index + program->nb_stream_indexes);
            for (unsigned i = 0; i < context->nb_programs; ++i)
                usedPrograms[i] = usedPrograms[i] || context->programs[i] == program;
        } else if (!context->nb_programs && !channel->program()) {
            for (unsigned i = 0; i < context->nb_streams; ++i)
                indexes.push_back(i);
        }
        std::vector<std::shared_ptr<const EsInfo>> streams;
        bool video = false;
        for (const unsigned i : indexes) {
            AVStream &s = *context->streams[i];
            const AVMediaType type = s.codecpar->codec_type;
            const bool subtitle = s.codecpar->codec_id == AV_CODEC_ID_DVB_SUBTITLE;
            undecided[i] = s.codecpar->codec_id == AV_CODEC_ID_NONE;
            if ((type != AVMEDIA_TYPE_VIDEO && type != AVMEDIA_TYPE_AUDIO && !subtitle) || s.codecpar->codec_id == AV_CODEC_ID_NONE ||
                s.disposition & AV_DISPOSITION_ATTACHED_PIC || (type == AVMEDIA_TYPE_VIDEO && video))
                continue;
            video |= type == AVMEDIA_TYPE_VIDEO;
            Route route{channel, nullptr, {}};
            for (const Route &r : old[i])
                if (r.channel == channel) {
                    route.timing = r.timing;
                    if (r.es->parameters->codec_id == s.codecpar->codec_id)
                        route.es = r.es;
                }
            if (!route.es) {
                auto es = std::make_shared<EsInfo>();
                es->index = int(i);
                es->pid = raw_ ? s.id : int(i) + 1;
                es->type = type;
                es->parameters.reset(avcodec_parameters_alloc());
                avcodec_parameters_copy(es->parameters.get(), s.codecpar);
                if (const auto *language = av_dict_get(s.metadata, "language", nullptr, 0); language && std::strcmp(language->value, "und"))
                    es->language = language->value;
                route.es = std::move(es);
            }
            streams.push_back(route.es);
            routes_[i].push_back(std::move(route));
        }
        // While a source is opened again there are no streams for a moment. What was measured stays.
        if (!streams.empty())
            channel->setStreams(std::move(streams));
    }
    // FFmpeg recognises some codecs only by their data, e.g. AAC as LATM. It must get to see them.
    for (unsigned i = 0; i < context->nb_streams; ++i)
        context->streams[i]->discard = routes_[i].empty() && !undecided[i] ? AVDISCARD_ALL : AVDISCARD_DEFAULT;
    for (unsigned i = 0; i < context->nb_programs; ++i)
        context->programs[i]->discard = usedPrograms[i] ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
}

Source::Outcome Source::demux(AVFormatContext *context, bool paced)
{
    PacketPtr packet(av_packet_alloc());
    while (!stopping_) {
        updateRoutes(context);
        deadline_ = raw_ ? INT64_MAX : nowUs() + 30 * Second;
        const int code = av_read_frame(context, packet.get());
        if (code == AVERROR(EAGAIN)) {
            if (!pause(5 * Milli))
                break;
            continue;
        }
        if (code < 0) {
            if (code == AVERROR_EOF)
                return Outcome::End;
            setState(SourceStatus::State::Failed, nowUs() > deadline_ ? "no data" : errorText(code));
            return Outcome::Failed;
        }
        if (raw_) {
            if (paced)
                lastData_ = nowUs(); // the receiver is far ahead
        } else {
            const Micros now = nowUs();
            lastData_ = now;
            bytes_ += uint64_t(packet->size);
            rateBytes_ += uint64_t(packet->size);
            if (now - rateStart_ >= Second) {
                std::lock_guard lock(mutex_);
                status_.kbps = rateStart_ ? double(rateBytes_) * 8000 / double(now - rateStart_) : 0;
                status_.state = SourceStatus::State::Running;
                rateStart_ = now;
                rateBytes_ = 0;
            }
        }
        updateRoutes(context); // the packet may belong to a stream that is new
        const size_t index = size_t(packet->stream_index);
        if (index < routes_.size() && !routes_[index].empty()) {
            const AVRational base = context->streams[index]->time_base;
            av_packet_rescale_ts(packet.get(), base, {1, 1000000});
            Micros due = NoTime;
            for (Route &route : routes_[index]) {
                route.channel->deliver(*packet, route.es, route.timing);
                if (route.es->type != AVMEDIA_TYPE_SUBTITLE && route.channel->lastDts() != NoTime)
                    due = route.channel->dueOf(route.channel->lastDts());
            }
            // Files and downloads: not more than a second ahead of what is shown
            if (paced && due != NoTime) {
                const Micros ahead = due - nowUs() - Second;
                if (ahead > 0 && !pause(std::min(ahead, 2 * Second)))
                    break;
            }
        }
        av_packet_unref(packet.get());
    }
    return Outcome::Failed;
}

} // namespace msm
