#!/usr/bin/env python3
# A stand-in for bluetoothd (org.bluez) on the bus at $DBUS_SYSTEM_BUS_ADDRESS, for the app's Bt (sidecar/src/phone/bt.*):
#   python3 fake-bluez.py DEVICES.json [CALLS_LOG]
# One adapter (/org/bluez/hci0) and the devices of DEVICES.json, a list of
#   {"addr", "name" (absent: unnamed), "icon", "uuids", "paired", "connected",
#    "battery": level in Battery1 (absent: no Battery1),
#    "get": the answer to Properties.Get of Battery1.Percentage: a level / "error" / "late" (after 5 s),
#    "advertise": seconds after StartDiscovery when it is seen (absent: never; a removed device comes back this way;
#                 an unpaired one with it is not there until then),
#    "name_later": a Name it gets 0.3 s after it is seen,
#    "pair": "ok" (default: asks the agent RequestConfirmation first) / "fail" / "slow" (no answer until CancelPairing)}
# Each method call is appended to CALLS_LOG as a line "METHOD ARGS" (the test's check of what the app asked).
# org.bluez is owned last, so the objects are there when the app sees the name. SIGTERM: gone as bluetoothd goes
# (its devices' objects removed, then the adapter's, then the name).
import json
import os
import signal
import sys

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

ADAPTER, DEVICE, BATTERY = "org.bluez.Adapter1", "org.bluez.Device1", "org.bluez.Battery1"
PROPS, OM = "org.freedesktop.DBus.Properties", "org.freedesktop.DBus.ObjectManager"
HCI = "/org/bluez/hci0"

calls_log = sys.argv[2] if len(sys.argv) > 2 else None


def log(line):
    if calls_log:
        with open(calls_log, "a") as f:
            f.write(line + "\n")


def path_of(addr):
    return HCI + "/dev_" + addr.upper().replace(":", "_")


def error(name, msg=""):
    return dbus.exceptions.DBusException(msg or name, name=name)


class Device(dbus.service.Object):
    def __init__(self, conf):
        super().__init__()  # on the bus while bluetoothd knows it (add / remove)
        self.conf = conf
        self.path = path_of(conf["addr"])
        self.props = {"Address": conf["addr"].upper(), "Alias": conf.get("name", conf["addr"].replace(":", "-")),
                      "Icon": conf.get("icon", ""), "Paired": conf.get("paired", False), "Trusted": conf.get("paired", False),
                      "Connected": conf.get("connected", False), "UUIDs": dbus.Array(conf.get("uuids", []), signature="s")}
        if "name" in conf:
            self.props["Name"] = conf["name"]
        self.pairing = None  # (ok, err) of a Pair waiting
        self.added = False

    def ifaces(self):
        r = {DEVICE: dict(self.props)}
        if "battery" in self.conf:
            r[BATTERY] = {"Percentage": dbus.Byte(self.conf["battery"])}
        return r

    def add(self):
        if not self.added:
            self.add_to_connection(bus, self.path)
            self.added = True
            root.InterfacesAdded(self.path, self.ifaces())

    def remove(self):
        if self.added:
            root.InterfacesRemoved(self.path, list(self.ifaces().keys()))
            self.remove_from_connection()
            self.added = False

    def set(self, key, value):
        self.props[key] = value
        self.PropertiesChanged(DEVICE, {key: value}, [])

    @dbus.service.signal(PROPS, signature="sa{sv}as")
    def PropertiesChanged(self, iface, changed, invalidated):
        pass

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v", async_callbacks=("ok", "err"))
    def Get(self, iface, prop, ok, err):
        log(f"Get {self.conf['addr']} {iface} {prop}")
        answer = self.conf.get("get", "error")
        if iface != BATTERY or prop != "Percentage" or answer == "error":
            err(error("org.freedesktop.DBus.Error.InvalidArgs", "no battery"))
        elif answer == "late":
            GLib.timeout_add(5000, lambda: ok(dbus.Byte(50)) and False)
        else:
            ok(dbus.Byte(answer))

    @dbus.service.method(PROPS, in_signature="ssv")
    def Set(self, iface, prop, value):
        log(f"Set {self.conf['addr']} {prop} {bool(value)}")
        self.set(prop, value)

    @dbus.service.method(DEVICE, async_callbacks=("ok", "err"))
    def Pair(self, ok, err):
        log(f"Pair {self.conf['addr']}")
        how = self.conf.get("pair", "ok")
        if how == "fail":
            GLib.timeout_add(200, lambda: err(error("org.bluez.Error.AuthenticationFailed")) and False)
        elif how == "slow":
            self.pairing = (ok, err)
        else:
            def done(*_):
                self.set("Paired", True)
                self.set("Bonded", True)
                ok()

            def refused(e):
                log(f"agent refused: {e.get_dbus_name()}")
                err(error("org.bluez.Error.AuthenticationRejected"))

            # Just Works with a NoInputNoOutput agent: bluetoothd asks it to confirm
            name, path = agent
            bus.get_object(name, path).RequestConfirmation(dbus.ObjectPath(self.path), dbus.UInt32(0), dbus_interface="org.bluez.Agent1",
                                                            reply_handler=done, error_handler=refused)

    @dbus.service.method(DEVICE)
    def CancelPairing(self):
        log(f"CancelPairing {self.conf['addr']}")
        if self.pairing:
            self.pairing[1](error("org.bluez.Error.AuthenticationCanceled"))
            self.pairing = None


class Adapter(dbus.service.Object):
    powered = False
    discovering = False
    stopping = False  # a StopDiscovery takes a moment (the controller's answer): StartDiscovery meanwhile is InProgress

    @dbus.service.method(PROPS, in_signature="ssv")
    def Set(self, iface, prop, value):
        log(f"Set adapter {prop} {bool(value)}")
        if prop == "Powered":
            Adapter.powered = bool(value)

    @dbus.service.method(ADAPTER)
    def StartDiscovery(self):
        log("StartDiscovery")
        if not Adapter.powered:
            raise error("org.bluez.Error.NotReady")
        if Adapter.stopping:
            log("StartDiscovery: InProgress")
            raise error("org.bluez.Error.InProgress", "Operation already in progress")
        Adapter.discovering = True
        for d in devices.values():
            if "advertise" in d.conf:
                GLib.timeout_add(int(d.conf["advertise"] * 1000), seen, d)

    @dbus.service.method(ADAPTER)
    def StopDiscovery(self):
        log("StopDiscovery")
        Adapter.discovering = False
        Adapter.stopping = True

        def stopped():
            Adapter.stopping = False
            return False
        GLib.timeout_add(150, stopped)

    @dbus.service.method(ADAPTER, in_signature="o")
    def RemoveDevice(self, path):
        d = next((d for d in devices.values() if d.path == path and d.added), None)
        log(f"RemoveDevice {d.conf['addr'] if d else path}")
        if not d:
            raise error("org.bluez.Error.DoesNotExist")
        d.props["Paired"] = d.props["Trusted"] = False
        d.remove()


def seen(d):
    # a known device (bluetoothd keeps it a while, a paired one always) is told by its RSSI again (cleared when discovery stops)
    if Adapter.discovering and d.added:
        d.set("RSSI", dbus.Int16(-60))
    elif Adapter.discovering:
        d.add()
        if "name_later" in d.conf:
            GLib.timeout_add(300, lambda: d.set("Name", d.conf["name_later"]) or d.set("Alias", d.conf["name_later"]) or False)
    return False


class Root(dbus.service.Object):
    @dbus.service.method(OM, out_signature="a{oa{sa{sv}}}")
    def GetManagedObjects(self):
        log("GetManagedObjects")
        objs = {HCI: {ADAPTER: {"Address": "00:00:00:00:00:AA", "Powered": Adapter.powered}}}
        for d in devices.values():
            if d.added:
                objs[d.path] = d.ifaces()
        return objs

    @dbus.service.signal(OM, signature="oa{sa{sv}}")
    def InterfacesAdded(self, path, ifaces):
        pass

    @dbus.service.signal(OM, signature="oas")
    def InterfacesRemoved(self, path, ifaces):
        pass


class AgentManager(dbus.service.Object):
    @dbus.service.method("org.bluez.AgentManager1", in_signature="os", sender_keyword="sender")
    def RegisterAgent(self, path, cap, sender):
        log(f"RegisterAgent {cap}")
        global agent
        agent = (sender, path)


dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.bus.BusConnection(os.environ["DBUS_SYSTEM_BUS_ADDRESS"])
agent = None
root = Root(bus, "/")
AgentManager(bus, "/org/bluez")
Adapter(bus, HCI)
with open(sys.argv[1]) as f:
    devices = {c["addr"]: Device(c) for c in json.load(f)}
for d in devices.values():
    if d.conf.get("paired") or d.conf.get("connected") or "advertise" not in d.conf:
        d.add()
name = dbus.service.BusName("org.bluez", bus)
loop = GLib.MainLoop()


def stop():
    for d in devices.values():
        d.remove()
    root.InterfacesRemoved(HCI, [ADAPTER])
    bus.flush()
    loop.quit()


try:
    from gi.repository import GLibUnix
    GLibUnix.signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, stop)
except ImportError:
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGTERM, stop)
loop.run()
