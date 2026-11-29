// the USB side: gadget lifecycle, AOA on ep0, re-enumeration, the bulk pair
#include <cerrno>
#include <cstring>

#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/timer.hpp>

#include "co.hpp"
#include "daemon.hpp"
#include "gadget.hpp"
#include "log.hpp"

namespace {
constexpr auto aoa_protocol = 2;
constexpr auto aoa_str      = std::array{"manufacturer", "model", "description",
                                         "version", "uri", "serial"};
// back-to-back hellos that make a wedged HU reset itself (it stopped reading
// after 27 and 63 frames in the tests)
constexpr auto hello_burst = 64;
// a live HU starts AOA about 1 s after we re-bind as a phone. later than this,
// it was off or booting: its first link stops like after a boot (spec §1.2)
constexpr auto own_reset_window = std::chrono::seconds(5);
} // namespace

auto link_name(const LinkState s) -> const char* {
    switch(s) {
    case LinkState::Down:
        return "down";
    case LinkState::Accessory:
        return "accessory";
    case LinkState::Hello:
        return "hello";
    case LinkState::Up:
        return "up";
    }
    return "?";
}

auto Daemon::set_link(const LinkState s, const std::string& why) -> void {
    if(s == link) {
        return;
    }
    LOG_INFO(logger, "link {} -> {} ({})", link_name(link), link_name(s), why);
    rec_event(std::format("link {}: {}", link_name(s), why));
    link = s;
    broadcast_link();
}

auto Daemon::usb_init() -> bool {
    if(opts.udc.empty()) {
        opts.udc = gadget::first_udc();
    }
    ensure(!opts.udc.empty(),
           "no UDC in /sys/class/udc (dwc2 overlay / dummy_hcd loaded?)");
    gadget::unbind();
    ensure(gadget::setup(opts.speed));
    ensure(ep0.open(gadget::ffs_mount),
           "is another session (proto/session.py) running?");
    ensure(gadget::bind(opts.udc));
    LOG_INFO(logger, "bound to {} as {:04x}:{:04x} ({}), waiting for the HU",
             opts.udc, gadget::phase1_vid, gadget::phase1_pid, opts.speed);
    return true;
}

auto Daemon::ep0_task() -> coop::Async<void> {
    while(true) {
        const auto w =
            co_await coop::wait_for_file(ep0.fd.as_handle(), true, false);
        if(w.error && !w.read) {
            LOG_ERROR(logger, "ep0 poll error");
            co_await coop::sleep(std::chrono::seconds(1));
            continue;
        }
        for(const auto& e : ep0.read_events()) {
            if(e.type != functionfs::EventType::Setup) {
                LOG_INFO(logger, "gadget event {}", functionfs::event_name(e.type));
                rec_event(std::format("gadget {}", functionfs::event_name(e.type)));
            }
            switch(e.type) {
            case functionfs::EventType::Enable:
                on_enable();
                break;
            case functionfs::EventType::Disable:
            case functionfs::EventType::Unbind:
                on_disable();
                break;
            case functionfs::EventType::Setup:
                handle_setup(e.setup);
                break;
            default:
                break;
            }
        }
    }
}

auto Daemon::handle_setup(const usb_ctrlrequest& s) -> void {
    const auto in     = (s.bRequestType & USB_DIR_IN) != 0;
    const auto vendor = (s.bRequestType & USB_TYPE_MASK) == USB_TYPE_VENDOR;
    const auto len    = size_t(le16toh(s.wLength));
    const auto index  = size_t(le16toh(s.wIndex));
    if(vendor && s.bRequest == 51 && in) { // GET_PROTOCOL
        const auto v = std::array<uint8_t, 2>{aoa_protocol, 0};
        ep0.reply(ftavn::BytesRef(v).first(std::min(len, v.size())));
        LOG_INFO(logger, "AOA GET_PROTOCOL -> {}", aoa_protocol);
        aoa_strings.clear();
    } else if(vendor && s.bRequest == 52 && !in) { // SEND_STRING
        const auto data  = ep0.receive(len).value_or(ftavn::Bytes());
        const auto end   = std::ranges::find(data, uint8_t(0));
        const auto key   = index < aoa_str.size() ? std::string(aoa_str[index])
                                                  : std::to_string(index);
        aoa_strings[key] = std::string(data.begin(), end);
        LOG_INFO(logger, "AOA SEND_STRING {} = {}", key, aoa_strings[key]);
    } else if(vendor && s.bRequest == 53 && !in) { // START
        ep0.receive(0);
        auto all = std::string();
        for(const auto& [k, v] : aoa_strings) {
            all += std::format("{}={} ", k, v);
        }
        LOG_INFO(logger, "AOA START ({}) -> re-enumerating as accessory", all);
        rec_event(std::format("AOA START {}", all));
        // is the coming link one we started (spec §1.2)?
        const auto now   = Clock::now();
        const auto reset = next_link == NextLink::Reset;
        const auto ours  = reset && now - reset_at < own_reset_window;
        link_origin      = ours ? ""
                           : reset
                               ? std::format("the HU started AOA {:.1f} s after our reset (it was off or booting)",
                                             std::chrono::duration<double>(now - reset_at).count())
                           : resets == 0 && link_ups == 0
                               ? "first link since ftavnd started"
                               : "the HU restarted its USB side";
        next_link        = ours ? NextLink::Ours : NextLink::Hu;
        runner->push_task(reenumerate(true, "AOA START"));
    } else {
        LOG_WARN(logger,
                 "unhandled setup type={:#x} req={} value={:#x} index={} len={} -> "
                 "stall",
                 s.bRequestType, s.bRequest, le16toh(s.wValue), index, len);
        ep0.stall(in);
    }
}

auto Daemon::reenumerate(const bool as_accessory, const char* const why)
    -> coop::Async<void> {
    if(as_accessory) {
        co_await coop::sleep(std::chrono::milliseconds(50)); // let the status stage of START complete
    }
    stop_link();
    gadget::unbind(); // completes what is still queued on the bulk pair
    bulk.close();
    rec_close();
    gadget::set_ids(as_accessory ? gadget::accessory_vid : gadget::phase1_vid,
                    as_accessory ? gadget::accessory_pid : gadget::phase1_pid);
    accessory = as_accessory;
    if(!as_accessory) {
        resets += 1;
    }
    set_link(as_accessory ? LinkState::Accessory : LinkState::Down, why);
    disabled_at = Clock::now();
    co_await coop::sleep(std::chrono::milliseconds(200));
    if(!gadget::bind(opts.udc)) {
        LOG_ERROR(logger, "re-bind to {} failed", opts.udc);
    }
    if(!as_accessory) {
        next_link = NextLink::Reset;
        reset_at  = Clock::now();
    }
    reset_pending = false;
}

auto Daemon::request_reset(const char* const why) -> void {
    if(reset_pending || opts.no_usb) {
        return;
    }
    reset_pending = true;
    LOG_WARN(logger, "resetting the link: {}", why);
    runner->push_task(reenumerate(false, why));
}

auto Daemon::rcn_quiet() -> coop::Async<void> {
    // the HU keeps its RCN subscription across our links (ftavnd restarted with
    // the HU on): going away while it sends one wedges it (2 of 16, 2026-11-28).
    // leave right after an RCN and its ACK, in the ~95 ms gap to the next one.
    // no RCN within a period: it is not streaming (it just booted)
    const auto mark  = Clock::now();
    const auto until = mark + std::chrono::milliseconds(120);
    while(last_rcn < mark && Clock::now() < until && bulk.is_open()) {
        co_await coop::sleep(std::chrono::milliseconds(1));
    }
    if(last_rcn < mark) {
        co_return;
    }
    while(!txq.empty() && bulk.is_open()) {
        co_await coop::sleep(std::chrono::milliseconds(1));
    }
    co_await coop::sleep(std::chrono::milliseconds(3)); // the ACK's write completes
    rec_event("leaving after an RCN");
}

auto Daemon::stop_link() -> void {
    co::cancel(link_tasks);
    for(auto& h : link_io) {
        co::cancel(h);
    }
    co::cancel(phone_task);
    txq_wake = nullptr; // pointed into the cancelled writer
    // frames were queued for this link: what is left of a hello burst would
    // knock over the HU again on the next one
    txq.clear();
}

auto Daemon::on_enable() -> void {
    enabled_at = Clock::now();
    if(!accessory) {
        LOG_INFO(logger, "configured as a phone; waiting for AOA");
        return;
    }
    stop_link();
    bulk.close();
    // only the first enabled period after AOA START: a later one comes from the
    // HU resetting the bus by itself (after a hello burst, for one)
    link_ours = next_link == NextLink::Ours;
    if(!link_ours && link_origin.empty()) {
        link_origin = "the HU reset the bus";
    }
    if(link_ours) {
        next_link = NextLink::Hu;
    }
    runner->push_task(bulk_session(), &link_tasks);
}

auto Daemon::on_disable() -> void {
    disabled_at = Clock::now();
    stop_link();
    bulk.close();
    if(link == LinkState::Hello || link == LinkState::Up) {
        set_link(accessory ? LinkState::Accessory : LinkState::Down,
                 "disabled by the host");
    }
}

auto Daemon::bulk_session() -> coop::Async<void> {
    if(!bulk.open(gadget::ffs_mount)) {
        co_return;
    }
    const auto speed = gadget::current_speed(opts.udc);
    mps              = speed == "high-speed" || speed == "super-speed" ? 512 : 64;
    LOG_INFO(logger, "bulk open ({}, ZLP after multiples of {})", speed, mps);
    rec_open();
    rec_event(std::format("bulk open {}", speed));
    // independent tasks: coop never resumes a task that has children
    runner->push_task(bulk.pump(), &link_io[0]);
    runner->push_task(reader_task(), &link_io[1]);
    runner->push_task(writer_task(), &link_io[2]);

    // hello until the HU answers (UNK 201 "ZZZ"); a wedged HU never does (spec
    // §1.2). a burst of hellos overruns a wedged HU's reader: it then resets the
    // bus and restarts AOA itself, and answers on the new link
    hello_at = Clock::now();
    set_link(LinkState::Hello, "bulk open");
    auto burst_sent = false;
    // re-enumerate the HU's first link before it stops, once: if the link after
    // that stops too, the watchdog finds it (no loop of re-enumerations)
    const auto discard = !link_ours && !last_discarded && !opts.no_usb && !opts.keep_first_link;
    // the HU answers the hello in 1-2 ms. right after it boots, its first link
    // may never answer and stop reading: the hello's write times out after 5 s
    // (2 of 3 IG cycles, 2026-11-28). a link to discard is not waited for
    const auto hello_given_up = [&] {
        return discard && link == LinkState::Hello && Clock::now() - hello_at > std::chrono::milliseconds(300);
    };
    while(link == LinkState::Hello && !hello_given_up()) {
        if(Clock::now() - hello_at > std::chrono::seconds(30)) {
            request_reset("no reply to the hello for 30 s");
            co_return;
        }
        if(!burst_sent && Clock::now() - hello_at > std::chrono::seconds(4)) {
            burst_sent = true;
            LOG_WARN(logger, "no reply to the hello for 4 s, the HU may be wedged: "
                             "sending a burst of {} hellos",
                     hello_burst);
            rec_event("hello burst");
            // the HU resets itself on the burst; its next link stops like any
            // link it starts (spec §1.2): discard that one too
            last_discarded = false;
            for(auto i = 0; i < hello_burst; i += 1) {
                send_frame(ftavn::hello_frame(), "hello burst");
            }
        }
        send_frame(ftavn::hello_frame(), "hello");
        for(auto i = 0; i < 300 && link == LinkState::Hello && !hello_given_up(); i += 1) {
            co_await coop::sleep(std::chrono::milliseconds(10));
        }
    }
    const auto answered = link == LinkState::Up;
    if(!answered && !hello_given_up()) {
        co_return;
    }
    if(discard) {
        last_discarded = true;
        first_resets += 1;
        sent_subs.clear(); // nothing asked on this link: no watchdog probe on it
        const auto why = answered ? link_origin : link_origin + " (no reply to the hello in 300 ms)";
        LOG_INFO(logger, "re-enumerating at once, without using the link: {}", why);
        rec_event(std::format("re-enumerating unused: {}", why));
        if(answered) {
            co_await rcn_quiet();
        }
        if(!reset_pending) {
            reset_pending = true;
            runner->push_task(reenumerate(false, "the HU's first link"));
        }
        co_return;
    }
    last_discarded = false;
    link_origin.clear();
    co_await on_link_up();
}

auto Daemon::reader_task() -> coop::Async<void> {
    auto dec       = ftavn::FrameDecoder();
    auto err_since = std::optional<Clock::time_point>();
    while(bulk.is_open()) {
        auto       err  = 0l;
        const auto data = co_await bulk.read(65536, &err);
        if(!data) {
            if(!err_since) {
                err_since = Clock::now();
                LOG_WARN(logger, "bulk read: {}", strerror(int(-err)));
                rec_event(std::format("bulk read error: {}", strerror(int(-err))));
            } else if(Clock::now() - *err_since > std::chrono::seconds(5)) {
                request_reset("bulk reads failing");
                co_return;
            }
            co_await coop::sleep(std::chrono::milliseconds(200));
            continue;
        }
        err_since.reset();
        dec.feed(*data);
        while(true) {
            auto r = dec.next();
            if(std::holds_alternative<ftavn::FrameDecoder::NeedMore>(r)) {
                break;
            }
            if(auto* const e = std::get_if<ftavn::DecodeError>(&r)) {
                LOG_WARN(logger, "rx: {} ({} bytes dropped)", e->message,
                         e->dropped.size());
                rec_rx_error(e->message, e->dropped);
                break;
            }
            auto& d = std::get<ftavn::FrameDecoder::Decoded>(r);
            on_frame(std::move(d.frame), d.raw);
        }
    }
}

auto Daemon::writer_task() -> coop::Async<void> {
    while(bulk.is_open()) {
        if(txq.empty()) {
            auto wake = coop::SingleEvent();
            txq_wake  = &wake;
            co_await wake;
            txq_wake = nullptr;
            continue;
        }
        const auto frame = std::move(txq.front().first);
        const auto note  = std::move(txq.front().second);
        txq.pop_front();
        auto err = 0l;
        auto ok  = co_await bulk.write(frame, std::chrono::seconds(2), &err);
        // the HU needs a short packet to end a transfer (spec §1.3)
        if(ok && frame.size() % mps == 0) {
            ok = co_await bulk.write({}, std::chrono::seconds(2), &err);
        }
        if(!ok) {
            LOG_WARN(logger, "bulk write ({}): {}", note, strerror(int(-err)));
            rec_event(
                std::format("bulk write error ({}): {}", note, strerror(int(-err))));
            txq.clear();
            if(err == -ETIMEDOUT) {
                request_reset("the HU stopped reading"); // HU off, or the link is gone
                co_return;
            }
            co_await coop::sleep(std::chrono::milliseconds(200));
            continue;
        }
        tx_frames += 1;
        rec_tx(frame, note);
    }
}
