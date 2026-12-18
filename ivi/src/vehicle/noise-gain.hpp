#pragma once
#include <algorithm>
#include <cmath>

#include "../../../ftavn/src/protocol/rcn.hpp"
#include "../core/anim.hpp"

// The output level follows the cabin noise: road noise grows with the speed,
// engine noise with the rpm. Both nav and music get the same boost (their
// ratio is the music level, Player::level). The boost is never more than
// `headroom`, and at rest the output sits that far below full scale, so a
// boost never clips; the car's master volume sets the actual loudness.
//   boost dB = road x speed / 100 km/h + engine x (rpm - idle) / 1000 rpm
struct NoiseGain {
    static constexpr auto headroom = 12.f;  // dB, the largest boost
    static constexpr auto idle_rpm = 850.f; // docs/protocol-spec.md (RCN engine_speed)
    static constexpr auto tau_up   = 0.5;   // s, a louder car: follow soon
    static constexpr auto tau_down = 2.0;   // s, quieter: slowly (short rpm drops between shifts don't pump)
    static constexpr auto stale    = 3.0;   // s without RCN: no car data, the boost goes away

    float road   = 0; // dB at 100 km/h (settings.json noise.road)
    float engine = 0; // dB per 1000 rpm above idle (noise.engine)

    float  speed = 0, rpm = 0; // the latest RCN
    double age   = stale;      // s since it came
    float  boost = 0;          // dB, eased

    auto push(const ftavn::Rcn& r) -> void {
        if(r.speed) {
            speed = float(*r.speed);
        }
        if(r.engine_speed) {
            rpm = float(*r.engine_speed);
        }
        age = 0;
    }

    auto target() const -> float {
        if(age >= stale) {
            return 0;
        }
        const auto db = road * speed / 100 + engine * std::max(0.f, rpm - idle_rpm) / 1000;
        return std::clamp(db, 0.f, headroom);
    }

    // real time; the linear gain of the whole output (Sound::master)
    auto update(const double dt) -> float {
        age += dt;
        const auto t = target();
        boost        = approach(boost, t, dt, t > boost ? tau_up : tau_down);
        return std::pow(10.f, (boost - headroom) / 20);
    }
};
