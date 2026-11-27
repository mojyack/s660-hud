#pragma once
#include <chrono>

#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/single-event.hpp>
#include <coop/task-handle.hpp>
#include <coop/timer.hpp>

#include "../util/cleaner.hpp"

// small coop helpers
namespace co {
namespace impl {
inline auto timeout_task(const std::chrono::steady_clock::duration d,
                         bool* const fired, coop::SingleEvent* const ev)
    -> coop::Async<void> {
    co_await coop::sleep(d);
    *fired = true;
    ev->notify();
}
} // namespace impl

// TaskHandle::cancel on a handle that never got a task dereferences an unset
// runner
inline auto cancel(coop::TaskHandle& h) -> void {
    if(h.task != nullptr) {
        h.cancel();
    }
}

// waits for `ev` at most `d`; false on timeout. `ev` must be fresh (not reused
// after a timeout).
inline auto wait(coop::SingleEvent&                        ev,
                 const std::chrono::steady_clock::duration d)
    -> coop::Async<bool> {
    auto       fired  = false;
    auto       timer  = coop::TaskHandle();
    const auto guard  = Cleaner{[&] { cancel(timer); }}; // also when this task is cancelled while waiting
    auto&      runner = *(co_await coop::reveal_runner());
    runner.push_task(impl::timeout_task(d, &fired, &ev), &timer);
    co_await ev;
    co_return !fired;
}
} // namespace co
