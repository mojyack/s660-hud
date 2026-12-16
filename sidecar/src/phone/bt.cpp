#include "bt.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>

#include <poll.h>
#include <systemd/sd-bus.h>

#include <coop/io.hpp>
#include <coop/promise.hpp>
#include <coop/runner.hpp>
#include <coop/timer.hpp>

#include "../core/log.hpp"
#include "../core/time.hpp"

namespace {
constexpr auto bluez_name = "org.bluez";
constexpr auto agent_path = "/s660/agent";
constexpr auto adapter_if = "org.bluez.Adapter1";
constexpr auto device_if  = "org.bluez.Device1";
constexpr auto battery_if = "org.bluez.Battery1";
constexpr auto props_if   = "org.freedesktop.DBus.Properties";
// HID (BR/EDR) and HID over GATT (LE)
constexpr auto hid_uuids = std::array{"00001124-0000-1000-8000-00805f9b34fb", "00001812-0000-1000-8000-00805f9b34fb"};

constexpr auto pair_timeout_us    = uint64_t(60'000'000);
constexpr auto battery_timeout_us = uint64_t(2'000'000);

auto same_addr(const std::string_view a, const std::string_view b) -> bool {
    return a.size() == b.size() && std::ranges::equal(a, b, [](const char x, const char y) { return std::tolower(x) == std::tolower(y); });
}

auto secs_since(const uint64_t t) -> double {
    return double(ticks_ns() - t) * 1e-9;
}

// "NAME: MESSAGE" of an error reply, empty for a method return
auto error_text(sd_bus_message* const m) -> std::string {
    if(!sd_bus_message_is_method_error(m, nullptr)) {
        return {};
    }
    const auto* const e = sd_bus_message_get_error(m);
    return std::format("{}: {}", e->name != nullptr ? e->name : "?", e->message != nullptr ? e->message : "");
}

auto on_reply(sd_bus_message* const m, void* const data, sd_bus_error* /*error*/) -> int {
    using Reply  = std::function<void(sd_bus_message*, const std::string&)>;
    const auto& f = *static_cast<Reply*>(data);
    if(f) {
        f(m, error_text(m));
    }
    return 0;
}
} // namespace

// a method call to bluetoothd; the reply (or the error, also a timeout or a lost bus) comes to `reply` from task().
// never starts bluetoothd (no bus activation: in normal mode bluetooth.service could be started by it)
auto Bt::call(const std::string& path, const char* const iface, const char* const member, Reply reply, const std::function<int(sd_bus_message*)>& args,
              const uint64_t timeout_us) -> bool {
    ensure(bus != nullptr);
    auto* m = (sd_bus_message*)nullptr;
    auto  r = sd_bus_message_new_method_call(bus, &m, bluez_name, path.c_str(), iface, member);
    ensure(r >= 0, "bt: {}: {}", member, strerror(-r));
    sd_bus_message_set_auto_start(m, 0);
    if(args && (r = args(m)) < 0) {
        sd_bus_message_unref(m);
        bail("bt: {}: {}", member, strerror(-r));
    }
    auto* const cb   = new Reply(std::move(reply));
    auto*       slot = (sd_bus_slot*)nullptr;
    r                = sd_bus_call_async(bus, &slot, m, on_reply, cb, timeout_us);
    sd_bus_message_unref(m);
    if(r < 0) {
        delete cb;
        bail("bt: {}: {}", member, strerror(-r));
    }
    // the bus owns the slot from here; the closure goes with it (after the reply, or when the bus is closed)
    sd_bus_slot_set_destroy_callback(slot, [](void* const data) { delete static_cast<Reply*>(data); });
    sd_bus_slot_set_floating(slot, 1);
    sd_bus_slot_unref(slot);
    return true;
}

auto Bt::set_prop(const std::string& path, const char* const iface, const char* const prop, const bool value, Reply reply) -> bool {
    return call(path, props_if, "Set", std::move(reply), [&](sd_bus_message* const m) { return sd_bus_message_append(m, "ssv", iface, prop, "b", int(value)); });
}

// Adapter1.RemoveDevice: its object goes (InterfacesRemoved), and the paired list with it at once
auto Bt::remove_device(const std::string& path, Reply reply) -> bool {
    removing.insert(path);
    return call(adapter, adapter_if, "RemoveDevice", std::move(reply), [&](sd_bus_message* const m) { return sd_bus_message_append(m, "o", path.c_str()); });
}

auto Bt::connect() -> bool {
    if(const auto r = sd_bus_open_system(&bus); r < 0) {
        bus = nullptr;
        if(!std::exchange(no_bus_told, true)) {
            LOG_WARN(logger, "bt: no system bus ({}), trying again every {} s", strerror(-r), retry_s);
        }
        loaded();
        return false;
    }
    no_bus_told = false;
    loading     = true; // until GetNameOwner's answer (and the objects, if bluetoothd is there)
    // bluetoothd coming and going, its objects and their properties
    const auto matches = std::array{
        "type='signal',sender='org.freedesktop.DBus',path='/org/freedesktop/DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.bluez'",
        "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager'",
        "type='signal',sender='org.bluez',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'",
    };
    for(const auto* const rule : matches) {
        if(const auto r = sd_bus_add_match_async(bus, nullptr, rule, on_signal, nullptr, this); r < 0) {
            LOG_ERROR(logger, "bt: match {}: {}", rule, strerror(-r));
            disconnect();
            return false;
        }
    }
    if(const auto r = sd_bus_add_object(bus, nullptr, agent_path, on_agent, this); r < 0) {
        LOG_ERROR(logger, "bt: agent: {}", strerror(-r));
        disconnect();
        return false;
    }
    // asked after the matches: an owner change from now on comes as a signal
    const auto r = sd_bus_call_method_async(
        bus, nullptr, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner",
        [](sd_bus_message* const m, void* const self, sd_bus_error*) -> int {
            const auto* owner = "";
            if(!sd_bus_message_is_method_error(m, nullptr)) {
                sd_bus_message_read(m, "s", &owner);
            }
            static_cast<Bt*>(self)->on_name_owner(owner);
            return 0;
        },
        this, "s", bluez_name);
    if(r < 0) {
        LOG_ERROR(logger, "bt: GetNameOwner: {}", strerror(-r));
        disconnect();
        return false;
    }
    LOG_INFO(logger, "bt: on the system bus");
    return true;
}

auto Bt::disconnect() -> void {
    if(bus == nullptr) {
        return;
    }
    lost();
    loaded();
    sd_bus_close_unref(bus);
    bus = nullptr;
}

auto Bt::task() -> coop::Async<void> {
    while(true) {
        if(bus == nullptr && !connect()) {
            co_await coop::sleep(std::chrono::duration<double>(retry_s));
            continue;
        }
        auto r = 0;
        while((r = sd_bus_process(bus, nullptr)) > 0) {
        }
        const auto events = sd_bus_get_events(bus);
        if(r < 0 || events < 0 || !sd_bus_is_open(bus)) {
            LOG_WARN(logger, "bt: system bus lost: {}", strerror(-(r < 0 ? r : events < 0 ? events : ENOTCONN)));
            disconnect();
            continue;
        }
        // at least every second: a call made from the main loop may want a write or an earlier timeout
        auto until   = uint64_t(0);
        auto wait_us = uint64_t(1'000'000);
        if(sd_bus_get_timeout(bus, &until) >= 0 && until != UINT64_MAX) {
            const auto now = ticks_ns() / 1000; // CLOCK_MONOTONIC, as sd-bus's
            wait_us        = until <= now ? 0 : std::min(wait_us, until - now);
        }
        if(wait_us == 0) {
            co_await coop::yield();
            continue;
        }
        co_await coop::wait_for_file(sd_bus_get_fd(bus), (events & POLLIN) != 0, (events & POLLOUT) != 0, wait_us);
    }
}

auto Bt::on_name_owner(const std::string& owner) -> void {
    if(owner.empty()) {
        if(bluez) {
            LOG_WARN(logger, "bt: bluetoothd is gone");
        } else {
            LOG_INFO(logger, "bt: bluetoothd is not running");
        }
        lost();
        loaded();
        return;
    }
    LOG_INFO(logger, "bt: bluetoothd is there ({})", owner);
    loading = true;
    load();
}

// bluetoothd's objects (signals before this are in its answer; the ones after keep them up to date)
auto Bt::load() -> void {
    lost();
    call("/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", [this](sd_bus_message* const m, const std::string& error) {
        if(!error.empty()) {
            LOG_ERROR(logger, "bt: GetManagedObjects: {}", error);
            loaded();
            return;
        }
        auto r = sd_bus_message_enter_container(m, 'a', "{oa{sa{sv}}}");
        while(r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "oa{sa{sv}}")) > 0) {
            const auto* path = (const char*)nullptr;
            if((r = sd_bus_message_read(m, "o", &path)) < 0 || (r = read_ifaces(m, path)) < 0) {
                break;
            }
            r = sd_bus_message_exit_container(m);
        }
        if(r < 0) {
            LOG_ERROR(logger, "bt: GetManagedObjects: bad answer: {}", strerror(-r));
            objects.clear();
            adapter.clear();
            loaded();
            return;
        }
        std::erase_if(objects, [](const auto& o) { return !o.second.device; });
        bluez = true;
        update_devices();
        loaded();
        if(adapter.empty()) {
            LOG_INFO(logger, "bt: no adapter yet");
        } else {
            LOG_INFO(logger, "bt: adapter {}, {} paired", adapter, devices.size());
        }
        // pairing asks it (Just Works: nothing to show, nothing to enter); not the default agent, so only our pairings come to it
        call("/org/bluez", "org.bluez.AgentManager1", "RegisterAgent", [](sd_bus_message*, const std::string& error) {
            if(!error.empty()) {
                LOG_ERROR(logger, "bt: RegisterAgent: {}", error);
            } }, [](sd_bus_message* const m) { return sd_bus_message_append(m, "os", agent_path, "NoInputNoOutput"); });
    });
}

// bluetoothd, its adapter or the bus gone: what runs fails, the paired list stays (the keys do too)
auto Bt::lost() -> void {
    list_held = 0; // the list from before stays
    removing.clear();
    bluez       = false;
    adapter.clear();
    objects.clear();
    discovering = false;
    if(op == Op::remove) {
        end_op();
    } else if(op != Op::none) {
        fail("nobluetooth");
    }
    if(battery.pending && !battery_after_load) {
        battery.pending = false;
        battery_gen += 1;
    }
}

// a{sa{sv}}: an object's interfaces with their properties
auto Bt::read_ifaces(sd_bus_message* const m, const std::string& path) -> int {
    auto r = sd_bus_message_enter_container(m, 'a', "{sa{sv}}");
    while(r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sa{sv}")) > 0) {
        const auto* iface = (const char*)nullptr;
        if((r = sd_bus_message_read(m, "s", &iface)) < 0 || (r = read_props(m, path, iface)) < 0) {
            return r;
        }
        r = sd_bus_message_exit_container(m);
    }
    return r < 0 ? r : sd_bus_message_exit_container(m);
}

// a{sv} of one interface: the properties used here
auto Bt::read_props(sd_bus_message* const m, const std::string& path, const std::string& iface) -> int {
    const auto is_device  = iface == device_if;
    const auto is_battery = iface == battery_if;
    const auto is_adapter = iface == adapter_if && (adapter.empty() || adapter == path);
    if(is_adapter && adapter.empty()) {
        adapter = path;
        if(bluez) {
            LOG_INFO(logger, "bt: adapter {}", path);
        }
    }
    auto* const o = is_device || is_battery ? &objects[path] : nullptr;
    if(is_device) {
        o->device = true;
    }
    auto r = sd_bus_message_enter_container(m, 'a', "{sv}");
    while(r >= 0 && (r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const auto* key      = (const char*)nullptr;
        const auto* contents = (const char*)nullptr;
        if((r = sd_bus_message_read(m, "s", &key)) < 0 || (r = sd_bus_message_peek_type(m, nullptr, &contents)) < 0 ||
           (r = sd_bus_message_enter_container(m, 'v', contents)) < 0) {
            return r;
        }
        const auto k    = std::string_view(key);
        const auto type = std::string_view(contents);
        auto       done = false;
        const auto str  = [&](std::string& v) {
            const auto* s = (const char*)nullptr;
            if((r = sd_bus_message_read(m, "s", &s)) >= 0) {
                v = s;
            }
            done = true;
        };
        const auto flag = [&](bool& v) {
            auto b = 0;
            if((r = sd_bus_message_read(m, "b", &b)) >= 0) {
                v = b != 0;
            }
            done = true;
        };
        if(is_device && type == "s" && (k == "Address" || k == "Name" || k == "Alias" || k == "Icon")) {
            str(k == "Address" ? o->addr : k == "Name" ? o->name : k == "Alias" ? o->alias : o->icon);
        } else if(is_device && type == "b" && (k == "Paired" || k == "Connected")) {
            flag(k == "Paired" ? o->paired : o->connected);
        } else if(is_device && type == "as" && k == "UUIDs") {
            auto** uuids = (char**)nullptr;
            if((r = sd_bus_message_read_strv(m, &uuids)) >= 0) {
                o->hid = false;
                for(auto** u = uuids; u != nullptr && *u != nullptr; u += 1) {
                    o->hid = o->hid || std::ranges::any_of(hid_uuids, [&](const char* const h) { return strcasecmp(h, *u) == 0; });
                    free(*u);
                }
                free(uuids);
            }
            done = true;
        } else if(is_battery && type == "y" && k == "Percentage") {
            auto v = uint8_t(0);
            if((r = sd_bus_message_read(m, "y", &v)) >= 0) {
                o->battery = v;
            }
            done = true;
        } else if(is_adapter && type == "b" && k == "Powered") {
            flag(powered);
        }
        if(r < 0 || (!done && (r = sd_bus_message_skip(m, contents)) < 0) || (r = sd_bus_message_exit_container(m)) < 0) {
            return r;
        }
        r = sd_bus_message_exit_container(m);
    }
    return r < 0 ? r : sd_bus_message_exit_container(m);
}

auto Bt::on_signal(sd_bus_message* const m, void* const data, sd_bus_error* /*error*/) -> int {
    auto&       self   = *static_cast<Bt*>(data);
    const auto  member = std::string_view(sd_bus_message_get_member(m));
    const auto* path   = (const char*)nullptr;
    auto        r      = 0;
    if(member == "NameOwnerChanged") {
        const auto *name = (const char*)nullptr, *old = (const char*)nullptr, *now = (const char*)nullptr;
        if(sd_bus_message_read(m, "sss", &name, &old, &now) >= 0 && std::string_view(name) == bluez_name) {
            self.on_name_owner(now);
        }
        return 0;
    }
    if(!self.bluez) {
        return 0; // its objects are not read yet: GetManagedObjects' answer has this already
    }
    if(member == "InterfacesAdded") {
        if((r = sd_bus_message_read(m, "o", &path)) >= 0 && (r = self.read_ifaces(m, path)) >= 0) {
            self.object_changed(path);
        }
    } else if(member == "InterfacesRemoved") {
        auto** ifaces = (char**)nullptr;
        if((r = sd_bus_message_read(m, "o", &path)) >= 0 && (r = sd_bus_message_read_strv(m, &ifaces)) >= 0) {
            for(auto** i = ifaces; i != nullptr && *i != nullptr; i += 1) {
                const auto iface = std::string_view(*i);
                if(iface == device_if) {
                    // not ours: maybe bluetoothd stopping (list_hold_s)
                    if(const auto it = self.objects.find(path); !self.removing.erase(path) && it != self.objects.end() && it->second.paired &&
                                                                self.list_held == 0) {
                        self.list_held = ticks_ns();
                    }
                    self.objects.erase(path);
                } else if(const auto it = self.objects.find(path); iface == battery_if && it != self.objects.end()) {
                    it->second.battery.reset();
                } else if(iface == adapter_if && self.adapter == path) {
                    LOG_WARN(logger, "bt: adapter {} is gone", path);
                    self.lost();
                    self.bluez = true; // still there; an adapter may come back (InterfacesAdded)
                }
                free(*i);
            }
            free(ifaces);
            self.update_devices();
        }
    } else if(member == "PropertiesChanged") {
        path            = sd_bus_message_get_path(m);
        const auto* ifc = (const char*)nullptr;
        if(!self.objects.contains(path) && self.adapter != path) {
            return 0;
        }
        if((r = sd_bus_message_read(m, "s", &ifc)) >= 0 && (r = self.read_props(m, path, ifc)) >= 0) {
            auto** gone = (char**)nullptr;
            if((r = sd_bus_message_read_strv(m, &gone)) >= 0) {
                for(auto** g = gone; g != nullptr && *g != nullptr; g += 1) {
                    if(std::string_view(*g) == "Name" && std::string_view(ifc) == device_if) {
                        self.objects[path].name.clear();
                    }
                    free(*g);
                }
                free(gone);
            }
            self.object_changed(path);
        }
    }
    if(r < 0) {
        LOG_ERROR(logger, "bt: {}: bad signal: {}", member, strerror(-r));
    }
    return 0;
}

// a device appeared or changed: the paired list, a scan's finds, the device a pairing looks for
auto Bt::object_changed(const std::string& path) -> void {
    update_devices();
    const auto it = objects.find(path);
    if(it == objects.end() || !it->second.device) {
        return;
    }
    const auto& o = it->second;
    if(op == Op::scan && discovering && !o.name.empty() && !o.connected) {
        // named, not connected (a connected keyboard is the paired one). again when its name / icon / UUIDs change
        const auto kind = o.icon == "input-keyboard" ? "keyboard" : o.icon.starts_with("input-") || o.hid ? "input" : "other";
        const auto f    = Found{o.addr, kind, o.name};
        if(const auto i = std::ranges::find(found, o.addr, &Found::addr); i == found.end()) {
            LOG_INFO(logger, "bt: found {} {} {}", f.addr, f.kind, f.name);
            found.push_back(f);
        } else {
            *i = f;
        }
    }
    if(op == Op::pair && step == PairStep::rescan && same_addr(o.addr, pair_addr)) {
        LOG_INFO(logger, "bt: {} is there again", o.addr);
        pair_path = path;
        stop_discovery();
        pair_now();
    }
}

auto Bt::path_of(const std::string& addr) const -> const std::string* {
    const auto it = std::ranges::find_if(objects, [&](const auto& o) { return o.second.device && same_addr(o.second.addr, addr); });
    return it != objects.end() ? &it->first : nullptr;
}

auto Bt::update_devices() -> void {
    if(!bluez || adapter.empty() || list_held != 0) {
        return; // the last list stays
    }
    devices.clear();
    for(const auto& [path, o] : objects) {
        if(o.device && o.paired) {
            devices.push_back({o.addr, !o.alias.empty() ? o.alias : !o.name.empty() ? o.name : o.addr});
        }
    }
}

auto Bt::preempt() -> bool {
    if(op == Op::remove) {
        return false;
    }
    stop();
    result = Result::none;
    name.clear();
    reason.clear();
    return true;
}

auto Bt::end_op() -> void {
    op              = Op::none;
    discovery_retry = 0;
    gen += 1;
}

auto Bt::fail(const char* const why) -> void {
    LOG_WARN(logger, "bt: {} failed: {}", op_names[size_t(op)], why);
    result = Result::failed;
    reason = why;
    name   = op == Op::pair ? target : std::string();
    stop_discovery();
    end_op();
}

auto Bt::power_on(std::function<void()> then) -> void {
    if(powered) {
        then();
        return;
    }
    LOG_INFO(logger, "bt: powering on {}", adapter);
    set_prop(adapter, adapter_if, "Powered", true, [this, g = gen, then = std::move(then)](sd_bus_message*, const std::string& error) {
        if(g != gen) {
            return;
        }
        if(!error.empty()) {
            LOG_ERROR(logger, "bt: power on: {}", error);
            fail("nobluetooth");
            return;
        }
        powered = true;
        then();
    });
}

auto Bt::start_discovery(const uint64_t g) -> void {
    call(adapter, adapter_if, "StartDiscovery", [this, g](sd_bus_message*, const std::string& error) {
        if(error.starts_with("org.bluez.Error.InProgress") && g == gen) {
            // our last StopDiscovery is still going (a scan stopped just before): again shortly (update())
            LOG_INFO(logger, "bt: StartDiscovery: in progress, again in {} s", discovery_retry_s);
            discovery_retry = ticks_ns();
            return;
        }
        if(!error.empty()) {
            LOG_ERROR(logger, "bt: StartDiscovery: {}", error);
            if(g == gen) {
                fail(op == Op::pair ? "failed" : "nobluetooth");
            }
            return;
        }
        if(g != gen) {
            call(adapter, adapter_if, "StopDiscovery", {}); // stopped meanwhile
            return;
        }
        LOG_INFO(logger, "bt: discovering");
        discovering = true;
    });
}

auto Bt::stop_discovery() -> void {
    if(!std::exchange(discovering, false) || !ready()) {
        return;
    }
    call(adapter, adapter_if, "StopDiscovery", [](sd_bus_message*, const std::string& error) {
        if(!error.empty()) {
            LOG_WARN(logger, "bt: StopDiscovery: {}", error);
        }
    });
}

auto Bt::start_scan() -> void {
    ensure(preempt());
    found.clear();
    if(!ready()) {
        op = Op::scan;
        fail("nobluetooth");
        return;
    }
    LOG_INFO(logger, "bt: scan");
    op      = Op::scan;
    started = ticks_ns();
    gen += 1;
    // LE and BR/EDR (no filter). pairable: as bluetoothctl's "pairable on"
    power_on([this, g = gen] {
        set_prop(adapter, adapter_if, "Pairable", true, {});
        start_discovery(g);
    });
}

auto Bt::start_pair(const std::string& addr) -> void {
    ensure(preempt());
    const auto* const path = ready() ? path_of(addr) : nullptr;
    const auto        it   = std::ranges::find_if(found, [&](const Found& f) { return same_addr(f.addr, addr); });
    target                 = it != found.end() ? it->name : path != nullptr && !objects.at(*path).name.empty() ? objects.at(*path).name : addr;
    op                     = Op::pair;
    gen += 1;
    started   = ticks_ns();
    pair_addr = addr;
    pair_path = path != nullptr ? *path : std::string();
    if(!ready()) {
        fail("nobluetooth");
        return;
    }
    if(path == nullptr) {
        LOG_WARN(logger, "bt: {} is not known to bluetoothd", addr);
        fail("failed");
        return;
    }
    LOG_INFO(logger, "bt: pair {} {}", addr, target);
    power_on([this, g = gen] {
        if(const auto it = objects.find(pair_path); it == objects.end()) {
            LOG_WARN(logger, "bt: {} is gone", pair_addr);
            fail("failed");
            return;
        } else if(!it->second.paired) {
            pair_now();
            return;
        }
        // paired here before (it forgot this host): the old keys go, the device object with them, so it is looked for again
        LOG_INFO(logger, "bt: {} was paired before: removing its keys", pair_addr);
        step = PairStep::unpair;
        remove_device(pair_path, [this, g](sd_bus_message*, const std::string& error) {
            if(g != gen) {
                return;
            }
            if(!error.empty()) {
                LOG_ERROR(logger, "bt: RemoveDevice: {}", error);
                fail("failed");
                return;
            }
            step    = PairStep::rescan;
            started = ticks_ns();
            pair_path.clear();
            start_discovery(g); });
    });
}

// Just Works: the agent accepts. trusted (once bonded): bluetoothd connects it whenever it advertises
auto Bt::pair_now() -> void {
    step    = PairStep::pairing;
    started = ticks_ns();
    call(pair_path, device_if, "Pair", [this, g = gen](sd_bus_message*, const std::string& error) {
        if(g != gen) {
            return;
        }
        if(!error.empty() && !error.starts_with("org.bluez.Error.AlreadyExists")) {
            LOG_WARN(logger, "bt: Pair: {}", error);
            fail("failed");
            return;
        }
        step = PairStep::trust;
        set_prop(pair_path, device_if, "Trusted", true, [this, g](sd_bus_message*, const std::string& error) {
            if(g != gen) {
                return;
            }
            if(!error.empty()) {
                LOG_WARN(logger, "bt: Trusted: {}", error); // paired all the same, but bluetoothd will not connect it by itself
            }
            paired_ok();
        }); }, {}, pair_timeout_us);
}

// one keyboard at a time: the others go once this one is paired
auto Bt::paired_ok() -> void {
    LOG_INFO(logger, "bt: paired {} {}", pair_addr, target);
    result = Result::paired;
    name   = target;
    for(const auto& [path, o] : objects) {
        if(o.device && o.paired && path != pair_path) {
            LOG_INFO(logger, "bt: removing {} {}", o.addr, o.name);
            remove_device(path, [a = o.addr](sd_bus_message*, const std::string& error) {
                if(!error.empty()) {
                    LOG_ERROR(logger, "bt: RemoveDevice {}: {}", a, error);
                }
            });
        }
    }
    end_op();
}

auto Bt::start_remove(const std::string& addr) -> void {
    ensure(preempt());
    if(!ready()) {
        op = Op::remove;
        fail("nobluetooth");
        return;
    }
    const auto* const path = path_of(addr);
    if(path == nullptr) {
        LOG_WARN(logger, "bt: remove {}: not known to bluetoothd", addr);
        return;
    }
    LOG_INFO(logger, "bt: remove {}", addr);
    op      = Op::remove;
    started = ticks_ns();
    gen += 1;
    remove_device(*path, [this, g = gen, addr](sd_bus_message*, const std::string& error) {
        if(g != gen) {
            return;
        }
        if(!error.empty()) {
            LOG_ERROR(logger, "bt: RemoveDevice {}: {}", addr, error);
        } else {
            LOG_INFO(logger, "bt: removed {}", addr);
        }
        end_op(); });
}

auto Bt::stop() -> void {
    if(op != Op::scan && op != Op::pair) {
        return;
    }
    LOG_INFO(logger, "bt: {} stopped", op_names[size_t(op)]);
    if(op == Op::pair && step == PairStep::pairing && ready()) {
        call(pair_path, device_if, "CancelPairing", {});
    }
    stop_discovery();
    end_op();
}

auto Bt::update() -> void {
    if(list_held != 0 && secs_since(list_held) > list_hold_s) {
        list_held = 0;
        update_devices();
    }
    if(op == Op::none) {
        return;
    }
    if(discovery_retry != 0 && secs_since(discovery_retry) > discovery_retry_s) {
        discovery_retry = 0;
        start_discovery(gen);
    }
    const auto t = secs_since(started);
    if(op == Op::scan && t > scan_s) {
        LOG_INFO(logger, "bt: scan done ({} found)", found.size());
        stop_discovery();
        end_op();
    } else if(op == Op::pair && step == PairStep::rescan && t > rescan_s) {
        LOG_WARN(logger, "bt: {} not seen again", pair_addr);
        fail("failed");
    } else if(t > timeout_s) {
        LOG_WARN(logger, "bt: {} took too long", op_names[size_t(op)]);
        if(op == Op::remove) {
            end_op();
            return;
        }
        if(op == Op::pair && step == PairStep::pairing) {
            call(pair_path, device_if, "CancelPairing", {});
        }
        fail("timeout");
    }
}

auto Bt::start_battery(const std::string& addr) -> bool {
    battery = Battery{.addr = addr};
    battery_gen += 1;
    battery_after_load = false;
    if(loading) {
        // at the app's start (a keyboard connected already): asked once bluetoothd's objects are read
        battery.pending    = true;
        battery_after_load = true;
        return true;
    }
    return query_battery();
}

// the level of battery.addr: from its Battery1, else asked. false: no answer will come
auto Bt::query_battery() -> bool {
    const auto& addr = battery.addr;
    const auto* const path = ready() ? path_of(addr) : nullptr;
    if(path == nullptr) {
        battery.pending = false;
        return false;
    }
    if(const auto& o = objects.at(*path); o.battery) {
        LOG_INFO(logger, "bt: battery {} {}%", addr, *o.battery);
        battery.percent = o.battery;
        battery.pending = false;
        return true;
    }
    // Battery1 normally comes ~0.09 s before the input device; asked in case its signal is still on the way
    battery.pending = true;
    const auto ok   = call(*path, props_if, "Get", [this, g = battery_gen](sd_bus_message* const m, const std::string& error) {
        if(g != battery_gen) {
            return;
        }
        battery.pending = false;
        auto v          = uint8_t(0);
        if(!error.empty()) {
            LOG_INFO(logger, "bt: battery {}: none ({})", battery.addr, error);
        } else if(sd_bus_message_read(m, "v", "y", &v) >= 0 && v <= 100) {
            LOG_INFO(logger, "bt: battery {} {}%", battery.addr, v);
            battery.percent = v;
        } }, [](sd_bus_message* const m) { return sd_bus_message_append(m, "ss", battery_if, "Percentage"); }, battery_timeout_us);
    if(!ok) {
        battery.pending = false;
    }
    return ok;
}

// bluetoothd's objects read, or known not to be there
auto Bt::loaded() -> void {
    loading = false;
    if(std::exchange(battery_after_load, false)) {
        query_battery();
    }
}

// the agent (NoInputNoOutput): bluetoothd asks it during our pairings. Just Works is accepted; a PIN or a passkey
// to enter (legacy pairing) is not supported. only root (bluetoothd) may call it (the system bus's policy)
auto Bt::on_agent(sd_bus_message* const m, void* /*self*/, sd_bus_error* /*error*/) -> int {
    const auto* const iface  = sd_bus_message_get_interface(m);
    const auto* const member = sd_bus_message_get_member(m);
    if(iface == nullptr || member == nullptr || std::string_view(iface) != "org.bluez.Agent1") {
        return 0;
    }
    const auto mem = std::string_view(member);
    LOG_INFO(logger, "bt: agent: {}", mem);
    if(mem == "RequestPinCode" || mem == "RequestPasskey") {
        return sd_bus_reply_method_errorf(m, "org.bluez.Error.Rejected", "no PIN / passkey entry");
    }
    if(mem == "Release" || mem == "DisplayPinCode" || mem == "DisplayPasskey" || mem == "RequestConfirmation" || mem == "RequestAuthorization" ||
       mem == "AuthorizeService" || mem == "Cancel") {
        return sd_bus_reply_method_return(m, nullptr);
    }
    return 0;
}

Bt::~Bt() {
    if(bus != nullptr) {
        sd_bus_close_unref(bus);
    }
}
