#!/usr/bin/env python3
"""fix137: lag record reverted to makavtoJJ1/Skeet-hook-source (main).

User request: restore the whole lag-record subsystem to the linked
upstream version and delete our lag-record updates / new files for it:
gap fallback (fix130), freshness-weighted record score + record_safety
files (fix131), record floors/two-pass candidates (fix133), Predict
defensive dt (fix122), DefensiveGuard (fix94+), one-tick extrapolation
cap (fix118). Upstream experimental switches are back (defaults off via
the Experimental RAGE master), extrapolation_model restored.
"""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]

def read(rel):
    p = ROOT / rel
    assert p.exists(), f"missing {rel}"
    return p.read_text(errors="ignore")

errors = []
def check(cond, msg):
    if not cond:
        errors.append(msg)

for rel in ("src/rage/record_safety.cpp", "include/skeet/rage/record_safety.hpp",
            "include/skeet/lagcomp/defensive_guard.hpp"):
    check(not (ROOT / rel).exists(), f"{rel} still exists")

def grep_tree(needle):
    hits = []
    for base in ("src", "include"):
        for p in (ROOT / base).rglob("*"):
            if str(p.relative_to(ROOT)) == "src/client/source_dll.cpp":
                continue  # build-tag string legitimately names removed features
            if p.is_file() and needle in p.read_text(errors="ignore"):
                hits.append(str(p.relative_to(ROOT)))
    return hits

check(not grep_tree("record_backtrack_score"), "record_backtrack_score still referenced")
check(not grep_tree("predict_defensive_dt"), "predict_defensive_dt still referenced")
check(not grep_tree("DefensiveGuard"), "DefensiveGuard still referenced")
check(not grep_tree("valid_defensive_simtime"), "defensive predict still referenced")

sel = read("src/lagcomp/record_selection.cpp")
check("if (distance_squared(record.header.origin, previous) > 4096.0f)\n            return {};" in sel,
      "record_selection gap fallback not reverted to stock")

tgt = read("src/rage/targeting_records.cpp")
check("if ((y * y + x * x) + z * z > 4096.0f)\n            return {};" in tgt,
      "targeting_records gap fallback not reverted to stock")

check((ROOT / "include/skeet/rage/experimental_switch.hpp").exists(), "experimental_switch.hpp missing")
check((ROOT / "include/skeet/movement/extrapolation_model.hpp").exists(), "extrapolation_model.hpp missing")
check((ROOT / "src/movement/extrapolation_model.cpp").exists(), "extrapolation_model.cpp missing")
sources = read("cmake/client-sources.cmake")
check("src/rage/record_safety.cpp" not in sources, "record_safety still in build list")
check("src/movement/extrapolation_model.cpp" in sources, "extrapolation_model not in build list")

candidates = read("src/rage/record_candidates.cpp")
check("requested_pose_record_tick" in candidates, "upstream record_candidates not restored")

single = read("src/rage/single_target.cpp")
check("requested_pose_record_tick" in single, "upstream single_target not restored")
check("trace_hitgroup >= 1 && trace_hitgroup <= 7 ? trace_hitgroup : 3" in single,
      "fix134 bbox probe guard lost in single_target restore")

val = read("include/skeet/lagcomp/record_validity.hpp")
check("DefensivePredictTiming" not in val, "defensive predict timing still in record_validity")

if errors:
    print("FAIL lagrecord_upstream_fix137_wiring:")
    for e in errors:
        print(" -", e)
    sys.exit(1)
print("OK lagrecord_upstream_fix137_wiring")
