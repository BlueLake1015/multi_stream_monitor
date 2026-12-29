#include "VideoAnalyzer.h"

#include "FFmpeg.h"

#include <algorithm>
#include <cstdlib>

namespace msm {

constexpr int kWidth = 160, kHeight = 96, kBlock = 16;

void VideoAnalyzer::setThresholds(float blackPercent, float freezePercent)
{
    black_ = blackPercent;
    freeze_ = freezePercent;
}

void VideoAnalyzer::reset()
{
    still_.clear();
    blackSince_ = stillSince_ = NoTime;
    levels_ = {};
}

// Fills current_ with samples from 0 (black) to 255 (white)
bool VideoAnalyzer::sample(const AVFrame &frame)
{
    const auto *format = av_pix_fmt_desc_get(AVPixelFormat(frame.format));
    if (!format || format->flags & (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_FLOAT) ||
        format->flags & AV_PIX_FMT_FLAG_BE || frame.width < 16 || frame.height < 16)
        return false;
    const bool rgb = format->flags & AV_PIX_FMT_FLAG_RGB;
    const bool full = rgb || frame.color_range == AVCOL_RANGE_JPEG;
    const int planes = rgb ? 3 : 1;
    int scale[256]; // from the upper 8 bits to 0-255
    for (int i = 0; i < 256; ++i)
        scale[i] = full ? i : std::clamp((i - 16) * 255 / 219, 0, 255);

    current_.assign(size_t(kWidth) * kHeight, 0);
    std::vector<int> sum(size_t(kWidth), 0);
    for (int y = 0; y < kHeight; ++y) {
        std::fill(sum.begin(), sum.end(), 0);
        const int row = int((int64_t(y) * 2 + 1) * frame.height / (2 * kHeight));
        for (int c = 0; c < planes; ++c) {
            const AVComponentDescriptor &d = format->comp[c];
            const uint8_t *line = frame.data[d.plane] + std::ptrdiff_t(row) * frame.linesize[d.plane] + d.offset;
            for (int x = 0; x < kWidth; ++x) {
                const uint8_t *p = line + (int64_t(x) * 2 + 1) * frame.width / (2 * kWidth) * d.step;
                const int value = d.depth > 8 ? (p[0] | p[1] << 8) >> d.shift >> (d.depth - 8) : p[0] >> d.shift;
                sum[size_t(x)] += scale[value & 255];
            }
        }
        for (int x = 0; x < kWidth; ++x)
            current_[size_t(y) * kWidth + size_t(x)] = uint8_t(sum[size_t(x)] / planes);
    }
    return true;
}

void VideoAnalyzer::process(const AVFrame &frame, Micros pts)
{
    if (!sample(frame))
        return;
    int64_t total = 0;
    int dark = 0;
    const int limit = int(black_ * 255 / 100);
    for (const uint8_t v : current_) {
        total += v;
        dark += v <= limit;
    }
    levels_.brightness = float(double(total) * 100 / 255 / double(current_.size()));
    // As in most detectors: 98 % of the picture has to be dark
    if (dark * 100 >= int(current_.size()) * 98) {
        if (blackSince_ == NoTime)
            blackSince_ = pts;
        levels_.blackFor = double(std::max<Micros>(0, pts - blackSince_)) / Second;
    } else {
        blackSince_ = NoTime;
        levels_.blackFor = 0;
    }

    // Compared with the picture where the standstill began, not with the previous one: very
    // slow movements add up
    int most = 0; // sum of the differences in a block
    if (still_.size() == current_.size()) {
        for (int by = 0; by < kHeight; by += kBlock) {
            for (int bx = 0; bx < kWidth; bx += kBlock) {
                int difference = 0;
                for (int y = by; y < by + kBlock; ++y)
                    for (int x = bx; x < bx + kBlock; ++x)
                        difference += std::abs(int(current_[size_t(y * kWidth + x)]) - int(still_[size_t(y * kWidth + x)]));
                most = std::max(most, difference);
            }
        }
        levels_.motion = float(most) * 100 / 255 / (kBlock * kBlock);
    }
    if (stillSince_ == NoTime || still_.size() != current_.size() || levels_.motion > freeze_ || pts < stillSince_) {
        still_ = current_;
        stillSince_ = pts;
        levels_.frozenFor = 0;
    } else {
        levels_.frozenFor = double(pts - stillSince_) / Second;
    }
}

} // namespace msm
