#!/usr/bin/env python3
"""fix123: revolver defensive flushes only on rage-committed shots.

Bug (user report): with the fix121 checkbox on, the revolver fired on
its own into the ground. The defensive paths triggered on plain
cock-hold/release ticks where rage had not aimed that command, so
flushed/cloned attacks carried raw or anti-aim angles. Fix: gate every
revolver defensive flush/send/clone-attack on the canonical firing
predicate (frame 0x100000, or 0x400+attack1, or 2+attack2 for R8) -
the same shape phase6, the packet-angle guard and packet triggers
use. The self fake-lag choke (state.minimum override) stays ungated
by design; generated recharge dummies never carry attack bits on
un-aimed revolver defensive commands.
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


rt = read("src/network/tick_shift_runtime.cpp")
check("const bool revolver_firing = (frame.flags & 0x100000U)" in rt,
      "canonical firing-commit predicate present")
check("((frame.flags & 0x400U) && (buttons_now & 1U))" in rt, "attack1 commit bit")
check("((frame.flags & 2U) && (buttons_now & 0x800U)" in rt, "attack2/R8 commit bit")
check("const bool revolver_defensive_shot = revolver_defensive && revolver_firing;" in rt,
      "defensive shot gate = checkbox-active AND rage-committed")

flush = rt.split("revolver_defensive_shot = revolver_defensive && revolver_firing;")[1]
check("(frame.weapon_id_d8 != 64 || revolver_defensive_shot)" in flush,
      "weapon-64 exclusions lifted only for committed defensive shots")
check("revolver_defensive_shot && (command.movement.buttons & 0x800U)" in flush,
      "attack2 defensive send gated on commit")
check(flush.count("revolver_defensive_shot") >= 5,
      "all defensive flush paths use the gated flag")
check("state.minimum = revolver_defensive_choke_ticks(settings.controls.settings);" in rt,
      "self fake-lag choke override kept (ungated by design)")
check("if (revolver_defensive && !revolver_firing)\n                        output.movement.buttons &= ~0x801U;" in rt,
      "recharge dummies strip attack bits on un-aimed defensive commands")

print("fix123 wiring OK")
