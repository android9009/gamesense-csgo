#!/usr/bin/env python3
"""fix113 wiring: early latched cock, no grace force-fire, gated manual cock."""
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
check("revolver_cock_lead_ticks = 16" in hdr, "16-tick cock lead constant")
check("opportunity_tick - cock_ticks - lead_ticks" in hdr, "should_start_cock applies the lead")
check("view_cos > 0.996f" in hdr, "case D tight-cone peek prediction present")
check("speed > 40.0f && view_cos > 0.996f" in hdr, "case D requires a moving enemy")

phase2 = read("src/rage/command_phase2.cpp")
seg = phase2.split("void prepare_revolver")[1].split("void process_rage_command_phase2")[0]
check("revolver_release_grace_ticks" not in seg, "grace force-release removed from prepare_revolver")
check("if (!revolver_should_start_cock(prediction" not in seg,
      "cock start is no longer gated on the prediction window")
check("cock_ticks + revolver_cock_lead_ticks + 24" in seg, "prediction horizon widened by the lead")
manual = seg.split("if (!revolver.cocking)")[1].split("if (revolver.ready_since < 0)")[0]
check("any_fresh" in manual and "revolver_release_viable" in manual,
      "manual/legacy cock adopts tracking and holds instead of blind release")
check("target_slot = -1" in seg.split("refresh_revolver_tracks")[1].split("view_direction")[0],
      "latched target retargets when its track dies")
check("latch" in seg or "latched" in seg, "latch behavior documented at the retarget")

print("fix113 wiring OK")
