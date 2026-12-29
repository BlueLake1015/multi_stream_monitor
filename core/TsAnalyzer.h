#pragma once

#include "Timing.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace msm {

// Checks of ETSI TR 101 290. Not measured: PCR accuracy (2.4), which needs hardware
// timestamps, and buffer models.
enum class TsCheck {
    SyncLoss,         // 1.1
    SyncByte,         // 1.2
    Pat,              // 1.3
    Continuity,       // 1.4
    Pmt,              // 1.5
    Pid,              // 1.6
    Transport,        // 2.1
    Crc,              // 2.2
    PcrRepetition,    // 2.3a
    PcrDiscontinuity, // 2.3b
    Pts,              // 2.5
    Cat,              // 2.6
    Nit,              // 3.1
    Sdt,              // 3.5
    Eit,              // 3.6
    Tdt,              // 3.8
    Count
};
constexpr int kTsChecks = int(TsCheck::Count);
const char *tsCheckName(TsCheck check);
int tsCheckPriority(TsCheck check);

struct TsPid {
    uint16_t pid = 0;
    uint16_t program = 0; // 0: belongs to no service or to several
    int streamType = -1;  // of the PMT, -1 for tables and unknown packets
    std::string kind;     // "H.264 video", "PAT", ...
    std::string language;
    uint64_t packets = 0;
    uint64_t continuityErrors = 0;
    double kbps = 0;
    bool pcr = false;
    bool scrambled = false;
    bool missing = false; // announced by the PMT but not received for some seconds
};

struct TsEvent { // of the programme guide
    std::string name, text;
    int64_t start = 0; // seconds since 1970, UTC
    int duration = 0;  // seconds
};

struct TsService {
    uint16_t id = 0;
    uint16_t pmtPid = 0;
    uint16_t pcrPid = 0x1FFF;
    int type = 0;
    std::string name, provider;
    bool hasPmt = false;
    bool encrypted = false; // CA system announced
    std::vector<uint16_t> pids;
    TsEvent now, next;
    double kbps = 0;
    double delayFactorMs = 0; // spread of the PCR arrival times within a second
};

struct SpliceEvent { // SCTE 35
    uint64_t serial = 0; // counts up over the life of the analyzer
    Micros at = 0;       // wall time
    uint16_t program = 0;
    std::string command; // "splice_insert", "time_signal"
    uint32_t eventId = 0;
    bool out = false; // away from the network, i.e. a break begins
    double duration = 0;
    std::string text; // for people
};

struct TsReport {
    bool synced = false;
    uint16_t transportId = 0;
    std::string network;
    double kbps = 0;
    double nullKbps = 0;
    int64_t utc = 0; // of the TDT or TOT, 0: none
    bool patSeen = false;
    std::vector<TsService> services; // in the order of the PAT
    std::vector<TsPid> pids;
    struct Check {
        uint64_t count = 0;
        Micros last = 0; // wall time
    };
    std::array<Check, kTsChecks> checks;
    std::vector<SpliceEvent> splices; // the latest ones

    const TsService *service(int id) const;
    const TsPid *pid(int pid) const;
};

// Looks at a transport stream of 188 byte packets: tables, bit rates and errors. feed() is
// called by one thread, everything else by any.
class TsAnalyzer {
public:
    // Arrival: intervals and rates are measured with the time given to feed(), for streams
    // that arrive in real time. Pcr: with the clock of the stream itself, for everything that
    // is read in bursts, such as files and HTTP.
    enum class Clock { Arrival, Pcr };
    explicit TsAnalyzer(Clock clock);

    void feed(const uint8_t *data, size_t size, Micros now);
    // The next packets do not continue the previous ones (reconnect, start of a repeated file)
    void discontinuity();
    void resetCounters(); // of errors
    TsReport report() const;
    double kbps() const;

    static uint32_t crc32(const uint8_t *data, size_t size);
    // Position of the first of several packets in a row, or -1
    static int findSync(const uint8_t *data, size_t size);

private:
    struct Section {
        std::vector<uint8_t> data;
        bool open = false;
    };
    struct Interval { // Something that has to come again within a limit
        Micros last = NoTime;
        bool seen = false;
    };
    struct PidState {
        TsPid info;
        int continuity = -1;
        bool duplicate = false;
        uint64_t windowPackets = 0;
        Interval presence, pts;
        int64_t pcr = -1; // 27 MHz
        Interval pcrTime;
        Micros pcrOffsetMin = 0, pcrOffsetMax = 0;
        bool pcrOffsetValid = false;
        double delayFactorMs = 0;
        Section section;
        bool carriesSections = false;
    };
    struct ServiceState {
        TsService info;
        int pmtVersion = -1;
        Interval pmt;
    };

    void packet(const uint8_t *p);
    void adaptationField(PidState &pid, const uint8_t *p, int length, bool discontinuity);
    void payload(PidState &pid, const uint8_t *data, int size, bool start);
    void takeSections(PidState &pid);
    void section(uint16_t pid, const uint8_t *s, int size);
    void pat(const uint8_t *s, int size);
    void pmt(uint16_t pid, const uint8_t *s, int size);
    void sdt(const uint8_t *s, int size);
    void nit(const uint8_t *s, int size);
    void eit(const uint8_t *s, int size);
    void vct(const uint8_t *s, int size);
    void splice(uint16_t pid, const uint8_t *s, int size);
    void time(const uint8_t *s, int size);
    void checkIntervals();
    void restartIntervals();
    void overdue(Interval &interval, Micros limit, TsCheck check);
    void closeWindow(Micros length);
    void error(TsCheck check);
    void seen(Interval &interval);
    PidState &pidState(uint16_t pid);
    ServiceState *serviceState(uint16_t id);
    std::string languageOf(const uint8_t *descriptors, int size) const;

    const Clock clock_;
    mutable std::mutex mutex_;
    std::vector<uint8_t> rest_; // incomplete packet at the end of the last data
    int badSync_ = 0;
    Micros now_ = 0; // wall
    Micros t_ = 0;   // clock_
    int clockPid_ = -1;
    Micros windowStart_ = NoTime;
    Micros lastCheck_ = 0;
    std::map<uint16_t, PidState> pids_;
    std::vector<ServiceState> services_;
    std::map<uint16_t, TsService> names_; // SDT may come before the PAT
    int patVersion_ = -1;
    Interval pat_, sdt_, nit_, eit_, tdt_;
    bool catSeen_ = false;
    Micros scrambledSince_ = NoTime;
    uint64_t windowPackets_ = 0;
    uint64_t spliceSerial_ = 0;
    std::string lastSplice_;
    Micros lastSpliceAt_ = NoTime;
    TsReport report_; // without services and pids
};

} // namespace msm
