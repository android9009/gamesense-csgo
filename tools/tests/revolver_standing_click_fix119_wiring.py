#!/usr/bin/env python3
"""fix119: no predicted opportunity must not block the legacy R8 cock.

Regression: the fix115 gate suppressed the cycle whenever any_track was
set and should_start was false - which is also false for "no
opportunity predicted" (opportunity_tick == -1). Standing still holding
an angle with enemies elsewhere on the map (no case A-D viable) thus
never clicked again. Suppression now requires a concrete future
opportunity via revolver_cock_suppressed; the no-opportunity case falls
through to the verbatim legacy cycle.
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


hdr = read("include/skeet/rage/revolver_predict.hpp")
seg = hdr.split("revolver_cock_suppressed")[1].split("} // namespace")[0]
check("prediction.opportunity_tick >= 0" in seg,
      "suppression helper requires a concrete opportunity")
check("!revolver_should_start_cock" in seg,
      "suppression helper only delays starts beyond cock+lead")

phase2 = read("src/rage/command_phase2.cpp")
pseg = phase2.split("void prepare_revolver")[1].split("void process_rage_command_phase2")[0]
check("revolver_cock_suppressed(prediction, next_tick, cock_ticks)" in pseg,
      "phase2 gate uses the suppressed helper")
check("prediction.any_track &&" not in pseg,
      "any_track alone no longer blocks the cock start")
check(pseg.index("revolver_cock_suppressed") < pseg.index("buttons |= 0x800u;"),
      "gate still sits before (outside) the legacy mechanics")
check("weapon_state_9e2078a1) == 208" in pseg, "legacy cock-complete condition intact")
check("buttons |= 0x800u;" in pseg, "legacy release intact")
check("} else\n        buttons |= 1u;" in pseg, "legacy hold intact")
check("revolver_release_viable" not in pseg and "release_grace" not in pseg,
      "still no custom release logic")
check("revolver.cocking = true;" in pseg,
      "no-opportunity case falls through to legacy cock start")

print("fix119 wiring OK")
