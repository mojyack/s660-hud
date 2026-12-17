#pragma once
#include <future>
#include <string>

#include "../core/anim.hpp"
#include "../core/render/renderer.hpp"
#include "../core/render/text.hpp"
#include "../core/spectrum.hpp"
#include "player.hpp"

// The HU music screen (docs/music-hu.md): blurred cover background, cover,
// title (scrolls when long), artist / album, position, the two state pills
// and the next track. Display only: the phone drives the player.
struct MusicScreen {
    // what one track shows; strings are laid out once per change
    struct View {
        const Track* t  = nullptr;
        const Album* al = nullptr;
        int          no = 0, total = 0; // within the album
        int          tw = 0;            // title width (lg)
        std::string  sub;               // "artist — album", fitted
        std::string  len;               // "3:52"
        std::string  num, tot;          // "3", "/ 12"
        double       pos = 0;           // s; frozen when it becomes `prev`
        int          serial = -1;       // the player serial it was made at
        float        mq  = 0;           // title scroll offset (px); frozen when it becomes `prev`
    };

    const Player*   player   = nullptr;
    Renderer*       r        = nullptr;
    TextCache*      text     = nullptr;
    const Spectrum* spectrum = nullptr; // the background's
    SpectrumLayer   spectrum_layer;

    View cur, prev;
    int  serial = -1;            // player serial `cur` shows
    Anim chg    = {1, 0.5f};     // track change
    Anim bgk    = {1, 0.45f};    // background crossfade (album change)
    bool album_move = false;     // the running change moved to another album (cover slides)
    int  dirn       = 1;         // +1: the new cover comes from the right

    // cover / background textures: [slot] = current, [slot ^ 1] = the previous album
    GLuint art[2] = {}, bg[2] = {};
    bool   has[2] = {};
    int    slot   = 0;
    // the cover of the next album decodes off the main thread; the change starts once it is ready
    std::future<Cover> pending;
    View               pending_view;

    Anim                   pause_k = {0, 0.2f};
    Anim                   shuf_k  = {0, 0.2f};
    Anim                   rep_k   = {0, 0.2f};
    Anim                   one_k   = {0, 0.25f};
    Crossfade<int>         range;
    Crossfade<std::string> next; // "次  <title>"
    const Track*           next_t = nullptr;
    // no track to show (set by the app): loading / no library / empty
    std::string            empty_msg, empty_hint;
    Crossfade<std::string> empty_t, empty_h;
    Anim                   ready = {0, 0.3f}; // the empty screen fades into the player once a track is there
    GeomBatch              batch;

    auto init(const Player& p, Renderer& r, TextCache& text) -> void;
    auto deinit() -> void;
    // every frame, shown or not (keeps up with the player). The first track's
    // view waits until the screen is shown: its title glyphs cost 160-190 ms on
    // the Zero 2W, which the HUD dropped as a frame when the library scan ended
    auto update(double real_dt, bool shown) -> void;
    auto render() -> void;

  private:
    // f(view, opacity, shift) for what a track change shows: the old view leaving
    // (shift 0 -> -1) and the new one coming (1 -> 0); at rest only cur
    template <class F>
    auto each_view(const F& f) const -> void {
        if(const auto ke = chg.value(); chg.t < 1) {
            f(prev, 1 - ke, -ke);
            f(cur, ke, 1 - ke);
        } else {
            f(cur, 1.f, 0.f);
        }
    }
    auto make_view() -> View;
    auto start_change(View v, bool album) -> void;
    auto draw_bg(int s, float a) -> void;
    auto draw_art(int s, float x, float sc, float a, float dim) -> void;
    auto draw_texts(const View& v, float a, float dy) -> void;
    auto draw_pills() -> void;
    auto draw_empty(float a) -> void;
    auto render_player() -> void;
};
