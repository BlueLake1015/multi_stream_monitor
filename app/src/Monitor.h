#pragma once

#include "Workspace.h"

#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSize>
#include <QTimer>

#include <memory>
#include <vector>

struct LogEvent {
    enum class Kind { Raised, Cleared, Note };
    QDateTime time;
    QString streamId, stream;
    msm::Severity severity = msm::Severity::Info;
    Kind kind = Kind::Note;
    QString alarm; // id of the alarm, empty for notes
    QString text;
    double seconds = 0; // duration of an alarm that is over
};

struct HistoryPoint {
    qint64 time = 0; // seconds since 1970
    float kbps = 0;
    float loudness = msm::kSilenceDb; // momentary
    int errors = 0;                   // in this second
};

// A stream of the workspace while it runs
struct Stream {
    StreamConfig config;
    std::shared_ptr<msm::Source> source; // shared by all streams of the same address
    std::shared_ptr<msm::Channel> channel;

    // Read from the core ten times a second
    msm::SourceStatus status;
    msm::ChannelStats stats;
    std::shared_ptr<const msm::TsReport> ts; // null: not a transport stream
    msm::AlarmTracker alarms;
    QString splice; // SCTE 35 message to be shown
    msm::Micros spliceUntil = 0;
    std::vector<HistoryPoint> history;

    enum class Health { Off, Connecting, Good, Warning, Error, Critical };
    Health health() const;
    QString title() const;
    const msm::TsService *service() const;
    QString formatText() const; // "1920x1080i25 H.264"
    QString healthText() const; // for people: "Good", "Frozen picture, Silence", ...

private:
    friend class Monitor;
    uint64_t lastErrors = 0, lastSplice = 0;
    QString lastFormat, newFormat;
    msm::Micros newFormatSince = 0;
    bool started = false;
};

// Runs the streams, watches them and tells about their alarms
class Monitor : public QObject {
    Q_OBJECT

public:
    explicit Monitor(QObject *parent = nullptr);
    ~Monitor() override;

    const std::vector<std::unique_ptr<Stream>> &streams() const { return streams_; }
    Stream *stream(const QString &id) const;
    void clear();
    void add(const StreamConfig &config);
    void change(const StreamConfig &config); // by its id
    void remove(const QString &id);
    void setEnabled(const QString &id, bool enabled);
    void setAudioTrack(const QString &id, int track);

    void setRules(const msm::AlarmRules &rules);
    const msm::AlarmRules &rules() const { return rules_; }
    const msm::AlarmRules &rulesOf(const Stream &stream) const { return stream.config.ownRules ? stream.config.rules : rules_; }
    void setDecoding(const DecodingSettings &decoding, bool subtitles);
    void resetCounters(const QString &id);

    // The size in which a widget shows a stream; an empty size when it does not any more
    void setView(const void *viewer, const QString &id, const QSize &pixels, bool stretch);
    void dropViewer(const void *viewer);

    void listen(const QString &id); // empty: silence
    QString listening() const { return listening_; }
    msm::AudioOutput &audio() { return *audio_; }

    void acknowledge(const QString &id = {}); // empty: all
    int alarmCount() const; // streams with alarms
    bool unacknowledged(msm::Severity atLeast) const;
    // The stream that needs attention most, null: everything is fine
    const Stream *mostUrgent() const;

    bool startRecording(const QString &id, const QString &path, QString &error);
    void stopRecording(const QString &id);
    // Saves the next picture in its original size
    void saveSnapshot(const QString &id, const QString &path);

    void note(const QString &streamId, msm::Severity severity, const QString &text);

signals:
    void streamsChanged();          // added, removed, renamed
    void ticked();                  // new measurements, ten times a second
    void logged(const LogEvent &event);
    void listeningChanged();
    void snapshotSaved(const QString &path, bool ok);

private:
    void tick();
    void start(Stream &stream);
    void stop(Stream &stream);
    void watch(Stream &stream, msm::Micros now);
    void watchComputer(msm::Micros now);
    void applyView(const Stream &stream);
    msm::ChannelSettings settingsFor(const Stream &stream) const;

    struct View {
        const void *viewer;
        QString id;
        QSize size;
        bool stretch;
    };
    struct Snapshot {
        QString id, path;
        std::unique_ptr<int> viewer;
        msm::Micros deadline;
    };

    std::shared_ptr<msm::AudioOutput> audio_;
    QHash<QString, std::weak_ptr<msm::Source>> sources_;
    std::vector<std::unique_ptr<Stream>> streams_;
    msm::AlarmRules rules_;
    DecodingSettings decoding_;
    bool subtitles_ = true;
    QString listening_;
    std::vector<View> views_;
    std::vector<Snapshot> snapshots_;
    QTimer timer_;
    int ticks_ = 0;
    uint64_t lastPictures_ = 0, lastLate_ = 0; // of all streams together
    msm::Micros slowSince_ = msm::NoTime, slowNoted_ = msm::NoTime;
};

QImage toImage(const std::shared_ptr<const msm::Picture> &picture); // shares the pixels
