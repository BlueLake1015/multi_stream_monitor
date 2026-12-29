#pragma once

#include "PacketQueue.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace msm {

// Writes the packets of a programme into a file as they are: .ts or .mkv by the extension
class Recorder {
public:
    static std::unique_ptr<Recorder> create(const std::string &path, const std::vector<std::shared_ptr<const EsInfo>> &streams,
                                            std::string &error);
    ~Recorder();

    // Starts with the first key picture
    void write(const AVPacket &packet, const EsInfo &es);
    const std::string &path() const { return path_; }
    int64_t bytes() const { return bytes_; }

private:
    Recorder() = default;

    std::string path_;
    AVFormatContext *context_ = nullptr;
    std::map<int, int> streams_; // index in the source to index in the file
    bool waitForKey_ = false;
    bool headerWritten_ = false;
    Micros start_ = NoTime;
    std::map<int, int64_t> lastDts_;
    int64_t bytes_ = 0;
};

} // namespace msm
