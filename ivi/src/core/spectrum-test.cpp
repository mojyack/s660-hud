// checks the spectrum's tap and analysis (docs/music-hu.md "Spectrum")
#include <cassert>
#include <cmath>
#include <numbers>
#include <vector>

#include "sound.hpp"
#include "spectrum.hpp"

namespace {
// the band holding f (Spectrum: log-spaced 40 Hz - 16 kHz)
auto band_of(const double f) -> size_t {
    return size_t(std::log(f / 40) / std::log(16000. / 40) * Spectrum::bands);
}

// `seconds` of a stereo sine at `amp` into the tap from stream frame 0, analyzed per 1/60 s as heard
auto run(Spectrum& s, SpectrumTap& tap, const double freq, const float amp, const double seconds, const float gain = 1) -> void {
    constexpr auto step = Sound::rate / 60;
    auto           buf  = std::vector<float>(step * 2);
    for(auto at = uint64_t(0); at < uint64_t(seconds * Sound::rate); at += step) {
        for(auto i = 0; i < step; i += 1) {
            const auto v       = amp * float(std::sin(2 * std::numbers::pi * freq * double(at + uint64_t(i)) / Sound::rate));
            buf[size_t(i) * 2] = buf[size_t(i) * 2 + 1] = v;
        }
        tap.write(buf.data(), step, at);
        s.update(tap, at + step, gain, 1. / 60);
    }
}
} // namespace

auto main() -> int {
    // the tap: only what is written and still in the ring
    {
        auto tap = SpectrumTap();
        auto out = std::vector<float>(4);
        assert(!tap.read(4, out));
        const float st[8] = {1, 3, 2, 2, 5, 5, 0, 0};
        tap.write(st, 4, 0);
        assert(tap.read(4, out) && out[0] == 2 && out[1] == 2 && out[2] == 5 && out[3] == 0);
        assert(!tap.read(5, out));
        tap.write(st, 4, SpectrumTap::size + 4);
        assert(!tap.read(4, out)); // overwritten
    }
    // a 1 kHz sine: its band stands out, the far ones stay dark
    {
        auto s   = Spectrum();
        auto tap = SpectrumTap();
        s.init();
        run(s, tap, 1000, .3f, 1);
        const auto b = band_of(1000);
        assert(s.lvl[b] > .8f);
        assert(s.lvl[band_of(100)] < .05f && s.lvl[band_of(8000)] < .05f);
        assert(s.peak[b] >= s.lvl[b]);
        // the dots column over 1 kHz lights up to its level
        const auto col = size_t(double(b) / Spectrum::bands * Spectrum::cols);
        assert(s.dots[col][0] > .9f);
        // silence (gain 0): the level falls back at once, the peak marks after their hold (0.35 s + 0.7 / s)
        run(s, tap, 1000, .3f, 2.5, 0);
        assert(s.lvl[b] < .02f && s.peak[b] < .02f);
    }
    return 0;
}
