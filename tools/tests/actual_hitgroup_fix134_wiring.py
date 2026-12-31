#!/usr/bin/env python3
"""fix134: aimed hitgroup must match the physical nearest capsule.

Regression: after fix132 (nearest-capsule scan projection), shots were
still logged as aimed stomach while the server registered a leg.
Residual paths guarded here:
  1. Multipoint refinement interpolated the aim point toward the
     reference descriptor without re-projecting the final fraction; the
     stale stomach label survived even when the interpolated ray entered
     a nearer thigh capsule first.
  2. trace_ballistic_bullet's endpoint shortcut can stop at the requested
     surface while query.trace.hitgroup already names a different first
     capsule clipped by the engine trace. Scan, precise damage, final
     complete-seed hitchance and the final safe sample now reject/count
     zero on a valid actual-hitgroup mismatch instead of applying the
     intended hitgroup multiplier.
  3. Dormant aimbot scored candidates with a hardcoded hitbox->hitgroup
     table (neck as head, feet/forearms/hands as stomach) and never
     checked the nearest capsule on the frozen snapshot. It now builds
     the snapshot capsules and requires the intended group to be first.
  4. Auxiliary damage probes (prediction min-damage, body-aim probe,
     post-firing damage stop, action-state point acceptance) use/guard
     the trace's actual hitgroup instead of assuming the intended one.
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


refine = read("src/rage/scanning_refinement.cpp")
check("fix134" in refine, "scanning_refinement marked fix134")
check("trace_matches" in refine and "trace_hitgroup == hit.hitgroup" in refine,
      "refine binary search rejects engine traces with a different actual hitgroup")
check("projection.hitgroup == point.hitgroup" in refine,
      "refined point is re-projected and must keep the labelled hitgroup")
check("rage_point_safe(" in refine,
      "refined safe points are re-checked across resolver hypotheses")
valid_gate = refine.index("if (valid) {")
check("point.position = candidate;" in refine[valid_gate:valid_gate + 240],
      "interpolated position is published only after the re-projection gate")

scan = read("src/rage/scanning.cpp")
check("fix134" in scan and "trace_hitgroup == projected.hitgroup" in scan,
      "scan admission rejects engine traces whose actual hitgroup differs from the projection")

damage_model = read("src/rage/damage_model.cpp")
check("fix134" in damage_model and "trace_hitgroup != result.hit.hitgroup" in damage_model,
      "precise damage ray returns no health damage on an actual-hitgroup mismatch")

commit = read("src/rage/targeting_commit.cpp")
check("fix134" in commit, "targeting_commit marked fix134")
check("trace_hitgroup != hit.hitgroup" in commit and "continue;" in commit,
      "complete-seed pellet contributes zero on an actual-hitgroup mismatch")
check("trace_hitgroup != input.hitgroup" in commit,
      "final safe sample rejects an actual-hitgroup mismatch")

dormant = read("src/rage/dormant_aimbot.cpp")
check("fix134" in dormant, "dormant_aimbot marked fix134")
check("dormant_hitgroup" not in dormant,
      "hardcoded dormant hitbox->hitgroup table removed")
check("prepare_rage_scan_hitboxes(model.hitboxes, shifted_matrices" in dormant,
      "dormant builds capsules from the frozen snapshot matrices")
check("nearest.hitgroup != intended_hitgroup" in dormant,
      "dormant candidate requires the intended group to be the nearest capsule")
check("weapon_id, intended_hitgroup, info.armor, info.helmet" in dormant,
      "dormant damage uses the model hitgroup after the nearest-capsule gate")

single = read("src/rage/single_target.cpp")
check("trace_hitgroup >= 1 && trace_hitgroup <= 7 ? trace_hitgroup : 3" in single,
      "prediction min-damage probe uses the actual trace hitgroup")

probe = read("src/rage/body_aim_probe.cpp")
check("trace_hitgroup != hitgroup" in probe,
      "body-aim probe skips points whose actual hitgroup differs from the probed hitbox")

action = read("src/rage/action_state.cpp")
check("trace_hitgroup != requested_group" in action,
      "action-state point acceptance rejects actual-hitgroup mismatches")

post = read("src/rage/post_firing_movement.cpp")
check("trace_hitgroup != leading->primary.hitgroup" in post,
      "post-firing damage stop ignores actual-hitgroup mismatches")

if failed:
    print(f"{len(failed)} wiring check(s) failed")
    sys.exit(1)
print("fix134 wiring: all checks passed")
