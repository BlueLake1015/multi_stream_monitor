#include "ServiceFinder.h"

#include <algorithm>

ServiceFinder::ServiceFinder(const QString &url, const QString &options, QObject *parent)
    : QObject(parent), source_(std::make_unique<msm::Source>(msm::SourceOptions{url.toStdString(), false, options.toStdString(), false}, nullptr)),
      started_(msm::nowUs())
{
    connect(&timer_, &QTimer::timeout, this, &ServiceFinder::look);
    timer_.start(100);
}

void ServiceFinder::look()
{
    const msm::Micros now = msm::nowUs();
    const msm::SourceStatus status = source_->status();
    const auto services = source_->programs();
    if (services.size() != known_) {
        known_ = services.size();
        found_ = now;
    }
    const bool named = std::all_of(services.begin(), services.end(), [](const auto &s) { return !s.name.empty() && !s.description.empty(); });
    const bool complete = known_ && (named ? now - found_ > 500 * msm::Milli : now - found_ > 4 * msm::Second); // the SDT comes every two seconds
    const bool ended = status.state == msm::SourceStatus::State::Ended; // files are read without waiting
    const bool single = !status.transportStream && (ended || status.state == msm::SourceStatus::State::Running);
    const bool failed = status.state == msm::SourceStatus::State::Failed;
    if (!complete && !single && !failed && now - started_ < 12 * msm::Second)
        return;
    timer_.stop();
    emit finished(services, known_ || single ? QString() : status.error.empty() ? tr("No data") : QString::fromStdString(status.error));
    deleteLater();
}
