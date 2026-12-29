#pragma once

#include "Timing.h"

#include <algorithm>
#include <mutex>

namespace msm {

// Turns the timestamps of one programme into a timeline without jumps: repeated files,
// restarted encoders and the wrap of the 33 bit counter all become continuous.
class Timeline {
public:
    struct Stream { // one per elementary stream
        Micros last = NoTime;   // input
        Micros offset = 0;
        bool started = false;
        bool synthetic = false; // the container has no timestamps, last is counted
    };

    // dts of the timeline for dts of the stream
    Micros map(Stream &stream, Micros dts)
    {
        if (!stream.started) {
            stream.started = true;
            stream.offset = offset_;
            // A stream that begins after a jump of the others belongs to their new offset
            if (end_ != NoTime && far(dts + stream.offset, end_))
                stream.offset = offset_ = end_ - dts;
        } else if (far(dts, stream.last)) {
            // The other streams of the programme jump by the same amount, so that they have to
            // get the same offset. The first one that jumps defines it.
            const Micros expected = stream.last + stream.offset;
            if (far(dts + offset_, expected))
                offset_ = std::max(expected, end_) + 20 * Milli - dts;
            stream.offset = offset_;
        }
        stream.last = dts;
        const Micros out = dts + stream.offset;
        end_ = end_ == NoTime ? out : std::max(end_, out);
        return out;
    }

    // For subtitles, whose timestamps have gaps of any length
    Micros mapSparse(Micros dts) const { return dts + offset_; }

private:
    static bool far(Micros a, Micros b) { return a - b > 3 * Second || b - a > 3 * Second / 2; }

    Micros offset_ = 0;
    Micros end_ = NoTime; // latest output of any stream
};

// Decides at which wall time a picture or sound is presented. Arrivals set the pace: when
// data comes too late, everything is moved back; when it always waits too long, the delay
// is reduced a little at a time.
class PlayClock {
public:
    PlayClock(bool live, Micros latency) : live_(live), latency_(latency) {}

    void arrived(Micros dts, Micros now)
    {
        std::lock_guard lock(mutex_);
        if (offset_ == NoTime) {
            offset_ = now + latency_ - dts;
            window_ = now;
            return;
        }
        const Micros margin = dts + offset_ - now;
        if (margin < kMinimum) {
            offset_ += std::max(latency_ / 2, kMinimum) - margin;
            window_ = now;
            least_ = kNone;
            return;
        }
        if (!live_)
            return;
        least_ = std::min(least_, margin);
        if (now - window_ >= 5 * Second) {
            if (least_ > latency_ * 3 / 2)
                offset_ -= std::min((least_ - latency_) / 4, 40 * Milli);
            window_ = now;
            least_ = kNone;
        }
    }

    // Wall time for a timestamp, NoTime before the first arrival
    Micros due(Micros pts) const
    {
        std::lock_guard lock(mutex_);
        return offset_ == NoTime ? NoTime : pts + offset_;
    }

private:
    static constexpr Micros kMinimum = 40 * Milli; // for decoding
    static constexpr Micros kNone = INT64_MAX;

    mutable std::mutex mutex_;
    const bool live_;
    const Micros latency_;
    Micros offset_ = NoTime; // wall time minus timestamp
    Micros window_ = 0;
    Micros least_ = kNone;
};

} // namespace msm
