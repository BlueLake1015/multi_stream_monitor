// Real streams: files, UDP, RTP, SRT, RTMP, HLS. The media come from make_media.py.
#include "Alarm.h"
#include "Helper.h"
#include "AudioOutput.h"
#include "Source.h"

#include <QDir>
#include <QLibrary>
#include <QTemporaryDir>
#include <QTest>

using namespace msm;

class TestStreams : public QObject {
    Q_OBJECT

private:
    static QString media(const char *name) { return QDir(QStringLiteral(MSM_MEDIA_DIR)).filePath(QLatin1String(name)); }
    static std::string path(const char *name) { return media(name).toStdString(); }

    static std::unique_ptr<Helper> launch(const QString &program, const QStringList &arguments)
    {
        return std::make_unique<Helper>(program, arguments);
    }
    static std::unique_ptr<Helper> send(const char *file, const QString &target, const QStringList &more = {})
    {
        return launch(QStringLiteral(MSM_PYTHON), QStringList{QStringLiteral(MSM_SOURCE_DIR "/tests/send_ts.py"), media(file), target, "--loop", "--seconds", "50"} + more);
    }
    // Two builds can be tested at the same time when they get different numbers
    static int port(int number) { return qEnvironmentVariableIntValue("MSM_TEST_PORTS") + 21000 + number; }
    static QString at(const char *before, int number, const char *after = "")
    {
        QString url = QStringLiteral("%1:%2%3").arg(QLatin1String(before)).arg(port(number)).arg(QLatin1String(after));
#ifdef __SANITIZE_THREAD__ // which does not understand how FFmpeg ends its receiving thread
        if (url.startsWith(QLatin1String("udp")) || url.startsWith(QLatin1String("rtp")))
            url += QLatin1String("?fifo_size=0");
#endif
        return url;
    }
    template <typename Condition> static bool wait(Condition condition, int ms = 15000)
    {
        return QTest::qWaitFor(condition, ms);
    }

    struct Watch {
        Source source;
        std::shared_ptr<Channel> channel;
        AlarmTracker tracker;
        AlarmRules rules;
        int program;
        QStringList raised;

        explicit Watch(const std::string &url, int program = 0, ChannelSettings settings = {}, bool loop = true, std::shared_ptr<AudioOutput> audio = nullptr)
            : source({url, loop, {}, true}, std::move(audio)), channel(source.addChannel(program, settings)), program(program)
        {
            channel->setView(320, 180, false);
        }
        // Like the monitor does it
        bool alarm(AlarmType type)
        {
            const SourceStatus s = source.status();
            const TsReport ts = source.tsReport();
            for (const AlarmTransition &t : tracker.update(observe(s, s.transportStream ? &ts : nullptr, channel->stats(), program, rules, DecodeMode::Full, nowUs()), rules, nowUs()))
                if (t.raised)
                    raised.append(QLatin1String(alarmInfo(t.type).id));
            return tracker.state(type).active;
        }
        uint64_t pictures() const { return channel->stats().pictures; }
    };

    // A driver that is only made for these tests stands in for a GPU. Its pictures are plain light grey.
    struct FakeGpu {
        std::array<QLibrary, 2> libraries;
        bool loaded = true;

        FakeGpu(bool refuse, int goodPictures, int goodCopies)
        {
#ifdef Q_OS_WIN
            const char *names[] = {"nvcuda.dll", "nvcuvid.dll"};
#else
            const char *names[] = {"libcuda.so.1", "libnvcuvid.so.1"};
#endif
            // FFmpeg asks for these names and gets what is loaded already
            for (size_t i = 0; i < 2; ++i) {
                libraries[i].setFileName(QStringLiteral("%1/test_gpu/%2").arg(QCoreApplication::applicationDirPath(), QLatin1String(names[i])));
                const auto prepare = reinterpret_cast<void (*)(int, int, int)>(libraries[i].resolve("prepareFakeGpu"));
                if (prepare)
                    prepare(refuse, goodPictures, goodCopies);
                loaded = loaded && prepare;
            }
        }
    };
    static ChannelSettings withGpu()
    {
        ChannelSettings settings;
        settings.hardware = true;
        return settings;
    }
    static bool grey(const Watch &w)
    {
        const auto p = w.channel->picture();
        for (int x = 0; p && x < p->width; x += 8) {
            const uint8_t *pixel = p->pixels.data() + p->stride * (p->height / 2) + x * 4;
            if (std::abs(pixel[0] - 214) > 4 || std::abs(pixel[1] - 214) > 4 || std::abs(pixel[2] - 214) > 4)
                return false;
        }
        return p != nullptr;
    }
    static QString decoder(const Watch &w) { return QString::fromStdString(w.channel->stats().decoder); }

private slots:
    void servicesOfAFile()
    {
        Watch w(path("mpts.ts"), 103);
        const auto second = w.source.addChannel(102, {}); // the same input for two services
        second->setView(1000, 1000, false);
        QVERIFY(wait([&] { return w.pictures() > 20 && second->stats().pictures > 20 && w.channel->picture() && second->picture(); }));
        const ChannelStats s = w.channel->stats();
        QCOMPARE(s.videoCodec, std::string("mpeg2video"));
        QCOMPARE(s.width, 720);
        QCOMPARE(s.aspectWidth, 16);
        QCOMPARE(s.aspectHeight, 9);
        QVERIFY(s.interlaced);
        QVERIFY(std::abs(s.fps - 25) < 0.5);
        QCOMPARE(s.audio.at(0).codec, std::string("ac3"));
        QCOMPARE(w.channel->picture()->width, 320); // the pixels of the clip are not square
        QCOMPARE(w.channel->picture()->height, 180);
        const ChannelStats t = second->stats();
        QCOMPARE(t.width, 640);
        QCOMPARE(int(t.audio.size()), 2);
        QCOMPARE(t.audio[1].language, std::string("ger"));
        QVERIFY(wait([&] { return second->stats().audio[0].levels.momentary > -40 && second->stats().audio[1].levels.silentFor > 0.2; }));
        QCOMPARE(second->picture()->width, 1000);
        const auto programs = w.source.programs();
        QCOMPARE(int(programs.size()), 3);
        QCOMPARE(programs[1].name, std::string("Sport Zwei"));
        QCOMPARE(programs[1].description, std::string("H.264 video, MPEG audio, AAC audio"));
        QCOMPARE(int(t.videoErrors + s.videoErrors), 0);
    }

    void filesRepeatWithoutAGap()
    {
        Watch w(path("clip.mp4")); // 4 seconds
        QVERIFY(wait([&] { return w.pictures() > 5; }));
        const uint64_t before = w.pictures();
        const Micros begin = nowUs();
        while (nowUs() - begin < 9 * Second) { // over two ends
            QVERIFY(!w.alarm(AlarmType::NoVideo));
            QTest::qWait(50);
        }
        const double rate = double(w.pictures() - before) * Second / double(nowUs() - begin);
        QVERIFY2(rate > 27 && rate < 33, qPrintable(QString::number(rate)));
        QVERIFY(w.raised.isEmpty());
    }

    void transportStreamFileRepeats()
    {
        Watch w(path("clean.ts")); // 6 seconds
        QVERIFY(wait([&] { return w.pictures() > 5; }));
        const uint64_t before = w.pictures();
        const Micros begin = nowUs();
        while (nowUs() - begin < 9 * Second) {
            w.alarm(AlarmType::NoSignal);
            QTest::qWait(50);
        }
        const double rate = double(w.pictures() - before) * Second / double(nowUs() - begin);
        QVERIFY2(rate > 22 && rate < 28, qPrintable(QString::number(rate)));
        QVERIFY2(w.raised.isEmpty(), qPrintable(w.raised.join(QLatin1Char(' '))));
        QVERIFY(std::abs(w.source.status().kbps - 2000) < 150);
        const TsReport r = w.source.tsReport();
        for (const TsCheck c : {TsCheck::Continuity, TsCheck::Pat, TsCheck::Pmt, TsCheck::PcrDiscontinuity, TsCheck::Crc})
            QVERIFY2(!r.checks[size_t(c)].count, tsCheckName(c));
    }

    void soundThatHasToBeRecognised()
    {
        Watch w(path("latm.ts"));
        QVERIFY(wait([&] { return w.channel->stats().audio.size() == 2; }));
        QVERIFY(wait([&] {
            const auto audio = w.channel->stats().audio;
            return audio[0].levels.momentary > -40 && audio[1].levels.momentary > -40;
        }));
        QCOMPARE(w.channel->stats().audio[0].codec, std::string("aac_latm"));
        QCOMPARE(w.channel->stats().audio[1].codec, std::string("dts"));
        QVERIFY(wait([&] { return w.pictures() > 5; }));
    }

    void fileEnds()
    {
        Watch w(path("clip.mp4"), 0, {}, false);
        QVERIFY(wait([&] { return w.source.status().state == SourceStatus::State::Ended; }));
        QVERIFY(wait([&] { return w.pictures() >= 118; }, 3000)); // the decoder may keep the last ones
        QVERIFY(!w.alarm(AlarmType::NoSignal));
    }

    void nothingIsLostAtTheStart()
    {
        Watch w(path("clean.ts"), 0, {}, false); // 150 pictures
        QVERIFY(wait([&] { return w.source.status().state == SourceStatus::State::Ended; }));
        wait([&] { return w.pictures() >= 150; }, 3000);
        QVERIFY2(w.pictures() >= 148, qPrintable(QString::number(w.pictures()))); // the decoder may keep the last ones
    }

    void missingFile()
    {
        Watch w("/does/not/exist.ts");
        QVERIFY(wait([&] { return w.alarm(AlarmType::NoSignal); }));
        QVERIFY(!w.tracker.state(AlarmType::NoSignal).detail.empty());
        QCOMPARE(w.raised, QStringList("no_signal"));
    }

    void blackAndSilent()
    {
        Watch w(path("black.ts"));
        w.rules.of(AlarmType::Black).raiseAfter = w.rules.of(AlarmType::Silence).raiseAfter = 2;
        w.rules.of(AlarmType::Freeze).raiseAfter = 2;
        QVERIFY(wait([&] { return w.alarm(AlarmType::Black) && w.alarm(AlarmType::Silence); }));
        QVERIFY(!w.raised.contains(QLatin1String("freeze")));
    }

    void stillAndLoud()
    {
        Watch w(path("still.ts"));
        w.rules.of(AlarmType::Freeze).raiseAfter = w.rules.of(AlarmType::Loud).raiseAfter = 2;
        w.rules.of(AlarmType::Loud).enabled = true;
        QVERIFY(wait([&] { return w.alarm(AlarmType::Freeze) && w.alarm(AlarmType::Loud); }));
        QVERIFY(!w.raised.contains(QLatin1String("black")));
    }

    void aSmallClockIsMotion()
    {
        Watch w(path("clock.ts"));
        w.rules.of(AlarmType::Freeze).raiseAfter = 1;
        QVERIFY(wait([&] { return w.pictures() > 100; }));
        for (int i = 0; i < 20; ++i, QTest::qWait(50))
            QVERIFY(!w.alarm(AlarmType::Freeze));
    }

    void dvbSubtitles()
    {
        Watch w(path("subtitles.ts"));
        QVERIFY(wait([&] { const auto s = w.channel->subtitle(); return s && !s->images.empty(); }));
        const auto shown = w.channel->subtitle();
        const Subtitle::Image &i = shown->images.at(0);
        QVERIFY2(std::abs(i.x - 200 / 720.0) < 0.02 && std::abs(i.y - 480 / 576.0) < 0.02 && std::abs(i.width - 320 / 720.0) < 0.03,
                 qPrintable(QStringLiteral("%1 %2 %3").arg(double(i.x)).arg(double(i.y)).arg(double(i.width))));
        QVERIFY((i.argb.at(i.argb.size() / 2 + size_t(i.columns) / 2) & 0xFFFFFF) > 0xE0E0E0);
        QCOMPARE(w.channel->stats().subtitles.at(0), std::string("dvb_subtitle eng"));
        QVERIFY(wait([&] { const auto s = w.channel->subtitle(); return !s || s->images.empty(); }, 5000)); // it ends in time
    }

    void closedCaptions()
    {
        Watch w(path("captions.ts"));
        QVERIFY(wait([&] { const auto s = w.channel->subtitle(); return s && QString::fromStdString(s->text).contains(QLatin1String("HELLO WORLD")); }));
        QVERIFY(w.channel->stats().captions);
        ChannelSettings off;
        off.subtitles = false;
        w.channel->setSettings(off);
        QVERIFY(!w.channel->subtitle());
    }

    void highDynamicRange()
    {
        Watch w(path("hdr.mkv"));
        QVERIFY(wait([&] { return w.channel->picture() != nullptr; }));
        QCOMPARE(w.channel->stats().transfer, std::string("PQ"));
    }

    void colours()
    {
        Watch w("lavfi:color=c=0x20C040:s=1280x720:r=25,format=yuv420p,setparams=colorspace=bt709:range=tv");
        QVERIFY(wait([&] { return w.channel->picture() != nullptr; }));
        const auto p = w.channel->picture();
        const uint8_t *c = p->pixels.data() + 90 * p->stride + 160 * 4;
        // The filter graph converts to YUV with BT.601, showing uses the flag: exact values are
        // tested with a source that is YUV from the start
        QVERIFY(c[1] > c[0] && c[1] > c[2]);
        Watch white("lavfi:color=c=white:s=1280x720:r=25,format=yuv420p");
        QVERIFY(wait([&] { return white.channel->picture() != nullptr; }));
        const uint8_t *d = white.channel->picture()->pixels.data() + 2000;
        QVERIFY2(d[0] >= 253 && d[1] >= 253 && d[2] >= 253, qPrintable(QStringLiteral("%1 %2 %3").arg(d[0]).arg(d[1]).arg(d[2])));
    }

    void udp()
    {
        auto sender = send("mpts.ts", at("udp://127.0.0.1", 1));
        Watch w(at("udp://127.0.0.1", 1, "").toStdString(), 101);
        QVERIFY(wait([&] { return w.pictures() > 50; }));
        const ChannelStats s = w.channel->stats();
        QCOMPARE(int(s.videoErrors), 0);
        QVERIFY2(s.droppedPictures <= 1, qPrintable(QString::number(s.droppedPictures)));
        QVERIFY(wait([&] { return std::abs(w.source.status().kbps - 8000) < 400; }));
        // The sender goes away and comes back
        sender.reset();
        QVERIFY(wait([&] { return w.alarm(AlarmType::NoSignal); }));
        QCOMPARE(w.raised, QStringList("no_signal"));
        const uint64_t before = w.pictures();
        sender = send("mpts.ts", at("udp://127.0.0.1", 1));
        QVERIFY(wait([&] { return !w.alarm(AlarmType::NoSignal) && w.pictures() > before + 50; }));
        sender.reset();
    }

    void multicastRtpWithLoss()
    {
        auto sender = send("mpts.ts", at("rtp://239.255.77.2", 2), {"--drop", "300"});
        Watch w(at("rtp://127.0.0.1@239.255.77.2", 2, "").toStdString(), 101);
        QVERIFY(wait([&] { return w.source.status().rtpLost >= 3; }));
        QVERIFY(wait([&] { return w.alarm(AlarmType::PacketLoss); }));
        const SourceStatus s = w.source.status();
        const double loss = double(s.rtpLost) / double(s.rtpPackets + s.rtpLost);
        QVERIFY2(loss > 1 / 500.0 && loss < 1 / 200.0, qPrintable(QString::number(loss)));
        QVERIFY(w.source.tsReport().checks[size_t(TsCheck::Continuity)].count > 0);
        QVERIFY(wait([&] { return w.pictures() > 20; }));
        sender.reset();
    }

    void serviceLost()
    {
        Watch w(path("mpts.ts"), 999);
        QVERIFY(wait([&] { return w.alarm(AlarmType::ServiceLost); }));
        QCOMPARE(w.raised, QStringList("service_lost"));
    }

    void srt()
    {
        Watch w(at("srt://127.0.0.1", 3, "?mode=listener&latency=200000").toStdString());
        QTest::qWait(300);
        auto sender = launch(QStringLiteral(MSM_FFMPEG), {"-loglevel", "error", "-nostdin", "-re", "-stream_loop", "3", "-i", media("clean.ts"), "-c", "copy", "-f", "mpegts",
                                                         at("srt://127.0.0.1", 3, "?mode=caller")});
        QVERIFY(wait([&] { return w.pictures() > 50; }));
        QCOMPARE(w.source.status().format, std::string("MPEG-TS over SRT"));
        sender.reset();
        QVERIFY(wait([&] { return w.alarm(AlarmType::NoSignal); }));
    }

    void srtWithoutAnswer()
    {
        for (int i = 0; i < 6; ++i) { // ends while it connects, on threads that are used again
            Watch a(at("srt://127.0.0.1", 7).toStdString()), b(at("srt://127.0.0.1", 8, "?mode=listener").toStdString());
            QTest::qWait(300);
        }
        Watch c(at("srt://127.0.0.1", 7).toStdString());
        QVERIFY(wait([&] { return c.alarm(AlarmType::NoSignal) && c.source.status().reconnects >= 1; }));
    }

    void rtmp()
    {
        auto server = launch(QStringLiteral(MSM_FFMPEG), {"-loglevel", "error", "-nostdin", "-re", "-stream_loop", "5", "-i", media("clip.mp4"), "-c", "copy", "-f", "flv", "-listen", "1",
                                                         at("rtmp://127.0.0.1", 4, "/live/test")});
        QTest::qWait(800);
        Watch w(at("rtmp://127.0.0.1", 4, "/live/test").toStdString());
        QVERIFY(wait([&] { return w.pictures() > 30 && w.channel->stats().audio.size() == 1; }));
        QCOMPARE(w.source.status().format, std::string("RTMP"));
        server.reset();
    }

    void hlsAndHttp()
    {
        auto server = launch(QStringLiteral(MSM_PYTHON), {"-m", "http.server", QString::number(port(5)), "--bind", "127.0.0.1", "--directory", QStringLiteral(MSM_MEDIA_DIR)});
        QTest::qWait(800);
        Watch hls(at("http://127.0.0.1", 5, "/hls/index.m3u8").toStdString()), ts(at("http://127.0.0.1", 5, "/clean.ts").toStdString());
        QVERIFY(wait([&] { return hls.pictures() > 50 && ts.pictures() > 50; }));
        QCOMPARE(hls.source.status().format, std::string("HLS"));
        QCOMPARE(ts.source.status().format, std::string("MPEG-TS over HTTP"));
        QVERIFY(ts.source.status().transportStream);
        server.reset();
    }

    void recording()
    {
        QTemporaryDir dir;
        for (const char *name : {"clean.ts", "clip.mp4"}) {
            const bool isTs = std::string(name) == "clean.ts";
            const std::string file = dir.filePath(isTs ? "r.ts" : "r.mkv").toStdString();
            {
                Watch w(path(name));
                QVERIFY(wait([&] { return w.pictures() > 5; }));
                std::string error;
                QVERIFY2(w.channel->startRecording(file, error), error.c_str());
                QTest::qWait(3000);
                QVERIFY(w.channel->recordedBytes() > 10000);
                w.channel->stopRecording();
                QCOMPARE(w.channel->recordedBytes(), int64_t(-1));
            }
            Watch r(file, 0, {}, false);
            QVERIFY(wait([&] { return r.source.status().state == SourceStatus::State::Ended; }));
            wait([&] { return r.pictures() > 45; }, 3000); // reading is ahead of showing
            QVERIFY2(r.pictures() > 45 && r.pictures() < 130,
                     qPrintable(QStringLiteral("%1: %2 pictures, %3 bytes, %4 kbit/s, %5").arg(QLatin1String(name)).arg(r.pictures())
                                    .arg(QFileInfo(QString::fromStdString(file)).size()).arg(r.channel->stats().videoKbps)
                                    .arg(QString::fromStdString(r.channel->stats().videoCodec))));
            QCOMPARE(int(r.channel->stats().videoErrors), 0);
            QCOMPARE(int(r.channel->stats().audio.size()), 1);
        }
        std::string error;
        Watch none("/does/not/exist.ts");
        QVERIFY(!none.channel->startRecording(dir.filePath("x.ts").toStdString(), error));
        QVERIFY(!error.empty());
    }

    void sound()
    {
        const auto audio = std::make_shared<AudioOutput>();
        Watch w(path("clean.ts"), 0, {}, true, audio);
        QVERIFY(wait([&] { return w.pictures() > 20; }));
        audio->takePeak();
        QTest::qWait(300);
        QCOMPARE(audio->takePeak(), 0.0f); // nobody listens
        audio->select(w.channel.get());
        if (!wait([&] { return audio->takePeak() > 0.03f; }, 4000))
            QSKIP("no audio device");
        audio->setMuted(true);
        QTest::qWait(300);
        audio->takePeak();
        QTest::qWait(300);
        QCOMPARE(audio->takePeak(), 0.0f);
        audio->setAlarmTone(true); // cannot be muted
        QVERIFY(wait([&] { return audio->takePeak() > 0.2f; }, 4000));
        audio->select(nullptr);
    }

    void startAndStopQuickly()
    {
        for (int i = 0; i < 25; ++i) {
            Watch w(path(i % 2 ? "mpts.ts" : "clip.mp4"), i % 2 ? 101 + i % 3 : 0);
            QTest::qWait(i * 15);
        }
    }

    void decodeModes()
    {
        ChannelSettings settings;
        settings.mode = DecodeMode::KeyFrames;
        settings.hardware = true; // falls back to software where there is no GPU
        Watch w(path("clean.ts"), 0, settings);
        QVERIFY(wait([&] { return w.pictures() >= 4; })); // one per second
        QVERIFY(w.channel->stats().fps < 5);
        settings.mode = DecodeMode::Fast; // while it runs
        w.channel->setSettings(settings);
        QVERIFY(wait([&] { return w.pictures() > 60; }));
    }

    void gpuDecodes_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("name");
        QTest::newRow("H.264") << "clean.ts" << "h264, cuda";
        QTest::newRow("AV1") << "av1.mkv" << "av1, cuda"; // the usual decoder is dav1d
        QTest::newRow("MPEG-2, interlaced") << "mpts.ts" << "mpeg2video, cuda";
    }
    void gpuDecodes()
    {
        const FakeGpu gpu(false, -1, -1);
        QVERIFY(gpu.loaded);
        QFETCH(QString, file);
        Watch w(media(qPrintable(file)).toStdString(), file == "mpts.ts" ? 103 : 0, withGpu());
        QVERIFY(wait([&] { return w.pictures() > 30; }));
        QTEST(decoder(w), "name");
        QVERIFY(grey(w));
        QCOMPARE(int(w.channel->stats().videoErrors), 0);
        QCOMPARE(w.channel->stats().pixelFormat, std::string("nv12"));
        w.channel->setSettings({}); // switched off while it runs
        QVERIFY(wait([&] { return !decoder(w).contains(QLatin1String("cuda")) && w.pictures() > 60 && !grey(w); }));
    }

    void gpuRefuses_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("name");
        QTest::newRow("H.264") << "clean.ts" << "h264";
        QTest::newRow("AV1") << "av1.mkv" << "libdav1d";
    }
    void gpuRefuses()
    {
        const FakeGpu gpu(true, -1, -1);
        QVERIFY(gpu.loaded);
        QFETCH(QString, file);
        Watch w(media(qPrintable(file)).toStdString(), 0, withGpu(), false); // 150 pictures
        QVERIFY(wait([&] { return w.source.status().state == SourceStatus::State::Ended; }));
        wait([&] { return w.pictures() >= 150; }, 3000);
        QVERIFY2(w.pictures() >= 148, qPrintable(QString::number(w.pictures()))); // nothing is lost
        QTEST(decoder(w), "name");
        QVERIFY(!grey(w));
        QCOMPARE(int(w.channel->stats().videoErrors), 0);
    }

    void gpuFails_data()
    {
        QTest::addColumn<int>("goodPictures");
        QTest::addColumn<int>("goodCopies");
        QTest::newRow("does not decode any more") << 60 << -1;
        QTest::newRow("cannot copy any more") << -1 << 120; // two parts of each picture
        QTest::newRow("never could copy") << -1 << 0;
    }
    void gpuFails()
    {
        QFETCH(int, goodPictures);
        QFETCH(int, goodCopies);
        const FakeGpu gpu(false, goodPictures, goodCopies);
        QVERIFY(gpu.loaded);
        Watch w(path("clean.ts"), 0, withGpu());
        if (goodCopies)
            QVERIFY(wait([&] { return decoder(w) == QLatin1String("h264, cuda") && grey(w); }));
        QVERIFY(wait([&] { return decoder(w) == QLatin1String("h264") && w.channel->picture() && !grey(w); }));
        const uint64_t before = w.pictures();
        QVERIFY(wait([&] { w.alarm(AlarmType::NoVideo); return w.pictures() > before + 50; }));
        QVERIFY2(!w.raised.contains(QLatin1String("no_video")), qPrintable(w.raised.join(QLatin1Char(' '))));
    }
};

QTEST_GUILESS_MAIN(TestStreams)
#include "test_streams.moc"
