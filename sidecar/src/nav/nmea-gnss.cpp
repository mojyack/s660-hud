#include "nmea-gnss.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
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
                } else {
                    if(u->valid != had_fix) {
                        LOG_INFO(logger, "gnss: {}", u->valid ? "fix" : "no fix");
                        had_fix = u->valid;
                    }
                    const auto lock = std::lock_guard(mutex);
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

auto NmeaGnss::sample(const double sim_time) -> Fix {
    const auto lock = std::lock_guard(mutex);
    auto       f    = fix;
    f.time          = sim_time;
    if(!f.valid) {
        f.pos   = fallback; // stand at the last known position
        f.speed = 0;
    } else if(f.speed > 1.0) {
        const auto dt = std::min(2.0, double(ticks_ns() - fix_ns) / 1e9);
        f.pos         = geo::offset(f.pos, f.heading, f.speed * dt);
    }
    return f;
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
