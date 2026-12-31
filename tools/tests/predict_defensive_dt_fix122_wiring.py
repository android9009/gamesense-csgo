#!/usr/bin/env python3
"""fix122: fatality-style defensive predict behind Rage/Other checkbox.

Checkbox 0x52445603 "Predict defensive dt" in TickShiftSettings. The
flag reaches lagcomp selection through HistorySelectionBindings
(live pointer, set in runtime_owner, propagated in action_state).
When on and the newest record does not validate (valid_defensive_
simtime) or the enemy breaks lag compensation, selection extrapolates
the newest record by defensive_predict_ticks (lag-chunk rounded,
possible-future capped) via the linear movement path. When off, the
native branches are untouched, including the fix118 one-tick cap and
the movement-model cap from fix118.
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
check("BooleanConfig predict_defensive_dt;" in settings, "setting declared")
init = read("src/rage/settings.cpp")
check("initialize_boolean_config(d, c.predict_defensive_dt, 0x52445603)" in init,
      "setting registered 0x52445603")

menu = read("src/menu/rage_other_menu.cpp")
check("{0x52445603, ConfigType::boolean}" in menu, "Other requirements include hash")
seg = menu.split("RageOtherMenu::RageOtherMenu")[1].split("RageOtherMenu::~")[0]
check('checkbox(0x52445603, u"Predict defensive dt")' in seg, "checkbox widget in Other")
check(seg.index("Predict defensive dt") > seg.index("Revolver defensive choke"),
      "checkbox sits with the fix121 revolver rows in Other")

catalog = read("include/skeet/ui_catalog.hpp")
check('{0x52445603u, u"Predict defensive dt"}' in catalog, "catalog name present")

validity = read("include/skeet/lagcomp/record_validity.hpp")
check("valid_defensive_simtime" in validity, "valid_simtime helper present")
check("possible_future_tick" in validity and "+ 8" in validity,
      "possible-future allowance (rtt ticks + 8)")
check("deadtime" in validity, "deadtime lower bound present")
check("double_tap_active" in validity, "DT +-1 tick tolerance branch present")
check("defensive_predict_ticks" in validity, "ticks computation present")
check("lag >= 18" in validity, "lagamt >= 18 invalid")
check("defensive_predict_breaking" in validity, "breaking-LC detect present")
check("4096.0f" in validity and "250.0f * 250.0f" in validity,
      "breaking thresholds: 64u jump / 250 u/s on shift")

sel_hdr = read("include/skeet/lagcomp/history_selection.hpp")
check("const std::uint8_t* predict_defensive_dt = nullptr;" in sel_hdr,
      "bindings carry live checkbox pointer")

runtime = read("src/rage/runtime_owner.cpp")
check("&d.configuration.rage_settings().tick_shift.predict_defensive_dt.value" in runtime,
      "runtime_owner wires the live setting into selection bindings")

action = read("src/rage/action_state.cpp")
check("seed.predict_defensive_dt" in action, "action-state bindings propagate the flag")

sel = read("src/lagcomp/history_selection.cpp")
check("*bindings.predict_defensive_dt != 0" in sel, "selection gates on the checkbox live")
check("defensive_predict_breaking(owner.history)" in sel, "need: breaking LC")
check("!valid_defensive_simtime(newest_time, dtiming)" in sel, "need: newest record invalid")
check("defensive_ticks = defensive_predict_ticks(" in sel, "tick count computed")
check("ticks = defensive_ticks; // fix122" in sel, "linear branch uses defensive ticks")
check("plan.ticks > 0 && defensive_ticks == 0" in sel,
      "movement-model branch yields to defensive predict")
check("ticks = gap > 1 ? 1 : gap; // fix118" in sel, "fix118 one-tick cap intact when off")
check("extrapolate_lag_record(player, owner, destination, ticks," in sel,
      "multi-tick linear extrapolation path reused")

hist = read("src/lagcomp/history.cpp")
check("if (result.ticks > 1)\n        result.ticks = 1;" in hist,
      "plan-level fix118 cap untouched")

print("fix122 wiring OK")
