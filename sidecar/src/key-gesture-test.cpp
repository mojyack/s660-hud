// checks the Z / X / C gesture detector (docs/keyboard-control.md)
#include <cassert>

#include "key-gesture.hpp"

auto main() -> int {
    using G         = KeyGesture;
    using D         = KeyGestureDetector;
    const auto none = std::optional<G>();
    // tap: comes double_s after the release
    {
        auto d = D();
        assert(d.press(0) == none);
        assert(d.update(0.1) == none);
        d.release(0.1);
        assert(d.update(0.39) == none);
        assert(d.update(0.41) == G::tap);
        assert(d.update(1) == none);
    }
    // double: on the second press; holding it long is still only the double
    {
        auto d = D();
        d.press(0);
        d.release(0.1);
        assert(d.update(0.2) == none);
        assert(d.press(0.3) == G::double_tap);
        assert(d.update(2) == none);
        d.release(2);
        assert(d.update(3) == none);
    }
    // hold: while held; no tap after the release
    {
        auto d = D();
        d.press(0);
        assert(d.update(0.49) == none);
        assert(d.update(0.5) == G::hold);
        assert(d.update(0.6) == none);
        d.release(1);
        assert(d.update(2) == none);
    }
    // a press after the double window: two taps
    {
        auto d = D();
        d.press(0);
        d.release(0.1);
        assert(d.update(0.45) == G::tap);
        assert(d.press(0.5) == none);
        d.release(0.6);
        assert(d.update(0.95) == G::tap);
    }
    // one detector per key: Z held while X taps
    {
        auto z = D(), x = D();
        z.press(0);
        x.press(0.1);
        x.release(0.2);
        assert(z.update(0.55) == G::hold && x.update(0.55) == G::tap);
    }
    return 0;
}
