#include "music-screen.hpp"

#include <chrono>
#include <tuple>
#include <cmath>
#include <format>

#include "../core/colors.hpp"

// geometry and colors: docs/music-hu.md, var/music-mock/gen2.py (screen, state, icons), anim.py (motion e)
namespace {
constexpr auto ink_off   = Color{80, 95, 120}; // #505f78: off icons, the separator
constexpr auto bar_track = Color{40, 52, 70};  // #283446
constexpr auto pill_bg   = Color{2, 3, 8, 115}; // #020308 at .45
constexpr auto title_x0 = 24.f, title_w = 432.f; // title area (scrolls when wider)
constexpr auto sw        = 2.4f;               // icon stroke

auto with_a(Color c, const float a) -> Color {
    c.a = uint8_t(std::clamp(c.a * a, 0.f, 255.f));
    return c;
}

auto fmt_time(const double s) -> std::string {
    const auto n = int(std::max(0.0, s));
    return std::format("{}:{:02}", n / 60, n % 60);
}

// marquee: hold 2 s, scroll left at 40 px/s, the next copy follows 56 px after the end, repeat
auto mq_offset(const int tw, const double pos) -> float {
    if(tw <= title_w) {
        return 0;
    }
    const auto cyc = 2 + (tw + 56) / 40.0;
    const auto u   = std::fmod(pos, cyc);
    return u < 2 ? 0.f : float((u - 2) * 40);
}

// --- 20x20 icons, stroked with round caps and joins, at origin o ---
auto seg(GeomBatch& b, const FPoint o, const FPoint p, const FPoint q, const Color c, const float w = sw) -> void {
    const auto a = FPoint{o.x + p.x, o.y + p.y}, z = FPoint{o.x + q.x, o.y + q.y};
    b.line(a, z, w, c);
    b.disc(a, w / 2, c, 8);
    b.disc(z, w / 2, c, 8);
}

auto path(GeomBatch& b, const FPoint o, const std::initializer_list<FPoint> pts, const Color c) -> void {
    for(auto it = pts.begin(); it + 1 < pts.end(); ++it) {
        seg(b, o, *it, *(it + 1), c);
    }
}

auto cubic(GeomBatch& b, const FPoint o, const FPoint p0, const FPoint p1, const FPoint p2, const FPoint p3, const Color c) -> void {
    auto prev = p0;
    for(auto i = 1; i <= 8; i += 1) {
        const auto t = i / 8.f, u = 1 - t;
        const auto p = FPoint{u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x,
                              u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y};
        seg(b, o, prev, p, c);
        prev = p;
    }
}

// elliptic arc, degrees clockwise from +x
auto arc(GeomBatch& b, const FPoint o, const FPoint ctr, const float rx, const float ry, const float a0, const float a1, const int n, const Color c) -> void {
    auto prev = FPoint{ctr.x + rx * std::cos(a0 * pi_f / 180), ctr.y + ry * std::sin(a0 * pi_f / 180)};
    for(auto i = 1; i <= n; i += 1) {
        const auto a = (a0 + (a1 - a0) * i / n) * pi_f / 180;
        const auto p = FPoint{ctr.x + rx * std::cos(a), ctr.y + ry * std::sin(a)};
        seg(b, o, prev, p, c);
        prev = p;
    }
}

auto icon_range(GeomBatch& b, const FPoint o, const Player::Range r, const Color c) -> void {
    switch(r) {
    case Player::Range::album: // a disc
        b.ring({o.x + 10, o.y + 10}, 8 - sw / 2, 8 + sw / 2, c);
        b.disc({o.x + 10, o.y + 10}, 2 + sw / 2, c, 12);
        break;
    case Player::Range::artist: // a person
        b.ring({o.x + 10, o.y + 6.5f}, 3.6f - sw / 2, 3.6f + sw / 2, c, 16);
        cubic(b, o, {3, 18}, {3, 14}, {6, 11.5f}, {10, 11.5f}, c);
        cubic(b, o, {10, 11.5f}, {14, 11.5f}, {17, 14}, {17, 18}, c);
        break;
    case Player::Range::all: // c3: three discs stacked apart
        arc(b, o, {10, 4.5f}, 7.5f, 2.6f, 0, 360, 20, c);
        for(const auto y : {9.5f, 14.5f}) {
            cubic(b, o, {2.5f, y}, {2.5f, y + 1.5f}, {5.9f, y + 2.6f}, {10, y + 2.6f}, c);
            cubic(b, o, {10, y + 2.6f}, {14.1f, y + 2.6f}, {17.5f, y + 1.5f}, {17.5f, y}, c);
        }
        break;
    }
}

auto icon_shuffle(GeomBatch& b, const FPoint o, const Color c) -> void {
    path(b, o, {{2, 6}, {6, 6}}, c);
    cubic(b, o, {6, 6}, {10, 6}, {12, 14}, {16, 14}, c);
    path(b, o, {{16, 14}, {18, 14}}, c);
    path(b, o, {{2, 14}, {6, 14}}, c);
    cubic(b, o, {6, 14}, {10, 14}, {12, 6}, {16, 6}, c);
    path(b, o, {{16, 6}, {18, 6}}, c);
    path(b, o, {{15, 3}, {18, 6}, {15, 9}}, c);
    path(b, o, {{15, 11}, {18, 14}, {15, 17}}, c);
}

auto icon_repeat(GeomBatch& b, const FPoint o, const Color c) -> void {
    path(b, o, {{3, 10}, {3, 8}}, c);
    arc(b, o, {6, 8}, 3, 3, 180, 270, 4, c);
    path(b, o, {{6, 5}, {17, 5}}, c);
    path(b, o, {{14, 2}, {17, 5}, {14, 8}}, c);
    path(b, o, {{17, 10}, {17, 12}}, c);
    arc(b, o, {14, 12}, 3, 3, 0, 90, 4, c);
    path(b, o, {{14, 15}, {3, 15}}, c);
    path(b, o, {{6, 12}, {3, 15}, {6, 18}}, c);
}

// the "1" badge on the repeat icon's corner, scaled by k about its centre
auto badge_one(GeomBatch& b, const FPoint o, const float k) -> void {
    if(k <= 0.01f) {
        return;
    }
    const auto c = FPoint{o.x + 18, o.y + 17};
    b.disc(c, (6.5f + .75f) * k, colors::bg1, 16);
    b.disc(c, 6.5f * k, colors::cyan, 16);
    b.line({c.x + .7f * k, c.y - 3.8f * k}, {c.x + .7f * k, c.y + 3.8f * k}, 1.9f * k, colors::bg1);
    b.line({c.x - 1.9f * k, c.y - 1.9f * k}, {c.x + 1.2f * k, c.y - 4.f * k}, 1.7f * k, colors::bg1);
}

// i1: three lines, a triangle pointing at the middle one
auto icon_index(GeomBatch& b, const FPoint o) -> void {
    b.tri({o.x + 3, o.y + 6.5f}, {o.x + 7, o.y + 10}, {o.x + 3, o.y + 13.5f}, colors::txt);
    for(const auto& [p, q] : {std::pair<FPoint, FPoint>{{3, 6.5f}, {7, 10}}, {{7, 10}, {3, 13.5f}}, {{3, 13.5f}, {3, 6.5f}}}) {
        seg(b, o, p, q, colors::txt, 1.5f);
    }
    path(b, o, {{10, 4}, {18, 4}}, ink_off);
    path(b, o, {{10, 10}, {18, 10}}, colors::txt);
    path(b, o, {{10, 16}, {18, 16}}, ink_off);
}
} // namespace

auto MusicScreen::init(const Player& p, Renderer& rr, TextCache& t) -> void {
    player = &p;
    r      = &rr;
    text   = &t;
    range.reset(int(p.range));
    next.k.dur = 0.5f;
}

auto MusicScreen::deinit() -> void {
    glDeleteTextures(2, art);
    glDeleteTextures(2, bg);
}

auto MusicScreen::make_view() -> View {
    const auto& lib = *player->lib;
    auto        v   = View();
    v.t             = player->track();
    v.al            = &lib.albums[size_t(v.t->album)];
    v.no            = int(v.t - lib.tracks.data()) - v.al->first + 1;
    v.total         = v.al->count;
    v.tw            = text->width(FontSize::lg, v.t->title);
    v.sub           = text->fit(FontSize::sm, (v.t->artist.empty() ? v.al->artist : v.t->artist) + " — " + v.al->name, 440);
    v.len           = fmt_time(v.t->duration);
    v.num           = std::to_string(v.no);
    v.tot           = "/ " + std::to_string(v.total);
    v.pos           = player->pos;
    v.serial        = player->serial;
    return v;
}

auto MusicScreen::start_change(View v, const bool album) -> void {
    const auto first = cur.t == nullptr;
    prev             = std::move(cur);
    cur              = std::move(v);
    serial           = cur.serial;
    album_move       = album;
    dirn             = player->dir;
    if(first) {
        chg.snap(1);
        bgk.snap(1);
    } else {
        chg.snap(0);
        if(album) {
            bgk.snap(0);
        }
    }
}

auto MusicScreen::update(const double dt) -> void {
    if(pending.valid()) {
        if(pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto c = pending.get();
            slot ^= 1;
            has[slot] = c.ok;
            if(c.ok) {
                r->upload_rgb(art[slot], Cover::art_size, Cover::art_size, c.art.data());
                r->upload_rgb(bg[slot], Cover::bg_w, Cover::bg_h, c.bg.data());
            }
            start_change(std::move(pending_view), true);
        }
    } else if(player->serial != serial && player->track() != nullptr) {
        auto v = make_view();
        if(cur.t == nullptr || v.al != cur.al) {
            pending      = std::async(std::launch::async, load_cover, v.al->dir);
            pending_view = std::move(v);
        } else {
            start_change(std::move(v), false); // same album: cover and background stay
        }
    }
    chg.step(true, dt);
    bgk.step(true, dt);
    ready.step(cur.t != nullptr, dt);
    empty_t.update(empty_msg, empty_msg != empty_t.cur, dt);
    empty_h.update(empty_hint, empty_hint != empty_h.cur, dt);
    if(cur.serial == player->serial) {
        cur.pos = player->pos;
    }
    cur.mq = mq_offset(cur.tw, cur.pos);

    pause_k.step(player->paused, dt);
    shuf_k.step(player->shuffle.has_value(), dt);
    rep_k.step(player->repeat != Player::Repeat::none, dt);
    one_k.step(player->repeat == Player::Repeat::one, dt);
    range.update(int(player->range), int(player->range) != range.cur, dt);
    if(cur.t != nullptr) {
        if(const auto* const n = player->next_track(); n != next_t) {
            next_t = n;
            next.update(n != nullptr ? text->fit(FontSize::xs, "次  " + n->title, 440) : std::string(), true, dt);
        } else {
            next.k.step(true, dt);
        }
    }
}

auto MusicScreen::draw_bg(const int s, const float a) -> void {
    if(has[s]) {
        batch.round_rect(0, 0, canvas_w, canvas_h, 0, with_a({255, 255, 255}, a));
        batch.flush(*r, bg[s], true);
    } else {
        r->vgrad(0, 0, canvas_w, canvas_h, with_a(colors::bg0, a), with_a(colors::bg1, a));
    }
}

// the cover at x (rest: 176), scaled about its centre, darkened toward #020308 by dim
auto MusicScreen::draw_art(const int s, const float x, const float sc, const float a, const float dim) -> void {
    if(a <= 0.003f) {
        return;
    }
    const auto sz = 128 * sc;
    const auto ax = x + (128 - sz) / 2, ay = 18 + (128 - sz) / 2;
    if(has[s]) {
        batch.round_rect(ax, ay, sz, sz, 6 * sc, with_a(mix({255, 255, 255}, colors::bg1, dim), a));
        batch.flush(*r, art[s], true);
    } else { // no cover.jpg (design open: docs/todo.md)
        batch.round_rect(ax, ay, sz, sz, 6 * sc, with_a(mix(colors::panel_fg, colors::bg1, dim), a));
        batch.flush(*r);
        text->draw(FontSize::xl, "♪", ax + sz / 2, ay + sz / 2 - text->fonts[size_t(FontSize::xl)].height / 2.f, Align::center, with_a(mix(colors::sub, colors::bg1, dim), a));
    }
}

auto MusicScreen::draw_texts(const View& v, const float a, const float dy) -> void {
    if(a <= 0.003f || v.t == nullptr) {
        return;
    }
    const auto top = 182 + dy - text->fonts[size_t(FontSize::lg)].ascent;
    if(v.tw <= title_w) {
        text->draw(FontSize::lg, v.t->title, canvas_w / 2.f, top, Align::center, with_a(colors::txt, a));
    } else {
        // scrolling: clipped to the title area, the outer 4% on each side fade
        // out in steps (one clip per step: no extra pass, no mask texture)
        const auto cy = int(std::floor(top)) - 2, ch = text->fonts[size_t(FontSize::lg)].height + 4;
        const auto draw_in = [&](const int x0, const int x1, const float k) {
            const auto rc = Rect{x0, cy, x1 - x0, ch};
            r->clip(&rc);
            for(auto i = 0; i < 2; i += 1) {
                const auto x = title_x0 - v.mq + i * (v.tw + 56);
                if(x < x1 && x + v.tw > x0) {
                    text->draw(FontSize::lg, v.t->title, x, top, Align::left, with_a(colors::txt, a * k));
                }
            }
        };
        constexpr auto n    = 8;
        constexpr auto fw   = title_w * .04f;
        const auto     x0   = int(title_x0), x1 = int(title_x0 + title_w);
        const auto     edge = [&](const int i) { return int(std::lround(i * fw / n)); };
        for(auto i = 0; i < n; i += 1) {
            const auto k = (i + .5f) / n;
            draw_in(x0 + edge(i), x0 + edge(i + 1), k);
            draw_in(x1 - edge(i + 1), x1 - edge(i), k);
        }
        draw_in(x0 + edge(n), x1 - edge(n), 1);
        r->clip(nullptr);
    }
    text->draw(FontSize::sm, v.sub, canvas_w / 2.f, 208 + dy - text->fonts[size_t(FontSize::sm)].ascent, Align::center, with_a(colors::txt, .8f * a));
}

auto MusicScreen::draw_pills() -> void {
    const auto ke       = chg.value();
    const auto changing = chg.t < 1;
    // left: the track number within the album; the pill grows for wide numbers
    const auto width_of = [&](const View& v) {
        return v.t == nullptr ? 88.f : std::max(88.f, 42.f + text->width(FontSize::mdb, v.num) + 4 + text->width(FontSize::sm, v.tot) + 10 - 8);
    };
    const auto lw = changing ? width_of(prev) + (width_of(cur) - width_of(prev)) * ke : width_of(cur);
    batch.round_rect(8, 8, lw, 28, 14, pill_bg);
    icon_index(batch, {16, 12});
    // right: range | shuffle repeat
    batch.round_rect(374, 8, 98, 28, 14, pill_bg);
    batch.flush(*r);
    if(range.out() > 0.003f) {
        icon_range(batch, {384, 12}, Player::Range(range.prev), with_a(colors::txt, range.out()));
        batch.flush(*r);
    }
    icon_range(batch, {384, 12}, Player::Range(range.cur), with_a(colors::txt, range.in()));
    batch.rect(410, 14, 2, 16, ink_off);
    icon_shuffle(batch, {418, 12}, mix(ink_off, colors::cyan, shuf_k.value()));
    icon_repeat(batch, {446, 12}, mix(ink_off, colors::cyan, rep_k.value()));
    badge_one(batch, {446, 12}, ease_out_back(one_k.t));
    batch.flush(*r);

    // the number rolls: the old one leaves upward, the new one comes from below
    const auto clip = Rect{8, 8, int(std::ceil(lw)), 28};
    r->clip(&clip);
    const auto num = [&](const View& v, const float a, const float dy) {
        if(a <= 0.003f || v.t == nullptr) {
            return;
        }
        const auto nw = text->width(FontSize::mdb, v.num);
        text->draw(FontSize::mdb, v.num, 42, 29 + dy - text->fonts[size_t(FontSize::mdb)].ascent, Align::left, with_a(colors::txt, a));
        text->draw(FontSize::sm, v.tot, 42.f + nw + 4, 29 + dy - text->fonts[size_t(FontSize::sm)].ascent, Align::left, with_a(colors::sub, a));
    };
    if(changing) {
        num(prev, 1 - ke, -10 * ke);
        num(cur, ke, 10 * (1 - ke));
    } else {
        num(cur, 1, 0);
    }
    r->clip(nullptr);
}

// loading / no library / no tracks: a note and why, over the gradient
auto MusicScreen::draw_empty(const float a) -> void {
    r->vgrad(0, 0, canvas_w, canvas_h, with_a(colors::bg0, a), with_a(colors::bg1, a));
    const auto cx = canvas_w / 2.f;
    text->draw(FontSize::xl, "♪", cx, 56, Align::center, with_a(colors::off, a));
    for(const auto& [c, size, y, col] : {std::tuple{&empty_t, FontSize::md, 140.f, colors::txt}, {&empty_h, FontSize::xs, 172.f, colors::sub}}) {
        const auto top = y - text->fonts[size_t(size)].ascent;
        if(c->out() > 0.003f) {
            text->draw(size, c->prev, cx, top, Align::center, with_a(col, a * c->out()));
        }
        text->draw(size, c->cur, cx, top, Align::center, with_a(col, a * c->in()));
    }
}

auto MusicScreen::render() -> void {
    if(cur.t == nullptr) {
        draw_empty(1);
        return;
    }
    render_player();
    if(const auto k = ready.value(); k < 1) {
        draw_empty(1 - k); // only while the first track fades in
    }
}

auto MusicScreen::render_player() -> void {
    const auto ke       = chg.value();
    const auto changing = chg.t < 1;

    if(album_move && bgk.t < 1) {
        draw_bg(slot ^ 1, 1);
        draw_bg(slot, bgk.value());
    } else {
        draw_bg(slot, 1);
    }
    if(album_move && changing) {
        // e: the old cover sinks back (75%, darker) sideways, the new one comes forward from the other side
        draw_art(slot ^ 1, 176 - dirn * 48 * ke, 1 - .25f * ke, 1 - ke, .45f * ke);
        draw_art(slot, 176 + dirn * 48 * (1 - ke), .75f + .25f * ke, ke, .45f * (1 - ke));
    } else {
        draw_art(slot, 176, 1, 1, 0);
    }
    if(const auto pk = pause_k.value(); pk > 0.003f) {
        batch.round_rect(176, 18, 128, 128, 6, with_a(colors::bg1, .55f * pk));
        batch.disc({240, 82}, 26, with_a(colors::bg1, .6f * pk), 32);
        batch.round_rect(230, 70, 7, 24, 2, with_a(colors::txt, pk));
        batch.round_rect(243, 70, 7, 24, 2, with_a(colors::txt, pk));
        batch.flush(*r);
    }

    if(changing) {
        draw_texts(prev, 1 - ke, -6 * ke);
        draw_texts(cur, ke, 6 * (1 - ke));
    } else {
        draw_texts(cur, 1, 0);
    }

    // position: on a change the filled part runs back to the new track's position
    const auto frac = [](const View& v) { return v.t->duration > 0 ? float(std::clamp(v.pos / v.t->duration, 0.0, 1.0)) : 0.f; };
    const auto p    = changing ? frac(prev) + (frac(cur) - frac(prev)) * ke : frac(cur);
    batch.round_rect(60, 226, 360, 4, 2, bar_track);
    if(const auto w = 360 * p; w > 0.5f) {
        batch.round_rect(60, 226, w, 4, std::min(2.f, w / 2), mix(colors::txt, colors::sub, pause_k.value()));
    }
    batch.flush(*r);
    const auto xs_top = 231.f - text->fonts[size_t(FontSize::xs)].ascent;
    const auto times  = [&](const View& v, const float a) {
        if(a > 0.003f) {
            text->draw(FontSize::xs, fmt_time(v.pos), 52, xs_top, Align::right, with_a(colors::txt, a));
            text->draw(FontSize::xs, v.len, 428, xs_top, Align::left, with_a(colors::txt, a));
        }
    };
    if(changing) {
        times(prev, 1 - ke);
        times(cur, ke);
    } else {
        times(cur, 1);
    }

    draw_pills();

    const auto ny = 258.f - text->fonts[size_t(FontSize::xs)].ascent;
    if(next.out() > 0.003f) {
        text->draw(FontSize::xs, next.prev, canvas_w / 2.f, ny, Align::center, with_a(colors::txt, .7f * next.out()));
    }
    text->draw(FontSize::xs, next.cur, canvas_w / 2.f, ny, Align::center, with_a(colors::txt, .7f * next.in()));
}
