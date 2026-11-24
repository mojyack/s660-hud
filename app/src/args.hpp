#pragma once
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "nav/geo.hpp"

// Command-line options for s660-hud (task 03-skeleton §2). Parsed by a small
// hand-rolled parser (rather than cutil's args::Parser) because several options
// take composite values ("lat,lon") and the --help text is worth laying out by
// hand. parse_args() returns std::nullopt on error or --help (after printing).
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
    std::optional<std::pair<LatLon, LatLon>> overview_box;     // --overview-box lat,lon,lat,lon (fixed extent)
    std::string                              shot;             // --shot PATH: once the route is solved, save one frame and exit

    // simulation
    double speed        = 1;  // --speed N (initial fast-forward x1/x4/x16, nearest)
    double max_sim_time = 0;  // --max-sim-time SEC (0 = unlimited)
    int    fps          = 30; // --fps N (headless simulation frame rate)

    // assets
    std::string font;              // --font PATH (regular)
    std::string font_bold;         // --font-bold PATH (default: --font if given, else Noto Sans CJK Bold)
    std::string data_dir = "data"; // --data DIR

    // sound
    bool        sound_test = false; // --sound-test: play all SE then exit
    std::string dump_se_dir;        // --dump-se DIR: write each SE to a WAV then exit

    bool stats = false; // --stats: log per-second frame-time statistics
};

inline auto parse_latlon(const std::string_view s) -> std::optional<LatLon> {
    const auto comma = s.find(',');
    if(comma == std::string_view::npos) {
        return std::nullopt;
    }
    errno           = 0;
    const auto lat  = std::strtod(std::string(s.substr(0, comma)).c_str(), nullptr);
    const auto err1 = errno;
    errno           = 0;
    const auto lon  = std::strtod(std::string(s.substr(comma + 1)).c_str(), nullptr);
    if(err1 != 0 || errno != 0) {
        return std::nullopt;
    }
    return LatLon{lat, lon};
}

inline auto print_usage(const char* const argv0) -> void {
    std::fprintf(stderr,
                 "usage: %s [options]\n"
                 "\n"
                 "display:\n"
                 "  --hu                 fullscreen, stretch to output (HONDA HU, 720x480)\n"
                 "  --fullscreen         borderless fullscreen, keep aspect / integer scale\n"
                 "  (default)            resizable window, integer scale\n"
                 "  --headless           no display; render offscreen, no audio device\n"
                 "\n"
                 "route:\n"
                 "  --from lat,lon       start position (WGS84 degrees)\n"
                 "  --to lat,lon         destination\n"
                 "  --preset NAME        use a built-in demo route (see below)\n"
                 "  --cond LIST          initial search conditions (comma separated, override the preset):\n"
                 "                       toll|notoll, winding|nowinding, wide|nowide\n"
                 "  --overview           north-up view fitted to the whole route (route comparison)\n"
                 "  --overview-box a,b,c,d  fixed overview extent: lat1,lon1,lat2,lon2\n"
                 "  --shot PATH          save one frame as PNG once the route is solved, then exit\n"
                 "\n"
                 "simulation:\n"
                 "  --speed N            initial fast-forward (1, 4 or 16; nearest)\n"
                 "  --max-sim-time SEC   stop after SEC simulated seconds (headless safety)\n"
                 "  --fps N              headless simulation frame rate (default 30)\n"
                 "\n"
                 "recording:\n"
                 "  --record DIR         write frame-NNNNNN.png into DIR\n"
                 "  --record-every N     ... every N frames (default 30)\n"
                 "  --script FILE        feed timed key presses: '<sim_sec> <key>' per line\n"
                 "\n"
                 "assets:\n"
                 "  --font PATH          regular font (default: Noto Sans CJK JP Regular)\n"
                 "  --font-bold PATH     bold font (default: --font if given, else Noto Sans CJK JP Bold)\n"
                 "  --data DIR           data directory (default: data)\n"
                 "\n"
                 "sound:\n"
                 "  --sound-test         play every sound effect once, then exit\n"
                 "  --dump-se DIR        write each sound effect to DIR/se-<kind>.wav, then exit\n"
                 "\n"
                 "misc:\n"
                 "  --stats              log per-second frame-time statistics\n"
                 "  -h, --help           show this help\n"
                 "\n"
                 "keys (also usable in --script):\n"
                 "  H heading/north-up   1/2/3 toll/winding/wide   F fast-forward   P pause\n"
                 "  D deviate (reroute)  S screenshot              Q/Esc quit\n"
                 "\n"
                 "presets: city, toll, winding, wide  (see --preset; coordinates in src/presets.hpp)\n"
                 "\n"
                 "output: a window inside a wayland session, else the DRM output directly (KMS);\n"
                 "  NAV_DISPLAY=kms|wayland|headless overrides, e.g. NAV_DISPLAY=kms %s --hu\n",
                 argv0, argv0);
}

inline auto parse_args(const int argc, char* const* const argv) -> std::optional<Options> {
    auto       opts = Options();
    const auto need = [&](const int i) -> const char* {
        if(i + 1 >= argc) {
            std::fprintf(stderr, "error: %s needs an argument\n", argv[i]);
            return nullptr;
        }
        return argv[i + 1];
    };
    for(auto i = 1; i < argc; i += 1) {
        const auto a = std::string_view(argv[i]);
        if(a == "-h" || a == "--help") {
            print_usage(argv[0]);
            return std::nullopt;
        } else if(a == "--hu") {
            opts.hu = true;
        } else if(a == "--fullscreen") {
            opts.fullscreen = true;
        } else if(a == "--headless") {
            opts.headless = true;
        } else if(a == "--stats") {
            opts.stats = true;
        } else if(a == "--sound-test") {
            opts.sound_test = true;
        } else if(a == "--from" || a == "--to") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            const auto ll = parse_latlon(v);
            if(!ll) {
                std::fprintf(stderr, "error: bad lat,lon: %s\n", v);
                return std::nullopt;
            }
            (a == "--from" ? opts.from : opts.to) = *ll;
            i += 1;
        } else if(a == "--preset") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.preset = v;
            i += 1;
        } else if(a == "--cond" || a == "--shot") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            (a == "--cond" ? opts.cond : opts.shot) = v;
            i += 1;
        } else if(a == "--overview") {
            opts.overview = true;
        } else if(a == "--overview-box") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            const auto sv = std::string_view(v);
            // lat1,lon1,lat2,lon2: split at the second comma
            const auto c1 = sv.find(',');
            const auto c2 = c1 == std::string_view::npos ? c1 : sv.find(',', c1 + 1);
            const auto a1 = c2 == std::string_view::npos ? std::nullopt : parse_latlon(sv.substr(0, c2));
            const auto a2 = c2 == std::string_view::npos ? std::nullopt : parse_latlon(sv.substr(c2 + 1));
            if(!a1 || !a2) {
                std::fprintf(stderr, "error: bad --overview-box: %s\n", v);
                return std::nullopt;
            }
            opts.overview_box = std::pair{*a1, *a2};
            opts.overview     = true;
            i += 1;
        } else if(a == "--record") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.record_dir = v;
            i += 1;
        } else if(a == "--record-every") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.record_every = std::atoi(v);
            i += 1;
        } else if(a == "--script") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.script = v;
            i += 1;
        } else if(a == "--speed") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.speed = std::strtod(v, nullptr);
            i += 1;
        } else if(a == "--max-sim-time") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.max_sim_time = std::strtod(v, nullptr);
            i += 1;
        } else if(a == "--fps") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.fps = std::atoi(v);
            i += 1;
        } else if(a == "--font") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.font = v;
            i += 1;
        } else if(a == "--font-bold") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.font_bold = v;
            i += 1;
        } else if(a == "--data") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.data_dir = v;
            i += 1;
        } else if(a == "--dump-se") {
            const auto v = need(i);
            if(v == nullptr) {
                return std::nullopt;
            }
            opts.dump_se_dir = v;
            i += 1;
        } else {
            std::fprintf(stderr, "error: unknown option: %s (try --help)\n", argv[i]);
            return std::nullopt;
        }
    }
    if(opts.fps <= 0) {
        opts.fps = 30;
    }
    return opts;
}
