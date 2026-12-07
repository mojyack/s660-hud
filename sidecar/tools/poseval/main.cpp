// Replays a drive's GNSS and RCN logs through the app's position filters offline and
// compares them (docs/nav-roadmap.md Phase 4):
//   poseval GNSS_LOG DRIVE_JSONL [KEY=VALUE]...
// GNSS_LOG: a --gnss-log file (/data/log/gnss.log), DRIVE_JSONL: the ftavnd log of the same
// drive (both on CLOCK_MONOTONIC: the "open: monotonic" event, the gnss.log line times).
// Filters: the straight line from the last fix and PoseEkf (src/nav/pose-ekf.hpp). The
// fix's time is its RMC time on the receiver's clock (NmeaGnss: the smallest receive - RMC offset of the last 32 lines);
// the filters take a fix when its line arrived, with the RCN received before it.
// Prints:
// - fix: the prediction of each fix (moving, > 1 m/s) from the ones before it
//   (straight: at the fix's time, the EKF: at its time - lag_pos_s)
// - GNSS outages in the log (> 5 s between valid fixes): the EKF against the fix after each
// - outage: from every 10th moving fix, no GNSS for 30 / 60 s, then the error against the fix
//   there (error percentiles, and the EKF's sigma)
// KEY=VALUE: PoseEkf::Tuning members, pos_m (fix sigma = HDOP x this, default sigma_per_hdop),
// est=0 (the bias and the scales stay at their initial values), init_bias / init_scale / init_gain=
// (other initial values), from=SEC (outages from this long after the first fix), csv=PATH (the EKF's estimates
// at each fix: t, bias deg/s, scale, sigma, error, speed, yaw scale, lat, lon).
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <print>
#include <string>
#include <vector>

#include "../../src/nav/nmea-gnss.hpp"
#include "../../src/nav/pose-ekf.hpp"
#include "../../src/vehicle/session-log.hpp"

namespace {
struct Event {
    double       t;      // when it arrived
    bool         is_fix; // else RCN
    double       yaw = 0, kmh = 0;
    bool         still = false; // all wheel speeds 0
    PoseEkf::Obs fix   = {};
    double       hdop  = 0;
};

auto percentile(std::vector<double> v, const double p) -> double {
    if(v.empty()) {
        return NAN;
    }
    std::ranges::sort(v);
    return v[std::min(v.size() - 1, size_t(p * double(v.size())))];
}

auto summary(const char* const name, const std::vector<double>& v) -> void {
    std::println("  {:<22} n {:4}  median {:6.2f}  p90 {:6.2f}  max {:6.2f} m", name, v.size(), percentile(v, 0.5), percentile(v, 0.9), percentile(v, 1.0));
}

// NmeaGnss's straight-line prediction (predict() without RCN) from the last fix
struct Straight {
    LatLon pos;
    double t = -1, speed = 0, heading = 0;
    bool   have = false;

    auto take(const PoseEkf::Obs& o) -> void {
        have  = true;
        pos   = o.pos;
        t     = o.t;
        speed = o.speed;
        if(o.speed > 1.0 && o.course >= 0) {
            heading = o.course;
        }
    }
    auto at(const double now) const -> LatLon {
        return speed > 1.0 ? geo::offset(pos, heading, speed * std::clamp(now - t, 0.0, 2.0)) : pos;
    }
};
} // namespace

auto main(const int argc, const char* const* const argv) -> int {
    if(argc < 3) {
        std::println(stderr, "usage: poseval GNSS_LOG DRIVE_JSONL [KEY=VALUE]...");
        return 2;
    }
    auto tune      = PoseEkf::Tuning();
    auto pos_m     = PoseEkf::sigma_per_hdop;
    auto est       = true;
    auto wheels    = true; // at rest when all wheel speeds are 0
    auto csv       = std::string();
    auto init_bias = NAN, init_scale = NAN, init_gain = NAN;
    auto from = 0.0; // outages start this many seconds after the first fix
    for(auto i = 3; i < argc; i += 1) {
        const auto a  = std::string(argv[i]);
        const auto eq = a.find('=');
        const auto k  = a.substr(0, eq);
        const auto v  = a.substr(eq + 1);
#define T(m)                   \
    if(k == #m) {              \
        tune.m = std::stod(v); \
        continue;              \
    }
        T(lag_pos_s)
        T(lag_course_s)
        T(q_heading_deg)
        T(q_speed)
        T(q_side_m)
        T(q_bias_dps) T(q_scale) T(q_gain) T(r_speed_mps) T(r_course_deg) T(r_course_mps) T(r_course_lag_s) T(gate_chi2) T(min_course_v) T(min_scale_v) T(sats_ref) T(sats_pow) T(sats_course);
#undef T
        if(k == "pos_m") {
            pos_m = std::stod(v);
        } else if(k == "init_bias") {
            init_bias = std::stod(v);
        } else if(k == "init_scale") {
            init_scale = std::stod(v);
        } else if(k == "init_gain") {
            init_gain = std::stod(v);
        } else if(k == "from") {
            from = std::stod(v);
        } else if(k == "wheels") {
            wheels = v != "0";
        } else if(k == "est") {
            est = v != "0";
        } else if(k == "csv") {
            csv = v;
        } else {
            std::println(stderr, "unknown {}", k);
            return 2;
        }
    }

    auto events = std::vector<Event>();
    {
        // the GNSS: RMC (with the GGA HDOP before it)
        auto in      = std::ifstream(argv[1]);
        auto line    = std::string();
        auto hdop    = 0.0;
        auto sats    = 0;
        auto offsets = std::vector<double>();
        while(std::getline(in, line)) {
            const auto sp = line.find(' ');
            if(sp == line.npos) {
                continue;
            }
            const auto t = std::stod(line.substr(0, sp));
            const auto u = parse_nmea(std::string_view(line).substr(sp + 1));
            if(!u) {
                continue;
            }
            if(u->kind == NmeaUpdate::Kind::gga) {
                hdop = u->valid ? u->hdop : 0;
                sats = u->valid ? u->satellites : 0;
                continue;
            }
            if(u->utc < 0) {
                continue;
            }
            offsets.push_back(t - u->utc);
            if(!u->valid) {
                continue;
            }
            auto off = offsets.back();
            for(auto i = offsets.size() - std::min<size_t>(offsets.size(), 32); i < offsets.size(); i += 1) {
                off = std::min(off, offsets[i]);
            }
            auto e = Event{t, true};
            e.fix  = {u->utc + off, u->pos, (hdop > 0 ? hdop : 2.5) * pos_m, u->speed_mps, u->speed_mps > 1.0 ? u->course_deg : -1, sats};
            e.hdop = hdop;
            events.push_back(e);
        }
    }
    {
        auto in    = std::ifstream(argv[2]);
        auto line  = std::string();
        auto mono0 = -1.0;
        while(std::getline(in, line)) {
            if(mono0 < 0) {
                if(const auto k = line.find("open: monotonic "); k != line.npos) {
                    mono0 = std::stod(line.substr(k + 16));
                }
                continue;
            }
            auto t = 0.0;
            if(const auto r = SessionLog::parse_line(line, &t); r && r->yaw_rate) {
                auto e  = Event{mono0 + t, false};
                e.yaw   = *r->yaw_rate;
                e.kmh   = r->speed_meter ? *r->speed_meter : r->speed.value_or(0);
                e.still = r->wheel_speed_fr == 0 && r->wheel_speed_fl == 0 && r->wheel_speed_rr == 0 && r->wheel_speed_rl == 0;
                events.push_back(e);
            }
        }
    }
    std::ranges::stable_sort(events, {}, &Event::t);

    auto ekf = PoseEkf();
    ekf.tune = tune;
    if(!est) {
        ekf.bias_var        = 0;
        ekf.scale_var       = 0;
        ekf.tune.q_bias_dps = 0;
        ekf.tune.q_scale    = 0;
        ekf.gain_var        = 0;
        ekf.tune.q_gain     = 0;
    }
    if(!std::isnan(init_bias)) {
        ekf.bias = init_bias * geo::deg2rad;
    }
    if(!std::isnan(init_scale)) {
        ekf.scale = init_scale;
    }
    if(!std::isnan(init_gain)) {
        ekf.gain = init_gain;
    }
    auto leg     = Straight();
    auto t_first = -1.0;

    struct Start {
        size_t  index; // the fix event
        PoseEkf ekf;
    };
    auto starts = std::vector<Start>();
    auto e_line = std::vector<double>(), e_ekf = std::vector<double>();
    auto j_ekf  = std::vector<double>();
    auto out    = csv.empty() ? nullptr : std::fopen(csv.c_str(), "w");
    auto moving = 0;
    auto gaps   = std::vector<std::string>();
    for(auto i = size_t(0); i < events.size(); i += 1) {
        const auto& e = events[i];
        if(!e.is_fix) {
            ekf.push(e.t, e.yaw, wheels && e.still ? 0 : e.kmh);
            continue;
        }
        const auto& o = e.fix;
        // a real outage (no valid fix for a while): the EKF's error at the fix after it
        if(leg.have && o.t - leg.t > 5) {
            if(const auto s = ekf.at(o.t - ekf.tune.lag_pos_s)) {
                const auto pe = ekf.to_latlon(s->e, s->n);
                const auto d  = geo::distance_m(o.pos, pe);
                const auto b  = o.course >= 0 ? (geo::bearing_deg(o.pos, pe) - o.course) * geo::deg2rad : NAN;
                gaps.push_back(std::format("  {:7.1f} s for {:5.1f} s ({:4.1f} m/s): error {:6.1f} m (along {:6.1f}, across {:6.1f}), sigma {:5.1f} m", leg.t, o.t - leg.t, o.speed, d, d * std::cos(b), d * std::sin(b), s->sigma));
            }
        }
        if(o.speed > 1.0 && leg.have) {
            e_line.push_back(geo::distance_m(leg.at(o.t), o.pos));
            if(const auto s = ekf.at(o.t - ekf.tune.lag_pos_s)) {
                const auto err = geo::distance_m(ekf.to_latlon(s->e, s->n), o.pos);
                e_ekf.push_back(err);
            }
        }
        // the step the fix makes in the drawn position (NmeaGnss fades it out over 0.3 s)
        const auto moving_fix = o.speed > 1.0 && leg.have;
        const auto before_k   = ekf.at(e.t);
        const auto before_ll  = before_k ? std::optional(ekf.to_latlon(before_k->e, before_k->n)) : std::nullopt;
        leg.take(o);
        ekf.observe(o);
        if(moving_fix) {
            if(const auto a = ekf.at(e.t); a && before_ll) {
                j_ekf.push_back(geo::distance_m(*before_ll, ekf.to_latlon(a->e, a->n)));
            }
        }
        if(out != nullptr && ekf.fixed) {
            const auto& x   = ekf.newest();
            const auto  s   = ekf.at(o.t - ekf.tune.lag_pos_s);
            const auto  err = s ? geo::distance_m(ekf.to_latlon(s->e, s->n), o.pos) : NAN;
            const auto  pe  = s ? ekf.to_latlon(s->e, s->n) : LatLon{NAN, NAN};
            std::println(out, "{:.2f},{:.4f},{:.4f},{:.2f},{:.2f},{:.2f},{:.4f},{:.7f},{:.7f}", o.t, x.x[PoseEkf::ib] * geo::rad2deg, x.x[PoseEkf::ik], s ? s->sigma : NAN, err, o.speed, x.x[PoseEkf::ig], pe.lat, pe.lon);
        }
        if(t_first < 0) {
            t_first = o.t;
        }
        if(o.speed > 3.0 && ekf.fixed && o.t >= t_first + from) {
            if(moving % 10 == 0) {
                starts.push_back({i, ekf});
            }
            moving += 1;
        }
    }
    if(out != nullptr) {
        std::fclose(out);
    }
    std::println("fix-to-fix prediction (moving fixes):");
    summary("straight", e_line);
    summary("PoseEkf", e_ekf);
    std::println("step of the drawn position at a fix (moving):");
    summary("PoseEkf", j_ekf);
    std::println("  EKF position fixes not taken (gate): {}, position resets {}", ekf.gated, ekf.resets);

    std::println("GNSS outages in the log (> 5 s): the fix after each against the EKF");
    for(const auto& g : gaps) {
        std::println("{}", g);
    }
    for(const auto len : {10.0, 30.0, 60.0}) {
        auto al_ekf = std::vector<double>(), ac_ekf = std::vector<double>();
        auto o_ekf = std::vector<double>(), sig = std::vector<double>(), ratio = std::vector<double>();
        for(const auto& s : starts) {
            auto       k  = s.ekf;
            const auto t0 = events[s.index].fix.t;
            for(auto i = s.index + 1; i < events.size(); i += 1) {
                const auto& e = events[i];
                if(!e.is_fix) {
                    k.push(e.t, e.yaw, wheels && e.still ? 0 : e.kmh);
                    continue;
                }
                if(e.fix.t < t0 + len) {
                    continue; // out
                }
                const auto& o  = e.fix;
                const auto  pk = k.at(o.t - k.tune.lag_pos_s);
                if(!pk) {
                    break; // the RCN stopped
                }
                const auto pe  = k.to_latlon(pk->e, pk->n);
                const auto err = geo::distance_m(pe, o.pos);
                // along / across the course there (+: ahead / right)
                if(o.course >= 0) {
                    const auto d = geo::distance_m(o.pos, pe);
                    const auto b = (geo::bearing_deg(o.pos, pe) - o.course) * geo::deg2rad;
                    al_ekf.push_back(d * std::cos(b));
                    ac_ekf.push_back(d * std::sin(b));
                }
                o_ekf.push_back(err);
                sig.push_back(pk->sigma);
                ratio.push_back(err / pk->sigma);
                if(std::getenv("POSEVAL_CASES") != nullptr) {
                    std::println(stderr, "{:.0f} s from {:.1f}: ekf {:.1f} sigma {:.1f} along/across {:.1f} {:.1f}", len, t0, err, pk->sigma, al_ekf.empty() ? NAN : al_ekf.back(), ac_ekf.empty() ? NAN : ac_ekf.back());
                }
                break;
            }
        }
        std::println("outage {:.0f} s:", len);
        summary("PoseEkf", o_ekf);
        summary("PoseEkf sigma", sig);
        const auto signed_summary = [](const char* const name, const std::vector<double>& v) {
            auto a = v;
            for(auto& x : a) {
                x = std::abs(x);
            }
            std::println("  {:<22} p10 {:6.2f}  median {:6.2f}  p90 {:6.2f}  |median| {:5.2f}  |p90| {:5.2f}", name, percentile(v, 0.1), percentile(v, 0.5), percentile(v, 0.9), percentile(a, 0.5), percentile(a, 0.9));
        };
        signed_summary("EKF along (+ahead)", al_ekf);
        signed_summary("EKF across (+right)", ac_ekf);
        std::println("  {:<22} median {:.2f}  p90 {:.2f}", "error / sigma", percentile(ratio, 0.5), percentile(ratio, 0.9));
    }
    if(ekf.count > 0) {
        const auto& x = ekf.newest();
        std::println("final: bias {:.3f} deg/s (sd {:.3f}), scale {:.4f} (sd {:.4f}), yaw scale {:.4f} (sd {:.4f})", x.x[PoseEkf::ib] * geo::rad2deg, std::sqrt(x.P[PoseEkf::ib][PoseEkf::ib]) * geo::rad2deg, x.x[PoseEkf::ik], std::sqrt(x.P[PoseEkf::ik][PoseEkf::ik]), x.x[PoseEkf::ig], std::sqrt(x.P[PoseEkf::ig][PoseEkf::ig]));
    }
    return 0;
}
