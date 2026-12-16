#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "colors.hpp"
#include "line-icons.hpp"
#include "render/renderer.hpp"
#include "render/text.hpp"

// A short notification over any screen (arrival, the song that started, a shared place, ...):
// an icon (or a picture), a title and a sub line, and a gauge showing the time until it goes.
struct Toast {
    std::string title;
    std::string sub;
    LineIcon    icon     = LineIcon::check;
    Color       accent   = colors::green;
    double      duration = 6;     // seconds
    bool        slashed  = false; // the icon struck through (a gap cut around the slash): off, gone
    GLuint      image    = 0;     // a picture instead of the icon (the music cover; set while shown)
    int         key      = -1;    // the caller's tag (the music cover's album)
    // draws the icon instead of `icon` (the nav's maneuver arrow): queues into b
    // a mark about `size` px centred at (cx, cy); the toast flushes it with its opacity
    std::function<void(GeomBatch& b, float cx, float cy, float size)> paint;
};

// Toasts stack down the left edge: a new one goes below the others; when one
// goes, the ones below slide up. Timed on real time.
struct Toasts {
    struct Item {
        Toast    toast;
        uint64_t id       = 0;
        double   shown_at = 0;
        double   end_at   = 0; // gone at this time (the exit runs in the last out_s)
        double   image_at = 0; // when it got its picture (it fades in)
        float    y        = 0; // eased slot position
    };
    std::vector<Item>     items;
    double                now     = 0; // real seconds, advanced by the app every frame
    double                drawn   = 0; // `now` of the last draw (the slide's time step)
    uint64_t              next_id = 1;
    static constexpr auto in_s    = 0.35; // entry motion (s)
    static constexpr auto out_s   = 0.3;  // exit motion, within the duration
    static constexpr auto empty_s = 0.15; // the empty gauge stays this long before the exit
    static constexpr auto text_w  = 206;  // px for the title / sub line (longer ones end in "…")
    GeomBatch             batch;

    auto show(Toast t) -> uint64_t;
    // start the exit of toast id now (no-op if it is gone or already leaving)
    auto dismiss(uint64_t id) -> void;
    // the picture of toast id (0: none); a new one fades in
    auto set_image(uint64_t id, GLuint tex) -> void;
    auto draw(const Renderer& r, TextCache& text) -> void;
};
