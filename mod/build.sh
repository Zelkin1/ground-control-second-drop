#!/usr/bin/env bash
# This script builds the three DLLs of the game mod with the bundled llvm-mingw in build/mod/dist,
# and copies the game data files of mod/assets next to them. The files there are the ones to put
# in the game folder:
# - wsock32.dll, the loader: a proxy of the system wsock32.dll (mod/loader/proxy.cpp) with the code
#   hooks. The game keeps it open, so it can only be replaced while the game is closed.
#   tools/mod/gen_proxy.py writes its export stubs into build/mod/generated once; delete that
#   folder to write them again.
# - gcsd_core.dll, the core: the bridge, the HUD text and the formation code. The loader runs
#   a copy of it and loads it again when the file changes (mod/loader/reload.cpp), so it can be
#   replaced while the game runs. Each load of the core reads the settings file gcsd_settings.ini.
#   The game options write this file in the game folder; the mod ships none.
# - gcsd_core_debug.dll, the debug core: the same sources, compiled again into build/mod/obj_debug
#   with the runtime checks of UBSan (undefined behavior, such as an index past the end of an array
#   or a signed overflow) and of libc++ in its debug mode. The loader loads it in place of the core
#   while the `debug_mode` setting is on. Its own handlers (mod/core/debug_checks.cpp) write each
#   finding to gcsd.log; the UBSan runtime library, which writes to a console that the game does
#   not have, is left out of the link. The checks slow the code, so that the core has none.
#
# `-msse2 -mfpmath=sse` keeps the float math of the mod in SSE. The game sets the x87 unit to a
# lower precision, and with x87 math, the pathfinding code would give other results. The game code
# keeps the stack aligned to 4 bytes only, so `-mstackrealign` aligns it in every function before
# SSE spills that need 16 bytes. With `-msse4.1`, `floorf` compiles to one `roundss` instruction
# in place of a library call of about 4 ns, and the grass build calls it several times per tuft.
# The DLLs then need a processor with SSE4.1. `GCSD` selects the frame step and limits of the mod
# in sim.h.
#
# Sources, one folder for each part of the game that the mod changes:
# - mod/pathfinding/: squad movement, with the bridge to the units of the game (bridge.cpp) and the
#   layout of group orders (group_order.cpp).
# - mod/interface/: screen sizes, interface scale, camera turn, click to deselect, screenshots,
#   the camera follow of a group on a double press of its key, and the Mod options page.
# - mod/gameplay/: backward moves, run-over kills, the hit slowdown, the dropship call, squad
#   boarding, the artillery range rings shown while the force-fire key is held, and the exit side
#   of infantry leaving a Command APC.
# - mod/sound/: the music on repeat and the AI voice volume slider.
# - mod/graphics/: one subfolder for each feature: the grass drawn on the ground near the camera
#   (grass/), the fog of war over unexplored ground (fog/), the terrain detail range (terrain/),
#   the large textures and the texture switch key (textures/), and the large fonts (fonts/).
# mod/loader/ holds the loader, and mod/game/ the gc.exe addresses (gc_*.h) and the readers of
# game objects. mod/base/ holds the log, the vector math, and the interface between the loader
# and the core. mod/main/ holds the start of the core and the settings table (settings.cpp).
# mod/core/ holds the services that the features share, such as the settings file reading
# (config.cpp), the heap, and the HUD text.
#
# The sources compile one by one and in parallel into build/mod/obj, with a precompiled header of
# the system headers, and only those that changed compile again. The links also run in parallel.
# All sources are C++ and compile with clang++ as C++23. The build also writes the
# release version from the Git tags into version.h, docs/SWITCHES.md from
# the settings table, and the compile flags of each source into build/compile_commands.json for
# clangd. The PDB symbol files of the DLLs go to build/mod/symbols; with them, a debugger can map
# a crash address to a source line.
set -euo pipefail
shopt -s globstar
cd "$(dirname "$0")/.."
CXX_COMPILER=tools/toolchain/llvm-mingw/bin/i686-w64-mingw32-clang++
PYTHON=${PYTHON:-python}           # Python 3 for gen_proxy.py; set PYTHON to choose another one
GENERATED_DIR=build/mod/generated
DIST_DIR=build/mod/dist
OBJECT_DIR=build/mod/obj
DEBUG_OBJECT_DIR=build/mod/obj_debug
COMPILE_DATABASE=build/compile_commands.json
# clangd runs as a Windows program and needs the drive path (C:/...) that Git Bash gives with
# `-W`. Other shells reject `-W` and give the plain path.
ROOT_DIR=$(pwd -W 2>/dev/null || pwd)
PATHFINDING_DIR=mod/pathfinding
# The sources compile without exceptions and RTTI, which the mod does not use. The DLLs run
# inside gc.exe, where an exception thrown in a hook could not unwind through the game function
# that called the hook.
CXX_FLAGS=(-std=c++23 -fno-exceptions -fno-rtti)
# Clang's -Wfloat-conversion covers only float to int; -Wimplicit-float-conversion adds double to
# float. Its int to float part is off, so that an int converts to float without a cast; it would
# report an int that can exceed the float precision, far above the counts and indexes of the mod.
COMPILE_FLAGS=(-O2 -msse2 -msse4.1 -mfpmath=sse -mstackrealign -Wall -Wextra -Wfloat-conversion
    -Wimplicit-float-conversion -Wno-implicit-int-float-conversion -DGCSD -g -gcodeview)
# The libc++ checks stop the debug core at a bad index into a `span` or an `array`, or at the use
# of an empty `optional`, after a log line, in place of a silent memory error. The UBSan check of
# calls through function pointers is off: it reads the bytes in front of the called function,
# which are unmapped in front of a hook trampoline, at the start of its own memory page.
DEBUG_FLAGS=(-fsanitize=undefined -fno-sanitize=function
    -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_DEBUG)
# With `WERROR=1`, warnings are errors. CI sets it; otherwise, a new warning would not fail the CI
# build.
if [ "${WERROR:-0}" = 1 ]; then
    COMPILE_FLAGS+=(-Werror)
fi
INCLUDE_FLAGS=(-Imod/base -Imod/core -Imod/game -Imod/loader -Imod/gameplay -Imod/graphics
    -Imod/graphics/fog -Imod/graphics/grass -Imod/interface
    -Imod/sound -I"$PATHFINDING_DIR" -I"$PATHFINDING_DIR/game" -I"$PATHFINDING_DIR/formation"
    -I"$PATHFINDING_DIR/coordination" -I"$PATHFINDING_DIR/route" -I"$PATHFINDING_DIR/neural"
    -I"$GENERATED_DIR")
SYMBOL_DIR=build/mod/symbols
# Each DLL records the name of its PDB file. With `%_PDB%`, it records only the file name;
# otherwise, it would record the full PDB path on the build machine.
PDB_NAME_FLAG=-Wl,-Xlink=-pdbaltpath:%_PDB%
LOADER_LINK_FLAGS=(-shared -static -s -Wl,--pdb="$SYMBOL_DIR/wsock32.pdb" "$PDB_NAME_FLAG")
# dxguid holds the DirectX GUIDs, such as `IID_IDirect3D7`, that d3d.h and ddraw.h declare.
CORE_LINK_FLAGS=(-shared -static -s -lgdi32 -luser32 -ldxguid "$PDB_NAME_FLAG")
# Each object file compiled with UBSan asks the linker for its runtime libraries.
UBSAN_RUNTIME_FLAGS=(-Wl,-Xlink=-nodefaultlib:libclang_rt.ubsan_standalone-i386.a
    -Wl,-Xlink=-nodefaultlib:libclang_rt.ubsan_standalone_cxx-i386.a)
LOADER_SOURCES=(mod/loader/*.cpp)

# The core takes every source under mod/ outside the loader and the pathfinding folder, then the
# pathfinding sources. mod/pathfinding/sources.txt lists those that other builds of the
# pathfinding code also compile; a second list here could name different files.
SHARED_SOURCES=()
while read -r shared_source; do
    [ -n "$shared_source" ] && SHARED_SOURCES+=("$PATHFINDING_DIR/$shared_source")
done < "$PATHFINDING_DIR/sources.txt"
CORE_FEATURE_SOURCES=()
for source in mod/**/*.cpp; do
    case "$source" in
        mod/loader/* | "$PATHFINDING_DIR"/*) ;;
        *) CORE_FEATURE_SOURCES+=("$source") ;;
    esac
done
CORE_SOURCES=("${CORE_FEATURE_SOURCES[@]}" "$PATHFINDING_DIR/bridge.cpp"
    "$PATHFINDING_DIR/groups/group_order.cpp" "${SHARED_SOURCES[@]}")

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

# A source took about 1 s to compile, mostly to parse the system headers, and 0.1 to 0.4 s with a
# precompiled header (PCH) of them. Each compile reads the PCH with `-include-pch`, as if its
# source included these headers first. clang accepts a PCH only with the flags that built it, so
# that the debug core has its own PCH, and the header names the flags: a flag change writes the
# header again, and every PCH and object file is then built again. clangd and the lint check
# compile without the PCH, and report a source that misses one of its includes.
PCH_HEADER="$GENERATED_DIR/precompiled.h"
PCH_FILE="$GENERATED_DIR/precompiled.pch"
DEBUG_PCH_FILE="$GENERATED_DIR/precompiled_debug.pch"
pch_text="// Generated by mod/build.sh for the flags ${COMPILE_FLAGS[*]}, and ${DEBUG_FLAGS[*]}"
for header in algorithm array cmath cstddef cstdint cstdio cstdlib cstring optional span \
    windows.h d3d.h; do
    pch_text+=$'\n'"#include <$header>"
done
if [ ! -f "$PCH_HEADER" ] || [ "$(< "$PCH_HEADER")" != "$pch_text" ]; then
    printf '%s\n' "$pch_text" > "$PCH_HEADER"
fi

# `wait_for_processes` waits for each process in `process_ids`, empties the list, and stops the
# script if one of them failed.
process_ids=()
wait_for_processes() {
    local process_id
    local is_failed=false
    for process_id in "${process_ids[@]}"; do
        wait "$process_id" || is_failed=true
    done
    process_ids=()
    if [ "$is_failed" = true ]; then
        echo "build failed" >&2
        exit 1
    fi
}

# Build each PCH that is older than its header, both at once, with the flags of its object files.
for pch in "$PCH_FILE" "$DEBUG_PCH_FILE"; do
    [ "$pch" -nt "$PCH_HEADER" ] && continue
    pch_flags=()
    [ "$pch" = "$DEBUG_PCH_FILE" ] && pch_flags=("${DEBUG_FLAGS[@]}")
    "$CXX_COMPILER" "${CXX_FLAGS[@]}" "${COMPILE_FLAGS[@]}" "${pch_flags[@]}" -x c++-header \
        "$PCH_HEADER" -o "$pch" &
    process_ids+=($!)
done
wait_for_processes

# `set_compile_command` puts the compiler and its arguments for the source `$1` into
# `compile_command`, without the object file, so that the compile step and the compile database
# use the same flags. A caller that declares `compile_command` as `local` receives it there.
set_compile_command() {
    compile_command=("$CXX_COMPILER" "${CXX_FLAGS[@]}")
    compile_command+=("${COMPILE_FLAGS[@]}" "${INCLUDE_FLAGS[@]}" -c "$1")
}

# Write the compile database, from which clangd in VS Code reads the flags of each source. clangd
# looks for it in build/. No path or flag holds quotes or backslashes, so that the JSON text needs
# no escaping. Like version.h, the file is written only when its text changes.
database_text="["
separator=""
for source in "${LOADER_SOURCES[@]}" "${CORE_SOURCES[@]}"; do
    set_compile_command "$source"
    arguments="\"$ROOT_DIR/${compile_command[0]}\""
    for argument in "${compile_command[@]:1}"; do
        arguments+=", \"$argument\""
    done
    database_text+="$separator"$'\n'"{\"directory\": \"$ROOT_DIR\", \"file\": \"$source\", "
    database_text+="\"arguments\": [$arguments]}"
    separator=","
done
database_text+=$'\n'"]"
if [ ! -f "$COMPILE_DATABASE" ] || [ "$(< "$COMPILE_DATABASE")" != "$database_text" ]; then
    printf '%s\n' "$database_text" > "$COMPILE_DATABASE"
fi

# The build does not track which headers each source includes. A change to any header under mod/
# compiles every source again; a source that kept its old object file could use an old layout.
newest_header=$VERSION_HEADER
for header in "$PCH_HEADER" mod/**/*.h; do
    [ "$header" -nt "$newest_header" ] && newest_header=$header
done

# `compile_sources` adds the object file in the folder `$1` of each later source to `objects`, and
# starts the compiler in the background, with the added flags of `extra_flags`, for each object
# file older than its source or the newest header. All compiles run at once, and the script waits
# for them before the links.
compiled_count=0
compile_sources() {
    local object_dir=$1
    shift
    local source
    local object
    local compile_command
    for source in "$@"; do
        object="$object_dir/${source%.*}.o"
        objects+=("$object")
        if [ "$object" -nt "$source" ] && [ "$object" -nt "$newest_header" ]; then
            continue
        fi
        set_compile_command "$source"
        mkdir -p "$(dirname "$object")"
        "${compile_command[@]}" "${extra_flags[@]}" -o "$object" &
        process_ids+=($!)
        compiled_count=$((compiled_count + 1))
    done
}
extra_flags=(-include-pch "$PCH_FILE")
objects=()
compile_sources "$OBJECT_DIR" "${LOADER_SOURCES[@]}"
LOADER_OBJECTS=("${objects[@]}")
objects=()
compile_sources "$OBJECT_DIR" "${CORE_SOURCES[@]}"
CORE_OBJECTS=("${objects[@]}")
extra_flags=("${DEBUG_FLAGS[@]}" -include-pch "$DEBUG_PCH_FILE")
objects=()
compile_sources "$DEBUG_OBJECT_DIR" "${CORE_SOURCES[@]}"
DEBUG_CORE_OBJECTS=("${objects[@]}")
wait_for_processes

# Link the DLLs from their object files, all at once, then copy the game data files.
# `mod/assets` mirrors the game folder: the Mod options page dialogs go to `data/dialogs`, and the
# title screen logo that `tools/mod/make_logo.py` draws goes to `data/textures/gfx` in the folder
# with the DLLs.
mkdir -p "$DIST_DIR" "$SYMBOL_DIR"
"$CXX_COMPILER" "${LOADER_LINK_FLAGS[@]}" -o "$DIST_DIR/wsock32.dll" "${LOADER_OBJECTS[@]}" \
    "$GENERATED_DIR/proxy_exports.S" "$GENERATED_DIR/proxy.def" &
process_ids+=($!)
# clang++ links the DLLs, so that `-static` also links the C++ runtime into them.
"$CXX_COMPILER" "${CORE_LINK_FLAGS[@]}" -Wl,--pdb="$SYMBOL_DIR/gcsd_core.pdb" \
    -o "$DIST_DIR/gcsd_core.dll" "${CORE_OBJECTS[@]}" &
process_ids+=($!)
"$CXX_COMPILER" "${CORE_LINK_FLAGS[@]}" "${UBSAN_RUNTIME_FLAGS[@]}" \
    -Wl,--pdb="$SYMBOL_DIR/gcsd_core_debug.pdb" -o "$DIST_DIR/gcsd_core_debug.dll" \
    "${DEBUG_CORE_OBJECTS[@]}" &
process_ids+=($!)
wait_for_processes
cp -r mod/assets/. "$DIST_DIR/"

# Write docs/SWITCHES.md from the settings table and the pathfinding switches. The tool compiles
# again only when it is older than one of its sources or the newest header, and the file is
# replaced only when its text changes.
DOC_TOOL=build/mod/write_switches_doc.exe
DOC_TOOL_SOURCES=(tools/mod/write_switches_doc.cpp mod/main/settings.cpp
    "$PATHFINDING_DIR/switches.cpp")
is_doc_tool_current=true
for source in "${DOC_TOOL_SOURCES[@]}" "$newest_header"; do
    [ "$DOC_TOOL" -nt "$source" ] || is_doc_tool_current=false
done
if [ "$is_doc_tool_current" = false ]; then
    "$CXX_COMPILER" "${CXX_FLAGS[@]}" "${COMPILE_FLAGS[@]}" "${INCLUDE_FLAGS[@]}" -o "$DOC_TOOL" \
        "${DOC_TOOL_SOURCES[@]}"
fi
"$DOC_TOOL" build/mod/SWITCHES.md
cmp -s build/mod/SWITCHES.md docs/SWITCHES.md || cp build/mod/SWITCHES.md docs/SWITCHES.md

object_count=$((${#LOADER_OBJECTS[@]} + ${#CORE_OBJECTS[@]} + ${#DEBUG_CORE_OBJECTS[@]}))
echo "built wsock32.dll, gcsd_core.dll, and gcsd_core_debug.dll in $DIST_DIR" \
    "($compiled_count of $object_count object files compiled, $SECONDS s)"
