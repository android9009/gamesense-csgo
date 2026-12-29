#!/usr/bin/env bash
# Cross-builds the GUI injector (loader/) as a 32-bit Windows exe on Linux.
# Mirrors loader/CMakeLists.txt without CMake: zig c++ compiles every app
# source, zig rc compiles the icon/version resource, and the exe is linked
# static the way the MinGW branch does (-municode -static -mwindows).
#
# The output is injector.exe plus the versions.json it reads next to itself.
# Requires a 32-bit target because csgo.exe is 32-bit.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/.." && pwd)"

zig="${ZIG:-}"
if [ -z "$zig" ]; then
  if [ -x "$repo/.toolchain/zig-install/zig" ]; then
    zig="$repo/.toolchain/zig-install/zig"
  else
    zig="$(command -v zig)"
  fi
fi

out="${1:-$repo/build/injector/injector.exe}"
mkdir -p "$(dirname "$out")"

build_id="$(git -C "$repo" rev-parse --short HEAD 2>/dev/null || printf dev)"

sources=(
  src/main.cpp
  src/App.cpp
  src/AppWindow.cpp
  src/AppDevice.cpp
  src/AppFrame.cpp
  src/Catalog.cpp
  src/CatalogRemote.cpp
  src/Game.cpp
  src/Inject.cpp
  src/Launch.cpp
  src/MenuGate.cpp
  src/Net.cpp
  src/Sha256.cpp
  src/Log.cpp
  src/Paths.cpp
  src/Cheats.cpp
  src/Texture.cpp
  src/FontsFree.cpp
  src/Embedded.cpp
  src/EmbeddedManifest.cpp
  src/ui/Dashboard.cpp
  src/ui/GameModal.cpp
  src/ui/Textures.cpp
  src/ui/Widgets.cpp
  src/ui/Scroll.cpp
  src/ui/BlurImGui.cpp
  src/gfx/Blur.cpp
  vendor/imgui/imgui.cpp
  vendor/imgui/imgui_draw.cpp
  vendor/imgui/imgui_tables.cpp
  vendor/imgui/imgui_widgets.cpp
  vendor/imgui/imgui_impl_dx11.cpp
  vendor/imgui/imgui_impl_win32.cpp
)

obj="$(mktemp -d)"
trap 'rm -rf "$obj"' EXIT

# clang is case-sensitive and zig's MinGW-w64 headers are lowercase; the app
# includes some of them capitalised (MSVC accepts any case). Shims bridge that.
inc="$obj/inc"
mkdir -p "$inc"
for h in Windows.h TlHelp32.h KnownFolders.h ShlObj.h; do
  printf '#pragma once\n#include <%s>\n' "$(printf '%s' "$h" | tr 'A-Z' 'a-z')" > "$inc/$h"
done

# Icon + version resource; a failure here is cosmetic only, so it stays optional.
res=""
if "$zig" rc -i "$here/res" -fo "$obj/NL.res" "$here/res/NL.rc"; then
  res="$obj/NL.res"
  printf 'Compiled %s\n' "$here/res/NL.rc"
else
  printf 'WARNING: zig rc failed, building without the icon/version resource\n'
fi

printf 'Building injector.exe (build id %s)\n' "$build_id"
# shellcheck disable=SC2086
"$zig" c++ -target x86-windows-gnu -std=c++20 -m32 -O2 \
  -DWIN32 -D_WINDOWS -DWIN32_LEAN_AND_MEAN -DNOMINMAX -DNDEBUG \
  "-DNL_BUILD_ID=\"$build_id\"" \
  -I"$here/src" -I"$inc" -I"$here/vendor" -I"$here/vendor/imgui" -I"$here/vendor/stb" \
  "${sources[@]/#/$here/}" $res \
  -o "$out" \
  -ld3d11 -ldxgi -ldwmapi -lwinhttp -lversion -ladvapi32 -lgdi32 -lole32 -lshell32 \
  -municode -static -Wl,/subsystem:windows

cp -f "$here/data/versions.json" "$(dirname "$out")/versions.json"
mkdir -p "$(dirname "$out")/versions"
printf 'Built %s\n' "$out"
