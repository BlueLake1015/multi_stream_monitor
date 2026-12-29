#include "EventLog.h"

#include "Theme.h"

#include <QBrush>
#include <QDir>
#include <QSaveFile>

static constexpr int kMost = 5000;
static const char kCsvHeader[] = "time,stream,severity,event,alarm,text,seconds\r\n";

EventLog::EventLog(QObject *parent) : QAbstractTableModel(parent) {}

void EventLog::setDirectory(const QString &directory)
{
    directory_ = directory;
    file_.close();
    day_ = {};
}

QString EventLog::textOf(const LogEvent &event)
{
    return event.kind == LogEvent::Kind::Cleared ? QStringLiteral("Ended: ") + event.text : event.text;
}

QByteArray EventLog::csvLine(const LogEvent &event)
{
    const auto quoted = [](QString text) {
        // Spreadsheets run what starts like a formula, and names come from the streams
        if (!text.isEmpty() && QStringLiteral("=+-@").contains(text[0]))
            text.prepend(QLatin1Char('\''));
        return QLatin1Char('"') + text.replace(QLatin1Char('"'), QLatin1String("\"\"")).replace(QLatin1Char('\n'), QLatin1Char(' ')) + QLatin1Char('"');
    };
    static const char *kinds[] = {"raised", "cleared", "note"};
    return (event.time.toString(Qt::ISODateWithMs) + QLatin1Char(',') + quoted(event.stream) + QLatin1Char(',') +
            Theme::severityName(event.severity) + QLatin1Char(',') + QLatin1String(kinds[int(event.kind)]) + QLatin1Char(',') + event.alarm +
            QLatin1Char(',') + quoted(event.text) + QLatin1Char(',') +
            (event.kind == LogEvent::Kind::Cleared ? QString::number(event.seconds, 'f', 1) : QString()) + QLatin1String("\r\n")).toUtf8();
}

void EventLog::append(const LogEvent &event)
{
    beginInsertRows({}, 0, 0);
    events_.push_front(event);
    endInsertRows();
    if (int(events_.size()) > kMost) {
        beginRemoveRows({}, kMost, kMost);
        events_.pop_back();
        endRemoveRows();
    }
    if (directory_.isEmpty())
        return;
    if (const QDate day = event.time.date(); day != day_ || !file_.isOpen()) {
        file_.close();
        day_ = day;
        QDir().mkpath(directory_);
        file_.setFileName(QDir(directory_).filePath(QStringLiteral("events-%1.csv").arg(day.toString(Qt::ISODate))));
        if (!file_.open(QIODevice::Append))
            return;
        if (!file_.size())
            file_.write(kCsvHeader);
    }
    file_.write(csvLine(event));
    file_.flush();
}

void EventLog::clear()
{
    beginResetModel();
    events_.clear();
    endResetModel();
}

bool EventLog::exportTo(const QString &path, QString &error) const
{
    QSaveFile file(path);
    bool ok = file.open(QIODevice::WriteOnly) && file.write(kCsvHeader) > 0;
    for (auto it = events_.rbegin(); ok && it != events_.rend(); ++it)
        ok = file.write(csvLine(*it)) > 0;
    ok = ok && file.commit();
    if (!ok)
        error = file.errorString();
    return ok;
}

int EventLog::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : int(events_.size()); }
int EventLog::columnCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : Columns; }

QVariant EventLog::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= int(events_.size()))
        return {};
    const LogEvent &e = events_[size_t(index.row())];
    if (role == Qt::DisplayRole || role == Qt::ToolTipRole) {
        switch (index.column()) {
        case Time: return e.time.toString(role == Qt::ToolTipRole ? QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz") : QStringLiteral("MM-dd HH:mm:ss"));
        case StreamName: return e.stream;
        case SeverityName: return e.kind == LogEvent::Kind::Cleared ? QStringLiteral("OK") : Theme::severityName(e.severity);
        case Text: return textOf(e);
        case Duration: return e.kind == LogEvent::Kind::Cleared ? formatSeconds(e.seconds) : QString();
        }
    }
    if (role == Qt::DecorationRole && index.column() == SeverityName) {
        const QColor color = e.kind == LogEvent::Kind::Cleared ? Theme::good : Theme::severityColor(e.severity);
        return color;
    }
    if (role == Qt::ForegroundRole && e.kind == LogEvent::Kind::Cleared)
        return QBrush(Theme::dim);
    return {};
}

QVariant EventLog::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    static const char *names[] = {"Time", "Stream", "Severity", "Event", "Duration"};
    return QLatin1String(names[section]);
}
