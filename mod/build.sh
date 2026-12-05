#!/usr/bin/env bash
# This script builds the two DLLs of the game mod with the bundled llvm-mingw in build/mod/dist,
# and copies the game data files of mod/assets next to them. The files there are the ones to put
# in the game folder:
# - wsock32.dll, the loader: a proxy of the system wsock32.dll (mod/loader/proxy.c) with the code
#   hooks. The game keeps it open, so it can only be replaced while the game is closed.
#   tools/mod/gen_proxy.py writes its export stubs into build/mod/generated once; delete that
#   folder to write them again.
# - gcsd_core.dll, the core: the bridge, the HUD text and the formation code. The loader runs
#   a copy of it and loads it again when the file changes (mod/loader/reload.c), so it can be
#   replaced while the game runs. Each load of the core reads the settings file gcsd_settings.ini.
#   The game options write this file in the game folder; the mod ships none.
#
# `-msse2 -mfpmath=sse` keeps the float math of the mod in SSE. The game sets the x87 unit to a
# lower precision, and with x87 math, the pathfinding code would give other results. The game code
# keeps the stack aligned to 4 bytes only, so `-mstackrealign` aligns it in every function before
# SSE spills that need 16 bytes. With `-msse4.1`, `floorf` compiles to one `roundss` instruction
# in place of a library call of about 4 ns, and the grass build calls it several times per tuft.
# Both DLLs then need a processor with SSE4.1. `GCSD` selects the frame step and limits of the mod
# in sim.h.
#
# Sources, one folder for each part of the game that the mod changes:
# - mod/pathfinding/: squad movement, with the bridge to the units of the game (bridge.c) and the
#   layout of group orders (group_order.c).
# - mod/interface/: screen sizes, interface scale, camera turn, click to deselect, screenshots,
#   the camera follow of a group on a double press of its key, the rings drawn on the ground,
#   the artillery range rings shown while the force-fire key is held, and the Mod options page.
# - mod/gameplay/: backward moves, run-over kills, the hit slowdown, the dropship call, squad
#   boarding, the exit side of infantry leaving a Command APC, and the removal of the map trees.
# - mod/sound/: the music on repeat and the AI voice volume slider.
# - mod/graphics/: one subfolder for each feature: the grass drawn on the ground near the camera
#   (grass/), the detailed trees (trees/), the fog of war over unexplored ground (fog/), the
#   terrain detail range (terrain/), the large textures and the texture switch key (textures/),
#   and the large fonts (fonts/).
# mod/loader/ holds the loader, and mod/game/ the gc.exe addresses (gc_*.h) and the readers of
# game objects. mod/base/ holds the log, the vector math, and the interface between the loader
# and the core. mod/main/ holds the start of the core, the settings table (settings.c), and the
# settings file reading. mod/core/ holds the services that the features share, such as the heap
# and the HUD text.
#
# The sources compile one by one and in parallel into build/mod/obj, and only those that changed
# compile again. The build also writes the release version from the Git tags into version.h, and
# docs/SWITCHES.md from the settings table. The PDB symbol files of both DLLs go to
# build/mod/symbols; with them, a debugger can map a crash address to a source line.
set -euo pipefail
shopt -s globstar
cd "$(dirname "$0")/.."
COMPILER=tools/toolchain/llvm-mingw/bin/i686-w64-mingw32-clang
PYTHON=${PYTHON:-python}           # Python 3 for gen_proxy.py; set PYTHON to choose another one
GENERATED_DIR=build/mod/generated
DIST_DIR=build/mod/dist
OBJECT_DIR=build/mod/obj
PATHFINDING_DIR=mod/pathfinding
COMPILE_FLAGS=(-std=c11 -O2 -msse2 -msse4.1 -mfpmath=sse -mstackrealign -Wall -Wextra -DGCSD -g
    -gcodeview)
# With `WERROR=1`, warnings are errors. CI sets it; otherwise, a new warning would not fail the CI
# build.
if [ "${WERROR:-0}" = 1 ]; then
    COMPILE_FLAGS+=(-Werror)
fi
INCLUDE_FLAGS=(-Imod/base -Imod/core -Imod/game -Imod/loader -Imod/gameplay -Imod/graphics
    -Imod/graphics/fog -Imod/graphics/grass -Imod/interface
    -Imod/sound -I"$PATHFINDING_DIR" -I"$PATHFINDING_DIR/game" -I"$PATHFINDING_DIR/formation"
    -I"$PATHFINDING_DIR/neural" -I"$GENERATED_DIR")
SYMBOL_DIR=build/mod/symbols
# Each DLL records the name of its PDB file. With `%_PDB%`, it records only the file name;
# otherwise, it would record the full PDB path on the build machine.
PDB_NAME_FLAG=-Wl,-Xlink=-pdbaltpath:%_PDB%
LOADER_LINK_FLAGS=(-shared -static -s -Wl,--pdb="$SYMBOL_DIR/wsock32.pdb" "$PDB_NAME_FLAG")
CORE_LINK_FLAGS=(-shared -static -s -lgdi32 -luser32 -Wl,--pdb="$SYMBOL_DIR/gcsd_core.pdb"
    "$PDB_NAME_FLAG")
LOADER_SOURCES=(mod/loader/*.c)

# The core takes every source under mod/ outside the loader and the pathfinding folder, then the
# pathfinding sources. mod/pathfinding/sources.txt lists those that other builds of the
# pathfinding code also compile; a second list here could name different files.
SHARED_SOURCES=()
while read -r shared_source; do
    [ -n "$shared_source" ] && SHARED_SOURCES+=("$PATHFINDING_DIR/$shared_source")
done < "$PATHFINDING_DIR/sources.txt"
CORE_FEATURE_SOURCES=()
for source in mod/**/*.c; do
    case "$source" in
        mod/loader/* | "$PATHFINDING_DIR"/*) ;;
        *) CORE_FEATURE_SOURCES+=("$source") ;;
    esac
done
CORE_SOURCES=("${CORE_FEATURE_SOURCES[@]}" "$PATHFINDING_DIR/bridge.c"
    "$PATHFINDING_DIR/groups/group_order.c" "${SHARED_SOURCES[@]}")

# Write the export stubs of the proxy when they are missing.
if [ ! -f "$GENERATED_DIR/proxy.def" ]; then
    "$PYTHON" -I tools/mod/gen_proxy.py wsock32
fi

# Check the includes between areas against mod/dependencies.txt. A forbidden include fails the
# build; otherwise, it would be found only in a review.
"$PYTHON" -I tools/check_dependencies.py

# Write the release version from `git describe --tags`, without the leading "v", into version.h.
# The header is written only when its text changes; a new write time would compile every file
# again.
mkdir -p "$GENERATED_DIR"
VERSION_HEADER="$GENERATED_DIR/version.h"
release_version=$(git describe --tags 2>/dev/null || echo unknown)
generated_line='// Generated by mod/build.sh from `git describe --tags`.'
define_line="#define RELEASE_VERSION \"${release_version#v}\""
version_text=$(printf '%s\n%s' "$generated_line" "$define_line")
if [ ! -f "$VERSION_HEADER" ] || [ "$(< "$VERSION_HEADER")" != "$version_text" ]; then
    printf '%s\n' "$version_text" > "$VERSION_HEADER"
fi

# The build does not track which headers each source includes. A change to any header under mod/
# compiles every source again; a source that kept its old object file could use an old layout.
newest_header=$VERSION_HEADER
for header in mod/**/*.h; do
    [ "$header" -nt "$newest_header" ] && newest_header=$header
done

# `compile_sources` adds the object file of each source to `objects`, and starts the compiler in
# the background for each object file older than its source or the newest header. The script
# waits for all compilers before the links, and stops if one of them fails.
process_ids=()
compiled_count=0
compile_sources() {
    local source
    local object
    for source in "$@"; do
        object="$OBJECT_DIR/${source%.c}.o"
        objects+=("$object")
        if [ "$object" -nt "$source" ] && [ "$object" -nt "$newest_header" ]; then
            continue
        fi
        mkdir -p "$(dirname "$object")"
        "$COMPILER" "${COMPILE_FLAGS[@]}" "${INCLUDE_FLAGS[@]}" -c "$source" -o "$object" &
        process_ids+=($!)
        compiled_count=$((compiled_count + 1))
    done
}
objects=()
compile_sources "${LOADER_SOURCES[@]}"
LOADER_OBJECTS=("${objects[@]}")
objects=()
compile_sources "${CORE_SOURCES[@]}"
CORE_OBJECTS=("${objects[@]}")
is_failed=false
for process_id in "${process_ids[@]}"; do
    wait "$process_id" || is_failed=true
done
if [ "$is_failed" = true ]; then
    echo "build failed" >&2
    exit 1
fi

# Link each DLL from its object files, then copy the game data files. `mod/assets` mirrors the
# game folder: the Mod options page dialogs go to `data/dialogs`, and the title screen logo that
# `tools/mod/make_logo.py` draws goes to `data/textures/gfx` in the folder with the DLLs.
mkdir -p "$DIST_DIR" "$SYMBOL_DIR"
"$COMPILER" "${LOADER_LINK_FLAGS[@]}" -o "$DIST_DIR/wsock32.dll" "${LOADER_OBJECTS[@]}" \
    "$GENERATED_DIR/proxy_exports.S" "$GENERATED_DIR/proxy.def"
"$COMPILER" "${CORE_LINK_FLAGS[@]}" -o "$DIST_DIR/gcsd_core.dll" "${CORE_OBJECTS[@]}"
cp -r mod/assets/. "$DIST_DIR/"

# Write docs/SWITCHES.md from the settings table and the pathfinding switches. The tool compiles
# again only when it is older than one of its sources or the newest header, and the file is
# replaced only when its text changes.
DOC_TOOL=build/mod/write_switches_doc.exe
DOC_TOOL_SOURCES=(tools/mod/write_switches_doc.c mod/main/settings.c
    "$PATHFINDING_DIR/switches.c")
is_doc_tool_current=true
for source in "${DOC_TOOL_SOURCES[@]}" "$newest_header"; do
    [ "$DOC_TOOL" -nt "$source" ] || is_doc_tool_current=false
done
if [ "$is_doc_tool_current" = false ]; then
    "$COMPILER" "${COMPILE_FLAGS[@]}" "${INCLUDE_FLAGS[@]}" -o "$DOC_TOOL" "${DOC_TOOL_SOURCES[@]}"
fi
"$DOC_TOOL" build/mod/SWITCHES.md
cmp -s build/mod/SWITCHES.md docs/SWITCHES.md || cp build/mod/SWITCHES.md docs/SWITCHES.md

source_count=$((${#LOADER_SOURCES[@]} + ${#CORE_SOURCES[@]}))
echo "built $DIST_DIR/wsock32.dll and $DIST_DIR/gcsd_core.dll" \
    "($compiled_count of $source_count files compiled, $SECONDS s)"
