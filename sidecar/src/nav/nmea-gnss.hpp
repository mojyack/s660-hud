#pragma once
#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "position-source.hpp"

// One NMEA 0183 sentence, as far as the position goes. parse_nmea() takes a
// line ("$GPRMC,...*4A", with or without CR/LF), checks the checksum and fills
// what the sentence carries; nullopt for a bad checksum / other sentences.
struct NmeaUpdate {
    enum class Kind { rmc,
                      gga } kind;
    bool   valid = false; // RMC status A / GGA quality > 0
    LatLon pos;
    double speed_mps  = 0;  // RMC
    double course_deg = -1; // RMC, -1 = empty
    double hdop       = 0;  // GGA, 0 = empty
    int    satellites = 0;  // GGA
    double utc        = -1; // RMC date + time: UTC seconds since the epoch, -1 = empty
};
auto parse_nmea(std::string_view line) -> std::optional<NmeaUpdate>;

// GNSS receiver on a serial port (--gnss DEV, --gnss-baud N), read on its own
// thread (opened again until it works: the device may appear later). sample() returns the newest fix: RMC gives position / speed /
// course, GGA the HDOP (accuracy = HDOP * hdop_m). Without a fix it reports the
// fallback position (place()) at rest, valid = false.
// The RMC date / time is the wall clock (utc_now()): the Zero 2W has no RTC and
// car mode no NTP. Taken with a fix, or without one when the year is plausible
// (a receiver that kept its time; a cold one starts at a default date).
// Between fixes (1 Hz) the position is carried on with the fix's speed and
// course (up to 2 s), so the car moves every frame instead of jumping. The time
// since the fix is counted on the receiver's clock (the RMC time), not from when
// the line arrived: at 4800 baud a line comes 0.1-0.7 s late (later behind a GSV),
// which made a step of up to ~10 m at each fix. The receive-time minus RMC-time
// offset that is smallest over the last lines (the least delayed one) maps
// ticks_ns to the receiver's clock.
// ponytail: straight-line prediction; the EKF with RCN speed / yaw replaces it
struct NmeaGnss final : PositionSource {
    static constexpr auto hdop_m = 4.0; // ponytail: a guessed UERE; measure the receiver

    std::string            device;
    int                    baud = 9600;
    FILE*                  log  = nullptr; // --gnss-log: every line with the receive time
    std::thread            thread;
    std::atomic<bool>      quit = false;
    std::mutex             mutex;
    Fix                    fix;               // newest (under mutex)
    uint64_t               fix_ns  = 0;       // when it arrived (ticks_ns)
    double                 fix_utc = -1;      // its RMC time, -1 = none
    std::array<double, 32> offsets;           // ticks (s) - RMC time of the last RMC lines (ring)
    size_t                 offset_count = 0;  // RMC lines seen
    double                 utc          = -1; // newest RMC time (under mutex), -1 = none yet
    uint64_t               utc_ns       = 0;  // when it arrived (ticks_ns)
    double                 heading      = 0;
    LatLon                 fallback{34.0, 133.5};

    auto start(std::string device, int baud, const std::string& log_path) -> bool;
    auto place(LatLon p) -> void;
    auto sample(double sim_time) -> Fix override;
    auto utc_now() -> std::optional<double>; // UTC seconds since the epoch from the receiver, carried on by ticks_ns
    auto run() -> void;
    auto read_port(int fd) -> void;
    ~NmeaGnss() override;
};
