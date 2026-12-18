#include "nmea-gnss.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <ctime>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>

#include "../core/log.hpp"
#include "../core/time.hpp"

namespace {
auto to_double(const std::string_view s) -> double {
    auto v = 0.0;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}

// "3350.123,N" (ddmm.mmmm) -> degrees
auto coord(const std::string_view v, const std::string_view hemi, const int deg_digits) -> double {
    if(v.size() < size_t(deg_digits)) {
        return 0;
    }
    const auto d = to_double(v.substr(0, deg_digits)) + to_double(v.substr(deg_digits)) / 60.0;
    return hemi == "S" || hemi == "W" ? -d : d;
}

// "123519.25" (hhmmss.ss) + "230394" (ddmmyy) -> UTC seconds since the epoch, -1 if empty / malformed
auto rmc_utc(const std::string_view hms, const std::string_view dmy) -> double {
    if(hms.size() < 6 || dmy.size() != 6) {
        return -1;
    }
    auto num = [](const std::string_view s) {
        auto v = -1;
        std::from_chars(s.data(), s.data() + s.size(), v);
        return v;
    };
    auto tmv       = std::tm{};
    tmv.tm_hour    = num(hms.substr(0, 2));
    tmv.tm_min     = num(hms.substr(2, 2));
    tmv.tm_mday    = num(dmy.substr(0, 2));
    tmv.tm_mon     = num(dmy.substr(2, 2)) - 1;
    tmv.tm_year    = num(dmy.substr(4, 2)) + 100; // 20yy
    const auto sec = to_double(hms.substr(4));
    if(tmv.tm_hour < 0 || tmv.tm_hour > 23 || tmv.tm_min < 0 || tmv.tm_min > 59 || sec < 0 || sec >= 61 ||
       tmv.tm_mday < 1 || tmv.tm_mday > 31 || tmv.tm_mon < 0 || tmv.tm_mon > 11 || tmv.tm_year < 100) {
        return -1;
    }
    return double(timegm(&tmv)) + sec;
}

auto speed_constant(const int baud) -> speed_t {
    switch(baud) {
    case 4800:
        return B4800;
    case 19200:
        return B19200;
    case 38400:
        return B38400;
    case 57600:
        return B57600;
    case 115200:
        return B115200;
    case 230400:
        return B230400;
    case 460800:
        return B460800;
    default:
        return B9600;
    }
}
} // namespace

auto parse_nmea(std::string_view line) -> std::optional<NmeaUpdate> {
    while(!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.remove_suffix(1);
    }
    const auto star = line.rfind('*');
    if(line.size() < 7 || line[0] != '$' || star == line.npos || star + 3 != line.size()) {
        return std::nullopt;
    }
    auto sum = 0;
    for(const auto c : line.substr(1, star - 1)) {
        sum ^= static_cast<unsigned char>(c);
    }
    auto given = 0;
    if(std::from_chars(line.data() + star + 1, line.data() + line.size(), given, 16).ec != std::errc() || given != sum) {
        return std::nullopt;
    }
    auto f = std::vector<std::string_view>();
    for(auto body = line.substr(1, star - 1);;) {
        const auto c = body.find(',');
        f.push_back(body.substr(0, c));
        if(c == body.npos) {
            break;
        }
        body.remove_prefix(c + 1);
    }
    const auto type = f[0].size() == 5 ? f[0].substr(2) : std::string_view(); // any talker (GP, GN, GL, ...)
    auto       u    = NmeaUpdate{};
    if(type == "RMC" && f.size() >= 9) {
        u.kind      = NmeaUpdate::Kind::rmc;
        u.valid     = f[2] == "A" && !f[3].empty() && !f[5].empty();
        u.pos       = {coord(f[3], f[4], 2), coord(f[5], f[6], 3)};
        u.speed_mps = to_double(f[7]) * 1852.0 / 3600.0;
        if(!f[8].empty()) {
            u.course_deg = to_double(f[8]);
        }
        if(f.size() >= 10) {
            u.utc = rmc_utc(f[1], f[9]);
        }
        return u;
    }
    if(type == "GGA" && f.size() >= 9) {
        u.kind       = NmeaUpdate::Kind::gga;
        u.valid      = !f[6].empty() && f[6] != "0" && !f[2].empty() && !f[4].empty();
        u.pos        = {coord(f[2], f[3], 2), coord(f[4], f[5], 3)};
        u.satellites = int(to_double(f[7]));
        u.hdop       = to_double(f[8]);
        return u;
    }
    return std::nullopt;
}

auto NmeaGnss::start(std::string dev, const int b, const std::string& log_path) -> bool {
    device = std::move(dev);
    baud   = b;
    if(!log_path.empty()) {
        log = std::fopen(log_path.c_str(), "a");
        if(log == nullptr) {
            LOG_WARN(logger, "gnss: cannot write {}", log_path);
        } else {
            // a header per run: the monotonic clock of the lines is that of ftavnd's
            // RCN logs (their "open" event), boot_id tells the boots apart
            auto       id = std::array<char, 64>();
            const auto f  = std::fopen("/proc/sys/kernel/random/boot_id", "r");
            if(f == nullptr || std::fgets(id.data(), id.size(), f) == nullptr) {
                id[0] = '\0';
            }
            if(f != nullptr) {
                std::fclose(f);
            }
            std::fprintf(log, "%.3f # open %s at %d baud, boot_id %s", double(ticks_ns()) / 1e9, device.c_str(), baud, id.data());
            std::fflush(log);
        }
    }
    fix.pos = fallback;
    LOG_INFO(logger, "gnss: {} at {} baud", device, baud);
    thread = std::thread([this] { run(); });
    return true;
}

// open the port (again) until it works: in car mode its USB serial driver is
// loaded after the app starts (/etc/s660/late), and a cable can come loose
auto NmeaGnss::run() -> void {
    auto warned = false;
    while(!quit) {
        const auto fd = open(device.c_str(), O_RDONLY | O_NOCTTY | O_CLOEXEC);
        if(fd < 0) {
            if(!warned) {
                LOG_WARN(logger, "gnss: cannot open {}: {}; retrying", device, strerror(errno));
                warned = true;
            }
            for(auto i = 0; i < 10 && !quit; i += 1) {
                usleep(100'000);
            }
            continue;
        }
        auto tio = termios{};
        tcgetattr(fd, &tio);
        cfmakeraw(&tio);
        cfsetspeed(&tio, speed_constant(baud));
        tio.c_cflag |= CLOCAL | CREAD;
        tcsetattr(fd, TCSANOW, &tio);
        LOG_INFO(logger, "gnss: {} open", device);
        warned = false;
        read_port(fd);
        close(fd);
    }
}

auto NmeaGnss::read_port(const int fd) -> void {
    auto buf     = std::string();
    auto had_fix = false;
    auto hdop    = 0.0;
    auto sats    = 0;
    auto chunk   = std::array<char, 512>();
    while(!quit) {
        auto pfd = pollfd{fd, POLLIN, 0};
        if(poll(&pfd, 1, 200) <= 0) {
            continue;
        }
        const auto n = read(fd, chunk.data(), chunk.size());
        if(n <= 0) {
            LOG_ERROR(logger, "gnss: {} read failed", device);
            const auto lock = std::lock_guard(mutex);
            fix.valid       = false;
            return;
        }
        buf.append(chunk.data(), size_t(n));
        for(auto nl = buf.find('\n'); nl != buf.npos; nl = buf.find('\n')) {
            const auto line = std::string_view(buf).substr(0, nl);
            if(log != nullptr) {
                std::fprintf(log, "%.3f %.*s\n", double(ticks_ns()) / 1e9, int(line.size() - (line.ends_with('\r') ? 1 : 0)), line.data());
                std::fflush(log);
            }
            if(const auto u = parse_nmea(line)) {
                if(u->kind == NmeaUpdate::Kind::gga) {
                    hdop = u->valid ? u->hdop : 0;
                    sats = u->valid ? u->satellites : 0;
                } else {
                    if(u->valid != had_fix) {
                        LOG_INFO(logger, "gnss: {}", u->valid ? "fix" : "no fix");
                        had_fix = u->valid;
                    }
                    const auto lock = std::lock_guard(mutex);
                    // 2026-01-01: a cold receiver's default date is older
                    if(u->utc >= 0 && (u->valid || u->utc >= 1767225600.0)) {
                        if(utc < 0) {
                            LOG_INFO(logger, "gnss: time {:.0f} (system clock {})", u->utc, std::time(nullptr));
                        }
                        utc                                    = u->utc;
                        utc_ns                                 = ticks_ns();
                        offsets[offset_count % offsets.size()] = double(utc_ns) / 1e9 - utc;
                        offset_count += 1;
                    }
                    if(u->valid) {
                        // the course is noise when slow: keep the last one
                        if(u->course_deg >= 0 && u->speed_mps > 1.0) {
                            heading = u->course_deg;
                        }
                        fix.pos      = u->pos;
                        fix.speed    = u->speed_mps;
                        fix.heading  = heading;
                        fix.accuracy = hdop > 0 ? hdop * hdop_m : 10.0;
                        fallback     = u->pos;
                        fix_ns       = ticks_ns();
                        fix_utc      = u->utc;
                        fix_sats     = sats;
                        fix_seq += 1;
                    }
                    fix.valid = u->valid;
                }
            }
            buf.erase(0, nl + 1);
        }
        if(buf.size() > 4096) {
            buf.clear(); // not NMEA (wrong baud rate)
        }
    }
}

auto NmeaGnss::place(const LatLon p) -> void {
    const auto lock = std::lock_guard(mutex);
    fallback        = p;
    if(!fix.valid) {
        fix.pos = p;
    }
}

namespace {
auto add_en(const LatLon p, const double e, const double n) -> LatLon {
    return geo::offset(geo::offset(p, 90, e), 0, n);
}
} // namespace

// where the car is at ticks `now` from the last fix taken
auto NmeaGnss::predict(const double now, const bool gnss_valid) const -> Fix {
    auto       f   = Fix();
    const auto age = now - taken->t;
    if(const auto s = ekf.at(now); s && age <= dr_max_s) {
        const auto pos = ekf.to_latlon(s->e, s->n);
        if(geo::distance_m(pos, taken->pos) <= dr_max_m) {
            f.pos      = pos;
            f.heading  = s->heading_deg;
            f.speed    = s->speed;
            f.accuracy = std::max(taken->accuracy, s->sigma); // the GNSS's while it has fixes
            f.valid    = true;
            return f;
        }
    }
    f.pos      = taken->pos;
    f.heading  = taken->heading;
    f.accuracy = taken->accuracy;
    f.valid    = gnss_valid;
    if(!gnss_valid) {
        return f; // stand at the last fix
    }
    f.speed = taken->speed;
    if(f.speed > 1.0) {
        f.pos = geo::offset(f.pos, f.heading, f.speed * std::clamp(age, 0.0, 2.0));
    }
    return f;
}

auto NmeaGnss::sample(const double sim_time) -> Fix {
    auto f     = Fix();
    auto fix_t = 0.0;
    auto seq   = uint64_t(0);
    auto fb    = LatLon();
    auto sats  = 0;
    {
        const auto lock = std::lock_guard(mutex);
        f               = fix;
        seq             = fix_seq;
        fb              = fallback;
        sats            = fix_sats;
        // the fix's time on ticks: its RMC time on the receiver's clock (the least
        // delayed receive time minus RMC time), else when it arrived
        fix_t = double(fix_ns) / 1e9;
        if(fix_utc >= 0 && offset_count > 0) {
            auto offset = offsets[0];
            for(auto i = size_t(1); i < std::min(offset_count, offsets.size()); i += 1) {
                offset = std::min(offset, offsets[i]);
            }
            // off the receive time by more than a line delay: the receiver's clock
            // jumped (the window still holds the old offsets); keep the receive time
            if(const auto by_utc = fix_utc + offset; std::abs(by_utc - fix_t) < 1.5) {
                fix_t = by_utc;
            }
        }
    }
    const auto now = double(ticks_ns()) / 1e9;
    const auto k   = std::exp(-std::max(0.0, now - blend_t) / blend_tau_s);
    if(seq != taken_seq) {
        // a new fix: where the car was drawn from the last one, to fade the difference
        const auto old = taken ? std::optional(predict(now, true).pos) : std::nullopt;
        taken_seq      = seq;
        taken          = Taken{f.pos, fix_t, f.speed, f.heading, f.accuracy};
        // the course is noise when slow (f.heading is the last one then)
        ekf.observe({fix_t, f.pos, f.accuracy / hdop_m * PoseEkf::sigma_per_hdop, f.speed, f.speed > 1.0 ? f.heading : -1, sats});
        if(old) {
            const auto nw       = predict(now, true).pos;
            const auto [de, dn] = geo::delta_en(*old, nw);
            blend_e             = blend_e * k + de;
            blend_n             = blend_n * k + dn;
            blend_t             = now;
        }
    }
    if(!taken) {
        f.pos   = fb; // no fix yet: stand at the fallback position
        f.speed = 0;
        f.valid = false;
        f.time  = sim_time;
        return f;
    }
    auto p = predict(now, f.valid);
    p.gnss = f.valid;
    if(!p.valid && !f.valid) {
        p.pos = fb; // lost without dead reckoning: the last fix (or place())
    }
    const auto kb = std::exp(-std::max(0.0, now - blend_t) / blend_tau_s);
    p.pos         = add_en(p.pos, blend_e * kb, blend_n * kb);
    p.time        = sim_time;
    return p;
}

auto NmeaGnss::push_rcn(const double yaw_dps, const double speed_kmh) -> void {
    ekf.push(double(ticks_ns()) / 1e9, yaw_dps, speed_kmh);
}

auto NmeaGnss::utc_now() -> std::optional<double> {
    const auto lock = std::lock_guard(mutex);
    if(utc < 0) {
        return std::nullopt;
    }
    return utc + double(ticks_ns() - utc_ns) / 1e9;
}

NmeaGnss::~NmeaGnss() {
    quit = true;
    if(thread.joinable()) {
        thread.join();
    }
    if(log != nullptr) {
        std::fclose(log);
    }
}
