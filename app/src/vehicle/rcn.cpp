#include <algorithm>
#include <cmath>

#include "rcn.hpp"

namespace {
using Bytes = std::span<const uint8_t>;

auto missing(const Bytes b) -> bool {
    return std::all_of(b.begin(), b.end(), [](const uint8_t x) { return x == 0xff; });
}

// n bytes little-endian unsigned
auto u(const Bytes b) -> std::optional<int> {
    if(missing(b)) {
        return std::nullopt;
    }
    auto v = 0;
    for(auto i = int(b.size()) - 1; i >= 0; i -= 1) {
        v = v << 8 | b[i];
    }
    return v;
}

// first n-1 bytes LE = magnitude, last byte bit7 = sign
auto s_int(const Bytes b) -> std::optional<int> {
    if(missing(b)) {
        return std::nullopt;
    }
    const auto m = *u(b.first(b.size() - 1));
    return b.back() & 0x80 ? -m : m;
}

// first n-1 bytes LE = mantissa, last byte: bit7 sign, bit6 exponent sign, bit0-5 decimal exponent
auto s_dec(const Bytes b) -> std::optional<double> {
    if(missing(b)) {
        return std::nullopt;
    }
    const auto m    = double(*u(b.first(b.size() - 1)));
    const auto last = b.back();
    const auto e    = (last & 0x40 ? -1 : 1) * (last & 0x3f);
    return (last & 0x80 ? -m : m) * std::pow(10.0, e);
}
} // namespace

auto decode_rcn(const std::span<const uint8_t, rcn_size> p) -> Rcn {
    const auto f = [&](const size_t off, const size_t n) { return Bytes(p).subspan(off, n); };
    return Rcn{
        .accel       = u(f(15, 1)),
        .boost_mmhg  = s_dec(f(20, 3)),
        .rpm         = u(f(23, 2)),
        .intake_temp = s_int(f(25, 2)),
        .water_temp  = s_int(f(27, 2)),
        .brake_kpa   = s_dec(f(29, 4)),
        .long_g      = s_dec(f(37, 2)),
        .speed       = u(f(39, 2)),
        .lat_g       = s_dec(f(41, 2)),
        .torque      = s_dec(f(48, 4)),
        .atm_mmhg    = s_dec(f(52, 4)),
        .voltage     = s_dec(f(64, 2)),
        .speed_meter = s_dec(f(66, 3)),
        .fuel_now    = s_dec(f(95, 3)),
        .binary      = u(f(117, 2)),
    };
}
