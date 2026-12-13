#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Generate Native/Cores/Libretro/openemu_libretro_controls.h: every OpenEmu logical
control name mapped to a libretro RetroPad button or analog half-axis, from systems.json.

    python3 Scripts/gen-libretro-controls.py [--check]
"""
import json, pathlib, re, sys

root = pathlib.Path(__file__).resolve().parent.parent
systems = json.loads((root / "Resources/systems.json").read_text())
output = root / "Native/Cores/Libretro/openemu_libretro_controls.h"

B, Y, SELECT, START, UP, DOWN, LEFT, RIGHT, A, X, L, R, L2, R2, L3, R3 = range(16)
# Analog half-axes: (stick, axis, negative). libretro X runs left to right, Y top to bottom.
STICK = {"Up": (1, True), "Down": (1, False), "Left": (0, True), "Right": (0, False)}
def left(direction):
    axis, negative = STICK[direction]
    return ("stick", 0, axis, negative)
def right(direction):
    axis, negative = STICK[direction]
    return ("stick", 1, axis, negative)
# Systems whose "Analog" controls are a real stick (others mean a d-pad style pad).
ANALOG_STICK = {"N64", "PSP", "DC"}

# Systems whose buttons do not follow plain RetroPad names (libretro core conventions).
SPECIAL = {
    # Mega Drive six-button pad (ClownMDEmu).
    "genesis": {"A": Y, "B": B, "C": A, "X": L, "Y": X, "Z": R, "Mode": SELECT},
    # Master System, Game Gear, SG-1000: buttons 1 and 2.
    "sms": {"A": B, "B": A, "1": B, "2": A, "Pause": START},
    # PC Engine / PC-FX (Beetle): I..VI.
    "pce": {"1": A, "2": B, "3": Y, "4": X, "5": L, "6": R, "Run": START, "Mode": L2},
    "psx": {"Cross": B, "Circle": A, "Square": Y, "Triangle": X, "L1": L, "R1": R,
            "L2": L2, "R2": R2, "L3": L3, "R3": R3, "AnalogMode": SELECT},
    "ngp": {"A": B, "B": A, "Option": START},
    "ws": {"X1": UP, "X2": RIGHT, "X3": DOWN, "X4": LEFT, "Y1": L, "Y2": R, "Y3": L2, "Y4": R2,
           "Sound": SELECT},
    "lynx": {"Option1": L, "Option2": R},
    "pm": {"C": R, "Shake": L, "Power": SELECT, "Menu": START},
    "3do": {"A": Y, "B": B, "C": A, "P": START, "X": SELECT},
    "7800": {"Fire1": B, "Fire2": A, "Pause": START, "Reset": X, "LeftDiff": L, "RightDiff": R},
    "2600": {"Fire1": B, "Fire": B, "Reset": START, "LeftDiffA": L, "LeftDiffB": L2,
             "RightDiffA": R, "RightDiffB": R2, "ColorBW": Y},
    "fds": {"ChangeSide": L},
    # Mupen64Plus-Next: C buttons on the right stick (its default layout).
    "n64": {"A": B, "B": Y, "Z": L2, "L": L, "R": R, "Start": START,
            "DPadUp": UP, "DPadDown": DOWN, "DPadLeft": LEFT, "DPadRight": RIGHT,
            "CUp": right("Up"), "CDown": right("Down"), "CLeft": right("Left"),
            "CRight": right("Right")},
    # PPSSPP: PlayStation face-button positions.
    "psp": {"Cross": B, "Circle": A, "Square": Y, "Triangle": X, "L1": L, "R1": R},
    # Flycast: Dreamcast face buttons by position; triggers are analog L2/R2.
    "dc": {"A": B, "B": A, "X": Y, "Y": X, "L": L2, "R": R2},
    # Beetle Saturn: the RetroPad positions of its default pad map; L/R are the L2/R2 triggers.
    "saturn": {"A": B, "B": A, "C": R, "X": Y, "Y": X, "Z": L, "L": L2, "R": R2,
               "AnalogMode": SELECT},
    "arcade": {"1": B, "2": A, "3": Y, "4": X, "5": L, "6": R, "InsertCoin": SELECT,
               "P1Start": START, "Service": L2, "UIConfigure": R3},
}
FAMILY = {"Genesis": "genesis", "SegaCD": "genesis", "Sega32X": "genesis", "SMS": "sms",
          "GG": "sms", "SG1000": "sms", "PCE": "pce", "PCECD": "pce", "PCFX": "pce", "PSX": "psx",
          "NGP": "ngp", "WS": "ws", "Lynx": "lynx", "PM": "pm", "3DO": "3do", "7800": "7800",
          "2600": "2600", "FDS": "fds", "Arcade": "arcade", "N64": "n64", "PSP": "psp", "DC": "dc",
          "Saturn": "saturn"}
GENERIC = {"Up": UP, "Down": DOWN, "Left": LEFT, "Right": RIGHT, "Start": START, "Run": START,
           "Pause": START, "Select": SELECT, "Mode": SELECT, "Option": SELECT, "A": A, "B": B,
           "X": X, "Y": Y, "L": L, "R": R, "TriggerLeft": L, "TriggerRight": R, "L1": L, "R1": R,
           "L2": L2, "R2": R2, "L3": L3, "R3": R3, "C": R, "Z": R, "Fire": B, "Fire1": B,
           "Fire2": A, "Action": B, "Jump": A, "1": B, "2": A, "3": Y, "4": X, "5": L, "6": R}
SPLIT = re.compile(r"^OE(?P<system>[A-Za-z0-9]+?)(?:Button|Joystick|Analog|UI)(?P<name>.+)$")

def names(system):
    found = set(system.get("controller", {}).get("controlPositions", {}))
    for group in system.get("controls") or []:
        if isinstance(group, dict):
            for key in ("identifier", "id", "name"):
                if isinstance(group.get(key), str):
                    found.add(group[key])
    return sorted(n for n in found if n.startswith("OE"))

rows = {}
for system in systems:
    for name in names(system):
        match = SPLIT.match(name)
        if not match:
            continue
        prefix, button = match["system"], match["name"]
        table = SPECIAL.get(FAMILY.get(prefix, ""), {})
        if prefix in ANALOG_STICK and "Analog" in name:
            if button in STICK:
                rows[name] = left(button)
                continue
            # Analog triggers (Dreamcast L/R) are buttons the bridge also reports as analog.
        value = table.get(button, GENERIC.get(button))
        if value is None and button.startswith("C") and button[1:] in ("Up", "Down", "Left", "Right"):
            value = {"Up": X, "Down": A, "Left": Y, "Right": B}[button[1:]]
        if value is not None:
            rows[name] = value

def entry(name, value):
    if isinstance(value, tuple):
        _, stick, axis, negative = value
        return f'    {{"{name}", 0u, {stick}, {axis}, {int(negative)}}},'
    return f'    {{"{name}", {value}u, -1, 0, 0}},'

lines = ["/* Generated by Scripts/gen-libretro-controls.py from systems.json; do not edit. */",
         "/* SPDX-License-Identifier: BSD-3-Clause */", "#pragma once", "",
         "/* A RetroPad button id, or (stick >= 0) one half of a stick axis. */",
         "typedef struct OELibretroControl {",
         "    const char *name;", "    unsigned id;", "    signed char stick, axis, negative;",
         "} OELibretroControl;", "",
         "static const OELibretroControl oe_libretro_controls[] = {"]
lines += [entry(name, value) for name, value in sorted(rows.items())]
lines += ["};", ""]
text = "\n".join(lines)
if "--check" in sys.argv:
    if not output.exists() or output.read_text() != text:
        sys.exit("openemu_libretro_controls.h is stale; run Scripts/gen-libretro-controls.py")
else:
    output.write_text(text)
    print(f"{len(rows)} controls")
