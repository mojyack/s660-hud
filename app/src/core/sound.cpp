#include "sound.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numbers>

#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/single-event.hpp>
#include <coop/timer.hpp>

#include "log.hpp"

namespace {
constexpr auto pi2 = 2.0 * std::numbers::pi;

// append a sine tone of `freq` Hz for `dur` seconds with a short attack and an
// exponential decay, at amplitude `amp`, starting at time offset `at` seconds.
auto tone(std::vector<float>& buf, const int rate, const double at, const double dur,
          const double freq, const double amp, const double decay = 8.0, const double square_mix = 0.0) -> void {
    const auto start = size_t(at * rate);
    const auto n     = size_t(dur * rate);
    if(buf.size() < start + n) {
        buf.resize(start + n, 0.0f);
    }
    for(auto i = size_t(0); i < n; i += 1) {
        const auto t   = double(i) / rate;
        const auto atk = std::min(1.0, t / 0.005);                        // 5 ms attack
        const auto rel = std::min(1.0, double(n - 1 - i) / rate / 0.015); // 15 ms release, ends at 0 (no click)
        const auto env = atk * rel * std::exp(-decay * t);
        const auto s   = std::sin(pi2 * freq * t);
        const auto sq  = s >= 0 ? 1.0 : -1.0;
        const auto v   = (s * (1.0 - square_mix) + sq * square_mix) * env * amp;
        buf[start + i] += float(v);
    }
}

auto write_u32(std::FILE* f, const uint32_t v) -> void {
    const uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
    std::fwrite(b, 1, 4, f);
}
auto write_u16(std::FILE* f, const uint16_t v) -> void {
    const uint8_t b[2] = {uint8_t(v), uint8_t(v >> 8)};
    std::fwrite(b, 1, 2, f);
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
    case Se::arrive:
        return "arrive";
    default:
        return "?";
    }
}

auto Sound::init(const bool open_device) -> void {
    // --- synthesize ---
    auto& prenotice = pcm[size_t(Se::prenotice)];
    tone(prenotice, rate, 0.00, 0.22, 784.0, 0.35);  // G5
    tone(prenotice, rate, 0.18, 0.40, 1046.5, 0.35); // C6 (rising = "heads up")

    auto& imminent = pcm[size_t(Se::imminent)];
    for(auto i = 0; i < 3; i += 1) {                              // three quick higher beeps = act soon
        tone(imminent, rate, i * 0.13, 0.11, 1174.7, 0.33, 14.0); // D6
    }

    auto& pass = pcm[size_t(Se::pass)];
    tone(pass, rate, 0.0, 0.12, 880.0, 0.25, 16.0); // short soft blip

    auto& reroute = pcm[size_t(Se::reroute)];
    tone(reroute, rate, 0.00, 0.20, 1318.5, 0.30, 7.0, 0.25); // E6 (buzzier)
    tone(reroute, rate, 0.18, 0.34, 880.0, 0.30, 7.0, 0.25);  // A5 (descending = warning)

    auto& arrive = pcm[size_t(Se::arrive)];
    tone(arrive, rate, 0.00, 0.30, 1046.5, 0.30, 5.0); // C6
    tone(arrive, rate, 0.14, 0.30, 1318.5, 0.30, 5.0); // E6
    tone(arrive, rate, 0.28, 0.55, 1568.0, 0.32, 4.0); // G6 (major arpeggio)

    // --- device ---
    if(!open_device) {
        LOG_INFO(logger, "sound: headless, no audio device");
        return;
    }
    const auto* const env  = std::getenv("NAV_ALSA_DEVICE");
    const auto* const name = env != nullptr && env[0] != '\0' ? env : "default";
    if(const auto err = snd_pcm_open(&device, name, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK); err < 0) {
        LOG_WARN(logger, "sound: no audio device ({}: {}), continuing silent", name, snd_strerror(err));
        device = nullptr;
        return;
    }
    // 100 ms buffer; resampling / format conversion by alsa-lib's plug if needed
    if(const auto err = snd_pcm_set_params(device, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 1, rate, 1, 100'000); err < 0) {
        LOG_WARN(logger, "sound: {}: {}, continuing silent", name, snd_strerror(err));
        snd_pcm_close(device);
        device = nullptr;
        return;
    }
    LOG_INFO(logger, "sound: audio device opened ({}, {} Hz)", name, rate);
}

auto Sound::play(const Se kind, const double sim_time) -> void {
    LOG_INFO(logger, "SE {} t={:.2f}", se_name(kind), sim_time);
    if(device == nullptr) {
        return;
    }
    for(const auto s : pcm[size_t(kind)]) {
        queue.push_back(int16_t(std::clamp(s, -1.0f, 1.0f) * 32767.0f));
    }
    queued.notify();
}

auto Sound::task() -> coop::Async<void> {
    if(device == nullptr) {
        co_return;
    }
    auto pfd = pollfd();
    if(snd_pcm_poll_descriptors(device, &pfd, 1) != 1) {
        LOG_WARN(logger, "sound: cannot get the device's poll fd, continuing silent");
        co_return;
    }
    while(true) {
        if(queue_pos == queue.size()) {
            queue.clear();
            queue_pos = 0;
            co_await queued;
            continue;
        }
        const auto n = snd_pcm_writei(device, queue.data() + queue_pos, queue.size() - queue_pos);
        if(n == -EAGAIN) {
            // full: wait until the device has room
            co_await coop::wait_for_file(pfd.fd, pfd.events & POLLIN, pfd.events & POLLOUT);
            continue;
        }
        if(n < 0) {
            // underrun after the last effect ended (or suspend): restart
            if(snd_pcm_recover(device, int(n), 1) < 0) {
                LOG_WARN(logger, "sound: write failed: {}, dropping queued audio", snd_strerror(int(n)));
                queue_pos = queue.size();
            }
            continue;
        }
        queue_pos += size_t(n);
        if(snd_pcm_state(device) == SND_PCM_STATE_PREPARED) {
            snd_pcm_start(device); // a short effect may never fill the buffer up to the start threshold
        }
    }
}

auto Sound::test() -> coop::Async<void> {
    if(device == nullptr) {
        LOG_WARN(logger, "sound-test: no audio device");
        co_return;
    }
    for(auto i = 0; i < int(Se::count); i += 1) {
        play(Se(i), 0.0);
        co_await coop::sleep(std::chrono::milliseconds(900));
    }
    co_await coop::sleep(std::chrono::milliseconds(300));
}

auto Sound::dump_wav(const std::string& dir) -> bool {
    for(auto i = 0; i < int(Se::count); i += 1) {
        const auto& buf  = pcm[size_t(i)];
        const auto  path = dir + "/se-" + se_name(Se(i)) + ".wav";
        auto* const f    = std::fopen(path.c_str(), "wb");
        if(f == nullptr) {
            LOG_ERROR(logger, "dump-se: cannot open {}", path);
            return false;
        }
        const auto n         = uint32_t(buf.size());
        const auto bytes     = n * 2;
        const auto byte_rate = uint32_t(rate) * 2;
        std::fwrite("RIFF", 1, 4, f);
        write_u32(f, 36 + bytes);
        std::fwrite("WAVE", 1, 4, f);
        std::fwrite("fmt ", 1, 4, f);
        write_u32(f, 16);        // fmt chunk size
        write_u16(f, 1);         // PCM
        write_u16(f, 1);         // mono
        write_u32(f, rate);      // sample rate
        write_u32(f, byte_rate); // byte rate
        write_u16(f, 2);         // block align
        write_u16(f, 16);        // bits
        std::fwrite("data", 1, 4, f);
        write_u32(f, bytes);
        for(const auto s : buf) {
            const auto c = std::max(-1.0f, std::min(1.0f, s));
            write_u16(f, uint16_t(int16_t(c * 32767.0f)));
        }
        std::fclose(f);
        LOG_INFO(logger, "dump-se: wrote {} ({} samples)", path, n);
    }
    return true;
}

auto Sound::deinit() -> void {
    if(device != nullptr) {
        snd_pcm_close(device);
        device = nullptr;
    }
}
