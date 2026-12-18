#pragma once
#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "pose-ekf.hpp"
#include "position-source.hpp"

// One NMEA 0183 sentence, as far as the position goes. parse_nmea() takes a
// line ("$GPRMC,...*4A", with or without CR/LF), checks the checksum and fills
// what the sentence carries; nullopt for a bad checksum / other sentences.
struct NmeaUpdate {
    enum class Kind { rmc,
                      gga,
    } kind;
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
// Between fixes (1-10 Hz) the position is carried on with the fix's speed and
// course (up to 2 s), so the car moves every frame instead of jumping. The time
// since the fix is counted on the receiver's clock (the RMC time), not from when
// the line arrived: at 4800 baud a line comes 0.1-0.7 s late (later behind a GSV),
// which made a step of up to ~10 m at each fix. The receive-time minus RMC-time
// offset that is smallest over the last lines (the least delayed one) maps
// ticks_ns to the receiver's clock.
// With the RCN (push_rcn(), from --vehicle-socket / --vehicle-log) the position comes from
// an EKF instead (PoseEkf: the yaw turns the heading, the speed moves it, the fixes correct
// them and the yaw bias / speed and yaw scales), also while the GNSS is out (up to dr_max_s /
// dr_max_m from the last fix; the accuracy grows with the filter's sigma). It is where the
// car is now: the fix's position is ~0.4 s old. Without the RCN: the fix's course and speed,
// in a straight line. A new fix moves the prediction: the difference fades out over
// blend_tau_s instead of a step.
struct NmeaGnss final : PositionSource {
    static constexpr auto hdop_m = 4.0; // ponytail: a guessed UERE; measure the receiver

    std::string            device;
    int                    baud = 9600;
    FILE*                  log  = nullptr; // --gnss-log: every line with the receive time
    std::thread            thread;
    std::atomic<bool>      quit = false;
    std::mutex             mutex;
    Fix                    fix;               // newest (under mutex)
    uint64_t               fix_ns   = 0;      // when it arrived (ticks_ns)
    double                 fix_utc  = -1;     // its RMC time, -1 = none
    int                    fix_sats = 0;      // satellites in use (the GGA before it), 0 = unknown
    std::array<double, 32> offsets;           // ticks (s) - RMC time of the last RMC lines (ring)
    size_t                 offset_count = 0;  // RMC lines seen
    double                 utc          = -1; // newest RMC time (under mutex), -1 = none yet
    uint64_t               utc_ns       = 0;  // when it arrived (ticks_ns)
    double                 heading      = 0;
    uint64_t               fix_seq      = 0; // valid fixes so far (under mutex)

    // sample()'s thread (with push_rcn()): the last fix taken, the EKF, the blend
    static constexpr auto dr_max_s    = 600.0;
    static constexpr auto dr_max_m    = 2000.0;
    static constexpr auto blend_tau_s = 0.3;
    struct Taken {
        LatLon pos;
        double t        = 0; // its time (ticks, s)
        double speed    = 0;
        double heading  = 0;
        double accuracy = 0;
    };
    std::optional<Taken> taken;
    uint64_t             taken_seq = 0;
    PoseEkf              ekf;
    double               blend_e = 0, blend_n = 0, blend_t = 0; // metres, at ticks blend_t

    auto   predict(double now, bool gnss_valid) const -> Fix;
    LatLon fallback{34.0, 133.5};

    auto start(std::string device, int baud, const std::string& log_path) -> bool;
    auto place(LatLon p) -> void;
    auto sample(double sim_time) -> Fix override;
    auto push_rcn(double yaw_dps, double speed_kmh) -> void; // an RCN sample (yaw_rate, speed_meter, 0 at rest), now; on sample()'s thread
    auto utc_now() -> std::optional<double>;                 // UTC seconds since the epoch from the receiver, carried on by ticks_ns
    auto run() -> void;
    auto read_port(int fd) -> void;
    ~NmeaGnss() override;
};
