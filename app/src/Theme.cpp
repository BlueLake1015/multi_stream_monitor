#include "Theme.h"

#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleOption>

#include <algorithm>
#include <cmath>

namespace {

// Fusion's check boxes can hardly be seen on a dark background
class Style : public QProxyStyle {
public:
    Style() : QProxyStyle(QStringLiteral("Fusion")) {}

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *p, const QWidget *widget) const override
    {
        if (element != PE_IndicatorCheckBox && element != PE_IndicatorItemViewItemCheck) {
            QProxyStyle::drawPrimitive(element, option, p, widget);
            return;
        }
        const bool enabled = option->state & State_Enabled, on = option->state & State_On;
        const QRectF box = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QColor border(option->state & State_MouseOver && enabled ? QColor(0x8d, 0x93, 0x9d) : QColor(0x5c, 0x62, 0x6c));
        p->setPen(on && enabled ? Theme::accent : border);
        p->setBrush(on && enabled ? Theme::accent : Theme::base);
        p->drawRoundedRect(box, 2, 2);
        p->restore();
        if (on)
            Theme::drawGlyph(*p, Theme::Glyph::Check, box, enabled ? Qt::white : Theme::dim);
    }
};

} // namespace

void Theme::apply(QApplication &app)
{
    app.setStyle(new Style);
    QPalette p;
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(0x18, 0x1a, 0x1e));
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, raised);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::ToolTipBase, raised);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Highlight, QColor(0x27, 0x4d, 0x7e));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Light, line);
    p.setColor(QPalette::Mid, line);
    p.setColor(QPalette::Dark, QColor(0x0d, 0x0e, 0x10));
    p.setColor(QPalette::Shadow, Qt::black);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, QColor(0x5a, 0x5f, 0x68));
    app.setPalette(p);
    app.setWindowIcon(applicationIcon());
    app.setStyleSheet(QStringLiteral(R"(
        QDialogButtonBox { dialogbuttonbox-buttons-have-icons: 0; }
        QAbstractItemView { outline: 0; border: 0; }
        QMainWindow::separator { background: #0d0e10; width: 3px; height: 3px; }
        QMainWindow::separator:hover { background: #3987e5; }
        QDockWidget::title { background: #202227; padding: 5px 8px; }
        QToolBar { background: #202227; border: 0; padding: 3px 6px; spacing: 2px; }
        QToolBar::separator { background: #3a3e46; width: 1px; margin: 5px 6px; }
        QToolButton { border: 0; border-radius: 3px; padding: 4px 7px; }
        QToolButton:hover { background: #33373e; }
        QToolButton:pressed, QToolButton:checked { background: #27405e; }
        QToolButton::menu-indicator { image: none; }
        QMenuBar { background: #202227; }
        QMenuBar::item { padding: 5px 9px; background: transparent; }
        QMenuBar::item:selected { background: #33373e; }
        QMenu { background: #202227; border: 1px solid #3a3e46; padding: 4px 0; }
        QMenu::item { padding: 5px 28px 5px 26px; }
        QMenu::item:selected { background: #27405e; }
        QMenu::item:disabled { color: #5a5f68; }
        QMenu::separator { height: 1px; background: #33373e; margin: 4px 8px; }
        QMenu::indicator, QMenu::icon { left: 8px; }
        QHeaderView::section { background: #202227; border: 0; border-right: 1px solid #2c3036; padding: 4px 6px; color: #8d939d; }
        QTabBar::tab { background: transparent; padding: 6px 10px; color: #8d939d; border-bottom: 2px solid transparent; }
        QTabBar::tab:selected { color: #d6d9de; border-bottom-color: #3987e5; }
        QTabWidget::pane { border: 0; border-top: 1px solid #2c3036; }
        QToolTip { background: #2c3036; color: #d6d9de; border: 1px solid #454a53; padding: 3px 5px; }
        QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
        QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
        QScrollBar::handle { background: #42474f; border-radius: 3px; min-height: 28px; min-width: 28px; margin: 1px; }
        QScrollBar::handle:hover { background: #5a606a; }
        QScrollBar::add-line, QScrollBar::sub-line { height: 0; width: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
        QSlider::groove:horizontal { height: 4px; background: #0f1013; border-radius: 2px; }
        QSlider::sub-page:horizontal { background: #3987e5; border-radius: 2px; }
        QSlider::handle:horizontal { width: 12px; height: 12px; margin: -4px 0; border-radius: 6px; background: #e8eaed; }
        QStatusBar { background: #202227; color: #8d939d; }
        QStatusBar::item { border: 0; }
    )"));
}

QColor Theme::severityColor(msm::Severity severity)
{
    switch (severity) {
    case msm::Severity::Info: return accent;
    case msm::Severity::Warning: return warning;
    case msm::Severity::Error: return serious;
    default: return critical;
    }
}

QString Theme::severityName(msm::Severity severity)
{
    switch (severity) {
    case msm::Severity::Info: return QStringLiteral("Info");
    case msm::Severity::Warning: return QStringLiteral("Warning");
    case msm::Severity::Error: return QStringLiteral("Error");
    default: return QStringLiteral("Critical");
    }
}

// Shapes on a grid of 24 x 24
void Theme::drawGlyph(QPainter &p, Glyph glyph, const QRectF &rect, const QColor &color)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(rect.topLeft());
    p.scale(rect.width() / 24, rect.height() / 24);
    const auto fill = [&] { p.setPen(Qt::NoPen); p.setBrush(color); };
    const auto stroke = [&] { p.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.setBrush(Qt::NoBrush); };
    const auto lines = [&](std::initializer_list<QPointF> points) { p.drawPolyline(QPolygonF(QList<QPointF>(points))); };
    const auto shape = [&](std::initializer_list<QPointF> points) { p.drawPolygon(QPolygonF(QList<QPointF>(points))); };
    const auto bell = [&] {
        QPainterPath b(QPointF(4.5, 17));
        b.cubicTo(7, 14, 6, 11, 6.5, 9);
        b.cubicTo(7.3, 5, 16.7, 5, 17.5, 9);
        b.cubicTo(18, 11, 17, 14, 19.5, 17);
        b.closeSubpath();
        p.drawPath(b);
        p.drawArc(QRectF(9.8, 17, 4.4, 4), 180 * 16, 180 * 16);
    };
    stroke();
    switch (glyph) {
    case Glyph::Add: lines({{12, 5}, {12, 19}}); lines({{5, 12}, {19, 12}}); break;
    case Glyph::AddFolder:
        shape({{3, 6}, {9, 6}, {11, 8.5}, {21, 8.5}, {21, 19}, {3, 19}});
        lines({{12, 11}, {12, 16.5}});
        lines({{9.2, 13.8}, {14.8, 13.8}});
        break;
    case Glyph::Open: shape({{3, 6}, {9, 6}, {11, 8.5}, {21, 8.5}, {21, 19}, {3, 19}}); break;
    case Glyph::Save:
        shape({{4, 4}, {16.5, 4}, {20, 7.5}, {20, 20}, {4, 20}});
        lines({{8, 4}, {8, 9}, {15, 9}, {15, 4}});
        p.drawRect(QRectF(7.5, 13, 9, 7));
        break;
    case Glyph::Grid:
        for (int i = 0; i < 4; ++i)
            p.drawRect(QRectF(4 + i % 2 * 9, 5 + i / 2 * 8, 7, 6));
        break;
    case Glyph::Previous: lines({{14.5, 5.5}, {8, 12}, {14.5, 18.5}}); break;
    case Glyph::Next: lines({{9.5, 5.5}, {16, 12}, {9.5, 18.5}}); break;
    case Glyph::Cycle:
        p.drawArc(QRectF(5, 5, 14, 14), 40 * 16, 280 * 16);
        lines({{17.8, 3.8}, {17.6, 8}, {13.4, 7.8}});
        break;
    case Glyph::FullScreen:
        lines({{4, 9}, {4, 4}, {9, 4}});
        lines({{15, 4}, {20, 4}, {20, 9}});
        lines({{20, 15}, {20, 20}, {15, 20}});
        lines({{9, 20}, {4, 20}, {4, 15}});
        break;
    case Glyph::Speaker:
    case Glyph::Muted:
        fill();
        shape({{3, 9}, {7, 9}, {12, 4.5}, {12, 19.5}, {7, 15}, {3, 15}});
        stroke();
        if (glyph == Glyph::Speaker) {
            p.drawArc(QRectF(11, 8.5, 6, 7), -60 * 16, 120 * 16);
            p.drawArc(QRectF(10, 5.5, 11, 13), -60 * 16, 120 * 16);
        } else {
            lines({{15.5, 9}, {21, 15}});
            lines({{21, 9}, {15.5, 15}});
        }
        break;
    case Glyph::Bell: bell(); break;
    case Glyph::BellOff: bell(); lines({{4, 4}, {20, 20}}); break;
    case Glyph::Check: lines({{5, 12.5}, {10, 17.5}, {19.5, 6.5}}); break;
    case Glyph::Record: fill(); p.drawEllipse(QRectF(6, 6, 12, 12)); break;
    case Glyph::Camera:
        shape({{3, 7.5}, {7.5, 7.5}, {9, 5}, {15, 5}, {16.5, 7.5}, {21, 7.5}, {21, 19}, {3, 19}});
        p.drawEllipse(QRectF(8.5, 9.5, 7, 7));
        break;
    case Glyph::Play: fill(); shape({{7, 4.5}, {19, 12}, {7, 19.5}}); break;
    case Glyph::Stop: fill(); p.drawRect(QRectF(6, 6, 12, 12)); break;
    case Glyph::Settings:
        for (int i = 0; i < 3; ++i) {
            const double y = 6 + i * 6, x = i == 1 ? 15 : 9;
            lines({{4, y}, {20, y}});
            p.setBrush(color);
            p.drawEllipse(QPointF(x, y), 2, 2);
        }
        break;
    case Glyph::Wall:
        p.drawRect(QRectF(3, 5, 18, 12));
        lines({{12, 5}, {12, 17}});
        lines({{3, 11}, {21, 11}});
        lines({{8, 20.5}, {16, 20.5}});
        break;
    case Glyph::Panel: p.drawRect(QRectF(3.5, 5, 17, 14)); lines({{14.5, 5}, {14.5, 19}}); break;
    case Glyph::Remove: lines({{6, 6}, {18, 18}}); lines({{18, 6}, {6, 18}}); break;
    case Glyph::Edit: shape({{4, 20}, {5, 15.5}, {16, 4.5}, {19.5, 8}, {8.5, 19}}); break;
    }
    p.restore();
}

QIcon Theme::icon(Glyph glyph)
{
    QIcon icon;
    for (const int size : {16, 20, 24, 32, 40, 48}) {
        for (const bool enabled : {true, false}) {
            QPixmap pixmap(size, size);
            pixmap.fill(Qt::transparent);
            QPainter p(&pixmap);
            drawGlyph(p, glyph, pixmap.rect(), enabled ? glyph == Glyph::Record ? critical : text : QColor(0x5a, 0x5f, 0x68));
            p.end();
            icon.addPixmap(pixmap, enabled ? QIcon::Normal : QIcon::Disabled);
        }
    }
    return icon;
}

QIcon Theme::applicationIcon()
{
    QIcon icon;
    for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(size / 64.0, size / 64.0);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x20, 0x23, 0x29));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 12, 12);
        const QColor colors[] = {accent, QColor(0x5a, 0x60, 0x6a), QColor(0x5a, 0x60, 0x6a), good, warning};
        const QRectF cells[] = {{10, 14, 28, 22}, {41, 14, 13, 10}, {41, 26, 13, 10}, {10, 39, 28, 11}, {41, 39, 13, 11}};
        for (int i = 0; i < 5; ++i) {
            p.setBrush(colors[i]);
            p.drawRoundedRect(cells[i], 2, 2);
        }
        p.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

QString formatSeconds(double seconds)
{
    const qint64 s = std::isfinite(seconds) ? qint64(std::max(seconds, 0.0)) : 0;
    const QString tail = QStringLiteral("%1:%2").arg(s / 60 % 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'));
    return s >= 3600 ? QStringLiteral("%1:%2").arg(s / 3600).arg(tail) : tail;
}

QString formatRate(double kbps)
{
    return kbps >= 1000 ? QStringLiteral("%1 Mbit/s").arg(kbps / 1000, 0, 'f', kbps >= 100000 ? 0 : 1)
                        : QStringLiteral("%1 kbit/s").arg(kbps, 0, 'f', 0);
}
