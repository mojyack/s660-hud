#include "bt-pair.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../core/log.hpp"
#include "../core/time.hpp"

auto BtPair::start() -> bool {
    ensure(!script.empty() && !running());
    auto fds = std::array<int, 2>();
    ensure(pipe2(fds.data(), O_CLOEXEC) == 0, "bt: pipe: {}", strerror(errno));
    auto rd = FileDescriptor(fds[0]);
    auto wr = FileDescriptor(fds[1]);
    fcntl(rd.as_handle(), F_SETFL, O_NONBLOCK);

    auto actions = posix_spawn_file_actions_t();
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, wr.as_handle(), STDOUT_FILENO); // dup2 clears CLOEXEC
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    // a process group of its own, to kill bluetoothctl with it. main blocks SIGINT / SIGTERM in every thread
    // (App's signalfd): unblocked, so cancel() can stop it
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
    auto       argv = std::array{(char*)"sh", script.data(), (char*)nullptr};
    const auto r    = posix_spawn(&pid, "/bin/sh", &actions, &attr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if(r != 0) {
        pid = -1;
        LOG_ERROR(logger, "bt: cannot run {}: {}", script, strerror(r));
        state  = State::failed;
        reason = "error";
        return false;
    }
    LOG_INFO(logger, "bt: pairing: {} (pid {})", script, pid);
    out     = std::move(rd);
    started = ticks_ns();
    state   = State::scanning;
    name.clear();
    reason.clear();
    line.clear();
    return true;
}

auto BtPair::cancel(const char* const why) -> void {
    if(!running()) {
        return;
    }
    LOG_INFO(logger, "bt: pairing stopped: {}", why);
    kill(-pid, SIGTERM);
    auto status = 0;
    waitpid(pid, &status, 0); // sh exits at once on SIGTERM
    pid = -1;
    out.close();
    state  = State::failed;
    reason = why;
}

auto BtPair::update() -> void {
    if(!running()) {
        return;
    }
    auto buf = std::array<char, 256>();
    while(true) {
        const auto n = read(out.as_handle(), buf.data(), buf.size());
        if(n <= 0) {
            break; // EAGAIN, or EOF (the script and its children are done with the pipe)
        }
        for(auto i = 0; i < n; i += 1) {
            if(buf[i] == '\n') {
                handle_line(std::exchange(line, {}));
            } else if(line.size() < 1024) {
                line += buf[i];
            }
        }
    }
    auto       status = 0;
    const auto r      = waitpid(pid, &status, WNOHANG);
    if(r == pid) {
        finish(status);
    } else if(r < 0) {
        LOG_ERROR(logger, "bt: waitpid: {}", strerror(errno));
        pid = -1;
        out.close();
        state  = State::failed;
        reason = "error";
    } else if(double(ticks_ns() - started) * 1e-9 > timeout_s) {
        cancel("timeout");
    }
}

auto BtPair::handle_line(const std::string& l) -> void {
    LOG_INFO(logger, "bt: {}", l);
    // "scan", "pair ADDR NAME", "ok ADDR NAME", "fail REASON"
    const auto word = l.substr(0, l.find(' '));
    const auto rest = [&](const size_t skip) {
        auto pos = size_t(0);
        for(auto i = size_t(0); i < skip && pos != std::string::npos; i += 1) {
            pos = l.find(' ', pos);
            pos = pos == std::string::npos ? pos : pos + 1;
        }
        return pos == std::string::npos ? std::string() : l.substr(pos);
    };
    if(word == "scan") {
        state = State::scanning;
    } else if(word == "pair") {
        state = State::pairing;
        name  = rest(2);
    } else if(word == "ok") {
        state = State::ok;
        name  = rest(2);
    } else if(word == "fail") {
        state  = State::failed;
        reason = rest(1);
    }
}

auto BtPair::finish(const int status) -> void {
    // the last lines (the pipe may still have them after the exit)
    auto buf = std::array<char, 256>();
    for(auto n = read(out.as_handle(), buf.data(), buf.size()); n > 0; n = read(out.as_handle(), buf.data(), buf.size())) {
        line.append(buf.data(), size_t(n));
    }
    for(auto p = line.find('\n'); p != std::string::npos; p = line.find('\n')) {
        handle_line(line.substr(0, p));
        line.erase(0, p + 1);
    }
    pid = -1;
    out.close();
    const auto code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    LOG_INFO(logger, "bt: pairing script exited ({})", code);
    if(code == 0 && state == State::ok) {
        return;
    }
    if(state != State::failed) {
        state  = State::failed;
        reason = "error"; // ended without saying why
    }
}

BtPair::~BtPair() {
    cancel("exit");
}
