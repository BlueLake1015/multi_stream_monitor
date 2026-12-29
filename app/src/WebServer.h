#pragma once

#include "AppSettings.h"
#include "Monitor.h"

#include <QTcpServer>

#include <functional>

// A read-only view for browsers and scripts:
//   /              page with the wall and the alarms
//   /wall.jpg      picture of the wall, ?wall=1 for the second one
//   /api/status    all measurements as JSON
class WebServer : public QObject {
    Q_OBJECT

public:
    WebServer(Monitor *monitor, std::function<QImage(int)> grabWall, QObject *parent = nullptr);

    // Returns an error text, empty: fine
    QString setSettings(const AppSettings::Web &settings);
    quint16 port() const { return server_.serverPort(); }

    static QByteArray statusJson(const Monitor &monitor);

private:
    void answer(QTcpSocket *socket, const QByteArray &request);

    Monitor *monitor_;
    std::function<QImage(int)> grabWall_;
    AppSettings::Web settings_;
    QTcpServer server_;
    QHash<int, std::pair<msm::Micros, QByteArray>> pictures_; // so that many viewers cost no more than one
};
