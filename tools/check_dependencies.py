# check_dependencies.py checks the includes of the mod, simulator, and test sources against the
# allowed area dependencies in mod/dependencies.txt. An area is a first-level folder under mod/,
# or the simulator/ or tests/ folder. The check fails on an include that the list does not allow,
# on an include path that starts with `../`, and on a cycle between areas. With `--map`, it also
# prints the areas that each area includes now, as a Markdown table.

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEPENDENCY_FILE = ROOT / "mod" / "dependencies.txt"
SOURCE_ROOTS = [ROOT / "mod", ROOT / "simulator" / "src", ROOT / "tests"]
SOURCE_SUFFIXES = {".c", ".h"}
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
# or simulator or tests. It returns `None` for a file directly in mod/ or outside these folders.
def find_area(path):
    parts = path.relative_to(ROOT).parts
    if parts[0] == "mod" and len(parts) > 2:
        return parts[1]
    if parts[0] in ("simulator", "tests"):
        return parts[0]
    return None


# `list_sources` lists the C sources and headers under the source folders, sorted by path within
# each folder.
def list_sources():
    sources = []
    for source_root in SOURCE_ROOTS:
        paths = sorted(source_root.rglob("*"))
        sources.extend(path for path in paths
                       if path.suffix in SOURCE_SUFFIXES and path.is_file())
    return sources


# `map_headers` maps each header file name to the paths of all headers with that name.
def map_headers(sources):
    headers = {}
    for path in sources:
        if path.suffix == ".h":
            headers.setdefault(path.name, []).append(path)
    return headers


# `resolve_include` returns the header that the include `name` in `including_path` refers to: a
# file next to the including file, or else the only source header with that file name. It returns
# `None` when no source header or more than one header has that file name.
def resolve_include(name, including_path, headers):
    local_path = including_path.parent / name
    if local_path.is_file():
        return local_path
    candidates = headers.get(pathlib.PurePath(name).name, [])
    return candidates[0] if len(candidates) == 1 else None


# `find_cycle` returns a cycle in `graph`, a dictionary from each area to the areas it includes,
# or `None` when there is none. A depth-first search finds a cycle when it reaches an area that
# is still on its search path.
def find_cycle(graph):
    visiting = set()                    # areas on the current search path
    finished = set()                    # areas with all their dependencies searched

    # `visit` searches the areas reachable from `area`; `path` holds the areas above it on the
    # search path. A returned cycle starts at the search start and ends with the area that closes
    # the cycle. Its first areas can lead into the cycle without being part of it.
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
# with a dictionary from each area to the areas it includes now.
def check_dependencies():
    allowed_dependencies = read_allowed_dependencies()
    sources = list_sources()
    headers = map_headers(sources)
    problems = []
    actual_dependencies = {area: set() for area in allowed_dependencies}

    # Each include from one area into another is recorded, and checked against the allowed list.
    for path in sources:
        area = find_area(path)
        if area is None:
            continue
        relative_path = path.relative_to(ROOT).as_posix()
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
            if header_area is None or header_area == area:
                continue
            actual_dependencies[area].add(header_area)
            if header_area not in allowed_dependencies[area]:
                problems.append(f"{relative_path}: {area} may not include {header_area} "
                                f"(\"{name}\")")

    # A cycle is reported in the allowed list and in the includes found.
    graphs = ((allowed_dependencies, DEPENDENCY_FILE.name), (actual_dependencies, "the includes"))
    for graph, label in graphs:
        cycle = find_cycle(graph)
        if cycle:
            problems.append(f"cycle in {label}: {' -> '.join(cycle)}")
    return problems, actual_dependencies


# `print_map` prints the areas that each area includes as a Markdown table, with `-` for an area
# that includes no other area.
def print_map(actual_dependencies):
    print("| Area | Includes |")
    print("|---|---|")
    for area in sorted(actual_dependencies):
        included_areas = ", ".join(sorted(actual_dependencies[area])) or "-"
        print(f"| {area} | {included_areas} |")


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
