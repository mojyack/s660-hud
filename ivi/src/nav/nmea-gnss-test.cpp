// parse_nmea(): checksum, coordinates, units; PoseEkf, also after an outage (meson test 'nmea-gnss')
#include <cassert>
#include <cmath>
#include <vector>

#include "nmea-gnss.hpp"
#include "pose-ekf.hpp"

auto main() -> int {
    // this receiver without a fix (2026-11-27, 4800 baud)
    const auto nofix = parse_nmea("$GPRMC,055340.265,V,,,,,,,271126,,,N*4A\r\n");
    assert(nofix && nofix->kind == NmeaUpdate::Kind::rmc && !nofix->valid);
    assert(std::abs(nofix->utc - (1795758820.0 + 0.265)) < 1e-6); // 2026-11-27 05:53:40.265 UTC
    assert(parse_nmea("$GPGGA,055340.265,,,,,0,00,,,M,0.0,M,,0000*50") && !parse_nmea("$GPGGA,055340.265,,,,,0,00,,,M,0.0,M,,0000*50")->valid);
    assert(!parse_nmea("$GPRMC,055340.265,V,,,,,,,271126,,,N*4B")); // bad checksum
    assert(!parse_nmea("$GPGSA,A,1,,,,,,,,,,,,,,,*1E"));            // not about the position

    // the textbook RMC / GGA (checksums from them)
    const auto rmc = parse_nmea("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A");
    assert(rmc && rmc->valid);
    assert(std::fmod(rmc->utc, 86400) == 12 * 3600 + 35 * 60 + 19); // yy is 20yy: 2094-03-23 12:35:19
    assert(std::abs(rmc->pos.lat - (48 + 7.038 / 60)) < 1e-9 && std::abs(rmc->pos.lon - (11 + 31.0 / 60)) < 1e-9);
    assert(std::abs(rmc->speed_mps - 22.4 * 1852 / 3600) < 1e-9 && std::abs(rmc->course_deg - 84.4) < 1e-9);
    const auto gga = parse_nmea("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47");
    assert(gga && gga->valid && gga->satellites == 8 && std::abs(gga->hdop - 0.9) < 1e-9);
    // southern / western hemispheres
    const auto sw = parse_nmea("$GNRMC,000000,A,3350.000,S,13230.000,W,0.0,,010126,,,A*4D");
    assert(sw && sw->pos.lat < 0 && sw->pos.lon < 0 && sw->course_deg < 0);
    assert(sw->utc == 1767225600.0); // 2026-01-01 00:00:00

    // PoseEkf: a car whose yaw_rate reads 3% low with a bias of -0.25 deg/s and whose meter
    // reads 8% high (the filter starts from bias0 / scale0 / gain0), driving 10 m/s through
    // alternating 20 s curves of +-6 deg/s; exact fixes once a second, the position / speed
    // lag_pos_s and the course lag_course_s behind, each arriving 0.5 s after its time
    {
        auto       ekf   = PoseEkf();
        const auto lag_p = ekf.tune.lag_pos_s, lag_c = ekf.tune.lag_course_s;
        const auto o    = LatLon{33.85, 132.75};
        const auto rate = [](const double t) { return int(t / 20) % 2 == 0 ? 6.0 : -6.0; }; // true deg/s
        // the true path, integrated finely
        struct P {
            double e, n, h;
        };
        auto       path = std::vector<P>{{0, 0, 45}};
        const auto dt   = 0.01;
        for(auto i = 1; i <= 46000; i += 1) {
            const auto& p = path.back();
            const auto  h = p.h + rate((i - 0.5) * dt) * dt;
            const auto  m = (p.h + h) / 2 * geo::deg2rad;
            path.push_back({p.e + 10 * dt * std::sin(m), p.n + 10 * dt * std::cos(m), h});
        }
        const auto truth = [&](const double t) { return path[size_t(std::lround(t / dt))]; };
        const auto at_ll = [&](const P& p) { return LatLon{o.lat + p.n / geo::earth_radius_m * geo::rad2deg, o.lon + p.e / (geo::earth_radius_m * std::cos(o.lat * geo::deg2rad)) * geo::rad2deg}; };
        assert(!ekf.at(0));
        auto next_fix = 1.0;
        for(auto i = 0; i <= 3990; i += 1) {
            const auto t = i * 0.1;
            ekf.push(t, rate(t) / 1.03 - 0.25, 36 * 1.08);
            if(t >= next_fix + 0.5 - 1e-9) {
                const auto tf = next_fix;
                const auto pp = truth(tf - lag_p);
                const auto c  = std::fmod(truth(tf - lag_c).h + 360, 360);
                assert(ekf.observe({tf, at_ll(pp), 1.5, 10, c}));
                next_fix += 1;
            }
        }
        assert(ekf.fixed);
        const auto& x = ekf.newest().x;
        assert(std::abs(x[PoseEkf::ib] * geo::rad2deg + 0.25 * 1.03) < 0.02); // the bias in true deg/s
        assert(std::abs(x[PoseEkf::ik] - 1 / 1.08) < 0.003);
        assert(std::abs(x[PoseEkf::ig] - 1.03) < 0.01);
        // the pose now (not the fix's time)
        const auto now = 399.0;
        const auto s   = ekf.at(now);
        assert(s && geo::distance_m(ekf.to_latlon(s->e, s->n), at_ll(truth(now))) < 0.5); // (e / n are from the filter's origin)
        assert(std::abs(geo::angle_diff_deg(s->heading_deg, truth(now).h)) < 0.5 && std::abs(s->speed - 10) < 0.05);
        assert(s->sigma < 2);
        // 60 s without fixes: within a few metres
        for(auto i = 3991; i <= 4590; i += 1) {
            const auto t = i * 0.1;
            ekf.push(t, rate(t) / 1.03 - 0.25, 36 * 1.08);
        }
        const auto g = ekf.at(459.0);
        assert(g && geo::distance_m(ekf.to_latlon(g->e, g->n), at_ll(truth(459))) < 5 && g->sigma > s->sigma);
        // at rest the yaw noise neither turns nor moves it
        ekf.push(459.1, -0.244, 0);
        ekf.push(459.2, -0.244, 0);
        const auto r0 = *ekf.at(459.2);
        ekf.push(459.3, 0.244, 0);
        const auto r1 = *ekf.at(459.3);
        assert(r1.e == r0.e && r1.n == r0.n && r1.heading_deg == r0.heading_deg);
        // the RCN stopped: unknown, then a restart that keeps the estimates
        assert(!ekf.at(460.0));
        ekf.push(470, 0, 36);
        assert(!ekf.fixed && std::abs(ekf.scale - 1 / 1.08) < 0.003 && std::abs(ekf.gain - 1.03) < 0.01);
    }

    // PoseEkf after an outage: straight north at 20 m/s with the filter's own constants, fixes at 10 Hz,
    // none from 30 s to 38 s, then `east(t)` metres east of the car (2026-12-06 log 25: 88 m off, walking back)
    {
        const auto drive = [](const auto east, auto check) {
            auto       ekf   = PoseEkf();
            const auto o     = LatLon{33.9, 132.76};
            const auto at_ll = [&](const double e, const double n) {
                return LatLon{o.lat + n / geo::earth_radius_m * geo::rad2deg, o.lon + e / (geo::earth_radius_m * std::cos(o.lat * geo::deg2rad)) * geo::rad2deg};
            };
            auto next_fix = 1.0;
            for(auto i = 0; i <= 600; i += 1) {
                const auto t = i * 0.1;
                ekf.push(t, PoseEkf::bias0_dps / PoseEkf::gain0, 20 / PoseEkf::scale0 * 3.6);
                if(t >= next_fix + 0.1 - 1e-9) {
                    const auto tf = next_fix;
                    const auto tp = tf - ekf.tune.lag_pos_s;
                    if(tf < 30 || tf >= 38) {
                        ekf.observe({tf, at_ll(tf >= 38 ? east(tf) : 0, 20 * tp), 1.6, 20, 0});
                    }
                    next_fix += 0.1;
                }
                if(t >= 38) {
                    const auto s = *ekf.at(t);
                    check(t, ekf.to_latlon(s.e, s.n), at_ll(0, 20 * t));
                }
            }
        };
        // the fix walks back at 7 m/s: the filter stays near the car (it takes the fix once inside the gate,
        // ~13 m off here)
        drive([](const double t) { return std::max(0.0, 80 - 7 * (t - 38)); }, [](const double, const LatLon p, const LatLon car) { assert(geo::distance_m(p, car) < 15); });
        // the fix holds 40 m off (the dead reckoning was wrong): taken within 2 s
        drive([](const double) { return 40.0; }, [](const double t, const LatLon p, const LatLon car) {
            if(t >= 40) {
                assert(std::abs(geo::distance_m(p, car) - 40) < 3);
            } });
    }
    return 0;
}
