#!/usr/bin/env python3
"""fix120 (user request): revolver prediction 32 ticks ahead, just in case.

Lead raised 16 -> 32 ticks (cock starts when a predicted opportunity is
within cock+32) and the opportunity scan horizon widened by an extra 32
ticks beyond cock+lead+24. The fix119 suppression semantics are
unchanged: only a concrete predicted opportunity beyond the window
delays the legacy cock start; no opportunity still falls back to the
legacy cycle (standing-hold click).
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
check("revolver_cock_lead_ticks = 32" in hdr, "cock lead is 32 ticks (fix120)")
check("revolver_prediction_extra_ticks = 32" in hdr, "extra scan horizon is 32 ticks (fix120)")
check("std::int32_t lead_ticks = revolver_cock_lead_ticks" in hdr,
      "should_start/suppressed default to the 32-tick lead")

phase2 = read("src/rage/command_phase2.cpp")
seg = phase2.split("void prepare_revolver")[1].split("void process_rage_command_phase2")[0]
check("cock_ticks + revolver_cock_lead_ticks + 24 + revolver_prediction_extra_ticks" in seg,
      "scan horizon = cock + lead + 24 + extra32")
check("revolver_cock_suppressed(prediction, next_tick, cock_ticks)" in seg,
      "fix119 suppression gate unchanged (uses 32-tick lead by default)")
check("prediction.any_track &&" not in seg, "no-opportunity fallback to legacy cycle kept")
check("weapon_state_9e2078a1) == 208" in seg, "legacy cock-complete condition intact")
check("buttons |= 0x800u;" in seg, "legacy release intact")
check("revolver_release_viable" not in seg and "release_grace" not in seg,
      "still no custom release logic")

print("fix120 wiring OK")
