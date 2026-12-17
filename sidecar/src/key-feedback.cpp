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
// the press mark
constexpr auto mark_split_s = 0.15; // a double: the second dot comes in
constexpr auto mark_arc_s   = 0.1;  // a key held this long starts the hold arc (a tap never shows it)

// a band r0..r1 (r0 0: a disc) over a0..a1 degrees (clockwise from +x) with
// 0.8 px soft edges: batch geometry has no anti-aliasing, small rings look polygonal
auto soft_arc(GeomBatch& b, const FPoint c, const float r0, const float r1, const float a0, const float a1, const Color col) -> void {
    constexpr auto f    = 0.8f;
    const auto     fc   = col.fcolor();
    const auto     z    = FColor{fc.r, fc.g, fc.b, 0};
    const float    rs[] = {std::max(0.f, r0 - f), r0, r1, r1 + f};
    const FColor   cs[] = {r0 > 0 ? z : fc, fc, fc, z};
    const auto     n    = std::max(4, int(std::abs(a1 - a0) / 6));
    const auto     base = int(b.v.size());
    for(auto i = 0; i <= n; i += 1) {
        const auto t = (a0 + (a1 - a0) * float(i) / float(n)) * pi_f / 180;
        for(auto k = 0; k < 4; k += 1) {
            b.v.push_back({{c.x + rs[k] * std::cos(t), c.y + rs[k] * std::sin(t)}, cs[k], {0, 0}});
        }
    }
    for(auto i = 0; i < n; i += 1) {
        for(auto k = 0; k < 3; k += 1) {
            const auto o = base + 4 * i + k, p = o + 4;
            b.idx.insert(b.idx.end(), {o, p, p + 1, o, p + 1, o + 1});
        }
    }
}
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

auto KeyFeedback::key_press(const KeyButton b) -> void {
    auto& k = keys[size_t(b)];
    if(!k.pending && std::ranges::none_of(keys, &Key::pending)) {
        // a new gesture: the mark starts again from one dot
        mark_gesture.reset();
        mark_at = now;
    }
    k.down    = true;
    k.pending = true;
    k.down_at = now;
}

auto KeyFeedback::key_release(const KeyButton b) -> void {
    keys[size_t(b)].down = false;
}

auto KeyFeedback::key_gesture(const KeyButton b, const KeyGesture g) -> void {
    keys[size_t(b)].pending = false;
    mark_gesture            = g;
    mark_gesture_at         = now;
}

auto KeyFeedback::update(const double real_dt) -> void {
    now += real_dt;
    {
        // a pill from this gesture takes the mark's place
        const auto pending = std::ranges::any_of(keys, &Key::pending);
        const auto pill    = slots[pill_k].last >= mark_at;
        const auto on      = (pending || now - mark_gesture_at < mark_linger_s) && !pill;
        mark_vis.dur       = float(on ? mark_in_s : mark_out_s);
        mark_vis.step(on, real_dt);
    }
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
    if(mark_vis.t > 0) {
        draw_mark(r);
    }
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

// the press mark, in the pill's place: a pill of the glass fill without the
// edge, the keyboard icon and a dot: one dot (until the gesture, and a tap),
// two (a double: the dot moves left, the second comes in), a ring (a hold: an
// arc fills while held, a full ring at the hold). Fades in and out in place.
auto KeyFeedback::draw_mark(const Renderer& r) -> void {
    constexpr auto w   = 88.f;
    constexpr auto h   = 26.f;
    constexpr auto dot = 3.5f; // radius
    constexpr auto gap = 18.f; // between the two dots of a double
    const auto     v   = mark_vis.value();
    const auto     cx  = canvas_w / 2.f;
    const auto     cy  = std::round(pill_bottom - pill_h / 2);
    const auto     dx  = cx + 13; // the dot
    const auto     ink = with_a(colors::txt, .9f * v);
    batch.round_rect(std::round(cx - w / 2), cy - h / 2, w, h, h / 2, with_a(glass::fill, v));
    if(mark_gesture == KeyGesture::double_tap) {
        const auto x = ease_out(float((now - mark_gesture_at) / mark_split_s));
        soft_arc(batch, {dx - gap / 2 * x, cy}, 0, dot, 0, 360, ink);
        soft_arc(batch, {dx + gap / 2, cy}, 0, dot * lerp(.4f, 1, x), 0, 360, with_a(ink, x));
    } else {
        soft_arc(batch, {dx, cy}, 0, dot, 0, 360, ink);
        auto ring = mark_gesture == KeyGesture::hold ? 1.f : 0.f;
        if(!mark_gesture) {
            for(const auto& k : keys) {
                if(k.down && k.pending) {
                    ring = std::max(ring, std::clamp(float((now - k.down_at - mark_arc_s) / (KeyGestureDetector::hold_s - mark_arc_s)), 0.f, 1.f));
                }
            }
        }
        if(ring > 0) {
            soft_arc(batch, {dx, cy}, 7, 8.5f, -90, -90 + 360 * ring, with_a(mark_gesture ? colors::txt : colors::sub, v));
        }
    }
    batch.flush(r);
    draw_line_icon(r, LineIcon::keyboard, 20, cx - 20, cy, ink);
}
