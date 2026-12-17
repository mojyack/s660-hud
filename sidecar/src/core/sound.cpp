#include "sound.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <numbers>

#include "log.hpp"

namespace {
constexpr auto pi2 = 2.0 * std::numbers::pi;

// add a note at time `at` (s) for `dur` s: a sine of `freq` Hz whose pitch
// starts `drop` x higher and settles within ~4 ms (a mallet / a pop), plus a
// partial at `partial` x freq (relative amplitude `pamp`, its own decay); a
// 1.5 ms attack, exponential decays, a 20 ms release ending at 0 (no click)
struct Note {
    double freq, amp, dur;
    double decay   = 9;
    double partial = 3.9, pamp = 0.18, pdecay = 40; // the marimba's 4th-ish overtone
    double drop = 0.15;
};

auto note(std::vector<float>& buf, const int rate, const double at, const Note& n) -> void {
    const auto start = size_t(at * rate);
    const auto len   = size_t(n.dur * rate);
    if(buf.size() < start + len) {
        buf.resize(start + len, 0.0f);
    }
    auto ph = 0.0, ph2 = 0.0;
    for(auto i = size_t(0); i < len; i += 1) {
        const auto t = double(i) / rate;
        const auto f = n.freq * (1 + n.drop * std::exp(-t / 0.004));
        ph += pi2 * f / rate;
        ph2 += pi2 * f * n.partial / rate;
        const auto atk = std::min(1.0, t / 0.0015);
        const auto rel = std::min(1.0, double(len - 1 - i) / rate / 0.02);
        const auto v   = std::sin(ph) * std::exp(-n.decay * t) + n.pamp * std::sin(ph2) * std::exp(-n.pdecay * t);
        buf[start + i] += float(v * atk * rel * n.amp);
    }
}

// a soft pop (the keys): a bigger pitch drop, no overtone
auto pop(const double freq, const double amp, const double dur, const double decay) -> Note {
    return {.freq = freq, .amp = amp, .dur = dur, .decay = decay, .pamp = 0, .drop = 0.6};
}
} // namespace

auto se_name(const Se kind) -> const char* {
    switch(kind) {
    case Se::prenotice:
        return "prenotice";
    case Se::imminent:
        return "imminent";
    case Se::pass:
        return "pass";
    case Se::reroute:
        return "reroute";
    case Se::no_route:
        return "no-route";
    case Se::arrive:
        return "arrive";
    case Se::enf_first:
        return "enf-first";
    case Se::enf_over:
        return "enf-over";
    case Se::key_done:
        return "key-done";
    case Se::key_noop:
        return "key-noop";
    case Se::share:
        return "share";
    case Se::kbd_on:
        return "kbd-on";
    case Se::kbd_off:
        return "kbd-off";
    default:
        return "?";
    }
}

auto Sound::init(const bool open_device) -> void {
    // --- synthesize --- (marimba-like notes, soft attacks; the keys' pops are
    // the same voice. Each keeps its shape: rising, three quick, falling, ...)
    constexpr auto c5 = 523.3, e5 = 659.3, a5 = 880.0, c6 = 1046.5, d6 = 1174.7, e6 = 1318.5, g5 = 784.0, g6 = 1568.0, c7 = 2093.0;
    const auto     mallet = [&](const Se kind, const double at, const double freq, const double amp, const double dur = 0.35, const double decay = 9) {
        note(pcm[size_t(kind)], rate, at, {.freq = freq, .amp = amp * 1.15, .dur = dur, .decay = decay});
    };
    mallet(Se::prenotice, 0.00, g5, 0.30); // rising = "heads up"
    mallet(Se::prenotice, 0.16, c6, 0.30);
    for(auto i = 0; i < 3; i += 1) { // three quick higher notes = act soon
        mallet(Se::imminent, i * 0.13, d6, 0.26, 0.2, 14);
    }
    mallet(Se::pass, 0, a5, 0.24, 0.18, 16); // one short note
    mallet(Se::reroute, 0.00, e6, 0.28);     // descending = something changed
    mallet(Se::reroute, 0.17, a5, 0.28, 0.45);
    mallet(Se::no_route, 0.00, e5, 0.22, 0.15, 16); // two light taps and a lower one, under the guidance sounds = it did not work
    mallet(Se::no_route, 0.12, e5, 0.22, 0.15, 16);
    mallet(Se::no_route, 0.26, c5, 0.26, 0.5, 7);
    mallet(Se::arrive, 0.00, c6, 0.26); // major arpeggio, the top note rings
    mallet(Se::arrive, 0.13, e6, 0.26);
    mallet(Se::arrive, 0.26, g6, 0.26);
    mallet(Se::arrive, 0.39, c7, 0.24, 0.8, 4);
    // enforcement point: E6 / C6 alternating (alarm-like, unlike any guidance
    // sound; docs/enforcement.md); over the limit: faster and longer
    for(auto i = 0; i < 4; i += 1) {
        mallet(Se::enf_first, i * 0.14, i % 2 == 0 ? e6 : c6, 0.28, 0.2, 11);
    }
    for(auto i = 0; i < 6; i += 1) {
        mallet(Se::enf_over, i * 0.10, i % 2 == 0 ? e6 : c6, 0.28, 0.15, 14);
    }
    mallet(Se::share, 0.00, e6, 0.22, 0.25, 12); // a quick high rising pair = a message came
    mallet(Se::share, 0.10, 1760.0, 0.20, 0.5, 7);
    // keys (docs/keyboard-control.md "Feedback"): far shorter and softer than
    // any guidance sound: a pop when done, two low pops (A3, G3) for a no-op
    note(pcm[size_t(Se::key_done)], rate, 0, pop(1200, 0.30, 0.06, 60));
    note(pcm[size_t(Se::key_noop)], rate, 0.00, pop(220, 0.40, 0.10, 28));
    note(pcm[size_t(Se::key_noop)], rate, 0.11, pop(196, 0.40, 0.10, 28));
    // the keyboard came / went: the keys' pop voice, a rising / falling fifth
    note(pcm[size_t(Se::kbd_on)], rate, 0.00, pop(660, 0.34, 0.08, 40));
    note(pcm[size_t(Se::kbd_on)], rate, 0.09, pop(990, 0.34, 0.12, 30));
    note(pcm[size_t(Se::kbd_off)], rate, 0.00, pop(990, 0.34, 0.08, 40));
    note(pcm[size_t(Se::kbd_off)], rate, 0.09, pop(660, 0.34, 0.12, 30));

    // --- device ---
    if(!open_device) {
        LOG_INFO(logger, "sound: headless, no audio device");
        return;
    }
    // the caller's shell picks the port (/etc/s660/app); no "default": it would follow ~/.asoundrc
    const auto* const name = std::getenv("NAV_ALSA_DEVICE");
    if(name == nullptr || name[0] == '\0') {
        LOG_INFO(logger, "sound: NAV_ALSA_DEVICE not set, continuing silent");
        return;
    }
    if(const auto err = snd_pcm_open(&device, name, SND_PCM_STREAM_PLAYBACK, 0); err < 0) {
        LOG_WARN(logger, "sound: no audio device ({}: {}), continuing silent", name, snd_strerror(err));
        device = nullptr;
        return;
    }
    // ~100 ms buffer (the effects' latency); format conversion by alsa-lib's plug if needed
    if(const auto err = snd_pcm_set_params(device, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, rate, 1, 100'000); err < 0) {
        LOG_WARN(logger, "sound: {}: {}, continuing silent", name, snd_strerror(err));
        snd_pcm_close(device);
        device = nullptr;
        return;
    }
    LOG_INFO(logger, "sound: audio device opened ({}, {} Hz)", name, rate);
}

auto Sound::start() -> void {
    if(device != nullptr) {
        running = true;
        thread  = std::thread([this] { loop(); });
    }
}

auto Sound::pump(const double dt) -> void {
    pump_carry += dt * rate;
    const auto frames = int(pump_carry);
    pump_carry -= frames;
    if(frames <= 0) {
        return;
    }
    pump_buf.assign(size_t(frames) * 2, 0.f);
    if(music) {
        music(pump_buf.data(), frames, pumped);
    }
    tap.write(pump_buf.data(), frames, pumped);
    pumped += uint64_t(frames);
    heard = pumped;
}

auto Sound::play(const Se kind, const double sim_time) -> void {
    LOG_INFO(logger, "SE {} t={:.2f}", se_name(kind), sim_time);
    if(device == nullptr) {
        return;
    }
    const auto& p = pcm[size_t(kind)];
    auto        l = std::lock_guard(lock);
    se.erase(se.begin(), se.begin() + ptrdiff_t(se_pos)); // overlapping effects add up
    se_pos = 0;
    if(se.size() < p.size()) {
        se.resize(p.size(), 0.f);
    }
    for(auto i = size_t(0); i < p.size(); i += 1) {
        se[i] += p[i];
    }
}

auto Sound::loop() -> void {
    constexpr auto duck_to   = 0.35f;             // music level under an effect
    constexpr auto duck_step = 1.f / (rate / 20); // 50 ms ramps
    constexpr auto m_ease    = 0.001f;            // per frame: ~21 ms time constant (no zipper noise)
    auto           buf       = std::vector<float>(period * 2);
    auto           out       = std::vector<int16_t>(period * 2);
    auto           written   = uint64_t(0);
    auto           duck      = 1.f;
    auto           m         = master.load();
    while(running) {
        const auto m_target = master.load();
        std::ranges::fill(buf, 0.f);
        if(music) {
            music(buf.data(), period, written);
        }
        tap.write(buf.data(), period, written);
        {
            auto l = std::lock_guard(lock);
            for(auto i = 0; i < period; i += 1) {
                const auto active = se_pos < se.size();
                duck              = active ? std::max(duck_to, duck - duck_step) : std::min(1.f, duck + duck_step);
                const auto e      = active ? se[se_pos++] : 0.f;
                m += (m_target - m) * m_ease;
                for(auto c = 0; c < 2; c += 1) {
                    const auto v           = (buf[size_t(i) * 2 + c] * duck + e) * m;
                    out[size_t(i) * 2 + c] = int16_t(std::clamp(v, -1.f, 1.f) * 32767.f);
                }
            }
        }
        for(auto done = 0; done < period;) {
            const auto n = snd_pcm_writei(device, out.data() + done * 2, period - done);
            if(n < 0) {
                // underrun (or suspend): restart, else give up on this period
                if(n == -EPIPE) {
                    LOG_WARN(logger, "sound: underrun (audio dropout)");
                }
                if(snd_pcm_recover(device, int(n), 1) < 0) {
                    LOG_WARN(logger, "sound: write failed: {}", snd_strerror(int(n)));
                    break;
                }
                continue;
            }
            done += int(n);
        }
        written += period;
        auto delay = snd_pcm_sframes_t(0);
        if(snd_pcm_delay(device, &delay) < 0) {
            delay = 0;
        }
        heard = written - std::min(written, uint64_t(std::max<snd_pcm_sframes_t>(0, delay)));
    }
}

auto Sound::deinit() -> void {
    if(thread.joinable()) {
        running = false;
        thread.join();
    }
    if(device != nullptr) {
        snd_pcm_close(device);
        device = nullptr;
    }
}
