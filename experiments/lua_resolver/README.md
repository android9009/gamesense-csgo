# Lua resolver — experimental C++ port

Standalone port of `Resolver.txt` (the GameSense Lua the user supplied).
**Not integrated into skeet**: this directory is outside the TU list in
`cmake/client-sources.cmake`, so nothing here enters `skeet.dll`. The build
tag, manifest and binaries are untouched.

## Files

- `lua_resolver.hpp` — host interface (`Sample`, `ShotEvent`, `Decision`,
  `Resolver`) plus the state layout.
- `lua_resolver.cpp` — the ported logic.
- `main.cpp` — synthetic harness: static-desync, jitter, moving-enemy and
  learning-flip scenarios with printed decisions.

Build and run the harness:

```sh
.toolchain/zig-install/zig c++ -std=c++17 -O2 -Wall -Wextra \
  -o /tmp/lua_resolver_demo \
  experiments/lua_resolver/lua_resolver.cpp experiments/lua_resolver/main.cpp
/tmp/lua_resolver_demo
```

## How the Lua maps to this port

| Lua | C++ |
| --- | --- |
| `sample(p, t)` prop reads | `Resolver::sample(index, identity, Sample, t)` |
| `movement()` hysteresis | `classify_movement()` |
| per-motion circular yaw history (8) | `Track` x4 (Stand/Moving/Crouch/Air) |
| `classify(track, yaw, body)` | `Resolver::classify()` (same thresholds) |
| `repeats(track)` | `Resolver::repeats()` |
| `decide()` evidence/side/raw/bin | inline in `sample()` |
| pattern memory `{weight,time,repeats,bins}` | `PatternMemory`, survives history clears |
| `apply()`/`release()` plist writes | collapsed to `owned_angle`; host gets `Decision::apply/angle` |
| `aim_fire` snapshot + `skipReason()` | `on_fire()` with `ShotEvent` fields |
| `aim_hit`/`aim_miss` learning | `on_result()` (same cause/skip rules) |
| `update()` generation sweep | `begin_tick()` / `end_tick()` |

Faithful quirks preserved:

- In the Lua, `classify`'s first parameter is named `p` but `decide` passes
  the *track*, so it reads track count/head/history — ported as-is.
- Pattern memory is **not** reset by `clearHistory` (only samples are), so
  learned weights/bins persist across gaps and motion changes within a track.
- Moving/air enemies collapse to native (angle 0) unless the pattern is
  `Jitter`; a motion change costs one transition sample with angle released.
- Misses only teach when their reason is unknown (`'?'`, −0.55); named
  reasons (spread/prediction/death/…) stay statistics-only. Hits teach +1.
  `weight < −0.9` flips the forced side (`reversed`).
- Score is a heuristic in `[0..99]`, gateable by the minimum-score setting;
  it is not a hit probability (Lua comment kept).

## Deliberately not ported

- **plist ownership protocol** (`Force body yaw` write/read-back, original
  value restore, external-change blocking). The host application side is
  skeet's own business if/when this gets integrated.
- **HUD panel, event log, round journal/percentiles** (diagnostics only).
- **Linked second-sandbox session** (`ap_resolver.session.v1`,
  `ap_resolver.shots.v1` database tape + join stats).
- **Update-time ring** (`stats.ring` P95/P99 of the Lua callback itself).

## If integration is wanted later (sketch, not done)

- Feed `Sample` from lagcomp history capture: sim tick/time, eye yaw, velocity
  and flags are already read there; LBY and duck amount are available on the
  player.
- Apply `Decision.angle` the skeet way instead of plist: rotate the record's
  hitbox matrices around the enemy origin (skeet records already carry
  resolver hypothesis alternatives — the Lua angle would become the forced
  hypothesis rather than a body-yaw override).
- Feed `on_fire/on_result` from rage shot feedback (shot id, hit/miss,
  miss reason, backtrack ticks) instead of GameSense `aim_*` events.

## Verified behavior (harness output)

- Static LBY offset +30 → `Static`, forced `+30`, score 75→81 as samples fill.
- Alternating yaw 100↔145, LBY midpoint → `Jitter`, forced angle flips
  `−23/+23` with the current yaw (angle is relative to current eye yaw).
- Moving enemy → `native`, angle dropped.
- Two unknown-reason misses on an applied static → weight crosses −0.9,
  forced angle reverses with reason `reversed`.
