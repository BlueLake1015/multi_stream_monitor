#pragma once

#include <QJsonObject>
#include <QList>
#include <QRect>
#include <QString>

// How a wall is divided: a grid whose cells can be joined to larger ones
struct Layout {
    QString name; // empty: made by the user
    int columns = 1, rows = 1;
    QList<QRect> cells; // in units of the grid, without overlaps, sorted from top left to bottom right

    static Layout grid(int columns, int rows);
    static QList<Layout> presets();
    // The smallest square-like grid for a number of tiles
    static Layout forCount(int count);

    // Joins all cells that touch the area to one, or divides a joined cell again
    void merge(const QRect &area);
    void split(int cell);
    int cellAt(const QPoint &position) const;

    // In pixels, with a gap between the tiles
    QRect place(int cell, const QRect &area, int gap) const;

    QJsonObject toJson() const;
    static Layout fromJson(const QJsonObject &json); // 2 x 2 when it is not valid
    bool operator==(const Layout &other) const { return columns == other.columns && rows == other.rows && cells == other.cells; }

private:
    void sort();
};
