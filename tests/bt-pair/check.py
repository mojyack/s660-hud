#!/usr/bin/env python3
# check.py PORT DEVICES.json TMP: the steps of bt-pair (run.sh). starts and stops fake-bluez itself (bluetoothd coming and going)
import json
import os
import subprocess
import sys
import time
import urllib.request

port, devices_json, tmp = sys.argv[1:4]
fake_py = os.path.join(os.path.dirname(__file__), "..", "fake-bluez", "fake-bluez.py")
calls_path = os.path.join(tmp, "calls")
fake = None
failed = 0


def api(method, path, body=None):
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method, data=json.dumps(body).encode() if body is not None else None,
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=5) as r:
        return json.load(r)


def bt():
    return api("GET", "/state")["bt"]


def wait(what, cond, timeout=5.0):
    global failed
    end = time.time() + timeout
    while time.time() < end:
        try:
            if cond(bt()):
                print(f"ok: {what}")
                return True
        except OSError:
            pass
        time.sleep(0.05)
    print(f"FAILED: {what}: {json.dumps(bt(), ensure_ascii=False)}")
    failed += 1
    return False


def calls():
    try:
        with open(calls_path) as f:
            return f.read().splitlines()
    except FileNotFoundError:
        return []


def expect_calls(what, want):
    # want: the lines, in order, among the calls since the last check
    global failed, seen
    got = calls()[seen:]
    seen = len(calls())
    i = 0
    for line in got:
        if i < len(want) and line == want[i]:
            i += 1
    if i == len(want):
        print(f"ok: {what}")
    else:
        print(f"FAILED: {what}: wanted {want[i]!r} (in order: {want}), got {got}")
        failed += 1


def start_fake():
    global fake
    fake = subprocess.Popen([sys.executable, fake_py, devices_json, calls_path])


def stop_fake():
    fake.terminate()
    fake.wait()


def addrs(lst):
    return sorted(d["addr"].lower() for d in lst)


def found(b):
    return sorted((f["addr"].lower(), f["kind"], f["name"]) for f in b["found"])


seen = 0
try:
    wait("app up, no bluetoothd yet: the bus only", lambda b: b["can_pair"] and b["devices"] == [])
    api("POST", "/bt/scan")
    wait("scan without bluetoothd: nobluetooth", lambda b: b["op"] == "none" and b["result"] == "failed" and b["reason"] == "nobluetooth")

    start_fake()
    wait("bluetoothd comes: the paired list", lambda b: addrs(b["devices"]) == ["aa:00:00:00:00:01"])
    expect_calls("its objects read, the agent registered", ["GetManagedObjects", "RegisterAgent NoInputNoOutput"])

    api("POST", "/bt/scan")
    # the paired one too: not connected, advertising (it may have forgotten this host)
    want = [("aa:00:00:00:00:01", "keyboard", "Free3-C"), ("aa:00:00:00:00:11", "keyboard", "Free3-A"), ("aa:00:00:00:00:12", "input", "Mouse"), ("aa:00:00:00:00:13", "input", "Late HID"),
            ("aa:00:00:00:00:16", "other", "Speaker"), ("aa:00:00:00:00:17", "keyboard", "Slow")]
    wait("scan: named, not connected, kinds (a name coming later too)", lambda b: b["op"] == "scan" and found(b) == want)
    expect_calls("scan: powered on, pairable, discovery", ["Set adapter Powered True", "Set adapter Pairable True", "StartDiscovery"])
    time.sleep(0.5)
    if found(bt()) != want:
        print(f"FAILED: scan: nothing else comes: {found(bt())}")
        failed += 1

    api("POST", "/bt/pair", {"addr": "aa:00:00:00:00:16"})
    wait("pair fails", lambda b: b["op"] == "none" and b["result"] == "failed" and b["name"] == "Speaker" and b["reason"] == "failed")
    expect_calls("the scan stopped for it", ["StopDiscovery", "Pair aa:00:00:00:00:16"])
    if addrs(bt()["devices"]) != ["aa:00:00:00:00:01"]:
        print("FAILED: a failed pairing keeps the old one")
        failed += 1

    api("POST", "/bt/scan")
    wait("scan again", lambda b: b["op"] == "scan" and len(b["found"]) > 0)
    api("POST", "/bt/pair", {"addr": "aa:00:00:00:00:17"})
    wait("pairing runs", lambda b: b["op"] == "pair" and b["target"] == "Slow")
    time.sleep(0.3)
    api("DELETE", "/bt/scan")
    wait("pairing stopped", lambda b: b["op"] == "none" and b["result"] == "none")
    expect_calls("CancelPairing", ["Pair aa:00:00:00:00:17", "CancelPairing aa:00:00:00:00:17"])

    api("POST", "/bt/scan")
    wait("scan again", lambda b: b["op"] == "scan" and any(f["addr"].lower() == "aa:00:00:00:00:11" for f in b["found"]))
    api("POST", "/bt/pair", {"addr": "aa:00:00:00:00:11"})
    wait("paired; the old one removed", lambda b: b["op"] == "none" and b["result"] == "paired" and b["name"] == "Free3-A" and
         addrs(b["devices"]) == ["aa:00:00:00:00:11"])
    expect_calls("agent confirmed, trusted, the other removed",
                 ["Pair aa:00:00:00:00:11", "Set aa:00:00:00:00:11 Trusted True", "RemoveDevice aa:00:00:00:00:01"])
    if any(c.startswith("agent refused") for c in calls()):
        print("FAILED: the agent refused")
        failed += 1

    # from a scan, as on the phone: the scan's StopDiscovery is still going when the device is looked for again (InProgress)
    api("POST", "/bt/scan")
    wait("scan", lambda b: b["op"] == "scan" and any(f["addr"].lower() == "aa:00:00:00:00:11" for f in b["found"]))
    seen = len(calls())
    api("POST", "/bt/pair", {"addr": "aa:00:00:00:00:11"})
    wait("paired again (it forgot this host): old keys gone, found again", lambda b: b["op"] == "none" and b["result"] == "paired" and
         addrs(b["devices"]) == ["aa:00:00:00:00:11"])
    expect_calls("RemoveDevice, discovery (again after InProgress), Pair", ["StopDiscovery", "RemoveDevice aa:00:00:00:00:11", "StartDiscovery: InProgress",
                                                                          "StartDiscovery", "StopDiscovery", "Pair aa:00:00:00:00:11",
                                                   "Set aa:00:00:00:00:11 Trusted True"])

    api("POST", "/bt/scan")
    wait("scan", lambda b: b["op"] == "scan" and len(b["found"]) > 0)
    api("POST", "/bt/pair", {"addr": "aa:00:00:00:00:17"})
    wait("pairing runs", lambda b: b["op"] == "pair")
    stop_fake()
    wait("bluetoothd gone while pairing: nobluetooth, the paired list kept", lambda b: b["op"] == "none" and b["result"] == "failed" and
         b["reason"] == "nobluetooth" and addrs(b["devices"]) == ["aa:00:00:00:00:11"])
    api("DELETE", "/bt/devices/aa:00:00:00:00:11")
    wait("remove without bluetoothd: nobluetooth", lambda b: b["op"] == "none" and b["reason"] == "nobluetooth")

    start_fake()  # its own state again: Free3-C paired
    wait("bluetoothd back: no restart needed", lambda b: addrs(b["devices"]) == ["aa:00:00:00:00:01"])
    seen = len(calls())
    api("DELETE", "/bt/devices/aa:00:00:00:00:01")
    wait("removed", lambda b: b["op"] == "none" and b["devices"] == [] and b["result"] == "none")
    expect_calls("RemoveDevice", ["RemoveDevice aa:00:00:00:00:01"])
finally:
    if fake and fake.poll() is None:
        stop_fake()
sys.exit(1 if failed else 0)
