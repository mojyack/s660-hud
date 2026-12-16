#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <sys/types.h>

#include "../util/fd.hpp"

// The key control's Bluetooth keyboard from the phone (docs/keyboard-control.md "Pairing"): runs the
// script (os/bt.sh: list / scan / pair / remove) as a child, one at a time, and follows the lines it
// prints. Polled every frame from the main loop, without blocking.
struct Bt {
    enum class Op {
        none,
        list,
        scan,
        pair,
        remove,
    };
    static constexpr auto op_names = std::array{"none", "list", "scan", "pair", "remove"};
    enum class Result {
        none,
        paired, // name
        failed, // name (empty: not a pairing), reason
    };
    static constexpr auto result_names = std::array{"none", "paired", "failed"};
    struct Device {
        std::string addr, name;
    };
    struct Found {
        std::string addr, kind, name; // kind: keyboard / input / other
    };
    // the scan runs 60 s; a hung bluetoothctl is killed (wall clock: headless runs go faster)
    static constexpr auto timeout_s = 150.0;
    // a list that failed (bluetoothd not up yet) is tried again this often
    static constexpr auto list_retry_s = 10.0;

    std::string         script;  // empty: no Bluetooth (the script is not there)
    std::vector<Device> devices; // paired (normally one)
    std::vector<Found>  found;   // the last scan's
    Op                  op = Op::none;
    std::string         target; // pair: the device's name
    Result              result = Result::none;
    std::string         name;   // result's
    std::string         reason; // failed: the script's (nobluetooth, failed), or timeout / error

    auto start_list() -> bool; // after the running child, if any
    // these stop a scan or a pairing, and fail while a remove runs (busy())
    auto start_scan() -> bool;
    auto start_pair(const std::string& addr) -> bool;
    auto start_remove(const std::string& addr) -> bool;
    auto busy() const -> bool {
        return op == Op::remove;
    }
    // stop a scan or a pairing
    auto stop() -> void;
    // read the lines, reap the child, start a pending list; every frame
    auto update() -> void;
    auto running() const -> bool {
        return pid > 0;
    }

    // a connected device's battery level (`bt.sh battery`), its own child beside the one above;
    // asked when the device connects (docs/keyboard-control.md "Connection")
    static constexpr auto battery_timeout_s = 2.0;
    struct Battery {
        std::string        addr;
        std::optional<int> percent; // nullopt: not told (yet)
        pid_t              pid = -1;
        FileDescriptor     out;
        std::string        line;
        uint64_t           started = 0; // ticks_ns()
    };
    Battery battery;

    auto start_battery(const std::string& addr) -> bool; // stops a query still running
    auto battery_done() const -> bool;

    ~Bt();

  private:
    pid_t               pid = -1;        // the script's, its own process group
    FileDescriptor      out;             // its stdout, non-blocking
    std::string         line;            // a partial line read so far
    uint64_t            started     = 0; // ticks_ns()
    bool                listed      = false;
    bool                want_list   = false;
    uint64_t            list_failed = 0; // ticks_ns() of the last failed list
    std::vector<Device> listing;         // a list's lines so far

    auto preempt() -> bool;
    auto run(Op o, const char* cmd, const std::string& arg) -> bool;
    auto kill_child() -> void;
    auto kill_battery() -> void;
    auto update_battery() -> void;
    auto handle_line(const std::string& l) -> void;
    auto finish(int code) -> void;
    auto drain() -> void;
};
