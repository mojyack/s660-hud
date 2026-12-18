// checks the stand-in player's range / shuffle / repeat rules (docs/phone-ui.md)
#include <cassert>
#include <set>

#include "player.hpp"

auto main() -> int {
    // two artists: X has albums 0 (3 tracks) and 1 (2), Y has album 2 (2)
    auto lib = Library();
    for(const auto& [artist, n] : {std::pair{"X", 3}, {"X", 2}, {"Y", 2}}) {
        lib.albums.push_back(Album{.artist = artist, .first = int(lib.tracks.size()), .count = n});
        for(auto i = 0; i < n; i += 1) {
            lib.tracks.push_back(Track{.duration = 10, .album = int(lib.albums.size() - 1)});
        }
    }
    using R = Player::Range;
    auto p  = Player();
    p.start(lib);
    assert(p.queue.size() == 3 && p.track() == &lib.tracks[0] && p.serial == 1);
    // repeat all: wraps within the album
    p.next(), p.next(), p.next();
    assert(p.track() == &lib.tracks[0] && p.dir == 1);
    p.set_range(R::artist);
    assert(p.queue.size() == 5 && p.track() == &lib.tracks[0]);
    p.set_range(R::all);
    assert(p.queue.size() == 7);
    // shuffle is never wider than the range, and narrows with it
    p.set_shuffle(R::artist);
    assert(p.shuffle == R::artist && p.track() == &lib.tracks[0]);
    p.set_range(R::album);
    assert(p.shuffle == R::album && p.queue.size() == 3);
    p.set_shuffle(R::all);
    assert(p.shuffle == R::album);
    assert((std::set(p.queue.begin(), p.queue.end()) == std::set{0, 1, 2}));
    // repeat one: the track restarts at its end
    p.set_shuffle(std::nullopt);
    p.repeat     = Player::Repeat::one;
    const auto s = p.serial;
    const auto* t = p.track();
    p.update(10.5);
    assert(p.track() == t && p.serial == s + 1 && p.pos == 0);
    // no repeat: stops (paused) at the end of the range
    p.repeat = Player::Repeat::none;
    p.prev(), p.prev(), p.prev();
    assert(p.qi == 0);
    for(auto i = 0; i < 5; i += 1) {
        p.update(10.5);
    }
    assert(p.qi == 2 && p.paused && p.next_track() == nullptr);
    // gapless follower: matches what finish() does
    assert(!p.follower());
    p.repeat = Player::Repeat::all;
    assert(p.follower() == 0);
    p.advance();
    assert(p.qi == 0 && !p.paused && p.follower() == 1);
    p.repeat = Player::Repeat::one;
    assert(p.follower() == 0);
    p.repeat = Player::Repeat::all;
    p.set_shuffle(R::album);
    p.qi = 2;
    assert(!p.follower()); // a shuffled lap's end: the next order is not made yet
    // stop / play_track
    p.stop();
    assert(p.paused && p.pos == 0);
    p.set_shuffle(std::nullopt);
    p.play_track(5);
    assert(p.track() == &lib.tracks[5] && p.queue.size() == 2 && !p.paused);
    return 0;
}
