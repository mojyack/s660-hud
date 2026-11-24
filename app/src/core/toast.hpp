#pragma once
#include <optional>
#include <string>

#include "colors.hpp"
#include "render/renderer.hpp"
#include "render/text.hpp"

// A short notification over any screen (arrival, the song that started, ...):
// an icon, a title and a sub line, and a gauge showing the time until it goes.
// One at a time; a new one replaces the current one. Timed on real time.
struct Toast {
    enum class Icon {
        check, // arrival / done
        note,  // music
    };

    std::string title;
    std::string sub;
    Icon        icon     = Icon::check;
    Color       accent   = colors::green;
    double      duration = 6; // seconds
};

struct Toasts {
    std::optional<Toast>  cur;
    double                now      = 0; // real seconds, advanced by the app every frame
    double                shown_at = 0;
    static constexpr auto in_s     = 0.35; // entry motion (s)
    static constexpr auto out_s    = 0.3;  // exit motion, within the duration
    GeomBatch             batch;

    auto show(Toast t) -> void;
    // remaining fraction 1..0, or nullopt when none is shown
    auto remaining() -> std::optional<float>;
    auto draw(const Renderer& r, TextCache& text, int w, int h) -> void;
};
