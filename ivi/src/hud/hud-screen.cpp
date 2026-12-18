#include <cmath>
#include <cstdio>

#include "../core/anim.hpp"
#include "../core/colors.hpp"
#include "hud-screen.hpp"

namespace {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
constexpr unsigned char hud_font_data[] = {
#embed "oxanium-bold.ttf"
};
#pragma clang diagnostic pop
} // namespace

const std::span<const unsigned char> hud_font = hud_font_data;

// geometry, colors and motion: docs/hud.md, var/hud-mock/gen5.py (layout), anim/hudanim.py (motion)
namespace {
constexpr auto rpm_min = 3700.f, rpm_max = 7700.f, rpm_shift = 6000.f, rpm_red = 7200.f; // the LED strip covers rpm_min..rpm_max
constexpr auto bmin = -100.f, bmax = 120.f;                                              // boost scale, kPa
constexpr auto brake_rest = 72.f;                                                        // brake pressure at rest (not pressed), kPa
constexpr auto brake_full = 10000.f;                                                     // brake pressure shown as 100 %, kPa (as the stock display: 10 MPa)
constexpr auto sw         = 2.4f;                                                        // icon stroke (1px detail is lost on the HU)

constexpr auto track     = Color{26, 36, 54};
constexpr auto panel     = Color{12, 15, 26};
constexpr auto bezel     = Color{5, 7, 12};
constexpr auto led_off   = Color{12, 17, 28};
constexpr auto sport_bg0 = Color{26, 10, 16};
constexpr auto sport_bg1 = Color{5, 2, 4};

auto clamp01(const float x) -> float {
    return std::clamp(x, 0.f, 1.f);
}
auto ease_io(float x) -> float {
    x = clamp01(x);
    return x < .5f ? 4 * x * x * x : 1 - std::pow(-2 * x + 2, 3.f) / 2;
}
auto ramp(const float t, const float start, const float dur) -> float {
    return ease_out((t - start) / dur);
}
// brake pressure (kPa) to the gauge (%): square-root scale up to 10 MPa, like the stock display
// (1 MPa at a third: a normal stop ~1.2 MPa fills a third, a hard stop ~5.5 MPa three quarters)
auto brake_scale(const float kpa) -> float {
    return std::sqrt(std::max(0.f, kpa - brake_rest) / (brake_full - brake_rest)) * 100;
}
// the sweep of the opening / Select switch: up (ease-out) 0-0.4, hold to 0.5, down (ease-in-out) to 1
auto bump(const float u) -> float {
    if(u <= 0 || u >= 1) {
        return 0;
    }
    return u < .4f ? ease_out(u / .4f) : u < .5f ? 1.f
                                                 : 1 - ease_io((u - .5f) / .5f);
}
// blue to red, half-way at 0; full blue (-) / red (+) from 60 % of the scale on
auto boost_col(const float b) -> Color {
    const auto k = std::min(1.f, (b > 0 ? b / bmax : b / bmin) / .6f);
    return mix(colors::blue, colors::red, .5f + (b > 0 ? k : -k) / 2);
}

// ---- drawing helpers ----
struct Ctx {
    Renderer&  r;
    TextCache& text;
    GeomBatch& b;

    // text over the geometry so far
    auto txt(const FontSize size, const char* s, const float x, const float base, const Align al, const Color c, const float scale = 1) -> void {
        if(c.a == 0) {
            return;
        }
        b.flush(r);
        text.draw_scaled(size, s, x, base, scale, al, c);
    }
    auto width(const FontSize size, const char* s) -> float {
        return float(text.width(size, s));
    }
};

// band between radii r0..r1 over angles a0..a1 (degrees, clockwise from +x), in pieces of <= step
auto band(GeomBatch& b, const FPoint c, const float r0, const float r1, const float a0, const float a1, const Color col, const float step = 3) -> void {
    if(a1 > a0) {
        b.arc(c, r0, r1, a0, a1, col, int((a1 - a0) / step) + 1);
    }
}

auto radial(GeomBatch& b, const FPoint c, const float r0, const float r1, const float a, const float w, const Color col) -> void {
    const auto t = a * pi_f / 180;
    b.line({c.x + r0 * std::cos(t), c.y + r0 * std::sin(t)}, {c.x + r1 * std::cos(t), c.y + r1 * std::sin(t)}, w, col);
}

// --- 20x20 icons (var/hud-mock/gen2.py), origin o, scale k ---
struct Icon {
    GeomBatch& b;
    FPoint     o;
    float      k;
    Color      c;

    auto p(const float x, const float y) const -> FPoint {
        return {o.x + x * k, o.y + y * k};
    }
    auto line(const float x0, const float y0, const float x1, const float y1) const -> void {
        b.stroke(p(x0, y0), p(x1, y1), sw * k, c);
    }
    auto arc(const float cx, const float cy, const float rad, const float a0, const float a1, const int n = 8) const -> void {
        auto prev = p(cx + rad * std::cos(a0 * pi_f / 180), cy + rad * std::sin(a0 * pi_f / 180));
        for(auto i = 1; i <= n; i += 1) {
            const auto a = (a0 + (a1 - a0) * i / n) * pi_f / 180;
            const auto q = p(cx + rad * std::cos(a), cy + rad * std::sin(a));
            b.stroke(prev, q, sw * k, c);
            prev = q;
        }
    }
    auto circle(const float cx, const float cy, const float rad) const -> void {
        b.ring(p(cx, cy), (rad - sw / 2) * k, (rad + sw / 2) * k, c, 20);
    }
    auto dot(const float cx, const float cy, const float rad) const -> void {
        b.disc(p(cx, cy), rad * k, c, 12);
    }
    auto rrect(const float x, const float y, const float w, const float h, const float rr) const -> void {
        line(x + rr, y, x + w - rr, y), line(x + w, y + rr, x + w, y + h - rr);
        line(x + w - rr, y + h, x + rr, y + h), line(x, y + h - rr, x, y + rr);
        arc(x + w - rr, y + rr, rr, -90, 0, 3), arc(x + w - rr, y + h - rr, rr, 0, 90, 3);
        arc(x + rr, y + h - rr, rr, 90, 180, 3), arc(x + rr, y + rr, rr, 180, 270, 3);
    }
    auto quad_bez(const FPoint a, const FPoint ctl, const FPoint z) const -> void {
        auto prev = a;
        for(auto i = 1; i <= 6; i += 1) {
            const auto t = i / 6.f, u = 1 - t;
            const auto q = FPoint{u * u * a.x + 2 * u * t * ctl.x + t * t * z.x, u * u * a.y + 2 * u * t * ctl.y + t * t * z.y};
            line(prev.x, prev.y, q.x, q.y);
            prev = q;
        }
    }
    auto thermo(const float x) const -> void {
        line(x, 2.5f, x, 10.5f);
        dot(x, 13, 2.8f + sw / 2);
    }
};

enum class Ico { water,
                 intake,
                 batt,
                 fuel,
                 turbo,
                 brake,
                 acc,
};

auto icon(GeomBatch& b, const Ico which, const FPoint o, const Color c, const float k = 1) -> void {
    const auto i = Icon{b, o, k, c};
    switch(which) {
    case Ico::water: // thermometer over waves
        i.thermo(10);
        i.line(10, 4.5f, 13.5f, 4.5f), i.line(10, 8, 13.5f, 8);
        for(auto n = 0; n < 4; n += 1) {
            const auto x = 1.5f + 4.2f * n;
            i.quad_bez({x, 18.5f}, {x + 2.1f, n % 2 ? 20.5f : 16.5f}, {x + 4.2f, 18.5f});
        }
        break;
    case Ico::intake: // thermometer + air flow
        i.thermo(15);
        i.line(1.5f, 5, 8, 5), i.arc(8, 3, 2, 90, -180);
        i.line(1.5f, 9.5f, 10, 9.5f);
        i.line(1.5f, 14, 8, 14), i.arc(8, 16, 2, -90, 180);
        break;
    case Ico::batt:
        i.rrect(2, 6, 16, 11, 1.5f);
        i.line(5, 3.5f, 5, 6), i.line(15, 3.5f, 15, 6);
        i.line(4.5f, 11.5f, 8.5f, 11.5f), i.line(6.5f, 9.5f, 6.5f, 13.5f), i.line(11.5f, 11.5f, 15.5f, 11.5f);
        break;
    case Ico::fuel: // pump
        i.rrect(3, 2.5f, 9, 15.5f, 1.5f);
        b.rect(o.x + 5.2f * k, o.y + 5 * k, 4.6f * k, 4 * k, c);
        i.line(12, 9, 13.5f, 9), i.arc(13.5f, 11, 2, -90, 0, 4);
        i.line(15.5f, 11, 15.5f, 15), i.arc(17, 15, 1.5f, 180, 0, 5);
        i.line(18.5f, 15, 18.5f, 7), i.line(18.5f, 7, 16, 4.5f);
        break;
    case Ico::turbo: // turbine
        i.circle(10, 10, 8);
        i.dot(10, 10, 2 + sw / 2);
        for(const auto rot : {0.f, 120.f, 240.f}) {
            const auto rr = rot * pi_f / 180;
            auto       pt = [&](const float x, const float y) {
                return FPoint{10 + (x - 10) * std::cos(rr) - (y - 10) * std::sin(rr), 10 + (x - 10) * std::sin(rr) + (y - 10) * std::cos(rr)};
            };
            // cubic 10,8 -> 14,2.4 (ctl 10,5 / 11.5,3)
            auto prev = pt(10, 8);
            for(auto s = 1; s <= 6; s += 1) {
                const auto bz = cubic_at({10, 8}, {10, 5}, {11.5f, 3}, {14, 2.4f}, s / 6.f);
                const auto q  = pt(bz.x, bz.y);
                i.line(prev.x, prev.y, q.x, q.y);
                prev = q;
            }
        }
        break;
    case Ico::brake: // wide pedal
        i.rrect(2.5f, 4, 15, 9, 2.5f);
        i.line(10, 13, 10, 18);
        break;
    case Ico::acc: // tall pedal with ribs
        i.rrect(6, 1.5f, 8, 15, 2.5f);
        i.line(8.5f, 5.5f, 11.5f, 5.5f), i.line(8.5f, 9, 11.5f, 9), i.line(8.5f, 12.5f, 11.5f, 12.5f);
        i.line(10, 16.5f, 10, 18.5f);
        break;
    }
}

// icon + value + unit (right-aligned) + range bar; dash: "--" with a full bar (fuel cut)
struct TileSpec {
    Ico         icon;
    float       v;
    const char* unit;
    float       lo, hi;
    const char* fmt;
    float       cold = -1e9, hot = 1e9;
    bool        green = false; // fuel economy: always green
};

// vs: scale of the value (the sport screen's narrow tiles)
auto tile(Ctx& c, const TileSpec& s, const float x, const float y, const float w, const float a, const float count, const float dash, const float vs = 1) -> void {
    if(a <= .003f) {
        return;
    }
    const auto vv    = s.lo + (s.v - s.lo) * count;
    const auto zone  = s.green ? colors::green : s.v >= s.hot ? colors::red
                                             : s.v < s.cold   ? colors::blue
                                                              : colors::txt;
    const auto plain = !s.green && s.v < s.hot && s.v >= s.cold;
    auto       f     = clamp01((vv - s.lo) / (s.hi - s.lo));
    f                = lerp(f, 1, dash);
    icon(c.b, s.icon, {x, y + 4}, with_a(plain ? colors::sub : zone, a));
    c.b.round_rect(x, y + 32, w, 5, 2.5f, with_a(track, a));
    if(f > 0) {
        c.b.round_rect(x, y + 32, std::max(5.f, w * f), 5, 2.5f, with_a(zone, a * .85f));
    }
    const auto uw = c.width(FontSize::hud_xs, s.unit);
    c.txt(FontSize::hud_xs, s.unit, x + w, y + 22, Align::right, with_a(colors::sub, a));
    auto buf = std::array<char, 16>();
    if(dash < .99f) {
        std::snprintf(buf.data(), buf.size(), s.fmt, vv);
        c.txt(FontSize::hud_tile, buf.data(), x + w - uw - 2, y + 22, Align::right, with_a(zone, a * (1 - dash)), vs);
    }
    if(dash > .01f) {
        c.txt(FontSize::hud_tile, "--", x + w - uw - 2, y + 22, Align::right, with_a(zone, a * dash));
    }
}

// a 0..1 alpha mask of a blurred rectangle (the LED halo), made once
auto make_glow(GLuint& tex) -> void {
    constexpr auto tw = 32, th = 40;
    // texture covers the LED (8.6 x 12 px) plus 8 px around, at about 2x
    constexpr auto lw = 8.6f + 16, lh = 12.f + 16, sigma = 2.6f;
    auto           px = std::array<uint8_t, tw * th>();
    const auto     f  = [&](const float x, const float a0, const float a1) {
        return .5f * (std::erf((x - a0) / (sigma * std::sqrt(2.f))) - std::erf((x - a1) / (sigma * std::sqrt(2.f))));
    };
    for(auto y = 0; y < th; y += 1) {
        for(auto x = 0; x < tw; x += 1) {
            const auto lx = (x + .5f) / tw * lw, ly = (y + .5f) / th * lh;
            px[y * tw + x] = uint8_t(255 * clamp01(f(lx, 8, 8 + 8.6f) * f(ly, 8, 20)));
        }
    }
    Renderer::upload(tex, tw, th, px.data(), GL_ALPHA);
}

// layout (gen5.py)
constexpr auto ring_c = FPoint{150, 174};
constexpr auto ring_r = 124.f, ring_w = 22.f, ring_a0 = 170.f, ring_a1 = 370.f;
constexpr auto gc   = FPoint{124, 150};
constexpr auto gc_r = 114.f;
struct Place {
    float x, y, w;
};
constexpr Place tile_n[4] = {{10, 220, 104}, {122, 220, 104}, {234, 220, 110}, {352, 220, 118}}; // water, intake, batt, fuel
constexpr Place tile_s[3] = {{250, 228, 72}, {330, 228, 62}, {400, 228, 72}};                    // fit "105" °C and "14.8" V at the sport value scale
constexpr Place gear_n = {338, 118, 100}, gear_s = {281, 90, 70};                                // centre x, y, size (Select ON: the next gear stays clear of the trace at y 160)
} // namespace

auto HudScreen::init(Renderer& rr, TextCache& t) -> void {
    r    = &rr;
    text = &t;
    bins.fill(-1);
    make_glow(glow);
}

auto HudScreen::deinit() -> void {
    if(glow != 0) {
        glDeleteTextures(1, &glow);
        glow = 0;
    }
}

auto HudScreen::reset_records() -> void {
    const auto going = 1 - ease_out(float((real_now - reset_at) / reset_s)); // a reset still running: from where it is
    for(auto i = 0; i < 4; i += 1) {
        maxg_old[size_t(i)] = std::max(maxg[size_t(i)], maxg_old[size_t(i)] * going);
    }
    maxg.fill(0);
    auto kw = 0.f, tq = 0.f;
    for(auto i = 0; i < int(bins.size()); i += 1) {
        if(bins[size_t(i)] >= 0) {
            tq = std::max(tq, bins[size_t(i)]);
            kw = std::max(kw, bins[size_t(i)] * (1000.f + (float(i) + .5f) * bin_rpm) * 2 * pi_f / 60000);
        }
    }
    peak_kw  = std::max(kw, peak_kw * going);
    peak_tq  = std::max(tq, peak_tq * going);
    bins_old = bins;
    bins.fill(-1);
    reset_at = real_now;
}

auto HudScreen::push(const ftavn::Rcn& c, const double t) -> void {
    const auto& prev = hist_count > 0 ? hist[(hist_head + hist_n - 1) % hist_n] : Sample{};
    auto        s    = Sample{.t = t};
    s.acc            = c.accel_pedal_position ? float(*c.accel_pedal_position) : prev.acc;
    s.brk            = c.brake_pressure ? brake_scale(float(*c.brake_pressure)) : prev.brk;
    s.rpm            = c.engine_speed ? float(*c.engine_speed) : prev.rpm;
    s.speed          = c.speed ? float(*c.speed) : prev.speed;
    s.boost          = c.boost_kpa() ? float(*c.boost_kpa()) : prev.boost;
    s.water          = c.engine_water_temperature ? float(*c.engine_water_temperature) : prev.water;
    s.intake         = c.engine_intake_temperature ? float(*c.engine_intake_temperature) : prev.intake;
    s.batt           = c.b_voltage ? float(*c.b_voltage) : prev.batt;
    s.fuel           = c.moment_fuel_consumption ? (*c.moment_fuel_consumption > 200 || *c.moment_fuel_consumption <= 0 ? -1.f : float(*c.moment_fuel_consumption)) : prev.fuel; // 204.6 / 0: fuel cut, stopped
    s.tq             = c.engine_shaft_torque ? float(*c.engine_shaft_torque) : prev.tq;
    s.sel            = c.binary_information ? c.select() : prev.sel;
    // G: the car's accelerometer (right turn: pushed left; vertical_gravity is
    // longitudinal, + when braking), low-passed: both axes jitter per sample
    const auto     gx = c.horizontal_gravity ? float(-*c.horizontal_gravity / 9.81) : prev.gx;
    const auto     gy = c.vertical_gravity ? float(-*c.vertical_gravity / 9.81) : prev.gy;
    constexpr auto gt = .2; // s, at the 10 Hz samples
    s.gx              = hist_count > 0 ? approach(prev.gx, gx, t - prev.t, gt) : gx;
    s.gy              = hist_count > 0 ? approach(prev.gy, gy, t - prev.t, gt) : gy;
    s.gst             = est.push(s.rpm, s.speed);
    s.gear            = est.gear;
    if(s.acc >= 70 && s.rpm >= 1000 && s.rpm < 8000 && s.speed > 3) {
        bins[size_t((s.rpm - 1000) / bin_rpm)] = s.tq;
    }
    // the opening, if shown (update): on an engine start, and (live) on the first
    // RCN: the HU has booted, so its screen shows it (an opening at the app's
    // start-up plays while the HDMI sink is still syncing)
    if((live && hist_count == 0) || (prev_rpm < 300 && s.rpm >= 400 && hist_count > 0)) {
        engine_start = true;
    }
    prev_rpm        = s.rpm;
    hist[hist_head] = s;
    hist_head       = (hist_head + 1) % hist_n;
    hist_count      = std::min(hist_count + 1, hist_n);
}

auto HudScreen::sample_at(const double t) const -> Sample {
    if(hist_count == 0) {
        return Sample{.t = t};
    }
    const auto at = [&](const int i) -> const Sample& { return hist[(hist_head + hist_n - hist_count + i) % hist_n]; };
    if(t <= at(0).t) {
        return at(0);
    }
    for(auto i = hist_count - 1; i > 0; i -= 1) {
        const auto& a = at(i - 1);
        const auto& b = at(i);
        if(a.t <= t && t <= b.t) {
            const auto k = b.t > a.t ? float((t - a.t) / (b.t - a.t)) : 1.f;
            auto       s = a;
            s.t          = t;
            s.acc        = lerp(a.acc, b.acc, k);
            s.brk        = lerp(a.brk, b.brk, k);
            s.rpm        = lerp(a.rpm, b.rpm, k);
            s.speed      = lerp(a.speed, b.speed, k);
            s.boost      = lerp(a.boost, b.boost, k);
            s.water      = lerp(a.water, b.water, k);
            s.intake     = lerp(a.intake, b.intake, k);
            s.batt       = lerp(a.batt, b.batt, k);
            s.fuel       = a.fuel < 0 || b.fuel < 0 ? a.fuel : lerp(a.fuel, b.fuel, k);
            s.gx         = lerp(a.gx, b.gx, k);
            s.gy         = lerp(a.gy, b.gy, k);
            s.tq         = lerp(a.tq, b.tq, k);
            return s;
        }
    }
    return at(hist_count - 1);
}

auto HudScreen::target_sport() const -> bool {
    const auto sel = hist_count > 0 ? hist[(hist_head + hist_n - 1) % hist_n].sel : false;
    return sel != select_flip;
}

// the sweep of the opening / Select switch (bump()), < 0: none
auto HudScreen::sweep_u() const -> float {
    return trans_on ? float(trans_t - .45) / .8f : open_t >= 0 ? float(open_t - .35) / .8f
                                                               : -1.f;
}

auto HudScreen::update(const double dt, const double sim_now, const bool shown) -> void {
    now = sim_now;
    real_now += dt;
    v = sample_at(now - .1); // one sample behind: values move smoothly between the 10 Hz samples

    // Select: the layout switch animates only on screen
    if(const auto tgt = target_sport(); tgt != sport) {
        if(shown) {
            trans_on   = true;
            trans_from = sport;
            trans_t    = 0;
            open_t     = -1;
        }
        sport = tgt;
    }
    if(trans_on && (trans_t += dt) > 1.3) {
        trans_on = false;
    }
    // opening: when the HUD first comes up (not live: the first RCN does it), and on an engine start while shown
    if(shown && ((!live && !shown_once && real_now < 3) || engine_start)) { // the HUD is the first screen after start-up
        start_opening();
    }
    engine_start = false;
    shown_once   = shown_once || shown;
    if(open_t >= 0 && (open_t += dt) > 1.7) {
        open_t = -1;
    }
    // the spectrum: not while waiting for the first RCN; fades in after the opening's sweep
    spectrum_k.step(!(live && hist_count == 0) && !(open_t >= 0 && open_t < 1.2), dt);

    // LEDs / pedal segments: each lamp is on or off (a lamp lights when the value reaches its whole step),
    // on and off in about 20 ms. the sweep lights them the same way.
    // over rpm_red the strip blinks on / off every 0.1 s (shift light)
    const auto bw    = bump(sweep_u());
    const auto blink = v.rpm >= rpm_red && bw == 0 && std::fmod(real_now, .2) >= .1;
    const auto lit   = (v.rpm - rpm_min) / (rpm_max - rpm_min) * 40;
    for(auto i = 0; i < 40; i += 1) {
        const auto tg = !blink && (lit >= i + 1 || bw * 40 >= i + 1) ? 1.f : 0.f;
        led[i]        = approach(led[i], tg, dt, .02f);
    }
    const auto pedal_sweep = !(trans_on && sport); // the pedal gauges are not in the layout being switched to
    for(auto [arr, val] : {std::pair{&seg_brk, v.brk}, std::pair{&seg_acc, v.acc}}) {
        const auto lv = clamp01(val / 100) * 18;
        for(auto i = 0; i < 18; i += 1) {
            const auto tg = lv >= i + 1 || (pedal_sweep && bw * 18 >= i + 1) ? 1.f : 0.f;
            (*arr)[i]     = approach((*arr)[i], tg, dt, .02f);
        }
    }

    // gear drum: roll to a newly confirmed gear; dim while unsure; a bar while stopped
    using S         = GearEstimator::State;
    const auto stop = v.gst == S::stopped || v.gear == 0;
    dash            = approach(dash, stop ? 1.f : 0.f, dt, .06f);
    if(!stop) {
        if(dash > .8f) {
            pos = pos_from = pos_to = float(v.gear), pos_t = 1;
        } else if(float(v.gear) != pos_to) {
            pos_from = pos, pos_to = float(v.gear), pos_t = 0;
        }
    }
    if(pos_t < 1) {
        pos_t = std::min(1.f, pos_t + float(dt / .25));
        pos   = lerp(pos_from, pos_to, ease_out(pos_t));
    }
    dim       = approach(dim, v.gst == S::confirmed ? 1.f : .3f, dt, .06f);
    nb        = approach(nb, v.gst == S::confirmed ? 1.f : 0.f, dt, .06f);
    fuel_dash = approach(fuel_dash, v.fuel < 0 ? 1.f : 0.f, dt, .06f);
    if(v.fuel >= 0) {
        fuel_last = v.fuel;
    }

    // G: trail of the last 1.6 s, max marks grow smoothly
    trail[trail_head]   = {v.gx, v.gy, real_now};
    trail_head          = (trail_head + 1) % trail_n;
    trail_count         = std::min(trail_count + 1, trail_n);
    const float dirs[4] = {-v.gx, v.gx, -v.gy, v.gy};
    for(auto i = 0; i < 4; i += 1) {
        if(dirs[i] > maxg[i]) {
            maxg[i] = approach(maxg[i], dirs[i], dt, .05f);
        }
    }
}

auto HudScreen::render() -> void {
    auto  c = Ctx{*r, *text, batch};
    auto& b = batch;

    // ---- per-element animation parameters ----
    const auto T       = open_t >= 0 ? std::optional(float(open_t)) : std::nullopt;
    auto       k_sport = sport ? 1.f : 0.f;
    auto       bg_k    = k_sport;
    auto       out_a   = 0.f;
    auto       in_T    = std::optional<float>();
    const auto sweep_u = this->sweep_u();
    auto       bezel_a = 1.f;
    auto       led_a   = std::array<float, 40>();
    led_a.fill(1);
    if(trans_on) {
        const auto tt = float(trans_t);
        const auto kk = ease_io((tt - .08f) / .37f);
        k_sport       = sport ? kk : 1 - kk;
        bg_k          = sport ? ramp(tt, 0, .4f) : 1 - ramp(tt, 0, .4f);
        out_a         = 1 - ramp(tt, 0, .22f);
        if(tt >= .25f) {
            in_T = tt - .25f;
        }
    } else if(T) {
        in_T    = *T;
        bezel_a = ramp(*T, 0, .2f);
        for(auto i = 0; i < 40; i += 1) {
            led_a[i] = ramp(*T, .25f * i / 40, .12f);
        }
    }
    const auto bw    = bump(sweep_u);
    const auto build = [](const std::optional<float> tb, const float start, const float dur) { return tb ? ramp(*tb, start, dur) : 1.f; };

    // ---- background ----
    r->vgrad(0, 0, canvas_w, canvas_h, colors::bg0, colors::bg1);
    if(bg_k > 0) {
        r->vgrad(0, 0, canvas_w, canvas_h, with_a(sport_bg0, bg_k), with_a(sport_bg1, bg_k));
    }
    // theme glow: the accent rises from the bottom, fading out at 40 % of the height
    {
        constexpr auto glow_h = canvas_h * .6f;
        const auto     ac     = mix(colors::cyan, colors::red, bg_k);
        r->vgrad(0, canvas_h - glow_h, canvas_w, glow_h, with_a(ac, 0), with_a(ac, .25f));
        if(spectrum != nullptr) {
            spectrum_layer.draw(*spectrum, *r, b, ac, spectrum_k.value(), {});
        }
    }
    if(live && hist_count == 0) {
        return; // no RCN yet: nothing but the background
    }

    // ---- rpm LED strip (3700-7700 rpm, 100 rpm each): the sweep lights it up and back; over 7200 rpm it blinks (shift light) ----
    {
        constexpr auto x = 12.f, y = 7.f, w = 456.f, h = 12.f, gap = 3.f;
        constexpr auto lw = (w - gap * 39) / 40;
        b.round_rect(x - 4, y - 3, w + 8, h + 6, 4, with_a(bezel, bezel_a));
        auto cols = std::array<Color, 40>();
        for(auto i = 0; i < 40; i += 1) {
            const auto r0 = rpm_min + (rpm_max - rpm_min) * (i + 1) / 40; // the rpm it lights at
            cols[i]       = r0 <= rpm_shift ? colors::cyan : r0 <= rpm_red ? colors::orange
                                                                           : colors::red;
            const auto lx = x + i * (lw + gap);
            b.round_rect(lx, y, lw, h, 2, with_a(mix(led_off, cols[i], .22f), led_a[i]));
            b.round_rect(lx + 1, y + 1, lw - 2, h - 2, 1.5f, with_a(mix(led_off, cols[i], .12f), led_a[i]));
        }
        b.flush(*r);
        for(auto i = 0; i < 40; i += 1) { // halo (pre-blurred sprite)
            if(led[i] > .01f) {
                b.sprite(x + i * (lw + gap) - 8, y - 8, lw + 16, h + 16, with_a(cols[i], led[i] * .9f));
            }
        }
        b.flush(*r, glow);
        for(auto i = 0; i < 40; i += 1) {
            if(led[i] > .01f) {
                b.round_rect(x + i * (lw + gap), y, lw, h, 2, with_a(cols[i], led[i]));
            }
        }
        b.flush(*r);
    }

    auto buf = std::array<char, 16>();

    // ---- Select OFF only: boost ring, pedal gauges, separator, fuel economy ----
    const auto normal_only = [&](const float am, const std::optional<float> tb, const bool leaving) {
        if(am <= .003f) {
            return;
        }
        auto boost = v.boost;
        if(!leaving) {
            // the sweep starts at the bottom of the scale (waiting there while the ring is drawn),
            // goes up to the top with the LEDs and comes back to the value
            if(bw > 0) {
                boost = sweep_u < .4f ? lerp(bmin, bmax, ease_io(sweep_u / .4f)) : sweep_u < .5f ? bmax
                                                                                                 : lerp(bmax, boost, ease_io((sweep_u - .5f) / .5f));
            } else if(tb && sweep_u <= 0) {
                boost = bmin;
            }
        }
        const auto reveal = leaving ? 1.f : build(tb, .05f, .4f);
        const auto ra     = am * (leaving ? 1.f : build(tb, 0, .15f));
        const auto sc     = leaving ? 1 - .08f * (1 - am) : 1.f;
        const auto rr = ring_r * sc, rw = ring_w * sc;
        const auto ae  = ring_a0 + (ring_a1 - ring_a0) * reveal;
        const auto ang = [](const float bv) { return ring_a0 + (ring_a1 - ring_a0) * (bv - bmin) / (bmax - bmin); };
        if(ra > .003f) {
            band(b, ring_c, rr - rw / 2 - 3, rr + rw / 2 + 3, ring_a0, ae, with_a(panel, ra));
            band(b, ring_c, rr + rw / 2 + 2, rr + rw / 2 + 4, ring_a0, ae, with_a(colors::dim, ra));
            band(b, ring_c, rr - rw / 2 - 4, rr - rw / 2 - 2, ring_a0, ae, with_a(colors::dim, ra));
            radial(b, ring_c, rr - rw / 2 - 3, rr + rw / 2 + 3, ring_a0, 2, with_a(colors::dim, ra));
            if(reveal >= 1) {
                radial(b, ring_c, rr - rw / 2 - 3, rr + rw / 2 + 3, ring_a1, 2, with_a(colors::dim, ra));
            }
            const auto z = ang(0), bv = ang(std::clamp(boost, bmin, bmax));
            const auto lo = std::min(z, bv), hi = std::min(std::max(z, bv), ae);
            for(auto a = lo; a < hi; a += 2) { // colour by position on the scale (pieces must not overlap: alpha)
                const auto a1  = std::min(hi, a + 2);
                const auto val = bmin + (bmax - bmin) * ((a + a1) / 2 - ring_a0) / (ring_a1 - ring_a0);
                band(b, ring_c, rr - rw / 2, rr + rw / 2, a, a1, with_a(boost_col(val), ra), 3);
            }
            for(const auto k : {-50.f, 50.f, 100.f}) {
                if(ang(k) <= ae) {
                    radial(b, ring_c, rr - rw / 2, rr + rw / 2, ang(k), 2, with_a(bezel, ra * .7f));
                }
            }
            if(z <= ae) {
                radial(b, ring_c, rr - rw / 2 - 5, rr + rw / 2 + 5, z, 3, with_a(colors::txt, ra));
            }
            if(std::abs(bv - z) > .5f && bv <= ae) {
                radial(b, ring_c, rr - rw / 2, rr + rw / 2, bv, 3, with_a(colors::txt, ra));
            }
        }
        // readout
        if(const auto rda = am * (leaving ? 1.f : build(tb, .15f, .2f)); rda > .003f) {
            const auto bc = boost_col(boost);
            icon(b, Ico::turbo, {ring_c.x - 16 * sc, ring_c.y - 84 * sc}, with_a(bc, rda), 1.6f * sc);
            std::snprintf(buf.data(), buf.size(), "%+d", int(std::lround(boost)));
            c.txt(FontSize::hud_boost, buf.data(), ring_c.x, ring_c.y - 6 * sc, Align::center, with_a(bc, rda), sc);
            c.txt(FontSize::hud_xs, "kPa", ring_c.x, ring_c.y + 14 * sc, Align::center, with_a(colors::sub, rda), sc);
        }
        // pedal gauges (brake left, accelerator right, as the pedals are)
        const auto pa = am * (leaving ? 1.f : build(tb, .1f, .3f));
        if(pa > .003f) {
            const auto dx = leaving ? 20 * (1 - am) : 0.f;
            const auto dy = leaving ? 0.f : 8 * (1 - build(tb, .1f, .3f));
            for(const auto& [px, segs, col, ico, on] : {std::tuple{400.f, &seg_brk, colors::red, Ico::brake, v.brk > 1},
                                                        std::tuple{442.f, &seg_acc, colors::green, Ico::acc, v.acc > 1}}) {
                constexpr auto n = 18;
                constexpr auto y = 32.f, w = 24.f, h = 144.f, gap = 3.f;
                const auto     sh = (h - gap * (n - 1)) / n;
                for(auto i = 0; i < n; i += 1) {
                    const auto yy = y + dy + h - (i + 1) * sh - i * gap;
                    b.round_rect(px + dx, yy, w, sh, 1.5f, with_a(track, pa));
                    const auto lv = (*segs)[i];
                    if(lv > .01f) {
                        b.round_rect(px + dx, yy, w, sh, 1.5f, with_a(col, pa * lv * (.45f + .55f * i / (n - 1))));
                    }
                }
                icon(b, ico, {px + dx + w / 2 - 10, y + dy + h + 8}, with_a(on ? col : colors::sub, pa));
            }
        }
        // separator: grows from the centre
        const auto sep = leaving ? 1.f : build(tb, .15f, .35f);
        b.rect(240 - 230 * sep, 211, 460 * sep, 2, with_a(colors::dim, am));
        // fuel economy (fuel cut / stopped: "--" and a full bar)
        const auto fa  = leaving ? 1.f : build(tb, .38f, .3f);
        const auto cnt = T && !leaving ? ramp(*T, .5f, .6f) : 1.f;
        const auto fy  = tile_n[3].y + 8 * (1 - fa) + (leaving ? 8 * (1 - am) : 0);
        tile(c, {Ico::fuel, v.fuel >= 0 ? v.fuel : fuel_last, "km/L", 0, 30, "%.1f", -1e9f, 1e9f, true}, tile_n[3].x, fy, tile_n[3].w, am * fa, cnt, fuel_dash);
        b.flush(*r);
    };

    // ---- Select ON only: G circle + value, power chart, pedal trace ----
    const auto sport_only = [&](const float am, const std::optional<float> tb, const bool leaving) {
        if(am <= .003f) {
            return;
        }
        const auto ga    = leaving ? 1.f : build(tb, 0, .35f);
        const auto grow  = leaving ? 1 - .1f * (1 - am) : lerp(.6f, 1, ga);
        const auto scale = leaving ? grow : lerp(.92f, 1, ga);
        const auto a     = am * ga;
        if(a > .003f) {
            const auto rr = gc_r * scale, sc = rr / 1.2f;
            b.disc(gc, rr, with_a(panel, a), 64);
            for(const auto f : {.5f, 1.f}) {
                const auto rad = sc * f * grow;
                b.ring(gc, rad - 1, rad + 1, with_a(colors::dim, a), 64);
            }
            b.rect(gc.x - rr * grow, gc.y - .75f, 2 * rr * grow, 1.5f, with_a(colors::dim, a));
            b.rect(gc.x - .75f, gc.y - rr * grow, 1.5f, 2 * rr * grow, with_a(colors::dim, a));
            if(!leaving && bw > 0 && sweep_u > 0) { // the sweep: a ring spreading out
                const auto pu = sweep_u * 1.25f;
                if(pu < 1) {
                    const auto rad = rr * ease_out(pu);
                    b.ring(gc, std::max(0.f, rad - 1.5f), rad + 1.5f, with_a(colors::red, a * (1 - pu) * .8f), 64);
                }
            }
            // trail (last 1.6 s), max marks, the dot
            const auto gp = [&](const float x, const float y) {
                return FPoint{gc.x + std::clamp(x, -1.15f, 1.15f) * sc, gc.y + std::clamp(y, -1.15f, 1.15f) * sc};
            };
            auto prev = std::optional<FPoint>();
            for(auto i = 0; i < trail_count; i += 1) {
                const auto& p   = trail[(trail_head + trail_n - trail_count + i) % trail_n];
                const auto  age = float(real_now - p.t);
                const auto  q   = gp(p.x, p.y);
                if(age < 1.6f && prev) {
                    b.line(*prev, q, 3, with_a(colors::red, a * (1 - age / 1.6f) * .85f));
                }
                prev = q;
            }
            // a reset: the old marks slide to the center and fade (unless the new maximum is past them)
            const auto going = 1 - ease_out(float((real_now - reset_at) / reset_s));
            for(auto i = 0; i < 4; i += 1) {
                const auto old = maxg_old[size_t(i)] * going;
                const auto val = std::max(maxg[size_t(i)], old);
                const auto ma  = a * (old > maxg[size_t(i)] ? going : 1.f);
                if(val < .05f) {
                    continue;
                }
                constexpr float dx[] = {-1, 1, 0, 0}, dy[] = {0, 0, -1, 1}; // left, right, up, down
                const auto      side = i < 2;
                const auto      m    = gp(dx[i] * val, dy[i] * val);
                if(side) {
                    b.rect(m.x - 1.2f, m.y - 6, 2.4f, 12, with_a(colors::txt, ma));
                } else {
                    b.rect(m.x - 6, m.y - 1.2f, 12, 2.4f, with_a(colors::txt, ma));
                }
            }
            const auto dot = gp(v.gx, v.gy);
            b.disc(dot, 9.5f, with_a(colors::red, a), 20);
            b.disc(dot, 6.5f, with_a(colors::txt, a), 20);
            // labels inside their rings (outside, "1G" would run over the circle's edge)
            c.txt(FontSize::hud_xs, ".5", gc.x + sc * .5f * grow - 3, gc.y - 4, Align::right, with_a(colors::off, a));
            c.txt(FontSize::hud_xs, "1G", gc.x + sc * grow - 3, gc.y - 4, Align::right, with_a(colors::off, a));
        }
        if(const auto va = am * (leaving ? 1.f : build(tb, .45f, .25f)); va > .003f) {
            std::snprintf(buf.data(), buf.size(), "%.2f", std::hypot(v.gx, v.gy));
            c.txt(FontSize::hud_g, buf.data(), 10, 46, Align::left, with_a(colors::txt, va));
            c.txt(FontSize::hud_xs, "G", 12 + c.width(FontSize::hud_g, buf.data()), 46, Align::left, with_a(colors::sub, va));
        }
        // power chart: torque (grey) and power (red) at full load, per rpm
        const auto ca = leaving ? 1.f : build(tb, .12f, .3f);
        if(const auto pa = am * ca; pa > .003f) {
            const auto     dx = 16 * (1 - ca) + (leaving ? 16 * (1 - am) : 0);
            constexpr auto y = 28.f, w = 154.f, h = 126.f;
            const auto     x = 318 + dx;
            // plot y0..y1: 0-120 Nm = 0-60 kW
            constexpr auto y0 = y + 30, y1 = y + h - 18;
            const auto     rx = [&](const float rpm) { return x + 6 + (w - 12) * (rpm - 1000) / 7000; };
            const auto     ty = [&](const float nm) { return y1 - (y1 - y0) * nm / 120; };
            const auto     py = [&](const float kw) { return ty(kw * 2); };
            b.round_rect(x, y, w, h, 4, with_a(panel, pa));
            for(auto k = 2; k <= 8; k += 2) {
                b.rect(rx(k * 1000.f) - .75f, y0, 1.5f, y1 - y0, with_a(colors::dim, pa));
            }
            for(auto k = 0; k <= 3; k += 1) {
                b.rect(rx(1000), ty(k * 40.f) - .75f, rx(8000) - rx(1000), 1.5f, with_a(colors::dim, pa));
            }
            // a reset: the old points fade, the peaks count down to the new ones
            const auto going = 1 - ease_out(float((real_now - reset_at) / reset_s));
            auto       mtq = peak_tq * going, mkw = peak_kw * going;
            for(const auto& [bs, ba] : {std::pair{&bins_old, pa * going}, std::pair{&bins, pa}}) {
                if(ba < .003f) {
                    continue;
                }
                for(auto i = 0; i < int(bs->size()); i += 1) {
                    const auto nm = (*bs)[size_t(i)];
                    if(nm < 0) {
                        continue;
                    }
                    const auto rpm = 1000.f + (float(i) + .5f) * bin_rpm;
                    const auto kw  = nm * rpm * 2 * pi_f / 60000;
                    if(bs == &bins) {
                        mtq = std::max(mtq, nm), mkw = std::max(mkw, kw);
                    }
                    b.rect(rx(rpm) - 1.5f, ty(nm) - 1.5f, 3, 3, with_a(colors::sub, ba));
                    b.rect(rx(rpm) - 1.5f, py(kw) - 1.5f, 3, 3, with_a(colors::red, ba));
                }
            }
            const auto tq = std::max(0.f, v.tq), kw = tq * v.rpm * 2 * pi_f / 60000;
            if(v.rpm >= 1000 && v.rpm <= 8000) {
                const auto cx = rx(v.rpm);
                b.rect(cx - 1, y0, 2, y1 - y0, with_a(colors::txt, pa * .5f));
                b.disc({cx, ty(tq)}, 4.5f, with_a(colors::txt, pa), 12);
                b.disc({cx, py(kw)}, 5.5f, with_a(colors::txt, pa), 12);
                b.disc({cx, py(kw)}, 3.5f, with_a(colors::red, pa), 12);
            }
            for(auto k = 2; k <= 8; k += 2) {
                std::snprintf(buf.data(), buf.size(), "%d", k);
                c.txt(FontSize::hud_xs, buf.data(), rx(k * 1000.f), y + h - 4, Align::center, with_a(colors::off, pa));
            }
            // the peaks on top
            std::snprintf(buf.data(), buf.size(), "%.1f", mkw);
            auto tx = x + 8;
            c.txt(FontSize::hud_kw, buf.data(), tx, y + 20, Align::left, with_a(colors::red, pa));
            tx += c.width(FontSize::hud_kw, buf.data()) + 2;
            c.txt(FontSize::hud_xs, "kW", tx, y + 20, Align::left, with_a(colors::sub, pa));
            tx += c.width(FontSize::hud_xs, "kW") + 8;
            std::snprintf(buf.data(), buf.size(), "%.0f", mtq);
            c.txt(FontSize::hud_kw, buf.data(), tx, y + 20, Align::left, with_a(colors::txt, pa));
            tx += c.width(FontSize::hud_kw, buf.data()) + 2;
            c.txt(FontSize::hud_xs, "Nm", tx, y + 20, Align::left, with_a(colors::sub, pa));
            // the current values in the plot's bottom right, where no full-load dot comes
            std::snprintf(buf.data(), buf.size(), "%.0f", tq);
            tx = rx(8000) - 2;
            c.txt(FontSize::hud_xs, buf.data(), tx, y1 - 4, Align::right, with_a(colors::txt, pa));
            tx -= c.width(FontSize::hud_xs, "000") + 8; // up to 3 digits: the power stays put
            std::snprintf(buf.data(), buf.size(), "%.1f", kw);
            c.txt(FontSize::hud_xs, buf.data(), tx, y1 - 4, Align::right, with_a(colors::red, pa));
        }
        // pedal trace: the last 10 s, accelerator (green) and brake (red)
        const auto ta = leaving ? 1.f : build(tb, .2f, .3f);
        if(const auto pa = am * ta; pa > .003f) {
            const auto     dx = 16 * (1 - ta) + (leaving ? 16 * (1 - am) : 0);
            constexpr auto y = 160.f, w = 222.f, h = 60.f;
            const auto     x  = 250 + dx;
            const auto     y0 = y + 6, y1 = y + h - 4;
            const auto     t1 = now - .1;
            const auto     px = [&](const double t) { return float(x + 4 + (w - 8) * (1 - (t1 - t) / 10)); };
            const auto     py = [&](const float val) { return y1 - (y1 - y0) * clamp01(val / 100); };
            b.round_rect(x, y, w, h, 4, with_a(panel, pa));
            for(const auto& [key, col, op] : {std::tuple{0, colors::green, .25f}, std::tuple{1, colors::red, .35f}}) {
                auto prev = std::optional<FPoint>();
                for(auto i = 0; i <= hist_count; i += 1) {
                    auto s = i < hist_count ? hist[(hist_head + hist_n - hist_count + i) % hist_n] : v;
                    if(i < hist_count && (s.t < t1 - 10 || s.t > t1)) {
                        continue;
                    }
                    if(i == hist_count) {
                        s.t = t1;
                    }
                    const auto q = FPoint{px(s.t), py(key ? s.brk : s.acc)};
                    if(prev) {
                        b.quad({prev->x, y1}, *prev, q, {q.x, y1}, with_a(col, pa * op));
                        b.line(*prev, q, 2.4f, with_a(col, pa));
                    }
                    prev = q;
                }
            }
        }
        b.flush(*r);
    };

    if(trans_on) {
        if(!trans_from) {
            normal_only(out_a, std::nullopt, true);
            if(in_T) {
                sport_only(1, in_T, false);
            }
        } else {
            sport_only(out_a, std::nullopt, true);
            if(in_T) {
                normal_only(1, in_T, false);
            }
        }
    } else if(sport) {
        sport_only(1, in_T, false);
    } else {
        normal_only(1, in_T, false);
    }

    // ---- shared: gear drum, temperature / voltage tiles (move between the layouts) ----
    {
        const auto gx = lerp(gear_n.x, gear_s.x, k_sport), gy = lerp(gear_n.y, gear_s.y, k_sport), gs = lerp(gear_n.w, gear_s.w, k_sport);
        const auto accent = mix(colors::cyan, colors::red, k_sport);
        auto       p = pos, n = nb, d = dim, ds = dash;
        if(T && bw > 0) { // opening: the drum spins up to 6 and back with the sweep
            p = lerp(pos, 6, bw), n = lerp(nb, 1, std::min(1.f, bw * 3)), d = 1, ds = dash * (1 - std::min(1.f, bw * 4));
        }
        const auto ga = T ? ramp(*T, .1f, .25f) : 1.f;
        const auto lw = gs * .42f;
        for(const auto yy : {gy - gs * .5f, gy + gs * .5f}) {
            b.rect(gx - lw, yy - 1, 2 * lw, 2, with_a(accent, ga * .35f * (1 - ds * .6f)));
        }
        if(ds > .01f) { // stopped: a short bar instead of a number
            b.round_rect(gx - gs * .2f, gy - gs * .05f, gs * .4f, gs * .1f, gs * .05f, with_a(colors::sub, ga * ds * .8f));
        }
        b.flush(*r);
        for(auto g = 1; g <= 6; g += 1) {
            const auto o = g - p, a = std::abs(o);
            if(a > 1.6f) {
                continue;
            }
            const auto fs    = gs * (1 - .58f * std::min(1.f, a));
            const auto ycen  = gy + std::copysign(std::min(a, 1.f) * gs * .7f + std::max(0.f, a - 1) * gs * .4f, o);
            auto       alpha = a <= 1 ? (1 - a) * d + a * .22f * n : .22f * n * clamp01((1.6f - a) / .6f);
            alpha *= (1 - ds) * ga;
            if(alpha < .01f) {
                continue;
            }
            buf[0] = char('0' + g), buf[1] = 0;
            c.txt(FontSize::hud_gear, buf.data(), gx, ycen + fs * 40 / 104, Align::center, with_a(colors::txt, alpha), fs / 104);
        }
        const auto     cnt      = T ? ramp(*T, .5f, .6f) : 1.f;
        const TileSpec specs[3] = {{Ico::water, v.water, "°C", 40, 120, "%.0f", 60, 105},
                                   {Ico::intake, v.intake, "°C", 0, 80, "%.0f", -1e9f, 60},
                                   {Ico::batt, v.batt, "V", 11, 15, "%.1f", 12.2f, 1e9f}};
        for(auto i = 0; i < 3; i += 1) {
            const auto ta = T ? ramp(*T, .2f + .06f * i, .3f) : 1.f;
            tile(c, specs[i], lerp(tile_n[i].x, tile_s[i].x, k_sport), lerp(tile_n[i].y, tile_s[i].y, k_sport) + 8 * (1 - ta),
                 lerp(tile_n[i].w, tile_s[i].w, k_sport), ta, cnt, 0, lerp(1.f, .85f, k_sport));
        }
        b.flush(*r);
    }
}
