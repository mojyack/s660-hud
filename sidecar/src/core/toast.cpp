#include "toast.hpp"

#include "anim.hpp"
#include "glass.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr auto track = Color{40, 52, 70}; // the spent part of a gauge

auto text_top(const TextCache& text, const FontSize f, const float cy) -> float {
    // the font box centred on cy, nudged to the visual centre of CJK text
    return std::round(cy - text.height(f) / 2.f + 1);
}

} // namespace

auto Toasts::show(Toast t) -> void {
    cur      = std::move(t);
    shown_at = now;
}

auto Toasts::set_image(const GLuint tex) -> void {
    if(cur && cur->image != tex) {
        cur->image = tex;
        image_at   = now;
    }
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

auto Toasts::draw(const Renderer& r, TextCache& text) -> void {
    const auto left = remaining();
    if(!left) {
        return;
    }
    const auto& t = *cur;
    // entry: slides in from the left edge; exit: fades out sinking 8 px
    // (in / out: 0..1, eased)
    const auto in  = ease_out(float((now - shown_at) / in_s));
    const auto out = ease_out(float((shown_at + t.duration - now) / out_s));

    // top left card; the thin line along the bottom is the gauge (shrinks to the left)
    const auto bw = 270.f, bh = 50.f;
    const auto bx = std::round(glass::margin - (bw + glass::margin) * (1 - in));
    const auto by = std::round(glass::margin + 8 * (1 - out));
    const auto a  = out; // opacity
    const auto gw = bw - 2 * glass::radius;
    glass::panel(batch, bx, by, bw, bh, glass::radius + 2, a);
    batch.round_rect(bx + glass::radius, by + bh - 5, gw, 2, 1, with_a(track, a));
    batch.round_rect(bx + glass::radius, by + bh - 5, gw * *left, 2, 1, with_a(t.accent, a));
    batch.flush(r);
    // the icon, or the picture fading in over it (a rounded thumbnail)
    const auto ix = bx + 28, iy = by + bh / 2;
    const auto pk = t.image != 0 ? ease_out(float((now - image_at) / 0.25)) : 0.f;
    if(pk < 1) {
        draw_line_icon(r, t.icon, 26, ix, iy, with_a(t.accent, a * (1 - pk)));
    }
    if(pk > 0) {
        batch.round_rect(ix - 18, iy - 18, 36, 36, 6, with_a({255, 255, 255}, a * pk));
        batch.flush(r, t.image, true);
    }
    const auto tx = bx + 54;
    if(t.sub.empty()) {
        const auto title = text.fit(FontSize::sm, t.title, int(bw - 64));
        text.draw(FontSize::sm, title, tx, text.ink_top(FontSize::sm, title, iy), Align::left, with_a(colors::txt, a));
    } else {
        text.draw(FontSize::sm, text.fit(FontSize::sm, t.title, int(bw - 64)), tx, text_top(text, FontSize::sm, by + 16), Align::left, with_a(colors::txt, a));
        text.draw(FontSize::xs, text.fit(FontSize::xs, t.sub, int(bw - 64)), tx, text_top(text, FontSize::xs, by + 33), Align::left, with_a(colors::sub, a));
    }
}
