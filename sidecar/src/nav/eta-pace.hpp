#pragma once
#include <algorithm>
#include <array>
#include <optional>

// Corrects the route's planned remaining time by the pace driven over the
// last minutes: k = time spent moving / planned time of the stretch covered
// meanwhile. Stopped time is left out (a long queue would otherwise blow k
// up); the stops already made still push the ETA clock back, the ones ahead
// are not predicted. Until the window holds enough planned time the ETA is
// unknown (the UI shows "計測中"). k leans to 1 (the plan) by prior_s of
// planned time in both terms, so a short slow start does not blow it up.
// The pace belongs to the driving, not to a route: kept across reroutes
// (rebase()), reset for a new destination.
// The constants come from two drives (2026-11-27 jammed, 11-29 free-flowing;
// var/eta-analysis/pace.py, docs/nav.md §7): tune them as drive logs come in.
struct EtaPace {
    static constexpr auto window_s   = 600.0;     // moving time the pace is measured over
    static constexpr auto min_plan_s = 60.0;      // planned time the window needs before an ETA is shown
    static constexpr auto prior_s    = 60.0;      // weight of k = 1, in planned seconds
    static constexpr auto moving_mps = 3.0 / 3.6; // slower than this counts as stopped
    static constexpr auto max_gap_s  = 5.0;       // a longer gap between updates is not counted
    static constexpr auto k_min = 0.25, k_max = 4.0;

    struct Bucket {
        double move = 0; // moving time (s)
        double plan = 0; // planned time of the distance covered (s)
    };
    static constexpr auto bucket_s = 1.0; // moving time per ring entry
    static constexpr auto buckets  = size_t(window_s / bucket_s);

    std::array<Bucket, buckets> ring;
    size_t                      head  = 0; // oldest entry
    size_t                      count = 0;
    Bucket                      cur; // being filled
    Bucket                      sum; // of the ring
    double                      last_time = 0;
    double                      last_plan = 0;
    bool                        have_last = false;

    auto reset() -> void {
        head = count = 0;
        cur = sum = Bucket{};
        have_last = false;
    }

    // a new route: its planned times start over, so the next update only
    // takes the reference point
    auto rebase() -> void {
        have_last = false;
    }

    // plan_done_s: planned time from the route start to the current position
    auto update(const double sim_time, const double speed_mps, const double plan_done_s, const bool on_route) -> void {
        const auto dt = sim_time - last_time;
        const auto dp = plan_done_s - last_plan;
        // a jump along the route (rejoined further ahead) is not driving
        const auto ok = have_last && on_route && dt >= 0 && dt <= max_gap_s && dp <= dt * 4 + 2;
        last_time     = sim_time;
        last_plan     = plan_done_s;
        have_last     = on_route;
        if(!ok) {
            return;
        }
        if(speed_mps >= moving_mps) {
            cur.move += dt;
        }
        cur.plan += dp;
        if(cur.move >= bucket_s) {
            push();
        }
    }

    // multiplier for the planned remaining time; nullopt while measuring
    auto factor() const -> std::optional<double> {
        const auto plan = sum.plan + cur.plan;
        if(plan < min_plan_s) {
            return std::nullopt;
        }
        return std::clamp((sum.move + cur.move + prior_s) / (plan + prior_s), k_min, k_max);
    }

    auto push() -> void {
        if(count == buckets) {
            sum.move -= ring[head].move;
            sum.plan -= ring[head].plan;
            ring[head] = cur;
            head       = (head + 1) % buckets;
        } else {
            ring[(head + count) % buckets] = cur;
            count += 1;
        }
        sum.move += cur.move;
        sum.plan += cur.plan;
        cur = Bucket{};
    }
};
