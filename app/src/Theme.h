#pragma once

#include "Alarm.h"

#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;

namespace Theme {
inline const QColor window{0x1b, 0x1d, 0x21};
inline const QColor base{0x14, 0x15, 0x1a};
inline const QColor raised{0x2c, 0x30, 0x36};
inline const QColor line{0x35, 0x39, 0x40};
inline const QColor text{0xd6, 0xd9, 0xde};
inline const QColor dim{0x8d, 0x93, 0x9d};
// Blue also for the graphs. Yellow, orange and red are only for alarms.
inline const QColor accent{0x39, 0x87, 0xe5};
inline const QColor good{0x0a, 0xac, 0x23};
inline const QColor warning{0xfb, 0xb3, 0x15};
inline const QColor serious{0xf1, 0x8a, 0x59};
inline const QColor critical{0xdc, 0x3c, 0x3d};

void apply(QApplication &app);
QColor severityColor(msm::Severity severity);
QString severityName(msm::Severity severity);

enum class Glyph { Add, AddFolder, Open, Save, Grid, Previous, Next, Cycle, FullScreen, Speaker, Muted, Bell, BellOff, Check,
                   Record, Camera, Play, Stop, Settings, Wall, Panel, Remove, Edit };
QIcon icon(Glyph glyph);
void drawGlyph(QPainter &painter, Glyph glyph, const QRectF &rect, const QColor &color);
QIcon applicationIcon();
} // namespace Theme

// "00:12", "1:02:03"
QString formatSeconds(double seconds);
// "850 kbit/s", "8.1 Mbit/s"
QString formatRate(double kbps);
