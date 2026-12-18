#pragma once
#include <array>
#include <optional>
#include <span>

#include "../../../ftavn/src/protocol/rcn.hpp"
#include "../core/render/renderer.hpp"
#include "../core/render/text.hpp"
#include "../core/spectrum.hpp"
#include "gear-estimator.hpp"

// The HUD (vehicle information) screen, docs/hud.md. Select OFF: boost ring,
// gear, pedal gauges, temperatures / voltage / fuel economy. Select ON: G
// circle, gear, power chart, pedal trace, temperatures / voltage. An rpm LED
// strip on top of both. Mock and motion: var/hud-mock/ (gen5.py, anim/hudanim.py).
// the HUD's font: Oxanium Bold (SIL OFL 1.1, oxanium-ofl.txt), ASCII + U+00B0 only
extern const std::span<const unsigned char> hud_font;

struct HudScreen {
    // one RCN sample, in the units the screen draws
    struct Sample {
        double               t      = 0; // sim time it arrived
        float                acc    = 0; // %
        float                brk    = 0; // % of the brake gauge (square-root scale, 10 MPa full)
        float                rpm    = 0;
        float                speed  = 0;  // km/h
        float                boost  = 0;  // gauge kPa
        float                water  = 0;  // °C
        float                intake = 0;  // °C
        float                batt   = 0;  // V
        float                fuel   = -1; // km/L, < 0: fuel cut / stopped (204.6)
        float                gx     = 0;  // G, + = pushed right (left turn)
        float                gy     = 0;  // G, + = accelerating (the dot goes down)
        float                tq     = 0;  // Nm
        bool                 sel    = false;
        GearEstimator::State gst    = GearEstimator::State::stopped;
        int                  gear   = 0;
    };

    Renderer*  r    = nullptr;
    TextCache* text = nullptr;
    // the music's spectrum in the background; hidden until the opening has ended
    const Spectrum* spectrum = nullptr;
    SpectrumLayer   spectrum_layer;
    Anim            spectrum_k = {0, .3f};

    // samples (ring): interpolation with one sample of delay, the 10 s pedal trace
    static constexpr auto      hist_n = 128;
    std::array<Sample, hist_n> hist;
    int                        hist_count = 0, hist_head = 0; // head: next write
    GearEstimator              est;
    bool                       select_flip = false; // key V: invert Select (testing without the car)
    Sample                     v;                   // the interpolated sample drawn this frame
    double                     now = 0;

    // display state (advanced by real frame time)
    std::array<float, 40> led     = {};
    std::array<float, 18> seg_brk = {}, seg_acc = {};
    float                 pos = 1, pos_from = 1, pos_to = 1, pos_t = 1; // gear drum position and its roll
    float                 dim = 1, nb = 1, dash = 1, fuel_dash = 1;
    float                 fuel_last = 20;
    std::array<float, 4>  maxg      = {}; // left, right, up (braking), down (accelerating)
    struct TrailPt {
        float  x, y;
        double t; // real time
    };
    static constexpr auto        trail_n = 128;
    std::array<TrailPt, trail_n> trail;
    int                          trail_count = 0, trail_head = 0;
    double                       real_now = 0;
    // power chart: the latest full-load torque per 25 rpm bin, 1000..8000 rpm
    static constexpr auto  bin_rpm = 25;
    std::array<float, 280> bins;
    // reset_records(): the G maximum and the power chart from before, drawn going away
    static constexpr auto  reset_s  = 0.35;
    double                 reset_at = -1e9; // real_now
    std::array<float, 4>   maxg_old = {};
    std::array<float, 280> bins_old = {};
    float                  peak_kw = 0, peak_tq = 0; // the old peaks
    // modes: 's' = Select ON layout
    bool      sport        = false;
    bool      trans_on     = false; // a Select switch is running
    bool      trans_from   = false; // the mode it switches from
    double    trans_t      = 0;
    double    open_t       = -1; // opening: seconds since it started (< 0: none)
    bool      shown_once   = false;
    bool      engine_start = false; // rpm went from 0 to running / the first live RCN
    bool      live         = false; // RCN from ftavnd: empty until the first one, which plays the opening
    float     prev_rpm     = 0;
    GLuint    glow         = 0; // LED halo sprite (GL_ALPHA)
    GeomBatch batch;

    auto init(Renderer& r, TextCache& text) -> void;
    auto deinit() -> void;
    auto push(const ftavn::Rcn& rcn, double t) -> void;
    // every frame; `shown`: the HUD is on the HU (animations / opening only then)
    auto update(double real_dt, double sim_now, bool shown) -> void;
    auto render() -> void;
    // the G maximum and the power chart start over (the key control)
    auto reset_records() -> void;
    // replay the opening (engine start / first shown); key O
    auto start_opening() -> void {
        open_t   = 0;
        trans_on = false;
    }

  private:
    auto sample_at(double t) const -> Sample;
    auto target_sport() const -> bool;
    auto sweep_u() const -> float;
};
