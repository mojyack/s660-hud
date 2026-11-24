#pragma once
#include <algorithm>
#include <optional>
#include <random>
#include <vector>

#include "library.hpp"

// Playback state as docs/phone-ui.md defines it (range, shuffle within the
// range, repeat). Stand-in player: the position runs on a timer, no audio yet
// (docs/todo.md).
struct Player {
    enum class Range { album, artist, all };
    enum class Repeat { none, one, all };

    const Library*       lib = nullptr;
    std::vector<int>     queue; // track indices in play order
    int                  qi      = 0;
    double               pos     = 0; // s into the current track
    bool                 paused  = false;
    Range                range   = Range::album;
    std::optional<Range> shuffle; // never wider than range
    Repeat               repeat = Repeat::all;
    int                  serial = 0; // +1 whenever a track (re)starts
    int                  dir    = 1; // the last change: +1 forward, -1 back
    std::mt19937         rng{1};     // fixed seed: reproducible demos

    auto start(const Library& l) -> void {
        lib = &l;
        if(!l.tracks.empty()) {
            rebuild(0);
            begin(qi, 1);
        }
    }
    auto track() const -> const Track* {
        return lib != nullptr && !queue.empty() ? &lib->tracks[size_t(queue[size_t(qi)])] : nullptr;
    }
    // where "next" goes (nullptr: the end, no repeat)
    auto next_track() const -> const Track* {
        if(queue.empty() || (qi + 1 >= int(queue.size()) && repeat == Repeat::none)) {
            return nullptr;
        }
        return &lib->tracks[size_t(queue[size_t(qi + 1) % queue.size()])];
    }

    auto next() -> void {
        if(queue.empty()) {
            return;
        }
        if(qi + 1 >= int(queue.size()) && shuffle) {
            reshuffle(); // a new order for the next lap
            begin(0, 1);
            return;
        }
        begin((qi + 1) % int(queue.size()), 1);
    }
    auto prev() -> void {
        if(!queue.empty()) {
            begin(qi > 0 ? qi - 1 : repeat == Repeat::all ? int(queue.size()) - 1 : 0, -1);
        }
    }
    auto update(const double dt) -> void {
        const auto* const t = track();
        if(t == nullptr || paused) {
            return;
        }
        pos += dt;
        if(pos < t->duration) {
            return;
        }
        if(repeat == Repeat::one) {
            begin(qi, 1);
        } else if(qi + 1 < int(queue.size()) || repeat == Repeat::all) {
            next();
        } else {
            pos    = t->duration; // the end of the range
            paused = true;
        }
    }
    auto set_range(const Range r) -> void {
        range = r;
        if(shuffle && *shuffle > r) {
            shuffle = r; // shuffle is narrowed with the range
        }
        rebuild(queue.empty() ? 0 : queue[size_t(qi)]);
    }
    auto set_shuffle(const std::optional<Range> s) -> void {
        shuffle = s && *s > range ? range : s;
        rebuild(queue.empty() ? 0 : queue[size_t(qi)]);
    }

  private:
    auto begin(const int i, const int d) -> void {
        qi     = i;
        pos    = 0;
        dir    = d;
        paused = false;
        serial += 1;
    }
    auto in_range(const Track& a, const Track& b, const Range r) const -> bool {
        return r == Range::all || (r == Range::album ? a.album == b.album : lib->albums[size_t(a.album)].artist == lib->albums[size_t(b.album)].artist);
    }
    // shuffle each run of the queue that shares the shuffle scope
    auto reshuffle() -> void {
        for(auto b = queue.begin(); b != queue.end();) {
            const auto& first = lib->tracks[size_t(*b)];
            const auto  e     = std::find_if(b, queue.end(), [&](const int t) { return !in_range(lib->tracks[size_t(t)], first, *shuffle); });
            std::shuffle(b, e, rng);
            b = e;
        }
    }
    // the queue for the range around track `cur`, keeping cur playing
    auto rebuild(const int cur) -> void {
        queue.clear();
        const auto& c = lib->tracks[size_t(cur)];
        for(auto i = 0; i < int(lib->tracks.size()); i += 1) {
            if(in_range(lib->tracks[size_t(i)], c, range)) {
                queue.push_back(i);
            }
        }
        if(shuffle) {
            reshuffle();
        }
        qi = int(std::find(queue.begin(), queue.end(), cur) - queue.begin());
    }
};
