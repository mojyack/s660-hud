#include "toast.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr auto bg    = Color{6, 10, 20, 230};
constexpr auto track = Color{40, 52, 70}; // the spent part of a gauge

auto text_top(const TextCache& text, const FontSize f, const float cy) -> float {
    // the font box centred on cy, nudged to the visual centre of CJK text
    return std::round(cy - text.fonts[size_t(f)].height / 2.f + 1);
}

auto draw_icon(GeomBatch& b, const Renderer& r, TextCache& text, const Toast& t, const float cx, const float cy, const float rad, const float a) -> void {
    auto ink = colors::bg1;
    ink.a    = uint8_t(255 * a);
    b.disc({cx, cy}, rad, t.accent, 28);
    b.flush(r);
    if(t.icon == Toast::Icon::check) {
        const auto k = rad / 10;
        b.line({cx - 4.5f * k, cy + 0.5f * k}, {cx - 1.2f * k, cy + 4 * k}, 2.6f * k, ink);
        b.line({cx - 1.2f * k, cy + 4 * k}, {cx + 5 * k, cy - 3.5f * k}, 2.6f * k, ink);
        b.flush(r);
    } else {
        text.draw(FontSize::md, "♪", cx, text_top(text, FontSize::md, cy), Align::center, ink);
    }
}
} // namespace

auto Toasts::show(Toast t) -> void {
    cur      = std::move(t);
    shown_at = now;
}

auto Toasts::remaining() -> std::optional<float> {
    if(!cur) {
        return std::nullopt;
    }
    const auto left = 1.0 - (now - shown_at) / cur->duration;
    if(left <= 0) {
        cur.reset();
        return std::nullopt;
    }
    return float(std::min(1.0, left));
}

auto Toasts::draw(const Renderer& r, TextCache& text, const int w, const int h) -> void {
    (void)w;
    (void)h;
    const auto left = remaining();
    if(!left) {
        return;
    }
    const auto& t = *cur;
    // entry: slides in from the left edge; exit: fades out sinking 8 px
    // (in / out: 0..1, eased)
    const auto ease = [](const double x) { return float(1 - std::pow(1 - std::clamp(x, 0.0, 1.0), 3)); };
    const auto in   = ease((now - shown_at) / in_s);
    const auto out  = ease((shown_at + t.duration - now) / out_s);

    // top left card; the accent bar on the left is the gauge (shrinks downward)
    const auto bw = 270.f, bh = 50.f;
    const auto bx = 8 - (bw + 8) * (1 - in);
    const auto by = 8 + 8 * (1 - out);
    const auto a  = out; // opacity
    const auto fa = [&](Color c) {
        c.a = uint8_t(c.a * a);
        return c;
    };
    r.fill_rect(bx, by, bw, bh, fa(bg));
    r.fill_rect(bx, by, 4, bh, fa(track));
    r.fill_rect(bx, by + bh * (1 - *left), 4, bh * *left, fa(t.accent));
    auto ti   = t;
    ti.accent = fa(t.accent);
    draw_icon(batch, r, text, ti, bx + 28, by + bh / 2, 13, a);
    const auto tx = bx + 50;
    text.draw(FontSize::sm, text.fit(FontSize::sm, t.title, int(bw - 60)), tx, text_top(text, FontSize::sm, by + 17), Align::left, fa(colors::txt));
    text.draw(FontSize::xs, text.fit(FontSize::xs, t.sub, int(bw - 60)), tx, text_top(text, FontSize::xs, by + 36), Align::left, fa(colors::sub));
}
