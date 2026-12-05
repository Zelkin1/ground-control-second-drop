#!/usr/bin/env bash
# This script runs the checks before a release: the mod and simulator builds, the tests, the hook
# check, the source format check (tools/check_format.py), the lint check (tools/check_lint.py), the
# generated docs/SWITCHES.md, and the STALE markers. It also lists the simulator runs with outputs
# that differ from those of the last release simulator, `LAST_RELEASE_SIM_EXE`, and compares the
# tick computation times of both simulators (tools/simulator/benchmark.py). The script exits
# with 1 when any check fails, after it has run the other checks. When all pass, it saves the PDB
# symbol files and the full mod build log in releases/<version>, with the version from
# `git describe`.
set -uo pipefail
cd "$(dirname "$0")/.."
PYTHON=${PYTHON:-python}
if [ $# -ne 1 ]; then
    echo "usage: bash tools/check_release.sh LAST_RELEASE_SIM_EXE" >&2
    exit 2
fi
last_release_sim=$1
is_failed=false
BUILD_LOG=build/mod/build.log

# Build and test; a failed step skips the builds and tests after it. mod/build.sh also writes
# docs/SWITCHES.md from the settings table, and a difference from the staged or committed file
# means that the generated file was not committed.
# The old object files are deleted first. Otherwise, the incremental mod build would skip the
# unchanged sources, and the saved build log would not list them.
rm -rf build/mod/obj
if ! bash mod/build.sh 2>&1 | tee "$BUILD_LOG" || ! bash simulator/build.sh ||
    ! bash tests/run_tests.sh; then
    is_failed=true
fi
"$PYTHON" -I tools/mod/check_hooks.py || is_failed=true
"$PYTHON" -I tools/check_format.py || is_failed=true
"$PYTHON" -I tools/check_lint.py || is_failed=true
if ! git diff --quiet -- docs/SWITCHES.md; then
    echo "docs/SWITCHES.md differs from the settings table: commit the generated file"
    is_failed=true
fi

# The last line of the marker list gives the marker total and the STALE count. A release needs
# no STALE marker, since each one flags a comment that a change made wrong.
markers=$("$PYTHON" -I tools/list_markers.py)
marker_summary=${markers##*$'\n'}
echo "$marker_summary"
[[ $marker_summary == *", 0 STALE" ]] || is_failed=true

# A release changes behavior on purpose. The runs with outputs that differ between the two builds
# are listed for review, and they do not fail the check.
"$PYTHON" -I tools/simulator/compare_builds.py "$last_release_sim" build/sim.exe
"$PYTHON" -I tools/simulator/benchmark.py "$last_release_sim" build/sim.exe || is_failed=true

if [ "$is_failed" = true ]; then
    echo "release check failed"
    exit 1
fi
release_dir="releases/$(git describe --tags --dirty 2>/dev/null || echo unknown)"
mkdir -p "$release_dir"
cp build/mod/symbols/*.pdb "$BUILD_LOG" "$release_dir/"
echo "release check passed; symbols and build log saved in $release_dir"
