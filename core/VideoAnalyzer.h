#pragma once

#include "Timing.h"

#include <cstdint>
#include <vector>

struct AVFrame;

namespace msm {

struct VideoLevels {
    float brightness = 0; // mean luma, 0-100 %
    float motion = 0;     // change of the most active part of the picture, 0-100 %
    double blackFor = 0;  // seconds
    double frozenFor = 0;
};

// Finds black and frozen pictures. Looks at a grid of 160 x 96 luma samples. A picture is
// only frozen when none of its 60 blocks changes, so that a clock or a ticker in an
// otherwise still picture counts as motion.
class VideoAnalyzer {
public:
    // blackPercent: how bright a dark sample may be; freezePercent: how much noise is no motion
    void setThresholds(float blackPercent, float freezePercent);
    void process(const AVFrame &frame, Micros pts);
    void reset();
    const VideoLevels &levels() const { return levels_; }

private:
    bool sample(const AVFrame &frame);

    float black_ = 10, freeze_ = 0.4f;
    VideoLevels levels_;
    std::vector<uint8_t> current_, still_;
    Micros blackSince_ = NoTime, stillSince_ = NoTime;
};

} // namespace msm
