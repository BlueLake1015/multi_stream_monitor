#pragma once

#include "Source.h"

#include <QObject>
#include <QTimer>

#include <memory>
#include <vector>

// Looks which services an address has, without showing anything
class ServiceFinder : public QObject {
    Q_OBJECT

public:
    ServiceFinder(const QString &url, const QString &options, QObject *parent);

signals:
    // Without services it is a single stream. An error text means that nothing was received.
    void finished(const std::vector<msm::ProgramInfo> &services, const QString &error);

private:
    void look();

    std::unique_ptr<msm::Source> source_;
    msm::Micros started_, found_ = 0;
    size_t known_ = 0;
    QTimer timer_;
};
