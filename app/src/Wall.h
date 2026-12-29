#pragma once

#include "Monitor.h"

#include <QTimer>
#include <QWidget>

#include <array>

class Wall;

// One place of a wall: a stream with its overlays, a clock, the alarm view or nothing
class Tile : public QWidget {
    Q_OBJECT

public:
    explicit Tile(Wall *wall);
    ~Tile() override;

    void setPlace(int index, const QString &content);
    int index() const { return index_; }
    const QString &content() const { return content_; }
    // The stream that is visible right now, null: none
    const Stream *stream() const;
    // Called often; paints again when something has changed
    void refresh(msm::Micros now);
    void updateView();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void paintStream(QPainter &p, const Stream &s);
    void paintClock(QPainter &p);
    void paintEmpty(QPainter &p, const QString &text);
    QRect paintPicture(QPainter &p, const Stream &s, bool alive);
    void paintMeters(QPainter &p, const Stream &s, const QRect &area);
    void paintSubtitle(QPainter &p, const Stream &s, const QRect &picture, int size);

    Wall *wall_;
    int index_ = 0;
    QString content_;
    QString viewed_; // the stream whose size is registered with the monitor
    QString urgent_; // of the alarm view
    uint64_t serial_ = 0;
    msm::Micros painted_ = 0;
    std::array<float, msm::kMeterChannels * 8> levels_{};
    QPoint pressed_;
    bool dropTarget_ = false;
};

// A video wall: tiles in a layout, on one or more pages. One tile can be enlarged to the
// whole wall.
class Wall : public QWidget {
    Q_OBJECT

public:
    Wall(Monitor *monitor, const DisplaySettings *display, QWidget *parent = nullptr);
    ~Wall() override;

    void setConfig(const WallConfig &config);
    const WallConfig &config() const { return config_; }
    WallConfig &config() { return config_; } // for the window's position

    void setLayout(const Layout &layout);
    int pages() const;
    void setPage(int page); // wraps around
    void setCycle(int seconds);

    QString place(int index) const; // counted over all pages
    void setPlace(int index, const QString &content);
    void swapPlaces(int a, int b);
    void add(const QString &content); // to the first empty place
    void removeContent(const QString &content);
    void removeUnknown(); // streams that do not exist any more
    void fill();          // one place for every stream, in the order of the list

    int selected() const { return selected_; }
    void select(int index);
    void moveSelection(int dx, int dy);
    QString selectedStream() const; // id, empty: none
    void zoom(int index); // -1: back to all tiles
    int zoomed() const { return zoomed_; }

    Monitor *monitor() const { return monitor_; }
    const DisplaySettings &display() const { return *display_; }
    void updateViews(); // after a change of the display settings

signals:
    void selectionChanged();
    void changed(); // pages, layout, places, zoom: what menus show
    void menuRequested(int index, const QPoint &position);
    void filesDropped(const QStringList &addresses, int index);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    friend class Tile;
    void arrange();
    void refresh();
    void setZoomSound();

    Monitor *monitor_;
    const DisplaySettings *display_;
    WallConfig config_;
    QList<Tile *> tiles_;
    int selected_ = 0;
    int zoomed_ = -1;
    QString soundBefore_;
    bool soundChanged_ = false;
    QTimer refresh_, cycle_;
};

inline const char *const kStreamMime = "application/x-msm-streams"; // ids, one per line
