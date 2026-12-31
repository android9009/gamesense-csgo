#!/usr/bin/env python3
"""fix121: custom defensive double tap for the R8 Revolver.

Rage/Other gets a checkbox (0x52445601) + choke slider (0x52445602,
1..14 ticks). Settings live in TickShiftSettings next to double tap.
Runtime: with the checkbox on, R8 out and tick-shift mode 1, the cheat
holds its own fake-lag choke (state.minimum := slider) and the native
weapon-64 exclusions on the defensive flush paths are lifted for the
revolver only. Everything else (other weapons, checkbox off) is the
verbatim native behavior.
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


settings = read("include/skeet/rage/settings.hpp")
check("BooleanConfig revolver_defensive_dt;" in settings, "checkbox setting declared")
check("IntegerConfig revolver_defensive_choke;" in settings, "choke slider setting declared")
ts = settings.split("struct TickShiftSettings")[1].split("struct ShotLogSettings")[0]
check("revolver_defensive_dt" in ts and "revolver_defensive_choke" in ts,
      "settings live in TickShiftSettings (global, shared with runtime)")

init = read("src/rage/settings.cpp")
check("initialize_boolean_config(d, c.revolver_defensive_dt, 0x52445601)" in init,
      "checkbox registered 0x52445601")
check("initialize_integer_config(d, c.revolver_defensive_choke, 0x52445602, 7)" in init,
      "choke registered 0x52445602 default 7")

menu = read("src/menu/rage_other_menu.cpp")
check('u"Other"' in menu, "menu is Rage/Other")
check("{0x52445601, ConfigType::boolean}" in menu and "{0x52445602, ConfigType::integer}" in menu,
      "Other menu requirements include both hashes")
seg = menu.split("RageOtherMenu::RageOtherMenu")[1].split("RageOtherMenu::~")[0]
check('checkbox(0x52445601, u"Revolver defensive double tap")' in seg, "checkbox widget in Other")
check('add<Slider>(category_, 0x52445602, u"Revolver defensive choke", 1, 14' in seg,
      "choke slider 1..14 in Other")
check(seg.index("Revolver defensive double tap") < seg.index("QuickPeekMenu"),
      "rows sit in the Other category controls")

catalog = read("include/skeet/ui_catalog.hpp")
check('{0x52445601u, u"Revolver defensive double tap"}' in catalog, "catalog name: checkbox")
check('{0x52445602u, u"Revolver defensive choke"}' in catalog, "catalog name: slider")

controls = read("include/skeet/network/tick_shift_controls.hpp")
check("settings.revolver_defensive_dt.value && weapon_id == 64 && double_tap_mode" in controls,
      "active gate: checkbox + weapon 64 + DT mode")
check("std::clamp(settings.revolver_defensive_choke.value, 1, 14)" in controls,
      "choke clamped 1..14")

rt = read("src/network/tick_shift_runtime.cpp")
check("const bool revolver_defensive = revolver_defensive_active(" in rt,
      "runtime computes revolver_defensive once")
check("state.minimum = revolver_defensive_choke_ticks(settings.controls.settings);" in rt,
      "self fake-lag choke override from slider")
check("(frame.weapon_id_d8 != 64 || revolver_defensive_shot)" in rt,
      "native weapon-64 exclusions lifted only under revolver_defensive_shot (fix123)")
check("(revolver_defensive_shot && (command.movement.buttons & 0x800U)" in rt,
      "defensive attack2 release path on force-defensive tick")
check(rt.count("revolver_defensive") >= 6, "all defensive flush paths gated")
check("(frame.weapon_id_d8 != 64 || revolver_defensive_shot) && !previous_low_health" in rt,
      "movement flush exclusion rewritten")

owner = read("src/network/tick_shift_command_owner.cpp")
check("enemy_peek_damageable(owner, frame, player, frame_weapon(frame))" in owner,
      "phase5 peek prediction still feeds the force-defensive bit (incl. R8)")

print("fix121 wiring OK")
