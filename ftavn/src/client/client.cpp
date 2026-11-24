#include <cerrno>
#include <cstring>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "client.hpp"

namespace ftavn {
auto SocketClient::connect(const std::string& path) -> bool {
    close();
    fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if(fd < 0) {
        error = std::string("socket: ") + strerror(errno);
        return false;
    }
    auto addr       = sockaddr_un{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.data(), sizeof(addr.sun_path) - 1);
    if(::connect(fd, (sockaddr*)&addr, sizeof(addr)) != 0) {
        error = path + ": " + strerror(errno);
        close();
        return false;
    }
    return true;
}

auto SocketClient::close() -> void {
    if(fd >= 0) {
        ::close(fd);
        fd = -1;
    }
    inbuf.clear();
    outbuf.clear();
}

auto SocketClient::send(const nlohmann::json& req) -> bool {
    if(fd < 0) {
        error = "not connected";
        return false;
    }
    outbuf += req.dump();
    outbuf += '\n';
    return flush();
}

auto SocketClient::flush() -> bool {
    while(fd >= 0 && !outbuf.empty()) {
        const auto n = ::send(fd, outbuf.data(), outbuf.size(), MSG_NOSIGNAL);
        if(n < 0) {
            if(errno == EAGAIN || errno == EINTR) {
                return true; // the rest goes on the next flush
            }
            error = std::string("send: ") + strerror(errno);
            close();
            return false;
        }
        outbuf.erase(0, size_t(n));
    }
    return fd >= 0;
}

auto SocketClient::read_available(std::vector<nlohmann::json>& out) -> bool {
    if(fd < 0) {
        return false;
    }
    flush();
    char buf[65536];
    while(fd >= 0) {
        const auto n = ::read(fd, buf, sizeof(buf));
        if(n == 0) {
            error = "ftavnd closed the connection";
            close();
            return false;
        }
        if(n < 0) {
            if(errno == EAGAIN || errno == EINTR) {
                break;
            }
            error = std::string("read: ") + strerror(errno);
            close();
            return false;
        }
        inbuf.append(buf, size_t(n));
    }
    auto pos = size_t(0);
    for(auto nl = inbuf.find('\n'); nl != std::string::npos;
        nl      = inbuf.find('\n', pos)) {
        auto j = nlohmann::json::parse(
            std::string_view(inbuf).substr(pos, nl - pos), nullptr, false);
        if(!j.is_discarded()) {
            out.push_back(std::move(j));
        }
        pos = nl + 1;
    }
    inbuf.erase(0, pos);
    return true;
}
} // namespace ftavn
