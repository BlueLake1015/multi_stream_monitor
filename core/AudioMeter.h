#pragma once

#include "Timing.h"

#include <array>
#include <cstddef>
#include <vector>

namespace msm {

constexpr int kMeterChannels = 8;
constexpr float kSilenceDb = -120.0f;

struct AudioLevels {
    int channels = 0;
    std::array<float, kMeterChannels> peak{};  // dBFS, falls back like a peak programme meter
    std::array<float, kMeterChannels> hold{};  // highest peak of the last 1.5 seconds
    std::array<float, kMeterChannels> rms{};   // over 300 ms
    float momentary = kSilenceDb;              // LUFS over 0.4 s, EBU R 128
    float shortTerm = kSilenceDb;              // over 3 s
    float integrated = kSilenceDb;             // since the start, gated
    float correlation = 1;                     // left and right: 1 mono, 0 unrelated, -1 opposite phase
    double silentFor = 0;                      // seconds with all channels below the threshold
    double overloadFor = 0;                    // seconds with peaks above the threshold at least once per second
};

// Levels and loudness of one audio track. Not thread safe.
class AudioMeter {
public:
    void setThresholds(float silenceDb, float overloadDb);
    // Interleaved samples
    void process(const float *samples, int frames, int channels, int sampleRate);
    void resetIntegrated();
    const AudioLevels &levels() const { return levels_; }

private:
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    };
    struct FilterState {
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        double run(const Biquad &f, double x)
        {
            const double y = f.b0 * x + f.b1 * x1 + f.b2 * x2 - f.a1 * y1 - f.a2 * y2;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            return y;
        }
    };

    void configure(int channels, int sampleRate);
    void closeStep(); // every 100 ms
    float mean(int steps) const;

    float silenceDb_ = -60, overloadDb_ = -1;
    AudioLevels levels_;
    int channels_ = 0, sampleRate_ = 0;
    Biquad shelf_, highPass_;
    std::array<FilterState, kMeterChannels> shelfState_, highPassState_;
    std::array<double, kMeterChannels> weight_{};

    // Sums over the current 100 ms
    int stepFrames_ = 0, stepLength_ = 0;
    double weighted_ = 0;
    std::array<double, kMeterChannels> square_{};
    std::array<float, kMeterChannels> stepPeak_{};
    double leftRight_ = 0;

    std::array<double, 30> steps_{}; // weighted mean squares, the last 3 seconds
    size_t stepCount_ = 0;
    std::array<std::array<double, 3>, kMeterChannels> squares_{};
    std::array<double, 3> products_{};
    std::array<int, kMeterChannels> holdSteps_{};
    int sinceOverload_ = 1000;

    static constexpr int kBins = 1000; // 0.1 LU from -70 to +30
    std::vector<double> binEnergy_;
    std::vector<unsigned> binCount_;
    size_t integratedSteps_ = 0;
};

} // namespace msm
