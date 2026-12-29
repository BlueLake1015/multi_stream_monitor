#pragma once

#include "Monitor.h"

#include <QTabWidget>
#include <QWidget>

class HistoryPlot;
class QLabel;
class QTreeWidget;

// Everything that is measured of the selected stream
class DetailsPanel : public QWidget {
    Q_OBJECT

public:
    explicit DetailsPanel(Monitor *monitor, QWidget *parent = nullptr);
    void show(const QString &id);

private:
    void update();
    void updateOverview(const Stream *s);
    void updateAudio(const Stream *s);
    void updatePids(const Stream *s);
    void updateChecks(const Stream *s);

    Monitor *monitor_;
    QString id_;
    int ticks_ = 0;
    QLabel *title_, *overview_;
    HistoryPlot *rate_, *loudness_, *errors_;
    QTabWidget *tabs_;
    QTreeWidget *audio_, *pids_, *checks_;
};
