#pragma once
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../../../ftavn/src/protocol/rcn.hpp"

using ftavn::Rcn;

// replays the RCN samples of a session log (the JSONL that ftavnd and proto/session.py
// record) on the simulation clock: fast-forward, pause and headless work. Live data comes
// from ftavnd's socket instead (ftavn-feed.hpp).
struct SessionLog {
    using Sink = std::function<void(const Rcn&, double t)>; // t: sim time of the sample

    std::vector<std::pair<double, Rcn>> samples; // (seconds from the first sample, data)
    size_t                              next  = 0;
    double                              start = 0; // log time at sim time 0

    // the RCN payload of one JSONL line, if it is an RCN frame
    static auto parse_line(std::string_view line, double* t) -> std::optional<Rcn>;

    auto open_replay(const std::string& path, double from) -> bool;
    // deliver the samples due by sim time `now`
    auto poll(double now, const Sink& sink) -> void;
};
