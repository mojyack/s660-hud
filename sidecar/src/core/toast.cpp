#include "toast.hpp"

#include "anim.hpp"
#include "glass.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr auto track = Color{40, 52, 70}; // the spent part of a gauge

auto text_top(const TextCache& text, const FontSize f, const float cy) -> float {
    // the font box centred on cy, nudged to the visual centre of CJK text
    return std::round(cy - text.height(f) / 2.f + 1);
}

} // namespace

namespace {
constexpr auto card_w = 270.f, card_h = 50.f;
constexpr auto slot_h = card_h + glass::margin;
} // namespace

auto Toasts::show(Toast t) -> uint64_t {
    const auto end = now + t.duration;
    const auto y   = glass::margin + slot_h * float(items.size());
    items.push_back({std::move(t), next_id, now, end, now, y});
    return next_id++;
}

auto Toasts::dismiss(const uint64_t id) -> void {
    for(auto& i : items) {
        if(i.id == id) {
            i.end_at = std::min(i.end_at, now + out_s);
        }
    }
}

auto Toasts::set_image(const uint64_t id, const GLuint tex) -> void {
    for(auto& i : items) {
        if(i.id == id && i.toast.image != tex) {
            i.toast.image = tex;
            i.image_at    = now;
        }
    }
}

auto Toasts::draw(const Renderer& r, TextCache& text) -> void {
    std::erase_if(items, [this](const Item& i) { return now >= i.end_at; });
    const auto dt = now - std::exchange(drawn, now);
    for(auto n = 0uz; n < items.size(); n += 1) {
        auto&       it = items[n];
        const auto& t  = it.toast;
        // the slot below the ones above (those leaving keep theirs until gone)
        it.y = approach(it.y, glass::margin + slot_h * float(n), dt, 0.06);
        // entry: slides in from the left edge; exit: fades out sinking 8 px
        // (in / out: 0..1, eased)
        const auto in   = ease_out(float((now - it.shown_at) / in_s));
        const auto out  = ease_out(float((it.end_at - now) / out_s));
        const auto left = float(std::clamp(1.0 - (now - it.shown_at) / (t.duration - out_s - empty_s), 0.0, 1.0));

        // the thin line along the bottom is the gauge (shrinks to the left)
        const auto bw = card_w, bh = card_h;
        const auto bx = std::round(glass::margin - (bw + glass::margin) * (1 - in));
        const auto by = std::round(it.y + 8 * (1 - out));
        const auto a  = out; // opacity
        const auto gw = bw - 2 * glass::radius;
        glass::panel(batch, bx, by, bw, bh, glass::radius + 2, a);
        batch.round_rect(bx + glass::radius, by + bh - 5, gw, 2, 1, with_a(track, a));
        // under 2 px (the round caps' width) it fades instead: no dot left when empty
        const auto lw = gw * left;
        batch.round_rect(bx + glass::radius, by + bh - 5, std::max(lw, 2.f), 2, 1, with_a(t.accent, a * std::min(1.f, lw / 2)));
        batch.flush(r);
        // the icon, or the picture fading in over it (a rounded thumbnail)
        const auto ix = bx + 28, iy = by + bh / 2;
        const auto pk = t.image != 0 ? ease_out(float((now - it.image_at) / 0.25)) : 0.f;
        if(pk < 1 && t.paint) {
            const auto alpha = r.alpha;
            r.set_alpha(alpha * a * (1 - pk));
            t.paint(batch, ix, iy, 26);
            batch.flush(r);
            r.set_alpha(alpha);
        } else if(pk < 1) {
            draw_line_icon(r, t.icon, 26, ix, iy, with_a(t.accent, a * (1 - pk)));
            if(t.slashed) {
                draw_line_icon(r, LineIcon::slash_gap, 26, ix, iy, with_a(with_a(glass::fill, 255.f / glass::fill.a), a * (1 - pk)));
                draw_line_icon(r, LineIcon::slash, 26, ix, iy, with_a(t.accent, a * (1 - pk)));
            }
        }
        if(pk > 0) {
            batch.round_rect(ix - 18, iy - 18, 36, 36, 6, with_a({255, 255, 255}, a * pk));
            batch.flush(r, t.image, true);
        }
        const auto tx = bx + 54;
        if(t.sub.empty()) {
            const auto title = text.fit(FontSize::sm, t.title, Toasts::text_w);
            text.draw(FontSize::sm, title, tx, text.ink_top(FontSize::sm, title, iy), Align::left, with_a(colors::txt, a));
        } else {
            text.draw(FontSize::sm, text.fit(FontSize::sm, t.title, Toasts::text_w), tx, text_top(text, FontSize::sm, by + 16), Align::left, with_a(colors::txt, a));
            text.draw(FontSize::xs, text.fit(FontSize::xs, t.sub, Toasts::text_w), tx, text_top(text, FontSize::xs, by + 33), Align::left, with_a(colors::sub, a));
        }
    }
}
