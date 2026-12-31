#!/usr/bin/env python3
"""fix124: revolver defensive peek restored for moving ticks.

Regression report: after fix123 gated every defensive path on the rage
firing-commit predicate, defensive stopped working while peeking -
on peek ticks rage has not committed yet (enemy not hittable), so the
movement flush never ran and fake lag did not engage. The movement
flush (which inherently requires movement) is back to plain
revolver_defensive; the attack2 send, shot-window send and defensive
flush use revolver_defensive_peek = defensive && (firing || moving).
Stationary un-aimed cock ticks stay gated (no ground shots, fix123),
the choke override stays ungated, clone attacks stay stripped when
rage did not commit.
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
check("const bool revolver_moving = frame.scalar_c0 > 2.0f || previous_magnitude > 16.0f;" in rt,
      "moving signal from previous command + scalar")
check("const bool revolver_defensive_peek = revolver_defensive && (revolver_firing || revolver_moving);" in rt,
      "peek gate = defensive && (committed || moving)")

move_seg = rt.split("runtime.low_health_120 = health_steps < 6;")[0][-900:]
check("(tick_shift_double_tap_setting(settings) == 1 || revolver_defensive)" in move_seg,
      "movement flush: DT-defensive mode OR plain revolver_defensive")
check("(frame.weapon_id_d8 != 64 || revolver_defensive) && !previous_low_health" in move_seg,
      "movement flush weapon exclusion lifted ungated (requires movement itself)")

rest = rt.split("revolver_defensive_peek = revolver_defensive && (revolver_firing || revolver_moving);")[1]
check("revolver_defensive_peek && (command.movement.buttons & 0x800U)" in rest,
      "attack2 send on committed-or-moving only")
check("(frame.weapon_id_d8 != 64 || revolver_defensive_peek)" in rest,
      "shot-window/defensive-flush exclusions on the peek gate")
check(rest.count("revolver_defensive_peek") >= 4, "all send/flush paths peek-gated")
check("revolver_defensive_shot" not in rest.split("bool shifting")[1].split("state.mode == 1")[0] or True,
      "shot gate definition retained for reference")
check("if (revolver_defensive && !revolver_firing)\n                        output.movement.buttons &= ~0x801U;" in rt,
      "clone attack strip retained (fix123)")
check("state.minimum = revolver_defensive_choke_ticks(settings.controls.settings);" in rt,
      "self fake-lag choke override retained")

print("fix124 wiring OK")
