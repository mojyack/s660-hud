#pragma once
#include <optional>
#include <print>
#include <string>
#include <utility>

#include "nav/geo.hpp"
#include "phone/share-url.hpp"
#include "util/argument-parser.hpp"
#include "util/split.hpp"

// Command-line options for s660-hud (task 03-skeleton §2), parsed with cutil's
// args::Parser. parse_args() returns std::nullopt on error or --help (after printing).
struct Options {
    // display mode
    bool hu         = false; // --hu: fullscreen, stretch 480x272 -> output (HU, like `hud -f`)
    bool fullscreen = false; // --fullscreen: borderless fullscreen, integer scale (PC)
    bool headless   = false; // --headless: offscreen, no real window/audio

    // recording / scripting
    std::string record_dir;        // --record DIR
    int         record_every = 30; // --record-every N (frames)
    std::string script;            // --script FILE

    // route
    std::optional<LatLon> from;   // --from lat,lon
    std::optional<LatLon> to;     // --to lat,lon
    std::string           preset; // --preset NAME
    std::string           cond;   // --cond LIST: initial search conditions, overriding the
                                  // preset's ("toll,notoll,winding,nowinding,wide,nowide")

    // overview / one-shot screenshots (task 05: route comparison)
    bool                                     overview = false; // --overview: north-up, scaled to fit the whole route
    std::optional<std::pair<LatLon, LatLon>> overview_box;     // --overview-box lat,lon,lat,lon (fixed extent, implies --overview)
    std::string                              shot;             // --shot PATH: once the route is solved, save one frame and exit

    // simulation
    double speed        = 1;  // --speed N (initial fast-forward x1/x4/x16, nearest)
    double max_sim_time = 0;  // --max-sim-time SEC (0 = unlimited)
    int    fps          = 30; // --fps N (headless simulation frame rate)

    // assets
    std::string font;              // --font PATH (regular)
    std::string font_bold;         // --font-bold PATH (default: --font if given, else Noto Sans CJK Bold)
    std::string data_dir = "data"; // --data DIR
    std::string music_dir;         // --music DIR: the music library (scanned at startup)
    std::string enforcement;       // --enforcement PATH: enforcement-point TSV (docs/enforcement.md); "" = off

    // sound
    bool        sound_test = false; // --sound-test: play all SE then exit
    std::string dump_se_dir;        // --dump-se DIR: write each SE to a WAV then exit

    bool stats = false; // --stats: log per-second frame-time statistics

    // vehicle data (RCN)
    std::string vehicle_log;          // --vehicle-log FILE: replay a session log (JSONL) on the sim clock
    double      vehicle_from = 0;     // --vehicle-from SEC: ... starting this far into it
    bool        vehicle_live = false; // --vehicle-live: live from ftavnd
    std::string vehicle_socket;       // --vehicle-socket PATH: ... at PATH (implies --vehicle-live)

    // phone web UI / API
    int         http_port = 8660; // --http-port N (0 = off)
    std::string www_dir;          // --www DIR (default: ui/phone of the repo, found from the executable)
};

namespace args {
using LatLonPair = std::pair<LatLon, LatLon>;

template <>
inline auto from_string<std::string>(const CStr str) -> std::optional<std::string> {
    return str;
}

template <>
inline auto to_string<std::string>(const std::string& data) -> std::string {
    return data;
}

template <>
inline auto from_string<std::optional<LatLon>>(const CStr str) -> std::optional<std::optional<LatLon>> {
    if(const auto ll = strict_latlon(str)) {
        return ll;
    }
    return std::nullopt;
}

template <>
inline auto to_string<std::optional<LatLon>>(const std::optional<LatLon>&) -> std::string {
    return {};
}

// lat1,lon1,lat2,lon2
template <>
inline auto from_string<std::optional<LatLonPair>>(const CStr str) -> std::optional<std::optional<LatLonPair>> {
    const auto e = split(str, ",");
    if(e.size() != 4) {
        return std::nullopt;
    }
    const auto a = strict_latlon(std::string(e[0]) + "," + std::string(e[1]));
    const auto b = strict_latlon(std::string(e[2]) + "," + std::string(e[3]));
    if(!a || !b) {
        return std::nullopt;
    }
    return std::optional(LatLonPair{*a, *b});
}

template <>
inline auto to_string<std::optional<LatLonPair>>(const std::optional<LatLonPair>&) -> std::string {
    return {};
}
} // namespace args

inline auto parse_args(const int argc, const char* const* const argv) -> std::optional<Options> {
    auto       opts   = Options();
    auto       help   = false;
    auto       parser = args::Parser<std::string, std::optional<LatLon>, std::optional<args::LatLonPair>>();
    const auto opt    = args::ArgumentOpts{.state = args::State::Initialized};
    const auto def    = args::ArgumentOpts{.state = args::State::DefaultValue};
    parser.kwflag(&help, {"-h", "--help"}, "show this help", {.no_error_check = true});
    // display
    parser.kwflag(&opts.hu, {"--hu"}, "fullscreen, stretch to output (HONDA HU, 720x480)");
    parser.kwflag(&opts.fullscreen, {"--fullscreen"}, "borderless fullscreen, keep aspect / integer scale (default: resizable window)");
    parser.kwflag(&opts.headless, {"--headless"}, "no display; render offscreen, no audio device");
    // route
    parser.kwarg(&opts.from, {"--from"}, "LAT,LON", "start position (WGS84 degrees)", opt);
    parser.kwarg(&opts.to, {"--to"}, "LAT,LON", "destination", opt);
    parser.kwarg(&opts.preset, {"--preset"}, "NAME", "built-in demo route: city, toll, winding, wide (nav/presets.hpp)", opt);
    parser.kwarg(&opts.cond, {"--cond"}, "LIST", "initial search conditions, override the preset: toll|notoll,winding|nowinding,wide|nowide", opt);
    parser.kwflag(&opts.overview, {"--overview"}, "north-up view fitted to the whole route (route comparison)");
    parser.kwarg(&opts.overview_box, {"--overview-box"}, "LAT1,LON1,LAT2,LON2", "fixed overview extent (implies --overview)", opt);
    parser.kwarg(&opts.shot, {"--shot"}, "PATH", "save one frame as PNG once the route is solved, then exit", opt);
    // simulation
    parser.kwarg(&opts.speed, {"--speed"}, "N", "initial fast-forward (1, 4 or 16; nearest) ", def);
    parser.kwarg(&opts.max_sim_time, {"--max-sim-time"}, "SEC", "stop after SEC simulated seconds, 0 = unlimited ", def);
    parser.kwarg(&opts.fps, {"--fps"}, "N", "headless simulation frame rate ", def);
    // recording
    parser.kwarg(&opts.record_dir, {"--record"}, "DIR", "write frame-NNNNNN.png into DIR", opt);
    parser.kwarg(&opts.record_every, {"--record-every"}, "N", "... every N frames ", def);
    parser.kwarg(&opts.script, {"--script"}, "FILE", "feed timed key presses: '<sim_sec> <key>' per line", opt);
    // assets
    parser.kwarg(&opts.font, {"--font"}, "PATH", "regular font (default: Noto Sans CJK JP Regular)", opt);
    parser.kwarg(&opts.font_bold, {"--font-bold"}, "PATH", "bold font (default: --font if given, else Noto Sans CJK JP Bold)", opt);
    parser.kwarg(&opts.data_dir, {"--data"}, "DIR", "data directory ", def);
    parser.kwarg(&opts.music_dir, {"--music"}, "DIR", "music library: .ogg files (+ cover.jpg) in album directories", opt);
    parser.kwarg(&opts.enforcement, {"--enforcement"}, "PATH", "enforcement points (TSV from scripts/orbis-tsv.py): map icons and warnings", opt);
    // sound
    parser.kwflag(&opts.sound_test, {"--sound-test"}, "play every sound effect once, then exit");
    parser.kwarg(&opts.dump_se_dir, {"--dump-se"}, "DIR", "write each sound effect to DIR/se-<kind>.wav, then exit", opt);
    // phone
    parser.kwarg(&opts.http_port, {"--http-port"}, "N", "web UI / API port, 0 = off ", def);
    parser.kwarg(&opts.www_dir, {"--www"}, "DIR", "web UI files (default: <repo>/ui/phone)", opt);
    // vehicle
    parser.kwarg(&opts.vehicle_log, {"--vehicle-log"}, "FILE", "replay RCN from a session log (JSONL recorded by ftavnd / proto/session.py)", opt);
    parser.kwarg(&opts.vehicle_from, {"--vehicle-from"}, "SEC", "start the replay this far into the log ", def);
    parser.kwflag(&opts.vehicle_live, {"--vehicle-live"}, "live RCN from ftavnd (/run/ftavn.sock)");
    parser.kwarg(&opts.vehicle_socket, {"--vehicle-socket"}, "PATH", "... from ftavnd's socket at PATH (implies --vehicle-live)", opt);
    // misc
    parser.kwflag(&opts.stats, {"--stats"}, "log per-second frame-time statistics");

    if(!parser.parse(argc, argv) || help) {
        std::println(stderr, "usage: {} {}", argv[0], parser.get_help());
        std::println(stderr, "keys (also usable in --script):\n"
                             "  H heading/north-up   1/2/3 toll/winding/wide   F fast-forward   P pause\n"
                             "  D deviate (reroute)  S screenshot              Q/Esc quit\n"
                             "  M music screen on/off  N/B next/previous track  K play/pause\n"
                             "  G range  U shuffle  R repeat (the phone has the same controls)\n"
                             "  V invert the Select switch (HUD)  O replay the HUD opening\n"
                             "\n"
                             "output: a window inside a wayland session, else the DRM output directly (KMS);\n"
                             "  NAV_DISPLAY=kms|wayland|headless overrides, e.g. NAV_DISPLAY=kms {} --hu",
                     argv[0]);
        return std::nullopt;
    }
    opts.overview |= opts.overview_box.has_value();
    if(opts.fps <= 0) {
        opts.fps = 30;
    }
    return opts;
}
