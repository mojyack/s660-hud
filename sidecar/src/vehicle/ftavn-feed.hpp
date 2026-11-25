#pragma once
#include <functional>
#include <string>

#include "../../../ftavn/src/client/client.hpp"
#include "../../../ftavn/src/protocol/rcn.hpp"

// live RCN from ftavnd (the FTAvn session daemon, docs/ftavn-daemon.md): subscribes to RCN
// every 100 ms and reads the socket without blocking, once per frame. Reconnects (every
// second) when ftavnd is not running yet or restarts.
struct FtavnFeed {
    using Sink = std::function<void(const ftavn::Rcn&)>;

    ftavn::SocketClient client;
    std::string         path;
    double              next_try  = 0; // monotonic seconds of the next connection attempt
    bool                warned    = false;
    bool                receiving = false;
    std::string         link; // ftavnd's link state ("down", "up", ...)

    auto open(const std::string& socket_path) -> void;
    auto active() const -> bool {
        return !path.empty();
    }
    auto poll(const Sink& sink) -> void;
};
