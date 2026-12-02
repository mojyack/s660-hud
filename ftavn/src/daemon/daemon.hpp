#pragma once
#include <array>
#include <chrono>
#include <cstdio>
#include <deque>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>

#include <coop/generator.hpp>
#include <coop/single-event.hpp>
#include <coop/task-handle.hpp>
#include <nlohmann/json.hpp>

#include "../protocol/frame.hpp"
#include "../util/fd.hpp"
#include "ffs.hpp"

// ftavnd: the FTAvn session with the HU (phone role) and a socket for clients.
// Single thread, one coop runner. docs/ftavn-daemon.md.
using Clock = std::chrono::steady_clock;

enum class Mode {
    Vehicle, // HDMI: never PDI / PSN / CDR (the HU would enter smartphone mode
             // and stop RCN without images)
    Phone,   // smartphone mode: the app handshake, IMR answered with images
};

auto mode_name(Mode m) -> const char*;

// a whole file (empty if it cannot be read)
auto read_bytes(const std::string& path) -> ftavn::Bytes;

// the vehicle-data subscription types, in the order they are sent: RCN VNN VSN ODN (CNR) and CSI (CSR)
constexpr auto sub_types = std::array<std::string_view, 5>{"RCN", "VNN", "VSN", "ODN", "CSI"};
auto           is_sub_type(std::string_view t) -> bool;

enum class LinkState {
    Down,      // bound as a phone, waiting for the HU's AOA requests (HU off /
               // booting)
    Accessory, // re-enumerated as 18D1:2D00, waiting for the HU to configure us
    Hello,     // bulk open, hello sent, waiting for the HU's UNK(201, "ZZZ")
    Up,        // session running
};

auto link_name(LinkState s) -> const char*;

// where the coming accessory link comes from (spec §1.2): the first link after
// the HU restarted its USB side (it booted, it reset the bus, or ftavnd just
// started) stops 0-6 s after the link-up, one that follows our own
// re-enumeration does not. Hu links are re-enumerated as soon as the hello is
// answered.
//   Hu --reenumerate(false)--> Reset --AOA START within 5 s--> Ours --enable--> Hu
//                                    --AOA START later-------> Hu
enum class NextLink {
    Hu,    // the HU starts it by itself (why: Daemon::link_origin)
    Reset, // we re-bound as a phone at Daemon::reset_at: the HU's AOA START decides
    Ours,  // AOA START came soon after our re-bind: the next enabled period is ours
};

struct Options {
    std::string udc;
    std::string speed     = "full-speed";
    std::string sock_path = "/run/ftavn.sock";
    std::string log_dir;  // drive-HHMMSS-N.jsonl per link-up
    std::string log_file; // or one file for everything
    Mode        mode = Mode::Vehicle;
    std::string
                               image_file; // phone mode: sent on IMR when no client claimed the screen
    std::vector<std::string>   subscribe;  // "RCN:100", "CSI:1000", ...
    std::map<std::string, int> ack_values = {
        {"CSN", 1}}; // auto-ACK result value per command (CSN: phone app running)
    std::string tz              = "Asia/Tokyo";
    bool        no_usb          = false; // socket only (tests)
    bool        keep_first_link = false; // never re-enumerate the HU's first link (tests)
};

// result of a request (one frame, or the whole fragment sequence)
struct Result {
    enum class Kind {
        Ack,
        Nack,
        Unk,
        Timeout,
        Error, // not sent (link down, bad request)
        Sent,  // not waited for (PSN 1/3, raw)
    };
    Kind        kind  = Kind::Error;
    int         value = 0; // ACK result value / NACK cause / UNK reason
    std::string unk_cmd;   // UNK: the command it names
    std::string message;   // Error
    double      ms        = 0;
    int         attempts  = 0;
    int         fragments = 0; // fragmented: how many were ACKed
};

auto result_name(Result::Kind k) -> const char*;

// a vehicle-data subscription key: "RCN" "VNN" "VSN" "ODN" (CNR) or "CSI" (CSR)
struct SubKey {
    std::string type;
    auto        operator<=>(const SubKey&) const = default;
};

struct Client {
    int                     no;
    FileDescriptor          fd;
    std::string             inbuf;
    std::deque<std::string> outq;
    size_t                  out_bytes = 0;
    coop::SingleEvent*      out_wake  = nullptr;
    bool                    closing   = false;
    bool                    eof       = false; // the peer shut down its side: close once answered
    int                     inflight  = 0;     // requests still running
    // watch
    bool                  watch_all = false;
    std::set<std::string> watch_cmds;
    bool                  decode   = true;
    bool                  watch_tx = false;
    size_t                dropped  = 0;
    // vehicle data this client asked for (type -> interval, ms)
    std::map<std::string, int> subs;
    bool                       claims_image = false;
    coop::TaskHandle           reader, writer;
};

struct Waiter {
    coop::SingleEvent ev;
    bool              got = false;
    ftavn::Frame      reply;
};

struct Daemon {
    Options           opts;
    Clock::time_point start = Clock::now();
    Mode              mode;
    coop::Runner*     runner = nullptr;

    // ---- usb (link.cpp) ----
    LinkState                          link      = LinkState::Down;
    bool                               accessory = false; // IDs are 18D1:2D00
    functionfs::Ep0                    ep0;
    functionfs::Bulk                   bulk;
    size_t                             mps = 64; // bulk max packet size (ZLP rule)
    std::map<std::string, std::string> aoa_strings;
    coop::TaskHandle                   link_tasks; // the session of one link-up (bulk_session)
    std::array<coop::TaskHandle, 3>    link_io;    // bulk pump, reader, writer
    coop::TaskHandle                   phone_task; // the handshake a mode change started on this link
    auto                               stop_link() -> void;
    Clock::time_point                  enabled_at, disabled_at, hello_at, last_rx;
    int                                link_ups      = 0; // successful hellos since start
    int                                resets        = 0; // re-enumerations to phase 1
    bool                               reset_pending = false;
    // which links to use as they are (NextLink)
    NextLink          next_link = NextLink::Hu;
    Clock::time_point reset_at;               // NextLink::Reset: when we re-bound as a phone
    bool              link_ours      = false; // this enabled period
    bool              last_discarded = false; // the previous link-up was re-enumerated unused
    std::string       link_origin;            // why this link is not ours (log)
    int               first_resets = 0;       // links re-enumerated unused

    auto usb_init() -> bool;
    auto ep0_task() -> coop::Async<void>;
    auto handle_setup(const usb_ctrlrequest& s) -> void;
    auto reenumerate(bool as_accessory, const char* why) -> coop::Async<void>;
    auto on_enable() -> void;
    auto on_disable() -> void;
    auto bulk_session() -> coop::Async<void>; // child tasks of one enabled period
    auto reader_task() -> coop::Async<void>;
    auto writer_task() -> coop::Async<void>;
    auto set_link(LinkState s, const std::string& why) -> void;
    auto request_reset(const char* why) -> void;
    auto rcn_quiet() -> coop::Async<void>; // until just after an RCN, if the HU streams them

    // ---- session (session.cpp) ----
    std::deque<std::pair<ftavn::Bytes, std::string>> txq; // (frame, log note)
    coop::SingleEvent*                               txq_wake = nullptr;
    uint8_t                                          next_id  = 0;
    std::unordered_map<uint8_t, Waiter*>             waiters;
    bool                                             frag_busy = false; // one fragmented sequence at a time
    coop::SingleEvent*                               frag_wake = nullptr;
    std::map<std::string, int>                       sent_subs;                             // what the HU was last asked for
    bool                                             subs_busy = false, subs_again = false; // apply_subs
    Clock::time_point                                last_rcn, last_resub, up_at;
    std::deque<Clock::time_point>                    rcn_times;
    uint64_t                                         rx_frames = 0, tx_frames = 0;
    bool                                             link_verified = false; // the HU ACKed a request on this link
    bool                                             got_imr       = false;

    auto send_frame(ftavn::Bytes frame, std::string note) -> void;
    auto alloc_id() -> uint8_t;
    // spec §2.4: a request that reaches the HU while its RCN waits for our ACK is
    // never ACKed. with RCN flowing, waits until the frame fits before the next RCN
    auto rcn_gap(size_t size) -> coop::Async<void>;
    // one frame, waits for its ACK/NACK/UNK (1 s, `retries` resends of the same
    // frame as the APK)
    auto request(std::string cmd, ftavn::Bytes payload,
                 uint8_t dseq = ftavn::dseq_single, int retries = 3,
                 bool wait = true) -> coop::Async<Result>;
    // a fragmented message (logical payload), fragment by fragment
    auto request_fragmented(std::string cmd, ftavn::Bytes logical,
                            size_t header_size, size_t max_frame, int retries = 3)
        -> coop::Async<Result>;
    auto on_frame(ftavn::Frame f, const ftavn::Bytes& raw) -> void;
    auto on_link_up() -> coop::Async<void>;
    auto phone_handshake() -> coop::Async<void>;
    auto send_ctn() -> coop::Async<void>;
    auto send_default_image() -> coop::Async<void>;
    auto watchdog_task() -> coop::Async<void>;
    auto wanted_subs() const -> std::map<std::string, int>;
    auto apply_subs(bool force) -> coop::Async<void>;
    auto subs_changed() -> void;
    auto rcn_hz() const -> double;
    auto now_s() const -> double;

    // ---- clients (server.cpp) ----
    FileDescriptor    listen_fd;
    std::list<Client> clients;
    int               next_client = 1;

    auto server_init() -> bool;
    auto accept_task() -> coop::Async<void>;
    auto client_reader(Client* c) -> coop::Async<void>;
    auto client_writer(Client* c) -> coop::Async<void>;
    auto handle_line(Client* c, std::string_view line) -> void;
    auto handle_op(Client* c, nlohmann::json req) -> coop::Async<void>;
    auto reply(Client* c, const nlohmann::json& j) -> void;
    auto queue(Client* c, std::string line, bool droppable) -> void;
    auto close_client(Client* c) -> void;
    auto maybe_close(Client* c) -> void;
    auto broadcast_frame(const char* ev, const ftavn::Frame& f) -> void;
    auto broadcast_link() -> void;
    auto status_json() const -> nlohmann::json;
    auto find_client(int no) -> Client*;

    // ---- the JSONL record (recorder.cpp) ----
    FILE*             rec = nullptr;
    std::string       rec_path;
    Clock::time_point rec_t0;
    int               rec_no = 0;

    auto rec_open()
        -> void; // a new file per link-up (log_dir), or the one log_file
    auto rec_close() -> void;
    auto rec_rx(const ftavn::Frame& f, const ftavn::Bytes& raw) -> void;
    auto rec_rx_error(const std::string& err, const ftavn::Bytes& dropped)
        -> void;
    auto rec_tx(const ftavn::Bytes& frame, const std::string& note) -> void;
    auto rec_event(const std::string& text) -> void;
    auto rec_mark_open() -> void;
    // syncfs when the car stops (RCN speed 10+ km/h, then 0): a power cut loses
    // only what came after the last stop (ext4's delayed allocation, todo.md)
    bool rec_moving = false;
    auto rec_rcn(const ftavn::Frame& f) -> void;

    auto run() -> int;
};
