// the FTAvn session: requests and their ACKs, auto-ACK, default replies, the
// app handshake (phone mode), vehicle-data subscriptions and the watchdog
#include <chrono>
#include <fstream>

#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/timer.hpp>

#include "../protocol/messages.hpp"
#include "../util/cleaner.hpp"
#include "co.hpp"
#include "daemon.hpp"
#include "log.hpp"

using namespace std::chrono_literals;

// the system clock is plausible: not before 2026-01-01 (this code was written then)
auto clock_valid() -> bool {
    return std::chrono::system_clock::now() >=
           std::chrono::sys_days(std::chrono::year(2026) / 1 / 1);
}

auto read_bytes(const std::string& path) -> ftavn::Bytes {
    auto in = std::ifstream(path, std::ios::binary);
    return ftavn::Bytes(std::istreambuf_iterator<char>(in), {});
}

auto is_sub_type(const std::string_view t) -> bool {
    return std::ranges::find(sub_types, t) != sub_types.end();
}

auto mode_name(const Mode m) -> const char* {
    return m == Mode::Phone ? "phone" : "vehicle";
}

auto result_name(const Result::Kind k) -> const char* {
    switch(k) {
    case Result::Kind::Ack:
        return "ACK";
    case Result::Kind::Nack:
        return "NACK";
    case Result::Kind::Unk:
        return "UNK";
    case Result::Kind::Timeout:
        return "timeout";
    case Result::Kind::Error:
        return "error";
    case Result::Kind::Sent:
        return "sent";
    }
    return "?";
}

auto Daemon::now_s() const -> double {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

auto Daemon::send_frame(ftavn::Bytes frame, std::string note) -> void {
    if(!bulk.is_open()) {
        LOG_DEBUG(logger, "link down, not sent: {}", note);
        return;
    }
    if(frame.size() > ftavn::max_frame) { // the HU desyncs on these (spec §2.4)
        LOG_ERROR(logger, "refusing a {} B frame ({})", frame.size(), note);
        return;
    }
    if(note != "req IMG" && !clients.empty()) {
        if(auto d = ftavn::decode_frame(frame);
           std::holds_alternative<ftavn::Frame>(d)) {
            broadcast_frame("tx", std::get<ftavn::Frame>(d));
        }
    }
    txq.emplace_back(std::move(frame), std::move(note));
    if(txq_wake != nullptr) {
        txq_wake->notify();
    }
}

auto Daemon::alloc_id() -> uint8_t {
    next_id = uint8_t(next_id + 1);
    return next_id;
}

auto Daemon::rcn_gap(const size_t size) -> coop::Async<void> {
    // from the first RCN: the HU streams them right after the hello when it
    // kept a subscription from the previous link (spec §1.2)
    if(rcn_times.empty() || Clock::now() - rcn_times.back() > 1s) {
        co_return; // no RCN stream to cross
    }
    const auto n      = rcn_times.size();
    const auto period = n < 2 ? Clock::duration(100ms) : (rcn_times.back() - rcn_times.front()) / int(n - 1);
    // the frame on the wire (full-speed ~1 B/us) and the HU's ACK (2-10 ms) must end before the next RCN
    const auto busy = std::chrono::microseconds(mps == 64 ? size : size / 8) + 20ms;
    const auto rcn  = last_rcn;
    if(Clock::now() - rcn + busy < period) {
        co_return;
    }
    // wait for the next RCN; its auto-ACK is queued before this request. a frame
    // longer than the gap goes right after an RCN too (the best there is)
    const auto until = Clock::now() + period + 50ms;
    while(last_rcn == rcn && Clock::now() < until && bulk.is_open()) {
        co_await coop::sleep(1ms);
    }
}

auto Daemon::request(std::string cmd, ftavn::Bytes payload, const uint8_t dseq,
                     const int retries, const bool wait, const Clock::duration timeout)
    -> coop::Async<Result> {
    auto res = Result();
    if(link != LinkState::Up && link != LinkState::Hello) {
        res.message = std::format("link {}", link_name(link));
        co_return res;
    }
    const auto id    = alloc_id();
    const auto frame = ftavn::encode_frame(
        {.id = id, .cmd = cmd, .dseq = dseq, .payload = std::move(payload)});
    auto w           = Waiter();
    waiters[id]      = &w;
    const auto guard = Cleaner{[&] {
        if(const auto it = waiters.find(id); it != waiters.end() && it->second == &w) {
            waiters.erase(it);
        }
    }};
    const auto t0    = Clock::now();
    for(auto attempt = 0; attempt <= retries; attempt += 1) {
        co_await rcn_gap(frame.size());
        if(!bulk.is_open()) {
            res.kind    = Result::Kind::Error;
            res.message = "link down";
            break;
        }
        res.attempts = attempt + 1;
        send_frame(frame, std::format("req {}", cmd));
        if(!wait) {
            res.kind = Result::Kind::Sent;
            break;
        }
        w.ev = coop::SingleEvent();
        // a stopped link (spec §1.2) reads the first request and never ACKs it.
        // the HU ACKs in 0.5-2.2 ms (161 of 161, 2026-11-28): don't wait 1 s
        const auto first = !link_verified && link == LinkState::Up;
        if(!(co_await co::wait(w.ev, first ? 300ms : timeout)) || !w.got) {
            res.kind = Result::Kind::Timeout;
            if(first && link == LinkState::Up && !opts.no_usb) {
                rec_event(std::format("no ACK for the first request ({}) in 300 ms", cmd));
                request_reset("the HU did not ACK the first request on the link");
                break;
            }
            continue;
        }
        link_verified = true;
        const auto& f = w.reply;
        switch(f.kind) {
        case ftavn::Kind::Ack:
            res.kind  = Result::Kind::Ack;
            res.value = f.reply_value();
            break;
        case ftavn::Kind::Nack:
            res.kind  = Result::Kind::Nack;
            res.value = f.seq;
            break;
        default:
            res.kind    = Result::Kind::Unk;
            res.value   = f.reply_value();
            res.unk_cmd = f.unk_cmd();
            break;
        }
        break; // NACK / UNK are not retried (APK)
    }
    res.ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    co_return res;
}

auto Daemon::request_fragmented(std::string cmd, ftavn::Bytes logical,
                                const size_t header_size,
                                const size_t max_frame, const int retries)
    -> coop::Async<Result> {
    while(frag_busy) { // the HU checks the dseq order strictly: never interleave
                       // two sequences
        co_await coop::sleep(5ms);
    }
    frag_busy        = true;
    const auto guard = Cleaner{[this] { frag_busy = false; }};
    const auto t0    = Clock::now();
    const auto frags = ftavn::fragment(logical, header_size,
                                       std::min(max_frame, ftavn::max_frame));
    auto       res   = Result();
    if(frags.empty()) {
        res.message = "too many fragments (more than 256)";
        co_return res;
    }
    auto acked = 0;
    for(const auto& f : frags) {
        res = co_await request(cmd, f.payload, f.dseq, retries);
        if(res.kind != Result::Kind::Ack) {
            break;
        }
        acked += 1;
    }
    res.fragments = acked;
    res.ms        = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    co_return res;
}

auto Daemon::on_frame(ftavn::Frame f, const ftavn::Bytes& raw) -> void {
    rx_frames += 1;
    last_rx = Clock::now();
    rec_rx(f, raw);
    broadcast_frame("rx", f);
    if(f.kind != ftavn::Kind::Data) {
        if(link == LinkState::Hello &&
           f.id == 0xff) { // UNK(201, "ZZZ"): the HU answered the hello
            link_ups += 1;
            set_link(LinkState::Up, "hello answered");
            return;
        }
        if(const auto it = waiters.find(f.id); it != waiters.end()) {
            it->second->got   = true;
            it->second->reply = std::move(f);
            it->second->ev.notify();
        }
        return;
    }
    // CTR (the HU asks for the time, when its app mode starts): refused while the
    // system clock is not set (the Zero 2W has no RTC: it starts at 1970)
    if(f.cmd == "CTR" && !clock_valid()) {
        LOG_WARN(logger, "CTR: the system clock is not set, refused");
        send_frame(ftavn::nack_frame(f.id, ftavn::NackCause::Rejected),
                   "NACK CTR (no clock)");
        return;
    }
    // every other D frame from the HU is ACKed; the value matters for CSN (1 =
    // phone app running)
    const auto ack = opts.ack_values.find(f.cmd);
    send_frame(ftavn::ack_frame(
                   f.id, uint8_t(ack != opts.ack_values.end() ? ack->second : 0)),
               std::format("auto-ACK {}", f.cmd));
    if(f.cmd == "RCN") {
        last_rcn = last_rx;
        rec_rcn(f);
        rcn_times.push_back(last_rx);
        while(rcn_times.size() > 64) {
            rcn_times.pop_front();
        }
    } else if(f.cmd == "CTR") {
        runner->push_task(send_ctn());
    } else if(f.cmd == "IMR") {
        got_imr = true;
        if(mode == Mode::Phone) {
            runner->push_task(send_default_image());
        }
    }
}

auto Daemon::send_ctn() -> coop::Async<void> {
    auto ctn = ftavn::Ctn();
    try {
        ctn.time =
            std::format("{:%Y%m%d%H%M%S}",
                        std::chrono::zoned_time(
                            opts.tz, std::chrono::floor<std::chrono::seconds>(
                                         std::chrono::system_clock::now())));
    } catch(const std::exception& e) {
        LOG_WARN(logger, "time zone {}: {}", opts.tz, e.what());
        ctn.time =
            std::format("{:%Y%m%d%H%M%S}", std::chrono::floor<std::chrono::seconds>(
                                               std::chrono::system_clock::now()));
    }
    const auto r = co_await request("CTN", ftavn::encode_message(ctn));
    LOG_INFO(logger, "CTR -> CTN {}: {}", ctn.time, result_name(r.kind));
}

auto Daemon::send_default_image() -> coop::Async<void> {
    for(const auto& c : clients) {
        if(c.claims_image) {
            co_return; // a client draws the screen
        }
    }
    if(opts.image_file.empty()) {
        LOG_INFO(logger, "IMR: no --image and no client claimed the screen");
        co_return;
    }
    auto data = read_bytes(opts.image_file);
    if(data.empty()) {
        LOG_WARN(logger, "IMR: cannot read {}", opts.image_file);
        co_return;
    }
    const auto r = co_await request_fragmented(
        "IMG", ftavn::encode_message(ftavn::Img{.data = std::move(data)}),
        ftavn::Img::header_size, ftavn::max_frame);
    LOG_INFO(logger, "IMR -> IMG {}: {} ({} fragments)", opts.image_file,
             result_name(r.kind), r.fragments);
}

auto Daemon::phone_handshake() -> coop::Async<void> {
    // proto/hu_start.sh: PDI, PSN(start), CDR; then PSN(resume) if the HU did not
    // ask for an image
    got_imr = false;
    auto r  = co_await request("PDI", ftavn::encode_message(ftavn::Pdi()));
    LOG_INFO(logger, "phone: PDI {}", result_name(r.kind));
    r = co_await request("PSN", ftavn::encode_message(ftavn::Psn{.state = 0}));
    LOG_INFO(logger, "phone: PSN(0) {} {}", result_name(r.kind), r.value);
    r = co_await request("CDR", {});
    LOG_INFO(logger, "phone: CDR {}", result_name(r.kind));
    co_await coop::sleep(3s);
    if(!got_imr && link == LinkState::Up && mode == Mode::Phone) {
        r = co_await request("PSN", ftavn::encode_message(ftavn::Psn{.state = 2}));
        LOG_INFO(logger, "phone: no IMR yet, PSN(2) {}", result_name(r.kind));
    }
}

auto Daemon::on_link_up() -> coop::Async<void> {
    sent_subs.clear();
    link_verified = false;
    last_rcn      = Clock::now();
    last_resub    = Clock::now();
    up_at         = Clock::now();
    if(mode == Mode::Phone) {
        co_await phone_handshake();
    }
    co_await apply_subs(true);
}

// the startup subscriptions plus every client's, the shortest interval per type
auto Daemon::wanted_subs() const -> std::map<std::string, int> {
    auto       want = std::map<std::string, int>();
    const auto add  = [&](const std::string& t, const int ms) {
        const auto it = want.find(t);
        if(it == want.end() || ms < it->second) {
            want[t] = ms;
        }
    };
    for(const auto& s : opts.subscribe) {
        const auto colon = s.find(':');
        add(s.substr(0, colon),
            colon == std::string::npos ? 100 : std::stoi(s.substr(colon + 1)));
    }
    for(const auto& c : clients) {
        for(const auto& [t, ms] : c.subs) {
            add(t, ms);
        }
    }
    return want;
}

auto Daemon::apply_subs(const bool force) -> coop::Async<void> {
    if(subs_busy) {
        subs_again = true;
        co_return;
    }
    // also when this task is cancelled mid-request (a link reset cancels
    // on_link_up): a flag left set would block every later subscription
    const auto guard = Cleaner{[this] { subs_busy = false; }};
    subs_busy        = true;
    do {
        subs_again      = false;
        const auto want = wanted_subs();
        for(const auto name : sub_types) {
            const auto t  = std::string(name);
            const auto w  = want.find(t);
            const auto s  = sent_subs.find(t);
            const auto on = w != want.end();
            if(!force && (on ? s != sent_subs.end() && s->second == w->second
                             : s == sent_subs.end())) {
                continue; // unchanged
            }
            if(!on && s == sent_subs.end()) {
                continue; // never asked for
            }
            auto r = Result();
            if(t == "CSI") {
                const auto c =
                    on ? ftavn::Csr{.mode       = 2,
                                    .multiplier = 1,
                                    .interval   = std::max(1, w->second / 100)}
                       : ftavn::Csr{.mode = 0, .multiplier = 0, .interval = 0};
                r = co_await request("CSR", ftavn::encode_message(c));
            } else {
                const auto c = ftavn::Cnr{.mode     = on ? 2 : 0,
                                          .interval = on ? w->second : 0,
                                          .type     = ftavn::cnr_type(t)};
                r            = co_await request("CNR", ftavn::encode_message(c));
            }
            LOG_INFO(logger, "subscribe {} {}: {}", t,
                     on ? std::format("every {} ms", w->second) : "off",
                     result_name(r.kind));
            if(on) {
                sent_subs[t] = w->second;
            } else {
                sent_subs.erase(t);
            }
        }
    } while(subs_again && link == LinkState::Up);
}

auto Daemon::subs_changed() -> void {
    if(link == LinkState::Up) {
        runner->push_task(apply_subs(false));
    }
}

auto Daemon::rcn_hz() const -> double {
    const auto now = Clock::now();
    auto       n   = 0;
    for(const auto t : rcn_times) {
        n += now - t <= 2s;
    }
    return n / 2.0;
}

namespace {
// how long a new link is watched closely: a link that is up while the HU
// (re)starts its accessory side dies; it stops sending and reading (spec §1.2)
constexpr auto link_check_time = 10s;

enum class Probe {
    Rcn,   // RCN stopped: re-subscribe if the HU answers
    Early, // RCN stopped on a new link: dead, or a client sent CON
    Idle,  // nothing received for 5 s
};

auto probe_task(Daemon* const d, bool* const busy, const Probe why)
    -> coop::Async<void> {
    // CON: a request the HU always ACKs (spec §3). it also cancels the CNR
    // subscriptions, so subscribe again after it. only sent while the HU is
    // silent: a request crossing a frame of the HU loses its ACK
    const auto early = why == Probe::Early;
    const auto r     = co_await d->request("CON", {}, ftavn::dseq_single, early ? 0 : 3, true, early ? 300ms : 1s);
    if(d->link == LinkState::Up) {
        if(r.kind == Result::Kind::Timeout) {
            d->request_reset(early ? "the HU went silent after the link-up" : "the HU does not answer CON");
        } else if(!d->sent_subs.empty()) {
            if(why == Probe::Rcn) {
                LOG_WARN(logger, "no RCN for 3 s, the HU answers: subscribing again");
                d->rec_event("RCN stalled: re-subscribing");
            }
            co_await d->apply_subs(true);
        }
    }
    *busy = false;
}
} // namespace

// keeps the link alive: re-subscribes when RCN stops, resets the USB link when
// the HU is gone
auto Daemon::watchdog_task() -> coop::Async<void> {
    auto probing = false;
    while(true) {
        co_await coop::sleep(100ms);
        const auto now = Clock::now();
        if(opts.no_usb) {
            continue;
        }
        switch(link) {
        case LinkState::Down:
            break; // the HU is off or booting; it starts AOA by itself
        case LinkState::Accessory:
            if(now - disabled_at > 10s && now - enabled_at > 10s) {
                request_reset("not configured as an accessory for 10 s");
            }
            break;
        case LinkState::Hello:
            break; // bulk_session retries the hello
        case LinkState::Up: {
            if(probing) {
                break;
            }
            const auto rcn = sent_subs.find("RCN");
            // RCN comes every interval (100 ms: at most 116 ms apart in 41 min)
            if(rcn != sent_subs.end() && link_verified && now - up_at < link_check_time &&
               now - last_rx > std::chrono::milliseconds(rcn->second * 2 + 100)) {
                probing = true;
                runner->push_task(probe_task(this, &probing, Probe::Early));
            } else if(rcn != sent_subs.end() && now - last_rcn > 3s && now - last_resub > 5s) {
                probing    = true;
                last_resub = now;
                runner->push_task(probe_task(this, &probing, Probe::Rcn));
            } else if(now - last_rx > 5s) {
                probing = true;
                runner->push_task(probe_task(this, &probing, Probe::Idle));
            }
        } break;
        }
    }
}
