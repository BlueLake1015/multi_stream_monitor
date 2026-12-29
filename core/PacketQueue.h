#pragma once

#include "FFmpeg.h"
#include "Timing.h"

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace msm {

// An elementary stream. A new object means that a new decoder is needed.
struct EsInfo {
    int index = 0; // in the container
    int pid = 0;
    AVMediaType type = AVMEDIA_TYPE_UNKNOWN;
    CodecParametersPtr parameters;
    std::string language;
};

struct QueuedPacket {
    PacketPtr packet; // timestamps in microseconds of the Timeline
    std::shared_ptr<const EsInfo> es;
};

class PacketQueue {
public:
    explicit PacketQueue(size_t maxBytes) : maxBytes_(maxBytes) {}

    // When the decoder is far behind, everything is dropped; returns false then
    bool push(QueuedPacket packet)
    {
        std::lock_guard lock(mutex_);
        const size_t size = size_t(packet.packet->size) + 256;
        bool dropped = false;
        if (bytes_ + size > maxBytes_) {
            packets_.clear();
            bytes_ = 0;
            dropped = true;
        }
        bytes_ += size;
        packets_.push_back(std::move(packet));
        condition_.notify_one();
        return !dropped;
    }

    // Waits for a packet; nothing after close()
    std::optional<QueuedPacket> pop()
    {
        std::unique_lock lock(mutex_);
        condition_.wait(lock, [&] { return closed_ || !packets_.empty(); });
        if (closed_)
            return {};
        QueuedPacket p = std::move(packets_.front());
        packets_.pop_front();
        bytes_ -= size_t(p.packet->size) + 256;
        return p;
    }

    void clear()
    {
        std::lock_guard lock(mutex_);
        packets_.clear();
        bytes_ = 0;
    }

    void close()
    {
        std::lock_guard lock(mutex_);
        closed_ = true;
        condition_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<QueuedPacket> packets_;
    size_t bytes_ = 0;
    const size_t maxBytes_;
    bool closed_ = false;
};

} // namespace msm
