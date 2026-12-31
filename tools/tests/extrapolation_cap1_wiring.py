#!/usr/bin/env python3
"""fix118: weapon extrapolation capped at one tick in every branch."""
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


hist = read("src/lagcomp/history.cpp")
seg = hist.split("plan_history_extrapolation")[1].split("resolve_history_tick_timing")[0]
check("if (result.ticks > 1)\n        result.ticks = 1;" in seg, "plan ticks capped at 1")

sel = read("src/lagcomp/history_selection.cpp")
check("ticks = gap > 1 ? 1 : gap;" in sel, "linear extrapolation gap capped at 1 (non-defensive path, fix122)")
check("extrapolate_lag_record(player, owner, destination, ticks," in sel,
      "linear branch uses the capped ticks")

alt = read("src/lagcomp/history_alternative.cpp")
lim = alt.split("std::int32_t prediction_limit(")[1].split("std::int32_t cap(")[0]
check("return 1;" in lim and "return 7;" not in lim and "return 3;" not in lim,
      "movement-model pattern limit hard-capped to 1")
check("if (sub(motion.tick, initial_tick) >= 1)" in alt,
      "movement-model loop stops after one extrapolated tick")

live = read("src/lagcomp/history_selection_live.cpp")
check("extrapolate_lag_record" not in live and "model_alternative" not in live,
      "live selection never extrapolates (nothing to cap)")

knife = read("src/misc/knife_record.cpp")
check("extrapolate_lag_record(scope.player, owner, scope.record, 1," in knife,
      "knife path already extrapolates exactly 1 tick")

print("fix118 wiring OK")
