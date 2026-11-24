#pragma once
#include <optional>
#include <string>

#include <nlohmann/json_fwd.hpp>

#include "bytes.hpp"

// RCN (走行データ通知, 144 bytes, every 100 ms), docs/protocol-spec.md §7.
// All fields, named as proto/rcn.py (also the JSON keys). A field whose bytes
// are all 0xFF (not provided) is nullopt. Values are not range-checked.
namespace ftavn {
constexpr auto rcn_size = 144;

// X(member, json key, offset, size, decoding)
#define FTAVN_RCN_FIELDS(X)                                                      \
    X(time_stamp, "time_stamp", 0, 15, ascii)                                    \
    X(accel_pedal_position, "accel_pedal_position", 15, 1, u)                    \
    X(shift_stage, "shift_stage", 16, 1, u)                                      \
    X(steering_angle, "steering_angle", 17, 3, s_int)                            \
    X(boost_pressure, "boost_pressure", 20, 3, s_dec)                            \
    X(engine_speed, "engine_speed", 23, 2, u)                                    \
    X(engine_intake_temperature, "engine_intake_temperature", 25, 2, s_int)      \
    X(engine_water_temperature, "engine_water_temperature", 27, 2, s_int)        \
    X(brake_pressure, "brake_pressure", 29, 4, s_dec)                            \
    X(wheel_speed_fr, "wheel_speed_fr", 33, 1, u)                                \
    X(wheel_speed_fl, "wheel_speed_fl", 34, 1, u)                                \
    X(wheel_speed_rr, "wheel_speed_rr", 35, 1, u)                                \
    X(wheel_speed_rl, "wheel_speed_rl", 36, 1, u)                                \
    X(vertical_gravity, "vertical_gravity", 37, 2, s_dec)                        \
    X(speed, "speed", 39, 2, u)                                                  \
    X(horizontal_gravity, "horizontal_gravity", 41, 2, s_dec)                    \
    X(yaw_rate, "yaw_rate", 43, 5, s_dec)                                        \
    X(engine_shaft_torque, "engine_shaft_torque", 48, 4, s_dec)                  \
    X(atmospheric_pressure, "atmospheric_pressure", 52, 4, s_dec)                \
    X(odometer, "odometer", 56, 2, s_dec)                                        \
    X(fuel_consumption, "fuel_consumption", 58, 3, s_dec)                        \
    X(outside_temperature, "outside_temperature", 61, 3, s_dec)                  \
    X(b_voltage, "b_voltage", 64, 2, s_dec)                                      \
    X(speed_meter, "speed_meter", 66, 3, s_dec)                                  \
    X(engine_rotational_speed_meter, "engine_rotational_speed_meter", 69, 3, u)  \
    X(vin, "vin", 72, 20, ascii)                                                 \
    X(steering_angle_angular_velocity, "steering_angle_angular_velocity", 92, 3, \
      s_int)                                                                     \
    X(moment_fuel_consumption, "moment_fuel_consumption", 95, 3, s_dec)          \
    X(travelable_distance, "travelable_distance", 98, 2, u)                      \
    X(trip_a, "trip_a", 100, 4, s_dec)                                           \
    X(trip_b, "trip_b", 104, 4, s_dec)                                           \
    X(average_fuel_consumption_a, "average_fuel_consumption_a", 108, 3, s_dec)   \
    X(average_fuel_consumption_b, "average_fuel_consumption_b", 111, 3, s_dec)   \
    X(hl_switch, "hl_switch", 114, 1, u)                                         \
    X(cvt_shift, "cvt_shift", 115, 2, u)                                         \
    X(binary_information, "binary_information", 117, 2, u)                       \
    X(fuel_remaining, "fuelRemaining", 119, 1, u)                                \
    X(calc_condition, "calcCondition", 120, 1, u)

namespace rcn_impl {
using ascii = std::string;
using u     = int;
using s_int = int;
using s_dec = double;
} // namespace rcn_impl

struct Rcn {
#define FTAVN_RCN_MEMBER(m, key, off, size, dec) std::optional<rcn_impl::dec> m;
    FTAVN_RCN_FIELDS(FTAVN_RCN_MEMBER)
#undef FTAVN_RCN_MEMBER
    Bytes reserved; // off 121, 23 bytes

    // binary_information bit1/bit2: turn signal lever left/right
    auto turn_left() const -> bool {
        return binary_information && (*binary_information & 0x02) != 0;
    }
    auto turn_right() const -> bool {
        return binary_information && (*binary_information & 0x04) != 0;
    }
    // binary_information bit5: the Select button
    auto select() const -> bool {
        return binary_information && (*binary_information & 0x20) != 0;
    }
    // gauge boost, kPa (boost_pressure is the absolute manifold pressure in mmHg)
    auto boost_kpa() const -> std::optional<double> {
        if(!boost_pressure || !atmospheric_pressure) {
            return std::nullopt;
        }
        return (*boost_pressure - *atmospheric_pressure) * 0.133322;
    }
};

// nullopt if the payload is not 144 bytes
auto decode_rcn(BytesRef payload) -> std::optional<Rcn>;
auto encode_rcn(const Rcn& r)
    -> Bytes; // missing fields as 0xFF (for the HU simulator)
auto rcn_to_json(const Rcn& r) -> nlohmann::json;
auto rcn_from_json(const nlohmann::json& j) -> Rcn;
} // namespace ftavn
