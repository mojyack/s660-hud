#pragma once
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// a client of ftavnd's socket (docs/ftavn-daemon.md §2): JSON lines over a Unix
// socket. Non-blocking and without an event loop of its own: call
// read_available() when the fd is readable, or once per frame (the app). Used
// by the app and ftavnctl.
namespace ftavn {
constexpr auto default_socket = "/run/ftavn.sock";

struct SocketClient {
    int         fd = -1;
    std::string inbuf;
    std::string outbuf; // not yet written
    std::string error;  // why the last call failed

    auto connect(const std::string& path = default_socket) -> bool;
    auto close() -> void;
    auto connected() const -> bool { return fd >= 0; }
    // queues one request and writes what it can; false when the connection is
    // gone
    auto send(const nlohmann::json& req) -> bool;
    auto flush() -> bool;
    // the complete lines received so far, parsed; false on EOF / error (then
    // closed)
    auto read_available(std::vector<nlohmann::json>& out) -> bool;

    ~SocketClient() { close(); }
};
} // namespace ftavn
