#pragma once
#include <cmath>

#include "colors.hpp"
#include "render/renderer.hpp"

// The look of every panel drawn over a screen (toasts, the key pill and
// gauges, the nav's chips / band / panel / notices / enforcement tile): a
// floating translucent dark card with a hairline light edge, no shadow.
// No backdrop blur (no extra pass).
namespace glass {
constexpr auto fill   = Color{14, 18, 28, 205};
constexpr auto edge   = Color{255, 255, 255, 38};
constexpr auto margin = 6.f;  // from the screen edges and between cards
constexpr auto radius = 10.f; // cards (pills: height / 2)

// queue into b (the caller flushes); a: opacity, f: the fill (more opaque for big text panels)
// the edge is a 1 px band drawn over the fill: under a fill only inset by 1 px
// the band would be a gap the map shows through, a bright line over roads
inline auto panel(GeomBatch& b, const float x, const float y, const float w, const float h, const float r, const float a = 1, const Color f = fill) -> void {
    b.round_rect(x, y, w, h, r, with_a(f, a));
    // the outline of round_rect (clockwise from the top right corner), outside and 1 px in
    constexpr auto segs = 5;
    constexpr auto n    = 4 * (segs + 1);
    const auto     ec   = with_a(edge, a).fcolor();
    const auto     base = int(b.v.size());
    for(auto c = 0; c < 4; c += 1) {
        const auto cx = c < 2 ? x + w - r : x + r;
        const auto cy = c == 0 || c == 3 ? y + r : y + h - r;
        for(auto i = 0; i <= segs; i += 1) {
            const auto t = (c - 1 + float(i) / segs) * pi_f / 2;
            b.v.push_back({{cx + r * std::cos(t), cy + r * std::sin(t)}, ec, {0, 0}});
            b.v.push_back({{cx + (r - 1) * std::cos(t), cy + (r - 1) * std::sin(t)}, ec, {0, 0}});
        }
    }
    for(auto i = 0; i < n; i += 1) {
        const auto o = base + 2 * i, p = base + 2 * ((i + 1) % n);
        b.idx.insert(b.idx.end(), {o, p, p + 1, o, p + 1, o + 1});
    }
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
