#pragma once
#include <optional>
#include <string>

#include "colors.hpp"
#include "line-icons.hpp"
#include "render/renderer.hpp"
#include "render/text.hpp"

// A short notification over any screen (arrival, the song that started, ...):
// an icon (or a picture), a title and a sub line, and a gauge showing the time until it goes.
// One at a time; a new one replaces the current one. Timed on real time.
struct Toast {
    std::string title;
    std::string sub;
    LineIcon    icon     = LineIcon::check;
    Color       accent   = colors::green;
    double      duration = 6; // seconds
    GLuint      image    = 0; // a picture instead of the icon (the music cover; set while shown)
};

struct Toasts {
    std::optional<Toast>  cur;
    double                now      = 0; // real seconds, advanced by the app every frame
    double                shown_at = 0;
    static constexpr auto in_s     = 0.35; // entry motion (s)
    static constexpr auto out_s    = 0.3;  // exit motion, within the duration
    GeomBatch             batch;

    double image_at = 0; // when the current toast got its picture (it fades in)

    auto show(Toast t) -> void;
    // the picture of the current toast (0: none); a new one fades in
    auto set_image(GLuint tex) -> void;
    // remaining fraction 1..0, or nullopt when none is shown
    auto remaining() -> std::optional<float>;
    auto draw(const Renderer& r, TextCache& text) -> void;
};
