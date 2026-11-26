// hu-sim: plays the S660 head unit (USB host) against ftavnd over dummy_hcd,
// for loopback tests.
//   AOA 51/52/53 -> the accessory -> answers the hello with UNK(201, "ZZZ")
//   (the HU's quirk) -> ACKs every request (PSN with 1) -> CNR/CSR/ODR
//   subscriptions -> RCN/VNN/VSN/ODN/CSI streams, RCN from a recorded drive
//   log; the smartphone-mode handshake (ADR, CSN, CDI, IMR, CTR) after PSN;
//   reassembles IMG; checks that the phone ACKs every HU frame (CSN with 1).
//   CON clears the CNR subscriptions (spec §3). --stall-link SEC: the first link
//   after a boot (start-up, --off-for) stops SEC s after the hello: it sends
//   nothing more, reads one request, does not ACK it and reads no more (spec
//   §1.2), until the phone re-enumerates. A request that arrives while an RCN
//   waits for the phone's ACK, or within 3 ms before the next RCN, is handled but
//   never ACKed (spec §2.4).
// usage: doas hu-sim [--rcn-log FILE [--rcn-from N]] [--duration SEC] [--off-at
// SEC --off-for SEC] [--drop-rcn-at SEC] [--stall-link SEC] [--quiet]
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <print>
#include <string>
#include <thread>
#include <vector>

#include <libusb-1.0/libusb.h>
#include <nlohmann/json.hpp>

#include "../src/protocol/frame.hpp"
#include "../src/protocol/messages.hpp"

using namespace ftavn;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
struct Args {
    std::string rcn_log;
    double      duration = 0; // 0 = forever
    double      off_at   = -1;
    double      off_for  = 15;
    size_t      rcn_from = 0; // start at this RCN sample of --rcn-log
    double      drop_rcn =
        -1;                 // forget the RCN subscription at this time (as the HU sometimes does)
    double stall_link = -1; // the first link after a boot stops this long after the hello
    bool   quiet      = false;
};

auto args = Args();
auto t0   = Clock::now();

auto now_s() -> double {
    return std::chrono::duration<double>(Clock::now() - t0).count();
}

template <class... A>
auto say(std::format_string<A...> f, A&&... a) -> void {
    std::println("[hu {:7.3f}] {}", now_s(),
                 std::format(f, std::forward<A>(a)...));
    std::fflush(stdout);
}

// RCN payloads from a session log (JSONL), or synthetic ones
auto load_rcn(const std::string& path) -> std::vector<Bytes> {
    auto out  = std::vector<Bytes>();
    auto in   = std::ifstream(path);
    auto line = std::string();
    while(std::getline(in, line)) {
        const auto j = nlohmann::json::parse(line, nullptr, false);
        if(j.is_object() && j.value("cmd", "") == "RCN" &&
           j.value("dir", "") == "RX") {
            if(auto p = from_hex(j.value("payload", ""));
               p && p->size() == rcn_size) {
                out.push_back(std::move(*p));
            }
        }
    }
    return out;
}

auto synthetic_rcn(const int n) -> Bytes {
    auto r                 = Rcn();
    r.time_stamp           = std::format("{:015}", n * 100);
    r.engine_speed         = 900 + (n * 37) % 5000;
    r.speed                = (n / 5) % 120;
    r.speed_meter          = *r.speed * 1.06;
    r.boost_pressure       = 300.0 + (n * 13) % 500;
    r.atmospheric_pressure = 770.705;
    r.accel_pedal_position = (n * 3) % 100;
    r.b_voltage            = 14.1;
    r.binary_information   = (n / 50) % 2 ? 0x20 : 0;
    return encode_rcn(r);
}

struct Stream {
    bool              on       = false;
    int               interval = 100; // ms
    Clock::time_point next;
};

struct Hu {
    libusb_context*               ctx   = nullptr;
    libusb_device_handle*         dev   = nullptr;
    uint8_t                       ep_in = 0, ep_out = 0;
    std::mutex                    wlock;
    std::atomic<bool>             alive   = false; // accessory open, answering
    uint8_t                       next_id = 0x80;  // the HU's own counter (continues across sessions)
    std::map<std::string, Stream> streams;         // RCN VNN VSN ODN CSI
    std::vector<Bytes>            rcn;
    size_t                        rcn_next = 0;
    std::map<uint8_t, std::string>
                pending; // our D frames waiting for the phone's ACK
    Reassembler img{.header_size = Img::header_size};
    // stats
    std::map<std::string, int>     rx_cmds, tx_cmds;
    int                            acks_from_phone = 0, missing_acks = 0, bad_csn_ack = 0, images = 0,
                                   hello = 0, nacks_sent = 0, crossed = 0;
    uint8_t                        rcn_id = 0; // the last RCN sent
    Clock::time_point              rcn_at;
    bool                           no_ack      = false; // the request being handled crossed an RCN
    bool                           phone_mode  = false;
    bool                           stall_armed = false;                    // this link stalls (the first after a boot)
    std::atomic<bool>              stalled     = false;                    // stopped reading
    std::atomic<Clock::time_point> stall_at    = Clock::time_point::max(); // goes silent
    int                            stalls      = 0;

    auto write(const Bytes& f) -> bool {
        auto       lock = std::lock_guard(wlock);
        auto       done = 0;
        const auto r =
            libusb_bulk_transfer(dev, ep_out, const_cast<uint8_t*>(f.data()),
                                 int(f.size()), &done, 1000);
        if(r != 0) {
            say("write: {}", libusb_error_name(r));
            return false;
        }
        return true;
    }

    auto reply(const uint8_t id, const Kind kind, Bytes payload,
               const uint16_t seq = seq_none) -> void {
        if(no_ack) {
            return;
        }
        write(encode_frame({.id      = id,
                            .kind    = kind,
                            .seq     = seq,
                            .cmd     = kind == Kind::Nack ? "" : "ACK",
                            .payload = std::move(payload)}));
    }

    template <class M>
    auto notify(const M& m) -> void {
        notify_raw(M::cmd, encode_message(m));
    }

    auto notify_raw(const std::string& cmd, Bytes payload) -> void {
        const auto id = next_id++;
        {
            auto lock   = std::lock_guard(wlock);
            pending[id] = cmd;
            if(cmd == "RCN") {
                rcn_id = id;
                rcn_at = Clock::now();
            }
            tx_cmds[cmd] += 1;
        }
        write(encode_frame({.id = id, .cmd = cmd, .payload = std::move(payload)}));
    }

    auto handle(const Frame& f, const size_t raw_size) -> void {
        if(f.kind == Kind::Ack || f.kind == Kind::Unk || f.kind == Kind::Nack) {
            auto lock = std::lock_guard(wlock);
            if(const auto it = pending.find(f.id); it != pending.end()) {
                acks_from_phone += 1;
                const auto v = f.payload.empty() ? -1 : f.payload[0];
                if(it->second == "CSN" && v != 1) {
                    bad_csn_ack += 1;
                    say("phone ACKed CSN with {} (must be 1)", v);
                }
                pending.erase(it);
            }
            return;
        }
        rx_cmds[f.cmd] += 1;
        if(f.cmd != "ZZZ" && Clock::now() >= stall_at.load()) {
            // reads this request, never ACKs it, reads no more (spec §1.2)
            say("{}: link stalls (no ACK, no more reads)", f.cmd);
            stalled  = true;
            stall_at = Clock::time_point::max();
            stalls += 1;
            return;
        }
        {
            auto lock = std::lock_guard(wlock);
            // or the next RCN goes out before the HU's ACK (2-10 ms; in the car a
            // request 1 ms before an RCN was not ACKed, 3 ms apart was). a long-lost
            // ACK does not count: the HU gives up on it
            const auto now = Clock::now();
            const auto r   = streams.find("RCN");
            no_ack         = (pending.contains(rcn_id) && now - rcn_at < std::chrono::milliseconds(50)) ||
                             (r != streams.end() && r->second.on && r->second.next - now < std::chrono::milliseconds(3));
        }
        if(no_ack) {
            crossed += 1;
            say("{} crossed an RCN: handled, not ACKed", f.cmd);
        }
        if(raw_size > max_frame) {
            nacks_sent += 1;
            reply(f.id, Kind::Nack, {}, 2);
            return;
        }
        if(f.cmd == "ZZZ") {
            hello += 1;
            say("hello -> UNK(201, ZZZ)");
            reply(0xff, Kind::Unk, {0xc9, 'Z', 'Z', 'Z'});
            if(stall_armed) {
                stall_armed = false;
                stall_at    = Clock::now() + std::chrono::duration_cast<Clock::duration>(
                                                 std::chrono::duration<double>(args.stall_link));
            }
            return;
        }
        const auto* const t = find_message(f.cmd);
        if(t == nullptr || t->dir != Dir::Tx) {
            reply(f.id, Kind::Unk,
                  {0xc9, uint8_t(f.cmd[0]), uint8_t(f.cmd[1]), uint8_t(f.cmd[2])});
            return;
        }
        if(f.cmd == "IMG") {
            auto r = img.push(f.payload, f.dseq);
            if(!r) {
                say("IMG: {} -> NACK(4)", r.error());
                nacks_sent += 1;
                reply(f.id, Kind::Nack, {}, 4);
                return;
            }
            if(*r) {
                const auto m = decode_message<Img>(**r);
                if(!m) {
                    say("IMG: bad checksum / size");
                } else {
                    images += 1;
                    const auto jpeg =
                        m->data.size() > 2 && m->data[0] == 0xff && m->data[1] == 0xd8;
                    if(!args.quiet || images <= 3) {
                        say("IMG {}x{} {} B {}", m->w, m->h, m->data.size(),
                            jpeg ? "JPEG" : "(not a JPEG)");
                    }
                }
            }
            reply(f.id, Kind::Ack, {0, 0, 0, 0});
            return;
        }
        const auto psn =
            f.cmd == "PSN" ? decode_message<Psn>(f.payload) : std::nullopt;
        reply(f.id, Kind::Ack, {uint8_t(psn ? 1 : 0), 0, 0, 0});
        if(!args.quiet || f.cmd != "CON") {
            say("{} {}", f.cmd, t->to_json(f.payload).value_or(nullptr).dump());
        }
        if(f.cmd == "CNR") {
            const auto c    = *decode_message<Cnr>(f.payload);
            const auto name = c.type == 5   ? "RCN"
                              : c.type == 1 ? "VNN"
                              : c.type == 2 ? "VSN"
                              : c.type == 4 ? "ODN"
                                            : "";
            if(*name == 0) {
                return;
            }
            auto& s = streams[name];
            if(c.mode == 0) {
                s.on = false;
            } else if(c.mode == 2) {
                s = {true, std::max(c.type == 5 ? 100 : 125, c.interval), Clock::now()};
            } else {
                send_stream(name);
            }
        } else if(f.cmd == "CSR") {
            const auto c = *decode_message<Csr>(f.payload);
            auto&      s = streams["CSI"];
            if(c.mode == 0) {
                s.on = false;
            } else if(c.multiplier == 0) {
                send_stream("CSI");
            } else {
                s = {true, std::max(125, c.interval * 100), Clock::now()};
            }
        } else if(f.cmd == "CON") {
            // the HU ACKs CON, but forgets the CNR subscriptions (spec §3)
            for(const auto name : {"RCN", "VNN", "VSN", "ODN"}) {
                streams[name].on = false;
            }
        } else if(f.cmd == "ODR") {
            send_stream("ODN");
        } else if(f.cmd == "PSN" && psn->state == 0) {
            // smartphone mode starts (spec §4)
            phone_mode = true;
            notify(Adr());
            notify(Csn{.state = 1});
        } else if(f.cmd == "CDR") {
            notify(Cdi{.part_no    = "39100TDJJ110M1010100",
                       .e_code     = "TDJA",
                       .mw_version = {5, 1, 0},
                       .comm       = phone_mode ? 1 : 0,
                       .height     = 272,
                       .width      = 480});
            if(phone_mode) {
                notify(Imr());
                notify(Ctr());
            }
        }
    }

    auto send_stream(const std::string& name) -> void {
        if(name == "RCN") {
            notify_raw("RCN", rcn.empty() ? synthetic_rcn(int(rcn_next++))
                                          : rcn[rcn_next++ % rcn.size()]);
        } else if(name == "VNN") {
            notify(Vnn{.speed = 30, .engine_speed = 2100});
        } else if(name == "VSN") {
            notify(Vsn());
        } else if(name == "ODN") {
            notify(Odn{.odometer = "00099589"});
        } else if(name == "CSI") {
            notify(Csi{.ill = 1, .dimmer = 0xff, .image_state = 1});
        }
    }

    auto tick() -> void {
        const auto now = Clock::now();
        if(now >= stall_at.load() || stalled) {
            return; // silent
        }
        for(auto& [name, s] : streams) {
            if(s.on && now >= s.next) {
                s.next += std::chrono::milliseconds(s.interval);
                if(s.next < now) {
                    s.next = now + std::chrono::milliseconds(s.interval);
                }
                send_stream(name);
            }
        }
    }

    auto find(const bool accessory_only) -> libusb_device_handle* {
        libusb_device** list = nullptr;
        const auto      n    = libusb_get_device_list(ctx, &list);
        auto*           h    = (libusb_device_handle*)nullptr;
        for(auto i = 0; i < n && h == nullptr; i += 1) {
            auto d = libusb_device_descriptor();
            libusb_get_device_descriptor(list[i], &d);
            if(d.idVendor != 0x18d1) {
                continue;
            }
            const auto acc = d.idProduct >= 0x2d00 && d.idProduct <= 0x2d05;
            if(accessory_only && !acc) {
                continue;
            }
            if(libusb_open(list[i], &h) != 0) {
                h = nullptr;
            }
        }
        libusb_free_device_list(list, 1);
        return h;
    }

    auto is_accessory(libusb_device_handle* const h) -> bool {
        auto d = libusb_device_descriptor();
        libusb_get_device_descriptor(libusb_get_device(h), &d);
        return d.idProduct >= 0x2d00 && d.idProduct <= 0x2d05;
    }

    // AOA as the real HU does it (spec §1.2); true once the accessory is open
    auto connect() -> bool {
        auto* h = find(false);
        if(h == nullptr) {
            return false;
        }
        if(!is_accessory(h)) {
            auto proto = std::array<uint8_t, 2>();
            if(libusb_control_transfer(h, 0xc0, 51, 0, 0, proto.data(), 2, 1000) !=
               2) {
                libusb_close(h);
                return false;
            }
            say("AOA GET_PROTOCOL = {}", proto[0] | proto[1] << 8);
            const auto strs = std::array<std::string, 5>{
                "HONDA/06", "39100TDJJ110M1", "連携ライブラリ", "1.00", ""};
            for(auto i = 0; i < 5; i += 1) {
                auto s = strs[size_t(i)] + '\0';
                libusb_control_transfer(h, 0x40, 52, 0, uint16_t(i),
                                        (uint8_t*)s.data(), uint16_t(s.size()), 1000);
            }
            libusb_control_transfer(h, 0x40, 53, 0, 0, nullptr, 0, 1000);
            say("AOA START");
            libusb_close(h);
            h = nullptr;
            for(auto i = 0; i < 50 && h == nullptr; i += 1) {
                std::this_thread::sleep_for(100ms);
                h = find(true);
            }
            if(h == nullptr) {
                say("the device did not come back as an accessory");
                return false;
            }
        }
        libusb_set_auto_detach_kernel_driver(h, 1);
        auto* cfg = (libusb_config_descriptor*)nullptr;
        libusb_get_active_config_descriptor(libusb_get_device(h), &cfg);
        if(cfg == nullptr || libusb_claim_interface(h, 0) != 0) {
            say("claim failed");
            if(cfg != nullptr) {
                libusb_free_config_descriptor(cfg);
            }
            libusb_close(h);
            return false;
        }
        const auto& alt = cfg->interface[0].altsetting[0];
        for(auto i = 0; i < alt.bNumEndpoints; i += 1) {
            const auto a                = alt.endpoint[i].bEndpointAddress;
            (a & 0x80 ? ep_in : ep_out) = a;
        }
        libusb_free_config_descriptor(cfg);
        dev      = h;
        alive    = true;
        stalled  = false;
        stall_at = Clock::time_point::max();
        img      = Reassembler{.header_size = Img::header_size};
        say("accessory open (in {:#x}, out {:#x}, speed {})", ep_in, ep_out,
            libusb_get_device_speed(libusb_get_device(h)));
        return true;
    }

    auto disconnect() -> void {
        alive = false;
        for(auto& [n, s] : streams) {
            s.on = false;
        }
        if(dev != nullptr) {
            libusb_release_interface(dev, 0);
            libusb_close(dev);
            dev = nullptr;
        }
    }

    // reads until the link breaks
    auto read_loop() -> void {
        auto dec = FrameDecoder();
        auto buf = Bytes(65536);
        while(alive) {
            if(stalled) {
                // not reading; only notice the phone re-enumerating
                std::this_thread::sleep_for(200ms);
                auto st = std::array<uint8_t, 2>();
                if(const auto r = libusb_control_transfer(dev, 0x80, 0, 0, 0, st.data(), 2, 1000); r < 0) {
                    say("stalled link gone: {}", libusb_error_name(r));
                    alive = false;
                }
                continue;
            }
            auto       got = 0;
            const auto r   = libusb_bulk_transfer(dev, ep_in, buf.data(),
                                                  int(buf.size()), &got, 200);
            if(r == LIBUSB_ERROR_TIMEOUT && got == 0) {
                continue;
            }
            if(r != 0 && r != LIBUSB_ERROR_TIMEOUT) {
                say("read: {}", libusb_error_name(r));
                alive = false;
                break;
            }
            dec.feed(BytesRef(buf).first(size_t(got)));
            while(true) {
                auto res = dec.next();
                if(std::holds_alternative<FrameDecoder::NeedMore>(res)) {
                    break;
                }
                if(auto* const e = std::get_if<DecodeError>(&res)) {
                    say("bad frame: {}", e->message);
                    break;
                }
                auto& d = std::get<FrameDecoder::Decoded>(res);
                handle(d.frame, d.raw.size());
                if(stalled) {
                    break; // the rest stays unread
                }
            }
        }
    }
};
} // namespace

auto main(const int argc, char** const argv) -> int {
    for(auto i = 1; i < argc; i += 1) {
        const auto a   = std::string_view(argv[i]);
        const auto val = [&]() {
            return i + 1 < argc ? std::string(argv[++i]) : std::string();
        };
        if(a == "--rcn-log") {
            args.rcn_log = val();
        } else if(a == "--duration") {
            args.duration = std::stod(val());
        } else if(a == "--off-at") {
            args.off_at = std::stod(val());
        } else if(a == "--off-for") {
            args.off_for = std::stod(val());
        } else if(a == "--rcn-from") {
            args.rcn_from = std::stoul(val());
        } else if(a == "--drop-rcn-at") {
            args.drop_rcn = std::stod(val());
        } else if(a == "--stall-link") {
            args.stall_link = std::stod(val());
        } else if(a == "--quiet") {
            args.quiet = true;
        } else {
            std::println(
                stderr,
                "usage: hu-sim [--rcn-log FILE [--rcn-from N]] [--duration SEC] "
                "[--off-at SEC [--off-for SEC]] [--drop-rcn-at SEC] [--stall-link SEC] "
                "[--quiet]");
            return 2;
        }
    }
    auto hu = Hu();
    libusb_init(&hu.ctx);
    if(!args.rcn_log.empty()) {
        hu.rcn = load_rcn(args.rcn_log);
        say("{} RCN samples from {}", hu.rcn.size(), args.rcn_log);
        hu.rcn_next = args.rcn_from;
    }
    auto off_done  = false;
    hu.stall_armed = args.stall_link >= 0; // the boot
    while(args.duration <= 0 || now_s() < args.duration) {
        if(!hu.connect()) {
            std::this_thread::sleep_for(500ms);
            continue;
        }
        auto reader = std::thread([&] { hu.read_loop(); });
        while(hu.alive && (args.duration <= 0 || now_s() < args.duration)) {
            hu.tick();
            std::this_thread::sleep_for(5ms);
            if(args.drop_rcn >= 0 && now_s() >= args.drop_rcn) {
                args.drop_rcn = -1;
                say("dropping the RCN subscription");
                hu.streams["RCN"].on = false;
            }
            if(!off_done && args.off_at >= 0 && now_s() >= args.off_at) {
                // the HU loses power: silence (no reads, no frames), then boots and
                // starts over with AOA
                off_done = true;
                say("power off for {} s", args.off_for);
                hu.alive = false;
            }
        }
        hu.alive = false;
        reader.join();
        const auto was_off = off_done && now_s() < args.off_at + args.off_for;
        hu.disconnect();
        if(was_off) {
            std::this_thread::sleep_for(
                std::chrono::duration<double>(args.off_at + args.off_for - now_s()));
            say("power on");
            hu.stall_armed = args.stall_link >= 0;
        }
    }
    hu.disconnect();
    auto rx = std::string(), tx = std::string();
    for(const auto& [c, n] : hu.rx_cmds) {
        rx += std::format("{}={} ", c, n);
    }
    for(const auto& [c, n] : hu.tx_cmds) {
        tx += std::format("{}={} ", c, n);
    }
    say("summary: hello={} from phone: {}| to phone: {}| phone ACKs={} "
        "unACKed={} bad CSN ACK={} images={} NACKs sent={} stalls={} crossed RCN={}",
        hu.hello, rx, tx, hu.acks_from_phone, hu.pending.size(), hu.bad_csn_ack,
        hu.images, hu.nacks_sent, hu.stalls, hu.crossed);
    libusb_exit(hu.ctx);
    return hu.bad_csn_ack == 0 ? 0 : 1;
}
