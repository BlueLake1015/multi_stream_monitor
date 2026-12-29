#include "Wall.h"

#include "AudioOutput.h"
#include "Theme.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDrag>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTime>
#include <QUrl>

#include <algorithm>
#include <cmath>

using msm::Micros;

static const char *const kPlaceMime = "application/x-msm-place"; // address of the wall and index

// ---- Tile -------------------------------------------------------------------------------

Tile::Tile(Wall *wall) : QWidget(wall), wall_(wall)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAcceptDrops(true);
    levels_.fill(msm::kSilenceDb);
}

Tile::~Tile()
{
    wall_->monitor_->dropViewer(this);
}

void Tile::setPlace(int index, const QString &content)
{
    index_ = index;
    if (content_ != content) {
        content_ = content;
        urgent_.clear();
        serial_ = 0;
        levels_.fill(msm::kSilenceDb);
    }
    updateView();
    update();
}

const Stream *Tile::stream() const
{
    if (content_.isEmpty() || content_ == Slot::clock)
        return nullptr;
    return wall_->monitor_->stream(content_ == Slot::alarms ? urgent_ : content_);
}

void Tile::updateView()
{
    const Stream *s = isVisible() ? stream() : nullptr;
    const QString id = s ? s->config.id : QString();
    if (id != viewed_) {
        wall_->monitor_->dropViewer(this);
        viewed_ = id;
    }
    if (s)
        wall_->monitor_->setView(this, id, size() * devicePixelRatioF(), wall_->display().stretch);
}

void Tile::resizeEvent(QResizeEvent *) { updateView(); }
void Tile::showEvent(QShowEvent *) { updateView(); }
void Tile::hideEvent(QHideEvent *) { updateView(); }

void Tile::refresh(Micros now)
{
    if (content_ == Slot::alarms) {
        const Stream *urgent = wall_->monitor_->mostUrgent();
        if (const QString id = urgent ? urgent->config.id : QString(); id != urgent_) {
            urgent_ = id;
            serial_ = 0;
            updateView();
            painted_ = 0;
        }
    }
    const Stream *s = stream();
    const uint64_t serial = s && s->channel ? s->channel->pictureSerial() : 0;
    if (serial != serial_ || now - painted_ >= (s ? 100 : 250) * msm::Milli) {
        serial_ = serial;
        painted_ = now;
        update();
    }
}

void Tile::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    if (content_ == Slot::clock)
        paintClock(p);
    else if (const Stream *s = stream())
        paintStream(p, *s);
    else
        paintEmpty(p, content_ == Slot::alarms ? QStringLiteral("No alarms") : QString());

    if (dropTarget_ || (wall_->selected_ == index_ && wall_->zoomed_ < 0)) {
        p.setPen(QPen(Theme::accent, dropTarget_ ? 4 : 1));
        p.setBrush(Qt::NoBrush);
        const int inset = dropTarget_ ? 2 : 0;
        p.drawRect(rect().adjusted(inset, inset, -inset - 1, -inset - 1));
    }
}

void Tile::paintEmpty(QPainter &p, const QString &text)
{
    p.fillRect(rect(), QColor(0x10, 0x11, 0x14));
    const int size = std::clamp(height() / 5, 14, 40);
    const QRect box(rect().center() - QPoint(size / 2, size / 2), QSize(size, size));
    Theme::drawGlyph(p, text.isEmpty() ? Theme::Glyph::Add : Theme::Glyph::Check, box, text.isEmpty() ? QColor(0x34, 0x38, 0x40) : Theme::good);
    if (!text.isEmpty()) {
        p.setPen(Theme::dim);
        p.drawText(QRect(0, box.bottom() + 6, width(), 30), Qt::AlignHCenter | Qt::AlignTop, text);
    }
}

void Tile::paintClock(QPainter &p)
{
    p.fillRect(rect(), QColor(0x10, 0x11, 0x14));
    const QDateTime now = QDateTime::currentDateTime();
    QFont font = p.font();
    font.setPixelSize(std::max(12, std::min(height() / 3, width() / 6)));
    font.setBold(true);
    p.setFont(font);
    p.setPen(Theme::text);
    const QRect upper(0, 0, width(), height() * 6 / 10);
    p.drawText(upper, Qt::AlignHCenter | Qt::AlignBottom, now.toString(QStringLiteral("HH:mm:ss")));
    font.setPixelSize(std::max(9, font.pixelSize() / 3));
    font.setBold(false);
    p.setFont(font);
    p.setPen(Theme::dim);
    p.drawText(QRect(0, upper.bottom() + 4, width(), height()), Qt::AlignHCenter | Qt::AlignTop,
               now.date().toString(QStringLiteral("dddd, yyyy-MM-dd")) + QStringLiteral("\nUTC ") + now.toUTC().toString(QStringLiteral("HH:mm")));
}

QRect Tile::paintPicture(QPainter &p, const Stream &s, bool alive)
{
    const auto picture = s.channel ? s.channel->picture() : nullptr;
    if (!picture)
        return rect();
    QSizeF size = QSizeF(picture->width, picture->height) / devicePixelRatioF();
    // The picture has the right size except shortly after a change, or when the stream is also
    // shown somewhere else in another size
    const bool wrong = wall_->display().stretch ? size != QSizeF(this->size())
                                                : size.width() > width() + 1 || size.height() > height() + 1 ||
                                                      (size.width() < width() - 2 && size.height() < height() - 2);
    if (wrong)
        size = wall_->display().stretch ? QSizeF(this->size()) : size.scaled(this->size(), Qt::KeepAspectRatio);
    const QRect target(QPoint(int(std::lround((width() - size.width()) / 2)), int(std::lround((height() - size.height()) / 2))),
                       QSize(int(std::ceil(size.width())), int(std::ceil(size.height()))));
    QImage image = toImage(picture);
    if (wrong) {
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(target, image);
    } else {
        image.setDevicePixelRatio(devicePixelRatioF());
        p.drawImage(target.topLeft(), image);
    }
    if (!alive)
        p.fillRect(target, QColor(0, 0, 0, 170));
    return target;
}

// Peaks from -60 to 0 dBFS, the marks of EBU R 68: -18 dBFS alignment, -9 dBFS permitted maximum
void Tile::paintMeters(QPainter &p, const Stream &s, const QRect &area)
{
    const auto &tracks = s.stats.audio;
    if (tracks.empty() || area.height() < 24)
        return;
    const size_t main = std::min(size_t(std::max(s.stats.listenTrack, 0)), tracks.size() - 1);
    std::vector<size_t> shown{main};
    if (wall_->display().allTracks)
        for (size_t i = 0; i < tracks.size() && shown.size() < 8; ++i)
            if (i != main)
                shown.push_back(i);
    const int bar = std::clamp(width() / 100, 3, 9);
    const int segment = std::clamp(area.height() / 45, 2, 5);
    const auto y = [&](float db) { return area.bottom() - int(std::clamp((db + 60) / 60, 0.0f, 1.0f) * float(area.height())); };
    int x = area.right() - bar;
    size_t slot = 0;
    for (const size_t index : shown) {
        const msm::AudioLevels &levels = tracks[index].levels;
        const int channels = std::max(levels.channels, 1);
        const QRect back(x - (channels - 1) * (bar + 1) - 1, area.top() - 1, channels * (bar + 1) + 1, area.height() + 2);
        p.fillRect(back, QColor(0, 0, 0, 150));
        for (int c = channels - 1; c >= 0; --c, x -= bar + 1) {
            if (!levels.channels)
                continue;
            const float target = levels.peak[size_t(c)];
            float &level = levels_[std::min(slot * msm::kMeterChannels + size_t(c), levels_.size() - 1)];
            level = target > level ? target : level + (target - level) * 0.4f; // between the measurements
            const int top = y(level);
            for (int at = area.bottom(); at > area.top(); at -= segment) {
                const float db = float(area.bottom() - at) / float(area.height()) * 60 - 60;
                const QColor color = db >= -9 ? Theme::critical : db >= -18 ? Theme::warning : Theme::good;
                p.fillRect(x, at - segment + 1, bar, segment - 1, at > top ? color : QColor(255, 255, 255, 22));
            }
            if (levels.hold[size_t(c)] > -60)
                p.fillRect(x, y(levels.hold[size_t(c)]) - 1, bar, 2, Qt::white);
        }
        x -= 3;
        ++slot;
        if (x < width() / 2)
            break;
    }
}

void Tile::paintSubtitle(QPainter &p, const Stream &s, const QRect &picture, int size)
{
    const auto subtitle = s.channel ? s.channel->subtitle() : nullptr;
    if (!subtitle)
        return;
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    for (const auto &i : subtitle->images) {
        const QImage image(reinterpret_cast<const uchar *>(i.argb.data()), i.columns, i.rows, i.columns * 4, QImage::Format_ARGB32_Premultiplied);
        p.drawImage(QRectF(picture.x() + double(i.x) * picture.width(), picture.y() + double(i.y) * picture.height(),
                           double(i.width) * picture.width(), double(i.height) * picture.height()), image);
    }
    if (subtitle->text.empty())
        return;
    QFont font = p.font();
    font.setPixelSize(size);
    p.setFont(font);
    const QRect box = picture.adjusted(size, size, -size, -size * 5 / 2);
    const int flags = Qt::AlignHCenter | Qt::AlignBottom | Qt::TextWordWrap;
    const QString text = QString::fromStdString(subtitle->text);
    p.fillRect(p.boundingRect(box, flags, text).adjusted(-6, -3, 6, 3), QColor(0, 0, 0, 190));
    p.setPen(Qt::white);
    p.drawText(box, flags, text);
}

void Tile::paintStream(QPainter &p, const Stream &s)
{
    const DisplaySettings &show = wall_->display();
    const Micros now = msm::nowUs();
    const Stream::Health health = s.health();
    const auto &noSignal = s.alarms.state(msm::AlarmType::NoSignal);
    const auto &noVideo = s.alarms.state(msm::AlarmType::NoVideo);
    const bool off = health == Stream::Health::Off;
    const bool alive = !off && !noSignal.active && !noVideo.active && !s.alarms.state(msm::AlarmType::ServiceLost).active &&
                       !s.alarms.state(msm::AlarmType::NoSync).active;
    const QRect picture = paintPicture(p, s, alive);

    const int size = std::clamp(std::min(height() / 17, width() / 24), 10, 24); // of the text
    QFont font = p.font();
    font.setPixelSize(size);
    font.setBold(false);
    p.setFont(font);
    const int row = size * 3 / 2;
    const int nameHeight = show.names ? row + 2 : 0;

    if (show.safeArea) { // EBU R 95: action 93 %, title 90 %
        p.setPen(QPen(QColor(255, 255, 255, 120), 1));
        p.setBrush(Qt::NoBrush);
        for (const double inset : {0.035, 0.05})
            p.drawRect(QRectF(picture).adjusted(picture.width() * inset, picture.height() * inset, -picture.width() * inset, -picture.height() * inset));
    }
    if (show.subtitles && alive)
        paintSubtitle(p, s, picture, size * 5 / 4);
    if (show.meters && !off)
        paintMeters(p, s, QRect(4, 5, width() - 9, height() - nameHeight - 11));

    // Labels in the upper left corner, each with a background of its own
    int y = 5;
    const auto label = [&](const QString &text, const QColor &back, const QColor &front, Theme::Glyph *glyph = nullptr) {
        const QFontMetrics metrics(p.font());
        const int icon = glyph ? size + 4 : 0;
        const int limit = width() - 40 - icon; // up to the level meters
        const QString fitted = metrics.elidedText(text, Qt::ElideRight, limit);
        const QRect box(5, y, metrics.horizontalAdvance(fitted) + 10 + icon, row);
        p.fillRect(box, back);
        if (glyph)
            Theme::drawGlyph(p, *glyph, QRectF(box.x() + 4, box.y() + (row - size) / 2.0, size, size), front);
        p.setPen(front);
        p.drawText(box.adjusted(5 + icon, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, fitted);
        y += row + 2;
    };
    const QColor shade(0, 0, 0, 150);
    if (show.info && !off && height() >= 90) {
        QString text = s.formatText();
        if (s.stats.totalKbps > 0 && alive)
            text += (text.isEmpty() ? QString() : QStringLiteral("  ")) + formatRate(s.stats.totalKbps);
        if (!text.isEmpty())
            label(text, shade, QColor(0xe4, 0xe6, 0xea));
    }
    const bool blink = now / (500 * msm::Milli) % 2;
    msm::Severity worst = msm::Severity::Info;
    bool alarmed = false, fresh = false;
    for (const msm::AlarmType type : s.alarms.active()) {
        const auto &a = s.alarms.state(type);
        alarmed = true;
        worst = std::max(worst, a.severity);
        fresh |= !a.acknowledged;
        if (!show.alarms || (!alive && (type == msm::AlarmType::NoSignal || type == msm::AlarmType::NoVideo)))
            continue; // written across the picture
        auto glyph = a.acknowledged ? Theme::Glyph::Check : Theme::Glyph::Bell;
        label(QStringLiteral("%1  %2").arg(QLatin1String(msm::alarmInfo(type).title), formatSeconds(double(now - a.since) / msm::Second)),
              Theme::severityColor(a.severity), a.severity == msm::Severity::Critical ? Qt::white : QColor(0x0b, 0x0b, 0x0b), &glyph);
        if (y > height() - nameHeight - row)
            break;
    }
    if (now < s.spliceUntil && y < height() - nameHeight - row)
        label(QStringLiteral("SCTE 35  %1").arg(s.splice), Theme::accent, Qt::white);

    if (!alive || health == Stream::Health::Connecting) {
        const bool ended = s.status.state == msm::SourceStatus::State::Ended;
        const bool video = noVideo.active;
        QString text = off ? ended ? QStringLiteral("ENDED") : QStringLiteral("STOPPED")
                       : noSignal.active ? QStringLiteral("NO SIGNAL")
                       : video ? QStringLiteral("NO VIDEO")
                       : alive ? QStringLiteral("CONNECTING") : QString();
        QString detail;
        if (noSignal.active || video) {
            detail = formatSeconds(double(now - (video ? noVideo.since : noSignal.since)) / msm::Second);
            if (noSignal.active && !noSignal.detail.empty())
                detail += QStringLiteral("\n") + QString::fromStdString(noSignal.detail);
        }
        if (!text.isEmpty()) {
            QFont large = font;
            large.setPixelSize(size * 7 / 4);
            large.setBold(true);
            p.setFont(large);
            p.setPen(noSignal.active || video ? Theme::severityColor(noSignal.active ? noSignal.severity : noVideo.severity) : Theme::dim);
            const int middle = height() / 2;
            p.drawText(QRect(0, 0, width(), middle), Qt::AlignHCenter | Qt::AlignBottom, text);
            p.setFont(font);
            p.setPen(Theme::text);
            p.drawText(QRect(10, middle + 2, width() - 20, height() - middle), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, detail);
        }
    }

    const msm::TsService *service = s.service();
    if (show.guide && service && !service->now.name.empty() && height() >= 120) {
        QString text = QStringLiteral("Now: ") + QString::fromStdString(service->now.name);
        if (!service->next.name.empty())
            text += QStringLiteral("   Next: ") + QString::fromStdString(service->next.name);
        const QRect box(0, height() - nameHeight - row, width(), row);
        p.fillRect(box, shade);
        p.setPen(QColor(0xc4, 0xc8, 0xd0));
        p.drawText(box.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetrics(p.font()).elidedText(text.normalized(QString::NormalizationForm_C), Qt::ElideRight, width() - 16));
    }

    if (show.names) {
        const QRect strip(0, height() - nameHeight, width(), nameHeight);
        p.fillRect(strip, QColor(0x12, 0x13, 0x17, 225));
        const QColor state = off ? Theme::dim : alarmed ? Theme::severityColor(worst) : health == Stream::Health::Connecting ? Theme::dim : Theme::good;
        const int dot = std::max(6, size * 2 / 3);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(state);
        p.drawEllipse(QRectF(8, strip.y() + (nameHeight - dot) / 2.0, dot, dot));
        p.setRenderHint(QPainter::Antialiasing, false);
        int right = width() - 6;
        const auto symbol = [&](Theme::Glyph glyph, const QColor &color) {
            right -= size;
            Theme::drawGlyph(p, glyph, QRectF(right, strip.y() + (nameHeight - size) / 2.0, size, size), color);
            right -= 5;
        };
        if (wall_->monitor_->listening() == s.config.id)
            symbol(Theme::Glyph::Speaker, Theme::accent);
        if (s.channel && s.channel->recordedBytes() >= 0)
            symbol(Theme::Glyph::Record, Theme::critical);
        QFont name = font;
        name.setBold(true);
        p.setFont(name);
        p.setPen(Qt::white);
        const int left = 8 + dot + 6;
        QString title = s.title();
        if (content_ == Slot::alarms)
            title.prepend(QStringLiteral("Alarm view: "));
        p.drawText(QRect(left, strip.y(), right - left, nameHeight), Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetrics(name).elidedText(title, Qt::ElideRight, right - left));
    }
    if (alarmed && (!fresh || blink)) {
        const int thick = std::clamp(height() / 70, 2, 5);
        p.setPen(QPen(Theme::severityColor(worst), thick, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(rect()).adjusted(thick / 2.0, thick / 2.0, -thick / 2.0, -thick / 2.0));
    }
}

void Tile::mousePressEvent(QMouseEvent *event)
{
    wall_->select(index_);
    pressed_ = event->pos();
}

void Tile::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton) || content_.isEmpty() || wall_->zoomed_ >= 0 ||
        (event->pos() - pressed_).manhattanLength() < QApplication::startDragDistance())
        return;
    auto *mime = new QMimeData;
    mime->setData(QLatin1String(kPlaceMime), QByteArray::number(quintptr(wall_)) + ' ' + QByteArray::number(index_));
    auto *drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->setPixmap(grab().scaled(200, 200, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    drag->exec(Qt::MoveAction);
}

void Tile::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && !content_.isEmpty())
        wall_->zoom(wall_->zoomed_ < 0 ? index_ : -1); // may delete this tile
}

void Tile::contextMenuEvent(QContextMenuEvent *event)
{
    wall_->select(index_);
    emit wall_->menuRequested(index_, event->globalPos());
}

void Tile::dragEnterEvent(QDragEnterEvent *event)
{
    const QMimeData *mime = event->mimeData();
    if (mime->hasFormat(QLatin1String(kPlaceMime)) || mime->hasFormat(QLatin1String(kStreamMime)) || mime->hasUrls() || mime->hasText()) {
        dropTarget_ = true;
        event->acceptProposedAction();
        update();
    }
}

void Tile::dragLeaveEvent(QDragLeaveEvent *)
{
    dropTarget_ = false;
    update();
}

void Tile::dropEvent(QDropEvent *event)
{
    dropTarget_ = false;
    event->acceptProposedAction();
    const QMimeData *mime = event->mimeData();
    Wall *const wall = wall_; // the calls below may replace this tile
    const int index = index_;
    if (mime->hasFormat(QLatin1String(kPlaceMime))) {
        const QList<QByteArray> parts = mime->data(QLatin1String(kPlaceMime)).split(' ');
        const int from = parts.value(1).toInt();
        if (parts[0].toULongLong() == quintptr(wall)) {
            wall->swapPlaces(from, index);
        } else if (auto *other = qobject_cast<Wall *>(event->source() ? event->source()->parent() : nullptr)) {
            const QString theirs = other->place(from);
            other->setPlace(from, wall->place(index));
            wall->setPlace(index, theirs);
        }
        wall->select(index);
    } else if (mime->hasFormat(QLatin1String(kStreamMime))) {
        const QStringList ids = QString::fromUtf8(mime->data(QLatin1String(kStreamMime))).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (int i = 0; i < ids.size(); ++i)
            wall->setPlace(index + i, ids[i]);
    } else {
        QStringList addresses;
        for (const QUrl &url : mime->urls())
            addresses.append(url.isLocalFile() ? url.toLocalFile() : url.toString());
        if (addresses.isEmpty())
            addresses.append(mime->text().trimmed());
        emit wall->filesDropped(addresses, index);
    }
}

// ---- Wall -------------------------------------------------------------------------------

Wall::Wall(Monitor *monitor, const DisplaySettings *display, QWidget *parent) : QWidget(parent), monitor_(monitor), display_(display)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 180);
    connect(&refresh_, &QTimer::timeout, this, &Wall::refresh);
    refresh_.setTimerType(Qt::PreciseTimer);
    refresh_.start(16);
    connect(&cycle_, &QTimer::timeout, this, [this] {
        if (zoomed_ < 0 && pages() > 1)
            setPage(config_.page + 1);
    });
    arrange();
}

Wall::~Wall()
{
    // They say goodbye to the monitor, for which they need the wall. This includes the ones that
    // wait for being deleted.
    qDeleteAll(findChildren<Tile *>(Qt::FindDirectChildrenOnly));
}

void Wall::refresh()
{
    if (!isVisible())
        return;
    const Micros now = msm::nowUs();
    for (Tile *tile : std::as_const(tiles_))
        tile->refresh(now);
}

void Wall::setConfig(const WallConfig &config)
{
    zoom(-1);
    config_ = config;
    config_.page = std::clamp(config_.page, 0, pages() - 1);
    selected_ = config_.page * int(config_.layout.cells.size());
    setCycle(config_.cycleSeconds);
    arrange();
    emit changed();
    emit selectionChanged();
}

int Wall::pages() const
{
    int used = int(config_.places.size());
    while (used > 0 && config_.places[used - 1].isEmpty())
        --used;
    return std::max(1, int((used + config_.layout.cells.size() - 1) / config_.layout.cells.size()));
}

void Wall::arrange()
{
    const int cells = int(config_.layout.cells.size());
    const int count = zoomed_ >= 0 ? 1 : cells;
    while (tiles_.size() > count) {
        // Not deleted at once: this may be called from an event of the tile
        Tile *tile = tiles_.takeLast();
        tile->hide();
        tile->deleteLater();
    }
    while (tiles_.size() < count) {
        tiles_.append(new Tile(this));
        tiles_.last()->show();
    }
    for (int i = 0; i < count; ++i) {
        const int index = zoomed_ >= 0 ? zoomed_ : config_.page * cells + i;
        tiles_[i]->setGeometry(zoomed_ >= 0 ? rect() : config_.layout.place(i, rect(), 2));
        tiles_[i]->setPlace(index, place(index));
    }
    update();
}

void Wall::resizeEvent(QResizeEvent *) { arrange(); }

void Wall::paintEvent(QPaintEvent *)
{
    QPainter(this).fillRect(rect(), QColor(0x24, 0x27, 0x2c));
}

void Wall::updateViews()
{
    for (Tile *tile : std::as_const(tiles_)) {
        tile->updateView();
        tile->update();
    }
}

void Wall::setLayout(const Layout &layout)
{
    // The tile that was in the corner stays visible
    const int first = config_.page * int(config_.layout.cells.size());
    zoom(-1);
    config_.layout = layout;
    config_.page = std::min(first / int(layout.cells.size()), pages() - 1);
    arrange();
    select(std::clamp(selected_, config_.page * int(layout.cells.size()), (config_.page + 1) * int(layout.cells.size()) - 1));
    emit changed();
}

void Wall::setPage(int page)
{
    const int all = pages();
    page = (page % all + all) % all;
    if (page == config_.page && zoomed_ < 0)
        return;
    const int cells = int(config_.layout.cells.size());
    const int offset = selected_ % cells;
    zoom(-1);
    config_.page = page;
    arrange();
    select(page * cells + offset);
    emit changed();
}

void Wall::setCycle(int seconds)
{
    config_.cycleSeconds = seconds;
    if (seconds > 0)
        cycle_.start(seconds * 1000);
    else
        cycle_.stop();
    emit changed();
}

QString Wall::place(int index) const
{
    return config_.places.value(index);
}

void Wall::setPlace(int index, const QString &content)
{
    if (index < 0)
        return;
    while (config_.places.size() <= index)
        config_.places.append(QString());
    config_.places[index] = content;
    while (!config_.places.isEmpty() && config_.places.last().isEmpty())
        config_.places.removeLast();
    arrange();
    emit changed();
    if (index == selected_)
        emit selectionChanged();
}

void Wall::swapPlaces(int a, int b)
{
    const QString first = place(a), second = place(b);
    setPlace(a, second);
    setPlace(b, first);
}

void Wall::add(const QString &content)
{
    qsizetype index = config_.places.indexOf(QString());
    setPlace(int(index < 0 ? config_.places.size() : index), content);
}

void Wall::removeContent(const QString &content)
{
    for (int i = 0; i < config_.places.size(); ++i)
        if (config_.places[i] == content)
            config_.places[i].clear();
    setPlace(int(config_.places.size()), QString()); // arranges, and cuts the end
    if (zoomed_ >= 0 && place(zoomed_).isEmpty())
        zoom(-1);
    if (config_.page >= pages())
        setPage(pages() - 1);
    emit selectionChanged();
}

void Wall::removeUnknown()
{
    const QStringList all = config_.places;
    for (const QString &p : all)
        if (!p.isEmpty() && !p.startsWith(QLatin1Char('@')) && !monitor_->stream(p))
            removeContent(p);
}

void Wall::fill()
{
    QStringList places;
    for (const QString &p : std::as_const(config_.places))
        if (p.startsWith(QLatin1Char('@')))
            places.append(p); // clocks first, then the streams
    for (const auto &s : monitor_->streams())
        places.append(s->config.id);
    zoom(-1);
    config_.places = places;
    config_.page = 0;
    arrange();
    emit changed();
    emit selectionChanged();
}

void Wall::select(int index)
{
    setFocus();
    if (index == selected_)
        return;
    selected_ = index;
    for (Tile *tile : std::as_const(tiles_))
        tile->update();
    emit selectionChanged();
}

void Wall::moveSelection(int dx, int dy)
{
    const Layout &l = config_.layout;
    const int cells = int(l.cells.size());
    const int page = config_.page * cells;
    if (zoomed_ >= 0) { // through the enlarged streams
        for (int i = 1; i <= config_.places.size(); ++i) {
            const int all = int(config_.places.size());
            const int next = ((zoomed_ + (dx + dy > 0 ? i : -i)) % all + all) % all;
            if (!place(next).isEmpty()) {
                zoom(next);
                return;
            }
        }
        return;
    }
    const QRect from = l.cells[std::clamp(selected_ - page, 0, cells - 1)];
    const QPoint to(dx > 0 ? from.right() + 1 : dx < 0 ? from.left() - 1 : from.left(),
                    dy > 0 ? from.bottom() + 1 : dy < 0 ? from.top() - 1 : from.top());
    if (const int cell = l.cellAt(to); cell >= 0)
        select(page + cell);
}

QString Wall::selectedStream() const
{
    for (const Tile *tile : tiles_)
        if (tile->index() == selected_)
            if (const Stream *s = tile->stream())
                return s->config.id;
    const QString p = place(selected_);
    return p.startsWith(QLatin1Char('@')) ? QString() : p;
}

void Wall::zoom(int index)
{
    if (index == zoomed_)
        return;
    zoomed_ = index;
    if (index >= 0) {
        selected_ = index;
    } else {
        config_.page = std::clamp(selected_ / int(config_.layout.cells.size()), 0, pages() - 1);
    }
    arrange();
    setZoomSound();
    emit changed();
    emit selectionChanged();
}

// The enlarged stream is also heard, and what was heard before afterwards
void Wall::setZoomSound()
{
    if (!display_->soundFollowsZoom && !soundChanged_)
        return;
    if (zoomed_ >= 0) {
        if (!soundChanged_)
            soundBefore_ = monitor_->listening();
        soundChanged_ = true;
        if (const QString id = selectedStream(); !id.isEmpty())
            monitor_->listen(id);
    } else if (soundChanged_) {
        soundChanged_ = false;
        monitor_->listen(monitor_->stream(soundBefore_) ? soundBefore_ : QString());
    }
}
