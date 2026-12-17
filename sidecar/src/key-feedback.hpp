#pragma once
#include <array>
#include <optional>
#include <string>

#include "core/anim.hpp"
#include "core/colors.hpp"
#include "core/render/renderer.hpp"
#include "core/render/text.hpp"
#include "core/toast.hpp"
#include "key-gesture.hpp"

// What a key of the key control did, on the HU (docs/keyboard-control.md "Feedback"):
// a pill at the bottom center (icon + text; only on the screen the action
// belongs to, else the app shows a toast), or a gauge at the right edge (map
// zoom, music level). One shown at a time; a new one replaces the other (one
// slides out, the other in). Before them, the press mark: a key was pressed
// and its gesture is not decided yet. Timed on real time.
struct KeyFeedback {
    using Icon = LineIcon;

    static constexpr auto hold_s  = 1.2;  // shown for this long after the last press
    static constexpr auto shake_s = 0.35; // a no-op shakes the widget
    // the press mark
    static constexpr auto mark_linger_s = 0.3;  // kept after the gesture
    static constexpr auto mark_in_s     = 0.06; // fade in
    static constexpr auto mark_out_s    = 0.14; // fade out

    double    now = 0; // real seconds, advanced by the app every frame
    GeomBatch batch;

    auto pill(std::string text, Icon icon, Color accent) -> void; // Icon::alert: a no-op
    auto zoom(int step, bool noop) -> void;                       // step -2..2
    auto volume(int level, bool noop) -> void;
    auto update(double real_dt) -> void;
    auto draw(const Renderer& r, TextCache& text) -> void;
    // the press mark: the keys' presses and releases, and the gestures they made
    auto key_press(KeyButton b) -> void;
    auto key_release(KeyButton b) -> void;
    auto key_gesture(KeyButton b, KeyGesture g) -> void;

  private:
    enum Kind {
        pill_k,
        zoom_k,
        volume_k,
        kinds,
    };
    struct Slot {
        Anim        vis      = {0, 0.25f};
        double      last     = -1e9; // the last press
        double      noop_at  = -1e9;
        bool        noop     = false;
        float       value    = 0; // eased value: zoom step / level
        float       target   = 0;
        bool        snap     = true; // first value after hidden: no easing from the old one
        double      swap_at  = -1e9; // pill: the text changed (crossfade)
        Icon        icon     = Icon::check;
        Icon        old_icon = Icon::check;
        Color       accent = colors::green, old_accent = colors::green;
        std::string text, old_text;
    };
    std::array<Slot, kinds> slots;
    Kind                    cur = pill_k;
    struct Key {
        bool   down    = false;
        bool   pending = false; // pressed, no gesture yet
        double down_at = -1e9;
    };
    std::array<Key, 3>        keys;
    std::optional<KeyGesture> mark_gesture; // the gesture shown, once made
    double                    mark_gesture_at = -1e9;
    double                    mark_at         = -1e9; // the first press of the gesture shown
    Anim                      mark_vis        = {0, float(mark_in_s)};

    auto press(Kind k, bool noop) -> Slot&;
    auto shake(const Slot& s) const -> float;
    auto draw_pill(const Renderer& r, TextCache& text, const Slot& s) -> void;
    auto draw_zoom(const Renderer& r, TextCache& text, const Slot& s) -> void;
    auto draw_volume(const Renderer& r, TextCache& text, const Slot& s) -> void;
    auto draw_mark(const Renderer& r) -> void;
};
