#!/usr/bin/env bash
# This script builds all test programs in tests/ at the same time with the bundled llvm-mingw,
# then runs them one after another; it exits with a nonzero status when a build or a check fails.
# The compile flags match simulator/build.sh, and each test exe links only the mod files that its
# tests check. The script prints its run time; docs/ARCHITECTURE.md gives its time budget.
set -euo pipefail
cd "$(dirname "$0")/.."
COMPILER=tools/toolchain/llvm-mingw/bin/i686-w64-mingw32-clang
COMPILE_FLAGS=(-std=c11 -O2 -msse2 -msse4.1 -mfpmath=sse -Wall -Wextra)
# With `WERROR=1`, warnings are errors. CI sets it; otherwise, a new warning would not fail the CI
# tests.
if [ "${WERROR:-0}" = 1 ]; then
    COMPILE_FLAGS+=(-Werror)
fi
PATHFINDING_DIR=mod/pathfinding
INCLUDE_FLAGS=(-Imod/base -Imod/game -Imod/core -Imod/interface -Imod/graphics/grass
    -I"$PATHFINDING_DIR" -I"$PATHFINDING_DIR/game" -I"$PATHFINDING_DIR/formation"
    -I"$PATHFINDING_DIR/groups" -I"$PATHFINDING_DIR/coordination" -Itests)
TEST_DIR=build/tests
mkdir -p "$TEST_DIR"

test_names=()
process_ids=()
# `build_test` starts the build of tests/<test_name>.c in the background, with the mod files in
# its other arguments, and records the test name and the build process id.
build_test() {
    local test_name=$1
    shift
    "$COMPILER" "${COMPILE_FLAGS[@]}" "${INCLUDE_FLAGS[@]}" -o "$TEST_DIR/$test_name.exe" \
        "tests/$test_name.c" "$@" &
    test_names+=("$test_name")
    process_ids+=($!)
}
build_test test_pathfinding "$PATHFINDING_DIR/formation/permutation_solver.c" \
    "$PATHFINDING_DIR/groups/group_places.c"
build_test test_vector_math
build_test test_grass_random
build_test test_motion_prediction "$PATHFINDING_DIR/coordination/motion_prediction.c"
# test_config.c replaces the functions that config.c calls in the core and the Mod options page.
build_test test_config mod/main/config.c mod/main/settings.c "$PATHFINDING_DIR/switches.c"

# Each failed build only sets `is_failed`; otherwise, `set -e` would stop the script before the
# other builds finish.
is_failed=false
for process_id in "${process_ids[@]}"; do
    wait "$process_id" || is_failed=true
done
if [ "$is_failed" = true ]; then
    echo "test build failed" >&2
    exit 1
fi

# A failed test also only sets `is_failed`; otherwise, the tests after it would not run.
for test_name in "${test_names[@]}"; do
    "$TEST_DIR/$test_name.exe" || is_failed=true
done
# `SECONDS` counts the whole seconds since the script started; the time includes the builds.
echo "tests ran in $SECONDS s"
if [ "$is_failed" = true ]; then
    exit 1
fi
