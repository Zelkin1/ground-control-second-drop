#!/usr/bin/env bash
# This script builds build/sim.exe with the bundled llvm-mingw. The real gc.exe image must sit at
# 0x400000, inside the .bss of sim.exe (see simulator/src/game/game_image.c). The exe is linked at
# 0x10000 without ASLR (address space layout randomization, which loads an exe at a random
# address): at the default base 0x400000 or at a random address, sim.exe itself could cover that
# address. The linker lays out the .bss of the objects in the order of `SOURCES`, and game_image.c
# comes first: after the large unit and squad arrays of sim.c, the space for the gc.exe image
# would start past 0x400000.
# `-msse2 -mfpmath=sse` makes the float math of the simulator itself use SSE, not the x87 unit.
# TODO: confirm why. Code hooked into the game needs SSE to keep full precision, because the game
# sets the x87 precision mode, but it is not known whether the simulator needs it too.
# `-msse4.1` matches the mod build (mod/build.sh), where `floorf` compiles to one `roundss`
# instruction in place of a library call. sim.exe then needs a processor with SSE4.1.
#
# Sources: the script compiles the mod's squad movement code from mod/pathfinding/: sim.h, the
# switches, the map clearance fields, the worker threads and the clock; the matching of squads to
# the target positions of a group order in groups/; the base game steps in game/; the path search
# and route following in route/; the coordination between squads in coordination/; formation
# following in formation/; and neural pathing in neural/.
# simulator/src/ holds the simulator alone: the main loop, the unit types, the scenarios, the
# metrics, the training rollouts and orders, the path search check, and in
# simulator/src/game/ the rebuilt movement of the original game and the mapping of gc.exe.
# `INCLUDE_FLAGS` lets every file include each header by its plain name, such as "sim.h".
#
# Speed: each source file compiles to its own object file in build/obj, all files at the same
# time, and then the objects are linked. The object files take the base names of the sources,
# which are unique over all folders. A file compiles again only when it or a header is newer than
# its object. Delete build/obj after a change of `COMPILE_FLAGS`, because the script does not
# notice that.
set -euo pipefail
cd "$(dirname "$0")/.."
COMPILER=tools/toolchain/llvm-mingw/bin/i686-w64-mingw32-clang
COMPILE_FLAGS=(-std=c11 -O2 -msse2 -msse4.1 -mfpmath=sse -Wall -Wextra)
PATHFINDING_DIR=mod/pathfinding
INCLUDE_FLAGS=(-I"$PATHFINDING_DIR" -I"$PATHFINDING_DIR/game" -I"$PATHFINDING_DIR/formation"
    -I"$PATHFINDING_DIR/route" -I"$PATHFINDING_DIR/groups"
    -I"$PATHFINDING_DIR/neural" -Isimulator/src)
LINK_FLAGS=(-static -Wl,--image-base,0x10000 -Wl,--disable-dynamicbase)
SOURCES=(
    simulator/src/game/game_image.c
    simulator/src/sim.c simulator/src/find.c simulator/src/units.c simulator/src/scenarios.c
    simulator/src/metrics.c simulator/src/game/movement.c
    simulator/src/game/physics.c simulator/src/game/squad.c simulator/src/game/boarding.c
    "$PATHFINDING_DIR/maps.c" "$PATHFINDING_DIR/workers.c" "$PATHFINDING_DIR/switches.c"
    "$PATHFINDING_DIR/groups/group_places.c"
    "$PATHFINDING_DIR/game/game.c" "$PATHFINDING_DIR/game/mover_steps.c"
    "$PATHFINDING_DIR/coordination/reroute.c" "$PATHFINDING_DIR/coordination/moving_ahead.c"
    "$PATHFINDING_DIR/formation/avoidance.c" "$PATHFINDING_DIR/route/route.c"
    "$PATHFINDING_DIR/route/smoothing.c" "$PATHFINDING_DIR/formation/lanes.c"
    "$PATHFINDING_DIR/formation/formation.c" "$PATHFINDING_DIR/formation/steering.c"
    "$PATHFINDING_DIR/coordination/coordination.c" "$PATHFINDING_DIR/formation/tuning.c"
    "$PATHFINDING_DIR/coordination/stamping.c" "$PATHFINDING_DIR/formation/detour.c"
    "$PATHFINDING_DIR/formation/permutation_solver.c"
    "$PATHFINDING_DIR/neural/neural_net.c" "$PATHFINDING_DIR/neural/neural_inputs.c"
    "$PATHFINDING_DIR/neural/neural_driving.c" "$PATHFINDING_DIR/neural/distance_field.c"
    simulator/src/rollout.c simulator/src/training_orders.c simulator/src/search_check.c
    "$PATHFINDING_DIR/route/path_search.c"
)
OBJECT_DIR=build/obj
mkdir -p "$OBJECT_DIR"

# `is_object_current` succeeds when the object file exists and is newer than its source and
# than every header.
is_object_current() {
    local source=$1
    local object=$2
    [ -f "$object" ] && [ "$object" -nt "$source" ] || return 1
    for header in "$PATHFINDING_DIR"/*.h "$PATHFINDING_DIR"/game/*.h \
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
    object="$OBJECT_DIR/${base_name%.c}.o"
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
"$COMPILER" "${LINK_FLAGS[@]}" -o build/sim.exe "${objects[@]}"
echo "built build/sim.exe (${#process_ids[@]} of ${#SOURCES[@]} files compiled)"
