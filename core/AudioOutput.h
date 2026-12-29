#pragma once

#include "Timing.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

struct ma_context;
struct ma_device;

namespace msm {

// The loudspeaker: plays the sound of one channel at a time, and the alarm tone over it.
class AudioOutput {
public:
    static constexpr int kRate = 48000;

    AudioOutput();
    ~AudioOutput();
    AudioOutput(const AudioOutput &) = delete;
    AudioOutput &operator=(const AudioOutput &) = delete;

    // Only samples of this owner are played; nullptr: nobody's
    void select(const void *owner);
    bool isSelected(const void *owner) const { return owner_ == owner; }
    void setVolume(float volume) { volume_ = volume; }
    void setMuted(bool muted) { muted_ = muted; }
    void setAlarmTone(bool on);

    // Interleaved stereo samples at kRate, the first of them to be heard at the wall time
    // due. Returns how much later than planned they will be heard (negative: earlier).
    Micros push(const void *owner, const float *samples, int frames, Micros due);

    // Peak of what was played since the last call, for tests
    float takePeak() { return peak_.exchange(0); }

private:
    bool open();
    void fill(float *out, int frames);

    std::atomic<const void *> owner_{nullptr};
    std::atomic<float> volume_{1};
    std::atomic<bool> muted_{false}, tone_{false};
    std::atomic<float> peak_{0};
    int tonePosition_ = 0; // audio thread

    std::mutex openMutex_;
    std::unique_ptr<ma_context> context_;
    std::unique_ptr<ma_device> device_;
    bool tried_ = false;

    std::mutex mutex_;
    std::vector<float> ring_;
    size_t read_ = 0, count_ = 0; // frames
    Micros lastFill_ = 0;
    int lastFrames_ = 0;
};

} // namespace msm
