#include "HistoryPlot.h"

#include "Theme.h"

#include <QDateTime>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

static constexpr int kSeconds = 300;

HistoryPlot::HistoryPlot(const QString &title, Kind kind, double floor, double least, Format format, QWidget *parent)
    : QWidget(parent), title_(title), kind_(kind), floor_(floor), least_(least), format_(std::move(format))
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void HistoryPlot::setValues(std::vector<Value> values)
{
    values_ = std::move(values);
    update();
}

void HistoryPlot::mouseMoveEvent(QMouseEvent *event)
{
    hover_ = event->pos().x();
    update();
}

void HistoryPlot::leaveEvent(QEvent *)
{
    hover_ = -1;
    update();
}

// The next number of the form 1, 2, 3, 5 times a power of ten
static double niceStep(double value)
{
    const double power = std::pow(10, std::floor(std::log10(std::max(value, 1e-9))));
    for (const double f : {1.0, 2.0, 3.0, 5.0})
        if (f * power >= value * 0.999)
            return f * power;
    return 10 * power;
}

void HistoryPlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Theme::base);
    QFont small = font();
    small.setPixelSize(11);
    p.setFont(small);
    const QFontMetrics metrics(small);

    double high = floor_ + least_;
    for (const Value &v : values_)
        high = std::max(high, v.value);
    const double step = niceStep((high - floor_) / 2);
    const double top = floor_ + std::ceil((high - floor_) / step - 0.001) * step;
    int margin = 0;
    for (double tick = floor_; tick <= top + step / 2; tick += step)
        margin = std::max(margin, metrics.horizontalAdvance(format_(tick)));
    const QRectF plot(margin + 14, 26, width() - margin - 14 - 10, height() - 26 - 20);
    const auto y = [&](double v) { return plot.bottom() - (std::clamp(v, floor_, top) - floor_) / (top - floor_) * plot.height(); };

    p.setPen(Theme::text);
    p.drawText(QRectF(8, 4, width() - 16, 18), Qt::AlignLeft | Qt::AlignVCenter, title_);
    for (double tick = floor_; tick <= top + step / 2; tick += step) {
        p.setPen(QPen(QColor(0x2c, 0x30, 0x36), 1));
        p.drawLine(QPointF(plot.left(), std::round(y(tick)) + 0.5), QPointF(plot.right(), std::round(y(tick)) + 0.5));
        p.setPen(Theme::dim);
        p.drawText(QRectF(0, y(tick) - 8, margin + 8, 16), Qt::AlignRight | Qt::AlignVCenter, format_(tick));
    }
    p.setPen(Theme::dim);
    p.drawText(QRectF(plot.left(), plot.bottom() + 3, plot.width(), 15), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("−5 min"));
    p.drawText(QRectF(plot.left(), plot.bottom() + 3, plot.width(), 15), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("now"));
    if (values_.empty())
        return;

    const qint64 last = values_.back().time;
    const auto x = [&](qint64 time) { return plot.right() - double(last - time) / kSeconds * plot.width(); };
    p.setRenderHint(QPainter::Antialiasing);
    if (kind_ == Kind::Bars) {
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::accent);
        const double bar = std::max(2.0, plot.width() / kSeconds);
        for (const Value &v : values_)
            if (v.value > floor_ && x(v.time) >= plot.left())
                p.drawRect(QRectF(x(v.time) - bar, y(v.value), bar, plot.bottom() - y(v.value)));
    } else {
        QPainterPath line;
        double begin = -1;
        for (const Value &v : values_) {
            if (x(v.time) < plot.left())
                continue;
            if (begin < 0) {
                begin = x(v.time);
                line.moveTo(begin, y(v.value));
            } else {
                line.lineTo(x(v.time), y(v.value));
            }
        }
        if (begin >= 0) {
            QPainterPath area = line;
            area.lineTo(plot.right(), plot.bottom());
            area.lineTo(begin, plot.bottom());
            QColor wash = Theme::accent;
            wash.setAlphaF(0.1f);
            p.fillPath(area, wash);
            p.setPen(QPen(Theme::accent, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPath(line);
        }
    }

    const Value *shown = &values_.back();
    if (hover_ >= plot.left() && hover_ <= plot.right() + 5) {
        const qint64 time = last - qint64(std::lround((plot.right() - hover_) / plot.width() * kSeconds));
        const auto nearest = std::min_element(values_.begin(), values_.end(), [&](const Value &a, const Value &b) {
            return std::abs(a.time - time) < std::abs(b.time - time);
        });
        shown = &*nearest;
        p.setPen(QPen(Theme::dim, 1));
        p.drawLine(QPointF(x(shown->time), plot.top()), QPointF(x(shown->time), plot.bottom()));
        if (kind_ == Kind::Line) {
            p.setPen(QPen(Theme::base, 2));
            p.setBrush(Theme::accent);
            p.drawEllipse(QPointF(x(shown->time), y(shown->value)), 5, 5);
        }
    }
    QString text = shown->value <= floor_ && kind_ == Kind::Line && floor_ < 0 ? QStringLiteral("–") : format_(shown->value);
    if (shown != &values_.back())
        text.prepend(QDateTime::fromSecsSinceEpoch(shown->time).toString(QStringLiteral("HH:mm:ss   ")));
    small.setBold(true);
    p.setFont(small);
    p.setPen(Qt::white);
    p.drawText(QRectF(8, 4, width() - 18, 18), Qt::AlignRight | Qt::AlignVCenter, text);
}
