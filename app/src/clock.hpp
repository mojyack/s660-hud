#pragma once
#include <array>

// Simulation clock. DummyGnss and RouteTracker run on this, not on wall time,
// so the whole drive can be fast-forwarded (F) / paused (P), and in headless
// mode advanced by a fixed step per frame independently of real time.
class SimClock {
  private:
    static constexpr auto speeds = std::array{1.0, 4.0, 16.0};

    double sim_time   = 0.0; // seconds since start of simulation
    int    speed_idx  = 0;
    bool   paused     = false;

  public:
    // advance by `real_dt` seconds of wall time (real-time / windowed mode)
    auto advance_realtime(const double real_dt) -> void {
        if(!paused) {
            sim_time += real_dt * speeds[speed_idx];
        }
    }

    // advance by one fixed frame of `1/fps` sim-seconds, scaled by fast-forward
    // (headless mode: decoupled from wall time)
    auto advance_fixed(const double fps) -> void {
        if(!paused && fps > 0) {
            sim_time += speeds[speed_idx] / fps;
        }
    }

    auto now() const -> double {
        return sim_time;
    }

    auto cycle_speed() -> double {
        speed_idx = (speed_idx + 1) % int(speeds.size());
        return speeds[speed_idx];
    }

    auto speed() const -> double {
        return speeds[speed_idx];
    }

    auto toggle_pause() -> bool {
        paused = !paused;
        return paused;
    }

    auto is_paused() const -> bool {
        return paused;
    }
};
