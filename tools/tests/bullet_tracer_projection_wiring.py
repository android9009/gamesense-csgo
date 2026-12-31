#!/usr/bin/env python3
"""fix112 wiring: capture_projection publishes into the native projection
cells that the effects hud_entry reads for bullet tracers."""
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


hpp = read("include/skeet/engine/game_system.hpp")
check("projection_matrix" in hpp and "0x434798E0" not in hpp.split("projection_matrix")[0][-200:],
      "camera state carries a projection-matrix cell reference")
check("float& projection_horizontal" in hpp, "camera state carries horizontal half-size cell ref")
check("float& projection_vertical" in hpp, "camera state carries vertical half-size cell ref")

owner = read("src/client/visual_runtime_owner.cpp")
check("native_cell<std::array<float, 16>>(0x434798E0)" in owner.split("camera_state")[1],
      "camera_state binds the matrix cell 0x434798E0")
check("native_cell<float>(0x43479920)" in owner.split("camera_state")[1],
      "camera_state binds horizontal cell 0x43479920")
check("native_cell<float>(0x434798DC)" in owner.split("camera_state")[1],
      "camera_state binds vertical cell 0x434798DC")

gs = read("src/engine/game_system.cpp")
body = gs.split("void GameSystemRuntime::capture_projection()")[1].split("before_stage")[0]
check("memcpy(view_state.projection_matrix.data(), snapshot.data()" in body,
      "capture_projection writes the matrix into the native cell")
check("view_state.projection_horizontal = view_state.projection.horizontal_scale" in body,
      "capture_projection writes the horizontal half-size cell")
check("view_state.projection_vertical = view_state.projection.vertical_scale" in body,
      "capture_projection writes the vertical half-size cell")
check("view_state.projection.matrix.data()" in body, "ESP C++ copy still updated")

hud = read("src/effects/owner_lifecycle.cpp")
check("0x434798E0" in hud and "bullet_tracer_state.draw" in hud,
      "hud_entry still paints tracers from the (now live) cells")

print("fix112 wiring OK")
