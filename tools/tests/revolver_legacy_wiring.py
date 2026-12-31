#!/usr/bin/env python3
"""fix114: revolver cock logic fully reverted to the pre-fix109 legacy path."""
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
check("void prepare_revolver(PreambleState& state, void* player, void* weapon, client::Command& command,\n                      const CommandPhase2Bindings& bindings)" in phase2,
      "legacy prepare_revolver signature (no incoming angles / no predictor)")
check("weapon_state_9e2078a1) == 208" in phase2, "legacy cock-complete condition kept")
check("buttons |= 0x800u;" in phase2, "legacy release: attack2 on cock complete")
check("} else\n        buttons |= 1u;" in phase2, "legacy cock: attack1 held otherwise")
check("revolver_predict" not in phase2 and "predict_opportunity" not in phase2,
      "no prediction anywhere in phase2")
check("state.revolver.cocking = false" not in phase2, "no fix109 cocking-flag reset in wrapper")

preamble = read("include/skeet/rage/preamble.hpp")
check("revolver_predict.hpp" not in preamble, "preamble no longer includes the predictor")
check("RevolverCockState revolver" not in preamble, "preamble revolver state field removed")

hpp = read("include/skeet/rage/command_phase2.hpp")
check("predictive revolver cock inputs" not in hpp, "fix109 binding fields removed")

owner = read("src/rage/command_owner.cpp")
check("state.revolver.tracks" not in owner and "state.revolver.local" not in owner,
      "command_owner no longer feeds predictor tracks")
check("readiness.revolver_gate" in owner, "pre-existing revolver readiness gate kept")

runtime = read("src/rage/runtime_owner.cpp")
check("revolver_targeting_" not in runtime, "runtime targeting prototype removed")

check(not (ROOT / "include/skeet/rage/revolver_predict.hpp").exists(),
      "revolver_predict.hpp deleted")

print("fix114 legacy revert OK")
