# reorder_lines.py reorders ranges of lines in text files, as a spec file lists them, for the
# code style rule that orders consecutive lines by length. It writes no file when a line is wrong.
#
# Each spec line names a mode, a file path relative to the current folder, and the first and final
# line numbers of a range:
#   L PATH FIRST FINAL 3,1,2           the range lines in the new order, by position in the range
#   I PATH FIRST FINAL name,size,id    designated initializer lines (`.name = ...`) by field name
# Empty lines and lines that start with `#` are skipped. Each range keeps its line count, so that
# later ranges of the same file keep their line numbers. With `--dry`, it only prints the ranges.

import re
import sys

INITIALIZER_PATTERN = re.compile(r"^\s*\.(\w+) =")
COMMENT_LINE_PATTERN = re.compile(r"^(\s*)//")
CODE_INDENT_PATTERN = re.compile(r"^(\s*)\S")


# `is_comment_continued` tells whether `next_line` continues the trailing comment of `line`: a
# comment line indented past the code of `line`.
def is_comment_continued(line, next_line):
    comment = COMMENT_LINE_PATTERN.match(next_line)
    code = CODE_INDENT_PATTERN.match(line)
    if not comment or not code or "//" not in line:
        return False
    return len(comment.group(1)) > len(code.group(1))


# `order_by_position` returns the lines of `block` in the order of the 1-based `positions`, or
# exits with the reason why it cannot.
def order_by_position(block, positions, next_line, place):
    if sorted(positions) != list(range(1, len(block) + 1)):
        sys.exit(f"{place}: the order must list each of the {len(block)} lines once")
    if positions[-1] != len(block) and is_comment_continued(block[-1], next_line):
        sys.exit(f"{place}: the next line continues the comment of the final line")
    return [block[position - 1] for position in positions]


# `order_by_field` returns the designated initializer lines of `block` in the order of `fields`,
# or exits with the reason why it cannot.
def order_by_field(block, fields, place):
    names = []
    for line in block:
        match = INITIALIZER_PATTERN.match(line)
        if not match:
            sys.exit(f"{place}: not a one-line designated initializer: {line.strip()}")
        names.append(match.group(1))
    if sorted(names) != sorted(fields):
        sys.exit(f"{place}: the fields {names} differ from {fields}")
    return [block[names.index(field)] for field in fields]


# `apply_spec_line` reorders the range of one spec line in `file_lines`, the lines of each file
# read so far, and prints the range with the lines above and below it.
def apply_spec_line(spec_line, file_lines):
    mode, path, first_text, final_text, order = spec_line.split()
    first = int(first_text)
    final = int(final_text)
    if path not in file_lines:
        with open(path, encoding="utf-8", newline="") as file:
            file_lines[path] = file.read().split("\n")

    # Line numbers start at 1, list indexes at 0.
    lines = file_lines[path]
    place = f"{path}:{first}-{final}"
    block = lines[first - 1:final]
    next_line = lines[final] if final < len(lines) else ""
    if mode == "L":
        positions = [int(text) for text in order.split(",")]
        lines[first - 1:final] = order_by_position(block, positions, next_line, place)
    elif mode == "I":
        lines[first - 1:final] = order_by_field(block, order.split(","), place)
    else:
        sys.exit(f"{place}: unknown mode {mode}")

    print(f"=== {mode} {place}")
    print(f"    above: {lines[first - 2] if first > 1 else ''}")
    print("\n".join(lines[first - 1:final]))
    print(f"    below: {next_line}")


# `main` applies every line of the spec file, then writes the changed files unless `--dry` is set.
def main():
    arguments = sys.argv[1:]
    is_dry = arguments[1:] == ["--dry"]
    if len(arguments) != 1 and not is_dry:
        print("usage: python -I tools/reorder_lines.py SPEC_FILE [--dry]")
        return 2

    sys.stdout.reconfigure(encoding="utf-8")   # the sources hold some non-ASCII characters
    file_lines = {}
    with open(arguments[0], encoding="utf-8") as spec_file:
        for spec_line in spec_file:
            spec_line = spec_line.strip()
            if spec_line and not spec_line.startswith("#"):
                apply_spec_line(spec_line, file_lines)
    if is_dry:
        return 0

    for path, lines in file_lines.items():
        with open(path, "w", encoding="utf-8", newline="") as file:
            file.write("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
