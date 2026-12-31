#!/usr/bin/env python3
"""fix117: R8 hitchance constants reverted to the pre-fix111 originals."""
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


recap = read("src/client/command_recapture.cpp")
check("0x3B252696u" in recap, "rage R8 combined duck back to original 0.00252 bits")
check("0x3BC1FC90u" in recap, "rage R8 combined stand back to original 0.00592 bits")
check("0x3BA7C5AC" not in recap and "0x3C09F40A" not in recap, "fix111 rage bits gone")

for rel in ("src/legit/accuracy.cpp", "src/legit/trigger_trace.cpp"):
    text = read(rel)
    check("0.003f : 0.0077f" in text, f"{rel} legit R8 inaccuracy back to duck 0.003 / stand 0.0077")
    check("0.0046f" not in text and "0.0079f" not in text, f"{rel} fix111 constants gone")

# fix111's shotgun armor depletion is scoped to pellets > 1 and stays.
dm = read("src/rage/damage_model.cpp")
check("bullet_health_damage_depleting" in dm, "per-pellet armor depletion (shotguns) untouched")

print("fix117 wiring OK")
