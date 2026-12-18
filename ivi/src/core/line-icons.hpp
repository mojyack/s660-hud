#pragma once
#include "colors.hpp"
#include "render/renderer.hpp"

// Thin line icons in one style (SF Symbols-like) for everything drawn over a
// screen (toasts, the key pill, the nav's status pill). Rasterized once on the
// CPU from distance fields (antialiased, unlike batch geometry) into a GL_ALPHA
// sheet at a few pixel sizes, then drawn as tinted sprites.
enum class LineIcon {
    check,      // a circled check: done
    pause,      //
    play,       //
    xmark,      // a circled x: cancelled
    location,   // the navigation arrow: guidance
    alert,      // a triangle with "!": nothing done
    note,       // music (when there is no cover)
    heading_up, // the map turns with the car
    north_up,   //
    toll,       // tolls (¥)
    winding,    // winding roads
    wide,       // wide roads
    slash,      // drawn over an icon that is off
    slash_gap,  // ... under it, in the background colour: cuts the icon around the slash
    plus,       // zoom in
    minus,      // zoom out
    pin,        // a map pin: a shared place
    camera,     // an enforcement point (a speed camera, a past place of enforcement)
    keyboard,   // the key control's keyboard
    count,
};

// cell sizes in px (the icon is drawn at the nearest one)
constexpr int line_icon_sizes[] = {16, 20, 26};

// draw `icon` of about `size` px centred on (cx, cy) in c (opacity in c.a);
// draws at once (one call). The sheet is built on the first call (GL thread).
auto draw_line_icon(const Renderer& r, LineIcon icon, int size, float cx, float cy, Color c) -> void;
