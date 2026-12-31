#!/usr/bin/env python3
"""fix133: newest record always, safest existing record as same-tick
fallback instead of waiting.

User report: the aimbot waits instead of shooting when the newest lag
record has no safe point / fails hitchance. Root causes fixed here:
  1. Accuracy modes 0/1 submitted a single record per target
     (maximum_records/record_limit {1,1,3,2,5}); if that record produced
     no shootable point the tick was simply lost.
  2. collect_target_candidates kept only the highest-priority candidate
     per enemy in the 16-slot batch, discarding the other records for
     the same target - a final-hitchance failure on the kept candidate
     meant no shot until the next update.
Fix: floor of 3 scanned records in every mode; tick emission/order is
newest first, then safest-by-record_backtrack_score; the batch keeps
per-target fallbacks (two-pass collect, stable group ordering in sort)
so selection tries newest -> safest existing in the same tick.
"""
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
failed = []


def check(condition, message):
    if condition:
        print(f"ok: {message}")
    else:
        failed.append(message)
        print(f"FAIL: {message}")


def read(rel):
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


single = read("src/rage/single_target.cpp")
check("maximum_records{3, 3, 3, 3, 5}" in single,
      "single_target record floor raised to 3 in every mode")
check(single.count("left_newest") >= 2 and single.count("right_newest") >= 2,
      "both tick-ordering branches put the newest tick first")
check("record_backtrack_score(player.history, age)" in single,
      "fallback ordering still uses the combined newest+safest score")
check("fix133" in single, "single_target marked fix133")

basics = read("src/rage/acquisition_basics.cpp")
check("limits{3, 3, 3, 3, 5}" in basics,
      "record_limit floor matches maximum_records (submission cap)")

cand = read("src/rage/record_candidates.cpp")
generic = cand.split("// The first eligible tick is emitted even for maximum==0.")[0]
check("fix133" in cand, "record_candidates marked fix133")
tail = cand.split("fix133: the newest eligible tick is always emitted")[1]
check("record_backtrack_score(ring, i)" in tail and "while (mask && output.size() < maximum)" in tail,
      "masked tick emission: newest first, then safest by combined score")
check("ring.count - 1U; i > 0" not in tail,
      "oldest-record emission replaced by safest-score emission")
check("const float score = record_backtrack_score(ring, i);" in cand,
      "fix131 single-record score pick retained")

targeting = read("src/rage/targeting.cpp")
check("fix133" in targeting, "targeting marked fix133")
check("for (std::size_t pass = 0; pass != 2; ++pass)" in targeting,
      "collect_target_candidates is two-pass (primaries, then fallbacks)")
check("candidate.priority > result.candidates" not in targeting,
      "per-entity highest-priority replacement removed from collect")
check("stable_sort" in targeting and "group_priority" in targeting,
      "sort_target_candidates: stable per-entity group ordering")
check("compare_candidates" not in targeting,
      "priority-only qsort comparator removed")

repair = read("src/rage/buffered_shot_repair.cpp")
check("fix133" in repair and "pass != 2" in repair,
      "buffered repair grouping keeps newest-first fallbacks too")
check("candidate.priority > batch.candidates[std::uint32_t(group)]->priority" not in repair,
      "buffered repair no longer discards same-entity fallbacks")

if failed:
    print(f"{len(failed)} wiring check(s) failed")
    sys.exit(1)
print("fix133 wiring: all checks passed")
