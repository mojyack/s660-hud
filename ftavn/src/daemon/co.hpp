#pragma once
#include <chrono>

#include <coop/runner.hpp>
#include <coop/single-event.hpp>
#include <coop/task-handle.hpp>

// small coop helpers
namespace co {
// TaskHandle::cancel on a handle that never got a task dereferences an unset
// runner
inline auto cancel(coop::TaskHandle& h) -> void {
    if(h.task != nullptr) {
        h.cancel();
    }
}

// waits for `ev` at most `d`; false on timeout
inline auto wait(coop::SingleEvent& ev, const std::chrono::steady_clock::duration d) -> coop::SingleEventAwaiter {
    return coop::wait_for_event(ev, std::chrono::duration_cast<std::chrono::microseconds>(d).count());
}
} // namespace co
