#pragma once
#include <array>
#include <cmath>

// The gear of the 6MT, estimated from rpm / (km/h) (docs/hud.md: the car does
// not send it). Feed every RCN sample (10 Hz).
// - the confirmed gear stays while the ratio still matches it
// - another gear is confirmed after 3 samples (0.3 s) in a row match it with a steady ratio
// - one odd sample is noise; two in a row = unknown (clutch in / neutral / shifting)
// - under 5 km/h (or engine off): stopped
struct GearEstimator {
    enum class State {
        stopped,
        confirmed,
        unknown, // `gear` = the last confirmed one
    };

    // rpm per km/h of each gear (6th: not measured, estimated)
    static constexpr auto ratios    = std::array{168.f, 103.f, 69.f, 51.f, 39.f, 31.f};
    static constexpr auto tolerance = 0.06f; // ratio within ±6 % of a gear
    static constexpr auto steady    = 0.03f; // sample-to-sample ratio change to call it steady

    State state = State::stopped;
    int   gear  = 0; // 1..6, 0 = none yet
    int   miss  = 0;
    // the last 3 samples' candidate gear and ratio
    std::array<int, 3>   cand  = {};
    std::array<float, 3> ratio = {};
    int                  n     = 0; // valid entries in cand / ratio

    static auto candidate(const float r) -> int {
        for(auto i = 0; i < int(ratios.size()); i += 1) {
            if(std::abs(r / ratios[i] - 1) < tolerance) {
                return i + 1;
            }
        }
        return 0;
    }

    auto push(const float rpm, const float kmh) -> State {
        if(kmh < 5 || rpm < 400) {
            state = State::stopped, gear = 0, miss = 0, n = 0;
            return state;
        }
        const auto r = rpm / kmh;
        const auto c = candidate(r);
        cand[0] = cand[1], cand[1] = cand[2], cand[2] = c;
        ratio[0] = ratio[1], ratio[1] = ratio[2], ratio[2] = r;
        n = std::min(n + 1, 3);

        const auto is_steady = n == 3 && cand[0] == c && cand[1] == c &&
                               std::abs(ratio[1] / ratio[0] - 1) < steady && std::abs(ratio[2] / ratio[1] - 1) < steady;
        if(c != 0 && c == gear) {
            miss  = 0;
            state = State::confirmed;
        } else if(c != 0 && is_steady) {
            gear  = c;
            miss  = 0;
            state = State::confirmed;
        } else {
            miss += 1;
            state = miss == 1 && gear != 0 ? State::confirmed : State::unknown;
        }
        return state;
    }
};
