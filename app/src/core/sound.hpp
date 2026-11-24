#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <alsa/asoundlib.h>
#include <coop/generator.hpp>
#include <coop/single-event.hpp>

// Sound effects (§2-9). No voice guidance, only synthesized chimes. The PCM for
// each kind is generated once at init(); the timbre differs per kind so they are
// distinguishable by ear. Playback goes to the ALSA device ($NAV_ALSA_DEVICE,
// default "default"); play() only queues the samples, task() writes them
// whenever the device has room (non-blocking, waits on the PCM's poll fd). If no
// device can be opened the app logs and continues silently (so headless /
// device-less runs never crash). Every play() also logs
// "SE <kind> t=<sim_time>" which the headless verification greps for.
enum class Se {
    prenotice, // 予告  (300m / 1km ahead)
    imminent,  // 直前  (100m / 300m ahead)
    pass,      // 通過
    reroute,   // リルート
    arrive,    // 到着
    count,
};

auto se_name(Se kind) -> const char*;

struct Sound {
    static constexpr auto rate = 48000;

    std::array<std::vector<float>, size_t(Se::count)> pcm;
    snd_pcm_t*                                        device = nullptr;
    std::vector<int16_t>                              queue; // samples not yet written
    size_t                                            queue_pos = 0;
    coop::SingleEvent                                 queued;

    // synthesize all effects; open the default audio device unless open_device is
    // false (headless). Always succeeds (silent fallback on audio failure).
    auto init(bool open_device) -> void;

    // log + queue for playback. Safe to call with no device.
    auto play(Se kind, double sim_time) -> void;

    // feeds the device; runs until cancelled (returns at once without a device)
    auto task() -> coop::Async<void>;

    // play every effect in order with gaps (for --sound-test). Needs a device.
    auto test() -> coop::Async<void>;

    // write each effect to dir/se-<kind>.wav (16-bit PCM mono). Returns false on
    // the first write error.
    auto dump_wav(const std::string& dir) -> bool;

    auto deinit() -> void;
};
