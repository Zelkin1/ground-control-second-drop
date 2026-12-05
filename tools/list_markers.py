"""This script lists the TODO, FIXME, STALE, and "temporary" markers in the source comments of
mod/, simulator/, and tools/, by module, with the count of each marker kind.

Usage: python -I tools/list_markers.py

A module is the first two folders in a file path, such as `mod/core`, or the top folder for the
files directly in it. The last output line gives the marker total and the STALE count.
tools/check_release.sh reads that line, and a release needs ", 0 STALE" there.
"""
import pathlib
import re
import subprocess
import sys

SOURCE_FOLDERS = ["mod", "simulator", "tools"]
SOURCE_SUFFIXES = {".c", ".h", ".py", ".sh"}
# A marker word counts only after `//` or `#` on its line; otherwise, identifiers and strings in
# code could match. "Temporary" matches too, for markers at the start of a sentence. "STALE"
# counts only at the comment start and with a colon (`// STALE:`); otherwise, comments that
# mention the marker would count.
MARKER_PATTERN = re.compile(r"(?://|#)(?:\s*(STALE):|.*?\b(TODO|FIXME|[Tt]emporary)\b)")
MARKER_ORDER = ["STALE", "TODO", "FIXME", "temporary"]  # Count order in the module lines.


def list_source_paths(root):
    """`list_source_paths` returns the sorted paths of the source files in `SOURCE_FOLDERS`,
    tracked or untracked, but not ignored by git.
    """
    # Ask git for the file list. A plain folder walk would also read the ignored folders, such as
    # the toolchain and the disassembler library.
    output = subprocess.run(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard", *SOURCE_FOLDERS],
        cwd=root, capture_output=True, text=True, check=True).stdout

    # Keep the source files, but not this script: `MARKER_PATTERN` itself would match.
    own_path = pathlib.Path(__file__).resolve()
    paths = []
    for line in sorted(set(output.splitlines())):
        path = root / line
        if path.suffix in SOURCE_SUFFIXES and path.is_file() and path.resolve() != own_path:
            paths.append(path)
    return paths


def find_module(relative_path):
    """`find_module` returns the module name of a file path relative to the project folder."""
    parts = relative_path.parts
    return "/".join(parts[:2]) if len(parts) > 2 else parts[0]


def find_markers(root):
    """`find_markers` returns one tuple `(module, marker kind, relative path, line number, line
    text)` for each source line with a marker, in path and line order.
    """
    markers = []
    for path in list_source_paths(root):
        relative_path = path.relative_to(root)
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        for line_number, line in enumerate(lines, start=1):
            match = MARKER_PATTERN.search(line)
            if not match:
                continue
            # The pattern captures "STALE" in group 1 and the other marker words in group 2. Both
            # spellings of "temporary" count under the lower-case key of `MARKER_ORDER`.
            marker_kind = match.group(1) or match.group(2)
            if marker_kind.lower() == "temporary":
                marker_kind = "temporary"
            markers.append((find_module(relative_path), marker_kind, relative_path, line_number,
                            line.strip()))
    return markers


def print_markers(markers):
    """`print_markers` prints, for each module in name order, a line with its marker counts,
    then one line for each marker, with its path, line number, and line text.
    """
    modules = sorted({module for module, *_ in markers})
    for module in modules:
        # Count the markers of each kind, and leave out the kinds with none.
        module_markers = [entry for entry in markers if entry[0] == module]
        counts = {marker_kind: 0 for marker_kind in MARKER_ORDER}
        for _, marker_kind, *_ in module_markers:
            counts[marker_kind] += 1
        count_text = ", ".join(f"{counts[marker_kind]} {marker_kind}"
                               for marker_kind in MARKER_ORDER if counts[marker_kind])
        print(f"{module}: {count_text}")

        # List the markers.
        for _, _, path, line_number, text in module_markers:
            print(f"  {path.as_posix()}:{line_number}: {text}")


def main():
    """`main` lists the markers of the project folder, then prints the totals line."""
    root = pathlib.Path(__file__).resolve().parent.parent  # This script is in `tools`.
    markers = find_markers(root)
    print_markers(markers)
    stale_count = sum(1 for _, marker_kind, *_ in markers if marker_kind == "STALE")
    # tools/check_release.sh reads ", <count> STALE" from this last line.
    print(f"{len(markers)} markers, {stale_count} STALE")
    return 0


if __name__ == "__main__":
    sys.exit(main())
