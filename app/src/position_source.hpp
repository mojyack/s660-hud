#pragma once
#include "nav_types.hpp"

// Source of own-vehicle position. β1 uses DummyGnss; later this is implemented by
// a UART NMEA driver and an EKF fusing it with the car's RCN data. The app only
// ever sees the Fix returned by sample().
class PositionSource {
  public:
    // return the best estimate of position at simulation time `sim_time`.
    virtual auto sample(double sim_time) -> Fix = 0;

    virtual ~PositionSource() = default;
};
