#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <alsa/asoundlib.h>

#include "spectrum.hpp"

// The audio output: one stereo stream that an audio thread keeps fed with the
// music (a callback, music/stream.*) and the sound effects (§2-9, synthesized
// chimes, mixed on top at a fixed level; the music ducks while one plays),
// then scaled by `master` (vehicle/noise-gain.hpp). The stream never
// stops (silence when nothing plays), so the HDMI sink never drops the start
// of a chime. Device: $NAV_ALSA_DEVICE (unset: silent). If no device can
// be opened the app logs and continues silently (headless / device-less runs
// never crash). Every play() logs "SE <kind> t=<sim_time>" which the headless
// verification greps for.
enum class Se {
    prenotice, // 予告  (300m / 1km ahead)
    imminent,  // 直前  (100m / 300m ahead)
    pass,      // 通過
    reroute,   // リルート: the new route is in
    no_route,  // 探索の失敗
    arrive,    // 到着
    enf_first, // 取締り地点の警告: 始まり
    enf_over,  // ... 速度超過のまま 1 km / 500 m / 200 m
    key_done,  // a key of the key control did something
    key_noop,  // ... did nothing (at the end, nothing to do)
    share,     // a place was shared from the phone
    kbd_on,    // the key control's keyboard connected (its keys work)
    kbd_off,   // ... disconnected (the next press only brings it back)
    count,
};

auto se_name(Se kind) -> const char*;

struct Sound {
    static constexpr auto rate   = 48000; // the HU plays 48 kHz only (silent at 44.1 kHz, though its EDID lists it)
    static constexpr auto period = 1024;  // frames per write (23 ms)

    std::array<std::vector<float>, size_t(Se::count)> pcm; // mono
    snd_pcm_t*                                        device = nullptr;

    // audio thread: add `frames` stereo frames of music into `out` (interleaved,
    // zeroed), the first being frame number `at` of the stream. Set before start().
    std::function<void(float* out, int frames, uint64_t at)> music;
    // frames of the stream heard so far (written minus the device's delay)
    std::atomic<uint64_t> heard = 0;
    // the music as output (before the ducking and `master`), for the spectrum
    SpectrumTap tap;
    // linear gain of the whole output, set by the main thread (eased here over ~20 ms)
    std::atomic<float> master = 1;

    std::mutex         lock; // se, se_pos
    std::vector<float> se;   // effects not yet mixed (mono)
    size_t             se_pos = 0;
    std::atomic<bool>  running;
    std::thread        thread;

    // synthesize all effects; open the audio device unless open_device is
    // false (headless). Always succeeds (silent fallback on audio failure).
    auto init(bool open_device) -> void;
    // start the audio thread (no-op without a device)
    auto start() -> void;

    // without a device (headless, no $NAV_ALSA_DEVICE): the main thread pulls
    // the music for `dt` seconds itself, heard at once (no effects mixed)
    auto pump(double dt) -> void;

    // log + queue for playback. Safe to call with no device.
    auto play(Se kind, double sim_time) -> void;

    auto deinit() -> void;

  private:
    uint64_t           pumped     = 0;
    double             pump_carry = 0;
    std::vector<float> pump_buf;

    auto loop() -> void;
};
