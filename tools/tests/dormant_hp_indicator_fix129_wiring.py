#!/usr/bin/env python3
"""fix129: dormant min damage shows HP (not %); DA indicator no longer
stays white when nobody is dormant.

- Menu: Dormant minimum damage uses the packed "HP" suffix
  (0x00500048 = 'H' | 'P'<<16) instead of 0x25 ('%'). Dormant hit
  chance keeps '%'. The stored value remains an absolute HP damage
  threshold, exactly like the runtime comparison.
- Indicator state: any_dormant is counted only from currently
  dormant, alive enemies (health/entity/enemy/dormant checks), never
  from a stale owner->dormant_active flag alone.
- The dormant pass runs on recorded-shot ticks too (allow_fire=false)
  so the indicator refreshes every command; it still never fires
  there.
- History runtime: the dormant freeze/clear now happens before the
  early continue that skips dormant players (the old block below was
  unreachable for dormant players, so dormant_active was never set
  through that path), and clears when the player is updated/gone.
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


menu = read("src/menu/rage_menu.cpp")
check('slider(0xD04A7B03, u"Dormant minimum damage", 0, 126, 0x00500048u)' in menu,
      "dormant min damage slider uses packed HP suffix")
check('slider(0xD04A7B03, u"Dormant minimum damage", 0, 126, 0x25)' not in menu,
      "percent suffix gone from dormant min damage")
check('slider(0xD04A7B02, u"Dormant hit chance", 0, 100, 0x25)' in menu,
      "dormant hit chance keeps percent suffix")

da = read("src/rage/dormant_aimbot.cpp")
check("if (!dormant_now)\n            continue;\n        any_dormant = true;" in da,
      "any_dormant only from currently dormant enemies")
check("if (owner && owner->dormant_active)\n            any_dormant = true;" not in da,
      "stale snapshot owner no longer forces any_dormant")
check("if (!b.allow_fire)\n        return;" in da, "allow_fire gate present")
check(da.index("indicator.any_dormant = any_dormant;") < da.index("if (!b.allow_fire)"),
      "indicator published before the allow_fire return")

hdr = read("include/skeet/rage/dormant_aimbot.hpp")
check("bool allow_fire = true;" in hdr, "bindings carry allow_fire (default true)")

co = read("src/rage/command_owner.cpp")
check("firing.status != TargetFiringStatus::recorded});" in co,
      "command owner passes allow_fire=false on recorded ticks")
check("if (firing.status != TargetFiringStatus::recorded) {\n        const auto& global" not in co,
      "dormant pass no longer skipped on recorded ticks (indicator refresh)")

hr = read("src/lagcomp/history_runtime.cpp")
freeze = hr.index("owner.dormant_active = true;")
early = hr.index("clear_packets(owner);\n            continue;")
check(freeze < early, "dormant freeze happens before the early continue")
check(hr.count("owner.dormant_active = true;") == 1, "single freeze site")
check("owner.dormant_active = false;" in hr, "non-dormant/gone players clear the flag")

hud = read("src/hud/simple_owners.cpp")
check("!dormant.any_dormant ? 0xFF3200FFu" in hud, "red still means: no dormant enemy")

print("fix129 wiring OK")
