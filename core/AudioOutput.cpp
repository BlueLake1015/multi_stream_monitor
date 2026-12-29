#include "AudioOutput.h"

#include "Log.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>

namespace msm {

constexpr size_t kRing = size_t(AudioOutput::kRate) * 2; // frames

AudioOutput::AudioOutput() : ring_(kRing * 2) {}

AudioOutput::~AudioOutput()
{
    if (device_)
        ma_device_uninit(device_.get());
    if (context_)
        ma_context_uninit(context_.get());
}

bool AudioOutput::open()
{
    std::lock_guard lock(openMutex_);
    if (tried_)
        return device_ != nullptr;
    tried_ = true;
    // Not JACK, which would be started just for being asked. The last one plays into the void.
    const ma_backend backends[] = {ma_backend_wasapi, ma_backend_dsound, ma_backend_winmm, ma_backend_pulseaudio, ma_backend_alsa, ma_backend_null};
    auto context = std::make_unique<ma_context>();
    if (ma_context_init(backends, ma_uint32(std::size(backends)), nullptr, context.get()) != MA_SUCCESS)
        return false;
    context_ = std::move(context);
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = kRate;
    config.periodSizeInMilliseconds = 20;
    config.pUserData = this;
    config.dataCallback = [](ma_device *device, void *out, const void *, ma_uint32 frames) {
        static_cast<AudioOutput *>(device->pUserData)->fill(static_cast<float *>(out), int(frames));
    };
    auto device = std::make_unique<ma_device>();
    ma_result result = ma_device_init(context_.get(), &config, device.get());
    if (result == MA_SUCCESS) {
        result = ma_device_start(device.get());
        if (result != MA_SUCCESS)
            ma_device_uninit(device.get());
    }
    if (result != MA_SUCCESS) {
        log(LogLevel::Warning, std::string("no audio output: ") + ma_result_description(result));
        return false;
    }
    log(LogLevel::Info, std::string("audio output: ") + device->playback.name);
    device_ = std::move(device);
    return true;
}

void AudioOutput::select(const void *owner)
{
    if (owner)
        open();
    std::lock_guard lock(mutex_);
    if (owner_ == owner)
        return;
    owner_ = owner;
    count_ = 0;
}

void AudioOutput::setAlarmTone(bool on)
{
    if (on)
        open();
    tone_ = on;
}

Micros AudioOutput::push(const void *owner, const float *samples, int frames, Micros due)
{
    std::lock_guard lock(mutex_);
    if (owner_ != owner || frames <= 0)
        return 0;
    const Micros now = nowUs();
    // The device has taken lastFrames_ at lastFill_ and plays them now
    const Micros busy = std::max<Micros>(0, lastFill_ + Micros(lastFrames_) * Second / kRate - now);
    const Micros start = now + busy + Micros(count_) * Second / kRate;
    const Micros late = start - due;

    const auto put = [&](const float *from, size_t n) {
        n = std::min(n, kRing - count_);
        for (size_t i = 0; i < n; ++i) {
            const size_t at = (read_ + count_ + i) % kRing * 2;
            ring_[at] = from ? from[i * 2] : 0;
            ring_[at + 1] = from ? from[i * 2 + 1] : 0;
        }
        count_ += n;
    };
    constexpr Micros tolerance = 60 * Milli; // smaller differences are evened out by resampling
    size_t skip = 0;
    if (late < -tolerance)
        put(nullptr, size_t(-late * kRate / Second));
    else if (late > tolerance)
        skip = std::min(size_t(late * kRate / Second), size_t(frames));
    put(samples + skip * 2, size_t(frames) - skip);
    return late < -tolerance || late > tolerance ? 0 : late;
}

void AudioOutput::fill(float *out, int frames)
{
    size_t got = 0;
    {
        std::lock_guard lock(mutex_);
        got = std::min(size_t(frames), count_);
        for (size_t i = 0; i < got; ++i) {
            const size_t at = (read_ + i) % kRing * 2;
            out[i * 2] = ring_[at];
            out[i * 2 + 1] = ring_[at + 1];
        }
        read_ = (read_ + got) % kRing;
        count_ -= got;
        lastFill_ = nowUs();
        lastFrames_ = frames;
    }
    std::fill(out + got * 2, out + size_t(frames) * 2, 0.0f);
    const float gain = muted_ ? 0.0f : volume_.load();
    float peak = 0;
    for (size_t i = 0; i < got * 2; ++i) {
        out[i] = std::clamp(out[i] * gain, -1.0f, 1.0f);
        peak = std::max(peak, std::abs(out[i]));
    }
    if (tone_) { // two short beeps every two seconds
        for (int i = 0; i < frames; ++i) {
            const int t = tonePosition_ + i;
            const int inBeep = t % (kRate / 4);
            const int beep = t % (2 * kRate) / (kRate / 4);
            if (beep >= 2 || inBeep >= kRate / 8)
                continue;
            const float ramp = std::min({1.0f, float(inBeep) / 240, float(kRate / 8 - inBeep) / 240});
            const float v = 0.25f * ramp * float(std::sin(2 * 3.14159265358979 * 1000 * double(t % kRate) / kRate));
            out[i * 2] = std::clamp(out[i * 2] + v, -1.0f, 1.0f);
            out[i * 2 + 1] = std::clamp(out[i * 2 + 1] + v, -1.0f, 1.0f);
        }
        tonePosition_ = (tonePosition_ + frames) % (2 * kRate);
        peak = std::max(peak, 0.25f);
    } else {
        tonePosition_ = 0;
    }
    if (peak > peak_)
        peak_ = peak;
}

} // namespace msm
