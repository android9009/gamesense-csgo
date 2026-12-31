#!/usr/bin/env python3
"""fix125: revolver defensive takes the postpone-window from the analysis.

Verified against the supplied write-up: update_tick_shift_command
(frame4) sets frame flag 0x04000000 when the charged shifted range
contains player_next_attack and covers weapon_next_attack - the
window in which a discharged shot registers despite the shift (for
the R8 tied to its postpone-fire timing). That flag now arms the
revolver defensive peek gate alongside rage-committed and moving, so
a stationary hold at a predicted peek can discharge when the window
opens instead of only while moving. Preamble field_33 stays
weapon-64-excluded exactly as before (analysis section 4), and
shot_command is assigned before the defensive send branch, keeping
the DT hit-chance path intact.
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


packet = read("src/network/packet_control.cpp")
check("if (upper >= timing.player_next_attack && lower < timing.player_next_attack &&\n                upper >= timing.weapon_next_attack)\n                frame.flags |= 0x04000000U;" in packet,
      "native postpone-window flag source intact (frame4)")

rt = read("src/network/tick_shift_runtime.cpp")
check("const bool revolver_shot_window_open = (frame.flags & 0x04000000U) != 0;" in rt,
      "runtime reads the window flag")
gate = rt.split("revolver_shot_window_open =")[1].split("bool shifting")[0]
check("revolver_firing || revolver_moving || revolver_shot_window_open" in gate,
      "peek gate = committed || moving || window-open")
check("revolver_defensive_peek && (command.movement.buttons & 0x800U)" in rt,
      "attack2 defensive send uses the peek gate")
check("state.shot_command =" in rt.split("revolver_defensive_peek &&")[0].rsplit("if (fire.", 1)[-1] or
      rt.index("state.shot_command =") < rt.index("revolver_defensive_peek &&"),
      "shot_command (DT hit chance) assigned before the defensive branch")
check("if (revolver_defensive && !revolver_firing)\n                        output.movement.buttons &= ~0x801U;" in rt,
      "clone attack strip retained")
check("state.minimum = revolver_defensive_choke_ticks(settings.controls.settings);" in rt,
      "self fake-lag choke retained")

move_seg = rt.split("runtime.low_health_120 = health_steps < 6;")[0][-900:]
check("(frame.weapon_id_d8 != 64 || revolver_defensive) && !previous_low_health" in move_seg,
      "movement flush unchanged (fix124)")

preamble = read("src/rage/preamble.cpp")
check("branch.field_33 = frame.weapon_id_d8 != 64 && (frame.flags & 0x4000000U);" in preamble,
      "preamble field_33 untouched for the revolver (analysis section 4)")

finish = read("src/client/entity_command_finish.cpp")
check("owner.state.revolver_delay" in finish, "postpone prediction untouched")

print("fix125 wiring OK")
