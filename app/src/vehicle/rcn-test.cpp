// decodes a real RCN (2026-11-22, 31 km/h in 3rd) and checks it against proto/rcn.py
#include <cassert>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "rcn.hpp"

auto main() -> int {
    constexpr auto hex = std::string_view(
        "3030303030303030303239393639391800030000fc1d413e0830005700b81200421e1e1e1e60c21f00ef432ae78491caf801004191c20b43"
        "9142cd0d415100418d412e0c4200000000000000000000000000000000000000000000000a0080570041ca0187020041610700419c0041cf"
        "004102000000000b030000000000000000000000000000000000000000000000");
    auto p = std::vector<uint8_t>();
    for(auto i = size_t(0); i < hex.size(); i += 2) {
        p.push_back(uint8_t(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
    }
    assert(p.size() == rcn_size);
    const auto r  = decode_rcn(std::span<const uint8_t, rcn_size>(p.data(), rcn_size));
    const auto eq = [](const std::optional<double> v, const double want) { return v && std::abs(*v - want) < 1e-6; };
    assert(r.accel == 24 && r.rpm == 2110 && r.speed == 31);
    assert(r.intake_temp == 48 && r.water_temp == 87);
    assert(eq(r.boost_mmhg, 767.6) && eq(r.atm_mmhg, 770.705) && eq(r.brake_kpa, 47.92));
    assert(eq(r.lat_g, 0.239) && eq(r.torque, 50.4) && eq(r.voltage, 14.1));
    assert(eq(r.speed_meter, 31.18) && eq(r.fuel_now, 8.7));
    assert(r.binary == 0 && !r.select());
    assert(eq(r.boost_kpa(), (767.6 - 770.705) * 0.133322));
    // a field of all 0xFF is "not provided"
    std::fill_n(p.begin() + 23, 2, 0xff);
    assert(!decode_rcn(std::span<const uint8_t, rcn_size>(p.data(), rcn_size)).rpm);
    return 0;
}
