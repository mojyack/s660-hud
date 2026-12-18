#include "spectrum.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

#include "sound.hpp"

namespace {
constexpr auto f_lo = 40.f, f_hi = 16000.f;
constexpr auto db_lo = -45.f, db_hi = -15.f; // -> 0..1 (after the tilt)

// a quad with a vertical gradient
auto gquad(GeomBatch& b, const float x0, const float y0, const float x1, const float y1, const Color top, const Color bot) -> void {
    const auto t    = top.fcolor();
    const auto c    = bot.fcolor();
    const auto base = int(b.v.size());
    b.v.push_back({{x0, y0}, t, {0, 0}});
    b.v.push_back({{x1, y0}, t, {0, 0}});
    b.v.push_back({{x1, y1}, c, {0, 0}});
    b.v.push_back({{x0, y1}, c, {0, 0}});
    b.idx.insert(b.idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
}
} // namespace

auto SpectrumTap::write(const float* const stereo, const int frames, const uint64_t at) -> void {
    auto l = std::lock_guard(lock);
    for(auto i = 0; i < frames; i += 1) {
        ring[(at + uint64_t(i)) % size] = (stereo[i * 2] + stereo[i * 2 + 1]) * .5f;
    }
    written = at + uint64_t(frames);
}

auto SpectrumTap::read(const uint64_t end, const std::span<float> out) -> bool {
    auto l = std::lock_guard(lock);
    if(end < out.size() || end > written || written - end + out.size() > size) {
        return false;
    }
    const auto first = end - out.size();
    for(auto i = size_t(0); i < out.size(); i += 1) {
        out[i] = ring[(first + i) % size];
    }
    return true;
}

auto Spectrum::init() -> void {
    for(auto i = 0; i < fft_n; i += 1) {
        window[size_t(i)]  = .5f - .5f * std::cos(2 * std::numbers::pi_v<float> * float(i) / (fft_n - 1));
        const auto a       = -2 * std::numbers::pi * i / fft_n;
        twiddle[size_t(i)] = {float(std::cos(a)), float(std::sin(a))};
    }
    for(auto b = 0; b <= bands; b += 1) {
        const auto f    = f_lo * std::pow(f_hi / f_lo, float(b) / bands);
        edge[size_t(b)] = int(f * fft_n / Sound::rate);
    }
    for(auto b = 0; b < bands; b += 1) {
        // +3 dB / octave around 1 kHz: music falls about that much toward the treble
        const auto fc   = f_lo * std::pow(f_hi / f_lo, (b + .5f) / bands);
        tilt[size_t(b)] = 3 * std::log2(fc / 1000);
    }
}

auto Spectrum::fft() -> void {
    for(auto i = 1, j = 0; i < fft_n; i += 1) {
        auto bit = fft_n >> 1;
        for(; (j & bit) != 0; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if(i < j) {
            std::swap(buf[size_t(i)], buf[size_t(j)]);
        }
    }
    for(auto len = 2; len <= fft_n; len <<= 1) {
        const auto step = fft_n / len;
        for(auto i = 0; i < fft_n; i += len) {
            for(auto j = 0; j < len / 2; j += 1) {
                const auto u                 = buf[size_t(i + j)];
                const auto v                 = buf[size_t(i + j + len / 2)] * twiddle[size_t(j * step)];
                buf[size_t(i + j)]           = u + v;
                buf[size_t(i + j + len / 2)] = u - v;
            }
        }
    }
}

auto Spectrum::reset() -> void {
    lvl.fill(0), peak.fill(0), slow.fill(0), hold.fill(0);
    for(auto& c : dots) {
        c.fill(0);
    }
}

auto Spectrum::update(SpectrumTap& tap, const uint64_t heard, const float gain, const double dt) -> void {
    target.fill(0);
    if(gain > 0 && tap.read(heard, pcm)) {
        for(auto i = 0; i < fft_n; i += 1) {
            buf[size_t(i)] = pcm[size_t(i)] * gain * window[size_t(i)];
        }
        fft();
        for(auto b = 0; b < bands; b += 1) {
            const auto i0 = edge[size_t(b)];
            const auto i1 = std::max(edge[size_t(b + 1)], i0 + 1);
            auto       p  = 0.f;
            for(auto i = i0; i < i1; i += 1) {
                p = std::max(p, std::norm(buf[size_t(i)]));
            }
            const auto amp    = std::sqrt(p) / (fft_n / 4); // a full-scale sine: 1
            const auto db     = 20 * std::log10(amp + 1e-9f) + tilt[size_t(b)];
            target[size_t(b)] = std::clamp((db - db_lo) / (db_hi - db_lo), 0.f, 1.f);
        }
    }
    const auto fdt = float(dt);
    const auto atk = 1 - std::exp(-fdt / .03f), rel = 1 - std::exp(-fdt / .22f), sl = 1 - std::exp(-fdt / .6f);
    for(auto b = 0uz; b < bands; b += 1) {
        auto& l = lvl[b];
        l += (target[b] - l) * (target[b] > l ? atk : rel);
        slow[b] += (l - slow[b]) * sl;
        if(l >= peak[b]) {
            peak[b] = l;
            hold[b] = .35f;
        } else if((hold[b] -= fdt) < 0) {
            peak[b] = std::max(l, peak[b] - fdt * .7f);
        }
    }
    // dots: each on or off, switching with τ 20 ms
    const auto k = 1 - std::exp(-fdt / .02f);
    for(auto c = 0; c < cols; c += 1) {
        const auto v = band_at((c + .5f) / cols, lvl);
        for(auto r = 0; r < rows; r += 1) {
            auto& d = dots[size_t(c)][size_t(r)];
            d += ((v >= float(r + 1) / rows ? 1.f : 0.f) - d) * k;
        }
    }
}

// 0..1 across the bands, interpolated
auto Spectrum::band_at(const float u, const std::array<float, bands>& src) const -> float {
    const auto x = std::clamp(u * bands - .5f, 0.f, bands - 1.f);
    const auto i = int(x);
    const auto f = x - float(i);
    return src[size_t(i)] * (1 - f) + src[size_t(std::min(i + 1, bands - 1))] * f;
}

auto Spectrum::draw(const SpectrumStyle st, const Renderer& r, GeomBatch& b, const Color c, const float a, const Layout& lay) const -> void {
    constexpr auto W = float(canvas_w), H = float(canvas_h);
    if(st == SpectrumStyle::off || a <= 0.003f) {
        return;
    }
    switch(st) {
    case SpectrumStyle::bars: {
        // 48 bars from the bottom edge, a thin peak mark above each
        constexpr auto n     = 48;
        constexpr auto pitch = W / n, bw = pitch - 3;
        const auto     hmax = 150 * lay.hs;
        for(auto i = 0; i < n; i += 1) {
            const auto u = (i + .5f) / n;
            const auto v = band_at(u, lvl);
            const auto x = i * pitch + 1.5f;
            gquad(b, x, H - v * hmax, x + bw, H, with_a(c, a * (.05f + .1f * v)), with_a(c, a * .2f));
            if(const auto pk = band_at(u, peak) * hmax; pk > 2) {
                b.rect(x, H - pk - 3, bw, 1.5f, with_a(c, a * .26f));
            }
        }
    } break;
    case SpectrumStyle::wave: {
        // a filled curve, a slower one behind it
        constexpr auto n    = 97;
        const auto     hmax = 130 * lay.hs;
        auto           p    = std::array<FPoint, n>();
        for(auto pass = 0; pass < 2; pass += 1) {
            const auto& src = pass == 0 ? slow : lvl;
            const auto  sc  = pass == 0 ? 1.15f : 1.f;
            for(auto i = 0; i < n; i += 1) {
                const auto u = float(i) / (n - 1);
                p[size_t(i)] = {u * W, H - 4 - band_at(u, src) * hmax * sc};
            }
            const auto top = with_a(c, a * (pass == 0 ? .07f : .17f)).fcolor();
            const auto bot = with_a(c, a * .03f).fcolor();
            for(auto i = 0uz; i + 1 < n; i += 1) {
                const auto base = int(b.v.size());
                b.v.push_back({p[i], top, {0, 0}});
                b.v.push_back({p[i + 1], top, {0, 0}});
                b.v.push_back({{p[i + 1].x, H}, bot, {0, 0}});
                b.v.push_back({{p[i].x, H}, bot, {0, 0}});
                b.idx.insert(b.idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
            }
            b.flush(r);
        }
        b.polyline(p.data(), n, 1.4f, with_a(c, a * .3f));
    } break;
    case SpectrumStyle::dots: {
        // an LED matrix like the HUD's rpm strip: each dot on or off
        constexpr auto x0 = 12.f, w = 456.f, gap = 3.f, dh = 5.f, rg = 3.f;
        constexpr auto dw = (w - gap * (cols - 1)) / cols;
        const auto     nr = int(rows * lay.hs + .5f);
        for(auto col = 0; col < cols; col += 1) {
            for(auto row = 0; row < nr; row += 1) {
                const auto on = dots[size_t(col)][size_t(row)];
                const auto rk = 1 - float(row) / rows * .5f;                                                                  // dimmer toward the top
                b.rect(x0 + col * (dw + gap), H - 10 - dh - row * (dh + rg), dw, dh, with_a(c, a * (.035f + .2f * on * rk))); // plain: 560 of them
            }
        }
    } break;
    case SpectrumStyle::mirror: {
        // bars up and down from a line: the lows in the middle (or next to the gap), the highs at the edges
        constexpr auto n     = 64;
        constexpr auto pitch = W / n, bw = pitch - 3;
        const auto     hmax = 84 * lay.hs;
        const auto     gap  = lay.gap_x1 > lay.gap_x0;
        for(auto i = 0; i < n; i += 1) {
            const auto xc = (i + .5f) * pitch;
            auto       d  = std::abs(xc - W / 2) / (W / 2);
            if(gap) {
                if(xc > lay.gap_x0 && xc < lay.gap_x1) {
                    continue;
                }
                d = xc < lay.gap_x0 ? (lay.gap_x0 - xc) / lay.gap_x0 : (xc - lay.gap_x1) / (W - lay.gap_x1);
            }
            const auto h = std::max(1.f, band_at(d, lvl) * hmax);
            const auto x = i * pitch + 1.5f;
            gquad(b, x, lay.my - h, x + bw, lay.my, with_a(c, 0), with_a(c, a * .2f));
            gquad(b, x, lay.my, x + bw, lay.my + h, with_a(c, a * .2f), with_a(c, 0));
        }
    } break;
    case SpectrumStyle::off:
        break;
    }
    b.flush(r);
}
