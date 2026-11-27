// parse_nmea(): checksum, coordinates, units (meson test 'nmea-gnss')
#include <cassert>
#include <cmath>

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
    return 0;
}
