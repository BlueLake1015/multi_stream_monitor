#include "Monitor.h"

#include "AudioOutput.h"
#include "Theme.h"

#include <QFileInfo>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <map>

using msm::Micros;
using msm::Severity;

QImage toImage(const std::shared_ptr<const msm::Picture> &picture)
{
    if (!picture)
        return {};
    auto *owner = new std::shared_ptr<const msm::Picture>(picture);
    return QImage(picture->pixels.data(), picture->width, picture->height, picture->stride, QImage::Format_RGB32,
                  [](void *p) { delete static_cast<std::shared_ptr<const msm::Picture> *>(p); }, owner);
}

// ---- Stream -----------------------------------------------------------------------------

const msm::TsService *Stream::service() const
{
    if (!ts || ts->services.empty())
        return nullptr;
    return config.program ? ts->service(config.program) : &ts->services.front();
}

QString Stream::title() const
{
    if (!config.name.isEmpty())
        return config.name;
    if (const auto *s = service(); s && !s->name.empty())
        return QString::fromStdString(s->name).normalized(QString::NormalizationForm_C);
    const QUrl url(config.url);
    QString text;
    if (config.url.contains(QLatin1String("://")))
        text = url.fileName().isEmpty() ? url.host() + (url.port() > 0 ? QStringLiteral(":%1").arg(url.port()) : QString()) : url.fileName();
    else
        text = QFileInfo(config.url).fileName();
    if (text.isEmpty())
        text = config.url;
    return config.program ? QStringLiteral("%1 #%2").arg(text).arg(config.program) : text;
}

Stream::Health Stream::health() const
{
    if (!source || status.state == msm::SourceStatus::State::Ended)
        return Health::Off;
    if (const auto active = alarms.active(); !active.empty()) {
        switch (alarms.state(active.front()).severity) {
        case Severity::Critical: return Health::Critical;
        case Severity::Error: return Health::Error;
        case Severity::Warning: return Health::Warning;
        default: break;
        }
    }
    return stats.lastPicture || (stats.startedAt && !stats.hasVideo) ? Health::Good : Health::Connecting;
}

QString Stream::healthText() const
{
    if (!source)
        return QStringLiteral("Stopped");
    if (status.state == msm::SourceStatus::State::Ended)
        return QStringLiteral("Ended");
    QStringList names;
    for (const msm::AlarmType type : alarms.active())
        names.append(QLatin1String(msm::alarmInfo(type).title));
    if (!names.isEmpty())
        return names.join(QLatin1String(", "));
    return health() == Health::Good ? QStringLiteral("Good") : QStringLiteral("Connecting");
}

QString Stream::formatText() const
{
    if (!stats.width)
        return stats.hasAudio && !stats.audio.empty() && !stats.hasVideo ? QString::fromStdString(stats.audio[0].codec).toUpper() : QString();
    static const std::map<std::string, const char *> codecs{{"h264", "H.264"}, {"hevc", "HEVC"}, {"mpeg2video", "MPEG-2"},
                                                           {"mpeg1video", "MPEG-1"}, {"mpeg4", "MPEG-4"}, {"av1", "AV1"},
                                                           {"vp9", "VP9"}, {"vvc", "VVC"}, {"wrapped_avframe", "raw"}};
    const auto known = codecs.find(stats.videoCodec);
    const QString codec = known != codecs.end() ? QLatin1String(known->second) : QString::fromStdString(stats.videoCodec).toUpper();
    const double fps = std::round(stats.fps * 100) / 100;
    const QString rate = fps > 0 ? QString::number(std::abs(fps - std::round(fps)) < 0.02 ? std::round(fps) : fps) : QString();
    return QStringLiteral("%1×%2%3%4 %5").arg(stats.width).arg(stats.height).arg(QLatin1Char(stats.interlaced ? 'i' : 'p')).arg(rate, codec);
}

// ---- Monitor ----------------------------------------------------------------------------

Monitor::Monitor(QObject *parent) : QObject(parent), audio_(std::make_shared<msm::AudioOutput>())
{
    connect(&timer_, &QTimer::timeout, this, &Monitor::tick);
    timer_.start(100);
}

Monitor::~Monitor()
{
    audio_->select(nullptr);
}

Stream *Monitor::stream(const QString &id) const
{
    const auto it = std::find_if(streams_.begin(), streams_.end(), [&](const auto &s) { return s->config.id == id; });
    return it == streams_.end() ? nullptr : it->get();
}

msm::ChannelSettings Monitor::settingsFor(const Stream &stream) const
{
    const msm::AlarmRules &rules = rulesOf(stream);
    msm::ChannelSettings s;
    s.mode = msm::DecodeMode(decoding_.mode);
    s.hardware = decoding_.hardware;
    s.deinterlace = decoding_.deinterlace;
    s.subtitles = subtitles_;
    s.latencyMs = decoding_.latencyMs;
    s.blackPercent = float(rules.of(msm::AlarmType::Black).threshold);
    s.freezePercent = float(rules.of(msm::AlarmType::Freeze).threshold);
    s.silenceDb = float(rules.of(msm::AlarmType::Silence).threshold);
    s.overloadDb = float(rules.of(msm::AlarmType::Overload).threshold);
    return s;
}

void Monitor::start(Stream &stream)
{
    if (stream.source || !stream.config.enabled)
        return;
    const QString key = QStringLiteral("%1\n%2\n%3").arg(stream.config.url, stream.config.options).arg(stream.config.loop);
    stream.source = sources_.value(key).lock();
    if (!stream.source) {
        stream.source = std::make_shared<msm::Source>(
            msm::SourceOptions{stream.config.url.toStdString(), stream.config.loop, stream.config.options.toStdString(), true}, audio_);
        sources_.insert(key, stream.source);
    }
    stream.channel = stream.source->addChannel(stream.config.program, settingsFor(stream));
    stream.channel->setListenTrack(stream.config.audioTrack);
    applyView(stream);
    if (listening_ == stream.config.id)
        audio_->select(stream.channel.get());
}

void Monitor::stop(Stream &stream)
{
    if (!stream.source)
        return;
    if (audio_->isSelected(stream.channel.get()))
        audio_->select(nullptr);
    stream.source->removeChannel(stream.channel);
    stream.channel.reset();
    stream.source.reset(); // the last one closes the connection
    stream.status = {};
    stream.stats = {};
    stream.ts.reset();
    stream.alarms.reset();
    stream.lastFormat.clear();
    stream.newFormat.clear();
    stream.lastErrors = 0;
}

void Monitor::clear()
{
    listen({});
    snapshots_.clear();
    for (const auto &s : streams_)
        stop(*s);
    streams_.clear();
    views_.clear();
    emit streamsChanged();
}

void Monitor::add(const StreamConfig &config)
{
    streams_.push_back(std::make_unique<Stream>());
    Stream &s = *streams_.back();
    s.config = config;
    if (s.config.id.isEmpty() || std::count_if(streams_.begin(), streams_.end(), [&](const auto &x) { return x->config.id == config.id; }) > 1)
        s.config.id = StreamConfig::newId();
    start(s);
    emit streamsChanged();
}

void Monitor::change(const StreamConfig &config)
{
    Stream *s = stream(config.id);
    if (!s)
        return;
    const StreamConfig old = s->config;
    s->config = config;
    if (old.url != config.url || old.program != config.program || old.options != config.options || old.loop != config.loop || !config.enabled)
        stop(*s);
    start(*s);
    if (s->channel) {
        s->channel->setSettings(settingsFor(*s));
        s->channel->setListenTrack(config.audioTrack);
    }
    emit streamsChanged();
}

void Monitor::remove(const QString &id)
{
    const auto it = std::find_if(streams_.begin(), streams_.end(), [&](const auto &s) { return s->config.id == id; });
    if (it == streams_.end())
        return;
    if (listening_ == id)
        listen({});
    stop(**it);
    std::erase_if(views_, [&](const View &v) { return v.id == id; });
    std::erase_if(snapshots_, [&](const Snapshot &v) { return v.id == id; });
    streams_.erase(it);
    emit streamsChanged();
}

void Monitor::setEnabled(const QString &id, bool enabled)
{
    if (Stream *s = stream(id); s && s->config.enabled != enabled) {
        StreamConfig config = s->config;
        config.enabled = enabled;
        change(config);
    }
}

void Monitor::setAudioTrack(const QString &id, int track)
{
    if (Stream *s = stream(id)) {
        s->config.audioTrack = track;
        if (s->channel)
            s->channel->setListenTrack(track);
    }
}

void Monitor::setRules(const msm::AlarmRules &rules)
{
    rules_ = rules;
    for (const auto &s : streams_)
        if (s->channel)
            s->channel->setSettings(settingsFor(*s));
}

void Monitor::setDecoding(const DecodingSettings &decoding, bool subtitles)
{
    const bool restart = decoding.latencyMs != decoding_.latencyMs;
    decoding_ = decoding;
    subtitles_ = subtitles;
    for (const auto &s : streams_) {
        if (restart) {
            stop(*s);
            start(*s);
        } else if (s->channel) {
            s->channel->setSettings(settingsFor(*s));
        }
    }
}

void Monitor::resetCounters(const QString &id)
{
    if (Stream *s = stream(id); s && s->channel) {
        s->channel->resetCounters();
        s->source->resetCounters();
        s->history.clear();
        s->lastErrors = 0;
    }
}

void Monitor::setView(const void *viewer, const QString &id, const QSize &pixels, bool stretch)
{
    std::erase_if(views_, [&](const View &v) { return v.viewer == viewer && v.id == id; });
    if (!pixels.isEmpty())
        views_.push_back({viewer, id, pixels, stretch});
    if (const Stream *s = stream(id))
        applyView(*s);
}

void Monitor::dropViewer(const void *viewer)
{
    QStringList ids;
    std::erase_if(views_, [&](const View &v) {
        if (v.viewer != viewer)
            return false;
        ids.append(v.id);
        return true;
    });
    for (const QString &id : ids)
        if (const Stream *s = stream(id))
            applyView(*s);
}

void Monitor::applyView(const Stream &stream)
{
    if (!stream.channel)
        return;
    const View *largest = nullptr; // the others make it smaller when they paint
    for (const View &v : views_)
        if (v.id == stream.config.id && (!largest || v.size.width() * v.size.height() > largest->size.width() * largest->size.height()))
            largest = &v;
    stream.channel->setView(largest ? largest->size.width() : 0, largest ? largest->size.height() : 0, largest && largest->stretch);
}

void Monitor::listen(const QString &id)
{
    if (listening_ == id)
        return;
    listening_ = id;
    const Stream *s = stream(id);
    audio_->select(s ? s->channel.get() : nullptr);
    emit listeningChanged();
}

void Monitor::acknowledge(const QString &id)
{
    for (const auto &s : streams_)
        if (id.isEmpty() || s->config.id == id)
            s->alarms.acknowledge();
    emit ticked();
}

int Monitor::alarmCount() const
{
    return int(std::count_if(streams_.begin(), streams_.end(), [](const auto &s) { return !s->alarms.active().empty(); }));
}

bool Monitor::unacknowledged(Severity atLeast) const
{
    for (const auto &s : streams_)
        for (const msm::AlarmType type : s->alarms.active())
            if (const auto &a = s->alarms.state(type); !a.acknowledged && a.severity >= atLeast)
                return true;
    return false;
}

const Stream *Monitor::mostUrgent() const
{
    const Stream *best = nullptr;
    std::tuple<bool, int, Micros> bestRank;
    for (const auto &s : streams_) {
        for (const msm::AlarmType type : s->alarms.active()) {
            const auto &a = s->alarms.state(type);
            const std::tuple rank{!a.acknowledged, int(a.severity), a.since}; // then the latest one
            if (!best || rank > bestRank) {
                best = s.get();
                bestRank = rank;
            }
        }
    }
    return best;
}

bool Monitor::startRecording(const QString &id, const QString &path, QString &error)
{
    Stream *s = stream(id);
    std::string reason = "the stream is stopped";
    if (!s || !s->channel || !s->channel->startRecording(path.toStdString(), reason)) {
        error = QString::fromStdString(reason);
        note(id, Severity::Error, QStringLiteral("Recording failed: %1").arg(error));
        return false;
    }
    note(id, Severity::Info, QStringLiteral("Recording to %1").arg(path));
    return true;
}

void Monitor::stopRecording(const QString &id)
{
    if (Stream *s = stream(id); s && s->channel && s->channel->recordedBytes() >= 0) {
        const double size = double(s->channel->recordedBytes()) / 1e6;
        s->channel->stopRecording();
        note(id, Severity::Info, QStringLiteral("Recording stopped, %1 MB").arg(size, 0, 'f', 1));
    }
}

void Monitor::saveSnapshot(const QString &id, const QString &path)
{
    const Stream *s = stream(id);
    if (!s || !s->channel) {
        emit snapshotSaved(path, false);
        return;
    }
    Snapshot shot{id, path, std::make_unique<int>(), msm::nowUs() + 3 * msm::Second};
    // The original number of rows, with square pixels
    const auto &t = s->stats;
    const int width = t.aspectHeight > 0 ? int(std::lround(double(t.height) * t.aspectWidth / t.aspectHeight)) : t.width;
    setView(shot.viewer.get(), id, QSize(width, t.height), false);
    snapshots_.push_back(std::move(shot));
}

void Monitor::note(const QString &streamId, Severity severity, const QString &text)
{
    const Stream *s = stream(streamId);
    emit logged({QDateTime::currentDateTime(), streamId, s ? s->title() : QString(), severity, LogEvent::Kind::Note, {}, text, 0});
}

void Monitor::tick()
{
    const Micros now = msm::nowUs();
    ++ticks_;
    std::map<const msm::Source *, std::shared_ptr<const msm::TsReport>> reports; // one per source
    for (const auto &s : streams_) {
        if (!s->source)
            continue;
        s->status = s->source->status();
        s->stats = s->channel->stats();
        s->ts.reset();
        if (s->status.transportStream) {
            auto &report = reports[s->source.get()];
            if (!report)
                report = std::make_shared<const msm::TsReport>(s->source->tsReport());
            s->ts = report;
        }
        watch(*s, now);
    }

    if (ticks_ % 50 == 0)
        watchComputer(now);

    std::vector<Snapshot> waiting;
    for (Snapshot &shot : snapshots_) {
        const Stream *s = stream(shot.id);
        const auto picture = s && s->channel ? s->channel->picture() : nullptr;
        const bool ready = picture && picture->height >= s->stats.height;
        if (!ready && now < shot.deadline) {
            waiting.push_back(std::move(shot));
            continue;
        }
        const bool ok = picture && toImage(picture).save(shot.path);
        dropViewer(shot.viewer.get());
        emit snapshotSaved(shot.path, ok);
    }
    snapshots_ = std::move(waiting);
    emit ticked();
}

// Pictures that come too late are the fault of this computer, not of the streams. Every five seconds.
void Monitor::watchComputer(Micros now)
{
    uint64_t pictures = 0, late = 0;
    for (const auto &s : streams_) {
        pictures += s->stats.pictures;
        late += s->stats.latePictures;
    }
    const uint64_t newPictures = pictures > lastPictures_ ? pictures - lastPictures_ : 0, newLate = late > lastLate_ ? late - lastLate_ : 0;
    lastPictures_ = pictures;
    lastLate_ = late;
    if (newLate * 10 <= newPictures) { // up to 10 % for a moment is normal while streams start
        slowSince_ = msm::NoTime;
    } else if (slowSince_ == msm::NoTime) {
        slowSince_ = now;
    } else if (slowNoted_ == msm::NoTime || now - slowNoted_ > 300 * msm::Second) {
        slowNoted_ = now;
        note({}, Severity::Warning, QStringLiteral("This computer is too slow for all streams: %1 % of the pictures come too late. "
                                                   "Fewer streams, or a lower quality in Settings > Decoding, help.").arg(newLate * 100 / newPictures));
    }
}

void Monitor::watch(Stream &s, Micros now)
{
    const auto transitions = s.alarms.update(
        msm::observe(s.status, s.ts.get(), s.stats, s.config.program, rulesOf(s), msm::DecodeMode(decoding_.mode), now), rulesOf(s), now);
    for (const msm::AlarmTransition &t : transitions) {
        const auto &info = msm::alarmInfo(t.type);
        QString text = QLatin1String(info.title);
        if (!t.detail.empty())
            text += QStringLiteral(": ") + QString::fromStdString(t.detail);
        emit logged({QDateTime::currentDateTime(), s.config.id, s.title(), t.severity,
                     t.raised ? LogEvent::Kind::Raised : LogEvent::Kind::Cleared, QLatin1String(info.id), text, double(t.duration) / msm::Second});
    }

    if (s.ts) {
        for (const msm::SpliceEvent &e : s.ts->splices) {
            if (e.serial <= s.lastSplice)
                continue;
            s.lastSplice = e.serial;
            if (s.config.program && e.program && e.program != s.config.program)
                continue;
            s.splice = QString::fromStdString(e.text);
            s.spliceUntil = now + 8 * msm::Second;
            note(s.config.id, Severity::Info, QStringLiteral("SCTE 35: %1").arg(s.splice));
        }
    }

    // Formats change without an alarm, but one wants to know when
    if (s.stats.width && s.stats.pictures > 25) {
        QString format = QStringLiteral("%1×%2%3 %4").arg(s.stats.width).arg(s.stats.height).arg(QLatin1Char(s.stats.interlaced ? 'i' : 'p'))
                             .arg(QString::fromStdString(s.stats.videoCodec));
        for (const msm::AudioTrackStats &a : s.stats.audio)
            if (a.channels)
                format += QStringLiteral(", %1 %2").arg(QString::fromStdString(a.codec), QString::fromStdString(a.layout));
        // Not all decoders find out about a change at the same time
        if (format != s.newFormat) {
            s.newFormat = format;
            s.newFormatSince = now;
        } else if (format != s.lastFormat && now - s.newFormatSince >= 2 * msm::Second) {
            if (!s.lastFormat.isEmpty())
                note(s.config.id, Severity::Info, QStringLiteral("Format changed from %1 to %2").arg(s.lastFormat, format));
            s.lastFormat = format;
        }
    }

    if (ticks_ % 10 == 0) {
        uint64_t errors = s.stats.videoErrors + s.status.rtpLost;
        if (s.ts) {
            if (const auto *service = s.service())
                for (const uint16_t pid : service->pids)
                    if (const auto *p = s.ts->pid(pid))
                        errors += p->continuityErrors;
        }
        HistoryPoint point;
        point.time = QDateTime::currentSecsSinceEpoch();
        const bool alive = s.status.lastData && now - s.status.lastData < 2 * msm::Second;
        point.kbps = alive ? float(s.stats.totalKbps) : 0;
        const size_t track = size_t(std::max(s.stats.listenTrack, 0));
        if (alive && track < s.stats.audio.size())
            point.loudness = s.stats.audio[track].levels.momentary;
        point.errors = errors >= s.lastErrors && !s.history.empty() ? int(errors - s.lastErrors) : 0;
        s.lastErrors = errors;
        s.history.push_back(point);
        if (s.history.size() > 300) // five minutes
            s.history.erase(s.history.begin());
    }
}
