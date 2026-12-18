#pragma once
#include <array>
#include <optional>
#include <utility>

// the key control (docs/keyboard-control.md): 3 buttons x tap / hold, and the center + right chord
enum class KeyButton {
    left,
    center,
    right,
};
enum class KeyGesture {
    tap,
    hold,
    chord, // center + right; its button is center
};
struct KeyEvent {
    KeyButton  button;
    KeyGesture gesture;

    auto operator==(const KeyEvent&) const -> bool = default;
};

// The three keys' presses / releases -> gestures (the keyboard sends presses
// and releases only). Times are real seconds.
//   tap:   released before hold_s (fires on the release)
//   hold:  still down hold_s after the press (fires while held)
//   chord: center and right both pressed, the second within chord_s of the
//          first (fires on the second press); a later second press is that
//          key's own tap / hold
// After a hold or a chord, nothing from those keys until they are released.
struct KeyGestureDetector {
    // knobs
    static constexpr auto hold_s  = 0.5;
    static constexpr auto chord_s = 0.1;

    enum class State {
        idle,
        down,  // pressed, held < hold_s
        spent, // a gesture fired, waiting for the release
    };
    struct Key {
        State  state = State::idle;
        double at    = 0; // the press
    };
    std::array<Key, 3> keys;

    auto press(const KeyButton b, const double now) -> std::optional<KeyEvent> {
        auto& k = keys[size_t(b)];
        if(k.state != State::idle) {
            return std::nullopt;
        }
        if(b != KeyButton::left) {
            auto& o = keys[size_t(b == KeyButton::center ? KeyButton::right : KeyButton::center)];
            if(o.state == State::down && now - o.at <= chord_s) {
                k.state = o.state = State::spent;
                return KeyEvent{KeyButton::center, KeyGesture::chord};
            }
        }
        k = {State::down, now};
        return std::nullopt;
    }

    auto release(const KeyButton b, const double /*now*/) -> std::optional<KeyEvent> {
        auto&      k   = keys[size_t(b)];
        const auto was = std::exchange(k.state, State::idle);
        return was == State::down ? std::optional(KeyEvent{b, KeyGesture::tap}) : std::nullopt;
    }

    // call every frame
    auto update(const double now) -> std::optional<KeyEvent> {
        for(auto i = 0uz; i < keys.size(); i += 1) {
            if(auto& k = keys[i]; k.state == State::down && now - k.at >= hold_s) {
                k.state = State::spent;
                return KeyEvent{KeyButton(i), KeyGesture::hold};
            }
        }
        return std::nullopt;
    }
};
