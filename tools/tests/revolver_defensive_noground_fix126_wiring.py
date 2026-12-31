#!/usr/bin/env python3
"""fix126: revolver defensive no longer shoots into the ground.

User report: defensive works (peek/fake lag/shift all engage) but the
cheat keeps firing under itself. Logic (choke override, flush gates,
peek window) is untouched by this fix. The ground shots came from
dummy/generated shifted commands: they inherit attack bits from the
cock-hold/release commands, bypass per-command angle finalization
(runtime clones) or get anti-aim pitch-down angles in generated
angle processing (phase7), and then fire into the ground. Fix:
recharge dummies in the runtime never carry attack bits while the
revolver defensive is armed, and phase7 generated commands strip
attack1/attack2 while armed unless rage committed this command
(canonical firing predicate). The main command carries the real shot
exactly as before.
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
check("if (revolver_defensive)\n                        output.movement.buttons &= ~0x801U;" in rt,
      "runtime recharge dummies never carry attacks while defensive armed")
check("state.minimum = revolver_defensive_choke_ticks(settings.controls.settings);" in rt,
      "self fake-lag choke logic unchanged")
check("revolver_moving || revolver_shot_window_open" in rt,
      "peek gate (fix124/fix125) unchanged")
check("(frame.weapon_id_d8 != 64 || revolver_defensive_peek)" in rt,
      "defensive flush exclusions unchanged")

p7 = read("src/network/tick_shift_phase7.cpp")
seg = p7.split("generated.movement.buttons |= command.movement.buttons & 0x400000U;")[1]
seg = seg.split("generated.random_seed")[0]
check("settings.controls.settings.revolver_defensive_dt.value" in seg,
      "phase7 strip gated on the checkbox setting")
check("frame.weapon_id_d8 == 64" in seg, "phase7 strip gated on the revolver")
check("(frame.flags & 0x100000U)" in seg and "(frame.flags & 0x400U)" in seg and
      "(frame.flags & 2U)" in seg, "phase7 strip uses the canonical firing predicate")
check("generated.movement.buttons &= ~0x801U;" in seg,
      "phase7 generated commands strip attacks on un-aimed defensive ticks")
check(seg.index("generated.movement.buttons &= ~0x801U;") <
      p7.index("process_generated_angle_command"),
      "strip happens before generated angle processing")

print("fix126 wiring OK")
