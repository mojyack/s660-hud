#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <coop/generator.hpp>

struct sd_bus;
struct sd_bus_message;
struct sd_bus_error;

// The key control's Bluetooth keyboard from the phone (docs/keyboard-control.md "Pairing"): BlueZ over the system
// bus (sd-bus). task() runs the bus on the coop runner; the calls are asynchronous, so the main loop never waits.
// The paired devices and what a scan finds come from BlueZ's objects (ObjectManager), kept up to date by its signals.
struct Bt {
    enum class Op {
        none,
        scan,
        pair,
        remove,
    };
    static constexpr auto op_names = std::array{"none", "scan", "pair", "remove"};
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
    static constexpr auto scan_s    = 60.0;  // a scan's length
    static constexpr auto timeout_s = 150.0; // an op still running after this fails (wall clock: headless runs go faster)
    static constexpr auto rescan_s  = 20.0;  // pair: a device that forgot this host is looked for this long after its old keys go
    static constexpr auto retry_s   = 5.0;   // no system bus (car mode: before late starts it): tried again this often
    // bluetoothd stopping removes its devices' objects before its adapter and its name: a paired device going by itself
    // leaves the list as it is this long, so it stays when bluetoothd turns out to be going
    static constexpr auto list_hold_s = 0.5;
    // StartDiscovery while our StopDiscovery is still going fails (InProgress): tried again this much later
    static constexpr auto discovery_retry_s = 0.2;

    std::vector<Device> devices; // paired (normally one); kept while bluetoothd is away
    std::vector<Found>  found;   // the last scan's
    Op                  op = Op::none;
    std::string         target; // pair: the device's name
    Result              result = Result::none;
    std::string         name;   // result's
    std::string         reason; // failed: nobluetooth (no bluetoothd / adapter), failed, timeout

    // these stop a scan or a pairing, and fail while a remove runs (busy())
    auto start_scan() -> void;
    auto start_pair(const std::string& addr) -> void;
    auto start_remove(const std::string& addr) -> void;
    auto busy() const -> bool {
        return op == Op::remove;
    }
    // stop a scan or a pairing
    auto stop() -> void;
    // the ops' time limits; every frame
    auto update() -> void;
    // on the system bus (else nothing here works)
    auto connected() const -> bool {
        return bus != nullptr;
    }
    // bluetoothd is there with an adapter
    auto ready() const -> bool {
        return bus != nullptr && bluez && !adapter.empty();
    }
    // the bus: connects (again), dispatches, waits for its fd. a task without children
    auto task() -> coop::Async<void>;

    // a connected device's battery level (Battery1.Percentage), asked when it connects (docs/keyboard-control.md "Connection")
    struct Battery {
        std::string        addr;
        std::optional<int> percent; // nullopt: not told (yet)
        bool               pending = false;
    };
    Battery battery;

    auto start_battery(const std::string& addr) -> bool; // false: no answer will come (no bluetoothd, unknown device)
    auto battery_done() const -> bool {
        return !battery.pending;
    }

    ~Bt();

  private:
    // a BlueZ object (by path): a device, maybe with its battery
    struct Object {
        bool               device = false; // Device1
        std::string        addr, name, alias, icon;
        bool               hid = false, paired = false, connected = false;
        std::optional<int> battery; // Battery1
    };
    using Reply = std::function<void(sd_bus_message* reply, const std::string& error)>; // error: empty on success
    enum class PairStep {
        unpair,  // removing its old keys
        rescan,  // looking for it again
        pairing, // Device1.Pair
        trust,
    };

    sd_bus*                       bus   = nullptr;
    bool                          bluez = false; // org.bluez has an owner and its objects are read
    std::string                   adapter;       // Adapter1 path
    bool                          powered = false;
    std::map<std::string, Object> objects;
    uint64_t                      gen     = 0; // the op's: replies to a stopped one are dropped
    uint64_t                      started = 0; // ticks_ns() of the op (pair: of its step)
    PairStep                      step    = PairStep::pairing;
    std::string                   pair_addr, pair_path;
    bool                          discovering = false; // our StartDiscovery is on
    uint64_t                      battery_gen = 0;
    bool                          loading            = true; // bluetoothd's objects not read yet, nor its absence (or the bus's) known
    bool                          battery_after_load = false; // the battery query waits for that
    uint64_t                      discovery_retry = 0; // ticks_ns() of an InProgress answer: StartDiscovery again (the op's)
    bool                          no_bus_told = false;
    std::set<std::string>         removing;       // paths of our RemoveDevice calls
    uint64_t                      list_held = 0;  // ticks_ns(): a paired device went by itself; the list waits (list_hold_s)

    auto connect() -> bool;
    auto loaded() -> void;
    auto query_battery() -> bool;
    auto disconnect() -> void;
    auto call(const std::string& path, const char* iface, const char* member, Reply reply, const std::function<int(sd_bus_message*)>& args = {},
              uint64_t timeout_us = 0) -> bool;
    auto remove_device(const std::string& path, Reply reply) -> bool;
    auto set_prop(const std::string& path, const char* iface, const char* prop, bool value, Reply reply) -> bool;
    auto on_name_owner(const std::string& owner) -> void;
    auto load() -> void;
    auto lost() -> void;
    auto read_ifaces(sd_bus_message* m, const std::string& path) -> int;
    auto read_props(sd_bus_message* m, const std::string& path, const std::string& iface) -> int;
    auto object_changed(const std::string& path) -> void;
    auto path_of(const std::string& addr) const -> const std::string*;
    auto update_devices() -> void;
    auto preempt() -> bool;
    auto end_op() -> void;
    auto fail(const char* why) -> void;
    auto power_on(std::function<void()> then) -> void;
    auto start_discovery(uint64_t g) -> void;
    auto stop_discovery() -> void;
    auto pair_now() -> void;
    auto paired_ok() -> void;

    static auto on_signal(sd_bus_message* m, void* self, sd_bus_error* error) -> int;
    static auto on_agent(sd_bus_message* m, void* self, sd_bus_error* error) -> int;
};
