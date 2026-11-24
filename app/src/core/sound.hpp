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

// The audio output: one stereo stream that an audio thread keeps fed with the
// music (a callback, music/stream.*) and the sound effects (§2-9, synthesized
// chimes, mixed on top; the music ducks while one plays). The stream never
// stops (silence when nothing plays), so the HDMI sink never drops the start
// of a chime. Device: $NAV_ALSA_DEVICE, default "default". If no device can
// be opened the app logs and continues silently (headless / device-less runs
// never crash). Every play() logs "SE <kind> t=<sim_time>" which the headless
// verification greps for.
enum class Se {
    prenotice, // 予告  (300m / 1km ahead)
    imminent,  // 直前  (100m / 300m ahead)
    pass,      // 通過
    reroute,   // リルート
    arrive,    // 到着
    enf_first, // 取締り地点の警告: 始まり
    enf_over,  // ... 速度超過のまま 1 km / 500 m / 200 m
    count,
};

auto se_name(Se kind) -> const char*;

struct Sound {
    static constexpr auto rate   = 44100; // most of the library (no resampling for those)
    static constexpr auto period = 1024;  // frames per write (23 ms)

    std::array<std::vector<float>, size_t(Se::count)> pcm; // mono
    snd_pcm_t*                                        device = nullptr;

    // audio thread: add `frames` stereo frames of music into `out` (interleaved,
    // zeroed), the first being frame number `at` of the stream. Set before start().
    std::function<void(float* out, int frames, uint64_t at)> music;
    // frames of the stream heard so far (written minus the device's delay)
    std::atomic<uint64_t> heard = 0;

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

    // log + queue for playback. Safe to call with no device.
    auto play(Se kind, double sim_time) -> void;

    // play every effect in order with gaps (for --sound-test). Needs a device.
    auto test() -> void;

    // write each effect to dir/se-<kind>.wav (16-bit PCM mono). Returns false on
    // the first write error.
    auto dump_wav(const std::string& dir) -> bool;

    auto deinit() -> void;

  private:
    auto loop() -> void;
};
