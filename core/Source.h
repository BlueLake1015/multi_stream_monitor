#pragma once

#include "Channel.h"
#include "TsAnalyzer.h"
#include "Worker.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace msm {

struct SourceOptions {
    // udp://[interface@]group:port, rtp://, srt://, http(s)://, rtsp://, rtmp://, a file, or
    // an input device of FFmpeg as "format:name", e.g. "lavfi:testsrc2" or "v4l2:/dev/video0"
    std::string url;
    bool loop = true;    // files
    std::string options; // for FFmpeg: "key=value key=value"
    // Normally nothing is read before there is a channel for it: files would be over before
    // anybody looks. Without channels files are read as fast as possible, to find services.
    bool waitForChannel = true;
};

struct ProgramInfo {
    int id = 0;
    std::string name;
    std::string description; // codecs
};

struct SourceStatus {
    enum class State { Stopped, Connecting, Running, Failed, Ended };
    State state = State::Stopped;
    std::string error;   // why it failed
    std::string format;  // "MPEG-TS over UDP", "RTSP", ...
    bool live = false;
    bool transportStream = false;
    Micros lastData = 0; // wall time, 0: never
    uint64_t bytes = 0;
    double kbps = 0;       // of everything that is received
    uint64_t rtpPackets = 0, rtpLost = 0;
    int reconnects = 0;
};

// One input, e.g. a multicast group. Receives, splits it into programmes and passes these on
// to the channels. Connects again by itself when the input fails.
class Source {
public:
    Source(SourceOptions options, std::shared_ptr<AudioOutput> audio);
    ~Source();
    Source(const Source &) = delete;
    Source &operator=(const Source &) = delete;

    const SourceOptions &options() const { return options_; }

    // Program 0: the first one with video. Can be called at any time.
    std::shared_ptr<Channel> addChannel(int program, const ChannelSettings &settings);
    void removeChannel(const std::shared_ptr<Channel> &channel);

    SourceStatus status() const;
    std::vector<ProgramInfo> programs() const; // empty for sources without programmes
    TsReport tsReport() const { return analyzer_->report(); }
    void resetCounters();

    // Whether a URL of this kind arrives in real time
    static bool isLive(const std::string &url);

private:
    struct Location;
    struct Route;
    class Fifo;
    enum class Outcome { End, Failed };

    static Location locate(const std::string &url);
    void run();
    Outcome session();
    Outcome openRaw(const Location &location, AVIOContext *&io, std::vector<uint8_t> &head, bool &isTs);
    void receive(AVIOContext *io, std::vector<uint8_t> head);
    void received(const uint8_t *data, size_t size, bool datagram);
    Outcome demux(AVFormatContext *context, bool paced);
    void updateRoutes(AVFormatContext *context);
    const AVProgram *chooseProgram(const AVFormatContext *context, int wanted) const;
    void setState(SourceStatus::State state, const std::string &error = {});
    bool pause(Micros duration);
    void addOptions(AVDictionary **dictionary) const;
    static int interrupted(void *self);

    const SourceOptions options_;
    std::shared_ptr<AudioOutput> audio_;
    std::unique_ptr<TsAnalyzer> analyzer_;
    std::atomic<bool> raw_{false};

    mutable std::mutex mutex_; // status_, programs_, channels_, fifo_
    std::condition_variable condition_;
    SourceStatus status_;
    std::vector<ProgramInfo> programs_; // of containers other than transport streams
    std::vector<std::shared_ptr<Channel>> channels_;
    std::atomic<unsigned> channelsVersion_{0};
    std::atomic<Micros> lastData_{0};
    std::atomic<uint64_t> bytes_{0};
    Micros rateStart_ = 0;
    uint64_t rateBytes_ = 0;

    std::atomic<bool> stopping_{false};
    std::atomic<bool> sessionOver_{false};
    std::atomic<Micros> deadline_{INT64_MAX};
    int rtpSequence_ = -1;
    bool live_ = false;

    std::unique_ptr<Fifo> fifo_;
    std::vector<std::vector<Route>> routes_; // by the index of the stream; demultiplexer thread
    uint64_t routesKey_ = 0;

    Worker thread_;
};

} // namespace msm
