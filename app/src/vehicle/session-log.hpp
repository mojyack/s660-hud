#pragma once
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "rcn.hpp"

// RCN samples from the JSONL logs that proto/session.py writes (the FTAvn
// session still runs in Python; drive_logger.sh starts it).
// - replay: a log file played back on the simulation clock (fast-forward / pause / headless work)
// - follow: the newest drive-*.jsonl in a directory, tailed live (switches to a
//   newer file when the logger starts a new session)
struct SessionLog {
    using Sink = std::function<void(const Rcn&, double t)>; // t: sim time of the sample

    // replay
    std::vector<std::pair<double, Rcn>> samples; // (seconds from the first sample, data)
    size_t                              next  = 0;
    double                              start = 0; // log time at sim time 0

    // follow
    std::string dir;
    std::string cur_file; // the log being tailed
    FILE*       fp = nullptr;
    std::string partial; // an incomplete last line
    double      last_scan = -1e9;
    bool        receiving = false; // logged the first sample of this file

    // the RCN payload of one JSONL line, if it is an RCN frame
    static auto parse_line(std::string_view line, double* t) -> std::optional<Rcn>;

    auto open_replay(const std::string& path, double from) -> bool;
    auto open_follow(const std::string& dir) -> bool;
    auto close() -> void;
    // deliver the samples due by sim time `now`
    auto poll(double now, const Sink& sink) -> void;

    ~SessionLog() {
        close();
    }

  private:
    auto rescan(double now) -> void;
};
