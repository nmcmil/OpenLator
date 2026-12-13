#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Real touches for Scripts/test-native-real-touch.sh.

Drives a headless Mutter's virtual touchscreen through its RemoteDesktop D-Bus
API (a screen-cast stream of the monitor gives the touch coordinate space), so
the app receives genuine wl_touch events, one sequence per finger.

  touch-inject.py scale BUS SCALE   set the virtual monitor's scale
  touch-inject.py run BUS DIR       serve the app's touch commands (DIR/cmd-N.json)

events.json lists every core edge the touches should cause, with the
CLOCK_MONOTONIC time the touch was sent; the app matches them against what its
core received.
"""
import json
import os
import sys
import time

from gi.repository import Gio, GLib


def connect(address):
    flags = Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION
    return Gio.DBusConnection.new_for_address_sync(address, flags, None, None)


def call(bus, name, path, iface, method, args=None, reply=None, timeout=10000):
    return bus.call_sync(name, path, iface, method, args, GLib.VariantType(reply) if reply else None,
                         Gio.DBusCallFlags.NONE, timeout, None)


def wait_name(bus, name, seconds=60):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        owned = call(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                     "NameHasOwner", GLib.Variant("(s)", (name,)), "(b)")[0]
        if owned:
            return
        time.sleep(0.2)
    sys.exit(f"touch-inject: {name} never appeared")


def set_scale(bus, scale):
    name = "org.gnome.Mutter.DisplayConfig"
    wait_name(bus, name)
    serial, monitors, _logical, _props = call(bus, name, "/org/gnome/Mutter/DisplayConfig", name, "GetCurrentState",
                                              None, "(ua((ssss)a(siiddada{sv})a{sv})a(iiduba(ssss)a{sv})a{sv})")
    spec, modes, _ = monitors[0]
    mode = next(m for m in modes if m[6].get("is-current")) if any(m[6].get("is-current") for m in modes) else modes[0]
    if scale not in [round(s, 3) for s in mode[5]]:
        sys.exit(f"touch-inject: scale {scale} not supported for {mode[1]}x{mode[2]} (supported {list(mode[5])})")
    logical = [(0, 0, float(scale), 0, True, [(spec[0], mode[0], {})])]
    call(bus, name, "/org/gnome/Mutter/DisplayConfig", name, "ApplyMonitorsConfig",
         GLib.Variant("(uua(iiduba(ssa{sv}))a{sv})", (serial, 1, logical, {})))
    print(f"touch-inject: monitor {spec[0]} {mode[1]}x{mode[2]} at scale {scale}", flush=True)


class Touchscreen:
    def __init__(self, bus, factor):
        self.bus, self.factor = bus, factor
        rd = "org.gnome.Mutter.RemoteDesktop"
        sc = "org.gnome.Mutter.ScreenCast"
        wait_name(bus, rd)
        wait_name(bus, sc)
        self.session = call(bus, rd, "/org/gnome/Mutter/RemoteDesktop", rd, "CreateSession", None, "(o)")[0]
        session_id = call(bus, rd, self.session, "org.freedesktop.DBus.Properties", "Get",
                          GLib.Variant("(ss)", (rd + ".Session", "SessionId")), "(v)")[0]
        cast = call(bus, sc, "/org/gnome/Mutter/ScreenCast", sc, "CreateSession",
                    GLib.Variant("(a{sv})", ({"remote-desktop-session-id": GLib.Variant("s", session_id)},)), "(o)")[0]
        self.stream = call(bus, sc, cast, sc + ".Session", "RecordMonitor",
                           GLib.Variant("(sa{sv})", ("", {})), "(o)")[0]
        call(bus, rd, self.session, rd + ".Session", "Start")
        time.sleep(0.5)

    def _send(self, method, args):
        call(self.bus, "org.gnome.Mutter.RemoteDesktop", self.session, "org.gnome.Mutter.RemoteDesktop.Session",
             method, args)

    def down(self, slot, x, y):
        t = time.monotonic_ns()
        self._send("NotifyTouchDown", GLib.Variant("(sudd)", (self.stream, slot, x * self.factor, y * self.factor)))
        return t

    def move(self, slot, x, y):
        t = time.monotonic_ns()
        self._send("NotifyTouchMotion", GLib.Variant("(sudd)", (self.stream, slot, x * self.factor, y * self.factor)))
        return t

    def up(self, slot):
        t = time.monotonic_ns()
        self._send("NotifyTouchUp", GLib.Variant("(u)", (slot,)))
        return t


def wait_for(directory, name, what):
    path = os.path.join(directory, name)
    deadline = time.monotonic() + 180
    while not os.path.exists(path):
        if time.monotonic() > deadline:
            sys.exit(f"touch-inject: the app never published {what}")
        time.sleep(0.1)
    return json.load(open(path))


def scenarios(screen, parts, directory):
    a, b = parts["a"], parts["b"]
    dx, dy, dr = parts["dpad"]
    pad = {"Left": (dx - dr * 0.6, dy), "Right": (dx + dr * 0.6, dy),
           "Up": (dx, dy - dr * 0.6), "Down": (dx, dy + dr * 0.6)}
    expect = []

    def want(scenario, control, pressed, t):
        expect.append({"scenario": scenario, "control": control, "pressed": pressed, "t": t})

    def tap(scenario, point, control, hold, gap, slot=0):
        want(scenario, control, True, screen.down(slot, *point))
        time.sleep(hold)
        want(scenario, control, False, screen.up(slot))
        time.sleep(gap)

    time.sleep(1.0)
    # 1. Tap A.
    for _ in range(5):
        tap("tap A", a, "A", 0.1, 0.2)
    # 2. Hold the D-pad and A together (two fingers, two sequences).
    for _ in range(3):
        want("hold D-pad + A", "Right", True, screen.down(0, *pad["Right"]))
        time.sleep(0.06)
        want("hold D-pad + A", "A", True, screen.down(1, *a))
        time.sleep(0.3)
        want("hold D-pad + A", "A", False, screen.up(1))
        time.sleep(0.06)
        want("hold D-pad + A", "Right", False, screen.up(0))
        time.sleep(0.2)
    # 3. Slide across the D-pad: one finger, Left -> Up -> Right -> Down, with
    # small moves inside each direction (update events that change nothing).
    order = ["Left", "Up", "Right", "Down"]
    for _ in range(3):
        previous = None
        for i, direction in enumerate(order):
            x, y = pad[direction]
            t = screen.down(0, x, y) if i == 0 else screen.move(0, x, y)
            if previous:
                want("slide D-pad", previous, False, t)
            want("slide D-pad", direction, True, t)
            for k in range(3):
                time.sleep(0.016)
                screen.move(0, x + (k - 1) * 1.5, y + (1 - k) * 1.5)
            time.sleep(0.03)
            previous = direction
        want("slide D-pad", previous, False, screen.up(0))
        time.sleep(0.2)
    # 4. Rapid taps on A (about 12 a second).
    for _ in range(20):
        tap("rapid taps A", a, "A", 0.04, 0.04)
    # 5. Taps shorter than a frame: each must still reach the core.
    for _ in range(10):
        tap("sub-frame taps A", a, "A", 0.004, 0.06)
    # 6. Two thumbs drumming B and A, overlapping.
    for _ in range(8):
        want("drum B + A", "B", True, screen.down(0, *b))
        time.sleep(0.03)
        want("drum B + A", "A", True, screen.down(1, *a))
        time.sleep(0.03)
        want("drum B + A", "B", False, screen.up(0))
        time.sleep(0.03)
        want("drum B + A", "A", False, screen.up(1))
        time.sleep(0.03)
    time.sleep(0.5)
    tmp = os.path.join(directory, "events.json.tmp")
    json.dump({"expect": expect}, open(tmp, "w"))
    os.rename(tmp, os.path.join(directory, "events.json"))
    print(f"touch-inject: {len(expect)} expected edges sent", flush=True)


def run(bus, directory, factor):
    """Serves the app's commands in order: cmd-N.json -> cmd-N.done.

    {"tap": [x, y]}       one finger down and up (80 ms)
    {"scenarios": parts}  the measured touches; writes events.json
    {"end": true}         the last command
    """
    screen = None
    n = 1
    while True:
        command = wait_for(directory, f"cmd-{n}.json", f"command {n}")
        if screen is None:
            screen = Touchscreen(bus, factor)
        if "tap" in command:
            screen.down(0, *command["tap"])
            time.sleep(command.get("hold", 0.08))
            screen.up(0)
        elif "scenarios" in command:
            scenarios(screen, command["scenarios"], directory)
        if command.get("end"):
            # Ending the session removes the virtual touchscreen from the seat; a
            # client still handling the last touch then loses it with the device.
            time.sleep(2.0)
            return
        # Let the app see the touch's result before it is told the touch is done.
        time.sleep(0.15)
        open(os.path.join(directory, f"cmd-{n}.done"), "w").close()
        n += 1


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    bus = connect(sys.argv[2])
    if sys.argv[1] == "scale":
        set_scale(bus, int(sys.argv[3]))
    elif sys.argv[1] == "run":
        run(bus, sys.argv[3], float(os.environ.get("OE_TOUCH_STREAM_FACTOR", "1")))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
