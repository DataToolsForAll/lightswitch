#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Lightswitch contributors
#
# run.sh <work folder> [source tree] [old tag...]
#
# Settings forward and back: this version's settings read by earlier releases and the other way
# round. Builds the tree (default: the one this script is in) and the tags (default: v0.9.2
# v0.11.1) in the work folder, links each with main.cpp, and lets compare.py run them one after
# another on private registry hive files. Never touches the settings in the real registry, never
# starts the program and looks for no device. Needs llvm-mingw, CMake, Ninja, Python and git on
# PATH. Ends with 0 when nothing was lost or misread.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
[ -n "$1" ] || { sed -n '5,14p' "$0"; exit 2; }
mkdir -p "$1"; work="$(cd "$1" && pwd)"
tree="$(cd "${2:-$here/../..}" && pwd)"
tags=("${@:3}"); [ ${#tags[@]} -gt 0 ] || tags=(v0.9.2 v0.11.1)
m() { cygpath -m "$1"; }

# build <name> <source tree>: the version's own build, then its half of the test, <name>.exe
build() {
  local name="$1" src="$2" out="$work/$1-out" obj="$work/$1-obj" flags=()
  [ -f "$out/build.ninja" ] || cmake -S "$(m "$src")" -B "$(m "$out")" -G Ninja -DCMAKE_TOOLCHAIN_FILE=build/mingw-toolchain.cmake \
    -DCMAKE_BUILD_TYPE=Dev "-DCMAKE_CXX_FLAGS_DEV=-O1 -DNDEBUG" "-DCMAKE_C_FLAGS_DEV=-O1 -DNDEBUG" > "$out.log"
  cmake --build "$(m "$out")" --target Lightswitch -j 4 > "$out.log" 2>&1 || { tail -30 "$out.log"; exit 1; }
  rm -rf "$obj"; mkdir -p "$obj"
  python "$(m "$here/patch.py")" "$(m "$src/Lightswitch")" "$(m "$obj")"
  for f in SetAudioTray SetAudioPicked; do grep -q "void $f(" "$src/Lightswitch/Settings.hpp" && flags+=("-DHAS_$f"); done
  for f in SetLanguage SetTellVersions SetSkippedVersion SetVersionNote SetHdrOwed SetMicsMuted SetSceneHotkeys SetMonitorDark; do
    grep -q "void $f(" "$src/Lightswitch/Settings.hpp" && flags+=("-DHAS_$f"); done
  [ -f "$src/Lightswitch/lighting/ReadyScenes.hpp" ] && flags+=(-DHAS_ReadyScenes)
  [ -f "$src/Lightswitch/lighting/net/SmartStore.hpp" ] && flags+=(-DHAS_SmartStore)
  for f in SetHeatRange SetKeyColors; do grep -q "void $f(" "$src/Lightswitch/lighting/Lighting.hpp" && flags+=("-DHAS_$f"); done
  grep -q "void FinishImport()" "$src/Lightswitch/SettingsFile.hpp" && flags+=(-DHAS_FinishImport)
  grep -q "enum class Trigger" "$src/Lightswitch/SceneTimes.hpp" && flags+=(-DHAS_Trigger)
  for f in "$here/main.cpp" "$obj/Settings.cpp" "$obj/Lighting.cpp" "$obj/SettingsFile.cpp"; do
    x86_64-w64-mingw32-clang++ -O1 -std=gnu++23 -DUNICODE -D_UNICODE "-DVERSION_STR=\"test\"" "${flags[@]}" \
      -I"$(m "$src/Lightswitch")" -I"$(m "$src/Lightswitch/lighting")" -I"$(m "$out/Lightswitch/generated")" -I"$(m "$src/common")" \
      -I"$(m "$src/ext")" -I"$(m "$src/ext/libusb/libusb")" \
      -c "$(m "$f")" -o "$(m "$obj/$(basename "$f" .cpp).obj")"
  done
  { find "$out/Lightswitch/CMakeFiles/Lightswitch.dir" -name '*.obj' -o -name '*.res' | grep -vE '/(Main|Settings|SettingsFile|Lighting)\.cpp\.obj$'
    find "$obj" -name '*.obj'; } | while IFS= read -r o; do printf '"%s"\n' "$(m "$o")"; done > "$obj/link.rsp"
  x86_64-w64-mingw32-clang++ -O1 -static -municode -o "$(m "$work/$name.exe")" "@$(m "$obj/link.rsp")" "$(m "$out/common/libcommon.a")" \
    "$(m "$out/ext/liblibusb-1.0.dll.a")" "$(m "$out/ext/libtinyuz.a")" "$(m "$out/common/libpathtrust.a")" \
    $(sed -n '/^target_link_libraries(Lightswitch PRIVATE/,/)/p' "$src/Lightswitch/CMakeLists.txt" | sed 's/.*PRIVATE//' | tr -d ')' | tr ' ' '\n' \
      | grep -vE '^(common|libusb|tinyuz|pathtrust|)$' | sed 's/^/-l/') \
    -luser32 -lgdi32 -lshell32 -luuid -ladvapi32 -Wl,--delayload=libusb-1.0.dll
}

test="$(cat "$here/main.cpp" "$here/patch.py" "$here/run.sh" | cksum)"
for tag in "${tags[@]}"; do
  if [ ! -d "$work/$tag-src" ]; then
    mkdir -p "$work/$tag-src"; git -C "$tree" archive "$tag" | tar -x -C "$work/$tag-src"
  fi
  # (a finished release doesn't change: built once, unless the test did. By what is in the test, not
  # by its date: a folder used for several trees may hold one made by another tree's test)
  if [ ! -f "$work/$tag.exe" ] || [ "$(cat "$work/$tag.test" 2> /dev/null)" != "$test" ]; then
    echo "Building $tag"; rm -f "$work/$tag.test"; build "$tag" "$work/$tag-src"; echo "$test" > "$work/$tag.test"
  fi
done
new="tree-$(basename "$tree")"; echo "Building $tree"; build "$new" "$tree"
python "$(m "$here/compare.py")" "$(m "$work")" "$(m "$tree")" "$new" "${tags[@]}"
