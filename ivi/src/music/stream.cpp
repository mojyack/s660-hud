#include "stream.hpp"

#include <algorithm>
#include <utility>

#include "../core/log.hpp"
#include "../core/sound.hpp"

namespace {
constexpr auto fade_step = 1.f / (Sound::rate / 100); // 10 ms
constexpr auto gain_ease = 0.002f;                    // per frame: ~11 ms time constant
constexpr auto chunk     = 1024;                      // frames per decode
} // namespace

auto MusicStream::play(Source s) -> void {
    auto l   = std::lock_guard(lock);
    cmd_play = std::move(s);
    play_ver += 1;
}

auto MusicStream::follow(Source s) -> void {
    auto l     = std::lock_guard(lock);
    cmd_follow = std::move(s);
    follow_ver += 1;
}

auto MusicStream::set_paused(const bool p) -> void {
    auto l     = std::lock_guard(lock);
    cmd_paused = p;
}

auto MusicStream::set_gain(const float gain) -> void {
    auto l   = std::lock_guard(lock);
    cmd_gain = gain;
    gain_ver += 1;
}

auto MusicStream::heard(const uint64_t frame) -> Heard {
    auto l = std::lock_guard(lock);
    while(segments.size() >= 2 && segments[1].start <= frame) {
        segments.pop_front();
    }
    if(segments.empty() || segments[0].start > frame) {
        return {};
    }
    const auto& s = segments[0];
    return {s.token, s.track, s.pos0 + (s.playing ? double(frame - s.start) / Sound::rate : 0), s.ended};
}

auto MusicStream::push(Segment s) -> void {
    auto l = std::lock_guard(lock);
    segments.push_back(s);
    last = s;
}

auto MusicStream::pos_at(const uint64_t frame) const -> double {
    return last.pos0 + (last.playing ? double(frame - last.start) / Sound::rate : 0);
}

// opens s at s.pos; keeps the resampler when the rate stays (gapless)
auto MusicStream::open_source(const Source& s, const bool reset) -> bool {
    if(open) {
        ov_clear(&vf);
        open = false;
    }
    if(ov_fopen(s.path.c_str(), &vf) != 0) {
        LOG_WARN(logger, "music: cannot open {}", s.path);
        return false;
    }
    open                 = true;
    const auto* const vi = ov_info(&vf, -1);
    channels             = vi->channels;
    if(int(vi->rate) != src_rate) {
        if(rs != nullptr) {
            soxr_delete(rs);
            rs = nullptr;
        }
        src_rate = int(vi->rate);
        if(src_rate != Sound::rate) {
            // HQ (20 bit): 3.5% of a Zero 2W core for 44.1 -> 48 kHz; speexdsp q4 took 11.5% (music-hu.md)
            const auto q = soxr_quality_spec(SOXR_HQ, 0);
            rs           = soxr_create(src_rate, Sound::rate, 2, nullptr, nullptr, &q, nullptr);
        }
    } else if(reset && rs != nullptr) {
        soxr_clear(rs);
    }
    if(s.pos > 0) {
        ov_time_seek(&vf, s.pos);
    }
    cur = s;
    return true;
}

// decodes one chunk into the (empty) fifo; at the end of a file, opens the
// follower, or marks the end
auto MusicStream::refill() -> void {
    fifo.clear();
    fifo_r = 0;
    for(auto holes = 0; open && holes < 4;) {
        auto**     pcm = (float**)nullptr;
        auto       bs  = 0;
        const auto n   = ov_read_float(&vf, &pcm, chunk, &bs);
        if(n == OV_HOLE) {
            holes += 1;
            continue; // a gap in the data: skip it
        }
        if(n <= 0) {
            const auto end = std::max(0.0, ov_time_total(&vf, -1));
            ov_clear(&vf);
            open = false;
            if(next.track >= 0) {
                const auto src = std::exchange(next, Source());
                if(open_source(src, false)) {
                    marks.emplace_back(pushed, Segment{.token = src.token, .track = src.track, .playing = true, .gain = src.gain});
                    continue; // its first chunk now: no gap
                }
            }
            marks.emplace_back(pushed, Segment{.token = cur.token, .track = cur.track, .pos0 = end, .ended = true, .gain = g_target});
            return;
        }
        // mono / multichannel -> stereo (the first two channels)
        tmp_in.resize(size_t(n) * 2);
        for(auto k = 0; k < n; k += 1) {
            tmp_in[size_t(k) * 2]     = pcm[0][k];
            tmp_in[size_t(k) * 2 + 1] = pcm[channels > 1 ? 1 : 0][k];
        }
        if(rs == nullptr) {
            fifo.swap(tmp_in);
        } else {
            // soxr may hold input or output back: loop until it took all input and has no more output
            tmp_out.resize(size_t(n) * 2 * Sound::rate / size_t(src_rate) + 512);
            const auto cap   = tmp_out.size() / 2;
            auto       taken = size_t(0), made = cap;
            while(taken < size_t(n) || made == cap) {
                auto used = size_t(0);
                soxr_process(rs, tmp_in.data() + taken * 2, size_t(n) - taken, &used, tmp_out.data(), cap, &made);
                fifo.insert(fifo.end(), tmp_out.begin(), tmp_out.begin() + ptrdiff_t(made) * 2);
                taken += used;
                if(used == 0 && made == 0) {
                    break; // stuck (never seen): drop the rest of the chunk rather than spin
                }
            }
        }
        if(fifo.empty()) {
            // soxr held the whole chunk back (Vorbis' short blocks, 128 / 576 frames at transients):
            // decode more. returning empty would make fill() skip a frame: a 1-sample gap, a click
            continue;
        }
        pushed += fifo.size() / 2;
        return;
    }
}

auto MusicStream::fill(float* const out, const int frames, const uint64_t at) -> void {
    auto paused = false;
    {
        auto l = std::lock_guard(lock);
        if(play_ver != seen_play) {
            seen_play = play_ver;
            pending   = cmd_play;
            jumping   = true;
        }
        if(follow_ver != seen_follow) {
            seen_follow = follow_ver;
            next        = cmd_follow;
        }
        if(gain_ver != seen_gain) {
            seen_gain = gain_ver;
            g_target  = cmd_gain;
        }
        paused = cmd_paused;
    }
    for(auto i = 0; i < frames; i += 1) {
        const auto frame = at + uint64_t(i);
        fade             = paused || jumping ? std::max(0.f, fade - fade_step) : std::min(1.f, fade + fade_step);
        if(fade == 0 && jumping) {
            // faded out: switch now
            jumping = false;
            fifo.clear();
            fifo_r = 0;
            marks.clear();
            g = g_target = pending.gain;
            if(open_source(pending, true)) {
                push({.start = frame, .token = pending.token, .track = pending.track, .pos0 = pending.pos, .playing = !paused, .gain = g});
            } else {
                push({.start = frame, .token = pending.token, .track = pending.track, .pos0 = pending.pos, .ended = true, .gain = g});
            }
        }
        if(fade == 0 && paused) {
            if(last.playing) {
                auto s = last;
                s.pos0 = pos_at(frame), s.start = frame, s.playing = false;
                push(s);
            }
            continue;
        }
        if(!last.playing && !last.ended && last.token >= 0) {
            auto s  = last; // resumed
            s.start = frame, s.playing = true;
            push(s);
        }
        if(fifo_r * 2 == fifo.size()) {
            refill();
        }
        while(!marks.empty() && marks.front().first <= consumed) {
            auto s  = marks.front().second;
            s.start = frame;
            g = g_target = s.gain;
            push(s);
            marks.pop_front();
        }
        if(fifo_r * 2 == fifo.size()) {
            continue; // nothing to play
        }
        const auto* const f = &fifo[fifo_r * 2];
        out[size_t(i) * 2] += f[0] * g * fade;
        out[size_t(i) * 2 + 1] += f[1] * g * fade;
        fifo_r += 1;
        consumed += 1;
        g += (g_target - g) * gain_ease;
    }
}

MusicStream::~MusicStream() {
    if(open) {
        ov_clear(&vf);
    }
    if(rs != nullptr) {
        soxr_delete(rs);
    }
}
