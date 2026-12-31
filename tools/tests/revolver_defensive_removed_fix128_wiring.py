#!/usr/bin/env python3
"""fix128: custom revolver defensive double tap removed entirely.

User request after fix121-127 iterations: delete the revolver
defensive. Gone: Rage/Other checkbox + choke slider (0x52445601/
0x52445602), TickShiftSettings fields and registration, controls
helpers, every weapon-64 exclusion lift in tick_shift_runtime, the
self choke override, clone/generated attack strips, and the
pitch-down attack2 drop. Native tick shift for weapon 64 is
restored verbatim (hard exclusions). The separate fix122
"Predict defensive dt" lagcomp feature is NOT part of this removal
and stays.
"""
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]


def read(rel):
    return (ROOT / rel).read_text(errors="ignore")


def check(cond, msg):
    if not cond:
        print(f"FAIL: {msg}")
        sys.exit(1)
    print(f"ok: {msg}")


for rel in ["src/network/tick_shift_runtime.cpp", "src/network/tick_shift_phase7.cpp",
            "include/skeet/network/tick_shift_controls.hpp", "include/skeet/rage/settings.hpp",
            "src/rage/settings.cpp", "src/menu/rage_other_menu.cpp", "include/skeet/ui_catalog.hpp"]:
    text = read(rel)
    check("revolver_defensive" not in text and "52445601" not in text and "52445602" not in text,
          f"{rel}: no revolver defensive remnants")

rt = read("src/network/tick_shift_runtime.cpp")
check("frame.weapon_id_d8 != 64 && !previous_low_health" in rt,
      "movement flush native weapon-64 exclusion restored")
check("frame.weapon_id_d8 != 64 && (state.flags & 8U)" in rt,
      "shot-window native exclusion restored")
check("(state.flags & 4U) && frame.weapon_id_d8 != 64 &&" in rt,
      "defensive flush native exclusion restored")
check("revolver_defensive_peek" not in rt and "buttons_now" not in rt,
      "no peek-gate / pitch-drop remnants in runtime")
check("output.movement.buttons &= ~0x801U;" not in rt, "clone attack strip removed")
check("state.minimum = revolver_defensive_choke_ticks" not in rt, "choke override removed")

p7 = read("src/network/tick_shift_phase7.cpp")
check("generated.movement.buttons &= ~0x801U;" not in p7, "phase7 generated strip removed")

menu = read("src/menu/rage_other_menu.cpp")
check('checkbox(0x52445603, u"Predict defensive dt")' in menu,
      "Predict defensive dt (fix122) kept - separate feature")

print("fix128 wiring OK")
