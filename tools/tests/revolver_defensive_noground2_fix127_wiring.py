#!/usr/bin/env python3
"""fix127: main-command ground shots from the revolver defensive.

Fix126 stripped dummy/generated commands but the shots remained:
they come from the MAIN cock-complete release command. On a tick
rage did not commit (firing predicate false), anti-aim has already
stamped pitch-down (89) into the command in frame4, and the
defensive flush sends it as-is. Fix without touching defensive
logic: while the revolver defensive is armed, if the command
carries attack2, rage did not commit, and pitch is at the anti-aim
down maximum, drop attack2 from the main command only. Choke,
flush gates, peek window and committed shots are unchanged; the
fix126 clone strips remain.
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


rt = read("src/network/tick_shift_runtime.cpp")
check("if (revolver_defensive && !revolver_firing && (buttons_now & 0x800U) &&\n        command.angles[0] >= 88.9f)\n        command.movement.buttons &= ~0x800U;" in rt,
      "main-command attack2 dropped only for uncommitted pitch-down releases")
check("revolver_moving || revolver_shot_window_open" in rt, "peek gate unchanged (fix124/125)")
check("state.minimum = revolver_defensive_choke_ticks(settings.controls.settings);" in rt,
      "self fake-lag choke unchanged")
check("if (revolver_defensive)\n                        output.movement.buttons &= ~0x801U;" in rt,
      "runtime clone strip retained (fix126)")
check("(frame.weapon_id_d8 != 64 || revolver_defensive_peek)" in rt,
      "defensive flush exclusions unchanged")

p7 = read("src/network/tick_shift_phase7.cpp")
check("generated.movement.buttons &= ~0x801U;" in p7, "phase7 generated strip retained (fix126)")

print("fix127 wiring OK")
