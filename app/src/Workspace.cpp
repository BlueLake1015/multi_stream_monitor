#include "Workspace.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>

#include <algorithm>

QString StreamConfig::newId()
{
    return QUuid::createUuid().toString(QUuid::Id128).left(12);
}

static QJsonObject rulesToJson(const msm::AlarmRules &rules)
{
    QJsonObject json;
    for (int i = 0; i < msm::kAlarms; ++i) {
        const auto &rule = rules[size_t(i)];
        json[QLatin1String(msm::alarmInfo(msm::AlarmType(i)).id)] = QJsonObject{
            {"enabled", rule.enabled}, {"severity", int(rule.severity)}, {"threshold", rule.threshold},
            {"raiseAfter", rule.raiseAfter}, {"clearAfter", rule.clearAfter}};
    }
    return json;
}

static msm::AlarmRules rulesFromJson(const QJsonObject &json)
{
    msm::AlarmRules rules; // what is missing keeps the standard
    for (int i = 0; i < msm::kAlarms; ++i) {
        auto &rule = rules[size_t(i)];
        const auto &info = msm::alarmInfo(msm::AlarmType(i));
        const QJsonObject o = json[QLatin1String(info.id)].toObject();
        rule.enabled = o["enabled"].toBool(rule.enabled);
        rule.severity = msm::Severity(std::clamp(o["severity"].toInt(int(rule.severity)), 0, 3));
        if (info.thresholdUnit[0])
            rule.threshold = std::clamp(o["threshold"].toDouble(rule.threshold), info.minimum, info.maximum);
        rule.raiseAfter = std::clamp(o["raiseAfter"].toDouble(rule.raiseAfter), 0.0, 86400.0);
        rule.clearAfter = std::clamp(o["clearAfter"].toDouble(rule.clearAfter), 0.0, 86400.0);
    }
    return rules;
}

QByteArray Workspace::toJson() const
{
    QJsonArray streamList;
    for (const StreamConfig &s : streams) {
        QJsonObject o{{"id", s.id}, {"url", s.url}};
        if (!s.name.isEmpty())
            o["name"] = s.name;
        if (s.program)
            o["program"] = s.program;
        if (s.audioTrack)
            o["audioTrack"] = s.audioTrack;
        if (!s.enabled)
            o["enabled"] = false;
        if (!s.loop)
            o["loop"] = false;
        if (!s.options.isEmpty())
            o["options"] = s.options;
        if (s.ownRules)
            o["alarms"] = rulesToJson(s.rules);
        streamList.append(o);
    }
    QJsonArray wallList;
    for (const WallConfig &w : walls) {
        QJsonObject o{{"layout", w.layout.toJson()}, {"slots", QJsonArray::fromStringList(w.places)}};
        if (w.page)
            o["page"] = w.page;
        if (w.cycleSeconds)
            o["cycleSeconds"] = w.cycleSeconds;
        if (w.geometry.isValid())
            o["geometry"] = QJsonArray{w.geometry.x(), w.geometry.y(), w.geometry.width(), w.geometry.height()};
        if (w.fullScreen)
            o["fullScreen"] = true;
        wallList.append(o);
    }
    const QJsonObject json{
        {"format", "MultiStreamMonitor workspace"},
        {"version", 1},
        {"streams", streamList},
        {"walls", wallList},
        {"display", QJsonObject{{"names", display.names}, {"info", display.info}, {"meters", display.meters},
                                {"allTracks", display.allTracks}, {"alarms", display.alarms}, {"subtitles", display.subtitles},
                                {"guide", display.guide}, {"safeArea", display.safeArea}, {"stretch", display.stretch},
                                {"soundFollowsZoom", display.soundFollowsZoom}}},
        {"decoding", QJsonObject{{"mode", decoding.mode}, {"hardware", decoding.hardware},
                                 {"deinterlace", decoding.deinterlace}, {"latencyMs", decoding.latencyMs}}},
        {"alarms", rulesToJson(rules)}};
    return QJsonDocument(json).toJson();
}

bool Workspace::fromJson(const QByteArray &data, Workspace &workspace, QString &error)
{
    QJsonParseError parse;
    const QJsonObject json = QJsonDocument::fromJson(data, &parse).object();
    if (parse.error != QJsonParseError::NoError) {
        error = parse.errorString();
        return false;
    }
    if (json["format"].toString() != QLatin1String("MultiStreamMonitor workspace")) {
        error = QStringLiteral("This is not a workspace of Multi Stream Monitor");
        return false;
    }
    Workspace w;
    w.walls.clear();
    const QJsonArray streamList = json["streams"].toArray();
    for (const QJsonValue &v : streamList) {
        const QJsonObject o = v.toObject();
        StreamConfig s;
        s.id = o["id"].toString();
        s.url = o["url"].toString();
        const bool known = std::any_of(w.streams.begin(), w.streams.end(), [&](const StreamConfig &x) { return x.id == s.id; });
        if (s.id.isEmpty() || known)
            s.id = StreamConfig::newId();
        if (s.url.isEmpty())
            continue;
        s.name = o["name"].toString();
        s.program = std::max(o["program"].toInt(), 0);
        s.audioTrack = std::max(o["audioTrack"].toInt(), 0);
        s.enabled = o["enabled"].toBool(true);
        s.loop = o["loop"].toBool(true);
        s.options = o["options"].toString();
        s.ownRules = o.contains(QLatin1String("alarms"));
        s.rules = rulesFromJson(o["alarms"].toObject());
        w.streams.append(s);
    }
    const QJsonArray wallList = json["walls"].toArray();
    for (const QJsonValue &v : wallList) {
        const QJsonObject o = v.toObject();
        WallConfig wall;
        wall.layout = Layout::fromJson(o["layout"].toObject());
        const QJsonArray slotList = o["slots"].toArray();
        for (const QJsonValue &slot : slotList)
            wall.places.append(slot.toString());
        wall.page = std::max(o["page"].toInt(), 0);
        wall.cycleSeconds = std::clamp(o["cycleSeconds"].toInt(), 0, 3600);
        if (const QJsonArray g = o["geometry"].toArray(); g.size() == 4)
            wall.geometry = QRect(g[0].toInt(), g[1].toInt(), g[2].toInt(), g[3].toInt());
        wall.fullScreen = o["fullScreen"].toBool();
        w.walls.append(wall);
    }
    if (w.walls.isEmpty())
        w.walls.append(WallConfig{});
    const QJsonObject d = json["display"].toObject();
    const DisplaySettings standard;
    w.display = {d["names"].toBool(standard.names), d["info"].toBool(standard.info), d["meters"].toBool(standard.meters),
                 d["allTracks"].toBool(standard.allTracks), d["alarms"].toBool(standard.alarms), d["subtitles"].toBool(standard.subtitles),
                 d["guide"].toBool(standard.guide), d["safeArea"].toBool(standard.safeArea), d["stretch"].toBool(standard.stretch),
                 d["soundFollowsZoom"].toBool(standard.soundFollowsZoom)};
    const QJsonObject c = json["decoding"].toObject();
    w.decoding = {std::clamp(c["mode"].toInt(), 0, 2), c["hardware"].toBool(), c["deinterlace"].toBool(true),
                  std::clamp(c["latencyMs"].toInt(500), 100, 10000)};
    w.rules = rulesFromJson(json["alarms"].toObject());
    workspace = std::move(w);
    return true;
}

bool Workspace::save(const QString &path, QString &error) const
{
    QSaveFile file(path); // the old file stays when something goes wrong
    if (!file.open(QIODevice::WriteOnly) || file.write(toJson()) < 0 || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

bool Workspace::load(const QString &path, Workspace &workspace, QString &error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return false;
    }
    return fromJson(file.readAll(), workspace, error);
}

bool Workspace::isHls(const QString &text)
{
    return text.contains(QLatin1String("#EXT-X-"));
}

QList<StreamConfig> Workspace::parsePlaylist(const QString &text, const QString &baseDirectory)
{
    QList<StreamConfig> streams;
    QString name;
    QStringList options;
    static const QRegularExpression lineEnd(QStringLiteral("[\r\n]+"));
    const QStringList lines = text.split(lineEnd, Qt::SkipEmptyParts);
    for (QString line : lines) {
        line = line.trimmed();
        if (line.startsWith(QChar(0xFEFF)))
            line.remove(0, 1);
        if (line.startsWith(QLatin1String("#EXTINF:"), Qt::CaseInsensitive)) {
            // #EXTINF:-1 tvg-id="x" group-title="a, b",Name: the comma after the last quoted value
            bool quoted = false;
            for (qsizetype i = 0; i < line.size(); ++i) {
                if (line[i] == QLatin1Char('"'))
                    quoted = !quoted;
                else if (line[i] == QLatin1Char(',') && !quoted) {
                    name = line.mid(i + 1).trimmed();
                    break;
                }
            }
        } else if (line.startsWith(QLatin1String("#EXTVLCOPT:"), Qt::CaseInsensitive)) {
            const QString option = line.mid(11);
            const QString value = option.section(QLatin1Char('='), 1);
            if (option.startsWith(QLatin1String("http-user-agent=")) && !value.contains(QLatin1Char(' ')))
                options.append(QStringLiteral("user_agent=") + value);
            else if (option.startsWith(QLatin1String("http-referrer=")) && !value.contains(QLatin1Char(' ')))
                options.append(QStringLiteral("referer=") + value);
        } else if (!line.isEmpty() && !line.startsWith(QLatin1Char('#'))) {
            StreamConfig s;
            s.id = StreamConfig::newId();
            s.name = name;
            s.options = options.join(QLatin1Char(' '));
            // "udp://...", "lavfi:...", but not "C:\\..."
            static const QRegularExpression scheme(QStringLiteral("^[A-Za-z][A-Za-z0-9+._]{2,}:"));
            const bool address = line.contains(scheme);
            s.url = address || baseDirectory.isEmpty() || QFileInfo(line).isAbsolute() ? line : QDir(baseDirectory).filePath(line);
            streams.append(s);
            name.clear();
            options.clear();
        }
    }
    return streams;
}
