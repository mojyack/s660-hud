// parse_nmea(): checksum, coordinates, units; DeadReckoning (meson test 'nmea-gnss')
#include <cassert>
#include <cmath>

#include "dead-reckoning.hpp"
#include "nmea-gnss.hpp"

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

    // DeadReckoning: a steady right turn of 10 deg/s (the yaw reads the bias low) at
    // 36 km/h on the meter, the course 0.6 s behind it, once a second
    {
        using Dr          = DeadReckoning;
        auto       dr     = Dr();
        const auto true_h = [](const double t) { return 30 + 10 * t; };
        const auto kmh    = 36 / Dr::speed_scale; // 10 m/s
        assert(!dr.heading(0));
        for(auto i = 0; i <= 50; i += 1) {
            const auto t = i * 0.1;
            dr.push(t, 10 + Dr::bias_dps, kmh);
            if(i % 10 == 0 && i > 0) {
                dr.anchor(t);
                dr.correct(t, true_h(t - Dr::course_lag_s));
            }
            if(i >= 10) {
                assert(std::abs(geo::angle_diff_deg(*dr.heading(t), true_h(t))) < 0.01);
            }
        }
        assert(std::abs(dr.speed - 10) < 1e-9);
        assert(std::abs(geo::angle_diff_deg(*dr.heading(5.3), true_h(5.3))) < 0.01); // extrapolated
        assert(!dr.heading(5.6));                                                    // the RCN stopped
        // 0.3 s from the fix at 5.0 (heading 80 -> 83): 3 m along ~81.5 deg
        const auto d = dr.since(5.3);
        assert(d && std::abs(std::hypot(d->first, d->second) - 3) < 0.01 && std::abs(std::atan2(d->first, d->second) / geo::deg2rad - 81.5) < 0.1);
        // a course error: half of it per fix
        dr.push(5.1, 10 + Dr::bias_dps, kmh);
        dr.correct(5.1, true_h(5.1 - Dr::course_lag_s) + 4);
        assert(std::abs(geo::angle_diff_deg(*dr.heading(5.1), true_h(5.1) + 2)) < 0.01);
        // at rest the yaw noise neither turns nor moves it
        dr.push(5.2, -0.244, 0);
        dr.push(5.3, -0.244, 0);
        const auto h = *dr.heading(5.2);
        const auto a = *dr.since(5.2);
        dr.push(5.4, -0.244, 0);
        assert(*dr.heading(5.4) == h && dr.since(5.4)->first == a.first);
        // a gap: unknown until the next course
        dr.push(6.5, 0, kmh);
        assert(!dr.heading(6.5) && !dr.since(6.5));
    }
    return 0;
}
