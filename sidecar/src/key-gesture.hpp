#pragma once
#include <optional>

// the key control (docs/keyboard-control.md): 3 buttons x 3 gestures
enum class KeyButton {
    left,
    center,
    right,
};
enum class KeyGesture {
    tap,
    double_tap,
    hold,
};

// One key's press / release -> tap / double tap / hold, as the Free3 does it
// itself (the dev keyboard's Z / X / C simulate it). Times are real seconds.
//   hold:   still down hold_s after the press (fires while held)
//   double: a second press within double_s of the release (fires on that press)
//   tap:    no second press within double_s of the release (so it comes double_s late)
// After a hold or a double, nothing until the key is released.
struct KeyGestureDetector {
    // knobs: match them to the Free3 once it arrives
    static constexpr auto hold_s   = 0.5;
    static constexpr auto double_s = 0.15;

    enum class State {
        idle,
        down,     // first press, held < hold_s
        released, // waiting double_s for a second press
        spent,    // a gesture fired, waiting for the release
    };
    State  state = State::idle;
    double at    = 0; // when down / released started

    auto press(const double now) -> std::optional<KeyGesture> {
        if(state == State::idle) {
            state = State::down;
            at    = now;
        } else if(state == State::released) {
            state = State::spent;
            return KeyGesture::double_tap;
        }
        return std::nullopt;
    }

    auto release(const double now) -> void {
        if(state == State::down) {
            state = State::released;
            at    = now;
        } else if(state == State::spent) {
            state = State::idle;
        }
    }

    // call every frame
    auto update(const double now) -> std::optional<KeyGesture> {
        if(state == State::down && now - at >= hold_s) {
            state = State::spent;
            return KeyGesture::hold;
        }
        if(state == State::released && now - at >= double_s) {
            state = State::idle;
            return KeyGesture::tap;
        }
        return std::nullopt;
    }
};
