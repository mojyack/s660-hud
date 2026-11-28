// ftavnd: the FTAvn session with the HU, served on a Unix socket
// (docs/ftavn-daemon.md)
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <print>

#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <sys/signalfd.h>

#include "co.hpp"
#include "daemon.hpp"
#include "log.hpp"

namespace {
constexpr auto usage = R"(usage: ftavnd [options]   (root: configfs, FunctionFS)
  --udc NAME            UDC (default: the first in /sys/class/udc)
  --speed SPEED         full-speed (default) or high-speed
  --sock PATH           client socket (default /run/ftavn.sock, mode 0666)
  --log-dir DIR         record every frame, one drive-HHMMSS-N.jsonl per HU connection
  --log FILE            ... or into one file
  --mode MODE           vehicle (default; HDMI, never enters smartphone mode) or phone
  --image FILE          phone mode: JPEG (480x272) sent on IMR unless a client claimed the screen
  --subscribe TYPE[:MS] keep TYPE subscribed whatever the clients ask: RCN VNN VSN ODN (CNR, ms)
                        or CSI (CSR, ms, 100 ms steps). Repeatable. e.g. --subscribe RCN:100
  --ack CMD=VALUE       auto-ACK result value for HU frames of CMD (default CSN=1). Repeatable
  --tz ZONE             time zone of the CTN reply (default Asia/Tokyo)
  --no-usb              socket only, no gadget (to try the socket protocol)
  --keep-first-link     use the HU's first link as it is (no re-enumeration; to test phone mode)
env: FTAVN_LOGLEVEL=error|warn|info|debug
)";

auto parse(const int argc, char** const argv, Options& o) -> bool {
    for(auto i = 1; i < argc; i += 1) {
        const auto a    = std::string_view(argv[i]);
        const auto next = [&]() -> std::string {
            if(i + 1 >= argc) {
                std::println(stderr, "{} needs a value", a);
                std::exit(2);
            }
            return argv[++i];
        };
        if(a == "-h" || a == "--help") {
            std::print("{}", usage);
            std::exit(0);
        } else if(a == "--udc") {
            o.udc = next();
        } else if(a == "--speed") {
            o.speed = next();
            if(o.speed != "full-speed" && o.speed != "high-speed") {
                std::println(stderr, "--speed: full-speed or high-speed");
                return false;
            }
        } else if(a == "--sock") {
            o.sock_path = next();
        } else if(a == "--log-dir") {
            o.log_dir = next();
        } else if(a == "--log") {
            o.log_file = next();
        } else if(a == "--mode") {
            const auto m = next();
            if(m != "vehicle" && m != "phone") {
                std::println(stderr, "--mode: vehicle or phone");
                return false;
            }
            o.mode = m == "phone" ? Mode::Phone : Mode::Vehicle;
        } else if(a == "--image") {
            o.image_file = next();
        } else if(a == "--subscribe") {
            const auto s = next();
            if(!is_sub_type(s.substr(0, s.find(':')))) {
                std::println(stderr, "--subscribe: RCN, VNN, VSN, ODN or CSI");
                return false;
            }
            o.subscribe.push_back(s);
        } else if(a == "--ack") {
            const auto s  = next();
            const auto eq = s.find('=');
            if(eq != 3) {
                std::println(stderr, "--ack: CMD=VALUE");
                return false;
            }
            o.ack_values[s.substr(0, 3)] = std::atoi(s.data() + 4);
        } else if(a == "--tz") {
            o.tz = next();
        } else if(a == "--no-usb") {
            o.no_usb = true;
        } else if(a == "--keep-first-link") {
            o.keep_first_link = true;
        } else {
            std::println(stderr, "unknown option {}\n{}", a, usage);
            return false;
        }
    }
    return true;
}

auto quit_signals() -> sigset_t {
    auto mask = sigset_t();
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    return mask;
}

auto signal_task(const int fd, bool* const quit) -> coop::Async<void> {
    co_await coop::wait_for_file(fd, true, false);
    *quit = true;
}
} // namespace

auto Daemon::run() -> int {
    mode = opts.mode;
    if(!server_init()) {
        return 1;
    }
    if(opts.log_dir.empty() && !opts.log_file.empty()) {
        rec_open(); // one file for everything (--log-dir: a new file per link-up)
    }
    if(!opts.no_usb && !usb_init()) {
        return 1;
    }
    const auto mask = quit_signals();
    const auto sfd  = FileDescriptor(signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC));
    auto       quit = false;

    auto r            = coop::Runner();
    runner            = &r;
    auto main_handles = std::array<coop::TaskHandle, 3>();
    r.push_task(accept_task(), &main_handles[0]);
    r.push_task(watchdog_task(), &main_handles[1]);
    if(!opts.no_usb) {
        r.push_task(ep0_task(), &main_handles[2]);
    }
    r.push_task([](Daemon* d, int fd, bool* q,
                   std::array<coop::TaskHandle, 3>* hs) -> coop::Async<void> {
        co_await signal_task(fd, q);
        if(d->link == LinkState::Up) {
            // spec §1.2: vanishing while the HU sends wedges it (3 of 20 SIGTERMs
            // with RCN flowing, 2026-11-28): leave right after an RCN
            co_await d->rcn_quiet();
        }
        if(d->link == LinkState::Up || d->link == LinkState::Hello) {
            LOG_WARN(logger, "stopping while the HU is connected: if it wedges, "
                             "the next ftavnd recovers it with a hello burst");
        }
        LOG_INFO(logger, "stopping");
        for(auto& h : *hs) {
            co::cancel(h);
        }
        d->stop_link();
        for(auto& c : d->clients) {
            co::cancel(c.reader);
            co::cancel(c.writer);
        }
    }(this, sfd.as_handle(), &quit, &main_handles));
    r.run();
    bulk.close();
    rec_close();
    unlink(opts.sock_path.data());
    // the gadget stays configured (bound) so a restarted ftavnd finds it; ep0
    // closing takes the function away
    return 0;
}

auto main(const int argc, char** const argv) -> int {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    if(const auto* const l = getenv("FTAVN_LOGLEVEL")) {
        if(const auto v = string_to_loglevel(l)) {
            logger.loglevel = *v;
        }
    }
    auto mask = quit_signals(); // read from a signalfd (run)
    sigaddset(&mask, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &mask, nullptr);

    auto d = Daemon();
    if(!parse(argc, argv, d.opts)) {
        return 2;
    }
    return d.run();
}
