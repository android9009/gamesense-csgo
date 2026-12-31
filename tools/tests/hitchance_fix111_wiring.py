#!/usr/bin/env python3
"""fix111 wiring checks: per-pellet armor depletion + logged R8 constants."""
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


hpp = read("include/skeet/rage/damage_model.hpp")
check("armor_remaining" in hpp, "BulletDamageModel tracks fractional remaining armor")
check("bullet_health_damage_depleting" in hpp, "depleting damage API declared")

cpp = read("src/rage/damage_model.cpp")
check("effective_armor" in cpp, "effective armor resolves remaining vs int armor")
check("outcome.absorbed" in cpp, "core damage computes absorbed armor")
check("model.armor_remaining = remaining" in cpp, "depleting call subtracts absorbed armor")
check("armor_value / bonus" in cpp, "armor cap uses effective (remaining) armor")

tc = read("src/rage/targeting_commit.cpp")
check("bullet_health_damage_depleting(query.damage" in tc,
      "complete_seed_hit depletes exact-model armor per pellet")
check("legacy_armor" in tc, "complete_seed_hit depletes legacy armor per pellet")
check("*input.damage_model)" not in tc.split("damage_for_pose")[1].split("qualifies")[0],
      "complete_seed_hit no longer reuses starting armor per pellet")

scan = read("src/rage/scanning.cpp")
check("bullet_health_damage_depleting(bullet.damage" in scan,
      "scan damage_ray uses depleted pellet sum")
check("*= float(bullet.reserved)" not in scan, "scan no longer multiplies by pellet count")

rd = read("src/rage_damage.cpp")
check("armor_left" in rd, "final_bullet_damage depletes armor across pellets")

recap = read("src/client/command_recapture.cpp")
check("0x3C09F40Au" in recap, "rage R8 combined stand = 0.00052+0.0079 (logged)")
check("0x3BA7C5ACu" in recap, "rage R8 combined duck = 0.00052+0.0046 (logged)")
check("0x3BC1FC90" not in recap and "0x3B252696" not in recap, "old rage R8 bits gone")

for rel in ("src/legit/accuracy.cpp", "src/legit/trigger_trace.cpp"):
    text = read(rel)
    check("0.0046f" in text and "0.0079f" in text, f"{rel} uses logged R8 inaccuracy")
    check("0.0077f" not in text, f"{rel} old stand constant gone")

print("fix111 wiring OK")
