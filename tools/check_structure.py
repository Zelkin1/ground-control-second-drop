# check_structure.py checks the `STRUCTURE.md` maps against the C++ code. It fails when:
# - a folder with C++ sources has no map;
# - a source, or a header that defines functions, has no section in the map of its folder;
# - the first diagram of a map does not name a function called from another folder, or its caller;
# - mod/STRUCTURE.md does not link the map of a folder, or shows no call between two folders whose
#   sources call each other.
# It reads the calls with the parser of list_function_links.py. Calls into the headers are not
# checked, because most folders call the same inline helpers.
#
# Usage: python -I tools/check_structure.py

import pathlib
import re
import sys

TOOLS_FOLDER = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))        # `python -I` leaves the script folder off `sys.path`
import check_duplicates  # noqa: E402
import list_function_links  # noqa: E402

ROOT = TOOLS_FOLDER.parent
MOD_FOLDER = ROOT / "mod"
# Each root is read alone, so that the maps of the mod need not list the calls of the simulator.
SOURCE_ROOTS = [MOD_FOLDER, ROOT / "simulator" / "src"]
MAP_NAME = "STRUCTURE.md"
# Functions that nearly every source calls; mod/STRUCTURE.md names them once for all folders.
COMMON_FUNCTIONS = {"writeLog"}
# Folders that most folders call, listed once in mod/STRUCTURE.md, and the loader, which the core
# reaches only through function pointers.
COMMON_FOLDERS = {"base", "game", "loader"}
CALL_PATTERN = re.compile(r"(\w+) \(([^)]*)\)")        # one call, as `format_calls` writes it
# One entry of a root diagram: the calling folders, the functions, and the called folder.
PAIR_PATTERN = re.compile(r"^(.*?)\s+-- .*?\s+--> (\S+)")


# `read_calls` returns the calls from each source or header of `links` into another source, as
# tuples of the calling path, the function name, and the path of the called source.
def read_calls(links):
    paths = {path.name: path for path, _, _ in links}
    calls = set()
    for path, _, rows in links:
        for row in rows:
            for name, files in CALL_PATTERN.findall("; ".join(row[4])):
                calls.update((path, name, paths[file]) for file in files.split(", "))
    return calls


# `check_folder_maps` returns the problems of `maps`, the text of each map by its folder.
def check_folder_maps(links, calls, maps):
    problems = []
    for folder in sorted({path.parent for path, _, _ in links if path.suffix == ".cpp"}):
        if folder not in maps:
            problems.append(f"{folder.relative_to(ROOT).as_posix()}: no {MAP_NAME}")

    for path, _, rows in links:
        needs_section = path.suffix == ".cpp" or rows
        section = rf"(?m)^## .*\b{re.escape(path.name)}\b"
        if path.parent in maps and needs_section and not re.search(section, maps[path.parent]):
            problems.append(f"{path.relative_to(ROOT).as_posix()}: no section in the map")

    for path, name, target in sorted(calls):
        if path.parent == target.parent or name in COMMON_FUNCTIONS or target.parent not in maps:
            continue
        diagram = re.split(r"(?m)^## ", maps[target.parent])[0]
        for word in (name, path.name):
            if not re.search(rf"\b{re.escape(word)}\b", diagram):
                map_path = (target.parent / MAP_NAME).relative_to(ROOT).as_posix()
                problems.append(f"{map_path}: the first diagram does not name {word}, for the "
                                f"call of {name} by {path.name}")
    return problems


# `find_folder` returns the folder that `name` means in a root diagram: a subfolder of `parent`
# or of its area, or a path under mod/.
def find_folder(name, parent, folders):
    name = name.strip().rstrip("/")
    candidates = [f"{parent}/{name}", f"{parent.split('/')[0]}/{name}", name]
    return next((candidate for candidate in candidates if candidate in folders), name)


# `read_root_pairs` returns the pairs of calling and called folder that the diagrams of `text`
# show. Under a heading "Calls inside X/", the names are subfolders of X.
def read_root_pairs(text, folders):
    pairs = set()
    area = ""
    entry = ""
    for line in text.splitlines():
        if line.startswith("#"):
            heading = re.match(r"#+ Calls inside (\w+)/", line)
            area = heading.group(1) if heading else ""
        if line.startswith(("#", "```")) or not line.strip():
            entry = ""
            continue

        # An entry goes on over the next lines until its arrow names the called folder.
        entry = f"{entry} {line.strip()}".strip()
        match = PAIR_PATTERN.match(entry)
        if not match:
            continue
        entry = ""
        caller = area
        for name in match.group(1).split(","):
            # After "graphics/effects/", the name "terrain/" means a folder of graphics/ too.
            caller = find_folder(name, area or caller, folders)
            pairs.add((caller, find_folder(match.group(2), area, folders)))
    return pairs


# `check_root_map` returns the problems of mod/STRUCTURE.md: missing links to the folder maps, and
# pairs of folders whose `calls` it does not show. A table there lists the folders main/ calls.
def check_root_map(calls, maps):
    text = (MOD_FOLDER / MAP_NAME).read_text(encoding="utf-8")
    folders = {folder.relative_to(MOD_FOLDER).as_posix() for folder in maps} - {"."}
    problems = [f"mod/{MAP_NAME}: no link to {folder}/{MAP_NAME}" for folder in sorted(folders)
                if f"]({folder}/{MAP_NAME})" not in text]

    pairs = read_root_pairs(text, folders)
    for path, name, target in sorted(calls):
        caller = path.parent.relative_to(MOD_FOLDER).as_posix()
        called = target.parent.relative_to(MOD_FOLDER).as_posix()
        is_common = name in COMMON_FUNCTIONS or called in COMMON_FOLDERS
        if is_common or caller == called or (caller, called) in pairs:
            continue
        if caller == "main" and re.search(rf"(?m)^{re.escape(called)}/ ", text):
            continue
        problems.append(f"mod/{MAP_NAME}: no line for the calls from {caller}/ to {called}/, such "
                        f"as {name} by {path.name}")
    return problems


def main():
    problems = []
    map_count = 0
    for source_root in SOURCE_ROOTS:
        sources = check_duplicates.list_sources([source_root])
        links = list_function_links.collect_cpp_links(sources)
        calls = read_calls(links)
        maps = {path.parent: path.read_text(encoding="utf-8")
                for path in source_root.rglob(MAP_NAME)}
        map_count += len(maps)
        problems += check_folder_maps(links, calls, maps)
        if source_root == MOD_FOLDER:
            problems += check_root_map(calls, maps)

    for problem in problems:
        print(problem)
    if problems:
        print(f"structure check failed: {len(problems)} problems")
        return 1
    print(f"structure check passed: {map_count} maps")
    return 0


if __name__ == "__main__":
    sys.exit(main())
