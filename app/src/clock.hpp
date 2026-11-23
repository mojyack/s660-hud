#pragma once
#include <array>
#include <cmath>

// Simulation clock. DummyGnss and RouteTracker run on this, not on wall time,
// so the whole drive can be fast-forwarded (F) / paused (P), and in headless
// mode advanced by a fixed step per frame independently of real time.
class SimClock {
  private:
    static constexpr auto speeds = std::array{1.0, 4.0, 16.0};

    double sim_time   = 0.0; // seconds since start of simulation (frozen while paused)
    double sched_time = 0.0; // advances even while paused; drives --script dispatch
    int    speed_idx  = 0;
    bool   paused     = false;

  public:
    // advance by `real_dt` seconds of wall time (real-time / windowed mode)
    auto advance_realtime(const double real_dt) -> void {
        const auto step = real_dt * speeds[speed_idx];
        sched_time += step;
        if(!paused) {
            sim_time += step;
        }
    }

    // advance by one fixed frame of `1/fps` sim-seconds, scaled by fast-forward
    // (headless mode: decoupled from wall time)
    auto advance_fixed(const double fps) -> void {
        if(fps <= 0) {
            return;
        }
        const auto step = speeds[speed_idx] / fps;
        sched_time += step;
        if(!paused) {
            sim_time += step;
        }
    }

    auto now() const -> double {
        return sim_time;
    }

    // monotonic schedule time: keeps advancing while paused so scripted inputs
    // (including a resume after a scripted pause) are never stranded, and the
    // headless safety cap always terminates.
    auto sched() const -> double {
        return sched_time;
    }

    auto cycle_speed() -> double {
        speed_idx = (speed_idx + 1) % int(speeds.size());
        return speeds[speed_idx];
    }

    // pick the preset speed nearest to `mult` (used for the --speed option)
    auto set_speed(const double mult) -> double {
        auto best = 0;
        for(auto i = 1u; i < speeds.size(); i += 1) {
            if(std::abs(speeds[i] - mult) < std::abs(speeds[best] - mult)) {
                best = int(i);
            }
        }
        speed_idx = best;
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
