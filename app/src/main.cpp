#include "KeepAwake.h"
#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QRegularExpression>
#include <QTextStream>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("MultiStreamMonitor"));
    QApplication::setApplicationDisplayName(QStringLiteral("Multi Stream Monitor"));
    QApplication::setApplicationVersion(QStringLiteral(MSM_VERSION));
    QApplication::setQuitOnLastWindowClosed(true);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Shows and watches many video streams at once."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("addresses"), QStringLiteral("Workspaces (.json), playlists (.m3u), files or stream addresses"),
                                 QStringLiteral("[addresses...]"));
    const QCommandLineOption services({QStringLiteral("a"), QStringLiteral("all-services")}, QStringLiteral("Open every service of the given addresses in its own tile"));
    const QCommandLineOption layout({QStringLiteral("l"), QStringLiteral("layout")}, QStringLiteral("Layout of the wall: columns x rows"), QStringLiteral("4x3"));
    const QCommandLineOption fullScreen({QStringLiteral("f"), QStringLiteral("full-screen")}, QStringLiteral("Show only the wall"));
    const QCommandLineOption screen(QStringLiteral("screen"), QStringLiteral("Screen for the wall, from 1"), QStringLiteral("number"));
    const QCommandLineOption snapshot(QStringLiteral("snapshot"), QStringLiteral("Save a picture of the wall and quit"), QStringLiteral("file"));
    const QCommandLineOption window(QStringLiteral("window"), QStringLiteral("With --snapshot: the whole window instead of the wall"));
    const QCommandLineOption after(QStringLiteral("after"), QStringLiteral("Seconds before --snapshot (5)"), QStringLiteral("seconds"), QStringLiteral("5"));
    const QCommandLineOption web(QStringLiteral("web"), QStringLiteral("Web view on this port, only for this computer"), QStringLiteral("port"));
    parser.addOptions({services, layout, fullScreen, screen, snapshot, window, after, web});
    parser.process(app);

    Theme::apply(app);
    keepAwake();
    MainWindow main(AppSettings::load());
    if (parser.isSet(web))
        main.startWeb(parser.value(web).toInt());
    const QStringList addresses = parser.positionalArguments();
    if (addresses.isEmpty())
        main.restore();
    else
        main.setAutosave(false); // the last workspace is not replaced by a command
    if (parser.isSet(layout)) {
        static const QRegularExpression size(QStringLiteral("^(\\d+)[xX](\\d+)$"));
        const auto match = size.match(parser.value(layout));
        if (!match.hasMatch()) {
            QTextStream(stderr) << "--layout: columns x rows, for example 4x3\n";
            return 2;
        }
        main.setWallLayout(Layout::grid(match.captured(1).toInt(), match.captured(2).toInt()));
    }
    main.open(addresses, parser.isSet(services));
    if (parser.isSet(fullScreen) || parser.isSet(screen))
        main.setFullScreen(true, parser.isSet(screen) ? parser.value(screen).toInt() - 1 : -1);
    else
        main.show();
    if (parser.isSet(snapshot)) {
        QTimer::singleShot(int(parser.value(after).toDouble() * 1000), &main, [&] {
            const QImage image = parser.isSet(window) ? main.grab().toImage() : main.grabWall();
            QApplication::exit(image.save(parser.value(snapshot)) ? 0 : 1);
        });
    }
    return app.exec();
}
