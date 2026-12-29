#include "Layout.h"

#include <QJsonArray>

#include <algorithm>

static constexpr int kMost = 12; // columns and rows

Layout Layout::grid(int columns, int rows)
{
    Layout l;
    l.columns = std::clamp(columns, 1, kMost);
    l.rows = std::clamp(rows, 1, kMost);
    for (int y = 0; y < l.rows; ++y)
        for (int x = 0; x < l.columns; ++x)
            l.cells.append(QRect(x, y, 1, 1));
    l.name = QStringLiteral("%1 × %2").arg(l.columns).arg(l.rows);
    return l;
}

Layout Layout::forCount(int count)
{
    int columns = 1, rows = 1;
    while (columns * rows < count && (columns < kMost || rows < kMost))
        columns <= rows ? ++columns : ++rows;
    return grid(columns, rows);
}

QList<Layout> Layout::presets()
{
    QList<Layout> all;
    for (const QSize s : {QSize(1, 1), QSize(2, 1), QSize(2, 2), QSize(3, 2), QSize(3, 3), QSize(4, 3), QSize(4, 4), QSize(5, 4),
                          QSize(5, 5), QSize(6, 5), QSize(6, 6), QSize(7, 7), QSize(8, 8), QSize(10, 10)})
        all.append(grid(s.width(), s.height()));
    const auto with = [&](int size, std::initializer_list<QRect> large, const QString &name) {
        Layout l = grid(size, size);
        for (const QRect &r : large)
            l.merge(r);
        l.name = name;
        all.append(l);
    };
    with(3, {QRect(0, 0, 2, 2)}, QStringLiteral("1 + 5"));
    with(4, {QRect(0, 0, 3, 3)}, QStringLiteral("1 + 7"));
    with(5, {QRect(0, 0, 4, 4)}, QStringLiteral("1 + 9"));
    with(4, {QRect(1, 1, 2, 2)}, QStringLiteral("1 + 12"));
    with(4, {QRect(0, 0, 2, 2), QRect(2, 0, 2, 2)}, QStringLiteral("2 + 8"));
    with(6, {QRect(0, 0, 3, 3), QRect(3, 0, 3, 3)}, QStringLiteral("2 + 18"));
    with(6, {QRect(0, 0, 2, 2), QRect(2, 0, 2, 2), QRect(4, 0, 2, 2)}, QStringLiteral("3 + 24"));
    with(6, {QRect(1, 1, 2, 2), QRect(3, 1, 2, 2), QRect(1, 3, 2, 2), QRect(3, 3, 2, 2)}, QStringLiteral("4 + 20"));
    return all;
}

void Layout::sort()
{
    std::sort(cells.begin(), cells.end(), [](const QRect &a, const QRect &b) { return a.y() != b.y() ? a.y() < b.y() : a.x() < b.x(); });
}

void Layout::merge(const QRect &area)
{
    QRect whole = area & QRect(0, 0, columns, rows);
    if (whole.isEmpty())
        return;
    // Cells that are partly inside make the area larger, which can touch further ones
    for (bool grown = true; grown;) {
        grown = false;
        for (const QRect &c : std::as_const(cells))
            if (c.intersects(whole) && !whole.contains(c)) {
                whole |= c;
                grown = true;
            }
    }
    cells.removeIf([&](const QRect &c) { return whole.contains(c); });
    cells.append(whole);
    sort();
    name.clear();
}

void Layout::split(int cell)
{
    if (cell < 0 || cell >= cells.size())
        return;
    const QRect r = cells.takeAt(cell);
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x)
            cells.append(QRect(x, y, 1, 1));
    sort();
    name.clear();
}

int Layout::cellAt(const QPoint &position) const
{
    for (int i = 0; i < cells.size(); ++i)
        if (cells[i].contains(position))
            return i;
    return -1;
}

QRect Layout::place(int cell, const QRect &area, int gap) const
{
    const QRect &c = cells[cell];
    const auto x = [&](int column) { return area.left() + column * (area.width() + gap) / columns; };
    const auto y = [&](int row) { return area.top() + row * (area.height() + gap) / rows; };
    return QRect(QPoint(x(c.x()), y(c.y())), QPoint(x(c.x() + c.width()) - gap - 1, y(c.y() + c.height()) - gap - 1));
}

QJsonObject Layout::toJson() const
{
    QJsonArray joined;
    for (const QRect &c : cells)
        if (c.size() != QSize(1, 1))
            joined.append(QJsonArray{c.x(), c.y(), c.width(), c.height()});
    QJsonObject json{{QStringLiteral("columns"), columns}, {QStringLiteral("rows"), rows}};
    if (!joined.isEmpty())
        json[QStringLiteral("joined")] = joined;
    return json;
}

Layout Layout::fromJson(const QJsonObject &json)
{
    const int columns = json[QStringLiteral("columns")].toInt(), rows = json[QStringLiteral("rows")].toInt();
    if (columns < 1 || columns > kMost || rows < 1 || rows > kMost)
        return grid(2, 2);
    Layout l = grid(columns, rows);
    const QJsonArray joined = json[QStringLiteral("joined")].toArray();
    for (const QJsonValue &v : joined) {
        const QJsonArray a = v.toArray();
        l.merge(QRect(a.at(0).toInt(), a.at(1).toInt(), a.at(2).toInt(), a.at(3).toInt()));
    }
    for (const Layout &known : presets())
        if (known == l)
            l.name = known.name;
    return l;
}
