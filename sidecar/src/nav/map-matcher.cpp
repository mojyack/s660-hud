#include "map-matcher.hpp"

#include <memory>

#include "../core/idle-io.hpp"
#include "../core/log.hpp"
#include "../core/time.hpp"
#include "router.hpp"

auto MatchWorker::start(std::string config) -> void {
    thread = std::thread([this, config = std::move(config)] {
        idle_io();
        auto       err  = std::string();
        const auto make = reinterpret_cast<Matcher* (*)(const char*)>(valhalla_module_symbol("sidecar_valhalla_matcher", err));
        const auto m    = std::unique_ptr<Matcher>(make != nullptr ? make(config.c_str()) : nullptr);
        if(m == nullptr) {
            LOG_WARN(logger, "matcher: disabled");
            return;
        }
        LOG_INFO(logger, "matcher: ready");
        auto lock = std::unique_lock(mutex);
        while(true) {
            cv.wait(lock, [this] { return quit || in; });
            if(quit) {
                return;
            }
            const auto fix     = *std::exchange(in, std::nullopt);
            const auto targets = this->targets;
            lock.unlock();
            const auto t0 = ticks_ns();
            auto       r  = m->match(fix, targets);
            lock.lock();
            if(r.time != out.time || seq == 0) { // standing still returns the last result again
                LOG_DEBUG(logger, "matcher: fix {:.3f} {:.7f},{:.7f} {:.0f} deg {:.1f} m/s acc {:.0f} -> {} {:.1f} m {} ({:.1f} ms, {} targets)", fix.time, fix.pos.lat, fix.pos.lon, fix.heading,
                          fix.speed, fix.accuracy, r.valid ? "on" : "no road", r.dist_m, r.name, double(ticks_ns() - t0) / 1e6, targets.n);
                out = std::move(r);
                seq += 1;
            }
        }
    });
}

auto MatchWorker::post(const Fix& fix, const MatchTargets& targets) -> void {
    if(!thread.joinable()) {
        return;
    }
    {
        const auto lock = std::lock_guard(mutex);
        in              = fix;
        this->targets   = targets;
    }
    cv.notify_one();
}

auto MatchWorker::take() -> std::optional<MatchResult> {
    const auto lock = std::lock_guard(mutex);
    if(seq == seen) {
        return std::nullopt;
    }
    seen = seq;
    return out;
}

auto MatchWorker::stop() -> void {
    if(!thread.joinable()) {
        return;
    }
    {
        const auto lock = std::lock_guard(mutex);
        quit            = true;
    }
    cv.notify_one();
    thread.join();
}
