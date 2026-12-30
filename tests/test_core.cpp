// Everything that needs neither a network nor a decoder
#include "Alarm.h"
#include "AudioMeter.h"
#include "EventLog.h"
#include "FFmpeg.h"
#include "Layout.h"
#include "Notifier.h"
#include "PlayClock.h"
#include "SiText.h"
#include "TsAnalyzer.h"
#include "VideoAnalyzer.h"
#include "Workspace.h"

#include <QTest>

#include <cmath>
#include <numbers>

using namespace msm;
using Bytes = std::vector<uint8_t>;

// Writes transport stream packets
class TsWriter {
public:
    Bytes out;

    void packet(int pid, const Bytes &payload, bool start, int64_t pcr = -1, bool scrambled = false)
    {
        Bytes p{0x47, uint8_t((start ? 0x40 : 0) | pid >> 8), uint8_t(pid), 0};
        const size_t room = 184 - payload.size();
        int control = 0x10;
        if (room) {
            control = payload.empty() ? 0x20 : 0x30;
            p.push_back(uint8_t(room - 1));
            if (room > 1) {
                p.push_back(pcr >= 0 ? 0x10 : 0);
                if (pcr >= 0) {
                    const int64_t base = pcr / 300;
                    const int ext = int(pcr % 300);
                    for (const int64_t b : {base >> 25, base >> 17, base >> 9, base >> 1, (base & 1) << 7 | 0x7E | ext >> 8, int64_t(ext)})
                        p.push_back(uint8_t(b));
                }
                while (p.size() < 4 + room)
                    p.push_back(0xFF);
            }
        }
        int &counter = counters_[pid];
        p[3] = uint8_t(control | (scrambled ? 0x80 : 0) | counter);
        if (!payload.empty())
            counter = (counter + 1) & 15;
        p.insert(p.end(), payload.begin(), payload.end());
        out.insert(out.end(), p.begin(), p.end());
    }

    // s: the section from the table id, with any length and without its checksum
    void section(int pid, Bytes s, bool damaged = false)
    {
        const size_t length = s.size() - 3 + 4;
        s[1] = uint8_t((s[1] & 0xF0) | length >> 8);
        s[2] = uint8_t(length);
        const uint32_t crc = TsAnalyzer::crc32(s.data(), s.size()) + damaged;
        for (int shift = 24; shift >= 0; shift -= 8)
            s.push_back(uint8_t(crc >> shift));
        s.insert(s.begin(), 0); // pointer
        for (size_t at = 0; at < s.size(); at += 184) {
            Bytes part(s.begin() + std::ptrdiff_t(at), s.begin() + std::ptrdiff_t(std::min(at + 184, s.size())));
            part.resize(184, 0xFF);
            packet(pid, part, at == 0);
        }
    }

    void pat(std::initializer_list<std::pair<int, int>> services, int version = 0)
    {
        Bytes s{0, 0xB0, 0, 0x12, 0x34, uint8_t(0xC1 | version << 1), 0, 0};
        for (const auto &[id, pid] : services)
            for (const int b : {id >> 8, id, 0xE0 | pid >> 8, pid})
                s.push_back(uint8_t(b));
        section(0, s);
    }

    struct Es {
        int type, pid;
        Bytes descriptors;
    };
    void pmt(int pid, int service, int pcrPid, const std::vector<Es> &streams, int version = 0)
    {
        Bytes s{2, 0xB0, 0, uint8_t(service >> 8), uint8_t(service), uint8_t(0xC1 | version << 1), 0, 0, uint8_t(0xE0 | pcrPid >> 8), uint8_t(pcrPid), 0xF0, 0};
        for (const Es &e : streams) {
            for (const int b : {e.type, 0xE0 | e.pid >> 8, e.pid, 0xF0, int(e.descriptors.size())})
                s.push_back(uint8_t(b));
            s.insert(s.end(), e.descriptors.begin(), e.descriptors.end());
        }
        section(pid, s);
    }

    void pes(int pid, int64_t pcr = -1)
    {
        Bytes p{0, 0, 1, 0xE0, 0, 0, 0x80, 0x80, 5, 0x21, 0, 1, 0, 1};
        p.resize(100, 0);
        packet(pid, p, true, pcr);
    }

    void null() { packet(0x1FFF, Bytes(184, 0xFF), false); }
    Bytes take() { return std::exchange(out, {}); }

private:
    std::map<int, int> counters_;
};

static Bytes text(const char *t) { return Bytes(t, t + std::strlen(t)); }
static Bytes join(std::initializer_list<Bytes> parts)
{
    Bytes all;
    for (const Bytes &p : parts)
        all.insert(all.end(), p.begin(), p.end());
    return all;
}
static uint64_t errors(const TsAnalyzer &a, TsCheck check) { return a.report().checks[size_t(check)].count; }

class TestCore : public QObject {
    Q_OBJECT

private:
    // A minimal valid stream of one service for some seconds, in steps of 20 ms
    static void run(TsAnalyzer &a, TsWriter &w, Micros &now, double seconds, std::function<void(int)> each = {})
    {
        for (int i = 0; i < int(seconds * 50); ++i, now += 20 * Milli) {
            if (i % 10 == 0) {
                w.pat({{1, 0x100}});
                w.pmt(0x100, 1, 0x101, {{0x1B, 0x101, {}}, {0x0F, 0x102, {0x0A, 4, 'e', 'n', 'g', 0}}});
            }
            w.pes(0x101, now * 27);
            w.pes(0x102);
            w.null();
            if (each)
                each(i);
            const Bytes data = w.take();
            a.feed(data.data(), data.size(), now);
        }
    }

private slots:
    void siText()
    {
        const auto decode = [](const Bytes &b) { return QString::fromStdString(decodeDvbText(b.data(), b.size())).normalized(QString::NormalizationForm_C); };
        QCOMPARE(decode(text("BBC ONE")), QStringLiteral("BBC ONE"));
        QCOMPARE(decode({'T', 0xC2, 'e', 'l', 0xC2, 'e'}), QStringLiteral("Télé"));             // ISO 6937: the accent comes first
        QCOMPARE(decode({0x05, 'K', 0xF6, 'l', 'n'}), QStringLiteral("Köln"));                  // ISO 8859-9
        QCOMPARE(decode({0x01, 0xBF, 0xE0, 0xD8}), QStringLiteral("При"));                      // ISO 8859-5
        QCOMPARE(decode({0x10, 0, 2, 0xA3}), QStringLiteral("Ł"));                              // ISO 8859-2, long form
        QCOMPARE(decode({0x15, 0xE4, 0xB8, 0xAD}), QStringLiteral("中"));                       // UTF-8
        QCOMPARE(decode({0x11, 0x4E, 0x2D, 0xE0, 0x8A, 0x00, 'x'}), QStringLiteral("中 x"));    // UCS-2 with a line break
        QCOMPARE(decode({0x86, 'A', 0x87, 'B'}), QStringLiteral("AB"));                         // emphasis
        QCOMPARE(decode({}), QString());
    }

    void tables()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        w.pat({{101, 0x100}, {102, 0x200}});
        w.pmt(0x100, 101, 0x101, {{0x1B, 0x101, {}}, {0x06, 0x102, {0x6A, 1, 0, 0x0A, 4, 'd', 'e', 'u', 0}}, {0x06, 0x103, {0x59, 8, 'e', 'n', 'g', 0x10, 0, 1, 0, 1}}});
        w.pmt(0x200, 102, 0x201, {{0x24, 0x201, {0x09, 4, 0x18, 0x17, 0xE4, 0}}, {0x86, 0x202, {}}});
        w.section(0x11, join({{0x42, 0xF0, 0, 0x12, 0x34, 0xC1, 0, 0, 0, 1, 0xFF},
                              {0, 101, 0xFC, 0x80, 14, 0x48, 12, 0x01, 3}, text("MSP"), {6}, text("News 1")}));
        w.section(0x10, join({{0x40, 0xF0, 0, 0, 1, 0xC1, 0, 0, 0xF0, 7, 0x40, 5}, text("Astra"), {0xF0, 0}}));
        // Present event: 2026-12-29 20:15:00 UTC, 01:30:00
        const auto eit = [](int number, const Bytes &name) {
            Bytes event = join({{0x4D, uint8_t(5 + name.size()), 'e', 'n', 'g', uint8_t(name.size())}, name, {0}});
            return join({{0x4E, 0xF0, 0, 0, 101, 0xC1, uint8_t(number), 1, 0x12, 0x34, 0, 1, 1, 0x4E, 0, 5, 0xEF, 0xDB, 0x20, 0x15, 0, 1, 0x30, 0,
                          uint8_t(0x80), uint8_t(event.size())}, event});
        };
        w.section(0x12, eit(0, text("Evening News")));
        w.section(0x12, eit(1, text("Weather")));
        w.packet(0x14, [] { Bytes b{0, 0x70, 0x70, 5, 0xEF, 0xDB, 0x20, 0x16, 0x30}; b.resize(184, 0xFF); return b; }(), true);
        const Bytes data = w.take();
        // Cut into odd pieces: packets do not have to be aligned with reads
        for (size_t at = 0; at < data.size(); at += 1000)
            a.feed(data.data() + at, std::min<size_t>(1000, data.size() - at), Second);

        const TsReport r = a.report();
        QVERIFY(r.synced);
        QCOMPARE(int(r.transportId), 0x1234);
        QCOMPARE(r.network, std::string("Astra"));
        QCOMPARE(int(r.services.size()), 2);
        const TsService &s = *r.service(101);
        QCOMPARE(s.name, std::string("News 1"));
        QCOMPARE(s.provider, std::string("MSP"));
        QCOMPARE(s.now.name, std::string("Evening News"));
        QCOMPARE(s.next.name, std::string("Weather"));
        QCOMPARE(s.now.duration, 5400);
        QCOMPARE(QDateTime::fromSecsSinceEpoch(s.now.start).toUTC().toString(Qt::ISODate), QStringLiteral("2026-12-29T20:15:00Z"));
        QCOMPARE(QDateTime::fromSecsSinceEpoch(r.utc).toUTC().toString(Qt::ISODate), QStringLiteral("2026-12-29T20:16:30Z"));
        QCOMPARE(int(s.pids.size()), 3);
        QCOMPARE(r.pid(0x102)->kind, std::string("AC-3 audio"));
        QCOMPARE(r.pid(0x102)->language, std::string("deu"));
        QCOMPARE(r.pid(0x103)->kind, std::string("DVB subtitles"));
        QCOMPARE(r.pid(0x201)->kind, std::string("HEVC video"));
        QCOMPARE(r.pid(0x202)->kind, std::string("SCTE 35"));
        QVERIFY(!s.encrypted);
        QVERIFY(r.service(102)->encrypted);
        for (const auto &c : r.checks)
            QCOMPARE(int(c.count), 0);
    }

    void cleanStreamHasNoErrors()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        Micros now = Second;
        run(a, w, now, 12);
        const TsReport r = a.report();
        for (int i = 0; i < kTsChecks; ++i)
            QVERIFY2(!r.checks[size_t(i)].count, tsCheckName(TsCheck(i)));
        // 3 packets every 20 ms and 2 tables every 200 ms
        QVERIFY(std::abs(r.kbps - (150 + 10) * 188 * 8 / 1000.0) < 10);
        QVERIFY(std::abs(r.nullKbps - 50 * 188 * 8 / 1000.0) < 3);
        QVERIFY(r.services[0].delayFactorMs < 0.1);
    }

    void continuity()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        Micros now = Second;
        run(a, w, now, 1);
        // One packet lost
        w.pes(0x102);
        w.take();
        run(a, w, now, 1);
        QCOMPARE(int(errors(a, TsCheck::Continuity)), 1);
        QCOMPARE(int(a.report().pid(0x102)->continuityErrors), 1);
        // The same packet twice is allowed, three times is not
        w.pes(0x102);
        Bytes one = w.take();
        for (int i = 0; i < 2; ++i)
            a.feed(one.data(), one.size(), now);
        QCOMPARE(int(errors(a, TsCheck::Continuity)), 1);
        a.feed(one.data(), one.size(), now);
        QCOMPARE(int(errors(a, TsCheck::Continuity)), 2);
        a.resetCounters();
        QCOMPARE(int(errors(a, TsCheck::Continuity)), 0);
    }

    void damage()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        Micros now = Second;
        run(a, w, now, 1);
        w.section(0x11, {0x42, 0xF0, 0, 0, 1, 0xC1, 0, 0, 0, 1, 0xFF}, true);
        w.pes(0x101);
        w.out[188 * 1 + 1] |= 0x80; // transport error indicator
        Bytes data = w.take();
        a.feed(data.data(), data.size(), now);
        QCOMPARE(int(errors(a, TsCheck::Crc)), 1);
        QCOMPARE(int(errors(a, TsCheck::Transport)), 1);
        // One wrong sync byte is an error, two in a row a loss of synchronisation
        run(a, w, now, 0.1, [&](int i) { if (i == 0) w.out[188 * 2] = 0; });
        QCOMPARE(int(errors(a, TsCheck::SyncByte)), 1);
        QCOMPARE(int(errors(a, TsCheck::SyncLoss)), 0);
        const Bytes garbage(5000, 0x11);
        a.feed(garbage.data(), garbage.size(), now);
        QCOMPARE(int(errors(a, TsCheck::SyncLoss)), 1);
        QVERIFY(!a.report().synced);
        run(a, w, now, 1);
        QVERIFY(a.report().synced);
    }

    void intervals()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        Micros now = Second;
        run(a, w, now, 1);
        // No PAT, PMT and audio for six seconds, a PCR only every 160 ms
        for (int i = 0; i < 300; ++i, now += 20 * Milli) {
            w.pes(0x101, i % 8 ? -1 : now * 27);
            const Bytes data = w.take();
            a.feed(data.data(), data.size(), now);
        }
        const TsReport r = a.report();
        QVERIFY(r.checks[size_t(TsCheck::Pat)].count >= 10);
        QVERIFY(r.checks[size_t(TsCheck::Pmt)].count >= 10);
        QCOMPARE(int(r.checks[size_t(TsCheck::Pid)].count), 1);
        QVERIFY(r.pid(0x102)->missing);
        QVERIFY(!r.pid(0x101)->missing);
        QVERIFY(r.checks[size_t(TsCheck::PcrRepetition)].count >= 35);
        QCOMPARE(int(r.checks[size_t(TsCheck::PcrDiscontinuity)].count), 0);
        QVERIFY(r.checks[size_t(TsCheck::Pts)].count >= 5);
        run(a, w, now, 0.2);
        QVERIFY(!a.report().pid(0x102)->missing);
        // The clock jumps by ten seconds
        const uint64_t before = errors(a, TsCheck::PcrDiscontinuity);
        w.pes(0x101, (now + 10 * Second) * 27);
        const Bytes data = w.take();
        a.feed(data.data(), data.size(), now);
        QCOMPARE(errors(a, TsCheck::PcrDiscontinuity), before + 1);
    }

    void outageIsNotManyErrors()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        Micros now = Second;
        run(a, w, now, 2);
        now += 20 * Second;
        run(a, w, now, 2);
        const TsReport r = a.report();
        for (const TsCheck c : {TsCheck::Pat, TsCheck::Pmt, TsCheck::Pid, TsCheck::Pts})
            QVERIFY2(!r.checks[size_t(c)].count, tsCheckName(c));
    }

    void pcrWrap()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Pcr);
        TsWriter w;
        const int64_t range = (int64_t(1) << 33) * 300;
        int64_t pcr = range - 27000000 * 2;
        for (int i = 0; i < 200; ++i, pcr = (pcr + 27000 * 20) % range) {
            if (i % 10 == 0) {
                w.pat({{1, 0x100}});
                w.pmt(0x100, 1, 0x101, {{0x1B, 0x101, {}}});
            }
            w.pes(0x101, pcr);
            const Bytes data = w.take();
            a.feed(data.data(), data.size(), 0); // all at once: the stream has its own time
        }
        const TsReport r = a.report();
        QCOMPARE(int(r.checks[size_t(TsCheck::PcrDiscontinuity)].count), 0);
        QCOMPARE(int(r.checks[size_t(TsCheck::Pat)].count), 0);
        QVERIFY(std::abs(r.kbps - 60 * 188 * 8 / 1000.0) < 5);
    }

    void scrambling()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        Micros now = Second;
        run(a, w, now, 4, [&](int) { w.packet(0x102, Bytes(184, 0x55), false, -1, true); });
        const TsReport r = a.report();
        QVERIFY(r.pid(0x102)->scrambled);
        QVERIFY(r.checks[size_t(TsCheck::Cat)].count >= 1);
    }

    void pmtChange()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        Micros now = Second;
        w.pat({{1, 0x100}, {2, 0x200}});
        w.pmt(0x100, 1, 0x101, {{0x1B, 0x101, {}}, {0x03, 0x102, {}}});
        w.pmt(0x100, 1, 0x105, {{0x24, 0x105, {}}}, 1);
        w.pat({{1, 0x100}}, 1);
        w.null();
        const Bytes data = w.take();
        a.feed(data.data(), data.size(), now);
        const TsReport r = a.report();
        QCOMPARE(int(r.services.size()), 1);
        QVERIFY(r.services[0].hasPmt);
        QCOMPARE(int(r.services[0].pids.size()), 1);
        QCOMPARE(r.pid(0x105)->kind, std::string("HEVC video"));
        QCOMPARE(int(r.pid(0x101)->program), 0);
    }

    void splices()
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        w.pat({{1, 0x100}});
        w.pmt(0x100, 1, 0x101, {{0x1B, 0x101, {}}, {0x86, 0x120, {0x05, 4, 'C', 'U', 'E', 'I'}}});
        // splice_insert, event 7, out of network, 30 seconds
        const Bytes insert{0xFC, 0x30, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xF0, 0x14, 0x05, 0, 0, 0, 7, 0x7F, 0xEF, 0xFE, 0x12, 0x34, 0x56, 0x78,
                           0xFE, 0x00, 0x29, 0x32, 0xE0, 0, 1, 1, 1, 0, 0};
        w.section(0x120, insert);
        w.section(0x120, insert); // repeated
        // time_signal with a segmentation descriptor: provider placement opportunity start, 60 seconds
        w.section(0x120, {0xFC, 0x30, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xF0, 0x05, 0x06, 0xFE, 0x12, 0x34, 0x56, 0x78, 0, 22,
                          0x02, 20, 'C', 'U', 'E', 'I', 0, 0, 0, 9, 0x7F, 0xFF, 0, 0, 0x52, 0x65, 0xC0, 0, 0, 0x34, 1, 1});
        w.section(0x120, {0xFC, 0x30, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xF0, 0, 0, 0, 0}); // splice_null
        const Bytes data = w.take();
        a.feed(data.data(), data.size(), Second);
        const TsReport r = a.report();
        QCOMPARE(int(r.checks[size_t(TsCheck::Crc)].count), 0);
        QCOMPARE(int(r.splices.size()), 2);
        QCOMPARE(r.splices[0].command, std::string("splice_insert"));
        QCOMPARE(int(r.splices[0].program), 1);
        QCOMPARE(int(r.splices[0].eventId), 7);
        QVERIFY(r.splices[0].out);
        QCOMPARE(r.splices[0].duration, 30.0);
        QCOMPARE(r.splices[1].text, std::string("provider placement opportunity start, 60.0 s (event 9)"));
        QVERIFY(r.splices[1].out);
    }

    void randomData() // must not crash; the sanitizers look closer
    {
        TsAnalyzer a(TsAnalyzer::Clock::Arrival);
        TsWriter w;
        w.pat({{1, 0x100}, {2, 0x200}});
        w.pmt(0x100, 1, 0x101, {{0x86, 0x120, {}}, {0x06, 0x102, {0x59, 0}}});
        const Bytes head = w.take();
        a.feed(head.data(), head.size(), Second);
        uint32_t random = 1;
        const auto next = [&] { return random = random * 1664525 + 1013904223, random >> 16; };
        const int pids[] = {0, 1, 0x10, 0x11, 0x12, 0x14, 0x100, 0x120, 0x1FFB};
        const int tables[] = {0, 2, 0x40, 0x42, 0x4E, 0x70, 0x73, 0xC8, 0xFC};
        for (int i = 0; i < 20000; ++i) {
            Bytes s(4 + next() % 170);
            for (uint8_t &b : s)
                b = uint8_t(next());
            s[0] = uint8_t(tables[next() % 9]); // with a valid checksum, so that the parsers see it
            w.section(pids[next() % 9], s);
            const Bytes data = w.take();
            a.feed(data.data(), data.size(), Second + i * 100);
        }
        a.report();
    }

    void timeline()
    {
        Timeline t;
        Timeline::Stream video, audio;
        QCOMPARE(t.map(video, 1400000), Micros(1400000));
        QCOMPARE(t.map(audio, 1000000), Micros(1000000));
        QVERIFY(t.map(video, 11400000) < 1500000); // a jump
        // The file starts again: video first, sound with the same offset
        Timeline u;
        Timeline::Stream v, s;
        Micros lastVideo = 0, lastAudio = 0;
        for (int i = 0; i <= 250; ++i) {
            lastVideo = u.map(v, 1400000 + i * 40000);
            lastAudio = u.map(s, 1300000 + i * 40000);
        }
        const Micros v2 = u.map(v, 1400000), a2 = u.map(s, 1300000);
        QVERIFY(v2 > lastVideo && v2 - lastVideo < 100000);
        QVERIFY(a2 > lastAudio && a2 - lastAudio < 100000);
        QCOMPARE(v2 - a2, lastVideo - lastAudio);
        // The 33 bit counter overflows
        const Micros wrap = (int64_t(1) << 33) * 100 / 9;
        Timeline x;
        Timeline::Stream y;
        const Micros end = x.map(y, wrap - 20000), after = x.map(y, 20000);
        QVERIFY(after > end && after - end <= 40000);
    }

    void playClock()
    {
        PlayClock c(true, 500 * Milli);
        QCOMPARE(c.due(0), NoTime);
        Micros now = 100 * Second;
        c.arrived(0, now);
        QCOMPARE(c.due(0), now + 500 * Milli);
        // Sound that arrives with older timestamps moves everything back
        c.arrived(-800 * Milli, now);
        QVERIFY(c.due(-800 * Milli) >= now + 40 * Milli);
        // The source sends 1 % too fast for minutes: the delay must not grow with it
        Micros media = 0;
        for (int i = 0; i < 20000; ++i) {
            now += 10 * Milli;
            media += 10100;
            c.arrived(media, now);
        }
        QVERIFY2(c.due(media) - now < 1500 * Milli, qPrintable(QString::number(c.due(media) - now)));
        QVERIFY(c.due(media) - now > 200 * Milli);
        // 1 % too slow
        for (int i = 0; i < 20000; ++i) {
            now += 10 * Milli;
            media += 9900;
            c.arrived(media, now);
            QVERIFY(c.due(media) >= now + 30 * Milli);
        }
    }

    void loudness_data()
    {
        QTest::addColumn<int>("rate");
        QTest::newRow("48000") << 48000;
        QTest::newRow("44100") << 44100;
        QTest::newRow("32000") << 32000;
    }

    void loudness() // the first cases of EBU Tech 3341
    {
        QFETCH(int, rate);
        const auto sine = [&](AudioMeter &m, double db, double seconds, bool opposite = false) {
            std::vector<float> samples(size_t(rate / 10) * 2);
            const double amplitude = std::pow(10, db / 20);
            int64_t n = 0;
            for (int block = 0; block < int(seconds * 10); ++block) {
                for (size_t i = 0; i < samples.size() / 2; ++i, ++n) {
                    samples[i * 2] = float(amplitude * std::sin(2 * std::numbers::pi * 1000 * double(n) / rate));
                    samples[i * 2 + 1] = opposite ? -samples[i * 2] : samples[i * 2];
                }
                m.process(samples.data(), int(samples.size() / 2), 2, rate);
            }
        };
        AudioMeter m;
        sine(m, -23, 20);
        QVERIFY2(std::abs(m.levels().momentary + 23) < 0.1, qPrintable(QString::number(m.levels().momentary)));
        QVERIFY(std::abs(m.levels().shortTerm + 23) < 0.1);
        QVERIFY(std::abs(m.levels().integrated + 23) < 0.1);
        QVERIFY(std::abs(m.levels().peak[0] + 23) < 0.1);
        QVERIFY(std::abs(m.levels().rms[1] + 26) < 0.1);
        QVERIFY(m.levels().correlation > 0.99f);
        QCOMPARE(m.levels().silentFor, 0.0);
        AudioMeter gated; // the quiet parts do not count
        sine(gated, -36, 10);
        sine(gated, -23, 60);
        sine(gated, -36, 10);
        QVERIFY2(std::abs(gated.levels().integrated + 23) < 0.1, qPrintable(QString::number(gated.levels().integrated)));
        AudioMeter phase;
        sine(phase, -20, 1, true);
        QVERIFY(phase.levels().correlation < -0.99f);
    }

    void silenceAndOverload()
    {
        AudioMeter m;
        m.setThresholds(-60, -1);
        std::vector<float> samples(4800 * 2, 0.0005f); // -66 dBFS
        for (int i = 0; i < 30; ++i)
            m.process(samples.data(), 4800, 2, 48000);
        QVERIFY(std::abs(m.levels().silentFor - 3) < 0.01);
        std::fill(samples.begin(), samples.end(), 0.99f);
        for (int i = 0; i < 30; ++i)
            m.process(samples.data(), 4800, 2, 48000);
        QCOMPARE(m.levels().silentFor, 0.0);
        QVERIFY(m.levels().overloadFor > 2.9);
        std::vector<float> many(480 * 10, 0.1f); // more channels than there are meters
        m.process(many.data(), 480, 10, 48000);
        QCOMPARE(m.levels().channels, kMeterChannels);
        samples[0] = NAN;
        m.process(samples.data(), 4800, 2, 48000);
        QVERIFY(std::isfinite(m.levels().momentary));
    }

    void pictures_data()
    {
        QTest::addColumn<int>("format");
        QTest::newRow("yuv420p") << int(AV_PIX_FMT_YUV420P);
        QTest::newRow("yuv422p10") << int(AV_PIX_FMT_YUV422P10LE);
        QTest::newRow("p010") << int(AV_PIX_FMT_P010LE);
        QTest::newRow("rgb24") << int(AV_PIX_FMT_RGB24);
    }

    void pictures()
    {
        QFETCH(int, format);
        FramePtr f(av_frame_alloc());
        f->format = format;
        f->width = 640;
        f->height = 360;
        QVERIFY(av_frame_get_buffer(f.get(), 0) >= 0);
        const auto *d = av_pix_fmt_desc_get(AVPixelFormat(format));
        const bool rgb = d->flags & AV_PIX_FMT_FLAG_RGB;
        const auto put = [&](int x, int y, int value) { // 8 bit luma
            for (int c = 0; c < (rgb ? 3 : 1); ++c) {
                const auto &k = d->comp[c];
                uint8_t *p = f->data[k.plane] + y * f->linesize[k.plane] + x * k.step + k.offset;
                if (k.depth > 8) {
                    const int v = value << (k.depth - 8) << k.shift;
                    p[0] = uint8_t(v);
                    p[1] = uint8_t(v >> 8);
                } else {
                    *p = uint8_t(value);
                }
            }
        };
        const auto fill = [&](int value) {
            for (int y = 0; y < 360; ++y)
                for (int x = 0; x < 640; ++x)
                    put(x, y, value);
        };
        VideoAnalyzer a;
        Micros t = 0;
        fill(rgb ? 0 : 16);
        for (int i = 0; i < 26; ++i, t += 40 * Milli)
            a.process(*f, t);
        QCOMPARE(a.levels().blackFor, 1.0);
        QVERIFY(a.levels().brightness < 1);
        fill(120);
        a.process(*f, t);
        QCOMPARE(a.levels().blackFor, 0.0);
        QCOMPARE(a.levels().frozenFor, 0.0);
        const Micros begin = t;
        for (int i = 0; i < 25; ++i, t += 40 * Milli) { // a little noise does not count as motion
            for (int k = i; k < 640; k += 97)
                put(k, 100 + i, 121);
            a.process(*f, t);
        }
        QVERIFY(std::abs(a.levels().frozenFor - double(t - 40 * Milli - begin) / Second) < 0.05);
        for (int y = 20; y < 50; ++y) // a digit of a clock changes
            for (int x = 560; x < 580; ++x)
                put(x, y, 200);
        a.process(*f, t);
        QCOMPARE(a.levels().frozenFor, 0.0);
    }

    void alarms()
    {
        AlarmRules rules;
        AlarmTracker t;
        Observation o;
        Micros now = 10 * Second;
        const auto set = [&](AlarmType type, bool on) { o.conditions[size_t(type)].present = on; };
        set(AlarmType::Black, true); // standard: after 5 seconds, over after 1 second
        QVERIFY(t.update(o, rules, now).empty());
        QVERIFY(t.update(o, rules, now + 4900 * Milli).empty());
        auto events = t.update(o, rules, now + 5 * Second);
        QCOMPARE(int(events.size()), 1);
        QVERIFY(events[0].raised);
        QCOMPARE(t.state(AlarmType::Black).since, now); // when it began, not when it was noticed
        QVERIFY(t.unacknowledged());
        t.acknowledge();
        QVERIFY(!t.unacknowledged());
        now += 8 * Second;
        set(AlarmType::Black, false);
        QVERIFY(t.update(o, rules, now).empty());
        set(AlarmType::Black, true); // comes back at once: still the same alarm
        QVERIFY(t.update(o, rules, now + 500 * Milli).empty());
        set(AlarmType::Black, false);
        QVERIFY(t.update(o, rules, now + 2 * Second).empty());
        events = t.update(o, rules, now + 3 * Second);
        QCOMPARE(int(events.size()), 1);
        QVERIFY(!events[0].raised);
        QCOMPARE(events[0].duration, 10 * Second);
        QVERIFY(t.active().empty());

        // Counted: errors within ten seconds
        rules.of(AlarmType::PacketLoss).threshold = 3;
        uint64_t &loss = o.counters[size_t(AlarmType::PacketLoss)];
        loss = 100; // errors from before do not count
        t.reset();
        now += Second * 100;
        QVERIFY(t.update(o, rules, now).empty());
        loss = 102;
        QVERIFY(t.update(o, rules, now + Second).empty());
        loss = 103;
        QCOMPARE(int(t.update(o, rules, now + 2 * Second).size()), 1);
        for (int i = 3; i <= 40; ++i)
            events = t.update(o, rules, now + i * Second);
        QVERIFY(t.active().empty());
        // Switched off while it is active
        set(AlarmType::NoSignal, true);
        t.update(o, rules, now + 50 * Second);
        t.update(o, rules, now + 54 * Second);
        QCOMPARE(int(t.active().size()), 1);
        rules.of(AlarmType::NoSignal).enabled = false;
        QCOMPARE(int(t.update(o, rules, now + 55 * Second).size()), 1);
        QVERIFY(t.active().empty());
    }

    void causesHideConsequences()
    {
        const AlarmRules rules;
        const Micros now = 100 * Second;
        SourceStatus source;
        source.state = SourceStatus::State::Running;
        source.lastData = now;
        ChannelStats c;
        c.startedAt = Second;
        c.hasVideo = c.hasAudio = true;
        c.lastPicture = now;
        c.video.blackFor = c.video.frozenFor = 7;
        c.audio.resize(1);
        c.audio[0].lastSound = now;
        c.audio[0].levels.silentFor = 3;
        const auto present = [&](const TsReport *ts, int program) {
            QStringList names;
            const Observation o = observe(source, ts, c, program, rules, DecodeMode::Full, now);
            for (int i = 0; i < kAlarms; ++i)
                if (o.conditions[size_t(i)].present)
                    names.append(QLatin1String(alarmInfo(AlarmType(i)).id));
            return names.join(QLatin1Char(' '));
        };
        QCOMPARE(present(nullptr, 0), QStringLiteral("black silence")); // black is also frozen
        c.video.blackFor = 0;
        QCOMPARE(present(nullptr, 0), QStringLiteral("freeze silence"));
        c.lastPicture = c.audio[0].lastSound = now - 3 * Second;
        QCOMPARE(present(nullptr, 0), QStringLiteral("no_video no_audio"));
        TsReport ts;
        ts.synced = ts.patSeen = true;
        ts.services.resize(1);
        ts.services[0].id = 5;
        ts.services[0].pids = {33};
        QCOMPARE(present(&ts, 7), QStringLiteral("service_lost"));
        TsPid pid;
        pid.pid = 33;
        pid.kind = "H.264 video";
        pid.scrambled = true;
        ts.pids = {pid};
        QCOMPARE(present(&ts, 5), QStringLiteral("scrambled"));
        ts.synced = false;
        QCOMPARE(present(&ts, 5), QStringLiteral("no_sync"));
        source.lastData = now - 2 * Second;
        QCOMPARE(present(&ts, 5), QStringLiteral("no_signal"));
        source.state = SourceStatus::State::Ended;
        QCOMPARE(present(&ts, 5), QString());
    }

    void noSignalSaysWhy()
    {
        SourceStatus source;
        source.error = "Connection refused";
        const auto why = [&](SourceStatus::State state) {
            source.state = state;
            const Observation o = observe(source, nullptr, {}, 0, {}, DecodeMode::Full, 100 * Second);
            const auto &c = o.conditions[size_t(AlarmType::NoSignal)];
            return c.present ? QString::fromStdString(c.detail) : QStringLiteral("no alarm");
        };
        QCOMPARE(why(SourceStatus::State::Failed), QStringLiteral("Connection refused"));
        QCOMPARE(why(SourceStatus::State::Connecting), QStringLiteral("Connection refused")); // trying again
        QCOMPARE(why(SourceStatus::State::Running), QString()); // the fault is an old one
    }

    void layouts()
    {
        for (const Layout &l : Layout::presets()) { // every part of the grid belongs to exactly one cell
            for (int y = 0; y < l.rows; ++y)
                for (int x = 0; x < l.columns; ++x)
                    QCOMPARE(int(std::count_if(l.cells.begin(), l.cells.end(), [&](const QRect &c) { return c.contains(x, y); })), 1);
            QCOMPARE(Layout::fromJson(l.toJson()), l);
            QCOMPARE(Layout::fromJson(l.toJson()).name, l.name);
        }
        Layout l = Layout::grid(4, 4);
        l.merge(QRect(0, 0, 2, 2));
        QCOMPARE(int(l.cells.size()), 13);
        l.merge(QRect(1, 1, 2, 2)); // touches the joined one
        QCOMPARE(int(l.cells.size()), 8);
        QCOMPARE(l.cells[0], QRect(0, 0, 3, 3));
        l.split(0);
        QCOMPARE(l, Layout::grid(4, 4));
        const Layout six = Layout::grid(3, 2);
        QCOMPARE(six.place(0, QRect(0, 0, 302, 201), 1), QRect(0, 0, 100, 100));
        QCOMPARE(six.place(5, QRect(0, 0, 302, 201), 1), QRect(202, 101, 100, 100));
        QCOMPARE(int(Layout::forCount(10).cells.size()), 12);
        QCOMPARE(int(Layout::forCount(0).cells.size()), 1);
        QCOMPARE(Layout::fromJson({{"columns", 1000}, {"rows", -1}}), Layout::grid(2, 2));
    }

    void workspace()
    {
        Workspace w;
        StreamConfig s;
        s.id = QStringLiteral("abc");
        s.name = QStringLiteral("Señal \"1\"");
        s.url = QStringLiteral("udp://10.0.0.5@239.1.1.1:1234");
        s.program = 101;
        s.audioTrack = 2;
        s.enabled = false;
        s.options = QStringLiteral("a=b");
        s.ownRules = true;
        s.rules.of(AlarmType::Black).raiseAfter = 42;
        w.streams = {s};
        WallConfig second;
        second.layout = Layout::presets().last();
        second.places = {QStringLiteral("abc"), QString(), Slot::clock};
        second.cycleSeconds = 10;
        second.geometry = QRect(10, 20, 300, 200);
        w.walls.append(second);
        w.display.guide = true;
        w.decoding.latencyMs = 900;
        w.rules.of(AlarmType::Silence).threshold = -50;
        Workspace r;
        QString error;
        QVERIFY2(Workspace::fromJson(w.toJson(), r, error), qPrintable(error));
        QCOMPARE(r.toJson(), w.toJson());
        QCOMPARE(r.streams[0].name, s.name);
        QCOMPARE(r.streams[0].rules.of(AlarmType::Black).raiseAfter, 42.0);
        QCOMPARE(r.walls[1].places, second.places);
        QCOMPARE(r.rules.of(AlarmType::Silence).threshold, -50.0);
        QVERIFY(!Workspace::fromJson("{}", r, error));
        QVERIFY(!Workspace::fromJson("not json", r, error));
        QCOMPARE(int(r.streams.size()), 1); // unchanged after an error
    }

    void playlist()
    {
        const auto list = Workspace::parsePlaylist(QStringLiteral("\uFEFF#EXTM3U\r\n#EXTINF:-1 tvg-name=\"a,b\" group=\"x\",First, one\r\nudp://@239.1.1.1:1234\r\n\r\n"
                                                                  "#EXTVLCOPT:http-user-agent=Test/1\n#EXTINF:0,Second\nhttp://example.com/a.m3u8\n"
                                                                  "sub/file.ts\nlavfi:testsrc2\n# comment\n"), QStringLiteral("/media"));
        QCOMPARE(int(list.size()), 4);
        QCOMPARE(list[0].name, QStringLiteral("First, one"));
        QCOMPARE(list[0].url, QStringLiteral("udp://@239.1.1.1:1234"));
        QCOMPARE(list[1].options, QStringLiteral("user_agent=Test/1"));
        QCOMPARE(list[2].url, QStringLiteral("/media/sub/file.ts"));
        QVERIFY(list[2].name.isEmpty() && list[2].options.isEmpty());
        QCOMPARE(list[3].url, QStringLiteral("lavfi:testsrc2"));
        QVERIFY(Workspace::isHls(QStringLiteral("#EXTM3U\n#EXT-X-VERSION:3\n")));
    }

    void csv()
    {
        LogEvent e;
        e.time = QDateTime(QDate(2026, 12, 29), QTime(20, 15, 1, 5));
        e.stream = QStringLiteral("=HYPERLINK(\"x\")");
        e.severity = Severity::Error;
        e.kind = LogEvent::Kind::Cleared;
        e.alarm = QStringLiteral("black");
        e.text = QStringLiteral("Black, \"all\"\nof it");
        e.seconds = 12.34;
        QCOMPARE(EventLog::csvLine(e), QByteArray("2026-12-29T20:15:01.005,\"'=HYPERLINK(\"\"x\"\")\",Error,cleared,black,\"Black, \"\"all\"\" of it\",12.3\r\n"));
    }

    void snmpTrap()
    {
        LogEvent e;
        e.stream = QStringLiteral("News");
        e.alarm = QStringLiteral("black");
        e.severity = Severity::Error;
        e.kind = LogEvent::Kind::Raised;
        e.text = QString(300, QLatin1Char('x')); // needs a long length
        const QByteArray t = Notifier::trap(e, "public", 1234, 77);
        // Every element has to end exactly where the one around it ends
        std::function<int(const QByteArray &, int, int)> walk = [&](const QByteArray &d, int at, int end) {
            int count = 0;
            while (at < end) {
                const uint8_t tag = uint8_t(d[at++]);
                int length = uint8_t(d[at++]);
                if (length & 0x80) {
                    int n = length & 0x7F;
                    for (length = 0; n > 0; --n)
                        length = length << 8 | uint8_t(d[at++]);
                }
                if (at + length > end)
                    return -1000;
                ++count;
                if (tag == 0x30 || tag == 0xA7)
                    count += walk(d, at, at + length);
                at += length;
            }
            return at == end ? count : -1000;
        };
        QCOMPARE(walk(t, 0, int(t.size())), 1 + 2 + 1 + 3 + 1 + 7 * 3);
        QVERIFY(t.contains("\x06\x0A\x2B\x06\x01\x06\x03\x01\x01\x04\x01")); // snmpTrapOID.0 without its last number
        QVERIFY(t.contains("News") && t.contains("public"));
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "test_core.moc"
