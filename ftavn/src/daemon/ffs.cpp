#include <array>
#include <cerrno>
#include <cstring>
#include <format>

#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <fcntl.h>
#include <linux/usb/functionfs.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "co.hpp"
#include "ffs.hpp"
#include "log.hpp"

namespace functionfs {
namespace {
auto io_setup(const unsigned nr, aio_context_t* const ctx) -> int {
    return int(syscall(__NR_io_setup, nr, ctx));
}
auto io_destroy(const aio_context_t ctx) -> int {
    return int(syscall(__NR_io_destroy, ctx));
}
auto io_submit(const aio_context_t ctx, const long n, iocb** const cbs) -> int {
    return int(syscall(__NR_io_submit, ctx, n, cbs));
}
auto io_cancel(const aio_context_t ctx, iocb* const cb, io_event* const ev)
    -> int {
    return int(syscall(__NR_io_cancel, ctx, cb, ev));
}
auto io_getevents(const aio_context_t ctx, const long min, const long max,
                  io_event* const evs, timespec* const t) -> int {
    return int(syscall(__NR_io_getevents, ctx, min, max, evs, t));
}

auto put16(ftavn::Bytes& b, const unsigned v) -> void {
    ftavn::Writer{b}.u16(v);
}

auto descriptors() -> ftavn::Bytes {
    const auto intf = [](ftavn::Bytes& b) {
        // bLength, INTERFACE, bInterfaceNumber, bAlternateSetting, bNumEndpoints,
        // class/subclass/protocol = vendor, iInterface
        b.insert(b.end(), {9, USB_DT_INTERFACE, 0, 0, 2, 0xff, 0xff, 0, 1});
    };
    const auto ep = [](ftavn::Bytes& b, const uint8_t addr, const unsigned mps) {
        b.insert(b.end(), {7, USB_DT_ENDPOINT, addr, USB_ENDPOINT_XFER_BULK});
        put16(b, mps);
        b.push_back(0);
    };
    auto body = ftavn::Bytes();
    auto w    = ftavn::Writer{body};
    w.u32(3).u32(3); // fs_count, hs_count
    intf(body), ep(body, 0x81, 64), ep(body, 0x02, 64);
    intf(body), ep(body, 0x81, 512), ep(body, 0x02, 512);
    auto out = ftavn::Bytes();
    ftavn::Writer{out}
        .u32(FUNCTIONFS_DESCRIPTORS_MAGIC_V2)
        .u32(uint32_t(12 + body.size()))
        .u32(FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC |
             FUNCTIONFS_ALL_CTRL_RECIP | FUNCTIONFS_CONFIG0_SETUP)
        .bytes(body);
    return out;
}

auto strings() -> ftavn::Bytes {
    constexpr auto s    = std::string_view("Android Accessory Interface");
    auto           body = ftavn::Bytes();
    ftavn::Writer{body}.u32(1).u32(1).u16(0x0409).fixed(s, s.size() + 1);
    auto out = ftavn::Bytes();
    ftavn::Writer{out}
        .u32(FUNCTIONFS_STRINGS_MAGIC)
        .u32(uint32_t(8 + body.size()))
        .bytes(body);
    return out;
}

auto write_all(const int fd, const ftavn::BytesRef b) -> bool {
    return ::write(fd, b.data(), b.size()) == ssize_t(b.size());
}
} // namespace

auto event_name(const EventType t) -> const char* {
    constexpr auto names = std::array{"BIND", "UNBIND", "ENABLE", "DISABLE",
                                      "SETUP", "SUSPEND", "RESUME"};
    return size_t(t) < names.size() ? names[size_t(t)] : "?";
}

auto Ep0::open(const char* const mount) -> bool {
    const auto path = std::format("{}/ep0", mount);
    fd              = FileDescriptor(::open(path.data(), O_RDWR | O_CLOEXEC));
    ensure(fd.as_handle() >= 0, "open {}: {}", path, strerror(errno));
    ensure(write_all(fd.as_handle(), descriptors()), "write descriptors: {}",
           strerror(errno));
    ensure(write_all(fd.as_handle(), strings()), "write strings: {}",
           strerror(errno));
    return true;
}

auto Ep0::read_events() -> std::vector<Event> {
    auto       buf = std::array<usb_functionfs_event, 4>();
    const auto n   = ::read(fd.as_handle(), buf.data(), sizeof(buf));
    auto       out = std::vector<Event>();
    for(auto i = 0; n > 0 && i < int(n / sizeof(usb_functionfs_event)); i += 1) {
        out.push_back({EventType(buf[size_t(i)].type), buf[size_t(i)].u.setup});
    }
    return out;
}

auto Ep0::reply(const ftavn::BytesRef data) -> bool {
    return ::write(fd.as_handle(), data.data(), data.size()) ==
           ssize_t(data.size());
}

auto Ep0::receive(const size_t len) -> std::optional<ftavn::Bytes> {
    auto       b = ftavn::Bytes(len);
    const auto n = ::read(fd.as_handle(), b.data(), len);
    if(n < 0) {
        return std::nullopt;
    }
    b.resize(size_t(n));
    return b;
}

auto Ep0::stall(const bool in) -> void {
    // a transfer in the wrong direction stalls the request
    auto dummy = uint8_t(0);
    if(in) {
        (void)!::read(fd.as_handle(), &dummy, 0);
    } else {
        (void)!::write(fd.as_handle(), &dummy, 0);
    }
}

auto Bulk::open(const char* const mount) -> bool {
    close();
    const auto in_path  = std::format("{}/ep1", mount);
    const auto out_path = std::format("{}/ep2", mount);
    in_ep               = FileDescriptor(::open(in_path.data(), O_RDWR | O_CLOEXEC));
    ensure(in_ep.as_handle() >= 0, "open {}: {}", in_path, strerror(errno));
    out_ep = FileDescriptor(::open(out_path.data(), O_RDWR | O_CLOEXEC));
    ensure(out_ep.as_handle() >= 0, "open {}: {}", out_path, strerror(errno));
    efd = FileDescriptor(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    ensure(efd.as_handle() >= 0, "eventfd: {}", strerror(errno));
    ctx = 0;
    ensure(io_setup(16, &ctx) == 0, "io_setup: {}", strerror(errno));
    return true;
}

auto Bulk::close() -> void {
    if(ctx != 0) {
        // cancel what is still queued; io_destroy waits for the rest
        for(auto& op : ops) {
            if(!op.done) {
                auto ev = io_event();
                io_cancel(ctx, &op.cb, &ev);
            }
        }
        io_destroy(ctx);
        ctx = 0;
    }
    // waiters still parked on an op are woken with an error
    ops.remove_if([](const Op& o) { return o.abandoned; });
    for(auto& op : ops) {
        if(!op.done) {
            op.done = true;
            op.res  = -ESHUTDOWN;
            op.ev.notify();
        }
    }
    in_ep  = FileDescriptor();
    out_ep = FileDescriptor();
    efd    = FileDescriptor();
}

auto Bulk::submit(Op& op, const int fd, const bool write) -> bool {
    op.cb                = iocb();
    op.cb.aio_data       = uint64_t(uintptr_t(&op));
    op.cb.aio_fildes     = uint32_t(fd);
    op.cb.aio_lio_opcode = write ? IOCB_CMD_PWRITE : IOCB_CMD_PREAD;
    op.cb.aio_buf        = uint64_t(uintptr_t(op.buf.data()));
    op.cb.aio_nbytes     = op.buf.size();
    op.cb.aio_flags      = IOCB_FLAG_RESFD;
    op.cb.aio_resfd      = uint32_t(efd.as_handle());
    auto* cb             = &op.cb;
    if(io_submit(ctx, 1, &cb) != 1) {
        op.done = true;
        op.res  = -errno;
        return false;
    }
    return true;
}

auto Bulk::cancel(Op& op) -> void {
    auto ev = io_event();
    if(ctx != 0 && io_cancel(ctx, &op.cb, &ev) == 0) {
        op.done = true; // completed synchronously by the cancel
        op.res  = long(ev.res);
    }
}

// the waiter leaves: cancel the transfer, and forget it once it completes
auto Bulk::abandon(Op& op) -> void {
    op.abandoned = true;
    cancel(op);
    if(op.done) {
        drop(op);
    }
}

auto Bulk::drop(Op& op) -> void {
    ops.remove_if([&](const Op& o) { return &o == &op; });
}

auto Bulk::pump() -> coop::Async<void> {
    while(ctx != 0) {
        const auto w = co_await coop::wait_for_file(efd.as_handle(), true, false);
        if(ctx == 0) {
            break;
        }
        auto count = uint64_t(0);
        if(::read(efd.as_handle(), &count, sizeof(count)) != sizeof(count)) {
            if(w.error) {
                break;
            }
            continue;
        }
        auto evs  = std::array<io_event, 16>();
        auto zero = timespec{};
        while(true) {
            const auto n = io_getevents(ctx, 0, long(evs.size()), evs.data(), &zero);
            if(n <= 0) {
                break;
            }
            for(auto i = 0; i < n; i += 1) {
                auto& op = *reinterpret_cast<Op*>(uintptr_t(evs[size_t(i)].data));
                if(op.done) {
                    continue;
                }
                op.done = true;
                op.res  = long(evs[size_t(i)].res);
                if(!op.abandoned) {
                    op.ev.notify();
                }
            }
        }
        ops.remove_if([](const Op& o) { return o.done && o.abandoned; });
    }
}

auto Bulk::read(const size_t max, long* const err)
    -> coop::Async<std::optional<ftavn::Bytes>> {
    auto& op = ops.emplace_back();
    op.buf.resize(max);
    if(!submit(op, out_ep.as_handle(), false)) {
        *err = op.res;
        drop(op);
        co_return std::nullopt;
    }
    // if this task is cancelled (link reset), leave the op to the pump
    struct Guard {
        Bulk* bulk;
        Op*   op;
        bool  waiting = true;
        ~Guard() {
            if(waiting) {
                bulk->abandon(*op);
            }
        }
    } guard{this, &op};
    co_await op.ev;
    guard.waiting  = false;
    const auto res = op.res;
    auto       buf = std::move(op.buf);
    drop(op);
    if(res < 0) {
        *err = res;
        co_return std::nullopt;
    }
    buf.resize(size_t(res));
    co_return buf;
}

auto Bulk::write(const ftavn::BytesRef           data,
                 const std::chrono::milliseconds timeout, long* const err)
    -> coop::Async<bool> {
    auto& op = ops.emplace_back();
    op.buf.assign(data.begin(), data.end());
    if(!submit(op, in_ep.as_handle(), true)) {
        *err = op.res;
        drop(op);
        co_return false;
    }
    struct Guard {
        Bulk* bulk;
        Op*   op;
        bool  waiting = true;
        ~Guard() {
            if(waiting) {
                bulk->abandon(*op);
            }
        }
    } guard{this, &op};
    if(!co_await co::wait(op.ev, timeout)) {
        *err = -ETIMEDOUT;
        co_return false; // the guard cancels it
    }
    guard.waiting  = false;
    const auto res = op.res;
    drop(op);
    if(res != long(data.size())) {
        *err = res < 0 ? res : -EIO;
        co_return false;
    }
    co_return true;
}
} // namespace functionfs
