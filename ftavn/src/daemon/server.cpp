// the client socket: one JSON object per line, both ways (docs/ftavn-daemon.md
// §2)
#include <cerrno>
#include <cstring>
#include <fstream>

#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "../protocol/messages.hpp"
#include "co.hpp"
#include "daemon.hpp"
#include "gadget.hpp"
#include "log.hpp"

namespace {
constexpr auto max_line = size_t(16 << 20); // a 100 KB JPEG is 200 KB of hex
constexpr auto max_queued =
    size_t(4 << 20); // per client; RX events beyond this are dropped
constexpr auto proto_version = 1;

auto kind_str(const ftavn::Kind k) -> std::string {
    return std::string(1, char(k));
}

auto result_json(const nlohmann::json& tag, const Result& r) -> nlohmann::json {
    auto j = nlohmann::json{{"re", tag},
                            {"result", result_name(r.kind)},
                            {"ms", std::round(r.ms * 10) / 10}};
    switch(r.kind) {
    case Result::Kind::Ack:
        j["value"] = r.value;
        break;
    case Result::Kind::Nack:
        j["cause"] = r.value;
        break;
    case Result::Kind::Unk:
        j["reason"] = r.value;
        j["cmd"]    = r.unk_cmd;
        break;
    case Result::Kind::Error:
        j["message"] = r.message;
        break;
    default:
        break;
    }
    if(r.attempts > 1) {
        j["attempts"] = r.attempts;
    }
    if(r.fragments > 0) {
        j["fragments"] = r.fragments;
    }
    return j;
}

auto error_json(const nlohmann::json& tag, const std::string& msg)
    -> nlohmann::json {
    return {{"re", tag}, {"result", "error"}, {"message", msg}};
}
} // namespace

auto Daemon::server_init() -> bool {
    unlink(opts.sock_path.data());
    listen_fd = FileDescriptor(
        socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
    ensure(listen_fd.as_handle() >= 0, "socket: {}", strerror(errno));
    auto addr       = sockaddr_un{};
    addr.sun_family = AF_UNIX;
    ensure(opts.sock_path.size() < sizeof(addr.sun_path), "socket path too long");
    std::strcpy(addr.sun_path, opts.sock_path.data());
    ensure(bind(listen_fd.as_handle(), (sockaddr*)&addr, sizeof(addr)) == 0,
           "bind {}: {}", opts.sock_path, strerror(errno));
    chmod(opts.sock_path.data(), 0666);
    ensure(listen(listen_fd.as_handle(), 16) == 0, "listen: {}", strerror(errno));
    LOG_INFO(logger, "listening on {}", opts.sock_path);
    return true;
}

auto Daemon::accept_task() -> coop::Async<void> {
    while(true) {
        co_await coop::wait_for_file(listen_fd.as_handle(), true, false);
        const auto fd = accept4(listen_fd.as_handle(), nullptr, nullptr,
                                SOCK_NONBLOCK | SOCK_CLOEXEC);
        if(fd < 0) {
            continue;
        }
        auto& c = clients.emplace_back();
        c.no    = next_client++;
        c.fd    = FileDescriptor(fd);
        LOG_INFO(logger, "client {} connected", c.no);
        queue(&c,
              nlohmann::json{{"ev", "hello"},
                             {"version", proto_version},
                             {"link", link_name(link)},
                             {"mode", mode_name(mode)}}
                  .dump(),
              false);
        runner->push_task(client_reader(&c), &c.reader);
        runner->push_task(client_writer(&c), &c.writer);
    }
}

auto Daemon::find_client(const int no) -> Client* {
    for(auto& c : clients) {
        if(c.no == no) {
            return &c;
        }
    }
    return nullptr;
}

auto Daemon::close_client(Client* const c) -> void {
    if(c->closing) {
        return;
    }
    c->closing = true;
    LOG_INFO(logger, "client {} disconnected", c->no);
    const auto had_subs = !c->subs.empty();
    c->subs.clear();
    // tasks are cancelled and the entry removed from a fresh task (we may be
    // running inside one of them)
    runner->push_task([](Daemon* d, int no) -> coop::Async<void> {
        if(auto* const c = d->find_client(no)) {
            co::cancel(c->reader);
            co::cancel(c->writer);
            d->clients.remove_if([no](const Client& x) { return x.no == no; });
        }
        co_return;
    }(this, c->no));
    if(had_subs) {
        subs_changed();
    }
}

auto Daemon::maybe_close(Client* const c) -> void {
    if(c->eof && c->inflight == 0 && c->outq.empty()) {
        close_client(c);
    }
}

auto Daemon::client_reader(Client* const c) -> coop::Async<void> {
    auto buf = std::array<char, 65536>();
    while(!c->closing) {
        const auto n = ::read(c->fd.as_handle(), buf.data(), buf.size());
        if(n == 0) {
            c->eof = true; // socat and friends half-close after sending: answer first
            maybe_close(c);
            co_return;
        }
        if(n < 0) {
            if(errno != EAGAIN && errno != EINTR) {
                close_client(c);
                co_return;
            }
            co_await coop::wait_for_file(c->fd.as_handle(), true, false);
            continue;
        }
        c->inbuf.append(buf.data(), size_t(n));
        auto pos = size_t(0);
        for(auto nl = c->inbuf.find('\n'); nl != std::string::npos;
            nl      = c->inbuf.find('\n', pos)) {
            handle_line(c, std::string_view(c->inbuf).substr(pos, nl - pos));
            pos = nl + 1;
        }
        c->inbuf.erase(0, pos);
        if(c->inbuf.size() > max_line) {
            queue(c, error_json(nullptr, "line too long").dump(), false);
            c->inbuf.clear();
        }
    }
}

auto Daemon::client_writer(Client* const c) -> coop::Async<void> {
    while(!c->closing) {
        if(c->outq.empty()) {
            auto wake   = coop::SingleEvent();
            c->out_wake = &wake;
            co_await wake;
            c->out_wake = nullptr;
            continue;
        }
        auto&      s = c->outq.front();
        const auto n = ::send(c->fd.as_handle(), s.data(), s.size(), MSG_NOSIGNAL);
        if(n < 0) {
            if(errno == EAGAIN || errno == EINTR) {
                co_await coop::wait_for_file(c->fd.as_handle(), false, true);
                continue;
            }
            close_client(c);
            co_return;
        }
        c->out_bytes -= size_t(n);
        if(size_t(n) == s.size()) {
            c->outq.pop_front();
        } else {
            s.erase(0, size_t(n));
        }
        if(c->outq.empty()) {
            maybe_close(c);
        }
    }
}

auto Daemon::queue(Client* const c, std::string line, const bool droppable)
    -> void {
    if(c->closing) {
        return;
    }
    if(droppable && c->out_bytes > max_queued) {
        c->dropped += 1; // a slow client must not stall the daemon or the others
        return;
    }
    if(c->dropped > 0 && !droppable) {
        auto note =
            nlohmann::json{{"ev", "dropped"}, {"count", c->dropped}}.dump() + "\n";
        c->out_bytes += note.size();
        c->outq.push_back(std::move(note));
        c->dropped = 0;
    }
    line += '\n';
    c->out_bytes += line.size();
    c->outq.push_back(std::move(line));
    if(c->out_wake != nullptr) {
        c->out_wake->notify();
    }
}

auto Daemon::reply(Client* const c, const nlohmann::json& j) -> void {
    queue(c, j.dump(), false);
}

auto Daemon::broadcast_frame(const char* const ev, const ftavn::Frame& f)
    -> void {
    const auto tx      = std::string_view(ev) == "tx";
    const auto cmd     = f.kind == ftavn::Kind::Nack ? std::string("NACK") : f.cmd;
    auto       plain   = std::string(),
               decoded = std::string(); // built once, for whoever wants them
    for(auto& c : clients) {
        if(c.closing || (tx && !c.watch_tx) ||
           (!c.watch_all && !c.watch_cmds.contains(cmd))) {
            continue;
        }
        auto& line = c.decode ? decoded : plain;
        if(line.empty()) {
            auto j = nlohmann::json{{"ev", ev},
                                    {"cmd", cmd},
                                    {"kind", kind_str(f.kind)},
                                    {"id", f.id},
                                    {"t", std::round(now_s() * 1e4) / 1e4}};
            if(f.kind == ftavn::Kind::Nack) {
                j["cause"] = f.seq;
            } else {
                j["dseq"]  = f.dseq;
                j["value"] = f.value;
            }
            j["payload"] = ftavn::to_hex(f.payload);
            if(c.decode) {
                if(f.kind == ftavn::Kind::Ack || f.kind == ftavn::Kind::Unk) {
                    j["fields"] =
                        f.kind == ftavn::Kind::Ack
                            ? nlohmann::json{{"value",
                                              f.payload.empty() ? 0 : f.payload[0]}}
                            : nlohmann::json{
                                  {"reason", f.payload.empty() ? 0 : f.payload[0]},
                                  {"cmd", f.payload.size() >= 4
                                              ? std::string(f.payload.begin() + 1,
                                                            f.payload.begin() + 4)
                                              : ""}};
                } else if(const auto* const t = ftavn::find_message(f.cmd);
                          t != nullptr &&
                          (f.dseq == ftavn::dseq_single || t->header_size == 0)) {
                    if(auto fields = t->to_json(f.payload)) {
                        j["fields"] = std::move(*fields);
                    }
                }
            }
            line = j.dump();
        }
        queue(&c, line, true);
    }
}

auto Daemon::broadcast_link() -> void {
    const auto line = nlohmann::json{
        {"ev", "link"},
        {"state", link_name(link)},
        {"mode",
         mode_name(mode)}}.dump();
    for(auto& c : clients) {
        queue(&c, line, false);
    }
}

auto Daemon::status_json() const -> nlohmann::json {
    auto subs = nlohmann::json::object();
    for(const auto& [t, ms] : wanted_subs()) {
        subs[t] = ms;
    }
    auto sent = nlohmann::json::object();
    for(const auto& [t, ms] : sent_subs) {
        sent[t] = ms;
    }
    return {
        {"link", link_name(link)},
        {"mode", mode_name(mode)},
        {"udc", opts.udc},
        {"speed", opts.no_usb ? "" : gadget::current_speed(opts.udc)},
        {"uptime", std::round(now_s())},
        {"link_ups", link_ups},
        {"resets", resets},
        {"first_resets", first_resets},
        {"rx_frames", rx_frames},
        {"tx_frames", tx_frames},
        {"rcn_hz", rcn_hz()},
        {"subscriptions", subs},
        {"subscribed", sent},
        {"clients", clients.size()},
        {"log", rec_path},
        {"aoa", aoa_strings},
    };
}

auto Daemon::handle_line(Client* const c, const std::string_view line) -> void {
    if(line.find_first_not_of(" \t\r") == std::string_view::npos) {
        return;
    }
    auto req = nlohmann::json::parse(line, nullptr, false);
    if(req.is_discarded() || !req.is_object()) {
        reply(c, error_json(nullptr, "not a JSON object"));
        return;
    }
    // each request runs as its own task: a slow one (an image, a timeout) does
    // not hold up the others
    c->inflight += 1;
    runner->push_task(handle_op(c, std::move(req)));
}

auto Daemon::handle_op(Client* const c, nlohmann::json req)
    -> coop::Async<void> {
    const auto no  = c->no;
    const auto tag = req.value("tag", nlohmann::json());
    const auto op  = req.value("op", std::string());
    // the client may leave while a request is in flight
    const auto alive = [this, no]() {
        return find_client(no) != nullptr && !find_client(no)->closing;
    };
    const auto answer = [&](const nlohmann::json& j) {
        if(alive()) {
            reply(find_client(no), j);
        }
    };
    struct Done {
        Daemon* d;
        int     no;
        ~Done() {
            if(auto* const c = d->find_client(no)) {
                c->inflight -= 1;
                d->maybe_close(c);
            }
        }
    } done{this, no};
    try {
        if(op == "watch") {
            const auto cmds = req.value("cmds", nlohmann::json::array());
            c->watch_all    = cmds.is_string() && cmds.get<std::string>() == "*";
            c->watch_cmds.clear();
            if(cmds.is_array()) {
                for(const auto& x : cmds) {
                    c->watch_cmds.insert(x.get<std::string>());
                }
            }
            c->decode   = req.value("decode", true);
            c->watch_tx = req.value("tx", false);
            answer({{"re", tag}, {"result", "ok"}});
        } else if(op == "send") {
            const auto cmd = req.at("cmd").get<std::string>();
            if(cmd.size() != 3) {
                answer(error_json(tag, "cmd must be 3 characters"));
                co_return;
            }
            const auto* const type    = ftavn::find_message(cmd);
            auto              payload = ftavn::Bytes();
            if(req.contains("payload")) {
                auto p = ftavn::from_hex(req["payload"].get<std::string>());
                if(!p) {
                    answer(error_json(tag, "payload is not hex"));
                    co_return;
                }
                payload = std::move(*p);
            } else if(type != nullptr) {
                auto p = type->from_json(req.value("fields", nlohmann::json::object()));
                if(!p) {
                    answer(error_json(tag, p.error()));
                    co_return;
                }
                payload = std::move(*p);
            } else if(req.contains("fields")) {
                answer(error_json(
                    tag,
                    std::format("{} is not a known command: give \"payload\"", cmd)));
                co_return;
            }
            const auto retries = req.value("retries", 3);
            auto       r       = Result();
            if(req.contains("dseq")) { // one frame exactly as given (raw fragments)
                r = co_await request(cmd, std::move(payload),
                                     uint8_t(req["dseq"].get<int>()), retries);
            } else if(type != nullptr && type->header_size > 0) {
                r = co_await request_fragmented(
                    cmd, std::move(payload), type->header_size,
                    req.value("max_frame", ftavn::max_frame), retries);
            } else {
                // PSN stop/suspend (1, 3) is not waited for (DAService)
                const auto no_wait = cmd == "PSN" && payload.size() > 128 &&
                                     (payload[128] == 1 || payload[128] == 3);
                r                  = co_await request(cmd, std::move(payload), ftavn::dseq_single,
                                                      retries, !no_wait);
            }
            answer(result_json(tag, r));
        } else if(op == "image") {
            auto img = ftavn::Img();
            from_json(req, img);
            if(req.contains("file")) {
                auto in =
                    std::ifstream(req["file"].get<std::string>(), std::ios::binary);
                img.data = ftavn::Bytes(std::istreambuf_iterator<char>(in), {});
                if(img.data.empty()) {
                    answer(error_json(tag, "cannot read the file"));
                    co_return;
                }
            }
            const auto r = co_await request_fragmented(
                "IMG", ftavn::encode_message(img), ftavn::Img::header_size,
                req.value("max_frame", ftavn::max_frame), req.value("retries", 3));
            answer(result_json(tag, r));
        } else if(op == "raw") {
            auto f = ftavn::from_hex(req.at("frame").get<std::string>());
            if(!f) {
                answer(error_json(tag, "frame is not hex"));
                co_return;
            }
            if(f->size() > ftavn::max_frame) {
                answer(error_json(
                    tag, "frames over 65535 bytes are never sent (spec §2.4)"));
                co_return;
            }
            if(!bulk.is_open()) {
                answer(error_json(tag, "link down"));
                co_return;
            }
            send_frame(std::move(*f), "raw");
            answer({{"re", tag}, {"result", "sent"}});
        } else if(op == "subscribe" || op == "unsubscribe") {
            const auto type = req.at("type").get<std::string>();
            if(type != "RCN" && type != "VNN" && type != "VSN" && type != "ODN" &&
               type != "CSI") {
                answer(error_json(tag, "type: RCN, VNN, VSN, ODN or CSI"));
                co_return;
            }
            if(op == "subscribe") {
                c->subs[type] = req.value("interval", type == "CSI" ? 1000 : 100);
            } else {
                c->subs.erase(type);
            }
            subs_changed();
            answer({{"re", tag}, {"result", "ok"}});
        } else if(op == "mode") {
            const auto m = req.at("mode").get<std::string>();
            if(m != "phone" && m != "vehicle") {
                answer(error_json(tag, "mode: phone or vehicle"));
                co_return;
            }
            const auto prev = mode;
            mode            = m == "phone" ? Mode::Phone : Mode::Vehicle;
            LOG_INFO(logger, "mode {} (client {})", m, no);
            broadcast_link();
            answer({{"re", tag}, {"result", "ok"}});
            if(prev == Mode::Vehicle && mode == Mode::Phone &&
               link == LinkState::Up) {
                co_await phone_handshake();
            }
        } else if(op == "claim") {
            c->claims_image = req.value("image", true);
            answer({{"re", tag}, {"result", "ok"}});
        } else if(op == "ack") {
            opts.ack_values[req.at("cmd").get<std::string>()] =
                req.at("value").get<int>();
            answer({{"re", tag}, {"result", "ok"}});
        } else if(op == "status") {
            answer({{"re", tag}, {"result", "ok"}, {"status", status_json()}});
        } else if(op == "messages") {
            auto list = nlohmann::json::array();
            for(const auto& t : ftavn::message_types()) {
                list.push_back(
                    {{"cmd", t.cmd},
                     {"name", t.name},
                     {"dir", t.dir == ftavn::Dir::Tx ? "TX" : "RX"},
                     {"size", t.size},
                     {"fragmented", t.header_size > 0},
                     {"defaults", t.to_json(*t.from_json(nlohmann::json::object()))
                                      .value_or(nullptr)}});
            }
            answer({{"re", tag}, {"result", "ok"}, {"messages", list}});
        } else if(op == "reset") {
            request_reset("requested by a client");
            answer({{"re", tag}, {"result", "ok"}});
        } else {
            answer(error_json(tag, std::format("unknown op \"{}\"", op)));
        }
    } catch(const std::exception& e) {
        answer(error_json(tag, e.what()));
    }
}
