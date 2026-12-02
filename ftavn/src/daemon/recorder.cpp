// the JSONL record of every frame, in proto/session.py's format (read by app
// --vehicle-log and proto/hud/rcn_feed.py): {"dir": "RX", "hex": .., "id": ..,
// "kind": "D", "seq": .., "len": .., "cmd": "RCN", "dseq": .., "value": ..,
// "payload": .., "t": ..}; TX: {"dir": "TX", "note": "req CNR", "hex": .., "t":
// ..}
#include <array>
#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <thread>

#include <unistd.h>

#include "../protocol/rcn.hpp"
#include "daemon.hpp"
#include "log.hpp"

namespace {
// a JSON string of latin1 bytes (as json.dumps(ensure_ascii=False) of
// bytes.decode("latin1"))
auto jstr(const std::string_view s) -> std::string {
    auto out = std::string("\"");
    for(const auto ch : s) {
        const auto c = uint8_t(ch);
        if(c == '"' || c == '\\') {
            out += '\\';
            out += char(c);
        } else if(c < 0x20) {
            out += std::format("\\u{:04x}", c);
        } else if(c < 0x80) {
            out += char(c);
        } else {
            out += char(0xc0 | c >> 6);
            out += char(0x80 | (c & 0x3f));
        }
    }
    return out + "\"";
}

// round(x, 4) as Python prints it: 18.0481, 12.5, 3.0
auto pyfloat(const double x) -> std::string {
    auto s = std::format("{:.4f}", x);
    while(s.ends_with('0') && !s.ends_with(".0")) {
        s.pop_back();
    }
    return s;
}
} // namespace

auto Daemon::rec_open() -> void {
    const auto per_link = !opts.log_dir.empty();
    if(per_link) {
        rec_close();
        rec_no += 1;
        auto ec = std::error_code();
        std::filesystem::create_directories(opts.log_dir, ec);
        const auto now = std::time(nullptr);
        auto       tm  = std::tm();
        localtime_r(&now, &tm);
        rec_path = std::format("{}/drive-{:02}{:02}{:02}-{}.jsonl", opts.log_dir, tm.tm_hour, tm.tm_min, tm.tm_sec, rec_no);
    } else if(opts.log_file.empty() || rec != nullptr) {
        return;
    } else {
        rec_path = opts.log_file;
    }
    rec    = fopen(rec_path.data(), "a");
    rec_t0 = Clock::now();
    if(rec == nullptr) {
        LOG_ERROR(logger, "cannot open log {}", rec_path);
        return;
    }
    if(per_link) {
        setvbuf(rec, nullptr, _IOLBF, 0);
        LOG_INFO(logger, "recording to {}", rec_path);
    }
    rec_mark_open();
}

// t = 0 on the monotonic clock (CLOCK_MONOTONIC: steady_clock) and the boot, so
// other logs of the same boot line up (the app's --gnss-log has the same clock)
auto Daemon::rec_mark_open() -> void {
    auto id = std::string();
    if(const auto f = fopen("/proc/sys/kernel/random/boot_id", "r"); f != nullptr) {
        auto buf = std::array<char, 64>();
        if(fgets(buf.data(), buf.size(), f) != nullptr) {
            id = buf.data();
            while(!id.empty() && id.back() == '\n') {
                id.pop_back();
            }
        }
        fclose(f);
    }
    const auto mono = std::chrono::duration<double>(rec_t0.time_since_epoch()).count();
    rec_event(std::format("open: monotonic {:.4f} boot_id {}", mono, id));
}

auto Daemon::rec_close() -> void {
    if(rec != nullptr) {
        fclose(rec);
        rec = nullptr;
    }
}

namespace {
auto rec_syncing = std::atomic_bool(false); // not a member: the thread may outlive the Daemon
} // namespace

auto Daemon::rec_rcn(const ftavn::Frame& f) -> void {
    if(rec == nullptr) {
        return;
    }
    const auto r = ftavn::decode_rcn(f.payload);
    if(!r || !r->speed) {
        return;
    }
    if(*r->speed >= 10) {
        rec_moving = true;
        return;
    }
    if(*r->speed != 0 || !rec_moving || rec_syncing.exchange(true)) {
        return;
    }
    rec_moving = false;
    fflush(rec);
    // off this thread: writing back to the SD can take a while
    const auto fd = dup(fileno(rec));
    std::thread([fd] {
        const auto t0 = Clock::now();
        syncfs(fd);
        close(fd);
        LOG_INFO(logger, "stopped: synced in {} ms",
                 std::chrono::duration_cast<std::chrono::milliseconds>(
                     Clock::now() - t0)
                     .count());
        rec_syncing = false;
    }).detach();
}

namespace {
auto t_of(const Clock::time_point t0) -> std::string {
    return pyfloat(std::chrono::duration<double>(Clock::now() - t0).count());
}
} // namespace

auto Daemon::rec_rx(const ftavn::Frame& f, const ftavn::Bytes& raw) -> void {
    if(rec == nullptr) {
        return;
    }
    auto line = std::format(
        R"({{"dir": "RX", "hex": "{}", "id": {}, "kind": "{:c}", "seq": {}, "len": {}, "cmd": {}, )",
        ftavn::to_hex(raw), f.id, char(f.kind), f.seq, raw.size(),
        jstr(f.name()));
    if(f.kind != ftavn::Kind::Nack) {
        line += std::format(R"("dseq": {}, "value": {}, )", f.dseq, f.value);
    }
    line += std::format(R"("payload": "{}", "t": {}}})", ftavn::to_hex(f.payload),
                        t_of(rec_t0));
    line += '\n';
    fputs(line.data(), rec);
}

auto Daemon::rec_rx_error(const std::string& err, const ftavn::Bytes& dropped)
    -> void {
    if(rec != nullptr) {
        fprintf(rec, "{\"dir\": \"RX\", \"err\": %s, \"hex\": \"%s\", \"t\": %s}\n",
                jstr(err).data(), ftavn::to_hex(dropped).data(),
                t_of(rec_t0).data());
    }
}

auto Daemon::rec_tx(const ftavn::Bytes& frame, const std::string& note)
    -> void {
    if(rec == nullptr) {
        return;
    }
    if(note == "req IMG") { // no image bodies
        fprintf(rec,
                "{\"dir\": \"TX\", \"note\": \"req IMG\", \"len\": %zu, \"hex\": "
                "\"%s\", \"t\": %s}\n",
                frame.size(),
                ftavn::to_hex(ftavn::BytesRef(frame).first(
                                  std::min(frame.size(), size_t(44))))
                    .data(),
                t_of(rec_t0).data());
    } else {
        fprintf(
            rec, "{\"dir\": \"TX\", \"note\": %s, \"hex\": \"%s\", \"t\": %s}\n",
            jstr(note).data(), ftavn::to_hex(frame).data(), t_of(rec_t0).data());
    }
}

auto Daemon::rec_event(const std::string& text) -> void {
    if(rec != nullptr) {
        fprintf(rec, "{\"event\": %s, \"t\": %s}\n", jstr(text).data(),
                t_of(rec_t0).data());
    }
}
