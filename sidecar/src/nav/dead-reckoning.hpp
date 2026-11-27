#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

#include "geo.hpp"

// Dead reckoning from the RCN (10 Hz, docs/protocol-spec.md §7) between GNSS fixes and
// while the GNSS is out (a tunnel). The fix's course steps once a second (20-28 deg at
// a corner) and the car stops at the fix after 2 s without one; the yaw and the speed
// turn and move it every 100 ms.
// - heading: the yaw is integrated into a relative heading, and each fix's course sets
//   the offset to the absolute one: the course is compared with the heading at the fix
//   time minus `course_lag_s`, and `gain` of the error is taken (all of it the first
//   time, after a gap or a large error).
// - travel: the speed is integrated along that heading into an east / north sum;
//   anchor() keeps the sum at a fix's time, and since() is the travel from there.
// Times are seconds on one clock (ticks_ns / 1e9).
// 2026-11-27 drive (688 fix pairs > 3 m/s): the course change between fixes minus the
// integrated yaw is 1.1 deg RMS with the lag 0.6 s and the bias below; the GNSS speed is
// 0.93 x speed_meter.
// Replaced in the app by PoseEkf (2026-11-27, nav-decisions #37); kept as the baseline that
// tools/poseval compares the EKF with.
struct DeadReckoning {
    static constexpr auto bias_dps     = -0.165; // yaw_rate offset while moving (2026-11-25 calibration; 11-27: -0.17)
    static constexpr auto course_lag_s = 0.6;    // the RMC course is this far behind the RCN yaw (2026-11-27)
    static constexpr auto speed_scale  = 0.93;   // GNSS speed / speed_meter (2026-11-27; the meter reads ~7% high)
    static constexpr auto gain         = 0.5;    // share of a fix's course error taken
    static constexpr auto reset_deg    = 45.0;   // a larger error: take the course as it is
    static constexpr auto stale_s      = 0.5;    // no RCN for this long: unknown (the fix alone)
    static constexpr auto max_step_s   = 0.2;    // a longer gap between samples is integrated as this

    struct Point {
        double t;
        double deg;  // relative heading (integrated yaw)
        double e, n; // travel so far, metres
    };
    std::array<Point, 64> hist; // ring, 6.4 s at 10 Hz
    size_t                count  = 0;
    double                rate   = 0; // newest yaw (deg/s, bias removed, 0 at rest)
    double                speed  = 0; // newest speed (m/s, scaled)
    double                offset = 0; // absolute heading = relative + offset
    bool                  fixed  = false;
    std::optional<Point>  anchored; // the sums at the last fix's time

    auto newest() const -> const Point& {
        return hist[(count - 1) % hist.size()];
    }

    // one RCN sample: yaw_rate (deg/s, right +) and speed_meter (km/h)
    auto push(const double t, const double yaw_dps, const double speed_kmh) -> void {
        const auto r = speed_kmh > 0 ? yaw_dps - bias_dps : 0.0; // at rest the yaw is noise around 0
        const auto v = speed_kmh / 3.6 * speed_scale;
        if(count == 0) {
            hist[0] = {t, 0, 0, 0};
            count   = 1;
        } else {
            const auto p = newest();
            if(t <= p.t) {
                return;
            }
            if(t - p.t > stale_s) {
                fixed    = false; // the RCN stopped for a while: start over from the next fix
                anchored = std::nullopt;
            }
            const auto dt             = std::min(t - p.t, max_step_s);
            const auto deg            = p.deg + (rate + r) / 2 * dt;
            const auto h              = ((p.deg + deg) / 2 + offset) * geo::deg2rad;
            const auto d              = (speed + v) / 2 * dt;
            hist[count % hist.size()] = {t, deg, p.e + d * std::sin(h), p.n + d * std::cos(h)};
            count += 1;
        }
        rate  = r;
        speed = v;
    }

    // the sums at `t`: interpolated in the history, extrapolated up to stale_s past it
    auto at_time(const double t) const -> std::optional<Point> {
        if(count == 0) {
            return std::nullopt;
        }
        const auto& last = newest();
        if(t >= last.t) {
            if(t - last.t > stale_s) {
                return std::nullopt;
            }
            const auto dt = t - last.t;
            const auto h  = (last.deg + rate * dt / 2 + offset) * geo::deg2rad;
            return Point{t, last.deg + rate * dt, last.e + speed * dt * std::sin(h), last.n + speed * dt * std::cos(h)};
        }
        const auto n = std::min(count, hist.size());
        for(auto i = size_t(1); i < n; i += 1) {
            const auto& b = hist[(count - i) % hist.size()];
            const auto& a = hist[(count - i - 1) % hist.size()];
            if(t >= a.t) {
                const auto k = (t - a.t) / (b.t - a.t);
                return Point{t, a.deg + (b.deg - a.deg) * k, a.e + (b.e - a.e) * k, a.n + (b.n - a.n) * k};
            }
        }
        return hist[(count - n) % hist.size()]; // older than the history
    }

    // a fix measured at `t`: the travel counts from here
    auto anchor(const double t) -> void {
        anchored = at_time(t);
    }

    // a fix's course, measured at `t`
    auto correct(const double t, const double course_deg) -> void {
        const auto p = at_time(t - course_lag_s);
        if(!p) {
            fixed = false;
            return;
        }
        const auto err = geo::angle_diff_deg(p->deg + offset, course_deg);
        if(!fixed || std::abs(err) > reset_deg) {
            offset = course_deg - p->deg;
            fixed  = true;
        } else {
            offset += err * gain;
        }
        offset = std::fmod(offset, 360.0);
    }

    // the absolute heading at `t` (0-360), nullopt without a recent RCN or a course yet
    auto heading(const double t) const -> std::optional<double> {
        const auto p = at_time(t);
        if(!fixed || !p) {
            return std::nullopt;
        }
        const auto h = std::fmod(p->deg + offset, 360.0);
        return h < 0 ? h + 360 : h;
    }

    // the travel {east, north} (m) from the anchored fix to `t`
    auto since(const double t) const -> std::optional<std::pair<double, double>> {
        const auto p = at_time(t);
        if(!fixed || !p || !anchored) {
            return std::nullopt;
        }
        return std::pair{p->e - anchored->e, p->n - anchored->n};
    }
};
