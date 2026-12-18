#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <coop/generator.hpp>
#include <nlohmann/json.hpp>

#include "../nav/geo.hpp"
#include "bt.hpp"
#include "http-server.hpp"

struct App;

// The phone's HTTP API (docs/phone-ui.md, prompts/phone-ui-impl.md §3) and the
// Web UI's static files. Runs on the main loop, so it reads and changes App /
// NavScreen state directly.
struct PhoneApi {
    struct Share {
        std::string name, addr, url;
        LatLon      ll;
        bool        approx = false; // the shortcut's fallback (address geocoded on the phone)
        double      at     = 0;     // App::real_now when it arrived
    };
    static constexpr auto share_s = 60.0; // a share is dropped this long after it arrives (docs/keyboard-control.md)
    struct Place {
        int         id = 0;
        std::string name, addr;
        LatLon      ll;
    };

    App*                 app = nullptr;
    HttpServer           http;
    std::string          www_dir;
    std::string          places_path;
    std::string          settings_path;  // empty: not persisted (scripted / demo runs)
    std::string          saved_settings; // last written, to write only on change
    std::optional<Share> share;
    std::vector<Place>   places;
    std::string          dest_addr; // for the state; the name and coordinates live in NavScreen
    Bt                   bt;        // the key control's Bluetooth keyboard (/bt/*)

    // persist: load <data>/settings.json now and keep it up to date
    auto init(App& app, uint16_t port, std::string www_dir, std::string data_dir, bool persist) -> bool;
    auto handle(const HttpRequest& req) -> HttpResponse;
    // start guidance to a place (POST /dest, the keys' route action)
    auto guide_to(LatLon ll, std::string name, std::string addr) -> void;
    // drop the share once share_s has passed (every frame, before anything uses it)
    auto expire_share() -> void;
    auto state() const -> nlohmann::json;
    auto static_file(const std::string& path) const -> HttpResponse;
    // the music player's part of /state, and the /music* requests (nullopt: not one)
    auto music_state() const -> nlohmann::json;
    auto music_library() const -> nlohmann::json;
    auto handle_music(const HttpRequest& req, const nlohmann::json& body) -> std::optional<HttpResponse>;
    auto load_places() -> void;
    auto save_places() const -> bool;
    // search conditions, orientation, zoom step, HU screen and the destination
    auto settings() const -> nlohmann::json;
    auto spectrum_json() const -> nlohmann::json; // the screens' spectrum styles
    auto load_settings() -> void;
    auto save_settings_if_changed() -> void;
    // checks for changes every second (phone, keys, the end of guidance alike)
    auto persist_task() -> coop::Async<void>;
};
