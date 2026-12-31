#!/usr/bin/env python3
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

# Source/header deleted, build list no longer compiles it.
check(not (ROOT / "src/rage/dormant_aimbot.cpp").exists(), "dormant_aimbot.cpp still exists")
check(not (ROOT / "include/skeet/rage/dormant_aimbot.hpp").exists(), "dormant_aimbot.hpp still exists")
sources = read("cmake/client-sources.cmake")
check("  src/rage/dormant_aimbot.cpp\n" not in sources, "dormant source still in build list")

command_owner = read("src/rage/command_owner.cpp")
check("process_dormant_aimbot" not in command_owner, "command_owner still calls dormant pass")
check("dormant_aimbot.hpp" not in command_owner, "command_owner still includes dormant header")

history = read("src/lagcomp/history_runtime.cpp")
check("dormant_snapshot" not in history and "dormant_active" not in history,
      "history_runtime still freezes dormant snapshot")

player_state = read("include/skeet/client/player_state.hpp")
check("dormant_snapshot" not in player_state and "dormant_active = false" not in player_state,
      "player_state still carries dormant snapshot fields")

settings_header = read("include/skeet/rage/settings.hpp")
check("dormant_aimbot;" not in settings_header and "dormant_minimum_damage;" not in settings_header,
      "AimbotSettings still has dormant fields")
for rel in ("src/rage/settings.cpp", "src/rage/owner_settings.cpp"):
    text = read(rel)
    check("0xD04A7B01" not in text and "0xD04A7B03" not in text,
          f"{rel} still registers dormant config hashes")

rage_menu = read("src/menu/rage_menu.cpp")
check("Dormant aimbot" not in rage_menu and "0xD04A7B01" not in rage_menu,
      "rage menu still has dormant controls")

esp_menu = read("src/menu/other_esp_menu.cpp")
check('add_option("Dormant aimbot", 8192)' not in esp_menu,
      "ESP menu still offers dormant indicator")

hud = read("src/hud/simple_owners.cpp")
check("dormant_indicator_state" not in hud and '"DA"' not in hud,
      "HUD still draws dormant DA indicator")

# The separate fix135 refinement floor gate stays (it is normal-path code).
refine = read("src/rage/scanning_refinement.cpp")
check("interpolated_damage < policy.minimum_damage" in refine,
      "refinement min-damage floor gate missing")

if errors:
    print("FAIL dormant_removed_fix136_wiring:")
    for e in errors:
        print(" -", e)
    sys.exit(1)
print("OK dormant_removed_fix136_wiring")
