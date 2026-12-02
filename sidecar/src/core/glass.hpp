#pragma once
#include <cmath>

#include "colors.hpp"
#include "render/renderer.hpp"

// The look of every panel drawn over a screen (toasts, the key pill and
// gauges, the nav's chips / band / panel / notices / enforcement tile): a
// floating translucent dark card with a hairline light edge and a soft shadow,
// like the music screen's pills (macOS-like). No backdrop blur (no extra pass).
namespace glass {
constexpr auto fill   = Color{14, 18, 28, 205};
constexpr auto edge   = Color{255, 255, 255, 28};
constexpr auto shadow = Color{0, 0, 0, 60};
constexpr auto margin = 6.f;  // from the screen edges and between cards
constexpr auto radius = 10.f; // cards (pills: height / 2)

// queue into b (the caller flushes); a: opacity, f: the fill (more opaque for big text panels)
inline auto panel(GeomBatch& b, const float x, const float y, const float w, const float h, const float r, const float a = 1, const Color f = fill) -> void {
    b.round_rect(x - 1, y, w + 2, h + 2, r + 1, with_a(shadow, a));
    b.round_rect(x, y, w, h, r, with_a(edge, a));
    b.round_rect(x + 1, y + 1, w - 2, h - 2, r - 1, with_a(f, a));
}

// round the corners of a square-cornered picture (the nav's enlarged map) by
// painting what lies outside radius r in c (the opaque colour around it)
inline auto round_corners(GeomBatch& b, const float x, const float y, const float w, const float h, const float r, const Color c) -> void {
    constexpr auto n          = 6;
    const FPoint   corners[4] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
    const FPoint   centres[4] = {{x + r, y + r}, {x + w - r, y + r}, {x + w - r, y + h - r}, {x + r, y + h - r}};
    for(auto k = 0; k < 4; k += 1) {
        const auto a0 = (k + 2) * pi_f / 2; // the arc of corner k, from the edge before it
        auto       p  = FPoint{centres[k].x + r * std::cos(a0), centres[k].y + r * std::sin(a0)};
        for(auto i = 1; i <= n; i += 1) {
            const auto a = a0 + float(i) / n * pi_f / 2;
            const auto q = FPoint{centres[k].x + r * std::cos(a), centres[k].y + r * std::sin(a)};
            b.tri(corners[k], p, q, c);
            p = q;
        }
    }
}
} // namespace glass
