// the gear estimation rules of docs/hud.md
#include <cassert>

#include "gear-estimator.hpp"

auto main() -> int {
    using S = GearEstimator::State;
    auto e  = GearEstimator();
    assert(e.push(900, 0) == S::stopped && e.gear == 0);
    // pulling away in 1st: no gear until 3 steady matching samples
    assert(e.push(1500, 9) == S::unknown); // 166.7
    assert(e.push(1700, 10) == S::unknown);
    assert(e.push(1870, 11) == S::confirmed && e.gear == 1);
    // one odd sample keeps the gear, two make it unknown (clutch in)
    assert(e.push(1500, 14) == S::confirmed && e.gear == 1);
    assert(e.push(1300, 15) == S::unknown && e.gear == 1);
    // 2nd: 103 rpm per km/h
    assert(e.push(1545, 15) == S::unknown);
    assert(e.push(1650, 16) == S::unknown);
    assert(e.push(1750, 17) == S::confirmed && e.gear == 2);
    // a matching but unsteady ratio still keeps the confirmed gear
    assert(e.push(1900, 18) == S::confirmed && e.gear == 2); // 105.6
    // another gear: the 1st sample counts as noise, the 2nd makes it unknown, the 3rd confirms
    assert(e.push(1380, 20) == S::confirmed && e.gear == 2); // 69 = 3rd
    assert(e.push(1450, 21) == S::unknown && e.gear == 2);
    assert(e.push(1520, 22) == S::confirmed && e.gear == 3);
    // stopping resets
    assert(e.push(800, 3) == S::stopped && e.gear == 0);
    return 0;
}
