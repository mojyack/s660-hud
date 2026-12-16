#pragma once
#include <cstdint>
#include <functional>
#include <list>
#include <string>

#include <coop/generator.hpp>
#include <coop/task-handle.hpp>

#include "../util/fd.hpp"

struct HttpRequest {
    std::string method;
    std::string path;  // without the query
    std::string query; // after '?', raw
    std::string body;
};

struct HttpResponse {
    int         status = 200;
    std::string type   = "application/json";
    std::string body;
    std::string cache = "no-store"; // Cache-Control
};

// Minimal HTTP/1.1 server on the main coop loop (no thread, so the handler
// touches app state directly). One request per connection (Connection:
// close), Content-Length bodies only. Dead peers are dropped by TCP keepalive.
// Only for the phone on the car's own Wi-Fi: no TLS, no auth.
struct HttpServer {
    static constexpr auto max_request = size_t(256 * 1024);

    FileDescriptor                                  listen_fd;
    std::function<HttpResponse(const HttpRequest&)> handler;
    std::list<coop::TaskHandle>                     connections;

    auto init(uint16_t port) -> bool;
    // accepts until cancelled; the open connections are cancelled with it.
    // connections are independent tasks: coop never resumes a task with children
    auto task() -> coop::Async<void>;
    auto serve(FileDescriptor fd, std::list<coop::TaskHandle>::iterator self) -> coop::Async<void>;
};
