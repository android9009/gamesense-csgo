#!/usr/bin/env python3
"""fix116 wiring: tracer ends at last surface; DA any_dormant published early."""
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


fx = read("src/effects/bullet_impact_command_owner.cpp")
check("query.points[last_index]" in fx, "tracer records the last trace point")
check("record(frame.origin_dc, query.points[0])" not in fx, "tracer no longer ends at first surface")
check("point_count - 1" in fx, "endpoint index derived from point_count")

da = read("src/rage/dormant_aimbot.cpp")
seg = da.split("void process_dormant_aimbot")[1].split("const auto& chosen")[0]
check(seg.index("indicator.any_dormant = any_dormant;") < seg.index("history_weapon_is_firearm"),
      "any_dormant published before the weapon gates")
check("target_is_enemy(scanner.targeting, target)" in seg, "indicator counts enemies only")
check("dormant_now" in seg and "any_dormant = true" in seg,
      "live dormant enemies count even without a frozen snapshot")
check("owner->dormant_active" in seg, "frozen-snapshot owners still counted/collected")
check("candidates[count++] = {target, owner}" in seg, "firing candidates collected in the same pass")
check("indicator.any_dormant = count > 0" not in da, "old candidate-count publish gone")

hud = read("src/hud/simple_owners.cpp")
check("!dormant.any_dormant ? 0xFF3200FFu" in hud, "red still means: no dormant enemy at all")

print("fix116 wiring OK")
