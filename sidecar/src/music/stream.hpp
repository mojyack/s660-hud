#pragma once
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include <soxr.h>
#include <vorbis/vorbisfile.h>

// The music audio: decodes .ogg files on the audio thread (Sound::music) at
// Sound::rate, resampling other rates. The main thread says what to play;
// the stream says what is heard (a list of segments in stream frames).
// - gapless: the follower (the track after the current one) is opened as
//   soon as the current one runs out, in the same write
// - gain (ReplayGain x volume) is per source; it switches exactly at a gapless
//   boundary and eases on a volume change
// - jumps and pause / resume fade over 10 ms (no clicks)
// Commands carry a token (the main thread's counter) that comes back in heard().
struct MusicStream {
    struct Source {
        int         token = -1;
        int         track = -1; // library index; -1: none
        std::string path;
        double      pos  = 0; // s, where to start (jumps only)
        float       gain = 1;
    };
    struct Heard {
        int    token = -1; // -1: nothing played yet
        int    track = -1;
        double pos   = 0;
        bool   ended = false; // the track ran out and nothing followed
    };

    // --- main thread ---
    auto play(Source s) -> void;   // jump now (fades the current out first)
    auto follow(Source s) -> void; // the gapless follower (track -1: none)
    auto set_paused(bool p) -> void;
    auto set_gain(float g) -> void; // the current source's gain (volume / ReplayGain mode change)
    // what is heard at stream frame `frame` (Sound::heard)
    auto heard(uint64_t frame) -> Heard;

    // --- audio thread (Sound::music) ---
    auto fill(float* out, int frames, uint64_t at) -> void;
    ~MusicStream();

  private:
    struct Segment {
        uint64_t start = 0; // stream frame
        int      token = -1, track = -1;
        double   pos0    = 0;
        bool     playing = false, ended = false;
        float    gain = 1; // applied at the boundary (gapless)
    };

    // shared, under `lock`
    std::mutex          lock;
    std::deque<Segment> segments; // heard() drops the past ones
    Source              cmd_play, cmd_follow;
    int                 play_ver = 0, follow_ver = 0, gain_ver = 0;
    bool                cmd_paused = false;
    float               cmd_gain   = 1;

    // audio thread only
    int                                      seen_play = 0, seen_follow = 0, seen_gain = 0;
    Source                                   cur, next, pending; // pending: the jump waiting for the fade-out
    OggVorbis_File                           vf       = {};
    bool                                     open     = false;
    int                                      channels = 2, src_rate = 0;
    soxr_t                                   rs = nullptr;
    std::vector<float>                       fifo; // interleaved stereo at Sound::rate
    size_t                                   fifo_r = 0;
    uint64_t                                 pushed = 0, consumed = 0; // fifo frames, ever
    std::deque<std::pair<uint64_t, Segment>> marks;                    // segments starting at fifo frame `first`
    std::vector<float>                       tmp_in, tmp_out;
    Segment                                  last; // the latest segment emitted
    bool                                     jumping = false;
    float                                    fade = 0, g = 1, g_target = 1;

    auto push(Segment s) -> void;
    auto open_source(const Source& s, bool reset) -> bool;
    auto refill() -> void;
    auto pos_at(uint64_t frame) const -> double;
};
