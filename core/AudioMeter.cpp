#include "AudioMeter.h"

#include <algorithm>
#include <cmath>

namespace msm {

static float toDb(double amplitude)
{
    return amplitude > 1e-6 ? float(20 * std::log10(amplitude)) : kSilenceDb;
}

static float toLufs(double weighted)
{
    return weighted > 1e-12 ? float(-0.691 + 10 * std::log10(weighted)) : kSilenceDb;
}

void AudioMeter::setThresholds(float silenceDb, float overloadDb)
{
    silenceDb_ = silenceDb;
    overloadDb_ = overloadDb;
}

void AudioMeter::resetIntegrated()
{
    binEnergy_.assign(kBins, 0);
    binCount_.assign(kBins, 0);
    integratedSteps_ = 0;
    levels_.integrated = kSilenceDb;
}

void AudioMeter::configure(int channels, int sampleRate)
{
    channels_ = channels;
    sampleRate_ = sampleRate;
    levels_ = {};
    levels_.channels = channels;
    levels_.peak.fill(kSilenceDb);
    levels_.hold.fill(kSilenceDb);
    levels_.rms.fill(kSilenceDb);
    shelfState_ = {};
    highPassState_ = {};
    square_ = {};
    squares_ = {};
    products_ = {};
    stepPeak_ = {};
    steps_ = {};
    stepCount_ = 0;
    stepFrames_ = 0;
    weighted_ = leftRight_ = 0;
    stepLength_ = std::max(1, sampleRate / 10);

    // The two filters of ITU-R BS.1770 for any sample rate (the values of the
    // recommendation are for 48 kHz)
    {
        const double k = std::tan(3.14159265358979323846 * 1681.974450955533 / sampleRate);
        const double q = 0.7071752369554196, vh = std::pow(10.0, 3.999843853973347 / 20), vb = std::pow(vh, 0.4996667741545416);
        const double a0 = 1 + k / q + k * k;
        shelf_ = {(vh + vb * k / q + k * k) / a0, 2 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0,
                  2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0};
    }
    {
        const double k = std::tan(3.14159265358979323846 * 38.13547087602444 / sampleRate);
        const double q = 0.5003270373238773;
        const double a0 = 1 + k / q + k * k;
        highPass_ = {1, -2, 1, 2 * (k * k - 1) / a0, (1 - k / q + k * k) / a0};
    }
    weight_.fill(1);
    if (channels >= 6) { // L R C LFE Ls Rs (Lb Rb)
        weight_[3] = 0;
        for (int c = 4; c < kMeterChannels; ++c)
            weight_[size_t(c)] = 1.41;
    }
    resetIntegrated();
}

void AudioMeter::process(const float *samples, int frames, int channels, int sampleRate)
{
    if (frames <= 0 || channels <= 0 || sampleRate <= 0)
        return;
    const int used = std::min(channels, kMeterChannels);
    if (used != channels_ || sampleRate != sampleRate_)
        configure(used, sampleRate);

    for (int i = 0; i < frames; ++i, samples += channels) {
        for (size_t c = 0; c < size_t(used); ++c) {
            const double x = std::isfinite(samples[c]) ? samples[c] : 0;
            stepPeak_[c] = std::max(stepPeak_[c], float(std::abs(x)));
            square_[c] += x * x;
            if (weight_[c] > 0) {
                const double y = highPassState_[c].run(highPass_, shelfState_[c].run(shelf_, x));
                weighted_ += weight_[c] * y * y;
            }
        }
        if (used >= 2)
            leftRight_ += double(samples[0]) * samples[1];
        if (++stepFrames_ >= stepLength_)
            closeStep();
    }
}

float AudioMeter::mean(int steps) const
{
    const size_t n = std::min(stepCount_, size_t(steps));
    double sum = 0;
    for (size_t i = 0; i < n; ++i)
        sum += steps_[(stepCount_ - 1 - i) % steps_.size()];
    return n ? toLufs(sum / double(n)) : kSilenceDb;
}

void AudioMeter::closeStep()
{
    const double seconds = double(stepFrames_) / sampleRate_;
    bool silent = true, overload = false;
    const size_t slot = stepCount_ % 3;
    for (size_t c = 0; c < size_t(channels_); ++c) {
        const float peak = toDb(stepPeak_[c]);
        silent = silent && peak < silenceDb_;
        overload = overload || peak >= overloadDb_;
        levels_.peak[c] = std::max(peak, levels_.peak[c] - float(12 * seconds)); // 20 dB in 1.7 s
        if (peak >= levels_.hold[c] || ++holdSteps_[c] > 15) {
            levels_.hold[c] = levels_.peak[c];
            holdSteps_[c] = 0;
        }
        squares_[c][slot] = square_[c] / stepFrames_;
        const double sum = squares_[c][0] + squares_[c][1] + squares_[c][2];
        levels_.rms[c] = toDb(std::sqrt(sum / double(std::min(stepCount_ + 1, size_t(3)))));
        square_[c] = 0;
        stepPeak_[c] = 0;
    }
    levels_.silentFor = silent ? levels_.silentFor + seconds : 0;
    sinceOverload_ = overload ? 0 : std::min(sinceOverload_ + 1, 1000);
    levels_.overloadFor = sinceOverload_ <= 10 ? levels_.overloadFor + seconds : 0;

    if (channels_ >= 2) {
        products_[slot] = leftRight_ / stepFrames_;
        const double l = squares_[0][0] + squares_[0][1] + squares_[0][2];
        const double r = squares_[1][0] + squares_[1][1] + squares_[1][2];
        const double lr = products_[0] + products_[1] + products_[2];
        levels_.correlation = l * r > 1e-14 ? float(lr / std::sqrt(l * r)) : 1;
    }

    steps_[stepCount_ % steps_.size()] = weighted_ / stepFrames_;
    ++stepCount_;
    weighted_ = leftRight_ = 0;
    stepFrames_ = 0;
    levels_.momentary = mean(4);
    levels_.shortTerm = mean(30);

    // Integrated: blocks of 400 ms above -70 LUFS, then those above the mean of these less 10 LU
    if (++integratedSteps_ >= 4 && levels_.momentary > -70) {
        const int bin = std::clamp(int((levels_.momentary + 70) * 10), 0, kBins - 1);
        binEnergy_[size_t(bin)] += std::pow(10.0, (levels_.momentary + 0.691) / 10);
        ++binCount_[size_t(bin)];
    }
    if (integratedSteps_ % 10 == 0) {
        const auto average = [&](int from) {
            double energy = 0;
            uint64_t count = 0;
            for (size_t b = size_t(from); b < size_t(kBins); ++b) {
                energy += binEnergy_[b];
                count += binCount_[b];
            }
            return count ? toLufs(energy / double(count)) : kSilenceDb;
        };
        const float ungated = average(0);
        levels_.integrated = ungated > -70 ? average(std::clamp(int((ungated - 10 + 70) * 10), 0, kBins - 1)) : kSilenceDb;
    }
}

} // namespace msm
