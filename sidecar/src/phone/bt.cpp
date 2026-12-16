#include "bt.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstring>
#include <functional>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../core/log.hpp"
#include "../core/time.hpp"

namespace {
// the words of a line: the first n - 1 split at spaces, the last the rest (a name may have spaces)
auto split(const std::string& l, const size_t n) -> std::vector<std::string> {
    auto r   = std::vector<std::string>();
    auto pos = size_t(0);
    while(r.size() + 1 < n) {
        const auto sp = l.find(' ', pos);
        if(sp == std::string::npos) {
            break;
        }
        r.push_back(l.substr(pos, sp - pos));
        pos = sp + 1;
    }
    r.push_back(l.substr(pos));
    return r;
}

// runs `sh SCRIPT CMD [ARG]` in a process group of its own; its stdout in `out` (non-blocking)
auto spawn_script(const std::string& script, const char* const cmd, const std::string& arg, FileDescriptor& out) -> pid_t {
    constexpr auto error_value = pid_t(-1);
    auto           fds         = std::array<int, 2>();
    ensure_v(pipe2(fds.data(), O_CLOEXEC) == 0, "bt: pipe: {}", strerror(errno));
    auto rd = FileDescriptor(fds[0]);
    auto wr = FileDescriptor(fds[1]);
    fcntl(rd.as_handle(), F_SETFL, O_NONBLOCK);

    auto actions = posix_spawn_file_actions_t();
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, wr.as_handle(), STDOUT_FILENO); // dup2 clears CLOEXEC
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    // a process group of its own, to kill bluetoothctl with it. main blocks SIGINT / SIGTERM in every thread
    // (App's signalfd): unblocked, so it can be killed
    auto attr = posix_spawnattr_t();
    posix_spawnattr_init(&attr);
    auto mask = sigset_t();
    sigemptyset(&mask);
    posix_spawnattr_setsigmask(&attr, &mask);
    auto def = sigset_t();
    sigemptyset(&def);
    sigaddset(&def, SIGPIPE);
    posix_spawnattr_setsigdefault(&attr, &def);
    posix_spawnattr_setpgroup(&attr, 0);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP);
    auto       s    = script;
    auto       a    = arg;
    auto       argv = std::array{(char*)"sh", s.data(), (char*)cmd, arg.empty() ? nullptr : a.data(), (char*)nullptr};
    auto       pid  = pid_t(-1);
    const auto r    = posix_spawn(&pid, "/bin/sh", &actions, &attr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    ensure_v(r == 0, "bt: cannot run {}: {}", script, strerror(r));
    LOG_INFO(logger, "bt: {} {} (pid {})", cmd, arg, pid);
    out = std::move(rd);
    return pid;
}

// the complete lines available on fd (`line` keeps a partial one)
auto read_lines(const int fd, std::string& line, const std::function<void(std::string)>& on_line) -> void {
    auto buf = std::array<char, 256>();
    while(true) {
        const auto n = read(fd, buf.data(), buf.size());
        if(n <= 0) {
            break; // EAGAIN, or EOF (the script and its children are done with the pipe)
        }
        for(auto i = 0; i < n; i += 1) {
            if(buf[i] == '\n') {
                on_line(std::exchange(line, {}));
            } else if(line.size() < 1024) {
                line += buf[i];
            }
        }
    }
}
} // namespace

auto Bt::run(const Op o, const char* const cmd, const std::string& arg) -> bool {
    ensure(!script.empty() && !running());
    pid = spawn_script(script, cmd, arg, out);
    if(pid < 0) {
        return false;
    }
    started = ticks_ns();
    op      = o;
    line.clear();
    return true;
}

auto Bt::start_list() -> bool {
    if(running()) {
        want_list = true;
        return true;
    }
    want_list = false;
    listing.clear();
    return run(Op::list, "list", {});
}

// makes room for a new child: a scan or a pairing stops, a list comes again later; false while a remove runs
auto Bt::preempt() -> bool {
    if(op == Op::remove) {
        return false;
    }
    if(op == Op::list) {
        want_list = true;
    }
    stop();
    kill_child();
    return true;
}

auto Bt::start_scan() -> bool {
    ensure(preempt());
    found.clear();
    result = Result::none;
    name.clear();
    reason.clear();
    return run(Op::scan, "scan", {});
}

auto Bt::start_pair(const std::string& addr) -> bool {
    ensure(preempt());
    const auto it = std::ranges::find(found, addr, &Found::addr);
    target        = it != found.end() ? it->name : addr;
    result        = Result::none;
    name.clear();
    reason.clear();
    if(!run(Op::pair, "pair", addr)) {
        result = Result::failed;
        name   = target;
        reason = "error";
        return false;
    }
    return true;
}

auto Bt::start_remove(const std::string& addr) -> bool {
    ensure(preempt());
    result = Result::none;
    name.clear();
    reason.clear();
    return run(Op::remove, "remove", addr);
}

auto Bt::stop() -> void {
    if(op != Op::scan && op != Op::pair) {
        return;
    }
    LOG_INFO(logger, "bt: {} stopped", op_names[size_t(op)]);
    const auto was = op;
    kill_child();
    if(was == Op::pair) {
        want_list = true; // it may have paired before the kill
    }
}

auto Bt::kill_child() -> void {
    if(!running()) {
        return;
    }
    kill(-pid, SIGTERM);
    auto status = 0;
    waitpid(pid, &status, 0); // sh exits at once on SIGTERM
    pid = -1;
    out.close();
    op = Op::none;
}

auto Bt::drain() -> void {
    read_lines(out.as_handle(), line, [this](const std::string& l) { handle_line(l); });
}

auto Bt::start_battery(const std::string& addr) -> bool {
    kill_battery();
    battery = Battery{.addr = addr};
    ensure(!script.empty());
    battery.pid = spawn_script(script, "battery", addr, battery.out);
    ensure(battery.pid >= 0);
    battery.started = ticks_ns();
    return true;
}

auto Bt::battery_done() const -> bool {
    return battery.pid < 0;
}

auto Bt::kill_battery() -> void {
    if(battery.pid < 0) {
        return;
    }
    kill(-battery.pid, SIGTERM);
    auto status = 0;
    waitpid(battery.pid, &status, 0);
    battery.pid = -1;
    battery.out.close();
}

auto Bt::update_battery() -> void {
    if(battery.pid < 0) {
        return;
    }
    const auto take = [this](const std::string& l) {
        LOG_INFO(logger, "bt: {}", l);
        const auto w = split(l, 3);
        if(w.size() == 3 && w[0] == "battery" && w[1] == battery.addr) {
            auto v = 0;
            if(std::from_chars(w[2].data(), w[2].data() + w[2].size(), v).ec == std::errc() && v >= 0 && v <= 100) {
                battery.percent = v;
            }
        }
    };
    read_lines(battery.out.as_handle(), battery.line, take);
    auto status = 0;
    if(const auto r = waitpid(battery.pid, &status, WNOHANG); r == battery.pid || r < 0) {
        read_lines(battery.out.as_handle(), battery.line, take);
        battery.pid = -1;
        battery.out.close();
    } else if(double(ticks_ns() - battery.started) * 1e-9 > battery_timeout_s) {
        LOG_WARN(logger, "bt: battery took too long");
        kill_battery();
    }
}

auto Bt::update() -> void {
    update_battery();
    if(!running()) {
        if(want_list || (!listed && !script.empty() && double(ticks_ns() - list_failed) * 1e-9 > list_retry_s)) {
            start_list();
        }
        return;
    }
    drain();
    auto       status = 0;
    const auto r      = waitpid(pid, &status, WNOHANG);
    if(r == pid) {
        drain(); // the last lines (the pipe may still have them after the exit)
        pid = -1;
        out.close();
        finish(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    } else if(r < 0) {
        LOG_ERROR(logger, "bt: waitpid: {}", strerror(errno));
        pid = -1;
        out.close();
        finish(-1);
    } else if(double(ticks_ns() - started) * 1e-9 > timeout_s) {
        LOG_WARN(logger, "bt: {} took too long", op_names[size_t(op)]);
        const auto was = op;
        kill_child();
        op     = was;
        reason = "timeout";
        finish(-1);
    }
}

auto Bt::handle_line(const std::string& l) -> void {
    const auto w = split(l, 4);
    if(w[0] != "found") {
        LOG_INFO(logger, "bt: {}", l);
    }
    if(w[0] == "dev" && w.size() >= 2) {
        const auto d = split(l, 3);
        listing.push_back({d[1], d.size() > 2 ? d[2] : d[1]});
    } else if(w[0] == "found" && w.size() == 4) {
        if(const auto it = std::ranges::find(found, w[1], &Found::addr); it != found.end()) {
            *it = {w[1], w[2], w[3]};
        } else {
            LOG_INFO(logger, "bt: {}", l);
            found.push_back({w[1], w[2], w[3]});
        }
    } else if(w[0] == "pair" && w.size() >= 3 && !split(l, 3)[2].empty()) {
        target = split(l, 3)[2];
    } else if(w[0] == "ok") {
        result = Result::paired;
        name   = target;
    } else if(w[0] == "fail" && w.size() >= 2) {
        reason = w[1];
    }
}

auto Bt::finish(const int code) -> void {
    const auto was = std::exchange(op, Op::none);
    LOG_INFO(logger, "bt: {} exited ({})", op_names[size_t(was)], code);
    switch(was) {
    case Op::list:
        if(code == 0) {
            listed  = true;
            devices = std::move(listing);
        } else {
            list_failed = ticks_ns();
        }
        break;
    case Op::scan:
        if(code != 0 && reason == "nobluetooth") {
            result = Result::failed;
            name.clear();
        }
        break;
    case Op::pair:
        if(result != Result::paired) {
            result = Result::failed;
            name   = target;
            if(reason.empty()) {
                reason = "error";
            }
        }
        want_list = true;
        break;
    case Op::remove:
        want_list = true;
        break;
    case Op::none:
        break;
    }
}

Bt::~Bt() {
    kill_child();
    kill_battery();
}
