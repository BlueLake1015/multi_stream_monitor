#include "Alarm.h"

#include <algorithm>
#include <cstdio>

namespace msm {

constexpr Micros kCountWindow = 10 * Second;

const AlarmInfo &alarmInfo(AlarmType type)
{
    using S = Severity;
    // {enabled, severity, threshold, raise after, clear after}
    static const AlarmInfo infos[] = {
        {"no_signal", "No signal", "", 0, 0, false, {true, S::Critical, 0, 3, 1}, "No data arrives, or the connection fails"},
        {"no_sync", "No TS sync", "", 0, 0, false, {true, S::Critical, 0, 1, 2}, "Data arrives that is not a transport stream"},
        {"service_lost", "Service lost", "", 0, 0, false, {true, S::Critical, 0, 3, 1}, "The service is missing in the PAT"},
        {"pid_lost", "PID lost", "", 0, 0, false, {true, S::Error, 0, 0, 1}, "The PMT announces video or audio that has not arrived for 5 seconds"},
        {"scrambled", "Scrambled", "", 0, 0, false, {true, S::Error, 0, 3, 3}, "Video or audio is encrypted"},
        {"no_video", "No video", "", 0, 0, false, {true, S::Critical, 0, 3, 1}, "There is a video stream, but no pictures"},
        {"black", "Black picture", "% brightness", 1, 50, false, {true, S::Error, 10, 5, 1}, "98 % of the picture is darker than the threshold"},
        {"freeze", "Frozen picture", "% noise", 0, 10, false, {true, S::Error, 0.4, 10, 1}, "No part of the picture changes by more than the threshold"},
        {"video_errors", "Video errors", "in 10 s", 1, 10000, true, {true, S::Warning, 5, 0, 10}, "Pictures are damaged or cannot be decoded"},
        {"no_audio", "No audio", "", 0, 0, false, {true, S::Error, 0, 3, 1}, "There is an audio stream, but no sound data"},
        {"silence", "Silence", "dBFS", -100, -20, false, {true, S::Error, -60, 10, 1}, "All channels stay below the threshold"},
        {"overload", "Audio overload", "dBFS", -20, 0, false, {true, S::Warning, -0.2, 5, 5}, "Peaks reach the threshold again and again"},
        {"loud", "Too loud", "LUFS", -40, 0, false, {false, S::Warning, -18, 10, 10}, "The short-term loudness (EBU R 128) is above the threshold"},
        {"quiet", "Too quiet", "LUFS", -70, -10, false, {false, S::Warning, -35, 20, 5}, "The short-term loudness (EBU R 128) is below the threshold"},
        {"packet_loss", "Packet loss", "in 10 s", 1, 10000, true, {true, S::Warning, 1, 0, 10}, "Continuity errors and lost RTP packets"},
        {"priority_1", "TR 101 290 priority 1", "in 10 s", 1, 10000, true, {true, S::Warning, 1, 0, 10}, "Sync byte, PAT, PMT and PID errors"},
        {"priority_2", "TR 101 290 priority 2", "in 10 s", 1, 10000, true, {false, S::Warning, 5, 0, 10}, "Transport, CRC, PCR, PTS and CAT errors"},
        {"jitter", "Jitter", "ms", 1, 5000, false, {false, S::Warning, 100, 5, 10}, "The PCRs arrive irregularly"},
        {"low_bitrate", "Low bit rate", "kbit/s", 0, 1000000, false, {false, S::Warning, 500, 5, 5}, "The service has less than the threshold"},
        {"high_bitrate", "High bit rate", "kbit/s", 0, 1000000, false, {false, S::Warning, 50000, 5, 5}, "The service has more than the threshold"},
    };
    static_assert(std::size(infos) == size_t(kAlarms));
    return infos[size_t(type)];
}

AlarmRules::AlarmRules()
{
    for (int i = 0; i < kAlarms; ++i)
        (*this)[size_t(i)] = alarmInfo(AlarmType(i)).standard;
}

Observation observe(const SourceStatus &source, const TsReport *ts, const ChannelStats &channel, int program,
                    const AlarmRules &rules, DecodeMode mode, Micros now)
{
    Observation o;
    const auto set = [&](AlarmType type, const std::string &detail = {}) { o.conditions[size_t(type)] = {true, detail}; };
    const auto number = [](const char *format, double value) {
        char text[64];
        std::snprintf(text, sizeof text, format, value);
        return std::string(text);
    };
    const auto threshold = [&](AlarmType type) { return rules.of(type).threshold; };

    // Counters first, so that they never run backwards
    uint64_t loss = source.rtpLost;
    if (ts) {
        const auto sum = [&](std::initializer_list<TsCheck> checks) {
            uint64_t n = 0;
            for (const TsCheck c : checks)
                n += ts->checks[size_t(c)].count;
            return n;
        };
        loss += ts->checks[size_t(TsCheck::Continuity)].count;
        o.counters[size_t(AlarmType::Priority1)] = sum({TsCheck::SyncLoss, TsCheck::SyncByte, TsCheck::Pat, TsCheck::Pmt, TsCheck::Pid});
        o.counters[size_t(AlarmType::Priority2)] = sum({TsCheck::Transport, TsCheck::Crc, TsCheck::PcrRepetition,
                                                        TsCheck::PcrDiscontinuity, TsCheck::Pts, TsCheck::Cat});
    }
    o.counters[size_t(AlarmType::PacketLoss)] = loss;
    o.counters[size_t(AlarmType::VideoErrors)] = channel.videoErrors;

    // A cause hides its consequences: without a signal there is no point in reporting silence
    if (source.state == SourceStatus::State::Stopped || source.state == SourceStatus::State::Ended)
        return o;
    if (source.state != SourceStatus::State::Running || !source.lastData || now - source.lastData > Second) {
        set(AlarmType::NoSignal, source.state == SourceStatus::State::Running ? "" : source.error); // which can be an old one while it runs
        return o;
    }
    if (ts) {
        if (!ts->synced) {
            set(AlarmType::NoSync);
            return o;
        }
        const TsService *service = program ? ts->service(program) : ts->services.empty() ? nullptr : &ts->services.front();
        if (!service) {
            if (ts->patSeen || program)
                set(AlarmType::ServiceLost, program ? "service " + std::to_string(program) : "");
            return o;
        }
        std::string missing;
        for (const uint16_t pid : service->pids)
            if (const TsPid *p = ts->pid(pid)) {
                if (p->missing)
                    missing += (missing.empty() ? "" : ", ") + std::to_string(pid) + " " + p->kind;
                if (p->scrambled && (p->kind.ends_with(" video") || p->kind.ends_with(" audio")))
                    set(AlarmType::Scrambled, "PID " + std::to_string(pid));
            }
        if (!missing.empty())
            set(AlarmType::PidLost, "PID " + missing);
        if (service->delayFactorMs > threshold(AlarmType::Jitter))
            set(AlarmType::Jitter, number("%.0f ms", service->delayFactorMs));
    }
    if (channel.totalKbps > 0 && channel.totalKbps < threshold(AlarmType::LowBitrate))
        set(AlarmType::LowBitrate, number("%.0f kbit/s", channel.totalKbps));
    if (channel.totalKbps > threshold(AlarmType::HighBitrate))
        set(AlarmType::HighBitrate, number("%.0f kbit/s", channel.totalKbps));
    if (o.conditions[size_t(AlarmType::Scrambled)].present)
        return o;

    if (channel.hasVideo) {
        const Micros last = std::max(channel.lastPicture, channel.startedAt);
        if (now - last > (mode == DecodeMode::KeyFrames ? 15 * Second : Second)) {
            set(AlarmType::NoVideo);
        } else if (channel.lastPicture) {
            const bool black = channel.video.blackFor > 0;
            if (black)
                set(AlarmType::Black);
            else if (channel.video.frozenFor > 0.5) // black does not move either
                set(AlarmType::Freeze);
        }
    }
    if (channel.hasAudio && !channel.audio.empty()) {
        const size_t index = std::min(size_t(std::max(channel.listenTrack, 0)), channel.audio.size() - 1);
        const AudioTrackStats &a = channel.audio[index];
        const std::string track = channel.audio.size() > 1 ? "track " + std::to_string(index + 1) : "";
        if (now - std::max(a.lastSound, channel.startedAt) > Second) {
            set(AlarmType::NoAudio, track);
        } else if (a.lastSound) {
            if (a.levels.silentFor > 0)
                set(AlarmType::Silence, track);
            else if (a.levels.shortTerm > -70 && a.levels.shortTerm < threshold(AlarmType::Quiet))
                set(AlarmType::Quiet, number("%.1f LUFS", a.levels.shortTerm));
            if (a.levels.overloadFor > 0)
                set(AlarmType::Overload, track);
            if (a.levels.shortTerm > threshold(AlarmType::Loud))
                set(AlarmType::Loud, number("%.1f LUFS", a.levels.shortTerm));
        }
    }
    return o;
}

std::vector<AlarmTransition> AlarmTracker::update(const Observation &observation, const AlarmRules &rules, Micros now)
{
    std::vector<AlarmTransition> transitions;
    for (size_t i = 0; i < states_.size(); ++i) {
        const AlarmType type = AlarmType(i);
        const AlarmRule &rule = rules[i];
        Item &item = states_[i];
        bool present = observation.conditions[i].present;
        std::string detail = observation.conditions[i].detail;
        double raiseAfter = rule.raiseAfter;
        if (alarmInfo(type).counted) {
            const uint64_t value = observation.counters[i];
            if (item.samples.empty() || value < item.samples.back().second)
                item.samples.assign(1, {now, value}); // the first look, or the counters were reset
            else
                item.samples.push_back({now, value});
            while (item.samples.size() > 2 && now - item.samples[1].first > kCountWindow)
                item.samples.pop_front();
            const uint64_t recent = value - item.samples.front().second;
            present = double(recent) >= std::max(1.0, rule.threshold);
            detail = std::to_string(recent) + " in 10 s";
            raiseAfter = 0;
        }
        present = present && rule.enabled;

        AlarmState &state = item.state;
        if (present) {
            item.goneSince = NoTime;
            if (item.pendingSince == NoTime)
                item.pendingSince = now;
            if (!state.active && double(now - item.pendingSince) >= raiseAfter * Second) {
                state = {true, false, rule.severity, item.pendingSince, detail};
                transitions.push_back({type, rule.severity, true, 0, detail});
            } else if (state.active) {
                state.severity = rule.severity;
                if (!detail.empty())
                    state.detail = detail;
            }
        } else {
            item.pendingSince = NoTime;
            if (state.active) {
                if (item.goneSince == NoTime)
                    item.goneSince = now;
                if (!rule.enabled || double(now - item.goneSince) >= rule.clearAfter * Second) {
                    transitions.push_back({type, state.severity, false, item.goneSince - state.since, state.detail});
                    state = {};
                    item.goneSince = NoTime;
                }
            }
        }
    }
    return transitions;
}

void AlarmTracker::reset()
{
    states_ = {};
}

void AlarmTracker::acknowledge()
{
    for (Item &item : states_)
        item.state.acknowledged = item.state.active;
}

std::vector<AlarmType> AlarmTracker::active() const
{
    std::vector<AlarmType> types;
    for (size_t i = 0; i < states_.size(); ++i)
        if (states_[i].state.active)
            types.push_back(AlarmType(i));
    std::stable_sort(types.begin(), types.end(), [&](AlarmType a, AlarmType b) { return state(a).severity > state(b).severity; });
    return types;
}

bool AlarmTracker::unacknowledged() const
{
    return std::any_of(states_.begin(), states_.end(), [](const Item &i) { return i.state.active && !i.state.acknowledged; });
}

} // namespace msm
