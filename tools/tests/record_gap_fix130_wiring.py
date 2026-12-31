#!/usr/bin/env python3
"""fix130: record selection must not discard a fully open target when
consecutive lag-record origins sit >64u apart.

choose_target_record (rage targeting) and choose_history_record
(lagcomp selection) used to return {} on the first >4096 squared
origin gap during traversal. Sparse records from a choking/lagging
sprinting enemy routinely exceed 64u between consecutive records,
and a stale cached origin does the same against the newest record -
selection then failed for every tick, no backtrack record was ever
chosen, and the aimbot simply never fired at a fully open enemy.

Now a gap keeps the newest valid segment: records already traversed
stay chosen, and a gap against the cached origin adopts the newest
record as the segment start. Interpolation across a gap remains
refused downstream. Host behaviour is covered by
record_choice_gap_fix130.cpp; this test pins the wiring in both
selection paths.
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


tr = read("src/rage/targeting_records.cpp")
seg = tr.split("choose_target_record")[1].split("prepare_target_record_copy")[0]
check("if (result.record)\n                return result;" in seg,
      "rage record choice keeps the newest valid segment on a gap")
check(seg.count("return {};") == 1, "rage record choice: only the empty-history return remains")

rs = read("src/lagcomp/record_selection.cpp")
seg2 = rs.split("choose_history_record(const RecordRing&")[1].split("interpolate_selected_record")[0]
check("if (choice.record)\n                return choice;" in seg2,
      "lagcomp record choice keeps the newest valid segment on a gap")
check(seg2.count("return {};") == 0, "lagcomp record choice no longer discards on gaps")

check("history_interpolation_source" in read("src/lagcomp/history_selection.cpp"),
      "selection path still routes through interpolation source (gap-safe)")

print("fix130 wiring OK")
