#!/usr/bin/env python3
"""fix131: backtrack choice = newest + safest (combined score).

record_safety_penalty alone preferred stale standing poses anywhere
in the 0.2s window (age was only a weak tie-break) over the freshest
record, so a single-record scan could aim at an old settled pose
while the enemy had long switched knife/manual side. The new
record_backtrack_score adds a freshness weight per tick from the
newest record on top of the unchanged safety penalty: a settled
pose near the newest still wins (safe point / easy hit, fake-flick
and switch-boundary records still lose), but a stale standing pose
eventually loses to the fresh record. Both selection sites use the
combined score: the single-record masked choice and the tick
ordering for multi-record scans. Fix130's gap fallback (never
discard the target) is untouched.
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


hdr = read("include/skeet/rage/record_safety.hpp")
check("record_backtrack_freshness_per_tick = 4.0f" in hdr, "freshness weight declared")
check("float record_backtrack_score(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept;" in hdr,
      "combined score declared")

cpp = read("src/rage/record_safety.cpp")
check("float record_backtrack_score(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept {" in cpp,
      "combined score defined")
check("penalty + float(age_ticks) * record_backtrack_freshness_per_tick" in cpp,
      "score = safety penalty + freshness per tick from newest")
check("float record_safety_penalty(const lagcomp::RecordRing& ring, std::uint32_t age) noexcept {" in cpp,
      "raw safety penalty unchanged (fix87/98 semantics kept)")

cand = read("src/rage/record_candidates.cpp")
check("const float score = record_backtrack_score(ring, i);" in cand,
      "single-record masked choice uses combined score")
check("record_safety_penalty(ring, i)" not in cand, "raw penalty no longer picks the single record")

single = read("src/rage/single_target.cpp")
check(single.count("record_backtrack_score(player.history, age)") >= 2,
      "multi-record tick ordering uses combined score in both branches "
      "(fix133 added a third use in the mode-0 safest-fallback tick pick)")
check("record_safety_penalty(player.history, age)" not in single,
      "raw penalty no longer orders scanned ticks")

tr = read("src/rage/targeting_records.cpp")
check("if (result.record)\n                return result;" in tr,
      "fix130 gap fallback retained (target never discarded)")

print("fix131 wiring OK")
