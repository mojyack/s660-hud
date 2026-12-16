// checks the key control's gesture detector (docs/keyboard-control.md)
#include <cassert>

#include "key-gesture.hpp"

auto main() -> int {
    using G         = KeyGesture;
    using D         = KeyGestureDetector;
    const auto none = std::optional<G>();
    // times from the knobs, so retuning them keeps the test (e = a margin well under both)
    constexpr auto hs = D::hold_s, ds = D::double_s, e = 0.01;
    static_assert(ds > 4 * e && hs + 0.05 > 0.2 + ds + e); // the last case: X's tap is out when Z holds
    // tap: comes double_s after the release
    {
        auto d = D();
        assert(d.press(0) == none);
        assert(d.update(0.1) == none);
        d.release(0.1);
        assert(d.update(0.1 + ds - e) == none);
        assert(d.update(0.1 + ds + e) == G::tap);
        assert(d.update(1) == none);
    }
    // double: on the second press; holding it long is still only the double
    {
        auto d = D();
        d.press(0);
        d.release(0.1);
        assert(d.update(0.1 + ds / 2) == none);
        assert(d.press(0.1 + ds - e) == G::double_tap);
        assert(d.update(2) == none);
        d.release(2);
        assert(d.update(3) == none);
    }
    // hold: while held; no tap after the release
    {
        auto d = D();
        d.press(0);
        assert(d.update(hs - e) == none);
        assert(d.update(hs) == G::hold);
        assert(d.update(hs + 0.1) == none);
        d.release(hs + 0.5);
        assert(d.update(hs + 1.5) == none);
    }
    // a press after the double window: two taps
    {
        auto       d  = D();
        const auto t2 = 0.1 + ds + 2 * e; // the second press
        d.press(0);
        d.release(0.1);
        assert(d.update(0.1 + ds + e) == G::tap);
        assert(d.press(t2) == none);
        d.release(t2 + 0.1);
        assert(d.update(t2 + 0.1 + ds + e) == G::tap);
    }
    // one detector per key: Z held while X taps
    {
        auto z = D(), x = D();
        z.press(0);
        x.press(0.1);
        x.release(0.2);
        assert(z.update(hs + 0.05) == G::hold && x.update(hs + 0.05) == G::tap);
    }
    return 0;
}
