#pragma once
#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#include "../../ftavn/src/client/client.hpp"
#include "util/argument-parser.hpp"

// the index of name in a name table (enum <-> string), -1 if absent
auto name_index(const auto& names, const std::string_view name) -> int {
    const auto it = std::ranges::find(names, name);
    return it == names.end() ? -1 : int(it - names.begin());
}

enum class DisplayMode {
    wayland,
    kms,
    none,
};
constexpr auto display_mode_names = std::array{"wayland", "kms", "none"};

// Command-line options for sidecar (task 03-skeleton §2), parsed with cutil's
// args::Parser. parse_args() returns std::nullopt on error or --help (after printing).
struct Options {
    // output: --display wayland|kms|none (default: wayland in a wayland session, else kms)
    DisplayMode display  = DisplayMode::kms;
    bool        headless = false; // none: offscreen, no audio, fixed-step simulation

    // recording / scripting
    std::string record_dir;        // --record DIR
    int         record_every = 30; // --record-every N (frames)
    std::string script;            // --script FILE: timed keys and phone API calls

    // simulation
    double speed        = 1;  // --speed N (initial fast-forward x1/x4/x16, nearest)
    double max_sim_time = 0;  // --max-sim-time SEC (0 = unlimited)
    int    fps          = 30; // --fps N (headless simulation frame rate)

    // assets
    std::string font;              // --font PATH (regular and bold; default: Noto Sans CJK Regular / Bold)
    std::string data_dir = "data"; // --data DIR
    std::string music_dir;         // --music DIR: the music library (scanned at startup)
    std::string enforcement;       // --enforcement PATH: enforcement-point TSV (docs/enforcement.md); "" = off

    bool stats = false; // --stats: log per-second frame-time statistics

    // vehicle data (RCN)
    std::string vehicle_log;    // --vehicle-log FILE: replay a session log (JSONL) on the sim clock
    std::string vehicle_socket; // --vehicle-socket [PATH]: live from ftavnd ("" = off; PATH defaults to /run/ftavn.sock)

    // position: a GNSS receiver (NMEA) instead of the dummy one
    std::string gnss;             // --gnss DEV (serial port)
    int         gnss_baud = 9600; // --gnss-baud N
    std::string gnss_log;         // --gnss-log FILE: append every NMEA line with the receive time

    // phone web UI / API
    int         http_port = 8660; // --http-port N (0 = off)
    std::string www_dir;          // --www DIR (default: ui/phone of the repo, found from the executable)
    std::string bt_pair;          // --bt-pair PATH: the Free3 pairing script (default: os/pair-bt.sh of the repo, else /usr/lib/s660/pair-bt.sh)
};

namespace args {
template <>
inline auto from_string<std::string>(const CStr str) -> std::optional<std::string> {
    return str;
}

template <>
inline auto to_string<std::string>(const std::string& data) -> std::string {
    return data;
}
} // namespace args

inline auto parse_args(const int argc, const char* const* const argv) -> std::optional<Options> {
    auto       opts    = Options();
    auto       help    = false;
    auto       display = std::string();
    auto       parser  = args::Parser<std::string>();
    const auto opt     = args::ArgumentOpts{.state = args::State::Initialized};
    const auto def     = args::ArgumentOpts{.state = args::State::DefaultValue};
    parser.kwflag(&help, {"-h", "--help"}, "show this help", {.no_error_check = true});
    // display
    parser.kwarg(&display, {"--display"}, "MODE", "wayland (a window), kms (the DRM output directly, stretched to it: the HONDA HU) or none (no display, no audio, fixed-step simulation); default: wayland if WAYLAND_DISPLAY is set, else kms", opt);
    // simulation
    parser.kwarg(&opts.speed, {"--speed"}, "N", "initial fast-forward (1, 4 or 16; nearest) ", def);
    parser.kwarg(&opts.max_sim_time, {"--max-sim-time"}, "SEC", "stop after SEC simulated seconds, 0 = unlimited ", def);
    parser.kwarg(&opts.fps, {"--fps"}, "N", "headless simulation frame rate ", def);
    // recording
    parser.kwarg(&opts.record_dir, {"--record"}, "DIR", "write frame-NNNNNN.png into DIR", opt);
    parser.kwarg(&opts.record_every, {"--record-every"}, "N", "... every N frames ", def);
    parser.kwarg(&opts.script, {"--script"}, "FILE", "timed input, per line: '<sim_sec> <key>' or '<sim_sec> <METHOD> <path> [json]' (phone API)", opt);
    // assets
    parser.kwarg(&opts.font, {"--font"}, "PATH", "font for all text (default: Noto Sans CJK JP Regular / Bold)", opt);
    parser.kwarg(&opts.data_dir, {"--data"}, "DIR", "data directory ", def);
    parser.kwarg(&opts.music_dir, {"--music"}, "DIR", "music library: .ogg files (+ cover.jpg) in album directories", opt);
    parser.kwarg(&opts.enforcement, {"--enforcement"}, "PATH", "enforcement points (TSV from scripts/orbis-tsv.py): map icons and warnings", opt);
    // phone
    parser.kwarg(&opts.http_port, {"--http-port"}, "N", "web UI / API port, 0 = off ", def);
    parser.kwarg(&opts.www_dir, {"--www"}, "DIR", "web UI files (default: <repo>/ui/phone)", opt);
    parser.kwarg(&opts.bt_pair, {"--bt-pair"}, "PATH", "the Free3 pairing script for the web UI (default: <repo>/os/pair-bt.sh, else /usr/lib/s660/pair-bt.sh)", opt);
    // vehicle
    parser.kwarg(&opts.vehicle_log, {"--vehicle-log"}, "FILE", "replay RCN from a session log (JSONL recorded by ftavnd / proto/session.py)", opt);
    parser.kwarg(&opts.vehicle_socket, {"--vehicle-socket"}, "[PATH]", "live RCN from ftavnd's socket (default PATH: /run/ftavn.sock)", opt);
    // position
    parser.kwarg(&opts.gnss, {"--gnss"}, "DEV", "GNSS receiver (NMEA) on this serial port instead of the dummy GNSS", opt);
    parser.kwarg(&opts.gnss_baud, {"--gnss-baud"}, "N", "its baud rate ", def);
    parser.kwarg(&opts.gnss_log, {"--gnss-log"}, "FILE", "append its NMEA lines (with the receive time, s) to FILE", opt);
    // misc
    parser.kwflag(&opts.stats, {"--stats"}, "log per-second frame-time statistics");

    // --vehicle-socket without a PATH: the default socket (the parser has no
    // optional values)
    auto argv2 = std::vector<const char*>(argv, argv + argc);
    for(auto i = size_t(1); i < argv2.size(); i += 1) {
        if(std::string_view(argv2[i]) == "--vehicle-socket" && (i + 1 == argv2.size() || std::string_view(argv2[i + 1]).starts_with("-"))) {
            argv2.insert(argv2.begin() + ptrdiff_t(i + 1), ftavn::default_socket);
        }
    }
    if(!parser.parse(int(argv2.size()), argv2.data()) || help) {
        std::println(stderr, "usage: {} {}", argv[0], parser.get_help());
        std::println(stderr, "keys (also usable in --script):\n"
                             "  H heading/north-up   1/2/3 toll/winding/wide   F fast-forward   P pause\n"
                             "  D deviate (reroute)  Q/Esc quit\n"
                             "  F1/F2/F3/F4 screen: auto/HUD/nav/music\n"
                             "  N/B next/previous track  K play/pause\n"
                             "  G range  U shuffle  R repeat (the phone has the same controls)\n"
                             "  V invert the Select switch (HUD)  O replay the HUD opening\n"
                             "--script API lines call the phone API (docs/phone-ui.md), e.g.\n"
                             "  0 POST /debug/position {{\"lat\":33.8356,\"lon\":132.7616}}   (where the dummy car starts)\n"
                             "  0 POST /dest {{\"lat\":33.8521,\"lon\":132.7864,\"name\":\"...\"}}\n"
                             "  demo routes: scripts/demo/*.txt");
        return std::nullopt;
    }
    if(display.empty()) {
        opts.display = std::getenv("WAYLAND_DISPLAY") != nullptr ? DisplayMode::wayland : DisplayMode::kms;
    } else if(const auto i = name_index(display_mode_names, display); i >= 0) {
        opts.display = DisplayMode(i);
    } else {
        std::println(stderr, "--display {}: expected wayland, kms or none", display);
        return std::nullopt;
    }
    opts.headless = opts.display == DisplayMode::none;
    if(opts.fps <= 0) {
        opts.fps = 30;
    }
    return opts;
}
