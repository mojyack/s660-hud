// checks the key control's gesture detector (docs/keyboard-control.md)
#include <cassert>

#include "key-gesture.hpp"

auto main() -> int {
    using B         = KeyButton;
    using G         = KeyGesture;
    using E         = KeyEvent;
    using D         = KeyGestureDetector;
    const auto none = std::optional<E>();
    // times from the knobs, so retuning them keeps the test (e = a margin well under both)
    constexpr auto hs = D::hold_s, cs = D::chord_s, e = 0.01;
    static_assert(cs > 4 * e && hs > cs + 0.2);
    // tap: on the release
    {
        auto d = D();
        assert(d.press(B::center, 0) == none);
        assert(d.update(0.1) == none);
        assert(d.release(B::center, 0.1) == (E{B::center, G::tap}));
        assert(d.update(1) == none);
    }
    // quick taps: one each
    {
        auto d = D();
        for(auto i = 0; i < 4; i += 1) {
            const auto t = i * 0.1;
            assert(d.press(B::right, t) == none);
            assert(d.release(B::right, t + 0.05) == (E{B::right, G::tap}));
        }
    }
    // hold: while held; no tap after the release
    {
        auto d = D();
        d.press(B::left, 0);
        assert(d.update(hs - e) == none);
        assert(d.update(hs) == (E{B::left, G::hold}));
        assert(d.update(hs + 0.1) == none);
        assert(d.release(B::left, hs + 0.5) == none);
        assert(d.update(hs + 1.5) == none);
    }
    // chord: either order, on the second press; then nothing until both are up
    for(const auto& [first, second] : {std::pair{B::center, B::right}, std::pair{B::right, B::center}}) {
        auto d = D();
        assert(d.press(first, 0) == none);
        assert(d.press(second, cs - e) == (E{B::center, G::chord}));
        assert(d.update(hs + 1) == none);
        assert(d.release(first, hs + 1) == none);
        assert(d.release(second, hs + 1.1) == none);
        assert(d.press(first, 2) == none); // a new gesture
        assert(d.release(first, 2.1) == (E{first, G::tap}));
    }
    // the second press after chord_s: no chord, each key its own
    {
        auto d = D();
        d.press(B::center, 0);
        assert(d.press(B::right, cs + e) == none);
        assert(d.release(B::right, cs + 0.1) == (E{B::right, G::tap}));
        assert(d.update(hs) == (E{B::center, G::hold}));
    }
    // the first released before the second press: two taps
    {
        auto d = D();
        d.press(B::center, 0);
        assert(d.release(B::center, cs / 2) == (E{B::center, G::tap}));
        assert(d.press(B::right, cs - e) == none);
        assert(d.release(B::right, 0.2) == (E{B::right, G::tap}));
    }
    // left makes no chord
    for(const auto other : {B::center, B::right}) {
        auto d = D();
        d.press(B::left, 0);
        assert(d.press(other, e) == none);
        assert(d.release(other, 0.1) == (E{other, G::tap}));
        assert(d.release(B::left, 0.1) == (E{B::left, G::tap}));
    }
    // a key held while another taps
    {
        auto d = D();
        d.press(B::left, 0);
        d.press(B::right, 0.2);
        assert(d.release(B::right, 0.3) == (E{B::right, G::tap}));
        assert(d.update(hs) == (E{B::left, G::hold}));
    }
    return 0;
}
