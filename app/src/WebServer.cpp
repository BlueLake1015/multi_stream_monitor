#include "WebServer.h"

#include "Theme.h"

#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

static const char kPage[] = R"(<!doctype html><html lang="en"><meta charset="utf-8"><title>Multi Stream Monitor</title>
<meta name="viewport" content="width=device-width">
<style>
body{margin:0;background:#1b1d21;color:#d6d9de;font:14px system-ui,sans-serif}
img{display:block;width:100%;background:#000}
table{border-collapse:collapse;width:100%}
td,th{padding:6px 12px;text-align:left;border-bottom:1px solid #2c3036}
th{color:#8d939d;font-weight:normal}
.dot{display:inline-block;width:10px;height:10px;border-radius:5px;margin-right:8px;background:#8d939d}
.good{background:#0aac23}.warning{background:#fbb315}.error{background:#f18a59}.critical{background:#dc3c3d}
</style>
<img id="wall" alt="Video wall">
<table><thead><tr><th>Stream<th>State<th>Format<th>Bit rate<th>Loudness</thead><tbody id="rows"></tbody></table>
<script>
const wall=document.getElementById('wall'),rows=document.getElementById('rows');
function picture(){const next=new Image();next.onload=()=>{wall.src=next.src;setTimeout(picture,1000)};
next.onerror=()=>setTimeout(picture,5000);next.src='wall.jpg?t='+Date.now()+location.search.replace('?','&')}
async function status(){try{const s=await(await fetch('api/status')).json();rows.replaceChildren(...s.streams.map(x=>{
const tr=document.createElement('tr'),dot=document.createElement('span');dot.className='dot '+x.health;
for(const t of[x.name,x.state,x.format,x.kbps?(x.kbps/1000).toFixed(1)+' Mbit/s':'',x.audio.length&&x.audio[0].momentary>-70?x.audio[0].momentary.toFixed(1)+' LUFS':'']){
const td=document.createElement('td');td.textContent=t;tr.append(td)}tr.firstChild.prepend(dot);return tr}))}catch{}setTimeout(status,1000)}
picture();status();
</script></html>)";

WebServer::WebServer(Monitor *monitor, std::function<QImage(int)> grabWall, QObject *parent)
    : QObject(parent), monitor_(monitor), grabWall_(std::move(grabWall))
{
    connect(&server_, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket *socket = server_.nextPendingConnection()) {
            auto received = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(10000, socket, [socket] { socket->abort(); }); // slow or silent clients
            connect(socket, &QTcpSocket::readyRead, this, [this, socket, received] {
                *received += socket->readAll();
                if (received->size() > 16384) {
                    socket->abort();
                } else if (received->contains("\r\n\r\n")) {
                    disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
                    answer(socket, *received);
                }
            });
        }
    });
}

QString WebServer::setSettings(const AppSettings::Web &settings)
{
    settings_ = settings;
    server_.close();
    if (!settings.enabled)
        return {};
    return server_.listen(settings.everywhere ? QHostAddress::Any : QHostAddress::LocalHost, quint16(settings.port)) ? QString()
                                                                                                                     : server_.errorString();
}

QByteArray WebServer::statusJson(const Monitor &monitor)
{
    static const char *healthNames[] = {"off", "connecting", "good", "warning", "error", "critical"};
    const msm::Micros now = msm::nowUs();
    QJsonArray streams;
    for (const auto &s : monitor.streams()) {
        QJsonArray alarms;
        for (const msm::AlarmType type : s->alarms.active()) {
            const auto &a = s->alarms.state(type);
            const auto &info = msm::alarmInfo(type);
            alarms.append(QJsonObject{{"id", info.id}, {"title", info.title}, {"severity", Theme::severityName(a.severity).toLower()},
                                      {"seconds", double(now - a.since) / msm::Second}, {"detail", QString::fromStdString(a.detail)},
                                      {"acknowledged", a.acknowledged}});
        }
        QJsonArray audio;
        for (const msm::AudioTrackStats &a : s->stats.audio)
            audio.append(QJsonObject{{"codec", QString::fromStdString(a.codec)}, {"language", QString::fromStdString(a.language)},
                                     {"layout", QString::fromStdString(a.layout)}, {"sampleRate", a.sampleRate}, {"kbps", a.kbps},
                                     {"momentary", double(a.levels.momentary)}, {"shortTerm", double(a.levels.shortTerm)},
                                     {"integrated", double(a.levels.integrated)}});
        QJsonObject o{{"id", s->config.id}, {"name", s->title()}, {"health", healthNames[int(s->health())]}, {"state", s->healthText()},
                      {"format", s->formatText()}, {"width", s->stats.width}, {"height", s->stats.height}, {"fps", s->stats.fps},
                      {"kbps", s->stats.totalKbps}, {"videoKbps", s->stats.videoKbps}, {"pictures", double(s->stats.pictures)},
                      {"droppedPictures", double(s->stats.droppedPictures)}, {"videoErrors", double(s->stats.videoErrors)},
                      {"rtpLost", double(s->status.rtpLost)}, {"reconnects", s->status.reconnects}, {"audio", audio}, {"alarms", alarms}};
        if (s->ts) {
            QJsonObject checks;
            for (int i = 0; i < msm::kTsChecks; ++i)
                checks[QLatin1String(msm::tsCheckName(msm::TsCheck(i)))] = double(s->ts->checks[size_t(i)].count);
            o["tr101290"] = checks;
        }
        streams.append(o);
    }
    return QJsonDocument(QJsonObject{{"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}, {"streams", streams}}).toJson();
}

void WebServer::answer(QTcpSocket *socket, const QByteArray &request)
{
    const auto send = [&](const char *status, const char *type, const QByteArray &body, const QByteArray &more = {}) {
        socket->write(QByteArray("HTTP/1.1 ") + status + "\r\nContent-Type: " + type + "\r\nContent-Length: " + QByteArray::number(body.size()) +
                      "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n" + more + "\r\n" + body);
        socket->disconnectFromHost();
    };
    const QList<QByteArray> lines = request.split('\n');
    const QList<QByteArray> first = lines[0].trimmed().split(' ');
    if (first.size() < 3 || first[0] != "GET")
        return send("405 Method Not Allowed", "text/plain", "Only GET\n");
    if (!settings_.password.isEmpty()) {
        const QByteArray expected = ("monitor:" + settings_.password.toUtf8()).toBase64();
        bool allowed = false;
        for (const QByteArray &line : lines) {
            const QByteArray value = line.mid(line.indexOf(':') + 1).trimmed();
            if (line.toLower().startsWith("authorization:") && value.toLower().startsWith("basic "))
                allowed = value.mid(6).trimmed() == expected;
        }
        if (!allowed)
            return send("401 Unauthorized", "text/plain", "Password required\n", "WWW-Authenticate: Basic realm=\"Multi Stream Monitor\"\r\n");
    }
    const QUrl url = QUrl::fromEncoded(first[1]);
    if (url.path() == QLatin1String("/")) {
        send("200 OK", "text/html; charset=utf-8", kPage);
    } else if (url.path() == QLatin1String("/api/status")) {
        send("200 OK", "application/json", statusJson(*monitor_));
    } else if (url.path() == QLatin1String("/wall.jpg")) {
        const int wall = QUrlQuery(url).queryItemValue(QStringLiteral("wall")).toInt();
        auto &[time, jpeg] = pictures_[wall >= 0 && wall < 16 ? wall : 0];
        if (jpeg.isEmpty() || msm::nowUs() - time > 900 * msm::Milli) {
            jpeg.clear();
            QBuffer buffer(&jpeg);
            buffer.open(QIODevice::WriteOnly);
            const QImage image = grabWall_(wall);
            if (image.isNull())
                return send("404 Not Found", "text/plain", "No such wall\n");
            image.save(&buffer, "JPEG", 80);
            time = msm::nowUs();
        }
        send("200 OK", "image/jpeg", jpeg);
    } else {
        send("404 Not Found", "text/plain", "Not found\n");
    }
}
