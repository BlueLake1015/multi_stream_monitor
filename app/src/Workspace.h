#pragma once

#include "Alarm.h"
#include "Layout.h"

#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>

struct StreamConfig {
    QString id; // unique in the workspace
    QString name; // empty: the name of the service, or the address
    QString url;
    int program = 0; // 0: the first one
    int audioTrack = 0;
    bool enabled = true;
    bool loop = true;
    QString options; // for FFmpeg, "key=value key=value"
    bool ownRules = false;
    msm::AlarmRules rules;

    static QString newId();
};

// What a place of a wall shows: the id of a stream, nothing, or one of these
namespace Slot {
inline const QString clock = QStringLiteral("@clock");
inline const QString alarms = QStringLiteral("@alarms"); // the stream with the most urgent alarm
} // namespace Slot

struct WallConfig {
    Layout layout = Layout::grid(2, 2);
    QStringList places; // over all pages, page by page
    int page = 0;
    int cycleSeconds = 0; // 0: pages change only by hand
    QRect geometry;       // of additional windows
    bool fullScreen = false;
};

struct DisplaySettings {
    bool names = true, info = true, meters = true, allTracks = false, alarms = true, subtitles = true;
    bool guide = false, safeArea = false, stretch = false;
    bool soundFollowsZoom = true;
};

struct DecodingSettings {
    int mode = 0; // msm::DecodeMode
    bool hardware = false;
    bool deinterlace = true;
    int latencyMs = 500;
};

// Everything that belongs to one monitoring task. A JSON file.
struct Workspace {
    QList<StreamConfig> streams;
    QList<WallConfig> walls{WallConfig{}}; // the first one is in the main window
    DisplaySettings display;
    DecodingSettings decoding;
    msm::AlarmRules rules;

    QByteArray toJson() const;
    static bool fromJson(const QByteArray &data, Workspace &workspace, QString &error);
    bool save(const QString &path, QString &error) const;
    static bool load(const QString &path, Workspace &workspace, QString &error);

    // Streams of an .m3u or .m3u8 channel list; relative addresses belong to baseDirectory
    static QList<StreamConfig> parsePlaylist(const QString &text, const QString &baseDirectory);
    // Whether .m3u8 text is an HLS stream, i.e. one stream and not a list of several
    static bool isHls(const QString &text);
};
