#include "key-feedback.hpp"

#include "core/glass.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr auto amber  = colors::orange; // a no-op
constexpr auto fade_s = 0.15;           // pill text crossfade
// the pill's bottom when shown: above the nav's band
constexpr auto pill_bottom = canvas_h - 30 - 2 * glass::margin - 4;
constexpr auto pill_h      = 34.f;
} // namespace

auto KeyFeedback::press(const Kind k, const bool noop) -> Slot& {
    auto& s = slots[k];
    s.snap  = s.vis.t == 0;
    cur     = k;
    s.last  = now;
    s.noop  = noop;
    if(noop) {
        s.noop_at = now;
    }
    return s;
}

auto KeyFeedback::pill(std::string text, const Icon icon, const Color accent) -> void {
    auto& s = press(pill_k, icon == Icon::alert);
    if(s.snap) {
        s.old_text.clear();
        s.swap_at = -1e9;
    } else if(text != s.text || icon != s.icon) {
        s.old_text   = std::move(s.text);
        s.old_icon   = s.icon;
        s.old_accent = s.accent;
        s.swap_at    = now;
    }
    s.text   = std::move(text);
    s.icon   = icon;
    s.accent = accent;
}

auto KeyFeedback::zoom(const int step, const bool noop) -> void {
    press(zoom_k, noop).target = float(step);
}

auto KeyFeedback::volume(const int level, const bool noop) -> void {
    press(volume_k, noop).target = float(level);
}

auto KeyFeedback::update(const double real_dt) -> void {
    now += real_dt;
    for(auto k = 0; k < kinds; k += 1) {
        auto& s = slots[size_t(k)];
        s.vis.step(k == cur && now - s.last < hold_s, real_dt);
        s.value = s.snap ? s.target : approach(s.value, s.target, real_dt, 0.06);
        s.snap  = false;
    }
}

auto KeyFeedback::shake(const Slot& s) const -> float {
    const auto t = float(now - s.noop_at);
    if(t >= shake_s) {
        return 0;
    }
    return 5 * std::sin(t * 2 * std::numbers::pi_v<float> * 7) * (1 - t / float(shake_s));
}

auto KeyFeedback::draw(const Renderer& r, TextCache& text) -> void {
    if(slots[pill_k].vis.t > 0) {
        draw_pill(r, text, slots[pill_k]);
    }
    if(slots[zoom_k].vis.t > 0) {
        draw_zoom(r, text, slots[zoom_k]);
    }
    if(slots[volume_k].vis.t > 0) {
        draw_volume(r, text, slots[volume_k]);
    }
}

// bottom center, above the nav's bottom bar; rises 12 px and fades in
auto KeyFeedback::draw_pill(const Renderer& r, TextCache& text, const Slot& s) -> void {
    const auto v   = s.vis.value();
    const auto x   = ease_out(float((now - s.swap_at) / fade_s)); // the new text
    const auto tw  = float(text.width(FontSize::sm, s.text));
    const auto otw = float(text.width(FontSize::sm, s.old_text));
    const auto w   = 52 + lerp(otw, tw, s.old_text.empty() ? 1 : x); // 10 | icon 20 | 6 | text | 16 (the round end)
    const auto h   = pill_h;
    const auto bx  = std::round(canvas_w / 2.f - w / 2 + shake(s));
    const auto by  = std::round(pill_bottom - h + 12 * (1 - v));
    glass::panel(batch, bx, by, w, h, h / 2, v);
    batch.flush(r);
    const auto line = [&](const std::string& t, const Icon icon, const Color accent, const float a) {
        if(a <= 0.01f) {
            return;
        }
        draw_line_icon(r, icon, 20, bx + 20, by + h / 2, with_a(accent, a));
        text.draw(FontSize::sm, t, bx + 36, text.ink_top(FontSize::sm, t, by + h / 2), Align::left, with_a(icon == Icon::alert ? amber : colors::txt, a));
    };
    line(s.old_text, s.old_icon, s.old_accent, v * (1 - x));
    line(s.text, s.icon, s.accent, v * x);
}

// right edge, middle: + at the top, five steps, - at the bottom; slides in from the right
auto KeyFeedback::draw_zoom(const Renderer& r, TextCache& /*text*/, const Slot& s) -> void {
    const auto v    = s.vis.value();
    const auto w    = 36.f;
    const auto step = 20.f;
    const auto h    = step * 5 + 44;
    const auto bx   = std::round(canvas_w - glass::margin - w + (w + glass::margin) * (1 - v) + shake(s));
    const auto by   = std::round(canvas_h / 2.f - h / 2 - 8);
    const auto cx   = bx + w / 2;
    const auto y0   = by + 22 + step / 2; // the +2 step
    const auto mark = s.noop ? amber : with_a(colors::txt, .9f);
    glass::panel(batch, bx, by, w, h, glass::radius, v);
    for(auto i = 0; i < 5; i += 1) {
        batch.round_rect(cx - 4, std::round(y0 + step * float(i)) - 1.5f, 8, 3, 1.5f, with_a(colors::dim, v));
    }
    batch.round_rect(cx - 9, std::round(y0 + step * (2 - s.value)) - 2, 18, 4, 2, with_a(mark, v));
    batch.flush(r);
    draw_line_icon(r, LineIcon::plus, 20, cx, by + 12, with_a(s.noop && s.target == 2 ? amber : colors::sub, v));
    draw_line_icon(r, LineIcon::minus, 20, cx, by + h - 12, with_a(s.noop && s.target == -2 ? amber : colors::sub, v));
}

// right edge, middle: ten capsules, the bottom one first; each grows wider
// as the level reaches it (the eased level: they grow in turn)
auto KeyFeedback::draw_volume(const Renderer& r, TextCache& /*text*/, const Slot& s) -> void {
    const auto v     = s.vis.value();
    const auto w     = 36.f;
    const auto pitch = 13.f;                   // 4 px capsules, 9 px apart
    const auto h     = pitch * 9 + 4 + 2 * 11; // 11 px margins
    const auto bx    = std::round(canvas_w - glass::margin - w + (w + glass::margin) * (1 - v) + shake(s));
    const auto by    = std::round(canvas_h / 2.f - h / 2 - 8);
    const auto fill  = s.noop ? amber : with_a(colors::txt, .9f);
    glass::panel(batch, bx, by, w, h, glass::radius, v);
    for(auto i = 0; i < 10; i += 1) {
        const auto y   = by + h - 11 - 4 - pitch * float(i);
        const auto lit = std::clamp(s.value / 10 - float(i), 0.f, 1.f);
        const auto tw  = std::round(lerp(4, 20, ease_out(lit)) / 2) * 2; // even: centered on whole pixels
        batch.round_rect(bx + (w - tw) / 2, y, tw, 4, 2, with_a(mix(colors::dim, fill, lit), v));
    }
    batch.flush(r);
}
