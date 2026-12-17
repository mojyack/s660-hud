#pragma once
#include <array>
#include <complex>
#include <cstdint>
#include <mutex>
#include <span>

#include "anim.hpp"
#include "render/renderer.hpp"

// The spectrum of the music being heard, drawn faintly behind the HUD and the
// music screen (docs/music-hu.md "Spectrum"). The audio thread copies the music
// it outputs into SpectrumTap; the main thread analyzes the frames being heard
// (Spectrum) and each screen draws it in its style (SpectrumLayer).
enum class SpectrumStyle {
    off,
    bars,
    wave,
    dots,
    mirror,
};
constexpr auto spectrum_style_names = std::array{"off", "bars", "wave", "dots", "mirror"};

// the music output, mono, by stream frame
struct SpectrumTap {
    static constexpr auto size = 16384; // > the device buffer + a period + the window

    // audio thread: `frames` stereo frames, the first being stream frame `at`
    auto write(const float* stereo, int frames, uint64_t at) -> void;
    // main thread: the out.size() frames before stream frame `end` (false: not written yet)
    auto read(uint64_t end, std::span<float> out) -> bool;

  private:
    std::mutex              lock;
    std::array<float, size> ring    = {};
    uint64_t                written = 0; // frames ever, the next being stream frame `written`
};

struct Spectrum {
    static constexpr auto fft_n = 2048;
    static constexpr auto bands = 64;           // log-spaced, 40 Hz - 16 kHz
    static constexpr auto cols = 40, rows = 14; // the dots

    std::array<float, bands>                  lvl = {}, peak = {}, slow = {};
    std::array<std::array<float, rows>, cols> dots = {};

    // where it is drawn: height scale; the mirror's center line, and the span
    // (x) it leaves free (the music screen's cover), else the middle of the screen
    struct Layout {
        float hs     = 1;
        float my     = canvas_h * .5f;
        float gap_x0 = 0, gap_x1 = 0;
    };

    auto init() -> void;
    // every frame: analyze the frames before `heard` scaled by `gain` (0: silence)
    auto update(SpectrumTap& tap, uint64_t heard, float gain, double dt) -> void;
    // at rest (nothing shows it): all levels back to 0
    auto reset() -> void;
    auto draw(SpectrumStyle st, const Renderer& r, GeomBatch& b, Color c, float a, const Layout& lay) const -> void;

  private:
    std::array<float, fft_n>               window = {}, pcm = {};
    std::array<std::complex<float>, fft_n> buf = {}, twiddle = {};
    std::array<float, bands>               hold   = {}; // s left before a peak falls
    std::array<int, bands + 1>             edge   = {}; // first bin of each band
    std::array<float, bands>               tilt   = {}; // dB per band
    std::array<float, bands>               target = {};

    auto fft() -> void;
    auto band_at(float u, const std::array<float, bands>& src) const -> float;
};

// one screen's spectrum: its style, crossfading on a change
struct SpectrumLayer {
    SpectrumStyle want = SpectrumStyle::off;
    SpectrumStyle cur = SpectrumStyle::off, prev = SpectrumStyle::off;
    Anim          k = {1, .3f};

    auto update(const double dt) -> void {
        if(want != cur) {
            prev = k.value() > 0 ? cur : SpectrumStyle::off;
            cur  = want;
            k.snap(0);
        }
        k.step(true, dt);
    }
    // anything to draw
    auto visible() const -> bool {
        return cur != SpectrumStyle::off || (prev != SpectrumStyle::off && k.value() < 1);
    }
    auto draw(const Spectrum& s, const Renderer& r, GeomBatch& b, const Color c, const float a, const Spectrum::Layout& lay) const -> void {
        if(a <= 0) {
            return;
        }
        if(const auto v = k.value(); v < 1) {
            s.draw(prev, r, b, c, a * (1 - v), lay);
        }
        s.draw(cur, r, b, c, a * k.value(), lay);
    }
};
