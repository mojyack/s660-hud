#pragma once
#include <algorithm>
#include <cstdint>

#include "geom.hpp"

// Color palette. Dark navy base matching the existing HUD (proto/hud/hud.c).
struct Color {
    uint8_t r, g, b, a = 255;

    auto fcolor() const -> FColor {
        return FColor{r / 255.f, g / 255.f, b / 255.f, a / 255.f};
    }
};

inline auto mix(const Color a, const Color b, const float t) -> Color {
    const auto l = [&](const uint8_t x, const uint8_t y) -> uint8_t {
        return uint8_t(x + (y - x) * t);
    };
    return Color{l(a.r, b.r), l(a.g, b.g), l(a.b, b.b), l(a.a, b.a)};
}

// c with its opacity multiplied by a (fades)
inline auto with_a(Color c, const float a) -> Color {
    c.a = uint8_t(std::clamp(c.a * a, 0.f, 255.f));
    return c;
}

namespace colors {
// background / chrome (same tones as the HUD)
constexpr auto bg0    = Color{8, 14, 26};     // top of background gradient
constexpr auto bg1    = Color{2, 3, 8};       // bottom of background gradient
constexpr auto dim    = Color{40, 52, 70};    // frames, inactive
constexpr auto txt    = Color{235, 242, 250}; // primary text
constexpr auto sub    = Color{130, 150, 175}; // secondary text
constexpr auto off    = Color{80, 95, 120};   // inactive indicator text (still readable)
constexpr auto grid   = Color{24, 34, 52};    // placeholder-map grid
constexpr auto cyan   = Color{0, 220, 255};
constexpr auto orange = Color{255, 150, 0};
constexpr auto red    = Color{255, 40, 40};
constexpr auto green  = Color{60, 255, 110};
constexpr auto blue   = Color{60, 140, 255};

// map / navigation
constexpr auto panel_bg       = Color{14, 20, 34};      // enlarged-panel background
constexpr auto panel_bg_glass = Color{14, 20, 34, 238}; // ... as a glass card (core/glass.hpp)
constexpr auto panel_fg       = Color{20, 28, 46};
constexpr auto route          = Color{70, 180, 255};   // the active route line
constexpr auto route_hi       = Color{120, 215, 255};  // route emphasis in the panel
constexpr auto route_casing   = Color{2, 16, 40};      // dark outline under the route
constexpr auto route_passed   = Color{84, 98, 122};    // part of the route already driven
constexpr auto car_lit        = Color{150, 255, 180};  // own-vehicle marker, left (lit) half
constexpr auto car_shade      = Color{20, 165, 70};    // ... right (shaded) half
constexpr auto band_bg        = Color{6, 10, 20, 220}; // info band background (alpha)
constexpr auto arrow          = Color{90, 255, 150};   // maneuver arrow

// enforcement points (docs/enforcement.md)
constexpr auto enf_fixed = Color{255, 40, 40}; // オービス
constexpr auto enf_past  = Color{255, 150, 0}; // past places (ネズミ捕り / 検問 / 移動式)
constexpr auto enf_dark  = Color{14, 20, 34};  // inside the past-place rings
constexpr auto enf_grey  = Color{26, 34, 50};  // N システム / tunnel box
constexpr auto sign_blue = Color{20, 70, 200}; // speed-limit sign numerals
} // namespace colors
