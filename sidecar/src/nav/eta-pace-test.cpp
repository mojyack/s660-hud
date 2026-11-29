// EtaPace on synthetic drives. Run: meson test -C build eta-pace
#include <cmath>
#include <cstdio>

#include "eta-pace.hpp"

namespace {
auto failures = 0;

auto check(const bool ok, const char* what) -> void {
    if(!ok) {
        std::printf("FAIL: %s\n", what);
        failures += 1;
    }
}

struct Drive {
    EtaPace pace;
    double  t    = 0;
    double  plan = 0;

    // drive for `secs` at `rate` planned seconds per real second (10 Hz)
    auto run(const double secs, const double rate, const double speed = 10) -> void {
        for(auto i = 0; i < int(secs * 10); i += 1) {
            t += 0.1;
            plan += 0.1 * rate;
            pace.update(t, speed, plan, true);
        }
    }
};

auto near(const std::optional<double> k, const double v) -> bool {
    return k && std::abs(*k - v) < 0.02;
}
} // namespace

auto main() -> int {
    // measuring until 60 planned seconds are in the window
    {
        auto d = Drive();
        d.run(80, 0.5);
        check(!d.pace.factor(), "!d.pace.factor()");
        d.run(50, 0.5);
        // 130 s moving over 65 planned, leaning to 1 by 60 planned seconds
        check(near(d.pace.factor(), 190.0 / 125.0), "near(d.pace.factor(), 190.0 / 125.0)");
    }
    // stops are not counted
    {
        auto d = Drive();
        d.run(100, 1.0);
        d.run(300, 0.0, 0.0);
        check(near(d.pace.factor(), 1.0), "near(d.pace.factor(), 1.0)");
    }
    // only the last 600 s of moving time
    {
        auto d = Drive();
        d.run(600, 0.5);
        check(near(d.pace.factor(), 660.0 / 360.0), "near(d.pace.factor(), 660.0 / 360.0)");
        d.run(700, 1.0);
        check(near(d.pace.factor(), 1.0), "near(d.pace.factor(), 1.0)");
    }
    // a new route: the plan restarts at 0 without a jump
    {
        auto d = Drive();
        d.run(100, 1.0);
        d.pace.rebase();
        d.plan = 0;
        d.run(100, 1.0);
        check(near(d.pace.factor(), 1.0), "near(d.pace.factor(), 1.0)");
    }
    // a jump along the route and a long gap are ignored
    {
        auto d = Drive();
        d.run(100, 1.0);
        d.plan += 500;
        d.run(10, 1.0);
        d.t += 60;
        d.run(10, 1.0);
        check(near(d.pace.factor(), 1.0), "near(d.pace.factor(), 1.0)");
    }
    // off the route: nothing counted
    {
        auto d = Drive();
        d.run(100, 1.0);
        for(auto i = 0; i < 1000; i += 1) {
            d.t += 0.1;
            d.pace.update(d.t, 10, d.plan, false);
        }
        d.run(10, 1.0);
        check(near(d.pace.factor(), 1.0), "near(d.pace.factor(), 1.0)");
    }
    // reset: measuring again
    {
        auto d = Drive();
        d.run(100, 1.0);
        d.pace.reset();
        d.run(30, 1.0);
        check(!d.pace.factor(), "!d.pace.factor()");
    }
    return failures == 0 ? 0 : 1;
}
