#pragma once
#include <array>
#include <cstdint>
#include <string>

#include <sys/types.h>

#include "../util/fd.hpp"

// Pairing a Free3 from the phone (docs/keyboard-control.md "Pairing"): runs
// the pairing script (os/pair-bt.sh) as a child and follows the progress lines
// it prints. Polled every frame from the main loop, without blocking.
struct BtPair {
    enum class State {
        idle,
        scanning, // looking for a Free3 in its pairing mode
        pairing,  // found: name
        ok,       // paired: name
        failed,   // reason
    };
    static constexpr auto state_names = std::array{"idle", "scanning", "pairing", "ok", "failed"};
    // the script scans for 60 s at most; a hung bluetoothctl is killed (wall clock: headless runs go faster)
    static constexpr auto timeout_s = 150.0;

    std::string script; // empty: no pairing (the script is not there)
    State       state = State::idle;
    std::string name;   // the Free3's (pairing, ok)
    std::string reason; // failed: the script's (nobluetooth, notfound, failed), or cancelled / timeout / error

    pid_t          pid = -1;    // the script's, its own process group
    FileDescriptor out;         // its stdout, non-blocking
    std::string    line;        // a partial line read so far
    uint64_t       started = 0; // ticks_ns()

    auto running() const -> bool {
        return pid > 0;
    }
    auto start() -> bool;
    // kill the script (its bluetoothctl too); the state goes to failed / cancelled
    auto cancel(const char* why = "cancelled") -> void;
    // read its lines and reap it; every frame
    auto update() -> void;

    ~BtPair();

  private:
    auto handle_line(const std::string& l) -> void;
    auto finish(int status) -> void;
};
