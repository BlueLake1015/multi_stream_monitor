#pragma once

#include "AudioMeter.h"
#include "PacketQueue.h"
#include "PlayClock.h"
#include "Recorder.h"
#include "VideoAnalyzer.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace msm {

class AudioOutput;

// A picture ready for the screen, 32 bit per pixel: blue, green, red, unused
struct Picture {
    int width = 0, height = 0, stride = 0;
    std::vector<uint8_t> pixels;
    uint64_t serial = 0;
};

struct Subtitle {
    struct Image {
        float x = 0, y = 0, width = 0, height = 0; // relative to the picture
        int columns = 0, rows = 0;
        std::vector<uint32_t> argb; // premultiplied
    };
    Micros start = 0, end = 0; // wall time
    std::vector<Image> images;
    std::string text; // closed captions, rows separated by \n
};

enum class DecodeMode {
    Full,
    Fast,      // no deblocking of pictures that others do not refer to
    KeyFrames, // only the complete pictures, about one or two per second
};

struct ChannelSettings {
    DecodeMode mode = DecodeMode::Full;
    bool hardware = false; // decode with the GPU where it can
    bool deinterlace = true;
    bool subtitles = true;
    int latencyMs = 500; // of live streams
    float blackPercent = 10, freezePercent = 0.4f;
    float silenceDb = -60, overloadDb = -1;
};

struct AudioTrackStats {
    int pid = 0;
    std::string codec, language;
    int sampleRate = 0;
    int channels = 0;
    std::string layout;
    double kbps = 0;
    uint64_t errors = 0;
    Micros lastSound = 0; // wall time of the last decoded samples, 0: none yet
    AudioLevels levels;
};

struct ChannelStats {
    Micros startedAt = 0; // wall time since when there are streams, 0: none yet
    bool hasVideo = false, hasAudio = false;
    std::string videoCodec, videoProfile, pixelFormat, decoder, transfer;
    int videoPid = 0;
    int width = 0, height = 0;
    int aspectWidth = 0, aspectHeight = 0; // of the display
    double fps = 0;
    bool interlaced = false;
    double videoKbps = 0, totalKbps = 0;
    uint64_t pictures = 0, droppedPictures = 0;
    uint64_t latePictures = 0; // decoded after they were due: this computer is too slow
    uint64_t videoErrors = 0; // packets that could not be decoded and damaged pictures
    Micros lastPicture = 0;   // wall time of the last decoded picture, 0: none yet
    VideoLevels video;
    std::vector<AudioTrackStats> audio;
    std::vector<std::string> subtitles; // descriptions of the tracks
    bool captions = false;              // CEA-608/708 in the video
    int listenTrack = 0;
};

// One programme: decodes, measures and presents its video and all of its audio tracks.
// Two threads belong to it. Packets come from a Source.
class Channel {
public:
    Channel(int program, bool live, ChannelSettings settings, std::shared_ptr<AudioOutput> audio);
    ~Channel();
    Channel(const Channel &) = delete;
    Channel &operator=(const Channel &) = delete;

    int program() const { return program_; }

    // For the user interface
    ChannelStats stats() const;
    // Size in which pictures are needed, 0 x 0 when nobody looks. Pictures keep their aspect
    // ratio inside of it unless stretch is set.
    void setView(int width, int height, bool stretch);
    std::shared_ptr<const Picture> picture() const;
    uint64_t pictureSerial() const { return serial_; }
    std::shared_ptr<const Subtitle> subtitle() const; // the one to be shown now
    void setSettings(const ChannelSettings &settings);
    void setListenTrack(int index); // of ChannelStats::audio
    void resetCounters();
    bool startRecording(const std::string &path, std::string &error);
    void stopRecording();
    int64_t recordedBytes() const; // -1: not recording

    // For the Source, always from the same thread
    void setStreams(std::vector<std::shared_ptr<const EsInfo>> streams);
    void deliver(const AVPacket &packet, const std::shared_ptr<const EsInfo> &es, Timeline::Stream &timing);
    // Wall time until which reading ahead has to wait, for sources that deliver faster than real time
    Micros dueOf(Micros dts) const { return clock_.due(dts); }
    Micros lastDts() const { return lastDts_; }

private:
    struct Track;
    struct Rate { // bits per second of the stream's own time
        Micros start = NoTime;
        int64_t bytes = 0;
        double kbps = 0;
        void add(Micros dts, int size);
    };

    void videoLoop();
    void audioLoop();
    CodecContextPtr openDecoder(const EsInfo &es, const ChannelSettings &settings) const;
    void openVideoDecoder(const ChannelSettings &settings);
    void setDecoderName(bool byGpu);
    bool decodeVideo(const AVPacket &packet, const ChannelSettings &settings);
    void showFrame(AVFrame &frame, const ChannelSettings &settings);
    bool convert(const AVFrame &frame, const ChannelSettings &settings);
    void publish();
    void hearFrame(Track &track, AVFrame &frame, const ChannelSettings &settings);
    void decodeSubtitle(const QueuedPacket &item);
    void decodeCaptions(const AVFrame &frame, Micros due);
    void addSubtitle(std::shared_ptr<Subtitle> subtitle);
    bool waitUntil(Micros wall);
    ChannelSettings settings() const;
    std::shared_ptr<Picture> newPicture(int width, int height);

    const int program_;
    std::shared_ptr<AudioOutput> audio_;
    PlayClock clock_;
    Timeline timeline_;
    std::atomic<Micros> lastDts_{NoTime};
    std::atomic<bool> stopping_{false};
    std::mutex waitMutex_;
    std::condition_variable waitCondition_;

    PacketQueue videoQueue_{size_t(96) << 20}, audioQueue_{size_t(16) << 20};

    mutable std::mutex mutex_; // stats_, settings_, view, subtitles_
    ChannelStats stats_;
    ChannelSettings settings_;
    int viewWidth_ = 0, viewHeight_ = 0;
    bool stretch_ = false;
    std::vector<std::shared_ptr<const EsInfo>> streams_;
    std::vector<Rate> rates_;
    Rate videoRate_, totalRate_;
    mutable std::deque<std::shared_ptr<const Subtitle>> subtitles_;
    std::atomic<int> listenTrack_{0};
    std::atomic<bool> resetRequested_{false};

    struct Pool;
    std::shared_ptr<Pool> pool_;
    mutable std::mutex pictureMutex_;
    std::shared_ptr<const Picture> picture_;
    std::atomic<uint64_t> serial_{0};

    mutable std::mutex recorderMutex_;
    std::unique_ptr<Recorder> recorder_;

    // Video thread
    struct VideoState;
    std::unique_ptr<VideoState> v_;
    // Audio thread
    struct AudioState;
    std::unique_ptr<AudioState> a_;

    std::thread videoThread_, audioThread_;
};

} // namespace msm
