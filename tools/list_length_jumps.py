# list_length_jumps.py lists the runs of consecutive declarations whose line lengths jump more than
# in an order by length, for the code style rule that orders such lines by length.
#
# It reads the C++ sources of check_duplicates.py. A run holds the one-line declarations of struct
# fields, globals, and constants between two other lines, such as a blank line or a comment. The
# length of a line leaves out its trailing comment, which clang-format aligns. A run is listed when
# the sum of its length changes exceeds the smallest possible sum, the longest minus the shortest
# length, by at least `MIN_EXCESS` characters; `--min N` sets another bound. The listing shows each
# line with its length; rules that fix the order, such as related lines kept together, still apply.

import pathlib
import re
import sys

TOOLS_FOLDER = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))        # `python -I` leaves the script folder off `sys.path`
import check_duplicates  # noqa: E402

MIN_EXCESS = 15
MIN_RUN_LINES = 3                      # two lines have the same jump in either order
# Lines whose order another program or a rule sets: addresses, offsets, vtable slots, and the
# function types that follow the address of their function.
FIXED_ORDER_PATTERN = re.compile(
    r"_ADDRESS\b|_STOLEN_BYTES\b|_SLOT\b|^\s*using \w+Function\b|= 0x|\.offset = 0x")
STRUCT_PATTERN = re.compile(r"(typedef\s+)?(struct|union|class)\b")
SKIPPED_STARTS = ("return", "#", "}", "using namespace", "static_assert", "friend")


# `find_code_end` returns the length of `line` without its trailing `//` comment, skipping the
# comment markers inside string literals.
def find_code_end(line):
    is_in_string = False
    for i, char in enumerate(line):
        if char == '"' and (i == 0 or line[i - 1] != "\\"):
            is_in_string = not is_in_string
        if not is_in_string and line.startswith("//", i):
            return len(line[:i].rstrip())
    return len(line.rstrip())


# `classify_scope` returns the kind of the block that the code `code` opens with its `{`:
# "struct", "namespace", or "other" for functions, enumerations, and initializers.
def classify_scope(code):
    stripped = code.strip()
    if STRUCT_PATTERN.match(stripped):
        return "struct"
    if stripped.startswith("namespace") or stripped.startswith('extern "C"'):
        return "namespace"
    return "other"


# `is_declaration` tells whether the code `code` is a one-line declaration whose place in its run
# is free: no function declaration, and no line whose order is fixed.
def is_declaration(code):
    stripped = code.strip()
    if not stripped.endswith(";") or stripped.startswith(SKIPPED_STARTS):
        return False
    if FIXED_ORDER_PATTERN.search(code) or stripped.count("{") != stripped.count("}"):
        return False
    head = stripped.split("=")[0]
    return "(" not in head or head.startswith("using")


# `find_runs` returns the runs of declarations in the struct and namespace blocks of `lines`, as
# lists of (line number, code length, line text).
def find_runs(lines):
    scopes = []
    runs = []
    run = []
    for number, line in enumerate(lines, 1):
        code = line[:find_code_end(line)]
        scope = scopes[-1] if scopes else "namespace"
        if scope != "other" and is_declaration(code):
            run.append((number, len(code), line))
        else:
            if len(run) >= MIN_RUN_LINES:
                runs.append(run)
            run = []

        # Each `{` opens a block and each `}` closes one, also on the same line.
        open_count = code.count("{") - code.count("}")
        for _ in range(open_count):
            scopes.append(classify_scope(code))
        for _ in range(-open_count):
            if scopes:
                scopes.pop()
    if len(run) >= MIN_RUN_LINES:
        runs.append(run)
    return runs


# `measure_excess` returns how much the length changes of `run` add up to beyond the smallest
# possible sum, which an order by length reaches.
def measure_excess(run):
    lengths = [length for _, length, _ in run]
    jump_sum = sum(abs(lengths[i + 1] - lengths[i]) for i in range(len(lengths) - 1))
    return jump_sum - (max(lengths) - min(lengths))


# `main` prints each run whose excess reaches the bound, then the run count.
def main():
    arguments = sys.argv[1:]
    min_excess = MIN_EXCESS
    if len(arguments) == 2 and arguments[0] == "--min":
        min_excess = int(arguments[1])
    elif arguments:
        print("usage: python -I tools/list_length_jumps.py [--min N]")
        return 2

    sys.stdout.reconfigure(encoding="utf-8")   # the sources hold some non-ASCII characters
    run_count = 0
    for path in check_duplicates.list_sources():
        lines = path.read_text(encoding="utf-8").splitlines()
        relative_path = path.relative_to(check_duplicates.ROOT).as_posix()
        for run in find_runs(lines):
            excess = measure_excess(run)
            if excess < min_excess:
                continue
            run_count += 1
            print(f"=== {relative_path}:{run[0][0]}-{run[-1][0]} excess {excess}")
            for _, length, line in run:
                print(f"{length:4d} | {line}")
    print(f"{run_count} runs")
    return 0


if __name__ == "__main__":
    sys.exit(main())
