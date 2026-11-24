// ftavnctl: talk to ftavnd from the shell (docs/ftavn-daemon.md §6)
#include <cstring>
#include <fstream>
#include <print>

#include <poll.h>

#include "../client/client.hpp"
#include "../protocol/frame.hpp"
#include "../protocol/messages.hpp"

namespace {
constexpr auto usage = R"(usage: ftavnctl [--sock PATH] COMMAND
  status                        link state, counters, subscriptions
  messages                      every known command, its direction, size and default fields
  send CMD [KEY=VALUE ...]      typed request; VALUE is JSON (number, "string", [array]) or a bare string
  send CMD --hex HEX            CMD with a raw payload (any command, known or not)
  image FILE [--max-frame N]    IMG (JPEG, fragmented by ftavnd)
  raw HEX                       write one frame as it is (no ACK wait)
  watch [CMD ... | *] [--tx] [--no-decode]
                                print frames as JSON lines until Ctrl-C (default *)
  subscribe TYPE [MS]           RCN VNN VSN ODN CSI while ftavnctl runs, printing them
  mode vehicle|phone            switch the mode
  json '{"op": ...}'            any request as it is
  decode FILE.jsonl [CMD ...]   offline: decode the RX frames of a session log (typed JSON per line)
)";

auto parse_value(const std::string_view v) -> nlohmann::json {
    auto j = nlohmann::json::parse(v, nullptr, false);
    return j.is_discarded() ? nlohmann::json(std::string(v)) : j;
}

// sends req, prints every line until the reply with tag 1 (and keeps printing
// events if `stay`)
auto run(ftavn::SocketClient& c, nlohmann::json req, const bool stay) -> int {
    req["tag"] = 1;
    if(!c.send(req)) {
        std::println(stderr, "{}", c.error);
        return 1;
    }
    auto rc = 0;
    while(true) {
        auto p = pollfd{.fd = c.fd, .events = POLLIN};
        if(!c.outbuf.empty()) {
            p.events |= POLLOUT;
        }
        poll(&p, 1, -1);
        auto       lines = std::vector<nlohmann::json>();
        const auto ok    = c.read_available(lines);
        for(const auto& j : lines) {
            if(j.value("ev", "") == "hello") {
                continue;
            }
            if(j.contains("re")) {
                if(j["re"] == 1) {
                    std::println("{}", j.dump());
                    const auto r = j.value("result", "");
                    rc           = r == "ok" || r == "ACK" || r == "sent" ? 0 : 1;
                    if(!stay) {
                        return rc;
                    }
                }
                continue;
            }
            std::println("{}", j.dump());
            std::fflush(stdout);
        }
        if(!ok) {
            std::println(stderr, "{}", c.error);
            return 1;
        }
    }
}

auto decode_log(const std::string& path, const std::vector<std::string>& cmds)
    -> int {
    auto in = std::ifstream(path);
    if(!in) {
        std::println(stderr, "cannot open {}", path);
        return 1;
    }
    auto line = std::string();
    while(std::getline(in, line)) {
        const auto j = nlohmann::json::parse(line, nullptr, false);
        if(!j.is_object() || j.value("dir", "") != "RX" || !j.contains("hex")) {
            continue;
        }
        const auto raw = ftavn::from_hex(j["hex"].get<std::string>());
        if(!raw) {
            continue;
        }
        auto f = ftavn::decode_frame(*raw);
        if(auto* const e = std::get_if<ftavn::DecodeError>(&f)) {
            std::println(
                "{}", nlohmann::json{{"t", j.value("t", 0.0)}, {"error", e->message}}
                          .dump());
            continue;
        }
        const auto& fr = std::get<ftavn::Frame>(f);
        const auto  cmd =
            fr.kind == ftavn::Kind::Nack ? std::string("NACK") : fr.cmd;
        if(!cmds.empty() && std::ranges::find(cmds, cmd) == cmds.end()) {
            continue;
        }
        auto out = nlohmann::json{{"t", j.value("t", 0.0)},
                                  {"cmd", cmd},
                                  {"kind", std::string(1, char(fr.kind))},
                                  {"id", fr.id}};
        if(const auto* const t = ftavn::find_message(fr.cmd);
           t != nullptr && fr.kind == ftavn::Kind::Data) {
            out["fields"] = t->to_json(fr.payload).value_or(nullptr);
        } else {
            out["payload"] = ftavn::to_hex(fr.payload);
        }
        std::println("{}", out.dump());
    }
    return 0;
}
} // namespace

auto main(const int argc, char** const argv) -> int {
    auto a    = std::vector<std::string>(argv + 1, argv + argc);
    auto sock = std::string(ftavn::default_socket);
    if(a.size() >= 2 && a[0] == "--sock") {
        sock = a[1];
        a.erase(a.begin(), a.begin() + 2);
    }
    if(a.empty() || a[0] == "-h" || a[0] == "--help") {
        std::print("{}", usage);
        return a.empty() ? 2 : 0;
    }
    const auto cmd  = a[0];
    const auto rest = std::vector<std::string>(a.begin() + 1, a.end());
    if(cmd == "decode") {
        if(rest.empty()) {
            std::print(stderr, "{}", usage);
            return 2;
        }
        return decode_log(rest[0],
                          std::vector<std::string>(rest.begin() + 1, rest.end()));
    }

    auto c = ftavn::SocketClient();
    if(!c.connect(sock)) {
        std::println(stderr, "{} (is ftavnd running?)", c.error);
        return 1;
    }
    if(cmd == "status" || cmd == "messages") {
        return run(c, {{"op", cmd}}, false);
    }
    if(cmd == "send" && !rest.empty()) {
        auto req = nlohmann::json{{"op", "send"}, {"cmd", rest[0]}};
        if(rest.size() == 3 && rest[1] == "--hex") {
            req["payload"] = rest[2];
        } else {
            auto fields = nlohmann::json::object();
            for(auto i = size_t(1); i < rest.size(); i += 1) {
                const auto eq = rest[i].find('=');
                if(eq == std::string::npos) {
                    std::println(stderr, "fields are KEY=VALUE: {}", rest[i]);
                    return 2;
                }
                fields[rest[i].substr(0, eq)] =
                    parse_value(std::string_view(rest[i]).substr(eq + 1));
            }
            req["fields"] = fields;
        }
        return run(c, req, false);
    }
    if(cmd == "image" && !rest.empty()) {
        auto req = nlohmann::json{{"op", "image"}, {"file", rest[0]}};
        if(rest.size() == 3 && rest[1] == "--max-frame") {
            req["max_frame"] = std::stoi(rest[2]);
        }
        return run(c, req, false);
    }
    if(cmd == "raw" && rest.size() == 1) {
        return run(c, {{"op", "raw"}, {"frame", rest[0]}}, false);
    }
    if(cmd == "watch") {
        auto cmds = nlohmann::json::array();
        auto req  = nlohmann::json{{"op", "watch"}, {"decode", true}};
        for(const auto& r : rest) {
            if(r == "--tx") {
                req["tx"] = true;
            } else if(r == "--no-decode") {
                req["decode"] = false;
            } else if(r != "*") {
                cmds.push_back(r);
            }
        }
        req["cmds"] = cmds.empty() ? nlohmann::json("*") : cmds;
        return run(c, req, true);
    }
    if(cmd == "subscribe" && !rest.empty()) {
        c.send({{"op", "watch"}, {"cmds", {rest[0]}}});
        auto req = nlohmann::json{{"op", "subscribe"}, {"type", rest[0]}};
        if(rest.size() >= 2) {
            req["interval"] = std::stoi(rest[1]);
        }
        return run(c, req, true);
    }
    if(cmd == "mode" && rest.size() == 1) {
        return run(c, {{"op", "mode"}, {"mode", rest[0]}}, false);
    }
    if(cmd == "json" && rest.size() == 1) {
        auto req = nlohmann::json::parse(rest[0], nullptr, false);
        if(!req.is_object()) {
            std::println(stderr, "not a JSON object");
            return 2;
        }
        return run(c, req, req.value("op", "") == "watch");
    }
    std::print(stderr, "{}", usage);
    return 2;
}
