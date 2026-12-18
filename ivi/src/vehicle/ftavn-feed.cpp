#include <chrono>

#include "../core/log.hpp"
#include "ftavn-feed.hpp"

auto FtavnFeed::open(const std::string& socket_path) -> void {
    path = socket_path;
    LOG_INFO(logger, "vehicle: live RCN from ftavnd at {}", path);
}

auto FtavnFeed::poll(const Sink& sink) -> void {
    if(!active()) {
        return;
    }
    const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if(!client.connected()) {
        if(now < next_try) {
            return;
        }
        next_try = now + 1;
        if(!client.connect(path)) {
            if(!warned) {
                LOG_WARN(logger, "vehicle: {}; retrying every second", client.error);
                warned = true;
            }
            return;
        }
        warned    = false;
        receiving = false;
        // payloads only (decoded here): cheaper than the daemon's JSON fields at 10 Hz
        client.send({{"op", "watch"}, {"cmds", {"RCN"}}, {"decode", false}});
        client.send({{"op", "subscribe"}, {"type", "RCN"}, {"interval", 100}});
        LOG_INFO(logger, "vehicle: connected to ftavnd");
    }
    auto lines = std::vector<nlohmann::json>();
    if(!client.read_available(lines)) {
        LOG_WARN(logger, "vehicle: {}", client.error);
        next_try = now + 1;
    }
    for(const auto& j : lines) {
        if(const auto ev = j.value("ev", ""); ev == "rx" && j.value("cmd", "") == "RCN") {
            const auto p = ftavn::from_hex(j.value("payload", ""));
            if(const auto r = p ? ftavn::decode_rcn(*p) : std::nullopt) {
                if(!receiving) {
                    receiving = true;
                    LOG_INFO(logger, "vehicle: receiving RCN");
                }
                sink(*r);
            }
        } else if(ev == "link" || ev == "hello") {
            link = j.value(ev == "link" ? "state" : "link", "");
            LOG_INFO(logger, "vehicle: ftavnd link {}", link);
        } else if(j.value("result", "") == "error") {
            LOG_WARN(logger, "vehicle: ftavnd: {}", j.value("message", ""));
        }
    }
}
