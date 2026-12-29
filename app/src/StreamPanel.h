#pragma once

#include "Monitor.h"

#include <QLineEdit>
#include <QTreeWidget>

// All streams of the workspace with their state. They can be dragged to a wall.
class StreamPanel : public QWidget {
    Q_OBJECT

public:
    explicit StreamPanel(Monitor *monitor, QWidget *parent = nullptr);

    QStringList selected() const; // ids
    void select(const QString &id);

signals:
    void selectionChanged(const QString &id); // by the user
    void activated(const QString &id);        // double click
    void menuRequested(const QPoint &position);

private:
    void rebuild();
    void update();
    void applyFilter();

    class List;
    Monitor *monitor_;
    QLineEdit *filter_;
    List *list_;
    int ticks_ = 0;
    bool quiet_ = false;
};
