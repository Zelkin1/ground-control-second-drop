#!/usr/bin/env bash
# This script builds build/sim.exe with the bundled llvm-mingw. The real gc.exe image must sit
# at 0x400000, inside the .bss of sim.exe (see simulator/src/game/game_image.cpp). The exe is
# linked at 0x10000 without ASLR (address space layout randomization: Windows loads an exe at a
# random address). At the default base 0x400000 or at a random address, sim.exe itself could
# cover that address. The linker lays out the .bss of the objects in the order of `SOURCES`, and
# game_image.cpp comes first: after the large unit and squad arrays of sim.cpp, the space for
# the gc.exe image would start past 0x400000.
# `-msse2 -mfpmath=sse` makes the float math of the simulator itself use SSE, not the x87 unit.
# TODO: confirm why. Code hooked into the game needs SSE to keep full precision, because the game
# sets the x87 precision mode, but it is not known whether the simulator needs it too.
# `-msse4.1` matches the mod build (mod/build.sh), where `floorf` compiles to one `roundss`
# instruction in place of a library call. sim.exe then needs a processor with SSE4.1.
#
# Sources: the script compiles the mod's squad movement code from mod/pathfinding/, the files
# that sources.txt lists there and route/path_search.cpp: sim.h, the switches, the map clearance
# fields, the worker threads and the clock; the matching of squads to the target positions of a
# group order in groups/; the base game steps in game/; the path search and route following in
# route/; the coordination between squads in coordination/; formation following in formation/;
# and neural pathing in neural/.
# simulator/src/ holds the simulator alone: the main loop, the unit types, the scenarios, the
# metrics, the training rollouts and orders, the path search check, and in
# simulator/src/game/ the rebuilt movement of the original game and the mapping of gc.exe.
# `INCLUDE_FLAGS` lets every file include each header by its plain name, such as "sim.h", also
# the gc.exe address headers of mod/game/ and the mod/base/ headers that the shared code uses.
#
# Speed: each source file compiles to its own object file in build/obj, all files at the same
# time, and then the objects are linked. The object files take the base names of the sources;
# these names are unique over all folders. A file compiles again only when it or a header is
# newer than its object. Delete build/obj after a change of `COMPILE_FLAGS`, because the script
# does not notice that.
set -euo pipefail
cd "$(dirname "$0")/.."
COMPILER=tools/toolchain/llvm-mingw/bin/i686-w64-mingw32-clang++
# The float conversion warnings match those of mod/build.sh, which explains them.
COMPILE_FLAGS=(-std=c++23 -fno-exceptions -fno-rtti -O2 -msse2 -msse4.1 -mfpmath=sse -Wall -Wextra
    -Wfloat-conversion -Wimplicit-float-conversion -Wno-implicit-int-float-conversion)
# CI sets `WERROR=1`, and warnings then fail its build; otherwise, a new warning could pass
# unnoticed.
if [ "${WERROR:-0}" = 1 ]; then
    COMPILE_FLAGS+=(-Werror)
fi
PATHFINDING_DIR=mod/pathfinding
INCLUDE_FLAGS=(-Imod/base -Imod/game -I"$PATHFINDING_DIR" -I"$PATHFINDING_DIR/game"
    -I"$PATHFINDING_DIR/formation" -I"$PATHFINDING_DIR/route" -I"$PATHFINDING_DIR/groups"
    -I"$PATHFINDING_DIR/neural" -Isimulator/src)
LINK_FLAGS=(-static -Wl,--image-base,0x10000 -Wl,--disable-dynamicbase)
# UBSan (undefined behavior sanitizer) stops the simulator at the first out-of-bounds index, null
# pointer use, signed overflow, or bad cast, with its source line, and the libc++ checks stop it at
# a bad index into a `span` or an `array`, or at the use of an empty `optional`. The checks slow
# the simulator by about a third: `SANITIZE=0` builds build/sim_unchecked.exe without them, from
# its own object files, for timing runs.
SANITIZE_FLAGS=(-fsanitize=undefined -fno-sanitize-recover=undefined
    -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE)
OBJECT_DIR=build/obj
SIM_EXE=build/sim.exe
if [ "${SANITIZE:-1}" = 1 ]; then
    COMPILE_FLAGS+=("${SANITIZE_FLAGS[@]}")
    LINK_FLAGS+=(-fsanitize=undefined)
else
    OBJECT_DIR=build/obj_unchecked
    SIM_EXE=build/sim_unchecked.exe
fi
# The shared pathfinding sources come from mod/pathfinding/sources.txt; mod/build.sh reads the
# same list. With a list in each script, the mod and the simulator could compile different files.
# Empty lines are skipped.
SHARED_SOURCES=()
while read -r shared_source; do
    [ -n "$shared_source" ] && SHARED_SOURCES+=("$PATHFINDING_DIR/$shared_source")
done < "$PATHFINDING_DIR/sources.txt"
SOURCES=(
    simulator/src/game/game_image.cpp
    simulator/src/sim.cpp simulator/src/route_finder.cpp simulator/src/units.cpp
    simulator/src/scenarios.cpp simulator/src/metrics.cpp simulator/src/game/movement.cpp
    simulator/src/game/physics.cpp simulator/src/game/squad.cpp simulator/src/game/boarding.cpp
    "${SHARED_SOURCES[@]}"
    simulator/src/rollout.cpp simulator/src/training_orders.cpp simulator/src/search_check.cpp
    "$PATHFINDING_DIR/route/path_search.cpp"
)
mkdir -p "$OBJECT_DIR"

# `is_object_current` succeeds when the object file exists and is newer than its source and
# than every header.
is_object_current() {
    local source=$1
    local object=$2
    [ -f "$object" ] && [ "$object" -nt "$source" ] || return 1
    for header in mod/game/*.h mod/base/*.h "$PATHFINDING_DIR"/*.h \
        "$PATHFINDING_DIR"/game/*.h "$PATHFINDING_DIR"/coordination/*.h \
        "$PATHFINDING_DIR"/formation/*.h "$PATHFINDING_DIR"/route/*.h \
        "$PATHFINDING_DIR"/groups/*.h "$PATHFINDING_DIR"/neural/*.h simulator/src/*.h; do
        [ "$object" -nt "$header" ] || return 1
    done
}

# Compile the files that changed, all at the same time, and wait for each one.
objects=()
process_ids=()
for source in "${SOURCES[@]}"; do
    base_name=${source##*/}
    object="$OBJECT_DIR/${base_name%.cpp}.o"
    objects+=("$object")
    if ! is_object_current "$source" "$object"; then
        "$COMPILER" "${COMPILE_FLAGS[@]}" "${INCLUDE_FLAGS[@]}" -c "$source" -o "$object" &
        process_ids+=($!)
    fi
done
is_failed=false
for process_id in "${process_ids[@]}"; do
    wait "$process_id" || is_failed=true
done
if [ "$is_failed" = true ]; then
    echo "build failed" >&2
    exit 1
fi

# Link the objects.
"$COMPILER" "${LINK_FLAGS[@]}" -o "$SIM_EXE" "${objects[@]}"
echo "built $SIM_EXE (${#process_ids[@]} of ${#SOURCES[@]} files compiled, $SECONDS s)"
