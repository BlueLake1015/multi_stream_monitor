// The program with real windows (offscreen), and its connections to other systems
#include "DetailsPanel.h"
#include "Helper.h"
#include "HistoryPlot.h"
#include "LayoutDialog.h"
#include "MainWindow.h"
#include "ServiceFinder.h"
#include "SettingsDialog.h"
#include "StreamDialog.h"
#include "StreamPanel.h"
#include "Theme.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>
#include <QUdpSocket>

#include <functional>

using namespace msm;

class TestUi : public QObject {
    Q_OBJECT

private:
    QTemporaryDir home_;

    static QString media(const char *name) { return QDir(QStringLiteral(MSM_MEDIA_DIR)).filePath(QLatin1String(name)); }
    AppSettings settings() const
    {
        AppSettings s;
        s.sound = false;
        s.folder = home_.filePath(QStringLiteral("files"));
        return s;
    }
    static StreamConfig config(const char *id, const QString &url, int program = 0)
    {
        StreamConfig c;
        c.id = QLatin1String(id);
        c.url = url;
        c.program = program;
        return c;
    }
    static bool wait(std::function<bool()> condition, int ms = 15000) { return QTest::qWaitFor(condition, ms); }
    static double colourfulness(const QImage &image) // share of pixels with a strong colour
    {
        int n = 0, all = 0;
        for (int y = 0; y < image.height(); y += 4)
            for (int x = 0; x < image.width(); x += 4, ++all)
                n += image.pixelColor(x, y).saturation() > 150 && image.pixelColor(x, y).value() > 100;
        return double(n) / all;
    }
    static LogEvent event()
    {
        return {QDateTime::currentDateTime(), "id1", QStringLiteral("Señal"), Severity::Critical, LogEvent::Kind::Raised, "no_signal", "No signal", 0};
    }

private slots:
    void initTestCase()
    {
        // Settings and logs of the user stay untouched
        qputenv("XDG_CONFIG_HOME", home_.filePath("config").toUtf8());
        qputenv("XDG_DATA_HOME", home_.filePath("data").toUtf8());
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setApplicationName(QStringLiteral("MultiStreamMonitorTest%1").arg(QCoreApplication::applicationPid()));
        Theme::apply(*qApp);
    }
    void cleanupTestCase()
    {
        for (const auto where : {QStandardPaths::AppLocalDataLocation, QStandardPaths::AppConfigLocation})
            if (const QString path = QStandardPaths::writableLocation(where); path.contains(QLatin1String("MultiStreamMonitorTest")))
                QDir(path).removeRecursively();
    }

    void wallShowsStreams()
    {
        MainWindow w(settings());
        w.show();
        w.setWallLayout(Layout::grid(2, 2));
        for (const int program : {101, 102, 103}) {
            w.monitor()->add(config(qPrintable(QStringLiteral("s%1").arg(program)), media("mpts.ts"), program));
            w.wall()->add(QStringLiteral("s%1").arg(program));
        }
        w.wall()->add(Slot::clock);
        QCOMPARE(w.monitor()->stream("s101")->source.get(), w.monitor()->stream("s103")->source.get()); // one input
        QVERIFY(wait([&] { return colourfulness(w.grabWall().copy(0, 0, w.wall()->width() / 2, w.wall()->height() / 2)) > 0.2; }));
        QCOMPARE(w.monitor()->stream("s102")->title(), QStringLiteral("Sport Zwei"));
        QVERIFY(wait([&] { return w.monitor()->stream("s103")->health() == Stream::Health::Good; }));
        QVERIFY(wait([&] { return w.monitor()->stream("s103")->formatText() == QStringLiteral("720×576i25 MPEG-2"); }));

        // Enlarged: decoded in the new size, and heard
        const int before = w.monitor()->stream("s101")->channel->picture()->width;
        w.wall()->zoom(0);
        QCOMPARE(w.monitor()->listening(), QStringLiteral("s101"));
        QVERIFY(wait([&] { return w.monitor()->stream("s101")->channel->picture()->width > before * 3 / 2; }));
        w.wall()->moveSelection(1, 0);
        QCOMPARE(w.wall()->selectedStream(), QStringLiteral("s102"));
        w.wall()->zoom(-1);
        QVERIFY(w.monitor()->listening().isEmpty());

        // All tabs of the details paint something
        auto *details = w.findChild<DetailsPanel *>();
        details->show("s102");
        auto *tabs = details->findChild<QTabWidget *>();
        for (int i = 0; i < tabs->count(); ++i) {
            tabs->setCurrentIndex(i);
            QTest::qWait(20);
            QVERIFY(!details->grab().isNull());
        }
        QVERIFY(tabs->widget(2)->findChild<QWidget *>());
        QVERIFY(qobject_cast<QTreeWidget *>(tabs->widget(1))->topLevelItemCount() == 2);
        QVERIFY(qobject_cast<QTreeWidget *>(tabs->widget(2))->topLevelItemCount() > 8);
        QCOMPARE(qobject_cast<QTreeWidget *>(tabs->widget(3))->topLevelItemCount(), kTsChecks);
    }

    void placesAndPages()
    {
        MainWindow w(settings());
        w.show();
        Wall *wall = w.wall();
        for (int i = 0; i < 6; ++i) {
            StreamConfig c = config(qPrintable(QString::number(i)), QStringLiteral("lavfi:testsrc2"));
            c.enabled = false;
            w.monitor()->add(c);
            wall->add(c.id);
        }
        wall->setLayout(Layout::grid(2, 2));
        QCOMPARE(wall->pages(), 2);
        wall->setPage(1);
        QCOMPARE(wall->selectedStream(), QStringLiteral("4"));
        wall->setPage(2); // starts again
        QCOMPARE(wall->config().page, 0);
        wall->swapPlaces(0, 5);
        QCOMPARE(wall->place(0), QStringLiteral("5"));
        wall->select(0);
        wall->moveSelection(0, 1);
        QCOMPARE(wall->selected(), 2);
        wall->setPlace(1, {});
        w.monitor()->remove(QStringLiteral("5"));
        wall->removeUnknown();
        QCOMPARE(wall->config().places, QStringList({"", "", "2", "3", "4", "0"}));
        wall->fill();
        QCOMPARE(wall->config().places, QStringList({"0", "1", "2", "3", "4"}));
        wall->setLayout(Layout::presets().last());
        QCOMPARE(wall->pages(), 1);
        wall->setLayout(Layout::grid(1, 1));
        wall->setCycle(1);
        QVERIFY(wait([&] { return wall->config().page == 2; }, 4000));
        wall->setCycle(0);
        QVERIFY(!w.grabWall().isNull());
    }

    void mouseOnTiles()
    {
        MainWindow w(settings());
        w.show();
        w.open({media("clip.mp4")}, false);
        const auto tile = [&](int i) { return w.wall()->findChildren<Tile *>().at(i); };
        QTest::mouseClick(tile(2), Qt::LeftButton);
        QCOMPARE(w.wall()->selected(), 2);
        QTest::mouseDClick(tile(0), Qt::LeftButton);
        QCOMPARE(w.wall()->zoomed(), 0);
        QTest::qWait(50);
        QTest::mouseDClick(tile(0), Qt::LeftButton);
        QCOMPARE(w.wall()->zoomed(), -1);
    }

    void alarmsReachTheUser()
    {
        MainWindow w(settings());
        w.show();
        AlarmRules rules;
        rules.of(AlarmType::NoSignal).raiseAfter = 0.5;
        w.monitor()->setRules(rules);
        w.monitor()->add(config("gone", QStringLiteral("/does/not/exist.ts")));
        w.wall()->add(QStringLiteral("gone"));
        w.wall()->add(Slot::alarms);
        QVERIFY(wait([&] { return w.monitor()->alarmCount() == 1; }));
        QVERIFY(w.monitor()->unacknowledged(Severity::Critical));
        QCOMPARE(w.monitor()->mostUrgent()->config.id, QStringLiteral("gone"));
        QCOMPARE(w.events()->rowCount(), 1);
        QCOMPARE(w.events()->at(0).alarm, QStringLiteral("no_signal"));
        QTest::qWait(300);
        QCOMPARE(w.wall()->findChildren<Tile *>().at(1)->stream()->config.id, QStringLiteral("gone")); // alarm view
        QVERIFY(!w.grabWall().isNull());
        w.monitor()->acknowledge();
        QVERIFY(!w.monitor()->unacknowledged(Severity::Info));
        QFile log(QDir(AppSettings::dataDirectory()).filePath(QStringLiteral("logs/events-%1.csv").arg(QDate::currentDate().toString(Qt::ISODate))));
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY(log.readAll().contains(",no_signal,"));
    }

    void workspaceComesBack()
    {
        const QString file = home_.filePath(QStringLiteral("w.json"));
        Workspace saved;
        {
            MainWindow w(settings());
            w.show();
            StreamConfig c = config("a", media("clean.ts"));
            c.name = QStringLiteral("Mine");
            w.monitor()->add(c);
            w.wall()->setLayout(Layout::presets().at(15));
            w.wall()->setPlace(3, QStringLiteral("a"));
            WallConfig second;
            second.places = {QStringLiteral("a"), Slot::clock};
            QVERIFY(!w.addWallWindow(second)->grab().isNull());
            QCOMPARE(int(w.wallWindows().size()), 1);
            QVERIFY(!w.grabWall(1).isNull());
            QVERIFY(w.grabWall(2).isNull());
            saved = w.workspace();
            QString error;
            QVERIFY(saved.save(file, error));
            w.close(); // saves the last workspace
        }
        MainWindow w(settings());
        QVERIFY(w.restore());
        QCOMPARE(w.workspace().streams[0].name, QStringLiteral("Mine"));
        QCOMPARE(w.wall()->place(3), QStringLiteral("a"));
        QCOMPARE(w.wall()->config().layout, Layout::presets().at(15));
        QCOMPARE(w.wallWindows().at(0)->wall()->place(1), Slot::clock);
        w.open({file}, false);
        QCOMPARE(int(w.monitor()->streams().size()), 1); // replaced, not added
        w.wallWindows().at(0)->close();
        QCOMPARE(int(w.wallWindows().size()), 0);
    }

    void changesWhileRunning()
    {
        MainWindow w(settings());
        w.show();
        w.monitor()->add(config("a", media("clean.ts")));
        w.wall()->add(QStringLiteral("a"));
        QVERIFY(wait([&] { return w.monitor()->stream("a")->stats.pictures > 5; }));
        StreamConfig c = w.monitor()->stream("a")->config;
        c.url = media("mpts.ts");
        c.program = 102;
        w.monitor()->change(c);
        QVERIFY(wait([&] { return w.monitor()->stream("a")->title() == QLatin1String("Sport Zwei") && w.monitor()->stream("a")->stats.pictures > 5; }));
        w.monitor()->setEnabled("a", false);
        QCOMPARE(w.monitor()->stream("a")->health(), Stream::Health::Off);
        QVERIFY(!w.grabWall().isNull());
        w.monitor()->setEnabled("a", true);
        QVERIFY(wait([&] { return w.monitor()->stream("a")->stats.pictures > 5; }));
        DecodingSettings d;
        d.mode = 1;
        d.latencyMs = 200;
        w.monitor()->setDecoding(d, true);
        QVERIFY(wait([&] { return w.monitor()->stream("a")->stats.pictures > 5; }));
        w.monitor()->remove("a");
        w.wall()->removeUnknown();
        QCOMPARE(w.wall()->pages(), 1);
    }

    void formatChangesAreNoted()
    {
        auto sender = [](const char *file) {
            return std::make_unique<Helper>(QStringLiteral(MSM_PYTHON),
                                            QStringList{QStringLiteral(MSM_SOURCE_DIR "/tests/send_ts.py"), media(file),
                                                        QStringLiteral("udp://127.0.0.1:%1").arg(qEnvironmentVariableIntValue("MSM_TEST_PORTS") + 21090),
                                                        "--loop", "--seconds", "50"});
        };
        MainWindow w(settings());
        w.show();
        w.monitor()->add(config("a", QStringLiteral("udp://127.0.0.1:%1?fifo_size=0").arg(qEnvironmentVariableIntValue("MSM_TEST_PORTS") + 21090)));
        w.monitor()->add(config("b", media("mpts.ts"), 102)); // repeats after 8 seconds, two audio tracks
        QStringList notes;
        connect(w.monitor(), &Monitor::logged, this, [&](const LogEvent &e) {
            if (e.text.startsWith(QLatin1String("Format changed")))
                notes.append(e.streamId + QLatin1Char(' ') + e.text);
        });
        auto p = sender("mpts.ts");
        QTest::qWait(10000);
        QCOMPARE(notes, QStringList());
        p.reset();
        p = sender("clean.ts");
        QVERIFY(wait([&] { return !notes.isEmpty(); }));
        QCOMPARE(notes.first(), QStringLiteral("a Format changed from 1280×720p h264, aac mono to 640×360p h264, aac mono"));
    }

    void filesOfAStream()
    {
        MainWindow w(settings());
        w.show();
        w.monitor()->add(config("a", media("mpts.ts"), 103));
        w.wall()->add(QStringLiteral("a"));
        QVERIFY(wait([&] { return w.monitor()->stream("a")->stats.pictures > 5; }));
        QSignalSpy saved(w.monitor(), &Monitor::snapshotSaved);
        const QString picture = home_.filePath(QStringLiteral("p.png"));
        w.monitor()->saveSnapshot("a", picture);
        QVERIFY(saved.wait(5000));
        QVERIFY(saved[0][1].toBool());
        QCOMPARE(QImage(picture).size(), QSize(1024, 576)); // original rows, square pixels
        QString error;
        QVERIFY(w.monitor()->startRecording("a", home_.filePath(QStringLiteral("r.ts")), error));
        QTest::qWait(1500);
        w.monitor()->stopRecording("a");
        QVERIFY(QFileInfo(home_.filePath(QStringLiteral("r.ts"))).size() > 20000);
        QVERIFY(!w.monitor()->startRecording("a", QStringLiteral("/does/not/exist/r.ts"), error));
    }

    void findServices()
    {
        auto *finder = new ServiceFinder(media("mpts.ts"), {}, this);
        QSignalSpy spy(finder, &ServiceFinder::finished);
        std::vector<ProgramInfo> found;
        connect(finder, &ServiceFinder::finished, this, [&](const std::vector<ProgramInfo> &s) { found = s; });
        QVERIFY(spy.wait(10000));
        QCOMPARE(int(found.size()), 3);
        for (const auto &[file, ok] : {std::pair(media("clip.mp4"), true), std::pair(QStringLiteral("/does/not/exist"), false)}) {
            QSignalSpy other(new ServiceFinder(file, {}, this), &ServiceFinder::finished);
            QVERIFY(other.wait(10000));
            QCOMPARE(other[0][1].toString().isEmpty(), ok); // a single stream, an error
        }

        StreamDialog dialog({}, {}, nullptr);
        dialog.show();
        for (QLineEdit *e : dialog.findChildren<QLineEdit *>())
            if (e->placeholderText().startsWith(QLatin1String("udp://")))
                e->setText(media("mpts.ts"));
        for (QPushButton *b : dialog.findChildren<QPushButton *>())
            if (b->text() == QLatin1String("Find services"))
                b->click();
        auto *list = dialog.findChild<QListWidget *>();
        QVERIFY(wait([&] { return list->count() == 4; }, 10000));
        const QList<StreamConfig> result = dialog.result();
        QCOMPARE(int(result.size()), 3); // all services, but not "automatic"
        QCOMPARE(result[2].program, 103);
        QVERIFY(result[0].id != result[1].id);
    }

    void dialogsKeepValues()
    {
        Workspace w;
        w.rules.of(AlarmType::Black).threshold = 23;
        w.rules.of(AlarmType::Freeze).enabled = false;
        w.rules.of(AlarmType::HighBitrate).threshold = 12345;
        AppSettings a = settings();
        a.mail.host = QStringLiteral("mail.example.com");
        a.web.password = QStringLiteral(" secret ");
        SettingsDialog dialog(w, a, nullptr);
        dialog.show();
        QVERIFY(!dialog.grab().isNull());
        Workspace w2;
        AppSettings a2;
        dialog.apply(w2, a2);
        QVERIFY(w2.rules == w.rules);
        QCOMPARE(a2.mail.host, a.mail.host);
        a2.save();
        QCOMPARE(AppSettings::load().web.password, a.web.password);
#ifndef Q_OS_WIN // where the profile of the user protects it
        QVERIFY(!(QFile::permissions(QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)).filePath("settings.ini")) & QFile::ReadOther));
#endif

        LayoutDialog layout(Layout::grid(4, 4), nullptr);
        layout.show();
        auto *editor = layout.findChild<LayoutEditor *>();
        const QPoint first(5, 5), second(editor->width() / 2 - 5, editor->height() / 2 - 5);
        QTest::mousePress(editor, Qt::LeftButton, {}, first);
        QTest::mouseMove(editor, second);
        QTest::mouseRelease(editor, Qt::LeftButton, {}, second);
        QCOMPARE(layout.result().cells[0], QRect(0, 0, 2, 2));
    }

    void historyPlot()
    {
        HistoryPlot plot(QStringLiteral("Bit rate"), HistoryPlot::Kind::Line, 0, 1000, formatRate);
        plot.resize(400, 110);
        QVERIFY(!plot.grab().isNull()); // empty
        std::vector<HistoryPlot::Value> values;
        for (int i = 0; i < 300; ++i)
            values.push_back({1000 + i, 4000 + 500.0 * (i % 7)});
        plot.setValues(values);
        const QImage image = plot.grab().toImage();
        int blue = 0;
        for (int x = 0; x < image.width(); ++x)
            for (int y = 0; y < image.height(); ++y)
                blue += image.pixelColor(x, y) == Theme::accent;
        QVERIFY(blue > 200);
    }

    void web()
    {
        MainWindow w(settings());
        w.show();
        w.monitor()->add(config("a", media("clean.ts")));
        w.wall()->add(QStringLiteral("a"));
        QVERIFY(wait([&] { return w.monitor()->stream("a")->stats.pictures > 5; }));
        WebServer server(w.monitor(), [&](int i) { return w.grabWall(i); });
        AppSettings::Web s;
        s.enabled = true;
        s.port = qEnvironmentVariableIntValue("MSM_TEST_PORTS") + 21080;
        s.password = QStringLiteral("pässword");
        QCOMPARE(server.setSettings(s), QString());
        QNetworkAccessManager network;
        const auto get = [&](const QString &path, bool authorized = true) {
            QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(s.port) + path));
            if (authorized)
                request.setRawHeader("Authorization", "Basic " + QByteArray("monitor:pässword").toBase64());
            std::unique_ptr<QNetworkReply> reply(network.get(request));
            QSignalSpy(reply.get(), &QNetworkReply::finished).wait(5000);
            return std::pair(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll());
        };
        QCOMPARE(get("/", false).first, 401);
        QVERIFY(get("/").second.contains("<title>Multi Stream Monitor"));
        QCOMPARE(get("/../../etc/passwd").first, 404);
        QCOMPARE(get("/wall.jpg?wall=7").first, 404);
        const auto [code, jpeg] = get("/wall.jpg");
        QCOMPARE(code, 200);
        QCOMPARE(QImage::fromData(jpeg, "JPEG").size(), w.wall()->size());
        const QJsonObject json = QJsonDocument::fromJson(get("/api/status").second).object();
        const QJsonObject stream = json["streams"].toArray().at(0).toObject();
        QCOMPARE(stream["width"].toInt(), 640);
        QCOMPARE(stream["health"].toString(), QStringLiteral("good"));
        QVERIFY(stream["tr101290"].toObject().contains("PAT error"));
    }

    void mail()
    {
        // A server that only knows what is needed
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QByteArray received;
        bool data = false;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *s = server.nextPendingConnection();
            s->write("220 test\r\n");
            connect(s, &QTcpSocket::readyRead, this, [&, s] {
                while (s->canReadLine()) {
                    const QByteArray line = s->readLine();
                    received += line;
                    if (data) {
                        if (line == ".\r\n") {
                            data = false;
                            s->write("250 ok\r\n");
                        }
                    } else if (line.startsWith("EHLO")) {
                        s->write("250-test\r\n250 AUTH PLAIN\r\n");
                    } else if (line.startsWith("AUTH")) {
                        s->write("235 ok\r\n");
                    } else if (line.startsWith("DATA")) {
                        data = true;
                        s->write("354 go\r\n");
                    } else if (line.startsWith("RCPT TO:<bad")) {
                        s->write("550 no such user\r\n");
                    } else {
                        s->write("250 ok\r\n");
                    }
                }
            });
        });
        AppSettings::Mail m;
        m.host = QStringLiteral("127.0.0.1");
        m.port = server.serverPort();
        m.security = AppSettings::Mail::None;
        m.user = QStringLiteral("u");
        m.password = QStringLiteral("p");
        m.from = QStringLiteral("Monitor <m@example.com>");
        m.to = QStringLiteral("a@example.com, B <b@example.com>");
        QString result = QStringLiteral("nothing");
        const auto send = [&](const QString &subject) {
            result = QStringLiteral("nothing");
            connect(new MailJob(m, subject, QStringLiteral("Text\n.\nmöre"), this), &MailJob::finished, this, [&](const QString &e) { result = e; });
            wait([&] { return result != QLatin1String("nothing"); }, 5000);
        };
        send(QStringLiteral("Alarm\r\nBcc: x@example.com"));
        QCOMPARE(result, QString());
        QVERIFY(received.contains("AUTH PLAIN " + QByteArray("\0u\0p", 4).toBase64()));
        QVERIFY(received.contains("MAIL FROM:<m@example.com>\r\n"));
        QVERIFY(received.contains("RCPT TO:<a@example.com>\r\nRCPT TO:<b@example.com>\r\nDATA\r\n"));
        QVERIFY(!received.contains("\nBcc:")); // the subject cannot add headers
        QVERIFY(received.contains(QStringLiteral("Text\n.\nmöre").toUtf8().toBase64()));
        m.to = QStringLiteral("bad@example.com");
        send(QStringLiteral("x"));
        QVERIFY(result.contains(QLatin1String("550 no such user")));
        m.port = 1;
        send(QStringLiteral("x"));
        QVERIFY(!result.isEmpty());
    }

    void hookAndTrap()
    {
        QTcpServer http;
        QUdpSocket traps;
        QVERIFY(http.listen(QHostAddress::LocalHost) && traps.bind(QHostAddress::LocalHost));
        QByteArray request;
        connect(&http, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *s = http.nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, this, [&, s] {
                request += s->readAll();
                if (request.endsWith('}'))
                    s->write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
            });
        });
        Monitor monitor;
        Notifier notifier(&monitor);
        AppSettings s = settings();
        s.hook = {true, QStringLiteral("http://127.0.0.1:%1/alarm").arg(http.serverPort())};
        s.snmp = {true, QStringLiteral("127.0.0.1"), traps.localPort(), QStringLiteral("public")};
        notifier.setSettings(s);
        LogEvent e = event();
        e.severity = Severity::Warning; // below the limit
        notifier.handle(e);
        notifier.handle(event());
        QVERIFY(wait([&] { return request.endsWith('}') && traps.hasPendingDatagrams(); }, 5000));
        QCOMPARE(int(request.count("POST /alarm")), 1);
        const QJsonObject json = QJsonDocument::fromJson(request.mid(request.indexOf("\r\n\r\n") + 4)).object();
        QCOMPARE(json["stream"].toString(), QStringLiteral("Señal"));
        QCOMPARE(json["state"].toString(), QStringLiteral("raised"));
        QCOMPARE(json["severity"].toString(), QStringLiteral("critical"));
        QByteArray trap(2000, 0);
        trap.resize(traps.readDatagram(trap.data(), trap.size()));
        QVERIFY(trap.contains("no_signal"));
    }
};

QTEST_MAIN(TestUi)
#include "test_ui.moc"
