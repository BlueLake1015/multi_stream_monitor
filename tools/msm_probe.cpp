// msm-probe: watches one stream without a window and prints what the monitor measures.
//
//   msm-probe <url> [--program N] [--seconds S] [--options "key=value ..."] [--no-loop] [--hw]

#include "Alarm.h"
#include "AudioOutput.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace msm;

int main(int argc, char **argv)
{
    std::string url;
    SourceOptions options;
    ChannelSettings settings;
    int program = 0;
    double seconds = 10;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--program" && more)
            program = std::atoi(argv[++i]);
        else if (a == "--seconds" && more)
            seconds = std::atof(argv[++i]);
        else if (a == "--options" && more)
            options.options = argv[++i];
        else if (a == "--no-loop")
            options.loop = false;
        else if (a == "--hw")
            settings.hardware = true;
        else if (url.empty() && a[0] != '-')
            url = a;
        else
            url.clear(), i = argc;
    }
    if (url.empty()) {
        std::fprintf(stderr, "usage: msm-probe <url> [--program N] [--seconds S] [--options \"key=value ...\"] [--no-loop] [--hw]\n");
        return 2;
    }

    options.url = url;
    Source source(options, nullptr);
    const auto channel = source.addChannel(program, settings);
    channel->setView(480, 270, false);
    AlarmTracker tracker;
    const AlarmRules rules;
    const Micros start = nowUs();
    Micros nextLine = start + Second;
    while (double(nowUs() - start) < seconds * Second) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const Micros now = nowUs();
        const SourceStatus s = source.status();
        const ChannelStats c = channel->stats();
        const TsReport ts = source.tsReport();
        const double at = double(now - start) / Second;
        for (const AlarmTransition &t : tracker.update(observe(s, s.transportStream ? &ts : nullptr, c, program, rules, settings.mode, now), rules, now))
            std::printf("%7.2f  %s: %s %s\n", at, t.raised ? "ALARM" : "ended", alarmInfo(t.type).title, t.detail.c_str());
        if (now >= nextLine) {
            nextLine += Second;
            std::printf("%7.2f  %s %.0f kbit/s | %s %dx%d %.2f fps %s, %llu pictures, %llu dropped, %llu errors, luma %.0f%%, frozen %.1f s", at,
                        s.format.c_str(), s.kbps, c.videoCodec.c_str(), c.width, c.height, c.fps, c.interlaced ? "interlaced" : "progressive",
                        static_cast<unsigned long long>(c.pictures), static_cast<unsigned long long>(c.droppedPictures),
                        static_cast<unsigned long long>(c.videoErrors), c.video.brightness, c.video.frozenFor);
            for (const AudioTrackStats &a : c.audio)
                std::printf(" | %s %s %.1f dBFS %.1f LUFS", a.codec.c_str(), a.layout.c_str(), a.levels.peak[0], a.levels.momentary);
            std::printf("\n");
            std::fflush(stdout);
        }
    }

    const SourceStatus s = source.status();
    if (!s.error.empty())
        std::printf("error: %s\n", s.error.c_str());
    if (s.transportStream) {
        const TsReport ts = source.tsReport();
        std::printf("TS %u, network '%s', %.0f kbit/s, RTP lost %llu\n", ts.transportId, ts.network.c_str(), ts.kbps, static_cast<unsigned long long>(s.rtpLost));
        for (const TsService &v : ts.services) {
            std::printf("  service %u '%s' (%s), PMT %u, PCR %u, %.0f kbit/s, delay factor %.1f ms\n", v.id, v.name.c_str(), v.provider.c_str(), v.pmtPid,
                        v.pcrPid, v.kbps, v.delayFactorMs);
            if (!v.now.name.empty())
                std::printf("    now: %s, next: %s\n", v.now.name.c_str(), v.next.name.c_str());
            for (const uint16_t pid : v.pids)
                if (const TsPid *p = ts.pid(pid))
                    std::printf("    PID %5u  %-16s %-4s %8.0f kbit/s, %llu continuity errors%s%s\n", p->pid, p->kind.c_str(), p->language.c_str(), p->kbps,
                                static_cast<unsigned long long>(p->continuityErrors), p->scrambled ? ", scrambled" : "", p->missing ? ", missing" : "");
        }
        for (int i = 0; i < kTsChecks; ++i)
            if (ts.checks[size_t(i)].count)
                std::printf("  %s: %llu\n", tsCheckName(TsCheck(i)), static_cast<unsigned long long>(ts.checks[size_t(i)].count));
        for (const SpliceEvent &e : ts.splices)
            std::printf("  SCTE 35: %s\n", e.text.c_str());
    }
    if (const std::string decoder = channel->stats().decoder; !decoder.empty())
        std::printf("decoder: %s\n", decoder.c_str());
    const auto picture = channel->picture();
    std::printf("last picture: %dx%d\n", picture ? picture->width : 0, picture ? picture->height : 0);
    return picture || !channel->stats().hasVideo ? 0 : 1;
}
