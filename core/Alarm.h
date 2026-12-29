#pragma once

#include "Source.h"

#include <array>
#include <deque>
#include <string>
#include <vector>

namespace msm {

enum class AlarmType {
    NoSignal,
    NoSync,
    ServiceLost,
    PidLost,
    Scrambled,
    NoVideo,
    Black,
    Freeze,
    VideoErrors,
    NoAudio,
    Silence,
    Overload,
    Loud,
    Quiet,
    PacketLoss,
    Priority1,
    Priority2,
    Jitter,
    LowBitrate,
    HighBitrate,
    Count
};
constexpr int kAlarms = int(AlarmType::Count);

enum class Severity { Info, Warning, Error, Critical };

struct AlarmRule {
    bool enabled = true;
    Severity severity = Severity::Error;
    double threshold = 0;
    double raiseAfter = 0; // seconds that the condition has to last
    double clearAfter = 2; // seconds that it has to be gone
    bool operator==(const AlarmRule &) const = default;
};

struct AlarmInfo {
    const char *id;    // for files
    const char *title; // "Black picture"
    const char *thresholdUnit; // empty: there is no threshold
    double minimum, maximum;   // of the threshold
    bool counted; // the threshold is a number of errors within ten seconds
    AlarmRule standard;
    const char *help;
};
const AlarmInfo &alarmInfo(AlarmType type);

struct AlarmRules : std::array<AlarmRule, size_t(kAlarms)> {
    AlarmRules();
    const AlarmRule &of(AlarmType type) const { return (*this)[size_t(type)]; }
    AlarmRule &of(AlarmType type) { return (*this)[size_t(type)]; }
};

// What is wrong right now, taken from the measurements of one channel
struct Observation {
    struct Condition {
        bool present = false;
        std::string detail;
    };
    std::array<Condition, size_t(kAlarms)> conditions;
    std::array<uint64_t, size_t(kAlarms)> counters{}; // for the counted ones
};
Observation observe(const SourceStatus &source, const TsReport *ts, const ChannelStats &channel, int program,
                    const AlarmRules &rules, DecodeMode mode, Micros now);

struct AlarmState {
    bool active = false;
    bool acknowledged = false;
    Severity severity = Severity::Error;
    Micros since = 0; // begin of the condition, wall time
    std::string detail;
};

struct AlarmTransition {
    AlarmType type;
    Severity severity;
    bool raised; // false: cleared
    Micros duration = 0;
    std::string detail;
};

// Turns observations into alarms, following the rules for how long a condition has to last
class AlarmTracker {
public:
    std::vector<AlarmTransition> update(const Observation &observation, const AlarmRules &rules, Micros now);
    // All alarms end without a transition, e.g. because the stream is switched off
    void reset();
    void acknowledge();
    const AlarmState &state(AlarmType type) const { return states_[size_t(type)].state; }
    std::vector<AlarmType> active() const; // most severe first
    bool unacknowledged() const;

private:
    struct Item {
        AlarmState state;
        Micros pendingSince = NoTime, goneSince = NoTime;
        std::deque<std::pair<Micros, uint64_t>> samples; // of the counter
    };
    std::array<Item, size_t(kAlarms)> states_;
};

} // namespace msm
