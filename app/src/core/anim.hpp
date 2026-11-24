#pragma once
#include <algorithm>
#include <cmath>
#include <utility>

// UI motion helpers (AGENTS.md "HU UI: animate every change"). Advance them
// by real frame time so fast-forward / pause don't change the motion.

inline auto ease_out(const float x) -> float {
    const auto y = 1 - std::clamp(x, 0.f, 1.f);
    return 1 - y * y * y;
}

// ease-out with a small overshoot (a drop that settles)
inline auto ease_out_back(const float x) -> float {
    constexpr auto c = 1.7f;
    const auto     y = std::clamp(x, 0.f, 1.f) - 1;
    return 1 + (c + 1) * y * y * y + c * y * y;
}

// a 0..1 progress that runs toward 1 (on) or 0 (off) in `dur` seconds. t is
// the linear position; value() eases out in both directions (fast start,
// gentle stop), from wherever it was when the direction last changed.
struct Anim {
    float t    = 0;
    float dur  = 0.25f;
    bool  on   = false; // direction of the run
    float t0   = 0;     // t when the run started
    float from = 0;     // value() when the run started

    auto step(const bool to_on, const double dt) -> float {
        if(to_on != on) {
            from = value();
            t0   = t;
            on   = to_on;
        }
        t = std::clamp(t + float(on ? dt : -dt) / dur, 0.f, 1.f);
        return value();
    }
    auto value() const -> float {
        const auto target = on ? 1.f : 0.f;
        const auto span   = std::abs(target - t0);
        if(span <= 0) {
            return t;
        }
        return from + (target - from) * ease_out(std::abs(t - t0) / span);
    }
    // jump to v (at rest)
    auto snap(const float v) -> void {
        t = t0 = from = v;
        on            = v >= 1;
    }
};

// content that crossfades when it changes. Text in the same place: draw
// `prev` at out() then `cur` at in() (one after the other, so two strings
// never overlap half-visible). Motion (a width, a pan) follows k.value().
template <class T>
struct Crossfade {
    T    prev = {};
    T    cur  = {};
    Anim k    = {1, 0.25f};

    auto out() const -> float {
        return 1 - ease_out(std::min(1.f, k.t * 2));
    }
    auto in() const -> float {
        return ease_out(std::max(0.f, k.t * 2 - 1));
    }

    // `changed`: v is different content from cur (else cur just follows v)
    auto update(const T& v, const bool changed, const double dt) -> void {
        if(changed) {
            std::swap(prev, cur); // reuses the buffers: no allocation per change
            k.snap(0);
        }
        cur = v;
        k.step(true, dt);
    }
    // show v at once, no fade
    auto reset(const T& v) -> void {
        cur = v;
        k.snap(1);
    }
};
