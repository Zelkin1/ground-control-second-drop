# check_dependencies.py checks the includes of the mod and simulator sources against the allowed
# area dependencies in mod/dependencies.txt. An area is a first-level folder under mod/, or the
# simulator/ folder. The check fails on an include that the list does not allow,
# on an include path that starts with `../`, and on a cycle between areas. A list line for a
# subfolder of an area, such as `pathfinding/route`, limits the includes from it into the other
# subfolders of that area; the headers directly in the area are always allowed. With `--map`, it
# also prints the areas and subfolders that each one includes now, as a Markdown table.

import pathlib
import re
import sys

TOOLS_FOLDER = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))        # `python -I` leaves the script folder off `sys.path`
import check_duplicates  # noqa: E402

ROOT = TOOLS_FOLDER.parent
DEPENDENCY_FILE = ROOT / "mod" / "dependencies.txt"
# The areas of the dependency list; tools/mod has none.
SOURCE_ROOTS = [ROOT / "mod", ROOT / "simulator" / "src"]
# Only quoted includes are checked; includes in angle brackets name system headers.
INCLUDE_PATTERN = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)


# `read_allowed_dependencies` reads mod/dependencies.txt into a dictionary from each area to the
# set of areas it may include. Each line holds an area, a colon, and the allowed areas.
def read_allowed_dependencies():
    allowed_dependencies = {}
    for line in DEPENDENCY_FILE.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        area, _, dependencies = line.partition(":")
        allowed_dependencies[area.strip()] = set(dependencies.split())
    return allowed_dependencies


# `find_area` returns the area of the source file at `path`: its first-level folder under mod/,
# or simulator. It returns `None` for a file directly in mod/ or outside these folders.
def find_area(path):
    parts = path.relative_to(ROOT).parts
    if parts[0] == "mod" and len(parts) > 2:
        return parts[1]
    if parts[0] == "simulator":
        return parts[0]
    return None


# `find_subfolder` returns the area of the source file at `path` and its subfolder, such as
# `pathfinding/route`, or the area alone for a file directly in it.
def find_subfolder(path):
    return "/".join(path.relative_to(ROOT).parts[1:-1][:2])


# `map_headers` maps each header file name to the paths of all headers with that name.
def map_headers(sources):
    headers = {}
    for path in sources:
        if path.suffix == ".h":
            headers.setdefault(path.name, []).append(path)
    return headers


# `resolve_include` returns the header that the include `name` in `path` refers to: a file next
# to `path`, else the only source header of that name, or `None` when none or several have it.
def resolve_include(name, path, headers):
    local_path = path.parent / name
    if local_path.is_file():
        return local_path
    candidates = headers.get(pathlib.PurePath(name).name, [])
    return candidates[0] if len(candidates) == 1 else None


# `find_cycle` returns a cycle in `graph` (each area to the areas it includes), or `None`. A
# depth-first search finds a cycle when it reaches an area still on its search path.
def find_cycle(graph):
    visiting = set()                    # areas on the current search path
    finished = set()                    # areas with all their dependencies searched

    # `visit` searches the areas reachable from `area`, below the areas in `path`. A returned
    # cycle runs from the search start to its closing area; its first areas may only lead in.
    def visit(area, path):
        visiting.add(area)
        for dependency in sorted(graph.get(area, ())):
            if dependency in visiting:
                return path + [area, dependency]
            if dependency not in finished:
                cycle = visit(dependency, path + [area])
                if cycle:
                    return cycle
        visiting.discard(area)
        finished.add(area)
        return None

    # Each area not reached by an earlier search starts a new one.
    for area in sorted(graph):
        if area not in finished:
            cycle = visit(area, [])
            if cycle:
                return cycle
    return None


# `check_dependencies` checks the includes of every source file and returns the problems found,
# with a dictionary from each area or listed subfolder to those that it includes now.
def check_dependencies():
    allowed_dependencies = read_allowed_dependencies()
    sources = check_duplicates.list_sources(SOURCE_ROOTS)
    headers = map_headers(sources)
    problems = []
    actual_dependencies = {area: set() for area in allowed_dependencies}

    # Each include from one area into another is recorded, and checked against the allowed list.
    for path in sources:
        area = find_area(path)
        if area is None:
            continue
        relative_path = path.relative_to(ROOT).as_posix()
        subfolder = find_subfolder(path)
        if area not in allowed_dependencies:
            problems.append(f"{relative_path}: area '{area}' is not in {DEPENDENCY_FILE.name}")
            continue
        for name in INCLUDE_PATTERN.findall(path.read_text(encoding="utf-8", errors="replace")):
            if name.startswith("../"):
                problems.append(f"{relative_path}: relative include \"{name}\"")
                continue
            header = resolve_include(name, path, headers)

            # Includes that resolve to no area are not checked: the generated headers in build/
            # (`version.h`, `proxy_names.h`), and file names that several headers share.
            header_area = find_area(header) if header else None
            if header_area is None:
                continue
            includer, included = area, header_area
            if header_area == area:
                includer, included = subfolder, find_subfolder(header)
                is_limited = includer != area and includer in allowed_dependencies
                if not is_limited or included in (includer, area):
                    continue
            actual_dependencies[includer].add(included)
            if included not in allowed_dependencies[includer]:
                problems.append(f"{relative_path}: {includer} may not include {included} "
                                f"(\"{name}\")")

    # A cycle is reported in the allowed list and in the includes found. The subfolders of an area
    # may call each other both ways, where the list allows it.
    graphs = ((allowed_dependencies, DEPENDENCY_FILE.name), (actual_dependencies, "the includes"))
    for graph, label in graphs:
        cycle = find_cycle({area: graph[area] for area in graph if "/" not in area})
        if cycle:
            problems.append(f"cycle in {label}: {' -> '.join(cycle)}")
    return problems, actual_dependencies


# `print_map` prints the areas or subfolders that each one includes as a Markdown table, with `-`
# for one that includes no other.
def print_map(actual_dependencies):
    print("| Area | Includes |")
    print("|---|---|")
    for area in sorted(actual_dependencies):
        areas = ", ".join(sorted(actual_dependencies[area])) or "-"
        print(f"| {area} | {areas} |")


# `main` runs the check and prints the problems, after the include map with `--map`. It returns
# 1 when the check finds a problem.
def main():
    problems, actual_dependencies = check_dependencies()
    if "--map" in sys.argv[1:]:
        print_map(actual_dependencies)
    for problem in problems:
        print(problem)
    if problems:
        print(f"{len(problems)} dependency problems")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
