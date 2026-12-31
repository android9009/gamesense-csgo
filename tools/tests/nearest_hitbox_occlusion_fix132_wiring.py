#!/usr/bin/env python3
"""fix132: nearest-hitbox occlusion in scan projection / scan hitchance /
safe-point gates, and resolver-attempt confirmation gated on the actual
hitgroup matching the aimed one.

Regression: hit log "Hit X ~ group: right leg(stomach) ~ damage: 17 hp"
(aesthetic prints actual(wanted) from the aim_hit/aim_fire events). The
cheat aimed a stomach point but the server registered the right leg,
repeatedly. Root causes fixed here:
  1. intersect_scan_hitboxes and rage_sample_hits broke on the first
     hitbox in a fixed priority order (pelvis/stomach/chest before
     thighs/legs), so a ray entering a nearer leg capsule first was
     still projected/counted as stomach.
  2. rage_point_safe (non-head) accepted any qualifying capsule anywhere
     along the segment, ignoring a nearer low-multiplier capsule.
  3. The final safe-point hitchance sample in targeting_commit had the
     same segment-distance blindness.
  4. confirm_target_hit learned the resolver attempt as correct on ANY
     hurt event, including wrong-hitgroup hits, so the bad pose kept
     being replayed.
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


scan_geom = read("src/rage/scanning_geometry.cpp")
check("fix132" in scan_geom, "scanning_geometry marked fix132")
check("hitgroup != 1" not in scan_geom and "rank" not in scan_geom,
      "priority break/rank traversal removed from intersect_scan_hitboxes")
check(scan_geom.count("clip_rage_ray_to_capsule(ray, hitbox.capsule, trace)") == 1,
      "scan projection clips capsules along the ray")
check("result = {index, trace.fraction, true};" in scan_geom,
      "scan projection keeps the closest fraction across the whole order")

hitchance = read("src/rage_hitchance.cpp")
check("fix132" in hitchance, "rage_sample_hits marked fix132")
check("hitgroup_rank" not in hitchance and "rank_limit" not in hitchance,
      "rank-limit break removed from rage_sample_hits")
check("if (hitbox.hitgroup != 1)" not in hitchance,
      "first-hit break removed from rage_sample_hits")

safety = read("src/rage_safety.cpp")
check("fix132" in safety, "rage_point_safe marked fix132")
check("clip_rage_ray_to_capsule(ray, hitbox.capsule, trace)" in safety,
      "rage_point_safe clips capsules along the ray (non-head path)")
check("nearest_multiplier" in safety,
      "rage_point_safe judges the nearest capsule multiplier")
check("rage_segment_distance" not in safety,
      "segment-distance any-capsule test removed from rage_point_safe")

commit = read("src/rage/targeting_commit.cpp")
segment = commit.split("evaluate_final_hitchance_sample", 1)[1].split(
    "final_hitchance_fraction", 1)[0]
check("fix132" in segment, "final safe hitchance marked fix132")
check("clip_rage_ray_to_capsule(ray, hitbox.capsule, trace)" in segment,
      "final safe sample clips capsules along the ray")
check("rage_segment_distance" not in segment,
      "segment-distance test removed from final safe sample")

feedback = read("src/rage/shot_feedback.cpp")
check("actual_group = -1" in feedback, "confirm_target_hit takes the actual hitgroup")
check("actual_group == ShotRecordView{record}.script_shot().hitgroup" in feedback,
      "confirmation gated on actual == aimed hitgroup")
check("confirm_target_hit(target_state(runtime, shot.target()), record,\n                                   integer(hurt->payload[1]))" in feedback,
      "hurt path passes the server hitgroup to confirm_target_hit")
# The inferred-hit path (no hurt group available) keeps default confirmation.
check(feedback.count("confirm_target_hit(target_state(runtime, shot.target()), *candidate);") == 1,
      "inferred-hit path still confirms unconditionally")

scan_hdr = read("include/skeet/rage/scanning_geometry.hpp")
check("fix132" in scan_hdr, "scanning_geometry.hpp comment updated")

if failed:
    print(f"{len(failed)} wiring check(s) failed")
    sys.exit(1)
print("fix132 wiring: all checks passed")
