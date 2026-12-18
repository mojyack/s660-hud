#include "phone-api.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

#include <coop/promise.hpp>
#include <coop/timer.hpp>
#include <unistd.h>

#include "../app.hpp"
#include "../core/log.hpp"
#include "../core/time.hpp"
#include "../util/charconv.hpp"
#include "share-url.hpp"

namespace {
using json = nlohmann::json;

auto ok(json j = json::object()) -> HttpResponse {
    return {200, "application/json", j.dump()};
}

auto err(const int status, const std::string& msg) -> HttpResponse {
    return {status, "application/json", json{{"error", msg}}.dump()};
}

auto str(const json& j, const char* const key, const size_t max = 200) -> std::optional<std::string> {
    if(!j.contains(key) || !j[key].is_string()) {
        return std::nullopt;
    }
    auto s = j[key].get<std::string>();
    if(s.size() > max) {
        s.resize(max); // ponytail: may cut a UTF-8 sequence; names are short in practice
    }
    return s;
}

// a number, or a string holding one (iOS Shortcuts sends text unless told otherwise)
auto number(const json& j, const char* const key) -> std::optional<double> {
    if(!j.contains(key)) {
        return std::nullopt;
    }
    if(j[key].is_number()) {
        return j[key].get<double>();
    }
    if(j[key].is_string()) {
        const auto s   = j[key].get<std::string>();
        auto*      end = (char*)nullptr;
        const auto v   = std::strtod(s.c_str(), &end);
        if(!s.empty() && *end == '\0') {
            return v;
        }
    }
    return std::nullopt;
}

auto latlon(const json& j, const char* const lat, const char* const lon) -> std::optional<LatLon> {
    const auto a = number(j, lat);
    const auto o = number(j, lon);
    if(!a || !o) {
        return std::nullopt;
    }
    const auto ll = LatLon{*a, *o};
    if(std::abs(ll.lat) > 90 || std::abs(ll.lon) > 180 || (ll.lat == 0 && ll.lon == 0)) {
        return std::nullopt;
    }
    return ll;
}

// a power cut mid-write leaves the old file: write a temporary, fsync, rename
// a Bluetooth address, "AA:BB:CC:DD:EE:FF"
auto is_addr(const std::string_view a) -> bool {
    if(a.size() != 17) {
        return false;
    }
    for(auto i = 0uz; i < a.size(); i += 1) {
        if(i % 3 == 2 ? a[i] != ':' : !std::isxdigit(static_cast<unsigned char>(a[i]))) {
            return false;
        }
    }
    return true;
}

auto same_addr(const std::string_view a, const std::string_view b) -> bool {
    return a.size() == b.size() && std::ranges::equal(a, b, [](const char x, const char y) { return std::tolower(x) == std::tolower(y); });
}

// the uniq of every input device (a Bluetooth device's address: hidp, uhid from bluetoothd); sysfs, readable by anyone
auto input_uniqs() -> std::vector<std::string> {
    auto r  = std::vector<std::string>();
    auto ec = std::error_code();
    for(const auto& e : std::filesystem::directory_iterator("/sys/class/input", ec)) {
        auto in = std::ifstream(e.path() / "uniq");
        auto u  = std::string();
        if(e.path().filename().string().starts_with("input") && std::getline(in, u) && !u.empty()) {
            r.push_back(std::move(u));
        }
    }
    return r;
}

auto write_file_atomic(const std::string& path, const std::string& text) -> bool {
    const auto tmp = path + ".tmp";
    auto*      f   = std::fopen(tmp.c_str(), "w");
    ensure(f != nullptr, "phone: cannot write {}", tmp);
    const auto wrote = std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0 && fsync(fileno(f)) == 0;
    std::fclose(f);
    ensure(wrote && std::rename(tmp.c_str(), path.c_str()) == 0, "phone: cannot write {}", path);
    return true;
}

// a whole file, nullopt if it cannot be read
auto read_file(const std::filesystem::path& path) -> std::optional<std::string> {
    auto in = std::ifstream(path, std::ios::binary);
    if(!in) {
        return std::nullopt;
    }
    auto ss = std::ostringstream();
    ss << in.rdbuf();
    return ss.str();
}

auto content_type(const std::string& path) -> const char* {
    const auto ext = std::filesystem::path(path).extension();
    return ext == ".html"   ? "text/html; charset=utf-8"
           : ext == ".css"  ? "text/css; charset=utf-8"
           : ext == ".js"   ? "text/javascript; charset=utf-8"
           : ext == ".png"  ? "image/png"
           : ext == ".svg"  ? "image/svg+xml"
           : ext == ".json" ? "application/json"
                            : "application/octet-stream";
}
} // namespace

auto PhoneApi::init(App& a, const uint16_t port, std::string www, std::string data_dir, const bool persist) -> bool {
    app         = &a;
    www_dir     = std::move(www);
    places_path = (std::filesystem::path(data_dir) / "places.json").string();
    load_places();
    if(persist) {
        settings_path = (std::filesystem::path(data_dir) / "settings.json").string();
        load_settings();
    } else {
        LOG_INFO(logger, "phone: --script / --record / --http-port 0: settings are not loaded or saved");
    }
    LOG_INFO(logger, "phone: web ui {}, places {} ({})", www_dir, places_path, places.size());
    if(port == 0) {
        return true; // no server: the API is only called from --script
    }
    http.handler = [this](const HttpRequest& req) { return handle(req); };
    return http.init(port);
}

auto PhoneApi::load_places() -> void {
    auto in = std::ifstream(places_path);
    if(!in) {
        return;
    }
    const auto j = json::parse(in, nullptr, false);
    if(!j.is_array()) {
        LOG_WARN(logger, "phone: {} is not a JSON array, ignored", places_path);
        return;
    }
    for(const auto& e : j) {
        const auto ll = latlon(e, "lat", "lon");
        if(!ll || !e.contains("id") || !e["id"].is_number_integer()) {
            continue;
        }
        places.push_back({e["id"].get<int>(), str(e, "name").value_or(""), str(e, "addr").value_or(""), *ll});
    }
}

auto PhoneApi::save_places() const -> bool {
    auto j = json::array();
    for(const auto& p : places) {
        j.push_back({{"id", p.id}, {"name", p.name}, {"addr", p.addr}, {"lat", p.ll.lat}, {"lon", p.ll.lon}});
    }
    return write_file_atomic(places_path, j.dump(1));
}

auto PhoneApi::spectrum_json() const -> json {
    return {{"hud", spectrum_style_names[size_t(app->hud.spectrum_layer.want)]}, {"music", spectrum_style_names[size_t(app->music.spectrum_layer.want)]}};
}

auto PhoneApi::settings() const -> json {
    const auto& nav = app->nav;
    auto        j   = json{
        {"toll", nav.options.use_tolls},
        {"winding", nav.options.winding},
        {"wide", nav.options.wide},
        {"orient", nav.north_up ? "north" : "head"},
        {"zoom", nav.zoom_step},
        {"hu", app->hu_mode_name()},
        {"dest", nullptr},
        {"music", app->music_settings()},
        {"noise", {{"road", app->noise.road}, {"engine", app->noise.engine}}},
        {"keys", app->key_codes},
        {"spectrum", spectrum_json()},
    };
    if(nav.have_dest) {
        j["dest"] = {{"lat", nav.dest.lat}, {"lon", nav.dest.lon}, {"name", nav.dest_name}, {"addr", dest_addr}};
    }
    return j;
}

// the same fields as PUT /settings, plus the destination (searched again now)
auto PhoneApi::load_settings() -> void {
    auto in = std::ifstream(settings_path);
    if(!in) {
        return;
    }
    const auto j = json::parse(in, nullptr, false);
    if(!j.is_object()) {
        LOG_WARN(logger, "phone: {} is not a JSON object, ignored", settings_path);
        return;
    }
    handle({"PUT", "/settings", "", j.dump()});
    if(j.contains("music") && j["music"].is_object()) {
        app->music_restore = j["music"];
    }
    if(j.contains("dest") && j["dest"].is_object()) {
        handle({"POST", "/dest", "", j["dest"].dump()});
    }
    saved_settings = settings().dump();
    LOG_INFO(logger, "phone: settings loaded from {}", settings_path);
}

auto PhoneApi::save_settings_if_changed() -> void {
    if(settings_path.empty()) {
        return;
    }
    if(auto now = settings().dump(); now != saved_settings && write_file_atomic(settings_path, now)) {
        saved_settings = std::move(now);
    }
}

auto PhoneApi::persist_task() -> coop::Async<void> {
    while(true) {
        co_await coop::sleep(std::chrono::seconds(1));
        save_settings_if_changed();
    }
}

auto PhoneApi::expire_share() -> void {
    if(share && app->real_now - share->at >= share_s - 1e-3) { // 1 ms: real_now is a sum of frame times
        LOG_INFO(logger, "phone: share '{}' expired", share->name);
        share.reset();
    }
}

auto PhoneApi::state() const -> json {
    const auto& nav   = app->nav;
    const auto  here  = nav.last_fix.pos;
    const auto  route = nav.route_state();
    auto        j     = json{
        {"route", route_state_names[size_t(route)]},
        {"cond", {{"toll", nav.options.use_tolls}, {"winding", nav.options.winding}, {"wide", nav.options.wide}}},
        {"orient", nav.north_up ? "north" : "head"},
        {"zoom", nav.zoom_step},
        {"hu", app->hu_mode_name()},
        {"hu_eff", screen_names[size_t(app->hu_screen())]},
        {"pos", {{"lat", here.lat}, {"lon", here.lon}}},
        {"noise", {{"road", app->noise.road}, {"engine", app->noise.engine}, {"boost", app->noise.boost}}},
        {"spectrum", spectrum_json()},
    };
    if(route != RouteState::none) {
        auto d = json{
            {"name", nav.dest_name.empty() ? "目的地" : nav.dest_name},
            {"addr", dest_addr},
            {"lat", nav.dest.lat},
            {"lon", nav.dest.lon},
            {"error", nav.route_error},
        };
        if(nav.tracker.has) {
            d["remain_m"] = nav.track.remaining_m;
            d["dur_s"]    = nav.track.eta_s;
            d["eta_sod"]  = nav.ui_state.eta_clock_sec;
            d["toll_m"]   = nav.current_route.toll_m; // ponytail: whole route, not the part still ahead
        }
        j["dest"] = d;
    }
    if(share) {
        j["share"] = {
            {"name", share->name},
            {"addr", share->addr},
            {"lat", share->ll.lat},
            {"lon", share->ll.lon},
            {"approx", share->approx},
            {"age_s", int(app->real_now - share->at)},
            {"left_s", std::max(0.0, share->at + share_s - app->real_now)},
            {"dist_m", geo::distance_m(here, share->ll)},
        };
    }
    auto pl = json::array();
    for(const auto& p : places) {
        pl.push_back({{"id", p.id}, {"name", p.name}, {"addr", p.addr}, {"lat", p.ll.lat}, {"lon", p.ll.lon}, {"dist_m", geo::distance_m(here, p.ll)}});
    }
    j["places"] = pl;
    j["music"]  = music_state();
    // the Bluetooth keyboard: connected when one of its input devices is there (uniq: its address)
    const auto uniqs = input_uniqs();
    auto       devs  = json::array();
    for(const auto& d : bt.devices) {
        const auto connected = std::ranges::any_of(uniqs, [&](const std::string& u) { return same_addr(u, d.addr); });
        devs.push_back({{"addr", d.addr}, {"name", d.name}, {"connected", connected}});
    }
    auto found = json::array();
    for(const auto& f : bt.found) {
        found.push_back({{"addr", f.addr}, {"kind", f.kind}, {"name", f.name}});
    }
    j["bt"] = {
        {"can_pair", bt.connected()},
        {"devices", devs},
        {"op", Bt::op_names[size_t(bt.op)]},
        {"found", found},
        {"target", bt.target},
        {"result", Bt::result_names[size_t(bt.result)]},
        {"name", bt.name},
        {"reason", bt.reason},
    };
    j["keys"] = {
        {"codes", app->key_codes},
        {"learn", app->key_learn ? json(*app->key_learn + 1) : json(nullptr)},
    };
    return j;
}

auto PhoneApi::music_state() const -> json {
    const auto& p   = app->player;
    const auto& lib = app->library;
    const auto* t   = p.track();
    auto        j   = app->music_settings();
    if(!j.is_object()) {
        j = json::object(); // nothing saved, library not read yet
    }
    j.erase("path");
    j.erase("pos");
    j.erase("paused");
    j["loaded"]  = !app->library_scan.valid() && !app->opts.music_dir.empty();
    j["tracks"]  = lib.tracks.size();
    j["playing"] = t != nullptr && !p.paused;
    j["track"]   = nullptr;
    if(t != nullptr) {
        const auto& al = lib.albums[size_t(t->album)];
        j["track"]     = {
            {"id", t - lib.tracks.data()},
            {"title", t->title},
            {"artist", app->library.artist(*t)},
            {"album", t->album},
            {"album_name", al.name},
            {"album_artist", al.artist},
            {"no", t->no},
            {"len", t->duration},
            {"pos", p.pos},
        };
        const auto* const n = p.next_track();
        j["next"]           = n != nullptr ? json(n->title) : json(nullptr);
    }
    return j;
}

// artists (album artist, in library order) -> albums -> tracks; ids index Library::albums / tracks
auto PhoneApi::music_library() const -> json {
    const auto& lib     = app->library;
    auto        artists = json::array();
    for(auto a = size_t(0); a < lib.albums.size(); a += 1) {
        const auto& al = lib.albums[a];
        auto        it = std::ranges::find_if(artists, [&](const json& e) { return e["name"] == al.artist; });
        if(it == artists.end()) {
            artists.push_back({{"name", al.artist}, {"albums", json::array()}});
            it = artists.end() - 1;
        }
        auto tracks = json::array();
        for(auto i = al.first; i < al.first + al.count; i += 1) {
            tracks.push_back({{"id", i}, {"title", lib.tracks[size_t(i)].title}, {"len", lib.tracks[size_t(i)].duration}});
        }
        const auto has_cover = std::filesystem::exists(al.dir + "/cover.jpg");
        (*it)["albums"].push_back({
            {"id", a},
            {"name", al.name},
            {"year", al.year},
            {"cover", has_cover ? json(std::format("/music/cover/{}?h={:x}", a, std::hash<std::string>()(al.dir))) : json(nullptr)},
            {"tracks", tracks},
        });
    }
    return {{"artists", artists}};
}

auto PhoneApi::handle_music(const HttpRequest& req, const json& body) -> std::optional<HttpResponse> {
    const auto& m = req.method;
    const auto& p = req.path;
    if(p != "/music" && !p.starts_with("/music/")) {
        return std::nullopt;
    }
    auto& player = app->player;
    if(app->library_scan.valid() || player.track() == nullptr) {
        return err(503, "music library not ready");
    }
    if(m == "GET" && p == "/music/library") {
        return ok(music_library());
    }
    if(m == "GET" && p.starts_with("/music/cover/")) {
        const auto id = from_chars<int>(std::string_view(p).substr(13)).value_or(-1);
        if(id < 0 || id >= int(app->library.albums.size())) {
            return err(404, "no such album");
        }
        auto jpg = read_file(app->library.albums[size_t(id)].dir + "/cover.jpg");
        if(!jpg) {
            return err(404, "no cover");
        }
        return HttpResponse{200, "image/jpeg", std::move(*jpg), "max-age=86400"}; // the URL changes with the album's directory
    }
    if(m == "POST" && p == "/music/play") {
        const auto t = body.contains("track") && body["track"].is_number_integer() ? body["track"].get<int>() : -1;
        if(t < 0 || t >= int(app->library.tracks.size())) {
            return err(400, "track required");
        }
        player.play_track(t);
    } else if(m == "POST" && p == "/music/toggle") {
        player.paused = !player.paused;
    } else if(m == "POST" && p == "/music/next") {
        player.next();
    } else if(m == "POST" && p == "/music/prev") {
        player.prev();
    } else if(m == "POST" && p == "/music/stop") {
        player.stop();
    } else if(m == "PUT" && p == "/music") {
        // any subset of {range, shuffle, repeat, level}
        auto j = body;
        j.erase("path");
        app->restore_music(j);
    } else {
        return err(404, "not found");
    }
    return ok(music_state());
}

auto PhoneApi::static_file(const std::string& path) const -> HttpResponse {
    const auto rel = path == "/" ? std::string("index.html") : path.substr(1);
    // only plain names below www_dir
    const auto safe = !rel.empty() && rel.find("..") == std::string::npos && rel.front() != '/' &&
                      std::ranges::all_of(rel, [](const char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_' || c == '/'; });
    if(!safe) {
        return err(404, "not found");
    }
    auto body = read_file(std::filesystem::path(www_dir) / rel);
    if(!body) {
        return err(404, "not found");
    }
    return {200, content_type(rel), std::move(*body)};
}

auto PhoneApi::guide_to(const LatLon ll, std::string name, std::string addr) -> void {
    app->nav.dest_name = std::move(name);
    dest_addr          = std::move(addr);
    app->nav.set_dest(ll);
}

auto PhoneApi::handle(const HttpRequest& req) -> HttpResponse {
    const auto& m    = req.method;
    const auto& p    = req.path;
    auto&       nav  = app->nav;
    const auto  body = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
    if(body.is_discarded() || !body.is_object()) {
        return err(400, "body must be a JSON object");
    }
    if(m != "GET") {
        LOG_INFO(logger, "phone: {} {} {}", m, p, req.body);
    }

    if(m == "GET" && p == "/state") {
        return ok(state());
    }
    if(auto r = handle_music(req, body)) {
        return *r;
    }
    if(m == "POST" && p == "/share/address") {
        // step 1 of the shortcut: the address in the URL's text, which the
        // phone geocodes into fallback_lat/lon for POST /share (iOS Shortcuts
        // has no easy way to cut it out of the URL itself). Never empty: the
        // shortcut stops when geocoding gets an empty text. Without an address
        // (pins, routes: the URL has coordinates, which win) a concrete address is a dummy ("日本" did not geocode).
        const auto place = place_from_share_url(str(body, "url", 4096).value_or(""));
        auto       addr  = place.addr.empty() ? place.name : place.addr;
        addr             = addr.substr(0, addr.find(' ')); // without "1階"
        // "美沢１丁目１０−３６" -> "美沢1丁目10-36": half-width digits and hyphens
        // for the geocoder
        auto half = std::string();
        for(auto i = size_t(0); i < addr.size(); i += 1) {
            const auto u = std::string_view(addr).substr(i, 3);
            if(u.size() == 3 && u[0] == '\xef' && u[1] == '\xbc' && u[2] >= '\x90' && u[2] <= '\x99') { // ０-９
                half += char('0' + (u[2] - '\x90'));
                i += 2;
            } else if(u == "−" || u == "－" || u == "‐") {
                half += '-';
                i += 2;
            } else {
                half += addr[i];
            }
        }
        addr = half;
        return {200, "text/plain; charset=utf-8", addr.empty() ? std::string("東京都千代田区丸の内1丁目") : addr};
    }
    if(m == "POST" && p == "/share") {
        // from the iOS shortcut: the expanded URL and the address geocoded on
        // the phone as the fallback (roadmap §4). The reply is a sentence the
        // shortcut shows as its notification.
        const auto text = [](const int status, std::string msg) { return HttpResponse{status, "text/plain; charset=utf-8", std::move(msg)}; };
        const auto url  = str(body, "url", 4096).value_or("");
        if(url.find("goo.gl/") != std::string::npos) {
            LOG_WARN(logger, "phone: share URL not expanded: {}", url);
            return text(400, "URL を展開できませんでした。モバイル通信がオンか確かめてください。");
        }
        // name / address: the shortcut's if given, else from the URL's text
        const auto fromurl = place_from_share_url(url);
        auto       s       = Share{str(body, "name").value_or(fromurl.name), str(body, "addr").value_or(fromurl.addr), url};
        if(const auto ll = coords_from_share_url(url)) {
            s.ll = *ll;
        } else if(const auto fb = latlon(body, "fallback_lat", "fallback_lon")) {
            s.ll     = *fb;
            s.approx = true;
        } else {
            LOG_WARN(logger, "phone: share without coordinates: {}", url);
            return text(400, "位置が分かりませんでした（URL に座標が無く、住所から位置を推定できませんでした）。");
        }
        if(s.name.empty()) {
            s.name = s.addr.empty() ? "共有された地点" : s.addr;
        }
        s.at  = app->real_now;
        share = s;
        LOG_INFO(logger, "phone: share '{}' / '{}' {:.6f},{:.6f}{}", s.name, s.addr, s.ll.lat, s.ll.lon, s.approx ? " (fallback)" : "");
        return text(200, std::format("ナビに送りました: {}{}", s.name, s.approx ? "（住所から推定した位置）" : ""));
    }
    if(p.starts_with("/bt/") && !bt.connected()) {
        return err(503, "no system bus");
    }
    if(m == "POST" && p == "/bt/scan") {
        if(bt.busy()) {
            return err(409, "removing a device");
        }
        bt.start_scan();
        return ok(state());
    }
    if(m == "DELETE" && p == "/bt/scan") {
        bt.stop(); // a pairing too
        return ok(state());
    }
    if(m == "POST" && p == "/bt/pair") {
        const auto addr = str(body, "addr", 17);
        if(!addr || !is_addr(*addr)) {
            return err(400, "addr required");
        }
        if(bt.busy()) {
            return err(409, "removing a device");
        }
        bt.start_pair(*addr);
        return ok(state());
    }
    if(m == "DELETE" && p.starts_with("/bt/devices/")) {
        const auto addr = p.substr(std::string_view("/bt/devices/").size());
        if(!is_addr(addr)) {
            return err(400, "bad address");
        }
        if(bt.busy()) {
            return err(409, "removing a device");
        }
        bt.start_remove(addr);
        return ok(state());
    }
    if(m == "POST" && p == "/keys/learn") {
        if(!body.contains("k") || !body["k"].is_number_integer() || body["k"].get<int>() < 1 || body["k"].get<int>() > 3) {
            return err(400, "k (1-3) required");
        }
        app->learn_key(size_t(body["k"].get<int>() - 1));
        return ok(state());
    }
    if(m == "DELETE" && p == "/keys/learn") {
        app->learn_key(std::nullopt);
        return ok(state());
    }
    if(m == "DELETE" && p == "/share") {
        share.reset();
        return ok();
    }
    if(m == "POST" && p == "/dest") {
        const auto ll = latlon(body, "lat", "lon");
        if(!ll) {
            return err(400, "lat/lon required");
        }
        guide_to(*ll, str(body, "name").value_or(""), str(body, "addr").value_or(""));
        return ok();
    }
    if(m == "POST" && p == "/debug/position") {
        // the dummy car's position (until there is a real GNSS): demo / test scripts
        const auto ll = latlon(body, "lat", "lon");
        if(!ll) {
            return err(400, "lat/lon required");
        }
        nav.place(*ll);
        return ok();
    }
    if(m == "DELETE" && p == "/route") {
        nav.cancel_route();
        return ok();
    }
    if(m == "POST" && p == "/route/reroute") {
        if(!nav.have_dest) {
            return err(400, "no destination");
        }
        nav.reroute();
        return ok();
    }
    if(m == "PUT" && p == "/settings") {
        // any subset; search conditions apply from the next search (no reroute)
        const auto flag = [&](const char* const key, bool& out) {
            if(body.contains(key) && body[key].is_boolean()) {
                out = body[key].get<bool>();
            }
        };
        flag("toll", nav.options.use_tolls);
        flag("winding", nav.options.winding);
        flag("wide", nav.options.wide);
        if(const auto o = str(body, "orient"); o == "head" || o == "north") {
            nav.north_up = *o == "north";
        }
        if(body.contains("zoom") && body["zoom"].is_number_integer()) {
            nav.zoom_step = std::clamp(body["zoom"].get<int>(), -2, 2);
        }
        if(const auto h = str(body, "hu"); h == hu_auto_name) {
            app->hu_mode = std::nullopt;
        } else if(const auto i = h ? name_index(screen_names, *h) : -1; i >= 0) {
            app->hu_mode = Screen(i);
        }
        if(body.contains("noise") && body["noise"].is_object()) {
            // the output's boost from the cabin noise (vehicle/noise-gain.hpp)
            const auto& n   = body["noise"];
            const auto  num = [&](const char* const key, float& out, const float hi) {
                if(n.contains(key) && n[key].is_number()) {
                    out = std::clamp(n[key].get<float>(), 0.f, hi);
                }
            };
            num("road", app->noise.road, 12);    // dB at 100 km/h
            num("engine", app->noise.engine, 4); // dB / 1000 rpm
        }
        if(body.contains("spectrum") && body["spectrum"].is_object()) {
            for(auto [key, layer] : {std::pair{"hud", &app->hud.spectrum_layer}, std::pair{"music", &app->music.spectrum_layer}}) {
                const auto v = str(body["spectrum"], key);
                if(const auto i = v ? name_index(spectrum_style_names, *v) : -1; i >= 0) {
                    layer->want = SpectrumStyle(i);
                }
            }
        }
        // last: a bad value answers 400 after the rest is applied (settings.json is loaded through here)
        if(body.contains("keys")) {
            auto codes = std::array<uint32_t, 3>();
            if(!body["keys"].is_array() || body["keys"].size() != 3 || !std::ranges::all_of(body["keys"], [](const json& c) { return c.is_number_unsigned(); })) {
                return err(400, "keys: three key codes");
            }
            for(auto i = 0uz; i < 3; i += 1) {
                codes[i] = body["keys"][i].get<uint32_t>();
            }
            if(!app->set_key_codes(codes)) {
                return err(400, "keys: three different key codes");
            }
        }
        return ok(state());
    }
    if(m == "POST" && p == "/places") {
        const auto ll = latlon(body, "lat", "lon");
        if(!ll) {
            return err(400, "lat/lon required");
        }
        auto id = 1;
        for(const auto& e : places) {
            id = std::max(id, e.id + 1);
        }
        places.push_back({id, str(body, "name").value_or("地点"), str(body, "addr").value_or(""), *ll});
        return save_places() ? ok({{"id", id}}) : err(500, "cannot save");
    }
    if(m == "PUT" && p == "/places/order") {
        // {ids: [...]}: the listed places first, in that order; the rest keep theirs
        if(!body.contains("ids") || !body["ids"].is_array()) {
            return err(400, "ids required");
        }
        auto sorted = std::vector<Place>();
        for(const auto& v : body["ids"]) {
            const auto it = v.is_number_integer() ? std::ranges::find(places, v.get<int>(), &Place::id) : places.end();
            if(it != places.end()) {
                sorted.push_back(*it);
                places.erase(it);
            }
        }
        sorted.insert(sorted.end(), places.begin(), places.end());
        places = std::move(sorted);
        return save_places() ? ok() : err(500, "cannot save");
    }
    if(p.starts_with("/places/") && (m == "PUT" || m == "DELETE")) {
        const auto id = from_chars<int>(std::string_view(p).substr(8)).value_or(0);
        const auto it = std::ranges::find(places, id, &Place::id);
        if(it == places.end()) {
            return err(404, "no such place");
        }
        if(m == "DELETE") {
            places.erase(it);
        } else if(const auto name = str(body, "name")) {
            it->name = *name;
        }
        return save_places() ? ok() : err(500, "cannot save");
    }
    if(m == "GET") {
        return static_file(p);
    }
    return err(404, "not found");
}
