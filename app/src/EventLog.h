#pragma once

#include "Monitor.h"

#include <QAbstractTableModel>
#include <QFile>

#include <deque>

// The latest events as a table, newest first. All events also go to a CSV file per day.
class EventLog : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column { Time, StreamName, SeverityName, Text, Duration, Columns };

    explicit EventLog(QObject *parent = nullptr);

    void setDirectory(const QString &directory); // empty: no files
    void append(const LogEvent &event);
    void clear();
    const LogEvent &at(int row) const { return events_[size_t(row)]; }
    bool exportTo(const QString &path, QString &error) const;

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    static QString textOf(const LogEvent &event);
    static QByteArray csvLine(const LogEvent &event);

private:
    std::deque<LogEvent> events_;
    QString directory_;
    QFile file_;
    QDate day_;
};
