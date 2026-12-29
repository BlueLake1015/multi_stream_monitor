#include "TsAnalyzer.h"

#include "SiText.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace msm {

namespace {

constexpr int kPacket = 188;
constexpr int64_t kPcrRange = (int64_t(1) << 33) * 300;
constexpr int64_t kPcrPerUs = 27;

int u16(const uint8_t *p) { return p[0] << 8 | p[1]; }
uint32_t u32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
int bcd(uint8_t b) { return (b >> 4) * 10 + (b & 15); }

// 40 bits: Modified Julian Date and time of day in BCD
int64_t dvbTime(const uint8_t *p)
{
    if (p[0] == 0xFF && p[1] == 0xFF)
        return 0;
    return (int64_t(u16(p)) - 40587) * 86400 + bcd(p[2]) * 3600 + bcd(p[3]) * 60 + bcd(p[4]);
}

template <typename Visit> // visit(tag, data, length)
void eachDescriptor(const uint8_t *d, int size, Visit visit)
{
    while (size >= 2 && 2 + d[1] <= size) {
        visit(d[0], d + 2, int(d[1]));
        const int step = 2 + d[1];
        d += step;
        size -= step;
    }
}

std::string streamKind(int type, const uint8_t *descriptors, int size)
{
    switch (type) {
    case 0x01: return "MPEG-1 video";
    case 0x02: return "MPEG-2 video";
    case 0x03:
    case 0x04: return "MPEG audio";
    case 0x0A:
    case 0x0B:
    case 0x0C:
    case 0x0D: return "DSM-CC";
    case 0x0F: return "AAC audio";
    case 0x10: return "MPEG-4 video";
    case 0x11: return "AAC LATM audio";
    case 0x15: return "Metadata";
    case 0x1B:
    case 0x1F:
    case 0x20: return "H.264 video";
    case 0x21: return "JPEG 2000 video";
    case 0x24:
    case 0x25: return "HEVC video";
    case 0x32: return "JPEG XS video";
    case 0x33: return "VVC video";
    case 0x42: return "AVS video";
    case 0x81: return "AC-3 audio";
    case 0x86: return "SCTE 35";
    case 0x87: return "E-AC-3 audio";
    case 0xD1: return "Dirac video";
    case 0xD2: return "AVS2 video";
    case 0xEA: return "VC-1 video";
    default: break;
    }
    std::string kind;
    eachDescriptor(descriptors, size, [&](int tag, const uint8_t *d, int length) {
        if (!kind.empty())
            return;
        switch (tag) {
        case 0x05: // registration
            if (length >= 4) {
                const std::string id(reinterpret_cast<const char *>(d), 4);
                if (id == "HEVC") kind = "HEVC video";
                else if (id == "AV01") kind = "AV1 video";
                else if (id == "Opus") kind = "Opus audio";
                else if (id == "AC-3") kind = "AC-3 audio";
                else if (id == "EAC3") kind = "E-AC-3 audio";
                else if (id == "BSSD") kind = "SMPTE 302M audio";
                else if (id == "KLVA") kind = "KLV metadata";
                else if (id == "CUEI") kind = "SCTE 35";
                else if (id == "VANC") kind = "SMPTE 2038 data";
            }
            break;
        case 0x56:
        case 0x46: kind = "Teletext"; break;
        case 0x59: kind = "DVB subtitles"; break;
        case 0x6A: kind = "AC-3 audio"; break;
        case 0x7A: kind = "E-AC-3 audio"; break;
        case 0x7B: kind = "DTS audio"; break;
        case 0x7C: kind = "AAC audio"; break;
        case 0x7F:
            if (length >= 1 && d[0] == 0x15) kind = "AC-4 audio";
            else if (length >= 1 && d[0] == 0x0E) kind = "DTS-HD audio";
            break;
        case 0x6F: kind = "Application signalling"; break;
        default: break;
        }
    });
    if (!kind.empty())
        return kind;
    char text[32];
    std::snprintf(text, sizeof text, type == 0x05 ? "Private sections" : "Data (type 0x%02X)", unsigned(type));
    return text;
}

bool isAudioVideo(const std::string &kind)
{
    const auto ends = [&](const char *word) {
        const size_t n = std::strlen(word);
        return kind.size() >= n && !kind.compare(kind.size() - n, n, word);
    };
    return ends(" video") || ends(" audio");
}

const char *tableKind(int pid)
{
    switch (pid) {
    case 0x00: return "PAT";
    case 0x01: return "CAT";
    case 0x02: return "TSDT";
    case 0x10: return "NIT";
    case 0x11: return "SDT, BAT";
    case 0x12: return "EIT";
    case 0x13: return "RST";
    case 0x14: return "TDT, TOT";
    case 0x1E: return "DIT";
    case 0x1F: return "SIT";
    case 0x1FFB: return "PSIP";
    case 0x1FFF: return "Null packets";
    default: return "";
    }
}

const char *segmentationName(int type)
{
    switch (type) {
    case 0x01: return "content identification";
    case 0x10: return "program start";
    case 0x11: return "program end";
    case 0x12: return "program early termination";
    case 0x13: return "program breakaway";
    case 0x14: return "program resumption";
    case 0x17: return "program overlap start";
    case 0x19: return "program start in progress";
    case 0x20: return "chapter start";
    case 0x21: return "chapter end";
    case 0x22: return "break start";
    case 0x23: return "break end";
    case 0x30: return "provider advertisement start";
    case 0x31: return "provider advertisement end";
    case 0x32: return "distributor advertisement start";
    case 0x33: return "distributor advertisement end";
    case 0x34: return "provider placement opportunity start";
    case 0x35: return "provider placement opportunity end";
    case 0x36: return "distributor placement opportunity start";
    case 0x37: return "distributor placement opportunity end";
    case 0x40: return "unscheduled event start";
    case 0x41: return "unscheduled event end";
    case 0x50: return "network start";
    case 0x51: return "network end";
    default: return "segmentation";
    }
}

} // namespace

const char *tsCheckName(TsCheck check)
{
    static const char *names[] = {"TS sync loss", "Sync byte error", "PAT error", "Continuity count error",
                                  "PMT error", "PID error", "Transport error", "CRC error", "PCR repetition error",
                                  "PCR discontinuity error", "PTS error", "CAT error", "NIT error", "SDT error",
                                  "EIT error", "TDT error"};
    return names[int(check)];
}

int tsCheckPriority(TsCheck check)
{
    return check <= TsCheck::Pid ? 1 : check <= TsCheck::Cat ? 2 : 3;
}

const TsService *TsReport::service(int id) const
{
    for (const TsService &s : services)
        if (s.id == id)
            return &s;
    return nullptr;
}

const TsPid *TsReport::pid(int pid) const
{
    for (const TsPid &p : pids)
        if (p.pid == pid)
            return &p;
    return nullptr;
}

uint32_t TsAnalyzer::crc32(const uint8_t *data, size_t size)
{
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i << 24;
            for (int k = 0; k < 8; ++k)
                c = c & 0x80000000u ? c << 1 ^ 0x04C11DB7u : c << 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i)
        crc = crc << 8 ^ table[(crc >> 24 ^ data[i]) & 0xFF];
    return crc;
}

int TsAnalyzer::findSync(const uint8_t *data, size_t size)
{
    constexpr size_t needed = 5;
    for (size_t start = 0; start < kPacket && start + (needed - 1) * kPacket < size; ++start) {
        size_t n = 0;
        while (n < needed && data[start + n * kPacket] == 0x47)
            ++n;
        if (n == needed)
            return int(start);
    }
    return -1;
}

TsAnalyzer::TsAnalyzer(Clock clock) : clock_(clock) {}

void TsAnalyzer::discontinuity()
{
    std::lock_guard lock(mutex_);
    rest_.clear();
    for (auto &[number, pid] : pids_) {
        pid.continuity = -1;
        pid.section = {};
    }
    restartIntervals();
}

void TsAnalyzer::resetCounters()
{
    std::lock_guard lock(mutex_);
    report_.checks = {};
    for (auto &[number, pid] : pids_)
        pid.info.continuityErrors = 0;
}

void TsAnalyzer::restartIntervals()
{
    for (auto &[number, pid] : pids_) {
        pid.pcr = -1;
        pid.pcrOffsetValid = false;
        pid.presence.last = pid.pts.last = pid.pcrTime.last = NoTime;
    }
    for (ServiceState &s : services_)
        s.pmt.last = NoTime;
    for (Interval *i : {&pat_, &sdt_, &nit_, &eit_, &tdt_})
        i->last = NoTime;
}

void TsAnalyzer::error(TsCheck check)
{
    TsReport::Check &c = report_.checks[size_t(check)];
    ++c.count;
    c.last = now_;
}

void TsAnalyzer::seen(Interval &interval)
{
    interval.last = t_;
    interval.seen = true;
}

void TsAnalyzer::overdue(Interval &interval, Micros limit, TsCheck check)
{
    if (interval.last == NoTime)
        interval.last = t_;
    if (t_ - interval.last > limit) {
        error(check);
        interval.last = t_; // counts again after another interval
    }
}

TsAnalyzer::PidState &TsAnalyzer::pidState(uint16_t pid)
{
    auto [it, added] = pids_.try_emplace(pid);
    if (added) {
        it->second.info.pid = pid;
        it->second.info.kind = tableKind(pid);
        it->second.carriesSections =
            pid == 0 || pid == 1 || pid == 0x10 || pid == 0x11 || pid == 0x12 || pid == 0x14 || pid == 0x1FFB;
    }
    return it->second;
}

TsAnalyzer::ServiceState *TsAnalyzer::serviceState(uint16_t id)
{
    for (ServiceState &s : services_)
        if (s.info.id == id)
            return &s;
    return nullptr;
}

void TsAnalyzer::feed(const uint8_t *data, size_t size, Micros now)
{
    std::lock_guard lock(mutex_);
    if (clock_ == Clock::Arrival) {
        // Nothing arrived at all for a while: that is one fault, not one for every table and PID
        if (now - t_ > Second)
            restartIntervals();
        t_ = now;
    }
    now_ = now;
    std::vector<uint8_t> joined;
    if (!rest_.empty()) {
        joined.reserve(rest_.size() + size);
        joined = std::move(rest_);
        joined.insert(joined.end(), data, data + size);
        data = joined.data();
        size = joined.size();
    }

    size_t at = 0;
    while (size - at >= kPacket) {
        if (!report_.synced) {
            const int start = findSync(data + at, size - at);
            if (start < 0) {
                // Keep what may be the beginning of five packets
                const size_t keep = std::min(size - at, size_t(5 * kPacket));
                at = size - keep;
                break;
            }
            at += size_t(start);
            report_.synced = true;
            badSync_ = 0;
        }
        if (data[at] == 0x47) {
            badSync_ = 0;
            packet(data + at);
        } else {
            error(TsCheck::SyncByte);
            if (++badSync_ >= 2) {
                error(TsCheck::SyncLoss);
                report_.synced = false;
                continue;
            }
        }
        at += kPacket;
    }
    rest_.assign(data + at, data + size);

    if (windowStart_ == NoTime)
        windowStart_ = lastCheck_ = t_;
    if (t_ - lastCheck_ >= 20 * Milli) {
        lastCheck_ = t_;
        checkIntervals();
    }
    if (t_ - windowStart_ >= Second) {
        closeWindow(t_ - windowStart_);
        windowStart_ = t_;
    }
}

void TsAnalyzer::packet(const uint8_t *p)
{
    const uint16_t number = uint16_t((p[1] & 0x1F) << 8 | p[2]);
    PidState &pid = pidState(number);
    ++pid.info.packets;
    ++pid.windowPackets;
    ++windowPackets_;
    if (p[1] & 0x80) { // damaged before it got here; the rest of the header cannot be trusted
        error(TsCheck::Transport);
        return;
    }
    if (number == 0x1FFF)
        return;
    seen(pid.presence);
    pid.info.missing = false;

    const bool start = p[1] & 0x40;
    const bool scrambled = p[3] & 0xC0;
    const bool hasField = p[3] & 0x20;
    const bool hasPayload = p[3] & 0x10;
    const int counter = p[3] & 0x0F;
    const int fieldLength = hasField ? p[4] : 0;
    const bool discontinuity = hasField && fieldLength > 0 && p[5] & 0x80;

    bool duplicate = false;
    if (pid.continuity >= 0 && !discontinuity) {
        const int expected = hasPayload ? (pid.continuity + 1) & 15 : pid.continuity;
        if (counter != expected) {
            duplicate = hasPayload && counter == pid.continuity && !pid.duplicate; // one repetition is allowed
            if (!duplicate) {
                error(TsCheck::Continuity);
                ++pid.info.continuityErrors;
                pid.section = {};
            }
        }
    }
    pid.continuity = counter;
    pid.duplicate = duplicate;
    pid.info.scrambled = scrambled;
    if (scrambled) {
        if (number == 0)
            error(TsCheck::Pat);
        if (scrambledSince_ == NoTime)
            scrambledSince_ = t_;
    }
    if (duplicate)
        return;
    if (hasField && fieldLength > 0 && fieldLength <= kPacket - 5)
        adaptationField(pid, p + 5, fieldLength, discontinuity);
    const int offset = 4 + (hasField ? 1 + fieldLength : 0);
    if (hasPayload && !scrambled && offset < kPacket)
        payload(pid, p + offset, kPacket - offset, start);
}

void TsAnalyzer::adaptationField(PidState &pid, const uint8_t *p, int length, bool discontinuity)
{
    if (!(p[0] & 0x10) || length < 7)
        return;
    const int64_t base = int64_t(u32(p + 1)) << 1 | p[5] >> 7;
    const int64_t pcr = base * 300 + ((p[5] & 1) << 8 | p[6]);
    pid.info.pcr = true;

    int64_t step = 0; // 0: no relation to the previous one
    const bool wrapped = pcr < pid.pcr;
    if (pid.pcr >= 0 && !discontinuity) {
        step = pcr - pid.pcr;
        if (step < -kPcrRange / 2)
            step += kPcrRange;
        if (step <= 0 || step > 100 * Milli * kPcrPerUs) {
            // Either the clock jumps or the PCRs come too rarely. The time of arrival tells
            // which; without one, half a second is taken for a jump.
            const bool live = clock_ == Clock::Arrival && pid.pcrTime.last != NoTime;
            const Micros passed = live ? t_ - pid.pcrTime.last : 0;
            if (step <= 0 || std::abs(step / kPcrPerUs - passed) > 500 * Milli) {
                error(TsCheck::PcrDiscontinuity);
                step = 0;
            } else {
                error(TsCheck::PcrRepetition);
            }
        }
    }
    pid.pcr = pcr;

    if (clock_ == Clock::Pcr) {
        if (clockPid_ < 0)
            clockPid_ = pid.info.pid;
        if (clockPid_ == pid.info.pid)
            t_ += step / kPcrPerUs;
    } else {
        const Micros offset = now_ - pcr / kPcrPerUs;
        if (!pid.pcrOffsetValid || !step || wrapped) {
            pid.pcrOffsetMin = pid.pcrOffsetMax = offset;
            pid.pcrOffsetValid = true;
        } else {
            pid.pcrOffsetMin = std::min(pid.pcrOffsetMin, offset);
            pid.pcrOffsetMax = std::max(pid.pcrOffsetMax, offset);
        }
    }
    seen(pid.pcrTime);
}

void TsAnalyzer::payload(PidState &pid, const uint8_t *data, int size, bool start)
{
    if (pid.carriesSections) {
        Section &s = pid.section;
        if (start) {
            const int pointer = data[0];
            if (1 + pointer > size) {
                s = {};
                return;
            }
            if (s.open) {
                s.data.insert(s.data.end(), data + 1, data + 1 + pointer);
                takeSections(pid);
            }
            s.data.assign(data + 1 + pointer, data + size);
            s.open = true;
        } else if (s.open) {
            s.data.insert(s.data.end(), data, data + size);
        }
        takeSections(pid);
    } else if (start && size >= 14 && !data[0] && !data[1] && data[2] == 1 && data[7] & 0x80) {
        seen(pid.pts);
    }
}

void TsAnalyzer::takeSections(PidState &pid)
{
    // section() can add PIDs, but std::map keeps the others in place
    Section &s = pid.section;
    size_t at = 0;
    while (s.open && s.data.size() - at >= 3) {
        const uint8_t *d = s.data.data() + at;
        if (d[0] == 0xFF) { // stuffing up to the end of the packet
            s = {};
            return;
        }
        const size_t length = 3 + size_t((d[1] & 0x0F) << 8 | d[2]);
        if (s.data.size() - at < length)
            break;
        const std::vector<uint8_t> one(d, d + length);
        section(pid.info.pid, one.data(), int(length));
        at += length;
    }
    if (at && s.open)
        s.data.erase(s.data.begin(), s.data.begin() + std::ptrdiff_t(at));
}

void TsAnalyzer::section(uint16_t pid, const uint8_t *s, int size)
{
    const int table = s[0];
    if (table == 0x70) { // TDT, the only one here without a checksum
        if (pid == 0x14 && size >= 8)
            time(s, size);
        return;
    }
    if (table == 0x71 || table == 0x72 || table == 0x7E)
        return;
    if (size < 12 && table != 0x73)
        return;
    if (crc32(s, size_t(size))) {
        error(TsCheck::Crc);
        return;
    }
    if (pid == 0) {
        if (table == 0)
            pat(s, size - 4);
        else
            error(TsCheck::Pat);
    } else if (pid == 1) {
        catSeen_ = catSeen_ || table == 1;
    } else if (pid == 0x10) {
        nit(s, size - 4);
    } else if (pid == 0x11) {
        if (table == 0x42)
            sdt(s, size - 4);
    } else if (pid == 0x12) {
        if (table == 0x4E)
            eit(s, size - 4);
    } else if (pid == 0x14) {
        if (table == 0x73)
            time(s, size - 4);
    } else if (pid == 0x1FFB) {
        if (table == 0xC8 || table == 0xC9)
            vct(s, size - 4);
    } else if (table == 0x02) {
        pmt(pid, s, size - 4);
    } else if (table == 0xFC) {
        splice(pid, s, size - 4);
    }
}

// The functions below get a section without its checksum.

void TsAnalyzer::pat(const uint8_t *s, int size)
{
    seen(pat_);
    report_.patSeen = true;
    report_.transportId = uint16_t(u16(s + 3));
    const int version = s[5] >> 1 & 31;
    if (!(s[5] & 1))
        return;
    if (s[6] == 0 && s[7] == 0 && version == patVersion_)
        return;
    patVersion_ = s[7] ? -1 : version; // tables of several sections are read every time

    std::vector<ServiceState> old;
    if (s[6] == 0)
        old.swap(services_);
    for (int i = 8; i + 4 <= size; i += 4) {
        const uint16_t id = uint16_t(u16(s + i));
        const uint16_t pmtPid = uint16_t(u16(s + i + 2) & 0x1FFF);
        if (!id || serviceState(id))
            continue;
        const auto same = std::find_if(old.begin(), old.end(), [&](const ServiceState &o) {
            return o.info.id == id && o.info.pmtPid == pmtPid;
        });
        if (same != old.end()) {
            services_.push_back(std::move(*same));
        } else {
            ServiceState state;
            state.info.id = id;
            state.info.pmtPid = pmtPid;
            if (const auto known = names_.find(id); known != names_.end()) {
                state.info.name = known->second.name;
                state.info.provider = known->second.provider;
                state.info.type = known->second.type;
            }
            services_.push_back(std::move(state));
        }
        PidState &pid = pidState(pmtPid);
        pid.carriesSections = true;
        pid.info.kind = "PMT";
        pid.info.program = id;
    }
}

std::string TsAnalyzer::languageOf(const uint8_t *descriptors, int size) const
{
    std::string language;
    eachDescriptor(descriptors, size, [&](int tag, const uint8_t *d, int length) {
        // ISO 639 language, teletext and subtitling start with the language
        if (language.empty() && (tag == 0x0A || tag == 0x56 || tag == 0x59) && length >= 3)
            for (int i = 0; i < 3; ++i)
                if (d[i] >= 0x20 && d[i] < 0x7F)
                    language += char(d[i]);
    });
    return language;
}

void TsAnalyzer::pmt(uint16_t pid, const uint8_t *s, int size)
{
    ServiceState *service = serviceState(uint16_t(u16(s + 3)));
    if (!service || service->info.pmtPid != pid)
        return;
    seen(service->pmt);
    const int version = s[5] >> 1 & 31;
    if (!(s[5] & 1) || version == service->pmtVersion)
        return;
    service->pmtVersion = version;
    TsService &info = service->info;
    for (const uint16_t old : info.pids) {
        PidState &state = pidState(old);
        if (state.info.program == info.id || !state.info.program) {
            state.info.program = 0;
            state.info.streamType = -1;
            state.info.kind = tableKind(old);
            state.info.missing = false;
        }
    }
    info.pids.clear();
    info.hasPmt = true;
    info.encrypted = false;
    info.pcrPid = uint16_t(u16(s + 8) & 0x1FFF);
    const int infoLength = u16(s + 10) & 0x0FFF;
    if (12 + infoLength > size)
        return;
    const auto findCa = [&](int tag, const uint8_t *, int) { info.encrypted |= tag == 0x09; };
    eachDescriptor(s + 12, infoLength, findCa);
    for (int i = 12 + infoLength; i + 5 <= size;) {
        const uint16_t number = uint16_t(u16(s + i + 1) & 0x1FFF);
        const int length = u16(s + i + 3) & 0x0FFF;
        if (i + 5 + length > size)
            break;
        PidState &state = pidState(number);
        state.info.program = state.info.streamType >= 0 && state.info.program != info.id ? uint16_t(0) : info.id;
        state.info.streamType = s[i];
        state.info.kind = streamKind(s[i], s + i + 5, length);
        state.info.language = languageOf(s + i + 5, length);
        state.presence.last = t_;
        state.pts.last = t_;
        state.carriesSections = state.info.kind == "SCTE 35";
        eachDescriptor(s + i + 5, length, findCa);
        info.pids.push_back(number);
        i += 5 + length;
    }
}

void TsAnalyzer::sdt(const uint8_t *s, int size)
{
    seen(sdt_);
    for (int i = 11; i + 5 <= size;) {
        const uint16_t id = uint16_t(u16(s + i));
        const int length = u16(s + i + 3) & 0x0FFF;
        if (i + 5 + length > size)
            break;
        TsService &known = names_[id];
        eachDescriptor(s + i + 5, length, [&](int tag, const uint8_t *d, int n) {
            if (tag != 0x48 || n < 3 || 2 + d[1] >= n || 3 + d[1] + d[2 + d[1]] > n)
                return;
            known.type = d[0];
            known.provider = decodeDvbText(d + 2, d[1]);
            known.name = decodeDvbText(d + 3 + d[1], d[2 + d[1]]);
        });
        if (ServiceState *service = serviceState(id)) {
            service->info.name = known.name;
            service->info.provider = known.provider;
            service->info.type = known.type;
        }
        i += 5 + length;
    }
}

void TsAnalyzer::vct(const uint8_t *s, int size)
{
    int i = 10;
    for (int n = s[9]; n > 0 && i + 32 <= size; --n) {
        const uint16_t id = uint16_t(u16(s + i + 24));
        std::string name;
        for (int k = 0; k < 14; k += 2)
            if (const int c = u16(s + i + k))
                appendUtf8(name, uint32_t(c));
        char number[24];
        std::snprintf(number, sizeof number, "%d.%d ", (s[i + 14] & 15) << 6 | s[i + 15] >> 2,
                      (s[i + 15] & 3) << 8 | s[i + 16]);
        names_[id].name = number + name;
        if (ServiceState *service = serviceState(id))
            service->info.name = number + name;
        i += 32 + (u16(s + i + 30) & 0x03FF);
    }
}

void TsAnalyzer::nit(const uint8_t *s, int size)
{
    if (s[0] != 0x40)
        return;
    seen(nit_);
    const int length = u16(s + 8) & 0x0FFF;
    if (10 + length <= size)
        eachDescriptor(s + 10, length, [&](int tag, const uint8_t *d, int n) {
            if (tag == 0x40)
                report_.network = decodeDvbText(d, size_t(n));
        });
}

void TsAnalyzer::eit(const uint8_t *s, int size)
{
    seen(eit_);
    ServiceState *service = serviceState(uint16_t(u16(s + 3)));
    const int number = s[6]; // 0: present, 1: following
    if (!service || number > 1)
        return;
    TsEvent event;
    if (size >= 14 + 12) {
        event.start = dvbTime(s + 16);
        event.duration = bcd(s[21]) * 3600 + bcd(s[22]) * 60 + bcd(s[23]);
        const int length = std::min(u16(s + 24) & 0x0FFF, size - 26);
        eachDescriptor(s + 26, length, [&](int tag, const uint8_t *d, int n) {
            if (tag != 0x4D || !event.name.empty() || n < 5 || 4 + d[3] >= n || 5 + d[3] + d[4 + d[3]] > n)
                return;
            event.name = decodeDvbText(d + 4, d[3]);
            event.text = decodeDvbText(d + 5 + d[3], d[4 + d[3]]);
        });
    }
    (number ? service->info.next : service->info.now) = event;
}

void TsAnalyzer::time(const uint8_t *s, int)
{
    seen(tdt_);
    report_.utc = dvbTime(s + 3);
}

void TsAnalyzer::splice(uint16_t pid, const uint8_t *s, int size)
{
    if (size < 15)
        return;
    SpliceEvent event;
    event.at = now_;
    event.program = pidState(pid).info.program;
    const bool encrypted = s[4] & 0x80;
    const int command = s[13];
    int i = 14;
    const auto spliceTime = [&] { i += i < size && s[i] & 0x80 ? 5 : 1; };
    const auto ticks = [&](const uint8_t *p) { return int64_t(p[0] & 1) << 32 | u32(p + 1); };
    std::string what;
    if (encrypted) {
        event.command = "encrypted";
        what = "encrypted message";
    } else if (command == 0x05) {
        event.command = "splice_insert";
        if (i + 5 > size)
            return;
        event.eventId = u32(s + i);
        const bool cancel = s[i + 4] & 0x80;
        i += 5;
        if (cancel) {
            what = "splice cancelled";
        } else {
            if (i >= size)
                return;
            const int flags = s[i++];
            event.out = flags & 0x80;
            const bool immediate = flags & 0x10;
            if (flags & 0x40) {
                if (!immediate)
                    spliceTime();
            } else if (i < size) {
                for (int n = s[i++]; n > 0; --n) {
                    ++i;
                    if (!immediate)
                        spliceTime();
                }
            }
            if (flags & 0x20 && i + 5 <= size) {
                event.duration = double(ticks(s + i)) / 90000;
                i += 5;
            }
            i += 4;
            what = event.out ? "splice out of network" : "splice return to network";
        }
    } else if (command == 0x06) {
        event.command = "time_signal";
        spliceTime();
    } else {
        return; // splice_null is a sign of life, the others are private
    }
    if (!encrypted && i + 2 <= size) {
        const int length = std::min(u16(s + i), size - i - 2);
        eachDescriptor(s + i + 2, length, [&](int tag, const uint8_t *d, int n) {
            if (tag != 0x02 || n < 11 || std::memcmp(d, "CUEI", 4) || d[8] & 0x80)
                return;
            int k = 10;
            if (!(d[9] & 0x80))
                k += 1 + 6 * d[10];
            double duration = 0;
            if (d[9] & 0x40) {
                if (k + 5 > n)
                    return;
                duration = double(int64_t(d[k]) << 32 | u32(d + k + 1)) / 90000;
                k += 5;
            }
            if (k + 2 > n || k + 2 + d[k + 1] >= n)
                return;
            const int type = d[k + 2 + d[k + 1]];
            if (event.command == "time_signal") {
                event.eventId = u32(d + 4);
                event.out = type == 0x22 || (type >= 0x30 && type <= 0x36 && !(type & 1));
            }
            if (duration > 0)
                event.duration = duration;
            what += (what.empty() ? "" : ", ") + std::string(segmentationName(type));
        });
    }
    if (what.empty())
        what = "time signal";
    char tail[64] = "";
    if (event.duration > 0)
        std::snprintf(tail, sizeof tail, ", %.1f s", event.duration);
    event.text = what + tail;
    std::snprintf(tail, sizeof tail, " (event %u)", event.eventId);
    event.text += tail;

    // The same message is sent several times ahead of the splice
    const std::string key = std::to_string(event.program) + event.text;
    const bool repeated = key == lastSplice_ && lastSpliceAt_ != NoTime && t_ - lastSpliceAt_ < 10 * Second;
    lastSplice_ = key;
    lastSpliceAt_ = t_;
    if (repeated)
        return;
    event.serial = ++spliceSerial_;
    report_.splices.push_back(event);
    if (report_.splices.size() > 32)
        report_.splices.erase(report_.splices.begin());
}

void TsAnalyzer::checkIntervals()
{
    if (!report_.synced)
        return;
    overdue(pat_, 500 * Milli, TsCheck::Pat);
    for (ServiceState &s : services_)
        overdue(s.pmt, 500 * Milli, TsCheck::Pmt);
    // The tables of DVB are only checked where they exist
    if (nit_.seen)
        overdue(nit_, 10 * Second, TsCheck::Nit);
    if (sdt_.seen)
        overdue(sdt_, 2 * Second, TsCheck::Sdt);
    if (eit_.seen)
        overdue(eit_, 2 * Second, TsCheck::Eit);
    if (tdt_.seen)
        overdue(tdt_, 30 * Second, TsCheck::Tdt);
    for (auto &[number, pid] : pids_) {
        if (pid.info.pcr && clock_ == Clock::Arrival && !pid.info.missing)
            overdue(pid.pcrTime, Second, TsCheck::PcrRepetition); // shorter gaps: adaptationField()
        if (pid.info.streamType < 0 || !isAudioVideo(pid.info.kind))
            continue;
        if (pid.presence.last == NoTime)
            pid.presence.last = t_;
        if (!pid.info.missing && t_ - pid.presence.last > 5 * Second) {
            pid.info.missing = true;
            error(TsCheck::Pid);
        }
        if (pid.pts.seen && !pid.info.missing && !pid.info.scrambled)
            overdue(pid.pts, 700 * Milli, TsCheck::Pts);
    }
}

void TsAnalyzer::closeWindow(Micros length)
{
    const double toKbps = kPacket * 8.0 * 1000 / double(length);
    report_.kbps = double(windowPackets_) * toKbps;
    windowPackets_ = 0;
    bool scrambled = false;
    for (auto &[number, pid] : pids_) {
        pid.info.kbps = double(pid.windowPackets) * toKbps;
        scrambled |= pid.info.scrambled && pid.windowPackets;
        pid.windowPackets = 0;
        pid.delayFactorMs = pid.pcrOffsetValid ? double(pid.pcrOffsetMax - pid.pcrOffsetMin) / 1000 : 0;
        pid.pcrOffsetValid = false;
    }
    const auto null = pids_.find(0x1FFF);
    report_.nullKbps = null != pids_.end() ? null->second.info.kbps : 0;
    if (!scrambled)
        scrambledSince_ = NoTime;
    else if (!catSeen_ && scrambledSince_ != NoTime && t_ - scrambledSince_ > 2 * Second)
        error(TsCheck::Cat);
}

double TsAnalyzer::kbps() const
{
    std::lock_guard lock(mutex_);
    return report_.kbps;
}

TsReport TsAnalyzer::report() const
{
    std::lock_guard lock(mutex_);
    TsReport r = report_;
    r.services.reserve(services_.size());
    for (const ServiceState &state : services_) {
        TsService s = state.info;
        const auto add = [&](uint16_t number) {
            if (const auto it = pids_.find(number); it != pids_.end())
                s.kbps += it->second.info.kbps;
        };
        add(s.pmtPid);
        for (const uint16_t number : s.pids)
            add(number);
        if (std::find(s.pids.begin(), s.pids.end(), s.pcrPid) == s.pids.end() && s.pcrPid != 0x1FFF)
            add(s.pcrPid);
        if (const auto it = pids_.find(s.pcrPid); it != pids_.end())
            s.delayFactorMs = it->second.delayFactorMs;
        r.services.push_back(std::move(s));
    }
    r.pids.reserve(pids_.size());
    for (const auto &[number, state] : pids_)
        r.pids.push_back(state.info);
    return r;
}

} // namespace msm
