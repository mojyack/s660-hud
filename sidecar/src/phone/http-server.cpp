#include "http-server.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <format>
#include <string_view>

#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/task-handle.hpp>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../core/log.hpp"
#include "../util/charconv.hpp"
#include "../util/cleaner.hpp"
#include "../util/trim.hpp"

namespace {
auto status_text(const int status) -> const char* {
    switch(status) {
    case 200:
        return "OK";
    case 204:
        return "No Content";
    case 400:
        return "Bad Request";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 413:
        return "Payload Too Large";
    default:
        return "Error";
    }
}

auto lower(std::string_view s) -> std::string {
    auto r = std::string(s);
    for(auto& c : r) {
        c = char(std::tolower(static_cast<unsigned char>(c)));
    }
    return r;
}
} // namespace

auto HttpServer::init(const uint16_t port) -> bool {
    listen_fd = socket(AF_INET6, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    ensure(listen_fd.as_handle() >= 0, "socket: {}", strerror(errno));
    const auto one  = 1;
    const auto zero = 0;
    setsockopt(listen_fd.as_handle(), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(listen_fd.as_handle(), IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero)); // v4 too
    auto addr        = sockaddr_in6{};
    addr.sin6_family = AF_INET6;
    addr.sin6_port   = htons(port);
    addr.sin6_addr   = in6addr_any;
    ensure(bind(listen_fd.as_handle(), (sockaddr*)&addr, sizeof(addr)) == 0, "bind port {}: {}", port, strerror(errno));
    ensure(listen(listen_fd.as_handle(), 8) == 0, "listen: {}", strerror(errno));
    LOG_INFO(logger, "http: listening on port {}", port);
    return true;
}

auto HttpServer::task() -> coop::Async<void> {
    auto&      runner = *(co_await coop::reveal_runner());
    const auto guard  = Cleaner{[this] {
        // each cancel erases only its own entry
        for(auto it = connections.begin(); it != connections.end();) {
            const auto next = std::next(it);
            it->cancel();
            it = next;
        }
    }};
    while(true) {
        co_await coop::wait_for_file(listen_fd.as_handle(), true, false);
        const auto fd = accept4(listen_fd.as_handle(), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if(fd < 0) {
            continue; // EAGAIN, or the peer gave up
        }
        // drop phones that left the Wi-Fi mid-connection (~1 min)
        const auto one = 1, idle = 30, intvl = 10, cnt = 3;
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
        const auto self = connections.emplace(connections.end());
        if(!runner.push_task(serve(FileDescriptor(fd), self), &*self)) {
            connections.erase(self);
        }
    }
}

auto HttpServer::serve(FileDescriptor fd, const std::list<coop::TaskHandle>::iterator self) -> coop::Async<void> {
    const auto guard = Cleaner{[this, self] {
        self->dissociate(); // no-op when cancelled
        connections.erase(self);
    }};
    const auto h     = fd.as_handle();
    // read the head, then Content-Length bytes of body
    auto buf      = std::string();
    auto head_end = std::string::npos;
    auto want     = std::string::npos;
    auto req      = HttpRequest();
    auto res      = HttpResponse();
    while(want == std::string::npos || buf.size() < want) {
        auto       chunk = std::array<char, 4096>();
        const auto n     = read(h, chunk.data(), chunk.size());
        if(n == 0) {
            co_return;
        }
        if(n < 0) {
            if(errno != EAGAIN && errno != EINTR) {
                co_return;
            }
            const auto r = co_await coop::wait_for_file(h, true, false);
            if(r.error && !r.read) {
                co_return;
            }
            continue;
        }
        buf.append(chunk.data(), size_t(n));
        if(buf.size() > max_request) {
            res = {413, "text/plain", "too large"};
            goto respond;
        }
        if(head_end == std::string::npos && (head_end = buf.find("\r\n\r\n")) != std::string::npos) {
            const auto head = std::string_view(buf).substr(0, head_end);
            // request line: METHOD TARGET VERSION
            const auto line = head.substr(0, head.find("\r\n"));
            const auto sp1  = line.find(' ');
            const auto sp2  = line.rfind(' ');
            if(sp1 == std::string_view::npos || sp2 <= sp1) {
                res = {400, "text/plain", "bad request"};
                goto respond;
            }
            req.method        = line.substr(0, sp1);
            const auto target = line.substr(sp1 + 1, sp2 - sp1 - 1);
            const auto q      = target.find('?');
            req.path          = target.substr(0, q);
            req.query         = q == std::string_view::npos ? std::string() : std::string(target.substr(q + 1));
            auto length       = size_t(0);
            for(auto pos = line.size() + 2; pos < head.size();) {
                const auto eol = std::min(head.find("\r\n", pos), head.size());
                const auto hl  = head.substr(pos, eol - pos);
                const auto c   = hl.find(':');
                if(c != std::string_view::npos && lower(hl.substr(0, c)) == "content-length") {
                    length = from_chars<size_t>(trim(hl.substr(c + 1))).value_or(0);
                }
                pos = eol + 2;
            }
            if(length > max_request) {
                res = {413, "text/plain", "too large"};
                goto respond;
            }
            want = head_end + 4 + length;
        }
    }
    req.body = buf.substr(head_end + 4, want - head_end - 4);
    res      = handler(req);

respond:
    auto out = std::format("HTTP/1.1 {} {}\r\nContent-Type: {}\r\nContent-Length: {}\r\nCache-Control: {}\r\nConnection: close\r\n\r\n",
                           res.status, status_text(res.status), res.type, res.body.size(), res.cache);
    out += res.body;
    for(auto sent = size_t(0); sent < out.size();) {
        const auto n = write(h, out.data() + sent, out.size() - sent);
        if(n > 0) {
            sent += size_t(n);
        } else if(n < 0 && (errno == EAGAIN || errno == EINTR)) {
            co_await coop::wait_for_file(h, false, true);
        } else {
            co_return;
        }
    }
    shutdown(h, SHUT_WR);
}
