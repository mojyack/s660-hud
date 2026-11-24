#include <charconv>
#include <fstream>

#include "../core/log.hpp"
#include "session-log.hpp"

namespace {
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
    if(hex.size() != ftavn::rcn_size * 2) {
        return std::nullopt;
    }
    const auto p = ftavn::from_hex(hex);
    if(!p) {
        return std::nullopt;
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
    return ftavn::decode_rcn(*p);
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

auto SessionLog::poll(const double now, const Sink& sink) -> void {
    while(next < samples.size() && samples[next].first - start <= now) {
        sink(samples[next].second, samples[next].first - start);
        next += 1;
    }
}
