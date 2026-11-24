#pragma once
#include <cstdint>
#include <optional>
#include <span>

// RCN (走行データ, 144 bytes, every 100 ms): the fields the app uses,
// decoded as docs/protocol-spec.md §7 (port of proto/rcn.py). A field whose
// bytes are all 0xFF (not provided) is nullopt.
struct Rcn {
    std::optional<int>    accel;      // accel pedal %
    std::optional<double> boost_mmhg; // intake manifold absolute pressure, mmHg
    std::optional<int>    rpm;
    std::optional<int>    intake_temp; // °C
    std::optional<int>    water_temp;  // °C
    std::optional<double> brake_kpa;   // brake fluid pressure (estimated unit)
    std::optional<double> long_g;      // m/s², weak; the HUD derives its own from the speed
    std::optional<int>    speed;       // km/h (integer, true speed)
    std::optional<double> lat_g;       // m/s², + = right turn
    std::optional<double> torque;      // Nm (ECU estimate)
    std::optional<double> atm_mmhg;    // atmospheric pressure, mmHg
    std::optional<double> voltage;     // V
    std::optional<double> speed_meter; // km/h as the meter shows it (decimal)
    std::optional<double> fuel_now;    // instant km/L (204.6 = fuel cut / stopped)
    std::optional<int>    binary;      // bit1/2 turn signals, bit5 Select

    auto select() const -> bool {
        return binary && (*binary & 0x20) != 0;
    }
    // gauge boost, kPa
    auto boost_kpa() const -> std::optional<double> {
        if(!boost_mmhg || !atm_mmhg) {
            return std::nullopt;
        }
        return (*boost_mmhg - *atm_mmhg) * 0.133322;
    }
};

constexpr auto rcn_size = 144;

auto decode_rcn(std::span<const uint8_t, rcn_size> p) -> Rcn;
