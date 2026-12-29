// make_icons DIRECTORY: writes msm.ico and multistreammonitor.png
#include "Theme.h"

#include <QApplication>
#include <QBuffer>
#include <QDataStream>
#include <QDir>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    const QDir target(QString::fromLocal8Bit(argc > 1 ? argv[1] : "."));
    const QIcon icon = Theme::applicationIcon();
    const auto png = [&](int size) {
        QByteArray data;
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        icon.pixmap(QSize(size, size), 1.0).toImage().save(&buffer, "PNG");
        return data;
    };
    QFile large(target.filePath(QStringLiteral("multistreammonitor.png")));
    if (!large.open(QIODevice::WriteOnly) || large.write(png(256)) < 0)
        return 1;
    const QList<int> sizes{16, 24, 32, 48, 64, 128, 256};
    QFile ico(target.filePath(QStringLiteral("msm.ico")));
    if (!ico.open(QIODevice::WriteOnly))
        return 1;
    QDataStream out(&ico);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint16(0) << quint16(1) << quint16(sizes.size());
    quint32 offset = quint32(6 + 16 * sizes.size());
    QByteArray images;
    for (const int size : sizes) {
        const QByteArray data = png(size);
        out << quint8(size) << quint8(size) << quint8(0) << quint8(0) << quint16(1) << quint16(32) << quint32(data.size()) << offset;
        offset += quint32(data.size());
        images += data;
    }
    out.writeRawData(images.constData(), int(images.size()));
    return 0;
}
