#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>

#include "../core/log.hpp"
#include "session-log.hpp"

namespace {
auto hex_nibble(const char c) -> int {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                        : c >= 'A' && c <= 'F'   ? c - 'A' + 10
                                                                 : -1;
}

// the string value of "key": "..." (no escapes in these logs)
auto str_field(const std::string_view line, const std::string_view key) -> std::string_view {
    const auto k = line.find(key);
    if(k == std::string_view::npos) {
        return {};
    }
    const auto q0 = line.find('"', k + key.size());
    const auto q1 = q0 == std::string_view::npos ? q0 : line.find('"', q0 + 1);
    if(q1 == std::string_view::npos) {
        return {};
    }
    return line.substr(q0 + 1, q1 - q0 - 1);
}
} // namespace

auto SessionLog::parse_line(const std::string_view line, double* const t) -> std::optional<Rcn> {
    if(str_field(line, "\"cmd\":") != "RCN") {
        return std::nullopt;
    }
    const auto hex = str_field(line, "\"payload\":");
    if(hex.size() != rcn_size * 2) {
        return std::nullopt;
    }
    auto p = std::array<uint8_t, rcn_size>();
    for(auto i = 0; i < rcn_size; i += 1) {
        const auto hi = hex_nibble(hex[i * 2]), lo = hex_nibble(hex[i * 2 + 1]);
        if(hi < 0 || lo < 0) {
            return std::nullopt;
        }
        p[i] = uint8_t(hi << 4 | lo);
    }
    if(t != nullptr) {
        *t = 0;
        if(const auto k = line.find("\"t\":"); k != std::string_view::npos) {
            auto b = k + 4;
            while(b < line.size() && line[b] == ' ') {
                b += 1;
            }
            std::from_chars(line.data() + b, line.data() + line.size(), *t);
        }
    }
    return decode_rcn(p);
}

auto SessionLog::open_replay(const std::string& path, const double from) -> bool {
    auto in = std::ifstream(path);
    if(!in) {
        LOG_ERROR(logger, "vehicle log: cannot open {}", path);
        return false;
    }
    auto line = std::string();
    auto t0   = -1.0;
    while(std::getline(in, line)) {
        auto t = 0.0;
        if(auto r = parse_line(line, &t)) {
            if(t0 < 0) {
                t0 = t;
            }
            samples.emplace_back(t - t0, *r);
        }
    }
    start = from;
    while(next < samples.size() && samples[next].first < start - 1) { // keep 1 s before `from` (smoothing history)
        next += 1;
    }
    LOG_INFO(logger, "vehicle log {}: {} RCN samples ({:.0f} s), from {:.1f} s", path, samples.size(),
             samples.empty() ? 0.0 : samples.back().first, from);
    return !samples.empty();
}

auto SessionLog::open_follow(const std::string& d) -> bool {
    dir = d;
    if(!std::filesystem::is_directory(dir)) {
        LOG_WARN(logger, "vehicle: {} is not a directory (yet); waiting for it", dir);
    }
    LOG_INFO(logger, "vehicle: following the newest drive-*.jsonl in {}", dir);
    return true;
}

auto SessionLog::close() -> void {
    if(fp != nullptr) {
        fclose(fp);
        fp = nullptr;
    }
}

auto SessionLog::rescan(const double now) -> void {
    last_scan  = now;
    auto ec    = std::error_code();
    auto best  = std::filesystem::path();
    auto btime = std::filesystem::file_time_type::min();
    for(const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        const auto name = e.path().filename().string();
        if(!name.starts_with("drive-") || !name.ends_with(".jsonl")) {
            continue;
        }
        if(const auto mt = e.last_write_time(ec); !ec && mt > btime) {
            best = e.path(), btime = mt;
        }
    }
    if(best.empty() || best.string() == cur_file) {
        return;
    }
    const auto first = cur_file.empty();
    close();
    cur_file = best.string();
    fp       = fopen(cur_file.c_str(), "r");
    partial.clear();
    receiving = false;
    if(fp != nullptr && first) {
        fseek(fp, 0, SEEK_END); // (re)started mid-session: live data only; newer sessions from their start
    }
    LOG_INFO(logger, "vehicle: tailing {}", cur_file);
}

auto SessionLog::poll(const double now, const Sink& sink) -> void {
    if(!samples.empty()) {
        while(next < samples.size() && samples[next].first - start <= now) {
            sink(samples[next].second, samples[next].first - start);
            next += 1;
        }
        return;
    }
    if(dir.empty()) {
        return;
    }
    if(now - last_scan >= 1 || now < last_scan) {
        rescan(now);
    }
    if(fp == nullptr) {
        return;
    }
    auto buf = std::array<char, 16384>();
    while(true) {
        const auto n = fread(buf.data(), 1, buf.size(), fp);
        if(n == 0) {
            clearerr(fp); // at the end for now; more will be appended
            break;
        }
        partial.append(buf.data(), n);
    }
    auto pos = size_t(0);
    for(auto nl = partial.find('\n'); nl != std::string::npos; nl = partial.find('\n', pos)) {
        if(const auto r = parse_line(std::string_view(partial).substr(pos, nl - pos), nullptr)) {
            if(!receiving) {
                receiving = true;
                LOG_INFO(logger, "vehicle: receiving RCN from {}", cur_file);
            }
            sink(*r, now);
        }
        pos = nl + 1;
    }
    partial.erase(0, pos);
}
