#!/usr/bin/env python3
"""fix115: prediction times only the START of the legacy skeet cock cycle."""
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


phase2 = read("src/rage/command_phase2.cpp")
seg = phase2.split("void prepare_revolver")[1].split("void process_rage_command_phase2")[0]
check("revolver_release_viable" not in seg and "release_grace" not in seg,
      "no custom release logic in prepare_revolver")
check("weapon_state_9e2078a1) == 208" in seg, "legacy cock-complete condition")
check("buttons |= 0x800u;" in seg, "legacy release: attack2 on cock complete")
check("} else\n        buttons |= 1u;" in seg, "legacy hold: attack1 while cocking")
check(seg.index("revolver_cock_suppressed") < seg.index("buttons |= 0x800u;"),
      "prediction gate sits before (outside) the legacy mechanics")
check("revolver_predict_opportunity" in seg and "revolver_cock_lead_ticks" in seg,
      "prediction window includes the 16-tick lead")
check("revolver.cocking = false;" in seg, "cycle ends on the legacy shot, next start re-predicts")
check("if (!revolver.cocking)" in seg, "prediction only gates cycle entry")

hdr = read("include/skeet/rage/revolver_predict.hpp")
check("revolver_release_viable" not in hdr, "no release-viability helper in the predictor")
check("revolver_cock_lead_ticks = 32" in hdr, "32-tick lead kept (fix120)")

owner = read("src/rage/command_owner.cpp")
check("state.revolver.local.valid = true" in owner, "local snapshot feeding restored")
check("state.revolver.tracks" in owner, "candidate track feeding restored")

preamble = read("include/skeet/rage/preamble.hpp")
check("RevolverCockState revolver{};" in preamble, "prediction state back in preamble")

print("fix115 wiring OK")
