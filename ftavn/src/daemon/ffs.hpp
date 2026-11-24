#pragma once
#include <list>
#include <optional>
#include <vector>

#include <coop/generator.hpp>
#include <coop/single-event.hpp>
#include <linux/aio_abi.h>
#include <linux/usb/ch9.h>

#include "../protocol/bytes.hpp"
#include "../util/fd.hpp"

// FunctionFS: ep0 (events, control requests) and the bulk pair.
// The bulk endpoints use kernel AIO with an eventfd, so a write that never
// completes (HU gone, host not reading) can time out and be cancelled instead
// of blocking the daemon (the hang of proto/session.py, spec §1.2).
namespace functionfs {
enum class EventType {
    Bind,
    Unbind,
    Enable,
    Disable,
    Setup,
    Suspend,
    Resume,
};

struct Event {
    EventType       type;
    usb_ctrlrequest setup; // Setup only
};

auto event_name(EventType t) -> const char*;

struct Ep0 {
    FileDescriptor fd;

    // open <mount>/ep0 and write the descriptors (FS 64 / HS 512 bulk pair) and
    // strings
    auto open(const char* mount) -> bool;
    // events available now (call when fd is readable)
    auto read_events() -> std::vector<Event>;
    // control transfer data stages
    auto reply(ftavn::BytesRef data) -> bool;                // IN
    auto receive(size_t len) -> std::optional<ftavn::Bytes>; // OUT
    auto stall(bool in) -> void;
};

struct Bulk {
    struct Op {
        iocb         cb   = {};
        ftavn::Bytes buf  = {};
        bool         done = false;
        bool         abandoned =
            false; // its waiter left (timeout / cancelled task): nobody to notify
        long              res = 0;
        coop::SingleEvent ev;
    };

    aio_context_t  ctx = 0;
    FileDescriptor efd;    // completions
    FileDescriptor in_ep;  // ep1: device -> host (we write)
    FileDescriptor out_ep; // ep2: host -> device (we read)
    std::list<Op>  ops;    // in flight (stable addresses)

    // open ep1/ep2 (after ENABLE)
    auto open(const char* mount) -> bool;
    auto close() -> void;
    auto is_open() const -> bool { return in_ep.as_handle() >= 0; }

    // dispatches completions; run as a task while open
    auto pump() -> coop::Async<void>;
    // one read of up to `max` bytes; nullopt on error (errno-like code in *err)
    auto read(size_t max, long* err) -> coop::Async<std::optional<ftavn::Bytes>>;
    // writes all of data (one transfer); false on error or timeout (then
    // cancelled)
    auto write(ftavn::BytesRef data, std::chrono::milliseconds timeout, long* err)
        -> coop::Async<bool>;

    ~Bulk() { close(); }

    // internal
    auto submit(Op& op, int fd, bool write) -> bool;
    auto cancel(Op& op) -> void;
    auto abandon(Op& op) -> void;
    auto drop(Op& op) -> void;
};
} // namespace functionfs
